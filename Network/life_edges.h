#pragma once
// Consume every accepted snapshot so a death and respawn in the same frame
// still produce both edges.

#include "command_builder.h"
#include "protocol.h"

namespace net {

enum class LifeEdge { NONE, JOINED, DIED, RESPAWNED, MATCH_RESET };

// In-flight commands can overwrite local.yaw before the first live snapshot arrives.
inline float SpawnFacingYaw(const Snapshot& s)
{
    return WrapYaw(DequantizeYaw16(s.localSpawnYawQ));
}

class LifeEdges {
public:
    void Reset() { *this = LifeEdges(); }

    LifeEdge OnAccepted(const Snapshot& s)
    {
        const bool dead = (s.local.flags & NetStateFlags::IS_DEAD) != 0;
        LifeEdge edge = LifeEdge::NONE;
        if (!joined_) {
            edge = LifeEdge::JOINED;
        } else if (wasEnded_ && s.matchState != MatchState::ENDED) {
            edge = LifeEdge::MATCH_RESET;
        } else if (wasDead_ && !dead) {
            edge = LifeEdge::RESPAWNED;
        } else if (!wasDead_ && dead) {
            edge = LifeEdge::DIED;
        }
        joined_ = true;
        wasDead_ = dead;
        wasEnded_ = s.matchState == MatchState::ENDED;
        return edge;
    }

    // The newest accepted snapshot shows the local player dead. Commands sent
    // now are applied after the respawn, so they must carry neutral movement.
    bool SeenDead() const { return joined_ && wasDead_; }

private:
    bool joined_ = false;
    bool wasDead_ = false;
    bool wasEnded_ = false;
};

} // namespace net
