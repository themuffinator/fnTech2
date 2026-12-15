#!/usr/bin/env python3
"""Validate Windows PE runtime DLL imports across a directory, binary, or ZIP archive.

Adapted from fnTech3's scripts/check_windows_runtime_deps.py (GPL-2.0-or-later).
"""

from __future__ import annotations

import argparse
import sys
import zipfile
from dataclasses import dataclass
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from windows_pe import parse_pe_imported_functions, validate_windows_runtime_dependencies


@dataclass(frozen=True)
class RequiredImport:
    path: str
    dll: str
    function: str

    def __str__(self) -> str:
        return f"{self.path}={self.dll}!{self.function}"


def parse_required_import(text: str) -> RequiredImport:
    path, separator, remainder = text.partition("=")
    dll, bang, function = remainder.partition("!")
    if not separator or not bang or not path.strip() or not dll.strip() or not function.strip():
        raise argparse.ArgumentTypeError(
            f"expected FILE=DLL!FUNCTION, for example win64/fntech2.exe=KERNEL32.dll!LoadLibraryA: {text!r}"
        )
    return RequiredImport(path.strip().replace("\\", "/"), dll.strip(), function.strip())


def scan_target(
    target: Path,
    *,
    allow_msvc_crt: bool = True,
    required_imports: list[RequiredImport] | None = None,
) -> int:
    pe_blobs: dict[str, bytes] = {}
    if target.is_file() and target.suffix.lower() == ".zip":
        with zipfile.ZipFile(target, "r") as zf:
            for info in zf.infolist():
                if info.is_dir():
                    continue
                if info.filename.lower().endswith((".exe", ".dll")):
                    pe_blobs[info.filename.replace("\\", "/")] = zf.read(info)
    elif target.is_file():
        pe_blobs[target.name] = target.read_bytes()
    elif target.is_dir():
        for path in sorted(target.rglob("*")):
            if path.is_file() and path.suffix.lower() in (".exe", ".dll"):
                pe_blobs[path.relative_to(target).as_posix()] = path.read_bytes()
    else:
        raise FileNotFoundError(f"Target not found: {target}")

    pe_count = 0
    for rel, raw in pe_blobs.items():
        info = validate_windows_runtime_dependencies(
            raw, name=rel, allow_msvc_crt=allow_msvc_crt
        )
        if info is not None:
            pe_count += 1

    if required_imports:
        by_key = {k.casefold(): (k, v) for k, v in pe_blobs.items()}
        for req in required_imports:
            match = by_key.get(req.path.casefold())
            if match is None:
                # Allow matching suffix when archive has a top-level version prefix
                suffix = "/" + req.path.casefold()
                candidates = [v for k, v in by_key.items() if k.endswith(suffix)]
                match = candidates[0] if candidates else None
            if match is None:
                raise ValueError(f"Required PE file {req.path} was not found in {target}")
            rel_name, raw = match
            imported = parse_pe_imported_functions(raw, name=rel_name)
            if imported is None or req.function not in imported.get(req.dll.casefold(), ()):
                raise ValueError(
                    f"{rel_name} does not import {req.function} from {req.dll} (required by {req})"
                )
    return pe_count


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Reject packaged Windows PE binaries with unshipped or proprietary runtime DLL imports."
    )
    parser.add_argument("target", type=Path, help="PE file, staging directory, or release ZIP archive")
    parser.add_argument("--require-pe", action="store_true")
    parser.add_argument(
        "--disallow-msvc-crt",
        action="store_true",
        help="Also fail on dynamic MSVC CRT imports (vcruntime140/msvcp140).",
    )
    parser.add_argument(
        "--require-import",
        action="append",
        default=[],
        type=parse_required_import,
        metavar="FILE=DLL!FUNCTION",
    )
    args = parser.parse_args(argv)

    try:
        pe_count = scan_target(
            args.target.expanduser().resolve(),
            allow_msvc_crt=not args.disallow_msvc_crt,
            required_imports=args.require_import,
        )
        if args.require_pe and pe_count == 0:
            raise ValueError(f"No PE files found in {args.target}")
    except (OSError, zipfile.BadZipFile, ValueError) as exc:
        print(f"check_windows_runtime_deps.py: {exc}", file=sys.stderr)
        return 1

    print(f"OK Windows runtime deps: validated {pe_count} PE file(s) in {args.target}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
