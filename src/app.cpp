#include "app.h"
#include "config.h"
#include "net.h"
#include <shellapi.h>
#include <thread>
#include <chrono>

namespace {

std::string SelfAddr() { return Fmt("%s:%d", cfg::PROXY_HOST, cfg::PROXY_PORT); }

std::wstring FindEdge() {
    wchar_t buf[1024];
    const wchar_t* fixed[] = {
        L"C:\\Program Files (x86)\\Microsoft\\Edge\\Application\\msedge.exe",
        L"C:\\Program Files\\Microsoft\\Edge\\Application\\msedge.exe"
    };
    for (auto p : fixed) if (FileExists(p)) return p;
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, 1024);
    if (n > 0 && n < 1024) {
        std::wstring p = std::wstring(buf) + L"\\Microsoft\\Edge\\Application\\msedge.exe";
        if (FileExists(p)) return p;
    }
    return L"";
}

} // namespace

App& App::Get() {
    static App inst;
    return inst;
}

bool App::startup() {
    Log("[app] GitHub 加速器 v%s (C++ 原生版) pid=%lu", cfg::APP_VERSION, (unsigned long)GetCurrentProcessId());
    RecoverStale();

    std::string err;
    if (!proxy_.start(&err)) {
        startError_ = err;
        Log("[app] 本地代理启动失败: %s", err.c_str());
        return false;
    }
    GlobalResolver().startAutoRefresh();
    std::thread([this]() { warmLoop(); }).detach();

    RefreshGitProxyNow();
    EnableSystemProxy();
    EnableGitProxy();

    timerRun_ = true;
    timerThread_ = std::thread([this]() { timerLoop(); });

    std::thread([this]() {
        Sleep(800);
        if (!shuttingDown_.load()) startSelfTest("startup");
    }).detach();

    try {
        WriteFileUtf8(RuntimeDirW() + L"\\app.pid", Fmt("%lu", (unsigned long)GetCurrentProcessId()));
    } catch (...) {
    }
    Log("[app] 启动完成，已自动开启系统代理与 Git 代理");
    return true;
}

void App::timerLoop() {
    lastGitRefresh_ = NowMs();
    while (timerRun_.load()) {
        Sleep(500);
        if (!timerRun_.load()) break;
        if (NowMs() - lastGitRefresh_ >= 60000) {
            lastGitRefresh_ = NowMs();
            RefreshGitProxyNow();
        }
    }
}

void App::warmLoop() {
    GlobalResolver().refreshAll({"github.com"});
    Sleep(3000);
    for (const auto& h : cfg::WarmHosts()) {
        if (shuttingDown_.load()) return;
        auto job = GlobalResolver().pickAsync(h);
        GlobalResolver().waitJob(job, 20000);
    }
}

void App::shutdown(const std::string& reason) {
    if (shuttingDown_.exchange(true)) return;
    Log("[exit] 退出原因: %s，正在还原系统设置...", reason.c_str());
    timerRun_ = false;
    if (timerThread_.joinable() && timerThread_.get_id() != std::this_thread::get_id()) {
        timerThread_.join();
    }
    DisableSystemProxy();
    DisableGitProxy();
    proxy_.stop();
    GlobalResolver().stop();
    DeleteFileW((RuntimeDirW() + L"\\app.pid").c_str());
    Log("[exit] 已还原，退出");
}

