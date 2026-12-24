// Lyra - synchronization: the user's Google Drive as the place for the files (see SyncCore.h).
//
// Lyra asks for one right only, drive.appdata: a hidden folder of its own on the drive. It cannot
// see the user's other files. The sign-in is a usual page in a tab; Google then goes to an address
// on this computer with a one-time code, which Lyra takes from the navigation itself (nothing
// listens there) and changes for a token, with a proof that only this Lyra has (PKCE).
// Tests: LYRA_SYNC_SERVER=http://127.0.0.1:<port> is used in place of Google (tests/sync/drive.py).
#pragma once

#include "sync/SyncCore.h"

class GoogleDrive : public SyncDrive {
public:
    std::string refreshToken;                 // kept with the key of the synchronization
    std::string account;                      // whose drive it is, for the settings page

    static bool Available();                  // this build has an id at Google
    struct SignIn { std::string url, redirect, state, verifier; };
    static SignIn BeginSignIn();              // url: the page to open
    static bool IsAnswer(const SignIn& s, const std::string& url);        // the address the page goes to at the end
    SyncResult FinishSignIn(const SignIn& s, const std::string& url);     // SignedOut: the user said no
    // `last`: no other device is left. Only then is Google told: it takes the right back from Lyra as a
    // whole, and every other device of the user would be signed out with this one.
    void SignOut(bool last);

    SyncResult List(std::vector<SyncFile>& files) override;
    SyncResult Read(const SyncFile& file, std::string& data) override;
    SyncResult Write(const std::string& id, const std::string& name, const std::string& data, SyncFile& written) override;
    SyncResult Delete(const std::string& id) override;

private:
    std::string m_access;
    long long m_accessUntil = 0;
    SyncResult Token(const std::string& form);
    SyncResult Ask(const char* method, const std::string& path, const std::string& type, const std::string& body, std::string& answer, int* status = nullptr);
};
