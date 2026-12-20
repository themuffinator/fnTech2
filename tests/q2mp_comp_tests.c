/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.
*/

#include "common/comp_policy.h"
#include "client/comp_mp.h"
#include "client/mumble_link.h"
#include "server/antilag.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures = 0;

#define EXPECT_TRUE(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, #cond); \
        g_failures++; \
    } \
} while (0)

#define EXPECT_EQ_INT(a, b) do { \
    long long _a = (long long)(a), _b = (long long)(b); \
    if (_a != _b) { \
        fprintf(stderr, "FAIL [%s:%d]: %s (%lld) != %s (%lld)\n", \
                __FILE__, __LINE__, #a, _a, #b, _b); \
        g_failures++; \
    } \
} while (0)

#define EXPECT_NEAR(a, b, eps) do { \
    double _a = (double)(a), _b = (double)(b); \
    if (fabs(_a - _b) > (double)(eps)) { \
        fprintf(stderr, "FAIL [%s:%d]: %s (%.4f) != %s (%.4f)\n", \
                __FILE__, __LINE__, #a, _a, #b, _b); \
        g_failures++; \
    } \
} while (0)

static void test_comp_policy(void)
{
    /* Q2MP-02: Ruleset parsing, wire formatting, and spectator/SP exemption */
    EXPECT_EQ_INT(CompPolicy_ParseRulesetName("open"), COMP_RULESET_OPEN);
    EXPECT_EQ_INT(CompPolicy_ParseRulesetName("standard"), COMP_RULESET_STANDARD);
    EXPECT_EQ_INT(CompPolicy_ParseRulesetName("strict"), COMP_RULESET_STRICT);
    EXPECT_EQ_INT(CompPolicy_ParseRulesetName("custom"), COMP_RULESET_CUSTOM);
    EXPECT_EQ_INT(CompPolicy_ParseRulesetName("unknown_bogus"), COMP_RULESET_OPEN);

    char rule[64];
    /* Open ruleset must produce empty server rule string for byte-identical vanilla connect */
    EXPECT_TRUE(CompPolicy_FormatServerRule(COMP_RULESET_OPEN, COMP_ALLOW_ALL, rule, sizeof(rule)));
    EXPECT_TRUE(rule[0] == '\0');

    EXPECT_TRUE(CompPolicy_FormatServerRule(COMP_RULESET_STANDARD, 0, rule, sizeof(rule)));
    EXPECT_TRUE(strncmp(rule, "standard:", 9) == 0);

    comp_policy_state_t st;
    EXPECT_TRUE(CompPolicy_ParseServerRule("standard", &st));
    EXPECT_TRUE(st.enforced);
    EXPECT_EQ_INT(st.ruleset, COMP_RULESET_STANDARD);
    /* Standard blocks enemy outline, team x-ray & drawflat for live MP players, allows brightskins & forced skins */
    EXPECT_TRUE(!CompPolicy_FlagAllowed(&st, COMP_ALLOW_ENEMY_OUTLINE, true));
    EXPECT_TRUE(!CompPolicy_FlagAllowed(&st, COMP_ALLOW_TEAM_XRAY, true));
    EXPECT_TRUE(!CompPolicy_FlagAllowed(&st, COMP_ALLOW_DRAWFLAT, true));
    EXPECT_TRUE(CompPolicy_FlagAllowed(&st, COMP_ALLOW_BRIGHTSKINS, true));
    EXPECT_TRUE(CompPolicy_FlagAllowed(&st, COMP_ALLOW_FORCED_SKINS, true));
    /* Spectators / demo playback remain unrestricted */
    EXPECT_TRUE(CompPolicy_FlagAllowed(&st, COMP_ALLOW_ENEMY_OUTLINE, false));
    EXPECT_TRUE(CompPolicy_FlagAllowed(&st, COMP_ALLOW_TEAM_XRAY, false));
    EXPECT_TRUE(CompPolicy_FlagAllowed(&st, COMP_ALLOW_DRAWFLAT, false));

    EXPECT_TRUE(CompPolicy_ParseServerRule("strict", &st));
    EXPECT_TRUE(!CompPolicy_FlagAllowed(&st, COMP_ALLOW_BRIGHTSKINS, true));
    EXPECT_TRUE(!CompPolicy_FlagAllowed(&st, COMP_ALLOW_DRAWFLAT, true));
    EXPECT_TRUE(CompPolicy_FlagAllowed(&st, COMP_ALLOW_FORCED_SKINS, true));
    EXPECT_TRUE(CompPolicy_FlagAllowed(&st, COMP_ALLOW_LATE_LOOK, true));

    EXPECT_TRUE(CompPolicy_FormatServerRule(COMP_RULESET_CUSTOM, COMP_ALLOW_BRIGHTSKINS | COMP_ALLOW_DRAWFLAT, rule, sizeof(rule)));
    EXPECT_TRUE(CompPolicy_ParseServerRule(rule, &st));
    EXPECT_EQ_INT(st.ruleset, COMP_RULESET_CUSTOM);
    EXPECT_TRUE(CompPolicy_FlagAllowed(&st, COMP_ALLOW_BRIGHTSKINS, true));
    EXPECT_TRUE(CompPolicy_FlagAllowed(&st, COMP_ALLOW_DRAWFLAT, true));
    EXPECT_TRUE(!CompPolicy_FlagAllowed(&st, COMP_ALLOW_FORCED_SKINS, true));

    /* Malformed custom rule fails cleanly */
    EXPECT_TRUE(!CompPolicy_ParseServerRule("custom:nothex", &st));

    /* Client state persists across map changes until reset */
    CompPolicy_ClientReset();
    EXPECT_TRUE(CompPolicy_ClientAllows(COMP_ALLOW_ENEMY_OUTLINE, true));
    CompPolicy_ClientSetFromServerRule("strict");
    EXPECT_TRUE(!CompPolicy_ClientAllows(COMP_ALLOW_DRAWFLAT, true));
    CompPolicy_ClientReset();
    EXPECT_TRUE(CompPolicy_ClientAllows(COMP_ALLOW_DRAWFLAT, true));
}

