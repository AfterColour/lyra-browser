// Lyra — подсказки под адресной строкой: поиск и совпадения из истории.
//
// A popup below the address field (owned by the main window, never activated, so the field
// keeps the keyboard focus). Rows: "search for" / "go to" what was typed, then bookmarks and
// history matches. A keyword ("yt cats") turns the first row into a search on that site, and
// arithmetic ("15*1.2+7") gets a row with its result (choosing it puts the result in the field).
#include "ui/Suggestions.h"
#include "ui/Windows.h"
#include "browser/Bookmarks.h"
#include "browser/Favicons.h"
#include "browser/History.h"
#include "browser/TabManager.h"
#include "app/Log.h"
#include "core/Calc.h"
#include "core/CleanUrl.h"
#include "core/Localization.h"
#include "core/SearchKeywords.h"
#include "core/Settings.h"
#include "core/StringUtils.h"
#include "core/Url.h"
#include "ui/AddressBar.h"
#include "ui/Animation.h"
#include "ui/Chrome.h"
#include "ui/Draw.h"
#include "ui/MainWindow.h"
#include "ui/Theme.h"

struct SuggestRow {
    enum Kind { Search, Go, History, Bookmark, Keyword, Calc } kind = Search;
    bool IsPage() const { return kind == History || kind == Bookmark; }
    std::wstring title, url;
    std::wstring site;                           // Keyword: the site's name
};

static HWND s_popup = nullptr;
static std::vector<SuggestRow> s_rows;
static int s_sel = -1, s_hover = -1;
static std::wstring s_typed;
static bool s_completed = false;           // the field holds more than was typed (a known address, its end selected)
static bool s_settingText = false;          // our own SetWindowText: not typing
static bool s_tracking = false;

static float RowH() { return std::floor(S(34)); }
static float Pad() { return std::floor(S(6)); }

static Color PopupBg() { return g_dark ? Color(37, 39, 44) : Color(255, 255, 255); }

// Text that ResolveInput turns into an address rather than a search.
static bool LooksLikeAddress(const std::wstring& s) {
    if (s.find(L' ') != std::wstring::npos) return false;
    return s.find(L"://") != std::wstring::npos || s.compare(0, 9, L"localhost") == 0 ||
           (s.find(L'.') != std::wstring::npos && s.front() != L'.' && s.back() != L'.');
}

static void SetEditText(const std::wstring& text) {
    s_settingText = true;
    SetWindowTextW(g_urlEdit, text.c_str());
    SendMessageW(g_urlEdit, EM_SETSEL, (WPARAM)text.size(), (LPARAM)text.size());
    s_settingText = false;
}

static void Navigate(const SuggestRow& r) {
    if (r.kind == SuggestRow::Calc) {            // the result goes into the field, nothing opens
        s_typed = r.url;
        SuggestHide();
        SetEditText(r.url);
        return;
    }
    SuggestHide();
    NavigateActive(r.IsPage() ? r.url : s_typed);
    FocusWebView();
}

static void Layout(RECT* out) {
    // Under the address field, at least 460 px wide, inside the window.
    RECT cr;
    GetClientRect(g_hWnd, &cr);
    const float w = std::min(std::max(g_L.pill.Width, S(460)), (float)cr.right - S(16));
    float x = std::min(g_L.pill.X, (float)cr.right - S(8) - w);
    x = std::max(S(8), x);
    const int h = (int)(RowH() * (float)s_rows.size() + Pad() * 2);
    POINT tl = { (LONG)x, (LONG)ChromePopupY(g_L.pill, (float)h, S(4)) };
    ClientToScreen(g_hWnd, &tl);
    *out = { tl.x, tl.y, tl.x + (LONG)w, tl.y + h };
}

static int RowAt(int y) {
    const int i = (int)std::floor(((float)y - Pad()) / RowH());
    return (i >= 0 && i < (int)s_rows.size()) ? i : -1;
}

