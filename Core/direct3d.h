#ifndef DIRECT3D_H
#define DIRECT3D_H

#include <d3d11.h>
#include <Windows.h>



#define SAFE_RELEASE(o) if (o) { (o)->Release(); o = NULL; }


bool Direct3D_Initialize(HWND hWnd);
void Direct3D_Finalize();

void Direct3D_Clear();
void Direct3D_Present();

// Bind the swap-chain back buffer as the render target (no depth view) with
// the back-buffer viewport and depth test off. The back buffer carries only
// the composited 2D/UI frame; 3D scenes render into the HDR target
// (Graphics/renderer.h). Unbinds instead of binding null when no view exists.
void Direct3D_BindBackBuffer();
ID3D11RenderTargetView* Direct3D_GetBackBufferRTV();

unsigned int Direct3D_GetBackBufferWidth();
unsigned int Direct3D_GetBackBufferHeight();

// Outcome of Direct3D_Resize. Resizing releases the only back-buffer RTV
// before ResizeBuffers, so recreation can fail with no drawable target left.
enum class Direct3DResizeResult
{
    Ok,         // resized; a back-buffer RTV exists at the new size
    OldUsable,  // resize failed; a valid previous-size back-buffer RTV exists
    NoView,     // resize failed and no drawable back-buffer RTV exists
};

// Resize the swap-chain back buffer. Releases every back-buffer reference
// before ResizeBuffers (FLIP-model requirement), then rebuilds the RTV and
// viewport; cameras recompute aspect from the back-buffer size each frame.
// Callers must not draw or present while Direct3D_HasBackBuffer() is false.
Direct3DResizeResult Direct3D_Resize(unsigned int width, unsigned int height);

// True while a valid back-buffer render target view exists.
bool Direct3D_HasBackBuffer();

// 1 = VSync on, 0 = off (tears when supported and windowed).
void Direct3D_SetVSyncInterval(unsigned int interval);

// DisplayManager goes through these instead of the swap chain. A null `output`
// means the window's output.
bool Direct3D_SetFullscreenState(bool fullscreen, IDXGIOutput* output);
bool Direct3D_ResizeTarget(const DXGI_MODE_DESC* mode);
bool Direct3D_IsFullscreen();
// Snaps a mode to the closest one the output supports. False before the swap
// chain exists.
bool Direct3D_FindClosestMode(IDXGIOutput* output, const DXGI_MODE_DESC* want, DXGI_MODE_DESC* got);

ID3D11Device* Direct3D_GetDevice();
ID3D11DeviceContext* Direct3D_GetDeviceContext();

// Borrowed pointer; do not Release. Callers must drop any GetBuffer reference
// before returning (a live reference breaks ResizeBuffers on a FLIP chain).
IDXGISwapChain* Direct3D_GetSwapChain();

void Direct3D_SetDepthEnable(bool enable);
void Direct3D_SetDepthWriteEnable(bool enable);
void Direct3D_SetCullMode(D3D11_CULL_MODE mode);

#endif // DIRECT3D_H
