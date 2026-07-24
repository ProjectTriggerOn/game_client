#pragma once
// Opens catalog sounds from loose files or bytes read through AssetFiles, and
// owns the data source that backs the sound node.
#include "asset_files.h"
#include "cooked_audio.h"
#include "miniaudio.h"

namespace AudioAssetIo {

inline bool Packed()
{
    return AssetFiles::Mounted();
}

struct Source {
    // The sound node reads through the decoder or buffer; Uninit runs after
    // ma_sound_uninit so the source and packedBytes outlive the node.
    ma_decoder decoder{};
    ma_audio_buffer audioBuffer{};
    AssetFiles::Bytes packedBytes;
    bool decoderInited = false;
    bool bufferInited = false;

    void Uninit()
    {
        if (bufferInited) {
            ma_audio_buffer_uninit(&audioBuffer);
            audioBuffer = ma_audio_buffer{};
            bufferInited = false;
        }
        if (decoderInited) {
            ma_decoder_uninit(&decoder);
            decoder = ma_decoder{};
            decoderInited = false;
        }
        AssetFiles::Bytes().swap(packedBytes);
    }

    static ma_format FormatForPcmBits(uint16_t bits)
    {
        switch (bits) {
        case 8:  return ma_format_u8;
        case 16: return ma_format_s16;
        case 24: return ma_format_s24;
        case 32: return ma_format_s32;
        default: return ma_format_unknown;
        }
    }

    ma_result InitFromFile(ma_engine* engine, const char* file, ma_uint32 flags,
                           ma_sound_group* group, ma_fence* fence, ma_sound* sound)
    {
        if (!AssetFiles::Mounted())
            return ma_sound_init_from_file(engine, file, flags, group, fence, sound);

        if (!AssetFiles::Read(file, packedBytes) || packedBytes.empty()) {
            Uninit();
            return MA_ERROR;
        }
        const unsigned char* packed = packedBytes.data();
        const size_t packedSize = packedBytes.size();
        if (CookedAudio::IsCooked(packed, packedSize)) {
            CookedAudio::Info info;
            ma_format format = ma_format_unknown;
            if (CookedAudio::Parse(packed, packedSize, info))
                format = FormatForPcmBits(info.bitsPerSample);
            if (format == ma_format_unknown) {
                Uninit();
                return MA_ERROR;
            }
            ma_audio_buffer_config bufferConfig = ma_audio_buffer_config_init(
                format, info.channels, info.frameCount, info.pcm, nullptr);
            // miniaudio 0.11.25's config_init leaves sampleRate at 0; without
            // it the sound plays at the wrong rate.
            bufferConfig.sampleRate = info.sampleRate;
            if (ma_audio_buffer_init(&bufferConfig, &audioBuffer) != MA_SUCCESS) {
                Uninit();
                return MA_ERROR;
            }
            bufferInited = true;
            const ma_result result = ma_sound_init_from_data_source(
                engine, &audioBuffer, flags, group, sound);
            if (result != MA_SUCCESS) {
                Uninit();
                return result;
            }
            return MA_SUCCESS;
        }

        // TRIGPAK1 packs still store WAV entries; keep decoding them.
        const ma_decoder_config decoderConfig = ma_decoder_config_init_default();
        if (ma_decoder_init_memory(packed, packedSize, &decoderConfig, &decoder) != MA_SUCCESS) {
            Uninit();
            return MA_ERROR;
        }
        decoderInited = true;
        const ma_result result = ma_sound_init_from_data_source(
            engine, &decoder, flags, group, sound);
        if (result != MA_SUCCESS) {
            Uninit();
            return result;
        }
        return MA_SUCCESS;
    }
};

} // namespace AudioAssetIo
