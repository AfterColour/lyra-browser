// Lyra — чистка страниц: щелчком скрыть элемент сайта (баннер, всплывашку, блок), запоминается для сайта.
//
// hidden-elements.tsv (UTF-8): one "<site>\t<CSS selector>" line per hidden element.
#include "browser/PageCleanup.h"
#include "app/Log.h"
#include "browser/AdBlock.h"
#include "browser/Tab.h"
#include "browser/TabManager.h"
#include "core/Localization.h"
#include "core/Settings.h"
#include "core/StringUtils.h"
#include "core/Url.h"
#include "ui/Screenshot.h"

#include <WebKit/WKScriptMessageRef.h>
#include <fstream>

namespace {

// Lower-case host without "www." (as ad blocking's per-site switch).
std::wstring SiteKey(const std::wstring& url) {
    std::wstring host = HostOf(url);
    if (host.empty()) return host;
    CharLowerBuffW(&host[0], (DWORD)host.size());
    if (host.compare(0, 4, L"www.") == 0) host.erase(0, 4);
    return host;
}

using Rules = std::map<std::wstring, std::vector<std::string>>;
Rules s_saved;                       // hidden-elements.tsv
Rules s_private;                     // picked in private tabs (this session only)
bool s_loaded = false;
unsigned long long s_pickTab = 0;    // the tab in picking mode
int s_picked = 0;                    // elements hidden in this picking session

// Every page, main frame, document start: the site's rules as a <style>, and the element the
// page's menu was opened on (so "Hide element" can start on it).
const char kStartScript[] = R"JS((function (R) {
  addEventListener('contextmenu', function (e) { window.__lyraCtxEl = e.target; }, true);
  var h = location.host.toLowerCase();
  if (h.indexOf('www.') === 0) h = h.slice(4);
  var c = R[h];
  if (!c) return;
  var s = document.createElement('style');
  s.id = '__lyra_hide';
  s.textContent = c;
  function put() { if (!s.isConnected) (document.head || document.documentElement).appendChild(s); }
  put();
  document.addEventListener('DOMContentLoaded', put);
})(%RULES%);)JS";

// The rules changed while the page is open.
const char kUpdateScript[] = R"JS((function (c) {
  var s = document.getElementById('__lyra_hide');
  if (!s) {
    if (!c) return;
    s = document.createElement('style');
    s.id = '__lyra_hide';
    (document.head || document.documentElement).appendChild(s);
  }
  s.textContent = c;
})(%CSS%);)JS";

