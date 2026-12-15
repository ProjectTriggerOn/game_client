#pragma once
// In-process IServerTransport for the mock: the client side and the scripted
// bots push events and inputs into the server's ordered queue, and the server's
// snapshots land in one queue per player. Delivery is immediate and in order.

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>

#include "server/server_transport.h"

namespace net {

class LocalTransport final : public IServerTransport {
public:
    // Per-player snapshot backlog; the oldest is dropped beyond this.
    static constexpr size_t SNAPSHOT_QUEUE_CAP = 64;

    void Connect(uint8_t id);
    void Join(uint8_t id);
    // Also drops anything still queued for the player.
    void Disconnect(uint8_t id);
    void SendInput(uint8_t id, const InputPacket& packet);

    bool PopSnapshot(uint8_t id, Snapshot& out);
    bool PopMapInfo(uint8_t id, MapInfo& out);

    bool Pop(TransportItem& item) override;
    void SendSnapshot(uint8_t playerId, const Snapshot& snapshot) override;
    void SendMapInfo(uint8_t playerId, const MapInfo& info) override;
    void Flush() override {}

private:
    void PushEvent(uint8_t id, PlayerEventType type);

    std::deque<TransportItem> inbound_;
    std::array<std::deque<Snapshot>, MAX_PLAYERS> snapshots_;
    std::array<std::deque<MapInfo>, MAX_PLAYERS> mapInfos_;
};

} // namespace net
