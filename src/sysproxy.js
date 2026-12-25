'use strict';
// 系统代理（HKCU 用户级，免管理员）+ Git 代理 + 状态备份还原
// 性能设计：状态在内存缓存，避免每次轮询都启动子进程（PowerShell 冷启动开销极大）
const { execFile } = require('child_process');
const { promisify } = require('util');
const fs = require('fs');
const path = require('path');
const CFG = require('./config');

const execFileAsync = promisify(execFile);

const STATE_FILE = path.join(CFG.ROOT, 'runtime', 'state.json');
const REG = 'C:\\Windows\\System32\\reg.exe';
const KEY = 'HKCU\\Software\\Microsoft\\Windows\\CurrentVersion\\Internet Settings';
const KEY_PS = 'HKCU:\\Software\\Microsoft\\Windows\\CurrentVersion\\Internet Settings';
const POWERSHELL = (() => {
  const p = 'C:\\Windows\\System32\\WindowsPowerShell\\v1.0\\powershell.exe';
  try { if (fs.existsSync(p)) return p; } catch { /* 忽略 */ }
  return 'powershell.exe';
})();

// 有些启动方式（快捷方式、计划任务、精简环境）拿不到完整 PATH，
// 直接 spawn('git') 会 ENOENT。优先使用 Git for Windows 的默认安装路径。
function findGitExe() {
  const candidates = [
    process.env.GIT_EXE,
    'C:\\Program Files\\Git\\cmd\\git.exe',
    'C:\\Program Files (x86)\\Git\\cmd\\git.exe',
    process.env.LOCALAPPDATA ? path.join(process.env.LOCALAPPDATA, 'Programs', 'Git', 'cmd', 'git.exe') : '',
  ].filter(Boolean);
  for (const p of candidates) {
    try { if (fs.existsSync(p)) return p; } catch { /* 忽略 */ }
  }
  return 'git';
}
const GIT = findGitExe();

function ensureRuntime() {
  const dir = path.dirname(STATE_FILE);
  if (!fs.existsSync(dir)) fs.mkdirSync(dir, { recursive: true });
}

function loadState() {
  try { return JSON.parse(fs.readFileSync(STATE_FILE, 'utf8')); } catch { return {}; }
}

function saveState(s) {
  ensureRuntime();
  fs.writeFileSync(STATE_FILE, JSON.stringify(s, null, 2), 'utf8');
}

// ---------------- 底层：reg.exe 优先，PowerShell 兜底 ----------------
// 注意：实测 -EncodedCommand 在本机被安全软件重点扫描，耗时可达 30-60s；
// 改用 -Command 直接传参仅需数百毫秒，差异达 40 倍。
async function ps(script, timeout = 30000) {
  const { stdout } = await execFileAsync(
    POWERSHELL,
    ['-NoProfile', '-NonInteractive', '-Command', script],
    { timeout, windowsHide: true, maxBuffer: 4 * 1024 * 1024 }
  );
  return (stdout || '').trim();
}

async function regQuery(name) {
  try {
    const { stdout } = await execFileAsync(REG, ['query', KEY, '/v', name], { timeout: 6000, windowsHide: true });
    const re = new RegExp(name + '\\s+REG_\\w+\\s+(.+)', 'i');
    const m = stdout.match(re);
    return m ? m[1].trim() : null;
  } catch {
    return null; // 值不存在时 reg.exe 返回非零
  }
}

async function regAdd(name, type, value) {
  await execFileAsync(REG, ['add', KEY, '/v', name, '/t', type, '/d', value, '/f'], { timeout: 6000, windowsHide: true });
}

// ---------------- 状态缓存 ----------------
const cache = {
  system: { enable: false, server: '', override: '' },
  git: { http: '', https: '' },
  systemReady: false,
  gitReady: false,
  lastSystemRead: 0,
  lastGitRead: 0,
  backend: 'unknown', // reg | powershell
};

// 写操作序号：启动时 init() 会异步读取一次真实代理设置，
// 如果这次慢读在 enableSystemProxy 写入之后才返回，会把「已开启」覆盖成「未开启」，
// 面板就会错误显示「加速未开启」。读之前记下序号，回来时序号变了就丢弃结果。
let writeSeq = 0;
let gitWriteSeq = 0;

async function readSystemProxyReal() {
  // 先试 reg.exe（快）
  try {
    const en = await regQuery('ProxyEnable');
    if (en !== null) {
      const sv = await regQuery('ProxyServer');
      const ov = await regQuery('ProxyOverride');
      cache.backend = 'reg';
      return { enable: String(en).replace(/^0x/i, '') !== '0' && parseInt(en, 16) !== 0, server: sv || '', override: ov || '' };
    }
  } catch { /* 落到 PowerShell */ }

  // PowerShell 兜底；失败时抛错，避免调用方把默认值当成真实配置备份下来
  const out = await ps(`
$p = Get-ItemProperty -Path '${KEY_PS}' -ErrorAction Stop
Write-Output (([int]$p.ProxyEnable).ToString() + '|' + [string]$p.ProxyServer + '|' + [string]$p.ProxyOverride)
`);
  const [en, sv, ov] = out.split('|');
  if (en === undefined) throw new Error('READ_EMPTY');
  cache.backend = 'powershell';
  return { enable: en.trim() === '1', server: sv || '', override: ov || '' };
}

