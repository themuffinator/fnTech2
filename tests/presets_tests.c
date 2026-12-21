/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "client/presets.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        return 1; \
    } \
} while (0)

typedef struct {
    char key[64];
    char val[128];
} mock_cvar_t;

typedef struct {
    mock_cvar_t vars[256];
    size_t count;
    char profile[32];
    bool vk_compiled;
    int vid_restarts;
    int snd_restarts;
} mock_env_t;

static const char *mock_get(const char *name, void *user)
{
    mock_env_t *e = (mock_env_t *)user;
    for (size_t i = 0; i < e->count; i++) {
        if (strcmp(e->vars[i].key, name) == 0)
            return e->vars[i].val;
    }
    return "";
}

static void mock_set(const char *name, const char *val, void *user)
{
    mock_env_t *e = (mock_env_t *)user;
    for (size_t i = 0; i < e->count; i++) {
        if (strcmp(e->vars[i].key, name) == 0) {
            snprintf(e->vars[i].val, sizeof(e->vars[i].val), "%s", val);
            return;
        }
    }
    if (e->count < 256) {
        snprintf(e->vars[e->count].key, sizeof(e->vars[e->count].key), "%s", name);
        snprintf(e->vars[e->count].val, sizeof(e->vars[e->count].val), "%s", val);
        e->count++;
    }
}

static void mock_exec(const char *cmd, void *user)
{
    mock_env_t *e = (mock_env_t *)user;
    if (strstr(cmd, "vid_restart")) e->vid_restarts++;
    if (strstr(cmd, "snd_restart")) e->snd_restarts++;
}

static const char *mock_profile(void *user)
{
    return ((mock_env_t *)user)->profile;
}

static bool mock_vk(void *user)
{
    return ((mock_env_t *)user)->vk_compiled;
}

static presets_host_t make_host(mock_env_t *e)
{
    presets_host_t h = {
        .get_cvar = mock_get,
        .set_cvar = mock_set,
        .exec_cmd = mock_exec,
        .get_profile_key = mock_profile,
        .vulkan_compiled = mock_vk,
        .user = e,
    };
    return h;
}

