'use strict';
// DoH 解析 + IP 并发测速优选 + 缓存
const https = require('https');
const tls = require('tls');
const dns = require('dns');

const CFG = require('./config');

const ACADEMIC = CFG.ACADEMIC_SUFFIXES || [];
function isAcademicHost(host) {
  const h = String(host || '').toLowerCase();
  return ACADEMIC.some((s) => h === s || h.endsWith('.' + s));
}

// 通配证书覆盖但后端不同的子域：不允许跨域名共享 IP
const FAMILY_EXCLUDE = CFG.CERT_FAMILY_EXCLUDE || [];
function isFamilyExcluded(host) {
  const h = String(host || '').toLowerCase();
  return FAMILY_EXCLUDE.some((s) => h === s || h.endsWith('.' + s));
}

// 需要补充 Cloudflare 同族候选的站点
const CDN_POOL_FOR = CFG.CDN_POOL_FOR || [];
function isCdnPoolHost(host) {
  const h = String(host || '').toLowerCase();
  return CDN_POOL_FOR.some((s) => h === s || h.endsWith('.' + s));
}

// 下载型域名：按实测吞吐排序（握手快 ≠ 下载快，见 config.SPEED_HOSTS 注释）
const SPEED_HOSTS = CFG.SPEED_HOSTS || [];
function isSpeedHost(host) {
  const h = String(host || '').toLowerCase();
  return SPEED_HOSTS.some((s) => h === s || h.endsWith('.' + s));
}

// 吞吐采样测速：通过指定 IP 直连 host（证书照常校验），读取最多 maxBytes
// 或持续到 maxMs 后掐断，返回 { ok, kbps, bytes, ms }。
// 只对已通过证书 + 后端校验的候选调用，不参与淘汰判定。
function speedProbe(ip, host, path, opts = {}) {
  const maxBytes = opts.maxBytes || 1200000;
  const maxMs = opts.maxMs || 3500;
  return new Promise((resolve) => {
    const t0 = Date.now();
    let firstByteAt = 0;
    let bytes = 0;
    let done = false;
    let req = null;
    const finish = (extra = {}) => {
      if (done) return;
      done = true;
      const endAt = Date.now();
      const flowMs = Math.max(endAt - (firstByteAt || t0), 30);
      const kbps = bytes > 0 ? Math.round(bytes / 1024 / (flowMs / 1000)) : 0;
      try { if (req) req.destroy(); } catch { /* 忽略 */ }
      resolve({ ip, ok: kbps > 0, kbps, bytes, ms: endAt - t0, ...extra });
    };
    req = https.request({
      host,
      servername: host,
      path,
      method: 'GET',
      headers: {
        Host: host,
        'User-Agent': 'Mozilla/5.0 (compatible; AcceleratorSpeedProbe/1.0)',
        'Accept-Encoding': 'identity',
      },
      timeout: maxMs + 4000,
      createConnection: () => tls.connect({ host: ip, port: 443, servername: host, rejectUnauthorized: true, timeout: 8000 }),
    }, (res) => {
      if ((res.statusCode || 0) >= 300) { res.resume(); return finish({ status: res.statusCode }); }
      res.on('data', (c) => {
        if (!firstByteAt) firstByteAt = Date.now();
        bytes += c.length;
        if (bytes >= maxBytes || Date.now() - t0 >= maxMs) finish({ status: res.statusCode });
      });
      res.on('end', () => finish({ status: res.statusCode, ended: true }));
      res.on('error', (e) => finish({ err: e.code || e.message }));
    });
    req.on('error', (e) => finish({ err: e.code || e.message }));
    req.on('timeout', () => finish({ err: 'TIMEOUT' }));
    req.end();
  });
}

// 对一组已通过校验的候选做吞吐探测；返回原数组元素 + kbps 字段（测不出来的 kbps=0）
async function probeSpeeds(good, host) {
  const spec = (CFG.SPEED_SAMPLE || {})[host];
  if (!spec || !(spec.paths || []).length || !good.length) return null;
  const results = await mapLimit(good, spec.concurrency || 4, async (g) => {
    for (const p of spec.paths) {
      const r = await speedProbe(g.ip, host, p, spec);
      if (r.ok) return { ...g, kbps: r.kbps };
    }
    return { ...g, kbps: 0 };
  });
  if (!results.some((r) => r && r.kbps > 0)) return null;
  const measured = results.filter((r) => r && r.kbps > 0).sort((a, b) => b.kbps - a.kbps);
  const rest = results.filter((r) => r && !(r.kbps > 0));
  return [...measured, ...rest];
}

