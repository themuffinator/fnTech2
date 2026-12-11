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
