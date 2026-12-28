// Lyra: the door of the VPN for pages: a SOCKS5 proxy on 127.0.0.1 in front of wireproxy.exe. It looks
// names up itself, through the tunnel, asking again soon when an answer is lost and keeping the
// answers for a while: wireproxy waits five seconds for a lost packet and keeps nothing.
#pragma once
#include <atomic>
#include <memory>
#include <string>
#include <vector>

struct VpnRoute {
    int socks = 0;                       // wireproxy's own proxy
    std::vector<int> dns;                // UDP ports that lead to the DNS servers of the VPN
    std::string user, password;          // of both proxies
    bool ipv6 = false;                   // the tunnel has an IPv6 address
};

class VpnDoor {
public:
    // The port is taken at once and served by a thread of its own; null: no port to be had.
    static std::shared_ptr<VpnDoor> Open(const VpnRoute& route);
    int Port() const { return m_port; }
    void Close() { m_closed = true; }    // within a second, with every connection through it
private:
    int m_port = 0;
    std::atomic<bool> m_closed = false;
    friend struct Doorman;
};
