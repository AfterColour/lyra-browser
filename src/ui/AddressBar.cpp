// Lyra — поле ввода адреса.
#include "ui/Overview.h"
#include "ui/AddressBar.h"
#include "ui/Windows.h"
#include "ui/Suggestions.h"
#include "core/StringUtils.h"
#include "core/Url.h"
#include "core/CleanUrl.h"
#include "core/Settings.h"
#include "browser/Tab.h"
#include "browser/TabManager.h"
#include "ui/Chrome.h"
#include "ui/Commands.h"
#include "ui/MainWindow.h"
#include "ui/Theme.h"
#include "ui/Menu.h"
#include "core/Localization.h"

HWND   g_urlEdit = nullptr;

WNDPROC g_oldEditProc = nullptr;

HFONT  g_editFont = nullptr;
bool   g_editCjk = false;

HBRUSH g_editBrush = nullptr;

int    g_editTextH = 18;

bool IsEditing() { return g_urlEdit && IsWindowVisible(g_urlEdit); }

void PositionEdit() {
    if (!g_urlEdit) return;
    // Between the search glyph on the left and the reload button (if it is inside the field)
    const float left = g_L.pill.X + S(28);
    const float right = g_L.fieldItems ? g_L.fieldX - S(3) : g_L.pill.GetRight() - S(10);
    int x = (int)left;
    int w = (int)std::max(10.f, right - left);
    int h = g_editTextH;
    int y = (int)(g_L.pill.Y + (g_L.pill.Height - (float)h) / 2);
    MoveWindow(g_urlEdit, x, y, w, h, TRUE);
}

void ShowUrlEdit(const POINT* click) {
    if (!g_urlEdit || OverviewTakesField()) return;
    Tab* t = ActiveTab();
    std::wstring text = (t && t->url != L"about:blank" && !IsInternalPageUrl(t->url)) ? t->url : L"";
    SetWindowTextW(g_urlEdit, text.c_str());
    AddressFontFollow();
    PositionEdit();
    ShowWindow(g_urlEdit, SW_SHOW);
    SetFocus(g_urlEdit);
    SendMessageW(g_urlEdit, EM_SETSEL, 0, -1);
    if (click) {
        POINT p = *click;
        MapWindowPoints(g_hWnd, g_urlEdit, &p, 1);
        const LRESULT c = SendMessageW(g_urlEdit, EM_CHARFROMPOS, 0, MAKELPARAM(std::max(0L, p.x), 2));
        const int at = c == -1 ? (int)text.size() : (int)LOWORD(c);
        SendMessageW(g_urlEdit, EM_SETSEL, at, at);
    }
    InvalidateChrome();
}

// %D0%BF.. as letters; what would break the address or hide in it (spaces, controls, marks that
// turn the text's direction) stays encoded.
static std::wstring ReadableUrl(const std::wstring& url) {
    std::wstring out;
    auto hex = [&](size_t i) -> int {
        if (i + 2 >= url.size() + 0u || url[i] != L'%') return -1;
        auto d = [](wchar_t c) { return c >= L'0' && c <= L'9' ? c - L'0' : c >= L'a' && c <= L'f' ? c - L'a' + 10 : c >= L'A' && c <= L'F' ? c - L'A' + 10 : -1; };
        const int a = d(url[i + 1]), b = d(url[i + 2]);
        return a < 0 || b < 0 ? -1 : a * 16 + b;
    };
    for (size_t i = 0; i < url.size();) {
        const int first = i + 2 < url.size() ? hex(i) : -1;
        const int n = first >= 0xC2 && first < 0xE0 ? 2 : first >= 0xE0 && first < 0xF0 ? 3 : first >= 0xF0 && first < 0xF5 ? 4 : 0;
        std::string bytes;
        for (int k = 0; k < n && i + (size_t)k * 3 + 2 < url.size(); ++k) {
            const int b = hex(i + (size_t)k * 3);
            if (b < 0 || (k && (b & 0xC0) != 0x80)) break;
            bytes += (char)b;
        }
        wchar_t w[3] = {};
        const int got = n && (int)bytes.size() == n ? MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), n, w, 2) : 0;
        bool plain = got == 2;                             // (a pair of surrogates)
        if (got == 1) {
            WORD kind = 0;
            GetStringTypeW(CT_CTYPE1, w, 1, &kind);
            plain = (kind & (C1_ALPHA | C1_DIGIT)) != 0 && !(kind & (C1_SPACE | C1_CNTRL | C1_BLANK));
        }
        if (plain) { out.append(w, (size_t)got); i += (size_t)n * 3; }
        else out += url[i++];
    }
    return out;
}

std::wstring CopiedUrl(const std::wstring& url) {
    const std::wstring u = g_prefs.stripTracking ? StripTrackingParams(url) : url;
    return g_prefs.fieldCopyReadable ? ReadableUrl(u) : u;
}

