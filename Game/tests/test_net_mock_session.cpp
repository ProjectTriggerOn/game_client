// net-test-sources: Network/local_prediction.cpp Network/local_transport.cpp Network/mock_bots.cpp Network/mock_host.cpp Shared/server/game_server.cpp
// Headless session: the local player's LocalPrediction against the real
// GameServer with scripted bots, run frame by frame at 120 Hz.
#include "mock_host.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>

#include "local_prediction.h"

static int g_fail = 0;
#define CHECK(c)                                                         \
    do {                                                                 \
        if (!(c)) {                                                      \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);     \
            ++g_fail;                                                    \
        }                                                                \
    } while (0)

static int g_warns = 0;
static void CountingSink(LogLevel level, const char*)
{
    if (level == LogLevel::WARN) {
        ++g_warns;
    }
}

static constexpr double FRAME_DT = 1.0 / 120.0;
static constexpr uint32_t DEAD_OR_FROZEN = NetStateFlags::IS_DEAD | NetStateFlags::IS_FROZEN;

static net::FrameInput Idle(float yaw = 0.0f)
{
    net::FrameInput in{};
    in.yaw = yaw;
    return in;
}

struct Session {
    mapio::MapData map;
    net::MockHost host;
    net::LocalPrediction pred;
    net::CommandBuilder builder;
    net::PredictionOutput out;

    bool has = false;
    Snapshot last{}; // newest accepted snapshot
    Snapshot prev{}; // the one accepted before it
    double now = 0.0;

    // Stats from the current frame.
    bool newSnapshot = false;
    bool corrected = false;
    size_t packetsSent = 0;
    sim::StepEvents events{};

    bool Start()
    {
        if (!mapio::Read("resource/maps/yard.map", map)) {
            std::printf("cannot read resource/maps/yard.map (run from the repo root)\n");
            return false;
        }
        g_warns = 0;
        host.Initialize(map, CountingSink);
        host.Join();
        pred.Reset(PlayerTeam::RED);
        builder.Reset();
        return true;
    }

    void Frame(const net::FrameInput& in)
    {
        now += FRAME_DT;
        host.Update(FRAME_DT);

        out.steps.clear();
        out.packets.clear();
        out.reconcile = {};
        out.resynced = false;
        newSnapshot = false;
        corrected = false;

        Snapshot s{};
        Snapshot newest{};
        bool got = false;
        while (host.ReceiveSnapshot(s)) {
            if (!got || TickNewer(s.serverTick, newest.serverTick)) {
                newest = s;
                got = true;
            }
        }
        if (got && (!has || TickNewer(newest.serverTick, last.serverTick))) {
            prev = has ? last : newest;
            last = newest;
            has = true;
            newSnapshot = true;
            pred.SetTeam(newest.localTeam);
            pred.OnSnapshot(newest, 0.0, in.yaw, in.pitch, host.Colliders(), out);
            corrected = out.reconcile.corrected && !out.reconcile.ignored;
        }

        builder.Latch(in);
        const uint32_t viewTick = has ? last.serverTick : 0;
        pred.Advance(FRAME_DT, builder, viewTick, 0.0f, host.Colliders(), out);
        packetsSent = out.packets.size();
        for (const InputPacket& p : out.packets) {
            host.SendInputPacket(p);
        }
        events = {};
        for (const net::PredictedStep& step : out.steps) {
            events.fired |= step.events.fired;
            events.reloadStarted |= step.events.reloadStarted;
            events.reloadFinished |= step.events.reloadFinished;
        }
    }

    // Runs frames until pred(Session) is true or the time runs out.
    bool RunUntil(double seconds, const std::function<bool()>& done,
                  const std::function<net::FrameInput()>& input = [] { return Idle(); })
    {
        const double end = now + seconds;
        while (now < end) {
            Frame(input());
            if (done()) {
                return true;
            }
        }
        return false;
    }

    void Run(double seconds, const std::function<net::FrameInput()>& input = [] { return Idle(); })
    {
        RunUntil(seconds, [] { return false; }, input);
    }

