// Lyra - synchronization: a WebDAV server (see WebDav.h).
#include "sync/WebDav.h"
#include "app/Log.h"
#include "common/Platform.h"
#include "sync/Http.h"
#include "sync/SyncCrypto.h"

static const char kFolder[] = "Lyra/";
static const char kProps[] = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<d:propfind xmlns:d=\"DAV:\"><d:prop><d:resourcetype/><d:getetag/>"
                             "<d:getlastmodified/><d:getcontentlength/></d:prop></d:propfind>";
static const char kXml[] = "Content-Type: application/xml; charset=utf-8\r\n";

static bool Fine(int status) { return status >= 200 && status < 300; }

int WebDavDrive::Send(const char* method, const std::string& path, const std::string& headers, const std::string& body, std::string& answer, bool* untrusted) const {
    return SyncHttp(method, url + path, "Authorization: Basic " + SyncBase64(user + ":" + password) + "\r\n" + headers, body, answer, untrusted);
}

// "https://host/path/" from what the user has typed; empty when it cannot be an address.
static std::string Address(std::string s) {
    s.erase(0, s.find_first_not_of(" \t"));
    s.erase(s.find_last_not_of(" \t") + 1);
    if (s.find("://") == std::string::npos) s = "https://" + s;
    s = s.substr(0, s.find_first_of("?#"));
    const size_t host = s.find("://") + 3, path = std::min(s.find('/', host), s.size());
    if (path == host || s.find_first_of("@ \\\"<>", host) < path) return std::string();
    std::string out;
    for (size_t i = 0; i < 8 && i < host; ++i) out += (char)tolower((unsigned char)s[i]);
    out += s.substr(out.size(), path - out.size());
    for (unsigned char c : s.substr(path)) out += c <= 32 || c >= 127 ? SyncUrlEncode(std::string(1, (char)c)) : std::string(1, (char)c);
    if (out.back() != '/') out += '/';
    return out;
}

std::string WebDavDrive::Host() const {
    const size_t host = url.find("://");
    return host == std::string::npos ? url : url.substr(host + 3, url.find('/', host + 3) - host - 3);
}

WebDavDrive::Trouble WebDavDrive::Connect(const std::string& address, const std::string& newUser, const std::string& newPassword) {
    const std::string base = Address(address);
    if (base.empty() || newUser.empty() || newPassword.empty()) return Trouble::BadAddress;
    const bool test = !SyncTestServer().empty() && base.compare(0, SyncTestServer().size() + 1, SyncTestServer() + "/") == 0;
    if (base.compare(0, 8, "https://") != 0 && !test) return base.compare(0, 7, "http://") == 0 ? Trouble::NotSecure : Trouble::BadAddress;

    WebDavDrive next;
    next.user = newUser;
    next.password = newPassword;
    std::string answer;
    Trouble trouble = Trouble::NoServer;
    // As it was typed, then where Nextcloud and ownCloud have the files.
    for (const char* more : { "", "remote.php/webdav/" }) {
        next.url = base + more;
        bool untrusted = false;
        const int status = next.Send("PROPFIND", "", std::string("Depth: 0\r\n") + kXml, kProps, answer, &untrusted);
        Log("sync: the server answers %d", status);
        if (!status) return untrusted ? Trouble::Untrusted : Trouble::NoServer;
        if (status == 207) { trouble = Trouble::None; break; }
        if (status == 401 || status == 403) trouble = Trouble::WrongPassword;
        else if (trouble != Trouble::WrongPassword) trouble = status >= 500 ? Trouble::NoServer : Trouble::NotWebDav;
    }
    if (trouble != Trouble::None) return trouble;
    const int made = next.Send("MKCOL", kFolder, "", "", answer);
    if (!Fine(made) && next.Send("PROPFIND", kFolder, std::string("Depth: 0\r\n") + kXml, kProps, answer) != 207) {
        Log("sync: no folder on the server, HTTP %d", made);
        return Trouble::NoFolder;
    }
    *this = next;
    return Trouble::None;
}

SyncResult WebDavDrive::Ask(const char* method, const std::string& path, const std::string& headers, const std::string& body, std::string& answer, int& status) {
    for (int turn = 0; turn < 4; ++turn) {
        status = Send(method, path, headers, body, answer);
        if (Fine(status)) return SyncResult::Ok;
        // Busy, or the file is locked for a moment: once more, a little later.
        const bool slow = status == 423 || status == 429 || (status >= 500 && status != 507);
        if (!slow || turn == 3) break;
        Sleep(700u << turn);
    }
    if (!status) return SyncResult::Offline;
    Log("sync: %s HTTP %d", method, status);
    return status == 401 ? SyncResult::SignedOut : status == 507 || status == 413 ? SyncResult::Full
        : status == 423 || status == 429 || status >= 500 ? SyncResult::Offline : SyncResult::Failed;
}

SyncResult WebDavDrive::List(std::vector<SyncFile>& files) {
    files.clear();
    std::string answer;
    int status = 0;
    const SyncResult r = Ask("PROPFIND", kFolder, std::string("Depth: 1\r\n") + kXml, kProps, answer, status);
    if (status == 404) return SyncResult::Ok;                  // the folder is made with the next file
    if (r != SyncResult::Ok) return r;
    if (status != 207) return SyncResult::Failed;              // a page to sign in to some network, for one
    for (auto& f : WebDavFiles(answer)) if (SyncIsFileName(f.name)) files.push_back(f);
    return SyncResult::Ok;
}

SyncResult WebDavDrive::Read(const SyncFile& file, std::string& data) {
    int status = 0;
    return Ask("GET", kFolder + file.name, "", "", data, status);
}

SyncResult WebDavDrive::Write(const std::string&, const std::string& name, const std::string& data, SyncFile& written) {
    std::string answer;
    int status = 0;
    SyncResult r = Ask("PUT", kFolder + name, "Content-Type: application/octet-stream\r\n", data, answer, status);
    if (status == 404 || status == 409) {                      // somebody has removed the folder
        Send("MKCOL", kFolder, "", "", answer);
        r = Ask("PUT", kFolder + name, "Content-Type: application/octet-stream\r\n", data, answer, status);
    }
    if (r == SyncResult::Ok) written = { name, name, std::string(), SyncNowMs() };
    return r;
}

SyncResult WebDavDrive::Delete(const std::string& id) {
    std::string answer;
    int status = 0;
    const SyncResult r = Ask("DELETE", kFolder + id, "", "", answer, status);
    return status == 404 ? SyncResult::Ok : r;
}
