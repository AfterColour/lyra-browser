// Lyra - synchronization of bookmarks, open tabs, history and settings (see Sync.h).
#include "sync/Sync.h"
#include "ui/Windows.h"
#include "app/Log.h"
#include "browser/Bookmarks.h"
#include "browser/History.h"
#include "browser/Passwords.h"
#include "browser/Tab.h"
#include "browser/TabManager.h"
#include "core/Constants.h"
#include "core/Json.h"
#include "core/Localization.h"
#include "core/Settings.h"
#include "core/StringUtils.h"
#include "core/Url.h"
#include "sync/FolderDrive.h"
#include "sync/GoogleDrive.h"
#include "sync/SyncChoices.h"
#include "sync/SyncCrypto.h"
#include "sync/WebDav.h"
#include "ui/Chrome.h"
#include "ui/FullWindows.h"
#include "ui/MainWindow.h"
#include "ui/Menu.h"
#include "ui/Screenshot.h"
#include "ui/settings/SettingsWindow.h"
#include "ui/settings/SettingsPages.h"

#include <wincrypt.h>
#include <deque>
#include <memory>
#include <thread>
#pragma comment(lib, "crypt32.lib")

void (*g_syncChanged)() = nullptr;

namespace {

// While a step runs on the other thread these three belong to it: the main thread takes what it
// shows from s_now and the copies below, which Show() makes between two steps.
SyncCore s_core;
// The places, and the one in use. Like s_core they belong to the step that runs.
GoogleDrive s_google;
WebDavDrive s_dav;
FolderDrive s_folder;
SyncStatus::Place s_place = SyncStatus::None;
SyncDrive& Drive() { return s_place == SyncStatus::WebDav ? (SyncDrive&)s_dav : s_place == SyncStatus::Folder ? (SyncDrive&)s_folder : s_google; }
void LeavePlace(bool last) {
    if (s_place == SyncStatus::Google) s_google.SignOut(last);
    s_dav = WebDavDrive();
    s_folder = FolderDrive();
    s_place = SyncStatus::None;
}
SyncPairing s_pairing;

struct Step {
    std::function<SyncResult()> work;          // on the other thread
    std::function<void(SyncResult)> then;      // on the main thread
};
std::deque<std::unique_ptr<Step>> s_steps;
bool s_asked = false;                          // the user pressed Refresh: say it when there is no connection
bool s_running = false, s_held = false;       // held: the main thread is not done with the last step yet
bool s_on = false;                             // s_core.On(), for the main thread at any time

SyncStatus s_now;
std::vector<SyncPeer> s_peers;                 // names and tabs, no bookmarks
GoogleDrive::SignIn s_signIn;
unsigned long long s_signInTab = 0;
bool s_join = false, s_again = false;          // the sign-in is for joining / for a synchronization that is on
bool s_fresh = false;                          // the code of a new synchronization was not written down yet
bool s_pairs = false;                          // a code is shown
ULONGLONG s_nextRound = 0, s_lastRound = 0, s_nextPoll = 0, s_nextLook = 0;
ULONGLONG s_nextQuick = 0;                     // when to see whether there is something new
ULONGLONG s_awaitUntil = 0;                    // a device was just connected and has not put its file there yet
size_t s_awaitMore = 0;                        // than this many devices
long long s_okAt = 0;                          // Unix ms of the last round that went well
long long s_bookmarks = 0;                     // the version the last round had
std::string s_tabs;                            // the list the last round had
unsigned s_history = ~0u, s_removals = 0;      // the history the last round had
unsigned s_passwords = 0;                      // the passwords the last round had
SyncValues s_choices;                          // the settings the last round had
int s_failed = 0;                              // rounds in a row

const char kEntropy[] = "Lyra synchronization";
std::wstring File() { return g_settingsDir + L"\\sync.dat"; }

std::string Protect(const std::string& in, bool encrypt) {
    DATA_BLOB data = { (DWORD)in.size(), (BYTE*)in.data() }, more = { sizeof kEntropy, (BYTE*)kEntropy }, out = {};
    if (!(encrypt ? CryptProtectData(&data, L"Lyra", &more, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)
                  : CryptUnprotectData(&data, nullptr, &more, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out))) return std::string();
    std::string s((char*)out.pbData, out.cbData);
    SecureZeroMemory(out.pbData, out.cbData);
    LocalFree(out.pbData);
    return s;
}

void Save() {
    if (!s_core.On()) { DeleteFileW(File().c_str()); return; }
    const std::string sealed = Protect("{\"v\":1,\"place\":" + std::to_string((int)s_place) + ",\"google\":" + JsonQuote(s_google.refreshToken) + ",\"account\":" + JsonQuote(s_google.account) +
        ",\"url\":" + JsonQuote(s_dav.url) + ",\"user\":" + JsonQuote(s_dav.user) + ",\"password\":" + JsonQuote(s_dav.password) + ",\"folder\":" + JsonQuote(s_folder.path) +
        ",\"fresh\":" + (s_fresh ? "true" : "false") + ",\"core\":" + s_core.Save() + "}", true);
    const std::wstring path = File(), tmp = path + L".tmp";
    HANDLE f = sealed.empty() ? INVALID_HANDLE_VALUE : CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) { Log("sync: cannot save"); return; }
    DWORD n = 0;
    const BOOL ok = WriteFile(f, sealed.data(), (DWORD)sealed.size(), &n, nullptr) && FlushFileBuffers(f);
    CloseHandle(f);
    if (!ok || !MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) { DeleteFileW(tmp.c_str()); Log("sync: cannot save"); }
}

