#pragma once
// INetwork over ENet: connects to a real game server.

#include "i_network.h"
#include <deque>
#include <string>

// Forward-declared so ENet (and winsock2.h) stays out of this header.
typedef struct _ENetHost ENetHost;
typedef struct _ENetPeer ENetPeer;

class ENetClientNetwork : public INetwork
{
public:
    ENetClientNetwork();
    ~ENetClientNetwork() override;

    // Call before Initialize.
    void SetServerAddress(const char* host, uint16_t port);

    void Initialize() override;
    void Finalize() override;

    void SendInputPacket(const InputPacket& packet) override;
    bool ReceiveSnapshot(Snapshot& outSnapshot, double& outRecvTime) override;

    uint32_t GetTotalInputsSent() const { return m_TotalInputsSent; }
    uint32_t GetTotalSnapshotsReceived() const { return m_TotalSnapshotsReceived; }
    size_t GetSnapshotQueueSize() const { return m_SnapshotQueue.size(); }

    uint32_t GetRTT() const override;
    uint32_t GetPacketLoss() const override;
    bool IsConnected() const override { return m_IsConnected; }
    uint32_t LastDisconnectReason() const override { return m_LastDisconnectReason; }

    // See INetwork. IsJoinSettled is true on success or on give-up.
    void LeaveSession() override;
    void BeginJoinSession() override;
    bool IsJoinSettled() const override { return m_JoinPhase == JoinPhase::Idle; }

    // Hard ceiling on the undrained snapshot backlog. Only Game_Update drains
    // this, and it runs only in the game scene, so any other scene accumulates
    // forever - the title screen used to bank ~2400 snapshots (1.8 MB) a
    // minute and replay the lot in the single frame after PLAY, marching the
    // player through a match that had already finished. 2s of slack is far more
    // than a frame loop that is keeping up ever needs; past that the oldest is
    // dropped, because a snapshot is a complete world state and the newest is
    // the only one that matters.
    static constexpr size_t MAX_QUEUED_SNAPSHOTS = 128;  // 2s @ 64Hz

    // ENet-specific
    void PollEvents();

    // Expected local map checksum for the MAP_INFO handshake (0 = skip check)
    void SetExpectedMapChecksum(uint32_t c) { m_ExpectedMapChecksum = c; }

#if defined(_DEBUG)
    // Flood debug mode (Debug builds only; a stress tool, never in Release):
    // stress-tests the server's inbound-flood mitigation, bypassing
    // InputProducer's 60Hz send throttle.
    enum class FloodMode { Valid = 0, Junk = 1, Oversized = 2 };
    void   SetFloodDebug(bool active, int ratePerSec, int mode);
    void   DriveFloodDebug(double deltaTime);   // call once per frame
    bool   IsFloodActive() const           { return m_FloodActive; }
    double GetFloodSendRate() const        { return m_FloodSendRate; }        // pkts/s actually sent
    double GetFloodSnapIntervalMs() const  { return m_FloodSnapIntervalMs; }  // this client's snapshot gap
#endif

private:
    // Ask the server for a seat in the match. Sent once the map check passes,
    // never at connect time (see PacketType::JOIN_REQUEST).
    void SendJoinRequest();

    // Join phases: transport connect, map check (MAP_INFO carries the server's
    // collision checksum; a wrong map drops out before taking a room slot),
    // JOIN_REQUEST, then the server's first snapshot, which is its answer.
    enum class JoinPhase : uint8_t {
        Idle,          // nothing in flight - settled
        Connecting,    // waiting for the ENet CONNECT event
        VerifyingMap,  // connected; waiting for MAP_INFO
        AwaitingWorld, // JOIN_REQUEST sent; waiting for the first snapshot
    };

    ENetHost* m_pClient;
    ENetPeer* m_pServerPeer;

    std::string m_ServerHost;
    uint16_t m_ServerPort;
    bool m_IsConnected;

    // Incoming snapshot queue (filled by PollEvents, consumed by ReceiveSnapshot),
    // each stamped with its arrival time. Single-threaded: no lock.
    struct QueuedSnapshot {
        Snapshot snapshot;
        double recvTime;
    };
    std::deque<QueuedSnapshot> m_SnapshotQueue;
    uint32_t m_LastDisconnectReason = DisconnectReason::NONE;

    uint32_t m_TotalInputsSent;
    uint32_t m_TotalSnapshotsReceived;

    // Checksum of the locally loaded map (0 = don't verify).
    uint32_t m_ExpectedMapChecksum = 0;

    // m_JoinDeadlineMs is an enet_time_get() stamp; past it PollEvents settles
    // disconnected so a dead server cannot pin the loading curtain.
    JoinPhase m_JoinPhase = JoinPhase::Idle;
    uint32_t  m_JoinDeadlineMs = 0;

#if defined(_DEBUG)
    bool      m_FloodActive = false;
    int       m_FloodRatePerSec = 1000;
    FloodMode m_FloodMode = FloodMode::Valid;
    double    m_FloodSendAccumulator = 0.0;   // fractional packets carried between frames
    double    m_FloodStatTimer = 0.0;         // ~1s window for the readout
    uint32_t  m_FloodSentThisWindow = 0;
    uint32_t  m_FloodSnapAtWindowStart = 0;
    double    m_FloodSendRate = 0.0;          // pkts/s actually sent (readout)
    double    m_FloodSnapIntervalMs = 0.0;    // this client's own snapshot interval (readout)
#endif
};
