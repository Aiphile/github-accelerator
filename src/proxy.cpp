#include "proxy.h"
#include "config.h"
#include "net.h"
#include <algorithm>
#include <condition_variable>
#include <thread>
#include <chrono>

Resolver& GlobalResolver() {
    static Resolver r;
    return r;
}

namespace {

SOCKET DialIp(const std::string& ip, int port, int timeoutMs) {
    if (timeoutMs < 200) timeoutMs = 200;
    SOCKET s = TcpConnectIp(ip, port, timeoutMs);
    if (s != INVALID_SOCKET) {
        BOOL nodelay = TRUE;
        setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char*)&nodelay, sizeof(nodelay));
    }
    return s;
}

void ParseAuthority(const std::string& authority, std::string* host, int* port) {
    *host = authority;
    *port = 443;
    size_t idx = authority.rfind(':');
    if (idx != std::string::npos && idx > 0 && authority.find(']') == std::string::npos) {
        std::string p = authority.substr(idx + 1);
        bool digits = !p.empty() && std::all_of(p.begin(), p.end(), [](char c) { return c >= '0' && c <= '9'; });
        if (digits) {
            int v = atoi(p.c_str());
            if (v > 0 && v < 65536) { *host = authority.substr(0, idx); *port = v; }
        }
    } else if (authority.size() > 1 && authority[0] == '[') {
        size_t e = authority.find(']');
        if (e != std::string::npos) {
            *host = authority.substr(1, e - 1);
            if (e + 1 < authority.size() && authority[e + 1] == ':') {
                int v = atoi(authority.substr(e + 2).c_str());
                if (v > 0 && v < 65536) *port = v;
            }
        }
    }
}

bool ParseAbsoluteHttpUrl(const std::string& url, std::string* host, int* port, std::string* path) {
    if (!StartsWith(url, "http://")) return false;
    std::string rest = url.substr(7);
    size_t slash = rest.find_first_of("/?#");
    std::string authority = slash == std::string::npos ? rest : rest.substr(0, slash);
    std::string tail = slash == std::string::npos ? "" : rest.substr(slash);
    if (authority.find('@') != std::string::npos) authority = authority.substr(authority.rfind('@') + 1);
    if (authority.empty()) return false;
    *host = authority;
    *port = 80;
    size_t c = authority.rfind(':');
    if (c != std::string::npos) {
        std::string p = authority.substr(c + 1);
        if (!p.empty() && std::all_of(p.begin(), p.end(), [](char ch) { return ch >= '0' && ch <= '9'; })) {
            *host = authority.substr(0, c);
            *port = atoi(p.c_str());
        }
    }
    if (tail.empty()) *path = "/";
    else if (tail[0] == '/') *path = tail;
    else *path = "/" + tail;
    return true;
}

int SelectTwo(SOCKET a, bool* ra, SOCKET b, bool* rb, int timeoutMs) {
    fd_set fds;
    FD_ZERO(&fds);
    if (a != INVALID_SOCKET) FD_SET(a, &fds);
    if (b != INVALID_SOCKET) FD_SET(b, &fds);
    if (timeoutMs < 0) timeoutMs = 0;
    timeval tv{timeoutMs / 1000, (timeoutMs % 1000) * 1000};
    int r = select(0, &fds, nullptr, nullptr, &tv);
    if (r > 0) {
        if (ra) *ra = (a != INVALID_SOCKET && FD_ISSET(a, &fds));
        if (rb) *rb = (b != INVALID_SOCKET && FD_ISSET(b, &fds));
    } else {
        if (ra) *ra = false;
        if (rb) *rb = false;
    }
    return r;
}

struct DialRace {
    std::mutex m;
    std::condition_variable cv;
    bool done = false;
    bool abandoned = false;
    SOCKET sock = INVALID_SOCKET;
    std::string ip;
    int remaining = 0;
};