bool Load() {
    HANDLE f = CreateFileW(File().c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size = {};
    GetFileSizeEx(f, &size);
    std::string data((size_t)std::min<long long>(size.QuadPart, 64LL << 20), '\0');
    DWORD n = 0;
    ReadFile(f, data.data(), (DWORD)data.size(), &n, nullptr);
    CloseHandle(f);
    data.resize(n);
    JsonValue v;
    const std::string plain = Protect(data, false);
    const JsonValue* core = JsonParse(plain, v) ? v.get("core") : nullptr;
    if (!core || !s_core.Load(core->raw)) { Log("sync: the saved state cannot be read"); return false; }
    const JsonValue* place = v.get("place");
    s_place = place && place->n >= 1 && place->n <= 3 ? (SyncStatus::Place)(int)place->n : SyncStatus::Google;
    s_google.refreshToken = v.str("google");
    s_google.account = v.str("account");
    s_dav.url = v.str("url");
    s_dav.user = v.str("user");
    s_dav.password = v.str("password");
    s_folder.path = v.str("folder");
    s_fresh = v.flag("fresh");
    return true;
}

// ---- the other thread --------------------------------------------------------------------------
void Next() {
    if (s_running || s_held || s_steps.empty() || g_closing) return;
    s_running = true;
    std::thread([step = s_steps.front().get()] {
        const SyncResult r = step->work();
        PostMessageW(g_appWnd, WM_APP_SYNC, 0, (LPARAM)r);
    }).detach();
}

void Do(std::function<SyncResult()> work, std::function<void(SyncResult)> then, bool first = false) {
    auto step = std::make_unique<Step>(Step{ std::move(work), std::move(then) });
    if (first && !s_steps.empty()) s_steps.insert(s_steps.begin() + (s_running ? 1 : 0), std::move(step));
    else s_steps.push_back(std::move(step));
    Next();
}

// ---- what is shown -----------------------------------------------------------------------------
std::wstring Ago(long long ms) {
    const long long min = (NowUnixMs() - ms) / 60000;
    if (min < 1) return Tr(L"just now", L"только что");
    if (min < 60) return Fill(Tr(L"{n} min ago", L"{n} мин назад"), L"{n}", std::to_wstring(min));
    if (min < 48 * 60) return Fill(Tr(L"{n} h ago", L"{n} ч назад"), L"{n}", std::to_wstring(min / 60));
    return Fill(Tr(L"{n} days ago", L"{n} дн. назад"), L"{n}", std::to_wstring(min / 1440));
}

std::wstring TroubleOf(SyncResult r) {
    switch (r) {
    case SyncResult::Ok: return std::wstring();
    case SyncResult::Offline: return Tr(L"The storage cannot be reached. Lyra will try again.", L"Не удаётся связаться с хранилищем. Lyra попробует ещё раз.");
    case SyncResult::SignedOut: return s_now.place == SyncStatus::WebDav
        ? Tr(L"The server no longer accepts the app password.", L"Сервер больше не принимает пароль приложения.")
        : Tr(L"Google asks you to sign in again.", L"Google просит войти снова.");
    case SyncResult::Full: return Tr(L"The storage is full: free some space in it.", L"Хранилище заполнено: освободите в нём место.");
    case SyncResult::Removed: return Tr(L"This device was disconnected from another one. Its bookmarks stay here.", L"Это устройство отключили с другого. Закладки остались здесь.");
    case SyncResult::NothingThere: return s_now.place == SyncStatus::Folder
        ? Tr(L"There is no Lyra sync in this folder yet. If it is on on another computer, wait until the cloud program has brought the files here.",
             L"В этой папке ещё нет синхронизации Lyra. Если она включена на другом компьютере, подождите, пока программа облака принесёт сюда файлы.")
        : Tr(L"There is no Lyra sync in this storage yet. Turn it on, or choose another storage.",
             L"В этом хранилище ещё нет синхронизации Lyra. Включите её или выберите другое хранилище.");
    case SyncResult::WrongCode: return Tr(L"This code does not fit. Check the letters and digits.", L"Код не подходит. Проверьте буквы и цифры.");
    case SyncResult::OldCode: return Tr(L"This code is no longer valid: it changed when a device was disconnected. Take the new one from a connected device.",
                                        L"Этот код уже не действует: он сменился, когда отключили одно из устройств. Возьмите новый на подключённом устройстве.");
    default: return Tr(L"The storage answered with an error. Lyra will try again.", L"Хранилище ответило ошибкой. Lyra попробует ещё раз.");
    }
}

std::wstring TroubleOf(SyncPairing::Trouble t) {
    using T = SyncPairing::Trouble;
    switch (t) {
    case T::Expired: return Tr(L"The code is no longer valid. Show a new one.", L"Код больше не действует. Покажите новый.");
    case T::NobodyHasKey: return Tr(L"Sync is not on on either device. Turn it on on one of them first.", L"Синхронизация не включена ни на одном из устройств. Сначала включите её на одном.");
    case T::TwoKeys: return Tr(L"Sync is already on on both devices. To join them, turn it off on one.", L"Синхронизация уже включена на обоих устройствах. Чтобы объединить их, выключите её на одном.");
    default: return Tr(L"The device could not be connected. Try again.", L"Не удалось подключить устройство. Попробуйте ещё раз.");
    }
}

std::wstring TroubleOf(WebDavDrive::Trouble t) {
    using T = WebDavDrive::Trouble;
    switch (t) {
    case T::BadAddress: return Tr(L"Enter the address of the server, the login and the app password.", L"Введите адрес сервера, логин и пароль приложения.");
    case T::NotSecure: return Tr(L"The address has to begin with https://, or anybody on the way could read the password.",
                                 L"Адрес должен начинаться с https://, иначе пароль сможет прочитать любой по пути.");
    case T::Untrusted: return Tr(L"The certificate of this server is not trusted. Lyra does not send the password there.",
                                 L"Сертификату этого сервера нельзя доверять. Lyra не отправит туда пароль.");
    case T::NotWebDav: return Tr(L"The server answers, but not with WebDAV. Look up the WebDAV address in the settings of the cloud.",
                                 L"Сервер отвечает, но не по WebDAV. Посмотрите адрес WebDAV в настройках облака.");
    case T::WrongPassword: return Tr(L"The server does not accept this login and password. If the account has two-step sign-in, only an app password will do.",
                                     L"Сервер не принимает этот логин и пароль. Если в аккаунте включён двухэтапный вход, подойдёт только пароль приложения.");
    case T::NoFolder: return Tr(L"Lyra could not make its folder on the server. Is there space, and may this account write?",
                                L"Lyra не смогла создать на сервере свою папку. Есть ли там место и может ли этот аккаунт записывать файлы?");
    default: return Tr(L"The server does not answer. Check the address and the connection.", L"Сервер не отвечает. Проверьте адрес и подключение.");
    }
}

std::wstring ComputerName() {
    wchar_t name[64] = {};
    DWORD n = 64;
    GetComputerNameExW(ComputerNameDnsHostname, name, &n);
    return *name ? name : Tr(L"Computer", L"Компьютер");
}

void Tell() {
    SettingsRefresh();
    if (g_syncChanged) g_syncChanged();
}

// The copies for the settings page and the sidebar.
void Show() {
    if (s_running) { Tell(); return; }
    s_now.place = s_place;
    s_now.account = ToWide(s_place == SyncStatus::WebDav ? s_dav.Host() : s_place == SyncStatus::Folder ? s_folder.path : s_google.account);
    s_now.address = ToWide(s_dav.url);
    s_now.user = ToWide(s_dav.user);
    s_now.deviceName = ToWide(s_core.name);
    s_now.code = ToWide(s_core.Code());
    s_peers.clear();
    s_now.devices.clear();
    for (auto& [id, p] : s_core.peers) {
        SyncPeer copy;
        copy.id = p.id; copy.name = p.name; copy.kind = p.kind; copy.seen = p.seen; copy.tabs = p.tabs;
        s_peers.push_back(copy);
        s_now.devices.push_back({ p.id, ToWide(p.name), p.seen ? Fill(Tr(L"Seen {when}", L"В сети: {when}"), L"{when}", Ago(p.seen)) : std::wstring(), p.kind == "phone" });
    }
    if (s_pairs) {
        using P = SyncPairing::Step;
        s_now.qr = s_pairing.Qr();
        s_now.otherName = ToWide(s_pairing.otherName);
        s_now.number = s_pairing.number;
        s_now.phase = s_pairing.step == P::Confirm ? SyncStatus::Confirm : s_pairing.step == P::Approve ? SyncStatus::Approve : SyncStatus::ShowQr;
    }
    Tell();
}

void Phase(SyncStatus::Phase p) { s_now.phase = p; s_now.busy = false; Show(); }
void Busy() { s_now.busy = true; s_now.trouble.clear(); Tell(); }

// ---- a round -----------------------------------------------------------------------------------
bool Web(const std::wstring& url) { return url.compare(0, 7, L"http://") == 0 || url.compare(0, 8, L"https://") == 0; }

std::vector<SyncedTab> OpenTabs() {
    std::vector<SyncedTab> out;
    if (!g_prefs.syncTabs) return out;
    for (Tab* t : AllTabs()) {
        if (t->state != TabState::Live || t->privateTab || out.size() >= 500) continue;
        const std::wstring& url = t->lazyPending ? t->lazyUrl : t->pageUrl;
        if (Web(url) && url.size() < 4000) out.push_back({ ToUtf8(t->title.substr(0, 300)), ToUtf8(url) });
    }
    return out;
}

std::string TabsMark() {
    std::string s;
    for (auto& t : OpenTabs()) s += t.url + "\n" + t.title + "\n";
    return s;
}

void MergeBookmarks() {
    std::vector<SyncItem> items;
    std::map<long long, const Bookmark*> old;
    const std::vector<Bookmark> all = BookmarksAll();
    bool others = false;
    for (const auto& [id, p] : s_core.peers) others = others || !p.bookmarks.empty();
    if (!s_core.state.joined && others && BookmarksUntouched()) {
        // The sites every new Lyra begins with are not something to bring along.
    } else {
        for (const Bookmark& b : all) {
            if (b.id == kFavoritesFolder || b.id == kBookmarksFolder) continue;
            items.push_back({ b.id, b.parent, b.folder, ToUtf8(b.title), ToUtf8(b.url), b.added });
            old[b.id] = &b;
        }
    }
    // The file with the bookmarks was lost: that is not the same as removing them all.
    if (s_core.state.joined && BookmarksWereMissing()) { Log("sync: the bookmarks are taken from the drive"); s_core.state.joined = false; }
    long long next = BookmarksNextId();
    const bool changed = s_core.Merge(items, next, NowUnixMs()) || items.size() + 2 != all.size();
    if (changed) {
        std::vector<Bookmark> now;
        for (const SyncItem& i : items) {
            Bookmark b;
            b.id = i.id; b.parent = i.parent; b.folder = i.folder; b.title = ToWide(i.name); b.url = ToWide(i.url);
            b.added = i.added ? i.added : NowUnixMs();
            now.push_back(b);
        }
        BookmarksReplace(now);
        Log("sync: %zu bookmarks after the merge", now.size());
    }
    // First the bookmarks, then what is known of them: the other way round, a Lyra ended in
    // between would take bookmarks that are not in its file yet for removed ones.
    BookmarksFlush();
    s_bookmarks = g_bookmarksVersion;
}

// Not while this computer is to keep none of it.
bool SharesHistory() { return g_prefs.syncHistory && g_prefs.recordHistory && !g_prefs.clearExitHistory; }

void MergeHistory() {
    HistoryTrackRemovals(SharesHistory());
    s_removals = HistoryRemovals();
    if (!SharesHistory() || (s_history == HistoryVersion() && !s_core.HistoryWaits())) return;
    SyncHistory h = HistoryForSync();
    if (s_core.MergeHistory(h, NowUnixMs())) {
        HistoryFromSync(h);
        Log("sync: %zu pages in the history after the merge", h.pages.size());
    }
    // First the history, then which files of the others it has: as with the bookmarks.
    HistorySave();
    s_history = s_core.PlanHistory(h, NowUnixMs()) ? HistoryVersion() : ~0u;
}

void MergeSettings() {
    if (!g_prefs.syncSettings) return;
    const SyncValues set = s_core.MergeSettings(SyncChoicesNow(), SyncChoicesUsual(), NowUnixMs());
    if (!set.empty()) SyncChoicesApply(set);
    s_choices = SyncChoicesNow();
    SyncSettingsSet(s_core.settings, s_choices);
}

// Not while another password manager is chosen: Lyra neither saves nor fills in then.
bool SharesPasswords() { return g_prefs.syncPasswords && g_prefs.savePasswords; }

void MergePasswords() {
    s_passwords = PasswordsVersion();
    if (!SharesPasswords()) return;
    SyncLogins* l = PasswordsForSync();
    if (!l) { Log("sync: the passwords cannot be read now, they wait"); return; }
    // First the passwords, then what the others are told: as with the bookmarks.
    if (!s_core.MergePasswords(*l, NowUnixMs())) return;
    if (PasswordsKeep()) { Log("sync: %zu passwords after the merge", l->list.size()); SettingsRefresh(); }
    else { s_core.KeepPasswords(); Log("sync: the passwords cannot be saved"); }
}

bool s_last = false;                            // it was the only device (the thread of the drive)

void GiveUp(bool first = false) {               // not part of it any more
    Do([] { s_core.Forget(); LeavePlace(std::exchange(s_last, false)); return SyncResult::Ok; }, [](SyncResult) {
        s_on = s_fresh = false;
        HistoryTrackRemovals(false);
        PasswordsForgetSync();
        g_prefs.syncPasswords = false;          // the next time it is asked again
        SaveSettings();
        s_okAt = 0;
        s_lastRound = 0;
        Save();
        Phase(SyncStatus::Off);
    }, first);
}

void Ended(SyncResult r) {
    if (const long long base = std::exchange(s_core.historyBase, 0)) HistorySetPublished(base);
    if (r != SyncResult::Ok) s_history = ~0u;
    s_now.busy = false;
    s_lastRound = GetTickCount64();
    if (r == SyncResult::Removed) {
        Log("sync: removed by another device");
        s_now.trouble = TroubleOf(r);
        GiveUp(true);
        ShowToast(TroubleOf(r));
        return;
    }
    s_failed = r == SyncResult::Ok ? 0 : s_failed + 1;
    s_now.needsSignIn = r == SyncResult::SignedOut;
    s_now.trouble = r == SyncResult::Offline && s_failed < 3 && !s_asked ? std::wstring() : TroubleOf(r);     // one lost packet is no news
    s_asked = false;
    if (r == SyncResult::Ok) s_okAt = NowUnixMs();
    else Log("sync: the round failed (%d)", (int)r);
    s_nextRound = s_lastRound + (r == SyncResult::Ok ? 5 * 60000ULL : std::min(30000ULL << std::min(s_failed, 6), 30 * 60000ULL));
    Save();
    Show();
    if (s_now.devices.size() > s_awaitMore || s_lastRound > s_awaitUntil) s_awaitUntil = 0;
    else if (r == SyncResult::Ok) s_nextRound = s_lastRound + 8000;
}

void Round() {
    if (!s_on || s_now.needsSignIn) return;
    s_nextRound = ~0ULL;                        // none until this one has ended
    Do([history = SharesHistory(), settings = g_prefs.syncSettings, passwords = SharesPasswords()] {
        s_core.shareHistory = history;
        s_core.shareSettings = settings;
        s_core.sharePasswords = passwords;
        return s_core.Fetch(Drive(), NowUnixMs());
    }, [](SyncResult r) {
        for (const SyncSent& page : std::exchange(s_core.received, {})) {
            const std::wstring url = ToWide(page.url);
            if (!Web(url)) continue;            // another device, but still: web pages only
            WindowScope scope(FullWindowFor(false));
            OpenInNewTab(url, true, false);
            ShowToast(Fill(Fill(Tr(L"From {device}: {page}", L"С устройства «{device}»: {page}"), L"{device}", ToWide(page.from)), L"{page}", ToWide(page.title.empty() ? page.url : page.title)));
        }
        if (r != SyncResult::Ok) { Ended(r); return; }
        if (g_prefs.syncBookmarks) MergeBookmarks();
        MergeHistory();
        MergeSettings();
        MergePasswords();
        Save();
        s_tabs = TabsMark();
        Do([tabs = OpenTabs()] { return s_core.Push(Drive(), tabs, NowUnixMs()); }, Ended, true);
    });
}

void Started() {                                // it is on now
    s_on = true;
    HistoryTrackRemovals(false);                // what was removed before does not concern the others
    PasswordsForgetSync();
    s_history = ~0u;
    s_now.needsSignIn = false;
    s_now.trouble.clear();
    s_failed = 0;
    Save();
    Phase(s_fresh ? SyncStatus::NewCode : SyncStatus::On);
    Round();
}

// ---- turning on --------------------------------------------------------------------------------
void Create() {
    Do([] { return s_core.Create(Drive()); }, [](SyncResult r) {
        if (r == SyncResult::Ok) { s_fresh = true; Started(); return; }
        if (r != SyncResult::AlreadyThere) s_now.trouble = TroubleOf(r);
        Phase(r == SyncResult::AlreadyThere ? SyncStatus::Choose : SyncStatus::Off);
    });
}

void Join(const std::string& secret) {
    Do([secret] { return s_core.Join(Drive(), secret); }, [](SyncResult r) {
        if (r == SyncResult::Ok) { s_fresh = false; Started(); return; }
        s_now.trouble = TroubleOf(r);
        Phase(SyncStatus::Choose);
    });
}

// Signed in: is there something on the drive?
void Look() {
    Do([] {
        std::vector<SyncFile> files;
        const SyncResult r = Drive().List(files);
        if (r != SyncResult::Ok) return r;
        return std::any_of(files.begin(), files.end(), [](auto& f) { return f.name.compare(0, 4, "dev-") == 0; }) ? SyncResult::AlreadyThere : SyncResult::NothingThere;
    }, [](SyncResult r) {
        if (r == SyncResult::NothingThere && !s_join) { Create(); return; }
        if (r != SyncResult::AlreadyThere) s_now.trouble = TroubleOf(r);
        Phase(r == SyncResult::AlreadyThere ? SyncStatus::Choose : SyncStatus::Off);
    });
}

void OpenSignIn() {
    s_signIn = GoogleDrive::BeginSignIn();
    WindowScope scope(FullWindowFor(false));
    if (Tab* t = OpenInNewTab(ToWide(s_signIn.url), false, false)) s_signInTab = t->id;
    if (g_hWnd) SetForegroundWindow(g_hWnd);
}

void EndPairing() {
    if (!s_pairs) return;
    s_pairs = false;
    Do([] { s_pairing.End(Drive()); s_pairing = SyncPairing(); return SyncResult::Ok; }, [](SyncResult) { Show(); });
}

void PairingMoved(SyncResult) {
    if (!s_pairs) return;
    using P = SyncPairing::Step;
    if (s_pairing.step == P::Failed) {
        s_now.trouble = TroubleOf(s_pairing.trouble);
        s_now.phase = s_core.On() ? SyncStatus::On : SyncStatus::Choose;
        EndPairing();
    } else if (s_pairing.step == P::Done) {
        const std::string secret = s_pairing.newSecret;
        s_now.phase = s_core.On() ? SyncStatus::On : SyncStatus::Choose;
        if (!secret.empty()) { s_now.busy = true; Join(secret); }
        else {
            ShowToast(Fill(Tr(L"{device} is connected", L"Устройство «{device}» подключено"), L"{device}", ToWide(s_pairing.otherName)));
            s_nextRound = GetTickCount64() + 8000;            // most have put their file there by then
            s_awaitUntil = GetTickCount64() + 2 * 60000;
            s_awaitMore = s_now.devices.size();
        }
        EndPairing();
    } else {
        s_nextPoll = GetTickCount64() + 2000;
    }
    Show();
}

} // namespace

