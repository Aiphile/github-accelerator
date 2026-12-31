#include "resolver.h"
#include "net.h"
#include "config.h"
#include <algorithm>
#include <cmath>

namespace {

int ParseStatusCode(const std::string& line) {
    size_t sp = line.find(' ');
    if (sp == std::string::npos) return 0;
    while (sp < line.size() && line[sp] == ' ') sp++;
    int code = 0, cnt = 0;
    while (sp < line.size() && line[sp] >= '0' && line[sp] <= '9' && cnt < 3) { code = code * 10 + (line[sp] - '0'); sp++; cnt++; }
    return cnt == 3 ? code : 0;
}

struct ProbeResult {
    std::string ip;
    bool ok = false;
    int ms = -1;
    std::string err;
};

ProbeResult ProbeIp(const std::string& ip, const std::string& host, int timeoutMs) {
    ProbeResult r;
    r.ip = ip;
    int64_t t0 = NowMs();
    int se = 0;
    SOCKET s = TcpConnectIp(ip, 443, timeoutMs, &se);
    if (s == INVALID_SOCKET) {
        r.err = se == WSAETIMEDOUT ? "TIMEOUT" : "ECONNREFUSED";
        return r;
    }
    TlsClient tls;
    std::string err;
    if (!tls.Handshake(s, host, timeoutMs, &err)) {
        tls.Close();
        r.err = err.empty() ? "TLS_ERROR" : err;
        return r;
    }
    int ms = (int)(NowMs() - t0);

    std::string path;
    bool strict = cfg::StrictProbePath(host, &path);
    if (!strict || path.empty()) path = "/";
    std::string req = "HEAD " + path + " HTTP/1.1\r\nHost: " + host +
        "\r\nUser-Agent: Mozilla/5.0 (compatible; AcceleratorProbe/1.0)\r\nAccept: */*\r\nConnection: close\r\n\r\n";
    tls.Write(req.data(), (int)req.size(), cfg::BACKEND_CHECK_TIMEOUT, &err);

    int64_t deadline = NowMs() + cfg::BACKEND_CHECK_TIMEOUT;
    std::string buf;
    for (;;) {
        int64_t left = deadline - NowMs();
        if (left <= 0) { tls.Close(); r.ok = true; r.ms = ms; return r; } // 无响应不误杀
        char tmp[1024];
        int n = tls.Read(tmp, sizeof(tmp), (int)left, &err);
        if (n > 0) {
            buf.append(tmp, (size_t)n);
            size_t idx = buf.find("\r\n");
            if (idx != std::string::npos) {
                int code = ParseStatusCode(buf.substr(0, idx));
                tls.Close();
                bool ok;
                if (strict) ok = (code >= 200 && code < 300) || code == 405;
                else ok = !(code == 400 || code == 421);
                if (!ok) { r.err = "WRONG_BACKEND"; return r; }
                r.ok = true; r.ms = ms;
                return r;
            }
        } else if (n == 0) {
            tls.Close(); r.ok = true; r.ms = ms; return r;
        } else {
            if (err == "TLS_TIMEOUT" || err == "HTTP_TIMEOUT") { tls.Close(); r.ok = true; r.ms = ms; return r; }
            tls.Close(); r.err = "ECONNRESET"; return r;
        }
    }
}

struct ProbeState {
    std::mutex m;
    std::condition_variable cv;
    std::vector<ProbeResult> results;
    int settled = 0;
    bool done = false;
    bool graceArmed = false;
    int64_t graceDeadline = 0;
};

std::vector<ProbeResult> ProbeCandidates(const std::vector<std::string>& candidates, const std::string& host, int timeoutMs, int graceMs) {
    auto st = std::make_shared<ProbeState>();
    int n = (int)candidates.size();
    if (n == 0) return {};
    auto cursor = std::make_shared<std::atomic<int>>(0);
    int workers = std::min(cfg::PROBE_CONCURRENCY, n);
    for (int w = 0; w < workers; w++) {
        std::thread([st, candidates, host, n, timeoutMs, graceMs, cursor]() {
            for (;;) {
                {
                    std::lock_guard<std::mutex> lk(st->m);
                    if (st->done) return;
                }
                int i = cursor->fetch_add(1);
                if (i >= n) return;
                ProbeResult r = ProbeIp(candidates[i], host, timeoutMs);
                std::lock_guard<std::mutex> lk(st->m);
                if (st->done) return;
                st->results.push_back(r);
                st->settled++;
                if (r.ok && !st->graceArmed) {
                    st->graceArmed = true;
                    st->graceDeadline = NowMs() + graceMs;
                    st->cv.notify_all();
                }
                if (st->settled == n) {
                    st->done = true;
                    st->cv.notify_all();
                }
            }
        }).detach();
    }
    std::unique_lock<std::mutex> lk(st->m);
    for (;;) {
        if (st->done) break;
        if (st->graceArmed) {
            int64_t left = st->graceDeadline - NowMs();
            if (left <= 0) { st->done = true; break; }
            st->cv.wait_for(lk, std::chrono::milliseconds(left));
        } else {
            st->cv.wait_for(lk, std::chrono::milliseconds(20));
        }
    }
    return st->results;
}

std::vector<ProbeResult> SortGood(const std::vector<ProbeResult>& arr) {
    std::vector<ProbeResult> good;
    for (const auto& r : arr) if (r.ok) good.push_back(r);
    std::stable_sort(good.begin(), good.end(), [](const ProbeResult& a, const ProbeResult& b) { return a.ms < b.ms; });
    return good;
}

struct DohShare {
    std::mutex m;
    bool done = false;
    std::vector<std::string> ips;
};

std::vector<std::string> OrderCandidates(const std::string& host, const std::vector<std::string>& candidates) {
    const auto& seeds = cfg::SeedsFor(host);
    std::vector<std::string> fresh;
    for (const auto& ip : candidates) {
        if (std::find(seeds.begin(), seeds.end(), ip) == seeds.end()) fresh.push_back(ip);
    }
    std::vector<std::string> ordered;
    size_t n = std::max(fresh.size(), seeds.size());
    for (size_t i = 0; i < n; i++) {
        if (i < fresh.size()) ordered.push_back(fresh[i]);
        if (i < seeds.size()) ordered.push_back(seeds[i]);
    }
    for (const auto& ip : candidates) {
        if (std::find(ordered.begin(), ordered.end(), ip) == ordered.end()) ordered.push_back(ip);
    }
    return ordered;
}

} // namespace

