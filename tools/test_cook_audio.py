"""Focused offline tests for tools/cook_audio.py.

These tests never touch an audio device: they only transform WAV bytes and
compare the cooked header and raw PCM payload byte-for-byte.
"""
from __future__ import annotations

import os
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.dont_write_bytecode = True

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))

MAGIC = b"TOAUD001"
HEADER = struct.Struct("<8sIHHII")
HEADER_SIZE = 24
PCM_EXTENSIBLE_GUID = bytes.fromhex("0100000000001000800000aa00389b71")

CPP_HARNESS = r"""
#include "cooked_audio.h"
#include "miniaudio.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <vector>

static int failures = 0;

#define CHECK(cond) do { \
    if (!(cond)) { \
        std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        ++failures; \
    } \
} while (0)

static std::vector<unsigned char> ReadFile(const char* path)
{
    std::ifstream in(path, std::ios::binary);
    return std::vector<unsigned char>((std::istreambuf_iterator<char>(in)),
                                      std::istreambuf_iterator<char>());
}

static void PutU16(std::vector<unsigned char>& out, size_t off, unsigned value)
{
    out[off] = static_cast<unsigned char>(value);
    out[off + 1] = static_cast<unsigned char>(value >> 8);
}

static void PutU32(std::vector<unsigned char>& out, size_t off, uint32_t value)
{
    for (size_t i = 0; i < 4; ++i)
        out[off + i] = static_cast<unsigned char>(value >> (i * 8));
}

static std::vector<unsigned char> MakeCooked(uint32_t rate, uint16_t channels,
                                              uint16_t bits, uint32_t frames,
                                              const std::vector<unsigned char>& pcm)
{
    std::vector<unsigned char> out(CookedAudio::kHeaderBytes + pcm.size(), 0);
    std::memcpy(out.data(), CookedAudio::kMagic, sizeof(CookedAudio::kMagic));
    PutU32(out, 8, rate);
    PutU16(out, 12, channels);
    PutU16(out, 14, bits);
    PutU32(out, 16, frames);
    PutU32(out, 20, static_cast<uint32_t>(pcm.size()));
    std::memcpy(out.data() + CookedAudio::kHeaderBytes, pcm.data(), pcm.size());
    return out;
}

static void ParserTests()
{
    const std::vector<unsigned char> pcm = {0, 0, 1, 2, 3, 4, 5, 6};
    const std::vector<unsigned char> valid = MakeCooked(44100, 1, 16, 4, pcm);
    CookedAudio::Info info{};
    CHECK(!CookedAudio::IsCooked(nullptr, 0));
    CHECK(!CookedAudio::IsCooked(valid.data(), 7));
    CHECK(CookedAudio::IsCooked(valid.data(), valid.size()));
    CHECK(!CookedAudio::Parse(nullptr, 0, info));
    for (size_t n = 0; n < CookedAudio::kHeaderBytes; ++n)
        CHECK(!CookedAudio::Parse(valid.data(), n, info));
    CHECK(CookedAudio::Parse(valid.data(), valid.size(), info));
    CHECK(info.sampleRate == 44100);
    CHECK(info.channels == 1);
    CHECK(info.bitsPerSample == 16);
    CHECK(info.frameCount == 4);
    CHECK(info.pcmBytes == pcm.size());
    CHECK(info.pcm == valid.data() + CookedAudio::kHeaderBytes);
    CHECK(std::memcmp(info.pcm, pcm.data(), pcm.size()) == 0);

    std::vector<unsigned char> bad = valid;
    bad[0] = 'X';
    CHECK(!CookedAudio::IsCooked(bad.data(), bad.size()));
    CHECK(!CookedAudio::Parse(bad.data(), bad.size(), info));
    bad = valid;
    bad.pop_back();
    CHECK(!CookedAudio::Parse(bad.data(), bad.size(), info));
    bad = valid;
    bad.push_back(0);
    CHECK(!CookedAudio::Parse(bad.data(), bad.size(), info));

    struct Field { size_t off; uint32_t value; };
    const Field badFields[] = {
        {8, 0}, {8, CookedAudio::kMaxSampleRate + 1},
        {12, 0}, {12, CookedAudio::kMaxChannels + 1},
        {14, 0}, {14, 12}, {14, 64},
        {16, 0}, {16, 5}, {16, 0xFFFFFFFFu},
        {20, 0}, {20, 9}, {20, 0xFFFFFFFFu},
    };
    for (const Field& f : badFields) {
        bad = valid;
        if (f.off == 12 || f.off == 14) {
            PutU16(bad, f.off, f.value);
        } else {
            PutU32(bad, f.off, f.value);
        }
        CHECK(!CookedAudio::Parse(bad.data(), bad.size(), info));
    }
    CHECK(!CookedAudio::Parse(valid.data(), static_cast<size_t>(1) << 40, info));
}

static ma_format FormatForBits(uint16_t bits)
{
    switch (bits) {
    case 8:  return ma_format_u8;
    case 16: return ma_format_s16;
    case 24: return ma_format_s24;
    case 32: return ma_format_s32;
    default: return ma_format_unknown;
    }
}

static float ExpectedSample(uint16_t bits, const unsigned char* pcm, size_t index)
{
    switch (bits) {
    case 8:
        return static_cast<float>(pcm[index]) * (2.0f / 255.0f) - 1.0f;
    case 16: {
        int16_t v;
        std::memcpy(&v, pcm + index * 2, 2);
        return v / 32768.0f;
    }
    case 24: {
        int32_t v = static_cast<int32_t>(pcm[index * 3])
                  | (static_cast<int32_t>(pcm[index * 3 + 1]) << 8)
                  | (static_cast<int32_t>(static_cast<int8_t>(pcm[index * 3 + 2])) << 16);
        return v / 8388608.0f;
    }
    case 32: {
        int32_t v;
        std::memcpy(&v, pcm + index * 4, 4);
        return static_cast<float>(v / 2147483648.0);
    }
    default:
        return 0.0f;
    }
}

static bool CheckEngineLoop(const CookedAudio::Info& info, ma_uint32 flags)
{
    ma_engine_config engineConfig = ma_engine_config_init();
    engineConfig.noDevice = MA_TRUE;
    engineConfig.channels = info.channels;
    engineConfig.sampleRate = info.sampleRate;
    ma_engine engine{};
    if (ma_engine_init(&engineConfig, &engine) != MA_SUCCESS) return false;

    ma_audio_buffer_config bufferConfig = ma_audio_buffer_config_init(
        FormatForBits(info.bitsPerSample), info.channels, info.frameCount, info.pcm, nullptr);
    // miniaudio 0.11.25's config_init leaves sampleRate at 0.
    bufferConfig.sampleRate = info.sampleRate;
    ma_audio_buffer buffer{};
    bool bufferInited = ma_audio_buffer_init(&bufferConfig, &buffer) == MA_SUCCESS;
    ma_sound sound{};
    bool soundInited = false;
    bool ok = bufferInited;
    if (ok) {
        soundInited = ma_sound_init_from_data_source(&engine, &buffer, flags,
                                                     nullptr, &sound) == MA_SUCCESS;
        ok = soundInited;
    }
    if (ok) {
        ma_sound_set_looping(&sound, MA_TRUE);
        ok = ma_sound_start(&sound) == MA_SUCCESS;
    }
    if (ok) {
        const size_t checkFrames = static_cast<size_t>(info.frameCount) * 2 + 7;
        std::vector<float> rendered(checkFrames * info.channels, 0.0f);
        ma_uint64 framesRead = 0;
        ok = ma_engine_read_pcm_frames(&engine, rendered.data(), checkFrames, &framesRead) == MA_SUCCESS &&
             framesRead == checkFrames;
        // miniaudio's pitch/resampling path has one frame of startup latency.
        for (size_t f = 0; ok && f + 1 < checkFrames; ++f) {
            const size_t sourceFrame = f % info.frameCount;
            for (uint16_t c = 0; c < info.channels; ++c) {
                const float want = ExpectedSample(info.bitsPerSample, info.pcm,
                                                  sourceFrame * info.channels + c);
                const float got = rendered[(f + 1) * info.channels + c];
                if (std::fabs(got - want) > 2e-3f) {
                    ok = false;
                    break;
                }
            }
        }
    }
    if (soundInited) {
        ma_sound_stop(&sound);
        ma_sound_uninit(&sound);
    }
    if (bufferInited) ma_audio_buffer_uninit(&buffer);
    ma_engine_uninit(&engine);
    return ok;
}

static bool CheckEngineOneShot(const CookedAudio::Info& info)
{
    ma_engine_config engineConfig = ma_engine_config_init();
    engineConfig.noDevice = MA_TRUE;
    engineConfig.channels = info.channels;
    engineConfig.sampleRate = info.sampleRate;
    ma_engine engine{};
    if (ma_engine_init(&engineConfig, &engine) != MA_SUCCESS) return false;

    ma_audio_buffer_config bufferConfig = ma_audio_buffer_config_init(
        FormatForBits(info.bitsPerSample), info.channels, info.frameCount, info.pcm, nullptr);
    bufferConfig.sampleRate = info.sampleRate;
    ma_audio_buffer buffer{};
    bool bufferInited = ma_audio_buffer_init(&bufferConfig, &buffer) == MA_SUCCESS;
    ma_sound sound{};
    bool soundInited = false;
    bool ok = bufferInited;
    if (ok) {
        soundInited = ma_sound_init_from_data_source(
            &engine, &buffer, MA_SOUND_FLAG_NO_SPATIALIZATION, nullptr, &sound) == MA_SUCCESS;
        ok = soundInited;
    }
    if (ok) ok = ma_sound_start(&sound) == MA_SUCCESS;
    if (ok) {
        const size_t frames = static_cast<size_t>(info.frameCount) + 2048;
        std::vector<float> rendered(frames * info.channels, 0.0f);
        ma_uint64 framesRead = 0;
        ok = ma_engine_read_pcm_frames(&engine, rendered.data(), frames, &framesRead) == MA_SUCCESS;
        // The audio callback after the read marks at-end and stops the sound.
        if (ok) ok = ma_engine_read_pcm_frames(&engine, rendered.data(), frames, &framesRead) == MA_SUCCESS;
        if (ok) ok = ma_sound_is_playing(&sound) == MA_FALSE && ma_sound_at_end(&sound) == MA_TRUE;
    }
    if (soundInited) {
        ma_sound_stop(&sound);
        ma_sound_uninit(&sound);
    }
    if (bufferInited) ma_audio_buffer_uninit(&buffer);
    ma_engine_uninit(&engine);
    return ok;
}

static void FixtureTest(const char* cookedPath, const char* pcmPath,
                        uint32_t rate, uint16_t channels, uint16_t bits, uint32_t frames)
{
    const std::vector<unsigned char> cooked = ReadFile(cookedPath);
    const std::vector<unsigned char> expectedPcm = ReadFile(pcmPath);
    CookedAudio::Info info{};
    CHECK(CookedAudio::Parse(cooked.data(), cooked.size(), info));
    CHECK(info.sampleRate == rate);
    CHECK(info.channels == channels);
    CHECK(info.bitsPerSample == bits);
    CHECK(info.frameCount == frames);
    CHECK(info.pcmBytes == expectedPcm.size());
    CHECK(info.pcm && std::memcmp(info.pcm, expectedPcm.data(), expectedPcm.size()) == 0);

    ma_audio_buffer_config directConfig = ma_audio_buffer_config_init(
        FormatForBits(info.bitsPerSample), info.channels, info.frameCount, info.pcm, nullptr);
    directConfig.sampleRate = info.sampleRate;
    ma_audio_buffer direct{};
    CHECK(ma_audio_buffer_init(&directConfig, &direct) == MA_SUCCESS);
    ma_format gotFormat = ma_format_unknown;
    ma_uint32 gotChannels = 0, gotRate = 0;
    CHECK(ma_data_source_get_data_format(&direct, &gotFormat, &gotChannels, &gotRate,
                                         nullptr, 0) == MA_SUCCESS);
    CHECK(gotFormat == FormatForBits(info.bitsPerSample));
    CHECK(gotChannels == info.channels && gotRate == info.sampleRate);
    std::vector<unsigned char> out(expectedPcm.size());
    ma_uint64 got = 0;
    CHECK(ma_data_source_read_pcm_frames(&direct, out.data(), info.frameCount, &got) == MA_SUCCESS);
    CHECK(got == info.frameCount && out == expectedPcm);
    ma_data_source_set_looping(&direct, MA_TRUE);
    const size_t align = static_cast<size_t>(info.channels) * (info.bitsPerSample / 8);
    std::vector<unsigned char> loopOut(expectedPcm.size() * 2 + align);
    CHECK(ma_data_source_read_pcm_frames(&direct, loopOut.data(), info.frameCount * 2 + 1, &got) == MA_SUCCESS);
    CHECK(got == info.frameCount * 2 + 1);
    for (size_t f = 0; f < info.frameCount * 2 + 1; ++f) {
        CHECK(std::memcmp(loopOut.data() + f * align,
                          expectedPcm.data() + (f % info.frameCount) * align, align) == 0);
    }
    ma_audio_buffer_uninit(&direct);

    CHECK(CheckEngineLoop(info, MA_SOUND_FLAG_STREAM | MA_SOUND_FLAG_LOOPING |
                                MA_SOUND_FLAG_NO_SPATIALIZATION));
    CHECK(CheckEngineLoop(info, MA_SOUND_FLAG_DECODE | MA_SOUND_FLAG_NO_SPATIALIZATION));
    CHECK(CheckEngineOneShot(info));
}

int main(int argc, char** argv)
{
    ParserTests();
    if (argc == 7) {
        FixtureTest(argv[1], argv[2],
                    static_cast<uint32_t>(std::strtoul(argv[3], nullptr, 10)),
                    static_cast<uint16_t>(std::strtoul(argv[4], nullptr, 10)),
                    static_cast<uint16_t>(std::strtoul(argv[5], nullptr, 10)),
                    static_cast<uint32_t>(std::strtoul(argv[6], nullptr, 10)));
    } else if (argc != 1) {
        return 2;
    }
    if (failures != 0) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("cooked_audio C++ checks passed\n");
    return 0;
}
"""


