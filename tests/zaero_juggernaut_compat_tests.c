/*
Copyright (C) 2026 fnTech2 Contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program; if not, write to the Free Software Foundation, Inc.,
51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
*/

#include "shared/shared.h"
#include "shared/game.h"
#include "common/crc.h"
#include "common/q2_expansions.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void Com_LPrintf(print_type_t type, const char *fmt, ...)
{
    (void)type;
    (void)fmt;
}

void Com_Error(error_type_t code, const char *fmt, ...)
{
    (void)code;
    fprintf(stderr, "Com_Error: %s\n", fmt ? fmt : "");
    exit(1);
}

static int g_failures = 0;

#define CHECK(expr)                                                            \
    do {                                                                       \
        if (!(expr)) {                                                         \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr);    \
            g_failures++;                                                      \
        }                                                                      \
    } while (0)

static void test_mod_recognition_and_titles(void)
{
    CHECK(Q2Exp_IsZaeroMod("zaero"));
    CHECK(Q2Exp_IsZaeroMod("ZAERO"));
    CHECK(Q2Exp_IsZaeroMod("zaereo"));
    CHECK(!Q2Exp_IsZaeroMod("xatrix"));
    CHECK(!Q2Exp_IsZaeroMod(""));
    CHECK(!Q2Exp_IsZaeroMod(NULL));

    CHECK(Q2Exp_IsClassicZaeroMod("zaero"));
    CHECK(!Q2Exp_IsClassicZaeroMod("zaereo"));

    CHECK(Q2Exp_IsJuggernautMod("juggernaut"));
    CHECK(Q2Exp_IsJuggernautMod("jugfull"));
    CHECK(Q2Exp_IsJuggernautMod("JUGFULL"));
    CHECK(Q2Exp_IsJuggernautMod("jugg"));
    CHECK(Q2Exp_IsJuggernautMod("jug"));
    CHECK(Q2Exp_IsJuggernautMod("canopy"));
    CHECK(!Q2Exp_IsJuggernautMod("zaero"));
    CHECK(!Q2Exp_IsJuggernautMod("baseq2"));

    CHECK(!strcmp(Q2Exp_ModFriendlyTitle("zaero", false), "Zaero (zaero)"));
    CHECK(!strcmp(Q2Exp_ModFriendlyTitle("zaereo", false), "ZaeREo (zaereo)"));
    CHECK(!strcmp(Q2Exp_ModFriendlyTitle("juggernaut", false), "Juggernaut: The New Story (juggernaut)"));
    CHECK(!strcmp(Q2Exp_ModFriendlyTitle("jugfull", false), "Juggernaut: The New Story (jugfull)"));
    CHECK(!strcmp(Q2Exp_ModFriendlyTitle("canopy", false), "Juggernaut: The New Story (canopy)"));
    CHECK(!strcmp(Q2Exp_ModFriendlyTitle("rogue", false), "Ground Zero (rogue)"));
    CHECK(!strcmp(Q2Exp_ModFriendlyTitle("rogue", true), "Dissolution of Eternity (rogue)"));
    CHECK(!strcmp(Q2Exp_ModFriendlyTitle("custommod", false), "custommod"));
}

static void test_coop_victory_next_map(void)
{
    CHECK(Q2Exp_IsCoopEndScreenPic("victory.pcx"));
    CHECK(Q2Exp_IsCoopEndScreenPic("VICTORY.PCX"));
    CHECK(Q2Exp_IsCoopEndScreenPic("jugend.pcx"));
    CHECK(Q2Exp_IsCoopEndScreenPic("JUGEND.PCX"));
    CHECK(!Q2Exp_IsCoopEndScreenPic("help.pcx"));
    CHECK(!Q2Exp_IsCoopEndScreenPic(""));
    CHECK(!Q2Exp_IsCoopEndScreenPic(NULL));

    CHECK(!strcmp(Q2Exp_CoopVictoryNextMap("zaero", false), "zbase1"));
    CHECK(!strcmp(Q2Exp_CoopVictoryNextMap("zaereo", false), "zbase1"));
    CHECK(!strcmp(Q2Exp_CoopVictoryNextMap("jugfull", true), "jug1"));
    CHECK(!strcmp(Q2Exp_CoopVictoryNextMap("juggernaut", true), "jug1"));
    CHECK(!strcmp(Q2Exp_CoopVictoryNextMap("jugfull", false), "base1"));
    CHECK(!strcmp(Q2Exp_CoopVictoryNextMap("xatrix", false), "xswamp"));
    CHECK(!strcmp(Q2Exp_CoopVictoryNextMap("rogue", false), "rmine1"));
    CHECK(!strcmp(Q2Exp_CoopVictoryNextMap("", false), "base1"));
    CHECK(!strcmp(Q2Exp_CoopVictoryNextMap(NULL, false), "base1"));
}

