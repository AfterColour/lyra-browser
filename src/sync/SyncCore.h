// Lyra - synchronization: the devices, their files on the drive, and how a device joins or leaves.
//
// Nothing of Windows in here but the encryption; the drive is behind an interface, so that
// tests/sync tries whole sets of devices in memory. Lyra for Android has the same in SyncCore.kt.
//
// Files on the drive (all sealed, see SyncCrypto.h; names say nothing about the contents):
//   dev-<device>             what this device knows: its name, all bookmarks and settings. Only it writes the file
//                            (and the device that changes the key, once, for the others).
//   tabs-<device>            its open tabs: a small file, they change all the time
//   hist-<device>            the pages it has visited; written anew now and then
//   hnew-<device>            those since then, and the pages removed from the history
//   pass-<device>            the passwords, only when the user shares them; its size tells little of how many
//   key-<old key>-<new key>  a device was removed: the new key, wrapped for each of the others
//   send-<device>-<random>   a page sent to that device, which removes the file
//   pair-<id>-a, b, n, c     a device is being connected (see SyncPairing); gone after that
#pragma once

#include "sync/SyncHistory.h"
#include "sync/SyncMerge.h"
#include "sync/SyncPasswords.h"

#include <atomic>
#include <map>
#include <string>
#include <vector>

enum class SyncResult {
    Ok,
    Offline,          // no connection
    SignedOut,        // the drive wants the user to sign in again
    Full,             // no space on the drive
    Failed,           // the drive answered something else
    Removed,          // this device was disconnected by another
    AlreadyThere,     // creating: there is a synchronization on this drive
    NothingThere,     // joining: there is none
    WrongCode,        // not a recovery code, or not the one of this drive
    OldCode,          // it was the code until a device was removed
};

struct SyncFile { std::string id, name, version; long long modified = 0; };      // Unix ms

class SyncDrive {
public:
    virtual ~SyncDrive() = default;
    virtual SyncResult List(std::vector<SyncFile>& files) = 0;
    virtual SyncResult Read(const SyncFile& file, std::string& data) = 0;
    // Replaces the file `id`, or makes a new one when it is empty. `written`: as List tells it from now on.
    virtual SyncResult Write(const std::string& id, const std::string& name, const std::string& data, SyncFile& written) = 0;
    virtual SyncResult Delete(const std::string& id) = 0;         // Ok when it is gone already
};

// Whether a file could be one of ours. A drive that the user can put things on lists no others: they are left alone.
bool SyncIsFileName(const std::string& name);

struct SyncedTab { std::string title, url; };
struct SyncPeer {
    std::string id, name, kind, pub;          // kind: "pc" or "phone"
    long long seen = 0;                       // Unix ms
    std::vector<SyncedTab> tabs;
    SyncRecords bookmarks;
    std::string version, tabsVersion;         // of the files this was read from
    std::map<std::string, SyncChoice> settings;
    // The history: hist- and hnew-. Taken over by MergeHistory, which then notes the versions.
    std::string historyVersion[2], historyNext[2];
    std::vector<std::pair<std::string, SyncVisit>> visits;
    std::map<std::string, long long> gone;
    // The passwords, taken over by MergePasswords and not kept here after that.
    std::string passwordsVersion;
    SyncLogins logins;
    bool HistoryWaits() const { return historyVersion[0] != historyNext[0] || historyVersion[1] != historyNext[1]; }
};
struct SyncSent { std::string url, title, from; };

class SyncCore {
public:
    std::string secret, before;               // the key, and the one before it
    std::string id, priv, pub, name, kind;    // this device
    SyncState state;
    SyncSettings settings;
    bool shareHistory = false, shareSettings = false, sharePasswords = false;       // the user's choice, set before each round
    SyncClock clock;
    std::map<std::string, SyncPeer> peers;
    std::vector<SyncSent> received;           // pages sent to this device: the caller takes them out

    bool On() const { return !secret.empty(); }
    std::string Code() const;

    // `name` and `kind` are set before. A new device identity each time.
    SyncResult Create(SyncDrive& drive);
    SyncResult Join(SyncDrive& drive, const std::string& newSecret);

    // Between two rounds: whether another device has written something since the last one. One request, nothing is read.
    SyncResult Look(SyncDrive& drive, bool& news) const;

    // One round: Fetch, then Merge where the bookmarks are, then Push.
    SyncResult Fetch(SyncDrive& drive, long long nowMs);
    bool Merge(std::vector<SyncItem>& items, long long& nextId, long long nowMs);         // true: `items` changed
    // Between Fetch and Push, when they are shared. The first returns what to set; then SyncSettingsSet.
    SyncValues MergeSettings(const SyncValues& now, const SyncValues& usual, long long nowMs);
    bool HistoryWaits() const;                                    // there is something for MergeHistory, whatever happened here
    bool MergeHistory(SyncHistory& h, long long nowMs);           // true: `h` changed
    bool PlanHistory(const SyncHistory& h, long long nowMs);      // what Push has to write; false: later, it was just written
    // Between Fetch and Push, when they are shared and could be read here; without it Push leaves them as they are.
    bool MergePasswords(SyncLogins& l, long long nowMs);          // true: `l` changed. It has to be kept, or:
    void KeepPasswords() { m_planPasswords.clear(); }             // nothing is told to the others this time
    long long historyBase = 0;                                    // after Push: the new `base`, if not 0
    SyncResult Push(SyncDrive& drive, const std::vector<SyncedTab>& tabs, long long nowMs);

