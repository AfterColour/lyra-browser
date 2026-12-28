// Lyra — свой вид сайта: цвета, шрифт, размер текста и CSS, запоминаются для каждого сайта.
//
// site-look.tsv (UTF-8): "<site>\t<colors>\t<background>,<text>,<links>\t<font>\t<size>\t<css>",
// the CSS with backslash, line end and tab escaped.
#include "browser/SiteLook.h"
#include "app/Log.h"
#include "browser/AdBlock.h"
#include "browser/DarkPages.h"
#include "browser/SiteLookScript.h"
#include "browser/Tab.h"
#include "browser/TabManager.h"
#include "core/Settings.h"
#include "core/StringUtils.h"
#include "core/Url.h"
#include "ui/Chrome.h"
#include "ui/MainWindow.h"

#include <fstream>
#include <map>

namespace {

// Lower-case host without "www." (as page cleanup and the dark theme for sites).
std::wstring SiteKey(const std::wstring& url) {
    std::wstring host = HostOf(url);
    if (host.empty()) return host;
    CharLowerBuffW(&host[0], (DWORD)host.size());
    if (host.compare(0, 4, L"www.") == 0) host.erase(0, 4);
    return host;
}

std::map<std::wstring, SiteLook> s_saved;     // site-look.tsv
std::map<std::wstring, SiteLook> s_private;   // changed in private tabs (this session only)
bool s_dirty = false;
UINT_PTR s_saveTimer = 0;

const COLORREF kPalettes[3][3] = {
    { RGB(246, 236, 217), RGB(74, 58, 40), RGB(151, 80, 26) },       // sepia
    { RGB(58, 59, 64), RGB(220, 220, 224), RGB(156, 194, 245) },     // grey
    { RGB(20, 20, 22), RGB(216, 216, 220), RGB(138, 180, 248) },     // dark
};

std::wstring File() { return g_settingsDir + L"\\site-look.tsv"; }

std::string Hex(COLORREF c) {
    char b[8];
    sprintf_s(b, "#%02x%02x%02x", GetRValue(c), GetGValue(c), GetBValue(c));
    return b;
}

void FromHex(const std::string& s, COLORREF* c) {
    unsigned v = 0;
    if (s.size() == 7 && s[0] == '#' && sscanf_s(s.c_str() + 1, "%06x", &v) == 1) *c = RGB(v >> 16, (v >> 8) & 255, v & 255);
}

std::string Escape(const std::string& s) {
    std::string out;
    for (char c : s) {
        if (c == '\\') out += "\\\\";
        else if (c == '\n') out += "\\n";
        else if (c == '\t') out += "\\t";
        else if (c != '\r') out += c;
    }
    return out;
}

std::string Unescape(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '\\' || i + 1 >= s.size()) { out += s[i]; continue; }
        const char c = s[++i];
        out += c == 'n' ? '\n' : c == 't' ? '\t' : c;
    }
    return out;
}

std::vector<std::string> Split(const std::string& s, char sep) {
    std::vector<std::string> out(1);
    for (char c : s) if (c == sep) out.emplace_back(); else out.back() += c;
    return out;
}

void Load() {
    std::ifstream f(File(), std::ios::binary);
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const auto p = Split(line, '\t');
        if (p.size() < 6 || p[0].empty()) continue;
        SiteLook k;
        k.colors = std::clamp(atoi(p[1].c_str()), 0, 4);
        const auto c = Split(p[2], ',');
        for (size_t i = 0; i < 3 && i < c.size(); ++i) FromHex(c[i], &k.own[i]);
        k.font = std::clamp(atoi(p[3].c_str()), 0, 3);
        k.size = std::clamp(atoi(p[4].c_str()), kLookSizeMin, kLookSizeMax);
        k.css = ToWide(Unescape(p[5]));
        if (!k.Plain()) s_saved[ToWide(p[0])] = k;
    }
}

void Save() {
    CreateDirectoryW(g_settingsDir.c_str(), nullptr);
    const std::wstring path = File(), tmp = path + L".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return;
        for (auto& [site, k] : s_saved)
            f << ToUtf8(site) << '\t' << k.colors << '\t' << Hex(k.own[0]) << ',' << Hex(k.own[1]) << ',' << Hex(k.own[2])
              << '\t' << k.font << '\t' << k.size << '\t' << Escape(ToUtf8(k.css)) << '\n';
    }
    MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
}

// What the page's script takes: colours as rgb(), so that it reads them like computed ones.
std::string Json(const SiteLook& k) {
    static const wchar_t* const kFonts[4] = {
        L"", L"\"Segoe UI Variable Text\", \"Segoe UI\", sans-serif", L"Cambria, Georgia, serif", L"\"Cascadia Mono\", Consolas, monospace",
    };
    if (!k.colors && !k.font && k.css.empty()) return "null";
    std::string s = "{\"c\":";
    if (const COLORREF* c = SiteLookPalette(k)) {
        for (int i = 0; i < 3; ++i) {
            char b[40];
            sprintf_s(b, "%s\"rgb(%d, %d, %d)\"", i ? "," : "[", GetRValue(c[i]), GetGValue(c[i]), GetBValue(c[i]));
            s += b;
        }
        s += "]";
    } else s += "null";
    return s + ",\"f\":" + ToUtf8(JsString(kFonts[k.font])) + ",\"s\":" + ToUtf8(JsString(k.css)) + "}";
}

