#include <winsock2.h>
#include <windows.h>
#include <shellapi.h>
#include <string>
#include "ui.h"
#include "app.h"
#include "sysproxy.h"
#include "net.h"
#include "common.h"

static LONG WINAPI CrashFilter(EXCEPTION_POINTERS*) {
    EmergencyClearOnCrash();
    return EXCEPTION_CONTINUE_SEARCH;
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int) {
    NetInit();
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool autostart = false, restore = false, check = false;
    for (int i = 1; argv && i < argc; i++) {
        std::wstring a = argv[i];
        if (a == L"--autostart") autostart = true;
        else if (a == L"--restore") restore = true;
        else if (a == L"--check") check = true;
    }
    if (argv) LocalFree(argv);

    if (restore || check) {
        int code = RunRestoreCli(check);
        NetShutdown();
        return code;
    }

    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\GitHubAcceleratorNative_SingleInstance_v2");
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND h = FindWindowW(L"GitHubAcceleratorNativeMainWnd", nullptr);
        if (h) PostMessageW(h, WM_APP_WAKE, 0, 0);
        if (mutex) CloseHandle(mutex);
        NetShutdown();
        return 0;
    }

    LogInit();
    SetUnhandledExceptionFilter(CrashFilter);

    App::Get().startup();
    if (!Ui::Get().create(hInstance, autostart)) {
        App::Get().shutdown("UI_CREATE_FAILED");
        if (mutex) { ReleaseMutex(mutex); CloseHandle(mutex); }
        NetShutdown();
        return 1;
    }

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    App::Get().shutdown("EXIT");
    if (mutex) { ReleaseMutex(mutex); CloseHandle(mutex); }
    NetShutdown();
    return (int)msg.wParam;
}
