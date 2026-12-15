// Built and run by tools/run_net_tests.ps1.
#include "command_builder.h"

#include <cmath>
#include <cstdio>

static int g_fail = 0;
#define CHECK(c)                                                         \
    do {                                                                 \
        if (!(c)) {                                                      \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);     \
            ++g_fail;                                                    \
        }                                                                \
    } while (0)

using net::CommandBuilder;
using net::FrameInput;

static FrameInput Frame(uint16_t held, uint16_t triggered)
{
    FrameInput in{};
    in.held = held;
    in.triggered = triggered;
    return in;
}

static void edge_held_two_frames_then_one_tick()
{
    CommandBuilder b;
    b.Latch(Frame(InputButtons::FIRE, InputButtons::FIRE));
    b.Latch(Frame(InputButtons::FIRE, 0));
    const InputCmd first = b.Build(10, 0, 0.0f);
    CHECK(first.pressed == InputButtons::FIRE);
    const InputCmd second = b.Build(11, 0, 0.0f);
    CHECK(second.pressed == 0);
    CHECK(second.held == InputButtons::FIRE);
}

static void sub_frame_tap_registers_once()
{
    CommandBuilder b;
    b.Latch(Frame(0, InputButtons::JUMP));
    const InputCmd first = b.Build(10, 0, 0.0f);
    CHECK(first.pressed == InputButtons::JUMP);
    CHECK(first.held == 0);
    CHECK(b.Build(11, 0, 0.0f).pressed == 0);
}

static void multi_tick_frame_first_only()
{
    CommandBuilder b;
    b.Latch(Frame(0, InputButtons::RELOAD));
    CHECK(b.Build(10, 0, 0.0f).pressed == InputButtons::RELOAD);
    CHECK(b.Build(11, 0, 0.0f).pressed == 0);
    CHECK(b.Build(12, 0, 0.0f).pressed == 0);
}

static void edge_from_held_transition()
{
    CommandBuilder b;
    b.Latch(Frame(0, 0));
    b.Latch(Frame(InputButtons::ADS, 0));
    CHECK(b.Build(1, 0, 0.0f).pressed == InputButtons::ADS);
}

static void held_through_frames_is_not_a_new_edge()
{
    CommandBuilder b;
    b.Latch(Frame(InputButtons::SPRINT, 0));
    CHECK(b.Build(1, 0, 0.0f).pressed == InputButtons::SPRINT);
    b.Latch(Frame(InputButtons::SPRINT, 0));
    CHECK(b.Build(2, 0, 0.0f).pressed == 0);
}

static void neutral_keeps_angles_drops_edges()
{
    CommandBuilder b;
    FrameInput live = Frame(InputButtons::FIRE, InputButtons::FIRE);
    live.moveY = 1.0f;
    live.yaw = 1.0f;
    live.pitch = 0.2f;
    b.Latch(live);

    FrameInput paused{};
    paused.neutral = true;
    paused.held = InputButtons::FIRE;   // still physically held, but paused
    paused.moveY = 1.0f;
    paused.yaw = 1.5f;
    paused.pitch = 0.3f;
    b.Latch(paused);

    const InputCmd cmd = b.Build(1, 0, 0.0f);
    CHECK(cmd.pressed == 0);
    CHECK(cmd.held == 0);
    CHECK(cmd.moveX == 0.0f);
    CHECK(cmd.moveY == 0.0f);
    CHECK(cmd.yaw == 1.5f);
    CHECK(cmd.pitch == 0.3f);
}

static void sanitises()
{
    CommandBuilder b;
    FrameInput in = Frame(0xFFFF, 0);
    in.moveX = 5.0f;
    in.moveY = -3.0f;
    in.yaw = 7.0f;
    in.pitch = 2.0f;
    b.Latch(in);
    const InputCmd cmd = b.Build(1, 0, 0.0f);
    CHECK(cmd.moveX == 1.0f);
    CHECK(cmd.moveY == -1.0f);
    CHECK(cmd.yaw >= -sim::PI && cmd.yaw < sim::PI);
    CHECK(std::fabs(cmd.yaw - (7.0f - sim::TWO_PI)) < 1e-5f);
    CHECK(cmd.pitch == sim::PI * 0.5f);
    CHECK(cmd.held == InputButtons::ALL);
    CHECK(cmd.pressed == InputButtons::ALL);

    CHECK(net::WrapYaw(-sim::PI) == -sim::PI);
    CHECK(net::WrapYaw(sim::PI) == -sim::PI);
    CHECK(net::WrapYaw(0.25f) == 0.25f);
    CHECK(net::WrapYaw(-20.0f) >= -sim::PI && net::WrapYaw(-20.0f) < sim::PI);
    CHECK(net::ClampPitch(-9.0f) == -sim::PI * 0.5f);
}

static void tick_and_view_fields()
{
    CommandBuilder b;
    b.Latch(Frame(0, 0));
    const InputCmd cmd = b.Build(42, 40, 0.25f);
    CHECK(cmd.tick == 42);
    CHECK(cmd.viewTick == 40);
    CHECK(cmd.viewFrac == 0.25f);
}

static void reset_clears_latch_and_held_memory()
{
    CommandBuilder b;
    b.Latch(Frame(InputButtons::FIRE, InputButtons::FIRE));
    b.Reset();
    CHECK(b.Build(1, 0, 0.0f).pressed == 0);
    // After Reset the previous held state is forgotten, so a held button is a new edge.
    b.Latch(Frame(InputButtons::FIRE, 0));
    CHECK(b.Build(2, 0, 0.0f).pressed == InputButtons::FIRE);
}

int main()
{
    edge_held_two_frames_then_one_tick();
    sub_frame_tap_registers_once();
    multi_tick_frame_first_only();
    edge_from_held_transition();
    held_through_frames_is_not_a_new_edge();
    neutral_keeps_angles_drops_edges();
    sanitises();
    tick_and_view_fields();
    reset_clears_latch_and_held_memory();
    if (g_fail != 0) {
        std::printf("test_net_command_builder: %d check(s) failed\n", g_fail);
        return 1;
    }
    std::printf("test_net_command_builder: ok\n");
    return 0;
}
