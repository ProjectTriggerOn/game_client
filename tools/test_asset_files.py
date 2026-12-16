"""Run from a Windows x64 developer prompt. No private assets required."""
import argparse
import ctypes
import sys
import re
import struct
from ctypes import wintypes
from hashlib import sha256
from pathlib import Path
from struct import pack
import subprocess
import tempfile


sys.dont_write_bytecode = True


def fixture(directory):
    model = directory / "resource/model"
    model.mkdir(parents=True)
    for name in ("old.fbx", "SM_Crate_Large.fbx", "stale.fbx"):
        (model / name).write_bytes(b"x")
    (directory / "resource/fallback").mkdir()
    (directory / "resource/fallback/x").write_bytes(b"f")

    def entry(name, i):
        return pack("<H", len(name)) + name + pack("<I", i)

    def archive(first, count=1, size=1):
        index = pack("<I", 2)
        for content in (b"a", b"b"):
            index += sha256(content).digest() + pack("<II", 1, size)
        index += pack("<I", 2) + b"a"*40 + pack("<I", count+1) + first
        index += entry(b"resource/texture/same.png", 0)
        index += b"b"*40 + pack("<I", 2) + entry(b"resource/model/next.fbx", 1)
        index += entry(b"resource/texture/same.png", 1)
        return b"TRIGPAK1" + pack("<I", len(index)) + sha256(index).digest() + index + b"ab"

    old = entry(b"resource/model/old.fbx", 0)
    ok = archive(old)
    font = pack("<8sI8i", b"TOFNT001", 1, 65, 1, 2, 3, 4, -1, 6, 7)
    index = pack("<I32sIII40sI", 1, sha256(font).digest(), len(font), len(font), 1, b"a"*40, 1)
    index += entry(b"resource/texture/demo.fnt", 0)
    cooked = pack("<8sI32s", b"TRIGPAK2", len(index), sha256(index).digest()) + index + font
    # Two reads must give identical pixels even when the cache retains the compressed block.
    from build_pak import MszipCompressor
    texture = pack("<8sIIIB3x", b"TOTEX001", 512, 512, 1024 * 1024, 0) + bytes(range(256)) * 4096
    with MszipCompressor() as compressor:
        stored = compressor.compress(texture)
    index = pack("<I32sIII40sI", 1, sha256(texture).digest(), len(stored), len(texture), 1, b"c"*40, 1)
    index += entry(b"resource/texture/large.png", 0)
    large = pack("<8sI32s", b"TRIGPAK2", len(index), sha256(index).digest()) + index + stored
    for name, data in {
        "large": large,
        "v2": cooked,
        "raw-as-cooked": b"TRIGPAK2" + ok[8:],
        "unknown": b"TRIGPAK3" + ok[8:],
        "ok": ok, "bad-index": ok[:12]+bytes(32)+ok[44:], "bad-blob": ok[:-2]+b"xb",
        "short": ok[:-1], "bad-size": archive(old, size=2**32-1),
        "traversal": archive(entry(b"resource/model/../outside", 0)),
        "duplicate": archive(old + entry(b"resource/model/OLD.fbx", 1), 2),
        "trailing": ok + b"x", "bad-id": archive(entry(b"resource/model/file", 2)),
    }.items():
        (directory / (name + ".pak")).write_bytes(data)


def compile_test(directory):
    root = Path(__file__).resolve().parents[1]
    exe = directory / "test_asset_files.exe"
    subprocess.run(["cl", "/nologo", "/EHsc", "/std:c++17", "/W4", "/WX", "/O2",
                    "/I" + str(root / "Core"), str(root / "Game/tests/test_asset_files.cpp"),
                    str(root / "Core/asset_files.cpp"), "/Fe:" + str(exe)], cwd=directory, check=True)
    return exe


def compare_model(tool, name, source, cooked, cwd):
    # Same basename for models whose runtime import flags depend on their role.
    fbx = cwd / Path(name).name
    model = fbx.with_suffix(".tomodel")
    fbx.write_bytes(source)
    model.write_bytes(cooked)
    try:
        subprocess.run([tool, fbx, model], cwd=cwd, check=True)
    finally:
        fbx.unlink()
        model.unlink()


