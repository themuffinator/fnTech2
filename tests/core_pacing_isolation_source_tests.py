from __future__ import annotations

import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def test_freeze_frame_lerp_and_blend_fixes() -> None:
    entities_c = (ROOT / "src" / "client" / "entities.c").read_text(encoding="utf-8")
    assert "(ops->pmove.pm_type == PM_FREEZE) != (ps->pmove.pm_type == PM_FREEZE)" in entities_c
    assert "ps->pmove.pm_type < PM_DEAD" in entities_c
    assert "static void lerp_screen_blend(" in entities_c
    assert "out[3] = lerp * to[3];" in entities_c
    assert "out[3] = (1.0f - lerp) * from[3];" in entities_c


def test_scr_add_poi_returns_on_null() -> None:
    screen_c = (ROOT / "src" / "client" / "screen.c").read_text(encoding="utf-8")
    assert 'Com_WPrintf("couldn\'t add a POI\\n");\n        return;' in screen_c


def test_no_renderer_userinfo_serverinfo_or_archive_contradiction() -> None:
    for rel in [
        "src/refresh/main.c",
        "src/refresh/texture.c",
        "src/rend_vk/vk_main.c",
        "src/rend_vk/vk_postprocess.c",
        "src/rend_vk/vk_ui.c",
        "src/renderer/renderer.c",
        "src/renderer/shadow_frontend.c",
    ]:
        text = (ROOT / rel).read_text(encoding="utf-8")
        assert "CVAR_USERINFO" not in text, f"CVAR_USERINFO found in {rel}"
        assert "CVAR_SERVERINFO" not in text, f"CVAR_SERVERINFO found in {rel}"
        assert not re.search(r"CVAR_ARCHIVE\s*\|[^;\n]*CVAR_NOARCHIVE", text), (
            f"CVAR_ARCHIVE | CVAR_NOARCHIVE contradiction in {rel}"
        )


def test_pacing_and_adaptive_vsync_contracts() -> None:
    common_c = (ROOT / "src" / "common" / "common.c").read_text(encoding="utf-8")
    assert "Sys_SleepMicroseconds(" in common_c
    assert "CL_NextWakeupUsec()" in common_c
    assert "while (msec < 1)" not in common_c

    cl_main_c = (ROOT / "src" / "client" / "main.c").read_text(encoding="utf-8")
    assert "fps_to_usec(" in cl_main_c
    assert "CL_NextWakeupUsec(void)" in cl_main_c
    assert "Com_GameProfileAllowsProtocol(" in cl_main_c

    refresh_main_c = (ROOT / "src" / "refresh" / "main.c").read_text(encoding="utf-8")
    assert "Cvar_ClampInteger(self, -1, 1)" in refresh_main_c

    vk_main_c = (ROOT / "src" / "rend_vk" / "vk_main.c").read_text(encoding="utf-8")
    assert "Cvar_ClampInteger(self, -1, 1)" in vk_main_c
    assert "VK_PRESENT_MODE_FIFO_RELAXED_KHR" in vk_main_c

    x11_c = (ROOT / "src" / "unix" / "video" / "x11.c").read_text(encoding="utf-8")
    assert "x11.extensions & QGLX_EXT_swap_control_tear" in x11_c

    wayland_c = (ROOT / "src" / "unix" / "video" / "wayland.c").read_text(encoding="utf-8")
    assert ".swap_interval = swap_interval," in wayland_c


def test_profile_protocol_and_abi_boundaries() -> None:
    sv_main_c = (ROOT / "src" / "server" / "main.c").read_text(encoding="utf-8")
    assert "SV_GetAcceptedProtocols(" in sv_main_c
    assert "SV_GetMulticastProtocol(" in sv_main_c

    cl_parse_c = (ROOT / "src" / "client" / "parse.c").read_text(encoding="utf-8")
    assert "Com_GameProfileAllowsProtocol(profile, protocol)" in cl_parse_c

    cgame_c = (ROOT / "src" / "client" / "cgame.c").read_text(encoding="utf-8")
    assert "cannot load rerelease cgame module" in cgame_c
    assert "cannot fall back to classic cgame" in cgame_c

    gamedll_c = (ROOT / "src" / "common" / "gamedll.c").read_text(encoding="utf-8")
    assert "Com_ProbeBinaryArchitecture(" in gamedll_c


