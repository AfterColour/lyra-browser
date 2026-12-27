// Lyra - synchronization: how the saved passwords of several devices become one list (see SyncPasswords.h).
#include "sync/SyncPasswords.h"
#include "core/Json.h"
#include "sync/SyncCrypto.h"

#include <algorithm>
#include <cstdio>
#include <tuple>

static const long long kKeepRemoved = 2LL * 365 * 24 * 3600 * 1000;       // as with the bookmarks

std::string SyncLoginKey(const std::string& origin, const std::string& name) {
    return SyncHex(SyncSha256("lyra login\n" + origin + "\n" + name).substr(0, 16));
}

static std::string StampAt(long long ms, const std::string& device) {
    char head[32];
    snprintf(head, sizeof head, "%013lld-0000-", std::max(1LL, ms));
    return head + device;
}

static SyncLogin* Find(SyncLogins& l, const std::string& origin, const std::string& name) {
    for (auto& e : l.list) if (e.origin == origin && e.name == name) return &e;
    return nullptr;
}

// ---- here --------------------------------------------------------------------
void SyncLoginSet(SyncLogins& l, const std::string& origin, const std::string& name, const std::string& password, long long used, long long nowMs) {
    if (SyncLogin* e = Find(l, origin, name)) {
        if (e->password != password) {
            e->old = e->password;
            e->oldWhen = e->changed || e->when.empty() ? StampAt(e->changed ? e->changed : e->used, "") : e->when;
            e->password = password;
            e->changed = nowMs;
        }
        e->used = used;
        return;
    }
    SyncLogin e;
    e.origin = origin; e.name = name; e.password = password; e.used = used; e.changed = nowMs;
    if (auto it = l.gone.find(SyncLoginKey(origin, name)); it != l.gone.end()) {
        SyncRemoval& r = it->second;
        e.when = std::max(r.when, r.before);
        r.before.clear();
        r.changed = 0;
        if (r.when.empty()) l.gone.erase(it);
    }
    l.list.push_back(std::move(e));
}

void SyncLoginRemove(SyncLogins& l, const std::string& origin, const std::string& name, long long nowMs) {
    auto it = std::find_if(l.list.begin(), l.list.end(), [&](auto& e) { return e.origin == origin && e.name == name; });
    if (it == l.list.end()) return;
    if (!it->when.empty()) {
        SyncRemoval& r = l.gone[SyncLoginKey(origin, name)];
        r.before = it->when;
        r.changed = nowMs;
    }
    l.list.erase(it);
}

bool SyncLoginsPrune(SyncLogins& l, long long nowMs) {
    bool any = false;
    for (auto& e : l.list)
        if (!e.old.empty() && std::max({ e.changed, SyncStampMs(e.when), SyncStampMs(e.oldWhen) }) + kSyncOldPasswordMs < nowMs) {
            e.old.clear();
            e.oldWhen.clear();
            any = true;
        }
    return any;
}

void SyncLoginsForget(SyncLogins& l) {
    for (auto& e : l.list) e.when.clear();
    l.gone.clear();
    l.joined = false;
}

// ---- together ------------------------------------------------------------------
// The two latest passwords that differ: whatever the order in which the files are read, they are the same two.
static void Take(SyncLogin& m, const std::string& password, const std::string& when) {
    if (password.empty() || when.empty()) return;
    if (password == m.password) { m.when = std::max(m.when, when); return; }
    if (std::tie(when, password) > std::tie(m.when, m.password)) {
        m.old = m.password; m.oldWhen = m.when;
        m.password = password; m.when = when;
        return;
    }
    if (password == m.old) m.oldWhen = std::max(m.oldWhen, when);
    else if (std::tie(when, password) > std::tie(m.oldWhen, m.old)) { m.old = password; m.oldWhen = when; }
}

