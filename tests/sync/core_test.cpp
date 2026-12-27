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
    SyncHistory h;
    SyncLogins l;
    bool keepsPasswords = false, locked = false;             // locked: the file cannot be read just now
    void Login(const std::string& site, const std::string& password, const std::string& name = "anna") { s_now += 1000; SyncLoginSet(l, "https://" + site, name, password, s_now, s_now); }
    void Logout(const std::string& site, const std::string& name = "anna") { s_now += 1000; SyncLoginRemove(l, "https://" + site, name, s_now); }
    const SyncLogin* At(const std::string& site, const std::string& name = "anna") { for (auto& e : l.list) if (e.origin == "https://" + site && e.name == name) return &e; return nullptr; }
    std::string Word(const std::string& site) { auto* e = At(site); return e ? e->password : ""; }
    std::string Before(const std::string& site) { auto* e = At(site); return e ? e->old : ""; }
    std::string Words() { return SyncLoginsToJson(l); }
    bool restarts = true;
    SyncValues values, usual = { { "ads", "1" }, { "search", "duck" } };
    void Visit(const std::string& name, long long at = 0) {
        SyncVisit& v = h.pages["https://" + name + "/"];
        v.last = at ? at : (s_now += 1000); v.visits++; v.title = "T " + name; v.from.clear();
    }
    bool Been(const std::string& name) { return h.pages.count("https://" + name + "/") != 0; }
    void Remove(const std::string& name) { s_now += 1000; SyncHistoryRemove(h, { { SyncGoneKey("https://" + name + "/"), s_now } }, s_now); }
    void Clear(long long since) { s_now += 1000; SyncHistoryRemove(h, { { "r" + std::to_string(since), s_now } }, s_now); }
    std::string Pages() { std::string t; for (auto& [url, v] : h.pages) t += url + " " + v.title + " " + std::to_string(v.last) + "\n"; return t; }
    // As Sync.cpp does it; `ms` later.
    SyncResult Full(SyncDrive& d, long long ms = 6 * 60000) {
        s_now += ms;
        core.shareHistory = core.shareSettings = true;
        core.sharePasswords = keepsPasswords;
        if (values.empty()) values = usual;
        SyncResult r = core.Fetch(d, s_now);
        if (r != SyncResult::Ok) return r;
        core.Merge(items, nextId, s_now);
        for (auto& [key, value] : core.MergeSettings(values, usual, s_now)) { if (value.empty()) values.erase(key); else values[key] = value; }
        SyncSettingsSet(core.settings, values);
        core.MergeHistory(h, s_now);
        core.PlanHistory(h, s_now);
        if (keepsPasswords && !locked) core.MergePasswords(l, s_now);
        const std::string saved = core.Save();
        r = core.Push(d, tabs, s_now);
        if (core.historyBase) h.base = core.historyBase;
        if (r == SyncResult::Ok && restarts && s_random() % 3 == 0) CHECK(core.Load(core.Save()));      // as if Lyra was started anew
        return r;
    }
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
    // between the rounds: only what another device wrote is news, and only if this one would read it
    auto news = [&](Device& d) { bool n = false; OK(d.core.Look(m, n)); return n; };
    for (auto* d : { &pc, &phone, &old }) OK(d->Round(m));
    OK(pc.core.Fetch(m, s_now)); m.reads = 0; CHECK(!news(pc) && m.reads == 0);
    pc.Add("n"); OK(pc.Round(m)); CHECK(!news(pc) && news(phone)); OK(phone.Round(m)); CHECK(!news(phone));
    std::erase_if(pc.items, [](auto& i) { return i.name == "n"; }); for (int i = 0; i < 3; ++i) for (auto* d : { &pc, &phone, &old }) OK(d->Round(m));
    for (auto* d : { &pc, &phone, &old }) OK(d->core.Fetch(m, s_now));          // one that was started anew has written its files again
    CHECK(!news(pc) && !news(phone) && !news(old));
    { SyncFile w; OK(m.Write("", "pass-" + old.core.id, "x", w)); CHECK(!news(pc)); pc.core.sharePasswords = true; CHECK(news(pc)); pc.core.sharePasswords = false; OK(m.Delete(w.id)); }
    { Memory gone = m; for (auto& [id, f] : m.files) if (f.first.name == "dev-" + pc.core.id) gone.files.erase(id); bool n = false; OK(pc.core.Look(gone, n)); CHECK(n); }
    // what is on the drive says nothing
    for (auto& [id, f] : m.files) CHECK(f.second.find("one") == std::string::npos && f.second.find("Phone") == std::string::npos && f.first.name.find("Phone") == std::string::npos);
    // a page for the phone
    OK(pc.core.Send(m, phone.core.id, { "T", "https://sent/" }));
    CHECK(news(phone) && !news(old));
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

