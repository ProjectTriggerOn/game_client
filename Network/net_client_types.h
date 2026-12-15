#pragma once
//=============================================================================
// net_client_types.h
//
// Client-only network types: the debug readout and the conversions between the
// shared sim's vectors and DirectXMath.
//=============================================================================

#include <DirectXMath.h>
#include <cstdint>

#include "sim_math.h"

inline DirectX::XMFLOAT3 ToXM(sim::Vec3 v) { return { v.x, v.y, v.z }; }
inline sim::Vec3 ToSim(const DirectX::XMFLOAT3& v) { return { v.x, v.y, v.z }; }

//-----------------------------------------------------------------------------
// NetworkDebugInfo - what the debug overlay shows, filled by Game_Update from
// the accepted snapshots and the local prediction.
//-----------------------------------------------------------------------------
struct NetworkDebugInfo {
    bool hasData = false;
    uint32_t lastServerTick = 0;
    // Gap between consecutive accepted server ticks: 1 normally, >1 = missed.
    uint32_t tickDelta = 0;
    uint32_t snapshotsPerSecond = 0;

    // Input clock: the server's smoothed lead of our commands, the lead the
    // clock steers to, and the server's cumulative underrun count.
    float inputLead = 0.0f;
    float targetLead = 0.0f;
    uint16_t underruns = 0;

    // Prediction clock resyncs, by InputClock::ActionFor path.
    uint32_t resyncs = 0;
    uint32_t jumps = 0;
    uint32_t pauses = 0;
    uint32_t renumbers = 0;
    // Reconciles that had to correct the prediction.
    uint32_t corrections = 0;
    float lastCorrectionError = 0.0f;

    // Remote players render this many ticks behind the newest snapshot.
    double interpDelayTicks = 0.0;
    uint32_t rttMs = 0;

    // Rate bookkeeping (snapshotsPerSecond is refreshed once a second).
    uint32_t snapshotsThisSecond = 0;
    double snapshotRateTimer = 0.0;
};
