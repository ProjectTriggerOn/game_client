#pragma once

// Scale applied through ModelDrawUnlit's tint to unlit surfaces (sky dome and
// weapon reticles). They bypass scene lighting but still pass through the HDR
// exposure (kBaseExposure at 0 EV, Graphics/renderer.cpp) and ACES, which
// over-brightens them relative to the pre-HDR renderer and pushes the red-dot
// reticle toward orange.
//
// Chosen so captured sky brightness and the reticle core match the pre-HDR
// baseline at the default exposure; the small blue shift in the reticle comes
// from ACES's colour matrices. Re-calibrate together with kBaseExposure or the
// tone map.
namespace UnlitCompensation
{
constexpr float kHdrTint = 0.46f;
}
