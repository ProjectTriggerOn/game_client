// net-test-sources: Network/local_prediction.cpp
#include "local_prediction.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <vector>

static int g_fail = 0;
#define CHECK(c)                                                         \
    do {                                                                 \
        if (!(c)) {                                                      \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);     \
            ++g_fail;                                                    \
        }                                                                \
    } while (0)

namespace {

constexpr double DT = 1.0 / 64.0;
constexpr uint8_t TEAM = PlayerTeam::RED;
constexpr float FACING_YAW = 0.7f;
constexpr float FACING_PITCH = 0.1f;

std::vector<sim::Collider> FlatWorld()
{
    sim::Collider floor{};
    floor.box.min = { -100.0f, -1.0f, -100.0f };
    floor.box.max = { 100.0f, 0.0f, 100.0f };
    floor.isGround = true;
    return { floor };
}

const std::vector<sim::Collider> g_world = FlatWorld();

Snapshot MakeSnapshot(uint32_t tick, const sim::PlayerSimState& state, float lead,
                      uint16_t underruns = 0)
{
    Snapshot snap{};
    snap.serverTick = tick;
    snap.inputLead = lead;
    snap.underruns = underruns;
    snap.local = state;
    return snap;
}

bool SameBits(const sim::PlayerSimState& a, const sim::PlayerSimState& b)
{
    return std::memcmp(&a, &b, sizeof(a)) == 0;
}

// A minimal authoritative server: consumes the client's packets and steps one
// command per tick, repeating the last real command when one is missing (the
// same rule as the server's input buffer).
struct ServerTwin {
    sim::PlayerSimState state{};
    uint32_t tick = 0;
    std::map<uint32_t, InputCmd> received;
    bool hasReal = false;
    InputCmd lastReal{};
    std::map<uint32_t, sim::PlayerSimState> history;

    void Start(uint32_t startTick, const sim::PlayerSimState& s)
    {
        tick = startTick;
        state = s;
        history[tick] = state;
    }
    void Consume(const std::vector<InputPacket>& packets)
    {
        for (const InputPacket& p : packets) {
            for (uint8_t i = 0; i < p.count; ++i) {
                received.emplace(p.cmds[i].tick, p.cmds[i]);
            }
        }
    }
    void AdvanceTo(uint32_t target)
    {
        while (tick < target) {
            ++tick;
            InputCmd cmd{};
            auto it = received.find(tick);
            if (it != received.end()) {
                cmd = it->second;
                lastReal = cmd;
                hasReal = true;
            } else {
                cmd = sim::UnderrunCommand(hasReal ? &lastReal : nullptr, tick,
                                           hasReal ? tick - lastReal.tick : 0,
                                           state.yaw, state.pitch);
            }
            sim::StepPlayer(state, cmd, TEAM, g_world);
            history[tick] = state;
        }
    }
    Snapshot SnapshotAt(uint32_t t, float lead, uint16_t underruns = 0) const
    {
        return MakeSnapshot(t, history.at(t), lead, underruns);
    }
};

net::FrameInput Live(float moveY, uint16_t held, uint16_t triggered)
{
    net::FrameInput in{};
    in.moveY = moveY;
    in.yaw = 0.3f;
    in.held = held;
    in.triggered = triggered;
    return in;
}

struct Rig {
    net::LocalPrediction prediction;
    net::CommandBuilder builder;
    ServerTwin twin;
    sim::PlayerSimState spawn = sim::SpawnState({ 0.0f, 0.0f, 0.0f }, 0.0f);

