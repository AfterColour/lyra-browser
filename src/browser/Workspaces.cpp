// Lyra — рабочие пространства: отдельные наборы вкладок (со своими закреплёнными), переключатель.
#include "browser/Workspaces.h"
#include "ui/FullWindows.h"
#include "ui/Windows.h"
#include "app/Log.h"
#include "browser/SplitView.h"
#include "browser/Tab.h"
#include "browser/TabGroups.h"
#include "browser/TabManager.h"
#include "core/Constants.h"
#include "core/Localization.h"
#include "core/StringUtils.h"
#include "ui/Chrome.h"
#include "ui/Commands.h"
#include "ui/Dialogs.h"
#include "ui/MainWindow.h"
#include "ui/Menu.h"
#include "ui/WindowFrame.h"

std::vector<Workspace> g_workspaces;
unsigned g_workspace = 0;
static unsigned s_nextId = 1;

namespace {

struct IconDef { const wchar_t* glyph; };
const IconDef kIcons[kWorkspaceIconCount] = {
    { L"\uE8A9" },   // workspaces (a house would pass for the Home button)
    { L"" },   // briefcase
    { L"" },   // code
    { L"" },   // game
    { L"" },   // music
    { L"" },   // cart
    { L"" },   // heart
    { L"" },   // star
    { L"" },   // globe
    { L"" },   // book
    { L"" },   // palette
    { L"" },   // people
};

std::wstring DefaultName(size_t n) {
    if (n == 0) return Tr(L"Main", L"Основное");
    return std::wstring(Tr(L"Workspace ", L"Пространство ")) + std::to_wstring(n + 1);
}

void EnsureOne() {
    if (g_workspaces.empty()) {
        Workspace w;
        w.id = s_nextId++;
        w.name = DefaultName(0);
        g_workspaces.push_back(w);
    }
    if (!FindWorkspace(g_workspace)) g_workspace = g_workspaces.front().id;
}

// The order key: the active workspace's tabs first, then the others in the order of the list;
// in each, the pinned tabs first.
int Rank(const Tab& t) {
    const int ws = t.workspace == g_workspace ? 0 : 1 + std::max(0, WorkspaceIndex(t.workspace));
    return ws * 2 + (t.pinned ? 0 : 1);
}

void Changed() {
    RefreshLayout(true);
    InvalidateChrome();
}

bool Ask(const std::wstring& title, std::wstring& value, const std::wstring& message) {
    PromptState st;
    st.message = message;
    st.value = value;
    if (!PromptDialog(g_hWnd, title, st) || !st.ok) return false;
    std::wstring v = TrimWs(st.value);
    if (v.empty()) return false;
    if (v.size() > 40) v.resize(40);
    value = v;
    return true;
}

} // namespace

const wchar_t* WorkspaceIconGlyph(int icon) {
    return kIcons[std::clamp(icon, 0, kWorkspaceIconCount - 1)].glyph;
}

Workspace* FindWorkspace(unsigned id) {
    for (auto& w : g_workspaces) if (w.id == id) return &w;
    return nullptr;
}

Workspace& ActiveWorkspace() {
    EnsureOne();
    return *FindWorkspace(g_workspace);
}

int WorkspaceIndex(unsigned id) {
    for (size_t i = 0; i < g_workspaces.size(); ++i) if (g_workspaces[i].id == id) return (int)i;
    return -1;
}

std::vector<unsigned> NamedWorkspaces() {
    std::vector<unsigned> ids;
    for (const Workspace& w : g_workspaces) if (!w.unnamed) ids.push_back(w.id);
    return ids;
}

static std::wstring FreeWindowName() {                   // "Window 2", the first number that is free
    for (int n = 2;; ++n) {
        const std::wstring name = std::wstring(Tr(L"Window ", L"Окно ")) + std::to_wstring(n);
        if (std::none_of(g_workspaces.begin(), g_workspaces.end(), [&](const Workspace& x) { return x.name == name; })) return name;
    }
}

unsigned WorkspaceAddUnnamed(bool privateOnly) {
    Workspace w;
    w.id = s_nextId++;
    w.unnamed = true;
    w.privateOnly = privateOnly;
    w.name = privateOnly ? std::wstring(Tr(L"Private window", L"Приватное окно")) : FreeWindowName();
    g_workspaces.push_back(w);
    return w.id;
}

