// Lyra — профили в интерфейсе: подменю «Профили», новый профиль, действия с профилем.
#pragma once

#include "common/Platform.h"

#include <string>

// The "Profiles" submenu of the main menu: commands base .. base + 99.
void ProfilesMenuAppend(HMENU menu, UINT base);
bool ProfilesMenuCommand(int cmd, UINT base);       // true if it was one of them
void ProfileAddAsk();                               // asks a name, makes the profile, opens its window
void ProfileActionsMenu(const std::wstring& id);    // open / shortcut / delete (Settings > Profiles)
void OpenProfilesSettings();
void SettingsSetProfilesPage(int index);           // ui/settings/SettingsPages: where the page is
// Names or colours changed (here or in another profile's window): title, taskbar badge, Settings.
void ProfilesChangedHere();
void ProfilesTellOthers();                          // the other Lyra windows refresh theirs
UINT ProfilesChangedMessage();
