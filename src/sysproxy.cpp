#include "sysproxy.h"
#include "config.h"
#include "net.h"
#include <wininet.h>
#include <vector>
#include <algorithm>
#include <thread>

namespace {

const wchar_t* kInetKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Internet Settings";
const wchar_t* kRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
const wchar_t* kRunName = L"github-accelerator";
const char* kOverride = "<local>;127.*;10.*;172.16.*;192.168.*";
const char* kClearOverride = "127.0.0.1;<local>";

std::mutex g_opMu;
std::mutex g_gitMu;
GitProxy g_gitCache;

std::string SelfAddr() { return Fmt("%s:%d", cfg::PROXY_HOST, cfg::PROXY_PORT); }
std::wstring StatePath() { return RuntimeDirW() + L"\\state.json"; }

struct BackupState {
    bool hasSys = false;
    bool sysEnable = false;
    std::string sysServer, sysOverride;
    bool hasGit = false;
    std::string gitHttp, gitHttps;
};

BackupState LoadStateUnlocked() {
    BackupState st;
    std::string txt;
    if (!ReadFileUtf8(StatePath(), &txt)) return st;
    Json j;
    if (!Json::Parse(txt, &j)) return st;
    if (const Json* sb = j.get("sysProxyBackup"); sb && sb->type == Json::Obj) {
        st.hasSys = true;
        st.sysEnable = sb->boolean("enable", false);
        st.sysServer = sb->str("server", "");
        st.sysOverride = sb->str("override", "");
    }
    if (const Json* gb = j.get("gitProxyBackup"); gb && gb->type == Json::Obj) {
        st.hasGit = true;
        st.gitHttp = gb->str("http", "");
        st.gitHttps = gb->str("https", "");
    }
    return st;
}

void SaveStateUnlocked(const BackupState& st) {
    std::string txt = "{\n";
    bool first = true;
    if (st.hasSys) {
        txt += "  \"sysProxyBackup\": {\n";
        txt += std::string("    \"enable\": ") + (st.sysEnable ? "true" : "false") + ",\n";
        txt += "    \"server\": \"" + JsonEscape(st.sysServer) + "\",\n";
        txt += "    \"override\": \"" + JsonEscape(st.sysOverride) + "\"\n  }";
        first = false;
    }
    if (st.hasGit) {
        if (!first) txt += ",";
        txt += "\n  \"gitProxyBackup\": {\n";
        txt += "    \"http\": \"" + JsonEscape(st.gitHttp) + "\",\n";
        txt += "    \"https\": \"" + JsonEscape(st.gitHttps) + "\"\n  }";
    }
    txt += "\n}\n";
    WriteFileUtf8(StatePath(), txt);
}

bool RegReadDword(HKEY root, const wchar_t* key, const wchar_t* name, DWORD* out) {
    DWORD type = 0, sz = sizeof(DWORD), v = 0;
    if (RegGetValueW(root, key, name, RRF_RT_REG_DWORD, &type, &v, &sz) != ERROR_SUCCESS) return false;
    *out = v;
    return true;
}
bool RegReadStr(HKEY root, const wchar_t* key, const wchar_t* name, std::string* out) {
    DWORD type = 0, sz = 0;
    if (RegGetValueW(root, key, name, RRF_RT_REG_SZ, &type, nullptr, &sz) != ERROR_SUCCESS) { out->clear(); return false; }
    std::wstring w(sz / sizeof(wchar_t) + 1, L'\0');
    if (RegGetValueW(root, key, name, RRF_RT_REG_SZ, &type, &w[0], &sz) != ERROR_SUCCESS) { out->clear(); return false; }
    while (!w.empty() && w.back() == L'\0') w.pop_back();
    *out = U(w);
    return true;
}
bool RegWriteDword(const wchar_t* key, const wchar_t* name, DWORD v) {
    HKEY h = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, key, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &h, nullptr) != ERROR_SUCCESS) return false;
    LONG r = RegSetValueExW(h, name, 0, REG_DWORD, (const BYTE*)&v, sizeof(v));
    RegCloseKey(h);
    return r == ERROR_SUCCESS;
}
bool RegWriteStr(const wchar_t* key, const wchar_t* name, const std::wstring& v) {
    HKEY h = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, key, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &h, nullptr) != ERROR_SUCCESS) return false;
    LONG r = RegSetValueExW(h, name, 0, REG_SZ, (const BYTE*)v.c_str(), (DWORD)((v.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(h);
    return r == ERROR_SUCCESS;
}

// 底层写系统代理：server/override 传 nullptr 表示保持原值
bool WriteSystemProxy(bool enable, const char* server, const char* overrideRule) {
    bool ok = RegWriteDword(kInetKey, L"ProxyEnable", enable ? 1 : 0);
    if (server) ok = RegWriteStr(kInetKey, L"ProxyServer", W(server)) && ok;
    if (overrideRule) ok = RegWriteStr(kInetKey, L"ProxyOverride", W(overrideRule)) && ok;
    NotifyProxyChanged();
    return ok;
}

void ForceClearUnlocked() {
    WriteSystemProxy(false, "", kClearOverride);
}

std::wstring FindGitExe() {
    std::vector<std::wstring> cands;
    wchar_t buf[1024];
    DWORD n = GetEnvironmentVariableW(L"GIT_EXE", buf, 1024);
    if (n > 0 && n < 1024) cands.push_back(buf);
    const wchar_t* fixed[] = {
        L"C:\\Program Files\\Git\\cmd\\git.exe",
        L"C:\\Program Files (x86)\\Git\\cmd\\git.exe"
    };
    for (auto p : fixed) cands.push_back(p);
    n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, 1024);
    if (n > 0 && n < 1024) cands.push_back(std::wstring(buf) + L"\\Programs\\Git\\cmd\\git.exe");
    for (const auto& p : cands) if (FileExists(p)) return p;
    return L"";
}

std::wstring QuoteArg(const std::wstring& a) {
    if (!a.empty() && a.find_first_of(L" \t\"") == std::wstring::npos) return a;
    std::wstring o = L"\"";
    int bs = 0;
    for (wchar_t c : a) {
        if (c == L'\\') { bs++; continue; }
        if (c == L'"') { o.append((size_t)bs * 2 + 1, L'\\'); o.push_back(L'"'); bs = 0; }
        else { if (bs) o.append((size_t)bs, L'\\'); bs = 0; o.push_back(c); }
    }
    if (bs) o.append((size_t)bs * 2, L'\\');
    o.push_back(L'"');
    return o;
}

int RunGit(const std::vector<std::wstring>& args, std::string* out) {
    std::wstring exe = FindGitExe();
    std::wstring cmd;
    if (!exe.empty()) cmd = QuoteArg(exe);
    else cmd = L"git";
    for (const auto& a : args) { cmd.push_back(L' '); cmd += QuoteArg(a); }

    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return -1;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = wr; si.hStdError = wr; si.hStdInput = nul;
    PROCESS_INFORMATION pi{};
    std::wstring mut = cmd;
    BOOL ok = CreateProcessW(nullptr, &mut[0], nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(wr);
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    if (!ok) { CloseHandle(rd); return -1; }

    std::string data;
    int64_t deadline = NowMs() + 8000;
    bool exited = false;
    for (;;) {
        DWORD avail = 0;
        while (PeekNamedPipe(rd, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            char buf[1024];
            DWORD rdN = 0;
            if (!ReadFile(rd, buf, std::min<DWORD>(avail, sizeof(buf)), &rdN, nullptr) || rdN == 0) break;
            data.append(buf, rdN);
            if (data.size() > 65536) break;
        }
        DWORD w = WaitForSingleObject(pi.hProcess, 20);
        if (w == WAIT_OBJECT_0) { exited = true; break; }
        if (NowMs() > deadline) break;
    }
    if (!exited) TerminateProcess(pi.hProcess, 1);
    // 读残留输出
    for (;;) {
        char buf[1024]; DWORD rdN = 0;
        if (!ReadFile(rd, buf, sizeof(buf), &rdN, nullptr) || rdN == 0) break;
        data.append(buf, rdN);
        if (data.size() > 65536) break;
    }
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(rd);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (out) *out = Trim(data);
    return exited ? (int)code : -1;
}

std::string GitGetOne(const wchar_t* key) {
    std::string out;
    int code = RunGit({L"config", L"--global", L"--get", key}, &out);
    return code == 0 ? Trim(out) : std::string();
}
bool GitSetOne(const wchar_t* key, const std::string& val) {
    if (val.empty()) {
        int code = RunGit({L"config", L"--global", L"--unset", key}, nullptr);
        return code == 0 || code == 5 || code == 1; // 键不存在也算成功
    }
    int code = RunGit({L"config", L"--global", key, W(val)}, nullptr);
    return code == 0;
}
void UpdateGitCache(const std::string& http, const std::string& https) {
    std::lock_guard<std::mutex> lk(g_gitMu);
    g_gitCache.http = http; g_gitCache.https = https; g_gitCache.ready = true;
}
void ReadGitReal(std::string* http, std::string* https) {
    *http = GitGetOne(L"http.proxy");
    *https = GitGetOne(L"https.proxy");
}

void DisableGitUnlocked() {
    BackupState st = LoadStateUnlocked();
    std::string bh = st.hasGit ? st.gitHttp : "", bs = st.hasGit ? st.gitHttps : "";
    std::string selfPort = Fmt(":%d", cfg::PROXY_PORT);
    bool dirty = false;
    if (Contains(bh, selfPort)) { bh.clear(); dirty = true; }
    if (Contains(bs, selfPort)) { bs.clear(); dirty = true; }
    GitSetOne(L"http.proxy", bh);
    GitSetOne(L"https.proxy", bs);
    UpdateGitCache(bh, bs);
    if (st.hasGit) { st.hasGit = false; SaveStateUnlocked(st); }
    (void)dirty;
}

void DisableSysUnlocked() {
    BackupState st = LoadStateUnlocked();
    if (st.hasSys) {
        bool en = st.sysEnable;
        std::string sv = st.sysServer, ov = st.sysOverride;
        if (sv == SelfAddr()) { en = false; sv = ""; ov = kClearOverride; }
        WriteSystemProxy(en, sv.c_str(), ov.c_str());
        st.hasSys = false;
        SaveStateUnlocked(st);
    } else {
        // 没有备份时也要清干净：若 ProxyServer 仍指向本程序，不能只把 ProxyEnable 置 0
        // 而留下 127.0.0.1:17890 和绕过列表，否则会残留脏配置并影响下次备份/还原
        SysProxy cur = ReadSystemProxy();
        if (cur.server == SelfAddr()) ForceClearUnlocked();
        else WriteSystemProxy(false, nullptr, nullptr);
    }
}

} // namespace

SysProxy ReadSystemProxy() {
    SysProxy p;
    DWORD en = 0;
    if (!RegReadDword(HKEY_CURRENT_USER, kInetKey, L"ProxyEnable", &en)) return p;
    p.enable = en != 0;
    RegReadStr(HKEY_CURRENT_USER, kInetKey, L"ProxyServer", &p.server);
    RegReadStr(HKEY_CURRENT_USER, kInetKey, L"ProxyOverride", &p.overrideRule);
    p.ok = true;
    return p;
}
void NotifyProxyChanged() {
    InternetSetOptionW(nullptr, INTERNET_OPTION_SETTINGS_CHANGED, nullptr, 0);
    InternetSetOptionW(nullptr, INTERNET_OPTION_REFRESH, nullptr, 0);
}
bool EnableSystemProxy() {
    std::lock_guard<std::mutex> lk(g_opMu);
    BackupState st = LoadStateUnlocked();
    std::string self = SelfAddr();
    if (!st.hasSys) {
        SysProxy cur = ReadSystemProxy();
        if (cur.ok) {
            bool isSelf = cur.enable && cur.server == self;
            st.hasSys = true;
            if (isSelf) { st.sysEnable = false; st.sysServer = ""; st.sysOverride = kClearOverride; }
            else { st.sysEnable = cur.enable; st.sysServer = cur.server; st.sysOverride = cur.overrideRule; }
            SaveStateUnlocked(st);
        }
    }
    bool ok = WriteSystemProxy(true, self.c_str(), kOverride);
    Log("[proxy] 系统代理已开启%s", ok ? "" : "（写入返回失败）");
    return ok;
}
bool DisableSystemProxy() {
    std::lock_guard<std::mutex> lk(g_opMu);
    DisableSysUnlocked();
    Log("[proxy] 系统代理已还原");
    return true;
}
bool ForceClearSystemProxy() {
    std::lock_guard<std::mutex> lk(g_opMu);
    ForceClearUnlocked();
    return true;
}

void InitGitProxyAsync() {
    std::thread([]() {
        std::string h, s;
        ReadGitReal(&h, &s);
        UpdateGitCache(h, s);
    }).detach();
}
bool RefreshGitProxyNow() {
    std::string h, s;
    ReadGitReal(&h, &s);
    UpdateGitCache(h, s);
    return true;
}
GitProxy GetGitProxy() {
    std::lock_guard<std::mutex> lk(g_gitMu);
    return g_gitCache;
}
bool EnableGitProxy() {
    std::lock_guard<std::mutex> lk(g_opMu);
    BackupState st = LoadStateUnlocked();
    std::string selfPort = Fmt(":%d", cfg::PROXY_PORT);
    if (!st.hasGit) {
        std::string h, s;
        ReadGitReal(&h, &s);
        bool isSelf = Contains(h, selfPort) || Contains(s, selfPort);
        st.hasGit = true;
        if (isSelf) { st.gitHttp = ""; st.gitHttps = ""; }
        else { st.gitHttp = h; st.gitHttps = s; }
        SaveStateUnlocked(st);
    }
    std::string addr = Fmt("http://%s:%d", cfg::PROXY_HOST, cfg::PROXY_PORT);
    bool ok1 = GitSetOne(L"http.proxy", addr);
    bool ok2 = GitSetOne(L"https.proxy", addr);
    UpdateGitCache(addr, addr);
    Log("[git] Git 代理已开启%s", (ok1 && ok2) ? "" : "（可能未安装 Git）");
    return ok1 && ok2;
}
bool DisableGitProxy() {
    std::lock_guard<std::mutex> lk(g_opMu);
    DisableGitUnlocked();
    Log("[git] Git 代理已还原");
    return true;
}
bool CheckProxyAlive() { return TcpAlive(cfg::PROXY_HOST, cfg::PROXY_PORT, 1200); }

void RecoverStale() {
    std::lock_guard<std::mutex> lk(g_opMu);
    SysProxy cur = ReadSystemProxy();
    BackupState st = LoadStateUnlocked();
    bool pointsToUs = cur.enable && cur.server == SelfAddr();
    bool hasBackup = st.hasSys || st.hasGit;
    if (!pointsToUs && !hasBackup) return;
    Log("[recover] 检测到上次异常退出残留，正在修复");
    if (pointsToUs) ForceClearUnlocked();
    else if (st.hasSys) DisableSysUnlocked();
    if (st.hasGit) DisableGitUnlocked();
    Log("[recover] 已恢复");
}

bool RestoreNetworkNow() {
    std::lock_guard<std::mutex> lk(g_opMu);
    SysProxy cur = ReadSystemProxy();
    std::string self = SelfAddr();
    BackupState st = LoadStateUnlocked();
    if (cur.enable && cur.server == self) {
        if (st.hasSys) DisableSysUnlocked();
        else ForceClearUnlocked();
    } else {
        DisableSysUnlocked();
    }
    SysProxy after = ReadSystemProxy();
    if (after.enable && after.server == self) ForceClearUnlocked();
    DisableGitUnlocked();
    Log("[restore] 已清除代理残留");
    return true;
}

bool GetAutostart() {
    std::string v;
    if (!RegReadStr(HKEY_CURRENT_USER, kRunKey, kRunName, &v)) return false;
    return !Trim(v).empty();
}
bool SetAutostart(bool enabled) {
    if (enabled) {
        std::wstring cmd = L"\"" + ExePathW() + L"\" --autostart";
        return RegWriteStr(kRunKey, kRunName, cmd);
    }
    HKEY h = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_SET_VALUE, &h) == ERROR_SUCCESS) {
        LONG r = RegDeleteValueW(h, kRunName);
        RegCloseKey(h);
        return r == ERROR_SUCCESS || r == ERROR_FILE_NOT_FOUND;
    }
    return true;
}

