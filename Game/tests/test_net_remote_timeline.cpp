// net-test-sources: Network/remote_timeline.cpp
#include "remote_timeline.h"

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

using net::RemoteTimeline;

static bool Near(float a, float b, float eps = 1e-5f) { return std::fabs(a - b) <= eps; }

static RemotePlayerState At(float x)
{
    RemotePlayerState s{};
    s.position = {x, 0.0f, 0.0f};
    return s;
}

static void lerp_midpoint()
{
    RemoteTimeline t;
    t.Push(10, At(0.0f));
    t.Push(11, At(1.0f));
    RemotePlayerState out{};
    bool ex = true;
    CHECK(t.Sample(10.5, out, ex));
    CHECK(Near(out.position.x, 0.5f));
    CHECK(!ex);
}

static void gap_interpolates_across_missing_tick()
{
    RemoteTimeline t;
    t.Push(10, At(0.0f));
    t.Push(12, At(2.0f));
    RemotePlayerState out{};
    bool ex = true;
    CHECK(t.Sample(11.0, out, ex));
    CHECK(Near(out.position.x, 1.0f));
    CHECK(!ex);
}

static void out_of_order_fill()
{
    RemoteTimeline t;
    t.Push(10, At(0.0f));
    t.Push(12, At(1.5f));
    t.Push(11, At(0.5f)); // late arrival fills the gap
    CHECK(t.NewestTick() == 12);
    RemotePlayerState out{};
    bool ex = true;
    CHECK(t.Sample(11.5, out, ex));
    CHECK(Near(out.position.x, 1.0f)); // 11 (x=0.5) .. 12 (x=1.5); 10..12 would give 1.125
    CHECK(!ex);
}

static void yaw_takes_short_arc_across_pi()
{
    RemoteTimeline t;
    RemotePlayerState a = At(0.0f), b = At(0.0f);
    a.yaw = 3.0f;
    b.yaw = -3.0f;
    t.Push(10, a);
    t.Push(11, b);
    RemotePlayerState out{};
    bool ex = true;
    CHECK(t.Sample(10.5, out, ex));
    CHECK(std::fabs(out.yaw) > 3.0f);
    CHECK(Near(std::fabs(out.yaw), sim::PI));
    CHECK(out.yaw >= -sim::PI && out.yaw < sim::PI);
}

static void extrapolate_capped_100ms()
{
    RemoteTimeline t;
    RemotePlayerState s = At(0.0f);
    s.velocity = {6.4f, 0.0f, 0.0f};
    t.Push(10, s);
    RemotePlayerState out{};
    bool ex = false;
    CHECK(t.Sample(10.0, out, ex));
    CHECK(Near(out.position.x, 0.0f));
    CHECK(!ex);
    CHECK(t.Sample(13.0, out, ex));
    CHECK(Near(out.position.x, 0.3f));
    CHECK(ex);
    ex = false;
    CHECK(t.Sample(20.0, out, ex));
    CHECK(Near(out.position.x, 0.64f));
    CHECK(ex);
}

static void before_oldest_holds_oldest()
{
    RemoteTimeline t;
    RemotePlayerState a = At(3.0f);
    a.health = 77;
    t.Push(10, a);
    t.Push(11, At(4.0f));
    RemotePlayerState out{};
    bool ex = true;
    CHECK(t.Sample(5.0, out, ex));
    CHECK(Near(out.position.x, 3.0f));
    CHECK(out.health == 77);
    CHECK(!ex);
}

static void teleport_no_lerp()
{
    RemoteTimeline t;
    t.Push(10, At(0.0f));
    t.Push(11, At(5.0f));
    RemotePlayerState out{};
    bool ex = true;
    CHECK(t.Sample(10.5, out, ex));
    CHECK(Near(out.position.x, 5.0f));
}

static void discrete_fields_from_older()
{
    RemoteTimeline t;
    RemotePlayerState a = At(0.0f), b = At(1.0f);
    a.flags = NetStateFlags::IS_FIRING;
    a.health = 150;
    a.fireCounter = 7;
    a.kills = 2;
    a.deaths = 1;
    b.flags = 0;
    b.health = 120;
    b.fireCounter = 8;
    b.kills = 3;
    b.deaths = 2;
    t.Push(10, a);
    t.Push(11, b);
    RemotePlayerState out{};
    bool ex = true;
    CHECK(t.Sample(10.9, out, ex));
    CHECK(out.flags == NetStateFlags::IS_FIRING);
    CHECK(out.health == 150);
    CHECK(out.fireCounter == 7);
    CHECK(out.kills == 2);
    CHECK(out.deaths == 1);
    CHECK(Near(out.position.x, 0.9f));
}

static void reset_clears_history()
{
    RemoteTimeline t;
    RemotePlayerState out{};
    bool ex = false;
    CHECK(!t.Sample(10.0, out, ex));
    t.Push(5000, At(9.0f));
    t.Reset();
    CHECK(!t.Sample(5000.0, out, ex));
    t.Push(10, At(1.0f));
    CHECK(t.NewestTick() == 10);
    CHECK(t.Sample(10.0, out, ex));
    CHECK(Near(out.position.x, 1.0f));
}

static void too_old_push_dropped()
{
    RemoteTimeline t;
    t.Push(100, At(1.0f));
    t.Push(100 - RemoteTimeline::SIZE, At(9.0f)); // would alias slot of tick 100
    CHECK(t.NewestTick() == 100);
    RemotePlayerState out{};
    bool ex = true;
    CHECK(t.Sample(100.0, out, ex));
    CHECK(Near(out.position.x, 1.0f));
}

int main()
{
    lerp_midpoint();
    gap_interpolates_across_missing_tick();
    out_of_order_fill();
    yaw_takes_short_arc_across_pi();
    extrapolate_capped_100ms();
    before_oldest_holds_oldest();
    teleport_no_lerp();
    discrete_fields_from_older();
    reset_clears_history();
    too_old_push_dropped();
    if (g_fail != 0) {
        std::printf("test_net_remote_timeline: %d check(s) failed\n", g_fail);
        return 1;
    }
    std::printf("test_net_remote_timeline: ok\n");
    return 0;
}
