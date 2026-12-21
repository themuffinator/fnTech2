/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

#include "shared/shared.h"
#if USE_CLIENT || USE_SERVER
#include "common/cvar.h"
#else
#define CVAR_CHEAT          BIT(5)
#define CVAR_PRIVATE        BIT(6)
#define CVAR_ROM            BIT(7)
#define CVAR_NOARCHIVE      BIT(12)
#define CVAR_NOARCHIVEMASK  (CVAR_NOSET | CVAR_CHEAT | CVAR_PRIVATE | CVAR_ROM | CVAR_NOARCHIVE)
#endif
#include "common/game_cvar_profile.h"
#include "common/game_profile.h"
#include "common/game_ui_spec.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures = 0;

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        g_failures++; \
    } \
} while (0)

#define CHECK_STREQ(actual, expected) do { \
    const char *_a = (actual); \
    const char *_e = (expected); \
    if (!_a || !_e || strcmp(_a, _e) != 0) { \
        fprintf(stderr, "FAIL %s:%d: got \"%s\", expected \"%s\"\n", \
                __FILE__, __LINE__, _a ? _a : "(null)", _e ? _e : "(null)"); \
        g_failures++; \
    } \
} while (0)

static void test_cross_table_invariants(void)
{
    CHECK(Com_GameProfileCount() == (size_t)(FNTECH2_PROFILE_COUNT - 1));
    CHECK(Com_GameCvar_PolicyRuleCount() > 0);
    CHECK(Com_GameCvar_ScopeSpecCount() > 0);
    CHECK(Com_GameCvar_SanitizeRuleCount() > 0);

    /* Port table must match game_ui_spec for INVALID and every registered profile. */
    for (int id = 0; id < FNTECH2_PROFILE_COUNT; id++) {
        const fntech2_game_ui_spec_t *spec = Com_GameUI_SpecById((fntech2_profile_id_t)id);
        CHECK(spec != NULL);
        CHECK(Com_GameCvar_DefaultPort((fntech2_profile_id_t)id) == spec->default_port);
    }

    /* Profile key + alias resolution, dialogue ducking, SP-only, and port policy parity. */
    for (int id = 1; id < FNTECH2_PROFILE_COUNT; id++) {
        fntech2_profile_id_t pid = (fntech2_profile_id_t)id;
        const fntech2_game_profile_t *prof = Com_GameProfileById(pid);
        CHECK(prof != NULL);
        CHECK(Com_GameCvar_ProfileIdForKey(prof->key) == pid);
        for (size_t a = 0; a < FNTECH2_MAX_PROFILE_ALIASES; a++) {
            if (prof->aliases[a]) {
                CHECK(Com_GameCvar_ProfileIdForKey(prof->aliases[a]) == pid);
            }
        }

        /* s_dialogueDucking matches profile->supports_dialogue_ducking */
        const char *duck = Com_GameCvar_DefaultForProfile(pid, false, "s_dialogueDucking", "0.0");
        CHECK_STREQ(duck, prof->supports_dialogue_ducking ? "0.35" : "0.0");

        /* net_port policy matches Com_GameCvar_DefaultPort */
        char expected_port[16];
        snprintf(expected_port, sizeof(expected_port), "%d", Com_GameCvar_DefaultPort(pid));
        CHECK_STREQ(Com_GameCvar_DefaultForProfile(pid, false, "net_port", "27910"), expected_port);

        /* SP-only profiles never default deathmatch=1 and always default maxclients=1 */
        if (prof->single_player_only) {
            CHECK_STREQ(Com_GameCvar_DefaultForProfile(pid, false, "deathmatch", "0"), "0");
            CHECK_STREQ(Com_GameCvar_DefaultForProfile(pid, true,  "deathmatch", "0"), "0");
            CHECK_STREQ(Com_GameCvar_DefaultForProfile(pid, false, "maxclients", "8"), "1");
            CHECK_STREQ(Com_GameCvar_DefaultForProfile(pid, true,  "maxclients", "8"), "1");
        }
    }

    /* Validate all rule metadata and ensure no ARCHIVE | NOARCHIVEMASK contradictions. */
    for (size_t i = 0; i < Com_GameCvar_PolicyRuleCount(); i++) {
        const fntech2_cvar_policy_rule_t *r = Com_GameCvar_PolicyRuleAt(i);
        CHECK(r != NULL);
        CHECK(r->name && r->name[0] != '\0');
        CHECK(r->profile_mask != 0);
        CHECK(r->rationale && r->rationale[0] != '\0');
        for (int id = 1; id < FNTECH2_PROFILE_COUNT; id++) {
            for (int ded = 0; ded <= 1; ded++) {
                fntech2_cvar_resolved_t res = Com_GameCvar_Resolve(
                    (fntech2_profile_id_t)id, ded != 0, r->name, "fallback", CVAR_ARCHIVE);
                if (res.flags & CVAR_NOARCHIVEMASK) {
                    CHECK((res.flags & CVAR_ARCHIVE) == 0);
                }
            }
        }
    }

    for (size_t i = 0; i < Com_GameCvar_ScopeSpecCount(); i++) {
        const fntech2_cvar_scope_spec_t *s = Com_GameCvar_ScopeSpecAt(i);
        CHECK(s != NULL);
        CHECK(s->name && s->name[0] != '\0');
        CHECK(s->profile_mask != 0);
        CHECK((s->early_register_mask & ~s->profile_mask) == 0);
        CHECK(s->default_value != NULL);
        CHECK(s->rationale && s->rationale[0] != '\0');
    }

    for (size_t i = 0; i < Com_GameCvar_SanitizeRuleCount(); i++) {
        const fntech2_cvar_sanitize_rule_t *sr = Com_GameCvar_SanitizeRuleAt(i);
        CHECK(sr != NULL);
        CHECK(sr->name && sr->name[0] != '\0');
        CHECK(sr->profile_mask != 0);
        CHECK(sr->safe_value != NULL);
        CHECK(sr->rationale && sr->rationale[0] != '\0');
    }
}

