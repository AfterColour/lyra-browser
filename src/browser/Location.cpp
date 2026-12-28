// Lyra — другое местоположение для сайтов: координаты, часовой пояс и, по желанию, язык.
#include "browser/Location.h"
#include "app/Log.h"
#include "browser/AdBlock.h"
#include "browser/Permissions.h"
#include "browser/TabManager.h"
#include "browser/Vpn.h"
#include "browser/WebContext.h"
#include "core/Json.h"
#include "core/Localization.h"
#include "core/Settings.h"
#include "core/StringUtils.h"
#include "core/Url.h"
#include "ui/Sidebar.h"

#include <WebKit/WKContextPrivate.h>
#include <fstream>
#include <mutex>
#include <sstream>

namespace {

std::mutex s_lock;
bool s_on = false;                           // under s_lock, with the two below
double s_latitude = 0, s_longitude = 0;

std::string s_zoneNow, s_languageNow;        // what the engine was told last

// The date functions Lyra's pages use, in the time zone of this computer: the engine gives every
// page the zone chosen for sites. An empty zone leaves everything as it is.
const char kOwnPages[] = R"JS((function () {
  if (location.protocol !== 'file:' || !/\/(start|welcome|history|bookmarks|downloads|sidebar)\.html$/.test(location.pathname)) return;
  var zone = '%ZONE%', format = null, P = Date.prototype;
  Object.defineProperty(window, 'lyraZone', { value: function (z) { zone = z; format = null; } });
  function local(t) {
    if (!format) format = new Intl.DateTimeFormat('en-US', { timeZone: zone, hourCycle: 'h23', year: 'numeric', month: 'numeric',
      day: 'numeric', hour: 'numeric', minute: 'numeric', second: 'numeric' });
    var o = {};
    format.formatToParts(t).forEach(function (p) { o[p.type] = +p.value; });
    return Date.UTC(o.year, o.month - 1, o.day, o.hour, o.minute, o.second) + ((t % 1000) + 1000) % 1000;
  }
  ['FullYear', 'Month', 'Date', 'Day', 'Hours', 'Minutes', 'Seconds'].forEach(function (n) {
    var own = P['get' + n];
    P['get' + n] = function () { var t = +this; return zone && t === t ? new Date(local(t))['getUTC' + n]() : own.call(this); };
  });
  var setHours = P.setHours;
  P.setHours = function () {
    var t = +this;
    if (!zone || t !== t) return setHours.apply(this, arguments);
    var x = new Date(local(t));
    x.setUTCHours.apply(x, arguments);
    var r = t + (+x - local(t));
    r += +x - local(r);
    return this.setTime(r);
  };
  ['toLocaleString', 'toLocaleDateString', 'toLocaleTimeString'].forEach(function (n) {
    var own = P[n];
    P[n] = function (l, o) { return zone ? own.call(this, l, Object.assign({ timeZone: zone }, o)) : own.call(this, l, o); };
  });
})();)JS";

