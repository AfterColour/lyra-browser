// Whole sets of devices with a drive in memory: turning on, connecting, removing, sending.
#include "sync/SyncCore.h"
#include "sync/SyncCrypto.h"
#include "sync/WebDav.h"

#include <cstdio>
#include <random>

static int s_failed = 0;
#define CHECK(x) do { if (!(x)) { ++s_failed; printf("FAILED line %d: %s\n", __LINE__, #x); } } while (0)

static long long s_now = 1766000000000LL;
static std::mt19937 s_random(5);

struct Memory : SyncDrive {
    std::map<std::string, std::pair<SyncFile, std::string>> files;
    int n = 0, writes = 0, reads = 0, failing = 0;          // failing: one of so many calls
    bool Fails() { return failing && s_random() % failing == 0; }
    SyncResult List(std::vector<SyncFile>& out) override {
        if (Fails()) return SyncResult::Offline;
        out.clear();
        for (auto& [id, f] : files) out.push_back(f.first);
        return SyncResult::Ok;
    }
    SyncResult Read(const SyncFile& f, std::string& data) override {
        ++reads;
        if (Fails()) return SyncResult::Offline;
        if (!files.count(f.id)) return SyncResult::Failed;
        data = files[f.id].second;
        return SyncResult::Ok;
    }
    SyncResult Write(const std::string& id, const std::string& name, const std::string& data, SyncFile& written) override {
        ++writes;
        if (Fails()) return SyncResult::Offline;
        const std::string at = id.empty() ? "file" + std::to_string(++n) : id;
        written = files[at].first = { at, name, std::to_string(++n), s_now };
        files[at].second = data;
        return Fails() ? SyncResult::Offline : SyncResult::Ok;                   // the answer is lost
    }
    SyncResult Delete(const std::string& id) override { if (Fails()) return SyncResult::Offline; files.erase(id); return SyncResult::Ok; }
    int Count(const std::string& start) { int c = 0; for (auto& [id, f] : files) c += f.first.name.compare(0, start.size(), start) == 0; return c; }
};

struct Device {
    SyncCore core;
    std::vector<SyncItem> items;
    std::vector<SyncedTab> tabs;
    long long nextId = 3;
    Device(const char* name, const char* kind) { core.name = name; core.kind = kind; }
    void Add(const std::string& name) { items.push_back({ nextId++, 2, false, name, "https://" + name + "/", 5 }); }
    bool Has(const std::string& name) { for (auto& i : items) if (i.name == name) return true; return false; }
    SyncResult Round(SyncDrive& d) {
        s_now += 1000;
        SyncResult r = core.Fetch(d, s_now);
        if (r != SyncResult::Ok) return r;
        core.Merge(items, nextId, s_now);
        const std::string saved = core.Save();                                   // as if Lyra was started anew
        if (s_random() % 3 == 0) { auto peers = core.peers; auto got = core.received; CHECK(core.Load(saved)); core.peers = peers; core.received = got; core.Fetch(d, s_now); }
        return core.Push(d, tabs, s_now);
    }
};
#define OK(x) CHECK((x) == SyncResult::Ok)

static void Pair(Memory& m, Device& shows, Device& scans) {
    SyncPairing a, b;
    OK(a.Show(m, shows.core, s_now));
    OK(b.Scan(m, scans.core, a.Qr(), s_now));
    CHECK(b.step == SyncPairing::Step::Waiting && b.number < 0);
    OK(a.Poll(m, s_now)); OK(b.Poll(m, s_now));
    CHECK(a.number >= 0 && a.number == b.number && a.otherName == scans.core.name && b.otherName == shows.core.name);
    SyncPairing& holder = shows.core.On() ? a : b, & joins = shows.core.On() ? b : a;
    CHECK(holder.step == SyncPairing::Step::Confirm && joins.step == SyncPairing::Step::Approve);
    OK(joins.Poll(m, s_now)); CHECK(joins.step == SyncPairing::Step::Approve);
    OK(holder.Allow(m)); OK(joins.Poll(m, s_now));
    CHECK(joins.step == SyncPairing::Step::Done && joins.newSecret.size() == 16 && holder.newSecret.empty());
    OK((shows.core.On() ? scans : shows).core.Join(m, joins.newSecret));
    joins.End(m); holder.End(m);
    CHECK(m.Count("pair-") == 0);
}