bool ProbeCandidateIp(const std::string& ip, const std::string& host, int timeoutMs, int* msOut, std::string* errOut) {
    ProbeResult r = ProbeIp(ip, host, timeoutMs);
    if (msOut) *msOut = r.ms;
    if (errOut) *errOut = r.err;
    return r.ok;
}

bool SpeedProbeHost(const std::string& host, const std::string& ip, const char* path, int maxBytes, int maxMs, int* kbpsOut) {
    if (kbpsOut) *kbpsOut = 0;
    int64_t t0 = NowMs();
    SOCKET s = TcpConnectIp(ip, 443, 8000);
    if (s == INVALID_SOCKET) return false;
    TlsClient tls;
    std::string err;
    if (!tls.Handshake(s, host, 8000, &err)) { tls.Close(); return false; }
    std::string req = std::string("GET ") + path + " HTTP/1.1\r\nHost: " + host +
        "\r\nUser-Agent: Mozilla/5.0 (compatible; AcceleratorSpeedProbe/1.0)\r\nAccept-Encoding: identity\r\nConnection: close\r\n\r\n";
    tls.Write(req.data(), (int)req.size(), 8000, &err);

    int64_t deadline = t0 + maxMs;
    int64_t firstByteAt = 0;
    long long bodyBytes = 0;
    bool headerDone = false;
    std::string hdr;
    for (;;) {
        int64_t left = deadline - NowMs();
        if (left <= 0) break;
        char tmp[16384];
        int n = tls.Read(tmp, sizeof(tmp), (int)left, &err);
        if (n <= 0) break;
        if (!headerDone) {
            hdr.append(tmp, (size_t)n);
            size_t he = hdr.find("\r\n\r\n");
            if (he == std::string::npos) { if (hdr.size() > 65536) break; continue; }
            int code = ParseStatusCode(hdr.substr(0, hdr.find("\r\n")));
            if (code >= 300) break;
            headerDone = true;
            firstByteAt = NowMs();
            bodyBytes += (long long)hdr.size() - (long long)(he + 4);
            if (bodyBytes >= maxBytes) break;
        } else {
            if (!firstByteAt) firstByteAt = NowMs();
            bodyBytes += n;
            if (bodyBytes >= maxBytes) break;
        }
    }
    tls.Close();
    int64_t endAt = NowMs();
    int64_t flow = endAt - (firstByteAt ? firstByteAt : t0);
    if (flow < 30) flow = 30;
    int kb = bodyBytes > 0 ? (int)llround((double)bodyBytes / 1024.0 / ((double)flow / 1000.0)) : 0;
    if (kbpsOut) *kbpsOut = kb;
    return kb > 0;
}

