#include "remote_timeline.h"

#include <algorithm>
#include <cmath>

#include "command_builder.h" // WrapYaw
#include "sim_config.h"

namespace net {

void RemoteTimeline::Reset()
{
    slots_ = {};
    newest_ = 0;
    hasData_ = false;
}

void RemoteTimeline::Push(uint32_t serverTick, const RemotePlayerState& s)
{
    if (!hasData_ || TickNewer(serverTick, newest_)) {
        newest_ = serverTick;
        hasData_ = true;
    } else if (newest_ - serverTick >= SIZE) {
        return; // outside the window: its slot now belongs to a newer tick
    }
    Slot& slot = slots_[serverTick % SIZE];
    slot.tick = serverTick;
    slot.valid = true;
    slot.state = s;
}

bool RemoteTimeline::Has(uint32_t tick) const
{
    const Slot& slot = slots_[tick % SIZE];
    return slot.valid && slot.tick == tick && newest_ - tick < SIZE;
}

const RemotePlayerState& RemoteTimeline::At(uint32_t tick) const
{
    return slots_[tick % SIZE].state;
}

uint32_t RemoteTimeline::OldestBound() const
{
    return newest_ >= SIZE - 1 ? newest_ - (SIZE - 1) : 0;
}

bool RemoteTimeline::Sample(double tick, RemotePlayerState& out, bool& extrapolated) const
{
    extrapolated = false;
    if (!hasData_) {
        return false;
    }

    const double newest = static_cast<double>(newest_);
    if (tick >= newest) {
        out = At(newest_);
        if (tick > newest) {
            const double ahead = std::min(tick - newest, MAX_EXTRAPOLATE_TICKS);
            const float seconds = static_cast<float>(ahead / sim::TICK_RATE);
            out.position = out.position + out.velocity * seconds;
            extrapolated = true;
        }
        return true;
    }

    // a: newest stored tick at or before `tick`. The newest tick is always
    // stored, so b (the first stored tick after a) always exists.
    const uint32_t lo = OldestBound();
    bool found = false;
    uint32_t a = 0;
    if (tick >= static_cast<double>(lo)) {
        for (uint32_t t = static_cast<uint32_t>(std::floor(tick));; --t) {
            if (Has(t)) {
                a = t;
                found = true;
                break;
            }
            if (t == lo) {
                break;
            }
        }
    }
    if (!found) {
        for (uint32_t t = lo;; ++t) {
            if (Has(t)) {
                out = At(t); // before the oldest stored tick: hold it
                return true;
            }
        }
    }
    uint32_t b = a + 1;
    while (!Has(b)) {
        ++b;
    }

    const RemotePlayerState& sa = At(a);
    const RemotePlayerState& sb = At(b);
    const float guard = LagCompConfig::TELEPORT_GUARD;
    if (sim::LengthSq(sb.position - sa.position) > guard * guard) {
        out = sb; // respawn or teleport: never draw the player sliding across the map
        return true;
    }

    const float f = static_cast<float>((tick - static_cast<double>(a)) / static_cast<double>(b - a));
    out = sa; // discrete fields come from the older state
    out.position = sa.position + (sb.position - sa.position) * f;
    out.velocity = sa.velocity + (sb.velocity - sa.velocity) * f;
    out.pitch = sa.pitch + (sb.pitch - sa.pitch) * f;
    out.yaw = WrapYaw(sa.yaw + WrapYaw(sb.yaw - sa.yaw) * f);
    return true;
}

} // namespace net
