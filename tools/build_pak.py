#!/usr/bin/env python3
"""Build a deterministic, multi-version TriggerOn asset pack.

Reads assets straight from a local git object database and compresses blobs
with the Windows Cabinet Compression API (MSZIP, buffer mode).
"""
from __future__ import annotations

import argparse
import ctypes
import hashlib
import io
import os
import re
import struct
import subprocess
import sys
import tempfile
from ctypes import wintypes
from dataclasses import dataclass
from pathlib import Path

MAGIC = b"TRIGPAK1"
COOKED_MAGIC = b"TRIGPAK2"
ALLOWED_PREFIXES = ("resource/model/", "resource/texture/", "resource/audio/")
DEFAULT_OVERRIDE_FILE = "tools/pak_override.txt"

MAX_INDEX_BYTES = 8 * 1024 * 1024
MAX_BLOBS = 65536
MAX_VERSIONS = 1024
MAX_FILES_PER_VERSION = 65536
MAX_PATH_BYTES = 512
# Matches Core/asset_files.cpp: the largest cooked model is about 134 MiB.
MAX_BLOB_RAW = 192 * 1024 * 1024
MAX_TOTAL_RAW = 512 * 1024 * 1024

COMPRESS_ALGORITHM_MSZIP = 2
ERROR_INSUFFICIENT_BUFFER = 122
LOCK_RE = re.compile(r"[0-9a-f]{40}\Z")


class BuildError(Exception):
    """A user-facing pack validation or packing failure."""


