#pragma once
// Wire structs, sent as raw memcpy'd POD. Client -> Server: InputCmd (intent
// only, never position or velocity). Server -> Client: Snapshot.

#include <DirectXMath.h>
#include <cstdint>
#include <cstddef>


// InputCmd.buttons
namespace InputButtons {
constexpr uint32_t NONE = 0;
constexpr uint32_t JUMP = 1 << 0;
constexpr uint32_t FIRE = 1 << 1;
constexpr uint32_t ADS = 1 << 2; // Aim Down Sights
constexpr uint32_t RELOAD = 1 << 3;
constexpr uint32_t INSPECT = 1 << 4;
constexpr uint32_t SPRINT = 1 << 5;
} // namespace InputButtons

struct InputCmd {
  uint32_t tickId;  // Target server tick for this command
  float moveAxisX;  // Horizontal movement: -1.0 (A) to 1.0 (D)
  float moveAxisY;  // Forward movement: -1.0 (S) to 1.0 (W)
  float yaw;        // Camera horizontal angle (radians)
  float pitch;      // Camera vertical angle (radians)
  uint32_t buttons; // Bitfield of InputButtons
  // Lag compensation: the fractional server tick the client was viewing
  // (remote players render interp-delayed). The server rewinds hitboxes to it.
  uint32_t viewTick;   // Server tick being viewed; 0 = no data, do NOT rewind
  float viewTickFrac;  // [0,1) sub-tick interpolation fraction toward viewTick+1
};

// NetPlayerState.stateFlags
namespace NetStateFlags {
constexpr uint32_t NONE = 0;
constexpr uint32_t IS_JUMPING = 1 << 0;
constexpr uint32_t IS_GROUNDED = 1 << 1;
constexpr uint32_t IS_FIRING = 1 << 2;
constexpr uint32_t IS_ADS = 1 << 3;
constexpr uint32_t IS_RELOADING = 1 << 4;
constexpr uint32_t IS_RELOAD_EMPTY = 1 << 5;
constexpr uint32_t IS_DEAD = 1 << 6;
constexpr uint32_t IS_INSPECTING = 1 << 7;
} // namespace NetStateFlags

struct NetPlayerState {
  uint32_t tickId;                 // Server tick when this state was computed
  uint32_t lastProcessedInputTick; // Last cmd.tickId server processed for this player
                                   //   (0 = none yet); keys the client's input history.
  DirectX::XMFLOAT3 position;      // World position (server authoritative)
  DirectX::XMFLOAT3 velocity;      // Current velocity
  float yaw;                       // Camera yaw
  float pitch;                     // Camera pitch
  uint32_t stateFlags;             // Bitfield of NetStateFlags
  uint8_t  health;                 // 0-200, server authoritative
  uint8_t  hitByPlayerId;          // 0xFF = no hit, else attacker ID
  uint16_t fireCounter;            // Server-tracked fire count
  uint8_t  ammo;                   // Magazine ammo (0-30)
  uint8_t  ammoReserve;            // Reserve ammo (0-90)
  uint16_t kills;                  // Score: kills by this player
  uint16_t deaths;                 // Score: times this player died
  uint8_t  pad[2];                 // pad to 4-byte alignment (end of the original 56 bytes)
  // Recoil, after the original 56 bytes so earlier wire offsets stay fixed.
  // Integrated by the server; the client predicts and reconciles against it.
  float punchPitch;                // visual punch (rad, decays to 0)
  float punchYaw;                  // visual punch yaw (rad, decays to 0)
  float shotKickPitch;             // accumulated real kick (rad, tiny)
};

static constexpr uint8_t MAX_PLAYERS = 10; // RED 5 + BLUE 5

// Shared with the server.
namespace WeaponConfig {
constexpr uint8_t MAG_SIZE = 30;
constexpr uint8_t MAX_RESERVE = 90;
// 0.9 x the FBX animation length (the visual completion point), measured from
// red_arm003: reload_ammo_left = 2.133 s, reload_out_of_ammo = 3.000 s.
constexpr double RELOAD_DURATION = 1.9197;             // index 8 (reload_ammo_left)
constexpr double RELOAD_OUT_OF_AMMO_DURATION = 2.7000; // index 9 (reload_out_of_ammo)
} // namespace WeaponConfig

// Shared with the server.
namespace MatchConfig {
constexpr uint16_t SCORE_LIMIT    = 10;      // first team to this many kills wins
constexpr float    MATCH_DURATION = 60.0f;  // seconds (1:00) time limit
// A match arms only once MIN_PLAYERS are connected, then holds a frozen
// COUNTDOWN before going live.
constexpr size_t   MIN_PLAYERS        = 2;
constexpr float    COUNTDOWN_DURATION = 3.0f;  // seconds of pre-match freeze
} // namespace MatchConfig

