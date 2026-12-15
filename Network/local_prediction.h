#pragma once
// Client-side prediction of the local player at the server's 64 Hz: one command
// per tick, stepped with the shared sim, recorded for replay and sent with the
// previous three for redundancy. Snapshots reconcile the prediction and steer
// the tick clock; a resync jumps the clock instead of catching up.

#include <cstdint>
#include <vector>

#include "command_builder.h"
#include "input_clock.h"
#include "prediction.h"
#include "protocol.h"
#include "sim_collision.h"
#include "sim_player.h"

namespace net {

struct PredictedStep {
    InputCmd cmd;
    sim::StepEvents events;
    bool hasShot = false;
    sim::ShotRay shot{};
};

// Advance and OnSnapshot append to it; the caller clears it each frame.
struct PredictionOutput {
    std::vector<PredictedStep> steps;
    std::vector<InputPacket> packets;
    sim::ReconcileResult reconcile{};
    bool resynced = false;
};

class LocalPrediction {
public:
    // New session: the server may have restarted its tick numbering.
    void Reset(uint8_t team);
    void SetTeam(uint8_t team) { team_ = team; }
    bool Started() const { return started_; }

    // Once per frame. Steps every tick that is due and builds its command.
    void Advance(double dt, CommandBuilder& builder, uint32_t viewTick, float viewFrac,
                 const std::vector<sim::Collider>& world, PredictionOutput& out);

    // Once per frame, with the newest snapshot accepted that frame. The facing
    // fills neutral commands before the first real one.
    void OnSnapshot(const Snapshot& snap, double rttSeconds, float facingYaw,
                    float facingPitch, const std::vector<sim::Collider>& world,
                    PredictionOutput& out);

    const sim::PlayerSimState& Current() const { return current_; }
    // The state one tick before Current(), for render interpolation.
    const sim::PlayerSimState& Previous() const { return previous_; }
    // Fraction of the next tick already elapsed, in [0, 1).
    float Alpha() const;
    uint32_t NewestTick() const { return buffer_.NewestTick(); }
    const InputCmd* RecordedCommand(uint32_t tick) const;
    const sim::InputClock& Clock() const { return clock_; }
    // Resyncs by InputClock::ActionFor path; ResyncCount is their sum.
    uint32_t ResyncCount() const { return jumps_ + pauses_ + renumbers_; }
    uint32_t JumpCount() const { return jumps_; }
    uint32_t PauseCount() const { return pauses_; }
    uint32_t RenumberCount() const { return renumbers_; }

private:
    void Resync(uint32_t serverTick, bool adopted, double rttSeconds, float facingYaw,
                float facingPitch, const std::vector<sim::Collider>& world);
    void StepAndRecord(const InputCmd& cmd, const std::vector<sim::Collider>& world,
                       sim::StepEvents* events);
    InputPacket PacketEndingAt(uint32_t tick) const;

    sim::PredictionBuffer buffer_;
    sim::InputClock clock_;
    sim::PlayerSimState current_{};
    sim::PlayerSimState previous_{};
    double accumulator_ = 0.0;
    uint8_t team_ = 0;
    bool started_ = false;
    bool hasReal_ = false;
    InputCmd lastReal_{};
    // The tick the next Advance step predicts. Normally NewestTick() + 1; a
    // RENUMBER moves it back, and the buffer restarts when it is recorded.
    uint32_t nextTick_ = 0;
    uint32_t jumps_ = 0;
    uint32_t pauses_ = 0;
    uint32_t renumbers_ = 0;
};

} // namespace net