static void Paint(HDC hdc) {
    RECT rc;
    GetClientRect(s_popup, &rc);
    const int w = rc.right, h = rc.bottom;
    if (w <= 0 || h <= 0) return;
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(hdc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bmp || !bits) { if (bmp) DeleteObject(bmp); return; }
    HDC mem = CreateCompatibleDC(hdc);
    HGDIOBJ old = SelectObject(mem, bmp);
    {
        const Theme& T = g_th;
        UiGraphics g(mem);
        g.SetSmoothingMode(SmoothingModeHighQuality);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
        SolidBrush bg(PopupBg());
        g.FillRectangle(&bg, 0, 0, w, h);

        StringFormat sf(StringFormat::GenericTypographic());
        sf.SetFormatFlags(sf.GetFormatFlags() | StringFormatFlagsNoWrap);
        sf.SetTrimming(StringTrimmingEllipsisCharacter);
        sf.SetLineAlignment(StringAlignmentCenter);

        for (int i = 0; i < (int)s_rows.size(); ++i) {
            const SuggestRow& r = s_rows[i];
            RectF row(Pad(), Pad() + RowH() * (float)i, (float)w - Pad() * 2, RowH());
            if (i == s_sel) FillRound(g, Color(g_dark ? 70 : 40, T.accent.GetR(), T.accent.GetG(), T.accent.GetB()), row, S(6));
            else if (i == s_hover) FillRound(g, T.hover, row, S(6));

            const float iconS = S(16);
            RectF icon(row.X + S(10), row.Y + (row.Height - iconS) / 2, iconS, iconS);
            Bitmap* fav = r.IsPage() ? FaviconFor(r.url) : nullptr;
            if (fav) {
                g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
                g.DrawImage(fav, icon);
            } else {
                const wchar_t* glyph = r.kind == SuggestRow::Search || r.kind == SuggestRow::Keyword ? L"\uE721"
                                     : r.kind == SuggestRow::Go ? L"\uE774" : r.kind == SuggestRow::Calc ? L"\uE8EF"
                                     : r.kind == SuggestRow::Bookmark ? L"\uE734" : L"\uE81C";
                DrawGlyph(g, glyph, icon, T.text2, g_fIconSm.get());
            }

            const float tx = icon.GetRight() + S(10);
            const float right = row.GetRight() - S(10);
            std::wstring main = r.title, extra;
            if (r.kind == SuggestRow::Search) extra = std::wstring(L"  \x2014  ") + Tr(L"Search", L"Поиск");
            else if (r.kind == SuggestRow::Keyword) extra = std::wstring(L"  \x2014  ") + Tr(L"Search ", L"Поиск: ") + r.site;
            else if (r.kind == SuggestRow::Calc) extra = std::wstring(L"  \x2014  ") + Tr(L"Calculator", L"Калькулятор");
            else if (r.IsPage()) extra = L"  \x2014  " + DisplayUrl(r.url);
            RectF m;
            g.MeasureString(main.c_str(), -1, g_fText.get(), RectF(0, 0, 10000, 1000), &sf, &m);
            const float mainW = std::min(m.Width + S(1), (right - tx) * (extra.empty() ? 1.f : 0.6f));
            SolidBrush tb(T.text), t2(T.text2);
            g.DrawString(main.c_str(), -1, g_fText.get(), RectF(tx, row.Y, mainW, row.Height), &sf, &tb);
            if (!extra.empty() && right - (tx + mainW) > S(20))
                g.DrawString(extra.c_str(), -1, g_fText.get(), RectF(tx + mainW, row.Y, right - tx - mainW, row.Height), &sf, &t2);
        }
    }
    GdiFlush();
    DWORD* px = (DWORD*)bits;
    for (size_t i = 0, n = (size_t)w * (size_t)h; i < n; ++i) px[i] |= 0xFF000000u;
    BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
}

