#include "mock_bots.h"

#include <cmath>

#include "command_builder.h" // WrapYaw, ClampPitch
#include "sim_config.h"
#include "sim_raycast.h"

namespace net {

void MockBots::Initialize(LocalTransport* transport, const std::vector<sim::Collider>* world,
                          uint8_t firstId, uint8_t count)
{
    transport_ = transport;
    world_ = world;
    bots_.clear();
    for (uint8_t i = 0; i < count; ++i) {
        Bot bot;
        bot.id = static_cast<uint8_t>(firstId + i);
        // Spread the bots over the pace and fire cycles so they do not move or
        // shoot in unison.
        bot.pacePhase = 0.7f * static_cast<float>(i);
        bot.fireOffset = 0.2 * static_cast<double>(i);
        bots_.push_back(bot);
        transport_->Connect(bot.id);
        transport_->Join(bot.id);
    }
}

InputCmd MockBots::BuildCommand(Bot& bot, uint32_t tick) const
{
    InputCmd cmd{};
    cmd.tick = tick;
    if (!bot.hasView) {
        return cmd;
    }
    const sim::PlayerSimState& me = bot.view.local;
    cmd.yaw = me.yaw;
    cmd.pitch = me.pitch;
    cmd.viewTick = bot.view.serverTick;
    cmd.viewFrac = 0.0f;
    if ((me.flags & NetStateFlags::IS_DEAD) != 0) {
        bot.firing = false;
        return cmd;
    }

    // Strafe along the facing's right axis with the v1 pace sinusoid: the axis
    // value is the sinusoid's velocity as a fraction of walk speed.
    const double t = static_cast<double>(tick) * static_cast<double>(sim::TICK_DT);
    const float paceAxis = PACE_AMP * PACE_W / PhysicsConfig::MAX_WALK_SPEED;
    cmd.moveX = paceAxis * static_cast<float>(std::cos(t * PACE_W + bot.pacePhase));

    // Nearest living enemy the bot can see, and the nearest one overall.
    const sim::Vec3 eye = {me.position.x, me.position.y + PhysicsConfig::EYE_HEIGHT,
                           me.position.z};
    bool visible = false;
    float visibleDistSq = 0.0f;
    sim::Vec3 aim{};
    bool any = false;
    float goalDistSq = 0.0f;
    sim::Vec3 goal{};
    for (uint8_t i = 0; i < bot.view.remoteCount && i < MAX_PLAYERS - 1; ++i) {
        const RemotePlayerState& r = bot.view.remotes[i];
        if (r.team == bot.view.localTeam || (r.flags & NetStateFlags::IS_DEAD) != 0) {
            continue;
        }
        const sim::Vec3 chest = {r.position.x, r.position.y + CHEST_HEIGHT, r.position.z};
        const sim::Vec3 d = chest - eye;
        const float distSq = sim::LengthSq(d);
        if (distSq < 1e-6f) {
            continue;
        }
        if (!any || distSq < goalDistSq) {
            any = true;
            goalDistSq = distSq;
            goal = r.position;
        }
        if (visible && distSq >= visibleDistSq) {
            continue;
        }
        const float dist = std::sqrt(distSq);
        if (world_ != nullptr && sim::RaycastWorld(*world_, eye, d * (1.0f / dist)) < dist) {
            continue;
        }
        visible = true;
        visibleDistSq = distSq;
        aim = d;
    }

    bool wantFire = false;
    if (visible) {
        cmd.yaw = WrapYaw(std::atan2(aim.x, aim.z));
        cmd.pitch = ClampPitch(std::atan2(aim.y, std::sqrt(aim.x * aim.x + aim.z * aim.z)));
        // A trigger press cancels a reload, and the empty reload outlasts the
        // burst gap, so hold fire until it finishes.
        wantFire = (me.flags & NetStateFlags::IS_RELOADING) == 0 &&
                   std::fmod(t + bot.fireOffset, FIRE_PERIOD) < BURST_SECONDS;
        if (!wantFire && visibleDistSq > ENGAGE_RANGE * ENGAGE_RANGE) {
            cmd.moveY = 1.0f;
        }
        bot.checkTick = tick; // the stuck check only measures seeking
        bot.checkPos = me.position;
    } else if (any) {
        cmd.yaw = SeekHeading(bot, tick, me.position, goal);
        cmd.pitch = 0.0f;
        cmd.moveX = 0.0f;
        cmd.moveY = 1.0f;
    }
    if (wantFire) {
        cmd.held |= InputButtons::FIRE;
        if (!bot.firing) {
            cmd.pressed |= InputButtons::FIRE;
        }
    }
    bot.firing = wantFire;
    return cmd;
}

float MockBots::SeekHeading(Bot& bot, uint32_t tick, sim::Vec3 position, sim::Vec3 goal) const
{
    if (tick - bot.checkTick >= STUCK_CHECK_TICKS) {
        const sim::Vec3 moved = position - bot.checkPos;
        if (moved.x * moved.x + moved.z * moved.z < STUCK_DISTANCE * STUCK_DISTANCE) {
            bot.detourTicksLeft = DETOUR_TICKS;
            bot.detourSign = -bot.detourSign;
        }
        bot.checkTick = tick;
        bot.checkPos = position;
    }

    float heading = std::atan2(goal.x - position.x, goal.z - position.z);
    if (bot.detourTicksLeft > 0) {
        --bot.detourTicksLeft;
        heading += bot.detourSign * 0.5f * sim::PI;
    }
    if (world_ == nullptr) {
        return WrapYaw(heading);
    }

    // The clear heading nearest the wanted one, in 20-degree steps.
    const sim::Vec3 probe = {position.x, position.y + PROBE_HEIGHT, position.z};
    const float step = sim::PI / 9.0f;
    for (int k = 0; k <= 8; ++k) {
        for (int side = 0; side < (k == 0 ? 1 : 2); ++side) {
            const float candidate =
                heading + (side == 0 ? 1.0f : -1.0f) * bot.detourSign * step * static_cast<float>(k);
            const sim::Vec3 dir = {std::sin(candidate), 0.0f, std::cos(candidate)};
            if (sim::RaycastWorld(*world_, probe, dir) >= LOOKAHEAD) {
                return WrapYaw(candidate);
            }
        }
    }
    return WrapYaw(heading);
}

void MockBots::BeforeTick(uint32_t nextServerTick)
{
    for (Bot& bot : bots_) {
        const InputCmd cmd = BuildCommand(bot, nextServerTick);
        // Commands in a packet are consecutive; a gap starts a new run.
        if (bot.recentCount > 0 && bot.recent[bot.recentCount - 1].tick + 1 != cmd.tick) {
            bot.recentCount = 0;
        }
        if (bot.recentCount == INPUT_REDUNDANCY) {
            for (uint8_t i = 1; i < INPUT_REDUNDANCY; ++i) {
                bot.recent[i - 1] = bot.recent[i];
            }
            --bot.recentCount;
        }
        bot.recent[bot.recentCount++] = cmd;

        InputPacket packet{};
        packet.count = bot.recentCount;
        for (uint8_t i = 0; i < bot.recentCount; ++i) {
            packet.cmds[i] = bot.recent[i];
        }
        transport_->SendInput(bot.id, packet);
    }
}

void MockBots::AfterTick()
{
    Snapshot snap{};
    for (Bot& bot : bots_) {
        while (transport_->PopSnapshot(bot.id, snap)) {
            if (!bot.hasView || TickNewer(snap.serverTick, bot.view.serverTick)) {
                bot.view = snap;
                bot.hasView = true;
            }
        }
        MapInfo info{};
        while (transport_->PopMapInfo(bot.id, info)) {
        }
    }
}

} // namespace net