// 并发受限的 map
async function mapLimit(items, limit, fn) {
  const results = new Array(items.length);
  let cursor = 0;
  const n = Math.max(1, Math.min(limit, items.length));
  const workers = Array.from({ length: n }, async () => {
    for (;;) {
      const i = cursor++;
      if (i >= items.length) return;
      try { results[i] = await fn(items[i], i); }
      catch (e) { results[i] = { ok: false, err: e.code || e.message }; }
    }
  });
  await Promise.all(workers);
  return results;
}

// 给辅助解析步骤（系统 DNS / DoH）加硬超时：它们只是补充候选，
// 任何一个卡住都不能拖慢已经拿到种子 IP 的主流程。
function withTimeoutFallback(promise, ms, fallback) {
  return new Promise((resolve) => {
    let settled = false;
    const finish = (v) => { if (settled) return; settled = true; clearTimeout(timer); resolve(v); };
    const timer = setTimeout(() => finish(fallback), ms);
    if (timer.unref) timer.unref();
    Promise.resolve(promise).then(finish, () => finish(fallback));
  });
}

function dohQuery(host, provider, timeout = 2500) {
  return new Promise((resolve) => {
    let settled = false;
    const done = (v) => { if (!settled) { settled = true; resolve(v); } };
    const req = https.get(
      provider.url(encodeURIComponent(host)),
      { headers: { Accept: 'application/dns-json' }, timeout },
      (res) => {
        let body = '';
        res.setEncoding('utf8');
        res.on('data', (c) => { body += c; });
        res.on('end', () => {
          try {
            const j = JSON.parse(body);
            const ips = (j.Answer || [])
              .filter((a) => a.type === 1 && /^\d+\.\d+\.\d+\.\d+$/.test(a.data))
              .map((a) => a.data);
            done([...new Set(ips)]);
          } catch { done([]); }
        });
      }
    );
    req.on('error', () => done([]));
    req.on('timeout', () => { req.destroy(); done([]); });
  });
}

// TLS 握手测速 + 三步校验：
//   1) 证书有效性（rejectUnauthorized + servername）
//   2) 后端正确性：发一个 HEAD 探测，被判定为错误服务（400/421）的节点直接淘汰
// 为什么需要第 2 步：*.github.com 是通配证书，用 api 前端的 IP 去连 github.com
// 证书校验能通过，服务端却返回 400 Bad Request（实测 20.205.243.165 / .168）。
// 只靠证书会挑出「合法但错误」的节点，用户看到的是打不开的页面。
const BACKEND_CHECK_TIMEOUT = 2500;
const PROBE_PATHS = CFG.PROBE_PATH || {};

function probeIP(ip, host, timeout = CFG.PROBE_TIMEOUT) {
  return new Promise((resolve) => {
    const t0 = process.hrtime.bigint();
    let settled = false;
    let hardTimer = null;
    let sock = null;
    const done = (r) => {
      if (settled) return;
      settled = true;
      if (hardTimer) { clearTimeout(hardTimer); hardTimer = null; }
      resolve(r);
    };
    sock = tls.connect(
      { host: ip, port: 443, servername: host, timeout, rejectUnauthorized: true },
      () => {
        const ms = Number(process.hrtime.bigint() - t0) / 1e6;
        if (!sock.authorized) {
          sock.destroy();
          return done({ ip, ok: false, ms: -1, err: 'CERT_INVALID' });
        }
        const proto = sock.getProtocol();

        // 后端校验：只有明确收到 400 / 421 才判定为错误服务；
        // 超时或无响应一律放行（很多站点不支持 HEAD，不能因此误杀）
        let buf = '';
        let finished = false;
        const close = (wrongBackend) => {
          if (finished) return;
          finished = true;
          sock.destroy();
          done(wrongBackend
            ? { ip, ok: false, ms: -1, err: 'WRONG_BACKEND' }
            : { ip, ok: true, ms: Math.round(ms), proto });
        };

        // 关键域名走严格模式：探一个该后端必须能正确响应的路径
        const probePath = PROBE_PATHS[host];
        const strict = typeof probePath === 'string';

        sock.setEncoding('latin1');
        sock.on('data', (d) => {
          buf += d;
          const idx = buf.indexOf('\r\n');
          if (idx > 0) {
            const code = parseInt(buf.slice(0, idx).split(' ')[1], 10) || 0;
            if (strict) {
              // 只认 2xx（405 = 路由存在但 HEAD 不被支持）。
              // 不能放行 3xx：错误后端对 codeload 的 zip 路径会 301 跳回 github.com，
              // 看着像"正常重定向"，实际拿不到文件。实测确认。
              close(!((code >= 200 && code < 300) || code === 405));
            } else {
              close(code === 400 || code === 421);
            }
          }
        });
        sock.setTimeout(BACKEND_CHECK_TIMEOUT, () => close(false));
        try {
          sock.write(
            `HEAD ${probePath || '/'} HTTP/1.1\r\nHost: ${host}\r\n` +
            'User-Agent: Mozilla/5.0 (compatible; AcceleratorProbe/1.0)\r\n' +
            'Accept: */*\r\nConnection: close\r\n\r\n'
          );
        } catch { close(false); }
      }
    );
    sock.on('error', (e) => { sock.destroy(); done({ ip, ok: false, ms: -1, err: e.code || e.message }); });
    sock.on('timeout', () => { sock.destroy(); done({ ip, ok: false, ms: -1, err: 'TIMEOUT' }); });
    // 硬超时：socket 的 idle timeout 在「慢速但持续有字节」的握手/回包下可能迟迟不触发，
    // 没有硬闸时单个慢节点可以把测速拖到 5 秒以上。留 800ms 余量给正常的慢握手。
    if (!settled) {
      hardTimer = setTimeout(() => {
        try { sock.destroy(); } catch { /* 忽略 */ }
        done({ ip, ok: false, ms: -1, err: 'TIMEOUT' });
      }, timeout + 800);
      if (hardTimer.unref) hardTimer.unref();
    }
  });
}

