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
    newfx_c = (ROOT / "src/client/newfx.c").read_text(encoding="utf-8")
    assert "if (te.type == TE_BLASTER2)" in tent_c
    assert "if (te.type == TE_FLECHETTE && Com_GameIsGravityBone())" in tent_c
    assert "CL_BlendoWaterfallParticles(te.pos1);" in tent_c
    assert "CL_BlendoLavaParticles(te.pos1, te.dir);" in tent_c
    assert "CL_BlendoExplosion(" in tent_c
    assert "CL_BlendoElectricSparks(te.pos1, te.dir);" in tent_c
    assert "CL_BlendoBulletDecal(" in tent_c
    assert "CL_BlendoBloodHit(" in tent_c
    assert "CL_BlendoSteamParticles(" in newfx_c
    assert "void CL_BlendoSparkParticles(" in effects_c
    assert "void CL_BlendoElectricSparks(" in effects_c
    assert "void CL_BlendoFreonParticles(" in effects_c
    assert "void CL_BlendoWaterfallParticles(" in effects_c
    assert "void CL_BlendoLavaParticles(" in effects_c
    assert "void CL_BlendoExplosion(" in effects_c


def test_gravitybone_entity_abi_events_and_hud_guards() -> None:
    proxy_c = (ROOT / "src/server/kmq2_proxy/kmq2_proxy.c").read_text(encoding="utf-8")
    entities_c = (ROOT / "src/client/entities.c").read_text(encoding="utf-8")
    effects_c = (ROOT / "src/client/effects.c").read_text(encoding="utf-8")
    screen_c = (ROOT / "src/client/screen.c").read_text(encoding="utf-8")

    # SVF isolation and Gravity Bone RDF_BLOOM isolation in kmq2_proxy
    assert "KMQ2_SVF_ENGINE_MASK" in proxy_c
    assert "if (KMQ2_IS_TFOL())" in proxy_c
    assert "KMQ2_RDF_CAMERAEFFECT | KMQ2_RDF_LETTERBOX" in proxy_c

    # Entity events (EV_LOUDSTEP..EV_PLAYER_TELEPORT2) and KMQuake2 EF/RF handling
    for ev in (
        "KMQ2_EV_LOUDSTEP",
        "KMQ2_EV_SLOSH",
        "KMQ2_EV_WADE",
        "KMQ2_EV_WADE_MUD",
        "KMQ2_EV_CLIMB_LADDER",
        "KMQ2_EV_PLAYER_TELEPORT2",
    ):
        assert ev in entities_c
    assert "CL_BlendoPlayEventSound(cent->current.event, number);" in entities_c
    assert "CL_BlendoBlasterGlow(" in entities_c
    assert "if (renderfx & RF_MIRRORMODEL)" in entities_c

    # Gravity Bone MZ2 silence & KMQuake2 MZ_* blaster variants
    for mz in (
        "KMQ2_MZ_BLUEBLASTER",
        "KMQ2_MZ_GREENHYPERBLASTER",
        "KMQ2_MZ_REDBLASTER",
        "KMQ2_MZ_REDHYPERBLASTER",
    ):
        assert mz in effects_c
    mz2_fn = effects_c.split("void CL_MuzzleFlash2(void)", 1)[1].split("void CL_TeleporterParticles", 1)[0]
    assert "if (Com_GameIsBlendo())\n            break;" in mz2_fn

    # Crosshair / +use prompt must not be hidden by Gravity Bone's RDF_BLOOM bit (16)
    assert "bool is_tfol =" in screen_c
    assert "(is_tfol && (ps->rdflags & (KMQ2_RDF_LETTERBOX | KMQ2_RDF_CAMERAEFFECT)))" in screen_c


