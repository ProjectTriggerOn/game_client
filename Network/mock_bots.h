#pragma once
// Scripted bot players for the mock. Each bot is an ordinary player slot on the
// real GameServer: it connects, joins and sends one InputPacket per server tick,
// built from a deterministic script and its own latest snapshot.

#include <cstdint>
#include <vector>

#include "local_transport.h"
#include "sim_collision.h"

namespace net {

class MockBots {
public:
    // v1 pace: 1.5 m amplitude at 0.6 rad/s. v1 fire: 0.5 s burst every 2.0 s.
    static constexpr float PACE_AMP = 1.5f;
    static constexpr float PACE_W = 0.6f;
    static constexpr double BURST_SECONDS = 0.5;
    static constexpr double FIRE_PERIOD = 2.0;
    // Aim point above the target's feet.
    static constexpr float CHEST_HEIGHT = 1.0f;
    // Seeking (no enemy in sight): walk toward the nearest enemy, taking the
    // heading closest to it whose probe ray is clear for LOOKAHEAD metres.
    static constexpr float LOOKAHEAD = 1.5f;
    static constexpr float PROBE_HEIGHT = 0.5f;
    // Moved less than STUCK_DISTANCE in STUCK_CHECK_TICKS: side-step for DETOUR_TICKS.
    static constexpr uint32_t STUCK_CHECK_TICKS = 32;
    static constexpr float STUCK_DISTANCE = 0.25f;
    static constexpr uint32_t DETOUR_TICKS = 48;
    // Engaged: close in between bursts while farther than this.
    static constexpr float ENGAGE_RANGE = 6.0f;

    // Queues connect and join for ids firstId .. firstId+count-1.
    void Initialize(LocalTransport* transport, const std::vector<sim::Collider>* world,
                    uint8_t firstId, uint8_t count);
    // Sends every bot's packet for the tick the server is about to run.
    void BeforeTick(uint32_t nextServerTick);
    // Reads every bot's snapshots after the tick ran.
    void AfterTick();

private:
    struct Bot {
        uint8_t id = 0;
        float pacePhase = 0.0f;
        double fireOffset = 0.0;
        bool hasView = false;
        Snapshot view{};
        bool firing = false;
        InputCmd recent[INPUT_REDUNDANCY]{};
        uint8_t recentCount = 0;
        // Stuck detection and side-step state for SeekHeading.
        sim::Vec3 checkPos{};
        uint32_t checkTick = 0;
        uint32_t detourTicksLeft = 0;
        float detourSign = 1.0f;
    };

    InputCmd BuildCommand(Bot& bot, uint32_t tick) const;
    float SeekHeading(Bot& bot, uint32_t tick, sim::Vec3 position, sim::Vec3 goal) const;

    LocalTransport* transport_ = nullptr;
    const std::vector<sim::Collider>* world_ = nullptr;
    std::vector<Bot> bots_;
};

} // namespace net