    bool Playing() const { return has && last.matchState == MatchState::PLAYING; }
    bool LocalAlive() const { return has && (last.local.flags & NetStateFlags::IS_DEAD) == 0; }
};

static void phases_flow()
{
    Session s;
    if (!s.Start()) {
        ++g_fail;
        return;
    }
    bool sawCountdown = false;
    bool countdownFrozen = true;
    bool playingUnfrozen = true;
    bool reachedPlaying = s.RunUntil(6.0, [&] {
        if (!s.newSnapshot) {
            return false;
        }
        if (s.last.matchState == MatchState::COUNTDOWN) {
            sawCountdown = true;
            countdownFrozen &= (s.last.local.flags & NetStateFlags::IS_FROZEN) != 0;
        }
        return s.last.matchState == MatchState::PLAYING;
    });
    CHECK(sawCountdown);
    CHECK(countdownFrozen);
    CHECK(reachedPlaying);
    s.RunUntil(2.0, [&] {
        if (s.newSnapshot && s.last.matchState == MatchState::PLAYING) {
            playingUnfrozen &= (s.last.local.flags & NetStateFlags::IS_FROZEN) == 0;
        }
        return false;
    });
    CHECK(playingUnfrozen);
    CHECK(s.pred.Started());
}

static net::FrameInput Scripted(double t)
{
    net::FrameInput in{};
    const int phase = static_cast<int>(t / 1.25) % 4;
    in.moveY = (phase == 0 || phase == 1) ? 1.0f : -1.0f;
    in.moveX = (phase == 1 || phase == 2) ? 1.0f : -1.0f;
    in.yaw = static_cast<float>(std::fmod(t * 0.7, 6.0) - 3.0);
    in.pitch = static_cast<float>(0.2 * std::sin(t));
    if (std::fmod(t, 1.5) < FRAME_DT) {
        in.triggered |= InputButtons::JUMP;
    }
    if (std::fmod(t, 6.0) < 2.0) {
        in.held |= InputButtons::SPRINT;
    }
    return in;
}

static void local_prediction_clean()
{
    Session s;
    if (!s.Start()) {
        ++g_fail;
        return;
    }
    int unexplained = 0;
    int corrections = 0;
    int snapshots = 0;
    s.RunUntil(
        20.0,
        [&] {
            if (s.newSnapshot) {
                ++snapshots;
            }
            if (!s.corrected || s.now < 1.0) {
                return false;
            }
            ++corrections;
            const uint32_t flags = s.last.local.flags | s.prev.local.flags;
            const bool lifeOrPhase = (flags & DEAD_OR_FROZEN) != 0 ||
                                     s.last.matchState != s.prev.matchState ||
                                     s.last.local.health != s.prev.local.health;
            const bool jumped =
                sim::LengthSq(s.last.local.position - s.prev.local.position) > 4.0f;
            if (!lifeOrPhase && !jumped) {
                ++unexplained;
                std::printf("  unexplained correction at tick %u (err %.4f)\n",
                            s.last.serverTick,
                            static_cast<double>(s.out.reconcile.positionError));
            }
            return false;
        },
        [&] { return Scripted(s.now); });
    std::printf("  clean: %d snapshots, %d corrections, %u resyncs (jump %u, pause %u, renumber %u), "
                "lead %.3f target %.2f, underruns %u, %d warns\n",
                snapshots, corrections, s.pred.ResyncCount(), s.pred.JumpCount(),
                s.pred.PauseCount(), s.pred.RenumberCount(), static_cast<double>(s.last.inputLead),
                static_cast<double>(s.pred.Clock().TargetLead()), s.last.underruns, g_warns);
    CHECK(snapshots > 19 * 64);
    CHECK(unexplained == 0);
    CHECK(g_warns == 0);
    // Zero latency, steady 120 Hz frames: the startup seed is the only resync.
    CHECK(s.pred.ResyncCount() <= 2);
}

