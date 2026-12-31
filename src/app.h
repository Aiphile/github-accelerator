#pragma once
#include "common.h"
#include "proxy.h"
#include "selftest.h"
#include "sysproxy.h"

struct AppStatus {
    bool proxyRunning = false;
    int64_t uptime = 0;
    bool sysEnable = false;
    bool sysPointsToUs = false;
    std::string sysServer;
    GitProxy git;
    bool gitPointsToUs = false;
    ProxyStats stats;
    uint64_t queries = 0, hits = 0, misses = 0;
    std::vector<NodeView> servers;
    bool testRunning = false;
    int64_t testStartedAt = 0;
    bool hasResult = false;
    bool hasAcademic = false;
    int64_t testAt = 0;
    TestResult test;
    TestResult academic;
    std::string testSource;
    bool autostart = false;
    bool gitReady = false;
    std::string startError;
    bool proxyPortAlive = false;
    bool refreshRunning = false;
};

class App {
public:
    static App& Get();

    bool startup();
    void shutdown(const std::string& reason);
    bool shutDownStarted() const { return shuttingDown_.load(); }

    AppStatus status();
    void startSelfTest(const std::string& source);
    bool sysProxyOn();
    bool sysProxyOff();
    bool gitProxyOn();
    bool gitProxyOff();
    bool gitToggle(bool on);
    void restoreNetwork();
    void refreshAllNodes();
    void refreshHost(const std::string& host);
    void toggleAutostart(bool on);
    void openResource(const std::string& url);
    void hideToTrayHintShown() {}

    LocalProxy& proxy() { return proxy_; }

private:
    App() = default;
    void timerLoop();
    void warmLoop();

    LocalProxy proxy_;
    std::atomic<bool> shuttingDown_{false};
    std::atomic<bool> timerRun_{false};
    std::thread timerThread_;
    int64_t lastGitRefresh_ = 0;

    std::mutex testMu_;
    bool testRunning_ = false;
    bool hasResult_ = false;
    bool hasAcademic_ = false;
    int64_t testAt_ = 0;
    int64_t testStartedAt_ = 0;
    std::atomic<bool> refreshRunning_{false};
    std::string testSource_;
    TestResult testGh_;
    TestResult testAc_;
    std::string startError_;
};