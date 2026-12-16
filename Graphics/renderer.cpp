// HDR scene colour target (R16G16B16A16_FLOAT), readable depth target
// (R32G8X24_TYPELESS / D32_FLOAT_S8X24_UINT) and the fullscreen tone-map pass
// that composites the scene into the swap-chain back buffer.

#include "renderer.h"

#include <wrl/client.h>

#include <cstddef>
#include <fstream>
#include <vector>

#include "color_math.h"
#include "config.h"
#include "debug_ostream.h"
#include "direct3d.h"
#include "frame_capture.h"

using Microsoft::WRL::ComPtr;

namespace
{
    // Must match Shaders/tonemap_ps.hlsl's cbuffer TonemapParams (b0).
    struct TonemapParams
    {
        float        exposure;      // linear multiplier
        unsigned int passthrough;   // non-zero: bypass exposure/ACES/sRGB encode
        float        pad[2];        // 16-byte cbuffer alignment
    };
    static_assert(sizeof(TonemapParams) == 16,
                  "TonemapParams must match Shaders/tonemap_ps.hlsl's 16-byte cbuffer");
    static_assert(offsetof(TonemapParams, passthrough) == 4,
                  "TonemapParams::passthrough must stay at offset 4 to match tonemap_ps.hlsl");

    ID3D11Device*        g_pDevice  = nullptr;
    ID3D11DeviceContext* g_pContext = nullptr;

    ID3D11VertexShader*  g_pFullscreenVS = nullptr;
    ID3D11PixelShader*   g_pTonemapPS    = nullptr;
    ID3D11Buffer*        g_pTonemapCB    = nullptr;
    ID3D11SamplerState*  g_pPointClamp   = nullptr;
    ID3D11RasterizerState* g_pCullNone   = nullptr;

    ID3D11Texture2D*          g_pSceneColor    = nullptr;
    ID3D11RenderTargetView*   g_pSceneRTV      = nullptr;
    ID3D11ShaderResourceView* g_pSceneSRV      = nullptr;
    ID3D11Texture2D*          g_pSceneDepth    = nullptr;
    ID3D11DepthStencilView*   g_pSceneDSV      = nullptr;
    ID3D11ShaderResourceView* g_pSceneDepthSRV = nullptr;
    D3D11_VIEWPORT            g_Viewport{};

    float g_exposure    = 1.0f;
    bool  g_passthrough = false;

    // Base exposure before the graphics.exposure_bias EV offset. Chosen by
    // matching captured region brightness and channel means against the
    // pre-HDR baseline at 0 EV; re-calibrate with new baselines if the lighting
    // model or tone map changes.
    // Known deviation: the point-light specular in
    // Shaders/lighting_common.hlsli (PointLightContribution) applies range
    // attenuation to the diffuse term only, so every warm lamp tints every lit
    // surface at any distance; after the sRGB decode the red-dominant lamps
    // dominate the midtones and lit FBX surfaces read brown. Unlit surfaces
    // (sky dome, reticles) compensate separately through
    // UnlitCompensation::kHdrTint (Graphics/unlit_compensation.h).
    constexpr float kBaseExposure = 3.2f;

    // Renderer_Resize can fail when the swap chain changes size, and no
    // further WM_SIZE arrives for that same size. Retry the first mismatch
    // immediately, then at most once per kResizeRetryFrames BeginScene calls
    // so the log cannot be flooded.
    constexpr unsigned long kResizeRetryFrames = 60;

    unsigned int  g_targetWidth          = 0;
    unsigned int  g_targetHeight         = 0;
    unsigned long g_sceneFrameCount      = 0;   // BeginScene calls since boot
    unsigned long g_lastResizeRetryFrame = 0;
    bool          g_resizeRetryAttempted = false;

    // Minimal .cso file-read helper (same shape as UI/ui_d3d11_renderer.cpp).
    bool ReadFile(const char* path, std::vector<char>& out)
    {
        std::ifstream ifs(path, std::ios::binary | std::ios::ate);
        if (!ifs) return false;
        const std::streamsize size = ifs.tellg();
        if (size <= 0) return false;
        ifs.seekg(0, std::ios::beg);
        out.resize(static_cast<size_t>(size));
        ifs.read(out.data(), size);
        return ifs.good();
    }