// Waits for PLAYING with the local player alive and a full magazine.
static bool WaitReady(Session& s, double seconds)
{
    return s.RunUntil(seconds, [&] {
        const sim::PlayerSimState& c = s.pred.Current();
        return s.Playing() && s.LocalAlive() && (c.flags & NetStateFlags::IS_DEAD) == 0 &&
               c.ammo == WeaponConfig::MAG_SIZE && c.reloadTicksLeft == 0 &&
               s.last.local.ammo == WeaponConfig::MAG_SIZE;
    });
}

static void short_tap_fires_once()
{
    Session s;
    if (!s.Start()) {
        ++g_fail;
        return;
    }
    // The bots may kill the local player mid-check; retry with the next life.
    bool ok = false;
    for (int attempt = 0; attempt < 10 && !ok; ++attempt) {
        if (!WaitReady(s, 20.0)) {
            break;
        }
        const uint16_t predictedBefore = s.pred.Current().fireCounter;
        const uint16_t serverBefore = s.last.local.fireCounter;
        net::FrameInput tap = Idle();
        tap.triggered = InputButtons::FIRE; // pressed and released inside one frame
        s.Frame(tap);
        bool died = false;
        s.RunUntil(0.5, [&] {
            died |= !s.LocalAlive() || s.last.matchState != MatchState::PLAYING;
            return false;
        });
        if (died) {
            continue;
        }
        ok = true;
        CHECK(s.pred.Current().fireCounter == static_cast<uint16_t>(predictedBefore + 1));
        CHECK(s.last.local.fireCounter == static_cast<uint16_t>(serverBefore + 1));
        CHECK(s.last.local.ammo == WeaponConfig::MAG_SIZE - 1);
    }
    CHECK(ok);
}

static void reload_completes()
{
    Session s;
    if (!s.Start()) {
        ++g_fail;
        return;
    }
    bool ok = false;
    for (int attempt = 0; attempt < 10 && !ok; ++attempt) {
        if (!WaitReady(s, 20.0)) {
            break;
        }
        bool died = false;
        const auto watch = [&] {
            died |= !s.LocalAlive() || s.last.matchState != MatchState::PLAYING;
            return false;
        };
        net::FrameInput fire = Idle();
        fire.held = InputButtons::FIRE;
        s.RunUntil(0.25, watch, [&] { return fire; });
        s.RunUntil(0.25, watch); // let the server catch up with the shots
        if (died) {
            continue;
        }
        CHECK(s.pred.Current().ammo < WeaponConfig::MAG_SIZE);
        net::FrameInput reload = Idle();
        reload.triggered = InputButtons::RELOAD;
        s.Frame(reload);
        s.RunUntil(0.1, watch);
        const bool reloading = (s.pred.Current().flags & NetStateFlags::IS_RELOADING) != 0;
        s.RunUntil(static_cast<double>(WeaponConfig::RELOAD_TICKS + 16) / sim::TICK_RATE, watch);
        if (died) {
            continue;
        }
        ok = true;
        CHECK(reloading);
        CHECK(s.pred.Current().ammo == WeaponConfig::MAG_SIZE);
        CHECK(s.last.local.ammo == WeaponConfig::MAG_SIZE);
        CHECK((s.last.local.flags & NetStateFlags::IS_RELOADING) == 0);
    }
    CHECK(ok);
}

// Walks straight at the nearest living enemy until within 6 m.
static net::FrameInput Advance(const Session& s)
{
    net::FrameInput in = Idle(s.pred.Current().yaw);
    if (!s.has) {
        return in;
    }
    float best = 0.0f;
    bool found = false;
    sim::Vec3 d{};
    for (uint8_t i = 0; i < s.last.remoteCount; ++i) {
        const RemotePlayerState& r = s.last.remotes[i];
        if (r.team == s.last.localTeam || (r.flags & NetStateFlags::IS_DEAD) != 0) {
            continue;
        }
        const sim::Vec3 delta = r.position - s.last.local.position;
        const float distSq = sim::LengthSq(delta);
        if (!found || distSq < best) {
            found = true;
            best = distSq;
            d = delta;
        }
    }
    if (found) {
        in.yaw = std::atan2(d.x, d.z);
        in.moveY = best > 36.0f ? 1.0f : 0.0f;
    }
    return in;
}