def run_git(repo: Path, args: list[str], *, data: bytes | None = None,
            check: bool = True) -> subprocess.CompletedProcess:
    try:
        result = subprocess.run(
            ["git", "-C", os.fspath(repo), *args],
            input=data,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
    except OSError as exc:
        raise BuildError(f"cannot run git: {exc}") from exc
    if check and result.returncode != 0:
        detail = result.stderr.decode("utf-8", "replace").strip()
        raise BuildError(f"git {' '.join(args)} failed: {detail}")
    return result


def parse_lock(data: bytes, source: str) -> str:
    try:
        text = data.decode("ascii")
    except UnicodeDecodeError as exc:
        raise BuildError(f"{source}: lock is not ASCII") from exc
    if text.endswith("\r\n"):
        text = text[:-2]
    elif text.endswith("\n"):
        text = text[:-1]
    if not LOCK_RE.fullmatch(text):
        raise BuildError(f"{source}: invalid lock (expected 40 lowercase hex digits)")
    return text


def read_current_lock(path: Path) -> str:
    try:
        data = path.read_bytes()
    except OSError as exc:
        raise BuildError(f"cannot read {path}: {exc}") from exc
    return parse_lock(data, str(path))


def validate_asset_path(path_bytes: bytes) -> str:
    if not (1 <= len(path_bytes) <= MAX_PATH_BYTES):
        raise BuildError(f"invalid asset path length: {len(path_bytes)} bytes")
    try:
        path = path_bytes.decode("ascii")
    except UnicodeDecodeError as exc:
        raise BuildError(f"non-ASCII asset path: {path_bytes!r}") from exc
    if "\\" in path or any(ord(ch) < 0x20 or ord(ch) == 0x7F for ch in path):
        raise BuildError(f"invalid asset path: {path!r}")
    if not path.startswith(ALLOWED_PREFIXES):
        raise BuildError(f"extraneous asset path: {path}")
    if any(ch in path for ch in ':<>"|?*') or any(
            not part or part.endswith((".", " ")) for part in path.split("/")):
        raise BuildError(f"invalid asset path: {path}")
    return path


@dataclass(frozen=True)
class Override:
    """One asset path replaced by bytes from a tracked client-repo file."""

    asset_path: str
    replacement_path: str
    data: bytes


def validate_replacement_path(text: str, source: str, lineno: int) -> str:
    try:
        raw = text.encode("ascii")
    except UnicodeEncodeError as exc:
        raise BuildError(f"{source}:{lineno}: non-ASCII replacement path: {text!r}") from exc
    if not (1 <= len(raw) <= MAX_PATH_BYTES) or text.startswith("/") or "\\" in text:
        raise BuildError(f"{source}:{lineno}: invalid replacement path: {text!r}")
    if any(ord(ch) < 0x20 or ord(ch) == 0x7F for ch in text) or any(
            ch in text for ch in ':<>"|?*'):
        raise BuildError(f"{source}:{lineno}: invalid replacement path: {text!r}")
    if any(not part or part in (".", "..") or part.endswith((".", " "))
           for part in text.split("/")):
        raise BuildError(f"{source}:{lineno}: invalid replacement path: {text!r}")
    return text


def parse_override_file(data: bytes, source: str) -> dict[str, tuple[str, str]]:
    """Parse '<asset path> = <replacement file>' lines; blank lines and # comments are ignored."""
    try:
        text = data.decode("utf-8-sig")
    except UnicodeDecodeError as exc:
        raise BuildError(f"{source}: override file is not UTF-8") from exc
    mapping: dict[str, tuple[str, str]] = {}
    for lineno, raw in enumerate(text.splitlines(), 1):
        line = raw.split("#", 1)[0].strip()
        if not line:
            continue
        if "=" not in line:
            raise BuildError(
                f"{source}:{lineno}: expected '<asset path> = <replacement file>'")
        left, right = line.split("=", 1)
        asset = left.strip()
        replacement = right.strip()
        if not asset or not replacement:
            raise BuildError(
                f"{source}:{lineno}: expected '<asset path> = <replacement file>'")
        try:
            asset_path = validate_asset_path(asset.encode("ascii"))
        except UnicodeEncodeError as exc:
            raise BuildError(f"{source}:{lineno}: non-ASCII asset path: {asset!r}") from exc
        except BuildError as exc:
            raise BuildError(f"{source}:{lineno}: {exc}") from exc
        replacement_path = validate_replacement_path(replacement, source, lineno)
        key = asset_path.lower()
        if key in mapping:
            raise BuildError(f"{source}:{lineno}: duplicate asset path: {asset_path}")
        mapping[key] = (asset_path, replacement_path)
    return mapping


def default_override_location(client_dir: Path) -> tuple[Path, Path]:
    """Prefer the client checkout's tools/pak_override.txt, else the one beside this script."""
    local = client_dir / DEFAULT_OVERRIDE_FILE
    if local.is_file():
        return local, client_dir
    script_root = Path(__file__).resolve().parents[1]
    return script_root / DEFAULT_OVERRIDE_FILE, script_root


def _replacement_is_tracked(root: Path, rel: str) -> bool:
    probe = run_git(root, ["rev-parse", "--is-inside-work-tree"], check=False)
    if probe.returncode != 0 or probe.stdout.strip() != b"true":
        return True
    tracked = run_git(root, ["ls-files", "--error-unmatch", "--", rel], check=False)
    return tracked.returncode == 0


def load_override_file(path: Path | None, client_dir: Path | None = None) -> dict[str, Override]:
    client_root = Path.cwd() if client_dir is None else client_dir
    if path is None:
        path, base = default_override_location(client_root)
    else:
        base = client_root
        if not path.is_absolute():
            path = client_root / path
    try:
        data = path.read_bytes()
    except OSError as exc:
        raise BuildError(f"cannot read override file {path}: {exc}") from exc
    overrides: dict[str, Override] = {}
    for key, (asset_path, replacement_path) in parse_override_file(data, str(path)).items():
        file_path = base / replacement_path
        if not file_path.is_file():
            raise BuildError(f"{path}: replacement file not found: {replacement_path}")
        if not _replacement_is_tracked(base, replacement_path):
            raise BuildError(
                f"{path}: replacement is not tracked in the client repo: {replacement_path}")
        try:
            replacement_data = file_path.read_bytes()
        except OSError as exc:
            raise BuildError(
                f"{path}: cannot read replacement {replacement_path}: {exc}") from exc
        overrides[key] = Override(asset_path, replacement_path, replacement_data)
    return overrides


def list_tree(assets_repo: Path, lock: str) -> list[tuple[str, str]]:
    """Return (path, blob oid) pairs for one locked assets commit."""
    verify = run_git(assets_repo, ["cat-file", "-t", lock], check=False)
    if verify.returncode != 0 or verify.stdout.strip() != b"commit":
        raise BuildError(f"invalid lock {lock}: not a commit in {assets_repo}")
    raw = run_git(assets_repo, ["ls-tree", "-r", "-z", "--full-tree", lock]).stdout
    entries: list[tuple[str, str]] = []
    seen: set[str] = set()
    for record in raw.split(b"\0"):
        if not record:
            continue
        try:
            meta, path_bytes = record.split(b"\t", 1)
            mode, kind, oid_bytes = meta.split(b" ")
        except ValueError as exc:
            raise BuildError(f"malformed ls-tree entry for {lock}") from exc
        if path_bytes in (b".gitignore", b".gitattributes", b"link.ps1", b"README.md"):
            continue
        path = validate_asset_path(path_bytes)
        if kind != b"blob" or mode not in (b"100644", b"100755"):
            raise BuildError(f"unsupported asset entry {path!r} in {lock}")
        key = path.lower()
        if key in seen:
            raise BuildError(f"duplicate asset path (case-insensitive): {path}")
        seen.add(key)
        entries.append((path, oid_bytes.decode("ascii")))
    entries.sort(key=lambda item: item[0].encode("ascii"))
    if len(entries) > MAX_FILES_PER_VERSION:
        raise BuildError(f"too many files in {lock}: {len(entries)}")
    return entries


class MszipCompressor:
    def __init__(self):
        if os.name != "nt":
            raise BuildError("MSZIP compression requires Windows Cabinet.dll")
        lib = ctypes.WinDLL("Cabinet.dll", use_last_error=True)
        ptr = ctypes.c_void_p
        size_t = ctypes.c_size_t
        bool_t = wintypes.BOOL
        lib.CreateCompressor.argtypes = [wintypes.ULONG, ptr, ctypes.POINTER(ptr)]
        lib.CreateCompressor.restype = bool_t
        lib.Compress.argtypes = [ptr, ptr, size_t, ptr, size_t, ctypes.POINTER(size_t)]
        lib.Compress.restype = bool_t
        lib.CloseCompressor.argtypes = [ptr]
        lib.CloseCompressor.restype = bool_t
        self.lib = lib
        self.handle = ptr()
        if not lib.CreateCompressor(COMPRESS_ALGORITHM_MSZIP, None, ctypes.byref(self.handle)):
            raise BuildError(f"CreateCompressor failed (error {ctypes.get_last_error()})")

    def close(self) -> None:
        if self.handle:
            self.lib.CloseCompressor(self.handle)
            self.handle = None

    def __enter__(self):
        return self

    def __exit__(self, exc_type, exc, tb):
        self.close()

    def compress(self, raw: bytes) -> bytes:
        """Return MSZIP bytes only if strictly smaller than raw."""
        if len(raw) <= 1:
            return raw
        capacity = len(raw) + 1024
        for _ in range(8):
            buffer = ctypes.create_string_buffer(capacity)
            produced = ctypes.c_size_t(capacity)
            ok = self.lib.Compress(
                self.handle, raw, len(raw), buffer, capacity, ctypes.byref(produced)
            )
            if ok:
                if 0 < produced.value < len(raw):
                    return buffer.raw[:produced.value]
                return raw
            error = ctypes.get_last_error()
            if error == ERROR_INSUFFICIENT_BUFFER and produced.value > capacity:
                capacity = produced.value
                continue
            raise BuildError(f"MSZIP Compress failed (error {error})")
        raise BuildError("MSZIP Compress failed: output buffer did not converge")


def collect_locks(client_dir: Path, since: str | None) -> list[str]:
    if since is None:
        return [read_current_lock(client_dir / "assets.lock")]

    resolved = run_git(
        client_dir, ["rev-parse", "--verify", "--quiet", "--end-of-options", f"{since}^{{commit}}"], check=False
    )
    if resolved.returncode != 0:
        raise BuildError(f"invalid --since commit: {since}")
    since_sha = resolved.stdout.decode("ascii", "replace").strip()
    if not since_sha:
        raise BuildError(f"invalid --since commit: {since}")

    descendants = run_git(
        client_dir, ["rev-list", "--all", "--ancestry-path", f"{since_sha}.."]
    ).stdout.decode("ascii").split()
    commits = [since_sha] + sorted(set(descendants) - {since_sha})

    queries = "".join(f"{commit}:assets.lock\n" for commit in commits).encode("ascii")
    stream = io.BytesIO(run_git(client_dir, ["cat-file", "--batch"], data=queries).stdout)
    locks = set()
    for commit in commits:
        header = stream.readline().split()
        if header[-1:] == [b"missing"]:
            continue
        if len(header) != 3 or header[1] != b"blob":
            raise BuildError(f"{commit}: expected a regular assets.lock file")
        data = stream.read(int(header[2]))
        if stream.read(1) != b"\n":
            raise BuildError("incomplete git cat-file output")
        locks.add(parse_lock(data, f"{commit}:assets.lock"))
    if not locks:
        raise BuildError(f"no assets.lock found in {since} or its descendants")
    return sorted(locks)


def build_pack(assets_repo: Path, locks: list[str], cook=None, overrides=None) -> bytes:
    locks = sorted(set(locks))
    overrides = overrides or {}
    if not locks:
        raise BuildError("no asset versions to pack")
    if len(locks) > MAX_VERSIONS:
        raise BuildError(f"too many versions: {len(locks)}")

    blobs: dict[bytes, bytes] = {}
    oid_digests: dict[tuple[str, str], bytes] = {}
    version_files: dict[str, list[tuple[str, bytes]]] = {}
    total_raw = 0

    for lock in locks:
        files: list[tuple[str, bytes]] = []
        for path, oid in list_tree(assets_repo, lock):
            override = overrides.get(path.lower())
            suffix = Path(path).suffix.lower() if cook else ""
            if override is not None:
                key = ("override", path.lower(), suffix)
            else:
                key = (oid, suffix)
            digest = oid_digests.get(key)
            if digest is None:
                if override is not None:
                    content = override.data if isinstance(override, Override) else override
                    if not (1 <= len(content) <= MAX_BLOB_RAW):
                        raise BuildError(
                            f"{lock}:{path}: replacement size {len(content)} outside 1..{MAX_BLOB_RAW}"
                        )
                else:
                    try:
                        content = run_git(assets_repo, ["cat-file", "blob", oid]).stdout
                    except BuildError as exc:
                        raise BuildError(f"{lock}:{path}: {exc}") from exc
                    if not (1 <= len(content) <= MAX_BLOB_RAW):
                        raise BuildError(
                            f"{lock}:{path}: raw blob size {len(content)} outside 1..{MAX_BLOB_RAW}"
                        )
                if cook:
                    try:
                        content = cook(path, content)
                    except (ImportError, ValueError, RuntimeError, OSError, subprocess.CalledProcessError) as exc:
                        raise BuildError(f"{lock}:{path}: {exc}") from exc
                    if len(content) > MAX_BLOB_RAW:
                        raise BuildError(f"{lock}:{path}: cooked asset exceeds {MAX_BLOB_RAW // (1024 * 1024)} MiB")
                digest = hashlib.sha256(content).digest()
                oid_digests[key] = digest
                if digest not in blobs:
                    if len(blobs) >= MAX_BLOBS:
                        raise BuildError(f"too many blobs: more than {MAX_BLOBS}")
                    total_raw += len(content)
                    if total_raw > MAX_TOTAL_RAW:
                        raise BuildError(f"total raw payload exceeds {MAX_TOTAL_RAW} bytes")
                    blobs[digest] = content
            files.append((path, digest))
        version_files[lock] = files

    ordered_digests = sorted(blobs)
    blob_index = {digest: i for i, digest in enumerate(ordered_digests)}

    index = bytearray(struct.pack("<I", len(ordered_digests)))
    payload_parts: list[bytes] = []
    with MszipCompressor() as compressor:
        for digest in ordered_digests:
            raw = blobs.pop(digest)
            stored = compressor.compress(raw)
            index += digest
            index += struct.pack("<II", len(stored), len(raw))
            payload_parts.append(stored)

    index += struct.pack("<I", len(locks))
    for lock in locks:
        files = version_files[lock]
        index += lock.encode("ascii")
        index += struct.pack("<I", len(files))
        for path, digest in files:
            path_bytes = path.encode("ascii")
            index += struct.pack("<H", len(path_bytes))
            index += path_bytes
            index += struct.pack("<I", blob_index[digest])

    if len(index) > MAX_INDEX_BYTES:
        raise BuildError(f"index is {len(index)} bytes, over {MAX_INDEX_BYTES} limit")

    header = (COOKED_MAGIC if cook else MAGIC) + struct.pack("<I", len(index)) + hashlib.sha256(index).digest()
    return header + bytes(index) + b"".join(payload_parts)


def atomic_write(path: Path, data: bytes) -> None:
    try:
        path.parent.mkdir(parents=True, exist_ok=True)
    except OSError as exc:
        raise BuildError(f"cannot create output directory {path.parent}: {exc}") from exc

    temp_name: str | None = None
    fd: int | None = None
    try:
        fd, temp_name = tempfile.mkstemp(
            prefix=f".{path.name}.", suffix=".tmp", dir=os.fspath(path.parent)
        )
        with os.fdopen(fd, "wb") as handle:
            fd = None
            handle.write(data)
            handle.flush()
        os.replace(temp_name, path)
        temp_name = None
    except OSError as exc:
        raise BuildError(f"cannot write {path}: {exc}") from exc
    finally:
        if fd is not None:
            try:
                os.close(fd)
            except OSError:
                pass
        if temp_name is not None:
            try:
                os.unlink(temp_name)
            except OSError:
                pass


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Build the TriggerOn asset pack.")
    parser.add_argument("--assets", required=True, type=Path, help="local game_assets git repository")
    parser.add_argument("--output", required=True, type=Path, help="output .pak path")
    parser.add_argument("--since", help="include assets.lock from this client commit and all descendants")
    parser.add_argument("--cook", action="store_true", help="convert assets to runtime data before packing")
    parser.add_argument("--override-file", type=Path,
                        help="asset substitution list (default: tools/pak_override.txt)")
    args = parser.parse_args(argv)

    try:
        assets_repo = args.assets.resolve()
        if not assets_repo.is_dir():
            raise BuildError(f"assets repository not found: {args.assets}")
        client_dir = Path.cwd()
        locks = collect_locks(client_dir, args.since)
        overrides = load_override_file(args.override_file, client_dir)
        if args.output.suffix.lower() != ".pak":
            raise BuildError("output must have a .pak extension")
        if args.cook:
            from cook_assets import Cooker
            with tempfile.TemporaryDirectory() as tmp:
                data = build_pack(assets_repo, locks, Cooker(Path(tmp)), overrides=overrides)
        else:
            data = build_pack(assets_repo, locks, overrides=overrides)
        atomic_write(args.output, data)
        print(f"{args.output}: {len(locks)} asset version(s), {len(data):,} bytes, SHA256 {hashlib.sha256(data).hexdigest()}")
    except BuildError as exc:
        print(f"build_pak: error: {exc}", file=sys.stderr)
        return 1
    except OSError as exc:
        print(f"build_pak: error: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