static void test_visibility_and_tdm(void)
{
    /* Q2MP-03: Skin-based CTF + model-based TDM classification */
    EXPECT_EQ_INT(CompMP_ClassifyClassicTeam("male", "ctf_r", false), 1);
    EXPECT_EQ_INT(CompMP_ClassifyClassicTeam("female", "ctf_b", false), 2);
    EXPECT_EQ_INT(CompMP_ClassifyClassicTeam("male", "grunt", false), 0);
    EXPECT_EQ_INT(CompMP_ClassifyClassicTeam("male", "grunt", true), 1);
    EXPECT_EQ_INT(CompMP_ClassifyClassicTeam("female", "athena", true), 2);
    EXPECT_EQ_INT(CompMP_ClassifyClassicTeam("cyborg", "oni911", true), 3);

    EXPECT_TRUE(CompMP_IsClassicTeammate("male", "viper", "male", "grunt", true));
    EXPECT_TRUE(!CompMP_IsClassicTeammate("female", "athena", "male", "grunt", true));

    comp_forced_skin_t fs;
    EXPECT_TRUE(CompMP_ResolveForcedModelSkin(false, true, "male", "grunt", "female", "athena", &fs));
    EXPECT_TRUE(fs.forced);
    EXPECT_TRUE(strcmp(fs.model, "male") == 0);
    EXPECT_TRUE(strcmp(fs.skin, "grunt") == 0);

    EXPECT_TRUE(CompMP_ResolveForcedModelSkin(true, true, "male", "grunt", "female", "athena", &fs));
    EXPECT_TRUE(strcmp(fs.model, "female") == 0);
    EXPECT_TRUE(strcmp(fs.skin, "athena") == 0);

    /* Policy refusal blocks forced skins */
    EXPECT_TRUE(!CompMP_ResolveForcedModelSkin(false, false, "male", "grunt", "female", "athena", &fs));

    float rgb[3] = { 0 };
    EXPECT_TRUE(CompMP_ParseColorRGB("#00ff44", rgb));
    EXPECT_NEAR(rgb[0], 0.0f, 0.01f);
    EXPECT_NEAR(rgb[1], 1.0f, 0.01f);
    EXPECT_TRUE(CompMP_ParseColorRGB("0.2 0.6 1.0", rgb));
    EXPECT_NEAR(rgb[0], 0.2f, 0.01f);
    EXPECT_NEAR(rgb[2], 1.0f, 0.01f);
    EXPECT_TRUE(CompMP_ParseColorRGB("green", rgb));
    EXPECT_TRUE(rgb[1] > 0.8f);
}

