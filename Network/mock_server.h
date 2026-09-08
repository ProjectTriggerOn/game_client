#pragma once
// In-process stand-in for the game server: a fixed 32 Hz tick driven by an
// accumulator from the render loop, with scripted combat bots. Mirrors
// GameServer's rules so offline play has the same scoring and combat.

#include "net_common.h"
#include "collision_world.h"
#include "recoil_math.h"

class INetwork;

class MockServer
{
public:
    static constexpr double TICK_RATE = 32.0;                    // 32 ticks per second
    static constexpr double TICK_DURATION = 1.0 / TICK_RATE;     // ~31.25ms per tick

    MockServer();
    ~MockServer();

    void Initialize(INetwork* pNetwork, CollisionWorld* pCollisionWorld = nullptr);
    void Finalize();

    // Starts a fresh match (player, bots, tick and timers reset), keeping the
    // pointers from Initialize. Call on every game-scene entry so a new game
    // doesn't resume the previous one's frozen state.
    void ResetSession();

    // Every render frame; runs as many fixed ticks as have accumulated.
    void Update(double deltaTime);

    // Debug readout
    uint32_t GetCurrentTick() const { return m_CurrentTick; }
    double GetAccumulator() const { return m_Accumulator; }
    double GetServerTime() const { return m_ServerTime; }
    const NetPlayerState& GetPlayerState() const { return m_PlayerState; }

private:
    // Every remote bot (ids 1..NUM_BOTS) is a full combat entity.
    static constexpr int    NUM_BOTS = MAX_PLAYERS - 1;   // 9 remote bots
    static constexpr size_t BOT_HISTORY_SIZE = 64;        // lag-comp ring, 2s @ 32Hz
    static constexpr float  REWIND_TELEPORT_GUARD = 2.0f; // never lerp across a teleport

    struct BotHistoryEntry {
        uint32_t tick = 0;                 // 0 = slot never written
        DirectX::XMFLOAT3 position{};
        bool alive = false;
    };

    struct Bot {
        NetPlayerState    state{};         // wire state sent in the snapshot
        uint8_t           team = PlayerTeam::RED;
        DirectX::XMFLOAT3 base{};          // PaceBot center (spawn point)
        float             phase = 0.0f;    // PaceBot phase offset

        double respawnTimer = 0.0;         // counts down while IS_DEAD

        // Intermittent-fire AI. Ammo is state.ammo, so no wire field is shadowed.
        double  reloadTimer = 0.0;         // >0 while reloading
        double  fireTimer   = 0.0;         // per-shot cadence inside a burst
        double  burstTimer  = 0.0;         // time left in the current burst / gap
        bool    firing      = false;       // currently in a firing burst

        // Lag-compensation position history, written at the end of Tick()
        BotHistoryEntry history[BOT_HISTORY_SIZE]{};
    };

    void Tick();

    void ProcessInputCmd(const InputCmd& cmd);

    // Once per tick, before input processing.
    void UpdateReloadTimer();

    void SimulatePhysics();

    void BroadcastSnapshot();

    // Fire-rate gating + hitscan.
    void ProcessFiring();

    // Pace movement, intermittent fire / auto-reload, death and respawn.
    void UpdateBots();

    // Burst firing + auto-reload when the mag empties.
    void UpdateBotWeapon(Bot& bot, int index);

    // Hitscan along the bot's facing; hits the closest live bot or the local
    // player in front of the nearest wall.
    void BotFireShot(const Bot& shooter, int shooterIndex);

    // Lethal damage kills and starts the respawn. killerId: player = 0,
    // bot i = i+1.
    void DamageBot(int victimIndex, uint8_t dmg, uint8_t killerId);
    void DamagePlayer(uint8_t dmg, uint8_t killerId);

    // K/D, team score and kill-feed ring.
    void RegisterKill(uint8_t killerId, uint8_t victimId);

    void RespawnBot(Bot& bot, int index);

    void UpdatePlayerRespawn();

    // Lag compensation: a bot's position at the fractional tick the client was
    // viewing. False if the bot was dead then (the client saw no live target).
    bool GetRewoundBotPosition(const Bot& bot, uint32_t viewTick, float viewFrac,
                               DirectX::XMFLOAT3& outPos) const;

private:
    INetwork* m_pNetwork;

    double m_Accumulator;           // time not yet consumed by a tick
    double m_ServerTime;
    uint32_t m_CurrentTick;

    NetPlayerState m_PlayerState;
    InputCmd m_LastInputCmd;
    uint32_t m_PrevButtons = 0;     // for edge detection

    // Holds IS_RELOADING for the full animation.
    double m_ReloadTimer = 0.0;

    CollisionWorld* m_pCollisionWorld = nullptr;

    Bot m_Bots[NUM_BOTS]{};

    // Ammo and fireCounter live in m_PlayerState; only server-private timers
    // are kept here.
    double   m_FireTimer = 0.0;
    double   m_PlayerRespawnTimer = 0.0;  // counts down while the player IS_DEAD

    // Taken from the map when it authors enough spawns, else this corner.
    DirectX::XMFLOAT3 m_PlayerSpawnPos = { -7.0f, 0.0f, -7.0f };
    float             m_PlayerSpawnYaw = 0.0f;

    // Mirrors GameServer::PlayerData.recoil: advanced per shot in ProcessFiring,
    // decayed per tick, copied into m_PlayerState for the snapshot.
    RecoilMath::RecoilState m_PlayerRecoil{};

    // Snapshot.lastShot* (hitmarker), held until the next shot; the client
    // dedups by seqMod.
    uint8_t m_LastShotResult = LastShotResult::MISS;
    uint8_t m_LastShotSeqMod = 0;

    // Match and scoring state, broadcast in every snapshot.
    uint8_t  m_MatchState = MatchState::PLAYING;
    uint16_t m_RedScore = 0;
    uint16_t m_BlueScore = 0;
    uint8_t  m_WinningTeam = MatchTeam::NONE;
    double   m_MatchTimeRemaining = MatchConfig::MATCH_DURATION;
    uint32_t m_KillSeq = 0;
    KillFeedEntry m_RecentKills[KILL_FEED_SIZE] = {};

    // Player collision parameters (must match PlayerFps)
    static constexpr float PLAYER_HEIGHT = 1.6f;
    static constexpr float CAPSULE_RADIUS = 0.3f;

    // Weapon parameters (local player = RED team)
    static constexpr uint8_t LOCAL_PLAYER_TEAM = PlayerTeam::RED;  // for friendly-fire checks
    static constexpr double RED_RPM = 600.0;
    static constexpr uint8_t RED_DAMAGE = 34;
    static constexpr uint8_t MAX_HEALTH = 200;
    static constexpr double RESPAWN_TIME = 2.0;

    // Bot intermittent-fire cadence (mock combat bots)
    static constexpr double BOT_FIRE_RPM   = 600.0;   // ammo-burn rate while firing
    static constexpr double BOT_BURST_TIME = 0.5;     // hold fire this long per burst
    static constexpr double BOT_GAP_TIME   = 1.5;     // pause between bursts
    static constexpr float   BOT_EYE_HEIGHT = 1.4f;   // muzzle height for bot hitscan
    static constexpr uint8_t BOT_DAMAGE     = 25;     // damage a bot deals per hit
};