bool SyncLoginsMerge(SyncLogins& l, const std::vector<SyncLogins>& others, SyncClock& clock, long long nowMs) {
    bool changed = false;
    std::map<std::string, std::string> gone;
    for (auto& o : others) {
        for (auto& e : o.list) { clock.Seen(e.when); clock.Seen(e.oldWhen); }
        for (auto& [key, r] : o.gone) { clock.Seen(r.when); gone[key] = std::max(gone[key], r.when); }
    }
    // The time of what was done here: that of the act, unless it has to be after something that was known then.
    auto stamp = [&](long long ms, const std::string& after) {
        std::string s = StampAt(ms, clock.device);
        if (ms > nowMs || s <= after) return clock.Tick(nowMs);
        clock.Seen(s);
        return s;
    };
    for (auto& [key, r] : l.gone) {
        if (r.changed) { r.when = stamp(r.changed, std::max(r.when, r.before)); r.changed = 0; r.before.clear(); changed = true; }
        gone[key] = std::max(gone[key], r.when);
    }
    std::map<std::string, SyncLogin> all;
    for (auto& o : others)
        for (auto& e : o.list) {
            const std::string key = SyncLoginKey(e.origin, e.name);
            const std::string& until = gone[key];
            if (e.when <= until) continue;
            SyncLogin& m = all[key];
            m.origin = e.origin; m.name = e.name;
            Take(m, e.password, e.when);
            if (e.oldWhen > until) Take(m, e.old, e.oldWhen);
        }
    std::vector<SyncLogin> list;
    for (auto& mine : l.list) {
        const std::string key = SyncLoginKey(mine.origin, mine.name);
        const std::string& until = gone[key];
        SyncLogin e = mine;
        auto theirs = all.find(key);
        if (!l.joined && e.when.empty()) {
            // This device brings it along. The one that was used later counts, and from now on, so that
            // the other one is kept its 30 days.
            e.when = stamp(e.changed ? e.changed : std::max(1LL, e.used), until);
            if (theirs != all.end() && theirs->second.password != e.password)
                (e.when > theirs->second.when ? e.when : theirs->second.when) = clock.Tick(nowMs);
        } else if (e.changed || e.when.empty()) {
            e.when = stamp(e.changed ? e.changed : e.used, e.when);
        }
        e.changed = 0;
        if (e.when <= until) { changed = true; continue; }
        if (theirs != all.end()) {
            Take(e, theirs->second.password, theirs->second.when);
            Take(e, theirs->second.old, theirs->second.oldWhen);
            all.erase(theirs);
        }
        if (e.oldWhen <= until) { e.old.clear(); e.oldWhen.clear(); }
        changed = changed || std::tie(e.password, e.when, e.old, e.oldWhen, e.changed) != std::tie(mine.password, mine.when, mine.old, mine.oldWhen, mine.changed);
        list.push_back(std::move(e));
    }
    for (auto& [key, e] : all) { list.push_back(e); changed = true; }
    l.list.swap(list);
    changed = changed || !l.joined;
    l.joined = true;
    for (auto& [key, when] : gone) {
        if (when.empty() || SyncStampMs(when) + kKeepRemoved < nowMs) { changed = l.gone.erase(key) || changed; continue; }
        SyncRemoval& r = l.gone[key];
        if (r.when != when) { r.when = when; changed = true; }
    }
    return SyncLoginsPrune(l, nowMs) || changed;
}

// ---- as text -------------------------------------------------------------------
std::string SyncLoginsToJson(const SyncLogins& l) {
    std::map<std::string, const SyncLogin*> sorted;            // the same list is the same text
    for (auto& e : l.list) if (!e.when.empty()) sorted[SyncLoginKey(e.origin, e.name)] = &e;
    std::string out = "{\"v\":1,\"logins\":[";
    for (auto& [key, e] : sorted) {
        out += out.back() == '[' ? "[" : ",\n[";
        out += JsonQuote(e->origin) + "," + JsonQuote(e->name) + "," + JsonQuote(e->password) + "," + JsonQuote(e->when);
        if (!e->old.empty()) out += "," + JsonQuote(e->old) + "," + JsonQuote(e->oldWhen);
        out += "]";
    }
    out += "],\"gone\":{";
    for (auto& [key, r] : l.gone) if (!r.when.empty()) out += (out.back() == '{' ? "" : ",") + JsonQuote(key) + ":" + JsonQuote(r.when);
    return out + "}}";
}

static bool OriginOk(const std::string& s) {
    const size_t start = s.rfind("https://", 0) == 0 ? 8 : s.rfind("http://", 0) == 0 ? 7 : 0;
    return start && s.size() > start && s.size() <= 300 &&
        std::none_of(s.begin() + start, s.end(), [](unsigned char c) { return c <= ' ' || c == '/' || c == '\\' || c == '@' || c == '?' || c == '#' || c == 127; });
}

bool SyncLoginsFromJson(const std::string& json, SyncLogins& out) {
    JsonValue v;
    if (!JsonParse(json, v) || !v.isObject()) return false;
    if (const JsonValue* list = v.get("logins"))
        for (auto& e : list->items) {
            if (e.items.size() != 4 && e.items.size() != 6) continue;
            SyncLogin one;
            one.origin = e.items[0].s; one.name = e.items[1].s; one.password = e.items[2].s; one.when = e.items[3].s;
            if (e.items.size() == 6) { one.old = e.items[4].s; one.oldWhen = e.items[5].s; }
            if (!OriginOk(one.origin) || one.name.size() > 4000 || one.password.empty() || one.password.size() > 40000 || one.when.empty() || !SyncStampOk(one.when) ||
                one.old.size() > 40000 || !SyncStampOk(one.oldWhen) || one.old.empty() != one.oldWhen.empty()) continue;
            out.list.push_back(std::move(one));
        }
    if (const JsonValue* gone = v.get("gone"))
        for (auto& [key, when] : gone->members)
            if (key.size() == 32 && !when.s.empty() && SyncStampOk(when.s)) out.gone[key].when = when.s;
    return true;
}