// ---- public ------------------------------------------------------------------------------------
bool SyncGoogleOffered() { return GoogleDrive::Available(); }
bool SyncOn() { return s_on; }

const SyncStatus& SyncNow() {
    if (!s_running) s_now.text = s_okAt ? Fill(Tr(L"Updated {when}", L"Обновлено {when}"), L"{when}", Ago(s_okAt)) : std::wstring();
    return s_now;
}

void SyncInit() {
    const bool on = Load();
    if (s_core.name.empty()) s_core.name = ToUtf8(ComputerName());
    s_core.kind = "pc";
    if (!on) return;
    s_on = true;
    HistoryTrackRemovals(SharesHistory());
    if (!SharesPasswords()) PasswordsForgetSync();
    Log("sync: on, %zu other devices", s_core.peers.size());
    s_nextRound = GetTickCount64() + 4000;             // the pages of the start come first
    Phase(s_fresh ? SyncStatus::NewCode : SyncStatus::On);
}

void SyncStepDone(LPARAM lp) {
    if (s_steps.empty()) return;
    std::unique_ptr<Step> step = std::move(s_steps.front());
    s_steps.pop_front();
    s_running = false;
    if (g_closing) return;
    s_held = true;                      // what it starts begins after it, not in the middle
    if (s_on && (SyncResult)lp == SyncResult::SignedOut) s_now.needsSignIn = true;     // whatever it was that found out
    step->then((SyncResult)lp);
    s_held = false;
    Next();
}