// Picking mode. Its UI lives in a closed shadow root, so the page's CSS cannot touch it; mouse and
// key events are taken in the capture phase before the page sees them.
const char kPickerScript[] = R"JS((function (L) {
  if (window.__lyraPicker) return;
  var h = window.webkit && window.webkit.messageHandlers && window.webkit.messageHandlers.lyraCleanup;
  if (!h) return;
  var host = document.createElement('lyra-picker');
  window.__lyraPicker = host;
  host.style.cssText = 'all:initial;position:fixed;left:0;top:0;width:0;height:0;z-index:2147483647;';
  var root = host.attachShadow({ mode: 'closed' });
  root.innerHTML = '<style>' +
    '.o{position:fixed;pointer-events:none;border:2px solid #4c8dff;background:rgba(76,141,255,.16);border-radius:3px;display:none;box-sizing:border-box;z-index:1}' +
    '.t{position:fixed;pointer-events:none;font:12px/18px "Segoe UI",sans-serif;background:#4c8dff;color:#fff;padding:0 6px;border-radius:3px;display:none;max-width:60vw;white-space:nowrap;overflow:hidden;text-overflow:ellipsis;z-index:2}' +
    '.b{position:fixed;top:12px;left:50%;transform:translateX(-50%);display:flex;gap:8px;align-items:center;font:13px/20px "Segoe UI",sans-serif;background:#25272c;color:#e8e8e8;padding:7px 8px 7px 16px;border-radius:10px;box-shadow:0 6px 24px rgba(0,0,0,.35);z-index:3;white-space:nowrap}' +
    'button{font:inherit;color:#fff;background:#3a3d44;border:0;border-radius:6px;padding:3px 12px;cursor:pointer}' +
    'button:hover{background:#4a4e57}button.d{background:#4c8dff}button.d:hover{background:#6a9fff}button:disabled{opacity:.4;cursor:default}' +
    '</style><div class="o"></div><div class="t"></div><div class="b"><span></span><button class="u" disabled></button><button class="d"></button></div>';
  var box = root.querySelector('.o'), tip = root.querySelector('.t');
  var undoBtn = root.querySelector('.u'), doneBtn = root.querySelector('.d');
  root.querySelector('span').textContent = L.hint;
  undoBtn.textContent = L.undo;
  doneBtn.textContent = L.done;
  document.documentElement.appendChild(host);
  var cur = null, chain = [], hidden = [];

  function esc(s) { return CSS.escape(s); }
  function stable(c) {
    return c.length < 40 && !/[0-9]{4,}/.test(c) && c.indexOf(':') < 0 &&
      !/active|hover|focus|open|show|visible|selected|hidden|^is-|^has-/.test(c);
  }
  function count(s) { try { return document.querySelectorAll(s).length; } catch (x) { return -1; } }
  function seg(e) {
    if (e.id && !/[0-9]{3,}/.test(e.id) && count('#' + esc(e.id)) === 1) return '#' + esc(e.id);
    var cls = [].filter.call(e.classList, stable).slice(0, 3);
    var s = e.localName + cls.map(function (c) { return '.' + esc(c); }).join('');
    var p = e.parentElement;
    if (p) {
      var twin = [].some.call(p.children, function (c) {
        return c !== e && c.localName === e.localName && cls.every(function (k) { return c.classList.contains(k); });
      });
      if (twin) {
        var n = 1;
        for (var c = e.previousElementSibling; c; c = c.previousElementSibling) if (c.localName === e.localName) n++;
        s += ':nth-of-type(' + n + ')';
      }
    }
    return s;
  }
  function selector(e) {
    var parts = [], n = e;
    for (; n && n !== document.body && n !== document.documentElement; n = n.parentElement) {
      parts.unshift(seg(n));
      if (count(parts.join(' > ')) === 1) return parts.join(' > ');
    }
    return 'body > ' + parts.join(' > ');
  }
  function label(e) {
    var s = e.localName;
    if (e.id) s += '#' + e.id;
    else if (e.classList.length) s += '.' + [].slice.call(e.classList, 0, 2).join('.');
    var r = e.getBoundingClientRect();
    return s + '   ' + Math.round(r.width) + ' x ' + Math.round(r.height);
  }
  function pickable(e) { return e && e.nodeType === 1 && e !== document.documentElement && e !== document.body && e !== host; }
  function inUi(ev) { return ev.composedPath && ev.composedPath().indexOf(host) >= 0; }
  function show(e) {
    cur = e;
    if (!e) { box.style.display = tip.style.display = 'none'; return; }
    var r = e.getBoundingClientRect();
    box.style.display = 'block';
    box.style.left = r.left + 'px';
    box.style.top = r.top + 'px';
    box.style.width = r.width + 'px';
    box.style.height = r.height + 'px';
    tip.textContent = label(e);
    tip.style.display = 'block';
    tip.style.left = Math.max(4, r.left) + 'px';
    tip.style.top = (r.top > 24 ? r.top - 22 : Math.min(innerHeight - 22, r.bottom + 4)) + 'px';
  }
  function hide(e) {
    var sel = selector(e);
    hidden.push({ e: e, prev: e.getAttribute('style'), sel: sel });
    e.style.setProperty('display', 'none', 'important');
    undoBtn.disabled = false;
    chain = [];
    show(null);
    h.postMessage(['hide', sel]).catch(function () {});
  }
  function undo() {
    var x = hidden.pop();
    if (!x) return;
    if (x.prev === null) x.e.removeAttribute('style'); else x.e.setAttribute('style', x.prev);
    undoBtn.disabled = !hidden.length;
    h.postMessage(['undo', x.sel]).catch(function () {});
  }
  function stop(ev) { ev.preventDefault(); ev.stopImmediatePropagation(); }
  function onMove(ev) {
    if (inUi(ev)) { show(null); return; }
    var e = ev.target;
    if (!pickable(e) || e === cur || chain.indexOf(e) >= 0) return;
    chain = [];
    show(e);
  }
  function onPress(ev) {
    if (inUi(ev)) return;
    stop(ev);
    if (ev.type === 'click' && ev.button === 0) {
      if (cur) hide(cur);
      else if (pickable(ev.target)) hide(ev.target);
    }
  }
  function onKey(ev) {
    if (ev.key === 'Escape') { stop(ev); finish(); }
    else if (ev.key === 'ArrowUp' && cur && pickable(cur.parentElement)) { stop(ev); chain.push(cur); show(cur.parentElement); }
    else if (ev.key === 'ArrowDown' && chain.length) { stop(ev); show(chain.pop()); }
    else if (ev.key === 'Enter' && cur) { stop(ev); hide(cur); }
    else if ((ev.ctrlKey || ev.metaKey) && (ev.key === 'z' || ev.key === 'Z')) { stop(ev); undo(); }
  }
  function onScroll() { if (cur) show(cur); }
  var presses = ['pointerdown', 'pointerup', 'mousedown', 'mouseup', 'click', 'dblclick', 'auxclick', 'contextmenu'];
  function finish() {
    presses.forEach(function (t) { removeEventListener(t, onPress, true); });
    removeEventListener('mouseover', onMove, true);
    removeEventListener('keydown', onKey, true);
    removeEventListener('scroll', onScroll, true);
    host.remove();
    window.__lyraPicker = null;
    // From here the site's <style> keeps them hidden (and "Show hidden elements" can bring them back).
    hidden.forEach(function (x) { if (x.prev === null) x.e.removeAttribute('style'); else x.e.setAttribute('style', x.prev); });
    h.postMessage(['done']).catch(function () {});
  }
  presses.forEach(function (t) { addEventListener(t, onPress, true); });
  addEventListener('mouseover', onMove, true);
  addEventListener('keydown', onKey, true);
  addEventListener('scroll', onScroll, true);
  undoBtn.addEventListener('click', undo);
  doneBtn.addEventListener('click', finish);
  if (L.ctx && pickable(window.__lyraCtxEl)) show(window.__lyraCtxEl);
})(%LABELS%);)JS";

