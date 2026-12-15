#pragma once
// Per-remote-player history of snapshot states keyed by server tick. The
// renderer samples it at a fractional render tick from InterpClock: between two
// stored ticks it interpolates, past the newest it extrapolates briefly and then
// holds.

#include <array>
#include <cstdint>

#include "protocol.h"

namespace net {

class RemoteTimeline {
public:
    static constexpr uint32_t SIZE = 64;
    // Longest extrapolation past the newest tick: 100 ms at 64 Hz.
    static constexpr double MAX_EXTRAPOLATE_TICKS = 0.1 * sim::TICK_RATE;

    void Reset();
    // Older ticks are accepted to fill gaps left by reordered snapshots; ticks
    // that fell out of the window are dropped. NewestTick only moves forward.
    void Push(uint32_t serverTick, const RemotePlayerState& s);
    // False only when nothing has been pushed since Reset.
    bool Sample(double tick, RemotePlayerState& out, bool& extrapolated) const;
    uint32_t NewestTick() const { return newest_; }

private:
    struct Slot {
        uint32_t tick = 0;
        bool valid = false;
        RemotePlayerState state{};
    };

    bool Has(uint32_t tick) const;
    const RemotePlayerState& At(uint32_t tick) const;
    uint32_t OldestBound() const;

    std::array<Slot, SIZE> slots_{};
    uint32_t newest_ = 0;
    bool hasData_ = false;
};

} // namespace net
