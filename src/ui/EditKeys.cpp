// Lyra — привычные сочетания Windows в однострочных полях ввода (Ctrl+Backspace и др.).
#include "ui/EditKeys.h"

#include "app/Log.h"
#include "core/StringUtils.h"

#include <string>

static bool IsEdit(HWND h) {
    wchar_t cls[16] = {};
    return h && GetClassNameW(h, cls, 16) && _wcsicmp(cls, L"Edit") == 0;
}

// 0 space, 1 letter or digit, 2 any other sign
static int CharKind(wchar_t c) {
    if (iswspace(c)) return 0;
    if (c == L'_' || IsCharAlphaNumericW(c)) return 1;
    return 2;
}

static void DeleteWord(HWND h, bool forward) {
    if (GetWindowLongW(h, GWL_STYLE) & ES_READONLY) return;
    DWORD a = 0, b = 0;
    SendMessageW(h, EM_GETSEL, (WPARAM)&a, (LPARAM)&b);
    const int len = GetWindowTextLengthW(h);
    std::wstring s(len + 1, L'\0');
    GetWindowTextW(h, s.data(), len + 1);
    s.resize(len);
    if (a == b) {
        // Ctrl+Backspace: the spaces before the caret, then the run of one kind before them.
        // Ctrl+Delete: the run of one kind after the caret, then the spaces after it.
        // A password field (ES_PASSWORD) goes to its start or end at once, as in Windows.
        const bool password = (GetWindowLongW(h, GWL_STYLE) & ES_PASSWORD) != 0;
        if (forward) {
            DWORD i = b;
            if (password) i = (DWORD)len;
            else {
                if (i < (DWORD)len) { const int k = CharKind(s[i]); while (i < (DWORD)len && k && CharKind(s[i]) == k) ++i; }
                while (i < (DWORD)len && CharKind(s[i]) == 0) ++i;
            }
            b = i;
        } else {
            DWORD i = a;
            if (password) i = 0;
            else {
                while (i > 0 && CharKind(s[i - 1]) == 0) --i;
                if (i > 0) { const int k = CharKind(s[i - 1]); while (i > 0 && CharKind(s[i - 1]) == k) --i; }
            }
            a = i;
        }
        if (a == b) return;
        SendMessageW(h, EM_SETSEL, a, b);
    }
    SendMessageW(h, EM_REPLACESEL, TRUE, (LPARAM)L"");   // undoable; the control sends EN_CHANGE
}

static bool EditHandleKey(const MSG& msg) {
    if (msg.message == WM_CHAR && msg.wParam == 0x7F && IsEdit(msg.hwnd)) return true;   // (no box)
    if (msg.message != WM_KEYDOWN || !IsEdit(msg.hwnd)) return false;
    if (!(GetKeyState(VK_CONTROL) & 0x8000) || (GetKeyState(VK_MENU) & 0x8000)) return false;
    switch (msg.wParam) {
    case VK_BACK:   DeleteWord(msg.hwnd, false); return true;
    case VK_DELETE: DeleteWord(msg.hwnd, true); return true;
    case 'A':
        if (GetKeyState(VK_SHIFT) & 0x8000) return false;
        SendMessageW(msg.hwnd, EM_SETSEL, 0, -1);
        return true;
    }
    return false;
}

static LRESULT CALLBACK GetMsgHook(int code, WPARAM removed, LPARAM l) {
    if (code == HC_ACTION && removed == PM_REMOVE) {
        MSG* m = (MSG*)l;
        if (EditHandleKey(*m)) m->message = WM_NULL;    // handled: the loop dispatches nothing
    }
    return CallNextHookEx(nullptr, code, removed, l);
}

// Test hook: LYRA_TEST_EDITKEYS=1 deletes words in a hidden field and writes each step to tabs.log.
static void SelfTest() {
    HWND h = CreateWindowExW(0, L"EDIT", L"", WS_POPUP | ES_AUTOHSCROLL, 0, 0, 100, 20, nullptr, nullptr, nullptr, nullptr);
    if (!h) return;
    auto text = [h] { wchar_t b[256] = {}; GetWindowTextW(h, b, 256); return ToUtf8(b); };
    SetWindowTextW(h, L"https://example.com/some path  ");
    SendMessageW(h, EM_SETSEL, 31, 31);
    for (int i = 0; i < 4; ++i) { DeleteWord(h, false); Log("edit keys test: back -> [%s]", text().c_str()); }
    SendMessageW(h, EM_SETSEL, 0, 0);
    for (int i = 0; i < 3; ++i) { DeleteWord(h, true); Log("edit keys test: delete -> [%s]", text().c_str()); }
    SendMessageW(h, EM_UNDO, 0, 0);
    Log("edit keys test: undo -> [%s]", text().c_str());
    DestroyWindow(h);
}

void EditKeysInit() {
    static HHOOK hook = SetWindowsHookExW(WH_GETMESSAGE, GetMsgHook, nullptr, GetCurrentThreadId());
    (void)hook;
    wchar_t v[4] = {};
    if (GetEnvironmentVariableW(L"LYRA_TEST_EDITKEYS", v, 4) && v[0] == L'1') SelfTest();
}