// Nobody tells Lyra when another device writes something. While the user is at Lyra it looks often, so that a bookmark
// or a password made on the phone is there soon; a look is one small request, and a round follows only if there is news.
static const ULONGLONG kQuickMs = 20000;

static bool UserIsHere() {
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    LASTINPUTINFO input = { sizeof input };
    return pid == GetCurrentProcessId() && GetLastInputInfo(&input) && GetTickCount() - input.dwTime < 10 * 60000;
}

static void QuickLook() {
    s_nextQuick = ~0ULL;
    auto news = std::make_shared<bool>(false);
    Do([news] { return s_core.Look(Drive(), *news); }, [news](SyncResult r) {
        const ULONGLONG now = GetTickCount64();
        s_nextQuick = now + (r == SyncResult::Ok && !s_now.devices.empty() ? kQuickMs : 3 * kQuickMs);
        if (!s_on) return;
        if (r == SyncResult::SignedOut) { Ended(r); return; }       // no use to try again: the user hears of it
        if (r != SyncResult::Ok) return;                             // the next round tells, if it lasts
        if (!*news) s_okAt = NowUnixMs();
        else if (s_nextRound != ~0ULL) s_nextRound = now;
    });
}

void SyncTick() {
    const ULONGLONG now = GetTickCount64();
    if (s_pairs && now >= s_nextPoll) {
        s_nextPoll = ~0ULL;
        Do([] { return s_pairing.Poll(Drive(), NowUnixMs()); }, PairingMoved);
    }
    if (!s_on || now < s_nextLook || s_nextRound == ~0ULL) return;
    s_nextLook = now + 2000;
    // A changed bookmark goes out a moment later, the tabs not more often than once a minute.
    if (g_prefs.syncBookmarks && s_bookmarks != g_bookmarksVersion && s_lastRound) { s_bookmarks = g_bookmarksVersion; s_nextRound = std::min(s_nextRound, now + 4000); }
    if (s_lastRound && SharesHistory() && s_removals != HistoryRemovals()) { s_removals = HistoryRemovals(); s_nextRound = std::min(s_nextRound, now + 4000); }
    if (s_lastRound && SharesPasswords() && s_passwords != PasswordsVersion()) { s_passwords = PasswordsVersion(); s_nextRound = std::min(s_nextRound, now + 4000); }
    if (s_lastRound && g_prefs.syncSettings && s_nextRound > now + 4000 && now - s_lastRound > 5000)
        if (SyncValues choices = SyncChoicesNow(); choices != s_choices) { s_choices.swap(choices); s_nextRound = now + 4000; }
    if (s_lastRound && now - s_lastRound > 60000 && s_nextRound > now + 4000) {
        std::string tabs = TabsMark();
        if (tabs != s_tabs) { s_tabs.swap(tabs); s_nextRound = now + 4000; }
    }
    if (now >= s_nextRound) Round();
    else if (s_lastRound && !s_failed && !s_now.needsSignIn && s_nextRound > now + 4000 &&
        now >= s_nextQuick && now - s_lastRound >= kQuickMs && UserIsHere()) QuickLook();
}

