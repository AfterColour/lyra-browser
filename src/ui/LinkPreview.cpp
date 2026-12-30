// Lyra — предпросмотр ссылки: страница в плавающей карточке поверх текущей (Alt+клик).
//
// Two windows owned by the main window: a dark translucent layer over the page area (a click on
// it closes the preview) and, above it, the card: a header (title, site, "open as tab", close)
// and a web view under it. The view belongs to a real tab (TabManager's CreatePreviewTab: ad
// blocking, extensions' scripts) that is not in the tab list; "open as tab" moves the view into
// the main window and the tab list as it is, loaded, with its back/forward list.
//
// Alt+click is caught by a thread mouse hook: the page reports the link under the pointer
// (mouseDidMoveOverElement, Tab::hoverLink), so the hook knows the click is on a link without
// asking the page; the press and its release never reach the page.
#include "ui/LinkPreview.h"
#include "ui/Windows.h"
#include "app/Log.h"
#include "browser/StartPage.h"
#include "browser/Tab.h"
#include "browser/TabManager.h"
#include "core/Constants.h"
#include "core/Localization.h"
#include "core/Settings.h"
#include "core/StringUtils.h"
#include "core/Url.h"
#include "ui/Animation.h"
#include "ui/Chrome.h"
#include "ui/Draw.h"
#include "ui/MainWindow.h"
#include "ui/Theme.h"

