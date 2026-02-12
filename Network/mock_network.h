#pragma once
// In-process queues between the client and MockServer, for local testing.

#include "net_common.h"
#include <queue>
#include <mutex>

class MockNetwork
{
public:
    MockNetwork() = default;
    ~MockNetwork() = default;

    void Initialize();
    void Finalize();

    void SendInputCmd(const InputCmd& cmd);
    bool ReceiveInputCmd(InputCmd& outCmd);
    size_t GetInputQueueSize() const;

    void SendSnapshot(const Snapshot& snapshot);
    bool ReceiveSnapshot(Snapshot& outSnapshot);
    size_t GetSnapshotQueueSize() const;

    uint32_t GetTotalInputsSent() const { return m_TotalInputsSent; }
    uint32_t GetTotalSnapshotsSent() const { return m_TotalSnapshotsSent; }

private:
    std::queue<InputCmd> m_UpstreamQueue;
    mutable std::mutex m_UpstreamMutex;

    std::queue<Snapshot> m_DownstreamQueue;
    mutable std::mutex m_DownstreamMutex;

    uint32_t m_TotalInputsSent = 0;
    uint32_t m_TotalSnapshotsSent = 0;
};
