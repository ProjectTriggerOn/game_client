// The only TU besides miniaudio_impl.cpp that sees miniaudio. Owns the engine,
// the sound groups and the per-sound voice pools.
//
// Voices are pooled by hand because miniaudio's fire-and-forget playback returns
// no handle, so concurrency can't be capped. A dozen gunshots can land in one
// frame after packet-loss catch-up; uncapped, the mix clips.
//
// Why a hand-rolled pool instead of miniaudio's fire-and-forget playback: the
// inline API frees voices for you but hands back no handle, so there is no way
// to cap concurrency.  With 60Hz snapshots and packet-loss catch-up, a dozen
// gunshots can land in one frame; without a cap they all play and the mix
// clips.  The pool caps per sound and steals by priority.
//=============================================================================
#include "audio_backend.h"
#include "audio_catalog.h"
#include "audio_asset_io.h"
#include "debug_log.h"

#include "miniaudio.h"

#include <cmath>
#include <random>
#include <vector>

namespace {

// Handle layout: [31:24] SoundId | [23:16] index | [15:0] generation.
// SoundId::Count is 15 and maxInstances is a uint8_t, so both fit with room
// to spare; encoding the pool directly means resolution is a plain decode
// (SoundId -> pool -> slot -> generation check) with no side table needed.
constexpr uint32_t kGenBits    = 16;
constexpr uint32_t kIndexBits  = 8;
constexpr uint32_t kGenMask    = (1u << kGenBits) - 1;
constexpr uint32_t kIndexMask  = (1u << kIndexBits) - 1;
constexpr uint32_t kIndexShift = kGenBits;
constexpr uint32_t kIdShift    = kGenBits + kIndexBits;

struct Voice {
    ma_sound sound{};
    AudioAssetIo::Source source{};
    bool     inited     = false;
    bool     looping    = false;
    // Starts at 1 so handle bits are never 0; wraps within the handle's 16 bits.
    uint32_t generation = 1;
    uint64_t startOrder = 0;      // for oldest-first stealing
    SoundId  id         = SoundId::Count;
};

struct Pool {
    std::vector<Voice> voices;    // sized from SoundDef::maxInstances
    size_t             next = 0;  // round-robin cursor
};

ma_engine      g_Engine{};
ma_sound_group g_Groups[(size_t)AudioBus::Count]{};   // Master slot unused: that is the engine
bool           g_GroupInited[(size_t)AudioBus::Count]{};
Pool           g_Pools[(size_t)SoundId::Count];
bool           g_EngineInited = false;
uint64_t       g_PlayCounter  = 0;

std::mt19937 g_Rng{ 0xA0D10 };

ma_sound_group* GroupFor(AudioBus bus)
{
    const size_t i = (size_t)bus;
    if (bus == AudioBus::Master || i >= (size_t)AudioBus::Count) return nullptr;
    return g_GroupInited[i] ? &g_Groups[i] : nullptr;
}

float DbToLinear(float db) { return std::pow(10.0f, db / 20.0f); }

// 1200 cents = one octave = 2x playback rate.
float CentsToRatio(float cents) { return std::pow(2.0f, cents / 1200.0f); }

uint32_t MakeHandle(SoundId id, uint32_t index, uint32_t generation)
{
    return ((uint32_t)id << kIdShift) | ((index & kIndexMask) << kIndexShift) | (generation & kGenMask);
}

// A stale or corrupt handle can only miss (nullptr), never hit another voice.
Voice* ResolveLoop(uint32_t handleBits)
{
    const uint32_t idValue = handleBits >> kIdShift;
    const uint32_t index   = (handleBits >> kIndexShift) & kIndexMask;
    const uint32_t gen     = handleBits & kGenMask;

    if (idValue >= (uint32_t)SoundId::Count) return nullptr;
    Pool& pool = g_Pools[idValue];
    if (index >= pool.voices.size()) return nullptr;

    Voice& v = pool.voices[index];
    return (v.inited && v.generation == gen) ? &v : nullptr;
}

void ReleaseVoice(Voice& v)
{
    if (!v.inited) return;
    ma_sound_stop(&v.sound);
    ma_sound_uninit(&v.sound);
    v.inited  = false;
    v.source.Uninit();
    v.looping = false;
    // Wrap within the handle's 16-bit field, or ResolveLoop's masked compare
    // would never match again after 65536 releases.
    v.generation = (v.generation + 1) & kGenMask;
    if (v.generation == 0) v.generation = 1;   // 0 is reserved for "no handle"
}

// Global voice budget on top of the per-sound pool caps. This is the only place
// SoundDef::priority matters; within a pool, stealing is oldest-first.
constexpr int kMaxTotalVoices = 48;

int TotalActiveVoices()
{
    int n = 0;
    for (const Pool& p : g_Pools)
        for (const Voice& v : p.voices)
            if (v.inited) ++n;
    return n;
}

// Lowest-priority, oldest one-shot anywhere. Loops are excluded so a firefight
// can't cull the ambient bed.
Voice* CheapestActive(uint8_t& outPriority)
{
    Voice*  worst     = nullptr;
    uint8_t worstPrio = 0xFF;
    uint64_t worstAge = UINT64_MAX;

    for (Pool& p : g_Pools) {
        for (Voice& v : p.voices) {
            if (!v.inited || v.looping) continue;
            const uint8_t prio = AudioCatalog_Get(v.id).priority;
            if (prio < worstPrio || (prio == worstPrio && v.startOrder < worstAge)) {
                worstPrio = prio;
                worstAge  = v.startOrder;
                worst     = &v;
            }
        }
    }
    outPriority = worstPrio;
    return worst;
}

// Returns nullptr when the sound can't be afforded under the global budget.
Voice* AcquireVoice(Pool& pool, const SoundDef& def, size_t& outIndex)
{
    for (size_t n = 0; n < pool.voices.size(); ++n) {
        const size_t i = (pool.next + n) % pool.voices.size();
        Voice& v = pool.voices[i];
        if (!v.inited || !ma_sound_is_playing(&v.sound)) {
            // A free slot in our own pool still costs global budget.
            if (v.inited == false && TotalActiveVoices() >= kMaxTotalVoices) {
                uint8_t cheapestPrio = 0xFF;
                Voice*  cheapest     = CheapestActive(cheapestPrio);
                if (!cheapest || cheapestPrio >= def.priority) return nullptr;
                ReleaseVoice(*cheapest);
            }
            pool.next = (i + 1) % pool.voices.size();
            outIndex  = i;
            return &v;
        }
    }

    // Pool saturated: reuse our own oldest. The total is unchanged, so the
    // global budget doesn't apply.
    size_t   oldest      = 0;
    uint64_t oldestOrder = UINT64_MAX;
    for (size_t i = 0; i < pool.voices.size(); ++i) {
        if (pool.voices[i].startOrder < oldestOrder) {
            oldestOrder = pool.voices[i].startOrder;
            oldest      = i;
        }
    }
    outIndex = oldest;
    return &pool.voices[oldest];
}

bool StartVoice(Voice& v, const SoundDef& def, SoundId id,
                const DirectX::XMFLOAT3* world, float gainScale, bool loop)
{
    ReleaseVoice(v);

    const std::string& file =
        def.files[std::uniform_int_distribution<size_t>(0, def.files.size() - 1)(g_Rng)];

    ma_uint32 flags = (ma_uint32)MA_SOUND_FLAG_DECODE;
    if (!world) flags |= (ma_uint32)MA_SOUND_FLAG_NO_SPATIALIZATION;

    if (v.source.InitFromFile(&g_Engine, file.c_str(), flags,
                              GroupFor(def.bus), nullptr, &v.sound) != MA_SUCCESS) {
        DebugLog_Printf("audio", "failed to load %s", file.c_str());
        return false;
    }
    v.inited = true;
    v.id     = id;

    ma_sound_set_volume(&v.sound, DbToLinear(def.gainDb) * gainScale);

    if (def.pitchCents > 0.0f) {
        std::uniform_real_distribution<float> d(-def.pitchCents, def.pitchCents);
        ma_sound_set_pitch(&v.sound, CentsToRatio(d(g_Rng)));
    }

    if (world) {
        ma_sound_set_position(&v.sound, world->x, world->y, world->z);
        ma_sound_set_attenuation_model(&v.sound, ma_attenuation_model_inverse);
        ma_sound_set_min_distance(&v.sound, def.minDistance);
        ma_sound_set_max_distance(&v.sound, def.maxDistance);
        ma_sound_set_rolloff(&v.sound, def.rolloff);
        // Doppler off: a strafing shooter's gun would audibly detune.
        ma_sound_set_doppler_factor(&v.sound, 0.0f);
    }

    ma_sound_set_looping(&v.sound, loop ? MA_TRUE : MA_FALSE);
    v.looping    = loop;
    v.startOrder = ++g_PlayCounter;

    return ma_sound_start(&v.sound) == MA_SUCCESS;
}

} // namespace

