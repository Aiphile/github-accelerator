'use strict';

const $ = (id) => document.getElementById(id);

const el = {
  badge: $('badge'), badgeText: $('badge-text'), btnTray: $('btn-tray'), btnRestore: $('btn-restore'),
  console: $('console'), kicker: $('conn-kicker'), title: $('conn-title'), desc: $('conn-desc'),
  checkNote: $('check-note'), btnRecheck: $('btn-recheck'), btnToggle: $('btn-toggle'),
  mGh: $('m-gh'), mAc: $('m-ac'), mNodes: $('m-nodes'),
  stAccel: $('st-accel'), stActive: $('st-active'), stDown: $('st-down'), stHit: $('st-hit'),
  gitToggle: $('git-toggle'), autostart: $('autostart-toggle'),
  nodeList: $('node-list'), nodeHint: $('node-hint'), nodeFoot: $('node-foot'),
  filters: $('node-filters'), btnRefresh: $('btn-refresh'),
  tabs: $('res-tabs'),
  btnGuide: $('btn-guide'),
  tour: $('tour'), tourVisual: $('tour-visual'), tourKicker: $('tour-kicker'),
  tourTitle: $('tour-title'), tourDesc: $('tour-desc'), tourNote: $('tour-note'),
  tourDots: $('tour-dots'), tourPrev: $('tour-prev'), tourNext: $('tour-next'),
  tourSkip: $('tour-skip'), tourClose: $('tour-close'), tourProgress: $('tour-progress-bar'),
};

// ---------- 状态 ----------
let state = null;
let busy = false;
let manualTesting = false;
let testStartedAt = 0;
let localTest = null;          // 兼容没有服务端自检字段时的兜底
let filter = 'all';
let lastServers = {};
let gitBusy = false;
let pollTimer = null;
let clockTimer = null;

