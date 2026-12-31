#include "ui.h"
#include "ui_data.h"
#include "config.h"
#include "net.h"
#include <algorithm>
#include <cmath>
#include <windowsx.h>
#include <shellapi.h>

#define ID_TRAY_ICON 1
#define WM_APP_TRAY (WM_APP + 2)
#define ID_TRAY_STATUS 1001
#define ID_TRAY_SHOW 1002
#define ID_TRAY_RESCUE 1003
#define ID_TRAY_QUIT 1004
#define ID_TRAY_FLOAT 1005
#define ID_FLOAT_SHOW 1101
#define ID_FLOAT_HIDE 1102
#define ID_FLOAT_QUIT 1103
#define TIMER_ID 1

using namespace uid;

static const wchar_t* kClassName = L"GitHubAcceleratorNativeMainWnd";
static const wchar_t* kFloatClassName = L"GitHubAcceleratorNativeFloatWnd";
static const float kTopH = 56.f;

static Clr Mk(uint32_t rgb, float a = 1.0f) {
    D2D1_COLOR_F c = D2D1::ColorF(rgb, a);
    return Clr{c.r, c.g, c.b, c.a};
}
static Clr Mix(Clr a, Clr b, float t) {
    return Clr{a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t};
}
static Clr WithA(Clr c, float a) { c.a = a; return c; }
static uint32_t ColorKey(Clr c) {
    auto q = [](float v) -> uint32_t { int i = (int)(v * 255.0f + 0.5f); if (i < 0) i = 0; if (i > 255) i = 255; return (uint32_t)i; };
    return (q(c.r) << 24) | (q(c.g) << 16) | (q(c.b) << 8) | q(c.a);
}
static std::string SpeedText(int kbps) {
    if (kbps <= 0) return "";
    if (kbps >= 1024) {
        char buf[64];
        snprintf(buf, sizeof(buf), "%.1f MB/s", kbps / 1024.0);
        return buf;
    }
    return Fmt("%d KB/s", kbps);
}

static void MakeRect(D2D1_RECT_F& r, float l, float t, float rr, float b) {
    r.left = l; r.top = t; r.right = rr; r.bottom = b;
}

static const char* FloatStateOf(const AppStatus& s) {
    if (!s.proxyRunning) return "off";
    if (s.testRunning) return "testing";
    if (!s.sysPointsToUs) return "paused";
    // 主界面自检判定「连接异常 / 未连通」时，悬浮球必须同步成红色异常态，
    // 不能因为系统代理仍指向本机就继续显示绿色「加速中」。
    if (s.hasResult && !s.test.ok) return "bad";
    return "on";
}
static const char* FloatStateLabel(const std::string& st) {
    if (st == "on") return "加速中";
    if (st == "testing") return "检测中";
    if (st == "paused") return "已暂停";
    if (st == "bad") return "连接异常";
    return "未连接";
}

Ui& Ui::Get() {
    static Ui inst;
    return inst;
}

Ui::Pal Ui::MakePal(bool ef) {
    Pal p;
    p.ef = ef;
    if (!ef) {
        p.bg = Mk(0xf4f7fb); p.card = Mk(0xffffff); p.card2 = Mk(0xfbfcfe);
        p.border = Mk(0xe4e9f2); p.borderSoft = Mk(0xf0f3f8);
        p.text = Mk(0x0f172a); p.text2 = Mk(0x55627a); p.text3 = Mk(0x8b97ab);
        p.primary = Mk(0x2563eb); p.primaryDark = Mk(0x1d4ed8); p.primarySoft = Mk(0xeff5ff);
        p.success = Mk(0x16a34a); p.successSoft = Mk(0xeefaf2);
        p.warn = Mk(0xd97706); p.warnSoft = Mk(0xfff8eb);
        p.danger = Mk(0xdc2626); p.dangerSoft = Mk(0xfef2f2);
        p.codeBg = Mk(0xf1f4f8); p.hoverBg = Mk(0xf8fafd);
        p.radius = 14;
    } else {
        p.bg = Mk(0xF4F4F2); p.card = Mk(0xFFFFFF); p.card2 = Mk(0xFFFFFF);
        p.border = Mk(0x161616); p.borderSoft = Mk(0xD9D9D6);
        p.text = Mk(0x161616); p.text2 = Mk(0x3D3D3D); p.text3 = Mk(0x6E6E6E);
        p.primary = Mk(0x161616); p.primaryDark = Mk(0x000000); p.primarySoft = Mk(0xFFFA00);
        p.success = Mk(0x15803d); p.successSoft = Mk(0xeaf7ee);
        p.warn = Mk(0xb45309); p.warnSoft = Mk(0xfff6e0);
        p.danger = Mk(0xc81e1e); p.dangerSoft = Mk(0xfdeeee);
        p.codeBg = Mk(0xE7E7E3); p.hoverBg = Mk(0xF1F1EE);
        p.radius = 2;
    }
    return p;
}

// ---------------------------------------------------------------- device & primitives

bool Ui::initGraphics() {
    if (!d2d_) {
        if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), nullptr, (void**)&d2d_))) return false;
    }
    if (!dw_) {
        if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown**)&dw_))) return false;
    }
    return true;
}

void Ui::discardBrushes() {
    for (auto& kv : brushes_) if (kv.second) kv.second->Release();
    brushes_.clear();
    if (rt_) { rt_->Release(); rt_ = nullptr; }
}

bool Ui::ensureTarget() {
    if (!initGraphics()) return false;
    if (rt_) return true;
    RECT rc;
    if (!GetClientRect(hwnd_, &rc)) return false;
    UINT pw = (UINT)std::max(1L, rc.right - rc.left);
    UINT ph = (UINT)std::max(1L, rc.bottom - rc.top);
    D2D1_RENDER_TARGET_PROPERTIES rp = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
        (float)dpi_, (float)dpi_, D2D1_RENDER_TARGET_USAGE_NONE, D2D1_FEATURE_LEVEL_DEFAULT);
    D2D1_HWND_RENDER_TARGET_PROPERTIES hp = D2D1::HwndRenderTargetProperties(hwnd_, D2D1::SizeU(pw, ph), D2D1_PRESENT_OPTIONS_NONE);
    if (FAILED(d2d_->CreateHwndRenderTarget(&rp, &hp, &rt_))) {
        rt_ = nullptr;
        return false;
    }
    return true;
}

