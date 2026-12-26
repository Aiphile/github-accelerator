'use strict';
// 本地 CONNECT 隧道代理：GitHub 域名走 IP 优选，其余域名原样透传
// 设计要点：不做 MITM，端到端 TLS 透传，因此无需安装根证书
const http = require('http');
const net = require('net');
const dns = require('dns');
const CFG = require('./config');
const { Resolver, isSpeedHost } = require('./resolver');

const dnsLookup = dns.promises.lookup;

// 首屏等待优选的时限；超时则先直连，避免用户干等
// （GitHub：直连经常完全失败，值得等；学术站点：直连能通，短等即可）
const FALLBACK_WAIT = 5000;

const ACADEMIC_SUFFIXES = CFG.ACADEMIC_SUFFIXES || [];

function matchList(host, list) {
  const h = String(host || '').toLowerCase().replace(/\.$/, '');
  return list.some((s) => h === s || h.endsWith('.' + s));
}

function matchDomain(host) {
  return matchList(host, CFG.PROXY_SUFFIXES) || matchList(host, ACADEMIC_SUFFIXES);
}

function isAcademicDomain(host) {
  return matchList(host, ACADEMIC_SUFFIXES);
}

function isLimited(host) {
  return matchList(host, CFG.LIMITED_DOMAINS);
}

function parseHostPort(authority, defPort = 443) {
  const s = String(authority || '');
  const idx = s.lastIndexOf(':');
  if (idx > 0) {
    const port = parseInt(s.slice(idx + 1), 10);
    if (!Number.isNaN(port)) return { host: s.slice(0, idx), port };
  }
  return { host: s, port: defPort };
}

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

function withTimeout(promise, ms) {
  return Promise.race([promise, sleep(ms).then(() => null)]);
}

class AcceleratorProxy {
  constructor() {
    this.resolver = new Resolver();
    this.server = null;
    this.sockets = new Set(); // 追踪所有客户端连接，退出时主动断开，避免卡在 server.close 等 3 秒
    this.stats = {
      startedAt: null,
      total: 0,
      active: 0,
      accelerated: 0,
      passthrough: 0,
      failed: 0,
      bytesUp: 0,
      bytesDown: 0,
      recent: [],
    };
  }

  log(msg) {
    this.stats.recent.push({ t: Date.now(), msg });
    if (this.stats.recent.length > 60) this.stats.recent.shift();
    console.log(`[proxy] ${msg}`);
  }

  dial(addr, port, timeout = 8000) {
    return new Promise((resolve, reject) => {
      const s = net.connect({ host: addr, port });
      let settled = false;
      const ok = () => { if (!settled) { settled = true; s.setTimeout(0); resolve(s); } };
      const fail = (e) => { if (!settled) { settled = true; s.destroy(); reject(e); } };
      s.once('connect', ok);
      s.once('error', fail);
      s.setTimeout(timeout, () => fail(new Error('DIAL_TIMEOUT')));
    });
  }

  // 候选并行竞速：同一个域名的不同 IP 是等价端点，谁先连上就用谁。
  // 串行重试会让失败场景退化成 N×超时（实测 3 个候选 8s 超时 = 24s），必须并发。
  tryCandidates(entry, port, max = 3, timeout = 5000) {
    if (!entry || !entry.ok) return Promise.resolve(null);
    const ips = [];
    if (entry.ip) ips.push(entry.ip);
    for (const c of entry.candidates || []) {
      if (c && c.ip && ips.indexOf(c.ip) === -1) ips.push(c.ip);
      if (ips.length >= max) break;
    }
    if (!ips.length) return Promise.resolve(null);

    return new Promise((resolve) => {
      let settled = false;
      let remaining = ips.length;
      const finish = (v) => { if (!settled) { settled = true; resolve(v); } };

      ips.forEach((ip, i) => {
        // 错开启动，避免同一瞬间打满链路
        setTimeout(() => {
          if (settled) return;
          this.dial(ip, port, timeout).then((socket) => {
            if (settled) { try { socket.destroy(); } catch { /* 忽略 */ } return; }
            finish({ socket, ip, ms: entry.ms });
          }).catch(() => {
            if (--remaining === 0) finish(null);
          });
        }, i * 150);
      });
    });
  }

