// Lyra — свой вид сайта: цвета, шрифт, размер текста и CSS, запоминаются для каждого сайта.
#pragma once

#include "common/Platform.h"

struct Tab;

// Colours: every colour of the page (backgrounds, text, borders, gradients, inline SVG) is moved to
// where it stands between the chosen background and text colour, with its hue kept; pictures and
// video are left alone. Font: text only, icon fonts and code keep theirs. Size: WebKit's text zoom.
// CSS: the user's own rules, added last. Kept in site-look.tsv (private tabs' changes in memory only).
struct SiteLook {
    int colors = 0;                      // 0 the site's own, 1 sepia, 2 grey, 3 dark, 4 `own`
    COLORREF own[3] = { RGB(242, 239, 230), RGB(43, 42, 39), RGB(160, 58, 143) };   // background, text, links
    int font = 0;                        // 0 the site's own, 1 sans, 2 serif, 3 mono
    int size = 100;                      // text size, percent
    std::wstring css;
    bool Plain() const { return !colors && !font && size == 100 && css.empty(); }
};

constexpr int kLookSizeMin = 80, kLookSizeMax = 160, kLookSizeStep = 5;

void SiteLookInit();                                 // after AdBlockInit, before DarkPagesInit
bool SiteLookCan(const Tab& t);                      // an http(s) page
SiteLook SiteLookGet(const Tab& t);
bool SiteLookIsCustom(const Tab& t);                 // its site has a look of its own (the badge shows)
bool SiteLookHasColors(const Tab& t);                // ... with colours: the dark theme stays out of the way
void SiteLookSet(Tab& t, const SiteLook& look);      // open pages follow at once; saved a moment later
void SiteLookFlush();                                // ... or now
void SiteLookHold(Tab& t, bool original);            // the open page as the site made it, while held
void SiteLookCommitted(Tab& t);                      // a page committed: text size, private tabs' look
const COLORREF* SiteLookPalette(const SiteLook& look);   // background, text, links; null: the site's own
const wchar_t* SiteLookFontName(int font);           // for drawing the choices
std::vector<std::wstring> SiteLookColoredSites();
