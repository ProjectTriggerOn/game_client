#ifndef RENDERER_H
#define RENDERER_H

#include <d3d11.h>

// HDR scene renderer: 3D renders into an R16G16B16A16_FLOAT colour target with
// an R32G8X24_TYPELESS depth buffer (DSV D32_FLOAT_S8X24_UINT, SRV
// R32_FLOAT_X8X24_TYPELESS), then Renderer_EndScene tone-maps into the
// swap-chain back buffer where UI, sprites, debug geometry and fades draw as
// before. The back buffer has no depth buffer (Core/direct3d.h).
//
// Pipeline contract after Renderer_EndScene(): the back-buffer RTV (no DSV) is
// bound, the fullscreen VS/PS pair is current, the input layout is empty,
// topology is a triangle list, and PS b0/s0 belong to the tone mapper. Every
// draw path that runs afterwards rebinds its own shaders, layout, constant
// buffers and samplers in its *_Begin / draw call, so nothing may rely on the
// pre-BeginScene pipeline surviving. EndScene restores the blend state
// (including blend factor and sample mask) and the rasterizer state because
// 2D/UI paths inherit them; PS b1-b4 (lighting) are left alone because
// light.cpp re-uploads them only when their data changes.

// Loads the fullscreen/tonemap shaders, creates the shared states and builds
// the targets for the current back-buffer size. Reads --tonemap once.
bool Renderer_Initialize(ID3D11Device* device, ID3D11DeviceContext* context);

void Renderer_Finalize();

// Rebuilds the HDR + depth targets for a new back-buffer size. New resources
// go into temporaries and are swapped in only when all creations succeed; on
// failure returns false and keeps the previous targets. width or height == 0
// also returns false. The caller may keep running: the tone map samples by UV,
// so a stale target stretches the picture but never crashes.
bool Renderer_Resize(unsigned int width, unsigned int height);

// Starts a 3D scene: clears and binds the HDR target + scene depth, sets the
// target-size viewport and enables depth testing. Normal mode clears to a
// near-black background; passthrough keeps the pre-HDR 0.1 grey clear. If the
// target size differs from the back buffer (a Renderer_Resize failure in
// OnWindowResize), retries once immediately and then at most once every
// kResizeRetryFrames BeginScene calls, logging each failure.
void Renderer_BeginScene();

// Finishes a 3D scene: unbinds the HDR target (Direct3D_BindBackBuffer) and
// runs the fullscreen tone map into the back buffer.
void Renderer_EndScene();

// Linear exposure multiplier used by the tone map. Defaults to the calibrated
// base exposure at 0 EV bias (kBaseExposure, Graphics/renderer.cpp); the
// graphics.exposure_bias config key sets it. Ignored in passthrough mode.
void Renderer_SetExposure(float exposure);

// Borrowed scene-depth SRV for post-processing. Owned by the renderer; the
// caller must not Release it.
ID3D11ShaderResourceView* Renderer_GetSceneDepthSRV();

#endif // RENDERER_H
