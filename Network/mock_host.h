#pragma once
// The offline mock: the real shared GameServer, run in-process on a 64 Hz
// accumulator, with LocalTransport in place of ENet and scripted bots in slots
// 1..9. The local player is slot 0; it joins and leaves like a networked client.
// MockNetwork (the INetwork adapter) wraps this.

#include <cstdint>
#include <vector>

#include "local_transport.h"
#include "mock_bots.h"
#include "server/game_server.h"

namespace net {

class MockHost {
public:
    static constexpr uint8_t LOCAL_ID = 0;
    static constexpr uint8_t BOT_COUNT = MAX_PLAYERS - 1;
    // Longest catch-up in one Update; a longer stall drops the extra time.
    static constexpr uint32_t MAX_TICKS_PER_UPDATE = 4;

    // sink receives the server's log lines (nullptr: none). Bots join on the
    // first tick; the local player waits for Join().
    void Initialize(const mapio::MapData& map, LogFn sink);
    void Update(double dt);

    void Join();
    void Leave();
    bool Joined() const { return joined_; }

    void SendInputPacket(const InputPacket& packet);
    bool ReceiveSnapshot(Snapshot& out);

    const GameServer& Server() const { return server_; }
    const std::vector<sim::Collider>& Colliders() const { return colliders_; }

private:
    GameServer server_;
    LocalTransport transport_;
    MockBots bots_;
    std::vector<sim::Collider> colliders_;
    double accumulator_ = 0.0;
    bool joined_ = false;
};

} // namespace net
