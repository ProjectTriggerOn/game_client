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
    WeaponTakeOut,
    Footstep,
    JumpStart,
    JumpLand,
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

// Fed from the camera each frame.
struct AudioListener {
    DirectX::XMFLOAT3 position;
    DirectX::XMFLOAT3 front;
    DirectX::XMFLOAT3 up;
};

// Index + generation, for looping sounds only. The generation makes a stale
// handle (e.g. one held across a scene change after its slot was recycled) a
// no-op instead of a write into whatever now occupies the slot.
struct AudioHandle {
    uint32_t bits = 0;
    bool IsValid() const { return bits != 0; }
};

void Audio_Initialize();
void Audio_Finalize();

// Reclaims voices whose one-shots finished. Call first in the frame, before any
// Audio_Play*, or last frame's finished sounds count against this frame's voice
// budget and a live one gets dropped.
void Audio_BeginFrame();

// Call after the scene update so spatialisation uses this frame's camera.
void Audio_SetListener(const AudioListener& listener);

void        Audio_PlayOneShot  (SoundId id, float gainScale = 1.0f);
void        Audio_PlayOneShotAt(SoundId id, const DirectX::XMFLOAT3& world, float gainScale = 1.0f);
AudioHandle Audio_PlayLoop     (SoundId id, const DirectX::XMFLOAT3* world = nullptr);
void        Audio_StopLoop     (AudioHandle h);
void        Audio_SetLoopPosition(AudioHandle h, const DirectX::XMFLOAT3& world);
void        Audio_SetBusVolume (AudioBus bus, float linear01);

// False in silent-degraded mode (no device, empty catalog). Callers need not
// check, since every Audio_* call is then a no-op; the debug panel reports it.
bool Audio_IsAvailable();

// Debug readout: voices allocated across all pools.
int Audio_ActiveVoiceCount();
