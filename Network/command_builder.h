#pragma once
// Turns per-frame input into exactly one InputCmd per simulation tick.
// Frames and 64 Hz ticks do not line up, so button down-edges are latched per
// frame and handed to the first tick that consumes them: a tap shorter than a
// frame or a tick still reaches the sim once, and a frame that runs several
// ticks does not repeat it.

#include <cmath>
#include <cstdint>

#include "sim_math.h"
#include "sim_types.h"

namespace net {

struct FrameInput {
    float moveX = 0.0f, moveY = 0.0f, yaw = 0.0f, pitch = 0.0f;
    uint16_t held = 0;
    // Down-edges the input loggers saw this frame; the only trace of a tap
    // that went down and up again between two samples.
    uint16_t triggered = 0;
    // Pause, UI input lock or the respawn fade. Match freezes are not neutral:
    // the server decides when a freeze ends.
    bool neutral = false;
};

// [-pi, pi), the range the server reports and the sim steps with.
inline float WrapYaw(float yaw)
{
    float wrapped = yaw - sim::TWO_PI * std::floor((yaw + sim::PI) / sim::TWO_PI);
    if (wrapped >= sim::PI) {
        wrapped -= sim::TWO_PI;
    }
    if (!(wrapped >= -sim::PI)) {
        wrapped = -sim::PI;
    }
    return wrapped;
}

inline float ClampPitch(float pitch)
{
    return std::fmin(std::fmax(pitch, -sim::PI * 0.5f), sim::PI * 0.5f);
}

class CommandBuilder {
public:
    void Reset() { *this = CommandBuilder(); }

    // Once per frame, before any tick of that frame is built.
    void Latch(const FrameInput& in)
    {
        yaw_ = in.yaw;
        pitch_ = in.pitch;
        if (in.neutral) {
            moveX_ = moveY_ = 0.0f;
            held_ = 0;
            latched_ = 0;
            prevHeld_ = 0;
            return;
        }
        moveX_ = in.moveX;
        moveY_ = in.moveY;
        held_ = in.held;
        latched_ = static_cast<uint16_t>(latched_ | in.triggered | (in.held & ~prevHeld_));
        prevHeld_ = in.held;
    }

    // Once per tick. Only the first tick after a Latch carries its edges.
    InputCmd Build(uint32_t tick, uint32_t viewTick, float viewFrac)
    {
        InputCmd cmd{};
        cmd.tick = tick;
        cmd.moveX = std::fmin(std::fmax(moveX_, -1.0f), 1.0f);
        cmd.moveY = std::fmin(std::fmax(moveY_, -1.0f), 1.0f);
        cmd.yaw = WrapYaw(yaw_);
        cmd.pitch = ClampPitch(pitch_);
        cmd.held = static_cast<uint16_t>(held_ & InputButtons::ALL);
        cmd.pressed = static_cast<uint16_t>(latched_ & InputButtons::ALL);
        cmd.viewTick = viewTick;
        cmd.viewFrac = viewFrac;
        latched_ = 0;
        return cmd;
    }

private:
    float moveX_ = 0.0f, moveY_ = 0.0f, yaw_ = 0.0f, pitch_ = 0.0f;
    uint16_t held_ = 0;
    uint16_t prevHeld_ = 0;
    uint16_t latched_ = 0;
};

} // namespace net
