#!/usr/bin/env python3
"""Verify fnTech2 release packages, sidecar archives, and staging layouts.

Checks:
1. Engine-only zero-retail/zero-proprietary audit (via scripts/package_release.py).
2. Required documentation files (README.html, LICENSE, CREDITS.md,
   THIRD_PARTY_NOTICES.md, MIGRATION.md).
3. Complete offline HTML player manual (manual/index.html + every guide page + assets).
4. Validated deterministic engine sidecar package (fntech2-pkg.fnz) containing all
   required profile-scoped engine sidecars.
5. Unified Windows PE architecture integrity (x64 launcher/win64, x86 win32).
"""

from __future__ import annotations

import argparse
import sys
import tarfile
import tempfile
import zipfile
from pathlib import Path
from typing import Sequence

sys.path.insert(0, str(Path(__file__).resolve().parent))

import package_release
import player_manual
import sidecar_pkg
import windows_pe

REQUIRED_DOC_ENTRIES: tuple[str, ...] = (
    "README.html",
    "LICENSE",
    "CREDITS.md",
    "THIRD_PARTY_NOTICES.md",
    "MIGRATION.md",
    sidecar_pkg.SIDECAR_ARCHIVE_NAME,
)


def _strip_single_prefix(names: list[str]) -> list[str]:
    if not names:
        return names
    first_parts = {name.split("/", 1)[0] for name in names if "/" in name}
    if len(first_parts) == 1 and all("/" in name for name in names):
        prefix = next(iter(first_parts)) + "/"
        return [name[len(prefix):] for name in names]
    return names


def _verify_common_entries(rel_names: list[str], label: str) -> None:
    present = set(rel_names)
    expected = list(REQUIRED_DOC_ENTRIES) + player_manual.manual_entries()
    missing = [entry for entry in expected if entry not in present]
    if missing:
        raise ValueError(
            f"{label} is missing required release entries: {', '.join(missing[:10])}"
        )


