// Lyra — профили в интерфейсе: подменю «Профили», новый профиль, действия с профилем.
#include "ui/ProfilesUi.h"
#include "app/Profiles.h"
#include "browser/TabManager.h"
#include "core/Constants.h"
#include "core/Localization.h"
#include "core/StringUtils.h"
#include "ui/Dialogs.h"
#include "ui/MainWindow.h"
#include "ui/Menu.h"
#include "ui/Chrome.h"
#include "ui/settings/SettingsWindow.h"

namespace {
int s_profilesPage = -1;
// The toolbar draws the profile button every frame: the list is read once and again when it changes.
Profile s_current;
size_t s_count = 0;
bool s_cached = false;

void CacheProfiles() {
    s_current = ProfileCurrent();
    s_count = ProfilesCount();
    s_cached = true;
}

// The profiles (the current one checked), "New profile", "Manage profiles": ids base+10..., base+1, base+2.
void FillProfilesMenu(HMENU sub, UINT base) {
    const std::vector<Profile> list = ProfilesList();
    for (size_t i = 0; i < list.size() && i < 90; ++i) {
        std::wstring label = list[i].name;
        for (auto& c : label) if (c == L'&') c = L'+';
        AppendMenuW(sub, MF_STRING | (list[i].id == g_profileId ? MF_CHECKED : 0), base + 10 + (UINT)i, label.c_str());
    }
    AppendMenuW(sub, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(sub, MF_STRING, base + 1, Tr(L"New Profile\x2026", L"Новый профиль\x2026"));
    AppendMenuW(sub, MF_STRING, base + 2, Tr(L"Manage Profiles\x2026", L"Управление профилями\x2026"));
}
}

const Profile& ProfilesUiCurrent() {
    if (!s_cached) CacheProfiles();
    return s_current;
}

size_t ProfilesUiCount() {
    if (!s_cached) CacheProfiles();
    return s_count;
}

void SettingsSetProfilesPage(int index) { s_profilesPage = index; }

UINT ProfilesChangedMessage() {
    static const UINT msg = RegisterWindowMessageW(L"LyraProfilesChanged");
    return msg;
}

void ProfilesChangedHere() {
    const size_t before = s_cached ? s_count : 0;
    CacheProfiles();
    const bool other = (before > 1) != (s_count > 1);
    EachWindow([other] {
        if (other) RefreshLayout();   // the toolbar's profile button comes or goes
        InvalidateChrome();
        UpdateWindowTitle();
        ProfileTaskbarButtonCreated(g_hWnd);
    });
    SettingsRebuild();
}

void ProfilesTellOthers() {
    const UINT msg = ProfilesChangedMessage();
    EnumWindows([](HWND w, LPARAM l) -> BOOL {
        wchar_t cls[64];
        DWORD pid = 0;
        GetWindowThreadProcessId(w, &pid);
        if (pid != GetCurrentProcessId() && GetClassNameW(w, cls, 64) && wcscmp(cls, g_lyraWindowClass) == 0)
            PostMessageW(w, (UINT)l, 0, 0);
        return TRUE;
    }, (LPARAM)msg);
}

void OpenProfilesSettings() {
    ShowSettingsWindow();
    if (s_profilesPage >= 0) SettingsOpenPage(s_profilesPage);
}

void ProfileAddAsk() {
    PromptState st;
    st.message = Tr(L"Name of the new profile. It gets its own cookies, history, bookmarks, passwords, extensions and settings, and opens in a window of its own.",
                    L"Имя нового профиля. У него будут свои cookies, история, закладки, пароли, расширения и настройки, и он откроется в отдельном окне.");
    st.value = Tr(L"Profile ", L"Профиль ") + std::to_wstring(ProfilesCount() + 1);
    if (!PromptDialog(g_hWnd, Tr(L"New profile", L"Новый профиль"), st) || !st.ok) return;
    std::wstring name = TrimWs(st.value);
    if (name.empty()) return;
    if (name.size() > 40) name.resize(40);
    const std::wstring id = ProfileCreate(name);
    if (id.empty()) {
        MessageDialog(g_hWnd, Tr(L"The profile could not be made.", L"Не удалось создать профиль."), kAppName, MB_ICONWARNING);
        return;
    }
    ProfilesChangedHere();
    ProfilesTellOthers();
    ProfileOpen(id);
}

void ProfileActionsMenu(const std::wstring& id) {
    const Profile p = ProfileGet(id);
    const bool current = id == g_profileId;
    const bool open = current || ProfileFindWindow(id);
    enum { kOpen = 1, kShortcut, kDelete };
    HMENU m = CreatePopupMenu();
    if (!current) AppendMenuW(m, MF_STRING, kOpen, open ? Tr(L"Switch to Its Window", L"Перейти в его окно") : Tr(L"Open", L"Открыть"));
    AppendMenuW(m, MF_STRING, kShortcut, Tr(L"Desktop Shortcut", L"Ярлык на рабочем столе"));
    if (!id.empty()) {
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING | (open ? MF_GRAYED : 0), kDelete,
                    open ? Tr(L"Delete (close its window first)", L"Удалить (сначала закройте его окно)") : Tr(L"Delete\x2026", L"Удалить\x2026"));
    }
    POINT pt;
    GetCursorPos(&pt);
    HWND owner = GetForegroundWindow();
    const int cmd = MenuTrack(m, TPM_LEFTALIGN | TPM_TOPALIGN, pt.x, pt.y, owner ? owner : g_hWnd);
    DestroyMenu(m);
    if (cmd == kOpen) ProfileOpen(id);
    else if (cmd == kShortcut) {
        if (!ProfileCreateShortcut(id))
            MessageDialog(owner, Tr(L"The shortcut could not be made.", L"Не удалось создать ярлык."), kAppName, MB_ICONWARNING);
    } else if (cmd == kDelete) {
        const std::wstring q = Tr(L"Delete the profile \x201C", L"Удалить профиль «") + p.name +
            Tr(L"\x201D?\n\nIts cookies, history, bookmarks, passwords, extensions and settings are deleted for good.",
               L"»?\n\nЕго cookies, история, закладки, пароли, расширения и настройки будут удалены безвозвратно.");
        if (MessageDialog(owner, q.c_str(), Tr(L"Delete profile", L"Удаление профиля"), MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) return;
        if (!ProfileDelete(id)) {
            MessageDialog(owner, Tr(L"The profile could not be deleted. Close its window and try again.",
                                  L"Не удалось удалить профиль. Закройте его окно и попробуйте снова."), kAppName, MB_ICONWARNING);
            return;
        }
        ProfilesChangedHere();
        ProfilesTellOthers();
    }
}

void ProfilesMenuAppend(HMENU menu, UINT base) {
    HMENU sub = CreatePopupMenu();
    FillProfilesMenu(sub, base);
    const Profile cur = ProfileCurrent();
    const std::wstring title = ProfilesCount() > 1 ? Tr(L"Profile: ", L"Профиль: ") + cur.name : std::wstring(Tr(L"Profiles", L"Профили"));
    AppendMenuW(menu, MF_POPUP, (UINT_PTR)sub, title.c_str());
    MENUITEMINFOW mi = { sizeof(mi) };
    mi.fMask = MIIM_DATA;
    mi.dwItemData = (ULONG_PTR)L"\uE7EF";
    SetMenuItemInfoW(menu, GetMenuItemCount(menu) - 1, TRUE, &mi);
}

bool ProfilesMenuCommand(int cmd, UINT base) {
    if (cmd < (int)base || cmd >= (int)base + 100) return false;
    const int k = cmd - (int)base;
    if (k == 1) ProfileAddAsk();
    else if (k == 2) OpenProfilesSettings();
    else if (k >= 10) {
        const std::vector<Profile> list = ProfilesList();
        if (k - 10 < (int)list.size() && list[k - 10].id != g_profileId) ProfileOpen(list[k - 10].id);
    }
    return true;
}

void ProfilesButtonMenu(POINT pt) {
    const UINT base = 1000;
    HMENU m = CreatePopupMenu();
    FillProfilesMenu(m, base);
    const int cmd = MenuTrack(m, TPM_RIGHTALIGN | TPM_TOPALIGN, pt.x, pt.y, g_hWnd);
    DestroyMenu(m);
    if (cmd > 0) ProfilesMenuCommand(cmd, base);
}
