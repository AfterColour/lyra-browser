// Lyra - tab switches, new tabs and closing tabs without an empty page area.
//
// WebKit draws a page that comes into view only with its next rendering update, and a new tab
// only once its page has loaded: on their own both show the bare window background for a moment.
// So the page area is covered by a picture of what is about to appear, and the cover goes
// (at once, no dissolve) once WebKit has drawn the real thing underneath:
//   switching to a tab   its own last picture (taken when it was left);
//   a new start page     the last picture of the start page (it looks the same in every tab);
//   closing a tab        the last picture of the tab that comes forward.
// Only when there is no such picture does the cover show the tab being left (or closed).
// Pictures are taken only of a tab that has been drawn, never while a cover is up, and from the
// window itself (PrintWindow), so neither an empty frame nor an overlapping window gets in. One
// change after another keeps the cover up and only swaps its picture: there is no gap between.
#include "ui/Overview.h"
#include "ui/TabTransition.h"
#include "ui/Windows.h"
#include "app/Log.h"
#include "browser/Tab.h"
#include "browser/TabManager.h"
#include "core/Constants.h"
#include "core/Settings.h"
#include "core/Url.h"
#include "ui/Animation.h"
#include "ui/Chrome.h"
#include "ui/FullScreen.h"
#include "ui/MainWindow.h"
#include "ui/SwipeNav.h"

#include <memory>
#include <set>
#include <thread>

