// Lyra — тёмная тема для любого сайта: светлые страницы без своей тёмной темы затемняются.
//
// dark-sites.tsv (UTF-8): one "<site>\t1" (always dark) or "<site>\t0" (never) line per site
// whose choice differs from Settings > Appearance > Dark theme for sites.
#include "browser/DarkPages.h"
#include "app/Log.h"
#include "browser/AdBlock.h"
#include "browser/SiteLook.h"
#include "browser/Tab.h"
#include "browser/TabManager.h"
#include "core/Localization.h"
#include "core/Settings.h"
#include "core/StringUtils.h"
#include "core/Url.h"
#include "ui/Screenshot.h"
#include "ui/Theme.h"

#include <fstream>
#include <map>

namespace {

// Lower-case host without "www." (as page cleanup and ad blocking's per-site switch).
std::wstring SiteKey(const std::wstring& url) {
    std::wstring host = HostOf(url);
    if (host.empty()) return host;
    CharLowerBuffW(&host[0], (DWORD)host.size());
    if (host.compare(0, 4, L"www.") == 0) host.erase(0, 4);
    return host;
}

std::map<std::wstring, bool> s_saved;     // dark-sites.tsv
std::map<std::wstring, bool> s_private;   // switched in private tabs (this session only)
bool s_ready = false;

// Every page, main frame, document start. The filter on <html> covers its frames too, so frames
// need no script of their own. window.__lyraDark(on) switches it later and answers "on", "off"
// or "native" (wanted, but the page is dark already).
const char kStartScript[] = R"JS((function (C) {
  if (window.__lyraDark || (location.protocol !== 'http:' && location.protocol !== 'https:')) return;
  var h = location.host.toLowerCase();
  if (h.indexOf('www.') === 0) h = h.slice(4);
  var want = Object.prototype.hasOwnProperty.call(C.sites, h) ? !!C.sites[h] : !!C.all;
  var KEEP = 'data-lyra-dark-keep', ICON = 'data-lyra-dark-icon';
  // The root gets invert(a) and a half turn of hue: text and backgrounds swap, colours keep their
  // hue. invert(a) is contrast(1 - 2a), so media get its inverse first, which restores them
  // exactly (apart from the darkest and lightest few percent).
  var back = 'filter:hue-rotate(180deg) invert(1) contrast(1.25)!important';
  var media = 'img:not([' + ICON + ']),video,canvas,embed,object,[' + KEEP + '],' +
    'iframe[src*="youtube"],iframe[src*="youtu.be"],iframe[src*="vimeo"],iframe[src*="player"],' +
    'iframe[src*="/maps"],iframe[src*="video"]';
  var css = '@media screen{html{filter:invert(.9) hue-rotate(180deg)!important}' +
    media + '{' + back + '}' +
    '[' + KEEP + '] img,[' + KEEP + '] video,[' + KEEP + '] canvas,[' + KEEP + '] [' + KEEP + ']{filter:none!important}}';
  var style = null, active = false, native = false, bg = '';

  function put(withBg) {
    if (!style) { style = document.createElement('style'); style.id = '__lyra_dark'; }
    // (zero specificity: a page's own html background still wins)
    style.textContent = css + (withBg && bg ? '@media screen{:where(html){background-color:' + bg + '}}' : '');
    if (!style.isConnected) {
      var p = document.head || document.documentElement;
      p.insertBefore(style, p.firstChild);
    }
  }
  function drop() { if (style && style.isConnected) style.remove(); }

