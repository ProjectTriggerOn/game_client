#pragma once
// INetwork over ENet: connects to a real game server.

#include "i_network.h"
#include <queue>
#include <mutex>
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

    void SendInputCmd(const InputCmd& cmd) override;
    bool ReceiveInputCmd(InputCmd& outCmd) override;      // No-op on client
    size_t GetInputQueueSize() const override;             // Always 0 on client

    void SendSnapshot(const Snapshot& snapshot) override;  // No-op on client
    bool ReceiveSnapshot(Snapshot& outSnapshot) override;
    size_t GetSnapshotQueueSize() const override;

    uint32_t GetTotalInputsSent() const override { return m_TotalInputsSent; }
    uint32_t GetTotalSnapshotsSent() const override { return m_TotalSnapshotsReceived; }

    uint32_t GetRTT() const override;
    uint32_t GetPacketLoss() const override;
    bool IsConnected() const override { return m_IsConnected; }

    // ENet-specific
    void PollEvents();

    // Expected local map checksum for the MAP_INFO handshake (0 = skip check)
    void SetExpectedMapChecksum(uint32_t c) { m_ExpectedMapChecksum = c; }

private:
    ENetHost* m_pClient;
    ENetPeer* m_pServerPeer;

    std::string m_ServerHost;
    uint16_t m_ServerPort;
    bool m_IsConnected;

    // Filled by PollEvents, drained by ReceiveSnapshot.
    std::queue<Snapshot> m_SnapshotQueue;
    mutable std::mutex m_SnapshotMutex;

    uint32_t m_TotalInputsSent;
    uint32_t m_TotalSnapshotsReceived;

    // Checksum of the locally loaded map (0 = don't verify).
    uint32_t m_ExpectedMapChecksum = 0;
};
