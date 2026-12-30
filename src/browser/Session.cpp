// Lyra — восстановление сессии: вкладки прошлого запуска (и после сбоя).
//
// session.txt (UTF-8):
//   LyraSession 1
//   clean 0|1          1 = written when Lyra closed normally
//   active <index>
//   workspace <id> <active> <icon> <name>    a workspace (browser/Workspaces.cpp)
//   window <workspace> <unnamed> <left> <top> <right> <bottom> <maximised> <dpi>
//                      an open window, the one in front first; only when there are several, or when
//                      the window has no named workspace open
//   group <id> <colour> <collapsed> <name>   a tab group (browser/TabGroups.cpp)
//   tab                one block per tab, in order
//   url <address>      Lyra's own pages as their lyra:// alias
//   title <title>
//   group <id>         the tab's group; optional
//   ws <id>            the tab's workspace; optional (the first one)
//   front 1            the tab its stack shows (browser/TabGroups.h); optional
//   last 1             the tab its workspace opens on (not the front window's); optional
//   state <base64>     WebKit's session state (back/forward list); optional
//   end
#include "browser/Session.h"
#include "ui/MainWindow.h"
#include "ui/Windows.h"
#include "ui/WindowPlace.h"
#include "ui/FullWindows.h"
#include "app/Updater.h"
#include "browser/Reader.h"
#include "app/Log.h"
#include "browser/StartPage.h"
#include "browser/TabGroups.h"
#include "browser/Tab.h"
#include "browser/TabManager.h"
#include "browser/Workspaces.h"
#include "browser/WebContext.h"
#include "core/Settings.h"
#include "core/StringUtils.h"
#include "core/Url.h"

#include <WebKit/WKSessionStateRef.h>
#include <fstream>
#include <future>
#include <sstream>