// 并发竞速拨号，返回最先成功的一个；其余线程在后台自行收尾并关闭多余连接
SOCKET TryCandidates(const std::vector<std::string>& ipsIn, int port, int perDialMs, int staggerMs,
                     int64_t deadline, std::string* usedIp) {
    std::vector<std::string> ips;
    for (const auto& ip : ipsIn) {
        if (!ip.empty() && std::find(ips.begin(), ips.end(), ip) == ips.end()) ips.push_back(ip);
        if (ips.size() >= 3) break;
    }
    if (ips.empty()) return INVALID_SOCKET;
    int64_t left = deadline - NowMs();
    if (left <= 100) return INVALID_SOCKET;
    int dialMs = (int)std::min<int64_t>(perDialMs, left);

    auto st = std::make_shared<DialRace>();
    st->remaining = (int)ips.size();
    for (size_t i = 0; i < ips.size(); i++) {
        SOCKET placeholder = INVALID_SOCKET;
        (void)placeholder;
        std::string ip = ips[i];
        int delay = (int)i * staggerMs;
        std::thread([st, ip, port, dialMs, delay]() {
            int waited = 0;
            while (waited < delay) {
                {
                    std::lock_guard<std::mutex> lk(st->m);
                    if (st->done || st->abandoned) return;
                }
                Sleep((DWORD)std::min(50, delay - waited));
                waited += 50;
            }
            {
                std::lock_guard<std::mutex> lk(st->m);
                if (st->done || st->abandoned) return;
            }
            SOCKET s = DialIp(ip, port, dialMs);
            std::lock_guard<std::mutex> lk(st->m);
            if (s == INVALID_SOCKET) {
                if (--st->remaining == 0) st->cv.notify_all();
                return;
            }
            if (st->done || st->abandoned) {
                closesocket(s);
                if (--st->remaining == 0) st->cv.notify_all();
                return;
            }
            st->done = true;
            st->sock = s;
            st->ip = ip;
            st->remaining--;
            st->cv.notify_all();
        }).detach();
    }
    std::unique_lock<std::mutex> lk(st->m);
    int64_t waitMs = std::max<int64_t>(0, deadline - NowMs());
    st->cv.wait_for(lk, std::chrono::milliseconds(waitMs), [&] { return st->done || st->remaining == 0; });
    if (st->done && st->sock != INVALID_SOCKET) {
        SOCKET s = st->sock;
        st->sock = INVALID_SOCKET;
        if (usedIp) *usedIp = st->ip;
        return s;
    }
    st->abandoned = true;
    return INVALID_SOCKET;
}

std::vector<std::string> UniqueIps(std::initializer_list<std::vector<std::string>> lists) {
    std::vector<std::string> out;
    for (const auto& l : lists) {
        for (const auto& ip : l) {
            if (!ip.empty() && std::find(out.begin(), out.end(), ip) == out.end()) out.push_back(ip);
        }
    }
    return out;
}

void AddIfNew(std::vector<std::string>& v, const std::string& ip) {
    if (!ip.empty() && std::find(v.begin(), v.end(), ip) == v.end()) v.push_back(ip);
}

} // namespace

void LocalProxy::track(SOCKET s) {
    std::lock_guard<std::mutex> lk(mu_);
    sockets_.insert(s);
}
void LocalProxy::untrack(SOCKET s) {
    std::lock_guard<std::mutex> lk(mu_);
    sockets_.erase(s);
}
void LocalProxy::closeAllTracked() {
    std::set<SOCKET> copy;
    {
        std::lock_guard<std::mutex> lk(mu_);
        copy = sockets_;
    }
    for (SOCKET s : copy) {
        shutdown(s, SD_BOTH);
        closesocket(s);
    }
}
void LocalProxy::addLog(const std::string& msg) {
    Log("[proxy] %s", msg.c_str());
    std::lock_guard<std::mutex> lk(mu_);
    recent_.push_back({UnixMs(), msg});
    if (recent_.size() > 60) recent_.pop_front();
}
std::vector<ProxyLogItem> LocalProxy::recent() {
    std::lock_guard<std::mutex> lk(mu_);
    return std::vector<ProxyLogItem>(recent_.begin(), recent_.end());
}
std::string LocalProxy::lastError() {
    std::lock_guard<std::mutex> lk(mu_);
    return lastError_;
}
ProxyStats LocalProxy::stats() const {
    ProxyStats s;
    s.total = total_.load(); s.active = active_.load();
    s.accelerated = accelerated_.load(); s.passthrough = passthrough_.load();
    s.failed = failed_.load();
    s.bytesUp = bytesUp_.load(); s.bytesDown = bytesDown_.load();
    s.startedAt = startedAt_.load();
    return s;
}