void SyncWindowActivated() {
    const ULONGLONG now = GetTickCount64();
    if (s_nextRound != ~0ULL && s_lastRound && now - s_lastRound > 60000 && s_nextRound > now) s_nextRound = now;
}

bool SyncTakesNavigation(const std::wstring& url) {
    if (s_signIn.redirect.empty() || !GoogleDrive::IsAnswer(s_signIn, ToUtf8(url))) return false;
    const GoogleDrive::SignIn sign = std::exchange(s_signIn, {});
    const std::string answer = ToUtf8(url);
    PostMessageW(g_hWnd, WM_APP_CLOSE_TAB, (WPARAM)std::exchange(s_signInTab, 0), 0);
    Busy();
    Do([sign, answer] { return s_google.FinishSignIn(sign, answer); }, [before = s_now.account](SyncResult r) {
        OpenSyncSettings();
        if (s_again) {
            s_again = false;
            s_now.needsSignIn = r != SyncResult::Ok;
            if (r != SyncResult::Ok) s_now.trouble = TroubleOf(r);
            else if (!before.empty() && ToWide(s_google.account) != before) {
                // The files are on the other drive; a new set here would look like everything is gone.
                s_now.trouble = Fill(Tr(L"This is another Google account. Sign in as {account}.", L"Это другой аккаунт Google. Войдите как {account}."), L"{account}", before);
                s_now.needsSignIn = true;
                s_google.account = ToUtf8(before);
            } else Save();
            Phase(SyncStatus::On);
            Round();
        } else if (r == SyncResult::Ok) {
            Look();
        } else {
            s_now.trouble = r == SyncResult::SignedOut ? Tr(L"Lyra was not allowed to keep its files on the drive.", L"Lyra не получила разрешения хранить свои файлы на Диске.") : TroubleOf(r);
            Phase(SyncStatus::Off);
        }
    });
    return true;
}

