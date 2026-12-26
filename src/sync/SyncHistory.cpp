// Lyra - synchronization: how the visited pages of several devices become one history (see SyncHistory.h).
#include "sync/SyncHistory.h"
#include "core/Json.h"
#include "sync/SyncCrypto.h"

#include <algorithm>
#include <cstdlib>

static const long long kDay = 24LL * 3600 * 1000;
static const long long kKeep = 180 * kDay;           // as long as the history itself (browser/History.cpp)
static const size_t kMaxGone = 3000;

std::string SyncGoneKey(const std::string& url) { return "u" + SyncHex(SyncSha256("lyra page\n" + url).substr(0, 8)); }

static bool KeyOk(const std::string& k) {
    if (k.size() < 2 || k.size() > 17) return false;
    if (k[0] == 'u') return k.size() == 17 && std::all_of(k.begin() + 1, k.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
    return k[0] == 'r' && std::all_of(k.begin() + 1, k.end(), [](char c) { return c >= '0' && c <= '9'; });
}

static bool Covers(const std::map<std::string, long long>& gone, const std::string& url, long long last) {
    bool pages = false;
    for (auto& [key, until] : gone) {
        if (key[0] == 'u') { pages = true; break; }        // (they are the last ones)
        if (last <= until && last >= strtoll(key.c_str() + 1, nullptr, 10)) return true;
    }
    if (!pages) return false;
    auto it = gone.find(SyncGoneKey(url));
    return it != gone.end() && last <= it->second;
}

bool SyncIsGone(const SyncHistory& h, const std::string& url, long long last) { return Covers(h.gone, url, last); }

bool SyncHistoryRemove(SyncHistory& h, const std::map<std::string, long long>& gone, long long nowMs) {
    std::map<std::string, long long> fresh;
    for (auto& [key, until] : gone) {
        if (!KeyOk(key) || until + kKeep < nowMs || until > nowMs + kDay) continue;
        long long& known = h.gone[key];
        if (until > known) known = fresh[key] = until;
    }
    if (fresh.empty()) return false;
    for (auto it = h.pages.begin(); it != h.pages.end();) {
        if (!Covers(fresh, it->first, it->second.last)) { ++it; continue; }
        // It is among what this device has published: that has to be written anew, without it.
        if (it->second.from.empty()) h.base = 0;
        it = h.pages.erase(it);
    }
    for (auto it = h.gone.begin(); it != h.gone.end();) it = it->second + kKeep < nowMs ? h.gone.erase(it) : std::next(it);
    if (h.gone.size() > kMaxGone) {
        std::vector<std::pair<long long, std::string>> byAge;
        for (auto& [key, until] : h.gone) byAge.push_back({ until, key });
        std::sort(byAge.begin(), byAge.end());
        for (size_t i = 0; i + kMaxGone < byAge.size(); ++i) h.gone.erase(byAge[i].second);
    }
    return true;
}

bool SyncHistoryAdd(SyncHistory& h, const std::string& url, const SyncVisit& v, long long nowMs) {
    if (url.compare(0, 7, "http://") != 0 && url.compare(0, 8, "https://") != 0) return false;
    if (url.size() >= 8192 || v.last + kKeep < nowMs || v.last > nowMs + kDay || v.visits < 1) return false;
    auto known = h.pages.find(url);
    if (known != h.pages.end() && known->second.last >= v.last) return false;
    if (Covers(h.gone, url, v.last)) return false;
    SyncVisit& at = known != h.pages.end() ? known->second : h.pages[url];
    at.last = v.last;
    at.from = v.from;
    at.visits = std::max(at.visits, v.visits);
    if (!v.title.empty()) at.title = v.title;
    return true;
}

bool SyncHistoryAdopt(SyncHistory& h, const std::set<std::string>& devices) {
    bool changed = false;
    for (auto& [url, v] : h.pages) if (!v.from.empty() && !devices.count(v.from)) { v.from.clear(); changed = true; }
    if (changed) h.base = 0;
    return changed;
}

std::string SyncVisitsToJson(const SyncHistory& h, long long since, size_t* count) {
    std::string out = "[";
    size_t n = 0;
    for (auto& [url, v] : h.pages) {
        if (!v.from.empty() || v.last <= since) continue;
        out += (n++ ? ",\n[" : "[") + std::to_string(v.last) + "," + std::to_string(v.visits) + "," + JsonQuote(url) + "," + JsonQuote(v.title) + "]";
    }
    if (count) *count = n;
    return out + "]";
}

std::vector<std::pair<std::string, SyncVisit>> SyncVisitsFromJson(const JsonValue& v, const std::string& from) {
    std::vector<std::pair<std::string, SyncVisit>> out;
    for (auto& e : v.items) {
        if (e.items.size() < 4 || !e.items[2].isString() || !e.items[3].isString()) continue;
        if (!(e.items[0].n > 0 && e.items[0].n < 1e15) || !(e.items[1].n >= 1 && e.items[1].n < 1e9)) continue;
        SyncVisit visit;
        visit.last = (long long)e.items[0].n;
        visit.visits = (int)e.items[1].n;
        visit.title = e.items[3].s;
        visit.from = from;
        out.push_back({ e.items[2].s, visit });
    }
    return out;
}

std::string SyncGoneToJson(const std::map<std::string, long long>& gone) {
    std::string out = "{";
    for (auto& [key, until] : gone) out += (out.size() > 1 ? ",\"" : "\"") + key + "\":" + std::to_string(until);
    return out + "}";
}

std::map<std::string, long long> SyncGoneFromJson(const JsonValue& v) {
    std::map<std::string, long long> out;
    for (auto& [key, until] : v.members) if (KeyOk(key) && until.n > 0 && until.n < 1e15) out[key] = (long long)until.n;
    return out;
}
