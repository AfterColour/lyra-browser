// Lyra - synchronization of bookmarks, open tabs, history, settings and passwords between the user's devices.
//
// Everything lies, encrypted, in a place of the user's own; there is no server of Lyra's. The parts:
// SyncMerge (many devices, one set of bookmarks), SyncCrypto, SyncCore (the files, the devices,
// connecting one), and the places: WebDav, FolderDrive, GoogleDrive. This file ties them to the browser: when to look
// at the drive, on which thread, what the settings page and the sidebar show. All functions are for
// the main thread; the drive is talked to on another one, a step at a time.
#pragma once

#include "common/Platform.h"

struct SyncedTab;

bool SyncGoogleOffered();             // this build can sign in to Google
void SyncInit();                      // after the tabs are there
void SyncTick();                      // the main timer
void SyncWindowActivated();
void SyncStepDone(LPARAM lp);         // WM_APP_SYNC
bool SyncTakesNavigation(const std::wstring& url);       // the end of the sign-in: the page is not to go there

struct SyncDevice { std::string id; std::wstring name, about; bool phone = false; };
struct SyncStatus {
    // Places: where are the files to be? Server: its address, the login, the app password (On before: only that).
    enum Phase { Off, Places, Server, SigningIn, Choose, ShowQr, Confirm, Approve, NewCode, On } phase = Off;
    enum Place { None, Google, WebDav, Folder } place = None;
    bool busy = false, needsSignIn = false;
    std::wstring account;                    // of Google; the host; the folder
    std::wstring address, user;              // WebDav
    std::wstring text, trouble;              // text: "Updated a minute ago"; trouble: what went wrong
    std::wstring deviceName, code;           // code: the recovery code
    std::wstring otherName;                  // Confirm / Approve: the device being connected
    int number = 0;
    std::string qr;
    std::vector<SyncDevice> devices;         // the others
};
const SyncStatus& SyncNow();
bool SyncOn();

void SyncTurnOn(bool join);                  // to Places; `join`: there is a synchronization already
void SyncUseGoogle();                        // Places: opens the sign-in
void SyncUseServer();                        // Places: to Server
void SyncUseFolder(const std::wstring& path);
void SyncConnectServer(const std::wstring& address, const std::wstring& user, const std::wstring& password);
void SyncCancel();                           // back from any step before it is on
void SyncStartAnew();                        // Choose: removes what is on the drive, turns on
void SyncJoinByCode(const std::wstring& code);
void SyncShowQr();                           // Choose: to join; On: to connect another device
void SyncAnswer(bool yes);                   // Confirm
void SyncCodeSaved();                        // NewCode: done
void SyncSignInAgain();
void SyncRefresh();
void SyncRename(const std::wstring& name);
void SyncRemoveDevice(const std::string& id);
void SyncTurnOff(bool everything);
std::wstring SyncDeviceName(const std::string& start);      // of another device, by the start of its id; or empty
void SyncSwitched();                         // what to synchronize was changed

void SyncSend(const std::string& device, const std::wstring& url, const std::wstring& title);
// "Send to device" for a menu: the ids from `base` on. False when there is nobody to send to.
bool SyncAppendSendMenu(HMENU menu, UINT base, const std::wstring& url);
constexpr UINT kSyncMenuMax = 30;
bool SyncSendMenuChosen(UINT id, UINT base, const std::wstring& url, const std::wstring& title);
std::string SyncDevicesJson();               // the sidebar's panel: the devices with their tabs
extern void (*g_syncChanged)();              // the sidebar
