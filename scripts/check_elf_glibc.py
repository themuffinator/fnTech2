#!/usr/bin/env python3
"""Fail when packaged Linux ELF binaries require a newer GLIBC version than allowed.

Adapted from fnTech3's scripts/check_elf_glibc.py (GPL-2.0-or-later).
"""

from __future__ import annotations

import argparse
import itertools
import re
import subprocess
import sys
import tarfile
import tempfile
from dataclasses import dataclass
from pathlib import Path

GLIBC_VERSION_RE = re.compile(r"\bGLIBC_(\d+(?:\.\d+)*)\b")
GLIBC_VALUE_RE = re.compile(r"^\d+(?:\.\d+)*$")


@dataclass(frozen=True)
class ElfGlibcReport:
    path: Path
    versions: tuple[str, ...]

    @property
    def max_version(self) -> str | None:
        if not self.versions:
            return None
        return max(self.versions, key=parse_version)


def parse_version(value: str) -> tuple[int, ...]:
    if not GLIBC_VALUE_RE.fullmatch(value):
        raise ValueError(f"invalid GLIBC version: {value!r}")
    return tuple(int(part) for part in value.split("."))


def version_greater(left: str, right: str) -> bool:
    left_parts = parse_version(left)
    right_parts = parse_version(right)
    width = max(len(left_parts), len(right_parts))
    padded_left = tuple(itertools.islice(itertools.chain(left_parts, itertools.repeat(0)), width))
    padded_right = tuple(itertools.islice(itertools.chain(right_parts, itertools.repeat(0)), width))
    return padded_left > padded_right


def is_elf(path: Path) -> bool:
    try:
        with path.open("rb") as fp:
            return fp.read(4) == b"\x7fELF"
    except OSError:
        return False


def read_glibc_versions(path: Path) -> tuple[str, ...]:
    result = subprocess.run(
        ["readelf", "--version-info", str(path)],
        text=True,
        capture_output=True,
        check=False,
    )
    if result.returncode != 0:
        detail = result.stderr.strip() or result.stdout.strip() or "readelf failed"
        raise RuntimeError(f"{path}: {detail}")
    versions = {
        match.group(1)
        for match in GLIBC_VERSION_RE.finditer(result.stdout + "\n" + result.stderr)
    }
    return tuple(sorted(versions, key=parse_version))


def scan_paths(paths: list[Path]) -> list[ElfGlibcReport]:
    reports: list[ElfGlibcReport] = []
    with tempfile.TemporaryDirectory(prefix="fntech2_elf_scan_") as tmp:
        tmp_dir = Path(tmp)
        elf_files: list[Path] = []
        for raw in paths:
            p = raw.expanduser().resolve()
            if not p.exists():
                raise FileNotFoundError(f"scan path does not exist: {p}")
            if p.is_file() and p.name.lower().endswith((".tar.gz", ".tgz", ".tar.xz", ".tar")):
                with tarfile.open(p, "r:*") as tf:
                    for idx, member in enumerate(tf.getmembers()):
                        if not member.isfile():
                            continue
                        extracted = tf.extractfile(member)
                        if extracted is None:
                            continue
                        head = extracted.read(4)
                        if head != b"\x7fELF":
                            continue
                        dest = tmp_dir / f"{idx}_{Path(member.name).name}"
                        dest.write_bytes(head + extracted.read())
                        elf_files.append(dest)
            elif p.is_dir():
                for item in sorted(p.rglob("*")):
                    if item.is_file() and is_elf(item):
                        elf_files.append(item)
            elif p.is_file() and is_elf(p):
                elf_files.append(p)
        for elf in elf_files:
            reports.append(ElfGlibcReport(path=elf, versions=read_glibc_versions(elf)))
    return reports


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Fail when Linux ELF files require a newer GLIBC version than allowed."
    )
    parser.add_argument("paths", nargs="+", type=Path, help="ELF files, directories, or .tar.gz archives")
    parser.add_argument("--max-glibc", required=True, help="Highest allowed GLIBC version (e.g. 2.39)")
    parser.add_argument("--require-elf", action="store_true")
    args = parser.parse_args(argv)

    max_allowed = args.max_glibc
    if max_allowed.startswith("GLIBC_"):
        max_allowed = max_allowed[len("GLIBC_") :]
    try:
        parse_version(max_allowed)
    except ValueError:
        print(f"Invalid --max-glibc value: {args.max_glibc}", file=sys.stderr)
        return 2

    try:
        reports = scan_paths(args.paths)
    except (OSError, RuntimeError, tarfile.TarError) as exc:
        print(f"check_elf_glibc.py: {exc}", file=sys.stderr)
        return 1

    if args.require_elf and not reports:
        print("check_elf_glibc.py: no ELF files found to scan.", file=sys.stderr)
        return 1

    violations = [
        r for r in reports if r.max_version is not None and version_greater(r.max_version, max_allowed)
    ]
    if violations:
        print(f"GLIBC baseline violations (max allowed GLIBC_{max_allowed}):", file=sys.stderr)
        for r in violations:
            print(f"  {r.path.name}: requires GLIBC_{r.max_version}", file=sys.stderr)
        return 1

    highest = max((r.max_version for r in reports if r.max_version is not None), key=parse_version, default=None)
    if highest is None:
        print(f"OK ELF GLIBC: checked {len(reports)} ELF file(s); no GLIBC version tags found.")
    else:
        print(f"OK ELF GLIBC: checked {len(reports)} ELF file(s); highest requirement is GLIBC_{highest} (limit GLIBC_{max_allowed}).")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