std::wstring File() { return g_settingsDir + L"\\hidden-elements.tsv"; }

void Load() {
    if (s_loaded) return;
    s_loaded = true;
    std::ifstream f(File(), std::ios::binary);
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t tab = line.find('\t');
        if (tab == std::string::npos || tab == 0 || tab + 1 >= line.size()) continue;
        s_saved[ToWide(line.substr(0, tab))].push_back(line.substr(tab + 1));
    }
}

void Save() {
    CreateDirectoryW(g_settingsDir.c_str(), nullptr);
    const std::wstring path = File(), tmp = path + L".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return;
        for (auto& [site, sels] : s_saved)
            for (auto& sel : sels) f << ToUtf8(site) << '\t' << sel << '\n';
    }
    MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
}

std::string JsLiteral(const std::string& utf8) { return ToUtf8(JsString(ToWide(utf8))); }

std::string Css(const std::vector<std::string>& sels) {
    std::string css;
    for (auto& s : sels) css += s + "{display:none!important}\n";   // one rule each: a bad selector drops only itself
    return css;
}

std::string CssFor(const Tab& t) {
    const std::wstring site = SiteKey(t.url);
    std::vector<std::string> sels;
    if (auto it = s_saved.find(site); it != s_saved.end()) sels = it->second;
    if (t.privateTab)
        if (auto it = s_private.find(site); it != s_private.end()) sels.insert(sels.end(), it->second.begin(), it->second.end());
    return Css(sels);
}

void ApplyStartScript() {
    std::string rules = "{";
    for (auto& [site, sels] : s_saved) {
        if (sels.empty()) continue;
        if (rules.size() > 1) rules += ",";
        rules += JsLiteral(ToUtf8(site)) + ":" + JsLiteral(Css(sels));
    }
    rules += "}";
    std::string js = kStartScript;
    js.replace(js.find("%RULES%"), 7, rules);
    AdBlockSetUserScript("pagecleanup", js, true);
}

void Evaluate(WKPageRef page, const std::string& js) {
    if (!page) return;
    WKStringRef s = WKStringCreateWithUTF8CString(js.c_str());
    WKPageEvaluateJavaScriptInMainFrame(page, s, nullptr, [](WKTypeRef, WKErrorRef, void*) {});
    WKRelease(s);
}

void UpdatePage(const Tab& t) {
    std::string js = kUpdateScript;
    js.replace(js.find("%CSS%"), 5, JsLiteral(CssFor(t)));
    Evaluate(t.page, js);
}

// Open pages of the site (the picking one included) follow at once.
void UpdateSite(const std::wstring& site) {
    for (Tab* t : AllTabs())
        if (t->page && !t->lazyPending && SiteKey(t->url) == site) UpdatePage(*t);
}