void Ui::onSize() {
    if (!rt_) return;
    RECT rc;
    GetClientRect(hwnd_, &rc);
    UINT pw = (UINT)std::max(1L, rc.right - rc.left);
    UINT ph = (UINT)std::max(1L, rc.bottom - rc.top);
    rt_->Resize(D2D1::SizeU(pw, ph));
    // clamp scroll later during draw
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void Ui::onDpi(UINT newDpi, const RECT* suggested) {
    dpi_ = newDpi ? newDpi : 96;
    discardBrushes();
    if (suggested) {
        SetWindowPos(hwnd_, nullptr, suggested->left, suggested->top,
                     suggested->right - suggested->left, suggested->bottom - suggested->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
    }
    onSize();
}

ID2D1SolidColorBrush* Ui::Brush(Clr c) {
    if (!rt_) return nullptr;
    uint32_t key = ColorKey(c);
    auto it = brushes_.find(key);
    if (it != brushes_.end()) return it->second;
    D2D1_COLOR_F fc = D2D1::ColorF(c.r, c.g, c.b, c.a);
    ID2D1SolidColorBrush* b = nullptr;
    if (FAILED(rt_->CreateSolidColorBrush(fc, &b))) return nullptr;
    brushes_[key] = b;
    return b;
}

IDWriteTextFormat* Ui::Format(float size, int weight, DWRITE_TEXT_ALIGNMENT align, bool wrap) {
    uint32_t key = ((uint32_t)(int)(size * 10.0f + 0.5f) << 16) | ((uint32_t)(weight & 0x3FF) << 4) |
                   ((uint32_t)align << 1) | (wrap ? 1u : 0u);
    auto it = formats_.find(key);
    if (it != formats_.end()) return it->second;
    IDWriteTextFormat* f = nullptr;
    HRESULT hr = dw_->CreateTextFormat(L"Microsoft YaHei UI", nullptr, (DWRITE_FONT_WEIGHT)weight,
                                       DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"zh-CN", &f);
    if (FAILED(hr) || !f) {
        hr = dw_->CreateTextFormat(L"Microsoft YaHei", nullptr, (DWRITE_FONT_WEIGHT)weight,
                                   DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"zh-CN", &f);
        if (FAILED(hr) || !f) return nullptr;
    }
    f->SetTextAlignment(align);
    f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    f->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
    formats_[key] = f;
    return f;
}

void Ui::FillRect(D2D1_RECT_F r, Clr c) {
    if (!rt_) return;
    ID2D1SolidColorBrush* b = Brush(c);
    if (b) rt_->FillRectangle(r, b);
}
void Ui::FillRound(D2D1_RECT_F r, float rad, Clr c) {
    if (!rt_) return;
    ID2D1SolidColorBrush* b = Brush(c);
    if (!b) return;
    if (rad <= 0.01f) { rt_->FillRectangle(r, b); return; }
    float mw = (r.right - r.left) * 0.5f, mh = (r.bottom - r.top) * 0.5f;
    float rr = std::min(rad, std::min(mw, mh));
    rt_->FillRoundedRectangle(D2D1::RoundedRect(r, rr, rr), b);
}
void Ui::StrokeRound(D2D1_RECT_F r, float rad, Clr c, float w) {
    if (!rt_) return;
    ID2D1SolidColorBrush* b = Brush(c);
    if (!b) return;
    if (rad <= 0.01f) { rt_->DrawRectangle(r, b, w); return; }
    float mw = (r.right - r.left) * 0.5f, mh = (r.bottom - r.top) * 0.5f;
    float rr = std::min(rad, std::min(mw, mh));
    rt_->DrawRoundedRectangle(D2D1::RoundedRect(r, rr, rr), b, w);
}
void Ui::RoundRectBg(D2D1_RECT_F r, float rad, Clr fill, Clr border, float bw) {
    if (fill.a > 0.001f) FillRound(r, rad, fill);
    if (bw > 0.01f && border.a > 0.001f) {
        D2D1_RECT_F rr = r;
        rr.left += bw * 0.5f; rr.top += bw * 0.5f; rr.right -= bw * 0.5f; rr.bottom -= bw * 0.5f;
        StrokeRound(rr, std::max(0.0f, rad - bw * 0.5f), border, bw);
    }
}
void Ui::Line(float x1, float y1, float x2, float y2, Clr c, float w) {
    if (!rt_) return;
    ID2D1SolidColorBrush* b = Brush(c);
    if (b) rt_->DrawLine(D2D1::Point2F(x1, y1), D2D1::Point2F(x2, y2), b, w);
}
void Ui::Circle(float cx, float cy, float rad, Clr c) {
    if (!rt_) return;
    ID2D1SolidColorBrush* b = Brush(c);
    if (b) rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rad, rad), b);
}
void Ui::Text(const std::string& s, D2D1_RECT_F r, float size, int weight, Clr c, DWRITE_TEXT_ALIGNMENT align, bool wrap) {
    if (!rt_ || s.empty()) return;
    IDWriteTextFormat* f = Format(size, weight, align, wrap);
    if (!f) return;
    ID2D1SolidColorBrush* b = Brush(c);
    if (!b) return;
    std::wstring ws = W(s);
    rt_->DrawTextW(ws.c_str(), (UINT32)ws.size(), f, r, b, D2D1_DRAW_TEXT_OPTIONS_CLIP, DWRITE_MEASURING_MODE_NATURAL);
}
float Ui::MeasureText(const std::string& s, float width, float size, int weight, bool wrap) {
    if (s.empty() || !dw_) return 0;
    IDWriteTextFormat* f = Format(size, weight, DWRITE_TEXT_ALIGNMENT_LEADING, wrap);
    if (!f) return 0;
    IDWriteTextLayout* layout = nullptr;
    std::wstring ws = W(s);
    if (FAILED(dw_->CreateTextLayout(ws.c_str(), (UINT32)ws.size(), f, std::max(1.0f, width), 10000.0f, &layout)) || !layout) return 0;
    DWRITE_TEXT_METRICS tm{};
    layout->GetMetrics(&tm);
    layout->Release();
    return tm.height;
}
float Ui::TextWidth(const std::string& s, float size, int weight) {
    if (s.empty() || !dw_) return 0;
    IDWriteTextFormat* f = Format(size, weight, DWRITE_TEXT_ALIGNMENT_LEADING, false);
    if (!f) return 0;
    IDWriteTextLayout* layout = nullptr;
    std::wstring ws = W(s);
    if (FAILED(dw_->CreateTextLayout(ws.c_str(), (UINT32)ws.size(), f, 4096.0f, 1000.0f, &layout)) || !layout) return 0;
    DWRITE_TEXT_METRICS tm{};
    layout->GetMetrics(&tm);
    layout->Release();
    return tm.widthIncludingTrailingWhitespace;
}
void Ui::PushClip(D2D1_RECT_F r) {
    if (rt_) rt_->PushAxisAlignedClip(r, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
}
void Ui::PopClip() {
    if (rt_) rt_->PopAxisAlignedClip();
}
void Ui::ShadowRound(D2D1_RECT_F r, float rad) {
    if (pal_.ef) {
        D2D1_RECT_F s{r.left + 4, r.top + 4, r.right + 4, r.bottom + 4};
        FillRound(s, rad, Mk(0x161616));
    } else {
        D2D1_RECT_F s1{r.left + 1, r.top + 5, r.right - 1, r.bottom + 5};
        FillRound(s1, rad + 2, Mk(0x0f172a, 0.035f));
        D2D1_RECT_F s2{r.left + 2, r.top + 2, r.right - 2, r.bottom + 2};
        FillRound(s2, rad, Mk(0x0f172a, 0.03f));
    }
}
void Ui::Card(D2D1_RECT_F r, float rad, Clr fill, Clr border, float bw) {
    ShadowRound(r, rad);
    RoundRectBg(r, rad, fill, border, bw);
}
void Ui::FillBolt(float cx, float cy, float size, Clr c) {
    if (!rt_ || !d2d_) return;
    static const float pts[6][2] = {{19, 5}, {8.5f, 18}, {15, 18}, {13, 27}, {23.5f, 13.5f}, {17, 13.5f}};
    float s = size / 24.0f;
    D2D1_POINT_2F p[6];
    for (int i = 0; i < 6; i++) {
        p[i].x = cx + (pts[i][0] - 15.5f) * s;
        p[i].y = cy + (pts[i][1] - 16.0f) * s;
    }
    ID2D1PathGeometry* g = nullptr;
    if (FAILED(d2d_->CreatePathGeometry(&g)) || !g) return;
    ID2D1GeometrySink* sink = nullptr;
    if (FAILED(g->Open(&sink)) || !sink) { g->Release(); return; }
    sink->BeginFigure(p[0], D2D1_FIGURE_BEGIN_FILLED);
    sink->AddLines(&p[1], 5);
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    sink->Close();
    sink->Release();
    ID2D1SolidColorBrush* b = Brush(c);
    if (b) rt_->FillGeometry(g, b);
    g->Release();
}

// ---------------------------------------------------------------- hits & actions

void Ui::AddHit(D2D1_RECT_F r, Hid id, const std::string& data, int idx) {
    Hit h;
    h.rect = r; h.id = id; h.data = data; h.idx = idx;
    if (activeClipValid_) { h.hasClip = true; h.clip = activeClip_; }
    hits_.push_back(h);
}
void Ui::AddHitClipped(D2D1_RECT_F r, D2D1_RECT_F clip, Hid id, const std::string& data, int idx) {
    Hit h;
    h.rect = r; h.id = id; h.data = data; h.idx = idx;
    h.hasClip = true; h.clip = clip;
    if (activeClipValid_) {
        h.clip.left = std::max(h.clip.left, activeClip_.left);
        h.clip.top = std::max(h.clip.top, activeClip_.top);
        h.clip.right = std::min(h.clip.right, activeClip_.right);
        h.clip.bottom = std::min(h.clip.bottom, activeClip_.bottom);
    }
    hits_.push_back(h);
}
Ui::Hit* Ui::hitAt(float x, float y) {
    for (auto it = hits_.rbegin(); it != hits_.rend(); ++it) {
        Hit& h = *it;
        if (x < h.rect.left || x > h.rect.right || y < h.rect.top || y > h.rect.bottom) continue;
        if (h.hasClip) {
            if (x < h.clip.left || x > h.clip.right || y < h.clip.top || y > h.clip.bottom) continue;
        }
        return &h;
    }
    return nullptr;
}

void Ui::toast(const std::string& msg, int ms) {
    toastText_ = msg;
    toastUntil_ = GetTickCount64() + (uint64_t)std::max(500, ms);
    if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
}

void Ui::copyText(const std::string& text) {
    if (!OpenClipboard(hwnd_)) return;
    EmptyClipboard();
    std::wstring ws = W(text);
    size_t bytes = (ws.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (mem) {
        void* p = GlobalLock(mem);
        if (p) {
            memcpy(p, ws.c_str(), bytes);
            GlobalUnlock(mem);
            SetClipboardData(CF_UNICODETEXT, mem);
        } else {
            GlobalFree(mem);
        }
    }
    CloseClipboard();
}

void Ui::refreshStatus() {
    st_ = App::Get().status();
    updateTrayTip();
    if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
    updateFloatState();
}

void Ui::invoke(const Hit& h) {
    const Pal& P = pal_;
    (void)P;
    switch (h.id) {
    case Hid::Skin:
        prefs_.ef = !prefs_.ef;
        pal_ = MakePal(prefs_.ef);
        SavePrefs(prefs_);
        toast(prefs_.ef ? "已切换：仿终末地风格" : "已切换：原版风格", 1800);
        refreshStatus();
        break;
    case Hid::FloatToggle:
        setFloatEnabled(!prefs_.floatEnabled);
        toast(prefs_.floatEnabled ? "已显示桌面悬浮球" : "已隐藏桌面悬浮球，可在顶栏或托盘重新开启", 2200);
        break;
    case Hid::Guide:
        openTour();
        break;
    case Hid::Restore: {
        int r = MessageBoxW(hwnd_, L"将关闭加速并清除系统代理设置，恢复普通上网。\n\n确定继续吗？", L"网络急救",
                            MB_OKCANCEL | MB_ICONWARNING | MB_DEFBUTTON2);
        if (r == IDOK) {
            App::Get().restoreNetwork();
            refreshStatus();
            toast("已清除代理残留，请重新打开网页试试", 3200);
        }
        break;
    }
    case Hid::HideTray:
        hideToTray();
        break;
    case Hid::Recheck:
        if (!st_.testRunning) {
            App::Get().startSelfTest("manual");
            manualTestPending_ = true;
            refreshStatus();
        }
        break;
    case Hid::Toggle: {
        if (busy_) break;
        busy_ = true;
        bool accelOn = st_.proxyRunning && st_.sysPointsToUs;
        if (accelOn) {
            App::Get().sysProxyOff();
            App::Get().gitProxyOff();
            busy_ = false;
            refreshStatus();
            toast("加速已关闭，系统代理已还原");
        } else {
            bool ok = App::Get().sysProxyOn();
            if (ok) {
                App::Get().gitProxyOn();
                busy_ = false;
                refreshStatus();
                toast("加速已开启；需要复测连通性请点右上角「重新检测」", 3600);
            } else {
                busy_ = false;
                refreshStatus();
                toast("操作失败：本地代理未运行", 3200);
            }
        }
        break;
    }
    case Hid::RefreshNodes:
        if (!st_.refreshRunning) {
            App::Get().refreshAllNodes();
            refreshStatus();
            refreshPending_ = true;
        }
        break;
    case Hid::Filter:
        if (nodeFilter_ != h.data) {
            nodeFilter_ = h.data;
            nodeScrollY_ = 0;
            refreshStatus();
        }
        break;
    case Hid::Node:
        copyText(h.data);
        toast("已复制 " + h.data, 1800);
        break;
    case Hid::Tab:
        if (resTab_ != h.data) {
            resTab_ = h.data;
            refreshStatus();
        }
        break;
    case Hid::Resource:
        App::Get().openResource(h.data);
        break;
    case Hid::Help:
        if (h.idx >= 0 && h.idx < 6) {
            helpOpen_[h.idx] = !helpOpen_[h.idx];
            refreshStatus();
        }
        break;
    case Hid::GitToggle: {
        bool want = !st_.gitPointsToUs;
        bool ok = App::Get().gitToggle(want);
        refreshStatus();
        if (!ok) {
            toast("操作失败：设置失败", 3200);
        } else {
            toast(want ? "Git 代理已配置，git clone 将走加速" : "Git 代理已移除", 2600);
        }
        break;
    }
    case Hid::Autostart: {
        bool want = !st_.autostart;
        App::Get().toggleAutostart(want);
        refreshStatus();
        toast(want ? "已开启开机自启" : "已关闭开机自启", 2200);
        break;
    }
    case Hid::TourNext:
        tourNext();
        break;
    case Hid::TourPrev:
        tourPrev();
        break;
    case Hid::TourSkip:
    case Hid::TourClose:
    case Hid::TourBackdrop:
        closeTour();
        break;
    case Hid::TourDot:
        if (h.idx >= 0 && h.idx < 5) {
            tourStep_ = h.idx;
            refreshStatus();
        }
        break;
    default:
        break;
    }
}

// ---------------------------------------------------------------- shared widgets

bool Ui::Button(D2D1_RECT_F r, const std::string& label, int style, Hid id, bool disabled, const std::string& data, int idx) {
    const Pal& P = pal_;
    bool hover = !disabled && hoverId_ == id && hoverData_ == data && hoverIdx_ == idx;
    float rad = P.ef ? 2.0f : 8.0f;
    if (style == 5) {
        // plain text link
        Text(label, r, 12.2f, hover ? 600 : 500, hover ? P.text : P.text3, DWRITE_TEXT_ALIGNMENT_CENTER, false);
        if (!disabled) AddHit(r, id, data, idx); else { Hit b; b.rect = r; b.id = Hid::Block; if (activeClipValid_) { b.hasClip = true; b.clip = activeClip_; } hits_.push_back(b); }
        return hover;
    }
    Clr fill = P.card, border = P.border, text = P.text2;
    float bw = 1.0f;
    bool shadow = false;
    bool primaryCta = false, whiteText = false;
    if (style == 0) { // ghost
        if (P.ef) {
            fill = hover ? P.primarySoft : P.card; border = P.border; text = P.text; bw = 1.5f; shadow = true;
        } else {
            fill = hover ? P.hoverBg : P.card; border = hover ? Mk(0xc9d6ea) : P.border; text = P.text2; bw = 1.0f;
        }
    } else if (style == 1) { // CTA
        if (P.ef) {
            fill = hover ? Mk(0xfff066) : P.primarySoft; border = P.border; text = P.text; bw = 2.0f; shadow = true;
        } else {
            fill = hover ? P.primaryDark : P.primary; border = Mk(0, 0); text = Mk(0xffffff); bw = 0; shadow = true; primaryCta = true; whiteText = true;
        }
    } else if (style == 2) { // danger CTA
        if (P.ef) {
            fill = hover ? P.dangerSoft : P.card; border = P.border; text = P.danger; bw = 2.0f; shadow = true;
        } else {
            fill = hover ? Mk(0xfef2f2) : Mk(0xfffafa); border = hover ? Mk(0xe3a8a8) : Mk(0xefd4d4); text = Mk(0xa33a3a); bw = 1.0f;
        }
    } else if (style == 3) { // rescue amber
        if (P.ef) {
            fill = hover ? P.primarySoft : P.card; border = P.border; text = P.text; bw = 1.5f; shadow = true;
        } else {
            fill = hover ? Mk(0xfff4e5) : Mk(0xfffaf2); border = hover ? Mk(0xecd2ac) : Mk(0xf0dcc0); text = Mk(0xa16207); bw = 1.0f;
        }
    } else if (style == 4) { // quit / tray
        if (P.ef) {
            fill = hover ? P.primary : P.card; border = P.border; text = hover ? P.primarySoft : P.text; bw = 1.5f; shadow = true;
        } else {
            fill = hover ? P.dangerSoft : P.card; border = hover ? Mk(0xf0c2c2) : P.border; text = hover ? P.danger : P.text2; bw = 1.0f;
        }
    }
    if (shadow) {
        if (P.ef) {
            D2D1_RECT_F s{r.left + 2, r.top + 2, r.right + 2, r.bottom + 2};
            FillRound(s, rad, Mk(0x161616));
        } else if (primaryCta && !disabled) {
            D2D1_RECT_F s{r.left + 1, r.top + 3, r.right + 1, r.bottom + 3};
            FillRound(s, rad, Mk(0x2563eb, 0.18f));
        }
    }
    if (disabled) { fill = WithA(Mix(fill, P.card, 0.35f), 1); }
    RoundRectBg(r, rad, fill, border, bw);
    float fs = P.ef ? 12.5f : 12.3f;
    int wt = P.ef ? 700 : (whiteText ? 600 : 500);
    if (disabled) wt = P.ef ? 700 : 500;
    Text(label, r, fs, wt, disabled ? Mix(text, P.card, 0.45f) : text, DWRITE_TEXT_ALIGNMENT_CENTER, false);
    if (disabled) {
        Hit b; b.rect = r; b.id = Hid::Block;
        if (activeClipValid_) { b.hasClip = true; b.clip = activeClip_; }
        hits_.push_back(b);
    } else {
        AddHit(r, id, data, idx);
    }
    return hover;
}

void Ui::drawSwitch(float x, float y, bool on, float scale) {
    const Pal& P = pal_;
    float w = 42 * scale, h = 24 * scale;
    D2D1_RECT_F r{x, y, x + w, y + h};
    if (P.ef) {
        FillRound(r, 0, on ? P.primarySoft : Mk(0xD9D9D6));
        StrokeRound(r, 0, P.border, 1.5f);
        float ks = 15 * scale;
        float kx = on ? (x + w - ks - 2.5f * scale) : (x + 2.5f * scale);
        float ky = y + 2.5f * scale;
        D2D1_RECT_F k{kx, ky, kx + ks, ky + ks};
        FillRect(k, on ? P.text : P.card);
        StrokeRound(k, 0, P.border, 1.5f);
    } else {
        float rad = h * 0.5f;
        FillRound(r, rad, on ? P.primary : Mk(0xccd4e0));
        float kd = 18 * scale;
        float kx = on ? (x + w - kd - 3 * scale) : (x + 3 * scale);
        float ky = y + (h - kd) * 0.5f;
        D2D1_RECT_F k{kx, ky, kx + kd, ky + kd};
        FillRound(k, kd * 0.5f, Mk(0xffffff));
    }
}

// ---------------------------------------------------------------- topbar

void Ui::drawTopbar(float w, float h, const AppStatus& s) {
    const Pal& P = pal_;
    (void)h;
    activeClipValid_ = true;
    MakeRect(activeClip_, 0, 0, w, kTopH);
    FillRect(D2D1::RectF(0, 0, w, kTopH), P.bg);
    Line(0, kTopH, w, kTopH, P.ef ? P.border : P.border, P.ef ? 2.0f : 1.0f);

    float x0 = std::max(24.0f, (w - 1120.0f) * 0.5f);
    // logo
    D2D1_RECT_F logo{x0, 12, x0 + 32, 44};
    if (P.ef) {
        RoundRectBg(logo, 2, P.text, P.text, 0);
        FillBolt(x0 + 16, 28, 19, P.primarySoft);
    } else {
        FillRound(logo, 9, P.primary);
        FillRound(D2D1::RectF(x0 + 2, 13, x0 + 30, 24), 8, Mix(P.primary, Mk(0xffffff), 0.18f));
        FillRound(D2D1::RectF(x0 + 2, 24, x0 + 30, 43), 8, P.primary);
        FillRound(D2D1::RectF(x0 + 2, 24, x0 + 30, 32), 0, P.primary);
        FillBolt(x0 + 16, 28, 19, Mk(0xffffff));
    }
    Text("网络加速器", D2D1::RectF(x0 + 43, 7, x0 + 43 + 200, 27), 14.5f, P.ef ? 800 : 650, P.text, DWRITE_TEXT_ALIGNMENT_LEADING, false);
    Text("GitHub · 学术文献 · USDA 报告", D2D1::RectF(x0 + 43, 26, x0 + 43 + 240, 44), 11.0f, 400, P.text3, DWRITE_TEXT_ALIGNMENT_LEADING, false);

    // badge
    bool running = s.proxyRunning;
    bool accelOn = running && s.sysPointsToUs;
    bool testing = s.testRunning;
    std::string badgeText = !running ? "代理未运行" : accelOn ? (testing ? "检测中" : "加速已开启") : "加速未开启";
    bool badgeOk = accelOn && !testing;
    float brandW = std::max(TextWidth("网络加速器", 14.5f, P.ef ? 800 : 650), TextWidth("GitHub · 学术文献 · USDA 报告", 11.0f, 400));
    float bx = x0 + 43 + brandW + 12;
    float btw = TextWidth(badgeText, 11.3f, P.ef ? 700 : 600);
    float bw = btw + 26;
    D2D1_RECT_F br{bx, 17, bx + bw, 39};
    if (P.ef) {
        RoundRectBg(br, 2, badgeOk ? P.primarySoft : P.card, P.border, 1.5f);
        Circle(bx + 10, 28, 3.2f, badgeOk ? P.text : P.text3);
        Text(badgeText, D2D1::RectF(bx + 17, 17, bx + bw - 4, 39), 11.3f, 700, badgeOk ? P.text : P.text3, DWRITE_TEXT_ALIGNMENT_LEADING, false);
    } else {
        FillRound(br, 12, badgeOk ? P.successSoft : Mk(0xf1f5f9));
        StrokeRound(D2D1::RectF(br.left + 0.5f, br.top + 0.5f, br.right - 0.5f, br.bottom - 0.5f), 12, badgeOk ? Mk(0xd7efe0) : P.border, 1.0f);
        Circle(bx + 10, 28, 3.2f, badgeOk ? P.success : P.text3);
        Text(badgeText, D2D1::RectF(bx + 17, 17, bx + bw - 4, 39), 11.3f, 600, badgeOk ? Mk(0x15803d) : P.text2, DWRITE_TEXT_ALIGNMENT_LEADING, false);
    }

    // right buttons layout
    struct RBtn { D2D1_RECT_F r; int kind; std::string label; };
    float cur = w - x0;
    float bh = 30, by = 13;
    auto cut = [&](float wd) -> D2D1_RECT_F {
        cur -= wd;
        return D2D1::RectF(cur, by, cur + wd, by + bh);
    };
    // version pill
    std::string ver = "v" + std::string(cfg::APP_VERSION);
    float vw = TextWidth(ver, 10.8f, 600) + 16;
    D2D1_RECT_F rVer = D2D1::RectF(w - x0 - vw, 18, w - x0, 38);
    cur = w - x0 - vw;
    cur -= 8;
    std::string quitLabel = "收进托盘";
    float wQuit = TextWidth(quitLabel, 12.0f, 500) + 22;
    D2D1_RECT_F rQuit = cut(wQuit);
    cur -= 7;
    float wRescue = TextWidth("网络急救", 12.0f, 500) + 22;
    D2D1_RECT_F rRescue = cut(wRescue);
    cur -= 7;
    std::string guideLabel = "引导";
    float wGuide = 18 + 6 + TextWidth(guideLabel, 12.0f, 500) + 20;
    D2D1_RECT_F rGuide = cut(wGuide);
    cur -= 7;
    std::string skinLabel = prefs_.ef ? "风格 · 仿终末地" : "风格 · 原版";
    float wSkin = 14 + 7 + TextWidth(skinLabel, 12.0f, 500) + 22;
    D2D1_RECT_F rSkin = cut(wSkin);
    cur -= 7;
    std::string floatLabel = prefs_.floatEnabled ? "隐藏悬浮球" : "显示悬浮球";
    float wFloat = TextWidth(floatLabel, 12.0f, 500) + 22;
    D2D1_RECT_F rFloat = cut(wFloat);

    // version
    if (P.ef) {
        RoundRectBg(rVer, 2, P.primarySoft, P.border, 1.5f);
        Text(ver, rVer, 10.8f, 700, P.text, DWRITE_TEXT_ALIGNMENT_CENTER, false);
    } else {
        FillRound(rVer, 10, Mk(0xffffff));
        StrokeRound(D2D1::RectF(rVer.left + 0.5f, rVer.top + 0.5f, rVer.right - 0.5f, rVer.bottom - 0.5f), 10, P.border, 1.0f);
        Text(ver, rVer, 10.8f, 600, P.text2, DWRITE_TEXT_ALIGNMENT_CENTER, false);
    }

    // generic top buttons: rescue/quit
    auto topButton = [&](D2D1_RECT_F r, const std::string& label, Hid id, bool dangerHover, bool amber) {
        bool hover = hoverId_ == id;
        float rad = P.ef ? 2.0f : 8.0f;
        if (P.ef) {
            D2D1_RECT_F sh{r.left + 2, r.top + 2, r.right + 2, r.bottom + 2};
            FillRound(sh, rad, P.text);
            Clr fill = hover ? (dangerHover ? P.primary : P.primarySoft) : P.card;
            Clr tx = hover && dangerHover ? P.primarySoft : P.text;
            RoundRectBg(r, rad, fill, P.border, 1.5f);
            Text(label, r, 12.0f, 700, tx, DWRITE_TEXT_ALIGNMENT_CENTER, false);
        } else {
            Clr fill = P.card, bd = P.border, tx = P.text2;
            if (amber) { fill = hover ? Mk(0xfff4e5) : Mk(0xfffaf2); bd = hover ? Mk(0xecd2ac) : Mk(0xf0dcc0); tx = Mk(0xa16207); }
            else if (dangerHover && hover) { fill = P.dangerSoft; bd = Mk(0xf0c2c2); tx = P.danger; }
            else if (hover) { fill = P.hoverBg; }
            RoundRectBg(r, rad, fill, bd, 1.0f);
            Text(label, r, 12.0f, 500, tx, DWRITE_TEXT_ALIGNMENT_CENTER, false);
        }
        AddHit(r, id);
    };
    topButton(rRescue, "网络急救", Hid::Restore, false, true);
    topButton(rQuit, "收进托盘", Hid::HideTray, true, false);
    topButton(rFloat, floatLabel, Hid::FloatToggle, false, false);

    // guide button (with ? icon)
    {
        bool hover = hoverId_ == Hid::Guide;
        float rad = P.ef ? 2.0f : 8.0f;
        if (P.ef) {
            D2D1_RECT_F sh{rGuide.left + 2, rGuide.top + 2, rGuide.right + 2, rGuide.bottom + 2};
            FillRound(sh, rad, P.text);
            RoundRectBg(rGuide, rad, hover ? P.primarySoft : P.card, P.border, 1.5f);
        } else {
            RoundRectBg(rGuide, rad, hover ? P.hoverBg : P.card, P.border, 1.0f);
        }
        D2D1_RECT_F ic{rGuide.left + 7, rGuide.top + 7, rGuide.left + 23, rGuide.top + 23};
        if (P.ef) { FillRect(ic, P.text); Text("?", ic, 11.5f, 800, P.primarySoft, DWRITE_TEXT_ALIGNMENT_CENTER, false); }
        else { FillRound(ic, 8, P.primarySoft); Text("?", ic, 11.5f, 700, P.primary, DWRITE_TEXT_ALIGNMENT_CENTER, false); }
        Text(guideLabel, D2D1::RectF(rGuide.left + 26, rGuide.top, rGuide.right - 8, rGuide.bottom), 12.0f, P.ef ? 700 : 500, P.text, DWRITE_TEXT_ALIGNMENT_LEADING, false);
        AddHit(rGuide, Hid::Guide);
    }
    // skin button (with half-circle icon)
    {
        bool hover = hoverId_ == Hid::Skin;
        float rad = P.ef ? 2.0f : 8.0f;
        if (P.ef) {
            D2D1_RECT_F sh{rSkin.left + 2, rSkin.top + 2, rSkin.right + 2, rSkin.bottom + 2};
            FillRound(sh, rad, P.text);
            RoundRectBg(rSkin, rad, hover ? P.primarySoft : P.card, P.border, 1.5f);
        } else {
            RoundRectBg(rSkin, rad, hover ? P.hoverBg : P.card, P.border, 1.0f);
        }
        float ix = rSkin.left + 9, iy = rSkin.top + 9;
        D2D1_RECT_F ic{ix, iy, ix + 13, iy + 13};
        if (P.ef) {
            FillRect(ic, P.text);
            FillRect(D2D1::RectF(ix + 6.5f, iy, ix + 13, iy + 13), P.primarySoft);
            StrokeRound(ic, 0, P.border, 1.4f);
        } else {
            FillRound(ic, 6.5f, Mk(0xdfe9ff));
            PushClip(D2D1::RectF(ix, iy, ix + 6.5f, iy + 13));
            FillRound(ic, 6.5f, P.primary);
            PopClip();
            StrokeRound(ic, 6.5f, P.primary, 0.8f);
        }
        Text(skinLabel, D2D1::RectF(rSkin.left + 27, rSkin.top, rSkin.right - 8, rSkin.bottom), 12.0f, P.ef ? 700 : 500, P.text, DWRITE_TEXT_ALIGNMENT_LEADING, false);
        AddHit(rSkin, Hid::Skin);
    }
    activeClipValid_ = false;
}

// ---------------------------------------------------------------- console

float Ui::drawConsole(float x, float w, float y, const AppStatus& s) {
    const Pal& P = pal_;
    float padX = 22, top = 15;
    bool running = s.proxyRunning;
    bool accelOn = running && s.sysPointsToUs;
    bool testing = s.testRunning;
    bool hasResult = s.hasResult && accelOn;
    std::string state; // ok/testing/bad/off
    Clr col;
    std::string kicker, title, desc;
    if (!running) {
        state = "bad"; col = P.danger; kicker = "本地引擎未就绪"; title = "本地加速引擎未启动";
        desc = "端口 127.0.0.1:" + std::to_string(cfg::PROXY_PORT) + " 没有监听，可能是启动失败或端口被占用";
        if (!s.startError.empty()) desc += "：" + s.startError;
        desc += "。请重新启动程序；若反复失败，查看 runtime\\app.log 或点右上角「网络急救」。";
    } else if (!accelOn) {
        state = "off"; col = P.text3; kicker = "加速已关闭"; title = "加速已关闭";
        desc = "系统代理与 Git 代理已还原，正在访问的网页不受影响。点右上角「开启加速」可随时恢复；需要清理网络设置时用「网络急救」。";
    } else if (testing) {
        state = "testing"; col = P.primary; kicker = "正在检测"; title = "正在检测加速链路";
        desc = "正在验证 GitHub 与学术站点是否可经本地代理连通。";
    } else if (hasResult && s.test.ok) {
        state = "ok"; col = P.success; kicker = "加速已开启"; title = "加速已开启，网络畅通";
        desc = Fmt("GitHub 握手成功（HTTP %d，%d ms），实测连通。", s.test.http, s.test.ms);
        if (s.hasAcademic) {
            if (s.academic.ok) desc += Fmt(" 学术站点 www.pnas.org 也已连通（%d ms）。", s.academic.ms);
            else desc += " 学术站点 www.pnas.org 本次未连通，可点「重新检测」再试。";
        }
    } else if (hasResult && !s.test.ok) {
        state = "bad"; col = P.danger; kicker = "未连通"; title = "加速已开启，但 GitHub 未能连通";
        desc = "失败环节：" + StageLabel(s.test.stage);
        if (s.test.http > 0) desc += Fmt(" · HTTP %d", s.test.http);
        if (!s.test.error.empty()) desc += "（" + s.test.error + "）";
        desc += "。可先点「重新检测」复测；若所有网站都打不开，点右上角「网络急救」。";
    } else {
        state = "testing"; col = P.primary; kicker = "加速已开启"; title = "加速已开启，正在准备检测";
        desc = "点「重新检测」验证当前加速链路是否可用。";
    }

    float descW = w - padX * 2;
    float descH = MeasureText(desc, descW, 12.5f, 400);
    float h1Y = y + top + 30 + 9;
    float descY = h1Y + 30;
    float metricsY = descY + descH + 13;
    float totalH = (metricsY + 50 + 10) - y;

    D2D1_RECT_F card{x, y, x + w, y + totalH};
    float rad = P.radius;
    Card(card, rad, P.card, P.ef ? P.border : P.border, P.ef ? 2.0f : 1.0f);
    // top accent
    if (P.ef) {
        FillRect(D2D1::RectF(x + 2, y + 2, x + w - 2, y + 8), P.primarySoft);
        Line(x + 2, y + 8, x + w - 2, y + 8, P.border, 1.5f);
    } else {
        PushClip(D2D1::RectF(x + 1, y + 1, x + w - 1, y + 8));
        FillRound(D2D1::RectF(x + 1, y + 1, x + w - 1, y + 16), rad, Mix(P.card, col, 0.55f));
        PopClip();
    }

    // kicker pill
    {
        float tw = TextWidth(kicker, 10.8f, 600);
        float pw = tw + 24;
        D2D1_RECT_F pr{x + padX, y + top, x + padX + pw, y + top + 22};
        if (P.ef) {
            FillRound(pr, 2, P.card); StrokeRound(pr, 2, P.border, 1.5f);
            Circle(pr.left + 10, pr.top + 11, 3.2f, col);
            Text(kicker, D2D1::RectF(pr.left + 17, pr.top, pr.right - 6, pr.bottom), 10.8f, 700, P.text, DWRITE_TEXT_ALIGNMENT_LEADING, false);
        } else {
            FillRound(pr, 11, Mix(P.card, col, 0.08f));
            StrokeRound(D2D1::RectF(pr.left + 0.5f, pr.top + 0.5f, pr.right - 0.5f, pr.bottom - 0.5f), 11, Mix(P.card, col, 0.2f), 1.0f);
            Circle(pr.left + 10, pr.top + 11, 3.0f, col);
            Text(kicker, D2D1::RectF(pr.left + 17, pr.top, pr.right - 6, pr.bottom), 10.8f, 600, col, DWRITE_TEXT_ALIGNMENT_LEADING, false);
        }
    }
    Text(title, D2D1::RectF(x + padX, h1Y, x + w - padX, h1Y + 30), 21.0f, P.ef ? 900 : 660, P.text, DWRITE_TEXT_ALIGNMENT_LEADING, false);
    Text(desc, D2D1::RectF(x + padX, descY, x + w - padX, descY + descH + 1), 12.5f, 400, P.text2, DWRITE_TEXT_ALIGNMENT_LEADING, true);

    // check note (testing slow)
    if (testing && accelOn) {
        double elapsed = s.testStartedAt > 0 ? (NowMs() - (double)s.testStartedAt) / 1000.0 : 0.0;
        if (elapsed < 0) elapsed = 0;
        std::string note = "检测中 · 已耗时 " + Fmt("%.1f", elapsed) + " 秒";
        if (elapsed >= 4.0) note += " · 链路较慢，仍在等待";
        float nw = TextWidth(note, 11.0f, 400) + 6;
        float btnW1 = 88, btnW2 = 104;
        float limit = x + w - padX - btnW2 - 8 - btnW1 - 10;
        float nx = limit - nw;
        if (nx > x + padX + 140) {
            Text(note, D2D1::RectF(nx, y + top + 2, limit, y + top + 24), 11.0f, 400, P.text3, DWRITE_TEXT_ALIGNMENT_TRAILING, false);
        }
    }
    // buttons top-right
    float bw2 = 104, bw1 = 88;
    D2D1_RECT_F rToggle{x + w - padX - bw2, y + top - 2, x + w - padX, y + top + 30};
    D2D1_RECT_F rRecheck{x + w - padX - bw2 - 8 - bw1, y + top - 1, x + w - padX - bw2 - 8, y + top + 29};
    bool busy = busy_;
    std::string toggleLabel = busy ? "处理中…" : (accelOn ? "关闭加速" : "开启加速");
    Button(rToggle, toggleLabel, accelOn ? 2 : 1, Hid::Toggle, busy || !running);
    std::string recheckLabel = testing ? "检测中" : "重新检测";
    Button(rRecheck, recheckLabel, 0, Hid::Recheck, testing || !running || !accelOn);
    (void)hasResult;

    // metrics
    Line(x + padX, metricsY, x + w - padX, metricsY, P.ef ? P.borderSoft : P.borderSoft, 1.0f);
    float colW = (w - padX * 2) / 3.0f;
    for (int i = 1; i < 3; i++) {
        float lx = x + padX + colW * i;
        Line(lx, metricsY + 10, lx, metricsY + 42, P.borderSoft, 1.0f);
    }
    auto metric = [&](int idx, const std::string& label, const std::string& value, const std::string& unit, Clr vc, float vsize) {
        float mx = x + padX + colW * idx + (idx == 0 ? 0 : 14);
        Text(label, D2D1::RectF(mx, metricsY + 8, mx + colW - 16, metricsY + 24), 10.6f, 400, P.text3, DWRITE_TEXT_ALIGNMENT_LEADING, false);
        Text(value, D2D1::RectF(mx, metricsY + 21, mx + colW - 8, metricsY + 46), vsize, P.ef ? 800 : 650, vc, DWRITE_TEXT_ALIGNMENT_LEADING, false);
        if (!unit.empty()) {
            float vw = TextWidth(value, vsize, P.ef ? 800 : 650);
            Text(unit, D2D1::RectF(mx + vw + 4, metricsY + 31, mx + colW - 8, metricsY + 46), 10.8f, 400, P.text3, DWRITE_TEXT_ALIGNMENT_LEADING, false);
        }
    };
    // metric 1: github
    if (!accelOn && !testing) {
        metric(0, "GitHub 延迟", "未检测", "", P.text3, 16.0f);
    } else if (testing || !s.hasResult) {
        metric(0, "GitHub 延迟", "检测中", "", P.text3, 16.0f);
    } else if (s.test.ok) {
        metric(0, "GitHub 延迟", Fmt("%d ms", s.test.ms), "", s.test.ms < 700 ? Mk(P.ef ? 0x15803d : 0x15803d) : P.warn, 18.0f);
    } else {
        metric(0, "GitHub 延迟", "未连通", "", P.danger, 18.0f);
    }
    // metric 2: academic
    if (!accelOn && !testing) {
        metric(1, "学术站点", "未检测", "", P.text3, 16.0f);
    } else if (testing) {
        metric(1, "学术站点", "检测中", "", P.text3, 16.0f);
    } else if (s.hasAcademic && s.academic.ok) {
        metric(1, "学术站点", Fmt("%d ms", s.academic.ms), "", s.academic.ms < 700 ? Mk(0x15803d) : P.warn, 18.0f);
    } else if (s.hasAcademic) {
        metric(1, "学术站点", "未连通", "", P.danger, 18.0f);
    } else {
        metric(1, "学术站点", "—", "", P.text3, 16.0f);
    }
    // metric 3: nodes
    int okCount = 0, total = (int)s.servers.size();
    for (const auto& nv : s.servers) if (nv.ok && !nv.ip.empty()) okCount++;
    if (total == 0) {
        metric(2, "优选节点", "—", "", P.text3, 16.0f);
    } else {
        metric(2, "优选节点", Fmt("%d / %d", okCount, total), "", okCount > 0 ? P.text : P.warn, 18.0f);
    }
    return totalH;
}

// ---------------------------------------------------------------- statbar

float Ui::drawStatbar(float x, float w, float y, const AppStatus& s) {
    const Pal& P = pal_;
    float h = 74;
    D2D1_RECT_F card{x, y, x + w, y + h};
    Card(card, P.ef ? 2.0f : 12.0f, P.card, P.ef ? P.border : P.border, P.ef ? 2.0f : 1.0f);
    float swW = std::max(360.0f, w * 0.38f);
    float statW = (w - swW) / 4.0f;
    if (P.ef) {
        FillRect(D2D1::RectF(x + 2, y + 2, x + w - swW - 4, y + h - 2), Mk(0xF1F1EE));
        Line(x + w - swW - 2, y + 2, x + w - swW - 2, y + h - 2, P.border, 1.5f);
    } else {
        Line(x + w - swW, y + 6, x + w - swW, y + h - 6, P.borderSoft, 1.0f);
    }
    auto statCell = [&](int i, const std::string& label, const std::string& val, const std::string& unit) {
        float sx = x + statW * i + 20;
        if (i > 0) Line(x + statW * i, y + 12, x + statW * i, y + h - 12, P.borderSoft, 1.0f);
        Text(label, D2D1::RectF(sx, y + 10, x + statW * (i + 1) - 8, y + 27), 11.0f, 400, P.text3, DWRITE_TEXT_ALIGNMENT_LEADING, false);
        Text(val, D2D1::RectF(sx, y + 26, x + statW * (i + 1) - 6, y + h - 10), 18.0f, P.ef ? 800 : 650, P.text, DWRITE_TEXT_ALIGNMENT_LEADING, false);
        if (!unit.empty()) {
            float vw = TextWidth(val, 18.0f, P.ef ? 800 : 650);
            Text(unit, D2D1::RectF(sx + vw + 4, y + 39, x + statW * (i + 1) - 6, y + h - 10), 11.0f, 400, P.text3, DWRITE_TEXT_ALIGNMENT_LEADING, false);
        }
    };
    const ProxyStats& ps = s.stats;
    statCell(0, "已加速连接", std::to_string(ps.accelerated), "");
    statCell(1, "活跃连接", std::to_string(ps.active), "");
    std::string dv = std::to_string((int)ps.bytesDown);
    std::string du = "B";
    double d = (double)ps.bytesDown;
    if (d >= 1024.0 * 1024.0) { char b[32]; snprintf(b, sizeof(b), "%.1f", d / (1024.0 * 1024.0)); dv = b; du = "MB"; }
    else if (d >= 1024.0) { dv = std::to_string((int)(d / 1024.0)); du = "KB"; }
    statCell(2, "下行流量", dv, du);
    int ratio = 0;
    if (ps.total > 0) ratio = (int)std::lround(ps.accelerated * 100.0 / ps.total);
    statCell(3, "加速占比", std::to_string(ratio), "%");

    // switches
    float swX = x + w - swW;
    float cellW = swW / 2.0f;
    auto switchRow = [&](int idx, const std::string& name, const std::string& sub, bool on, Hid id) {
        float rx = swX + cellW * idx;
        D2D1_RECT_F row{rx + 3, y + 4, rx + cellW - 3, y + h - 4};
        bool hover = hoverId_ == id;
        if (P.ef) {
            if (hover) FillRect(row, P.primarySoft);
        } else {
            if (hover) FillRound(row, 9, P.hoverBg);
        }
        Text(name, D2D1::RectF(rx + 12, y + 12, rx + cellW - 54, y + 31), 12.3f, P.ef ? 700 : 600, P.text, DWRITE_TEXT_ALIGNMENT_LEADING, false);
        Text(sub, D2D1::RectF(rx + 12, y + 31, rx + cellW - 54, y + 50), 10.6f, 400, P.text3, DWRITE_TEXT_ALIGNMENT_LEADING, false);
        drawSwitch(rx + cellW - 3 - 12 - 42, y + (h - 24) * 0.5f, on, 1.0f);
        AddHit(row, id);
    };
    switchRow(0, "Git 代理", "git clone 走加速", s.gitPointsToUs, Hid::GitToggle);
    switchRow(1, "开机自启", "登录后自动加速", s.autostart, Hid::Autostart);
    if (P.ef) Line(x + w - 2, y + 2, x + w - 2, y + h - 2, P.border, 1.5f);
    (void)x;
    return h;
}

// ---------------------------------------------------------------- nodes

struct CatFn {
    static std::string Cat(const std::string& host) {
        if (host.find("github") != std::string::npos) return "github";
        if (host.find("usda") != std::string::npos || host.find("worldbank") != std::string::npos ||
            host.find("fao.org") != std::string::npos || host.find("bis.org") != std::string::npos ||
            host.find("indexmundi") != std::string::npos) return "data";
        return "academic";
    }
};

float Ui::drawNodes(float x, float w, float y, const AppStatus& s) {
    const Pal& P = pal_;
    std::vector<NodeItem> entries;
    entries.reserve(s.servers.size());
    for (const auto& nv : s.servers) {
        NodeItem e;
        e.host = nv.host; e.ip = nv.ip; e.ms = nv.ms; e.kbps = nv.kbps;
        e.ok = nv.ok && !nv.ip.empty();
        e.reason = nv.reason; e.age = nv.age;
        e.cat = CatFn::Cat(nv.host);
        entries.push_back(e);
    }
    auto okList = [&]() {
        std::vector<NodeItem> v;
        for (auto& e : entries) if (e.ok) v.push_back(e);
        std::sort(v.begin(), v.end(), [](const NodeItem& a, const NodeItem& b) {
            int am = a.ms < 0 ? 999999 : a.ms;
            int bm = b.ms < 0 ? 999999 : b.ms;
            if (am != bm) return am < bm;
            return a.host < b.host;
        });
        return v;
    }();
    auto failList = [&]() {
        std::vector<NodeItem> v;
        for (auto& e : entries) if (!e.ok) v.push_back(e);
        std::sort(v.begin(), v.end(), [](const NodeItem& a, const NodeItem& b) { return a.host < b.host; });
        return v;
    }();
    int cAll = (int)entries.size(), cGh = 0, cAc = 0, cData = 0, cFail = (int)failList.size();
    for (auto& e : entries) {
        if (!e.ok) continue;
        if (e.cat == "github") cGh++;
        else if (e.cat == "data") cData++;
        else cAc++;
    }
    auto pick = [&](const std::vector<NodeItem>& src, const std::string& f) {
        std::vector<NodeItem> out;
        for (auto& e : src) if (f == "all" || e.cat == f) out.push_back(e);
        if (f == "fail") out = failList;
        return out;
    };
    std::vector<NodeItem> shown = nodeFilter_ == "fail" ? failList : pick(okList, nodeFilter_);
    nodeShown_ = shown;

    float headerH = 52;
    float bodyPadTop = 10, bodyPadBot = 14;
    float cardH = 48, gapX = 8, gapY = 6;
    float colW = (w - 28 - 8) / 2.0f; // padding 14 each side, inner padding 10 each -> grid width w-28-20
    int rows = (int)((shown.size() + 1) / 2);
    float gridH = shown.empty() ? 0 : (rows * cardH + (rows - 1) * gapY);
    float innerH = bodyPadTop + gridH + bodyPadBot;
    float bodyH = shown.empty() ? 64.0f : std::min(420.0f, std::max(38.0f + 24.0f, innerH));
    float footerH = 38;
    float totalH = headerH + bodyH + footerH;

    D2D1_RECT_F card{x, y, x + w, y + totalH};
    float rad = P.radius;
    Card(card, rad, P.card, P.ef ? P.border : P.border, P.ef ? 2.0f : 1.0f);

    // header
    Text("节点优选", D2D1::RectF(x + 20, y + 14, x + 100, y + 36), 13.8f, P.ef ? 800 : 650, P.text, DWRITE_TEXT_ALIGNMENT_LEADING, false);
    std::string hint;
    if (entries.empty()) hint = "正在测速…";
    else {
        hint = Fmt("%d 个优选成功", (int)okList.size());
        if (!failList.empty()) hint += Fmt(" · %d 个降级", (int)failList.size());
    }
    float titleW = TextWidth("节点优选", 13.8f, P.ef ? 800 : 650);
    Text(hint, D2D1::RectF(x + 20 + titleW + 10, y + 16, x + 20 + titleW + 250, y + 36), 11.3f, 400, P.text3, DWRITE_TEXT_ALIGNMENT_LEADING, false);

    // refresh button right
    float refreshW = 88;
    D2D1_RECT_F rRefresh{x + w - 20 - refreshW, y + 11, x + w - 20, y + 41};
    std::string refreshLabel = s.refreshRunning ? "测速中" : "重新测速";
    Button(rRefresh, refreshLabel, 0, Hid::RefreshNodes, s.refreshRunning);

    // chips
    struct ChipDef { const char* key; const char* label; int count; };
    ChipDef defs[5] = {{"all", "全部", cAll}, {"github", "GitHub", cGh}, {"academic", "学术", cAc}, {"data", "农业数据", cData}, {"fail", "未连通", cFail}};
    float chipH = 24;
    float chipGap = 5;
    float totalChipW = 0;
    float chipW[5];
    for (int i = 0; i < 5; i++) {
        std::string t = std::string(defs[i].label) + " " + std::to_string(defs[i].count);
        chipW[i] = TextWidth(t, 11.0f, P.ef ? 700 : 500) + 18;
        totalChipW += chipW[i] + (i > 0 ? chipGap : 0);
    }
    float chipRightLimit = rRefresh.left - 10;
    float chipX = chipRightLimit - totalChipW;
    float leftLimit = x + 20 + titleW + 10 + TextWidth(hint, 11.3f, 400) + 12;
    if (chipX < leftLimit) { chipX = leftLimit; } // could overflow right if ultra narrow; min width 960 ensures fits
    float chipY = y + 14;
    for (int i = 0; i < 5; i++) {
        D2D1_RECT_F cr{chipX, chipY, chipX + chipW[i], chipY + chipH};
        bool active = nodeFilter_ == defs[i].key;
        bool hover = hoverId_ == Hid::Filter && hoverData_ == defs[i].key;
        if (P.ef) {
            if (active) {
                FillRound(D2D1::RectF(cr.left + 2, cr.top + 2, cr.right + 2, cr.bottom + 2), 2, P.text);
                RoundRectBg(cr, 2, P.primarySoft, P.border, 1.5f);
            } else {
                RoundRectBg(cr, 2, hover ? P.primarySoft : P.card, P.border, 1.2f);
            }
        } else {
            if (active) {
                RoundRectBg(cr, 12, P.primary, P.primary, 0);
            } else {
                RoundRectBg(cr, 12, hover ? Mk(0xf7fafe) : P.card, P.border, 1.0f);
            }
        }
        std::string t = std::string(defs[i].label) + " " + std::to_string(defs[i].count);
        Clr tc = P.ef ? (active ? P.text : P.text2) : (active ? Mk(0xffffff) : P.text2);
        Text(t, cr, 11.0f, P.ef ? 700 : 500, tc, DWRITE_TEXT_ALIGNMENT_CENTER, false);
        AddHit(cr, Hid::Filter, defs[i].key);
        chipX += chipW[i] + chipGap;
    }

    // body
    D2D1_RECT_F bodyRect{x + 14, y + headerH, x + w - 14, y + headerH + bodyH};
    nodeBodyRect_ = bodyRect;
    nodeBodyH_ = bodyH;
    nodeBodyValid_ = true;
    if (P.ef) {
        FillRect(bodyRect, Mk(0xF7F7F4));
        Line(bodyRect.left, bodyRect.top, bodyRect.right, bodyRect.top, P.border, 1.5f);
    } else {
        FillRound(bodyRect, 11, Mk(0xf7f9fc));
        StrokeRound(D2D1::RectF(bodyRect.left + 0.5f, bodyRect.top + 0.5f, bodyRect.right - 0.5f, bodyRect.bottom - 0.5f), 11, P.borderSoft, 1.0f);
    }
    if (shown.empty()) {
        std::string msg = entries.empty()
            ? (s.proxyRunning ? "正在测速，稍候…" : "尚未测速，点右上角「重新测速」")
            : "该分类下暂无域名";
        Text(msg, D2D1::RectF(bodyRect.left + 10, bodyRect.top, bodyRect.right - 10, bodyRect.bottom), 12.0f, 400, P.text3, DWRITE_TEXT_ALIGNMENT_CENTER, false);
        nodeScrollY_ = 0; nodeMaxScroll_ = 0;
    } else {
        float innerW = w - 28 - 20; // body width minus padding 10*2
        colW = (innerW - gapX) / 2.0f;
        float vh = bodyH - 2;
        nodeMaxScroll_ = std::max(0.0f, innerH - bodyH);
        if (nodeScrollY_ > nodeMaxScroll_) nodeScrollY_ = nodeMaxScroll_;
        if (nodeScrollY_ < 0) nodeScrollY_ = 0;
        PushClip(D2D1::RectF(bodyRect.left + 2, bodyRect.top + 2, bodyRect.right - 2, bodyRect.bottom - 2));
        for (size_t i = 0; i < shown.size(); i++) {
            int row = (int)i / 2, col = (int)i % 2;
            float cx = bodyRect.left + 10 + col * (colW + gapX);
            float cy = bodyRect.top + bodyPadTop + row * (cardH + gapY) - nodeScrollY_;
            if (cy + cardH < bodyRect.top || cy > bodyRect.bottom) continue;
            const NodeItem& e = shown[i];
            bool ok = e.ok;
            bool speed = e.kbps > 0;
            bool fail = !ok;
            bool hover = hoverId_ == Hid::Node && hoverData_ == e.host;
            D2D1_RECT_F cr{cx, cy, cx + colW, cy + cardH};
            if (P.ef) {
                if (hover) {
                    FillRound(D2D1::RectF(cr.left + 2, cr.top + 2, cr.right + 2, cr.bottom + 2), 2, P.text);
                    RoundRectBg(cr, 2, Mk(0xFFFDB3), P.border, 1.5f);
                } else {
                    RoundRectBg(cr, 2, P.card, Mk(0xD9D9D6), 1.2f);
                }
            } else {
                RoundRectBg(cr, 10, hover ? Mk(0xf6f9ff) : Mk(0xfbfcfe), hover ? Mk(0xbcd0f5) : Mk(0xe6edf7), 1.0f);
            }
            Clr dot = !ok ? P.danger : P.success;
            if (ok && !speed && e.ms < 0) dot = P.warn;
            Circle(cx + 15, cy + cardH * 0.5f, 3.6f, dot);
            std::string name = HostLabel(e.host);
            if (name.empty()) name = e.host;
            std::string sub;
            if (!ok) {
                sub = e.reason.empty() ? "未连通" : StageLabel(e.reason);
            } else {
                sub = e.host;
                if (!e.ip.empty() && e.ms >= 0) sub += Fmt(" · %d ms", e.ms);
            }
            float rightW = 58 + 34; // latency block width incl bar
            float textR = cx + colW - 12 - rightW;
            Text(name, D2D1::RectF(cx + 28, cy + 7, textR, cy + 25), 12.4f, P.ef ? 700 : 600, P.text, DWRITE_TEXT_ALIGNMENT_LEADING, false);
            Text(sub, D2D1::RectF(cx + 28, cy + 25, textR, cy + 43), 10.8f, 400, P.text3, DWRITE_TEXT_ALIGNMENT_LEADING, false);

            // latency / speed block
            float rx = cx + colW - 12;
            if (!ok) {
                Text("—", D2D1::RectF(rx - 66, cy + 9, rx, cy + 24), 12.0f, 600, P.text3, DWRITE_TEXT_ALIGNMENT_TRAILING, false);
            } else if (speed) {
                Text(SpeedText(e.kbps), D2D1::RectF(rx - 76, cy + 8, rx, cy + 24), 11.2f, P.ef ? 700 : 600, P.text, DWRITE_TEXT_ALIGNMENT_TRAILING, false);
                float bwid = 44.0f;
                float frac = std::min(1.0f, std::max(0.12f, e.kbps / 10240.0f));
                FillRound(D2D1::RectF(rx - bwid, cy + 29, rx, cy + 33), 2, P.ef ? Mk(0xDDDDD8) : Mk(0xe8eef7));
                FillRound(D2D1::RectF(rx - bwid, cy + 29, rx - bwid + bwid * frac, cy + 33), 2, Mk(0x16a34a));
            } else {
                bool good = e.ms >= 0 && e.ms < 250;
                bool bad = e.ms >= 700;
                Clr lc = P.ef ? P.text : (good ? Mk(0x15803d) : bad ? Mk(0xdc2626) : P.warn);
                Text(e.ms >= 0 ? Fmt("%d ms", e.ms) : "—", D2D1::RectF(rx - 60, cy + 8, rx, cy + 24), 11.2f, P.ef ? 700 : 600, lc, DWRITE_TEXT_ALIGNMENT_TRAILING, false);
                float bwid = 44.0f;
                float frac = e.ms < 0 ? 0.0f : std::min(1.0f, std::max(0.1f, e.ms / 1500.0f));
                FillRound(D2D1::RectF(rx - bwid, cy + 29, rx, cy + 33), 2, P.ef ? Mk(0xDDDDD8) : Mk(0xe8eef7));
                FillRound(D2D1::RectF(rx - bwid, cy + 29, rx - bwid + bwid * frac, cy + 33), 2, good ? Mk(0x34d399) : bad ? Mk(0xf87171) : Mk(0xfbbf24));
            }
            AddHitClipped(cr, D2D1::RectF(bodyRect.left + 1, bodyRect.top + 1, bodyRect.right - 1, bodyRect.bottom - 1), Hid::Node, e.host);
        }
        PopClip();
        // mini scrollbar
        if (nodeMaxScroll_ > 0.5f) {
            float trackTop = bodyRect.top + 4, trackH = bodyH - 8;
            float thumbH = std::max(24.0f, trackH * bodyH / innerH);
            float ty = trackTop + (trackH - thumbH) * (nodeScrollY_ / nodeMaxScroll_);
            float sx = bodyRect.right - 7;
            FillRound(D2D1::RectF(sx, ty, sx + 4, ty + thumbH), 2, P.ef ? Mk(0x161616, 0.55f) : Mk(0x9fb0c9, 0.55f));
        }
    }

    // footer
    float fy = y + headerH + bodyH;
    Line(x + 1, fy, x + w - 1, fy, P.ef ? P.border : P.borderSoft, P.ef ? 1.5f : 1.0f);
    if (P.ef) FillRect(D2D1::RectF(x + 2, fy + 1, x + w - 2, fy + footerH - 2), Mk(0xF4F4F2));
    std::string foot;
    if (!entries.empty()) {
        int64_t newest = entries[0].age;
        for (auto& e : entries) newest = std::min(newest, e.age);
        std::string rel;
        double sec = newest / 1000.0;
        if (sec < 4) rel = "刚刚";
        else if (sec < 60) rel = Fmt("%d 秒前", (int)sec);
        else if (sec < 3600) rel = Fmt("%d 分钟前", (int)(sec / 60));
        else rel = Fmt("%d 小时前", (int)(sec / 3600));
        foot = "最近测速 " + rel + " · 缓存 10 分钟自动刷新 · 点击卡片复制域名";
    } else {
        foot = "按延迟从低到高排序 · 缓存 10 分钟自动刷新 · 点击卡片复制域名";
    }
    Text(foot, D2D1::RectF(x + 20, fy + 1, x + w - 20, fy + footerH - 1), 11.0f, 400, P.text3, DWRITE_TEXT_ALIGNMENT_LEADING, false);
    return totalH;
}

// ---------------------------------------------------------------- resources

float Ui::drawResources(float x, float w, float y, const AppStatus& s) {
    const Pal& P = pal_;
    (void)s;
    const auto& tabs = ResTabs();
    const ResTab* curTab = &tabs[0];
    for (const auto& t : tabs) if (resTab_ == t.key) { curTab = &t; break; }
    float headerH = 52, tabsH = 38;
    float bodyPadX = 18, bodyPadY = 14;
    float gapX = 8, gapY = 8;
    float colW = (w - bodyPadX * 2 - gapX) / 2.0f;
    float descW = colW - 24;
    // measure rows
    struct RowInfo { float lh, rh; };
    std::vector<RowInfo> rowsInfo;
    float bodyH = bodyPadY * 2;
    const auto& items = curTab->items;
    for (size_t i = 0; i < items.size(); i += 2) {
        float lh = MeasureText(items[i].desc, descW, 11.3f, 400) + 9 + 18 + 2 + 9;
        float rh = 0;
        if (i + 1 < items.size()) rh = MeasureText(items[i + 1].desc, descW, 11.3f, 400) + 9 + 18 + 2 + 9;
        if (lh < 46) lh = 46;
        if (i + 1 < items.size() && rh < 46) rh = 46;
        rowsInfo.push_back(RowInfo{lh, rh});
        bodyH += std::max(lh, rh) + (i + 2 < items.size() ? gapY : 0);
    }
    // footer
    std::string foot = "找不到的用 Google Scholar / PubMed 查 DOI；校园网外访问用 CARSI 或国家哲学社会科学文献中心。本页只做导航，标记「已加速」的站点走本工具优选通道。";
    float footW = w - 40;
    float footTextH = MeasureText(foot, footW, 11.0f, 400);
    float footerH = 10 + footTextH + 10;
    float totalH = headerH + tabsH + bodyH + footerH;

    D2D1_RECT_F card{x, y, x + w, y + totalH};
    float rad = P.radius;
    Card(card, rad, P.card, P.ef ? P.border : P.border, P.ef ? 2.0f : 1.0f);

    Text("资源导航", D2D1::RectF(x + 20, y + 14, x + 120, y + 36), 13.8f, P.ef ? 800 : 650, P.text, DWRITE_TEXT_ALIGNMENT_LEADING, false);
    float titleW = TextWidth("资源导航", 13.8f, P.ef ? 800 : 650);
    Text("标记「已加速」的站点走本工具优选通道，点击在加速器窗口打开", D2D1::RectF(x + 20 + titleW + 10, y + 16, x + w - 20, y + 36), 11.3f, 400, P.text3, DWRITE_TEXT_ALIGNMENT_LEADING, false);

    // tabs
    float tx = x + 16, ty = y + headerH + 8;
    for (const auto& t : tabs) {
        std::string lbl = t.title;
        float tw = TextWidth(lbl, 12.3f, P.ef && resTab_ == t.key ? 800 : 500) + 22;
        D2D1_RECT_F tr{tx, ty, tx + tw, ty + 28};
        bool active = resTab_ == t.key;
        bool hover = hoverId_ == Hid::Tab && hoverData_ == t.key;
        if (P.ef) {
            if (active) {
                RoundRectBg(tr, 2, P.primarySoft, P.border, 1.5f);
                FillRect(D2D1::RectF(tr.left, tr.bottom - 2, tr.right, tr.bottom + 1), P.text);
            } else {
                RoundRectBg(tr, 2, hover ? P.primarySoft : P.card, hover ? P.border : Mk(0xD9D9D6), 1.0f);
            }
            Text(lbl, tr, 12.3f, active ? 800 : 500, P.text, DWRITE_TEXT_ALIGNMENT_CENTER, false);
        } else {
            if (active) {
                FillRound(tr, 8, P.primarySoft);
                Text(lbl, tr, 12.3f, 600, P.primaryDark, DWRITE_TEXT_ALIGNMENT_CENTER, false);
                // bottom bar
                FillRound(D2D1::RectF(tr.left + 10, tr.bottom - 4, tr.right - 10, tr.bottom - 1), 1.5f, P.primary);
            } else {
                FillRound(tr, 8, hover ? P.hoverBg : P.card);
                Text(lbl, tr, 12.3f, 500, P.text2, DWRITE_TEXT_ALIGNMENT_CENTER, false);
            }
        }
        AddHit(tr, Hid::Tab, t.key);
        tx += tw + 4;
    }
    Line(x + 1, y + headerH + tabsH, x + w - 1, y + headerH + tabsH, P.ef ? P.border : P.borderSoft, P.ef ? 1.5f : 1.0f);

    // body grid
    float gy = y + headerH + tabsH + bodyPadY;
    for (size_t i = 0; i < items.size(); i += 2) {
        size_t row = i / 2;
        float rh = std::max(rowsInfo[row].lh, rowsInfo[row].rh);
        for (int c = 0; c < 2; c++) {
            size_t idx = i + c;
            if (idx >= items.size()) continue;
            const ResItem& it = items[idx];
            float cx = x + bodyPadX + c * (colW + gapX);
            D2D1_RECT_F cr{cx, gy, cx + colW, gy + rowsInfo[row].lh};
            bool hover = hoverId_ == Hid::Resource && hoverData_ == it.url;
            if (P.ef) {
                if (hover) {
                    FillRound(D2D1::RectF(cr.left + 3, cr.top + 3, cr.right + 3, cr.bottom + 3), 2, P.text);
                    RoundRectBg(cr, 2, Mk(0xFFFDB3), P.border, 1.5f);
                } else {
                    RoundRectBg(cr, 2, P.card, Mk(0xD9D9D6), 1.2f);
                }
            } else {
                RoundRectBg(cr, 10, hover ? P.primarySoft : Mk(0xfcfdfe), hover ? Mk(0xbcd0f5) : Mk(0xe6edf7), 1.0f);
            }
            float nameW = TextWidth(it.name, 12.4f, P.ef ? 700 : 600);
            Text(it.name, D2D1::RectF(cx + 12, gy + 8, cx + colW - 12, gy + 27), 12.4f, P.ef ? 700 : 600, P.text, DWRITE_TEXT_ALIGNMENT_LEADING, false);
            std::string tag = it.tag;
            bool accel = tag == "已加速";
            bool paid = tag == "需订阅";
            bool amber = tag == "需订阅" || tag == "免费" || tag == "推荐" || tag == "读者卡" || tag == "直连良好";
            float tagW = TextWidth(tag, 9.8f, P.ef ? 700 : 600) + 12;
            D2D1_RECT_F tr{cx + 12 + nameW + 7, gy + 10, cx + 12 + nameW + 7 + tagW, gy + 25};
            if (P.ef) {
                if (accel) {
                    RoundRectBg(tr, 2, P.primarySoft, P.border, 1.2f);
                    Text(tag, tr, 9.8f, 700, P.text, DWRITE_TEXT_ALIGNMENT_CENTER, false);
                } else {
                    RoundRectBg(tr, 2, amber ? P.warnSoft : Mk(0xEDEDEA), amber ? Mk(0xD9B97A) : Mk(0xCFCFCA), 1.0f);
                    Text(tag, tr, 9.8f, 700, amber ? P.warn : P.text2, DWRITE_TEXT_ALIGNMENT_CENTER, false);
                }
            } else {
                if (accel) {
                    FillRound(tr, 7, P.primarySoft);
                    Text(tag, tr, 9.8f, 600, P.primary, DWRITE_TEXT_ALIGNMENT_CENTER, false);
                } else if (paid) {
                    FillRound(tr, 7, P.warnSoft);
                    Text(tag, tr, 9.8f, 600, P.warn, DWRITE_TEXT_ALIGNMENT_CENTER, false);
                } else {
                    FillRound(tr, 7, Mk(0xeef2f7));
                    Text(tag, tr, 9.8f, 600, P.text2, DWRITE_TEXT_ALIGNMENT_CENTER, false);
                }
            }
            float dh = MeasureText(it.desc, descW, 11.3f, 400);
            Text(it.desc, D2D1::RectF(cx + 12, gy + 27, cx + colW - 12, gy + 27 + dh + 2), 11.3f, 400, P.text2, DWRITE_TEXT_ALIGNMENT_LEADING, true);
            AddHit(cr, Hid::Resource, it.url);
        }
        gy += rh + gapY;
    }

    // footer
    float fy = y + headerH + tabsH + bodyH;
    Line(x + 1, fy, x + w - 1, fy, P.ef ? P.border : P.borderSoft, P.ef ? 1.5f : 1.0f);
    if (P.ef) FillRect(D2D1::RectF(x + 2, fy + 1, x + w - 2, fy + footerH - 2), Mk(0xF4F4F2));
    Text(foot, D2D1::RectF(x + 20, fy + 10, x + w - 20, fy + 10 + footTextH + 2), 11.0f, 400, P.text3, DWRITE_TEXT_ALIGNMENT_LEADING, true);
    return totalH;
}

// ---------------------------------------------------------------- help

float Ui::drawHelp(float x, float w, float y, const AppStatus& s) {
    const Pal& P = pal_;
    (void)s;
    const auto& items = HelpItems();
    float headerH = 52;
    float totalH = headerH;
    float bodyX = x + 46;
    float bodyW = w - 46 - 20;
    float bodyHs[6] = {0, 0, 0, 0, 0, 0};
    for (int i = 0; i < (int)items.size(); i++) {
        totalH += 42;
        if (helpOpen_[i]) {
            bodyHs[i] = MeasureText(items[i].body, bodyW, 12.3f, 400);
            totalH += bodyHs[i] + 14;
        }
    }
    D2D1_RECT_F card{x, y, x + w, y + totalH};
    float rad = P.radius;
    Card(card, rad, P.card, P.ef ? P.border : P.border, P.ef ? 2.0f : 1.0f);
    Text("说明与排错", D2D1::RectF(x + 20, y + 14, x + 120, y + 36), 13.8f, P.ef ? 800 : 650, P.text, DWRITE_TEXT_ALIGNMENT_LEADING, false);
    float titleW = TextWidth("说明与排错", 13.8f, P.ef ? 800 : 650);
    Text("点击标题展开", D2D1::RectF(x + 20 + titleW + 10, y + 16, x + w - 20, y + 36), 11.3f, 400, P.text3, DWRITE_TEXT_ALIGNMENT_LEADING, false);

    float cy = y + headerH;
    for (int i = 0; i < (int)items.size(); i++) {
        D2D1_RECT_F row{x + 1, cy, x + w - 1, cy + 42};
        bool hover = hoverId_ == Hid::Help && hoverIdx_ == i;
        if (i > 0) Line(x + 20, cy, x + w - 20, cy, P.ef ? P.border : P.borderSoft, P.ef ? 1.5f : 1.0f);
        if (hover) {
            if (P.ef) FillRect(row, P.primarySoft); else FillRound(row, 8, P.hoverBg);
        }
        // icon
        D2D1_RECT_F ic{x + 20, cy + 13, x + 36, cy + 29};
        bool open = helpOpen_[i];
        if (P.ef) {
            FillRect(ic, open ? P.text : P.primarySoft);
            StrokeRound(ic, 0, P.border, 1.2f);
            Text(open ? "−" : "+", ic, 13.0f, 800, open ? P.primarySoft : P.text, DWRITE_TEXT_ALIGNMENT_CENTER, false);
        } else {
            FillRound(ic, 5, P.primarySoft);
            Text(open ? "−" : "+", ic, 13.0f, 700, P.primary, DWRITE_TEXT_ALIGNMENT_CENTER, false);
        }
        Text(items[i].title, D2D1::RectF(x + 46, cy, x + w - 20, cy + 42), 12.8f, P.ef ? 700 : 560, P.text, DWRITE_TEXT_ALIGNMENT_LEADING, false);
        AddHit(D2D1::RectF(x + 1, cy, x + w - 1, cy + 42), Hid::Help, "", i);
        cy += 42;
        if (open) {
            float bh = bodyHs[i];
            Text(items[i].body, D2D1::RectF(bodyX, cy + 2, bodyX + bodyW, cy + bh + 4), 12.3f, 400, P.text2, DWRITE_TEXT_ALIGNMENT_LEADING, true);
            cy += bh + 14;
        }
    }
    return totalH;
}

float Ui::drawFooter(float x, float w, float y) {
    const Pal& P = pal_;
    std::string line = Fmt("网络加速器 v%s · Windows 原生版 · 原版 / 仿终末地风格可切换 · 本地隧道 127.0.0.1:%d · 不安装证书 · 不解密流量 · 窗口可收进托盘",
                           cfg::APP_VERSION, cfg::PROXY_PORT);
    float th = MeasureText(line, w, 11.0f, 400);
    Text(line, D2D1::RectF(x, y, x + w, y + th + 2), 11.0f, 400, P.text3, DWRITE_TEXT_ALIGNMENT_CENTER, true);
    return th;
}

// ---------------------------------------------------------------- scrollbar / toast

void Ui::drawScrollbar(float w, float h) {
    const Pal& P = pal_;
    if (contentH_ <= viewH_ + 1.0f) return;
    float trackTop = kTopH + 8, trackBottom = h - 8;
    float trackH = trackBottom - trackTop;
    if (trackH < 20) return;
    float thumbH = std::max(36.0f, trackH * viewH_ / contentH_);
    float ratio = maxScroll_ > 0.01f ? scrollY_ / maxScroll_ : 0;
    if (ratio < 0) ratio = 0;
    if (ratio > 1) ratio = 1;
    float ty = trackTop + (trackH - thumbH) * ratio;
    float sx = w - 8;
    FillRound(D2D1::RectF(sx, trackTop, sx + 4, trackBottom), 2, P.ef ? Mk(0x161616, 0.10f) : Mk(0x94a3b8, 0.12f));
    FillRound(D2D1::RectF(sx, ty, sx + 4, ty + thumbH), 2, P.ef ? Mk(0x161616, 0.55f) : Mk(0x94a3b8, 0.5f));
}

void Ui::drawToast(float w, float h) {
    const Pal& P = pal_;
    uint64_t now = GetTickCount64();
    if (toastText_.empty() || now >= toastUntil_) return;
    float maxW = std::min(w - 32.0f, 520.0f);
    float tw = TextWidth(toastText_, 12.8f, P.ef ? 700 : 500);
    float th;
    float boxW;
    if (tw + 36 <= maxW) { boxW = tw + 36; th = 40; }
    else { boxW = maxW; th = MeasureText(toastText_, maxW - 32, 12.8f, 500) + 20; if (th < 40) th = 40; }
    float bx = (w - boxW) * 0.5f;
    float by = h - 24 - th;
    if (P.ef) {
        D2D1_RECT_F sh{bx + 4, by + 4, bx + boxW + 4, by + th + 4};
        FillRound(sh, 2, Mk(0x161616, 0.6f));
        RoundRectBg(D2D1::RectF(bx, by, bx + boxW, by + th), 2, P.text, P.primarySoft, 1.5f);
        Text(toastText_, D2D1::RectF(bx + 16, by, bx + boxW - 16, by + th), 12.8f, 700, P.primarySoft, DWRITE_TEXT_ALIGNMENT_CENTER, true);
    } else {
        RoundRectBg(D2D1::RectF(bx, by, bx + boxW, by + th), 10, Mk(0x0f172a, 0.96f), Mk(0, 0), 0);
        Text(toastText_, D2D1::RectF(bx + 16, by, bx + boxW - 16, by + th), 12.8f, 500, Mk(0xffffff), DWRITE_TEXT_ALIGNMENT_CENTER, true);
    }
}

// ---------------------------------------------------------------- main draw

void Ui::draw() {
    if (!ensureTarget()) return;
    pal_ = MakePal(prefs_.ef);
    rt_->BeginDraw();
    rt_->SetTransform(D2D1::Matrix3x2F::Identity());
    D2D1_SIZE_F sz = rt_->GetSize();
    float w = sz.width, h = sz.height;
    lastW_ = w; lastH_ = h;
    rt_->Clear(D2D1::ColorF(pal_.bg.r, pal_.bg.g, pal_.bg.b, 1.0f));
    hits_.clear();
    nodeBodyValid_ = false;

    drawTopbar(w, h, st_);

    float x0 = std::max(24.0f, (w - 1120.0f) * 0.5f);
    float cw = w - 2 * x0;
    viewH_ = h - kTopH;
    activeClipValid_ = true;
    MakeRect(activeClip_, 0, kTopH, w, h);
    PushClip(D2D1::RectF(0, kTopH, w, h));
    float y = kTopH + 18 - scrollY_;
    y += drawConsole(x0, cw, y, st_) + 14;
    y += drawStatbar(x0, cw, y, st_) + 14;
    y += drawNodes(x0, cw, y, st_) + 14;
    y += drawResources(x0, cw, y, st_) + 14;
    y += drawHelp(x0, cw, y, st_) + 16;
    float fyTop = y + 6;
    float fh = drawFooter(x0, cw, fyTop);
    PopClip();
    activeClipValid_ = false;
    contentH_ = (fyTop - (kTopH + 18 - scrollY_)) + fh + 30;
    maxScroll_ = std::max(0.0f, contentH_ - viewH_);
    if (scrollY_ > maxScroll_) scrollY_ = maxScroll_;
    if (scrollY_ < 0) scrollY_ = 0;
    drawScrollbar(w, h);
    if (tourOpen_) drawTour(w, h);
    drawToast(w, h);

    HRESULT hr = rt_->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        discardBrushes();
    }
}

// ---------------------------------------------------------------- tour visuals

void Ui::drawMiniNode(float x, float y, float w, const std::string& name, const std::string& sub, const std::string& lat, bool good) {
    const Pal& P = pal_;
    float h = 32;
    D2D1_RECT_F r{x, y, x + w, y + h};
    if (P.ef) RoundRectBg(r, 2, P.card, Mk(0xD9D9D6), 1.0f);
    else RoundRectBg(r, 8, Mk(0xfbfcfe), Mk(0xe6edf7), 1.0f);
    Circle(x + 10, y + h * 0.5f, 3.0f, good ? P.success : P.warn);
    Text(name, D2D1::RectF(x + 20, y + 3, x + w - 54, y + 18), 10.2f, P.ef ? 700 : 600, P.text, DWRITE_TEXT_ALIGNMENT_LEADING, false);
    Text(sub, D2D1::RectF(x + 20, y + 17, x + w - 54, y + 30), 8.0f, 400, P.text3, DWRITE_TEXT_ALIGNMENT_LEADING, false);
    Text(lat, D2D1::RectF(x + w - 56, y + 7, x + w - 8, y + 24), 9.4f, P.ef ? 700 : 600, good ? (P.ef ? P.text : Mk(0x15803d)) : (P.ef ? P.warn : Mk(0xb45309)), DWRITE_TEXT_ALIGNMENT_TRAILING, false);
}

void Ui::drawMiniSwitchRow(float x, float y, float w, const std::string& name, const std::string& sub, bool on) {
    const Pal& P = pal_;
    float h = 40;
    D2D1_RECT_F r{x, y, x + w, y + h};
    RoundRectBg(r, P.ef ? 2.0f : 8.0f, P.card, P.ef ? P.border : Mk(0xe6edf7), P.ef ? 1.2f : 1.0f);
    Text(name, D2D1::RectF(x + 9, y + 6, x + w - 50, y + 22), 10.2f, P.ef ? 700 : 600, P.text, DWRITE_TEXT_ALIGNMENT_LEADING, false);
    Text(sub, D2D1::RectF(x + 9, y + 21, x + w - 50, y + 36), 8.2f, 400, P.text3, DWRITE_TEXT_ALIGNMENT_LEADING, false);
    drawSwitch(x + w - 9 - 32, y + (h - 18) * 0.5f, on, 0.76f);
}

void Ui::drawMiniVisual(int step, D2D1_RECT_F r) {
    const Pal& P = pal_;
    float panelW = std::min(r.right - r.left, 250.0f);
    float panelH = step == 0 ? 168.0f : step == 1 ? 204.0f : step == 2 ? 174.0f : step == 3 ? 168.0f : 196.0f;
    if (panelW < 160) panelW = r.right - r.left;
    float px = r.left + ((r.right - r.left) - panelW) * 0.5f;
    float py = r.top + ((r.bottom - r.top) - panelH) * 0.5f;
    D2D1_RECT_F pr{px, py, px + panelW, py + panelH};
    if (P.ef) {
        FillRound(D2D1::RectF(pr.left + 3, pr.top + 3, pr.right + 3, pr.bottom + 3), 2, Mk(0x161616));
        RoundRectBg(pr, 2, P.card, P.border, 1.5f);
    } else {
        FillRound(D2D1::RectF(pr.left + 1, pr.top + 4, pr.right - 1, pr.bottom + 4), 14, Mk(0x0f172a, 0.06f));
        RoundRectBg(pr, 12, P.card, Mk(0xe3eaf5), 1.0f);
    }
    float pad = 12;
    float cw = panelW - pad * 2;
    const Clr goodCol = P.ef ? P.text : Mk(0x15803d);

    if (step == 0) {
        float cy = py + 14;
        D2D1_RECT_F dot{px + pad, cy + 1, px + pad + 7, cy + 8};
        Circle(px + pad + 4, cy + 5, 3.4f, P.success);
        D2D1_RECT_F pill{px + pad + 13, cy - 1, px + pad + 59, cy + 15};
        if (P.ef) RoundRectBg(pill, 2, P.card, P.border, 1.2f); else FillRound(pill, 8, P.successSoft);
        Text("已连接", pill, 9.0f, P.ef ? 700 : 600, P.ef ? P.text : goodCol, DWRITE_TEXT_ALIGNMENT_CENTER, false);
        Text("启动时检测一次", D2D1::RectF(px + panelW - pad - 86, cy - 2, px + panelW - pad, cy + 16), 8.2f, 400, P.text3, DWRITE_TEXT_ALIGNMENT_TRAILING, false);
        Text("GitHub 连通正常", D2D1::RectF(px + pad, py + 36, px + panelW - pad, py + 60), 14.5f, P.ef ? 800 : 650, P.text, DWRITE_TEXT_ALIGNMENT_LEADING, false);
        Text("经优选节点端到端验证通过", D2D1::RectF(px + pad, py + 58, px + panelW - pad, py + 76), 9.2f, 400, P.text3, DWRITE_TEXT_ALIGNMENT_LEADING, false);
        Line(px + pad, py + 80, px + panelW - pad, py + 80, P.ef ? P.borderSoft : Mk(0xe8eef7), 1.0f);
        float cw3 = cw / 3.0f;
        const char* labels[3] = {"GitHub 延迟", "学术站点", "优选节点"};
        const char* vals[3] = {"1119 ms", "391 ms", "12/13"};
        for (int i = 0; i < 3; i++) {
            float mx = px + pad + cw3 * i + (i > 0 ? 8 : 0);
            if (i > 0) Line(px + pad + cw3 * i, py + 90, px + pad + cw3 * i, py + 130, P.ef ? P.borderSoft : Mk(0xe8eef7), 1.0f);
            Text(labels[i], D2D1::RectF(mx, py + 90, mx + cw3 - 4, py + 106), 8.2f, 400, P.text3, DWRITE_TEXT_ALIGNMENT_LEADING, false);
            Text(vals[i], D2D1::RectF(mx, py + 106, mx + cw3 - 4, py + 128), 12.6f, P.ef ? 800 : 650, goodCol, DWRITE_TEXT_ALIGNMENT_LEADING, false);
        }
    } else if (step == 1) {
        float cy = py + 12;
        Text("节点优选", D2D1::RectF(px + pad, cy - 1, px + pad + 60, cy + 16), 10.2f, P.ef ? 800 : 650, P.text, DWRITE_TEXT_ALIGNMENT_LEADING, false);
        float chipX = px + panelW - pad;
        const char* chips[3] = {"学术", "GitHub", "全部"};
        float chipW[3] = {30, 38, 30};
        for (int i = 0; i < 3; i++) {
            chipX -= chipW[i];
            D2D1_RECT_F cr{chipX, cy - 2, chipX + chipW[i], cy + 13};
            if (i == 2) {
                if (P.ef) RoundRectBg(cr, 2, P.primarySoft, P.border, 1.1f); else FillRound(cr, 7, P.primary);
                Text(chips[i], cr, 7.8f, P.ef ? 700 : 500, P.ef ? P.text : Mk(0xffffff), DWRITE_TEXT_ALIGNMENT_CENTER, false);
            } else {
                if (P.ef) RoundRectBg(cr, 2, P.card, P.border, 1.0f); else RoundRectBg(cr, 7, P.card, P.border, 1.0f);
                Text(chips[i], cr, 7.8f, 500, P.text2, DWRITE_TEXT_ALIGNMENT_CENTER, false);
            }
            chipX -= 3;
        }
        float ny = cy + 24;
        drawMiniNode(px + pad, ny, cw, "GitHub 主站", "github.com · 20.247.166.64", "143 ms", true);
        drawMiniNode(px + pad, ny + 36, cw, "源码包下载", "codeload.github.com · 20.205.243.165", "139 ms", true);
        drawMiniNode(px + pad, ny + 72, cw, "PNAS", "www.pnas.org · 104.18.33.155", "126 ms", true);
        drawMiniNode(px + pad, ny + 108, cw, "NASS 农业统计", "www.nass.usda.gov · 20.140.48.70", "565 ms", false);
        Text("点卡片复制域名 · 按延迟排序", D2D1::RectF(px + pad, py + panelH - 22, px + panelW - pad, py + panelH - 6), 7.8f, 400, P.text3, DWRITE_TEXT_ALIGNMENT_LEADING, false);
    } else if (step == 2) {
        float gridX = px + pad, gridY = py + 12;
        float gw = (cw - 6) / 2.0f, gh = 38;
        const char* labels[4] = {"已加速连接", "活跃连接", "下行流量", "加速占比"};
        const char* vals[4] = {"0", "25", "688 KB", "0%"};
        for (int i = 0; i < 4; i++) {
            int col = i % 2, row = i / 2;
            float cx = gridX + col * (gw + 6), cy2 = gridY + row * (gh + 6);
            D2D1_RECT_F cr{cx, cy2, cx + gw, cy2 + gh};
            if (P.ef) RoundRectBg(cr, 2, P.card, Mk(0xD9D9D6), 1.0f); else RoundRectBg(cr, 7, Mk(0xfbfcfe), Mk(0xe6edf7), 1.0f);
            Text(labels[i], D2D1::RectF(cx + 8, cy2 + 5, cx + gw - 4, cy2 + 19), 8.0f, 400, P.text3, DWRITE_TEXT_ALIGNMENT_LEADING, false);
            Text(vals[i], D2D1::RectF(cx + 8, cy2 + 18, cx + gw - 4, cy2 + 36), 11.8f, P.ef ? 800 : 650, P.text, DWRITE_TEXT_ALIGNMENT_LEADING, false);
        }
        float sy = gridY + gh * 2 + 12 + 4;
        drawMiniSwitchRow(px + pad, sy, cw, "Git 代理", "git clone 走加速", true);
        drawMiniSwitchRow(px + pad, sy + 44, cw, "开机自启", "登录后自动加速", false);
    } else if (step == 3) {
        float cy = py + 12;
        D2D1_RECT_F logo{px + pad, cy - 1, px + pad + 18, cy + 17};
        if (P.ef) { RoundRectBg(logo, 2, P.text, P.text, 0); FillBolt(px + pad + 9, cy + 8, 11, P.primarySoft); }
        else { FillRound(logo, 5, P.primary); FillBolt(px + pad + 9, cy + 8, 11, Mk(0xffffff)); }
        Text("网络加速器", D2D1::RectF(px + pad + 23, cy - 3, px + pad + 100, cy + 19), 9.8f, P.ef ? 800 : 650, P.text, DWRITE_TEXT_ALIGNMENT_LEADING, false);
        D2D1_RECT_F badge{px + panelW - pad - 52, cy - 2, px + panelW - pad, cy + 14};
        if (P.ef) RoundRectBg(badge, 2, P.card, P.border, 1.0f); else FillRound(badge, 8, P.successSoft);
        Text("● 已连接", badge, 7.8f, P.ef ? 700 : 600, P.ef ? P.text : goodCol, DWRITE_TEXT_ALIGNMENT_CENTER, false);

        // mini action buttons
        D2D1_RECT_F rb1{px + panelW - pad - 108, cy + 26, px + panelW - pad - 54, cy + 43};
        D2D1_RECT_F rb2{px + panelW - pad - 49, cy + 26, px + panelW - pad, cy + 43};
        if (P.ef) { RoundRectBg(rb1, 2, P.card, P.border, 1.0f); RoundRectBg(rb2, 2, P.card, P.border, 1.0f); }
        else { RoundRectBg(rb1, 6, Mk(0xfffaf2), Mk(0xf0dcc0), 1.0f); RoundRectBg(rb2, 6, P.card, P.border, 1.0f); }
        Text("网络急救", rb1, 8.0f, P.ef ? 700 : 500, P.ef ? P.text : Mk(0xa16207), DWRITE_TEXT_ALIGNMENT_CENTER, false);
        Text("收进托盘", rb2, 8.0f, 500, P.text2, DWRITE_TEXT_ALIGNMENT_CENTER, false);
        Text("所有网站都打不开？", D2D1::RectF(px + pad, cy + 28, px + panelW - pad - 114, cy + 44), 9.2f, P.ef ? 700 : 600, P.text, DWRITE_TEXT_ALIGNMENT_LEADING, false);

        // alert box
        D2D1_RECT_F alert{px + pad, py + 72, px + panelW - pad, py + 114};
        if (P.ef) RoundRectBg(alert, 2, P.warnSoft, Mk(0xD9B97A), 1.0f); else RoundRectBg(alert, 8, P.warnSoft, Mk(0xf5e5c8), 1.0f);
        Circle(alert.left + 15, alert.top + 21, 6.5f, P.warn);
        Text("!", D2D1::RectF(alert.left + 9, alert.top + 12, alert.left + 21, alert.top + 31), 9.5f, 800, Mk(0xffffff), DWRITE_TEXT_ALIGNMENT_CENTER, false);
        Text("代理设置残留时，一键清除即可恢复", D2D1::RectF(alert.left + 28, alert.top + 9, alert.right - 8, alert.top + 24), 8.6f, P.ef ? 700 : 600, P.warn, DWRITE_TEXT_ALIGNMENT_LEADING, false);
        Text("不用重开程序，不影响浏览器数据", D2D1::RectF(alert.left + 28, alert.top + 22, alert.right - 8, alert.top + 38), 8.0f, 400, P.text2, DWRITE_TEXT_ALIGNMENT_LEADING, false);

        float fy = py + 126;
        Text("代理残留", D2D1::RectF(px + pad, fy, px + pad + 52, fy + 18), 8.2f, 400, P.text3, DWRITE_TEXT_ALIGNMENT_LEADING, false);
        Text("→", D2D1::RectF(px + pad + 50, fy, px + pad + 66, fy + 18), 8.2f, 400, P.text3, DWRITE_TEXT_ALIGNMENT_CENTER, false);
        Text("一键清除", D2D1::RectF(px + pad + 64, fy, px + pad + 116, fy + 18), 8.2f, 400, P.text3, DWRITE_TEXT_ALIGNMENT_LEADING, false);
        Text("→", D2D1::RectF(px + pad + 114, fy, px + pad + 130, fy + 18), 8.2f, 400, P.text3, DWRITE_TEXT_ALIGNMENT_CENTER, false);
        Text("恢复上网", D2D1::RectF(px + pad + 128, fy, px + pad + 190, fy + 18), 8.2f, P.ef ? 700 : 600, goodCol, DWRITE_TEXT_ALIGNMENT_LEADING, false);
    } else {
        float cy = py + 12;
        D2D1_RECT_F logo{px + pad, cy - 1, px + pad + 18, cy + 17};
        if (P.ef) { RoundRectBg(logo, 2, P.text, P.text, 0); FillBolt(px + pad + 9, cy + 8, 11, P.primarySoft); }
        else { FillRound(logo, 5, P.primary); FillBolt(px + pad + 9, cy + 8, 11, Mk(0xffffff)); }
        Text("网络加速器", D2D1::RectF(px + pad + 23, cy - 3, px + pad + 100, cy + 19), 9.8f, P.ef ? 800 : 650, P.text, DWRITE_TEXT_ALIGNMENT_LEADING, false);
        D2D1_RECT_F rb1{px + panelW - pad - 54, cy - 2, px + panelW - pad, cy + 15};
        if (P.ef) RoundRectBg(rb1, 2, P.card, P.border, 1.0f); else RoundRectBg(rb1, 6, P.card, P.border, 1.0f);
        Text("收进托盘", rb1, 8.0f, 500, P.text2, DWRITE_TEXT_ALIGNMENT_CENTER, false);

        // flow row
        float fy = py + 42;
        float fx = px + pad;
        drawMiniStepBox(fx, fy, 64, "点 × 或 Alt+F4");
        Text("→", D2D1::RectF(fx + 64, fy + 6, fx + 76, fy + 22), 9.0f, 400, P.text3, DWRITE_TEXT_ALIGNMENT_CENTER, false);
        drawMiniStepBox(fx + 76, fy, 72, "收进右下角托盘");
        Text("→", D2D1::RectF(fx + 148, fy + 6, fx + 160, fy + 22), 9.0f, 400, P.text3, DWRITE_TEXT_ALIGNMENT_CENTER, false);
        drawMiniStepBox(fx + 160, fy, cw - 160, "加速继续跑");

        // tray menu mock
        float my = py + 82;
        D2D1_RECT_F menu{px + pad, my, px + panelW - pad, py + panelH - 24};
        if (P.ef) RoundRectBg(menu, 2, P.card, P.border, 1.2f); else RoundRectBg(menu, 8, P.card, Mk(0xe3eaf5), 1.0f);
        Text("● 加速中", D2D1::RectF(menu.left + 8, menu.top + 5, menu.left + 70, menu.top + 20), 8.4f, P.ef ? 700 : 600, P.text3, DWRITE_TEXT_ALIGNMENT_LEADING, false);
        Line(menu.left + 5, menu.top + 23, menu.right - 5, menu.top + 23, Mk(0xe8eef7), 1.0f);
        Text("显示主界面", D2D1::RectF(menu.left + 8, menu.top + 27, menu.left + 76, menu.top + 43), 8.6f, 500, P.text, DWRITE_TEXT_ALIGNMENT_LEADING, false);
        Text("网络急救（清除代理残留）", D2D1::RectF(menu.left + 8, menu.top + 44, menu.right - 8, menu.top + 60), 8.6f, 500, P.text, DWRITE_TEXT_ALIGNMENT_LEADING, false);
        Text("退出程序", D2D1::RectF(menu.left + 8, menu.top + 61, menu.left + 100, menu.top + 78), 8.6f, 500, P.text, DWRITE_TEXT_ALIGNMENT_LEADING, false);
        D2D1_RECT_F pill{menu.left + 78, menu.top + 28, menu.left + 118, menu.top + 42};
        if (P.ef) RoundRectBg(pill, 2, P.primarySoft, P.border, 1.0f); else FillRound(pill, 7, P.primarySoft);
        Text("右键", pill, 7.8f, 600, P.text, DWRITE_TEXT_ALIGNMENT_CENTER, false);
        Text("双击托盘图标可重新打开界面", D2D1::RectF(px + pad, py + panelH - 18, px + panelW - pad, py + panelH - 4), 7.8f, 400, P.text3, DWRITE_TEXT_ALIGNMENT_LEADING, false);
    }
}

void Ui::drawMiniStepBox(float x, float y, float w, const std::string& label) {
    const Pal& P = pal_;
    D2D1_RECT_F r{x, y, x + w, y + 24};
    if (P.ef) RoundRectBg(r, 2, P.card, P.border, 1.0f);
    else RoundRectBg(r, 6, Mk(0xf4f8ff), Mk(0xdbe6f7), 1.0f);
    Text(label, r, 8.2f, P.ef ? 700 : 500, P.text, DWRITE_TEXT_ALIGNMENT_CENTER, false);
}

// ---------------------------------------------------------------- tour

void Ui::openTour() {
    tourOpen_ = true;
    tourStep_ = 0;
    prefs_.tourDone = true;
    SavePrefs(prefs_);
    refreshStatus();
}
void Ui::closeTour() {
    if (!tourOpen_) return;
    tourOpen_ = false;
    refreshStatus();
}
void Ui::tourNext() {
    if (!tourOpen_) return;
    if (tourStep_ >= 4) { closeTour(); return; }
    tourStep_++;
    refreshStatus();
}
void Ui::tourPrev() {
    if (!tourOpen_) return;
    if (tourStep_ > 0) {
        tourStep_--;
        refreshStatus();
    }
}

void Ui::drawTourDotsAt(float x, float y) {
    const Pal& P = pal_;
    for (int i = 0; i < 5; i++) {
        bool active = i == tourStep_;
        float cx = x + i * 14 + (active ? 6 : 3);
        if (active) {
            D2D1_RECT_F r{cx - 9, y - 3, cx + 9, y + 3};
            FillRound(r, 3, P.ef ? P.text : P.primary);
            AddHit(D2D1::RectF(cx - 11, y - 10, cx + 11, y + 10), Hid::TourDot, "", i);
        } else {
            if (P.ef) FillRect(D2D1::RectF(cx - 3, y - 3, cx + 3, y + 3), Mk(0xD9D9D6));
            else FillRound(D2D1::RectF(cx - 3, y - 3, cx + 3, y + 3), 3, Mk(0xD7E0EC));
            AddHit(D2D1::RectF(cx - 8, y - 8, cx + 8, y + 8), Hid::TourDot, "", i);
        }
    }
}

void Ui::drawTour(float w, float h) {
    if (!tourOpen_) return;
    const Pal& P = pal_;
    activeClipValid_ = true;
    MakeRect(activeClip_, 0, 0, w, h);
    FillRect(D2D1::RectF(0, 0, w, h), P.ef ? Mk(0x161616, 0.48f) : Mk(0x0f172a, 0.34f));
    AddHit(D2D1::RectF(0, 0, w, h), Hid::TourBackdrop);

    float dw = std::min(780.0f, w - 44.0f);
    float dh = std::min(440.0f, h - 24.0f);
    if (dw < 600) dw = 600;
    float dx = (w - dw) * 0.5f, dy = (h - dh) * 0.5f;
    D2D1_RECT_F dlg{dx, dy, dx + dw, dy + dh};
    AddHit(dlg, Hid::Block); // dialog swallows backdrop clicks

    if (P.ef) {
        FillRound(D2D1::RectF(dlg.left + 8, dlg.top + 8, dlg.right + 8, dlg.bottom + 8), 2, Mk(0x161616));
        RoundRectBg(dlg, 2, P.card, P.border, 2.0f);
    } else {
        FillRound(D2D1::RectF(dlg.left + 4, dlg.top + 16, dlg.right - 4, dlg.bottom + 16), 20, Mk(0x0f172a, 0.10f));
        FillRound(D2D1::RectF(dlg.left + 2, dlg.top + 6, dlg.right - 2, dlg.bottom + 6), 18, Mk(0x0f172a, 0.08f));
        RoundRectBg(dlg, 18, P.card, P.border, 1.0f);
    }

    // progress bar
    float frac = (tourStep_ + 1) / 5.0f;
    float progL = dx + 2, progR = dx + dw - 2, progT = dy + 2.4f, progB = dy + 5.4f;
    FillRect(D2D1::RectF(progL, progT, progR, progB), P.ef ? Mk(0xD9D9D6) : P.borderSoft);
    FillRect(D2D1::RectF(progL, progT, progL + (progR - progL) * frac, progB), P.ef ? P.text : P.primary);

    // left visual pane
    float paneW = 300.0f;
    D2D1_RECT_F pane{dx + 1, dy + 6, dx + paneW, dy + dh - 1};
    FillRound(pane, P.ef ? 1.0f : 17.0f, P.ef ? Mk(0xF4F4F2) : Mk(0xf1f6ff));
    FillRect(D2D1::RectF(pane.right - 18, pane.top, pane.right, pane.bottom), P.ef ? Mk(0xF4F4F2) : Mk(0xf1f6ff));
    Line(pane.right, dy + 6, pane.right, dy + dh - 1, P.ef ? P.border : P.border, P.ef ? 2.0f : 1.0f);
    Text("界面示例", D2D1::RectF(pane.left + 14, pane.bottom - 24, pane.right - 14, pane.bottom - 8), 9.0f, 400, P.text3, DWRITE_TEXT_ALIGNMENT_TRAILING, false);
    drawMiniVisual(tourStep_, D2D1::RectF(pane.left + 22, pane.top + 18, pane.right - 22, pane.bottom - 34));

    // right content
    float cx = dx + paneW + 28;
    float cr = dx + dw - 30;
    float cwid = cr - cx;
    float cy = dy + 32;
    std::string kicker = Fmt("快速上手 · %02d / 05", tourStep_ + 1);
    Text(kicker, D2D1::RectF(cx, cy, cr, cy + 18), 10.6f, 700, P.ef ? P.text2 : P.primary, DWRITE_TEXT_ALIGNMENT_LEADING, false);
    cy += 22;
    const auto& steps = TourSteps();
    const TourStep& ts = steps[tourStep_];
    float th = MeasureText(ts.title, cwid, 21.0f, P.ef ? 900 : 660);
    Text(ts.title, D2D1::RectF(cx, cy, cr, cy + th + 2), 21.0f, P.ef ? 900 : 660, P.text, DWRITE_TEXT_ALIGNMENT_LEADING, true);
    cy += th + 9;
    float dh2 = MeasureText(ts.desc, cwid, 13.0f, 400);
    Text(ts.desc, D2D1::RectF(cx, cy, cr, cy + dh2 + 2), 13.0f, 400, P.text2, DWRITE_TEXT_ALIGNMENT_LEADING, true);
    cy += dh2 + 13;
    // note box
    float nw = TextWidth(ts.note, 11.8f, 400);
    float ninner = cwid - 24;
    float nh = (nw + 2 > ninner) ? MeasureText(ts.note, ninner, 11.8f, 400) + 16 : 34;
    D2D1_RECT_F nr{cx, cy, cr, cy + nh};
    if (P.ef) {
        FillRect(nr, P.primarySoft);
        FillRect(D2D1::RectF(nr.left, nr.top, nr.left + 4, nr.bottom), P.text);
    } else {
        FillRound(nr, 7, Mk(0xf7faff));
        FillRound(D2D1::RectF(nr.left, nr.top, nr.left + 3, nr.bottom), 1.5f, Mk(0xbfdbfe));
    }
    Text(ts.note, D2D1::RectF(cx + 12, cy + (nh - MeasureText(ts.note, ninner, 11.8f, 400)) * 0.5f, cr - 10, cy + nh), 11.8f, P.ef ? 700 : 400, P.ef ? P.text : P.text2, DWRITE_TEXT_ALIGNMENT_LEADING, true);

    // close button
    D2D1_RECT_F rc{dx + dw - 44, dy + 13, dx + dw - 14, dy + 43};
    bool hovClose = hoverId_ == Hid::TourClose;
    if (P.ef) RoundRectBg(rc, 2, hovClose ? P.primarySoft : P.card, P.border, 1.5f);
    else RoundRectBg(rc, 8, hovClose ? Mk(0xe8eef7) : Mk(0xf6f8fb), P.border, 1.0f);
    Text("×", rc, 19.0f, P.ef ? 700 : 400, P.text2, DWRITE_TEXT_ALIGNMENT_CENTER, false);
    AddHit(rc, Hid::TourClose);

    // footer: dots, skip, prev, next, hint
    float btnH = 36;
    float btnY = dy + dh - 56;
    drawTourDotsAt(cx, btnY + btnH * 0.5f);
    float nextW = tourStep_ == 4 ? 100 : 92;
    D2D1_RECT_F rNext{cr - nextW, btnY, cr, btnY + btnH};
    Button(rNext, tourStep_ == 4 ? "开始使用" : "下一步", 1, Hid::TourNext);
    if (tourStep_ > 0) {
        float pw = 78;
        D2D1_RECT_F rPrev{rNext.left - 8 - pw, btnY, rNext.left - 8, btnY + btnH};
        Button(rPrev, "上一步", 0, Hid::TourPrev);
        float sw = TextWidth("跳过引导", 12.2f, 500) + 10;
        D2D1_RECT_F rSkip{rPrev.left - 6 - sw, btnY, rPrev.left - 6, btnY + btnH};
        Button(rSkip, "跳过引导", 5, Hid::TourSkip);
    } else {
        float sw = TextWidth("跳过引导", 12.2f, 500) + 10;
        D2D1_RECT_F rSkip{rNext.left - 8 - sw, btnY, rNext.left - 8, btnY + btnH};
        Button(rSkip, "跳过引导", 5, Hid::TourSkip);
    }
    Text("← → 切换 · Esc 关闭", D2D1::RectF(cx, dy + dh - 24, cr - 120, dy + dh - 8), 10.5f, 400, Mk(0xa5b1c2), DWRITE_TEXT_ALIGNMENT_LEADING, false);
    activeClipValid_ = false;
}

// ---------------------------------------------------------------- desktop floating ball (v1.7.1 parity)

void Ui::clampFloatPos(int x, int y, int* ox, int* oy) const {
    int sw = MulDiv(76, (int)(floatDpi_ ? floatDpi_ : 96), 96);
    int sh = MulDiv(84, (int)(floatDpi_ ? floatDpi_ : 96), 96);
    POINT center{ x + sw / 2, y + sh / 2 };
    HMONITOR mon = MonitorFromPoint(center, MONITOR_DEFAULTTONEAREST);
    RECT wa{ 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (mon && GetMonitorInfoW(mon, &mi)) wa = mi.rcWork;
    int minX = wa.left, maxX = wa.right - sw;
    int minY = wa.top, maxY = wa.bottom - sh;
    if (maxX < minX) maxX = minX;
    if (maxY < minY) maxY = minY;
    *ox = std::max(minX, std::min(x, maxX));
    *oy = std::max(minY, std::min(y, maxY));
}

bool Ui::createFloat() {
    if (floatHwnd_) return true;
    if (!initGraphics()) return false;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = &Ui::FloatWndProc;
    wc.hInstance = hInst_;
    wc.hCursor = LoadCursorW(nullptr, IDC_HAND);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kFloatClassName;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    floatDpi_ = dpi_ ? dpi_ : 96;
    if (hwnd_) {
        HMODULE u32 = GetModuleHandleW(L"user32.dll");
        typedef UINT(WINAPI * GetDpiForWindowFn)(HWND);
        GetDpiForWindowFn fn = u32 ? (GetDpiForWindowFn)GetProcAddress(u32, "GetDpiForWindow") : nullptr;
        if (fn) {
            UINT d = fn(hwnd_);
            if (d >= 48) floatDpi_ = d;
        }
    }
    int sw = MulDiv(76, (int)floatDpi_, 96), sh = MulDiv(84, (int)floatDpi_, 96);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    HMONITOR pri = MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
    if (!pri || !GetMonitorInfoW(pri, &mi)) {
        RECT wa{};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
        mi.rcWork = wa;
    }
    const RECT& wa = mi.rcWork;
    int x = prefs_.hasFloatPos ? prefs_.floatX : (wa.right - sw - MulDiv(16, (int)floatDpi_, 96));
    int y = prefs_.hasFloatPos ? prefs_.floatY : (wa.top + ((wa.bottom - wa.top) - sh) / 2);
    int cx = x, cy = y;
    clampFloatPos(x, y, &cx, &cy);
    floatHwnd_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                 kFloatClassName, L"网络加速器 · 悬浮球", WS_POPUP,
                                 cx, cy, sw, sh, nullptr, nullptr, hInst_, this);
    if (!floatHwnd_) return false;
    SetWindowPos(floatHwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    floatState_.clear();
    floatSkin_.clear();
    updateFloatState(true);
    return true;
}

void Ui::destroyFloat() {
    if (!floatHwnd_) return;
    HWND h = floatHwnd_;
    floatHwnd_ = nullptr;
    DestroyWindow(h);
}

void Ui::setFloatEnabled(bool on) {
    prefs_.floatEnabled = on;
    SavePrefs(prefs_);
    if (on) {
        if (!floatHwnd_) createFloat();
        if (floatHwnd_) {
            updateFloatState(true);
            SetWindowPos(floatHwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
            ShowWindow(floatHwnd_, SW_SHOWNOACTIVATE);
        }
    } else {
        floatPressing_ = false;
        floatDragging_ = false;
        destroyFloat();
    }
    if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
}

void Ui::updateFloatState(bool force) {
    std::string state = FloatStateOf(st_);
    std::string skin = prefs_.ef ? "ef" : "classic";
    if (!force && state == floatState_ && skin == floatSkin_) return;
    floatState_ = state;
    floatSkin_ = skin;
    if (!floatHwnd_) return;
    std::wstring title = std::wstring(L"网络加速器 · ") + W(FloatStateLabel(state));
    SetWindowTextW(floatHwnd_, title.c_str());
    drawFloat();
}

void Ui::saveFloatPosition() {
    if (!floatHwnd_) return;
    RECT r{};
    if (!GetWindowRect(floatHwnd_, &r)) return;
    int x = r.left, y = r.top;
    clampFloatPos(r.left, r.top, &x, &y);
    if (x != r.left || y != r.top) {
        SetWindowPos(floatHwnd_, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    prefs_.floatX = x;
    prefs_.floatY = y;
    prefs_.hasFloatPos = true;
    SavePrefs(prefs_);
}

void Ui::drawFloat() {
    if (!floatHwnd_ || !initGraphics()) return;
    RECT wr{};
    if (!GetWindowRect(floatHwnd_, &wr)) return;
    int sw = wr.right - wr.left, sh = wr.bottom - wr.top;
    if (sw <= 0 || sh <= 0) return;

    HDC screenDC = GetDC(nullptr);
    if (!screenDC) return;
    HDC memDC = CreateCompatibleDC(screenDC);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = sw;
    bi.bmiHeader.biHeight = -sh;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(screenDC, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!memDC || !dib) {
        if (dib) DeleteObject(dib);
        if (memDC) DeleteDC(memDC);
        ReleaseDC(nullptr, screenDC);
        return;
    }
    HGDIOBJ oldBmp = SelectObject(memDC, dib);

    D2D1_RENDER_TARGET_PROPERTIES rp = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f, D2D1_RENDER_TARGET_USAGE_NONE, D2D1_FEATURE_LEVEL_DEFAULT);
    ID2D1DCRenderTarget* dcRt = nullptr;
    HRESULT hrCreate = d2d_->CreateDCRenderTarget(&rp, &dcRt);
    if (FAILED(hrCreate) || !dcRt) Log("[float] CreateDCRenderTarget failed hr=0x%08lx", (unsigned long)hrCreate);
    if (SUCCEEDED(hrCreate) && dcRt) {
        RECT bind{ 0, 0, sw, sh };
        HRESULT hrBind = dcRt->BindDC(memDC, &bind);
        if (FAILED(hrBind)) Log("[float] BindDC failed hr=0x%08lx", (unsigned long)hrBind);
        if (SUCCEEDED(hrBind)) {
            dcRt->SetDpi((float)(floatDpi_ ? floatDpi_ : 96), (float)(floatDpi_ ? floatDpi_ : 96));
            dcRt->BeginDraw();
            dcRt->SetTransform(D2D1::Matrix3x2F::Identity());
            dcRt->Clear(D2D1::ColorF(0, 0, 0, 0));

            auto mkBrush = [&](Clr c) -> ID2D1SolidColorBrush* {
                ID2D1SolidColorBrush* b = nullptr;
                if (SUCCEEDED(dcRt->CreateSolidColorBrush(D2D1::ColorF(c.r, c.g, c.b, c.a), &b))) return b;
                return nullptr;
            };
            auto fillEllipse = [&](float cx, float cy, float rx, float ry, Clr c) {
                ID2D1SolidColorBrush* b = mkBrush(c);
                if (b) { dcRt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rx, ry), b); b->Release(); }
            };
            auto strokeEllipse = [&](float cx, float cy, float rx, float ry, Clr c, float w) {
                ID2D1SolidColorBrush* b = mkBrush(c);
                if (b) { dcRt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rx, ry), b, w); b->Release(); }
            };
            auto fillRound = [&](D2D1_RECT_F r, float rad, Clr c) {
                ID2D1SolidColorBrush* b = mkBrush(c);
                if (b) { dcRt->FillRoundedRectangle(D2D1::RoundedRect(r, rad, rad), b); b->Release(); }
            };
            auto strokeRound = [&](D2D1_RECT_F r, float rad, Clr c, float w) {
                ID2D1SolidColorBrush* b = mkBrush(c);
                if (b) { dcRt->DrawRoundedRectangle(D2D1::RoundedRect(r, rad, rad), b, w); b->Release(); }
            };

            const bool ef = prefs_.ef;
            const std::string st = floatState_.empty() ? std::string(FloatStateOf(st_)) : floatState_;
            Clr ring, dot, halo, labelBg, labelTx;
            if (!ef) {
                if (st == "on") { ring = Mk(0x22c55e); dot = Mk(0x22c55e); halo = Mk(0x22c55e, 0.24f); }
                else if (st == "testing") { ring = Mk(0x3b82f6); dot = Mk(0x3b82f6); halo = Mk(0x3b82f6, 0.26f); }
                else if (st == "paused") { ring = Mk(0xf59e0b); dot = Mk(0xf59e0b); halo = Mk(0xf59e0b, 0.24f); }
                else if (st == "bad") { ring = Mk(0xef4444); dot = Mk(0xef4444); halo = Mk(0xef4444, 0.28f); }
                else { ring = Mk(0xcbd5e1); dot = Mk(0x94a3b8); halo = Mk(0x94a3b8, 0.18f); }
                labelBg = (st == "bad") ? Mk(0xb91c1c, floatHover_ ? 0.98f : 0.94f) : Mk(0x0f172a, floatHover_ ? 0.96f : 0.88f);
                labelTx = Mk(0xffffff);
            } else {
                if (st == "on") { ring = Mk(0xFFFA00); dot = Mk(0xFFFA00); halo = Mk(0xFFFA00, 0.30f); }
                else if (st == "testing") { ring = Mk(0x38bdf8); dot = Mk(0x38bdf8); halo = Mk(0x38bdf8, 0.30f); }
                else if (st == "paused") { ring = Mk(0xfb923c); dot = Mk(0xfb923c); halo = Mk(0xfb923c, 0.30f); }
                else if (st == "bad") { ring = Mk(0xef4444); dot = Mk(0xef4444); halo = Mk(0xef4444, 0.32f); }
                else { ring = Mk(0x9ca3af); dot = Mk(0x9ca3af); halo = Mk(0x9ca3af, 0.24f); }
                labelBg = (st == "bad") ? Mk(0xef4444) : Mk(0xFFFA00);
                labelTx = (st == "bad") ? Mk(0xffffff) : Mk(0x161616);
            }

            // 1) soft drop shadow under the ball (box-shadow: 0 5px 14px)
            Clr shCol = ef ? Mk(0x000000, 0.30f) : Mk(0x0f172a, 0.20f);
            for (int i = 0; i < 5; i++) {
                float rad = 41.0f - i * 2.8f;
                fillEllipse(38.0f, 40.0f, rad, rad, Clr{ shCol.r, shCol.g, shCol.b, shCol.a * 0.06f });
            }
            // 2) halo (5px) + ring (2px): identical circular geometry for both skins
            fillEllipse(38.0f, 35.0f, 32.0f, 32.0f, halo);
            fillEllipse(38.0f, 35.0f, 29.0f, 29.0f, ring);
            // 3) ball (54x54): only fill/border colours differ between skins
            if (ef) {
                fillEllipse(38.0f, 35.0f, 27.0f, 27.0f, Mk(0x161616));
                strokeEllipse(38.0f, 35.0f, 26.5f, 26.5f, Mk(0x161616), 1.0f);
            } else {
                fillEllipse(38.0f, 35.0f, 27.0f, 27.0f, Mk(0xffffff, 0.96f));
                strokeEllipse(38.0f, 35.0f, 26.5f, 26.5f, Mk(0x0f172a, 0.10f), 1.0f);
            }
            // 4) inner mark (36x36)
            if (!ef) {
                // subtle inner drop shadow + blue gradient
                fillEllipse(38.0f, 36.2f, 18.0f, 18.0f, Mk(0x1d4ed8, 0.18f));
                D2D1_GRADIENT_STOP stops[2];
                stops[0].position = 0.0f; stops[0].color = D2D1::ColorF(0x3b82f6);
                stops[1].position = 1.0f; stops[1].color = D2D1::ColorF(0x1d4ed8);
                ID2D1GradientStopCollection* gsc = nullptr;
                if (SUCCEEDED(dcRt->CreateGradientStopCollection(stops, 2, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP, &gsc)) && gsc) {
                    ID2D1LinearGradientBrush* lb = nullptr;
                    D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES lp = D2D1::LinearGradientBrushProperties(
                        D2D1::Point2F(25.0f, 22.0f), D2D1::Point2F(51.0f, 48.0f));
                    if (SUCCEEDED(dcRt->CreateLinearGradientBrush(&lp, nullptr, gsc, &lb)) && lb) {
                        dcRt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(38.0f, 35.0f), 18.0f, 18.0f), lb);
                        lb->Release();
                    }
                    gsc->Release();
                }
            } else {
                fillEllipse(38.0f, 35.0f, 18.0f, 18.0f, Mk(0xFFFA00));
            }
            // 5) lightning bolt (17x19 from the SVG path)
            {
                static const float svg[6][2] = {
                    {14.8f, 1.2f}, {4.4f, 14.1f}, {10.5f, 14.1f},
                    {8.4f, 24.8f}, {19.6f, 10.6f}, {13.2f, 10.6f}
                };
                float sc = 17.0f / 24.0f;
                float ox = 38.0f - 17.0f * 0.5f;
                float oy = 35.0f - (26.0f * sc) * 0.5f;
                D2D1_POINT_2F pts[6];
                for (int i = 0; i < 6; i++) {
                    pts[i].x = ox + svg[i][0] * sc;
                    pts[i].y = oy + svg[i][1] * sc;
                }
                ID2D1PathGeometry* g = nullptr;
                if (SUCCEEDED(d2d_->CreatePathGeometry(&g)) && g) {
                    ID2D1GeometrySink* sink = nullptr;
                    if (SUCCEEDED(g->Open(&sink)) && sink) {
                        sink->BeginFigure(pts[0], D2D1_FIGURE_BEGIN_FILLED);
                        sink->AddLines(&pts[1], 5);
                        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                        sink->Close();
                        sink->Release();
                        ID2D1SolidColorBrush* b = mkBrush(ef ? Mk(0x161616) : Mk(0xffffff));
                        if (b) { dcRt->FillGeometry(g, b); b->Release(); }
                    }
                    g->Release();
                }
            }
            // 6) status dot (11x11, bottom-right of ball)
            {
                Clr dotBorder = ef ? Mk(0x161616) : Mk(0xffffff);
                fillEllipse(60.5f, 58.6f, 5.5f, 5.5f, Mk(0x0f172a, 0.14f));
                fillEllipse(60.5f, 57.5f, 5.5f, 5.5f, dotBorder);
                fillEllipse(60.5f, 57.5f, 3.5f, 3.5f, dot);
            }
            // 7) status pill (height 17, bottom 0, horizontally centred)
            {
                const char* label = FloatStateLabel(st);
                float weight = ef ? 800.0f : 600.0f;
                float tw = TextWidth(label, 9.5f, (int)weight);
                float pw = tw + 16.0f;
                float px = 38.0f - pw * 0.5f;
                float py = 84.0f - 17.0f;
                D2D1_RECT_F pr = D2D1::RectF(px, py, px + pw, py + 17.0f);
                if (ef) {
                    fillRound(pr, 8.5f, labelBg);
                    strokeRound(D2D1::RectF(pr.left + 0.75f, pr.top + 0.75f, pr.right - 0.75f, pr.bottom - 0.75f), 7.75f, Mk(0x161616), 1.5f);
                } else {
                    fillRound(pr, 8.5f, labelBg);
                }
                IDWriteTextFormat* lf = nullptr;
                if (SUCCEEDED(dw_->CreateTextFormat(L"Microsoft YaHei UI", nullptr, (DWRITE_FONT_WEIGHT)(int)weight,
                        DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 9.5f, L"zh-CN", &lf)) && lf) {
                    lf->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                    lf->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                    lf->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                    std::wstring ws = W(label);
                    ID2D1SolidColorBrush* tb = mkBrush(labelTx);
                    if (tb) {
                        dcRt->DrawTextW(ws.c_str(), (UINT32)ws.size(), lf, pr, tb, D2D1_DRAW_TEXT_OPTIONS_CLIP, DWRITE_MEASURING_MODE_NATURAL);
                        tb->Release();
                    }
                    lf->Release();
                }
            }

            HRESULT hrEnd = dcRt->EndDraw();
            if (FAILED(hrEnd)) Log("[float] EndDraw failed hr=0x%08lx", (unsigned long)hrEnd);
            if (SUCCEEDED(hrEnd)) {
                POINT dst{ wr.left, wr.top };
                SIZE sz{ sw, sh };
                POINT src{ 0, 0 };
                BLENDFUNCTION bf{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
                BOOL okUlw = UpdateLayeredWindow(floatHwnd_, screenDC, &dst, &sz, memDC, &src, 0, &bf, ULW_ALPHA);
                if (!okUlw) Log("[float] UpdateLayeredWindow failed err=%lu", (unsigned long)GetLastError());
            }
        }
        dcRt->Release();
    }
    SelectObject(memDC, oldBmp);
    DeleteObject(dib);
    DeleteDC(memDC);
    ReleaseDC(nullptr, screenDC);
}

