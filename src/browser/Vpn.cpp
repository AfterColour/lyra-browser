// Lyra — VPN только для браузера: серверы WireGuard, запуск wireproxy.exe и слежение за связью.
#include "browser/Vpn.h"
#include "app/Log.h"
#include "browser/EdgeTabs.h"
#include "browser/Favicons.h"
#include "browser/Location.h"
#include "browser/SiteWarnings.h"
#include "browser/SystemProxy.h"
#include "browser/Tab.h"
#include "browser/TabManager.h"
#include "browser/VpnDoor.h"
#include "browser/EdgeProxy.h"
#include "browser/WebContext.h"
#include "core/Constants.h"
#include "core/Json.h"
#include "core/Localization.h"
#include "core/Settings.h"
#include "core/StringUtils.h"
#include "core/Url.h"
#include "ui/Chrome.h"
#include "ui/Dialogs.h"
#include "ui/MainWindow.h"
#include "ui/VpnPanel.h"
#include "ui/Windows.h"
#include "ui/settings/SettingsWindow.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <bcrypt.h>
#include <wincrypt.h>
#include <winhttp.h>
#include <atomic>
#include <fstream>
#include <set>
#include <sstream>
#include <thread>

namespace {

// ---- the list ---------------------------------------------------------------------------------

std::vector<VpnServer> s_servers;
std::wstring s_found;                                    // a downloaded .conf that is not added yet

std::wstring File() { return g_settingsDir + L"\\vpn.dat"; }

std::string Protect(const std::string& plain, bool encrypt) {
    static const char kEntropy[] = "Lyra VPN servers";
    DATA_BLOB in = { (DWORD)plain.size(), (BYTE*)plain.data() }, out = {};
    DATA_BLOB entropy = { (DWORD)sizeof(kEntropy), (BYTE*)kEntropy };
    const BOOL ok = encrypt
        ? CryptProtectData(&in, L"Lyra", &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)
        : CryptUnprotectData(&in, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out);
    if (!ok) return std::string();
    std::string s((const char*)out.pbData, out.cbData);
    SecureZeroMemory(out.pbData, out.cbData);
    LocalFree(out.pbData);
    return s;
}

std::string ReadAll(const std::wstring& path, size_t limit) {
    std::ifstream f(path, std::ios::binary);
    std::string s(limit + 1, '\0');
    f.read(s.data(), (std::streamsize)s.size());
    s.resize((size_t)std::max<std::streamsize>(0, f.gcount()));
    return s.size() > limit ? std::string() : s;
}

void Load() {
    const std::string kept = ReadAll(File(), 8u << 20);
    if (kept.empty()) return;
    JsonValue root;
    if (!JsonParse(Protect(kept, false), root) || !root.isArray()) { Log("vpn: the list of servers cannot be read"); return; }
    for (const JsonValue& v : root.items) {
        VpnServer s { v.str("id"), ToWide(v.str("name")), v.str("zone"), v.str("conf") };
        if (!s.id.empty() && !s.conf.empty()) s_servers.push_back(std::move(s));
    }
}

void Save() {
    std::string j = "[";
    for (const VpnServer& s : s_servers)
        j += (j.size() > 1 ? "," : "") + std::string("{\"id\":") + JsonQuote(s.id) + ",\"name\":" + JsonQuote(ToUtf8(s.name)) +
             ",\"zone\":" + JsonQuote(s.zone) + ",\"conf\":" + JsonQuote(s.conf) + "}";
    const std::string kept = Protect(j + "]", true);
    SecureZeroMemory(j.data(), j.size());
    if (kept.empty()) { Log("vpn: the list could not be encrypted"); return; }
    CreateDirectoryW(g_settingsDir.c_str(), nullptr);
    const std::wstring tmp = File() + L".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        f.write(kept.data(), (std::streamsize)kept.size());
        if (!f) { Log("vpn: the list could not be saved"); return; }
    }
    MoveFileExW(tmp.c_str(), File().c_str(), MOVEFILE_REPLACE_EXISTING);
}

