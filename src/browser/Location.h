// Lyra: another location for sites: the coordinates, the time zone and, if wanted, the language.
#pragma once

#include "common/Platform.h"
#include "browser/GeoLocation.h"

struct Place {
    std::string zone, country, language;     // "Europe/Amsterdam", "NL", "nl-NL"
    double latitude = 0, longitude = 0;
    std::wstring title, land;                // "Amsterdam, Netherlands" in the interface language; the country
    std::string english;                     // the country in English
};

const std::vector<Place>& Places();          // resources\places.json, sorted by title
int PlaceIndex(const std::string& zone);     // -1: not in the list

void LocationInit();                         // after g_context exists
void LocationApply();                        // the settings changed: running pages follow at once
const Place* LocationShown();                // what sites see instead of the real place, or null
bool LocationOverride(GeoFix& fix);          // any thread: false while sites get the real position
bool LocationParse(const std::wstring& text, double& latitude, double& longitude);   // "52.37, 4.9"

// Lyra's own pages show the time of this computer whatever sites see; for a page with its own
// script controller (the sidebar).
std::string LocationOwnPagesScript();
