// Lyra — жесты мышью: зажать правую кнопку и провести (назад, вперёд, обновить, закрыть вкладку…).
//
// A thread mouse hook takes the right button press over a page view before WebKit sees it and
// follows the mouse (the view gets the capture). Every stretch of S(24) or more in one main
// direction adds L/R/U/D to the stroke (a repeat of the last one adds nothing). On release a known
// stroke runs its action; no stroke at all gives the page its right click after all.
#include "ui/MouseGestures.h"
#include "app/Log.h"
#include "browser/Tab.h"
#include "browser/TabManager.h"
#include "core/Constants.h"
#include "core/Localization.h"
#include "core/Settings.h"
#include "ui/Commands.h"
#include "ui/Draw.h"
#include "ui/MainWindow.h"
#include "ui/Theme.h"

namespace {

struct Gesture {
    const char* stroke;
    const wchar_t *en, *ru, *glyph;
    void (*run)();
};
const Gesture kGestures[] = {
    { "L",  L"Back",               L"Назад",                   L"", [] { GoBack(); } },
    { "R",  L"Forward",            L"Вперёд",                  L"", [] { GoForward(); } },
    { "UD", L"Reload",             L"Обновить",                L"", [] { ReloadActive(false); } },
    { "D",  L"New tab",            L"Новая вкладка",           L"", [] { RunCommand(CMD_NEWTAB); } },
    { "DR", L"Close tab",          L"Закрыть вкладку",         L"", [] { RunCommand(CMD_CLOSETAB); } },
    { "UL", L"Reopen closed tab",  L"Вернуть закрытую вкладку", L"", [] { RunCommand(CMD_REOPENTAB); } },
};

HHOOK s_hook = nullptr;
bool s_tracking = false;
HWND s_view = nullptr;
POINT s_start = {}, s_anchor = {};
std::string s_stroke;
std::vector<POINT> s_trail;          // screen points
HWND s_overlay = nullptr;
RECT s_overlayRc = {};
const Gesture* s_pending = nullptr;  // runs right after the hook returns
POINT s_replayAt = {};               // client point of a right click handed back to the page
std::unique_ptr<Font> s_font, s_glyphFont;
bool s_test = false;                 // LYRA_TEST_GESTURES: the button state comes from the test
bool s_feeding = false;              // a test message is going through the hook (real ones are ignored)

const Gesture* Find(const std::string& stroke) {
    for (auto& g : kGestures)
        if (stroke == g.stroke) return &g;
    return nullptr;
}

Tab* TabOfWindow(HWND hwnd) {
    for (auto& t : g_tabs)
        if (t->state == TabState::Live && t->hwnd && (t->hwnd == hwnd || IsChild(t->hwnd, hwnd))) return t.get();
    return nullptr;
}

// ---- the trail -----------------------------------------------------------------------------

LRESULT CALLBACK OverlayProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NCHITTEST) return HTTRANSPARENT;
    return DefWindowProcW(h, m, w, l);
}