// 并发探测候选 IP，但不等死节点：一旦有可用结果，再给其余候选 400ms 收尾就返回。
// 之前用 mapLimit 等全部探测结束，一个卡死节点会把 150ms 就能选出的最优结果拖到 4 秒，
// 导致启动自检和首个页面请求错过等待窗口、退回不稳定直连。
const PROBE_GRACE = 400;
function probeCandidates(candidates, host, timeout = CFG.PROBE_TIMEOUT, grace = PROBE_GRACE) {
  return new Promise((resolve) => {
    const results = [];
    let settled = 0;
    let cursor = 0;
    let done = false;
    let graceTimer = null;
    const finish = () => {
      if (done) return;
      done = true;
      if (graceTimer) { clearTimeout(graceTimer); graceTimer = null; }
      resolve(results.slice());
    };
    const note = (r) => {
      if (done) return;
      results.push(r);
      settled++;
      if (r && r.ok && !graceTimer) graceTimer = setTimeout(finish, grace);
      if (settled === candidates.length) finish();
    };
    const worker = async () => {
      for (;;) {
        const i = cursor++;
        if (i >= candidates.length) return;
        let r;
        try { r = await probeIP(candidates[i], host, timeout); }
        catch (e) { r = { ip: candidates[i], ok: false, ms: -1, err: e.code || e.message }; }
        note(r);
        if (done) return;
      }
    };
    const n = Math.max(1, Math.min(CFG.PROBE_CONCURRENCY || 10, candidates.length));
    for (let i = 0; i < n; i++) worker();
  });
}

// 候选顺序：新解析出的 IP 与固定种子交错排列，第一波就能同时覆盖
// 「当前 DNS 答案」和「历史可用种子」。单独导出便于回归测试。
function orderCandidates(host, candidates) {
  const seeds = CFG.SEED_IPS[host] || [];
  const seedSet = new Set(seeds);
  const fresh = candidates.filter((ip) => !seedSet.has(ip));
  const ordered = [];
  for (let i = 0; i < Math.max(fresh.length, seeds.length); i++) {
    if (i < fresh.length) ordered.push(fresh[i]);
    if (i < seeds.length) ordered.push(seeds[i]);
  }
  for (const ip of candidates) if (!ordered.includes(ip)) ordered.push(ip);
  return ordered;
}

class Resolver {
  constructor() {
    this.cache = new Map();     // host -> { ip, ms, at, ok, candidates, errors }
    this.inflight = new Map();  // host -> Promise，防止并发重复解析
    this.stats = { queries: 0, hits: 0, misses: 0 };
    this.timer = null;
  }

  isStale(entry) {
    if (!entry) return true;
    // 失败结果短缓存：避免一次网络抖动导致该域名在长时间内不可用
    const ttl = entry.ok ? CFG.CACHE_TTL : (CFG.FAIL_TTL || 30000);
    return Date.now() - entry.at > ttl;
  }

