"""Offline tests for tools/cook_texture.py and Graphics/cooked_texture.h.

The Python tests need only Pillow. The C++ tests compile a temporary harness
with cl (from a Windows x64 developer prompt), so no private assets are used.
"""
from __future__ import annotations

import io
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib
from pathlib import Path

from PIL import Image

sys.dont_write_bytecode = True

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))

import cook_texture

MAGIC = b"TOTEX001"
HEADER = struct.Struct("<8sIIIB3x")
HEADER_SIZE = HEADER.size
FLAG_SRGB = 1

CPP_HARNESS = r"""
#include "cooked_texture.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <vector>

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #x); ++failures; } } while (0)

static int failures = 0;

static std::vector<unsigned char> Header(unsigned width, unsigned height,
                                          unsigned dataSize, unsigned flags)
{
    std::vector<unsigned char> out(24, 0);
    std::memcpy(out.data(), "TOTEX001", 8);
    auto put = [&out](size_t offset, uint32_t value) {
        out[offset] = static_cast<unsigned char>(value);
        out[offset + 1] = static_cast<unsigned char>(value >> 8);
        out[offset + 2] = static_cast<unsigned char>(value >> 16);
        out[offset + 3] = static_cast<unsigned char>(value >> 24);
    };
    put(8, width);
    put(12, height);
    put(16, dataSize);
    out[20] = static_cast<unsigned char>(flags);
    return out;
}

static std::vector<unsigned char> Valid(unsigned width, unsigned height, unsigned flags = 0)
{
    std::vector<unsigned char> pixels(static_cast<size_t>(width) * height * 4);
    for (size_t i = 0; i < pixels.size(); ++i)
        pixels[i] = static_cast<unsigned char>((i * 37u + 11u) & 0xFFu);
    std::vector<unsigned char> out = Header(width, height,
                                            static_cast<unsigned>(pixels.size()), flags);
    out.insert(out.end(), pixels.begin(), pixels.end());
    return out;
}

static void SelfTest()
{
    CookedTexture::Image image;
    std::vector<unsigned char> valid = Valid(2, 2);
    const unsigned char pngHead[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    const unsigned char pakHead[8] = {'T', 'R', 'I', 'G', 'P', 'A', 'K', '1'};
    CHECK(!CookedTexture::IsCooked(nullptr, 0));
    CHECK(!CookedTexture::IsCooked(pngHead, sizeof(pngHead)));
    CHECK(!CookedTexture::IsCooked(pakHead, sizeof(pakHead)));
    CHECK(CookedTexture::IsCooked(valid.data(), valid.size()));
    CHECK(!CookedTexture::IsCooked(valid.data(), 7));
    std::vector<unsigned char> wrongMagic = valid;
    wrongMagic[7] = '2';
    CHECK(!CookedTexture::IsCooked(wrongMagic.data(), wrongMagic.size()));

    CHECK(CookedTexture::Parse(valid.data(), valid.size(), image));
    CHECK(image.width == 2 && image.height == 2 && !image.srgb);
    CHECK(image.pixelSize == 16);
    CHECK(image.pixels == valid.data() + 24);
    CHECK(std::memcmp(image.pixels, valid.data() + 24, 16) == 0);

    std::vector<unsigned char> srgb = Valid(3, 1, 1);
    CHECK(CookedTexture::Parse(srgb.data(), srgb.size(), image));
    CHECK(image.width == 3 && image.height == 1 && image.srgb && image.pixelSize == 12);

    std::vector<unsigned char> maxWidth = Valid(16384, 1);
    CHECK(CookedTexture::Parse(maxWidth.data(), maxWidth.size(), image));
    CHECK(image.width == 16384 && image.height == 1);
    std::vector<unsigned char> maxHeight = Valid(1, 16384);
    CHECK(CookedTexture::Parse(maxHeight.data(), maxHeight.size(), image));
    CHECK(image.width == 1 && image.height == 16384);

    for (size_t length = 0; length < 24; ++length)
        CHECK(!CookedTexture::Parse(valid.data(), length, image));
    CHECK(!CookedTexture::Parse(nullptr, 0, image));

    std::vector<unsigned char> bad = valid;
    bad[0] = 'X';
    CHECK(!CookedTexture::Parse(bad.data(), bad.size(), image));

    for (unsigned badFlags : {2u, 0x80u, 0xFFu}) {
        bad = Header(2, 2, 16, badFlags);
        bad.resize(40, 0);
        CHECK(!CookedTexture::Parse(bad.data(), bad.size(), image));
    }
    for (size_t offset : {size_t(21), size_t(22), size_t(23)}) {
        bad = valid;
        bad[offset] = 1;
        CHECK(!CookedTexture::Parse(bad.data(), bad.size(), image));
    }

    bad = Header(0, 1, 0, 0);
    CHECK(!CookedTexture::Parse(bad.data(), bad.size(), image));
    bad = Header(1, 0, 0, 0);
    CHECK(!CookedTexture::Parse(bad.data(), bad.size(), image));
    bad = Header(16385, 1, 16385u * 4u, 0);
    bad.resize(24 + 16385u * 4u, 0);
    CHECK(!CookedTexture::Parse(bad.data(), bad.size(), image));
    bad = Header(1, 16385, 16385u * 4u, 0);
    bad.resize(24 + 16385u * 4u, 0);
    CHECK(!CookedTexture::Parse(bad.data(), bad.size(), image));

    bad = Header(2, 2, 15, 0);
    bad.resize(24 + 16, 0);
    CHECK(!CookedTexture::Parse(bad.data(), bad.size(), image));
    bad = Header(2, 2, 15, 0);
    bad.resize(24 + 15, 0);
    CHECK(!CookedTexture::Parse(bad.data(), bad.size(), image));
    bad = Header(2, 2, 16, 0);
    bad.resize(24 + 15, 0);
    CHECK(!CookedTexture::Parse(bad.data(), bad.size(), image));
    bad = valid;
    bad.push_back(0);
    CHECK(!CookedTexture::Parse(bad.data(), bad.size(), image));
    bad = valid;
    bad.pop_back();
    CHECK(!CookedTexture::Parse(bad.data(), bad.size(), image));

    // 32-bit size products wrap for these dimensions; Parse must reject them.
    bad = Header(65536, 65536, 0, 0);
    CHECK(!CookedTexture::Parse(bad.data(), bad.size(), image));
    bad = Header(0x40000001u, 4, 16, 0);
    bad.resize(24 + 16, 0);
    CHECK(!CookedTexture::Parse(bad.data(), bad.size(), image));
    bad = Header(16384, 16384, 16384u * 16384u * 4u, 0);
    CHECK(!CookedTexture::Parse(bad.data(), bad.size(), image));
    bad = Header(2, 2, 0xFFFFFFFFu, 0);
    bad.resize(24 + 16, 0);
    CHECK(!CookedTexture::Parse(bad.data(), bad.size(), image));
    CHECK(!CookedTexture::Parse(bad.data(),
                                static_cast<size_t>(uint64_t(24) + 0xFFFFFFFFu), image));
    CHECK(!CookedTexture::Parse(valid.data(), static_cast<size_t>(1) << 40, image));

    ID3D11Resource* resource =
        reinterpret_cast<ID3D11Resource*>(static_cast<uintptr_t>(1));
    ID3D11ShaderResourceView* view =
        reinterpret_cast<ID3D11ShaderResourceView*>(static_cast<uintptr_t>(1));
    CHECK(CookedTexture::LoadTexture(nullptr, nullptr, valid.data(), valid.size(),
                                     &resource, &view) == E_INVALIDARG);
    CHECK(resource == nullptr && view == nullptr);

    ID3D11Device* fakeDevice =
        reinterpret_cast<ID3D11Device*>(static_cast<uintptr_t>(1));
    CHECK(CookedTexture::LoadTexture(fakeDevice, nullptr, valid.data(), valid.size(),
                                     nullptr, nullptr) == E_INVALIDARG);
    resource = reinterpret_cast<ID3D11Resource*>(static_cast<uintptr_t>(1));
    view = reinterpret_cast<ID3D11ShaderResourceView*>(static_cast<uintptr_t>(1));
    CHECK(FAILED(CookedTexture::LoadTexture(fakeDevice, nullptr,
                                            wrongMagic.data(), wrongMagic.size(),
                                            &resource, &view)));
    CHECK(resource == nullptr && view == nullptr);
}

int main(int argc, char** argv)
{
    if (argc == 2) {
        std::ifstream in(argv[1], std::ios::binary | std::ios::ate);
        if (!in) return 3;
        const std::streamoff end = in.tellg();
        if (end < 0) return 3;
        std::vector<unsigned char> bytes(static_cast<size_t>(end));
        if (end > 0) {
            in.seekg(0);
            if (!in.read(reinterpret_cast<char*>(bytes.data()),
                         static_cast<std::streamsize>(end))) return 3;
        }
        CookedTexture::Image image;
        if (!CookedTexture::Parse(bytes.data(), bytes.size(), image)) return 2;
        std::printf("%u %u %d %u ", image.width, image.height,
                    image.srgb ? 1 : 0, image.pixelSize);
        for (uint32_t i = 0; i < image.pixelSize; ++i)
            std::printf("%02x", static_cast<unsigned>(image.pixels[i]));
        std::printf("\n");
        return 0;
    }
    SelfTest();
    if (failures) {
        std::fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("cooked_texture header checks passed\n");
    return 0;
}
"""