void DrawOverlay() {
    if (!s_view) return;
    if (!s_overlay) {
        static bool registered = false;
        if (!registered) {
            WNDCLASSW wc = {};
            wc.lpfnWndProc = OverlayProc;
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.lpszClassName = L"LyraGestureTrail";
            RegisterClassW(&wc);
            registered = true;
        }
        GetWindowRect(s_view, &s_overlayRc);
        s_overlay = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
                                    L"LyraGestureTrail", L"", WS_POPUP, s_overlayRc.left, s_overlayRc.top,
                                    s_overlayRc.right - s_overlayRc.left, s_overlayRc.bottom - s_overlayRc.top,
                                    g_hWnd, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!s_overlay) return;
        if (!s_font) {
            s_font = std::make_unique<Font>(L"Segoe UI", S(13), FontStyleRegular, UnitPixel);
            s_glyphFont = std::make_unique<Font>(L"Segoe Fluent Icons", S(14), FontStyleRegular, UnitPixel);
        }
    }
    const int w = s_overlayRc.right - s_overlayRc.left, h = s_overlayRc.bottom - s_overlayRc.top;
    if (w <= 0 || h <= 0) return;
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HDC screen = GetDC(nullptr);
    HBITMAP dib = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib) { ReleaseDC(nullptr, screen); return; }
    {
        Bitmap canvas(w, h, w * 4, PixelFormat32bppPARGB, (BYTE*)bits);
        Graphics g(&canvas);
        g.SetSmoothingMode(SmoothingModeHighQuality);
        g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        g.Clear(Color(0, 0, 0, 0));
        const Gesture* known = Find(s_stroke);
        const Color line = known ? Color(230, 76, 141, 255) : Color(170, 128, 128, 136);
        std::vector<PointF> pts;
        for (auto& p : s_trail) pts.emplace_back((REAL)(p.x - s_overlayRc.left), (REAL)(p.y - s_overlayRc.top));
        if (pts.size() >= 2) {
            Pen halo(Color(90, 255, 255, 255), S(7));
            halo.SetLineJoin(LineJoinRound);
            halo.SetStartCap(LineCapRound);
            halo.SetEndCap(LineCapRound);
            g.DrawLines(&halo, pts.data(), (INT)pts.size());
            Pen pen(line, S(4));
            pen.SetLineJoin(LineJoinRound);
            pen.SetStartCap(LineCapRound);
            pen.SetEndCap(LineCapRound);
            g.DrawLines(&pen, pts.data(), (INT)pts.size());
        }
        if (known && !pts.empty()) {
            // The action's name in a pill by the cursor (kept inside the page).
            const std::wstring text = Tr(known->en, known->ru);
            RectF tr;
            g.MeasureString(text.c_str(), -1, s_font.get(), PointF(0, 0), &tr);
            const float pillH = S(32), pillW = S(14) + S(18) + S(8) + tr.Width + S(14);
            float x = pts.back().X + S(16), y = pts.back().Y + S(16);
            x = std::max(S(4), std::min(x, w - pillW - S(4)));
            y = std::max(S(4), std::min(y, h - pillH - S(4)));
            const RectF pill(x, y, pillW, pillH);
            FillRound(g, Color(235, 37, 39, 44), pill, pillH / 2);
            DrawGlyph(g, known->glyph, RectF(x + S(14), y, S(18), pillH), Color(255, 255, 255, 255), s_glyphFont.get());
            SolidBrush tb(Color(255, 240, 240, 240));
            StringFormat sf;
            sf.SetLineAlignment(StringAlignmentCenter);
            g.DrawString(text.c_str(), -1, s_font.get(), RectF(x + S(14) + S(18) + S(8), y, tr.Width + S(4), pillH), &sf, &tb);
        }
    }
    HDC mem = CreateCompatibleDC(screen);
    HGDIOBJ old = SelectObject(mem, dib);
    POINT dst = { s_overlayRc.left, s_overlayRc.top }, src = { 0, 0 };
    SIZE size = { w, h };
    BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    UpdateLayeredWindow(s_overlay, screen, &dst, &size, mem, &src, 0, &bf, ULW_ALPHA);
    SelectObject(mem, old);
    DeleteDC(mem);
    DeleteObject(dib);
    ReleaseDC(nullptr, screen);
    ShowWindow(s_overlay, SW_SHOWNOACTIVATE);
}

void HideOverlay() {
    if (s_overlay) DestroyWindow(s_overlay);
    s_overlay = nullptr;
}

// ---- tracking ------------------------------------------------------------------------------

void Stop() {
    s_tracking = false;
    if (GetCapture() == s_view) ReleaseCapture();
    HideOverlay();
    s_trail.clear();
}

void CALLBACK RunPending(HWND, UINT, UINT_PTR id, DWORD) {
    KillTimer(nullptr, id);
    if (const Gesture* g = s_pending) {
        s_pending = nullptr;
        Log("gesture %s: %ls", g->stroke, g->en);
        g->run();
    }
}

// No stroke: the page gets its right click after all (WebKit reads the button from wParam).
void CALLBACK ReplayClick(HWND, UINT, UINT_PTR id, DWORD) {
    KillTimer(nullptr, id);
    HWND view = s_view;
    if (!view || !IsWindow(view) || !TabOfWindow(view)) return;
    const LPARAM at = MAKELPARAM(s_replayAt.x, s_replayAt.y);
    SendMessageW(view, WM_RBUTTONDOWN, MK_RBUTTON, at);
    SendMessageW(view, WM_RBUTTONUP, 0, at);
}

void Track(POINT pt) {
    const LONG step = (LONG)S(24);
    const LONG dx = pt.x - s_anchor.x, dy = pt.y - s_anchor.y;
    if (std::abs(dx) < step && std::abs(dy) < step) {
        if (!s_stroke.empty()) { s_trail.push_back(pt); DrawOverlay(); }
        return;
    }
    const char dir = std::abs(dx) > std::abs(dy) ? (dx < 0 ? 'L' : 'R') : (dy < 0 ? 'U' : 'D');
    if (s_stroke.empty() || s_stroke.back() != dir) {
        if (s_stroke.size() < 8) s_stroke += dir;
        else s_stroke = "?";                       // scribbling: nothing runs
    }
    s_anchor = pt;
    if (s_trail.empty()) s_trail.push_back(s_start);
    s_trail.push_back(pt);
    DrawOverlay();
}