  // 建连策略（按域名类型分档）
  // GitHub：直连经常完全失败，值得等几百毫秒拿优选结果
  // 资料站点：直连本就能通，绝不为测速阻塞首屏 ——
  //   缓存命中就用优选结果，未命中则后台测速，下次访问自动生效
  async establish(host, port) {
    const optimized = matchDomain(host) && !isLimited(host);
    if (!optimized) {
      const { address } = await dnsLookup(host, { family: 4 });
      return { socket: await this.dial(address, port), via: 'passthrough', ip: address };
    }

    // 整个建连过程的总时限，防止极端情况下多级兜底叠加成半分钟
    const deadline = Date.now() + (CFG.CONNECT_DEADLINE || 18000);
    const left = () => deadline - Date.now();

    // 严格校验的核心域名（github.com / api / codeload）：不走系统 DNS 直连。
    // 这些域名的系统 DNS 答案经常被污染或指向已限流的边缘 IP，「TCP 能连、TLS 卡死」
    // 会拖满 8～10 秒才报错；统一等优选结果，全失败再走兜底候选。
    const strictHost = !isAcademicDomain(host)
      && CFG.PROBE_PATH && typeof CFG.PROBE_PATH[host] === 'string';

    let entry;
    if (isAcademicDomain(host)) {
      entry = this.resolver.peek(host);
      // 未命中就别等：先让页面走直连，测速延后启动 ——
      // 立刻测速会开 10 路并发连接，和正在加载的页面抢带宽，
      // 实测能把 4.2s 的页面拖到 7.6s。延后 1.5s 避开首屏。
      if (!entry) {
        const t = setTimeout(() => { this.resolver.pick(host).catch(() => {}); }, 1500);
        if (t.unref) t.unref();
      }
    } else {
      // GitHub 主站要多等一会儿：首次访问（或刚启动）时解析可能正在跨两波探测，
      // 早退成 502 会让浏览器直接显示「无法访问此网站」，比多等几秒更糟。
      const waitMs = strictHost
        ? Math.max(CFG.OPTIMIZE_WAIT || 2200, 7000)
        : (CFG.OPTIMIZE_WAIT || 2200);
      entry = await withTimeout(this.resolver.pick(host).catch(() => null),
        Math.min(waitMs, Math.max(0, left())));
      // 等待窗口刚结束就已经解析完成：补拿一次，避免白白走直连
      if (!entry) entry = this.resolver.peek(host);
    }

    const entryIps = (e) => {
      const ips = [];
      if (e && e.ip) ips.push(e.ip);
      for (const c of (e && e.candidates) || []) if (c && c.ip) ips.push(c.ip);
      return [...new Set(ips)];
    };
    // 备用候选最多带 3 个：优先用其它已探测通过的 IP，不够再补未探测的种子候选；
    // 每个最多等 3 秒首包，太多会把失败场景拖到几十秒
    const altsOf = (e, usedIp) => {
      const ips = entryIps(e);
      for (const ip of (e && e.fallbacks) || []) {
        if (ip && ips.indexOf(ip) === -1) ips.push(ip);
      }
      return ips.filter((x) => x !== usedIp).slice(0, 3);
    };

    // 记录已经尝试过的缓存对象，避免同一份失效候选被多级重复重试
    const tried = new Set();

    // 直连兜底也带备用候选：系统 DNS 指向的边缘 IP 可能「TCP 能连、TLS 卡死」，
    // 有了 alts，隧道层看门狗仍能在 2.5 秒后无感切到可用 IP。
    const directAlts = (usedIp) => {
      const seen = new Set([usedIp]);
      const out = [];
      const add = (ip) => { if (ip && !seen.has(ip)) { seen.add(ip); out.push(ip); } };
      const cached = this.resolver.peek(host);
      if (cached) {
        entryIps(cached).forEach(add);
        ((cached && cached.fallbacks) || []).forEach(add);
      }
      // 美国前端优先作为直连失败后的备选（国内边缘被限流时它们通常仍可握手）
      const seeds = [...(CFG.SEED_IPS[host] || [])]
        .sort((a, b) => (/^140\.82\./.test(a) ? 0 : 1) - (/^140\.82\./.test(b) ? 0 : 1));
      seeds.forEach(add);
      return out.slice(0, 3);
    };

    // 一级：优选 IP（按测速排序，并行竞速）
    // 下载型域名（吞吐优选的）例外：直接连吞吐排第一的 IP，不走 TCP 抢先竞速——
    // 竞速比的是谁先连上，赢家可能恰好是下载很慢的节点（实测差 28 倍）。
    if (entry && entry.ok && left() > 0) {
      tried.add(entry);
      if (isSpeedHost(host) && entry.kbps > 0) {
        try {
          const socket = await this.dial(entry.ip, port, Math.min(5000, left()));
          return { socket, ip: entry.ip, ms: entry.ms, via: 'accelerated', alts: altsOf(entry, entry.ip) };
        } catch { /* 吞吐第一的 IP 连不上 → 继续走下面的竞速/兜底 */ }
      }
      const hit = await this.tryCandidates(entry, port, 3, Math.min(5000, left()));
      if (hit) {
        // 命中的是备用候选也照常使用，不再立刻触发重新测速：
        // 负载均衡/抖动时首选 TCP 偶尔慢于备用很正常，频繁 refresh 会变成探测风暴。
        return {
          ...hit,
          via: hit.ip === entry.ip ? 'accelerated' : 'accelerated-alt',
          alts: altsOf(entry, hit.ip),
        };
      }
    }

    // 二级：系统 DNS 直连（不阻塞用户）。核心 GitHub 域名跳过这一级。
    if (!strictHost && left() > 0) {
      try {
        const { address } = await dnsLookup(host, { family: 4 });
        const socket = await this.dial(address, port, Math.min(5000, left()));
        return { socket, via: 'direct', ip: address, alts: directAlts(address) };
      } catch { /* 直连失败 —— 典型的 DNS 污染或链路受限场景 */ }
    }

    // 三级：等待/复用优选结果兜底
    // 注意：优先用新鲜缓存或正在进行的 pick，绝不在这里 refresh 把刚解析好的结果删掉。
    if (left() > 0) {
      let late = entry && entry.ok ? entry : this.resolver.peek(host);
      if (!late || !late.ok) {
        late = await withTimeout(this.resolver.pick(host).catch(() => null),
          Math.min(FALLBACK_WAIT, left()));
      }
      if (late && !late.ok) {
        // 刚完成的一轮测速已失败：不再立刻抛错（否则浏览器直接收到 502），
        // 先记住失败结果、不 refresh（避免探测风暴），继续走下面的兜底候选。
      }
      if (late && late.ok && !tried.has(late)) {
        tried.add(late);
        const hit = await this.tryCandidates(late, port, 3, Math.min(5000, Math.max(1000, left())));
        if (hit) return { ...hit, via: 'accelerated-late', alts: altsOf(late, hit.ip) };
      }
    }

    // 四级：仅处理两类情况——缓存候选 TCP 全部失效（需要重测），或仍在进行中的解析刚出结果
    if (left() > 0) {
      let fresh = null;
      if (entry && entry.ok) {
        fresh = await withTimeout(this.resolver.refresh(host).catch(() => null),
          Math.min(FALLBACK_WAIT, left()));
      } else {
        fresh = await withTimeout(this.resolver.pick(host).catch(() => null),
          Math.min(FALLBACK_WAIT, left()));
      }
      if (fresh && fresh.ok) {
        const hit = await this.tryCandidates(fresh, port, 3, Math.max(1000, left()));
        if (hit) return { ...hit, via: 'accelerated-fresh', alts: altsOf(fresh, hit.ip) };
      }
    }

    // 五级：兜底候选 TCP 竞速（只等 TCP，TLS 阶段由 bridge 的首包看门狗负责切换）。
    // 解决「探测超时但实际能连」：测速探测本身可能被限流/超时，直接 502 太武断；
    // 只要 TCP 能连上、TLS 有回包，浏览器就能正常打开页面。
    if (left() > 0) {
      const cur = this.resolver.peek(host) || entry;
      const fbIps = [...new Set([
        ...((cur && cur.fallbacks) || []),
        ...((entry && entry.fallbacks) || []),
      ])].slice(0, 3);
      if (fbIps.length) {
        const hit = await this.tryCandidates(
          { ok: true, candidates: fbIps.map((ip) => ({ ip })) },
          port, fbIps.length, Math.min(3500, Math.max(1000, left()))
        );
        if (hit) {
          return { ...hit, via: 'accelerated-fallback', alts: fbIps.filter((ip) => ip !== hit.ip).slice(0, 3) };
        }
      }
    }

    throw new Error('UNREACHABLE');
  }

