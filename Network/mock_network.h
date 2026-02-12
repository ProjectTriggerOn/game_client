#pragma once
// In-process queues between the client and MockServer, for local testing.

#include "i_network.h"
#include <queue>
#include <mutex>

class MockNetwork : public INetwork
{
public:
    MockNetwork() = default;
    ~MockNetwork() override = default;

    void Initialize() override;
    void Finalize() override;

    void SendInputCmd(const InputCmd& cmd) override;
    bool ReceiveInputCmd(InputCmd& outCmd) override;
    size_t GetInputQueueSize() const override;

    void SendSnapshot(const Snapshot& snapshot) override;
    bool ReceiveSnapshot(Snapshot& outSnapshot) override;
    size_t GetSnapshotQueueSize() const override;

    uint32_t GetTotalInputsSent() const override { return m_TotalInputsSent; }
    uint32_t GetTotalSnapshotsSent() const override { return m_TotalSnapshotsSent; }

private:
    std::queue<InputCmd> m_UpstreamQueue;
    mutable std::mutex m_UpstreamMutex;

    std::queue<Snapshot> m_DownstreamQueue;
    mutable std::mutex m_DownstreamMutex;

    uint32_t m_TotalInputsSent = 0;
    uint32_t m_TotalSnapshotsSent = 0;
};
