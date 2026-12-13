from __future__ import annotations

from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def test_game_profile_initialized_before_filesystem() -> None:
    common_c = (ROOT / "src" / "common" / "common.c").read_text(encoding="utf-8")
    init_profile_idx = common_c.index("Com_InitGameProfile();")
    fs_init_idx = common_c.index("FS_Init();")
    lock_idx = common_c.index("Com_LockGameProfileCvars();")
    assert init_profile_idx < fs_init_idx < lock_idx


def test_homedir_not_overwritten_when_explicit() -> None:
    files_c = (ROOT / "src" / "common" / "files.c").read_text(encoding="utf-8")
    assert "com_rerelease->integer == RERELEASE_MODE_YES && !sys_homedir->string[0]" in files_c


def test_builtin_menu_registers_application_name() -> None:
    files_c = (ROOT / "src" / "common" / "files.c").read_text(encoding="utf-8")
    assert 'APPLICATION ".menu"' in files_c


def test_agents_temp_gitignored() -> None:
    gitignore = (ROOT / ".gitignore").read_text(encoding="utf-8").splitlines()
    assert ".agents/temp/" in gitignore
    assert ".tmp/" in gitignore


def test_proxy_write_dir_and_pos_guard_null() -> None:
    for rel in (
        Path("src/server/kmq2_proxy/kmq2_proxy.c"),
        Path("src/server/q2test_proxy/q2test_proxy.c"),
        Path("src/server/sin_proxy/sin_proxy.c"),
    ):
        src = (ROOT / rel).read_text(encoding="utf-8")
        dir_marker = (
            "static void wrap_WriteDir(const vec3_t dir)"
            if "static void wrap_WriteDir(const vec3_t dir)" in src
            else "static void wrap_WriteDir(vec3_t dir)"
        )
        pos_marker = (
            "static void wrap_WritePosition(const vec3_t pos)"
            if "static void wrap_WritePosition(const vec3_t pos)" in src
            else "static void wrap_WritePosition(vec3_t pos)"
        )
        dir_fn = src.split(dir_marker, 1)[1].split("}", 1)[0]
        pos_fn = src.split(pos_marker, 1)[1].split("}", 1)[0]
        assert "if (dir)" in dir_fn and "VectorClear(op->v)" in dir_fn, str(rel)
        assert "if (pos)" in pos_fn and "VectorClear(op->v)" in pos_fn, str(rel)

    kp_src = (ROOT / "src/server/kingpin_proxy/kingpin_proxy.c").read_text(encoding="utf-8")
    kp_pos = kp_src.split("static void wrap_WritePosition(vec3_t pos)", 1)[1].split("\n}", 1)[0]
    kp_dir = kp_src.split("static void wrap_WriteDir(vec3_t dir)", 1)[1].split("\n}", 1)[0]
    assert "pos ? pos : zero" in kp_pos
    assert "dir ? dir : zero" in kp_dir

    h2_src = (ROOT / "src/server/heretic2_proxy/heretic2_proxy.c").read_text(encoding="utf-8")
    h2_pos = h2_src.split("static void h2_pf_WritePosition(vec3_t pos)", 1)[1].split("\n}", 1)[0]
    h2_dir = h2_src.split("static void h2_pf_WriteDir(vec3_t dir)", 1)[1].split("\n}", 1)[0]
    assert "if (op && pos)" in h2_pos
    assert "if (op && dir)" in h2_dir


def test_blendo_padlock_and_freon_temp_entities() -> None:
    tent_c = (ROOT / "src/client/tent.c").read_text(encoding="utf-8")
    effects_c = (ROOT / "src/client/effects.c").read_text(encoding="utf-8")
    assert "if (Com_GameIsBlendo() && te.type == TE_BLASTER2)" in tent_c
    assert "if (Com_GameIsBlendo() && te.type == TE_SPARKS)" in tent_c
    assert "CL_BlendoElectricSparks(te.pos1, te.dir);" in tent_c
    assert "void CL_BlendoSparkParticles(" in effects_c
    assert "void CL_BlendoElectricSparks(" in effects_c


def test_heretic2_surface_flag_normalization_parity() -> None:
    bsp_tmpl = (ROOT / "src/common/bsp_template.c").read_text(encoding="utf-8")
    assert "out->draw_flags = H2_NormalizeSurfFlags(out->c.flags);" in bsp_tmpl

    for rel in (
        Path("src/refresh/surf.c"),
        Path("src/refresh/shadow.c"),
        Path("src/rend_vk/vk_world.c"),
        Path("src/rend_vk/vk_shadow.c"),
    ):
        src = (ROOT / rel).read_text(encoding="utf-8")
        assert "draw_flags" in src, str(rel)


