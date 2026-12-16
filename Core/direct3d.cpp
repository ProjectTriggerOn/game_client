#include <d3d11.h>
#include <dxgi1_5.h>   // IDXGIFactory5 / DXGI_FEATURE_PRESENT_ALLOW_TEARING
#include "direct3d.h"
#include "debug_ostream.h"

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")

static ID3D11Device* g_pDevice = nullptr;
static ID3D11DeviceContext* g_pDeviceContext = nullptr;
static IDXGISwapChain* g_pSwapChain = nullptr;

// ResizeBuffers must pass the same flags the swap chain was created with.
static UINT g_SwapChainFlags = 0;
static UINT g_VSyncInterval  = 1;      // 1 = VSync on (Config subscriber overrides)
static bool g_AllowTearing   = false;  // true only when the OS/driver supports it
static ID3D11BlendState* g_pBlendStateMultiply = nullptr;
static ID3D11DepthStencilState* g_pDepthStencilStateDepthDisable = nullptr;
static ID3D11DepthStencilState* g_pDepthStencilStateDepthEnable = nullptr;
static ID3D11DepthStencilState* g_pDepthStencilStateDepthNoWrite = nullptr;
static ID3D11RasterizerState* g_pRasterizerStateCullBack = nullptr;
static ID3D11RasterizerState* g_pRasterizerStateCullNone = nullptr;

// The back buffer holds only the composited frame (UI, 2D sprites, debug
// overlays, fades); 3D scenes render into the renderer's HDR target with their
// own depth buffer (Graphics/renderer.h).
static ID3D11RenderTargetView* g_pRenderTargetView = nullptr;
static D3D11_TEXTURE2D_DESC g_BackBufferDesc{};
static D3D11_VIEWPORT g_Viewport{};

static bool configureBackBuffer();
static void releaseBackBuffer();


// Uses a temporary factory since the device doesn't exist yet. Returns false
// before Windows 10.
static bool QueryTearingSupport()
{
    IDXGIFactory5* factory5 = nullptr;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory5))) || !factory5)
        return false;
    BOOL allow = FALSE;
    HRESULT hr = factory5->CheckFeatureSupport(
        DXGI_FEATURE_PRESENT_ALLOW_TEARING, &allow, sizeof(allow));
    factory5->Release();
    return SUCCEEDED(hr) && allow;
}