// A removed device still has the old key and the drive.
static void Revenge() {
    for (int way = 0; way < 6; ++way) {
        Memory m;
        Device pc("PC", "pc"), phone("Phone", "phone"), away("Away", "pc"), bad("Bad", "pc");
        OK(pc.core.Create(m)); OK(pc.Round(m));
        for (auto* d : { &phone, &away, &bad }) OK(d->core.Join(m, pc.core.secret));
        for (int i = 0; i < 2; ++i) for (auto* d : { &pc, &phone, &away, &bad }) OK(d->Round(m));
        const std::string old = pc.core.secret;
        OK(pc.core.RemoveDevice(m, bad.core.id, s_now)); OK(pc.Round(m)); OK(phone.Round(m));
        const std::string good = pc.core.secret;
        // The smallest key there is, as nobody known, as one of the others without a word for them, or as itself.
        std::string fresh, name;
        do { fresh = SyncRandom(16); name = "key-" + SyncHex(SyncKeyId(old)) + "-" + SyncHex(SyncKeyId(fresh)); } while (SyncHex(SyncKeyId(fresh)) >= SyncHex(SyncKeyId(good)));
        std::string priv, pub; SyncNewKeyPair(priv, pub);
        std::string wraps;
        for (auto* d : { &pc, &phone, &away }) {
            const std::string wrap = SyncDerive(SyncShared(priv, d->core.pub) + old, "lyra sync wrap", 16);
            wraps += (wraps.empty() ? "\"" : ",\"") + d->core.id + "\":\"" + SyncBase64(SyncSeal(wrap, name + "/" + d->core.id, fresh)) + "\"";
        }
        const bool stranger = way % 2 == 0;
        const std::string by = stranger ? "0123456789abcdef" : phone.core.id, thePub = stranger ? pub : phone.core.pub;
        s_now += way / 2 == 0 ? 0 : way / 2 == 1 ? 2 * 3600 * 1000 : 0;
        SyncFile w; m.Write("", name, SyncSeal(old, name, "{\"v\":1,\"by\":\"" + by + "\",\"pub\":\"" + SyncBase64(thePub) + "\",\"for\":{" + (stranger ? wraps : "") + "}}"), w);
        if (way / 2 == 2) m.files[w.id].first.modified = 0;                       // any date it likes
        for (int i = 0; i < 2; ++i) for (auto* d : { &pc, &away }) {
            const SyncResult r = d->Round(m);
            CHECK(d->core.secret != fresh);
            if (stranger || way == 3) CHECK(r == SyncResult::Ok && d->core.secret == good);
        }
        // Mail under the old key: only just after the change.
        s_now += 2 * 3600 * 1000;
        const std::string mail = "send-" + away.core.id + "-00";
        m.Write("", mail, SyncSeal(old, mail, "{\"u\":\"https://bad/\",\"t\":\"\",\"from\":\"PC\"}"), w);
        m.files[w.id].first.modified = s_now - 2 * 3600 * 1000;
        if (stranger) { OK(away.Round(m)); CHECK(away.core.received.empty()); CHECK(away.core.Load(away.core.Save())); OK(away.Round(m)); CHECK(away.core.received.empty()); }
    }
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

static void Histories() {
    Memory m;
    Device pc("PC", "pc"), phone("Phone", "phone"), third("Third", "pc");
    pc.Visit("a"); pc.Visit("b"); phone.Visit("b"); phone.Visit("c"); phone.Visit("old", s_now - 200LL * 24 * 3600 * 1000);
    OK(pc.core.Create(m)); OK(pc.Full(m)); OK(phone.core.Join(m, pc.core.secret)); OK(phone.Full(m)); OK(pc.Full(m));
    CHECK(pc.Been("c") && phone.Been("a") && !pc.Been("old") && pc.h.pages["https://b/"].last == phone.h.pages["https://b/"].last);
    CHECK(m.Count("hist-") == 2 && m.Count("hnew-") == 2);
    for (auto& [id, f] : m.files) CHECK(f.second.find("https") == std::string::npos);
    pc.restarts = phone.restarts = false;
    for (int i = 0; i < 2; ++i) { OK(pc.Full(m)); OK(phone.Full(m)); }
    m.writes = 0; OK(pc.Full(m)); OK(phone.Full(m)); CHECK(m.writes == 0);
    pc.restarts = phone.restarts = true;
    // a visit goes out in the small file only
    auto whole = [&] { std::string s; for (auto& [id, f] : m.files) if (f.first.name == "hist-" + pc.core.id) s = f.first.version; return s; };
    const std::string before = whole();
    s_now += 20 * 60000; pc.Visit("d"); OK(pc.Full(m)); OK(phone.Full(m)); CHECK(phone.Been("d") && phone.h.pages["https://d/"].title == "T d" && whole() == before);
    // removed on the phone: gone everywhere, and out of the files of the PC
    phone.Remove("d"); phone.Remove("a"); OK(phone.Full(m, 1000)); CHECK(!phone.Been("a"));
    OK(pc.Full(m, 1000)); CHECK(!pc.Been("a") && !pc.Been("d") && pc.Been("c") && whole() != before);
    OK(phone.Full(m)); OK(third.core.Join(m, pc.core.secret)); OK(third.Full(m));
    CHECK(!third.Been("a") && !third.Been("d") && third.Been("b") && third.Been("c") && !phone.Been("a"));
    // visited again it is back
    pc.Visit("a"); OK(pc.Full(m)); OK(phone.Full(m)); CHECK(phone.Been("a"));
    // the last hour is removed, what is older stays
    s_now += 3 * 3600000; const long long since = s_now; pc.Visit("x"); phone.Visit("y"); OK(phone.Full(m)); OK(pc.Full(m)); CHECK(pc.Been("y"));
    pc.Clear(since); OK(pc.Full(m)); OK(phone.Full(m)); CHECK(!phone.Been("x") && !phone.Been("y") && phone.Been("a") && phone.Been("c"));
    // many visits: all of them are written anew
    const std::string then = whole(); for (int i = 0; i < 400; ++i) pc.Visit("many" + std::to_string(i)); OK(pc.Full(m)); CHECK(whole() != then); OK(phone.Full(m)); CHECK(phone.Been("many399"));
    // the phone is disconnected: what it had visited stays with the others, a new device gets it, under the new key
    OK(pc.core.RemoveDevice(m, phone.core.id, s_now)); OK(pc.Full(m)); OK(third.Full(m)); OK(pc.Full(m)); CHECK(m.Count("hist-") == 2 && m.Count("hnew-") == 2);
    Device next("Next", "phone"); next.Visit("n"); OK(next.core.Join(m, pc.core.secret)); OK(next.Full(m)); CHECK(next.Been("c") && next.Been("many7"));
    OK(third.Full(m)); CHECK(third.Been("n"));
    // turned off on one: its files go, what the others have stays
    third.core.shareHistory = false; OK(third.core.Fetch(m, s_now)); OK(third.core.Push(m, {}, s_now)); CHECK(m.Count("hist-") == 2 && m.Count("hnew-") == 2 && next.Been("c"));
    // a small change in a thousand pages is a small file
    size_t small = 0; for (auto& [id, f] : m.files) if (f.first.name == "hnew-" + next.core.id) small = f.second.size(); CHECK(small && small < 2000);
}

static void Choices() {
    Memory m;
    Device pc("PC", "pc"), phone("Phone", "phone");
    pc.values = pc.usual; phone.values = phone.usual;
    pc.values["search"] = "kagi"; pc.values["ads:shop.example"] = "0"; phone.values["ads:news.example"] = "0"; phone.values["ads"] = "0";
    OK(pc.core.Create(m)); OK(pc.Full(m)); OK(phone.core.Join(m, pc.core.secret)); OK(phone.Full(m)); OK(pc.Full(m));
    for (auto* d : { &pc, &phone }) CHECK(d->values["search"] == "kagi" && d->values["ads"] == "0" && d->values.count("ads:shop.example") && d->values.count("ads:news.example"));
    phone.values.erase("ads:shop.example"); pc.values["search"] = "duck"; phone.values["ads:new.example"] = "0";
    for (int i = 0; i < 2; ++i) { OK(phone.Full(m)); OK(pc.Full(m)); }
    for (auto* d : { &pc, &phone }) CHECK(d->values["search"] == "duck" && !d->values.count("ads:shop.example") && d->values.count("ads:new.example"));
    // both change the same: the later one holds
    phone.values["search"] = "bing"; OK(phone.Full(m)); pc.values["search"] = "brave"; OK(pc.Full(m)); OK(phone.Full(m)); CHECK(phone.values["search"] == "brave" && pc.values["search"] == "brave");
    // a new device takes what is there, whatever it has itself
    Device third("Third", "pc"); third.values = third.usual; third.values["search"] = "own"; OK(third.core.Join(m, pc.core.secret)); OK(third.Full(m)); CHECK(third.values["search"] == "brave");
    // a choice this one does not know is kept for the others
    SyncSettings s; SyncClock c{ "x" }; auto set = SyncMergeSettings(s, { { "a", "1" } }, { { "a", "1" } }, { { { "later", { "5", "1766000000000-0000-y" } } } }, c, s_now);
    CHECK(set.size() == 1 && set["later"] == "5"); SyncSettingsSet(s, { { "a", "1" } });
    SyncMergeSettings(s, { { "a", "1" } }, { { "a", "1" } }, {}, c, s_now); CHECK(s.choices["later"].value == "5" && s.choices.size() == 1);
    std::map<std::string, SyncChoice> back; CHECK(SyncChoicesFromJson(SyncChoicesToJson(phone.core.settings.choices), back) && back.size() == phone.core.settings.choices.size() && back["search"].value == "brave");
}

// Three devices, a failing drive, visits and removals: in the end all have the same.
static void Wild(int seed) {
    s_random.seed(seed);
    Memory m;
    Device d[3] = { { "A", "pc" }, { "B", "phone" }, { "C", "pc" } };
    OK(d[0].core.Create(m)); OK(d[0].Full(m)); OK(d[1].core.Join(m, d[0].core.secret)); OK(d[2].core.Join(m, d[0].core.secret));
    m.failing = seed % 2 ? 8 : 0;
    std::map<std::string, bool> there;
    for (int i = 0; i < 80; ++i) {
        Device& x = d[s_random() % 3];
        const std::string page = "p" + std::to_string(s_random() % 12);
        switch (s_random() % 5) {
        case 0: case 1: x.Visit(page); there[page] = true; break;
        case 2: if (x.Been(page)) { x.Remove(page); there[page] = false; } break;
        case 3: if (s_random() % 6 == 0) { x.Clear(0); there.clear(); } break;
        default: x.values["ads:" + page] = "0"; }
        x.Full(m, s_random() % 400000);
    }
    m.failing = 0;
    for (auto& x : d) x.restarts = false;
    for (int i = 0; i < 3; ++i) for (auto& x : d) OK(x.Full(m));
    for (auto& x : d) { CHECK(x.Pages() == d[0].Pages() && x.values == d[0].values); for (auto& [page, on] : there) CHECK(x.Been(page) == on); }
    auto state = [&] { std::string t; for (auto& [id, f] : m.files) if (f.first.name.compare(0, 4, "tabs") != 0) t += f.first.version + " "; return t; };      // the tabs are told once an hour
    const std::string rest = state(); for (auto& x : d) OK(x.Full(m)); CHECK(state() == rest);
}

static void Passwords() {
    Memory m;
    Device pc("PC", "pc"), phone("Phone", "phone"), third("Third", "pc");
    // before sync: the same site with two passwords, the one of the PC was used later
    phone.Login("shop", "phone-old"); pc.Login("shop", "pc-new"); pc.Login("mail", "m1"); phone.Login("bank", "b1");
    SyncLoginSet(pc.l, "https://imported", "anna", "from-csv", 0, s_now); pc.At("imported");
    OK(pc.core.Create(m));
    // off by default: nothing on the drive
    OK(pc.Full(m)); OK(phone.core.Join(m, pc.core.secret)); OK(phone.Full(m)); CHECK(m.Count("pass-") == 0 && !phone.At("mail"));
    pc.keepsPasswords = true; OK(pc.Full(m)); CHECK(m.Count("pass-") == 1); OK(phone.Full(m)); CHECK(!phone.At("mail"));
    s_now += 100LL * 24 * 3600 * 1000;                                 // long after: the lost one is still kept from now on
    phone.keepsPasswords = true; OK(phone.Full(m)); OK(pc.Full(m));
    for (auto* d : { &pc, &phone }) CHECK(d->Word("shop") == "pc-new" && d->Before("shop") == "phone-old" && d->Word("mail") == "m1" && d->Word("bank") == "b1" && d->Word("imported") == "from-csv");
    for (auto& [id, f] : m.files) CHECK(f.second.find("pc-new") == std::string::npos && f.second.find("shop") == std::string::npos);
    for (auto& [id, f] : m.files) if (f.first.name.rfind("pass-", 0) == 0) CHECK(f.second.size() % 4096 == 4 + 1 + 8 + 12 + 16);
    for (auto& [id, p] : pc.core.peers) CHECK(p.logins.list.empty());
    CHECK(pc.core.Save().find("pc-new") == std::string::npos);
    // nothing to do: nothing is written
    pc.restarts = phone.restarts = false; for (int i = 0; i < 2; ++i) { OK(pc.Full(m)); OK(phone.Full(m)); }
    m.writes = 0; OK(pc.Full(m)); OK(phone.Full(m)); CHECK(m.writes == 0); pc.restarts = phone.restarts = true;
    // another password, a removal, and back again
    phone.Login("mail", "m2"); OK(phone.Full(m)); OK(pc.Full(m)); CHECK(pc.Word("mail") == "m2" && pc.Before("mail") == "m1");
    pc.Logout("bank"); OK(pc.Full(m)); OK(phone.Full(m)); CHECK(!phone.At("bank") && !pc.At("bank"));
    phone.Login("bank", "b2"); OK(phone.Full(m)); OK(pc.Full(m)); CHECK(pc.Word("bank") == "b2" && pc.Before("bank").empty());
    // removed here, changed there later: the change holds; and the other way round
    pc.Logout("mail"); phone.Login("mail", "m3"); OK(phone.Full(m)); OK(pc.Full(m)); OK(phone.Full(m)); CHECK(pc.Word("mail") == "m3" && phone.Word("mail") == "m3");
    phone.Login("mail", "m4"); pc.Logout("mail"); OK(pc.Full(m)); OK(phone.Full(m)); OK(pc.Full(m)); CHECK(!pc.At("mail") && !phone.At("mail"));
    // the time of the act counts, not of the round
    pc.Login("shop", "s-early"); phone.Login("shop", "s-late"); OK(phone.Full(m)); OK(pc.Full(m)); OK(phone.Full(m));
    CHECK(pc.Word("shop") == "s-late" && phone.Word("shop") == "s-late" && phone.Before("shop") == "s-early");
    // the file is lost, or cannot be read: nobody loses anything
    const SyncLogins older = pc.l; pc.Login("new", "n1"); OK(pc.Full(m)); OK(phone.Full(m));
    pc.locked = true; pc.l = {}; OK(pc.Full(m)); OK(phone.Full(m)); CHECK(phone.Word("shop") == "s-late" && phone.Word("new") == "n1" && m.Count("pass-") == 2);
    pc.locked = false; OK(pc.Full(m)); OK(phone.Full(m)); CHECK(pc.Word("shop") == "s-late" && pc.Word("new") == "n1" && phone.Word("new") == "n1");
    pc.l = older; pc.core.peers.clear(); OK(pc.Full(m)); OK(phone.Full(m)); CHECK(pc.Word("new") == "n1" && phone.Word("new") == "n1");
    // a new device brings a sign-in along that was removed here once: it stays
    s_now += 1000; SyncLoginSet(third.l, "https://mail", "anna", "third", 1000, s_now); third.At("mail"); third.l.list[0].changed = 0;
    third.keepsPasswords = true; OK(third.core.Join(m, pc.core.secret)); OK(third.Full(m)); OK(pc.Full(m)); CHECK(third.Word("mail") == "third" && pc.Word("mail") == "third" && third.Word("shop") == "s-late");
    // turned off: the file goes, the passwords stay on all; on again later it brings everything together
    third.keepsPasswords = false; OK(third.Full(m)); SyncLoginsForget(third.l); CHECK(m.Count("pass-") == 2 && third.Word("shop") == "s-late");
    pc.Logout("new"); OK(pc.Full(m)); third.keepsPasswords = true; OK(third.Full(m)); OK(pc.Full(m)); CHECK(pc.Word("new") == "n1" && third.Word("new") == "n1");
    // a device is disconnected: the others go on under the new key, its file is gone
    OK(pc.core.RemoveDevice(m, phone.core.id, s_now)); CHECK(m.Count("pass-") == 2); OK(pc.Full(m)); OK(third.Full(m)); pc.Login("after", "a1"); OK(pc.Full(m)); OK(third.Full(m));
    CHECK(third.Word("after") == "a1" && phone.Full(m) == SyncResult::Removed && !phone.At("after") && phone.Word("shop") == "s-late");
    // the old password goes after 30 days
    CHECK(!pc.Before("shop").empty()); s_now += 31LL * 24 * 3600 * 1000; OK(pc.Full(m)); OK(third.Full(m)); CHECK(pc.Before("shop").empty() && third.Before("shop").empty() && pc.Word("shop") == "s-late");
    // what makes no sense is left out
    SyncLogins got; CHECK(SyncLoginsFromJson("{\"logins\":[[\"javascript:x\",\"a\",\"p\",\"1766000000000-0000-y\"],[\"https://a/b\",\"a\",\"p\",\"1766000000000-0000-y\"],[\"https://ok\",\"\",\"p\",\"1766000000000-0000-y\"],"
        "[\"https://no\",\"\",\"p\",\"soon\"],[1]],\"gone\":{\"x\":\"1766000000000-0000-y\"}}   ", got));
    CHECK(got.list.size() == 1 && got.list[0].origin == "https://ok" && got.gone.empty());
    CHECK(SyncLoginKey("https://example.com", "anna") == "f4108d4783c59d8f7d7ff7fd0bdc02a8");
    // names and passwords with everything in them
    pc.Login("odd", "tab\t \"q\" \\ \xD0\xBF\xD0\xB0\xD1\x80\n\x01", "\xD0\x90 \"b\""); OK(pc.Full(m)); OK(third.Full(m)); CHECK(third.At("odd", "\xD0\x90 \"b\"") && third.At("odd", "\xD0\x90 \"b\"")->password == pc.l.list.back().password);
}

static uint64_t s_loginDigest = 0xcbf29ce484222325ULL;

// Three devices with clocks that differ, a failing drive: in the end all have the same, and what was done last holds.
static void WildPasswords(int seed) {
    s_random.seed(seed);
    Memory m;
    Device d[3] = { { "A", "pc" }, { "B", "phone" }, { "C", "pc" } };
    for (auto& x : d) { x.keepsPasswords = true; for (int i = 0; i < 3; ++i) x.Login("s" + std::to_string(s_random() % 6), "first" + std::to_string(s_random() % 9)); }
    OK(d[0].core.Create(m)); OK(d[0].Full(m)); OK(d[1].core.Join(m, d[0].core.secret)); OK(d[2].core.Join(m, d[0].core.secret));
    for (int i = 0; i < 2; ++i) for (auto& x : d) OK(x.Full(m));
    m.failing = seed % 2 ? 8 : 0;
    std::map<std::string, std::string> last;                 // by site, "" = removed
    for (int i = 0; i < 80; ++i) {
        Device& x = d[s_random() % 3];
        const std::string site = "s" + std::to_string(s_random() % 6);
        const unsigned what = s_random() % 6;
        if (what < 2) { const std::string p = "p" + std::to_string(i); x.Login(site, p); last[site] = p; }
        else if (what == 2 && x.At(site)) { x.Logout(site); last[site] = ""; }
        x.locked = s_random() % 9 == 0;
        x.Full(m, s_random() % 400000);
    }
    m.failing = 0;
    for (auto& x : d) x.restarts = x.locked = false;
    for (int i = 0; i < 3; ++i) for (auto& x : d) OK(x.Full(m));
    for (auto& x : d) { CHECK(x.Words() == d[0].Words()); for (auto& [site, p] : last) CHECK(x.Word(site) == p); }
    const int writes = m.writes; auto state = [&] { std::string t; for (auto& [id, f] : m.files) if (f.first.name.compare(0, 5, "pass-") == 0) t += f.first.version + " "; return t; };
    const std::string rest = state(); for (auto& x : d) OK(x.Full(m)); CHECK(state() == rest); (void)writes;
}

// The merge alone, with fixed devices and times: Lyra for Android has to come to the same digest.
static void PasswordsAlike() {
    unsigned long long x = 88172645463325252ULL;
    auto rnd = [&](unsigned n) { x ^= x << 13; x ^= x >> 7; x ^= x << 17; return (unsigned)(x % n); };
    SyncLogins l[3]; SyncClock c[3] = { { "dev0" }, { "dev1" }, { "dev2" } };
    long long now = 1766000000000LL;
    for (int i = 0; i < 3000; ++i) {
        const int at = (int)rnd(3); const std::string site = "https://s" + std::to_string(rnd(7)), name = rnd(3) ? "anna" : "";
        now += rnd(100) ? rnd(100000) : 40LL * 24 * 3600 * 1000;
        const long long here = now + at * 5000 - 5000;
        switch (rnd(5)) {
        case 0: case 1: { const long long used = rnd(4) ? here : 0; SyncLoginSet(l[at], site, name, "p" + std::to_string(rnd(12)), used, here); break; }
        case 2: SyncLoginRemove(l[at], site, name, here); break;
        case 3: if (!rnd(12)) SyncLoginsForget(l[at]); break;
        default: {
            std::vector<SyncLogins> others;
            for (int k = 0; k < 3; ++k) if (k != at) { SyncLogins o; SyncLoginsFromJson(SyncLoginsToJson(l[k]), o); others.push_back(o); }
            SyncLoginsMerge(l[at], others, c[at], here);
            for (unsigned char ch : SyncLoginsToJson(l[at])) s_loginDigest = (s_loginDigest ^ ch) * 0x100000001b3ULL;
        } }
    }
    printf("passwords %016llx\n", (unsigned long long)s_loginDigest);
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
    for (int i = 0; i < 20; ++i) Revenge();
    Pairings();
    Histories();
    Choices();
    Passwords();
    PasswordsAlike();
    for (int seed = 1; seed <= 200 && s_failed < 9; ++seed) WildPasswords(seed);
    for (int seed = 1; seed <= 200 && s_failed < 9; ++seed) Wild(seed);
    for (int seed = 1; seed <= 60 && s_failed < 9; ++seed) Unreliable(seed);
    printf(s_failed ? "%d checks failed\n" : "all checks passed\n", s_failed);
    return s_failed != 0;
}