bool LocalProxy::start(std::string* err) {
    if (running_.load()) return true;
    stopping_ = false;
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) {
        if (err) *err = Fmt("socket() 失败 (%d)", WSAGetLastError());
        return false;
    }
    BOOL exclusive = TRUE;
    setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char*)&exclusive, sizeof(exclusive));
    sockaddr_in sa{};
    sa.sin_family = AF_INET;
    sa.sin_port = htons((u_short)cfg::PROXY_PORT);
    InetPtonA(AF_INET, cfg::PROXY_HOST, &sa.sin_addr);
    if (bind(s, (sockaddr*)&sa, sizeof(sa)) != 0) {
        int e = WSAGetLastError();
        closesocket(s);
        if (err) *err = Fmt("本地端口 %d 被占用或无法监听 (%d)", cfg::PROXY_PORT, e);
        std::lock_guard<std::mutex> lk(mu_);
        lastError_ = err ? *err : "";
        return false;
    }
    if (listen(s, SOMAXCONN) != 0) {
        int e = WSAGetLastError();
        closesocket(s);
        if (err) *err = Fmt("listen() 失败 (%d)", e);
        return false;
    }
    listen_ = s;
    running_ = true;
    startedAt_ = UnixMs();
    acceptThread_ = std::thread([this]() { acceptLoop(); });
    addLog(Fmt("监听 %s:%d", cfg::PROXY_HOST, cfg::PROXY_PORT));
    return true;
}

void LocalProxy::stop() {
    if (!running_.load() && listen_ == INVALID_SOCKET) return;
    stopping_ = true;
    running_ = false;
    SOCKET l = listen_;
    listen_ = INVALID_SOCKET;
    if (l != INVALID_SOCKET) {
        closesocket(l);
    }
    if (acceptThread_.joinable()) acceptThread_.join();
    closeAllTracked();
    addLog("本地代理已停止");
}

void LocalProxy::acceptLoop() {
    while (running_.load()) {
        SOCKET c = accept(listen_, nullptr, nullptr);
        if (c == INVALID_SOCKET) {
            if (!running_.load() || stopping_.load()) break;
            int e = WSAGetLastError();
            if (e == WSAEINTR) continue;
            Sleep(20);
            continue;
        }
        std::thread([this, c]() { handleClient(c); }).detach();
    }
}

void LocalProxy::handleClient(SOCKET c) {
    track(c);
    u_long nb = 1;
    ioctlsocket(c, FIONBIO, &nb);
    BOOL nodelay = TRUE;
    setsockopt(c, IPPROTO_TCP, TCP_NODELAY, (const char*)&nodelay, sizeof(nodelay));

    std::string buf;
    int64_t deadline = NowMs() + 20000;
    size_t hdrEnd = std::string::npos;
    while (buf.size() < 65536) {
        hdrEnd = buf.find("\r\n\r\n");
        if (hdrEnd != std::string::npos) break;
        if (!WaitReadable(c, deadline)) break;
        char tmp[8192];
        int n = recv(c, tmp, sizeof(tmp), 0);
        if (n > 0) buf.append(tmp, n);
        else if (n == 0) break;
        else {
            int e = WSAGetLastError();
            if (e == WSAEWOULDBLOCK || e == WSAEINTR) continue;
            break;
        }
    }
    hdrEnd = buf.find("\r\n\r\n");
    if (hdrEnd == std::string::npos) {
        untrack(c);
        closesocket(c);
        return;
    }
    std::string headerPart = buf.substr(0, hdrEnd);
    std::string head = buf.substr(hdrEnd + 4);
    size_t lineEnd = headerPart.find("\r\n");
    std::string firstLine = lineEnd == std::string::npos ? headerPart : headerPart.substr(0, lineEnd);
    std::string headerBlock = lineEnd == std::string::npos ? "" : headerPart.substr(lineEnd + 2);

    // 解析请求行
    size_t sp1 = firstLine.find(' ');
    size_t sp2 = sp1 == std::string::npos ? std::string::npos : firstLine.find(' ', sp1 + 1);
    std::string method = sp1 == std::string::npos ? "" : firstLine.substr(0, sp1);
    std::string target = sp1 == std::string::npos ? "" : (sp2 == std::string::npos ? firstLine.substr(sp1 + 1) : firstLine.substr(sp1 + 1, sp2 - sp1 - 1));
    for (auto& ch : method) ch = (char)toupper((unsigned char)ch);

    if (method == "CONNECT") {
        total_++;
        active_++;
        handleConnect(c, target, head);
        active_--;
    } else if (!method.empty()) {
        handleHttp(c, method, target, headerBlock, head);
    } else {
        const char* resp = "HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        SendAll(c, resp, (int)strlen(resp), NowMs() + 2000);
    }
    shutdown(c, SD_BOTH);
    untrack(c);
    closesocket(c);
}

