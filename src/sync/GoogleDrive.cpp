// Lyra - synchronization: the user's Google Drive (see GoogleDrive.h).
#include "sync/GoogleDrive.h"
#include "app/Log.h"
#include "core/Json.h"
#include "core/StringUtils.h"
#include "common/Platform.h"
#include "sync/Http.h"
#include "sync/SyncCrypto.h"

// The id of Lyra at Google. It is no secret, and neither is the "secret" of a desktop program:
// every copy has it, which is why the sign-in has its own proof (PKCE). Made by CMakeLists.txt.
#include "GoogleClient.h"

struct Place { std::string sign, token, revoke, api; };

static const Place& Where() {
    static const Place p = SyncTestServer().empty()
        ? Place{ "https://accounts.google.com/o/oauth2/v2/auth", "https://oauth2.googleapis.com/token", "https://oauth2.googleapis.com/revoke", "https://www.googleapis.com" }
        : Place{ SyncTestServer() + "/auth", SyncTestServer() + "/token", SyncTestServer() + "/revoke", SyncTestServer() };
    return p;
}
static std::string ClientId() { return SyncTestServer().empty() ? kClientId : "lyra-test"; }
bool GoogleDrive::Available() { return !ClientId().empty(); }

static std::string UrlSafe(std::string s) {
    s = SyncBase64(s);
    for (char& c : s) c = c == '+' ? '-' : c == '/' ? '_' : c;
    while (!s.empty() && s.back() == '=') s.pop_back();
    return s;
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

// ---- the sign-in -----------------------------------------------------------
GoogleDrive::SignIn GoogleDrive::BeginSignIn() {
    SignIn s;
    s.verifier = UrlSafe(SyncRandom(32));
    s.state = UrlSafe(SyncRandom(16));
    const std::string port = SyncRandom(2);
    s.redirect = "http://127.0.0.1:" + std::to_string(49152 + (((unsigned char)port[0] << 8 | (unsigned char)port[1]) & 0x3FFF)) + "/lyra-sync";
    s.url = Where().sign + "?response_type=code&access_type=offline&prompt=consent&code_challenge_method=S256&client_id=" + SyncUrlEncode(ClientId()) +
        "&scope=" + SyncUrlEncode("https://www.googleapis.com/auth/drive.appdata") + "&redirect_uri=" + SyncUrlEncode(s.redirect) +
        "&state=" + s.state + "&code_challenge=" + UrlSafe(SyncSha256(s.verifier));
    return s;
}

static std::string Field(const std::string& url, const std::string& name) {
    size_t p = url.find('?');
    const size_t end = std::min(url.find('#'), url.size());
    while (p < end) {
        const size_t e = std::min(url.find('&', ++p), end);
        if (url.compare(p, name.size() + 1, name + "=") == 0) return SyncUrlDecode(url.substr(p + name.size() + 1, e - p - name.size() - 1), true);
        p = e;
    }
    return std::string();
}

bool GoogleDrive::IsAnswer(const SignIn& s, const std::string& url) {
    return !s.redirect.empty() && url.compare(0, s.redirect.size() + 1, s.redirect + "?") == 0 && Field(url, "state") == s.state;
}

SyncResult GoogleDrive::Token(const std::string& form) {
    std::string answer, body = form + "&client_id=" + SyncUrlEncode(ClientId());
    if (*kClientSecret) body += std::string("&client_secret=") + SyncUrlEncode(kClientSecret);
    const int status = SyncHttp("POST", Where().token, "Content-Type: application/x-www-form-urlencoded\r\n", body, answer);
    JsonValue v;
    if (status != 200 || !JsonParse(answer, v)) {
        JsonValue why;
        Log("sync: token HTTP %d %s", status, JsonParse(answer, why) ? why.str("error").substr(0, 40).c_str() : "");
        m_access.clear();
        return !status || status >= 500 ? SyncResult::Offline : SyncResult::SignedOut;
    }
    m_access = v.str("access_token");
    const JsonValue* n = v.get("expires_in");
    m_accessUntil = SyncNowMs() + (long long)((n ? n->n : 3600) - 120) * 1000;
    if (const std::string r = v.str("refresh_token"); !r.empty()) refreshToken = r;
    // The user can untick the right on Google's page.
    if (const std::string scope = v.str("scope"); !scope.empty() && scope.find("drive.appdata") == std::string::npos) return SyncResult::SignedOut;
    return m_access.empty() ? SyncResult::Failed : SyncResult::Ok;
}

SyncResult GoogleDrive::FinishSignIn(const SignIn& s, const std::string& url) {
    const std::string code = Field(url, "code");
    if (code.empty()) return SyncResult::SignedOut;
    const SyncResult r = Token("grant_type=authorization_code&code=" + SyncUrlEncode(code) + "&code_verifier=" + s.verifier + "&redirect_uri=" + SyncUrlEncode(s.redirect));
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
    if (last && !refreshToken.empty()) SyncHttp("POST", Where().revoke, "Content-Type: application/x-www-form-urlencoded\r\n", "token=" + SyncUrlEncode(refreshToken), answer);
    *this = GoogleDrive();
}

// ---- the files -------------------------------------------------------------
SyncResult GoogleDrive::Ask(const char* method, const std::string& path, const std::string& type, const std::string& body, std::string& answer, int* status) {
    int code = 0;
    for (int turn = 0; turn < 4; ++turn) {
        if (m_access.empty() || SyncNowMs() > m_accessUntil)
            if (const SyncResult r = Token("grant_type=refresh_token&refresh_token=" + SyncUrlEncode(refreshToken)); r != SyncResult::Ok) return r;
        code = SyncHttp(method, Where().api + path, "Authorization: Bearer " + m_access + "\r\n" + (type.empty() ? "" : "Content-Type: " + type + "\r\n"), body, answer);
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
                                     (next.empty() ? "" : "&pageToken=" + SyncUrlEncode(next)), "", "", answer); r != SyncResult::Ok) return r;
        const JsonValue* list = JsonParse(answer, v) ? v.get("files") : nullptr;
        if (!list) return SyncResult::Failed;
        for (auto& f : list->items) files.push_back(FileOf(f));
        next = v.str("nextPageToken");
    } while (!next.empty());
    return SyncResult::Ok;
}

SyncResult GoogleDrive::Read(const SyncFile& file, std::string& data) { return Ask("GET", "/drive/v3/files/" + SyncUrlEncode(file.id) + "?alt=media", "", "", data); }

SyncResult GoogleDrive::Write(const std::string& id, const std::string& name, const std::string& data, SyncFile& written) {
    std::string answer;
    SyncResult r;
    int status = 0;
    if (!id.empty()) {
        r = Ask("PATCH", "/upload/drive/v3/files/" + SyncUrlEncode(id) + "?uploadType=media&fields=" + kFields, "application/octet-stream", data, answer, &status);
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
    const SyncResult r = Ask("DELETE", "/drive/v3/files/" + SyncUrlEncode(id), "", "", answer, &status);
    return status == 404 ? SyncResult::Ok : r;
}