static void test_console_and_font_defaults(void)
{
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_HERETIC2, false, "con_font", "conchars"), "misc/conchars");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_HERETIC2, false, "con_background", "conback"), "misc/conback");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_HERETIC2, false, "scr_font", "conchars"), "misc/conchars");

    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_DAIKATANA, false, "con_font", "conchars"), "dkchars");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_DAIKATANA, false, "con_background", "conback"), "dkqcon");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_DAIKATANA, false, "scr_font", "conchars"), "dkchars");

    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_Q2, false, "con_font", "conchars"), "conchars");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_Q2RE, false, "con_background", "conback"), "conback");
}

static void test_server_and_network_defaults(void)
{
    /* Audited bug fix: classic Q2 / demo / test / KMQ2 / Blendo must default sv_fps=10 (not 40). */
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_Q2, false, "sv_fps", "10"), "10");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_Q2_DEMO, false, "sv_fps", "10"), "10");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_Q2_TEST, false, "sv_fps", "10"), "10");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_KMQ2, false, "sv_fps", "10"), "10");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_GRAVITYBONE, false, "sv_fps", "10"), "10");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_TFOL, false, "sv_fps", "10"), "10");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_Q2RE, false, "sv_fps", "10"), "40");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_SOF, false, "sv_fps", "10"), "20");

    /* Audited bug fix: QW/HW dedicated servers default allow_download=1 (vs Q2 ded 0). */
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_QW, true, "allow_download", "0"), "1");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_HEXENWORLD, true, "allow_download", "0"), "1");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_Q2, true, "allow_download", "0"), "0");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_Q2, false, "allow_download", "1"), "1");

    /* Audited bug fix: default ports match retail for all titles including SiN and SoF. */
    CHECK(Com_GameCvar_DefaultPort(FNTECH2_PROFILE_SIN) == 22450);
    CHECK(Com_GameCvar_DefaultPort(FNTECH2_PROFILE_SOF) == 28910);
    CHECK(Com_GameCvar_DefaultPort(FNTECH2_PROFILE_HERETIC2) == 28910);
    CHECK(Com_GameCvar_DefaultPort(FNTECH2_PROFILE_KINGPIN) == 31510);
    CHECK(Com_GameCvar_DefaultPort(FNTECH2_PROFILE_DAIKATANA) == 27992);
    CHECK(Com_GameCvar_DefaultPort(FNTECH2_PROFILE_Q1) == 26000);
    CHECK(Com_GameCvar_DefaultPort(FNTECH2_PROFILE_Q1RE) == 26000);
    CHECK(Com_GameCvar_DefaultPort(FNTECH2_PROFILE_HEXEN2) == 26900);
    CHECK(Com_GameCvar_DefaultPort(FNTECH2_PROFILE_HEXENWORLD) == 26950);
    CHECK(Com_GameCvar_DefaultPort(FNTECH2_PROFILE_QW) == 27500);
    CHECK(Com_GameCvar_DefaultPort(FNTECH2_PROFILE_Q2) == 27910);

    /* deathmatch & maxclients across SP, MP, NetQuake, QW/HW, Daikatana */
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_Q2, true, "deathmatch", "0"), "1");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_Q2, false, "deathmatch", "0"), "0");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_Q1, true, "deathmatch", "0"), "0");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_HEXEN2, true, "deathmatch", "0"), "0");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_QW, false, "deathmatch", "0"), "1");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_HEXENWORLD, false, "deathmatch", "0"), "1");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_DAIKATANA, false, "maxclients", "8"), "4");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_HEXENWORLD, false, "maxclients", "8"), "16");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_Q2, false, "maxclients", "8"), "8");

    /* QW / HW physics and protocol defaults */
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_Q1, false, "sv_friction", "4"), "4");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_QW, false, "sv_friction", "4"), "6");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_QW, false, "sv_aim", "0.93"), "2");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_QW, false, "sv_airaccelerate", "0"), "0.7");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_QW, false, "timeout", "90"), "65");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_QW, false, "sv_protocol", "0"), "28");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_HEXEN2, false, "hostname", "noname"), "fnTech2 Hexen II");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_QW, false, "hostname", "noname"), "fnTech2 QuakeWorld");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_HEXENWORLD, false, "hostname", "noname"), "fnTech2 HexenWorld");
}

