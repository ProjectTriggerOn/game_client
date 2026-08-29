#pragma once
// Derives discrete audio events from server snapshots (there are no audio
// event packets). No audio API or globals: all carried state lives in
// AudioEventState so tests can drive it without a sound device.
#include "audio.h"
#include "../Network/net_common.h"

// playerId sentinel: local player or UI, played 2D with no distance falloff.
constexpr uint8_t AUDIO_EVENT_LOCAL = 0xFF;

struct AudioEvent {
    SoundId id        = SoundId::Count;
    uint8_t playerId  = AUDIO_EVENT_LOCAL;   // resolved to a world position by the caller
    float   gainScale = 1.0f;
};

namespace AudioEventConfig {
// Caps shots replayed for a fireCounter gap after snapshot loss, so a gap
// doesn't dump a wall of gunfire into one frame.
constexpr uint16_t MAX_CATCHUP_SHOTS = 2;

// A match reset zeroes fireCounter while the player stays in the snapshot, so
// the wrap-safe delta reads as a huge jump. Above this, re-prime silently
// instead of playing catch-up shots.
constexpr uint16_t FIRE_COUNTER_RESET_THRESHOLD = 256;

constexpr float  FOOTSTEP_SPEED_MIN     = 0.5f;   // m/s below this: standing still
constexpr float  FOOTSTEP_SPEED_RUN     = 5.0f;   // m/s above this: use the run cadence
constexpr double FOOTSTEP_INTERVAL_WALK = 0.45;   // seconds between steps
constexpr double FOOTSTEP_INTERVAL_RUN  = 0.30;
} // namespace AudioEventConfig

struct AudioEventState {
    NetPlayerState prev[MAX_PLAYERS]{};
    bool           valid[MAX_PLAYERS]{};       // false: prime this slot, emit nothing
    double         footstepPhase[MAX_PLAYERS]{};
    uint32_t       lastShownKillSeq = 0;
    bool           killSeqPrimed    = false;

    void Reset();
    void ResetPlayer(uint8_t playerId);
};

// Returns the number of events written to out[] (never more than maxEvents;
// the overflow is dropped and logged by the caller).
uint8_t AudioEvents_Derive(AudioEventState& state, const Snapshot& snap,
                           double elapsed_time, AudioEvent* out, uint8_t maxEvents);