namespace {

struct Picture {
    HBITMAP bmp = nullptr;
    int w = 0, h = 0;
    DWORD used = 0;                  // GetTickCount of the last capture, for dropping old ones
};

std::map<unsigned long long, Picture> s_pictures;     // tab id -> its last picture
Picture s_startPicture;                                // the start page, for new tabs
unsigned s_shot = 0;                                   // counts pictures and covers: a late picture is stale
constexpr DWORD kFreshMs = 2500;
constexpr size_t kMaxPictures = 6;
std::set<unsigned long long> s_fresh;                  // new tabs not drawn yet: never pictured

HWND s_cover = nullptr;              // layered popup over the page area
unsigned long long s_waitTab = 0;    // the tab whose drawing ends the cover
DWORD s_shownAt = 0, s_fadeAt = 0, s_paintedAt = 0;
int s_repaints = 0;                  // rendering updates still to wait for (see TransitionBegin)
// When WebKit reports the page drawn its tiles are painted, but the compositor still fades new
// tiles in (TextureMapperSparseBackingStore: 160 ms over the empty background). A tab coming
// forward always gets new tiles - a "ready" (parked) view lies outside the window and keeps none
// - so the cover waits for two full updates and then that fade-in before it goes. The cover shows
// the same page, so the wait is not seen - unless the page is used meanwhile (TransitionInput), or
// the cover shows the tab being left: then it goes with the second update, a frame on the way.
constexpr DWORD kTileFadeInMs = 160, kSettleMs = kTileFadeInMs + 70, kShortSettleMs = 20;
DWORD s_timeoutMs = 2000, s_settleMs = kSettleMs;
bool s_waitLoad = false;             // the cover waits for didFinish first (a new tab)

void FreePicture(Picture& p) {
    if (p.bmp) DeleteObject(p.bmp);
    p = Picture();
}

bool CoverUp() { return s_cover && IsWindowVisible(s_cover); }

// The page area in client coordinates.
RECT PageArea() {
    RECT cr;
    GetClientRect(g_hWnd, &cr);
    RECT r = { (LONG)g_L.pageL, (LONG)g_L.pageT, (LONG)g_L.pageR, (LONG)g_L.pageB };
    return r;
}

HBITMAP NewDib(HDC ref, int w, int h) {
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    return CreateDIBSection(ref, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
}

// The page area as the window shows it now, into `p`. While Lyra is the active window nothing
// lies over it and the screen is copied (fast); otherwise the window itself is asked for its
// picture (PrintWindow with PW_RENDERFULLCONTENT: DWM's picture, GPU-drawn pages included), so
// another window over Lyra never ends up in the picture.
bool CaptureFromScreen(HWND wnd, Picture& p, const RECT& pa, int w, int h) {
    POINT tl = { pa.left, pa.top };
    ClientToScreen(wnd, &tl);
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    if (!p.bmp || p.w != w || p.h != h) {
        FreePicture(p);
        p.bmp = NewDib(screen, w, h);
        p.w = w;
        p.h = h;
    }
    bool ok = false;
    if (p.bmp && mem) {
        HGDIOBJ old = SelectObject(mem, p.bmp);
        ok = BitBlt(mem, 0, 0, w, h, screen, tl.x, tl.y, SRCCOPY) != 0;
        SelectObject(mem, old);
        if (ok) p.used = GetTickCount();
    }
    if (mem) DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    return ok;
}

bool CaptureInto(HWND wnd, Picture& p, const RECT& pa, bool foreground) {     // (on any thread)
    const int w = pa.right - pa.left, h = pa.bottom - pa.top;
    if (w <= 0 || h <= 0 || IsIconic(wnd) || !IsWindowVisible(wnd)) return false;
    if (foreground) return CaptureFromScreen(wnd, p, pa, w, h);
    RECT cr;
    GetClientRect(wnd, &cr);
    HDC screen = GetDC(nullptr);
    HDC whole = CreateCompatibleDC(screen), mem = CreateCompatibleDC(screen);
    HBITMAP all = NewDib(screen, cr.right, cr.bottom);
    bool ok = false;
    if (all && whole && mem) {
        HGDIOBJ oldAll = SelectObject(whole, all);
        if (PrintWindow(wnd, whole, 0x1 | 0x2)) {          // PW_CLIENTONLY | PW_RENDERFULLCONTENT
            if (!p.bmp || p.w != w || p.h != h) {
                FreePicture(p);
                p.bmp = NewDib(screen, w, h);
                p.w = w;
                p.h = h;
            }
            if (p.bmp) {
                HGDIOBJ old = SelectObject(mem, p.bmp);
                BitBlt(mem, 0, 0, w, h, whole, pa.left, pa.top, SRCCOPY);
                SelectObject(mem, old);
                p.used = GetTickCount();
                ok = true;
            }
        }
        SelectObject(whole, oldAll);
    }
    if (all) DeleteObject(all);
    if (whole) DeleteDC(whole);
    if (mem) DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    return ok;
}

// A picture of tab `t` if what is on screen really is that tab, drawn (not under a cover, not a
// new tab still loading). The start page's picture is kept apart for new tabs.
HBITMAP CopyOf(const Picture& p) { return (HBITMAP)CopyImage(p.bmp, IMAGE_BITMAP, 0, 0, LR_CREATEDIBSECTION); }
void Keep(unsigned long long id, HBITMAP startCopy);
bool TakeFromFlight(unsigned long long id, DWORD wait);

// `spare`: a picture for the switch under way is there already, so this one is only for coming back.
// Taking it would hold the window for 50 - 100 ms: the tab then goes without (coming back, the tab
// left stays on the cover until this one has drawn).
void Capture(const Tab& t, bool spare) {
    if (CoverUp() || OverviewActive() || s_fresh.count(t.id) || !t.hwnd || !IsWindowVisible(t.hwnd)) return;
    // Taken a moment ago (the pointer came to the tabs, or one switch right after another): it will do.
    auto had = s_pictures.find(t.id);
    const RECT pa = PageArea();
    if (had != s_pictures.end() && had->second.bmp && GetTickCount() - had->second.used < kFreshMs
        && had->second.w == pa.right - pa.left && had->second.h == pa.bottom - pa.top) return;
    if (TakeFromFlight(t.id, spare ? 25 : 120)) return;
    ++s_shot;
    if (spare) {
        if (had != s_pictures.end()) { FreePicture(had->second); s_pictures.erase(had); }   // (it may have scrolled since)
        return;
    }
    if (!CaptureInto(g_hWnd, s_pictures[t.id], pa, GetForegroundWindow() == g_hWnd)) {
        FreePicture(s_pictures[t.id]);
        s_pictures.erase(t.id);
        return;
    }
    OverviewKeepThumb(t.id, ThumbOf(s_pictures[t.id].bmp, OverviewThumbWidth()));
    Keep(t.id, IsStartPageUrl(t.url) ? CopyOf(s_pictures[t.id]) : nullptr);
}

// The same without holding up the window (30-100 ms): taken on another thread and kept only if
// the tab is still the one on screen when it is there.
struct Taken { unsigned long long id = 0; unsigned shot = 0; Picture pic; HBITMAP startCopy = nullptr; std::unique_ptr<TabThumb> thumb; };

HANDLE s_flightDone = nullptr;                         // set when the latest picture has been posted
unsigned long long s_flightId = 0;
unsigned s_flightShot = 0;

void CaptureLater(const Tab& t) {
    if (CoverUp() || OverviewActive() || s_fresh.count(t.id) || !t.hwnd || !IsWindowVisible(t.hwnd)) return;
    const RECT pa = PageArea();
    const bool foreground = GetForegroundWindow() == g_hWnd;
    auto* k = new Taken{ t.id, ++s_shot, {} };
    if (!s_flightDone) s_flightDone = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (s_flightDone) ResetEvent(s_flightDone);
    s_flightId = t.id;
    s_flightShot = s_shot;
    std::thread([k, pa, foreground, start = IsStartPageUrl(t.url), wnd = g_hWnd, thumbW = OverviewThumbWidth()] {
        if (CaptureInto(wnd, k->pic, pa, foreground)) {
            if (start) k->startCopy = CopyOf(k->pic);
            k->thumb = ThumbOf(k->pic.bmp, thumbW);    // for the tab overview
        }
        if (!PostMessageW(wnd, WM_APP_TAB_PICTURE, 0, (LPARAM)k)) {
            FreePicture(k->pic);
            if (k->startCopy) DeleteObject(k->startCopy);
            delete k;
        }
        if (s_flightDone) SetEvent(s_flightDone);
    }).detach();
}

void Accept(Taken& k) {
    Picture& p = s_pictures[k.id];
    FreePicture(p);
    p = k.pic;
    OverviewKeepThumb(k.id, std::move(k.thumb));
    Keep(k.id, k.startCopy);
}

void Drop(Taken& k) {
    FreePicture(k.pic);
    if (k.startCopy) DeleteObject(k.startCopy);
}

// The tab is being left while its picture is still being taken: the rest of that is a shorter
// wait than taking another one.
bool TakeFromFlight(unsigned long long id, DWORD wait) {
    if (!s_flightDone || s_flightId != id || s_flightShot != s_shot) return false;
    if (WaitForSingleObject(s_flightDone, wait) != WAIT_OBJECT_0) return false;
    bool got = false;
    MSG m;
    while (PeekMessageW(&m, g_hWnd, WM_APP_TAB_PICTURE, WM_APP_TAB_PICTURE, PM_REMOVE)) {
        std::unique_ptr<Taken> k((Taken*)m.lParam);
        if (k->pic.bmp && k->shot == s_shot && k->id == id) { Accept(*k); got = true; }
        else Drop(*k);
    }
    return got;
}

void Keep(unsigned long long id, HBITMAP startCopy) {
    if (startCopy) {                                       // (a copy of it: a second capture takes tens of ms)
        const Picture& from = s_pictures[id];
        FreePicture(s_startPicture);
        s_startPicture = { startCopy, from.w, from.h, from.used };
    }
    while (s_pictures.size() > kMaxPictures) {         // keep only the newest few
        auto oldest = s_pictures.begin();
        for (auto it = s_pictures.begin(); it != s_pictures.end(); ++it)
            if (it->second.used < oldest->second.used) oldest = it;
        FreePicture(oldest->second);
        s_pictures.erase(oldest);
    }
}

void HideCover() {
    if (s_cover) ShowWindow(s_cover, SW_HIDE);
    s_waitTab = 0;
    s_waitLoad = false;
    s_shownAt = s_fadeAt = s_paintedAt = 0;
    s_repaints = 0;
    if (g_hWnd) KillTimer(g_hWnd, TIMER_TRANSITION);
}

LRESULT CALLBACK CoverProc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_NCHITTEST) return HTTRANSPARENT;
    if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcW(h, msg, w, l);
}

