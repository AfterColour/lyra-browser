// Lyra — инструмент разработчика: замеры на странице (LYRA_PROBE=<файл .js>), результат в tabs.log.
#pragma once

#include "common/Platform.h"

struct Tab;

// With the environment variable LYRA_PROBE set to a JavaScript file, that file runs as an async
// function body in every web page that finishes loading; whatever it returns (it may await) is
// written to tabs.log as "probe: ...". Nothing happens without the variable.
void DevProbePageCommitted(Tab& t);
void DevProbePageLoaded(Tab& t);
// LYRA_PROBE_SETTINGS=<file .js>: the same for the settings window's page, once it has its data
// ("probe tab#0" in tabs.log).
void DevProbeSettingsReady(WKPageRef page);
// LYRA_PROCS=<seconds> (developer): pages, their processes and memory in tabs.log.
void DevProcessesStart();
