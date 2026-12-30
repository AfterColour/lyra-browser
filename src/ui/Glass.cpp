// Lyra - the start page's wallpaper behind the panels (see Glass.h).
#include "ui/Glass.h"
#include "ui/Windows.h"
#include "app/Log.h"
#include "browser/StartPage.h"
#include "browser/Tab.h"
#include "browser/TabManager.h"
#include "browser/Wallpaper.h"
#include "core/Constants.h"
#include "core/Settings.h"
#include "core/StringUtils.h"
#include "core/Url.h"
#include "ui/Chrome.h"
#include "ui/MainWindow.h"
#include "ui/Sidebar.h"
#include "ui/Theme.h"
#include <wincodec.h>
#include <wrl/client.h>
#include <cmath>
#include <map>
#include <mutex>
#include <thread>

#pragma comment(lib, "windowscodecs")

namespace {
using Microsoft::WRL::ComPtr;

// Colours in 1/256 steps of a byte: a dark gradient stretched over a window shows bands otherwise.
struct Pic {
    int w = 0, h = 0;
    std::vector<uint16_t> px;             // r, g, b
    bool ok() const { return w > 0 && h > 0; }
};

constexpr int kSharp = 1600, kSoft = 640; // the picture's longer side: hardly blurred / blurred
constexpr float kBlurAt = 1400.f;         // the blur is given for a window this wide (DIP)

struct Job { std::wstring file, key; int blur = 0; };
std::mutex s_mu;
Job s_next;                               // under s_mu: the newest request
bool s_working = false;                   // under s_mu
Pic s_done;                               // under s_mu
std::wstring s_doneKey;                   // under s_mu

Pic s_base;                               // the wallpaper, blurred
std::wstring s_baseKey, s_wantKey;        // a file's key, or "builtin:<id>:<size>"
std::string s_builtin;                    // the built-in wallpaper shown ("" for a picture)
int s_dim = 0;
Pic s_tinted;                             // s_base with the dim and the theme's colour over it
bool s_tintedOk = false;
std::unique_ptr<Bitmap> s_win;            // the backdrop at the window's size, made piece by piece
int s_winW = 0, s_winH = 0;
std::vector<char> s_tiles;                // which pieces are made
constexpr int kTileW = 256, kTileH = 64;

std::wstring CacheFile() { return g_settingsDir + L"\\Wallpapers\\panels.cache"; }

// ---- reading a picture (the worker) ----------------------------------------------------------
bool Decode(const std::wstring& file, int longSide, Pic& out) {
    ComPtr<IWICImagingFactory> f;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f)))) return false;
    ComPtr<IWICBitmapDecoder> dec;
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(f->CreateDecoderFromFilename(file.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) ||
        FAILED(dec->GetFrame(0, &frame))) return false;
    UINT w = 0, h = 0;
    if (FAILED(frame->GetSize(&w, &h)) || !w || !h) return false;
    // A photo from a phone may lie on its side: the page shows it turned as its EXIF says.
    WICBitmapTransformOptions turn = WICBitmapTransformRotate0;
    ComPtr<IWICMetadataQueryReader> meta;
    if (SUCCEEDED(frame->GetMetadataQueryReader(&meta))) {
        PROPVARIANT v;
        PropVariantInit(&v);
        if (SUCCEEDED(meta->GetMetadataByName(L"/app1/ifd/{ushort=274}", &v)) && v.vt == VT_UI2) {
            static const int kTurn[9] = { 0, 0, 8, 2, 16, 1 | 16, 1, 3 | 16, 3 };   // WICBitmapTransform*: rotate | flip
            if (v.uiVal >= 1 && v.uiVal <= 8) turn = (WICBitmapTransformOptions)kTurn[v.uiVal];
        }
        PropVariantClear(&v);
    }
    const double k = std::min(1.0, (double)longSide / std::max(w, h));
    const UINT sw = std::max(1u, (UINT)std::lround(w * k)), sh = std::max(1u, (UINT)std::lround(h * k));
    ComPtr<IWICBitmapScaler> scaler;
    ComPtr<IWICFormatConverter> conv;
    ComPtr<IWICBitmap> kept;
    ComPtr<IWICBitmapFlipRotator> rot;
    if (FAILED(f->CreateBitmapScaler(&scaler)) || FAILED(scaler->Initialize(frame.Get(), sw, sh, WICBitmapInterpolationModeFant)) ||
        FAILED(f->CreateFormatConverter(&conv)) ||
        FAILED(conv->Initialize(scaler.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)) ||
        FAILED(f->CreateBitmapFromSource(conv.Get(), WICBitmapCacheOnLoad, &kept)) ||     // (turning reads it many times)
        FAILED(f->CreateBitmapFlipRotator(&rot)) || FAILED(rot->Initialize(kept.Get(), turn))) return false;
    UINT rw = 0, rh = 0;
    rot->GetSize(&rw, &rh);
    std::vector<BYTE> bgra((size_t)rw * rh * 4);
    if (!rw || !rh || FAILED(rot->CopyPixels(nullptr, rw * 4, (UINT)bgra.size(), bgra.data()))) return false;
    out.w = (int)rw; out.h = (int)rh;
    out.px.resize((size_t)rw * rh * 3);
    for (size_t i = 0, n = (size_t)rw * rh; i < n; ++i)
        for (int c = 0; c < 3; ++c) out.px[i * 3 + c] = (uint16_t)(bgra[i * 4 + 2 - c] << 8);
    return true;
}