bool EnsureCoverWindow() {
    if (s_cover) return true;
    static bool registered = false;
    HINSTANCE hi = GetModuleHandleW(nullptr);
    if (!registered) {
        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = InWindow<CoverProc>;
        wc.hInstance = hi;
        wc.lpszClassName = L"LyraTabCover";
        if (!RegisterClassExW(&wc)) return false;
        registered = true;
    }
    // A layered, click-through popup owned by the main window (so it stays above it).
    s_cover = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
                              L"LyraTabCover", L"", WS_POPUP, 0, 0, 1, 1, g_hWnd, nullptr, hi, nullptr);
    return s_cover != nullptr;
}

void PaintedCallback(WKErrorRef, void* context) {
    // WebKit's thread is the UI thread here, but go through the queue so the cover goes away
    // after the page's own paint messages.
    TabHere t = FindTab((unsigned long long)(uintptr_t)context);       // (its window)
    if (g_hWnd) PostMessageW(g_hWnd, WM_APP_TAB_PAINTED, (WPARAM)(uintptr_t)context, 0);
}

const Picture* Fitting(const Picture* p) {
    if (!p || !p->bmp) return nullptr;
    const RECT pa = PageArea();
    return p->w == pa.right - pa.left && p->h == pa.bottom - pa.top ? p : nullptr;
}