bool LocalProxy::establish(const std::string& hostIn, int port, int64_t deadline, CandidateHit* out,
                      std::string* via, std::vector<std::string>* alts, std::string* err) {
    auto left = [&]() { return deadline - NowMs(); };
    Resolver& res = GlobalResolver();
    std::string host = StripTrailingDot(ToLower(hostIn));
    *via = "";
    alts->clear();
    bool academic = cfg::IsAcademic(host);
    bool optimized = (cfg::IsOptimizedDomain(host) || academic) && !cfg::IsLimited(host);

    if (!optimized) {
        auto share = ResolveV4Async(host);
        std::vector<std::string> ips;
        int dnsBudget = (int)std::min<int64_t>(3000, std::max<int64_t>(500, left()));
        if (!WaitDns(share, dnsBudget, &ips) || ips.empty()) { *err = "DNS_FAIL"; return false; }
        SOCKET s = INVALID_SOCKET;
        std::string ipUsed;
        for (const auto& ip : ips) {
            int t = (int)std::min<int64_t>(8000, std::max<int64_t>(500, left()));
            s = DialIp(ip, port, t);
            if (s != INVALID_SOCKET) { ipUsed = ip; break; }
            if (left() <= 0) break;
        }
        if (s == INVALID_SOCKET) { *err = "UNREACHABLE"; return false; }
        out->sock = s; out->ip = ipUsed; *via = "passthrough";
        return true;
    }

    std::string probePath;
    bool strictHost = !academic && cfg::StrictProbePath(host, &probePath);

    ResolveEntry entry;
    bool haveEntry = false;
    if (academic) {
        haveEntry = res.peek(host, &entry) && entry.ok;
        if (!haveEntry) {
            std::thread([host]() {
                Sleep(1500);
                GlobalResolver().pickAsync(host);
            }).detach();
        }
    } else {
        int waitMs = strictHost ? std::max(cfg::OPTIMIZE_WAIT, 7000) : cfg::OPTIMIZE_WAIT;
        int budget = (int)std::min<int64_t>(waitMs, std::max<int64_t>(0, left()));
        auto job = res.pickAsync(host);
        bool timedOut = !res.waitJob(job, budget);
        if (!timedOut) {
            entry = res.jobEntry(job);
            haveEntry = true;
        }
        if (!haveEntry || !entry.ok) {
            ResolveEntry pe;
            if (res.peek(host, &pe)) { entry = pe; haveEntry = true; }
        }
    }

    auto entryIps = [](const ResolveEntry& e) {
        std::vector<std::string> v;
        AddIfNew(v, e.ip);
        for (const auto& c : e.candidates) AddIfNew(v, c.ip);
        return v;
    };
    auto altsOf = [&](const ResolveEntry& e, const std::string& usedIp) {
        std::vector<std::string> v = entryIps(e);
        for (const auto& ip : e.fallbacks) AddIfNew(v, ip);
        std::vector<std::string> o;
        for (const auto& ip : v) if (ip != usedIp) o.push_back(ip);
        if (o.size() > 3) o.resize(3);
        return o;
    };
    auto directAlts = [&](const std::string& usedIp) {
        std::vector<std::string> v;
        ResolveEntry cached;
        if (res.peek(host, &cached)) {
            for (const auto& ip : entryIps(cached)) AddIfNew(v, ip);
            for (const auto& ip : cached.fallbacks) AddIfNew(v, ip);
        }
        std::vector<std::string> seeds = cfg::SeedsFor(host);
        std::stable_sort(seeds.begin(), seeds.end(), [](const std::string& a, const std::string& b) {
            bool fa = StartsWith(a, "140.82."), fb = StartsWith(b, "140.82.");
            return fa && !fb;
        });
        for (const auto& ip : seeds) AddIfNew(v, ip);
        std::vector<std::string> o;
        for (const auto& ip : v) if (ip != usedIp) o.push_back(ip);
        if (o.size() > 3) o.resize(3);
        return o;
    };

    // 一级：优选 IP（下载型域名优先连吞吐第一名）
    bool entryTried = false;
    if (entry.ok && left() > 0) {
        entryTried = true;
        if (cfg::IsSpeedHost(host) && entry.kbps > 0) {
            int t = (int)std::min<int64_t>(5000, left());
            SOCKET s = DialIp(entry.ip, port, t);
            if (s != INVALID_SOCKET) {
                out->sock = s; out->ip = entry.ip; *via = "accelerated";
                *alts = altsOf(entry, entry.ip);
                return true;
            }
        }
        std::vector<std::string> ips = entryIps(entry);
        std::string hitIp;
        SOCKET s = TryCandidates(ips, port, (int)std::min<int64_t>(5000, left()), 150, deadline, &hitIp);
        if (s != INVALID_SOCKET) {
            out->sock = s; out->ip = hitIp;
            *via = (hitIp == entry.ip) ? "accelerated" : "accelerated-alt";
            *alts = altsOf(entry, hitIp);
            return true;
        }
    }

    // 二级：系统 DNS 直连（核心 GitHub 严格域名跳过）
    if (!strictHost && left() > 0) {
        auto share = ResolveV4Async(host);
        std::vector<std::string> ips;
        int dnsBudget = (int)std::min<int64_t>(3000, std::max<int64_t>(300, left()));
        if (WaitDns(share, dnsBudget, &ips) && !ips.empty()) {
            SOCKET s = DialIp(ips[0], port, (int)std::min<int64_t>(5000, left()));
            if (s != INVALID_SOCKET) {
                out->sock = s; out->ip = ips[0]; *via = "direct";
                *alts = directAlts(ips[0]);
                return true;
            }
        }
    }

    // 三级：等待/复用优选结果
    if (left() > 0) {
        ResolveEntry late;
        bool haveLate = false;
        if (entry.ok) { late = entry; haveLate = true; }
        else {
            ResolveEntry pe;
            if (res.peek(host, &pe) && pe.ok) { late = pe; haveLate = true; }
            else {
                auto job = res.pickAsync(host);
                int budget = (int)std::min<int64_t>(cfg::FALLBACK_WAIT, std::max<int64_t>(0, left()));
                if (res.waitJob(job, budget)) {
                    late = res.jobEntry(job);
                    haveLate = true;
                }
            }
        }
        if (haveLate && late.ok) {
            std::vector<std::string> ips = entryIps(late);
            std::string hitIp;
            SOCKET s = TryCandidates(ips, port, (int)std::min<int64_t>(5000, std::max<int64_t>(1000, left())), 150, deadline, &hitIp);
            if (s != INVALID_SOCKET) {
                out->sock = s; out->ip = hitIp; *via = "accelerated-late";
                *alts = altsOf(late, hitIp);
                return true;
            }
        }
    }

    // 四级：强制重新测速 / 等待进行中的解析
    if (left() > 0) {
        auto job = entry.ok ? res.refreshAsync(host) : res.pickAsync(host);
        int budget = (int)std::min<int64_t>(cfg::FALLBACK_WAIT, std::max<int64_t>(0, left()));
        if (res.waitJob(job, budget)) {
            ResolveEntry fresh = res.jobEntry(job);
            if (fresh.ok) {
                std::vector<std::string> ips = entryIps(fresh);
                std::string hitIp;
                SOCKET s = TryCandidates(ips, port, (int)std::min<int64_t>(5000, std::max<int64_t>(1000, left())), 150, deadline, &hitIp);
                if (s != INVALID_SOCKET) {
                    out->sock = s; out->ip = hitIp; *via = "accelerated-fresh";
                    *alts = altsOf(fresh, hitIp);
                    return true;
                }
            }
        }
    }

    // 五级：兜底候选 TCP 竞速（TLS 卡死交给首包看门狗）
    if (left() > 0) {
        ResolveEntry cur;
        if (!res.peek(host, &cur)) cur = entry;
        std::vector<std::string> fb;
        for (const auto& ip : cur.fallbacks) AddIfNew(fb, ip);
        for (const auto& ip : entry.fallbacks) AddIfNew(fb, ip);
        if (fb.size() > 3) fb.resize(3);
        if (!fb.empty()) {
            std::string hitIp;
            SOCKET s = TryCandidates(fb, port, (int)std::min<int64_t>(3500, std::max<int64_t>(1000, left())), 150, deadline, &hitIp);
            if (s != INVALID_SOCKET) {
                out->sock = s; out->ip = hitIp; *via = "accelerated-fallback";
                for (const auto& ip : fb) if (ip != hitIp && alts->size() < 3) alts->push_back(ip);
                return true;
            }
        }
    }
    (void)entryTried;
    *err = "UNREACHABLE";
    return false;
}

