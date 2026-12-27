// Lyra - synchronization: how the bookmarks of several devices become one set.
//
// Every device writes only a file of its own, with all it knows. A record carries the time of its
// last change, separately for its text and its place, and the merge takes the later one of each,
// so any device that has read the same files has the same bookmarks, whatever the order. The rest
// of Lyra knows nothing of it: changes made there are found by comparing with the last state.
// No Windows and no WebKit in here: tests/sync builds it alone. Lyra for Android has the same in
// SyncMerge.kt; a change of the format or of a rule has to be made in both.
#pragma once

#include <functional>
#include <map>
#include <string>
#include <vector>

// The time of a change: "<13 digits, Unix ms>-<4 hex digits>-<device>", compared as text. It never
// goes back, and a device that saw a later one goes on from there: what was done after seeing a
// change also counts as later when the clocks of the devices differ.
struct SyncClock {
    std::string device, last;
    std::string Tick(long long nowMs);
    void Seen(const std::string& stamp);
};

long long SyncStampMs(const std::string& stamp);      // 0 when there is none
bool SyncStampOk(const std::string& stamp);           // one, or empty

struct SyncRecord {
    std::string id, parent;              // the two folders that always exist: kSyncFavorites, kSyncBookmarks
    bool folder = false;
    std::string name, url;               // UTF-8
    std::string pos;                     // order in the folder, compared as text (then by id)
    long long added = 0;                 // Unix ms, 0 when not known
    std::string text, place, gone;       // when the name and address, the place, were changed; when it was removed
    bool Removed() const { return !gone.empty() && gone > text && gone > place; }
};
extern const char* const kSyncFavorites;
extern const char* const kSyncBookmarks;

// A bookmark as this device keeps it, in the order of the list.
struct SyncItem {
    long long id = 0, parent = 0;        // 1 = Favorites, 2 = Bookmarks
    bool folder = false;
    std::string name, url;
    long long added = 0;
};

struct SyncState {
    std::map<std::string, SyncRecord> records;       // by id, the removed ones too
    struct Link { std::string id, parent; };         // the record, and the folder it is shown in here
    std::map<long long, Link> links;                 // by the id on this device
    bool joined = false;                             // the bookmarks of this device are among the records
};

using SyncRecords = std::vector<SyncRecord>;

// Takes in what changed in `items` since the last call and what the other devices know. `items`
// becomes what this device has to show; true if it is not what was given.
// `newSyncId` gives a random id, `nextId` is the next free id on this device.
bool SyncMergeStep(SyncState& state, std::vector<SyncItem>& items, const std::vector<SyncRecords>& others,
                   SyncClock& clock, long long nowMs, long long& nextId, const std::function<std::string()>& newSyncId);

// A key that sorts between two others ("" = open end); `a` < `b`.
std::string SyncBetween(const std::string& a, const std::string& b);

std::string SyncRecordsToJson(const std::map<std::string, SyncRecord>& records);
bool SyncRecordsFromJson(const std::string& json, SyncRecords& out);
// The choices in the settings that are the same on all devices, as text. A key with a colon ("ads:example.com")
// is there only while the user has chosen something for it; "" stands for none.
struct SyncChoice { std::string value, when; };      // when: a stamp of SyncClock
struct SyncSettings {
    std::map<std::string, SyncChoice> choices;       // also those this Lyra does not know: another one may
    std::map<std::string, std::string> here;         // what this device had when it was looked at last
    bool looked = false;
};
using SyncValues = std::map<std::string, std::string>;
// Takes in what the user changed here since the last call and what the other devices know. `usual`: as in a new
// Lyra, nothing to tell the others of. Returns what has to be set here; SyncSettingsSet then takes what is there.
SyncValues SyncMergeSettings(SyncSettings& s, const SyncValues& now, const SyncValues& usual,
                             const std::vector<std::map<std::string, SyncChoice>>& others, SyncClock& clock, long long nowMs);
void SyncSettingsSet(SyncSettings& s, const SyncValues& now);
std::string SyncChoicesToJson(const std::map<std::string, SyncChoice>& choices);
bool SyncChoicesFromJson(const std::string& json, std::map<std::string, SyncChoice>& out);

std::string SyncClean(const std::string& text);      // one line, without blanks at the ends
