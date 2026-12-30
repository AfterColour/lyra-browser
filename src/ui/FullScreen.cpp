// Lyra — полноэкранный режим для видео и элементов страницы.
#include "ui/FullScreen.h"
#include "ui/Windows.h"
#include "browser/EdgeTabs.h"
#include "browser/Tab.h"
#include "browser/TabManager.h"
#include "ui/AddressBar.h"
#include "ui/Chrome.h"
#include "ui/MainWindow.h"
#include "core/Localization.h"
#include "core/Url.h"
#include "ui/Draw.h"
#include "ui/Theme.h"

namespace {

// "example.com is in full screen" for a few seconds at the top of the screen: a page that fills it
// could draw a window or an address field of its own and pass for Windows or another site.
HWND s_notice = nullptr;
constexpr UINT_PTR kHideTimer = 1;
constexpr UINT kNoticeMs = 4000;

LRESULT CALLBACK NoticeProc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    switch (msg) {
    case WM_TIMER: KillTimer(h, kHideTimer); ShowWindow(h, SW_HIDE); return 0;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_NCHITTEST: return HTTRANSPARENT;
    }
    return DefWindowProcW(h, msg, w, l);
}

void NoticeHide() {
    if (!s_notice) return;
    KillTimer(s_notice, kHideTimer);
    ShowWindow(s_notice, SW_HIDE);
}

void NoticeShow(const Tab& t, const RECT& screenRect) {
    const EdgeState* edge = EdgeTabState(t);
    std::wstring site = HostOf(edge ? edge->url : t.pageUrl);
    if (site.empty()) site = L"Lyra";
    if (site.size() > 60) site = L"\u2026" + site.substr(site.size() - 60);      // the end of a host says whose it is
    const std::wstring text = Fill(Tr(L"{site} is in full screen. Press Esc to leave it", L"{site} во весь экран. Нажмите Esc, чтобы выйти"), L"{site}", site);
    Font* font = g_fText.get();
    if (!font) return;
    if (!s_notice) {
        WNDCLASSEXW wc = { sizeof(wc) };
        wc.lpfnWndProc = InWindow<NoticeProc>;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"LyraFullScreenNotice";
        RegisterClassExW(&wc);
        s_notice = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, wc.lpszClassName, L"", WS_POPUP,
                                   0, 0, 1, 1, g_hWnd, nullptr, wc.hInstance, nullptr);
        if (!s_notice) return;
    }
    RectF box;
    {
        Bitmap probe(1, 1, PixelFormat32bppPARGB);
        UiGraphics pg(&probe);
        pg.MeasureString(text.c_str(), -1, font, PointF(0, 0), StringFormat::GenericTypographic(), &box);
    }
    const int h = (int)S(44);
    const int w = std::min((int)std::ceil(box.Width + S(44)), (int)(screenRect.right - screenRect.left));
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HDC screen = GetDC(nullptr), mem = CreateCompatibleDC(screen);
    if (HBITMAP dib = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0)) {
        HGDIOBJ old = SelectObject(mem, dib);
        {
            Bitmap canvas(w, h, w * 4, PixelFormat32bppPARGB, (BYTE*)bits);
            UiGraphics g(&canvas);
            g.Clear(Color(0, 0, 0, 0));
            g.SetSmoothingMode(SmoothingModeHighQuality);
            g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
            GraphicsPath p;
            AddRound(p, RectF(0.5f, 0.5f, (float)w - 1, (float)h - 1), S(12));
            SolidBrush bg(g_th.popup);
            g.FillPath(&bg, &p);
            Pen border(g_th.fieldBorder, 1.f);
            g.DrawPath(&border, &p);
            StringFormat sf(StringFormat::GenericTypographic());
            sf.SetFormatFlags(sf.GetFormatFlags() | StringFormatFlagsNoWrap);
            sf.SetAlignment(StringAlignmentCenter);
            sf.SetLineAlignment(StringAlignmentCenter);
            SolidBrush tb(g_th.text);
            g.DrawString(text.c_str(), -1, font, RectF(0, 0, (float)w, (float)h), &sf, &tb);
        }
        POINT dst = { (screenRect.left + screenRect.right - w) / 2, screenRect.top + (int)S(28) }, src = { 0, 0 };
        SIZE size = { w, h };
        BLENDFUNCTION blend = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
        UpdateLayeredWindow(s_notice, screen, &dst, &size, mem, &src, 0, &blend, ULW_ALPHA);
        SelectObject(mem, old);
        DeleteObject(dib);
    }
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    SetWindowPos(s_notice, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    SetTimer(s_notice, kHideTimer, kNoticeMs, nullptr);
}

}  // namespace

// Leaves element fullscreen on the window side. Called for WebKit's exit message and when the
// fullscreen tab goes away without WebKit telling us (tab closed, page crashed).
void RestoreFromFullScreen() {
    if (!g_fullScreenView) return;
    NoticeHide();
    g_fullScreenView = nullptr;
    SetWindowLongPtrW(g_hWnd, GWL_STYLE, g_savedStyle);
    SetWindowPlacement(g_hWnd, &g_savedPlacement);
    SetWindowPos(g_hWnd, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    RefreshLayout();
    InvalidateRect(g_hWnd, nullptr, FALSE);
}

LRESULT OnFullScreenMessage(bool enter, HWND view) {
    if (!enter) {
        RestoreFromFullScreen();
        return TRUE;
    }
    if (g_fullScreenView) return TRUE;              // already fullscreen
    Tab* t = ActiveTab();
    if (!t || t->hwnd != view) return FALSE;        // a background tab: let WebKit handle it
    if (IsEditing()) ShowWindow(g_urlEdit, SW_HIDE);

    g_savedStyle = GetWindowLongPtrW(g_hWnd, GWL_STYLE);
    g_savedPlacement.length = sizeof(g_savedPlacement);
    GetWindowPlacement(g_hWnd, &g_savedPlacement);
    g_fullScreenView = view;

    MONITORINFO mi = { sizeof(mi) };
    GetMonitorInfoW(MonitorFromWindow(g_hWnd, MONITOR_DEFAULTTONEAREST), &mi);
    const RECT& m = mi.rcMonitor;
    SetWindowLongPtrW(g_hWnd, GWL_STYLE, (g_savedStyle & ~WS_OVERLAPPEDWINDOW) | WS_POPUP);
    // WM_SIZE -> RefreshLayout() gives the view the whole client area (see LayoutWebViews).
    SetWindowPos(g_hWnd, HWND_TOP, m.left, m.top, m.right - m.left, m.bottom - m.top,
                 SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
    RefreshLayout();
    SetFocus(view);
    NoticeShow(*t, m);
    return TRUE;
}

// The page shown fullscreen must leave fullscreen before another tab is shown.
void ExitFullScreenForTabSwitch() {
    if (!g_fullScreenView) return;
    for (auto& tp : g_tabs) {
        if (tp->hwnd == g_fullScreenView && tp->page) {
            if (tp->edge) EdgeTabExitFullScreen(*tp);
            else WKPageRequestExitFullScreen(tp->page);   // WebKit answers with the exit message
            break;
        }
    }
    RestoreFromFullScreen();                          // in case the page does not answer
}

// The state of one window (ui/Windows.h).
LYRA_WINDOW_STATE(s_notice);