void Ui::showFloatMenu() {
    if (!floatHwnd_) return;
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, ID_FLOAT_SHOW, L"打开主界面");
    AppendMenuW(m, MF_STRING, ID_FLOAT_HIDE, L"隐藏悬浮球（可在主界面重新开启）");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, ID_FLOAT_QUIT, L"退出程序（还原网络）");
    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(floatHwnd_);
    int cmd = (int)TrackPopupMenuEx(m, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, pt.x, pt.y, floatHwnd_, nullptr);
    DestroyMenu(m);
    PostMessageW(floatHwnd_, WM_NULL, 0, 0);
    if (cmd == ID_FLOAT_SHOW) {
        showWindow();
    } else if (cmd == ID_FLOAT_HIDE) {
        // 交回主窗口消息循环处理，避免在悬浮球自己的消息过程里销毁自身
        if (hwnd_) PostMessageW(hwnd_, WM_COMMAND, ID_TRAY_FLOAT, 0);
    } else if (cmd == ID_FLOAT_QUIT) {
        // 走主窗口 WM_CLOSE：完整还原网络、移除托盘与悬浮球后再退出
        if (hwnd_) PostMessageW(hwnd_, WM_CLOSE, 0, 0);
    }
}

LRESULT CALLBACK Ui::FloatWndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    Ui* self = (Ui*)GetWindowLongPtrW(h, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
        CREATESTRUCTW* cs = (CREATESTRUCTW*)lp;
        self = (Ui*)cs->lpCreateParams;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)self);
        if (self) self->floatHwnd_ = h;
        return DefWindowProcW(h, msg, wp, lp);
    }
    if (!self) return DefWindowProcW(h, msg, wp, lp);
    return self->handleFloatMessage(h, msg, wp, lp);
}

