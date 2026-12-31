#pragma once
#include <winsock2.h>
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include "app.h"
#include "common.h"
#include <map>
#include <vector>
#include <string>

constexpr UINT WM_APP_WAKE = WM_APP + 1;

struct Clr { float r, g, b, a; };

class Ui {
public:
    static Ui& Get();
    bool create(HINSTANCE hInst, bool isAutostart);
    void onTimer();
    LRESULT handleMessage(HWND h, UINT msg, WPARAM wp, LPARAM lp);
    void showWindow();
    void toggleMainWindow();
    void hideToTray();
    HWND hwnd() const { return hwnd_; }

private:
    Ui() = default;
    struct Pal {
        bool ef = false;
        Clr bg, card, card2, border, borderSoft, text, text2, text3;
        Clr primary, primaryDark, primarySoft, success, successSoft, warn, warnSoft, danger, dangerSoft;
        Clr codeBg, hoverBg;
        float radius = 14;
    };
    enum class Hid {
        None, Block, Skin, Guide, Restore, HideTray, Recheck, Toggle, RefreshNodes, Filter, Node, Tab, Resource,
        Help, GitToggle, Autostart, TourNext, TourPrev, TourSkip, TourClose, TourDot, TourBackdrop, FloatToggle
    };
    struct Hit {
        D2D1_RECT_F rect;
        Hid id = Hid::None;
        std::string data;
        int idx = -1;
        bool hasClip = false;
        D2D1_RECT_F clip{};
    };
    struct NodeItem {
        std::string host, ip, reason, cat;
        int ms = -1, kbps = 0;
        bool ok = false;
        int64_t age = 0;
    };