void SyncTurnOn(bool join) {
    s_join = join;
    s_again = false;
    s_now.trouble.clear();
    Phase(SyncStatus::Places);
}

void SyncUseGoogle() {
    s_now.trouble.clear();
    Do([] { s_place = SyncStatus::Google; return SyncResult::Ok; }, [](SyncResult) { Phase(SyncStatus::SigningIn); OpenSignIn(); });
}

void SyncUseServer() { s_now.trouble.clear(); Phase(SyncStatus::Server); }

void SyncConnectServer(const std::wstring& address, const std::wstring& user, const std::wstring& password) {
    if (s_now.busy) return;
    Busy();
    auto trouble = std::make_shared<WebDavDrive::Trouble>();
    Do([=, address = ToUtf8(address), user = ToUtf8(user), password = ToUtf8(password)] {
        *trouble = s_dav.Connect(address, user, password);
        if (*trouble != WebDavDrive::Trouble::None) return SyncResult::Failed;
        s_place = SyncStatus::WebDav;
        return SyncResult::Ok;
    }, [trouble](SyncResult r) {
        if (r != SyncResult::Ok) { s_now.trouble = TroubleOf(*trouble); Phase(SyncStatus::Server); return; }
        if (!s_on) { Show(); Look(); return; }
        s_again = s_now.needsSignIn = false;
        Save();
        Phase(SyncStatus::On);
        Round();
    });
}

