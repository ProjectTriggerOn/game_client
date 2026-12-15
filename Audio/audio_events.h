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

// A match/session reset zeroes every player's fireCounter while the player
// stays present in the snapshot (GameServer::ResetMatch respawns them), so the
// wrap-safe delta reads as a huge forward jump — the same shape as heavy
// packet loss.  A delta above this ceiling is implausible as a real shot
// count between two snapshots, so treat it as a reset: re-prime silently
// instead of clamping it into a burst of catch-up shots.
constexpr uint16_t FIRE_COUNTER_RESET_THRESHOLD = 256;

constexpr float  FOOTSTEP_SPEED_MIN     = 0.5f;   // m/s below this: standing still

// m/s at or above which the run cadence is used.  Midway between the sim's
// two ground speeds (PhysicsConfig::MAX_WALK_SPEED 5.0, MAX_RUN_SPEED 8.0).  It must not sit ON either of them: at 5.0 a plain
// walking player was exactly at the threshold, so walking used the run cadence,
// the walk cadence was unreachable, and velocity jitter around the boundary
// flipped the interval frame to frame — an audibly unsteady gait.
constexpr float  FOOTSTEP_SPEED_RUN     = 6.5f;

constexpr double FOOTSTEP_INTERVAL_WALK = 0.45;   // seconds between steps
constexpr double FOOTSTEP_INTERVAL_RUN  = 0.30;

// How long the newest snapshot may go unchanged before derivation stops
// advancing time.  Edge detection and the fire counter are self-limiting on a
// frozen snapshot (no delta, no edge), but the footstep metronome integrates
// real frame time against whatever velocity was frozen in, so a remote player
// who was running when an ENet stream stalled would emit footsteps forever.
// Comfortably above one snapshot interval at 64Hz (15.6ms) plus jitter, and
// well under the point where a listener would notice the steps stop early.
constexpr double SNAPSHOT_STALE_SECONDS = 0.5;
} // namespace AudioEventConfig

//-----------------------------------------------------------------------------
// AudioEventState — everything the derivation carries between frames.  A
// struct rather than file statics precisely so tests can construct it and
// ResetPlayer can clear one slot when a player leaves.
//-----------------------------------------------------------------------------
// The fields of a player's state the derivation diffs; built from the local
// sim::PlayerSimState and from each RemotePlayerState alike.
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

    // Staleness tracking.  The caller hands us the newest snapshot every frame
    // whether or not a new one arrived, so "is this snapshot still live?" has
    // to be answered from the snapshot itself: serverTick changes on every
    // server tick, so an unchanged serverTick means nothing new landed.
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