static int test_preset_catalog_and_apply(void)
{
    mock_env_t env;
    memset(&env, 0, sizeof(env));
    strcpy(env.profile, "q2re");
    env.vk_compiled = true;
    presets_host_t h = make_host(&env);

    /* Unrelated user preferences must never be touched by presets. */
    mock_set("vid_fullscreen", "1", &env);
    mock_set("sensitivity", "3.5", &env);

    CHECK(Presets_FindByKey("vanilla") == PRESET_VANILLA);
    CHECK(Presets_FindByKey("purist") == PRESET_VANILLA);
    CHECK(Presets_FindByKey("retro_crt") == PRESET_RETRO_CRT);
    CHECK(Presets_FindByKey("software") == PRESET_SOFTWARE);
    CHECK(Presets_FindByKey("ref_soft") == PRESET_SOFTWARE);
    CHECK(Presets_FindByKey("soft") == PRESET_SOFTWARE);
    CHECK(Presets_FindByKey("1997") == PRESET_SOFTWARE);
    CHECK(Presets_FindByKey("verite") == PRESET_VERITE);
    CHECK(Presets_FindByKey("rendition") == PRESET_VERITE);
    CHECK(Presets_FindByKey("vquake") == PRESET_VERITE);
    CHECK(Presets_FindByKey("mystique") == PRESET_MYSTIQUE);
    CHECK(Presets_FindByKey("matrox") == PRESET_MYSTIQUE);
    CHECK(Presets_FindByKey("powervr") == PRESET_POWERVR);
    CHECK(Presets_FindByKey("pcx2") == PRESET_POWERVR);
    CHECK(Presets_FindByKey("videologic") == PRESET_POWERVR);
    CHECK(Presets_FindByKey("voodoo2") == PRESET_VOODOO2);
    CHECK(Presets_FindByKey("voodoo") == PRESET_VOODOO2);
    CHECK(Presets_FindByKey("3dfx") == PRESET_VOODOO2);
    CHECK(Presets_FindByKey("glide") == PRESET_VOODOO2);
    CHECK(Presets_FindByKey("psx") == PRESET_PSX);
    CHECK(Presets_FindByKey("ps1") == PRESET_PSX);
    CHECK(Presets_FindByKey("playstation") == PRESET_PSX);
    CHECK(Presets_FindByKey("n64") == PRESET_N64);
    CHECK(Presets_FindByKey("nintendo64") == PRESET_N64);
    CHECK(Presets_FindByKey("low_power") == PRESET_LOW_POWER);
    CHECK(Presets_FindByKey("competitive") == PRESET_COMPETITIVE);
    CHECK(Presets_FindByKey("balanced") == PRESET_BALANCED);
    CHECK(Presets_FindByKey("quality") == PRESET_QUALITY);
    CHECK(Presets_FindByKey("ultra") == PRESET_ULTRA);
    CHECK(Presets_FindByKey("nonexistent") == PRESET_INVALID);

    CHECK(Presets_ApplyWithHost(PRESET_VANILLA, &h));
    CHECK(strcmp(mock_get("r_shadowmaps", &env), "0") == 0);
    CHECK(strcmp(mock_get("gl_bloom", &env), "0") == 0);
    CHECK(strcmp(mock_get("gl_texturemode", &env), "GL_NEAREST_MIPMAP_LINEAR") == 0);
    CHECK(strcmp(mock_get("ui_hud_mode", &env), "classic") == 0);
    CHECK(strcmp(mock_get("vid_fullscreen", &env), "1") == 0);
    CHECK(strcmp(mock_get("sensitivity", &env), "3.5") == 0);
    CHECK(!Presets_AnyRowModifiedWithHost(PRESET_VANILLA, &h));

    /* 3dfx Voodoo2 preset enables Voodoo2 with bilinear filtering & classic HUD,
     * and switching back to Vanilla cleanly disables r_voodoo. */
    CHECK(Presets_ApplyWithHost(PRESET_VOODOO2, &h));
    CHECK(strcmp(mock_get("r_voodoo", &env), "1") == 0);
    CHECK(strcmp(mock_get("r_crt", &env), "0") == 0);
    CHECK(strcmp(mock_get("gl_texturemode", &env), "GL_LINEAR_MIPMAP_NEAREST") == 0);
    CHECK(strcmp(mock_get("ui_hud_mode", &env), "classic") == 0);
    CHECK(!Presets_AnyRowModifiedWithHost(PRESET_VOODOO2, &h));
    CHECK(Presets_ApplyWithHost(PRESET_VANILLA, &h));
    CHECK(strcmp(mock_get("r_voodoo", &env), "0") == 0);
    CHECK(!Presets_AnyRowModifiedWithHost(PRESET_VANILLA, &h));

    /* Software (1997), PSX, and N64 presets configure their era modes cleanly
     * and reset back to neutral defaults when switching away. */
    CHECK(Presets_ApplyWithHost(PRESET_SOFTWARE, &h));
    CHECK(strcmp(mock_get("r_retro_software", &env), "1") == 0);
    CHECK(strcmp(mock_get("r_retro_software_palette", &env), "1") == 0);
    CHECK(strcmp(mock_get("r_lightmap_saturation", &env), "0") == 0);
    CHECK(strcmp(mock_get("r_lightmap_nearest", &env), "1") == 0);
    CHECK(strcmp(mock_get("gl_bilerp_pics", &env), "0") == 0);
    CHECK(strcmp(mock_get("gl_bilerp_chars", &env), "0") == 0);
    CHECK(strcmp(mock_get("r_decals", &env), "0") == 0);
    CHECK(strcmp(mock_get("r_particles_style", &env), "0") == 0);
    CHECK(strcmp(mock_get("r_liquid_quality", &env), "0") == 0);
    CHECK(strcmp(mock_get("r_effects_quality", &env), "0") == 0);
    CHECK(strcmp(mock_get("r_liquid_lightmaps", &env), "0") == 0);
    CHECK(strcmp(mock_get("gl_texturemode", &env), "GL_NEAREST_MIPMAP_NEAREST") == 0);
    CHECK(strcmp(mock_get("r_voodoo", &env), "0") == 0);
    CHECK(strcmp(mock_get("r_psx", &env), "0") == 0);
    CHECK(strcmp(mock_get("r_n64", &env), "0") == 0);
    CHECK(!Presets_AnyRowModifiedWithHost(PRESET_SOFTWARE, &h));

    CHECK(Presets_ApplyWithHost(PRESET_PSX, &h));
    CHECK(strcmp(mock_get("r_psx", &env), "1") == 0);
    CHECK(strcmp(mock_get("r_psx_snap", &env), "1") == 0);
    CHECK(strcmp(mock_get("r_lerpmodels", &env), "0") == 0);
    CHECK(strcmp(mock_get("r_lightmap_saturation", &env), "1") == 0);
    CHECK(strcmp(mock_get("gl_texturemode", &env), "GL_NEAREST") == 0);
    CHECK(strcmp(mock_get("r_retro_software", &env), "0") == 0);
    CHECK(!Presets_AnyRowModifiedWithHost(PRESET_PSX, &h));

    CHECK(Presets_ApplyWithHost(PRESET_N64, &h));
    CHECK(strcmp(mock_get("r_n64", &env), "1") == 0);
    CHECK(strcmp(mock_get("r_n64_3point", &env), "1") == 0);
    CHECK(strcmp(mock_get("r_lerpmodels", &env), "1") == 0);
    CHECK(strcmp(mock_get("r_psx", &env), "0") == 0);
    CHECK(!Presets_AnyRowModifiedWithHost(PRESET_N64, &h));

    /* Early 1996-1997 non-3dfx accelerator presets (Verite, Mystique, PowerVR). */
    CHECK(Presets_ApplyWithHost(PRESET_VERITE, &h));
    CHECK(strcmp(mock_get("r_voodoo", &env), "1") == 0);
    CHECK(strcmp(mock_get("r_voodoo_filter", &env), "0.0") == 0);
    CHECK(strcmp(mock_get("r_voodoo_gamma", &env), "1.05") == 0);
    CHECK(strcmp(mock_get("r_voodoo_res_height", &env), "480") == 0);
    CHECK(strcmp(mock_get("gl_texturemode", &env), "GL_LINEAR_MIPMAP_NEAREST") == 0);
    CHECK(!Presets_AnyRowModifiedWithHost(PRESET_VERITE, &h));

    CHECK(Presets_ApplyWithHost(PRESET_MYSTIQUE, &h));
    CHECK(strcmp(mock_get("r_voodoo", &env), "1") == 0);
    CHECK(strcmp(mock_get("r_voodoo_filter", &env), "0.0") == 0);
    CHECK(strcmp(mock_get("r_voodoo_gamma", &env), "1.0") == 0);
    CHECK(strcmp(mock_get("gl_texturemode", &env), "GL_NEAREST") == 0);
    CHECK(!Presets_AnyRowModifiedWithHost(PRESET_MYSTIQUE, &h));

    CHECK(Presets_ApplyWithHost(PRESET_POWERVR, &h));
    CHECK(strcmp(mock_get("r_voodoo", &env), "1") == 0);
    CHECK(strcmp(mock_get("r_voodoo_dither", &env), "2") == 0);
    CHECK(strcmp(mock_get("r_voodoo_filter", &env), "0.0") == 0);
    CHECK(strcmp(mock_get("r_voodoo_gamma", &env), "1.12") == 0);
    CHECK(!Presets_AnyRowModifiedWithHost(PRESET_POWERVR, &h));

    CHECK(Presets_ApplyWithHost(PRESET_VANILLA, &h));
    CHECK(strcmp(mock_get("r_signal_ntsc", &env), "0") == 0);
    CHECK(strcmp(mock_get("r_display_lcd", &env), "0") == 0);
    CHECK(strcmp(mock_get("r_display_mono", &env), "0") == 0);
    CHECK(strcmp(mock_get("r_retro_software", &env), "0") == 0);
    CHECK(strcmp(mock_get("r_psx", &env), "0") == 0);
    CHECK(strcmp(mock_get("r_n64", &env), "0") == 0);
    CHECK(strcmp(mock_get("r_lerpmodels", &env), "1") == 0);
    CHECK(strcmp(mock_get("r_lightmap_saturation", &env), "1") == 0);
    CHECK(strcmp(mock_get("r_colorPipeline", &env), "legacy") == 0);
    CHECK(strcmp(mock_get("r_depthFade", &env), "0") == 0);
    CHECK(strcmp(mock_get("r_liquid_quality", &env), "0") == 0);
    CHECK(strcmp(mock_get("r_effects_quality", &env), "0") == 0);
    CHECK(strcmp(mock_get("r_liquid_lightmaps", &env), "1") == 0);
    CHECK(strcmp(mock_get("r_lighting_mode", &env), "classic") == 0);
    CHECK(strcmp(mock_get("r_sun_auto", &env), "0") == 0);
    CHECK(strcmp(mock_get("r_realtime_gi", &env), "0") == 0);
    CHECK(strcmp(mock_get("r_ssao", &env), "0") == 0);
    CHECK(strcmp(mock_get("r_volumetrics", &env), "0") == 0);
    CHECK(strcmp(mock_get("r_pbr", &env), "0") == 0);
    CHECK(strcmp(mock_get("r_parallax", &env), "0") == 0);
    CHECK(!Presets_AnyRowModifiedWithHost(PRESET_VANILLA, &h));

    CHECK(Presets_ApplyWithHost(PRESET_BALANCED, &h));
    CHECK(strcmp(mock_get("r_liquid_quality", &env), "2") == 0);
    CHECK(strcmp(mock_get("r_effects_quality", &env), "2") == 0);
    CHECK(strcmp(mock_get("r_liquid_lightmaps", &env), "1") == 0);
    CHECK(strcmp(mock_get("r_lighting_mode", &env), "hybrid") == 0);
    CHECK(strcmp(mock_get("r_sun_auto", &env), "1") == 0);
    CHECK(strcmp(mock_get("r_realtime_gi", &env), "1") == 0);
    CHECK(strcmp(mock_get("r_ssao", &env), "0") == 0);
    CHECK(strcmp(mock_get("r_volumetrics", &env), "0") == 0);
    CHECK(strcmp(mock_get("r_pbr", &env), "1") == 0);
    CHECK(strcmp(mock_get("r_parallax", &env), "0") == 0);
    CHECK(!Presets_AnyRowModifiedWithHost(PRESET_BALANCED, &h));

    CHECK(Presets_ApplyWithHost(PRESET_QUALITY, &h));
    CHECK(strcmp(mock_get("r_colorPipeline", &env), "linear") == 0);
    CHECK(strcmp(mock_get("r_depthFade", &env), "1") == 0);
    CHECK(strcmp(mock_get("r_ext_alpha_to_coverage", &env), "1") == 0);
    CHECK(strcmp(mock_get("r_liquid_quality", &env), "3") == 0);
    CHECK(strcmp(mock_get("r_effects_quality", &env), "3") == 0);
    CHECK(strcmp(mock_get("r_liquid_lightmaps", &env), "1") == 0);
    CHECK(strcmp(mock_get("r_surfaceLightProxies", &env), "1") == 0);
    CHECK(strcmp(mock_get("r_lighting_mode", &env), "hybrid") == 0);
    CHECK(strcmp(mock_get("r_ssao", &env), "1") == 0);
    CHECK(strcmp(mock_get("r_volumetrics", &env), "2") == 0);
    CHECK(strcmp(mock_get("r_volumetric_quality", &env), "1") == 0);
    CHECK(strcmp(mock_get("r_pbr", &env), "2") == 0);
    CHECK(strcmp(mock_get("r_parallax", &env), "1") == 0);
    CHECK(!Presets_AnyRowModifiedWithHost(PRESET_QUALITY, &h));

    CHECK(Presets_ApplyWithHost(PRESET_ULTRA, &h));
    CHECK(strcmp(mock_get("r_liquid_quality", &env), "4") == 0);
    CHECK(strcmp(mock_get("r_effects_quality", &env), "4") == 0);
    CHECK(strcmp(mock_get("r_liquid_lightmaps", &env), "1") == 0);
    CHECK(strcmp(mock_get("r_lighting_mode", &env), "realtime") == 0);
    CHECK(strcmp(mock_get("r_realtime_gi", &env), "2") == 0);
    CHECK(strcmp(mock_get("r_ssao", &env), "2") == 0);
    CHECK(strcmp(mock_get("r_shadow_csm_far_map", &env), "1") == 0);
    CHECK(strcmp(mock_get("r_volumetrics", &env), "2") == 0);
    CHECK(strcmp(mock_get("r_volumetric_quality", &env), "2") == 0);
    CHECK(strcmp(mock_get("r_pbr", &env), "2") == 0);
    CHECK(strcmp(mock_get("r_parallax", &env), "2") == 0);
    CHECK(!Presets_AnyRowModifiedWithHost(PRESET_ULTRA, &h));

    CHECK(Presets_ApplyWithHost(PRESET_COMPETITIVE, &h));
    CHECK(strcmp(mock_get("r_liquid_quality", &env), "0") == 0);
    CHECK(strcmp(mock_get("r_effects_quality", &env), "0") == 0);
    CHECK(strcmp(mock_get("r_liquid_lightmaps", &env), "1") == 0);
    CHECK(strcmp(mock_get("r_colorPipeline", &env), "legacy") == 0);
    CHECK(strcmp(mock_get("r_depthFade", &env), "0") == 0);
    CHECK(strcmp(mock_get("r_lighting_mode", &env), "classic") == 0);
    CHECK(strcmp(mock_get("r_ssao", &env), "0") == 0);
    CHECK(strcmp(mock_get("r_volumetrics", &env), "0") == 0);
    CHECK(strcmp(mock_get("r_pbr", &env), "0") == 0);
    CHECK(strcmp(mock_get("r_parallax", &env), "0") == 0);
    CHECK(strcmp(mock_get("cl_viewShake", &env), "0") == 0);
    CHECK(!Presets_AnyRowModifiedWithHost(PRESET_COMPETITIVE, &h));

    CHECK(Presets_ApplyWithHost(PRESET_VANILLA, &h));
    CHECK(!Presets_AnyRowModifiedWithHost(PRESET_VANILLA, &h));

    /* Modifying a row triggers Custom / reset mark, resetting clears it. */
    mock_set("gl_bloom", "1", &env);
    CHECK(Presets_IsRowModifiedWithHost(PRESET_VANILLA, "gl_bloom", &h));
    CHECK(Presets_AnyRowModifiedWithHost(PRESET_VANILLA, &h));
    CHECK(Presets_ResetRowWithHost(PRESET_VANILLA, "gl_bloom", &h));
    CHECK(!Presets_IsRowModifiedWithHost(PRESET_VANILLA, "gl_bloom", &h));
    CHECK(!Presets_AnyRowModifiedWithHost(PRESET_VANILLA, &h));

    /* Profile-aware override: q1 keeps nearest-mipmap on Balanced. */
    strcpy(env.profile, "q1");
    CHECK(Presets_ApplyWithHost(PRESET_BALANCED, &h));
    CHECK(strcmp(mock_get("r_liquid_quality", &env), "2") == 0);
    CHECK(strcmp(mock_get("r_effects_quality", &env), "2") == 0);
    CHECK(strcmp(mock_get("r_liquid_lightmaps", &env), "1") == 0);
    CHECK(strcmp(mock_get("gl_texturemode", &env), "GL_NEAREST_MIPMAP_LINEAR") == 0);
    CHECK(!Presets_AnyRowModifiedWithHost(PRESET_BALANCED, &h));

    /* Ultra turns on DOF & EVSM shadows at supported 1024px shadowmap size,
     * and no preset writes the dead legacy r_shadow_res cvar. */
    strcpy(env.profile, "q2re");
    CHECK(Presets_ApplyWithHost(PRESET_ULTRA, &h));
    CHECK(strcmp(mock_get("r_dof", &env), "1") == 0);
    CHECK(strcmp(mock_get("r_shadowmap_size", &env), "1024") == 0);
    CHECK(strcmp(mock_get("r_shadow_res", &env), "") == 0);
    CHECK(strcmp(mock_get("r_shadow_filter", &env), "3") == 0);
    CHECK(!Presets_AnyRowModifiedWithHost(PRESET_ULTRA, &h));

    for (int p = 0; p < PRESET_COUNT; p++) {
        const preset_desc_t *desc = Presets_GetDesc((experience_preset_t)p);
        CHECK(desc != NULL);
        bool saw_shadowmap_size = false;
        bool saw_volumetrics = false;
        bool saw_pbr = false;
        bool saw_liquid_quality = false;
        bool saw_liquid_lm = false;
        bool saw_bilerp_pics = false;
        bool saw_bilerp_chars = false;
        bool saw_partstyle = false;
        bool saw_dialogue_ducking = false;
        for (size_t i = 0; i < desc->entry_count; i++) {
            CHECK(strcmp(desc->entries[i].cvar_name, "r_shadow_res") != 0);
            /* Retired fragmented liquid cvars must not be written by presets */
            CHECK(strcmp(desc->entries[i].cvar_name, "r_caustics") != 0);
            CHECK(strcmp(desc->entries[i].cvar_name, "r_reflectivewater") != 0);
            CHECK(strcmp(desc->entries[i].cvar_name, "r_liquid") != 0);
            CHECK(strcmp(desc->entries[i].cvar_name, "r_liquid_waves") != 0);
            CHECK(strcmp(desc->entries[i].cvar_name, "r_warp_refraction") != 0);
            CHECK(strcmp(desc->entries[i].cvar_name, "r_underwater") != 0);
            if (strcmp(desc->entries[i].cvar_name, "r_shadowmap_size") == 0) {
                saw_shadowmap_size = true;
                int sz = atoi(desc->entries[i].value);
                CHECK(sz >= 256 && sz <= 1024);
            }
            if (strcmp(desc->entries[i].cvar_name, "r_volumetrics") == 0) {
                saw_volumetrics = true;
            }
            if (strcmp(desc->entries[i].cvar_name, "r_pbr") == 0) {
                saw_pbr = true;
            }
            if (strcmp(desc->entries[i].cvar_name, "r_liquid_quality") == 0) {
                saw_liquid_quality = true;
                int lq = atoi(desc->entries[i].value);
                CHECK(lq >= 0 && lq <= 4);
            }
            if (strcmp(desc->entries[i].cvar_name, "r_liquid_lightmaps") == 0) {
                saw_liquid_lm = true;
            }
            if (strcmp(desc->entries[i].cvar_name, "gl_bilerp_pics") == 0) {
                saw_bilerp_pics = true;
            }
            if (strcmp(desc->entries[i].cvar_name, "gl_bilerp_chars") == 0) {
                saw_bilerp_chars = true;
            }
            if (strcmp(desc->entries[i].cvar_name, "gl_partstyle") == 0) {
                saw_partstyle = true;
            }
            if (strcmp(desc->entries[i].cvar_name, "s_dialogueDucking") == 0) {
                saw_dialogue_ducking = true;
            }
        }
        CHECK(saw_shadowmap_size);
        CHECK(saw_volumetrics);
        CHECK(saw_pbr);
        CHECK(saw_liquid_quality);
        CHECK(saw_liquid_lm);
        CHECK(saw_bilerp_pics);
        CHECK(saw_bilerp_chars);
        CHECK(saw_partstyle);
        CHECK(saw_dialogue_ducking);
    }

    /* Switching away from Balanced (with dialogue ducking on heretic2) to Software/Competitive
     * must cleanly reset s_dialogueDucking to 0.0 and reset gl_bilerp_pics/chars/partstyle. */
    strcpy(env.profile, "heretic2");
    CHECK(Presets_ApplyWithHost(PRESET_BALANCED, &h));
    CHECK(strcmp(mock_get("s_dialogueDucking", &env), "0.35") == 0);
    mock_set("gl_bilerp_pics", "1", &env);
    mock_set("gl_bilerp_chars", "1", &env);
    mock_set("gl_partstyle", "1", &env);
    CHECK(Presets_ApplyWithHost(PRESET_SOFTWARE, &h));
    CHECK(strcmp(mock_get("s_dialogueDucking", &env), "0.0") == 0);
    CHECK(strcmp(mock_get("gl_bilerp_pics", &env), "0") == 0);
    CHECK(strcmp(mock_get("gl_bilerp_chars", &env), "0") == 0);
    CHECK(strcmp(mock_get("gl_partstyle", &env), "0") == 0);
    CHECK(Presets_ApplyWithHost(PRESET_BALANCED, &h));
    CHECK(strcmp(mock_get("s_dialogueDucking", &env), "0.35") == 0);
    CHECK(Presets_ApplyWithHost(PRESET_COMPETITIVE, &h));
    CHECK(strcmp(mock_get("s_dialogueDucking", &env), "0.0") == 0);

    return 0;
}