LRESULT Ui::handleFloatMessage(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_ERASEBKGND:
        return 1;
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            SetCursor(LoadCursorW(nullptr, floatDragging_ ? IDC_SIZEALL : IDC_HAND));
            return TRUE;
        }
        break;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(h, &ps);
        EndPaint(h, &ps);
        drawFloat();
        return 0;
    }
    case WM_LBUTTONDOWN:
        SetCapture(h);
        floatPressing_ = true;
        floatDragging_ = false;
        GetCursorPos(&floatDragCursor_);
        GetWindowRect(h, &floatDragRect_);
        return 0;
    case WM_MOUSEMOVE: {
        if (floatPressing_) {
            POINT c{};
            GetCursorPos(&c);
            int dx = c.x - floatDragCursor_.x;
            int dy = c.y - floatDragCursor_.y;
            int th = MulDiv(4, (int)(floatDpi_ ? floatDpi_ : 96), 96);
            if (!floatDragging_ && (long long)dx * dx + (long long)dy * dy > (long long)th * th) {
                floatDragging_ = true;
                floatHover_ = false;
            }
            if (floatDragging_) {
                int nx = floatDragRect_.left + dx;
                int ny = floatDragRect_.top + dy;
                int cx = nx, cy = ny;
                clampFloatPos(nx, ny, &cx, &cy);
                SetWindowPos(h, nullptr, cx, cy, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
                return 0;
            }
        } else if (!floatCursorTracked_) {
            TRACKMOUSEEVENT tme{};
            tme.cbSize = sizeof(tme);
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = h;
            if (TrackMouseEvent(&tme)) {
                floatCursorTracked_ = true;
                if (!floatHover_) { floatHover_ = true; drawFloat(); }
            }
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        floatCursorTracked_ = false;
        if (floatHover_) { floatHover_ = false; drawFloat(); }
        return 0;
    case WM_LBUTTONUP:
        if (!floatPressing_) return 0;
        {
            // ReleaseCapture 会同步触发 WM_CAPTURECHANGED，必须在它之前记住这次是单击还是拖动
            bool wasDrag = floatDragging_;
            floatPressing_ = false;
            floatDragging_ = false;
            ReleaseCapture();
            if (wasDrag) saveFloatPosition();
            else toggleMainWindow();
        }
        return 0;
    case WM_CAPTURECHANGED:
        floatPressing_ = false;
        floatDragging_ = false;
        return 0;
    case WM_RBUTTONUP:
        showFloatMenu();
        return 0;
    case WM_CONTEXTMENU:
        showFloatMenu();
        return 0;
    case WM_DPICHANGED: {
        floatDpi_ = HIWORD(wp) ? HIWORD(wp) : 96;
        RECT* sug = (RECT*)lp;
        if (sug) {
            SetWindowPos(h, nullptr, sug->left, sug->top, sug->right - sug->left, sug->bottom - sug->top, SWP_NOZORDER | SWP_NOACTIVATE);
        }
        drawFloat();
        return 0;
    }
    case WM_NCDESTROY:
        if (floatHwnd_ == h) floatHwnd_ = nullptr;
        floatPressing_ = false;
        floatDragging_ = false;
        return DefWindowProcW(h, msg, wp, lp);
    default:
        break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

// ---------------------------------------------------------------- tray

bool Ui::addTray() {
    if (!hwnd_) return false;
    NOTIFYICONDATAW n{};
    n.cbSize = sizeof(n);
    n.hWnd = hwnd_;
    n.uID = ID_TRAY_ICON;
    n.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    n.uCallbackMessage = WM_APP_TRAY;
    n.hIcon = hIconSmall_ ? hIconSmall_ : hIconBig_;
    std::wstring tip = L"网络加速器 · 加速中";
    wcsncpy(n.szTip, tip.c_str(), 127);
    n.szTip[127] = 0;
    trayAdded_ = Shell_NotifyIconW(NIM_ADD, &n) != FALSE;
    trayTip_.clear();
    if (trayAdded_) updateTrayTip(true);
    return trayAdded_;
}
void Ui::removeTray() {
    if (!trayAdded_ || !hwnd_) return;
    NOTIFYICONDATAW n{};
    n.cbSize = sizeof(n);
    n.hWnd = hwnd_;
    n.uID = ID_TRAY_ICON;
    Shell_NotifyIconW(NIM_DELETE, &n);
    trayAdded_ = false;
}
void Ui::updateTrayTip(bool force) {
    if (!trayAdded_ || !hwnd_) return;
    bool on = st_.proxyRunning && st_.sysPointsToUs;
    bool bad = on && !st_.testRunning && st_.hasResult && !st_.test.ok;
    std::string tip = bad ? "网络加速器 · 连接异常" : (on ? "网络加速器 · 加速中" : "网络加速器 · 加速已暂停");
    if (!force && tip == trayTip_) return;
    trayTip_ = tip;
    NOTIFYICONDATAW n{};
    n.cbSize = sizeof(n);
    n.hWnd = hwnd_;
    n.uID = ID_TRAY_ICON;
    n.uFlags = NIF_TIP;
    std::wstring wt = W(tip);
    wcsncpy(n.szTip, wt.c_str(), 127);
    n.szTip[127] = 0;
    Shell_NotifyIconW(NIM_MODIFY, &n);
}
void Ui::trayNotify(const std::wstring& title, const std::wstring& text) {
    if (!trayAdded_ || !hwnd_) return;
    NOTIFYICONDATAW n{};
    n.cbSize = sizeof(n);
    n.hWnd = hwnd_;
    n.uID = ID_TRAY_ICON;
    n.uFlags = NIF_INFO;
    wcsncpy(n.szInfoTitle, title.c_str(), 63);
    n.szInfoTitle[63] = 0;
    wcsncpy(n.szInfo, text.c_str(), 255);
    n.szInfo[255] = 0;
    n.dwInfoFlags = NIIF_INFO;
    n.uTimeout = 10000;
    Shell_NotifyIconW(NIM_MODIFY, &n);
}
void Ui::trayRescue() {
    App::Get().restoreNetwork();
    refreshStatus();
    trayNotify(L"网络加速器", L"网络急救：已清除代理残留，请重新打开网页试试。");
}
void Ui::showTrayMenu() {
    if (!hwnd_) return;
    bool on = st_.proxyRunning && st_.sysPointsToUs;
    bool bad = on && !st_.testRunning && st_.hasResult && !st_.test.ok;
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING | MF_GRAYED, ID_TRAY_STATUS, bad ? L"● 连接异常" : (on ? L"● 加速中" : L"○ 加速已暂停"));
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, ID_TRAY_SHOW, L"显示主界面");
    AppendMenuW(m, MF_STRING, ID_TRAY_FLOAT, prefs_.floatEnabled ? L"隐藏桌面悬浮球" : L"显示桌面悬浮球");
    AppendMenuW(m, MF_STRING, ID_TRAY_RESCUE, L"网络急救（清除代理残留）");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, ID_TRAY_QUIT, L"退出程序");
    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd_);
    int cmd = (int)TrackPopupMenuEx(m, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, pt.x, pt.y, hwnd_, nullptr);
    DestroyMenu(m);
    PostMessageW(hwnd_, WM_NULL, 0, 0);
    if (cmd == ID_TRAY_SHOW) {
        showWindow();
    } else if (cmd == ID_TRAY_FLOAT) {
        setFloatEnabled(!prefs_.floatEnabled);
    } else if (cmd == ID_TRAY_RESCUE) {
        trayRescue();
    } else if (cmd == ID_TRAY_QUIT) {
        removeTray();
        App::Get().shutdown("TRAY_QUIT");
        DestroyWindow(hwnd_);
    }
}

