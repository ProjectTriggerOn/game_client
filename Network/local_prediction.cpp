#include "local_prediction.h"

namespace net {

namespace {
// v1's catch-up cap: a long frame steps at most this many ticks; anything
// larger is a stall, and the snapshot that follows resyncs the clock.
constexpr double MAX_FRAME_TICKS = 4.0;
}

void LocalPrediction::Reset(uint8_t team)
{
    *this = LocalPrediction();
    team_ = team;
    buffer_.Reset();
}

float LocalPrediction::Alpha() const
{
    const double alpha = accumulator_ / static_cast<double>(sim::TICK_DT);
    if (alpha <= 0.0) {
        return 0.0f;
    }
    return alpha >= 1.0 ? 1.0f : static_cast<float>(alpha);
}

const InputCmd* LocalPrediction::RecordedCommand(uint32_t tick) const
{
    const sim::PredictedTick* entry = buffer_.Find(tick);
    return entry != nullptr ? &entry->cmd : nullptr;
}

void LocalPrediction::StepAndRecord(const InputCmd& cmd, const std::vector<sim::Collider>& world,
                                    sim::StepEvents* events)
{
    previous_ = current_;
    const sim::StepEvents ev = sim::StepPlayer(current_, cmd, team_, world);
    buffer_.Record(cmd, current_);
    nextTick_ = cmd.tick + 1;
    if (events != nullptr) {
        *events = ev;
    }
}

InputPacket LocalPrediction::PacketEndingAt(uint32_t tick) const
{
    InputPacket packet{};
    uint32_t first = tick;
    while (tick - first + 1 < INPUT_REDUNDANCY && buffer_.Find(first - 1) != nullptr) {
        --first;
    }
    for (uint32_t t = first;; ++t) {
        packet.cmds[packet.count++] = buffer_.Find(t)->cmd;
        if (t == tick) {
            break;
        }
    }
    return packet;
}

void LocalPrediction::Advance(double dt, CommandBuilder& builder, uint32_t viewTick,
                              float viewFrac, const std::vector<sim::Collider>& world,
                              PredictionOutput& out)
{
    if (!started_) {
        return;
    }
    const double tickDt = static_cast<double>(sim::TICK_DT);
    if (dt > MAX_FRAME_TICKS * tickDt) {
        dt = MAX_FRAME_TICKS * tickDt;
    }
    accumulator_ += dt * clock_.TimeScale();

    while (accumulator_ >= tickDt) {
        accumulator_ -= tickDt;
        const InputCmd cmd = builder.Build(nextTick_, viewTick, viewFrac);

        PredictedStep step;
        step.cmd = cmd;
        StepAndRecord(cmd, world, &step.events);
        lastReal_ = cmd;
        hasReal_ = true;
        if (step.events.fired) {
            step.hasShot = true;
            step.shot = sim::ComputeShotRay(current_, team_);
        }
        out.steps.push_back(step);
        out.packets.push_back(PacketEndingAt(cmd.tick));
    }
}

void LocalPrediction::OnSnapshot(const Snapshot& snap, double rttSeconds, float facingYaw,
                                 float facingPitch, const std::vector<sim::Collider>& world,
                                 PredictionOutput& out)
{
    out.reconcile = buffer_.Reconcile(snap.serverTick, snap.local, team_, world, current_);
    clock_.OnSnapshot(snap.serverTick, snap.inputLead, snap.underruns, buffer_.NewestTick());

    if (out.reconcile.needsResync || clock_.NeedsResync()) {
        Resync(snap.serverTick, out.reconcile.needsResync, rttSeconds, facingYaw, facingPitch,
               world);
        out.resynced = true;
    }
}

void LocalPrediction::Resync(uint32_t serverTick, bool adopted, double rttSeconds,
                             float facingYaw, float facingPitch,
                             const std::vector<sim::Collider>& world)
{
    // After an adopt the buffer is empty and current_ is the state at serverTick.
    const uint32_t newest = buffer_.NewestTick();
    const uint32_t base = (adopted || newest == 0) ? serverTick : newest;
    const uint32_t p0 = clock_.ResyncTick(base, serverTick, rttSeconds);

    switch (sim::InputClock::ActionFor(p0, base)) {
    case sim::InputClock::ResyncAction::JUMP:
        // Fill the skipped ticks the way the server's buffer will have run them.
        for (uint32_t t = base + 1; t != p0; ++t) {
            const InputCmd fill =
                hasReal_ ? sim::UnderrunCommand(&lastReal_, t, t - lastReal_.tick, facingYaw,
                                                facingPitch)
                         : sim::UnderrunCommand(nullptr, t, 0, facingYaw, facingPitch);
            StepAndRecord(fill, world, nullptr);
        }
        nextTick_ = p0;
        previous_ = current_;
        accumulator_ = 0.0;
        clock_.OnResync(p0);
        ++jumps_;
        break;
    case sim::InputClock::ResyncAction::PAUSE:
        // The server still holds every command up to base, so wait instead of
        // re-sending those ticks: hold the clock base + 1 - p0 ticks.
        nextTick_ = base + 1;
        accumulator_ -= static_cast<double>(base + 1 - p0) * static_cast<double>(sim::TICK_DT);
        // Suppress from the first tick actually sent after the pause:
        // snapshots until then still carry the stale lead.
        clock_.OnResync(base + 1);
        ++pauses_;
        break;
    case sim::InputClock::ResyncAction::RENUMBER:
        // Too far ahead to wait (the server already dropped the commands
        // beyond its buffer): predict on from the current state, numbered p0.
        // Recording p0 restarts the buffer; lastAccepted is kept.
        nextTick_ = p0;
        previous_ = current_;
        accumulator_ = 0.0;
        clock_.OnResync(p0);
        ++renumbers_;
        break;
    }
    started_ = true;
}

} // namespace net
