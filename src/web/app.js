'use strict';

const $ = (id) => document.getElementById(id);

const el = {
  badge: $('badge'), badgeText: $('badge-text'),
  heroTitle: $('hero-title'), heroDesc: $('hero-desc'),
  btnToggle: $('btn-toggle'), btnExit: $('btn-exit'),
  nodeList: $('node-list'), nodeCount: $('node-count'), btnRefresh: $('btn-refresh'),
  stAccel: $('st-accel'), stActive: $('st-active'), stDown: $('st-down'), stHit: $('st-hit'),
  btnGit: $('btn-git'), btnVerify: $('btn-verify'), verifyMsg: $('verify-msg'),
  autostart: $('autostart-toggle'),
  steps: [...document.querySelectorAll('.step')],
};

let state = null;
let busy = false;
let verified = false;

function toast(msg, ms = 2600) {
  const t = $('toast');
  t.textContent = msg;
  t.classList.add('show');
  clearTimeout(t._timer);
  t._timer = setTimeout(() => t.classList.remove('show'), ms);
}

async function api(path, method = 'GET', body) {
  const res = await fetch(path, {
    method,
    headers: body ? { 'Content-Type': 'application/json' } : undefined,
    body: body ? JSON.stringify(body) : undefined,
  });
  return res.json();
}

function fmtBytes(n) {
  if (!n) return '0';
  if (n < 1024 * 1024) return (n / 1024).toFixed(0) + ' KB';
  if (n < 1024 * 1024 * 1024) return (n / 1048576).toFixed(1) + ' MB';
  return (n / 1073741824).toFixed(2) + ' GB';
}

function latClass(ms) {
  if (ms == null || ms < 0) return 'none';
  if (ms < 250) return 'good';
  if (ms < 700) return 'mid';
  return 'bad';
}

// ---------- 渲染节点 ----------
// 域名友好标签（未列出的直接显示域名）
const HOST_LABELS = {
  'github.com': 'GitHub 主站',
  'api.github.com': 'GitHub API',
  'codeload.github.com': '源码包下载',
  'objects.githubusercontent.com': 'Release 下载',
  'gist.github.com': 'Gist',
  'raw.githubusercontent.com': 'raw 文件',
  'avatars.githubusercontent.com': '头像',
  'camo.githubusercontent.com': '图片代理',
  'github.githubassets.com': '静态资源',
  'gist.githubusercontent.com': 'Gist 内容',
  'www.pnas.org': 'PNAS',
  'www.biorxiv.org': 'bioRxiv',
  'www.medrxiv.org': 'medRxiv',
  'www.frontiersin.org': 'Frontiers',
  'journals.plos.org': 'PLOS',
  'www.doaj.org': 'DOAJ 期刊目录',
  'core.ac.uk': 'CORE 论文库',
  'openalex.org': 'OpenAlex',
  'api.crossref.org': 'Crossref API',
  'www.cambridge.org': '剑桥学术',
  'www.nejm.org': 'NEJM 医学',
  'www.bmj.com': 'BMJ',
  'dl.acm.org': 'ACM 数字图书馆',
  'www.tandfonline.com': 'Taylor & Francis',
  'www.ascelibrary.org': 'ASCE 土木',
  'www.proquest.com': 'ProQuest',
  'www.usda.gov': 'USDA 总部',
  'www.ers.usda.gov': 'ERS 经济研究局',
  'www.nass.usda.gov': 'NASS 农业统计',
  'quickstats.nass.usda.gov': 'Quick Stats 数据库',
  'www.fas.usda.gov': 'FAS 海外农业局',
  'apps.fas.usda.gov': 'FAS 出口销售',
  'ipad.fas.usda.gov': 'IPAD 生产展望',
  'esmis.nal.usda.gov': 'USDA 报告总库 ESMIS',
  'usda.gov': 'USDA 报告',
  'data.worldbank.org': '世界银行数据',
  'www.worldbank.org': '世界银行',
  'www.fao.org': 'FAO 粮农组织',
  'www.bis.org': 'BIS 国际清算',
  'www.indexmundi.com': 'IndexMundi 商品',
};

function renderNodes(servers) {
  const entries = Object.entries(servers || {});
  if (!entries.length) {
    el.nodeList.innerHTML = '<div class="node"><span class="node-dot"></span><div><div class="node-name">尚未测速</div></div><span class="lat none">—</span></div>';
    el.nodeCount.textContent = '0';
    return;
  }
  entries.sort((a, b) => {
    const av = a[1].ok ? a[1].ms : 1e9;
    const bv = b[1].ok ? b[1].ms : 1e9;
    return av - bv;
  });
  el.nodeCount.textContent = String(entries.length);

  el.nodeList.innerHTML = entries.map(([host, e]) => {
    const ok = e.ok && e.ip;
    const dot = ok ? 'ok' : (e.reason === 'NO_CANDIDATE' ? 'fail' : 'warn');
    const ipText = ok ? e.ip : (e.reason === 'NO_CANDIDATE' ? '无解析结果' : '优选失败·自动降级');
    const lat = ok ? `${e.ms} ms` : '—';
    const label = HOST_LABELS[host];
    return `<div class="node">
      <span class="node-dot ${dot}"></span>
      <div>
        <div class="node-name">${label ? `<span class="node-tag">${label}</span>` : ''}${host}</div>
        <div class="node-ip">${ipText}</div>
      </div>
      <span class="lat ${latClass(ok ? e.ms : null)}">${lat}</span>
    </div>`;
  }).join('');
}