// One pass of a running average along lines of `n` pixels, `step` apart (the ends repeat).
void BoxLine(const uint16_t* in, uint16_t* out, int n, int step, int r) {
    const int span = 2 * r + 1;
    for (int c = 0; c < 3; ++c) {
        auto at = [&](int i) { return (uint32_t)in[(ptrdiff_t)std::max(0, std::min(n - 1, i)) * step + c]; };
        uint64_t sum = 0;
        for (int i = -r; i <= r; ++i) sum += at(i);
        for (int i = 0; i < n; ++i) {
            out[(ptrdiff_t)i * step + c] = (uint16_t)(sum / span);
            sum += at(i + r + 1);
            sum -= at(i - r);
        }
    }
}

void Blur(Pic& p, float sigma) {
    const int r = (int)std::lround(sigma);    // (three passes: close to a Gaussian of this sigma)
    if (r < 1) return;
    std::vector<uint16_t> tmp(p.px.size());
    for (int pass = 0; pass < 3; ++pass) {
        for (int y = 0; y < p.h; ++y) BoxLine(&p.px[(size_t)y * p.w * 3], &tmp[(size_t)y * p.w * 3], p.w, 3, r);
        for (int x = 0; x < p.w; ++x) BoxLine(&tmp[(size_t)x * 3], &p.px[(size_t)x * 3], p.h, p.w * 3, r);
    }
}

// The finished picture is kept on disk: the next start has the panels right in the first frame
// instead of the plain colour while a big photo is read again.
struct CacheHead { char magic[8] = { 'L', 'y', 'r', 'a', 'P', 'n', 'l', '1' }; uint64_t key = 0; int32_t w = 0, h = 0; };

uint64_t KeyHash(const std::wstring& s) {
    uint64_t h = 1469598103934665603ull;
    for (wchar_t c : s) { h ^= c; h *= 1099511628211ull; }
    return h;
}