bool Direct3D_Initialize(HWND hWnd)
{
    // Mode switch is needed for exclusive-fullscreen resolution changes.
    g_AllowTearing   = QueryTearingSupport();
    g_SwapChainFlags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH
                     | (g_AllowTearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0u);

    DXGI_SWAP_CHAIN_DESC swap_chain_desc{};
    swap_chain_desc.Windowed = TRUE;
    swap_chain_desc.BufferCount = 2;
    // BufferDesc.Width/Height left at 0: swap chain auto-sizes to the window
    swap_chain_desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    swap_chain_desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    swap_chain_desc.SampleDesc.Count = 1;
    swap_chain_desc.SampleDesc.Quality = 0;
    swap_chain_desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    swap_chain_desc.OutputWindow = hWnd;
    swap_chain_desc.Flags = g_SwapChainFlags;

	UINT device_flags = 0;

#if defined(DEBUG) || defined(_DEBUG)
    device_flags |= D3D11_CREATE_DEVICE_DEBUG;
#endif

    D3D_FEATURE_LEVEL levels[] = {
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0
    };
    
    D3D_FEATURE_LEVEL feature_level = D3D_FEATURE_LEVEL_11_0;
 
    HRESULT hr = D3D11CreateDeviceAndSwapChain(
        nullptr,
        D3D_DRIVER_TYPE_HARDWARE,
        nullptr,
        device_flags,
        levels,
        ARRAYSIZE(levels),
        D3D11_SDK_VERSION,
        &swap_chain_desc,
        &g_pSwapChain,
        &g_pDevice,
        &feature_level,
        &g_pDeviceContext);

    if (FAILED(hr)) {
		hal::dout << "Direct3D_Initialize() : D3D11CreateDeviceAndSwapChain failed" << std::endl;
		Direct3D_Finalize();
        return false;
    }

	// DisplayManager owns all mode switches; DXGI's Alt+Enter would desync it.
	{
		IDXGIFactory* factory = nullptr;
		if (SUCCEEDED(g_pSwapChain->GetParent(IID_PPV_ARGS(&factory))) && factory) {
			factory->MakeWindowAssociation(hWnd, DXGI_MWA_NO_ALT_ENTER);
			factory->Release();
		}
	}

	if (!configureBackBuffer()) {
		hal::dout << "Direct3D_Initialize() : failed to configure the back buffer" << std::endl;
		Direct3D_Finalize();
		return false;
	}

	D3D11_BLEND_DESC bd = {};
	bd.AlphaToCoverageEnable = FALSE;
	bd.IndependentBlendEnable = FALSE;
	bd.RenderTarget[0].BlendEnable = TRUE;
	bd.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
	bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
	bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
	bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
	bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
	bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
	bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;

	g_pDevice->CreateBlendState(&bd, &g_pBlendStateMultiply);

	float blend_factor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
	g_pDeviceContext->OMSetBlendState(g_pBlendStateMultiply, blend_factor, 0xffffffff);

	D3D11_DEPTH_STENCIL_DESC dsd = {};
	dsd.DepthFunc = D3D11_COMPARISON_LESS;
	dsd.StencilEnable = FALSE;
	dsd.DepthEnable = FALSE;
	dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
	g_pDevice->CreateDepthStencilState(&dsd, &g_pDepthStencilStateDepthDisable);

	dsd.DepthEnable = TRUE;
	dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
	g_pDevice->CreateDepthStencilState(&dsd, &g_pDepthStencilStateDepthEnable);

	// Test on, write off: decals and particles are occluded without writing depth.
	dsd.DepthEnable = TRUE;
	dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
	g_pDevice->CreateDepthStencilState(&dsd, &g_pDepthStencilStateDepthNoWrite);

	Direct3D_SetDepthEnable(true);

	D3D11_RASTERIZER_DESC rd = {};
	rd.FillMode = D3D11_FILL_SOLID;
	rd.CullMode = D3D11_CULL_BACK;
	rd.DepthClipEnable = TRUE;
	rd.MultisampleEnable = FALSE;
	g_pDevice->CreateRasterizerState(&rd, &g_pRasterizerStateCullBack);
	g_pDeviceContext->RSSetState(g_pRasterizerStateCullBack);

	rd.CullMode = D3D11_CULL_NONE;
	hr = g_pDevice->CreateRasterizerState(&rd, &g_pRasterizerStateCullNone);
	if (FAILED(hr)) {
		hal::dout << "Direct3D_Initialize() : failed to create the cull-none rasterizer state" << std::endl;
		Direct3D_Finalize();
		return false;
	}

    return true;
}

void Direct3D_Finalize()
{
	SAFE_RELEASE(g_pDepthStencilStateDepthDisable)
	SAFE_RELEASE(g_pDepthStencilStateDepthEnable)
	SAFE_RELEASE(g_pDepthStencilStateDepthNoWrite)
	SAFE_RELEASE(g_pBlendStateMultiply)
	SAFE_RELEASE(g_pRasterizerStateCullBack)
	SAFE_RELEASE(g_pRasterizerStateCullNone)

	releaseBackBuffer();

	// DXGI forbids releasing a swap chain in exclusive fullscreen.
	if (g_pSwapChain) g_pSwapChain->SetFullscreenState(FALSE, nullptr);

	SAFE_RELEASE(g_pSwapChain)
	SAFE_RELEASE(g_pDeviceContext)
	SAFE_RELEASE(g_pDevice)
}

