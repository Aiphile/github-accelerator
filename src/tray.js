'use strict';
// 托盘助手进程管理
//
// 背景：界面是浏览器的 --app 窗口，Node 侧完全没有窗口句柄，
// 拦不住右上角 ×，也没法把窗口放进右下角通知区域。
// 所以交给 src/tray-agent.ps1（PowerShell + WinForms，Windows 自带，无需额外依赖）常驻：
//   - 托盘图标 + 右键菜单（显示主界面 / 网络急救 / 退出程序）
//   - 监听窗口最小化 → 自动收进托盘
//   - 每 0.8 秒轮询 /api/tray/state 取命令、报存活
// 主进程退出后它会自己退出（脚本内部盯着 ParentPid），不留孤儿图标。
const { spawn } = require('child_process');
const fs = require('fs');
const path = require('path');
const CFG = require('./config');

const SCRIPT = path.join(__dirname, 'tray-agent.ps1');

const POWERSHELL = (() => {
  const p = 'C:\\Windows\\System32\\WindowsPowerShell\\v1.0\\powershell.exe';
  try { if (fs.existsSync(p)) return p; } catch { /* 忽略 */ }
  return 'powershell.exe';
})();

const state = {
  child: null,
  running: false,
  lastSeen: 0,
  cmd: '',
};

// 助手每 0.8 秒就会来取一次命令；超过 10 秒毫无动静即认为已经挂掉
const ALIVE_WINDOW = 10 * 1000;

function isRunning() {
  if (!state.running || !state.child) return false;
  if (state.child.exitCode !== null) return false;
  return Date.now() - state.lastSeen < ALIVE_WINDOW;
}

function start() {
  if (isRunning()) return true;
  if (process.platform !== 'win32') return false;
  if (!fs.existsSync(SCRIPT)) {
    console.log('[tray] 缺少 tray-agent.ps1，本次不启用托盘');
    return false;
  }
  const icon = path.join(CFG.ROOT, 'app.ico');
  const args = [
    '-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass',
    '-WindowStyle', 'Hidden',
    '-File', SCRIPT,
    '-Port', String(CFG.WEB_PORT),
    '-ParentPid', String(process.pid),
    '-IconPath', icon,
    '-AppName', '网络加速器',
  ];
  let child;
  try {
    child = spawn(POWERSHELL, args, { stdio: 'ignore', windowsHide: true, detached: false });
  } catch (e) {
    console.log('[tray] 托盘助手启动失败:', e.message);
    return false;
  }
  state.child = child;
  state.running = true;
  state.lastSeen = Date.now();

  child.on('error', (e) => {
    state.running = false;
    console.log('[tray] 托盘助手出错:', e.message);
  });
  // 系统禁用了 PowerShell 或策略拦截时会立刻退出，此时自动退回「关窗 = 退出」的老行为
  child.on('exit', (code) => {
    state.running = false;
    state.child = null;
    console.log(`[tray] 托盘助手已退出 code=${code}`);
  });

  console.log(`[tray] 托盘助手已启动 pid=${child.pid}`);
  return true;
}

function stop() {
  const c = state.child;
  state.running = false;
  state.child = null;
  state.cmd = '';
  if (!c) return;
  try { c.kill(); } catch { /* 忽略 */ }
}

// 面板 / 主进程 → 助手的一次性命令：'hide' 收进托盘、'show' 拉回前台、'closed' 弹气泡
function setCmd(cmd) {
  state.cmd = String(cmd || '');
}

function takeCmd() {
  const c = state.cmd;
  state.cmd = '';
  return c;
}

// 助手轮询即视为存活心跳
function touch() {
  state.lastSeen = Date.now();
}

module.exports = { start, stop, isRunning, setCmd, takeCmd, touch };
