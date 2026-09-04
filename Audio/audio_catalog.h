#pragma once
// SoundId -> files + playback parameters, from config/audio_catalog.toml.
// Developer data, kept apart from the player-facing volumes in config.toml.
#include "audio.h"
#include <filesystem>
#include <string>
#include <vector>

struct SoundDef {
    std::vector<std::string> files;          // variants; one is picked at random per play
    AudioBus bus          = AudioBus::Sfx;

    // Stream from disk instead of holding decoded PCM. Only for long beds like
    // the ~9 MB ambient loop; one-shots must start instantly.
    bool     stream       = false;

    // No `spatial` or `loop` flag: the call site decides (PlayOneShot vs
    // PlayOneShotAt, PlayLoop), so a catalog copy would be ignored.
    float    gainDb       = 0.0f;
    float    pitchCents   = 0.0f;            // +/- random range, 0 = no randomisation
    uint8_t  maxInstances = 4;               // concurrent voices before stealing kicks in
    uint8_t  priority     = 128;             // higher survives; ties steal the oldest
    float    minDistance  = 1.0f;            // metres; no attenuation closer than this
    float    maxDistance  = 60.0f;
    float    rolloff      = 1.0f;

    bool IsValid() const { return !files.empty(); }
};

// Returns false if the file is missing or unparseable. Entries that fail
// validation are left invalid (empty files); the rest still load.
using AudioFileExists = bool (*)(const std::filesystem::path&);
bool AudioCatalog_Load(const char* tomlPath, AudioFileExists exists = std::filesystem::exists);

const SoundDef& AudioCatalog_Get(SoundId id);

// The TOML table name, for log lines.
const char* AudioCatalog_KeyOf(SoundId id);