static void test_player_userinfo_and_gameplay_defaults(void)
{
    /* Audited bug fix: QW/HW no longer inherit Q2 unnamed/male/grunt/25000. */
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_QW, false, "name", "unnamed"), "player");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_HEXENWORLD, false, "name", "unnamed"), "player");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_QW, false, "skin", "male/grunt"), "base");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_HEXENWORLD, false, "skin", "male/grunt"), "");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_QW, false, "rate", "25000"), "10000");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_HEXENWORLD, false, "rate", "25000"), "10000");

    /* NetQuake / Hexen II do not archive or broadcast Q2 skin userinfo. */
    fntech2_cvar_resolved_t q1_skin = Com_GameCvar_Resolve(
        FNTECH2_PROFILE_Q1, false, "skin", "male/grunt", CVAR_USERINFO | CVAR_ARCHIVE);
    CHECK_STREQ(q1_skin.default_value, "");
    CHECK((q1_skin.flags & (CVAR_USERINFO | CVAR_ARCHIVE)) == 0);

    /* Kingpin & Paintball 2 skins */
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_KINGPIN, false, "skin", "male/grunt"), "male_thug/001 001 001");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_PAINTBALL2, false, "skin", "male/grunt"), "male/pb2b");

    /* dogtag keeps USERINFO|ARCHIVE only on Q2RE */
    fntech2_cvar_resolved_t q2re_tag = Com_GameCvar_Resolve(
        FNTECH2_PROFILE_Q2RE, false, "dogtag", "default", CVAR_USERINFO | CVAR_ARCHIVE);
    CHECK((q2re_tag.flags & (CVAR_USERINFO | CVAR_ARCHIVE)) == (CVAR_USERINFO | CVAR_ARCHIVE));
    for (int id = 1; id < FNTECH2_PROFILE_COUNT; id++) {
        if (id == FNTECH2_PROFILE_Q2RE)
            continue;
        fntech2_cvar_resolved_t other_tag = Com_GameCvar_Resolve(
            (fntech2_profile_id_t)id, false, "dogtag", "default", CVAR_USERINFO | CVAR_ARCHIVE);
        CHECK((other_tag.flags & (CVAR_USERINFO | CVAR_ARCHIVE)) == 0);
    }

    /* Blendo, TFOL, Q1, QW, HW gameplay/HUD defaults */
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_GRAVITYBONE, false, "fov", "90"), "80");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_TFOL, false, "fov", "90"), "90");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_GRAVITYBONE, false, "cl_gunfov", "90"), "0");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_TFOL, false, "r_gunfov", "90"), "0");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_Q2, false, "cl_gunfov", "90"), "90");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_TFOL, false, "cl_forwardspeed", "200"), "150");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_TFOL, false, "cl_sidespeed", "200"), "150");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_Q1, false, "cl_sidespeed", "200"), "350");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_QW, false, "cl_maxfps", "62"), "77");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_HEXENWORLD, false, "cl_maxfps", "62"), "72");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_Q1, false, "hand", "0"), "2");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_Q2RE, false, "crosshair", "1"), "3");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_Q2_TEST, false, "crosshair", "1"), "0");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_ANACHRONOX, false, "crosshair", "1"), "0");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_UFOAI, false, "crosshair", "1"), "0");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_Q2, false, "crosshair", "1"), "1");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_GRAVITYBONE, false, "cl_menuBlur", "1"), "0");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_PAINTBALL2, false, "cl_hudstyle", "0"), "1");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_SIN, false, "cl_hudstyle", "0"), "1");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_Q2, false, "cl_hudstyle", "0"), "0");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_Q1RE, false, "scr_usekfont", "0"), "1");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_Q1, false, "scr_usekfont", "0"), "0");
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_Q1, false, "scr_centertime", "2.5"), "2");

    /* game cvar strips CVAR_LATCH on Q1 runtime only */
    fntech2_cvar_resolved_t q1_game = Com_GameCvar_Resolve(
        FNTECH2_PROFILE_Q1, false, "game", "", CVAR_LATCH | CVAR_SERVERINFO | CVAR_NOARCHIVE);
    CHECK((q1_game.flags & CVAR_LATCH) == 0);
    CHECK((q1_game.flags & CVAR_SERVERINFO) != 0);
    fntech2_cvar_resolved_t q2_game = Com_GameCvar_Resolve(
        FNTECH2_PROFILE_Q2, false, "game", "", CVAR_LATCH | CVAR_SERVERINFO | CVAR_NOARCHIVE);
    CHECK((q2_game.flags & CVAR_LATCH) != 0);
}

