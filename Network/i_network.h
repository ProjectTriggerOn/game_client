#pragma once
// The client's link to the authoritative server: MockNetwork for local testing,
// ENetClientNetwork for a real server.

#include "net_common.h"
#include <cstdint>

class INetwork
{
public:
    virtual ~INetwork() = default;

    virtual void Initialize() = 0;
    virtual void Finalize() = 0;

    // Client -> Server
    virtual void SendInputCmd(const InputCmd& cmd) = 0;
    virtual bool ReceiveInputCmd(InputCmd& outCmd) = 0;
    virtual size_t GetInputQueueSize() const = 0;

    // Server -> Client
    virtual void SendSnapshot(const Snapshot& snapshot) = 0;
    virtual bool ReceiveSnapshot(Snapshot& outSnapshot) = 0;
    virtual size_t GetSnapshotQueueSize() const = 0;

    // Debug / statistics
    virtual uint32_t GetTotalInputsSent() const = 0;
    virtual uint32_t GetTotalSnapshotsSent() const = 0;

    // Network quality (ENet only; mock returns defaults)
    virtual uint32_t GetRTT() const { return 0; }
    virtual uint32_t GetPacketLoss() const { return 0; }
    virtual bool IsConnected() const { return true; }

    //-------------------------------------------------------------------------
    // Rematch: leave the finished session and join a fresh one WITHOUT blocking
    // the frame - the caller hides the gap behind the loading curtain and polls
    // IsRematchSettled to know when to lift it. ENet drops its peer and starts a
    // new handshake; the mock network has no session to rejoin, so it settles
    // immediately and the client-side reset in Game_Initialize is the whole
    // rematch.
    //-------------------------------------------------------------------------
    virtual void BeginRematch() {}
    virtual bool IsRematchSettled() const { return true; }
};
