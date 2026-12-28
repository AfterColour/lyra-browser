// Lyra - the VPN's door (see VpnDoor.h). One thread and WSAPoll: a page has some dozens of connections.
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mstcpip.h>
#include <windows.h>
#include <bcrypt.h>
#include "browser/VpnDoor.h"
#include <algorithm>
#include <map>
#include <thread>

#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif

namespace {

constexpr size_t kPipe = 64 * 1024, kMaxLinks = 1000, kMaxKept = 2000;
constexpr ULONGLONG kAskAgain[] = { 0, 250, 600, 1200, 2400, 4000 };   // after the first question, ms
constexpr ULONGLONG kGiveUp = 6000;

void Shut(SOCKET& s) { if (s != INVALID_SOCKET) closesocket(s); s = INVALID_SOCKET; }

void MakeReady(SOCKET s) {
    u_long yes = 1;
    ioctlsocket(s, FIONBIO, &yes);
    BOOL noDelay = TRUE;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char*)&noDelay, sizeof(noDelay));
}

sockaddr_in Local(int port) {
    sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = htons((u_short)port);
    return a;
}

// One direction of a connection: filled only when empty.
struct Pipe {
    std::vector<char> data;
    size_t from = 0, to = 0;
    bool ended = false, told = false;                    // no more comes in; the other side knows it
    bool empty() const { return from == to; }

    void put(const std::string& s) { data.assign(s.begin(), s.end()); from = 0; to = s.size(); }
    bool read(SOCKET s) {                                // false: the connection is broken
        if (!empty() || ended) return true;
        if (data.size() < kPipe) data.resize(kPipe);
        const int n = recv(s, data.data(), (int)data.size(), 0);
        if (n > 0) { from = 0; to = (size_t)n; return true; }
        if (n == 0) { ended = true; return true; }
        return WSAGetLastError() == WSAEWOULDBLOCK;
    }
    bool write(SOCKET s) {
        while (!empty()) {
            const int n = send(s, data.data() + from, (int)(to - from), 0);
            if (n <= 0) return n < 0 && WSAGetLastError() == WSAEWOULDBLOCK;
            from += (size_t)n;
        }
        if (ended && !told) { told = true; shutdown(s, SD_SEND); }
        return true;
    }
};

enum class Step { Hello, Login, Ask, Lookup, Join, UpHello, UpLogin, UpAsk, Flow };

struct Link {
    SOCKET in = INVALID_SOCKET, out = INVALID_SOCKET;
    Step step = Step::Hello;
    bool dead = false;
    ULONGLONG until = 0;                                 // a step that takes longer ends the link
    std::string said;                                    // what the other side has said in this step
    std::string host;
    char port[2] = {};
    std::vector<std::string> addresses;                  // 4 or 16 bytes
    size_t at = 0;
    Pipe up, down;
    ~Link() { Shut(in); Shut(out); }
};

struct Question { unsigned short id = 0, type = 1; bool answered = false; std::vector<std::string> found; };

struct Lookup {
    std::string packetName;                              // as it goes in the question
    std::vector<Question> questions;
    ULONGLONG started = 0, ttl = 600;
    size_t asked = 0;
};

struct Kept { std::vector<std::string> addresses; ULONGLONG until = 0; };

std::string LowerName(std::string s) { for (char& c : s) if (c >= 'A' && c <= 'Z') c = (char)(c + 32); return s; }

// "example.com" -> "\7example\3com\0"; empty: not a name.
std::string PacketName(const std::string& host) {
    std::string out;
    size_t a = 0;
    const size_t size = !host.empty() && host.back() == '.' ? host.size() - 1 : host.size();
    if (!size || size > 253) return std::string();
    while (a <= size) {
        size_t b = host.find('.', a);
        if (b == std::string::npos || b > size) b = size;
        if (b == a || b - a > 63) return std::string();
        out += (char)(b - a);
        out.append(host, a, b - a);
        a = b + 1;
    }
    return out + '\0';
}

unsigned Be16(const std::string& s, size_t at) { return (unsigned)(BYTE)s[at] << 8 | (BYTE)s[at + 1]; }

