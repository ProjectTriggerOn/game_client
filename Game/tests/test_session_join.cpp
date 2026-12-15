//=============================================================================
// test_session_join.cpp
//
// The client's side of the protocol v2 connect/join split, against a real
// game_server. A TriggerOn process opens its ENet host once and keeps it for
// its whole life, but the person at the keyboard is on the title screen for
// most of that time. Opening the host must therefore say nothing to the server
// about whether anyone is playing:
//
//   Initialize()        create the host. No peer, no server contact.
//   BeginJoinSession()  connect (ENet connect data = PROTOCOL_VERSION), verify
//                       the map, send JOIN_REQUEST, and settle once the server
//                       answers with a snapshot.
//   LeaveSession()      drop out of the room again (title screen, match over).
//
// Needs a real game_server to talk to - this is the half of the protocol the
// server suite cannot check by itself.
//
//   game_server --port=7905 --map=yard.map        (on the server host)
//
// Build (VS developer prompt, from the repository root):
//   cl /nologo /std:c++17 /EHsc /W4 /DNOMINMAX /I . /I Shared /I Network /I Core ^
//      /I ThirdParty\enet\include ^
//      Game\tests\test_session_join.cpp Network\enet_client_network.cpp ^
//      Core\system_timer.cpp ThirdParty\enet\lib\enet.lib ws2_32.lib winmm.lib ^
//      /Fe:_test_session_join.exe
//   _test_session_join.exe --host <server-ip> --port 7905
//   _test_session_join.exe --host <server-ip> --port 7905 --version 1
//
// --version N (N != PROTOCOL_VERSION) runs only the handshake check: a raw ENet
// connect carrying N must be refused with DISCONNECT(VERSION_MISMATCH) within
// 2 s. The full run uses ENetClientNetwork, which always sends PROTOCOL_VERSION.
//=============================================================================

#include <WinSock2.h>
#include <enet/enet.h>

#include "enet_client_network.h"
#include "protocol.h"
#include "system_timer.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <chrono>
#include <thread>
#include <string>

using Clock = std::chrono::steady_clock;

static int g_Failures = 0;