static int test_hardware_autodetect(void)
{
    preset_hw_caps_t caps;
    memset(&caps, 0, sizeof(caps));

    /* Invalid observation refuses mutation. */
    CHECK(Presets_AutoDetect(&caps) == PRESET_INVALID);

    /* Software / unknown -> Low Power. */
    caps.observation_valid = true;
    caps.is_software_or_unknown = true;
    CHECK(Presets_AutoDetect(&caps) == PRESET_LOW_POWER);

    /* Integrated at 1080p with compute -> Balanced; at 4K -> Low Power. */
    memset(&caps, 0, sizeof(caps));
    caps.observation_valid = true;
    caps.is_integrated_gpu = true;
    caps.has_shadowmaps = true;
    caps.has_compute_shaders = true;
    caps.drawable_width = 1920;
    caps.drawable_height = 1080;
    CHECK(Presets_AutoDetect(&caps) == PRESET_BALANCED);
    caps.drawable_width = 3840;
    CHECK(Presets_AutoDetect(&caps) == PRESET_LOW_POWER);

    /* Discrete 8 GiB GPU conservatively caps auto-detect at Balanced. */
    memset(&caps, 0, sizeof(caps));
    caps.observation_valid = true;
    caps.is_discrete_gpu = true;
    caps.has_shadowmaps = true;
    caps.has_compute_shaders = true;
    caps.dedicated_vram_mib = 8192;
    caps.drawable_width = 2560;
    CHECK(Presets_AutoDetect(&caps) == PRESET_BALANCED);

    return 0;
}