def test_gravitybone_gl_and_vk_renderer_feature_parity() -> None:
    gl_main = (ROOT / "src/refresh/main.c").read_text(encoding="utf-8")
    gl_shader = (ROOT / "src/refresh/shader.c").read_text(encoding="utf-8")
    gl_mesh = (ROOT / "src/refresh/mesh.c").read_text(encoding="utf-8")
    gl_tess = (ROOT / "src/refresh/tess.c").read_text(encoding="utf-8")
    vk_ent = (ROOT / "src/rend_vk/vk_entity.c").read_text(encoding="utf-8")

    # OpenGL + Vulkan RF_MIRRORMODEL support
    assert "RF_MIRRORMODEL" in gl_main
    assert "RF_MIRRORMODEL" in gl_mesh
    assert "RF_MIRRORMODEL" in vk_ent

    # OpenGL + Vulkan zero-size sprite elision (sprites/point.sp2, freonparticle.sp2)
    assert "frame->width <= 0 || frame->height <= 0" in gl_main
    assert "sf->width <= 0 || sf->height <= 0" in vk_ent

    # OpenGL MD2 tcmod scroll & spherical envmap + Vulkan spherical envmap
    assert "GLSEXT_MESH_ENVMAP" in gl_shader
    assert "v_tc = a_tc + u_scroll;" in gl_shader
    assert "GLSEXT_MESH_ENVMAP" in gl_mesh
    assert "reflect(" in gl_shader
    assert "VectorMA(u, -2.0f * ndotu, n, refl);" in vk_ent

    # OpenGL + Vulkan textured/world-scaled/additive/decal particle parity
    assert "PART_FLAG_DECAL" in gl_tess
    assert "PART_FLAG_WORLD_SCALE" in gl_tess
    assert "PART_FLAG_ADDITIVE" in gl_tess
    assert "PART_FLAG_DECAL" in vk_ent
    assert "PART_FLAG_WORLD_SCALE" in vk_ent
    assert "PART_FLAG_ADDITIVE" in vk_ent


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
    # Additive sprites attenuate by fog transmittance in both GL and VK shaders
    # (instead of suppressing fog or adding fog in-scatter glow).
    gl_shader = (ROOT / "src/refresh/shader.c").read_text(encoding="utf-8")
    vk_ent_frag = (ROOT / "src/rend_vk/shaders/vk_entity.frag").read_text(encoding="utf-8")
    assert "diffuse.rgb *= 1.0 - fog;" in gl_shader
    assert "VOL_BLEND_SPEC == 2" in vk_ent_frag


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


def test_qw_profile_and_runtime_isolation() -> None:
    profile_cpp = (ROOT / "src/common/game_profile.cpp").read_text(encoding="utf-8")
    files_c = (ROOT / "src/common/files.c").read_text(encoding="utf-8")
    qw_common_c = (ROOT / "src/q1/qw_common.c").read_text(encoding="utf-8")
    q1_sv_main_c = (ROOT / "src/q1/q1_sv_main.c").read_text(encoding="utf-8")
    q1_cl_main_c = (ROOT / "src/q1/q1_cl_main.c").read_text(encoding="utf-8")
    assert "FNTECH2_PROFILE_QW" in profile_cpp
    assert "FNTECH2_MODULE_ABI_QUAKEC_QW" in profile_cpp
    assert "QW_BlockSequenceCRCByte" in qw_common_c
    assert "0x78,0xd2,0x94,0xe3" in qw_common_c
    assert "QW_SV_Frame" in q1_sv_main_c
    assert "QW_CL_Frame" in q1_cl_main_c
    assert "Com_GameIsQW()" in files_c


def test_hexenworld_profile_and_runtime_isolation() -> None:
    profile_cpp = (ROOT / "src/common/game_profile.cpp").read_text(encoding="utf-8")
    files_c = (ROOT / "src/common/files.c").read_text(encoding="utf-8")
    hw_common_c = (ROOT / "src/q1/hw_common.c").read_text(encoding="utf-8")
    q1_sv_main_c = (ROOT / "src/q1/q1_sv_main.c").read_text(encoding="utf-8")
    q1_cl_main_c = (ROOT / "src/q1/q1_cl_main.c").read_text(encoding="utf-8")
    assert "FNTECH2_PROFILE_HEXENWORLD" in profile_cpp
    assert "FNTECH2_MODULE_ABI_HEXENC_HW" in profile_cpp
    assert "HW_Huff_Encode" in hw_common_c
    assert "HW_Huff_Decode" in hw_common_c
    assert "HW_SV_Frame" in q1_sv_main_c
    assert "HW_CL_Frame" in q1_cl_main_c
    assert "Com_GameIsHexenWorld()" in files_c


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