// ---------- 渲染步骤 ----------
function renderSteps(s) {
  const done = [
    s.proxy.running,                                    // 1 环境
    Object.values(s.resolver.servers || {}).some((x) => x.ok), // 2 优选
    s.system.enable,                                    // 3 开启
    verified,                                           // 4 验证
  ];
  let activeIdx = done.findIndex((d) => !d);
  el.steps.forEach((node, i) => {
    node.classList.toggle('done', !!done[i]);
    node.classList.toggle('active', i === activeIdx);
  });
}

// ---------- 渲染主状态 ----------
function render(s) {
  state = s;

  const on = s.system.enable && s.proxy.running;
  el.badge.classList.toggle('on', on);
  el.badgeText.textContent = on ? '加速已开启' : (s.proxy.running ? '加速未开启' : '代理未运行');

  if (on) {
    el.heroTitle.textContent = '加速运行中';
    el.heroDesc.textContent = `系统代理已指向 ${s.proxy.host}:${s.proxy.port}，GitHub 相关请求正通过优选节点转发。`;
    el.btnToggle.textContent = '关闭加速';
    el.btnToggle.className = 'btn btn-danger';
  } else if (s.proxy.running) {
    el.heroTitle.textContent = '准备就绪，可以开始';
    el.heroDesc.textContent = '代理引擎已就绪。点击右侧按钮，将系统代理指向本机加速端口。';
    el.btnToggle.textContent = '一键开启加速';
    el.btnToggle.className = 'btn btn-primary';
  } else {
    el.heroTitle.textContent = '代理引擎未运行';
    el.heroDesc.textContent = '请检查端口是否被占用，或重新启动程序。';
    el.btnToggle.textContent = '代理未就绪';
    el.btnToggle.className = 'btn btn-secondary';
  }

  el.stAccel.textContent = s.stats.accelerated;
  el.stActive.textContent = s.stats.active;
  el.stDown.innerHTML = `${fmtBytes(s.stats.bytesDown)}`;
  const totalRoute = s.stats.accelerated + s.stats.passthrough;
  el.stHit.textContent = totalRoute > 0 ? Math.round((s.stats.accelerated / totalRoute) * 100) + '%' : '—';

  const gitOn = !!s.git.http && s.git.http.includes(String(s.proxy.port));
  el.btnGit.textContent = gitOn ? '已开启' : '开启';
  el.btnGit.style.color = gitOn ? 'var(--success)' : '';

  renderNodes(s.resolver.servers);
  renderSteps(s);
}

// ---------- 轮询 ----------
let pollTimer = null;
async function poll() {
  try {
    const s = await api('/api/status');
    if (s && s.ok) render(s);
  } catch {
    el.badgeText.textContent = '连接已断开';
    el.badge.classList.remove('on');
  }
}

function startPoll() {
  poll();
  if (pollTimer) clearInterval(pollTimer);
  pollTimer = setInterval(poll, 1800);
}

// ---------- 心跳 ----------
// 让后台知道「面板窗口还开着」，仅用于窗口状态展示与页面崩溃兜底。
// 关闭窗口不会再触发还原退出：加速在后台常驻，心跳停止只影响状态显示。
// 页面最小化时浏览器会节流定时器，所以隐藏状态下降频发送（仍在后台阈值之内）。
let hbTimer = null;
function heartbeat() {
  fetch('/api/heartbeat', { method: 'POST' }).catch(() => {});
}
function scheduleHeartbeat() {
  if (hbTimer) clearInterval(hbTimer);
  hbTimer = setInterval(heartbeat, document.hidden ? 20000 : 3000);
}
document.addEventListener('visibilitychange', () => {
  scheduleHeartbeat();
  if (!document.hidden) heartbeat();
});
heartbeat();
scheduleHeartbeat();

// ---------- 操作 ----------
async function toggle() {
  if (busy || !state) return;
  busy = true;
  const on = state.system.enable && state.proxy.running;
  el.btnToggle.disabled = true;
  const old = el.btnToggle.textContent;
  el.btnToggle.innerHTML = '<span class="loading"></span> 处理中';

  try {
    if (on) {
      await api('/api/proxy/off', 'POST');
      await api('/api/git/off', 'POST');
      verified = false;
      toast('加速已关闭，系统代理已还原');
    } else {
      const r = await api('/api/proxy/on', 'POST');
      if (!r.ok) throw new Error(r.error || '开启失败');
      toast('加速已开启，浏览器可能需要重启才能生效');
      // 顺带把 Git 也配上
      await api('/api/git/on', 'POST').catch(() => {});
      setTimeout(() => verify(true), 600);
    }
    await poll();
  } catch (e) {
    toast('操作失败：' + e.message, 4000);
  } finally {
    busy = false;
    el.btnToggle.disabled = false;
    if (el.btnToggle.textContent.includes('处理中')) el.btnToggle.textContent = old;
  }
}

