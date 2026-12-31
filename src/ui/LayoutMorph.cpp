// Lyra - a change of layout as one movement.
//
// The window itself changes at once, underneath: the web view gets its new size one time and the
// page lays itself out while nobody sees it. Over the window lies a click-through window of
// DirectComposition visuals: the picture of the old page and every tab, button and field cut out
// of two pictures of the chrome (before and after). Each piece goes from its old place to the new
// one on a spring, the tabs one after another; the graphics card puts them together, so a frame
// costs the main thread only a few numbers. Meanwhile the chrome underneath draws only its
// background (ChromeHideContents).
#include "ui/LayoutMorph.h"
#include "ui/Windows.h"
#include "app/Log.h"
#include "core/Settings.h"
#include "ui/Animation.h"
#include "ui/Chrome.h"
#include "ui/Compositor.h"
#include "ui/Glass.h"
#include "ui/MainWindow.h"
#include "ui/Theme.h"

bool ChromeShotTake(ChromeShot& out);       // ui/Chrome.cpp

bool WindowInFront() {
    // LYRA_TEST_FRONT=1: as if active (tests do not take the foreground; nothing may lie over the window)
    static const bool test = [] { wchar_t v[4] = {}; return GetEnvironmentVariableW(L"LYRA_TEST_FRONT", v, 4) && v[0] == L'1'; }();
    return test || GetForegroundWindow() == g_hWnd;
}

using Microsoft::WRL::ComPtr;

