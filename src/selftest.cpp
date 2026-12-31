#include "selftest.h"
#include "config.h"
#include "net.h"

TestResult TestThroughProxy(const std::string& host, int port, int timeoutMs) {
    TestResult r;
    int64_t t0 = NowMs();
    int64_t deadline = t0 + timeoutMs;
    auto left = [&]() { return std::max<int64_t>(300, deadline - NowMs()); };
    auto finish = [&](bool ok, const std::string& stage) {
        r.ok = ok;
        r.stage = stage;
        r.ms = (int)(NowMs() - t0);
        return r;
    };

    SOCKET s = TcpConnectIp(cfg::PROXY_HOST, cfg::PROXY_PORT, (int)std::min<int64_t>(3000, left()));
    if (s == INVALID_SOCKET) {
        int e = WSAGetLastError();
        r.error = Fmt("connect %d", e);
        return finish(false, "CONNECT_TIMEOUT");
    }
    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);

    std::string req = "CONNECT " + host + ":" + std::to_string(port) + " HTTP/1.1\r\nHost: " + host + ":" +
                      std::to_string(port) + "\r\n\r\n";
    if (!SendAll(s, req.data(), (int)req.size(), t0 + 3000)) {
        closesocket(s);
        return finish(false, "CONNECT_TIMEOUT");
    }

    std::string head;
    int64_t connDeadline = NowMs() + std::min<int64_t>(10000, left());
    while (head.find("\r\n\r\n") == std::string::npos) {
        if (!WaitReadable(s, connDeadline)) {
            closesocket(s);
            return finish(false, "CONNECT_TIMEOUT");
        }
        char buf[2048];
        int n = recv(s, buf, sizeof(buf), 0);
        if (n <= 0) {
            int e = WSAGetLastError();
            closesocket(s);
            r.error = Fmt("recv %d", e);
            return finish(false, "ECONNRESET");
        }
        head.append(buf, n);
        if (head.size() > 16384) break;
    }
    size_t hdrEnd = head.find("\r\n\r\n");
    if (hdrEnd == std::string::npos) {
        closesocket(s);
        return finish(false, "BAD_RESPONSE");
    }
    std::string statusLine = head.substr(0, head.find("\r\n"));
    if (!StartsWith(statusLine, "HTTP/1.1 200") && !StartsWith(statusLine, "HTTP/1.0 200")) {
        closesocket(s);
        return finish(false, statusLine.empty() ? "BAD_RESPONSE" : statusLine);
    }

    TlsClient tls;
    std::string err;
    int tlsTimeout = (int)std::min<int64_t>(10000, left());
    if (!tls.Handshake(s, host, tlsTimeout, &err)) {
        r.error = err;
        return finish(false, err.empty() ? "TLS_ERROR" : err);
    }

    std::string httpReq = "HEAD / HTTP/1.1\r\nHost: " + host + "\r\n"
                          "User-Agent: Mozilla/5.0 (compatible; GitHubAccelerator/1.0)\r\n"
                          "Accept: */*\r\nConnection: close\r\n\r\n";
    if (tls.Write(httpReq.data(), (int)httpReq.size(), (int)std::min<int64_t>(5000, left()), &err) < 0) {
        r.error = err;
        return finish(false, "HTTP_TIMEOUT");
    }

    std::string resp;
    int64_t httpDeadline = NowMs() + std::min<int64_t>(8000, left());
    while (resp.find("\r\n") == std::string::npos) {
        char buf[2048];
        int remainMs = (int)(httpDeadline - NowMs());
        if (remainMs <= 0) return finish(false, "HTTP_TIMEOUT");
        int n = tls.Read(buf, sizeof(buf), remainMs, &err);
        if (n <= 0) {
            r.error = err;
            return finish(false, n < 0 && err == "TLS_TIMEOUT" ? "HTTP_TIMEOUT" : "ECONNRESET");
        }
        resp.append(buf, n);
        if (resp.size() > 16384) break;
    }
    // 解析状态码
    int code = 0;
    size_t nl = resp.find("\r\n");
    std::string first = nl == std::string::npos ? resp : resp.substr(0, nl);
    size_t sp1 = first.find(' ');
    if (sp1 != std::string::npos) code = atoi(first.c_str() + sp1 + 1);
    r.http = code;
    bool isGh = (host == "github.com" || EndsWith(host, ".github.com"));
    bool okStatus = isGh ? (code >= 200 && code < 400) : (code >= 200 && code < 500);
    if (!okStatus) return finish(false, "BAD_STATUS");
    return finish(true, "VERIFIED");
}