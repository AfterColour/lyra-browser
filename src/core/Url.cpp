// Lyra — разбор адресов: что ввёл пользователь -> URL или поиск, отображение адреса.
#include "core/Url.h"
#include "core/SearchKeywords.h"
#include "core/Settings.h"
#include "core/StringUtils.h"

static bool HasUrlScheme(const std::wstring& s);

std::wstring StartPagePath() {
    wchar_t exe[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring dir = exe;
    size_t slash = dir.find_last_of(L"\\/");
    if (slash != std::wstring::npos) dir.resize(slash);
    return dir + L"\\resources\\start.html";
}

std::wstring StartPageFileUrl() {
    static std::wstring cached;
    if (cached.empty()) {
        wchar_t url[2084] = {};
        DWORD len = ARRAYSIZE(url);
        if (SUCCEEDED(UrlCreateFromPathW(StartPagePath().c_str(), url, &len, 0))) cached = url;
    }
    return cached;
}

static std::wstring LowerCopy(std::wstring s) {
    if (!s.empty()) CharLowerBuffW(&s[0], (DWORD)s.size());
    return s;
}

// %D0%A1 -> the character it stands for (the bytes are UTF-8).
static std::wstring UnescapeUrl(const std::wstring& u) {
    const std::string in = ToUtf8(u);
    std::string out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '%' && i + 2 < in.size() && isxdigit((unsigned char)in[i + 1]) && isxdigit((unsigned char)in[i + 2])) {
            out += (char)strtol(in.substr(i + 1, 2).c_str(), nullptr, 16);
            i += 2;
        } else {
            out += in[i];
        }
    }
    return ToWide(out);
}

// WebKit may spell a file URL slightly differently (case, file:/// vs file://, and a folder
// with non-Latin letters - C:\Users\Саша - as %D0%A1...): compare the part after the scheme,
// unescaped, ignoring case and the parameters.
static std::wstring FileUrlTail(std::wstring u) {
    size_t q = u.find_first_of(L"?#");
    if (q != std::wstring::npos) u.resize(q);
    u = UnescapeUrl(u);
    for (wchar_t& c : u) if (c == L'\\') c = L'/';
    size_t p = 5;
    while (p < u.size() && u[p] == L'/') ++p;
    return LowerCopy(u.substr(std::min(p, u.size())));
}

static std::wstring FileUrlOf(const std::wstring& path) {
    wchar_t url[2084] = {};
    DWORD len = ARRAYSIZE(url);
    return SUCCEEDED(UrlCreateFromPathW(path.c_str(), url, &len, 0)) ? std::wstring(url) : std::wstring();
}

bool IsStartPageUrl(const std::wstring& url) {
    if (url.compare(0, 5, L"file:") != 0) return false;
    static const std::wstring mine = FileUrlTail(StartPageFileUrl());
    return !mine.empty() && FileUrlTail(url) == mine;
}

std::wstring WelcomePageFileUrl() {
    static const std::wstring url = [] {
        std::wstring path = StartPagePath();
        path.replace(path.size() - wcslen(L"start.html"), wcslen(L"start.html"), L"welcome.html");
        return FileUrlOf(path);
    }();
    return url;
}

bool IsWelcomePageUrl(const std::wstring& url) {
    if (url.compare(0, 5, L"file:") != 0) return false;
    static const std::wstring mine = FileUrlTail(WelcomePageFileUrl());
    return !mine.empty() && FileUrlTail(url) == mine;
}

std::wstring HistoryPagePath() { return g_settingsDir + L"\\history.html"; }

bool IsHistoryPageUrl(const std::wstring& url) {
    if (url.compare(0, 5, L"file:") != 0) return false;
    const std::wstring mine = FileUrlTail(FileUrlOf(HistoryPagePath()));
    return !mine.empty() && FileUrlTail(url) == mine;
}

std::wstring BookmarksPagePath() { return g_settingsDir + L"\\bookmarks.html"; }

bool IsBookmarksPageUrl(const std::wstring& url) {
    if (url.compare(0, 5, L"file:") != 0) return false;
    const std::wstring mine = FileUrlTail(FileUrlOf(BookmarksPagePath()));
    return !mine.empty() && FileUrlTail(url) == mine;
}

std::wstring DownloadsPagePath() { return g_settingsDir + L"\\downloads.html"; }

bool IsDownloadsPageUrl(const std::wstring& url) {
    if (url.compare(0, 5, L"file:") != 0) return false;
    const std::wstring mine = FileUrlTail(FileUrlOf(DownloadsPagePath()));
    return !mine.empty() && FileUrlTail(url) == mine;
}

