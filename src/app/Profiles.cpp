// Lyra — профили: список, папки, окна других профилей, кнопка на панели задач.
#include "app/Profiles.h"
#include "browser/WebApps.h"
#include "app/Log.h"
#include "core/Localization.h"
#include "core/Settings.h"
#include "core/StringUtils.h"

#include <bcrypt.h>
#include <propkey.h>
#include <propvarutil.h>
#include <shobjidl.h>

#pragma comment(lib, "propsys.lib")

std::wstring g_appDir;
std::wstring g_profileId;
const wchar_t* g_lyraWindowClass = L"LyraWindowClass";

namespace {

const wchar_t kMainSection[] = L"main";
const wchar_t kWindowProp[] = L"LyraProfile";       // a global atom: "LyraProfile:<id or main>"

std::wstring IniPath() { return g_appDir + L"\\profiles.ini"; }

// The INI functions write a new file in the ANSI code page, which loses Cyrillic names: start it as
// UTF-16 (with its byte order mark), which they then keep.
void EnsureIni() {
    const std::wstring path = IniPath();
    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) return;
    CreateDirectoryW(g_appDir.c_str(), nullptr);
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    static const BYTE bom[2] = { 0xFF, 0xFE };
    DWORD written = 0;
    WriteFile(f, bom, 2, &written, nullptr);
    CloseHandle(f);
}

