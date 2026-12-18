// Lyra - the theme schedule (Settings > Themes).
//
// Only the switch between day and night changes the theme: one chosen by hand in between stays
// until the next switch, also over a restart (the half of the day applied last is in settings.ini).
#include "ui/ThemeSchedule.h"
#include "app/Log.h"
#include "browser/CustomThemes.h"
#include "core/Settings.h"
#include "ui/Theme.h"

namespace {
constexpr wchar_t kKey[] = L"ThemeHalf";
int s_last = -1;                // the half applied last: 1 day, 2 night; -1 not read yet

bool Night() {
    if (g_prefs.themeSchedule == 1) return WindowsDarkMode();
    SYSTEMTIME t;
    GetLocalTime(&t);
    const int now = t.wHour * 60 + t.wMinute, day = g_prefs.dayFrom, night = g_prefs.nightFrom;
    if (day == night) return false;
    return day < night ? (now < day || now >= night) : (now >= night && now < day);
}

void Use(std::wstring id, bool night) {
    if (!id.empty() && id[0] != L':') {
        bool there = false;
        for (const CustomTheme& t : CustomThemes()) there = there || t.id == id;
        if (!there) id.clear();                         // deleted meanwhile: Lyra's own
    }
    if (id.empty()) id = night ? L":dark" : L":light";
    if (id[0] == L':') {
        g_prefs.themeMode = id == L":dark" ? 2 : 1;
        SaveSettings();
        CustomThemeActivate(L"");
    } else {
        CustomThemeActivate(id);
    }
}
}  // namespace

void ThemeScheduleTick() {
    if (!g_prefs.themeSchedule) return;
    if (s_last < 0) s_last = (int)GetPrivateProfileIntW(L"Browser", kKey, 0, g_settingsFile.c_str());
    const int half = Night() ? 2 : 1;
    if (half == s_last) return;
    s_last = half;
    SettingsWriteLater([file = g_settingsFile, half] { WritePrivateProfileStringW(L"Browser", kKey, half == 2 ? L"2" : L"1", file.c_str()); });
    Log("theme schedule: %s", half == 2 ? "night" : "day");
    Use(half == 2 ? g_nightTheme : g_dayTheme, half == 2);
}

void ThemeScheduleChanged() {
    if (!g_prefs.themeSchedule) return;
    const bool night = Night();
    s_last = night ? 2 : 1;
    SettingsWriteLater([file = g_settingsFile, night] { WritePrivateProfileStringW(L"Browser", kKey, night ? L"2" : L"1", file.c_str()); });
    Use(night ? g_nightTheme : g_dayTheme, night);
}
