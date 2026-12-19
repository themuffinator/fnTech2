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
        "kingpin.exe",
        "sin.exe",
        "heretic2.exe",
        "daikatana.exe",
        "anox.exe",
        "ufo.exe",
        "sof.exe",
        "h2.exe",
        "glh2.exe",
        "data1/progs2.dat",
        "data1/strings.txt",
        "base/ghoul/weapon/inview/pistol1.ghb",
        "base/sound/weapon/shot.adp",
        "models/paladin.mdl",
        "base/pak0.sin",
        "base/H2Common.dll",
        "base/Player.dll",
        "base/game.dll",
        "base/video/Bumper.smk",
        "textures/wall.swl",
        "models/hero.fm",
        "models/hiro.dkm",
        "models/thug.mdx",
        "rerelease/QuakeEX.kpf",
        "save/slot0.savx",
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
    # Dev-only symbols, tests, probes, and benchmarks should be stripped automatically
    (win64 / "fntech2.pdb").write_bytes(b"pdb")
    (win64 / "game_profile_tests.exe").write_bytes(b"test")
    (win64 / "sin_probe_game.dll").write_bytes(b"probe")
    (win64 / "heretic2_probe_game.dll").write_bytes(b"probe")
    (win64 / "fntech2_test_online_provider.dll").write_bytes(b"prov")
    (win64 / "rmlui_bench.exe").write_bytes(b"bench")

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
    assert "win64/sin_probe_game.dll" not in names
    assert "win64/heretic2_probe_game.dll" not in names
    assert "win64/fntech2_test_online_provider.dll" not in names
    assert "win64/rmlui_bench.exe" not in names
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


def test_cgame_lifecycle_kfont_scaling_and_demo_cleanup() -> None:
    cgame_c = (ROOT / "src" / "client" / "cgame.c").read_text(encoding="utf-8")
    assert "static bool cgame_initialized;" in cgame_c
    assert "void CG_InitSession(void)" in cgame_c
    assert "void CG_ShutdownSession(void)" in cgame_c
    assert "CG_ShutdownSession();" in cgame_c
    assert "scr.kfont.line_height : CONCHAR_HEIGHT) * draw_scale" in cgame_c
    assert "ch->w * draw_scale" in cgame_c
    assert "cls.demo.playback && cl.attractloop" in cgame_c

    parse_c = (ROOT / "src" / "client" / "parse.c").read_text(encoding="utf-8")
    assert "CG_InitSession();" in parse_c
    assert "cl.attractloop = serverdata->attractloop != 0;" in parse_c

    main_c = (ROOT / "src" / "client" / "main.c").read_text(encoding="utf-8")
    assert "CG_ShutdownSession();" in main_c

    demo_c = (ROOT / "src" / "client" / "demo.c").read_text(encoding="utf-8")
    assert "Q2PROTO_deflate_args_destroy(&cls.demo.q2proto_deflate);" in demo_c
    assert "Z_Freep(&cls.demo.z_buffer);" in demo_c
    assert "features.playerstate_clientnum" in demo_c
    assert "!snap_ok || cls.demo.buffer.overflowed" in demo_c


