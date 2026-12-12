// Lyra - the phishing site list (see DangerousSites.h).
#include "browser/DangerousSites.h"
#include "app/Log.h"
#include "core/Localization.h"
#include "core/Settings.h"
#include "core/StringUtils.h"

#include <winhttp.h>
#include <algorithm>
#include <atomic>
#include <fstream>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace {

constexpr const wchar_t* kHost = L"raw.githubusercontent.com";
constexpr const wchar_t* kPath = L"/Phishing-Database/Phishing.Database/master/phishing-domains-ACTIVE.txt";
constexpr ULONGLONG kRefreshMs = 12ull * 3600 * 1000;    // twice a day
constexpr DWORD kRetryMs = 3600 * 1000;                  // after a failed download, and the check interval

// Never warned about, whatever a list says: the big sites people sign in to (a wrong entry for
// one of them would cut users off) and the roots of hosting services, whose customers' own
// subdomains stay on the list one by one.
const char* const kNeverWhole[] = {
    "google.com", "youtube.com", "gmail.com", "microsoft.com", "live.com", "outlook.com", "office.com",
    "microsoftonline.com", "bing.com", "apple.com", "icloud.com", "amazon.com", "facebook.com",
    "instagram.com", "whatsapp.com", "twitter.com", "x.com", "github.com", "wikipedia.org", "paypal.com",
    "yandex.ru", "ya.ru", "vk.com", "mail.ru", "ok.ru", "telegram.org", "cloudflare.com", "mozilla.org",
};
const char* const kNeverRoot[] = {
    "github.io", "githubusercontent.com", "web.app", "firebaseapp.com", "pages.dev", "workers.dev",
    "netlify.app", "vercel.app", "herokuapp.com", "blogspot.com", "wordpress.com", "weebly.com",
    "wixsite.com", "azurewebsites.net", "blob.core.windows.net", "windows.net", "appspot.com",
    "glitch.me", "ngrok.io", "ngrok-free.app", "googleusercontent.com", "sharepoint.com",
    "dropbox.com", "amazonaws.com", "cloudfront.net", "r2.dev", "onrender.com",
};

using Hashes = std::vector<unsigned long long>;
std::mutex s_lock;
std::shared_ptr<const Hashes> s_hashes;
FILETIME s_checked = {};                 // last successful download or "not changed" answer
std::thread s_thread;
HANDLE s_wake = nullptr;
std::atomic<bool> s_stop { false }, s_force { false };

std::wstring Dir() { return g_settingsDir + L"\\SafeSites"; }
std::wstring ListFile() { return Dir() + L"\\phishing-domains.txt"; }
std::wstring TagFile() { return Dir() + L"\\phishing-domains.etag"; }

std::wstring TestList() {
    wchar_t v[MAX_PATH] = {};
    return GetEnvironmentVariableW(L"LYRA_DANGER_LIST", v, MAX_PATH) ? std::wstring(v) : std::wstring();
}

unsigned long long Hash(const char* s, size_t n) {          // FNV-1a, 64 bit
    unsigned long long h = 1469598103934665603ull;
    for (size_t i = 0; i < n; i++) { h ^= (unsigned char)s[i]; h *= 1099511628211ull; }
    return h;
}

bool EndsWith(const std::string& s, const char* tail) {
    const size_t n = strlen(tail);
    return s.size() == n ? s == tail : s.size() > n && s[s.size() - n - 1] == '.' && s.compare(s.size() - n, n, tail) == 0;
}

bool Excluded(const std::string& d) {
    for (const char* n : kNeverWhole) if (EndsWith(d, n)) return true;
    for (const char* n : kNeverRoot) if (d == n) return true;
    return false;
}