void CacheWrite(const Pic& p, const std::wstring& key) {
    if (p.px.size() * 2 > (4u << 20)) return;
    HANDLE f = CreateFileW(CacheFile().c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    CacheHead head;
    head.key = KeyHash(key); head.w = p.w; head.h = p.h;
    DWORD n = 0;
    WriteFile(f, &head, sizeof(head), &n, nullptr);
    WriteFile(f, p.px.data(), (DWORD)(p.px.size() * 2), &n, nullptr);
    CloseHandle(f);
}

bool CacheRead(Pic& p, const std::wstring& key) {
    HANDLE f = CreateFileW(CacheFile().c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    CacheHead head, want;
    DWORD n = 0;
    LARGE_INTEGER size = {};
    GetFileSizeEx(f, &size);
    bool ok = ReadFile(f, &head, sizeof(head), &n, nullptr) && n == sizeof(head) && !memcmp(head.magic, want.magic, 8) &&
              head.key == KeyHash(key) && head.w > 0 && head.h > 0 && head.w <= kSharp && head.h <= kSharp &&
              size.QuadPart == (LONGLONG)sizeof(head) + (LONGLONG)head.w * head.h * 6;
    if (ok) {
        p.w = head.w; p.h = head.h;
        p.px.resize((size_t)p.w * p.h * 3);
        ok = ReadFile(f, p.px.data(), (DWORD)(p.px.size() * 2), &n, nullptr) && n == p.px.size() * 2;
    }
    CloseHandle(f);
    if (!ok) p = Pic();
    return ok;
}

void Work() {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    std::wstring did;
    for (;;) {
        Job job;
        {
            std::lock_guard<std::mutex> lock(s_mu);
            if (s_next.key == did) { s_working = false; break; }     // nothing newer was asked for
            job = s_next;
        }
        did = job.key;
        const ULONGLONG t0 = GetTickCount64();
        Pic p;
        const bool ok = Decode(job.file, job.blur < 4 ? kSharp : kSoft, p);
        if (ok) {
            Blur(p, (float)job.blur / 2 * (float)p.w / kBlurAt);
            CacheWrite(p, job.key);
        }
        Log("panels: wallpaper %s (%d x %d, %llu ms)", ok ? "ready" : "cannot be read", p.w, p.h, GetTickCount64() - t0);
        {
            std::lock_guard<std::mutex> lock(s_mu);
            s_done = std::move(p);
            s_doneKey = job.key;
        }
        if (g_appWnd) PostMessageW(g_appWnd, WM_APP_GLASS, 0, 0);
    }
    if (SUCCEEDED(co)) CoUninitialize();
}

// ---- the built-in wallpapers --------------------------------------------------------------------
// The same gradients as in resources/start.html (.wp-*): keep them together.
struct Stop { float at; unsigned rgb; };
struct Linear { float deg; Stop stop[4]; int n; };
struct Radial { float rx, ry, cx, cy; unsigned rgb; float p0, a0, p1, a1; };   // sizes in parts of the box
struct Builtin { const char* id; Linear base; Radial glow[2]; int glows; };

const Builtin kBuiltins[] = {
    { "nebula", { 160, { { 0, 0x141032 }, { 1, 0x2C1A58 } }, 2 }, { { .70f, .55f, .5f, .4f, 0x785AE6, 0, .30f, .7f, 0 } }, 1 },
    { "aurora", { 180, { { 0, 0x071a24 }, { 1, 0x0b0f2a } }, 2 },
      { { .60f, .45f, .18f, 0, 0x3CDCA0, 0, .42f, .7f, 0 }, { .55f, .50f, .85f, .15f, 0x785AFF, 0, .45f, .7f, 0 } }, 2 },
    { "dusk", { 180, { { 0, 0x2b1b4f }, { .42f, 0x5d2b68 }, { .78f, 0xc45f62 }, { 1, 0xf0a874 } }, 4 }, {}, 0 },
    { "ocean", { 180, { { 0, 0x04121f }, { 1, 0x0a2a45 } }, 2 }, { { .80f, .50f, .5f, 1.15f, 0x288CC8, 0, .75f, .7f, 0 } }, 1 },
    { "morning", { 160, { { 0, 0xfdf6ec }, { .5f, 0xf3e3f1 }, { 1, 0xdfe9fb } }, 3 }, { { .60f, .50f, .8f, 0, 0xFFD6AA, 0, .7f, .7f, 0 } }, 1 },
};
const Builtin kNight = { "night", { 180, { { 0, 0x121626 }, { 1, 0x121626 } }, 2 }, { { 1.2f, .9f, .5f, .3f, 0x000000, .55f, 0, 1, .22f } }, 1 };
const Builtin kNightLight = { "night", { 180, { { 0, 0xF3EEE4 }, { 1, 0xF3EEE4 } }, 2 }, { { 1.2f, .9f, .5f, .3f, 0x1E2233, .55f, 0, 1, .08f } }, 1 };

int BuiltinHeight(int winW, int winH) { return std::max(1, std::min(400, (int)std::lround(200.0 * winH / std::max(1, winW)))); }
bool s_builtinDirty = false;

void Render(const std::string& id, int winW, int winH, Pic& out) {
    const Builtin* b = g_dark ? &kNight : &kNightLight;
    for (const Builtin& k : kBuiltins) if (id == k.id) b = &k;
    Builtin plain = kNight;
    if (id == "plain") {
        const unsigned c = g_dark ? 0x18191C : 0xFAFBFC;
        plain.base.stop[0].rgb = plain.base.stop[1].rgb = c;
        plain.glows = 0;
        b = &plain;
    }
    out.w = 200;
    out.h = BuiltinHeight(winW, winH);
    out.px.resize((size_t)out.w * out.h * 3);
    auto part = [](unsigned rgb, int c) { return (float)((rgb >> (16 - 8 * c)) & 255); };
    const float W = (float)out.w, H = (float)out.h, a = b->base.deg * 3.14159265f / 180.f;
    const float dx = std::sin(a), dy = -std::cos(a), len = std::fabs(W * dx) + std::fabs(H * dy);
    for (int y = 0; y < out.h; ++y) for (int x = 0; x < out.w; ++x) {
        const float px = (float)x + .5f, py = (float)y + .5f;
        const float t = std::max(0.f, std::min(1.f, ((px - W / 2) * dx + (py - H / 2) * dy) / len + .5f));
        int i = 0;
        while (i < b->base.n - 2 && t > b->base.stop[i + 1].at) ++i;
        const Stop &s0 = b->base.stop[i], &s1 = b->base.stop[i + 1];
        const float k = (t - s0.at) / (s1.at - s0.at);
        float c[3];
        for (int j = 0; j < 3; ++j) c[j] = part(s0.rgb, j) + (part(s1.rgb, j) - part(s0.rgb, j)) * k;
        for (int g = b->glows - 1; g >= 0; --g) {                   // (the first one listed lies on top)
            const Radial& r = b->glow[g];
            const float d = std::hypot((px - r.cx * W) / (r.rx * W), (py - r.cy * H) / (r.ry * H));
            const float al = r.a0 + (r.a1 - r.a0) * std::max(0.f, std::min(1.f, (d - r.p0) / (r.p1 - r.p0)));
            for (int j = 0; j < 3; ++j) c[j] += (part(r.rgb, j) - c[j]) * al;
        }
        for (int j = 0; j < 3; ++j) out.px[((size_t)y * out.w + x) * 3 + j] = (uint16_t)(std::max(0.f, std::min(255.f, c[j])) * 256.f);
    }
}

// ---- the theme's colour over it -----------------------------------------------------------------
float Luma(float r, float g, float b) { return 0.2126f * r + 0.7152f * g + 0.0722f * b; }

void Tint() {
    s_tintedOk = s_base.ok();
    if (!s_tintedOk) return;
    s_tinted.w = s_base.w; s_tinted.h = s_base.h;
    s_tinted.px.resize(s_base.px.size());
    const float clear = (float)g_prefs.panelClear / 100.f, keep = clear * (1.f - (float)s_dim / 100.f) / 256.f;
    const float add[3] = { g_th.frame.GetR() * (1.f - clear), g_th.frame.GetG() * (1.f - clear), g_th.frame.GetB() * (1.f - clear) };
    // Whatever the picture, the text on the panels stays readable: behind light text nothing gets
    // brighter than this, behind dark text nothing darker.
    const bool lightText = Luma(g_th.text.GetR(), g_th.text.GetG(), g_th.text.GetB()) > 128.f;
    constexpr float kBrightest = 88.f, kDarkest = 186.f;
    for (size_t i = 0, n = s_base.px.size(); i < n; i += 3) {
        float c[3];
        for (int j = 0; j < 3; ++j) c[j] = s_base.px[i + j] * keep + add[j];
        const float y = Luma(c[0], c[1], c[2]);
        if (lightText && y > kBrightest) for (float& v : c) v *= kBrightest / y;
        else if (!lightText && y < kDarkest) for (float& v : c) v += (255.f - v) * (kDarkest - y) / (255.f - y);
        for (int j = 0; j < 3; ++j) s_tinted.px[i + j] = (uint16_t)(std::max(0.f, std::min(255.f, c[j])) * 256.f);
    }
}

void DropWindow() { s_win.reset(); s_winW = s_winH = 0; s_tiles.clear(); }

// ---- at the window's size -------------------------------------------------------------------------
// "cover", from the middle of the top - as the start page lays its wallpaper out.
void MakeTile(BYTE* bits, int stride, int x0, int y0, int x1, int y1) {
    const Pic& p = s_tinted;
    const float k = std::max((float)s_winW / p.w, (float)s_winH / p.h);
    const float ox = (float)p.w / 2 - (float)s_winW / 2 / k;
    const int n = x1 - x0;
    std::vector<int> at((size_t)n);
    std::vector<int> fx((size_t)n);
    int lo = p.w, hi = 0;
    for (int i = 0; i < n; ++i) {
        const float sx = std::max(0.f, std::min((float)p.w - 1.001f, ((float)(x0 + i) + .5f) / k + ox - .5f));
        at[i] = std::min((int)sx, std::max(0, p.w - 2));
        fx[i] = p.w > 1 ? (int)((sx - (float)at[i]) * 256.f) : 0;
        lo = std::min(lo, at[i]); hi = std::max(hi, std::min(p.w - 1, at[i] + 1));
    }
    std::vector<int> row((size_t)(hi - lo + 1) * 3);
    static const int kDither[4][4] = { { 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 } };
    for (int y = y0; y < y1; ++y) {
        const float sy = std::max(0.f, std::min((float)p.h - 1.001f, ((float)y + .5f) / k - .5f));
        const int iy = (int)sy, iy1 = std::min(p.h - 1, iy + 1), fy = (int)((sy - (float)iy) * 256.f);
        const uint16_t* a = &p.px[((size_t)iy * p.w + lo) * 3];
        const uint16_t* b = &p.px[((size_t)iy1 * p.w + lo) * 3];
        for (size_t i = 0; i < row.size(); ++i) row[i] = a[i] + (((int)b[i] - (int)a[i]) * fy >> 8);
        DWORD* out = (DWORD*)(bits + (size_t)y * stride) + x0;
        for (int i = 0; i < n; ++i) {
            const int* s = &row[(size_t)(at[i] - lo) * 3];
            const int* e = p.w > 1 ? s + 3 : s;
            const int d = kDither[y & 3][(x0 + i) & 3] * 16 + 8, f = fx[i];
            const int r = std::min(255, (s[0] + ((e[0] - s[0]) * f >> 8) + d) >> 8);
            const int g = std::min(255, (s[1] + ((e[1] - s[1]) * f >> 8) + d) >> 8);
            const int bl = std::min(255, (s[2] + ((e[2] - s[2]) * f >> 8) + d) >> 8);
            out[i] = 0xFF000000u | (DWORD)r << 16 | (DWORD)g << 8 | (DWORD)bl;
        }
    }
}

// The backdrop with at least the pieces under `need` made; null when there is no picture.
Bitmap* Window(const RectF& need) {
    RECT cr;
    if (!GlassActive() || !g_hWnd || !GetClientRect(g_hWnd, &cr) || cr.right <= 0 || cr.bottom <= 0) return nullptr;
    if (cr.right != s_winW || cr.bottom != s_winH) {
        DropWindow();
        s_winW = cr.right; s_winH = cr.bottom;
    }
    // (a built-in one's gradients follow the window's shape; the last one made may be another window's)
    if (!s_builtin.empty() && (s_builtinDirty || s_base.h != BuiltinHeight(s_winW, s_winH))) {
        Render(s_builtin, s_winW, s_winH, s_base);
        s_builtinDirty = s_tintedOk = false;
    }
    if (!s_tintedOk) Tint();
    if (!s_tintedOk) return nullptr;
    const int cols = (s_winW + kTileW - 1) / kTileW, rows = (s_winH + kTileH - 1) / kTileH;
    if (!s_win) {
        s_win = std::make_unique<Bitmap>(s_winW, s_winH, PixelFormat32bppPARGB);
        if (s_win->GetLastStatus() != Ok) { DropWindow(); return nullptr; }
        s_tiles.assign((size_t)cols * rows, 0);
    }
    const int c0 = std::max(0, (int)std::floor(need.X) / kTileW), c1 = std::min(cols - 1, (int)std::ceil(need.GetRight()) / kTileW);
    const int r0 = std::max(0, (int)std::floor(need.Y) / kTileH), r1 = std::min(rows - 1, (int)std::ceil(need.GetBottom()) / kTileH);
    BitmapData d = {};
    bool locked = false;
    for (int r = r0; r <= r1; ++r) for (int c = c0; c <= c1; ++c) {
        char& done = s_tiles[(size_t)r * cols + c];
        if (done) continue;
        if (!locked) {
            Rect all(0, 0, s_winW, s_winH);
            if (s_win->LockBits(&all, ImageLockModeRead | ImageLockModeWrite, PixelFormat32bppPARGB, &d) != Ok) return nullptr;
            locked = true;
        }
        MakeTile((BYTE*)d.Scan0, d.Stride, c * kTileW, r * kTileH, std::min(s_winW, (c + 1) * kTileW), std::min(s_winH, (r + 1) * kTileH));
        done = 1;
    }
    if (locked) s_win->UnlockBits(&d);
    return s_win.get();
}

void Changed() {
    s_tintedOk = false;
    s_builtinDirty = true;
    EachWindow([] {
        DropWindow();
        if (g_hWnd) { InvalidateChrome(); SidebarInvalidate(); }
    });
}
}  // namespace

bool GlassActive() {
    if (!g_prefs.panelWallpaper) return false;
    HIGHCONTRASTW hc = { sizeof(hc) };
    return !(SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) && (hc.dwFlags & HCF_HIGHCONTRASTON));
}

