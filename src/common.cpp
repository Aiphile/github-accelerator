#include "common.h"
#include <algorithm>
#include <cwctype>
#include <cstring>
#include <cmath>
#include <shlobj.h>

std::wstring W(const std::string& s) {
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    if (n <= 0) return std::wstring();
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}
std::string U(const std::wstring& w) {
    if (w.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return std::string();
    std::string s((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}
std::string Fmt(const char* fmt, ...) {
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n < 0) return std::string();
    if ((size_t)n < sizeof(buf)) return std::string(buf, (size_t)n);
    std::string out((size_t)n, '\0');
    va_start(ap, fmt);
    vsnprintf(&out[0], (size_t)n + 1, fmt, ap);
    va_end(ap);
    return out;
}
std::string ToLower(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    return s;
}
std::string Trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) a++;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) b--;
    return s.substr(a, b - a);
}
bool StartsWith(const std::string& s, const std::string& p) { return s.size() >= p.size() && s.compare(0, p.size(), p) == 0; }
bool EndsWith(const std::string& s, const std::string& p) { return s.size() >= p.size() && s.compare(s.size() - p.size(), p.size(), p) == 0; }
bool Contains(const std::string& s, const std::string& p) { return s.find(p) != std::string::npos; }
bool IEquals(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); i++) {
        char x = a[i], y = b[i];
        if (x >= 'A' && x <= 'Z') x = (char)(x - 'A' + 'a');
        if (y >= 'A' && y <= 'Z') y = (char)(y - 'A' + 'a');
        if (x != y) return false;
    }
    return true;
}
std::string UrlEncode(const std::string& s) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') out.push_back((char)c);
        else { out.push_back('%'); out.push_back(hex[c >> 4]); out.push_back(hex[c & 15]); }
    }
    return out;
}
std::string StripTrailingDot(std::string host) {
    while (!host.empty() && host.back() == '.') host.pop_back();
    return ToLower(host);
}

int64_t NowMs() {
    static LARGE_INTEGER freq = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return f; }();
    LARGE_INTEGER t; QueryPerformanceCounter(&t);
    return (int64_t)((double)t.QuadPart * 1000.0 / (double)freq.QuadPart);
}
int64_t UnixMs() {
    FILETIME ft; GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER u; u.LowPart = ft.dwLowDateTime; u.HighPart = ft.dwHighDateTime;
    return (int64_t)((u.QuadPart - 116444736000000000ULL) / 10000ULL); // preflight-audit:ignore (Windows FILETIME epoch constant, not a phone number)
}

std::wstring ExePathW() {
    std::wstring buf(1024, L'\0');
    for (;;) {
        DWORD n = GetModuleFileNameW(nullptr, &buf[0], (DWORD)buf.size());
        if (n < buf.size()) { buf.resize(n); return buf; }
        buf.resize(buf.size() * 2);
    }
}
std::wstring ExeDirW() {
    std::wstring p = ExePathW();
    size_t i = p.find_last_of(L"\\/");
    return i == std::wstring::npos ? p : p.substr(0, i);
}
bool FileExists(const std::wstring& path) {
    DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}
bool EnsureDir(const std::wstring& path) {
    if (path.empty()) return false;
    if (CreateDirectoryW(path.c_str(), nullptr)) return true;
    return GetLastError() == ERROR_ALREADY_EXISTS;
}
bool ReadFileUtf8(const std::wstring& path, std::string* out) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz; if (!GetFileSizeEx(h, &sz) || sz.QuadPart > 8 * 1024 * 1024) { CloseHandle(h); return false; }
    std::string data((size_t)sz.QuadPart, '\0');
    DWORD rd = 0;
    if (sz.QuadPart > 0 && !ReadFile(h, &data[0], (DWORD)sz.QuadPart, &rd, nullptr)) { CloseHandle(h); return false; }
    CloseHandle(h);
    data.resize(rd);
    if (out) *out = data;
    return true;
}
bool WriteFileUtf8(const std::wstring& path, const std::string& data) {
    std::wstring tmp = path + L".tmp";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wr = 0;
    bool ok = data.empty() || (WriteFile(h, data.data(), (DWORD)data.size(), &wr, nullptr) && wr == data.size());
    CloseHandle(h);
    if (!ok) { DeleteFileW(tmp.c_str()); return false; }
    return MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

static std::wstring g_runtimeDir;
const std::string& RuntimeDir() {
    static std::string cached;
    if (!cached.empty()) return cached;
    std::wstring dir = ExeDirW() + L"\\runtime";
    EnsureDir(dir);
    std::wstring probe = dir + L"\\.write_test";
    HANDLE h = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, nullptr);
    if (h != INVALID_HANDLE_VALUE) { CloseHandle(h); DeleteFileW(probe.c_str()); }
    else {
        wchar_t* base = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &base)) && base) {
            dir = std::wstring(base) + L"\\github-accelerator\\runtime";
            CoTaskMemFree(base);
            EnsureDir(dir);
        }
    }
    g_runtimeDir = dir;
    cached = U(dir);
    return cached;
}
std::wstring RuntimeDirW() { RuntimeDir(); return g_runtimeDir; }