  // 收集候选 IP：系统 DNS + DoH 双源 + 种子 + 证书族共享池
  async collectCandidates(host) {
    const found = new Set();

    // 收集顺序即优先级：DoH 双源（当前官方解析）→ 系统 DNS → 固定种子 → 证书族 → CDN 池。
    // 系统 DNS 与两个 DoH 并行查询，并各自加硬超时，避免串行等待拖慢首屏。
    const [sysAddr, ...lists] = await Promise.all([
      withTimeoutFallback(
        dns.promises.lookup(host, { family: 4 }).then((r) => r.address).catch(() => null),
        900, null
      ),
      ...CFG.DOH_PROVIDERS.map((p) =>
        withTimeoutFallback(dohQuery(host, p).catch(() => []), 2200, [])
      ),
    ]);
    // 关键：先放刚解析出的 IP，再放写死的种子。
    // GitHub 会轮换边缘 IP（2026-12 实测 github.com 的 DoH 已指向新段），
    // 种子只适合兜底；若让种子永远排前面，严格探测的前几个名额会被过期 IP 占满。
    lists.flat().forEach((ip) => found.add(ip));
    if (sysAddr) found.add(sysAddr);

    const seeds = CFG.SEED_IPS[host] || [];
    seeds.forEach((ip) => found.add(ip));

    // 证书族回退：同 SAN 证书域的 IP 可互相服务
    // 例外：通配证书覆盖但后端不同的子域（api / codeload 等），共享 IP 会导致 400
    const family = Object.keys(CFG.CERT_FAMILY || {})
      .sort((a, b) => b.length - a.length)
      .find((f) => host === f || host.endsWith('.' + f));
    if (family && !isFamilyExcluded(host)) {
      (CFG.CERT_FAMILY[family] || []).forEach((ip) => found.add(ip));
    }

    // CDN 同族池：Cloudflare 按 SNI 路由，补充候选以提高命中优质节点的概率
    if (isCdnPoolHost(host)) {
      ((CFG.CDN_POOLS || {}).cloudflare || []).forEach((ip) => found.add(ip));
    }

    return [...found].slice(0, CFG.MAX_CANDIDATES);
  }

  async resolveHost(host) {
    this.stats.queries++;
    const candidates = await this.collectCandidates(host);
    if (!candidates.length) {
      const entry = { ip: null, ms: -1, at: Date.now(), ok: false, candidates: [], reason: 'NO_CANDIDATE' };
      this.cache.set(host, entry);
      return entry;
    }

    // 候选顺序：新解析出的 IP 与固定种子交错排列，第一波就能同时覆盖
    // 「当前 DNS 答案」和「历史可用种子」，任意一边通畅都能选出来。
    const ordered = orderCandidates(host, candidates);
    // 通过证书 + 后端校验的候选都是真前端，直接按实测延迟从低到高排序
    const sortGood = (arr) => arr.filter((r) => r && r.ok).sort((a, b) => a.ms - b.ms);

    let results = [];
    let good = [];
    if (typeof PROBE_PATHS[host] === 'string') {
      // 严格校验的关键域名分两波、每波最多 4 个候选：
      // 第一波先覆盖「新解析 IP + 种子」；有可用结果立刻收手，避免探测风暴。
      // 第一波全灭时才试第二波（其余种子/备用），避免一次抖动就直接判 30 秒不可用。
      // 吞吐型域名例外：等足 2 秒收尾——「谁先回谁入选」会把握手慢几百毫秒
      // 但下载快几十倍的候选直接截掉（实测就是这么丢掉 12.7 MB/s 节点的）。
      const grace = isSpeedHost(host) ? 2000 : 150;
      results = await probeCandidates(ordered.slice(0, 4), host, Math.min(CFG.PROBE_TIMEOUT || 4000, 3500), grace);
      good = sortGood(results);
      if (!good.length && ordered.length > 4) {
        const rest = await probeCandidates(ordered.slice(4, 8), host, Math.min(CFG.PROBE_TIMEOUT || 4000, 3000), grace);
        results = results.concat(rest);
        good = sortGood(results);
      }
    } else {
      results = await probeCandidates(candidates, host);
      good = sortGood(results);
    }

    // 下载吞吐优选：对通过校验的候选做一次小流量实测，按速度从高到低重排
    if (isSpeedHost(host) && good.length) {
      const measured = await probeSpeeds(good, host);
      if (measured) {
        good = measured;
        console.log(`[吞吐] ${host} ` + measured.filter((x) => x.kbps > 0).map((x) => `${x.ip}=${x.kbps}KB/s`).join(' '));
      }
    }

    // 二次探测（仅资料站点）：跨境 Azure 边缘首次握手偶发超时，
    // 实测同一 IP 先 TIMEOUT、半分钟后 660ms 正常。一次抖动不该把域名判死 30 秒。
    // GitHub 系不走这条路 —— 它有直连/优选多级兜底，且首屏对延迟敏感。
    if (!good.length && isAcademicHost(host) && CFG.RETRY_ON_FAIL !== false) {
      const slow = CFG.RETRY_TIMEOUT || CFG.PROBE_TIMEOUT * 2;
      const retry = await mapLimit(candidates, 4, (ip) => probeIP(ip, host, slow));
      good = retry.filter((r) => r && r.ok).sort((a, b) => a.ms - b.ms);
      if (good.length) {
        console.log(`[优选] ${host} 二次探测成功 -> ${good[0].ip} (${good[0].ms}ms)`);
      }
    }

    const goodIps = new Set(good.map((g) => g.ip));
    // 未探测/探测失败的候选只作为隧道层最后备选，不参与首轮 TCP 竞速，避免坏 IP 抢占。
    // 优先保留 140.82.* 美国前端：国内边缘被限流时它们仍可用；反之国内可用时它们也
    // 不会挡路（只有当前 IP 完全无回包时才会用到备用列表）。
    const backupRank = (ip) => (/^140\.82\./.test(ip) ? 0 : 1);
    const fallbacks = ordered.filter((ip) => !goodIps.has(ip))
      .sort((a, b) => backupRank(a) - backupRank(b)).slice(0, 3);
    const entry = good.length
      ? { ip: good[0].ip, ms: good[0].ms, kbps: good[0].kbps || 0, at: Date.now(), ok: true, candidates: good, fallbacks, reason: 'OK' }
      : { ip: null, ms: -1, at: Date.now(), ok: false, candidates: [], fallbacks, reason: 'ALL_FAILED',
          errors: results.map((r) => `${r.ip}:${r.err}`).slice(0, 6) };

    this.cache.set(host, entry);
    if (entry.ok) console.log(`[优选] ${host} -> ${entry.ip} (${entry.ms}ms${entry.kbps ? ', ' + entry.kbps + 'KB/s' : ''}, ${good.length}/${candidates.length} 可用)`);
    else console.log(`[优选] ${host} 无可达 IP (${entry.reason})`);
    return entry;
  }

