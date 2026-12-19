// Lyra - pictures put together by the graphics card (DirectComposition): the device and surfaces
// shared by the change of layout (ui/LayoutMorph) and the tab overview (ui/Overview).
#pragma once
#include "common/Platform.h"

#include <d3d11.h>
#include <dcomp.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

struct CompDevice {
    Microsoft::WRL::ComPtr<ID3D11Device> d3d;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> ctx;
    Microsoft::WRL::ComPtr<IDCompositionDevice> dc;
};
extern CompDevice g_comp;

// The device is there and works (made again after the driver was reset). `software`: without a
// usable graphics card Windows' own renderer does it.
bool CompEnsure(bool software = false);
void CompWarm();                     // made on another thread meanwhile
bool CompReady();                    // there already, or on its way

// A picture on the card: premultiplied BGRA, or (opaque) one whose alpha does not count.
Microsoft::WRL::ComPtr<IDCompositionSurface> CompUpload(const void* px, int stride, int w, int h, bool opaque = false);
Microsoft::WRL::ComPtr<IDCompositionSurface> CompUpload(Bitmap& b);
