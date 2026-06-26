#pragma once
// Wire structs, sent as raw memcpy'd POD. Client -> Server: InputCmd (intent
// only, never position or velocity). Server -> Client: Snapshot.

#include <DirectXMath.h>
#include <cstdint>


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
  uint8_t  pad[2];                 // pad to 4-byte alignment (size 56)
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
constexpr float    MATCH_DURATION = 60.0f;  // seconds (5:00) time limit
} // namespace MatchConfig

// Snapshot.matchState. PLAYING == 0 so a zero-initialized snapshot reads as
// PLAYING. Flow: WAITING -> COUNTDOWN -> PLAYING -> ENDED, and back to WAITING
// whenever the room drops below MatchConfig::MIN_PLAYERS.
namespace MatchState {
constexpr uint8_t PLAYING = 0;
constexpr uint8_t ENDED   = 1;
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

// Must match exactly between client prediction and the server.
namespace PhysicsConfig {
// Air strafe speed allowed slightly above ground max to enable bunny-hop momentum.
constexpr float AIR_STRAFE_SPEED_MULT = 1.2f;
// Minimum upward component of collision normal (ny) for a surface to count as ground.
constexpr float GROUND_NORMAL_THRESHOLD = 0.7f;
// Generic small epsilon used by collision/raycast math.
constexpr float EPSILON = 1e-8f;
} // namespace PhysicsConfig

// Shared with the server.
namespace LagCompConfig {
// Max ticks the server will rewind hitboxes for a shot (anti-cheat bound).
// 16 ticks = 500ms @ 32Hz — covers 100ms client interp delay + high one-way
// latency. Client-reported viewTick older than this is clamped.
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
  uint32_t latestKillSeq;                           // Total kills so far (kill-feed seq)
  uint8_t winningTeam;                              // PlayerTeam/MatchTeam (NONE while playing)
  uint8_t padding_snap[3];                          // Alignment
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
static_assert(sizeof(NetPlayerState) == 56,
              "NetPlayerState size changed - update network serialization");
static_assert(sizeof(RemotePlayerEntry) == 60,
              "RemotePlayerEntry size changed - update network serialization");
// Snapshot scales with MAX_PLAYERS; this guards that the 124-byte header layout
// and the RemotePlayerEntry array stay wire-compatible (no padding drift).
static_assert(sizeof(Snapshot) == 124 + 60 * (MAX_PLAYERS - 1),
              "Snapshot layout changed - update network serialization");
