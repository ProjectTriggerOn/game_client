// WinSock2.h must come before Windows.h to avoid winsock.h conflict
#include <WinSock2.h>
#include <enet/enet.h>
#include <enet/time.h>   // ENET_TIME_GREATER_EQUAL (not pulled in by enet.h)
#include "enet_client_network.h"
#include "system_timer.h"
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
            // The server answers a version mismatch or a full room with a
            // DisconnectReason code in the event data.
            m_LastDisconnectReason = event.data;
            if (m_LastDisconnectReason == DisconnectReason::VERSION_MISMATCH)
                printf("[NET] server rejected protocol v%u - version mismatch\n", PROTOCOL_VERSION);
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
                    QueuedSnapshot queued;
                    std::memcpy(&queued.snapshot, event.packet->data + 1, sizeof(Snapshot));
                    // InterpClock measures arrival jitter, so stamp it here, not
                    // when the game drains the queue.
                    queued.recvTime = SystemTimer_GetTime();

                    // The server only broadcasts to joined players, so the
                    // first snapshot is the answer to JOIN_REQUEST.
                    if (m_JoinPhase == JoinPhase::AwaitingWorld)
                        m_JoinPhase = JoinPhase::Idle;

                    // Drop the OLDEST when the backlog is full: a snapshot is a
                    // whole world state, so falling behind should cost history,
                    // never currency (see MAX_QUEUED_SNAPSHOTS).
                    while (m_SnapshotQueue.size() >= MAX_QUEUED_SNAPSHOTS)
                        m_SnapshotQueue.pop_front();
                    m_SnapshotQueue.push_back(queued);
                    m_TotalSnapshotsReceived++;
                }
                else if (type == PacketType::MAP_INFO &&
                         event.packet->dataLength == 1 + sizeof(MapInfo))
                {
                    MapInfo info;
                    std::memcpy(&info, event.packet->data + 1, sizeof(MapInfo));
                    if (m_ExpectedMapChecksum != 0 && info.checksum != m_ExpectedMapChecksum)
                    {
                        // Leave before joining, so a wrong-map client never
                        // takes a room slot or counts toward MIN_PLAYERS.
                        printf("[MAP] ERROR: checksum mismatch! server '%s' cksum=%08x local=%08x - disconnecting.\n",
                               info.name, info.checksum, m_ExpectedMapChecksum);
                        enet_peer_disconnect(event.peer, 0);
                    }
                    else
                    {
                        printf("[MAP] verified map '%s' cksum=%08x\n", info.name, info.checksum);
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

    // Drop snapshots left from the finished session: they carry the old
    // playerId and the frozen ENDED match, and the game would consume them as
    // if they described the next one.
    m_SnapshotQueue.clear();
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

    // The protocol version rides in the connect data; a server on another
    // version disconnects with DisconnectReason::VERSION_MISMATCH.
    m_LastDisconnectReason = DisconnectReason::NONE;
    m_pServerPeer = enet_host_connect(m_pClient, &address, 2, PROTOCOL_VERSION);
    m_JoinPhase = (m_pServerPeer != nullptr) ? JoinPhase::Connecting : JoinPhase::Idle;
    m_JoinDeadlineMs = enet_time_get() + JOIN_TIMEOUT_MS;

    m_TotalInputsSent = 0;
    m_TotalSnapshotsReceived = 0;
}

//-----------------------------------------------------------------------------
// SendInputPacket - one packet per predicted tick, unsequenced on channel 0.
// Each packet repeats the previous three commands, so a lost one costs nothing,
// and an old one arriving late is harmless. Flushed at once: waiting for the
// next PollEvents would add up to a frame of latency to every command.
//-----------------------------------------------------------------------------
void ENetClientNetwork::SendInputPacket(const InputPacket& inputPacket)
{
    if (!m_pServerPeer || !m_IsConnected) return;

    uint8_t buffer[1 + sizeof(InputPacket)];
    buffer[0] = static_cast<uint8_t>(PacketType::INPUT);
    std::memcpy(buffer + 1, &inputPacket, sizeof(InputPacket));

    ENetPacket* packet = enet_packet_create(buffer, sizeof(buffer), ENET_PACKET_FLAG_UNSEQUENCED);
    if (!packet) return;

    enet_peer_send(m_pServerPeer, 0, packet);
    enet_host_flush(m_pClient);
    m_TotalInputsSent++;
}

bool ENetClientNetwork::ReceiveSnapshot(Snapshot& outSnapshot, double& outRecvTime)
{
    if (m_SnapshotQueue.empty()) return false;

    outSnapshot = m_SnapshotQueue.front().snapshot;
    outRecvTime = m_SnapshotQueue.front().recvTime;
    m_SnapshotQueue.pop_front();
    return true;
}

//-----------------------------------------------------------------------------
// Network quality stats from ENet peer
//-----------------------------------------------------------------------------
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
            // A well-formed INPUT packet (one zeroed, all-finite command), so it
            // passes the server's decoder and reaches the input queue,
            // UNSEQUENCED like the real client — exercises L1 (token bucket) / L3.
            uint8_t buf[1 + sizeof(InputPacket)];
            buf[0] = static_cast<uint8_t>(PacketType::INPUT);
            InputPacket input{};
            input.count = 1;
            std::memcpy(buf + 1, &input, sizeof(InputPacket));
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
            buf[0] = static_cast<uint8_t>(PacketType::INPUT);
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