void LocalProxy::handleConnect(SOCKET c, const std::string& authority, const std::string& head) {
    std::string host;
    int port = 443;
    ParseAuthority(authority, &host, &port);
    int64_t deadline = NowMs() + cfg::CONNECT_DEADLINE;
    CandidateHit hit;
    std::string via, err;
    std::vector<std::string> alts;
    if (!establish(host, port, deadline, &hit, &via, &alts, &err)) {
        failed_++;
        const char* resp = "HTTP/1.1 502 Bad Gateway\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        SendAll(c, resp, (int)strlen(resp), NowMs() + 2000);
        return;
    }
    if (StartsWith(via, "accelerated")) accelerated_++;
    else if (via == "passthrough") passthrough_++;

    const char* okResp = "HTTP/1.1 200 Connection Established\r\nProxy-Agent: GitHubAccelerator/1.0\r\n\r\n";
    if (!SendAll(c, okResp, (int)strlen(okResp), NowMs() + 5000)) {
        closesocket(hit.sock);
        return;
    }
    uint64_t t = total_.load();
    if (t % 25 == 1 || GetEnvironmentVariableW(L"GA_DEBUG", nullptr, 0) > 0) {
        addLog(host + " → " + hit.ip + " (" + via + ")");
    }
    bridge(c, hit.sock, host, port, hit.ip, alts, head);
    closesocket(hit.sock);
}