// Snapshot.matchState. PLAYING == 0 so a zero-initialized snapshot reads as
// PLAYING. Flow: WAITING -> COUNTDOWN -> PLAYING -> ENDED, and back to WAITING
// whenever the room drops below MatchConfig::MIN_PLAYERS.
//
// Flow: WAITING -> COUNTDOWN -> PLAYING -> ENDED, and back to WAITING from any
// state the moment the room drops below MatchConfig::MIN_PLAYERS. Only PLAYING
// is live: WAITING/COUNTDOWN/ENDED freeze both combat and movement server-side.
// Snapshot.matchTimeRemaining is reused as the phase clock — it counts the
// COUNTDOWN down from COUNTDOWN_DURATION and sits pinned at MATCH_DURATION
// while WAITING — so no new wire field is needed; the reader keys off
// matchState. WAITING/COUNTDOWN were appended after ENDED to keep the two
// pre-existing values on the wire unchanged.
namespace MatchState {
constexpr uint8_t PLAYING   = 0;
constexpr uint8_t ENDED     = 1;
constexpr uint8_t WAITING   = 2;  // too few players; clock frozen, world frozen
constexpr uint8_t COUNTDOWN = 3;  // enough players; pre-match freeze
} // namespace MatchState

// Snapshot.winningTeam values beyond PlayerTeam::RED/BLUE.
namespace MatchTeam {
constexpr uint8_t DRAW = 2;
constexpr uint8_t NONE = 0xFF; // undecided (while PLAYING)
} // namespace MatchTeam

// Kill-event ring length in every snapshot. Snapshots are unreliable, so the
// client replays (lastShownSeq, latestKillSeq] out of the ring and dedups;
// older entries are lost (they have scrolled off the HUD feed anyway).
static constexpr uint8_t KILL_FEED_SIZE = 8;

namespace PlayerTeam {
constexpr uint8_t RED  = 0;
constexpr uint8_t BLUE = 1;
} // namespace PlayerTeam

// Snapshot.lastShotResult
namespace LastShotResult {
constexpr uint8_t MISS       = 0;
constexpr uint8_t HIT_WALL   = 1;  // no visual (no decals)
constexpr uint8_t HIT_PLAYER = 2;
constexpr uint8_t HIT_KILL   = 3;
} // namespace LastShotResult

// Recoil model. Mirrored in game_server; keep in sync. No RNG: fireCounter
// alone drives the pattern. Punch is visual and decays to zero; shotKick is
// the small real trajectory change; bloom (spread growth) is the main
// trajectory control.
namespace RecoilConfig {
constexpr uint16_t PATTERN_LEN = 30;              // one mag; idx = (fireCounter-1) % 30

  // Punch does not decay while firing (a shot within this many seconds); it
  // accumulates over the burst and recovers once the trigger is released.
  constexpr float FIRE_SUSPEND_DECAY_S = 0.25f;
  // Cap on accumulated visual punch (deg), so a full-mag dump can't point the
  // camera at the sky.
  constexpr float PUNCH_MAX_DEG = 12.0f;
  // Cap on the total aim-cone half-angle (deg), applied after base x moveMult
  // + bloom, to keep spray controllable.
  constexpr float SPREAD_MAX_DEG = 1.8f;
  // Cap on accumulated real kick (deg). shotKick never decays and resets only
  // on death, so it would otherwise grow all life. 3 deg is 60 RED rounds.
  constexpr float SHOTKICK_MAX_DEG = 3.0f;

struct WeaponSpec {
  float punchPitchDeg;      // per-shot punch rise at full envelope (deg)
  float punchYawDeg;        // per-shot yaw sway amplitude (deg), zigzag sign
  float realKickPitchDeg;   // real (non-decaying) kick per shot (deg)
  float spreadBaseDegHip;   // starting cone half-angle HIP (deg)
  float spreadBaseDegAds;   // starting cone half-angle ADS (deg)
  float bloomPerShotDeg;    // spread growth per shot (deg)
  float bloomMaxDeg;        // spread growth cap (deg)
  float decayHz;            // punch/bloom exponential decay rate (1/s)
  float adsPunchScale;      // punch scale while ADS (0.8 = steadier)
};

// RED: heavy rifle, big punch, 600 RPM (matches RED_RPM/RED_DAMAGE)
constexpr WeaponSpec RED_SPEC{
    /*punchPitchDeg    */ 1.6f,
    /*punchYawDeg      */ 0.20f,
    /*realKickPitchDeg */ 0.05f,
    /*spreadBaseDegHip */ 1.2f,
    /*spreadBaseDegAds */ 0.2f,
    /*bloomPerShotDeg  */ 0.15f,
    /*bloomMaxDeg      */ 1.5f,
    /*decayHz          */ 4.0f,
    /*adsPunchScale    */ 0.8f,
};
// BLUE: light rifle, smaller punch, 800 RPM (matches BLUE_RPM/BLUE_DAMAGE)
constexpr WeaponSpec BLUE_SPEC{
    /*punchPitchDeg    */ 1.1f,
    /*punchYawDeg      */ 0.15f,
    /*realKickPitchDeg */ 0.03f,
    /*spreadBaseDegHip */ 1.2f,
    /*spreadBaseDegAds */ 0.2f,
    /*bloomPerShotDeg  */ 0.15f,
    /*bloomMaxDeg      */ 1.5f,
    /*decayHz          */ 4.0f,
    /*adsPunchScale    */ 0.8f,
};

constexpr const WeaponSpec& SpecForTeam(uint8_t teamId) {
  return (teamId == PlayerTeam::RED) ? RED_SPEC : BLUE_SPEC;
}
} // namespace RecoilConfig