namespace {

std::wstring SessionFile() { return g_settingsDir + L"\\session.txt"; }

std::wstring FromUtf8(const std::string& s) {
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}

const char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string Base64(const unsigned char* p, size_t n) {
    std::string out;
    out.reserve((n + 2) / 3 * 4);
    for (size_t i = 0; i < n; i += 3) {
        unsigned v = p[i] << 16 | (i + 1 < n ? p[i + 1] << 8 : 0) | (i + 2 < n ? p[i + 2] : 0);
        out += kB64[v >> 18 & 63];
        out += kB64[v >> 12 & 63];
        out += i + 1 < n ? kB64[v >> 6 & 63] : '=';
        out += i + 2 < n ? kB64[v & 63] : '=';
    }
    return out;
}

std::string Unbase64(const std::string& s) {
    std::string out;
    unsigned v = 0;
    int bits = 0;
    for (char c : s) {
        const char* p = strchr(kB64, c);
        if (!p || !c) continue;
        v = v << 6 | (unsigned)(p - kB64);
        bits += 6;
        if (bits >= 8) { bits -= 8; out += (char)(v >> bits & 0xFF); }
    }
    return out;
}

std::string OneLine(const std::wstring& s) {
    std::string u = ToUtf8(s);
    for (auto& c : u) if (c == '\r' || c == '\n') c = ' ';
    return u;
}

// Lyra's own pages are generated files whose addresses change; they are saved as their alias.
std::wstring SavedUrl(const std::wstring& url) {
    if (ReaderIsReaderUrl(url)) return ReaderShownUrl(url);   // the article itself
    if (IsStartPageUrl(url)) return kStartAlias;
    if (IsHistoryPageUrl(url)) return kHistoryAlias;
    if (IsBookmarksPageUrl(url)) return kBookmarksAlias;
    if (IsDownloadsPageUrl(url)) return kDownloadsAlias;
    return url;
}

bool AllowAll(WKPageRef, WKStringRef, WKTypeRef, void*) { return true; }

std::string PageState(WKPageRef page) {
    std::string out;
    // With an even `context` WebKit returns the state already encoded, as a WKDataRef (the same
    // encoding WKSessionStateCreateFromData reads back).
    WKTypeRef state = WKPageCopySessionState(page, nullptr, AllowAll);
    if (!state) return out;
    if (WKGetTypeID(state) == WKDataGetTypeID()) {
        WKDataRef data = (WKDataRef)state;
        out = Base64(WKDataGetBytes(data), WKDataGetSize(data));
    } else if (WKGetTypeID(state) == WKSessionStateGetTypeID()) {
        if (WKDataRef data = WKSessionStateCopyData((WKSessionStateRef)state)) {
            out = Base64(WKDataGetBytes(data), WKDataGetSize(data));
            WKRelease(data);
        }
    }
    WKRelease(state);
    return out;
}

struct SavedTab { std::wstring url, title; std::string state; bool pinned = false, front = false, last = false; unsigned group = 0, workspace = 0; };

std::string s_lastSignature;
DWORD s_lastSave = 0;

bool Saved(const Tab& t) { return t.state == TabState::Live && !t.privateTab; }   // private tabs never are

// The current window's tabs. `front`: it is the one in front, its open tab is the "active" one.
void WriteTabs(bool front, std::ostringstream& out, std::ostringstream& sig) {
    for (int i = 0; i < (int)g_tabs.size(); ++i) {
        const Tab& t = *g_tabs[i];
        if (!Saved(t)) continue;
        std::wstring url = t.lazyPending ? t.lazyUrl : SavedUrl(t.url);
        if (url.empty()) url = t.url;
        std::string state;
        // A tab not loaded (restored, or asleep) keeps the raw state: encoded like the others.
        if (t.lazyPending) state = t.lazyState.empty() ? std::string() : Base64((const unsigned char*)t.lazyState.data(), t.lazyState.size());
        else if (t.page && !t.edge && !IsInternalPageUrl(t.url) && !t.url.empty()) state = PageState(t.page);
        out << "tab\nurl " << OneLine(url) << "\ntitle " << OneLine(t.title) << "\n";
        if (t.pinned) out << "pinned 1\n";
        if (t.group) out << "group " << t.group << "\n";
        out << "ws " << t.workspace << "\n";
        const TabGroup* tg = t.group ? FindTabGroup(t.group) : nullptr;
        const bool stacked = tg && tg->stacked && tg->front == t.id;
        const Workspace* tw = t.workspace != g_workspace ? FindWorkspace(t.workspace) : nullptr;
        const bool last = tw ? tw->lastTab == t.id : !front && i == g_active;
        if (stacked) out << "front 1\n";
        if (last) out << "last 1\n";
        if (!state.empty()) out << "state " << state << "\n";
        out << "end\n";
        sig << OneLine(url) << '|' << state.size() << '|' << (t.canBack ? 1 : 0) << (t.canFwd ? 1 : 0) << (t.pinned ? 1 : 0) << '|' << t.group << '|' << t.workspace << (stacked ? "f" : "") << (last ? "l" : "") << '\n';
    }
}

std::string WindowLine(unsigned workspace, bool unnamed, const WindowPlaceData& p) {
    std::ostringstream out;
    out << "window " << workspace << ' ' << (unnamed ? 1 : 0) << ' ' << p.r.left << ' ' << p.r.top << ' ' << p.r.right << ' ' << p.r.bottom
        << ' ' << (p.max ? 1 : 0) << ' ' << p.dpi << '\n';
    return out.str();
}

// A window closed a moment before Lyra: its tabs, if they are not in a workspace that is saved anyway.
void WriteClosed(const ClosedTab& w, std::ostringstream& out) {
    for (size_t i = 0; i < w.tabs.size(); ++i) {
        const ClosedTab& t = w.tabs[i];
        const std::wstring url = SavedUrl(t.url);
        out << "tab\nurl " << OneLine(url) << "\ntitle " << OneLine(t.title) << "\n";
        if (t.pinned) out << "pinned 1\n";
        if (t.group) out << "group " << t.group << "\n";
        out << "ws " << w.workspace << "\n";
        if ((int)i == w.active) out << "last 1\n";
        if (!t.state.empty()) out << "state " << Base64((const unsigned char*)t.state.data(), t.state.size()) << "\n";
        out << "end\n";
    }
}

std::string Build(bool clean, std::string* signature) {
    // The windows that have something to save in the workspace they have open (or the only one).
    std::vector<LyraWindow*> windows;
    for (LyraWindow* w : OpenWindows()) {
        const unsigned ws = ValueIn(w, g_workspace);
        const auto& tabs = ValueIn(w, g_tabs);
        if (std::any_of(tabs.begin(), tabs.end(), [ws](const auto& t) { return Saved(*t) && t->workspace == ws; })) windows.push_back(w);
    }
    WindowScope scope(windows.empty() ? nullptr : windows.front());
    std::ostringstream out, sig;
    // The active index counts only the saved ones.
    int activeSaved = 0, saved = 0;
    for (int i = 0; i < (int)g_tabs.size(); ++i) {
        if (!Saved(*g_tabs[i])) continue;
        if (i <= g_active) activeSaved = saved;
        ++saved;
    }
    std::vector<const ClosedTab*> justClosed;
    if (clean) for (const ClosedTab* c : FullWindowsJustClosed()) if (!c->tabs.empty() || (FindWorkspace(c->workspace) && !WorkspaceWindow(c->workspace))) justClosed.push_back(c);

    std::string head;
    std::vector<unsigned> unnamed;
    for (LyraWindow* w : windows) {
        WindowScope in(w);
        WindowPlaceData p;
        WindowPlaceGet(p);
        const bool own = ActiveWorkspace().unnamed;
        if (own) unnamed.push_back(g_workspace);
        head += WindowLine(g_workspace, own, p);
    }
    std::vector<TabGroup> closedGroups;
    for (const ClosedTab* c : justClosed) {
        WindowPlaceData p;
        p.r = c->place;
        p.max = c->maximized;
        p.dpi = c->dpi;
        head += WindowLine(c->workspace, !c->tabs.empty(), p);
        if (!c->tabs.empty()) head += "workspace " + std::to_string(c->workspace) + " 0 0 -\n";
        closedGroups.insert(closedGroups.end(), c->groups.begin(), c->groups.end());
    }
    if (windows.size() + justClosed.size() < 2 && unnamed.empty()) head.clear();        // one window, as ever
    head += WorkspacesSessionLines(unnamed) + TabGroupsSessionLines(closedGroups);
    out << "LyraSession 1\nclean " << (clean ? 1 : 0) << "\nactive " << activeSaved << "\n" << head;
    sig << g_active << '|' << head;
    WriteTabs(true, out, sig);
    LyraWindow* const front = CurrentWindow();
    for (LyraWindow* w : OpenWindows()) if (w != front) { WindowScope in(w); WriteTabs(false, out, sig); }
    for (const ClosedTab* c : justClosed) WriteClosed(*c, out);
    if (signature) *signature = sig.str();
    return out.str();
}

std::future<void> s_writing;             // the save on its way to the disk (SessionTick)

void Write(const std::string& text) {
    CreateDirectoryW(g_settingsDir.c_str(), nullptr);
    const std::wstring path = SessionFile(), tmp = path + L".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return;
        f.write(text.data(), (std::streamsize)text.size());
        if (!f) return;
    }
    MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
}

} // namespace

