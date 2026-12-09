'use strict';
// 本地 CONNECT 隧道代理：GitHub 域名走 IP 优选，其余域名原样透传
// 设计要点：不做 MITM，端到端 TLS 透传，因此无需安装根证书
const http = require('http');
const net = require('net');
const dns = require('dns');
const CFG = require('./config');
const { Resolver } = require('./resolver');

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
      entry = await withTimeout(this.resolver.pick(host).catch(() => null),
        Math.min(CFG.OPTIMIZE_WAIT, Math.max(0, left())));
    }

    // 一级：优选 IP（按测速排序，并行竞速）
    if (entry && entry.ok && left() > 0) {
      const hit = await this.tryCandidates(entry, port, 3, Math.min(5000, left()));
      if (hit) {
        if (hit.ip !== entry.ip) {
          // 首选 IP 已失效，后台重新测速让缓存自愈
          this.resolver.refresh(host).catch(() => {});
        }
        return { ...hit, via: hit.ip === entry.ip ? 'accelerated' : 'accelerated-alt' };
      }
    }

    // 二级：系统 DNS 直连（不阻塞用户）
    if (left() > 0) {
      try {
        const { address } = await dnsLookup(host, { family: 4 });
        const socket = await this.dial(address, port, Math.min(5000, left()));
        return { socket, via: 'direct', ip: address };
      } catch { /* 直连失败 —— 典型的 DNS 污染或链路受限场景 */ }
    }

    // 三级：等优选结果兜底（直连已失败，此时等待是值得的）
    if (left() > 0) {
      const late = entry && entry.ok
        ? entry
        : await withTimeout(this.resolver.refresh(host).catch(() => null),
            Math.min(FALLBACK_WAIT, left()));
      const hit = await this.tryCandidates(late, port, 3, Math.min(5000, Math.max(1000, left())));
      if (hit) return { ...hit, via: 'accelerated-late' };
    }

    // 四级：缓存候选全部失效，强制重新测速后再试一次
    if (left() > 0) {
      const fresh = await withTimeout(this.resolver.refresh(host).catch(() => null),
        Math.min(FALLBACK_WAIT, left()));
      const hit = await this.tryCandidates(fresh, port, 3, Math.max(1000, left()));
      if (hit) return { ...hit, via: 'accelerated-fresh' };
    }

    throw new Error('UNREACHABLE');
  }

  createServer() {
    const server = http.createServer();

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

      this.establish(host, port).then(({ socket: upstream, via, ip }) => {
        if (via.startsWith('accelerated')) this.stats.accelerated++;
        else if (via === 'passthrough') this.stats.passthrough++;

        upstream.on('error', () => { try { clientSocket.destroy(); } catch {} release(); });
        upstream.on('close', () => { try { clientSocket.destroy(); } catch {} release(); });

        try {
          clientSocket.write('HTTP/1.1 200 Connection Established\r\nProxy-Agent: GitHubAccelerator/1.0\r\n\r\n');
        } catch { try { upstream.destroy(); } catch {} return; }

        if (head && head.length) upstream.write(head);

        clientSocket.on('data', (c) => { this.stats.bytesUp += c.length; });
        upstream.on('data', (c) => { this.stats.bytesDown += c.length; });
        clientSocket.on('close', () => { try { upstream.destroy(); } catch {} });

        clientSocket.pipe(upstream);
        upstream.pipe(clientSocket);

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
      const timer = setTimeout(finish, 3000);
      if (timer.unref) timer.unref();
      try { this.server.close(finish); } catch { finish(); }
      try { this.server.closeAllConnections(); } catch { /* 旧版本 Node 无此方法 */ }
    });
  }
}

module.exports = { AcceleratorProxy, matchDomain };