namespace {

struct Layer {                              // one picture of a piece
    ComPtr<IDCompositionVisual> v;
    ComPtr<IDCompositionRectangleClip> clip;
    ComPtr<IDCompositionEffectGroup> fx;
    RectF src;                              // where the piece is in the picture
};
struct Piece {
    RectF from, to;
    float rad0 = 0, rad1 = 0;
    bool  centre = false;                   // the picture stays centred in the piece (the address field)
    int   mode = 0;                         // 0 travels, 1 appears, 2 goes away
    float delay = 0;                        // ms
    float k = 210, c = 22;                  // the spring
    Layer a, b;                             // the old and the new picture
};

HWND s_wnd = nullptr;
ComPtr<IDCompositionTarget> s_target;
ComPtr<IDCompositionVisual> s_root;
ComPtr<IDCompositionVisual> s_cover;         // the old look, over everything while the window changes underneath
std::vector<Piece> s_pieces;
Layer s_page, s_fill[4];                    // the old page, the frame around it while it is under way
bool s_fillPic = false;                       // ... shows the wallpaper behind the panels (ui/Glass), not a colour
RectF s_c0, s_c1;                           // the page area before and after
ChromeShot s_old;
std::vector<DWORD> s_pagePx;
int   s_w = 0, s_h = 0;
bool  s_pending = false;
double s_start = 0;
float s_length = 0;
int   s_frames = 0;

// LYRA_ANIM_FPS=1: how long each step before the first frame takes (tabs.log).
std::string s_steps;
double s_stepAt = 0;
double NowMs() {
    LARGE_INTEGER n, f;
    QueryPerformanceCounter(&n);
    QueryPerformanceFrequency(&f);
    return (double)n.QuadPart * 1000.0 / (double)f.QuadPart;
}

bool MakeLayer(Layer& l, IDCompositionSurface* s, const RectF& src) {
    if (!s) return false;
    if (FAILED(g_comp.dc->CreateVisual(&l.v)) || FAILED(g_comp.dc->CreateRectangleClip(&l.clip)) || FAILED(g_comp.dc->CreateEffectGroup(&l.fx))) return false;
    l.src = src;
    l.v->SetContent(s);
    l.v->SetClip(l.clip.Get());
    l.v->SetEffect(l.fx.Get());
    l.fx->SetOpacity(0.f);
    s_root->AddVisual(l.v.Get(), FALSE, nullptr);          // over the ones before it
    return true;
}

// The layer shows its picture inside `r` (window coordinates), its left top corner - or its middle -
// where the piece's is.
void Place(Layer& l, const RectF& r, float rad, bool centre, float opacity) {
    if (!l.v) return;
    const float dx = centre ? r.X + r.Width / 2 - (l.src.X + l.src.Width / 2) : r.X - l.src.X;
    const float dy = r.Y + (r.Height - l.src.Height) / 2 - l.src.Y;
    l.v->SetOffsetX(dx);
    l.v->SetOffsetY(dy);
    // (the clip is in the picture's own coordinates)
    l.clip->SetLeft(std::max(r.X - dx, l.src.X)); l.clip->SetRight(std::min(r.GetRight() - dx, l.src.GetRight()));
    l.clip->SetTop(std::max(r.Y - dy, l.src.Y)); l.clip->SetBottom(std::min(r.GetBottom() - dy, l.src.GetBottom()));
    l.clip->SetTopLeftRadiusX(rad); l.clip->SetTopLeftRadiusY(rad);
    l.clip->SetTopRightRadiusX(rad); l.clip->SetTopRightRadiusY(rad);
    l.clip->SetBottomLeftRadiusX(rad); l.clip->SetBottomLeftRadiusY(rad);
    l.clip->SetBottomRightRadiusX(rad); l.clip->SetBottomRightRadiusY(rad);
    l.fx->SetOpacity(std::max(0.f, std::min(1.f, opacity)));
}

// A spring from 0 to 1 at rest: where it is after `ms`.
float Spring(float ms, float k, float c) {
    if (ms <= 0) return 0.f;
    const float t = ms / 1000.f, a = c / 2, w = std::sqrt(std::max(1.f, k - a * a));
    return 1.f - std::exp(-a * t) * (std::cos(w * t) + a / w * std::sin(w * t));
}

float Ramp(float x, float a, float b) { return std::max(0.f, std::min(1.f, (x - a) / (b - a))); }

RectF Mix(const RectF& a, const RectF& b, float k) {
    return RectF(a.X + (b.X - a.X) * k, a.Y + (b.Y - a.Y) * k,
                 std::max(0.f, a.Width + (b.Width - a.Width) * k), std::max(0.f, a.Height + (b.Height - a.Height) * k));
}

void Finish() {
    s_pieces.clear();
    s_page = Layer();
    for (Layer& l : s_fill) l = Layer();
    s_fillPic = false;
    s_root.Reset();
    s_cover.Reset();
    s_target.Reset();
    if (g_comp.dc) g_comp.dc->Commit();
    if (s_wnd) { DestroyWindow(s_wnd); s_wnd = nullptr; }
    s_old = ChromeShot();
    std::vector<DWORD>().swap(s_pagePx);
    s_pending = false;
    ChromeHideContents(false);
}

void Frame(float ms) {
    // The page area: the old picture slides with it and dissolves into the page underneath; the
    // strips it has left (or not reached yet) are the frame's colour.
    const float pk = Spring(ms, 170, 22);
    const RectF c = Mix(s_c0, s_c1, pk);
    Place(s_page, RectF(c.X, c.Y, std::min(c.Width, s_c0.Width), std::min(c.Height, s_c0.Height)), 0, false, 1.f - Ramp(ms, 230, 430));
    const RectF gap[4] = {
        RectF(s_c1.X, s_c1.Y, s_c1.Width, c.Y - s_c1.Y),                                   // above
        RectF(s_c1.X, c.GetBottom(), s_c1.Width, s_c1.GetBottom() - c.GetBottom()),        // below
        RectF(s_c1.X, s_c1.Y, c.X - s_c1.X, s_c1.Height),                                  // left
        RectF(c.GetRight(), s_c1.Y, s_c1.GetRight() - c.GetRight(), s_c1.Height),          // right
    };
    for (int i = 0; i < 4; ++i) {
        const bool any = gap[i].Width > 0.5f && gap[i].Height > 0.5f;
        if (!s_fill[i].v) continue;
        if (s_fillPic) {                                   // the wallpaper behind the panels: its part there
            s_fill[i].src = any ? gap[i] : RectF(0, 0, 1, 1);
            Place(s_fill[i], s_fill[i].src, 0, false, any ? 1.f : 0.f);
            continue;
        }
        if (any) {                                         // a small square of the colour, stretched
            s_fill[i].v->SetOffsetX(0.f);
            D2D_MATRIX_3X2_F m = {};
            m._11 = gap[i].Width / 8.f; m._22 = gap[i].Height / 8.f; m._31 = gap[i].X; m._32 = gap[i].Y;
            s_fill[i].v->SetTransform(m);
        }
        s_fill[i].fx->SetOpacity(any ? 1.f : 0.f);
    }
    for (Piece& p : s_pieces) {
        const float t = ms - p.delay;
        const float k = Spring(t, p.k, p.c);
        const RectF r = Mix(p.from, p.to, k);
        const float rad = std::max(0.f, p.rad0 + (p.rad1 - p.rad0) * std::min(1.f, k));
        if (p.mode == 1) Place(p.b, r, rad, p.centre, Ramp(t, 60, 260));
        else if (p.mode == 2) Place(p.a, r, rad, p.centre, 1.f - Ramp(t, 0, 160));
        else {
            Place(p.a, r, rad, p.centre, 1.f - Ramp(t, 90, 260));
            Place(p.b, r, rad, p.centre, p.a.v ? Ramp(t, 0, 170) : Ramp(t, 0, 140));
        }
    }
    g_comp.dc->Commit();
}

bool Tick() {
    if (!s_wnd) return false;
    const float speed = (float)std::max(25, g_prefs.animSpeed) / 100.f;
    const float ms = (float)(AnimMs() - s_start) * speed;
    ++s_frames;
    if (ms >= s_length) {
        Log("layout morph: %zu pieces, %d frames in %u ms", s_pieces.size(), s_frames, (unsigned)(AnimMs() - s_start));
        ChromeHideContents(false);                         // the real chrome, then the pieces go
        UpdateWindow(g_hWnd);
        DwmFlush();
        Finish();
        return false;
    }
    Frame(ms);
    return true;
}

LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NCHITTEST) return HTTRANSPARENT;
    if (m == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcW(h, m, w, l);
}