static void test_strafe_hitsound_zoom_weapcfg(void)
{
    /* Q2MP-04: Strafe / CGaz math */
    comp_strafe_hud_t st;
    memset(&st, 0, sizeof(st));
    float vel[3] = { 300.0f, 0.0f, 0.0f };
    /* Grounded stride followed by jump captures takeoff pre-speed */
    CompMP_ComputeStrafeHud(vel, 0.0f, 400.0f, 0.0f, true, 300.0f, 10.0f, 0.008f, &st);
    EXPECT_NEAR(st.speed_xy, 300.0f, 0.5f);

    /* Jump into air with diagonal strafe */
    float air_vel[3] = { 420.0f, 0.0f, 150.0f };
    CompMP_ComputeStrafeHud(air_vel, 35.0f, 400.0f, 400.0f, false, 300.0f, 10.0f, 0.008f, &st);
    EXPECT_NEAR(st.speed_xy, 420.0f, 0.5f);
    EXPECT_NEAR(st.pre_speed_xy, 420.0f, 0.5f);
    EXPECT_TRUE(st.opt_angle_deg > 10.0f && st.opt_angle_deg < 85.0f);
    EXPECT_TRUE(st.peak_speed_xy >= 420.0f);

    /* Damage-scaled hitsound pitch: heavy hits lower pitch than chip hits */
    float p_chip = CompMP_ComputeHitsoundPitch(8, 0.65f, 1.35f);
    float p_rail = CompMP_ComputeHitsoundPitch(100, 0.65f, 1.35f);
    EXPECT_TRUE(p_chip > p_rail);
    EXPECT_TRUE(p_rail >= 0.64f && p_chip <= 1.36f);

    /* Procedural PCM synthesis produces non-zero audio for both hit and kill chimes */
    int16_t pcm[2048];
    size_t n_hit = CompMP_SynthesizeTonePCM(0, 22050, pcm, 2048);
    EXPECT_TRUE(n_hit > 100);
    int peak = 0;
    for (size_t i = 0; i < n_hit; i++) {
        int a = pcm[i] < 0 ? -pcm[i] : pcm[i];
        if (a > peak) peak = a;
    }
    EXPECT_TRUE(peak > 1000);

    size_t n_kill = CompMP_SynthesizeTonePCM(1, 22050, pcm, 2048);
    EXPECT_TRUE(n_kill > n_hit);

    /* Per-weapon config overrides */
    comp_weapon_cfg_table_t wtbl;
    CompMP_WeaponCfgInit(&wtbl);
    EXPECT_TRUE(CompMP_WeaponCfgSet(&wtbl, "rg", "fov", "95"));
    EXPECT_TRUE(CompMP_WeaponCfgSet(&wtbl, "railgun", "sens", "0.75"));
    EXPECT_TRUE(CompMP_WeaponCfgSet(&wtbl, "railgun", "crosshair", "2"));
    EXPECT_TRUE(CompMP_WeaponCfgSet(&wtbl, "railgun", "gun", "0"));
    const comp_weapon_cfg_t *e = CompMP_WeaponCfgFind(&wtbl, "models/weapons/v_rail/tris.md2");
    EXPECT_TRUE(e != NULL);
    EXPECT_TRUE(e->has_fov && fabsf(e->fov - 95.0f) < 0.1f);
    EXPECT_TRUE(e->has_sens && fabsf(e->sens_scale - 0.75f) < 0.01f);
    EXPECT_TRUE(e->has_crosshair && e->crosshair_style == 2);
    EXPECT_TRUE(e->has_gun && e->cl_gun == 0);

    /* Smooth +zoom FOV and sensitivity scaling */
    comp_zoom_state_t z = { 0 };
    z.held = true;
    CompMP_ZoomUpdate(&z, 0.05f, 0.10f);
    EXPECT_NEAR(z.frac, 0.5f, 0.01f);
    CompMP_ZoomUpdate(&z, 0.06f, 0.10f);
    EXPECT_NEAR(z.frac, 1.0f, 0.01f);
    EXPECT_NEAR(CompMP_ZoomEffectiveFov(&z, 110.0f, 55.0f), 55.0f, 0.1f);
    float sens_scale = CompMP_ZoomSensScale(&z, 110.0f, 55.0f, 0.0f);
    EXPECT_TRUE(sens_scale > 0.2f && sens_scale < 0.8f);

    /* Obituary / Killfeed parsing */
    comp_killfeed_entry_t ke;
    EXPECT_TRUE(CompMP_ParseObituaryLine("Target was railed by Striker\n", "Striker", &ke));
    EXPECT_TRUE(strcmp(ke.attacker, "Striker") == 0);
    EXPECT_TRUE(strcmp(ke.victim, "Target") == 0);
    EXPECT_TRUE(strcmp(ke.weapon, "RAIL") == 0);
    EXPECT_TRUE(ke.local_involved);
    EXPECT_TRUE(!ke.is_suicide);

    EXPECT_TRUE(CompMP_ParseObituaryLine("Oops blew himself up.\n", "Striker", &ke));
    EXPECT_TRUE(ke.is_suicide);
    EXPECT_TRUE(strcmp(ke.victim, "Oops") == 0);

    /* Mumble Link coordinate conversion */
    float mpos[3], mdir[3];
    float qpos[3] = { 100.0f, -50.0f, 200.0f };
    float qfwd[3] = { 1.0f, 0.0f, 0.0f };
    MumbleLink_ConvertPosition(qpos, mpos);
    EXPECT_NEAR(mpos[0], 50.0f * 0.0254f, 0.001f);
    EXPECT_NEAR(mpos[1], 200.0f * 0.0254f, 0.001f);
    EXPECT_NEAR(mpos[2], 100.0f * 0.0254f, 0.001f);
    MumbleLink_ConvertDirection(qfwd, mdir);
    EXPECT_NEAR(mdir[2], 1.0f, 0.001f);
}