Direct3DResizeResult Direct3D_Resize(unsigned int width, unsigned int height)
{
	if (!g_pSwapChain || !g_pDevice || !g_pDeviceContext || width == 0 || height == 0)
		return Direct3DResizeResult::NoView;

	// FLIP model requires every outstanding back-buffer reference released before
	// ResizeBuffers; releaseBackBuffer() drops the RTV (the only GetBuffer
	// reference we hold). Unbind first: a bound render target keeps a reference.
	g_pDeviceContext->OMSetRenderTargets(0, nullptr, nullptr);
	g_pDeviceContext->Flush();
	releaseBackBuffer();

	HRESULT hr = g_pSwapChain->ResizeBuffers(
		0, width, height, DXGI_FORMAT_UNKNOWN, g_SwapChainFlags);
	if (FAILED(hr)) {
		hal::dout << "ResizeBuffers failed" << std::endl;
		// A failed ResizeBuffers leaves the swap chain at its old size, but the
		// RTV was already released above. Rebuild that old-size view so the
		// caller can keep drawing at the previous resolution.
		if (configureBackBuffer())
			return Direct3DResizeResult::OldUsable;
		hal::dout << "Direct3D_Resize() : could not rebuild a back-buffer view after ResizeBuffers failed" << std::endl;
		return Direct3DResizeResult::NoView;
	}

	// Rebuilds the RTV/viewport and re-reads g_BackBufferDesc, so the size
	// getters and camera aspect ratios pick up the new size.
	if (configureBackBuffer())
		return Direct3DResizeResult::Ok;

	// ResizeBuffers succeeded but the new render target view could not be created.
	hal::dout << "Direct3D_Resize() : could not create a back-buffer view after ResizeBuffers succeeded" << std::endl;
	return Direct3DResizeResult::NoView;
}

bool Direct3D_HasBackBuffer()
{
	return g_pRenderTargetView != nullptr;
}

void Direct3D_SetVSyncInterval(unsigned int interval)
{
	g_VSyncInterval = interval;
}

bool Direct3D_SetFullscreenState(bool fullscreen, IDXGIOutput* output)
{
	if (!g_pSwapChain) return false;
	return SUCCEEDED(g_pSwapChain->SetFullscreenState(fullscreen ? TRUE : FALSE, output));
}

bool Direct3D_ResizeTarget(const DXGI_MODE_DESC* mode)
{
	if (!g_pSwapChain || !mode) return false;
	return SUCCEEDED(g_pSwapChain->ResizeTarget(mode));
}

bool Direct3D_IsFullscreen()
{
	if (!g_pSwapChain) return false;
	BOOL fs = FALSE;
	g_pSwapChain->GetFullscreenState(&fs, nullptr);
	return fs == TRUE;
}

bool Direct3D_FindClosestMode(IDXGIOutput* output, const DXGI_MODE_DESC* want, DXGI_MODE_DESC* got)
{
	if (!output || !want || !got || !g_pDevice) return false;
	return SUCCEEDED(output->FindClosestMatchingMode(want, got, g_pDevice));
}

void Direct3D_Clear()
{
	// The main loop skips frames without a back-buffer view; guard direct callers.
	if (!g_pDeviceContext || !g_pRenderTargetView) return;

	// Clear the composited colour target and rebind the back buffer.
	float clear_color[4] = { 0.1f, 0.1f, 0.1f, 1.0f };
	g_pDeviceContext->ClearRenderTargetView(g_pRenderTargetView, clear_color);

	Direct3D_BindBackBuffer();
}

void Direct3D_BindBackBuffer()
{
	if (!g_pDeviceContext) return;
	if (!g_pRenderTargetView)
	{
		// No drawable view: unbind any render target instead of binding null.
		g_pDeviceContext->OMSetRenderTargets(0, nullptr, nullptr);
		return;
	}
	g_pDeviceContext->OMSetRenderTargets(1, &g_pRenderTargetView, nullptr);
	g_pDeviceContext->RSSetViewports(1, &g_Viewport);
	Direct3D_SetDepthEnable(false);
}