def test_cross_profile_proxy_flag_isolation_and_mirrormodel_parity() -> None:
    kp_proxy = (ROOT / "src/server/kingpin_proxy/kingpin_proxy.c").read_text(encoding="utf-8")
    kp_client = (ROOT / "src/client/kingpin_client.c").read_text(encoding="utf-8")
    sin_proxy = (ROOT / "src/server/sin_proxy/sin_proxy.c").read_text(encoding="utf-8")
    h2_proxy = (ROOT / "src/server/heretic2_proxy/heretic2_proxy.c").read_text(encoding="utf-8")
    vk_ent = (ROOT / "src/rend_vk/vk_entity.c").read_text(encoding="utf-8")
    q1_cl = (ROOT / "src/q1/q1_cl_main.c").read_text(encoding="utf-8")

    # Kingpin SVF/RDF isolation and non-colliding renderfx mask
    assert "KP_SVF_ENGINE_MASK" in kp_proxy
    assert "KP_RDF_ENGINE_MASK" in kp_proxy
    assert "KP_RDF_ENGINE_MASK" in kp_client
    assert "RF_SHELL_DOUBLE" not in kp_client

    # SiN XFLIP -> RF_MIRRORMODEL and SiN/Heretic II rdflags isolation
    assert "if (sin_rf & SIN_RF_XFLIP)        out |= RF_MIRRORMODEL;" in sin_proxy
    assert "gps->rdflags & (RDF_UNDERWATER | RDF_NOWORLDMODEL)" in sin_proxy
    assert "gps->rdflags & (RDF_UNDERWATER | RDF_NOWORLDMODEL)" in h2_proxy

    # Vulkan shadow caster & MD5 RF_MIRRORMODEL winding parity
    assert "if (ent->flags & RF_MIRRORMODEL) {\n        sy = -sy;" in vk_ent
    assert "(ent->flags & (RF_OUTLINE | RF_MIRRORMODEL | RF_TRANS_ADDITIVE))" in vk_ent

    # Q1 effectinfo additive + decal particle integration
    assert "PART_FLAG_DECAL" in q1_cl
    assert "PART_FLAG_ADDITIVE" in q1_cl