static LRESULT CALLBACK PopupProc(HWND h, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;                        // the address field keeps the focus
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(h, &ps);
        Paint(hdc);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_MOUSEMOVE: {
        const int i = RowAt(GET_Y_LPARAM(lParam));
        if (i != s_hover) { s_hover = i; InvalidateRect(h, nullptr, FALSE); }
        if (!s_tracking) {
            TRACKMOUSEEVENT t = { sizeof(t), TME_LEAVE, h, 0 };
            TrackMouseEvent(&t);
            s_tracking = true;
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        s_tracking = false;
        s_hover = -1;
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    case WM_LBUTTONUP: {
        const int i = RowAt(GET_Y_LPARAM(lParam));
        if (i >= 0) {
            const SuggestRow r = s_rows[i];
            Navigate(r);
        }
        return 0;
    }
    case WM_SETCURSOR:
        SetCursor(LoadCursor(nullptr, IDC_HAND));
        return TRUE;
    }
    return DefWindowProcW(h, msg, wParam, lParam);
}

static void EnsurePopup() {
    if (s_popup) return;
    static bool registered = false;
    HINSTANCE hi = GetModuleHandleW(nullptr);
    if (!registered) {
        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(wc);
        wc.style = CS_DROPSHADOW;
        wc.lpfnWndProc = InWindow<PopupProc>;
        wc.hInstance = hi;
        wc.lpszClassName = L"LyraSuggestions";
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        if (!RegisterClassExW(&wc)) return;
        registered = true;
    }
    s_popup = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"LyraSuggestions", L"", WS_POPUP,
                              0, 0, 10, 10, g_hWnd, nullptr, hi, nullptr);
    if (s_popup) {
        const DWORD round = 2;                         // DWMWCP_ROUND (Windows 11)
        DwmSetWindowAttribute(s_popup, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &round, sizeof(round));
    }
}