void SyncUseFolder(const std::wstring& path) {
    Busy();
    Do([path = ToUtf8(path)] {
        if (!s_folder.Open(path)) return SyncResult::Failed;
        s_place = SyncStatus::Folder;
        return SyncResult::Ok;
    }, [](SyncResult r) {
        if (r == SyncResult::Ok) { Show(); Look(); return; }
        s_now.trouble = Tr(L"Lyra cannot write to this folder. Choose another one.", L"Lyra не может записывать в эту папку. Выберите другую.");
        Phase(SyncStatus::Places);
    });
}

void SyncSignInAgain() {
    s_again = true;
    if (s_now.place == SyncStatus::WebDav) SyncUseServer(); else OpenSignIn();
}

void SyncCancel() {
    s_signIn = {};
    s_again = false;
    s_now.trouble.clear();
    EndPairing();
    if (s_on) { Phase(SyncStatus::On); return; }
    // From the QR code back to the ways to connect, from those out of the account.
    if (s_now.phase == SyncStatus::ShowQr || s_now.phase == SyncStatus::Confirm || s_now.phase == SyncStatus::Approve) { Phase(SyncStatus::Choose); return; }
    s_now.busy = false;
    s_now.phase = s_now.phase == SyncStatus::Server || s_now.phase == SyncStatus::SigningIn ? SyncStatus::Places : SyncStatus::Off;
    Do([] { LeavePlace(false); return SyncResult::Ok; }, [](SyncResult) { Show(); });
    Tell();
}

void SyncStartAnew() {
    Busy();
    Do([] { return s_core.Leave(Drive(), true); }, [](SyncResult r) {
        if (r == SyncResult::Ok) { Create(); return; }
        s_now.trouble = TroubleOf(r);
        Phase(SyncStatus::Choose);
    });
}

void SyncJoinByCode(const std::wstring& code) {
    std::string secret;
    if (!SyncSecretOf(ToUtf8(code), secret)) { s_now.trouble = TroubleOf(SyncResult::WrongCode); Tell(); return; }
    Busy();
    Join(secret);
}

void SyncShowQr() {
    Busy();
    Do([] { return s_pairing.Show(Drive(), s_core, NowUnixMs(), s_place == SyncStatus::WebDav ? "w" + s_dav.url + "\n" + s_dav.user : "g"); }, [](SyncResult r) {
        s_now.busy = false;
        s_pairs = r == SyncResult::Ok;
        s_nextPoll = GetTickCount64() + 2000;
        if (!s_pairs) s_now.trouble = TroubleOf(r);
        Show();
    });
}

void SyncAnswer(bool yes) {
    if (!yes) { SyncCancel(); return; }
    Busy();
    Do([] { return s_pairing.Allow(Drive()); }, [](SyncResult r) {
        s_now.busy = false;
        if (r != SyncResult::Ok) s_now.trouble = TroubleOf(r);
        PairingMoved(r);
    });
}