def png_bytes(image: Image.Image, *, chunks: tuple[tuple[bytes, bytes], ...] = (),
              **save_args) -> bytes:
    buffer = io.BytesIO()
    image.save(buffer, format="PNG", **save_args)
    data = bytearray(buffer.getvalue())
    if chunks:
        offset = 8 + 12 + 13  # signature followed by IHDR
        extra = bytearray()
        for kind, payload in chunks:
            extra += struct.pack(">I", len(payload)) + kind + payload
            extra += struct.pack(">I", zlib.crc32(kind + payload) & 0xFFFFFFFF)
        data[offset:offset] = extra
    return bytes(data)


def decode_rgba(raw: bytes) -> tuple[int, int, bytes]:
    with Image.open(io.BytesIO(raw)) as image:
        return image.size[0], image.size[1], image.convert("RGBA").tobytes()


def jpeg_with_color_space(image: Image.Image, color_space: int | None,
                          *, exif_ifd: bool = True) -> bytes:
    exif = Image.Exif()
    if color_space is not None:
        if exif_ifd:
            exif.get_ifd(0x8769)[0xA001] = color_space
        else:
            exif[0xA001] = color_space
    buffer = io.BytesIO()
    image.save(buffer, format="JPEG", quality=87, exif=exif.tobytes())
    return buffer.getvalue()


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


