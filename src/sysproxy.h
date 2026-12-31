#pragma once
#include "common.h"

struct SysProxy {
    bool enable = false;
    std::string server;
    std::string overrideRule;
    bool ok = false;
};
struct GitProxy {
    std::string http, https;
    bool ready = false;
};

SysProxy ReadSystemProxy();
void NotifyProxyChanged();
bool EnableSystemProxy();
bool DisableSystemProxy();
bool ForceClearSystemProxy();

void InitGitProxyAsync();
GitProxy GetGitProxy();
bool EnableGitProxy();
bool DisableGitProxy();
bool RefreshGitProxyNow(); // 同步刷新（测试用）

bool CheckProxyAlive();
void RecoverStale();
bool RestoreNetworkNow();

bool GetAutostart();
bool SetAutostart(bool enabled);

// 网络急救命令行（--restore / --check）
int RunRestoreCli(bool checkOnly);

// 崩溃兜底：仅同步清空系统代理，保证不因指向已停端口而断网
void EmergencyClearOnCrash();