void WorkspaceForget(unsigned id) {
    const int i = WorkspaceIndex(id);
    if (i >= 0) g_workspaces.erase(g_workspaces.begin() + i);
}

int WsTabEnd() {
    int n = 0;
    while (n < (int)g_tabs.size() && g_tabs[n]->workspace == g_workspace) ++n;
    return n;
}

bool TabInActiveWorkspace(int index) {
    return index >= 0 && index < (int)g_tabs.size() && g_tabs[index]->workspace == g_workspace;
}

bool TabHidden(int index) {
    if (index < 0 || index >= (int)g_tabs.size()) return false;
    return g_tabs[index]->workspace != g_workspace || TabHiddenByGroup(index);
}

void WorkspacesNormalize() {
    EnsureOne();
    for (auto& t : g_tabs)
        if (!FindWorkspace(t->workspace)) t->workspace = g_workspace;
    auto less = [](const std::unique_ptr<Tab>& a, const std::unique_ptr<Tab>& b) { return Rank(*a) < Rank(*b); };
    if (std::is_sorted(g_tabs.begin(), g_tabs.end(), less)) return;
    const unsigned long long activeId = ActiveTab() ? ActiveTab()->id : 0;
    std::stable_sort(g_tabs.begin(), g_tabs.end(), less);
    if (activeId) FindTabHere(activeId, &g_active);
    g_hover = Hit();
    g_down = Hit();
}

// The workspace becomes the active one; the open tab stays what it was (SelectTab follows).
static void SetActive(unsigned id) {
    if (!FindWorkspace(id) || id == g_workspace) return;
    if (Tab* t = ActiveTab()) if (Workspace* old = FindWorkspace(g_workspace)) if (t->workspace == old->id) old->lastTab = t->id;
    g_workspace = id;
    WorkspacesNormalize();
}

int WorkspaceActivateFor(int tabIndex) {
    if (tabIndex < 0 || tabIndex >= (int)g_tabs.size()) return tabIndex;
    Tab* t = g_tabs[tabIndex].get();
    if (t->workspace == g_workspace) return tabIndex;
    const unsigned long long id = t->id;
    Log("workspace %u -> %u (for tab#%llu)", g_workspace, t->workspace, id);
    if (ActiveWorkspace().unnamed)
        WindowTimer(50, [](HWND, UINT, UINT_PTR timer, DWORD) { KillTimer(nullptr, timer); FullWindowsTidy(); });
    SetActive(t->workspace);
    int at = tabIndex;
    FindTabHere(id, &at);
    return at;
}

void WorkspaceSwitch(unsigned id) {
    if (!FindWorkspace(id) || id == g_workspace || g_tabOp) return;
    if (LyraWindow* w = WorkspaceWindow(id)) { FullWindowShow(w); return; }
    if (PrivateWindow()) { FullWindowOpenWorkspace(id); return; }        // (it stays what it is)
    Log("workspace %u -> %u", g_workspace, id);
    TabsGather(id);
    SetActive(id);
    FullWindowFill();                                    // the other list at once, no glide
    FullWindowsTidy();
}

void WorkspaceSwitchByIndex(int index) {
    const std::vector<unsigned> ids = NamedWorkspaces();
    if (index >= 0 && index < (int)ids.size()) WorkspaceSwitch(ids[index]);
}

void WorkspaceSwitchRelative(int delta) {
    const std::vector<unsigned> ids = NamedWorkspaces();
    const int n = (int)ids.size();
    const auto here = std::find(ids.begin(), ids.end(), g_workspace);
    if (here == ids.end()) { WorkspaceSwitchByIndex(delta > 0 ? 0 : n - 1); return; }
    if (n < 2) return;
    WorkspaceSwitchByIndex((((int)(here - ids.begin()) + delta) % n + n) % n);
}

void WorkspaceNew() {
    EnsureOne();
    std::wstring name = DefaultName(NamedWorkspaces().size());
    if (!Ask(Tr(L"New workspace", L"Новое пространство"), name, Tr(L"Name:", L"Название:"))) return;
    Workspace w;
    w.id = s_nextId++;
    w.name = name;
    w.icon = (int)(g_workspaces.size() % kWorkspaceIconCount);
    g_workspaces.push_back(w);
    Log("workspace %u created", w.id);
    WorkspaceSwitch(w.id);
}

