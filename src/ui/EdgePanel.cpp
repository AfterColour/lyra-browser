// Lyra - the panel of the Edge engine's badge (see EdgePanel.h).
//
// Built like the VPN's (ui/VpnPanel): a small window owned by the main window that closes when it loses
// the focus. On a site that Lyra's own engine shows although it asked for protected video, the panel
// offers the other engine.
#include "ui/EdgePanel.h"
#include "browser/EdgeTabs.h"
#include "browser/Tab.h"
#include "browser/TabManager.h"
#include "core/Localization.h"
#include "ui/Animation.h"
#include "ui/Chrome.h"
#include "ui/Draw.h"
#include "ui/MainWindow.h"
#include "ui/Theme.h"
#include "ui/Windows.h"

namespace {

enum Item { kNone, kSwitch, kDelete };

HWND s_popup = nullptr;
bool s_closing = false, s_tracking = false, s_edge = false, s_sure = false;
unsigned long long s_tabId = 0;
DWORD s_closedAt = 0;
int s_hover = kNone, s_down = kNone;
float s_height = 0;
RectF s_switch, s_delete;
std::unique_ptr<Font> s_fTitle, s_fText, s_fGlyph;

constexpr float kW = 350, kPad = 18;
constexpr UINT_PTR kSureTimer = 1;

Color PopupBg() { return g_dark ? Color(37, 39, 44) : Color(255, 255, 255); }

void MakeFonts() {
    auto make = [](float px, int style) {
        auto f = std::make_unique<Font>(L"Segoe UI Variable Text", px, style, UnitPixel);
        if (!f->IsAvailable()) f = std::make_unique<Font>(L"Segoe UI", px, style, UnitPixel);
        return f;
    };
    s_fTitle = make(S(15), FontStyleBold);
    s_fText = make(S(13), FontStyleRegular);
    s_fGlyph = MakeIconFont(S(14));
}

std::wstring Title() {
    return s_edge ? Tr(L"The Edge engine shows this page", L"Страницу показывает движок Edge")
                  : Tr(L"Protected video", L"Защищённое видео");
}

std::wstring Lead() {
    return s_edge ? Tr(L"The site needs video protection (DRM), which Lyra does not have. So it is open in the built-in engine of Microsoft Edge (WebView2).",
                       L"Сайту нужна защита видео (DRM), которой в Lyra нет. Поэтому он открыт во встроенном движке Microsoft Edge (WebView2).")
                  : Tr(L"This site has video with protection (DRM), and Lyra's engine cannot play it. The engine of Microsoft Edge, built into Windows, can.",
                       L"На этом сайте есть видео с защитой (DRM), и движок Lyra его не проигрывает. Встроенный в Windows движок Microsoft Edge может.");
}

struct Fact { const wchar_t* glyph; std::wstring text; };
std::vector<Fact> Facts() {
    return { { L"\uE8D7", Tr(L"You sign in to the site separately, once.", L"Войти на сайт нужно отдельно, один раз.") },
             { L"\uE72E", Tr(L"Lyra's ad blocker and tracking protection do not work there.", L"Блокировщик рекламы и защита от слежки Lyra там не работают.") },
             { L"\uE774", Tr(L"Lyra's VPN works there, its location override does not.", L"VPN Lyra там работает, а подмена локации нет.") } };
}

std::wstring SwitchText() { return s_edge ? Tr(L"Open in Lyra's engine", L"Открыть в движке Lyra") : Tr(L"Open in the Edge engine", L"Открыть в движке Edge"); }
std::wstring DeleteText() {
    return s_sure ? Tr(L"Delete? You will be signed out", L"Удалить? Придётся войти снова") : Tr(L"Delete the site's data", L"Удалить данные сайта");
}

float TextH(const std::wstring& text, const Font* f, float width) {
    static Bitmap bmp(1, 1, PixelFormat32bppPARGB);
    UiGraphics g(&bmp);
    RectF box;
    g.MeasureString(text.c_str(), -1, f, RectF(0, 0, width, 2000), StringFormat::GenericTypographic(), &box);
    return std::ceil(box.Height) + S(1);
}

constexpr float kTitleY = 14, kLeadGap = 8, kFactGap = 8, kButtonH = 34;

void Build() {
    const float inner = S(kW - kPad * 2);
    float y = S(kTitleY) + TextH(Title(), s_fTitle.get(), inner) + S(kLeadGap);
    y += TextH(Lead(), s_fText.get(), inner) + S(12);
    for (const Fact& f : Facts()) y += TextH(f.text, s_fText.get(), inner - S(28)) + S(kFactGap);
    y += S(6);
    s_switch = RectF(S(kPad), y, inner, S(kButtonH));
    y += S(kButtonH);
    s_delete = RectF();
    if (s_edge) {
        s_delete = RectF(S(kPad), y + S(6), inner, S(kButtonH));
        y += S(6 + kButtonH);
    }
    s_height = std::ceil(y + S(16));
}

int HitAt(int px, int py) {
    return s_switch.Contains((float)px, (float)py) ? kSwitch : s_delete.Contains((float)px, (float)py) ? kDelete : kNone;
}

void PutPopup() {
    RECT cr;
    GetClientRect(g_hWnd, &cr);
    const RectF a = EdgeAnchor();
    const float w = S(kW);
    const float x = std::max(S(8), std::min(a.GetRight() - w, (float)cr.right - S(8) - w));
    POINT tl = { (LONG)x, (LONG)ChromePopupY(a, s_height, S(8)) };
    ClientToScreen(g_hWnd, &tl);
    SetWindowPos(s_popup, nullptr, tl.x, tl.y, (int)w, (int)s_height, SWP_NOZORDER | SWP_NOACTIVATE);
}

void Paint(HDC hdc) {
    RECT rc;
    GetClientRect(s_popup, &rc);
    PaintBuffered(hdc, rc, true, [&](UiGraphics& g) {
        const Theme& T = g_th;
        g.SetSmoothingMode(SmoothingModeHighQuality);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
        SolidBrush bg(PopupBg()), text(T.text), text2(T.text2);
        g.FillRectangle(&bg, 0, 0, rc.right, rc.bottom);
        StringFormat wrap(StringFormat::GenericTypographic());
        const float pad = S(kPad), inner = S(kW - kPad * 2);
        auto put = [&](const std::wstring& s, const Font* f, float x, float y, float w, const Brush& b) {
            const float h = TextH(s, f, w);
            g.DrawString(s.c_str(), -1, f, RectF(x, y, w, h + S(4)), &wrap, &b);
            return h;
        };
        float y = S(kTitleY);
        y += put(Title(), s_fTitle.get(), pad, y, inner, text) + S(kLeadGap);
        y += put(Lead(), s_fText.get(), pad, y, inner, text) + S(12);
        for (const Fact& f : Facts()) {
            DrawGlyph(g, f.glyph, RectF(pad, y, S(18), S(18)), T.icon, s_fGlyph.get());
            y += put(f.text, s_fText.get(), pad + S(28), y, inner - S(28), text2) + S(kFactGap);
        }
        StringFormat cf(StringFormat::GenericTypographic());
        cf.SetFormatFlags(cf.GetFormatFlags() | StringFormatFlagsNoWrap);
        cf.SetTrimming(StringTrimmingEllipsisCharacter);
        cf.SetAlignment(StringAlignmentCenter);
        cf.SetLineAlignment(StringAlignmentCenter);
        auto button = [&](int id, const RectF& r, const std::wstring& label, bool accent, const Color& ink) {
            if (accent) FillRound(g, T.accent, r, S(8));
            else {
                GraphicsPath p;
                AddRound(p, r, S(8));
                Pen pen(T.fieldBorder, 1.f);
                g.DrawPath(&pen, &p);
            }
            if (s_hover == id) FillRound(g, accent ? Color(s_down == id ? 40 : 24, 0, 0, 0) : s_down == id ? T.pressed : T.hover, r, S(8));
            SolidBrush b(accent ? Color(255, 255, 255) : ink);
            g.DrawString(label.c_str(), -1, s_fText.get(), r, &cf, &b);
        };
        button(kSwitch, s_switch, SwitchText(), !s_edge, T.text);
        if (s_edge) button(kDelete, s_delete, DeleteText(), false, g_dark ? Color(255, 138, 128) : Color(196, 43, 28));
    });
}

void Act(int id) {
    TabHere t = FindTab(s_tabId);
    if (!t) { EdgePanelClose(); return; }
    if (id == kSwitch) {
        const bool edge = !s_edge;
        EdgePanelClose();
        EdgeTabSwitch(*t, edge);
        return;
    }
    if (!s_sure) {                                       // the question goes away by itself
        s_sure = true;
        SetTimer(s_popup, kSureTimer, 4000, nullptr);
        InvalidateRect(s_popup, nullptr, FALSE);
        return;
    }
    EdgePanelClose();
    EdgeTabDeleteSiteData(*t);
}

LRESULT CALLBACK PopupProc(HWND h, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(h, &ps);
        if (h == s_popup) Paint(hdc);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_ACTIVATE:
        if (LOWORD(wParam) == WA_INACTIVE) PostMessageW(h, WM_CLOSE, 0, 0);
        return 0;
    case WM_CLOSE:
        if (h == s_popup) EdgePanelClose();
        return 0;
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) EdgePanelClose();
        return 0;
    case WM_TIMER:
        if (wParam == kSureTimer) { KillTimer(h, kSureTimer); s_sure = false; InvalidateRect(h, nullptr, FALSE); }
        return 0;
    case WM_MOUSEMOVE: {
        const int hit = HitAt(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        if (hit != s_hover) { s_hover = hit; InvalidateRect(h, nullptr, FALSE); }
        if (!s_tracking) {
            TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, h, 0 };
            TrackMouseEvent(&tme);
            s_tracking = true;
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        s_tracking = false;
        if (s_hover) { s_hover = kNone; InvalidateRect(h, nullptr, FALSE); }
        return 0;
    case WM_LBUTTONDOWN:
        s_down = HitAt(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    case WM_LBUTTONUP: {
        const int hit = HitAt(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)), down = s_down;
        s_down = kNone;
        InvalidateRect(h, nullptr, FALSE);
        if (hit == down && hit != kNone) Act(hit);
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
        s_hover = s_down = kNone;
        return 0;
    }
    return DefWindowProcW(h, msg, wParam, lParam);
}

}  // namespace

bool EdgePanelVisible() { return s_popup != nullptr; }

void EdgePanelClose() {
    if (!s_popup || s_closing) return;
    s_closing = true;
    HWND h = s_popup;
    s_popup = nullptr;
    PopupFadeOut(h);
    PopupRevealStop(h);
    DestroyWindow(h);
    s_closing = false;
    s_closedAt = GetTickCount();
    InvalidateChrome();
}

void EdgePanelToggle() {
    if (s_popup) { EdgePanelClose(); return; }           // a second click on the badge closes it
    if (GetTickCount() - s_closedAt < 300) return;       // ...or already did, when the click took the focus
    const Tab* t = ActiveTab();
    if (!t || !g_hWnd || IsIconic(g_hWnd) || !EdgeTabOffers(*t)) return;
    static bool registered = false;
    HINSTANCE hi = GetModuleHandleW(nullptr);
    if (!registered) {
        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(wc);
        wc.style = CS_DROPSHADOW;
        wc.lpfnWndProc = InWindow<PopupProc>;
        wc.hInstance = hi;
        wc.lpszClassName = L"LyraEdgePanel";
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        if (!RegisterClassExW(&wc)) return;
        registered = true;
    }
    s_tabId = t->id;
    s_edge = EdgeTabState(*t) != nullptr;
    s_sure = false;
    MakeFonts();
    Build();
    s_popup = CreateWindowExW(WS_EX_TOOLWINDOW, L"LyraEdgePanel", L"", WS_POPUP, 0, 0, (int)S(kW), (int)s_height, g_hWnd, nullptr, hi, nullptr);
    if (!s_popup) return;
    PutPopup();
    const DWORD round = 2;                               // DWMWCP_ROUND (Windows 11)
    DwmSetWindowAttribute(s_popup, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &round, sizeof(round));
    const BOOL dark = g_dark;
    DwmSetWindowAttribute(s_popup, kDwmDarkMode, &dark, sizeof(dark));
    PopupShow(s_popup, true);
    SetForegroundWindow(s_popup);
    SetFocus(s_popup);
    InvalidateChrome();
}

// The state of one window (ui/Windows.h).
LYRA_WINDOW_STATE(s_popup, s_closing, s_tracking, s_edge, s_sure, s_tabId, s_closedAt, s_hover, s_down, s_height,
                  s_switch, s_delete, s_fTitle, s_fText, s_fGlyph);
