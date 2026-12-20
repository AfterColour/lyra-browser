// Lyra — восстановление сессии: вкладки прошлого запуска (и после сбоя).
//
// session.txt (UTF-8):
//   LyraSession 1
//   clean 0|1          1 = written when Lyra closed normally
//   active <index>
//   workspace <id> <active> <icon> <name>    a workspace (browser/Workspaces.cpp)
//   group <id> <colour> <collapsed> <name>   a tab group (browser/TabGroups.cpp)
//   tab                one block per tab, in order
//   url <address>      Lyra's own pages as their lyra:// alias
//   title <title>
//   group <id>         the tab's group; optional
//   ws <id>            the tab's workspace; optional (the first one)
//   front 1            the tab its stack shows (browser/TabGroups.h); optional
//   last 1             the tab its workspace opens on (not the active workspace); optional
//   state <base64>     WebKit's session state (back/forward list); optional
//   end
#include "browser/Session.h"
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

std::string Build(bool clean, std::string* signature) {
    std::ostringstream out, sig;
    // Private tabs are never saved; the active index counts only the saved ones.
    int activeSaved = 0, saved = 0;
    for (int i = 0; i < (int)g_tabs.size(); ++i) {
        if (g_tabs[i]->state != TabState::Live || g_tabs[i]->privateTab) continue;
        if (i <= g_active) activeSaved = saved;
        ++saved;
    }
    out << "LyraSession 1\nclean " << (clean ? 1 : 0) << "\nactive " << activeSaved << "\n";
    const std::string groups = WorkspacesSessionLines() + TabGroupsSessionLines();
    out << groups;
    sig << g_active << '|' << groups;
    // Tabs dragged out into windows of their own come back as tabs, after the workspace's others
    // (the open one's place in the list stays right).
    std::vector<const Tab*> all;
    for (auto& tp : g_tabs) all.push_back(tp.get());
    size_t end = (size_t)std::max(0, WsTabEnd());
    for (const Tab* t : FloatingTabs()) if (t->detached) all.insert(all.begin() + std::min(end++, all.size()), t);
    for (const Tab* tp : all) {
        const Tab& t = *tp;
        if (t.state != TabState::Live || t.privateTab) continue;
        std::wstring url = t.lazyPending ? t.lazyUrl : SavedUrl(t.url);
        if (url.empty()) url = t.url;
        std::string state;
        // A tab not loaded (restored, or asleep) keeps the raw state: encoded like the others.
        if (t.lazyPending) state = t.lazyState.empty() ? std::string() : Base64((const unsigned char*)t.lazyState.data(), t.lazyState.size());
        else if (t.page && !IsInternalPageUrl(t.url) && !t.url.empty()) state = PageState(t.page);
        out << "tab\nurl " << OneLine(url) << "\ntitle " << OneLine(t.title) << "\n";
        if (t.pinned) out << "pinned 1\n";
        if (t.group) out << "group " << t.group << "\n";
        const unsigned ws = t.detached ? g_workspace : t.workspace;
        out << "ws " << ws << "\n";
        const TabGroup* tg = t.group ? FindTabGroup(t.group) : nullptr;
        const bool front = tg && tg->stacked && tg->front == t.id;
        const Workspace* tw = t.workspace != g_workspace ? FindWorkspace(t.workspace) : nullptr;
        const bool last = tw && tw->lastTab == t.id;
        if (front) out << "front 1\n";
        if (last) out << "last 1\n";
        if (!state.empty()) out << "state " << state << "\n";
        out << "end\n";
        sig << OneLine(url) << '|' << state.size() << '|' << (t.canBack ? 1 : 0) << (t.canFwd ? 1 : 0) << (t.pinned ? 1 : 0) << '|' << t.group << '|' << ws << (front ? "f" : "") << (last ? "l" : "") << '\n';
    }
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
    if (g_tabs.empty()) return;          // closing: the tabs are already gone, keep the last save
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
    if (g_tabs.empty()) return;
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
    // A single empty start page is not worth restoring.
    if (tabs.empty() || (tabs.size() == 1 && tabs[0].url == kStartAlias && !tabs[0].pinned)) return false;
    Log("session: restoring %zu tab(s) (previous exit %s)", tabs.size(), clean ? "normal" : "NOT clean");

    std::vector<std::pair<Tab*, unsigned>> grouped, placed;
    std::vector<Tab*> fronts, lasts;
    for (auto& s : tabs) {
        WKPageConfigurationRef conf = CreatePageConfigurationForTab();
        Tab* t = CreateTabWithConfiguration(conf, false, false);
        WKRelease(conf);
        if (!t) break;
        t->lazyPending = true;
        t->lazyUrl = s.url;
        t->lazyState = Unbase64(s.state);
        t->url = s.url;
        t->title = s.title.empty() ? HostOf(s.url) : s.title;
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