// The window's client area as it is on the screen, pages included. While Lyra is the active window
// nothing lies over it and the screen is copied; otherwise the window is asked for its picture.
bool Picture(std::vector<DWORD>& px, int w, int h, bool screen) {
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HDC mem = CreateCompatibleDC(nullptr);
    HBITMAP bmp = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    bool ok = mem && bmp;
    if (ok) {
        HGDIOBJ old = SelectObject(mem, bmp);
        if (screen) {
            POINT o = { 0, 0 };
            ClientToScreen(g_hWnd, &o);
            HDC from = GetDC(nullptr);
            ok = BitBlt(mem, 0, 0, w, h, from, o.x, o.y, SRCCOPY) != FALSE;
            ReleaseDC(nullptr, from);
        } else {
            ok = PrintWindow(g_hWnd, mem, 0x1 | 0x2 /* PW_CLIENTONLY | PW_RENDERFULLCONTENT */) != FALSE;
        }
        GdiFlush();
        if (ok) {
            px.resize((size_t)w * h);
            const DWORD* s = (const DWORD*)bits;
            for (size_t i = 0; i < px.size(); ++i) px[i] = s[i] | 0xFF000000u;
        }
        SelectObject(mem, old);
    }
    if (bmp) DeleteObject(bmp);
    if (mem) DeleteDC(mem);
    return ok;
}

// PrintWindow often leaves the page out: its area comes in one colour.
bool OneColour(const std::vector<DWORD>& px, int w, int h, const RectF& r) {
    const int x0 = std::max(0, (int)r.X + 2), x1 = std::min(w, (int)r.GetRight() - 2);
    const int y0 = std::max(0, (int)r.Y + 2), y1 = std::min(h, (int)r.GetBottom() - 2);
    if (x0 >= x1 || y0 >= y1) return true;
    const DWORD first = px[(size_t)y0 * w + x0];
    for (int y = y0; y < y1; y += 3)
        for (int x = x0 + y % 5; x < x1; x += 5)
            if (px[(size_t)y * w + x] != first) return false;
    return true;
}

}  // namespace

bool WindowPicture(std::vector<DWORD>& px, int w, int h, const RectF& page, bool& pageThere) {
    const bool screen = WindowInFront();
    if (!Picture(px, w, h, screen)) return false;
    pageThere = !OneColour(px, w, h, page);
    return true;
}

