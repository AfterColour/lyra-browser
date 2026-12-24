// The merge of bookmarks, tried with made-up devices that change things at random and meet now and then.
// Build and run: tests\sync\run.bat
#include "sync/SyncMerge.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <set>

static int s_failed = 0;
#define CHECK(x, ...) do { if (!(x)) { ++s_failed; printf("FAILED %s:%d %s  ", __FILE__, __LINE__, #x); printf(__VA_ARGS__); printf("\n"); } } while (0)

static std::mt19937 s_random;
static int Rnd(int n) { return (int)(s_random() % (unsigned)n); }

struct Device {
    SyncState state;
    SyncClock clock;
    std::vector<SyncItem> items;
    long long nextId = 3, skew = 0;
    std::string file;                                    // what is on the drive
    int made = 0;

    explicit Device(int n) { clock.device = "dev" + std::to_string(n); }
    SyncItem* Find(long long id) { for (auto& i : items) if (i.id == id) return &i; return nullptr; }
    SyncItem* Named(const std::string& name) { for (auto& i : items) if (i.name == name) return &i; return nullptr; }
    long long Add(long long parent, const std::string& name, bool folder = false, int at = -1) {
        SyncItem i;
        i.id = nextId++; i.parent = parent; i.name = name; i.folder = folder; i.added = 1000 + i.id;
        if (!folder) i.url = "https://" + name + ".example/";
        items.insert(at < 0 || at > (int)items.size() ? items.end() : items.begin() + at, i);
        return i.id;
    }
    bool Within(long long id, long long folder) { for (SyncItem* i = Find(id); i; i = Find(i->parent)) if (i->id == folder) return true; return false; }
    void Remove(long long id) {
        std::vector<SyncItem> left;
        for (auto& i : items) if (!Within(i.id, id)) left.push_back(i);
        items = left;
    }
    void Move(long long id, long long parent, int at) {
        if (Within(parent, id)) return;
        auto i = std::find_if(items.begin(), items.end(), [&](auto& x) { return x.id == id; });
        SyncItem m = *i;
        items.erase(i);
        m.parent = parent;
        items.insert(items.begin() + std::min<int>(at, (int)items.size()), m);
    }
    // Reads the files of the others and writes its own.
    bool Sync(std::vector<Device>& all, long long now, bool every = true) {
        std::vector<SyncRecords> others;
        for (auto& d : all) if (&d != this && !d.file.empty() && (every || Rnd(2))) {
            others.emplace_back();
            CHECK(SyncRecordsFromJson(d.file, others.back()), "json");
        }
        const bool changed = SyncMergeStep(state, items, others, clock, now + skew, nextId, [&] { return clock.device + "-" + std::to_string(++made); });
        file = SyncRecordsToJson(state.records);
        return changed;
    }
    std::string Tree(long long folder = 0) {
        if (!folder) return "F{" + Tree(1) + "} B{" + Tree(2) + "}";
        std::string s;
        for (auto& i : items) if (i.parent == folder) s += i.folder ? i.name + "{" + Tree(i.id) + "} " : i.name + (i.url == "https://" + i.name + ".example/" ? " " : "(" + i.url + ") ");
        return s;
    }
};

static void Keys() {
    std::string k = SyncBetween("", ""), first = k;
    for (int i = 0; i < 5000; ++i) { const std::string n = SyncBetween(k, ""); CHECK(n > k, "%s %s", k.c_str(), n.c_str()); k = n; }
    CHECK(k.size() <= 8, "%zu", k.size());
    k = first;
    for (int i = 0; i < 5000; ++i) { const std::string n = SyncBetween("", k); CHECK(n < k && !n.empty(), "%s %s", k.c_str(), n.c_str()); k = n; }
    CHECK(k.size() <= 8, "%zu", k.size());
    std::vector<std::string> all = { "V" };
    for (int i = 0; i < 20000; ++i) {
        const int at = Rnd((int)all.size() + 1);
        const std::string l = at ? all[at - 1] : "", r = at < (int)all.size() ? all[at] : "", n = SyncBetween(l, r);
        CHECK((l.empty() || l < n) && (r.empty() || n < r) && n.back() != '0', "'%s' '%s' '%s'", l.c_str(), n.c_str(), r.c_str());
        all.insert(all.begin() + at, n);
    }
}