static int test_dependencies_and_transaction_revert(void)
{
    mock_env_t env;
    memset(&env, 0, sizeof(env));
    strcpy(env.profile, "q2re");
    env.vk_compiled = false;
    presets_host_t h = make_host(&env);

    mock_set("r_shadowmaps", "0", &env);
    mock_set("s_enable", "1", &env);
    mock_set("r_renderer", "opengl", &env);
    mock_set("gl_multisamples", "0", &env);
    mock_set("r_motionBlur", "0", &env);

    const char *reason = NULL;
    CHECK(!Settings_EvaluateDependencyWithHost(SETTINGS_DEP_SHADOWMAPS, &h, &reason));
    CHECK(reason && reason[0] != '\0');
    CHECK(!Settings_EvaluateDependencyWithHost(SETTINGS_DEP_OPENAL, &h, &reason));
    CHECK(!Settings_EvaluateDependencyWithHost(SETTINGS_DEP_VULKAN_COMPILED, &h, &reason));
    CHECK(!Settings_EvaluateDependencyWithHost(SETTINGS_DEP_MOTION_BLUR, &h, &reason));
    CHECK(reason && strstr(reason, "Motion Blur") != NULL);

    mock_set("r_shadowmaps", "1", &env);
    mock_set("s_enable", "2", &env);
    mock_set("r_motionBlur", "2", &env);
    env.vk_compiled = true;
    CHECK(Settings_EvaluateDependencyWithHost(SETTINGS_DEP_SHADOWMAPS, &h, &reason));
    CHECK(Settings_EvaluateDependencyWithHost(SETTINGS_DEP_OPENAL, &h, &reason));
    CHECK(Settings_EvaluateDependencyWithHost(SETTINGS_DEP_VULKAN_COMPILED, &h, &reason));
    CHECK(Settings_EvaluateDependencyWithHost(SETTINGS_DEP_MOTION_BLUR, &h, &reason));

    /* Display mode dependency gating (CORE-06) */
    mock_set("vid_fullscreen", "0", &env);
    CHECK(Settings_EvaluateDependencyWithHost(SETTINGS_DEP_WINDOWED, &h, &reason));
    CHECK(!Settings_EvaluateDependencyWithHost(SETTINGS_DEP_EXCLUSIVE_FULLSCREEN, &h, &reason));
    CHECK(Settings_EvaluateDependencyWithHost(SETTINGS_DEP_RESOLUTION_SELECTABLE, &h, &reason));

    mock_set("vid_fullscreen", "1", &env);
    CHECK(!Settings_EvaluateDependencyWithHost(SETTINGS_DEP_WINDOWED, &h, &reason));
    CHECK(!Settings_EvaluateDependencyWithHost(SETTINGS_DEP_EXCLUSIVE_FULLSCREEN, &h, &reason));
    CHECK(!Settings_EvaluateDependencyWithHost(SETTINGS_DEP_RESOLUTION_SELECTABLE, &h, &reason));

    mock_set("vid_fullscreen", "3", &env);
    CHECK(!Settings_EvaluateDependencyWithHost(SETTINGS_DEP_WINDOWED, &h, &reason));
    CHECK(Settings_EvaluateDependencyWithHost(SETTINGS_DEP_EXCLUSIVE_FULLSCREEN, &h, &reason));
    CHECK(Settings_EvaluateDependencyWithHost(SETTINGS_DEP_RESOLUTION_SELECTABLE, &h, &reason));

    mock_set("vid_fullscreen", "-1", &env);
    CHECK(!Settings_EvaluateDependencyWithHost(SETTINGS_DEP_WINDOWED, &h, &reason));
    CHECK(!Settings_EvaluateDependencyWithHost(SETTINGS_DEP_EXCLUSIVE_FULLSCREEN, &h, &reason));
    CHECK(!Settings_EvaluateDependencyWithHost(SETTINGS_DEP_RESOLUTION_SELECTABLE, &h, &reason));

    /* Dialogue ducking is disabled on games that do not utilize it (e.g. q2re, q2, q1)
     * and enabled only on dialogue-driven profiles (e.g. kingpin, sin, heretic2, daikatana, anachronox, sof). */
    strcpy(env.profile, "q2re");
    CHECK(!Settings_EvaluateDependencyWithHost(SETTINGS_DEP_DIALOGUE_DUCKING, &h, &reason));
    CHECK(reason && reason[0] != '\0');
    CHECK(strcmp(Presets_ExpectedValueForProfile(PRESET_BALANCED, "q2re", "s_dialogueDucking"), "0.0") == 0);
    CHECK(strcmp(Presets_ExpectedValueForProfile(PRESET_ULTRA, "q2", "s_dialogueDucking"), "0.0") == 0);
    CHECK(strcmp(Presets_ExpectedValueForProfile(PRESET_QUALITY, "q1", "s_dialogueDucking"), "0.0") == 0);

    strcpy(env.profile, "heretic2");
    CHECK(Settings_EvaluateDependencyWithHost(SETTINGS_DEP_DIALOGUE_DUCKING, &h, &reason));
    CHECK(strcmp(Presets_ExpectedValueForProfile(PRESET_BALANCED, "heretic2", "s_dialogueDucking"), "0.35") == 0);
    CHECK(strcmp(Presets_ExpectedValueForProfile(PRESET_BALANCED, "sin", "s_dialogueDucking"), "0.35") == 0);
    CHECK(strcmp(Presets_ExpectedValueForProfile(PRESET_BALANCED, "kingpin", "s_dialogueDucking"), "0.35") == 0);
    CHECK(strcmp(Presets_ExpectedValueForProfile(PRESET_BALANCED, "daikatana", "s_dialogueDucking"), "0.35") == 0);
    CHECK(strcmp(Presets_ExpectedValueForProfile(PRESET_BALANCED, "anachronox", "s_dialogueDucking"), "0.35") == 0);
    CHECK(strcmp(Presets_ExpectedValueForProfile(PRESET_BALANCED, "sof", "s_dialogueDucking"), "0.35") == 0);

    /* Balanced gl_texturemode honors central Q1-runtime pixel-art policy across all 5 Q1 profiles. */
    CHECK(strcmp(Presets_ExpectedValueForProfile(PRESET_BALANCED, "q1", "gl_texturemode"), "GL_NEAREST_MIPMAP_LINEAR") == 0);
    CHECK(strcmp(Presets_ExpectedValueForProfile(PRESET_BALANCED, "q1re", "gl_texturemode"), "GL_NEAREST_MIPMAP_LINEAR") == 0);
    CHECK(strcmp(Presets_ExpectedValueForProfile(PRESET_BALANCED, "qw", "gl_texturemode"), "GL_NEAREST_MIPMAP_LINEAR") == 0);
    CHECK(strcmp(Presets_ExpectedValueForProfile(PRESET_BALANCED, "hexen2", "gl_texturemode"), "GL_NEAREST_MIPMAP_LINEAR") == 0);
    CHECK(strcmp(Presets_ExpectedValueForProfile(PRESET_BALANCED, "hw", "gl_texturemode"), "GL_NEAREST_MIPMAP_LINEAR") == 0);
    CHECK(strcmp(Presets_ExpectedValueForProfile(PRESET_BALANCED, "q2", "gl_texturemode"), "GL_LINEAR_MIPMAP_LINEAR") == 0);
    CHECK(strcmp(Presets_ExpectedValueForProfile(PRESET_BALANCED, "q2re", "gl_texturemode"), "GL_LINEAR_MIPMAP_LINEAR") == 0);
    strcpy(env.profile, "q2re");

    /* Transactional apply + timeout auto-revert */
    settings_tx_t tx;
    SettingsTx_Init(&tx);
    CHECK(SettingsTx_Stage(&tx, "r_renderer", "vulkan", true, false, &h));
    CHECK(SettingsTx_Stage(&tx, "gl_multisamples", "4", true, false, &h));
    CHECK(SettingsTx_Apply(&tx, 1000, &h));
    CHECK(tx.awaiting_confirm);
    CHECK(env.vid_restarts == 1);
    CHECK(strcmp(mock_get("r_renderer", &env), "vulkan") == 0);
    CHECK(strcmp(mock_get("gl_multisamples", &env), "4") == 0);
    CHECK(SettingsTx_RemainingSeconds(&tx, 6000) == 10);

    /* Reject further staging while awaiting confirmation */
    CHECK(!SettingsTx_Stage(&tx, "gl_multisamples", "2", true, false, &h));

    /* Timeout at 1000 + 15000 triggers automatic revert */
    CHECK(!SettingsTx_Tick(&tx, 15999, &h));
    CHECK(SettingsTx_Tick(&tx, 16000, &h));
    CHECK(!tx.awaiting_confirm);
    CHECK(env.vid_restarts == 2);
    CHECK(strcmp(mock_get("r_renderer", &env), "opengl") == 0);
    CHECK(strcmp(mock_get("gl_multisamples", &env), "0") == 0);

    /* Confirm path clears without reverting */
    CHECK(SettingsTx_Stage(&tx, "gl_multisamples", "2", true, false, &h));
    CHECK(SettingsTx_Apply(&tx, 20000, &h));
    SettingsTx_Confirm(&tx);
    CHECK(!tx.awaiting_confirm);
    CHECK(strcmp(mock_get("gl_multisamples", &env), "2") == 0);

    /* Staged-only revert (never applied) must NOT clobber unmodified cvars or restart video */
    int restarts_before = env.vid_restarts;
    CHECK(SettingsTx_Stage(&tx, "gl_multisamples", "8", true, false, &h));
    mock_set("gl_multisamples", "4", &env); /* External console edit while staged */
    SettingsTx_Revert(&tx, &h);
    CHECK(!tx.active && !tx.awaiting_confirm && tx.count == 0);
    CHECK(env.vid_restarts == restarts_before);
    CHECK(strcmp(mock_get("gl_multisamples", &env), "4") == 0);

    return 0;
}

