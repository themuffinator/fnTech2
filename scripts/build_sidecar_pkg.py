#!/usr/bin/env python3
"""Build or validate the deterministic fnTech2 engine sidecar archive (fntech2-pkg.fnz)."""

from __future__ import annotations

import argparse
import hashlib
import sys
from pathlib import Path
from typing import Sequence

sys.path.insert(0, str(Path(__file__).resolve().parent))

from sidecar_pkg import (
    DEFAULT_REQUIRED_ASSETS,
    PKG_ROOT,
    SIDECAR_ARCHIVE_NAME,
    validate_sidecar_archive,
    write_sidecar_archive,
)


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as fp:
        for chunk in iter(lambda: fp.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def parse_args(argv: Sequence[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description=f"Build or validate the {SIDECAR_ARCHIVE_NAME} engine sidecar archive.",
    )
    parser.add_argument(
        "--output",
        type=Path,
        default=Path(SIDECAR_ARCHIVE_NAME),
        help=f"Archive path to write or validate (default: ./{SIDECAR_ARCHIVE_NAME}).",
    )
    parser.add_argument(
        "--package-root",
        type=Path,
        default=PKG_ROOT,
        help="Source tree containing games/<profile>/<gamedir>/ sidecars (default: repo pkg/).",
    )
    parser.add_argument(
        "--verify-only",
        action="store_true",
        help="Validate an existing .fnz archive instead of building one.",
    )
    return parser.parse_args(argv)


def main(argv: Sequence[str] | None = None) -> int:
    args = parse_args(sys.argv[1:] if argv is None else argv)
    archive_path = args.output.expanduser()
    package_root = args.package_root.expanduser()

    try:
        if args.verify_only:
            names = validate_sidecar_archive(archive_path, required_assets=DEFAULT_REQUIRED_ASSETS)
            print(f"OK {SIDECAR_ARCHIVE_NAME}: {archive_path} ({len(names)} entries, sha256={sha256_file(archive_path)})")
            return 0

        write_sidecar_archive(
            archive_path,
            package_root=package_root,
            required_assets=DEFAULT_REQUIRED_ASSETS,
        )
        names = validate_sidecar_archive(archive_path, required_assets=DEFAULT_REQUIRED_ASSETS)
        print(f"OK {SIDECAR_ARCHIVE_NAME}: {archive_path} ({len(names)} entries, sha256={sha256_file(archive_path)})")
        return 0
    except (OSError, ValueError) as exc:
        print(f"build_sidecar_pkg.py: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