def find_vcvars() -> Path | None:
    candidates = []
    vswhere = (Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)"))
               / "Microsoft Visual Studio/Installer/vswhere.exe")
    if vswhere.is_file():
        try:
            result = subprocess.run(
                [str(vswhere), "-latest", "-products", "*", "-requires",
                 "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
                 "-property", "installationPath"],
                stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, check=True, text=True)
            path = result.stdout.strip()
            if path:
                candidates.append(Path(path) / "VC/Auxiliary/Build/vcvars64.bat")
        except (OSError, subprocess.CalledProcessError):
            pass
    for base in (r"C:\Program Files\Microsoft Visual Studio",
                 r"C:\Program Files (x86)\Microsoft Visual Studio"):
        candidates.extend(sorted(Path(base).glob("*/*/VC/Auxiliary/Build/vcvars64.bat")))
    return next((path for path in candidates if path.is_file()), None)


def run_cl(args: list[str], cwd: Path) -> None:
    cl = shutil.which("cl")
    if cl:
        result = subprocess.run([cl, *args], cwd=cwd, stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, text=True)
    else:
        vcvars = find_vcvars()
        if vcvars is None:
            raise unittest.SkipTest("cl.exe not found; run from a Windows x64 developer prompt")
        quoted = " ".join(f'"{arg}"' if " " in arg else arg for arg in args)
        batch = cwd / "run_cl.bat"
        batch.write_text(
            f'@echo off\r\ncall "{vcvars}" >nul 2>&1\r\nif errorlevel 1 exit /b 1\r\n'
            f"cl {quoted}\r\n", encoding="ascii")
        result = subprocess.run(["cmd.exe", "/d", "/c", str(batch)], cwd=cwd,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if result.returncode != 0:
        raise AssertionError(f"cl failed ({result.returncode}):\n{result.stdout}")


def chunk(chunk_id: bytes, payload: bytes) -> bytes:
    return chunk_id + struct.pack("<I", len(payload)) + payload + (b"\0" if len(payload) & 1 else b"")


def fmt_payload(sample_rate: int, channels: int, bits: int, *,
                format_tag: int = 1, block_align: int | None = None,
                byte_rate: int | None = None) -> bytes:
    if block_align is None:
        block_align = channels * (bits // 8)
    if byte_rate is None:
        byte_rate = sample_rate * block_align
    body = struct.pack("<HHIIHH", format_tag, channels, sample_rate, byte_rate, block_align, bits)
    if format_tag == 0xFFFE:
        body += struct.pack("<HHI", 22, bits, 0) + PCM_EXTENSIBLE_GUID
    return body


def make_wav(pcm: bytes, *, sample_rate: int = 44100, channels: int = 1, bits: int = 16,
             before: list[tuple[bytes, bytes]] | None = None,
             after: list[tuple[bytes, bytes]] | None = None,
             fmt: bytes | None = None,
             riff_size: int | None = None) -> bytes:
    if fmt is None:
        fmt = fmt_payload(sample_rate, channels, bits)
    body = b"WAVE"
    for chunk_id, payload in before or []:
        body += chunk(chunk_id, payload)
    body += chunk(b"fmt ", fmt)
    body += chunk(b"data", pcm)
    for chunk_id, payload in after or []:
        body += chunk(chunk_id, payload)
    if riff_size is None:
        riff_size = len(body)
    return b"RIFF" + struct.pack("<I", riff_size) + body


def parse_cooked(data: bytes) -> tuple[int, int, int, int, int, bytes]:
    assert data[:8] == MAGIC, data[:8]
    magic, rate, channels, bits, frames, data_bytes = HEADER.unpack_from(data, 0)
    assert magic == MAGIC
    assert len(data) == HEADER_SIZE + data_bytes
    return rate, channels, bits, frames, data_bytes, data[HEADER_SIZE:]


class CookedAudioCppTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls._tmp = tempfile.TemporaryDirectory()
        workdir = cls.workdir = Path(cls._tmp.name)
        try:
            source = workdir / "cooked_audio_test.cpp"
            source.write_text(CPP_HARNESS, encoding="utf-8")
            miniaudio_obj = workdir / "miniaudio_impl.obj"
            run_cl(["/nologo", "/c", "/EHsc", "/std:c++17", "/W0",
                    "/I" + str(ROOT / "ThirdParty" / "miniaudio"),
                    str(ROOT / "Audio" / "miniaudio_impl.cpp"),
                    "/Fo:" + str(miniaudio_obj)], workdir)
            cls.exe = workdir / "cooked_audio_test.exe"
            run_cl(["/nologo", "/EHsc", "/std:c++17", "/W4", "/WX",
                    "/I" + str(ROOT / "Audio"),
                    "/I" + str(ROOT / "ThirdParty" / "miniaudio"),
                    str(source), str(miniaudio_obj), "/Fe:" + str(cls.exe)], workdir)
        except Exception:
            cls._tmp.cleanup()
            raise

    @classmethod
    def tearDownClass(cls):
        cls._tmp.cleanup()

    def run_exe(self, *args):
        return subprocess.run([str(self.exe), *map(str, args)], cwd=self.workdir,
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)

    def test_cpp_parser_rejects_malformed_headers(self):
        result = self.run_exe()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("passed", result.stdout)

    def test_cpp_memory_data_source_matches_python_pcm_and_loops(self):
        import cook_audio

        values24 = [-8388608, 8388607, -1, 0, 123456, -654321]
        cases = [
            ("u8", 8000, 1, 8, bytes([0, 1, 64, 127, 128, 129, 200, 255])),
            ("s16", 44100, 2, 16,
             struct.pack("<8h", 0, 1000, -1000, 32767, -32768, 12345, -12345, 42)),
            ("s24", 48000, 1, 24,
             b"".join((v & 0xFFFFFF).to_bytes(3, "little") for v in values24)),
            ("s32", 96000, 2, 32,
             struct.pack("<4i", -2147483648, -1, 0, 2147483647)),
        ]
        for name, rate, channels, bits, pcm in cases:
            with self.subTest(name=name):
                raw = make_wav(pcm, sample_rate=rate, channels=channels, bits=bits)
                cooked = cook_audio.cook_audio(raw)
                cooked_path = self.workdir / (name + ".toaud")
                pcm_path = self.workdir / (name + ".pcm")
                cooked_path.write_bytes(cooked)
                pcm_path.write_bytes(pcm)
                frames = len(pcm) // (channels * (bits // 8))
                result = self.run_exe(cooked_path, pcm_path, rate, channels, bits, frames)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                self.assertIn("passed", result.stdout)

    def test_audio_backend_compiles_with_w4_wx(self):
        run_cl(["/nologo", "/c", "/EHsc", "/std:c++17", "/W4", "/WX",
                "/I" + str(ROOT / "Audio"), "/I" + str(ROOT / "Core"),
                "/I" + str(ROOT / "ThirdParty" / "miniaudio"),
                str(ROOT / "Audio" / "audio_backend_miniaudio.cpp"),
                "/Fo:" + str(self.workdir / "audio_backend_miniaudio.obj")], self.workdir)


class CookAudioTests(unittest.TestCase):
    def test_cooks_pcm_losslessly_without_wav_metadata(self):
        import cook_audio

        pcm = struct.pack("<6h", -32768, -1, 0, 1, 12345, 32767)
        raw = make_wav(
            pcm,
            sample_rate=44100,
            channels=1,
            bits=16,
            before=[(b"LIST", b"INFOmetadata")],
            after=[(b"JUNK", b"ignored")],
        )

        cooked = cook_audio.cook_audio(raw)

        self.assertEqual(cooked[:8], MAGIC)
        self.assertLess(len(cooked), len(raw))
        self.assertNotIn(b"LIST", cooked)
        self.assertNotIn(b"INFOmetadata", cooked)
        rate, channels, bits, frames, data_bytes, payload = parse_cooked(cooked)
        self.assertEqual((rate, channels, bits, frames, data_bytes),
                         (44100, 1, 16, 6, len(pcm)))
        self.assertEqual(payload, pcm)
        self.assertEqual(cook_audio.cook_audio(raw), cooked)

    def test_preserves_all_supported_pcm_widths_channels_and_rates(self):
        import cook_audio

        cases = [
            (8000, 1, 8, bytes([0, 1, 127, 128, 254, 255])),
            (44100, 2, 16, struct.pack("<4h", -32768, 0, 1234, 32767)),
            (48000, 1, 24, b"\x00\x00\x80\xff\xff\x7f\x01\x00\x00\x00\x00\x00"),
            (96000, 2, 32, struct.pack("<4i", -2147483648, -1, 0, 2147483647)),
        ]
        for rate, channels, bits, pcm in cases:
            with self.subTest(rate=rate, channels=channels, bits=bits):
                raw = make_wav(pcm, sample_rate=rate, channels=channels, bits=bits)
                out = cook_audio.cook_audio(raw)
                got_rate, got_channels, got_bits, frames, data_bytes, payload = parse_cooked(out)
                self.assertEqual(got_rate, rate)
                self.assertEqual(got_channels, channels)
                self.assertEqual(got_bits, bits)
                self.assertEqual(frames, len(pcm) // (channels * (bits // 8)))
                self.assertEqual(data_bytes, len(pcm))
                self.assertEqual(payload, pcm)

    def test_accepts_pcm_extensible_and_odd_sized_chunks(self):
        import cook_audio

        pcm = struct.pack("<2h", 123, -456)
        raw = make_wav(
            pcm,
            sample_rate=22050,
            channels=1,
            bits=16,
            before=[(b"JUNK", b"abc")],
            fmt=fmt_payload(22050, 1, 16, format_tag=0xFFFE),
        )
        out = cook_audio.cook_audio(raw)
        rate, channels, bits, frames, _, payload = parse_cooked(out)
        self.assertEqual((rate, channels, bits, frames, payload),
                         (22050, 1, 16, 2, pcm))

    def test_odd_sized_pcm_data_drops_riff_padding(self):
        import cook_audio

        pcm = bytes([10, 20, 30])
        raw = make_wav(pcm, sample_rate=8000, channels=1, bits=8)
        self.assertEqual(raw[-1], 0)  # RIFF pad byte after the 3-byte data chunk
        out = cook_audio.cook_audio(raw)
        rate, channels, bits, frames, data_bytes, payload = parse_cooked(out)
        self.assertEqual((rate, channels, bits, frames, data_bytes, payload),
                         (8000, 1, 8, 3, 3, pcm))

    def test_rejects_invalid_or_non_pcm_inputs(self):
        import cook_audio

        pcm16 = struct.pack("<2h", 1, 2)
        good = make_wav(pcm16)
        cases = {
            "empty": b"",
            "short": b"RIFF",
            "not-riff": b"RIFX" + good[4:],
            "not-wave": good[:8] + b"AVI " + good[12:],
            "riff-size-too-small": make_wav(pcm16, riff_size=len(good) - 9),
            "riff-size-too-large": make_wav(pcm16, riff_size=len(good) - 7),
            "trailing-byte": good + b"x",
            "truncated-chunk": good[:-1],
            "missing-fmt": b"RIFF" + struct.pack("<I", 4 + 8 + len(pcm16)) + b"WAVE" + chunk(b"data", pcm16),
            "missing-data": b"RIFF" + struct.pack("<I", 4 + 8 + 16) + b"WAVE" + chunk(b"fmt ", fmt_payload(44100, 1, 16)),
            "short-fmt": make_wav(pcm16, fmt=b"\x01\x00\x01\x00"),
            "duplicate-fmt": make_wav(pcm16, before=[(b"fmt ", fmt_payload(44100, 1, 16))]),
            "duplicate-data": make_wav(pcm16, after=[(b"data", pcm16)]),
            "zero-data": make_wav(b""),
            "unaligned-data": make_wav(b"\x01\x02\x03"),
            "float-pcm": make_wav(pcm16, fmt=fmt_payload(44100, 1, 16, format_tag=3)),
            "adpcm": make_wav(pcm16, fmt=fmt_payload(44100, 1, 16, format_tag=2)),
            "bad-extensible-guid": make_wav(
                pcm16,
                fmt=fmt_payload(44100, 1, 16, format_tag=0xFFFE)[:-16] + b"x" * 16,
            ),
            "zero-channels": make_wav(pcm16, channels=0, fmt=fmt_payload(44100, 0, 16, block_align=0, byte_rate=0)),
            "too-many-channels": make_wav(
                pcm16, channels=255,
                fmt=fmt_payload(44100, 255, 16, block_align=0, byte_rate=0),
            ),
            "zero-rate": make_wav(pcm16, fmt=fmt_payload(0, 1, 16, block_align=2, byte_rate=0)),
            "huge-rate": make_wav(pcm16, fmt=fmt_payload(1_000_001, 1, 16, block_align=2, byte_rate=2_000_002)),
            "zero-bits": make_wav(pcm16, fmt=fmt_payload(44100, 1, 0, block_align=0, byte_rate=0)),
            "bad-bits": make_wav(pcm16, fmt=fmt_payload(44100, 1, 12, block_align=2, byte_rate=88200)),
            "bad-block-align": make_wav(pcm16, fmt=fmt_payload(44100, 1, 16, block_align=4, byte_rate=176400)),
            "bad-byte-rate": make_wav(pcm16, fmt=fmt_payload(44100, 1, 16, block_align=2, byte_rate=44100)),
        }
        for name, raw in cases.items():
            with self.subTest(case=name):
                with self.assertRaises(ValueError):
                    cook_audio.cook_audio(raw)

        for bad in (None, "not bytes", 123):
            with self.subTest(value=bad):
                with self.assertRaises(TypeError):
                    cook_audio.cook_audio(bad)  # type: ignore[arg-type]
        self.assertEqual(cook_audio.cook_audio(bytearray(good)),
                         cook_audio.cook_audio(good))

    def test_real_licensed_wav_if_present(self):
        audio_dir = ROOT.parent / "game_assets" / "resource" / "audio"
        if not audio_dir.is_dir():
            self.skipTest("private game_assets checkout not present")
        import cook_audio

        paths = sorted(audio_dir.rglob("*.wav"))
        if not paths:
            self.skipTest("private game_assets has no WAV files")
        for path in paths:
            with self.subTest(path=path.name):
                raw = path.read_bytes()
                out = cook_audio.cook_audio(raw)
                pos = 12
                pcm = b""
                while pos + 8 <= len(raw):
                    chunk_id = raw[pos:pos + 4]
                    (chunk_size,) = struct.unpack_from("<I", raw, pos + 4)
                    start = pos + 8
                    if chunk_id == b"data":
                        pcm = raw[start:start + chunk_size]
                    pos = start + chunk_size + (chunk_size & 1)
                rate, channels, bits, frames, got_bytes, payload = parse_cooked(out)
                self.assertEqual(rate, 44100)
                self.assertEqual(bits, 16)
                self.assertIn(channels, (1, 2))
                self.assertEqual(frames * channels * 2, got_bytes)
                self.assertEqual(got_bytes, len(pcm))
                self.assertEqual(payload, pcm)


if __name__ == "__main__":
    unittest.main(verbosity=2)
