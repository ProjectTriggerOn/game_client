#pragma once
//=============================================================================
// mock_network.h
//
// Offline play: INetwork over net::MockHost, which runs the shared GameServer
// in-process with scripted bots. The local player is slot 0. The main loop
// calls Update(dt) where the ENet build calls PollEvents.
//=============================================================================

#include "i_network.h"
#include "mock_host.h"

class MockNetwork : public INetwork
{
public:
    // Starts the in-process server on the map the game has loaded.
    void Initialize() override;
    void Finalize() override;

    // Runs the server's 64 Hz ticks that are due; snapshots produced here are
    // stamped with this frame's time.
    void Update(double dt);

    void SendInputPacket(const InputPacket& packet) override;
    bool ReceiveSnapshot(Snapshot& outSnapshot, double& outRecvTime) override;

    void LeaveSession() override;
    void BeginJoinSession() override;

    const net::MockHost& Host() const { return m_Host; }

private:
    net::MockHost m_Host;
    double m_FrameTime = 0.0;
};