LRESULT CALLBACK MouseHook(int code, WPARAM wParam, LPARAM lParam) {
    if (code != HC_ACTION) return CallNextHookEx(s_hook, code, wParam, lParam);
    const MOUSEHOOKSTRUCT* m = (const MOUSEHOOKSTRUCT*)lParam;
    if (s_test && !s_feeding) return CallNextHookEx(s_hook, code, wParam, lParam);
    if (!s_tracking) {
        if (wParam == WM_RBUTTONDOWN && g_prefs.mouseGestures && !(GetKeyState(VK_CONTROL) & 0x8000) &&
            !(GetKeyState(VK_SHIFT) & 0x8000) && !(GetKeyState(VK_MENU) & 0x8000) && !(GetKeyState(VK_LBUTTON) & 0x8000) &&
            m->wHitTestCode == HTCLIENT && TabOfWindow(m->hwnd)) {
            s_tracking = true;
            s_view = m->hwnd;
            s_start = s_anchor = m->pt;
            s_stroke.clear();
            s_trail.clear();
            SetCapture(s_view);
            return 1;
        }
        return CallNextHookEx(s_hook, code, wParam, lParam);
    }
    switch (wParam) {
    case WM_MOUSEMOVE:
        if (!s_test && !(GetAsyncKeyState(VK_RBUTTON) & 0x8000)) { Stop(); break; }   // released where we did not see it
        Track(m->pt);
        return 1;
    case WM_RBUTTONUP: {
        Track(m->pt);
        const std::string stroke = s_stroke;
        Stop();
        if (stroke.empty()) {
            s_replayAt = m->pt;
            ScreenToClient(s_view, &s_replayAt);
            SetTimer(nullptr, 0, 0, ReplayClick);
        } else if (const Gesture* g = Find(stroke)) {
            s_pending = g;
            SetTimer(nullptr, 0, 0, RunPending);
        } else
            Log("gesture %s: none", stroke.c_str());
        return 1;
    }
    case WM_LBUTTONDOWN: case WM_MBUTTONDOWN: case WM_XBUTTONDOWN:
        Stop();                                    // another button: the gesture is off
        return 1;
    case WM_MOUSEWHEEL: case WM_MOUSEHWHEEL:
        return 1;
    default:
        break;
    }
    return CallNextHookEx(s_hook, code, wParam, lParam);
}

// Developer test: LYRA_TEST_GESTURES=<stroke>,<stroke>,... ("0" = a plain right click) feeds the
// hook made-up mouse messages over the open tab's view, one stroke every 2 s, 3 s after start.
std::vector<std::string> s_testStrokes;
size_t s_testIndex = 0;
struct TestStep { UINT msg; POINT pt; };
std::vector<TestStep> s_testSteps;
size_t s_testStep = 0;

void Feed(UINT msg, POINT pt) {
    Tab* t = ActiveTab();
    if (!t || !t->hwnd) return;
    MOUSEHOOKSTRUCT m = {};
    m.pt = pt;
    m.hwnd = t->hwnd;
    m.wHitTestCode = HTCLIENT;
    s_feeding = true;
    MouseHook(HC_ACTION, msg, (LPARAM)&m);
    s_feeding = false;
}

void CALLBACK TestStepTimer(HWND, UINT, UINT_PTR id, DWORD) {
    if (s_testStep >= s_testSteps.size()) { KillTimer(nullptr, id); return; }
    const TestStep st = s_testSteps[s_testStep++];
    Feed(st.msg, st.pt);
}

void CALLBACK TestStrokeTimer(HWND, UINT, UINT_PTR id, DWORD) {
    if (s_testIndex >= s_testStrokes.size()) { KillTimer(nullptr, id); return; }
    const std::string stroke = s_testStrokes[s_testIndex++];
    Tab* t = ActiveTab();
    if (!t || !t->hwnd) return;
    RECT r;
    GetWindowRect(t->hwnd, &r);
    POINT p = { (r.left + r.right) / 2, (r.top + r.bottom) / 2 };
    s_testSteps.clear();
    s_testStep = 0;
    s_testSteps.push_back({ WM_RBUTTONDOWN, p });
    if (stroke != "0")
        for (char c : stroke)
            for (int i = 0; i < 8; ++i) {
                p.x += c == 'L' ? -(LONG)S(8) : c == 'R' ? (LONG)S(8) : 0;
                p.y += c == 'U' ? -(LONG)S(8) : c == 'D' ? (LONG)S(8) : 0;
                s_testSteps.push_back({ WM_MOUSEMOVE, p });
            }
    for (int i = 0; i < 40; ++i) s_testSteps.push_back({ WM_MOUSEMOVE, p });   // a hold, for a screenshot
    s_testSteps.push_back({ WM_RBUTTONUP, p });
    Log("gesture test: %s", stroke.c_str());
    SetTimer(nullptr, 0, 20, TestStepTimer);
}

} // namespace

void MouseGesturesInit() {
    if (!s_hook) s_hook = SetWindowsHookExW(WH_MOUSE, MouseHook, nullptr, GetCurrentThreadId());
    char env[256] = {};
    if (GetEnvironmentVariableA("LYRA_TEST_GESTURES", env, sizeof(env))) {
        s_test = true;
        std::string list = env, item;
        for (char c : list + ",") {
            if (c == ',') { if (!item.empty()) s_testStrokes.push_back(item); item.clear(); }
            else item += c;
        }
        SetTimer(nullptr, 0, 3000, [](HWND, UINT, UINT_PTR id, DWORD) {
            KillTimer(nullptr, id);
            TestStrokeTimer(nullptr, 0, 0, 0);
            SetTimer(nullptr, 0, 2500, TestStrokeTimer);
        });
    }
}
