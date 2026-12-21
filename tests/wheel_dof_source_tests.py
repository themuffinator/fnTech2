"""Source-level contract tests for Q2RE weapon/inventory wheels, weapon bar, and 5-pass DoF."""

from __future__ import annotations

from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def _read(rel: str) -> str:
    return (ROOT / rel).read_text(encoding="utf-8")


def test_wheel_and_weapon_bar_contracts() -> None:
    wheel_c = _read("src/client/wheel.c")
    input_c = _read("src/client/input.c")
    screen_c = _read("src/client/screen.c")
    main_c = _read("src/client/main.c")
    menu = _read("src/client/ui/q2pro.menu")
    images_c = _read("src/refresh/images.c")

    # All 16 ww_* cvars and multi-mode weapon bar + legacy alias must be present
    # without polluting serverinfo/userinfo strings.
    for cvar_name in (
        "ww_ammo_size",
        "ww_arrow_offset",
        "ww_controller_exit_timeout",
        "ww_deadzone_timeout",
        "ww_hover_scale",
        "ww_hover_time",
        "ww_mouse_deadzone_speed",
        "ww_mouse_sensitivity",
        "ww_popout_amount",
        "ww_popout_speed",
        "ww_screen_frac_x",
        "ww_screen_frac_y",
        "ww_size",
        "ww_timer_speed",
        "ww_unavailable_shade_value",
        "ww_underpic_nudge_amount",
        "cl_weapon_bar",
        "cl_weaponBar",
        "cl_weapon_bar_full",
        "cl_weapon_bar_low_ammo",
    ):
        assert f'"{cvar_name}"' in wheel_c, f"Missing cvar {cvar_name} in wheel.c"

    assert "weapon_bar_classic_supported" in wheel_c
    assert "CL_WeaponBar_NotifyClassicSwitch" in input_c

    assert 'Cvar_Get("ww_timer_speed", "3.0", CVAR_ARCHIVE)' in wheel_c
    assert "CVAR_SERVERINFO" not in wheel_c
    assert "CVAR_USERINFO" not in wheel_c

    # Q2RE feature parity: powerup-wheel weapons (e.g. Grapple), language-independent
    # drop_index, procedural arrow sprite, shared wheel + SP slow-time DoF intensity.
    assert "weapon->is_powerup" in wheel_c
    assert "drop_index %i" in wheel_c
    assert "_fntech2_wheel_arrow" in wheel_c
    assert "R_DrawStretchRotatePic" in wheel_c
    assert "CL_Wheel_DofIntensity" in wheel_c
    assert "NA_LOOPBACK" in wheel_c
    assert "cl.maxclients == 1" in wheel_c

    # Input suppression, icon fallback, and lifecycle wiring.
    precache_c = _read("src/client/precache.c")
    assert "R_RegisterImage(path, IT_PIC, IF_OPTIONAL)" in precache_c
    assert "CL_Wheel_StepSelection" in wheel_c
    assert "CL_Wheel_IsOpen()" in input_c
    assert "CL_Wheel_AllowAttack()" in input_c
    assert "CL_Wheel_ApplyButtons()" in input_c
    assert "CL_Wheel_Precache()" in screen_c
    assert "CL_Wheel_Reset()" in main_c

    # Menu options for weapon bar (exact 4 modes: 0=hidden, 1=Q3, 2=bottom static, 3=right side; no left side)
    # and master DoF toggle.
    assert 'values "weapon bar" cl_weapon_bar hidden "Quake 3 style" "bottom static" "right side"' in menu
    assert "WEAPON_BAR_STATIC_LEFT" not in wheel_c
    assert "WEAPON_BAR_TIMED_Q2R" not in wheel_c
    assert 'toggle "depth of field" r_dof' in menu
    assert "cl_menu_bokeh_blur" not in menu

    # OpenGL R_RegisterRawImage must copy caller pixels instead of freeing them.
    fn_start = images_c.index("qhandle_t GL_R_RegisterRawImage")
    fn_end = images_c.index("void GL_R_UnregisterImage")
    fn_body = images_c[fn_start:fn_end]
    assert "memcpy(copy, pic" in fn_body
    assert "IMG_Load(image, copy)" in fn_body
    assert "Z_Free(copy)" in fn_body
    assert "Z_Free(pic)" not in fn_body


