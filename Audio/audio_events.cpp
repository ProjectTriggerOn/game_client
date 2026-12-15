#include "audio_events.h"
#include <cmath>

namespace {

bool Rise(uint32_t prevFlags, uint32_t currFlags, uint32_t bit)
{
    return (currFlags & bit) != 0 && (prevFlags & bit) == 0;
}

float HorizontalSpeed(const sim::Vec3& v)
{
    return std::sqrt(v.x * v.x + v.z * v.z);
}

// uint16 subtraction wraps, so a counter rolling over 65535 reads as a small delta.
uint16_t CounterDelta(uint16_t prev, uint16_t curr)
{
    return (uint16_t)(curr - prev);
}

} // namespace

void AudioEventState::Reset()
{
    for (uint8_t i = 0; i < MAX_PLAYERS; ++i) ResetPlayer(i);
    lastShownKillSeq = 0;
    killSeqPrimed    = false;
    lastTickId       = 0;
    tickPrimed       = false;
    staleSeconds     = 0.0;
}

void AudioEventState::ResetPlayer(uint8_t playerId)
{
    if (playerId >= MAX_PLAYERS) return;
    prev[playerId]          = AudioPlayerView{};
    valid[playerId]         = false;
    footstepPhase[playerId] = 0.0;
}

uint8_t AudioEvents_Derive(AudioEventState& st, const Snapshot& snap,
                           double elapsed_time, AudioEvent* out, uint8_t maxEvents,
                           uint8_t* outDropped)
{
    uint8_t n       = 0;
    uint8_t dropped = 0;
    auto push = [&](SoundId id, uint8_t pid) {
        if (n < maxEvents) out[n++] = AudioEvent{ id, pid, 1.0f };
        else if (dropped < 0xFF) ++dropped;
    };

    // Stale snapshot: freeze dt rather than return early. Only the footstep
    // metronome integrates time; everything else is delta-based and resumes
    // with no re-priming when the stream does.
    if (!st.tickPrimed || snap.serverTick != st.lastTickId) {
        st.lastTickId   = snap.serverTick;
        st.tickPrimed   = true;
        st.staleSeconds = 0.0;
    } else {
        st.staleSeconds += elapsed_time;
        if (st.staleSeconds > AudioEventConfig::SNAPSHOT_STALE_SECONDS) elapsed_time = 0.0;
    }

    bool seen[MAX_PLAYERS] = {};

    // The local player's shots, reloads, jumps and landings play from predicted
    // step events; replaying them from the snapshot an RTT later would double them.
    auto derivePlayer = [&](uint8_t pid, const AudioPlayerView& cur, bool isLocal) {
        if (pid >= MAX_PLAYERS) return;
        seen[pid] = true;

        const uint8_t emitId = isLocal ? AUDIO_EVENT_LOCAL : pid;

        if (!st.valid[pid]) {           // first sight of this slot: prime only
            st.prev[pid]          = cur;
            st.valid[pid]         = true;
            st.footstepPhase[pid] = 0.0;
            return;
        }

        const AudioPlayerView& pv = st.prev[pid];

        if (!isLocal) {
            const uint16_t shots = CounterDelta(pv.fireCounter, cur.fireCounter);
            // Above the threshold the counter was reset (match restart): emit
            // nothing and re-prime via st.prev[pid] = cur below.
            if (shots > 0 && shots <= AudioEventConfig::FIRE_COUNTER_RESET_THRESHOLD) {
                const uint16_t play = (shots > AudioEventConfig::MAX_CATCHUP_SHOTS)
                                    ? AudioEventConfig::MAX_CATCHUP_SHOTS : shots;
                for (uint16_t i = 0; i < play; ++i) push(SoundId::WeaponFire, emitId);
            }

            if (Rise(pv.flags, cur.flags, NetStateFlags::IS_RELOADING)) {
                push((cur.flags & NetStateFlags::IS_RELOAD_EMPTY)
                         ? SoundId::WeaponReloadEmpty : SoundId::WeaponReload,
                     emitId);
            }
        }

        if (!isLocal) {
            if (Rise(pv.flags, cur.flags, NetStateFlags::IS_JUMPING))
                push(SoundId::JumpStart, emitId);

            if (Rise(pv.flags, cur.flags, NetStateFlags::IS_GROUNDED))
                push(SoundId::JumpLand, emitId);
        }

        if (cur.health < pv.health)
            push(SoundId::TakeDamage, emitId);

        if (Rise(pv.flags, cur.flags, NetStateFlags::IS_DEAD))
            push(SoundId::Death, emitId);

        // Footstep metronome paced by horizontal speed.
        const bool grounded = (cur.flags & NetStateFlags::IS_GROUNDED) != 0;
        const bool dead     = (cur.flags & NetStateFlags::IS_DEAD) != 0;
        const float speed   = HorizontalSpeed(cur.velocity);

        if (grounded && !dead && speed >= AudioEventConfig::FOOTSTEP_SPEED_MIN) {
            const double interval = (speed >= AudioEventConfig::FOOTSTEP_SPEED_RUN)
                                  ? AudioEventConfig::FOOTSTEP_INTERVAL_RUN
                                  : AudioEventConfig::FOOTSTEP_INTERVAL_WALK;
            st.footstepPhase[pid] += elapsed_time;
            while (st.footstepPhase[pid] >= interval) {
                st.footstepPhase[pid] -= interval;
                push(SoundId::Footstep, emitId);
            }
        } else {
            st.footstepPhase[pid] = 0.0;
        }

        st.prev[pid] = cur;
    };

    {
        AudioPlayerView local;
        local.velocity    = snap.local.velocity;
        local.flags       = snap.local.flags;
        local.health      = snap.local.health;
        local.fireCounter = snap.local.fireCounter;
        derivePlayer(snap.localPlayerId, local, true);
    }

    for (uint8_t i = 0; i < snap.remoteCount && i < MAX_PLAYERS - 1; ++i) {
        const RemotePlayerState& r = snap.remotes[i];
        AudioPlayerView view;
        view.velocity    = r.velocity;
        view.flags       = r.flags;
        view.health      = r.health;
        view.fireCounter = r.fireCounter;
        derivePlayer(r.playerId, view, false);
    }

    // A slot absent from this snapshot has left. Invalidate it so a new occupant
    // primes fresh instead of diffing against the previous player's counters.
    for (uint8_t i = 0; i < MAX_PLAYERS; ++i)
        if (!seen[i] && st.valid[i]) st.ResetPlayer(i);

    // Kill feed: replay (lastShown, latest] out of the ring, dedup by sequence.
    if (!st.killSeqPrimed) {
        st.lastShownKillSeq = snap.latestKillSeq;
        st.killSeqPrimed    = true;
    } else {
        // A match reset zeroes latestKillSeq; without re-arming, kill-confirm
        // stays silent for the whole next match.
        if (snap.latestKillSeq < st.lastShownKillSeq) st.lastShownKillSeq = snap.latestKillSeq;

        if (snap.latestKillSeq > st.lastShownKillSeq) {
            uint32_t from = snap.latestKillSeq > KILL_FEED_SIZE
                          ? snap.latestKillSeq - KILL_FEED_SIZE : 0;
            if (from < st.lastShownKillSeq) from = st.lastShownKillSeq;

            for (uint32_t seq = from; seq < snap.latestKillSeq; ++seq) {
                const KillFeedEntry& e = snap.recentKills[seq % KILL_FEED_SIZE];
                if (e.killerId == snap.localPlayerId && e.victimId != snap.localPlayerId)
                    push(SoundId::KillConfirm, AUDIO_EVENT_LOCAL);
            }
            st.lastShownKillSeq = snap.latestKillSeq;
        }
    }

    if (outDropped) *outDropped = dropped;
    return n;
}
