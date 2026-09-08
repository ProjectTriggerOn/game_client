// Dynamic crosshair inner-gap math: pure, client-only (the server has no
// crosshair), unit-tested by Game/tests/test_crosshair_gap.cpp.
#pragma once

#include "../Network/recoil_math.h"

#include <cmath>

namespace Crosshair {

// rad -> px: tuned so bloomMax (1.5° ≈ 0.026 rad) lands ~24px at 1080p.
constexpr float PX_PER_RAD = 900.0f;
// The punch pulse opens the gap wider than the cone it represents: it is
// fire feedback, not a hit-uncertainty readout.
constexpr float PUNCH_PX_PER_RAD = PX_PER_RAD * 2.5f;
// Gap with a fully settled crosshair (no spread, no punch).
constexpr float GAP_BASE_PX = 4.0f;
// Visual cap applied AFTER smoothing: the punch pulse alone is ~470px at the
// 12° PUNCH_MAX, which would push the arms off-screen.
constexpr float GAP_MAX_PX = 36.0f;

//-----------------------------------------------------------------------------
// GapTargetPixels — the inner gap the crosshair eases toward, derived from the
// shooter's recoil pool. Owning the choice of punch component here (rather
// than taking a pre-summed offset from the camera) is the point: the camera
// stores punch+shotKick, and shotKick must never reach the gap.
//-----------------------------------------------------------------------------
inline float GapTargetPixels(const RecoilMath::RecoilState& rs,
                             uint8_t teamId, bool ads)
{
    const float spreadRad =
        RecoilMath::RecoilSpreadRadians(teamId, ads, rs.bloomDeg, 0.0f);
    // Decaying punch only: shotKick is a permanent aim offset the camera
    // already follows, and summing it would pin the gap at GAP_MAX.
    const float punchRad = rs.punchPitch;
    return GAP_BASE_PX
         + spreadRad * PX_PER_RAD
         + std::fabs(punchRad) * PUNCH_PX_PER_RAD;
}

// Applied to the eased state itself so recovery eases down from the visible
// GAP_MAX instead of stalling while a hidden higher value decays.
inline float ClampGap(float gapPx)
{
    return gapPx > GAP_MAX_PX ? GAP_MAX_PX : gapPx;
}

} // namespace Crosshair
