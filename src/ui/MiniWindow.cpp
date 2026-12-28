// Lyra — мини-окно: ссылка из другой программы открывается в маленьком отдельном окне.
//
// The page belongs to a real tab (TabManager's CreatePreviewTab) that is not in the tab list but is
// attached to its context (TabFloat): history, warnings about deceptive sites, error pages, dialogs
// and downloads work as in a tab. "Open in a tab" moves the view into the main window as it is.
//
// The same window holds a tab dragged out of the tab list (Mini::detached): as big as the main one,
// with forward, reload, minimise and maximise, and Esc leaves it alone.
//
// And a site kept as an app (Mini::app, browser/WebApps): back and reload on the left, the title in
// the middle, a menu, its own icon and taskbar button. It stays open when the main window closes.
#include "ui/MiniWindow.h"
#include "app/Log.h"
#include "app/Profiles.h"
#include "browser/MediaControls.h"
#include "browser/Session.h"
#include "browser/SiteZoom.h"
#include "browser/StartPage.h"
#include "browser/Tab.h"
#include "browser/TabManager.h"
#include "browser/WebApps.h"
#include "core/Constants.h"
#include "core/Localization.h"
#include "core/Settings.h"
#include "core/StringUtils.h"
#include "core/Url.h"
#include "ui/AppDialog.h"
#include "ui/Chrome.h"
#include "ui/Commands.h"
#include "ui/Dialogs.h"
#include "ui/Draw.h"
#include "ui/MainWindow.h"
#include "ui/Menu.h"
#include "ui/Theme.h"
#include "ui/WindowFrame.h"