std::wstring UrlHost(const std::wstring& url, std::wstring* port) {
    if (port) port->clear();
    size_t p = url.find(L"://");
    if (p == std::wstring::npos) return std::wstring();
    std::wstring scheme = url.substr(0, p);
    for (auto& c : scheme) c = (wchar_t)towlower(c);
    if (scheme != L"http" && scheme != L"https") return std::wstring();
    std::wstring rest = url.substr(p + 3);
    size_t e = rest.find_first_of(L"/?#");
    if (e != std::wstring::npos) rest.resize(e);
    size_t at = rest.rfind(L'@');
    if (at != std::wstring::npos) rest = rest.substr(at + 1);
    size_t colon = rest.rfind(L':');
    if (colon != std::wstring::npos && rest.find(L']', colon) == std::wstring::npos) {   // not inside [v6]
        if (port) *port = rest.substr(colon + 1);
        rest.resize(colon);
    }
    while (!rest.empty() && rest.back() == L'.') rest.pop_back();
    for (auto& c : rest) c = (wchar_t)towlower(c);
    return rest;
}

// "https://www.example.com/a?b" -> "example.com"
std::wstring HostOf(const std::wstring& url) {
    if (url.empty() || url == L"about:blank" || IsInternalPageUrl(url)) return std::wstring();
    size_t p = url.find(L"://");
    if (p == std::wstring::npos) return url;
    std::wstring scheme = url.substr(0, p);
    if (scheme != L"http" && scheme != L"https") return url;
    std::wstring rest = url.substr(p + 3);
    size_t e = rest.find_first_of(L"/?#");
    if (e != std::wstring::npos) rest.resize(e);
    size_t at = rest.rfind(L'@');
    if (at != std::wstring::npos) rest = rest.substr(at + 1);
    if (rest.compare(0, 4, L"www.") == 0) rest = rest.substr(4);
    return rest;
}

// "https://example.com/path" -> "example.com/path"
std::wstring DisplayUrl(const std::wstring& url) {
    if (url.empty() || url == L"about:blank" || IsInternalPageUrl(url)) return std::wstring();
    std::wstring s = url;
    if (s.compare(0, 8, L"https://") == 0) s = s.substr(8);
    else if (s.compare(0, 7, L"http://") == 0) s = s.substr(7);
    // A name and password before the site ("https://bank.example@evil.example/") only mislead.
    if (s.size() < url.size())
        if (const size_t at = s.rfind(L'@', std::min(s.find_first_of(L"/?#"), s.size())); at != std::wstring::npos) s.erase(0, at + 1);
    if (!s.empty() && s.back() == L'/' && s.find(L'/') == s.size() - 1) s.pop_back();
    return s;
}

// "https://...", "file:///...", "ftp://..." -> true. Only a real scheme counts, so a search
// such as "what does :// mean" is not mistaken for an address.
static bool HasUrlScheme(const std::wstring& s) {
    size_t p = s.find(L"://");
    if (p == std::wstring::npos || p == 0) return false;
    if (!iswalpha(s[0])) return false;
    for (size_t i = 1; i < p; ++i)
        if (!(iswalnum(s[i]) || s[i] == L'+' || s[i] == L'-' || s[i] == L'.')) return false;
    return true;
}

// Turn whatever the user typed into a URL (or a search query).
std::string ResolveInput(const std::wstring& input) {
    std::wstring s = TrimWs(input);
    if (s.empty()) return std::string();
    std::string u = ToUtf8(s);
    const bool hasSpace = s.find(L' ') != std::wstring::npos;
    std::wstring keywordQuery;                      // "yt cats": the YouTube keyword (Settings > Search)
    if (hasSpace) if (const SearchKeyword* k = SearchKeywordMatch(s, &keywordQuery)) return SearchKeywordUrl(*k, keywordQuery);

    if (!hasSpace && HasUrlScheme(s)) return u;
    if (s.compare(0, 6, L"about:") == 0 || s.compare(0, 5, L"data:") == 0) return u;
    // "javascript:" typed into the address bar is a classic self-XSS trick: search instead.

    // A local file path: C:\folder\page.html or \\server\share\page.html
    if ((s.size() > 2 && iswalpha(s[0]) && s[1] == L':' && (s[2] == L'\\' || s[2] == L'/')) ||
        s.compare(0, 2, L"\\\\") == 0) {
        wchar_t url[2084] = {};
        DWORD len = ARRAYSIZE(url);
        if (SUCCEEDED(UrlCreateFromPathW(s.c_str(), url, &len, 0))) return ToUtf8(url);
    }

    if (!hasSpace) {
        bool local = s.compare(0, 9, L"localhost") == 0;
        bool ipLike = s.find_first_not_of(L"0123456789.:/") == std::wstring::npos &&
                      s.find(L'.') != std::wstring::npos;
        if (local || ipLike) return "http://" + u;
        if (s.find(L'.') != std::wstring::npos && s[0] != L'.' && s.back() != L'.') return "https://" + u;
    }
    return ToUtf8(g_searchEngine) + UrlEncode(u);
}