namespace {

// The page as it is seen now; nothing if it cannot be had (then the live page shows from the start).
void PagePicture(const RectF& area) {
    const bool screen = WindowInFront();
    for (int i = 0; i < (screen ? 1 : 2); ++i) {
        if (Picture(s_pagePx, s_w, s_h, screen) && !OneColour(s_pagePx, s_w, s_h, area)) return;
        if (!screen) DwmFlush();
    }
    s_pagePx.clear();
    Log("layout morph: no picture of the page");
}

const MorphPart* Find(const ChromeShot& s, const MorphPart& p) {
    for (const MorphPart& q : s.parts) if (q.kind == p.kind && q.id == p.id) return &q;
    return nullptr;
}

// The window the pieces lie in: over the client area, just above the main window.
bool MakeWindow() {
    static bool registered = false;
    HINSTANCE hi = GetModuleHandleW(nullptr);
    if (!registered) {
        WNDCLASSW wc = {};
        wc.lpfnWndProc = InWindow<Proc>;
        wc.hInstance = hi;
        wc.lpszClassName = L"LyraLayoutMorph";
        registered = RegisterClassW(&wc) != 0;
    }
    POINT o = { 0, 0 };
    ClientToScreen(g_hWnd, &o);
    s_wnd = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
                            L"LyraLayoutMorph", L"", WS_POPUP, o.x, o.y, s_w, s_h, g_hWnd, nullptr, hi, nullptr);
    if (!s_wnd) return false;
    SetLayeredWindowAttributes(s_wnd, 0, 255, LWA_ALPHA);
    return SUCCEEDED(g_comp.dc->CreateTargetForHwnd(s_wnd, TRUE, &s_target));
}