namespace AudioBackend {

bool Initialize()
{
    if (ma_engine_init(nullptr, &g_Engine) != MA_SUCCESS) {
        DebugLog_Printf("audio", "ma_engine_init failed");
        return false;
    }
    g_EngineInited = true;

    for (size_t i = 0; i < (size_t)AudioBus::Count; ++i) {
        if ((AudioBus)i == AudioBus::Master) continue;
        if (ma_sound_group_init(&g_Engine, 0, nullptr, &g_Groups[i]) != MA_SUCCESS) {
            DebugLog_Printf("audio", "sound group init failed");
            Finalize();
            return false;
        }
        g_GroupInited[i] = true;
    }

    for (size_t i = 0; i < (size_t)SoundId::Count; ++i) {
        const SoundDef& def = AudioCatalog_Get((SoundId)i);
        g_Pools[i].voices.resize(def.IsValid() ? def.maxInstances : 0);
    }

    return true;
}

void Finalize()
{
    for (Pool& pool : g_Pools) {
        for (Voice& v : pool.voices) ReleaseVoice(v);
        pool.voices.clear();
    }

    for (size_t i = 0; i < (size_t)AudioBus::Count; ++i) {
        if (!g_GroupInited[i]) continue;
        ma_sound_group_uninit(&g_Groups[i]);
        g_GroupInited[i] = false;
    }

    if (g_EngineInited) {
        ma_engine_uninit(&g_Engine);
        g_EngineInited = false;
    }
}

void SetListener(const AudioListener& l)
{
    if (!g_EngineInited) return;
    ma_engine_listener_set_position (&g_Engine, 0, l.position.x, l.position.y, l.position.z);
    ma_engine_listener_set_direction(&g_Engine, 0, l.front.x,    l.front.y,    l.front.z);
    ma_engine_listener_set_world_up (&g_Engine, 0, l.up.x,       l.up.y,       l.up.z);
}

void Update(double)
{
    // Reclaim finished one-shots so their decoded buffers do not pile up.
    // Loops are never reclaimed here; they only end via StopLoop or by being
    // stolen for the global voice budget (see CheapestActive).
    for (Pool& pool : g_Pools) {
        for (Voice& v : pool.voices) {
            if (v.inited && !v.looping && !ma_sound_is_playing(&v.sound)) ReleaseVoice(v);
        }
    }
}

void PlayOneShot(SoundId id, const DirectX::XMFLOAT3* world, float gainScale)
{
    if (!g_EngineInited || (size_t)id >= (size_t)SoundId::Count) return;
    const SoundDef& def = AudioCatalog_Get(id);
    if (!def.IsValid()) return;

    Pool& pool = g_Pools[(size_t)id];
    if (pool.voices.empty()) return;

    size_t index = 0;
    Voice* v = AcquireVoice(pool, def, index);
    if (v) StartVoice(*v, def, id, world, gainScale, false);
}

uint32_t PlayLoop(SoundId id, const DirectX::XMFLOAT3* world)
{
    if (!g_EngineInited || (size_t)id >= (size_t)SoundId::Count) return 0;
    const SoundDef& def = AudioCatalog_Get(id);
    if (!def.IsValid()) return 0;

    Pool& pool = g_Pools[(size_t)id];
    if (pool.voices.empty()) return 0;

    size_t index = 0;
    Voice* v = AcquireVoice(pool, def, index);
    if (!v) return 0;
    if (!StartVoice(*v, def, id, world, 1.0f, true)) {
        // StartVoice can fail after ma_sound_init_from_file already succeeded
        // (i.e. ma_sound_start itself failed), leaving the voice inited and
        // marked looping. Update() only reclaims !looping voices, so without
        // this the slot would leak forever, counting against the global
        // voice budget with no handle able to reach it. Safe to call even
        // when init itself failed: ReleaseVoice no-ops on an uninited voice.
        ReleaseVoice(*v);
        return 0;
    }

    return MakeHandle(id, (uint32_t)index, v->generation);
}

void StopLoop(uint32_t handleBits)
{
    if (Voice* v = ResolveLoop(handleBits)) ReleaseVoice(*v);
}

void SetLoopPosition(uint32_t handleBits, const DirectX::XMFLOAT3& world)
{
    if (Voice* v = ResolveLoop(handleBits))
        ma_sound_set_position(&v->sound, world.x, world.y, world.z);
}

void SetBusVolume(AudioBus bus, float linear01)
{
    if (!g_EngineInited) return;
    if (linear01 < 0.0f) linear01 = 0.0f;
    if (linear01 > 1.0f) linear01 = 1.0f;

    if (bus == AudioBus::Master) { ma_engine_set_volume(&g_Engine, linear01); return; }
    if (ma_sound_group* g = GroupFor(bus)) ma_sound_group_set_volume(g, linear01);
}

int ActiveVoiceCount()
{
    int n = 0;
    for (const Pool& pool : g_Pools)
        for (const Voice& v : pool.voices)
            if (v.inited) ++n;
    return n;
}

} // namespace AudioBackend
