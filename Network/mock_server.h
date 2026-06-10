#pragma once
// In-process stand-in for the game server: a fixed 32 Hz tick driven by an
// accumulator from the render loop, with scripted combat bots. Mirrors
// GameServer's rules so offline play has the same scoring and combat.

#include "net_common.h"
#include "collision_world.h"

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

    // Every render frame; runs as many fixed ticks as have accumulated.
    void Update(double deltaTime);

    // Debug readout
    uint32_t GetCurrentTick() const { return m_CurrentTick; }
    double GetAccumulator() const { return m_Accumulator; }
    double GetServerTime() const { return m_ServerTime; }
    const NetPlayerState& GetPlayerState() const { return m_PlayerState; }

private:
    void Tick();

    void ProcessInputCmd(const InputCmd& cmd);

    // Once per tick, before input processing.
    void UpdateReloadTimer();

    void SimulatePhysics();

    void BroadcastSnapshot();

    // Fire-rate gating + hitscan.
    void ProcessFiring();

    //-------------------------------------------------------------------------
    // Advance the display-only dummy bots (mock-mode many-player render test)
    //-------------------------------------------------------------------------
    void UpdateDummyBots();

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

    // Remote bot player (standalone, not mirrored)
    NetPlayerState m_RemotePlayerState{};
    uint8_t  m_RemoteHealth = 200;
    double   m_RemoteRespawnTimer = 0.0;

    // Display-only bots (no combat) to exercise many-player rendering in mock
    // mode. Player ids 2..(MOCK_DUMMY_BOTS+1); the combat bot above keeps id 1
    // and the local player is id 0 → 8 dummies + 1 combat bot + local = 10.
    static constexpr int MOCK_DUMMY_BOTS = 8;
    NetPlayerState    m_DummyBots[MOCK_DUMMY_BOTS]{};
    uint8_t           m_DummyTeams[MOCK_DUMMY_BOTS]{};
    DirectX::XMFLOAT3 m_DummyBase[MOCK_DUMMY_BOTS]{};

    // Local player combat state
    double   m_FireTimer = 0.0;
    uint16_t m_FireCounter = 0;

    // Ammo
    uint8_t m_Ammo = WeaponConfig::MAG_SIZE;
    uint8_t m_AmmoReserve = WeaponConfig::MAX_RESERVE;

    // Player collision parameters (must match PlayerFps)
    static constexpr float PLAYER_HEIGHT = 1.6f;
    static constexpr float CAPSULE_RADIUS = 0.3f;

    // Weapon parameters (local player = RED team)
    static constexpr double RED_RPM = 600.0;
    static constexpr uint8_t RED_DAMAGE = 34;
    static constexpr uint8_t MAX_HEALTH = 200;
    static constexpr double RESPAWN_TIME = 2.0;
};