    SyncResult Send(SyncDrive& drive, const std::string& device, const SyncedTab& page);
    SyncResult RemoveDevice(SyncDrive& drive, const std::string& device, long long nowMs);       // makes a new key
    // Off again. `everything`: nothing stays on the drive; `last` tells whether this was the only device.
    SyncResult Leave(SyncDrive& drive, bool everything, bool* last = nullptr);
    void Forget();                                                // this device has no part in it any more

    // To be kept, encrypted, on this device. The tabs and bookmarks of the others are read again.
    std::string Save() const;
    bool Load(const std::string& json);

private:
    std::vector<SyncFile> m_files;            // the last list
    std::string m_pushed, m_pushedTabs;       // hashes of the contents of our files
    long long m_pushedAt = 0;                 // the tabs
    long long m_followedAt = 0;              // when the key was changed last
    std::string m_historyKey, m_historyPeers; // the key our files are under; the devices at the last merge
    std::string m_planAll, m_planNew, m_pushedNew, m_goneSent, m_goneNow;
    long long m_planAt = 0, m_historyAt = 0;
    std::string m_planPasswords, m_pushedPasswords;
    std::string HistoryPeers() const;
    const SyncFile* Find(const std::string& name) const;
    std::vector<std::string> Marks(const std::vector<SyncFile>& files) const;
    SyncResult Put(SyncDrive& drive, const std::string& name, const std::string& sealed);
    SyncResult FollowKeys(SyncDrive& drive, long long nowMs);
    SyncResult ReadDevice(SyncDrive& drive, const SyncFile& file, SyncPeer& peer);
    SyncResult ReadHistory(SyncDrive& drive, const SyncFile& file, int part, SyncPeer& peer);
    SyncResult DropOwn(SyncDrive& drive, const std::string& name);
    SyncResult PushPasswords(SyncDrive& drive);
    SyncResult PushHistory(SyncDrive& drive, long long nowMs);
    SyncResult ReadTabs(SyncDrive& drive, const SyncFile& file, SyncPeer& peer);
    void NewIdentity();
};

// Connecting a device. One shows a QR code, the other scans it; either of them may be the one that
// has the key. Both then show the same two digits, and the one with the key asks its user.
//   The code holds a random password (it opens the files of this pairing), the hash of the
// public key of the one that shows it, so the scanning side knows whom it talks to, and where the drive is. The other way
// round the two digits tell: they come from both public keys and a number that the showing side
// gives away only after it has seen the other's key, so nobody can try keys until the digits match.
class SyncPairing {
public:
    enum class Step { Waiting, Confirm, Approve, Done, Failed };
    enum class Trouble { None, Drive, BadCode, OtherAccount, NobodyHasKey, TwoKeys, Expired };

    // Shows a code. `me.secret` empty: this device wants to join. `where`: the drive, for one that is not on it
    // yet: "g" (Google Drive) or "w<address>\n<user>" (WebDAV). Never a password.
    SyncResult Show(SyncDrive& drive, const SyncCore& me, long long nowMs, const std::string& where = "g");
    static std::string Where(const std::string& text);          // of a code; empty when it is none
    std::string Qr() const { return m_qr; }
    // Scans one.
    SyncResult Scan(SyncDrive& drive, const SyncCore& me, const std::string& text, long long nowMs);
    // Every two seconds until Done or Failed. In Confirm this device asks "is it <Number()> there?"
    // and calls Allow; in Approve it shows the number and the other asks.
    SyncResult Poll(SyncDrive& drive, long long nowMs);
    SyncResult Allow(SyncDrive& drive);
    void End(SyncDrive& drive);               // removes the files of this pairing

    Step step = Step::Waiting;
    Trouble trouble = Trouble::None;
    std::string otherName, otherKind, newSecret;      // newSecret: Done, and this device was to join
    int number = -1;
private:
    bool m_shows = false;
    std::string m_password, m_id, m_priv, m_pub, m_otherPub, m_nonce, m_secret, m_qr, m_name, m_kind;
    std::string m_otherKey;                   // the id of the key the other has
    long long m_until = 0;
    std::vector<std::string> m_mine;
    std::string File(const char* part) const { return "pair-" + m_id + "-" + part; }
    std::string Between() const;              // the key only these two can work out
    std::string Hello() const;
    bool Meet(const std::string& json);
    void Digits();
    SyncResult Put(SyncDrive& drive, const char* part, const std::string& key, const std::string& json);
    SyncResult Get(SyncDrive& drive, const std::vector<SyncFile>& files, const char* part, const std::string& key, std::string& json, bool& there);
    void Fail(Trouble t) { step = Step::Failed; trouble = t; }
};
constexpr long long kSyncPairingMs = 5 * 60 * 1000;
