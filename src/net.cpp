#include "net.h"
#include <schannel.h>
#include <wincrypt.h>
#include <winhttp.h>
#include <algorithm>
#include <thread>

static bool g_netInited = false;
bool NetInit() {
    if (g_netInited) return true;
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return false;
    g_netInited = true;
    return true;
}
void NetShutdown() { if (g_netInited) { WSACleanup(); g_netInited = false; } }
void CloseSocket(SOCKET s) { if (s != INVALID_SOCKET) closesocket(s); }

bool WaitReadable(SOCKET s, int64_t deadlineMs) {
    for (;;) {
        int64_t left = deadlineMs - NowMs();
        if (left <= 0) return false;
        fd_set rfds; FD_ZERO(&rfds); FD_SET(s, &rfds);
        timeval tv{(long)(left / 1000), (long)((left % 1000) * 1000)};
        int r = select(0, &rfds, nullptr, nullptr, &tv);
        if (r > 0) return true;
        if (r == 0) return false;
        if (WSAGetLastError() == WSAEINTR) continue;
        return false;
    }
}
bool WaitWritable(SOCKET s, int64_t deadlineMs) {
    for (;;) {
        int64_t left = deadlineMs - NowMs();
        if (left <= 0) return false;
        fd_set wfds, efds; FD_ZERO(&wfds); FD_ZERO(&efds);
        FD_SET(s, &wfds); FD_SET(s, &efds);
        timeval tv{(long)(left / 1000), (long)((left % 1000) * 1000)};
        int r = select(0, nullptr, &wfds, &efds, &tv);
        if (r > 0) return true;
        if (r == 0) return false;
        if (WSAGetLastError() == WSAEINTR) continue;
        return false;
    }
}
bool SendAll(SOCKET s, const char* data, int len, int64_t deadlineMs) {
    int sent = 0;
    while (sent < len) {
        if (!WaitWritable(s, deadlineMs)) return false;
        int n = send(s, data + sent, len - sent, 0);
        if (n > 0) { sent += n; continue; }
        int e = WSAGetLastError();
        if (e == WSAEWOULDBLOCK || e == WSAEINTR) continue;
        return false;
    }
    return true;
}

SOCKET TcpConnectIp(const std::string& ip, int port, int timeoutMs, int* sysErr) {
    if (sysErr) *sysErr = 0;
    sockaddr_in sa{};
    sa.sin_family = AF_INET;
    sa.sin_port = htons((u_short)port);
    if (InetPtonA(AF_INET, ip.c_str(), &sa.sin_addr) != 1) {
        if (sysErr) *sysErr = WSAEINVAL;
        return INVALID_SOCKET;
    }
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) { if (sysErr) *sysErr = WSAGetLastError(); return INVALID_SOCKET; }
    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);
    int r = connect(s, (sockaddr*)&sa, sizeof(sa));
    if (r != 0) {
        int e = WSAGetLastError();
        if (e != WSAEWOULDBLOCK) { if (sysErr) *sysErr = e; closesocket(s); return INVALID_SOCKET; }
        int64_t deadline = NowMs() + timeoutMs;
        if (!WaitWritable(s, deadline)) {
            if (sysErr) *sysErr = WSAETIMEDOUT;
            closesocket(s);
            return INVALID_SOCKET;
        }
        int soErr = 0; int len = sizeof(soErr);
        getsockopt(s, SOL_SOCKET, SO_ERROR, (char*)&soErr, &len);
        if (soErr != 0) { if (sysErr) *sysErr = soErr; closesocket(s); return INVALID_SOCKET; }
    }
    BOOL nodelay = TRUE;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char*)&nodelay, sizeof(nodelay));
    return s;
}

bool TcpAlive(const std::string& host, int port, int timeoutMs) {
    SOCKET s = TcpConnectIp(host, port, timeoutMs);
    if (s == INVALID_SOCKET) return false;
    closesocket(s);
    return true;
}