void GlassRefresh() {
    if (!GlassActive()) {
        if (s_base.ok()) { s_base = Pic(); s_tinted = Pic(); s_baseKey.clear(); s_builtin.clear(); Changed(); }
        s_wantKey.clear();
        GlassInsetsSync();
        return;
    }
    s_dim = StartWallpaperDim();
    const std::wstring file = StartWallpaperFile();
    WIN32_FILE_ATTRIBUTE_DATA a = {};
    if (!file.empty() && GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &a)) {
        s_wantKey = file + L"|" + std::to_wstring(((ULONGLONG)a.ftLastWriteTime.dwHighDateTime << 32) | a.ftLastWriteTime.dwLowDateTime) +
                    L"|" + std::to_wstring(a.nFileSizeLow) + L"|" + std::to_wstring(g_prefs.panelBlur);
        if (s_baseKey != s_wantKey) {
            Pic p;
            if (CacheRead(p, s_wantKey)) {
                s_base = std::move(p);
                s_baseKey = s_wantKey;
                s_builtin.clear();
            } else {                                      // (until it is read the old one stays)
                std::lock_guard<std::mutex> lock(s_mu);
                s_next = { file, s_wantKey, g_prefs.panelBlur };
                if (!s_working) { s_working = true; std::thread(Work).detach(); }
            }
        }
    } else {                                              // built in (a picture on its way: the night sky, as on the page)
        const std::string kind = StartWallpaperKind(), id = StartWallpaperId();
        s_builtin = kind == "builtin" && !id.empty() ? id : "night";
        s_baseKey = s_wantKey = L"builtin";
    }
    Changed();
    GlassInsetsSync();
}

