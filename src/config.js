'use strict';
// 全局配置
const path = require('path');

const ROOT = path.resolve(__dirname, '..');

module.exports = {
  ROOT,
  PROXY_HOST: '127.0.0.1',
  PROXY_PORT: 17890,
  WEB_PORT: 17891,

  // IP 优选缓存有效期
  CACHE_TTL: 10 * 60 * 1000,
  // 失败结果缓存时间：短缓存，让后续访问能及时重试（重要：否则一次抖动会锁死 10 分钟）
  FAIL_TTL: 30 * 1000,
  // 单个 IP 握手超时
  PROBE_TIMEOUT: 4000,
  // 资料站点二次探测：全部候选失败后再用加长超时重试一轮。
  // 起因：www.nass.usda.gov 走 Azure 美国政府云，边缘轮转且首次握手偶发超时
  // （实测同一 IP 先 TIMEOUT，半分钟后同一 IP 稳定 660ms）。一次抖动不该判死 30 秒。
  RETRY_ON_FAIL: true,
  RETRY_TIMEOUT: 8000,
  // 测速并发上限（避免把链路打满）
  PROBE_CONCURRENCY: 10,
  // 每个域名保留的候选 IP 数（DoH + CDN 同族池）
  MAX_CANDIDATES: 12,

  // 首屏等待优选的时限：GitHub 直连经常完全失败，值得等
  // （资料站点不为测速阻塞首屏，见 proxy.establish；启动解析通常 1～2 秒）
  OPTIMIZE_WAIT: 2200,
  // 单个域名建连的总时限：多级兜底叠加起来不能拖成半分钟
  CONNECT_DEADLINE: 18000,
  // 面板「测试连通」的总时限：必须大于 CONNECT_DEADLINE，
  // 否则建连兜底还没跑完，前端就先判 TIMEOUT（症状：验证失败（TIMEOUT））
  TEST_TIMEOUT: 22 * 1000,

  // DoH 源（国内可达，双源互备）
  DOH_PROVIDERS: [
    { name: '阿里', url: (h) => `https://dns.alidns.com/resolve?name=${h}&type=A` },
    { name: '腾讯', url: (h) => `https://doh.pub/dns-query?name=${h}&type=A` },
  ],

  // 需要走加速的域名（精确匹配或后缀匹配）
  PROXY_SUFFIXES: [
    'github.com',
    'githubusercontent.com',
    'githubassets.com',
    'github.io',
    'github.dev',
    'githubapp.com',
    'github.com.cnpmjs.org',
    'ghcr.io',
    'git-lfs.github.com',
  ],

  // 证书族共享 IP 池：GitHub 边缘节点按 SAN 共享证书，同族域名可复用同一批 IP
  // 注意：这里的 IP 必须经「后端正确性校验」确认过（见 resolver.probeIP），
  // 20.205.243.165 / .168 属 api 前端，在 SNI=github.com 下返回 400，已剔除。
  CERT_FAMILY: {
    'github.com': ['20.205.243.166', '140.82.112.3', '140.82.121.3', '140.82.114.4', '20.247.166.64', '4.237.22.38'],
    'githubusercontent.com': ['185.199.110.133', '185.199.111.133', '185.199.109.133'],
  },

  // 证书族共享的例外名单（重要！）
  // *.github.com 是通配证书，api / codeload / gist 等子域都会通过证书校验，
  // 但它们跑在不同的后端服务上 —— 把 github.com 的前端 IP 拿去连 api.github.com，
  // TLS 能成功，服务端却会返回 400 Bad Request（已实测确认）。
  // 结论：证书有效 ≠ 后端正确，这类子域必须只用自己 DoH 解析出的 IP。
  CERT_FAMILY_EXCLUDE: [
    'api.github.com',
    'codeload.github.com',
    'gist.github.com',
    'alive.github.com',
    'uploads.github.com',
    'api.github.io',
  ],

  // 第 2 类：资料站点（学术文献 + 农业/期货数据）。特点是「能直连但慢」。
  // 学术：实测 700～3500ms，优选后 400～600ms，收益 1.0～6.0x
  // USDA：实测 720～1750ms，优选后 640～1430ms，收益接近 1.0x
  //       这类站点没有就近边缘节点，换 IP 改善有限 —— 收录的主要价值是
  //       「直连不通时仍有可用通道」（实测 www.ams.usda.gov 直连即失败）
  // 直连已 < 400ms 的（arXiv / PubMed / Nature / Springer / JSTOR / MDPI /
  // OpenReview / Overleaf / Zotero / www.fas.usda.gov 等）不收录，避免无谓开销。
  ACADEMIC_SUFFIXES: [
    // 预印本 · 开放获取
    'biorxiv.org',
    'medrxiv.org',
    'doaj.org',
    'core.ac.uk',
    'openalex.org',
    // 出版社 · 期刊平台
    'frontiersin.org',
    'plos.org',
    'tandfonline.com',
    'dl.acm.org',
    'pnas.org',
    'cambridge.org',
    'nejm.org',
    'bmj.com',
    'ascelibrary.org',
    'proquest.com',
    // 元数据接口
    'crossref.org',
    // 农业 / 期货：USDA 报告（WASDE、作物进度、库存、出口销售）
    'usda.gov',            // 覆盖 ers / nass / quickstats / fas / ams 等全部子域
    'usda.library.cornell.edu', // 历史报告存档
    // 宏观 / 大宗商品数据（实测 840～2800ms，优选后 440～1440ms）
    'worldbank.org',       // data.worldbank.org 商品价格数据
    'fao.org',             // 粮农组织食品价格指数
    'bis.org',             // 国际清算银行
    'indexmundi.com',      // 大宗商品价格聚合
  ],

  // CDN 同族 IP 池：Cloudflare 的 anycast IP 按 SNI 路由，同一个 IP 可服务其所有
  // 客户站点。这里只作为「候选补充」，最终由 probeIP 的证书校验（servername 匹配 +
  // rejectUnauthorized）逐票过滤 —— 不服务该域名的节点会判 CERT_INVALID 被淘汰，
  // 因此不会连到错误站点，也不构成中间人风险。
  CDN_POOLS: {
    cloudflare: [
      '104.24.0.1', '104.17.0.1', '104.19.0.1', '104.16.0.1',
      '162.159.0.1', '188.114.97.1', '172.67.0.1', '104.18.0.1',
    ],
  },
  // 哪些站点补充 Cloudflare 同族候选（实测其 DoH 答案常非最优）。
  // 必须按域名列出，不能全量套用：USDA 用的是 Akamai/Azure，套用 Cloudflare 池
  // 会让每个域名多花 8 次必然失败的探测。
  CDN_POOL_FOR: [
    'biorxiv.org', 'medrxiv.org', 'doaj.org', 'core.ac.uk', 'openalex.org',
    'frontiersin.org', 'plos.org', 'tandfonline.com', 'dl.acm.org', 'pnas.org',
    'cambridge.org', 'nejm.org', 'bmj.com', 'ascelibrary.org', 'proquest.com',
    'crossref.org',
  ],

  // 后端正确性探针：对关键域名指定一个「该后端一定有正确响应」的路径。
  // 默认只探测 /，且仅在收到 400/421 时判定为错误服务；
  // 一旦某个域名出现在这里，就改为严格模式 —— 只接受 2xx/405。
  // 原因：codeload 的错误后端对 zip 路径会 301 跳回 github.com，宽松模式区分不出来。
  PROBE_PATH: {
    'github.com': '/',
    // api.github.com 的 HEAD /rate_limit 会返回 404（该端点不支持 HEAD），只能探根路径
    'api.github.com': '/',
    'codeload.github.com': '/octocat/Hello-World/zip/refs/heads/master',
  },

  // 已知受限、需要降级处理的域名（按 SNI 被定向阻断）
  LIMITED_DOMAINS: ['raw.githubusercontent.com', 'gist.github.com'],

  // ---------------- 下载吞吐优选（v1.4.3） ----------------
  // 这些域名的用途是传大文件：握手快 ≠ 下载快。
  // 实测（同一天同一网络，取 codeload 源码包）：
  //   某节点握手 173ms  → 446 KB/s
  //   另一节点握手 ~450ms → 12.7 MB/s（差 28 倍）
  // 所以对它们多做一步「小流量吞吐探测」，按实测速度排序后再选节点。
  SPEED_HOSTS: ['codeload.github.com'],
  SPEED_SAMPLE: {
    'codeload.github.com': {
      // 测速样本：公开仓库的源码包（codeload 不支持 Range，读够 maxBytes 就掐断）
      paths: [
        '/lodash/lodash/zip/refs/heads/main',
        '/axios/axios/zip/refs/heads/main',
        '/d3/d3/zip/refs/heads/main',
      ],
      maxBytes: 1200000, // 单次最多读 1.2 MB
      maxMs: 3500,       // 单次最多测 3.5 秒
      concurrency: 4,    // 同时测几个候选
    },
  },

  // 种子 IP：DoH 与系统 DNS 都拿不到时的兜底
  // 注意：必须是「该域名自己的」前端 IP。曾误用 github.com 的 IP 作 codeload 种子，
  // 证书校验能过但返回 404，已按实测结果修正。
  SEED_IPS: {
    // github.com 主站：国内边缘 IP 平时最快，但实测会整段「TCP 能连、TLS 卡死」
    // 或临时不可达（20.205/20.247/4.237 均复现）；140.82.112/121/114.x 为
    // GitHub 美国前端，国内直连 TLS 约 1.2s 但可用且证书/后端校验通过。
    // 顺序交错：第一波同时探测国内边缘 + 美国前端，谁通用谁，避免只探国内时全灭。
    'github.com': ['20.205.243.166', '140.82.112.3', '140.82.121.3', '140.82.114.4', '20.247.166.64', '4.237.22.38'],
    'api.github.com': ['20.205.243.168', '140.82.113.6'],
    'codeload.github.com': ['20.247.166.65', '20.205.243.165'],
    'objects.githubusercontent.com': ['185.199.110.133', '185.199.111.133', '185.199.109.133'],
    'gist.githubusercontent.com': ['185.199.110.133', '185.199.111.133'],
    'gist.github.com': ['20.247.166.64', '20.205.243.166'],
    'avatars.githubusercontent.com': ['185.199.110.133', '185.199.111.133'],
    'camo.githubusercontent.com': ['185.199.110.133', '185.199.111.133'],
    'github.githubassets.com': ['185.199.110.133', '185.199.111.133'],
    // NASS 主站：Azure 美国政府云（*.azurefd.us → *.usgovtrafficmanager.net）。
    // DoH 常返回国内不可达的边缘（如 20.140.56.69），系统 DNS 的答案才是通的
    // （20.140.48.70，实测 660ms，证书 *.nass.usda.gov，HEAD 200）。
    // 仅作兜底候选，仍要过证书 + 后端校验，失效会自动淘汰。
    'www.nass.usda.gov': ['20.140.48.70'],
  },
};
