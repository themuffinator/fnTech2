#!/usr/bin/env python3
"""Deterministic engine sidecar package (fntech2-pkg.fnz) builder and validator.

Adapted from fnTech3's scripts/root_archive.py (GPL-2.0-or-later) for fnTech2's
twenty-two canonical id Tech 2 startup profiles.

Rules enforced mechanically:
- Fixed ZIP metadata (timestamp 1980-01-01 00:00:00, UNIX create_system=3,
  mode 0o644, sorted archive entries, LF text normalization for JSON/fog/ent)
  so repeated builds are byte-identical across Windows, Linux, and macOS.
- Strict profile-scoped namespace: games/<canonical-profile>/<gamedir>/<qpath>.
- Strict engine-sidecar allowlist ONLY:
    * maps/<subpath>.azb            (precompiled BSP acoustic zones, AUD-03)
    * maps/<subpath>.lights.json    (static map light sidecars, REND-08)
    * maps/<subpath>.fog            (map fog preset sidecars, REND-12)
    * maps/<subpath>@<4-hex>.ent    (strictly CRC-hashed opt-in softlock fixes, CORE-03)
    * captions/<name>.json          (universal closed-caption packs, AUD-04)
    * hud/<name>.json or fntech2-hud.json (HUD layout/anchoring presets)
- Rejects retail/proprietary extensions, unscoped paths, unknown profile keys,
  traversal, drive letters, backslashes, control chars, symlinks, overlong
  member names (>= 256 UTF-8 bytes), case-insensitive duplicates, and invalid
  JSON/.lights.json/.azb/.fog payloads.
"""

from __future__ import annotations

import json
import math
import os
import re
import struct
import zipfile
from pathlib import Path
from typing import Iterable

ROOT = Path(__file__).resolve().parents[1]
SIDECAR_ARCHIVE_NAME = "fntech2-pkg.fnz"
PKG_ROOT = ROOT / "pkg"
MAX_ZPATH_BYTES = 256
STATIC_LIGHT_MAX_BYTES = 256 * 1024
STATIC_LIGHT_MAX_LIGHTS = 128

# Canonical Com_ActiveGameProfile()->key values (22 profiles), never aliases.
CANONICAL_PROFILES: tuple[str, ...] = (
    "q1",
    "q1re",
    "qw",
    "hexen2",
    "hw",
    "q2",
    "q2-demo",
    "q2-test",
    "q2re",
    "kmq2",
    "sin",
    "heretic2",
    "kingpin",
    "daikatana",
    "sof",
    "anachronox",
    "gravitybone",
    "tfol",
    "aqtion",
    "dday",
    "paintball2",
    "ufoai",
)

_CRC_ENT_RE = re.compile(r"^maps/.+@[0-9a-fA-F]{4}\.ent$", re.IGNORECASE)
_TEXT_NORMALIZE_SUFFIXES = (".json", ".fog", ".ent")

DEFAULT_REQUIRED_ASSETS: tuple[str, ...] = (
    "games/q1/id1/captions/q1.json",
    "games/q1/id1/hud/fntech2-hud.json",
    "games/q1re/id1/captions/q1re.json",
    "games/q2/baseq2/captions/q2.json",
    "games/q2/baseq2/hud/fntech2-hud.json",
    "games/q2re/baseq2/captions/q2re.json",
    "games/q2re/baseq2/hud/fntech2-hud.json",
)


def _path_is_relative_to(path: Path, parent: Path) -> bool:
    try:
        path.relative_to(parent)
        return True
    except ValueError:
        return False


def archive_member_name(dest_relative: Path | str) -> str:
    name = dest_relative.as_posix() if isinstance(dest_relative, Path) else str(dest_relative)
    if not name:
        raise ValueError("Sidecar archive entry name must not be empty")
    if "\\" in name:
        raise ValueError(f"Sidecar archive entry must use forward slashes: {name}")
    if name.startswith("/") or name.endswith("/"):
        raise ValueError(f"Sidecar archive entry must be a relative file path: {name}")
    parts = name.split("/")
    if any(part in {"", ".", ".."} for part in parts):
        raise ValueError(f"Sidecar archive entry contains unsafe path component: {name}")
    if any(":" in part for part in parts):
        raise ValueError(f"Sidecar archive entry must not contain a drive prefix or stream name: {name}")
    if any(any(ord(ch) < 32 or ord(ch) == 127 for ch in part) for part in parts):
        raise ValueError(f"Sidecar archive entry contains control character: {name!r}")
    if len(name.encode("utf-8")) >= MAX_ZPATH_BYTES:
        raise ValueError(f"Sidecar archive entry exceeds MAX_ZPATH ({MAX_ZPATH_BYTES}): {name}")
    return name