Resolver::Resolver() { stop_.store(false); }
Resolver::~Resolver() { stop(); }

bool Resolver::isFresh(const ResolveEntry& e, int64_t now) const {
    int ttl = e.ok ? cfg::CACHE_TTL : cfg::FAIL_TTL;
    return now - e.at <= ttl;
}

ResolveEntry Resolver::resolveHost(const std::string& host) {
    // 1) 候选收集：DoH 双源 + 系统 DNS + 种子 + 证书族 + CDN 池
    int64_t t0 = NowMs();
    auto dnsShare = ResolveV4Async(host);
    auto doh0 = std::make_shared<DohShare>();
    auto doh1 = std::make_shared<DohShare>();
    for (int i = 0; i < 2; i++) {
        auto sh = i == 0 ? doh0 : doh1;
        std::thread([sh, host, i]() {
            auto ips = DohQuery(host, i);
            std::lock_guard<std::mutex> lk(sh->m);
            sh->ips = std::move(ips);
            sh->done = true;
        }).detach();
    }
    std::vector<std::string> dohIps[2];
    for (int i = 0; i < 2; i++) {
        auto sh = i == 0 ? doh0 : doh1;
        for (;;) {
            {
                std::lock_guard<std::mutex> lk(sh->m);
                if (sh->done) { dohIps[i] = sh->ips; break; }
            }
            if (NowMs() - t0 >= 2200) break;
            Sleep(8);
        }
    }
    std::string sysAddr;
    {
        std::vector<std::string> ips;
        if (WaitDns(dnsShare, std::max(0, 900 - (int)(NowMs() - t0)), &ips) && !ips.empty()) sysAddr = ips[0];
    }

    std::vector<std::string> found;
    auto add = [&](const std::string& ip) {
        if (ip.empty() || found.size() >= (size_t)cfg::MAX_CANDIDATES) return;
        if (std::find(found.begin(), found.end(), ip) == found.end()) found.push_back(ip);
    };
    for (int i = 0; i < 2; i++) for (const auto& ip : dohIps[i]) add(ip);
    add(sysAddr);
    for (const auto& ip : cfg::SeedsFor(host)) add(ip);
    for (const auto& ip : cfg::CertFamilyFor(host)) add(ip);
    if (cfg::IsCdnPoolHost(host)) for (const auto& ip : cfg::CdnPool()) add(ip);
    if (found.size() > (size_t)cfg::MAX_CANDIDATES) found.resize(cfg::MAX_CANDIDATES);

    if (found.empty()) {
        ResolveEntry e; e.ok = false; e.ms = -1; e.at = UnixMs(); e.reason = "NO_CANDIDATE";
        return e;
    }

    std::vector<std::string> ordered = OrderCandidates(host, found);
    std::vector<ProbeResult> results, good;
    std::string probePath;
    bool strict = cfg::StrictProbePath(host, &probePath);
    if (strict) {
        int grace = cfg::IsSpeedHost(host) ? 2000 : 150;
        std::vector<std::string> wave1(ordered.begin(), ordered.begin() + std::min<size_t>(4, ordered.size()));
        results = ProbeCandidates(wave1, host, std::min(cfg::PROBE_TIMEOUT, 3500), grace);
        good = SortGood(results);
        if (good.empty() && ordered.size() > 4) {
            size_t e2 = std::min<size_t>(8, ordered.size());
            std::vector<std::string> wave2(ordered.begin() + 4, ordered.begin() + e2);
            auto rest = ProbeCandidates(wave2, host, std::min(cfg::PROBE_TIMEOUT, 3000), grace);
            results.insert(results.end(), rest.begin(), rest.end());
            good = SortGood(results);
        }
    } else {
        results = ProbeCandidates(ordered, host, cfg::PROBE_TIMEOUT, cfg::PROBE_GRACE);
        good = SortGood(results);
    }

    // 吞吐优选
    std::vector<EntryIP> goodOut;
    for (const auto& g : good) goodOut.push_back(EntryIP{g.ip, g.ms, 0});
    if (cfg::IsSpeedHost(host) && !goodOut.empty()) {
        std::vector<EntryIP> measured(goodOut.size());
        std::atomic<int> next{0};
        int workers = std::min(cfg::SPEED_CONCURRENCY, (int)goodOut.size());
        std::vector<std::thread> ths;
        for (int w = 0; w < workers; w++) {
            ths.emplace_back([&]() {
                for (;;) {
                    int idx = next.fetch_add(1);
                    if (idx >= (int)goodOut.size()) return;
                    int kbps = 0;
                    for (int pi = 0; pi < 3; pi++) {
                        if (SpeedProbeHost(host, goodOut[idx].ip, cfg::SpeedProbePath(pi), cfg::SPEED_MAX_BYTES, cfg::SPEED_MAX_MS, &kbps) && kbps > 0) break;
                        kbps = 0;
                    }
                    EntryIP e = goodOut[idx]; e.kbps = kbps;
                    measured[idx] = e;
                }
            });
        }
        for (auto& t : ths) t.join();
        std::vector<EntryIP> yes, no;
        for (const auto& m : measured) (m.kbps > 0 ? yes : no).push_back(m);
        if (!yes.empty()) {
            std::stable_sort(yes.begin(), yes.end(), [](const EntryIP& a, const EntryIP& b) { return a.kbps > b.kbps; });
            yes.insert(yes.end(), no.begin(), no.end());
            goodOut = yes;
            std::string detail;
            for (const auto& x : goodOut) if (x.kbps > 0) detail += Fmt("%s=%dKB/s ", x.ip.c_str(), x.kbps);
            Log("[吞吐] %s %s", host.c_str(), detail.c_str());
        }
    }

    // 资料站点二次探测
    if (goodOut.empty() && cfg::IsAcademic(host)) {
        std::vector<EntryIP> retry(goodOut.size());
        std::atomic<int> next{0};
        std::mutex rm;
        std::vector<EntryIP> okList;
        std::vector<std::thread> ths;
        for (int w = 0; w < std::min(4, (int)found.size()); w++) {
            ths.emplace_back([&]() {
                for (;;) {
                    int idx = next.fetch_add(1);
                    if (idx >= (int)found.size()) return;
                    ProbeResult r = ProbeIp(found[idx], host, 8000);
                    if (r.ok) { std::lock_guard<std::mutex> lk(rm); okList.push_back(EntryIP{r.ip, r.ms, 0}); }
                }
            });
        }
        for (auto& t : ths) t.join();
        std::stable_sort(okList.begin(), okList.end(), [](const EntryIP& a, const EntryIP& b) { return a.ms < b.ms; });
        if (!okList.empty()) {
            goodOut = okList;
            Log("[优选] %s 二次探测成功 -> %s (%dms)", host.c_str(), goodOut[0].ip.c_str(), goodOut[0].ms);
        }
    }

    std::vector<std::string> goodIps;
    for (const auto& g : goodOut) goodIps.push_back(g.ip);
    std::vector<std::string> fallbacks;
    for (const auto& ip : ordered) if (std::find(goodIps.begin(), goodIps.end(), ip) == goodIps.end()) fallbacks.push_back(ip);
    auto rank = [](const std::string& ip) { return ip.rfind("140.82.", 0) == 0 ? 0 : 1; };
    std::stable_sort(fallbacks.begin(), fallbacks.end(), [&](const std::string& a, const std::string& b) { return rank(a) < rank(b); });
    if (fallbacks.size() > 3) fallbacks.resize(3);

    ResolveEntry entry;
    entry.at = UnixMs();
    entry.fallbacks = fallbacks;
    if (!goodOut.empty()) {
        entry.ok = true;
        entry.ip = goodOut[0].ip;
        entry.ms = goodOut[0].ms;
        entry.kbps = goodOut[0].kbps;
        entry.reason = "OK";
        entry.candidates = goodOut;
        Log("[优选] %s -> %s (%dms%s, %d/%d 可用)", host.c_str(), entry.ip.c_str(), entry.ms,
            entry.kbps ? (", " + std::to_string(entry.kbps) + "KB/s").c_str() : "", (int)goodOut.size(), (int)found.size());
    } else {
        entry.ok = false; entry.ms = -1; entry.reason = "ALL_FAILED";
        Log("[优选] %s 无可达 IP (ALL_FAILED)", host.c_str());
    }
    return entry;
}

