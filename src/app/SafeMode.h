// Lyra - safe mode and the guard against crashes at every start.
//
// Safe mode: extensions stay off for the session (their settings are kept). It starts with
// "--safe-mode", when Shift is held while Lyra starts (it asks first), from Settings >
// Extensions, and Lyra offers it itself after two starts in a row that crashed within 30 s.
//
// An extension added or turned on less than a minute before Lyra crashed is turned off at the
// next start, with a message that says so: one broken extension no longer keeps Lyra from starting.
#pragma once

#include "common/Platform.h"
#include <string>

extern bool g_safeMode;

// Takes "--safe-mode" and "--after=<pid>" (wait for that Lyra to close) out of the command line.
// Before the check for a running Lyra.
void SafeModeTakeArgs(std::wstring& cmdLine);

// After the settings are read (the questions are in the interface language), before extensions load.
void SafeModeStart();

// The start went fine (30 s later), or Lyra closes normally: the crash counter goes back to 0.
void SafeModeStartedFine();

// An extension was added, updated or turned on: it is the suspect for a minute.
void SafeModeExtensionChanged(const std::wstring& id, const std::wstring& name);

// From the crash handler: notes the suspect extension, if any, for the next start.
void SafeModeOnCrash();

// Closes this Lyra and starts it again in safe mode (or normally: safe = false).
void SafeModeRestart(bool safe);