void Direct3D_Present()
{
	if (!g_pSwapChain || !g_pRenderTargetView) return;

	// Tearing is only legal with sync interval 0, when the OS supports it, and
	// not in exclusive fullscreen.
	UINT flags = (g_VSyncInterval == 0 && g_AllowTearing && !Direct3D_IsFullscreen())
		? DXGI_PRESENT_ALLOW_TEARING : 0u;
	g_pSwapChain->Present(g_VSyncInterval, flags);
}

unsigned int Direct3D_GetBackBufferWidth()
{
	return g_BackBufferDesc.Width;
}

unsigned int Direct3D_GetBackBufferHeight()
{
	return g_BackBufferDesc.Height;
}

ID3D11Device* Direct3D_GetDevice()
{
	return g_pDevice;
}

ID3D11DeviceContext* Direct3D_GetDeviceContext()
{
	return g_pDeviceContext;
}

IDXGISwapChain* Direct3D_GetSwapChain()
{
	return g_pSwapChain;
}

ID3D11RenderTargetView* Direct3D_GetBackBufferRTV()
{
	return g_pRenderTargetView;
}

void Direct3D_SetDepthEnable(bool enable)
{
	if (enable)
	{
		g_pDeviceContext->OMSetDepthStencilState(g_pDepthStencilStateDepthEnable, NULL);
	}
	else
	{
		g_pDeviceContext->OMSetDepthStencilState(g_pDepthStencilStateDepthDisable, NULL);
	}
}

// Depth test stays on; only depth writes toggle.
void Direct3D_SetDepthWriteEnable(bool enable)
{
	if (enable)
		g_pDeviceContext->OMSetDepthStencilState(g_pDepthStencilStateDepthEnable, NULL);
	else
		g_pDeviceContext->OMSetDepthStencilState(g_pDepthStencilStateDepthNoWrite, NULL);
}

void Direct3D_SetCullMode(D3D11_CULL_MODE mode)
{
	switch (mode)
	{
	case D3D11_CULL_BACK:
		g_pDeviceContext->RSSetState(g_pRasterizerStateCullBack);
		break;
	case D3D11_CULL_NONE:
		g_pDeviceContext->RSSetState(g_pRasterizerStateCullNone);
		break;
	default:
		break;
	}
}

bool configureBackBuffer()
{
	HRESULT hr;

	ID3D11Texture2D* back_buffer_pointer = nullptr;

	hr = g_pSwapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&back_buffer_pointer);
	if (FAILED(hr)) {
		hal::dout << "Failed to get back buffer" << std::endl;
		return false;
	}

	// Record the size before creating the view: if RTV creation fails the swap
	// chain has still adopted this size, so callers must see the real dimensions.
	back_buffer_pointer->GetDesc(&g_BackBufferDesc);

	hr = g_pDevice->CreateRenderTargetView(back_buffer_pointer, nullptr, &g_pRenderTargetView);
	if (FAILED(hr)) {
		back_buffer_pointer->Release();
		hal::dout << "Failed to create render target view" << std::endl;
		return false;
	}

	back_buffer_pointer->Release();

	g_Viewport.TopLeftX = 0.0f;
	g_Viewport.TopLeftY = 0.0f;
	g_Viewport.Width = static_cast<FLOAT>(g_BackBufferDesc.Width);
	g_Viewport.Height = static_cast<FLOAT>(g_BackBufferDesc.Height);
	g_Viewport.MinDepth = 0.0f;
	g_Viewport.MaxDepth = 1.0f;
	g_pDeviceContext->RSSetViewports(1, &g_Viewport);

	return true;
}

void releaseBackBuffer()
{
	SAFE_RELEASE(g_pRenderTargetView)
}