void ApplyStartScript() {
    std::string rules = "{";
    for (auto& [site, k] : s_saved) {
        const std::string j = Json(k);
        if (j == "null") continue;
        if (rules.size() > 1) rules += ",";
        rules += ToUtf8(JsString(site)) + ":" + j;
    }
    rules += "}";
    std::string js = std::string(kLookScript1) + kLookScript2 + kLookScript3;
    js.replace(js.rfind("%RULES%"), 7, rules);
    AdBlockSetUserScript("sitelook", js, true);
}

void Evaluate(const Tab& t, const std::string& js) {
    WKStringRef s = WKStringCreateWithUTF8CString(js.c_str());
    WKPageEvaluateJavaScriptInMainFrame(t.page, s, nullptr, [](WKTypeRef, WKErrorRef error, void*) {
        if (error) Log("site look: the page's script failed");
    });
    WKRelease(s);
}

void ApplySize(const Tab& t, const SiteLook& k) {
    const double z = k.size / 100.0;
    if (std::fabs(WKPageGetTextZoomFactor(t.page) - z) >= 0.001) WKPageSetTextZoomFactor(t.page, z);
}

void UpdatePage(const Tab& t) {
    if (!t.page || t.lazyPending || !SiteLookCan(t)) return;
    const SiteLook k = SiteLookGet(t);
    ApplySize(t, k);
    Evaluate(t, "window.__lyraLook && window.__lyraLook(" + Json(k) + ")");
}

const SiteLook* Find(const Tab& t) {
    if ((s_saved.empty() && s_private.empty()) || !SiteLookCan(t)) return nullptr;
    const std::wstring site = SiteKey(t.url);
    if (t.privateTab)
        if (auto it = s_private.find(site); it != s_private.end()) return &it->second;
    auto it = s_saved.find(site);
    return it == s_saved.end() ? nullptr : &it->second;
}

}  // namespace

void SiteLookInit() {
    Load();
    ApplyStartScript();
    Log("site look: %zu sites", s_saved.size());
}

bool SiteLookCan(const Tab& t) {
    return t.url.compare(0, 7, L"http://") == 0 || t.url.compare(0, 8, L"https://") == 0;
}

SiteLook SiteLookGet(const Tab& t) {
    const SiteLook* k = Find(t);
    return k ? *k : SiteLook();
}

bool SiteLookIsCustom(const Tab& t) { const SiteLook* k = Find(t); return k && !k->Plain(); }
bool SiteLookHasColors(const Tab& t) { const SiteLook* k = Find(t); return k && k->colors; }

void SiteLookSet(Tab& t, const SiteLook& look) {
    const std::wstring site = SiteKey(t.url);
    if (site.empty() || !SiteLookCan(t)) return;
    const bool colored = SiteLookHasColors(t);
    if (t.privateTab) s_private[site] = look;      // (a plain one too: the saved look is off here)
    else if (look.Plain()) s_saved.erase(site);
    else s_saved[site] = look;
    for (Tab* o : AllTabs())
        if (o->privateTab == t.privateTab && SiteKey(o->url) == site) UpdatePage(*o);
    if (!t.privateTab) {
        s_dirty = true;
        if (s_saveTimer) KillTimer(nullptr, s_saveTimer);
        s_saveTimer = SetTimer(nullptr, 0, 500, [](HWND, UINT, UINT_PTR, DWORD) { SiteLookFlush(); });
    }
    if (colored != SiteLookHasColors(t)) DarkPagesRefresh();
    InvalidateChromeAll();
}

void SiteLookFlush() {
    if (s_saveTimer) { KillTimer(nullptr, s_saveTimer); s_saveTimer = 0; }
    if (!s_dirty) return;
    s_dirty = false;
    Save();
    ApplyStartScript();
    Log("site look: saved, %zu sites", s_saved.size());
}

void SiteLookHold(Tab& t, bool original) {
    if (!t.page) return;
    ApplySize(t, original ? SiteLook() : SiteLookGet(t));
    Evaluate(t, std::string("window.__lyraLook && window.__lyraLook(null, ") + (original ? "true)" : "false)"));
}

void SiteLookCommitted(Tab& t) {
    if (!t.page) return;
    ApplySize(t, SiteLookGet(t));
    if (t.privateTab && s_private.count(SiteKey(t.url))) UpdatePage(t);
}

const COLORREF* SiteLookPalette(const SiteLook& k) {
    return k.colors == 4 ? k.own : k.colors ? kPalettes[k.colors - 1] : nullptr;
}

const wchar_t* SiteLookFontName(int font) {
    return font == 2 ? L"Cambria" : font == 3 ? L"Consolas" : L"Segoe UI";
}

std::vector<std::wstring> SiteLookColoredSites() {
    std::vector<std::wstring> out;
    for (auto& [site, k] : s_saved) if (k.colors) out.push_back(site);
    return out;
}
