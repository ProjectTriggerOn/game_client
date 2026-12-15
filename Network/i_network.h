#pragma once
// The client's link to the authoritative server (protocol v2): ENetClientNetwork
// for a real server, MockNetwork for the shared GameServer run in-process.
// Single-threaded: the main loop pumps the transport before Scene_Update.

#include <cstdint>

#include "protocol.h"

class INetwork
{
public:
    virtual ~INetwork() = default;

    virtual void Initialize() = 0;
    virtual void Finalize() = 0;

    // One InputPacket per predicted tick (that tick plus up to three before it),
    // sent unsequenced and flushed at once.
    virtual void SendInputPacket(const InputPacket& packet) = 0;

    // Snapshots in arrival order, each with its local receive time
    // (SystemTimer_GetTime seconds); InterpClock is fed from that, not frame time.
    virtual bool ReceiveSnapshot(Snapshot& outSnapshot, double& outRecvTime) = 0;

    // Network quality (ENet only; the mock returns defaults).
    virtual uint32_t GetRTT() const { return 0; }
    virtual uint32_t GetPacketLoss() const { return 0; }
    virtual bool IsConnected() const { return true; }

    // The DisconnectReason code of the last disconnect (NONE if none).
    virtual uint32_t LastDisconnectReason() const { return DisconnectReason::NONE; }

    // Match-room membership, separate from the transport connection: a client on
    // a menu must not hold a room slot, or idle clients could start a match among
    // themselves. Join on PLAY / NEXT MATCH, leave on returning to a menu.
    // Non-blocking: poll IsJoinSettled before lifting the loading curtain.
    virtual void LeaveSession() = 0;
    virtual void BeginJoinSession() = 0;
    virtual bool IsJoinSettled() const { return true; }
};
