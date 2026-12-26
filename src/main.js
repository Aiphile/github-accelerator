'use strict';
// 入口：启动加速代理 + 本地控制面板 + 应用窗口
//
// 生命周期约定（用户视角，v1.4.2 起）：
//   双击快捷方式 → 界面自动弹出，加速自动开启
//   最小化窗口 / 点右上角 × → 只是收进右下角托盘，加速继续跑（不再等于退出）
//   真正退出 → 托盘右键「退出程序」，那时才还原代理与 Git 配置、结束后台进程
const http = require('http');
const fs = require('fs');
const path = require('path');
const net = require('net');
const tls = require('tls');
const { exec, spawn } = require('child_process');
const CFG = require('./config');
const { AcceleratorProxy } = require('./proxy');
const sys = require('./sysproxy');
const appwin = require('./appwindow');
const tray = require('./tray');

const WEB_DIR = path.join(__dirname, 'web');
const MIME = {
  '.html': 'text/html; charset=utf-8',
  '.css': 'text/css; charset=utf-8',
  '.js': 'application/javascript; charset=utf-8',
  '.svg': 'image/svg+xml',
  '.png': 'image/png',
  '.ico': 'image/x-icon',
  '.json': 'application/json; charset=utf-8',
};

const RT_DIR = path.join(CFG.ROOT, 'runtime');
const PID_FILE = path.join(RT_DIR, 'pid.txt');

// ---------------- 日志重定向 ----------------
// 无窗口启动时 stdout 是无效句柄，直接写会抛错；统一落到 runtime/app.log 便于排查
(function setupLog() {
  // 只有显式要求时才输出到控制台；其余情况（含 conhost 无窗口启动）
  // 一律写入文件，否则 stdout 是失效句柄，日志会全部丢失
  if (process.env.ACCEL_CONSOLE === '1') return;
  try {
    if (!fs.existsSync(RT_DIR)) fs.mkdirSync(RT_DIR, { recursive: true });
    const logFile = path.join(RT_DIR, 'app.log');
    try {
      if (fs.statSync(logFile).size > 512 * 1024) fs.renameSync(logFile, path.join(RT_DIR, 'app.old.log'));
    } catch { /* 首次运行无文件 */ }
    const stream = fs.createWriteStream(logFile, { flags: 'a' });
    const hook = (s) => { try { stream.write(s); } catch { /* 忽略 */ } };
    process.stdout.write = hook;
    process.stderr.write = hook;
    hook(`\n===== ${new Date().toLocaleString('zh-CN', { hour12: false })} 启动 pid=${process.pid} =====\n`);
  } catch { /* 非致命 */ }
})();

const proxy = new AcceleratorProxy();

function sendJSON(res, code, obj) {
  const body = JSON.stringify(obj);
  res.writeHead(code, { 'Content-Type': 'application/json; charset=utf-8', 'Cache-Control': 'no-store' });
  res.end(body);
}

function readBody(req) {
  return new Promise((resolve) => {
    let b = '';
    req.on('data', (c) => { b += c; if (b.length > 1e6) req.destroy(); });
    req.on('end', () => { try { resolve(b ? JSON.parse(b) : {}); } catch { resolve({}); } });
  });
}

// 用 Edge 打开外部网址（面板里的链接默认交给 Edge，而不是系统默认浏览器）
function findEdge() {
  const candidates = [];
  const pf86 = process.env['PROGRAMFILES(X86)'] || '';
  const pf64 = process.env.ProgramW6432 || process.env.PROGRAMFILES || '';
  if (pf86) candidates.push(path.join(pf86, 'Microsoft', 'Edge', 'Application', 'msedge.exe'));
  if (pf64) candidates.push(path.join(pf64, 'Microsoft', 'Edge', 'Application', 'msedge.exe'));
  candidates.push('C:\\Program Files (x86)\\Microsoft\\Edge\\Application\\msedge.exe');
  candidates.push('C:\\Program Files\\Microsoft\\Edge\\Application\\msedge.exe');
  for (const p of candidates) {
    try { if (fs.existsSync(p)) return p; } catch { /* 继续 */ }
  }
  return null;
}

