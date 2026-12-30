// Lyra - the open page's address as a QR code (see QrPopup.h).
#include "ui/QrPopup.h"
#include "ui/Windows.h"
#include "app/Log.h"
#include "browser/Reader.h"
#include "browser/Tab.h"
#include "browser/TabManager.h"
#include "core/CleanUrl.h"
#include "core/Localization.h"
#include "core/QrCode.h"
#include "core/Settings.h"
#include "core/StringUtils.h"
#include "core/Url.h"
#include "ui/Animation.h"
#include "ui/BookmarkPopup.h"
#include "ui/Chrome.h"
#include "ui/Dialogs.h"
#include "ui/Draw.h"
#include "ui/MainWindow.h"
#include "ui/Screenshot.h"
#include "ui/Theme.h"

#include <dwmapi.h>

namespace {

HWND s_popup = nullptr;
QrCode s_code;
std::wstring s_url;
int s_hover = 0, s_down = 0;                  // 1 copy, 2 save
bool s_tracking = false, s_closing = false;
std::unique_ptr<Font> s_fTitle, s_fText, s_fSmall, s_fBold;

// Logical (96 DPI) layout
constexpr float kW = 300, kPad = 20, kTitleY = 16, kHintY = 40, kCodeY = 68, kCode = 220, kUrlY = 298, kButtonsY = 328,
                kRowH = 32, kH = 380;

Color PopupBg() { return g_dark ? Color(37, 39, 44) : Color(255, 255, 255); }

RectF CopyRect() { return RectF(S(kPad), S(kButtonsY), S((kW - kPad * 2 - 8) / 2), S(kRowH)); }
RectF SaveRect() {
    const RectF c = CopyRect();
    return RectF(c.GetRight() + S(8), c.Y, c.Width, c.Height);
}

int HitAt(int x, int y) {
    if (CopyRect().Contains((float)x, (float)y)) return 1;
    if (SaveRect().Contains((float)x, (float)y)) return 2;
    return 0;
}

std::wstring PageUrl() {
    Tab* t = ActiveTab();
    if (!t) return L"";
    std::wstring url = ReaderShownUrl(t->url);
    if (!CanBookmark(url) || url.compare(0, 5, L"file:") == 0) return L"";
    return g_prefs.stripTracking ? StripTrackingParams(url) : url;
}

void MakeFonts() {
    auto make = [](float px, int style) {
        auto f = std::make_unique<Font>(L"Segoe UI Variable Text", px, style, UnitPixel);
        if (!f->IsAvailable()) f = std::make_unique<Font>(L"Segoe UI", px, style, UnitPixel);
        return f;
    };
    s_fTitle = make(S(14), FontStyleBold);
    s_fText = make(S(13), FontStyleRegular);
    s_fSmall = make(S(12), FontStyleRegular);
    s_fBold = make(S(13), FontStyleBold);
}

// The code as a picture: black on white, `px` pixels per module, a quiet zone of four modules.
std::vector<BYTE> Rows(int px, uint32_t& side) {
    const int n = s_code.size + 8;
    side = (uint32_t)(n * px);
    std::vector<BYTE> rows((size_t)side * side * 4, 255);
    for (int y = 0; y < s_code.size; ++y)
        for (int x = 0; x < s_code.size; ++x) {
            if (!s_code.At(x, y)) continue;
            for (int dy = 0; dy < px; ++dy) {
                BYTE* p = rows.data() + (((size_t)(y + 4) * px + dy) * side + (size_t)(x + 4) * px) * 4;
                for (int dx = 0; dx < px; ++dx, p += 4) p[0] = p[1] = p[2] = 0;
            }
        }
    return rows;
}

void Paint(HDC hdc) {
    RECT rc;
    GetClientRect(s_popup, &rc);
    PaintBuffered(hdc, rc, true, [&](UiGraphics& g) {
        const Theme& T = g_th;
        g.SetSmoothingMode(SmoothingModeHighQuality);
        g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
        SolidBrush bg(PopupBg());
        g.FillRectangle(&bg, 0, 0, rc.right, rc.bottom);

        StringFormat cf(StringFormat::GenericTypographic());
        cf.SetFormatFlags(cf.GetFormatFlags() | StringFormatFlagsNoWrap);
        cf.SetTrimming(StringTrimmingEllipsisCharacter);
        cf.SetAlignment(StringAlignmentCenter);
        cf.SetLineAlignment(StringAlignmentCenter);
        SolidBrush text(T.text), text2(T.text2);
        g.DrawString(Tr(L"Open on your phone", L"Открыть на телефоне"), -1, s_fTitle.get(),
                     RectF(S(kPad), S(kTitleY), S(kW - kPad * 2), S(22)), &cf, &text);
        g.DrawString(Tr(L"Point the phone's camera at the code", L"Наведите камеру телефона на код"), -1, s_fSmall.get(),
                     RectF(S(kPad), S(kHintY), S(kW - kPad * 2), S(18)), &cf, &text2);

        // The code on a white card, whole pixels per module so it stays sharp.
        const RectF card(S((kW - kCode) / 2), S(kCodeY), S(kCode), S(kCode));
        FillRound(g, Color(255, 255, 255), card, S(10));
        if (!g_dark) {
            GraphicsPath p;
            AddRound(p, card, S(10));
            Pen pen(T.fieldBorder, 1.f);
            g.DrawPath(&pen, &p);
        }
        if (s_code.size) {
            const int n = s_code.size + 6;
            const int px = std::max(1, (int)std::floor(card.Width / n));
            const int x0 = (int)std::round(card.X + (card.Width - px * s_code.size) / 2);
            const int y0 = (int)std::round(card.Y + (card.Height - px * s_code.size) / 2);
            g.SetSmoothingMode(SmoothingModeNone);
            g.SetPixelOffsetMode(PixelOffsetModeHalf);
            SolidBrush black(Color(255, 0, 0, 0));
            for (int y = 0; y < s_code.size; ++y)
                for (int x = 0; x < s_code.size; ++x)
                    if (s_code.At(x, y)) g.FillRectangle(&black, x0 + x * px, y0 + y * px, px, px);
            g.SetSmoothingMode(SmoothingModeHighQuality);
            g.SetPixelOffsetMode(PixelOffsetModeDefault);
        }

        // The address without the scheme (the start of it says the most).
        std::wstring shown = s_url;
        for (const wchar_t* scheme : { L"https://", L"http://" })
            if (shown.compare(0, wcslen(scheme), scheme) == 0) { shown.erase(0, wcslen(scheme)); break; }
        if (shown.compare(0, 4, L"www.") == 0) shown.erase(0, 4);
        g.DrawString(shown.c_str(), -1, s_fSmall.get(), RectF(S(kPad), S(kUrlY), S(kW - kPad * 2), S(18)), &cf, &text2);

        for (int i = 1; i <= 2; ++i) {
            const RectF r = i == 1 ? CopyRect() : SaveRect();
            if (s_hover == i) FillRound(g, T.hover, r, S(7));
            GraphicsPath p;
            AddRound(p, r, S(7));
            Pen pen(T.fieldBorder, 1.f);
            g.DrawPath(&pen, &p);
            g.DrawString(i == 1 ? Tr(L"Copy image", L"Копировать") : Tr(L"Save\x2026", L"Сохранить\x2026"), -1, s_fText.get(), r, &cf, &text);
        }
    });
}

void Close() {
    if (!s_popup || s_closing) return;
    s_closing = true;
    HWND h = s_popup;
    s_popup = nullptr;
    PopupFadeOut(h);
    DestroyWindow(h);
    s_closing = false;
}

void Copy() {
    uint32_t side = 0;
    std::vector<BYTE> rows = Rows(10, side);
    ShowToast(ImageCopyToClipboard(rows, side, side) ? Tr(L"QR code copied", L"QR-код скопирован")
                                                     : Tr(L"Could not copy the QR code", L"Не удалось скопировать QR-код"));
}

void Save() {
    std::wstring site = HostOf(s_url);
    if (site.compare(0, 4, L"www.") == 0) site.erase(0, 4);
    for (auto& c : site) if (wcschr(L"\\/:*?\"<>|", c)) c = L'_';
    const std::wstring path = PickSaveFile(g_hWnd, Tr(L"Save QR code", L"Сохранить QR-код"), L"QR " + site + L".png",
                                           Tr(L"PNG image", L"Изображение PNG"), L"*.png", L"png");
    if (path.empty()) return;
    uint32_t side = 0;
    std::vector<BYTE> rows = Rows(10, side);
    const bool ok = ImageSavePng(rows, side, side, path);
    Log("qr: saved %ux%u (%d modules) to %ls: %s", side, side, s_code.size, path.c_str(), ok ? "ok" : "failed");
    ShowToast(ok ? Tr(L"QR code saved", L"QR-код сохранён") : Tr(L"Could not save the QR code", L"Не удалось сохранить QR-код"));
}

LRESULT CALLBACK PopupProc(HWND h, UINT msg, WPARAM wParam, LPARAM lParam) {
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
    case WM_ACTIVATE:
        if (LOWORD(wParam) == WA_INACTIVE) PostMessageW(h, WM_CLOSE, 0, 0);
        return 0;
    case WM_CLOSE:
        if (h == s_popup) Close();
        return 0;
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) { Close(); return 0; }
        break;
    case WM_MOUSEMOVE: {
        const int hit = HitAt(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        if (hit != s_hover) { s_hover = hit; InvalidateRect(h, nullptr, FALSE); }
        if (!s_tracking) {
            TRACKMOUSEEVENT t = { sizeof(t), TME_LEAVE, h, 0 };
            TrackMouseEvent(&t);
            s_tracking = true;
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        s_tracking = false;
        if (s_hover) { s_hover = 0; InvalidateRect(h, nullptr, FALSE); }
        return 0;
    case WM_LBUTTONDOWN:
        s_down = HitAt(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        return 0;
    case WM_LBUTTONUP: {
        const int hit = HitAt(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        const int down = s_down;
        s_down = 0;
        if (!hit || hit != down) return 0;
        Close();                                   // the toast and the Save dialog belong to the main window
        if (hit == 1) Copy(); else Save();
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

} // namespace

bool QrPopupCanShow() { return !PageUrl().empty(); }

void QrPopupShow() {
    if (s_popup) { Close(); return; }
    if (!g_hWnd) return;
    s_url = PageUrl();
    if (s_url.empty()) { MessageBeep(MB_ICONWARNING); return; }
    s_code = QrEncode(ToUtf8(s_url));
    Log("qr: %d modules for %zu bytes", s_code.size, ToUtf8(s_url).size());
    if (!s_code.size) {
        ShowToast(Tr(L"This address is too long for a QR code", L"Адрес слишком длинный для QR-кода"));
        return;
    }

    static bool registered = false;
    HINSTANCE hi = GetModuleHandleW(nullptr);
    if (!registered) {
        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(wc);
        wc.style = CS_DROPSHADOW;
        wc.lpfnWndProc = InWindow<PopupProc>;
        wc.hInstance = hi;
        wc.lpszClassName = L"LyraQrPopup";
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        if (!RegisterClassExW(&wc)) return;
        registered = true;
    }
    MakeFonts();

    // Under the "More" button, its right edge lined up with the button's.
    RECT cr;
    GetClientRect(g_hWnd, &cr);
    const RectF anchor = ChromeMenuAnchor();
    const float w = S(kW), hgt = S(kH);
    float x = std::min(anchor.GetRight() - w, (float)cr.right - S(8) - w);
    x = std::max(S(8), x);
    POINT tl = { (LONG)x, (LONG)ChromePopupY(anchor, hgt, S(4)) };
    ClientToScreen(g_hWnd, &tl);
    s_popup = CreateWindowExW(WS_EX_TOOLWINDOW, L"LyraQrPopup", L"", WS_POPUP, tl.x, tl.y, (int)w, (int)hgt, g_hWnd, nullptr, hi, nullptr);
    if (!s_popup) return;
    const DWORD round = 2;                               // DWMWCP_ROUND (Windows 11)
    DwmSetWindowAttribute(s_popup, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &round, sizeof(round));
    const BOOL dark = g_dark;
    DwmSetWindowAttribute(s_popup, kDwmDarkMode, &dark, sizeof(dark));
    PopupShow(s_popup, true);
    SetForegroundWindow(s_popup);
    SetFocus(s_popup);
}

// The state of one window (ui/Windows.h).
LYRA_WINDOW_STATE(s_popup, s_code, s_url, s_hover, s_down, s_tracking, s_closing, s_fTitle, s_fText, s_fSmall,
                  s_fBold);