std::shared_ptr<DnsShare> ResolveV4Async(const std::string& host) {
    auto share = std::make_shared<DnsShare>();
    std::thread([share, host]() {
        std::vector<std::string> out;
        addrinfo hints{}; hints.ai_family = AF_INET; hints.ai_socktype = SOCK_STREAM;
        addrinfo* res = nullptr;
        if (getaddrinfo(host.c_str(), nullptr, &hints, &res) == 0 && res) {
            for (addrinfo* p = res; p; p = p->ai_next) {
                if (p->ai_family != AF_INET) continue;
                char buf[64] = {0};
                sockaddr_in* sa = (sockaddr_in*)p->ai_addr;
                if (InetNtopA(AF_INET, &sa->sin_addr, buf, sizeof(buf))) {
                    std::string ip(buf);
                    if (std::find(out.begin(), out.end(), ip) == out.end()) out.push_back(ip);
                }
            }
            freeaddrinfo(res);
        }
        std::lock_guard<std::mutex> lk(share->m);
        share->ips = std::move(out);
        share->done = true;
    }).detach();
    return share;
}
bool WaitDns(const std::shared_ptr<DnsShare>& share, int timeoutMs, std::vector<std::string>* ips) {
    int64_t deadline = NowMs() + timeoutMs;
    for (;;) {
        {
            std::lock_guard<std::mutex> lk(share->m);
            if (share->done) { if (ips) *ips = share->ips; return true; }
        }
        if (NowMs() >= deadline) return false;
        Sleep(8);
    }
}
bool ResolveV4One(const std::string& host, std::string* ip, int timeoutMs) {
    auto share = ResolveV4Async(host);
    std::vector<std::string> ips;
    if (WaitDns(share, timeoutMs, &ips) && !ips.empty()) { if (ip) *ip = ips[0]; return true; }
    return false;
}

