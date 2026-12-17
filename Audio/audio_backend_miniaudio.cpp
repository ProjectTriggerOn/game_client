// The only TU besides miniaudio_impl.cpp that sees miniaudio. Owns the engine,
// the sound groups and the per-sound voice pools.
//
// Voices are pooled by hand because miniaudio's fire-and-forget playback returns
// no handle, so concurrency can't be capped. A dozen gunshots can land in one
// frame after packet-loss catch-up; uncapped, the mix clips.
//
// Threading: all state in this file is touched from the game thread only, and
// no miniaudio callback is installed here, so there is no lock. The ma_sound
// setters used below publish through miniaudio's own atomics, so calling them
// on an audible sound is safe. ma_sound_uninit blocks until in-flight
// processing of the node finishes, so releasing (stealing) a voice mid-playback
// is safe too.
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
// maxInstances is a uint8_t, so the index fits; resolving is a plain decode with
// no side table.
constexpr uint32_t kGenBits    = 16;
constexpr uint32_t kIndexBits  = 8;
constexpr uint32_t kGenMask    = (1u << kGenBits) - 1;
constexpr uint32_t kIndexMask  = (1u << kIndexBits) - 1;
constexpr uint32_t kIndexShift = kGenBits;
constexpr uint32_t kIdShift    = kGenBits + kIndexBits;

struct Voice {
    // Stored by value, and a started sound's node graph holds a raw pointer to
    // it. Pool::voices is sized once in Initialize() and never resized until
    // Finalize(); growing a pool at runtime requires stable storage first.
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

// A sound whose files are all missing was logged when the catalog loaded;
// logging it again on every play would flood audio.log.
bool           g_ReportedInvalid[(size_t)SoundId::Count]{};

std::mt19937 g_Rng{ 0xA0D10 };

// Files registered by PreloadCatalog(), so Finalize() unregisters exactly those.
std::vector<std::string> g_Preloaded;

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

// Also backs ActiveVoiceCount(), so the debug readout matches the enforced budget.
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
    pool.next = (oldest + 1) % pool.voices.size();
    outIndex  = oldest;
    return &pool.voices[oldest];
}