void LocalProxy::bridge(SOCKET client, SOCKET up, const std::string& host, int port, const std::string& ip,
                   std::vector<std::string> alts, const std::string& head) {
    if (GetEnvironmentVariableW(L"GA_DEBUG", nullptr, 0) > 0) {
        Log("[bridge] %s alts=%d head=%d", host.c_str(), (int)alts.size(), (int)head.size());
    }
    std::vector<char> buffer(head.begin(), head.end());
    if (!buffer.empty()) {
        bytesUp_ += buffer.size();
        if (!SendAll(up, buffer.data(), (int)buffer.size(), NowMs() + 3000)) {
            // 初始写失败也走切换逻辑
        }
    }
    // 没有备用候选时不启用首包看门狗，直接双向直通
    if (alts.empty()) {
        relay(client, up, 180000, true);
        return;
    }

    SOCKET cur = up;
    std::string curIp = ip;
    std::deque<std::string> queue(alts.begin(), alts.end());
    int64_t watchdog = NowMs() + 2500;
    bool needSwitch = false;
    char buf[32768];

    while (true) {
        if (needSwitch) {
            if (cur != INVALID_SOCKET) { closesocket(cur); cur = INVALID_SOCKET; }
            SOCKET ns = INVALID_SOCKET;
            while (!queue.empty()) {
                std::string next = queue.front();
                queue.pop_front();
                SOCKET s = DialIp(next, port, 2500);
                if (s == INVALID_SOCKET) continue;
                ns = s;
                curIp = next;
                addLog(host + " " + ip + " 无回包，切换候选 " + next);
                break;
            }
            if (ns == INVALID_SOCKET) return;
            cur = ns;
            if (!buffer.empty() && !SendAll(cur, buffer.data(), (int)buffer.size(), NowMs() + 3000)) {
                // 写入新候选失败：继续切换
                needSwitch = true;
                continue;
            }
            watchdog = NowMs() + 2500;
            needSwitch = false;
        }
        int64_t remain = watchdog - NowMs();
        if (remain <= 0) {
            needSwitch = true;
            continue;
        }
        bool cr = false, ur = false;
        SelectTwo(client, &cr, cur, &ur, (int)std::min<int64_t>(remain, 200));
        if (cr) {
            int n = recv(client, buf, sizeof(buf), 0);
            if (n <= 0) {
                if (cur != INVALID_SOCKET) closesocket(cur);
                return;
            }
            bytesUp_ += n;
            buffer.insert(buffer.end(), buf, buf + n);
            if (!SendAll(cur, buf, n, NowMs() + 3000) || buffer.size() > 256 * 1024) {
                needSwitch = true;
                continue;
            }
        }
        if (ur) {
            int n = recv(cur, buf, sizeof(buf), 0);
            if (n <= 0) {
                needSwitch = true;
                continue;
            }
            if (!SendAll(client, buf, n, NowMs() + 5000)) {
                closesocket(cur);
                return;
            }
            bytesDown_ += n;
            relay(client, cur, 180000, true);
            return;
        }
    }
}