def test_client_dof_wiring_contracts() -> None:
    view_c = _read("src/client/view.c")
    main_c = _read("src/client/main.c")
    refresh_h = _read("inc/refresh/refresh.h")
    playerconfig_c = _read("src/client/ui/playerconfig.c")

    assert "int         view_count;" in refresh_h
    assert "CL_Wheel_DofIntensity()" in view_c
    assert "cl.refdef.view_count = 1;" in view_c
    assert "cl_menu_bokeh_blur" not in view_c
    assert "V_ResetDof()" in main_c
    assert "m_player.refdef.dof_strength = 0.0f;" in playerconfig_c
    assert "m_player.refdef.view_count = 1;" in playerconfig_c


def test_opengl_and_vulkan_five_pass_bokeh_dof_parity() -> None:
    dof_params_h = _read("inc/renderer/dof_params.h")
    gl_h = _read("src/refresh/gl.h")
    gl_shader = _read("src/refresh/shader.c")
    gl_main = _read("src/refresh/main.c")
    gl_tex = _read("src/refresh/texture.c")
    vk_pp = _read("src/rend_vk/vk_postprocess.c")
    vk_dof_frag = _read("src/rend_vk/shaders/vk_dof.frag")

    # Shared dispatch parameter contract.
    assert "intensity * 4.0f + 2.0f" in dof_params_h
    assert "1000.0f" in dof_params_h
    assert "/ 400.0 + 0.5" in dof_params_h
    assert "split_screen_count > 1" in dof_params_h

    # OpenGL 5-pass bokeh pipeline & cvars.
    for token in (
        "TEXNUM_PP_DOF_COC",
        "TEXNUM_PP_DOF_0",
        "TEXNUM_PP_DOF_1",
        "FBO_DOF_COC",
        "FBO_DOF_0",
        "FBO_DOF_1",
        "GLS_DOF_COC",
        "GLS_DOF_DOWNSAMPLE",
        "GLS_DOF_BOKEH",
        "GLS_DOF_TENT",
        "GLS_DOF_MASK",
        "vec4_t      dof_screen;",
    ):
        assert token in gl_h, f"Missing OpenGL DoF token {token} in gl.h"

    assert "GL_R16F" in gl_tex
    assert "GL_RGBA16F" in gl_tex
    assert "R_CalcDofDownsampleExtent" in gl_tex
    assert "gl_static.postfx_dof_allocated = false;" in gl_tex

    for token in (
        "vec4 u_dof_screen;",
        "GLS_DOF_COC",
        "GLS_DOF_DOWNSAMPLE",
        "GLS_DOF_BOKEH",
        "GLS_DOF_TENT",
        "kernel[22]",
        "0.2126, 0.7152, 0.0722",
        "3.14159265 / 22.0",
        "s + dof.a - s * dof.a",
    ):
        assert token in gl_shader, f"Missing OpenGL 5-pass shader token {token}"

    assert 'Cvar_Get("r_dof", "1", CVAR_ARCHIVE)' in gl_main
    assert 'Cvar_Get("r_dofBlurRange", "0.0", 0)' in gl_main
    assert 'Cvar_Get("r_dofFocusDistance", "0.0", 0)' in gl_main
    assert 'Cvar_Get("r_dofFocusRange", "0.0", 0)' in gl_main
    assert "R_BuildDofDispatchParams" in gl_main

    # Vulkan 5-pass bokeh pipeline & cvars.
    for token in (
        "VK_FORMAT_R16_SFLOAT",
        "VK_FORMAT_R16G16B16A16_SFLOAT",
        "dof_coc_render_pass",
        "dof_half_render_pass",
        "dof_coc_pipeline",
        "dof_half_pipeline",
        "R_BuildDofDispatchParams",
        "R_CalcDofDownsampleExtent",
        'Cvar_Get("r_dof", "1", CVAR_ARCHIVE)',
        'Cvar_Get("r_dofBlurRange", "0.0", 0)',
        'Cvar_Get("r_dofFocusDistance", "0.0", 0)',
        'Cvar_Get("r_dofFocusRange", "0.0", 0)',
    ):
        assert token in vk_pp, f"Missing Vulkan DoF token {token} in vk_postprocess.c"

    assert "VK_PostProcess_UpdateDofBlurKernel" not in vk_pp

    for token in (
        "k_dof_kernel[22]",
        "texelFetch(tex0, pixel, 0).r",
        "0.2126, 0.7152, 0.0722",
        "3.14159265 / 22.0",
        "s + dof.a - s * dof.a",
    ):
        assert token in vk_dof_frag, f"Missing Vulkan 5-pass shader token {token}"
