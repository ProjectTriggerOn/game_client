#pragma once
// Wire packet types. Keep in sync with game_server.

#include <cstdint>

enum class PacketType : uint8_t
{
    INPUT_CMD    = 1,   // Client -> Server (contains InputCmd)
    SNAPSHOT     = 2,   // Server -> Client (contains Snapshot)
    MAP_INFO     = 3,   // Server -> Client (contains MapInfo, sent once on connect)
    JOIN_REQUEST = 4,   // Client -> Server (no payload, see below)
};

// JOIN_REQUEST separates a transport connection from a match participant. The
// peer lives as long as the client process, so until this byte arrives the
// server treats it as a spectator: no spawn, no snapshots, no count toward
// MatchConfig::MIN_PLAYERS. Otherwise idle clients on the title screen could
// start a match. No payload (the server knows the sender from its peer). Sent
// reliable: a dropped join would leave the player in an empty world, never spawned.

// Sent once per connect so the client can verify it loaded the same map the
// server simulates (collision-section FNV-1a checksum). Pure POD, size-guarded.
struct MapInfo
{
    char     name[64];
    uint32_t checksum;
};
static_assert(sizeof(MapInfo) == 68, "MapInfo layout");