bool ValidId(const std::wstring& id) {
    if (id.empty() || id.size() > 32) return false;
    for (wchar_t c : id)
        if (!((c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9'))) return false;
    return id != kMainSection;
}

std::wstring Section(const std::wstring& id) { return id.empty() ? std::wstring(kMainSection) : id; }

std::wstring ReadStr(const std::wstring& section, const wchar_t* key) {
    wchar_t buf[256] = {};
    GetPrivateProfileStringW(section.c_str(), key, L"", buf, 256, IniPath().c_str());
    return buf;
}

int ClampColor(int c) { return std::max(1, std::min(kAccentCount - 1, c)); }

Profile Read(const std::wstring& id) {
    Profile p;
    p.id = id;
    p.name = ReadStr(Section(id), L"Name");
    if (p.name.empty()) p.name = id.empty() ? Tr(L"Main", L"Основной") : id;
    p.color = ClampColor((int)GetPrivateProfileIntW(Section(id).c_str(), L"Color", id.empty() ? 1 : 2, IniPath().c_str()));
    return p;
}

std::wstring AtomText(const std::wstring& id) { return L"LyraProfile:" + Section(id); }

std::wstring ExePath() {
    wchar_t buf[MAX_PATH * 2] = {};
    GetModuleFileNameW(nullptr, buf, MAX_PATH * 2);
    return buf;
}

std::wstring AppUserModelId(const std::wstring& id) { return L"AfterColour.Lyra.Profile." + id; }

struct WindowScan { std::wstring want; bool any; HWND found; std::vector<HWND> all; };

BOOL CALLBACK ScanWindows(HWND w, LPARAM l) {
    auto* s = (WindowScan*)l;
    wchar_t cls[64];
    if (!GetClassNameW(w, cls, 64) || wcscmp(cls, g_lyraWindowClass) != 0) return TRUE;
    s->all.push_back(w);
    if (s->found) return TRUE;
    if (s->any || ProfileOfWindow(w) == s->want) s->found = w;
    return TRUE;
}

std::vector<HWND> LyraWindows() {
    WindowScan s{ L"", true, nullptr, {} };
    EnumWindows(ScanWindows, (LPARAM)&s);
    return s.all;
}

// The badge on the taskbar button: the profile's colour with its first letter.
HICON BadgeIcon(const Profile& p) {
    const int px = GetSystemMetrics(SM_CXSMICON);
    Bitmap bmp(px, px, PixelFormat32bppARGB);
    {
        UiGraphics g(&bmp);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        g.Clear(Color(0, 0, 0, 0));
        SolidBrush fill(ProfileColor(p));
        g.FillEllipse(&fill, 0.f, 0.f, (REAL)px - 1, (REAL)px - 1);
        std::wstring letter = p.name.empty() ? L"?" : p.name.substr(0, 1);
        CharUpperBuffW(letter.data(), (DWORD)letter.size());
        FontFamily ff(L"Segoe UI");
        Font font(&ff, px * 0.62f, FontStyleBold, UnitPixel);
        StringFormat sf;
        sf.SetAlignment(StringAlignmentCenter);
        sf.SetLineAlignment(StringAlignmentCenter);
        SolidBrush ink(Color(255, 255, 255, 255));
        g.DrawString(letter.c_str(), -1, &font, RectF(0, 0, (REAL)px, (REAL)px + 1), &sf, &ink);
    }
    HICON icon = nullptr;
    bmp.GetHICON(&icon);
    return icon;
}

}  // namespace

bool ProfileTakeArg(std::wstring& cmd, std::wstring& id) {
    id.clear();
    const std::wstring key = L"--profile=";
    const size_t at = cmd.find(key);
    if (at == std::wstring::npos || (at > 0 && cmd[at - 1] != L' ' && cmd[at - 1] != L'"')) return true;
    size_t end = cmd.find(L' ', at);
    if (end == std::wstring::npos) end = cmd.size();
    id = cmd.substr(at + key.size(), end - at - key.size());
    cmd.erase(at, end - at);
    while (!cmd.empty() && cmd.front() == L' ') cmd.erase(0, 1);
    while (!cmd.empty() && cmd.back() == L' ') cmd.pop_back();
    if (id == kMainSection) id.clear();
    return id.empty() || ValidId(id);
}

std::wstring ProfileDir(const std::wstring& id) {
    return id.empty() ? g_appDir : g_appDir + L"\\Profiles\\" + id;
}

bool ProfileExists(const std::wstring& id) {
    if (id.empty()) return true;
    if (!ValidId(id)) return false;
    wchar_t buf[8] = {};
    return GetPrivateProfileStringW(id.c_str(), L"Name", L"", buf, 8, IniPath().c_str()) > 0;
}

std::vector<Profile> ProfilesList() {
    std::vector<Profile> out{ Read(L"") };
    std::vector<wchar_t> names(8192);
    const DWORD n = GetPrivateProfileSectionNamesW(names.data(), (DWORD)names.size(), IniPath().c_str());
    for (const wchar_t* s = names.data(); s < names.data() + n && *s; s += wcslen(s) + 1)
        if (ValidId(s)) out.push_back(Read(s));
    return out;
}

size_t ProfilesCount() { return ProfilesList().size(); }
Profile ProfileCurrent() { return Read(g_profileId); }
Profile ProfileGet(const std::wstring& id) { return Read(id); }

Color ProfileColor(const Profile& p) {
    const AccentDef& a = kAccents[ClampColor(p.color)];
    return Color(255, a.r, a.g, a.b);
}

std::wstring ProfileCreate(const std::wstring& name) {
    EnsureIni();
    std::wstring id;
    for (int tries = 0; tries < 20; ++tries) {
        unsigned r = 0;
        BCryptGenRandom(nullptr, (PUCHAR)&r, sizeof(r), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
        wchar_t buf[16];
        swprintf(buf, 16, L"p%08x", r);
        if (!ProfileExists(buf)) { id = buf; break; }
    }
    if (id.empty()) return L"";
    CreateDirectoryW(g_appDir.c_str(), nullptr);
    CreateDirectoryW((g_appDir + L"\\Profiles").c_str(), nullptr);
    if (!CreateDirectoryW(ProfileDir(id).c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return L"";
    // The next colour round the palette, so profiles look different from the start.
    const int color = ClampColor(1 + (int)(ProfilesList().size() % (kAccentCount - 1)));
    WritePrivateProfileStringW(id.c_str(), L"Name", name.c_str(), IniPath().c_str());
    WritePrivateProfileStringW(id.c_str(), L"Color", std::to_wstring(color).c_str(), IniPath().c_str());
    // The new profile starts with this profile's settings (language, look, search engine...)
    // and skips the welcome page: those choices were made once already.
    const std::wstring settings = ProfileDir(id) + L"\\settings.ini";
    SaveSettings();
    SettingsFlush();   // the copy must hold what was just changed
    CopyFileW(g_settingsFile.c_str(), settings.c_str(), TRUE);
    WritePrivateProfileStringW(L"Browser", L"Onboarded", L"1", settings.c_str());
    Log("profiles: made %ls (%s)", id.c_str(), ToUtf8(name).c_str());
    return id;
}

void ProfileRename(const std::wstring& id, const std::wstring& name) {
    EnsureIni();
    if (name.empty() || (!id.empty() && !ProfileExists(id))) return;
    WritePrivateProfileStringW(Section(id).c_str(), L"Name", name.c_str(), IniPath().c_str());
}

void ProfileSetColor(const std::wstring& id, int color) {
    EnsureIni();
    if (!id.empty() && !ProfileExists(id)) return;
    WritePrivateProfileStringW(Section(id).c_str(), L"Color", std::to_wstring(ClampColor(color)).c_str(), IniPath().c_str());
}

bool ProfileDelete(const std::wstring& id) {
    if (!ValidId(id) || !ProfileExists(id) || id == g_profileId || ProfileFindWindow(id)) return false;
    WebAppsForgetProfile(id);
    const std::wstring dir = ProfileDir(id);
    std::wstring from = dir + L'\0';                   // double-null terminated
    SHFILEOPSTRUCTW op = {};
    op.wFunc = FO_DELETE;
    op.pFrom = from.c_str();
    op.fFlags = FOF_NO_UI;
    const int r = GetFileAttributesW(dir.c_str()) == INVALID_FILE_ATTRIBUTES ? 0 : SHFileOperationW(&op);
    if (r != 0) {
        Log("profiles: cannot delete %ls (%d)", dir.c_str(), r);
        return false;
    }
    WritePrivateProfileStringW(id.c_str(), nullptr, nullptr, IniPath().c_str());
    Log("profiles: deleted %ls", id.c_str());
    return true;
}

// ---- windows ------------------------------------------------------------------------------------
std::wstring ProfileOfWindow(HWND hwnd) {
    const ATOM a = (ATOM)(UINT_PTR)GetPropW(hwnd, kWindowProp);
    if (!a) return L"";                                 // a Lyra from before profiles: the main one
    wchar_t buf[64] = {};
    if (!GlobalGetAtomNameW(a, buf, 64)) return L"";
    std::wstring s = buf;
    const std::wstring prefix = L"LyraProfile:";
    if (s.compare(0, prefix.size(), prefix) != 0) return L"";
    s = s.substr(prefix.size());
    return s == kMainSection ? L"" : s;
}

void ProfileSetupWindow(HWND hwnd) {
    const ATOM a = GlobalAddAtomW(AtomText(g_profileId).c_str());
    if (a) SetPropW(hwnd, kWindowProp, (HANDLE)(UINT_PTR)a);
    if (g_profileId.empty()) return;                   // the main profile: Lyra's usual taskbar button
    IPropertyStore* store = nullptr;
    if (FAILED(SHGetPropertyStoreForWindow(hwnd, IID_PPV_ARGS(&store)))) return;
    const Profile p = ProfileCurrent();
    const std::wstring exe = ExePath();
    const std::wstring relaunch = L"\"" + exe + L"\" --profile=" + g_profileId;
    const std::wstring display = L"Lyra \x2014 " + p.name;
    const std::wstring icon = exe + L",0";
    PROPVARIANT v;
    // The relaunch properties must be set before the ID (the shell reads them when the ID changes).
    if (SUCCEEDED(InitPropVariantFromString(relaunch.c_str(), &v))) { store->SetValue(PKEY_AppUserModel_RelaunchCommand, v); PropVariantClear(&v); }
    if (SUCCEEDED(InitPropVariantFromString(display.c_str(), &v))) { store->SetValue(PKEY_AppUserModel_RelaunchDisplayNameResource, v); PropVariantClear(&v); }
    if (SUCCEEDED(InitPropVariantFromString(icon.c_str(), &v))) { store->SetValue(PKEY_AppUserModel_RelaunchIconResource, v); PropVariantClear(&v); }
    if (SUCCEEDED(InitPropVariantFromString(AppUserModelId(g_profileId).c_str(), &v))) { store->SetValue(PKEY_AppUserModel_ID, v); PropVariantClear(&v); }
    store->Release();
}

UINT ProfileTaskbarCreatedMessage() {
    static const UINT msg = RegisterWindowMessageW(L"TaskbarButtonCreated");
    return msg;
}

void ProfileTaskbarButtonCreated(HWND hwnd) {
    ITaskbarList3* tb = nullptr;
    if (FAILED(CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&tb)))) return;
    if (SUCCEEDED(tb->HrInit())) {
        if (ProfilesCount() > 1) {
            const Profile p = ProfileCurrent();
            HICON icon = BadgeIcon(p);
            tb->SetOverlayIcon(hwnd, icon, p.name.c_str());
            if (icon) DestroyIcon(icon);
        } else {
            tb->SetOverlayIcon(hwnd, nullptr, nullptr);
        }
    }
    tb->Release();
}

HWND ProfileFindWindow(const std::wstring& id) {
    WindowScan s{ id, false, nullptr, {} };
    EnumWindows(ScanWindows, (LPARAM)&s);
    return s.found;
}

HWND ProfileFindTopWindow() {
    WindowScan s{ L"", true, nullptr, {} };
    EnumWindows(ScanWindows, (LPARAM)&s);              // top to bottom: the first was used last
    return s.found;
}

int OtherLyraWindows() {
    int n = 0;
    const DWORD self = GetCurrentProcessId();
    for (HWND w : LyraWindows()) {
        DWORD pid = 0;
        GetWindowThreadProcessId(w, &pid);
        if (pid != self) ++n;
    }
    return n;
}

std::vector<std::wstring> OpenProfiles() {
    std::vector<std::wstring> ids;
    for (HWND w : LyraWindows()) {
        const std::wstring id = ProfileOfWindow(w);
        if (std::find(ids.begin(), ids.end(), id) == ids.end()) ids.push_back(id);
    }
    return ids;
}

void ProfileOpen(const std::wstring& id, const std::wstring& extraArgs) {
    if (HWND w = ProfileFindWindow(id)) {
        if (IsIconic(w)) ShowWindow(w, SW_RESTORE);
        SetForegroundWindow(w);
        return;
    }
    std::wstring cmd = L"\"" + ExePath() + L"\"";
    if (!id.empty()) cmd += L" --profile=" + id;
    if (!extraArgs.empty()) cmd += L" " + extraArgs;
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi = {};
    // CREATE_BREAKAWAY_FROM_JOB: not one of this Lyra's helper processes (closing it leaves the other).
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_BREAKAWAY_FROM_JOB, nullptr, nullptr, &si, &pi) &&
        !CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        Log("profiles: cannot start %ls (%lu)", cmd.c_str(), GetLastError());
        return;
    }
    AllowSetForegroundWindow(pi.dwProcessId);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}

bool ProfileCreateShortcut(const std::wstring& id) {
    PWSTR desktop = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &desktop))) return false;
    const Profile p = ProfileGet(id);
    std::wstring file = p.name;
    for (auto& c : file) if (wcschr(L"\\/:*?\"<>|", c)) c = L'_';
    const std::wstring lnk = std::wstring(desktop) + L"\\Lyra \x2014 " + file + L".lnk";
    CoTaskMemFree(desktop);
    IShellLinkW* link = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))) return false;
    const std::wstring exe = ExePath();
    link->SetPath(exe.c_str());
    link->SetArguments(id.empty() ? L"--profile=main" : (L"--profile=" + id).c_str());
    link->SetIconLocation(exe.c_str(), 0);
    link->SetDescription((L"Lyra \x2014 " + p.name).c_str());
    std::wstring dir = exe.substr(0, exe.find_last_of(L'\\'));
    link->SetWorkingDirectory(dir.c_str());
    if (!id.empty()) {                                 // the same taskbar button as the profile's window
        IPropertyStore* store = nullptr;
        if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&store)))) {
            PROPVARIANT v;
            if (SUCCEEDED(InitPropVariantFromString(AppUserModelId(id).c_str(), &v))) {
                store->SetValue(PKEY_AppUserModel_ID, v);
                store->Commit();
                PropVariantClear(&v);
            }
            store->Release();
        }
    }
    IPersistFile* pf = nullptr;
    bool ok = SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&pf))) && SUCCEEDED(pf->Save(lnk.c_str(), TRUE));
    if (pf) pf->Release();
    link->Release();
    Log("profiles: shortcut %s: %s", ToUtf8(lnk).c_str(), ok ? "made" : "failed");
    return ok;
}