static void test_browser_queue_uri_demos_antilag(void)
{
    /* Q2MP-05: Full-server connect queue & quake2:// URI injection rejection */
    comp_connect_queue_t q;
    memset(&q, 0, sizeof(q));
    CompMP_ConnectQueueStart(&q, "198.51.100.10:27910", 1000u, 3000u);
    EXPECT_TRUE(q.active);
    EXPECT_TRUE(!CompMP_ConnectQueueShouldRetry(&q, 3500u));
    EXPECT_TRUE(CompMP_ConnectQueueShouldRetry(&q, 4000u));
    EXPECT_EQ_INT(q.attempts, 1);

    char addr[128];
    EXPECT_TRUE(CompMP_ParseQuake2URI("quake2://q2.example.com:27910/join", addr, sizeof(addr)));
    EXPECT_TRUE(strcmp(addr, "q2.example.com:27910") == 0);
    /* Must reject command injection payloads */
    EXPECT_TRUE(!CompMP_ParseQuake2URI("quake2://127.0.0.1:27910;quit", addr, sizeof(addr)));
    EXPECT_TRUE(!CompMP_ParseQuake2URI("quake2://127.0.0.1:27910\nquit", addr, sizeof(addr)));
    EXPECT_TRUE(!CompMP_ParseQuake2URI("http://example.com", addr, sizeof(addr)));

    /* Q2MP-06: Templated auto-record naming + path sanitization */
    char dname[128];
    EXPECT_TRUE(CompMP_FormatAutoRecordName("%Y%m%d-%H%M%S_%map_%pov_%mod",
                                            "q2dm1", "duel.eu:27910", "../bad/Name!", "opentdm",
                                            2026, 12, 19, 18, 30, 5, dname, sizeof(dname)) > 0);
    EXPECT_TRUE(strstr(dname, "20261219-183005_q2dm1_") != NULL);
    EXPECT_TRUE(strstr(dname, "..") == NULL);
    EXPECT_TRUE(strchr(dname, '/') == NULL);

    /* Demo bookmarks add/next/prev (wrapping cyclically) */
    comp_demo_bookmarks_t bm;
    CompMP_BookmarkClear(&bm);
    EXPECT_TRUE(CompMP_BookmarkAdd(&bm, 500, 0.50f, "rail"));
    EXPECT_TRUE(CompMP_BookmarkAdd(&bm, 200, 0.20f, "quad"));
    EXPECT_TRUE(CompMP_BookmarkAdd(&bm, 800, 0.80f, "clutch"));
    EXPECT_EQ_INT(CompMP_BookmarkNext(&bm, 250), 500);
    EXPECT_EQ_INT(CompMP_BookmarkPrev(&bm, 700), 500);
    EXPECT_EQ_INT(CompMP_BookmarkPrev(&bm, 200), 800);

    /* Offline-only practice timers: STRICTLY refused on live remote MP */
    comp_practice_timers_t pt;
    memset(&pt, 0, sizeof(pt));
    EXPECT_TRUE(!CompMP_PracticeTimersAllowed(true, false));
    EXPECT_TRUE(!CompMP_PracticeTimerTrigger(&pt, true, false, 42, "models/items/armor/body/tris.md2", 1000u));
    EXPECT_EQ_INT(pt.count, 0);
    EXPECT_TRUE(CompMP_PracticeTimersAllowed(false, false));
    EXPECT_TRUE(CompMP_PracticeTimerTrigger(&pt, false, false, 42, "models/items/armor/body/tris.md2", 1000u));
    EXPECT_EQ_INT(pt.count, 1);
    EXPECT_EQ_INT(pt.items[0].respawn_ms, 21000u);
    CompMP_PracticeTimersPrune(&pt, 22000u);
    EXPECT_EQ_INT(pt.count, 0);

    /* Q2MP-06: Clean-room server antilag history interpolation & rewind clamp */
    sv_antilag_history_t al;
    SV_Antilag_HistoryReset(&al);
    float mins[3] = { -16.0f, -16.0f, -24.0f };
    float maxs[3] = {  16.0f,  16.0f,  32.0f };
    float p0[3] = { 0.0f, 0.0f, 0.0f };
    float p1[3] = { 100.0f, 0.0f, 0.0f };
    float p2[3] = { 200.0f, 0.0f, 0.0f };
    SV_Antilag_HistoryPush(&al, 1000u, p0, mins, maxs);
    SV_Antilag_HistoryPush(&al, 1100u, p1, mins, maxs);
    SV_Antilag_HistoryPush(&al, 1200u, p2, mins, maxs);

    float out_org[3], out_mins[3], out_maxs[3];
    EXPECT_TRUE(SV_Antilag_HistorySample(&al, 1050u, out_org, out_mins, out_maxs));
    EXPECT_NEAR(out_org[0], 50.0f, 0.01f);
    EXPECT_TRUE(SV_Antilag_HistorySample(&al, 1150u, out_org, out_mins, out_maxs));
    EXPECT_NEAR(out_org[0], 150.0f, 0.01f);
    /* Clamp older than oldest */
    EXPECT_TRUE(SV_Antilag_HistorySample(&al, 500u, out_org, out_mins, out_maxs));
    EXPECT_NEAR(out_org[0], 0.0f, 0.01f);
    /* Clamp max rewind ms + nudge offset */
    EXPECT_EQ_INT(SV_Antilag_ClampRewindMs(350, 200), 200u);
    EXPECT_EQ_INT(SV_Antilag_ClampRewindMs(75, 200), 75u);
    EXPECT_EQ_INT(SV_Antilag_ClampRewindMs(0, 200), 0u);
    EXPECT_EQ_INT(SV_Antilag_ComputeRewindMs(60, 15, 200), 75u);
    EXPECT_EQ_INT(SV_Antilag_ComputeRewindMs(60, -100, 200), 10u);
    EXPECT_EQ_INT(SV_Antilag_ComputeRewindMs(180, 99, 200), 200u);
    EXPECT_EQ_INT(SV_Antilag_ComputeRewindMs(20, -40, 200), 0u);
}

