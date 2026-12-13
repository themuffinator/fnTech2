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