    void ReleaseSceneTargets()
    {
        SAFE_RELEASE(g_pSceneColor)
        SAFE_RELEASE(g_pSceneRTV)
        SAFE_RELEASE(g_pSceneSRV)
        SAFE_RELEASE(g_pSceneDepth)
        SAFE_RELEASE(g_pSceneDSV)
        SAFE_RELEASE(g_pSceneDepthSRV)
        g_Viewport = D3D11_VIEWPORT{};
    }
}

bool Renderer_Initialize(ID3D11Device* device, ID3D11DeviceContext* context)
{
    if (!device || !context)
    {
        hal::dout << "Renderer_Initialize() : the given device or device context is invalid" << std::endl;
        return false;
    }

    g_pDevice  = device;
    g_pContext = context;
    // Set the calibrated base exposure before the tone-map cbuffer exists;
    // the config subscription below re-applies it with the user's EV bias.
    g_exposure = ColorMath::ExposureFromBias(kBaseExposure, 0.0f);
    // Read once: capture runs cannot change --tonemap after boot.
    g_passthrough = FrameCapture_GetOptions().tonemapPassthrough;

    std::vector<char> vsBlob;
    std::vector<char> psBlob;
    if (!ReadFile("resource/shader/fullscreen_vs.cso", vsBlob))
    {
        hal::dout << "Renderer_Initialize() : failed to load resource/shader/fullscreen_vs.cso" << std::endl;
        Renderer_Finalize();
        return false;
    }
    if (!ReadFile("resource/shader/tonemap_ps.cso", psBlob))
    {
        hal::dout << "Renderer_Initialize() : failed to load resource/shader/tonemap_ps.cso" << std::endl;
        Renderer_Finalize();
        return false;
    }

    if (FAILED(device->CreateVertexShader(vsBlob.data(), vsBlob.size(), nullptr, &g_pFullscreenVS)))
    {
        hal::dout << "Renderer_Initialize() : failed to create the fullscreen vertex shader" << std::endl;
        Renderer_Finalize();
        return false;
    }
    if (FAILED(device->CreatePixelShader(psBlob.data(), psBlob.size(), nullptr, &g_pTonemapPS)))
    {
        hal::dout << "Renderer_Initialize() : failed to create the tonemap pixel shader" << std::endl;
        Renderer_Finalize();
        return false;
    }

    // Tone-map parameters (b0): static apart from the exposure setter.
    TonemapParams params{};
    params.exposure    = g_exposure;
    params.passthrough = g_passthrough ? 1u : 0u;

    D3D11_BUFFER_DESC cbDesc{};
    cbDesc.Usage     = D3D11_USAGE_DEFAULT;
    cbDesc.ByteWidth = static_cast<UINT>(sizeof(TonemapParams));
    cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;

    D3D11_SUBRESOURCE_DATA cbData{};
    cbData.pSysMem = &params;

    if (FAILED(device->CreateBuffer(&cbDesc, &cbData, &g_pTonemapCB)))
    {
        hal::dout << "Renderer_Initialize() : failed to create the tonemap constant buffer" << std::endl;
        Renderer_Finalize();
        return false;
    }

    // Live exposure bias in EV: +1 doubles the exposure. Subscribe only after
    // the constant buffer exists - Subscribe fires the handler immediately
    // when the key is present, and that handler uploads through
    // Renderer_SetExposure. A missing key simply keeps the base exposure.
    Config::GetInstance().Subscribe("graphics.exposure_bias", [](const ConfigValue& v) {
        Renderer_SetExposure(ColorMath::ExposureFromBias(kBaseExposure,
            static_cast<float>(v.AsFloat())));
    });

    // Point sampling at the exact texel centre: the fullscreen triangle's UVs
    // map each back-buffer pixel 1:1 onto one HDR texel.
    D3D11_SAMPLER_DESC samplerDesc{};
    samplerDesc.Filter         = D3D11_FILTER_MIN_MAG_MIP_POINT;
    samplerDesc.AddressU       = D3D11_TEXTURE_ADDRESS_CLAMP;
    samplerDesc.AddressV       = D3D11_TEXTURE_ADDRESS_CLAMP;
    samplerDesc.AddressW       = D3D11_TEXTURE_ADDRESS_CLAMP;
    samplerDesc.ComparisonFunc = D3D11_COMPARISON_NEVER;
    samplerDesc.MinLOD         = 0.0f;
    samplerDesc.MaxLOD         = D3D11_FLOAT32_MAX;

    if (FAILED(device->CreateSamplerState(&samplerDesc, &g_pPointClamp)))
    {
        hal::dout << "Renderer_Initialize() : failed to create the point-clamp sampler" << std::endl;
        Renderer_Finalize();
        return false;
    }

    // The fullscreen triangle must survive whichever face winding it has.
    D3D11_RASTERIZER_DESC rasterDesc{};
    rasterDesc.FillMode              = D3D11_FILL_SOLID;
    rasterDesc.CullMode              = D3D11_CULL_NONE;
    rasterDesc.DepthClipEnable       = TRUE;
    rasterDesc.MultisampleEnable     = FALSE;
    rasterDesc.AntialiasedLineEnable = FALSE;

    if (FAILED(device->CreateRasterizerState(&rasterDesc, &g_pCullNone)))
    {
        hal::dout << "Renderer_Initialize() : failed to create the fullscreen rasterizer state" << std::endl;
        Renderer_Finalize();
        return false;
    }

    if (!Renderer_Resize(Direct3D_GetBackBufferWidth(), Direct3D_GetBackBufferHeight()))
    {
        hal::dout << "Renderer_Initialize() : failed to create the HDR/depth targets" << std::endl;
        Renderer_Finalize();
        return false;
    }

    return true;
}

