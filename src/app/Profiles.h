// Lyra — профили: отдельные наборы данных (cookies, история, закладки, пароли, расширения, настройки).
//
// Each profile is a Lyra process of its own with its own window and data folder:
//   the main profile   %LOCALAPPDATA%\Lyra               (where Lyra always kept its data)
//   other profiles     %LOCALAPPDATA%\Lyra\Profiles\<id>
// Lyra.exe --profile=<id> starts (or brings forward) that profile. The list, names and colours are
// in %LOCALAPPDATA%\Lyra\profiles.ini. Updates, crash dumps and the GStreamer plugin cache belong to
// the installed program, not to a profile: they stay in %LOCALAPPDATA%\Lyra (g_appDir).
#pragma once

#include "common/Platform.h"

#include <string>
#include <vector>

struct Profile {
    std::wstring id;          // "" = the main profile
    std::wstring name;
    int color = 1;            // index into kAccents (1..kAccentCount-1)
};

extern std::wstring g_appDir;       // %LOCALAPPDATA%\Lyra: shared by every profile
extern std::wstring g_profileId;    // the profile this process runs ("" = main)

// Takes "--profile=<id>" out of the command line; returns false if the id is not a valid one.
bool ProfileTakeArg(std::wstring& cmdLine, std::wstring& id);
bool ProfileExists(const std::wstring& id);
std::wstring ProfileDir(const std::wstring& id);

std::vector<Profile> ProfilesList();          // the main profile first, then the others as made
size_t ProfilesCount();
Profile ProfileCurrent();
Profile ProfileGet(const std::wstring& id);
std::wstring ProfileCreate(const std::wstring& name);   // returns the new id ("" on failure)
void ProfileRename(const std::wstring& id, const std::wstring& name);
void ProfileSetColor(const std::wstring& id, int color);
// Deletes a profile that is not open, with all its data. The main profile cannot be deleted.
bool ProfileDelete(const std::wstring& id);
Color ProfileColor(const Profile& p);

// ---- windows ----------------------------------------------------------------------------------
// Marks the window as this profile's (a window property other Lyra processes read) and gives it
// the profile's own taskbar button: an AppUserModelID per profile, with a relaunch command so a
// pinned button starts that profile.
void ProfileSetupWindow(HWND hwnd);
void ProfileTaskbarButtonCreated(HWND hwnd);   // the taskbar's TaskbarButtonCreated: the badge
UINT ProfileTaskbarCreatedMessage();
extern const wchar_t* g_lyraWindowClass;      // the class of Lyra's main windows (set by main.cpp)
// The Lyra window of a profile, or nullptr.
HWND ProfileFindWindow(const std::wstring& id);
// The Lyra window used last (topmost), of any profile, or nullptr.
HWND ProfileFindTopWindow();
std::wstring ProfileOfWindow(HWND hwnd);
int OtherLyraWindows();                         // windows of other profiles that are open now
std::vector<std::wstring> OpenProfiles();       // the ids of every profile with an open window
// Brings the profile's window forward, or starts Lyra with it (`extraArgs`: more arguments).
void ProfileOpen(const std::wstring& id, const std::wstring& extraArgs = L"");
// A desktop shortcut that starts the profile.
bool ProfileCreateShortcut(const std::wstring& id);
// The window title's suffix: " (name)" in profiles other than the main one when there are several.
std::wstring ProfileTitleSuffix();
void ProfilesTestHook();                      // LYRA_TEST_PROFILES (tests)
