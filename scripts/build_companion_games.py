#!/usr/bin/env python3
"""Opt-in builder for native POSIX/Windows GPL companion game libraries.

Core fnTech2 builds and release packages remain strictly engine-only
(-Dbuild-game=false -Dbuild-rerelease-game=false). On Linux, Steam Deck, and
macOS (or 64-bit Windows companion play), users and developers can run this
helper to compile the opt-in classic Quake II (`q2`) and/or Quake II Rerelease
(`q2re`, via `subprojects/rerelease-game`) GPL companion libraries and stage
them into fnTech2's auto-discovered user module directory:

  - Linux / Steam Deck: $XDG_DATA_HOME/fntech2/modules/ (or ~/.local/share/fntech2/modules/)
  - macOS:              ~/Library/Application Support/fnTech2/modules/
  - Windows:            %LOCALAPPDATA%/fnTech2/modules/
"""

from __future__ import annotations

import argparse
import os
import platform
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def default_modules_dir() -> Path:
    system = platform.system()
    if system == "Windows":
        local_app = os.environ.get("LOCALAPPDATA")
        if local_app:
            return Path(local_app) / "fnTech2" / "modules"
        return Path.home() / "AppData" / "Local" / "fnTech2" / "modules"
    if system == "Darwin":
        return Path.home() / "Library" / "Application Support" / "fnTech2" / "modules"
    xdg_data = os.environ.get("XDG_DATA_HOME")
    if xdg_data:
        return Path(xdg_data) / "fntech2" / "modules"
    return Path.home() / ".local" / "share" / "fntech2" / "modules"


def run(cmd: list[str], *, cwd: Path = ROOT) -> None:
    print("+", " ".join(cmd), flush=True)
    subprocess.run(cmd, cwd=str(cwd), check=True)


def find_built_libraries(build_dir: Path, base_game: str, patterns: tuple[str, ...]) -> list[Path]:
    found: list[Path] = []
    seen_names: set[str] = set()
    search_dirs = [build_dir / base_game, build_dir / "subprojects" / "rerelease-game"]
    for directory in search_dirs:
        if not directory.is_dir():
            continue
        for pat in patterns:
            for item in sorted(directory.glob(pat)):
                if item.is_file() and item.name not in seen_names:
                    seen_names.add(item.name)
                    found.append(item)
    return found


def build_companions(
    *,
    build_dir: Path,
    output_dir: Path,
    classic: bool,
    rerelease: bool,
    base_game: str = "baseq2",
    extra_meson_args: list[str] | None = None,
) -> list[Path]:
    if not classic and not rerelease:
        raise ValueError("Select at least one target (--classic, --rerelease, or --all).")

    if rerelease and not (ROOT / "subprojects" / "rerelease-game" / "meson.build").is_file():
        raise FileNotFoundError(
            "subprojects/rerelease-game is not initialized. "
            "Run: git submodule update --init subprojects/rerelease-game"
        )

    meson_opts = [
        "-Dbuild-client=false",
        "-Dbuild-server=false",
        "-Dclient-ui=false",
        "-Dlauncher=disabled",
        "-Drmlui=disabled",
        "-Davcodec=disabled",
        "-Dsdl3=disabled",
        "-Dopenal=disabled",
        "-Dsoftware-sound=disabled",
        "-Dx11=disabled",
        "-Dwayland=disabled",
        "-Dvulkan=disabled",
        "-Dlibcurl=disabled",
        "-Dlibpng=disabled",
        "-Dlibjpeg=disabled",
        "-Dunit-tests=false",
        f"-Dbase-game={base_game}",
        f"-Dbuild-game={'true' if classic else 'false'}",
        f"-Dbuild-rerelease-game={'true' if rerelease else 'false'}",
    ]
    if rerelease:
        meson_opts.extend([
            "--force-fallback-for=fmt,jsoncpp",
            "-Dfmt:werror=false",
            "-Djsoncpp:werror=false",
        ])
    if extra_meson_args:
        meson_opts.extend(extra_meson_args)

    if (build_dir / "build.ninja").is_file():
        run(["meson", "configure", str(build_dir), *meson_opts])
    else:
        build_dir.parent.mkdir(parents=True, exist_ok=True)
        run(["meson", "setup", str(build_dir), str(ROOT), *meson_opts])

    run(["meson", "compile", "-C", str(build_dir)])

    dest_game = output_dir / base_game
    dest_game.mkdir(parents=True, exist_ok=True)

    staged: list[Path] = []
    lib_patterns = ("game*.so", "game*.dylib", "game*.dll")
    for src in find_built_libraries(build_dir, base_game, lib_patterns):
        dst = dest_game / src.name
        shutil.copy2(src, dst)
        if os.name != "nt":
            os.chmod(dst, 0o644)
        staged.append(dst)
        print(f"OK staged companion library: {dst}")

    if not staged:
        raise RuntimeError(f"No companion game libraries found under {build_dir / base_game}")
    return staged


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Build and stage opt-in GPL companion game libraries for fnTech2."
    )
    parser.add_argument("--classic", action="store_true", help="Build classic Quake II (q2) game library")
    parser.add_argument("--rerelease", action="store_true", help="Build Quake II Rerelease (q2re) game library")
    parser.add_argument("--all", action="store_true", help="Build both classic and rerelease companion libraries")
    parser.add_argument(
        "--build-dir",
        type=Path,
        default=ROOT / "meson" / "build" / "companion-games",
        help="Meson build directory for companion game libraries",
    )
    parser.add_argument(
        "--output-dir",
        type=Path,
        default=default_modules_dir(),
        help="Destination modules root (default: OS user fntech2/modules directory)",
    )
    parser.add_argument("--base-game", default="baseq2", help="Base game subdirectory (default: baseq2)")
    args = parser.parse_args(argv)

    want_classic = args.classic or args.all
    want_rerelease = args.rerelease or args.all
    if not want_classic and not want_rerelease:
        want_classic = True
        want_rerelease = True

    build_companions(
        build_dir=args.build_dir,
        output_dir=args.output_dir,
        classic=want_classic,
        rerelease=want_rerelease,
        base_game=args.base_game,
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