static void Cases() {
    auto two = [] { return std::vector<Device>{ Device(1), Device(2) }; };
    auto both = [](std::vector<Device>& d, long long t) { for (int i = 0; i < 3; ++i) for (auto& x : d) x.Sync(d, t + i); };
    {   // both had bookmarks before: the same ones are not doubled, what is new comes after
        auto d = two();
        d[0].Add(1, "a"); d[0].Add(1, "b"); long long f = d[0].Add(2, "Work", true); d[0].Add(f, "w1");
        d[1].Add(1, "b"); d[1].Add(1, "c"); d[1].Add(1, "a"); f = d[1].Add(2, "Work", true); d[1].Add(f, "w2"); d[1].Add(f, "w1");
        both(d, 1000);
        CHECK(d[0].Tree() == "F{a b c } B{Work{w1 w2 } }", "%s", d[0].Tree().c_str());
        CHECK(d[1].Tree() == d[0].Tree(), "%s", d[1].Tree().c_str());
        // and nothing goes on changing
        const std::string before = d[0].file + d[1].file;
        CHECK(!d[0].Sync(d, 9000) && !d[1].Sync(d, 9000) && before == d[0].file + d[1].file, "not at rest");
    }
    auto start = [&](std::vector<Device>& d) {
        long long f = d[0].Add(2, "Work", true); d[0].Add(f, "w1"); d[0].Add(2, "x"); d[0].Add(2, "y"); d[0].Add(2, "z");
        both(d, 1000);
    };
    {   // the same page bookmarked on both, and a merge that was lost before it was written down
        auto d = two(); start(d);
        d[0].Add(2, "same"); d[1].Add(2, "same"); d[1].Add(d[1].Named("Work")->id, "x");
        both(d, 2000);
        CHECK(d[0].Tree() == "F{} B{Work{w1 x } x y z same }" && d[1].Tree() == d[0].Tree(), "%s | %s", d[0].Tree().c_str(), d[1].Tree().c_str());
        d[0].Add(2, "late"); d[0].Sync(d, 3000);
        const SyncState before = d[1].state;
        d[1].Sync(d, 3001); d[1].state = before;
        both(d, 4000);
        CHECK(d[0].Tree() == "F{} B{Work{w1 x } x y z same late }" && d[1].Tree() == d[0].Tree(), "%s | %s", d[0].Tree().c_str(), d[1].Tree().c_str());
    }
    {   // the file with the bookmarks is missing (they were never changed, or it is lost): nothing doubles, all comes back
        auto one = std::vector<Device>{ Device(1) }; one[0].Add(1, "a"); one[0].Add(1, "b"); one[0].Add(one[0].Add(2, "Work", true), "w"); one[0].Sync(one, 1000);
        const std::string tree = one[0].Tree(), file = one[0].file;
        one[0].state.joined = false;
        CHECK(!one[0].Sync(one, 2000) && one[0].Tree() == tree && one[0].file == file, "%s", one[0].Tree().c_str());
        one[0].state.joined = false; one[0].items.clear(); one[0].Sync(one, 3000);
        CHECK(one[0].Tree() == tree, "%s", one[0].Tree().c_str());
    }
    {   // renamed here, moved there: both stay
        auto d = two(); start(d);
        d[0].Named("x")->name = "x2";
        d[1].Move(d[1].Named("x")->id, d[1].Named("Work")->id, 99);
        both(d, 2000);
        CHECK(d[0].Tree() == "F{} B{Work{w1 x2(https://x.example/) } y z }" && d[1].Tree() == d[0].Tree(), "%s | %s", d[0].Tree().c_str(), d[1].Tree().c_str());
    }
    {   // removed first, renamed later elsewhere: it stays; the other way round it goes
        auto d = two(); start(d);
        d[0].Remove(d[0].Named("x")->id); d[0].Sync(d, 2000);
        d[1].Named("x")->name = "kept"; d[1].Sync(d, 3000, true);
        both(d, 4000);
        CHECK(d[0].Named("kept") && d[1].Named("kept"), "%s", d[0].Tree().c_str());
        d[1].Named("y")->name = "y2"; d[1].Sync(d, 5000);
        d[0].Sync(d, 5001); d[0].Remove(d[0].Named("y2")->id);
        both(d, 6000);
        CHECK(!d[0].Named("y2") && !d[1].Named("y2"), "%s", d[1].Tree().c_str());
    }
    {   // a folder removed here, something put in it there: the folder stays with that alone
        auto d = two(); start(d);
        d[0].Remove(d[0].Named("Work")->id);
        d[1].Add(d[1].Named("Work")->id, "new");
        both(d, 2000);
        CHECK(d[0].Tree() == "F{} B{Work{new } x y z }" && d[1].Tree() == d[0].Tree(), "%s | %s", d[0].Tree().c_str(), d[1].Tree().c_str());
    }
    {   // two folders moved into each other
        auto d = two();
        d[0].Add(2, "A", true); d[0].Add(2, "B", true); d[0].Add(d[0].Named("A")->id, "a"); d[0].Add(d[0].Named("B")->id, "b");
        both(d, 1000);
        d[0].Move(d[0].Named("A")->id, d[0].Named("B")->id, 0);
        d[1].Move(d[1].Named("B")->id, d[1].Named("A")->id, 0);
        both(d, 2000);
        CHECK(d[0].Tree() == d[1].Tree() && d[0].items.size() == 4, "%s | %s", d[0].Tree().c_str(), d[1].Tree().c_str());
    }
    {   // a clock that is a day behind: what follows a change still counts as later
        auto d = two(); d[1].skew = -86400000; start(d);
        d[0].Named("x")->name = "first"; both(d, 100000000);
        d[1].Named("first")->name = "second"; both(d, 100001000);
        CHECK(d[0].Named("second"), "%s", d[0].Tree().c_str());
    }
    {   // one bookmark moved in a long list writes one place anew
        auto d = two();
        for (int i = 0; i < 300; ++i) d[0].Add(2, "n" + std::to_string(i));
        both(d, 1000);
        auto old = d[0].state.records;
        d[0].Move(d[0].Named("n250")->id, 2, 3); d[0].Sync(d, 2000);
        int n = 0;
        for (auto& [id, r] : d[0].state.records) n += r.place != old[id].place;
        CHECK(n == 1, "%d", n);
    }
}

