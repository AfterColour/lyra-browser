// Lyra — менеджер паролей: предложение сохранить вход, автозаполнение, хранение (шифрование Windows).
#pragma once

#include "common/Platform.h"
#include "sync/SyncPasswords.h"

// A script in every page notices a sign-in (a form sent, Enter or a button with a password typed)
// and asks Lyra; the bubble under the address field offers to save or update the password. On a
// page with a password field the saved sign-in for that site is filled in. Passwords are kept in
// passwords.dat, encrypted for the current Windows user (DPAPI): another account or computer
// cannot read the file. A page only ever gets the passwords of its own origin.

struct PasswordAsk {
    unsigned long long seq = 0;
    unsigned long long tabId = 0;
    bool update = false;             // a saved sign-in with another password
    std::string origin;
    std::wstring site, username;
};
const PasswordAsk* PasswordsPendingForTab(unsigned long long tabId);
// 1 save / update; 0 never for this site (save) or not now (update); -1 not now
void PasswordsAnswer(unsigned long long seq, int answer);

struct SavedPassword {
    std::string origin;
    std::wstring username, password;
    long long lastUsed = 0;              // seconds
    std::wstring old;                    // the password before this one, for 30 days
    long long when = 0;                  // Unix ms: since then it is this one
    std::string by;                      // the start of the id of the device that set it; empty: here, or not known
};
std::vector<SavedPassword> PasswordsList();          // by site
std::vector<std::string> PasswordsNeverList();
void PasswordsDelete(const std::string& origin, const std::wstring& username);
void PasswordsRemoveNever(const std::string& origin);
std::wstring PasswordsSiteName(const std::string& origin);
// A passwords CSV exported from Chrome / Edge / Opera (name,url,username,password,...), Firefox
// ("url","username","password",...) or Bitwarden (login_uri,login_username,login_password).
// A sign-in already saved with another password keeps Lyra's. added = -1: not such a file.
struct PasswordsImportResult { int added = 0, same = 0, kept = 0, skipped = 0; };
PasswordsImportResult PasswordsImportCsv(const std::wstring& path);

size_t PasswordsCountForUrl(const std::wstring& url);   // sign-ins saved for the page's site (the key in the address field)
// To the clipboard, after Windows Hello; `old`: the one before.
void PasswordsCopy(HWND owner, const std::string& origin, const std::wstring& username, bool old);
void PasswordsSiteMenu();            // the key: copy a saved sign-in, open the list

// For the synchronization (sync/Sync.cpp): the list itself, null while its file cannot be opened. After a
// change PasswordsKeep writes it; false: it could not be written, and nobody may be told of it.
SyncLogins* PasswordsForSync();
bool PasswordsKeep();
unsigned PasswordsVersion();         // grows with each change of the user's
void PasswordsForgetSync();          // sync of passwords was turned off

void PasswordsInit();                // after AdBlockInit (the shared user content controller)
void PasswordsShutdown();
