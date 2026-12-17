"""Convert private assets to runtime data in memory before compression."""
from pathlib import Path
import re
import shutil
import struct
import subprocess


def cook_font(raw: bytes) -> bytes:
    """Keep only the BMFont metrics read by Font_Draw."""
    keys = ("id", "x", "y", "width", "height", "xoffset", "yoffset", "xadvance")
    records = {}
    for line in raw.decode("utf-8-sig").splitlines():
        if not line.startswith("char "):
            continue
        fields = dict(re.findall(r"(\w+)=(-?\d+)", line))
        if any(k not in fields for k in keys) or fields.get("page", "0") != "0":
            raise ValueError("incomplete or multi-page font")
        values = [int(fields[k]) for k in keys]
        code, x, y, width, height, *_ = values
        if not (0 < code <= 65535 and min(x, y) >= 0 and min(width, height) > 0
                and max(map(abs, values)) <= 65535) or code in records:
            raise ValueError("invalid or repeated glyph")
        records[code] = struct.pack("<8i", *values)
    if not records:
        raise ValueError("no glyphs")
    return struct.pack("<8sI", b"TOFNT001", len(records)) + b"".join(
        records[code] for code in sorted(records))


def build_model_tool(directory: Path, source="cook_model") -> Path:
    root = Path(__file__).resolve().parents[1]
    assimp = root / "ThirdParty/assimp"
    exe = directory / (source + ".exe")
    if not shutil.which("cl"):
        raise ValueError("use an x64 Visual Studio developer prompt for model cooking")
    inputs = [root / "tools" / (source + ".cpp")]
    if source.startswith("test_"):
        inputs.append(root / "Core/asset_files.cpp")
    # /MD matches the dynamic CRT used by assimp-vc143-mt.dll so scene and
    # texture buffers allocated on either side can be released on either side.
    subprocess.run(["cl", "/nologo", "/MD", "/EHsc", "/std:c++17", "/utf-8", "/W4", "/O2",
                    "/DNOMINMAX", "/I" + str(assimp / "include"), "/I" + str(root / "Core"),
                    "/I" + str(root / "Graphics"), *inputs, "/Fe:" + str(exe), "/link",
                    "/LIBPATH:" + str(assimp / "lib"), "assimp-vc143-mt.lib"],
                   cwd=directory, check=True)
    shutil.copyfile(root / "assimp-vc143-mt.dll", directory / "assimp-vc143-mt.dll")
    return exe


class Cooker:
    def __init__(self, directory: Path):
        self.directory = directory
        self.model_tool = None

    def __call__(self, path: str, raw: bytes) -> bytes:
        ext = Path(path).suffix.lower()
        if ext == ".fbx":
            if self.model_tool is None:
                self.model_tool = build_model_tool(self.directory)
            result = subprocess.run([self.model_tool], input=raw, stdout=subprocess.PIPE,
                                    cwd=self.directory)
            if result.returncode != 0:
                raise ValueError("model cooker failed with exit code "
                                 f"0x{result.returncode & 0xFFFFFFFF:08X}")
            cooked, magic = result.stdout, b"TOMODEL1"
        elif ext in (".png", ".jpg", ".jpeg"):
            from cook_texture import cook_texture
            cooked, magic = cook_texture(raw), b"TOTEX001"
        elif ext == ".wav":
            from cook_audio import cook_audio
            cooked, magic = cook_audio(raw), b"TOAUD001"
        elif ext == ".fnt":
            cooked, magic = cook_font(raw), b"TOFNT001"
        else:
            raise ValueError("unsupported asset type")
        if not cooked.startswith(magic) or len(cooked) <= len(magic):
            raise ValueError("invalid cooker output")
        return cooked