void WorkspaceRename(unsigned id) {
    Workspace* w = FindWorkspace(id);
    if (!w) return;
    std::wstring name = w->name;
    if (!Ask(Tr(L"Rename workspace", L"Переименовать пространство"), name, Tr(L"Name:", L"Название:"))) return;
    if ((w = FindWorkspace(id))) {                       // (a window's own one becomes a workspace)
        w->name = name;
        w->unnamed = false;
    }
    InvalidateChrome();
}

void WorkspaceSetIcon(unsigned id, int icon) {
    if (Workspace* w = FindWorkspace(id)) w->icon = std::clamp(icon, 0, kWorkspaceIconCount - 1);
    InvalidateChrome();
}

void WorkspaceDelete(unsigned id) {
    Workspace* w = FindWorkspace(id);
    const std::vector<unsigned> named = NamedWorkspaces();
    if (!w || w->unnamed || named.size() < 2) return;
    std::vector<unsigned long long> ids;
    for (auto& t : g_tabs) if (t->workspace == id && t->state == TabState::Live) ids.push_back(t->id);
    if (!ids.empty()) {
        const std::wstring msg = Fill(Fill(Tr(L"Delete the workspace \x201C{name}\x201D and close its tabs ({n})?",
                                              L"Удалить пространство \x00AB{name}\x00BB и закрыть его вкладки ({n})?"),
                                           L"{name}", w->name), L"{n}", std::to_wstring(ids.size()));
        if (MessageDialog(g_hWnd, msg.c_str(), kAppName, MB_OKCANCEL | MB_ICONQUESTION) != IDOK) return;
    }
    if (id == g_workspace) {                             // to the one before it (or after it)
        const int at = (int)(std::find(named.begin(), named.end(), id) - named.begin()), n = (int)named.size();
        unsigned to = 0;
        for (int k = 1; k < n && !to; ++k)
            for (int i : { at - k, at + k }) if (!to && i >= 0 && i < n && !WorkspaceWindow(named[i])) to = named[i];
        if (!to) {                                       // each of the others has a window: this one goes with it
            if ((w = FindWorkspace(id))) w->unnamed = true;
            PostMessageW(g_hWnd, WM_CLOSE, kCloseByUser, 0);
            return;
        }
        WorkspaceSwitch(to);
        if (g_workspace == id) return;
    }
    Log("workspace %u deleted (%zu tab(s))", id, ids.size());
    for (unsigned long long tid : ids) {
        int at = -1;
        if (FindTabHere(tid, &at)) CloseTab(at);
    }
    // Tabs it still has (a page kept one open): to the active workspace.
    for (auto& t : g_tabs) if (t->workspace == id) t->workspace = g_workspace;
    const int i = WorkspaceIndex(id);
    if (i >= 0) g_workspaces.erase(g_workspaces.begin() + i);
    WorkspacesNormalize();
    Changed();
}

void WorkspaceMoveTab(int tabIndex, unsigned id) {
    if (tabIndex < 0 || tabIndex >= (int)g_tabs.size() || !FindWorkspace(id)) return;
    Tab* t = g_tabs[tabIndex].get();
    if (t->workspace == id || t->privateTab) return;
    const unsigned long long tid = t->id;
    LyraWindow* there = WorkspaceWindow(id);
    if (SplitHas(*t)) SplitClose();
    // The open tab leaves: the one next to it opens (a new tab, if it was the only one).
    if (tabIndex == g_active) {
        const int end = WsTabEnd();
        if (end <= 1) RunCommand(CMD_NEWTAB);
        else SelectTab(tabIndex + 1 < end ? tabIndex + 1 : tabIndex - 1);
        if (!FindTabHere(tid, &tabIndex)) return;
        t = g_tabs[tabIndex].get();
    }
    Log("tab#%llu -> workspace %u", tid, id);
    if (there) {                                         // open in another window: it goes over there
        std::unique_ptr<Tab> tab = TabTakeOut(tabIndex, WindowHandle(there));
        WindowScope scope(there);
        TabPutIn(std::move(tab), -1);
        return;
    }
    t->group = 0;                                        // (its group stays where it was)
    t->workspace = id;
    MoveTab(tabIndex, (int)g_tabs.size() - 1);           // at the end of that workspace's tabs
    WorkspacesNormalize();
    if (Workspace* w = FindWorkspace(id)) if (!w->lastTab) w->lastTab = tid;
    Changed();
}