// One domain per line; "#" comments, blank lines and anything that is not a plain name are skipped.
std::shared_ptr<const Hashes> Parse(const std::string& text) {
    auto out = std::make_shared<Hashes>();
    out->reserve(text.size() / 20);
    size_t pos = 0;
    std::string d;
    while (pos < text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        d.assign(text, pos, end - pos);
        pos = end + 1;
        while (!d.empty() && (d.back() == '\r' || d.back() == ' ' || d.back() == '\t' || d.back() == '.')) d.pop_back();
        size_t start = d.find_first_not_of(" \t");
        if (start == std::string::npos || d[start] == '#') continue;
        d.erase(0, start);
        bool ok = d.find('.') != std::string::npos;
        for (auto& c : d) {
            if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
            if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_')) { ok = false; break; }
        }
        if (!ok || Excluded(d)) continue;
        out->push_back(Hash(d.data(), d.size()));
    }
    std::sort(out->begin(), out->end());
    out->erase(std::unique(out->begin(), out->end()), out->end());
    out->shrink_to_fit();
    return out;
}

bool ReadAll(const std::wstring& path, std::string& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return true;
}

bool WriteAll(const std::wstring& path, const std::string& data) {
    const std::wstring tmp = path + L".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f.write(data.data(), (std::streamsize)data.size());
        if (!f) return false;
    }
    return MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
}

FILETIME WriteTime(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA a = {};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &a)) return FILETIME {};
    return a.ftLastWriteTime;
}

