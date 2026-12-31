#pragma once
#include "common.h"
#include <winsock2.h>
#include <ws2tcpip.h>
#ifndef SECURITY_WIN32
#define SECURITY_WIN32 1
#endif
#include <sspi.h>
#include <string>
#include <vector>
#include <memory>

bool NetInit();
void NetShutdown();

// 非阻塞 TCP（连接带超时）。成功返回 socket，失败返回 INVALID_SOCKET。
SOCKET TcpConnectIp(const std::string& ip, int port, int timeoutMs, int* sysErr = nullptr);
bool TcpAlive(const std::string& host, int port, int timeoutMs);
void CloseSocket(SOCKET s);

// 系统 DNS（A 记录）
struct DnsShare {
    std::mutex m;
    bool done = false;
    std::vector<std::string> ips;
};
std::shared_ptr<DnsShare> ResolveV4Async(const std::string& host);
bool WaitDns(const std::shared_ptr<DnsShare>& share, int timeoutMs, std::vector<std::string>* ips);
bool ResolveV4One(const std::string& host, std::string* ip, int timeoutMs);

// 等待可读/可写（毫秒），带截止时间
bool WaitReadable(SOCKET s, int64_t deadlineMs);
bool WaitWritable(SOCKET s, int64_t deadlineMs);
bool SendAll(SOCKET s, const char* data, int len, int64_t deadlineMs);

// DoH（直连，不走系统代理）：provider 0=阿里 1=腾讯
std::vector<std::string> DohQuery(const std::string& host, int provider);

// Schannel TLS 客户端：校验证书链 + 主机名（SNI = host），支持在已建立/代理隧道 socket 上握手
class TlsClient {
public:
    TlsClient() = default;
    ~TlsClient() { Close(); }
    TlsClient(const TlsClient&) = delete;
    TlsClient& operator=(const TlsClient&) = delete;

    // 接管 s 的所有权；成功返回 true；失败时 outErr 为 TLS_TIMEOUT / TLS_ERROR / CERT_INVALID
    bool Handshake(SOCKET s, const std::string& host, int timeoutMs, std::string* outErr);
    // 返回写入字节数，失败 < 0
    int Write(const char* data, int len, int timeoutMs, std::string* outErr = nullptr);
    // >0 数据，0 对端关闭，-1 出错/超时（outErr 可含 TLS_TIMEOUT）
    int Read(char* out, int len, int timeoutMs, std::string* outErr = nullptr);
    void Close();

private:
    bool ValidateCert(const std::string& host);
    bool SendRaw(const char* data, int len, int64_t deadlineMs);
    SOCKET sock_ = INVALID_SOCKET;
    CredHandle cred_{};
    CtxtHandle ctx_{};
    bool credValid_ = false;
    bool ctxValid_ = false;
    SecPkgContext_StreamSizes sizes_{};
    std::vector<char> raw_;   // 未解密的 TLS 记录
    std::vector<char> plain_; // 已解密待取数据
    std::string lastErr_;
};