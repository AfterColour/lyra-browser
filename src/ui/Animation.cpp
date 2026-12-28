// Lyra — часы анимаций: кадры в такт обновлению экрана, плавное приближение к цели.
#include "ui/Animation.h"
#include "ui/Windows.h"
#include "app/Log.h"
#include "browser/SplitView.h"
#include "ui/TabDrag.h"
#include "core/Constants.h"
#include "core/Settings.h"
#include "ui/Chrome.h"
#include "ui/MainWindow.h"
#include "ui/SwipeNav.h"
#include "ui/Sidebar.h"
#include "browser/Touchpad.h"

#include <dxgi.h>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

static std::thread             s_thread;
static std::mutex              s_lock;
static std::condition_variable s_wake;
static bool                    s_running = false;     // frames wanted (guarded by s_lock)
static bool                    s_quit = false;
static std::atomic<HWND>       s_wnd { nullptr };     // the window that asked last: its display gives the pace
static std::atomic<bool>       s_posted { false };    // a frame message is waiting in the queue
static bool                    s_fresh = true;        // no frame yet since the clock started
static std::vector<bool (*)()> s_tickers;             // (main thread only)

void AnimAddTicker(bool (*tick)()) {
    if (std::find(s_tickers.begin(), s_tickers.end(), tick) == s_tickers.end()) s_tickers.push_back(tick);
    AnimRequest();
}

// Time as the animations see it. While frames run it stands still between them: every part of a
// frame is drawn for the same moment, the refresh the frame was started by (not the moment its
// message got its turn, which comes and goes by a few ms). Time the window was busy (a new tab, a
// layout) is left out (s_lag), so a movement goes on from where it was instead of jumping ahead.
static double s_frameAt = 0;                          // the current frame, real time in ms
static double s_lag = 0;                              // what was left out so far
static std::atomic<double> s_refreshAt { 0 };         // the last refresh of the display (the clock's thread)

static double RealMs() {
    static const double perMs = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return (double)f.QuadPart / 1000.0; }();
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return (double)now.QuadPart / perMs;
}

double AnimMs() { return (s_running ? s_frameAt : RealMs()) - s_lag; }