void SuggestUpdate() {
    if (s_settingText || !g_urlEdit || !IsEditing()) return;
    wchar_t buf[2048] = {};
    GetWindowTextW(g_urlEdit, buf, ARRAYSIZE(buf));
    const bool grew = s_typed.size() < wcslen(buf) && wcsncmp(buf, s_typed.c_str(), s_typed.size()) == 0;   // not Backspace
    s_typed = buf;
    s_completed = false;
    const std::wstring text = TrimWs(s_typed);
    s_rows.clear();
    s_sel = -1;
    s_hover = -1;
    if (text.empty()) { SuggestHide(); return; }

    // Bookmarks first (up to three), then visited pages, or the other way round; one row per address.
    const size_t most = (size_t)std::max(2, g_prefs.suggestMax) - 1;
    std::vector<SuggestRow> pages;
    auto seen = [&](const std::wstring& url) {
        for (auto& r : pages) if (r.url == url) return true;
        return false;
    };
    auto bookmarks = [&] {
    if (!g_prefs.suggestBookmarks) return;
    for (const ::Bookmark& b : BookmarksMatch(text, (int)std::max<size_t>(1, (most + 1) / 2))) {
        if (pages.size() >= most) break;
        if (seen(b.url)) continue;
        SuggestRow r;
        r.kind = SuggestRow::Bookmark;
        r.url = b.url;
        r.title = b.title.empty() ? HostOf(b.url) : b.title;
        pages.push_back(r);
    }
    };
    if (g_prefs.suggestBookmarksFirst) bookmarks();
    if (g_prefs.suggestHistory) for (const HistoryEntry& e : HistoryMatch(text, (int)most)) {
        if (pages.size() >= most) break;
        if (seen(e.url)) continue;
        SuggestRow r;
        r.kind = SuggestRow::History;
        r.url = e.url;
        r.title = e.title.empty() ? HostOf(e.url) : e.title;
        pages.push_back(r);
    }
    if (!g_prefs.suggestBookmarksFirst) bookmarks();
    SuggestRow first;
    first.kind = LooksLikeAddress(text) ? SuggestRow::Go : SuggestRow::Search;
    first.title = text;
    std::wstring keywordQuery;
    const SearchKeyword* k = SearchKeywordMatch(text, &keywordQuery);
    if (k && g_prefs.suggestKeywords) {
        first.kind = SuggestRow::Keyword;
        first.title = keywordQuery;
        first.site = k->name;
    }
    std::wstring calc;
    if (g_prefs.suggestCalc && CalcEvaluate(text, &calc)) {             // above everything; Enter still searches what was typed
        SuggestRow c;
        c.kind = SuggestRow::Calc;
        c.title = L"= " + calc;
        c.url = calc;                            // without the thin spaces between thousands
        c.url.erase(std::remove(c.url.begin(), c.url.end(), L'\x202F'), c.url.end());
        s_rows.push_back(c);
    }
    // An address typed exactly like the start of a known one goes first, as in other browsers.
    auto startsWithTyped = [&](const SuggestRow& r) {
        std::wstring bare = DisplayUrl(r.url);
        if (bare.compare(0, 4, L"www.") == 0) bare = bare.substr(4);
        return _wcsnicmp(bare.c_str(), text.c_str(), text.size()) == 0;
    };
    size_t lead = pages.size();
    for (size_t i = 0; i < pages.size(); ++i) if (startsWithTyped(pages[i])) { lead = i; break; }
    if (lead < pages.size()) s_rows.push_back(pages[lead]);
    s_rows.push_back(first);
    for (size_t i = 0; i < pages.size(); ++i) if (i != lead) s_rows.push_back(pages[i]);
    if (s_rows.size() > most + 1) s_rows.resize(most + 1);

    // The rest of the site's name after the caret, selected: Enter opens it, typing on replaces it.
    DWORD a = 0, b = 0;
    SendMessageW(g_urlEdit, EM_GETSEL, (WPARAM)&a, (LPARAM)&b);
    if (g_prefs.fieldComplete && grew && !k && lead < pages.size() && a == b && a == s_typed.size() && text == s_typed) {
        std::wstring bare = DisplayUrl(pages[lead].url);
        if (bare.compare(0, 4, L"www.") == 0 && _wcsnicmp(s_typed.c_str(), L"www.", 4) != 0) bare = bare.substr(4);
        const size_t host = std::min(bare.size(), bare.find(L'/'));
        const std::wstring whole = s_typed.size() <= host ? bare.substr(0, host) : bare;
        if (whole.size() > s_typed.size()) {
            const std::wstring shown = s_typed + whole.substr(s_typed.size());
            s_settingText = true;
            SetWindowTextW(g_urlEdit, shown.c_str());
            SendMessageW(g_urlEdit, EM_SETSEL, (WPARAM)shown.size(), (LPARAM)s_typed.size());
            s_settingText = false;
            s_completed = true;
        }
    }
    if (!g_prefs.suggest) { SuggestHide(); return; }

    EnsurePopup();
    if (!s_popup) return;
    RECT r;
    Layout(&r);
    const bool wasVisible = IsWindowVisible(s_popup) != FALSE;
    if (wasVisible) PopupRevealStop(s_popup);            // the size changes with the rows
    else PopupShowBegin(s_popup);                        // first appearance: painted before shown
    SetWindowPos(s_popup, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top,
                 SWP_NOACTIVATE | SWP_NOZORDER | SWP_SHOWWINDOW);
    InvalidateRect(s_popup, nullptr, FALSE);
    if (!wasVisible) PopupShowEnd(s_popup);              // ...and unfolds
}

void SuggestHide() {
    if (s_popup && IsWindowVisible(s_popup)) { PopupFadeOut(s_popup); PopupRevealStop(s_popup); ShowWindow(s_popup, SW_HIDE); }
    s_sel = s_hover = -1;
}