std::vector<std::string> DohQuery(const std::string& host, int provider) {
    std::vector<std::string> out;
    const wchar_t* whost = provider == 0 ? L"dns.alidns.com" : L"doh.pub";
    std::wstring pathW;
    if (provider == 0) pathW = L"/resolve?name=" + W(UrlEncode(host)) + L"&type=A";
    else pathW = L"/dns-query?name=" + W(UrlEncode(host)) + L"&type=A";

    HINTERNET ses = WinHttpOpen(L"Mozilla/5.0 (compatible; GitHubAccelerator/2.0)", WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (ses) {
        WinHttpSetTimeouts(ses, 1500, 1500, 1200, 2200);
        HINTERNET con = WinHttpConnect(ses, whost, INTERNET_DEFAULT_HTTPS_PORT, 0);
        if (con) {
            HINTERNET req = WinHttpOpenRequest(con, L"GET", pathW.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
            if (req) {
                WinHttpAddRequestHeaders(req, L"Accept: application/dns-json\r\n", (ULONG)-1L, WINHTTP_ADDREQ_FLAG_ADD);
                if (WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && WinHttpReceiveResponse(req, nullptr)) {
                    DWORD status = 0, sz = sizeof(status);
                    WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX);
                    if (status == 200) {
                        std::string body;
                        char buf[4096];
                        for (;;) {
                            DWORD rd = 0;
                            if (!WinHttpReadData(req, buf, sizeof(buf), &rd) || rd == 0) break;
                            body.append(buf, rd);
                            if (body.size() > 65536) break;
                        }
                        Json j;
                        if (Json::Parse(body, &j)) {
                            const Json* ans = j.get("Answer");
                            if (ans && ans->type == Json::Arr) {
                                for (const Json& a : ans->arr) {
                                    const Json* t = a.get("type");
                                    if (!t || t->type != Json::Num || (int)t->n != 1) continue;
                                    std::string ip = a.str("data");
                                    if (ip.empty() || ip.size() > 15) continue;
                                    bool valid = true; int dots = 0;
                                    for (char c : ip) { if (c == '.') dots++; else if (c < '0' || c > '9') valid = false; }
                                    if (valid && dots == 3 && std::find(out.begin(), out.end(), ip) == out.end()) out.push_back(ip);
                                }
                            }
                        }
                    }
                }
                WinHttpCloseHandle(req);
            }
            WinHttpCloseHandle(con);
        }
        WinHttpCloseHandle(ses);
    }
    return out;
}

// ---------------- Schannel ----------------
static bool HostMatchPattern(const std::string& host, const std::string& patRaw) {
    std::string pat = ToLower(patRaw);
    std::string h = ToLower(StripTrailingDot(host));
    while (!pat.empty() && pat.back() == '.') pat.pop_back();
    if (pat == h) return true;
    if (pat.size() > 2 && pat[0] == '*' && pat[1] == '.') {
        std::string suffix = pat.substr(1);
        if (h.size() > suffix.size() && h.compare(h.size() - suffix.size(), suffix.size(), suffix) == 0) {
            std::string label = h.substr(0, h.size() - suffix.size());
            if (!label.empty() && label.find('.') == std::string::npos) return true;
        }
    }
    return false;
}

static bool CertHostMatches(PCCERT_CONTEXT cert, const std::string& host) {
    bool hasDns = false, found = false;
    PCERT_EXTENSION ext = CertFindExtension(szOID_SUBJECT_ALT_NAME2, cert->pCertInfo->cExtension, cert->pCertInfo->rgExtension);
    if (!ext) ext = CertFindExtension(szOID_SUBJECT_ALT_NAME, cert->pCertInfo->cExtension, cert->pCertInfo->rgExtension);
    if (ext) {
        CERT_ALT_NAME_INFO* alt = nullptr;
        DWORD sz = 0;
        if (CryptDecodeObjectEx(X509_ASN_ENCODING, szOID_SUBJECT_ALT_NAME2, ext->Value.pbData, ext->Value.cbData,
                                CRYPT_DECODE_ALLOC_FLAG, nullptr, &alt, &sz) && alt) {
            for (DWORD i = 0; i < alt->cAltEntry; i++) {
                if (alt->rgAltEntry[i].dwAltNameChoice == CERT_ALT_NAME_DNS_NAME && alt->rgAltEntry[i].pwszDNSName) {
                    hasDns = true;
                    if (HostMatchPattern(host, U(alt->rgAltEntry[i].pwszDNSName))) found = true;
                }
            }
            LocalFree(alt);
        }
    }
    if (hasDns) return found;
    wchar_t buf[256];
    DWORD n = CertGetNameStringW(cert, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, buf, 256);
    if (n > 1) return HostMatchPattern(host, U(std::wstring(buf, n - 1)));
    return false;
}

bool TlsClient::ValidateCert(const std::string& host) {
    PCCERT_CONTEXT cert = nullptr;
    SecPkgContext_RemoteCredentialInfo* unused = nullptr; (void)unused;
    if (QueryContextAttributesW(&ctx_, SECPKG_ATTR_REMOTE_CERT_CONTEXT, (void*)&cert) != SEC_E_OK || !cert) return false;

    bool chainOk = false;
    CERT_CHAIN_PARA cp{};
    cp.cbSize = sizeof(cp);
    LPSTR usage = (LPSTR)szOID_PKIX_KP_SERVER_AUTH;
    cp.RequestedUsage.dwType = USAGE_MATCH_TYPE_AND;
    cp.RequestedUsage.Usage.cUsageIdentifier = 1;
    cp.RequestedUsage.Usage.rgpszUsageIdentifier = &usage;
    PCCERT_CHAIN_CONTEXT chain = nullptr;
    if (CertGetCertificateChain(nullptr, cert, nullptr, cert->hCertStore, &cp, 0, nullptr, &chain) && chain) {
        std::wstring whost = W(host);
        HTTPSPolicyCallbackData https{};
        https.cbStruct = sizeof(https);
        https.dwAuthType = AUTHTYPE_SERVER;
        https.fdwChecks = 0;
        https.pwszServerName = &whost[0];
        CERT_CHAIN_POLICY_PARA pp{};
        pp.cbSize = sizeof(pp);
        pp.dwFlags = 0;
        pp.pvExtraPolicyPara = &https;
        CERT_CHAIN_POLICY_STATUS ps{};
        ps.cbSize = sizeof(ps);
        if (CertVerifyCertificateChainPolicy(CERT_CHAIN_POLICY_SSL, chain, &pp, &ps) && ps.dwError == 0) chainOk = true;
        CertFreeCertificateChain(chain);
    }
    bool nameOk = CertHostMatches(cert, host);
    CertFreeCertificateContext(cert);
    return chainOk && nameOk;
}

void TlsClient::Close() {
    if (ctxValid_) { DeleteSecurityContext(&ctx_); ctxValid_ = false; }
    if (credValid_) { FreeCredentialsHandle(&cred_); credValid_ = false; }
    if (sock_ != INVALID_SOCKET) { closesocket(sock_); sock_ = INVALID_SOCKET; }
    raw_.clear(); plain_.clear(); sizes_ = {};
}

bool TlsClient::SendRaw(const char* data, int len, int64_t deadlineMs) {
    return SendAll(sock_, data, len, deadlineMs);
}

bool TlsClient::Handshake(SOCKET s, const std::string& host, int timeoutMs, std::string* outErr) {
    auto fail = [&](const char* e) { lastErr_ = e; if (outErr) *outErr = e; return false; };
    sock_ = s;
    u_long nb = 1;
    ioctlsocket(sock_, FIONBIO, &nb);
    int64_t deadline = NowMs() + timeoutMs;

    SCHANNEL_CRED sc{};
    sc.dwVersion = SCHANNEL_CRED_VERSION;
    sc.grbitEnabledProtocols = 0;
    sc.dwFlags = SCH_CRED_MANUAL_CRED_VALIDATION | SCH_CRED_NO_DEFAULT_CREDS | SCH_USE_STRONG_CRYPTO |
                 SCH_CRED_IGNORE_NO_REVOCATION_CHECK | SCH_CRED_IGNORE_REVOCATION_OFFLINE;
    TimeStamp expiry{};
    SECURITY_STATUS ss = AcquireCredentialsHandleW(nullptr, UNISP_NAME_W, SECPKG_CRED_OUTBOUND, nullptr, &sc, nullptr, nullptr, &cred_, &expiry);
    if (ss != SEC_E_OK) { Log("[tls] AcquireCredentialsHandle failed 0x%08lx", (unsigned long)ss); return fail("TLS_ERROR"); }
    credValid_ = true;

    std::wstring target = W(host);
    DWORD reqFlags = ISC_REQ_SEQUENCE_DETECT | ISC_REQ_REPLAY_DETECT | ISC_REQ_CONFIDENTIALITY |
                     ISC_REQ_ALLOCATE_MEMORY | ISC_REQ_STREAM | ISC_REQ_EXTENDED_ERROR;
    std::vector<char> inbuf;
    bool first = true;
    bool needRead = false;

    for (;;) {
        if (NowMs() > deadline) return fail("TLS_TIMEOUT");

        SecBuffer outBuf{};
        outBuf.BufferType = SECBUFFER_TOKEN;
        SecBufferDesc outDesc{SECBUFFER_VERSION, 1, &outBuf};
        DWORD outFlags = 0;
        SECURITY_STATUS st;

        if (first) {
            st = InitializeSecurityContextW(&cred_, nullptr, &target[0], reqFlags, 0, SECURITY_NATIVE_DREP, nullptr, 0, &ctx_, &outDesc, &outFlags, &expiry);
            ctxValid_ = true;
            first = false;
            needRead = true;
        } else {
            if (needRead || inbuf.empty()) {
                while (true) {
                    if (!WaitReadable(sock_, deadline)) return fail("TLS_TIMEOUT");
                    char tmp[16384];
                    int n = recv(sock_, tmp, sizeof(tmp), 0);
                    if (n > 0) {
                        inbuf.insert(inbuf.end(), tmp, tmp + n);
                        needRead = false;
                        break;
                    }
                    if (n == 0) return fail("TLS_ERROR");
                    int e = WSAGetLastError();
                    if (e == WSAEWOULDBLOCK || e == WSAEINTR) continue;
                    return fail("TLS_ERROR");
                }
            }
            SecBuffer inSec[2];
            inSec[0].BufferType = SECBUFFER_TOKEN; inSec[0].cbBuffer = (ULONG)inbuf.size(); inSec[0].pvBuffer = inbuf.data();
            inSec[1].BufferType = SECBUFFER_EMPTY; inSec[1].cbBuffer = 0; inSec[1].pvBuffer = nullptr;
            SecBufferDesc inDesc{SECBUFFER_VERSION, 2, inSec};
            st = InitializeSecurityContextW(&cred_, &ctx_, &target[0], reqFlags, 0, SECURITY_NATIVE_DREP, &inDesc, 0, nullptr, &outDesc, &outFlags, &expiry);
            if (st == SEC_E_INCOMPLETE_MESSAGE) {
                // 输入还不够一条完整记录：保留已收字节，下一轮继续从 socket 追加
                needRead = true;
            } else if (inSec[1].cbBuffer > 0 && inSec[1].cbBuffer <= inbuf.size()) {
                size_t keep = inSec[1].cbBuffer;
                std::vector<char> tail(inbuf.end() - keep, inbuf.end());
                inbuf.swap(tail);
                needRead = inbuf.empty();
            } else {
                inbuf.clear();
                needRead = true;
            }
        }
        if (outBuf.cbBuffer > 0 && outBuf.pvBuffer) {
            bool ok = SendRaw((const char*)outBuf.pvBuffer, (int)outBuf.cbBuffer, deadline);
            FreeContextBuffer(outBuf.pvBuffer);
            if (!ok) return fail(NowMs() > deadline ? "TLS_TIMEOUT" : "TLS_ERROR");
        } else if (outBuf.pvBuffer) {
            FreeContextBuffer(outBuf.pvBuffer);
        }

        if (st == SEC_E_OK) break;
        if (st == SEC_I_CONTINUE_NEEDED || st == SEC_E_INCOMPLETE_MESSAGE) continue;
        Log("[tls] handshake failed 0x%08lx host=%s", (unsigned long)st, host.c_str());
        return fail("TLS_ERROR");
    }

    if (!ValidateCert(host)) return fail("CERT_INVALID");
    if (QueryContextAttributesW(&ctx_, SECPKG_ATTR_STREAM_SIZES, &sizes_) != SEC_E_OK) return fail("TLS_ERROR");
    raw_.clear(); plain_.clear();
    return true;
}

int TlsClient::Write(const char* data, int len, int timeoutMs, std::string* outErr) {
    if (!ctxValid_) { if (outErr) *outErr = "TLS_ERROR"; return -1; }
    int64_t deadline = NowMs() + timeoutMs;
    int total = 0;
    int maxMsg = sizes_.cbMaximumMessage > 0 ? (int)sizes_.cbMaximumMessage : 16384;
    if (maxMsg > 16384) maxMsg = 16384;
    while (total < len) {
        int chunk = len - total;
        if (chunk > maxMsg) chunk = maxMsg;
        std::vector<char> buf(sizes_.cbHeader + chunk + sizes_.cbTrailer);
        SecBuffer bufs[4];
        bufs[0].BufferType = SECBUFFER_STREAM_HEADER; bufs[0].cbBuffer = sizes_.cbHeader; bufs[0].pvBuffer = buf.data();
        bufs[1].BufferType = SECBUFFER_DATA; bufs[1].cbBuffer = (ULONG)chunk; bufs[1].pvBuffer = buf.data() + sizes_.cbHeader;
        bufs[2].BufferType = SECBUFFER_STREAM_TRAILER; bufs[2].cbBuffer = sizes_.cbTrailer; bufs[2].pvBuffer = buf.data() + sizes_.cbHeader + chunk;
        bufs[3].BufferType = SECBUFFER_EMPTY; bufs[3].cbBuffer = 0; bufs[3].pvBuffer = nullptr;
        memcpy(buf.data() + sizes_.cbHeader, data + total, chunk);
        SecBufferDesc desc{SECBUFFER_VERSION, 4, bufs};
        SECURITY_STATUS ss = EncryptMessage(&ctx_, 0, &desc, 0);
        if (ss != SEC_E_OK) { lastErr_ = "TLS_ERROR"; if (outErr) *outErr = lastErr_; return -1; }
        for (int i = 0; i < 3; i++) {
            if (bufs[i].cbBuffer > 0 && bufs[i].pvBuffer) {
                if (!SendAll(sock_, (const char*)bufs[i].pvBuffer, (int)bufs[i].cbBuffer, deadline)) {
                    lastErr_ = NowMs() > deadline ? "TLS_TIMEOUT" : "TLS_ERROR";
                    if (outErr) *outErr = lastErr_;
                    return total > 0 ? total : -1;
                }
            }
        }
        total += chunk;
    }
    return total;
}

int TlsClient::Read(char* out, int len, int timeoutMs, std::string* outErr) {
    if (outErr) outErr->clear();
    if (!ctxValid_) { if (outErr) *outErr = "TLS_ERROR"; return -1; }
    int64_t deadline = NowMs() + timeoutMs;
    for (;;) {
        // 1) 解密现有原始记录
        while (!raw_.empty() && plain_.empty()) {
            SecBuffer bufs[4];
            bufs[0].BufferType = SECBUFFER_DATA; bufs[0].cbBuffer = (ULONG)raw_.size(); bufs[0].pvBuffer = raw_.data();
            bufs[1].BufferType = SECBUFFER_EMPTY; bufs[1].cbBuffer = 0; bufs[1].pvBuffer = nullptr;
            bufs[2].BufferType = SECBUFFER_EMPTY; bufs[2].cbBuffer = 0; bufs[2].pvBuffer = nullptr;
            bufs[3].BufferType = SECBUFFER_EMPTY; bufs[3].cbBuffer = 0; bufs[3].pvBuffer = nullptr;
            SecBufferDesc desc{SECBUFFER_VERSION, 4, bufs};
            ULONG qop = 0;
            SECURITY_STATUS ss = DecryptMessage(&ctx_, &desc, 0, &qop);
            if (ss == SEC_E_OK) {
                for (int i = 1; i < 4; i++) {
                    if (bufs[i].BufferType == SECBUFFER_DATA && bufs[i].cbBuffer > 0 && bufs[i].pvBuffer) {
                        const char* p = (const char*)bufs[i].pvBuffer;
                        plain_.insert(plain_.end(), p, p + bufs[i].cbBuffer);
                        break;
                    }
                }
                if (bufs[3].BufferType == SECBUFFER_EXTRA && bufs[3].cbBuffer > 0 && bufs[3].cbBuffer <= raw_.size()) {
                    size_t keep = bufs[3].cbBuffer;
                    std::vector<char> tail(raw_.end() - keep, raw_.end());
                    raw_.swap(tail);
                } else {
                    raw_.clear();
                }
            } else if (ss == SEC_E_INCOMPLETE_MESSAGE) {
                break;
            } else if (ss == SEC_I_CONTEXT_EXPIRED) {
                raw_.clear();
                return 0;
            } else {
                lastErr_ = "TLS_ERROR";
                if (outErr) *outErr = lastErr_;
                return -1;
            }
        }
        if (!plain_.empty()) {
            int n = (int)plain_.size();
            if (n > len) n = len;
            memcpy(out, plain_.data(), n);
            plain_.erase(plain_.begin(), plain_.begin() + n);
            return n;
        }
        // 2) 读更多密文
        if (!WaitReadable(sock_, deadline)) {
            lastErr_ = "TLS_TIMEOUT";
            if (outErr) *outErr = lastErr_;
            return -1;
        }
        char tmp[16384];
        int n = recv(sock_, tmp, sizeof(tmp), 0);
        if (n > 0) { raw_.insert(raw_.end(), tmp, tmp + n); continue; }
        if (n == 0) return 0;
        int e = WSAGetLastError();
        if (e == WSAEWOULDBLOCK || e == WSAEINTR) continue;
        lastErr_ = "TLS_ERROR";
        if (outErr) *outErr = lastErr_;
        return -1;
    }
}