const HOST_LABELS = {
  'github.com': 'GitHub 主站',
  'api.github.com': 'GitHub API',
  'codeload.github.com': '源码包下载',
  'release-assets.githubusercontent.com': 'Release 附件下载',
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

const STAGE_LABELS = {
  CONNECT_TIMEOUT: '建立隧道',
  TLS_TIMEOUT: 'TLS 握手',
  TLS_ERROR: 'TLS 握手',
  CERT_INVALID: '证书校验',
  HTTP_TIMEOUT: '等待站点响应',
  BAD_RESPONSE: '隧道应答',
  BAD_STATUS: '站点响应',
  ECONNRESET: '网络连接被重置',
  ECONNREFUSED: '本地代理拒绝连接',
  ETIMEDOUT: '网络超时',
  ENOTFOUND: '域名解析',
  TEST_ERROR: '检测程序',
  TEST_TIMEOUT: '整体检测超时',
};

function stageLabel(stage) {
  if (!stage) return '未知环节';
  if (STAGE_LABELS[stage]) return STAGE_LABELS[stage];
  const m = /^HTTP\/1\.[01] (\d{3})/.exec(stage);
  if (m) {
    const code = Number(m[1]);
    if (code === 502 || code === 503 || code === 504) return `代理网关 ${code}`;
    return `站点返回 ${code}`;
  }
  return stage;
}

// ---------- 使用引导 ----------
const TOUR_KEY = 'accel-tour-v1';

const TOUR_STEPS = [
  {
    title: '打开就自检，之后手动测',
    desc: '启动时自动验证一次 GitHub 与学术站点，结果显示在顶部；运行中不再自动复测。要复测时点「重新检测」。',
    note: '绿色为连通良好，黄色偏慢，红色未连通。',
    visual: `<div class="mini-panel">
      <div class="mini-row"><span class="mini-dot ok"></span><span class="mini-pill">已连接</span><span class="mini-time">启动时检测一次</span></div>
      <div class="mini-h">GitHub 连通正常</div>
      <div class="mini-sub">经优选节点端到端验证通过</div>
      <div class="mini-metrics">
        <div><span>GitHub 延迟</span><b class="good">1119 ms</b></div>
        <div><span>学术站点</span><b class="good">391 ms</b></div>
        <div><span>优选节点</span><b>12/13</b></div>
      </div>
    </div>`,
  },
  {
    title: '节点优选：挑最快的线路',
    desc: '节点按延迟从低到高排列；「源码包下载」按实测下载速度选节点，显示的是速度。可按 GitHub / 学术 / 农业数据筛选。点任意节点复制域名；线路变化时点「重新测速」。',
    note: '绿点表示优选成功；橙点表示已降级直连。',
    visual: `<div class="mini-panel">
      <div class="mini-row"><span class="mini-label">节点优选</span><span class="mini-chips"><i class="on">全部</i><i>GitHub</i><i>学术</i></span></div>
      <div class="mini-node"><span class="mini-dot ok"></span><div><b>GitHub 主站</b><small>github.com · 20.247.166.64</small></div><span class="mini-lat good">143 ms</span></div>
      <div class="mini-node"><span class="mini-dot ok"></span><div><b>源码包下载</b><small>codeload.github.com · 20.205.243.165</small></div><span class="mini-lat good">139 ms</span></div>
      <div class="mini-node"><span class="mini-dot ok"></span><div><b>PNAS</b><small>www.pnas.org · 104.18.33.155</small></div><span class="mini-lat good">126 ms</span></div>
      <div class="mini-node"><span class="mini-dot ok"></span><div><b>NASS 农业统计</b><small>www.nass.usda.gov · 20.140.48.70</small></div><span class="mini-lat warn">565 ms</span></div>
    </div>`,
  },
  {
    title: '两个开关，按需打开',
    desc: '「Git 代理」让 git clone 走加速；「开机自启」让软件在登录后自动加速。上方四个数字是连接数、流量与加速占比。',
    note: '开关改动即时生效；开机自启默认关闭。',
    visual: `<div class="mini-panel">
      <div class="mini-stats-grid">
        <div><span>已加速连接</span><b>0</b></div>
        <div><span>活跃连接</span><b>25</b></div>
        <div><span>下行流量</span><b>688 KB</b></div>
        <div><span>加速占比</span><b>0%</b></div>
      </div>
      <div class="mini-switch-row"><div><b>Git 代理</b><small>git clone 走加速</small></div><span class="mini-switch on"><i></i></span></div>
      <div class="mini-switch-row"><div><b>开机自启</b><small>登录后自动加速</small></div><span class="mini-switch"><i></i></span></div>
    </div>`,
  },
  {
    title: '全网上不了，点「网络急救」',
    desc: '如果所有网站都提示代理错误，点右上角「网络急救」清除失效代理即可恢复，不用重开再退出。',
    note: '只有 GitHub 打不开、其他站正常时，通常是 GitHub 主站链路问题，不是代理残留。',
    visual: `<div class="mini-panel">
      <div class="mini-topline"><span class="mini-logo">⚡</span><b>网络加速器</b><span class="mini-badge">● 已连接</span></div>
      <div class="mini-actions"><span class="mini-rescue-btn">网络急救</span><span class="mini-quit">收进托盘</span></div>
      <div class="mini-alert"><span class="mini-warn">!</span><div><b>所有网站都打不开？</b><small>点「网络急救」，清除失效代理</small></div></div>
      <div class="mini-flow"><span>代理残留</span><i>→</i><span>一键清除</span><i>→</i><span class="ok">恢复上网</span></div>
    </div>`,
  },
  {
    title: '关了窗口也不掉线：收进托盘',
    desc: '点右上角 ×、按 Alt+F4 或最小化，界面会收进右下角托盘，加速继续跑，正在下载的文件和 git clone 都不会断。',
    note: '双击托盘图标可重新打开界面；要完全退出，右键托盘图标 →「退出程序」，那才会还原系统代理。',
    visual: `<div class="mini-panel">
      <div class="mini-topline"><span class="mini-logo">⚡</span><b>网络加速器</b><span class="mini-badge">● 已连接</span></div>
      <div class="mini-actions"><span class="mini-rescue-btn">网络急救</span><span class="mini-quit">收进托盘</span></div>
      <div class="mini-flow"><span>点 ×</span><i>→</i><span>右下角托盘</span><i>→</i><span class="ok">加速不停</span></div>
      <div class="mini-switch-row"><div><b>托盘菜单</b><small>显示主界面 / 网络急救 / 退出程序</small></div><span class="mini-pill">右键</span></div>
    </div>`,
  },
];

let tourIndex = 0;
let tourOpen = false;
let tourReturnFocus = null;
let tourHideTimer = null;
let tourAutoChecked = false;
let tourAutoScheduled = false;
let tourEverOpened = false;

function storageGet(key) {
  try { return localStorage.getItem(key); } catch { return null; }
}
function storageSet(key, value) {
  try { localStorage.setItem(key, value); } catch { /* 忽略 */ }
}

function renderTour() {
  const step = TOUR_STEPS[tourIndex];
  const total = TOUR_STEPS.length;
  el.tourKicker.textContent = `快速上手 · ${String(tourIndex + 1).padStart(2, '0')} / ${String(total).padStart(2, '0')}`;
  el.tourTitle.textContent = step.title;
  el.tourDesc.textContent = step.desc;
  el.tourNote.textContent = step.note;
  el.tourVisual.innerHTML = step.visual;
  el.tourDots.innerHTML = TOUR_STEPS.map((_, i) =>
    `<button class="tour-dot${i === tourIndex ? ' is-on' : ''}" data-step="${i}" aria-label="第 ${i + 1} 步"></button>`).join('');
  el.tourProgress.style.width = `${((tourIndex + 1) / total) * 100}%`;
  el.tourPrev.disabled = tourIndex === 0;
  el.tourNext.textContent = tourIndex === total - 1 ? '开始使用' : '下一步';
  el.tourSkip.style.visibility = tourIndex === total - 1 ? 'hidden' : 'visible';
}

function openTour() {
  if (tourOpen) return;
  tourOpen = true;
  tourIndex = 0;
  tourEverOpened = true;
  // 只要展示过就记为已看过：防止用户直接关窗口退出后，下次启动又自动弹出。
  // 手动点「引导」仍可随时重新打开，并从第 1 步开始。
  storageSet(TOUR_KEY, 'done');
  tourReturnFocus = document.activeElement;
  clearTimeout(tourHideTimer);
  el.tour.hidden = false;
  document.body.classList.add('tour-open');
  renderTour();
  requestAnimationFrame(() => {
    el.tour.classList.add('show');
    setTimeout(() => { try { el.tourNext.focus({ preventScroll: true }); } catch { /* 忽略 */ } }, 90);
  });
}

function closeTour(done = true) {
  if (!tourOpen) return;
  tourOpen = false;
  if (done) storageSet(TOUR_KEY, 'done');
  el.tour.classList.remove('show');
  document.body.classList.remove('tour-open');
  clearTimeout(tourHideTimer);
  tourHideTimer = setTimeout(() => { el.tour.hidden = true; }, 220);
  if (tourReturnFocus && typeof tourReturnFocus.focus === 'function') {
    try { tourReturnFocus.focus({ preventScroll: true }); } catch { /* 忽略 */ }
  }
}

function gotoStep(i) {
  tourIndex = Math.max(0, Math.min(TOUR_STEPS.length - 1, i));
  renderTour();
}

function nextStep() {
  if (tourIndex >= TOUR_STEPS.length - 1) { closeTour(true); return; }
  gotoStep(tourIndex + 1);
}

function maybeAutoTour() {
  if (tourAutoChecked) return;
  tourAutoChecked = true;
  if (storageGet(TOUR_KEY) === 'done') return;
  setTimeout(() => {
    // 这 500ms 内用户可能已经手动打开并关掉引导；用独立标记避免又自动弹一次
    if (!tourOpen && !tourEverOpened) openTour();
  }, 500);
}

function scheduleAutoTour() {
  if (tourAutoScheduled) return;
  tourAutoScheduled = true;
  setTimeout(maybeAutoTour, 800);
}

function trapTourFocus(e) {
  const focusables = [...el.tour.querySelectorAll('button:not([disabled])')]
    .filter((n) => n.offsetParent !== null);
  if (!focusables.length) return;
  const first = focusables[0];
  const last = focusables[focusables.length - 1];
  if (e.shiftKey && document.activeElement === first) { e.preventDefault(); last.focus(); }
  else if (!e.shiftKey && document.activeElement === last) { e.preventDefault(); first.focus(); }
}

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

function fmtTraffic(n) {
  if (!n) return '0 <small>MB</small>';
  if (n < 1024 * 1024) return `${(n / 1024).toFixed(0)} <small>KB</small>`;
  if (n < 1024 * 1024 * 1024) return `${(n / 1048576).toFixed(1)} <small>MB</small>`;
  return `${(n / 1073741824).toFixed(2)} <small>GB</small>`;
}

function latClass(ms) {
  if (ms == null || ms < 0) return 'none';
  if (ms < 250) return 'good';
  if (ms < 700) return 'mid';
  return 'bad';
}

// 下载速度展示（吞吐优选域名专用；其余域名仍显示握手延迟）
function fmtSpeed(kbps) {
  if (!kbps) return '—';
  if (kbps >= 1024) return `${(kbps / 1024).toFixed(1)} MB/s`;
  return `${Math.round(kbps)} KB/s`;
}

function speedClass(kbps) {
  if (kbps >= 2048) return 'good';
  if (kbps >= 512) return 'mid';
  return 'bad';
}

function relTime(ts) {
  if (!ts) return '尚未检测';
  const s = Math.max(0, Math.round((Date.now() - ts) / 1000));
  if (s < 4) return '刚刚';
  if (s < 60) return `${s} 秒前`;
  const m = Math.floor(s / 60);
  if (m < 60) return `${m} 分钟前`;
  return `${Math.floor(m / 60)} 小时前`;
}

function hostCat(host) {
  if (host.includes('github')) return 'github';
  if (host.includes('usda')) return 'data';
  if (/(worldbank|fao\.org|bis\.org|indexmundi)/.test(host)) return 'data';
  return 'academic';
}

// ---------- 检测结果 ----------
function currentTest() {
  if (state && state.test && (state.test.at || state.test.running)) return state.test;
  if (localTest) return { running: false, at: localTest.at, result: localTest.result };
  return { running: false, at: 0, result: null };
}

// ---------- 渲染顶栏 ----------
function renderBadge(s) {
  const running = !!(s && s.proxy.running);
  const on = running && !!(s && s.system.enable);
  const testing = manualTesting || !!(s && s.test && s.test.running);
  el.badge.classList.toggle('on', on && !testing);
  el.badge.classList.toggle('pending', !on || testing);
  el.badge.classList.remove('offline');
  el.badgeText.textContent = !s ? '连接中'
    : !running ? '代理未运行'
    : on ? (testing ? '检测中' : '加速已开启')
    : '加速未开启';
}

// ---------- 渲染连通面板 ----------
function setMetric(node, text, cls) {
  node.textContent = text;
  node.className = 'metric-value' + (cls ? ' ' + cls : '');
}

function setCheckNote(text) {
  if (text) {
    el.checkNote.hidden = false;
    el.checkNote.textContent = text;
  } else {
    el.checkNote.hidden = true;
    el.checkNote.textContent = '';
  }
}

function renderConsole(s) {
  const t = currentTest();
  const r = t.result || null;
  const testing = manualTesting || !!t.running;
  const proxyRunning = !!(s && s.proxy.running);
  const accelOn = proxyRunning && !!(s && s.system.enable);
  const port = s && s.proxy ? `${s.proxy.host}:${s.proxy.port}` : '127.0.0.1:17890';

  // 主按钮
  el.btnToggle.disabled = !s || !proxyRunning || busy;
  if (!s) {
    el.btnToggle.textContent = '启动中';
    el.btnToggle.className = 'btn btn-cta';
  } else if (!proxyRunning) {
    el.btnToggle.textContent = '代理未就绪';
    el.btnToggle.className = 'btn btn-cta';
  } else if (accelOn) {
    el.btnToggle.textContent = busy ? '处理中…' : '关闭加速';
    el.btnToggle.className = 'btn btn-cta is-danger';
  } else {
    el.btnToggle.textContent = busy ? '处理中…' : '开启加速';
    el.btnToggle.className = 'btn btn-cta';
  }
  el.btnRecheck.disabled = !proxyRunning || !accelOn || busy || testing;

  let stateName = 'testing';
  if (!s) {
    stateName = 'boot';
    el.kicker.textContent = '正在启动';
    el.title.textContent = '正在连接本地加速面板…';
    el.desc.textContent = '正在读取运行状态，马上开始检测，请稍候。';
  } else if (!proxyRunning) {
    stateName = 'bad';
    el.kicker.textContent = '引擎未运行';
    el.title.textContent = '本地加速引擎未就绪';
    el.desc.textContent = `端口 ${port} 没有监听，可能是启动失败或端口被占用。退出程序后重新打开即可自动修复。`;
  } else if (!accelOn) {
    stateName = 'off';
    el.kicker.textContent = '加速已暂停';
    el.title.textContent = '加速未开启';
    el.desc.textContent = `系统代理当前未指向本地隧道 ${port}。点右上角「开启加速」后，再点「重新检测」验证连通性。`;
  } else if (testing) {
    stateName = 'testing';
    el.kicker.textContent = '正在检测连通性';
    el.title.textContent = '正在验证 GitHub 与学术站点…';
    el.desc.textContent = '依次完成隧道建立、TLS 握手与 HTTP 请求，通常 1–2 秒出结果。';
  } else if (r && r.ok) {
    stateName = 'ok';
    el.kicker.textContent = '已连接';
    el.title.textContent = 'GitHub 连通正常';
    const ac = r.academic;
    const extra = ac && !ac.ok ? ' 学术站点暂未连通，不影响 GitHub。' : '';
    el.desc.textContent = `经优选节点端到端验证通过，GitHub 返回 HTTP ${r.http || 200}。${extra}`;
  } else if (r && !r.ok) {
    stateName = 'bad';
    el.kicker.textContent = '连接异常';
    el.title.textContent = 'GitHub 暂未连通';
    el.desc.textContent = `在「${stageLabel(r.stage)}」环节失败。可点「重新检测」再试；若持续失败，先重新测速，或检查本机网络是否对 GitHub 主站做了限制。`;
  } else {
    stateName = 'testing';
    el.kicker.textContent = '等待检测';
    el.title.textContent = '加速已开启，尚未检测';
    el.desc.textContent = '点右上角「重新检测」即可验证 GitHub 连通性，通常 1–2 秒出结果。';
  }
  el.console.dataset.state = stateName;

  // 指标
  if (!accelOn && !testing) {
    setMetric(el.mGh, '未检测', 'is-muted');
    setMetric(el.mAc, '未检测', 'is-muted');
  } else if (testing) {
    setMetric(el.mGh, '检测中', 'is-muted');
    setMetric(el.mAc, '检测中', 'is-muted');
  } else if (r) {
    setMetric(el.mGh, r.ok ? `${r.ms} ms` : '未连通', r.ok ? (r.ms < 700 ? 'is-ok' : 'is-warn') : 'is-bad');
    const ac = r.academic;
    if (ac) {
      setMetric(el.mAc, ac.ok ? `${ac.ms} ms` : '未连通', ac.ok ? (ac.ms < 700 ? 'is-ok' : 'is-warn') : 'is-bad');
    } else {
      setMetric(el.mAc, '—', 'is-muted');
    }
  } else {
    setMetric(el.mGh, accelOn ? '等待检测' : '未检测', 'is-muted');
    setMetric(el.mAc, accelOn ? '等待检测' : '未检测', 'is-muted');
  }

  const entries = Object.values(lastServers || {});
  const okCount = entries.filter((e) => e.ok && e.ip).length;
  setMetric(el.mNodes, entries.length ? `${okCount}/${entries.length}` : '—', entries.length ? '' : 'is-muted');

  // 只在检测进行中显示进度；启动自检完成后不再显示「几秒前」，避免误以为在反复检测
  if (testing) {
    const sec = testStartedAt ? ((Date.now() - testStartedAt) / 1000) : 0;
    const slow = sec > 6 ? ' · 链路较慢，仍在等待' : '';
    setCheckNote(sec > 0 ? `检测中 · 已耗时 ${sec.toFixed(1)} 秒${slow}` : '检测中 · 请稍候');
  } else {
    setCheckNote('');
  }
}

// ---------- 渲染节点 ----------
function renderNodes(servers) {
  lastServers = servers || {};
  const entries = Object.entries(lastServers).map(([host, e]) => ({
    host, ip: e.ip, ms: e.ms, ok: !!(e.ok && e.ip), reason: e.reason, age: e.age,
    kbps: e.kbps || 0,
    cat: hostCat(host),
  }));
  const okList = entries.filter((e) => e.ok).sort((a, b) => a.ms - b.ms);
  const failList = entries.filter((e) => !e.ok).sort((a, b) => a.host.localeCompare(b.host));
  const all = [...okList, ...failList];

  const counts = { all: all.length, github: 0, academic: 0, data: 0, fail: failList.length };
  all.forEach((e) => { counts[e.cat] = (counts[e.cat] || 0) + 1; });
  $('c-all').textContent = counts.all;
  $('c-github').textContent = counts.github;
  $('c-academic').textContent = counts.academic;
  $('c-data').textContent = counts.data;
  $('c-fail').textContent = counts.fail;

  const shown = filter === 'all' ? all
    : filter === 'fail' ? failList
    : all.filter((e) => e.cat === filter);

  if (!shown.length) {
    el.nodeList.innerHTML = `<div class="node-empty">${entries.length ? '该分类下暂无域名' : '尚未测速，点右上角「重新测速」'}</div>`;
  } else {
    el.nodeList.innerHTML = shown.map((e) => {
      const dot = e.ok ? 'ok' : (e.reason === 'NO_CANDIDATE' ? 'fail' : 'warn');
      const label = HOST_LABELS[e.host];
      const name = label || e.host;
      const sub = e.ok
        ? `${label ? e.host + ' · ' : ''}${e.ip}`
        : `${label ? e.host + ' · ' : ''}${e.reason === 'NO_CANDIDATE' ? '无解析结果' : '优选失败，已降级直连'}`;
      const lc = e.ok ? (e.kbps > 0 ? speedClass(e.kbps) : latClass(e.ms)) : 'none';
      const barW = e.ok
        ? (e.kbps > 0
          ? Math.max(8, Math.min(100, Math.round((e.kbps / 12800) * 100)))
          : Math.max(8, Math.min(100, Math.round((e.ms / 1500) * 100))))
        : 0;
      const latTxt = e.ok ? (e.kbps > 0 ? fmtSpeed(e.kbps) : `${e.ms} ms`) : '—';
      const tip = `点击复制域名 ${e.host}${e.kbps > 0 ? ` · 实测下载 ${fmtSpeed(e.kbps)}` : ''}`;
      return `<div class="node" data-host="${e.host}" title="${tip}">
        <span class="node-dot ${dot}"></span>
        <div class="node-main">
          <div class="node-name">${name}</div>
          <div class="node-ip">${sub}</div>
        </div>
        <div class="node-lat">
          <div class="lat-bar"><i class="${lc}" style="width:${barW}%"></i></div>
          <span class="lat ${lc}">${latTxt}</span>
        </div>
      </div>`;
    }).join('');
  }

  const failCount = failList.length;
  el.nodeHint.textContent = entries.length
    ? `${okList.length} 个优选成功${failCount ? ` · ${failCount} 个降级` : ''}`
    : '正在测速…';

  if (entries.length) {
    const newest = Math.min(...entries.map((e) => (typeof e.age === 'number' ? e.age : 0)));
    el.nodeFoot.textContent = `最近测速 ${relTime(Date.now() - newest)} · 缓存 10 分钟自动刷新 · 点击卡片复制域名`;
  }
}

// ---------- 渲染状态数据 ----------
function render(s) {
  state = s;
  renderBadge(s);

  const on = s.system.enable && s.proxy.running;
  document.title = on ? '● 已连接 · 网络加速器' : '网络加速器 · GitHub 与学术文献';

  el.stAccel.textContent = s.stats.accelerated;
  el.stActive.textContent = s.stats.active;
  el.stDown.innerHTML = fmtTraffic(s.stats.bytesDown);
  const totalRoute = s.stats.accelerated + s.stats.passthrough;
  el.stHit.textContent = totalRoute > 0 ? Math.round((s.stats.accelerated / totalRoute) * 100) + '%' : '—';

  const gitOn = !!s.git.http && s.git.http.includes(String(s.proxy.port));
  if (!gitBusy) el.gitToggle.checked = gitOn;
  if (!gitBusy) el.gitToggle.closest('.switch-row').classList.remove('is-busy');

  renderNodes(s.resolver.servers);
  renderConsole(s);
  if (!tourAutoScheduled) scheduleAutoTour();
}

function renderOffline() {
  el.badgeText.textContent = '连接已断开';
  el.badge.classList.remove('on');
  el.badge.classList.add('pending');
  el.console.dataset.state = 'bad';
  el.kicker.textContent = '连接已断开';
  el.title.textContent = '与本地加速服务的连接中断';
  el.desc.textContent = '面板无法访问本地接口，程序可能已退出。重新打开「网络加速器」即可恢复。';
  el.btnToggle.disabled = true;
  el.btnToggle.textContent = '服务未连接';
  el.btnToggle.className = 'btn btn-cta';
  el.btnRecheck.disabled = true;
  setCheckNote('无响应');
}

// ---------- 检测 ----------
async function runTest() {
  if (manualTesting) return;
  manualTesting = true;
  testStartedAt = Date.now();
  renderConsole(state);
  el.btnRecheck.disabled = true;
  el.btnRecheck.innerHTML = '<span class="loading"></span> 检测中';

  try {
    const r = await api('/api/test', 'POST');
    if (!r || typeof r.ok !== 'boolean') throw new Error('检测接口无响应');
    localTest = { at: Date.now(), result: r };
    await poll();
    toast(r.ok ? `连通正常 · ${r.ms} ms` : `检测未通过：${stageLabel(r.stage)}`, r.ok ? 2200 : 4200);
  } catch (e) {
    toast('检测失败：' + (e.message || '未知错误'), 4200);
  } finally {
    manualTesting = false;
    el.btnRecheck.disabled = false;
    el.btnRecheck.textContent = '重新检测';
    if (state) renderConsole(state);
  }
}

// ---------- 轮询 ----------
async function poll() {
  try {
    const s = await api('/api/status');
    if (s && s.ok) render(s);
    else renderOffline();
  } catch {
    renderOffline();
  }
}

function schedulePoll() {
  if (pollTimer) clearInterval(pollTimer);
  pollTimer = setInterval(poll, document.hidden ? 8000 : 2000);
}

function startPoll() {
  poll();
  schedulePoll();
}

// ---------- 心跳 ----------
// 让后台知道「面板窗口还开着」；窗口关掉后心跳自然停止，后台据此转入托盘常驻。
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
  schedulePoll();
  if (!document.hidden) { heartbeat(); poll(); }
});
heartbeat();
scheduleHeartbeat();

