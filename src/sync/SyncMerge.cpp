// Lyra - synchronization: how the bookmarks of several devices become one set (see SyncMerge.h).
#include "sync/SyncMerge.h"
#include "core/Json.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <tuple>

const char* const kSyncFavorites = "favorites";
const char* const kSyncBookmarks = "bookmarks";

// Removed records are kept for two years, so that a device that was away for long learns of it.
static const long long kKeepRemovedMs = 2LL * 365 * 24 * 3600 * 1000;

// ---- time ------------------------------------------------------------------
long long SyncStampMs(const std::string& stamp) { return stamp.size() < 13 ? 0 : strtoll(stamp.substr(0, 13).c_str(), nullptr, 10); }

std::string SyncClock::Tick(long long nowMs) {
    long long ms = std::max(nowMs, SyncStampMs(last));
    unsigned n = 0;
    if (last.size() >= 18 && ms == SyncStampMs(last)) n = (unsigned)strtoul(last.substr(14, 4).c_str(), nullptr, 16) + 1;
    if (n > 0xFFFF) { ++ms; n = 0; }
    char head[32];
    snprintf(head, sizeof head, "%013lld-%04x-", ms, n);
    return last = head + device;
}

void SyncClock::Seen(const std::string& stamp) {
    if (stamp.size() >= 18 && stamp > last) last = stamp;
}

