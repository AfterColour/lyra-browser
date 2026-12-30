// Lyra — сообщения и вопросы в стиле Lyra (вместо системных окон), ввод текста для prompt().
#include "ui/Dialogs.h"
#include "ui/Windows.h"
#include "core/Constants.h"
#include "core/Localization.h"
#include "ui/Animation.h"
#include "ui/Draw.h"
#include "ui/Theme.h"

namespace {

struct Button { int id; const wchar_t* label; RectF r; };

struct Dialog {
    HWND h = nullptr, edit = nullptr;
    std::wstring title, text;
    std::vector<Button> buttons;             // as they stand: the one that agrees is the last
    int accept = IDOK, cancel = IDOK;        // Enter in the field; Escape
    const wchar_t* glyph = nullptr;
    Color glyphColor;
    bool field = false;
    int hover = -1, down = -1, focus = 0;    // buttons; focus -1: the field
    bool keys = false, tracking = false, done = false;
    int result = 0;
    float w = 0, height = 0, textH = 0, scroll = 0;
    RectF box, fieldBox;                     // the text (a long one scrolls in it); the field
    bool dragging = false;                   // the scroll bar
    float dragFrom = 0, dragScroll = 0;
    std::unique_ptr<Font> fTitle, fText, fBold, fGlyph;
    HFONT editFont = nullptr;
    HBRUSH fieldBrush = nullptr;
    WNDPROC oldEdit = nullptr;
};

Color Bg() { return g_dark ? Color(37, 39, 44) : Color(255, 255, 255); }
Color FieldBg() { return g_dark ? Color(46, 48, 54) : Color(255, 255, 255); }

std::unique_ptr<Font> MakeOne(float px, int style) {
    auto f = std::make_unique<Font>(L"Segoe UI Variable Text", px, style, UnitPixel);
    if (!f->IsAvailable()) f = std::make_unique<Font>(L"Segoe UI", px, style, UnitPixel);
    return f;
}

float MaxScroll(const Dialog& d) { return std::max(0.f, d.textH - d.box.Height); }

RectF ScrollBarOf(const Dialog& d) {
    const float most = MaxScroll(d);
    if (most <= 0) return RectF();
    const float h = std::max(S(28), d.box.Height * d.box.Height / d.textH);
    return RectF(d.box.GetRight() + S(6), d.box.Y + (d.box.Height - h) * d.scroll / most, S(5), h);
}

void ScrollTo(Dialog& d, float y) {
    y = std::max(0.f, std::min(MaxScroll(d), y));
    if (y == d.scroll) return;
    d.scroll = y;
    InvalidateRect(d.h, nullptr, FALSE);
}

void Arrange(Dialog& d, float maxHeight) {
    HDC dc = GetDC(nullptr);
    {
        UiGraphics g(dc);
        g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
        StringFormat sf(StringFormat::GenericTypographic());
        const float pad = S(22), icon = d.glyph ? S(38) : 0;
        auto measure = [&](float width) {
            RectF m;
            if (!d.text.empty()) g.MeasureString(d.text.c_str(), (INT)d.text.size(), d.fText.get(), RectF(0, 0, width, 1000000), &sf, &m);
            return std::ceil(m.Height);
        };
        float x = pad + icon, buttonsW = 0;
        for (Button& b : d.buttons) {
            RectF m;
            g.MeasureString(b.label, -1, d.fBold.get(), PointF(), &sf, &m);
            b.r = RectF(0, 0, std::max(S(96), std::ceil(m.Width) + S(32)), S(32));
            buttonsW += b.r.Width + S(8);
        }
        d.w = std::max(S(400), buttonsW - S(8) + pad * 2);
        d.textH = measure(d.w - x - pad);
        if (d.textH > S(220)) { d.w = std::max(d.w, S(540)); d.textH = measure(d.w - x - pad); }
        float y = S(18) + S(24) + S(8);
        const float below = (d.field ? S(44) : 0) + S(20) + S(32) + S(20);
        const float textH = std::min(d.textH, std::max(S(60), maxHeight - y - below));
        d.box = RectF(x, y, d.w - x - pad, textH);
        y += textH;
        if (d.field) {
            d.fieldBox = RectF(x, y + S(12), d.w - x - pad, S(32));
            y += S(44);
        }
        y += S(20);
        float right = d.w - pad;
        for (size_t i = d.buttons.size(); i-- > 0;) {
            RectF& r = d.buttons[i].r;
            r.X = right - r.Width;
            r.Y = y;
            right = r.X - S(8);
        }
        d.height = y + S(32) + S(20);
    }
    ReleaseDC(nullptr, dc);
}

void Paint(Dialog& d, HDC hdc) {
    RECT rc;
    GetClientRect(d.h, &rc);
    PaintBuffered(hdc, rc, true, [&](UiGraphics& g) {
        const Theme& T = g_th;
        g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
        SolidBrush bg(Bg()), text(T.text), white(Color(255, 255, 255));
        g.FillRectangle(&bg, 0, 0, rc.right, rc.bottom);
        auto frame = [&](const RectF& r, const Color& c, float w) {
            GraphicsPath p;
            AddRound(p, r, S(7));
            Pen pen(c, w);
            g.DrawPath(&pen, &p);
        };
        StringFormat line(StringFormat::GenericTypographic());
        line.SetFormatFlags(line.GetFormatFlags() | StringFormatFlagsNoWrap);
        line.SetTrimming(StringTrimmingEllipsisCharacter);
        line.SetLineAlignment(StringAlignmentCenter);
        StringFormat center(StringFormat::GenericTypographic());
        center.SetFormatFlags(center.GetFormatFlags() | StringFormatFlagsNoWrap);
        center.SetAlignment(StringAlignmentCenter);
        center.SetLineAlignment(StringAlignmentCenter);

        if (d.glyph) DrawGlyph(g, d.glyph, RectF(S(20), S(18), S(28), S(24)), d.glyphColor, d.fGlyph.get());
        g.DrawString(d.title.c_str(), -1, d.fTitle.get(), RectF(d.box.X, S(18), d.box.Width, S(24)), &line, &text);

        StringFormat wrap(StringFormat::GenericTypographic());
        const GraphicsState was = g.Save();
        g.SetClip(RectF(d.box.X - S(2), d.box.Y, d.box.Width + S(4), d.box.Height), CombineModeIntersect);
        g.DrawString(d.text.c_str(), (INT)d.text.size(), d.fText.get(), RectF(d.box.X, d.box.Y - std::round(d.scroll), d.box.Width, d.textH + S(4)), &wrap, &text);
        g.Restore(was);
        if (const RectF bar = ScrollBarOf(d); bar.Height > 0) FillRound(g, Color(d.dragging ? 170 : 110, T.text2.GetR(), T.text2.GetG(), T.text2.GetB()), bar, S(2.5f));

        if (d.field) {
            const bool typing = GetFocus() == d.edit;
            FillRound(g, FieldBg(), d.fieldBox, S(7));
            frame(d.fieldBox, typing ? T.accent : T.fieldBorder, typing ? S(2) : 1.f);
        }
        for (size_t i = 0; i < d.buttons.size(); ++i) {
            const Button& b = d.buttons[i];
            const bool main = i + 1 == d.buttons.size(), over = (int)i == d.hover;
            if (main) {
                Color c = T.accent;
                if (over) c = Color(255, (BYTE)std::min(255, c.GetR() + 18), (BYTE)std::min(255, c.GetG() + 18), (BYTE)std::min(255, c.GetB() + 18));
                FillRound(g, c, b.r, S(7));
            } else {
                if (over) FillRound(g, T.hover, b.r, S(7));
                frame(b.r, T.fieldBorder, 1.f);
            }
            g.DrawString(b.label, -1, main ? d.fBold.get() : d.fText.get(), b.r, &center, main ? &white : &text);
            if ((int)i == d.focus && (d.keys || !main)) {
                RectF r = b.r;
                r.Inflate(S(2.5f), S(2.5f));
                frame(r, T.accent, S(1.5f));
            }
        }
    });
}

void Finish(Dialog& d, int id) {
    d.result = id;
    d.done = true;
    PostMessageW(d.h, WM_NULL, 0, 0);        // (the loop looks again)
}

void FocusOn(Dialog& d, int i) {
    d.focus = i;
    d.keys = true;
    SetFocus(i < 0 ? d.edit : d.h);
    InvalidateRect(d.h, nullptr, FALSE);
}

bool Key(Dialog& d, WPARAM k) {
    const bool typing = d.edit && GetFocus() == d.edit, ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    const int n = (int)d.buttons.size(), first = d.edit ? -1 : 0;
    switch (k) {
    case VK_ESCAPE: Finish(d, d.cancel); return true;
    case VK_RETURN: Finish(d, typing ? d.accept : d.buttons[std::max(0, d.focus)].id); return true;
    case VK_TAB: {
        int i = d.focus + (GetKeyState(VK_SHIFT) & 0x8000 ? -1 : 1);
        FocusOn(d, i < first ? n - 1 : i >= n ? first : i);
        return true;
    }
    }
    if (typing) return false;
    switch (k) {
    case VK_SPACE: if (d.focus >= 0) Finish(d, d.buttons[d.focus].id); return true;
    case VK_LEFT: if (d.focus > 0) FocusOn(d, d.focus - 1); return true;
    case VK_RIGHT: if (d.focus < n - 1) FocusOn(d, d.focus + 1); return true;
    case VK_UP: ScrollTo(d, d.scroll - S(40)); return true;
    case VK_DOWN: ScrollTo(d, d.scroll + S(40)); return true;
    case VK_PRIOR: ScrollTo(d, d.scroll - d.box.Height * .9f); return true;
    case VK_NEXT: ScrollTo(d, d.scroll + d.box.Height * .9f); return true;
    case VK_HOME: ScrollTo(d, 0); return true;
    case VK_END: ScrollTo(d, d.textH); return true;
    case 'C':                                // the text of the message, as in the windows of Windows
        if (ctrl && OpenClipboard(d.h)) {
            EmptyClipboard();
            if (HGLOBAL m = GlobalAlloc(GMEM_MOVEABLE, (d.text.size() + 1) * sizeof(wchar_t))) {
                memcpy(GlobalLock(m), d.text.c_str(), (d.text.size() + 1) * sizeof(wchar_t));
                GlobalUnlock(m);
                if (!SetClipboardData(CF_UNICODETEXT, m)) GlobalFree(m);
            }
            CloseClipboard();
        }
        return true;
    }
    return false;
}

Dialog* Of(HWND h) { return (Dialog*)GetWindowLongPtrW(h, GWLP_USERDATA); }

LRESULT CALLBACK EditProc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    Dialog* d = Of(GetParent(h));
    if (!d) return DefWindowProcW(h, msg, w, l);
    if (msg == WM_KEYDOWN && Key(*d, w)) return 0;
    if (msg == WM_CHAR && (w == VK_RETURN || w == VK_ESCAPE || w == VK_TAB)) return 0;      // no beep
    if (msg == WM_KEYDOWN && w == 'A' && (GetKeyState(VK_CONTROL) & 0x8000)) { SendMessageW(h, EM_SETSEL, 0, -1); return 0; }
    if (msg == WM_SETFOCUS) d->focus = -1;
    if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS) InvalidateRect(d->h, nullptr, FALSE);
    return CallWindowProcW(d->oldEdit, h, msg, w, l);
}