// ---------- 秒级时钟：只在检测中刷新耗时 ----------
function tickClock() {
  if (!state) return;
  const t = currentTest();
  if (manualTesting || t.running) {
    const sec = testStartedAt ? ((Date.now() - testStartedAt) / 1000) : 0;
    const slow = sec > 6 ? ' · 链路较慢，仍在等待' : '';
    setCheckNote(sec > 0 ? `检测中 · 已耗时 ${sec.toFixed(1)} 秒${slow}` : '检测中 · 请稍候');
  } else {
    setCheckNote('');
  }
}
clockTimer = setInterval(tickClock, 1000);

// ---------- 操作 ----------
async function toggle() {
  if (busy || !state) return;
  const on = state.system.enable && state.proxy.running;
  busy = true;
  el.btnToggle.disabled = true;
  const oldText = el.btnToggle.textContent;
  el.btnToggle.innerHTML = '<span class="loading"></span> 处理中';

  try {
    if (on) {
      await api('/api/proxy/off', 'POST');
      await api('/api/git/off', 'POST');
      await poll();
      toast('加速已关闭，系统代理已还原');
    } else {
      const r = await api('/api/proxy/on', 'POST');
      if (!r.ok) throw new Error(r.error || '开启失败');
      await api('/api/git/on', 'POST').catch(() => {});
      await poll();
      toast('加速已开启；需要复测连通性请点右上角「重新检测」');
    }
  } catch (e) {
    toast('操作失败：' + (e.message || '未知错误'), 4200);
    el.btnToggle.textContent = oldText;
  } finally {
    busy = false;
    if (state) render(state);
    else el.btnToggle.disabled = false;
  }
}

