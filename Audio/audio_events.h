#pragma once
// Derives discrete audio events from server snapshots (there are no audio
// event packets). No audio API or globals: all carried state lives in
// AudioEventState so tests can drive it without a sound device.
#include "audio.h"
#include "protocol.h"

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

// Run-cadence threshold, midway between walk (5.0) and run (8.0) speed. Must
// not sit ON either: velocity jitter at the boundary would flip the cadence.
constexpr float  FOOTSTEP_SPEED_RUN     = 6.5f;

constexpr double FOOTSTEP_INTERVAL_WALK = 0.45;   // seconds between steps
constexpr double FOOTSTEP_INTERVAL_RUN  = 0.30;

// How long the newest snapshot may stay unchanged before time stops advancing,
// so footsteps of a player frozen mid-run by a stalled stream don't go on
// forever. Well above one 64 Hz snapshot interval plus jitter.
constexpr double SNAPSHOT_STALE_SECONDS = 0.5;
} // namespace AudioEventConfig

// The fields of a player's state the derivation diffs; built from the local
// and remote snapshot states alike.
struct AudioPlayerView {
    sim::Vec3 velocity{};
    uint32_t  flags = 0;
    uint8_t   health = 0;
    uint16_t  fireCounter = 0;
};

struct AudioEventState {
    AudioPlayerView prev[MAX_PLAYERS]{};
    bool           valid[MAX_PLAYERS]{};       // false: prime this slot, emit nothing
    double         footstepPhase[MAX_PLAYERS]{};
    uint32_t       lastShownKillSeq = 0;
    bool           killSeqPrimed    = false;

    // The caller passes the newest snapshot every frame, new or not; an
    // unchanged serverTick means nothing new landed.
    uint32_t       lastTickId       = 0;
    bool           tickPrimed       = false;
    double         staleSeconds     = 0.0;

    void Reset();
    void ResetPlayer(uint8_t playerId);
};

// Returns the number of events written to out[] (at most maxEvents); the
// overflow count goes to outDropped when non-null.
uint8_t AudioEvents_Derive(AudioEventState& state, const Snapshot& snap,
                           double elapsed_time, AudioEvent* out, uint8_t maxEvents,
                           uint8_t* outDropped = nullptr);
