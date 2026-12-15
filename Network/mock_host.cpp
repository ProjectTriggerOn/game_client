#include "mock_host.h"

namespace net {

void MockHost::Initialize(const mapio::MapData& map, LogFn sink)
{
    SetLogSink(sink);
    transport_ = LocalTransport{};
    colliders_ = sim::CollidersFromMap(map);
    server_.Initialize(&transport_, map);
    bots_.Initialize(&transport_, &colliders_, LOCAL_ID + 1, BOT_COUNT);
    accumulator_ = 0.0;
    joined_ = false;
}

void MockHost::Update(double dt)
{
    const double tickDt = static_cast<double>(sim::TICK_DT);
    accumulator_ += dt;
    uint32_t ticks = 0;
    while (accumulator_ >= tickDt && ticks < MAX_TICKS_PER_UPDATE) {
        accumulator_ -= tickDt;
        bots_.BeforeTick(server_.CurrentTick() + 1);
        server_.RunTick();
        bots_.AfterTick();
        ++ticks;
    }
    if (accumulator_ >= tickDt) {
        accumulator_ = 0.0; // a long stall is skipped, not replayed
    }
}

void MockHost::Join()
{
    transport_.Connect(LOCAL_ID);
    transport_.Join(LOCAL_ID);
    joined_ = true;
}

void MockHost::Leave()
{
    transport_.Disconnect(LOCAL_ID);
    joined_ = false;
}

void MockHost::SendInputPacket(const InputPacket& packet)
{
    if (joined_) {
        transport_.SendInput(LOCAL_ID, packet);
    }
}

bool MockHost::ReceiveSnapshot(Snapshot& out)
{
    MapInfo info{};
    while (transport_.PopMapInfo(LOCAL_ID, info)) {
    }
    return transport_.PopSnapshot(LOCAL_ID, out);
}

} // namespace net
