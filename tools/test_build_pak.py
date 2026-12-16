"""Focused tests for tools/build_pak.py using synthetic temporary git repositories."""
from __future__ import annotations

import ctypes
import hashlib
import os
import struct
import subprocess
import sys
import tempfile
import unittest
from ctypes import wintypes
from pathlib import Path

sys.dont_write_bytecode = True

ROOT = Path(__file__).resolve().parents[1]
SCRIPT = ROOT / "tools" / "build_pak.py"

GIT_ENV = {
    "GIT_AUTHOR_NAME": "Pak Test",
    "GIT_AUTHOR_EMAIL": "pak@example.invalid",
    "GIT_COMMITTER_NAME": "Pak Test",
    "GIT_COMMITTER_EMAIL": "pak@example.invalid",
    "GIT_AUTHOR_DATE": "2026-01-01T00:00:00 +0000",
    "GIT_COMMITTER_DATE": "2026-01-01T00:00:00 +0000",
}


def git(repo: Path, *args: str, data: bytes | None = None) -> bytes:
    env = os.environ.copy()
    env.update(GIT_ENV)
    result = subprocess.run(
        ["git", "-C", str(repo), *args],
        input=data,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        env=env,
    )
    if result.returncode:
        raise AssertionError(
            f"git {' '.join(args)} failed: {result.stderr.decode('utf-8', 'replace')}"
        )
    return result.stdout


def init_repo(path: Path) -> Path:
    path.mkdir(parents=True, exist_ok=True)
    git(path, "init", "-q")
    return path


def make_tree(repo: Path, files: dict[str, bytes]) -> str:
    root: dict = {}
    for path, content in files.items():
        node = root
        parts = path.split("/")
        for part in parts[:-1]:
            node = node.setdefault(part, {})
        node[parts[-1]] = content

    def write(node: dict) -> str:
        records = []
        for name, value in node.items():
            if isinstance(value, dict):
                oid = write(value)
                records.append(b"040000 tree " + oid.encode() + b"\t" + name.encode() + b"\0")
            else:
                oid = git(repo, "hash-object", "-w", "--stdin", data=value).decode().strip()
                records.append(b"100644 blob " + oid.encode() + b"\t" + name.encode() + b"\0")
        return git(repo, "mktree", "-z", data=b"".join(records)).decode().strip()

    return write(root)


def make_commit(repo: Path, files: dict[str, bytes], parents: tuple[str, ...] = (),
                message: str = "commit") -> str:
    tree = make_tree(repo, files)
    args = ["commit-tree", tree]
    for parent in parents:
        args += ["-p", parent]
    return git(repo, *args, data=(message + "\n").encode()).decode().strip()


def asset_lock_file(lock: str) -> dict[str, bytes]:
    return {"assets.lock": lock.encode("ascii") + b"\r\n"}


def commit_worktree(repo: Path, message: str) -> str:
    git(repo, "add", "-A")
    git(repo, "-c", "commit.gpgsign=false", "commit", "-q", "-m", message)
    return git(repo, "rev-parse", "HEAD").decode().strip()


def run_build(assets: Path, client: Path, output: Path, *extra: str) -> subprocess.CompletedProcess:
    return subprocess.run(
        [sys.executable, str(SCRIPT), "--assets", os.fspath(assets),
         "--output", os.fspath(output), *extra],
        cwd=client,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )


def mszip_decompress(data: bytes, raw_len: int) -> bytes:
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
        raise AssertionError(f"CreateDecompressor failed: {ctypes.get_last_error()}")
    try:
        out = ctypes.create_string_buffer(raw_len)
        produced = size_t(raw_len)
        if not cab.Decompress(handle, data, len(data), out, raw_len, ctypes.byref(produced)):
            raise AssertionError(f"Decompress failed: {ctypes.get_last_error()}")
        if produced.value != raw_len:
            raise AssertionError(f"Decompress size {produced.value} != {raw_len}")
        return out.raw[:raw_len]
    finally:
        cab.CloseDecompressor(handle)


