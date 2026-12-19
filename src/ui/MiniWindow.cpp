// Lyra — мини-окно: ссылка из другой программы открывается в маленьком отдельном окне.
//
// The page belongs to a real tab (TabManager's CreatePreviewTab) that is not in the tab list but is
// attached to its context (TabFloat): history, warnings about deceptive sites, error pages, dialogs
// and downloads work as in a tab. "Open in a tab" moves the view into the main window as it is.
#include "ui/MiniWindow.h"
#include "app/Log.h"
#include "app/Profiles.h"
#include "browser/StartPage.h"
#include "browser/Tab.h"
#include "browser/TabManager.h"
#include "core/Constants.h"
#include "core/Localization.h"
#include "core/Settings.h"
#include "core/StringUtils.h"
#include "core/Url.h"
#include "ui/Chrome.h"
#include "ui/Dialogs.h"
#include "ui/Draw.h"
#include "ui/MainWindow.h"
#include "ui/Theme.h"
#include "ui/WindowFrame.h"

namespace {

enum Hit { kNone, kBack, kAdopt, kCloseBtn };
constexpr UINT kMsgClose = WM_APP + 1, kMsgAdopt = WM_APP + 2;
constexpr UINT_PTR kPollTimer = 1;
constexpr float kHeader = 44, kBtn = 32;

struct Mini {
    HWND wnd = nullptr;
    std::unique_ptr<Tab> tab;
    std::wstring title, url;             // as drawn
    bool canBack = false, loading = true;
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
    case kBack: return m.canBack ? RectF(pad, y, b, b) : RectF();
    case kCloseBtn: return RectF(close, y, b, b);
    // A narrow window: only the icon stays.
    case kAdopt: {
        const float w = (float)rc.right > 460 * m.scale ? m.adoptW : b;
        return RectF(close - 4 * m.scale - w, y, w, b);
    }
    }
    return RectF();
}

