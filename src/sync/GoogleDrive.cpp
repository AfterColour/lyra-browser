// Lyra - synchronization: the user's Google Drive (see GoogleDrive.h).
#include "sync/GoogleDrive.h"
#include "app/Log.h"
#include "core/Json.h"
#include "core/StringUtils.h"
#include "LyraVersion.h"
#include "sync/SyncCrypto.h"

#include <winhttp.h>

// The id of Lyra at Google. It is no secret, and neither is the "secret" of a desktop program:
// every copy has it, which is why the sign-in has its own proof (PKCE). Made by CMakeLists.txt.
#include "GoogleClient.h"

struct Place { std::string sign, token, revoke, api; };

static const std::string& TestServer() {
    static const std::string s = [] {
        wchar_t v[128] = {};
        GetEnvironmentVariableW(L"LYRA_SYNC_SERVER", v, 128);
        const std::string u = ToUtf8(v);
        return u.compare(0, 17, "http://127.0.0.1:") == 0 ? u : std::string();       // this computer only
    }();
    return s;
}

static const Place& Where() {
    static const Place p = TestServer().empty()
        ? Place{ "https://accounts.google.com/o/oauth2/v2/auth", "https://oauth2.googleapis.com/token", "https://oauth2.googleapis.com/revoke", "https://www.googleapis.com" }
        : Place{ TestServer() + "/auth", TestServer() + "/token", TestServer() + "/revoke", TestServer() };
    return p;
}
static std::string ClientId() { return TestServer().empty() ? kClientId : "lyra-test"; }
bool GoogleDrive::Available() { return !ClientId().empty(); }

static std::string Encode(const std::string& s) {
    std::string out;
    for (unsigned char c : s) {
        if (isalnum(c) || c == '-' || c == '.' || c == '_' || c == '~') out += (char)c;
        else { out += '%'; out += "0123456789ABCDEF"[c >> 4]; out += "0123456789ABCDEF"[c & 15]; }
    }
    return out;
}

static std::string Decode(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) { out += (char)strtol(s.substr(i + 1, 2).c_str(), nullptr, 16); i += 2; }
        else out += s[i] == '+' ? ' ' : s[i];
    }
    return out;
}

static std::string UrlSafe(std::string s) {
    s = SyncBase64(s);
    for (char& c : s) c = c == '+' ? '-' : c == '/' ? '_' : c;
    while (!s.empty() && s.back() == '=') s.pop_back();
    return s;
}

static long long NowMs() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    return (long long)((((unsigned long long)ft.dwHighDateTime << 32 | ft.dwLowDateTime) - 116444736000000000ULL) / 10000);
}

// "2026-12-24T18:03:07.512Z"
static long long MsOfTime(const std::string& t) {
    SYSTEMTIME st = {};
    int ms = 0, y, mo, d, h, mi, s;
    if (sscanf_s(t.c_str(), "%d-%d-%dT%d:%d:%d.%d", &y, &mo, &d, &h, &mi, &s, &ms) < 6) return 0;
    st.wYear = (WORD)y; st.wMonth = (WORD)mo; st.wDay = (WORD)d; st.wHour = (WORD)h; st.wMinute = (WORD)mi; st.wSecond = (WORD)s; st.wMilliseconds = (WORD)ms;
    FILETIME ft;
    if (!SystemTimeToFileTime(&st, &ft)) return 0;
    return (long long)((((unsigned long long)ft.dwHighDateTime << 32 | ft.dwLowDateTime) - 116444736000000000ULL) / 10000);
}

// One request. The status of the answer, 0 without one.
static int Http(const char* method, const std::string& url, const std::string& headers, const std::string& body, std::string& answer) {
    answer.clear();
    const std::wstring wide = ToWide(url);
    URL_COMPONENTS uc = { sizeof(uc) };
    uc.dwHostNameLength = uc.dwUrlPathLength = uc.dwExtraInfoLength = (DWORD)-1;
    if (!WinHttpCrackUrl(wide.c_str(), 0, 0, &uc)) return 0;
    // One session for all: the connection to Google stays open between the requests.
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
        // The token goes to this address only.
        DWORD no = WINHTTP_DISABLE_REDIRECTS;
        WinHttpSetOption(req, WINHTTP_OPTION_DISABLE_FEATURE, &no, sizeof no);
        const std::wstring head = ToWide(headers);
        bool ok = WinHttpSendRequest(req, head.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : head.c_str(), (DWORD)head.size(),
                                     body.empty() ? WINHTTP_NO_REQUEST_DATA : (void*)body.data(), (DWORD)body.size(), (DWORD)body.size(), 0) &&
            WinHttpReceiveResponse(req, nullptr) &&
            WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &len, WINHTTP_NO_HEADER_INDEX);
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