  // 对外接口：带缓存 + 单飞（同一域名并发只解析一次）
  async pick(host) {
    const cached = this.cache.get(host);
    if (cached && !this.isStale(cached)) { this.stats.hits++; return cached; }

    this.stats.misses++;
    if (this.inflight.has(host)) return this.inflight.get(host);

    const p = this.resolveHost(host).finally(() => this.inflight.delete(host));
    this.inflight.set(host, p);
    return p;
  }

  // 只读缓存：有未过期的结果就返回，没有返回 null（绝不触发测速）
  // 用途：资料站点首屏不愿为测速等待，用它做「有就用、没有就算」的判定
  peek(host) {
    const cached = this.cache.get(host);
    if (cached && !this.isStale(cached)) return cached;
    return null;
  }

  // 强制重新测速
  async refresh(host) {
    this.cache.delete(host);
    return this.pick(host);
  }

  async refreshAll(hosts) {
    // 不传 hosts 时刷新全部种子域名 + 已缓存域名；传入数组时只刷新指定的（启动时只预热核心域名）
    const list = Array.isArray(hosts) && hosts.length
      ? [...new Set(hosts)]
      : [...new Set([...Object.keys(CFG.SEED_IPS), ...this.cache.keys()])];
    return mapLimit(list, 3, (h) => this.refresh(h));
  }

  snapshot() {
    const out = {};
    for (const [host, e] of this.cache) {
      out[host] = { ip: e.ip, ms: e.ms, ok: e.ok, age: Date.now() - e.at, reason: e.reason, kbps: e.kbps || 0 };
    }
    return out;
  }

  startAutoRefresh(intervalMs = CFG.CACHE_TTL) {
    this.stopAutoRefresh();
    this.timer = setInterval(() => {
      // 定时刷新只覆盖已经缓存过的域名，避免每 10 分钟把全部种子域名重新探测一遍
      this.refreshAll([...this.cache.keys()]).catch(() => {});
    }, intervalMs);
    if (this.timer.unref) this.timer.unref();
  }

  stopAutoRefresh() {
    if (this.timer) { clearInterval(this.timer); this.timer = null; }
  }
}

module.exports = { Resolver, probeIP, dohQuery, mapLimit, orderCandidates, speedProbe, isSpeedHost };
