// Lyra — «Сделать приложением»: имя, значок и ярлыки сайта, который станет приложением.
#include "ui/AppDialog.h"
#include "ui/Windows.h"
#include "browser/Favicons.h"
#include "browser/Tab.h"
#include "browser/TabManager.h"
#include "browser/WebApps.h"
#include "core/Constants.h"
#include "core/Localization.h"
#include "core/Settings.h"
#include "core/Url.h"
#include "ui/Animation.h"
#include "ui/Chrome.h"
#include "ui/Dialogs.h"
#include "ui/Draw.h"
#include "ui/MainWindow.h"
#include "ui/MiniWindow.h"
#include "ui/Theme.h"

namespace {

// What the pointer is over and what the keyboard is on.
enum Item { kNone, kName, kStart, kDesktop, kCancel, kCreate, kEnd };

HWND s_wnd = nullptr, s_edit = nullptr;
WNDPROC s_oldEdit = nullptr;
std::wstring s_url, s_name;              // the page; the name the panel itself put into the field
std::shared_ptr<Bitmap> s_source;        // the site's picture
std::unique_ptr<Bitmap> s_picture;       // the same as the app will have it
bool s_start = true, s_desktop = false;
bool s_asking = false, s_wanted = false; // the site's answer is not here yet; "Create" was pressed meanwhile
unsigned s_round = 0;                    // an answer for a panel closed since is dropped
int s_hover = kNone, s_down = kNone, s_focus = kName;
bool s_tracking = false, s_closing = false;
HFONT s_editFont = nullptr;
HBRUSH s_fieldBrush = nullptr;
std::unique_ptr<Font> s_fTitle, s_fText, s_fBold, s_fSmall, s_fGlyph;

// 96 DPI
constexpr float kW = 380, kPad = 20, kTitleY = 18, kIcon = 52, kRowY = 56, kFieldH = 32, kCheckY = 124, kCheckH = 32, kButtonsY = 204, kH = 256;

Color Bg() { return g_dark ? Color(37, 39, 44) : Color(255, 255, 255); }
Color FieldBg() { return g_dark ? Color(46, 48, 54) : Color(255, 255, 255); }

RectF RectOf(int item) {
    switch (item) {
    case kName: return RectF(S(kPad + kIcon + 14), S(kRowY), S(kW - kPad * 2 - kIcon - 14), S(kFieldH));
    case kStart: return RectF(S(kPad - 8), S(kCheckY), S(kW - kPad * 2 + 16), S(kCheckH));
    case kDesktop: return RectF(S(kPad - 8), S(kCheckY + kCheckH), S(kW - kPad * 2 + 16), S(kCheckH));
    case kCancel: return RectF(S(kW - kPad - 104 * 2 - 8), S(kButtonsY), S(104), S(32));
    case kCreate: return RectF(S(kW - kPad - 104), S(kButtonsY), S(104), S(32));
    }
    return RectF();
}

int HitAt(int x, int y) {
    for (int i = kStart; i < kEnd; ++i) if (RectOf(i).Contains((float)x, (float)y)) return i;
    return kNone;
}

void MakeFonts() {
    auto make = [](float px, int style) {
        auto f = std::make_unique<Font>(L"Segoe UI Variable Text", px, style, UnitPixel);
        if (!f->IsAvailable()) f = std::make_unique<Font>(L"Segoe UI", px, style, UnitPixel);
        return f;
    };
    s_fTitle = make(S(15), FontStyleBold);
    s_fText = make(S(13), FontStyleRegular);
    s_fBold = make(S(13), FontStyleBold);
    s_fSmall = make(S(12), FontStyleRegular);
    s_fGlyph = MakeIconFont(S(10));
    if (s_editFont) DeleteObject(s_editFont);
    s_editFont = CreateFontW(-(int)std::round(S(13)), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    if (s_fieldBrush) DeleteObject(s_fieldBrush);
    s_fieldBrush = CreateSolidBrush(ToColorRef(FieldBg()));
}

void MakePicture() { s_picture = WebAppPicture(s_source.get(), s_name, (int)std::lround(S(kIcon))); }

void Paint(HDC hdc) {
    RECT rc;
    GetClientRect(s_wnd, &rc);
    PaintBuffered(hdc, rc, true, [&](Graphics& g) {
        const Theme& T = g_th;
        g.SetSmoothingMode(SmoothingModeHighQuality);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
        SolidBrush bg(Bg());
        g.FillRectangle(&bg, 0, 0, rc.right, rc.bottom);
        StringFormat sf(StringFormat::GenericTypographic());
        sf.SetFormatFlags(sf.GetFormatFlags() | StringFormatFlagsNoWrap);
        sf.SetTrimming(StringTrimmingEllipsisCharacter);
        sf.SetLineAlignment(StringAlignmentCenter);
        StringFormat cf(StringFormat::GenericTypographic());
        cf.SetAlignment(StringAlignmentCenter);
        cf.SetLineAlignment(StringAlignmentCenter);
        SolidBrush text(T.text), text2(T.text2), white(Color(255, 255, 255));
        auto frame = [&](const RectF& r, const Color& c, float w) {
            GraphicsPath p;
            AddRound(p, r, S(7));
            Pen pen(c, w);
            g.DrawPath(&pen, &p);
        };

        g.DrawString(Tr(L"Make this site an app", L"Сделать сайт приложением"), -1, s_fTitle.get(), RectF(S(kPad), S(kTitleY), S(kW - kPad * 2), S(24)), &sf, &text);
        if (s_picture) g.DrawImage(s_picture.get(), RectF(S(kPad), S(kRowY), (float)s_picture->GetWidth(), (float)s_picture->GetHeight()));

        const RectF name = RectOf(kName);
        const bool typing = GetFocus() == s_edit;
        FillRound(g, FieldBg(), name, S(7));
        frame(name, typing ? T.accent : T.fieldBorder, typing ? S(2) : 1.f);
        std::wstring host = HostOf(s_url);
        if (host.compare(0, 4, L"www.") == 0) host = host.substr(4);
        g.DrawString(host.c_str(), -1, s_fSmall.get(), RectF(name.X + S(2), name.GetBottom() + S(4), name.Width - S(4), S(18)), &sf, &text2);

        auto check = [&](int item, bool on, const wchar_t* label) {
            const RectF r = RectOf(item);
            if (s_hover == item) FillRound(g, T.hover, r, S(7));
            const RectF box(r.X + S(8), r.Y + (r.Height - S(18)) / 2, S(18), S(18));
            GraphicsPath p;
            AddRound(p, box, S(4));
            if (on) {
                SolidBrush acc(T.accent);
                g.FillPath(&acc, &p);
                DrawGlyph(g, L"\uE73E", box, Color(255, 255, 255), s_fGlyph.get());
            } else {
                Pen pen(T.text2, 1.f);
                g.DrawPath(&pen, &p);
            }
            g.DrawString(label, -1, s_fText.get(), RectF(box.GetRight() + S(10), r.Y, r.Width - S(50), r.Height), &sf, &text);
            if (s_focus == item && !typing) frame(r, T.accent, S(1.5f));
        };
        check(kStart, s_start, Tr(L"In the Start menu", L"В меню «Пуск»"));
        check(kDesktop, s_desktop, Tr(L"On the desktop", L"На рабочем столе"));

        const RectF cancel = RectOf(kCancel), create = RectOf(kCreate);
        if (s_hover == kCancel) FillRound(g, T.hover, cancel, S(7));
        frame(cancel, T.fieldBorder, 1.f);
        g.DrawString(Tr(L"Cancel", L"Отмена"), -1, s_fText.get(), cancel, &cf, &text);
        Color c = T.accent;
        if (s_hover == kCreate) c = Color(255, (BYTE)std::min(255, c.GetR() + 18), (BYTE)std::min(255, c.GetG() + 18), (BYTE)std::min(255, c.GetB() + 18));
        FillRound(g, c, create, S(7));
        g.DrawString(s_wanted ? L"\x2026" : Tr(L"Create", L"Создать"), -1, s_fBold.get(), create, &cf, &white);
        if (!typing && (s_focus == kCancel || s_focus == kCreate)) {
            RectF r = RectOf(s_focus);
            r.Inflate(S(2), S(2));
            frame(r, T.accent, S(1.5f));
        }
    });
}

std::wstring Typed() {
    wchar_t buf[256] = {};
    if (s_edit) GetWindowTextW(s_edit, buf, 256);
    return buf;
}

void Create() {
    if (!s_wnd) return;
    if (s_asking) { s_wanted = true; InvalidateRect(s_wnd, nullptr, FALSE); return; }   // (a few seconds at most)
    const std::wstring id = WebAppCreate(Typed(), s_url, s_source.get(), s_start, s_desktop);
    AppDialogClose();
    if (!id.empty()) MiniWindowOpenApp(id);
    else MessageBeep(MB_ICONWARNING);
}

void Act(int item) {
    if (item == kStart) s_start = !s_start;
    else if (item == kDesktop) s_desktop = !s_desktop;
    else if (item == kCancel) { AppDialogClose(); return; }
    else if (item == kCreate) { Create(); return; }
    if (s_wnd) InvalidateRect(s_wnd, nullptr, FALSE);
}

// Keys of the panel and of its field.
bool Key(WPARAM k) {
    if (k == VK_ESCAPE) { AppDialogClose(); return true; }
    if (k == VK_RETURN) { Act(s_focus == kCancel && GetFocus() != s_edit ? kCancel : kCreate); return true; }
    if (k == VK_TAB) {
        const bool back = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        s_focus += back ? -1 : 1;
        if (s_focus < kName) s_focus = kCreate;
        if (s_focus >= kEnd) s_focus = kName;
        SetFocus(s_focus == kName ? s_edit : s_wnd);
        InvalidateRect(s_wnd, nullptr, FALSE);
        return true;
    }
    if (k == VK_SPACE && GetFocus() != s_edit) { Act(s_focus); return true; }
    return false;
}

LRESULT CALLBACK EditProc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_KEYDOWN && Key(w)) return 0;
    if (msg == WM_CHAR && (w == VK_RETURN || w == VK_ESCAPE || w == VK_TAB)) return 0;      // no beep
    if (msg == WM_KEYDOWN && w == 'A' && (GetKeyState(VK_CONTROL) & 0x8000)) { SendMessageW(h, EM_SETSEL, 0, -1); return 0; }
    if (msg == WM_SETFOCUS) s_focus = kName;
    if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS) InvalidateRect(GetParent(h), nullptr, FALSE);
    return CallWindowProcW(s_oldEdit, h, msg, w, l);
}