async function refreshNodes() {
  if (el.btnRefresh.disabled) return;
  el.btnRefresh.disabled = true;
  el.btnRefresh.innerHTML = '<span class="loading"></span> 测速中';
  try {
    await api('/api/refresh', 'POST', {});
    await poll();
    toast('节点测速完成；需要复测连通性请点「重新检测」');
  } catch (e) {
    toast('测速失败：' + (e.message || '未知错误'), 4000);
  } finally {
    el.btnRefresh.disabled = false;
    el.btnRefresh.textContent = '重新测速';
  }
}

async function toggleGit() {
  if (!state || gitBusy) return;
  const want = el.gitToggle.checked;
  gitBusy = true;
  gitTouched = true;
  el.gitToggle.closest('.switch-row').classList.add('is-busy');
  try {
    const r = await api(want ? '/api/git/on' : '/api/git/off', 'POST');
    if (!r || r.ok === false) throw new Error(r && r.error || '设置失败');
    toast(want ? 'Git 代理已配置，git clone 将走加速' : 'Git 代理已移除');
    await poll();
  } catch (e) {
    el.gitToggle.checked = !want;
    toast('操作失败：' + (e.message || '未知错误'), 4000);
  } finally {
    gitBusy = false;
    el.gitToggle.closest('.switch-row').classList.remove('is-busy');
  }
}