  // 隧道建立后、收到服务端第一个字节前的可靠性保障：
  // 选中的 IP 可能「TCP 秒连，但 TLS 握手卡死」（实测 57.155.223.240 时好时坏）。
  // 此时 CONNECT 200 已发给客户端，浏览器正在等 ServerHello。这里缓存客户端发出的
  // ClientHello；3 秒内上游没有任何回包，就复用这串字节换下一个候选 IP 重试，
  // 浏览器端 TLS 无感，不再出现 TLS_TIMEOUT。
  bridge(clientSocket, upstream, opts) {
    const { host, port, ip, alts = [] } = opts;
    const FIRST_BYTE_TIMEOUT = 2500;
    const MAX_BUFFER = 256 * 1024;
    let current = upstream;
    let currentIp = ip;
    let phase = 'probe'; // probe 等首包；piping 已双向直通；dead 已结束
    let switching = false;
    let watchdog = null;
    let buffer = [];
    let bufferedBytes = 0;
    const queue = alts.slice();
    // 没有备用候选时不启用首包看门狗，保持原来的长超时行为，避免误伤慢站点
    const canRetry = queue.length > 0;

    const clearWatchdog = () => { if (watchdog) { clearTimeout(watchdog); watchdog = null; } };

    const attach = (sock) => {
      sock.on('data', (c) => { this.stats.bytesDown += c.length; });
      const onData = (chunk) => {
        if (sock !== current || phase !== 'probe') return;
        phase = 'piping';
        clearWatchdog();
        buffer = null;
        clientSocket.removeListener('data', onClientData);
        // 先手动写入首个回包，再改为管道双向直通
        try { clientSocket.write(chunk); } catch { /* 客户端断开由 close 处理 */ }
        sock.removeListener('data', onData);
        sock.pipe(clientSocket);
        clientSocket.pipe(sock);
      };
      const onFail = () => {
        if (sock !== current) return;
        if (phase === 'probe') {
          if (!switching) switchNext();
          return;
        }
        if (phase === 'piping') {
          phase = 'dead';
          try { clientSocket.destroy(); } catch { /* 忽略 */ }
        }
      };
      sock._bridge = { onData, onFail };
      sock.on('data', onData);
      sock.on('error', onFail);
      sock.on('close', onFail);
    };

    const detach = (sock) => {
      const h = sock && sock._bridge;
      if (!h) return;
      sock.removeListener('data', h.onData);
      sock.removeListener('error', h.onFail);
      sock.removeListener('close', h.onFail);
      sock._bridge = null;
    };

    const arm = () => {
      clearWatchdog();
      watchdog = setTimeout(() => {
        watchdog = null;
        if (phase === 'probe' && !switching) switchNext();
      }, FIRST_BYTE_TIMEOUT);
      if (watchdog.unref) watchdog.unref();
    };

    const switchNext = () => {
      if (phase !== 'probe' || switching) return;
      switching = true;
      clearWatchdog();
      const old = current;
      detach(old);
      try { old.destroy(); } catch { /* 忽略 */ }
      const nextIp = queue.shift();
      if (!nextIp) {
        phase = 'dead';
        try { clientSocket.destroy(); } catch { /* 忽略 */ }
        return;
      }
      this.log(`${host} ${currentIp} 无回包，切换候选 ${nextIp}`);
      this.dial(nextIp, port, 2500).then((sock) => {
        if (phase !== 'probe') { try { sock.destroy(); } catch { /* 忽略 */ } return; }
        current = sock;
        currentIp = nextIp;
        switching = false;
        attach(sock);
        try { for (const chunk of buffer) sock.write(chunk); } catch { /* 交给 error/close */ }
        if (buffer.length) arm();
      }).catch(() => {
        switching = false;
        switchNext();
      });
    };

    function onClientData(chunk) {
      if (phase !== 'probe') return;
      if (buffer) {
        buffer.push(chunk);
        bufferedBytes += chunk.length;
      }
      if (!switching) {
        try { current.write(chunk); } catch { switchNext(); return; }
        if (!watchdog && canRetry) arm();
      }
      if (buffer && bufferedBytes > MAX_BUFFER && !switching) switchNext();
    }

    clientSocket.on('data', (c) => { this.stats.bytesUp += c.length; });
    clientSocket.on('close', () => {
      phase = 'dead';
      clearWatchdog();
      detach(current);
      try { current.destroy(); } catch { /* 忽略 */ }
    });

    attach(current);
    clientSocket.on('data', onClientData);
    if (opts.head && opts.head.length) {
      buffer.push(opts.head);
      bufferedBytes += opts.head.length;
      try { current.write(opts.head); if (canRetry) arm(); } catch { /* 交给 error/close */ }
    }
  }

