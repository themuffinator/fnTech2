from __future__ import annotations

import json
import struct
import sys
import xml.etree.ElementTree as ET
import zipfile
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))

import package_release  # noqa: E402


def _write_fake_pe(path: Path, machine: int) -> None:
    data = bytearray(0x90)
    data[0:2] = b"MZ"
    struct.pack_into("<I", data, 60, 0x80)
    data[0x80:0x84] = b"PE\x00\x00"
    struct.pack_into("<H", data, 0x84, machine)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(bytes(data))


def test_package_release_auditor_rejects_retail_and_proprietary_files() -> None:
    forbidden = [
        "baseq2/pak0.pak",
        "rerelease/Q2Game.kpf",
        "baseq2/extras.pkz",
        "baseq2/gamex86.dll",
        "rerelease/game_x64.dll",
        "baseq2/game.so",
        "baseq2/gamearm64.dylib",
        "gravitybone/kmq2gamex86.dll",
        "id1/progs.dat",
        "steam_api64.dll",
        "PlayFabMultiplayerWin.dll",
        "PartyWin.dll",
        "xaudio2_9redist.dll",
        "quake2.exe",
        "maps/q2dm1.bsp",
        "../escape.txt",
        "/etc/passwd",
    ]
    for rel in forbidden:
        assert package_release.audit_entry_name(rel), f"Expected audit rejection for {rel}"

    allowed = [
        "fntech2-launcher.exe",
        "win64/fntech2.exe",
        "win64/fntech2.ded.exe",
        "win32/fntech2.exe",
        "win32/fntech2.ded.exe",
        "README.html",
        "LICENSE",
        "CREDITS.md",
        "THIRD_PARTY_NOTICES.md",
        "MIGRATION.md",
    ]
    for rel in allowed:
        assert not package_release.audit_entry_name(rel), f"Unexpected audit rejection for {rel}"


def test_package_release_unified_windows_layout_and_arch_enforcement(tmp_path: Path) -> None:
    win64 = tmp_path / "win64"
    win32 = tmp_path / "win32"
    _write_fake_pe(win64 / "fntech2-launcher.exe", package_release.PE_MACHINE_X64)
    _write_fake_pe(win64 / "fntech2.exe", package_release.PE_MACHINE_X64)
    _write_fake_pe(win64 / "fntech2.ded.exe", package_release.PE_MACHINE_X64)
    _write_fake_pe(win64 / "bin" / "fmt.dll", package_release.PE_MACHINE_X64)
    _write_fake_pe(win32 / "fntech2.exe", package_release.PE_MACHINE_X86)
    _write_fake_pe(win32 / "fntech2.ded.exe", package_release.PE_MACHINE_X86)
    _write_fake_pe(win32 / "bin" / "fmt.dll", package_release.PE_MACHINE_X86)
    # Dev-only symbols should be stripped automatically
    (win64 / "fntech2.pdb").write_bytes(b"pdb")
    (win64 / "game_profile_tests.exe").write_bytes(b"test")

    out_zip = tmp_path / "fntech2-test-windows-unified.zip"
    sums_path = tmp_path / "SHA256SUMS.txt"
    package_release.build_unified_windows(win64, win32, out_zip, repo_root=ROOT)
    package_release.write_checksums([out_zip], sums_path)

    assert not package_release.audit_archive(out_zip)
    with zipfile.ZipFile(out_zip, "r") as zf:
        names = set(zf.namelist())
    assert "fntech2-launcher.exe" in names
    assert "win64/fntech2.exe" in names
    assert "win64/fntech2.ded.exe" in names
    assert "win64/fmt.dll" in names
    assert "win32/fntech2.exe" in names
    assert "win32/fntech2.ded.exe" in names
    assert "win32/fmt.dll" in names
    assert "LICENSE" in names
    assert "MIGRATION.md" in names
    assert "win64/fntech2.pdb" not in names
    assert "win64/game_profile_tests.exe" not in names
    assert "win64/fntech2-launcher.exe" not in names

    sum_text = sums_path.read_text(encoding="utf-8")
    assert package_release.sha256_file(out_zip) in sum_text
    assert out_zip.name in sum_text

    # Swapping win32 with an x64 binary must fail architecture verification
    bad_win32 = tmp_path / "bad_win32"
    _write_fake_pe(bad_win32 / "fntech2.exe", package_release.PE_MACHINE_X64)
    _write_fake_pe(bad_win32 / "fntech2.ded.exe", package_release.PE_MACHINE_X86)
    with pytest.raises(ValueError, match="Architecture verification failed"):
        package_release.build_unified_windows(win64, bad_win32, tmp_path / "bad.zip", repo_root=ROOT)

    # Slipping a retail pak into win32 must fail the engine-only audit
    poisoned_win32 = tmp_path / "poisoned_win32"
    _write_fake_pe(poisoned_win32 / "fntech2.exe", package_release.PE_MACHINE_X86)
    _write_fake_pe(poisoned_win32 / "fntech2.ded.exe", package_release.PE_MACHINE_X86)
    (poisoned_win32 / "baseq2").mkdir(parents=True)
    (poisoned_win32 / "baseq2" / "pak0.pak").write_bytes(b"PACK")
    with pytest.raises(ValueError, match="Engine-only audit failed"):
        package_release.build_unified_windows(win64, poisoned_win32, tmp_path / "poisoned.zip", repo_root=ROOT)