void Renderer_Finalize()
{
    ReleaseSceneTargets();
    SAFE_RELEASE(g_pCullNone)
    SAFE_RELEASE(g_pPointClamp)
    SAFE_RELEASE(g_pTonemapCB)
    SAFE_RELEASE(g_pTonemapPS)
    SAFE_RELEASE(g_pFullscreenVS)

    g_pDevice      = nullptr;
    g_pContext     = nullptr;
    g_exposure     = 1.0f;
    g_passthrough  = false;

    g_targetWidth          = 0;
    g_targetHeight         = 0;
    g_sceneFrameCount      = 0;
    g_lastResizeRetryFrame = 0;
    g_resizeRetryAttempted = false;
}

bool Renderer_Resize(unsigned int width, unsigned int height)
{
    if (!g_pDevice || width == 0 || height == 0) return false;

    // Build everything into temporaries first: a failure below must leave the
    // current targets untouched and still usable.
    ComPtr<ID3D11Texture2D>          sceneColor;
    ComPtr<ID3D11RenderTargetView>   sceneRTV;
    ComPtr<ID3D11ShaderResourceView> sceneSRV;
    ComPtr<ID3D11Texture2D>          sceneDepth;
    ComPtr<ID3D11DepthStencilView>   sceneDSV;
    ComPtr<ID3D11ShaderResourceView> sceneDepthSRV;

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width              = width;
    desc.Height             = height;
    desc.MipLevels          = 1;
    desc.ArraySize          = 1;
    desc.Format             = DXGI_FORMAT_R16G16B16A16_FLOAT;
    desc.SampleDesc.Count   = 1;
    desc.SampleDesc.Quality = 0;
    desc.Usage              = D3D11_USAGE_DEFAULT;
    desc.BindFlags          = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    desc.CPUAccessFlags     = 0;
    desc.MiscFlags          = 0;

    HRESULT hr = g_pDevice->CreateTexture2D(&desc, nullptr, &sceneColor);
    if (FAILED(hr)) { hal::dout << "Renderer_Resize() : failed to create the HDR texture" << std::endl; return false; }
    hr = g_pDevice->CreateRenderTargetView(sceneColor.Get(), nullptr, &sceneRTV);
    if (FAILED(hr)) { hal::dout << "Renderer_Resize() : failed to create the HDR render target view" << std::endl; return false; }
    hr = g_pDevice->CreateShaderResourceView(sceneColor.Get(), nullptr, &sceneSRV);
    if (FAILED(hr)) { hal::dout << "Renderer_Resize() : failed to create the HDR shader resource view" << std::endl; return false; }

    // Scene depth: typeless texture, float depth + stencil view, depth-only SRV
    // (the stencil bits are not exposed as an SRV).
    desc.Format    = DXGI_FORMAT_R32G8X24_TYPELESS;
    desc.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;

    hr = g_pDevice->CreateTexture2D(&desc, nullptr, &sceneDepth);
    if (FAILED(hr)) { hal::dout << "Renderer_Resize() : failed to create the scene depth texture" << std::endl; return false; }

    D3D11_DEPTH_STENCIL_VIEW_DESC dsvDesc{};
    dsvDesc.Format        = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
    dsvDesc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
    dsvDesc.Texture2D.MipSlice = 0;
    hr = g_pDevice->CreateDepthStencilView(sceneDepth.Get(), &dsvDesc, &sceneDSV);
    if (FAILED(hr)) { hal::dout << "Renderer_Resize() : failed to create the scene depth-stencil view" << std::endl; return false; }

    D3D11_SHADER_RESOURCE_VIEW_DESC depthSrvDesc{};
    depthSrvDesc.Format                        = DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
    depthSrvDesc.ViewDimension                 = D3D11_SRV_DIMENSION_TEXTURE2D;
    depthSrvDesc.Texture2D.MostDetailedMip     = 0;
    depthSrvDesc.Texture2D.MipLevels           = 1;
    hr = g_pDevice->CreateShaderResourceView(sceneDepth.Get(), &depthSrvDesc, &sceneDepthSRV);
    if (FAILED(hr)) { hal::dout << "Renderer_Resize() : failed to create the scene depth shader resource view" << std::endl; return false; }

    // Every creation succeeded: replace the old target set.
    ReleaseSceneTargets();
    g_pSceneColor    = sceneColor.Detach();
    g_pSceneRTV      = sceneRTV.Detach();
    g_pSceneSRV      = sceneSRV.Detach();
    g_pSceneDepth    = sceneDepth.Detach();
    g_pSceneDSV      = sceneDSV.Detach();
    g_pSceneDepthSRV = sceneDepthSRV.Detach();

    g_Viewport.TopLeftX = 0.0f;
    g_Viewport.TopLeftY = 0.0f;
    g_Viewport.Width    = static_cast<FLOAT>(width);
    g_Viewport.Height   = static_cast<FLOAT>(height);
    g_Viewport.MinDepth = 0.0f;
    g_Viewport.MaxDepth = 1.0f;

    g_targetWidth          = width;
    g_targetHeight         = height;
    g_resizeRetryAttempted = false;   // a new mismatch retries immediately

    return true;
}