def parse_pack(data: bytes, magic=b"TRIGPAK1") -> dict:
    assert data[:8] == magic, data[:8]
    assert len(data) >= 44
    (index_len,) = struct.unpack_from("<I", data, 8)
    index_hash = data[12:44]
    index_end = 44 + index_len
    assert index_end <= len(data)
    index = data[44:index_end]
    assert hashlib.sha256(index).digest() == index_hash
    payload = data[index_end:]

    pos = 0

    def take(fmt: str):
        nonlocal pos
        size = struct.calcsize(fmt)
        assert pos + size <= len(index)
        value = struct.unpack_from(fmt, index, pos)
        pos += size
        return value

    (blob_count,) = take("<I")
    descriptors = []
    for _ in range(blob_count):
        assert pos + 32 <= len(index)
        digest = index[pos:pos + 32]
        pos += 32
        stored_len, raw_len = take("<II")
        descriptors.append((digest, stored_len, raw_len))

    (version_count,) = take("<I")
    versions = []
    for _ in range(version_count):
        assert pos + 40 <= len(index)
        lock = index[pos:pos + 40].decode("ascii")
        pos += 40
        (file_count,) = take("<I")
        files = []
        for _ in range(file_count):
            (path_len,) = take("<H")
            assert pos + path_len + 4 <= len(index)
            path = index[pos:pos + path_len]
            pos += path_len
            (blob_index,) = take("<I")
            files.append((path.decode("ascii"), blob_index))
        versions.append((lock, files))
    assert pos == len(index), (pos, len(index))

    payload_pos = 0
    contents = []
    for digest, stored_len, raw_len in descriptors:
        stored = payload[payload_pos:payload_pos + stored_len]
        assert len(stored) == stored_len
        payload_pos += stored_len
        if stored_len == raw_len:
            raw = stored
        else:
            assert stored_len < raw_len
            raw = mszip_decompress(stored, raw_len)
        assert len(raw) == raw_len
        assert hashlib.sha256(raw).digest() == digest
        contents.append(raw)
    assert payload_pos == len(payload)
    for _, files in versions:
        for _, blob_index in files:
            assert 0 <= blob_index < blob_count
    return {
        "descriptors": descriptors,
        "contents": contents,
        "versions": versions,
    }