def verify_release_layout(target: Path) -> str:
    target = target.expanduser().resolve()
    if not target.exists():
        raise FileNotFoundError(f"Release target not found: {target}")

    if target.is_file() and target.suffix.lower() == ".fnz":
        names = sidecar_pkg.validate_sidecar_archive(target)
        return f"sidecar package ok: {target.name} ({len(names)} validated profile-scoped entries)"

    if target.is_dir():
        violations = package_release.audit_directory(target)
        if violations:
            raise ValueError("Engine-only audit failed:\n  - " + "\n  - ".join(violations))
        rel_names = sorted(
            p.relative_to(target).as_posix() for p in target.rglob("*") if p.is_file()
        )
        _verify_common_entries(rel_names, str(target))
        sidecar_pkg.validate_sidecar_archive(target / sidecar_pkg.SIDECAR_ARCHIVE_NAME)
        return f"release directory ok: {target} ({len(rel_names)} files, manual + {sidecar_pkg.SIDECAR_ARCHIVE_NAME} verified)"

    lower = target.name.lower()
    if lower.endswith(".zip"):
        violations = package_release.audit_archive(target)
        if violations:
            raise ValueError("Engine-only audit failed:\n  - " + "\n  - ".join(violations))
        with zipfile.ZipFile(target, "r") as zf:
            bad = zf.testzip()
            if bad is not None:
                raise ValueError(f"{target.name}: ZIP CRC check failed on {bad}")
            raw_names = [info.filename for info in zf.infolist() if not info.is_dir()]
            rel_names = _strip_single_prefix(raw_names)
            _verify_common_entries(rel_names, target.name)

            # Validate full required inventory inside bundled fntech2-pkg.fnz
            fnz_members = [n for n in raw_names if n.endswith("/" + sidecar_pkg.SIDECAR_ARCHIVE_NAME) or n == sidecar_pkg.SIDECAR_ARCHIVE_NAME]
            if not fnz_members:
                raise ValueError(f"{target.name}: missing {sidecar_pkg.SIDECAR_ARCHIVE_NAME}")
            with tempfile.NamedTemporaryFile(suffix=".fnz", delete=False) as tf:
                tmp_fnz = Path(tf.name)
                tf.write(zf.read(fnz_members[0]))
            try:
                sidecar_pkg.validate_sidecar_archive(tmp_fnz)
            finally:
                tmp_fnz.unlink(missing_ok=True)

            # If unified Windows archive, verify PE architectures and imports
            rel_to_raw = dict(zip(rel_names, raw_names))
            if "win64/fntech2.exe" in rel_to_raw and "win32/fntech2.exe" in rel_to_raw:
                expected_pe = [
                    ("fntech2-launcher.exe", windows_pe.PE_AMD64),
                    ("win64/fntech2.exe", windows_pe.PE_AMD64),
                    ("win64/fntech2.ded.exe", windows_pe.PE_AMD64),
                    ("win32/fntech2.exe", windows_pe.PE_I386),
                    ("win32/fntech2.ded.exe", windows_pe.PE_I386),
                ]
                for rel_bin, want_arch in expected_pe:
                    if rel_bin not in rel_to_raw:
                        raise ValueError(f"{target.name}: unified Windows archive missing {rel_bin}")
                    pe = windows_pe.validate_windows_runtime_dependencies(
                        zf.read(rel_to_raw[rel_bin]), name=rel_bin, allow_msvc_crt=True
                    )
                    if pe is None or pe.machine != want_arch:
                        raise ValueError(
                            f"{target.name}: {rel_bin} has unexpected PE machine "
                            f"{hex(pe.machine) if pe else 'non-PE'} (expected {hex(want_arch)})"
                        )
        return f"release zip ok: {target.name} ({len(rel_names)} files, manual + {sidecar_pkg.SIDECAR_ARCHIVE_NAME} + PE verified)"

    if lower.endswith((".tar.gz", ".tgz", ".tar.xz", ".tar")):
        violations = package_release.audit_archive(target)
        if violations:
            raise ValueError("Engine-only audit failed:\n  - " + "\n  - ".join(violations))
        with tarfile.open(target, "r:*") as tf:
            members = [m for m in tf.getmembers() if m.isfile()]
            raw_names = [m.name for m in members]
            rel_names = _strip_single_prefix(raw_names)
            _verify_common_entries(rel_names, target.name)
            fnz_member = next(
                (m for m in members if m.name == sidecar_pkg.SIDECAR_ARCHIVE_NAME or m.name.endswith("/" + sidecar_pkg.SIDECAR_ARCHIVE_NAME)),
                None,
            )
            if fnz_member is None:
                raise ValueError(f"{target.name}: missing {sidecar_pkg.SIDECAR_ARCHIVE_NAME}")
            extracted = tf.extractfile(fnz_member)
            assert extracted is not None
            with tempfile.NamedTemporaryFile(suffix=".fnz", delete=False) as tmpf:
                tmp_fnz = Path(tmpf.name)
                tmpf.write(extracted.read())
            try:
                sidecar_pkg.validate_sidecar_archive(tmp_fnz)
            finally:
                tmp_fnz.unlink(missing_ok=True)
        return f"release tarball ok: {target.name} ({len(rel_names)} files, manual + {sidecar_pkg.SIDECAR_ARCHIVE_NAME} verified)"

    raise ValueError(f"Unsupported release layout target: {target}")


def main(argv: Sequence[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Verify fnTech2 release archives, directories, and fntech2-pkg.fnz sidecar packages."
    )
    parser.add_argument("targets", nargs="+", type=Path)
    args = parser.parse_args(argv)

    for target in args.targets:
        try:
            summary = verify_release_layout(target)
        except (OSError, tarfile.TarError, zipfile.BadZipFile, ValueError) as exc:
            print(f"verify_release_layout.py: {exc}", file=sys.stderr)
            return 1
        print(summary)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
