// Lyra — импорт истории из Chrome, Edge, Яндекс Браузера, Brave, Opera, Vivaldi и Firefox.
//
// Every one of them keeps its history in an SQLite file: Chromium browsers in "History" (table
// urls), Firefox in "places.sqlite" (table moz_places). The browser may be open and holding the
// file, so it is copied (with its journal) into a temporary folder and read from there. SQLite
// comes from sqlite3.dll, which WebKit ships next to Lyra; it is loaded when needed.
#include "browser/HistoryImport.h"
#include "app/Log.h"
#include "browser/History.h"
#include "core/StringUtils.h"

namespace {

struct Source { const wchar_t* key; const wchar_t* name; int base; const wchar_t* path; };
// base: 0 = %LOCALAPPDATA%, 1 = %APPDATA%. Firefox finds its profile in profiles.ini.
const Source kSources[] = {
    { L"chrome",  L"Google Chrome",  0, L"\\Google\\Chrome\\User Data\\Default\\History" },
    { L"edge",    L"Microsoft Edge", 0, L"\\Microsoft\\Edge\\User Data\\Default\\History" },
    { L"yandex",  L"Yandex Browser", 0, L"\\Yandex\\YandexBrowser\\User Data\\Default\\History" },
    { L"brave",   L"Brave",          0, L"\\BraveSoftware\\Brave-Browser\\User Data\\Default\\History" },
    { L"opera",   L"Opera",          1, L"\\Opera Software\\Opera Stable\\Default\\History" },
    { L"opera",   L"Opera",          1, L"\\Opera Software\\Opera Stable\\History" },
    { L"vivaldi", L"Vivaldi",        0, L"\\Vivaldi\\User Data\\Default\\History" },
    { L"firefox", L"Mozilla Firefox", 1, nullptr },
};

std::wstring Env(const wchar_t* name) {
    wchar_t buf[MAX_PATH] = {};
    const DWORD n = GetEnvironmentVariableW(name, buf, MAX_PATH);
    return n && n < MAX_PATH ? std::wstring(buf) : std::wstring();
}

bool IsFile(const std::wstring& path) {
    const DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

// Firefox: the profile the installed Firefox starts with ([Install...] Default=), else the one
// marked Default=1, else the first.
std::wstring FirefoxPlaces() {
    const std::wstring dir = Env(L"APPDATA") + L"\\Mozilla\\Firefox";
    const std::wstring ini = dir + L"\\profiles.ini";
    if (dir.size() < 20 || !IsFile(ini)) return std::wstring();
    std::vector<wchar_t> names(32768);
    const DWORD n = GetPrivateProfileSectionNamesW(names.data(), (DWORD)names.size(), ini.c_str());
    std::wstring install, marked, first;
    for (const wchar_t* s = names.data(); s < names.data() + n && *s; s += wcslen(s) + 1) {
        wchar_t v[MAX_PATH] = {};
        if (_wcsnicmp(s, L"Install", 7) == 0) {
            GetPrivateProfileStringW(s, L"Default", L"", v, MAX_PATH, ini.c_str());
            if (install.empty() && *v) install = v;
        } else if (_wcsnicmp(s, L"Profile", 7) == 0) {
            GetPrivateProfileStringW(s, L"Path", L"", v, MAX_PATH, ini.c_str());
            if (!*v) continue;
            const bool relative = GetPrivateProfileIntW(s, L"IsRelative", 1, ini.c_str()) != 0;
            const std::wstring path = relative ? std::wstring(v) : L"*" + std::wstring(v);   // * = absolute
            if (first.empty()) first = path;
            if (marked.empty() && GetPrivateProfileIntW(s, L"Default", 0, ini.c_str()) == 1) marked = path;
        }
    }
    std::wstring p = !install.empty() ? install : !marked.empty() ? marked : first;
    if (p.empty()) return std::wstring();
    for (auto& c : p) if (c == L'/') c = L'\\';
    const std::wstring full = (p[0] == L'*' ? p.substr(1) : dir + L"\\" + p) + L"\\places.sqlite";
    return IsFile(full) ? full : std::wstring();
}

std::wstring SourcePath(const Source& s) {
    if (!s.path) return FirefoxPlaces();
    const std::wstring base = Env(s.base == 0 ? L"LOCALAPPDATA" : L"APPDATA");
    return base.empty() ? std::wstring() : base + s.path;
}

// Copies a file the browser may have open (it shares it for reading and writing).
bool CopyShared(const std::wstring& from, const std::wstring& to) {
    HANDLE in = CreateFileW(from.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (in == INVALID_HANDLE_VALUE) return false;
    HANDLE out = CreateFileW(to.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, nullptr);
    bool ok = out != INVALID_HANDLE_VALUE;
    std::vector<char> buf(1 << 20);
    while (ok) {
        DWORD got = 0, put = 0;
        if (!ReadFile(in, buf.data(), (DWORD)buf.size(), &got, nullptr)) { ok = false; break; }
        if (!got) break;
        ok = WriteFile(out, buf.data(), got, &put, nullptr) && put == got;
    }
    CloseHandle(in);
    if (out != INVALID_HANDLE_VALUE) CloseHandle(out);
    if (!ok) DeleteFileW(to.c_str());
    return ok;
}

// The few SQLite functions needed, from sqlite3.dll.
struct Sqlite {
    using Open = int(__cdecl*)(const char*, void**, int, const char*);
    using Prepare = int(__cdecl*)(void*, const char*, int, void**, const char**);
    using Step = int(__cdecl*)(void*);
    using Text16 = const void*(__cdecl*)(void*, int);
    using Int64 = long long(__cdecl*)(void*, int);
    using Done = int(__cdecl*)(void*);
    Open open = nullptr; Prepare prepare = nullptr; Step step = nullptr; Text16 text16 = nullptr;
    Int64 int64 = nullptr; Done finalize = nullptr, close = nullptr;
    bool Load() {
        HMODULE m = LoadLibraryExW(L"sqlite3.dll", nullptr, LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!m) return false;
        open = (Open)GetProcAddress(m, "sqlite3_open_v2");
        prepare = (Prepare)GetProcAddress(m, "sqlite3_prepare_v2");
        step = (Step)GetProcAddress(m, "sqlite3_step");
        text16 = (Text16)GetProcAddress(m, "sqlite3_column_text16");
        int64 = (Int64)GetProcAddress(m, "sqlite3_column_int64");
        finalize = (Done)GetProcAddress(m, "sqlite3_finalize");
        close = (Done)GetProcAddress(m, "sqlite3_close");
        return open && prepare && step && text16 && int64 && finalize && close;
    }
};
constexpr int kSqliteOpenReadWrite = 0x2, kSqliteRow = 100;

std::wstring Column(const Sqlite& sq, void* st, int i) {
    const wchar_t* s = (const wchar_t*)sq.text16(st, i);
    return s ? std::wstring(s) : std::wstring();
}

}  // namespace

std::vector<std::pair<std::wstring, std::wstring>> HistoryImporters() {
    std::vector<std::pair<std::wstring, std::wstring>> out;
    for (const Source& s : kSources) {
        bool listed = false;
        for (auto& o : out) if (o.first == s.key) listed = true;
        const std::wstring path = listed ? std::wstring() : SourcePath(s);
        if (!path.empty() && IsFile(path)) out.emplace_back(s.key, s.name);
    }
    return out;
}

int HistoryImportFrom(const std::wstring& key) {
    std::wstring path;
    for (const Source& s : kSources) {
        if (key != s.key) continue;
        path = SourcePath(s);
        if (!path.empty() && IsFile(path)) break;
        path.clear();
    }
    Sqlite sq;
    if (path.empty() || !sq.Load()) { Log("history import: %s: nothing to read", ToUtf8(key).c_str()); return -1; }
    const bool firefox = key == L"firefox";

    // A copy, with the journal the open browser may still have (SQLite replays it on open).
    wchar_t tmp[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tmp);
    wchar_t name[64];
    swprintf_s(name, L"lyra-history-%lu-%llu", GetCurrentProcessId(), (unsigned long long)GetTickCount64());
    const std::wstring dir = std::wstring(tmp) + name;
    if (!CreateDirectoryW(dir.c_str(), nullptr)) return -1;
    const std::wstring copy = dir + L"\\history.db";
    std::vector<HistoryEntry> list;
    bool ok = CopyShared(path, copy);
    if (ok) {
        for (const wchar_t* ext : { L"-wal", L"-journal" })
            if (IsFile(path + ext)) CopyShared(path + ext, copy + ext);
        void* db = nullptr;
        ok = sq.open(ToUtf8(copy).c_str(), &db, kSqliteOpenReadWrite, nullptr) == 0;
        // Chromium: microseconds since 1601. Firefox: microseconds since 1970.
        const char* query = firefox
            ? "SELECT url, title, visit_count, last_visit_date FROM moz_places "
              "WHERE last_visit_date IS NOT NULL AND hidden = 0 ORDER BY last_visit_date DESC LIMIT 10000"
            : "SELECT url, title, visit_count, last_visit_time FROM urls "
              "WHERE hidden = 0 AND last_visit_time > 0 ORDER BY last_visit_time DESC LIMIT 10000";
        void* st = nullptr;
        if (ok && sq.prepare(db, query, -1, &st, nullptr) == 0) {
            while (sq.step(st) == kSqliteRow) {
                HistoryEntry e;
                e.url = Column(sq, st, 0);
                e.title = Column(sq, st, 1);
                e.visits = (int)std::min<long long>(sq.int64(st, 2), 1000000);
                const long long us = sq.int64(st, 3);
                e.lastVisit = firefox ? us / 1000 : us / 1000 - 11644473600000LL;
                for (auto& c : e.title) if (c == L'\t' || c == L'\r' || c == L'\n') c = L' ';
                if (!e.url.empty()) list.push_back(std::move(e));
            }
            sq.finalize(st);
        } else {
            ok = false;
        }
        if (db) sq.close(db);
    }
    for (const wchar_t* ext : { L"", L"-wal", L"-journal", L"-shm" }) DeleteFileW((copy + ext).c_str());
    RemoveDirectoryW(dir.c_str());
    if (!ok) { Log("history import: %s: cannot read the copy", ToUtf8(key).c_str()); return -1; }
    const int added = HistoryAddImported(list);
    Log("history import: %s: %d read, %d new", ToUtf8(key).c_str(), (int)list.size(), added);
    return added;
}

// LYRA_TEST_HISTORYIMPORT=<key> (tests): lists the browsers found, imports from `key` at start and
// writes the newest addresses to tabs.log.
void HistoryImportTestHook() {
    wchar_t key[32] = {};
    if (!GetEnvironmentVariableW(L"LYRA_TEST_HISTORYIMPORT", key, 32)) return;
    for (auto& [k, n] : HistoryImporters()) Log("history import test: found %s (%s)", ToUtf8(k).c_str(), ToUtf8(n).c_str());
    Log("history import test: %s -> %d", ToUtf8(key).c_str(), HistoryImportFrom(key));
    for (const HistoryEntry& e : HistoryNewest(5))
        Log("history import test: %lld %d %s | %s", e.lastVisit, e.visits, ToUtf8(e.url).c_str(), ToUtf8(e.title).c_str());
}