def test_release_workflow_and_packaging_manifests_valid() -> None:
    rel_yml = (ROOT / ".github" / "workflows" / "release.yml").read_text(encoding="utf-8")
    assert "draft: true" in rel_yml
    assert "prerelease: false" in rel_yml
    assert "package_release.py unified-windows" in rel_yml
    assert "package_release.py audit" in rel_yml
    assert "SHA256SUMS.txt" in rel_yml
    assert "-Dbuild-game=false" in rel_yml
    assert "-Dbuild-rerelease-game=false" in rel_yml

    build_yml = (ROOT / ".github" / "workflows" / "build.yml").read_text(encoding="utf-8")
    assert "imgui" in build_yml
    assert "linux-arm64:" in build_yml
    assert "macos-arm64:" in build_yml

    # Validate Flatpak AppStream XML parses cleanly
    metainfo = ROOT / "packaging" / "flatpak" / "io.github.themuffinator.fnTech2.metainfo.xml"
    tree = ET.parse(metainfo)
    root = tree.getroot()
    assert root.tag == "component"
    assert root.findtext("id") == "io.github.themuffinator.fnTech2"
    assert root.findtext("project_license") == "GPL-2.0-or-later"

    # Validate Scoop JSON template parses cleanly
    scoop_path = ROOT / "packaging" / "windows" / "scoop" / "fntech2.json.in"
    scoop = json.loads(scoop_path.read_text(encoding="utf-8"))
    assert scoop["license"] == "GPL-2.0-or-later"
    assert "fntech2-launcher.exe" in scoop["bin"]

    # Validate remaining packaging files and migration doc exist
    for rel in [
        "packaging/flatpak/io.github.themuffinator.fnTech2.yml",
        "packaging/flatpak/io.github.themuffinator.fnTech2.desktop",
        "packaging/linux/build-appimage.sh",
        "packaging/linux/PKGBUILD.in",
        "packaging/linux/README.md",
        "packaging/windows/winget/themuffinator.fnTech2.yaml.in",
        "packaging/macos/build-app-bundle.sh",
        "packaging/macos/fntech2.rb.in",
        "docs/MIGRATION.md",
    ]:
        assert (ROOT / rel).is_file(), f"Missing packaging artifact: {rel}"


def test_source_contracts_for_q2cl02_q2mp01_plat02() -> None:
    files_c = (ROOT / "src" / "common" / "files.c").read_text(encoding="utf-8")
    assert "FS_ValidateModDirectory" in files_c
    assert "FS_ListMods" in files_c
    assert "Loc_ReloadFile" in files_c

    vk_main = (ROOT / "src" / "rend_vk" / "vk_main.c").read_text(encoding="utf-8")
    assert "VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME" in vk_main
    assert "VK_KHR_MULTIVIEW_EXTENSION_NAME" in vk_main
    assert "VK_KHR_MAINTENANCE2_EXTENSION_NAME" in vk_main
    assert "vk_state.media_shutdown" in vk_main

    gamedll = (ROOT / "src" / "common" / "gamedll.c").read_text(encoding="utf-8")
    assert "FNTECH2_GAMELIB_DIR" in gamedll
    assert "sys_gamelibpath" in gamedll
    assert "yamagi-quake2" in gamedll
    assert "os_access(path, R_OK)" in gamedll

    demo_c = (ROOT / "src" / "client" / "demo.c").read_text(encoding="utf-8")
    for cmd in ("demo_pause", "demo_step", "demo_speed", "demo_rewind", "demo_ff"):
        assert f'"{cmd}"' in demo_c

    servers_c = (ROOT / "src" / "client" / "ui" / "servers.c").read_text(encoding="utf-8")
    assert "ui_masters" in servers_c
    assert "recent_servers.lst" in servers_c
    assert "RebuildFilteredList" in servers_c

    mods_c = (ROOT / "src" / "client" / "ui" / "mods.c").read_text(encoding="utf-8")
    assert "M_Menu_Mods" in mods_c
    assert "M_Menu_Maps" in mods_c