// Past a name in an answer; 0: the packet is broken.
size_t SkipName(const std::string& s, size_t at) {
    while (at < s.size()) {
        const BYTE n = (BYTE)s[at];
        if (!n) return at + 1;
        if ((n & 0xC0) == 0xC0) return at + 2;
        if (n & 0xC0) return 0;
        at += n + 1u;
    }
    return 0;
}

} // namespace

struct Doorman {
    std::shared_ptr<VpnDoor> door;
    VpnRoute route;
    SOCKET listener = INVALID_SOCKET;
    std::vector<SOCKET> dns;
    std::vector<std::unique_ptr<Link>> links;
    std::map<std::string, Lookup> lookups;
    std::map<std::string, Kept> kept;

    ~Doorman() { Shut(listener); for (SOCKET& s : dns) Shut(s); links.clear(); WSACleanup(); }

    // ---- names ---------------------------------------------------------------------------------

    void Send(Lookup& l) {
        for (Question& q : l.questions) {
            if (q.answered) continue;
            std::string p;
            p += (char)(q.id >> 8); p += (char)q.id;
            p.append("\x01\x00\x00\x01\x00\x00\x00\x00\x00\x00", 10);
            p += l.packetName;
            p += '\0'; p += (char)q.type; p += '\0'; p += '\1';
            // The first server first; from the second time on all of them.
            for (size_t i = 0; i < (l.asked ? dns.size() : std::min<size_t>(1, dns.size())); ++i) send(dns[i], p.data(), (int)p.size(), 0);
        }
        ++l.asked;
    }