def test_round3_q1_client_ui_save_protocol_guards() -> None:
    # #51: CSQC input event and console command dispatch
    keys_c = (ROOT / "src/client/keys.c").read_text(encoding="utf-8")
    input_c = (ROOT / "src/client/input.c").read_text(encoding="utf-8")
    gamepad_c = (ROOT / "src/client/gamepad.c").read_text(encoding="utf-8")
    ui_c = (ROOT / "src/client/ui/ui.c").read_text(encoding="utf-8")
    cmd_c = (ROOT / "src/common/cmd.c").read_text(encoding="utf-8")
    assert "Q1_CSQC_InputEvent(down ? Q1_IE_KEYDOWN : Q1_IE_KEYUP" in keys_c
    assert "Q1_CSQC_InputEvent(Q1_IE_MOUSEDELTA" in input_c
    assert "Q1_CSQC_InputEvent(Q1_IE_JOYAXIS" in gamepad_c
    assert "Q1_CSQC_InputEvent(Q1_IE_MOUSEABS" in ui_c
    assert "Q1_CSQC_ConsoleCommand(" in cmd_c

    # #52: Q1 view bobbing, viewmodel vertical bob, stair smoothing, bobskip, archived cvars
    q1_cl_h = (ROOT / "inc/q1/q1_client.h").read_text(encoding="utf-8")
    q1_cl_c = (ROOT / "src/q1/q1_cl_main.c").read_text(encoding="utf-8")
    assert "Q1_CalcViewBob(" in q1_cl_h
    assert "Q1_SmoothStairZ(" in q1_cl_h
    assert "vm->origin[2] += q1_cl.bob;" in q1_cl_c
    for cv in ("cl_bob", "cl_bobcycle", "cl_bobup"):
        line = [ln for ln in q1_cl_c.splitlines() if f'Cvar_Get("{cv}"' in ln][0]
        assert "CVAR_ARCHIVE" in line, f"{cv} missing CVAR_ARCHIVE"

    # #58: Q1RE MD5 mod precedence and frame-count mismatch fallback
    gl_models = (ROOT / "src/refresh/models.c").read_text(encoding="utf-8")
    vk_ent = (ROOT / "src/rend_vk/vk_entity.c").read_text(encoding="utf-8")
    assert ("FS_FileExistsEx(model->name, FS_PATH_GAME)" in gl_models or
            "FS_FileExistsEx(model_name_full, FS_PATH_GAME)" in gl_models)
    assert ("FS_FileExistsEx(model->name, FS_PATH_GAME)" in vk_ent or
            "FS_FileExistsEx(model_name_full, FS_PATH_GAME)" in vk_ent)
    assert "q1_md5 && q1_md5->integer >= 2" in gl_models
    assert "q1_md5 && q1_md5->integer >= 2" in vk_ent
    assert ("model->skeleton->num_frames < (uint32_t)model->numframes" in gl_models or
            "parsed->num_frames < (uint32_t)model->numframes" in gl_models)
    assert ("parsed.num_frames < base_mesh->num_frames" in vk_ent or
            "parsed_in->num_frames < base_mesh->num_frames" in vk_ent)

    # #59 & #60: Subdirectory maps and homedir+basedir Q1 mods browser
    q1_menu = (ROOT / "src/q1/q1_menu.c").read_text(encoding="utf-8")
    q1_sv = (ROOT / "src/q1/q1_sv_main.c").read_text(encoding="utf-8")
    q1_save = (ROOT / "src/q1/q1_save.c").read_text(encoding="utf-8")
    assert "FS_SEARCH_RECURSIVE" in q1_menu
    assert "FS_SEARCH_RECURSIVE" in q1_sv
    assert "Q1_SV_IsValidSaveMapName(" in q1_save
    assert 'Q1_Menu_ScanModsDirDepth(base, "", 0)' in q1_menu
    assert 'Q1_Menu_ScanModsDirDepth(hd->string, "", 0)' in q1_menu

    # #61, #62, #66: 4+ digit HUD, long centerprint/finale wrapping, scr_usekfont
    q1_sbar = (ROOT / "src/q1/q1_sbar.c").read_text(encoding="utf-8")
    q1_parse = (ROOT / "src/q1/q1_cl_parse.c").read_text(encoding="utf-8")
    assert "Q1_CENTERSTRING_SIZE" in q1_sbar
    assert "Q1_WrapTextLines(" in q1_sbar
    assert "Q1_CalcFinaleVerticalLayout(" in q1_sbar
    assert "Q1_Sbar_DrawIntermissionPair(" in q1_sbar
    assert "Q1_FormatScoreboardMapName(" in q1_sbar
    assert 'Cvar_Get("scr_usekfont"' in q1_cl_c
    assert "fonts/qconfont.kfont" in q1_sbar

    # #63, #64, #65: TE_BEAM progs/beam.mdl, RMQ protocol_flags validation, coop save preservation
    assert 'R_RegisterModel("progs/beam.mdl")' in q1_parse
    assert "Q1_ValidateRMQProtocolFlags(" in q1_parse
    assert 'Q1_SV_PeekSaveGlobalFloat(p, end, "coop", &saved_coop)' in q1_save