async function readGitProxyReal() {
  const safe = async (k) => {
    try {
      const { stdout } = await execFileAsync(GIT, ['config', '--global', '--get', k], { timeout: 8000, windowsHide: true });
      return (stdout || '').trim();
    } catch { return ''; }
  };
  return { http: await safe('http.proxy'), https: await safe('https.proxy') };
}

// 对外：同步返回缓存，不阻塞
function getSystemProxy() { return { ...cache.system }; }
function getGitProxy() { return { ...cache.git }; }

async function refreshSystemProxy() {
  const seq = writeSeq;
  try {
    const fresh = await readSystemProxyReal();
    if (seq !== writeSeq) return cache.system; // 期间发生写入，丢弃这次过期读结果
    cache.system = fresh;
    cache.systemOk = true;
  } catch {
    if (seq === writeSeq) cache.systemOk = false;
  }
  cache.lastSystemRead = Date.now();
  cache.systemReady = true;
  return cache.system;
}

async function refreshGitProxy() {
  const seq = gitWriteSeq;
  const fresh = await readGitProxyReal();
  if (seq !== gitWriteSeq) return cache.git; // 期间发生写入，丢弃过期读结果
  cache.git = fresh;
  cache.lastGitRead = Date.now();
  cache.gitReady = true;
  return cache.git;
}

// 启动预热：并行读取，后台进行
function init() {
  refreshSystemProxy().catch(() => {});
  refreshGitProxy().catch(() => {});
}

// ---------------- 写入 ----------------
// 通知 WinINet 代理设置已变化（INTERNET_OPTION_SETTINGS_CHANGED=39 / REFRESH=37）。
// 只改注册表不会广播；已经开着的 Edge / Chrome 可能一直拿着旧代理配置，
// 表现就是「面板显示已加速、资源导航点开还是打不开」。开启与还原时都通知一次。
let notifyScript = null;
async function notifyProxyChanged() {
  try {
    if (!notifyScript) {
      notifyScript = [
        "Add-Type -Namespace WinInet -Name NativeMethods -MemberDefinition '[DllImport(\"wininet.dll\", SetLastError=true)] public static extern bool InternetSetOption(IntPtr hInternet, int dwOption, IntPtr lpBuffer, int dwBufferLength);'",
        '[WinInet.NativeMethods]::InternetSetOption([IntPtr]::Zero, 39, [IntPtr]::Zero, 0) | Out-Null',
        '[WinInet.NativeMethods]::InternetSetOption([IntPtr]::Zero, 37, [IntPtr]::Zero, 0) | Out-Null',
      ].join('\n');
    }
    await ps(notifyScript, 8000);
  } catch { /* 非致命：通知失败不影响代理注册表写入 */ }
}

