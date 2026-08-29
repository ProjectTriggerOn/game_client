#pragma once
// Seam between the facade and the audio library. Free of ma_* types so another
// backend is just another audio_backend_*.cpp against this header.
#include "audio.h"

namespace AudioBackend {

bool Initialize();     // false => the facade goes silent-degraded
void Finalize();

void ReclaimVoices();                            // frame start: free finished one-shots
void SetListener(const AudioListener& listener); // after the scene update: move the ears

// world == nullptr means play 2D.
void     PlayOneShot(SoundId id, const DirectX::XMFLOAT3* world, float gainScale);
uint32_t PlayLoop   (SoundId id, const DirectX::XMFLOAT3* world);   // 0 = failed
void     StopLoop   (uint32_t handleBits);
void     SetLoopPosition(uint32_t handleBits, const DirectX::XMFLOAT3& world);

void SetBusVolume(AudioBus bus, float linear01);

int ActiveVoiceCount();   // debug panel

} // namespace AudioBackend