  createServer() {
    const server = http.createServer();
    server.on('connection', (sock) => {
      this.sockets.add(sock);
      sock.on('close', () => this.sockets.delete(sock));
    });

    // 普通 HTTP 请求：仅做转发（GitHub 全站 HTTPS，实际都会走 CONNECT）
    server.on('request', (req, res) => {
      let target;
      try { target = new URL(req.url); } catch { res.writeHead(400).end('Bad Request'); return; }

      const up = http.request(
        {
          host: target.hostname,
          port: target.port || 80,
          method: req.method,
          path: target.pathname + target.search,
          headers: { ...req.headers, host: target.host },
          timeout: 20000,
        },
        (upRes) => {
          res.writeHead(upRes.statusCode || 502, upRes.headers);
          upRes.pipe(res);
          upRes.on('data', (c) => { this.stats.bytesDown += c.length; });
        }
      );
      up.on('error', () => { try { res.writeHead(502).end('Upstream Error'); } catch {} });
      up.on('timeout', () => up.destroy());
      req.on('data', (c) => { this.stats.bytesUp += c.length; });
      req.pipe(up);
    });

    // HTTPS CONNECT 隧道
    server.on('connect', (req, clientSocket, head) => {
      const { host, port } = parseHostPort(req.url, 443);
      this.stats.total++;
      this.stats.active++;

      let released = false;
      const release = () => {
        if (released) return;
        released = true;
        this.stats.active = Math.max(0, this.stats.active - 1);
      };

      clientSocket.on('error', () => {});
      clientSocket.setTimeout(180000, () => { try { clientSocket.destroy(); } catch {} });
      clientSocket.on('close', release);

      this.establish(host, port).then((res) => {
        const { socket: upstream, via, ip } = res;
        if (via.startsWith('accelerated')) this.stats.accelerated++;
        else if (via === 'passthrough') this.stats.passthrough++;

        try {
          clientSocket.write('HTTP/1.1 200 Connection Established\r\nProxy-Agent: GitHubAccelerator/1.0\r\n\r\n');
        } catch { try { upstream.destroy(); } catch {} return; }

        // 管道前挂上 TLS 首包看门狗：候选 IP 握手若卡住，自动换下一个候选
        this.bridge(clientSocket, upstream, { host, port, ip, alts: res.alts || [], head });

        if (this.stats.total % 25 === 1) {
          this.log(`${host} → ${ip} (${via})`);
        }
      }).catch(() => {
        this.stats.failed++;
        try { clientSocket.end('HTTP/1.1 502 Bad Gateway\r\n\r\n'); } catch {}
        release();
      });
    });

    this.server = server;
    return server;
  }

