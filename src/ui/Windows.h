// Lyra - several full windows in one process (src/ui/Windows.cpp).
//
// The code of the window (tab list, toolbar, panels, popups) keeps its state in plain variables,
// written when there was one window. They hold the state of ONE window, the current one; the others'
// is kept aside. Entering a window (WindowScope) exchanges the two, leaving it puts them back. So
// inside a scope g_hWnd, g_tabs, g_active, g_L and all the rest mean that window.
//
// Rules:
//  - A variable that belongs to a window is listed in LYRA_WINDOW_STATE after it. What is not listed
//    is shared by all windows (settings, history, bookmarks, the workspaces, tab groups...).
//  - Window procedures are registered as InWindow<Proc>: they run in the window they belong to.
//  - A timer without a window: WindowTimer. A callback of WebKit: ResolveTab / FindTab return a
//    TabHere, which holds the tab's window for as long as it lives.
//  - Another thread never reads such a variable: it posts to g_appWnd.
//  - Something for all tabs or windows: EachWindow.
#pragma once

#include "common/Platform.h"
#include <cstring>
#include <memory>
#include <tuple>
#include <type_traits>
#include <utility>

struct LyraWindow;                       // one window

// The first window. It lives as long as Lyra: closed by the user while others are open, it is only
// hidden (MainWindowAway). Messages from other threads and Lyra's own timers go to it.
extern HWND g_appWnd;

LyraWindow* CurrentWindow();
LyraWindow* WindowOf(HWND h);            // the window that h is, is in, or belongs to; null: none
LyraWindow* FrontWindow();               // the open one used last (the first window if none is open); null only before there is any
HWND        WindowHandle(LyraWindow* w);
int         WindowId(LyraWindow* w);     // 1, 2, ... never used again
LyraWindow* WindowById(int id);          // null: closed
const std::vector<LyraWindow*>& AllWindows();   // in the order they were opened, the first is g_appWnd's
std::vector<LyraWindow*> OpenWindows();  // without the first one while it is hidden, the one used last in front
void WindowSetAway(LyraWindow* w, bool away);   // hidden or back (MainWindowSetAway)
bool WindowIsAway(LyraWindow* w);

LyraWindow* WindowAdd();                 // before its HWND is made (WM_CREATE then runs in it)
void WindowSetHandle(LyraWindow* w, HWND h);
void WindowRemove(LyraWindow* w);        // its HWND is gone; the state goes once nothing uses it any more
void WindowActivated(LyraWindow* w);     // WM_ACTIVATE
void WindowsIdle(const MSG& msg);        // the message loop, before a message: its window becomes the current one

class WindowScope {
public:
    explicit WindowScope(LyraWindow* w);          // null: stays in the current one
    WindowScope(const WindowScope&) = delete;
    WindowScope& operator=(const WindowScope&) = delete;
    ~WindowScope();
private:
    LyraWindow* m_back = nullptr;                 // null: nothing was exchanged
};

template <WNDPROC P> LRESULT CALLBACK InWindow(HWND h, UINT m, WPARAM w, LPARAM l) {
    WindowScope scope(WindowOf(h));
    return P(h, m, w, l);
}
template <TIMERPROC P> void CALLBACK InWindowTimer(HWND h, UINT m, UINT_PTR id, DWORD t) {
    WindowScope scope(WindowOf(h));
    P(h, m, id, t);
}
// SetTimer(nullptr, 0, ms, proc) that comes back in the window it was set in (not at all if that is
// closed by then). KillTimer as usual.
UINT_PTR WindowTimer(UINT ms, TIMERPROC proc);

// Runs f once in every window.
template <class F> void EachWindow(F&& f) {
    const std::vector<LyraWindow*> all = AllWindows();       // (a copy: f may close one)
    for (LyraWindow* w : all) {
        bool there = false;
        for (LyraWindow* x : AllWindows()) there = there || x == w;
        if (!there) continue;
        WindowScope scope(w);
        f();
    }
}

// ----------------------------------------------------------------------------
//  The registered variables
// ----------------------------------------------------------------------------
class WindowVarBase {
public:
    WindowVarBase();                              // registers itself (static objects only)
    virtual void* Make() const = 0;               // the value a new window starts with
    virtual void  Exchange(void* kept) const = 0;
    virtual void  Free(void* kept) const = 0;
    virtual const void* Address() const = 0;
};

template <class T> class WindowVar final : public WindowVarBase {
public:
    // Plain values start as they are initialised (static int s_sel = -1), everything else as T{}.
    explicit WindowVar(T& v) : m_v(v) { if constexpr (kPlain) std::memcpy((void*)std::addressof(m_first.v), (const void*)std::addressof(v), sizeof(T)); }
    void* Make() const override {
        Box* b = new Box();
        if constexpr (kPlain) std::memcpy((void*)std::addressof(b->v), (const void*)std::addressof(m_first.v), sizeof(T));
        return b;
    }
    void  Exchange(void* kept) const override { using std::swap; swap(m_v, ((Box*)kept)->v); }
    void  Free(void* kept) const override { delete (Box*)kept; }
    const void* Address() const override { return std::addressof(m_v); }
private:
    static constexpr bool kPlain = std::is_trivially_copyable_v<std::remove_all_extents_t<T>>;
    struct Box { T v{}; };                        // (a box: arrays too)
    struct Nothing {};
    T& m_v;
    std::conditional_t<kPlain, Box, Nothing> m_first{};
};

template <class... T> struct WindowVars {
    std::tuple<WindowVar<T>...> vars;
    explicit WindowVars(T&... v) : vars(v...) {}
};

const void* WindowKept(LyraWindow* w, const void* variable);   // where w's value of it is now
// A window's own value of a registered variable, without entering it.
template <class T> const T& ValueIn(LyraWindow* w, const T& variable) { return *(const T*)WindowKept(w, std::addressof(variable)); }

#define LYRA_JOIN2(a, b) a##b
#define LYRA_JOIN(a, b) LYRA_JOIN2(a, b)
// After the variables, at namespace scope, in the file that defines them.
#define LYRA_WINDOW_STATE(...) static WindowVars LYRA_JOIN(s_windowState, __LINE__) { __VA_ARGS__ }
