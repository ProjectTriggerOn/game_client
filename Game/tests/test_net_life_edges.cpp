// Built and run by tools/run_net_tests.ps1.
#include "life_edges.h"

#include <cstdio>

static int g_fail = 0;
#define CHECK(c)                                                         \
    do {                                                                 \
        if (!(c)) {                                                      \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);     \
            ++g_fail;                                                    \
        }                                                                \
    } while (0)

using net::LifeEdge;
using net::LifeEdges;

static Snapshot Snap(uint32_t tick, bool dead, float yaw)
{
    Snapshot s{};
    s.serverTick = tick;
    s.local.flags = dead ? NetStateFlags::IS_DEAD : NetStateFlags::IS_GROUNDED;
    s.local.yaw = yaw;
    return s;
}

static void first_snapshot_is_join()
{
    LifeEdges e;
    CHECK(e.OnAccepted(Snap(10, false, 1.0f)) == LifeEdge::JOINED);
    CHECK(e.OnAccepted(Snap(11, false, 1.0f)) == LifeEdge::NONE);
}

static void death_then_respawn()
{
    LifeEdges e;
    e.OnAccepted(Snap(10, false, 0.0f));
    CHECK(e.OnAccepted(Snap(11, true, 0.0f)) == LifeEdge::DIED);
    CHECK(e.OnAccepted(Snap(12, true, 0.3f)) == LifeEdge::NONE);
    CHECK(e.OnAccepted(Snap(13, false, 2.0f)) == LifeEdge::RESPAWNED);
    CHECK(e.OnAccepted(Snap(14, false, 0.3f)) == LifeEdge::NONE);
}

// The respawn tick R is the only snapshot that carries the spawn yaw: from R+1
// the server has applied commands the client sent while dead. If R and R+1
// arrive in the same frame, the edge must still be reported on R.
static void respawn_edge_on_first_alive_snapshot_of_a_frame()
{
    LifeEdges e;
    e.OnAccepted(Snap(10, false, 0.0f));
    e.OnAccepted(Snap(11, true, 0.3f));
    const LifeEdge r = e.OnAccepted(Snap(12, false, 2.0f));   // R, spawn yaw
    const LifeEdge r1 = e.OnAccepted(Snap(13, false, 0.3f));  // R+1, dead-camera yaw
    CHECK(r == LifeEdge::RESPAWNED);
    CHECK(r1 == LifeEdge::NONE);
}

static void reset_rejoins()
{
    LifeEdges e;
    e.OnAccepted(Snap(10, true, 0.0f));
    e.Reset();
    CHECK(e.OnAccepted(Snap(3, false, 0.5f)) == LifeEdge::JOINED);
}

static void join_while_dead_then_respawn()
{
    LifeEdges e;
    CHECK(e.OnAccepted(Snap(10, true, 0.0f)) == LifeEdge::JOINED);
    CHECK(e.OnAccepted(Snap(11, false, 1.0f)) == LifeEdge::RESPAWNED);
}

// Commands sent while we see ourselves dead are applied after the respawn, so
// they must be neutral until an alive snapshot arrives.
static void seen_dead_follows_accepted_snapshots()
{
    LifeEdges e;
    CHECK(!e.SeenDead());
    e.OnAccepted(Snap(10, false, 0.0f));
    CHECK(!e.SeenDead());
    e.OnAccepted(Snap(11, true, 0.0f));
    CHECK(e.SeenDead());
    e.OnAccepted(Snap(12, false, 0.0f));
    CHECK(!e.SeenDead());
    e.OnAccepted(Snap(13, true, 0.0f));
    e.Reset();
    CHECK(!e.SeenDead());
}

int main()
{
    first_snapshot_is_join();
    death_then_respawn();
    respawn_edge_on_first_alive_snapshot_of_a_frame();
    reset_rejoins();
    join_while_dead_then_respawn();
    seen_dead_follows_accepted_snapshots();
    if (g_fail == 0) std::printf("test_net_life_edges: ok\n");
    return g_fail == 0 ? 0 : 1;
}
