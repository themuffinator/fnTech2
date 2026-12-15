#!/usr/bin/env python3
"""Engine-only release bundler, validator, and checksum generator for fnTech2.

Guarantees that every distributed archive is strictly engine-only (no retail
game data, archives, game modules, or proprietary third-party runtimes) and
that the unified Windows package pairs verified x64 and x86 engine binaries
under a single root fntech2-launcher.exe.
"""

from __future__ import annotations

import argparse
import gzip
import hashlib
import os
import re
import shutil
import struct
import sys
import tarfile
import tempfile
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
if str(Path(__file__).resolve().parent) not in sys.path:
    sys.path.insert(0, str(Path(__file__).resolve().parent))

import player_manual
import sidecar_pkg

# Extensions that must never appear in an engine-only fnTech2 release archive.
FORBIDDEN_EXTENSIONS = {
    ".pak",
    ".kpf",
    ".pk3",
    ".pkz",
    ".sin",
    ".bsp",
    ".wal",
    ".swl",
    ".m8",
    ".m32",
    ".bk",
    ".fnt",
    ".wad",
    ".lmp",
    ".atd",
    ".mdl",
    ".spr",
    ".sp2",
    ".md2",
    ".md3",
    ".md5mesh",
    ".md5anim",
    ".mdx",
    ".fm",
    ".dkm",
    ".ghb",
    ".sbm",
    ".sam",
    ".def",
    ".skm",
    ".skp",
    ".mda",
    ".ape",
    ".gdb",
    ".vsc",
    ".dkf",
    ".ifl",
    ".rof",
    ".rmf",
    ".sp",
    ".adp",
    ".dms",
    ".mid",
    ".wav",
    ".ogg",
    ".mp3",
    ".cin",
    ".roq",
    ".smk",
    ".dm2",
    ".dem",
    ".mvd2",
    ".sav",
    ".savx",
    ".dat",
}

# Exact basenames (lowercase) forbidden in engine-only release packages.
FORBIDDEN_FILENAMES = {
    "game.dll",
    "gamex86.dll",
    "gamex64.dll",
    "gamex86_64.dll",
    "game_x64.dll",
    "game_x86.dll",
    "game_x86_64.dll",
    "game_arm64.dll",
    "game_aarch64.dll",
    "kmq2gamex86.dll",
    "kmq2gamex64.dll",
    "kmq2gamex86_64.dll",
    "dp_botlib.dll",
    "player.dll",
    "h2common.dll",
    "physics.dll",
    "world.dll",
    "weapons.dll",
    "gce.dll",
    "progs.dat",
    "progs2.dat",
    "csprogs.dat",
    "hexen.rc",
    "strings.txt",
    "puzzles.txt",
    "game.so",
    "gamex86.so",
    "gamei386.so",
    "gamex64.so",
    "gamex86_64.so",
    "game_x64.so",
    "game_x86_64.so",
    "gamearm64.so",
    "gameaarch64.so",
    "game_arm64.so",
    "game_aarch64.so",
    "game.dylib",
    "gamex86_64.dylib",
    "gamearm64.dylib",
    "game_x64.dylib",
    "game_arm64.dylib",
    "steam_api.dll",
    "steam_api64.dll",
    "libsteam_api.so",
    "libsteam_api.dylib",
    "xaudio2_9redist.dll",
    "quake.exe",
    "winquake.exe",
    "glquake.exe",
    "quake_x64_steam.exe",
    "quake2.exe",
    "quake2ex_steam.exe",
    "q2test.exe",
    "kingpin.exe",
    "sin.exe",
    "heretic2.exe",
    "daikatana.exe",
    "anox.exe",
    "ufo.exe",
    "ufoded.exe",
    "sof.exe",
    "h2.exe",
    "glh2.exe",
    "h2ded.exe",
    "hexen2.exe",
    "h2mp.exe",
    "glh2mp.exe",
    "quakeex.kpf",
    "q2game.kpf",
}