ULONGLONG AgeMs(const FILETIME& ft) {
    if (!ft.dwLowDateTime && !ft.dwHighDateTime) return ~0ull;
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    const ULONGLONG a = ((ULONGLONG)now.dwHighDateTime << 32) | now.dwLowDateTime;
    const ULONGLONG b = ((ULONGLONG)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    return a > b ? (a - b) / 10000 : 0;
}

void Publish(std::shared_ptr<const Hashes> h, FILETIME checked) {
    std::lock_guard<std::mutex> g(s_lock);
    s_hashes = std::move(h);
    s_checked = checked;
}

void LoadSaved() {
    const std::wstring test = TestList();
    std::string text;
    if (!ReadAll(test.empty() ? ListFile() : test, text)) return;
    auto h = Parse(text);
    Log("deceptive sites: %zu on the list%s", h->size(), test.empty() ? "" : " (LYRA_DANGER_LIST)");
    Publish(std::move(h), WriteTime(test.empty() ? ListFile() : test));
}

// 200: a new list in `body`; 304: unchanged; 0: failed.
int Download(const std::string& etag, std::string& body, std::string& newTag) {
    int result = 0;
    HINTERNET session = WinHttpOpen(L"Mozilla/5.0 (Windows NT 10.0; Win64; x64) Lyra",
                                    WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return 0;
    WinHttpSetTimeouts(session, 10000, 10000, 15000, 60000);
    if (HINTERNET conn = WinHttpConnect(session, kHost, INTERNET_DEFAULT_HTTPS_PORT, 0)) {
        if (HINTERNET req = WinHttpOpenRequest(conn, L"GET", kPath, nullptr, WINHTTP_NO_REFERER,
                                               WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)) {
            DWORD decompress = WINHTTP_DECOMPRESSION_FLAG_ALL;
            WinHttpSetOption(req, WINHTTP_OPTION_DECOMPRESSION, &decompress, sizeof(decompress));
            std::wstring headers;
            if (!etag.empty()) headers = L"If-None-Match: " + ToWide(etag) + L"\r\n";
            if (WinHttpSendRequest(req, headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
                                   headers.empty() ? 0 : (DWORD)-1L, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                WinHttpReceiveResponse(req, nullptr)) {
                DWORD status = 0, size = sizeof(status);
                WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                    WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX);
                if (status == 304) result = 304;
                else if (status == 200) {
                    char buf[64 * 1024];
                    DWORD got = 0;
                    while (!s_stop && WinHttpReadData(req, buf, sizeof(buf), &got) && got > 0) body.append(buf, got);
                    wchar_t tag[256] = {};
                    DWORD tagSize = sizeof(tag);
                    if (WinHttpQueryHeaders(req, WINHTTP_QUERY_ETAG, WINHTTP_HEADER_NAME_BY_INDEX, tag, &tagSize, WINHTTP_NO_HEADER_INDEX))
                        newTag = ToUtf8(tag);
                    if (!s_stop) result = 200;
                }
            }
            WinHttpCloseHandle(req);
        }
        WinHttpCloseHandle(conn);
    }
    WinHttpCloseHandle(session);
    return result;
}

// Downloads the list when it is older than half a day (or when asked); false when that failed.
bool Refresh(bool force) {
    if (!TestList().empty()) return true;
    if (!force && AgeMs(WriteTime(ListFile())) < kRefreshMs) return true;
    CreateDirectoryW(g_settingsDir.c_str(), nullptr);
    CreateDirectoryW(Dir().c_str(), nullptr);
    std::string etag, body, newTag;
    if (GetFileAttributesW(ListFile().c_str()) != INVALID_FILE_ATTRIBUTES) ReadAll(TagFile(), etag);
    const int status = Download(etag, body, newTag);
    if (status == 304) {
        HANDLE f = CreateFileW(ListFile().c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        if (f != INVALID_HANDLE_VALUE) {
            FILETIME now;
            GetSystemTimeAsFileTime(&now);
            SetFileTime(f, nullptr, nullptr, &now);
            CloseHandle(f);
        }
        std::lock_guard<std::mutex> g(s_lock);
        GetSystemTimeAsFileTime(&s_checked);
        Log("deceptive sites: the list has not changed");
        return true;
    }
    if (status != 200) { Log("deceptive sites: download failed"); return false; }
    auto h = Parse(body);
    if (h->size() < 1000) { Log("deceptive sites: the downloaded list has only %zu names, kept the old one", h->size()); return false; }
    if (!WriteAll(ListFile(), body)) return false;
    WriteAll(TagFile(), newTag);
    Log("deceptive sites: new list, %zu sites", h->size());
    Publish(std::move(h), WriteTime(ListFile()));
    return true;
}

void Worker() {
    bool loaded = false;
    while (!s_stop) {
        DWORD wait = kRetryMs;
        if (g_prefs.dangerousSites) {
            if (!loaded) { LoadSaved(); loaded = true; }
            if (!Refresh(s_force.exchange(false))) wait = kRetryMs;
        } else if (loaded) {
            Publish(nullptr, FILETIME {});                        // turned off: the memory goes
            loaded = false;
        }
        WaitForSingleObject(s_wake, wait);
    }
}

} // namespace

void DangerousSitesInit() {
    if (s_thread.joinable()) return;
    s_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    s_thread = std::thread(Worker);
}

void DangerousSitesShutdown() {
    if (!s_thread.joinable()) return;
    s_stop = true;
    SetEvent(s_wake);
    s_thread.join();
    CloseHandle(s_wake);
    s_wake = nullptr;
}

bool DangerousSiteIs(const std::wstring& host) {
    std::shared_ptr<const Hashes> h;
    {
        std::lock_guard<std::mutex> g(s_lock);
        h = s_hashes;
    }
    if (!h || h->empty() || host.empty()) return false;
    std::string d = ToUtf8(host);
    for (;;) {                                                // the host, then each parent domain
        if (d.find('.') == std::string::npos) return false;
        if (std::binary_search(h->begin(), h->end(), Hash(d.data(), d.size()))) return !Excluded(d);
        d.erase(0, d.find('.') + 1);
    }
}

void DangerousSitesSetEnabled(bool) { if (s_wake) SetEvent(s_wake); }

void DangerousSitesUpdateNow() {
    s_force = true;
    if (s_wake) SetEvent(s_wake);
}

std::wstring DangerousSitesStatus() {
    size_t count = 0;
    FILETIME checked;
    {
        std::lock_guard<std::mutex> g(s_lock);
        count = s_hashes ? s_hashes->size() : 0;
        checked = s_checked;
    }
    if (!g_prefs.dangerousSites) return Tr(L"Off", L"Выключено");
    if (!count) return Tr(L"Not downloaded yet", L"Ещё не загружен");
    SYSTEMTIME utc, local;
    FileTimeToSystemTime(&checked, &utc);
    SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local);
    wchar_t date[64] = {};
    GetDateFormatEx(UiLocaleName(), DATE_SHORTDATE, &local, nullptr, date, 64, nullptr);
    return Fill(Fill(Tr(L"{count} sites, checked {date}", L"Сайтов: {count}, проверен {date}"),
                     L"{count}", std::to_wstring(count)), L"{date}", date);
}
