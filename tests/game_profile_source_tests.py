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
    ):
        src = (ROOT / rel).read_text(encoding="utf-8")
        dir_fn = src.split("static void wrap_WriteDir(const vec3_t dir)", 1)[1].split("}", 1)[0]
        pos_fn = src.split("static void wrap_WritePosition(const vec3_t pos)", 1)[1].split("}", 1)[0]
        assert "if (dir)" in dir_fn and "VectorClear(op->v)" in dir_fn, str(rel)
        assert "if (pos)" in pos_fn and "VectorClear(op->v)" in pos_fn, str(rel)


def test_blendo_padlock_and_freon_temp_entities() -> None:
    tent_c = (ROOT / "src/client/tent.c").read_text(encoding="utf-8")
    effects_c = (ROOT / "src/client/effects.c").read_text(encoding="utf-8")
    assert "if (Com_GameIsBlendo() && te.type == TE_BLASTER2)" in tent_c
    assert "if (Com_GameIsBlendo() && te.type == TE_SPARKS)" in tent_c
    assert "CL_BlendoElectricSparks(te.pos1, te.dir);" in tent_c
    assert "void CL_BlendoSparkParticles(" in effects_c
    assert "void CL_BlendoElectricSparks(" in effects_c


def test_sof_profile_runtime_and_renderers_wired() -> None:
    sv_game = (ROOT / "src/server/game.c").read_text(encoding="utf-8")
    cgame = (ROOT / "src/client/cgame_classic.c").read_text(encoding="utf-8")
    gl_models = (ROOT / "src/refresh/models.c").read_text(encoding="utf-8")
    vk_entity = (ROOT / "src/rend_vk/vk_entity.c").read_text(encoding="utf-8")
    assert "GetSoFGameAPI(&import)" in sv_game
    assert "HUD_DrawSoF(hud_vrect, ps);" in cgame
    assert "SOF_GHB_MAGIC" in gl_models
    assert "SOF_GHB_MAGIC" in vk_entity
