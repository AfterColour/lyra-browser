// Lyra - synchronization: how the saved passwords of several devices become one list.
//
// A password goes with the time it was set, and the latest one counts; the one before it is kept for
// 30 days, so that no merge loses the password that works. A sign-in is removed on the others only when
// the user removed it on some device: that is noted where it happens, never concluded from a sign-in that
// is missing. So a list that was lost, or is an older copy, only gets back what the others have.
// A sign-in that a device brings along when it joins is never removed by what happened before.
// No Windows and no WebKit in here. Lyra for Android has the same in SyncPasswords.kt; a change of the
// format or of a rule has to be made in both.
#pragma once

#include "sync/SyncMerge.h"

struct SyncLogin {
    std::string origin, name, password;      // UTF-8; "https://example.com"
    long long used = 0;                      // Unix ms, of this device only
    std::string old, oldWhen;                // the password before this one
    std::string when;                        // a stamp of SyncClock, empty: the others were not told of it yet
    long long changed = 0;                   // Unix ms: set here since `when`
};

struct SyncRemoval {
    std::string when, before;                // when it was removed; the time of what was removed
    long long changed = 0;                   // as in SyncLogin
};

struct SyncLogins {
    std::vector<SyncLogin> list;
    std::map<std::string, SyncRemoval> gone; // by SyncLoginKey: the name of the site is not kept
    bool joined = false;                     // `list` was put together with that of the others
};

constexpr long long kSyncOldPasswordMs = 30LL * 24 * 3600 * 1000;

std::string SyncLoginKey(const std::string& origin, const std::string& name);

// What the user does. The first adds the sign-in or gives it another password.
void SyncLoginSet(SyncLogins& l, const std::string& origin, const std::string& name, const std::string& password, long long used, long long nowMs);
void SyncLoginRemove(SyncLogins& l, const std::string& origin, const std::string& name, long long nowMs);
bool SyncLoginsPrune(SyncLogins& l, long long nowMs);      // the old passwords, after their time; true: there were some
void SyncLoginsForget(SyncLogins& l);        // sync was turned off: later it begins as on a new device

// Takes in what the others have. True: `l` is another now and has to be kept before it is told to them.
bool SyncLoginsMerge(SyncLogins& l, const std::vector<SyncLogins>& others, SyncClock& clock, long long nowMs);

std::string SyncLoginsToJson(const SyncLogins& l);
bool SyncLoginsFromJson(const std::string& json, SyncLogins& out);
