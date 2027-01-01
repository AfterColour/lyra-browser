// Lyra - the HTTP proxy between the Edge engine and the VPN (see EdgeProxy.h).
#include <winsock2.h>
#include <ws2tcpip.h>
#include "browser/EdgeProxy.h"
#include "app/Log.h"
#include "common/Platform.h"

#include <bcrypt.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <thread>
#include <vector>

namespace {

constexpr int kMaxLinks = 400;
constexpr size_t kMaxHead = 64 * 1024;

std::mutex s_lock;
int s_socks = 0;
std::string s_socksPassword;
std::atomic<int> s_links = 0;

struct Socket {
    SOCKET s = INVALID_SOCKET;
    Socket(SOCKET s = INVALID_SOCKET) : s(s) {}
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;
    ~Socket() { if (s != INVALID_SOCKET) closesocket(s); }
};

bool Say(SOCKET s, const std::string& what) {
    for (size_t at = 0; at < what.size();) {
        const int n = send(s, what.data() + at, (int)(what.size() - at), 0);
        if (n <= 0) return false;
        at += (size_t)n;
    }
    return true;
}

bool Take(SOCKET s, char* to, int size) { return recv(s, to, size, MSG_WAITALL) == size; }

std::string Lower(std::string s) { for (char& c : s) if (c >= 'A' && c <= 'Z') c = (char)(c + 32); return s; }

std::string Base64(const std::string& s) {
    static const char k[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (size_t i = 0; i < s.size(); i += 3) {
        const unsigned v = (BYTE)s[i] << 16 | (i + 1 < s.size() ? (BYTE)s[i + 1] << 8 : 0) | (i + 2 < s.size() ? (BYTE)s[i + 2] : 0);
        out += k[v >> 18]; out += k[v >> 12 & 63];
        out += i + 1 < s.size() ? k[v >> 6 & 63] : '=';
        out += i + 2 < s.size() ? k[v & 63] : '=';
    }
    return out;
}

// The connection to the site, through the VPN's proxy: it looks the name up itself.
SOCKET Reach(const std::string& host, int port) {
    std::string password;
    int socks;
    { std::lock_guard<std::mutex> g(s_lock); socks = s_socks; password = s_socksPassword; }
    if (!socks || host.empty() || host.size() > 255) return INVALID_SOCKET;
    Socket out(socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
    sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = htons((u_short)socks);
    DWORD wait = 65000;                                  // (the other proxy gives up sooner)
    BOOL yes = TRUE;
    setsockopt(out.s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&wait, sizeof(wait));
    setsockopt(out.s, IPPROTO_TCP, TCP_NODELAY, (const char*)&yes, sizeof(yes));
    if (connect(out.s, (const sockaddr*)&a, sizeof(a))) return INVALID_SOCKET;
    char r[256];
    if (!Say(out.s, std::string("\5\1\2", 3)) || !Take(out.s, r, 2) || r[1] != 2) return INVALID_SOCKET;
    if (!Say(out.s, std::string("\1\4lyra", 6) + (char)password.size() + password) || !Take(out.s, r, 2) || r[1]) return INVALID_SOCKET;
    BYTE raw[16];
    std::string ask("\5\1\0", 3);
    if (inet_pton(AF_INET, host.c_str(), raw) == 1) ask += '\1' + std::string((char*)raw, 4);
    else if (inet_pton(AF_INET6, host.c_str(), raw) == 1) ask += '\4' + std::string((char*)raw, 16);
    else ask += std::string(1, '\3') + (char)host.size() + host;
    ask += (char)(port >> 8);
    ask += (char)port;
    if (!Say(out.s, ask) || !Take(out.s, r, 4) || r[1]) return INVALID_SOCKET;
    const int rest = r[3] == 1 ? 6 : r[3] == 4 ? 18 : 0;
    if (!rest || !Take(out.s, r, rest)) return INVALID_SOCKET;
    return std::exchange(out.s, INVALID_SOCKET);
}

// Both directions until both have ended. A side that does not take what it gets holds up the other one.
void Flow(SOCKET a, SOCKET b) {
    std::vector<char> buf(64 * 1024);
    const SOCKET side[2] = { a, b };
    bool ended[2] = {};
    DWORD none = 0;
    setsockopt(b, SOL_SOCKET, SO_RCVTIMEO, (const char*)&none, sizeof(none));
    setsockopt(a, SOL_SOCKET, SO_RCVTIMEO, (const char*)&none, sizeof(none));
    while (!ended[0] || !ended[1]) {
        WSAPOLLFD f[2];
        for (int i = 0; i < 2; ++i) f[i] = { ended[i] ? INVALID_SOCKET : side[i], POLLRDNORM, 0 };
        if (WSAPoll(f, 2, -1) == SOCKET_ERROR) return;
        for (int i = 0; i < 2; ++i) {
            if (ended[i] || !f[i].revents) continue;
            const int n = recv(side[i], buf.data(), (int)buf.size(), 0);
            if (n < 0) return;
            if (n == 0) { ended[i] = true; shutdown(side[!i], SD_SEND); continue; }
            for (int at = 0; at < n;) {
                const int sent = send(side[!i], buf.data() + at, n - at, 0);
                if (sent <= 0) return;
                at += sent;
            }
        }
    }
}

void Refuse(SOCKET s, const char* status, const char* more = "") {
    Say(s, std::string("HTTP/1.1 ") + status + "\r\n" + more + "Content-Length: 0\r\nConnection: close\r\n\r\n");
    shutdown(s, SD_SEND);
    char rest[512];
    DWORD wait = 2000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&wait, sizeof(wait));
    while (recv(s, rest, sizeof(rest), 0) > 0) {}        // (else the answer can be lost)
}

// One connection of the engine's: "CONNECT host:port", or for http: one request with the whole address.
void Serve(SOCKET in) {
    Socket client(in);
    DWORD wait = 30000;
    BOOL yes = TRUE;
    setsockopt(in, SOL_SOCKET, SO_RCVTIMEO, (const char*)&wait, sizeof(wait));
    setsockopt(in, IPPROTO_TCP, TCP_NODELAY, (const char*)&yes, sizeof(yes));
    std::string head;
    size_t end;
    while ((end = head.find("\r\n\r\n")) == std::string::npos) {
        char buf[4096];
        const int n = head.size() < kMaxHead ? recv(in, buf, sizeof(buf), 0) : 0;
        if (n <= 0) return;
        head.append(buf, (size_t)n);
    }
    const std::string after = head.substr(end + 4);
    head.resize(end + 2);

    const size_t line = head.find("\r\n"), a = head.find(' '), b = head.find(' ', a + 1);
    if (a == std::string::npos || b == std::string::npos || b > line) { Refuse(in, "400 Bad Request"); return; }
    const std::string method = head.substr(0, a);
    std::string target = head.substr(a + 1, b - a - 1), path = "/", kept;
    bool let = false;
    for (size_t at = line + 2; at < head.size();) {
        const size_t e = head.find("\r\n", at);
        const std::string field = head.substr(at, e - at), name = Lower(field.substr(0, field.find(':')));
        at = e + 2;
        if (name == "proxy-authorization") let = let || field.substr(name.size()) == ": Basic " + Base64("lyra:" + EdgeProxyPassword());
        else if (name != "proxy-connection" && name != "connection") kept += field + "\r\n";
        else if (Lower(field).find("upgrade") != std::string::npos) kept += "Connection: Upgrade\r\n";
    }
    if (!let) { Refuse(in, "407 Proxy Authentication Required", "Proxy-Authenticate: Basic realm=\"Lyra VPN\"\r\n"); return; }

    const bool tunnel = method == "CONNECT";
    if (!tunnel) {
        if (Lower(target.substr(0, 7)) != "http://") { Refuse(in, "400 Bad Request"); return; }
        target.erase(0, 7);
        const size_t slash = target.find_first_of("/?");
        if (slash != std::string::npos) { path = (target[slash] == '?' ? "/" : "") + target.substr(slash); target.resize(slash); }
    }
    int port = tunnel ? 443 : 80;
    const size_t colon = target.find_last_of(':');
    if (colon != std::string::npos && target.find(']', colon) == std::string::npos) { port = atoi(target.c_str() + colon + 1); target.resize(colon); }
    if (target.size() > 2 && target.front() == '[' && target.back() == ']') target = target.substr(1, target.size() - 2);

    Socket site(port > 0 && port < 65536 ? Reach(target, port) : INVALID_SOCKET);
    if (site.s == INVALID_SOCKET) { Refuse(in, "502 Bad Gateway"); return; }
    if (tunnel) {
        if (!Say(in, "HTTP/1.1 200 Connection established\r\n\r\n") || !Say(site.s, after)) return;
    } else {
        // (each request on a connection of its own: the next one may be for another site)
        if (kept.find("Connection: Upgrade\r\n") == std::string::npos) kept += "Connection: close\r\n";
        if (!Say(site.s, method + " " + path + " HTTP/1.1\r\n" + kept + "\r\n" + after)) return;
    }
    Flow(in, site.s);
}

int Listen() {
    WSADATA data;
    if (WSAStartup(MAKEWORD(2, 2), &data)) return 0;
    const SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int size = sizeof(a);
    BOOL alone = TRUE;
    setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char*)&alone, sizeof(alone));
    if (s == INVALID_SOCKET || bind(s, (sockaddr*)&a, sizeof(a)) || listen(s, SOMAXCONN) || getsockname(s, (sockaddr*)&a, &size)) {
        if (s != INVALID_SOCKET) closesocket(s);
        Log("edge: no port for the way through the VPN");
        return 0;
    }
    std::thread([s] {                                    // for as long as Lyra runs
        for (;;) {
            const SOCKET in = accept(s, nullptr, nullptr);
            if (in == INVALID_SOCKET) { Sleep(100); continue; }
            if (s_links >= kMaxLinks) { closesocket(in); continue; }
            ++s_links;
            try { std::thread([in] { Serve(in); --s_links; }).detach(); }
            catch (...) { closesocket(in); --s_links; }
        }
    }).detach();
    return ntohs(a.sin_port);
}

} // namespace

void EdgeProxySet(int socksPort, const std::string& password) {
    std::lock_guard<std::mutex> g(s_lock);
    s_socks = socksPort;
    s_socksPassword = password;
}

int EdgeProxyPort() {
    static int port = 0;
    if (!port) { EdgeProxyPassword(); port = Listen(); }
    return port;
}

const std::string& EdgeProxyPassword() {
    static const std::string password = [] {
        BYTE b[16];
        BCryptGenRandom(nullptr, b, sizeof(b), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
        std::string s;
        for (BYTE x : b) { s += "0123456789abcdef"[x >> 4]; s += "0123456789abcdef"[x & 15]; }
        return s;
    }();
    return password;
}