bool StartVoice(Voice& v, const SoundDef& def, SoundId id,
                const DirectX::XMFLOAT3* world, float gainScale, bool loop)
{
    ReleaseVoice(v);

    // Callers check IsValid(), but an empty files[] would make the distribution
    // below (0, SIZE_MAX), so guard where the hazard is.
    if (def.files.empty()) return false;

    const std::string& file =
        def.files[std::uniform_int_distribution<size_t>(0, def.files.size() - 1)(g_Rng)];

    // Non-streamed files are pinned by PreloadCatalog(), so DECODE does no file
    // I/O here. A streaming loop needs LOOPING at init: the stream pre-fills its
    // first page then and would leave a gap at the wrap point otherwise.
    ma_uint32 flags = def.stream ? (ma_uint32)MA_SOUND_FLAG_STREAM
                                 : (ma_uint32)MA_SOUND_FLAG_DECODE;
    if (def.stream && loop) flags |= (ma_uint32)MA_SOUND_FLAG_LOOPING;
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

// Registers every non-streaming catalog file with the resource manager for the
// process lifetime. The manager drops decoded buffers at refcount zero, and
// ReclaimVoices() releases finished one-shots each frame, so without this a
// sound that isn't audible would be opened and decoded on the game thread at
// its next play. The catalog is ~2 MB; the ambient bed is streamed and skipped.
// A file that fails to register just loads on demand.
void PreloadCatalog()
{
    if (AudioAssetIo::Packed()) return;
    ma_resource_manager* rm = ma_engine_get_resource_manager(&g_Engine);
    if (!rm) {
        DebugLog_Printf("audio", "no resource manager - sounds will load on first play");
        return;
    }

    int ok = 0;
    for (size_t i = 0; i < (size_t)SoundId::Count; ++i) {
        const SoundDef& def = AudioCatalog_Get((SoundId)i);
        if (def.stream) continue;
        for (const std::string& file : def.files) {
            const ma_result r = ma_resource_manager_register_file(
                rm, file.c_str(), (ma_uint32)MA_RESOURCE_MANAGER_DATA_SOURCE_FLAG_DECODE);
            if (r != MA_SUCCESS) {
                DebugLog_Printf("audio", "preload failed (%s) - will load on demand", file.c_str());
                continue;
            }
            g_Preloaded.push_back(file);
            ++ok;
        }
    }
    DebugLog_Printf("audio", "preloaded %d catalog files", ok);
}

void UnloadCatalog()
{
    ma_resource_manager* rm = ma_engine_get_resource_manager(&g_Engine);
    if (rm) {
        for (const std::string& file : g_Preloaded)
            ma_resource_manager_unregister_file(rm, file.c_str());
    }
    g_Preloaded.clear();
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

    // The game is left-handed (XMMatrix*LH), but miniaudio listeners default to
    // right-handed, which swaps left and right in panning. There is no setter in
    // this version, so write the field directly, before any voice starts so the
    // device thread never sees it change. The per-sound spatializer's handedness
    // only affects cone attenuation, and no catalog entry uses cones; revisit if
    // that changes.
    for (ma_uint32 i = 0; i < g_Engine.listenerCount; ++i) {
        g_Engine.listeners[i].config.handedness = ma_handedness_left;
    }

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

    PreloadCatalog();

    return true;
}

void Finalize()
{
    for (Pool& pool : g_Pools) {
        for (Voice& v : pool.voices) ReleaseVoice(v);
        pool.voices.clear();
    }

    // After the voices (a buffer must outlive every sound reading it), before
    // the engine that owns the resource manager.
    UnloadCatalog();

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

void ReclaimVoices()
{
    // Loops are never reclaimed here; they end via StopLoop or when their own
    // pool saturates.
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
    if (!def.IsValid()) {
        if (!g_ReportedInvalid[(size_t)id]) {
            g_ReportedInvalid[(size_t)id] = true;
            DebugLog_Printf("audio", "play dropped: '%s' - no valid catalog entry", AudioCatalog_KeyOf(id));
        }
        return;
    }

    Pool& pool = g_Pools[(size_t)id];
    if (pool.voices.empty()) {
        DebugLog_Printf("audio", "play dropped: '%s' - pool has zero voices", AudioCatalog_KeyOf(id));
        return;
    }

    size_t index = 0;
    Voice* v = AcquireVoice(pool, def, index);
    if (!v) {
        DebugLog_Printf("audio", "play dropped: '%s' - AcquireVoice refused (global budget/priority)", AudioCatalog_KeyOf(id));
        return;
    }
    if (!StartVoice(*v, def, id, world, gainScale, false)) {
        DebugLog_Printf("audio", "play dropped: '%s' - StartVoice failed", AudioCatalog_KeyOf(id));
    }
}

uint32_t PlayLoop(SoundId id, const DirectX::XMFLOAT3* world)
{
    if (!g_EngineInited || (size_t)id >= (size_t)SoundId::Count) return 0;
    const SoundDef& def = AudioCatalog_Get(id);
    if (!def.IsValid()) {
        if (!g_ReportedInvalid[(size_t)id]) {
            g_ReportedInvalid[(size_t)id] = true;
            DebugLog_Printf("audio", "play dropped: '%s' - no valid catalog entry", AudioCatalog_KeyOf(id));
        }
        return 0;
    }

    Pool& pool = g_Pools[(size_t)id];
    if (pool.voices.empty()) {
        DebugLog_Printf("audio", "play dropped: '%s' - pool has zero voices", AudioCatalog_KeyOf(id));
        return 0;
    }

    size_t index = 0;
    Voice* v = AcquireVoice(pool, def, index);
    if (!v) {
        DebugLog_Printf("audio", "play dropped: '%s' - AcquireVoice refused (global budget/priority)", AudioCatalog_KeyOf(id));
        return 0;
    }
    if (!StartVoice(*v, def, id, world, 1.0f, true)) {
        DebugLog_Printf("audio", "play dropped: '%s' - StartVoice failed", AudioCatalog_KeyOf(id));
        // If only ma_sound_start failed, the voice is inited and looping, which
        // ReclaimVoices() never frees and no handle can reach.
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
    return TotalActiveVoices();
}

} // namespace AudioBackend