void SyncCodeSaved() {
    s_fresh = false;
    Do([] { return SyncResult::Ok; }, [](SyncResult) { Save(); Phase(SyncStatus::On); });
}

void SyncRefresh() { Busy(); s_asked = true; s_now.needsSignIn = false; if (s_nextRound != ~0ULL) Round(); }

void SyncRename(const std::wstring& name) {
    const std::string n = SyncClean(ToUtf8(name.substr(0, 40)));
    if (n.empty()) { Tell(); return; }
    Do([n] { s_core.name = n; return SyncResult::Ok; }, [](SyncResult) { Show(); if (s_on) { Save(); if (s_nextRound != ~0ULL) Round(); } });
}

void SyncRemoveDevice(const std::string& id) {
    Busy();
    Do([id] { return s_core.RemoveDevice(Drive(), id, NowUnixMs()); }, [id](SyncResult r) {
        s_now.busy = false;
        Save();                                        // the new key, whatever else happened
        if (s_core.peers.count(id)) { s_now.trouble = TroubleOf(r); Show(); return; }
        s_fresh = true;                                // there is a new code to write down
        Save();
        Phase(SyncStatus::NewCode);
        Round();
    });
}

void SyncTurnOff(bool everything) {
    EndPairing();
    Busy();
    Do([everything] { return s_core.Leave(Drive(), everything, &s_last); }, [everything](SyncResult r) {
        // Without a connection it can still be turned off here; what is on the drive stays then.
        if (r != SyncResult::Ok && everything) { s_now.trouble = TroubleOf(r); Phase(SyncStatus::On); return; }
        GiveUp(true);
    });
}

void SyncSwitched() {
    if (SyncOn()) HistoryTrackRemovals(SharesHistory());
    if (!SharesPasswords()) PasswordsForgetSync();
    s_history = ~0u;
    if (s_nextRound != ~0ULL && SyncOn()) s_nextRound = GetTickCount64() + 1500;
}

// ---- pages for another device ------------------------------------------------------------------
void SyncSend(const std::string& device, const std::wstring& url, const std::wstring& title) {
    std::wstring name;
    for (auto& d : s_now.devices) if (d.id == device) name = d.name;
    if (name.empty() || !Web(url)) return;
    Do([device, page = SyncedTab{ ToUtf8(title), ToUtf8(url) }] { return s_core.Send(Drive(), device, page); }, [name](SyncResult r) {
        ShowToast(r == SyncResult::Ok ? Fill(Tr(L"Sent to {device}", L"Отправлено на устройство «{device}»"), L"{device}", name) : TroubleOf(r));
    });
}

bool SyncAppendSendMenu(HMENU menu, UINT base, const std::wstring& url) {
    if (!SyncOn() || s_now.devices.empty() || !Web(url)) return false;
    HMENU sub = CreatePopupMenu();
    for (UINT i = 0; i < s_now.devices.size() && i < kSyncMenuMax; ++i) {
        std::wstring name = s_now.devices[i].name;
        for (size_t p = 0; (p = name.find(L'&', p)) != std::wstring::npos; p += 2) name.insert(p, 1, L'&');
        AppendMenuW(sub, MF_STRING, base + i, name.c_str());
        MenuSetIcon(sub, base + i, s_now.devices[i].phone ? L"\uE8EA" : L"\uE7F4");
    }
    AppendMenuW(menu, MF_POPUP, (UINT_PTR)sub, Tr(L"Send to Device", L"Отправить на устройство"));
    MENUITEMINFOW mi = { sizeof(mi) };
    mi.fMask = MIIM_DATA;
    mi.dwItemData = (ULONG_PTR)L"\uE724";
    SetMenuItemInfoW(menu, GetMenuItemCount(menu) - 1, TRUE, &mi);
    return true;
}

bool SyncSendMenuChosen(UINT id, UINT base, const std::wstring& url, const std::wstring& title) {
    if (id < base || id >= base + kSyncMenuMax) return false;
    if (id - base < s_now.devices.size()) SyncSend(s_now.devices[id - base].id, url, title);
    return true;
}

std::wstring SyncDeviceName(const std::string& start) {
    if (start.size() < 8) return std::wstring();
    for (auto& d : s_now.devices) if (d.id.compare(0, start.size(), start) == 0) return d.name;
    return std::wstring();
}

std::string SyncDevicesJson() {
    std::string j = "[";
    for (auto& p : s_peers) {
        j += (j.size() > 1 ? ",{\"n\":" : "{\"n\":") + JsonQuote(p.name) + ",\"k\":" + JsonQuote(p.kind) + ",\"s\":" + JsonQuote(ToUtf8(p.seen ? Ago(p.seen) : L"")) + ",\"tabs\":[";
        for (size_t i = 0; i < p.tabs.size(); ++i) {
            if (!Web(ToWide(p.tabs[i].url))) continue;
            j += (j.back() == '[' ? "{\"t\":" : ",{\"t\":") + JsonQuote(p.tabs[i].title) + ",\"u\":" + JsonQuote(p.tabs[i].url) + "}";
        }
        j += "]}";
    }
    return j + "]";
}