// ---- menus ----------------------------------------------------------------------------------
void WorkspaceMenu(POINT screen) {
    EnsureOne();
    enum : UINT { kNew = 1, kRename, kDelete, kHere, kSwitch0 = 1000, kWindow0 = 2000, kIcon0 = 3000 };
    HMENU m = CreatePopupMenu();
    const std::vector<unsigned> named = NamedWorkspaces();
    const bool several = OpenWindows().size() > 1;
    const wchar_t* const here = Tr(L"here", L"здесь");
    if (ActiveWorkspace().unnamed) {
        AppendMenuW(m, MF_STRING | MF_CHECKED, kHere, (ActiveWorkspace().name + L"\t" + here).c_str());
        MenuSetIcon(m, kHere, L"\uE8A7");
    }
    for (size_t i = 0; i < named.size(); ++i) {
        const Workspace& w = *FindWorkspace(named[i]);
        const UINT item = kSwitch0 + (UINT)i;
        std::wstring text = w.name;
        const bool elsewhere = w.id != g_workspace && WorkspaceWindow(w.id);
        if (elsewhere) text += std::wstring(L"\t") + Tr(L"in another window", L"в другом окне");
        else if (several && w.id == g_workspace) text += std::wstring(L"\t") + here;
        else if (i < 9) text += L"\tCtrl+Alt+" + std::to_wstring(i + 1);
        AppendMenuW(m, MF_STRING | (w.id == g_workspace ? MF_CHECKED : 0), item, text.c_str());
        MenuSetIcon(m, item, WorkspaceIconGlyph(w.icon));
        if (!elsewhere && w.id != g_workspace) MenuSetSide(m, item, kWindow0 + (UINT)i, L"\uE8A7");     // in a window of its own
    }
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, kNew, Tr(L"New workspace\x2026", L"Новое пространство\x2026"));
    MenuSetIcon(m, kNew, L"");
    const Workspace& cur = ActiveWorkspace();
    if (!cur.privateOnly) AppendMenuW(m, MF_STRING, kRename, cur.unnamed ? Tr(L"Keep as a workspace\x2026", L"Сохранить как пространство\x2026")
                                                       : Tr(L"Rename\x2026", L"Переименовать\x2026"));
    MenuSetIcon(m, kRename, L"");
    HMENU icons = CreatePopupMenu();
    static const wchar_t* const kIconNames[kWorkspaceIconCount][2] = {
        { L"General", L"Общее" }, { L"Work", L"Работа" }, { L"Code", L"Код" }, { L"Games", L"Игры" },
        { L"Music", L"Музыка" }, { L"Shopping", L"Покупки" }, { L"Heart", L"Сердце" }, { L"Star", L"Звезда" },
        { L"Globe", L"Глобус" }, { L"Book", L"Книга" }, { L"Art", L"Творчество" }, { L"People", L"Люди" } };
    for (int k = 0; k < kWorkspaceIconCount; ++k) {
        AppendMenuW(icons, MF_STRING | (k == cur.icon ? MF_CHECKED : 0), kIcon0 + k, Tr(kIconNames[k][0], kIconNames[k][1]));
        MenuSetIcon(icons, kIcon0 + k, WorkspaceIconGlyph(k));
    }
    if (cur.unnamed) DestroyMenu(icons);
    else {
        AppendMenuW(m, MF_POPUP, (UINT_PTR)icons, Tr(L"Icon", L"Значок"));
        AppendMenuW(m, MF_STRING | (named.size() < 2 ? MF_GRAYED : 0), kDelete, Tr(L"Delete workspace", L"Удалить пространство"));
    }
    MenuSetIcon(m, kDelete, L"");
    const unsigned curId = cur.id;
    const int cmd = MenuTrack(m, TPM_LEFTALIGN | TPM_TOPALIGN, screen.x, screen.y, g_hWnd);
    DestroyMenu(m);
    const int n = (int)named.size();
    if (cmd >= (int)kSwitch0 && cmd < (int)kSwitch0 + n) WorkspaceSwitch(named[cmd - kSwitch0]);
    else if (cmd >= (int)kWindow0 && cmd < (int)kWindow0 + n) FullWindowOpenWorkspace(named[cmd - kWindow0]);
    else if (cmd == kNew) WorkspaceNew();
    else if (cmd == kRename) WorkspaceRename(curId);
    else if (cmd == kDelete) WorkspaceDelete(curId);
    else if (cmd >= (int)kIcon0 && cmd < (int)kIcon0 + kWorkspaceIconCount) WorkspaceSetIcon(curId, cmd - kIcon0);
}