class CookTextureTests(unittest.TestCase):
    def test_header_magic_little_endian_dimensions_and_pixels(self):
        width, height = 300, 2
        pixels = bytes((i * 7) & 0xFF for i in range(width * height * 4))
        raw = png_bytes(Image.frombytes("RGBA", (width, height), pixels))
        cooked = cook_texture.cook_texture(raw)

        self.assertTrue(cooked.startswith(MAGIC))
        self.assertEqual(cooked[:8], MAGIC)
        self.assertEqual(len(cooked), HEADER_SIZE + len(pixels))
        magic, w, h, size, flags = HEADER.unpack_from(cooked)
        self.assertEqual((magic, w, h, size, flags),
                         (MAGIC, width, height, len(pixels), 0))
        self.assertEqual(cooked[8:12], b"\x2c\x01\x00\x00")
        self.assertEqual(cooked[12:16], b"\x02\x00\x00\x00")
        self.assertEqual(cooked[16:20], b"\x60\x09\x00\x00")
        self.assertEqual(cooked[20:24], b"\x00\x00\x00\x00")
        self.assertEqual(cooked[HEADER_SIZE:], pixels)
        self.assertEqual(cook_texture.cook_texture(raw), cooked)

    def test_lossless_rgba8_round_trip_from_supported_modes(self):
        rgba = Image.frombytes("RGBA", (2, 2), bytes(range(1, 17)))
        rgb = Image.new("RGB", (3, 2))
        rgb.putdata([(0, 0, 0), (255, 255, 255), (12, 34, 56),
                     (78, 90, 123), (200, 100, 50), (1, 2, 3)])
        gray = Image.new("L", (2, 3))
        gray.putdata([0, 1, 127, 128, 254, 255])
        alpha = Image.new("L", (2, 3))
        alpha.putdata([0, 64, 128, 192, 254, 255])
        gray_alpha = Image.merge("LA", (gray, alpha))
        palette = Image.new("P", (3, 2))
        palette.putpalette([255, 0, 0, 0, 255, 0, 0, 0, 255, 255, 255, 255]
                           + [0] * ((256 - 4) * 3))
        palette.putdata([0, 1, 2, 3, 2, 1])
        jpeg_image = Image.new("RGB", (8, 8))
        jpeg_image.putdata([(x * 31, y * 29, (x + y) * 17)
                            for y in range(8) for x in range(8)])
        jpeg_buffer = io.BytesIO()
        jpeg_image.save(jpeg_buffer, format="JPEG", quality=87)

        cases = {
            "rgba": png_bytes(rgba),
            "rgb": png_bytes(rgb),
            "gray": png_bytes(gray),
            "gray_alpha": png_bytes(gray_alpha),
            "palette_trns": png_bytes(palette, transparency=bytes([0, 128, 255, 255])),
            "jpeg": jpeg_buffer.getvalue(),
            "pixel_1x1": png_bytes(Image.new("RGBA", (1, 1), (9, 8, 7, 6))),
        }
        for name, raw in cases.items():
            with self.subTest(name=name):
                width, height, expected = decode_rgba(raw)
                self.assertEqual(len(expected), width * height * 4)
                cooked = cook_texture.cook_texture(raw)
                magic, w, h, size, flags = HEADER.unpack_from(cooked)
                self.assertEqual((magic, w, h, size, flags),
                                 (MAGIC, width, height, len(expected), 0))
                self.assertEqual(cooked[HEADER_SIZE:], expected)

    def test_strips_source_metadata(self):
        image = Image.new("RGBA", (4, 3), (10, 20, 30, 40))
        clean = cook_texture.cook_texture(png_bytes(image))
        decorated = cook_texture.cook_texture(png_bytes(
            image, dpi=(300, 300),
            chunks=((b"tEXt", b"Comment\x00secret metadata"),
                    (b"tEXt", b"Software\x00cook-test"))))
        self.assertEqual(decorated, clean)
        self.assertEqual(len(decorated), HEADER_SIZE + 4 * 3 * 4)
        self.assertEqual(decorated[HEADER_SIZE:], bytes([10, 20, 30, 40]) * 12)
        for marker in (b"Comment", b"secret", b"Software", b"tEXt", b"pHYs"):
            self.assertNotIn(marker, decorated)

    def test_srgb_flag_follows_wic_metadata_rules(self):
        image = Image.new("RGBA", (2, 2), (1, 2, 3, 4))
        exif_srgb = Image.Exif()
        exif_srgb[0xA001] = 1
        png_cases = {
            "none": (png_bytes(image), 0),
            "srgb_intent_0": (png_bytes(image, chunks=((b"sRGB", b"\x00"),)), 1),
            "srgb_intent_3": (png_bytes(image, chunks=((b"sRGB", b"\x03"),)), 1),
            "gama_srgb": (png_bytes(image, chunks=((b"gAMA", struct.pack(">I", 45455)),)), 1),
            "gama_other": (png_bytes(image, chunks=((b"gAMA", struct.pack(">I", 100000)),)), 0),
            "gama_near": (png_bytes(image, chunks=((b"gAMA", struct.pack(">I", 45454)),)), 0),
            "srgb_beats_gama": (png_bytes(image, chunks=(
                (b"sRGB", b"\x00"), (b"gAMA", struct.pack(">I", 100000)))), 1),
            "png_exif_ignored": (png_bytes(image, exif=exif_srgb.tobytes()), 0),
        }
        for name, (raw, expected) in png_cases.items():
            with self.subTest(name=name):
                cooked = cook_texture.cook_texture(raw)
                _, _, _, _, flags = HEADER.unpack_from(cooked)
                self.assertEqual(flags, FLAG_SRGB if expected else 0)

        jpeg = Image.new("RGB", (4, 4), (30, 60, 90))
        jpeg_cases = (
            ("exif_ifd_srgb", 1, True, 1),
            ("exif_ifd_adobe", 2, True, 0),
            ("exif_ifd_uncalibrated", 65535, True, 0),
            ("exif_ifd_none", None, True, 0),
            ("ifd0_ignored", 1, False, 0),
        )
        for name, color_space, exif_ifd, expected in jpeg_cases:
            with self.subTest(name=name):
                raw = jpeg_with_color_space(jpeg, color_space, exif_ifd=exif_ifd)
                with Image.open(io.BytesIO(raw)) as decoded:
                    exif = decoded.getexif()
                    stored = (exif.get_ifd(0x8769).get(0xA001) if exif_ifd
                              else exif.get(0xA001))
                    self.assertEqual(stored, color_space)
                cooked = cook_texture.cook_texture(raw)
                _, _, _, _, flags = HEADER.unpack_from(cooked)
                self.assertEqual(flags, FLAG_SRGB if expected else 0)

    def test_rejects_invalid_inputs(self):
        for bad in (None, "text", 123):
            with self.subTest(value=bad):
                with self.assertRaises(TypeError):
                    cook_texture.cook_texture(bad)
        good = png_bytes(Image.new("RGBA", (4, 4), (1, 2, 3, 4)))
        for name, raw in {
            "empty": b"",
            "garbage": b"not an image",
            "truncated_png": good[:len(good) // 2],
            "descriptor": b"info face=\"fallback mono\" size=28\n",
        }.items():
            with self.subTest(name=name):
                with self.assertRaises(ValueError):
                    cook_texture.cook_texture(raw)
        self.assertEqual(cook_texture.cook_texture(bytearray(good)),
                         cook_texture.cook_texture(good))

    def test_dimension_limits(self):
        max_width = png_bytes(Image.new("RGBA", (16384, 1), (1, 2, 3, 4)))
        cooked = cook_texture.cook_texture(max_width)
        magic, w, h, size, flags = HEADER.unpack_from(cooked)
        self.assertEqual((magic, w, h, size, flags), (MAGIC, 16384, 1, 16384 * 4, 0))
        self.assertEqual(len(cooked), HEADER_SIZE + 16384 * 4)

        max_height = png_bytes(Image.new("RGBA", (1, 16384), (1, 2, 3, 4)))
        _, w, h, size, _ = HEADER.unpack_from(cook_texture.cook_texture(max_height))
        self.assertEqual((w, h, size), (1, 16384, 16384 * 4))

        for size in ((16385, 1), (1, 16385)):
            with self.subTest(size=size):
                raw = png_bytes(Image.new("RGBA", size, (1, 2, 3, 4)))
                with self.assertRaises(ValueError):
                    cook_texture.cook_texture(raw)


class CookedLoaderHeaderTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls._tmp = tempfile.TemporaryDirectory()
        cls.workdir = Path(cls._tmp.name)
        try:
            source = cls.workdir / "cooked_texture_test.cpp"
            source.write_text(CPP_HARNESS, encoding="utf-8")
            cls.exe = cls.workdir / "cooked_texture_test.exe"
            run_cl(["/nologo", "/EHsc", "/std:c++17", "/W4", "/WX", "/O2",
                    "/I" + str(ROOT / "Graphics"), str(source),
                    "/Fe:" + str(cls.exe)], cls.workdir)
        except Exception:
            cls._tmp.cleanup()
            raise

    @classmethod
    def tearDownClass(cls):
        cls._tmp.cleanup()

    def run_exe(self, *args):
        return subprocess.run([str(self.exe), *map(str, args)], cwd=self.workdir,
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)

    def test_cpp_rejects_invalid_lengths_and_overflow(self):
        result = self.run_exe()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("passed", result.stdout)

    def test_cpp_parser_matches_python_cooking(self):
        image = Image.new("RGBA", (3, 2))
        image.putdata([(1, 2, 3, 4), (5, 6, 7, 8), (9, 10, 11, 12),
                       (13, 14, 15, 16), (17, 18, 19, 20), (21, 22, 23, 24)])
        jpeg = Image.new("RGB", (4, 4))
        jpeg.putdata([(x * 40, y * 50, 90) for y in range(4) for x in range(4)])
        jpeg_buffer = io.BytesIO()
        jpeg.save(jpeg_buffer, format="JPEG", quality=87)
        cases = (
            ("rgba_linear.totex", png_bytes(image), False),
            ("rgba_srgb.totex", png_bytes(image, chunks=((b"sRGB", b"\x00"),)), True),
            ("jpeg_linear.totex", jpeg_buffer.getvalue(), False),
            ("jpeg_srgb.totex", jpeg_with_color_space(jpeg, 1), True),
        )
        for name, raw, expected_srgb in cases:
            with self.subTest(name=name):
                cooked = cook_texture.cook_texture(raw)
                path = self.workdir / name
                path.write_bytes(cooked)
                result = self.run_exe(path)
                self.assertEqual(result.returncode, 0, result.stderr)
                width, height, pixels = decode_rgba(raw)
                expected = (f"{width} {height} {1 if expected_srgb else 0} "
                            f"{len(pixels)} {pixels.hex()}\n")
                self.assertEqual(result.stdout, expected)

    def test_cpp_parser_rejects_malformed_files(self):
        cases = {
            "empty.totex": b"",
            "garbage.totex": b"not a texture",
            "short.totex": MAGIC + b"\x00" * 10,
            "overflow.totex": HEADER.pack(MAGIC, 0xFFFFFFFF, 0xFFFFFFFF, 0, 0),
            "trailing.totex": HEADER.pack(MAGIC, 1, 1, 4, 0) + b"\0" * 5,
        }
        for name, data in cases.items():
            with self.subTest(name=name):
                path = self.workdir / name
                path.write_bytes(data)
                self.assertEqual(self.run_exe(path).returncode, 2)

    def test_asset_texture_header_compiles_with_w4_wx(self):
        source = self.workdir / "asset_texture_compile.cpp"
        source.write_text(
            '#include "asset_texture.h"\n'
            "HRESULT TouchAssetTexture(ID3D11Device* device, ID3D11DeviceContext* context,\n"
            "                          const std::filesystem::path& path,\n"
            "                          ID3D11Resource** texture, ID3D11ShaderResourceView** view)\n"
            "{\n"
            "    return LoadAssetTexture(device, context, path, texture, view);\n"
            "}\n", encoding="utf-8")
        run_cl(["/nologo", "/EHsc", "/std:c++17", "/W4", "/WX", "/c",
                "/I" + str(ROOT / "Graphics"), "/I" + str(ROOT / "Core"),
                str(source), "/Fo:" + str(self.workdir / "asset_texture_compile.obj")],
               self.workdir)


if __name__ == "__main__":
    unittest.main(verbosity=2)