std::string PlacesFile() {
    std::wstring path = StartPagePath();                 // <Lyra>\resources\start.html
    path.resize(path.find_last_of(L'\\') + 1);
    std::ifstream f(path + L"places.json", std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

void SetZone(const std::string& zone) {
    if (zone == s_zoneNow) return;
    s_zoneNow = zone;
    WKStringRef z = WKStringCreateWithUTF8CString(zone.c_str());
    WKContextSetTimeZoneOverride(g_context, z);
    WKRelease(z);
    AdBlockSetUserScript("own-time", LocationOwnPagesScript(), true);
    const std::string js = "window.lyraZone && lyraZone('" + (zone.empty() ? std::string() : SystemTimeZone()) + "')";
    WKStringRef s = WKStringCreateWithUTF8CString(js.c_str());
    for (Tab* t : AllTabs())
        if (t->page && IsInternalPageUrl(t->url)) WKPageEvaluateJavaScriptInMainFrame(t->page, s, nullptr, nullptr);
    WKRelease(s);
    SidebarRunInPages(js);
}

void SetLanguage(const std::string& language) {
    if (language == s_languageNow) return;
    s_languageNow = language;
    WKMutableArrayRef list = WKMutableArrayCreate();
    if (!language.empty()) {
        WKStringRef l = WKStringCreateWithUTF8CString(language.c_str());
        WKArrayAppendItem(list, l);
        WKRelease(l);
    }
    WKContextSetOverrideLanguages(g_context, list);
    WKRelease(list);
}

} // namespace

const std::vector<Place>& Places() {
    static std::vector<Place> list;
    static std::string made;                             // for this interface language
    const std::string ui = UiLangCode();
    if (made == ui) return list;
    made = ui;
    list.clear();
    JsonValue root;
    std::string error;
    if (!JsonParse(PlacesFile(), root, &error)) { Log("location: places.json: %s", error.c_str()); return list; }
    const JsonValue *languages = root.get("languages"), *countries = root.get("countries"), *places = root.get("places");
    if (!languages || !countries || !places) return list;
    size_t at = 0;
    for (size_t i = 0; i < languages->items.size(); ++i) if (languages->items[i].s == ui) at = i;
    for (const JsonValue& v : places->items) {
        const JsonValue *names = v.get("n"), *country = countries->get(v.str("c")), *a = v.get("a"), *o = v.get("o");
        if (!names || names->items.size() <= at || !country || country->items.size() <= at || !a || !o) continue;
        Place p;
        p.zone = v.str("z");
        p.country = v.str("c");
        p.language = v.str("l");
        p.latitude = a->n;
        p.longitude = o->n;
        const std::string &city = names->items[at].s, &land = country->items[at].s;
        p.land = ToWide(land);
        p.english = country->items[0].s;
        p.title = ToWide(city == land ? city : city + ", " + land);
        list.push_back(std::move(p));
    }
    std::sort(list.begin(), list.end(), [](const Place& x, const Place& y) {
        return CompareStringEx(UiLocaleName(), LINGUISTIC_IGNORECASE, x.title.c_str(), -1, y.title.c_str(), -1, nullptr, nullptr, 0) == CSTR_LESS_THAN;
    });
    return list;
}

int PlaceIndex(const std::string& zone) {
    const auto& all = Places();
    for (size_t i = 0; i < all.size(); ++i) if (all[i].zone == zone) return (int)i;
    return -1;
}

const Place* LocationShown() {
    if (!g_prefs.otherPlace) return VpnPlace();
    const int i = PlaceIndex(g_prefs.placeZone);
    return i < 0 ? nullptr : &Places()[(size_t)i];
}

bool LocationParse(const std::wstring& text, double& latitude, double& longitude) {
    wchar_t* end = nullptr;
    const double a = wcstod(text.c_str(), &end);
    if (end == text.c_str()) return false;
    while (*end == L' ' || *end == L',' || *end == L';') ++end;
    const wchar_t* second = end;
    const double o = wcstod(second, &end);
    if (end == second) return false;
    while (*end == L' ') ++end;
    if (*end || !(a >= -90 && a <= 90) || !(o >= -180 && o <= 180)) return false;
    latitude = a;
    longitude = o;
    return true;
}

std::string LocationOwnPagesScript() {
    std::string s = kOwnPages;
    s.replace(s.find("%ZONE%"), 6, s_zoneNow.empty() ? std::string() : SystemTimeZone());
    return s;
}

void LocationApply() {
    if (!g_context) return;
    const Place* p = LocationShown();
    {
        std::lock_guard<std::mutex> hold(s_lock);
        s_on = p != nullptr;
        if (p) {
            s_latitude = p->latitude;
            s_longitude = p->longitude;
            if (g_prefs.otherPlace) LocationParse(g_prefs.placeCoords, s_latitude, s_longitude);
        }
    }
    SetZone(p ? p->zone : std::string());
    SetLanguage(p && g_prefs.placeLanguage ? p->language : std::string());
    PermissionsLocationChanged();
    Log("location: %s", p ? p->zone.c_str() : "real");
}

void LocationInit() {
    AdBlockSetUserScript("own-time", LocationOwnPagesScript(), true);
    if (LocationShown()) LocationApply();
}

bool LocationOverride(GeoFix& fix) {
    std::lock_guard<std::mutex> hold(s_lock);
    if (!s_on) return false;
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER t;
    t.LowPart = ft.dwLowDateTime;
    t.HighPart = ft.dwHighDateTime;
    fix.latitude = s_latitude;
    fix.longitude = s_longitude;
    fix.accuracy = 40;                                   // metres, as Windows gives with Wi-Fi around
    fix.timestamp = (double)(t.QuadPart - 116444736000000000ULL) / 1e7;   // seconds since 1970
    fix.ok = true;
    return true;
}
