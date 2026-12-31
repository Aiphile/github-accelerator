#pragma once
#include <winsock2.h>
#include <ws2tcpip.h>
#include "common.h"
#include "resolver.h"
#include <deque>
#include <set>

struct ProxyStats {
    uint64_t total = 0, active = 0, accelerated = 0, passthrough = 0, failed = 0;
    uint64_t bytesUp = 0, bytesDown = 0;
    int64_t startedAt = 0;
};
struct ProxyLogItem {
    int64_t t = 0;
    std::string msg;
};

Resolver& GlobalResolver();

class LocalProxy {
public:
    bool start(std::string* err);
    void stop();
    bool running() const { return running_.load(); }
    ProxyStats stats() const;
    std::vector<ProxyLogItem> recent();
    std::string lastError();

private:
    struct DialRace;
    struct CandidateHit {
        SOCKET sock = INVALID_SOCKET;
        std::string ip;
    };

    void acceptLoop();
    void handleClient(SOCKET c);
    void handleConnect(SOCKET c, const std::string& authority, const std::string& head);
    void handleHttp(SOCKET c, const std::string& method, const std::string& target,
                    const std::string& headerBlock, const std::string& head);
    bool establish(const std::string& host, int port, int64_t deadline, CandidateHit* out,
                   std::string* via, std::vector<std::string>* alts, std::string* err);
    void bridge(SOCKET client, SOCKET up, const std::string& host, int port, const std::string& ip,
                std::vector<std::string> alts, const std::string& head);
    void relay(SOCKET a, SOCKET b, int idleMs, bool countBytes);
    void track(SOCKET s);
    void untrack(SOCKET s);
    void closeAllTracked();
    void addLog(const std::string& msg);

    SOCKET listen_ = INVALID_SOCKET;
    std::atomic<bool> running_{false};
    std::atomic<bool> stopping_{false};
    std::thread acceptThread_;
    mutable std::mutex mu_;
    std::set<SOCKET> sockets_;
    std::deque<ProxyLogItem> recent_;
    std::string lastError_;

    std::atomic<uint64_t> total_{0}, active_{0}, accelerated_{0}, passthrough_{0}, failed_{0};
    std::atomic<uint64_t> bytesUp_{0}, bytesDown_{0};
    std::atomic<int64_t> startedAt_{0};
};