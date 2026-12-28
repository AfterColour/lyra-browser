// Lyra - several full windows in one process: whose state the variables hold (see Windows.h).
#include "ui/Windows.h"
#include "app/Log.h"

HWND g_appWnd = nullptr;

struct LyraWindow {
    int   id = 0;
    HWND  wnd = nullptr;
    bool  gone = false;
    bool  away = false;
    unsigned used = 0;                   // the higher, the later it was in front
    std::vector<void*> kept;             // by WindowVarBase, while it is not the current one
};

namespace {

std::vector<const WindowVarBase*>& Vars() {              // (used while static objects are made)
    static std::vector<const WindowVarBase*> list;
    return list;
}

std::vector<LyraWindow*> s_all;
std::vector<LyraWindow*> s_gone;                         // closed, their state still to be freed
LyraWindow* s_current = nullptr;
unsigned s_uses = 0;
int s_depth = 0;                                         // WindowScopes on the stack that exchanged something
int s_nextId = 1;
std::map<UINT_PTR, std::pair<int, TIMERPROC>> s_timers;  // WindowTimer: the window's id

void MakeCurrent(LyraWindow* w) {
    if (!w || w == s_current) return;
    const auto& vars = Vars();
    if (s_current) for (size_t i = 0; i < vars.size(); ++i) vars[i]->Exchange(s_current->kept[i]);
    for (size_t i = 0; i < vars.size(); ++i) vars[i]->Exchange(w->kept[i]);
    s_current = w;
}

void CALLBACK TimerInWindow(HWND h, UINT m, UINT_PTR id, DWORD t) {
    const auto it = s_timers.find(id);
    if (it == s_timers.end()) { KillTimer(nullptr, id); return; }
    const TIMERPROC proc = it->second.second;
    LyraWindow* w = WindowById(it->second.first);
    if (!w) { KillTimer(nullptr, id); s_timers.erase(it); return; }
    WindowScope scope(w);
    proc(h, m, id, t);
}

}  // namespace

WindowVarBase::WindowVarBase() { Vars().push_back(this); }

LyraWindow* CurrentWindow() { return s_current; }
const std::vector<LyraWindow*>& AllWindows() { return s_all; }
HWND WindowHandle(LyraWindow* w) { return w ? w->wnd : nullptr; }
int WindowId(LyraWindow* w) { return w ? w->id : 0; }

std::vector<LyraWindow*> OpenWindows() {
    std::vector<LyraWindow*> open;
    for (LyraWindow* w : s_all) if (!w->away) open.push_back(w);
    std::stable_sort(open.begin(), open.end(), [](LyraWindow* a, LyraWindow* b) { return a->used > b->used; });
    return open;
}

LyraWindow* FrontWindow() {
    LyraWindow* front = nullptr;
    for (LyraWindow* w : s_all) if (!w->away && (!front || w->used > front->used)) front = w;
    return front ? front : s_all.empty() ? nullptr : s_all.front();
}

void WindowSetAway(LyraWindow* w, bool away) { if (w) w->away = away; }
bool WindowIsAway(LyraWindow* w) { return w && w->away; }

LyraWindow* WindowById(int id) {
    for (LyraWindow* w : s_all) if (w->id == id) return w;
    return nullptr;
}

LyraWindow* WindowOf(HWND h) {
    if (s_all.size() < 2)                                // (one window: everything is its own)
        return s_current && s_current->gone && !s_all.empty() ? s_all.front() : s_current;
    for (int guard = 0; h && guard < 16; ++guard) {
        const HWND root = GetAncestor(h, GA_ROOT);
        if (root) h = root;
        for (LyraWindow* w : s_all) if (w->wnd == h) return w;
        h = GetWindow(h, GW_OWNER);
    }
    return nullptr;
}

LyraWindow* WindowAdd() {
    auto* w = new LyraWindow;
    w->id = s_nextId++;
    if (!s_current) {                                    // the first one: the variables are its own already
        w->kept.assign(Vars().size(), nullptr);
        for (size_t i = 0; i < Vars().size(); ++i) w->kept[i] = Vars()[i]->Make();
        s_current = w;
    } else {
        for (const WindowVarBase* v : Vars()) w->kept.push_back(v->Make());
    }
    s_all.push_back(w);
    return w;
}

void WindowSetHandle(LyraWindow* w, HWND h) {
    w->wnd = h;
    if (!g_appWnd) g_appWnd = h;
}

void WindowRemove(LyraWindow* w) {
    if (!w || w->gone) return;
    w->gone = true;
    w->wnd = nullptr;
    s_all.erase(std::remove(s_all.begin(), s_all.end(), w), s_all.end());
    s_gone.push_back(w);
}

void WindowActivated(LyraWindow* w) { if (w && !w->gone) w->used = ++s_uses; }

void WindowsIdle(const MSG& msg) {
    if (s_depth) return;                                 // (cannot be: the outermost loop only)
    if (s_all.size() > 1 || !s_gone.empty()) {
        LyraWindow* w = msg.hwnd ? WindowOf(msg.hwnd) : nullptr;
        MakeCurrent(w ? w : FrontWindow());
    }
    for (LyraWindow* w : std::exchange(s_gone, {})) {
        if (w == s_current) { s_gone.push_back(w); continue; }
        for (size_t i = 0; i < Vars().size(); ++i) Vars()[i]->Free(w->kept[i]);
        Log("window %d: state freed", w->id);
        delete w;
    }
}

WindowScope::WindowScope(LyraWindow* w) {
    if (!w || w == s_current || !s_current) return;
    m_back = s_current;
    ++s_depth;
    MakeCurrent(w);
}

WindowScope::~WindowScope() {
    if (!m_back) return;
    MakeCurrent(m_back);
    --s_depth;
}

const void* WindowKept(LyraWindow* w, const void* variable) {
    if (!w || w == s_current) return variable;
    for (size_t i = 0; i < Vars().size(); ++i) if (Vars()[i]->Address() == variable) return w->kept[i];
    return variable;
}

UINT_PTR WindowTimer(UINT ms, TIMERPROC proc) {
    const UINT_PTR id = SetTimer(nullptr, 0, ms, TimerInWindow);
    if (id) s_timers[id] = { WindowId(s_current), proc };
    return id;
}
