// Lyra - the theme schedule (Settings > Themes): one theme for the day and one for the night, by
// the clock or together with Windows.
#pragma once

#include "common/Platform.h"

void ThemeScheduleTick();               // main window: now and then, and when Windows' colours change
void ThemeScheduleChanged();            // Settings: applies at once