void App::startSelfTest(const std::string& source) {
    {
        std::lock_guard<std::mutex> lk(testMu_);
        if (testRunning_) return;
        testRunning_ = true;
        testStartedAt_ = UnixMs();
        testSource_ = source;
    }
    std::thread([this, source]() {
        // 启动时先等 github.com 的首次优选落地，避免首测撞上尚未就绪的节点
        if (source == "startup" && !shuttingDown_.load()) {
            auto job = GlobalResolver().pickAsync("github.com");
            GlobalResolver().waitJob(job, 8000);
        }
        TestResult gh, ac;
        auto runPair = [&]() {
            std::thread t1([&]() { gh = TestThroughProxy("github.com", 443, cfg::TEST_TIMEOUT); });
            std::thread t2([&]() { ac = TestThroughProxy("www.pnas.org", 443, cfg::TEST_TIMEOUT); });
            t1.join();
            t2.join();
        };
        runPair();
        if (!gh.ok && !shuttingDown_.load()) {
            // 偶发握手超时（选到正在退化的边缘 IP）时，换一轮节点再复测一次
            Sleep(900);
            auto job = GlobalResolver().refreshAsync("github.com");
            GlobalResolver().waitJob(job, 8000);
            if (!shuttingDown_.load()) gh = TestThroughProxy("github.com", 443, 12000);
        }
        {
            std::lock_guard<std::mutex> lk(testMu_);
            testGh_ = gh;
            testAc_ = ac;
            hasResult_ = true;
            hasAcademic_ = true;
            testAt_ = UnixMs();
            testRunning_ = false;
        }
        Log("[test] %s %s %dms / 学术 %s", source.c_str(),
            gh.ok ? "OK" : gh.stage.c_str(), gh.ms,
            ac.ok ? Fmt("%dms", ac.ms).c_str() : ac.stage.c_str());
    }).detach();
}

AppStatus App::status() {
    AppStatus s;
    s.proxyRunning = proxy_.running();
    s.proxyPortAlive = proxy_.running();
    s.stats = proxy_.stats();
    s.uptime = s.stats.startedAt ? (UnixMs() - s.stats.startedAt) : 0;

    SysProxy sp = ReadSystemProxy();
    s.sysEnable = sp.enable;
    s.sysServer = sp.server;
    s.sysPointsToUs = sp.enable && sp.server == SelfAddr();

    s.git = GetGitProxy();
    s.gitReady = s.git.ready;
    s.gitPointsToUs = Contains(s.git.http, Fmt(":%d", cfg::PROXY_PORT)) ||
                      Contains(s.git.https, Fmt(":%d", cfg::PROXY_PORT));

    GlobalResolver().stats(&s.queries, &s.hits, &s.misses);
    s.servers = GlobalResolver().snapshot();

    {
        std::lock_guard<std::mutex> lk(testMu_);
        s.testRunning = testRunning_;
        s.testStartedAt = testStartedAt_;
        s.hasResult = hasResult_;
        s.hasAcademic = hasAcademic_;
        s.testAt = testAt_;
        s.test = testGh_;
        s.academic = testAc_;
        s.testSource = testSource_;
    }
    s.autostart = GetAutostart();
    s.startError = startError_;
    s.refreshRunning = refreshRunning_.load();
    return s;
}

bool App::sysProxyOn() {
    if (!TcpAlive(cfg::PROXY_HOST, cfg::PROXY_PORT, 1000)) return false;
    return EnableSystemProxy();
}
bool App::sysProxyOff() { return DisableSystemProxy(); }
bool App::gitProxyOn() { return EnableGitProxy(); }
bool App::gitProxyOff() { return DisableGitProxy(); }
bool App::gitToggle(bool on) { return on ? EnableGitProxy() : DisableGitProxy(); }
void App::restoreNetwork() { RestoreNetworkNow(); }

void App::refreshAllNodes() {
    if (refreshRunning_.exchange(true)) return;
    std::thread([this]() {
        GlobalResolver().refreshAll({});
        refreshRunning_ = false;
    }).detach();
}
void App::refreshHost(const std::string& host) {
    if (host.empty()) return;
    GlobalResolver().refreshAsync(host);
}
void App::toggleAutostart(bool on) {
    SetAutostart(on);
    Log("[app] 开机自启: %s", on ? "已开启" : "已关闭");
}

void App::openResource(const std::string& url) {
    if (!StartsWith(url, "http://") && !StartsWith(url, "https://")) return;
    std::wstring edge = FindEdge();
    std::wstring wurl = W(url);
    if (!edge.empty()) {
        std::wstring args = L"--app=\"" + wurl + L"\" --proxy-server=http://" + W(SelfAddr()) +
                            L" --user-data-dir=\"" + RuntimeDirW() + L"\\edge-resource\"" +
                            L" --no-first-run --no-default-browser-check";
        HINSTANCE r = ShellExecuteW(nullptr, L"open", edge.c_str(), args.c_str(), nullptr, SW_SHOWNORMAL);
        if ((INT_PTR)r > 32) return;
    }
    ShellExecuteW(nullptr, L"open", wurl.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}