int RunRestoreCli(bool checkOnly) {
    SysProxy cur = ReadSystemProxy();
    std::string self = SelfAddr();
    bool pointsToUs = cur.enable && cur.server == self;
    bool alive = CheckProxyAlive();
    if (checkOnly && (!pointsToUs || alive)) {
        RestoreLog("[restore] 无需处理");
        return 0;
    }
    if (!pointsToUs && !checkOnly) {
        RestoreLog("[restore] 当前代理未指向本程序，仅清理 Git 代理");
        DisableGitProxy();
        return 0;
    }
    RestoreLog("[restore] 检测到失效代理，正在恢复系统设置...");
    RestoreNetworkNow();
    SysProxy after = ReadSystemProxy();
    if (after.enable && after.server == self) ForceClearSystemProxy();
    RestoreLog("[restore] 已恢复");
    return 0;
}
void EmergencyClearOnCrash() {
    HKEY h = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kInetKey, 0, KEY_SET_VALUE, &h) == ERROR_SUCCESS) {
        DWORD z = 0;
        RegSetValueExW(h, L"ProxyEnable", 0, REG_DWORD, (const BYTE*)&z, sizeof(z));
        const wchar_t empty[] = L"";
        RegSetValueExW(h, L"ProxyServer", 0, REG_SZ, (const BYTE*)empty, sizeof(empty));
        const wchar_t ov[] = L"127.0.0.1;<local>";
        RegSetValueExW(h, L"ProxyOverride", 0, REG_SZ, (const BYTE*)ov, (DWORD)(sizeof(ov)));
        RegCloseKey(h);
    }
    InternetSetOptionW(nullptr, INTERNET_OPTION_SETTINGS_CHANGED, nullptr, 0);
    InternetSetOptionW(nullptr, INTERNET_OPTION_REFRESH, nullptr, 0);
}