def mszip_decompress(data, raw_len):
    cab = ctypes.WinDLL("Cabinet.dll", use_last_error=True)
    ptr, size_t, bool_t, ulong = ctypes.c_void_p, ctypes.c_size_t, wintypes.BOOL, wintypes.ULONG
    cab.CreateDecompressor.argtypes = [ulong, ptr, ctypes.POINTER(ptr)]
    cab.CreateDecompressor.restype = bool_t
    cab.Decompress.argtypes = [ptr, ptr, size_t, ptr, size_t, ctypes.POINTER(size_t)]
    cab.Decompress.restype = bool_t
    cab.CloseDecompressor.argtypes = [ptr]
    cab.CloseDecompressor.restype = bool_t
    handle = ptr()
    if not cab.CreateDecompressor(2, None, ctypes.byref(handle)):
        raise ValueError(f"CreateDecompressor failed: {ctypes.get_last_error()}")
    try:
        out = ctypes.create_string_buffer(raw_len)
        produced = size_t(raw_len)
        if not cab.Decompress(handle, data, len(data), out, raw_len, ctypes.byref(produced)):
            raise ValueError(f"Decompress failed: {ctypes.get_last_error()}")
        if produced.value != raw_len:
            raise ValueError(f"Decompress size {produced.value} != {raw_len}")
        return out.raw[:raw_len]
    finally:
        cab.CloseDecompressor(handle)


def iter_pack_blobs(pack_data):
    """Yield (sha256 digest, raw bytes) for every blob stored in a TRIGPAK1/2 pack."""
    if len(pack_data) < 44 or pack_data[:8] not in (b"TRIGPAK1", b"TRIGPAK2"):
        raise ValueError("Not a TriggerOn asset pack")
    (index_len,) = struct.unpack_from("<I", pack_data, 8)
    if 44 + index_len > len(pack_data):
        raise ValueError("Truncated pack index")
    index = pack_data[44:44 + index_len]
    payload = pack_data[44 + index_len:]
    pos = 0

    def take(fmt):
        nonlocal pos
        size = struct.calcsize(fmt)
        if pos + size > len(index):
            raise ValueError("Truncated pack index")
        value = struct.unpack_from(fmt, index, pos)
        pos += size
        return value

    (blob_count,) = take("<I")
    descriptors = []
    for _ in range(blob_count):
        if pos + 40 > len(index):
            raise ValueError("Truncated pack index")
        digest = index[pos:pos + 32]
        pos += 32
        stored_len, raw_len = take("<II")
        descriptors.append((digest, stored_len, raw_len))

    offset = 0
    for digest, stored_len, raw_len in descriptors:
        if offset + stored_len > len(payload):
            raise ValueError("Truncated pack payload")
        stored = payload[offset:offset + stored_len]
        offset += stored_len
        if stored_len == raw_len:
            raw = stored
        elif stored_len < raw_len:
            raw = mszip_decompress(stored, raw_len)
        else:
            raise ValueError("Invalid blob sizes in pack index")
        yield digest, raw
    if offset != len(payload):
        raise ValueError("Pack has trailing payload bytes")