void SessionSave(bool clean) {
    if (AllTabs().empty()) return;       // closing: the tabs are already gone, keep the last save
    std::string sig;
    if (s_writing.valid()) s_writing.get();      // (not over this one afterwards)
    Write(Build(clean, &sig));
    s_lastSignature = sig;
    s_lastSave = GetTickCount();
}

void SessionTick() {
    static DWORD lastCheck = 0;
    const DWORD now = GetTickCount();
    if (now - lastCheck < 1000) return;
    lastCheck = now;
    if (AllTabs().empty()) return;
    if (s_writing.valid() && s_writing.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    std::string sig;
    std::string text = Build(false, &sig);
    // The signature misses some changes (moves inside the back/forward list keep its size):
    // write anyway every half minute.
    if (sig == s_lastSignature && now - s_lastSave < 30000) return;
    // On another thread: the disk (and the virus scanner) can take 100 ms, seen as a hitch.
    s_writing = std::async(std::launch::async, [text = std::move(text)] { Write(text); });
    s_lastSignature = sig;
    s_lastSave = now;
}

bool SessionRestore(bool pinnedOnly) {
    std::ifstream f(SessionFile(), std::ios::binary);
    if (!f) return false;
    std::vector<SavedTab> tabs;
    std::vector<TabGroup> groups;
    std::vector<Workspace> workspaces;
    struct SavedWindow { unsigned workspace = 0; WindowPlaceData place; };
    std::vector<SavedWindow> windows;
    std::vector<unsigned> unnamed;
    unsigned activeWs = 0;
    bool clean = false;
    int active = 0;
    std::string line;
    SavedTab cur;
    bool inTab = false;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        auto value = [&](const char* key) -> const char* {
            size_t n = strlen(key);
            return line.compare(0, n, key) == 0 && line.size() > n && line[n] == ' ' ? line.c_str() + n + 1 : nullptr;
        };
        if (line == "tab") { cur = SavedTab(); inTab = true; }
        else if (line == "end") { if (inTab && !cur.url.empty()) tabs.push_back(cur); inTab = false; }
        else if (const char* v = value("clean")) clean = atoi(v) != 0;
        else if (const char* v = value("active")) active = atoi(v);
        else if (!inTab) {
            TabGroup g;
            Workspace w;
            bool act = false;
            if (const char* gv = value("group")) { if (TabGroupsSessionParse(gv, &g)) groups.push_back(g); }
            else if (const char* nv = value("window")) {
                SavedWindow s;
                int own = 0, max = 0;
                RECT& r = s.place.r;
                if (sscanf_s(nv, "%u %d %ld %ld %ld %ld %d %d", &s.workspace, &own, &r.left, &r.top, &r.right, &r.bottom, &max, &s.place.dpi) == 8 &&
                    r.right - r.left >= 200 && r.bottom - r.top >= 150 && r.right - r.left < 100000 && r.bottom - r.top < 100000 &&
                    abs(r.left) < 100000 && abs(r.top) < 100000 && s.place.dpi >= 48 && s.place.dpi <= 960) {
                    s.place.max = max != 0;
                    windows.push_back(s);
                }
                if (own) unnamed.push_back(s.workspace);
            }
            else if (const char* wv = value("workspace")) {
                if (WorkspacesSessionParse(wv, &w, &act)) { workspaces.push_back(w); if (act) activeWs = w.id; }
            }
            continue;
        }
        else if (const char* v = value("group")) cur.group = (unsigned)strtoul(v, nullptr, 10);
        else if (const char* v = value("ws")) cur.workspace = (unsigned)strtoul(v, nullptr, 10);
        else if (const char* v = value("url")) cur.url = FromUtf8(v);
        else if (const char* v = value("title")) cur.title = FromUtf8(v);
        else if (const char* v = value("state")) cur.state = v;
        else if (const char* v = value("pinned")) cur.pinned = atoi(v) != 0;
        else if (const char* v = value("front")) cur.front = atoi(v) != 0;
        else if (const char* v = value("last")) cur.last = atoi(v) != 0;
    }
    // Closed before any tab starts WebKit's processes: they inherit open CRT files, and an
    // inherited handle kept session.txt locked, so later saves could not replace it.
    f.close();
    if (tabs.empty()) return false;
    // Pinned tabs come back in any case (not loaded until they are opened); the rest only when
    // the session is restored.
    // After an update restart every tab comes back, whatever the setting says (asked every
    // time, so the mark of that restart is used up now).
    const bool afterUpdate = UpdaterJustRestarted();
    if (pinnedOnly || (clean && !g_prefs.restoreSession && !afterUpdate)) {
        tabs.erase(std::remove_if(tabs.begin(), tabs.end(), [](const SavedTab& s) { return !s.pinned; }), tabs.end());
        pinnedOnly = true;
    }
    auto isUnnamed = [&](unsigned ws) { return std::find(unnamed.begin(), unnamed.end(), ws) != unnamed.end(); };
    for (auto& w : workspaces) w.unnamed = isUnnamed(w.id);
    if (pinnedOnly && !unnamed.empty()) {                // no windows of their own then: into the first workspace
        workspaces.erase(std::remove_if(workspaces.begin(), workspaces.end(), [](const Workspace& w) { return w.unnamed; }), workspaces.end());
        const unsigned first = workspaces.empty() ? 0 : workspaces.front().id;
        for (auto& s : tabs) if (isUnnamed(s.workspace)) s.workspace = first;
        if (isUnnamed(activeWs)) activeWs = first;
    }
    // A single empty start page is not worth restoring.
    if (tabs.empty() || (tabs.size() == 1 && tabs[0].url == kStartAlias && !tabs[0].pinned)) return false;
    Log("session: restoring %zu tab(s) (previous exit %s)", tabs.size(), clean ? "normal" : "NOT clean");

    std::vector<std::pair<Tab*, unsigned>> grouped, placed;
    std::vector<Tab*> fronts, lasts;
    for (auto& s : tabs) {
        ClosedTab c;
        c.url = s.url;
        c.title = s.title;
        c.state = Unbase64(s.state);
        Tab* t = CreateLazyTab(c);
        if (!t) break;
        t->pinned = s.pinned;
        if (!pinnedOnly && s.group) grouped.push_back({ t, s.group });
        if (s.workspace) placed.push_back({ t, s.workspace });
        if (s.front) fronts.push_back(t);
        if (s.last) lasts.push_back(t);
    }
    // The workspaces, once every tab exists (each new tab went into the active one meanwhile).
    for (auto& [tab, ws] : placed) tab->workspace = ws;
    WorkspacesRestore(workspaces, activeWs);
    for (Tab* t : lasts) if (Workspace* w = FindWorkspace(t->workspace)) w->lastTab = t->id;
    // Groups only once every tab exists (each new tab lays the list out, which drops groups
    // that have no tabs yet).
    if (!pinnedOnly) {
        for (auto& [tab, group] : grouped) tab->group = group;
        TabGroupsRestore(groups);
        for (Tab* t : fronts) if (TabGroup* g = FindTabGroup(t->group)) g->front = t->id;
    }
    // (pinned ones first, as they were saved: nothing to sort)
    if (g_tabs.empty() || pinnedOnly) return false;     // the caller opens its start tab after them
    // Each window takes its workspace's tabs from here; the one in front is this one.
    if (windows.size() > 1 || !unnamed.empty()) {
        WindowPlaceData now;
        if (!windows.empty() && WindowPlaceGet(now) && windows[0].workspace == g_workspace &&
            (!EqualRect(&now.r, &windows[0].place.r) || now.max != windows[0].place.max)) {
            WindowPlacePut(g_hWnd, windows[0].place);
            WindowPlaceShow(g_hWnd, SW_SHOWNORMAL);
        }
        SelectTab(std::min(std::max(active, 0), (int)g_tabs.size() - 1));
        for (size_t i = 1; i < windows.size(); ++i) {
            const unsigned ws = windows[i].workspace;
            if (!FindWorkspace(ws) || WorkspaceWindow(ws)) continue;
            LyraWindow* w = FullWindowOpen(ws, &windows[i].place, nullptr, false);
            if (!w) break;
            WindowScope scope(w);
            FullWindowFill();
        }
        // A workspace of a window that did not come back (a damaged file): it stays in the list.
        for (auto& w : g_workspaces) if (w.unnamed && !WorkspaceWindow(w.id)) w.unnamed = false;
        MainWindowForward();
        return true;
    }
    SelectTab(std::min(std::max(active, 0), (int)g_tabs.size() - 1));
    return true;
}

std::string SessionPageState(WKPageRef page) { return page ? Unbase64(PageState(page)) : std::string(); }

void SessionLoadLazyTab(Tab& t) {
    if (!t.lazyPending || !t.page) return;
    t.lazyPending = false;
    if (t.sleeping) Log("tab#%llu wakes up", t.id);
    t.sleeping = false;
    const std::wstring url = std::move(t.lazyUrl);
    const std::string state = std::move(t.lazyState);
    if (!state.empty() && url.compare(0, 7, L"lyra://") != 0) {
        WKDataRef data = WKDataCreate((const unsigned char*)state.data(), state.size());
        WKSessionStateRef session = WKSessionStateCreateFromData(data);
        WKRelease(data);
        if (session) {
            WKPageRestoreFromSessionState(t.page, session);
            WKRelease(session);
            Log("tab#%llu restored with its history", t.id);
            return;
        }
    }
    const std::string target = ResolveNavigation(url);
    if (target.empty()) return;
    if (WKURLRef u = WKURLCreateWithUTF8CString(target.c_str())) {
        WKPageLoadURL(t.page, u);
        WKRelease(u);
    }
}