class BuildPakTests(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.tmp = Path(self._tmp.name)

    def tearDown(self):
        self._tmp.cleanup()

    def test_cook_font_contains_only_glyph_metrics(self):
        assets = init_repo(self.tmp / "assets")
        client = init_repo(self.tmp / "client")
        output = self.tmp / "font.pak"
        font = (b'info face="test" size=32\nchars count=1\n'
                b'char id=65 x=1 y=2 width=3 height=4 xoffset=-1 yoffset=6 xadvance=7 page=0\n')
        lock = make_commit(assets, {"resource/texture/demo.fnt": font}, message="font")
        (client / "assets.lock").write_bytes(asset_lock_file(lock)["assets.lock"])
        result = run_build(assets, client, output, "--cook")
        self.assertEqual(result.returncode, 0, result.stderr)
        pack = parse_pack(output.read_bytes(), b"TRIGPAK2")
        self.assertEqual(pack["contents"], [struct.pack("<8sI8i", b"TOFNT001", 1, 65, 1, 2, 3, 4, -1, 6, 7)])

    def test_cook_never_packs_unknown_or_invalid_bytes(self):
        assets = init_repo(self.tmp / "assets")
        client = init_repo(self.tmp / "client")
        output = self.tmp / "old.pak"
        output.write_bytes(b"previous")
        for ext in ("dat", "fnt", "png", "wav"):
            lock = make_commit(assets, {"resource/texture/demo."+ext: b"invalid"}, message="invalid")
            (client / "assets.lock").write_bytes(asset_lock_file(lock)["assets.lock"])
            result = run_build(assets, client, output, "--cook")
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("demo."+ext, result.stderr)
            self.assertEqual(output.read_bytes(), b"previous")

    def test_cook_texture_converts_before_dedup(self):
        from PIL import Image, PngImagePlugin
        import io
        assets = init_repo(self.tmp / "assets")
        client = init_repo(self.tmp / "client")
        output = self.tmp / "texture.pak"
        files = {}
        for name in ("one", "two"):
            metadata = PngImagePlugin.PngInfo()
            metadata.add_text("Source", name)
            data = io.BytesIO()
            Image.new("RGBA", (1, 1), (5, 10, 15, 20)).save(data, "PNG", pnginfo=metadata)
            files[f"resource/texture/{name}.png"] = data.getvalue()
        self.assertNotEqual(*files.values())
        lock = make_commit(assets, files, message="different metadata")
        (client / "assets.lock").write_bytes(asset_lock_file(lock)["assets.lock"])
        result = run_build(assets, client, output, "--cook")
        self.assertEqual(result.returncode, 0, result.stderr)
        pack = parse_pack(output.read_bytes(), b"TRIGPAK2")
        self.assertEqual(len(pack["contents"]), 1)
        self.assertEqual(pack["contents"][0][-4:], bytes((5, 10, 15, 20)))
        self.assertEqual(len(pack["versions"][0][1]), 2)

    def test_default_build_format_dedup_compression_and_determinism(self):
        assets = init_repo(self.tmp / "assets")
        compressible = (b"row," * 60000) + b"end"
        tone = bytes(range(256)) * 100
        lock = make_commit(assets, {
            "resource/model/MixedCase.FBX": compressible,
            "resource/model/dup.bin": compressible,
            "resource/texture/same.png": b"shared-bytes",
            "resource/audio/ui/click.wav": b"\x00\x01\x02",
            "resource/audio/nested/dir/tone.wav": tone,
        }, message="assets one")
        client = self.tmp / "client"
        client.mkdir()
        (client / "assets.lock").write_bytes(lock.encode() + b"\r\n")
        output = self.tmp / "out" / "resource" / "game.pak"

        result = run_build(assets, client, output)
        self.assertEqual(result.returncode, 0, result.stderr)
        data = output.read_bytes()
        pack = parse_pack(data)
        self.assertEqual(len(pack["versions"]), 1)
        version_lock, files = pack["versions"][0]
        self.assertEqual(version_lock, lock)
        self.assertEqual(
            [path for path, _ in files],
            ["resource/audio/nested/dir/tone.wav", "resource/audio/ui/click.wav",
             "resource/model/MixedCase.FBX", "resource/model/dup.bin",
             "resource/texture/same.png"],
        )
        by_path = dict(files)
        self.assertEqual(by_path["resource/model/MixedCase.FBX"],
                         by_path["resource/model/dup.bin"])
        self.assertEqual(pack["contents"][by_path["resource/model/MixedCase.FBX"]], compressible)
        self.assertEqual(pack["contents"][by_path["resource/audio/nested/dir/tone.wav"]], tone)
        self.assertEqual(pack["contents"][by_path["resource/audio/ui/click.wav"]], b"\x00\x01\x02")
        # Five files, four distinct blobs; big/compressible data must shrink.
        self.assertEqual(len(pack["descriptors"]), 4)
        compressed = [d for d in pack["descriptors"] if d[1] < d[2]]
        uncompressed = [d for d in pack["descriptors"] if d[1] == d[2]]
        self.assertTrue(compressed)
        self.assertTrue(uncompressed)
        self.assertTrue(any(raw_len == len(compressible) for _, _, raw_len in compressed))
        self.assertIn(len(b"\x00\x01\x02"), [raw_len for _, _, raw_len in uncompressed])

        second = self.tmp / "out2.pak"
        result = run_build(assets, client, second)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(data, second.read_bytes())

    def test_since_includes_descendants_on_all_branches_only(self):
        assets = init_repo(self.tmp / "assets")
        locks = {}
        for name in ("a", "b", "c", "d"):
            locks[name] = make_commit(
                assets, {f"resource/model/{name}.fbx": (name.upper().encode() * 700)},
                message=f"assets {name}")
        client = init_repo(self.tmp / "client")
        since = make_commit(client, asset_lock_file(locks["a"]), message="since")
        main_child = make_commit(client, asset_lock_file(locks["b"]), (since,), "main child")
        branch_child = make_commit(client, asset_lock_file(locks["c"]), (since,), "branch child")
        branch_grandchild = make_commit(
            client, asset_lock_file(locks["b"]), (branch_child,), "duplicate lock")
        main_no_lock = make_commit(client, {"README.txt": b"x"}, (main_child,), "no lock")
        other_root = make_commit(client, asset_lock_file(locks["d"]), message="other root")
        git(client, "update-ref", "refs/heads/main", main_no_lock)
        git(client, "update-ref", "refs/heads/feature", branch_grandchild)
        git(client, "update-ref", "refs/heads/other", other_root)
        git(client, "symbolic-ref", "HEAD", "refs/heads/main")
        # The working-tree lock is deliberately unrelated: --since uses history.
        (client / "assets.lock").write_bytes(locks["d"].encode() + b"\r\n")
        output = self.tmp / "since.pak"
        result = run_build(assets, client, output, "--since", since[:7])
        self.assertEqual(result.returncode, 0, result.stderr)
        pack = parse_pack(output.read_bytes())
        self.assertEqual([lock for lock, _ in pack["versions"]],
                         sorted([locks["a"], locks["b"], locks["c"]]))
        by_lock = {lock: files for lock, files in pack["versions"]}
        self.assertEqual([p for p, _ in by_lock[locks["a"]]], ["resource/model/a.fbx"])
        self.assertEqual([p for p, _ in by_lock[locks["b"]]], ["resource/model/b.fbx"])
        self.assertEqual([p for p, _ in by_lock[locks["c"]]], ["resource/model/c.fbx"])
        self.assertEqual(len(pack["descriptors"]), 3)

    def test_invalid_locks_and_since_errors_are_refused(self):
        assets = init_repo(self.tmp / "assets")
        good = make_commit(assets, {"resource/model/a.fbx": b"a"}, message="good")
        client = init_repo(self.tmp / "client")
        bad_locks = {
            "uppercase": good.upper(),
            "short": good[:-1],
            "nonhex": "g" * 40,
            "extra-line": good + "\n" + good,
            "unknown": "0" * 40,
            "bad-commit-type": make_tree(assets, {"resource/model/a.fbx": b"a"}),
        }
        for name, lock in bad_locks.items():
            with self.subTest(lock=name):
                (client / "assets.lock").write_text(lock + "\n", encoding="ascii")
                output = self.tmp / f"bad-{name}.pak"
                result = run_build(assets, client, output)
                self.assertNotEqual(result.returncode, 0, name)
                self.assertFalse(output.exists(), name)

        (client / "assets.lock").write_text(good + "\n", encoding="ascii")
        no_lock = make_commit(client, {"README.txt": b"x"}, message="no lock")
        git(client, "update-ref", "refs/heads/main", no_lock)
        missing_since_result = run_build(assets, client, self.tmp / "missing.pak", "--since", "HEAD")
        self.assertNotEqual(missing_since_result.returncode, 0)
        self.assertFalse((self.tmp / "missing.pak").exists())

        # A descendant with a malformed lock also refuses the whole build.
        bad_lock_commit = make_commit(client, asset_lock_file("A" * 40), (no_lock,), "bad")
        ok_root = make_commit(client, asset_lock_file(good), message="root")
        git(client, "update-ref", "refs/heads/main", bad_lock_commit)
        git(client, "update-ref", "refs/heads/base", ok_root)
        self.assertNotEqual(run_build(assets, client, self.tmp / "x.pak", "--since", ok_root).returncode, 0)

    def test_extraneous_duplicate_and_invalid_asset_paths_are_refused(self):
        assets = init_repo(self.tmp / "assets")
        cases = {
            "fallback": {"resource/model/ok.fbx": b"x", "resource/fallback/box.fbx": b"y"},
            "root-file": {"resource/model/ok.fbx": b"x", "unrelated.txt": b"y"},
            "case-duplicate": {"resource/model/Foo.bin": b"x", "resource/model/foo.bin": b"x"},
            "too-long": {"resource/model/" + "a" * 498: b"x"},
            "empty-blob": {"resource/model/empty.fbx": b""},
            "non-ascii": {"resource/model/é.fbx": b"x"},
            "outer-prefix": {"resource/model2/x.fbx": b"x"},
            "dot-segment": {"resource/model/./x.fbx": b"x"},
        }
        for name, files in cases.items():
            with self.subTest(case=name):
                lock = make_commit(assets, files, message=name)
                client = self.tmp / f"client-{name}"
                client.mkdir()
                (client / "assets.lock").write_text(lock + "\n", encoding="ascii")
                output = self.tmp / f"{name}.pak"
                result = run_build(assets, client, output)
                self.assertNotEqual(result.returncode, 0, name)
                self.assertFalse(output.exists(), name)

    def test_pack_ignores_only_known_repository_metadata(self):
        assets = init_repo(self.tmp / "assets")
        files = {name: b"metadata" for name in ("link.ps1", ".gitignore", ".gitattributes", "README.md")}
        files["resource/model/demo.fbx"] = b"model"
        lock = make_commit(assets, files, message="assets with helper files")
        client = init_repo(self.tmp / "client")
        (client / "assets.lock").write_text(lock + "\n", encoding="ascii")
        output = self.tmp / "metadata.pak"
        result = run_build(assets, client, output)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(len(parse_pack(output.read_bytes())["descriptors"]), 1)

    def test_atomic_write_preserves_existing_output_on_failure(self):
        assets = init_repo(self.tmp / "assets")
        good = make_commit(assets, {"resource/model/a.fbx": b"a"}, message="good")
        client = self.tmp / "client"
        client.mkdir()
        out_dir = self.tmp / "out"
        out_dir.mkdir()
        output = out_dir / "game.pak"
        output.write_bytes(b"old-content")
        (client / "assets.lock").write_text("bad\n", encoding="ascii")
        result = run_build(assets, client, output)
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(output.read_bytes(), b"old-content")
        self.assertEqual(sorted(p.name for p in out_dir.iterdir()), ["game.pak"])

        (client / "assets.lock").write_text(good + "\n", encoding="ascii")
        result = run_build(assets, client, output)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertNotEqual(output.read_bytes(), b"old-content")
        parse_pack(output.read_bytes())
        self.assertEqual(sorted(p.name for p in out_dir.iterdir()), ["game.pak"])

    def test_default_override_file_substitutes_tracked_replacement(self):
        assets = init_repo(self.tmp / "assets")
        lock_a = make_commit(assets, {
            "resource/texture/cube_tex.png": b"original-cube-a",
            "resource/model/keep.fbx": b"keep-a",
        }, message="a")
        lock_b = make_commit(assets, {
            "resource/texture/cube_tex.png": b"original-cube-b",
            "resource/model/keep.fbx": b"keep-b",
        }, parents=(lock_a,), message="b")
        lock_c = make_commit(assets, {
            "resource/model/keep.fbx": b"keep-c",
        }, parents=(lock_b,), message="c")
        client = init_repo(self.tmp / "client")
        (client / "tools").mkdir(parents=True)
        (client / "resource" / "fallback").mkdir(parents=True)
        (client / "tools" / "pak_override.txt").write_bytes(
            b"# substitute table\r\n"
            b"resource/texture/cube_tex.png = resource/fallback/cube_tex.png  # comment\r\n"
            b"\r\n"
            b"resource/texture/not-in-assets.png = resource/fallback/cube_tex.png\r\n"
        )
        (client / "resource" / "fallback" / "cube_tex.png").write_bytes(b"REPLACEMENT-CUBE")
        (client / "assets.lock").write_text(lock_a + "\n", encoding="ascii")
        since = commit_worktree(client, "since")
        (client / "assets.lock").write_text(lock_b + "\n", encoding="ascii")
        commit_worktree(client, "b")
        (client / "assets.lock").write_text(lock_c + "\n", encoding="ascii")
        commit_worktree(client, "c")
        output = self.tmp / "override.pak"
        result = run_build(assets, client, output, "--since", since[:7])
        self.assertEqual(result.returncode, 0, result.stderr)
        pack = parse_pack(output.read_bytes())
        self.assertEqual(len(pack["versions"]), 3)
        by_lock = {}
        for version_lock, files in pack["versions"]:
            by_lock[version_lock] = dict(files)
        for lock in (lock_a, lock_b):
            self.assertIn("resource/texture/cube_tex.png", by_lock[lock])
            blob_index = by_lock[lock]["resource/texture/cube_tex.png"]
            self.assertEqual(pack["contents"][blob_index], b"REPLACEMENT-CUBE")
        self.assertNotIn("resource/texture/cube_tex.png", by_lock[lock_c])
        self.assertNotIn("resource/texture/not-in-assets.png", by_lock[lock_a])
        self.assertEqual(sorted(pack["contents"]),
                         sorted([b"REPLACEMENT-CUBE", b"keep-a", b"keep-b", b"keep-c"]))
        self.assertEqual(len(pack["descriptors"]), 4)

    def test_override_file_option_overrides_default_and_cooks_replacement(self):
        import io
        from PIL import Image
        from cook_texture import cook_texture
        from cook_assets import cook_font
        assets = init_repo(self.tmp / "assets")
        font = (b'info face="test" size=32\nchars count=1\n'
                b'char id=65 x=1 y=2 width=3 height=4 xoffset=-1 yoffset=6 xadvance=7 page=0\n')
        lock = make_commit(assets, {
            "resource/texture/cube_tex.png": b"not a valid image at all",
            "resource/texture/demo.fnt": font,
        }, message="assets")
        client = init_repo(self.tmp / "client")
        (client / "tools").mkdir(parents=True)
        (client / "resource" / "fallback").mkdir(parents=True)
        png = io.BytesIO()
        Image.new("RGB", (2, 1), (10, 20, 30)).save(png, "PNG")
        replacement_png = png.getvalue()
        (client / "resource" / "fallback" / "cube.png").write_bytes(replacement_png)
        default_font = (b'info face="default" size=32\nchars count=1\n'
                        b'char id=66 x=8 y=9 width=3 height=4 xoffset=0 yoffset=0 xadvance=5 page=0\n')
        (client / "resource" / "fallback" / "default.fnt").write_bytes(default_font)
        (client / "tools" / "pak_override.txt").write_text(
            "resource/texture/demo.fnt = resource/fallback/default.fnt\n", encoding="ascii")
        (client / "assets.lock").write_text(lock + "\n", encoding="ascii")
        commit_worktree(client, "client")
        custom = self.tmp / "custom_override.txt"
        custom.write_text(
            "# custom table\n"
            "resource/texture/cube_tex.png = resource/fallback/cube.png\n",
            encoding="ascii")
        output = self.tmp / "custom.pak"
        result = run_build(assets, client, output, "--override-file", str(custom), "--cook")
        self.assertEqual(result.returncode, 0, result.stderr)
        pack = parse_pack(output.read_bytes(), b"TRIGPAK2")
        self.assertEqual(len(pack["versions"]), 1)
        files = dict(pack["versions"][0][1])
        expected_cube = cook_texture(replacement_png)
        expected_font = cook_font(font)
        cube_index = files["resource/texture/cube_tex.png"]
        font_index = files["resource/texture/demo.fnt"]
        self.assertEqual(pack["contents"][cube_index], expected_cube)
        self.assertEqual(pack["contents"][font_index], expected_font)
        self.assertEqual(pack["descriptors"][cube_index][0],
                         hashlib.sha256(expected_cube).digest())
        self.assertTrue(pack["contents"][cube_index].startswith(b"TOTEX001"))
        self.assertNotIn(b"not a valid image at all", pack["contents"])

    def test_invalid_or_missing_override_file_is_refused(self):
        assets = init_repo(self.tmp / "assets")
        lock = make_commit(assets, {
            "resource/model/keep.fbx": b"keep",
            "resource/texture/demo.png": b"orig",
        }, message="assets")
        client = init_repo(self.tmp / "client")
        (client / "resource" / "fallback").mkdir(parents=True)
        (client / "resource" / "fallback" / "stone.png").write_bytes(b"tracked-replacement")
        (client / "assets.lock").write_text(lock + "\n", encoding="ascii")
        commit_worktree(client, "client")
        output = self.tmp / "refused.pak"

        missing = run_build(assets, client, output, "--override-file", str(self.tmp / "nope.txt"))
        self.assertNotEqual(missing.returncode, 0)
        self.assertIn("override file", missing.stderr)
        self.assertFalse(output.exists())

        for name, body in {
            "no-equals": "resource/texture/demo.png\n",
            "empty-left": "= resource/fallback/stone.png\n",
            "empty-right": "resource/texture/demo.png =\n",
            "asset-escape": "../outside.png = resource/fallback/stone.png\n",
            "asset-fallback": "resource/fallback/x.png = resource/fallback/stone.png\n",
            "asset-invalid": "resource/model/./x.fbx = resource/fallback/stone.png\n",
            "replacement-escape": "resource/texture/demo.png = ../outside.png\n",
            "replacement-absolute": "resource/texture/demo.png = /resource/fallback/stone.png\n",
            "replacement-backslash": "resource/texture/demo.png = resource\\fallback\\stone.png\n",
            "replacement-missing": "resource/texture/demo.png = resource/fallback/nope.png\n",
            "duplicate": ("resource/texture/demo.png = resource/fallback/stone.png\n"
                          "resource/texture/DEMO.PNG = resource/fallback/stone.png\n"),
        }.items():
            with self.subTest(case=name):
                override = self.tmp / f"bad-{name}.txt"
                override.write_text(body, encoding="ascii")
                result = run_build(assets, client, output, "--override-file", str(override))
                self.assertNotEqual(result.returncode, 0, name)
                self.assertIn(f"bad-{name}.txt", result.stderr)
                self.assertFalse(output.exists(), name)

        untracked = client / "resource" / "fallback" / "untracked.png"
        untracked.write_bytes(b"untracked")
        override = self.tmp / "untracked.txt"
        override.write_text(
            "resource/texture/demo.png = resource/fallback/untracked.png\n", encoding="ascii")
        result = run_build(assets, client, output, "--override-file", str(override))
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("not tracked", result.stderr)
        self.assertFalse(output.exists())

        empty = self.tmp / "empty.txt"
        empty.write_text("# comments only\n\n", encoding="ascii")
        ok = run_build(assets, client, output, "--override-file", str(empty))
        self.assertEqual(ok.returncode, 0, ok.stderr)
        self.assertTrue(output.exists())

    def test_verify_byte_search_detects_original_blob_in_pak(self):
        sys.path.insert(0, str(ROOT / "tools"))
        import test_asset_files
        from build_pak import MszipCompressor
        original = bytes(range(256)) * 64
        replacement = (b"neutral-grey-grid-" * 64)
        path = b"resource/texture/cube_tex.png"

        def make_pack(blobs):
            with MszipCompressor() as compressor:
                stored = [compressor.compress(blob) for blob in blobs]
            index = struct.pack("<I", len(blobs))
            for blob, packed in zip(blobs, stored):
                index += hashlib.sha256(blob).digest() + struct.pack(
                    "<II", len(packed), len(blob))
            index += struct.pack("<I", 1) + b"a" * 40 + struct.pack("<I", 1)
            index += struct.pack("<H", len(path)) + path + struct.pack("<I", 0)
            return (b"TRIGPAK1" + struct.pack("<I", len(index))
                    + hashlib.sha256(index).digest() + index + b"".join(stored))

        clean = make_pack([replacement])
        test_asset_files.verify_override_original_absent(
            clean, "resource/texture/cube_tex.png", original)
        leaked = make_pack([replacement, b"leaked-other-blob:" + original])
        with self.assertRaises(ValueError) as caught:
            test_asset_files.verify_override_original_absent(
                leaked, "resource/texture/cube_tex.png", original)
        self.assertIn("original bytes found in pak blob", str(caught.exception))

    def test_path_validator_rejects_unsafe_windows_paths(self):
        sys.path.insert(0, str(ROOT / "tools"))
        import build_pak

        self.assertEqual(
            build_pak.validate_asset_path(b"resource/model/Mixed.fbx"),
            "resource/model/Mixed.fbx",
        )
        for bad in (
            b"resource/model/./outside", b"resource/model/mesh:stream",
            b"resource/texture/invalid.", b"resource/audio/invalid /file",
            b"resource/model/../outside",
            b"resource/model/./x",
            b"resource/model//x",
            b"resource/model/",
            b"resource/model",
            b"resource/model/a\\b",
            b"/resource/model/x",
            b"resource/fallback/x",
            b"resource/model/a\nb",
            b"resource/model/" + b"a" * 513,
            "resource/model/é.fbx".encode("utf-8"),
        ):
            with self.subTest(path=bad):
                with self.assertRaises(build_pak.BuildError):
                    build_pak.validate_asset_path(bad)


if __name__ == "__main__":
    unittest.main(verbosity=2)