def distinctive_chunk(data, avoid=b""):
    """Pick a high-entropy window from the cooked original for a byte search."""
    if len(data) <= 64:
        return data
    step = max(1, len(data) // 4096)
    best_pos, best_score = 0, -1
    for pos in range(0, len(data) - 64 + 1, step):
        score = len(set(data[pos:pos + 64]))
        if score > best_score:
            best_pos, best_score = pos, score
    chunk = data[best_pos:best_pos + 64]
    if avoid and chunk in avoid:
        pos = (best_pos + 64) % (len(data) - 64)
        chunk = data[pos:pos + 64]
    return chunk


def verify_override_original_absent(pack_data, asset_path, original):
    chunk = distinctive_chunk(original)
    if chunk and chunk in pack_data:
        raise ValueError(f"{asset_path}: original bytes found in the pak file")
    original_digest = sha256(original).digest()
    searched = 0
    for blob_digest, raw in iter_pack_blobs(pack_data):
        searched += 1
        if blob_digest == original_digest or sha256(raw).digest() == original_digest:
            raise ValueError(f"{asset_path}: original blob is still in the pack")
        if chunk and chunk in raw:
            raise ValueError(f"{asset_path}: original bytes found in pak blob {searched}")
    print(f"Override {asset_path}: original blob absent "
          f"(byte search for {len(chunk)}-byte chunk in pak file and {searched} inflated blobs)")


def verify(exe, pack_path, assets, since, cwd, cook=None, override_file=None):
    """Compare C++ results against git, including paths absent from each snapshot."""
    root = Path(__file__).resolve().parents[1]
    from build_pak import load_override_file
    overrides = load_override_file(override_file, root)

    def git(repo, *args, data=None):
        return subprocess.check_output(["git", "-C", repo, *args], input=data)

    if since:
        base = git(root, "rev-parse", "--verify", "--end-of-options", since+"^{commit}").strip()
        commits = [base] + git(root, "rev-list", "--all", "--ancestry-path", base.decode()+"..").split()
        lines = git(root, "cat-file", "--batch",
                    data=b"".join(c+b":assets.lock\n" for c in commits)).decode().splitlines()
        lines = [line for line in lines if line and not line.endswith(" missing")]
        if not lines or len(lines) % 2 or not all(" blob " in row for row in lines[::2]):
            raise ValueError("Missing or malformed lock in history")
        locks = sorted(set(lines[1::2]))
    else:
        locks = [(root / "assets.lock").read_text().strip()]

    parity = None
    if cook:
        from cook_assets import build_model_tool
        parity = build_model_tool(cwd, "test_model_parity")
    models = 0
    trees = {}
    hashes = {}
    originals = {}
    override_originals = {}
    for lock in locks:
        trees[lock] = files = {}
        for row in git(assets, "ls-tree", "-r", lock, "--", "resource").decode().splitlines():
            info, path = row.split("\t", 1)
            oid = info.split()[2]
            override = overrides.get(path.lower())
            if override is not None:
                expected = cook(path, override.data) if cook else override.data
                files[path] = sha256(expected).hexdigest()
                orig_key = (oid, Path(path).suffix.lower() if cook else "")
                original = originals.get(orig_key)
                if original is None:
                    raw_orig = git(assets, "cat-file", "blob", oid)
                    original = cook(path, raw_orig) if cook else raw_orig
                    originals[orig_key] = original
                override_originals.setdefault(path.lower(), {})[
                    sha256(original).hexdigest()] = (path, original)
                continue
            key = (oid, Path(path).suffix.lower() if cook else "")
            if key not in hashes:
                data = git(assets, "cat-file", "blob", oid)
                if cook:
                    raw = data
                    data = cook(path, raw)
                    if path.lower().endswith(".fbx"):
                        if b"Kaydara FBX Binary" in data or re.search(
                                rb"(?i)[a-z]:[\\/](?:users|workplace|projects|temp)[\\/]", data):
                            raise ValueError(f"Source data or local paths found in {path}")
                        compare_model(parity, path, raw, data, cwd)
                        models += 1
                hashes[key] = sha256(data).hexdigest()
            files[path] = hashes[key]
    display = {}
    for files in trees.values():
        for path in files:
            display.setdefault(path.lower(), path)
    for override in overrides.values():
        display.setdefault(override.asset_path.lower(), override.asset_path)
    paths = sorted(display.values())
    if not paths:
        raise ValueError("No asset files found")
    for lock, files in trees.items():
        actual = subprocess.check_output([exe, pack_path.resolve(), lock], cwd=cwd,
                                         input="\n".join(paths)+"\n", text=True).splitlines()
        if len(actual) != len(paths):
            raise ValueError(f"{lock} returned {len(actual)} of {len(paths)} results")
        by_lower = {path.lower(): digest for path, digest in files.items()}
        for path, digest in zip(paths, actual):
            lower = path.lower()
            if lower in overrides:
                expected = by_lower.get(lower)
                if expected is None:
                    if digest != "-":
                        raise ValueError(
                            f"{lock}: override path present without original: {path}")
                elif digest != expected:
                    raise ValueError(f"{lock}: override mismatch for {path}")
                continue
            if digest != files.get(path, "-"):
                raise ValueError(f"{lock} mismatch for {path}")
    if override_originals:
        pack_data = pack_path.read_bytes()
        for versions in override_originals.values():
            for asset_path, original in versions.values():
                verify_override_original_absent(pack_data, asset_path, original)
    if models:
        print(f"Compared {models} models")
    print(f"Verified {len(trees)} locks, {len(paths)} paths, {len(hashes)} unique blobs")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--verify", type=Path, help="also verify this pack against local Git trees")
    parser.add_argument("--assets", type=Path, default=Path("../game_assets"))
    parser.add_argument("--since")
    parser.add_argument("--override-file", type=Path,
                        help="asset substitution list (default: tools/pak_override.txt)")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        cwd = Path(tmp)
        fixture(cwd)
        exe = compile_test(cwd)
        subprocess.run([exe], cwd=cwd, check=True)
        print("Asset file tests passed")
        if args.verify:
            with args.verify.open("rb") as src:
                magic = src.read(8)
            cook = None
            if magic == b"TRIGPAK2":
                from cook_assets import Cooker
                cook = Cooker(cwd)
            verify(exe, args.verify, args.assets, args.since, cwd, cook, args.override_file)