void Ui::showWindow() {
    if (!hwnd_) return;
    if (IsIconic(hwnd_)) ShowWindow(hwnd_, SW_RESTORE);
    ShowWindow(hwnd_, SW_SHOWNORMAL);
    SetForegroundWindow(hwnd_);
    refreshStatus();
}
void Ui::toggleMainWindow() {
    if (!hwnd_) return;
    // 左键单击悬浮球：主窗口当前可见（且未最小化）→ 隐藏；否则 → 显示并置前。
    // 隐藏只收起窗口，不退出程序，加速继续在后台运行。
    if (IsWindowVisible(hwnd_) && !IsIconic(hwnd_)) {
        hideToTray();
    } else {
        showWindow();
    }
}
void Ui::hideToTray() {
    if (!hwnd_) return;
    if (tourOpen_) tourOpen_ = false;
    ShowWindow(hwnd_, SW_HIDE);
    // 悬浮球开着时不弹托盘气泡：气泡出现在右下角，会盖住并拦截悬浮球的点击
    if (!prefs_.floatEnabled && !trayTipShown_) {
        trayTipShown_ = true;
        trayNotify(L"网络加速器", L"已收进托盘，加速继续运行。双击托盘图标或重新打开程序可唤回；点主界面 × 可完全退出并还原网络。");
    }
}