    static LRESULT CALLBACK WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp);

    // device
    bool initGraphics();
    bool ensureTarget();
    void discardBrushes();
    void onSize();
    void onDpi(UINT newDpi, const RECT* suggested);
    void draw();
    ID2D1SolidColorBrush* Brush(Clr c);
    IDWriteTextFormat* Format(float size, int weight, DWRITE_TEXT_ALIGNMENT align, bool wrap);
    static Pal MakePal(bool ef);
    const Pal& pal() const { return pal_; }

    // primitives
    void FillRect(D2D1_RECT_F r, Clr c);
    void FillRound(D2D1_RECT_F r, float rad, Clr c);
    void StrokeRound(D2D1_RECT_F r, float rad, Clr c, float w);
    void RoundRectBg(D2D1_RECT_F r, float rad, Clr fill, Clr border, float bw);
    void Line(float x1, float y1, float x2, float y2, Clr c, float w = 1.0f);
    void Circle(float cx, float cy, float rad, Clr c);
    void Text(const std::string& s, D2D1_RECT_F r, float size, int weight, Clr c,
              DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING, bool wrap = true);
    float MeasureText(const std::string& s, float width, float size, int weight, bool wrap = true);
    float TextWidth(const std::string& s, float size, int weight);
    void PushClip(D2D1_RECT_F r);
    void PopClip();
    void Card(D2D1_RECT_F r, float rad, Clr fill, Clr border, float bw);
    void ShadowRound(D2D1_RECT_F r, float rad);
    void FillBolt(float cx, float cy, float size, Clr c);

    // hits
    void AddHit(D2D1_RECT_F r, Hid id, const std::string& data = "", int idx = -1);
    void AddHitClipped(D2D1_RECT_F r, D2D1_RECT_F clip, Hid id, const std::string& data = "", int idx = -1);
    Hit* hitAt(float x, float y);
    void invoke(const Hit& h);
    void toast(const std::string& msg, int ms = 2600);
    void copyText(const std::string& text);
    void refreshStatus();

    // sections
    void drawTopbar(float w, float h, const AppStatus& s);
    float drawConsole(float x, float w, float y, const AppStatus& s);
    float drawStatbar(float x, float w, float y, const AppStatus& s);
    float drawNodes(float x, float w, float y, const AppStatus& s);
    float drawResources(float x, float w, float y, const AppStatus& s);
    float drawHelp(float x, float w, float y, const AppStatus& s);
    float drawFooter(float x, float w, float y);
    void drawScrollbar(float w, float h);
    void drawTour(float w, float h);
    void drawToast(float w, float h);
    void drawMiniVisual(int step, D2D1_RECT_F r);
    void drawMiniNode(float x, float y, float w, const std::string& name, const std::string& sub, const std::string& lat, bool good);
    void drawMiniSwitchRow(float x, float y, float w, const std::string& name, const std::string& sub, bool on);
    void drawMiniStepBox(float x, float y, float w, const std::string& label);
    void drawTourDotsAt(float x, float y);
    bool Button(D2D1_RECT_F r, const std::string& label, int style, Hid id, bool disabled = false,
                const std::string& data = "", int idx = -1);
    void drawSwitch(float x, float y, bool on, float scale = 1.0f);
    void drawHelpInlineIcon();

    // tour
    void openTour();
    void closeTour();
    void tourNext();
    void tourPrev();
    void drawTourDots(float x, float y);

    // tray
    bool addTray();
    void removeTray();
    void updateTrayTip(bool force = false);
    void trayNotify(const std::wstring& title, const std::wstring& text);
    void showTrayMenu();
    void trayRescue();

    // floating ball (v1.7.1 parity: desktop floating ball)
    static LRESULT CALLBACK FloatWndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT handleFloatMessage(HWND h, UINT msg, WPARAM wp, LPARAM lp);
    bool createFloat();
    void destroyFloat();
    void setFloatEnabled(bool on);
    void updateFloatState(bool force = false);
    void drawFloat();
    void showFloatMenu();
    void saveFloatPosition();
    void clampFloatPos(int x, int y, int* ox, int* oy) const;

    // message handlers
    void onMouseMove(float x, float y);
    void onLButtonDown(float x, float y);
    void onLButtonUp(float x, float y);
    void onWheel(int delta);
    void onKeyDown(WPARAM vk);

    HINSTANCE hInst_ = nullptr;
    HWND hwnd_ = nullptr;
    HICON hIconBig_ = nullptr, hIconSmall_ = nullptr;
    bool trayAdded_ = false;
    bool trayTipShown_ = false;
    std::string trayTip_;
    UINT taskbarMsg_ = 0;

    // desktop floating ball
    HWND floatHwnd_ = nullptr;
    UINT floatDpi_ = 96;
    bool floatPressing_ = false;
    bool floatDragging_ = false;
    bool floatHover_ = false;
    bool floatCursorTracked_ = false;
    POINT floatDragCursor_{};
    RECT floatDragRect_{};
    std::string floatState_;
    std::string floatSkin_;

    ID2D1Factory* d2d_ = nullptr;
    IDWriteFactory* dw_ = nullptr;
    ID2D1HwndRenderTarget* rt_ = nullptr;
    UINT dpi_ = 96;
    std::map<uint32_t, ID2D1SolidColorBrush*> brushes_;
    std::map<uint32_t, IDWriteTextFormat*> formats_;

    Pal pal_;
    AppStatus st_;
    Prefs prefs_;
    std::vector<Hit> hits_;
    std::vector<NodeItem> nodeShown_;
    Hid hoverId_ = Hid::None;
    std::string hoverData_;
    int hoverIdx_ = -1;
    Hid pressId_ = Hid::None;
    std::string pressData_;
    int pressIdx_ = -1;

    float scrollY_ = 0, maxScroll_ = 0, contentH_ = 0, viewH_ = 0;
    D2D1_RECT_F activeClip_{};
    bool activeClipValid_ = false;
    float nodeScrollY_ = 0, nodeMaxScroll_ = 0, nodeBodyH_ = 0;
    D2D1_RECT_F nodeBodyRect_{};
    bool nodeBodyValid_ = false;
    float resAnim_ = 0;

    std::string nodeFilter_ = "all";
    std::string resTab_ = "open";
    bool helpOpen_[6] = {false, false, false, false, false, false};

    bool busy_ = false;
    bool manualTestPending_ = false;
    bool refreshPending_ = false;

    bool tourOpen_ = false;
    int tourStep_ = 0;
    bool tourAutoChecked_ = false;
    uint64_t tourAutoAt_ = 0;

    std::string toastText_;
    uint64_t toastUntil_ = 0;
    bool cursorTracked_ = false;
    bool firstPaintDone_ = false;
    float lastW_ = 0, lastH_ = 0;
};