static void test_extended_telemetry_bookmarks_macros(void)
{
    /* Per-weapon crosshair color & size overrides */
    comp_weapon_cfg_table_t tbl;
    CompMP_WeaponCfgInit(&tbl);
    EXPECT_TRUE(CompMP_WeaponCfgSet(&tbl, "rg", "chcolor", "cyan"));
    EXPECT_TRUE(CompMP_WeaponCfgSet(&tbl, "rg", "chsize", "1.35"));
    EXPECT_TRUE(!CompMP_WeaponCfgSet(&tbl, "rg", "chcolor", "not_a_color"));
    const comp_weapon_cfg_t *rg = CompMP_WeaponCfgFind(&tbl, "models/weapons/v_rail/tris.md2");
    EXPECT_TRUE(rg != NULL && rg->has_chcolor && strcmp(rg->chcolor, "cyan") == 0);
    EXPECT_TRUE(rg != NULL && rg->has_chsize);
    EXPECT_NEAR(rg ? rg->chsize : 0.0f, 1.35f, 0.01f);
    EXPECT_TRUE(CompMP_WeaponCfgSet(&tbl, "rg", "chcolor", "clear"));
    EXPECT_TRUE(rg != NULL && !rg->has_chcolor);

    /* Demo bookmark sidecar serialize / deserialize round-trip */
    comp_demo_bookmarks_t bm, bm2;
    CompMP_BookmarkClear(&bm);
    EXPECT_TRUE(CompMP_BookmarkAdd(&bm, 120, 12.5f, "Mega Fight"));
    EXPECT_TRUE(CompMP_BookmarkAdd(&bm, 480, 64.0f, "Rail\nClutch"));
    char ser[512];
    size_t slen = CompMP_BookmarksSerialize(&bm, ser, sizeof(ser));
    EXPECT_TRUE(slen > 0);
    EXPECT_EQ_INT(CompMP_BookmarksDeserialize(&bm2, ser), 2);
    EXPECT_EQ_INT(bm2.items[0].frame, 120);
    EXPECT_TRUE(strcmp(bm2.items[0].label, "Mega Fight") == 0);
    EXPECT_EQ_INT(bm2.items[1].frame, 480);
    EXPECT_TRUE(strchr(bm2.items[1].label, '\n') == NULL);

    /* Match combat stats: burst damage, streak, multi-kill highlight, K/D */
    comp_match_stats_t st;
    CompMP_StatsReset(&st);
    CompMP_StatsRecordHit(&st, 45, 1000u);
    CompMP_StatsRecordHit(&st, 100, 1300u);
    EXPECT_EQ_INT(st.total_damage, 145);
    EXPECT_EQ_INT(st.hits, 2);
    EXPECT_EQ_INT(st.burst_damage, 145);
    CompMP_StatsRecordHit(&st, 50, 2500u);
    EXPECT_EQ_INT(st.burst_damage, 50);

    comp_killfeed_entry_t k1, k2, k3;
    EXPECT_TRUE(CompMP_ParseObituaryLine("Target1 was railed by Hero.", "Hero", &k1));
    EXPECT_TRUE(CompMP_ParseObituaryLine("Target2 ate Hero's rocket.", "Hero", &k2));
    EXPECT_TRUE(CompMP_ParseObituaryLine("Hero was gunned down by Boss.", "Hero", &k3));
    EXPECT_TRUE(!CompMP_StatsRecordKillEvent(&st, &k1, "Hero", 3000u));
    EXPECT_TRUE(CompMP_StatsRecordKillEvent(&st, &k2, "Hero", 5000u)); /* multi-kill highlight */
    EXPECT_EQ_INT(st.frags, 2);
    EXPECT_EQ_INT(st.best_streak, 2);
    EXPECT_EQ_INT(st.multikill_count, 1);
    EXPECT_EQ_INT(st.weap_count, 2);
    EXPECT_TRUE(!CompMP_StatsRecordKillEvent(&st, &k3, "Hero", 8000u));
    EXPECT_EQ_INT(st.deaths, 1);
    EXPECT_EQ_INT(st.current_streak, 0);
    EXPECT_NEAR(CompMP_StatsKD(&st), 2.0f, 0.01f);

    /* Net telemetry: ping, jitter, loss %, tickrate */
    comp_net_telemetry_t nt;
    CompMP_NetTelemetryReset(&nt);
    CompMP_NetTelemetryPush(&nt, 20, false, 40);
    CompMP_NetTelemetryPush(&nt, 24, false, 40);
    CompMP_NetTelemetryPush(&nt, 28, false, 40);
    CompMP_NetTelemetryPush(&nt, 0, true, 40);
    EXPECT_EQ_INT(nt.ping_ms, 24);
    EXPECT_EQ_INT(nt.jitter_ms, 4);
    EXPECT_EQ_INT(nt.loss_pct, 25);
    EXPECT_EQ_INT(nt.server_hz, 40);

    /* Classic Q2 teamplay say_team macro expansion + command injection stripping */
    comp_team_macro_ctx_t mctx = {
        .health = 85, .armor = 150, .weapon = "railgun",
        .location = "Mega;quit", .timer = "4:20", .powerups = "QUAD"
    };
    char m_out[160];
    EXPECT_TRUE(CompMP_ExpandTeamMacros("Need help at %l [%h/%a] w/%w (%p) @%t 100%%", &mctx, m_out, sizeof(m_out)) > 0);
    EXPECT_TRUE(strstr(m_out, "[85/150]") != NULL);
    EXPECT_TRUE(strstr(m_out, "w/railgun") != NULL);
    EXPECT_TRUE(strstr(m_out, "(QUAD)") != NULL);
    EXPECT_TRUE(strstr(m_out, "@4:20") != NULL);
    EXPECT_TRUE(strstr(m_out, "100%") != NULL);
    EXPECT_TRUE(strchr(m_out, ';') == NULL);
}

int main(void)
{
    test_comp_policy();
    test_visibility_and_tdm();
    test_strafe_hitsound_zoom_weapcfg();
    test_browser_queue_uri_demos_antilag();
    test_extended_telemetry_bookmarks_macros();

    if (g_failures > 0) {
        fprintf(stderr, "q2mp_comp_tests: %d FAILED\n", g_failures);
        return 1;
    }
    printf("q2mp_comp_tests: ALL PASSED\n");
    return 0;
}