def is_allowed_sidecar_qpath(qpath: str) -> bool:
    lower = qpath.lower()
    if lower.startswith("maps/"):
        sub = qpath[5:]
        if not sub:
            return False
        if lower.endswith(".azb") and len(sub) > 4:
            return True
        if lower.endswith(".lights.json") and len(sub) > 12:
            return True
        if lower.endswith(".fog") and len(sub) > 4:
            return True
        if _CRC_ENT_RE.match(qpath):
            stem = sub[:-9]
            return bool(stem) and not stem.endswith("/")
        return False
    if lower.startswith("captions/"):
        sub = qpath[9:]
        return bool(sub) and "/" not in sub and lower.endswith(".json") and len(sub) > 5
    if lower.startswith("hud/"):
        sub = qpath[4:]
        return bool(sub) and "/" not in sub and lower.endswith(".json") and len(sub) > 5
    if lower == "fntech2-hud.json":
        return True
    return False


def sidecar_member_name(dest_relative: Path | str) -> str:
    name = archive_member_name(dest_relative)
    parts = name.split("/")
    if len(parts) < 4 or parts[0] != "games" or parts[1] not in CANONICAL_PROFILES:
        raise ValueError(
            f"Sidecar asset must use games/<canonical-profile>/<gamedir>/<qpath>: {name}"
        )
    qpath = "/".join(parts[3:])
    if not is_allowed_sidecar_qpath(qpath):
        raise ValueError(f"Disallowed sidecar asset path (not an engine-owned sidecar): {name}")
    return name


def validate_sidecar_payload(name: str, payload: bytes) -> None:
    lower = name.lower()
    if len(payload) == 0:
        raise ValueError(f"{name}: payload must not be empty")
    if lower.endswith(".azb"):
        if len(payload) < 12 or payload[:4] != b"FQAZ":
            raise ValueError(f"{name}: invalid FQAZ audio-zone header")
        version = struct.unpack_from("<I", payload, 4)[0]
        if version not in (1, 2, 3):
            raise ValueError(f"{name}: unsupported FQAZ version {version}")
        return

    if lower.endswith(".lights.json"):
        if len(payload) > STATIC_LIGHT_MAX_BYTES:
            raise ValueError(f"{name}: exceeds {STATIC_LIGHT_MAX_BYTES} bytes")
        if b"\x00" in payload:
            raise ValueError(f"{name}: contains NUL byte")

        def unique(pairs):
            keys = [k for k, _ in pairs]
            if len(keys) != len(set(keys)):
                raise ValueError(f"{name}: duplicate JSON key")
            return dict(pairs)

        def refuse_const(c: str):
            raise ValueError(f"{name}: non-finite number {c}")

        doc = json.loads(payload.decode("utf-8"), object_pairs_hook=unique, parse_constant=refuse_const)
        if not isinstance(doc, dict) or doc.get("version") != 1:
            raise ValueError(f"{name}: expected version 1 lights JSON object")
        lights = doc.get("lights", [])
        if not isinstance(lights, list) or len(lights) > STATIC_LIGHT_MAX_LIGHTS:
            raise ValueError(f"{name}: lights must be a list of at most {STATIC_LIGHT_MAX_LIGHTS} entries")
        for idx, entry in enumerate(lights):
            if not isinstance(entry, dict):
                raise ValueError(f"{name}: light {idx} is not an object")
            origin = entry.get("origin")
            if (not isinstance(origin, list) or len(origin) != 3 or
                    not all(isinstance(v, (int, float)) and not isinstance(v, bool) and math.isfinite(v) for v in origin)):
                raise ValueError(f"{name}: light {idx} missing valid origin")
        return

    if lower.endswith(".json"):
        if b"\x00" in payload:
            raise ValueError(f"{name}: contains NUL byte")

        def unique(pairs):
            keys = [k for k, _ in pairs]
            if len(keys) != len(set(keys)):
                raise ValueError(f"{name}: duplicate JSON key")
            return dict(pairs)

        doc = json.loads(payload.decode("utf-8"), object_pairs_hook=unique)
        if not isinstance(doc, dict):
            raise ValueError(f"{name}: top-level JSON must be an object")
        return

    if lower.endswith(".fog"):
        if b"\x00" in payload:
            raise ValueError(f"{name}: contains NUL byte")
        text = payload.decode("utf-8")
        if not text.strip():
            raise ValueError(f"{name}: empty fog sidecar")
        return

    if lower.endswith(".ent"):
        if b"\x00" in payload:
            raise ValueError(f"{name}: contains NUL byte")
        text = payload.decode("utf-8")
        if "{" not in text or "}" not in text:
            raise ValueError(f"{name}: invalid .ent entity block")


