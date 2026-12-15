#pragma once
//=============================================================================
// i_network.h
//
// The client's link to the authoritative server, protocol v2. Two
// implementations: ENetClientNetwork (a real server) and MockNetwork (the
// shared GameServer run in-process with scripted bots).
//
// Single-threaded: the main loop pumps the transport (ENet PollEvents or
// MockNetwork::Update) before Scene_Update, and the game drains snapshots in
// the same frame.
//=============================================================================

#include <cstdint>

#include "protocol.h"

class INetwork
{
public:
    virtual ~INetwork() = default;

    virtual void Initialize() = 0;
    virtual void Finalize() = 0;

    //-------------------------------------------------------------------------
    // Client -> Server: one InputPacket per predicted tick, carrying that tick
    // and up to three before it. Sent unsequenced and flushed at once, so the
    // command leaves this frame instead of at the next service call.
    //-------------------------------------------------------------------------
    virtual void SendInputPacket(const InputPacket& packet) = 0;

    //-------------------------------------------------------------------------
    // Server -> Client: snapshots in arrival order, each with the local time
    // (SystemTimer_GetTime seconds) it was received; InterpClock is fed from
    // that receive time, not from the frame time.
    //-------------------------------------------------------------------------
    virtual bool ReceiveSnapshot(Snapshot& outSnapshot, double& outRecvTime) = 0;

    // Network quality (ENet only; the mock returns defaults).
    virtual uint32_t GetRTT() const { return 0; }
    virtual uint32_t GetPacketLoss() const { return 0; }
    virtual bool IsConnected() const { return true; }

    // The DisconnectReason code of the last disconnect (NONE if none).
    virtual uint32_t LastDisconnectReason() const { return DisconnectReason::NONE; }

    //-------------------------------------------------------------------------
    // Match-room membership - separate from the transport connection on
    // purpose. A client holds its peer for the life of the process, but a
    // person on the title screen or the result screen is not playing, and must
    // not occupy a place in the server's room: if they did, two clients left on
    // a menu would reach the minimum player count between them and run a match
    // with nobody in the world, and one player pressing NEXT MATCH would drag
    // everyone still reading the scoreboard into the next round.
    //
    // So the client joins when the player enters the game (PLAY / NEXT MATCH)
    // and leaves when they go back to a menu or the match ends.
    //
    // Both are non-blocking: the caller hides the gap behind the loading curtain
    // and polls IsJoinSettled to know when to lift it. The mock joins and
    // leaves its in-process server's slot 0 and settles immediately.
    //-------------------------------------------------------------------------
    virtual void LeaveSession() = 0;
    virtual void BeginJoinSession() = 0;
    virtual bool IsJoinSettled() const { return true; }
};