void OnMessage(WKScriptMessageRef message, WKCompletionListenerRef reply, const void*) {
    std::vector<std::string> args;
    WKTypeRef body = WKScriptMessageGetBody(message);
    if (body && WKGetTypeID(body) == WKArrayGetTypeID()) {
        WKArrayRef a = (WKArrayRef)body;
        for (size_t i = 0; i < WKArrayGetSize(a); ++i) {
            WKTypeRef item = WKArrayGetItemAtIndex(a, i);
            args.push_back(item && WKGetTypeID(item) == WKStringGetTypeID() ? WKStrUtf8((WKStringRef)item) : std::string());
        }
    }
    WKCompletionListenerComplete(reply, nullptr);
    // Only the main frame of the tab Lyra put in picking mode; the site is the tab's, never the page's word.
    WKFrameInfoRef frame = WKScriptMessageGetFrameInfo(message);
    if (!frame || !WKFrameInfoGetIsMainFrame(frame) || args.empty() || !s_pickTab) return;
    TabHere t = FindTab(s_pickTab);
    if (!t || t->page != WKFrameInfoGetPage(frame)) return;
    const std::wstring site = SiteKey(t->url);
    if (site.empty()) return;
    Rules& rules = t->privateTab ? s_private : s_saved;
    const std::string& sel = args.size() > 1 ? args[1] : std::string();
    const bool valid = !sel.empty() && sel.size() < 2000 && sel.find_first_of("\t\r\n{}") == std::string::npos;
    if (args[0] == "hide" && valid) {
        auto& list = rules[site];
        if (std::find(list.begin(), list.end(), sel) == list.end()) list.push_back(sel);
        ++s_picked;
    } else if (args[0] == "undo" && valid) {
        auto& list = rules[site];
        auto it = std::find(list.begin(), list.end(), sel);
        if (it == list.end()) return;
        list.erase(it);
        if (list.empty()) rules.erase(site);
        --s_picked;
    } else if (args[0] == "done") {
        Log("cleanup: tab#%llu done, %d hidden on %ls", t->id, s_picked, site.c_str());
        s_pickTab = 0;
        if (s_picked > 0)
            ShowToast(Tr(L"Hidden on this site. To bring them back: page menu \x2192 Show hidden elements",
                         L"Скрыто на этом сайте. Вернуть: меню страницы \x2192 Показать скрытые элементы"));
        return;
    } else
        return;
    Log("cleanup: %s %ls \"%s\"", args[0].c_str(), site.c_str(), sel.c_str());
    if (!t->privateTab) { Save(); ApplyStartScript(); }
    UpdateSite(site);
}

} // namespace

void PageCleanupInit() {
    Load();
    WKUserContentControllerRef controller = AdBlockUserContentController();
    if (!controller) return;
    WKStringRef name = WKStringCreateWithUTF8CString("lyraCleanup");
    WKUserContentControllerAddScriptMessageHandler(controller, name, OnMessage, nullptr);
    WKRelease(name);
    ApplyStartScript();
    // Test hook: LYRA_TEST_CLEANUP=<ms> puts the open tab in picking mode that long after start.
    wchar_t env[16] = {};
    if (GetEnvironmentVariableW(L"LYRA_TEST_CLEANUP", env, 16))
        SetTimer(nullptr, 0, std::max(500, _wtoi(env)), [](HWND, UINT, UINT_PTR id, DWORD) {
            KillTimer(nullptr, id);
            if (Tab* t = ActiveTab()) PageCleanupStart(*t);
        });
}

bool PageCleanupCanPick(const Tab& t) {
    return t.page && !t.lazyPending && (t.url.rfind(L"https://", 0) == 0 || t.url.rfind(L"http://", 0) == 0);
}

void PageCleanupStart(Tab& t, bool fromContextMenu) {
    if (!PageCleanupCanPick(t)) return;
    s_pickTab = t.id;
    s_picked = 0;
    std::string labels = "{hint:" + JsLiteral(ToUtf8(Tr(L"Click an element to hide it \x00B7 \x2191 bigger \x00B7 Esc to finish",
                                                        L"Щёлкните элемент, чтобы скрыть \x00B7 \x2191 крупнее \x00B7 Esc \x2014 готово")))
        + ",undo:" + JsLiteral(ToUtf8(Tr(L"Undo", L"Отменить")))
        + ",done:" + JsLiteral(ToUtf8(Tr(L"Done", L"Готово")))
        + ",ctx:" + (fromContextMenu ? "true" : "false") + "}";
    std::string js = kPickerScript;
    js.replace(js.find("%LABELS%"), 8, labels);
    Evaluate(t.page, js);
    if (t.hwnd) SetFocus(t.hwnd);
    Log("cleanup: tab#%llu picking", t.id);
}

void PageCleanupCommitted(Tab& t) {
    if (t.id == s_pickTab) s_pickTab = 0;      // the picker went with the old page
    if (t.privateTab && s_private.count(SiteKey(t.url))) UpdatePage(t);
}

int PageCleanupCount(const Tab& t) {
    Load();
    const std::wstring site = SiteKey(t.url);
    int n = 0;
    if (auto it = s_saved.find(site); it != s_saved.end()) n += (int)it->second.size();
    if (t.privateTab)
        if (auto it = s_private.find(site); it != s_private.end()) n += (int)it->second.size();
    return n;
}

void PageCleanupReset(Tab& t) {
    const std::wstring site = SiteKey(t.url);
    if (site.empty()) return;
    const bool saved = s_saved.erase(site) > 0;
    if (t.privateTab) s_private.erase(site);
    if (saved) { Save(); ApplyStartScript(); }
    UpdateSite(site);
    Log("cleanup: %ls reset", site.c_str());
}