// ---- the sign-in -----------------------------------------------------------
GoogleDrive::SignIn GoogleDrive::BeginSignIn() {
    SignIn s;
    s.verifier = UrlSafe(SyncRandom(32));
    s.state = UrlSafe(SyncRandom(16));
    const std::string port = SyncRandom(2);
    s.redirect = "http://127.0.0.1:" + std::to_string(49152 + (((unsigned char)port[0] << 8 | (unsigned char)port[1]) & 0x3FFF)) + "/lyra-sync";
    s.url = Where().sign + "?response_type=code&access_type=offline&prompt=consent&code_challenge_method=S256&client_id=" + Encode(ClientId()) +
        "&scope=" + Encode("https://www.googleapis.com/auth/drive.appdata") + "&redirect_uri=" + Encode(s.redirect) +
        "&state=" + s.state + "&code_challenge=" + UrlSafe(SyncSha256(s.verifier));
    return s;
}

static std::string Field(const std::string& url, const std::string& name) {
    size_t p = url.find('?');
    const size_t end = std::min(url.find('#'), url.size());
    while (p < end) {
        const size_t e = std::min(url.find('&', ++p), end);
        if (url.compare(p, name.size() + 1, name + "=") == 0) return Decode(url.substr(p + name.size() + 1, e - p - name.size() - 1));
        p = e;
    }
    return std::string();
}

bool GoogleDrive::IsAnswer(const SignIn& s, const std::string& url) {
    return !s.redirect.empty() && url.compare(0, s.redirect.size() + 1, s.redirect + "?") == 0 && Field(url, "state") == s.state;
}

SyncResult GoogleDrive::Token(const std::string& form) {
    std::string answer, body = form + "&client_id=" + Encode(ClientId());
    if (*kClientSecret) body += std::string("&client_secret=") + Encode(kClientSecret);
    const int status = Http("POST", Where().token, "Content-Type: application/x-www-form-urlencoded\r\n", body, answer);
    JsonValue v;
    if (status != 200 || !JsonParse(answer, v)) {
        JsonValue why;
        Log("sync: token HTTP %d %s", status, JsonParse(answer, why) ? why.str("error").substr(0, 40).c_str() : "");
        m_access.clear();
        return !status || status >= 500 ? SyncResult::Offline : SyncResult::SignedOut;
    }
    m_access = v.str("access_token");
    const JsonValue* n = v.get("expires_in");
    m_accessUntil = NowMs() + (long long)((n ? n->n : 3600) - 120) * 1000;
    if (const std::string r = v.str("refresh_token"); !r.empty()) refreshToken = r;
    // The user can untick the right on Google's page.
    if (const std::string scope = v.str("scope"); !scope.empty() && scope.find("drive.appdata") == std::string::npos) return SyncResult::SignedOut;
    return m_access.empty() ? SyncResult::Failed : SyncResult::Ok;
}

SyncResult GoogleDrive::FinishSignIn(const SignIn& s, const std::string& url) {
    const std::string code = Field(url, "code");
    if (code.empty()) return SyncResult::SignedOut;
    const SyncResult r = Token("grant_type=authorization_code&code=" + Encode(code) + "&code_verifier=" + s.verifier + "&redirect_uri=" + Encode(s.redirect));
    if (r != SyncResult::Ok) return r;
    if (refreshToken.empty()) return SyncResult::Failed;
    std::string answer;
    JsonValue v;
    if (Ask("GET", "/drive/v3/about?fields=user(emailAddress)", "", "", answer) == SyncResult::Ok && JsonParse(answer, v))
        if (const JsonValue* user = v.get("user")) account = user->str("emailAddress");
    return SyncResult::Ok;
}

void GoogleDrive::SignOut(bool last) {
    std::string answer;
    if (last && !refreshToken.empty()) Http("POST", Where().revoke, "Content-Type: application/x-www-form-urlencoded\r\n", "token=" + Encode(refreshToken), answer);
    *this = GoogleDrive();
}