static void test_sound_overflow_policy(void)
{
    // Auto (0): only classic Zaero sound table is resilient by default.
    CHECK(Q2Exp_ShouldAllowIndexOverflow(0, 0, true, true, "zaero"));
    CHECK(!Q2Exp_ShouldAllowIndexOverflow(0, 0, false, true, "zaero"));
    CHECK(!Q2Exp_ShouldAllowIndexOverflow(0, 0, true, false, "zaero"));
    CHECK(!Q2Exp_ShouldAllowIndexOverflow(0, 0, true, true, "baseq2"));
    CHECK(!Q2Exp_ShouldAllowIndexOverflow(0, 0, true, true, "xatrix"));
    CHECK(!Q2Exp_ShouldAllowIndexOverflow(0, 0, true, true, "jugfull"));
    CHECK(!Q2Exp_ShouldAllowIndexOverflow(0, 0, true, true, "zaereo"));

    // Explicit strict (-1) overrides auto for Zaero; GMF_ALLOW_INDEX_OVERFLOW still honors DLL flag.
    CHECK(!Q2Exp_ShouldAllowIndexOverflow(-1, 0, true, true, "zaero"));
    CHECK(Q2Exp_ShouldAllowIndexOverflow(-1, GMF_ALLOW_INDEX_OVERFLOW, false, true, "baseq2"));

    // Explicit permissive (1) allows overflow across all tables/mods.
    CHECK(Q2Exp_ShouldAllowIndexOverflow(1, 0, true, true, "baseq2"));
    CHECK(Q2Exp_ShouldAllowIndexOverflow(1, 0, false, true, "jugfull"));
}

static void test_cin_vfs_and_kmq2_module_checks(void)
{
    // .cin is safe across all profiles; .roq only for Blendo; modern containers blocked from VFS.
    CHECK(Q2Exp_CinAllowsVfs(".cin", false));
    CHECK(Q2Exp_CinAllowsVfs(".CIN", false));
    CHECK(Q2Exp_CinAllowsVfs(".cin", true));
    CHECK(Q2Exp_CinAllowsVfs(".roq", true));
    CHECK(!Q2Exp_CinAllowsVfs(".roq", false));
    CHECK(!Q2Exp_CinAllowsVfs(".mp4", false));
    CHECK(!Q2Exp_CinAllowsVfs(".mp4", true));
    CHECK(!Q2Exp_CinAllowsVfs(".mkv", false));
    CHECK(!Q2Exp_CinAllowsVfs(".ogv", false));
    CHECK(!Q2Exp_CinAllowsVfs("", false));
    CHECK(!Q2Exp_CinAllowsVfs(NULL, true));

    // KMQuake2 module ABI filenames must be detected honestly.
    CHECK(Q2Exp_IsKmq2ModuleFilename("kmq2gamex86.dll"));
    CHECK(Q2Exp_IsKmq2ModuleFilename("kmq2gamex64.dll"));
    CHECK(Q2Exp_IsKmq2ModuleFilename("zaero/KMQ2GAMEX86_64.SO"));
    CHECK(!Q2Exp_IsKmq2ModuleFilename("gamex86.dll"));
    CHECK(!Q2Exp_IsKmq2ModuleFilename("gamex64.dll"));
    CHECK(!Q2Exp_IsKmq2ModuleFilename("game_x64.dll"));
    CHECK(!Q2Exp_IsKmq2ModuleFilename(""));
    CHECK(!Q2Exp_IsKmq2ModuleFilename(NULL));
}