std::wstring ProfileTitleSuffix() {
    if (g_profileId.empty() && ProfilesCount() < 2) return L"";
    return L" (" + ProfileCurrent().name + L")";
}

void OpenProfilesSettings();           // ui/ProfilesUi
void ProfilesChangedHere();

// LYRA_TEST_PROFILES (tests): "create:<name>", "delete:<id>", "rename:<id>:<name>" or "settings"
// (opens Settings > Profiles) at start; the results go to tabs.log.
void ProfilesTestHook() {
    wchar_t buf[256] = {};
    if (!GetEnvironmentVariableW(L"LYRA_TEST_PROFILES", buf, 256)) return;
    std::wstring v = buf;
    if (v.compare(0, 7, L"create:") == 0) {
        Log("profiles test: create -> %ls", ProfileCreate(v.substr(7)).c_str());
    } else if (v.compare(0, 7, L"delete:") == 0) {
        Log("profiles test: delete %ls -> %d", v.substr(7).c_str(), (int)ProfileDelete(v.substr(7)));
    } else if (v.compare(0, 7, L"rename:") == 0) {
        const size_t c = v.find(L':', 7);
        if (c != std::wstring::npos) ProfileRename(v.substr(7, c - 7) == L"main" ? L"" : v.substr(7, c - 7), v.substr(c + 1));
        Log("profiles test: renamed");
    } else if (v == L"settings") {
        OpenProfilesSettings();
    }
    ProfilesChangedHere();
    for (const Profile& p : ProfilesList())
        Log("profiles test: [%ls] %s color %d%s", p.id.c_str(), ToUtf8(p.name).c_str(), p.color, ProfileFindWindow(p.id) ? " open" : "");
}