void WorkspacesAppendTabMenu(HMENU menu, int tabIndex, UINT firstId) {
    const std::vector<unsigned> named = NamedWorkspaces();
    if (tabIndex < 0 || tabIndex >= (int)g_tabs.size() || named.size() < 2) return;
    const Tab& t = *g_tabs[tabIndex];
    if (t.privateTab) return;
    HMENU sub = CreatePopupMenu();
    for (size_t i = 0; i < named.size() && i < kWorkspaceTabMenuIds; ++i) {
        if (named[i] == t.workspace) continue;
        const Workspace& w = *FindWorkspace(named[i]);
        AppendMenuW(sub, MF_STRING, firstId + (UINT)i, w.name.c_str());
        MenuSetIcon(sub, firstId + (UINT)i, WorkspaceIconGlyph(w.icon));
    }
    AppendMenuW(menu, MF_POPUP, (UINT_PTR)sub, Tr(L"Move to workspace", L"Переместить в пространство"));
}

bool WorkspacesTabMenuCommand(UINT cmd, int tabIndex, UINT firstId) {
    if (cmd < firstId || cmd >= firstId + kWorkspaceTabMenuIds) return false;
    const std::vector<unsigned> named = NamedWorkspaces();
    const size_t i = cmd - firstId;
    if (i < named.size()) WorkspaceMoveTab(tabIndex, named[i]);
    return true;
}

// ---- session --------------------------------------------------------------------------------
std::string WorkspacesSessionLines(const std::vector<unsigned>& windows) {
    EnsureOne();
    std::string out;
    for (auto& w : g_workspaces) {
        if (w.unnamed && std::find(windows.begin(), windows.end(), w.id) == windows.end()) continue;
        std::string name = ToUtf8(w.name);
        for (auto& c : name) if (c == '\r' || c == '\n') c = ' ';
        out += "workspace " + std::to_string(w.id) + " " + (w.id == g_workspace ? "1" : "0") + " " +
               std::to_string(w.icon) + " " + name + "\n";
    }
    return out;
}

bool WorkspacesSessionParse(const char* value, Workspace* out, bool* active) {
    unsigned id = 0;
    int act = 0, icon = 0, used = 0;
    if (sscanf_s(value, "%u %d %d%n", &id, &act, &icon, &used) < 3 || !id) return false;
    out->id = id;
    out->icon = std::clamp(icon, 0, kWorkspaceIconCount - 1);
    std::string name = value + std::min((size_t)used, strlen(value));
    if (!name.empty() && name[0] == ' ') name.erase(0, 1);
    out->name = ToWide(name);
    if (active) *active = act != 0;
    return true;
}

void WorkspacesRestore(const std::vector<Workspace>& list, unsigned active) {
    if (list.empty()) { EnsureOne(); return; }
    // The tabs made so far went into the first workspace (the default one): they keep the ids
    // the session gave them, which the caller set.
    g_workspaces = list;
    for (auto& w : g_workspaces) { w.lastTab = 0; s_nextId = std::max(s_nextId, w.id + 1); }
    for (auto& w : g_workspaces) if (w.unnamed && w.name == L"-") w.name = FreeWindowName();     // (closed a moment before Lyra)
    g_workspace = FindWorkspace(active) ? active : g_workspaces.front().id;
    WorkspacesNormalize();
}

// The state of one window (ui/Windows.h).
LYRA_WINDOW_STATE(g_workspace);
