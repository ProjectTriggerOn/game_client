// WinSock2.h must come before Windows.h to avoid winsock.h conflict
#include <WinSock2.h>
#include <enet/enet.h>
#include <enet/time.h>   // ENET_TIME_GREATER_EQUAL (not pulled in by enet.h)
#include "enet_client_network.h"
#include "net_packet.h"
#include <cstring>
#include <cstdio>
#include <queue>

namespace {
// Budget for the whole join handshake (transport, map check, first snapshot)
// before giving up and carrying on disconnected.
constexpr uint32_t JOIN_TIMEOUT_MS = 5000;
} // namespace

ENetClientNetwork::ENetClientNetwork()
    : m_pClient(nullptr)
    , m_pServerPeer(nullptr)
    , m_ServerHost("127.0.0.1")
    , m_ServerPort(7777)
    , m_IsConnected(false)
    , m_TotalInputsSent(0)
    , m_TotalSnapshotsReceived(0)
{
}

ENetClientNetwork::~ENetClientNetwork()
{
    Finalize();
}

void ENetClientNetwork::SetServerAddress(const char* host, uint16_t port)
{
    m_ServerHost = host;
    m_ServerPort = port;
}

// Brings up the ENet host but does NOT connect: the process boots to the title
// menu, and a connected client counts toward the match. See BeginJoinSession.
void ENetClientNetwork::Initialize()
{
    if (enet_initialize() != 0)
    {
        return;
    }

    // 1 outgoing peer, 2 channels
    m_pClient = enet_host_create(nullptr, 1, 2, 0, 0);
    if (!m_pClient)
    {
        enet_deinitialize();
        return;
    }

    m_TotalInputsSent = 0;
    m_TotalSnapshotsReceived = 0;
}

void ENetClientNetwork::Finalize()
{
    if (m_pServerPeer && m_IsConnected)
    {
        enet_peer_disconnect(m_pServerPeer, 0);

        // Wait up to 3 seconds for graceful disconnect
        ENetEvent event;
        bool disconnected = false;
        while (enet_host_service(m_pClient, &event, 3000) > 0)
        {
            if (event.type == ENET_EVENT_TYPE_DISCONNECT)
            {
                disconnected = true;
                break;
            }
            if (event.type == ENET_EVENT_TYPE_RECEIVE)
            {
                enet_packet_destroy(event.packet);
            }
        }

        if (!disconnected && m_pServerPeer)
        {
            enet_peer_reset(m_pServerPeer);
        }
    }

    m_pServerPeer = nullptr;
    m_IsConnected = false;
    m_JoinPhase = JoinPhase::Idle;

    if (m_pClient)
    {
        enet_host_destroy(m_pClient);
        m_pClient = nullptr;
    }

    enet_deinitialize();
}

// Pumps ENet; must run every frame.
void ENetClientNetwork::PollEvents()
{
    if (!m_pClient) return;

    ENetEvent event;
    while (enet_host_service(m_pClient, &event, 0) > 0)
    {
        switch (event.type)
        {
        case ENET_EVENT_TYPE_CONNECT:
            m_IsConnected = true;
            // A peer, not a seat: the server holds us as a spectator until the
            // map check passes and we send JOIN_REQUEST.
            if (m_JoinPhase == JoinPhase::Connecting)
                m_JoinPhase = JoinPhase::VerifyingMap;
            break;

        case ENET_EVENT_TYPE_DISCONNECT:
            m_IsConnected = false;
            m_pServerPeer = nullptr;
            // Also how a timed-out connect attempt and a checksum mismatch
            // come back, so a failed join settles here, not at the deadline.
            m_JoinPhase = JoinPhase::Idle;
            break;

        case ENET_EVENT_TYPE_RECEIVE:
        {
            if (event.packet->dataLength >= 1)
            {
                PacketType type = static_cast<PacketType>(event.packet->data[0]);

                if (type == PacketType::SNAPSHOT &&
                    event.packet->dataLength == 1 + sizeof(Snapshot))
                {
                    Snapshot snap;
                    std::memcpy(&snap, event.packet->data + 1, sizeof(Snapshot));

                    // The server only broadcasts to joined players, so the
                    // first snapshot is the answer to JOIN_REQUEST.
                    if (m_JoinPhase == JoinPhase::AwaitingWorld)
                        m_JoinPhase = JoinPhase::Idle;

                    std::lock_guard<std::mutex> lock(m_SnapshotMutex);
                    // Drop the oldest when full: each snapshot is a whole
                    // world state, so only history is lost.
                    while (m_SnapshotQueue.size() >= MAX_QUEUED_SNAPSHOTS)
                        m_SnapshotQueue.pop();
                    m_SnapshotQueue.push(snap);
                    m_TotalSnapshotsReceived++;
                }
                else if (type == PacketType::MAP_INFO &&
                         event.packet->dataLength == 1 + sizeof(MapInfo))
                {
                    MapInfo info;
                    std::memcpy(&info, event.packet->data + 1, sizeof(MapInfo));
                    // The wire name is fixed-size and may not be NUL-terminated.
                    char mapName[sizeof(info.name) + 1] = {};
                    std::memcpy(mapName, info.name, sizeof(info.name));
                    if (m_ExpectedMapChecksum != 0 && info.checksum != m_ExpectedMapChecksum)
                    {
                        // Leave before joining, so a wrong-map client never
                        // takes a room slot or counts toward MIN_PLAYERS.
                        printf("[MAP] ERROR: checksum mismatch! server '%s' cksum=%08x local=%08x - disconnecting.\n",
                               mapName, info.checksum, m_ExpectedMapChecksum);
                        enet_peer_disconnect(event.peer, 0);
                    }
                    else
                    {
                        printf("[MAP] verified map '%s' cksum=%08x\n", mapName, info.checksum);
                        if (m_JoinPhase == JoinPhase::VerifyingMap)
                            SendJoinRequest();
                    }
                }
            }
            enet_packet_destroy(event.packet);
            break;
        }

        default:
            break;
        }
    }

    // Give up on a handshake stalled at any phase (no CONNECT, no MAP_INFO, or no
    // first snapshot) so the curtain lifts on a disconnected client; PLAY retries.
    if (m_JoinPhase != JoinPhase::Idle &&
        ENET_TIME_GREATER_EQUAL(enet_time_get(), m_JoinDeadlineMs))
    {
        if (m_pServerPeer)
        {
            enet_peer_reset(m_pServerPeer);
            m_pServerPeer = nullptr;
        }
        m_IsConnected = false;
        m_JoinPhase = JoinPhase::Idle;
        printf("[NET] join handshake timed out after %ums\n", JOIN_TIMEOUT_MS);
    }
}