// ---------------- 日志 ----------------
static std::mutex g_logMu;
static FILE* g_logFile = nullptr;
static std::wstring g_logPath;
void LogInit() {
    std::lock_guard<std::mutex> lk(g_logMu);
    if (g_logFile) return;
    g_logPath = RuntimeDirW() + L"\\app.log";
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (GetFileAttributesExW(g_logPath.c_str(), GetFileExInfoStandard, &fad) && fad.nFileSizeHigh == 0 && fad.nFileSizeLow > 512 * 1024) {
        MoveFileExW(g_logPath.c_str(), (RuntimeDirW() + L"\\app.old.log").c_str(), MOVEFILE_REPLACE_EXISTING);
    }
    g_logFile = _wfopen(g_logPath.c_str(), L"ab");
    if (g_logFile) {
        SYSTEMTIME st; GetLocalTime(&st);
        fprintf(g_logFile, "\n===== %04d-%02d-%02d %02d:%02d:%02d 启动 pid=%lu =====\n", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, GetCurrentProcessId());
        fflush(g_logFile);
    }
}
void Log(const char* fmt, ...) {
    char buf[2048];
    va_list ap; va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    SYSTEMTIME st; GetLocalTime(&st);
    std::lock_guard<std::mutex> lk(g_logMu);
    if (!g_logFile) return;
    fprintf(g_logFile, "[%02d:%02d:%02d.%03d] %s\n", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, buf);
    fflush(g_logFile);
}
void RestoreLog(const std::string& line) {
    std::wstring p = RuntimeDirW() + L"\\restore.log";
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &fad) && fad.nFileSizeHigh == 0 && fad.nFileSizeLow > 256 * 1024)
        DeleteFileW(p.c_str());
    FILE* f = _wfopen(p.c_str(), L"ab");
    if (!f) return;
    SYSTEMTIME st; GetLocalTime(&st);
    fprintf(f, "[%04d-%02d-%02d %02d:%02d:%02d] %s\n", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, line.c_str());
    fclose(f);
}