void GlassPictureReady() {
    {
        std::lock_guard<std::mutex> lock(s_mu);
        if (s_doneKey.empty() || s_doneKey != s_wantKey || !GlassActive()) return;
        s_base = std::move(s_done);
        s_done = Pic();
        s_baseKey = s_doneKey;
        s_doneKey.clear();
    }
    s_builtin.clear();
    Changed();
}

void GlassFill(UiGraphics& g, const RectF& r, const Color& plain) {
    RectF vis, part = r;
    if (g.GetVisibleClipBounds(&vis) == Ok && !RectF::Intersect(part, r, vis)) return;
    Bitmap* b = part.Width > 0 && part.Height > 0 ? Window(part) : nullptr;
    if (!b) {
        SolidBrush fill(plain);
        g.FillRectangle(&fill, r);
        return;
    }
    const float x = std::floor(part.X), y = std::floor(part.Y);
    const RectF to(x, y, std::ceil(part.GetRight()) - x, std::ceil(part.GetBottom()) - y);
    const GraphicsState st = g.Save();
    g.SetClip(r, CombineModeIntersect);
    g.SetInterpolationMode(InterpolationModeNearestNeighbor);
    g.SetPixelOffsetMode(PixelOffsetModeHalf);
    g.SetCompositingQuality(CompositingQualityHighSpeed);
    g.SetCompositingMode(CompositingModeSourceCopy);
    g.DrawImage(b, to, to.X, to.Y, to.Width, to.Height, UnitPixel);
    g.Restore(st);
}