def test_local_map_restart_preserves_pending_commands_until_activation() -> None:
    client = (ROOT / "src/client/main.c").read_text(encoding="utf-8")
    entities = (ROOT / "src/client/entities.c").read_text(encoding="utf-8")
    commands = (ROOT / "src/common/cmd.c").read_text(encoding="utf-8")
    disconnect = client.split("void CL_Disconnect(error_type_t type)", 1)[1].split("\n}", 1)[0]
    # Only a live loopback restart can retain the local map's queued tail.
    assert re.search(
        r"if \(type != ERR_RECONNECT \|\| cls.serverAddress.type != NA_LOOPBACK \|\|\s*"
        r"!sv_running \|\| sv_running->integer <= ss_loading\)\s*"
        r"Cbuf_ClearDeferred\(&cmd_buffer\);", disconnect
    )
    assert "Cbuf_ExecuteDeferred(&cmd_buffer);" in entities
    # A config can contain many individual commands below the per-line limit.
    defer = commands.split("void Cbuf_Defer(cmdbuf_t *buf)", 1)[1].split("\n}", 1)[0]
    assert "Cmd_Malloc(buf->cursize + 1)" in defer
    assert "memcpy(buf->defer, buf->text, buf->cursize)" in defer
    resume = commands.split("void Cbuf_ExecuteDeferred(cmdbuf_t *buf)", 1)[1].split("\n}", 1)[0]
    assert resume.index("Cbuf_ClearDeferred(buf);") < resume.index("Cbuf_Execute(buf);")


def test_core03_qol_contracts() -> None:
    cl_main_c = (ROOT / "src" / "client" / "main.c").read_text(encoding="utf-8")
    assert '"cl_pause_on_unfocus"' in cl_main_c
    assert '"cl_loadpaused"' in cl_main_c
    assert "CL_NotifySaveLoadStarting" in cl_main_c
    assert "CL_TryDismissLoadPause" in cl_main_c

    save_c = (ROOT / "src" / "server" / "save.c").read_text(encoding="utf-8")
    assert '"sv_quicksave_slots"' in save_c
    assert '"sv_autosave_slots"' in save_c
    assert '"quicksave"' in save_c
    assert '"quickload"' in save_c
    assert '"deletesave"' in save_c
    assert "commit_save_dir_atomic(" in save_c
    assert "FS_WriteFileAtomic(" in save_c

    q1_save_c = (ROOT / "src" / "q1" / "q1_save.c").read_text(encoding="utf-8")
    assert "Q1_SV_Quicksave(" in q1_save_c
    assert "Q1_SV_Quickload(" in q1_save_c
    assert "Q1_SV_DeleteSave(" in q1_save_c

    cmodel_c = (ROOT / "src" / "common" / "cmodel.c").read_text(encoding="utf-8")
    assert '"sv_map_fixes"' in cmodel_c
    assert "CM_FormatMapFixEntPath(" in cmodel_c
    assert "CM_ValidateEntityString(" in cmodel_c
    assert "CM_ApplyBuiltinMapFixes(" in cmodel_c

    mod_cfg_c = (ROOT / "src" / "client" / "mod_config.c").read_text(encoding="utf-8")
    assert '"fs_mod_config_isolation"' in mod_cfg_c
    assert "ModCfg_CaptureBaseSnapshot(" in mod_cfg_c
    assert "ModCfg_RestoreBaseSnapshot(" in mod_cfg_c
    assert "ModCfg_FormatDeltaBuffer(" in mod_cfg_c

    saves_rml = (ROOT / "src" / "client" / "ui_rmlui" / "assets" / "saves.rml").read_text(encoding="utf-8")
    rml_runtime_cpp = "\n".join(
        (ROOT / "src" / "client" / "ui_rmlui" / name).read_text(encoding="utf-8")
        for name in ("rml_runtime.cpp", "rml_screens.cpp", "rml_settings_catalog.cpp")
    )
    assert "save_modal_open" in saves_rml
    assert "saves-slot-host" in saves_rml
    assert "delete_save_slot(" in rml_runtime_cpp
    assert "action('quickload')" in saves_rml


def test_core04_polish_and_oom_contracts() -> None:
    refresh_c = (ROOT / "src" / "client" / "refresh.c").read_text(encoding="utf-8")
    assert '"r_ignorehwgamma", "1"' in refresh_c
    assert '"r_noFastRestart"' in refresh_c
    assert '"vid_display"' in refresh_c
    assert '"cl_gameIcon"' in refresh_c
    assert "VID_TryFastRestart(" in refresh_c

    win_client_c = (ROOT / "src" / "windows" / "client.c").read_text(encoding="utf-8")
    assert "SM_REMOTESESSION" in win_client_c
    assert "WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW" in win_client_c
    assert "VID_ClampWindowRectToWorkAreas(" in win_client_c
    assert "VID_ShouldUseHardwareGamma(" in win_client_c

    meson_build = (ROOT / "meson.build").read_text(encoding="utf-8")
    assert "/LARGEADDRESSAWARE" in meson_build
    assert "--large-address-aware" in meson_build

    vk_alloc_c = (ROOT / "src" / "rend_vk" / "vk_alloc.c").read_text(encoding="utf-8")
    assert "VK_Alloc_Trim(" in vk_alloc_c
    assert "Com_MemBudget_NoteOOMFallback(" in vk_alloc_c

    texture_c = (ROOT / "src" / "refresh" / "texture.c").read_text(encoding="utf-8")
    assert "Com_MemBudget_GetLiveState(" in texture_c
    assert "GL_OUT_OF_MEMORY" in texture_c

    common_c = (ROOT / "src" / "common" / "common.c").read_text(encoding="utf-8")
    assert "Com_HeadlessMode(void)" in common_c
    assert "Sys_ApplyConsoleTheme()" in common_c

