#!/usr/bin/env python3
"""Cook PNG/JPEG textures into the metadata-free TOTEX001 format.

TOTEX001 layout (all integers little-endian):

    offset  size  field
    0       8     ASCII magic "TOTEX001"
    8       4     width in pixels (1..16384)
    12      4     height in pixels (1..16384)
    16      4     pixel data size in bytes (width * height * 4)
    20      1     flags: bit 0 = sRGB colour space, bits 1..7 zero
    21      3     reserved, zero
    24      N     decoded RGBA8 pixels, row-major, top row first, no padding

Only the decoded pixels and the colour-space decision survive; PNG/JPEG
metadata (XMP, ICC, EXIF, DPI, colour chunks, thumbnails) is discarded. The
sRGB bit reproduces WICTextureLoader11's default metadata check: PNG files
with an sRGB chunk or gAMA == 45455, and other formats whose EXIF Exif-IFD
ColorSpace (0xA001) is 1, are created as R8G8B8A8_UNORM_SRGB; everything else
stays R8G8B8A8_UNORM.
"""
from __future__ import annotations

import io
import struct

from PIL import Image

MAGIC = b"TOTEX001"
HEADER = struct.Struct("<8sIIIB3x")
FLAG_SRGB = 0x01
MAX_DIMENSION = 16384

_PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"
_EXIF_IFD = 0x8769
_EXIF_COLOR_SPACE = 0xA001
_SRGB_GAMMA = 45455


def _png_is_srgb(raw: bytes) -> bool:
    """Match WIC's PNG metadata query: sRGB chunk, else gAMA == 45455."""
    if not raw.startswith(_PNG_SIGNATURE):
        return False
    pos = len(_PNG_SIGNATURE)
    has_srgb = False
    gamma = None
    while pos + 12 <= len(raw):
        length = struct.unpack_from(">I", raw, pos)[0]
        kind = raw[pos + 4:pos + 8]
        data_start = pos + 8
        data_end = data_start + length
        if data_end + 4 > len(raw):
            break
        if kind == b"sRGB" and length == 1:
            has_srgb = True
        elif kind == b"gAMA" and length == 4 and gamma is None:
            gamma = struct.unpack_from(">I", raw, data_start)[0]
        if kind == b"IEND":
            break
        pos = data_end + 4
    return has_srgb or gamma == _SRGB_GAMMA


def _is_srgb(image: Image.Image, raw: bytes) -> bool:
    if image.format == "PNG":
        return _png_is_srgb(raw)
    # Metadata is optional; WIC treats an unreadable query as non-sRGB.
    try:
        exif_ifd = image.getexif().get_ifd(_EXIF_IFD)
        return exif_ifd.get(_EXIF_COLOR_SPACE) == 1
    except Exception:
        return False


def cook_texture(raw: bytes) -> bytes:
    """Decode an image and return its TOTEX001 representation.

    Raises TypeError for non-bytes input, ValueError for undecodable data or
    dimensions outside 1..MAX_DIMENSION.
    """
    if not isinstance(raw, (bytes, bytearray, memoryview)):
        raise TypeError("cook_texture expects bytes")
    raw = bytes(raw)
    if not raw:
        raise ValueError("empty image data")
    try:
        image = Image.open(io.BytesIO(raw))
    except (OSError, ValueError, SyntaxError, Image.DecompressionBombError) as exc:
        raise ValueError(f"cannot decode image: {exc}") from exc
    with image:
        width, height = image.size
        if not (1 <= width <= MAX_DIMENSION and 1 <= height <= MAX_DIMENSION):
            raise ValueError(
                f"texture size {width}x{height} outside 1..{MAX_DIMENSION}")
        srgb = _is_srgb(image, raw)
        try:
            pixels = image.convert("RGBA").tobytes()
        except (OSError, ValueError, SyntaxError) as exc:
            raise ValueError(f"cannot convert image to RGBA: {exc}") from exc
    expected = width * height * 4
    if len(pixels) != expected:
        raise ValueError("decoded pixel size mismatch")
    flags = FLAG_SRGB if srgb else 0
    return HEADER.pack(MAGIC, width, height, expected, flags) + pixels
