// Lyra - synchronization: one HTTP request (see Http.h).
#include "sync/Http.h"
#include "common/Platform.h"
#include "core/StringUtils.h"
#include "LyraVersion.h"

#include <winhttp.h>

const std::string& SyncTestServer() {
    static const std::string s = [] {
        wchar_t v[128] = {};
        GetEnvironmentVariableW(L"LYRA_SYNC_SERVER", v, 128);
        const std::string u = ToUtf8(v);
        return u.compare(0, 17, "http://127.0.0.1:") == 0 ? u : std::string();       // this computer only
    }();
    return s;
}

std::string SyncUrlEncode(const std::string& s) {
    std::string out;
    for (unsigned char c : s) {
        if (isalnum(c) || c == '-' || c == '.' || c == '_' || c == '~') out += (char)c;
        else { out += '%'; out += "0123456789ABCDEF"[c >> 4]; out += "0123456789ABCDEF"[c & 15]; }
    }
    return out;
}

std::string SyncUrlDecode(const std::string& s, bool plusIsSpace) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) { out += (char)strtol(s.substr(i + 1, 2).c_str(), nullptr, 16); i += 2; }
        else out += s[i] == '+' && plusIsSpace ? ' ' : s[i];
    }
    return out;
}

long long SyncNowMs() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    return (long long)((((unsigned long long)ft.dwHighDateTime << 32 | ft.dwLowDateTime) - 116444736000000000ULL) / 10000);
}

int SyncHttp(const char* method, const std::string& url, const std::string& headers, const std::string& body, std::string& answer, bool* untrusted) {
    answer.clear();
    const std::wstring wide = ToWide(url);
    URL_COMPONENTS uc = { sizeof(uc) };
    uc.dwHostNameLength = uc.dwUrlPathLength = uc.dwExtraInfoLength = (DWORD)-1;
    if (!WinHttpCrackUrl(wide.c_str(), 0, 0, &uc)) return 0;
    // One session for all: the connection to the drive stays open between the requests.
    static HINTERNET session = [] {
        HINTERNET s = WinHttpOpen(L"Lyra/" LYRA_VERSION_WSTR, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0);
        if (!s) s = WinHttpOpen(L"Lyra/" LYRA_VERSION_WSTR, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, nullptr, nullptr, 0);
        if (s) WinHttpSetTimeouts(s, 15000, 15000, 30000, 30000);
        return s;
    }();
    HINTERNET con = session ? WinHttpConnect(session, std::wstring(uc.lpszHostName, uc.dwHostNameLength).c_str(), uc.nPort, 0) : nullptr;
    HINTERNET req = con ? WinHttpOpenRequest(con, ToWide(method).c_str(), std::wstring(uc.lpszUrlPath).c_str(), nullptr, WINHTTP_NO_REFERER,
                                             WINHTTP_DEFAULT_ACCEPT_TYPES, uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0) : nullptr;
    DWORD status = 0, len = sizeof status;
    if (req) {
        // Nor does Windows sign in by itself with the account of the user, or keep cookies.
        DWORD no = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_AUTHENTICATION | WINHTTP_DISABLE_COOKIES;
        WinHttpSetOption(req, WINHTTP_OPTION_DISABLE_FEATURE, &no, sizeof no);
        const std::wstring head = ToWide(headers);
        bool ok = WinHttpSendRequest(req, head.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : head.c_str(), (DWORD)head.size(),
                                     body.empty() ? WINHTTP_NO_REQUEST_DATA : (void*)body.data(), (DWORD)body.size(), (DWORD)body.size(), 0) &&
            WinHttpReceiveResponse(req, nullptr);
        if (!ok && untrusted) *untrusted = GetLastError() == ERROR_WINHTTP_SECURE_FAILURE;
        ok = ok && WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &len, WINHTTP_NO_HEADER_INDEX);
        for (std::string buf(1 << 16, '\0'); ok;) {
            DWORD got = 0;
            ok = WinHttpReadData(req, buf.data(), (DWORD)buf.size(), &got) && answer.size() < (64u << 20);
            if (!ok || !got) break;
            answer.append(buf, 0, got);
        }
        if (!ok) status = 0;
        WinHttpCloseHandle(req);
    }
    if (con) WinHttpCloseHandle(con);
    return (int)status;
}