static bool Check(const char* what, bool ok)
{
    std::printf("   %-4s %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) g_Failures++;
    return ok;
}

// Pump the network for `seconds`, as the frame loop does, optionally stopping
// early once `done` reports true. Returns the seconds actually spent.
template <typename F>
static double Pump(ENetClientNetwork& net, double seconds, F done)
{
    const auto t0 = Clock::now();
    for (;;)
    {
        const double el = std::chrono::duration<double>(Clock::now() - t0).count();
        if (el >= seconds || done()) return el;
        net.PollEvents();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
}

static void PumpFor(ENetClientNetwork& net, double seconds)
{
    Pump(net, seconds, [] { return false; });
}

// Drain and count, the way Game_Update does once per frame.
static size_t DrainSnapshots(ENetClientNetwork& net)
{
    Snapshot s;
    double recvTime = 0.0;
    size_t n = 0;
    while (net.ReceiveSnapshot(s, recvTime)) n++;
    return n;
}

//-----------------------------------------------------------------------------
// Raw ENet connect carrying `version` as the connect data. Returns true if the
// server disconnects us with VERSION_MISMATCH within `seconds`.
//-----------------------------------------------------------------------------
static bool RefusedForVersion(const std::string& host, uint16_t port, uint32_t version,
                              double seconds, uint32_t& outReason, double& outSecs)
{
    outReason = 0xFFFFFFFFu;
    outSecs = 0.0;
    ENetHost* client = enet_host_create(nullptr, 1, 2, 0, 0);
    if (!client) return false;

    ENetAddress addr{};
    enet_address_set_host(&addr, host.c_str());
    addr.port = port;
    ENetPeer* peer = enet_host_connect(client, &addr, 2, version);
    bool refused = false;
    const auto t0 = Clock::now();
    while (peer)
    {
        outSecs = std::chrono::duration<double>(Clock::now() - t0).count();
        if (outSecs >= seconds) break;
        ENetEvent ev;
        if (enet_host_service(client, &ev, 10) > 0)
        {
            if (ev.type == ENET_EVENT_TYPE_DISCONNECT)
            {
                outReason = ev.data;
                refused = (ev.data == DisconnectReason::VERSION_MISMATCH);
                peer = nullptr;
            }
            else if (ev.type == ENET_EVENT_TYPE_RECEIVE)
            {
                enet_packet_destroy(ev.packet);
            }
        }
    }
    if (peer) enet_peer_reset(peer);
    enet_host_destroy(client);
    return refused;
}

//=============================================================================
int main(int argc, char** argv)
{
    std::string host = "127.0.0.1";
    uint16_t port = 7905;
    uint32_t version = PROTOCOL_VERSION;
    for (int i = 1; i < argc; i++)
    {
        if (!std::strcmp(argv[i], "--host") && i + 1 < argc) host = argv[++i];
        else if (!std::strcmp(argv[i], "--port") && i + 1 < argc)
            port = static_cast<uint16_t>(std::atoi(argv[++i]));
        else if (!std::strcmp(argv[i], "--version") && i + 1 < argc)
            version = static_cast<uint32_t>(std::atoi(argv[++i]));
    }

    SystemTimer_Initialize();

    //-------------------------------------------------------------------------
    if (version != PROTOCOL_VERSION)
    {
        std::printf("=== test_session_join --version %u (server %s:%u, client protocol v%u) ===\n",
                    version, host.c_str(), port, PROTOCOL_VERSION);
        if (enet_initialize() != 0) { std::printf("enet_initialize failed\n"); return 1; }
        uint32_t reason = 0;
        double secs = 0.0;
        const bool refused = RefusedForVersion(host, port, version, 2.0, reason, secs);
        enet_deinitialize();
        std::printf("        disconnect reason %u after %.0f ms\n", reason, secs * 1000.0);
        Check("a wrong protocol version is refused with VERSION_MISMATCH within 2 s", refused);
        std::printf("\n=== test_session_join: %s ===\n", g_Failures == 0 ? "PASS" : "FAIL");
        return g_Failures == 0 ? 0 : 1;
    }

    std::printf("=== test_session_join (server %s:%u, protocol v%u) ===\n",
                host.c_str(), port, PROTOCOL_VERSION);

    ENetClientNetwork net;
    net.SetServerAddress(host.c_str(), port);

    //-------------------------------------------------------------------------
    std::printf("\n-- [1/6] Initialize() opens no session\n");
    // Booting the process must not put anyone in a match.
    const auto tBoot = Clock::now();
    net.Initialize();
    const double bootSecs = std::chrono::duration<double>(Clock::now() - tBoot).count();

    Check("Initialize() is not connected to a server", !net.IsConnected());
    Check("Initialize() does not block on a handshake (< 1s)", bootSecs < 1.0);
    std::printf("        Initialize() took %.0f ms\n", bootSecs * 1000.0);

    PumpFor(net, 1.0);
    Check("still no session after a second of pumping", !net.IsConnected());
    Check("and no snapshots arrived", net.GetSnapshotQueueSize() == 0);

    //-------------------------------------------------------------------------
    std::printf("\n-- [2/6] BeginJoinSession() joins the match room\n");
    net.BeginJoinSession();
    Check("the join does not block the caller", !net.IsJoinSettled());

    const double settleSecs = Pump(net, 8.0, [&] { return net.IsJoinSettled(); });
    Check("the join settles", net.IsJoinSettled());
    Check("...connected", net.IsConnected());
    Check("...and was not refused", net.LastDisconnectReason() == DisconnectReason::NONE);
    std::printf("        settled after %.0f ms\n", settleSecs * 1000.0);

    // Settling means the server has ACCEPTED us, not merely that a UDP peer
    // exists: it answers a join with snapshots.
    Check("a snapshot was waiting the moment the join settled",
          net.GetSnapshotQueueSize() > 0);

    //-------------------------------------------------------------------------
    std::printf("\n-- [3/6] a joined client receives the world at 64 Hz\n");
    DrainSnapshots(net);
    PumpFor(net, 1.0);
    size_t perSecond = 0;
    bool stamped = true;
    {
        Snapshot s;
        double recvTime = 0.0, prevRecv = 0.0;
        while (net.ReceiveSnapshot(s, recvTime))
        {
            if (recvTime <= 0.0 || recvTime < prevRecv) stamped = false;
            prevRecv = recvTime;
            perSecond++;
        }
    }
    Check("snapshots stream at roughly the 64 Hz tick rate",
          perSecond >= 50 && perSecond <= 72);
    Check("every snapshot carries a non-decreasing receive time", stamped);
    std::printf("        %zu snapshots in 1.0s\n", perSecond);

    //-------------------------------------------------------------------------
    std::printf("\n-- [4/6] the server runs our InputPackets\n");
    // One command per packet (count = 1), stamped two ticks past the newest
    // snapshot so it arrives ahead of the tick it is for. Walking forward must
    // move the player the server simulates.
    {
        bool haveFirst = false;
        Snapshot first{}, last{};
        uint32_t sent = 0;
        const auto t0 = Clock::now();
        while (std::chrono::duration<double>(Clock::now() - t0).count() < 2.0)
        {
            net.PollEvents();
            Snapshot s;
            double recvTime = 0.0;
            bool got = false;
            while (net.ReceiveSnapshot(s, recvTime))
            {
                if (!haveFirst) { first = s; haveFirst = true; }
                last = s;
                got = true;
            }
            if (got)
            {
                InputPacket p{};
                p.count = 1;
                p.cmds[0].tick = last.serverTick + 2;
                p.cmds[0].moveY = 1.0f;
                p.cmds[0].yaw = first.local.yaw;
                net.SendInputPacket(p);
                sent++;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        const float dx = last.local.position.x - first.local.position.x;
        const float dz = last.local.position.z - first.local.position.z;
        const float moved = std::sqrt(dx * dx + dz * dz);
        std::printf("        %u packets sent, moved %.2f m, lead %.2f, underruns %u, state %u\n",
                    sent, moved, last.inputLead, static_cast<unsigned>(last.underruns),
                    static_cast<unsigned>(last.matchState));
        Check("InputPackets were sent", sent > 60);
        Check("the server moved the player along our commands (> 0.5 m in 2 s)", moved > 0.5f);
        Check("the server measured a sane input lead (-1..4 ticks)",
              last.inputLead > -1.0f && last.inputLead < 4.0f);
    }

    //-------------------------------------------------------------------------
    std::printf("\n-- [5/6] the snapshot queue is bounded\n");
    // Nothing drains while the client is not in the game scene; the queue must
    // not grow without limit, and the whole backlog must never be replayed.
    PumpFor(net, 3.0);
    const size_t queued = net.GetSnapshotQueueSize();
    Check("an undrained queue stays bounded",
          queued <= ENetClientNetwork::MAX_QUEUED_SNAPSHOTS);
    std::printf("        %zu queued after 3s undrained (cap %zu)\n",
                queued, ENetClientNetwork::MAX_QUEUED_SNAPSHOTS);

    // Dropping the OLDEST is what makes the cap safe: the newest snapshot is
    // the one that matters.
    DrainSnapshots(net);
    PumpFor(net, 0.5);
    {
        Snapshot newest{};
        double recvTime = 0.0;
        uint32_t firstTick = 0, lastTick = 0;
        bool got = false;
        while (net.ReceiveSnapshot(newest, recvTime))
        {
            if (!got) { firstTick = newest.serverTick; got = true; }
            lastTick = newest.serverTick;
        }
        Check("the queue hands back snapshots in tick order",
              got && !TickNewer(firstTick, lastTick));
    }

    //-------------------------------------------------------------------------
    std::printf("\n-- [6/6] LeaveSession() gives the slot back\n");
    net.LeaveSession();
    PumpFor(net, 1.0);
    Check("no longer connected", !net.IsConnected());
    Check("queued snapshots from the old session are dropped",
          net.GetSnapshotQueueSize() == 0);
    PumpFor(net, 1.0);
    Check("and no new ones arrive", net.GetSnapshotQueueSize() == 0);

    net.Finalize();

    std::printf("\n=== test_session_join: %s (%d failure%s) ===\n",
                g_Failures == 0 ? "PASS" : "FAIL",
                g_Failures, g_Failures == 1 ? "" : "s");
    return g_Failures == 0 ? 0 : 1;
}
