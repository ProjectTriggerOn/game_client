// Built and run by tools/run_net_tests.ps1.
#include "life_edges.h"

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

using net::LifeEdge;
using net::LifeEdges;
using net::SpawnFacingYaw;

static Snapshot Snap(uint32_t tick, bool dead, float yaw)
{
    Snapshot s{};
    s.serverTick = tick;
    s.local.flags = dead ? NetStateFlags::IS_DEAD : NetStateFlags::IS_GROUNDED;
    s.local.yaw = yaw;
    return s;
}

static Snapshot Phase(uint32_t tick, uint8_t matchState)
{
    Snapshot s = Snap(tick, false, 0.0f);
    s.matchState = matchState;
    return s;
}

// A new match puts every joined player at a fresh spawn without a death: the
// first snapshot that has left ENDED is an edge, once.
static void match_reset_after_ended_is_an_edge()
{
    LifeEdges e;
    e.OnAccepted(Phase(10, MatchState::PLAYING));
    CHECK(e.OnAccepted(Phase(11, MatchState::ENDED)) == LifeEdge::NONE);
    CHECK(e.OnAccepted(Phase(12, MatchState::ENDED)) == LifeEdge::NONE);
    CHECK(e.OnAccepted(Phase(13, MatchState::COUNTDOWN)) == LifeEdge::MATCH_RESET);
    CHECK(e.OnAccepted(Phase(14, MatchState::COUNTDOWN)) == LifeEdge::NONE);
    CHECK(e.OnAccepted(Phase(15, MatchState::PLAYING)) == LifeEdge::NONE);
}

// Dead when the match ended, alive in the new match: one edge, the reset.
static void match_reset_wins_over_respawn()
{
    LifeEdges e;
    e.OnAccepted(Phase(10, MatchState::PLAYING));
    Snapshot ended = Snap(11, true, 0.0f);
    ended.matchState = MatchState::ENDED;
    e.OnAccepted(ended);
    CHECK(e.OnAccepted(Phase(12, MatchState::WAITING)) == LifeEdge::MATCH_RESET);
}

// The facing comes from localSpawnYawQ, never from local.yaw (which carries the
// aim of commands sent before the client saw the edge), wrapped to [-pi, pi).
static void spawn_facing_reads_the_wire_field()
{
    const float yaws[] = { 0.0f, 1.0f, -1.0f, 3.0f, -3.1f, 3.14159f };
    for (float y : yaws) {
        Snapshot s = Snap(10, false, 0.7f);
        s.localSpawnYawQ = QuantizeYaw16(y);
        const float got = SpawnFacingYaw(s);
        float d = std::fabs(got - y);
        if (d > 3.14159265f) d = 6.28318531f - d;
        CHECK(d < 1e-3f);
        CHECK(got >= -3.14159265f && got < 3.14159265f);
    }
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

static void lost_respawn_snapshot_still_faces_spawn()
{
    LifeEdges e;
    e.OnAccepted(Snap(11, true, 0.3f));
    Snapshot next = Snap(13, false, 0.3f);
    next.localSpawnYawQ = QuantizeYaw16(2.0f);
    CHECK(e.OnAccepted(next) == LifeEdge::RESPAWNED);
    CHECK(std::fabs(SpawnFacingYaw(next) - 2.0f) < 1e-3f);
}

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
    match_reset_after_ended_is_an_edge();
    match_reset_wins_over_respawn();
    spawn_facing_reads_the_wire_field();
    lost_respawn_snapshot_still_faces_spawn();
    if (g_fail == 0) std::printf("test_net_life_edges: ok\n");
    return g_fail == 0 ? 0 : 1;
}
