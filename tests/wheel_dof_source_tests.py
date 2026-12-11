"""Source-level contract tests for Q2RE weapon/inventory wheels, weapon bar, and DOF."""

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
    ):
        assert f'"{cvar_name}"' in wheel_c, f"Missing cvar {cvar_name} in wheel.c"

    assert "CVAR_SERVERINFO" not in wheel_c
    assert "CVAR_USERINFO" not in wheel_c

    # Q2RE feature parity: powerup-wheel weapons (e.g. Grapple), language-independent
    # drop_index, procedural arrow sprite, universal DOF blend vs singleplayer timescale.
    assert "weapon->is_powerup" in wheel_c
    assert "drop_index %i" in wheel_c
    assert "_fntech2_wheel_arrow" in wheel_c
    assert "R_DrawStretchRotatePic" in wheel_c
    assert "CL_Wheel_DofBlend" in wheel_c
    assert "cl.maxclients > 1" in wheel_c

    # Input suppression, icon fallback, and lifecycle wiring.
    precache_c = _read("src/client/precache.c")
    assert "R_RegisterImage(path, IT_PIC, IF_OPTIONAL)" in precache_c
    assert "CL_Wheel_StepSelection" in wheel_c
    assert "CL_Wheel_IsOpen()" in input_c
    assert "CL_Wheel_AllowAttack()" in input_c
    assert "CL_Wheel_ApplyButtons()" in input_c
    assert "CL_Wheel_Precache()" in screen_c
    assert "CL_Wheel_Reset()" in main_c

    # Menu options for weapon bar, DOF, and menu blur.
    assert 'values "weapon bar" cl_weapon_bar' in menu
    assert 'values "depth of field" r_dof no contextual always' in menu
    assert 'range "menu blur" cl_menu_bokeh_blur' in menu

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
    playerconfig_c = _read("src/client/ui/playerconfig.c")

    assert "cl_menu_bokeh_blur" in view_c
    assert "CL_Wheel_DofBlend()" in view_c
    assert "LAYOUTS_INVENTORY | LAYOUTS_HELP" in view_c
    assert "Sys_Milliseconds()" in view_c
    assert "v_dof_layout_blend < 0.001f" in view_c
    assert "v_dof_menu_blend < 0.001f" in view_c
    assert "V_ResetDof()" in main_c
    assert "m_player.refdef.dof_strength = 0.0f;" in playerconfig_c


def test_opengl_and_vulkan_dof_pipeline_parity() -> None:
    gl_h = _read("src/refresh/gl.h")
    gl_shader = _read("src/refresh/shader.c")
    gl_main = _read("src/refresh/main.c")
    gl_tex = _read("src/refresh/texture.c")
    vk_pp = _read("src/rend_vk/vk_postprocess.c")
    vk_dof_frag = _read("src/rend_vk/shaders/vk_dof.frag")
    vk_bloom_blur_frag = _read("src/rend_vk/shaders/vk_bloom_blur.frag")

    # OpenGL: persistent DOF allocation flag, dof_rect uniform, safe depth linearize,
    # 8-tap optical bokeh gather, bloom-conditional downscale parity, clean cvar flags.
    assert "postfx_dof_allocated" in gl_h
    assert "vec4_t      dof_rect;" in gl_h
    assert "vec4 u_dof_rect;" in gl_shader
    assert "max(abs(z + u_dof_params.z), 1e-6)" in gl_shader
    assert "dof_gather_tap(" in gl_shader
    assert "static bool gl_dof_active" not in gl_main
    assert "gl_static.postfx_dof_allocated" in gl_main
    assert 'Cvar_Get("r_dof", "1", CVAR_ARCHIVE)' in gl_main
    assert 'Cvar_Get("r_dof_blur_range", "0.0", CVAR_ARCHIVE)' in gl_main
    assert 'Cvar_Get("r_dof_focus_distance", "16.0", CVAR_ARCHIVE)' in gl_main
    assert "gl_static.postfx_dof_allocated = false;" in gl_tex

    # Vulkan: independent .zw DOF blur kernel, full-extent composite without stale
    # history load pass, safe depth linearize, matching 8-tap bokeh gather, and
    # synced Q2RE legacy aliases without CVAR_REFRESH / CVAR_SERVERINFO.
    assert "VK_PostProcess_UpdateDofBlurKernel" in vk_pp
    assert "dof_blur_kernel_sigma" in vk_pp
    assert "bloom_load_render_pass" not in vk_pp
    assert "dof_preserve_history" not in vk_pp
    assert 'Cvar_Get("r_dof", "1", CVAR_ARCHIVE)' in vk_pp
    assert '"r_dofFocusDistance"' in vk_pp
    assert '"r_dofBlurRange"' in vk_pp
    assert "use_dof_kernel" in vk_bloom_blur_frag
    assert "entry.zw : entry.xy" in vk_bloom_blur_frag
    assert "max(abs(z + push_data.params.w), 1e-6)" in vk_dof_frag
    assert "dof_gather_tap(" in vk_dof_frag