namespace {

HWND s_dim = nullptr, s_card = nullptr;
std::unique_ptr<Tab> s_tab;                 // the previewed page
unsigned long long s_ownerTab = 0;          // the tab it was opened over
std::wstring s_url, s_title;
double s_progress = 0;
bool s_loading = false;
int s_hover = 0, s_down = 0;                // 1 open as tab, 2 close
bool s_tracking = false;
BYTE s_dimAlpha = 0;
HHOOK s_hook = nullptr;
bool s_swallowUp = false;                   // the release of a press that opened a preview
std::unique_ptr<Font> s_fGlyph;

constexpr UINT kMsgClose = WM_APP + 1, kMsgAdopt = WM_APP + 2;
constexpr UINT_PTR kPollTimer = 1;
constexpr float kHeader = 44, kBtn = 32;

Color PanelBg() { return g_dark ? Color(37, 39, 44) : Color(255, 255, 255); }
BYTE DimTarget() { return g_dark ? 120 : 90; }

// The page area of the main window, in screen coordinates.
RECT PageRect() {
    RECT cr;
    GetClientRect(g_hWnd, &cr);
    RECT r = { (LONG)g_L.pageL, (LONG)g_L.pageT, (LONG)(g_L.pageR > 0 ? g_L.pageR : (float)cr.right), (LONG)(g_L.pageB > 0 ? g_L.pageB : (float)cr.bottom) };
    if (r.right <= r.left) r.right = r.left + 1;
    if (r.bottom <= r.top) r.bottom = r.top + 1;
    MapWindowPoints(g_hWnd, nullptr, (POINT*)&r, 2);
    return r;
}

RECT CardRect(const RECT& page) {
    const int pw = page.right - page.left, ph = page.bottom - page.top;
    const int w = std::min(pw, std::clamp(pw - (int)S(96), std::min(pw, (int)S(360)), (int)S(1200)));
    const int h = std::min(ph, std::max(ph - (int)S(48), std::min(ph, (int)S(240))));
    const int x = page.left + (pw - w) / 2, y = page.top + (ph - h) / 2;
    return { x, y, x + w, y + h };
}

int HeaderH() { return (int)std::round(S(kHeader)); }

RectF ButtonRect(int i) {   // 1 open as tab, 2 close (from the right)
    RECT rc;
    GetClientRect(s_card, &rc);
    const float pad = S(8), b = S(kBtn);
    const float x = (float)rc.right - pad - b * (3 - i) - S(2) * (2 - i);
    return RectF(x, ((float)HeaderH() - b) / 2, b, b);
}

int HitAt(int x, int y) {
    if (y >= HeaderH()) return 0;
    for (int i = 1; i <= 2; ++i)
        if (ButtonRect(i).Contains((float)x, (float)y)) return i;
    return 0;
}

void Repaint() {
    if (s_card) {
        RECT r = { 0, 0, 0, HeaderH() };
        RECT rc;
        GetClientRect(s_card, &rc);
        r.right = rc.right;
        InvalidateRect(s_card, &r, FALSE);
    }
}

std::wstring ShownSite() {
    if (s_url.empty()) return std::wstring();
    const std::wstring host = HostOf(s_url);
    return host.compare(0, 4, L"www.") == 0 ? host.substr(4) : host;
}

void Paint(HDC hdc) {
    RECT rc;
    GetClientRect(s_card, &rc);
    RECT head = { 0, 0, rc.right, HeaderH() };
    PaintBuffered(hdc, head, true, [&](UiGraphics& g) {
        const Theme& T = g_th;
        g.SetSmoothingMode(SmoothingModeHighQuality);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
        SolidBrush bg(PanelBg());
        g.FillRectangle(&bg, 0, 0, head.right, head.bottom);

        Font* titleFont = g_fTabBold ? g_fTabBold.get() : g_fText.get();
        Font* siteFont = g_fTab ? g_fTab.get() : g_fText.get();
        const float pad = S(14);
        const float right = ButtonRect(1).X - S(8);
        StringFormat sf(StringFormat::GenericTypographic());
        sf.SetFormatFlags(sf.GetFormatFlags() | StringFormatFlagsNoWrap);
        sf.SetTrimming(StringTrimmingEllipsisCharacter);
        sf.SetLineAlignment(StringAlignmentCenter);
        const std::wstring site = ShownSite();
        float siteW = 0;
        if (!site.empty() && siteFont) {
            RectF box;
            g.MeasureString(site.c_str(), -1, siteFont, PointF(0, 0), &sf, &box);
            siteW = std::min(box.Width + S(2), (right - pad) * 0.45f);
        }
        const std::wstring title = s_title.empty() ? (s_loading ? Tr(L"Loading\x2026", L"Загрузка\x2026") : site) : s_title;
        const bool showSite = !site.empty() && title != site;
        float titleW = right - pad - (showSite ? siteW + S(10) : 0);
        if (titleFont && titleW > 0) {
            RectF box;
            g.MeasureString(title.c_str(), -1, titleFont, PointF(0, 0), &sf, &box);
            titleW = std::min(titleW, box.Width + S(2));
            SolidBrush br(T.text);
            g.DrawString(title.c_str(), -1, titleFont, RectF(pad, 0, titleW, (float)head.bottom), &sf, &br);
        }
        if (showSite && siteFont) {
            SolidBrush br(T.text2);
            g.DrawString(site.c_str(), -1, siteFont, RectF(pad + std::max(0.f, titleW) + S(10), 0, siteW, (float)head.bottom), &sf, &br);
        }

        static const wchar_t* const kGlyphs[] = { L"", L"", L"" };
        for (int i = 1; i <= 2; ++i) {
            const RectF b = ButtonRect(i);
            if (s_hover == i || s_down == i) FillRound(g, s_down == i ? T.pressed : T.hover, b, S(6));
            DrawGlyph(g, kGlyphs[i], b, T.icon, s_fGlyph.get());
        }

        Pen sep(T.sep, 1.f);
        g.DrawLine(&sep, 0.f, (float)head.bottom - 0.5f, (float)head.right, (float)head.bottom - 0.5f);
        if (s_loading) {
            SolidBrush acc(T.accent);
            const float w = (float)head.right * (float)std::clamp(s_progress, 0.08, 1.0);
            g.FillRectangle(&acc, 0.f, (float)head.bottom - S(2), w, S(2));
        }
    });
}

void Poll() {
    if (!s_tab || !s_tab->page) return;
    std::wstring title, url;
    if (WKStringRef t = WKPageCopyTitle(s_tab->page)) { title = WKStr(t); WKRelease(t); }
    url = TabAddress(*s_tab);
    const double progress = WKPageGetEstimatedProgress(s_tab->page);
    const bool loading = progress > 0 && progress < 1.0;
    if (title == s_title && (url.empty() || url == s_url) && loading == s_loading && (!loading || std::abs(progress - s_progress) < 0.01))
        return;
    s_title = title;
    if (!url.empty()) s_url = url;
    s_loading = loading;
    s_progress = progress;
    Repaint();
}

void LayoutView() {
    if (!s_card || !s_tab || !s_tab->hwnd) return;
    RECT rc;
    GetClientRect(s_card, &rc);
    const int top = HeaderH();
    SetWindowPos(s_tab->hwnd, nullptr, 0, top, rc.right, std::max<LONG>(1, rc.bottom - top),
                 SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

void Adopt() {
    if (!s_tab) return;
    std::unique_ptr<Tab> tab = std::move(s_tab);
    tab->url = s_url;
    if (!s_title.empty()) tab->title = s_title;
    HWND card = s_card, dim = s_dim;
    s_card = s_dim = nullptr;
    KillTimer(card, kPollTimer);
    Log("link preview: opened as a tab");
    SetForegroundWindow(g_hWnd);
    Tab* t = AdoptPreviewTab(std::move(tab));
    if (card) DestroyWindow(card);
    if (dim) DestroyWindow(dim);
    if (t && t->hwnd) SetFocus(t->hwnd);
    InvalidateChrome();
}

LRESULT CALLBACK CardProc(HWND h, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(h, &ps);
        Paint(hdc);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_SIZE:
        LayoutView();
        Repaint();
        return 0;
    case WM_TIMER:
        if (wParam == kPollTimer) Poll();
        return 0;
    case WM_ACTIVATE:
        // A click on the main window (its toolbar, its tabs): the preview is left.
        if (LOWORD(wParam) == WA_INACTIVE && (HWND)lParam == g_hWnd) PostMessageW(h, kMsgClose, 0, 0);
        else if (LOWORD(wParam) != WA_INACTIVE && s_tab && s_tab->hwnd) SetFocus(s_tab->hwnd);
        return 0;
    case WM_SYSCOMMAND:
        if ((wParam & 0xFFF0) == SC_KEYMENU) return 0;   // Alt released after Alt+click: no menu mode
        break;
    case kMsgClose:
        if (h == s_card) LinkPreviewClose();
        return 0;
    case kMsgAdopt:
        if (h == s_card) Adopt();
        return 0;
    case WM_MOUSEMOVE: {
        const int hit = HitAt(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        if (hit != s_hover) { s_hover = hit; Repaint(); }
        if (!s_tracking) {
            TRACKMOUSEEVENT t = { sizeof(t), TME_LEAVE, h, 0 };
            TrackMouseEvent(&t);
            s_tracking = true;
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        s_tracking = false;
        if (s_hover) { s_hover = 0; Repaint(); }
        return 0;
    case WM_LBUTTONDOWN:
        s_down = HitAt(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        if (s_down) { SetCapture(h); Repaint(); }
        return 0;
    case WM_LBUTTONUP: {
        const int hit = HitAt(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        const int down = s_down;
        s_down = 0;
        if (GetCapture() == h) ReleaseCapture();
        Repaint();
        if (!hit || hit != down) return 0;
        PostMessageW(h, hit == 1 ? kMsgAdopt : kMsgClose, 0, 0);
        return 0;
    }
    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT && (HWND)wParam == h) {
            POINT pt;
            GetCursorPos(&pt);
            ScreenToClient(h, &pt);
            SetCursor(LoadCursor(nullptr, HitAt(pt.x, pt.y) ? IDC_HAND : IDC_ARROW));
            return TRUE;
        }
        break;
    case WM_DESTROY:
        s_tracking = false;
        s_hover = s_down = 0;
        return 0;
    }
    return DefWindowProcW(h, msg, wParam, lParam);
}

double s_dimStart = 0;
bool DimTick() {                                         // (on the frame clock)
    if (!s_dim) return false;
    const float t = std::min(1.f, (float)(AnimMs() - s_dimStart) / 110.f * (float)std::max(25, g_prefs.animSpeed) / 100.f);
    s_dimAlpha = (BYTE)std::lround(DimTarget() * t);
    SetLayeredWindowAttributes(s_dim, 0, s_dimAlpha, LWA_ALPHA);
    return t < 1.f;
}

LRESULT CALLBACK DimProc(HWND h, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_MBUTTONDOWN:
        if (s_card) PostMessageW(s_card, kMsgClose, 0, 0);
        return 0;
    }
    return DefWindowProcW(h, msg, wParam, lParam);
}

bool RegisterClasses() {
    static bool registered = false;
    if (registered) return true;
    HINSTANCE hi = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = InWindow<DimProc>;
    wc.hInstance = hi;
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    wc.lpszClassName = L"LyraLinkPreviewDim";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    if (!RegisterClassExW(&wc)) return false;
    wc.style = CS_DROPSHADOW;
    wc.lpfnWndProc = InWindow<CardProc>;
    wc.hbrBackground = nullptr;
    wc.lpszClassName = L"LyraLinkPreviewCard";
    if (!RegisterClassExW(&wc)) return false;
    registered = true;
    return true;
}

bool IsPreviewableUrl(const std::wstring& url) {
    return _wcsnicmp(url.c_str(), L"http://", 7) == 0 || _wcsnicmp(url.c_str(), L"https://", 8) == 0 ||
           _wcsnicmp(url.c_str(), L"file:", 5) == 0;
}

// The tab whose view (or a window inside it) got the click.
Tab* TabOfWindow(HWND hwnd) {
    for (auto& t : g_tabs)
        if (t->state == TabState::Live && t->hwnd && (t->hwnd == hwnd || IsChild(t->hwnd, hwnd))) return t.get();
    return nullptr;
}

LRESULT CALLBACK MouseHook(int code, WPARAM wParam, LPARAM lParam) {
    if (code == HC_ACTION) {
        const MOUSEHOOKSTRUCT* m = (const MOUSEHOOKSTRUCT*)lParam;
        WindowScope scope(WindowOf(m->hwnd));
        if (wParam == WM_LBUTTONUP && s_swallowUp) { s_swallowUp = false; return 1; }
        if (wParam == WM_LBUTTONDOWN && (GetKeyState(VK_MENU) & 0x8000) && !(GetKeyState(VK_CONTROL) & 0x8000) &&
            !(GetKeyState(VK_SHIFT) & 0x8000) && g_prefs.linkPreview) {
            Tab* t = TabOfWindow(m->hwnd);
            if (t && IsPreviewableUrl(t->hoverLink)) {
                s_swallowUp = true;
                PostMessageW(g_hWnd, WM_APP_LINK_PREVIEW, 0, (LPARAM)new std::wstring(t->hoverLink));
                return 1;
            }
        }
    }
    return CallNextHookEx(s_hook, code, wParam, lParam);
}

// Developer test: LYRA_TEST_LINKPREVIEW=<url>[|<ms until it becomes a tab>] opens a preview a
// moment after start.
void CALLBACK TestAdoptTimer(HWND, UINT, UINT_PTR id, DWORD) {
    KillTimer(nullptr, id);
    if (s_card) Adopt();
}
void CALLBACK TestOpenTimer(HWND, UINT, UINT_PTR id, DWORD) {
    KillTimer(nullptr, id);
    wchar_t buf[2048] = {};
    if (!GetEnvironmentVariableW(L"LYRA_TEST_LINKPREVIEW", buf, ARRAYSIZE(buf))) return;
    std::wstring spec = buf, url = spec;
    UINT adoptMs = 0;
    const size_t bar = spec.find(L'|');
    if (bar != std::wstring::npos) { url = spec.substr(0, bar); adoptMs = (UINT)_wtoi(spec.c_str() + bar + 1); }
    Log("link preview test: %ls (adopt after %u ms)", url.c_str(), adoptMs);
    LinkPreviewOpen(url);
    if (adoptMs) WindowTimer(adoptMs, TestAdoptTimer);
}

}  // namespace

void LinkPreviewInit() {
    if (!s_hook) s_hook = SetWindowsHookExW(WH_MOUSE, MouseHook, nullptr, GetCurrentThreadId());
    wchar_t buf[8] = {};
    if (GetEnvironmentVariableW(L"LYRA_TEST_LINKPREVIEW", buf, ARRAYSIZE(buf))) WindowTimer(2500, TestOpenTimer);
}

bool LinkPreviewVisible() { return s_card != nullptr; }

void LinkPreviewOpen(const std::wstring& url) {
    Tab* owner = ActiveTab();
    if (!g_hWnd || g_closing || !owner || IsIconic(g_hWnd) || url.empty()) return;
    if (s_card) LinkPreviewClose();
    if (!RegisterClasses()) return;
    s_fGlyph = MakeIconFont(S(12));
    HINSTANCE hi = GetModuleHandleW(nullptr);
    const RECT page = PageRect();
    const RECT cr = CardRect(page);

    s_dim = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"LyraLinkPreviewDim", L"", WS_POPUP,
                            page.left, page.top, page.right - page.left, page.bottom - page.top, g_hWnd, nullptr, hi, nullptr);
    s_card = CreateWindowExW(WS_EX_TOOLWINDOW, L"LyraLinkPreviewCard", L"", WS_POPUP | WS_CLIPCHILDREN,
                             cr.left, cr.top, cr.right - cr.left, cr.bottom - cr.top, s_dim ? s_dim : g_hWnd, nullptr, hi, nullptr);
    if (!s_card) {
        if (s_dim) DestroyWindow(s_dim);
        s_dim = nullptr;
        return;
    }
    const DWORD round = 2;                               // DWMWCP_ROUND (Windows 11)
    DwmSetWindowAttribute(s_card, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &round, sizeof(round));
    const BOOL dark = g_dark;
    DwmSetWindowAttribute(s_card, kDwmDarkMode, &dark, sizeof(dark));

    const int hh = HeaderH();
    RECT vr = { 0, hh, cr.right - cr.left, std::max<LONG>(hh + 1, cr.bottom - cr.top) };
    s_tab = CreatePreviewTab(s_card, vr, owner->privateTab);
    if (!s_tab) {
        DestroyWindow(s_card);
        if (s_dim) DestroyWindow(s_dim);
        s_card = s_dim = nullptr;
        return;
    }
    s_ownerTab = owner->id;
    s_url = url;
    s_title.clear();
    s_loading = true;
    s_progress = 0;
    s_tab->url = url;
    const std::string target = ResolveNavigation(url);
    if (WKURLRef u = WKURLCreateWithUTF8CString(target.c_str())) {
        WKPageLoadURL(s_tab->page, u);
        WKRelease(u);
    }
    Log("link preview: open %ls", HostOf(url).c_str());

    if (s_dim) {
        s_dimAlpha = g_prefs.animations ? 0 : DimTarget();
        SetLayeredWindowAttributes(s_dim, 0, s_dimAlpha, LWA_ALPHA);
        ShowWindow(s_dim, SW_SHOWNOACTIVATE);
        if (g_prefs.animations) { s_dimStart = AnimMs(); AnimAddTicker(DimTick); }
    }
    LayoutView();
    PopupShow(s_card, true);
    SetForegroundWindow(s_card);
    if (s_tab && s_tab->hwnd) SetFocus(s_tab->hwnd);
    SetTimer(s_card, kPollTimer, 150, nullptr);
}

void LinkPreviewClose() {
    if (!s_card && !s_tab) return;
    HWND card = s_card, dim = s_dim;
    s_card = s_dim = nullptr;
    std::unique_ptr<Tab> tab = std::move(s_tab);
    if (card) {
        KillTimer(card, kPollTimer);
        PopupFadeOut(card);
    }
    if (tab) DestroyPreviewTab(std::move(tab));
    if (card) DestroyWindow(card);
    if (dim) DestroyWindow(dim);
    s_ownerTab = 0;
    if (Tab* t = ActiveTab())
        if (t->hwnd && !g_closing) { SetForegroundWindow(g_hWnd); SetFocus(t->hwnd); }
}

void LinkPreviewReposition() {
    if (!s_card || IsIconic(g_hWnd)) return;
    const RECT page = PageRect();
    const RECT cr = CardRect(page);
    if (s_dim) SetWindowPos(s_dim, nullptr, page.left, page.top, page.right - page.left, page.bottom - page.top,
                            SWP_NOZORDER | SWP_NOACTIVATE);
    SetWindowPos(s_card, nullptr, cr.left, cr.top, cr.right - cr.left, cr.bottom - cr.top, SWP_NOZORDER | SWP_NOACTIVATE);
}

void LinkPreviewTick() {
    if (!s_card) return;
    Tab* t = ActiveTab();
    if (!t || t->id != s_ownerTab) LinkPreviewClose();
}

bool LinkPreviewHandleKey(const MSG& m) {
    if (!s_card || (m.message != WM_KEYDOWN && m.message != WM_SYSKEYDOWN)) return false;
    if (m.hwnd != s_card && !IsChild(s_card, m.hwnd)) return false;
    const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    const bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
    const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    if (!ctrl && !alt && !shift && m.wParam == VK_ESCAPE) { LinkPreviewClose(); return true; }
    if (ctrl && !alt && !shift && m.wParam == 'W') { LinkPreviewClose(); return true; }
    if (ctrl && !alt && !shift && m.wParam == VK_RETURN) { Adopt(); return true; }
    return false;
}

WKPageRef LinkPreviewNewPage(const void* clientInfo, WKPageConfigurationRef conf) {
    if (!s_tab || !s_card || !IsPreviewContext(clientInfo, s_tab->id)) return nullptr;
    const bool priv = s_tab->privateTab;
    Tab* t = CreateTabWithConfiguration(conf, true);
    if (!t) return nullptr;
    t->privateTab = priv;
    PostMessageW(s_card, kMsgClose, 0, 0);              // not from inside the previewed page's callback
    return (WKPageRef)WKRetain(t->page);
}

// The state of one window (ui/Windows.h).
LYRA_WINDOW_STATE(s_dim, s_card, s_tab, s_ownerTab, s_url, s_title, s_progress, s_loading, s_hover, s_down,
                  s_tracking, s_dimAlpha, s_swallowUp, s_fGlyph, s_dimStart);