// ---------------- JSON ----------------
std::string JsonEscape(const std::string& s) {
    std::string o;
    o.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"': o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n"; break;
            case '\r': o += "\\r"; break;
            case '\t': o += "\\t"; break;
            default:
                if (c < 0x20) o += Fmt("\\u%04x", c);
                else o.push_back((char)c);
        }
    }
    return o;
}
namespace {
struct JsonParser {
    const std::string& t;
    size_t p = 0;
    int depth = 0;
    explicit JsonParser(const std::string& s) : t(s) {}
    void ws() { while (p < t.size() && (t[p] == ' ' || t[p] == '\t' || t[p] == '\r' || t[p] == '\n')) p++; }
    bool parse(Json& out) {
        ws();
        if (p >= t.size()) return false;
        char c = t[p];
        if (c == '{') return parseObj(out);
        if (c == '[') return parseArr(out);
        if (c == '"') { out.type = Json::Str; return parseStr(out.s); }
        if (c == 't' && t.compare(p, 4, "true") == 0) { p += 4; out.type = Json::Bool; out.b = true; return true; }
        if (c == 'f' && t.compare(p, 5, "false") == 0) { p += 5; out.type = Json::Bool; out.b = false; return true; }
        if (c == 'n' && t.compare(p, 4, "null") == 0) { p += 4; out.type = Json::Null; return true; }
        if (c == '-' || (c >= '0' && c <= '9')) {
            const char* start = t.c_str() + p;
            char* end = nullptr;
            out.n = strtod(start, &end);
            if (end == start) return false;
            p = (size_t)(end - t.c_str());
            out.type = Json::Num;
            return true;
        }
        return false;
    }
    bool parseStr(std::string& s) {
        if (t[p] != '"') return false;
        p++;
        s.clear();
        while (p < t.size()) {
            unsigned char c = (unsigned char)t[p++];
            if (c == '"') return true;
            if (c != '\\') { s.push_back((char)c); continue; }
            if (p >= t.size()) return false;
            char e = t[p++];
            switch (e) {
                case '"': s.push_back('"'); break;
                case '\\': s.push_back('\\'); break;
                case '/': s.push_back('/'); break;
                case 'b': s.push_back('\b'); break;
                case 'f': s.push_back('\f'); break;
                case 'n': s.push_back('\n'); break;
                case 'r': s.push_back('\r'); break;
                case 't': s.push_back('\t'); break;
                case 'u': {
                    if (p + 4 > t.size()) return false;
                    unsigned cp = 0;
                    for (int i = 0; i < 4; i++) {
                        char h = t[p++]; cp <<= 4;
                        if (h >= '0' && h <= '9') cp |= (unsigned)(h - '0');
                        else if (h >= 'a' && h <= 'f') cp |= (unsigned)(h - 'a' + 10);
                        else if (h >= 'A' && h <= 'F') cp |= (unsigned)(h - 'A' + 10);
                        else return false;
                    }
                    if (cp >= 0xD800 && cp <= 0xDBFF && p + 6 <= t.size() && t[p] == '\\' && t[p + 1] == 'u') {
                        unsigned lo = 0; bool ok = true;
                        for (int i = 0; i < 4; i++) {
                            char h = t[p + 2 + i]; lo <<= 4;
                            if (h >= '0' && h <= '9') lo |= (unsigned)(h - '0');
                            else if (h >= 'a' && h <= 'f') lo |= (unsigned)(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') lo |= (unsigned)(h - 'A' + 10);
                            else { ok = false; break; }
                        }
                        if (ok && lo >= 0xDC00 && lo <= 0xDFFF) { cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00); p += 6; }
                    }
                    if (cp < 0x80) s.push_back((char)cp);
                    else if (cp < 0x800) { s.push_back((char)(0xC0 | (cp >> 6))); s.push_back((char)(0x80 | (cp & 63))); }
                    else if (cp < 0x10000) { s.push_back((char)(0xE0 | (cp >> 12))); s.push_back((char)(0x80 | ((cp >> 6) & 63))); s.push_back((char)(0x80 | (cp & 63))); }
                    else { s.push_back((char)(0xF0 | (cp >> 18))); s.push_back((char)(0x80 | ((cp >> 12) & 63))); s.push_back((char)(0x80 | ((cp >> 6) & 63))); s.push_back((char)(0x80 | (cp & 63))); }
                    break;
                }
                default: return false;
            }
        }
        return false;
    }
    bool parseObj(Json& out) {
        if (++depth > 40) return false;
        p++;
        out.type = Json::Obj;
        out.obj.clear();
        ws();
        if (p < t.size() && t[p] == '}') { p++; depth--; return true; }
        for (;;) {
            ws();
            if (p >= t.size() || t[p] != '"') return false;
            std::string key;
            if (!parseStr(key)) return false;
            ws();
            if (p >= t.size() || t[p] != ':') return false;
            p++;
            Json v;
            if (!parse(v)) return false;
            out.obj[key] = std::move(v);
            ws();
            if (p >= t.size()) return false;
            if (t[p] == ',') { p++; continue; }
            if (t[p] == '}') { p++; depth--; return true; }
            return false;
        }
    }
    bool parseArr(Json& out) {
        if (++depth > 40) return false;
        p++;
        out.type = Json::Arr;
        out.arr.clear();
        ws();
        if (p < t.size() && t[p] == ']') { p++; depth--; return true; }
        for (;;) {
            Json v;
            if (!parse(v)) return false;
            out.arr.push_back(std::move(v));
            ws();
            if (p >= t.size()) return false;
            if (t[p] == ',') { p++; continue; }
            if (t[p] == ']') { p++; depth--; return true; }
            return false;
        }
    }
};
}
bool Json::Parse(const std::string& text, Json* out) {
    JsonParser parser(text);
    Json v;
    if (!parser.parse(v)) return false;
    if (out) *out = std::move(v);
    return true;
}
const Json* Json::get(const std::string& key) const {
    if (type != Obj) return nullptr;
    auto it = obj.find(key);
    return it == obj.end() ? nullptr : &it->second;
}
std::string Json::str(const std::string& key, const std::string& def) const {
    const Json* v = get(key);
    return (v && v->type == Str) ? v->s : def;
}
bool Json::boolean(const std::string& key, bool def) const {
    const Json* v = get(key);
    return (v && v->type == Bool) ? v->b : def;
}

Prefs LoadPrefs() {
    Prefs p;
    std::string txt;
    if (ReadFileUtf8(RuntimeDirW() + L"\\prefs.json", &txt)) {
        Json j;
        if (Json::Parse(txt, &j)) {
            p.ef = j.str("skin", "classic") == "ef";
            p.tourDone = j.boolean("tourDone", false);
            p.floatEnabled = j.boolean("floatEnabled", true);
            const Json* fx = j.get("floatX");
            const Json* fy = j.get("floatY");
            if (fx && fy && fx->type == Json::Num && fy->type == Json::Num) {
                p.hasFloatPos = true;
                p.floatX = (int)(fx->n + (fx->n >= 0 ? 0.5 : -0.5));
                p.floatY = (int)(fy->n + (fy->n >= 0 ? 0.5 : -0.5));
            }
        }
    }
    return p;
}
void SavePrefs(const Prefs& p) {
    std::string pos = p.hasFloatPos ? ("\"floatX\": " + std::to_string(p.floatX) + ", \"floatY\": " + std::to_string(p.floatY))
                                    : "\"floatX\": null, \"floatY\": null";
    std::string txt = "{\n  \"skin\": \"" + std::string(p.ef ? "ef" : "classic") + "\",\n"
                      "  \"tourDone\": " + (p.tourDone ? "true" : "false") + ",\n"
                      "  \"floatEnabled\": " + (p.floatEnabled ? "true" : "false") + ",\n"
                      "  " + pos + "\n}\n";
    WriteFileUtf8(RuntimeDirW() + L"\\prefs.json", txt);
}