static void test_renderer_parity_and_scope_and_sanitize(void)
{
    /* All 5 Q1-runtime profiles use GL_NEAREST_MIPMAP_LINEAR for gl_texturemode & r_texture_filter. */
    const fntech2_profile_id_t q1_profiles[] = {
        FNTECH2_PROFILE_Q1, FNTECH2_PROFILE_Q1RE, FNTECH2_PROFILE_QW,
        FNTECH2_PROFILE_HEXEN2, FNTECH2_PROFILE_HEXENWORLD
    };
    for (size_t i = 0; i < q_countof(q1_profiles); i++) {
        CHECK_STREQ(Com_GameCvar_DefaultForProfile(q1_profiles[i], false, "gl_texturemode", "GL_LINEAR_MIPMAP_LINEAR"),
                    "GL_NEAREST_MIPMAP_LINEAR");
        CHECK_STREQ(Com_GameCvar_DefaultForProfile(q1_profiles[i], false, "r_texture_filter", "GL_LINEAR_MIPMAP_LINEAR"),
                    "GL_NEAREST_MIPMAP_LINEAR");
    }
    CHECK_STREQ(Com_GameCvar_DefaultForProfile(FNTECH2_PROFILE_Q2, false, "gl_texturemode", "GL_LINEAR_MIPMAP_LINEAR"),
                "GL_LINEAR_MIPMAP_LINEAR");

    /* Vulkan/OpenGL archive flag parity enforced even when caller passes flags=0. */
    const char *const parity_cvars[] = {
        "gl_dotshading", "gl_modulate_world", "r_fastsky", "gl_damageblend_frac"
    };
    for (size_t i = 0; i < q_countof(parity_cvars); i++) {
        fntech2_cvar_resolved_t r = Com_GameCvar_Resolve(
            FNTECH2_PROFILE_Q2RE, false, parity_cvars[i], "0", 0);
        CHECK(r.matched);
        CHECK((r.flags & CVAR_ARCHIVE) != 0);
    }
    fntech2_cvar_resolved_t gb_dot = Com_GameCvar_Resolve(
        FNTECH2_PROFILE_GRAVITYBONE, false, "gl_dotshading", "0", 0);
    CHECK_STREQ(gb_dot.default_value, "1");
    CHECK((gb_dot.flags & CVAR_ARCHIVE) != 0);

    /* Scope gating invariants */
    CHECK(Com_GameCvar_IsAllowedForProfile(FNTECH2_PROFILE_Q1RE, "s_q1_remastered_audio"));
    CHECK(!Com_GameCvar_IsAllowedForProfile(FNTECH2_PROFILE_Q1, "s_q1_remastered_audio"));
    CHECK(!Com_GameCvar_IsAllowedForProfile(FNTECH2_PROFILE_HEXEN2, "s_q1_remastered_audio"));
    CHECK(Com_GameCvar_IsAllowedForProfile(FNTECH2_PROFILE_Q1, "q1_hipnotic"));
    CHECK(Com_GameCvar_IsAllowedForProfile(FNTECH2_PROFILE_Q1RE, "q1_rogue"));
    CHECK(!Com_GameCvar_IsAllowedForProfile(FNTECH2_PROFILE_HEXEN2, "q1_hipnotic"));
    CHECK(!Com_GameCvar_IsAllowedForProfile(FNTECH2_PROFILE_HEXENWORLD, "q1_rogue"));
    CHECK(Com_GameCvar_IsAllowedForProfile(FNTECH2_PROFILE_HERETIC2, "cl_camera_viewmax"));
    CHECK(!Com_GameCvar_IsAllowedForProfile(FNTECH2_PROFILE_Q2, "cl_camera_viewmax"));
    CHECK(Com_GameCvar_IsAllowedForProfile(FNTECH2_PROFILE_Q2, "sensitivity"));
    CHECK(Com_GameCvar_IsAllowedForProfile(FNTECH2_PROFILE_Q2, "viewsize"));
    CHECK(Com_GameCvar_IsAllowedForProfile(FNTECH2_PROFILE_Q2RE, "dogtag"));
    CHECK(!Com_GameCvar_IsAllowedForProfile(FNTECH2_PROFILE_Q2, "dogtag"));

    /* Post-default.cfg sanitization rules (SoF vid_gamma & vid_fullscreen) */
    bool found_gamma = false, found_fs = false;
    for (size_t i = 0; i < Com_GameCvar_SanitizeRuleCount(); i++) {
        const fntech2_cvar_sanitize_rule_t *sr = Com_GameCvar_SanitizeRuleAt(i);
        if (strcmp(sr->name, "vid_gamma") == 0) {
            found_gamma = true;
            CHECK(Com_GameCvar_ShouldSanitize(sr, 0.0f, 0));
            CHECK(Com_GameCvar_ShouldSanitize(sr, 0.05f, 0));
            CHECK(!Com_GameCvar_ShouldSanitize(sr, 1.0f, 1));
            CHECK_STREQ(sr->safe_value, "1.0");
        } else if (strcmp(sr->name, "vid_fullscreen") == 0) {
            found_fs = true;
            CHECK(Com_GameCvar_ShouldSanitize(sr, 1.0f, 1));
            CHECK(!Com_GameCvar_ShouldSanitize(sr, 0.0f, 0));
            CHECK_STREQ(sr->safe_value, "0");
        }
    }
    CHECK(found_gamma);
    CHECK(found_fs);
}

int main(void)
{
    test_cross_table_invariants();
    test_console_and_font_defaults();
    test_server_and_network_defaults();
    test_player_userinfo_and_gameplay_defaults();
    test_renderer_parity_and_scope_and_sanitize();

    if (g_failures > 0) {
        fprintf(stderr, "game_cvar_profile_tests: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("game_cvar_profile_tests: all tests passed.\n");
    return 0;
}
