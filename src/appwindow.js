'use strict';
// 应用窗口管理：以浏览器 --app 模式打开独立窗口，关闭窗口 = 退出程序
//
// 为什么不能依赖 spawn 返回的 PID：
//   Chrome 启动时会把请求转交给真正的 browser 进程，spawn 拿到的可能只是个启动器，
//   它在窗口还开着的时候就已经退出了。实测直接监听 child 'exit' 完全失效。
//
// 采用三级判定：
//   1) 查出真实浏览器主进程 PID，每 2 秒探测存活 —— 主判据，点 X / Alt+F4 都会立即退出
//   2) 前端心跳超时 —— 兜底，防止进程残留但页面已崩
//   3) 启动失败检测 —— 窗口没起来时回退到默认浏览器，不至于让用户没法用
const { spawn, execFile } = require('child_process');
const fs = require('fs');
const path = require('path');
const CFG = require('./config');

const WINDOW_PROFILE = path.join(CFG.ROOT, 'runtime', 'window-profile');
// 应用窗口和资源链接窗口都强制走本地代理：不再依赖系统代理是否已被浏览器读到。
// 面板本身是 127.0.0.1，Chromium 默认绕过本地回环，不受该参数影响。
const PROXY_FLAG = `--proxy-server=http://${CFG.PROXY_HOST}:${CFG.PROXY_PORT}`;
const HEARTBEAT_TIMEOUT = 120 * 1000; // 页面最小化会被浏览器节流到约 1 分钟/次，留足余量
const PID_POLL_INTERVAL = 2000;

// 启动环境可能缺少 System32 的 PATH，显式使用绝对路径更稳
const POWERSHELL = (() => {
  const p = 'C:\\Windows\\System32\\WindowsPowerShell\\v1.0\\powershell.exe';
  try { if (fs.existsSync(p)) return p; } catch { /* 忽略 */ }
  return 'powershell.exe';
})();

const CANDIDATES = [
  process.env.ACCEL_BROWSER,
  'C:\\Program Files\\Google\\Chrome\\Application\\chrome.exe',
  'C:\\Program Files (x86)\\Google\\Chrome\\Application\\chrome.exe',
  'C:\\Program Files (x86)\\Microsoft\\Edge\\Application\\msedge.exe',
  'C:\\Program Files\\Microsoft\\Edge\\Application\\msedge.exe',
  'C:\\Program Files\\Chromium\\Application\\chrome.exe',
].filter(Boolean);

const state = {
  exe: null,
  child: null,
  browserPid: 0,
  marker: '',
  everAlive: false,
  lastBeat: 0,
  launchedAt: 0,
  closedReason: null,
  onClosed: null,
  watchdog: null,
  pidTimer: null,
};

function findBrowser() {
  for (const p of CANDIDATES) {
    try { if (fs.existsSync(p)) return p; } catch { /* 忽略 */ }
  }
  return null;
}

// 独立配置目录：保证是我们独占的进程树（否则会并进用户已开的浏览器实例，
// 窗口关闭后进程不退出），同时不污染用户自己的书签 / 历史 / 扩展
function prepareProfile() {
  try {
    if (!fs.existsSync(WINDOW_PROFILE)) fs.mkdirSync(WINDOW_PROFILE, { recursive: true });
    // 上次异常退出可能留下「未正常关闭」标记，改掉可避免窗口出现恢复提示条
    const prefs = path.join(WINDOW_PROFILE, 'Default', 'Preferences');
    if (fs.existsSync(prefs)) {
      const raw = fs.readFileSync(prefs, 'utf8');
      if (raw.includes('"exit_type":"Crashed"')) {
        fs.writeFileSync(prefs, raw.replace(/"exit_type":"Crashed"/g, '"exit_type":"Normal"'), 'utf8');
      }
    }
  } catch { /* 非致命 */ }
}

// 查询真正承载窗口的浏览器主进程（命令行带我们的 profile、且不是子进程）
function queryBrowserPid(marker) {
  return new Promise((resolve) => {
    // 只认本次启动带标记的进程：刚退出后立刻重开时，上一次的窗口进程可能还没退干净，
    // 若误把它当成自己的窗口，它一消失就会触发 WINDOW_CLOSED 把新实例关掉。
    const ps = '$p = Get-CimInstance Win32_Process -Filter "Name=\'chrome.exe\' OR Name=\'msedge.exe\'" -ErrorAction SilentlyContinue | '
      + `Where-Object { $_.CommandLine -like '*window-profile*' -and $_.CommandLine -like '*${marker}*' -and $_.CommandLine -notlike '*--type=*' } | `
      + 'Select-Object -First 1 -ExpandProperty ProcessId; if ($p) { $p }';
    execFile(POWERSHELL, ['-NoProfile', '-NonInteractive', '-Command', ps],
      { timeout: 20000, windowsHide: true }, (err, stdout) => {
        const pid = parseInt(String(stdout || '').trim(), 10);
        resolve(Number.isInteger(pid) && pid > 0 ? pid : 0);
      });
  });
}

function checkPid() {
  if (state.closedReason || !state.browserPid) return;
  let alive = true;
  try {
    process.kill(state.browserPid, 0);
  } catch (e) {
    // EPERM 表示进程存在但无权限探测，仍视为存活；只有 ESRCH 才是真的没了
    if (e.code === 'ESRCH') alive = false;
  }
  if (!alive) fire('WINDOW_CLOSED');
}