def test_heretic2_hidden_mesh_mask_parity() -> None:
    for rel in (
        Path("src/refresh/mesh.c"),
        Path("src/refresh/shadow.c"),
        Path("src/rend_vk/vk_entity.c"),
    ):
        src = (ROOT / rel).read_text(encoding="utf-8")
        assert "hidden_mesh_mask" in src, str(rel)


def test_sprite_additive_blend_parity() -> None:
    gl_main = (ROOT / "src/refresh/main.c").read_text(encoding="utf-8")
    gl_sprite = gl_main.split("static void GL_DrawSpriteModel(", 1)[1].split("static void GL_DrawNullModel(", 1)[0]
    assert "RF_TRANS_ADDITIVE" in gl_sprite and "GLS_BLEND_ADD" in gl_sprite

    vk_ent = (ROOT / "src/rend_vk/vk_entity.c").read_text(encoding="utf-8")
    vk_sprite = vk_ent.split("static bool VK_Entity_AddSprite(", 1)[1].split("static vk_vertex_t VK_Entity_BeamVertex(", 1)[0]
    assert "RF_TRANS_ADDITIVE" in vk_sprite and "VK_Entity_EmitTriBlend" in vk_sprite
    assert "VK_ENTITY_VERTEX_NO_FOG" in vk_sprite


def test_sof_profile_runtime_and_renderers_wired() -> None:
    sv_game = (ROOT / "src/server/game.c").read_text(encoding="utf-8")
    cgame = (ROOT / "src/client/cgame_classic.c").read_text(encoding="utf-8")
    gl_models = (ROOT / "src/refresh/models.c").read_text(encoding="utf-8")
    vk_entity = (ROOT / "src/rend_vk/vk_entity.c").read_text(encoding="utf-8")
    assert "GetSoFGameAPI(&import)" in sv_game
    assert "HUD_DrawSoF(hud_vrect, ps);" in cgame
    assert "SOF_GHB_MAGIC" in gl_models
    assert "SOF_GHB_MAGIC" in vk_entity


def test_hexen2_profile_and_runtime_isolation() -> None:
    profile_cpp = (ROOT / "src/common/game_profile.cpp").read_text(encoding="utf-8")
    cl_parse_c = (ROOT / "src/q1/q1_cl_parse.c").read_text(encoding="utf-8")
    assert "FNTECH2_PROFILE_HEXEN2" in profile_cpp
    assert "FNTECH2_MODULE_ABI_HEXENC" in profile_cpp
    assert "H2_CL_IsHexen2Protocol(q1_cl.protocol)" in cl_parse_c
    assert "H2_CL_ParseServerSubMessage" in cl_parse_c


def test_kpf_mounts_below_base_game_dir_lifo() -> None:
    files_c = (ROOT / "src/common/files.c").read_text(encoding="utf-8")
    fn = files_c.split("static void setup_base_paths(", 1)[1].split("\n}\n", 1)[0]
    kpf_idx = fn.index("add_game_kpf(FS_PATH_BASE | FS_DIR_BASE, base);")
    dir_idx = fn.index("add_game_dir(FS_PATH_BASE | FS_DIR_BASE, base, base_game, *home);")
    assert kpf_idx < dir_idx, "LIFO search path must keep id1/pak0.pak (Q1RE) & baseq2/ above KPF"


def test_posix_case_insensitive_fs_and_cdtracks_wired() -> None:
    files_c = (ROOT / "src/common/files.c").read_text(encoding="utf-8")
    ogg_c = (ROOT / "src/client/sound/ogg.c").read_text(encoding="utf-8")
    assert "bool FS_ResolveCaseInsensitivePath(" in files_c
    assert "FS_ResolveCaseInsensitivePath(path, subdir, fullpath, sizeof(fullpath))" in ogg_c
    assert 'add_music_subdir(path, "sound/cdtracks", flags);' in ogg_c


def test_wayland_waits_for_initial_configure_before_ready() -> None:
    wl_c = (ROOT / "src/unix/video/wayland.c").read_text(encoding="utf-8")
    assert "wl.configured" in wl_c
    assert "wl.ready" in wl_c
    assert "libdecor_dispatch(wl.libdecor, 0)" in wl_c


def test_mod_texture_precedence_and_vk_override_cvars() -> None:
    gl_img = (ROOT / "src/refresh/images.c").read_text(encoding="utf-8")
    vk_ui = (ROOT / "src/rend_vk/vk_ui.c").read_text(encoding="utf-8")
    assert "const unsigned path_passes[2] = { FS_PATH_GAME, FS_PATH_BASE };" in gl_img
    assert "const unsigned path_passes[2] = { FS_PATH_GAME, FS_PATH_BASE };" in vk_ui
    assert 'Cvar_Get("r_override_textures"' in vk_ui
    assert 'Cvar_Get("r_texture_overrides"' in vk_ui