function openInEdge(url) {
  if (!/^https?:\/\//i.test(url)) throw new Error('仅支持 http/https 链接');
  const edge = findEdge();
  if (!edge) throw new Error('未找到 Edge 浏览器');
  const child = spawn(edge, [url], { detached: true, stdio: 'ignore', windowsHide: true });
  child.on('error', () => { /* 忽略：Edge 已在运行时会由它接管 */ });
  child.unref();
  return true;
}

function serveStatic(req, res) {
  let rel = decodeURIComponent(req.url.split('?')[0]);
  if (rel === '/' || rel === '') rel = '/index.html';
  const file = path.join(WEB_DIR, path.normalize(rel).replace(/^(\.\.[/\\])+/, ''));
  if (!file.startsWith(WEB_DIR)) { res.writeHead(403).end('Forbidden'); return; }
  fs.readFile(file, (err, data) => {
    if (err) { res.writeHead(404, { 'Content-Type': 'text/plain; charset=utf-8' }).end('Not Found'); return; }
    res.writeHead(200, {
      'Content-Type': MIME[path.extname(file).toLowerCase()] || 'application/octet-stream',
      'Cache-Control': 'no-store',
    });
    res.end(data);
  });
}

// 通过本地代理实际访问 host:port，做「端到端」验证：
//   1) CONNECT 隧道建立
//   2) 隧道内完成 TLS 握手并校验证书（SNI = host）
//   3) 发 HEAD / 拿到真实 HTTP 响应
// 只判断 CONNECT 200 会把「TCP 能连上、实际是黑洞的 IP」误判为通过（实测 57.155.223.240）。
function testThroughProxy(host = 'github.com', port = 443) {
  return new Promise((resolve) => {
    const t0 = Date.now();
    const deadline = t0 + (CFG.TEST_TIMEOUT || 22000);
    const sock = net.connect({ host: CFG.PROXY_HOST, port: CFG.PROXY_PORT });
    let cur = sock;
    let done = false;
    let headBuf = '';
    let hard = null;

    // 剩余时间统一从这里取，保证总时长不超过 TEST_TIMEOUT
    const left = () => Math.max(1000, deadline - Date.now());
    const finish = (ok, stage, extra = {}) => {
      if (done) return;
      done = true;
      try { clearTimeout(hard); } catch { /* 忽略 */ }
      try { cur.destroy(); } catch { /* 忽略 */ }
      try { sock.destroy(); } catch { /* 忽略 */ }
      resolve({ ok, ms: Date.now() - t0, stage, ...extra });
    };

    // 兜底总闸：某些节点能完成 TLS 却永不回包，单靠 socket 超时可能不触发，
    // 这里用独立定时器保证检测一定结束（否则面板会一直停在「检测中」）。
    hard = setTimeout(() => finish(false, 'TEST_TIMEOUT'), left() + 2000);
    if (hard.unref) hard.unref();

    const onTunnelData = (chunk) => {
      headBuf += chunk.toString('latin1');
      const end = headBuf.indexOf('\r\n\r\n');
      if (end === -1) return;
      const statusLine = headBuf.slice(0, end).split('\r\n')[0] || '';
      if (!/^HTTP\/1\.[01] 200/.test(statusLine)) return finish(false, statusLine || 'BAD_RESPONSE');

      // 隧道建立后继续验证真实站点流量：握手 + HTTP 响应
      sock.removeListener('data', onTunnelData);
      sock.setTimeout(0);

      let tlsSock;
      try {
        tlsSock = tls.connect({ socket: sock, servername: host, rejectUnauthorized: true });
      } catch (e) {
        return finish(false, 'TLS_ERROR', { error: e.message });
      }
      cur = tlsSock;
      // 单个节点 10 秒内握手不完成就判定黑洞；期间代理会在 2.5 秒无回包时切换备用候选
      tlsSock.setTimeout(Math.min(10000, left()), () => finish(false, 'TLS_TIMEOUT'));
      tlsSock.on('error', (e) => finish(false, e.code || 'TLS_ERROR'));

      tlsSock.on('secureConnect', () => {
        if (!tlsSock.authorized) return finish(false, 'CERT_INVALID', { error: tlsSock.authorizationError });
        let resp = '';
        tlsSock.setTimeout(Math.min(8000, left()), () => finish(false, 'HTTP_TIMEOUT'));
        tlsSock.on('data', (d) => {
          resp += d.toString('latin1');
          const nl = resp.indexOf('\r\n');
          if (nl === -1) return;
          const code = parseInt(resp.slice(0, nl).split(' ')[1], 10) || 0;
          // GitHub 主站：2xx/3xx 视为可用；学术站点放宽到 <500（Cloudflare 可能返回 403）
          const okStatus = host === 'github.com' || host.endsWith('.github.com')
            ? (code >= 200 && code < 400)
            : (code >= 200 && code < 500);
          finish(okStatus, okStatus ? 'VERIFIED' : 'BAD_STATUS', { http: code });
        });
        tlsSock.write(
          `HEAD / HTTP/1.1\r\nHost: ${host}\r\n` +
          'User-Agent: Mozilla/5.0 (compatible; GitHubAccelerator/1.0)\r\n' +
          'Accept: */*\r\nConnection: close\r\n\r\n'
        );
      });
    };

    sock.setTimeout(left(), () => finish(false, 'CONNECT_TIMEOUT'));
    sock.on('error', (e) => finish(false, e.code || 'ERR'));
    sock.on('connect', () => {
      sock.write(`CONNECT ${host}:${port} HTTP/1.1\r\nHost: ${host}:${port}\r\n\r\n`);
    });
    sock.on('data', onTunnelData);
  });
}

// ---------------- 连通性检测 ----------------
// 只在软件启动时自动测一次；之后不再后台轮询，
// 需要复测时由用户点面板上的「重新检测」触发，避免持续占用链路。
const selfTest = { running: false, at: 0, result: null, pending: null, source: '' };

function runSelfTest(source = 'auto') {
  if (selfTest.running) return selfTest.pending;
  selfTest.running = true;
  selfTest.source = source;
  const startedAt = Date.now();

  selfTest.pending = (async () => {
    const [gh, ac] = await Promise.all([
      testThroughProxy('github.com'),
      testThroughProxy('www.pnas.org'),
    ]);
    const result = {
      ...gh,
      academic: { host: 'www.pnas.org', ...ac },
      source,
      startedAt,
    };
    selfTest.result = result;
    selfTest.at = Date.now();
    selfTest.running = false;
    console.log(`[test] ${source} ${result.ok ? 'OK' : result.stage} ${result.ms}ms`
      + ` / 学术 ${ac.ok ? ac.ms + 'ms' : ac.stage}`);
    return result;
  })().catch((e) => {
    selfTest.running = false;
    selfTest.at = Date.now();
    selfTest.result = {
      ok: false, ms: Date.now() - startedAt, stage: 'TEST_ERROR',
      error: e.message, academic: null, source, startedAt,
    };
    return selfTest.result;
  });

  return selfTest.pending;
}

async function buildStatus() {
  const alive = await sys.checkProxyAlive(CFG.PROXY_HOST, CFG.PROXY_PORT);
  const systemProxy = sys.getSystemProxy();
  const gitProxy = sys.getGitProxy();
  return {
    ok: true,
    version: '1.4.3',
    node: process.version,
    platform: process.platform,
    window: { alive: appwin.isAlive(), tray: tray.isRunning() },
    proxy: {
      running: alive,
      host: CFG.PROXY_HOST,
      port: CFG.PROXY_PORT,
      uptime: proxy.stats.startedAt ? Date.now() - proxy.stats.startedAt : 0,
    },
    system: systemProxy,
    git: gitProxy,
    stats: {
      total: proxy.stats.total,
      active: proxy.stats.active,
      accelerated: proxy.stats.accelerated,
      passthrough: proxy.stats.passthrough,
      failed: proxy.stats.failed,
      bytesUp: proxy.stats.bytesUp,
      bytesDown: proxy.stats.bytesDown,
    },
    resolver: {
      queries: proxy.resolver.stats.queries,
      hits: proxy.resolver.stats.hits,
      misses: proxy.resolver.stats.misses,
      servers: proxy.resolver.snapshot(),
    },
    logs: proxy.stats.recent.slice(-15),
    limited: CFG.LIMITED_DOMAINS,
    test: {
      running: selfTest.running,
      at: selfTest.at,
      result: selfTest.result,
    },
  };
}

// 一键恢复：把系统代理从「本程序」摘掉，优先还原用户原配置，失败则强制清空。
async function restoreNetworkNow() {
  const self = `${CFG.PROXY_HOST}:${CFG.PROXY_PORT}`;
  const cur = await sys.refreshSystemProxy().catch(() => sys.getSystemProxy());
  if (cur.enable && cur.server === self) {
    const st = sys.loadState();
    if (st.sysProxyBackup !== undefined) await sys.disableSystemProxy().catch(() => {});
    else await sys.forceClearSystemProxy().catch(() => {});
  } else {
    await sys.disableSystemProxy().catch(() => {});
  }
  const after = await sys.refreshSystemProxy().catch(() => sys.getSystemProxy());
  if (after.enable && after.server === self) await sys.forceClearSystemProxy().catch(() => {});
  await sys.disableGitProxy().catch(() => {});
  return { system: sys.getSystemProxy(), git: sys.getGitProxy() };
}

const routes = {
  'GET /api/status': async (req, res) => sendJSON(res, 200, await buildStatus()),

  // 前端心跳：窗口活着就一直在发，停了就说明界面被关了
  'POST /api/heartbeat': async (req, res) => {
    appwin.beat();
    sendJSON(res, 200, { ok: true });
  },

  'POST /api/proxy/on': async (req, res) => {
    if (!(await sys.checkProxyAlive(CFG.PROXY_HOST, CFG.PROXY_PORT))) {
      return sendJSON(res, 500, { ok: false, error: '本地代理未运行' });
    }
    await sys.enableSystemProxy(CFG.PROXY_HOST, CFG.PROXY_PORT);
    sendJSON(res, 200, { ok: true, system: await sys.getSystemProxy() });
  },

  'POST /api/proxy/off': async (req, res) => {
    const r = await sys.disableSystemProxy();
    sendJSON(res, 200, { ok: true, system: r });
  },

  'POST /api/restore': async (req, res) => {
    try {
      const r = await restoreNetworkNow();
      sendJSON(res, 200, { ok: true, ...r });
    } catch (e) {
      sendJSON(res, 500, { ok: false, error: e.message });
    }
  },

  'POST /api/git/on': async (req, res) => {
    await sys.enableGitProxy(CFG.PROXY_HOST, CFG.PROXY_PORT);
    sendJSON(res, 200, { ok: true, git: await sys.getGitProxy() });
  },

  'POST /api/git/off': async (req, res) => {
    await sys.disableGitProxy();
    sendJSON(res, 200, { ok: true, git: await sys.getGitProxy() });
  },

  'POST /api/refresh': async (req, res) => {
    const body = await readBody(req);
    if (body.host) {
      const e = await proxy.resolver.refresh(body.host);
      return sendJSON(res, 200, { ok: true, host: body.host, entry: e });
    }
    await proxy.resolver.refreshAll();
    sendJSON(res, 200, { ok: true, servers: proxy.resolver.snapshot() });
  },

  'POST /api/test': async (req, res) => {
    // 手动检测与启动自检共用同一流程：GitHub 主站 + 一个学术站点
    const r = await runSelfTest('manual');
    sendJSON(res, 200, r);
  },

  // 资源链接优先在加速器自己的窗口里打开（复用带 --proxy-server 的 window-profile），
  // 不依赖系统里早已开着的 Edge/Chrome 是否刷新了系统代理；只有找不到浏览器时才回退系统 Edge。
  'POST /api/open': async (req, res) => {
    const body = await readBody(req);
    const url = String(body.url || '');
    const r = await appwin.openResource(url);
    if (r.ok) return sendJSON(res, 200, { ok: true, via: 'window' });
    try {
      openInEdge(url);
      sendJSON(res, 200, { ok: true, via: 'edge' });
    } catch (e) {
      sendJSON(res, 400, { ok: false, error: e.message });
    }
  },

  'POST /api/shutdown': async (req, res) => {
    sendJSON(res, 200, { ok: true });
    setTimeout(() => shutdown('USER_QUIT'), 200);
  },

  // ---------------- 托盘（v1.4.2） ----------------
  // 面板「收进托盘」：交给 tray-agent 把窗口 SW_HIDE，界面消失、加速继续
  'POST /api/tray/hide': async (req, res) => {
    if (!tray.isRunning()) return sendJSON(res, 503, { ok: false, error: 'NO_TRAY' });
    tray.setCmd('hide');
    sendJSON(res, 200, { ok: true });
  },

  // 「显示主界面」：窗口还在（只是藏着）→ 让助手还原；窗口已被 × 关掉 → 这里重新拉起
  'POST /api/tray/show': async (req, res) => {
    if (appwin.isAlive()) {
      if (tray.isRunning()) tray.setCmd('show');
      return sendJSON(res, 200, { ok: true, mode: 'cmd' });
    }
    openPanelWindow();
    sendJSON(res, 200, { ok: true, mode: 'relaunch' });
  },

  // 托盘「退出程序」：真正退出，唯一会还原系统设置并结束进程的入口
  'POST /api/tray/quit': async (req, res) => {
    sendJSON(res, 200, { ok: true });
    setTimeout(() => shutdown('TRAY_QUIT'), 300);
  },

  // 托盘助手轮询：取回待执行命令，同时充当它的存活心跳
  'GET /api/tray/state': async (req, res) => {
    tray.touch();
    const systemProxy = sys.getSystemProxy();
    const on = !!(systemProxy && systemProxy.enable);
    sendJSON(res, 200, {
      ok: true,
      cmd: tray.takeCmd(),
      winPid: appwin.pid(),
      windowAlive: appwin.isAlive(),
      label: on ? '加速中' : '加速已暂停',
      proxyOn: on,
    });
  },

  // 开机自启：查询当前是否开启
  'GET /api/autostart': async (req, res) => {
    sendJSON(res, 200, { enabled: getAutostart() });
  },

  // 开机自启：开 / 关（body: { enabled: true|false }）
  'POST /api/autostart': async (req, res) => {
    const body = await readBody(req);
    try {
      const enabled = setAutostart(!!body.enabled);
      sendJSON(res, 200, { ok: true, enabled });
    } catch (e) {
      sendJSON(res, 500, { ok: false, error: e.message });
    }
  },
};

const web = http.createServer(async (req, res) => {
  const url = req.url.split('?')[0];
  const key = `${req.method} ${url}`;
  if (routes[key]) {
    try { await routes[key](req, res); }
    catch (e) { sendJSON(res, 500, { ok: false, error: e.message }); }
    return;
  }
  if (url.startsWith('/api/')) return sendJSON(res, 404, { ok: false, error: 'Not Found' });
  serveStatic(req, res);
});

// ---------------- 退出：还原一切 ----------------
let quitting = false;
async function shutdown(reason) {
  if (quitting) return;
  quitting = true;
  console.log(`[exit] 退出原因: ${reason}，正在还原系统设置...`);
  const t0 = Date.now();
  const mark = (s) => console.log(`[exit] ${s} (${Date.now() - t0}ms)`);
  appwin.stop();
  // 先让托盘图标消失，避免退出过程中还留着可点的入口
  try { tray.stop(); } catch { /* 忽略 */ }
  mark('界面与托盘已关闭');
  // 必须串行：两个还原函数各自「读 state → 改 → 写 state」，
  // 并行会互相覆盖，导致某一份备份丢失、配置残留
  await sys.disableSystemProxy().catch(() => {});
  mark('系统代理已还原');
  await sys.disableGitProxy().catch(() => {});
  mark('Git 代理已还原');
  try { await proxy.close(); } catch { /* 忽略 */ }
  mark('本地代理已停止');
  try { fs.unlinkSync(PID_FILE); } catch { /* 忽略 */ }
  console.log('[exit] 已还原，退出');
  setTimeout(() => process.exit(0), 100);
}

// ---------------- 单实例检查 ----------------
function portInUse(port) {
  return new Promise((resolve) => {
    const s = net.connect({ host: CFG.PROXY_HOST, port });
    const done = (v) => { try { s.destroy(); } catch { /* 忽略 */ } resolve(v); };
    s.setTimeout(800, () => done(false));
    s.on('connect', () => done(true));
    s.on('error', () => done(false));
  });
}

// 清理上次异常退出（断电 / 强杀 / 崩溃）留下的代理配置
// 调用时机在单实例检查之后：此刻端口一定没有监听，所以「代理指向本程序」必然是残留
async function recoverStale() {
  try {
    await sys.refreshSystemProxy().catch(() => {});
    const cur = sys.getSystemProxy();
    const st = sys.loadState();
    const pointsToUs = cur.enable && cur.server === `${CFG.PROXY_HOST}:${CFG.PROXY_PORT}`;
    const hasBackup = st.sysProxyBackup !== undefined || st.gitProxyBackup !== undefined;
    if (!pointsToUs && !hasBackup) return;

    console.log('[recover] 检测到上次异常退出残留，正在修复（避免断网）');
    if (pointsToUs) {
      // 关键：此时代理指向一个没人监听的端口，等于全系统断网。
      // 不依赖备份文件，直接强制清空，保证用户立刻能上网
      await sys.forceClearSystemProxy().catch(() => {});
    } else if (st.sysProxyBackup !== undefined) {
      await sys.disableSystemProxy().catch(() => {});
    }
    if (st.gitProxyBackup !== undefined) await sys.disableGitProxy().catch(() => {});
  } catch { /* 非致命 */ }
}

function openFallbackBrowser(url) {
  const cmd = process.platform === 'win32'
    ? `start "" "${url}"`
    : process.platform === 'darwin' ? `open "${url}"` : `xdg-open "${url}"`;
  exec(cmd, { windowsHide: true }, () => {});
}

// 第二次双击快捷方式：让已在运行的实例把界面显示出来（窗口可能收在托盘里）
function wakeExisting() {
  return new Promise((resolve) => {
    let settled = false;
    const done = () => { if (!settled) { settled = true; resolve(); } };
    let req;
    try {
      req = http.request({
        host: CFG.PROXY_HOST, port: CFG.WEB_PORT, path: '/api/tray/show', method: 'POST', timeout: 2000,
      }, (res) => { res.resume(); res.on('end', done); });
    } catch { return done(); }
    req.on('error', done);
    req.on('timeout', () => { try { req.destroy(); } catch { /* 忽略 */ } done(); });
    req.end();
    setTimeout(done, 2500);
  });
}

// 打开控制面板窗口。
// 生命周期约定：关窗 / 最小化只收进托盘，加速继续跑；托盘不可用时才退回「关窗 = 退出」。
function openPanelWindow() {
  const url = `http://${CFG.PROXY_HOST}:${CFG.WEB_PORT}`;
  const r = appwin.launch(url, (reason) => {
    if (reason === 'WINDOW_CLOSED' || reason === 'HEARTBEAT_TIMEOUT') {
      if (tray.isRunning()) return enterTray(reason);
      shutdown(reason);
    } else {
      console.log('[window] 应用窗口启动失败:', reason);
      // 托盘常驻期间重开失败：不要弹外部浏览器，留在托盘让用户再点一次
      if (tray.isRunning() && appwin.hadWindow()) {
        tray.setCmd('winfail');
        return;
      }
      console.log('[window] → 改用默认浏览器');
      openFallbackBrowser(url);
    }
  });
  if (!r.ok) {
    console.log('[window] 未找到可用浏览器:', r.reason, '→ 改用默认浏览器');
    openFallbackBrowser(url);
  } else {
    console.log('[window] 应用窗口已打开:', r.exe);
  }
}

// 窗口没了（点 ×、Alt+F4，或页面失联）：转成托盘常驻，
// 代理继续跑；托盘菜单「显示主界面」随时能把窗口拉回来。
function enterTray(reason) {
  console.log(`[tray] 窗口已关闭（${reason}），转入托盘常驻，加速继续运行`);
  tray.setCmd('closed');
}

// ---------------- 开机自启（可选开关） ----------------
// 机制：程序目录下预置一个自启模板 .lnk（runtime/autostart.lnk），
// 「开启」= 把模板复制到 Windows 启动文件夹，「关闭」= 删除启动文件夹里的 .lnk。
// 纯文件复制/删除，node 原生完成，不依赖 Python / COM / PowerShell，零权限要求。
const AUTOSTART_NAME = '网络加速器.lnk';
function autostartDir() {
  const appdata = process.env.APPDATA || '';
  return path.join(appdata, 'Microsoft', 'Windows', 'Start Menu', 'Programs', 'Startup');
}
function autostartTemplate() {
  return path.join(RT_DIR, 'autostart.lnk');
}
function autostartLink() {
  return path.join(autostartDir(), AUTOSTART_NAME);
}
function getAutostart() {
  try { return fs.existsSync(autostartLink()); } catch { return false; }
}
function setAutostart(enabled) {
  const link = autostartLink();
  if (enabled) {
    const tpl = autostartTemplate();
    if (!fs.existsSync(tpl)) throw new Error('自启模板缺失，请重新生成');
    fs.copyFileSync(tpl, link);
  } else {
    try { fs.unlinkSync(link); } catch { /* 已不存在 */ }
  }
  return getAutostart();
}

(async () => {
  console.log('网络加速器 v1.4.3  (GitHub + 学术文献 + USDA 报告)');

  // 已有实例在运行：不再启动第二份，避免两份实例互相覆盖代理配置；
  // 但要顺手把它的界面拉出来——窗口可能正收在托盘里。
  if (await portInUse(CFG.WEB_PORT)) {
    console.log('[skip] 检测到已有实例在运行，正在唤起它的界面');
    await wakeExisting();
    process.exit(0);
  }

  await recoverStale();

  try {
    if (!fs.existsSync(RT_DIR)) fs.mkdirSync(RT_DIR, { recursive: true });
    fs.writeFileSync(PID_FILE, String(process.pid), 'utf8');
  } catch { /* 非致命 */ }

  sys.init();

  await proxy.listen();
  proxy.resolver.startAutoRefresh();

  setInterval(() => {
    sys.refreshSystemProxy().catch(() => {});
    sys.refreshGitProxy().catch(() => {});
  }, 60000).unref();

  // 预热优选，让用户打开面板时数据已经在了。
  // 启动瞬间只探测 github.com 一个域名（并只用 2 个候选跑第一波），
  // 其余 GitHub 域名和资料站点等 3 秒后顺序预热 / 访问时按需解析，
  // 避免启动瞬间并发多次 TLS 握手触发链路限流，反而把 GitHub 探测成全部超时。
  proxy.resolver.refreshAll(['github.com']).catch(() => {});

  // 学术站点预热：只挑最常用的几个后台测，不阻塞启动。
  // 这样首次访问这些站点时缓存已热，不必等待测速。
  const WARM_HOSTS = ['api.github.com', 'codeload.github.com',
    'www.pnas.org', 'www.biorxiv.org', 'dl.acm.org', 'www.cambridge.org',
    'www.nejm.org', 'www.tandfonline.com', 'www.frontiersin.org', 'core.ac.uk',
    'www.ers.usda.gov', 'www.nass.usda.gov', 'quickstats.nass.usda.gov', 'apps.fas.usda.gov'];
  setTimeout(() => {
    WARM_HOSTS.reduce((chain, h) => chain.then(() => proxy.resolver.pick(h).catch(() => {})),
      Promise.resolve());
  }, 3000).unref();

  await new Promise((resolve) => web.listen(CFG.WEB_PORT, CFG.PROXY_HOST, resolve));
  const url = `http://${CFG.PROXY_HOST}:${CFG.WEB_PORT}`;
  console.log(`[web] 面板地址: ${url}`);

  // 托盘助手要在开窗前起来，这样用户第一次最小化就能直接收进右下角
  tray.start();

  // ---- 自动开启加速 ----
  // 先同步读一次真实代理设置，确保「原配置备份」是准确的，再动手写
  await sys.refreshSystemProxy().catch(() => {});
  await sys.refreshGitProxy().catch(() => {});
  try {
    await sys.enableSystemProxy(CFG.PROXY_HOST, CFG.PROXY_PORT);
    console.log('[auto] 系统代理已开启');
  } catch (e) {
    console.log('[auto] 系统代理开启失败:', e.message);
  }
  try {
    await sys.enableGitProxy(CFG.PROXY_HOST, CFG.PROXY_PORT);
    console.log('[auto] Git 代理已开启');
  } catch (e) {
    console.log('[auto] Git 代理开启失败（可能未安装 Git）:', e.message);
  }

  // ---------------- 启动自检 ----------------
// 打开软件后自动测一次，面板顶部直接给出结果；后续检测一律手动触发。
// 稍等 800ms 让核心域名预热先完成，避免自检和预热同时向 GitHub 发起握手。
setTimeout(() => {
    runSelfTest('startup').catch(() => {});
  }, 800).unref();

  // ---- 打开应用窗口 ----
  openPanelWindow();

  process.on('SIGINT', () => shutdown('SIGINT'));
  process.on('SIGTERM', () => shutdown('SIGTERM'));
  // 兜底：任何未捕获异常都要还原系统设置，否则用户上网会断
  process.on('uncaughtException', (e) => {
    console.log('[fatal]', e && e.stack || e);
    shutdown('UNCAUGHT');
  });
  process.on('unhandledRejection', (e) => {
    console.log('[warn] unhandledRejection', e && e.stack || e);
  });
})();