// "javascript:" in pasted text would run on the open page: a known trick to take over an account.
std::wstring WithoutScript(std::wstring s) {
    if (!g_prefs.fieldStripJs) return s;
    for (;;) {
        const size_t b = s.find_first_not_of(L" \t");
        if (b == std::wstring::npos || _wcsnicmp(s.c_str() + b, L"javascript:", 11) != 0) return s;
        s = s.substr(b + 11);
    }
}

// The clipboard's text, on one line (what was copied from a page may have line breaks).
static std::wstring ClipboardLine() {
    std::wstring s;
    if (!IsClipboardFormatAvailable(CF_UNICODETEXT) || !OpenClipboard(g_urlEdit)) return s;
    if (HANDLE hd = GetClipboardData(CF_UNICODETEXT)) {
        if (const wchar_t* p = (const wchar_t*)GlobalLock(hd)) { s = p; GlobalUnlock(hd); }
    }
    CloseClipboard();
    std::wstring out;
    for (wchar_t c : s) {
        if (c == L'\r' || c == L'\n' || c == L'\t') { if (!out.empty() && out.back() != L' ') out += L' '; }
        else out += c;
    }
    while (!out.empty() && out.back() == L' ') out.pop_back();
    size_t b = out.find_first_not_of(L' ');
    return b == std::wstring::npos ? std::wstring() : out.substr(b);
}

// Roughly as ResolveInput sees it: one word with a dot or a scheme is an address, the rest a search.
static bool LooksLikeUrl(const std::wstring& s) {
    if (s.empty() || s.find(L' ') != std::wstring::npos) return false;
    return s.find(L"://") != std::wstring::npos || s.compare(0, 9, L"localhost") == 0 ||
           (s.find(L'.') != std::wstring::npos && s[0] != L'.' && s.back() != L'.') ||
           (s.size() > 2 && s[1] == L':' && (s[2] == L'\\' || s[2] == L'/'));
}

// The field's own menu: the usual edit commands and "Paste and go".
static void UrlEditMenu(HWND h, LPARAM l) {
    enum { kUndo = 1, kCut, kCopy, kPaste, kPasteGo, kDelete, kSelectAll };
    DWORD a = 0, b = 0;
    SendMessageW(h, EM_GETSEL, (WPARAM)&a, (LPARAM)&b);
    const bool sel = b > a;
    const bool any = GetWindowTextLengthW(h) > 0;
    const std::wstring clip = ClipboardLine();
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING | (SendMessageW(h, EM_CANUNDO, 0, 0) ? 0 : MF_GRAYED), kUndo, Tr(L"Undo\tCtrl+Z", L"Отменить\tCtrl+Z"));
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING | (sel ? 0 : MF_GRAYED), kCut, Tr(L"Cut\tCtrl+X", L"Вырезать\tCtrl+X"));
    AppendMenuW(m, MF_STRING | (sel ? 0 : MF_GRAYED), kCopy, Tr(L"Copy\tCtrl+C", L"Копировать\tCtrl+C"));
    AppendMenuW(m, MF_STRING | (clip.empty() ? MF_GRAYED : 0), kPaste, Tr(L"Paste\tCtrl+V", L"Вставить\tCtrl+V"));
    AppendMenuW(m, MF_STRING | (clip.empty() ? MF_GRAYED : 0), kPasteGo,
                LooksLikeUrl(clip) || clip.empty() ? Tr(L"Paste and go\tCtrl+Shift+V", L"Вставить и перейти\tCtrl+Shift+V")
                                                   : Tr(L"Paste and search\tCtrl+Shift+V", L"Вставить и найти\tCtrl+Shift+V"));
    AppendMenuW(m, MF_STRING | (sel ? 0 : MF_GRAYED), kDelete, Tr(L"Delete", L"Удалить"));
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING | (any ? 0 : MF_GRAYED), kSelectAll, Tr(L"Select all\tCtrl+A", L"Выделить всё\tCtrl+A"));
    MenuSetIcon(m, kCut, L"\uE8C6");
    MenuSetIcon(m, kCopy, L"\uE8C8");
    MenuSetIcon(m, kPaste, L"\uE77F");
    MenuSetIcon(m, kPasteGo, L"\uE72A");
    POINT pt = { (short)LOWORD(l), (short)HIWORD(l) };
    if (l == -1) { RECT r; GetWindowRect(h, &r); pt = { r.left + 8, r.bottom }; }   // (from the keyboard)
    const int cmd = MenuTrack(m, TPM_LEFTALIGN | TPM_TOPALIGN, pt.x, pt.y, GetAncestor(h, GA_ROOT));
    DestroyMenu(m);
    switch (cmd) {
    case kUndo: SendMessageW(h, EM_UNDO, 0, 0); break;
    case kCut: SendMessageW(h, WM_CUT, 0, 0); break;
    case kCopy: SendMessageW(h, WM_COPY, 0, 0); break;
    case kPaste: SendMessageW(h, WM_PASTE, 0, 0); break;
    case kDelete: SendMessageW(h, WM_CLEAR, 0, 0); break;
    case kSelectAll: SendMessageW(h, EM_SETSEL, 0, -1); break;
    case kPasteGo: PasteAndGo(); break;
    }
}

