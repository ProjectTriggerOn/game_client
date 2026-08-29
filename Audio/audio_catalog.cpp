#include "audio_catalog.h"
#include "debug_log.h"

#define TOML_HEADER_ONLY 1
#include "../ThirdParty/toml++/toml.hpp"

#include <filesystem>

namespace {

// Index-aligned with SoundId; the static_assert below catches a count mismatch.
const char* const kSoundKeys[] = {
    "weapon_fire",
    "weapon_fire_empty",
    "weapon_reload",
    "weapon_reload_empty",
    "weapon_take_out",
    "footstep",
    "jump_start",
    "jump_land",
    "take_damage",
    "death",
    "kill_confirm",
    "ads_in",
    "ads_out",
    "ui_click",
    "ambient_loop",
};
static_assert(sizeof(kSoundKeys) / sizeof(kSoundKeys[0]) == (size_t)SoundId::Count,
              "kSoundKeys must stay index-aligned with SoundId");

SoundDef g_Defs[(size_t)SoundId::Count];
const SoundDef kInvalid{};

AudioBus ParseBus(const std::string& s, const char* key)
{
    if (s == "sfx")     return AudioBus::Sfx;
    if (s == "ui")      return AudioBus::Ui;
    if (s == "music")   return AudioBus::Music;
    if (s == "ambient") return AudioBus::Ambient;
    if (s == "master")  return AudioBus::Master;
    // A typo'd bus must not silence the sound, but log it.
    DebugLog_Printf("audio", "catalog: '%s' has unknown bus '%s' - using sfx", key, s.c_str());
    return AudioBus::Sfx;
}

} // namespace

bool AudioCatalog_Load(const char* tomlPath, AudioFileExists exists)
{
    // g_Defs is untouched until the parse succeeds, so a malformed reload keeps
    // the catalog already loaded.
    toml::table tbl;
    try {
        tbl = toml::parse_file(tomlPath);
    } catch (const toml::parse_error& e) {
        DebugLog_Printf("audio", "catalog parse failed (%s): %s", tomlPath, e.description().data());
        return false;
    }

    // Staged and committed after the whole pass, so a reload is all-or-nothing.
    SoundDef staged[(size_t)SoundId::Count];

    int loaded = 0;
    for (size_t i = 0; i < (size_t)SoundId::Count; ++i) {
        const auto* node = tbl[kSoundKeys[i]].as_table();
        if (!node) {
            DebugLog_Printf("audio", "catalog: no table for '%s'", kSoundKeys[i]);
            continue;
        }

        SoundDef d{};
        if (const auto* arr = (*node)["files"].as_array()) {
            for (const auto& elem : *arr) {
                if (auto s = elem.value<std::string>()) {
                    // A missing wav drops one variant, not the catalog.
                    if (exists(*s)) d.files.push_back(*s);
                    else DebugLog_Printf("audio", "catalog: '%s' file missing: %s", kSoundKeys[i], s->c_str());
                }
            }
        }

        d.bus          = ParseBus((*node)["bus"].value_or<std::string>("sfx"), kSoundKeys[i]);
        d.stream       = (*node)["stream"].value_or(false);
        d.gainDb       = (*node)["gain_db"].value_or(0.0f);
        d.pitchCents   = (*node)["pitch_cents"].value_or(0.0f);
        d.maxInstances = (uint8_t)(*node)["max_instances"].value_or(4);
        d.priority     = (uint8_t)(*node)["priority"].value_or(128);
        d.minDistance  = (*node)["min_distance"].value_or(1.0f);
        d.maxDistance  = (*node)["max_distance"].value_or(60.0f);
        d.rolloff      = (*node)["rolloff"].value_or(1.0f);

        if (d.maxInstances == 0) d.maxInstances = 1;

        staged[i] = std::move(d);
        if (staged[i].IsValid()) ++loaded;
    }

    for (size_t i = 0; i < (size_t)SoundId::Count; ++i) g_Defs[i] = std::move(staged[i]);

    DebugLog_Printf("audio", "catalog: %d/%d entries loaded from %s",
                     loaded, (int)SoundId::Count, tomlPath);
    return loaded > 0;
}

const SoundDef& AudioCatalog_Get(SoundId id)
{
    const size_t i = (size_t)id;
    return (i < (size_t)SoundId::Count) ? g_Defs[i] : kInvalid;
}

const char* AudioCatalog_KeyOf(SoundId id)
{
    const size_t i = (size_t)id;
    return (i < (size_t)SoundId::Count) ? kSoundKeys[i] : "<invalid>";
}