def iter_package_assets(package_root: Path = PKG_ROOT) -> list[tuple[Path, Path]]:
    package_root = package_root.expanduser()
    resolved_root = package_root.resolve()
    if not package_root.is_dir():
        raise FileNotFoundError(f"Missing sidecar source directory: {package_root}")

    assets: list[tuple[Path, Path]] = []
    for source in sorted(package_root.rglob("*"), key=lambda p: p.as_posix().lower()):
        if source.is_symlink():
            raise ValueError(f"Sidecar package asset must not be a symbolic link: {source}")
        if not source.is_file():
            continue
        if not _path_is_relative_to(source.resolve(), resolved_root):
            raise ValueError(f"Sidecar package asset escapes package root: {source}")
        rel = source.relative_to(package_root)
        if rel.name == ".gitkeep":
            continue
        sidecar_member_name(rel)
        assets.append((source, rel))

    if not assets:
        raise FileNotFoundError(f"No sidecar assets found under {package_root}")
    return assets


def _normalized_payload(name: str, raw: bytes) -> bytes:
    if name.lower().endswith(_TEXT_NORMALIZE_SUFFIXES):
        return raw.replace(b"\r\n", b"\n")
    return raw


def validate_sidecar_archive(
    archive_path: Path,
    *,
    required_assets: Iterable[str] | None = DEFAULT_REQUIRED_ASSETS,
) -> list[str]:
    """Validate an existing fntech2-pkg.fnz archive; return validated member names."""
    seen: set[str] = set()
    names: list[str] = []
    with zipfile.ZipFile(archive_path, "r") as zf:
        bad = zf.testzip()
        if bad is not None:
            raise ValueError(f"{archive_path.name}: CRC check failed on {bad}")
        for info in zf.infolist():
            if info.is_dir():
                continue
            unix_mode = (info.external_attr >> 16) & 0o170000
            if unix_mode == 0o120000:
                raise ValueError(f"{archive_path.name}: symlink entry not permitted: {info.filename}")
            safe = sidecar_member_name(info.filename)
            key = safe.lower()
            if key in seen:
                raise ValueError(f"{archive_path.name}: duplicate entry key: {safe}")
            seen.add(key)
            payload = zf.read(info)
            validate_sidecar_payload(safe, payload)
            names.append(safe)

    if not names:
        raise ValueError(f"{archive_path.name}: sidecar archive is empty")

    if required_assets is not None:
        present = set(names)
        missing = [req for req in required_assets if req not in present]
        if missing:
            raise ValueError(
                f"{archive_path.name}: missing required sidecar assets: {', '.join(missing[:8])}"
            )
    return names


def write_sidecar_archive(
    archive_path: Path,
    *,
    package_root: Path = PKG_ROOT,
    assets: Iterable[tuple[Path, Path]] | None = None,
    required_assets: Iterable[str] | None = DEFAULT_REQUIRED_ASSETS,
) -> Path:
    archive_path = archive_path.expanduser()
    package_root = package_root.expanduser()
    resolved_root = package_root.resolve()
    if _path_is_relative_to(archive_path.resolve(), resolved_root):
        raise ValueError(f"Archive output must not be inside package source tree: {archive_path}")

    archive_assets = list(iter_package_assets(package_root) if assets is None else assets)
    archive_assets.sort(key=lambda pair: sidecar_member_name(pair[1]).lower())

    archive_path.parent.mkdir(parents=True, exist_ok=True)
    temp_path = archive_path.with_name(f"{archive_path.name}.tmp")
    if temp_path.exists():
        temp_path.unlink()

    try:
        with zipfile.ZipFile(temp_path, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
            seen: set[str] = set()
            for source, dest_rel in archive_assets:
                source = source.expanduser()
                if not source.is_file():
                    raise FileNotFoundError(f"Missing sidecar asset: {source}")
                if source.is_symlink():
                    raise ValueError(f"Sidecar asset must not be a symlink: {source}")
                if not _path_is_relative_to(source.resolve(), resolved_root):
                    raise ValueError(f"Sidecar asset escapes package root: {source}")
                arcname = sidecar_member_name(dest_rel)
                key = arcname.lower()
                if key in seen:
                    raise ValueError(f"Duplicate sidecar entry: {arcname}")
                seen.add(key)

                payload = _normalized_payload(arcname, source.read_bytes())
                validate_sidecar_payload(arcname, payload)

                info = zipfile.ZipInfo(arcname)
                info.create_system = 3  # Fixed UNIX metadata for cross-OS determinism.
                info.compress_type = zipfile.ZIP_DEFLATED
                info.date_time = (1980, 1, 1, 0, 0, 0)
                info.external_attr = 0o644 << 16
                zf.writestr(info, payload)

        validate_sidecar_archive(temp_path, required_assets=required_assets)
        os.replace(temp_path, archive_path)
    finally:
        if temp_path.exists():
            temp_path.unlink()

    return archive_path