static void death_and_respawn()
{
    Session s;
    if (!s.Start()) {
        ++g_fail;
        return;
    }
    // Walk into the fight and let the bots shoot the local player.
    uint32_t deathTick = 0;
    bool died = s.RunUntil(
        65.0,
        [&] {
            if (s.newSnapshot && s.last.matchState == MatchState::PLAYING &&
                (s.last.local.flags & NetStateFlags::IS_DEAD) != 0) {
                deathTick = s.last.serverTick;
                return true;
            }
            return false;
        },
        [&] { return Advance(s); });
    CHECK(died);
    if (!died) {
        return;
    }
    CHECK(s.last.local.health == 0);
    bool alwaysPlaying = true;
    size_t packetsWhileDead = 0;
    bool respawned = s.RunUntil(10.0, [&] {
        if ((s.last.local.flags & NetStateFlags::IS_DEAD) != 0) {
            packetsWhileDead += s.packetsSent;
        }
        alwaysPlaying &= s.last.matchState == MatchState::PLAYING;
        return s.newSnapshot && (s.last.local.flags & NetStateFlags::IS_DEAD) == 0;
    });
    CHECK(respawned);
    CHECK(s.last.local.health == MatchConfig::MAX_HEALTH);
    CHECK(packetsWhileDead > 0);
    if (alwaysPlaying) {
        CHECK(s.last.serverTick - deathTick == MatchConfig::RESPAWN_TICKS);
    } else {
        CHECK(s.last.serverTick - deathTick >= MatchConfig::RESPAWN_TICKS);
    }
    s.Run(0.5);
    CHECK((s.pred.Current().flags & NetStateFlags::IS_DEAD) == 0);
}

static void trade_and_kills_register()
{
    Session s;
    if (!s.Start()) {
        ++g_fail;
        return;
    }
    uint32_t firstSeq = 0;
    bool killed = s.RunUntil(65.0, [&] { return s.has && s.last.latestKillSeq > 0; });
    CHECK(killed);
    if (!killed) {
        return;
    }
    firstSeq = s.last.latestKillSeq;
    const KillFeedEntry& entry = s.last.recentKills[(firstSeq - 1) % KILL_FEED_SIZE];
    CHECK(entry.killerId != entry.victimId);
    CHECK(entry.killerTeam != entry.victimTeam);
    const bool more = s.RunUntil(30.0, [&] {
        return s.last.latestKillSeq > firstSeq || s.last.matchState != MatchState::PLAYING;
    });
    CHECK(more && s.last.latestKillSeq > firstSeq);
}

static void rematch()
{
    Session s;
    if (!s.Start()) {
        ++g_fail;
        return;
    }
    const bool ended = s.RunUntil(80.0, [&] { return s.has && s.last.matchState == MatchState::ENDED; });
    CHECK(ended);
    if (!ended) {
        return;
    }
    s.host.Leave();
    s.Run(0.5);
    s.host.Join();
    s.pred.Reset(PlayerTeam::RED);
    s.builder.Reset();
    s.has = false;
    const bool playing = s.RunUntil(8.0, [&] { return s.Playing(); });
    CHECK(playing);
    CHECK(s.last.redScore == 0);
    CHECK(s.last.blueScore == 0);
    CHECK(s.last.localKills == 0);
    CHECK(s.last.localDeaths == 0);
    CHECK(s.last.latestKillSeq == 0);
}

int main()
{
    struct Test {
        const char* name;
        void (*fn)();
    };
    const Test tests[] = {
        {"phases_flow", phases_flow},
        {"local_prediction_clean", local_prediction_clean},
        {"short_tap_fires_once", short_tap_fires_once},
        {"reload_completes", reload_completes},
        {"death_and_respawn", death_and_respawn},
        {"trade_and_kills_register", trade_and_kills_register},
        {"rematch", rematch},
    };
    for (const Test& t : tests) {
        std::printf("- %s\n", t.name);
        t.fn();
    }
    if (g_fail != 0) {
        std::printf("test_net_mock_session: %d check(s) failed\n", g_fail);
        return 1;
    }
    std::printf("test_net_mock_session: ok\n");
    return 0;
}