def test_round4_q1_renderer_asset_guards() -> None:
    # #53: OpenGL bmodel translucency, continuous r_wateralpha, and depth-sorted alpha faces
    gl_world = (ROOT / "src/refresh/world.c").read_text(encoding="utf-8")
    gl_tess = (ROOT / "src/refresh/tess.c").read_text(encoding="utf-8")
    assert "ent_translucent || (face->drawflags & SURF_TRANS_MASK)" in gl_world
    assert "GL_CompareAlphaFacesDesc" in gl_tess
    assert "RF_TRANS_ADDITIVE" in gl_tess

    # #54: Water-vis heuristic and un-watervised PVS bypass policy
    q1_bsp = (ROOT / "src/q1/q1_bsp.c").read_text(encoding="utf-8")
    vk_world = (ROOT / "src/rend_vk/vk_world.c").read_text(encoding="utf-8")
    q1_cl = (ROOT / "src/q1/q1_cl_main.c").read_text(encoding="utf-8")
    assert "Q1_BSP_DetectWaterVis(" in q1_bsp
    assert "Q1_BSP_ShouldBypassPVSForUnvisedWater(" in gl_world
    assert "Q1_BSP_ShouldBypassPVSForUnvisedWater(" in vk_world
    assert 'Cvar_Get("r_q1_unvised_water"' in q1_cl

    # #55: Flexible classic sky dimensions, external 24-bit skies, and .dds skybox faces
    gl_sky = (ROOT / "src/refresh/sky.c").read_text(encoding="utf-8")
    gl_surf = (ROOT / "src/refresh/surf.c").read_text(encoding="utf-8")
    assert '".tga", ".png", ".jpg", ".dds", ".pcx"' in gl_sky
    assert '".tga", ".png", ".jpg", ".dds", ".pcx"' in vk_world
    assert "Q1_BSP_PackSkySheetRGBA(" in gl_surf
    assert "Q1_BSP_PackSkyLayersRGBA(" in vk_world

    # #56: Q1 lightpoint skips back-facing and SURF_ALPHATEST grate surfaces
    assert "Q1_BSP_LightPoint(" in gl_world
    assert "Q1_BSP_LightPoint(" in vk_world
    assert "Q1_BSP_ShouldSkipLightPointFace(" in q1_bsp

    # #57 & #71: Generalized player color translation, multi-mesh MD5 subobj_skins, and MF_HOLEY
    q1_model_h = (ROOT / "inc/q1/q1_model.h").read_text(encoding="utf-8")
    gl_mesh = (ROOT / "src/refresh/mesh.c").read_text(encoding="utf-8")
    vk_ent = (ROOT / "src/rend_vk/vk_entity.c").read_text(encoding="utf-8")
    assert "#define Q1_MF_HOLEY         0x4000" in q1_model_h
    assert "Q1_CL_ApplyPlayerSkins(" in q1_cl
    assert "ent->subobj_skins[i]" in vk_ent
    assert "(Com_GameIsAnachronox() || Com_GameUsesQ1Runtime())" in gl_mesh
    assert "(Com_GameIsAnachronox() || Com_GameUsesQ1Runtime())" in vk_ent

    # #68, #69, #70: Explosion dlight nudge, gl_load24bit / r_override_textures, unnamed<N> miptex
    q1_parse = (ROOT / "src/q1/q1_cl_parse.c").read_text(encoding="utf-8")
    assert "Q1_CL_NudgeExplosionOrigin(" in q1_parse
    assert "Q1_CL_NudgeExplosionOrigin(" in q1_cl
    assert 'Cvar_Get("gl_load24bit"' in q1_cl
    assert "Q1_BSP_AllowExternalTextures(" in q1_bsp
    assert 'Q_snprintf(mt->name, sizeof(mt->name), "unnamed%d", i)' in q1_bsp


def test_gravitybone_waiter_and_briefcase_renderer_guards() -> None:
    gl_mesh = (ROOT / "src/refresh/mesh.c").read_text(encoding="utf-8")
    vk_ent = (ROOT / "src/rend_vk/vk_entity.c").read_text(encoding="utf-8")

    # Waiter / glassware: scripted blendfunc blend on opaque entities keeps depth writes ON
    # in both OpenGL and Vulkan, preventing two-sided character models from overdrawing inside-out.
    assert "else if (m_script && m_script->blend_alpha)" in gl_mesh
    assert "VK_ENTITY_BLEND_ALPHA_DEPTH_WRITE" in vk_ent
    assert "pipeline_alpha_depth_write" in vk_ent
    assert "blend_mode == VK_ENTITY_BLEND_ALPHA_DEPTH_WRITE" in vk_ent
    assert "const bool emit_backfaces = twosided && !alpha;" in vk_ent

    # Briefcase / wineglass / platter: Vulkan MD2 loader must not reject high-res
    # skins (> 640x480) such as suitcase/tris.md2 (512x1024), and neither renderer
    # may double-apply auto-loaded *_glow maps alongside scripted glow passes.
    assert "MD2_MAX_SKINHEIGHT" not in vk_ent
    assert "MD2_MAX_SKINWIDTH" not in vk_ent
    assert "GLuint glow_texnum = use_script_glow_pass ? 0 : skin->texnum2;" in gl_mesh
    assert "const bool has_glowmap = !shell && !script_glow_handle && VK_UI_HasGlowmap(skin);" in vk_ent