int HitAt(const Mini& m, int x, int y) {
    if (y >= HeaderH(m)) return kNone;
    for (int i : { kBack, kAdopt, kCloseBtn }) if (ButtonRect(m, i).Contains((float)x, (float)y)) return i;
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
        const float left = m.canBack ? ButtonRect(m, kBack).GetRight() + 6 * k : 14 * k;
        const float right = ButtonRect(m, kAdopt).X - 10 * k;
        const std::wstring site = ShownSite(m);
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
        if (titleW > 12 * k) g.DrawString(title.c_str(), -1, m.fTitle.get(), RectF(left, 0, titleW, (float)hh), &sf, &text);
        if (showSite && siteW > 0)
            g.DrawString(site.c_str(), -1, m.fSite.get(), RectF(left + (titleW > 12 * k ? titleW + 10 * k : 0), 0, siteW, (float)hh), &sf, &text2);

        for (int i : { kBack, kAdopt, kCloseBtn }) {
            const RectF b = ButtonRect(m, i);
            if (b.Width <= 0) continue;
            const bool label = i == kAdopt && b.Width > b.Height + 1;
            if (m.down == i || m.hover == i) FillRound(g, m.down == i ? T.pressed : T.hover, b, 6 * k);
            const RectF icon(b.X + (label ? 2 * k : 0), b.Y, b.Height, b.Height);
            DrawGlyph(g, i == kBack ? L"\uE72B" : i == kAdopt ? L"\uE8A7" : L"\uE711", icon, T.icon, m.fGlyph.get());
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
    if (title == m.title && t->url == m.url && t->canBack == m.canBack && loading == m.loading &&
        (!loading || std::abs(progress - m.progress) < 0.01))
        return;
    if (title != m.title) SetWindowTextW(m.wnd, title.empty() ? kAppName : title.c_str());
    m.title = title;
    m.url = t->url;
    m.canBack = t->canBack;
    m.loading = loading;
    m.progress = progress;
    Repaint(m);
}

void LayoutView(const Mini& m) {
    if (!m.tab || !m.tab->hwnd || IsIconic(m.wnd)) return;
    RECT rc;
    GetClientRect(m.wnd, &rc);
    const int top = HeaderH(m);
    SetWindowPos(m.tab->hwnd, nullptr, 0, top, std::max<LONG>(1, rc.right), std::max<LONG>(1, rc.bottom - top),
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

void Close(HWND h) {
    if (g_tabOp) { PostMessageW(h, kMsgClose, 0, 0); return; }
    if (g_modalDepth > 0 && !IsWindowEnabled(h)) return;      // its page shows a dialog
    std::unique_ptr<Mini> m = Take(h);
    if (!m) return;
    KillTimer(h, kPollTimer);
    ShowWindow(h, SW_HIDE);
    DestroyPreviewTab(std::move(m->tab));
    DestroyWindow(h);
}

void Adopt(HWND h) {
    if (g_tabOp) { PostMessageW(h, kMsgAdopt, 0, 0); return; }
    if (g_modalDepth > 0) return;
    std::unique_ptr<Mini> m = Take(h);
    if (!m || !m->tab) return;
    KillTimer(h, kPollTimer);
    Log("mini window: opened as a tab");
    MainWindowForward();
    Tab* t = AdoptPreviewTab(std::move(m->tab));
    DestroyWindow(h);
    if (t && t->hwnd) SetFocus(t->hwnd);
    InvalidateChrome();
}

// The size the user gave the last one is the next one's.
void RememberSize(const Mini& m) {
    if (m.full || IsZoomed(m.wnd) || IsIconic(m.wnd)) return;
    RECT r;
    GetWindowRect(m.wnd, &r);
    const int w = (int)std::lround((r.right - r.left) / m.scale), h = (int)std::lround((r.bottom - r.top) / m.scale);
    if (w == g_prefs.miniW && h == g_prefs.miniH) return;
    g_prefs.miniW = w;
    g_prefs.miniH = h;
    SaveSettings();
}

LRESULT CALLBACK WndProc(HWND h, UINT msg, WPARAM wParam, LPARAM lParam) {
    static const UINT fullScreen = RegisterWindowMessageW(L"WebKitFullScreen");   // (see OnFullScreenMessage)
    Mini* m = Of(h);
    if (msg == fullScreen && m) {
        if (!m->tab || m->tab->hwnd != (HWND)lParam) return FALSE;
        SetFull(*m, wParam != 0);
        return TRUE;
    }
    if (msg == ProfileTaskbarCreatedMessage()) { ProfileTaskbarButtonCreated(h); return 0; }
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
    case WM_EXITSIZEMOVE:
        RememberSize(*m);
        return 0;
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
        mm->ptMinTrackSize = { (LONG)(360 * m->scale), (LONG)(260 * m->scale) };
        return 0;
    }
    case WM_TIMER:
        if (wParam == kPollTimer) Poll(*m);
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
        Adopt(h);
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

bool MiniWindowCloseTab(unsigned long long tabId) {
    for (auto& m : s_minis)
        if (m->tab && m->tab->id == tabId) { PostMessageW(m->wnd, kMsgClose, 0, 0); return true; }
    return false;
}

void MiniWindowsCloseAll() {
    while (!s_minis.empty()) {
        std::unique_ptr<Mini> m = std::move(s_minis.back());
        s_minis.pop_back();
        KillTimer(m->wnd, kPollTimer);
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
        else Close(m->wnd);
        return true;
    }
    if (ctrl && !alt && !shift && k == 'W') { Close(m->wnd); return true; }
    if (ctrl && !alt && !shift && k == VK_RETURN && !m->full) { Adopt(m->wnd); return true; }
    if ((!ctrl && !alt && k == VK_F5) || (ctrl && !alt && !shift && k == 'R')) { WKPageReload(page); return true; }
    if (alt && !ctrl && !shift && k == VK_LEFT) { if (WKPageCanGoBack(page)) WKPageGoBack(page); return true; }
    if (alt && !ctrl && !shift && k == VK_RIGHT) { if (WKPageCanGoForward(page)) WKPageGoForward(page); return true; }
    return false;
}