function startPidWatch() {
  let tries = 0;
  const find = async () => {
    if (state.closedReason || state.browserPid) return;
    const pid = await queryBrowserPid(state.marker);
    if (state.closedReason) return;
    if (pid) {
      state.browserPid = pid;
      state.pidTimer = setInterval(checkPid, PID_POLL_INTERVAL);
      if (state.pidTimer.unref) state.pidTimer.unref();
      console.log(`[window] 窗口进程 PID=${pid}，已开始监听关闭事件`);
      return;
    }
    // 窗口刚起来时进程可能还没完全就绪，重试几次
    if (++tries < 10) setTimeout(find, 1500);
    else console.log('[window] 未能定位窗口进程，改用心跳判定关闭');
  };
  find();
}

/**
 * 打开应用窗口
 * @param {string} url 面板地址
 * @param {(reason:string)=>void} onClosed 窗口关闭 / 启动失败回调
 */
function launch(url, onClosed) {
  const exe = findBrowser();
  if (!exe) return { ok: false, reason: 'NO_BROWSER' };

  prepareProfile();
  state.exe = exe;
  state.onClosed = onClosed;
  state.launchedAt = Date.now();
  state.marker = `accelerator-run=${Date.now()}-${process.pid}`;

  const args = [
    `--app=${url}`,
    `--user-data-dir=${WINDOW_PROFILE}`,
    PROXY_FLAG,
    `--${state.marker}`,
    '--no-first-run',
    '--no-default-browser-check',
    '--disable-background-mode',        // 关键：关闭窗口后主进程不再常驻
    '--disable-sync',
    '--disable-restore-session-state',
    '--hide-crash-restore-bubble',
    '--disable-features=Translate,MediaRouter,OptimizationHints,CalculateNativeWinOcclusion',
    '--window-size=1200,900',
  ];

  let child;
  try {
    child = spawn(exe, args, { stdio: 'ignore', windowsHide: false, detached: false });
  } catch (e) {
    return { ok: false, reason: 'SPAWN_FAILED:' + e.message };
  }
  state.child = child;

  child.on('error', () => { if (!state.everAlive) fire('LAUNCH_FAILED'); });

  // 这里只用于「窗口压根没起来」的判定，绝不能用它判断窗口关闭（见文件头说明）
  child.on('exit', () => {
    setTimeout(() => { if (!state.everAlive && !state.browserPid) fire('LAUNCH_FAILED'); }, 6000);
  });

  startPidWatch();

  state.watchdog = setInterval(() => {
    if (!state.everAlive) return;
    if (Date.now() - state.lastBeat > HEARTBEAT_TIMEOUT) fire('HEARTBEAT_TIMEOUT');
  }, 15000);
  if (state.watchdog.unref) state.watchdog.unref();

  return { ok: true, exe };
}

function beat() {
  state.everAlive = true;
  state.lastBeat = Date.now();
}

function fire(reason) {
  if (state.closedReason) return;
  state.closedReason = reason;
  try { clearInterval(state.watchdog); } catch { /* 忽略 */ }
  try { clearInterval(state.pidTimer); } catch { /* 忽略 */ }
  try { if (state.onClosed) state.onClosed(reason); } catch { /* 忽略 */ }
}

function isAlive() { return state.everAlive && !state.closedReason; }

function stop() {
  try { clearInterval(state.watchdog); } catch { /* 忽略 */ }
  try { clearInterval(state.pidTimer); } catch { /* 忽略 */ }
  // 先关掉我们独占的窗口进程，避免用户点「退出程序」后留下一个连不上的空白页
  if (state.browserPid) {
    try { process.kill(state.browserPid); } catch { /* 忽略 */ }
  }
  if (state.child) {
    try { state.child.kill(); } catch { /* 忽略 */ }
  }
}

/**
 * 在加速器自己的浏览器窗口里打开资源链接。
 * 复用 window-profile（= 同一个强制走代理的浏览器进程 / 同一份 GitHub 登录态）：
 *   - 主窗口还开着：新进程会把 --app=url 转交给现有浏览器，在同一个进程里开新窗口；
 *   - 主窗口没起来：带 --proxy-server 新起一个进程，同样走加速通道。
 * 这样即使系统里的 Edge/Chrome 早就开着、没读到系统代理，资源导航也能打开。
 * @param {string} url
 * @returns {Promise<{ok:boolean, reason?:string}>}
 */
function openResource(url) {
  return new Promise((resolve) => {
    if (!/^https?:\/\//i.test(String(url || ''))) return resolve({ ok: false, reason: 'BAD_URL' });
    const exe = state.exe || findBrowser();
    if (!exe) return resolve({ ok: false, reason: 'NO_BROWSER' });
    prepareProfile();
    const args = [
      `--app=${url}`,
      `--user-data-dir=${WINDOW_PROFILE}`,
      PROXY_FLAG,
      '--no-first-run',
      '--no-default-browser-check',
      '--disable-background-mode',
      '--disable-sync',
      '--hide-crash-restore-bubble',
      '--disable-features=Translate,MediaRouter,OptimizationHints',
      '--window-size=1200,900',
    ];
    let child;
    try {
      child = spawn(exe, args, { stdio: 'ignore', windowsHide: false, detached: false });
    } catch (e) {
      return resolve({ ok: false, reason: 'SPAWN_FAILED' });
    }
    let settled = false;
    const done = (r) => { if (!settled) { settled = true; resolve(r); } };
    child.once('error', () => done({ ok: false, reason: 'SPAWN_FAILED' }));
    child.once('spawn', () => done({ ok: true }));
    // 若只是把请求转交给现有浏览器，这个子进程会自行退出，不参与生命周期判定
    try { child.unref(); } catch { /* 忽略 */ }
    setTimeout(() => done({ ok: true }), 800);
  });
}

module.exports = { launch, beat, isAlive, stop, findBrowser, openResource, WINDOW_PROFILE };