// "Put me in the match" (see PacketType::JOIN_REQUEST). Reliable: a dropped
// join would leave the player in an empty world, never spawned.
void ENetClientNetwork::SendJoinRequest()
{
    if (!m_pServerPeer) return;

    uint8_t type = static_cast<uint8_t>(PacketType::JOIN_REQUEST);
    ENetPacket* packet = enet_packet_create(&type, 1, ENET_PACKET_FLAG_RELIABLE);
    if (!packet) return;

    enet_peer_send(m_pServerPeer, 0, packet);
    m_JoinPhase = JoinPhase::AwaitingWorld;
}

// Non-blocking, unlike Finalize's 3 s graceful disconnect: the frame loop must
// keep running mid-session. The host is kept alive for the next join.
void ENetClientNetwork::LeaveSession()
{
    if (!m_pClient) return;   // never initialized (mock mode keeps the no-op)

    if (m_pServerPeer)
    {
        // Frees the peer slot without waiting for an ack. The notice is one
        // unacknowledged packet; if it is lost, the server keeps a ghost player
        // until its peer timeout.
        enet_peer_disconnect_now(m_pServerPeer, 0);
        m_pServerPeer = nullptr;
    }
    m_IsConnected = false;
    m_JoinPhase = JoinPhase::Idle;

    // Leftover snapshots carry the old playerId and the ENDED match; the game
    // would read them as the next session.
    {
        std::lock_guard<std::mutex> lock(m_SnapshotMutex);
        std::queue<Snapshot> empty;
        m_SnapshotQueue.swap(empty);
    }
}

// Every way into the world (PLAY, NEXT MATCH) runs through here. Only kicks off
// the handshake; PollEvents drives it and IsJoinSettled reports when it is over.
// The host is reused: LeaveSession runs first and frees its one outgoing peer
// slot, so a rejoin never leaves a second peer behind.
void ENetClientNetwork::BeginJoinSession()
{
    if (!m_pClient) return;   // never initialized (mock mode keeps the no-op)

    LeaveSession();

    ENetAddress address;
    enet_address_set_host(&address, m_ServerHost.c_str());
    address.port = m_ServerPort;

    m_pServerPeer = enet_host_connect(m_pClient, &address, 2, 0);
    m_JoinPhase = (m_pServerPeer != nullptr) ? JoinPhase::Connecting : JoinPhase::Idle;
    m_JoinDeadlineMs = enet_time_get() + JOIN_TIMEOUT_MS;

    m_TotalInputsSent = 0;
    m_TotalSnapshotsReceived = 0;
}

void ENetClientNetwork::SendInputCmd(const InputCmd& cmd)
{
    if (!m_pServerPeer || !m_IsConnected) return;

    uint8_t buffer[1 + sizeof(InputCmd)];
    buffer[0] = static_cast<uint8_t>(PacketType::INPUT_CMD);
    std::memcpy(buffer + 1, &cmd, sizeof(InputCmd));

    ENetPacket* packet = enet_packet_create(
        buffer,
        sizeof(buffer),
        ENET_PACKET_FLAG_UNSEQUENCED
    );
    if (!packet) return;

    enet_peer_send(m_pServerPeer, 0, packet);
    m_TotalInputsSent++;
}