static void test_map_ordering_and_worldspawn_parsing(void)
{
    CHECK(Q2Exp_ZaeroMapSortKey("zbase1") == 0);
    CHECK(Q2Exp_ZaeroMapSortKey("zbase1") < Q2Exp_ZaeroMapSortKey("zbase2"));
    CHECK(Q2Exp_ZaeroMapSortKey("zbase2") < Q2Exp_ZaeroMapSortKey("zdef1"));
    CHECK(Q2Exp_ZaeroMapSortKey("zdef4") < Q2Exp_ZaeroMapSortKey("zwaste1"));
    CHECK(Q2Exp_ZaeroMapSortKey("zwaste3") < Q2Exp_ZaeroMapSortKey("ztomb1"));
    CHECK(Q2Exp_ZaeroMapSortKey("ztomb4") < Q2Exp_ZaeroMapSortKey("zboss"));
    CHECK(Q2Exp_ZaeroMapSortKey("zboss") < Q2Exp_ZaeroMapSortKey("zdm1"));
    CHECK(Q2Exp_ZaeroMapSortKey("zdm1") < Q2Exp_ZaeroMapSortKey("zdm6"));
    CHECK(Q2Exp_ZaeroMapSortKey("base1") < 0);

    CHECK(Q2Exp_JuggernautMapSortKey("base1") == 0);
    CHECK(Q2Exp_JuggernautMapSortKey("base1") < Q2Exp_JuggernautMapSortKey("jug2"));
    CHECK(Q2Exp_JuggernautMapSortKey("jug2") < Q2Exp_JuggernautMapSortKey("jug3"));
    CHECK(Q2Exp_JuggernautMapSortKey("jug9") < Q2Exp_JuggernautMapSortKey("jug13"));
    CHECK(Q2Exp_JuggernautMapSortKey("jug13") < Q2Exp_JuggernautMapSortKey("jug19"));
    CHECK(Q2Exp_JuggernautMapSortKey("jug19") < Q2Exp_JuggernautMapSortKey("jug21"));
    CHECK(Q2Exp_JuggernautMapSortKey("jug21") < Q2Exp_JuggernautMapSortKey("jdm1"));
    CHECK(Q2Exp_JuggernautMapSortKey("jdm1") < Q2Exp_JuggernautMapSortKey("jdm5"));
    CHECK(Q2Exp_JuggernautMapSortKey("q2dm1") < 0);

    CHECK(Q2Exp_IsJuggernautDmMap("jdm1"));
    CHECK(Q2Exp_IsJuggernautDmMap("JDM2"));
    CHECK(Q2Exp_IsJuggernautDmMap("jugdm1"));
    CHECK(!Q2Exp_IsJuggernautDmMap("jug13"));
    CHECK(!Q2Exp_IsJuggernautDmMap("base1"));

    char title[64];
    const char *ws_valid =
        "// Yamagi mapfix comment\n"
        "{\n"
        "\"sky\" \"env4_\"\n"
        "\"message\" \"THE CIVIC\nCENTER  \"\n"
        "\"classname\" \"worldspawn\"\n"
        "}\n";
    CHECK(Q2Exp_ParseWorldspawnMessage(ws_valid, strlen(ws_valid), title, sizeof(title)));
    CHECK(!strcmp(title, "THE CIVIC CENTER"));

    const char *ws_other = "{\"classname\" \"info_player_start\" \"message\" \"Ignore\"}";
    CHECK(!Q2Exp_ParseWorldspawnMessage(ws_other, strlen(ws_other), title, sizeof(title)));

    const char *ws_nomsg = "{\"classname\" \"worldspawn\"}";
    CHECK(!Q2Exp_ParseWorldspawnMessage(ws_nomsg, strlen(ws_nomsg), title, sizeof(title)));
}