void PasteAndGo() {
    const std::wstring clip = WithoutScript(ClipboardLine());
    if (clip.empty()) return;
    SuggestCancel();
    if (g_urlEdit) SetWindowTextW(g_urlEdit, clip.c_str());
    NavigateActive(clip);
    FocusWebView();
}

// ----------------------------------------------------------------------------
//  Address field subclass
// ----------------------------------------------------------------------------
LRESULT CALLBACK UrlEditProc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    if (OverviewFieldKey(msg, w, l)) return 0;
    switch (msg) {
    case WM_KEYDOWN:
        if (w == VK_RETURN) {
            wchar_t buf[2048] = {};
            GetWindowTextW(h, buf, ARRAYSIZE(buf));
            // Ctrl+Enter: "example" -> https://www.example.com (one word without a dot or a scheme)
            const std::wstring typed = TrimWs(SuggestTypedText());
            if ((GetKeyState(VK_CONTROL) & 0x8000) && !typed.empty() &&
                typed.find_first_of(L" ./:\\") == std::wstring::npos) {
                SuggestHide();
                std::wstring end = TrimWs(g_ctrlEnterSuffix);
                if (end.empty()) end = L".com";
                if (end[0] != L'.') end = L"." + end;
                NavigateActive(L"https://www." + typed + end);
                FocusWebView();
                return 0;
            }
            if (SuggestAccept()) return 0;           // a suggestion was selected with the arrows
            NavigateActive(buf);
            FocusWebView();
            return 0;
        }
        if (w == VK_ESCAPE) { if (!SuggestCancel()) FocusWebView(); return 0; }
        if (w == VK_DOWN && SuggestMove(1)) return 0;
        if (w == VK_UP && SuggestMove(-1)) return 0;
        if (w == 'V' && (GetKeyState(VK_CONTROL) & 0x8000) && (GetKeyState(VK_SHIFT) & 0x8000)) {
            PasteAndGo();
            return 0;
        }
        if (w == 'A' && (GetKeyState(VK_CONTROL) & 0x8000)) {
            SendMessageW(h, EM_SETSEL, 0, -1);
            return 0;
        }
        break;
    case WM_SYSKEYDOWN:
        if (w == VK_RETURN) {                        // Alt+Enter: in a new tab
            wchar_t buf[2048] = {};
            GetWindowTextW(h, buf, ARRAYSIZE(buf));
            const std::wstring text = TrimWs(buf);
            if (text.empty()) return 0;
            SuggestHide();
            FocusWebView();
            CreateTab(text);
            return 0;
        }
        break;
    case WM_SYSCHAR:
        if (w == VK_RETURN) return 0;                // no beep
        break;
    case WM_PASTE: {
        const std::wstring clip = ClipboardLine(), clean = WithoutScript(clip);
        if (clean == clip) break;
        SendMessageW(h, EM_REPLACESEL, TRUE, (LPARAM)clean.c_str());
        return 0;
    }
    case WM_COPY: case WM_CUT: {
        if (!g_prefs.fieldCopyReadable) break;
        wchar_t buf[2048] = {};
        GetWindowTextW(h, buf, ARRAYSIZE(buf));
        DWORD a = 0, b = 0;
        SendMessageW(h, EM_GETSEL, (WPARAM)&a, (LPARAM)&b);
        if (a >= b || b > wcslen(buf)) break;
        CopyToClipboard(ReadableUrl(std::wstring(buf + a, b - a)));
        if (msg == WM_CUT) SendMessageW(h, EM_REPLACESEL, TRUE, (LPARAM)L"");
        return 0;
    }
    case WM_CHAR:
        if (w == VK_RETURN || w == VK_ESCAPE || w == 1 || w == 10) return 0;  // no beep (10: Ctrl+Enter)
        if (w == 0x16 && (GetKeyState(VK_SHIFT) & 0x8000)) return 0;   // (Ctrl+Shift+V: done on the key)
        break;
    case WM_CONTEXTMENU:
        UrlEditMenu(h, l);
        return 0;
    }
    return CallWindowProcW(g_oldEditProc, h, msg, w, l);
}

// The state of one window (ui/Windows.h).
LYRA_WINDOW_STATE(g_urlEdit, g_oldEditProc, g_editFont, g_editCjk, g_editTextH);
