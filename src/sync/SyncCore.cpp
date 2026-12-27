// Lyra - synchronization: the devices and their files on the drive (see SyncCore.h).
#include "sync/SyncCore.h"
#include "core/Json.h"
#include "sync/SyncCrypto.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <set>

static const long long kDay = 24LL * 3600 * 1000;
static const long long kTogether = 3600 * 1000;         // two devices removed "at the same time"

static bool Starts(const std::string& s, const char* with) { return s.compare(0, strlen(with), with) == 0; }
static std::string Pair(const char* key, const std::string& v) { return "\"" + std::string(key) + "\":" + JsonQuote(v); }
static long long Num(const JsonValue& v, const char* key) { const JsonValue* n = v.get(key); return n ? (long long)n->n : 0; }
static const char* const kHistory[] = { "hist-", "hnew-" };
static const char* const kParts[] = { "dev-", "tabs-", "hist-", "hnew-", "pass-" };      // the files of a device
static bool IsPartOf(const std::string& name, const std::string& device) {
    return std::any_of(std::begin(kParts), std::end(kParts), [&](const char* part) { return name == part + device; });
}
static bool Fine(SyncResult r) { return r == SyncResult::Ok; }

// ---- the drive -------------------------------------------------------------
// The same name can be there twice (a write whose answer was lost, repeated): the later one counts.
static const SyncFile* Newest(const std::vector<SyncFile>& files, const std::string& name) {
    const SyncFile* best = nullptr;
    for (auto& f : files) if (f.name == name && (!best || std::tie(f.modified, f.id) > std::tie(best->modified, best->id))) best = &f;
    return best;
}
bool SyncIsFileName(const std::string& name) {
    bool known = false;
    for (const char* start : { "dev-", "tabs-", "hist-", "hnew-", "pass-", "key-", "send-", "pair-" }) known = known || Starts(name, start);
    return known && std::all_of(name.begin(), name.end(), [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'; });
}
const SyncFile* SyncCore::Find(const std::string& name) const { return Newest(m_files, name); }

SyncResult SyncCore::Put(SyncDrive& drive, const std::string& name, const std::string& sealed) {
    const SyncFile* old = Find(name);
    SyncFile written;
    const SyncResult r = drive.Write(old ? old->id : std::string(), name, sealed, written);
    if (!Fine(r)) return r;
    if (old) *const_cast<SyncFile*>(old) = written;
    else m_files.push_back(written);
    return r;
}

// ---- this device -----------------------------------------------------------
std::string SyncCore::Code() const { return On() ? SyncCodeOf(secret) : std::string(); }

void SyncCore::NewIdentity() {
    id = SyncHex(SyncRandom(8));
    SyncNewKeyPair(priv, pub);
    clock.device = id.substr(0, 8);
    state = SyncState();
    peers.clear();
    received.clear();
    before.clear();
    m_pushed.clear();
    m_pushedTabs.clear();
    m_pushedAt = m_followedAt = 0;
    settings = SyncSettings();
    m_historyKey.clear(); m_historyPeers.clear(); m_planAll.clear(); m_planNew.clear(); m_pushedNew.clear(); m_goneSent.clear();
    m_planPasswords.clear(); m_pushedPasswords.clear();
    historyBase = m_planAt = m_historyAt = 0;
}

void SyncCore::Forget() {
    const std::string n = name, k = kind;
    *this = SyncCore();
    name = n;
    kind = k;
}

SyncResult SyncCore::Create(SyncDrive& drive) {
    std::vector<SyncFile> files;
    if (const SyncResult r = drive.List(files); !Fine(r)) return r;
    for (auto& f : files) if (Starts(f.name, "dev-")) return SyncResult::AlreadyThere;
    NewIdentity();
    m_files = files;
    secret = SyncRandom(kSyncSecretBytes);
    return SyncResult::Ok;
}

SyncResult SyncCore::Join(SyncDrive& drive, const std::string& newSecret) {
    if (newSecret.size() != kSyncSecretBytes) return SyncResult::WrongCode;
    std::vector<SyncFile> files;
    if (const SyncResult r = drive.List(files); !Fine(r)) return r;
    const std::string keyId = SyncKeyId(newSecret);
    bool any = false, match = false;
    for (auto& f : files) {
        if (Starts(f.name, ("key-" + SyncHex(keyId) + "-").c_str())) return SyncResult::OldCode;
        if (!Starts(f.name, "dev-")) continue;
        any = true;
        std::string data, plain;
        if (match) continue;
        if (const SyncResult r = drive.Read(f, data); !Fine(r)) return r;
        match = SyncOpen(newSecret, f.name, data, plain);
    }
    if (!match) return any ? SyncResult::WrongCode : SyncResult::NothingThere;
    NewIdentity();
    m_files = files;
    secret = newSecret;
    return SyncResult::Ok;
}

SyncResult SyncCore::Leave(SyncDrive& drive, bool everything, bool* last) {
    std::vector<SyncFile> files;
    if (const SyncResult r = drive.List(files); !Fine(r)) return r;
    const std::string own = "dev-" + id;
    // The last device leaves its file, or what is to be kept would be gone.
    const bool others = std::any_of(files.begin(), files.end(), [&](auto& f) { return Starts(f.name, "dev-") && f.name != own; });
    for (auto& f : files)
        if (everything || (others && IsPartOf(f.name, id)) || Starts(f.name, ("send-" + id + "-").c_str()))
            if (const SyncResult r = drive.Delete(f.id); !Fine(r)) return r;
    if (last) *last = !others;
    Forget();
    return SyncResult::Ok;
}

// ---- the key ---------------------------------------------------------------
static std::string WrapKey(const std::string& priv, const std::string& pub, const std::string& old) {
    const std::string z = SyncShared(priv, pub);
    return z.empty() ? std::string() : SyncDerive(z + old, "lyra sync wrap", kSyncSecretBytes);
}

// Another device was removed: on to the new key. Were two removed at the same time by two devices,
// everybody takes the smaller key, also those who already followed the other one.
//
// The removed one still has the old key and may put files under it there, with any date. So a file counts by
// what it proves: 0, a device this one knows made it (only that one can wrap a key for this device);
// 1, this device is not among the receivers; 2, a device this one does not know yet made it. The last two
// prove nothing: only without one of the first, and once a key was followed, 1 only when it came together
// with that and 2 never.
SyncResult SyncCore::FollowKeys(SyncDrive& drive, long long nowMs) {
    for (int turn = 0; turn < 100; ++turn) {
        bool moved = false;
        for (const std::string& from : { before, secret }) {
            if (from.empty()) continue;
            const bool again = from != secret;                     // instead of the key followed before
            const std::string start = "key-" + SyncHex(SyncKeyId(from)) + "-", now = start + SyncHex(SyncKeyId(secret));
            struct Way { std::string name, by, fresh; std::set<std::string> receivers; };
            std::unique_ptr<Way> best[3];
            const SyncFile* followed = again ? Find(now) : nullptr;
            for (auto& f : m_files) {
                if (!Starts(f.name, start.c_str()) || (again && f.name >= now)) continue;
                std::string data, plain;
                if (const SyncResult r = drive.Read(f, data); !Fine(r)) return r;
                JsonValue v;
                if (!SyncOpen(from, f.name, data, plain) || !JsonParse(plain, v)) continue;
                Way way { f.name, v.str("by") };
                const std::string theirPub = SyncUnbase64(v.str("pub"));
                auto peer = peers.find(way.by);
                const bool known = peer != peers.end() && !peer->second.pub.empty();
                if (way.by == id || (known && peer->second.pub != theirPub)) continue;
                std::string mine;
                if (const JsonValue* wraps = v.get("for")) {
                    mine = wraps->str(id);
                    for (auto& [other, p] : peers) if (wraps->get(other)) way.receivers.insert(other);
                }
                int kind = known ? 0 : 2;
                if (mine.empty()) kind = 1;
                else if (!SyncOpen(WrapKey(priv, theirPub, from), f.name + "/" + id, SyncUnbase64(mine), way.fresh) || way.fresh.size() != kSyncSecretBytes ||
                    f.name != start + SyncHex(SyncKeyId(way.fresh))) continue;
                if (again && (kind == 2 || (kind == 1 && (!followed || f.modified > followed->modified + kTogether)))) continue;
                if (!best[kind] || way.name < best[kind]->name) best[kind] = std::make_unique<Way>(std::move(way));
            }
            const Way* way = best[0] ? best[0].get() : best[1] ? best[1].get() : best[2].get();
            if (!way) continue;
            if (way == best[1].get()) return SyncResult::Removed;
            before = from;
            secret = way->fresh;
            m_followedAt = nowMs;
            // Those who are not among the receivers are the removed ones.
            for (auto it = peers.begin(); it != peers.end();) it = it->first != way->by && !way->receivers.count(it->first) ? peers.erase(it) : std::next(it);
            for (auto& [other, p] : peers) { p.version.clear(); p.tabsVersion.clear(); p.passwordsVersion.clear(); for (int i : { 0, 1 }) p.historyVersion[i] = p.historyNext[i] = ""; }
            m_pushed.clear();
            m_pushedTabs.clear();
            moved = true;
            break;
        }
        if (!moved) return SyncResult::Ok;
    }
    return SyncResult::Failed;
}

SyncResult SyncCore::RemoveDevice(SyncDrive& drive, const std::string& device, long long nowMs) {
    if (const SyncResult r = Fetch(drive, nowMs); !Fine(r)) return r;           // with the latest of the others
    const std::string fresh = SyncRandom(kSyncSecretBytes), name = "key-" + SyncHex(SyncKeyId(secret)) + "-" + SyncHex(SyncKeyId(fresh));
    std::string json = "{\"v\":1," + Pair("by", id) + "," + Pair("pub", SyncBase64(pub)) + ",\"for\":{";
    bool first = true;
    std::vector<std::pair<std::string, std::string>> files;                     // the others' files under the new key
    for (auto& [other, p] : peers) {
        if (other == device) continue;
        const std::string wrap = WrapKey(priv, p.pub, secret);
        if (wrap.empty()) continue;
        if (!first) json += ",";
        first = false;
        json += Pair(other.c_str(), SyncBase64(SyncSeal(wrap, name + "/" + other, fresh)));
        for (const char* part : kParts) {
            const SyncFile* f = Find(part + other);
            std::string data, plain;
            if (!f) continue;
            if (const SyncResult r = drive.Read(*f, data); !Fine(r)) return r;
            if (SyncOpen(secret, f->name, data, plain)) files.push_back({ f->name, SyncSeal(fresh, f->name, plain) });
        }
    }
    json += "}}";
    // From here on the others follow; what fails later is made good by the devices themselves.
    if (const SyncResult r = Put(drive, name, SyncSeal(secret, name, json)); !Fine(r)) return r;
    before = secret;
    secret = fresh;
    m_followedAt = nowMs;
    peers.erase(device);
    m_pushed.clear();
    m_pushedTabs.clear();
    SyncResult result = SyncResult::Ok;
    for (auto& [file, sealed] : files) if (const SyncResult r = Put(drive, file, sealed); !Fine(r)) result = r;
    for (auto& f : std::vector<SyncFile>(m_files))
        if (IsPartOf(f.name, device) || Starts(f.name, ("send-" + device + "-").c_str())) drive.Delete(f.id);
    return result;
}

// ---- a round ---------------------------------------------------------------
SyncResult SyncCore::ReadDevice(SyncDrive& drive, const SyncFile& file, SyncPeer& peer) {
    std::string data, plain;
    if (const SyncResult r = drive.Read(file, data); !Fine(r)) return r;
    JsonValue v;
    peer.version = file.version;                       // not readable: not again until it changes
    if (!SyncOpen(secret, file.name, data, plain) || !JsonParse(plain, v) || v.str("id") != peer.id) return SyncResult::Ok;
    peer.name = v.str("name");
    peer.kind = v.str("kind");
    if (peer.pub.empty()) peer.pub = SyncUnbase64(v.str("pub"));
    peer.bookmarks.clear();
    if (const JsonValue* b = v.get("bookmarks")) SyncRecordsFromJson(b->raw, peer.bookmarks);
    peer.settings.clear();
    if (const JsonValue* s = v.get("settings")) SyncChoicesFromJson(s->raw, peer.settings);
    return SyncResult::Ok;
}

SyncResult SyncCore::ReadTabs(SyncDrive& drive, const SyncFile& file, SyncPeer& peer) {
    std::string data, plain;
    if (const SyncResult r = drive.Read(file, data); !Fine(r)) return r;
    JsonValue v;
    peer.tabsVersion = file.version;
    if (!SyncOpen(secret, file.name, data, plain) || !JsonParse(plain, v)) return SyncResult::Ok;
    peer.seen = Num(v, "seen");
    peer.tabs.clear();
    if (const JsonValue* tabs = v.get("tabs"))
        for (auto& t : tabs->items) peer.tabs.push_back({ t.str("t"), t.str("u") });
    return SyncResult::Ok;
}

SyncResult SyncCore::ReadHistory(SyncDrive& drive, const SyncFile& file, int part, SyncPeer& peer) {
    std::string data, plain;
    if (const SyncResult r = drive.Read(file, data); !Fine(r)) return r;
    JsonValue v;
    peer.historyNext[part] = file.version;
    if (!SyncOpen(secret, file.name, data, plain) || !JsonParse(plain, v)) return SyncResult::Ok;
    if (const JsonValue* list = v.get("visits")) for (auto& one : SyncVisitsFromJson(*list, peer.id)) peer.visits.push_back(std::move(one));
    if (const JsonValue* gone = v.get("gone")) for (auto& [key, until] : SyncGoneFromJson(*gone)) peer.gone[key] = std::max(peer.gone[key], until);
    return SyncResult::Ok;
}

// The files that a round here would read, with their versions.
std::vector<std::string> SyncCore::Marks(const std::vector<SyncFile>& files) const {
    std::vector<std::string> marks;
    for (auto& f : files) {
        if (Starts(f.name, "pair-") || (Starts(f.name, "send-") && !Starts(f.name, ("send-" + id + "-").c_str()))) continue;
        if ((!sharePasswords && Starts(f.name, "pass-")) || (!shareHistory && (Starts(f.name, kHistory[0]) || Starts(f.name, kHistory[1])))) continue;
        if (!IsPartOf(f.name, id)) marks.push_back(f.name + " " + f.version);
        else if (f.name == "dev-" + id) marks.push_back(f.name);              // gone: this device was removed
    }
    std::sort(marks.begin(), marks.end());
    return marks;
}

SyncResult SyncCore::Look(SyncDrive& drive, bool& news) const {
    news = false;
    if (!On()) return SyncResult::Ok;
    std::vector<SyncFile> files;
    const SyncResult r = drive.List(files);
    if (Fine(r)) news = Marks(files) != Marks(m_files);
    return r;
}

SyncResult SyncCore::Fetch(SyncDrive& drive, long long nowMs) {
    std::vector<SyncFile> files;
    if (const SyncResult r = drive.List(files); !Fine(r)) return r;
    m_files.swap(files);
    if (const SyncResult r = FollowKeys(drive, nowMs); !Fine(r)) return r;
    std::map<std::string, SyncPeer> now;
    for (auto& f : m_files) {
        if (!Starts(f.name, "dev-") || f.name == "dev-" + id || &f != Find(f.name)) continue;
        const std::string other = f.name.substr(4);
        SyncPeer p;
        if (auto known = peers.find(other); known != peers.end()) p = known->second;
        p.id = other;
        if (p.version != f.version) if (const SyncResult r = ReadDevice(drive, f, p); !Fine(r)) return r;
        if (const SyncFile* t = Find("tabs-" + other); t && p.tabsVersion != t->version) if (const SyncResult r = ReadTabs(drive, *t, p); !Fine(r)) return r;
        for (int part : { 0, 1 })
            if (const SyncFile* h = shareHistory ? Find(kHistory[part] + other) : nullptr; h && p.historyNext[part] != h->version)
                if (const SyncResult r = ReadHistory(drive, *h, part, p); !Fine(r)) return r;
        if (const SyncFile* f2 = sharePasswords ? Find("pass-" + other) : nullptr; f2 && p.passwordsVersion != f2->version) {
            std::string data, plain;
            if (const SyncResult r = drive.Read(*f2, data); !Fine(r)) return r;
            p.passwordsVersion = f2->version;
            p.logins = {};
            if (SyncOpen(secret, f2->name, data, plain)) SyncLoginsFromJson(plain, p.logins);
        }
        now[other] = std::move(p);
    }
    // One whose file cannot be read (it does not have the new key yet) is known by its name from before, or not shown.
    for (auto it = now.begin(); it != now.end();) it = it->second.pub.empty() ? now.erase(it) : std::next(it);
    peers.swap(now);
    const std::string mail = "send-" + id + "-";
    for (auto& f : std::vector<SyncFile>(m_files)) {
        if (Starts(f.name, "pair-") && f.modified && f.modified + kDay < nowMs) drive.Delete(f.id);
        // Of a device that was disconnected by a Lyra that did not know of these files.
        for (const char* part : { "hist-", "hnew-", "pass-" })
            if (Starts(f.name, part) && f.modified && f.modified + kDay < nowMs && f.name.substr(5) != id && !Find("dev-" + f.name.substr(5))) drive.Delete(f.id);
        if (!Starts(f.name, mail.c_str())) continue;
        std::string data, plain;
        if (const SyncResult r = drive.Read(f, data); !Fine(r)) return r;
        JsonValue v;
        // Under the key before this one only shortly after the change: the removed device still has it.
        const bool open = SyncOpen(secret, f.name, data, plain) ||
            (!before.empty() && nowMs <= m_followedAt + kTogether && SyncOpen(before, f.name, data, plain));
        if (!open && f.modified + 30 * kDay > nowMs) continue;                  // under a key still to come
        if (const SyncResult r = drive.Delete(f.id); !Fine(r)) return r;        // first, or it would come twice
        if (open && JsonParse(plain, v)) received.push_back({ v.str("u"), v.str("t"), v.str("from") });
    }
    return SyncResult::Ok;
}

bool SyncCore::Merge(std::vector<SyncItem>& items, long long& nextId, long long nowMs) {
    std::vector<SyncRecords> others;
    for (auto& [other, p] : peers) others.push_back(p.bookmarks);
    return SyncMergeStep(state, items, others, clock, nowMs, nextId, [] { return SyncHex(SyncRandom(8)); });
}

SyncValues SyncCore::MergeSettings(const SyncValues& now, const SyncValues& usual, long long nowMs) {
    std::vector<std::map<std::string, SyncChoice>> others;
    for (auto& [other, p] : peers) others.push_back(p.settings);
    return SyncMergeSettings(settings, now, usual, others, clock, nowMs);
}

// ---- the passwords ---------------------------------------------------------
bool SyncCore::MergePasswords(SyncLogins& l, long long nowMs) {
    std::vector<SyncLogins> others;
    for (auto& [other, p] : peers) others.push_back(std::exchange(p.logins, {}));
    const bool changed = SyncLoginsMerge(l, others, clock, nowMs);
    m_planPasswords = SyncLoginsToJson(l);
    // Blanks up to the next 4 KB: the drive cannot tell from the size that a password was added.
    m_planPasswords.resize((m_planPasswords.size() / 4096 + 1) * 4096, ' ');
    return changed;
}

SyncResult SyncCore::DropOwn(SyncDrive& drive, const std::string& name) {
    for (auto& f : std::vector<SyncFile>(m_files)) {
        if (f.name != name) continue;
        if (const SyncResult r = drive.Delete(f.id); !Fine(r)) return r;
        m_files.erase(std::remove_if(m_files.begin(), m_files.end(), [&](auto& g) { return g.id == f.id; }), m_files.end());
    }
    return SyncResult::Ok;
}

SyncResult SyncCore::PushPasswords(SyncDrive& drive) {
    const std::string file = "pass-" + id;
    if (!sharePasswords) {
        for (auto& [other, p] : peers) { p.logins = {}; p.passwordsVersion.clear(); }
        m_planPasswords.clear();
        return DropOwn(drive, file);
    }
    if (m_planPasswords.empty()) return SyncResult::Ok;
    if (const std::string hash = SyncSha256(secret + m_planPasswords); hash != m_pushedPasswords || !Find(file)) {
        if (const SyncResult r = Put(drive, file, SyncSeal(secret, file, m_planPasswords)); !Fine(r)) return r;
        m_pushedPasswords = hash;
    }
    m_planPasswords.clear();
    return SyncResult::Ok;
}

// ---- the history -----------------------------------------------------------
std::string SyncCore::HistoryPeers() const {
    std::string s;
    for (auto& [other, p] : peers) s += other + " ";
    return s;
}

bool SyncCore::HistoryWaits() const {
    if (!shareHistory) return false;
    if (m_historyPeers != HistoryPeers() || m_historyKey != SyncHex(SyncKeyId(secret))) return true;
    for (auto& [other, p] : peers) if (p.HistoryWaits()) return true;
    return !Find("hist-" + id) || !Find("hnew-" + id);
}

bool SyncCore::MergeHistory(SyncHistory& h, long long nowMs) {
    bool changed = false;
    for (auto& [other, p] : peers) changed = SyncHistoryRemove(h, p.gone, nowMs) || changed;
    std::set<std::string> devices;
    bool first = true;                                 // one device is enough to go on with the pages of one that left
    for (auto& [other, p] : peers) {
        devices.insert(other);
        first = first && id < other;
        for (auto& [url, visit] : p.visits) changed = SyncHistoryAdd(h, url, visit, nowMs) || changed;
        p.visits = {};
        p.gone.clear();
        for (int i : { 0, 1 }) p.historyVersion[i] = p.historyNext[i];
    }
    if (first) changed = SyncHistoryAdopt(h, devices) || changed;
    m_historyPeers = HistoryPeers();
    return changed;
}

bool SyncCore::PlanHistory(const SyncHistory& h, long long nowMs) {
    m_planAll.clear();
    m_planNew.clear();
    const std::string gone = SyncGoneToJson(h.gone);
    size_t count = 0;
    // The title of a page comes a little after the visit: the last minutes before `base` are told again.
    std::string latest = h.base ? SyncVisitsToJson(h, h.base - 10 * 60000, &count) : "[]";
    const bool all = !h.base || count > 300 || m_historyKey != SyncHex(SyncKeyId(secret)) || !Find("hist-" + id);
    if (!all && Find("hnew-" + id) && gone == m_goneSent && nowMs - m_historyAt < 5 * 60000) return false;
    if (all) {
        m_planAll = "{\"v\":1,\"visits\":" + SyncVisitsToJson(h, 0) + "}";
        m_planAt = nowMs;
        latest = "[]";
    }
    m_planNew = "{\"v\":1,\"gone\":" + gone + ",\"visits\":" + latest + "}";
    m_goneNow = gone;
    return true;
}

SyncResult SyncCore::PushHistory(SyncDrive& drive, long long nowMs) {
    const std::string all = "hist-" + id, latest = "hnew-" + id;
    if (!shareHistory) {
        for (auto& name : { all, latest }) if (const SyncResult r = DropOwn(drive, name); !Fine(r)) return r;
        // Turned on again it reads everything anew.
        for (auto& [other, p] : peers) { p.visits = {}; p.gone.clear(); for (int i : { 0, 1 }) p.historyVersion[i] = p.historyNext[i] = ""; }
        m_historyKey.clear();
        return SyncResult::Ok;
    }
    if (!m_planAll.empty()) {
        if (const SyncResult r = Put(drive, all, SyncSeal(secret, all, m_planAll)); !Fine(r)) return r;
        historyBase = m_planAt;
        m_historyKey = SyncHex(SyncKeyId(secret));
        m_planAll = {};
    }
    if (m_planNew.empty()) return SyncResult::Ok;
    if (const std::string hash = SyncSha256(secret + m_planNew); hash != m_pushedNew || !Find(latest)) {
        if (const SyncResult r = Put(drive, latest, SyncSeal(secret, latest, m_planNew)); !Fine(r)) return r;
        m_pushedNew = hash;
        m_historyAt = nowMs;
    }
    m_goneSent = m_goneNow;
    m_planNew = {};
    return SyncResult::Ok;
}

SyncResult SyncCore::Push(SyncDrive& drive, const std::vector<SyncedTab>& tabs, long long nowMs) {
    historyBase = 0;
    const std::string about = "dev-" + id, open = "tabs-" + id;
    const std::string json = "{\"v\":1," + Pair("id", id) + "," + Pair("name", name) + "," + Pair("kind", kind) + "," + Pair("pub", SyncBase64(pub)) +
        ",\"bookmarks\":" + SyncRecordsToJson(state.records) +
        (shareSettings ? ",\"settings\":" + SyncChoicesToJson(settings.choices) : std::string()) + "}";
    if (const std::string hash = SyncSha256(secret + json); hash != m_pushed || !Find(about)) {
        if (const SyncResult r = Put(drive, about, SyncSeal(secret, about, json)); !Fine(r)) return r;
        m_pushed = hash;
    }
    std::string list = "[";
    for (auto& t : tabs) list += (list.size() > 1 ? ",{" : "{") + Pair("t", t.title) + "," + Pair("u", t.url) + "}";
    list += "]";
    // Also when nothing changed, once an hour: the others show when this device was last here.
    if (const std::string hash = SyncSha256(secret + list); hash != m_pushedTabs || !Find(open) || nowMs - m_pushedAt > kDay / 24) {
        if (const SyncResult r = Put(drive, open, SyncSeal(secret, open, "{\"v\":1,\"seen\":" + std::to_string(nowMs) + ",\"tabs\":" + list + "}")); !Fine(r)) return r;
        m_pushedTabs = hash;
        m_pushedAt = nowMs;
    }
    if (const SyncResult r = PushPasswords(drive); !Fine(r)) return r;
    return PushHistory(drive, nowMs);
}

SyncResult SyncCore::Send(SyncDrive& drive, const std::string& device, const SyncedTab& page) {
    const std::string file = "send-" + device + "-" + SyncHex(SyncRandom(6));
    SyncFile written;
    return drive.Write(std::string(), file, SyncSeal(secret, file, "{" + Pair("u", page.url) + "," + Pair("t", page.title) + "," + Pair("from", name) + "}"), written);
}

// ---- kept on this device ---------------------------------------------------
std::string SyncCore::Save() const {
    std::string s = "{\"v\":1," + Pair("secret", SyncBase64(secret)) + "," + Pair("before", SyncBase64(before)) + ",\"followed\":" + std::to_string(m_followedAt) + "," + Pair("id", id) + "," +
        Pair("priv", SyncBase64(priv)) + "," + Pair("name", name) + "," + Pair("kind", kind) + "," + Pair("clock", clock.last) +
        ",\"joined\":" + (state.joined ? "true" : "false") + ",\"links\":[";
    bool first = true;
    for (auto& [local, link] : state.links) {
        s += (first ? "[" : ",[") + std::to_string(local) + "," + JsonQuote(link.id) + "," + JsonQuote(link.parent) + "]";
        first = false;
    }
    s += "],\"peers\":[";
    first = true;
    for (auto& [other, p] : peers) {
        s += (first ? "{" : ",{") + Pair("id", other) + "," + Pair("name", p.name) + "," + Pair("kind", p.kind) + "," + Pair("pub", SyncBase64(p.pub)) +
            ",\"seen\":" + std::to_string(p.seen) + "," + Pair("h", p.historyVersion[0]) + "," + Pair("hn", p.historyVersion[1]) + "}";
        first = false;
    }
    s += "]," + Pair("historyKey", m_historyKey) + "," + Pair("historyPeers", m_historyPeers) + ",\"looked\":" + (settings.looked ? "true" : "false") + ",\"here\":{";
    for (auto& [key, value] : settings.here) s += (s.back() == '{' ? "" : ",") + JsonQuote(key) + ":" + JsonQuote(value);
    return s + "},\"choices\":" + SyncChoicesToJson(settings.choices) + ",\"records\":" + SyncRecordsToJson(state.records) + "}";
}

bool SyncCore::Load(const std::string& json) {
    JsonValue v;
    if (!JsonParse(json, v)) return false;
    SyncCore c;
    c.secret = SyncUnbase64(v.str("secret"));
    c.before = SyncUnbase64(v.str("before"));
    c.m_followedAt = Num(v, "followed");
    c.id = v.str("id");
    c.priv = SyncUnbase64(v.str("priv"));
    c.pub = c.priv.substr(0, 65);
    c.name = v.str("name");
    c.kind = v.str("kind");
    c.clock.last = v.str("clock");
    c.clock.device = c.id.substr(0, 8);
    c.state.joined = v.flag("joined");
    if (c.secret.size() != kSyncSecretBytes || c.priv.size() != 97 || c.id.empty()) return false;
    if (const JsonValue* links = v.get("links"))
        for (auto& l : links->items) if (l.items.size() == 3) c.state.links[(long long)l.items[0].n] = { l.items[1].s, l.items[2].s };
    if (const JsonValue* list = v.get("peers"))
        for (auto& p : list->items) {
            SyncPeer& peer = c.peers[p.str("id")];
            peer.id = p.str("id"); peer.name = p.str("name"); peer.kind = p.str("kind"); peer.pub = SyncUnbase64(p.str("pub")); peer.seen = Num(p, "seen");
            peer.historyVersion[0] = peer.historyNext[0] = p.str("h");
            peer.historyVersion[1] = peer.historyNext[1] = p.str("hn");
        }
    c.m_historyKey = v.str("historyKey");
    c.m_historyPeers = v.str("historyPeers");
    c.settings.looked = v.flag("looked");
    if (const JsonValue* here = v.get("here")) for (auto& [key, value] : here->members) c.settings.here[key] = value.s;
    if (const JsonValue* list = v.get("choices")) SyncChoicesFromJson(list->raw, c.settings.choices);
    SyncRecords records;
    const JsonValue* r = v.get("records");
    if (!r || !SyncRecordsFromJson(r->raw, records)) return false;
    for (auto& one : records) c.state.records[one.id] = one;
    c.shareHistory = shareHistory;
    c.shareSettings = shareSettings;
    c.sharePasswords = sharePasswords;
    *this = std::move(c);
    return true;
}

// ---- connecting a device ---------------------------------------------------
static const char k32[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";

static std::string To32(const std::string& data) {
    std::string out;
    unsigned v = 0;
    int bits = 0;
    for (unsigned char c : data) for (v = v << 8 | c, bits += 8; bits >= 5; bits -= 5) out += k32[v >> (bits - 5) & 31];
    if (bits) out += k32[v << (5 - bits) & 31];
    return out;
}

static std::string From32(const std::string& text) {
    std::string out;
    unsigned v = 0;
    int bits = 0;
    for (char c : text) {
        const char* p = c ? strchr(k32, c) : nullptr;
        if (!p) return std::string();
        v = v << 5 | (unsigned)(p - k32);
        if ((bits += 5) >= 8) { bits -= 8; out += (char)(v >> bits & 255); }
    }
    return out;
}

static const char kQrStart[] = "LYRA:";

std::string SyncPairing::Between() const { return WrapKey(m_priv, m_otherPub, m_password); }

std::string SyncPairing::Hello() const {
    return "{\"v\":1," + Pair("pub", SyncBase64(m_pub)) + "," + Pair("name", m_name) + "," + Pair("kind", m_kind) + "," +
        Pair("key", m_secret.empty() ? std::string() : SyncHex(SyncKeyId(m_secret))) + "}";
}

SyncResult SyncPairing::Put(SyncDrive& drive, const char* part, const std::string& key, const std::string& json) {
    SyncFile written;
    const SyncResult r = drive.Write(std::string(), File(part), SyncSeal(key, File(part), json), written);
    if (Fine(r)) m_mine.push_back(written.id);
    return r;
}

SyncResult SyncPairing::Get(SyncDrive& drive, const std::vector<SyncFile>& files, const char* part, const std::string& key, std::string& json, bool& there) {
    there = false;
    const SyncFile* f = Newest(files, File(part));
    if (!f) return SyncResult::Ok;
    std::string data;
    if (const SyncResult r = drive.Read(*f, data); !Fine(r)) return r;
    there = SyncOpen(key, f->name, data, json);
    return SyncResult::Ok;
}

SyncResult SyncPairing::Show(SyncDrive& drive, const SyncCore& me, long long nowMs, const std::string& where) {
    *this = SyncPairing();
    m_shows = true;
    m_secret = me.secret;
    m_name = me.name;
    m_kind = me.kind;
    m_password = SyncRandom(16);
    m_nonce = SyncRandom(16);
    m_id = SyncHex(SyncSha256("lyra pair" + m_password).substr(0, 8));
    m_until = nowMs + kSyncPairingMs;
    SyncNewKeyPair(m_priv, m_pub);
    if (const SyncResult r = Put(drive, "a", m_password, Hello()); !Fine(r)) { Fail(Trouble::Drive); return r; }
    m_qr = kQrStart + To32('\1' + m_password + SyncSha256(m_pub).substr(0, 16) + where);
    return SyncResult::Ok;
}

// What the code says, or nothing.
static std::string Inside(const std::string& text) {
    const std::string code = Starts(text, kQrStart) ? From32(text.substr(sizeof kQrStart - 1)) : std::string();
    return code.size() > 33 && code[0] == 1 ? code : std::string();
}

std::string SyncPairing::Where(const std::string& text) { return Inside(text).empty() ? std::string() : Inside(text).substr(33); }

bool SyncPairing::Meet(const std::string& json) {
    JsonValue v;
    if (!JsonParse(json, v)) return false;
    m_otherPub = SyncUnbase64(v.str("pub"));
    otherName = v.str("name");
    otherKind = v.str("kind");
    m_otherKey = v.str("key");
    if (Between().empty()) return false;
    if (m_secret.empty() && m_otherKey.empty()) Fail(Trouble::NobodyHasKey);
    else if (!m_secret.empty() && !m_otherKey.empty()) Fail(Trouble::TwoKeys);
    return true;
}

void SyncPairing::Digits() {
    const std::string& a = m_shows ? m_pub : m_otherPub, & b = m_shows ? m_otherPub : m_pub;
    const std::string h = SyncSha256("lyra digits" + a + b + m_nonce);
    number = (((unsigned char)h[0] << 16) | ((unsigned char)h[1] << 8) | (unsigned char)h[2]) % 100;
    step = m_secret.empty() ? Step::Approve : Step::Confirm;
}

SyncResult SyncPairing::Scan(SyncDrive& drive, const SyncCore& me, const std::string& text, long long nowMs) {
    *this = SyncPairing();
    m_secret = me.secret;
    m_name = me.name;
    m_kind = me.kind;
    m_until = nowMs + kSyncPairingMs;
    SyncNewKeyPair(m_priv, m_pub);
    const std::string code = Inside(text);
    if (code.empty()) { Fail(Trouble::BadCode); return SyncResult::Ok; }
    m_password = code.substr(1, 16);
    m_id = SyncHex(SyncSha256("lyra pair" + m_password).substr(0, 8));
    std::vector<SyncFile> files;
    std::string json;
    bool there = false;
    SyncResult r = drive.List(files);
    if (Fine(r)) r = Get(drive, files, "a", m_password, json, there);
    if (!Fine(r)) { Fail(Trouble::Drive); return r; }
    if (!there) { Fail(Trouble::OtherAccount); return r; }
    if (Newest(files, File("b"))) { Fail(Trouble::Expired); return r; }          // the code was used already
    if (!Meet(json) || SyncSha256(m_otherPub).substr(0, 16) != code.substr(17, 16)) { Fail(Trouble::BadCode); return r; }
    if (step == Step::Failed) return r;
    if (r = Put(drive, "b", m_password, Hello()); !Fine(r)) Fail(Trouble::Drive);
    return r;
}

SyncResult SyncPairing::Poll(SyncDrive& drive, long long nowMs) {
    if (step == Step::Done || step == Step::Failed) return SyncResult::Ok;
    if (nowMs > m_until) { Fail(Trouble::Expired); return SyncResult::Ok; }
    if (step == Step::Confirm) return SyncResult::Ok;
    std::vector<SyncFile> files;
    std::string json;
    bool there = false;
    if (const SyncResult r = drive.List(files); !Fine(r)) return r;               // tried again
    if (step == Step::Waiting && m_shows) {
        if (const SyncResult r = Get(drive, files, "b", m_password, json, there); !Fine(r) || !there) return r;
        if (!Meet(json)) { Fail(Trouble::BadCode); return SyncResult::Ok; }
        if (step == Step::Failed) return SyncResult::Ok;
        if (const SyncResult r = Put(drive, "n", Between(), "{" + Pair("n", SyncBase64(m_nonce)) + "}"); !Fine(r)) { m_otherPub.clear(); return r; }
        Digits();
        return SyncResult::Ok;
    }
    if (step == Step::Waiting) {
        if (!Newest(files, File("a"))) { Fail(Trouble::Expired); return SyncResult::Ok; }     // the other side gave up
        if (const SyncResult r = Get(drive, files, "n", Between(), json, there); !Fine(r) || !there) return r;
        JsonValue v;
        if (JsonParse(json, v)) m_nonce = SyncUnbase64(v.str("n"));
        if (m_nonce.size() != 16) { Fail(Trouble::BadCode); return SyncResult::Ok; }
        Digits();
        return SyncResult::Ok;
    }
    // Approve: the other one's user has to say yes.
    if (const SyncResult r = Get(drive, files, "c", Between(), json, there); !Fine(r)) return r;
    if (!there) {
        if (!Newest(files, File(m_shows ? "b" : "a"))) Fail(Trouble::Expired);
        return SyncResult::Ok;
    }
    JsonValue v;
    if (JsonParse(json, v)) newSecret = SyncUnbase64(v.str("s"));
    if (newSecret.size() != kSyncSecretBytes || SyncHex(SyncKeyId(newSecret)) != m_otherKey) { newSecret.clear(); Fail(Trouble::BadCode); return SyncResult::Ok; }
    step = Step::Done;
    return SyncResult::Ok;
}

SyncResult SyncPairing::Allow(SyncDrive& drive) {
    if (step != Step::Confirm) return SyncResult::Failed;
    const SyncResult r = Put(drive, "c", Between(), "{" + Pair("s", SyncBase64(m_secret)) + "}");
    // Its own file stays until the other device has the key: then that one clears up.
    if (Fine(r)) { step = Step::Done; m_mine.clear(); }
    return r;
}

void SyncPairing::End(SyncDrive& drive) {
    if (step == Step::Done && !newSecret.empty()) {
        std::vector<SyncFile> files;
        if (Fine(drive.List(files))) for (auto& f : files) if (Starts(f.name, ("pair-" + m_id + "-").c_str())) drive.Delete(f.id);
    }
    for (auto& f : m_mine) drive.Delete(f);
    m_mine.clear();
}