// ---------------------------------------------------------------- window & messages

bool Ui::create(HINSTANCE hInst, bool isAutostart) {
    hInst_ = hInst;
    prefs_ = LoadPrefs();
    pal_ = MakePal(prefs_.ef);
    st_ = App::Get().status();
    dpi_ = 96;
    HDC hdc = GetDC(nullptr);
    if (hdc) {
        int sdpi = GetDeviceCaps(hdc, LOGPIXELSX);
        if (sdpi > 0) dpi_ = (UINT)sdpi;
        ReleaseDC(nullptr, hdc);
    }
    hIconBig_ = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(101), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0);
    hIconSmall_ = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(101), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = &Ui::WndProc;
    wc.hInstance = hInst;
    wc.hIcon = hIconBig_;
    wc.hIconSm = hIconSmall_;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kClassName;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    int pw = MulDiv(1180, (int)dpi_, 96), ph = MulDiv(900, (int)dpi_, 96);
    RECT wa{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int wx = wa.left + ((wa.right - wa.left) - pw) / 2;
    int wy = wa.top + ((wa.bottom - wa.top) - ph) / 2;
    if (wx < wa.left) wx = wa.left;
    if (wy < wa.top) wy = wa.top;
    hwnd_ = CreateWindowExW(0, kClassName, L"网络加速器", WS_OVERLAPPEDWINDOW, wx, wy, pw, ph, nullptr, nullptr, hInst, this);
    if (!hwnd_) return false;
    // pick up per-window DPI if available
    HMODULE u32 = GetModuleHandleW(L"user32.dll");
    if (u32) {
        typedef UINT(WINAPI * GetDpiForWindowFn)(HWND);
        GetDpiForWindowFn fn = (GetDpiForWindowFn)GetProcAddress(u32, "GetDpiForWindow");
        if (fn) {
            UINT d = fn(hwnd_);
            if (d >= 48) dpi_ = d;
        }
    }
    taskbarMsg_ = RegisterWindowMessageW(L"TaskbarCreated");
    addTray();
    SetTimer(hwnd_, TIMER_ID, 500, nullptr);
    if (!isAutostart) {
        ShowWindow(hwnd_, SW_SHOWNORMAL);
        UpdateWindow(hwnd_);
    }
    if (prefs_.floatEnabled && createFloat()) {
        ShowWindow(floatHwnd_, SW_SHOWNOACTIVATE);
    }
    return true;
}