async function writeProxy(enable, server, override) {
  writeSeq++; // 先占序号：让此前发起的慢读全部作废
  try {
    await regAdd('ProxyEnable', 'REG_DWORD', enable ? '1' : '0');
    if (server !== undefined) await regAdd('ProxyServer', 'REG_SZ', server);
    if (override !== undefined) await regAdd('ProxyOverride', 'REG_SZ', override);
    cache.backend = 'reg';
    await notifyProxyChanged();
    return true;
  } catch {
    // PowerShell 兜底（冷启动可能较慢，给予充足超时）
    // 仅写入明确传入的字段，避免误覆盖用户原有配置
    const esc = (s) => String(s).replace(/'/g, "''");
    const lines = [`Set-ItemProperty -Path '${KEY_PS}' -Name ProxyEnable -Value ${enable ? 1 : 0} -Type DWord`];
    if (server !== undefined) lines.push(`Set-ItemProperty -Path '${KEY_PS}' -Name ProxyServer -Value '${esc(server)}' -Type String`);
    if (override !== undefined) lines.push(`Set-ItemProperty -Path '${KEY_PS}' -Name ProxyOverride -Value '${esc(override)}' -Type String`);
    await ps(lines.join('\n'), 90000);
    cache.backend = 'powershell';
    await notifyProxyChanged();
    return true;
  }
}

async function enableSystemProxy(host, port) {
  const st = loadState();
  const selfAddr = `${host}:${port}`;
  // 首次开启时备份用户原有代理设置；仅在成功读到真实值时才备份
  if (st.sysProxyBackup === undefined) {
    if (!cache.systemOk) await refreshSystemProxy();
    if (cache.systemOk) {
      // 自识别：若当前设置已经指向本程序，说明是上次异常退出（强杀 / 断电）的残留。
      // 绝不能把它当成「用户原始配置」备份，否则还原时会把这个失效地址重新写回去。
      const isSelf = cache.system.enable && cache.system.server === selfAddr;
      st.sysProxyBackup = isSelf
        ? { enable: false, server: '', override: '127.0.0.1;<local>' }
        : { ...cache.system };
      saveState(st);
    }
  }
  await writeProxy(true, selfAddr, '<local>;127.*;10.*;172.16.*;192.168.*');
  cache.system = { enable: true, server: selfAddr, override: '<local>;127.*;10.*;172.16.*;192.168.*' };
  cache.systemOk = true;
  cache.lastSystemRead = Date.now();
  cache.systemReady = true;
  return getSystemProxy();
}

async function disableSystemProxy() {
  const st = loadState();
  let bk = st.sysProxyBackup;
  // 防御：备份值若正好是本程序地址，说明它已被污染，按「原本没有代理」处理
  if (bk && bk.server === `${CFG.PROXY_HOST}:${CFG.PROXY_PORT}`) {
    bk = { enable: false, server: '', override: '127.0.0.1;<local>' };
  }
  if (bk) {
    await writeProxy(!!bk.enable, bk.server || '', bk.override || '');
    cache.system = { enable: !!bk.enable, server: bk.server || '', override: bk.override || '' };
    delete st.sysProxyBackup;
    saveState(st);
  } else {
    // 无备份（原设置未知）：只关闭开关，不动用户原有的服务器/例外配置
    await writeProxy(false, undefined, undefined);
    cache.system = { ...cache.system, enable: false };
  }
  cache.lastSystemRead = Date.now();
  cache.systemReady = true;
  return getSystemProxy();
}

// 强制清除：用于异常退出后的自愈。不依赖任何备份，直接关掉代理开关并清空地址
async function forceClearSystemProxy() {
  await writeProxy(false, '', '127.0.0.1;<local>');
  cache.system = { enable: false, server: '', override: '127.0.0.1;<local>' };
  cache.systemOk = true;
  cache.lastSystemRead = Date.now();
  cache.systemReady = true;
  return getSystemProxy();
}

// ---------------- Git ----------------
async function gitSet(key, val) {
  gitWriteSeq++; // 先占序号：让此前发起的慢读全部作废
  if (val) await execFileAsync(GIT, ['config', '--global', key, val], { timeout: 8000, windowsHide: true });
  else {
    try { await execFileAsync(GIT, ['config', '--global', '--unset', key], { timeout: 8000, windowsHide: true }); }
    catch { /* 键不存在时非零退出，忽略 */ }
  }
}

async function enableGitProxy(host, port) {
  const st = loadState();
  if (st.gitProxyBackup === undefined) {
    if (!cache.gitReady) await refreshGitProxy();
    // 自识别：当前值已指向本程序 → 是上次异常退出的残留，不能当作原始配置
    const self = `:${port}`;
    const isSelf = (cache.git.http || '').includes(self) || (cache.git.https || '').includes(self);
    st.gitProxyBackup = isSelf ? { http: '', https: '' } : { ...cache.git };
    saveState(st);
  }
  const addr = `http://${host}:${port}`;
  await gitSet('http.proxy', addr);
  await gitSet('https.proxy', addr);
  cache.git = { http: addr, https: addr };
  cache.gitReady = true;
  return getGitProxy();
}

async function disableGitProxy() {
  const st = loadState();
  let bk = st.gitProxyBackup || {};
  // 防御：备份值指向本程序端口 → 已被污染，按「原本没有代理」处理
  const self = `:${CFG.PROXY_PORT}`;
  if ((bk.http || '').includes(self) || (bk.https || '').includes(self)) {
    bk = { http: '', https: '' };
  }
  await gitSet('http.proxy', bk.http || '');
  await gitSet('https.proxy', bk.https || '');
  cache.git = { http: bk.http || '', https: bk.https || '' };
  delete st.gitProxyBackup;
  saveState(st);
  cache.gitReady = true;
  return getGitProxy();
}

// ---------------- 连通性 ----------------
function checkProxyAlive(host, port, timeout = 1200) {
  const net = require('net');
  return new Promise((resolve) => {
    const s = net.connect({ host, port });
    const done = (v) => { try { s.destroy(); } catch {} resolve(v); };
    s.setTimeout(timeout, () => done(false));
    s.on('connect', () => done(true));
    s.on('error', () => done(false));
  });
}

module.exports = {
  init, getSystemProxy, refreshSystemProxy, enableSystemProxy, disableSystemProxy,
  forceClearSystemProxy,
  getGitProxy, refreshGitProxy, enableGitProxy, disableGitProxy,
  checkProxyAlive, loadState, saveState, cache,
};