void ShowOver() {
    HWND above = GetWindow(g_hWnd, GW_HWNDPREV);
    while (above == s_wnd) above = GetWindow(above, GW_HWNDPREV);
    SetWindowPos(s_wnd, above ? above : HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

// The old look goes over the window before anything changes: a web view that gets a new size is
// black until its page has drawn a frame, and that must not be seen between Begin and Go.
void Cover() {
    if (s_pagePx.empty()) return;
    const auto pic = CompUpload(s_pagePx.data(), s_w * 4, s_w, s_h);
    ComPtr<IDCompositionRectangleClip> clip;
    if (!pic || !MakeWindow() || FAILED(g_comp.dc->CreateVisual(&s_cover)) || FAILED(g_comp.dc->CreateRectangleClip(&clip))) return;
    if (WindowInFront()) {                 // a copy of the screen: the frame is right too
        clip->SetRight((float)s_w); clip->SetBottom((float)s_h);
    } else {
        const RectF& c = s_old.content;
        clip->SetLeft(c.X); clip->SetTop(c.Y); clip->SetRight(c.GetRight()); clip->SetBottom(c.GetBottom());
    }
    s_cover->SetContent(pic.Get());
    s_cover->SetClip(clip.Get());
    s_target->SetRoot(s_cover.Get());
    g_comp.dc->Commit();
    ShowOver();
    g_comp.dc->WaitForCommitCompletion();
}

}  // namespace

void LayoutMorphStep(const char* what) {
    static const bool on = [] { wchar_t v[4] = {}; return GetEnvironmentVariableW(L"LYRA_ANIM_FPS", v, 4) && v[0] == L'1'; }();
    if (!on) return;
    const double now = NowMs();
    char b[64];
    snprintf(b, sizeof(b), " %s %.1f", what, now - s_stepAt);
    s_steps += b;
    s_stepAt = now;
}

void LayoutMorphWarm() {
    if (g_prefs.animations && g_prefs.animTabs) CompWarm();
}

bool LayoutMorphBegin() {
    if (s_pending) return true;
    if (!g_hWnd || !g_prefs.animations || !g_prefs.animTabs || g_fullScreenView || !IsWindowVisible(g_hWnd) || IsIconic(g_hWnd)) return false;
    if (s_wnd) Finish();                                   // another change on the way: from where it was going
    s_steps.clear();
    s_stepAt = NowMs();
    if (!CompEnsure()) return false;
    LayoutMorphStep("device");
    RECT cr;
    GetClientRect(g_hWnd, &cr);
    s_w = cr.right; s_h = cr.bottom;
    if (s_w <= 0 || s_h <= 0) return false;
    if (!ChromeShotTake(s_old)) { Finish(); return false; }
    LayoutMorphStep("shot");
    PagePicture(s_old.content);
    LayoutMorphStep("page");
    Cover();
    LayoutMorphStep("cover");
    s_pending = true;
    return true;
}

void LayoutMorphGo() {
    if (!s_pending) return;
    s_pending = false;
    const double t0 = NowMs();
    RECT cr;
    GetClientRect(g_hWnd, &cr);
    ChromeShot now;
    if (cr.right != s_w || cr.bottom != s_h || !ChromeShotTake(now)) { Finish(); return; }
    LayoutMorphStep("shot2");
    s_c0 = s_old.content;
    s_c1 = now.content;

    if ((!s_target && !MakeWindow()) || FAILED(g_comp.dc->CreateVisual(&s_root))) { Finish(); return; }
    s_target->SetRoot(s_root.Get());                       // (seen with the first Commit, in Frame(0))

    LayoutMorphStep("window");
    ComPtr<IDCompositionSurface> pagePic;
    if (!s_pagePx.empty()) pagePic = CompUpload(s_pagePx.data(), s_w * 4, s_w, s_h);
    const auto oldPic = CompUpload(*s_old.pic), newPic = CompUpload(*now.pic);
    if (!oldPic || !newPic) { Log("layout morph: no surfaces"); Finish(); return; }
    LayoutMorphStep("upload");
    MakeLayer(s_page, pagePic.Get(), s_c0);
    {
        const Color f = g_th.frame;
        std::vector<DWORD> sq(64, 0xFF000000u | ((DWORD)f.GetR() << 16) | ((DWORD)f.GetG() << 8) | f.GetB());
        const auto glass = GlassPicture();
        const auto fill = glass ? CompUpload(*glass) : CompUpload(sq.data(), 32, 8, 8);
        s_fillPic = glass != nullptr;
        for (Layer& l : s_fill) {
            MakeLayer(l, fill.Get(), RectF(0, 0, 8, 8));
            if (l.v && !s_fillPic) l.v->SetClip((IDCompositionClip*)nullptr);
        }
    }

    s_pieces.clear();
    int tabNo = 0;
    float last = 0;
    auto slideOut = [&](const RectF& r, const RectF& c) {  // appears from / goes to the nearest edge of the window
        const float d = S(26);
        RectF q = r;
        if (r.GetBottom() <= c.Y + 1) q.Y -= d;
        else if (r.Y >= c.GetBottom() - 1) q.Y += d;
        else if (r.X < (float)s_w / 2) q.X -= d;
        else q.X += d;
        return q;
    };
    auto add = [&](const MorphPart* was, const MorphPart* is) {
        Piece p;
        const MorphPart& any = is ? *is : *was;
        p.mode = was && is ? 0 : is ? 1 : 2;
        p.from = was ? was->r : slideOut(is->r, s_c1);
        p.to = is ? is->r : slideOut(was->r, s_c0);
        p.rad0 = (was ? was : is)->radius;
        p.rad1 = (is ? is : was)->radius;
        p.centre = any.kind == MorphPart::Pill;
        if (any.kind == MorphPart::Tab) { p.delay = std::min(320.f, 40.f * (float)tabNo++); p.c = 21; }
        else if (any.kind == MorphPart::Pill) { p.k = 200; p.c = 23; }
        else if (any.kind == MorphPart::Item) { p.k = 210; p.c = 20; }
        if (was && was->drawn) MakeLayer(p.a, oldPic.Get(), was->r);
        if (is && is->drawn) MakeLayer(p.b, newPic.Get(), is->r);
        last = std::max(last, p.delay);
        s_pieces.push_back(std::move(p));
    };
    auto pass = [&](bool field) {                          // the address field under the rest
        for (const MorphPart& q : now.parts)
            if ((q.kind == MorphPart::Pill) == field) add(Find(s_old, q), &q);
        for (const MorphPart& q : s_old.parts)
            if ((q.kind == MorphPart::Pill) == field && !Find(now, q)) add(&q, nullptr);
    };
    pass(true);
    pass(false);

    s_length = last + 620.f;
    s_frames = 0;
    Frame(0);
    ChromeHideContents(true);
    if (!IsWindowVisible(s_wnd)) ShowOver();
    s_cover.Reset();
    LayoutMorphStep("show");
    g_comp.dc->WaitForCommitCompletion();
    LayoutMorphStep("commit");
    UpdateWindow(g_hWnd);
    LayoutMorphStep("paint");
    std::vector<DWORD>().swap(s_pagePx);
    AnimAddTicker(Tick);
    s_start = AnimMs();
    Log("layout morph: prepared in %u ms;%s", (unsigned)(NowMs() - t0), s_steps.c_str());
}

// The state of one window (ui/Windows.h).
LYRA_WINDOW_STATE(s_wnd, s_target, s_root, s_cover, s_pieces, s_page, s_fill, s_fillPic, s_c0, s_c1, s_old, s_pagePx,
                  s_w, s_h, s_pending, s_start, s_length, s_frames, s_steps, s_stepAt);
