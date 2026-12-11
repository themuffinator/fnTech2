from __future__ import annotations

from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def _read(rel: str) -> str:
    return (ROOT / rel).read_text(encoding="utf-8")


def test_classic_profile_avoids_rerelease_probe_call() -> None:
    game_c = _read("src/server/game.c")
    assert "Com_ActiveGameProfile();" in game_c
    assert "FNTECH2_MODULE_ABI_RERELEASE" in game_c
    assert "GetGame3Proxy(&import, entry, entry_ex, &classic_apiversion)" in game_c


def test_deferred_library_unload_past_longjmp() -> None:
    common_c = _read("src/common/common.c")
    game_c = _read("src/server/game.c")
    cgame_c = _read("src/client/cgame.c")
    assert "void Com_FreeLibraryDeferred(void *handle)" in common_c
    assert "Com_FlushDeferredLibraries();" in common_c
    assert "Com_FreeLibraryDeferred(game_library);" in game_c
    assert "Com_FreeLibraryDeferred(cgame_library);" in cgame_c


def test_build_docs_include_recurse_submodules() -> None:
    build_md = _read("BUILD.md")
    readme_in = _read("docs/templates/README.md.in")
    readme = _read("README.md")
    assert "git clone --recurse-submodules https://github.com/themuffinator/fnTech2.git" in build_md
    assert "git clone --recurse-submodules https://github.com/themuffinator/fnTech2.git" in readme_in
    assert "git clone --recurse-submodules https://github.com/themuffinator/fnTech2.git" in readme


def test_endgame_buffer_size_and_guard() -> None:
    commands_c = _read("src/server/commands.c")
    assert "if (arg_len >= 10" in commands_c
    assert "Q_strnlcpy(ach_id, arg + 6, arg_len - 10, sizeof(ach_id));" in commands_c
    assert "sizeof(arg_len)" not in commands_c


def test_bobskip_cvar_and_menu_wired() -> None:
    main_c = _read("src/client/main.c")
    entities_c = _read("src/client/entities.c")
    tent_c = _read("src/client/tent.c")
    menu = _read("src/client/ui/q2pro.menu")
    assert 'Cvar_Get("bobskip", "0", CVAR_USERINFO | CVAR_ARCHIVE)' in main_c
    assert "info_bobskip" in entities_c
    assert "info_bobskip" in tent_c
    assert 'toggle "disable view bob" bobskip' in menu


def test_rdf_no_weapon_lerp_and_teleport_bit_separation() -> None:
    shared_h = _read("inc/shared/shared.h")
    entities_c = _read("src/client/entities.c")
    assert "#define RDF_NO_WEAPON_LERP" in shared_h
    assert "cl.game_api != Q2PROTO_GAME_RERELEASE" in entities_c
    assert "RDF_NO_WEAPON_LERP" in entities_c


def test_print_no_notify_preserved_and_handled() -> None:
    game_c = _read("src/server/game.c")
    parse_c = _read("src/client/parse.c")
    assert "level &= ~PRINT_NO_NOTIFY; // TODO implement" not in game_c
    assert "bool supports_no_notify" in game_c
    assert "bool no_notify = (level & PRINT_NO_NOTIFY) != 0;" in parse_c


def test_local_sound_supports_origin_entity_and_bounds() -> None:
    game_c = _read("src/server/game.c")
    assert "edict_t *sound_ent = entity ? entity : target;" in game_c
    assert "VectorCopy(origin, snd.pos);" in game_c


def test_reverb_caching_and_per_map_environments() -> None:
    al_c = _read("src/client/sound/al.c")
    assert "AL_EnsureDefaultReverbEnvironments" in al_c
    assert "%s/%s.environments" in al_c


def test_save_info_has_no_sv_parse_map_cmd_side_effects() -> None:
    save_c = _read("src/server/save.c")
    assert "SV_ExtractSaveMapName" in save_c
    fn_start = save_c.index("SV_GetFriendlyMapDBTitle")
    fn_end = save_c.index("char *SV_GetSaveInfo")
    assert "SV_ParseMapCmd" not in save_c[fn_start:fn_end]


def test_hud_multiline_strings_and_kfont_line_height() -> None:
    cgame_classic = _read("src/client/cgame_classic.c")
    screen_c = _read("src/client/screen.c")
    assert "CG_DrawStringMulti(x, y, 0, MAX_STRING_CHARS, string, ui_color)" in cgame_classic
    assert "CG_DrawStringMulti(x, y, UI_RIGHT, MAX_STRING_CHARS, string, ui_color)" in cgame_classic
    assert "kfont->line_height ? kfont->line_height : CONCHAR_HEIGHT" in screen_c


def test_2d_ortho_avoids_q_rint_rounding() -> None:
    draw_c = _read("src/refresh/draw.c")
    fn_start = draw_c.index("void GL_R_SetScale")
    fn_end = draw_c.index("void GL_R_DrawStretchPic")
    body = draw_c[fn_start:fn_end]
    assert "Q_rint" not in body
    assert "r_config.width * scale" in body


def test_rf_stair_step_resets_and_filters_small_steps() -> None:
    entities_c = _read("src/client/entities.c")
    assert "abs_step > 1.0f && abs_step <= MAX_STEP_CHANGE" in entities_c
    assert "ent->prev.origin[2] = origin[2];" in entities_c


def test_classic_mapdb_fallback_and_restart_level_and_instanced() -> None:
    mapdb_c = _read("src/common/mapdb.c")
    save_c = _read("src/server/save.c")
    sv_entities_c = _read("src/server/entities.c")
    assert "MapDB_PopulateClassicFallback" in mapdb_c
    assert '{ "restart_level", SV_RestartLevel_f }' in save_c
    assert "SAVE_RESTART" in save_c
    assert "ent->svflags & SVF_INSTANCED" in sv_entities_c
    assert "Entity_IsVisibleToPlayer" in sv_entities_c


def test_basedir_precedence_portable_mode_and_ogg_loop_count() -> None:
    files_c = _read("src/common/files.c")
    images_c = _read("src/refresh/images.c")
    ogg_c = _read("src/client/sound/ogg.c")
    assert "fs_dir_has_profile_data" in files_c
    assert 'Cvar_Get("fs_portable", "0", CVAR_NOSET)' in files_c
    assert "portable.txt" in files_c
    assert "Active profile: %s | basedir:" in images_c
    assert 'Cvar_Get("ogg_loop_count", "0", CVAR_ARCHIVE)' in ogg_c
    assert 'Cvar_Get("ogg_ambient_track", "", CVAR_ARCHIVE)' in ogg_c
