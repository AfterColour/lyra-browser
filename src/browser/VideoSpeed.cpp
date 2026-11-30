// Lyra - playback speed of videos and audio on pages (see VideoSpeed.h).
#include "browser/VideoSpeed.h"
#include "app/Log.h"
#include "browser/AdBlock.h"
#include "browser/Tab.h"
#include "browser/TabManager.h"
#include "core/Localization.h"
#include "core/StringUtils.h"

#include <WebKit/WKPage.h>
#include <WebKit/WKString.h>

#include <cmath>
#include <cstdio>

const double kVideoSpeeds[] = { 0.25, 0.5, 0.75, 1, 1.25, 1.5, 1.75, 2, 2.5, 3 };
const int kVideoSpeedCount = (int)(sizeof(kVideoSpeeds) / sizeof(kVideoSpeeds[0]));

namespace {

// In every frame at document start. window.__lyraSpeed.get(src) / .set(rate, src) for Lyra's
// menu; the [ and ] keys (by key position, so any layout) step through the speeds while focus is
// not in a text field; the badge shows the new speed over the video for a moment. A speed set
// here is given to media the page starts later (the next video in a playlist).
const char kScript[] = R"JS((function () {
  if (window.__lyraSpeed) return;
  var speeds = [0.25, 0.5, 0.75, 1, 1.25, 1.5, 1.75, 2, 2.5, 3];
  var chosen = 0, badge = null, timer = 0;
  function media() { return Array.prototype.slice.call(document.querySelectorAll('video, audio')); }
  function area(m) { var r = m.getBoundingClientRect(); return r.width * r.height; }
  function find(src) {
    var list = media(), best = null;
    if (src) for (var i = 0; i < list.length; i++) if (list[i].currentSrc === src || list[i].src === src) return list[i];
    for (var i = 0; i < list.length; i++) if (!list[i].paused && !list[i].ended) return list[i];
    for (var i = 0; i < list.length; i++)
      if (list[i].tagName === 'VIDEO' && list[i].duration > 0 && (!best || area(list[i]) > area(best))) best = list[i];
    if (best) return best;
    for (var i = 0; i < list.length; i++) if (list[i].duration > 0) return list[i];
    return null;
  }
  function label(r) { return (Math.round(r * 100) / 100) + '×'; }
  function show(m, r) {
    if (m.tagName !== 'VIDEO') return;
    var host = document.fullscreenElement || document.webkitFullscreenElement || document.documentElement;
    if (host.tagName === 'VIDEO') return;
    if (!badge) {
      badge = document.createElement('div');
      badge.style.cssText = 'all:initial;position:fixed;z-index:2147483647;pointer-events:none;' +
        'font:600 22px/1 "Segoe UI Variable Text","Segoe UI",sans-serif;color:#fff;background:rgba(20,20,24,.72);' +
        'padding:10px 16px;border-radius:12px;transform:translate(-50%,-50%);transition:opacity .25s;';
    }
    if (badge.parentNode !== host) host.appendChild(badge);
    var rc = m.getBoundingClientRect();
    badge.textContent = label(r);
    badge.style.left = (rc.left + rc.width / 2) + 'px';
    badge.style.top = (rc.top + Math.min(rc.height / 2, 80)) + 'px';
    badge.style.opacity = '1';
    clearTimeout(timer);
    timer = setTimeout(function () { badge.style.opacity = '0'; }, 700);
  }
  function apply(m, r) {
    if (!m) return;
    chosen = r;
    m.playbackRate = r;
    if ('preservesPitch' in m) m.preservesPitch = true;
  }
  document.addEventListener('loadedmetadata', function (e) {
    var m = e.target;
    if (chosen && chosen !== 1 && m && m.playbackRate === 1 && (m.tagName === 'VIDEO' || m.tagName === 'AUDIO')) m.playbackRate = chosen;
  }, true);
  window.addEventListener('keydown', function (e) {
    if (e.ctrlKey || e.altKey || e.metaKey || e.shiftKey) return;
    if (e.code !== 'BracketLeft' && e.code !== 'BracketRight') return;
    var a = document.activeElement;
    if (a && (a.isContentEditable || a.tagName === 'INPUT' || a.tagName === 'TEXTAREA' || a.tagName === 'SELECT')) return;
    var m = find('');
    if (!m) return;
    var cur = m.playbackRate, next = cur;
    if (e.code === 'BracketRight') { for (var i = 0; i < speeds.length; i++) if (speeds[i] > cur + 0.001) { next = speeds[i]; break; } }
    else { for (var i = speeds.length - 1; i >= 0; i--) if (speeds[i] < cur - 0.001) { next = speeds[i]; break; } }
    e.preventDefault();
    e.stopImmediatePropagation();
    apply(m, next);
    show(m, next);
  }, true);
  Object.defineProperty(window, '__lyraSpeed', { value: {
    get: function (src) { var m = find(src); return m ? String(m.playbackRate) : ''; },
    set: function (r, src) { var m = find(src); apply(m, r); if (m) show(m, r); return m ? 'ok' : ''; }
  } });
})();)JS";

std::string JsQuote(const std::wstring& s) {
    std::string out = "'";
    for (char c : ToUtf8(s)) {
        if (c == '\\' || c == '\'') out += '\\';
        if (c == '\n' || c == '\r') continue;
        out += c;
    }
    return out + "'";
}

struct Query {
    unsigned long long tabId;
    std::function<void(double)> done;
};

void OnQuery(WKTypeRef result, WKErrorRef, void* ctx) {
    std::unique_ptr<Query> q((Query*)ctx);
    double rate = 1;
    if (result && WKGetTypeID(result) == WKStringGetTypeID()) {
        const std::wstring s = WKStr((WKStringRef)result);
        if (!s.empty()) rate = _wtof(s.c_str());
        if (!(rate > 0)) rate = 1;
    }
    if (q->done) q->done(rate);
}

void Run(Tab& t, const std::string& js, Query* q) {
    if (!t.page) { if (q) { if (q->done) q->done(1); delete q; } return; }
    WKStringRef s = WKStringCreateWithUTF8CString(js.c_str());
    WKPageEvaluateJavaScriptInMainFrame(t.page, s, q, q ? OnQuery : nullptr);
    WKRelease(s);
}

} // namespace

void VideoSpeedInit() {
    AdBlockAddUserScript(kScript, false);
}

void VideoSpeedQuery(Tab& t, const std::wstring& mediaUrl, std::function<void(double)> done) {
    Run(t, "window.__lyraSpeed ? __lyraSpeed.get(" + JsQuote(mediaUrl) + ") : ''", new Query { t.id, std::move(done) });
}

void VideoSpeedSet(Tab& t, const std::wstring& mediaUrl, double rate) {
    char r[32];
    snprintf(r, sizeof(r), "%g", rate);
    Log("video speed: tab#%llu -> %s", t.id, r);
    Run(t, std::string("window.__lyraSpeed && __lyraSpeed.set(") + r + ", " + JsQuote(mediaUrl) + ")", nullptr);
}

std::wstring VideoSpeedLabel(double rate) {
    if (std::fabs(rate - 1) < 0.001) return Tr(L"Normal", L"Обычная");
    wchar_t b[32];
    swprintf(b, 32, L"%g×", rate);
    std::wstring s = b;
    if (UiRussian()) for (auto& c : s) if (c == L'.') c = L',';
    return s;
}