std::string Hex(size_t bytes) {
    std::vector<BYTE> b(bytes);
    BCryptGenRandom(nullptr, b.data(), (ULONG)b.size(), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    std::string s;
    for (BYTE c : b) { s += "0123456789abcdef"[c >> 4]; s += "0123456789abcdef"[c & 15]; }
    return s;
}

VpnServer* Find(const std::string& id) {
    for (VpnServer& s : s_servers) if (s.id == id) return &s;
    return nullptr;
}

// ---- a WireGuard file ---------------------------------------------------------------------------

std::string Trim(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}

std::string Lower(std::string s) { for (char& c : s) c = (char)tolower((unsigned char)c); return s; }

struct Conf {
    std::string key, address, dns, mtu, publicKey, presharedKey, endpoint, allowed, comments;
    int peers = 0;
    bool amnezia = false;                                // AmneziaWG: its own protocol
};

bool IsKey(const std::string& s) {                       // 32 bytes in Base64
    if (s.size() != 44 || s[43] != '=') return false;
    return s.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/") == 43;
}

Conf Parse(const std::string& text) {
    Conf c;
    std::string section;
    std::istringstream in(text.compare(0, 3, "\xEF\xBB\xBF") == 0 ? text.substr(3) : text);
    for (std::string line; std::getline(in, line);) {
        const size_t hash = line.find('#');
        if (hash != std::string::npos) { c.comments += line.substr(hash + 1) + "\n"; line.resize(hash); }
        line = Trim(line);
        if (line.empty()) continue;
        if (line[0] == '[') { section = Lower(line); if (section == "[peer]") ++c.peers; continue; }
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = Lower(Trim(line.substr(0, eq))), v = Trim(line.substr(eq + 1));
        if (section == "[interface]") {
            auto add = [&](std::string& to) { to += (to.empty() ? "" : ", ") + v; };
            if (k == "privatekey") c.key = v;
            else if (k == "address") add(c.address);
            else if (k == "dns") add(c.dns);
            else if (k == "mtu") c.mtu = v;
            else if (k == "jc" || k == "s1" || k == "h1") c.amnezia = true;
        } else if (section == "[peer]" && c.peers == 1) {
            if (k == "publickey") c.publicKey = v;
            else if (k == "presharedkey") c.presharedKey = v;
            else if (k == "endpoint") c.endpoint = v;
            else if (k == "allowedips") c.allowed += (c.allowed.empty() ? "" : ", ") + v;
        }
    }
    return c;
}

// Only addresses: a list of DNS servers may also name search domains.
std::vector<std::string> Addresses(const std::string& list) {
    std::vector<std::string> out;
    std::istringstream in(list);
    for (std::string one; std::getline(in, one, ',');) {
        one = Trim(one);
        BYTE raw[16];
        const std::string bare = one.substr(0, one.find('/'));
        if (InetPtonA(AF_INET, bare.c_str(), raw) == 1 || InetPtonA(AF_INET6, bare.c_str(), raw) == 1) out.push_back(one);
    }
    return out;
}

std::string Joined(const std::vector<std::string>& list) {
    std::string s;
    for (const std::string& one : list) s += (s.empty() ? "" : ", ") + one;
    return s;
}

bool Usable(const Conf& c) {
    return IsKey(c.key) && IsKey(c.publicKey) && (c.presharedKey.empty() || IsKey(c.presharedKey)) &&
           !c.endpoint.empty() && c.endpoint.find_first_of(" $%") == std::string::npos && !Addresses(c.address).empty();
}

// ---- the place of a server ----------------------------------------------------------------------

// The services name the server in the file's name, in a comment or in its address:
// "wg-NL-12.conf", "# US-CA#38", "se-mma-wg-001.conf", "nl1.wg.example.net".
std::string ZoneOfCountry(const std::string& country, const std::string& state) {
    static const std::pair<const char*, const char*> kMain[] = {
        { "AU", "Australia/Sydney" }, { "BR", "America/Sao_Paulo" }, { "CA", "America/Toronto" }, { "ES", "Europe/Madrid" },
        { "ID", "Asia/Jakarta" }, { "MX", "America/Mexico_City" }, { "PT", "Europe/Lisbon" }, { "RU", "Europe/Moscow" },
    };
    if (country == "US") {
        static const std::set<std::string> west = { "CA", "WA", "OR", "NV" }, middle = { "TX", "IL", "MO", "MN", "WI", "TN", "LA", "OK", "KS", "IA", "NE", "AL", "MS", "AR" },
                                           mountain = { "CO", "UT", "NM", "MT", "WY", "ID" };
        if (state == "AZ") return "America/Phoenix";
        return west.count(state) ? "America/Los_Angeles" : middle.count(state) ? "America/Chicago" : mountain.count(state) ? "America/Denver" : "America/New_York";
    }
    for (const auto& m : kMain) if (country == m.first) return m.second;
    for (const Place& p : Places()) if (p.country == country) return p.zone;
    return std::string();
}

std::string GuessZone(const std::string& text, bool anyCase) {
    std::vector<std::string> words;
    std::string w;
    for (char c : text + " ") {
        if (isalpha((unsigned char)c)) w += c;
        else if (!w.empty()) { words.push_back(w); w.clear(); }
    }
    // A city by its English name: "Windscribe-Amsterdam", "New York".
    std::string flat = " ";
    for (const std::string& x : words) flat += Lower(x) + " ";
    for (const Place& p : Places()) {
        std::string city = p.zone.substr(p.zone.find_last_of('/') + 1);
        std::replace(city.begin(), city.end(), '_', ' ');
        if (city.size() > 3 && flat.find(" " + Lower(city) + " ") != std::string::npos) return p.zone;
    }
    // ... or a country: "AirVPN_Netherlands".
    for (const Place& p : Places())
        if (p.english.size() > 3 && flat.find(" " + Lower(p.english) + " ") != std::string::npos) return ZoneOfCountry(p.country, "");
    for (size_t i = 0; i < words.size(); ++i) {
        std::string c = words[i], next = i + 1 < words.size() ? words[i + 1] : std::string();
        if (c.size() != 2) continue;
        const bool upper = isupper((unsigned char)c[0]) && isupper((unsigned char)c[1]);
        if (!upper && !(anyCase && i == 0)) continue;
        for (char& x : c) x = (char)toupper((unsigned char)x);
        for (char& x : next) x = (char)toupper((unsigned char)x);
        const std::string zone = ZoneOfCountry(c == "UK" ? "GB" : c, next);
        if (!zone.empty()) return zone;
    }
    return std::string();
}

std::string PlaceOf(const std::wstring& file, const Conf& c) {
    const std::string name = ToUtf8(file);
    // Small letters count only where the word cannot be an ordinary one ("my-vpn", "to-office").
    const std::string low = Lower(name);
    const bool serverName = low.find("-wg-") != std::string::npos || (low.size() > 2 && isdigit((unsigned char)low[2]));
    std::string zone = GuessZone(name, serverName);
    if (zone.empty()) zone = GuessZone(c.comments, false);
    if (zone.empty()) {
        const std::string host = c.endpoint.substr(0, c.endpoint.find(':'));
        if (Addresses(host).empty() && std::count(host.begin(), host.end(), '.') >= 2 && host.size() > 2 && !isalpha((unsigned char)host[2]))
            zone = GuessZone(host.substr(0, host.find('.')), true);
    }
    return zone;
}

// ---- the connection ----------------------------------------------------------------------------

enum Event { kConnecting, kSlow, kOn, kLost, kBroken };

// What one run of the VPN needs; its thread has a copy of its own.
struct Run {
    unsigned number = 0;
    Conf conf;
    int socks = 0, http = 0, info = 0;                   // ports on 127.0.0.1
    std::vector<int> names;                              // ... and UDP ones that lead to the DNS servers
    std::shared_ptr<VpnDoor> door;                       // what the pages use
    std::string password;
    std::wstring file;                                   // wireproxy's settings while it starts (without the private key)
    HANDLE stop = nullptr;
    ~Run() { if (door) door->Close(); if (stop) CloseHandle(stop); SecureZeroMemory(conf.key.data(), conf.key.size()); }
};

VpnState s_state = VpnState::Off;
bool s_slow = false, s_broken = false;
unsigned s_runs = 0;
std::shared_ptr<Run> s_run;

int FreePort(int type = SOCK_STREAM) {
    WSADATA data;
    if (WSAStartup(MAKEWORD(2, 2), &data)) return 0;
    int port = 0;
    const SOCKET s = socket(AF_INET, type, 0);
    sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int size = sizeof(a);
    if (s != INVALID_SOCKET && !bind(s, (sockaddr*)&a, sizeof(a)) && !getsockname(s, (sockaddr*)&a, &size)) port = ntohs(a.sin_port);
    if (s != INVALID_SOCKET) closesocket(s);
    WSACleanup();
    return port;
}

// Without a DNS server names would be looked up by Windows, outside the tunnel.
std::vector<std::string> DnsServers(const Conf& c) {
    std::vector<std::string> dns = Addresses(c.dns);
    if (dns.empty()) dns.push_back("1.1.1.1");
    return dns;
}

std::string ProxyConf(const Run& r) {
    const Conf& c = r.conf;
    const std::string local = "BindAddress = 127.0.0.1:";
    const std::vector<std::string> dns = DnsServers(c);
    std::string s = "[Interface]\nPrivateKey = $LYRA_VPN_KEY\nAddress = " + Joined(Addresses(c.address)) + "\nDNS = " + Joined(dns) + "\n";
    if (!c.mtu.empty() && c.mtu.find_first_not_of("0123456789") == std::string::npos) s += "MTU = " + c.mtu + "\n";
    s += "CheckAlive = " + dns[0] + "\nCheckAliveInterval = 3\n\n[Peer]\nPublicKey = " + c.publicKey + "\n";
    if (!c.presharedKey.empty()) s += "PresharedKey = " + c.presharedKey + "\n";
    const std::string allowed = Joined(Addresses(c.allowed));
    s += "Endpoint = " + c.endpoint + "\nAllowedIPs = " + (allowed.empty() ? "0.0.0.0/0, ::/0" : allowed) + "\nPersistentKeepalive = 25\n";
    for (size_t i = 0; i < std::min(r.names.size(), dns.size()); ++i)
        s += "\n[UDPProxyTunnel]\n" + local + std::to_string(r.names[i]) + "\nTarget = " +
             (dns[i].find(':') == std::string::npos ? dns[i] : "[" + dns[i] + "]") + ":53\nInactivityTimeout = 60\n";
    const std::string login = "Username = lyra\nPassword = $LYRA_VPN_PASSWORD\n";
    s += "\n[Socks5]\n" + local + std::to_string(r.socks) + "\n" + login;
    return s + "\n[http]\n" + local + std::to_string(r.http) + "\n" + login;
}

std::wstring ExePath() {
    wchar_t path[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring p = path;
    return p.substr(0, p.find_last_of(L'\\') + 1) + L"wireproxy.exe";
}

// Whatever happens to Lyra, wireproxy.exe ends with it.
HANDLE Job() {
    static HANDLE job = [] {
        HANDLE j = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (j) SetInformationJobObject(j, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
        return j;
    }();
    return job;
}

HANDLE Start(const Run& r) {
    {
        std::ofstream f(r.file, std::ios::binary | std::ios::trunc);
        f << ProxyConf(r);
        if (!f) { Log("vpn: cannot write its settings"); return nullptr; }
    }
    std::wstring env;
    if (wchar_t* all = GetEnvironmentStringsW()) {
        for (const wchar_t* p = all; *p; p += wcslen(p) + 1) { env += p; env += L'\0'; }
        FreeEnvironmentStringsW(all);
    }
    env += L"LYRA_VPN_KEY=" + ToWide(r.conf.key) + L'\0' + L"LYRA_VPN_PASSWORD=" + ToWide(r.password) + L'\0' + L'\0';
    const std::wstring exe = ExePath();
    std::wstring cmd = L"\"" + exe + L"\" -s -c \"" + r.file + L"\" -i 127.0.0.1:" + std::to_wstring(r.info);
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi = {};
    const BOOL ok = CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE,
        CREATE_NO_WINDOW | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT, env.data(), nullptr, &si, &pi);
    SecureZeroMemory(env.data(), env.size() * sizeof(wchar_t));
    if (!ok) { Log("vpn: wireproxy.exe did not start (error %lu)", GetLastError()); return nullptr; }
    if (Job()) AssignProcessToJobObject(Job(), pi.hProcess);
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    return pi.hProcess;
}

std::string Ask(HINTERNET session, int port, const wchar_t* path, DWORD* status) {
    std::string out;
    *status = 0;
    HINTERNET con = WinHttpConnect(session, L"127.0.0.1", (INTERNET_PORT)port, 0);
    HINTERNET req = con ? WinHttpOpenRequest(con, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0) : nullptr;
    if (req && WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && WinHttpReceiveResponse(req, nullptr)) {
        DWORD size = sizeof(*status), got = 0;
        WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, status, &size, WINHTTP_NO_HEADER_INDEX);
        char buf[4096];
        while (out.size() < 65536 && WinHttpReadData(req, buf, sizeof(buf), &got) && got) out.append(buf, got);
    }
    if (req) WinHttpCloseHandle(req);
    if (con) WinHttpCloseHandle(con);
    return out;
}

unsigned long long NumberAfter(const std::string& text, const char* key) {
    const size_t at = text.find(key);
    return at == std::string::npos ? 0 : strtoull(text.c_str() + at + strlen(key), nullptr, 10);
}

// Starts wireproxy.exe, watches the tunnel and starts it anew when the server falls silent: after some
// network errors on Windows it never answers again by itself.
void Watch(std::shared_ptr<Run> r) {
    HINTERNET session = WinHttpOpen(L"Lyra", WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (session) WinHttpSetTimeouts(session, 1000, 1000, 1000, 1000);
    int now = kConnecting, told = -1, deaths = 0;
    auto tell = [&] {                                    // (the window may not be there yet)
        if (now != told && g_appWnd && PostMessageW(g_appWnd, WM_APP_VPN, r->number, now)) told = now;
    };
    bool everOn = false, end = false;
    while (!end) {
        HANDLE process = Start(*r);
        const ULONGLONG started = GetTickCount64();
        ULONGLONG good = started, tick = started;
        unsigned long long received = 0;
        bool up = false, answers = false;
        while (process) {
            HANDLE wait[2] = { r->stop, process };
            const DWORD w = WaitForMultipleObjects(2, wait, FALSE, up ? 1000 : 150);
            if (w == WAIT_OBJECT_0) { end = true; break; }
            const ULONGLONG t = GetTickCount64();
            if (w == WAIT_OBJECT_0 + 1) {
                Log("vpn: wireproxy.exe has ended");
                if (t - started < 3000 && ++deaths >= 3) now = kBroken;
                else if (up) now = kLost;
                break;
            }
            if (up && t - tick > 15000) { now = kConnecting; Log("vpn: the computer was asleep"); break; }
            tick = t;
            DWORD status = 0;
            const std::string state = Ask(session, r->info, L"/metrics", &status);
            const unsigned long long rx = NumberAfter(state, "rx_bytes=");
            if (!up) {
                if (rx && NumberAfter(state, "last_handshake_time_sec=")) {
                    up = everOn = true;
                    deaths = 0;
                    good = t;
                    now = kOn;
                    DeleteFileW(r->file.c_str());
                    Log("vpn: connected after %llu ms", t - started);
                } else if (t - started > 15000) { now = everOn ? kLost : kSlow; break; }
                else if (t - started > 4000 && now == kConnecting) now = kSlow;
            } else {
                // Its answers to the pings (every 3 s), or at least to what is sent: WireGuard itself
                // confirms data within 10 s.
                if (rx != received) good = t;
                Ask(session, r->info, L"/readyz", &status);
                if (status == 200) answers = true;
                if (t - good > (answers ? 8000u : 16000u)) { now = kLost; Log("vpn: no answer from the server"); break; }
            }
            received = rx;
            tell();
        }
        if (process) { TerminateProcess(process, 0); WaitForSingleObject(process, 2000); CloseHandle(process); }
        else now = kBroken;
        DeleteFileW(r->file.c_str());
        tell();
        if (!end && WaitForSingleObject(r->stop, now == kBroken ? 5000 : 200) == WAIT_OBJECT_0) end = true;
    }
    if (session) WinHttpCloseHandle(session);
}

void Refresh() {
    LocationApply();
    WebRtcApply();
    RefreshLayoutAll(true);                              // the button is as wide as its text
    InvalidateChromeAll();
    VpnPanelChanged();
    EdgeTabsVpnChanged();                                // (another way for them)
    SettingsRefresh();
}

void StopRun() {
    EdgeProxySet(0, std::string());
    if (s_run && s_run->door) s_run->door->Close();
    if (s_run) SetEvent(s_run->stop);                    // its thread ends wireproxy.exe, then itself
    s_run.reset();
}

void StartRun() {
    StopRun();
    const VpnServer* server = VpnChosen();
    if (!server) return;
    auto r = std::make_shared<Run>();
    r->number = ++s_runs;
    r->conf = Parse(server->conf);
    r->socks = FreePort();
    r->http = FreePort();
    r->info = FreePort();
    for (size_t i = 0; i < std::min<size_t>(2, DnsServers(r->conf).size()); ++i) r->names.push_back(FreePort(SOCK_DGRAM));
    r->password = Hex(16);
    r->file = g_settingsDir + L"\\vpn-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(r->number) + L".tmp";
    r->stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    s_state = VpnState::Connecting;
    s_slow = s_broken = false;
    Log("vpn: connecting");
    // From here on nothing goes around it.
    VpnRoute route;
    route.socks = r->socks;
    route.dns = r->names;
    route.user = "lyra";
    route.password = r->password;
    route.ipv6 = r->conf.address.find(':') != std::string::npos;
    r->door = VpnDoor::Open(route);
    if (!r->door) Log("vpn: no port for the pages' proxy");
    EdgeProxySet(r->door ? r->door->Port() : r->socks, r->password);
    SystemProxyOverride("socks5h://lyra:" + r->password + "@127.0.0.1:" + std::to_string(r->door ? r->door->Port() : r->socks));
    OwnProxySet({ L"127.0.0.1:" + std::to_wstring(r->http), L"lyra", ToWide(r->password) });
    s_run = r;
    std::thread(Watch, r).detach();
}

std::wstring FileName(const std::wstring& path) {
    std::wstring name = path.substr(path.find_last_of(L"\\/") + 1);
    const size_t dot = name.find_last_of(L'.');
    return dot && dot != std::wstring::npos ? name.substr(0, dot) : name;
}

} // namespace

VpnState VpnNow() { return s_state; }
bool VpnSlow() { return s_state == VpnState::Connecting && s_slow; }
bool VpnBroken() { return s_state != VpnState::Off && s_broken; }
const std::vector<VpnServer>& VpnServers() { return s_servers; }

const VpnServer* VpnChosen() {
    if (const VpnServer* s = Find(g_prefs.vpnServer)) return s;
    return s_servers.empty() ? nullptr : &s_servers[0];
}

std::wstring VpnTitle(const VpnServer& server) {
    const int i = PlaceIndex(server.zone);
    return i < 0 ? server.name : Places()[(size_t)i].title;
}

const Place* VpnPlace() {
    if (s_state == VpnState::Off || !g_prefs.vpnPlace) return nullptr;
    const VpnServer* s = VpnChosen();
    const int i = s ? PlaceIndex(s->zone) : -1;
    return i < 0 ? nullptr : &Places()[(size_t)i];
}

void VpnInit() {
    Load();
    WIN32_FIND_DATAW fd;                                 // left by a Lyra that was ended while it connected
    const HANDLE h = FindFirstFileW((g_settingsDir + L"\\vpn-*.tmp").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do DeleteFileW((g_settingsDir + L"\\" + fd.cFileName).c_str()); while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    if (g_prefs.vpnStart && VpnChosen()) StartRun();
}

void VpnShutdown() { StopRun(); }

void VpnEvent(WPARAM run, LPARAM event) {
    if (!s_run || s_run->number != (unsigned)run) return;    // of a connection that is over
    const VpnState before = s_state;
    s_broken = event == kBroken;
    s_slow = event == kSlow || event == kBroken;
    s_state = event == kOn ? VpnState::On : event == kLost ? VpnState::Lost
            : event == kBroken && before == VpnState::Lost ? VpnState::Lost : VpnState::Connecting;
    if (s_state == VpnState::On) { FaviconsRetry(); SiteWarningsVpnBack(); }
    else if (s_state == VpnState::Lost || s_slow) SiteWarningsVpnHold();
    Refresh();
}

void VpnTurn(bool on) {
    if (on == (s_state != VpnState::Off) || (on && !VpnChosen())) return;
    if (on) StartRun();
    else {
        StopRun();
        s_state = VpnState::Off;
        s_slow = s_broken = false;
        SystemProxyOverride("");
        OwnProxySet({});
        Log("vpn: off");
        FaviconsRetry();
        SiteWarningsVpnBack();
    }
    Refresh();
}

void VpnToggle() {
    if (s_servers.empty()) VpnPanelShow();
    else VpnTurn(s_state == VpnState::Off);
}

void VpnReconnect() {
    if (s_state == VpnState::Off) return;
    StartRun();
    Refresh();
}

void VpnChoose(const std::string& id) {
    if (!Find(id)) return;
    const VpnServer* before = VpnChosen();
    const bool same = before && before->id == id;
    g_prefs.vpnServer = id;
    SaveSettings();
    if (s_state == VpnState::Off || same) Refresh();
    else VpnReconnect();
}

void VpnFollowSet(bool on) {
    g_prefs.vpnPlace = on;
    if (on) g_prefs.otherPlace = false;                  // a place chosen by hand goes first
    SaveSettings();
    Refresh();
}

void VpnRemove(const std::string& id) {
    VpnServer* s = Find(id);
    if (!s) return;
    const VpnServer* chosen = VpnChosen();
    if (chosen && chosen->id == id) VpnTurn(false);
    s = Find(id);
    s_servers.erase(s_servers.begin() + (s - s_servers.data()));
    Save();
    Refresh();
}

void VpnSetZone(const std::string& id, const std::string& zone) {
    VpnServer* s = Find(id);
    if (!s || s->zone == zone) return;
    s->zone = zone;
    Save();
    Refresh();
}

bool VpnAddFile(const std::wstring& path, std::wstring* error) {
    const std::string text = ReadAll(path, 65536);
    const Conf c = Parse(text);
    if (c.amnezia) {
        if (error) *error = Tr(L"This is an AmneziaWG file. Lyra can use only ordinary WireGuard files.", L"Это файл AmneziaWG. Lyra понимает только обычные файлы WireGuard.");
        return false;
    }
    if (!Usable(c)) {
        if (error) *error = Tr(L"This is not a WireGuard file, or something is missing in it.", L"Это не файл WireGuard, или в нём чего-то не хватает.");
        return false;
    }
    for (VpnServer& s : s_servers)                       // the same server again: the newer file
        if (Parse(s.conf).endpoint == c.endpoint && Parse(s.conf).publicKey == c.publicKey) {
            s.conf = text;
            Save();
            g_prefs.vpnServer = s.id;
            SaveSettings();
            if (s_state != VpnState::Off) VpnReconnect(); else Refresh();
            return true;
        }
    VpnServer s;
    s.id = Hex(6);
    s.name = FileName(path);
    s.zone = PlaceOf(s.name, c);
    s.conf = text;
    Log("vpn: a server added, place %s", s.zone.empty() ? "unknown" : s.zone.c_str());
    s_servers.push_back(s);
    Save();
    if (s_state == VpnState::Off) { g_prefs.vpnServer = s.id; SaveSettings(); }
    Refresh();
    return true;
}

void VpnPickFile(HWND owner) {
    std::wstring path, error;
    { ModalScope modal; path = PickOpenFile(owner, Tr(L"A WireGuard file", L"Файл WireGuard"), L"WireGuard", L"*.conf"); }
    if (path.empty() || VpnAddFile(path, &error)) return;
    ModalScope modal;
    MessageDialog(owner, error.c_str(), L"Lyra", MB_OK | MB_ICONWARNING);
}

bool VpnHolds(const std::wstring& url) {
    if (s_state != VpnState::Lost && !VpnSlow()) return false;
    if (_wcsnicmp(url.c_str(), L"http:", 5) != 0 && _wcsnicmp(url.c_str(), L"https:", 6) != 0) return false;
    const std::string host = Lower(ToUtf8(HostOf(url)));
    int a = 0, b = 0;
    if (host == "localhost" || (host.size() > 6 && host.compare(host.size() - 6, 6, ".local") == 0)) return false;
    if (Addresses(host).size() && sscanf_s(host.c_str(), "%d.%d", &a, &b) == 2)      // as in kDirectHosts
        return !(a == 127 || a == 10 || (a == 172 && b >= 16 && b < 32) || (a == 192 && b == 168) || (a == 169 && b == 254));
    return true;
}

void VpnDownloaded(const std::wstring& path) {
    if (path.size() < 6 || _wcsicmp(path.c_str() + path.size() - 5, L".conf") != 0 || !Usable(Parse(ReadAll(path, 65536)))) return;
    s_found = path;
    VpnPanelShow();
}

const std::wstring& VpnFound() { return s_found; }
void VpnForgetFound() { s_found.clear(); }

void VpnAddFound() {
    const std::wstring path = s_found;
    s_found.clear();
    if (VpnAddFile(path, nullptr) && s_state == VpnState::Off) VpnTurn(true);
}

std::vector<VpnService> VpnServices() {
    const std::wstring login = Tr(L"Sign in or create an account.", L"Войдите или создайте аккаунт.");
    const std::wstring back = Tr(L"Lyra will offer to add the file itself.", L"Lyra сама предложит добавить файл.");
    return {
        { L"Proton VPN", Tr(L"There is a free plan", L"Есть бесплатный тариф"), L"https://account.protonvpn.com/downloads",
          { login, Tr(L"Downloads > WireGuard configuration: a name, a server, Create, Download.", L"Downloads → WireGuard configuration: имя, сервер, Create, Download."), back } },
        { L"Mullvad", Tr(L"No e-mail needed, paid", L"Без почты, платный"), L"https://mullvad.net/account/wireguard-config",
          { login, Tr(L"Generate a key, choose a country and download the file.", L"Создайте ключ, выберите страну и скачайте файл."), back } },
        { L"Windscribe", Tr(L"Files on paid plans", L"Файлы на платных тарифах"), L"https://windscribe.com/myaccount/config-generator",
          { login, Tr(L"WireGuard: a location, port 443, Download Config.", L"WireGuard: место, порт 443, Download Config."), back } },
        { L"AirVPN", Tr(L"Paid", L"Платный"), L"https://airvpn.org/generator/",
          { login, Tr(L"Choose WireGuard and a country, then download the file.", L"Выберите WireGuard и страну, затем скачайте файл."), back } },
    };
}