LRESULT CALLBACK Proc(HWND h, UINT msg, WPARAM wParam, LPARAM lParam) {
    Dialog* d = Of(h);
    if (!d) return DefWindowProcW(h, msg, wParam, lParam);
    const float x = (float)GET_X_LPARAM(lParam), y = (float)GET_Y_LPARAM(lParam);
    auto buttonAt = [&] {
        for (size_t i = 0; i < d->buttons.size(); ++i) if (d->buttons[i].r.Contains(x, y)) return (int)i;
        return -1;
    };
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(h, &ps);
        Paint(*d, hdc);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_CTLCOLOREDIT:
        SetTextColor((HDC)wParam, ToColorRef(g_th.text));
        SetBkColor((HDC)wParam, ToColorRef(FieldBg()));
        return (LRESULT)d->fieldBrush;
    case WM_NCHITTEST: {                     // moved by its top
        POINT p = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        ScreenToClient(h, &p);
        return p.y >= 0 && p.y < (LONG)d->box.Y ? HTCAPTION : HTCLIENT;
    }
    case WM_CLOSE:
        Finish(*d, d->cancel);
        return 0;
    case WM_KEYDOWN:
        Key(*d, wParam);
        return 0;
    case WM_SETFOCUS:
        if (d->edit && d->focus < 0) SetFocus(d->edit);      // (back from another program)
        return 0;
    case WM_MOUSEWHEEL:
        ScrollTo(*d, d->scroll - GET_WHEEL_DELTA_WPARAM(wParam) / (float)WHEEL_DELTA * S(60));
        return 0;
    case WM_MOUSEMOVE: {
        if (d->dragging) {
            const float room = d->box.Height - ScrollBarOf(*d).Height;
            if (room > 0) ScrollTo(*d, d->dragScroll + (y - d->dragFrom) * MaxScroll(*d) / room);
            return 0;
        }
        const int hit = buttonAt();
        if (hit != d->hover) { d->hover = hit; InvalidateRect(h, nullptr, FALSE); }
        if (!d->tracking) {
            TRACKMOUSEEVENT t = { sizeof(t), TME_LEAVE, h, 0 };
            TrackMouseEvent(&t);
            d->tracking = true;
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        d->tracking = false;
        if (d->hover >= 0) { d->hover = -1; InvalidateRect(h, nullptr, FALSE); }
        return 0;
    case WM_LBUTTONDOWN: {
        d->down = buttonAt();
        RectF bar = ScrollBarOf(*d);
        if (bar.Height > 0) {
            bar.Inflate(S(6), S(2));
            if (bar.Contains(x, y)) {
                d->dragging = true;
                d->dragFrom = y;
                d->dragScroll = d->scroll;
                SetCapture(h);
                InvalidateRect(h, nullptr, FALSE);
            }
        }
        return 0;
    }
    case WM_LBUTTONUP: {
        if (d->dragging) { ReleaseCapture(); return 0; }
        const int hit = buttonAt(), down = d->down;
        d->down = -1;
        if (hit >= 0 && hit == down) Finish(*d, d->buttons[hit].id);
        return 0;
    }
    case WM_CAPTURECHANGED:
        if (d->dragging) { d->dragging = false; InvalidateRect(h, nullptr, FALSE); }
        return 0;
    }
    return DefWindowProcW(h, msg, wParam, lParam);
}

int Run(Dialog& d, HWND owner, std::wstring* value) {
    HINSTANCE hi = GetModuleHandleW(nullptr);
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc = { sizeof(wc) };
        wc.style = CS_DROPSHADOW;
        wc.lpfnWndProc = InWindow<Proc>;
        wc.hInstance = hi;
        wc.lpszClassName = L"LyraMessage";
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        if (!RegisterClassExW(&wc)) return d.cancel;
        registered = true;
    }
    HWND root = owner ? GetAncestor(owner, GA_ROOT) : nullptr;
    const bool shown = root && IsWindowVisible(root) && !IsIconic(root);
    if (d.text.size() > 20000) d.text = d.text.substr(0, 20000) + L"\x2026";
    d.fTitle = MakeOne(S(15), FontStyleBold);
    d.fText = MakeOne(S(13), FontStyleRegular);
    d.fBold = MakeOne(S(13), FontStyleBold);
    d.fGlyph = MakeIconFont(S(20));

    MONITORINFO mi = { sizeof(mi) };
    GetMonitorInfoW(MonitorFromWindow(root, root ? MONITOR_DEFAULTTONEAREST : MONITOR_DEFAULTTOPRIMARY), &mi);
    const RECT work = mi.rcWork;
    Arrange(d, (work.bottom - work.top) * .8f);
    const int w = (int)d.w, hgt = (int)d.height;
    RECT over = work;
    if (shown) GetWindowRect(root, &over);
    int x = (over.left + over.right - w) / 2, y = over.top + (over.bottom - over.top - hgt) * 2 / 5;
    x = std::max((int)work.left, std::min((int)work.right - w, x));
    y = std::max((int)work.top, std::min((int)work.bottom - hgt, y));

    // Screen readers read the window's name.
    HWND h = d.h = CreateWindowExW(root ? 0 : WS_EX_APPWINDOW, L"LyraMessage", (d.title + L"\n" + d.text.substr(0, 1000)).c_str(), WS_POPUP | WS_CLIPCHILDREN,
                                   x, y, w, hgt, root, nullptr, hi, nullptr);
    if (!h) return d.cancel;
    SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)&d);
    const DWORD round = 2;                                   // DWMWCP_ROUND (Windows 11)
    DwmSetWindowAttribute(h, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &round, sizeof(round));
    const BOOL dark = g_dark;
    DwmSetWindowAttribute(h, kDwmDarkMode, &dark, sizeof(dark));

    if (value) {
        d.editFont = MakeEditFont(S(13), L"Segoe UI", *value);
        d.fieldBrush = CreateSolidBrush(ToColorRef(FieldBg()));
        TEXTMETRICW tm = {};
        if (HDC dc = GetDC(h)) {
            HGDIOBJ prev = SelectObject(dc, d.editFont);
            GetTextMetricsW(dc, &tm);
            SelectObject(dc, prev);
            ReleaseDC(h, dc);
        }
        const int eh = tm.tmHeight ? tm.tmHeight : (int)S(18), pad = (int)S(9);
        d.edit = CreateWindowExW(0, L"EDIT", value->c_str(), WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | ES_LEFT, (int)d.fieldBox.X + pad,
                                 (int)(d.fieldBox.Y + (d.fieldBox.Height - eh) / 2), (int)d.fieldBox.Width - pad * 2, eh, h, nullptr, hi, nullptr);
        if (d.edit) {
            SetWindowTheme(d.edit, L"", L"");
            SendMessageW(d.edit, WM_SETFONT, (WPARAM)d.editFont, FALSE);
            SendMessageW(d.edit, EM_SETLIMITTEXT, 0, 0);
            d.oldEdit = (WNDPROC)SetWindowLongPtrW(d.edit, GWLP_WNDPROC, (LONG_PTR)InWindow<EditProc>);
            d.focus = -1;
        }
    }

    ModalScope modal;
    HWND before = GetFocus();
    if (GetCapture()) ReleaseCapture();
    const bool enabled = root && IsWindowEnabled(root);
    if (enabled) EnableWindow(root, FALSE);
    PopupShow(h, true);
    SetFocus(d.edit ? d.edit : h);
    if (d.edit) SendMessageW(d.edit, EM_SETSEL, 0, -1);
    MSG m;
    while (!d.done && IsWindow(h)) {
        const BOOL got = GetMessageW(&m, nullptr, 0, 0);
        if (got == 0) PostQuitMessage((int)m.wParam);
        if (got <= 0) break;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    const int result = d.done ? d.result : d.cancel;
    if (enabled && IsWindow(root)) EnableWindow(root, TRUE);      // (first: Windows makes the owner active again)
    if (IsWindow(h)) {
        if (value && d.edit) {
            std::wstring v(GetWindowTextLengthW(d.edit) + 1, L'\0');
            v.resize(GetWindowTextW(d.edit, v.data(), (int)v.size()));
            if (result == d.accept) *value = v;
        }
        const bool active = GetActiveWindow() == h;
        PopupFadeOut(h);
        PopupRevealStop(h);
        SetWindowLongPtrW(h, GWLP_USERDATA, 0);
        if (d.edit) SetWindowLongPtrW(d.edit, GWLP_WNDPROC, (LONG_PTR)d.oldEdit);
        DestroyWindow(h);
        if (active && before && IsWindow(before)) SetFocus(before);
    }
    if (d.editFont) DeleteObject(d.editFont);
    if (d.fieldBrush) DeleteObject(d.fieldBrush);
    return result;
}

}  // namespace