def test_crosshair_defaults_and_scaling_across_profiles() -> None:
    screen_c = (ROOT / "src/client/screen.c").read_text(encoding="utf-8")
    q1_cl_c = (ROOT / "src/q1/q1_cl_main.c").read_text(encoding="utf-8")
    sof_hud_c = (ROOT / "src/client/sof_hud.c").read_text(encoding="utf-8")
    menu_c = (ROOT / "src/client/ui/menu.c").read_text(encoding="utf-8")
    images_c = (ROOT / "src/refresh/images.c").read_text(encoding="utf-8")
    vk_ui_c = (ROOT / "src/rend_vk/vk_ui.c").read_text(encoding="utf-8")

    # Per-profile crosshair defaults are centrally enforced by game_cvar_profile.c:
    # q2re -> "3", q2-test/anachronox/ufoai -> "0", others -> "1"
    policy_c = (ROOT / "src/common/game_cvar_profile.c").read_text(encoding="utf-8")
    cvar_c = (ROOT / "src/common/cvar.c").read_text(encoding="utf-8")
    assert '"crosshair", PBIT(Q2RE)' in policy_c
    assert '"crosshair", PBIT(Q2_TEST) | PBIT(ANACHRONOX) | PBIT(UFOAI)' in policy_c
    assert 'scr_crosshair = Cvar_Get("crosshair", "1", CVAR_ARCHIVE);' in screen_c
    assert "Com_GameCvar_Resolve(" in cvar_c

    # Base normalization for Q2RE 64x64 / PB2 128x128 / Blendo 16x16 / Heretic II 32x32 + markers/indicators
    assert "static float SCR_CrosshairBaseScale(int w, int h)" in screen_c
    assert "static float SCR_HitMarkerBaseScale(int w, int h)" in screen_c
    assert "static float SCR_DamageDisplayBaseScale(int w, int h)" in screen_c
    assert 'R_RegisterImage(va("/sprites/fx/crosshair_%i.m8", idx)' in screen_c

    # Heretic II additive crosshair M8 alpha parity in both OpenGL and Vulkan
    assert "H2_ApplyAdditivePicAlpha(" in images_c
    assert "H2_ApplyAdditivePicAlpha(" in vk_ui_c

    # Q1/Q1RE/Hexen II crosshair honors ch_scale / color / offset / health tint
    assert 'Cvar_FindVar("ch_scale")' in q1_cl_c
    assert 'Cvar_FindVar("ch_health")' in q1_cl_c
    assert 'Cvar_FindVar("ch_alpha")' in q1_cl_c

    # SoF tactical hipfire crosshair honors crosshair / ch_scale / ch_alpha / offset
    assert 'Cvar_FindVar("crosshair")' in sof_hud_c
    assert 'Cvar_FindVar("ch_scale")' in sof_hud_c

    # Menu crosshair spinner filters strictly numeric ch<N> stems, sorts numerically, and clamps preview size
    assert "ImageSpinControl_ParseCrosshairId(" in menu_c
    assert "R_DrawStretchPic(" in menu_c

    # Non-Q2 profiles with incompatible stats[13] (Heretic II, SiN, Kingpin) must not test Q2RE LAYOUTS_HIDE_HUD
    assert "if (Com_GameIsKingpin()) {" in screen_c
    assert "!Com_GameIsHeretic2() && !Com_GameIsSiN()" in screen_c
    assert "Com_GameIsSiN() ? cl.frame.ps.stats[SIN_STAT_HEALTH] : cl.frame.ps.stats[STAT_HEALTH]" in screen_c