static void Story() {
    Memory m;
    Device pc("PC", "pc"), phone("Phone", "phone"), old("Laptop", "pc");
    pc.Add("a"); phone.Add("p"); phone.Add("a"); old.Add("o");
    pc.tabs = { { "One", "https://one/" } };
    CHECK(phone.core.Join(m, SyncRandom(16)) == SyncResult::NothingThere);
    OK(pc.core.Create(m)); OK(pc.Round(m));
    CHECK(phone.core.Create(m) == SyncResult::AlreadyThere && !phone.core.On());
    CHECK(phone.core.Join(m, SyncRandom(16)) == SyncResult::WrongCode);
    Pair(m, pc, phone);                                                          // the PC shows, the phone scans
    std::string secret; CHECK(SyncSecretOf(pc.core.Code(), secret)); OK(old.core.Join(m, secret));
    for (int i = 0; i < 3; ++i) for (auto* d : { &pc, &phone, &old }) OK(d->Round(m));
    for (auto* d : { &pc, &phone, &old }) CHECK(d->items.size() == 3 && d->Has("o") && d->Has("p") && d->core.peers.size() == 2);
    CHECK(phone.core.peers[pc.core.id].tabs.size() == 1 && phone.core.peers[pc.core.id].tabs[0].url == "https://one/");
    // at rest nothing is written or read
    m.writes = m.reads = 0; OK(pc.core.Fetch(m, s_now)); OK(pc.core.Push(m, pc.tabs, s_now)); CHECK(m.writes == 0);
    // what is on the drive says nothing
    for (auto& [id, f] : m.files) CHECK(f.second.find("one") == std::string::npos && f.second.find("Phone") == std::string::npos && f.first.name.find("Phone") == std::string::npos);
    // a page for the phone
    OK(pc.core.Send(m, phone.core.id, { "T", "https://sent/" }));
    OK(old.Round(m)); CHECK(old.core.received.empty());
    OK(phone.Round(m)); CHECK(phone.core.received.size() == 1 && phone.core.received[0].from == "PC" && phone.core.received[0].url == "https://sent/");
    phone.core.received.clear(); OK(phone.Round(m)); CHECK(phone.core.received.empty() && m.Count("send-") == 0);
    // the laptop is removed
    const std::string code = pc.core.Code();
    OK(pc.core.RemoveDevice(m, old.core.id, s_now)); OK(pc.Round(m));
    CHECK(pc.core.Code() != code && m.Count("dev-") == 2);
    CHECK(old.Round(m) == SyncResult::Removed && old.items.size() == 3);
    old.core.Forget();
    CHECK(SyncSecretOf(code, secret) && old.core.Join(m, secret) == SyncResult::OldCode && !old.core.On());
    phone.Add("late"); OK(phone.Round(m)); OK(pc.Round(m));
    CHECK(phone.core.Code() == pc.core.Code() && pc.Has("late") && pc.core.peers.size() == 1);
    for (auto& [id, f] : m.files) if (f.first.name.compare(0, 4, "dev-") == 0) { std::string x; CHECK(!SyncOpen(secret, f.first.name, f.second, x)); }
    // it comes back, showing the code itself
    Pair(m, old, phone); OK(old.Round(m)); CHECK(old.Has("late") && old.items.size() == 4);
    OK(phone.Round(m)); OK(pc.Round(m));
    // two devices remove at the same moment: all end with one key
    Device tablet("Tablet", "phone"); OK(tablet.core.Join(m, pc.core.secret)); OK(tablet.Round(m));
    for (auto* d : { &pc, &phone, &old }) OK(d->Round(m));
    Memory copy = m;                                                             // neither sees the other's file
    OK(pc.core.RemoveDevice(m, old.core.id, s_now)); OK(phone.core.RemoveDevice(copy, old.core.id, s_now));
    for (auto& [id, f] : copy.files) if (f.first.name.compare(0, 4, "key-") == 0) { SyncFile w; m.Write("", f.first.name, f.second, w); }
    for (int i = 0; i < 3; ++i) for (auto* d : { &pc, &tablet, &phone }) OK(d->Round(m));
    CHECK(pc.core.Code() == phone.core.Code() && tablet.core.Code() == pc.core.Code() && old.Round(m) == SyncResult::Removed);
    CHECK(pc.core.peers.size() == 2 && phone.core.peers.size() == 2 && tablet.core.peers.size() == 2);
    // off: the others go on; the last one leaves the data unless told otherwise
    bool only = true; OK(tablet.core.Leave(m, false, &only)); CHECK(!only && !tablet.core.On() && tablet.core.name == "Tablet"); OK(pc.Round(m)); CHECK(pc.core.peers.size() == 1);
    OK(phone.core.Leave(m, false)); const std::string last = pc.core.secret; OK(pc.core.Leave(m, false, &only)); CHECK(only && m.Count("dev-") == 1);
    Device fresh("New", "pc"); OK(fresh.core.Join(m, last)); OK(fresh.Round(m)); CHECK(fresh.items.size() == 4);
    OK(fresh.core.Leave(m, true)); CHECK(m.files.empty());
}

