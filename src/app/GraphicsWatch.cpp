// Lyra - do the pages reach the screen? (see GraphicsWatch.h)
#include "app/GraphicsWatch.h"
#include "ui/Windows.h"
#include "app/Log.h"
#include "app/SafeMode.h"
#include "browser/Tab.h"
#include "browser/TabManager.h"
#include "browser/WebContext.h"
#include "core/Constants.h"
#include "core/Localization.h"
#include "core/Settings.h"
#include "core/StringUtils.h"
#include "ui/MainWindow.h"
#include "ui/Screenshot.h"

#include <WebKit/WKContextPrivate.h>
#include <WebKit/WKPagePrivate.h>
#include <d3d11.h>
#include <dxgi.h>
#include <string>
#include <vector>

namespace {

enum Way { kNormal, kPlainFrames, kNoCard, kGaveUp };
const char* const kWayNames[] = { "as usual", "frames copied to the window", "without the graphics card", "as usual" };

int   s_way = kNormal, s_startWay = kNormal;
bool  s_done = false;            // a page was seen on the screen this session (or nothing helps)
int   s_black = 0;               // looks in a row that found nothing of the page
int   s_tries = 0;               // looks that could not tell (window covered, minimised...)
int   s_gpuCrashes = 0;
DWORD s_expectedExit = 0;        // the GPU process Lyra itself stopped
DWORD s_lookedAt = 0;            // the colour the last look found

bool Env(const wchar_t* name) {
    wchar_t v[8] = {};
    return GetEnvironmentVariableW(name, v, ARRAYSIZE(v)) && v[0] == L'1';
}

void Look(UINT ms) { if (!s_done && g_appWnd) SetTimer(g_appWnd, TIMER_GRAPHICS_WATCH, ms, nullptr); }

int Distance(DWORD a, DWORD b) {
    return abs((int)(a >> 16 & 255) - (int)(b >> 16 & 255)) + abs((int)(a >> 8 & 255) - (int)(b >> 8 & 255)) + abs((int)(a & 255) - (int)(b & 255));
}

// Nothing to see in the page's area on the screen: 1 yes, 0 no, -1 cannot tell now.
int Empty(HWND view, DWORD& colour) {
    RECT r;
    if (!IsWindowVisible(view) || IsIconic(g_hWnd) || !GetWindowRect(view, &r)) return -1;
    const RECT screen = { GetSystemMetrics(SM_XVIRTUALSCREEN), GetSystemMetrics(SM_YVIRTUALSCREEN),
                          GetSystemMetrics(SM_XVIRTUALSCREEN) + GetSystemMetrics(SM_CXVIRTUALSCREEN),
                          GetSystemMetrics(SM_YVIRTUALSCREEN) + GetSystemMetrics(SM_CYVIRTUALSCREEN) };
    if (!IntersectRect(&r, &r, &screen)) return -1;
    InflateRect(&r, -12, -12);                                       // (rounded corners, scroll bars)
    const int w = r.right - r.left, h = r.bottom - r.top;
    if (w < 200 || h < 150) return -1;
    // Another window over the page: its colours say nothing.
    for (int y = 0; y <= 4; ++y)
        for (int x = 0; x <= 4; ++x) {
            const HWND at = WindowFromPoint({ r.left + (w - 1) * x / 4, r.top + (h - 1) * y / 4 });
            if (at != view && !IsChild(view, at)) return -1;
        }
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HDC from = GetDC(nullptr);
    if (!from) return -1;                                            // (the lock screen)
    HDC mem = CreateCompatibleDC(from);
    HBITMAP bmp = CreateDIBSection(from, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    int empty = -1;
    if (mem && bmp) {
        HGDIOBJ old = SelectObject(mem, bmp);
        if (BitBlt(mem, 0, 0, w, h, from, r.left, r.top, SRCCOPY)) {
            GdiFlush();
            const DWORD* px = (const DWORD*)bits;
            // Where nothing was drawn it need not be one colour to the bit (the window's material
            // may shine through), but only drawn things have edges, as every letter has.
            colour = px[(size_t)(h / 2) * w + w / 2] & 0xFFFFFF;
            int edges = 0;
            for (int y = 0; y < h && edges < 60; y += 2)
                for (int x = 2; x < w; x += 2)
                    if (Distance(px[(size_t)y * w + x], px[(size_t)y * w + x - 2]) > 48) ++edges;
            empty = edges < 60;
        }
        SelectObject(mem, old);
    }
    if (bmp) DeleteObject(bmp);
    if (mem) DeleteDC(mem);
    ReleaseDC(nullptr, from);
    return empty;
}

// For the log, and so for a bug report: what Direct3D says about the card.
void LogCard() {
    ID3D11Device* device = nullptr;
    D3D_FEATURE_LEVEL level = {};
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, &level, nullptr);
    std::string card = "?";
    if (SUCCEEDED(hr)) {
        IDXGIDevice* dxgi = nullptr;
        IDXGIAdapter* adapter = nullptr;
        if (SUCCEEDED(device->QueryInterface(__uuidof(IDXGIDevice), (void**)&dxgi))) {
            if (SUCCEEDED(dxgi->GetAdapter(&adapter))) {
                DXGI_ADAPTER_DESC d = {};
                adapter->GetDesc(&d);
                card = ToUtf8(d.Description);
                adapter->Release();
            }
            dxgi->Release();
        }
        device->Release();
    }
    Log("graphics: Direct3D 11 0x%08lx, feature level %x, %s", (unsigned long)hr, (unsigned)level, card.c_str());
}

void SetWay(int way) {
    s_way = way;
    const bool plain = way == kPlainFrames || way == kNoCard, noCard = way == kNoCard;
    SetEnvironmentVariableW(L"MYBROWSER_DISABLE_FLIP_PRESENT", plain ? L"1" : nullptr);
    // (Tiles painted on the CPU instead come with the next start: the web processes that run now
    // keep sending the GPU process what it has to paint, and WARP does that as well.)
    SetEnvironmentVariableW(L"MYBROWSER_SOFTWARE_RENDERING", noCard ? L"1" : nullptr);
    SetEnvironmentVariableW(L"MYBROWSER_DISABLE_D3D11_VIDEO", noCard ? L"1" : nullptr);
    s_black = s_tries = 0;
}

void NextWay(const char* why, int way) {
    if (s_way == s_startWay) LogCard();
    if (way >= kGaveUp) {
        // Not the way pages are drawn, then: as it was, and nothing is saved.
        SetWay(s_startWay);
        s_done = true;
        Log("graphics: %s; no way of drawing helped", why);
        return;
    }
    SetWay(way);
    Log("graphics: %s; pages are now drawn %s", why, kWayNames[way]);
}

// The engine starts a new one and the pages draw again, as after a crash.
void RestartGpuProcess() {
    Tab* t = ActiveTab();
    s_expectedExit = t && t->page ? (DWORD)WKPageGetGPUProcessIdentifier(t->page) : 0;
    if (!s_expectedExit) return;
    if (HANDLE process = OpenProcess(PROCESS_TERMINATE, FALSE, s_expectedExit)) {
        TerminateProcess(process, 0);
        CloseHandle(process);
    }
}

void PageSeen() {
    s_done = true;
    if (s_way == s_startWay) { Log("graphics: pages reach the screen (%s)", kWayNames[s_way]); return; }
    g_prefs.plainFrames = true;
    g_prefs.softwareRendering = s_way == kNoCard;
    SaveSettings();
    Log("graphics: pages reach the screen now (%s), kept for the next starts", kWayNames[s_way]);
    if (s_way == kNoCard)
        ShowToast(Tr(L"The graphics driver does not show pages: Lyra draws them without the graphics card (Settings > Performance)",
                     L"Драйвер видеокарты не показывает страницы: Lyra рисует их без видеокарты (Настройки > Производительность)"));
}

// How many characters of text the page should be showing in a colour other than the given one. Text that is
// hidden, transparent or outside the window does not count.
const char kTextJs[] =
    "(function(c){var n=0,k=0,b=document.body;if(!b)return 0;"
    "var w=document.createTreeWalker(b,4),r=document.createRange(),t;"
    "while(n<40&&k++<3000&&(t=w.nextNode())){var s=t.data.trim(),e=t.parentElement;if(s.length<2||!e)continue;"
    "r.selectNodeContents(t);var q=r.getBoundingClientRect();"
    "if(q.width<8||q.height<6||q.right<20||q.bottom<20||q.left>innerWidth-20||q.top>innerHeight-20)continue;"
    "if(e.checkVisibility&&!e.checkVisibility({opacityProperty:true,visibilityProperty:true}))continue;"
    "var m=getComputedStyle(e).color.match(/^rgba?\\((\\d+), (\\d+), (\\d+)(?:, ([\\d.]+))?/);"
    "if(!m||(m[4]!==undefined&&+m[4]<.3))continue;"
    "if(Math.abs(m[1]-(c>>16&255))+Math.abs(m[2]-(c>>8&255))+Math.abs(m[3]-(c&255))>90)n+=s.length;}"
    "return n;})(";

void OnText(WKTypeRef result, WKErrorRef, void* ctx) {
    if (s_done || (int)(intptr_t)ctx != s_way) return;
    const double n = result && WKGetTypeID(result) == WKDoubleGetTypeID() ? WKDoubleGetValue((WKDoubleRef)result) : 0;
    if (n < 10) { s_black = 0; return; }                             // (a page of one colour; the next one is looked at)
    if (++s_black < 3) { Look(1200); return; }
    char why[100];
    sprintf_s(why, "pages do not reach the screen (nothing but #%06lx there, with text on the page)", s_lookedAt);
    NextWay(why, s_way + 1);
    RestartGpuProcess();
    Look(3000);
}

void OnGpuCrash(WKContextRef, WKProcessID pid, WKProcessTerminationReason reason, const void*) {
    if ((DWORD)pid == s_expectedExit) return;
    Log("graphics: the GPU process %lu stopped (reason %d)", (unsigned long)pid, (int)reason);
    // Later in the session it is one page's or video's doing, and the engine starts it again. Before
    // any page has been seen it will not get better by itself; the third stop closes the pages too.
    if (s_done || ++s_gpuCrashes < 2) return;
    s_gpuCrashes = 0;
    NextWay("the GPU process keeps stopping", s_way < kNoCard ? kNoCard : kGaveUp);
    Look(4000);
}

}  // namespace