void LocalProxy::relay(SOCKET a, SOCKET b, int idleMs, bool countBytes) {
    int64_t last = NowMs();
    char buf[32768];
    bool firstA = true, firstB = true;
    bool dbg = GetEnvironmentVariableW(L"GA_DEBUG", nullptr, 0) > 0;
    while (true) {
        int64_t left = last + idleMs - NowMs();
        if (left <= 0) break;
        bool ar = false, br = false;
        SelectTwo(a, &ar, b, &br, (int)std::min<int64_t>(left, 500));
        if (ar) {
            int n = recv(a, buf, sizeof(buf), 0);
            if (dbg && firstA) { firstA = false; Log("[relay] a->b first n=%d", n); }
            if (n <= 0) break;
            if (!SendAll(b, buf, n, NowMs() + 15000)) break;
            if (countBytes) bytesUp_ += n;
            last = NowMs();
        }
        if (br) {
            int n = recv(b, buf, sizeof(buf), 0);
            if (dbg && firstB) { firstB = false; Log("[relay] b->a first n=%d", n); }
            if (n <= 0) break;
            if (!SendAll(a, buf, n, NowMs() + 15000)) break;
            if (countBytes) bytesDown_ += n;
            last = NowMs();
        }
    }
    if (dbg) Log("[relay] end firstA=%d firstB=%d", (int)firstA, (int)firstB);
    shutdown(a, SD_BOTH);
    shutdown(b, SD_BOTH);
}

void LocalProxy::handleHttp(SOCKET c, const std::string& method, const std::string& target,
                       const std::string& headerBlock, const std::string& head) {
    std::string host, path;
    int port = 80;
    auto failResp = [&](const char* status) {
        std::string resp = std::string("HTTP/1.1 ") + status + "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        SendAll(c, resp.c_str(), (int)resp.size(), NowMs() + 2000);
    };
    if (!ParseAbsoluteHttpUrl(target, &host, &port, &path)) {
        failResp("400 Bad Request");
        return;
    }
    bool dbg = GetEnvironmentVariableW(L"GA_DEBUG", nullptr, 0) > 0;
    if (dbg) addLog("http " + method + " " + target + " host=" + host + " path=" + path);
    auto share = ResolveV4Async(host);
    std::vector<std::string> ips;
    if (!WaitDns(share, 3000, &ips) || ips.empty()) {
        failResp("502 Bad Gateway");
        return;
    }
    if (dbg) addLog("http dns " + host + " -> " + std::to_string(ips.size()) + " " + ips[0]);
    SOCKET up = INVALID_SOCKET;
    for (const auto& ip : ips) {
        up = DialIp(ip, port, 5000);
        if (up != INVALID_SOCKET) break;
    }
    if (up == INVALID_SOCKET) {
        failResp("502 Bad Gateway");
        return;
    }
    std::string req = method + " " + path + " HTTP/1.1\r\n" + headerBlock + "\r\n\r\n" + head;
    if (!SendAll(up, req.data(), (int)req.size(), NowMs() + 10000)) {
        closesocket(up);
        failResp("502 Bad Gateway");
        return;
    }
    if (dbg) {
        std::string vis;
        for (size_t i = 0; i < req.size(); i++) {
            if (req[i] == '\r') vis += "\\r";
            else if (req[i] == '\n') vis += "\\n";
            else vis += req[i];
        }
        addLog("http sent req=" + std::to_string((int)req.size()) + " [" + vis + "]");
    }
    bytesUp_ += req.size();
    relay(c, up, 20000, true);
    if (dbg) addLog("http relay done");
    closesocket(up);
}