static void Pairings() {
    using P = SyncPairing;
    Memory m, other;
    Device pc("PC", "pc"), pc2("PC2", "pc"), phone("Phone", "phone"), thief("Thief", "phone");
    OK(pc.core.Create(m)); OK(pc.Round(m));
    P a, b, c;
    OK(b.Scan(m, phone.core, "https://example.com/", s_now)); CHECK(b.trouble == P::Trouble::BadCode);
    OK(a.Show(m, pc.core, s_now));
    OK(b.Scan(other, phone.core, a.Qr(), s_now)); CHECK(b.trouble == P::Trouble::OtherAccount);
    OK(b.Scan(m, pc.core, a.Qr(), s_now)); CHECK(b.trouble == P::Trouble::TwoKeys);
    // somebody who saw the code comes first: the phone is told, and never shows a number
    OK(c.Scan(m, thief.core, a.Qr(), s_now)); OK(b.Scan(m, phone.core, a.Qr(), s_now)); CHECK(b.trouble == P::Trouble::Expired);
    a.End(m); c.End(m); CHECK(m.Count("pair-") == 0);
    // ... or takes the phone's place after it: the phone gets no number either
    OK(a.Show(m, pc.core, s_now)); OK(b.Scan(m, phone.core, a.Qr(), s_now));
    { Memory hidden = m; for (auto it = hidden.files.begin(); it != hidden.files.end();) it = it->second.first.name.back() == 'b' ? hidden.files.erase(it) : std::next(it);
      OK(c.Scan(hidden, thief.core, a.Qr(), s_now));
      for (auto& [id, f] : hidden.files) if (f.first.name.back() == 'b' && f.first.name.compare(0, 5, "pair-") == 0) for (auto& [id2, g] : m.files) if (g.first.name == f.first.name) g.second = f.second; }
    OK(a.Poll(m, s_now)); CHECK(a.otherName == "Thief"); OK(b.Poll(m, s_now)); CHECK(b.number < 0 && b.step == P::Step::Waiting);
    a.End(m); b.End(m); c.End(m);
    OK(a.Show(m, phone.core, s_now)); OK(b.Scan(m, pc2.core, a.Qr(), s_now)); CHECK(b.trouble == P::Trouble::NobodyHasKey); a.End(m);
    OK(a.Show(m, pc.core, s_now)); OK(a.Poll(m, s_now + kSyncPairingMs + 1)); CHECK(a.trouble == P::Trouble::Expired); a.End(m);
    OK(b.Scan(m, phone.core, a.Qr(), s_now)); CHECK(b.trouble == P::Trouble::OtherAccount);
}