void Renderer_BeginScene()
{
    if (!g_pContext || !g_pSceneRTV || !g_pSceneDSV) return;

    ++g_sceneFrameCount;

    // Retry a failed resize: Renderer_Resize may have failed in OnWindowResize,
    // after which no further WM_SIZE for that size arrives and the targets stay
    // mismatched. Retry immediately once, then at most once every
    // kResizeRetryFrames calls; every failed attempt is logged.
    const unsigned int backBufferWidth  = Direct3D_GetBackBufferWidth();
    const unsigned int backBufferHeight = Direct3D_GetBackBufferHeight();
    const bool sizeMismatch = backBufferWidth != 0 && backBufferHeight != 0 &&
        (backBufferWidth != g_targetWidth || backBufferHeight != g_targetHeight);
    if (sizeMismatch)
    {
        const bool retryDue = !g_resizeRetryAttempted ||
            g_sceneFrameCount - g_lastResizeRetryFrame >= kResizeRetryFrames;
        if (retryDue)
        {
            g_resizeRetryAttempted = true;
            g_lastResizeRetryFrame = g_sceneFrameCount;
            if (Renderer_Resize(backBufferWidth, backBufferHeight))
            {
                hal::dout << "Renderer_BeginScene() : HDR targets caught up to the back buffer ("
                          << backBufferWidth << "x" << backBufferHeight << ")" << std::endl;
            }
            else
            {
                hal::dout << "Renderer_BeginScene() : HDR targets are " << g_targetWidth << "x"
                          << g_targetHeight << " but the back buffer is " << backBufferWidth
                          << "x" << backBufferHeight << "; retry failed" << std::endl;
            }
        }
    }

    // Normal mode clears to a near-black background; passthrough keeps the
    // pre-HDR 0.1 grey clear so verification captures match the old
    // direct-to-back-buffer run.
    const float background = g_passthrough ? 0.1f : 0.01f;
    const float clearColor[4] = { background, background, background, 1.0f };
    g_pContext->ClearRenderTargetView(g_pSceneRTV, clearColor);
    g_pContext->ClearDepthStencilView(g_pSceneDSV, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);

    g_pContext->OMSetRenderTargets(1, &g_pSceneRTV, g_pSceneDSV);
    g_pContext->RSSetViewports(1, &g_Viewport);
    Direct3D_SetDepthEnable(true);
}