const Picture* PictureOf(unsigned long long id) {
    auto it = s_pictures.find(id);
    return it == s_pictures.end() ? nullptr : Fitting(&it->second);
}

// Shows `pic` over the page area, fully opaque. A cover already up only changes its picture:
// it never goes away in between.
bool ShowCover(const Picture* pic) {
    const RECT pa = PageArea();
    const int w = pa.right - pa.left, h = pa.bottom - pa.top;
    ++s_shot;
    if (!pic || !EnsureCoverWindow()) return false;
    POINT tl = { pa.left, pa.top };
    ClientToScreen(g_hWnd, &tl);
    // Windows keeps its own copy of what a layered window shows: nothing to hold on to here.
    HDC src = CreateCompatibleDC(nullptr);
    HGDIOBJ old = src ? SelectObject(src, pic->bmp) : nullptr;
    SIZE size = { w, h };
    POINT from = { 0, 0 };
    BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, 0 };         // the picture is opaque: no per-pixel alpha
    const bool ok = old && UpdateLayeredWindow(s_cover, nullptr, &tl, &size, src, &from, 0, &bf, ULW_ALPHA);
    if (old) SelectObject(src, old);
    if (src) DeleteDC(src);
    if (!ok) {
        HideCover();
        return false;
    }
    SetWindowPos(s_cover, OverviewWindow() ? OverviewWindow() : HWND_TOP, tl.x, tl.y, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    return true;
}

// The cover (shown or kept) now waits for `to` to draw. `own`: it shows that tab already.
void WaitFor(Tab* to, bool own) {
    const DWORD now = GetTickCount();
    s_shownAt = now;
    s_fadeAt = s_paintedAt = 0;
    // The first update may come while the page is still waking up: wait for a second one too.
    s_settleMs = own ? kSettleMs : kShortSettleMs;
    s_timeoutMs = 4000;                          // a page waking up may take a while: no empty area meanwhile
    s_repaints = 2;
    s_waitTab = to->id;
    s_waitLoad = false;
    WKPageForceRepaint(to->page, (void*)(uintptr_t)to->id, PaintedCallback);
    SetTimer(g_hWnd, TIMER_TRANSITION, 15, nullptr);
}

}  // namespace

void TransitionNewTab(unsigned long long tabId) { s_fresh.insert(tabId); }

void TransitionBegin(Tab* from, Tab* to) {
    if (!g_hWnd || !to || from == to || g_closing || g_fullScreenView || IsIconic(g_hWnd)) {
        if (CoverUp()) HideCover();
        return;
    }
    if (from)                                       // (not while a cover is up, nor a fresh tab)
        Capture(*from, PictureOf(to->id) || (IsStartPageUrl(to->url) && Fitting(&s_startPicture)));
    // What is about to appear: the tab's own last picture, the start page's for a start page,
    // and only failing those the tab being left.
    const Picture* pic = PictureOf(to->id);
    if (!pic && IsStartPageUrl(to->url)) pic = Fitting(&s_startPicture);
    const bool own = pic != nullptr;
    if (!pic && OverviewActive()) {                 // (its card shows the tab meanwhile)
        if (CoverUp()) HideCover();
        return;
    }
    if (!pic && from && !CoverUp()) pic = PictureOf(from->id);
    if (!to->page) { if (CoverUp()) HideCover(); return; }
    if (pic) { if (!ShowCover(pic)) return; }
    else if (!CoverUp()) return;                    // nothing to show: no cover (as before)
    WaitFor(to, own);
}