def test_mvd_wire_codec_and_header_contracts() -> None:
    msg_c = (ROOT / "src" / "common" / "msg.c").read_text(encoding="utf-8")
    assert "MSG_WriteCoordP(" in msg_c
    assert "MSG_WriteCoordE(" in msg_c
    assert "MSG_WriteDeltaCoord(" in msg_c
    assert "void MSG_WritePos(const vec3_t pos, msgEsFlags_t flags)" in msg_c
    assert "pflags |= PPS_MOREBITS; // MOREBITS == REMOVE for old demos" in msg_c
    assert "if ((flags & MSG_PS_MOREBITS) && (pflags & PPS_MOREBITS))" in msg_c

    mvd_c = (ROOT / "src" / "server" / "mvd.c").read_text(encoding="utf-8")
    assert "SZ_WriteByte(buf, op | (bits << SVCMD_BITS));" in mvd_c
    assert "SZ_WriteByte(&mvd.datagram, mvd_sound | (extrabits << SVCMD_BITS));" in mvd_c
    assert "bits ? 128 : 0" not in mvd_c

    mvd_parse_c = (ROOT / "src" / "server" / "mvd" / "parse.c").read_text(encoding="utf-8")
    assert "q2proto_var_coords_set_float(&sound_msg.sound.pos, origin);" in mvd_parse_c
    assert "q2proto_server_write(&cl->q2proto_ctx, (uintptr_t)&cl->io_data, &sound_msg)" in mvd_parse_c
    assert "mvd->version <= PROTOCOL_VERSION_MVD_CURRENT" in mvd_parse_c
    assert "svs.server_info.game_api = svs.game_api;" in mvd_parse_c

    mvd_client_c = (ROOT / "src" / "server" / "mvd" / "client.c").read_text(encoding="utf-8")
    assert "MSG_WriteShort(mvd->version);" in mvd_client_c
    assert "MSG_WriteLong(mvd->version);" not in mvd_client_c

    mvd_game_c = (ROOT / "src" / "server" / "mvd" / "game.c").read_text(encoding="utf-8")
    assert "client->ps.viewangles[i] - client->lastcmd.angles[i]" in mvd_game_c
    assert "ANGLE2SHORT(client->ps.viewangles[i])" not in mvd_game_c


def test_source_contracts_for_q2cl01_and_q2cl03() -> None:
    # Q2CL-01: Win32 classic Q2 preferred DLL base reservation before Vulkan ICD load
    gamedll_c = (ROOT / "src" / "common" / "gamedll.c").read_text(encoding="utf-8")
    assert "GameDll_ReserveClassicPreferredBases" in gamedll_c
    assert "GameDll_ReleaseClassicPreferredBases" in gamedll_c
    assert "0x20000000" in gamedll_c and "0x10000000" in gamedll_c

    common_c = (ROOT / "src" / "common" / "common.c").read_text(encoding="utf-8")
    assert "GameDll_ReserveClassicPreferredBases();" in common_c
    assert "Arena_Shutdown();" in common_c
    assert "Kmq2Script_ShutdownWorldScripts();" in common_c

    # Q2CL-03: Isolated kmq2 profile, fs_allow_pk3, .savz, .arena, GL/VK world .script parity
    profile_cpp = (ROOT / "src" / "common" / "game_profile.cpp").read_text(encoding="utf-8")
    assert "FNTECH2_PROFILE_KMQ2" in profile_cpp
    assert "FNTECH2_MODULE_ABI_KMQ2" in profile_cpp
    assert "Com_GameIsKMQ2Standard" in profile_cpp

    files_c = (ROOT / "src" / "common" / "files.c").read_text(encoding="utf-8")
    assert "fs_allow_pk3" in files_c
    assert "basegame3" in files_c

    save_c = (ROOT / "src" / "server" / "save.c").read_text(encoding="utf-8")
    assert "sv_save_compress" in save_c
    assert "Kmq2Save_WriteSavzVfs" in save_c
    assert "Kmq2Save_ReadSavzEntryVfs" in save_c

    gl_tess = (ROOT / "src" / "refresh" / "tess.c").read_text(encoding="utf-8")
    assert "GL_DrawScriptedFace" in gl_tess
    assert "GLS_BLEND_MOD2X" in gl_tess

    vk_world = (ROOT / "src" / "rend_vk" / "vk_world.c").read_text(encoding="utf-8")
    assert "VK_World_RecordScripted" in vk_world
    assert "pipeline_script_mod2x" in vk_world
    assert "pipeline_script_add" in vk_world

    vk_shadow = (ROOT / "src" / "rend_vk" / "vk_shadow.c").read_text(encoding="utf-8")
    assert "sc->noshadow" in vk_shadow

    gl_shadow = (ROOT / "src" / "refresh" / "shadow.c").read_text(encoding="utf-8")
    assert "sc->noshadow" in gl_shadow
