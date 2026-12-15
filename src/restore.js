'use strict';
// 网络急救：清除「系统代理指向本程序、但本程序已不在」的残留。
// 可直接命令行运行，也可作为「网络急救」的命令行替代。
const net = require('net');
const fs = require('fs');
const path = require('path');
const CFG = require('./config');
const sys = require('./sysproxy');

const SELF = `${CFG.PROXY_HOST}:${CFG.PROXY_PORT}`;
const LOG = path.join(CFG.ROOT, 'runtime', 'restore.log');

function log(msg) {
  console.log(msg);
  try {
    if (fs.existsSync(LOG) && fs.statSync(LOG).size > 256 * 1024) fs.writeFileSync(LOG, '');
    fs.appendFileSync(LOG, `[${new Date().toLocaleString()}] ${msg}\n`);
  } catch { /* 忽略 */ }
}

function portOpen(timeout = 1200) {
  return new Promise((resolve) => {
    const s = net.connect({ host: CFG.PROXY_HOST, port: CFG.PROXY_PORT });
    const done = (v) => { try { s.destroy(); } catch { /* 忽略 */ } resolve(v); };
    s.setTimeout(timeout, () => done(false));
    s.on('connect', () => done(true));
    s.on('error', () => done(false));
  });
}

async function restore() {
  const cur = await sys.refreshSystemProxy().catch(() => sys.getSystemProxy());
  const pointsToUs = !!(cur.enable && cur.server === SELF);
  const alive = await portOpen();

  // --check：只在「代理指向本程序且端口没人监听」时动手，避免误改用户自己的代理
  if (process.argv.includes('--check') && (!pointsToUs || alive)) {
    log('[restore] 无需处理');
    return false;
  }
  if (!pointsToUs && !process.argv.includes('--check')) {
    log('[restore] 当前代理未指向本程序，仅清理 Git 代理');
    await sys.disableGitProxy().catch(() => {});
    return false;
  }

  log('[restore] 检测到失效代理，正在恢复系统设置...');
  const st = sys.loadState();
  if (st.sysProxyBackup !== undefined) await sys.disableSystemProxy().catch(() => {});
  else await sys.forceClearSystemProxy().catch(() => {});
  // 双保险：若备份本身也被污染，强制清空
  const after = await sys.refreshSystemProxy().catch(() => sys.getSystemProxy());
  if (after.enable && after.server === SELF) await sys.forceClearSystemProxy().catch(() => {});
  await sys.disableGitProxy().catch(() => {});
  log('[restore] 已恢复');
  return true;
}

restore().then(() => process.exit(0)).catch((e) => {
  log('[restore] 失败: ' + e.message);
  process.exit(1);
});