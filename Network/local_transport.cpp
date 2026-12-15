#include "local_transport.h"

namespace net {

void LocalTransport::PushEvent(uint8_t id, PlayerEventType type)
{
    TransportItem item{};
    item.isEvent = true;
    item.event.playerId = id;
    item.event.type = type;
    inbound_.push_back(item);
}

void LocalTransport::Connect(uint8_t id) { PushEvent(id, PlayerEventType::CONNECTED); }

void LocalTransport::Join(uint8_t id) { PushEvent(id, PlayerEventType::JOINED); }

void LocalTransport::Disconnect(uint8_t id)
{
    PushEvent(id, PlayerEventType::DISCONNECTED);
    if (id < MAX_PLAYERS) {
        snapshots_[id].clear();
        mapInfos_[id].clear();
    }
}

void LocalTransport::SendInput(uint8_t id, const InputPacket& packet)
{
    TransportItem item{};
    item.isEvent = false;
    item.input.playerId = id;
    item.input.packet = packet;
    inbound_.push_back(item);
}

bool LocalTransport::PopSnapshot(uint8_t id, Snapshot& out)
{
    if (id >= MAX_PLAYERS || snapshots_[id].empty()) {
        return false;
    }
    out = snapshots_[id].front();
    snapshots_[id].pop_front();
    return true;
}

bool LocalTransport::PopMapInfo(uint8_t id, MapInfo& out)
{
    if (id >= MAX_PLAYERS || mapInfos_[id].empty()) {
        return false;
    }
    out = mapInfos_[id].front();
    mapInfos_[id].pop_front();
    return true;
}

bool LocalTransport::Pop(TransportItem& item)
{
    if (inbound_.empty()) {
        return false;
    }
    item = inbound_.front();
    inbound_.pop_front();
    return true;
}

void LocalTransport::SendSnapshot(uint8_t playerId, const Snapshot& snapshot)
{
    if (playerId >= MAX_PLAYERS) {
        return;
    }
    std::deque<Snapshot>& queue = snapshots_[playerId];
    queue.push_back(snapshot);
    while (queue.size() > SNAPSHOT_QUEUE_CAP) {
        queue.pop_front();
    }
}

void LocalTransport::SendMapInfo(uint8_t playerId, const MapInfo& info)
{
    if (playerId < MAX_PLAYERS) {
        mapInfos_[playerId].push_back(info);
    }
}

} // namespace net