// The vertical blank of the display the window is on. DwmFlush (used before) waits for the next
// composition, which DWM runs only when something changed: on a 240 Hz display the clock ticked at
// about 105 Hz even with nothing else to do. IDXGIOutput::WaitForVBlank follows the display.
class VBlankClock {
public:
    ~VBlankClock() { Release(); }
    // False when there is no output to wait on (then DwmFlush).
    bool Wait() {
        const HWND wnd = s_wnd;
        HMONITOR mon = wnd ? MonitorFromWindow(wnd, MONITOR_DEFAULTTOPRIMARY) : MonitorFromPoint({ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
        if (mon != m_monitor) { Release(); Find(mon); }
        return m_output && SUCCEEDED(m_output->WaitForVBlank());
    }
private:
    void Release() { if (m_output) { m_output->Release(); m_output = nullptr; } m_monitor = nullptr; }
    void Find(HMONITOR mon) {
        m_monitor = mon;
        using CreateFactory = HRESULT(WINAPI*)(REFIID, void**);
        static HMODULE dxgi = LoadLibraryW(L"dxgi.dll");
        static auto create = dxgi ? (CreateFactory)GetProcAddress(dxgi, "CreateDXGIFactory1") : nullptr;
        IDXGIFactory1* factory = nullptr;
        if (!create || FAILED(create(__uuidof(IDXGIFactory1), (void**)&factory))) return;
        IDXGIAdapter1* adapter = nullptr;
        for (UINT a = 0; !m_output && factory->EnumAdapters1(a, &adapter) != DXGI_ERROR_NOT_FOUND; ++a) {
            IDXGIOutput* out = nullptr;
            for (UINT o = 0; adapter->EnumOutputs(o, &out) != DXGI_ERROR_NOT_FOUND; ++o) {
                DXGI_OUTPUT_DESC d;
                if (!m_output && SUCCEEDED(out->GetDesc(&d)) && d.Monitor == mon) { m_output = out; continue; }
                out->Release();
            }
            adapter->Release();
        }
        factory->Release();
    }
    IDXGIOutput* m_output = nullptr;
    HMONITOR m_monitor = nullptr;
};

// Waits for each display refresh while frames are wanted and posts one frame message at a time,
// so a busy UI thread never gets a backlog of frames.
static void ClockThread() {
    VBlankClock vblank;
    int slow = 0;
    for (;;) {
        {
            std::unique_lock<std::mutex> lock(s_lock);
            s_wake.wait(lock, [] { return s_running || s_quit; });
            if (s_quit) return;
        }
        const ULONGLONG t0 = GetTickCount64();
        bool waited = slow < 3 && vblank.Wait();
        if (waited && GetTickCount64() - t0 > 250) ++slow;   // vblanks not coming (display asleep): DwmFlush from now on
        if (!waited && FAILED(DwmFlush())) Sleep(7);          // no composition: ~144 Hz fallback
        s_refreshAt = RealMs();
        const bool posted = !s_posted.exchange(true) && g_appWnd;
        if (posted) PostMessageW(g_appWnd, WM_APP_ANIM_FRAME, 0, 0);
        // LYRA_ANIM_FPS=1: the clock itself - how often the waits return, how long the longest
        // took, and how many ticks found the previous frame still waiting in the queue.
        static const bool clockLog = [] { wchar_t v[4] = {}; return GetEnvironmentVariableW(L"LYRA_ANIM_FPS", v, 4) && v[0] == L'1'; }();
        if (clockLog) {
            static LARGE_INTEGER s_t0 = {}, s_prev = {};
            static int s_ticks = 0, s_skipped = 0;
            static double s_maxGap = 0;
            LARGE_INTEGER now, f;
            QueryPerformanceCounter(&now);
            QueryPerformanceFrequency(&f);
            if (s_prev.QuadPart) s_maxGap = std::max(s_maxGap, (double)(now.QuadPart - s_prev.QuadPart) * 1000.0 / f.QuadPart);
            s_prev = now;
            if (!s_t0.QuadPart) s_t0 = now;
            ++s_ticks;
            if (!posted) ++s_skipped;
            if (now.QuadPart - s_t0.QuadPart >= f.QuadPart) {
                Log("anim clock: %d ticks/s (%s), longest %.1f ms, %d with the last frame still queued", s_ticks, waited ? "vblank" : "DwmFlush", s_maxGap, s_skipped);
                s_t0 = now; s_ticks = 0; s_skipped = 0; s_maxGap = 0;
            }
        }
    }
}

void AnimRequest() {
    s_wnd = g_hWnd;
    std::lock_guard<std::mutex> lock(s_lock);
    if (s_quit) return;
    if (!s_running) { s_fresh = true; s_frameAt = RealMs(); }   // the first frame after a pause: one refresh later
    s_running = true;
    if (!s_thread.joinable()) s_thread = std::thread(ClockThread);
    s_wake.notify_one();
}

// One refresh of the display the window is on, in seconds (looked up again every few seconds:
// the window may move to another display).
static float DisplayFrameSeconds() {
    static float s_dt = 1.f / 60.f;
    static ULONGLONG s_at = 0;
    if (!s_at || GetTickCount64() - s_at > 3000) {
        s_at = GetTickCount64();
        MONITORINFOEXW mi = {};
        mi.cbSize = sizeof(mi);
        DEVMODEW dm = {};
        dm.dmSize = sizeof(dm);
        if (s_wnd && GetMonitorInfoW(MonitorFromWindow(s_wnd, MONITOR_DEFAULTTONEAREST), &mi) &&
            EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency > 1)
            s_dt = 1.f / (float)dm.dmDisplayFrequency;
    }
    return s_dt;
}

void AnimOnFrame() {
    s_posted = false;
    LARGE_INTEGER now, freq;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);
    const double refresh = DisplayFrameSeconds() * 1000.0;
    const double at = std::max(s_frameAt, std::min(s_refreshAt.load(), RealMs()));
    const double gap = at - s_frameAt;
    // One long gap is the window having been busy: not shown as a jump. Several in a row are a slow
    // computer: there the movement keeps its speed.
    static bool s_gapBefore = false;
    const bool longGap = gap > std::max(30.0, refresh * 2.5);
    const double step = s_fresh || (longGap && !s_gapBefore) ? refresh : std::min(gap, 50.0);
    s_gapBefore = longGap && !s_fresh;
    s_fresh = false;
    s_lag += std::max(0.0, gap - step);
    s_frameAt = std::max(at, s_frameAt + std::min(step, gap));
    const float dt = (float)(step / 1000.0);
    static float s_realGap = 0;
    s_realGap = (float)(gap / 1000.0);
    bool more = SettingsAnimStep(dt);
    more = TouchpadAnimStep(dt) || more;
    EachWindow([&] {
        if (!g_hWnd) return;
        const bool steps[] = { ChromeAnimStep(dt), SplitAnimStep(dt), TabDragAnimStep(dt), SwipeNavAnimStep(dt), SidebarAnimStep(dt) };
        for (bool s : steps) more = more || s;
        for (size_t i = 0; i < s_tickers.size();) {           // (a ticker may add another: index, not iterator)
            bool (*tick)() = s_tickers[i];
            if (tick()) { more = true; ++i; }
            else {
                auto it = std::find(s_tickers.begin(), s_tickers.end(), tick);
                if (it != s_tickers.end()) s_tickers.erase(it);
            }
        }
    });
    // LYRA_ANIM_FPS=1: the animation clock's frames per second and longest gap, about every second
    // while something moves (tabs.log).
    static const bool fpsLog = [] { wchar_t v[4] = {}; return GetEnvironmentVariableW(L"LYRA_ANIM_FPS", v, 4) && v[0] == L'1'; }();
    if (fpsLog) {
        static LARGE_INTEGER s_winStart = {};
        static int s_frames = 0;
        static float s_maxDt = 0;
        static double s_work = 0, s_dtSum = 0;
        LARGE_INTEGER end;
        QueryPerformanceCounter(&end);
        if (!s_winStart.QuadPart) s_winStart = now;
        ++s_frames;
        s_maxDt = std::max(s_maxDt, s_realGap);
        s_dtSum += s_realGap;                                 // (frames/s while running: pauses do not count)
        s_work += (double)(end.QuadPart - now.QuadPart) * 1000.0 / (double)freq.QuadPart;
        const double span = (double)(now.QuadPart - s_winStart.QuadPart) / (double)freq.QuadPart;
        if (span >= 1.0) {
            Log("anim: %.0f frames/s while running (%d frames), longest gap %.1f ms, steps %.2f ms a frame",
                s_dtSum > 0 ? s_frames / s_dtSum : 0.0, s_frames, s_maxDt * 1000.f, s_work / s_frames);
            s_winStart = now; s_frames = 0; s_maxDt = 0; s_work = 0; s_dtSum = 0;
        }
    }
    if (!more) {
        {
            std::lock_guard<std::mutex> lock(s_lock);
            s_running = false;
        }
        EachWindow([] { if (g_hWnd) ChromeRepaintFastPieces(); });                    // the still picture, at full quality (Mica)
    }
    // The pieces this frame changed, painted now: WM_PAINT comes only once the queue is empty,
    // so with the pointer moving (or a page sending messages) frames went by unpainted - the
    // chrome painted 90 times a second while the clock ran at 170-240.
    EachWindow([] { if (g_hWnd) UpdateWindow(g_hWnd); });
}

bool AnimRunning() {
    std::lock_guard<std::mutex> lock(s_lock);
    return s_running;
}

void AnimShutdown() {
    {
        std::lock_guard<std::mutex> lock(s_lock);
        s_quit = true;
        s_wake.notify_one();
    }
    if (s_thread.joinable()) s_thread.join();
}

bool AnimTabsEnabled()  { return g_prefs.animations && g_prefs.animTabs; }
bool AnimHoverEnabled() { return g_prefs.animations && g_prefs.animHover; }

float AnimFactor(float dt, float tauMs) {
    const float tau = tauMs / 1000.f * 100.f / (float)std::max(25, g_prefs.animSpeed);
    return 1.f - std::exp(-dt / std::max(0.001f, tau));
}

// ----------------------------------------------------------------------------
//  Popups unfolding
// ----------------------------------------------------------------------------
namespace {
struct Reveal {
    HWND hwnd;
    RECT full;                       // final window rectangle (screen)
    double start;
};
std::vector<Reveal> s_reveals;
constexpr DWORD kRevealMs = 150;

// The window itself grows from its top edge (its contents stay where they are: every popup lays
// out from the top). Growing the window, not cutting it with a region, keeps DWM's rounded
// corners, border and shadow on the visible part - with a region they showed at the full size
// at once, an empty plate under the unfolding menu.
void SetRevealHeight(const Reveal& r, int h) {
    SetWindowPos(r.hwnd, nullptr, 0, 0, r.full.right - r.full.left, h,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
}

bool RevealTick() {                                      // (on the frame clock)
    const double now = AnimMs();
    for (size_t i = 0; i < s_reveals.size();) {
        Reveal& r = s_reveals[i];
        const float t = std::min(1.f, (float)(now - r.start) / (float)kRevealMs * ((float)std::max(25, g_prefs.animSpeed) / 100.f));
        const float e = 1.f - (1.f - t) * (1.f - t) * (1.f - t);        // ease-out
        const int fullH = r.full.bottom - r.full.top;
        const int h = std::max(1, (int)std::lround(fullH * (0.35f + 0.65f * e)));
        if (IsWindow(r.hwnd)) {
            SetRevealHeight(r, t >= 1.f ? fullH : h);
            UpdateWindow(r.hwnd);                                         // the new strip now, not after the next step
        }
        if (t >= 1.f || !IsWindow(r.hwnd)) s_reveals.erase(s_reveals.begin() + i);
        else ++i;
    }
    return !s_reveals.empty();
}
}  // namespace

void PopupReveal(HWND popup) {
    if (!popup || !g_prefs.animations || !AnimHoverEnabled()) return;
    PopupRevealStop(popup);
    Reveal r;
    r.hwnd = popup;
    GetWindowRect(popup, &r.full);
    r.start = AnimMs();
    s_reveals.push_back(r);
    SetRevealHeight(r, std::max(1, (int)((r.full.bottom - r.full.top) * 0.35f)));
    AnimAddTicker(RevealTick);
}

void PopupRevealStop(HWND popup) {
    for (size_t i = 0; i < s_reveals.size(); ++i) {
        if (s_reveals[i].hwnd != popup) continue;
        if (IsWindow(popup)) SetRevealHeight(s_reveals[i], s_reveals[i].full.bottom - s_reveals[i].full.top);
        s_reveals.erase(s_reveals.begin() + i);
        break;
    }
}

void PopupShowBegin(HWND popup) {
    const BOOL cloak = TRUE;
    DwmSetWindowAttribute(popup, 13 /* DWMWA_CLOAK */, &cloak, sizeof(cloak));
}

void PopupShowEnd(HWND popup) {
    UpdateWindow(popup);                 // WM_PAINT now, while still cloaked
    PopupReveal(popup);
    const BOOL cloak = FALSE;
    DwmSetWindowAttribute(popup, 13 /* DWMWA_CLOAK */, &cloak, sizeof(cloak));
}

// ----------------------------------------------------------------------------
//  Popups fading out
// ----------------------------------------------------------------------------
namespace {
struct Ghost {
    HWND hwnd;
    HDC dc;
    HBITMAP bmp, old;
    double start;
};
std::vector<Ghost> s_ghosts;
constexpr DWORD kFadeMs = 140;

void FreeGhost(Ghost& g) {
    if (IsWindow(g.hwnd)) DestroyWindow(g.hwnd);
    SelectObject(g.dc, g.old);
    DeleteObject(g.bmp);
    DeleteDC(g.dc);
}

LRESULT CALLBACK GhostProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        for (auto& g : s_ghosts)
            if (g.hwnd == h) {
                RECT r;
                GetClientRect(h, &r);
                BitBlt(dc, 0, 0, r.right, r.bottom, g.dc, 0, 0, SRCCOPY);
            }
        EndPaint(h, &ps);
        return 0;
    }
    if (m == WM_NCHITTEST) return HTTRANSPARENT;
    if (m == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcW(h, m, w, l);
}

bool GhostTick() {                                       // (on the frame clock)
    const double now = AnimMs();
    for (size_t i = 0; i < s_ghosts.size();) {
        Ghost& g = s_ghosts[i];
        const float t = std::min(1.f, (float)(now - g.start) / (float)kFadeMs * ((float)std::max(25, g_prefs.animSpeed) / 100.f));
        const float e = t * t;                                            // ease-in: leaves quickly at the end
        if (t >= 1.f || !IsWindow(g.hwnd)) { FreeGhost(g); s_ghosts.erase(s_ghosts.begin() + i); continue; }
        SetLayeredWindowAttributes(g.hwnd, 0, (BYTE)std::lround(255.f * (1.f - e)), LWA_ALPHA);
        ++i;
    }
    return !s_ghosts.empty();
}

bool Windows11() {
    static const bool yes = [] {
        using Fn = LONG(WINAPI*)(OSVERSIONINFOW*);
        auto fn = (Fn)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
        OSVERSIONINFOW v = { sizeof(v) };
        return fn && fn(&v) == 0 && v.dwBuildNumber >= 22000;
    }();
    return yes;
}
}  // namespace

bool PopupRevealing(HWND popup) {
    for (auto& r : s_reveals) if (r.hwnd == popup) return true;
    return false;
}

void PopupFadeOut(HWND popup) {
    if (!popup || !IsWindow(popup) || !IsWindowVisible(popup) || !g_prefs.animations || !AnimHoverEnabled()) return;
    RECT wr;
    GetWindowRect(popup, &wr);
    const int w = wr.right - wr.left, h = wr.bottom - wr.top;
    if (w <= 0 || h <= 0 || w > 4000 || h > 4000) return;
    // Still unfolding: the visible part only would be wrong to copy whole; it just goes.
    for (auto& r : s_reveals) if (r.hwnd == popup) return;

    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc = { sizeof(wc) };
        wc.lpfnWndProc = GhostProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"LyraPopupGhost";
        RegisterClassExW(&wc);
        registered = true;
    }
    Ghost g = {};
    HDC screen = GetDC(nullptr);
    g.dc = CreateCompatibleDC(screen);
    g.bmp = CreateCompatibleBitmap(screen, w, h);
    ReleaseDC(nullptr, screen);
    g.old = (HBITMAP)SelectObject(g.dc, g.bmp);
    if (!PrintWindow(popup, g.dc, 2 /* PW_RENDERFULLCONTENT */)) {
        SelectObject(g.dc, g.old); DeleteObject(g.bmp); DeleteDC(g.dc);
        return;
    }
    g.hwnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                             L"LyraPopupGhost", L"", WS_POPUP, wr.left, wr.top, w, h,
                             GetWindow(popup, GW_OWNER), nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!g.hwnd) { SelectObject(g.dc, g.old); DeleteObject(g.bmp); DeleteDC(g.dc); return; }
    SetLayeredWindowAttributes(g.hwnd, 0, 255, LWA_ALPHA);
    if (Windows11()) {                                   // the popup's own rounded corners (DWMWCP_ROUND: 8 px)
        const int d = MulDiv(16, (int)GetDpiForWindow(popup), 96) + 1;
        SetWindowRgn(g.hwnd, CreateRoundRectRgn(0, 0, w + 1, h + 1, d, d), FALSE);
    }
    g.start = AnimMs();
    s_ghosts.push_back(g);
    // Right below the popup: it shows the same picture until the popup goes, then fades.
    SetWindowPos(g.hwnd, popup, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    UpdateWindow(g.hwnd);
    AnimAddTicker(GhostTick);
}

void PopupShow(HWND popup, bool activate) {
    PopupShowBegin(popup);
    ShowWindow(popup, activate ? SW_SHOW : SW_SHOWNA);
    PopupShowEnd(popup);
}

// The state of one window (ui/Windows.h).
LYRA_WINDOW_STATE(s_tickers);