void Renderer_EndScene()
{
    if (!g_pContext || !g_pSceneSRV) return;

    // Save the state that the 2D/UI paths inherit from us.
    ID3D11BlendState* previousBlend = nullptr;
    FLOAT             previousBlendFactor[4] = {};
    UINT              previousSampleMask = 0;
    g_pContext->OMGetBlendState(&previousBlend, previousBlendFactor, &previousSampleMask);

    ID3D11RasterizerState* previousRaster = nullptr;
    g_pContext->RSGetState(&previousRaster);

    // Switch to the back buffer. This unbinds the HDR RTV (so it can safely be
    // read as an SRV below) and the scene DSV, and turns depth testing off for
    // everything drawn after the scene.
    Direct3D_BindBackBuffer();

    g_pContext->IASetInputLayout(nullptr);
    g_pContext->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_pContext->VSSetShader(g_pFullscreenVS, nullptr, 0);
    g_pContext->PSSetShader(g_pTonemapPS, nullptr, 0);
    g_pContext->PSSetConstantBuffers(0, 1, &g_pTonemapCB);
    g_pContext->PSSetShaderResources(0, 1, &g_pSceneSRV);
    g_pContext->PSSetSamplers(0, 1, &g_pPointClamp);

    const FLOAT noBlendFactor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    g_pContext->OMSetBlendState(nullptr, noBlendFactor, 0xFFFFFFFF);
    g_pContext->RSSetState(g_pCullNone);

    g_pContext->Draw(3, 0);

    // Drop the scene SRV once it has been read: the next BeginScene binds the
    // same texture as a render target (a still-bound SRV would be a hazard),
    // and a resize must not trip on a reference the context still holds.
    ID3D11ShaderResourceView* noSRV = nullptr;
    g_pContext->PSSetShaderResources(0, 1, &noSRV);

    g_pContext->OMSetBlendState(previousBlend, previousBlendFactor, previousSampleMask);
    g_pContext->RSSetState(previousRaster);

    if (previousBlend)  previousBlend->Release();
    if (previousRaster) previousRaster->Release();
}

void Renderer_SetExposure(float exposure)
{
    g_exposure = exposure;
    if (!g_pContext || !g_pTonemapCB) return;

    TonemapParams params{};
    params.exposure    = g_exposure;
    params.passthrough = g_passthrough ? 1u : 0u;
    g_pContext->UpdateSubresource(g_pTonemapCB, 0, nullptr, &params, 0, 0);
}

ID3D11ShaderResourceView* Renderer_GetSceneDepthSRV()
{
    return g_pSceneDepthSRV;
}