// ---- the files -------------------------------------------------------------
SyncResult GoogleDrive::Ask(const char* method, const std::string& path, const std::string& type, const std::string& body, std::string& answer, int* status) {
    int code = 0;
    for (int turn = 0; turn < 4; ++turn) {
        if (m_access.empty() || NowMs() > m_accessUntil)
            if (const SyncResult r = Token("grant_type=refresh_token&refresh_token=" + Encode(refreshToken)); r != SyncResult::Ok) return r;
        code = Http(method, Where().api + path, "Authorization: Bearer " + m_access + "\r\n" + (type.empty() ? "" : "Content-Type: " + type + "\r\n"), body, answer);
        if (status) *status = code;
        if (code >= 200 && code < 300) return SyncResult::Ok;
        if (code == 401) { m_access.clear(); if (turn) return SyncResult::SignedOut; continue; }
        // Too many requests, or a trouble at Google: once more, a little later.
        const bool slow = code == 429 || code >= 500 || (code == 403 && answer.find("ateLimitExceeded") != std::string::npos);
        if (!slow || turn == 3) break;
        Sleep(700u << turn);
    }
    if (!code) return SyncResult::Offline;
    Log("sync: %s HTTP %d", method, code);
    if (code == 403 && answer.find("storageQuotaExceeded") != std::string::npos) return SyncResult::Full;
    if (code == 403 && answer.find("nsufficient") != std::string::npos) return SyncResult::SignedOut;
    return code >= 500 || code == 429 ? SyncResult::Offline : SyncResult::Failed;
}

static SyncFile FileOf(const JsonValue& v) { return { v.str("id"), v.str("name"), v.str("md5Checksum") + "/" + v.str("modifiedTime"), MsOfTime(v.str("modifiedTime")) }; }
static const char kFields[] = "id,name,md5Checksum,modifiedTime";

SyncResult GoogleDrive::List(std::vector<SyncFile>& files) {
    files.clear();
    std::string next;
    do {
        std::string answer;
        JsonValue v;
        if (const SyncResult r = Ask("GET", std::string("/drive/v3/files?spaces=appDataFolder&pageSize=1000&fields=nextPageToken,files(") + kFields + ")" +
                                     (next.empty() ? "" : "&pageToken=" + Encode(next)), "", "", answer); r != SyncResult::Ok) return r;
        const JsonValue* list = JsonParse(answer, v) ? v.get("files") : nullptr;
        if (!list) return SyncResult::Failed;
        for (auto& f : list->items) files.push_back(FileOf(f));
        next = v.str("nextPageToken");
    } while (!next.empty());
    return SyncResult::Ok;
}

SyncResult GoogleDrive::Read(const SyncFile& file, std::string& data) { return Ask("GET", "/drive/v3/files/" + Encode(file.id) + "?alt=media", "", "", data); }

SyncResult GoogleDrive::Write(const std::string& id, const std::string& name, const std::string& data, SyncFile& written) {
    std::string answer;
    SyncResult r;
    int status = 0;
    if (!id.empty()) {
        r = Ask("PATCH", "/upload/drive/v3/files/" + Encode(id) + "?uploadType=media&fields=" + kFields, "application/octet-stream", data, answer, &status);
        if (status == 404) return Write(std::string(), name, data, written);           // removed meanwhile
    } else {
        const std::string line = "lyra" + SyncHex(SyncRandom(12));
        r = Ask("POST", std::string("/upload/drive/v3/files?uploadType=multipart&fields=") + kFields, "multipart/related; boundary=" + line,
                "--" + line + "\r\nContent-Type: application/json; charset=UTF-8\r\n\r\n{\"name\":" + JsonQuote(name) + ",\"parents\":[\"appDataFolder\"]}\r\n--" +
                line + "\r\nContent-Type: application/octet-stream\r\n\r\n" + data + "\r\n--" + line + "--\r\n", answer);
    }
    if (r != SyncResult::Ok) return r;
    JsonValue v;
    if (!JsonParse(answer, v) || v.str("id").empty()) return SyncResult::Failed;
    written = FileOf(v);
    return SyncResult::Ok;
}

SyncResult GoogleDrive::Delete(const std::string& id) {
    std::string answer;
    int status = 0;
    const SyncResult r = Ask("DELETE", "/drive/v3/files/" + Encode(id), "", "", answer, &status);
    return status == 404 ? SyncResult::Ok : r;
}