bool TransitionCoverFrom(Tab* from, bool startPage) {
    if (!g_hWnd || g_closing || g_fullScreenView || IsIconic(g_hWnd)) return false;
    if (from) Capture(*from, startPage && Fitting(&s_startPicture));
    const Picture* pic = startPage ? Fitting(&s_startPicture) : nullptr;
    if (!pic && from && !CoverUp()) pic = PictureOf(from->id);
    if (pic) { if (!ShowCover(pic)) return false; }
    else if (!CoverUp()) return false;
    s_shownAt = GetTickCount();
    s_fadeAt = s_paintedAt = 0;
    s_settleMs = kSettleMs;
    s_timeoutMs = 4000;                          // a page waking up may take a while: no empty area meanwhile
    s_waitLoad = true;
    s_repaints = 0;
    s_waitTab = (unsigned long long)-1;          // named by TransitionWaitLoad
    SetTimer(g_hWnd, TIMER_TRANSITION, 15, nullptr);
    return true;
}

void TransitionWaitLoad(Tab* to) {
    if (!s_waitLoad) return;
    if (!to) { HideCover(); return; }
    s_waitTab = to->id;
}

void TransitionLoaded(unsigned long long tabId) {
    // Another page in it: a picture taken a moment ago (or on its way) no longer counts as fresh.
    auto had = s_pictures.find(tabId);
    if (had != s_pictures.end()) had->second.used -= kFreshMs;
    ++s_shot;
    if (!s_waitLoad || tabId != s_waitTab) { s_fresh.erase(tabId); return; }
    s_waitLoad = false;
    if (TabHere t = FindTab(tabId))
        if (t->page) { s_repaints = 2; WKPageForceRepaint(t->page, (void*)(uintptr_t)tabId, PaintedCallback); return; }
    s_fresh.erase(tabId);
    s_paintedAt = GetTickCount();
}

void TransitionPainted(unsigned long long tabId) {
    if (!s_waitTab || tabId != s_waitTab || s_paintedAt) return;
    if (--s_repaints > 0) {
        if (TabHere t = FindTab(tabId))
            if (t->page) { WKPageForceRepaint(t->page, (void*)(uintptr_t)tabId, PaintedCallback); return; }
    }
    s_fresh.erase(tabId);
    s_paintedAt = GetTickCount();
}

static void CALLBACK PictureWhenStill(HWND, UINT, UINT_PTR id, DWORD) {
    if (AnimRunning()) return;                      // (the timer goes on)
    KillTimer(g_hWnd, id);
    const Tab* a = ActiveTab();
    if (a && !a->audible && !s_waitTab) TransitionPrepare();
}

void TransitionTick() {
    if (!s_waitTab) { HideCover(); return; }
    const DWORD now = GetTickCount();
    const Tab* active = ActiveTab();
    if (s_waitTab != (unsigned long long)-1 && (!active || active->id != s_waitTab)) { HideCover(); return; }
    if (s_waitTab == (unsigned long long)-1 && now - s_shownAt > 300) { HideCover(); return; }
    // Gone at once when the page has drawn (and one more frame has reached the screen), or when
    // it takes too long. No dissolve: the cover is only there so that no empty page area shows,
    // and a picture of another page dissolving into this one looked like an animation of its own.
    const bool ready = s_paintedAt && now - s_paintedAt >= s_settleMs;
    if (!ready && now - s_shownAt < s_timeoutMs) return;
    if (!ready)                                     // (an empty page area may show now: logged)
        Log("transition: tab#%llu has not drawn after %lu ms, cover taken away", s_waitTab, (unsigned long)(now - s_shownAt));
    static const bool timed = GetEnvironmentVariableW(L"LYRA_PAGE_PERF", nullptr, 0) != 0;
    if (timed) Log("transition: tab#%llu covered for %lu ms (%lu until it had drawn)", s_waitTab, (unsigned long)(now - s_shownAt), (unsigned long)(s_paintedAt ? s_paintedAt - s_shownAt : 0));
    HideCover();
    // What is on screen now is the tab itself, drawn: its picture for the next time (and the
    // start page's for new tabs). Not yet: painting waits while it is taken, and tabs still move.
    SetTimer(g_hWnd, TIMER_TAB_PICTURE, 500, InWindowTimer<PictureWhenStill>);
}