std::wstring SuggestTypedText() {
    if (s_completed) return s_typed;
    wchar_t buf[2048] = {};
    if (g_urlEdit) GetWindowTextW(g_urlEdit, buf, ARRAYSIZE(buf));
    return buf;
}

bool SuggestVisible() { return s_popup && IsWindowVisible(s_popup); }

bool SuggestMove(int delta) {
    if (!SuggestVisible() || s_rows.empty()) return false;
    s_completed = false;
    const int n = (int)s_rows.size();
    int next = s_sel + delta;
    if (next < -1) next = n - 1;
    if (next >= n) next = -1;
    s_sel = next;
    // The field shows the selected address; back at "nothing selected" it shows what was typed.
    if (s_sel >= 0 && s_rows[s_sel].IsPage()) SetEditText(s_rows[s_sel].url);
    else SetEditText(s_typed);
    InvalidateRect(s_popup, nullptr, FALSE);
    return true;
}

bool SuggestAccept() {
    if (!SuggestVisible() || s_sel < 0 || s_sel >= (int)s_rows.size()) { SuggestHide(); return false; }
    const SuggestRow r = s_rows[s_sel];
    Navigate(r);
    return true;
}

bool SuggestCancel() {
    if (!SuggestVisible()) return false;
    SuggestHide();
    SetEditText(s_typed);
    return true;
}

void SuggestSelfTest() {
    wchar_t v[4] = {};
    if (!GetEnvironmentVariableW(L"LYRA_TEST_ADDRESS", v, 4) || v[0] != L'1') return;
    for (const wchar_t* in : { L"yt cats", L"W Moscow", L"gh webkit gst", L"yt", L"i love you", L"example.com" })
        Log("address test: resolve [%s] -> %s", ToUtf8(in).c_str(), ResolveInput(in).c_str());
    for (const wchar_t* in : { L"15*1.2+7", L"2^10", L"200*15%", L"(1+2)*3", L"0.1+0.2", L"1 000 000/3", L"sqrt(16)+pi",
                               L"3,5*2", L"10/0", L"42", L"2024", L"hello", L"1+", L"2x3" }) {
        std::wstring r;
        const bool ok = CalcEvaluate(in, &r);
        Log("address test: calc [%s] -> %s", ToUtf8(in).c_str(), ok ? ToUtf8(r).c_str() : "(none)");
    }
    for (const wchar_t* in : { L"javascript:alert(1)", L"  JavaScript: javascript:alert(1)", L"learn javascript: a book", L"https://a.com/javascript:x" })
        Log("address test: paste [%s] -> [%s]", ToUtf8(in).c_str(), ToUtf8(WithoutScript(in)).c_str());
    const bool readable = std::exchange(g_prefs.fieldCopyReadable, true);
    for (const wchar_t* in : { L"https://ru.wikipedia.org/wiki/%D0%9C%D0%BE%D1%81%D0%BA%D0%B2%D0%B0", L"https://a.com/%20x%2F%E2%80%AEy%D0", L"https://a.com/%F0%9F%98%80%C3%A9" })
        Log("address test: copy [%s] -> %s", ToUtf8(in).c_str(), ToUtf8(CopiedUrl(in)).c_str());
    g_prefs.fieldCopyReadable = readable;
    for (const wchar_t* in : { L"https://site.com/page?id=5&utm_source=x&fbclid=y#top", L"https://site.com/?utm_medium=a",
                               L"https://youtu.be/abc?si=XYZ&t=10", L"https://example.com/?si=keep", L"https://a.com/x?q=1",
                               L"https://shop.com/p?gclid=1&UTM_Campaign=2&color=red" })
        Log("address test: clean [%s] -> %s", ToUtf8(in).c_str(), ToUtf8(StripTrackingParams(in)).c_str());
}

// The state of one window (ui/Windows.h).
LYRA_WINDOW_STATE(s_popup, s_rows, s_sel, s_hover, s_typed, s_completed, s_settingText, s_tracking);