std::unique_ptr<Bitmap> GlassPicture() {
    if (!GlassActive() || !g_hWnd) return nullptr;
    RECT cr;
    GetClientRect(g_hWnd, &cr);
    Bitmap* b = Window(RectF(0, 0, (REAL)cr.right, (REAL)cr.bottom));
    return b ? std::unique_ptr<Bitmap>(b->Clone(0, 0, s_winW, s_winH, PixelFormat32bppPARGB)) : nullptr;
}

// ---- the start page ---------------------------------------------------------------------------------
std::wstring GlassInsets(const Tab* t) {
    if (!GlassActive() || !g_hWnd || g_L.pageR <= g_L.pageL) return L"0,0,0,0";
    RECT cr;
    GetClientRect(g_hWnd, &cr);
    RECT page = { (LONG)g_L.pageL, (LONG)g_L.pageT, (LONG)g_L.pageR, (LONG)g_L.pageB };
    if (t && t->hwnd) {                                   // one half of a split view; a parked view is off the window
        RECT v, in;
        GetWindowRect(t->hwnd, &v);
        MapWindowPoints(nullptr, g_hWnd, (POINT*)&v, 2);
        if (IntersectRect(&in, &v, &page) && EqualRect(&in, &v)) page = v;
    }
    const double k = g_dpi / 96.0 * (t && t->page ? WKPageGetPageZoomFactor(t->page) : g_zoom);
    wchar_t buf[96];
    swprintf_s(buf, L"%.2f,%.2f,%.2f,%.2f", page.left / k, page.top / k, (cr.right - page.right) / k, (cr.bottom - page.bottom) / k);
    return buf;
}