# Regex patterns (case-insensitive) matching forbidden retail/proprietary modules.
FORBIDDEN_PATTERNS = [
    re.compile(r"^(?:kmq2)?game[_a-z0-9.\-]*\.(?:dll|so|dylib)$", re.IGNORECASE),
    re.compile(r"^playfab.*\.(?:dll|so|dylib)$", re.IGNORECASE),
    re.compile(r"^party(?:win|xboxlive).*\.(?:dll|so|dylib)$", re.IGNORECASE),
    re.compile(r"^(?:lib)?steam_api.*\.(?:dll|so|dylib)$", re.IGNORECASE),
    re.compile(r"^(?:lib)?fntech2_(?:platform|online).*\.(?:dll|so|dylib)$", re.IGNORECASE),
]

# Build artifacts excluded from runtime packages by default.
DEV_ONLY_EXTENSIONS = {".pdb", ".lib", ".exp", ".a", ".ilk", ".obj", ".o", ".res", ".c", ".h", ".ninja"}

MESON_BUILD_SKIP_DIRS = {
    "meson-info",
    "meson-logs",
    "meson-private",
    "meson-uninstalled",
    "subprojects",
    "tests",
    "src",
}

MESON_BUILD_SKIP_NAMES = {
    ".gitignore",
    ".hgignore",
    ".ninja_deps",
    ".ninja_log",
    "build.ninja",
    "compile_commands.json",
    "config.h",
    "pngout.png",
}

PE_MACHINE_X86 = 0x014C
PE_MACHINE_X64 = 0x8664
PE_MACHINE_ARM64 = 0xAA64


def audit_entry_name(rel_path: str) -> list[str]:
    """Return a list of policy violation strings for a candidate archive path."""
    violations: list[str] = []
    norm = rel_path.replace("\\", "/")
    if norm.startswith("/") or re.match(r"^[A-Za-z]:", norm):
        violations.append(f"absolute path not permitted: {rel_path}")
        return violations

    parts = [p for p in norm.split("/") if p]
    if any(p == ".." for p in parts):
        violations.append(f"path traversal not permitted: {rel_path}")
        return violations
    if not parts:
        return violations

    name = parts[-1]
    lower_name = name.lower()
    suffix = Path(lower_name).suffix

    if lower_name in FORBIDDEN_FILENAMES:
        violations.append(f"forbidden retail/proprietary file: {rel_path}")
        return violations

    if suffix in FORBIDDEN_EXTENSIONS:
        violations.append(f"forbidden game-data extension ({suffix}): {rel_path}")
        return violations

    for pat in FORBIDDEN_PATTERNS:
        if pat.match(lower_name):
            violations.append(f"forbidden module/runtime pattern ({pat.pattern}): {rel_path}")
            return violations

    return violations


