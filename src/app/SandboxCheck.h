// Lyra - are the engine's processes really in their sandbox?
//
// The engine starts a process without the sandbox when Windows refuses to set it up (an antivirus, a
// policy), so that pages open at all. Lyra looks at the processes themselves and says so once.
#pragma once

struct Tab;

void SandboxCheckPage(const Tab& t);       // a page committed: its process, the network and GPU ones
void SandboxWarn();                        // WM_APP_SANDBOX