    void Find(Link& link, ULONGLONG now) {
        BYTE raw[16];
        if (inet_pton(AF_INET, link.host.c_str(), raw) == 1) { link.addresses = { std::string((char*)raw, 4) }; Join(link, now); return; }
        if (inet_pton(AF_INET6, link.host.c_str(), raw) == 1) { link.addresses = { std::string((char*)raw, 16) }; Join(link, now); return; }
        link.step = Step::Lookup;
        link.until = now + kGiveUp + 2000;
        auto k = kept.find(link.host);
        if (k != kept.end() && k->second.until > now) { link.addresses = k->second.addresses; Join(link, now); return; }
        if (lookups.count(link.host)) return;            // asked already: the answer is for both
        Lookup l;
        l.packetName = PacketName(link.host);
        if (l.packetName.empty()) { Refuse(link, 4); return; }
        l.started = now;
        for (int i = 0; i < (route.ipv6 ? 2 : 1); ++i) {
            Question q;
            BCryptGenRandom(nullptr, (PUCHAR)&q.id, sizeof(q.id), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
            q.type = i ? 28 : 1;
            l.questions.push_back(q);
        }
        Send(lookups[link.host] = l);
    }

    void Found(const std::string& host, const std::vector<std::string>& addresses, ULONGLONG keep, ULONGLONG now) {
        if (keep) {
            if (kept.size() > kMaxKept) kept.clear();
            kept[host] = { addresses, now + keep };
        }
        lookups.erase(host);
        for (auto& link : links)
            if (!link->dead && link->step == Step::Lookup && link->host == host) { link->addresses = addresses; Join(*link, now); }
    }

    void Answer(const std::string& s, ULONGLONG now) {
        if (s.size() < 12 || !((BYTE)s[2] & 0x80) || Be16(s, 4) != 1) return;
        const unsigned id = Be16(s, 0), code = (BYTE)s[3] & 15;
        for (auto& [host, l] : lookups)
            for (Question& q : l.questions) {
                if (q.id != id || q.answered) continue;
                const size_t n = l.packetName.size();
                if (s.size() < 12 + n + 4 || LowerName(s.substr(12, n)) != l.packetName || Be16(s, 12 + n) != q.type) return;
                if (code != 0 && code != 3) return;      // the server could not say: asked again
                size_t at = 12 + n + 4;
                for (unsigned i = Be16(s, 6); i; --i) {
                    at = SkipName(s, at);
                    if (!at || at + 10 > s.size()) break;
                    const unsigned type = Be16(s, at), size = Be16(s, at + 8);
                    const ULONGLONG ttl = (ULONGLONG)Be16(s, at + 4) << 16 | Be16(s, at + 6);
                    at += 10;
                    if (at + size > s.size()) break;
                    if (type == q.type && size == (type == 1 ? 4u : 16u)) { q.found.push_back(s.substr(at, size)); l.ttl = std::min(l.ttl, ttl); }
                    at += size;
                }
                q.answered = true;
                bool all = true;
                std::vector<std::string> found;
                for (const Question& o : l.questions) { all = all && o.answered; found.insert(found.end(), o.found.begin(), o.found.end()); }
                // IPv4 first; IPv6 alone only when there is no IPv4: not every VPN leads there.
                if ((q.type == 1 && !q.found.empty()) || all) {
                    const std::string name = host;       // (Found() removes the lookup)
                    Found(name, found, found.empty() ? 5000 : std::max<ULONGLONG>(l.ttl, 30) * 1000, now);
                }
                return;
            }
    }

    // ---- connections ---------------------------------------------------------------------------

    void Refuse(Link& link, int why) {                   // (a few bytes: they fit)
        const char no[10] = { 5, (char)why, 0, 1 };
        send(link.in, no, sizeof(no), 0);
        shutdown(link.in, SD_SEND);
        link.dead = true;
    }

    void Join(Link& link, ULONGLONG now) {
        Shut(link.out);
        if (link.at >= std::min<size_t>(3, link.addresses.size())) { Refuse(link, 4); return; }
        link.out = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (link.out == INVALID_SOCKET) { Refuse(link, 1); return; }
        MakeReady(link.out);
        const sockaddr_in a = Local(route.socks);
        if (connect(link.out, (const sockaddr*)&a, sizeof(a)) && WSAGetLastError() != WSAEWOULDBLOCK) { Refuse(link, 1); return; }
        link.step = Step::Join;
        link.until = now + 3000;
        link.said.clear();
    }

    bool Say(SOCKET s, const std::string& what) { return send(s, what.data(), (int)what.size(), 0) == (int)what.size(); }

    // What the browser says before the connection stands; each step waits for the answer to the last.
    void FromClient(Link& link, ULONGLONG now) {
        char buf[1024];
        const int n = recv(link.in, buf, sizeof(buf), 0);
        if (n <= 0) { if (n == 0 || WSAGetLastError() != WSAEWOULDBLOCK) link.dead = true; return; }
        std::string& s = link.said;
        s.append(buf, (size_t)n);
        if (link.step == Step::Hello) {
            if (s.size() < 2 || s.size() < 2u + (BYTE)s[1]) return;
            if (s[0] != 5 || s.find('\2', 2) == std::string::npos) { link.dead = true; return; }
            if (!Say(link.in, std::string("\5\2", 2))) { link.dead = true; return; }
            s.clear();
            link.step = Step::Login;
        } else if (link.step == Step::Login) {
            if (s.size() < 2 || s.size() < 3u + (BYTE)s[1] || s.size() < 3u + (BYTE)s[1] + (BYTE)s[2u + (BYTE)s[1]]) return;
            const std::string right = std::string(1, '\1') + (char)route.user.size() + route.user + (char)route.password.size() + route.password;
            const bool ok = s == right;
            if (!Say(link.in, std::string(ok ? "\1\0" : "\1\1", 2)) || !ok) { link.dead = true; return; }
            s.clear();
            link.step = Step::Ask;
        } else {
            if (s.size() < 5) return;
            const size_t name = s[3] == 1 ? 4 : s[3] == 4 ? 16 : s[3] == 3 ? 1u + (BYTE)s[4] : 0;
            if (s[0] != 5 || s[1] != 1 || !name) { Refuse(link, 7); return; }
            if (s.size() < 6 + name) return;
            memcpy(link.port, s.data() + 4 + name, 2);
            const std::string rest = s.substr(6 + name);
            if (!rest.empty()) link.up.put(rest);
            if (s[3] == 3) { link.host = LowerName(s.substr(5, name - 1)); Find(link, now); }
            else { link.addresses = { s.substr(4, name) }; Join(link, now); }
        }
    }

    void FromProxy(Link& link, ULONGLONG now) {
        char buf[1024];
        const int n = recv(link.out, buf, sizeof(buf), 0);
        if (n < 0 && WSAGetLastError() == WSAEWOULDBLOCK) return;
        if (n <= 0) { Refuse(link, 1); return; }
        std::string& s = link.said;
        s.append(buf, (size_t)n);
        if (link.step == Step::UpHello) {
            if (s.size() < 2) return;
            if (s[1] != 2 || !Say(link.out, std::string(1, '\1') + (char)route.user.size() + route.user + (char)route.password.size() + route.password)) { Refuse(link, 1); return; }
            s.clear();
            link.step = Step::UpLogin;
        } else if (link.step == Step::UpLogin) {
            if (s.size() < 2) return;
            const std::string& a = link.addresses[link.at];
            if (s[1] || !Say(link.out, std::string("\5\1\0", 3) + (a.size() == 4 ? '\1' : '\4') + a + std::string(link.port, 2))) { Refuse(link, 1); return; }
            s.clear();
            link.step = Step::UpAsk;
            link.until = now + 60000;                    // (the browser gives up by itself)
        } else {
            if (s.size() < 5) return;
            const size_t size = s[3] == 1 ? 10 : s[3] == 4 ? 22 : 7u + (BYTE)s[4];
            if (s[1]) {                                  // another address of the site, if it has one
                const int why = (BYTE)s[1];
                if (link.at + 1 < std::min<size_t>(3, link.addresses.size())) { ++link.at; Join(link, now); }
                else Refuse(link, why);
                return;
            }
            if (s.size() < size) return;
            link.down.put(std::string("\5\0\0\1\0\0\0\0\0\0", 10) + s.substr(size));
            link.step = Step::Flow;
            link.until = 0;
            Flow(link, true, true);
        }
    }

    void Flow(Link& link, bool fromIn, bool fromOut) {
        bool ok = link.up.write(link.out) && link.down.write(link.in);
        if (ok && fromIn) ok = link.up.read(link.in) && link.up.write(link.out);
        if (ok && fromOut) ok = link.down.read(link.out) && link.down.write(link.in);
        if (!ok || (link.up.told && link.down.told)) link.dead = true;
    }

    // ---- the loop ------------------------------------------------------------------------------

    void Work() {
        std::vector<WSAPOLLFD> fds;
        while (!door->m_closed) {
            ULONGLONG now = GetTickCount64(), next = now + 1000;
            fds.clear();
            fds.push_back({ listener, POLLRDNORM, 0 });
            for (SOCKET s : dns) fds.push_back({ s, POLLRDNORM, 0 });
            const size_t first = fds.size(), count = links.size();
            for (auto& p : links) {                      // two places for each; an unused one is skipped by Windows
                Link& l = *p;
                SHORT in = 0, out = 0;
                if (l.step <= Step::Ask) in = POLLRDNORM;
                else if (l.step == Step::Join) out = POLLWRNORM;
                else if (l.step > Step::Join && l.step < Step::Flow) out = POLLRDNORM;
                else if (l.step == Step::Flow) {
                    in = (SHORT)((l.up.empty() && !l.up.ended ? POLLRDNORM : 0) | (l.down.empty() ? 0 : POLLWRNORM));
                    out = (SHORT)((l.down.empty() && !l.down.ended ? POLLRDNORM : 0) | (l.up.empty() ? 0 : POLLWRNORM));
                }
                fds.push_back({ in ? l.in : INVALID_SOCKET, in, 0 });
                fds.push_back({ out ? l.out : INVALID_SOCKET, out, 0 });
                if (l.until) next = std::min(next, l.until);
            }
            for (auto& [host, l] : lookups)
                next = std::min(next, l.started + (l.asked < ARRAYSIZE(kAskAgain) ? kAskAgain[l.asked] : kGiveUp));
            const int ready = WSAPoll(fds.data(), (ULONG)fds.size(), next > now ? (INT)(next - now) : 0);
            if (ready == SOCKET_ERROR) { Sleep(20); continue; }
            now = GetTickCount64();

            for (size_t i = 0; i < count; ++i) {
                Link& l = *links[i];
                const WSAPOLLFD &a = fds[first + i * 2], &b = fds[first + i * 2 + 1];
                const SHORT in = a.events ? a.revents : (SHORT)0, out = b.events ? b.revents : (SHORT)0;
                const SHORT any = POLLRDNORM | POLLHUP | POLLERR;
                if (l.dead || (!in && !out)) continue;
                if (l.step <= Step::Ask) FromClient(l, now);
                else if (l.step == Step::Join) {
                    if (out & (POLLERR | POLLHUP | POLLNVAL)) Refuse(l, 1);
                    else if (Say(l.out, std::string("\5\1\2", 3))) l.step = Step::UpHello;
                    else Refuse(l, 1);
                } else if (l.step == Step::Flow) Flow(l, (in & any) != 0, (out & any) != 0);
                else if (l.step > Step::Join) FromProxy(l, now);
            }
            for (size_t i = 0; i < dns.size(); ++i)
                if (fds[1 + i].revents) {
                    char buf[4096];
                    for (int n; (n = recv(dns[i], buf, sizeof(buf), 0)) > 0;) Answer(std::string(buf, (size_t)n), now);
                }
            if (fds[0].revents)
                for (SOCKET s; (s = accept(listener, nullptr, nullptr)) != INVALID_SOCKET;) {
                    if (links.size() >= kMaxLinks) { closesocket(s); continue; }
                    MakeReady(s);
                    links.push_back(std::make_unique<Link>());
                    links.back()->in = s;
                    links.back()->until = now + 10000;
                }

            std::vector<std::string> lost;
            for (auto& [host, l] : lookups) {
                if (now >= l.started + kGiveUp) lost.push_back(host);
                else if (l.asked < ARRAYSIZE(kAskAgain) && now >= l.started + kAskAgain[l.asked]) Send(l);
            }
            for (const std::string& host : lost) {
                std::vector<std::string> some;           // (IPv6, when the question for IPv4 got no answer)
                for (const Question& q : lookups[host].questions) some.insert(some.end(), q.found.begin(), q.found.end());
                Found(host, some, 0, now);
            }
            for (auto& l : links)
                if (!l->dead && l->until && now >= l->until) { if (l->step > Step::Ask) Refuse(*l, 4); else l->dead = true; }
            links.erase(std::remove_if(links.begin(), links.end(), [](const auto& l) { return l->dead; }), links.end());
        }
    }
};

std::shared_ptr<VpnDoor> VpnDoor::Open(const VpnRoute& route) {
    WSADATA data;
    if (WSAStartup(MAKEWORD(2, 2), &data)) return nullptr;
    auto man = std::make_shared<Doorman>();              // (its end calls WSACleanup)
    man->route = route;
    man->listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in a = Local(0);
    int size = sizeof(a);
    BOOL alone = TRUE;
    setsockopt(man->listener, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char*)&alone, sizeof(alone));
    if (man->listener == INVALID_SOCKET || bind(man->listener, (sockaddr*)&a, sizeof(a)) || listen(man->listener, SOMAXCONN) ||
        getsockname(man->listener, (sockaddr*)&a, &size)) return nullptr;
    MakeReady(man->listener);
    for (int port : route.dns) {
        const SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (s == INVALID_SOCKET) continue;
        MakeReady(s);
        BOOL no = FALSE;                                 // wireproxy is not there yet: no error for that
        DWORD got = 0;
        WSAIoctl(s, SIO_UDP_CONNRESET, &no, sizeof(no), nullptr, 0, &got, nullptr, nullptr);
        const sockaddr_in here = Local(0), to = Local(port);
        bind(s, (const sockaddr*)&here, sizeof(here));   // (else it is open to the local network)
        connect(s, (const sockaddr*)&to, sizeof(to));
        man->dns.push_back(s);
    }
    auto door = std::make_shared<VpnDoor>();
    door->m_port = ntohs(a.sin_port);
    man->door = door;
    std::thread([man] { man->Work(); }).detach();
    return door;
}