def test_double_precision_lightmap_extents_in_gl_and_q1() -> None:
    surf_c = (ROOT / "src/refresh/surf.c").read_text(encoding="utf-8")
    q1_bsp = (ROOT / "src/q1/q1_bsp.c").read_text(encoding="utf-8")
    assert "double tc[2], mins[2], maxs[2];" in surf_c
    assert "double mins[2] = { 999999.0, 999999.0 };" in q1_bsp


def test_vk_device_and_surface_lost_recovery_guards() -> None:
    vk_main = (ROOT / "src/rend_vk/vk_main.c").read_text(encoding="utf-8")
    assert "VK_HandleDeviceLost(" in vk_main
    assert "result == VK_ERROR_SURFACE_LOST_KHR" in vk_main
    assert "if (ctx->device && !vk_state.device_lost)" in vk_main


def test_no_legacy_trailing_one_element_flex_arrays() -> None:
    import re
    checked = [
        "inc/common/bsp.h",
        "inc/common/common.h",
        "inc/shared/files.h",
        "inc/format/pcx.h",
        "src/common/files.c",
        "src/common/cmd.c",
        "src/client/client.h",
        "src/client/main.c",
        "src/client/locs.c",
        "src/client/ui/demos.c",
        "src/client/ui/mods.c",
        "src/client/ui/servers.c",
        "src/server/server.h",
        "src/server/ac.c",
        "src/server/mvd/client.h",
    ]
    pat = re.compile(r"\b(?:char|byte|uint8_t)\s+\w+\[1\]\s*;")
    for rel in checked:
        txt = (ROOT / rel).read_text(encoding="utf-8")
        assert not pat.search(txt), f"Legacy [1] flexible array still present in {rel}"


def test_posix_64bit_file_offset_bits_in_meson() -> None:
    meson = (ROOT / "meson.build").read_text(encoding="utf-8")
    assert "'-D_FILE_OFFSET_BITS=64'" in meson


def test_sky_casts_local_dlight_shadows_only() -> None:
    gl_sh = (ROOT / "src/refresh/shadow.c").read_text(encoding="utf-8")
    vk_sh = (ROOT / "src/rend_vk/vk_shadow.c").read_text(encoding="utf-8")
    assert "#define GL_SHADOW_FACE_SKY BIT(3)" in gl_sh
    assert "#define VK_SHADOW_FACE_SKY BIT(3)" in vk_sh
    assert "(fb->flags & GL_SHADOW_FACE_SKY) && view" in gl_sh
    assert "(fb->flags & VK_SHADOW_FACE_SKY) && view" in vk_sh


def test_wayland_cursor_shape_and_default_fallback() -> None:
    wl_c = (ROOT / "src/unix/video/wayland.c").read_text(encoding="utf-8")
    assert '"default", "left_ptr", "arrow"' in wl_c
    assert "wp_cursor_shape_manager_v1" in wl_c
    assert "wl_surface_commit(wl.cursor_surface);" in wl_c


def test_windows_dwm_corners_and_discrete_gpu_exports() -> None:
    win_c = (ROOT / "src/windows/client.c").read_text(encoding="utf-8")
    assert "__declspec(dllexport) DWORD NvOptimusEnablement = 0x00000001;" in win_c
    assert "__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;" in win_c
    assert "Win_ApplyWindowCornerPreference(" in win_c


def test_crosshair_cvars_archived_and_fractional_q1_hud_scale() -> None:
    screen_c = (ROOT / "src/client/screen.c").read_text(encoding="utf-8")
    for cv in ("ch_health", "ch_red", "ch_green", "ch_blue", "ch_alpha", "ch_scale", "ch_x", "ch_y"):
        assert f'Cvar_Get("{cv}"' in screen_c
        line = [ln for ln in screen_c.splitlines() if f'Cvar_Get("{cv}"' in ln][0]
        assert "CVAR_ARCHIVE" in line, f"{cv} missing CVAR_ARCHIVE"
    sbar_c = (ROOT / "src/q1/q1_sbar.c").read_text(encoding="utf-8")
    menu_c = (ROOT / "src/q1/q1_menu.c").read_text(encoding="utf-8")
    assert "static float Q1_Sbar_Scale(void)" in sbar_c
    assert "static float Q1_Menu_Scale(void)" in menu_c