async function verify(silent = false) {
  if (!silent) {
    el.btnVerify.disabled = true;
    el.btnVerify.innerHTML = '<span class="loading"></span> 测试中';
  }
  el.verifyMsg.innerHTML = '<strong>正在通过本地代理访问 github.com…</strong>';
  try {
    const r = await api('/api/test', 'POST');
    if (r.ok) {
      verified = true;
      const ac = r.academic;
      const acTxt = ac
        ? (ac.ok
            ? `学术站点（${ac.host}）隧道 ${ac.ms} ms，同样可用。`
            : `学术站点（${ac.host}）暂未连通（${ac.stage}），不影响 GitHub。`)
        : '';
      el.verifyMsg.innerHTML = `<strong style="color:var(--success)">连通正常。</strong> 经优选节点建立隧道耗时 ${r.ms} ms，GitHub 可正常访问。${acTxt}`;
      if (!silent) toast('验证通过：' + r.ms + ' ms');
    } else {
      verified = false;
      el.verifyMsg.innerHTML = `<strong style="color:var(--danger)">验证失败</strong>（${r.stage}）。请点击「重新测速」后再试，或检查网络连通性。`;
      if (!silent) toast('验证失败：' + r.stage, 4000);
    }
  } catch (e) {
    el.verifyMsg.innerHTML = `<strong style="color:var(--danger)">验证异常：</strong>${e.message}`;
  } finally {
    el.btnVerify.disabled = false;
    el.btnVerify.textContent = '测试连通';
    if (state) renderSteps(state);
  }
}

async function refreshNodes() {
  el.btnRefresh.disabled = true;
  el.btnRefresh.innerHTML = '<span class="loading"></span> 测速中';
  try {
    await api('/api/refresh', 'POST', {});
    toast('节点测速完成');
    await poll();
  } catch (e) {
    toast('测速失败：' + e.message);
  } finally {
    el.btnRefresh.disabled = false;
    el.btnRefresh.textContent = '重新测速';
  }
}

async function toggleGit() {
  if (!state) return;
  const gitOn = !!state.git.http && state.git.http.includes(String(state.proxy.port));
  try {
    await api(gitOn ? '/api/git/off' : '/api/git/on', 'POST');
    toast(gitOn ? 'Git 代理已移除' : 'Git 代理已配置');
    await poll();
  } catch (e) { toast('操作失败：' + e.message); }
}

async function exitApp() {
  if (!confirm('确认完全退出加速？\n\n退出后将还原系统代理与 Git 配置，加速立即停止。\n如需再次使用，双击桌面「网络加速器」即可。')) return;
  try { await api('/api/shutdown', 'POST'); } catch {}
  document.body.innerHTML = '<div style="display:grid;place-items:center;height:100vh;font-family:sans-serif;color:#55627a"><div style="text-align:center"><h2 style="font-size:18px;margin-bottom:8px">加速已退出</h2><p style="font-size:13px">系统代理与 Git 设置已还原，可关闭此页面。</p></div></div>';
  if (pollTimer) clearInterval(pollTimer);
}

el.btnToggle.addEventListener('click', toggle);
el.btnRefresh.addEventListener('click', refreshNodes);
el.btnVerify.addEventListener('click', () => verify(false));
el.btnGit.addEventListener('click', toggleGit);
el.btnExit.addEventListener('click', exitApp);

// 开机自启开关：加载当前状态 + 点击切换
async function loadAutostart() {
  try {
    const r = await api('/api/autostart');
    el.autostart.checked = !!r.enabled;
  } catch { /* 忽略 */ }
}
el.autostart.addEventListener('change', async () => {
  const want = el.autostart.checked;
  try {
    const r = await api('/api/autostart', 'POST', { enabled: want });
    el.autostart.checked = !!r.enabled;
    toast(want ? '已开启开机自启' : '已关闭开机自启');
  } catch (e) {
    el.autostart.checked = !want; // 失败回滚
    toast('设置失败：' + (e && e.message || '未知错误'));
  }
});
loadAutostart();

// 点击任何 http/https 链接：默认用 Edge 打开（而非系统默认浏览器）
document.addEventListener('click', (e) => {
  const a = e.target.closest('a[href^="http"]');
  if (!a) return;
  e.preventDefault();
  api('/api/open', 'POST', { url: a.getAttribute('href') })
    .catch(() => { try { window.open(a.getAttribute('href'), '_blank'); } catch {} });
});

startPoll();
