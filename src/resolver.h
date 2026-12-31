#pragma once
#include "common.h"
#include <condition_variable>
#include <thread>

struct EntryIP {
    std::string ip;
    int ms = -1;
    int kbps = 0;
};

struct ResolveEntry {
    bool ok = false;
    std::string ip;
    int ms = -1;
    int kbps = 0;
    int64_t at = 0;
    std::string reason = "OK";
    std::vector<EntryIP> candidates;
    std::vector<std::string> fallbacks;
};

struct NodeView {
    std::string host;
    std::string ip;
    std::string reason;
    int ms = -1;
    bool ok = false;
    int kbps = 0;
    int64_t age = 0;
};

struct ResolveJob {
    std::mutex m;
    std::condition_variable cv;
    bool done = false;
    ResolveEntry entry;
};

class Resolver {
public:
    explicit Resolver();
    ~Resolver();

    std::shared_ptr<ResolveJob> pickAsync(const std::string& host);
    std::shared_ptr<ResolveJob> refreshAsync(const std::string& host);
    bool waitJob(const std::shared_ptr<ResolveJob>& job, int timeoutMs); // -1 = forever
    ResolveEntry jobEntry(const std::shared_ptr<ResolveJob>& job);
    bool peek(const std::string& host, ResolveEntry* out);
    void refreshAll(const std::vector<std::string>& hosts); // 空 = 全部种子 + 已缓存
    std::vector<NodeView> snapshot();
    void startAutoRefresh();
    void stop();
    void stats(uint64_t* queries, uint64_t* hits, uint64_t* misses);

private:
    std::shared_ptr<ResolveJob> startJobLocked(const std::string& host, bool forceRefresh);
    ResolveEntry resolveHost(const std::string& host);
    bool isFresh(const ResolveEntry& e, int64_t now) const;

    std::mutex mu_;
    std::unordered_map<std::string, ResolveEntry> cache_;
    std::unordered_map<std::string, std::shared_ptr<ResolveJob>> inflight_;
    std::atomic<uint64_t> queries_{0}, hits_{0}, misses_{0};
    std::atomic<bool> stop_{false};
    std::thread timer_;
    bool timerStarted_ = false;
};

// 供测试 / 特殊用途
bool SpeedProbeHost(const std::string& host, const std::string& ip, const char* path, int maxBytes, int maxMs, int* kbpsOut);
bool ProbeCandidateIp(const std::string& ip, const std::string& host, int timeoutMs, int* msOut, std::string* errOut);
