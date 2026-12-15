#!/usr/bin/env python3
"""Render and validate downstream packaging manifests from version SSOT and SHA256SUMS.

Validates:
- packaging/windows/scoop/fntech2.json.in   -> valid JSON
- packaging/windows/winget/themuffinator.fnTech2.yaml.in -> valid Winget singleton YAML keys
- packaging/linux/PKGBUILD.in               -> valid Arch PKGBUILD placeholders resolved
- packaging/macos/fntech2.rb.in             -> valid Homebrew cask metadata
- packaging/flatpak/io.github.themuffinator.fnTech2.desktop -> valid FreeDesktop entry
- packaging/flatpak/io.github.themuffinator.fnTech2.metainfo.xml -> well-formed AppStream XML
- packaging/flatpak/io.github.themuffinator.fnTech2.yml -> engine-only Meson flags present
"""

from __future__ import annotations

import argparse
import configparser
import json
import re
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from fntech2_meta import ROOT, base_metadata

SHA256_RE = re.compile(r"^[0-9a-fA-F]{64}$")


def parse_checksums(path: Path) -> dict[str, str]:
    mapping: dict[str, str] = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if not line:
            continue
        parts = line.split()
        if len(parts) >= 2 and SHA256_RE.fullmatch(parts[0]):
            mapping[parts[1]] = parts[0].lower()
    return mapping


def validate_flatpak_metadata(repo_root: Path = ROOT) -> None:
    flatpak_dir = repo_root / "packaging" / "flatpak"
    desktop = flatpak_dir / "io.github.themuffinator.fnTech2.desktop"
    cp = configparser.ConfigParser(interpolation=None)
    cp.read_string(desktop.read_text(encoding="utf-8"))
    if "Desktop Entry" not in cp:
        raise ValueError(f"{desktop}: missing [Desktop Entry]")
    entry = cp["Desktop Entry"]
    for key in ("Type", "Name", "Exec", "Categories"):
        if not entry.get(key):
            raise ValueError(f"{desktop}: missing required key {key}")
    if entry.get("Type") != "Application":
        raise ValueError(f"{desktop}: Type must be Application")

    metainfo = flatpak_dir / "io.github.themuffinator.fnTech2.metainfo.xml"
    tree = ET.fromstring(metainfo.read_text(encoding="utf-8"))
    if tree.tag != "component" or tree.attrib.get("type") != "desktop-application":
        raise ValueError(f"{metainfo}: root must be <component type='desktop-application'>")
    for tag in ("id", "name", "summary", "project_license", "launchable"):
        elem = tree.find(tag)
        if elem is None or not (elem.text and elem.text.strip()):
            raise ValueError(f"{metainfo}: missing <{tag}>")
    if tree.findtext("project_license") != "GPL-2.0-or-later":
        raise ValueError(f"{metainfo}: project_license must be GPL-2.0-or-later")

    manifest = flatpak_dir / "io.github.themuffinator.fnTech2.yml"
    yml_text = manifest.read_text(encoding="utf-8")
    for req in ("-Dbuild-game=false", "-Dbuild-rerelease-game=false", "fntech2-pkg.fnz", "player_manual.py"):
        if req not in yml_text:
            raise ValueError(f"{manifest}: missing required setting/step {req!r}")


def render_manifests(
    output_dir: Path,
    *,
    version: str | None = None,
    win_sha256: str = "0" * 64,
    macos_sha256: str = "0" * 64,
    repo_root: Path = ROOT,
) -> list[Path]:
    meta = base_metadata()
    ver = version or str(meta["version"])
    if not SHA256_RE.fullmatch(win_sha256) or not SHA256_RE.fullmatch(macos_sha256):
        raise ValueError("SHA-256 checksums must be 64 hex characters")

    validate_flatpak_metadata(repo_root)
    output_dir.mkdir(parents=True, exist_ok=True)
    written: list[Path] = []

    def emit(src: Path, dst_rel: str, sha: str) -> Path:
        rendered = (
            src.read_text(encoding="utf-8")
            .replace("@VERSION@", ver)
            .replace("@SHA256@", sha.lower())
        )
        if "@VERSION@" in rendered or "@SHA256@" in rendered:
            raise ValueError(f"{src}: unresolved template placeholder")
        dst = output_dir / dst_rel
        dst.parent.mkdir(parents=True, exist_ok=True)
        dst.write_text(rendered, encoding="utf-8", newline="\n")
        written.append(dst)
        return dst

    scoop = emit(repo_root / "packaging/windows/scoop/fntech2.json.in", "scoop/fntech2.json", win_sha256)
    scoop_doc = json.loads(scoop.read_text(encoding="utf-8"))
    if scoop_doc.get("version") != ver or scoop_doc.get("license") != "GPL-2.0-or-later":
        raise ValueError(f"{scoop}: invalid rendered Scoop manifest")

    winget = emit(
        repo_root / "packaging/windows/winget/themuffinator.fnTech2.yaml.in",
        "winget/themuffinator.fnTech2.yaml",
        win_sha256,
    )
    wg_text = winget.read_text(encoding="utf-8")
    for req in (f"PackageVersion: {ver}", f"InstallerSha256: {win_sha256.lower()}", "License: GPL-2.0-or-later"):
        if req not in wg_text:
            raise ValueError(f"{winget}: missing expected Winget line {req!r}")

    pkgbuild = emit(repo_root / "packaging/linux/PKGBUILD.in", "aur/PKGBUILD", win_sha256)
    pb_text = pkgbuild.read_text(encoding="utf-8")
    for req in (f"pkgver={ver}", "-Dbuild-game=false", "-Dbuild-rerelease-game=false", "fntech2-pkg.fnz"):
        if req not in pb_text:
            raise ValueError(f"{pkgbuild}: missing expected PKGBUILD line {req!r}")

    cask = emit(repo_root / "packaging/macos/fntech2.rb.in", "homebrew/fntech2.rb", macos_sha256)
    cask_text = cask.read_text(encoding="utf-8")
    for req in (f'version "{ver}"', f'sha256 "{macos_sha256.lower()}"', 'binary "fntech2-launcher"'):
        if req not in cask_text:
            raise ValueError(f"{cask}: missing expected Homebrew cask line {req!r}")

    return written


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Render and validate fnTech2 packaging manifests.")
    parser.add_argument("--output-dir", type=Path, default=ROOT / ".tmp" / "manifests")
    parser.add_argument("--version", default=None)
    parser.add_argument("--checksums", type=Path, default=None, help="Optional SHA256SUMS.txt file")
    args = parser.parse_args(argv)

    meta = base_metadata()
    ver = args.version or str(meta["version"])
    win_sha = "0" * 64
    mac_sha = "0" * 64
    if args.checksums and args.checksums.is_file():
        sums = parse_checksums(args.checksums)
        win_sha = sums.get(f"fntech2-{ver}-windows-unified.zip", win_sha)
        mac_sha = sums.get(f"fntech2-{ver}-macos-arm64.tar.gz", mac_sha)

    try:
        written = render_manifests(args.output_dir, version=ver, win_sha256=win_sha, macos_sha256=mac_sha)
    except (OSError, ValueError, ET.ParseError) as exc:
        print(f"render_packaging_manifests.py: {exc}", file=sys.stderr)
        return 1

    print(f"OK packaging manifests: rendered and validated {len(written)} manifest(s) in {args.output_dir}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