bool ENetClientNetwork::ReceiveSnapshot(Snapshot& outSnapshot)
{
    std::lock_guard<std::mutex> lock(m_SnapshotMutex);
    if (m_SnapshotQueue.empty()) return false;

    outSnapshot = m_SnapshotQueue.front();
    m_SnapshotQueue.pop();
    return true;
}

size_t ENetClientNetwork::GetSnapshotQueueSize() const
{
    std::lock_guard<std::mutex> lock(m_SnapshotMutex);
    return m_SnapshotQueue.size();
}

uint32_t ENetClientNetwork::GetRTT() const
{
    if (m_pServerPeer && m_IsConnected)
        return m_pServerPeer->roundTripTime;
    return 0;
}

uint32_t ENetClientNetwork::GetPacketLoss() const
{
    if (m_pServerPeer && m_IsConnected)
        return m_pServerPeer->packetLoss;  // ENet: fixed-point, /65536 for fraction
    return 0;
}

#if defined(_DEBUG)
void ENetClientNetwork::SetFloodDebug(bool active, int ratePerSec, int mode)
{
    m_FloodActive = active;
    m_FloodRatePerSec = (ratePerSec < 0) ? 0 : ratePerSec;
    m_FloodMode = (mode >= 0 && mode <= 2) ? static_cast<FloodMode>(mode) : FloodMode::Valid;
    if (!active)
    {
        m_FloodSendAccumulator = 0.0;
        m_FloodSendRate = 0.0;
    }
}

void ENetClientNetwork::DriveFloodDebug(double deltaTime)
{
    // ~1 s readout window: actual send rate and this client's snapshot interval.
    m_FloodStatTimer += deltaTime;
    if (m_FloodStatTimer >= 1.0)
    {
        m_FloodSendRate = m_FloodSentThisWindow / m_FloodStatTimer;
        uint32_t snaps = m_TotalSnapshotsReceived - m_FloodSnapAtWindowStart;
        m_FloodSnapIntervalMs = (snaps > 0) ? (m_FloodStatTimer * 1000.0 / snaps) : 0.0;
        m_FloodStatTimer = 0.0;
        m_FloodSentThisWindow = 0;
        m_FloodSnapAtWindowStart = m_TotalSnapshotsReceived;
    }

    if (!m_FloodActive || !m_pServerPeer || !m_IsConnected) return;

    // Capped per frame so one long frame can't emit a giant burst.
    m_FloodSendAccumulator += deltaTime * m_FloodRatePerSec;
    int toSend = static_cast<int>(m_FloodSendAccumulator);
    m_FloodSendAccumulator -= toSend;
    const int MAX_PER_FRAME = 8192;
    if (toSend > MAX_PER_FRAME) { toSend = MAX_PER_FRAME; m_FloodSendAccumulator = 0.0; }

    for (int i = 0; i < toSend; ++i)
    {
        ENetPacket* packet = nullptr;
        switch (m_FloodMode)
        {
        case FloodMode::Valid:
        {
            // A valid zeroed INPUT_CMD (passes the server's NaN gate and reaches
            // its input queue), unsequenced like the real client, to exercise
            // the server's token bucket.
            uint8_t buf[1 + sizeof(InputCmd)];
            buf[0] = static_cast<uint8_t>(PacketType::INPUT_CMD);
            InputCmd cmd{};
            std::memcpy(buf + 1, &cmd, sizeof(InputCmd));
            packet = enet_packet_create(buf, sizeof(buf), ENET_PACKET_FLAG_UNSEQUENCED);
            break;
        }
        case FloodMode::Junk:
        {
            // Wrong length and unknown type: the server's junk-packet path.
            uint8_t buf[5] = { 0xEE, 1, 2, 3, 4 };
            packet = enet_packet_create(buf, sizeof(buf), ENET_PACKET_FLAG_UNSEQUENCED);
            break;
        }
        case FloodMode::Oversized:
        {
            // >1024 bytes, unreliable (sequenced) so ENet fragments it: exercises
            // the server's maximumPacketSize reassembly cap without a reliable
            // retransmit backlog. Use a modest rate for this mode.
            uint8_t buf[1500];
            std::memset(buf, 0xAB, sizeof(buf));
            buf[0] = static_cast<uint8_t>(PacketType::INPUT_CMD);
            packet = enet_packet_create(buf, sizeof(buf), 0);
            break;
        }
        }
        if (packet)
        {
            enet_peer_send(m_pServerPeer, 0, packet);
            m_FloodSentThisWindow++;
        }
    }
}
#endif // _DEBUG

// Server-side half of INetwork: no-ops on the client.
bool ENetClientNetwork::ReceiveInputCmd(InputCmd&) { return false; }
size_t ENetClientNetwork::GetInputQueueSize() const { return 0; }
void ENetClientNetwork::SendSnapshot(const Snapshot&) {}