static void test_ent_crc_and_validation(void)
{
    // Verify Yamagi/Q2PRO CRC-16 excludes the final byte of the entity lump.
    const char lump[] = "{\n\"classname\" \"worldspawn\"\n}\n";
    uint16_t crc = Q2Exp_EntityStringCrc16(lump, sizeof(lump)); // includes trailing NUL
    uint16_t expected = CRC_Block((const byte *)lump, sizeof(lump) - 1);
    CHECK(crc == expected);
    CHECK(Q2Exp_EntityStringCrc16(NULL, 10) == 0);
    CHECK(Q2Exp_EntityStringCrc16(lump, 0) == 0);

    char err[160];

    // Valid Yamagi-format .ent file with comments, inline brush submodels, and external md2.
    const char *valid_ent =
        "// FIXED ENTITY STRING\n"
        "// Comment with 'quotes' and braces { }\n"
        "{\n"
        "\"classname\" \"worldspawn\"\n"
        "\"message\" \"THE CIVIC CENTER\"\n"
        "\"sky\" \"env4_\"\n"
        "\"sounds\" \"5\"\n"
        "}\n"
        "{\n"
        "\"classname\" \"func_door\"\n"
        "\"model\" \"*1\"\n"
        "}\n"
        "{\n"
        "\"classname\" \"func_button\"\n"
        "\"model\" \"*46\"\n"
        "}\n"
        "{\n"
        "\"classname\" \"misc_banner\"\n"
        "\"model\" \"models/objects/banner/tris.md2\"\n"
        "}\n";
    CHECK(Q2Exp_ValidateExternalEntityString(valid_ent, strlen(valid_ent), 47, err, sizeof(err)));
    // Tolerate a single trailing NUL byte (as when sizeof() is passed)
    CHECK(Q2Exp_ValidateExternalEntityString(valid_ent, strlen(valid_ent) + 1, 47, err, sizeof(err)));

    // Out-of-range inline submodel (*46 when BSP only has 46 models: valid are *1..*45)
    CHECK(!Q2Exp_ValidateExternalEntityString(valid_ent, strlen(valid_ent), 46, err, sizeof(err)));
    CHECK(strstr(err, "*46") != NULL);

    // Invalid inline submodel *0, *, *abc
    const char *bad_zero = "{\"classname\" \"func_door\" \"model\" \"*0\"}";
    CHECK(!Q2Exp_ValidateExternalEntityString(bad_zero, strlen(bad_zero), 10, err, sizeof(err)));

    const char *bad_star = "{\"classname\" \"func_door\" \"model\" \"*\"}";
    CHECK(!Q2Exp_ValidateExternalEntityString(bad_star, strlen(bad_star), 10, err, sizeof(err)));

    const char *bad_alpha = "{\"classname\" \"func_door\" \"model\" \"*1a\"}";
    CHECK(!Q2Exp_ValidateExternalEntityString(bad_alpha, strlen(bad_alpha), 10, err, sizeof(err)));

    // Structural errors: empty, comments-only, embedded NUL, unbalanced braces, unclosed quote, missing value
    CHECK(!Q2Exp_ValidateExternalEntityString(NULL, 0, 10, err, sizeof(err)));
    CHECK(!Q2Exp_ValidateExternalEntityString("{", 1, 10, err, sizeof(err)));
    CHECK(!Q2Exp_ValidateExternalEntityString("// only comments\n", 17, 10, err, sizeof(err)));
    CHECK(!Q2Exp_ValidateExternalEntityString(valid_ent, Q2EXP_MAX_ENTSTRING_OVERRIDE_LEN + 1u, 47, err, sizeof(err)));

    const char embedded_nul[] = "{\"classname\"\0\"worldspawn\"}";
    CHECK(!Q2Exp_ValidateExternalEntityString(embedded_nul, sizeof(embedded_nul) - 1, 10, err, sizeof(err)));

    const char *unclosed_brace = "{\"classname\" \"worldspawn\"";
    CHECK(!Q2Exp_ValidateExternalEntityString(unclosed_brace, strlen(unclosed_brace), 10, err, sizeof(err)));

    const char *stray_rbrace = "}{\"classname\" \"worldspawn\"}";
    CHECK(!Q2Exp_ValidateExternalEntityString(stray_rbrace, strlen(stray_rbrace), 10, err, sizeof(err)));

    const char *nested_lbrace = "{{\"classname\" \"worldspawn\"}}";
    CHECK(!Q2Exp_ValidateExternalEntityString(nested_lbrace, strlen(nested_lbrace), 10, err, sizeof(err)));

    const char *unclosed_quote = "{\"classname\" \"worldspawn}";
    CHECK(!Q2Exp_ValidateExternalEntityString(unclosed_quote, strlen(unclosed_quote), 10, err, sizeof(err)));

    const char *missing_value = "{\"classname\"}";
    CHECK(!Q2Exp_ValidateExternalEntityString(missing_value, strlen(missing_value), 10, err, sizeof(err)));
}

int main(void)
{
    test_mod_recognition_and_titles();
    test_coop_victory_next_map();
    test_sound_overflow_policy();
    test_cin_vfs_and_kmq2_module_checks();
    test_map_ordering_and_worldspawn_parsing();
    test_ent_crc_and_validation();

    if (g_failures) {
        fprintf(stderr, "zaero_juggernaut_compat_tests: %d failure(s)\n", g_failures);
        return 1;
    }

    printf("zaero_juggernaut_compat_tests: PASS (Zaero/Juggernaut mods, titles, overflow policy, VFS .cin, KMQuake2 ABI guard, map ordering, .ent CRC & validation)\n");
    return 0;
}