async function toggleAutostart() {
  const want = el.autostart.checked;
  try {
    const r = await api('/api/autostart', 'POST', { enabled: want });
    if (!r || r.ok === false) throw new Error(r && r.error || '设置失败');
    el.autostart.checked = !!r.enabled;
    toast(r.enabled ? '已开启开机自启' : '已关闭开机自启');
  } catch (e) {
    el.autostart.checked = !want;
    toast('设置失败：' + (e.message || '未知错误'), 4000);
  }
}

async function restoreNetwork() {
  if (!confirm('将关闭加速并清除系统代理设置，恢复普通上网。\n\n确定继续吗？')) return;
  const old = el.btnRestore.textContent;
  el.btnRestore.disabled = true;
  el.btnRestore.innerHTML = '<span class="loading"></span> 恢复中';
  try {
    const r = await api('/api/restore', 'POST');
    if (!r || !r.ok) throw new Error((r && r.error) || '恢复失败');
    await poll();
    toast('已清除代理残留，请重新打开网页试试');
  } catch (e) {
    toast('恢复失败：' + (e.message || '未知错误'), 4200);
  } finally {
    el.btnRestore.disabled = false;
    el.btnRestore.textContent = old;
  }
}

// 收进托盘：窗口隐藏、加速继续跑。
// 右上角 × 与这个按钮做的是同一件事，真正的「退出」只留在托盘右键菜单里，
// 避免「× 已经是退出，旁边又有一个退出程序」的重复。
async function hideToTray() {
  try {
    const r = await api('/api/tray/hide', 'POST');
    if (!r || !r.ok) throw new Error((r && r.error) || 'NO_TRAY');
    toast('已收进托盘，加速继续运行。双击右下角托盘图标可重新打开', 3600);
    return;
  } catch { /* 托盘不可用，落到下面的一次性退出兜底 */ }

  if (!confirm('这台电脑上托盘图标没能启动（可能被安全策略拦截）。\n\n要不要直接完全退出？退出后会还原系统代理与 Git 配置。')) return;
  try { await api('/api/shutdown', 'POST'); } catch { /* 忽略 */ }
  document.body.innerHTML = '<div style="display:grid;place-items:center;height:100vh;font-family:sans-serif;color:#55627a"><div style="text-align:center"><h2 style="font-size:18px;margin-bottom:8px">加速已退出</h2><p style="font-size:13px">系统代理与 Git 设置已还原，可关闭此页面。</p></div></div>';
  if (pollTimer) clearInterval(pollTimer);
  if (clockTimer) clearInterval(clockTimer);
  if (hbTimer) clearInterval(hbTimer);
}