// Of all that the random devices ended with. The tests of Lyra for Android print the same number.
static unsigned long long s_digest = 0xcbf29ce484222325ULL;
static void Digest(const std::string& s) { for (unsigned char c : s) s_digest = (s_digest ^ c) * 0x100000001b3ULL; }

static void Random(int seed) {
    s_random.seed(seed);
    std::vector<Device> d;
    const int devices = 2 + Rnd(3);
    for (int i = 0; i < devices; ++i) { d.emplace_back(i); d[i].skew = Rnd(3) ? Rnd(2000) - 1000 : Rnd(100000000); }
    std::set<std::string> removed, all;
    long long now = 1000000000000LL;
    int names = 0;
    for (int step = 0; step < 250; ++step) {
        Device& x = d[Rnd(devices)];
        now += Rnd(500);
        const int op = Rnd(12);
        SyncItem* any = x.items.empty() ? nullptr : &x.items[Rnd((int)x.items.size())];
        std::vector<long long> folders = { 1, 2 };
        for (auto& i : x.items) if (i.folder) folders.push_back(i.id);
        const long long folder = folders[Rnd((int)folders.size())];
        if (op < 4) { const std::string n = "n" + std::to_string(++names); x.Add(folder, n, false, Rnd(20)); all.insert(n); }
        else if (op == 4) x.Add(folder, "f" + std::to_string(++names), true);
        else if (op == 5 && any) { if (any->folder) any->name += "'"; else any->url += "r"; }
        else if (op == 6 && any) { for (auto& i : x.items) if (x.Within(i.id, any->id)) removed.insert(i.name); x.Remove(any->id); }
        else if (op < 9 && any) x.Move(any->id, folder, Rnd((int)x.items.size()));
        else x.Sync(d, now, Rnd(4) != 0);
    }
    for (int round = 0; round < 4; ++round) for (auto& x : d) x.Sync(d, ++now);
    for (auto& x : d) {
        CHECK(x.Tree() == d[0].Tree(), "seed %d device %s:\n%s\n%s", seed, x.clock.device.c_str(), x.Tree().c_str(), d[0].Tree().c_str());
        const std::string before = x.file;
        CHECK(!x.Sync(d, now + 100000) && x.file == before, "seed %d goes on changing", seed);
        for (auto& i : x.items) CHECK(i.parent == 1 || i.parent == 2 || (x.Find(i.parent) && x.Find(i.parent)->folder), "seed %d: %s has no folder", seed, i.name.c_str());
        std::set<long long> ids;
        for (auto& i : x.items) CHECK(ids.insert(i.id).second, "seed %d: an id twice", seed);
    }
    for (auto& n : all) if (!removed.count(n)) CHECK(d[0].Named(n), "seed %d: %s is lost", seed, n.c_str());
    for (auto& x : d) {
        Digest(x.Tree());
        for (auto& [id, r] : x.state.records) {
            for (const std::string& t : { r.id, r.name, r.url, r.parent, r.pos, r.text, r.place, r.gone }) Digest(t + "|");
            Digest(std::to_string(r.added) + "\n");
        }
    }
}

int main() {
    Keys();
    Cases();
    for (int seed = 1; seed <= 600 && s_failed < 5; ++seed) Random(seed);
    printf("digest %016llx\n", s_digest);
    printf(s_failed ? "%d checks failed\n" : "all checks passed\n", s_failed);
    return s_failed != 0;
}