  var probe = null;
  function lum(c) {
    if (!c) return -1;
    if (c.indexOf('rgb') !== 0) {             // oklch(), color(): let a canvas turn it into rgb
      try {
        probe = probe || document.createElement('canvas').getContext('2d');
        probe.clearRect(0, 0, 1, 1); probe.fillStyle = '#0000'; probe.fillStyle = c; probe.fillRect(0, 0, 1, 1);
        var d = probe.getImageData(0, 0, 1, 1).data;
        c = 'rgba(' + d[0] + ',' + d[1] + ',' + d[2] + ',' + d[3] / 255 + ')';
      } catch (e) { return -1; }
    }
    var m = c.match(/[\d.]+/g);
    if (!m || m.length < 3 || (m.length > 3 && +m[3] < 0.5)) return -1;   // (see-through)
    return (0.2126 * m[0] + 0.7152 * m[1] + 0.0722 * m[2]) / 255;
  }
  function bgOf(el) {
    for (; el && el.nodeType === 1; el = el.parentElement) {
      var l = lum(getComputedStyle(el).backgroundColor);
      if (l >= 0) return l;
    }
    return -1;
  }
  // The page's color scheme: the root's own, or the one its meta tag names (a text file, as the
  // engine builds it, has nothing else).
  function scheme(root) {
    var s = getComputedStyle(root).colorScheme || 'normal';
    if (s !== 'normal') return s;
    var m = document.querySelector('meta[name="color-scheme" i]');
    return (m && m.content || '').toLowerCase();
  }
  // Is the page dark by itself? Measured without Lyra's own background rule.
  function measure() {
    if (style && style.isConnected) put(false);
    var root = document.documentElement, body = document.body;
    var rootBg = getComputedStyle(root).backgroundColor, bodyBg = body ? getComputedStyle(body).backgroundColor : '';
    var l = lum(rootBg);
    if (l < 0) l = lum(bodyBg);
    if (l < 0)                                // the canvas: dark when the page takes the dark scheme
      l = /dark/.test(scheme(root)) && matchMedia('(prefers-color-scheme: dark)').matches ? 0 : 1;
    // What fills the window can differ from html and body (an app's own panels): five points vote.
    var dark = 0, pts = [[.5, .5], [.5, .25], [.5, .75], [.25, .5], [.75, .5]];
    for (var i = 0; i < pts.length; i++) {
      var e = document.elementFromPoint(innerWidth * pts[i][0], innerHeight * pts[i][1]);
      var v = e ? bgOf(e) : -1;
      if ((v >= 0 ? v : l) < 0.4) dark++;
    }
    native = dark >= 3;
    // The canvas is painted outside the filter: html needs a colour of its own to be turned dark.
    bg = lum(rootBg) >= 0 ? '' : lum(bodyBg) >= 0 ? bodyBg : '#fff';
  }
  function check() {
    if (!want || document.fullscreenElement || document.webkitFullscreenElement) { drop(); active = false; return; }
    if (!document.body) return;
    measure();
    active = !native;
    if (active) put(true); else drop();
  }

  // Pictures painted as backgrounds (large ones: small ones are icons and stay with the page), and
  // small or SVG images (icons, which read better turned with the page).
  function mark(el) {
    var tag = el.tagName;
    if (tag === 'IMG') {
      var w = el.width, ht = el.height;
      if ((w && ht && w <= 24 && ht <= 24) || /\.svg(\?|#|$)/i.test(el.currentSrc || el.src || '')) el.setAttribute(ICON, '');
      else if (el.hasAttribute(ICON)) el.removeAttribute(ICON);
      return;
    }
    if (tag === 'SCRIPT' || tag === 'STYLE' || tag === 'LINK' || tag === 'META' || el.hasAttribute(KEEP)) return;
    var b = getComputedStyle(el).backgroundImage;
    if (b && b.indexOf('url(') >= 0) {
      var r = el.getBoundingClientRect();
      if (r.width > 40 && r.height > 40) el.setAttribute(KEEP, '');
    }
  }
  function scan(root) {
    if (!active || !root) return;
    if (root.nodeType === 1) mark(root);
    var list = root.querySelectorAll ? root.querySelectorAll('*') : [];
    for (var i = 0, n = Math.min(list.length, 4000); i < n; i++) mark(list[i]);
  }
  var added = [], addTimer = 0, recheckTimer = 0;
  function recheck() { clearTimeout(recheckTimer); recheckTimer = setTimeout(function () { check(); scan(document); }, 120); }
  new MutationObserver(function (records) {
    for (var i = 0; i < records.length; i++) {
      var r = records[i];
      if (r.type === 'attributes') { recheck(); continue; }      // a theme switch on html or body
      for (var k = 0; k < r.addedNodes.length; k++) if (r.addedNodes[k].nodeType === 1) added.push(r.addedNodes[k]);
    }
    if (added.length && !addTimer) addTimer = setTimeout(function () {
      var list = added; added = []; addTimer = 0;
      if (style && active && !style.isConnected) put(true);     // a page that rebuilt its head
      for (var j = 0; j < list.length && j < 400; j++) if (list[j].isConnected) scan(list[j]);
    }, 400);
  }).observe(document.documentElement, { childList: true, subtree: true });
  var themeWatch = new MutationObserver(function () { recheck(); });
  themeWatch.observe(document.documentElement, { attributes: true, attributeFilter: ['class', 'style', 'data-theme', 'data-color-mode', 'data-bs-theme'] });

  function firstFrame() {
    if (!document.body) { requestAnimationFrame(firstFrame); return; }
    themeWatch.observe(document.body, { attributes: true, attributeFilter: ['class', 'style', 'data-theme'] });
    check(); scan(document);
  }
  if (want) put(false);                      // from the first paint on, no white flash
  requestAnimationFrame(firstFrame);
  document.addEventListener('DOMContentLoaded', function () { check(); scan(document); });
  addEventListener('load', function () {
    check(); scan(document);
    setTimeout(recheck, 1500); setTimeout(recheck, 4000);
  });
  document.addEventListener('load', function (e) {          // images and style sheets (capture)
    var t = e.target;
    if (t && t.tagName === 'IMG') { if (active) mark(t); }
    else if (t && t.tagName === 'LINK') recheck();
  }, true);
  document.addEventListener('fullscreenchange', check);
  document.addEventListener('webkitfullscreenchange', check);
  try { matchMedia('(prefers-color-scheme: dark)').addEventListener('change', recheck); } catch (e) {}

  Object.defineProperty(window, '__lyraDark', { value: function (v) {
    want = !!v;
    check(); scan(document);
    return !want ? 'off' : active ? 'on' : native ? 'native' : 'off';
  } });
})(%CONF%);)JS";