LRESULT CALLBACK Proc(HWND h, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(h, &ps);
        if (h == s_wnd) Paint(hdc);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_CTLCOLOREDIT:
        SetTextColor((HDC)wParam, ToColorRef(g_th.text));
        SetBkColor((HDC)wParam, ToColorRef(FieldBg()));
        return (LRESULT)s_fieldBrush;
    case WM_ACTIVATE:
        if (LOWORD(wParam) == WA_INACTIVE && !s_wanted) PostMessageW(h, WM_CLOSE, 0, 0);
        return 0;
    case WM_CLOSE:
        if (h == s_wnd) AppDialogClose();
        return 0;
    case WM_KEYDOWN:
        if (h == s_wnd) Key(wParam);
        return 0;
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
        if (s_hover) { s_hover = kNone; InvalidateRect(h, nullptr, FALSE); }
        return 0;
    case WM_LBUTTONDOWN:
        s_down = HitAt(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        return 0;
    case WM_LBUTTONUP: {
        const int hit = HitAt(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)), down = s_down;
        s_down = kNone;
        if (hit && hit == down) Act(hit);
        return 0;
    }
    case WM_DESTROY:
        s_tracking = false;
        s_hover = s_down = kNone;
        return 0;
    }
    return DefWindowProcW(h, msg, wParam, lParam);
}