// A drive that fails now and then: in the end all have everything, once.
static void Unreliable(int seed) {
    s_random.seed(seed);
    Memory m;
    Device d[3] = { { "A", "pc" }, { "B", "phone" }, { "C", "pc" } };
    OK(d[0].core.Create(m)); OK(d[0].Round(m)); OK(d[1].core.Join(m, d[0].core.secret)); OK(d[2].core.Join(m, d[0].core.secret));
    m.failing = 6;
    for (int i = 0; i < 60; ++i) { Device& x = d[s_random() % 3]; if (s_random() % 2) x.Add("n" + std::to_string(i)); x.Round(m); }
    m.failing = 0;
    for (int i = 0; i < 3; ++i) for (auto& x : d) OK(x.Round(m));
    for (auto& x : d) {
        CHECK(x.items.size() == d[0].items.size() && x.core.peers.size() == 2);
        for (size_t i = 0; i < x.items.size(); ++i) CHECK(x.items[i].name == d[0].items[i].name);
    }
    int added = 0; for (auto& [id, r] : d[0].core.state.records) added += !r.Removed();
    CHECK(added == (int)d[0].items.size());
}

static void Places() {
    CHECK(SyncIsFileName("dev-0a1b") && SyncIsFileName("pair-0a-n"));
    CHECK(!SyncIsFileName("notes.txt") && !SyncIsFileName("dev-0a (1)") && !SyncIsFileName("dev-0a.tmp") && !SyncIsFileName(""));
    Memory m;
    Device pc("pc", "pc");
    SyncPairing a;
    OK(a.Show(m, pc.core, s_now, "whttps://cloud.example.com/remote.php/webdav/\nanna"));
    CHECK(SyncPairing::Where(a.Qr()) == "whttps://cloud.example.com/remote.php/webdav/\nanna");
    CHECK(SyncPairing::Where("https://example.com/").empty() && SyncPairing::Where("LYRA:AAAA").empty() && SyncPairing::Where("").empty());
    // Two servers, as they answer.
    auto f = WebDavFiles("<?xml version=\"1.0\"?><d:multistatus xmlns:d=\"DAV:\" xmlns:oc=\"x\"><d:response><d:href>/remote.php/webdav/Lyra/</d:href><d:propstat><d:prop><d:resourcetype><d:collection/></d:resourcetype>"
        "<d:getetag>&quot;1&quot;</d:getetag></d:prop><d:status>HTTP/1.1 200 OK</d:status></d:propstat><d:propstat><d:prop><d:getcontentlength/></d:prop><d:status>HTTP/1.1 404 Not Found</d:status></d:propstat></d:response>"
        "<d:response><d:href>/remote.php/webdav/Lyra/dev-0a1b</d:href><d:propstat><d:prop><d:resourcetype/><d:getetag>&quot;ab&amp;c&quot;</d:getetag><d:getlastmodified>Thu, 24 Dec 2026 18:03:07 GMT</d:getlastmodified>"
        "<d:getcontentlength>12</d:getcontentlength></d:prop><d:status>HTTP/1.1 200 OK</d:status></d:propstat></d:response></d:multistatus>");
    CHECK(f.size() == 1 && f[0].id == "dev-0a1b" && f[0].name == "dev-0a1b" && f[0].version == "\"ab&c\"/Thu, 24 Dec 2026 18:03:07 GMT/12" && f[0].modified == 1798135387000LL);
    f = WebDavFiles("<!-- <response> --><multistatus xmlns=\"DAV:\">\r\n<response>\r\n<href>\r\n https://x.example/a/Lyra/a%20b.txt </href><propstat><prop><getlastmodified>Sun, 29 Feb 2032 00:00:00 GMT</getlastmodified></prop></propstat></response></multistatus>");
    CHECK(f.size() == 1 && f[0].name == "a b.txt" && f[0].modified == 1961625600000LL);
    CHECK(WebDavFiles("<html><body>Sign in</body></html>").empty() && WebDavFiles("<response").empty() && WebDavFiles("").empty() && WebDavFiles("<").empty());
}

int main() {
    Places();
    for (int i = 0; i < 5; ++i) Story();
    Pairings();
    for (int seed = 1; seed <= 60 && s_failed < 9; ++seed) Unreliable(seed);
    printf(s_failed ? "%d checks failed\n" : "all checks passed\n", s_failed);
    return s_failed != 0;
}