bool GlobalOn() { return g_prefs.darkPages == 2 || (g_prefs.darkPages == 1 && g_dark); }

std::wstring File() { return g_settingsDir + L"\\dark-sites.tsv"; }

void Load() {
    std::ifstream f(File(), std::ios::binary);
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t tab = line.find('\t');
        if (tab == std::string::npos || tab == 0 || tab + 1 >= line.size()) continue;
        s_saved[ToWide(line.substr(0, tab))] = line[tab + 1] == '1';
    }
}

void Save() {
    CreateDirectoryW(g_settingsDir.c_str(), nullptr);
    const std::wstring path = File(), tmp = path + L".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return;
        for (auto& [site, on] : s_saved) f << ToUtf8(site) << '\t' << (on ? '1' : '0') << '\n';
    }
    MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
}

void ApplyStartScript() {
    std::string conf = std::string("{\"all\":") + (GlobalOn() ? "true" : "false") + ",\"sites\":{";
    bool first = true;
    for (auto& [site, on] : s_saved) {
        if (!first) conf += ",";
        first = false;
        conf += ToUtf8(JsString(site)) + ":" + (on ? "1" : "0");
    }
    // A site with colours of its own (SiteLook) is not darkened on top of them (the last key wins).
    for (auto& site : SiteLookColoredSites()) {
        if (!first) conf += ",";
        first = false;
        conf += ToUtf8(JsString(site)) + ":0";
    }
    conf += "}}";
    std::string js = kStartScript;
    js.replace(js.find("%CONF%"), 6, conf);
    AdBlockSetUserScript("darkpages", js, true);
}

// The open page follows; when it asked for darkness and the page is dark already, say so.
void UpdatePage(const Tab& t, bool tellNative) {
    if (!t.page || t.lazyPending || !DarkPagesCan(t)) return;
    const std::string js = std::string("window.__lyraDark ? window.__lyraDark(") + (DarkPagesOn(t) ? "true" : "false") + ") : ''";
    WKStringRef s = WKStringCreateWithUTF8CString(js.c_str());
    WKPageEvaluateJavaScriptInMainFrame(t.page, s, (void*)(uintptr_t)tellNative, [](WKTypeRef result, WKErrorRef, void* ctx) {
        if (!ctx || !result || WKGetTypeID(result) != WKStringGetTypeID()) return;
        const std::string state = WKStrUtf8((WKStringRef)result);
        Log("dark pages: page says %s", state.c_str());
        if (state == "native")
            ShowToast(Tr(L"This site is dark already", L"У этого сайта уже тёмная тема"));
    });
    WKRelease(s);
}

} // namespace

void DarkPagesInit() {
    Load();
    s_ready = true;
    ApplyStartScript();
    Log("dark pages: mode %d, %zu sites", g_prefs.darkPages, s_saved.size());
}

bool DarkPagesCan(const Tab& t) {
    return t.url.compare(0, 7, L"http://") == 0 || t.url.compare(0, 8, L"https://") == 0;
}

bool DarkPagesOn(const Tab& t) {
    if (SiteLookHasColors(t)) return false;
    const std::wstring site = SiteKey(t.url);
    if (t.privateTab)
        if (auto it = s_private.find(site); it != s_private.end()) return it->second;
    if (auto it = s_saved.find(site); it != s_saved.end()) return it->second;
    return GlobalOn();
}

void DarkPagesToggle(Tab& t) {
    const std::wstring site = SiteKey(t.url);
    if (!s_ready || site.empty() || !DarkPagesCan(t)) return;
    const bool on = !DarkPagesOn(t);
    if (on && SiteLookHasColors(t)) {        // the dark theme takes the place of the site's colours
        SiteLook look = SiteLookGet(t);
        look.colors = 0;
        SiteLookSet(t, look);
        if (DarkPagesOn(t)) return;          // (the setting has it dark already)
    }
    if (t.privateTab) s_private[site] = on;
    else {
        if (on == GlobalOn()) s_saved.erase(site);   // back to what the setting says
        else s_saved[site] = on;
        Save();
        ApplyStartScript();
    }
    Log("dark pages: %ls %s%s", site.c_str(), on ? "on" : "off", t.privateTab ? " (private)" : "");
    for (auto& o : g_tabs)
        if (o.get() != &t && SiteKey(o->url) == site && o->privateTab == t.privateTab) UpdatePage(*o, false);
    UpdatePage(t, on);
}

void DarkPagesRefresh() {
    if (!s_ready) return;
    ApplyStartScript();
    for (auto& t : g_tabs) UpdatePage(*t, false);
}

void DarkPagesCommitted(Tab& t) {
    if (t.privateTab && s_private.count(SiteKey(t.url))) UpdatePage(t, false);
}