async function copyText(text, msg) {
  try {
    await navigator.clipboard.writeText(text);
  } catch {
    const ta = document.createElement('textarea');
    ta.value = text;
    ta.style.position = 'fixed';
    ta.style.opacity = '0';
    document.body.appendChild(ta);
    ta.select();
    try { document.execCommand('copy'); } catch { /* 忽略 */ }
    ta.remove();
  }
  toast(msg);
}

async function loadAutostart() {
  try {
    const r = await api('/api/autostart');
    el.autostart.checked = !!r.enabled;
  } catch { /* 忽略 */ }
}

// ---------- 事件绑定 ----------
el.btnToggle.addEventListener('click', toggle);
el.btnRecheck.addEventListener('click', runTest);
el.btnRefresh.addEventListener('click', refreshNodes);
el.btnTray.addEventListener('click', hideToTray);
el.btnRestore.addEventListener('click', restoreNetwork);
el.gitToggle.addEventListener('change', toggleGit);
el.autostart.addEventListener('change', toggleAutostart);

el.btnGuide.addEventListener('click', openTour);
el.tourNext.addEventListener('click', nextStep);
el.tourPrev.addEventListener('click', () => gotoStep(tourIndex - 1));
el.tourSkip.addEventListener('click', () => closeTour(true));
el.tourClose.addEventListener('click', () => closeTour(true));
el.tour.addEventListener('click', (e) => {
  if (e.target.closest('[data-tour-close]')) closeTour(true);
});
el.tourDots.addEventListener('click', (e) => {
  const dot = e.target.closest('.tour-dot');
  if (dot) gotoStep(Number(dot.dataset.step));
});

