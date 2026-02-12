#pragma once
// In-process stand-in for the game server: a fixed 32 Hz tick driven by an
// accumulator from the render loop, with scripted combat bots. Mirrors
// GameServer's rules so offline play has the same scoring and combat.

#include "net_common.h"

class MockNetwork;

class MockServer
{
public:
    static constexpr double TICK_RATE = 32.0;                    // 32 ticks per second
    static constexpr double TICK_DURATION = 1.0 / TICK_RATE;     // ~31.25ms per tick

    MockServer();
    ~MockServer();

    void Initialize(MockNetwork* pNetwork);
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

    void SimulatePhysics();

    void BroadcastSnapshot();

private:
    MockNetwork* m_pNetwork;
    
    double m_Accumulator;           // time not yet consumed by a tick
    double m_ServerTime;
    uint32_t m_CurrentTick;

    NetPlayerState m_PlayerState;
    InputCmd m_LastInputCmd;        // Most recent input from client
};
