#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <string>
#include <vector>
#include <map>
#include <unordered_map>
#include <mutex>
#include <atomic>
#include <functional>
#include <cstdint>
#include <cstdio>
#include <cstdarg>

// ---------------- 字符串 ----------------
std::wstring W(const std::string& s);
std::string U(const std::wstring& s);
std::string Fmt(const char* fmt, ...);
std::string ToLower(std::string s);
std::string Trim(const std::string& s);
bool StartsWith(const std::string& s, const std::string& p);
bool EndsWith(const std::string& s, const std::string& p);
bool Contains(const std::string& s, const std::string& p);
bool IEquals(const std::string& a, const std::string& b);
std::string UrlEncode(const std::string& s);
std::string StripTrailingDot(std::string host);

// ---------------- 时间 ----------------
int64_t NowMs();     // 单调时钟（毫秒，用于耗时）
int64_t UnixMs();    // 墙钟（毫秒时间戳）

// ---------------- 路径 / 运行时 ----------------
const std::string& RuntimeDir();
std::wstring RuntimeDirW();
std::wstring ExePathW();
std::wstring ExeDirW();
bool FileExists(const std::wstring& path);
bool EnsureDir(const std::wstring& path);
bool ReadFileUtf8(const std::wstring& path, std::string* out);
bool WriteFileUtf8(const std::wstring& path, const std::string& data);

// ---------------- 日志 ----------------
void LogInit();
void Log(const char* fmt, ...);
void RestoreLog(const std::string& line);

// ---------------- 简易 JSON ----------------
struct Json {
    enum Type { Null, Bool, Num, Str, Arr, Obj };
    Type type = Null;
    bool b = false;
    double n = 0;
    std::string s;
    std::vector<Json> arr;
    std::map<std::string, Json> obj;
    static bool Parse(const std::string& text, Json* out);
    const Json* get(const std::string& key) const;
    std::string str(const std::string& key, const std::string& def = "") const;
    bool boolean(const std::string& key, bool def = false) const;
};
std::string JsonEscape(const std::string& s);

// ---------------- 偏好（皮肤 / 引导 / 桌面悬浮球） ----------------
struct Prefs {
    bool ef = false;       // false = 原版, true = 仿终末地风格
    bool tourDone = false;
    bool floatEnabled = true; // 桌面悬浮球默认开启
    bool hasFloatPos = false; // 是否保存过悬浮球位置
    int floatX = 0, floatY = 0; // 物理像素坐标
};
Prefs LoadPrefs();
void SavePrefs(const Prefs& p);
