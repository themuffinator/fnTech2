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

You should have received a copy of the GNU General Public License along
with this program; if not, write to the Free Software Foundation, Inc.,
51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
*/

#include "client/presets.h"
#include "common/game_cvar_profile.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef FNTECH2_PRESETS_TEST_ONLY
#include "shared/shared.h"
#include "common/cmd.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/game_profile.h"
#include "refresh/refresh.h"
#include "system/system.h"
#endif

static int preset_stricmp(const char *a, const char *b)
{
    if (!a && !b) return 0;
    if (!a) return -1;
    if (!b) return 1;
    while (*a && *b) {
        int ca = tolower((unsigned char)*a++);
        int cb = tolower((unsigned char)*b++);
        if (ca != cb) return ca - cb;
    }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

static void preset_strlcpy(char *dst, const char *src, size_t size)
{
    if (!dst || !size) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t len = strlen(src);
    if (len >= size) len = size - 1;
    memcpy(dst, src, len);
    dst[len] = '\0';
}

static bool preset_values_equal(const char *a, const char *b)
{
    if (!a) a = "";
    if (!b) b = "";
    if (preset_stricmp(a, b) == 0)
        return true;

    char *ea = NULL, *eb = NULL;
    double da = strtod(a, &ea);
    double db = strtod(b, &eb);
    if (ea && eb && ea != a && eb != b && *ea == '\0' && *eb == '\0') {
        return fabs(da - db) <= 1e-4;
    }
    return false;
}

/*
 * Single-source-of-truth experience presets spanning the full id Tech 2 player
 * spectrum: Vanilla / Purist -> Retro CRT -> Low Power -> Competitive ->
 * Balanced -> Quality -> Ultra / Remastered.
 *
 * Never mutates user keybinds, display resolution, monitor choice, or
 * fullscreen mode.
 */
static const preset_cvar_entry_t k_preset_vanilla[] = {
    { "gl_texturemode",       "GL_NEAREST_MIPMAP_LINEAR" },
    { "gl_anisotropy",        "1" },
    { "r_shadowmaps",         "0" },
    { "r_shadowmap_size",     "256" },
    { "r_shadow_filter",      "0" },
    { "gl_shadows",           "0" },
    { "r_clustered_lights",   "0" },
    { "gl_bloom",             "0" },
    { "gl_color_correction",  "0" },
    { "r_dof",                "0" },
    { "r_crt",                "0" },
    { "r_signal_ntsc",        "0" },
    { "r_display_lcd",        "0" },
    { "r_display_mono",       "0" },
    { "r_voodoo",             "0" },
    { "r_retro_software",     "0" },
    { "r_psx",                "0" },
    { "r_n64",                "0" },
    { "r_lerpmodels",         "1" },
    { "r_lightmap_saturation","1" },
    { "r_lightmap_nearest",   "0" },
    { "gl_bilerp_pics",       "0" },
    { "gl_bilerp_chars",      "0" },
    { "r_decals",             "0" },
    { "r_particles_style",    "0" },
    { "r_liquid_quality",     "0" },
    { "r_effects_quality",    "0" },
    { "r_liquid_lightmaps",   "1" },
    { "r_shadowmaps_classic_dlights", "0" },
    { "r_colorPipeline",      "legacy" },
    { "r_depthFade",          "0" },
    { "r_ext_alpha_to_coverage", "0" },
    { "r_motionBlur",         "0" },
    { "r_celShadingSteps",    "0" },
    { "r_celShadingWorld",    "0" },
    { "r_surfaceLightProxies","0" },
    { "r_lighting_mode",      "classic" },
    { "r_sun_auto",           "0" },
    { "r_realtime_gi",        "0" },
    { "r_ssao",               "0" },
    { "r_shadow_csm_stable_cascades", "2" },
    { "r_shadow_csm_far_map", "0" },
    { "r_volumetrics",        "0" },
    { "r_volumetric_quality", "1" },
    { "r_pbr",                "0" },
    { "r_parallax",           "0" },
    { "r_ssr",                "0" },
    { "r_contact_shadows",    "0" },
    { "r_light_cookies",      "0" },
    { "r_light_ies",          "0" },
    { "r_coronas",            "0" },
    { "r_pbr_sss",            "0" },
    { "r_pbr_clearcoat",      "0" },
    { "r_weather_wetness",    "0" },
    { "r_portals",            "0" },
    { "r_sky3d",              "0" },
    { "r_shadow_vogel_pcf",   "0" },
    { "r_smoke_lighting",     "0" },
    { "r_reactive_decals",    "0" },
    { "r_hdr_scotopic",       "0" },
    { "r_taa",                "0" },
    { "r_model_subdivision",  "0" },
    { "r_mipStreaming",       "0" },
    { "gl_partstyle",         "0" },
    { "gl_multisamples",      "0" },
    { "gl_waterwarp",         "1" },
    { "gl_polyblend",         "1" },
    { "cl_viewShake",         "1" },
    { "al_reverb",            "0" },
    { "s_alOcclusion",        "0" },
    { "s_alAirAbsorption",    "0.0" },
    { "s_dialogueDucking",    "0.0" },
    { "cl_playerHighlight",   "0" },
    { "r_player_outline_enemy", "0" },
    { "r_player_outline_team",  "0" },
    { "ui_hud_mode",          "classic" },
    { "ui_reduced_motion",    "1" },
    { "ui_opaque_backing",    "1" },
};

static const preset_cvar_entry_t k_preset_retro_crt[] = {
    { "gl_texturemode",       "GL_NEAREST_MIPMAP_LINEAR" },
    { "gl_anisotropy",        "1" },
    { "r_shadowmaps",         "0" },
    { "r_shadowmap_size",     "256" },
    { "r_shadow_filter",      "0" },
    { "gl_shadows",           "1" },
    { "r_clustered_lights",   "0" },
    { "gl_bloom",             "0" },
    { "gl_color_correction",  "0" },
    { "r_dof",                "0" },
    { "r_crt",                "1" },
    { "r_signal_ntsc",        "0" },
    { "r_display_lcd",        "0" },
    { "r_display_mono",       "0" },
    { "r_voodoo",             "0" },
    { "r_retro_software",     "0" },
    { "r_psx",                "0" },
    { "r_n64",                "0" },
    { "r_lerpmodels",         "1" },
    { "r_lightmap_saturation","1" },
    { "r_lightmap_nearest",   "0" },
    { "gl_bilerp_pics",       "0" },
    { "gl_bilerp_chars",      "0" },
    { "r_decals",             "0" },
    { "r_particles_style",    "0" },
    { "r_liquid_quality",     "0" },
    { "r_effects_quality",    "0" },
    { "r_liquid_lightmaps",   "1" },
    { "r_shadowmaps_classic_dlights", "0" },
    { "r_colorPipeline",      "legacy" },
    { "r_depthFade",          "0" },
    { "r_ext_alpha_to_coverage", "0" },
    { "r_motionBlur",         "0" },
    { "r_celShadingSteps",    "0" },
    { "r_celShadingWorld",    "0" },
    { "r_surfaceLightProxies","0" },
    { "r_lighting_mode",      "classic" },
    { "r_sun_auto",           "0" },
    { "r_realtime_gi",        "0" },
    { "r_ssao",               "0" },
    { "r_shadow_csm_stable_cascades", "2" },
    { "r_shadow_csm_far_map", "0" },
    { "r_volumetrics",        "0" },
    { "r_volumetric_quality", "1" },
    { "r_pbr",                "0" },
    { "r_parallax",           "0" },
    { "r_ssr",                "0" },
    { "r_contact_shadows",    "0" },
    { "r_light_cookies",      "0" },
    { "r_light_ies",          "0" },
    { "r_coronas",            "0" },
    { "r_pbr_sss",            "0" },
    { "r_pbr_clearcoat",      "0" },
    { "r_weather_wetness",    "0" },
    { "r_portals",            "0" },
    { "r_sky3d",              "0" },
    { "r_shadow_vogel_pcf",   "0" },
    { "r_smoke_lighting",     "0" },
    { "r_reactive_decals",    "0" },
    { "r_hdr_scotopic",       "0" },
    { "r_taa",                "0" },
    { "r_model_subdivision",  "0" },
    { "r_mipStreaming",       "0" },
    { "gl_partstyle",         "0" },
    { "gl_multisamples",      "0" },
    { "gl_waterwarp",         "1" },
    { "gl_polyblend",         "1" },
    { "cl_viewShake",         "1" },
    { "al_reverb",            "0" },
    { "s_alOcclusion",        "0" },
    { "s_alAirAbsorption",    "0.0" },
    { "s_dialogueDucking",    "0.0" },
    { "cl_playerHighlight",   "0" },
    { "r_player_outline_enemy", "0" },
    { "r_player_outline_team",  "0" },
    { "ui_hud_mode",          "classic" },
    { "ui_reduced_motion",    "1" },
    { "ui_opaque_backing",    "1" },
};

static const preset_cvar_entry_t k_preset_software[] = {
    { "gl_texturemode",              "GL_NEAREST_MIPMAP_NEAREST" },
    { "gl_anisotropy",               "1" },
    { "r_shadowmaps",                "0" },
    { "r_shadowmap_size",            "256" },
    { "r_shadow_filter",             "0" },
    { "gl_shadows",                  "0" },
    { "r_clustered_lights",          "0" },
    { "gl_bloom",                    "0" },
    { "gl_color_correction",         "0" },
    { "r_dof",                       "0" },
    { "r_crt",                       "0" },
    { "r_signal_ntsc",               "0" },
    { "r_display_lcd",               "0" },
    { "r_display_mono",              "0" },
    { "r_voodoo",                    "0" },
    { "r_retro_software",            "1" },
    { "r_retro_software_palette",    "1" },
    { "r_retro_software_dither",     "1" },
    { "r_retro_software_res_height", "480" },
    { "r_psx",                       "0" },
    { "r_n64",                       "0" },
    { "r_lerpmodels",                "1" },
    { "r_lightmap_saturation",       "0" },
    { "r_lightmap_nearest",          "1" },
    { "gl_bilerp_pics",              "0" },
    { "gl_bilerp_chars",             "0" },
    { "r_decals",                    "0" },
    { "r_particles_style",           "0" },
    { "r_liquid_quality",            "0" },
    { "r_effects_quality",           "0" },
    { "r_liquid_lightmaps",          "0" },
    { "r_shadowmaps_classic_dlights","0" },
    { "r_colorPipeline",             "legacy" },
    { "r_depthFade",                 "0" },
    { "r_ext_alpha_to_coverage",     "0" },
    { "r_motionBlur",                "0" },
    { "r_celShadingSteps",           "0" },
    { "r_celShadingWorld",           "0" },
    { "r_surfaceLightProxies",       "0" },
    { "r_lighting_mode",             "classic" },
    { "r_sun_auto",                  "0" },
    { "r_realtime_gi",               "0" },
    { "r_ssao",                      "0" },
    { "r_shadow_csm_stable_cascades","2" },
    { "r_shadow_csm_far_map",        "0" },
    { "r_volumetrics",               "0" },
    { "r_volumetric_quality",        "1" },
    { "r_pbr",                       "0" },
    { "r_parallax",                  "0" },
    { "r_ssr",                       "0" },
    { "r_contact_shadows",           "0" },
    { "r_light_cookies",             "0" },
    { "r_light_ies",                 "0" },
    { "r_coronas",                   "0" },
    { "r_pbr_sss",                   "0" },
    { "r_pbr_clearcoat",             "0" },
    { "r_weather_wetness",           "0" },
    { "r_portals",                   "0" },
    { "r_sky3d",                     "0" },
    { "r_shadow_vogel_pcf",          "0" },
    { "r_smoke_lighting",            "0" },
    { "r_reactive_decals",           "0" },
    { "r_hdr_scotopic",              "0" },
    { "r_taa",                       "0" },
    { "r_model_subdivision",         "0" },
    { "r_mipStreaming",              "0" },
    { "gl_partstyle",                "0" },
    { "gl_multisamples",             "0" },
    { "gl_waterwarp",                "1" },
    { "gl_polyblend",                "1" },
    { "cl_viewShake",                "1" },
    { "al_reverb",                   "0" },
    { "s_alOcclusion",               "0" },
    { "s_alAirAbsorption",           "0.0" },
    { "s_dialogueDucking",           "0.0" },
    { "cl_playerHighlight",          "0" },
    { "r_player_outline_enemy",      "0" },
    { "r_player_outline_team",       "0" },
    { "ui_hud_mode",                 "classic" },
    { "ui_reduced_motion",           "1" },
    { "ui_opaque_backing",           "1" },
};

static const preset_cvar_entry_t k_preset_verite[] = {
    { "gl_texturemode",       "GL_LINEAR_MIPMAP_NEAREST" },
    { "gl_anisotropy",        "1" },
    { "r_shadowmaps",         "0" },
    { "r_shadowmap_size",     "256" },
    { "r_shadow_filter",      "0" },
    { "gl_shadows",           "1" },
    { "r_clustered_lights",   "0" },
    { "gl_bloom",             "0" },
    { "gl_color_correction",  "0" },
    { "r_dof",                "0" },
    { "r_crt",                "0" },
    { "r_signal_ntsc",        "0" },
    { "r_display_lcd",        "0" },
    { "r_display_mono",       "0" },
    { "r_voodoo",             "1" },
    { "r_voodoo_dither",      "1" },
    { "r_voodoo_filter",      "0.0" },
    { "r_voodoo_gamma",       "1.05" },
    { "r_voodoo_res_height",  "480" },
    { "r_retro_software",     "0" },
    { "r_psx",                "0" },
    { "r_n64",                "0" },
    { "r_lerpmodels",         "1" },
    { "r_lightmap_saturation","1" },
    { "r_lightmap_nearest",   "0" },
    { "gl_bilerp_pics",       "0" },
    { "gl_bilerp_chars",      "0" },
    { "r_decals",             "0" },
    { "r_particles_style",    "0" },
    { "r_liquid_quality",     "0" },
    { "r_effects_quality",    "0" },
    { "r_liquid_lightmaps",   "1" },
    { "r_shadowmaps_classic_dlights", "0" },
    { "r_colorPipeline",      "legacy" },
    { "r_depthFade",          "0" },
    { "r_ext_alpha_to_coverage", "0" },
    { "r_motionBlur",         "0" },
    { "r_celShadingSteps",    "0" },
    { "r_celShadingWorld",    "0" },
    { "r_surfaceLightProxies","0" },
    { "r_lighting_mode",      "classic" },
    { "r_sun_auto",           "0" },
    { "r_realtime_gi",        "0" },
    { "r_ssao",               "0" },
    { "r_shadow_csm_stable_cascades", "2" },
    { "r_shadow_csm_far_map", "0" },
    { "r_volumetrics",        "0" },
    { "r_volumetric_quality", "1" },
    { "r_pbr",                "0" },
    { "r_parallax",           "0" },
    { "r_ssr",                "0" },
    { "r_contact_shadows",    "0" },
    { "r_light_cookies",      "0" },
    { "r_light_ies",          "0" },
    { "r_coronas",            "0" },
    { "r_pbr_sss",            "0" },
    { "r_pbr_clearcoat",      "0" },
    { "r_weather_wetness",    "0" },
    { "r_portals",            "0" },
    { "r_sky3d",              "0" },
    { "r_shadow_vogel_pcf",   "0" },
    { "r_smoke_lighting",     "0" },
    { "r_reactive_decals",    "0" },
    { "r_hdr_scotopic",       "0" },
    { "r_taa",                "0" },
    { "r_model_subdivision",  "0" },
    { "r_mipStreaming",       "0" },
    { "gl_partstyle",         "0" },
    { "gl_multisamples",      "0" },
    { "gl_waterwarp",         "1" },
    { "gl_polyblend",         "1" },
    { "cl_viewShake",         "1" },
    { "al_reverb",            "0" },
    { "s_alOcclusion",        "0" },
    { "s_alAirAbsorption",    "0.0" },
    { "s_dialogueDucking",    "0.0" },
    { "cl_playerHighlight",   "0" },
    { "r_player_outline_enemy", "0" },
    { "r_player_outline_team",  "0" },
    { "ui_hud_mode",          "classic" },
    { "ui_reduced_motion",    "1" },
    { "ui_opaque_backing",    "1" },
};

static const preset_cvar_entry_t k_preset_mystique[] = {
    { "gl_texturemode",       "GL_NEAREST" },
    { "gl_anisotropy",        "1" },
    { "r_shadowmaps",         "0" },
    { "r_shadowmap_size",     "256" },
    { "r_shadow_filter",      "0" },
    { "gl_shadows",           "0" },
    { "r_clustered_lights",   "0" },
    { "gl_bloom",             "0" },
    { "gl_color_correction",  "0" },
    { "r_dof",                "0" },
    { "r_crt",                "0" },
    { "r_signal_ntsc",        "0" },
    { "r_display_lcd",        "0" },
    { "r_display_mono",       "0" },
    { "r_voodoo",             "1" },
    { "r_voodoo_dither",      "1" },
    { "r_voodoo_filter",      "0.0" },
    { "r_voodoo_gamma",       "1.0" },
    { "r_voodoo_res_height",  "480" },
    { "r_retro_software",     "0" },
    { "r_psx",                "0" },
    { "r_n64",                "0" },
    { "r_lerpmodels",         "1" },
    { "r_lightmap_saturation","1" },
    { "r_lightmap_nearest",   "0" },
    { "gl_bilerp_pics",       "0" },
    { "gl_bilerp_chars",      "0" },
    { "r_decals",             "0" },
    { "r_particles_style",    "0" },
    { "r_liquid_quality",     "0" },
    { "r_effects_quality",    "0" },
    { "r_liquid_lightmaps",   "1" },
    { "r_shadowmaps_classic_dlights", "0" },
    { "r_colorPipeline",      "legacy" },
    { "r_depthFade",          "0" },
    { "r_ext_alpha_to_coverage", "0" },
    { "r_motionBlur",         "0" },
    { "r_celShadingSteps",    "0" },
    { "r_celShadingWorld",    "0" },
    { "r_surfaceLightProxies","0" },
    { "r_lighting_mode",      "classic" },
    { "r_sun_auto",           "0" },
    { "r_realtime_gi",        "0" },
    { "r_ssao",               "0" },
    { "r_shadow_csm_stable_cascades", "2" },
    { "r_shadow_csm_far_map", "0" },
    { "r_volumetrics",        "0" },
    { "r_volumetric_quality", "1" },
    { "r_pbr",                "0" },
    { "r_parallax",           "0" },
    { "r_ssr",                "0" },
    { "r_contact_shadows",    "0" },
    { "r_light_cookies",      "0" },
    { "r_light_ies",          "0" },
    { "r_coronas",            "0" },
    { "r_pbr_sss",            "0" },
    { "r_pbr_clearcoat",      "0" },
    { "r_weather_wetness",    "0" },
    { "r_portals",            "0" },
    { "r_sky3d",              "0" },
    { "r_shadow_vogel_pcf",   "0" },
    { "r_smoke_lighting",     "0" },
    { "r_reactive_decals",    "0" },
    { "r_hdr_scotopic",       "0" },
    { "r_taa",                "0" },
    { "r_model_subdivision",  "0" },
    { "r_mipStreaming",       "0" },
    { "gl_partstyle",         "0" },
    { "gl_multisamples",      "0" },
    { "gl_waterwarp",         "1" },
    { "gl_polyblend",         "1" },
    { "cl_viewShake",         "1" },
    { "al_reverb",            "0" },
    { "s_alOcclusion",        "0" },
    { "s_alAirAbsorption",    "0.0" },
    { "s_dialogueDucking",    "0.0" },
    { "cl_playerHighlight",   "0" },
    { "r_player_outline_enemy", "0" },
    { "r_player_outline_team",  "0" },
    { "ui_hud_mode",          "classic" },
    { "ui_reduced_motion",    "1" },
    { "ui_opaque_backing",    "1" },
};

static const preset_cvar_entry_t k_preset_powervr[] = {
    { "gl_texturemode",       "GL_LINEAR_MIPMAP_NEAREST" },
    { "gl_anisotropy",        "1" },
    { "r_shadowmaps",         "0" },
    { "r_shadowmap_size",     "256" },
    { "r_shadow_filter",      "0" },
    { "gl_shadows",           "1" },
    { "r_clustered_lights",   "0" },
    { "gl_bloom",             "0" },
    { "gl_color_correction",  "0" },
    { "r_dof",                "0" },
    { "r_crt",                "0" },
    { "r_signal_ntsc",        "0" },
    { "r_display_lcd",        "0" },
    { "r_display_mono",       "0" },
    { "r_voodoo",             "1" },
    { "r_voodoo_dither",      "2" },
    { "r_voodoo_filter",      "0.0" },
    { "r_voodoo_gamma",       "1.12" },
    { "r_voodoo_res_height",  "480" },
    { "r_retro_software",     "0" },
    { "r_psx",                "0" },
    { "r_n64",                "0" },
    { "r_lerpmodels",         "1" },
    { "r_lightmap_saturation","1" },
    { "r_lightmap_nearest",   "0" },
    { "gl_bilerp_pics",       "0" },
    { "gl_bilerp_chars",      "0" },
    { "r_decals",             "0" },
    { "r_particles_style",    "0" },
    { "r_liquid_quality",     "0" },
    { "r_effects_quality",    "0" },
    { "r_liquid_lightmaps",   "1" },
    { "r_shadowmaps_classic_dlights", "0" },
    { "r_colorPipeline",      "legacy" },
    { "r_depthFade",          "0" },
    { "r_ext_alpha_to_coverage", "0" },
    { "r_motionBlur",         "0" },
    { "r_celShadingSteps",    "0" },
    { "r_celShadingWorld",    "0" },
    { "r_surfaceLightProxies","0" },
    { "r_lighting_mode",      "classic" },
    { "r_sun_auto",           "0" },
    { "r_realtime_gi",        "0" },
    { "r_ssao",               "0" },
    { "r_shadow_csm_stable_cascades", "2" },
    { "r_shadow_csm_far_map", "0" },
    { "r_volumetrics",        "0" },
    { "r_volumetric_quality", "1" },
    { "r_pbr",                "0" },
    { "r_parallax",           "0" },
    { "r_ssr",                "0" },
    { "r_contact_shadows",    "0" },
    { "r_light_cookies",      "0" },
    { "r_light_ies",          "0" },
    { "r_coronas",            "0" },
    { "r_pbr_sss",            "0" },
    { "r_pbr_clearcoat",      "0" },
    { "r_weather_wetness",    "0" },
    { "r_portals",            "0" },
    { "r_sky3d",              "0" },
    { "r_shadow_vogel_pcf",   "0" },
    { "r_smoke_lighting",     "0" },
    { "r_reactive_decals",    "0" },
    { "r_hdr_scotopic",       "0" },
    { "r_taa",                "0" },
    { "r_model_subdivision",  "0" },
    { "r_mipStreaming",       "0" },
    { "gl_partstyle",         "0" },
    { "gl_multisamples",      "0" },
    { "gl_waterwarp",         "1" },
    { "gl_polyblend",         "1" },
    { "cl_viewShake",         "1" },
    { "al_reverb",            "0" },
    { "s_alOcclusion",        "0" },
    { "s_alAirAbsorption",    "0.0" },
    { "s_dialogueDucking",    "0.0" },
    { "cl_playerHighlight",   "0" },
    { "r_player_outline_enemy", "0" },
    { "r_player_outline_team",  "0" },
    { "ui_hud_mode",          "classic" },
    { "ui_reduced_motion",    "1" },
    { "ui_opaque_backing",    "1" },
};

static const preset_cvar_entry_t k_preset_voodoo2[] = {
    { "gl_texturemode",       "GL_LINEAR_MIPMAP_NEAREST" },
    { "gl_anisotropy",        "1" },
    { "r_shadowmaps",         "0" },
    { "r_shadowmap_size",     "256" },
    { "r_shadow_filter",      "0" },
    { "gl_shadows",           "1" },
    { "r_clustered_lights",   "0" },
    { "gl_bloom",             "0" },
    { "gl_color_correction",  "0" },
    { "r_dof",                "0" },
    { "r_crt",                "0" },
    { "r_signal_ntsc",        "0" },
    { "r_display_lcd",        "0" },
    { "r_display_mono",       "0" },
    { "r_voodoo",             "1" },
    { "r_voodoo_dither",      "1" },
    { "r_voodoo_filter",      "1.0" },
    { "r_voodoo_gamma",       "1.3" },
    { "r_voodoo_res_height",  "600" },
    { "r_retro_software",     "0" },
    { "r_psx",                "0" },
    { "r_n64",                "0" },
    { "r_lerpmodels",         "1" },
    { "r_lightmap_saturation","1" },
    { "r_lightmap_nearest",   "0" },
    { "gl_bilerp_pics",       "0" },
    { "gl_bilerp_chars",      "0" },
    { "r_decals",             "0" },
    { "r_particles_style",    "0" },
    { "r_liquid_quality",     "0" },
    { "r_effects_quality",    "0" },
    { "r_liquid_lightmaps",   "1" },
    { "r_shadowmaps_classic_dlights", "0" },
    { "r_colorPipeline",      "legacy" },
    { "r_depthFade",          "0" },
    { "r_ext_alpha_to_coverage", "0" },
    { "r_motionBlur",         "0" },
    { "r_celShadingSteps",    "0" },
    { "r_celShadingWorld",    "0" },
    { "r_surfaceLightProxies","0" },
    { "r_lighting_mode",      "classic" },
    { "r_sun_auto",           "0" },
    { "r_realtime_gi",        "0" },
    { "r_ssao",               "0" },
    { "r_shadow_csm_stable_cascades", "2" },
    { "r_shadow_csm_far_map", "0" },
    { "r_volumetrics",        "0" },
    { "r_volumetric_quality", "1" },
    { "r_pbr",                "0" },
    { "r_parallax",           "0" },
    { "r_ssr",                "0" },
    { "r_contact_shadows",    "0" },
    { "r_light_cookies",      "0" },
    { "r_light_ies",          "0" },
    { "r_coronas",            "0" },
    { "r_pbr_sss",            "0" },
    { "r_pbr_clearcoat",      "0" },
    { "r_weather_wetness",    "0" },
    { "r_portals",            "0" },
    { "r_sky3d",              "0" },
    { "r_shadow_vogel_pcf",   "0" },
    { "r_smoke_lighting",     "0" },
    { "r_reactive_decals",    "0" },
    { "r_hdr_scotopic",       "0" },
    { "r_taa",                "0" },
    { "r_model_subdivision",  "0" },
    { "r_mipStreaming",       "0" },
    { "gl_partstyle",         "0" },
    { "gl_multisamples",      "0" },
    { "gl_waterwarp",         "1" },
    { "gl_polyblend",         "1" },
    { "cl_viewShake",         "1" },
    { "al_reverb",            "0" },
    { "s_alOcclusion",        "0" },
    { "s_alAirAbsorption",    "0.0" },
    { "s_dialogueDucking",    "0.0" },
    { "cl_playerHighlight",   "0" },
    { "r_player_outline_enemy", "0" },
    { "r_player_outline_team",  "0" },
    { "ui_hud_mode",          "classic" },
    { "ui_reduced_motion",    "1" },
    { "ui_opaque_backing",    "1" },
};

static const preset_cvar_entry_t k_preset_psx[] = {
    { "gl_texturemode",       "GL_NEAREST" },
    { "gl_anisotropy",        "1" },
    { "r_shadowmaps",         "0" },
    { "r_shadowmap_size",     "256" },
    { "r_shadow_filter",      "0" },
    { "gl_shadows",           "0" },
    { "r_clustered_lights",   "0" },
    { "gl_bloom",             "0" },
    { "gl_color_correction",  "0" },
    { "r_dof",                "0" },
    { "r_crt",                "0" },
    { "r_signal_ntsc",        "0" },
    { "r_display_lcd",        "0" },
    { "r_display_mono",       "0" },
    { "r_voodoo",             "0" },
    { "r_retro_software",     "0" },
    { "r_psx",                "1" },
    { "r_psx_snap",           "1" },
    { "r_psx_affine",         "0.75" },
    { "r_psx_dither",         "1" },
    { "r_psx_res_height",     "240" },
    { "r_n64",                "0" },
    { "r_lerpmodels",         "0" },
    { "r_lightmap_saturation","1" },
    { "r_lightmap_nearest",   "0" },
    { "gl_bilerp_pics",       "0" },
    { "gl_bilerp_chars",      "0" },
    { "r_decals",             "0" },
    { "r_particles_style",    "0" },
    { "r_liquid_quality",     "0" },
    { "r_effects_quality",    "0" },
    { "r_liquid_lightmaps",   "1" },
    { "r_shadowmaps_classic_dlights", "0" },
    { "r_colorPipeline",      "legacy" },
    { "r_depthFade",          "0" },
    { "r_ext_alpha_to_coverage", "0" },
    { "r_motionBlur",         "0" },
    { "r_celShadingSteps",    "0" },
    { "r_celShadingWorld",    "0" },
    { "r_surfaceLightProxies","0" },
    { "r_lighting_mode",      "classic" },
    { "r_sun_auto",           "0" },
    { "r_realtime_gi",        "0" },
    { "r_ssao",               "0" },
    { "r_shadow_csm_stable_cascades", "2" },
    { "r_shadow_csm_far_map", "0" },
    { "r_volumetrics",        "0" },
    { "r_volumetric_quality", "1" },
    { "r_pbr",                "0" },
    { "r_parallax",           "0" },
    { "r_ssr",                "0" },
    { "r_contact_shadows",    "0" },
    { "r_light_cookies",      "0" },
    { "r_light_ies",          "0" },
    { "r_coronas",            "0" },
    { "r_pbr_sss",            "0" },
    { "r_pbr_clearcoat",      "0" },
    { "r_weather_wetness",    "0" },
    { "r_portals",            "0" },
    { "r_sky3d",              "0" },
    { "r_shadow_vogel_pcf",   "0" },
    { "r_smoke_lighting",     "0" },
    { "r_reactive_decals",    "0" },
    { "r_hdr_scotopic",       "0" },
    { "r_taa",                "0" },
    { "r_model_subdivision",  "0" },
    { "r_mipStreaming",       "0" },
    { "gl_partstyle",         "0" },
    { "gl_multisamples",      "0" },
    { "gl_waterwarp",         "1" },
    { "gl_polyblend",         "1" },
    { "cl_viewShake",         "1" },
    { "al_reverb",            "0" },
    { "s_alOcclusion",        "0" },
    { "s_alAirAbsorption",    "0.0" },
    { "s_dialogueDucking",    "0.0" },
    { "cl_playerHighlight",   "0" },
    { "r_player_outline_enemy", "0" },
    { "r_player_outline_team",  "0" },
    { "ui_hud_mode",          "classic" },
    { "ui_reduced_motion",    "1" },
    { "ui_opaque_backing",    "1" },
};

static const preset_cvar_entry_t k_preset_n64[] = {
    { "gl_texturemode",       "GL_LINEAR_MIPMAP_NEAREST" },
    { "gl_anisotropy",        "1" },
    { "r_shadowmaps",         "0" },
    { "r_shadowmap_size",     "256" },
    { "r_shadow_filter",      "0" },
    { "gl_shadows",           "1" },
    { "r_clustered_lights",   "0" },
    { "gl_bloom",             "0" },
    { "gl_color_correction",  "0" },
    { "r_dof",                "0" },
    { "r_crt",                "0" },
    { "r_signal_ntsc",        "0" },
    { "r_display_lcd",        "0" },
    { "r_display_mono",       "0" },
    { "r_voodoo",             "0" },
    { "r_retro_software",     "0" },
    { "r_psx",                "0" },
    { "r_n64",                "1" },
    { "r_n64_3point",         "1" },
    { "r_n64_vi_blur",        "0.85" },
    { "r_n64_dither",         "1" },
    { "r_n64_res_height",     "240" },
    { "r_lerpmodels",         "1" },
    { "r_lightmap_saturation","1" },
    { "r_lightmap_nearest",   "0" },
    { "gl_bilerp_pics",       "0" },
    { "gl_bilerp_chars",      "0" },
    { "r_decals",             "0" },
    { "r_particles_style",    "0" },
    { "r_liquid_quality",     "0" },
    { "r_effects_quality",    "0" },
    { "r_liquid_lightmaps",   "1" },
    { "r_shadowmaps_classic_dlights", "0" },
    { "r_colorPipeline",      "legacy" },
    { "r_depthFade",          "0" },
    { "r_ext_alpha_to_coverage", "0" },
    { "r_motionBlur",         "0" },
    { "r_celShadingSteps",    "0" },
    { "r_celShadingWorld",    "0" },
    { "r_surfaceLightProxies","0" },
    { "r_lighting_mode",      "classic" },
    { "r_sun_auto",           "0" },
    { "r_realtime_gi",        "0" },
    { "r_ssao",               "0" },
    { "r_shadow_csm_stable_cascades", "2" },
    { "r_shadow_csm_far_map", "0" },
    { "r_volumetrics",        "0" },
    { "r_volumetric_quality", "1" },
    { "r_pbr",                "0" },
    { "r_parallax",           "0" },
    { "r_ssr",                "0" },
    { "r_contact_shadows",    "0" },
    { "r_light_cookies",      "0" },
    { "r_light_ies",          "0" },
    { "r_coronas",            "0" },
    { "r_pbr_sss",            "0" },
    { "r_pbr_clearcoat",      "0" },
    { "r_weather_wetness",    "0" },
    { "r_portals",            "0" },
    { "r_sky3d",              "0" },
    { "r_shadow_vogel_pcf",   "0" },
    { "r_smoke_lighting",     "0" },
    { "r_reactive_decals",    "0" },
    { "r_hdr_scotopic",       "0" },
    { "r_taa",                "0" },
    { "r_model_subdivision",  "0" },
    { "r_mipStreaming",       "0" },
    { "gl_partstyle",         "0" },
    { "gl_multisamples",      "0" },
    { "gl_waterwarp",         "1" },
    { "gl_polyblend",         "1" },
    { "cl_viewShake",         "1" },
    { "al_reverb",            "0" },
    { "s_alOcclusion",        "0" },
    { "s_alAirAbsorption",    "0.0" },
    { "s_dialogueDucking",    "0.0" },
    { "cl_playerHighlight",   "0" },
    { "r_player_outline_enemy", "0" },
    { "r_player_outline_team",  "0" },
    { "ui_hud_mode",          "classic" },
    { "ui_reduced_motion",    "1" },
    { "ui_opaque_backing",    "1" },
};

static const preset_cvar_entry_t k_preset_low_power[] = {
    { "gl_texturemode",       "GL_LINEAR_MIPMAP_NEAREST" },
    { "gl_anisotropy",        "2" },
    { "r_shadowmaps",         "0" },
    { "r_shadowmap_size",     "256" },
    { "r_shadow_filter",      "0" },
    { "gl_shadows",           "0" },
    { "r_clustered_lights",   "0" },
    { "gl_bloom",             "0" },
    { "gl_color_correction",  "0" },
    { "r_dof",                "0" },
    { "r_crt",                "0" },
    { "r_signal_ntsc",        "0" },
    { "r_display_lcd",        "0" },
    { "r_display_mono",       "0" },
    { "r_voodoo",             "0" },
    { "r_retro_software",     "0" },
    { "r_psx",                "0" },
    { "r_n64",                "0" },
    { "r_lerpmodels",         "1" },
    { "r_lightmap_saturation","1" },
    { "r_lightmap_nearest",   "0" },
    { "gl_bilerp_pics",       "0" },
    { "gl_bilerp_chars",      "0" },
    { "r_decals",             "0" },
    { "r_particles_style",    "0" },
    { "r_liquid_quality",     "0" },
    { "r_effects_quality",    "0" },
    { "r_liquid_lightmaps",   "1" },
    { "r_shadowmaps_classic_dlights", "0" },
    { "r_colorPipeline",      "legacy" },
    { "r_depthFade",          "0" },
    { "r_ext_alpha_to_coverage", "0" },
    { "r_motionBlur",         "0" },
    { "r_celShadingSteps",    "0" },
    { "r_celShadingWorld",    "0" },
    { "r_surfaceLightProxies","0" },
    { "r_lighting_mode",      "classic" },
    { "r_sun_auto",           "0" },
    { "r_realtime_gi",        "0" },
    { "r_ssao",               "0" },
    { "r_shadow_csm_stable_cascades", "2" },
    { "r_shadow_csm_far_map", "0" },
    { "r_volumetrics",        "0" },
    { "r_volumetric_quality", "1" },
    { "r_pbr",                "0" },
    { "r_parallax",           "0" },
    { "r_ssr",                "0" },
    { "r_contact_shadows",    "0" },
    { "r_light_cookies",      "0" },
    { "r_light_ies",          "0" },
    { "r_coronas",            "0" },
    { "r_pbr_sss",            "0" },
    { "r_pbr_clearcoat",      "0" },
    { "r_weather_wetness",    "0" },
    { "r_portals",            "0" },
    { "r_sky3d",              "1" },
    { "r_shadow_vogel_pcf",   "0" },
    { "r_smoke_lighting",     "0" },
    { "r_reactive_decals",    "0" },
    { "r_hdr_scotopic",       "0" },
    { "r_taa",                "0" },
    { "r_model_subdivision",  "0" },
    { "r_mipStreaming",       "0" },
    { "gl_partstyle",         "0" },
    { "gl_multisamples",      "0" },
    { "gl_waterwarp",         "1" },
    { "gl_polyblend",         "1" },
    { "cl_viewShake",         "1" },
    { "al_reverb",            "0" },
    { "s_alOcclusion",        "0" },
    { "s_alAirAbsorption",    "0.0" },
    { "s_dialogueDucking",    "0.0" },
    { "cl_playerHighlight",   "0" },
    { "r_player_outline_enemy", "0" },
    { "r_player_outline_team",  "0" },
    { "ui_hud_mode",          "classic" },
    { "ui_reduced_motion",    "1" },
    { "ui_opaque_backing",    "1" },
};

static const preset_cvar_entry_t k_preset_competitive[] = {
    { "gl_texturemode",       "GL_LINEAR_MIPMAP_LINEAR" },
    { "gl_anisotropy",        "8" },
    { "r_shadowmaps",         "0" },
    { "r_shadowmap_size",     "256" },
    { "r_shadow_filter",      "0" },
    { "gl_shadows",           "0" },
    { "r_clustered_lights",   "1" },
    { "gl_bloom",             "0" },
    { "gl_color_correction",  "0" },
    { "r_dof",                "0" },
    { "r_crt",                "0" },
    { "r_signal_ntsc",        "0" },
    { "r_display_lcd",        "0" },
    { "r_display_mono",       "0" },
    { "r_voodoo",             "0" },
    { "r_retro_software",     "0" },
    { "r_psx",                "0" },
    { "r_n64",                "0" },
    { "r_lerpmodels",         "1" },
    { "r_lightmap_saturation","1" },
    { "r_lightmap_nearest",   "0" },
    { "gl_bilerp_pics",       "0" },
    { "gl_bilerp_chars",      "0" },
    { "r_decals",             "0" },
    { "r_particles_style",    "0" },
    { "r_liquid_quality",     "0" },
    { "r_effects_quality",    "0" },
    { "r_liquid_lightmaps",   "1" },
    { "r_shadowmaps_classic_dlights", "0" },
    { "r_colorPipeline",      "legacy" },
    { "r_depthFade",          "0" },
    { "r_ext_alpha_to_coverage", "0" },
    { "r_motionBlur",         "0" },
    { "r_celShadingSteps",    "0" },
    { "r_celShadingWorld",    "0" },
    { "r_surfaceLightProxies","0" },
    { "r_lighting_mode",      "classic" },
    { "r_sun_auto",           "0" },
    { "r_realtime_gi",        "0" },
    { "r_ssao",               "0" },
    { "r_shadow_csm_stable_cascades", "2" },
    { "r_shadow_csm_far_map", "0" },
    { "r_volumetrics",        "0" },
    { "r_volumetric_quality", "1" },
    { "r_pbr",                "0" },
    { "r_parallax",           "0" },
    { "r_ssr",                "0" },
    { "r_contact_shadows",    "0" },
    { "r_light_cookies",      "0" },
    { "r_light_ies",          "0" },
    { "r_coronas",            "0" },
    { "r_pbr_sss",            "0" },
    { "r_pbr_clearcoat",      "0" },
    { "r_weather_wetness",    "0" },
    { "r_portals",            "0" },
    { "r_sky3d",              "0" },
    { "r_shadow_vogel_pcf",   "0" },
    { "r_smoke_lighting",     "0" },
    { "r_reactive_decals",    "0" },
    { "r_hdr_scotopic",       "0" },
    { "r_taa",                "0" },
    { "r_model_subdivision",  "0" },
    { "r_mipStreaming",       "0" },
    { "gl_partstyle",         "0" },
    { "gl_multisamples",      "0" },
    { "gl_waterwarp",         "0" },
    { "gl_polyblend",         "0" },
    { "cl_viewShake",         "0" },
    { "al_reverb",            "0" },
    { "s_alOcclusion",        "0" },
    { "s_alAirAbsorption",    "0.0" },
    { "s_dialogueDucking",    "0.0" },
    { "rate",                 "25000" },
    { "cl_maxpackets",        "60" },
    { "cl_packetdup",         "1" },
    { "r_vk_present_wait",    "1" },
    { "r_vk_low_latency",     "1" },
    { "scr_showfps",          "1" },
    { "scr_lag_draw",         "1" },
    { "scr_chathud",          "1" },
    { "cl_weapon_bar",        "2" },
    { "scr_killfeed",         "1" },
    { "cl_hitsound",          "2" },
    { "cl_killsound",         "1" },
    { "ui_hud_mode",          "competitive" },
    { "ui_reduced_motion",    "1" },
    { "ui_opaque_backing",    "1" },
};

static const preset_cvar_entry_t k_preset_balanced[] = {
    { "gl_texturemode",       "GL_LINEAR_MIPMAP_LINEAR" },
    { "gl_anisotropy",        "8" },
    { "r_shadowmaps",         "1" },
    { "r_shadowmap_size",     "512" },
    { "r_shadow_filter",      "1" },
    { "gl_shadows",           "1" },
    { "r_clustered_lights",   "1" },
    { "gl_bloom",             "1" },
    { "gl_color_correction",  "1" },
    { "r_dof",                "0" },
    { "r_crt",                "0" },
    { "r_signal_ntsc",        "0" },
    { "r_display_lcd",        "0" },
    { "r_display_mono",       "0" },
    { "r_voodoo",             "0" },
    { "r_retro_software",     "0" },
    { "r_psx",                "0" },
    { "r_n64",                "0" },
    { "r_lerpmodels",         "1" },
    { "r_lightmap_saturation","1" },
    { "r_lightmap_nearest",   "0" },
    { "gl_bilerp_pics",       "0" },
    { "gl_bilerp_chars",      "0" },
    { "r_decals",             "1" },
    { "r_particles_style",    "1" },
    { "r_liquid_quality",     "2" },
    { "r_effects_quality",    "2" },
    { "r_liquid_lightmaps",   "1" },
    { "r_shadowmaps_classic_dlights", "0" },
    { "r_colorPipeline",      "legacy" },
    { "r_depthFade",          "1" },
    { "r_ext_alpha_to_coverage", "0" },
    { "r_motionBlur",         "0" },
    { "r_celShadingSteps",    "0" },
    { "r_celShadingWorld",    "0" },
    { "r_surfaceLightProxies","0" },
    { "r_lighting_mode",      "hybrid" },
    { "r_sun_auto",           "1" },
    { "r_realtime_gi",        "1" },
    { "r_ssao",               "0" },
    { "r_shadow_csm_stable_cascades", "2" },
    { "r_shadow_csm_far_map", "1" },
    { "r_volumetrics",        "0" },
    { "r_volumetric_quality", "0" },
    { "r_pbr",                "1" },
    { "r_parallax",           "0" },
    { "r_ssr",                "0" },
    { "r_contact_shadows",    "0" },
    { "r_light_cookies",      "1" },
    { "r_light_ies",          "0" },
    { "r_coronas",            "0" },
    { "r_pbr_sss",            "0" },
    { "r_pbr_clearcoat",      "0" },
    { "r_weather_wetness",    "0" },
    { "r_portals",            "0" },
    { "r_sky3d",              "2" },
    { "r_shadow_vogel_pcf",   "0" },
    { "r_smoke_lighting",     "0" },
    { "r_reactive_decals",    "0" },
    { "r_hdr_scotopic",       "0" },
    { "r_taa",                "0" },
    { "r_model_subdivision",  "0" },
    { "r_mipStreaming",       "0" },
    { "gl_partstyle",         "0" },
    { "gl_multisamples",      "2" },
    { "gl_waterwarp",         "1" },
    { "gl_polyblend",         "1" },
    { "cl_viewShake",         "1" },
    { "al_reverb",            "1" },
    { "s_alOcclusion",        "1" },
    { "s_alAirAbsorption",    "2.0" },
    { "s_dialogueDucking",    "0.35" },
    { "ui_hud_mode",          "modern" },
    { "ui_reduced_motion",    "0" },
    { "ui_opaque_backing",    "0" },
};

static const preset_cvar_entry_t k_preset_quality[] = {
    { "gl_texturemode",       "GL_LINEAR_MIPMAP_LINEAR" },
    { "gl_anisotropy",        "16" },
    { "r_shadowmaps",         "1" },
    { "r_shadowmap_size",     "1024" },
    { "r_shadow_filter",      "2" },
    { "gl_shadows",           "1" },
    { "r_clustered_lights",   "1" },
    { "gl_bloom",             "1" },
    { "gl_color_correction",  "1" },
    { "r_dof",                "0" },
    { "r_crt",                "0" },
    { "r_signal_ntsc",        "0" },
    { "r_display_lcd",        "0" },
    { "r_display_mono",       "0" },
    { "r_voodoo",             "0" },
    { "r_retro_software",     "0" },
    { "r_psx",                "0" },
    { "r_n64",                "0" },
    { "r_lerpmodels",         "1" },
    { "r_lightmap_saturation","1" },
    { "r_lightmap_nearest",   "0" },
    { "gl_bilerp_pics",       "0" },
    { "gl_bilerp_chars",      "0" },
    { "r_decals",             "1" },
    { "r_particles_style",    "2" },
    { "r_liquid_quality",     "3" },
    { "r_effects_quality",    "3" },
    { "r_liquid_lightmaps",   "1" },
    { "r_shadowmaps_classic_dlights", "1" },
    { "r_colorPipeline",      "linear" },
    { "r_depthFade",          "1" },
    { "r_ext_alpha_to_coverage", "1" },
    { "r_motionBlur",         "0" },
    { "r_celShadingSteps",    "0" },
    { "r_celShadingWorld",    "0" },
    { "r_surfaceLightProxies","1" },
    { "r_lighting_mode",      "hybrid" },
    { "r_sun_auto",           "1" },
    { "r_realtime_gi",        "1" },
    { "r_ssao",               "1" },
    { "r_shadow_csm_stable_cascades", "2" },
    { "r_shadow_csm_far_map", "1" },
    { "r_volumetrics",        "2" },
    { "r_volumetric_quality", "1" },
    { "r_pbr",                "2" },
    { "r_parallax",           "1" },
    { "r_ssr",                "1" },
    { "r_contact_shadows",    "1" },
    { "r_light_cookies",      "1" },
    { "r_light_ies",          "0" },
    { "r_coronas",            "0" },
    { "r_pbr_sss",            "1" },
    { "r_pbr_clearcoat",      "1" },
    { "r_weather_wetness",    "0" },
    { "r_portals",            "0" },
    { "r_sky3d",              "2" },
    { "r_shadow_vogel_pcf",   "1" },
    { "r_smoke_lighting",     "0" },
    { "r_reactive_decals",    "0" },
    { "r_hdr_scotopic",       "0" },
    { "r_taa",                "0" },
    { "r_model_subdivision",  "0" },
    { "r_mipStreaming",       "0" },
    { "gl_partstyle",         "0" },
    { "gl_multisamples",      "4" },
    { "gl_waterwarp",         "1" },
    { "gl_polyblend",         "1" },
    { "cl_viewShake",         "1" },
    { "al_reverb",            "1" },
    { "s_alOcclusion",        "1" },
    { "s_alAirAbsorption",    "2.0" },
    { "s_dialogueDucking",    "0.35" },
    { "ui_hud_mode",          "modern" },
    { "ui_reduced_motion",    "0" },
    { "ui_opaque_backing",    "0" },
};

static const preset_cvar_entry_t k_preset_ultra[] = {
    { "gl_texturemode",       "GL_LINEAR_MIPMAP_LINEAR" },
    { "gl_anisotropy",        "16" },
    { "r_shadowmaps",         "1" },
    { "r_shadowmap_size",     "1024" },
    { "r_shadow_filter",      "3" },
    { "gl_shadows",           "1" },
    { "r_clustered_lights",   "1" },
    { "gl_bloom",             "1" },
    { "gl_color_correction",  "1" },
    { "r_dof",                "1" },
    { "r_crt",                "0" },
    { "r_signal_ntsc",        "0" },
    { "r_display_lcd",        "0" },
    { "r_display_mono",       "0" },
    { "r_voodoo",             "0" },
    { "r_retro_software",     "0" },
    { "r_psx",                "0" },
    { "r_n64",                "0" },
    { "r_lerpmodels",         "1" },
    { "r_lightmap_saturation","1" },
    { "r_lightmap_nearest",   "0" },
    { "gl_bilerp_pics",       "0" },
    { "gl_bilerp_chars",      "0" },
    { "r_decals",             "1" },
    { "r_particles_style",    "2" },
    { "r_liquid_quality",     "4" },
    { "r_effects_quality",    "4" },
    { "r_liquid_lightmaps",   "1" },
    { "r_shadowmaps_classic_dlights", "1" },
    { "r_colorPipeline",      "linear" },
    { "r_depthFade",          "1" },
    { "r_ext_alpha_to_coverage", "1" },
    { "r_motionBlur",         "0" },
    { "r_celShadingSteps",    "0" },
    { "r_celShadingWorld",    "0" },
    { "r_surfaceLightProxies","1" },
    { "r_lighting_mode",      "realtime" },
    { "r_sun_auto",           "1" },
    { "r_realtime_gi",        "2" },
    { "r_ssao",               "2" },
    { "r_shadow_csm_stable_cascades", "2" },
    { "r_shadow_csm_far_map", "1" },
    { "r_volumetrics",        "2" },
    { "r_volumetric_quality", "2" },
    { "r_pbr",                "2" },
    { "r_parallax",           "2" },
    { "r_ssr",                "2" },
    { "r_contact_shadows",    "1" },
    { "r_light_cookies",      "1" },
    { "r_light_ies",          "1" },
    { "r_coronas",            "1" },
    { "r_pbr_sss",            "1" },
    { "r_pbr_clearcoat",      "1" },
    { "r_weather_wetness",    "1" },
    { "r_portals",            "0" },
    { "r_sky3d",              "2" },
    { "r_shadow_vogel_pcf",   "1" },
    { "r_smoke_lighting",     "1" },
    { "r_reactive_decals",    "1" },
    { "r_hdr_scotopic",       "0" },
    { "r_taa",                "0" },
    { "r_model_subdivision",  "0" },
    { "r_mipStreaming",       "0" },
    { "gl_partstyle",         "0" },
    { "gl_multisamples",      "4" },
    { "gl_waterwarp",         "1" },
    { "gl_polyblend",         "1" },
    { "cl_viewShake",         "1" },
    { "al_reverb",            "1" },
    { "s_alOcclusion",        "1" },
    { "s_alAirAbsorption",    "2.0" },
    { "s_dialogueDucking",    "0.35" },
    { "ui_hud_mode",          "modern" },
    { "ui_reduced_motion",    "0" },
    { "ui_opaque_backing",    "0" },
};

#define PRESET_ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))

static const preset_desc_t k_presets[PRESET_COUNT] = {
    {
        PRESET_VANILLA,
        "vanilla",
        "Vanilla / Purist",
        "Authentic 1996-1998 presentation: crisp nearest-mipmap textures, classic HUD, no bloom/DOF/shadowmaps.",
        k_preset_vanilla,
        PRESET_ARRAY_LEN(k_preset_vanilla),
    },
    {
        PRESET_RETRO_CRT,
        "retro_crt",
        "Retro CRT",
        "Purist visual baseline paired with full-screen CRT display filtering and classic HUD.",
        k_preset_retro_crt,
        PRESET_ARRAY_LEN(k_preset_retro_crt),
    },
    {
        PRESET_SOFTWARE,
        "software",
        "Software (1997)",
        "Authentic 1997 ref_soft look: active-game 256-color palette quantization + ordered dither, nearest mipmaps, monochrome lightmaps, 480p virtual grid.",
        k_preset_software,
        PRESET_ARRAY_LEN(k_preset_software),
    },
    {
        PRESET_VERITE,
        "verite",
        "Rendition Verite (1996)",
        "1996 vQuake presentation: crisp 16-bit RGB565 4x4 dither without 3dfx DAC blur, bilinear mipmaps, 480p grid, rich 1.05 contrast.",
        k_preset_verite,
        PRESET_ARRAY_LEN(k_preset_verite),
    },
    {
        PRESET_MYSTIQUE,
        "mystique",
        "Matrox Mystique (1996)",
        "1996-1997 Matrox Mystique presentation: sharp nearest-neighbor point-sampled textures paired with smooth Gouraud lightmaps and crisp 480p RGB565.",
        k_preset_mystique,
        PRESET_ARRAY_LEN(k_preset_mystique),
    },
    {
        PRESET_POWERVR,
        "powervr",
        "PowerVR PCX2 (1997)",
        "1997 PowerVR PCX2 tile-deferred look: crisp 480p bilinear mipmaps, 2x2 RGB565 tile dither without analog DAC blur, and clean 1.12 gamma.",
        k_preset_powervr,
        PRESET_ARRAY_LEN(k_preset_powervr),
    },
    {
        PRESET_VOODOO2,
        "voodoo2",
        "3dfx Voodoo2",
        "1998 3dfx Voodoo2 presentation: bilinear textures, 16-bit RGB565 4x4 dither, 22-bit 4x1 DAC post-filter, and 1.3 RAMDAC gamma.",
        k_preset_voodoo2,
        PRESET_ARRAY_LEN(k_preset_voodoo2),
    },
    {
        PRESET_PSX,
        "psx",
        "PlayStation 1 (PSX)",
        "1999 PlayStation presentation: 240p GTE vertex snapping, affine UV swim, nearest textures, RGB555 Bayer dithering, and stepped model keyframes.",
        k_preset_psx,
        PRESET_ARRAY_LEN(k_preset_psx),
    },
    {
        PRESET_N64,
        "n64",
        "Nintendo 64 (N64)",
        "1999 Nintendo 64 presentation: 3-point barycentric texture filtering, 240p RGB555 Magic Square dither, and VI anti-alias blur.",
        k_preset_n64,
        PRESET_ARRAY_LEN(k_preset_n64),
    },
    {
        PRESET_LOW_POWER,
        "low_power",
        "Low Power",
        "Minimal GPU/VRAM and battery footprint for integrated GPUs, older hardware, and handhelds.",
        k_preset_low_power,
        PRESET_ARRAY_LEN(k_preset_low_power),
    },
    {
        PRESET_COMPETITIVE,
        "competitive",
        "Competitive",
        "Zero visual clutter and lowest latency: bloom/DOF/warp/polyblend off, competitive HUD, instant UI.",
        k_preset_competitive,
        PRESET_ARRAY_LEN(k_preset_competitive),
    },
    {
        PRESET_BALANCED,
        "balanced",
        "Balanced",
        "Modern source-port default: GPU shadowmaps, clustered lights, 8x anisotropy, 2x MSAA, EFX reverb.",
        k_preset_balanced,
        PRESET_ARRAY_LEN(k_preset_balanced),
    },
    {
        PRESET_QUALITY,
        "quality",
        "Quality",
        "High-resolution shadows, 16x anisotropy, 4x MSAA, bloom, color grading, and EFX spatial reverb.",
        k_preset_quality,
        PRESET_ARRAY_LEN(k_preset_quality),
    },
    {
        PRESET_ULTRA,
        "ultra",
        "Ultra / Remastered",
        "Maximum fidelity: PCSS shadows, 16x anisotropy, 4x MSAA, optical bokeh DOF, and full modern effects.",
        k_preset_ultra,
        PRESET_ARRAY_LEN(k_preset_ultra),
    },
};

const preset_desc_t *Presets_GetDesc(experience_preset_t id)
{
    if (id < 0 || id >= PRESET_COUNT)
        return NULL;
    return &k_presets[id];
}

experience_preset_t Presets_FindByKey(const char *key)
{
    if (!key || !*key)
        return PRESET_INVALID;

    if (preset_stricmp(key, "purist") == 0)
        return PRESET_VANILLA;
    if (preset_stricmp(key, "crt") == 0 || preset_stricmp(key, "retro") == 0)
        return PRESET_RETRO_CRT;
    if (preset_stricmp(key, "ref_soft") == 0 || preset_stricmp(key, "soft") == 0 ||
        preset_stricmp(key, "1997") == 0)
        return PRESET_SOFTWARE;
    if (preset_stricmp(key, "rendition") == 0 || preset_stricmp(key, "vquake") == 0 ||
        preset_stricmp(key, "verite1000") == 0)
        return PRESET_VERITE;
    if (preset_stricmp(key, "matrox") == 0)
        return PRESET_MYSTIQUE;
    if (preset_stricmp(key, "pcx2") == 0 || preset_stricmp(key, "videologic") == 0)
        return PRESET_POWERVR;
    if (preset_stricmp(key, "voodoo") == 0 || preset_stricmp(key, "3dfx") == 0 ||
        preset_stricmp(key, "glide") == 0)
        return PRESET_VOODOO2;
    if (preset_stricmp(key, "ps1") == 0 || preset_stricmp(key, "playstation") == 0)
        return PRESET_PSX;
    if (preset_stricmp(key, "nintendo64") == 0)
        return PRESET_N64;
    if (preset_stricmp(key, "min") == 0 || preset_stricmp(key, "minimum") == 0 ||
        preset_stricmp(key, "low") == 0 || preset_stricmp(key, "lowpower") == 0)
        return PRESET_LOW_POWER;
    if (preset_stricmp(key, "perf") == 0 || preset_stricmp(key, "performance") == 0)
        return PRESET_COMPETITIVE;
    if (preset_stricmp(key, "remastered") == 0 || preset_stricmp(key, "max") == 0)
        return PRESET_ULTRA;

    for (int i = 0; i < PRESET_COUNT; i++) {
        if (preset_stricmp(k_presets[i].key, key) == 0 ||
            preset_stricmp(k_presets[i].label, key) == 0) {
            return (experience_preset_t)i;
        }
    }
    return PRESET_INVALID;
}

static fntech2_profile_id_t preset_resolve_profile_id(const char *profile_key)
{
#ifndef FNTECH2_PRESETS_TEST_ONLY
    if (profile_key && profile_key[0]) {
        const fntech2_game_profile_t *p = Com_FindGameProfile(profile_key);
        if (p)
            return p->id;
        return Com_GameCvar_ProfileIdForKey(profile_key);
    }
    return Com_ActiveGameProfileId();
#else
    return Com_GameCvar_ProfileIdForKey(profile_key);
#endif
}

static bool preset_profile_supports_dialogue_ducking(const char *profile_key)
{
    fntech2_profile_id_t pid = preset_resolve_profile_id(profile_key);
    const char *def = Com_GameCvar_DefaultForProfile(pid, false, "s_dialogueDucking", "0.0");
    return def && strcmp(def, "0.0") != 0 && strcmp(def, "0") != 0;
}

static const char *preset_entry_expected_value(experience_preset_t id,
                                               const char *profile_key,
                                               const preset_cvar_entry_t *entry)
{
    if (!entry)
        return NULL;

    /* Dialogue ducking is disabled on profiles that do not utilize spoken dialogue. */
    if (preset_stricmp(entry->cvar_name, "s_dialogueDucking") == 0 &&
        !preset_profile_supports_dialogue_ducking(profile_key)) {
        return "0.0";
    }

    /* Profile-aware authenticity: Balanced honors profile texture-filter policy
     * (all Q1-runtime titles keep crisp pixel-art GL_NEAREST_MIPMAP_LINEAR). */
    if (id == PRESET_BALANCED &&
        preset_stricmp(entry->cvar_name, "gl_texturemode") == 0) {
        fntech2_profile_id_t pid = preset_resolve_profile_id(profile_key);
        return Com_GameCvar_DefaultForProfile(pid, false, "gl_texturemode", entry->value);
    }

    return entry->value;
}

const char *Presets_ExpectedValueForProfile(experience_preset_t id,
                                            const char *profile_key,
                                            const char *cvar_name)
{
    const preset_desc_t *desc = Presets_GetDesc(id);
    if (!desc || !cvar_name)
        return NULL;

    for (size_t i = 0; i < desc->entry_count; i++) {
        if (preset_stricmp(desc->entries[i].cvar_name, cvar_name) == 0) {
            return preset_entry_expected_value(id, profile_key, &desc->entries[i]);
        }
    }
    return NULL;
}

experience_preset_t Presets_AutoDetect(const preset_hw_caps_t *caps)
{
    if (!caps || !caps->observation_valid)
        return PRESET_INVALID;

    if (caps->is_software_or_unknown || !caps->has_shadowmaps)
        return PRESET_LOW_POWER;

    if (caps->is_handheld_or_battery) {
        if (caps->drawable_width >= 2560)
            return PRESET_LOW_POWER;
        return PRESET_BALANCED;
    }

    if (caps->is_discrete_gpu) {
        if (caps->dedicated_vram_mib > 0 && caps->dedicated_vram_mib < 1024)
            return PRESET_LOW_POWER;
        /* Conservatively cap automatic selection at Balanced; players may raise
         * explicitly to Quality or Ultra. */
        return PRESET_BALANCED;
    }

    if (caps->is_integrated_gpu) {
        if (caps->drawable_width >= 2560 || !caps->has_compute_shaders)
            return PRESET_LOW_POWER;
        return PRESET_BALANCED;
    }

    return PRESET_LOW_POWER;
}

bool Presets_ApplyWithHost(experience_preset_t id, const presets_host_t *host)
{
    const preset_desc_t *desc = Presets_GetDesc(id);
    if (!desc || !host || !host->set_cvar)
        return false;

    const char *profile_key = host->get_profile_key ? host->get_profile_key(host->user) : NULL;
    for (size_t i = 0; i < desc->entry_count; i++) {
        const char *name = desc->entries[i].cvar_name;
        const char *val = preset_entry_expected_value(id, profile_key, &desc->entries[i]);
        if (val) {
            host->set_cvar(name, val, host->user);
        }
    }
    host->set_cvar("ui_experience_preset", desc->key, host->user);
    return true;
}

bool Presets_IsRowModifiedWithHost(experience_preset_t base_id,
                                   const char *cvar_name,
                                   const presets_host_t *host)
{
    if (!cvar_name || !host || !host->get_cvar)
        return false;

    const char *profile_key = host->get_profile_key ? host->get_profile_key(host->user) : NULL;
    const char *expected = Presets_ExpectedValueForProfile(base_id, profile_key, cvar_name);
    if (!expected)
        return false;

    const char *current = host->get_cvar(cvar_name, host->user);
    return !preset_values_equal(current, expected);
}

bool Presets_ResetRowWithHost(experience_preset_t base_id,
                              const char *cvar_name,
                              const presets_host_t *host)
{
    if (!cvar_name || !host || !host->set_cvar)
        return false;

    const char *profile_key = host->get_profile_key ? host->get_profile_key(host->user) : NULL;
    const char *expected = Presets_ExpectedValueForProfile(base_id, profile_key, cvar_name);
    if (!expected)
        return false;

    host->set_cvar(cvar_name, expected, host->user);
    return true;
}

bool Presets_AnyRowModifiedWithHost(experience_preset_t base_id,
                                    const presets_host_t *host)
{
    const preset_desc_t *desc = Presets_GetDesc(base_id);
    if (!desc || !host || !host->get_cvar)
        return false;

    const char *profile_key = host->get_profile_key ? host->get_profile_key(host->user) : NULL;
    for (size_t i = 0; i < desc->entry_count; i++) {
        const char *expected = preset_entry_expected_value(base_id, profile_key, &desc->entries[i]);
        if (!expected)
            continue;
        const char *current = host->get_cvar(desc->entries[i].cvar_name, host->user);
        if (!preset_values_equal(current, expected))
            return true;
    }
    return false;
}

static bool preset_is_modern_hud_active(const presets_host_t *host)
{
    if (!host || !host->get_cvar)
        return false;
    const char *be = host->get_cvar("ui_backend", host->user);
    if (be && preset_stricmp(be, "classic") == 0)
        return false;
    const char *v = host->get_cvar("ui_hud_mode", host->user);
    return v && v[0] != '\0' && preset_stricmp(v, "classic") != 0;
}

bool Settings_EvaluateDependencyWithHost(settings_dep_kind_t dep,
                                         const presets_host_t *host,
                                         const char **out_reason)
{
    if (out_reason) *out_reason = "";
    if (!host || !host->get_cvar)
        return true;

    switch (dep) {
    case SETTINGS_DEP_ALWAYS:
        return true;
    case SETTINGS_DEP_SHADOWMAPS: {
        const char *v = host->get_cvar("r_shadowmaps", host->user);
        bool ok = v && atoi(v) != 0;
        if (!ok && out_reason) *out_reason = "Requires Shadow Maps enabled";
        return ok;
    }
    case SETTINGS_DEP_BLOOM: {
        const char *v = host->get_cvar("gl_bloom", host->user);
        bool ok = v && atoi(v) != 0;
        if (!ok && out_reason) *out_reason = "Requires Bloom enabled";
        return ok;
    }
    case SETTINGS_DEP_OPENAL: {
        const char *v = host->get_cvar("s_enable", host->user);
        bool ok = v && atoi(v) >= 2;
        if (!ok && out_reason) *out_reason = "Requires OpenAL sound backend";
        return ok;
    }
    case SETTINGS_DEP_GAMEPAD: {
        const char *v = host->get_cvar("in_gamepad", host->user);
        bool ok = v && atoi(v) != 0;
        if (!ok && out_reason) *out_reason = "Requires Gamepad input enabled";
        return ok;
    }
    case SETTINGS_DEP_MODERN_HUD: {
        bool ok = preset_is_modern_hud_active(host);
        if (!ok && out_reason) *out_reason = "Active only with Modern, Minimal, or Competitive HUD";
        return ok;
    }
    case SETTINGS_DEP_CLASSIC_HUD: {
        bool ok = !preset_is_modern_hud_active(host);
        if (!ok && out_reason) *out_reason = "Applies to Classic retail HUD only";
        return ok;
    }
    case SETTINGS_DEP_CLASSIC_CROSSHAIR: {
        const char *v = host->get_cvar("cl_crosshair_vector", host->user);
        bool ok = !v || !v[0] || atoi(v) == 0;
        if (!ok && out_reason) *out_reason = "Disabled while Procedural Vector Crosshair is active";
        return ok;
    }
    case SETTINGS_DEP_VECTOR_CROSSHAIR: {
        const char *v = host->get_cvar("cl_crosshair_vector", host->user);
        bool ok = v && atoi(v) > 0;
        if (!ok && out_reason) *out_reason = "Requires Procedural Vector Crosshair enabled";
        return ok;
    }
    case SETTINGS_DEP_WEAPON_BAR: {
        const char *v = host->get_cvar("cl_weapon_bar", host->user);
        bool ok = v && atoi(v) > 0;
        if (!ok && out_reason) *out_reason = "Requires Weapon Bar enabled";
        return ok;
    }
    case SETTINGS_DEP_CHATHUD: {
        const char *v = host->get_cvar("scr_chathud", host->user);
        bool ok = v && atoi(v) > 0;
        if (!ok && out_reason) *out_reason = "Requires Dedicated Chat HUD enabled";
        return ok;
    }
    case SETTINGS_DEP_RETAINED_CHAT: {
        bool modern = preset_is_modern_hud_active(host);
        const char *cm = host->get_cvar("ui_chat_mode", host->user);
        bool ok = modern && (!cm || !cm[0] || atoi(cm) == 1);
        if (!ok && out_reason) *out_reason = "Requires Retained HUD and Retained Chat Feed enabled";
        return ok;
    }
    case SETTINGS_DEP_VULKAN_COMPILED: {
        bool ok = host->vulkan_compiled ? host->vulkan_compiled(host->user) : true;
        if (!ok && out_reason) *out_reason = "Vulkan backend not compiled into this build";
        return ok;
    }
    case SETTINGS_DEP_RES_SCALE_ENABLED: {
        const char *v = host->get_cvar("r_resolutionscale", host->user);
        bool ok = v && atoi(v) != 0;
        if (!ok && out_reason) *out_reason = "Requires Resolution Scaling enabled";
        return ok;
    }
    case SETTINGS_DEP_WINDOWED: {
        const char *v = host->get_cvar("vid_fullscreen", host->user);
        int mode = v ? atoi(v) : 0;
        bool ok = (mode == 0);
        if (!ok && out_reason) *out_reason = "Available in Windowed mode";
        return ok;
    }
    case SETTINGS_DEP_EXCLUSIVE_FULLSCREEN: {
        const char *v = host->get_cvar("vid_fullscreen", host->user);
        int mode = v ? atoi(v) : 0;
        bool ok = (mode >= 2);
        if (!ok && out_reason) *out_reason = "Available in Exclusive Fullscreen mode";
        return ok;
    }
    case SETTINGS_DEP_RESOLUTION_SELECTABLE: {
        const char *v = host->get_cvar("vid_fullscreen", host->user);
        int mode = v ? atoi(v) : 0;
        bool ok = (mode == 0 || mode >= 2);
        if (!ok && out_reason) *out_reason = "Borderless Fullscreen uses native desktop resolution";
        return ok;
    }
    case SETTINGS_DEP_MOTION_BLUR: {
        const char *v = host->get_cvar("r_motionBlur", host->user);
        bool ok = v && atoi(v) > 0;
        if (!ok && out_reason) *out_reason = "Requires Camera Motion Blur enabled";
        return ok;
    }
    case SETTINGS_DEP_DIALOGUE_DUCKING: {
        const char *profile_key = host->get_profile_key ? host->get_profile_key(host->user) : NULL;
        bool ok = preset_profile_supports_dialogue_ducking(profile_key);
        if (!ok && out_reason) *out_reason = "Not used by this game";
        return ok;
    }
    default:
        return true;
    }
}

void SettingsTx_Init(settings_tx_t *tx)
{
    if (!tx) return;
    memset(tx, 0, sizeof(*tx));
    tx->timeout_ms = SETTINGS_REVERT_TIMEOUT_MS;
}

bool SettingsTx_Stage(settings_tx_t *tx,
                      const char *cvar_name,
                      const char *new_value,
                      bool requires_vid_restart,
                      bool requires_snd_restart,
                      const presets_host_t *host)
{
    if (!tx || !cvar_name || !*cvar_name || !new_value || !host || !host->get_cvar)
        return false;

    if (tx->awaiting_confirm)
        return false; /* Must confirm or revert pending apply before re-staging */

    for (size_t i = 0; i < tx->count; i++) {
        if (preset_stricmp(tx->entries[i].cvar_name, cvar_name) == 0) {
            preset_strlcpy(tx->entries[i].new_value, new_value, sizeof(tx->entries[i].new_value));
            tx->entries[i].requires_vid_restart |= requires_vid_restart;
            tx->entries[i].requires_snd_restart |= requires_snd_restart;
            tx->active = true;
            return true;
        }
    }

    if (tx->count >= SETTINGS_TX_MAX_ENTRIES)
        return false;

    const char *cur = host->get_cvar(cvar_name, host->user);
    settings_tx_entry_t *e = &tx->entries[tx->count++];
    preset_strlcpy(e->cvar_name, cvar_name, sizeof(e->cvar_name));
    preset_strlcpy(e->old_value, cur ? cur : "", sizeof(e->old_value));
    preset_strlcpy(e->new_value, new_value, sizeof(e->new_value));
    e->requires_vid_restart = requires_vid_restart;
    e->requires_snd_restart = requires_snd_restart;
    tx->active = true;
    return true;
}

bool SettingsTx_Apply(settings_tx_t *tx,
                      uint64_t now_ms,
                      const presets_host_t *host)
{
    if (!tx || !tx->active || tx->count == 0 || !host || !host->set_cvar)
        return false;

    bool vid_restart = false;
    bool snd_restart = false;
    bool any_changed = false;

    for (size_t i = 0; i < tx->count; i++) {
        const settings_tx_entry_t *e = &tx->entries[i];
        if (!preset_values_equal(e->old_value, e->new_value)) {
            host->set_cvar(e->cvar_name, e->new_value, host->user);
            any_changed = true;
            if (e->requires_vid_restart) vid_restart = true;
            if (e->requires_snd_restart) snd_restart = true;
        }
    }

    if (!any_changed) {
        SettingsTx_Init(tx);
        return false;
    }

    if (host->exec_cmd) {
        if (vid_restart)
            host->exec_cmd("vid_restart fast\n", host->user);
        if (snd_restart)
            host->exec_cmd("snd_restart\n", host->user);
    }

    if (vid_restart) {
        tx->awaiting_confirm = true;
        tx->applied_time_ms = now_ms;
        if (tx->timeout_ms == 0)
            tx->timeout_ms = SETTINGS_REVERT_TIMEOUT_MS;
    } else {
        SettingsTx_Init(tx);
    }
    return true;
}

bool SettingsTx_Revert(settings_tx_t *tx, const presets_host_t *host)
{
    if (!tx || tx->count == 0)
        return false;

    /* Staged-only changes were never applied to live cvars or subsystems;
     * discard them without triggering a disruptive vid_restart / snd_restart. */
    if (!tx->awaiting_confirm) {
        SettingsTx_Init(tx);
        return true;
    }

    if (!host || !host->set_cvar)
        return false;

    bool vid_restart = false;
    bool snd_restart = false;

    for (size_t i = 0; i < tx->count; i++) {
        const settings_tx_entry_t *e = &tx->entries[i];
        host->set_cvar(e->cvar_name, e->old_value, host->user);
        if (e->requires_vid_restart) vid_restart = true;
        if (e->requires_snd_restart) snd_restart = true;
    }

    if (host->exec_cmd) {
        if (vid_restart)
            host->exec_cmd("vid_restart fast\n", host->user);
        if (snd_restart)
            host->exec_cmd("snd_restart\n", host->user);
    }

    SettingsTx_Init(tx);
    return true;
}

bool SettingsTx_Tick(settings_tx_t *tx,
                     uint64_t now_ms,
                     const presets_host_t *host)
{
    if (!tx || !tx->awaiting_confirm)
        return false;

    if (now_ms >= tx->applied_time_ms &&
        (now_ms - tx->applied_time_ms) >= tx->timeout_ms) {
        return SettingsTx_Revert(tx, host);
    }
    return false;
}

void SettingsTx_Confirm(settings_tx_t *tx)
{
    if (!tx) return;
    SettingsTx_Init(tx);
}

uint32_t SettingsTx_RemainingSeconds(const settings_tx_t *tx, uint64_t now_ms)
{
    if (!tx || !tx->awaiting_confirm)
        return 0;
    if (now_ms <= tx->applied_time_ms)
        return (uint32_t)((tx->timeout_ms + 999ULL) / 1000ULL);
    uint64_t elapsed = now_ms - tx->applied_time_ms;
    if (elapsed >= tx->timeout_ms)
        return 0;
    return (uint32_t)((tx->timeout_ms - elapsed + 999ULL) / 1000ULL);
}

#ifndef FNTECH2_PRESETS_TEST_ONLY

static cvar_t *ui_experience_preset;
static settings_tx_t g_display_tx;
static bool g_applying_preset;

static const char *engine_get_cvar(const char *name, void *user)
{
    (void)user;
    cvar_t *v = Cvar_FindVar(name);
    return v ? v->string : "";
}

static void engine_set_cvar(const char *name, const char *value, void *user)
{
    (void)user;
    cvar_t *var = Cvar_Get(name, value, 0);
    if (var && !(var->flags & CVAR_NOARCHIVEMASK)) {
        var->flags |= CVAR_ARCHIVE;
    }
    Cvar_SetByVar(var, value, FROM_CONSOLE);
}

static void engine_exec_cmd(const char *cmd, void *user)
{
    (void)user;
    Cbuf_AddText(&cmd_buffer, cmd);
}

static const char *engine_get_profile(void *user)
{
    (void)user;
    const fntech2_game_profile_t *p = Com_ActiveGameProfile();
    return (p && p->key) ? p->key : "q2";
}

static bool engine_vulkan_compiled(void *user)
{
    (void)user;
    return R_VulkanCompiledIn();
}

static presets_host_t engine_presets_host(void)
{
    presets_host_t h;
    h.get_cvar = engine_get_cvar;
    h.set_cvar = engine_set_cvar;
    h.exec_cmd = engine_exec_cmd;
    h.get_profile_key = engine_get_profile;
    h.vulkan_compiled = engine_vulkan_compiled;
    h.user = NULL;
    return h;
}

static preset_hw_caps_t engine_observe_hw(void)
{
    preset_hw_caps_t caps;
    memset(&caps, 0, sizeof(caps));

    r_hw_info_t info;
    const bool has_hw = R_GetHardwareInfo(&info) && info.valid;

    caps.observation_valid = has_hw && (r_config.width > 0 && r_config.height > 0);
    caps.renderer_is_vulkan = has_hw ? info.is_vulkan : R_IsVulkan();
    caps.has_shadowmaps = R_SupportsPerPixelLighting() || caps.renderer_is_vulkan;
    caps.has_compute_shaders = has_hw ? info.compute_supported : false;
    caps.drawable_width = r_config.width;
    caps.drawable_height = r_config.height;

    if (!has_hw) {
        caps.is_software_or_unknown = true;
        return caps;
    }

    caps.dedicated_vram_mib = info.dedicated_vram_mib;
    switch (info.gpu_class) {
    case R_GPU_CLASS_DISCRETE:
        caps.is_discrete_gpu = true;
        break;
    case R_GPU_CLASS_INTEGRATED:
        caps.is_integrated_gpu = true;
        break;
    case R_GPU_CLASS_SOFTWARE:
    case R_GPU_CLASS_VIRTUAL:
    case R_GPU_CLASS_UNKNOWN:
    default:
        caps.is_software_or_unknown = true;
        break;
    }
    return caps;
}

experience_preset_t Presets_GetSelected(void)
{
    if (!ui_experience_preset)
        return PRESET_BALANCED;
    experience_preset_t id = Presets_FindByKey(ui_experience_preset->string);
    return id != PRESET_INVALID ? id : PRESET_BALANCED;
}

bool Presets_Apply(experience_preset_t id)
{
    if (g_applying_preset)
        return false;
    g_applying_preset = true;
    presets_host_t h = engine_presets_host();
    bool ok = Presets_ApplyWithHost(id, &h);
    g_applying_preset = false;
    return ok;
}

bool Presets_IsRowModified(const char *cvar_name)
{
    presets_host_t h = engine_presets_host();
    return Presets_IsRowModifiedWithHost(Presets_GetSelected(), cvar_name, &h);
}

bool Presets_ResetRow(const char *cvar_name)
{
    presets_host_t h = engine_presets_host();
    return Presets_ResetRowWithHost(Presets_GetSelected(), cvar_name, &h);
}

bool Presets_IsCustom(void)
{
    presets_host_t h = engine_presets_host();
    return Presets_AnyRowModifiedWithHost(Presets_GetSelected(), &h);
}

bool Presets_RunAutoDetect(experience_preset_t *out_preset)
{
    preset_hw_caps_t caps = engine_observe_hw();
    experience_preset_t rec = Presets_AutoDetect(&caps);
    if (rec == PRESET_INVALID)
        return false;
    if (out_preset) *out_preset = rec;
    return Presets_Apply(rec);
}

bool Settings_IsRowEnabled(settings_dep_kind_t dep, const char **out_reason)
{
    presets_host_t h = engine_presets_host();
    return Settings_EvaluateDependencyWithHost(dep, &h, out_reason);
}

settings_tx_t *Presets_GetDisplayTx(void)
{
    return &g_display_tx;
}

bool Presets_StageDisplayChange(const char *cvar_name, const char *new_value,
                                bool requires_vid_restart, bool requires_snd_restart)
{
    presets_host_t h = engine_presets_host();
    return SettingsTx_Stage(&g_display_tx, cvar_name, new_value,
                            requires_vid_restart, requires_snd_restart, &h);
}

bool Presets_ApplyDisplayChanges(void)
{
    presets_host_t h = engine_presets_host();
    return SettingsTx_Apply(&g_display_tx, Sys_Microseconds() / 1000ULL, &h);
}

void Presets_ConfirmDisplayChanges(void)
{
    SettingsTx_Confirm(&g_display_tx);
}

bool Presets_RevertDisplayChanges(void)
{
    presets_host_t h = engine_presets_host();
    return SettingsTx_Revert(&g_display_tx, &h);
}

static void Cmd_Preset_f(void)
{
    if (Cmd_Argc() < 2 || !Q_stricmp(Cmd_Argv(1), "list")) {
        experience_preset_t cur = Presets_GetSelected();
        bool custom = Presets_IsCustom();
        Com_Printf("Active experience preset: %s%s\n",
                   Presets_GetDesc(cur)->label, custom ? " (Custom)" : "");
        for (int i = 0; i < PRESET_COUNT; i++) {
            const preset_desc_t *d = Presets_GetDesc((experience_preset_t)i);
            Com_Printf("  %-12s - %s: %s\n", d->key, d->label, d->description);
        }
        Com_Printf("Usage: preset <key|autodetect|list>\n");
        return;
    }

    const char *arg = Cmd_Argv(1);
    if (!Q_stricmp(arg, "autodetect") || !Q_stricmp(arg, "auto")) {
        experience_preset_t rec = PRESET_INVALID;
        if (Presets_RunAutoDetect(&rec)) {
            Com_Printf("Auto-detected and applied preset: %s\n",
                       Presets_GetDesc(rec)->label);
        } else {
            Com_WPrintf("preset autodetect: hardware capabilities unavailable; no settings changed.\n");
        }
        return;
    }

    experience_preset_t id = Presets_FindByKey(arg);
    if (id == PRESET_INVALID) {
        Com_Printf("Unknown preset '%s'. Run 'preset list' for valid names.\n", arg);
        return;
    }
    if (Presets_Apply(id)) {
        Com_Printf("Applied experience preset: %s\n", Presets_GetDesc(id)->label);
    }
}

static void Cmd_SettingsConfirm_f(void)
{
    if (!g_display_tx.awaiting_confirm) {
        Com_Printf("No pending display settings confirmation.\n");
        return;
    }
    Presets_ConfirmDisplayChanges();
    Com_Printf("Display settings confirmed.\n");
}

static void Cmd_SettingsRevert_f(void)
{
    if (!g_display_tx.active && !g_display_tx.awaiting_confirm) {
        Com_Printf("No pending display settings to revert.\n");
        return;
    }
    Presets_RevertDisplayChanges();
    Com_Printf("Display settings reverted.\n");
}

static const cmdreg_t c_presets[] = {
    { "preset", Cmd_Preset_f },
    { "settings_confirm", Cmd_SettingsConfirm_f },
    { "settings_revert", Cmd_SettingsRevert_f },
    { NULL, NULL }
};

static void ui_experience_preset_changed(cvar_t *self)
{
    if (g_applying_preset || !self || !self->string[0])
        return;
    experience_preset_t id = Presets_FindByKey(self->string);
    if (id != PRESET_INVALID) {
        Presets_Apply(id);
    }
}

void Presets_Init(void)
{
    SettingsTx_Init(&g_display_tx);
    ui_experience_preset = Cvar_Get("ui_experience_preset", "balanced", CVAR_ARCHIVE);
    ui_experience_preset->changed = ui_experience_preset_changed;
    Cmd_Register(c_presets);
}

void Presets_Shutdown(void)
{
    if (ui_experience_preset)
        ui_experience_preset->changed = NULL;
    Cmd_Deregister(c_presets);
    SettingsTx_Init(&g_display_tx);
}

void Presets_Frame(uint64_t now_ms)
{
    if (g_display_tx.awaiting_confirm) {
        presets_host_t h = engine_presets_host();
        if (SettingsTx_Tick(&g_display_tx, now_ms, &h)) {
            Com_WPrintf("Display settings timed out without confirmation and were reverted.\n");
        }
    }
}

#endif /* !FNTECH2_PRESETS_TEST_ONLY */