def test_round5_github_issue_source_contracts() -> None:
    # #72: Q1 chasecam BSP tracing and smoothing
    q1_cl_c = (ROOT / "src/q1/q1_cl_main.c").read_text(encoding="utf-8")
    assert "Q1_CL_UpdateChaseCam(" in q1_cl_c
    assert 'Cvar_Get("chase_smooth", "1", CVAR_ARCHIVE)' in q1_cl_c

    # #81 & #127: Q1 impulse FIFO queue and WinQuake cl_sidespeed/cl_run ratios
    input_c = (ROOT / "src/client/input.c").read_text(encoding="utf-8")
    policy_c = (ROOT / "src/common/game_cvar_profile.c").read_text(encoding="utf-8")
    assert "Q1_ImpulseQueue_Push(&q1_impulse_queue" in input_c
    assert "Q1_ImpulseQueue_Pop(&q1_impulse_queue)" in input_c
    assert "Q1_ImpulseQueue_Clear(&q1_impulse_queue)" in input_c
    assert '"cl_sidespeed", PMASK_Q1_RUNTIME' in policy_c
    assert '"350"' in policy_c
    assert 'cl_sidespeed = Cvar_Get("cl_sidespeed", "200", 0);' in input_c
    assert "Com_GameUsesQ1Runtime() ? 700.0f : 400.0f" in input_c

    # #96: scr_showloading plaque toggle and con_version Q1 conback.lmp overlap avoidance
    screen_c = (ROOT / "src/client/screen.c").read_text(encoding="utf-8")
    q1_sbar_c = (ROOT / "src/q1/q1_sbar.c").read_text(encoding="utf-8")
    console_c = (ROOT / "src/client/console.c").read_text(encoding="utf-8")
    assert 'Cvar_Get("scr_showloading", "1", CVAR_ARCHIVE)' in screen_c
    assert "if (scr_showloading && !scr_showloading->integer)" in screen_c
    assert 'Cvar_FindVar("scr_showloading")' in q1_sbar_c
    assert 'Cvar_Get("con_version", "1", CVAR_ARCHIVE)' in console_c
    assert "(ver_mode == 1 && (Com_GameIsQ1() || Com_GameIsQW() || Com_GameIsQ1RE() || Com_GameIsHexenWorld()))" in console_c

    # #111 & #127: Q1 latched current_skill, SaveSpawnparms context save/restore, restartless sv_cheats
    q1_sv_c = (ROOT / "src/q1/q1_sv_main.c").read_text(encoding="utf-8")
    q1_save_c = (ROOT / "src/q1/q1_save.c").read_text(encoding="utf-8")
    assert "q1_sv.current_skill_latched = true;" in q1_sv_c
    assert "q1_sv.current_skill_latched" in q1_save_c
    assert "q1_client_t *old_host_client = q1_host_client;" in q1_sv_c
    assert 'q1_sv_cheats        = Cvar_Get("sv_cheats", "0", 0);' in q1_sv_c
    assert "Q1_SV_CheatsAllowed()" in q1_sv_c

    # #119: Q2 first-person spectator sound origin fallback when entity omitted from Protocol 34 frame
    entities_c = (ROOT / "src/client/entities.c").read_text(encoding="utf-8")
    assert "ent->serverframe != cl.frame.number" in entities_c
    assert "cl.frame.ps.pmove.pm_type == PM_SPECTATOR" in entities_c

    # #120: Loading plaque recovery & SP level-transition PM_FREEZE void guard
    cin_c = (ROOT / "src/client/cin.c").read_text(encoding="utf-8")
    ui_c = (ROOT / "src/client/ui/ui.c").read_text(encoding="utf-8")
    predict_c = (ROOT / "src/client/predict.c").read_text(encoding="utf-8")
    assert "if (cls.state >= ca_connected) {" in cin_c
    assert "SCR_EndLoadingPlaque();" in ui_c
    assert "cls.state == ca_disconnected && !Cvar_VariableInteger(\"sv_running\")" in screen_c
    assert "cl.frame.ps.pmove.pm_type >= PM_DEAD" in predict_c
    assert "ps->pmove.pm_type == PM_FREEZE" in entities_c