    // Starts the prediction from a first snapshot at tick S with rtt 0.1 s.
    net::PredictionOutput Start(uint32_t s)
    {
        prediction.Reset(TEAM);
        twin.Start(s, spawn);
        net::PredictionOutput out;
        prediction.OnSnapshot(MakeSnapshot(s, spawn, 0.0f), 0.1, FACING_YAW, FACING_PITCH,
                              g_world, out);
        return out;
    }
    net::PredictionOutput Frame(double dt)
    {
        net::PredictionOutput out;
        prediction.Advance(dt, builder, 0, 0.0f, g_world, out);
        twin.Consume(out.packets);
        return out;
    }
    // Runs `frames` frames of one tick each; the server lags `behind` ticks and
    // reports `lead` in every snapshot. Returns the number of corrections.
    int Run(int frames, int behind, float lead, const net::FrameInput& in)
    {
        int corrections = 0;
        for (int i = 0; i < frames; ++i) {
            builder.Latch(in);
            Frame(DT);
            const uint32_t serverTick = prediction.NewestTick() - behind;
            twin.AdvanceTo(serverTick);
            net::PredictionOutput out;
            prediction.OnSnapshot(twin.SnapshotAt(serverTick, lead), 0.1, FACING_YAW,
                                  FACING_PITCH, g_world, out);
            if (out.reconcile.corrected) {
                ++corrections;
            }
        }
        return corrections;
    }
};

void nothing_before_first_snapshot()
{
    net::LocalPrediction p;
    net::CommandBuilder b;
    p.Reset(TEAM);
    net::PredictionOutput out;
    p.Advance(0.1, b, 0, 0.0f, g_world, out);
    CHECK(out.steps.empty());
    CHECK(out.packets.empty());
    CHECK(!p.Started());
}

void startup_seeds_and_fills_neutral()
{
    Rig rig;
    const net::PredictionOutput out = rig.Start(100);
    CHECK(rig.prediction.Started());
    CHECK(out.resynced);
    const uint32_t seed = sim::InputClock::SeedTick(100, 0.1, 1.5f);
    CHECK(seed == 112);
    CHECK(rig.prediction.NewestTick() == seed - 1);
    for (uint32_t t = 101; t < seed; ++t) {
        const InputCmd* cmd = rig.prediction.RecordedCommand(t);
        CHECK(cmd != nullptr);
        if (cmd != nullptr) {
            CHECK(cmd->pressed == 0 && cmd->held == 0);
            CHECK(cmd->moveX == 0.0f && cmd->moveY == 0.0f);
            CHECK(cmd->yaw == FACING_YAW && cmd->pitch == FACING_PITCH);
        }
    }
    // The filled ticks were stepped: compare against the simulation just before the seed.
    sim::PlayerSimState expect = rig.spawn;
    for (uint32_t t = 101; t < seed; ++t) {
        sim::StepPlayer(expect, *rig.prediction.RecordedCommand(t), TEAM, g_world);
    }
    CHECK(SameBits(rig.prediction.Current(), expect));
    CHECK(rig.prediction.ResyncCount() == 1);
    CHECK(rig.prediction.JumpCount() == 1);
}

void one_packet_per_tick_last_four()
{
    Rig rig;
    rig.Start(100);
    rig.builder.Latch(Live(1.0f, 0, 0));
    for (int i = 0; i < 6; ++i) {
        const net::PredictionOutput out = rig.Frame(DT);
        CHECK(out.steps.size() == 1);
        CHECK(out.packets.size() == 1);
        if (out.steps.size() != 1 || out.packets.size() != 1) {
            continue;
        }
        const InputPacket& p = out.packets[0];
        CHECK(p.count == INPUT_REDUNDANCY);
        CHECK(p.cmds[3].tick == out.steps[0].cmd.tick);
        for (int k = 1; k < 4; ++k) {
            CHECK(p.cmds[k].tick == p.cmds[k - 1].tick + 1);
        }
    }
}

void multi_tick_frame()
{
    Rig rig;
    rig.Start(100);
    rig.builder.Latch(Live(0.0f, InputButtons::FIRE, InputButtons::FIRE));
    const net::PredictionOutput out = rig.Frame(3 * DT);
    CHECK(out.steps.size() == 3);
    CHECK(out.packets.size() == 3);
    if (out.steps.size() == 3) {
        CHECK((out.steps[0].cmd.pressed & InputButtons::FIRE) != 0);
        CHECK(out.steps[1].cmd.pressed == 0);
        CHECK(out.steps[2].cmd.pressed == 0);
        CHECK(out.steps[0].cmd.tick + 1 == out.steps[1].cmd.tick);
    }
}

void catchup_capped_at_four()
{
    Rig rig;
    rig.Start(100);
    const net::PredictionOutput out = rig.Frame(1.0);
    CHECK(out.steps.size() == 4);
}

void matching_server_no_correction()
{
    Rig rig;
    rig.Start(100);
    int corrections = 0;
    for (int phase = 0; phase < 4; ++phase) {
        corrections += rig.Run(25, 3, 1.5f, Live(1.0f, InputButtons::SPRINT, 0));
        corrections += rig.Run(1, 3, 1.5f, Live(1.0f, 0, InputButtons::JUMP));
        corrections += rig.Run(24, 3, 1.5f, Live(-1.0f, InputButtons::FIRE, 0));
    }
    CHECK(corrections == 0);
    CHECK(rig.prediction.ResyncCount() == 1);
    CHECK(rig.prediction.Current().fireCounter > 0);
}

void mismatch_replays()
{
    Rig rig;
    rig.Start(100);
    rig.Run(40, 3, 1.5f, Live(1.0f, 0, 0));
    rig.Frame(DT);   // so newest - 3 is a tick no snapshot used yet
    const uint32_t newest = rig.prediction.NewestTick();
    const uint32_t serverTick = newest - 3;
    rig.twin.AdvanceTo(serverTick);
    sim::PlayerSimState shifted = rig.twin.history.at(serverTick);
    shifted.position.x += 0.5f;

    sim::PlayerSimState expect = shifted;
    for (uint32_t t = serverTick + 1; t <= newest; ++t) {
        sim::StepPlayer(expect, *rig.prediction.RecordedCommand(t), TEAM, g_world);
    }

    net::PredictionOutput out;
    rig.prediction.OnSnapshot(MakeSnapshot(serverTick, shifted, 1.5f), 0.1, FACING_YAW,
                              FACING_PITCH, g_world, out);
    CHECK(out.reconcile.corrected);
    CHECK(SameBits(rig.prediction.Current(), expect));
}

void fired_step_has_shot_ray()
{
    Rig rig;
    rig.Start(100);
    rig.builder.Latch(Live(0.0f, InputButtons::FIRE, InputButtons::FIRE));
    sim::PlayerSimState before = rig.prediction.Current();
    const net::PredictionOutput out = rig.Frame(DT);
    CHECK(out.steps.size() == 1);
    if (out.steps.size() == 1) {
        CHECK(out.steps[0].events.fired);
        CHECK(out.steps[0].hasShot);
        sim::PlayerSimState after = before;
        sim::StepPlayer(after, out.steps[0].cmd, TEAM, g_world);
        const sim::ShotRay ray = sim::ComputeShotRay(after, TEAM);
        CHECK(std::memcmp(&ray, &out.steps[0].shot, sizeof(ray)) == 0);
    }
    const net::PredictionOutput idle = rig.Frame(DT);
    CHECK(idle.steps.size() == 1 && !idle.steps[0].hasShot);
}

// Runs normally until the post-startup suppression window is over, then one
// more tick without a snapshot, so newest - 3 is a tick no snapshot used yet.
void Settle(Rig& rig)
{
    rig.Run(30, 3, 1.5f, Live(1.0f, InputButtons::SPRINT, 0));
    rig.Frame(DT);
}

void forward_resync_fills_with_underrun_rule()
{
    Rig rig;
    rig.Start(100);
    Settle(rig);
    const uint32_t newest = rig.prediction.NewestTick();
    const InputCmd lastReal = *rig.prediction.RecordedCommand(newest);
    const uint32_t serverTick = newest - 3;
    rig.twin.AdvanceTo(serverTick);
    const uint32_t jumps = rig.prediction.JumpCount();

    net::PredictionOutput out;
    rig.prediction.OnSnapshot(rig.twin.SnapshotAt(serverTick, -5.0f), 0.1, FACING_YAW,
                              FACING_PITCH, g_world, out);
    CHECK(out.resynced);
    CHECK(rig.prediction.JumpCount() == jumps + 1);
    // lead -5 against target 1.5: ResyncTick = newest + 1 + round(6.5) =
    // newest + 8, the next tick to predict.
    const uint32_t nextTick = newest + 8;
    CHECK(rig.prediction.NewestTick() == nextTick - 1);
    for (uint32_t t = newest + 1; t < nextTick; ++t) {
        const InputCmd* cmd = rig.prediction.RecordedCommand(t);
        CHECK(cmd != nullptr);
        if (cmd != nullptr) {
            const InputCmd want =
                sim::UnderrunCommand(&lastReal, t, t - lastReal.tick, FACING_YAW, FACING_PITCH);
            CHECK(std::memcmp(cmd, &want, sizeof(want)) == 0);
        }
    }
    const net::PredictionOutput next = rig.Frame(DT);
    CHECK(next.steps.size() == 1 && next.steps[0].cmd.tick == nextTick);
}

void resync_suppressed_until_new_tick_plus_8()
{
    Rig rig;
    rig.Start(100);
    Settle(rig);
    uint32_t serverTick = rig.prediction.NewestTick() - 3;
    rig.twin.AdvanceTo(serverTick);
    net::PredictionOutput out;
    rig.prediction.OnSnapshot(rig.twin.SnapshotAt(serverTick, -5.0f), 0.1, FACING_YAW,
                              FACING_PITCH, g_world, out);
    CHECK(out.resynced);
    const uint32_t count = rig.prediction.ResyncCount();
    const uint32_t newTick = rig.prediction.NewestTick() + 1;
    // In-flight snapshots still report the pre-jump lead.
    while (serverTick + 1 < newTick + 8) {
        ++serverTick;
        rig.twin.AdvanceTo(serverTick);
        net::PredictionOutput o;
        rig.prediction.OnSnapshot(rig.twin.SnapshotAt(serverTick, -5.0f), 0.1, FACING_YAW,
                                  FACING_PITCH, g_world, o);
        CHECK(!o.resynced);
        rig.builder.Latch(Live(0.0f, 0, 0));
        rig.Frame(DT);
    }
    CHECK(rig.prediction.ResyncCount() == count);
}

void backward_resync_holds_clock()
{
    Rig rig;
    rig.Start(100);
    Settle(rig);
    const uint32_t newest = rig.prediction.NewestTick();
    const uint32_t serverTick = newest - 3;
    rig.twin.AdvanceTo(serverTick);
    net::PredictionOutput out;
    rig.prediction.OnSnapshot(rig.twin.SnapshotAt(serverTick, 12.0f), 0.1, FACING_YAW,
                              FACING_PITCH, g_world, out);
    CHECK(out.resynced);
    CHECK(rig.prediction.NewestTick() == newest);
    CHECK(rig.prediction.RecordedCommand(newest) != nullptr);
    // An in-flight snapshot still carrying the stale lead must not stack a
    // second hold on top of the first.
    rig.twin.AdvanceTo(serverTick + 1);
    net::PredictionOutput stale;
    rig.prediction.OnSnapshot(rig.twin.SnapshotAt(serverTick + 1, 12.0f), 0.1, FACING_YAW,
                              FACING_PITCH, g_world, stale);
    CHECK(!stale.resynced);
    CHECK(rig.prediction.PauseCount() == 1);
    CHECK(rig.prediction.RenumberCount() == 0);
    // lead 12 against target 1.5: ResyncTick = newest + 1 + round(-10.5) =
    // newest - 10 (half away from zero). PAUSE holds newest + 1 - (newest - 10)
    // = 11 ticks, then predicts newest + 1.
    for (int i = 0; i < 11; ++i) {
        CHECK(rig.Frame(DT).steps.empty());
    }
    const net::PredictionOutput resumed = rig.Frame(DT);
    CHECK(resumed.steps.size() == 1 && resumed.steps[0].cmd.tick == newest + 1);
}

void hitch_renumbers()
{
    Rig rig;
    rig.Start(100);
    Settle(rig);
    // The server hitches for a second: the client keeps predicting and sending
    // while no snapshot arrives, then the server resumes one tick later with
    // the backlog it could hold, reporting a lead of 58.
    const uint32_t lastSnap = rig.prediction.NewestTick() - 4;
    for (int i = 0; i < 64; ++i) {
        rig.builder.Latch(Live(1.0f, 0, 0));
        rig.Frame(DT);
    }
    const uint32_t newest = rig.prediction.NewestTick();
    const uint32_t serverTick = lastSnap + 1;
    rig.twin.AdvanceTo(serverTick);
    const sim::PlayerSimState before = rig.prediction.Current();
    net::PredictionOutput out;
    rig.prediction.OnSnapshot(rig.twin.SnapshotAt(serverTick, 58.0f), 0.1, FACING_YAW,
                              FACING_PITCH, g_world, out);
    CHECK(out.resynced);
    CHECK(rig.prediction.RenumberCount() == 1);
    CHECK(rig.prediction.PauseCount() == 0);
    // ResyncTick = newest + 1 + round(1.5 - 58) = newest - 56: 57 ticks back,
    // beyond MAX_PAUSE_TICKS. No pause: the next frame predicts tick p0 from
    // the current state, in a fresh run.
    const uint32_t p0 = newest - 56;
    CHECK(SameBits(rig.prediction.Current(), before));
    rig.builder.Latch(Live(1.0f, 0, 0));
    const net::PredictionOutput next = rig.Frame(DT);
    CHECK(next.steps.size() == 1 && next.steps[0].cmd.tick == p0);
    CHECK(next.packets.size() == 1 && next.packets[0].count == 1);
    CHECK(rig.prediction.NewestTick() == p0);
    // A snapshot already in flight with the hitch lead must not renumber again.
    rig.twin.AdvanceTo(serverTick + 1);
    net::PredictionOutput stale;
    rig.prediction.OnSnapshot(rig.twin.SnapshotAt(serverTick + 1, 58.0f), 0.1, FACING_YAW,
                              FACING_PITCH, g_world, stale);
    CHECK(!stale.resynced);
    CHECK(rig.prediction.ResyncCount() == 2);
}

void behind_server_reseeds()
{
    Rig rig;
    rig.Start(100);
    Settle(rig);
    const uint32_t newest = rig.prediction.NewestTick();
    const uint32_t serverTick = newest + 20;
    rig.twin.AdvanceTo(serverTick);
    net::PredictionOutput out;
    rig.prediction.OnSnapshot(rig.twin.SnapshotAt(serverTick, -30.0f), 0.1, FACING_YAW,
                              FACING_PITCH, g_world, out);
    CHECK(out.reconcile.needsResync);
    CHECK(out.resynced);
    const uint32_t seed = sim::InputClock::SeedTick(serverTick, 0.1, 1.5f);
    CHECK(rig.prediction.NewestTick() == seed - 1);
}

void stall_then_backlog_resyncs_once()
{
    Rig rig;
    rig.Start(100);
    Settle(rig);
    const uint32_t count = rig.prediction.ResyncCount();
    // Two seconds without a frame; the server kept ticking on repeated input.
    const uint32_t serverTick = rig.prediction.NewestTick() + 128 - 3;
    rig.twin.AdvanceTo(serverTick);
    net::PredictionOutput out;
    rig.prediction.OnSnapshot(rig.twin.SnapshotAt(serverTick, -120.0f), 0.1, FACING_YAW,
                              FACING_PITCH, g_world, out);
    CHECK(rig.prediction.ResyncCount() == count + 1);
    const uint32_t newest = rig.prediction.NewestTick();
    const net::PredictionOutput next = rig.Frame(DT);
    CHECK(next.steps.size() == 1 && next.steps[0].cmd.tick == newest + 1);
}

void reset_accepts_lower_server_tick()
{
    Rig rig;
    rig.Start(5000);
    rig.Run(5, 3, 1.5f, Live(0.0f, 0, 0));
    rig.prediction.Reset(TEAM);
    CHECK(!rig.prediction.Started());
    net::PredictionOutput out;
    rig.prediction.OnSnapshot(MakeSnapshot(10, rig.spawn, 0.0f), 0.1, FACING_YAW,
                              FACING_PITCH, g_world, out);
    CHECK(!out.reconcile.ignored);
    CHECK(rig.prediction.Started());
    CHECK(rig.prediction.NewestTick() > 10 && rig.prediction.NewestTick() < 100);
}

int CountSteps(Rig& rig, float lead, double seconds)
{
    int steps = 0;
    const int frames = static_cast<int>(seconds * 120.0);
    for (int i = 0; i < frames; ++i) {
        rig.builder.Latch(Live(0.0f, 0, 0));
        steps += static_cast<int>(rig.Frame(1.0 / 120.0).steps.size());
        const uint32_t serverTick = rig.prediction.NewestTick() - 3;
        rig.twin.AdvanceTo(serverTick);
        net::PredictionOutput out;
        rig.prediction.OnSnapshot(rig.twin.SnapshotAt(serverTick, lead), 0.1, FACING_YAW,
                                  FACING_PITCH, g_world, out);
    }
    return steps;
}

void timescale_applied()
{
    {
        Rig rig;
        rig.Start(100);
        Settle(rig);
        // lead 0 vs target 1.5 → TimeScale 1.015: 4 s → 259.84 ticks.
        const int steps = CountSteps(rig, 0.0f, 4.0);
        CHECK(steps >= 258 && steps <= 261);
    }
    {
        Rig rig;
        rig.Start(100);
        Settle(rig);
        // lead 4 vs target 1.5 → TimeScale 0.975: 4 s → 249.6 ticks.
        const int steps = CountSteps(rig, 4.0f, 4.0);
        CHECK(steps >= 248 && steps <= 251);
    }
}

} // namespace

#include <exception>

void RunAll();

int main()
{
    try {
        RunAll();
    } catch (const std::exception& e) {
        std::printf("FAIL uncaught exception: %s\n", e.what());
        ++g_fail;
    }
    if (g_fail != 0) {
        std::printf("test_net_local_prediction: %d check(s) failed\n", g_fail);
        return 1;
    }
    std::printf("test_net_local_prediction: ok\n");
    return 0;
}

void RunAll()
{
    nothing_before_first_snapshot();
    startup_seeds_and_fills_neutral();
    one_packet_per_tick_last_four();
    multi_tick_frame();
    catchup_capped_at_four();
    matching_server_no_correction();
    mismatch_replays();
    fired_step_has_shot_ray();
    forward_resync_fills_with_underrun_rule();
    resync_suppressed_until_new_tick_plus_8();
    backward_resync_holds_clock();
    hitch_renumbers();
    behind_server_reseeds();
    stall_then_backlog_resyncs_once();
    reset_accepts_lower_server_tick();
    timescale_applied();
}