def probe_pe_machine(path: Path) -> int | None:
    """Return the PE COFF Machine field (e.g. 0x8664 / 0x014C) or None."""
    try:
        data = path.read_bytes()
    except OSError:
        return None
    if len(data) < 64 or data[:2] != b"MZ":
        return None
    pe_ofs = struct.unpack_from("<I", data, 60)[0]
    if pe_ofs + 6 > len(data) or data[pe_ofs : pe_ofs + 4] != b"PE\x00\x00":
        return None
    return struct.unpack_from("<H", data, pe_ofs + 4)[0]


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as fp:
        for chunk in iter(lambda: fp.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def _audit_fnz_bytes(label: str, raw: bytes) -> list[str]:
    violations: list[str] = []
    with tempfile.NamedTemporaryFile(suffix=".fnz", delete=False) as tf:
        tmp_path = Path(tf.name)
        tf.write(raw)
    try:
        sidecar_pkg.validate_sidecar_archive(tmp_path, required_assets=None)
    except (OSError, zipfile.BadZipFile, ValueError) as exc:
        violations.append(f"invalid engine sidecar archive {label}: {exc}")
    finally:
        tmp_path.unlink(missing_ok=True)
    return violations


def audit_directory(root_dir: Path) -> list[str]:
    violations: list[str] = []
    for p in sorted(root_dir.rglob("*")):
        if p.is_file():
            rel = p.relative_to(root_dir).as_posix()
            violations.extend(audit_entry_name(rel))
            if p.suffix.lower() == ".fnz":
                try:
                    sidecar_pkg.validate_sidecar_archive(p, required_assets=None)
                except (OSError, zipfile.BadZipFile, ValueError) as exc:
                    violations.append(f"invalid engine sidecar archive {rel}: {exc}")
    return violations


def audit_archive(archive_path: Path) -> list[str]:
    violations: list[str] = []
    name_lower = archive_path.name.lower()
    if name_lower.endswith(".fnz"):
        try:
            sidecar_pkg.validate_sidecar_archive(archive_path)
        except (OSError, zipfile.BadZipFile, ValueError) as exc:
            violations.append(f"invalid engine sidecar archive {archive_path.name}: {exc}")
        return violations
    if name_lower.endswith(".zip"):
        with zipfile.ZipFile(archive_path, "r") as zf:
            for info in zf.infolist():
                if not info.is_dir():
                    violations.extend(audit_entry_name(info.filename))
                    if info.filename.lower().endswith(".fnz"):
                        violations.extend(_audit_fnz_bytes(info.filename, zf.read(info)))
    elif name_lower.endswith((".tar.gz", ".tgz", ".tar.xz", ".tar")):
        with tarfile.open(archive_path, "r:*") as tf:
            for member in tf.getmembers():
                if member.isfile():
                    violations.extend(audit_entry_name(member.name))
                    if member.name.lower().endswith(".fnz"):
                        extracted = tf.extractfile(member)
                        if extracted is not None:
                            violations.extend(_audit_fnz_bytes(member.name, extracted.read()))
    else:
        violations.append(f"unsupported archive format for audit: {archive_path}")
    return violations


def _copy_doc_files(
    repo_root: Path,
    dest_dir: Path,
    *,
    include_sidecar: bool = True,
    include_manual: bool = True,
) -> None:
    doc_map = [
        (repo_root / ".install" / "README.html", dest_dir / "README.html"),
        (repo_root / "LICENSE", dest_dir / "LICENSE"),
        (repo_root / "CREDITS.md", dest_dir / "CREDITS.md"),
        (repo_root / "THIRD_PARTY_NOTICES.md", dest_dir / "THIRD_PARTY_NOTICES.md"),
        (repo_root / "docs" / "MIGRATION.md", dest_dir / "MIGRATION.md"),
    ]
    for src, dst in doc_map:
        if src.is_file():
            dst.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(src, dst)

    pkg_dir = repo_root / "pkg"
    if include_sidecar and pkg_dir.is_dir():
        sidecar_pkg.write_sidecar_archive(
            dest_dir / sidecar_pkg.SIDECAR_ARCHIVE_NAME,
            package_root=pkg_dir,
            required_assets=sidecar_pkg.DEFAULT_REQUIRED_ASSETS,
        )

    manual_theme = repo_root / "docs" / "manual"
    if include_manual and manual_theme.is_dir():
        player_manual.build_manual(dest_dir / player_manual.MANUAL_DIR_NAME, root=repo_root)


def _should_skip_dev_file(path: Path, include_symbols: bool) -> bool:
    if include_symbols:
        return False
    return path.suffix.lower() in DEV_ONLY_EXTENSIONS


def _copy_runtime_tree(
    src_dir: Path,
    dest_dir: Path,
    *,
    exclude_names: set[str] | None = None,
    include_symbols: bool = False,
    flatten_windows_dlls: bool = False,
) -> list[Path]:
    copied: list[Path] = []
    exclude_lower = {n.lower() for n in (exclude_names or set())}
    for src in sorted(src_dir.rglob("*")):
        if not src.is_file():
            continue
        rel = src.relative_to(src_dir)
        if len(rel.parts) == 1 and rel.name.lower() in exclude_lower:
            continue
        if _should_skip_dev_file(src, include_symbols):
            continue

        # Meson installs subproject shared DLLs (e.g. fmt.dll from openal-soft)
        # under bin/ in --destdir or under subprojects/<dep>/ in a raw builddir.
        # Flatten non-test runtime DLLs directly beside fntech2.exe on Windows.
        is_subproj_dll = (
            flatten_windows_dlls
            and src.suffix.lower() == ".dll"
            and (
                (len(rel.parts) == 2 and rel.parts[0].lower() == "bin")
                or (len(rel.parts) >= 3 and rel.parts[0] == "subprojects" and "tests" not in rel.parts)
            )
        )
        if is_subproj_dll:
            dst = dest_dir / rel.name
            dst.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(src, dst)
            copied.append(dst)
            continue

        # Never package raw Meson build metadata if pointed directly at a builddir.
        if any(p.endswith(".p") or p in MESON_BUILD_SKIP_DIRS for p in rel.parts):
            continue
        if rel.name.lower() in MESON_BUILD_SKIP_NAMES:
            continue
        # Skip compiled unit test, benchmark, and probe executables/DLLs if packaging directly from a Meson builddir
        stem_lower = rel.stem.lower()
        if (
            stem_lower.endswith(("_tests", "_probe_game", "_provider"))
            or stem_lower in {"pngtest", "rmlui_bench"}
        ):
            continue
        dst = dest_dir / rel
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(src, dst)
        copied.append(dst)
    return copied


def _posix_mode_for_packaged_file(file_path: Path) -> int:
    """Return deterministic POSIX permission bits (0755 for executables/scripts, 0644 otherwise)."""
    suffix = file_path.suffix.lower()
    if suffix in {".sh", ".exe", ".dll", ".so", ".dylib"}:
        return 0o755
    try:
        with file_path.open("rb") as fh:
            head = fh.read(4)
    except OSError:
        head = b""
    if head == b"\x7fELF" or head.startswith(b"#!") or head in {
        b"\xfe\xed\xfa\xce",
        b"\xfe\xed\xfa\xcf",
        b"\xce\xfa\xed\xfe",
        b"\xcf\xfa\xed\xfe",
        b"\xca\xfe\xba\xbe",
        b"\xbe\xba\xfe\xca",
    }:
        return 0o755
    if os.name != "nt" and (file_path.stat().st_mode & 0o111):
        return 0o755
    return 0o644


def _write_zip_from_dir(stage_dir: Path, output_path: Path, prefix: str = "") -> None:
    output_path.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(output_path, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
        for file_path in sorted(stage_dir.rglob("*")):
            if not file_path.is_file():
                continue
            rel = file_path.relative_to(stage_dir).as_posix()
            arcname = f"{prefix}/{rel}" if prefix else rel
            zinfo = zipfile.ZipInfo(arcname, date_time=(2026, 1, 1, 0, 0, 0))
            zinfo.compress_type = zipfile.ZIP_DEFLATED
            mode = _posix_mode_for_packaged_file(file_path)
            zinfo.external_attr = (0o100000 | mode) << 16
            zf.writestr(zinfo, file_path.read_bytes())


def _write_targz_from_dir(stage_dir: Path, output_path: Path, prefix: str = "") -> None:
    output_path.parent.mkdir(parents=True, exist_ok=True)
    with output_path.open("wb") as raw_fh:
        with gzip.GzipFile(filename="", mode="wb", fileobj=raw_fh, compresslevel=9, mtime=0) as gz_fh:
            with tarfile.open(fileobj=gz_fh, mode="w") as tf:
                for file_path in sorted(stage_dir.rglob("*")):
                    if not file_path.is_file():
                        continue
                    rel = file_path.relative_to(stage_dir).as_posix()
                    arcname = f"{prefix}/{rel}" if prefix else rel
                    ti = tf.gettarinfo(file_path, arcname=arcname)
                    ti.uid = 0
                    ti.gid = 0
                    ti.uname = ""
                    ti.gname = ""
                    ti.mtime = 1767225600
                    ti.mode = _posix_mode_for_packaged_file(file_path)
                    with file_path.open("rb") as src_fh:
                        tf.addfile(ti, src_fh)


def build_unified_windows(
    win64_dir: Path,
    win32_dir: Path,
    output_zip: Path,
    *,
    repo_root: Path = ROOT,
    prefix: str = "",
    include_symbols: bool = False,
) -> Path:
    """Create an audited unified Windows x64 + x86 release archive."""
    win64_client = win64_dir / "fntech2.exe"
    win64_ded = win64_dir / "fntech2.ded.exe"
    win64_launcher = win64_dir / "fntech2-launcher.exe"
    win32_client = win32_dir / "fntech2.exe"
    win32_ded = win32_dir / "fntech2.ded.exe"

    for req in (win64_client, win64_ded, win64_launcher, win32_client, win32_ded):
        if not req.is_file():
            raise FileNotFoundError(f"Required binary missing: {req}")

    # Verify PE architectures before staging so mismatched builds can never ship.
    for path, expected, label in [
        (win64_launcher, PE_MACHINE_X64, "win64 fntech2-launcher.exe"),
        (win64_client, PE_MACHINE_X64, "win64 fntech2.exe"),
        (win64_ded, PE_MACHINE_X64, "win64 fntech2.ded.exe"),
        (win32_client, PE_MACHINE_X86, "win32 fntech2.exe"),
        (win32_ded, PE_MACHINE_X86, "win32 fntech2.ded.exe"),
    ]:
        machine = probe_pe_machine(path)
        if machine != expected:
            raise ValueError(
                f"Architecture verification failed for {label} ({path}): "
                f"expected PE machine 0x{expected:04x}, got {hex(machine) if machine is not None else 'non-PE'}"
            )

    with tempfile.TemporaryDirectory(prefix="fntech2_pkg_win_") as tmp:
        stage = Path(tmp)
        _copy_doc_files(repo_root, stage)

        # Promote 64-bit launcher to archive root so users double-click one icon.
        shutil.copy2(win64_launcher, stage / "fntech2-launcher.exe")

        # Stage win64/ and win32/ companion engine directories.
        _copy_runtime_tree(
            win64_dir,
            stage / "win64",
            exclude_names={"fntech2-launcher.exe", "README.html"},
            include_symbols=include_symbols,
            flatten_windows_dlls=True,
        )
        _copy_runtime_tree(
            win32_dir,
            stage / "win32",
            exclude_names={"fntech2-launcher.exe", "README.html"},
            include_symbols=include_symbols,
            flatten_windows_dlls=True,
        )

        violations = audit_directory(stage)
        if violations:
            raise ValueError("Engine-only audit failed:\n  - " + "\n  - ".join(violations))

        _write_zip_from_dir(stage, output_zip, prefix=prefix)

    post_violations = audit_archive(output_zip)
    if post_violations:
        output_zip.unlink(missing_ok=True)
        raise ValueError("Post-pack archive audit failed:\n  - " + "\n  - ".join(post_violations))

    return output_zip


def build_single_archive(
    input_dir: Path,
    output_path: Path,
    *,
    repo_root: Path = ROOT,
    prefix: str = "",
    include_symbols: bool = False,
) -> Path:
    """Create an audited single-architecture .zip or .tar.gz release archive."""
    if not input_dir.is_dir():
        raise FileNotFoundError(f"Input runtime directory not found: {input_dir}")

    with tempfile.TemporaryDirectory(prefix="fntech2_pkg_single_") as tmp:
        stage = Path(tmp)
        _copy_doc_files(repo_root, stage)
        _copy_runtime_tree(input_dir, stage, include_symbols=include_symbols)

        violations = audit_directory(stage)
        if violations:
            raise ValueError("Engine-only audit failed:\n  - " + "\n  - ".join(violations))

        if output_path.name.lower().endswith(".zip"):
            _write_zip_from_dir(stage, output_path, prefix=prefix)
        elif output_path.name.lower().endswith((".tar.gz", ".tgz")):
            _write_targz_from_dir(stage, output_path, prefix=prefix)
        else:
            raise ValueError(f"Unsupported output archive format: {output_path}")

    post_violations = audit_archive(output_path)
    if post_violations:
        output_path.unlink(missing_ok=True)
        raise ValueError("Post-pack archive audit failed:\n  - " + "\n  - ".join(post_violations))

    return output_path


def write_checksums(files: list[Path], output_path: Path) -> Path:
    lines: list[str] = []
    for f in sorted(files, key=lambda p: p.name):
        if not f.is_file():
            raise FileNotFoundError(f"Checksum input missing: {f}")
        lines.append(f"{sha256_file(f)}  {f.name}")
    output_path.parent.mkdir(parents=True, exist_ok=True)
    output_path.write_text("\n".join(lines) + "\n", encoding="utf-8")
    return output_path


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Package and audit engine-only fnTech2 releases.")
    sub = parser.add_subparsers(dest="command", required=True)

    p_win = sub.add_parser("unified-windows", help="Package unified Windows x64 + x86 zip")
    p_win.add_argument("--win64-dir", type=Path, required=True)
    p_win.add_argument("--win32-dir", type=Path, required=True)
    p_win.add_argument("--output", type=Path, required=True)
    p_win.add_argument("--repo-root", type=Path, default=ROOT)
    p_win.add_argument("--prefix", default="")
    p_win.add_argument("--include-symbols", action="store_true")
    p_win.add_argument("--checksums", type=Path, default=None)

    p_single = sub.add_parser("single", help="Package single-architecture zip or tar.gz")
    p_single.add_argument("--input-dir", type=Path, required=True)
    p_single.add_argument("--output", type=Path, required=True)
    p_single.add_argument("--repo-root", type=Path, default=ROOT)
    p_single.add_argument("--prefix", default="")
    p_single.add_argument("--include-symbols", action="store_true")

    p_audit = sub.add_parser("audit", help="Audit a directory or archive for forbidden retail files")
    p_audit.add_argument("targets", nargs="+", type=Path)

    p_sum = sub.add_parser("checksums", help="Generate SHA256SUMS.txt for release archives")
    p_sum.add_argument("--output", type=Path, required=True)
    p_sum.add_argument("files", nargs="+", type=Path)

    args = parser.parse_args(argv)

    try:
        if args.command == "unified-windows":
            out = build_unified_windows(
                args.win64_dir,
                args.win32_dir,
                args.output,
                repo_root=args.repo_root,
                prefix=args.prefix,
                include_symbols=args.include_symbols,
            )
            digest = sha256_file(out)
            print(f"OK unified-windows: {out} (sha256={digest})")
            if args.checksums:
                write_checksums([out], args.checksums)
                print(f"OK checksums: {args.checksums}")
            return 0

        if args.command == "single":
            out = build_single_archive(
                args.input_dir,
                args.output,
                repo_root=args.repo_root,
                prefix=args.prefix,
                include_symbols=args.include_symbols,
            )
            digest = sha256_file(out)
            print(f"OK single: {out} (sha256={digest})")
            return 0

        if args.command == "audit":
            all_violations: list[str] = []
            for target in args.targets:
                if target.is_dir():
                    v = audit_directory(target)
                elif target.is_file():
                    v = audit_archive(target)
                else:
                    v = [f"target not found: {target}"]
                all_violations.extend(f"{target}: {msg}" for msg in v)
            if all_violations:
                print("AUDIT FAILED:\n  - " + "\n  - ".join(all_violations), file=sys.stderr)
                return 1
            print(f"AUDIT PASSED ({len(args.targets)} target(s), engine-only verified)")
            return 0

        if args.command == "checksums":
            out = write_checksums(args.files, args.output)
            print(f"OK checksums: {out} ({len(args.files)} file(s))")
            return 0
    except Exception as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