void TransitionPrepare() {
    const Tab* a = ActiveTab();
    static DWORD last = 0;
    if (!a || g_closing || g_fullScreenView || IsIconic(g_hWnd)) return;
    if (GetTickCount() - last < 1200) return;
    // (the active tab's picture is recent enough anyway)
    if (auto had = s_pictures.find(a->id); had != s_pictures.end() && GetTickCount() - had->second.used < 1200) return;
    // (A menu, the suggestions or a tab's card over the page: not now, the screen has them too.)
    struct Look { RECT page; bool over; } look = { PageArea(), false };
    MapWindowPoints(g_hWnd, nullptr, (POINT*)&look.page, 2);
    EnumThreadWindows(GetCurrentThreadId(), [](HWND h, LPARAM lp) -> BOOL {
        Look& l = *(Look*)lp;
        RECT r, x;
        for (LyraWindow* w : AllWindows()) if (WindowHandle(w) == h) return TRUE;   // (another window beside or behind)
        if (IsWindowVisible(h) && GetWindowRect(h, &r) && IntersectRect(&x, &r, &l.page)) l.over = true;
        return !l.over;
    }, (LPARAM)&look);
    if (look.over) return;
    last = GetTickCount();
    CaptureLater(*a);
}

void TransitionPictureTaken(LPARAM lParam) {
    std::unique_ptr<Taken> k((Taken*)lParam);
    const Tab* a = ActiveTab();
    if (!k->pic.bmp || k->shot != s_shot || !a || a->id != k->id || g_closing) { Drop(*k); return; }
    Accept(*k);
}

HBITMAP TransitionPictureNow(const Tab& t) {
    if (t.hwnd && IsWindowVisible(t.hwnd)) Capture(t, false);
    ++s_shot;                                        // one still on its way would show the overview
    const Picture* p = PictureOf(t.id);
    return p ? p->bmp : nullptr;
}

HBITMAP TransitionPicture(unsigned long long tabId) {
    const Picture* p = PictureOf(tabId);
    const Tab* t = p ? nullptr : FindTab(tabId).get();
    if (t && (IsStartPageUrl(t->url) || s_fresh.count(tabId))) p = Fitting(&s_startPicture);
    return p ? p->bmp : nullptr;
}

void TransitionInput(const MSG& msg) {
    if (!s_waitTab || !CoverUp()) return;
    switch (msg.message) {
    case WM_MOUSEWHEEL: case WM_MOUSEHWHEEL: case WM_KEYDOWN: case WM_POINTERWHEEL: case WM_POINTERHWHEEL: break;
    case WM_LBUTTONDOWN: case WM_RBUTTONDOWN:
        if (msg.hwnd == g_hWnd) return;              // on the tabs or the toolbar
        break;
    default: return;
    }
    s_settleMs = 0;                                  // (what is drawn already shows now, the rest once it is)
    if (s_paintedAt) TransitionTick();
}

bool TransitionCovering() { return CoverUp(); }

void TransitionCancel() {
    if (s_waitTab || CoverUp()) HideCover();
    SwipeNavCancel();
}

void TransitionForget(unsigned long long tabId) {
    SwipeNavForget(tabId);                           // its pages' pictures for swiping
    s_fresh.erase(tabId);
    OverviewForget(tabId);
    auto it = s_pictures.find(tabId);
    if (it != s_pictures.end()) {
        FreePicture(it->second);
        s_pictures.erase(it);
    }
    if (s_waitTab == tabId) HideCover();
}

// The state of one window (ui/Windows.h).
LYRA_WINDOW_STATE(s_cover, s_waitTab, s_shownAt, s_fadeAt, s_paintedAt, s_repaints, s_timeoutMs, s_settleMs,
                  s_waitLoad);
