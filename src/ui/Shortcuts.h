// Lyra — сочетания клавиш: какая клавиша какую команду выполняет, свои сочетания пользователя.
#pragma once

#include "common/Platform.h"

// The commands are the palette's (ui/CommandPalette.h, Commands()), found by their ids; here are their
// keys. What the user changed is kept in shortcuts.tsv: an id and its keys, or no keys at all.
struct ShortcutGroup { const wchar_t *en, *ru; std::vector<const char*> ids; };
const std::vector<ShortcutGroup>& ShortcutGroups();      // Settings > Keyboard, in order

bool ShortcutsKnow(bool ctrl, bool alt, bool shift, WPARAM key);    // ShortcutsRun would do something
bool ShortcutsRun(bool ctrl, bool alt, bool shift, WPARAM key);
std::wstring ShortcutText(const char* id);               // "Ctrl+Shift+N", "Ctrl+R  /  F5"; empty: none
std::wstring Keyed(const char* id, const wchar_t* label);      // a menu label: the keys after its tab are the real ones
std::wstring KeyedDesc(const char* id, const wchar_t* text);   // "... Ctrl+Shift+B" at the end of a sentence: the same
bool ShortcutChanged(const char* id);
bool ShortcutsAnyChanged();

// Settings > Keyboard: the next keys pressed in the settings window become the command's.
enum class ShortcutState { Idle, Recording, Taken };     // Taken: another command has these keys, asks first
ShortcutState ShortcutRecording(const char* id, std::wstring* message);
void ShortcutRecord(const std::string& id);              // "" stops
void ShortcutTake();                                     // Taken: yes, take them away from the other command
void ShortcutReset(const std::string& id);               // "" resets all
bool ShortcutsCapture(const MSG& m);                     // main loop: true - the message was a key being recorded
