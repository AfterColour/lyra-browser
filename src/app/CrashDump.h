// Lyra — минидампы: что сохраняется, когда падает Lyra или процесс движка.
#pragma once

#include "common/Platform.h"

#include <string>

// When Lyra or one of the engine's processes crashes, Lyra.exe --crash-dump (a process of its own:
// the crashed one cannot be trusted to write anything) saves two files in %LOCALAPPDATA%\Lyra\Crashes:
// a minidump with the stacks but without the data on them (MiniDumpFilterMemory), and a text file
// with the crash and the stack as module+offset. Nothing is sent; "Report a problem" puts the text
// files into its report.

// The engine starts the helper for its processes (WEBKIT_CRASH_* in the environment; see
// ProcessLauncherWin.cpp); also keeps the folder small. Before the WebKit context is created.
void CrashDumpInit();
// Lyra.exe --crash-dump <process> <thread id> <exception pointers> <dump file> <text file> <name>
// (handles and an address as decimal numbers). Returns true if the command line was this.
bool CrashDumpRun(const wchar_t* commandLine);
// From Lyra's own unhandled exception filter.
void CrashDumpSelf(EXCEPTION_POINTERS* ep);
// The newest crashes' text, for the problem report; empty if there were none.
std::wstring CrashDumpSummary();