// ---- order -----------------------------------------------------------------
static const char kDigits[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
static int DigitOf(char c) { const char* p = c ? strchr(kDigits, c) : nullptr; return p ? (int)(p - kDigits) : 0; }

// At an open end the keys go on in steps, or each one added at the end would be longer than the last.
static std::string Stepped(const std::string& key, int by) {
    long long v = 0;
    for (int i = 0; i < 6; ++i) v = v * 62 + (i < (int)key.size() ? DigitOf(key[i]) : 0);
    const long long end = 62LL * 62 * 62 * 62 * 62 * 62;
    v += by * 62LL * 62;
    if (v <= 0 || v >= end) return std::string();
    std::string s(6, '0');
    for (int i = 5; i >= 0; --i) { s[i] = kDigits[v % 62]; v /= 62; }
    while (!s.empty() && s.back() == '0') s.pop_back();
    return s;
}

static std::string Middle(const std::string& a, const std::string& b) {
    size_t same = 0;
    if (!b.empty()) while (same < b.size() && (same < a.size() ? a[same] : '0') == b[same]) ++same;
    if (same) return b.substr(0, same) + Middle(same < a.size() ? a.substr(same) : std::string(), b.substr(same));
    const int x = a.empty() ? 0 : DigitOf(a[0]), y = b.empty() ? 62 : DigitOf(b[0]);
    if (y - x > 1) return std::string(1, kDigits[(x + y) / 2]);
    if (b.size() > 1) return b.substr(0, 1);
    return std::string(1, kDigits[x]) + Middle(a.empty() ? a : a.substr(1), std::string());
}

std::string SyncBetween(const std::string& a, const std::string& b) {
    if (a.empty() && b.empty()) return "V";
    std::string s;
    if (b.empty()) s = Stepped(a, 1);
    else if (a.empty()) s = Stepped(b, -1);
    if (!s.empty() && (a.empty() || s > a) && (b.empty() || s < b)) return s;
    return Middle(a, b);
}

// ---- records ---------------------------------------------------------------
static bool IsRoot(const std::string& id) { return id == kSyncFavorites || id == kSyncBookmarks; }

static void MergeInto(std::map<std::string, SyncRecord>& all, const SyncRecord& r) {
    if (r.id.empty() || IsRoot(r.id)) return;
    auto [it, isNew] = all.emplace(r.id, r);
    if (isNew) return;
    SyncRecord& m = it->second;
    // The same time with other contents does not happen among honest devices; even so all of them
    // have to choose the same.
    if (std::tie(r.text, r.name, r.url) > std::tie(m.text, m.name, m.url)) { m.text = r.text; m.name = r.name; m.url = r.url; }
    if (std::tie(r.place, r.parent, r.pos) > std::tie(m.place, m.parent, m.pos)) { m.place = r.place; m.parent = r.parent; m.pos = r.pos; }
    if (r.gone > m.gone) m.gone = r.gone;
    if (r.added && (!m.added || r.added < m.added)) m.added = r.added;
    m.folder = m.folder || r.folder;
}

struct Shown { const SyncRecord* r; std::string parent; };

// What is there to see: id -> the record and its folder. A removed folder in which another device
// has put something meanwhile stays, with that; and folders moved into each other come apart.
static std::map<std::string, Shown> Visible(const std::map<std::string, SyncRecord>& all) {
    std::map<std::string, Shown> out;
    std::function<void(const SyncRecord&)> add = [&](const SyncRecord& r) {
        if (out.count(r.id)) return;
        Shown& s = out[r.id] = { &r, r.parent };
        if (IsRoot(r.parent)) return;
        auto p = all.find(r.parent);
        if (p == all.end() || !p->second.folder) s.parent = kSyncBookmarks;
        else add(p->second);
    };
    for (auto& [id, r] : all) if (!r.Removed()) add(r);
    std::set<std::string> safe;                       // known to lead to one of the two folders
    for (auto& [id, first] : out) {
        std::vector<std::string> way;
        std::string at = id;
        while (!IsRoot(at) && !safe.count(at) && std::find(way.begin(), way.end(), at) == way.end()) {
            way.push_back(at);
            at = out[at].parent;
        }
        auto loop = std::find(way.begin(), way.end(), at);
        if (loop != way.end()) out[*std::min_element(loop, way.end())].parent = kSyncBookmarks;
        safe.insert(way.begin(), way.end());
    }
    return out;
}

static bool Before(const SyncRecord& a, const SyncRecord& b) { return std::tie(a.pos, a.id) < std::tie(b.pos, b.id); }

std::string SyncClean(const std::string& text) {
    std::string s = text;
    for (char& c : s) if ((unsigned char)c < 0x20) c = ' ';
    const size_t a = s.find_first_not_of(' ');
    return a == std::string::npos ? std::string() : s.substr(a, s.find_last_not_of(' ') - a + 1);
}

static std::string RootOf(long long id) { return id == 1 ? kSyncFavorites : id == 2 ? kSyncBookmarks : ""; }

// The items of one folder in the order of this device: `keep` have a key already, the others get
// one between their neighbours. The fewest possible of the former get a new one.
static void Arrange(std::vector<SyncRecord*>& list, std::set<SyncRecord*>& fresh, const std::function<void(SyncRecord*)>& moved) {
    std::vector<size_t> kept, tail, from(list.size(), SIZE_MAX);          // the longest run that is in order
    for (size_t i = 0; i < list.size(); ++i) {
        if (fresh.count(list[i])) continue;
        auto at = std::lower_bound(tail.begin(), tail.end(), i, [&](size_t t, size_t k) { return Before(*list[t], *list[k]); });
        if (at != tail.begin()) from[i] = *(at - 1);
        if (at == tail.end()) tail.push_back(i); else *at = i;
    }
    std::set<size_t> inOrder;
    for (size_t i = tail.empty() ? SIZE_MAX : tail.back(); i != SIZE_MAX; i = from[i]) inOrder.insert(i);
    if (inOrder.size() == list.size()) return;
    std::string left;
    for (size_t i = 0; i < list.size();) {
        if (inOrder.count(i)) { left = list[i]->pos; ++i; continue; }
        size_t end = i;
        while (end < list.size() && !inOrder.count(end)) ++end;
        // Two devices can have given the same key; then the next one needs another too.
        while (end < list.size() && (!inOrder.count(end) || list[end]->pos <= left)) ++end;
        const std::string right = end < list.size() ? list[end]->pos : std::string();
        std::function<void(size_t, size_t, std::string, std::string)> fill = [&](size_t a, size_t b, std::string l, std::string r) {
            if (a >= b) return;
            const size_t mid = r.empty() ? a : l.empty() ? b - 1 : (a + b) / 2;      // from the closed end on
            list[mid]->pos = SyncBetween(l, r);
            moved(list[mid]);
            const std::string key = list[mid]->pos;
            if (r.empty()) { for (size_t k = a + 1; k < b; ++k) { list[k]->pos = SyncBetween(list[k - 1]->pos, r); moved(list[k]); } return; }
            if (l.empty()) { for (size_t k = b - 1; k-- > a;) { list[k]->pos = SyncBetween(l, list[k + 1]->pos); moved(list[k]); } return; }
            fill(a, mid, l, key);
            fill(mid + 1, b, key, r);
        };
        fill(i, end, left, right);
        left = list[end - 1]->pos;
        i = end;
    }
}

static bool Same(const std::vector<SyncItem>& a, const std::vector<SyncItem>& b) {
    // Only the order within a folder counts.
    auto sorted = [](std::vector<SyncItem> v) {
        std::stable_sort(v.begin(), v.end(), [](const SyncItem& x, const SyncItem& y) { return x.parent < y.parent; });
        return v;
    };
    if (a.size() != b.size()) return false;
    const auto x = sorted(a), y = sorted(b);
    for (size_t i = 0; i < x.size(); ++i)
        if (x[i].id != y[i].id || x[i].parent != y[i].parent || x[i].folder != y[i].folder || x[i].name != y[i].name || x[i].url != y[i].url) return false;
    return true;
}

bool SyncMergeStep(SyncState& state, std::vector<SyncItem>& items, const std::vector<SyncRecords>& others,
                   SyncClock& clock, long long nowMs, long long& nextId, const std::function<std::string()>& newSyncId) {
    std::map<std::string, SyncRecord> theirs;
    for (auto& list : others)
        for (auto& r : list) {
            MergeInto(theirs, r);
            for (auto* s : { &r.text, &r.place, &r.gone }) clock.Seen(*s);
        }
    const bool joining = !state.joined;
    std::map<std::string, SyncRecord>& mine = state.records;
    std::set<SyncRecord*> fresh;                      // need a place in their folder
    std::set<std::string> touched;                    // folders whose order may have changed here
    std::map<long long, const SyncItem*> byId;
    for (auto& it : items) byId[it.id] = &it;

    // 1. What this device has that is there already: the same address (a folder: the same name) in
    // the same folder. For a device that comes to the others with bookmarks of its own, for a page
    // bookmarked on two devices, and for a merge that was not written down before Lyra was ended.
    // Or the file with the bookmarks was lost: then the records of this device are what is there.
    if (joining) {
        state.links.clear();
        for (auto& [id, r] : mine) MergeInto(theirs, r);
    }
    std::set<long long> adopted;
    if (std::any_of(items.begin(), items.end(), [&](auto& i) { return !state.links.count(i.id); }) && !theirs.empty()) {
        const auto there = Visible(theirs);
        std::map<std::string, std::vector<const SyncRecord*>> inside;
        for (auto& [id, s] : there) inside[s.parent].push_back(s.r);
        for (auto& [parent, list] : inside) std::sort(list.begin(), list.end(), [](auto* a, auto* b) { return Before(*a, *b); });
        std::set<std::string> used;
        for (auto& [id, link] : state.links) used.insert(link.id);
        std::function<void(long long, const std::string&)> match = [&](long long folder, const std::string& there) {
            auto list = inside.find(there);
            if (list == inside.end()) return;
            for (auto& it : items) {
                if (it.parent != folder) continue;
                if (auto known = state.links.find(it.id); known != state.links.end()) {
                    if (it.folder) match(it.id, known->second.id);
                    continue;
                }
                for (const SyncRecord* r : list->second) {
                    if (r->folder != it.folder || used.count(r->id) || (it.folder ? SyncClean(it.name) != r->name : SyncClean(it.url) != r->url)) continue;
                    used.insert(r->id);
                    state.links[it.id] = { r->id, there };
                    mine[r->id] = theirs[r->id];
                    adopted.insert(it.id);
                    if (it.folder) match(it.id, r->id);
                    break;
                }
            }
        };
        match(1, kSyncFavorites);
        match(2, kSyncBookmarks);
    }

    // 2. What was changed on this device since the last time.
    auto stamp = [&] { return clock.Tick(nowMs); };
    for (auto it = state.links.begin(); it != state.links.end();) {
        if (byId.count(it->first)) { ++it; continue; }
        SyncRecord& r = mine[it->second.id];
        r.gone = stamp();
        it = state.links.erase(it);
    }
    for (auto& it : items) if (!state.links.count(it.id)) {
        SyncRecord r;
        r.id = newSyncId();
        r.folder = it.folder;
        r.added = it.added;
        state.links[it.id] = { r.id, "" };
        fresh.insert(&(mine[r.id] = r));
    }
    for (auto& it : items) {
        SyncState::Link& link = state.links[it.id];
        SyncRecord& r = mine[link.id];
        const std::string name = SyncClean(it.name), url = SyncClean(it.url);
        const bool isNew = r.text.empty();
        if (isNew || (!adopted.count(it.id) && (name != r.name || url != r.url))) { r.name = name; r.url = url; r.text = stamp(); }
        std::string parent = RootOf(it.parent);
        if (parent.empty()) { auto p = state.links.find(it.parent); parent = p == state.links.end() ? kSyncBookmarks : p->second.id; }
        if (parent == link.parent) continue;
        r.parent = link.parent = parent;
        r.place = stamp();
        fresh.insert(&r);
        touched.insert(parent);
    }
    // The order: each folder as it is here.
    std::map<std::string, std::vector<SyncRecord*>> folders;
    for (auto& it : items) { const auto& link = state.links[it.id]; folders[link.parent].push_back(&mine[link.id]); }
    for (auto& [folder, list] : folders) {
        if (joining) {
            // The others' order stays, and what is new comes after it.
            std::vector<SyncRecord*> all, own;
            for (auto* r : list) (fresh.count(r) ? own : all).push_back(r);
            for (auto& [id, r] : theirs) if (r.parent == folder && !r.Removed() && std::none_of(all.begin(), all.end(), [&](auto* x) { return x->id == id; })) all.push_back(&r);
            std::sort(all.begin(), all.end(), [](auto* a, auto* b) { return Before(*a, *b); });
            all.insert(all.end(), own.begin(), own.end());
            list = all;
        }
        Arrange(list, fresh, [&](SyncRecord* r) { r->place = stamp(); });
    }

    // 3. Together with the others, and back to this device.
    for (auto& [id, r] : theirs) MergeInto(mine, r);
    for (auto it = mine.begin(); it != mine.end();)
        it = it->second.Removed() && SyncStampMs(it->second.gone) + kKeepRemovedMs < nowMs ? mine.erase(it) : std::next(it);
    const auto seen = Visible(mine);
    std::map<std::string, long long> here;
    for (auto& [id, link] : state.links) here[link.id] = id;
    std::map<std::string, std::vector<const SyncRecord*>> inside;
    for (auto& [id, s] : seen) inside[s.parent].push_back(s.r);
    std::vector<SyncItem> result;
    state.links.clear();
    std::function<void(const std::string&, long long)> put = [&](const std::string& folder, long long as) {
        auto list = inside.find(folder);
        if (list == inside.end()) return;
        std::sort(list->second.begin(), list->second.end(), [](auto* a, auto* b) { return Before(*a, *b); });
        for (const SyncRecord* r : list->second) {
            auto known = here.find(r->id);
            const long long id = known != here.end() ? known->second : nextId++;
            state.links[id] = { r->id, folder };
            result.push_back({ id, as, r->folder, r->name, r->url, r->added });
            if (r->folder) put(r->id, id);
        }
    };
    put(kSyncFavorites, 1);
    put(kSyncBookmarks, 2);
    state.joined = true;
    const bool changed = !Same(items, result);
    items = std::move(result);
    return changed;
}

// ---- JSON ------------------------------------------------------------------
std::string SyncRecordsToJson(const std::map<std::string, SyncRecord>& records) {
    std::string out = "[";
    for (auto& [id, r] : records) {
        if (out.size() > 1) out += ",\n";
        out += "{\"id\":" + JsonQuote(r.id);
        auto text = [&](const char* key, const std::string& v) { if (!v.empty()) out += std::string(",\"") + key + "\":" + JsonQuote(v); };
        if (r.folder) out += ",\"f\":1";
        // Of a removed one only the times are needed. A folder may have to be shown again (see Visible).
        if (!r.Removed() || r.folder) text("n", r.name);
        if (!r.Removed()) {
            text("u", r.url);
            if (r.added) out += ",\"a\":" + std::to_string(r.added);
        }
        text("in", r.parent);
        text("o", r.pos);
        text("t", r.text);
        text("p", r.place);
        text("g", r.gone);
        out += "}";
    }
    return out + "]";
}

bool SyncStampOk(const std::string& s) {
    if (s.empty()) return true;
    if (s.size() < 19 || s.size() > 64 || s[13] != '-' || s[18] != '-') return false;
    return std::all_of(s.begin(), s.begin() + 13, [](char c) { return c >= '0' && c <= '9'; });
}

bool SyncRecordsFromJson(const std::string& json, SyncRecords& out) {
    JsonValue v;
    if (!JsonParse(json, v) || !v.isArray()) return false;
    for (auto& e : v.items) {
        SyncRecord r;
        r.id = e.str("id");
        const JsonValue* f = e.get("f");
        r.folder = f && f->n != 0;
        r.name = e.str("n");
        r.url = e.str("u");
        r.parent = e.str("in");
        r.pos = e.str("o");
        r.text = e.str("t");
        r.place = e.str("p");
        r.gone = e.str("g");
        if (const JsonValue* a = e.get("a")) r.added = (long long)a->n;
        if (r.id.empty() || r.id.size() > 64 || !SyncStampOk(r.text) || !SyncStampOk(r.place) || !SyncStampOk(r.gone)) continue;
        out.push_back(std::move(r));
    }
    return true;
}

// ---- settings --------------------------------------------------------------
static std::string ValueOf(const SyncValues& v, const std::string& key) { auto it = v.find(key); return it == v.end() ? std::string() : it->second; }

SyncValues SyncMergeSettings(SyncSettings& s, const SyncValues& now, const SyncValues& usual,
                             const std::vector<std::map<std::string, SyncChoice>>& others, SyncClock& clock, long long nowMs) {
    std::map<std::string, SyncChoice> theirs;
    for (auto& list : others)
        for (auto& [key, c] : list) {
            clock.Seen(c.when);
            SyncChoice& best = theirs[key];
            if (std::tie(c.when, c.value) > std::tie(best.when, best.value)) best = c;
        }
    std::set<std::string> keys;
    for (const SyncValues* list : { &now, &usual, (const SyncValues*)&s.here }) for (auto& [key, value] : *list) keys.insert(key);
    for (const std::string& key : keys) {
        const std::string value = ValueOf(now, key);
        if (s.here.count(key) || (s.looked && key.find(':') != std::string::npos)) {
            if (value != ValueOf(s.here, key)) s.choices[key] = { value, clock.Tick(nowMs) };
        } else if (!s.choices.count(key) && !theirs.count(key) && value != ValueOf(usual, key)) {
            s.choices[key] = { value, clock.Tick(nowMs) };
        }
    }
    SyncValues set;
    for (auto& [key, c] : theirs) {
        SyncChoice& mine = s.choices[key];
        if (std::tie(c.when, c.value) > std::tie(mine.when, mine.value)) mine = c;
    }
    for (auto& [key, c] : s.choices) if (c.value != ValueOf(now, key)) set[key] = c.value;
    return set;
}

void SyncSettingsSet(SyncSettings& s, const SyncValues& now) { s.here = now; s.looked = true; }

std::string SyncChoicesToJson(const std::map<std::string, SyncChoice>& choices) {
    std::string out = "{";
    for (auto& [key, c] : choices) out += (out.size() > 1 ? ",\n" : "") + JsonQuote(key) + ":[" + JsonQuote(c.value) + "," + JsonQuote(c.when) + "]";
    return out + "}";
}

bool SyncChoicesFromJson(const std::string& json, std::map<std::string, SyncChoice>& out) {
    JsonValue v;
    if (!JsonParse(json, v) || !v.isObject()) return false;
    for (auto& [key, c] : v.members)
        if (!key.empty() && key.size() <= 300 && c.items.size() == 2 && c.items[0].s.size() <= 4000 && !c.items[1].s.empty() && SyncStampOk(c.items[1].s))
            out[key] = { c.items[0].s, c.items[1].s };
    return true;
}
