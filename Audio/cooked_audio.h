#pragma once
// Parser for the TOAUD001 cooked PCM payload produced by tools/cook_audio.py.
// Kept header-only and free of miniaudio types so the format can be tested
// offline without a device.
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace CookedAudio {

// Layout (all integers little-endian):
//   0..7   "TOAUD001"
//   8..11  sample rate (uint32)
//   12..13 channels (uint16)
//   14..15 bits per sample: 8, 16, 24 or 32 (uint16)
//   16..19 PCM frame count (uint32)
//   20..23 PCM payload bytes (uint32)
//   24..   raw interleaved PCM, no RIFF/WAV chunks
inline constexpr char     kMagic[8]        = {'T', 'O', 'A', 'U', 'D', '0', '0', '1'};
inline constexpr size_t   kHeaderBytes     = 24;
inline constexpr uint32_t kMaxSampleRate   = 1000000;
inline constexpr uint16_t kMaxChannels     = 254;

struct Info {
    const unsigned char* pcm           = nullptr;
    size_t               pcmBytes      = 0;
    uint32_t             sampleRate    = 0;
    uint16_t             channels      = 0;
    uint16_t             bitsPerSample = 0;
    uint32_t             frameCount    = 0;
};

inline uint16_t ReadU16(const unsigned char* p)
{
    return static_cast<uint16_t>(static_cast<uint16_t>(p[0]) |
                                 (static_cast<uint16_t>(p[1]) << 8));
}

inline uint32_t ReadU32(const unsigned char* p)
{
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

inline bool IsCooked(const unsigned char* data, size_t size)
{
    return data != nullptr && size >= sizeof(kMagic) &&
           std::memcmp(data, kMagic, sizeof(kMagic)) == 0;
}

// Returns false and clears out for malformed or inconsistent payloads.
inline bool Parse(const unsigned char* data, size_t size, Info& out)
{
    out = Info{};
    if (!IsCooked(data, size) || size < kHeaderBytes) return false;

    const unsigned char* p = data + sizeof(kMagic);
    const uint32_t sampleRate    = ReadU32(p);
    const uint16_t channels      = ReadU16(p + 4);
    const uint16_t bitsPerSample = ReadU16(p + 6);
    const uint32_t frameCount    = ReadU32(p + 8);
    const uint32_t dataBytes     = ReadU32(p + 12);

    if (sampleRate == 0 || sampleRate > kMaxSampleRate) return false;
    if (channels == 0 || channels > kMaxChannels) return false;

    uint32_t bytesPerSample = 0;
    switch (bitsPerSample) {
    case 8:  bytesPerSample = 1; break;
    case 16: bytesPerSample = 2; break;
    case 24: bytesPerSample = 3; break;
    case 32: bytesPerSample = 4; break;
    default: return false;
    }

    if (frameCount == 0 || dataBytes == 0) return false;
    const uint64_t blockAlign = static_cast<uint64_t>(channels) * bytesPerSample;
    if (static_cast<uint64_t>(frameCount) * blockAlign != dataBytes) return false;
    if (size - kHeaderBytes != static_cast<size_t>(dataBytes)) return false;

    out.pcm           = data + kHeaderBytes;
    out.pcmBytes      = static_cast<size_t>(dataBytes);
    out.sampleRate    = sampleRate;
    out.channels      = channels;
    out.bitsPerSample = bitsPerSample;
    out.frameCount    = frameCount;
    return true;
}

} // namespace CookedAudio