LRESULT CALLBACK Ui::WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    Ui* self = (Ui*)GetWindowLongPtrW(h, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
        CREATESTRUCTW* cs = (CREATESTRUCTW*)lp;
        self = (Ui*)cs->lpCreateParams;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)self);
        if (self) self->hwnd_ = h;
        return DefWindowProcW(h, msg, wp, lp);
    }
    if (!self) return DefWindowProcW(h, msg, wp, lp);
    return self->handleMessage(h, msg, wp, lp);
}

LRESULT Ui::handleMessage(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        (void)dc;
        if (hwnd_ == h) draw();
        EndPaint(h, &ps);
        return 0;
    }
    case WM_SIZE:
        if (wp != SIZE_MINIMIZED) onSize();
        return 0;
    case WM_DPICHANGED:
        onDpi(HIWORD(wp), (const RECT*)lp);
        return 0;
    case WM_GETMINMAXINFO: {
        MINMAXINFO* mmi = (MINMAXINFO*)lp;
        mmi->ptMinTrackSize.x = MulDiv(960, (int)dpi_, 96);
        mmi->ptMinTrackSize.y = MulDiv(640, (int)dpi_, 96);
        return 0;
    }
    case WM_TIMER:
        if (wp == TIMER_ID) onTimer();
        return 0;
    case WM_MOUSEMOVE: {
        int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        onMouseMove(x * 96.0f / dpi_, y * 96.0f / dpi_);
        if (!cursorTracked_) {
            TRACKMOUSEEVENT tme{};
            tme.cbSize = sizeof(tme);
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = hwnd_;
            if (TrackMouseEvent(&tme)) cursorTracked_ = true;
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        cursorTracked_ = false;
        if (hoverId_ != Hid::None || hoverIdx_ >= 0) {
            hoverId_ = Hid::None; hoverData_.clear(); hoverIdx_ = -1;
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONDOWN: {
        int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        Hit* hit = hitAt(x * 96.0f / dpi_, y * 96.0f / dpi_);
        if (hit && hit->id != Hid::Block && hit->id != Hid::None) {
            pressId_ = hit->id; pressData_ = hit->data; pressIdx_ = hit->idx;
        } else {
            pressId_ = Hid::None; pressData_.clear(); pressIdx_ = -1;
        }
        return 0;
    }
    case WM_LBUTTONUP: {
        int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        Hit idSave;
        bool valid = false;
        Hit* hit = hitAt(x * 96.0f / dpi_, y * 96.0f / dpi_);
        if (hit && pressId_ != Hid::None && hit->id == pressId_ && hit->data == pressData_ && hit->idx == pressIdx_) {
            idSave = *hit;
            valid = true;
        }
        pressId_ = Hid::None; pressData_.clear(); pressIdx_ = -1;
        if (valid) invoke(idSave);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        int delta = GET_WHEEL_DELTA_WPARAM(wp);
        onWheel(delta);
        return 0;
    }
    case WM_KEYDOWN:
        onKeyDown(wp);
        return 0;
    case WM_CLOSE:
        // v1.7.1 行为：点 × / Alt+F4 = 完全退出（先还原系统代理与 Git 配置再结束进程）
        removeTray();
        App::Get().shutdown("WINDOW_CLOSE");
        DestroyWindow(hwnd_);
        return 0;
    case WM_QUERYENDSESSION:
        App::Get().shutdown("SESSION_END");
        return TRUE;
    case WM_COMMAND:
        if (LOWORD(wp) == ID_TRAY_SHOW) { showWindow(); return 0; }
        if (LOWORD(wp) == ID_TRAY_FLOAT) { setFloatEnabled(!prefs_.floatEnabled); return 0; }
        if (LOWORD(wp) == ID_TRAY_RESCUE) { trayRescue(); return 0; }
        if (LOWORD(wp) == ID_TRAY_QUIT) {
            removeTray();
            App::Get().shutdown("TRAY_QUIT");
            DestroyWindow(hwnd_);
            return 0;
        }
        return 0;
    case WM_APP_TRAY:
        if (LOWORD(lp) == WM_RBUTTONUP || LOWORD(lp) == WM_CONTEXTMENU) {
            showTrayMenu();
        } else if (LOWORD(lp) == WM_LBUTTONUP || LOWORD(lp) == WM_LBUTTONDBLCLK) {
            showWindow();
        }
        return 0;
    case WM_APP_WAKE:
        showWindow();
        return 0;
    case WM_DESTROY:
        KillTimer(h, TIMER_ID);
        removeTray();
        destroyFloat();
        discardBrushes();
        PostQuitMessage(0);
        return 0;
    default:
        if (taskbarMsg_ != 0 && msg == taskbarMsg_) {
            trayAdded_ = false;
            addTray();
            return 0;
        }
        break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

void Ui::onMouseMove(float x, float y) {
    Hit* hit = hitAt(x, y);
    Hid id = Hid::None;
    std::string data;
    int idx = -1;
    if (hit && hit->id != Hid::Block) {
        id = hit->id; data = hit->data; idx = hit->idx;
    }
    // treat filter/tab/node/help etc individually; hover equality includes data/idx
    if (id != hoverId_ || data != hoverData_ || idx != hoverIdx_) {
        hoverId_ = id; hoverData_ = data; hoverIdx_ = idx;
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void Ui::onLButtonDown(float x, float y) {
    Hit* hit = hitAt(x, y);
    if (hit && hit->id != Hid::Block && hit->id != Hid::None) {
        pressId_ = hit->id; pressData_ = hit->data; pressIdx_ = hit->idx;
    } else {
        pressId_ = Hid::None; pressData_.clear(); pressIdx_ = -1;
    }
}
void Ui::onLButtonUp(float x, float y) {
    Hit idSave;
    bool valid = false;
    Hit* hit = hitAt(x, y);
    if (hit && pressId_ != Hid::None && hit->id == pressId_ && hit->data == pressData_ && hit->idx == pressIdx_) {
        idSave = *hit;
        valid = true;
    }
    pressId_ = Hid::None; pressData_.clear(); pressIdx_ = -1;
    if (valid) invoke(idSave);
}
void Ui::onWheel(int delta) {
    POINT pt;
    if (!GetCursorPos(&pt)) return;
    ScreenToClient(hwnd_, &pt);
    float x = pt.x * 96.0f / dpi_, y = pt.y * 96.0f / dpi_;
    float step = -delta * 0.5f;
    bool inNode = nodeBodyValid_ && x >= nodeBodyRect_.left && x <= nodeBodyRect_.right && y >= nodeBodyRect_.top && y <= nodeBodyRect_.bottom;
    if (inNode && nodeMaxScroll_ > 0.5f) {
        nodeScrollY_ += step;
        if (nodeScrollY_ < 0) nodeScrollY_ = 0;
        if (nodeScrollY_ > nodeMaxScroll_) nodeScrollY_ = nodeMaxScroll_;
    } else {
        scrollY_ += step;
        if (scrollY_ < 0) scrollY_ = 0;
        if (scrollY_ > maxScroll_) scrollY_ = maxScroll_;
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
}
void Ui::onKeyDown(WPARAM vk) {
    if (tourOpen_) {
        if (vk == VK_ESCAPE) closeTour();
        else if (vk == VK_RIGHT) tourNext();
        else if (vk == VK_LEFT) tourPrev();
        return;
    }
    float step = 60.0f;
    if (vk == VK_NEXT) { scrollY_ = std::min(maxScroll_, scrollY_ + viewH_ * 0.85f); }
    else if (vk == VK_PRIOR) { scrollY_ = std::max(0.0f, scrollY_ - viewH_ * 0.85f); }
    else if (vk == VK_HOME) { scrollY_ = 0; }
    else if (vk == VK_END) { scrollY_ = maxScroll_; }
    else if (vk == VK_DOWN) { scrollY_ = std::min(maxScroll_, scrollY_ + step); }
    else if (vk == VK_UP) { scrollY_ = std::max(0.0f, scrollY_ - step); }
    else if (vk == VK_ESCAPE) {
        if (hoverId_ != Hid::None) { hoverId_ = Hid::None; hoverData_.clear(); hoverIdx_ = -1; }
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void Ui::onTimer() {
    uint64_t now = GetTickCount64();
    AppStatus old = st_;
    st_ = App::Get().status();
    updateTrayTip();
    updateFloatState();
    if (manualTestPending_ && old.testRunning && !st_.testRunning) {
        manualTestPending_ = false;
        if (st_.hasResult) {
            if (st_.test.ok) toast(Fmt("连通正常 · %d ms", st_.test.ms), 2200);
            else toast("检测未通过：" + StageLabel(st_.test.stage), 4200);
        } else {
            toast("检测已结束，未返回结果", 3200);
        }
    }
    if (refreshPending_ && old.refreshRunning && !st_.refreshRunning) {
        refreshPending_ = false;
        toast("节点测速完成；需要复测连通性请点「重新检测」", 3000);
    }
    if (!IsWindowVisible(hwnd_)) return;
    if (!tourAutoChecked_) {
        tourAutoChecked_ = true;
        if (!prefs_.tourDone) tourAutoAt_ = now + 900;
    }
    if (tourAutoAt_ != 0 && now >= tourAutoAt_ && !tourOpen_) {
        tourAutoAt_ = 0;
        openTour();
        return;
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
}