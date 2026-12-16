#ifndef DIRECT3D_H
#define DIRECT3D_H

#include <d3d11.h>
#include <Windows.h>



#define SAFE_RELEASE(o) if (o) { (o)->Release(); o = NULL; }


bool Direct3D_Initialize(HWND hWnd);
void Direct3D_Finalize();

void Direct3D_Clear();
void Direct3D_Present();

unsigned int Direct3D_GetBackBufferWidth();
unsigned int Direct3D_GetBackBufferHeight();

// Returns false on a zero size or a failed ResizeBuffers. Cameras read the
// back-buffer size every frame, so aspect ratio follows on its own.
bool Direct3D_Resize(unsigned int width, unsigned int height);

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
