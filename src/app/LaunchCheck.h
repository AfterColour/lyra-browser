// Lyra — can Windows start Lyra's programs and load its DLLs here? (see common/LaunchCheck.h)
#pragma once
#include "common/Platform.h"

#include <string>

// "Lyra.exe --launch-check <file> [ru]" (run by the installer after it copied the files): tries to
// start each engine program (suspended, then ended) and to map every DLL of the install the way
// Windows loads it, writes what was refused and why to <file>, and returns 0 when all of it is
// allowed, 2 when something is not. Returns -1 when the command line is something else.
int LaunchCheckRun(const wchar_t* commandLine);

// A running Lyra: if 20 s after the start the engine has no page or network process, the engine
// programs are checked and the reason shown, instead of an empty window.
void LaunchWatchStart();
void LaunchWatchTimer();
// Called for each page crash: true when one tab's crashes come so fast that page processes cannot start at all;
// the caller then shows no crash page (that would start the next process) and the check runs now.
bool LaunchWatchCrashLoop(unsigned long long tabId);
