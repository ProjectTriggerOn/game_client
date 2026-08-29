#pragma once
// Game-facing audio facade. Must not leak the backend (no ma_* types, no
// <miniaudio.h>), so swapping backends touches only audio_backend_miniaudio.cpp.
#include <DirectXMath.h>
#include <cstdint>

// Each value maps to a same-named table in config/audio_catalog.toml via
// kSoundKeys[] in audio_catalog.cpp; keep the two in the same order.
enum class SoundId : uint16_t {
    WeaponFire,
    WeaponFireEmpty,
    WeaponReload,
    WeaponReloadEmpty,
    Footstep,
    JumpStart,
    JumpLand,
    Hitmarker,
    TakeDamage,
    Death,
    KillConfirm,
    AdsIn,
    AdsOut,
    UiClick,
    AmbientLoop,
    Count
};

// Master is the engine's own volume; the other buses are sound groups under it.
// Volumes come from config.toml [audio].
enum class AudioBus : uint8_t { Master, Sfx, Ui, Music, Ambient, Count };