// Must match exactly between client prediction and the server.
namespace PhysicsConfig {
// Ground speeds (m/s). The recoil spread's movement term also divides by
// MAX_RUN_SPEED.
constexpr float MAX_WALK_SPEED = 5.0f;
constexpr float MAX_RUN_SPEED = 8.0f;
// Air strafe speed allowed slightly above ground max to enable bunny-hop momentum.
constexpr float AIR_STRAFE_SPEED_MULT = 1.2f;
// Minimum upward component of collision normal (ny) for a surface to count as ground.
constexpr float GROUND_NORMAL_THRESHOLD = 0.7f;
// Generic small epsilon used by collision/raycast math.
constexpr float EPSILON = 1e-8f;
} // namespace PhysicsConfig

// Shared with the server.
namespace LagCompConfig {
// Max ticks the server rewinds hitboxes for a shot (anti-cheat bound). 16 ticks
// = 500 ms at 32 Hz, covering the ~62.5 ms interp delay plus high latency.
// An older viewTick is clamped.
constexpr uint32_t MAX_REWIND_TICKS = 16;
} // namespace LagCompConfig

struct KillFeedEntry {
  uint8_t killerId;    // playerId of the killer
  uint8_t victimId;    // playerId of the victim
  uint8_t killerTeam;  // PlayerTeam::RED or BLUE
  uint8_t victimTeam;  // PlayerTeam::RED or BLUE
};
static_assert(sizeof(KillFeedEntry) == 4, "KillFeedEntry must stay 4 bytes");

struct RemotePlayerEntry {
  uint8_t playerId;
  uint8_t teamId;              // PlayerTeam::RED or BLUE
  uint8_t padding[2];          // align to 4 bytes
  NetPlayerState state;
};

struct Snapshot {
  uint32_t tickId;                                  // Server tick this snapshot represents
  double serverTime;                                // Server time
  NetPlayerState localPlayer;                       // Your authoritative state
  uint8_t localPlayerId;                            // Your player ID
  uint8_t remotePlayerCount;                        // Number of valid entries in remotePlayers[]
  uint8_t localPlayerTeam;                          // Your team (PlayerTeam::RED or BLUE)
  uint8_t matchState;                               // MatchState
  uint16_t redScore;                                // RED team total kills
  uint16_t blueScore;                               // BLUE team total kills
  float matchTimeRemaining;                         // Seconds left in match (clamps at 0)
  uint32_t latestKillSeq;                          // Total kills so far (kill-feed seq)
  uint8_t winningTeam;                             // PlayerTeam/MatchTeam (NONE while playing)
  uint8_t lastShotResult;                          // LastShotResult of this player's latest shot
  uint8_t lastShotSeqMod;                          // fireCounter & 0xFF when that shot resolved
  uint8_t padding_snap[1];                         // alignment
  KillFeedEntry recentKills[KILL_FEED_SIZE];        // Kill-event ring (newest = seq-1)
  RemotePlayerEntry remotePlayers[MAX_PLAYERS - 1]; // Other players' states
};

// Debug display state, filled from received snapshots.
struct NetworkDebugInfo {
  uint32_t lastServerTick = 0;
  double lastServerTime = 0.0;
  NetPlayerState lastServerState = {};
  bool hasData = false;

  // Snapshot receive rate tracking
  uint32_t snapshotsThisSecond = 0;
  uint32_t snapshotsPerSecond = 0;   // Updated once per second
  double   snapshotRateTimer = 0.0;

  // Tick delta tracking (gap between consecutive server ticks)
  uint32_t prevServerTick = 0;
  uint32_t tickDelta = 0;            // Should be 1 normally; >1 = missed ticks
};

// Wire size guards. If one fires, the layout changed and the server must change too.
static_assert(sizeof(InputCmd) == 32,
              "InputCmd size changed - update network serialization");
static_assert(sizeof(NetPlayerState) == 68,
              "NetPlayerState size changed - update network serialization");
static_assert(sizeof(RemotePlayerEntry) == 72,
              "RemotePlayerEntry size changed - update network serialization");
// 136-byte header (100 through latestKillSeq, 4 for winningTeam..padding_snap,
// 32 kill ring) + the RemotePlayerEntry array. 136 + 72*9 = 784 keeps the
// 8-byte alignment that double serverTime needs.
static_assert(sizeof(Snapshot) == 136 + 72 * (MAX_PLAYERS - 1),
              "Snapshot layout changed - update network serialization");
