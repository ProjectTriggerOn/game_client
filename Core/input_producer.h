#pragma once
// Turns this frame's keyboard and mouse state into the InputCmd sent through
// INetwork.

#include "net_common.h"

class INetwork;

class InputProducer
{
public:
    InputProducer();
    ~InputProducer() = default;

    void Initialize(INetwork* pNetwork);
    void Finalize();

    // Every render frame. Samples every frame but sends at a fixed rate so a
    // high-fps client can't flood the server. deltaTime in seconds.
    void Update(double deltaTime);

    // This frame's command, for client-side prediction.
    const InputCmd& GetLastInputCmd() const { return m_LastCmd; }

    // The sticky jump clears once the server state shows the player airborne.
    void SetLastServerState(const NetPlayerState& state) { m_LastServerState = state; m_HasServerState = true; }

    //-------------------------------------------------------------------------
    // Target tick for synchronization
    //-------------------------------------------------------------------------
    void SetTargetTick(uint32_t tick) { m_TargetTick = tick; }
    uint32_t GetTargetTick() const { return m_TargetTick; }

private:
    void SampleInput();

    InputCmd BuildInputCmd() const;

private:
    INetwork* m_pNetwork;
    
    uint32_t m_TargetTick;      // Next server tick to target
    
    float m_MoveAxisX;          // -1 to 1 (A/D)
    float m_MoveAxisY;          // -1 to 1 (S/W)
    float m_Yaw;                // radians
    float m_Pitch;              // radians
    uint32_t m_Buttons;         // InputButtons

    double m_SendAccumulator;   // seconds toward the next send
    uint32_t m_PendingEdges;    // one-shot edges since the last send, so throttling can't drop one

    bool m_JumpPending;         // held until the server has processed the jump

    InputCmd m_LastCmd;         // built every frame, not only on send frames

    NetPlayerState m_LastServerState;
    bool m_HasServerState;
};

// Set in main.cpp.
extern InputProducer* g_pInputProducer;