static void SyncHere(Tab* only);
void GlassInsetsSync(Tab* only) {
    if (only) { WindowScope scope(only->home); SyncHere(only); }
    else EachWindow([] { SyncHere(nullptr); });
}

static void SyncHere(Tab* only) {
    static std::map<unsigned long long, std::wstring> s_told;
    if (g_closing || (!GlassActive() && s_told.empty())) return;
    if (!only)                                            // (closed tabs)
        for (auto it = s_told.begin(); it != s_told.end();) it = FindTab(it->first) ? std::next(it) : s_told.erase(it);
    for (auto& tp : g_tabs) {
        Tab& t = *tp;
        if ((only && only != &t) || t.state != TabState::Live || !t.page || t.privateTab || !IsStartPageUrl(t.url)) continue;
        const std::wstring ins = GlassInsets(&t);
        std::wstring& told = s_told[t.id];
        if (!only && told == ins) continue;
        told = ins;
        WKStringRef js = WKStringCreateWithUTF8CString(("window.lyraInsets && lyraInsets(" + ToUtf8(ins) + ")").c_str());
        WKPageEvaluateJavaScriptInMainFrame(t.page, js, nullptr, nullptr);
        WKRelease(js);
    }
    if (!GlassActive()) s_told.clear();
}

// The state of one window (ui/Windows.h).
LYRA_WINDOW_STATE(s_win, s_winW, s_winH, s_tiles);