  listen() {
    return new Promise((resolve, reject) => {
      const server = this.createServer();
      server.once('error', reject);
      server.listen(CFG.PROXY_PORT, CFG.PROXY_HOST, () => {
        this.stats.startedAt = Date.now();
        console.log(`[proxy] 监听 ${CFG.PROXY_HOST}:${CFG.PROXY_PORT}`);
        resolve();
      });
    });
  }

  close() {
    this.resolver.stopAutoRefresh();
    if (!this.server) return Promise.resolve();
    // 注意：server.close() 只会停止接受新连接，已建立的隧道（如浏览器长连接）
    // 会让回调永远不触发，导致程序卡在退出流程。必须主动断开活动连接并加超时兜底。
    return new Promise((resolve) => {
      let done = false;
      const finish = () => { if (!done) { done = true; resolve(); } };
      const timer = setTimeout(finish, 1500);
      if (timer.unref) timer.unref();
      try { this.server.close(finish); } catch { finish(); }
      try { this.server.closeAllConnections(); } catch { /* 旧版本 Node 无此方法 */ }
      // CONNECT 升级后的隧道不会被 closeAllConnections 完全覆盖，逐个销毁保证立即退出
      for (const sock of this.sockets) {
        try { sock.destroy(); } catch { /* 忽略 */ }
      }
      this.sockets.clear();
    });
  }
}

module.exports = { AcceleratorProxy, matchDomain };
