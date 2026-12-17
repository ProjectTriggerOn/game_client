#!/usr/bin/env python3
"""Cook a PCM WAV into the compact TOAUD001 format used by packed audio.

The cooked blob is a fixed little-endian header followed by the original
interleaved PCM bytes, copied losslessly with all RIFF/WAV chunks stripped:

    offset  size  field
    0       8     ASCII magic "TOAUD001"
    8       4     sample rate in Hz (uint32)
    12      2     channel count (uint16)
    14      2     bits per sample: 8, 16, 24 or 32 (uint16)
    16      4     PCM frame count (uint32)
    20      4     PCM payload bytes (uint32)
    24      ...   interleaved little-endian PCM payload

Only PCM WAV (including WAVE_FORMAT_EXTENSIBLE with the PCM subformat) is
accepted. Floating-point, compressed, malformed and empty inputs raise
ValueError.
"""
from __future__ import annotations

import struct

MAGIC = b"TOAUD001"
HEADER_STRUCT = struct.Struct("<8sIHHII")
HEADER_SIZE = HEADER_STRUCT.size

MAX_SAMPLE_RATE = 1_000_000
MAX_CHANNELS = 254
SUPPORTED_BITS = (8, 16, 24, 32)
PCM_FORMAT_TAG = 1
EXTENSIBLE_FORMAT_TAG = 0xFFFE
PCM_EXTENSIBLE_GUID = bytes.fromhex("0100000000001000800000aa00389b71")

_U16 = struct.Struct("<H")
_U32 = struct.Struct("<I")
_FMT = struct.Struct("<HHIIHH")


def _parse_fmt(payload: memoryview) -> tuple[int, int, int, int]:
    if len(payload) < 16:
        raise ValueError("WAV fmt chunk is too short")
    format_tag, channels, sample_rate, byte_rate, block_align, bits = _FMT.unpack_from(payload, 0)

    if format_tag == PCM_FORMAT_TAG:
        pass
    elif format_tag == EXTENSIBLE_FORMAT_TAG:
        if len(payload) < 40:
            raise ValueError("WAVE_FORMAT_EXTENSIBLE fmt chunk is too short")
        cb_size = _U16.unpack_from(payload, 16)[0]
        valid_bits = _U16.unpack_from(payload, 18)[0]
        if cb_size < 22 or 18 + cb_size > len(payload):
            raise ValueError("WAVE_FORMAT_EXTENSIBLE fmt chunk has an invalid extension")
        if bytes(payload[24:40]) != PCM_EXTENSIBLE_GUID:
            raise ValueError("WAVE_FORMAT_EXTENSIBLE subformat is not PCM")
        if valid_bits > bits:
            raise ValueError("WAVE_FORMAT_EXTENSIBLE valid bits exceed bits per sample")
    else:
        raise ValueError(f"unsupported WAV format tag {format_tag}; PCM is required")

    if not 1 <= channels <= MAX_CHANNELS:
        raise ValueError(f"invalid channel count {channels}")
    if not 1 <= sample_rate <= MAX_SAMPLE_RATE:
        raise ValueError(f"invalid sample rate {sample_rate}")
    if bits not in SUPPORTED_BITS:
        raise ValueError(f"unsupported PCM bits per sample {bits}")

    expected_align = channels * (bits // 8)
    if block_align != expected_align:
        raise ValueError(
            f"invalid block alignment {block_align}; expected {expected_align}"
        )
    expected_rate = sample_rate * block_align
    if byte_rate != expected_rate:
        raise ValueError(f"invalid byte rate {byte_rate}; expected {expected_rate}")
    return sample_rate, channels, bits, block_align


def cook_audio(raw: bytes) -> bytes:
    """Return a TOAUD001 blob for a PCM WAV byte string."""
    if not isinstance(raw, (bytes, bytearray, memoryview)):
        raise TypeError("cook_audio expects a bytes-like object")
    data = bytes(raw)
    if len(data) < 12:
        raise ValueError("input is too short to be a WAV file")
    if data[:4] != b"RIFF" or data[8:12] != b"WAVE":
        raise ValueError("input is not a RIFF/WAVE file")

    riff_size = _U32.unpack_from(data, 4)[0]
    if riff_size != len(data) - 8:
        raise ValueError(
            f"RIFF size {riff_size} does not match file size {len(data)}"
        )

    view = memoryview(data)
    pos = 12
    fmt: tuple[int, int, int, int] | None = None
    pcm: memoryview | None = None
    while pos < len(data):
        if pos + 8 > len(data):
            raise ValueError("truncated WAV chunk header")
        chunk_id = data[pos:pos + 4]
        chunk_size = _U32.unpack_from(data, pos + 4)[0]
        payload_start = pos + 8
        payload_end = payload_start + chunk_size
        if payload_end > len(data):
            raise ValueError(f"truncated WAV chunk {chunk_id!r}")
        padded_end = payload_end + (chunk_size & 1)
        if padded_end > len(data):
            raise ValueError(f"missing padding byte after WAV chunk {chunk_id!r}")

        payload = view[payload_start:payload_end]
        if chunk_id == b"fmt ":
            if fmt is not None:
                raise ValueError("duplicate WAV fmt chunk")
            fmt = _parse_fmt(payload)
        elif chunk_id == b"data":
            if pcm is not None:
                raise ValueError("duplicate WAV data chunk")
            pcm = payload
        pos = padded_end

    if fmt is None:
        raise ValueError("WAV is missing a fmt chunk")
    if pcm is None or len(pcm) == 0:
        raise ValueError("WAV is missing PCM data")

    sample_rate, channels, bits, block_align = fmt
    if len(pcm) % block_align:
        raise ValueError(
            f"PCM data size {len(pcm)} is not a multiple of frame size {block_align}"
        )
    frames = len(pcm) // block_align
    if frames == 0 or frames > 0xFFFFFFFF or len(pcm) > 0xFFFFFFFF:
        raise ValueError("PCM payload is too large for TOAUD001")

    header = HEADER_STRUCT.pack(MAGIC, sample_rate, channels, bits, frames, len(pcm))
    return header + bytes(pcm)