std::shared_ptr<ResolveJob> Resolver::startJobLocked(const std::string& host, bool forceRefresh) {
    if (forceRefresh) cache_.erase(host);
    auto it = cache_.find(host);
    if (it != cache_.end() && isFresh(it->second, UnixMs())) {
        hits_++;
        auto j = std::make_shared<ResolveJob>();
        j->done = true;
        j->entry = it->second;
        return j;
    }
    misses_++;
    auto inf = inflight_.find(host);
    if (inf != inflight_.end()) return inf->second;
    auto job = std::make_shared<ResolveJob>();
    inflight_[host] = job;
    std::thread([this, host, job]() {
        ResolveEntry e = resolveHost(host);
        {
            std::lock_guard<std::mutex> lk(job->m);
            job->entry = e;
            job->done = true;
        }
        {
            std::lock_guard<std::mutex> lk(mu_);
            cache_[host] = e;
            auto it2 = inflight_.find(host);
            if (it2 != inflight_.end() && it2->second == job) inflight_.erase(it2);
        }
        job->cv.notify_all();
    }).detach();
    return job;
}

std::shared_ptr<ResolveJob> Resolver::pickAsync(const std::string& host) {
    std::lock_guard<std::mutex> lk(mu_);
    return startJobLocked(host, false);
}
std::shared_ptr<ResolveJob> Resolver::refreshAsync(const std::string& host) {
    std::lock_guard<std::mutex> lk(mu_);
    return startJobLocked(host, true);
}
bool Resolver::waitJob(const std::shared_ptr<ResolveJob>& job, int timeoutMs) {
    if (!job) return false;
    std::unique_lock<std::mutex> lk(job->m);
    if (job->done) return true;
    if (timeoutMs < 0) {
        job->cv.wait(lk, [&] { return job->done; });
        return true;
    }
    return job->cv.wait_for(lk, std::chrono::milliseconds(timeoutMs), [&] { return job->done; });
}
ResolveEntry Resolver::jobEntry(const std::shared_ptr<ResolveJob>& job) {
    if (!job) return ResolveEntry();
    std::lock_guard<std::mutex> lk(job->m);
    return job->entry;
}
bool Resolver::peek(const std::string& host, ResolveEntry* out) {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = cache_.find(host);
    if (it == cache_.end() || !isFresh(it->second, UnixMs())) return false;
    if (out) *out = it->second;
    return true;
}
void Resolver::refreshAll(const std::vector<std::string>& hosts) {
    std::vector<std::string> list;
    if (!hosts.empty()) {
        for (const auto& h : hosts) if (!h.empty() && std::find(list.begin(), list.end(), h) == list.end()) list.push_back(h);
    } else {
        for (const auto& h : cfg::AllSeedHosts()) list.push_back(h);
        std::lock_guard<std::mutex> lk(mu_);
        for (const auto& kv : cache_) if (std::find(list.begin(), list.end(), kv.first) == list.end()) list.push_back(kv.first);
    }
    if (list.empty()) return;
    std::atomic<int> next{0};
    int workers = std::min(3, (int)list.size());
    std::vector<std::thread> ths;
    for (int w = 0; w < workers; w++) {
        ths.emplace_back([&]() {
            for (;;) {
                int i = next.fetch_add(1);
                if (i >= (int)list.size()) return;
                auto job = refreshAsync(list[i]);
                waitJob(job, 90000);
            }
        });
    }
    for (auto& t : ths) t.join();
}
std::vector<NodeView> Resolver::snapshot() {
    std::vector<NodeView> out;
    std::lock_guard<std::mutex> lk(mu_);
    int64_t now = UnixMs();
    for (const auto& kv : cache_) {
        const ResolveEntry& e = kv.second;
        NodeView n;
        n.host = kv.first; n.ip = e.ip; n.ms = e.ms; n.ok = e.ok; n.kbps = e.kbps; n.reason = e.reason;
        n.age = now - e.at; if (n.age < 0) n.age = 0;
        out.push_back(n);
    }
    return out;
}
void Resolver::stats(uint64_t* queries, uint64_t* hits, uint64_t* misses) {
    if (queries) *queries = queries_.load();
    if (hits) *hits = hits_.load();
    if (misses) *misses = misses_.load();
}
void Resolver::startAutoRefresh() {
    if (timerStarted_) return;
    timerStarted_ = true;
    stop_.store(false);
    timer_ = std::thread([this]() {
        int64_t last = NowMs();
        while (!stop_.load()) {
            Sleep(500);
            if (stop_.load()) break;
            if (NowMs() - last >= cfg::CACHE_TTL) {
                last = NowMs();
                std::vector<std::string> hosts;
                {
                    std::lock_guard<std::mutex> lk(mu_);
                    for (const auto& kv : cache_) hosts.push_back(kv.first);
                }
                if (!hosts.empty()) {
                    std::thread([this, hosts]() {
                        std::atomic<int> next{0};
                        int workers = std::min(3, (int)hosts.size());
                        std::vector<std::thread> ths;
                        for (int w = 0; w < workers; w++) ths.emplace_back([&]() {
                            for (;;) { int i = next.fetch_add(1); if (i >= (int)hosts.size()) return; auto job = refreshAsync(hosts[i]); waitJob(job, 90000); }
                        });
                        for (auto& t : ths) t.join();
                    }).detach();
                }
            }
        }
    });
}
void Resolver::stop() {
    stop_.store(true);
    if (timerStarted_ && timer_.joinable()) {
        // 定时线程会在下一个 500ms 睡眠切片看到停止标记后退出；这里不阻塞退出流程
        timer_.detach();
    }
}