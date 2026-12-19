// Lyra - the DirectComposition device and its surfaces.
#include "ui/Compositor.h"
#include "app/Log.h"

#include <future>
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dcomp.lib")

using Microsoft::WRL::ComPtr;

CompDevice g_comp;

static std::future<CompDevice> s_warm;

static bool MakeDevice(CompDevice& d, D3D_DRIVER_TYPE type) {
    const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0 };
    HRESULT hr = D3D11CreateDevice(nullptr, type, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_SINGLETHREADED,
                                   levels, ARRAYSIZE(levels), D3D11_SDK_VERSION, &d.d3d, nullptr, &d.ctx);
    if (FAILED(hr)) { d = CompDevice(); return false; }
    ComPtr<IDXGIDevice> dxgi;
    if (FAILED(d.d3d.As(&dxgi)) || FAILED(DCompositionCreateDevice(dxgi.Get(), IID_PPV_ARGS(&d.dc)))) { d = CompDevice(); return false; }
    return true;
}

bool CompEnsure(bool software) {
    if (s_warm.valid()) { CompDevice d = s_warm.get(); if (!g_comp.dc) g_comp = d; }
    if (g_comp.dc) {
        BOOL ok = FALSE;
        if (SUCCEEDED(g_comp.dc->CheckDeviceState(&ok)) && ok && g_comp.d3d->GetDeviceRemovedReason() == S_OK) return true;
        g_comp = CompDevice();
    }
    return MakeDevice(g_comp, D3D_DRIVER_TYPE_HARDWARE) || (software && MakeDevice(g_comp, D3D_DRIVER_TYPE_WARP));
}

bool CompReady() { return g_comp.dc || s_warm.valid(); }

void CompWarm() {
    if (!CompReady()) s_warm = std::async(std::launch::async, [] { CompDevice d; MakeDevice(d, D3D_DRIVER_TYPE_HARDWARE); return d; });
}

ComPtr<IDCompositionSurface> CompUpload(const void* px, int stride, int w, int h, bool opaque) {
    ComPtr<IDCompositionSurface> s;
    if (w <= 0 || h <= 0 || FAILED(g_comp.dc->CreateSurface(w, h, DXGI_FORMAT_B8G8R8A8_UNORM,
                                   opaque ? DXGI_ALPHA_MODE_IGNORE : DXGI_ALPHA_MODE_PREMULTIPLIED, &s))) return nullptr;
    ComPtr<ID3D11Texture2D> tex;
    POINT at = {};
    if (FAILED(s->BeginDraw(nullptr, IID_PPV_ARGS(&tex), &at))) return nullptr;
    const D3D11_BOX box = { (UINT)at.x, (UINT)at.y, 0, (UINT)(at.x + w), (UINT)(at.y + h), 1 };
    g_comp.ctx->UpdateSubresource(tex.Get(), 0, &box, px, stride, 0);
    s->EndDraw();
    return s;
}

ComPtr<IDCompositionSurface> CompUpload(Bitmap& b) {
    BitmapData d;
    Rect all(0, 0, (INT)b.GetWidth(), (INT)b.GetHeight());
    if (b.LockBits(&all, ImageLockModeRead, PixelFormat32bppPARGB, &d) != Ok) return nullptr;
    auto s = CompUpload(d.Scan0, d.Stride, all.Width, all.Height);
    b.UnlockBits(&d);
    return s;
}