static int test_rend14_20_perf13_preset_contracts(void)
{
    mock_env_t env;
    memset(&env, 0, sizeof(env));
    strcpy(env.profile, "q2re");
    env.vk_compiled = true;
    presets_host_t h = make_host(&env);

    /* Vanilla, Retro, Low Power, and Competitive strictly force all REND-14..20/PERF-13 toggles to 0 */
    const experience_preset_t zero_presets[] = {
        PRESET_VANILLA, PRESET_RETRO_CRT, PRESET_SOFTWARE, PRESET_VERITE,
        PRESET_MYSTIQUE, PRESET_POWERVR, PRESET_VOODOO2, PRESET_PSX,
        PRESET_N64, PRESET_LOW_POWER, PRESET_COMPETITIVE
    };
    const char *all_zero_cvars[] = {
        "r_ssr", "r_contact_shadows", "r_light_cookies", "r_light_ies",
        "r_coronas", "r_pbr_sss", "r_pbr_clearcoat", "r_weather_wetness",
        "r_portals", "r_shadow_vogel_pcf", "r_smoke_lighting",
        "r_reactive_decals", "r_hdr_scotopic", "r_taa",
        "r_model_subdivision", "r_mipStreaming"
    };
    for (size_t pi = 0; pi < sizeof(zero_presets) / sizeof(zero_presets[0]); ++pi) {
        CHECK(Presets_ApplyWithHost(zero_presets[pi], &h));
        for (size_t ci = 0; ci < sizeof(all_zero_cvars) / sizeof(all_zero_cvars[0]); ++ci) {
            CHECK(strcmp(mock_get(all_zero_cvars[ci], &env), "0") == 0);
        }
    }

    /* Balanced turns on Medium liquids + light cookies */
    CHECK(Presets_ApplyWithHost(PRESET_BALANCED, &h));
    CHECK(strcmp(mock_get("r_liquid_quality", &env), "2") == 0);
    CHECK(strcmp(mock_get("r_effects_quality", &env), "2") == 0);
    CHECK(strcmp(mock_get("r_liquid_lightmaps", &env), "1") == 0);
    CHECK(strcmp(mock_get("r_light_cookies", &env), "1") == 0);
    CHECK(strcmp(mock_get("r_ssr", &env), "0") == 0);
    CHECK(strcmp(mock_get("r_contact_shadows", &env), "0") == 0);
    CHECK(strcmp(mock_get("r_taa", &env), "0") == 0);

    /* Quality turns on SSR 1, contact shadows, cookies, SSS, clearcoat, Vogel PCF */
    CHECK(Presets_ApplyWithHost(PRESET_QUALITY, &h));
    CHECK(strcmp(mock_get("r_ssr", &env), "1") == 0);
    CHECK(strcmp(mock_get("r_contact_shadows", &env), "1") == 0);
    CHECK(strcmp(mock_get("r_light_cookies", &env), "1") == 0);
    CHECK(strcmp(mock_get("r_pbr_sss", &env), "1") == 0);
    CHECK(strcmp(mock_get("r_pbr_clearcoat", &env), "1") == 0);
    CHECK(strcmp(mock_get("r_shadow_vogel_pcf", &env), "1") == 0);
    CHECK(strcmp(mock_get("r_taa", &env), "0") == 0);

    /* Ultra enables SSR 2, IES, coronas, outdoor wetness, lit smoke, reactive decals */
    CHECK(Presets_ApplyWithHost(PRESET_ULTRA, &h));
    CHECK(strcmp(mock_get("r_ssr", &env), "2") == 0);
    CHECK(strcmp(mock_get("r_light_ies", &env), "1") == 0);
    CHECK(strcmp(mock_get("r_coronas", &env), "1") == 0);
    CHECK(strcmp(mock_get("r_weather_wetness", &env), "1") == 0);
    CHECK(strcmp(mock_get("r_smoke_lighting", &env), "1") == 0);
    CHECK(strcmp(mock_get("r_reactive_decals", &env), "1") == 0);

    /* Opt-in features stay strictly 0 across ALL presets */
    for (int p = 0; p < PRESET_COUNT; ++p) {
        CHECK(Presets_ApplyWithHost((experience_preset_t)p, &h));
        CHECK(strcmp(mock_get("r_taa", &env), "0") == 0);
        CHECK(strcmp(mock_get("r_motionBlur", &env), "0") == 0);
        CHECK(strcmp(mock_get("r_portals", &env), "0") == 0);
        CHECK(strcmp(mock_get("r_model_subdivision", &env), "0") == 0);
        CHECK(strcmp(mock_get("r_mipStreaming", &env), "0") == 0);
    }
    return 0;
}

