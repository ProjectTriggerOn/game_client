#pragma once
// Wire packet types. Keep in sync with game_server.

#include <cstdint>

enum class PacketType : uint8_t
{
    INPUT_CMD = 1,   // Client -> Server (contains InputCmd)
    SNAPSHOT  = 2,   // Server -> Client (contains Snapshot)
};