void GraphicsWatchInit() {
    s_way = s_startWay = Env(L"MYBROWSER_SOFTWARE_RENDERING") ? kNoCard : Env(L"MYBROWSER_DISABLE_FLIP_PRESENT") ? kPlainFrames : kNormal;
    WKContextClientV4 client = {};
    client.base.version = 4;
    client.gpuProcessDidCrashWithDetails = OnGpuCrash;
    WKContextSetClient(g_context, &client.base);
}

void GraphicsWatchPageLoaded(const Tab& t) {
    if (!s_done && &t == ActiveTab()) { s_tries = 0; Look(1500); }
}

void GraphicsWatchTimer() {
    KillTimer(g_appWnd, TIMER_GRAPHICS_WATCH);
    if (s_done) return;
    Tab* t = ActiveTab();
    if (!t || !t->page || !t->hwnd || t->loading) return;            // (its load ends in another look)
    DWORD colour = 0;
    const int empty = Empty(t->hwnd, colour);
    if (empty < 0) { if (++s_tries < 60) Look(s_tries < 10 ? 2000 : 10000); return; }
    if (!empty) { PageSeen(); return; }
    s_lookedAt = colour;
    WKStringRef js = WKStringCreateWithUTF8CString((kTextJs + std::to_string(colour) + ")").c_str());
    WKPageEvaluateJavaScriptInMainFrame(t->page, js, (void*)(intptr_t)s_way, OnText);
    WKRelease(js);
}