void SetName(const std::wstring& name) {
    if (name.empty() || (s_edit && Typed() != s_name)) return;       // (the user has typed another one)
    s_name = name;
    if (!s_edit) return;
    SetWindowTextW(s_edit, s_name.c_str());
    if (GetFocus() == s_edit) SendMessageW(s_edit, EM_SETSEL, 0, -1);
}

}  // namespace

void AppDialogClose() {
    if (!s_wnd || s_closing) return;
    s_closing = true;
    ++s_round;
    HWND h = s_wnd;
    s_wnd = s_edit = nullptr;
    PopupFadeOut(h);
    PopupRevealStop(h);
    DestroyWindow(h);
    s_source.reset();
    s_picture.reset();
    s_asking = s_wanted = false;
    s_closing = false;
}

void AppDialogShow(unsigned long long tabId) {
    TabHere t = FindTab(tabId);
    if (!t || !t->page || !g_hWnd || t->privateTab || !WebAppPossible(t->url)) { MessageBeep(MB_ICONWARNING); return; }
    if (const WebApp* have = WebAppForUrl(t->url)) {
        MiniWindowOpenApp(have->id);
        return;
    }
    AppDialogClose();
    static bool registered = false;
    HINSTANCE hi = GetModuleHandleW(nullptr);
    if (!registered) {
        WNDCLASSEXW wc = { sizeof(wc) };
        wc.style = CS_DROPSHADOW;
        wc.lpfnWndProc = InWindow<Proc>;
        wc.hInstance = hi;
        wc.lpszClassName = L"LyraAppDialog";
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        if (!RegisterClassExW(&wc)) return;
        registered = true;
    }
    MakeFonts();
    s_url = t->url;
    s_name = t->title.size() > 60 ? t->title.substr(0, 60) : t->title;
    s_start = true;
    s_desktop = false;
    s_focus = kName;
    if (Bitmap* icon = FaviconFor(s_url)) s_source = std::shared_ptr<Bitmap>(icon->Clone(0, 0, (INT)icon->GetWidth(), (INT)icon->GetHeight(), PixelFormat32bppPARGB));
    MakePicture();

    RECT cr;
    GetClientRect(g_hWnd, &cr);
    const int w = (int)S(kW), hgt = (int)S(kH);
    POINT tl = { (cr.right - w) / 2, (LONG)std::max(S(8), std::min(g_L.pageT + S(28), (float)cr.bottom - hgt - S(8))) };
    ClientToScreen(g_hWnd, &tl);
    s_wnd = CreateWindowExW(WS_EX_TOOLWINDOW, L"LyraAppDialog", L"", WS_POPUP | WS_CLIPCHILDREN, tl.x, tl.y, w, hgt, g_hWnd, nullptr, hi, nullptr);
    if (!s_wnd) return;
    const DWORD round = 2;                               // DWMWCP_ROUND (Windows 11)
    DwmSetWindowAttribute(s_wnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &round, sizeof(round));
    const BOOL dark = g_dark;
    DwmSetWindowAttribute(s_wnd, kDwmDarkMode, &dark, sizeof(dark));

    const RectF nr = RectOf(kName);
    TEXTMETRICW tm = {};
    if (HDC dc = GetDC(s_wnd)) {
        HGDIOBJ prev = SelectObject(dc, s_editFont);
        GetTextMetricsW(dc, &tm);
        SelectObject(dc, prev);
        ReleaseDC(s_wnd, dc);
    }
    const int eh = tm.tmHeight ? tm.tmHeight : (int)S(18), pad = (int)S(9);
    s_edit = CreateWindowExW(0, L"EDIT", s_name.c_str(), WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | ES_LEFT, (int)nr.X + pad, (int)(nr.Y + (nr.Height - eh) / 2),
                             (int)nr.Width - pad * 2, eh, s_wnd, nullptr, hi, nullptr);
    if (s_edit) {
        SetWindowTheme(s_edit, L"", L"");
        SendMessageW(s_edit, WM_SETFONT, (WPARAM)s_editFont, FALSE);
        SendMessageW(s_edit, EM_SETLIMITTEXT, 60, 0);
        s_oldEdit = (WNDPROC)SetWindowLongPtrW(s_edit, GWLP_WNDPROC, (LONG_PTR)InWindow<EditProc>);
    }
    PopupShow(s_wnd, true);
    SetForegroundWindow(s_wnd);
    if (s_edit) {
        SetFocus(s_edit);
        SendMessageW(s_edit, EM_SETSEL, 0, -1);
    }

    s_asking = true;
    WebAppAsk(t->page, s_url, [round = ++s_round](const WebAppInfo& info) {
        if (round != s_round || !s_wnd) return;
        s_asking = false;
        if (info.icon) s_source = info.icon;
        if (!info.url.empty()) s_url = info.url;
        SetName(info.name);
        MakePicture();
        InvalidateRect(s_wnd, nullptr, FALSE);
        if (s_wanted) Create();
    });
}

void AppDialogShowActive() { if (const Tab* t = ActiveTab()) AppDialogShow(t->id); }

void WebAppAskRemove(HWND owner, const std::wstring& appId) {
    const WebApp* a = WebAppFind(appId);
    if (!a) return;
    std::wstring msg = std::wstring(Tr(L"Remove the app “", L"Удалить приложение «")) + a->name +
        Tr(L"”?\n\nIts window and shortcuts go. The site’s sign-in and data stay in Lyra.", L"»?\n\nЕго окно и ярлыки исчезнут. Вход на сайт и его данные останутся в Lyra.");
    int r;
    { ModalScope modal; r = MessageBoxW(owner, msg.c_str(), kAppName, MB_YESNO | MB_ICONQUESTION); }
    if (r == IDYES) WebAppRemove(appId);
}

// The state of one window (ui/Windows.h).
LYRA_WINDOW_STATE(s_wnd, s_edit, s_oldEdit, s_url, s_name, s_source, s_picture, s_start, s_desktop, s_asking,
                  s_wanted, s_round, s_hover, s_down, s_focus, s_tracking, s_closing, s_editFont, s_fieldBrush,
                  s_fTitle, s_fText, s_fBold, s_fSmall, s_fGlyph);
