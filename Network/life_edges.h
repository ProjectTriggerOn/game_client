#pragma once
// Join / death / respawn edges of the local player, fed every accepted snapshot
// in tick order. Only the respawn tick's snapshot carries the spawn yaw (from
// the next tick on, the server applies commands sent while dead), so the edge
// must be taken per snapshot, never from the newest of a frame.

#include "protocol.h"

namespace net {

enum class LifeEdge { NONE, JOINED, DIED, RESPAWNED };

class LifeEdges {
public:
    void Reset() { *this = LifeEdges(); }

    LifeEdge OnAccepted(const Snapshot& s)
    {
        const bool dead = (s.local.flags & NetStateFlags::IS_DEAD) != 0;
        LifeEdge edge = LifeEdge::NONE;
        if (!joined_) {
            edge = LifeEdge::JOINED;
        } else if (wasDead_ && !dead) {
            edge = LifeEdge::RESPAWNED;
        } else if (!wasDead_ && dead) {
            edge = LifeEdge::DIED;
        }
        joined_ = true;
        wasDead_ = dead;
        return edge;
    }

    // The newest accepted snapshot shows the local player dead. Commands sent
    // now are applied after the respawn, so they must carry neutral movement.
    bool SeenDead() const { return joined_ && wasDead_; }

private:
    bool joined_ = false;
    bool wasDead_ = false;
};

} // namespace net