def test_central_game_cvar_profile_policy_contracts() -> None:
    cvar_c = (ROOT / "src/common/cvar.c").read_text(encoding="utf-8")
    gpe_c = (ROOT / "src/common/game_profile_engine.c").read_text(encoding="utf-8")
    common_c = (ROOT / "src/common/common.c").read_text(encoding="utf-8")
    files_c = (ROOT / "src/common/files.c").read_text(encoding="utf-8")
    net_c = (ROOT / "src/common/net/net.c").read_text(encoding="utf-8")
    q1_net_c = (ROOT / "src/q1/q1_net.c").read_text(encoding="utf-8")
    q1_slist_c = (ROOT / "src/q1/q1_slist.c").read_text(encoding="utf-8")
    q1_menu_c = (ROOT / "src/q1/q1_menu.c").read_text(encoding="utf-8")
    q1_cl_c = (ROOT / "src/q1/q1_cl_main.c").read_text(encoding="utf-8")
    q1_sv_c = (ROOT / "src/q1/q1_sv_main.c").read_text(encoding="utf-8")
    tex_c = (ROOT / "src/refresh/texture.c").read_text(encoding="utf-8")
    vk_ui_c = (ROOT / "src/rend_vk/vk_ui.c").read_text(encoding="utf-8")
    cl_main_c = (ROOT / "src/client/main.c").read_text(encoding="utf-8")
    presets_c = (ROOT / "src/client/presets.c").read_text(encoding="utf-8")

    # Core cvar.c lifecycle hooks & diagnostic command
    for token in (
        "Com_GameCvar_Resolve(",
        "void Cvar_ApplyProfilePolicy(void)",
        "void Cvar_RegisterProfileEarlyCvars(void)",
        "void Cvar_SanitizeProfileDefaultCfg(void)",
        '{ "cvarprofile", Cvar_Profile_f }',
    ):
        assert token in cvar_c, f"cvar.c missing central cvar policy token: {token}"

    # Profile activation immediately re-bases pre-profile cvars (Con_Init, allow_download)
    assert gpe_c.index("Com_ActivateGameProfileId(") < gpe_c.index("Cvar_ApplyProfilePolicy();")

    # Pre-config early registration is driven by policy; SoF sanitization moved out of common.c
    assert "Cvar_RegisterProfileEarlyCvars();" in common_c
    assert 'Cvar_FindVar("vid_gamma")' not in common_c
    assert 'Cvar_FindVar("vid_fullscreen")' not in common_c

    # Post-default.cfg sanitization runs strictly AFTER retail default.cfg and BEFORE user cfg
    assert "Com_GameManagerConfigFile(Com_ActiveGameProfile(), COM_DEDICATED)" in files_c
    fs_init_block = files_c.split("if (init) {", 1)[1].split("if (*fs_game->string)", 1)[0]
    assert fs_init_block.index("Com_AddConfigFile(COM_DEFAULT_CFG, FS_PATH_BASE);") < \
        fs_init_block.index("Cvar_SanitizeProfileDefaultCfg();") < \
        fs_init_block.index("Com_AddConfigFile(cfg, FS_TYPE_REAL | FS_PATH_BASE);")

    # Single source of truth for default server ports across all net/Q1 call sites
    for label, text in (
        ("common.c", common_c),
        ("net.c", net_c),
        ("q1_net.c", q1_net_c),
        ("q1_slist.c", q1_slist_c),
        ("q1_menu.c", q1_menu_c),
    ):
        assert "Com_GameCvar_DefaultPort(" in text, f"{label} must delegate default port to Com_GameCvar_DefaultPort"

    # Synced alias cvars preserve true default_string rather than capturing modified user ->string
    assert 'Cvar_Get("r_texture_filter", gl_texturemode->default_string,' in tex_c
    assert 'vk_gl_texturemode_legacy->default_string,' in vk_ui_c
    assert 'Cvar_Get("r_gunfov", cl_gunfov->default_string, CVAR_NOARCHIVE)' in cl_main_c

    # Scoped Q1 cvars no longer leak onto unrelated profiles or duplicate console scr_conspeed
    assert 'Cvar_Get("scr_conspeed", "300"' not in q1_cl_c
    assert 'if (Com_GameIsQ1RE()) {\n        cvar_t *rem_audio = Cvar_Get("s_q1_remastered_audio"' in q1_cl_c
    assert 'if (!Com_GameIsHexen2Family()) {\n        q1_hipnotic     = Cvar_Get("q1_hipnotic"' in q1_sv_c

    # Presets delegate profile-specific overrides to game_cvar_profile
    assert "Com_GameCvar_DefaultForProfile(" in presets_c