document.addEventListener('keydown', (e) => {
  if (!tourOpen) return;
  if (e.key === 'Escape') { e.preventDefault(); closeTour(true); }
  else if (e.key === 'ArrowRight') { e.preventDefault(); nextStep(); }
  else if (e.key === 'ArrowLeft') { e.preventDefault(); gotoStep(tourIndex - 1); }
  else if (e.key === 'Tab') { trapTourFocus(e); }
});

el.filters.addEventListener('click', (e) => {
  const chip = e.target.closest('.chip');
  if (!chip) return;
  filter = chip.dataset.filter;
  [...el.filters.children].forEach((c) => c.classList.toggle('is-on', c === chip));
  renderNodes(lastServers);
});

el.nodeList.addEventListener('click', (e) => {
  const node = e.target.closest('.node[data-host]');
  if (!node) return;
  copyText(node.dataset.host, `已复制 ${node.dataset.host}`);
});

el.tabs.addEventListener('click', (e) => {
  const tab = e.target.closest('.tab');
  if (!tab) return;
  [...el.tabs.children].forEach((t) => t.classList.toggle('is-on', t === tab));
  document.querySelectorAll('.panel').forEach((p) => { p.hidden = p.dataset.panel !== tab.dataset.tab; });
});

// 链接统一交给后台在加速器自己的浏览器窗口打开（强制走代理）
document.addEventListener('click', (e) => {
  const a = e.target.closest('a[href^="http"]');
  if (!a) return;
  e.preventDefault();
  api('/api/open', 'POST', { url: a.getAttribute('href') })
    .catch(() => { try { window.open(a.getAttribute('href'), '_blank'); } catch { /* 忽略 */ } });
});

// ---------- 启动 ----------
loadAutostart();
startPoll();