int MessageDialog(HWND owner, const wchar_t* text, const wchar_t* title, UINT flags) {
    Dialog d;
    d.title = title ? title : kAppName;
    d.text = text ? text : L"";
    const wchar_t *ok = Tr(L"OK", L"ОК"), *cancel = Tr(L"Cancel", L"Отмена"), *yes = Tr(L"Yes", L"Да"), *no = Tr(L"No", L"Нет");
    int second = -1;                         // the place of what MB_DEFBUTTON2 means
    switch (flags & MB_TYPEMASK) {
    case MB_OKCANCEL: d.buttons = { { IDCANCEL, cancel }, { IDOK, ok } }; d.cancel = IDCANCEL; second = 0; break;
    case MB_YESNO: d.buttons = { { IDNO, no }, { IDYES, yes } }; d.cancel = IDNO; second = 0; break;
    case MB_YESNOCANCEL: d.buttons = { { IDCANCEL, cancel }, { IDNO, no }, { IDYES, yes } }; d.cancel = IDCANCEL; second = 1; break;
    default: d.buttons = { { IDOK, ok } }; break;
    }
    d.accept = d.buttons.back().id;
    d.focus = (flags & MB_DEFMASK) == MB_DEFBUTTON2 && second >= 0 ? second : (int)d.buttons.size() - 1;
    switch (flags & MB_ICONMASK) {
    case MB_ICONERROR: d.glyph = L"\uEA39"; d.glyphColor = Color(224, 74, 74); break;
    case MB_ICONWARNING: d.glyph = L"\uE7BA"; d.glyphColor = g_dark ? Color(240, 180, 70) : Color(200, 125, 0); break;
    case MB_ICONQUESTION: d.glyph = L"\uE9CE"; d.glyphColor = g_th.accent; break;
    case MB_ICONINFORMATION: d.glyph = L"\uE946"; d.glyphColor = g_th.accent; break;
    }
    if (const UINT icon = flags & MB_ICONMASK; icon == MB_ICONWARNING || icon == MB_ICONERROR) MessageBeep(icon);
    return Run(d, owner, nullptr);
}

bool PromptDialog(HWND owner, const std::wstring& title, PromptState& st) {
    Dialog d;
    d.title = title;
    d.text = st.message;
    d.field = true;
    d.buttons = { { IDCANCEL, Tr(L"Cancel", L"Отмена") }, { IDOK, Tr(L"OK", L"ОК") } };
    d.cancel = IDCANCEL;
    st.ok = Run(d, owner, &st.value) == IDOK;
    return st.ok;
}