namespace {

enum Hit { kNone, kBack, kForward, kReload, kAdopt, kMenu, kMin, kMax, kCloseBtn };
constexpr UINT kMsgClose = WM_APP + 1, kMsgAdopt = WM_APP + 2;     // kMsgAdopt: wParam 1 + the place in the tab list
constexpr UINT_PTR kPollTimer = 1, kDockTimer = 2, kNudgeTimer = 3;
constexpr ULONGLONG kDockMs = 350;       // held over the tab list this long, the window is about to go in
constexpr float kHeader = 44, kBtn = 32;

struct Mini {
    HWND wnd = nullptr;
    std::unique_ptr<Tab> tab;
    std::wstring title, url;             // as drawn
    bool canBack = false, canFwd = false, loading = true;
    bool detached = false;               // a tab dragged out of the tab list
    bool moving = false, dockFree = false;   // its header is dragged; it has been away from the tab list
    POINT moveFrom = {};
    ULONGLONG dockSince = 0;
    int dockAt = -1;                     // let go now, it becomes a tab there
    int nudge = 0;
    std::wstring app;                    // the id of the app whose window this is
    std::unique_ptr<Bitmap> appIcon;
    double progress = 0;
    int hover = kNone, down = kNone;
    bool tracking = false;
    bool full = false;                   // a video fills the screen
    LONG_PTR savedStyle = 0;
    WINDOWPLACEMENT savedPlacement = {};
    float scale = 1;                     // its own screen's, not the main window's
    float adoptW = 0;                    // width of the "open in a tab" button
    std::unique_ptr<Font> fTitle, fSite, fGlyph;
};

std::vector<std::unique_ptr<Mini>> s_minis;

Color HeaderBg() { return g_dark ? Color(37, 39, 44) : Color(255, 255, 255); }

Mini* Of(HWND h) {
    for (auto& m : s_minis) if (m->wnd == h) return m.get();
    return nullptr;
}

bool Big(const Mini& m) { return m.detached || !m.app.empty(); }
const WebApp* AppOf(const Mini& m) { return m.app.empty() ? nullptr : WebAppFind(m.app); }

const wchar_t* AdoptText() { return Tr(L"Open in a tab", L"Открыть во вкладке"); }

std::unique_ptr<Font> Scaled(const Font* f, float k) {
    if (!f) return nullptr;
    FontFamily family;
    f->GetFamily(&family);
    return std::make_unique<Font>(&family, f->GetSize() * k, f->GetStyle(), f->GetUnit());
}

void MakeFonts(Mini& m) {
    m.scale = (float)GetDpiForWindow(m.wnd) / 96.f;
    const float k = m.scale / std::max(0.1f, S(1));
    m.fTitle = Scaled(g_fTabBold ? g_fTabBold.get() : g_fText.get(), k);
    m.fSite = Scaled(g_fTab ? g_fTab.get() : g_fText.get(), k);
    m.fGlyph = MakeIconFont(12 * m.scale);
    HDC dc = GetDC(m.wnd);
    {
        Graphics g(dc);
        RectF box;
        g.MeasureString(AdoptText(), -1, m.fSite.get(), PointF(0, 0), StringFormat::GenericTypographic(), &box);
        m.adoptW = box.Width + 46 * m.scale;
    }
    ReleaseDC(m.wnd, dc);
}

int HeaderH(const Mini& m) { return m.full ? 0 : (int)std::round(kHeader * m.scale); }

RectF ButtonRect(const Mini& m, int i) {
    RECT rc;
    GetClientRect(m.wnd, &rc);
    const float b = kBtn * m.scale, pad = 8 * m.scale, y = (kHeader * m.scale - b) / 2;
    const float close = (float)rc.right - pad - b;
    switch (i) {
    case kBack: return m.canBack || Big(m) ? RectF(pad, y, b, b) : RectF();
    case kForward: return m.detached ? RectF(pad + b + 2 * m.scale, y, b, b) : RectF();
    case kReload: return Big(m) ? RectF(pad + (m.detached ? 2 : 1) * (b + 2 * m.scale), y, b, b) : RectF();
    case kMenu: return m.app.empty() ? RectF() : RectF(close - 3 * (b + 2 * m.scale) - 4 * m.scale, y, b, b);
    case kCloseBtn: return RectF(close, y, b, b);
    case kMax: return Big(m) ? RectF(close - b - 2 * m.scale, y, b, b) : RectF();
    case kMin: return Big(m) ? RectF(close - 2 * (b + 2 * m.scale), y, b, b) : RectF();
    // A narrow window: only the icon stays.
    case kAdopt: {
        if (!m.app.empty()) return RectF();
        const float w = (float)rc.right > (m.detached ? 640 : 460) * m.scale ? m.adoptW : b;
        const float end = m.detached ? ButtonRect(m, kMin).X : close;
        return RectF(end - 4 * m.scale - w, y, w, b);
    }
    }
    return RectF();
}

int HitAt(const Mini& m, int x, int y) {
    if (y >= HeaderH(m)) return kNone;
    for (int i = kBack; i <= kCloseBtn; ++i) if (ButtonRect(m, i).Contains((float)x, (float)y)) return i;
    return kNone;
}

void Repaint(const Mini& m) {
    RECT r;
    GetClientRect(m.wnd, &r);
    r.bottom = HeaderH(m);
    InvalidateRect(m.wnd, &r, FALSE);
}

std::wstring ShownSite(const Mini& m) {
    const std::wstring host = HostOf(m.url);
    return host.compare(0, 4, L"www.") == 0 ? host.substr(4) : host;
}

void Paint(Mini& m, HDC hdc) {
    RECT rc;
    GetClientRect(m.wnd, &rc);
    const int hh = HeaderH(m);
    if (!hh) return;
    const float k = m.scale;
    PaintBuffered(hdc, { 0, 0, rc.right, hh }, true, [&](Graphics& g) {
        const Theme& T = g_th;
        g.SetSmoothingMode(SmoothingModeHighQuality);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
        SolidBrush bg(HeaderBg());
        g.FillRectangle(&bg, 0, 0, rc.right, hh);
        StringFormat sf(StringFormat::GenericTypographic());
        sf.SetFormatFlags(sf.GetFormatFlags() | StringFormatFlagsNoWrap);
        sf.SetTrimming(StringTrimmingEllipsisCharacter);
        sf.SetLineAlignment(StringAlignmentCenter);

        // The title, then the site; the site is never pushed out (it says whose page this is).
        // An app's own site is not named; any other one is (a sign-in page, a link followed there).
        const RectF lead = ButtonRect(m, Big(m) ? kReload : kBack);
        float left = lead.Width > 0 ? lead.GetRight() + (Big(m) ? 10 : 6) * k : 14 * k;
        const float right = ButtonRect(m, m.app.empty() ? kAdopt : kMenu).X - 10 * k;
        const WebApp* app = AppOf(m);
        const std::wstring site = app && WebAppOwnUrl(*app, m.url) && _wcsnicmp(m.url.c_str(), L"https:", 6) == 0 ? std::wstring() : ShownSite(m);
        const std::wstring title = !m.title.empty() ? m.title : m.loading ? std::wstring(Tr(L"Loading\x2026", L"Загрузка\x2026")) : site;
        auto width = [&](const std::wstring& s, Font* f) {
            RectF box;
            g.MeasureString(s.c_str(), -1, f, PointF(0, 0), &sf, &box);
            return box.Width + 2 * k;
        };
        const bool showSite = !site.empty() && title != site;
        const float siteW = showSite ? std::min(width(site, m.fSite.get()), std::max(0.f, (right - left) * 0.6f)) : 0;
        const float titleW = std::min(width(title, m.fTitle.get()), std::max(0.f, right - left - (showSite ? siteW + 10 * k : 0)));
        SolidBrush text(T.text), text2(T.text2);
        if (!m.app.empty()) {            // in the middle of the window, as far as the buttons let it
            const float icon = m.appIcon ? 18 * k : 0, all = icon + (icon ? 8 * k : 0) + titleW + (showSite ? 10 * k + siteW : 0);
            left = std::max(left, std::min(((float)rc.right - all) / 2, right - all));
            if (icon && right - left > icon + 30 * k) {
                g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
                g.DrawImage(m.appIcon.get(), RectF(left, (hh - icon) / 2, icon, icon));
                left += icon + 8 * k;
            }
        }
        const float shownW = std::min(titleW, right - left);
        if (shownW < titleW && !showSite && shownW > 12 * k) g.DrawString(title.c_str(), -1, m.fTitle.get(), RectF(left, 0, shownW, (float)hh), &sf, &text);
        else if (titleW > 12 * k) g.DrawString(title.c_str(), -1, m.fTitle.get(), RectF(left, 0, titleW, (float)hh), &sf, &text);
        if (showSite && siteW > 0)
            g.DrawString((m.url.compare(0, 4, L"http") == 0 ? FitSite(g, site, m.fSite.get(), siteW) : site).c_str(), -1, m.fSite.get(), RectF(left + (titleW > 12 * k ? titleW + 10 * k : 0), 0, siteW, (float)hh), &sf, &text2);

        for (int i = kBack; i <= kCloseBtn; ++i) {
            const RectF b = ButtonRect(m, i);
            if (b.Width <= 0) continue;
            const bool label = i == kAdopt && b.Width > b.Height + 1;
            const bool off = (i == kBack && !m.canBack) || (i == kForward && !m.canFwd);
            if (!off && (m.down == i || m.hover == i)) FillRound(g, m.down == i ? T.pressed : T.hover, b, 6 * k);
            const RectF icon(b.X + (label ? 2 * k : 0), b.Y, b.Height, b.Height);
            const wchar_t* glyph = i == kBack ? L"\uE72B" : i == kForward ? L"\uE72A" : i == kReload ? L"\uE72C" : i == kAdopt ? L"\uE8A7" : i == kMenu ? L"\uE712"
                                 : i == kMin ? L"\uE921" : i == kMax ? (IsZoomed(m.wnd) ? L"\uE923" : L"\uE922") : L"\uE711";
            const Color ic = off ? Color((BYTE)(T.icon.GetA() / 3), T.icon.GetR(), T.icon.GetG(), T.icon.GetB()) : T.icon;
            DrawGlyph(g, glyph, icon, ic, m.fGlyph.get());
            if (label) g.DrawString(AdoptText(), -1, m.fSite.get(), RectF(icon.GetRight() + 2 * k, b.Y, b.Width, b.Height), &sf, &text);
        }
        Pen sep(T.sep, 1.f);
        g.DrawLine(&sep, 0.f, (float)hh - 0.5f, (float)rc.right, (float)hh - 0.5f);
        if (m.loading) {
            SolidBrush acc(T.accent);
            g.FillRectangle(&acc, 0.f, (float)hh - 2 * k, (float)rc.right * (float)std::clamp(m.progress, 0.08, 1.0), 2 * k);
        }
    });
}

void Poll(Mini& m) {
    Tab* t = m.tab.get();
    if (!t || !t->page) return;
    SyncTab(*t);
    const double progress = WKPageGetEstimatedProgress(t->page);
    const bool loading = progress > 0 && progress < 1.0;
    std::wstring title;
    if (WKStringRef s = WKPageCopyTitle(t->page)) { title = WKStr(s); WKRelease(s); }
    if (title == m.title && t->url == m.url && t->canBack == m.canBack && t->canFwd == m.canFwd && loading == m.loading &&
        (!loading || std::abs(progress - m.progress) < 0.01))
        return;
    if (title != m.title) {
        const WebApp* app = AppOf(m);
        SetWindowTextW(m.wnd, !title.empty() ? title.c_str() : app ? app->name.c_str() : kAppName);
    }
    m.title = title;
    m.url = t->url;
    m.canBack = t->canBack;
    m.canFwd = t->canFwd;
    m.loading = loading;
    m.progress = progress;
    Repaint(m);
}

void LayoutView(const Mini& m) {
    if (!m.tab || !m.tab->hwnd || IsIconic(m.wnd)) return;
    RECT rc;
    GetClientRect(m.wnd, &rc);
    const int top = HeaderH(m);
    SetWindowPos(m.tab->hwnd, nullptr, 0, top, std::max<LONG>(1, rc.right - m.nudge), std::max<LONG>(1, rc.bottom - top),
                 SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

void SetFull(Mini& m, bool on) {
    if (m.full == on) return;
    if (on) {
        m.savedStyle = GetWindowLongPtrW(m.wnd, GWL_STYLE);
        m.savedPlacement.length = sizeof(m.savedPlacement);
        GetWindowPlacement(m.wnd, &m.savedPlacement);
        MONITORINFO mi = { sizeof(mi) };
        GetMonitorInfoW(MonitorFromWindow(m.wnd, MONITOR_DEFAULTTONEAREST), &mi);
        const RECT& r = mi.rcMonitor;
        m.full = true;
        SetWindowLongPtrW(m.wnd, GWL_STYLE, (m.savedStyle & ~WS_OVERLAPPEDWINDOW) | WS_POPUP);
        SetWindowPos(m.wnd, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
    } else {
        m.full = false;
        SetWindowLongPtrW(m.wnd, GWL_STYLE, m.savedStyle);
        SetWindowPlacement(m.wnd, &m.savedPlacement);
        SetWindowPos(m.wnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    }
    LayoutView(m);
    if (m.tab && m.tab->hwnd) SetFocus(m.tab->hwnd);
}

std::unique_ptr<Mini> Take(HWND h) {
    for (auto it = s_minis.begin(); it != s_minis.end(); ++it)
        if ((*it)->wnd == h) {
            std::unique_ptr<Mini> m = std::move(*it);
            s_minis.erase(it);
            return m;
        }
    return nullptr;
}

void RememberAppPlace(const Mini& m) {
    if (m.app.empty() || m.full) return;
    WINDOWPLACEMENT wp = { sizeof(wp) };
    if (GetWindowPlacement(m.wnd, &wp)) WebAppRemember(m.app, wp.rcNormalPosition, IsZoomed(m.wnd) || (IsIconic(m.wnd) && (wp.flags & WPF_RESTORETOMAXIMIZED)));
}

void Close(HWND h) {
    if (g_tabOp) { PostMessageW(h, kMsgClose, 0, 0); return; }
    if (g_modalDepth > 0 && !IsWindowEnabled(h)) return;      // its page shows a dialog
    std::unique_ptr<Mini> m = Take(h);
    if (!m) return;
    KillTimer(h, kPollTimer);
    RememberAppPlace(*m);
    ShowWindow(h, SW_HIDE);
    if (m->tab && m->detached) TabDetachedClosed(*m->tab);
    DestroyPreviewTab(std::move(m->tab));
    DestroyWindow(h);
    MainWindowMiniClosed();
}

// `at`: the place in the tab list, -1: after the last tab.
void Adopt(HWND h, int at = -1) {
    if (g_tabOp) { PostMessageW(h, kMsgAdopt, (WPARAM)(at + 1), 0); return; }
    if (g_modalDepth > 0) return;
    std::unique_ptr<Mini> m = Take(h);
    if (!m || !m->tab) return;
    KillTimer(h, kPollTimer);
    Log("mini window: opened as a tab");
    MainWindowComeBack(false);
    MainWindowForward();
    Tab* t = AdoptPreviewTab(std::move(m->tab));
    if (t && at >= 0) DropTabAt(t->id, at);
    DestroyWindow(h);
    if (t) t->appUrl.clear();
    if (t && t->hwnd) SetFocus(t->hwnd);
    InvalidateChrome();
}

// The size the user gave the last one is the next one's.
void RememberSize(const Mini& m) {
    if (Big(m) || m.full || IsZoomed(m.wnd) || IsIconic(m.wnd)) return;
    RECT r;
    GetWindowRect(m.wnd, &r);
    const int w = (int)std::lround((r.right - r.left) / m.scale), h = (int)std::lround((r.bottom - r.top) / m.scale);
    if (w == g_prefs.miniW && h == g_prefs.miniH) return;
    g_prefs.miniW = w;
    g_prefs.miniH = h;
    SaveSettings();
}

// ---- back into the tab list: the header dragged onto it ------------------------------------------
UINT TestPointerMessage() {              // tests only (LYRA_TEST_AUTOHIDE): the pointer, client px of the main window
    static const UINT m = [] { wchar_t v[4] = {}; return GetEnvironmentVariableW(L"LYRA_TEST_AUTOHIDE", v, 4) && v[0] == L'1'; }()
        ? RegisterWindowMessageW(L"LyraMiniTestPointer") : 0;
    return m;
}
bool s_testOn = false;
POINT s_testPt = {};

POINT Pointer() {
    POINT pt = s_testPt;
    if (!s_testOn) GetCursorPos(&pt);
    return pt;
}

// Nothing but the dragged window itself covers the main one at `pt`.
bool MainUnder(const Mini& m, POINT pt) {
    for (HWND w = GetWindow(m.wnd, GW_HWNDNEXT); w; w = GetWindow(w, GW_HWNDNEXT)) {
        if (!IsWindowVisible(w) || IsIconic(w)) continue;
        if (w == g_hWnd) return true;
        if (GetWindowLongPtrW(w, GWL_EXSTYLE) & WS_EX_TRANSPARENT) continue;
        DWORD cloaked = 0;
        DwmGetWindowAttribute(w, 14 /* DWMWA_CLOAKED */, &cloaked, sizeof(cloaked));
        RECT r;
        if (!cloaked && GetWindowRect(w, &r) && PtInRect(&r, pt)) return false;
    }
    return false;
}

// About to go in, the window lets the tab list under it be seen.
void SeeThrough(const Mini& m, bool on) {
    const LONG_PTR ex = GetWindowLongPtrW(m.wnd, GWL_EXSTYLE);
    if (((ex & WS_EX_LAYERED) != 0) == on) return;
    SetWindowLongPtrW(m.wnd, GWL_EXSTYLE, on ? ex | WS_EX_LAYERED : ex & ~(LONG_PTR)WS_EX_LAYERED);
    if (on) SetLayeredWindowAttributes(m.wnd, 0, 150, LWA_ALPHA);
    else RedrawWindow(m.wnd, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME | RDW_ALLCHILDREN);
}

void DockSet(Mini& m, int at) {
    if (at == m.dockAt) return;
    m.dockAt = at;
    SetTabInsertHint(at);
    SeeThrough(m, at >= 0);
}

void DockTick(Mini& m) {
    const POINT pt = Pointer();
    const int at = MainUnder(m, pt) ? TabStripDropIndex(pt) : -1;
    if (at < 0) {
        m.dockFree = true;
        m.dockSince = 0;
        DockSet(m, -1);
        return;
    }
    // A window that lay over the tab list already and is only put straight does not go in.
    if (!m.dockFree && std::hypot((float)(pt.x - m.moveFrom.x), (float)(pt.y - m.moveFrom.y)) < 80 * m.scale) return;
    if (!m.dockSince) m.dockSince = GetTickCount64();
    if (GetTickCount64() - m.dockSince >= kDockMs) DockSet(m, at);
}

void MoveStarted(Mini& m) {
    if (!m.detached || m.moving || m.full) return;
    m.moving = true;
    m.dockFree = false;
    m.dockSince = 0;
    m.moveFrom = Pointer();
    SetTimer(m.wnd, kDockTimer, 30, nullptr);
}

// The app's menu (the dots).
void AppMenu(Mini& mini) {
    enum { kOpen = 1, kCopy, kSound, kRemove };
    const HWND h = mini.wnd;
    const std::wstring id = mini.app;
    const unsigned long long tabId = mini.tab->id;
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, kOpen, Tr(L"Open in Lyra", L"Открыть в Lyra"));
    AppendMenuW(m, MF_STRING, kCopy, Tr(L"Copy page link", L"Копировать ссылку на страницу"));
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, kSound, Tr(L"Volume", L"Громкость"));
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, kRemove, Tr(L"Remove app\x2026", L"Удалить приложение\x2026"));
    MenuSetIcon(m, kOpen, L"\uE8A7");
    MenuSetIcon(m, kCopy, L"\uE71B");
    MenuSetIcon(m, kSound, L"\uE767");
    MenuSetIcon(m, kRemove, L"\uE74D");
    MenuSetSlider(m, kSound, mini.tab->volume, kMaxTabVolume, [tabId](int v) { if (TabHere t = FindTab(tabId)) MediaSetVolume(*t, v); });
    const RectF b = ButtonRect(mini, kMenu);
    POINT pt = { (LONG)b.GetRight(), (LONG)b.GetBottom() + 2 };
    ClientToScreen(h, &pt);
    const int cmd = MenuTrack(m, TPM_RIGHTALIGN | TPM_TOPALIGN, pt.x, pt.y, h);
    DestroyMenu(m);
    Mini* now = Of(h);                                   // (it may have closed meanwhile)
    if (!now || !now->tab) return;
    if (cmd == kOpen) PostMessageW(h, kMsgAdopt, 0, 0);
    else if (cmd == kCopy) CopyToClipboard(now->tab->url);
    else if (cmd == kRemove) WebAppAskRemove(h, id);
}

LRESULT CALLBACK WndProc(HWND h, UINT msg, WPARAM wParam, LPARAM lParam) {
    static const UINT fullScreen = RegisterWindowMessageW(L"WebKitFullScreen");   // (see OnFullScreenMessage)
    Mini* m = Of(h);
    if (msg == fullScreen && m) {
        if (!m->tab || m->tab->hwnd != (HWND)lParam) return FALSE;
        SetFull(*m, wParam != 0);
        return TRUE;
    }
    if (msg == ProfileTaskbarCreatedMessage()) { if (!m || m->app.empty()) ProfileTaskbarButtonCreated(h); return 0; }
    switch (msg) {
    case WM_NCCALCSIZE:
        if (wParam) return FrameCalcSize(h, wParam, lParam, m && m->full);
        break;
    case WM_ERASEBKGND: {                // seen until the page draws
        RECT rc;
        GetClientRect(h, &rc);
        HBRUSH b = CreateSolidBrush(ToColorRef(HeaderBg()));
        FillRect((HDC)wParam, &rc, b);
        DeleteObject(b);
        return 1;
    }
    }
    if (!m) return DefWindowProcW(h, msg, wParam, lParam);
    if (const UINT test = TestPointerMessage(); test && msg == test) {
        s_testOn = wParam != 0;
        s_testPt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        ClientToScreen(g_hWnd, &s_testPt);
        if (wParam == 2) MoveStarted(*m);                // (WM_MOVING cannot be posted)
        return 0;
    }
    switch (msg) {
    case WM_NCHITTEST: {
        const LRESULT def = DefWindowProcW(h, msg, wParam, lParam);
        if (def != HTCLIENT || m->full) return def;
        POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        ScreenToClient(h, &pt);
        if (LRESULT top = FrameTopResizeHit(h, pt, 5 * m->scale, 16 * m->scale)) return top;
        return pt.y < HeaderH(*m) && !HitAt(*m, pt.x, pt.y) ? HTCAPTION : HTCLIENT;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(h, &ps);
        Paint(*m, hdc);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_SIZE:
        LayoutView(*m);
        Repaint(*m);
        return 0;
    case WM_MOVING:
        MoveStarted(*m);
        break;
    case WM_EXITSIZEMOVE: {
        RememberSize(*m);
        if (!m->moving) return 0;
        m->moving = false;
        KillTimer(h, kDockTimer);
        const int at = m->dockAt;
        DockSet(*m, -1);
        if (at >= 0 && !(GetAsyncKeyState(VK_ESCAPE) & 0x8000)) PostMessageW(h, kMsgAdopt, (WPARAM)(at + 1), 0);
        return 0;
    }
    case WM_DPICHANGED: {
        MakeFonts(*m);
        const RECT* r = (const RECT*)lParam;
        SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        LayoutView(*m);
        InvalidateRect(h, nullptr, TRUE);
        return 0;
    }
    case WM_GETMINMAXINFO: {
        auto* mm = (MINMAXINFO*)lParam;
        mm->ptMinTrackSize = { (LONG)((Big(*m) ? 420 : 360) * m->scale), (LONG)(260 * m->scale) };
        return 0;
    }
    case WM_TIMER:
        if (wParam == kPollTimer) Poll(*m);
        else if (wParam == kDockTimer) DockTick(*m);
        else if (wParam == kNudgeTimer) {                // (see AdoptPreviewTab: a moved view needs a change of size)
            m->nudge = m->nudge ? 0 : 1;
            LayoutView(*m);
            if (!m->nudge) KillTimer(h, kNudgeTimer);
        }
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wParam) != WA_INACTIVE && m->tab && m->tab->hwnd) SetFocus(m->tab->hwnd);
        return 0;
    case WM_SYSCOMMAND:
        if ((wParam & 0xFFF0) == SC_KEYMENU && lParam != ' ') return 0;
        break;
    case WM_CLOSE:
    case kMsgClose:
        Close(h);
        return 0;
    case kMsgAdopt:
        Adopt(h, (int)wParam - 1);
        return 0;
    case WM_MOUSEMOVE: {
        const int hit = HitAt(*m, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        if (hit != m->hover) { m->hover = hit; Repaint(*m); }
        if (!m->tracking) {
            TRACKMOUSEEVENT t = { sizeof(t), TME_LEAVE, h, 0 };
            TrackMouseEvent(&t);
            m->tracking = true;
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        m->tracking = false;
        if (m->hover) { m->hover = kNone; Repaint(*m); }
        return 0;
    case WM_LBUTTONDOWN:
        m->down = HitAt(*m, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        if (m->down) { SetCapture(h); Repaint(*m); }
        return 0;
    case WM_LBUTTONUP: {
        const int hit = HitAt(*m, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)), down = m->down;
        m->down = kNone;
        if (GetCapture() == h) ReleaseCapture();
        Repaint(*m);
        if (!hit || hit != down) return 0;
        if (hit == kBack) { if (WKPageCanGoBack(m->tab->page)) WKPageGoBack(m->tab->page); }
        else if (hit == kForward) { if (WKPageCanGoForward(m->tab->page)) WKPageGoForward(m->tab->page); }
        else if (hit == kReload) WKPageReload(m->tab->page);
        else if (hit == kMenu) AppMenu(*m);
        else if (hit == kMin) ShowWindow(h, SW_MINIMIZE);
        else if (hit == kMax) ShowWindow(h, IsZoomed(h) ? SW_RESTORE : SW_MAXIMIZE);
        else PostMessageW(h, hit == kAdopt ? kMsgAdopt : kMsgClose, 0, 0);
        return 0;
    }
    }
    return DefWindowProcW(h, msg, wParam, lParam);
}

bool Register() {
    static bool done = false;
    if (done) return true;
    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hIcon = (HICON)SendMessageW(g_hWnd, WM_GETICON, ICON_BIG, 0);
    wc.hIconSm = (HICON)SendMessageW(g_hWnd, WM_GETICON, ICON_SMALL, 0);
    wc.lpszClassName = L"LyraMiniWindow";
    return done = RegisterClassExW(&wc) != 0;
}

}  // namespace

bool MiniWindowTakes(const std::wstring& input) {
    return g_prefs.miniWindow && input.find(L'\n') == std::wstring::npos &&
           (_wcsnicmp(input.c_str(), L"http://", 7) == 0 || _wcsnicmp(input.c_str(), L"https://", 8) == 0);
}

bool MiniWindowOpen(const std::wstring& url) {
    if (!g_hWnd || g_closing || g_tabOp || s_minis.size() >= 20 || !Register()) return false;
    // On the screen the user is at, each next one a little lower and to the right.
    POINT at = {};
    GetCursorPos(&at);
    const HMONITOR mon = MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = { sizeof(mi) };
    GetMonitorInfoW(mon, &mi);
    const RECT& wa = mi.rcWork;
    auto owned = std::make_unique<Mini>();
    Mini* m = owned.get();
    // Made on that screen first: only then its scale is known.
    m->wnd = CreateWindowExW(0, L"LyraMiniWindow", kAppName, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                             wa.left + 10, wa.top + 10, 400, 300, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!m->wnd) return false;
    const HWND h = m->wnd;
    MakeFonts(*m);
    s_minis.push_back(std::move(owned));
    FrameApply(h);
    ApplyDwm(h);
    ProfileSetupWindow(h);
    const int w = std::min((int)(std::clamp(g_prefs.miniW, 360, 4000) * m->scale), (int)((wa.right - wa.left) * 0.9));
    const int ht = std::min((int)(std::clamp(g_prefs.miniH, 260, 4000) * m->scale), (int)((wa.bottom - wa.top) * 0.9));
    const int shift = (int)(28 * m->scale) * (int)((s_minis.size() - 1) % 6);
    const int x = std::min<int>(wa.left + (wa.right - wa.left - w) / 2 + shift, wa.right - w);
    const int y = std::min<int>(wa.top + (wa.bottom - wa.top - ht) / 2 + shift, wa.bottom - ht);
    SetWindowPos(h, nullptr, x, y, w, ht, SWP_NOZORDER | SWP_NOACTIVATE);

    RECT rc;
    GetClientRect(h, &rc);
    RECT vr = { 0, HeaderH(*m), std::max<LONG>(1, rc.right), std::max<LONG>(HeaderH(*m) + 1, rc.bottom) };
    m->tab = CreatePreviewTab(h, vr, false);
    if (!m->tab) {
        Take(h);
        DestroyWindow(h);
        return false;
    }
    TabFloat(*m->tab, h);
    m->url = url;
    Log("mini window: open %ls", HostOf(url).c_str());
    const std::string target = ResolveNavigation(url);
    if (WKURLRef u = WKURLCreateWithUTF8CString(target.c_str())) {
        WKPageLoadURL(m->tab->page, u);
        WKRelease(u);
    }
    LayoutView(*m);
    ShowWindow(h, SW_SHOW);
    SetForegroundWindow(h);
    SetFocus(m->tab->hwnd);
    SetTimer(h, kPollTimer, 150, nullptr);
    return true;
}

bool MiniWindowOpenApp(const std::wstring& appId) {
    const WebApp* app = WebAppFind(appId);
    if (!app || !g_hWnd || g_closing || g_tabOp) return false;
    for (auto& m : s_minis) if (m->app == appId) {
        if (IsIconic(m->wnd)) ShowWindow(m->wnd, SW_RESTORE);
        SetForegroundWindow(m->wnd);
        return true;
    }
    if (s_minis.size() >= 20 || !Register()) return false;
    // Where it was last time if that screen is there, else in the middle of the one the user is at.
    const RECT last = app->place;
    const bool known = last.right - last.left >= 200 && last.bottom - last.top >= 150 && MonitorFromRect(&last, MONITOR_DEFAULTTONULL);
    POINT at = {};
    GetCursorPos(&at);
    MONITORINFO mi = { sizeof(mi) };
    GetMonitorInfoW(known ? MonitorFromRect(&last, MONITOR_DEFAULTTONEAREST) : MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST), &mi);
    const RECT& wa = mi.rcWork;
    auto owned = std::make_unique<Mini>();
    Mini* m = owned.get();
    m->app = appId;
    m->wnd = CreateWindowExW(0, L"LyraMiniWindow", app->name.c_str(), WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                             wa.left + 10, wa.top + 10, 500, 400, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!m->wnd) return false;
    const HWND h = m->wnd;
    MakeFonts(*m);
    s_minis.push_back(std::move(owned));
    FrameApply(h);
    ApplyDwm(h);
    WebAppSetupWindow(h, *app);
    {
        auto file = std::make_unique<Bitmap>(WebAppIconFile(appId).c_str());       // (its largest picture is taken)
        if (file->GetLastStatus() == Ok && file->GetWidth()) {
            auto copy = std::make_unique<Bitmap>(64, 64, PixelFormat32bppPARGB);   // (the file is not kept open)
            Graphics g(copy.get());
            g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
            g.SetPixelOffsetMode(PixelOffsetModeHalf);
            g.DrawImage(file.get(), Rect(0, 0, 64, 64));
            m->appIcon = std::move(copy);
        }
    }
    if (known) {
        SetWindowPos(h, nullptr, last.left, last.top, last.right - last.left, last.bottom - last.top, SWP_NOZORDER | SWP_NOACTIVATE);
    } else {
        const int w = std::min((int)(1100 * m->scale), (int)((wa.right - wa.left) * 0.9)), ht = std::min((int)(760 * m->scale), (int)((wa.bottom - wa.top) * 0.9));
        SetWindowPos(h, nullptr, wa.left + (wa.right - wa.left - w) / 2, wa.top + (wa.bottom - wa.top - ht) / 2, w, ht, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    RECT rc;
    GetClientRect(h, &rc);
    RECT vr = { 0, HeaderH(*m), std::max<LONG>(1, rc.right), std::max<LONG>(HeaderH(*m) + 1, rc.bottom) };
    m->tab = CreatePreviewTab(h, vr, false);
    if (!m->tab) {
        Take(h);
        DestroyWindow(h);
        return false;
    }
    m->tab->appUrl = app->url;
    TabFloat(*m->tab, h);
    m->url = app->url;
    Log("web app %ls: window", appId.c_str());
    if (WKURLRef u = WKURLCreateWithUTF8CString(ResolveNavigation(app->url).c_str())) {
        WKPageLoadURL(m->tab->page, u);
        WKRelease(u);
    }
    const bool max = app->maximized;
    LayoutView(*m);
    ShowWindow(h, max ? SW_SHOWMAXIMIZED : SW_SHOW);
    SetForegroundWindow(h);
    SetFocus(m->tab->hwnd);
    SetTimer(h, kPollTimer, 150, nullptr);
    return true;
}

void MiniWindowCloseApp(const std::wstring& appId) {
    for (auto& m : s_minis) if (m->app == appId) { PostMessageW(m->wnd, kMsgClose, 0, 0); return; }
}

bool MiniWindowsOpen() { return !s_minis.empty(); }

bool MiniWindowAppsOpen() {
    return std::any_of(s_minis.begin(), s_minis.end(), [](const auto& m) { return !m->app.empty(); });
}

bool MiniWindowDetachTab(unsigned long long tabId, const POINT* at) {
    int index = -1;
    if (!FindTabHere(tabId, &index) || !TabCanDetach(index) || s_minis.size() >= 20 || !Register()) { MessageBeep(MB_ICONWARNING); return false; }
    // As big as the main window (a good part of the screen when that one fills it).
    const HMONITOR mon = at ? MonitorFromPoint(*at, MONITOR_DEFAULTTONEAREST) : MonitorFromWindow(g_hWnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = { sizeof(mi) };
    GetMonitorInfoW(mon, &mi);
    const RECT& wa = mi.rcWork;
    const int ww = wa.right - wa.left, wh = wa.bottom - wa.top;
    auto owned = std::make_unique<Mini>();
    Mini* m = owned.get();
    m->detached = true;
    m->wnd = CreateWindowExW(0, L"LyraMiniWindow", kAppName, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                             wa.left + 10, wa.top + 10, 500, 400, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!m->wnd) return false;
    const HWND h = m->wnd;
    MakeFonts(*m);
    s_minis.push_back(std::move(owned));
    FrameApply(h);
    ApplyDwm(h);
    ProfileSetupWindow(h);
    WINDOWPLACEMENT wp = { sizeof(wp) };
    GetWindowPlacement(g_hWnd, &wp);
    const float k = m->scale / std::max(0.1f, (float)GetDpiForWindow(g_hWnd) / 96.f);
    const bool big = IsZoomed(g_hWnd) || !wp.rcNormalPosition.right;
    int w = big ? ww * 7 / 10 : (int)((wp.rcNormalPosition.right - wp.rcNormalPosition.left) * k);
    int ht = big ? wh * 8 / 10 : (int)((wp.rcNormalPosition.bottom - wp.rcNormalPosition.top) * k);
    w = std::clamp(w, std::min(ww, (int)(420 * m->scale)), ww * 9 / 10);
    ht = std::clamp(ht, std::min(wh, (int)(260 * m->scale)), wh * 9 / 10);
    int x, y;
    if (at) {
        x = at->x - std::min(w / 3, (int)(200 * m->scale));
        y = at->y - (int)(kHeader * m->scale / 2);
    } else {
        RECT r;
        GetWindowRect(g_hWnd, &r);
        x = r.left + (int)(48 * m->scale);
        y = r.top + (int)(48 * m->scale);
    }
    x = std::clamp<int>(x, wa.left, std::max<int>(wa.left, wa.right - w));
    y = std::clamp<int>(y, wa.top, std::max<int>(wa.top, wa.bottom - ht));
    SetWindowPos(h, nullptr, x, y, w, ht, SWP_NOZORDER | SWP_NOACTIVATE);

    m->tab = TabTakeOut(index, h);
    if (!m->tab) {
        Take(h);
        DestroyWindow(h);
        return false;
    }
    SessionLoadLazyTab(*m->tab);                         // (asleep or not opened since the start)
    m->title = m->tab->title;
    m->url = m->tab->url;
    m->canBack = m->tab->canBack;
    m->canFwd = m->tab->canFwd;
    m->loading = m->tab->loading;
    SetWindowTextW(h, m->title.empty() ? kAppName : m->title.c_str());
    LayoutView(*m);
    ShowWindow(h, SW_SHOW);
    SetForegroundWindow(h);
    SetFocus(m->tab->hwnd);
    SetTimer(h, kPollTimer, 150, nullptr);
    SetTimer(h, kNudgeTimer, 60, nullptr);
    return true;
}

bool MiniWindowDetachActive() {
    const Tab* t = ActiveTab();
    return t && MiniWindowDetachTab(t->id, nullptr);
}

int MiniWindowHeaderHeight(HWND h) {
    const Mini* m = Of(h);
    return m ? HeaderH(*m) : 0;
}

bool MiniWindowCloseTab(unsigned long long tabId) {
    for (auto& m : s_minis)
        if (m->tab && m->tab->id == tabId) { PostMessageW(m->wnd, kMsgClose, 0, 0); return true; }
    return false;
}

void MiniWindowsCloseAll(bool keepApps) {
    for (size_t i = s_minis.size(); i-- > 0;) {
        if (keepApps && !s_minis[i]->app.empty()) continue;
        std::unique_ptr<Mini> m = std::move(s_minis[i]);
        s_minis.erase(s_minis.begin() + (ptrdiff_t)i);
        KillTimer(m->wnd, kPollTimer);
        RememberAppPlace(*m);
        ShowWindow(m->wnd, SW_HIDE);
        DestroyPreviewTab(std::move(m->tab));
        DestroyWindow(m->wnd);
    }
}

void MiniWindowsThemeChanged() {
    for (auto& m : s_minis) {
        ApplyDwm(m->wnd);
        MakeFonts(*m);
        if (m->tab && m->tab->view) WKViewSetUseDarkAppearance(m->tab->view, g_dark);
        Repaint(*m);
    }
}

bool MiniWindowHandleKey(const MSG& msg) {
    if (s_minis.empty() || (msg.message != WM_KEYDOWN && msg.message != WM_SYSKEYDOWN)) return false;
    Mini* m = nullptr;
    for (auto& x : s_minis) if (msg.hwnd == x->wnd || IsChild(x->wnd, msg.hwnd)) m = x.get();
    if (!m || !m->tab || !m->tab->page) return false;
    const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    const bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
    const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    const WPARAM k = msg.wParam;
    WKPageRef page = m->tab->page;
    if (!ctrl && !alt && !shift && k == VK_ESCAPE) {
        if (m->full) { WKPageRequestExitFullScreen(page); SetFull(*m, false); }
        else if (Big(*m)) return false;              // (the page's own key, like in a tab)
        else Close(m->wnd);
        return true;
    }
    if (ctrl && !alt && !shift && k == 'W') { Close(m->wnd); return true; }
    if (ctrl && !alt && !shift && k == VK_RETURN && !m->full && m->app.empty()) { Adopt(m->wnd); return true; }
    if (ctrl && !alt) {                                  // the zoom, as in a tab
        if (k == VK_OEM_PLUS || k == VK_ADD) { SiteZoomStep(1, m->tab.get()); return true; }
        if (k == VK_OEM_MINUS || k == VK_SUBTRACT) { SiteZoomStep(-1, m->tab.get()); return true; }
        if (!shift && (k == '0' || k == VK_NUMPAD0)) { SiteZoomReset(m->tab.get()); return true; }
    }
    if ((!ctrl && !alt && k == VK_F5) || (ctrl && !alt && !shift && k == 'R')) { WKPageReload(page); return true; }
    if (alt && !ctrl && !shift && k == VK_LEFT) { if (WKPageCanGoBack(page)) WKPageGoBack(page); return true; }
    if (alt && !ctrl && !shift && k == VK_RIGHT) { if (WKPageCanGoForward(page)) WKPageGoForward(page); return true; }
    return false;
}
