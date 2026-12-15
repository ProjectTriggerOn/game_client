//=============================================================================
// mock_network.cpp
//=============================================================================

#include "mock_network.h"

#include "debug_log.h"
#include "map.h"
#include "system_timer.h"

namespace {

void ServerLog(LogLevel level, const char* line)
{
    DebugLog_Printf("server", "%s%s", level == LogLevel::WARN ? "WARN: " : "", line);
}

} // namespace

void MockNetwork::Initialize()
{
    m_Host.Initialize(Map_GetLoadedData(), ServerLog);
    m_FrameTime = SystemTimer_GetTime();
}

void MockNetwork::Finalize()
{
    if (m_Host.Joined())
    {
        m_Host.Leave();
    }
}

void MockNetwork::Update(double dt)
{
    m_FrameTime = SystemTimer_GetTime();
    m_Host.Update(dt);
}

void MockNetwork::SendInputPacket(const InputPacket& packet)
{
    m_Host.SendInputPacket(packet);
}

bool MockNetwork::ReceiveSnapshot(Snapshot& outSnapshot, double& outRecvTime)
{
    if (!m_Host.ReceiveSnapshot(outSnapshot))
    {
        return false;
    }
    outRecvTime = m_FrameTime;
    return true;
}

void MockNetwork::LeaveSession()
{
    if (m_Host.Joined())
    {
        m_Host.Leave();
    }
}

void MockNetwork::BeginJoinSession()
{
    // A new session is a fresh slot: leave first so the server rearms it.
    LeaveSession();
    m_Host.Join();
}