static int test_hud_and_overlay_dependencies(void)
{
    mock_env_t env;
    memset(&env, 0, sizeof(env));
    strcpy(env.profile, "q2re");
    env.vk_compiled = true;
    presets_host_t h = make_host(&env);
    const char *reason = NULL;

    /* Classic HUD vs Retained HUD mutual dependency gating */
    mock_set("ui_backend", "modern", &env);
    mock_set("ui_hud_mode", "classic", &env);
    CHECK(!Settings_EvaluateDependencyWithHost(SETTINGS_DEP_MODERN_HUD, &h, &reason));
    CHECK(reason && reason[0] != '\0');
    CHECK(Settings_EvaluateDependencyWithHost(SETTINGS_DEP_CLASSIC_HUD, &h, &reason));

    mock_set("ui_hud_mode", "modern", &env);
    CHECK(Settings_EvaluateDependencyWithHost(SETTINGS_DEP_MODERN_HUD, &h, &reason));
    CHECK(!Settings_EvaluateDependencyWithHost(SETTINGS_DEP_CLASSIC_HUD, &h, &reason));
    CHECK(reason && reason[0] != '\0');

    /* Classic UI backend forces retained HUD inactive even if ui_hud_mode == modern */
    mock_set("ui_backend", "classic", &env);
    CHECK(!Settings_EvaluateDependencyWithHost(SETTINGS_DEP_MODERN_HUD, &h, &reason));
    CHECK(Settings_EvaluateDependencyWithHost(SETTINGS_DEP_CLASSIC_HUD, &h, &reason));
    mock_set("ui_backend", "modern", &env);

    /* Classic vs Vector crosshair mutual gating */
    mock_set("cl_crosshair_vector", "0", &env);
    CHECK(Settings_EvaluateDependencyWithHost(SETTINGS_DEP_CLASSIC_CROSSHAIR, &h, &reason));
    CHECK(!Settings_EvaluateDependencyWithHost(SETTINGS_DEP_VECTOR_CROSSHAIR, &h, &reason));
    CHECK(reason && strstr(reason, "Crosshair") != NULL);

    mock_set("cl_crosshair_vector", "1", &env);
    CHECK(!Settings_EvaluateDependencyWithHost(SETTINGS_DEP_CLASSIC_CROSSHAIR, &h, &reason));
    CHECK(Settings_EvaluateDependencyWithHost(SETTINGS_DEP_VECTOR_CROSSHAIR, &h, &reason));

    /* Weapon Bar and Dedicated Chat HUD child gating */
    mock_set("cl_weapon_bar", "0", &env);
    CHECK(!Settings_EvaluateDependencyWithHost(SETTINGS_DEP_WEAPON_BAR, &h, &reason));
    mock_set("cl_weapon_bar", "3", &env);
    CHECK(Settings_EvaluateDependencyWithHost(SETTINGS_DEP_WEAPON_BAR, &h, &reason));

    mock_set("scr_chathud", "0", &env);
    CHECK(!Settings_EvaluateDependencyWithHost(SETTINGS_DEP_CHATHUD, &h, &reason));
    mock_set("scr_chathud", "1", &env);
    CHECK(Settings_EvaluateDependencyWithHost(SETTINGS_DEP_CHATHUD, &h, &reason));

    /* Retained Chat & Notification feed dependency gating */
    mock_set("ui_backend", "modern", &env);
    mock_set("ui_hud_mode", "classic", &env);
    mock_set("ui_chat_mode", "1", &env);
    CHECK(!Settings_EvaluateDependencyWithHost(SETTINGS_DEP_RETAINED_CHAT, &h, &reason));
    mock_set("ui_hud_mode", "modern", &env);
    CHECK(Settings_EvaluateDependencyWithHost(SETTINGS_DEP_RETAINED_CHAT, &h, &reason));
    mock_set("ui_chat_mode", "0", &env);
    CHECK(!Settings_EvaluateDependencyWithHost(SETTINGS_DEP_RETAINED_CHAT, &h, &reason));
    mock_set("ui_chat_mode", "2", &env);
    CHECK(!Settings_EvaluateDependencyWithHost(SETTINGS_DEP_RETAINED_CHAT, &h, &reason));

    return 0;
}

int main(void)
{
    if (test_preset_catalog_and_apply() != 0) return 1;
    if (test_hardware_autodetect() != 0) return 1;
    if (test_dependencies_and_transaction_revert() != 0) return 1;
    if (test_rend14_20_perf13_preset_contracts() != 0) return 1;
    if (test_hud_and_overlay_dependencies() != 0) return 1;
    printf("presets_tests: all passed\n");
    return 0;
}
