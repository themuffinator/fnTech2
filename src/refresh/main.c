/*
Copyright (C) 2003-2006 Andrey Nazarov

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

/*
 * gl_main.c
 *
 */

#include "gl.h"
#include "sky3d_gl.h"
#include "common/aspect.h"
#include "common/game_profile.h"
#include "common/mem_budget.h"
#include "common/relight.h"
#include "q1/q1_client.h"
#include "renderer/asset_residency.h"
#include "renderer/blue_noise.h"
#include "renderer/decals.h"
#include "renderer/dof_params.h"
#include "renderer/fx_atlas.h"
#include "renderer/light_cookies.h"
#include "renderer/liquids.h"
#include "renderer/load_profiler.h"
#include "renderer/map_lights.h"
#include "renderer/material.h"
#include "renderer/menu_blur.h"
#include "renderer/planar_reflect.h"
#include "renderer/portals.h"
#include "renderer/render_scale.h"
#include "renderer/shadow_frontend.h"
#include "renderer/ssr.h"
#include "renderer/taa.h"
#include "renderer/cvar_sync.h"
#include "system/system.h"

glRefdef_t glr;
glStatic_t gl_static;
glConfig_t gl_config;
statCounters_t c;

entity_t gl_world;

static shadow_frontend_state_t *gl_shadow_frontend;
static shadow_frontend_cvars_t gl_shadow_frontend_cvars;
static bool gl_shadow_frontend_cvars_registered;
static glDebugGroup_t gl_frame_debug_group;

static void GL_ShadowAddPointToBounds(const vec3_t point, vec3_t mins,
                                      vec3_t maxs) {
  for (int i = 0; i < 3; i++) {
    if (point[i] < mins[i]) {
      mins[i] = point[i];
    }
    if (point[i] > maxs[i]) {
      maxs[i] = point[i];
    }
  }
}

static bool GL_ShadowResolveCasterBounds(void *userdata, const entity_t *ent,
                                         const bsp_t *world_bsp,
                                         vec3_t local_mins,
                                         vec3_t local_maxs) {
  (void)userdata;
  if (!ent) {
    return false;
  }

  if (ent->model & BIT(31)) {
    int model_index = ~ent->model;
    if (!world_bsp || !world_bsp->models || model_index < 1 ||
        model_index >= world_bsp->nummodels) {
      return false;
    }

    const mmodel_t *model = &world_bsp->models[model_index];
    VectorCopy(model->mins, local_mins);
    VectorCopy(model->maxs, local_maxs);
    return true;
  }

  const model_t *model = MOD_ForHandle(ent->model);
  if (!model || model->type != MOD_ALIAS || !model->frames ||
      model->numframes <= 0) {
    return false;
  }

  unsigned frame = ent->frame;
  unsigned oldframe = ent->oldframe;
  if (glr.fd.extended) {
    frame %= (unsigned)model->numframes;
    oldframe %= (unsigned)model->numframes;
  } else {
    if (frame >= (unsigned)model->numframes) {
      frame = 0;
    }
    if (oldframe >= (unsigned)model->numframes) {
      oldframe = frame;
    }
  }

  ClearBounds(local_mins, local_maxs);
  GL_ShadowAddPointToBounds(model->frames[frame].bounds[0], local_mins,
                            local_maxs);
  GL_ShadowAddPointToBounds(model->frames[frame].bounds[1], local_mins,
                            local_maxs);
  if (oldframe != frame || ent->backlerp > 0.0f) {
    GL_ShadowAddPointToBounds(model->frames[oldframe].bounds[0], local_mins,
                              local_maxs);
    GL_ShadowAddPointToBounds(model->frames[oldframe].bounds[1], local_mins,
                              local_maxs);
  }
  return true;
}

static const char *GL_ShadowModelName(void *userdata, qhandle_t model_handle,
                                      const bsp_t *world_bsp) {
  (void)userdata;
  (void)world_bsp;
  if (!model_handle || (model_handle & BIT(31))) {
    return "";
  }
  const model_t *model = MOD_ForHandle(model_handle);
  return model ? model->name : "";
}

static shadow_backend_ops_t gl_shadow_backend_ops = {
    .backend_name = "opengl",
    .supports_depth_compare_pages = true,
    .supports_moment_pages = true,
    .supports_cube_array_pages = false,
    .supports_array_2d_pages = true,
    .max_pages = GL_SHADOW_MAX_PAGES_UBO,
    .max_resolution = 1024,
    .userdata = NULL,
    .begin_frame = GL_Shadow_BeginFrame,
    .resolve_caster_bounds = GL_ShadowResolveCasterBounds,
    .model_name = GL_ShadowModelName,
    .ensure_page = GL_Shadow_EnsurePage,
    .render_view = GL_Shadow_RenderView,
    .end_frame = GL_Shadow_EndFrame,
    .describe_materialization = GL_Shadow_DescribeMaterialization,
};

static int gl_leaf_count;
static int gl_leaf_maxcount;
static const mleaf_t **gl_leaf_list;
static const vec_t *gl_leaf_mins;
static const vec_t *gl_leaf_maxs;
static const mnode_t *gl_leaf_topnode;

static void GL_BoxLeafs_r(const mnode_t *node) {
  while (node->plane) {
    box_plane_t side = BoxOnPlaneSideFast(gl_leaf_mins, gl_leaf_maxs, node->plane);
    if (side == BOX_INFRONT) {
      node = node->children[0];
    } else if (side == BOX_BEHIND) {
      node = node->children[1];
    } else {
      if (!gl_leaf_topnode)
        gl_leaf_topnode = node;
      GL_BoxLeafs_r(node->children[0]);
      node = node->children[1];
    }
  }

  if (gl_leaf_count < gl_leaf_maxcount)
    gl_leaf_list[gl_leaf_count++] = (const mleaf_t *)node;
}

static q_unused int GL_BoxLeafs_headnode(const vec3_t mins, const vec3_t maxs,
                                         const mleaf_t **list, int listsize,
                                         const mnode_t *headnode) {
  gl_leaf_list = list;
  gl_leaf_count = 0;
  gl_leaf_maxcount = listsize;
  gl_leaf_mins = mins;
  gl_leaf_maxs = maxs;
  gl_leaf_topnode = NULL;

  GL_BoxLeafs_r(headnode);

  return gl_leaf_count;
}

unsigned r_registration_sequence;

// regular variables
cvar_t *gl_partscale;
cvar_t *gl_partstyle;
cvar_t *gl_beamstyle;
cvar_t *gl_celshading;
cvar_t *gl_dotshading;
cvar_t *gl_shadows;
cvar_t *gl_modulate;
cvar_t *gl_modulate_world;
cvar_t *gl_coloredlightmaps;
cvar_t *r_lightmap_saturation;
cvar_t *gl_lightmap_bits;
cvar_t *r_overBrightBits;
cvar_t *r_mapOverBrightBits;
cvar_t *r_mapOverBrightCap;
cvar_t *gl_brightness;
cvar_t *r_lightmap_brightness;
cvar_t *gl_dynamic;
cvar_t *r_gpu_lightstyles;
cvar_t *r_entity_sort;
cvar_t *r_gl_instancing;
cvar_t *r_gl_mdi;
cvar_t *r_gpu_cull;
cvar_t *gl_dlight_falloff;
cvar_t *gl_modulate_entities;
cvar_t *gl_glowmap_intensity;
cvar_t *gl_flarespeed;
cvar_t *gl_fontshadow;
cvar_t *gl_shaders;
#if USE_MD5
cvar_t *gl_md5_load;
cvar_t *gl_md5_use;
cvar_t *gl_md5_distance;
#endif
cvar_t *gl_damageblend_frac;
cvar_t *gl_waterwarp;
cvar_t *gl_warp_refraction;
cvar_t *gl_fog;
cvar_t *gl_bloom;
cvar_t *gl_bloom_iterations;
cvar_t *gl_bloom_downscale;
cvar_t *gl_bloom_firefly;
cvar_t *gl_bloom_levels;
cvar_t *gl_bloom_threshold;
cvar_t *gl_bloom_knee;
cvar_t *gl_bloom_intensity;
cvar_t *gl_bloom_saturation;
cvar_t *gl_bloom_scene_saturation;
cvar_t *gl_color_correction;
cvar_t *gl_color_brightness;
cvar_t *gl_color_contrast;
cvar_t *gl_color_saturation;
cvar_t *gl_color_tint;
cvar_t *gl_color_split_shadows;
cvar_t *gl_color_split_highlights;
cvar_t *gl_color_split_strength;
cvar_t *gl_color_split_balance;
cvar_t *gl_color_lut;
cvar_t *gl_color_lut_intensity;
cvar_t *gl_hdr;
cvar_t *gl_hdr_tonemap;
cvar_t *gl_hdr_exposure;
cvar_t *gl_hdr_white;
cvar_t *gl_hdr_gamma;
cvar_t *gl_hdr_auto;
cvar_t *gl_hdr_auto_min;
cvar_t *gl_hdr_auto_max;
cvar_t *gl_hdr_auto_speed;
/* REND-09: Linear HDR & Display Color Management */
cvar_t *r_colorPipeline;
cvar_t *r_outputBackend;
cvar_t *r_hdrDisplay;
cvar_t *r_hdrOutputPaperWhite;
cvar_t *r_hdrOutputMaxNits;
cvar_t *r_hdrOutputCalibration;
cvar_t *r_outputDither;
cvar_t *r_gamma_ui;
/* REND-08: Modern Presentation & Visibility Suite */
cvar_t *r_depthFade;
cvar_t *r_depthFadeScale;
cvar_t *r_ext_alpha_to_coverage;
cvar_t *r_liquid;
cvar_t *r_liquidRipples;
cvar_t *r_underwater;
cvar_t *r_motionBlur;
cvar_t *r_motionBlurStrength;
cvar_t *r_motionBlurMax;
cvar_t *r_celShadingSteps;
cvar_t *r_celShadingWeaponScale;
cvar_t *r_celShadingWorld;
cvar_t *r_surfaceLightProxies;

static r_exposure_guard_t gl_exposure_guard;
static r_underwater_state_t gl_uw_state;
static r_motion_blur_state_t gl_mb_state;
static int32_t gl_color_pipeline_modified = 0;
static int32_t gl_depth_fade_modified = 0;
static int32_t gl_cel_world_modified = 0;
static int32_t gl_hdr_cal_modified = 0;
cvar_t *gl_swapinterval;
static cvar_t *r_vsync;
static cvar_t *gl_multisamples;
static cvar_t *r_multisamples;
static cvar_t *gl_render_tier;
cvar_t *r_dof;
cvar_t *r_dof_allow_stencil;
cvar_t *r_dofBlurRange;
cvar_t *r_dofFocusDistance;
cvar_t *r_dofFocusRange;
cvar_t *r_crt;
cvar_t *r_crt_amount;
cvar_t *r_crt_scanline_strength;
cvar_t *r_crt_mask_strength;
cvar_t *r_crt_curvature;
cvar_t *r_crt_chromatic;
cvar_t *r_signal_ntsc;
cvar_t *r_signal_ntsc_strength;
cvar_t *r_display_lcd;
cvar_t *r_display_lcd_grid;
cvar_t *r_display_lcd_ghosting;
cvar_t *r_display_mono;
cvar_t *r_display_mono_persistence;
cvar_t *r_voodoo;
cvar_t *r_voodoo_dither;
cvar_t *r_voodoo_filter;
cvar_t *r_voodoo_gamma;
cvar_t *r_voodoo_res_height;
cvar_t *r_retro_software;
cvar_t *r_retro_software_palette;
cvar_t *r_retro_software_dither;
cvar_t *r_retro_software_res_height;
cvar_t *r_psx;
cvar_t *r_psx_snap;
cvar_t *r_psx_affine;
cvar_t *r_psx_dither;
cvar_t *r_psx_res_height;
cvar_t *r_n64;
cvar_t *r_n64_3point;
cvar_t *r_n64_vi_blur;
cvar_t *r_n64_dither;
cvar_t *r_n64_res_height;
cvar_t *r_lerpmodels;
static cvar_t *r_overBrightBits_legacy;
static cvar_t *r_mapOverBrightBits_legacy;
static cvar_t *r_mapOverBrightCap_legacy;
static cvar_t *r_dofBlurRange_legacy;
static cvar_t *r_dofFocusDistance_legacy;
static cvar_t *r_dofFocusRange_legacy;
static cvar_t *r_crt_legacy;
static cvar_t *r_crt_amount_legacy;
static cvar_t *r_crt_scanline_strength_legacy;
static cvar_t *r_crt_mask_strength_legacy;
static cvar_t *r_crt_curvature_legacy;
static cvar_t *r_crt_chromatic_legacy;
static cvar_t *r_voodoo_legacy;
static cvar_t *r_retro_software_legacy;
static cvar_t *r_psx_legacy;
cvar_t *r_resolutionscale;
cvar_t *r_resolutionscale_aggressive;
cvar_t *r_resolutionscale_filter;
cvar_t *r_resolutionscale_fixedscale_h;
cvar_t *r_resolutionscale_fixedscale_w;
cvar_t *r_resolutionscale_gooddrawtime;
cvar_t *r_resolutionscale_increasespeed;
cvar_t *r_resolutionscale_lowerspeed;
cvar_t *r_resolutionscale_numframesbeforelowering;
cvar_t *r_resolutionscale_numframesbeforeraising;
cvar_t *r_resolutionscale_targetdrawtime;
cvar_t *gl_resolution_scale;

// development variables
cvar_t *gl_znear;
cvar_t *gl_zfix;
cvar_t *r_lightmap_nearest;
cvar_t *r_particles_style;
cvar_t *r_caustics;
cvar_t *r_reflectivewater;
cvar_t *r_reflectivewater_scale;
cvar_t *gl_drawworld;
cvar_t *gl_drawentities;
cvar_t *gl_drawsky;
cvar_t *r_fastsky;
cvar_t *gl_draworder;
cvar_t *gl_showtris;
cvar_t *gl_showorigins;
cvar_t *gl_showtearing;
cvar_t *gl_showbloom;
#if USE_DEBUG
cvar_t *gl_showscrap;
cvar_t *gl_nobind;
cvar_t *gl_novbo;
cvar_t *gl_test;
#endif
cvar_t *gl_cull_nodes;
cvar_t *gl_cull_models;
cvar_t *gl_showcull;
cvar_t *gl_clear;
cvar_t *gl_clearcolor;
cvar_t *gl_finish;
cvar_t *gl_persistent_buffers;
cvar_t *gl_novis;
cvar_t *gl_lockpvs;
cvar_t *gl_lightmap;
cvar_t *r_lightmap;
cvar_t *gl_fullbright;
cvar_t *gl_vertexlight;
cvar_t *gl_lightgrid;
cvar_t *r_lightgrid;
cvar_t *gl_polyblend;
static cvar_t *r_polyblend;
static cvar_t *gl_doublelight_entities;
cvar_t *gl_showerrors;
cvar_t *gl_damageblend_frac;

int32_t gl_shaders_modified;

typedef struct {
  cvar_t **primary;
  cvar_t **legacy;
} r_cvar_alias_t;

static r_cvar_alias_t r_cvar_aliases[] = {
    {&r_overBrightBits, &r_overBrightBits_legacy},
    {&r_mapOverBrightBits, &r_mapOverBrightBits_legacy},
    {&r_mapOverBrightCap, &r_mapOverBrightCap_legacy},
    {&r_dofBlurRange, &r_dofBlurRange_legacy},
    {&r_dofFocusDistance, &r_dofFocusDistance_legacy},
    {&r_dofFocusRange, &r_dofFocusRange_legacy},
    {&r_crt, &r_crt_legacy},
    {&r_crt_amount, &r_crt_amount_legacy},
    {&r_crt_scanline_strength, &r_crt_scanline_strength_legacy},
    {&r_crt_mask_strength, &r_crt_mask_strength_legacy},
    {&r_crt_curvature, &r_crt_curvature_legacy},
    {&r_crt_chromatic, &r_crt_chromatic_legacy},
    {&r_voodoo, &r_voodoo_legacy},
    {&r_retro_software, &r_retro_software_legacy},
    {&r_psx, &r_psx_legacy},
};

static void r_cvar_alias_register(void) {
  for (size_t i = 0; i < q_countof(r_cvar_aliases); i++) {
    r_cvar_alias_t *pair = &r_cvar_aliases[i];
    R_CvarSync_Register(*pair->primary, *pair->legacy, NULL);
  }
}

static void r_cvar_alias_unregister(void) {
  for (size_t i = 0; i < q_countof(r_cvar_aliases); i++) {
    r_cvar_alias_t *pair = &r_cvar_aliases[i];
    R_CvarSync_Unregister(*pair->primary, *pair->legacy);
  }
}

static float gl_resolutionscale_current_w = 1.0f;
static float gl_resolutionscale_current_h = 1.0f;
static float gl_resolutionscale_session_draw_ms = 0.0f;
static unsigned gl_resolutionscale_draw_samples = 0;
static uint64_t gl_resolutionscale_last_gpu_sample_id = 0;
static int gl_resolutionscale_good_frames = 0;
static int gl_resolutionscale_bad_frames = 0;
static int gl_resolutionscale_last_mode = -1;
static int gl_resolutionscale_last_width = 0;
static int gl_resolutionscale_last_height = 0;
static vec3_t gl_color_tint_value = {1.0f, 1.0f, 1.0f};
static vec3_t gl_color_split_shadow_value = {1.0f, 1.0f, 1.0f};
static vec3_t gl_color_split_highlight_value = {1.0f, 1.0f, 1.0f};
static float gl_color_lut_size = 0.0f;
static float gl_color_lut_inv_width = 0.0f;
static float gl_color_lut_inv_height = 0.0f;
static GLuint gl_color_lut_texnum = 0;
static qhandle_t gl_color_lut_handle = 0;
static bool gl_color_lut_valid = false;
static GLuint gl_r18_lut_texnum = 0;
static uint32_t gl_r18_lut_gen = 0;
static bool gl_r18_lut_valid = false;
static bool gl_r18_lut_active = false;
static float gl_r18_lut_size = 0.0f;
static float gl_r18_lut_inv_w = 0.0f;
static float gl_r18_lut_inv_h = 0.0f;

static void GL_DestroyR18ColorLut(void) {
  if (gl_r18_lut_texnum && qglDeleteTextures) {
    if (gls.texnums[TMU_LUT] == gl_r18_lut_texnum) {
      gls.texnums[TMU_LUT] = 0;
    }
    qglDeleteTextures(1, &gl_r18_lut_texnum);
  }
  gl_r18_lut_texnum = 0;
  gl_r18_lut_gen = 0;
  gl_r18_lut_valid = false;
  gl_r18_lut_active = false;
  gl_r18_lut_size = 0.0f;
  gl_r18_lut_inv_w = 0.0f;
  gl_r18_lut_inv_h = 0.0f;
}

static void GL_SyncR18ColorLut(void) {
  const r_color_lut_t *lut = R_ColorLut_GetActive();
  if (!lut || !lut->rgba || lut->dim < 2) {
    GL_DestroyR18ColorLut();
    return;
  }
  if (!gl_r18_lut_texnum && qglGenTextures) {
    qglGenTextures(1, &gl_r18_lut_texnum);
  }
  if (!gl_r18_lut_texnum) {
    gl_r18_lut_valid = false;
    return;
  }
  if (!gl_r18_lut_valid || gl_r18_lut_gen != lut->generation) {
    GL_ForceTexture(TMU_LUT, gl_r18_lut_texnum);
    qglTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, lut->width, lut->height, 0,
                  GL_RGBA, GL_UNSIGNED_BYTE, lut->rgba);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    gl_r18_lut_gen = lut->generation;
    gl_r18_lut_size = (float)lut->dim;
    gl_r18_lut_inv_w = 1.0f / (float)lut->width;
    gl_r18_lut_inv_h = 1.0f / (float)lut->height;
    gl_r18_lut_valid = true;
  }
}
static GLuint gl_retro_palette_lut_texnum = 0;
static uint64_t gl_retro_palette_lut_hash = 0;
static bool gl_retro_palette_lut_active = false;
static int gl_auto_exposure_index = 0;
static bool gl_auto_exposure_valid = false;

static void GL_ResetResolutionScaleHistory(void) {
  uint64_t gpu_sample_id = 0;
  gl_resolutionscale_session_draw_ms = 0.0f;
  gl_resolutionscale_draw_samples = 0;
  GL_ProfileGetLastGpuFrameTime(NULL, &gpu_sample_id);
  gl_resolutionscale_last_gpu_sample_id = gpu_sample_id;
  gl_resolutionscale_good_frames = 0;
  gl_resolutionscale_bad_frames = 0;
}

static void gl_resolution_scale_changed(cvar_t *self) {
  if (!self)
    return;

  const float scale = R_ResolutionScale_Clamp(self->value);
  const char *scale_str = va("%.4g", scale);
  if (!self->string || strcmp(self->string, scale_str) != 0)
    Cvar_SetByVar(self, scale_str, FROM_CODE);
  if (r_resolutionscale) {
    if (fabsf(scale - 1.0f) > 0.001f) {
      if (r_resolutionscale->integer != 1)
        Cvar_SetByVar(r_resolutionscale, "1", FROM_CODE);
    } else if (r_resolutionscale->integer == 1) {
      Cvar_SetByVar(r_resolutionscale, "0", FROM_CODE);
    }
  }
}

static int GL_GetResolutionScaleMode(void) {
  if (!r_resolutionscale)
    return 0;

  return Cvar_ClampInteger(r_resolutionscale, 0, 2);
}

static float GL_ClampResolutionScale(float scale) {
  return R_ResolutionScale_Clamp(scale);
}

static void GL_UpdateResolutionScale(void) {
  if (glr.fd.rdflags & RDF_NOWORLDMODEL) {
    glr.render_scale_w = 1.0f;
    glr.render_scale_h = 1.0f;
    glr.render_width = max(1, glr.fd.width);
    glr.render_height = max(1, glr.fd.height);
    return;
  }

  int mode = GL_GetResolutionScaleMode();

  if (mode != gl_resolutionscale_last_mode) {
    gl_resolutionscale_last_mode = mode;
    gl_resolutionscale_current_w = 1.0f;
    gl_resolutionscale_current_h = 1.0f;
    GL_ResetResolutionScaleHistory();
  }

  if (glr.fd.width != gl_resolutionscale_last_width ||
      glr.fd.height != gl_resolutionscale_last_height) {
    gl_resolutionscale_last_width = glr.fd.width;
    gl_resolutionscale_last_height = glr.fd.height;
    GL_ResetResolutionScaleHistory();
  }

  if (mode == 0 || !gl_static.use_shaders) {
    gl_resolutionscale_current_w = 1.0f;
    gl_resolutionscale_current_h = 1.0f;
  } else if (mode == 1) {
    gl_resolutionscale_current_w =
        Cvar_ClampValue(r_resolutionscale_fixedscale_w, R_RESOLUTION_SCALE_MIN,
                        R_RESOLUTION_SCALE_MAX);
    gl_resolutionscale_current_h =
        Cvar_ClampValue(r_resolutionscale_fixedscale_h, R_RESOLUTION_SCALE_MIN,
                        R_RESOLUTION_SCALE_MAX);
    gl_resolutionscale_good_frames = 0;
    gl_resolutionscale_bad_frames = 0;
  } else {
    float target =
        Cvar_ClampValue(r_resolutionscale_targetdrawtime, 0.0f, 1000.0f);
    float good = Cvar_ClampValue(r_resolutionscale_gooddrawtime, 0.0f, 1000.0f);
    float increase =
        Cvar_ClampValue(r_resolutionscale_increasespeed, 0.0f, 1.0f);
    float lower = Cvar_ClampValue(r_resolutionscale_lowerspeed, 0.0f, 1.0f);
    int raise_frames =
        Cvar_ClampInteger(r_resolutionscale_numframesbeforeraising, 1, 10000);
    int lower_frames =
        Cvar_ClampInteger(r_resolutionscale_numframesbeforelowering, 1, 10000);

    if (good > target)
      good = target;

    if (r_resolutionscale_aggressive->integer) {
      increase *= 2.0f;
      lower *= 2.0f;
      raise_frames = max(1, raise_frames / 2);
      lower_frames = max(1, lower_frames / 2);
    }

    if (gl_resolutionscale_draw_samples > 0) {
      if (gl_resolutionscale_session_draw_ms <= good) {
        gl_resolutionscale_good_frames++;
        gl_resolutionscale_bad_frames = 0;
      } else if (gl_resolutionscale_session_draw_ms >= target) {
        gl_resolutionscale_bad_frames++;
        gl_resolutionscale_good_frames = 0;
      } else {
        gl_resolutionscale_good_frames = 0;
        gl_resolutionscale_bad_frames = 0;
      }

      if (gl_resolutionscale_bad_frames >= lower_frames) {
        float next_scale = gl_resolutionscale_current_w - lower;
        gl_resolutionscale_current_w = R_ResolutionScale_ClampAdaptive(next_scale);
        gl_resolutionscale_current_h = gl_resolutionscale_current_w;
        gl_resolutionscale_bad_frames = 0;
      } else if (gl_resolutionscale_good_frames >= raise_frames) {
        float next_scale = gl_resolutionscale_current_w + increase;
        gl_resolutionscale_current_w = R_ResolutionScale_ClampAdaptive(next_scale);
        gl_resolutionscale_current_h = gl_resolutionscale_current_w;
        gl_resolutionscale_good_frames = 0;
      }
    }
  }

  gl_resolutionscale_current_w =
      GL_ClampResolutionScale(gl_resolutionscale_current_w);
  gl_resolutionscale_current_h =
      GL_ClampResolutionScale(gl_resolutionscale_current_h);

  uint32_t max_dim = (uint32_t)max(gl_config.max_texture_size, 0);
  if (gl_config.max_renderbuffer_size > 0 &&
      (max_dim == 0u || (uint32_t)gl_config.max_renderbuffer_size < max_dim)) {
    max_dim = (uint32_t)gl_config.max_renderbuffer_size;
  }

  uint32_t rw = 1u, rh = 1u;
  R_ResolutionScale_CalcExtent((uint32_t)max(glr.fd.width, 1),
                               (uint32_t)max(glr.fd.height, 1),
                               gl_resolutionscale_current_w,
                               gl_resolutionscale_current_h,
                               max_dim, max_dim, &rw, &rh);

  glr.render_scale_w = gl_resolutionscale_current_w;
  glr.render_scale_h = gl_resolutionscale_current_h;
  glr.render_width = (int)rw;
  glr.render_height = (int)rh;
}

static void GL_RecordResolutionScaleTime(uint64_t start_us) {
  if (glr.fd.rdflags & RDF_NOWORLDMODEL)
    return;

  float frame_ms = 0.0f;
  uint64_t gpu_sample_id = 0;
  if (GL_ProfileGetLastGpuFrameTime(&frame_ms, &gpu_sample_id)) {
    if (gpu_sample_id == gl_resolutionscale_last_gpu_sample_id)
      return;
    gl_resolutionscale_last_gpu_sample_id = gpu_sample_id;
  } else {
    // Timestamp-capable GL contexts wait for completed PERF-01 GPU samples
    // instead of feeding CPU submission time into the adaptive controller.
    if (GL_ProfileGpuTimingSupported() && GL_GetResolutionScaleMode() == 2)
      return;
    uint64_t end_us = Sys_Microseconds();
    frame_ms = end_us >= start_us ? (float)(end_us - start_us) * 0.001f : 0.0f;
  }

  if (gl_resolutionscale_draw_samples == 0)
    gl_resolutionscale_session_draw_ms = frame_ms;
  else
    gl_resolutionscale_session_draw_ms =
        gl_resolutionscale_session_draw_ms * 0.9f + frame_ms * 0.1f;

  gl_resolutionscale_draw_samples++;
}

static void GL_SetupFrustum(void) {
  vec_t angle, sf, cf;
  vec3_t forward, left, up;
  cplane_t *p;
  int i;

  // right/left
  angle = DEG2RAD(glr.fd.fov_x / 2);
  sf = sinf(angle);
  cf = cosf(angle);

  VectorScale(glr.viewaxis[0], sf, forward);
  VectorScale(glr.viewaxis[1], cf, left);

  VectorAdd(forward, left, glr.frustumPlanes[0].normal);
  VectorSubtract(forward, left, glr.frustumPlanes[1].normal);

  // top/bottom
  angle = DEG2RAD(glr.fd.fov_y / 2);
  sf = sinf(angle);
  cf = cosf(angle);

  VectorScale(glr.viewaxis[0], sf, forward);
  VectorScale(glr.viewaxis[2], cf, up);

  VectorAdd(forward, up, glr.frustumPlanes[2].normal);
  VectorSubtract(forward, up, glr.frustumPlanes[3].normal);

  for (i = 0, p = glr.frustumPlanes; i < 4; i++, p++) {
    p->dist = DotProduct(glr.fd.vieworg, p->normal);
    p->type = PLANE_NON_AXIAL;
    SetPlaneSignbits(p);
  }
}

glCullResult_t GL_CullBox(const vec3_t bounds[2]) {
  box_plane_t bits;
  glCullResult_t cull;

  if (!gl_cull_models->integer)
    return CULL_IN;

  cull = CULL_IN;
  for (int i = 0; i < 4; i++) {
    bits = BoxOnPlaneSide(bounds[0], bounds[1], &glr.frustumPlanes[i]);
    if (bits == BOX_BEHIND)
      return CULL_OUT;
    if (bits != BOX_INFRONT)
      cull = CULL_CLIP;
  }

  return cull;
}

glCullResult_t GL_CullSphere(const vec3_t origin, float radius) {
  float dist;
  const cplane_t *p;
  glCullResult_t cull;
  int i;

  if (!gl_cull_models->integer)
    return CULL_IN;

  radius *= glr.entscale;

  cull = CULL_IN;
  for (i = 0, p = glr.frustumPlanes; i < 4; i++, p++) {
    dist = PlaneDiff(origin, p);
    if (dist < -radius)
      return CULL_OUT;
    if (dist <= radius)
      cull = CULL_CLIP;
  }

  return cull;
}

glCullResult_t GL_CullLocalBox(const vec3_t origin, const vec3_t bounds[2]) {
  vec3_t points[8];
  const cplane_t *p;
  int i, j;
  vec_t dot;
  bool infront;
  glCullResult_t cull;

  if (!gl_cull_models->integer)
    return CULL_IN;

  for (i = 0; i < 8; i++) {
    VectorCopy(origin, points[i]);
    VectorMA(points[i], bounds[(i >> 0) & 1][0], glr.entaxis[0], points[i]);
    VectorMA(points[i], bounds[(i >> 1) & 1][1], glr.entaxis[1], points[i]);
    VectorMA(points[i], bounds[(i >> 2) & 1][2], glr.entaxis[2], points[i]);
  }

  cull = CULL_IN;
  for (i = 0, p = glr.frustumPlanes; i < 4; i++, p++) {
    infront = false;
    for (j = 0; j < 8; j++) {
      dot = DotProduct(points[j], p->normal);
      if (dot >= p->dist) {
        infront = true;
        if (cull == CULL_CLIP)
          break;
      } else {
        cull = CULL_CLIP;
        if (infront)
          break;
      }
    }
    if (!infront)
      return CULL_OUT;
  }

  return cull;
}

// shared between lightmap and scrap allocators
bool GL_AllocBlock(int width, int height, uint16_t *inuse, int w, int h, int *s,
                   int *t) {
  int i, j, k, x, y, max_inuse, min_inuse;

  x = 0;
  y = height;
  min_inuse = height;
  for (i = 0; i < width - w; i++) {
    max_inuse = 0;
    for (j = 0; j < w; j++) {
      k = inuse[i + j];
      if (k >= min_inuse) {
        i += j;
        break;
      }
      if (max_inuse < k)
        max_inuse = k;
    }
    if (j == w) {
      x = i;
      y = min_inuse = max_inuse;
    }
  }

  if (y + h > height)
    return false;

  for (i = 0; i < w; i++)
    inuse[x + i] = y + h;

  *s = x;
  *t = y;
  return true;
}

// P = A * B
void GL_MultMatrix(GLfloat *restrict p, const GLfloat *restrict a,
                   const GLfloat *restrict b) {
  int i, j;

  for (i = 0; i < 4; i++) {
    for (j = 0; j < 4; j++) {
      p[i * 4 + j] = a[0 * 4 + j] * b[i * 4 + 0] + a[1 * 4 + j] * b[i * 4 + 1] +
                     a[2 * 4 + j] * b[i * 4 + 2] + a[3 * 4 + j] * b[i * 4 + 3];
    }
  }
}

void GL_SetEntityAxis(void) {
  const entity_t *e = glr.ent;
  vec3_t scale;
  bool scaled = false;

  glr.entrotated = false;
  glr.entscale = 1;

  if (VectorEmpty(e->angles)) {
    VectorSet(glr.entaxis[0], 1, 0, 0);
    VectorSet(glr.entaxis[1], 0, 1, 0);
    VectorSet(glr.entaxis[2], 0, 0, 1);
  } else {
    AnglesToAxis(e->angles, glr.entaxis);
    glr.entrotated = true;
  }

  for (int i = 0; i < 3; i++) {
    scale[i] = isfinite(e->scale[i]) && e->scale[i] != 0.0f
                   ? e->scale[i]
                   : 1.0f;
    scaled |= scale[i] != 1.0f;
  }

  if (e->flags & RF_MIRRORMODEL) {
    scale[1] = -scale[1];
    scaled = true;
  }

  if (scaled) {
    VectorScale(glr.entaxis[0], scale[0], glr.entaxis[0]);
    VectorScale(glr.entaxis[1], scale[1], glr.entaxis[1]);
    VectorScale(glr.entaxis[2], scale[2], glr.entaxis[2]);
    glr.entrotated = true;
    glr.entscale = max(fabsf(scale[0]),
                       max(fabsf(scale[1]), fabsf(scale[2])));
  }
}

void GL_RotationMatrix(GLfloat *matrix) {
  matrix[0] = glr.entaxis[0][0];
  matrix[4] = glr.entaxis[1][0];
  matrix[8] = glr.entaxis[2][0];
  matrix[12] = glr.ent->origin[0];

  matrix[1] = glr.entaxis[0][1];
  matrix[5] = glr.entaxis[1][1];
  matrix[9] = glr.entaxis[2][1];
  matrix[13] = glr.ent->origin[1];

  matrix[2] = glr.entaxis[0][2];
  matrix[6] = glr.entaxis[1][2];
  matrix[10] = glr.entaxis[2][2];
  matrix[14] = glr.ent->origin[2];

  matrix[3] = 0;
  matrix[7] = 0;
  matrix[11] = 0;
  matrix[15] = 1;
}

void GL_RotateForEntity(void) {
  bool skies = false;

  if (glr.ent == &gl_world)
    skies = gl_static.use_cubemaps;
  else if (glr.ent->model & BIT(31))
    skies = gl_static.use_bmodel_skies;

  GL_RotationMatrix(glr.entmatrix);
  if (skies) {
    GL_MultMatrix(gls.u_block.m_sky[0], glr.skymatrix[0], glr.entmatrix);
    GL_MultMatrix(gls.u_block.m_sky[1], glr.skymatrix[1], glr.entmatrix);
  }
  GL_ForceMatrix(glr.entmatrix, glr.viewmatrix);
}

static void GL_DrawSpriteModel(const model_t *model) {
  const entity_t *e = glr.ent;
  const mspriteframe_t *frame =
      &model->spriteframes[e->frame % model->numframes];
  if (frame->width <= 0 || frame->height <= 0)
    return;
  const image_t *image = frame->image;
  const bool additive = (e->flags & RF_TRANS_ADDITIVE) != 0;
  const float alpha = (e->flags & RF_TRANSLUCENT)
                          ? e->alpha
                          : ((additive && e->alpha > 0.0f) ? e->alpha : 1.0f);
  const float scale = e->scale[0] ? e->scale[0] : 1.0f;
  glStateBits_t bits = GLS_DEPTHMASK_FALSE | glr.fog_bits;
  vec3_t up, down, left, right;

  if (additive) {
    bits |= GLS_BLEND_ADD;
  } else if (alpha == 1.0f) {
    if (image->flags & IF_TRANSPARENT) {
      if (image->flags & IF_PALETTED)
        bits |= GLS_ALPHATEST_ENABLE;
      else
        bits |= GLS_BLEND_BLEND;
    }
  } else {
    bits |= GLS_BLEND_BLEND;
  }

  GL_LoadMatrix(gl_identity, glr.viewmatrix);
  GL_LoadUniforms();
  GL_BindTexture(TMU_TEXTURE, image->texnum);
  GL_BindArrays(VA_SPRITE);
  GL_StateBits(bits);
  GL_ArrayBits(GLA_VERTEX | GLA_TC);
  GL_Color(1, 1, 1, alpha);

  VectorScale(glr.viewaxis[1], frame->origin_x * scale, left);
  VectorScale(glr.viewaxis[1], (frame->origin_x - frame->width) * scale, right);
  VectorScale(glr.viewaxis[2], -frame->origin_y * scale, down);
  VectorScale(glr.viewaxis[2], (frame->height - frame->origin_y) * scale, up);

  VectorAdd3(e->origin, down, left, tess.vertices);
  VectorAdd3(e->origin, up, left, tess.vertices + 5);
  VectorAdd3(e->origin, down, right, tess.vertices + 10);
  VectorAdd3(e->origin, up, right, tess.vertices + 15);

  tess.vertices[3] = 0;
  tess.vertices[4] = 1;
  tess.vertices[8] = 0;
  tess.vertices[9] = 0;
  tess.vertices[13] = 1;
  tess.vertices[14] = 1;
  tess.vertices[18] = 1;
  tess.vertices[19] = 0;

  GL_LockArrays(4);
  qglDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  GL_UnlockArrays();
}

static void GL_DrawSimpleSprite(const entity_t *e, float depth_bias) {
  if (!e || e->skin <= 0)
    return;

  const image_t *image = IMG_ForHandle(e->skin);
  if (!image || !image->texnum)
    return;

  const float half_w = (e->scale[0] > 0.0f ? e->scale[0] : 28.0f) * 0.5f;
  const float half_h = (e->scale[1] > 0.0f ? e->scale[1] : (half_w * 2.0f)) * 0.5f;
  const float radius = sqrtf(half_w * half_w + half_h * half_h);

  vec3_t origin;
  VectorMA(e->origin, -depth_bias, glr.viewaxis[0], origin);

  for (int i = 0; i < 4; i++) {
    if (PlaneDiff(origin, &glr.frustumPlanes[i]) < -radius)
      return;
  }

  const bool additive = (e->flags & RF_TRANS_ADDITIVE) != 0;
  const float ent_alpha = (e->flags & RF_TRANSLUCENT)
                              ? Q_clipf(e->alpha, 0.0f, 1.0f)
                              : ((additive && e->alpha > 0.0f)
                                     ? Q_clipf(e->alpha, 0.0f, 1.0f)
                                     : 1.0f);
  const color_t col = e->rgba.u32 ? e->rgba : COLOR_WHITE;
  const float alpha = ent_alpha * ((float)col.a * (1.0f / 255.0f));
  if (alpha <= 0.0f)
    return;

  /* Camera-aligned simple item billboard: depth-tested and depth-writing on
   * solid/cutout pixels so overlapping sprites, water/glass, particles, and
   * viewmodels sort accurately in the view. */
  glStateBits_t bits = GLS_CULL_DISABLE | glr.fog_bits;
  if (additive) {
    bits |= GLS_BLEND_ADD | GLS_DEPTHMASK_FALSE;
  } else if (alpha < 1.0f) {
    bits |= GLS_BLEND_BLEND | GLS_DEPTHMASK_FALSE;
  } else if (image->flags & IF_TRANSPARENT) {
    bits |= GLS_ALPHATEST_ENABLE | GLS_BLEND_BLEND;
  }

  vec3_t up, down, left, right;
  VectorScale(glr.viewaxis[1], half_w, left);
  VectorScale(glr.viewaxis[1], -half_w, right);
  VectorScale(glr.viewaxis[2], -half_h, down);
  VectorScale(glr.viewaxis[2], half_h, up);

  VectorAdd3(origin, down, left, tess.vertices);
  VectorAdd3(origin, up, left, tess.vertices + 5);
  VectorAdd3(origin, down, right, tess.vertices + 10);
  VectorAdd3(origin, up, right, tess.vertices + 15);

  tess.vertices[3] = 0.0f;
  tess.vertices[4] = 1.0f;
  tess.vertices[8] = 0.0f;
  tess.vertices[9] = 0.0f;
  tess.vertices[13] = 1.0f;
  tess.vertices[14] = 1.0f;
  tess.vertices[18] = 1.0f;
  tess.vertices[19] = 0.0f;

  GL_LoadMatrix(gl_identity, glr.viewmatrix);
  GL_LoadUniforms();
  GL_BindTexture(TMU_TEXTURE, image->texnum);
  GL_BindArrays(VA_SPRITE);
  GL_StateBits(bits);
  GL_ArrayBits(GLA_VERTEX | GLA_TC);
  GL_Color((float)col.r * (1.0f / 255.0f),
           (float)col.g * (1.0f / 255.0f),
           (float)col.b * (1.0f / 255.0f),
           alpha);

  GL_LockArrays(4);
  qglDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  GL_UnlockArrays();
}

typedef struct {
  entity_t *ent;
  float     z_view;
  float     eff_z;
  float     x_view;
  float     y_view;
  float     half_w;
  float     half_h;
  float     dist2;
  uint32_t  order;
} gl_sprite_sort_t;

static int GL_CompareSimpleSpritesBackToFront(const void *a, const void *b) {
  const gl_sprite_sort_t *sa = (const gl_sprite_sort_t *)a;
  const gl_sprite_sort_t *sb = (const gl_sprite_sort_t *)b;
  if (sa->z_view > sb->z_view)
    return -1;
  if (sa->z_view < sb->z_view)
    return 1;
  if (sa->dist2 > sb->dist2)
    return -1;
  if (sa->dist2 < sb->dist2)
    return 1;
  if (sa->order < sb->order)
    return -1;
  if (sa->order > sb->order)
    return 1;
  return 0;
}

static void GL_DrawSimpleSprites(entity_t *head) {
  if (!head)
    return;

  uint32_t scount = 0;
  for (entity_t *e = head; e; e = e->next)
    scount++;

  gl_sprite_sort_t stack_s[256];
  gl_sprite_sort_t *sarr = (scount <= 256u)
                               ? stack_s
                               : malloc((size_t)scount * sizeof(*sarr));
  if (!sarr) {
    for (entity_t *e = head; e; e = e->next) {
      if ((e->flags & RF_VIEWERMODEL) ||
          (glr.in_reflection_pass && (e->flags & RF_WEAPONMODEL)))
        continue;
      glr.ent = e;
      GL_DrawSimpleSprite(e, 0.0f);
    }
    return;
  }

  uint32_t idx = 0;
  for (entity_t *e = head; e; e = e->next) {
    if ((e->flags & RF_VIEWERMODEL) ||
        (glr.in_reflection_pass && (e->flags & RF_WEAPONMODEL)))
      continue;
    vec3_t delta;
    VectorSubtract(e->origin, glr.fd.vieworg, delta);
    const float hw = (e->scale[0] > 0.0f ? e->scale[0] : 28.0f) * 0.5f;
    const float hh = (e->scale[1] > 0.0f ? e->scale[1] : (hw * 2.0f)) * 0.5f;
    const float zv = DotProduct(delta, glr.viewaxis[0]);
    sarr[idx].ent = e;
    sarr[idx].z_view = zv;
    sarr[idx].eff_z = zv;
    sarr[idx].x_view = DotProduct(delta, glr.viewaxis[1]);
    sarr[idx].y_view = DotProduct(delta, glr.viewaxis[2]);
    sarr[idx].half_w = hw;
    sarr[idx].half_h = hh;
    sarr[idx].dist2 = DotProduct(delta, delta);
    sarr[idx].order = idx;
    idx++;
  }

  if (idx > 1u)
    qsort(sarr, idx, sizeof(*sarr), GL_CompareSimpleSpritesBackToFront);

  /* Emit strictly back-to-front and separate overlapping coplanar sprites by a
   * minimal view-forward epsilon so co-located pickups never Z-fight. */
  for (uint32_t i = 0; i < idx; i++) {
    const float cur_z = sarr[i].z_view;
    float eff_z = cur_z;
    const float min_sep = max(0.0625f, fabsf(cur_z) * 0.00075f);
    for (uint32_t j = i; j > 0u; j--) {
      const uint32_t prev = j - 1u;
      if (sarr[prev].z_view - cur_z > min_sep + 2.0f)
        break;
      if (eff_z > sarr[prev].eff_z - min_sep) {
        const float dx = fabsf(sarr[i].x_view - sarr[prev].x_view);
        const float dy = fabsf(sarr[i].y_view - sarr[prev].y_view);
        if (dx < (sarr[i].half_w + sarr[prev].half_w) &&
            dy < (sarr[i].half_h + sarr[prev].half_h)) {
          eff_z = sarr[prev].eff_z - min_sep;
        }
      }
    }
    float bias = cur_z - eff_z;
    const float max_bias = min(max(cur_z * 0.05f, 0.25f), 2.0f);
    if (bias > max_bias) {
      bias = max_bias;
      eff_z = cur_z - bias;
    }
    sarr[i].eff_z = eff_z;

    glr.ent = sarr[i].ent;
    GL_DrawSimpleSprite(sarr[i].ent, bias);
  }

  if (sarr != stack_s)
    free(sarr);
}

static void GL_DrawNullModel(void) {
  const entity_t *e = glr.ent;

  if (e->flags & RF_WEAPONMODEL)
    return;

  // VA_NULLMODEL is submitted through glr.entmatrix. Keep its endpoints in
  // model space: using e->origin/glr.entaxis here applies the entity
  // translation, rotation, and scale a second time and can place every
  // diagnostic axis off-screen.
  VectorClear(tess.vertices + 0);
  VectorClear(tess.vertices + 8);
  VectorClear(tess.vertices + 16);

  VectorSet(tess.vertices + 4, 16, 0, 0);
  VectorSet(tess.vertices + 12, 0, 16, 0);
  VectorSet(tess.vertices + 20, 0, 0, 16);

  WN32(tess.vertices + 3, COLOR_RED.u32);
  WN32(tess.vertices + 7, COLOR_RED.u32);

  WN32(tess.vertices + 11, COLOR_GREEN.u32);
  WN32(tess.vertices + 15, COLOR_GREEN.u32);

  WN32(tess.vertices + 19, COLOR_BLUE.u32);
  WN32(tess.vertices + 23, COLOR_BLUE.u32);

  GL_LoadMatrix(glr.entmatrix, glr.viewmatrix);
  GL_LoadUniforms();
  GL_BindTexture(TMU_TEXTURE, TEXNUM_WHITE);
  GL_BindArrays(VA_NULLMODEL);
  GL_StateBits(GLS_DEFAULT);
  GL_ArrayBits(GLA_VERTEX | GLA_COLOR);

  GL_LockArrays(6);
  qglDrawArrays(GL_LINES, 0, 6);
  GL_UnlockArrays();
}

static void make_flare_quad(const vec3_t origin, float scale) {
  vec3_t up, down, left, right;

  VectorScale(glr.viewaxis[1], scale, left);
  VectorScale(glr.viewaxis[1], -scale, right);
  VectorScale(glr.viewaxis[2], -scale, down);
  VectorScale(glr.viewaxis[2], scale, up);

  VectorAdd3(origin, down, left, tess.vertices + 0);
  VectorAdd3(origin, up, left, tess.vertices + 3);
  VectorAdd3(origin, down, right, tess.vertices + 6);
  VectorAdd3(origin, up, right, tess.vertices + 9);
}

static void GL_OccludeFlares(void) {
  const bsp_t *bsp = gl_static.world.cache;
  const entity_t *ent;
  glquery_t *q;
  vec3_t dir, org;
  float scale, dist;
  bool set = false;
  int i;

  for (ent = glr.ents.flares; ent; ent = ent->next) {
    q = HashMap_Lookup(glquery_t, gl_static.queries, &ent->skinnum);

    for (i = 0; i < 4; i++)
      if (PlaneDiff(ent->origin, &glr.frustumPlanes[i]) < -2.5f)
        break;
    if (i != 4) {
      if (q)
        q->pending = q->visible = false;
      continue; // not visible
    }

    if (q) {
      // reset visibility if entity disappeared
      if (com_eventTime - q->timestamp >= 2500) {
        q->pending = q->visible = false;
        q->frac = 0;
      } else {
        if (q->pending)
          continue;
        if (com_eventTime - q->timestamp <= 33)
          continue;
      }
    } else {
      glquery_t new = {0};
      uint32_t map_size = HashMap_Size(gl_static.queries);
      Q_assert(map_size < MAX_EDICTS);
      qglGenQueries(1, &new.query);
      HashMap_Insert(gl_static.queries, &ent->skinnum, &new);
      q = HashMap_GetValue(glquery_t, gl_static.queries, map_size);
    }

    if (!set) {
      GL_LoadMatrix(gl_identity, glr.viewmatrix);
      GL_LoadUniforms();
      GL_BindTexture(TMU_TEXTURE, TEXNUM_WHITE);
      GL_BindArrays(VA_OCCLUDE);
      GL_StateBits(GLS_DEPTHMASK_FALSE);
      GL_ArrayBits(GLA_VERTEX);
      qglColorMask(0, 0, 0, 0);
      set = true;
    }

    VectorSubtract(ent->origin, glr.fd.vieworg, dir);
    dist = DotProduct(dir, glr.viewaxis[0]);

    scale = 2.5f;
    if (dist > 20)
      scale += dist * 0.004f;

    if (bsp &&
        BSP_PointLeaf(bsp->nodes, ent->origin)->contents[0] & CONTENTS_SOLID) {
      VectorNormalize(dir);
      VectorMA(ent->origin, -5.0f, dir, org);
      make_flare_quad(org, scale);
    } else
      make_flare_quad(ent->origin, scale);

    GL_LockArrays(4);
    qglBeginQuery(gl_static.samples_passed, q->query);
    qglDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    qglEndQuery(gl_static.samples_passed);
    GL_UnlockArrays();

    q->timestamp = com_eventTime;
    q->pending = true;

    c.occlusionQueries++;
  }

  if (set)
    qglColorMask(1, 1, 1, 1);
}

static void GL_ClassifyEntities(void) {
  entity_t *ent;
  int i;

  memset(&glr.ents, 0, sizeof(glr.ents));

  if (!gl_drawentities->integer)
    return;

  for (i = 0, ent = glr.fd.entities; i < glr.fd.num_entities; i++, ent++) {
    if (ent->flags & RF_BEAM) {
      if (ent->frame) {
        ent->next = glr.ents.beams;
        glr.ents.beams = ent;
      }
      continue;
    }

    if (ent->flags & RF_FLARE) {
      if (gl_static.queries) {
        ent->next = glr.ents.flares;
        glr.ents.flares = ent;
      }
      continue;
    }

    if (ent->flags & RF_SPRITE) {
      if (ent->skin > 0) {
        ent->next = glr.ents.sprites;
        glr.ents.sprites = ent;
      }
      continue;
    }

    if (ent->model & BIT(31)) {
      ent->next = glr.ents.bmodels;
      glr.ents.bmodels = ent;
      continue;
    }

    bool scripted_trans = false;
    if (ent->model > 0 && ent->model < MAX_MODELS) {
      const model_t *m = MOD_ForHandle(ent->model);
      if (m && m->type == MOD_ALIAS && m->nummeshes > 0 && m->meshes) {
        const kmq2_skin_script_t *sc = Kmq2Script_ForSkin(&m->meshes[0].script, ent->skinnum);
        if (sc && (sc->blend_alpha || sc->blend_add || sc->alpha < 1.0f))
          scripted_trans = true;
      }
    }

    if (!(ent->flags & (RF_TRANSLUCENT | RF_TRANS_ADDITIVE)) && !scripted_trans) {
      ent->next = glr.ents.opaque;
      glr.ents.opaque = ent;
      continue;
    }

    if ((ent->flags & RF_WEAPONMODEL) || ent->alpha <= gl_draworder->value) {
      ent->next = glr.ents.alpha_front;
      glr.ents.alpha_front = ent;
      continue;
    }

    ent->next = glr.ents.alpha_back;
    glr.ents.alpha_back = ent;
  }

  /* PERF-09: Sort opaque entities & bmodels by (model, skin, frame) to minimize
     pipeline/texture/VBO switches and create contiguous runs for GPU instancing. */
  if (r_entity_sort && r_entity_sort->integer) {
    entity_t **lists[2] = { &glr.ents.opaque, &glr.ents.bmodels };
    for (int li = 0; li < 2; li++) {
      entity_t *head = *lists[li];
      uint32_t count = 0;
      for (entity_t *e = head; e; e = e->next)
        count++;
      if (count < 2u)
        continue;

      entity_t *stack_ptrs[512];
      r_entity_sort_entry_t stack_entries[512];
      entity_t **ptrs = (count <= 512u) ? stack_ptrs : malloc((size_t)count * sizeof(*ptrs));
      r_entity_sort_entry_t *entries = (count <= 512u) ? stack_entries : malloc((size_t)count * sizeof(*entries));
      if (!ptrs || !entries) {
        if (ptrs != stack_ptrs)
          free(ptrs);
        if (entries != stack_entries)
          free(entries);
        continue;
      }

      uint32_t idx = 0;
      for (entity_t *e = head; e; e = e->next, idx++) {
        ptrs[idx] = e;
        uint64_t k = ((uint64_t)((uint32_t)e->model & 0xFFFFu) << 40) |
                     ((uint64_t)((uint32_t)e->skin & 0xFFFu) << 28) |
                     ((uint64_t)((uint32_t)e->skinnum & 0xFFu) << 20) |
                     ((uint64_t)((uint32_t)e->frame & 0x3FFu) << 10) |
                     ((uint64_t)((uint32_t)e->oldframe & 0x3FFu));
        entries[idx].sort_key = k;
        entries[idx].original_index = idx;
      }

      R_SortEntityKeys(entries, count);

      entity_t *new_head = ptrs[entries[0].original_index];
      entity_t *tail = new_head;
      for (uint32_t i = 1u; i < count; i++) {
        tail->next = ptrs[entries[i].original_index];
        tail = tail->next;
      }
      tail->next = NULL;
      *lists[li] = new_head;

      if (ptrs != stack_ptrs)
        free(ptrs);
      if (entries != stack_entries)
        free(entries);
    }
  }
}

static void GL_DrawEntity(entity_t *ent) {
  model_t *model;

  glr.ent = ent;

  if (ent->flags & RF_VIEWERMODEL)
    return;
  if (glr.in_reflection_pass && (ent->flags & RF_WEAPONMODEL))
    return;

  if (ent->flags & RF_SPRITE) {
    GL_DrawSimpleSprite(ent, 0.0f);
    return;
  }

  // convert angles to axis
  GL_SetEntityAxis();

  // inline BSP model
  if (ent->model & BIT(31)) {
    const bsp_t *bsp = gl_static.world.cache;
    int index = ~ent->model;

    if (!bsp)
      Com_Error(ERR_DROP, "%s: inline model without world", __func__);

    if (index < 1 || index >= bsp->nummodels)
      Com_Error(ERR_DROP, "%s: inline model %d out of range", __func__, index);

    GL_DrawBspModel(&bsp->models[index]);
    return;
  }

  model = MOD_ForHandle(ent->model);
  if (!model) {
    GL_DrawNullModel();
    return;
  }

  switch (model->type) {
  case MOD_ALIAS:
    GL_DrawAliasModel(model);
    break;
  case MOD_SPRITE:
    GL_DrawSpriteModel(model);
    break;
  case MOD_EMPTY:
    break;
  default:
    Q_assert(!"bad model type");
  }

  if (gl_showorigins->integer)
    GL_DrawNullModel();
}

static void GL_DrawEntities(entity_t *ent) {
  for (; ent; ent = ent->next)
    GL_DrawEntity(ent);
}

static void GL_DrawOpaqueEntities(entity_t *ent) {
  while (ent) {
    if (!gl_showorigins->integer) {
      entity_t *next = NULL;
      if (GL_TryDrawInstancedAliasRun(ent, &next)) {
        ent = next;
        continue;
      }
    }
    GL_DrawEntity(ent);
    ent = ent->next;
  }
}

static void GL_DrawTearing(void) {
  static int i;

  // alternate colors to make tearing obvious
  i++;
  if (i & 1)
    qglClearColor(1, 1, 1, 1);
  else
    qglClearColor(1, 0, 0, 0);

  qglClear(GL_COLOR_BUFFER_BIT);
  qglClearColor(Vector4Unpack(gl_static.clearcolor));
}

static const char *GL_ErrorString(GLenum err) {
  switch (err) {
#define E(x)                                                                   \
  case GL_##x:                                                                 \
    return "GL_" #x;
    E(NO_ERROR)
    E(INVALID_ENUM)
    E(INVALID_VALUE)
    E(INVALID_OPERATION)
    E(STACK_OVERFLOW)
    E(STACK_UNDERFLOW)
    E(OUT_OF_MEMORY)
#undef E
  }

  return "UNKNOWN ERROR";
}

void GL_ClearErrors(void) {
  GLenum err;

  while ((err = qglGetError()) != GL_NO_ERROR)
    ;
}

bool GL_ShowErrors(const char *func) {
  GLenum err = qglGetError();

  if (err == GL_NO_ERROR)
    return false;

  do {
    if (!gl_showerrors || gl_showerrors->integer)
      Com_EPrintf("%s: %s\n", func, GL_ErrorString(err));
  } while ((err = qglGetError()) != GL_NO_ERROR);

  return true;
}

static void GL_PostProcess(glStateBits_t bits, int x, int y, int w, int h) {
  GL_BindArrays(VA_POSTPROCESS);
  GL_StateBits(GLS_DEPTHTEST_DISABLE | GLS_DEPTHMASK_FALSE | GLS_CULL_DISABLE |
               GLS_TEXTURE_REPLACE | bits);
  GL_ArrayBits(GLA_VERTEX | GLA_TC);
  gl_backend->load_uniforms();

  Vector4Set(tess.vertices, x, y, 0, 1);
  Vector4Set(tess.vertices + 4, x, y + h, 0, 0);
  Vector4Set(tess.vertices + 8, x + w, y, 1, 1);
  Vector4Set(tess.vertices + 12, x + w, y + h, 1, 0);

  GL_LockArrays(4);
  qglDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  GL_UnlockArrays();
}

static inline void gl_pixel_rect_to_virtual(int x, int y, int w, int h,
                                            int *out_x, int *out_y, int *out_w,
                                            int *out_h) {
  if (out_x)
    *out_x = x;
  if (out_y)
    *out_y = y;
  if (out_w)
    *out_w = w;
  if (out_h)
    *out_h = h;
}

typedef enum {
  PP_NONE = 0,
  PP_WATERWARP = BIT(0),
  PP_BLOOM = BIT(1),
  PP_DOF = BIT(2),
  PP_RESCALE = BIT(3),
  PP_CRT = BIT(4),
  PP_REFRACT = BIT(5),
  PP_POSTFX = BIT(6),
} pp_flags_t;

static void GL_BuildBloom(void) {
  const r_bloom_mip_chain_t *chain = &gl_static.bloom_chain;
  if (!chain->level_count)
    return;

  int iterations = R_Bloom_ClampIterations(gl_bloom_iterations->integer);
  int downscale = R_Bloom_ClampDownscale(gl_bloom_downscale->integer);
  int w0 = (int)chain->width[0];
  int h0 = (int)chain->height[0];
  int scene_w = max(glr.render_width ? glr.render_width : glr.fd.width, 1);
  int scene_h = max(glr.render_height ? glr.render_height : glr.fd.height, 1);

  // Pass 1: 13-tap Karis prefilter & initial downsample (scene + MRT emission -> mip 0)
  qglViewport(0, 0, w0, h0);
  GL_Ortho(0, w0, h0, 0, -1, 1);

  gls.u_block.postfx_bloom_pass[0] = 1.0f / (float)scene_w;
  gls.u_block.postfx_bloom_pass[1] = 1.0f / (float)scene_h;
  gls.u_block.postfx_bloom_pass[2] = R_Bloom_CalcPrefilterSampleStep(downscale);
  gls.u_block.postfx_bloom_pass[3] = 0.0f;
  const bool blendo = glr.fd.blendo_bloom[2] > 0.0f && !GL_IsLinearPipeline() &&
                      !(gl_hdr->integer && gl_static.hdr_active);
  if (blendo) {
    // Pack gain in w to distinguish this from the standard prefilter.
    const float *p = glr.fd.blendo_bloom;
    Vector4Set(gls.u_block.postfx_bloom_pass, p[0], p[1], p[3], p[2]);
  }
  GL_ForceTexture(TMU_TEXTURE, TEXNUM_PP_SCENE);
  GL_ForceTexture(TMU_LIGHTMAP,
                  gl_static.postfx_bloom_mrt ? TEXNUM_PP_BLOOM : TEXNUM_BLACK);
  qglBindFramebuffer(GL_FRAMEBUFFER, FBO_BLUR_0);
  GL_PostProcess(GLS_BLOOM_PREFILTER, 0, 0, w0, h0);
  if (blendo)
    return;

  if (chain->level_count > 1u) {
    // Pass 2: Progressive 13-tap Jimenez downsample chain (mip 0 -> N-1)
    for (uint32_t level = 1u; level < chain->level_count; level++) {
      int dst_w = (int)chain->width[level];
      int dst_h = (int)chain->height[level];

      qglViewport(0, 0, dst_w, dst_h);
      GL_Ortho(0, dst_w, dst_h, 0, -1, 1);

      gls.u_block.postfx_bloom_pass[0] = 1.0f / (float)chain->width[level - 1u];
      gls.u_block.postfx_bloom_pass[1] = 1.0f / (float)chain->height[level - 1u];
      gls.u_block.postfx_bloom_pass[2] = 1.0f;
      gls.u_block.postfx_bloom_pass[3] = 0.0f;
      GL_ForceTexture(TMU_TEXTURE, GL_BloomMipTex(level - 1u));
      qglBindFramebuffer(GL_FRAMEBUFFER, GL_BloomMipFbo(level));
      GL_PostProcess(GLS_BLOOM_DOWNSAMPLE, 0, 0, dst_w, dst_h);
    }

    // Pass 3: Progressive 9-tap isotropic tent upsample with energy-conserving
    // convex hardware blend (mip N-1 -> 0)
    float cvar_sigma = gl_bloom_sigma ? gl_bloom_sigma->value : 8.0f;
    r_bloom_pyramid_params_t py =
        R_Bloom_CalcPyramidParams(cvar_sigma, chain->level_count);
    for (int level = (int)chain->level_count - 2; level >= 0; level--) {
      int dst_w = (int)chain->width[level];
      int dst_h = (int)chain->height[level];

      qglViewport(0, 0, dst_w, dst_h);
      GL_Ortho(0, dst_w, dst_h, 0, -1, 1);

      gls.u_block.postfx_bloom_pass[0] = 1.0f / (float)chain->width[level + 1];
      gls.u_block.postfx_bloom_pass[1] = 1.0f / (float)chain->height[level + 1];
      gls.u_block.postfx_bloom_pass[2] = py.tent_radius;
      gls.u_block.postfx_bloom_pass[3] = py.upsample_alpha[level];
      GL_ForceTexture(TMU_TEXTURE, GL_BloomMipTex((uint32_t)(level + 1)));
      qglBindFramebuffer(GL_FRAMEBUFFER, GL_BloomMipFbo((uint32_t)level));
      GL_PostProcess(GLS_BLOOM_UPSAMPLE | GLS_BLEND_BLEND, 0, 0, dst_w, dst_h);
    }

    // Optional extra smoothing iterations on mip 0 when gl_bloom_iterations > 1
    if (iterations > 1 && gl_static.bloom_scratch_allocated) {
      qglViewport(0, 0, w0, h0);
      GL_Ortho(0, w0, h0, 0, -1, 1);
      for (int iter = 1; iter < iterations; iter++) {
        gls.u_block.postfx_bloom_pass[0] = 1.0f / (float)w0;
        gls.u_block.postfx_bloom_pass[1] = 0.0f;
        gls.u_block.postfx_bloom_pass[2] = 0.0f;
        gls.u_block.postfx_bloom_pass[3] = 0.0f;
        GL_ForceTexture(TMU_TEXTURE, TEXNUM_PP_BLUR_0);
        qglBindFramebuffer(GL_FRAMEBUFFER, FBO_BLUR_1);
        GL_PostProcess(GLS_BLUR_GAUSS, 0, 0, w0, h0);

        gls.u_block.postfx_bloom_pass[0] = 0.0f;
        gls.u_block.postfx_bloom_pass[1] = 1.0f / (float)h0;
        GL_ForceTexture(TMU_TEXTURE, TEXNUM_PP_BLUR_1);
        qglBindFramebuffer(GL_FRAMEBUFFER, FBO_BLUR_0);
        GL_PostProcess(GLS_BLUR_GAUSS, 0, 0, w0, h0);
      }
    }
  } else if (gl_static.bloom_scratch_allocated) {
    // Single-level mode (gl_bloom_levels 1): symmetric separable Gaussian blur
    for (int iter = 0; iter < iterations; iter++) {
      gls.u_block.postfx_bloom_pass[0] = 1.0f / (float)w0;
      gls.u_block.postfx_bloom_pass[1] = 0.0f;
      gls.u_block.postfx_bloom_pass[2] = 0.0f;
      gls.u_block.postfx_bloom_pass[3] = 0.0f;
      GL_ForceTexture(TMU_TEXTURE, TEXNUM_PP_BLUR_0);
      qglBindFramebuffer(GL_FRAMEBUFFER, FBO_BLUR_1);
      GL_PostProcess(GLS_BLUR_GAUSS, 0, 0, w0, h0);

      gls.u_block.postfx_bloom_pass[0] = 0.0f;
      gls.u_block.postfx_bloom_pass[1] = 1.0f / (float)h0;
      GL_ForceTexture(TMU_TEXTURE, TEXNUM_PP_BLUR_1);
      qglBindFramebuffer(GL_FRAMEBUFFER, FBO_BLUR_0);
      GL_PostProcess(GLS_BLUR_GAUSS, 0, 0, w0, h0);
    }
  }
}

static r_dof_dispatch_t GL_BuildDofParams(void) {
  return R_BuildDofDispatchParams(
      r_dof && r_dof->integer != 0,
      glr.fd.view_count,
      glr.fd.dof_strength,
      r_dofBlurRange ? r_dofBlurRange->value : 0.0f,
      r_dofFocusDistance ? r_dofFocusDistance->value : 0.0f,
      r_dofFocusRange ? r_dofFocusRange->value : 0.0f,
      (uint32_t)max(glr.render_width, 1),
      (uint32_t)max(glr.render_height, 1));
}

static void GL_DrawDof(GLuint target_fbo) {
  r_dof_dispatch_t dof = GL_BuildDofParams();
  if (!dof.active)
    return;

  int scene_w = max(glr.render_width, 1);
  int scene_h = max(glr.render_height, 1);
  int down_w = (int)dof.downsample_width;
  int down_h = (int)dof.downsample_height;
  float znear = R_ClampZNear(gl_znear ? gl_znear->value : R_ZNEAR_DEFAULT);
  float zfar = (glr.fd.rdflags & RDF_NOWORLDMODEL)
                   ? 2048.0f
                   : max(gl_static.world.size * 2.0f, znear + 1.0f);

  gls.u_block.dof_params[0] = dof.blur_range;
  gls.u_block.dof_params[1] = dof.focus_distance;
  gls.u_block.dof_params[2] = dof.focus_range;
  gls.u_block.dof_params[3] = dof.luma_strength;
  gls.u_block.dof_screen[0] = (float)down_w;
  gls.u_block.dof_screen[1] = (float)down_h;
  gls.u_block.dof_screen[2] = znear;
  gls.u_block.dof_screen[3] = zfar;
  gls.u_block_dirty = true;

  // Pass 1: Full-res Circle of Confusion (R16F) from scene depth.
  qglViewport(0, 0, scene_w, scene_h);
  GL_Ortho(0, scene_w, scene_h, 0, -1, 1);
  GL_ForceTexture(TMU_TEXTURE, TEXNUM_PP_DEPTH);
  qglBindFramebuffer(GL_FRAMEBUFFER, FBO_DOF_COC);
  GL_PostProcess(GLS_DOF_COC, 0, 0, scene_w, scene_h);

  // Pass 2: Downsample scene color + dominant signed CoC (RGBA16F).
  qglViewport(0, 0, down_w, down_h);
  GL_Ortho(0, down_w, down_h, 0, -1, 1);
  GL_ForceTexture(TMU_TEXTURE, TEXNUM_PP_SCENE);
  GL_ForceTexture(TMU_LIGHTMAP, TEXNUM_PP_DOF_COC);
  qglBindFramebuffer(GL_FRAMEBUFFER, FBO_DOF_0);
  GL_PostProcess(GLS_DOF_DOWNSAMPLE, 0, 0, down_w, down_h);

  // Pass 3: 22-tap bokeh disc gather with foreground/background split (RGBA16F).
  GL_ForceTexture(TMU_TEXTURE, TEXNUM_PP_DOF_0);
  qglBindFramebuffer(GL_FRAMEBUFFER, FBO_DOF_1);
  GL_PostProcess(GLS_DOF_BOKEH, 0, 0, down_w, down_h);

  // Pass 4: 4-tap tent filter (RGBA16F).
  GL_ForceTexture(TMU_TEXTURE, TEXNUM_PP_DOF_1);
  qglBindFramebuffer(GL_FRAMEBUFFER, FBO_DOF_0);
  GL_PostProcess(GLS_DOF_TENT, 0, 0, down_w, down_h);

  // Pass 5: Full-res combine with scene color and CoC before UI compositing.
  qglViewport(0, 0, scene_w, scene_h);
  GL_Ortho(0, scene_w, scene_h, 0, -1, 1);
  GL_ForceTexture(TMU_TEXTURE, TEXNUM_PP_SCENE);
  GL_ForceTexture(TMU_LIGHTMAP, TEXNUM_PP_DOF_COC);
  GL_ForceTexture(TMU_GLOWMAP, TEXNUM_PP_DOF_0);
  qglBindFramebuffer(GL_FRAMEBUFFER, target_fbo);
  GL_PostProcess(GLS_DOF, 0, 0, scene_w, scene_h);
}

static void GL_DestroyRetroPaletteLut(void) {
  if (gl_retro_palette_lut_texnum) {
    GL_ForgetTexture(gl_retro_palette_lut_texnum);
    qglDeleteTextures(1, &gl_retro_palette_lut_texnum);
    gl_retro_palette_lut_texnum = 0;
  }
  gl_retro_palette_lut_hash = 0;
  gl_retro_palette_lut_active = false;
}

static bool GL_EnsureRetroPaletteLut(void) {
  static cvar_t *cv_retro_cm = NULL;
  if (!cv_retro_cm)
    cv_retro_cm = Cvar_FindVar("r_retro_software_colormap");
  const uint8_t *cm = (Com_GameUsesQ1Runtime() && (!cv_retro_cm || cv_retro_cm->integer) &&
                       Q1_Colormap_IsLoaded())
                          ? Q1_Colormap_Data()
                          : NULL;
  uint64_t hash = R_Retro_HashPalette(d_8to24table) ^
                  (cm ? (Q1_Colormap_Hash() * UINT64_C(0x9e3779b97f4a7c15)) : 0u);
  if (gl_retro_palette_lut_texnum && gl_retro_palette_lut_hash == hash)
    return true;

  uint8_t *rgba = Z_TagMalloc(R_RETRO_PALETTE_LUT_BYTES, TAG_RENDERER);
  if (!rgba)
    return false;

  if (cm) {
    R_Retro_BuildColormapLut32(d_8to24table, cm, rgba);
  } else {
    R_Retro_BuildPaletteLut32(d_8to24table, rgba);
  }
  if (!gl_retro_palette_lut_texnum)
    qglGenTextures(1, &gl_retro_palette_lut_texnum);

  GL_ForceTexture(TMU_LUT, gl_retro_palette_lut_texnum);
  qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  qglTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, R_RETRO_PALETTE_LUT_WIDTH,
                R_RETRO_PALETTE_LUT_HEIGHT, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
  Z_Free(rgba);

  gl_retro_palette_lut_hash = hash;
  return gl_retro_palette_lut_texnum != 0;
}

void GL_UpdateRetro3DUniforms(bool enable_3d) {
  int out_w = max(glr.fd.width > 0 ? glr.fd.width : r_config.width, 1);
  int out_h = max(glr.fd.height > 0 ? glr.fd.height : r_config.height, 1);
  r_retro_3d_params_t retro3d = R_Retro_Build3DParams(
      enable_3d,
      r_psx && r_psx->integer != 0,
      !r_psx_snap || r_psx_snap->integer != 0,
      r_psx_affine ? r_psx_affine->value : R_PSX_DEFAULT_AFFINE,
      r_psx_res_height ? r_psx_res_height->integer : R_PSX_DEFAULT_RES_HEIGHT,
      r_n64 && r_n64->integer != 0,
      !r_n64_3point || r_n64_3point->integer != 0,
      out_w, out_h);
  gls.u_block.retro_3d[0] = retro3d.snap_x;
  gls.u_block.retro_3d[1] = retro3d.snap_y;
  gls.u_block.retro_3d[2] = retro3d.affine_strength;
  gls.u_block.retro_3d[3] = retro3d.n64_3point;
  gls.retro_3d_active = (retro3d.snap_x > 0.5f ||
                         retro3d.affine_strength > 0.001f ||
                         retro3d.n64_3point > 0.5f);
  gls.u_block_dirty = true;
}

static r_taa_history_state_t gl_taa_state;
static r_taa_frame_params_t gl_taa_params;
static GLuint gl_temporal_hist_tex;
static GLuint gl_temporal_hist_fbo;
static int gl_temporal_hist_w;
static int gl_temporal_hist_h;
static GLenum gl_temporal_hist_fmt;
static bool gl_temporal_hist_valid;
static mat4_t gl_cur_unjittered_vp;
static bool gl_cur_unjittered_vp_valid;

static void GL_DestroyTemporalHistoryTarget(void) {
  if (gl_temporal_hist_fbo && qglDeleteFramebuffers) {
    qglDeleteFramebuffers(1, &gl_temporal_hist_fbo);
  }
  if (gl_temporal_hist_tex && qglDeleteTextures) {
    GL_ForgetTexture(gl_temporal_hist_tex);
    qglDeleteTextures(1, &gl_temporal_hist_tex);
  }
  gl_temporal_hist_fbo = 0;
  gl_temporal_hist_tex = 0;
  gl_temporal_hist_w = 0;
  gl_temporal_hist_h = 0;
  gl_temporal_hist_fmt = 0;
  gl_temporal_hist_valid = false;
}

static bool GL_SyncTemporalHistoryTarget(bool need_hist, int w, int h, bool want_hdr) {
  if (!need_hist || w <= 0 || h <= 0 || !gl_static.use_shaders || !qglGenFramebuffers) {
    GL_DestroyTemporalHistoryTarget();
    return false;
  }
  const GLenum want_fmt = want_hdr ? GL_RGBA16F : GL_RGBA8;
  const GLenum want_type = want_hdr ? GL_FLOAT : GL_UNSIGNED_BYTE;
  if (gl_temporal_hist_tex && gl_temporal_hist_fbo &&
      gl_temporal_hist_w == w && gl_temporal_hist_h == h &&
      gl_temporal_hist_fmt == want_fmt) {
    return true;
  }
  GL_DestroyTemporalHistoryTarget();
  qglGenTextures(1, &gl_temporal_hist_tex);
  qglGenFramebuffers(1, &gl_temporal_hist_fbo);
  if (!gl_temporal_hist_tex || !gl_temporal_hist_fbo) {
    GL_DestroyTemporalHistoryTarget();
    return false;
  }
  GL_ForceTexture(TMU_REFRACT, gl_temporal_hist_tex);
  qglTexImage2D(GL_TEXTURE_2D, 0, (GLint)want_fmt, w, h, 0, GL_RGBA, want_type, NULL);
  qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  qglBindFramebuffer(GL_FRAMEBUFFER, gl_temporal_hist_fbo);
  qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                          GL_TEXTURE_2D, gl_temporal_hist_tex, 0);
  bool ok = (qglCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
  qglBindFramebuffer(GL_FRAMEBUFFER, 0);
  if (!ok) {
    GL_DestroyTemporalHistoryTarget();
    return false;
  }
  gl_temporal_hist_w = w;
  gl_temporal_hist_h = h;
  gl_temporal_hist_fmt = want_fmt;
  gl_temporal_hist_valid = false;
  return true;
}

static void GL_UpdatePostFxUniforms(bool bloom_active) {
  float bloom_threshold = Cvar_ClampValue(gl_bloom_threshold, 0.0f, 10.0f);
  float bloom_knee = Cvar_ClampValue(gl_bloom_knee, 0.0f, 1.0f);
  float bloom_intensity = Cvar_ClampValue(gl_bloom_intensity, 0.0f, 10.0f);
  const bsp_relight_t *rl = (gl_static.world.cache && !(glr.fd.rdflags & RDF_NOWORLDMODEL))
                          ? gl_static.world.cache->relight : NULL;
  if (rl && RLIT_AtmosphereEnabled() && rl->atmosphere.present && rl->atmosphere.has_post_process) {
    if (rl->atmosphere.has_bloom_threshold && !(gl_bloom_threshold->flags & CVAR_MODIFIED))
      bloom_threshold = Q_clipf(rl->atmosphere.bloom_threshold, 0.0f, 10.0f);
    if (rl->atmosphere.has_bloom_intensity && !(gl_bloom_intensity->flags & CVAR_MODIFIED))
      bloom_intensity = Q_clipf(rl->atmosphere.bloom_intensity, 0.0f, 10.0f);
  }
  float scene_saturation =
      bloom_active ? Cvar_ClampValue(gl_bloom_scene_saturation, 0.0f, 4.0f)
                   : 1.0f;
  float bloom_saturation = Cvar_ClampValue(gl_bloom_saturation, 0.0f, 4.0f);
  float bloom_firefly = Cvar_ClampValue(gl_bloom_firefly, 0.0f, 1000.0f);
  int bloom_levels = (int)gl_static.bloom_chain.level_count;
  if (bloom_levels < 1)
    bloom_levels = 1;

  gls.u_block.postfx_bloom[0] = bloom_threshold;
  gls.u_block.postfx_bloom[1] = bloom_knee;
  gls.u_block.postfx_bloom[2] = bloom_intensity;
  gls.u_block.postfx_bloom[3] = scene_saturation;

  gls.u_block.postfx_bloom2[0] = bloom_saturation;
  gls.u_block.postfx_bloom2[1] = gl_static.postfx_bloom_mrt ? 1.0f : 0.0f;
  gls.u_block.postfx_bloom2[2] = bloom_firefly;
  gls.u_block.postfx_bloom2[3] = (float)bloom_levels;

  bool hdr_enabled = gl_hdr && gl_hdr->integer && gl_static.hdr_active;
  int hdr_tonemap = hdr_enabled && gl_hdr_tonemap
                        ? R_Hdr_ClampTonemap(gl_hdr_tonemap->integer)
                        : R_HDR_TONEMAP_ACES;
  float hdr_exposure = hdr_enabled
                           ? R_Hdr_ClampExposure(gl_hdr_exposure->value)
                           : 1.0f;
  float hdr_white = hdr_enabled
                        ? R_Hdr_ClampWhite(gl_hdr_white->value)
                        : R_HDR_DEFAULT_WHITE;
  float hdr_gamma = hdr_enabled
                        ? R_Hdr_ClampGamma(gl_hdr_gamma->value)
                        : 1.0f;
  if (rl && RLIT_ColorPipelineEnabled() && rl->color_pipeline.present && hdr_enabled) {
    const rlit_color_pipeline_t *cp = &rl->color_pipeline;
    if (fabsf(cp->exposure) > 0.0001f) {
      hdr_exposure = R_Hdr_ClampExposure(hdr_exposure * powf(2.0f, Q_clipf(cp->exposure, -8.0f, 8.0f)));
    }
    if (cp->whitepoint > 1.01f && (!gl_hdr_white || !(gl_hdr_white->flags & CVAR_MODIFIED))) {
      hdr_white = R_Hdr_ClampWhite(cp->whitepoint);
    }
    if (cp->sdr_tonemap[0] && (!gl_hdr_tonemap || !(gl_hdr_tonemap->flags & CVAR_MODIFIED))) {
      if (!Q_stricmp(cp->sdr_tonemap, "aces"))             hdr_tonemap = R_HDR_TONEMAP_ACES;
      else if (!Q_stricmp(cp->sdr_tonemap, "agx"))         hdr_tonemap = R_HDR_TONEMAP_AGX;
      else if (!Q_stricmp(cp->sdr_tonemap, "pbr_neutral")) hdr_tonemap = R_HDR_TONEMAP_PBR_NEUTRAL;
      else if (!Q_stricmp(cp->sdr_tonemap, "reinhard"))    hdr_tonemap = R_HDR_TONEMAP_REINHARD;
    }
  }
  bool hdr_auto = hdr_enabled && gl_hdr_auto && gl_hdr_auto->integer;
  float hdr_auto_min = Cvar_ClampValue(gl_hdr_auto_min, 0.0001f, 10000.0f);
  float hdr_auto_max = Cvar_ClampValue(gl_hdr_auto_max, hdr_auto_min, 10000.0f);
  float hdr_auto_speed = Cvar_ClampValue(gl_hdr_auto_speed, 0.0f, 60.0f);
  float hdr_auto_alpha =
      hdr_auto ? R_Hdr_CalcAutoExposureAlpha(hdr_auto_speed, glr.fd.frametime)
               : 0.0f;
  float hdr_inv_white = hdr_enabled ? R_Hdr_CalcAcesInvWhite(hdr_white) : 1.0f;
  const bool allow_world_postfx = !(glr.fd.rdflags & RDF_NOWORLDMODEL);
  float display_gamma = allow_world_postfx ? GL_GetDisplayGamma() : 1.0f;

  static unsigned gl_auto_exposure_reg_seq = 0;
  const uint32_t exp_domain_key =
      (GL_IsLinearPipeline() ? 1u : 0u) |
      ((uint32_t)hdr_tonemap << 2) |
      (hdr_enabled ? 64u : 0u);
  if (gl_auto_exposure_reg_seq != r_registration_sequence ||
      R_ExposureGuard_ShouldSnap(&gl_exposure_guard, r_registration_sequence,
                                 exp_domain_key, glr.fd.vieworg)) {
    gl_auto_exposure_valid = false;
    gl_auto_exposure_reg_seq = r_registration_sequence;
  }

  gls.u_block.postfx_hdr[0] = hdr_exposure;
  gls.u_block.postfx_hdr[1] = hdr_inv_white;
  gls.u_block.postfx_hdr[2] = hdr_enabled ? hdr_gamma : 1.0f;
  gls.u_block.postfx_hdr[3] = hdr_enabled ? 1.0f : 0.0f;

  gls.u_block.postfx_hdr2[0] = (float)hdr_tonemap;
  gls.u_block.postfx_hdr2[1] = hdr_white;
  gls.u_block.postfx_hdr2[2] = display_gamma;
  gls.u_block.postfx_hdr2[3] = 0.0f;

  bool cc_enabled = gl_color_correction && gl_color_correction->integer;
  float cc_brightness =
      cc_enabled ? Cvar_ClampValue(gl_color_brightness, -1.0f, 1.0f) : 0.0f;
  float cc_contrast =
      cc_enabled ? Cvar_ClampValue(gl_color_contrast, 0.0f, 4.0f) : 1.0f;
  float cc_saturation =
      cc_enabled ? Cvar_ClampValue(gl_color_saturation, 0.0f, 4.0f) : 1.0f;
  float split_strength = Cvar_ClampValue(gl_color_split_strength, 0.0f, 1.0f);
  float split_balance = Cvar_ClampValue(gl_color_split_balance, -1.0f, 1.0f);
  float lut_intensity = Cvar_ClampValue(gl_color_lut_intensity, 0.0f, 1.0f);

  if (hdr_auto && !gl_auto_exposure_valid)
    hdr_auto_alpha = 1.0f;

  if (!gl_color_lut_valid)
    lut_intensity = 0.0f;

  gls.u_block.postfx_color[0] = cc_brightness;
  gls.u_block.postfx_color[1] = cc_contrast;
  gls.u_block.postfx_color[2] = cc_saturation;
  gls.u_block.postfx_color[3] = cc_enabled ? 1.0f : 0.0f;

  gls.u_block.postfx_tint[0] = cc_enabled ? gl_color_tint_value[0] : 1.0f;
  gls.u_block.postfx_tint[1] = cc_enabled ? gl_color_tint_value[1] : 1.0f;
  gls.u_block.postfx_tint[2] = cc_enabled ? gl_color_tint_value[2] : 1.0f;
  gls.u_block.postfx_tint[3] =
      (hdr_enabled && hdr_gamma > 1.0f) ? (1.0f / hdr_gamma) : 1.0f;

  gls.u_block.postfx_auto[0] = hdr_auto ? 1.0f : 0.0f;
  gls.u_block.postfx_auto[1] = hdr_auto_min;
  gls.u_block.postfx_auto[2] = hdr_auto_max;
  gls.u_block.postfx_auto[3] = hdr_auto_alpha;

  gls.u_block.postfx_split_shadow[0] = gl_color_split_shadow_value[0];
  gls.u_block.postfx_split_shadow[1] = gl_color_split_shadow_value[1];
  gls.u_block.postfx_split_shadow[2] = gl_color_split_shadow_value[2];
  gls.u_block.postfx_split_shadow[3] = 0.0f;

  gls.u_block.postfx_split_highlight[0] = gl_color_split_highlight_value[0];
  gls.u_block.postfx_split_highlight[1] = gl_color_split_highlight_value[1];
  gls.u_block.postfx_split_highlight[2] = gl_color_split_highlight_value[2];
  gls.u_block.postfx_split_highlight[3] = 0.0f;

  gls.u_block.postfx_split_params[0] = split_strength;
  gls.u_block.postfx_split_params[1] = split_balance;
  gls.u_block.postfx_split_params[2] =
      (Com_GameUsesQ1Runtime() && Q1_CL_DitherEnabled()) ? 1.0f : 0.0f;
  gls.u_block.postfx_split_params[3] = 0.0f;

  gls.u_block.postfx_lut[0] = lut_intensity;
  gls.u_block.postfx_lut[1] = gl_color_lut_valid ? gl_color_lut_size : 0.0f;
  gls.u_block.postfx_lut[2] =
      gl_color_lut_valid ? gl_color_lut_inv_width : 0.0f;
  gls.u_block.postfx_lut[3] =
      gl_color_lut_valid ? gl_color_lut_inv_height : 0.0f;
  {
    r_rend18_params_t r18;
    R_BlueNoise_GetParams(&r18);
    GL_SyncR18ColorLut();
    gl_r18_lut_active = r18.color_lut_active && gl_r18_lut_valid;
    if (gl_r18_lut_active) {
      gls.u_block.postfx_lut[0] = r18.color_lut_strength;
      gls.u_block.postfx_lut[1] = gl_r18_lut_size;
      gls.u_block.postfx_lut[2] = gl_r18_lut_inv_w;
      gls.u_block.postfx_lut[3] = gl_r18_lut_inv_h;
    }
    const int filter_mode =
        r_resolutionscale_filter ? R_ResolutionScale_ClampFilter(r_resolutionscale_filter->integer) : 0;
    const bool cas_on = allow_world_postfx && (filter_mode == R_RESCALE_FILTER_CAS);
    static cvar_t *cv_cas = NULL;
    if (!cv_cas)
      cv_cas = Cvar_FindVar("r_resolutionscale_sharpness");
    const float cas_sharp = cas_on ? (cv_cas ? Q_clipf(cv_cas->value, 0.0f, 1.0f) : 0.5f) : 0.0f;
    gls.u_block.r18_params[0] = r18.vogel_pcf ? 1.0f : 0.0f;
    gls.u_block.r18_params[1] = (float)r18.vogel_taps;
    gls.u_block.r18_params[2] = r18.cutout_density;
    gls.u_block.r18_params[3] = fmodf((float)r18.frame_index * 1.61803399f, 6.2831853f);
    gls.u_block.r18_params2[0] = r18.smoke_lighting ? 1.0f : 0.0f;
    gls.u_block.r18_params2[1] = r18.reactive_decals ? 1.0f : 0.0f;
    gls.u_block.r18_params2[2] = allow_world_postfx ? r18.scotopic_strength : 0.0f;
    gls.u_block.r18_params2[3] = cas_sharp;

    r_ssr_frame_params_t ssr_p;
    R_SSR_GetFrameParams(gl_config.hw_caps.effective_tier, &ssr_p);
    if (ssr_p.ssr_effective >= R_SSR_MODE_RT) {
      static bool gl_warned_rt_ssr = false;
      if (!gl_warned_rt_ssr) {
        gl_warned_rt_ssr = true;
        Com_WPrintf("OpenGL: raytraced reflections (r_ssr 3) require the Vulkan renderer (r_renderer vulkan); falling back to Quality SSR.\n");
      }
      ssr_p.ssr_effective = 2;
    }
    const bool cs_on = allow_world_postfx && gl_static.postfx_dof && ssr_p.contact_shadows;
    const bool ssr_on = allow_world_postfx && gl_static.postfx_dof && (ssr_p.ssr_effective > 0);
    const bool taa_on = allow_world_postfx && gl_static.postfx_dof && gl_taa_params.taa_effective;
    const bool need_hist = taa_on || (ssr_on && ssr_p.ssr_effective >= 2);
    const bool hist_hdr = gl_static.hdr_active;
    const int hist_w = max(glr.framebuffer_width ? glr.framebuffer_width : glr.render_width, 1);
    const int hist_h = max(glr.framebuffer_height ? glr.framebuffer_height : glr.render_height, 1);
    const bool hist_ready = GL_SyncTemporalHistoryTarget(need_hist, hist_w, hist_h, hist_hdr);
    const bool hist_usable = hist_ready && gl_temporal_hist_valid && !gl_taa_params.reset_history;

    gls.u_block.r14_ssr[0] = ssr_on ? (float)ssr_p.ssr_effective : 0.0f;
    gls.u_block.r14_ssr[1] = ssr_p.ssr_max_roughness;
    gls.u_block.r14_ssr[2] = ssr_p.ssr_thickness;
    gls.u_block.r14_ssr[3] = cs_on ? ssr_p.contact_shadows_strength : 0.0f;
    gls.u_block.r14_contact[0] = cs_on ? 1.0f : 0.0f;
    gls.u_block.r14_contact[1] = ssr_p.contact_shadows_distance;
    gls.u_block.r14_contact[2] = taa_on ? 1.0f : 0.0f;
    gls.u_block.r14_contact[3] = taa_on ? gl_taa_params.taa_sharpness : 0.0f;
    if (cs_on) {
      vec3_t vf, vr, vu, wdir = { 0.35f, 0.25f, 0.90f };
      const r_map_lighting_info_t *mli = R_MapLights_GetLastInfo();
      if (mli && mli->sun_active) {
        VectorNegate(mli->sun_dir, wdir);
      } else if (glr.fd.num_dlights > 0 && glr.fd.dlights) {
        const dlight_t *best = NULL;
        float best_score = 0.0f;
        for (int i = 0; i < glr.fd.num_dlights; ++i) {
          const dlight_t *dl = &glr.fd.dlights[i];
          if (dl->radius <= 1.0f)
            continue;
          float d = Distance(dl->origin, glr.fd.vieworg);
          float sc = dl->radius / max(d, 32.0f);
          if (sc > best_score) {
            best_score = sc;
            best = dl;
          }
        }
        if (best) {
          VectorSubtract(best->origin, glr.fd.vieworg, wdir);
          if (VectorNormalize(wdir) < 1e-4f) {
            VectorSet(wdir, 0.35f, 0.25f, 0.90f);
          }
        }
      }
      VectorNormalize(wdir);
      AngleVectors(glr.fd.viewangles, vf, vr, vu);
      gls.u_block.r14_contact_dir[0] = DotProduct(wdir, vr);
      gls.u_block.r14_contact_dir[1] = DotProduct(wdir, vu);
      gls.u_block.r14_contact_dir[2] = DotProduct(wdir, vf);
      gls.u_block.r14_contact_dir[3] = 1.0f;
    } else {
      Vector4Clear(gls.u_block.r14_contact_dir);
    }
    gls.u_block.r19_taa[0] = taa_on ? 1.0f : 0.0f;
    gls.u_block.r19_taa[1] = (taa_on && hist_usable) ? 1.0f : 0.0f;
    gls.u_block.r19_taa[2] = taa_on ? gl_taa_params.taa_sharpness : 0.0f;
    gls.u_block.r19_taa[3] = (ssr_on && ssr_p.ssr_effective >= 2 && hist_usable) ? 1.0f : 0.0f;
    bool reproj_populated = false;
    if (hist_usable && gl_cur_unjittered_vp_valid && gl_taa_state.valid) {
      R_TAA_ComputeReprojMatrix(gl_cur_unjittered_vp, gl_taa_state.prev_view_proj,
                                gls.u_block.r19_reproj);
      reproj_populated = true;
    } else {
      memset(gls.u_block.r19_reproj, 0, sizeof(gls.u_block.r19_reproj));
      gls.u_block.r19_reproj[0] = gls.u_block.r19_reproj[5] =
          gls.u_block.r19_reproj[10] = gls.u_block.r19_reproj[15] = 1.0f;
    }

    r_motion_blur_config_t mb_cfg;
    R_MotionBlur_GetConfig(&mb_cfg);
    if (!mb_cfg.enabled) {
      R_MotionBlur_Reset(&gl_mb_state);
      gls.u_block.present_fx[0] = 0.0f;
      gls.u_block.present_fx[1] = 0.0f;
      Vector4Clear(gls.u_block.motion_blur);
    } else if (allow_world_postfx) {
      r_motion_blur_frame_input_t mb_in;
      memset(&mb_in, 0, sizeof(mb_in));
      mb_in.map_gen = r_registration_sequence;
      mb_in.width = (uint32_t)max(glr.render_width ? glr.render_width : glr.fd.width, 1);
      mb_in.height = (uint32_t)max(glr.render_height ? glr.render_height : glr.fd.height, 1);
      VectorCopy(glr.fd.vieworg, mb_in.vieworg);
      VectorCopy(glr.fd.viewangles, mb_in.viewangles);
      mb_in.fov_x = glr.fd.fov_x > 1.0f ? glr.fd.fov_x : 90.0f;
      mb_in.fov_y = glr.fd.fov_y > 1.0f ? glr.fd.fov_y : 60.0f;
      mb_in.dt = glr.fd.frametime;
      mb_in.cur_view_proj = gl_cur_unjittered_vp_valid ? gl_cur_unjittered_vp : NULL;
      mb_in.depth_available = gl_static.postfx_dof;

      r_motion_blur_frame_output_t mb_out;
      R_MotionBlur_EvaluateFrame(&gl_mb_state, &mb_cfg, &mb_in, &mb_out);
      if (mb_out.active) {
        gls.u_block.present_fx[0] = mb_out.fallback_vel[0];
        gls.u_block.present_fx[1] = mb_out.fallback_vel[1];
        gls.u_block.motion_blur[0] = mb_out.shutter_scale;
        gls.u_block.motion_blur[1] = mb_out.max_radius;
        gls.u_block.motion_blur[2] = (float)mb_out.sample_count;
        gls.u_block.motion_blur[3] = mb_out.depth_reproj ? 1.0f : 0.0f;
        if (mb_out.depth_reproj && !reproj_populated) {
          memcpy(gls.u_block.r19_reproj, mb_out.reproj_matrix,
                 sizeof(gls.u_block.r19_reproj));
        }
      } else {
        gls.u_block.present_fx[0] = 0.0f;
        gls.u_block.present_fx[1] = 0.0f;
        Vector4Clear(gls.u_block.motion_blur);
      }
    } else {
      gls.u_block.present_fx[0] = 0.0f;
      gls.u_block.present_fx[1] = 0.0f;
      Vector4Clear(gls.u_block.motion_blur);
    }

    const uint64_t hist_vram = (hist_ready && gl_temporal_hist_tex)
        ? (uint64_t)hist_w * (uint64_t)hist_h * (hist_hdr ? 8ULL : 4ULL) : 0ULL;
    r_ssr_stats_t ssr_st = {
      .ssr_mode = ssr_on ? ssr_p.ssr_effective : 0,
      .contact_shadows = cs_on,
      .target_width = ssr_on ? (uint32_t)hist_w : 0u,
      .target_height = ssr_on ? (uint32_t)hist_h : 0u,
      .vram_bytes = (ssr_on && ssr_p.ssr_effective >= 2 && !taa_on) ? hist_vram : 0ULL,
      .gpu_ms = 0.0f,
    };
    R_SSR_SetRuntimeStats(&ssr_st);
    r_taa_stats_t taa_st = {
      .active = taa_on,
      .cas_active = cas_on,
      .scene_w = taa_on ? (uint32_t)hist_w : 0u,
      .scene_h = taa_on ? (uint32_t)hist_h : 0u,
      .vram_bytes = taa_on ? hist_vram : 0ULL,
      .resets = gl_taa_state.reset_count,
      .gpu_ms = 0.0f,
    };
    R_TAA_SetRuntimeStats(&taa_st);
  }

  r_retro_post_params_t retro_post = R_Retro_BuildPostParams(
      allow_world_postfx,
      r_retro_software && r_retro_software->integer != 0,
      !r_retro_software_palette || r_retro_software_palette->integer != 0,
      r_retro_software_dither ? r_retro_software_dither->integer
                              : R_RETRO_SOFT_DEFAULT_DITHER,
      r_retro_software_res_height ? r_retro_software_res_height->integer
                                  : R_RETRO_SOFT_DEFAULT_RES_HEIGHT,
      r_psx && r_psx->integer != 0,
      !r_psx_dither || r_psx_dither->integer != 0,
      r_psx_res_height ? r_psx_res_height->integer : R_PSX_DEFAULT_RES_HEIGHT,
      r_n64 && r_n64->integer != 0,
      r_n64_vi_blur ? r_n64_vi_blur->value : R_N64_DEFAULT_VI_BLUR,
      !r_n64_dither || r_n64_dither->integer != 0,
      r_n64_res_height ? r_n64_res_height->integer : R_N64_DEFAULT_RES_HEIGHT,
      r_voodoo && r_voodoo->integer != 0,
      r_voodoo_dither ? r_voodoo_dither->integer : R_VOODOO_DEFAULT_DITHER,
      r_voodoo_filter ? r_voodoo_filter->value : R_VOODOO_DEFAULT_FILTER,
      r_voodoo_gamma ? r_voodoo_gamma->value : R_VOODOO_DEFAULT_GAMMA,
      r_voodoo_res_height ? r_voodoo_res_height->integer
                          : R_VOODOO_DEFAULT_RES_HEIGHT,
      max(glr.fd.width, 1), max(glr.fd.height, 1));
  gl_retro_palette_lut_active =
      retro_post.uses_palette_lut && GL_EnsureRetroPaletteLut();
  if (retro_post.uses_palette_lut && !gl_retro_palette_lut_active)
    retro_post.controls[2] = 0.0f;
  if (gl_retro_palette_lut_active)
    gls.u_block.postfx_lut[0] = 0.0f;
  gls.u_block.postfx_voodoo[0] = retro_post.controls[0];
  gls.u_block.postfx_voodoo[1] = retro_post.controls[1];
  gls.u_block.postfx_voodoo[2] = retro_post.controls[2];
  gls.u_block.postfx_voodoo[3] = retro_post.controls[3];
  gls.u_block.postfx_voodoo2[0] = retro_post.grid[0];
  gls.u_block.postfx_voodoo2[1] = retro_post.grid[1];
  gls.u_block.postfx_voodoo2[2] = retro_post.grid[2];
  gls.u_block.postfx_voodoo2[3] = retro_post.grid[3];

  const bool linear_pipe = GL_IsLinearPipeline();
  const int cal_mode = r_hdrOutputCalibration
      ? R_HdrOutput_ClampCalibration(r_hdrOutputCalibration->integer) : 0;
  const float paper_white = VID_GetEffectivePaperWhiteNits(
      r_hdrOutputPaperWhite ? r_hdrOutputPaperWhite->value : R_HDR_PAPER_WHITE_DEFAULT);
  const float max_nits = r_hdrOutputMaxNits
      ? R_HdrOutput_ClampMaxNits(r_hdrOutputMaxNits->value)
      : R_HDR_MAX_NITS_DEFAULT;
  gls.u_block.hdr_out_params[0] = linear_pipe ? 1.0f : 0.0f;
  gls.u_block.hdr_out_params[1] = (!r_outputDither || r_outputDither->integer) ? 1.0f : 0.0f;
  gls.u_block.hdr_out_params[2] = allow_world_postfx ? (float)cal_mode : 0.0f;
  gls.u_block.hdr_out_params[3] = lm.is_hdr ? 1.0f : 0.0f;
  gls.u_block.hdr_out_params2[0] = paper_white;
  gls.u_block.hdr_out_params2[1] = max_nits;
  gls.u_block.hdr_out_params2[2] = (r_gamma_ui && r_gamma_ui->integer) ? 1.0f : 0.0f;
  gls.u_block.hdr_out_params2[3] = (r_celShadingSteps && r_celShadingSteps->integer >= 2)
      ? (float)Q_clip(r_celShadingSteps->integer, 2, 8) : 0.0f;
  {
    const r_map_lighting_info_t *ml = R_MapLights_GetLastInfo();
    const int ssao_mode = allow_world_postfx && gl_static.postfx_dof
        ? R_MapLights_GetSsaoMode() : 0;
    const float fov_y = Q_clipf(glr.fd.fov_y > 1.0f ? glr.fd.fov_y : 75.0f, 10.0f, 170.0f);
    gls.u_block.r11_ssao[0] = (float)ssao_mode;
    gls.u_block.r11_ssao[1] = ml ? ml->ssao_strength : 0.75f;
    gls.u_block.r11_ssao[2] = ml ? ml->ssao_radius : 18.0f;
    gls.u_block.r11_ssao[3] = tanf(DEG2RAD(fov_y * 0.5f));
  }
  gls.u_block_dirty = true;
}

static void GL_UpdateAutoExposure(void) {
  bool hdr_auto =
      gls.u_block.postfx_hdr[3] > 0.5f && gls.u_block.postfx_auto[0] > 0.5f;

  if (!hdr_auto) {
    gl_auto_exposure_valid = false;
    gl_auto_exposure_index = 0;
    return;
  }

  // Pass 1: 16x16 linear-light log-luminance reduction directly from mip 0
  // (4x4 stratified taps per texel = 64x64 viewport coverage).
  qglBindFramebuffer(GL_FRAMEBUFFER, FBO_LUMA);
  qglViewport(0, 0, 16, 16);
  GL_Ortho(0, 16, 16, 0, -1, 1);
  GL_ForceTexture(TMU_TEXTURE, TEXNUM_PP_SCENE);
  GL_PostProcess(GLS_LUMA_DOWNSAMPLE, 0, 0, 16, 16);

  // Pass 2: 1x1 temporal adaptation averaging the 16x16 log-luma map via 8x8
  // hardware-bilinear taps.
  int src = gl_auto_exposure_index;
  int dst = 1 - src;
  GLuint src_tex = src ? TEXNUM_PP_EXPOSURE_1 : TEXNUM_PP_EXPOSURE_0;
  GLuint dst_fbo = dst ? FBO_EXPOSURE_1 : FBO_EXPOSURE_0;
  const bool first_update = !gl_auto_exposure_valid;
  const float adaptation_alpha = gls.u_block.postfx_auto[3];

  // Start from the current scene target instead of slowly adapting from an
  // arbitrary previous value. The textures are initialized to identity as a
  // defensive fallback, but the first update should not depend on them.
  if (first_update) {
    gls.u_block.postfx_auto[3] = 1.0f;
    gls.u_block_dirty = true;
  }

  qglBindFramebuffer(GL_FRAMEBUFFER, dst_fbo);

  qglViewport(0, 0, 1, 1);
  GL_Ortho(0, 1, 1, 0, -1, 1);

  GL_ForceTexture(TMU_TEXTURE, TEXNUM_PP_LUMA);
  GL_ForceTexture(TMU_EXPOSURE, src_tex);
  GL_PostProcess(GLS_EXPOSURE_UPDATE, 0, 0, 1, 1);

  if (first_update) {
    gls.u_block.postfx_auto[3] = adaptation_alpha;
    gls.u_block_dirty = true;
  }

  GL_Setup2D();

  gl_auto_exposure_index = dst;
  gl_auto_exposure_valid = true;
}

static void GL_DrawPostProcess(pp_flags_t flags, GLuint base_tex,
                               GLuint target_fbo, bool bloom_built) {
  bool waterwarp = (flags & PP_WATERWARP) != 0;
  bool bloom = (flags & PP_BLOOM) != 0;
  bool postfx = (flags & PP_POSTFX) != 0;

  glStateBits_t bits = GLS_DEFAULT;
  if (postfx)
    bits |= GLS_POSTFX;
  if (waterwarp)
    bits |= GLS_WARP_ENABLE;

  if (q_unlikely(gl_showbloom->integer) && bloom && bloom_built) {
    GL_ForceTexture(TMU_TEXTURE, TEXNUM_PP_BLUR_0);
    GLuint exposure_tex =
        gl_auto_exposure_valid
            ? (gl_auto_exposure_index ? TEXNUM_PP_EXPOSURE_1
                                      : TEXNUM_PP_EXPOSURE_0)
            : TEXNUM_WHITE;
    GL_ForceTexture(TMU_EXPOSURE, exposure_tex);
    bits = GLS_BLOOM_SHOW;
  } else {
    GL_ForceTexture(TMU_TEXTURE, base_tex);
    if (bloom) {
      GL_ForceTexture(TMU_LIGHTMAP,
                      bloom_built ? TEXNUM_PP_BLUR_0 : TEXNUM_BLACK);
      bits |= GLS_BLOOM_OUTPUT;
    }
    if (postfx) {
      GLuint exposure_tex =
          gl_auto_exposure_valid
              ? (gl_auto_exposure_index ? TEXNUM_PP_EXPOSURE_1
                                        : TEXNUM_PP_EXPOSURE_0)
              : TEXNUM_WHITE;
      GLuint lut_tex =
          (gl_retro_palette_lut_active && gl_retro_palette_lut_texnum)
              ? gl_retro_palette_lut_texnum
              : ((gl_r18_lut_active && gl_r18_lut_valid)
                     ? gl_r18_lut_texnum
                     : (gl_color_lut_valid ? gl_color_lut_texnum : TEXNUM_WHITE));
      GL_ForceTexture(TMU_EXPOSURE, exposure_tex);
      GL_ForceTexture(TMU_LUT, lut_tex);
      GL_ForceTexture(TMU_REFLECT,
                      gl_static.postfx_dof ? TEXNUM_PP_DEPTH : TEXNUM_WHITE);
      GL_ForceTexture(TMU_REFRACT,
                      (gl_temporal_hist_tex && gl_temporal_hist_valid)
                          ? gl_temporal_hist_tex : base_tex);
      GL_Volumetrics_BindForPostFx();
    }
  }

  const bool use_nearest_upscale =
      !(q_unlikely(gl_showbloom->integer) && bloom && bloom_built) &&
      R_ResolutionScale_UseNearestUpscale(
          r_resolutionscale_filter ? r_resolutionscale_filter->integer : 0,
          (uint32_t)max(glr.render_width, 1),
          (uint32_t)max(glr.render_height, 1),
          (uint32_t)max(glr.fd.width, 1),
          (uint32_t)max(glr.fd.height, 1));
  if (use_nearest_upscale) {
    GL_ForceTexture(TMU_TEXTURE, base_tex);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  }

  qglBindFramebuffer(GL_FRAMEBUFFER, target_fbo);
  int vx, vy, vw, vh;
  gl_pixel_rect_to_virtual(glr.fd.x, glr.fd.y, glr.fd.width, glr.fd.height, &vx,
                           &vy, &vw, &vh);
  gls.u_block.crt_texel[0] = vw > 0 ? (1.0f / (float)vw) : 0.0f;
  gls.u_block.crt_texel[1] = vh > 0 ? (1.0f / (float)vh) : 0.0f;
  gls.u_block.crt_texel[2] = (float)max(vw, 1);
  gls.u_block.crt_texel[3] = (float)max(vh, 1);
  gls.u_block_dirty = true;
  GL_PostProcess(bits, vx, vy, vw, vh);

  if (use_nearest_upscale) {
    GL_ForceTexture(TMU_TEXTURE, base_tex);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  }
}

static int32_t gl_waterwarp_modified = 0;
static int32_t gl_bloom_modified = 0;
static int32_t gl_bloom_iterations_modified = 0;
static int32_t gl_bloom_levels_modified = 0;
static int32_t gl_bloom_downscale_modified = 0;
static int32_t gl_hdr_modified = 0;
static int32_t gl_hdr_auto_modified = 0;
static bool gl_postfx_allocated = false;
static int32_t gl_color_split_strength_modified = 0;
static int32_t gl_color_lut_modified = 0;
static int32_t gl_color_lut_intensity_modified = 0;
static int32_t r_dof_allow_stencil_modified = 0;
static bool gl_crt_allocated = false;
static int32_t gl_warp_refraction_modified = 0;
static uint32_t gl_liquids_cvar_stamp = 0;
static int32_t gl_multisamples_modified = 0;

static r_crt_params_t GL_BuildCrtParams(int width, int height) {
  return R_Crt_BuildParams(
      r_crt && r_crt->integer != 0,
      r_crt_amount ? r_crt_amount->value : R_CRT_DEFAULT_AMOUNT,
      r_crt_scanline_strength ? r_crt_scanline_strength->value
                              : R_CRT_DEFAULT_SCANLINE_STRENGTH,
      r_crt_mask_strength ? r_crt_mask_strength->value
                          : R_CRT_DEFAULT_MASK_STRENGTH,
      r_crt_curvature ? r_crt_curvature->value : R_CRT_DEFAULT_CURVATURE,
      r_crt_chromatic ? r_crt_chromatic->value : R_CRT_DEFAULT_CHROMATIC,
      (float)Sys_Milliseconds() * 0.001f, width, height);
}

static r_display_signal_params_t GL_BuildDisplaySignalParams(void) {
  return R_DisplaySignal_BuildParams(
      r_signal_ntsc ? r_signal_ntsc->integer : R_SIGNAL_NTSC_OFF,
      r_signal_ntsc_strength ? r_signal_ntsc_strength->value
                             : R_SIGNAL_NTSC_DEFAULT_STRENGTH,
      r_display_lcd && r_display_lcd->integer != 0,
      r_display_lcd_grid ? r_display_lcd_grid->value : R_DISPLAY_LCD_DEFAULT_GRID,
      r_display_lcd_ghosting ? r_display_lcd_ghosting->value
                             : R_DISPLAY_LCD_DEFAULT_GHOSTING,
      r_display_mono ? r_display_mono->integer : R_DISPLAY_MONO_OFF,
      r_display_mono_persistence ? r_display_mono_persistence->value
                                 : R_DISPLAY_MONO_DEFAULT_PERSIST);
}

static uint32_t gl_display_signal_frame = 0;

static void GL_SetCrtUniforms(int width, int height,
                              const r_crt_params_t *crt,
                              const r_display_signal_params_t *sig,
                              bool history_valid) {
  gls.u_block.crt_params[0] = crt->active ? crt->amount : 0.0f;
  gls.u_block.crt_params[1] = crt->scanline_strength;
  gls.u_block.crt_params[2] = crt->mask_strength;
  gls.u_block.crt_params[3] = crt->curvature;

  gls.u_block.crt_params2[0] = crt->chromatic;
  gls.u_block.crt_params2[1] = crt->time_seconds;
  gls.u_block.crt_params2[2] = crt->inv_width;
  gls.u_block.crt_params2[3] = crt->inv_height;

  gls.u_block.crt_texel[0] = crt->inv_width;
  gls.u_block.crt_texel[1] = crt->inv_height;
  gls.u_block.crt_texel[2] = crt->width;
  gls.u_block.crt_texel[3] = crt->height;

  gls.u_block.crt_signal[0] = (float)sig->ntsc_mode;
  gls.u_block.crt_signal[1] = sig->ntsc_strength;
  gls.u_block.crt_signal[2] = sig->lcd_enabled ? 1.0f : 0.0f;
  gls.u_block.crt_signal[3] = sig->lcd_grid;

  gls.u_block.crt_display[0] = history_valid ? sig->lcd_ghosting : 0.0f;
  gls.u_block.crt_display[1] = (float)sig->mono_mode;
  gls.u_block.crt_display[2] = history_valid ? sig->mono_persistence : 0.0f;
  gls.u_block.crt_display[3] = (float)(gl_display_signal_frame & 3u);

  gls.u_block_dirty = true;
}

static void GL_R_DrawMenuBlur(float strength) {
  static const char *last_decline = NULL;
  r_menu_blur_plan_t plan;

  if (r_config.width <= 0 || r_config.height <= 0 ||
      !R_MenuBlur_Plan(strength, (uint32_t)r_config.width,
                       (uint32_t)r_config.height, &plan)) {
    return;
  }

  if (!gl_static.use_shaders || !qglBindFramebuffer || !qglBlitFramebuffer) {
    const char *reason = "framebuffer shader path unavailable";
    if (last_decline != reason) {
      Com_DPrintf("OpenGL menu soft focus declined: %s\n", reason);
      last_decline = reason;
    }
    return;
  }

  GL_Flush2D();

  if (!GL_EnsureMenuBlurFramebuffers((int)plan.half_width, (int)plan.half_height,
                                     (int)plan.level_width, (int)plan.level_height)) {
    const char *reason = "pyramid framebuffers unavailable";
    if (last_decline != reason) {
      Com_DPrintf("OpenGL menu soft focus declined: %s\n", reason);
      last_decline = reason;
    }
    return;
  }
  last_decline = NULL;

  const int phys_h = R_PhysicalHeight();
  const int gl_crop_y = phys_h - (r_config.crop_y + r_config.height);
  const int half_w = (int)plan.half_width;
  const int half_h = (int)plan.half_height;
  const int level_w = (int)plan.level_width;
  const int level_h = (int)plan.level_height;

  GL_Setup2D();
  qglDisable(GL_SCISSOR_TEST);
  draw.scissor = false;

  /* Exact 2:1 halving: default framebuffer active rect -> half-res pyramid level. */
  qglBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
  qglBindFramebuffer(GL_DRAW_FRAMEBUFFER, FBO_MENU_BLUR_HALF);
  qglBlitFramebuffer(r_config.crop_x, gl_crop_y,
                     r_config.crop_x + r_config.width,
                     gl_crop_y + r_config.height,
                     0, 0, half_w, half_h,
                     GL_COLOR_BUFFER_BIT, GL_LINEAR);

  /* Second exact 2:1 halving: half-res -> 1/4-res blur level. */
  qglBindFramebuffer(GL_READ_FRAMEBUFFER, FBO_MENU_BLUR_HALF);
  qglBindFramebuffer(GL_DRAW_FRAMEBUFFER, FBO_MENU_BLUR_0);
  qglBlitFramebuffer(0, 0, half_w, half_h,
                     0, 0, level_w, level_h,
                     GL_COLOR_BUFFER_BIT, GL_LINEAR);

  /* Four separable H+V passes at 1/4 resolution with linearly growing sigmas. */
  qglViewport(0, 0, level_w, level_h);
  GL_Ortho(0, level_w, level_h, 0, -1, 1);

  for (uint32_t i = 0; i < plan.pass_count; i++) {
    const float spacing = R_MenuBlur_TapSpacing(
        plan.pass_sigma[i], R_MENU_BLUR_KERNEL_VARIANCE_LINEAR3);
    const float tap = spacing * R_MENU_BLUR_LINEAR3_TAP;

    gls.u_block.postfx_bloom_pass[0] = tap / (float)level_w;
    gls.u_block.postfx_bloom_pass[1] = 0.0f;
    gls.u_block.postfx_bloom_pass[2] = 1.0f;
    gls.u_block.postfx_bloom_pass[3] = 0.0f;
    gls.u_block_dirty = true;
    GL_ForceTexture(TMU_TEXTURE, TEXNUM_PP_MENU_BLUR_0);
    qglBindFramebuffer(GL_FRAMEBUFFER, FBO_MENU_BLUR_1);
    GL_PostProcess(GLS_MENU_BLUR, 0, 0, level_w, level_h);

    gls.u_block.postfx_bloom_pass[0] = 0.0f;
    gls.u_block.postfx_bloom_pass[1] = tap / (float)level_h;
    gls.u_block.postfx_bloom_pass[2] = 1.0f;
    gls.u_block.postfx_bloom_pass[3] = 0.0f;
    gls.u_block_dirty = true;
    GL_ForceTexture(TMU_TEXTURE, TEXNUM_PP_MENU_BLUR_1);
    qglBindFramebuffer(GL_FRAMEBUFFER, FBO_MENU_BLUR_0);
    GL_PostProcess(GLS_MENU_BLUR, 0, 0, level_w, level_h);
  }

  /* Restore default framebuffer 2D viewport/crop and composite soft-focus copy. */
  qglBindFramebuffer(GL_FRAMEBUFFER, 0);
  GL_Setup2D();
  gls.u_block.postfx_bloom_pass[0] = 0.0f;
  gls.u_block.postfx_bloom_pass[1] = 0.0f;
  gls.u_block.postfx_bloom_pass[2] = plan.alpha;
  gls.u_block.postfx_bloom_pass[3] = 0.0f;
  gls.u_block_dirty = true;
  GL_ForceTexture(TMU_TEXTURE, TEXNUM_PP_MENU_BLUR_0);
  GL_PostProcess(GLS_MENU_BLUR | GLS_BLEND_BLEND, 0, 0,
                 r_config.width, r_config.height);
}

static void GL_DrawCrtEndFrame(void) {
  if (!gl_static.use_shaders || !qglBlitFramebuffer ||
      r_config.width <= 0 || r_config.height <= 0)
    return;

  r_crt_params_t crt = GL_BuildCrtParams(r_config.width, r_config.height);
  r_display_signal_params_t sig = GL_BuildDisplaySignalParams();
  if (!crt.active && !sig.active) {
    GL_EnsureCrtFramebuffer(0, 0);
    GL_EnsureCrtHistoryFramebuffer(0, 0, NULL);
    return;
  }

  if (!GL_EnsureCrtFramebuffer(r_config.width, r_config.height))
    return;

  bool hist_fresh = false;
  bool hist_ready = false;
  if (sig.needs_history) {
    hist_ready = GL_EnsureCrtHistoryFramebuffer(r_config.width, r_config.height,
                                                &hist_fresh);
  } else {
    GL_EnsureCrtHistoryFramebuffer(0, 0, NULL);
  }
  const bool hist_valid = hist_ready && !hist_fresh;

  const int phys_h = R_PhysicalHeight();
  const int gl_crop_y = phys_h - (r_config.crop_y + r_config.height);

  GL_Setup2D();
  qglDisable(GL_SCISSOR_TEST);
  qglBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
  qglBindFramebuffer(GL_DRAW_FRAMEBUFFER, FBO_CRT);
  qglBlitFramebuffer(r_config.crop_x, gl_crop_y,
                     r_config.crop_x + r_config.width,
                     gl_crop_y + r_config.height,
                     0, 0, r_config.width, r_config.height,
                     GL_COLOR_BUFFER_BIT, GL_NEAREST);
  qglBindFramebuffer(GL_FRAMEBUFFER, 0);
  if (R_CropActive()) {
    qglEnable(GL_SCISSOR_TEST);
    qglScissor(r_config.crop_x, gl_crop_y, r_config.width, r_config.height);
  }

  GL_SetCrtUniforms(r_config.width, r_config.height, &crt, &sig, hist_valid);
  GL_ForceTexture(TMU_TEXTURE, TEXNUM_PP_CRT);
  GL_ForceTexture(TMU_LIGHTMAP, hist_valid ? TEXNUM_PP_CRT_HIST : TEXNUM_PP_CRT);
  GL_PostProcess(GLS_CRT, 0, 0, r_config.width, r_config.height);

  if (hist_ready) {
    qglDisable(GL_SCISSOR_TEST);
    qglBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    qglBindFramebuffer(GL_DRAW_FRAMEBUFFER, FBO_CRT_HIST);
    qglBlitFramebuffer(r_config.crop_x, gl_crop_y,
                       r_config.crop_x + r_config.width,
                       gl_crop_y + r_config.height,
                       0, 0, r_config.width, r_config.height,
                       GL_COLOR_BUFFER_BIT, GL_NEAREST);
    qglBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (R_CropActive()) {
      qglEnable(GL_SCISSOR_TEST);
      qglScissor(r_config.crop_x, gl_crop_y, r_config.width, r_config.height);
    }
  }
  gl_display_signal_frame++;
}

static pp_flags_t GL_BindFramebuffer(void) {
  pp_flags_t flags = PP_NONE;
  bool resized = false;
  bool dof_requested = false;
  bool postfx_enabled = false;
  bool hdr_requested = false;

  if (!gl_static.use_shaders)
    return PP_NONE;

  {
    r_liquid_uw_warp_t uw_warp;
    R_Liquids_GetUnderwaterWarp(gl_waterwarp->integer != 0,
                                glr.render_width, glr.render_height, &uw_warp);
    if ((glr.fd.rdflags & RDF_UNDERWATER) && uw_warp.enabled)
      flags |= PP_WATERWARP;
  }

  if (!(glr.fd.rdflags & RDF_NOWORLDMODEL) && gl_bloom->integer)
    flags |= PP_BLOOM;

  bool dof_enabled = (r_dof && r_dof->integer != 0);
  r_dof_dispatch_t dof = GL_BuildDofParams();
  dof_requested = dof.active && !(glr.fd.rdflags & RDF_NOWORLDMODEL);
  if (dof_requested)
    flags |= PP_DOF;

  bool refract_active = R_Liquids_RefractionActive(gl_warp_refraction->value) &&
                        gl_static.world.has_trans_warp &&
                        !(glr.fd.rdflags & RDF_NOWORLDMODEL);
  if (refract_active)
    flags |= PP_REFRACT;

  if (glr.render_width != glr.fd.width || glr.render_height != glr.fd.height)
    flags |= PP_RESCALE;

  const bool allow_world_postfx = !(glr.fd.rdflags & RDF_NOWORLDMODEL);
  if (allow_world_postfx) {
    if (gl_bloom->integer)
      postfx_enabled = true;
    if (gl_color_correction && gl_color_correction->integer)
      postfx_enabled = true;
    // Split toning and LUT grading are independent final-shader stages. They
    // must allocate the post target even when the broader colour-correction
    // stage is disabled; otherwise their uniforms are populated but no final
    // pass ever executes.
    if (gl_color_split_strength && gl_color_split_strength->value > 0.0f)
      postfx_enabled = true;
    if (gl_color_lut_valid && gl_color_lut_intensity &&
        gl_color_lut_intensity->value > 0.0f)
      postfx_enabled = true;
    if (Com_GameUsesQ1Runtime() && Q1_CL_DitherEnabled())
      postfx_enabled = true;
    if ((r_voodoo && r_voodoo->integer != 0) ||
        (r_retro_software && r_retro_software->integer != 0) ||
        (r_psx && r_psx->integer != 0) ||
        (r_n64 && r_n64->integer != 0))
      postfx_enabled = true;
    if (gl_hdr && gl_hdr->integer) {
      postfx_enabled = true;
      hdr_requested = true;
    }
    if (GL_IsLinearPipeline()) {
      postfx_enabled = true;
      hdr_requested = true;
    }
    if (r_hdrOutputCalibration && r_hdrOutputCalibration->integer > 0)
      postfx_enabled = true;
    if (r_celShadingWorld && r_celShadingWorld->value > 0.0f)
      postfx_enabled = true;
    if (R_MapLights_GetSsaoMode() > 0)
      postfx_enabled = true;
    if (R_Volumetrics_IsEnabled())
      postfx_enabled = true;
    {
      r_rend18_params_t r18_chk;
      R_BlueNoise_GetParams(&r18_chk);
      if (r18_chk.color_lut_active || r18_chk.scotopic_strength > 0.001f)
        postfx_enabled = true;
      r_ssr_frame_params_t ssr_chk;
      R_SSR_GetFrameParams(gl_config.hw_caps.effective_tier, &ssr_chk);
      if (ssr_chk.contact_shadows || ssr_chk.ssr_effective > 0)
        postfx_enabled = true;
      if (gl_taa_params.taa_effective)
        postfx_enabled = true;
      if (r_resolutionscale_filter &&
          R_ResolutionScale_ClampFilter(r_resolutionscale_filter->integer) == R_RESCALE_FILTER_CAS)
        postfx_enabled = true;
    }
    if (R_MotionBlur_IsRequested())
      postfx_enabled = true;
    if (R_Liquids_WantsUnderwaterFX() &&
        ((glr.fd.rdflags & RDF_UNDERWATER) || gl_uw_state.blend > 0.001f))
      postfx_enabled = true;
    if (!R_Gamma_IsIdentity(GL_GetDisplayGamma()))
      postfx_enabled = true;
  }

  if (postfx_enabled)
    flags |= PP_POSTFX;

  if (!flags && (glr.fd.rdflags & RDF_NOWORLDMODEL))
    return PP_NONE;

  if (flags)
    resized = glr.render_width != glr.framebuffer_width ||
              glr.render_height != glr.framebuffer_height;

  // Keep DOF depth/post attachments allocated across contextual wheel/menu
  // open-close cycles while r_dof remains enabled so toggling DOF never
  // reallocates all post-process FBOs or resets HDR auto-exposure.
  bool dof_fb_needed =
      (dof_enabled && (dof_requested || gl_static.postfx_dof_allocated)) ||
      (refract_active && allow_world_postfx) ||
      (R_Liquids_WantsMediumPass() && allow_world_postfx) ||
      (r_gpu_cull && r_gpu_cull->integer >= 2 && allow_world_postfx) ||
      (allow_world_postfx && r_depthFade && r_depthFade->integer > 0) ||
      (allow_world_postfx && r_celShadingWorld && r_celShadingWorld->value > 0.0f) ||
      (allow_world_postfx && R_MapLights_GetSsaoMode() > 0) ||
      (allow_world_postfx && R_Volumetrics_IsEnabled()) ||
      (allow_world_postfx && R_MotionBlur_IsRequested());
  if (!dof_fb_needed && allow_world_postfx) {
    r_ssr_frame_params_t ssr_fb;
    R_SSR_GetFrameParams(gl_config.hw_caps.effective_tier, &ssr_fb);
    if (ssr_fb.contact_shadows || ssr_fb.ssr_effective > 0 || gl_taa_params.taa_effective)
      dof_fb_needed = true;
  }
  const bool hdr_changed =
      (gl_hdr && gl_hdr->modified_count != gl_hdr_modified) ||
      (gl_hdr_auto && gl_hdr_auto->modified_count != gl_hdr_auto_modified) ||
      (r_colorPipeline && r_colorPipeline->modified_count != gl_color_pipeline_modified) ||
      (r_depthFade && r_depthFade->modified_count != gl_depth_fade_modified) ||
      (r_celShadingWorld && r_celShadingWorld->modified_count != gl_cel_world_modified) ||
      (r_hdrOutputCalibration && r_hdrOutputCalibration->modified_count != gl_hdr_cal_modified);
  if (resized || gl_waterwarp->modified_count != gl_waterwarp_modified ||
      gl_bloom->modified_count != gl_bloom_modified ||
      gl_bloom_iterations->modified_count != gl_bloom_iterations_modified ||
      (gl_bloom_levels &&
       gl_bloom_levels->modified_count != gl_bloom_levels_modified) ||
      gl_bloom_downscale->modified_count != gl_bloom_downscale_modified ||
      hdr_changed ||
      (postfx_enabled != gl_postfx_allocated) ||
      (gl_color_split_strength && gl_color_split_strength->modified_count !=
                                      gl_color_split_strength_modified) ||
      (gl_color_lut && gl_color_lut->modified_count != gl_color_lut_modified) ||
      (gl_color_lut_intensity && gl_color_lut_intensity->modified_count !=
                                     gl_color_lut_intensity_modified) ||
      (r_dof_allow_stencil &&
       r_dof_allow_stencil->modified_count != r_dof_allow_stencil_modified) ||
      gl_warp_refraction->modified_count != gl_warp_refraction_modified ||
      R_Liquids_RefractionCvarStamp() != gl_liquids_cvar_stamp ||
      (r_multisamples &&
       r_multisamples->modified_count != gl_multisamples_modified) ||
      dof_fb_needed != gl_static.postfx_dof_allocated) {
    glr.framebuffer_ok =
        GL_InitFramebuffers(dof_fb_needed, false, refract_active,
                            postfx_enabled, hdr_requested);
    glr.framebuffer_width = glr.render_width;
    glr.framebuffer_height = glr.render_height;
    gl_waterwarp_modified = gl_waterwarp->modified_count;
    gl_bloom_modified = gl_bloom->modified_count;
    gl_bloom_iterations_modified = gl_bloom_iterations->modified_count;
    if (gl_bloom_levels)
      gl_bloom_levels_modified = gl_bloom_levels->modified_count;
    gl_bloom_downscale_modified = gl_bloom_downscale->modified_count;
    if (hdr_changed || !glr.framebuffer_ok) {
      gl_auto_exposure_valid = false;
      gl_auto_exposure_index = 0;
    }
    if (gl_hdr)
      gl_hdr_modified = gl_hdr->modified_count;
    if (gl_hdr_auto)
      gl_hdr_auto_modified = gl_hdr_auto->modified_count;
    if (r_colorPipeline)
      gl_color_pipeline_modified = r_colorPipeline->modified_count;
    if (r_depthFade)
      gl_depth_fade_modified = r_depthFade->modified_count;
    if (r_celShadingWorld)
      gl_cel_world_modified = r_celShadingWorld->modified_count;
    if (r_hdrOutputCalibration)
      gl_hdr_cal_modified = r_hdrOutputCalibration->modified_count;
    gl_postfx_allocated = postfx_enabled;
    if (gl_color_split_strength)
      gl_color_split_strength_modified =
          gl_color_split_strength->modified_count;
    if (gl_color_lut)
      gl_color_lut_modified = gl_color_lut->modified_count;
    if (gl_color_lut_intensity)
      gl_color_lut_intensity_modified = gl_color_lut_intensity->modified_count;
    if (r_dof_allow_stencil)
      r_dof_allow_stencil_modified = r_dof_allow_stencil->modified_count;
    gl_warp_refraction_modified = gl_warp_refraction->modified_count;
    gl_liquids_cvar_stamp = R_Liquids_RefractionCvarStamp();
    if (r_multisamples)
      gl_multisamples_modified = r_multisamples->modified_count;
    gl_crt_allocated = false;
    gl_static.postfx_dof_allocated = dof_fb_needed;
    if (gl_bloom->integer)
      gl_backend->update_blur();
  }

  if (!gl_static.postfx_dof)
    flags &= ~PP_DOF;

  if (!flags || !glr.framebuffer_ok)
    return PP_NONE;

  qglBindFramebuffer(GL_FRAMEBUFFER, FBO_SCENE);
  glr.framebuffer_bound = true;

  const bool clear_color = gl_clear->integer || (r_fastsky && r_fastsky->integer);
  if ((flags & PP_BLOOM) && gl_static.postfx_bloom_mrt) {
    static const GLenum buffers[2] = {GL_COLOR_ATTACHMENT0,
                                      GL_COLOR_ATTACHMENT1};
    static const vec4_t black = {0, 0, 0, 1};
    qglDrawBuffers(2, buffers);
    if (clear_color)
      qglClearBufferfv(GL_COLOR, 0, gl_static.clearcolor);
    // Always clear the bloom emission MRT so uncovered pixels (void, fastsky,
    // gl_drawworld 0, or first frame) never leak stale VRAM into bloom.
    qglClearBufferfv(GL_COLOR, 1, black);
    qglDrawBuffers((gls.state_bits & GLS_BLOOM_GENERATE) ? 2 : 1, buffers);
  } else {
    if (gl_static.postfx_bloom_mrt) {
      static const GLenum buffer0[1] = {GL_COLOR_ATTACHMENT0};
      qglDrawBuffers(1, buffer0);
    }
    if (clear_color)
      qglClear(GL_COLOR_BUFFER_BIT);
  }

  return flags;
}

static r_portal_lru_pool_t gl_portal_lru;
static bool gl_portal_lru_init = false;

static bool GL_FindPlanarReflectPlane(vec3_t out_normal, float *out_dist,
                                      bool *out_is_mirror,
                                      r_portal_desc_t *out_portal,
                                      int *out_face_idx) {
  const bsp_t *bsp = gl_static.world.cache;
  if (!bsp || !bsp->faces || !bsp->edges || !bsp->vertices)
    return false;

  const bool want_water = R_Liquids_WantsPlanarReflection();
  const bool want_portals = R_Portals_IsEnabled();
  const bool has_map_cams = R_Portals_GetMapCameraCount() > 0u;
  float best_dist2 = 2048.0f * 2048.0f;
  bool found = false;
  bool best_mirror = false;

  vec3_t view_fwd;
  AngleVectors(glr.fd.viewangles, view_fwd, NULL, NULL);
  visrow_t pvs_buf;
  const byte *pvs = NULL;
  if (bsp->nodes && bsp->vis) {
    const mleaf_t *cam_leaf = BSP_PointLeaf(bsp->nodes, glr.fd.vieworg);
    if (cam_leaf && cam_leaf->cluster >= 0) {
      BSP_ClusterVis(bsp, &pvs_buf, cam_leaf->cluster, DVIS_PVS);
      pvs = pvs_buf.b;
    }
  }

  if (out_portal)
    memset(out_portal, 0, sizeof(*out_portal));
  if (out_face_idx)
    *out_face_idx = -1;

  if (!gl_static.world.reflect_faces || gl_static.world.num_reflect_faces <= 0)
    return false;

  for (int ri = 0; ri < gl_static.world.num_reflect_faces; ri++) {
    const int i = gl_static.world.reflect_faces[ri];
    if (i < 0 || i >= bsp->numfaces)
      continue;
    const mface_t *face = &bsp->faces[i];
    if (!face->plane || face->numsurfedges < 3)
      continue;
    const kmq2_skin_script_t *fsc = (face->texinfo && face->texinfo->kmq2_script)
        ? (const kmq2_skin_script_t *)face->texinfo->kmq2_script : NULL;
    const char *tname = face->texinfo ? face->texinfo->name : "";
    const r_material_t *mat = (face->texinfo && face->texinfo->image)
        ? R_Material_FindByHandle((qhandle_t)(face->texinfo->image - r_images)) : NULL;
    if (!mat && tname[0])
      mat = R_Material_FindByName(tname, IT_WALL);
    const bool is_mirror = ((fsc && fsc->mirror) ||
                            (tname[0] && (Q_stristr(tname, "mirror") != NULL ||
                                          Q_stristr(tname, "reflect") != NULL)));
    const bool is_portal = want_portals &&
        ((fsc && fsc->portal) || (mat && mat->portal) ||
         (tname[0] && Q_stristr(tname, "portal") != NULL));
    const char *cam_tgt = (fsc && fsc->camera_target[0]) ? fsc->camera_target
        : ((mat && mat->camera_target[0]) ? mat->camera_target : NULL);
    const bool is_camera = want_portals && has_map_cams &&
        (cam_tgt != NULL ||
         (tname[0] && (Q_stristr(tname, "camera") != NULL ||
                       Q_stristr(tname, "monitor") != NULL)));
    const bool is_water = want_water && (face->drawflags & SURF_WARP) != 0;
    if (!is_mirror && !is_portal && !is_camera && !is_water)
      continue;

    vec3_t fn;
    float fd;
    if (face->drawflags & DSURF_PLANEBACK) {
      VectorNegate(face->plane->normal, fn);
      fd = -face->plane->dist;
    } else {
      VectorCopy(face->plane->normal, fn);
      fd = face->plane->dist;
    }

    if (is_water && !is_mirror && !is_portal && !is_camera && fn[2] < 0.85f)
      continue;

    const float cam_side = DotProduct(glr.fd.vieworg, fn) - fd;
    if (cam_side <= 1.0f)
      continue;

    vec3_t center = {0.0f, 0.0f, 0.0f};
    int vcnt = 0;
    bool any_in_front = false;
    for (int k = 0; k < face->numsurfedges; k++) {
      const msurfedge_t *se = &face->firstsurfedge[k];
      if ((int)se->edge < bsp->numedges) {
        uint32_t vidx = bsp->edges[se->edge].v[se->vert];
        if ((int)vidx < bsp->numvertices) {
          const float *vp = bsp->vertices[vidx].point;
          VectorAdd(center, vp, center);
          vcnt++;
          vec3_t to_v;
          VectorSubtract(vp, glr.fd.vieworg, to_v);
          if (DotProduct(to_v, view_fwd) > 0.0f)
            any_in_front = true;
        }
      }
    }
    if (vcnt == 0 || !any_in_front)
      continue;
    VectorScale(center, 1.0f / (float)vcnt, center);
    if (pvs && bsp->nodes) {
      vec3_t probe;
      VectorMA(center, 2.0f, fn, probe);
      const mleaf_t *fleaf = BSP_PointLeaf(bsp->nodes, probe);
      if (fleaf && fleaf->cluster >= 0 && !Q_IsBitSet(pvs, fleaf->cluster))
        continue;
    }

    const bool is_planar_special = is_mirror || is_portal || is_camera;
    const float d2 = DistanceSquared(center, glr.fd.vieworg);
    if (d2 > 2048.0f * 2048.0f)
      continue;
    if (!found || (is_planar_special && !best_mirror) ||
        (is_planar_special == best_mirror && d2 < best_dist2)) {
      VectorCopy(fn, out_normal);
      *out_dist = fd;
      *out_is_mirror = is_planar_special;
      best_dist2 = d2;
      best_mirror = is_planar_special;
      found = true;
      if (out_face_idx)
        *out_face_idx = i;
      if (out_portal) {
        memset(out_portal, 0, sizeof(*out_portal));
        out_portal->active = true;
        out_portal->surface_key = (uint32_t)(i + 1);
        VectorCopy(center, out_portal->src_origin);
        VectorCopy(fn, out_portal->src_normal);
        out_portal->src_dist = fd;
        if (is_camera || is_portal) {
          vec3_t dst_o, dst_a;
          float dst_fov = 75.0f;
          bool dst_is_portal = false;
          bool found_cam = cam_tgt
              ? R_Portals_FindCameraTargetEx(cam_tgt, dst_o, dst_a, &dst_fov, &dst_is_portal)
              : R_Portals_FindDefaultCameraTarget(dst_o, dst_a, &dst_fov, &dst_is_portal);
          if (found_cam) {
            if (is_portal && dst_is_portal) {
              out_portal->kind = R_PORTAL_KIND_PORTAL;
              VectorCopy(dst_o, out_portal->dst_origin);
              VectorCopy(dst_a, out_portal->dst_angles);
              vec3_t fwd;
              AngleVectors(dst_a, fwd, NULL, NULL);
              VectorCopy(fwd, out_portal->dst_normal);
              out_portal->dst_dist = DotProduct(fwd, dst_o);
            } else {
              out_portal->kind = R_PORTAL_KIND_CAMERA;
              VectorCopy(dst_o, out_portal->dst_origin);
              VectorCopy(dst_a, out_portal->dst_angles);
              out_portal->fov_x = dst_fov;
              out_portal->fov_y = dst_fov * 0.75f;
            }
          } else {
            out_portal->kind = R_PORTAL_KIND_MIRROR;
          }
        } else {
          out_portal->kind = R_PORTAL_KIND_MIRROR;
        }
      }
    }
  }
  return found;
}

static void GL_RenderPlanarReflection(void) {
  glr.reflect_valid = false;
  r_portal_stats_t pstats = { 0 };
  if (glr.in_reflection_pass || !gl_static.use_shaders ||
      (glr.fd.rdflags & RDF_NOWORLDMODEL) || !gl_drawworld->integer) {
    R_Portals_SetRuntimeStats(&pstats);
    return;
  }

  vec3_t plane_n = {0.0f, 0.0f, 1.0f};
  float plane_d = 0.0f;
  bool is_mirror = false;
  int portal_face_idx = -1;
  r_portal_desc_t pdesc;
  if (!GL_FindPlanarReflectPlane(plane_n, &plane_d, &is_mirror, &pdesc, &portal_face_idx)) {
    R_Portals_SetRuntimeStats(&pstats);
    return;
  }

  r_portal_params_t pparams;
  R_Portals_GetParams(&pparams);
  const float scale = (pdesc.kind == R_PORTAL_KIND_PORTAL || pdesc.kind == R_PORTAL_KIND_CAMERA)
      ? pparams.res_scale
      : R_Liquids_GetPlanarReflectionScale();
  const int base_w = glr.framebuffer_bound ? glr.render_width : glr.fd.width;
  const int base_h = glr.framebuffer_bound ? glr.render_height : glr.fd.height;
  const int rw = max(16, (int)((float)max(base_w, 1) * scale + 0.5f));
  const int rh = max(16, (int)((float)max(base_h, 1) * scale + 0.5f));
  if (!GL_EnsureReflectTarget(rw, rh)) {
    R_Portals_SetRuntimeStats(&pstats);
    return;
  }

  if (!gl_portal_lru_init) {
    R_Portals_LruInit(&gl_portal_lru, pparams.max_subviews);
    gl_portal_lru_init = true;
  } else {
    R_Portals_LruSetCapacity(&gl_portal_lru, pparams.max_subviews);
  }
  r_portal_subview_t subview;
  const bool use_portal_subview =
      pparams.enabled &&
      (pdesc.kind == R_PORTAL_KIND_PORTAL || pdesc.kind == R_PORTAL_KIND_CAMERA) &&
      R_Portals_BuildSubview(&pdesc, glr.fd.vieworg, glr.fd.viewangles,
                             glr.fd.fov_x, glr.fd.fov_y,
                             (uint32_t)max(base_w, 1), (uint32_t)max(base_h, 1),
                             scale, 0u, &subview);
  if (pparams.enabled) {
    bool lru_reused = false;
    R_Portals_LruAcquire(&gl_portal_lru, pdesc.surface_key, (uint32_t)rw,
                         (uint32_t)rh, glr.drawframe, &lru_reused);
  }

  const bool saved_fb_bound = glr.framebuffer_bound;
  const int saved_rw = glr.render_width;
  const int saved_rh = glr.render_height;
  const refdef_t saved_fd = glr.fd;
  const bool saved_clustered = glr.clustered_lights_active;
  const glStateBits_t saved_ppl_bits = glr.ppl_bits;
  const bool saved_pbr_active = gls.pbr_active;
  const bool saved_scissor = draw.scissor;
  const float saved_ssr_mode = gls.u_block.r14_ssr[0];

  mat4_t proj, view_mat;
  vec3_t sub_axis[3];
  bool flip_cull = true;
  const float znear = R_ClampZNear(gl_znear ? gl_znear->value : R_ZNEAR_DEFAULT);
  const float zfar = max(gl_static.world.size * 2.0f, 4096.0f);

  if (use_portal_subview) {
    flip_cull = subview.flip_cull;
    AnglesToAxis(subview.viewangles, sub_axis);
    Matrix_Frustum(subview.fov_x, subview.fov_y, 1.0f, znear, zfar, proj);
    Matrix_FromOriginAxis(subview.vieworg, sub_axis, view_mat);
    if (subview.use_oblique_clip) {
      vec3_t cam_right;
      VectorNegate(sub_axis[1], cam_right);
      vec4_t clip_plane_cam;
      R_Portals_WorldPlaneToCameraSpace(subview.clip_plane_normal, subview.clip_plane_dist,
                                        subview.vieworg, cam_right, sub_axis[2], sub_axis[0],
                                        clip_plane_cam);
      R_PlanarReflect_ObliqueProjectionGL(proj, clip_plane_cam);
    }
    VectorCopy(subview.vieworg, glr.fd.vieworg);
    VectorCopy(subview.viewangles, glr.fd.viewangles);
    glr.fd.fov_x = subview.fov_x;
    glr.fd.fov_y = subview.fov_y;
    if (pdesc.kind == R_PORTAL_KIND_PORTAL) {
      VectorMA(pdesc.dst_origin, 2.0f, pdesc.dst_normal, glr.reflect_pvs_org);
      glr.use_reflect_pvs_org = true;
    } else {
      glr.use_reflect_pvs_org = false;
    }
  } else {
    vec3_t orig_axis[3];
    AnglesToAxis(glr.fd.viewangles, orig_axis);
    vec3_t mirror_org, mirror_fwd, mirror_up, mirror_left;
    R_PlanarReflect_MirrorPoint(glr.fd.vieworg, plane_n, plane_d, mirror_org);
    R_PlanarReflect_MirrorDirection(orig_axis[0], plane_n, mirror_fwd);
    R_PlanarReflect_MirrorDirection(orig_axis[2], plane_n, mirror_up);
    VectorNormalize(mirror_fwd);
    VectorNormalize(mirror_up);
    CrossProduct(mirror_up, mirror_fwd, mirror_left);
    VectorNormalize(mirror_left);
    CrossProduct(mirror_fwd, mirror_left, mirror_up);
    VectorCopy(mirror_fwd, sub_axis[0]);
    VectorCopy(mirror_left, sub_axis[1]);
    VectorCopy(mirror_up, sub_axis[2]);

    mat4_t view, refl_mat;
    Matrix_Frustum(saved_fd.fov_x, saved_fd.fov_y, 1.0f, znear, zfar, proj);
    Matrix_FromOriginAxis(saved_fd.vieworg, orig_axis, view);
    R_PlanarReflect_BuildMatrix(plane_n, plane_d, refl_mat);
    GL_MultMatrix(view_mat, view, refl_mat);

    vec3_t p_on_plane;
    VectorScale(plane_n, plane_d, p_on_plane);
    vec3_t cam_n, cam_p;
    cam_n[0] = view_mat[0] * plane_n[0] + view_mat[4] * plane_n[1] + view_mat[8] * plane_n[2];
    cam_n[1] = view_mat[1] * plane_n[0] + view_mat[5] * plane_n[1] + view_mat[9] * plane_n[2];
    cam_n[2] = view_mat[2] * plane_n[0] + view_mat[6] * plane_n[1] + view_mat[10] * plane_n[2];
    cam_p[0] = view_mat[0] * p_on_plane[0] + view_mat[4] * p_on_plane[1] + view_mat[8] * p_on_plane[2] + view_mat[12];
    cam_p[1] = view_mat[1] * p_on_plane[0] + view_mat[5] * p_on_plane[1] + view_mat[9] * p_on_plane[2] + view_mat[13];
    cam_p[2] = view_mat[2] * p_on_plane[0] + view_mat[6] * p_on_plane[1] + view_mat[10] * p_on_plane[2] + view_mat[14];
    vec4_t clip_plane_cam = { cam_n[0], cam_n[1], cam_n[2], -DotProduct(cam_n, cam_p) };
    if (clip_plane_cam[3] > 0.0f) {
      clip_plane_cam[0] = -clip_plane_cam[0];
      clip_plane_cam[1] = -clip_plane_cam[1];
      clip_plane_cam[2] = -clip_plane_cam[2];
      clip_plane_cam[3] = -clip_plane_cam[3];
    }
    R_PlanarReflect_ObliqueProjectionGL(proj, clip_plane_cam);
    VectorCopy(mirror_org, glr.fd.vieworg);
    vectoangles2(mirror_fwd, glr.fd.viewangles);
    VectorCopy(saved_fd.vieworg, glr.reflect_pvs_org);
    glr.use_reflect_pvs_org = true;
  }

  glr.in_reflection_pass = true;
  glr.in_reflection_flip_cull = flip_cull;
  glr.framebuffer_bound = true;
  glr.render_width = rw;
  glr.render_height = rh;
  glr.viewcluster1 = -2;
  glr.viewcluster2 = -2;
  glr.clustered_lights_active = false;
  glr.ppl_bits &= ~GLS_CLUSTERED_LIGHTS;

  qglBindFramebuffer(GL_FRAMEBUFFER, FBO_REFLECT);
  if (draw.scissor) {
    qglDisable(GL_SCISSOR_TEST);
    draw.scissor = false;
  }
  qglViewport(0, 0, rw, rh);
  GL_StateBits(GLS_DEFAULT);
  qglClearColor(0.0f, 0.0f, 0.0f, 1.0f);
  qglClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

  if (gl_backend->setup_3d)
    gl_backend->setup_3d();
  GL_PBR_BeginFrame();
  gls.dlight_bits = 0;
  gls.dlight_receiver_key = ~0ULL;
  gls.u_block.fx_params[1] = 0.0f;
  gls.u_block.r14_ssr[0] = 0.0f;
  gls.u_block_dirty = true;

  gl_backend->load_matrix(GL_PROJECTION, proj, gl_identity);
  memcpy(glr.viewmatrix, view_mat, sizeof(glr.viewmatrix));
  memcpy(glr.viewaxis, sub_axis, sizeof(glr.viewaxis));
  GL_ForceMatrix(glr.entmatrix, glr.viewmatrix);
  GL_MultMatrix(glr.reflect_vp, proj, view_mat);
  if (use_portal_subview && pdesc.kind == R_PORTAL_KIND_PORTAL) {
    /* Linked walk-through portal: project source portal surface with main camera VP. */
    vec3_t main_axis[3];
    mat4_t main_proj, main_view;
    AnglesToAxis(saved_fd.viewangles, main_axis);
    Matrix_Frustum(saved_fd.fov_x, saved_fd.fov_y, 1.0f, znear, zfar, main_proj);
    Matrix_FromOriginAxis(saved_fd.vieworg, main_axis, main_view);
    GL_MultMatrix(glr.reflect_vp, main_proj, main_view);
  } else if (use_portal_subview && pdesc.kind == R_PORTAL_KIND_CAMERA &&
      portal_face_idx >= 0 && gl_static.world.cache &&
      portal_face_idx < gl_static.world.cache->numfaces) {
    const bsp_t *bsp = gl_static.world.cache;
    const mface_t *mface = &bsp->faces[portal_face_idx];
    const char *mtex = (mface->texinfo && mface->texinfo->name[0]) ? mface->texinfo->name : NULL;
    vec3_t pts[256];
    int npts = 0;
    for (int k = 0; k < mface->numsurfedges && npts < 256; ++k) {
      const msurfedge_t *se = &mface->firstsurfedge[k];
      if ((int)se->edge < bsp->numedges) {
        uint32_t vidx = bsp->edges[se->edge].v[se->vert];
        if ((int)vidx < bsp->numvertices) {
          VectorCopy(bsp->vertices[vidx].point, pts[npts]);
          npts++;
        }
      }
    }
    /* Merge coplanar BSP-split sibling faces of the same monitor panel */
    if (mtex && npts > 0) {
      for (int fi = 0; fi < bsp->numfaces && npts < 256; ++fi) {
        if (fi == portal_face_idx)
          continue;
        const mface_t *sf = &bsp->faces[fi];
        if (!sf->plane || !sf->texinfo || sf->numsurfedges < 3 ||
            Q_stricmp(sf->texinfo->name, mtex) != 0)
          continue;
        vec3_t sfn;
        float sfd;
        if (sf->drawflags & DSURF_PLANEBACK) {
          VectorNegate(sf->plane->normal, sfn);
          sfd = -sf->plane->dist;
        } else {
          VectorCopy(sf->plane->normal, sfn);
          sfd = sf->plane->dist;
        }
        if (DotProduct(sfn, plane_n) < 0.99f || fabsf(sfd - plane_d) > 1.0f)
          continue;
        vec3_t sc = { 0.0f, 0.0f, 0.0f };
        int sv = 0;
        for (int k = 0; k < sf->numsurfedges; ++k) {
          const msurfedge_t *se = &sf->firstsurfedge[k];
          if ((int)se->edge < bsp->numedges) {
            uint32_t vidx = bsp->edges[se->edge].v[se->vert];
            if ((int)vidx < bsp->numvertices) {
              VectorAdd(sc, bsp->vertices[vidx].point, sc);
              sv++;
            }
          }
        }
        if (sv == 0)
          continue;
        VectorScale(sc, 1.0f / (float)sv, sc);
        if (DistanceSquared(sc, pdesc.src_origin) > 192.0f * 192.0f)
          continue;
        for (int k = 0; k < sf->numsurfedges && npts < 256; ++k) {
          const msurfedge_t *se = &sf->firstsurfedge[k];
          if ((int)se->edge < bsp->numedges) {
            uint32_t vidx = bsp->edges[se->edge].v[se->vert];
            if ((int)vidx < bsp->numvertices) {
              VectorCopy(bsp->vertices[vidx].point, pts[npts]);
              npts++;
            }
          }
        }
      }
    }
    R_Portals_BuildMonitorProjection(pts, npts, plane_n, glr.reflect_vp);
  }

  if (flip_cull) {
    qglFrontFace(GL_CCW);
  }
  GL_SetupFrustum();
  GL_DrawWorld();
  GL_DrawEntities(glr.ents.bmodels);
  GL_DrawOpaqueEntities(glr.ents.opaque);
  GL_DrawSimpleSprites(glr.ents.sprites);
  GL_DrawEnhancedFX();
  GL_Flush3D();
  if (flip_cull) {
    qglFrontFace(GL_CW);
  }

  glr.in_reflection_pass = false;
  glr.in_reflection_flip_cull = false;
  glr.use_reflect_pvs_org = false;
  glr.framebuffer_bound = saved_fb_bound;
  glr.render_width = saved_rw;
  glr.render_height = saved_rh;
  glr.clustered_lights_active = saved_clustered;
  glr.ppl_bits = saved_ppl_bits;
  gls.pbr_active = saved_pbr_active;
  gls.u_block.r14_ssr[0] = saved_ssr_mode;
  gls.u_block_dirty = true;
  glr.viewcluster1 = -2;
  glr.viewcluster2 = -2;
  glr.drawframe++;
  glr.fd = saved_fd;
  qglClearColor(Vector4Unpack(gl_static.clearcolor));
  if (saved_scissor) {
    qglEnable(GL_SCISSOR_TEST);
    draw.scissor = true;
  }
  qglBindFramebuffer(GL_FRAMEBUFFER, saved_fb_bound ? FBO_SCENE : 0);

  VectorCopy(plane_n, glr.reflect_plane_normal);
  glr.reflect_plane_dist = plane_d;
  glr.reflect_plane_z = plane_d;
  glr.reflect_is_mirror = is_mirror;
  glr.reflect_is_portal_or_camera = use_portal_subview &&
      (pdesc.kind == R_PORTAL_KIND_PORTAL || pdesc.kind == R_PORTAL_KIND_CAMERA);
  glr.reflect_valid = true;

  pstats.active = pparams.enabled;
  pstats.subviews_rendered = pparams.enabled ? 1u : 0u;
  pstats.lru_slots_allocated = pparams.enabled ? 1u : 0u;
  pstats.vram_bytes = pparams.enabled ? (uint64_t)rw * (uint64_t)rh * 8ULL : 0ULL;
  R_Portals_SetRuntimeStats(&pstats);
}

void GL_R_RenderFrame(const refdef_t *fd) {
  GL_Flush2D();
  uint64_t draw_start_us = Sys_Microseconds();
  glCpuProfileGuard_t cpu_frame = GL_ProfileCpuBegin(GL_CPU_PROFILE_FRAME);
  glDebugGroup_t render_group = GL_DebugGroupBegin("render frame");

  Q_assert(gl_static.world.cache || (fd->rdflags & RDF_NOWORLDMODEL));

  glr.drawframe++;

  glr.fd = *fd;
  if (gl_static.use_shaders && !(fd->rdflags & RDF_NOWORLDMODEL)) {
    r_liquid_config_t liquid_cfg;
    R_Liquids_GetConfig(0.1f, &liquid_cfg);
    R_Liquids_PrepareScene(gl_static.world.cache, &glr.fd, &liquid_cfg, GL_ShadowResolveCasterBounds);
    gls.u_block.banks = *R_Liquids_Banks();
  }
  if (gl_static.use_shaders) {
    int df_mode = 0;
    float df_wall[3] = { 0.55f, 0.58f, 0.62f };
    float df_floor[3] = { 0.35f, 0.37f, 0.40f };
    R_DrawFlat_GetParams(&df_mode, df_wall, df_floor);
    gls.u_block.comp_drawflat_wall[0] = df_wall[0];
    gls.u_block.comp_drawflat_wall[1] = df_wall[1];
    gls.u_block.comp_drawflat_wall[2] = df_wall[2];
    gls.u_block.comp_drawflat_wall[3] = (df_mode == 1 || df_mode == 2) ? 1.0f : 0.0f;
    gls.u_block.comp_drawflat_floor[0] = df_floor[0];
    gls.u_block.comp_drawflat_floor[1] = df_floor[1];
    gls.u_block.comp_drawflat_floor[2] = df_floor[2];
    gls.u_block.comp_drawflat_floor[3] = (df_mode == 1 || df_mode == 3) ? 1.0f : 0.0f;
    gls.u_block_dirty = true;
  }
  glr.ppl_bits = 0;
  GL_UpdateResolutionScale();

  shadow_frontend_policy_t shadow_policy;
  ShadowFrontend_PolicyFromCvars(&gl_shadow_frontend_cvars, &shadow_policy);
  if (!gl_static.use_shaders) {
    shadow_policy.enabled = false;
  }
  const int tier_max_shadow_res = gl_config.hw_caps.max_shadow_resolution
      ? min((int)gl_config.hw_caps.max_shadow_resolution, GL_SHADOW_MAX_RESOLUTION)
      : 1024;
  shadow_policy.max_resolution =
      min(shadow_policy.max_resolution, tier_max_shadow_res);
  shadow_policy.default_resolution =
      min(shadow_policy.default_resolution, tier_max_shadow_res);
  shadow_policy.sun_resolution =
      min(shadow_policy.sun_resolution, tier_max_shadow_res);
  const bool shadowmaps_active = shadow_policy.enabled;

  if (!gl_dynamic->integer ||
      ((gl_dynamic->integer != 1 || gl_vertexlight->integer) &&
       !shadowmaps_active)) {
    glr.fd.num_dlights = 0;
  }

  glr.fog_bits = glr.fog_bits_sky = glr.fog_bits_sky_brush = 0;

  if (gl_static.use_shaders) {
    const bool has_map_surface_fog =
        (glr.fd.fog.density > 0.0f) ||
        (glr.fd.heightfog.density > 0.0f && glr.fd.heightfog.falloff > 0.0f);
    const bool vol_replaces_fog =
        !(glr.fd.rdflags & RDF_NOWORLDMODEL) &&
        R_Volumetrics_IsEnabled() &&
        R_Volumetrics_ReplacesMapFog() &&
        has_map_surface_fog;
    if (gl_fog->integer > 0) {
      if (glr.fd.fog.sky_factor > 0)
        glr.fog_bits_sky |= GLS_FOG_SKY;
      glr.fog_bits_sky_brush = glr.fog_bits_sky;
      if (!vol_replaces_fog) {
        if (glr.fd.fog.density > 0)
          glr.fog_bits |= GLS_FOG_GLOBAL;
        if (glr.fd.heightfog.density > 0 && glr.fd.heightfog.falloff > 0)
          glr.fog_bits |= GLS_FOG_HEIGHT;
        // Q2RE/Q1RE fog model (refdef_t::fog_radial): distance fog uses the
        // Euclidean eye distance; Q2RE (fog_sky_brush) also applies global
        // distance fog to in-place sky brush faces before any sky_factor blend.
        if (glr.fd.fog_radial && (glr.fog_bits & (GLS_FOG_GLOBAL | GLS_FOG_HEIGHT))) {
          glr.fog_bits |= GLS_FOG_RADIAL;
          if ((glr.fog_bits & GLS_FOG_GLOBAL) && glr.fd.fog_sky_brush)
            glr.fog_bits_sky_brush |= GLS_FOG_GLOBAL | GLS_FOG_RADIAL;
        }
      }
    }

    bool use_ppl = gl_per_pixel_lighting->integer > 0 ||
                   shadowmaps_active ||
                   R_MapLights_GetMode() != R_LIGHTING_CLASSIC ||
                   R_Material_IsActive();
    if (use_ppl)
      glr.ppl_bits |= GLS_DYNAMIC_LIGHTS |
                      GL_Shadow_FilterStateBitsForPolicy(&shadow_policy);
  }

  if (lm.dirty) {
    GL_RebuildLighting();
    lm.dirty = false;
  }

  /* Update TAA/temporal reprojection state BEFORE GL_BindFramebuffer so FBO/depth allocation is fresh on frame 0 */
  if (!(glr.fd.rdflags & RDF_NOWORLDMODEL)) {
    const int rs_filt = r_resolutionscale_filter ? r_resolutionscale_filter->integer : 0;
    const uint32_t taa_w = (uint32_t)max(glr.render_width ? glr.render_width : glr.fd.width, 1);
    const uint32_t taa_h = (uint32_t)max(glr.render_height ? glr.render_height : glr.fd.height, 1);
    r_ssr_frame_params_t ssr_pre;
    R_SSR_GetFrameParams(gl_config.hw_caps.effective_tier, &ssr_pre);
    R_TAA_BeginFrameEx(&gl_taa_state, gl_config.hw_caps.effective_tier,
                       glr.fd.vieworg, glr.fd.viewangles, taa_w, taa_h, rs_filt,
                       ssr_pre.ssr_effective >= 2, &gl_taa_params);
  } else {
    memset(&gl_taa_params, 0, sizeof(gl_taa_params));
  }

  pp_flags_t pp_flags = GL_BindFramebuffer();

  /* Compile lightweight zero-allocation frame render-graph (PERF-12) */
  {
    const uint64_t rg_now_ms = Sys_Milliseconds();
    r_rg_t *rg = &gl_static.frame_rg;
    R_RG_BeginFrame(rg);
    const uint32_t rw = (uint32_t)max(glr.render_width, 1);
    const uint32_t rh = (uint32_t)max(glr.render_height, 1);
    const uint32_t bw = (uint32_t)max(r_config.width, 1);
    const uint32_t bh = (uint32_t)max(r_config.height, 1);
    const uint64_t scene_bytes = (uint64_t)rw * rh * (gl_static.hdr_active ? 8ULL : 4ULL);
    r_rg_image_desc_t back_desc = {
        .width = bw,
        .height = bh,
        .format_key = 0x8058u, /* GL_RGBA8 */
        .samples = 1u,
        .usage = R_RG_USAGE_COLOR_ATTACH,
        .estimated_bytes = (uint64_t)bw * bh * 4ULL,
    };
    r_rg_image_desc_t scene_desc = {
        .width = rw,
        .height = rh,
        .format_key = gl_static.hdr_active ? 0x881Au : 0x8058u,
        .samples = gl_static.postfx_msaa_samples > 0
            ? (uint32_t)gl_static.postfx_msaa_samples : 1u,
        .usage = R_RG_USAGE_COLOR_ATTACH | R_RG_USAGE_SAMPLED,
        .estimated_bytes = scene_bytes *
            (gl_static.postfx_msaa_samples > 0
                ? (uint64_t)gl_static.postfx_msaa_samples : 1ULL),
    };
    uint32_t res_back = R_RG_ImportExternal(rg, "backbuffer", &back_desc, R_RG_STATE_PRESENT);
    uint32_t res_scene = (pp_flags != PP_NONE)
        ? R_RG_DeclareTransient(rg, "gl_scene", &scene_desc) : res_back;
    uint32_t res_bloom = R_RG_INVALID_RESOURCE;
    uint32_t res_dof = R_RG_INVALID_RESOURCE;
    uint32_t res_crt = R_RG_INVALID_RESOURCE;

    if (shadowmaps_active) {
      R_RG_AddPass(rg, "shadows", R_RG_PASS_GRAPHICS, false);
    }
    uint32_t p_scene = R_RG_AddPass(rg, "scene", R_RG_PASS_GRAPHICS, false);
    R_RG_PassWrite(rg, p_scene, res_scene, R_RG_STATE_COLOR_WRITE);
    if (pp_flags & PP_BLOOM) {
      res_bloom = R_RG_DeclareTransient(rg, "gl_bloom", &scene_desc);
      R_RG_PassWrite(rg, p_scene, res_bloom, R_RG_STATE_COLOR_WRITE);
      uint32_t p_bloom = R_RG_AddPass(rg, "bloom", R_RG_PASS_GRAPHICS, false);
      R_RG_PassRead(rg, p_bloom, res_bloom, R_RG_STATE_SHADER_READ);
      R_RG_PassWrite(rg, p_bloom, res_bloom, R_RG_STATE_COLOR_WRITE);
    }
    if (pp_flags & PP_DOF) {
      res_dof = R_RG_DeclareTransient(rg, "gl_dof", &scene_desc);
      uint32_t p_dof = R_RG_AddPass(rg, "dof", R_RG_PASS_GRAPHICS, false);
      R_RG_PassRead(rg, p_dof, res_scene, R_RG_STATE_SHADER_READ);
      R_RG_PassWrite(rg, p_dof, res_dof, R_RG_STATE_COLOR_WRITE);
    }
    if (pp_flags & (PP_BLOOM | PP_WATERWARP | PP_DOF | PP_RESCALE | PP_REFRACT |
                    PP_CRT | PP_POSTFX)) {
      uint32_t post_dst = (pp_flags & PP_CRT)
          ? (res_crt = R_RG_DeclareTransient(rg, "gl_crt", &back_desc))
          : res_back;
      uint32_t p_post = R_RG_AddPass(rg, "postprocess", R_RG_PASS_GRAPHICS, false);
      R_RG_PassRead(rg, p_post,
                    res_dof != R_RG_INVALID_RESOURCE ? res_dof : res_scene,
                    R_RG_STATE_SHADER_READ);
      if (res_bloom != R_RG_INVALID_RESOURCE) {
        R_RG_PassRead(rg, p_post, res_bloom, R_RG_STATE_SHADER_READ);
      }
      R_RG_PassWrite(rg, p_post, post_dst, R_RG_STATE_COLOR_WRITE);
      if (res_crt != R_RG_INVALID_RESOURCE) {
        uint32_t p_crt = R_RG_AddPass(rg, "crt", R_RG_PASS_GRAPHICS, false);
        R_RG_PassRead(rg, p_crt, res_crt, R_RG_STATE_SHADER_READ);
        R_RG_PassWrite(rg, p_crt, res_back, R_RG_STATE_COLOR_WRITE);
      }
    }
    R_RG_Compile(rg, &gl_static.rg_pool, (uint64_t)glr.drawframe, rg_now_ms, NULL, NULL);
  }

  GL_ClassifyEntities();

  /* REND-08 / REND-11: Gather live dlights + automatic map lights / sidecars / emissive proxies */
  static dlight_t gl_combined_dlights[R_LIGHT_CLUSTER_MAX_LIGHTS_SSBO];
  if (!(glr.fd.rdflags & RDF_NOWORLDMODEL) &&
      ((gl_dynamic && gl_dynamic->integer) || R_MapLights_GetMode() != R_LIGHTING_CLASSIC)) {
    const r_map_light_set_t *mls = R_MapLights_GetCurrent();
    const bool want_proxies = r_surfaceLightProxies && r_surfaceLightProxies->integer > 0;
    const bool want_sidecar = mls && mls->count > 0;
    const bool can_cluster = (gl_config.hw_caps.effective_tier >= R_TIER_MODERN &&
                              gl_static.cluster_program &&
                              gl_config.hw_caps.use_ssbo_lights);
    const int max_combined = can_cluster
        ? (int)min(gl_config.hw_caps.max_lights
                       ? gl_config.hw_caps.max_lights
                       : R_LIGHT_CLUSTER_MAX_LIGHTS_SSBO,
                   R_LIGHT_CLUSTER_MAX_LIGHTS_SSBO)
        : MAX_DLIGHTS;
    const int total_n = R_MapLights_GatherFrameLights(
        gl_static.world.cache, &glr.fd, want_sidecar, want_proxies,
        gl_combined_dlights, max_combined);
    if (total_n > 0) {
      glr.fd.dlights = gl_combined_dlights;
      glr.fd.num_dlights = total_n;
    }
  }

  /* REND-11: Update dynamic indirect GI bounce grid & resolve Sun/lighting uniforms */
  r_map_lighting_info_t ml_info;
  memset(&ml_info, 0, sizeof(ml_info));
  {
    const bool world_view = !(glr.fd.rdflags & RDF_NOWORLDMODEL);
  if (world_view) {
    R_BlueNoise_AdvanceFrame();
    R_Material_TickWeather(glr.fd.frametime);
    R_MapLights_UpdateDynamicGiEx(gl_static.world.cache, glr.fd.dlights,
                                  glr.fd.num_dlights,
                                  gl_config.hw_caps.effective_tier);
    GL_GiGrid_Update();
  }
    R_MapLights_ResolveFrameState(
        world_view ? gl_static.world.cache : NULL,
        shadow_policy.sun_direction,
        shadow_policy.sun_enabled,
        &ml_info);
    if (world_view && ml_info.sun_active && shadow_policy.enabled) {
      shadow_policy.sun_enabled = true;
      VectorCopy(ml_info.sun_dir, shadow_policy.sun_direction);
    }
    const r_gi_grid_t *gi = R_MapLights_GetGiGrid();
    const float sun_angle_deg = Q_clipf(shadow_policy.sun_angle_deg, 0.05f, 10.0f);

    r_lighting_mode_t gl_eff_mode = ml_info.mode;
    if (R_LightingMode_IsRaytraced(gl_eff_mode)) {
      static bool gl_rt_warned = false;
      if (!gl_rt_warned) {
        gl_rt_warned = true;
        Com_WPrintf("OpenGL: r_lighting_mode '%s' requires the Vulkan renderer (r_renderer vulkan); falling back to realtime lighting.\n",
                    R_LightingMode_Name(gl_eff_mode));
      }
      gl_eff_mode = R_LIGHTING_REALTIME;
    }

    gls.u_block.r11_lighting[0] = world_view ? (float)gl_eff_mode : 0.0f;
    gls.u_block.r11_lighting[1] = world_view ? (float)ml_info.gi_mode : 0.0f;
    gls.u_block.r11_lighting[2] = ml_info.gi_strength;
    gls.u_block.r11_lighting[3] = ml_info.direct_scale;

    VectorCopy(ml_info.sun_dir, gls.u_block.r11_sun_dir);
    gls.u_block.r11_sun_dir[3] = tanf(DEG2RAD(sun_angle_deg * 0.5f));

    VectorCopy(ml_info.sun_color, gls.u_block.r11_sun_color);
    gls.u_block.r11_sun_color[3] = (world_view && ml_info.sun_active) ? ml_info.sun_intensity : 0.0f;

    VectorCopy(ml_info.sky_ambient, gls.u_block.r11_sky_ambient);
    gls.u_block.r11_sky_ambient[3] = 0.0f;

    if (world_view && gi && gi->valid) {
      VectorCopy(gi->mins, gls.u_block.r11_gi_mins);
      gls.u_block.r11_gi_mins[3] = 1.0f;
      VectorCopy(gi->inv_size, gls.u_block.r11_gi_inv_size);
      gls.u_block.r11_gi_inv_size[3] = ml_info.has_sky ? 1.0f : 0.0f;
    } else {
      Vector4Set(gls.u_block.r11_gi_mins, 0.0f, 0.0f, 0.0f, 0.0f);
      Vector4Set(gls.u_block.r11_gi_inv_size, 1.0f, 1.0f, 1.0f,
                 (world_view && ml_info.has_sky) ? 1.0f : 0.0f);
    }
    const float fov_y = Q_clipf(glr.fd.fov_y > 1.0f ? glr.fd.fov_y : 75.0f, 10.0f, 170.0f);
    gls.u_block.r11_ssao[0] = (world_view && gl_static.postfx_dof) ? (float)ml_info.ssao_mode : 0.0f;
    gls.u_block.r11_ssao[1] = ml_info.ssao_strength;
    gls.u_block.r11_ssao[2] = ml_info.ssao_radius;
    gls.u_block.r11_ssao[3] = tanf(DEG2RAD(fov_y * 0.5f));
    {
      r_ssr_frame_params_t ssr_3d;
      R_SSR_GetFrameParams(gl_config.hw_caps.effective_tier, &ssr_3d);
      const int gl_ssr_3d = min(ssr_3d.ssr_effective, 2);
      const bool ssr_3d_on = world_view && gl_static.postfx_dof &&
                             !glr.in_reflection_pass && (gl_ssr_3d > 0);
      gls.u_block.r14_ssr[0] = ssr_3d_on ? (float)gl_ssr_3d : 0.0f;
      gls.u_block.r14_ssr[1] = ssr_3d.ssr_max_roughness;
      gls.u_block.r14_ssr[2] = ssr_3d.ssr_thickness;
      gls.u_block.r14_ssr[3] = ssr_3d.contact_shadows ? ssr_3d.contact_shadows_strength : 0.0f;
    }
    gls.u_block_dirty = true;
  }

  /* REND-08 & REND-09: Update per-frame presentation FX & linear HDR uniforms */
  {
    const bool world_view = !(glr.fd.rdflags & RDF_NOWORLDMODEL);
    const bool linear_pipe = GL_IsLinearPipeline();
    const float znear = Cvar_ClampValue(gl_znear, 1.0f, 16.0f);
    const float zfar = max(gl_static.world.size * 2.0f, 4096.0f);
    const float rw = (float)max(glr.render_width ? glr.render_width : glr.fd.width, 1);
    const float rh = (float)max(glr.render_height ? glr.render_height : glr.fd.height, 1);

    gls.u_block.dof_screen[0] = rw;
    gls.u_block.dof_screen[1] = rh;
    gls.u_block.dof_screen[2] = znear;
    gls.u_block.dof_screen[3] = zfar;
    gls.u_block.crt_texel[0] = 1.0f / rw;
    gls.u_block.crt_texel[1] = 1.0f / rh;

    gls.u_block.hdr_out_params[0] = linear_pipe ? 1.0f : 0.0f;
    gls.u_block.hdr_out_params[1] = (!r_outputDither || r_outputDither->integer) ? 1.0f : 0.0f;
    gls.u_block.hdr_out_params[2] = (world_view && r_hdrOutputCalibration)
        ? (float)R_HdrOutput_ClampCalibration(r_hdrOutputCalibration->integer) : 0.0f;
    gls.u_block.hdr_out_params[3] = lm.is_hdr ? 1.0f : 0.0f;

    gls.u_block.hdr_out_params2[0] = VID_GetEffectivePaperWhiteNits(
        r_hdrOutputPaperWhite ? r_hdrOutputPaperWhite->value : R_HDR_PAPER_WHITE_DEFAULT);
    gls.u_block.hdr_out_params2[1] = r_hdrOutputMaxNits
        ? R_HdrOutput_ClampMaxNits(r_hdrOutputMaxNits->value)
        : R_HDR_MAX_NITS_DEFAULT;
    gls.u_block.hdr_out_params2[2] = (r_gamma_ui && r_gamma_ui->integer) ? 1.0f : 0.0f;
    gls.u_block.hdr_out_params2[3] = (r_celShadingSteps && r_celShadingSteps->integer >= 2)
        ? (float)Q_clip(r_celShadingSteps->integer, 2, 8) : 0.0f;

    if (!R_MotionBlur_IsRequested()) {
      R_MotionBlur_Reset(&gl_mb_state);
    }
    gls.u_block.present_fx[0] = 0.0f;
    gls.u_block.present_fx[1] = 0.0f;
    Vector4Clear(gls.u_block.motion_blur);

    const r_liquid_type_t uw_type = world_view
        ? R_Liquids_CameraMedium(gl_static.world.cache, &glr.fd) : R_LIQUID_TYPE_NONE;
    const bool submerged = uw_type != R_LIQUID_TYPE_NONE;
    if (world_view && R_Liquids_WantsUnderwaterFX()) {
      R_Underwater_Update(submerged, uw_type, glr.fd.frametime, &gl_uw_state);
    } else {
      R_Underwater_Reset();
      memset(&gl_uw_state, 0, sizeof(gl_uw_state));
      VectorSet(gl_uw_state.absorption_rgb, 1.0f, 1.0f, 1.0f);
    }

    const float df_scale = (r_depthFade && r_depthFade->integer > 0)
        ? (1.0f / max(r_depthFadeScale ? r_depthFadeScale->value : 18.0f, 1.0f))
        : 0.0f;
    gls.u_block.present_fx[2] = (world_view && r_celShadingWorld && r_celShadingWorld->value > 0.0f)
        ? Q_clipf(r_celShadingWorld->value, 0.0f, 1.0f) : 0.0f;
    gls.u_block.present_fx[3] = df_scale;

    gls.u_block.present_fx2[0] = gl_uw_state.absorption_rgb[0];
    gls.u_block.present_fx2[1] = gl_uw_state.absorption_rgb[1];
    gls.u_block.present_fx2[2] = gl_uw_state.absorption_rgb[2];
    gls.u_block.present_fx2[3] = gl_uw_state.blend;
    Vector4Copy(gl_uw_state.inscatter, gls.u_block.uw_inscatter);

    const bool liquid_on = world_view && R_Liquids_GetQuality() >= R_LIQUID_QUALITY_LOW;
    gls.u_block.present_fx3[0] = gl_uw_state.dispersion;
    gls.u_block.present_fx3[1] = gl_uw_state.vignette;
    gls.u_block.present_fx3[2] = liquid_on ? 1.0f : 0.0f;
    gls.u_block.present_fx3[3] = znear;

    memset(gls.u_block.ripple_pos, 0, sizeof(gls.u_block.ripple_pos));
    memset(gls.u_block.ripple_params, 0, sizeof(gls.u_block.ripple_params));

    glr.refract_depth_valid = false;
    {
      const int target_w = glr.framebuffer_bound ? glr.render_width : r_config.width;
      const int target_h = glr.framebuffer_bound ? glr.render_height : r_config.height;
      const int vp_x = glr.framebuffer_bound ? 0 : glr.fd.x;
      const int vp_y = glr.framebuffer_bound ? 0 : glr.fd.y;
      const int vp_w = glr.framebuffer_bound ? glr.render_width : glr.fd.width;
      const int vp_h = glr.framebuffer_bound ? glr.render_height : glr.fd.height;
      const float zfar_liq = (glr.fd.rdflags & RDF_NOWORLDMODEL)
                                 ? 2048.0f
                                 : max(gl_static.world.size * 2.0f, 64.0f);
      r_liquid_uniforms_t liq_u;
      R_Liquids_PackUniforms(gl_warp_refraction ? gl_warp_refraction->value : 0.1f,
                             &glr.fd, 1.0f, target_w, target_h,
                             vp_x, vp_y, vp_w, vp_h, true,
                             false, znear, zfar_liq, &liq_u);
      memcpy(gls.u_block.liquid_wave, liq_u.wave, sizeof(gls.u_block.liquid_wave));
      memcpy(gls.u_block.liquid_optics, liq_u.optics, sizeof(gls.u_block.liquid_optics));
      memcpy(gls.u_block.liquid_surface, liq_u.surface, sizeof(gls.u_block.liquid_surface));
      memcpy(gls.u_block.liquid_bounds, liq_u.bounds, sizeof(gls.u_block.liquid_bounds));
      memcpy(gls.u_block.liquid_flags, liq_u.flags, sizeof(gls.u_block.liquid_flags));
      memcpy(gls.u_block.liquid_view_right, liq_u.view_right, sizeof(gls.u_block.liquid_view_right));
      memcpy(gls.u_block.liquid_view_up, liq_u.view_up, sizeof(gls.u_block.liquid_view_up));
      memcpy(gls.u_block.ripple_params[0], liq_u.aux_params, sizeof(liq_u.aux_params));
      memcpy(gls.u_block.ripple_params[1], liq_u.texel_info, sizeof(liq_u.texel_info));
    }
    gls.u_block_dirty = true;
  }

  {
    glCpuProfileGuard_t cpu_shadows = GL_ProfileCpuBegin(GL_CPU_PROFILE_SHADOWS);
    glDebugGroup_t shadow_group = GL_DebugGroupBegin("shadows");
    glGpuProfileGuard_t gpu_shadows = GL_ProfileGpuBegin(GL_GPU_PROFILE_SHADOWS);
    ShadowFrontend_BeginMainVisibilityGuard(gl_shadow_frontend, glr.visframe,
                                            glr.viewcluster1, glr.viewcluster2);
    ShadowFrontend_BuildFrame(gl_shadow_frontend, &glr.fd,
                              gl_static.world.cache, &shadow_policy,
                              &gl_shadow_backend_ops);
    if (ShadowFrontend_IsIdleForRelease(gl_shadow_frontend, &shadow_policy)) {
      GL_Shadow_ReleaseIdleResources();
      gl_shadow_frontend->idle_vram_released = true;
      gl_shadow_frontend->idle_vram_release_count++;
      gl_shadow_frontend->stats.idle_vram_releases =
          (int)gl_shadow_frontend->idle_vram_release_count;
    }
    ShadowFrontend_EndMainVisibilityGuard(gl_shadow_frontend, glr.visframe,
                                          glr.viewcluster1, glr.viewcluster2,
                                          "opengl");
    GL_ProfileGpuEnd(&gpu_shadows);
    GL_DebugGroupEnd(&shadow_group);
    GL_ProfileCpuEnd(&cpu_shadows);
  }

  gls.u_block.vieworg[3] = 0.0f;
  GL_RenderPlanarReflection();
  gls.u_block.fx_params[0] = R_Liquids_WantsForwardCaustics() ? 1.0f : 0.0f;
  gls.u_block.fx_params[1] = glr.reflect_valid
      ? (glr.reflect_is_portal_or_camera ? -1.0f : (glr.reflect_is_mirror ? -0.88f : 1.0f))
      : 0.0f;
  gls.u_block.fx_params[2] =
      ((glr.fd.rdflags & RDF_UNDERWATER) != 0 ||
       (!(glr.fd.rdflags & RDF_NOWORLDMODEL) && gl_static.world.cache &&
        gl_static.world.cache->nodes &&
        (BSP_PointLeaf(gl_static.world.cache->nodes, glr.fd.vieworg)->contents[0] & MASK_WATER) != 0))
          ? 1.0f : 0.0f;
  gls.u_block.fx_params[3] = glr.reflect_plane_z;
  memcpy(gls.u_block.m_reflect_vp, glr.reflect_vp, sizeof(gls.u_block.m_reflect_vp));
  gls.u_block_dirty = true;

  R_TAA_SetActiveJitter(gl_taa_params.jitter_ndc_x, gl_taa_params.jitter_ndc_y);
  GL_Setup3D();
  R_TAA_SetActiveJitter(0.0f, 0.0f);
  if (!(glr.fd.rdflags & RDF_NOWORLDMODEL)) {
    mat4_t unjit_proj;
    float zn = R_ClampZNear(gl_znear ? gl_znear->value : R_ZNEAR_DEFAULT);
    float zf = max(gl_static.world.size * 2.0f, 4096.0f);
    Matrix_Frustum(glr.fd.fov_x, glr.fd.fov_y, 1.0f, zn, zf, unjit_proj);
    GL_MultMatrix(gl_cur_unjittered_vp, unjit_proj, glr.viewmatrix);
    gl_cur_unjittered_vp_valid = true;
  } else {
    gl_cur_unjittered_vp_valid = false;
  }

  const int orig_dlights = glr.fd.num_dlights;
  static dlight_t gl_stress_dlights[R_LIGHT_CLUSTER_MAX_LIGHTS_SSBO];
  static cvar_t *dlight_stress = NULL;
  if (!dlight_stress)
    dlight_stress = Cvar_Get("r_dlight_stress", "0", CVAR_NOARCHIVE);
  if (dlight_stress && dlight_stress->integer > 0 &&
      !(glr.fd.rdflags & RDF_NOWORLDMODEL) && gl_dynamic &&
      gl_dynamic->integer) {
    const int max_stress = (gl_config.hw_caps.effective_tier >= R_TIER_MODERN &&
                            gl_static.cluster_program &&
                            gl_config.hw_caps.use_ssbo_lights)
        ? (int)min(gl_config.hw_caps.max_lights
                       ? gl_config.hw_caps.max_lights
                       : R_LIGHT_CLUSTER_MAX_LIGHTS_SSBO,
                   R_LIGHT_CLUSTER_MAX_LIGHTS_SSBO)
        : MAX_DLIGHTS;
    const int stress_count = R_BuildStressDlights(
        &glr.fd, dlight_stress->integer, gl_stress_dlights, max_stress);
    if (stress_count > orig_dlights) {
      glr.fd.dlights = gl_stress_dlights;
      glr.fd.num_dlights = stress_count;
    }
  }
  GL_ClusteredLights_BeginFrame(orig_dlights);

  {
    const float vol_znear = R_ClampZNear(gl_znear ? gl_znear->value : R_ZNEAR_DEFAULT);
    const float vol_zfar = max(gl_static.world.size * 2.0f, 4096.0f);
    const uint32_t vol_w = (uint32_t)max(glr.render_width ? glr.render_width : glr.fd.width, 1);
    const uint32_t vol_h = (uint32_t)max(glr.render_height ? glr.render_height : glr.fd.height, 1);
    R_Volumetrics_SetFrameContext(GL_IsLinearPipeline(),
                                  gl_fog && gl_fog->integer > 0);
    GL_Volumetrics_PrepareFrame(&glr.fd, &ml_info, &gl_uw_state,
                                vol_w, vol_h, vol_znear, vol_zfar);
    GL_Volumetrics_DispatchCompute();
    GL_Volumetrics_BindForScene();
    GL_Volumetrics_FillUniforms(gls.u_block.r12_vol, gls.u_block.r12_vol2);
    GL_PBR_BeginFrame();
    GL_Sky3D_BeginFrame();
    GL_EnhancedFX_BeginFrame();
    gls.u_block_dirty = true;
  }

  GL_SetupFrustum();

  R_Liquids_BeginFrameVolumes();
  if (!(glr.fd.rdflags & RDF_NOWORLDMODEL) && gl_drawworld->integer)
    GL_DrawWorld();

  const bool preserve_ssr_alpha =
      glr.framebuffer_bound && !glr.in_reflection_pass &&
      gls.u_block.r14_ssr[0] > 0.5f && qglColorMask != NULL;

  {
    glDebugGroup_t group = GL_DebugGroupBegin("opaque entities");
    glGpuProfileGuard_t gpu_ents = GL_ProfileGpuBegin(GL_GPU_PROFILE_ENTITIES);
    GL_DrawEntities(glr.ents.bmodels);
    GL_DrawOpaqueEntities(glr.ents.opaque);
    GL_Sky3D_RenderScene();
    if (preserve_ssr_alpha) {
      qglColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
    }
    GL_DrawDecals();
    GL_DrawBloodDecals();
    if (preserve_ssr_alpha) {
      qglColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    }
    GL_DrawPlayerOutlines();
    GL_DrawSimpleSprites(glr.ents.sprites);
    GL_ProfileGpuEnd(&gpu_ents);
    GL_DebugGroupEnd(&group);
  }

  GL_DrawDeferredCaustics();

  const bool vol_opaque_composited = GL_Volumetrics_CompositeOpaque();
  gls.volumetric_fog_active = vol_opaque_composited;

  if (preserve_ssr_alpha) {
    qglColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
  }
  {
    glDebugGroup_t group = GL_DebugGroupBegin("transparent surfaces");
    glGpuProfileGuard_t gpu =
        GL_ProfileGpuBegin(GL_GPU_PROFILE_TRANSPARENT);
    GL_DrawEntities(glr.ents.alpha_back);

    GL_DrawAlphaFaces();
    GL_DrawLavaHeatHaze();
    GL_DrawFXDistortion();
    GL_ProfileGpuEnd(&gpu);
    GL_DebugGroupEnd(&group);
  }

  {
    glDebugGroup_t group = GL_DebugGroupBegin("effects");
    glGpuProfileGuard_t gpu = GL_ProfileGpuBegin(GL_GPU_PROFILE_EFFECTS);
    GL_DrawBeams();

    GL_DrawParticles();
    GL_DrawEnhancedFX();
    GL_DrawCoronas();
    GL_ProfileGpuEnd(&gpu);
    GL_DebugGroupEnd(&group);
  }

  {
    glDebugGroup_t group = GL_DebugGroupBegin("flares");
    GL_OccludeFlares();

    GL_DrawFlares();
    GL_DebugGroupEnd(&group);
  }

  {
    glDebugGroup_t group = GL_DebugGroupBegin("front alpha entities");
    GL_DrawEntities(glr.ents.alpha_front);
    GL_DebugGroupEnd(&group);
  }
  if (preserve_ssr_alpha) {
    qglColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  }

  gls.volumetric_fog_active = false;
  if (vol_opaque_composited) {
    /* Opaque and transparent passes already applied Tier 2 froxels once each;
     * prevent GLS_POSTFX from applying volumetrics a second time. */
    gls.u_block.r12_vol[0] = 0.0f;
    gls.u_block_dirty = true;
  }

  {
    glDebugGroup_t group = GL_DebugGroupBegin("debug draw");
    GL_DrawDebugObjects();
    GL_DebugGroupEnd(&group);
  }

  if (glr.framebuffer_bound) {
    if (gl_static.postfx_msaa_samples > 0) {
      r_ssr_frame_params_t ssr_msaa;
      R_SSR_GetFrameParams(gl_config.hw_caps.effective_tier, &ssr_msaa);
      const bool need_depth_resolve =
          (pp_flags & PP_DOF) != 0 ||
          (r_celShadingWorld && r_celShadingWorld->value > 0.0f) ||
          R_MapLights_GetSsaoMode() > 0 ||
          GL_Volumetrics_IsActive() ||
          ssr_msaa.contact_shadows ||
          (ssr_msaa.ssr_effective > 0) ||
          gl_taa_params.taa_effective ||
          R_MotionBlur_IsRequested();
      GL_ResolveSceneFramebuffer(
          true,
          (pp_flags & PP_BLOOM) != 0 && gl_static.postfx_bloom_mrt,
          need_depth_resolve);
    }
    qglBindFramebuffer(GL_FRAMEBUFFER, 0);
    glr.framebuffer_bound = false;
  }

  tess.dlight_bits = 0;

  if (GL_Volumetrics_IsActive() &&
      GL_Volumetrics_EffectiveMode() == R_VOL_MODE_RAYMARCH) {
    GL_Volumetrics_RenderRaymarch((uint32_t)max(glr.framebuffer_width, 1),
                                  (uint32_t)max(glr.framebuffer_height, 1));
    GL_Volumetrics_FillUniforms(gls.u_block.r12_vol, gls.u_block.r12_vol2);
    GL_PBR_BeginFrame();
    gls.u_block_dirty = true;
  }

  // go back into 2D mode
  glCpuProfileGuard_t cpu_postfx = GL_ProfileCpuBegin(GL_CPU_PROFILE_POSTFX);
  glDebugGroup_t postfx_group = GL_DebugGroupBegin("postfx");
  glGpuProfileGuard_t gpu_postfx = GL_ProfileGpuBegin(GL_GPU_PROFILE_POSTFX);

  GL_Setup2D();
  GL_UpdatePostFxUniforms((pp_flags & PP_BLOOM) != 0);

  GLuint base_tex = TEXNUM_PP_SCENE;
  const bool bloom_built = (pp_flags & PP_BLOOM) != 0 &&
      (gls.u_block.postfx_bloom[2] > 0.0f || gl_showbloom->integer != 0);

  const bool run_offscreen_postfx = (pp_flags & PP_DOF) != 0 || bloom_built ||
      (gl_hdr && gl_hdr->integer && gl_hdr_auto && gl_hdr_auto->integer);
  if (run_offscreen_postfx && draw.scissor) {
    /* Offscreen post-processing FBOs start at (0,0) and must not be clipped by
     * the screen-space 4:3 crop scissor. */
    qglDisable(GL_SCISSOR_TEST);
    draw.scissor = false;
  }
  if (pp_flags & PP_DOF) {
    GL_DrawDof(FBO_POST);
    base_tex = TEXNUM_PP_POST;
  }
  if (bloom_built)
    GL_BuildBloom();

  GL_UpdateAutoExposure();

  if (run_offscreen_postfx)
    GL_Setup2D();

  if (pp_flags & (PP_BLOOM | PP_WATERWARP | PP_DOF | PP_RESCALE | PP_REFRACT |
                  PP_POSTFX))
    GL_DrawPostProcess(pp_flags, base_tex, 0, bloom_built);

  /* REND-14 / REND-19: Capture resolved linear scene into lazy temporal history when active. */
  if (gl_temporal_hist_fbo && gl_temporal_hist_tex &&
      !(glr.fd.rdflags & RDF_NOWORLDMODEL) && gl_static.postfx_dof) {
    const bool restore_scissor = draw.scissor;
    if (restore_scissor)
      qglDisable(GL_SCISSOR_TEST);
    qglBindFramebuffer(GL_READ_FRAMEBUFFER,
                       gl_static.postfx_msaa_samples > 0 ? FBO_SCENE_RESOLVE : FBO_SCENE);
    qglBindFramebuffer(GL_DRAW_FRAMEBUFFER, gl_temporal_hist_fbo);
    qglBlitFramebuffer(0, 0, gl_temporal_hist_w, gl_temporal_hist_h,
                       0, 0, gl_temporal_hist_w, gl_temporal_hist_h,
                       GL_COLOR_BUFFER_BIT, GL_NEAREST);
    qglBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (restore_scissor)
      qglEnable(GL_SCISSOR_TEST);
    gl_temporal_hist_valid = true;
    if (gl_cur_unjittered_vp_valid) {
      R_TAA_CommitFrame(&gl_taa_state, glr.fd.vieworg, glr.fd.viewangles,
                        (uint32_t)gl_temporal_hist_w, (uint32_t)gl_temporal_hist_h,
                        gl_cur_unjittered_vp);
    }
  } else if (!(glr.fd.rdflags & RDF_NOWORLDMODEL) && !gl_temporal_hist_tex) {
    gl_temporal_hist_valid = false;
  }

  if (r_polyblend->integer)
    GL_Blend();

  GL_ProfileGpuEnd(&gpu_postfx);
  GL_DebugGroupEnd(&postfx_group);
  GL_ProfileCpuEnd(&cpu_postfx);

#if USE_DEBUG
  if (gl_lightmap->integer > 1)
    Draw_Lightmaps();
#endif

  if (gl_showerrors->integer > 1)
    GL_ShowErrors(__func__);

  GL_RecordResolutionScaleTime(draw_start_us);
  GL_DebugGroupEnd(&render_group);
  GL_ProfileCpuEnd(&cpu_frame);
}

bool GL_R_SupportsPerPixelLighting(void) {
  return gl_backend->use_per_pixel_lighting();
}

void GL_R_BeginFrame(void) {
  memset(&c, 0, sizeof(c));
  GL_ProfileBeginFrame();
  GL_ProfileGpuFrameBegin();
  GL_RingBeginFrame();
  gl_frame_debug_group = GL_DebugGroupBegin("frame");

  if (gl_finish->integer)
    qglFinish();

  if (R_CropActive()) {
    qglDisable(GL_SCISSOR_TEST);
    qglViewport(0, 0, R_PhysicalWidth(), R_PhysicalHeight());
    qglClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    qglClear(GL_COLOR_BUFFER_BIT);
    qglClearColor(Vector4Unpack(gl_static.clearcolor));
  }

  GL_Setup2D();

  if (gl_clear->integer || (r_fastsky && r_fastsky->integer))
    qglClear(GL_COLOR_BUFFER_BIT);

  if (gl_showerrors->integer > 1)
    GL_ShowErrors(__func__);
}

void GL_R_EndFrame(void) {
#if defined(RENDERER_DLL)
  static cvar_t *cv_cl_async = NULL;
  if (!cv_cl_async && Cvar_FindVar)
    cv_cl_async = Cvar_FindVar("cl_async");
  int async = cv_cl_async ? cv_cl_async->integer : 0;
#else
  extern cvar_t *cl_async;
#endif

#if USE_DEBUG
  if (gl_showscrap->integer)
    Draw_Scrap();
#endif
  GL_Flush2D();

  if (gl_showtearing->integer)
    GL_DrawTearing();

  GL_DrawCrtEndFrame();

  /* PERF-13: progressive mip streaming tick & device VRAM pressure accounting */
  IMG_TickMipStreaming(glr.drawframe);
  if (gl_config.hw_caps.vram_budget_mib > 0) {
    r_asset_residency_snapshot_t snap;
    R_AssetResidency_GetSnapshot(&snap);
    R_AssetResidency_SetDeviceVramPressure(
        snap.total_vram_bytes,
        (uint64_t)gl_config.hw_caps.vram_budget_mib * 1024ULL * 1024ULL);
  }

  if (gl_showerrors->integer > 1)
    GL_ShowErrors(__func__);

  GL_ProfileGpuFrameEnd();
  GL_DebugGroupEnd(&gl_frame_debug_group);
  GL_ProfileEndFrame();
  GL_RingEndFrame();

  /* Periodic 30-second idle reclamation for transient render-graph pool slots */
  uint64_t now_ms = Sys_Milliseconds();
  if (gl_static.last_idle_check_ms == 0 ||
      now_ms - gl_static.last_idle_check_ms >= 5000ULL) {
    gl_static.last_idle_check_ms = now_ms;
    R_RG_PoolEvictIdle(&gl_static.rg_pool, now_ms, R_RG_IDLE_EVICT_MS, NULL, NULL);
  }

  vid->swap_buffers();

#if defined(RENDERER_DLL)
  if (qglFenceSync && async > 1 && !gl_static.sync)
#else
  if (qglFenceSync && cl_async->integer > 1 && !gl_static.sync)
#endif
    gl_static.sync = qglFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
}

bool GL_R_VideoSync(void) {
  if (!gl_static.sync)
    return true;

  if (qglClientWaitSync(gl_static.sync, GL_SYNC_FLUSH_COMMANDS_BIT, 0) ==
      GL_TIMEOUT_EXPIRED)
    return false;

  qglDeleteSync(gl_static.sync);
  gl_static.sync = 0;

  return true;
}

// ==============================================================================

static void GL_Strings_f(void) {
  GLint integer = 0;

  Com_Printf("GL_VENDOR: %s\n", qglGetString(GL_VENDOR));
  Com_Printf("GL_RENDERER: %s\n", qglGetString(GL_RENDERER));
  Com_Printf("GL_VERSION: %s\n", qglGetString(GL_VERSION));

  if (gl_config.ver_sl) {
    Com_Printf("GL_SHADING_LANGUAGE_VERSION: %s\n",
               qglGetString(GL_SHADING_LANGUAGE_VERSION));
  }

  if (Cmd_Argc() > 1) {
    Com_Printf("GL_EXTENSIONS: ");
    if (qglGetStringi) {
      qglGetIntegerv(GL_NUM_EXTENSIONS, &integer);
      for (int i = 0; i < integer; i++)
        Com_Printf("%s ", qglGetStringi(GL_EXTENSIONS, i));
    } else {
      const char *s = (const char *)qglGetString(GL_EXTENSIONS);
      if (s) {
        while (*s) {
          Com_Printf("%s", s);
          s += min(strlen(s), MAXPRINTMSG - 1);
        }
      }
    }
    Com_Printf("\n");
  }

  qglGetIntegerv(GL_MAX_TEXTURE_SIZE, &integer);
  Com_Printf("GL_MAX_TEXTURE_SIZE: %d\n", integer);

  if (qglClientActiveTexture) {
    qglGetIntegerv(GL_MAX_TEXTURE_UNITS, &integer);
    Com_Printf("GL_MAX_TEXTURE_UNITS: %d\n", integer);
  }

  if (gl_config.caps & QGL_CAP_TEXTURE_ANISOTROPY) {
    Com_Printf("GL_MAX_TEXTURE_MAX_ANISOTROPY: %.f\n",
               gl_config.max_anisotropy);
  }

  Com_Printf("GL_PFD: color(%d-bit) Z(%d-bit) stencil(%d-bit)\n",
             gl_config.colorbits, gl_config.depthbits, gl_config.stencilbits);
}

static void GL_GfxInfo_f(void) {
  GLint integer = 0;
  int render_w = glr.render_width ? glr.render_width : glr.fd.width;
  int render_h = glr.render_height ? glr.render_height : glr.fd.height;
  const char *renderer_name = "";
  const cvar_t *renderer_var = Cvar_FindVar("r_renderer");
  if (renderer_var)
    renderer_name = renderer_var->string;

  Com_Printf("\nGFXINFO\n");
  if (renderer_name && renderer_name[0])
    Com_Printf("Renderer: %s (%s backend)\n", renderer_name, gl_backend->name);
  else
    Com_Printf("Renderer: %s backend\n", gl_backend->name);

  Com_Printf("GL_VENDOR: %s\n", qglGetString(GL_VENDOR));
  Com_Printf("GL_RENDERER: %s\n", qglGetString(GL_RENDERER));
  Com_Printf("GL_VERSION: %s\n", qglGetString(GL_VERSION));
  if (gl_config.ver_sl)
    Com_Printf("GL_SHADING_LANGUAGE_VERSION: %s\n",
               qglGetString(GL_SHADING_LANGUAGE_VERSION));

  Com_Printf("GL_MAX_TEXTURE_SIZE: %d\n", gl_config.max_texture_size);
  if (qglClientActiveTexture) {
    qglGetIntegerv(GL_MAX_TEXTURE_UNITS, &integer);
    Com_Printf("GL_MAX_TEXTURE_UNITS: %d\n", integer);
  }
  if (qglGetIntegerv) {
    qglGetIntegerv(GL_MAX_DRAW_BUFFERS, &integer);
    Com_Printf("GL_MAX_DRAW_BUFFERS: %d\n", integer);
    if (qglGetStringi) {
      qglGetIntegerv(GL_NUM_EXTENSIONS, &integer);
      Com_Printf("GL_NUM_EXTENSIONS: %d\n", integer);
    }
  }

  Com_Printf("GL_PFD: color(%d-bit) Z(%d-bit) stencil(%d-bit)\n",
             gl_config.colorbits, gl_config.depthbits, gl_config.stencilbits);

  if (gl_config.caps & QGL_CAP_TEXTURE_ANISOTROPY)
    Com_Printf("GL_MAX_TEXTURE_MAX_ANISOTROPY: %.f\n",
               gl_config.max_anisotropy);

  Com_Printf(
      "Caps: shaders(%s) npot(%s) ssbo(%s) tex_lod_bias(%s) texture_bits(%s)\n",
      (gl_config.caps & QGL_CAP_SHADER) ? "yes" : "no",
      (gl_config.caps & QGL_CAP_TEXTURE_NON_POWER_OF_TWO) ? "yes" : "no",
      (gl_config.caps & QGL_CAP_SHADER_STORAGE) ? "yes" : "no",
      (gl_config.caps & QGL_CAP_TEXTURE_LOD_BIAS) ? "yes" : "no",
      (gl_config.caps & QGL_CAP_TEXTURE_BITS) ? "yes" : "no");

  Com_Printf("PostFX: shaders(%s) hdr_active(%s) framebuffer_ok(%s) fb(%dx%d) "
             "render(%dx%d) bloom_mrt(%s) dof_depth(%s) msaa(%dx) "
             "scale(%.2fx%.2f filter=%s)\n",
             gl_static.use_shaders ? "on" : "off",
             gl_static.hdr_active ? "yes" : "no",
             glr.framebuffer_ok ? "yes" : "no", glr.framebuffer_width,
             glr.framebuffer_height, render_w, render_h,
             gl_static.postfx_bloom_mrt ? "yes" : "no",
             gl_static.postfx_dof ? "yes" : "no",
             gl_static.postfx_msaa_samples,
             glr.render_scale_w, glr.render_scale_h,
             (!r_resolutionscale_filter || r_resolutionscale_filter->integer <= 0)
                 ? "linear"
                 : (r_resolutionscale_filter->integer == R_RESCALE_FILTER_NEAREST
                        ? "nearest" : "cas"));

  Com_Printf("ColorPipeline: %s | OutputHDR: requested=%d effective=sdr "
             "(backend=%s paper_white=%.0f max_nits=%.0f dither=%d)\n",
             R_ColorPipeline_Name(GL_IsLinearPipeline() ? R_COLOR_PIPELINE_LINEAR
                                                        : R_COLOR_PIPELINE_LEGACY),
             r_hdrDisplay ? r_hdrDisplay->integer : 0,
             r_outputBackend ? r_outputBackend->string : "auto",
             VID_GetEffectivePaperWhiteNits(
                 r_hdrOutputPaperWhite ? r_hdrOutputPaperWhite->value : R_HDR_PAPER_WHITE_DEFAULT),
             r_hdrOutputMaxNits
                 ? R_HdrOutput_ClampMaxNits(r_hdrOutputMaxNits->value)
                 : R_HDR_MAX_NITS_DEFAULT,
             (!r_outputDither || r_outputDither->integer) ? 1 : 0);

  {
    char tier_buf[512];
    R_FormatHwCapsSummary(&gl_config.hw_caps, tier_buf, sizeof(tier_buf));
    if (tier_buf[0]) {
      Com_Printf("%s\n", tier_buf);
    }
    Com_Printf("RenderGraph: passes=%u transients=%u aliased=%u pool_live=%u/%u reuse_hits=%llu idle_evicts=%llu\n",
               gl_static.frame_rg.pass_count,
               gl_static.frame_rg.transient_resources,
               gl_static.frame_rg.aliased_resources,
               gl_static.rg_pool.live_count,
               gl_static.rg_pool.max_slots,
               (unsigned long long)gl_static.rg_pool.reuse_hits,
               (unsigned long long)gl_static.rg_pool.idle_evictions);
    const r_map_lighting_info_t *ml = R_MapLights_GetLastInfo();
    if (ml) {
      Com_Printf("Lighting(REND-11): mode=%s sun=%s(%s) gi=%d ssao=%d map_lights=%u/%u\n",
                 R_LightingMode_Name(ml->mode),
                 ml->sun_active ? "on" : "off",
                 R_SunSource_Name(ml->sun_source),
                 ml->gi_mode, ml->ssao_mode,
                 ml->injected_light_count,
                 ml->entity_light_count + ml->emissive_light_count);
    }
    const r_volumetric_telemetry_t *vt = R_Volumetrics_GetTelemetry();
    if (vt) {
      const r_vol_grid_spec_t vspec = R_Volumetrics_GetGridSpec((r_vol_quality_t)vt->quality);
      Com_Printf("Volumetrics(REND-12): mode=%s(%d) quality=%s froxels=%ux%ux%u "
                 "raymarch_steps=%u temporal=%d lru=%u/%u vram=%.2fMiB\n",
                 R_Volumetrics_ModeName((r_vol_mode_t)vt->effective_mode),
                 vt->effective_mode, vspec.label,
                 vt->grid_w, vt->grid_h, vt->grid_d,
                 vt->raymarch_steps, vt->temporal_active ? 1 : 0,
                 vt->lru_slots_used, (unsigned)R_VOL_LRU_POOL_CAPACITY,
                 (double)vt->vram_bytes / (1024.0 * 1024.0));
    }
    R_Material_PrintInfo();
    {
      r_ssr_stats_t ssr_st;
      r_taa_stats_t taa_st;
      r_portal_stats_t portal_st;
      r_asset_residency_snapshot_t res_st;
      R_SSR_GetRuntimeStats(&ssr_st);
      R_TAA_GetRuntimeStats(&taa_st);
      R_Portals_GetRuntimeStats(&portal_st);
      R_AssetResidency_GetSnapshot(&res_st);
      Com_Printf("ModernFX(REND-14..20/PERF-13): ssr=%d contact=%d taa=%d cas=%d portals=%d(%u) subdiv=%d mipStream=%d vram=%.1fMiB\n",
                 ssr_st.ssr_mode, ssr_st.contact_shadows ? 1 : 0,
                 taa_st.active ? 1 : 0, taa_st.cas_active ? 1 : 0,
                 portal_st.active ? 1 : 0, portal_st.subviews_rendered,
                 Cvar_VariableInteger("r_model_subdivision"),
                 R_MipStream_IsEnabled() ? 1 : 0,
                 (double)res_st.total_vram_bytes / (1024.0 * 1024.0));
    }
  }

  if (Cmd_Argc() > 1) {
    Com_Printf("GL_EXTENSIONS: ");
    if (qglGetStringi) {
      qglGetIntegerv(GL_NUM_EXTENSIONS, &integer);
      for (int i = 0; i < integer; i++)
        Com_Printf("%s ", qglGetStringi(GL_EXTENSIONS, i));
    } else {
      const char *s = (const char *)qglGetString(GL_EXTENSIONS);
      if (s) {
        while (*s) {
          Com_Printf("%s", s);
          s += min(strlen(s), MAXPRINTMSG - 1);
        }
      }
    }
    Com_Printf("\n");
  }
}

static void GL_ShadowDump_f(void) {
  shadow_frontend_policy_t policy;
  ShadowFrontend_PolicyFromCvars(&gl_shadow_frontend_cvars, &policy);
  int focus = Cmd_Argc() > 1 ? Q_atoi(Cmd_Argv(1)) : -1;
  ShadowFrontend_Dump(gl_shadow_frontend, &policy, &gl_shadow_backend_ops,
                      focus);
}

static void GL_ShadowReport_f(void) {
  shadow_frontend_policy_t policy;
  ShadowFrontend_PolicyFromCvars(&gl_shadow_frontend_cvars, &policy);
  ShadowFrontend_Report(gl_shadow_frontend, &policy, &gl_shadow_backend_ops);
}

#if USE_DEBUG

static size_t GL_ViewCluster_m(char *buffer, size_t size) {
  return Q_snprintf(buffer, size, "%d", glr.viewcluster1);
}

static size_t GL_ViewLeaf_m(char *buffer, size_t size) {
  const bsp_t *bsp = gl_static.world.cache;

  if (bsp) {
    const mleaf_t *leaf = BSP_PointLeaf(bsp->nodes, glr.fd.vieworg);
    return Q_snprintf(buffer, size, "%td %d %d %d %#x", leaf - bsp->leafs,
                      leaf->cluster, leaf->numleafbrushes, leaf->numleaffaces,
                      leaf->contents[0]);
  }

  return Q_strlcpy(buffer, "", size);
}

#endif

static void gl_particles_style_changed(cvar_t *self) {
  (void)self;
  GL_UpdateParticleTexture();
}

static void gl_lightmap_nearest_changed(cvar_t *self) {
  (void)self;
  GL_UpdateLightmapFilter();
}

static void gl_lightmap_changed(cvar_t *self) {
  lm.scale = Cvar_ClampValue(
      r_lightmap_saturation ? r_lightmap_saturation : gl_coloredlightmaps,
      0, 1);
  lm.comp = !(gl_config.caps & QGL_CAP_TEXTURE_BITS) ? GL_RGBA
            : lm.scale                               ? GL_RGB
                                                     : GL_LUMINANCE;
  lm.add = 255 * Cvar_ClampValue(
      r_lightmap_brightness ? r_lightmap_brightness : gl_brightness, -1, 1);
  lm.modulate = Cvar_ClampValue(gl_modulate, 0, 1e6f);
  lm.modulate *= Cvar_ClampValue(gl_modulate_world, 0, 1e6f);
  lm.modulate *= gl_static.identity_light;
  if (Com_GameUsesQ1Runtime() && !Q1_CL_OverbrightEnabled()) {
    lm.modulate *= 0.5f;
  }
  if (gl_static.use_shaders &&
      (self == gl_brightness || self == r_lightmap_brightness ||
       self == gl_modulate ||
       self == gl_modulate_world) &&
      !gl_vertexlight->integer)
    return;
  lm.dirty = true; // rebuild all lightmaps next frame
}

static void gl_modulate_entities_changed(cvar_t *self) {
  gl_static.entity_modulate = Cvar_ClampValue(gl_modulate, 0, 1e6f);
  gl_static.entity_modulate *= Cvar_ClampValue(gl_modulate_entities, 0, 1e6f);
  if (gl_doublelight_entities && gl_doublelight_entities->integer) {
    gl_static.entity_modulate *= 2.0f;
  }
  gl_static.entity_modulate *= gl_static.identity_light;
  if (Com_GameUsesQ1Runtime() && !Q1_CL_OverbrightEnabled()) {
    gl_static.entity_modulate *= 0.5f;
  }
}

static void gl_modulate_changed(cvar_t *self) {
  gl_lightmap_changed(self);
  gl_modulate_entities_changed(self);
}

static void gl_bool_clamp_changed(cvar_t *self) {
  if (!self)
    return;
  const char *string = Cvar_ClampInteger(self, 0, 1) ? "1" : "0";
  if (!self->string || strcmp(self->string, string) != 0)
    Cvar_SetByVar(self, string, FROM_CODE);
}

void GL_UpdateOverbright(void) {
  int requested = r_overBrightBits ? r_overBrightBits->integer : 0;
  int overbright = requested < 0 ? -requested : requested;
  int max_bits = gl_config.colorbits > 16 ? 2 : 1;

  if (!(r_config.flags & QVF_GAMMARAMP))
    overbright = 0;

  if (!(r_config.flags & QVF_FULLSCREEN) && requested >= 0)
    overbright = 0;

  if (overbright > max_bits)
    overbright = max_bits;

  gl_static.overbright_bits = overbright;
  gl_static.identity_light = 1.0f / (float)(1 << gl_static.overbright_bits);

  if (r_mapOverBrightBits)
    gl_static.map_overbright_bits =
        Cvar_ClampInteger(r_mapOverBrightBits, 0, 4);
  else
    gl_static.map_overbright_bits = 0;

  if (r_mapOverBrightCap)
    gl_static.map_overbright_cap =
        Cvar_ClampInteger(r_mapOverBrightCap, 0, 255);
  else
    gl_static.map_overbright_cap = 255;

  gl_static.lightmap_shift =
      gl_static.map_overbright_bits - gl_static.overbright_bits;
}

// ugly hack to reset sky
static void gl_drawsky_changed(cvar_t *self) {
  if (gl_static.world.cache)
    CL_SetSky();
}

static void gl_novis_changed(cvar_t *self) {
  glr.viewcluster1 = glr.viewcluster2 = -2;
}

static void gl_swapinterval_changed(cvar_t *self) {
  if (!self)
    return;

  int value = Cvar_ClampInteger(self, -1, 1);
  const char *string = value < 0 ? "-1" : (value > 0 ? "1" : "0");
  if (!self->string || strcmp(self->string, string) != 0)
    Cvar_SetByVar(self, string, FROM_CODE);

  if (vid && vid->swap_interval)
    vid->swap_interval(value);
}

// gl_multisamples is retained for configs and commands written by older
// installations.  The shared archived r_multisamples cvar is what every
// Video UI and renderer now exposes; both settings request renderer restart
// because the platform context must be recreated with the selected count.
static void gl_multisample_changed(cvar_t *self) {
  if (!self)
    return;

  const int value = Cvar_ClampInteger(self, 0, 32);
  const char *string = va("%d", value);
  if (!self->string || strcmp(self->string, string) != 0)
    Cvar_SetByVar(self, string, FROM_CODE);
}

int GL_GetRequestedMsaaSamples(void) {
  return r_multisamples ? Cvar_ClampInteger(r_multisamples, 0, 32) : 0;
}

static void gl_register_multisample_cvars(void) {
  gl_multisamples = Cvar_Get("gl_multisamples", "0",
                             CVAR_REFRESH | CVAR_NOARCHIVE);
  r_multisamples = Cvar_Get("r_multisamples", gl_multisamples->string,
                             CVAR_ARCHIVE | CVAR_REFRESH);
  R_CvarSync_Register(r_multisamples, gl_multisamples, gl_multisample_changed);
}

static void gl_clearcolor_changed(cvar_t *self) {
  color_t color;

  if (!SCR_ParseColor(self->string, &color)) {
    Com_WPrintf("Invalid value '%s' for '%s'\n", self->string, self->name);
    Cvar_Reset(self);
    color.u32 = COLOR_U32_BLACK;
  }

  gl_static.clearcolor[0] = color.u8[0] / 255.0f;
  gl_static.clearcolor[1] = color.u8[1] / 255.0f;
  gl_static.clearcolor[2] = color.u8[2] / 255.0f;
  gl_static.clearcolor[3] = color.u8[3] / 255.0f;

  if (qglClearColor)
    qglClearColor(Vector4Unpack(gl_static.clearcolor));
}

static void gl_color_tint_changed(cvar_t *self) {
  color_t color;

  if (!SCR_ParseColor(self->string, &color)) {
    Com_WPrintf("Invalid value '%s' for '%s'\n", self->string, self->name);
    Cvar_Reset(self);
    color.u32 = COLOR_U32_WHITE;
  }

  gl_color_tint_value[0] = color.u8[0] / 255.0f;
  gl_color_tint_value[1] = color.u8[1] / 255.0f;
  gl_color_tint_value[2] = color.u8[2] / 255.0f;
}

static void gl_color_split_shadows_changed(cvar_t *self) {
  color_t color;

  if (!SCR_ParseColor(self->string, &color)) {
    Com_WPrintf("Invalid value '%s' for '%s'\n", self->string, self->name);
    Cvar_Reset(self);
    color.u32 = COLOR_U32_WHITE;
  }

  gl_color_split_shadow_value[0] = color.u8[0] / 255.0f;
  gl_color_split_shadow_value[1] = color.u8[1] / 255.0f;
  gl_color_split_shadow_value[2] = color.u8[2] / 255.0f;
}

static void gl_color_split_highlights_changed(cvar_t *self) {
  color_t color;

  if (!SCR_ParseColor(self->string, &color)) {
    Com_WPrintf("Invalid value '%s' for '%s'\n", self->string, self->name);
    Cvar_Reset(self);
    color.u32 = COLOR_U32_WHITE;
  }

  gl_color_split_highlight_value[0] = color.u8[0] / 255.0f;
  gl_color_split_highlight_value[1] = color.u8[1] / 255.0f;
  gl_color_split_highlight_value[2] = color.u8[2] / 255.0f;
}

static void GL_ResetColorLut(void) {
  gl_color_lut_size = 0.0f;
  gl_color_lut_inv_width = 0.0f;
  gl_color_lut_inv_height = 0.0f;
  gl_color_lut_handle = 0;
  gl_color_lut_texnum = 0;
  gl_color_lut_valid = false;
}

static void gl_color_lut_changed(cvar_t *self) {
  GL_ResetColorLut();

  if (!self || !self->string[0])
    return;

  qhandle_t handle = R_RegisterImage(
      self->string, IT_PIC, IF_PERMANENT | IF_EXACT | IF_NO_COLOR_ADJUST);
  if (!handle) {
    Com_WPrintf("Color LUT '%s' could not be loaded\n", self->string);
    return;
  }

  image_t *image = IMG_ForHandle(handle);
  if (!image || !image->upload_width || !image->upload_height) {
    Com_WPrintf("Color LUT '%s' has invalid dimensions\n", self->string);
    return;
  }

  int w = image->upload_width;
  int h = image->upload_height;
  int size = 0;

  if (w == h * h)
    size = h;
  else if (h == w * w)
    size = w;

  if (size <= 0) {
    Com_WPrintf("Color LUT '%s' expects NxN strip (got %dx%d)\n", self->string,
                w, h);
    return;
  }

  gl_color_lut_size = (float)size;
  gl_color_lut_inv_width = 1.0f / (float)w;
  gl_color_lut_inv_height = 1.0f / (float)h;
  gl_color_lut_handle = handle;
  gl_color_lut_texnum = image->texnum;
  gl_color_lut_valid = true;

  GL_BindTexture(TMU_LUT, gl_color_lut_texnum);
  qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

static void GL_UpdateHwCaps(void);

static void gl_render_tier_changed(cvar_t *self) {
  (void)self;
  GL_UpdateHwCaps();
}

static void GL_Register(void) {
  gl_render_tier = Cvar_Get("r_renderTier", "auto", CVAR_ARCHIVE);
  gl_render_tier->changed = gl_render_tier_changed;
  // regular variables
  gl_partscale = Cvar_Get("gl_partscale", "2", CVAR_ARCHIVE);
  gl_partstyle = Cvar_Get("gl_partstyle", "0", CVAR_ARCHIVE);
  gl_beamstyle = Cvar_Get("gl_beamstyle", "0", CVAR_ARCHIVE);
  gl_celshading = Cvar_Get("gl_celshading", "0", CVAR_ARCHIVE);
  gl_dotshading = Cvar_Get("gl_dotshading", "0", CVAR_ARCHIVE);
  gl_shadows = Cvar_Get("gl_shadows", "2", CVAR_ARCHIVE);
  gl_modulate = Cvar_Get("gl_modulate", "2", CVAR_ARCHIVE);
  gl_modulate->changed = gl_modulate_changed;
  gl_modulate_world = Cvar_Get("gl_modulate_world", "1", CVAR_ARCHIVE);
  gl_modulate_world->changed = gl_lightmap_changed;
  gl_coloredlightmaps = Cvar_Get("gl_coloredlightmaps", "1", 0);
  r_lightmap_saturation = Cvar_Get("r_lightmap_saturation",
                                   gl_coloredlightmaps->string,
                                   CVAR_ARCHIVE);
  R_CvarSync_Register(r_lightmap_saturation, gl_coloredlightmaps,
                      gl_lightmap_changed);
  gl_lightmap_bits = Cvar_Get("gl_lightmap_bits", "0", 0);
  gl_lightmap_bits->changed = gl_lightmap_changed;
  r_overBrightBits =
      Cvar_Get("r_overbright_bits", "1", CVAR_ARCHIVE | CVAR_FILES);
  r_overBrightBits_legacy =
      Cvar_Get("r_overBrightBits", r_overBrightBits->string,
               CVAR_FILES | CVAR_NOARCHIVE);
  r_mapOverBrightBits =
      Cvar_Get("r_map_overbright_bits", "0", CVAR_ARCHIVE | CVAR_FILES);
  r_mapOverBrightBits_legacy =
      Cvar_Get("r_mapOverBrightBits", r_mapOverBrightBits->string,
               CVAR_FILES | CVAR_NOARCHIVE);
  r_mapOverBrightCap =
      Cvar_Get("r_map_overbright_cap", "255", CVAR_ARCHIVE | CVAR_FILES);
  r_mapOverBrightCap_legacy =
      Cvar_Get("r_mapOverBrightCap", r_mapOverBrightCap->string,
               CVAR_FILES | CVAR_NOARCHIVE);
  gl_brightness = Cvar_Get("gl_brightness", "0", 0);
  r_lightmap_brightness =
      Cvar_Get("r_lightmap_brightness", gl_brightness->string, CVAR_ARCHIVE);
  R_CvarSync_Register(r_lightmap_brightness, gl_brightness,
                      gl_lightmap_changed);
  gl_dynamic = Cvar_Get("gl_dynamic", "1", 0);
  gl_dynamic->changed = gl_lightmap_changed;
  r_gpu_lightstyles = Cvar_Get("r_gpu_lightstyles", "1", CVAR_ARCHIVE);
  r_entity_sort = Cvar_Get("r_entity_sort", "1", CVAR_ARCHIVE);
  r_gl_instancing = Cvar_Get("r_gl_instancing", "1", CVAR_ARCHIVE);
  r_gl_mdi = Cvar_Get("r_gl_mdi", "-1", CVAR_ARCHIVE);
  r_gpu_cull = Cvar_Get("r_gpu_cull", "1", CVAR_ARCHIVE);
  gl_dlight_falloff = Cvar_Get("gl_dlight_falloff", "1", 0);
  gl_modulate_entities = Cvar_Get("gl_modulate_entities", "1", CVAR_ARCHIVE);
  gl_modulate_entities->changed = gl_modulate_entities_changed;
  gl_doublelight_entities = Cvar_Get("gl_doublelight_entities", "0", CVAR_ARCHIVE);
  gl_doublelight_entities->changed = gl_modulate_entities_changed;
  gl_glowmap_intensity = Cvar_Get("gl_glowmap_intensity", "1", 0);
  gl_flarespeed = Cvar_Get("gl_flarespeed", "8", 0);
  gl_fontshadow = Cvar_Get("gl_fontshadow", "0", 0);
  gl_shaders = Cvar_Get("gl_shaders", "1", CVAR_FILES);
  if (!gl_shadow_frontend_cvars_registered) {
    ShadowFrontend_RegisterCvars(&gl_shadow_frontend_cvars, "gl");
    gl_shadow_frontend_cvars_registered = true;
  }
#if USE_MD5
  gl_md5_load = Cvar_Get("gl_md5_load", "1", CVAR_FILES);
  gl_md5_use = Cvar_Get("gl_md5_use", "1", 0);
  gl_md5_distance = Cvar_Get("gl_md5_distance", "2048", 0);
#endif
  gl_waterwarp = Cvar_Get("gl_waterwarp", "1", CVAR_ARCHIVE);
  gl_warp_refraction = Cvar_Get("gl_warp_refraction", "0.1", 0);
  gl_fog = Cvar_Get("gl_fog", "1", 0);
  gl_bloom = Cvar_Get("gl_bloom", "1", CVAR_ARCHIVE);
  gl_bloom_iterations = Cvar_Get("gl_bloom_iterations", "1", CVAR_ARCHIVE);
  gl_bloom_downscale = Cvar_Get("gl_bloom_downscale", "2", CVAR_ARCHIVE);
  gl_bloom_firefly = Cvar_Get("gl_bloom_firefly", "10.0", CVAR_ARCHIVE);
  gl_bloom_levels = Cvar_Get("gl_bloom_levels", "5", CVAR_ARCHIVE);
  gl_bloom_threshold = Cvar_Get("gl_bloom_threshold", "1.0", CVAR_ARCHIVE);
  gl_bloom_knee = Cvar_Get("gl_bloom_knee", "0.5", CVAR_ARCHIVE);
  gl_bloom_intensity = Cvar_Get("gl_bloom_intensity", "1.0", CVAR_ARCHIVE);
  gl_bloom_saturation = Cvar_Get("gl_bloom_saturation", "1.0", CVAR_ARCHIVE);
  gl_bloom_scene_saturation =
      Cvar_Get("gl_bloom_scene_saturation", "1.0", CVAR_ARCHIVE);
  gl_color_correction = Cvar_Get("gl_color_correction", "1", CVAR_ARCHIVE);
  gl_color_brightness = Cvar_Get("gl_color_brightness", "0.0", CVAR_ARCHIVE);
  gl_color_contrast = Cvar_Get("gl_color_contrast", "1.0", CVAR_ARCHIVE);
  gl_color_saturation = Cvar_Get("gl_color_saturation", "1.0", CVAR_ARCHIVE);
  gl_color_tint = Cvar_Get("gl_color_tint", "white", CVAR_ARCHIVE);
  gl_color_tint->changed = gl_color_tint_changed;
  gl_color_tint->generator = Com_Color_g;
  gl_color_split_shadows =
      Cvar_Get("gl_color_split_shadows", "white", CVAR_ARCHIVE);
  gl_color_split_shadows->changed = gl_color_split_shadows_changed;
  gl_color_split_shadows->generator = Com_Color_g;
  gl_color_split_highlights =
      Cvar_Get("gl_color_split_highlights", "white", CVAR_ARCHIVE);
  gl_color_split_highlights->changed = gl_color_split_highlights_changed;
  gl_color_split_highlights->generator = Com_Color_g;
  gl_color_split_strength =
      Cvar_Get("gl_color_split_strength", "0.0", CVAR_ARCHIVE);
  gl_color_split_balance =
      Cvar_Get("gl_color_split_balance", "0.0", CVAR_ARCHIVE);
  gl_color_lut = Cvar_Get("gl_color_lut", "", CVAR_ARCHIVE);
  gl_color_lut->changed = gl_color_lut_changed;
  gl_color_lut_intensity =
      Cvar_Get("gl_color_lut_intensity", "1.0", CVAR_ARCHIVE);
  gl_hdr = Cvar_Get("gl_hdr", "0", CVAR_ARCHIVE);
  gl_hdr_tonemap = Cvar_Get("gl_hdr_tonemap", "0", CVAR_ARCHIVE);
  gl_hdr_exposure = Cvar_Get("gl_hdr_exposure", "1.0", CVAR_ARCHIVE);
  gl_hdr_white = Cvar_Get("gl_hdr_white", "4.0", CVAR_ARCHIVE);
  gl_hdr_gamma = Cvar_Get("gl_hdr_gamma", "2.2", CVAR_ARCHIVE);
  gl_hdr_auto = Cvar_Get("gl_hdr_auto_exposure", "0", CVAR_ARCHIVE);
  gl_hdr_auto_min = Cvar_Get("gl_hdr_auto_min_luma", "0.05", CVAR_ARCHIVE);
  gl_hdr_auto_max = Cvar_Get("gl_hdr_auto_max_luma", "4.0", CVAR_ARCHIVE);
  gl_hdr_auto_speed = Cvar_Get("gl_hdr_auto_speed", "2.0", CVAR_ARCHIVE);

  /* REND-09: Scene-referred linear HDR & display color management */
  r_colorPipeline = Cvar_Get("r_colorPipeline", "legacy", CVAR_ARCHIVE | CVAR_FILES);
  r_outputBackend = Cvar_Get("r_outputBackend", "auto", CVAR_ARCHIVE);
  r_hdrDisplay = Cvar_Get("r_hdrDisplay", "0", CVAR_ARCHIVE);
  r_hdrOutputPaperWhite = Cvar_Get("r_hdrOutputPaperWhite", "200", CVAR_ARCHIVE);
  r_hdrOutputMaxNits = Cvar_Get("r_hdrOutputMaxNits", "1000", CVAR_ARCHIVE);
  r_hdrOutputCalibration = Cvar_Get("r_hdrOutputCalibration", "0", CVAR_NOARCHIVE);
  r_outputDither = Cvar_Get("r_outputDither", "1", CVAR_ARCHIVE);
  r_gamma_ui = Cvar_Get("r_gamma_ui", "0", CVAR_ARCHIVE);

  /* REND-08: Modern Presentation & Visibility Suite */
  r_depthFade = Cvar_Get("r_depthFade", "0", CVAR_ARCHIVE);
  r_depthFadeScale = Cvar_Get("r_depthFadeScale", "18", CVAR_ARCHIVE);
  r_ext_alpha_to_coverage = Cvar_Get("r_ext_alpha_to_coverage", "0", CVAR_ARCHIVE);
  r_liquid = Cvar_Get("r_liquid", "0", CVAR_NOARCHIVE);
  r_liquidRipples = Cvar_Get("r_liquidRipples", "1", CVAR_NOARCHIVE);
  r_underwater = Cvar_Get("r_underwater", "0", CVAR_NOARCHIVE);
  R_MotionBlur_RegisterCvars();
  r_motionBlur = Cvar_Get("r_motionBlur", "0", CVAR_ARCHIVE);
  r_motionBlurStrength = Cvar_Get("r_motionBlurStrength", "0.65", CVAR_ARCHIVE);
  r_motionBlurMax = Cvar_Get("r_motionBlurMax", "0.035", CVAR_ARCHIVE);
  r_celShadingSteps = Cvar_Get("r_celShadingSteps", "0", CVAR_ARCHIVE);
  r_celShadingWeaponScale = Cvar_Get("r_celShadingWeaponScale", "0.5", CVAR_ARCHIVE);
  r_celShadingWorld = Cvar_Get("r_celShadingWorld", "0", CVAR_ARCHIVE);
  r_surfaceLightProxies = Cvar_Get("r_surfaceLightProxies", "0", CVAR_ARCHIVE);
  R_PresentationFX_Init();

  if (gl_bloom_iterations->modified_count == 0 && gl_bloom->integer > 1) {
    int legacy_iters = Cvar_ClampInteger(gl_bloom, 1, 8);
    Cvar_SetByVar(gl_bloom_iterations, va("%d", legacy_iters), FROM_CODE);
  }
  r_dof = Cvar_Get("r_dof", "1", CVAR_ARCHIVE);
  r_dof_allow_stencil = Cvar_Get("r_dof_allow_stencil", "1", CVAR_ARCHIVE);
  r_dofBlurRange = Cvar_Get("r_dofBlurRange", "0.0", 0);
  r_dofBlurRange_legacy = Cvar_Get("r_dof_blur_range", r_dofBlurRange->string,
                                   CVAR_NOARCHIVE);
  r_dofFocusDistance = Cvar_Get("r_dofFocusDistance", "0.0", 0);
  r_dofFocusDistance_legacy =
      Cvar_Get("r_dof_focus_distance", r_dofFocusDistance->string,
               CVAR_NOARCHIVE);
  r_dofFocusRange = Cvar_Get("r_dofFocusRange", "0.0", 0);
  r_dofFocusRange_legacy =
      Cvar_Get("r_dof_focus_range", r_dofFocusRange->string, CVAR_NOARCHIVE);
  r_crt = Cvar_Get("r_crt", "0", CVAR_ARCHIVE);
  r_crt_legacy = Cvar_Get("r_crtmode", r_crt->string, CVAR_NOARCHIVE);
  r_crt_amount = Cvar_Get("r_crt_amount", "1.0", CVAR_ARCHIVE);
  r_crt_amount_legacy =
      Cvar_Get("r_crtAmount", r_crt_amount->string, CVAR_NOARCHIVE);
  r_crt_scanline_strength =
      Cvar_Get("r_crt_scanline_strength", "0.55", CVAR_ARCHIVE);
  r_crt_scanline_strength_legacy = Cvar_Get(
      "r_crtScanlineStrength", r_crt_scanline_strength->string, CVAR_NOARCHIVE);
  r_crt_mask_strength = Cvar_Get("r_crt_mask_strength", "0.35", CVAR_ARCHIVE);
  r_crt_mask_strength_legacy = Cvar_Get(
      "r_crtMaskStrength", r_crt_mask_strength->string, CVAR_NOARCHIVE);
  r_crt_curvature = Cvar_Get("r_crt_curvature", "0.01", CVAR_ARCHIVE);
  r_crt_curvature_legacy =
      Cvar_Get("r_crtCurvature", r_crt_curvature->string, CVAR_NOARCHIVE);
  r_crt_chromatic = Cvar_Get("r_crt_chromatic", "1.35", CVAR_ARCHIVE);
  r_crt_chromatic_legacy =
      Cvar_Get("r_crtChromatic", r_crt_chromatic->string, CVAR_NOARCHIVE);
  r_signal_ntsc = Cvar_Get("r_signal_ntsc", "0", CVAR_ARCHIVE);
  r_signal_ntsc_strength = Cvar_Get("r_signal_ntsc_strength", "0.75", CVAR_ARCHIVE);
  r_display_lcd = Cvar_Get("r_display_lcd", "0", CVAR_ARCHIVE);
  r_display_lcd_grid = Cvar_Get("r_display_lcd_grid", "0.45", CVAR_ARCHIVE);
  r_display_lcd_ghosting = Cvar_Get("r_display_lcd_ghosting", "0.35", CVAR_ARCHIVE);
  r_display_mono = Cvar_Get("r_display_mono", "0", CVAR_ARCHIVE);
  r_display_mono_persistence =
      Cvar_Get("r_display_mono_persistence", "0.45", CVAR_ARCHIVE);
  r_voodoo = Cvar_Get("r_voodoo", "0", CVAR_ARCHIVE);
  r_voodoo_legacy = Cvar_Get("r_voodoo2", r_voodoo->string, CVAR_NOARCHIVE);
  r_voodoo_dither = Cvar_Get("r_voodoo_dither", "1", CVAR_ARCHIVE);
  r_voodoo_filter = Cvar_Get("r_voodoo_filter", "1.0", CVAR_ARCHIVE);
  r_voodoo_gamma = Cvar_Get("r_voodoo_gamma", "1.3", CVAR_ARCHIVE);
  r_voodoo_res_height = Cvar_Get("r_voodoo_res_height", "600", CVAR_ARCHIVE);
  r_retro_software = Cvar_Get("r_retro_software", "0", CVAR_ARCHIVE);
  r_retro_software_legacy =
      Cvar_Get("r_softmode", r_retro_software->string, CVAR_NOARCHIVE);
  r_retro_software_palette =
      Cvar_Get("r_retro_software_palette", "1", CVAR_ARCHIVE);
  r_retro_software_dither =
      Cvar_Get("r_retro_software_dither", "1", CVAR_ARCHIVE);
  r_retro_software_res_height =
      Cvar_Get("r_retro_software_res_height", "480", CVAR_ARCHIVE);
  Cvar_Get("r_retro_software_colormap", "1", CVAR_ARCHIVE);
  Cvar_Get("r_retro_software_dither_viewmodel", "0", CVAR_ARCHIVE);
  r_psx = Cvar_Get("r_psx", "0", CVAR_ARCHIVE);
  r_psx_legacy = Cvar_Get("r_ps1", r_psx->string, CVAR_NOARCHIVE);
  r_psx_snap = Cvar_Get("r_psx_snap", "1", CVAR_ARCHIVE);
  r_psx_affine = Cvar_Get("r_psx_affine", "0.75", CVAR_ARCHIVE);
  r_psx_dither = Cvar_Get("r_psx_dither", "1", CVAR_ARCHIVE);
  r_psx_res_height = Cvar_Get("r_psx_res_height", "240", CVAR_ARCHIVE);
  r_n64 = Cvar_Get("r_n64", "0", CVAR_ARCHIVE);
  r_n64_3point = Cvar_Get("r_n64_3point", "1", CVAR_ARCHIVE);
  r_n64_vi_blur = Cvar_Get("r_n64_vi_blur", "0.85", CVAR_ARCHIVE);
  r_n64_dither = Cvar_Get("r_n64_dither", "1", CVAR_ARCHIVE);
  r_n64_res_height = Cvar_Get("r_n64_res_height", "240", CVAR_ARCHIVE);
  r_lerpmodels = Cvar_Get("r_lerpmodels", "1", CVAR_ARCHIVE);
  r_cvar_alias_register();
  r_resolutionscale = Cvar_Get("r_resolutionscale", "0", CVAR_ARCHIVE);
  r_resolutionscale_aggressive =
      Cvar_Get("r_resolutionscale_aggressive", "0", CVAR_ARCHIVE);
  r_resolutionscale_filter =
      Cvar_Get("r_resolutionscale_filter", "0", CVAR_ARCHIVE);
  r_resolutionscale_fixedscale_h =
      Cvar_Get("r_resolutionscale_fixedscale_h", "1.0", CVAR_ARCHIVE);
  r_resolutionscale_fixedscale_w =
      Cvar_Get("r_resolutionscale_fixedscale_w", "1.0", CVAR_ARCHIVE);
  r_resolutionscale_gooddrawtime =
      Cvar_Get("r_resolutionscale_gooddrawtime", "0.9", CVAR_ARCHIVE);
  r_resolutionscale_increasespeed =
      Cvar_Get("r_resolutionscale_increasespeed", "0.1", CVAR_ARCHIVE);
  r_resolutionscale_lowerspeed =
      Cvar_Get("r_resolutionscale_lowerspeed", "0.1", CVAR_ARCHIVE);
  r_resolutionscale_numframesbeforelowering = Cvar_Get(
      "r_resolutionscale_numframesbeforelowering", "20", CVAR_ARCHIVE);
  r_resolutionscale_numframesbeforeraising = Cvar_Get(
      "r_resolutionscale_numframesbeforeraising", "200", CVAR_ARCHIVE);
  r_resolutionscale_targetdrawtime =
      Cvar_Get("r_resolutionscale_targetdrawtime", "1.125", CVAR_ARCHIVE);
  gl_resolution_scale =
      Cvar_Get("gl_resolution_scale", "1.0", CVAR_ARCHIVE);
  R_CvarSync_Register(gl_resolution_scale, r_resolutionscale_fixedscale_w,
                      gl_resolution_scale_changed);
  R_CvarSync_Register(gl_resolution_scale, r_resolutionscale_fixedscale_h,
                      NULL);
  if (fabsf(gl_resolution_scale->value - 1.0f) > 0.001f &&
      r_resolutionscale->integer == 0 &&
      fabsf(r_resolutionscale_fixedscale_w->value - 1.0f) <= 0.001f &&
      fabsf(r_resolutionscale_fixedscale_h->value - 1.0f) <= 0.001f) {
    Cvar_SetByVar(gl_resolution_scale, va("%.4g", R_ResolutionScale_Clamp(gl_resolution_scale->value)), FROM_CODE);
  } else if (r_resolutionscale->integer == 1 &&
             fabsf(r_resolutionscale_fixedscale_w->value -
                   r_resolutionscale_fixedscale_h->value) <= 0.001f &&
             fabsf(r_resolutionscale_fixedscale_w->value -
                   gl_resolution_scale->value) > 0.001f) {
    Cvar_SetByVar(r_resolutionscale_fixedscale_w,
                  va("%.4g", R_ResolutionScale_Clamp(r_resolutionscale_fixedscale_w->value)),
                  FROM_CODE);
  }
  gl_swapinterval = Cvar_Get("gl_swapinterval", "1", CVAR_NOARCHIVE);
  r_vsync = Cvar_Get("r_vsync", gl_swapinterval->string, CVAR_ARCHIVE);
  R_CvarSync_Register(r_vsync, gl_swapinterval, gl_swapinterval_changed);
  gl_register_multisample_cvars();

  // development variables
  gl_znear = Cvar_Get("gl_znear", "2", CVAR_ARCHIVE);
  gl_zfix = Cvar_Get("gl_zfix", "0", CVAR_ARCHIVE);
  r_lightmap_nearest = Cvar_Get("r_lightmap_nearest", "0", CVAR_ARCHIVE);
  r_lightmap_nearest->changed = gl_lightmap_nearest_changed;
  r_particles_style = Cvar_Get("r_particles_style", "0", CVAR_ARCHIVE);
  r_particles_style->changed = gl_particles_style_changed;
  r_caustics = Cvar_Get("r_caustics", "0", CVAR_NOARCHIVE);
  r_reflectivewater = Cvar_Get("r_reflectivewater", "0", CVAR_NOARCHIVE);
  r_reflectivewater_scale = Cvar_Get("r_reflectivewater_scale", "0.5", CVAR_NOARCHIVE);
  R_Decals_Init();
  gl_drawworld = Cvar_Get("gl_drawworld", "1", CVAR_CHEAT);
  gl_drawentities = Cvar_Get("gl_drawentities", "1", CVAR_CHEAT);
  gl_drawsky = Cvar_Get("gl_drawsky", "1", CVAR_ARCHIVE);
  gl_drawsky->changed = gl_drawsky_changed;
  r_fastsky = Cvar_Get("r_fastsky", "0", CVAR_ARCHIVE);
  gl_draworder = Cvar_Get("gl_draworder", "1", 0);
  gl_showtris = Cvar_Get("gl_showtris", "0", CVAR_CHEAT);
  gl_showorigins = Cvar_Get("gl_showorigins", "0", CVAR_CHEAT);
  gl_showtearing = Cvar_Get("gl_showtearing", "0", CVAR_CHEAT);
  gl_showbloom = Cvar_Get("gl_showbloom", "0", CVAR_CHEAT);
#if USE_DEBUG
  gl_showscrap = Cvar_Get("gl_showscrap", "0", 0);
  gl_nobind = Cvar_Get("gl_nobind", "0", CVAR_CHEAT);
  gl_novbo = Cvar_Get("gl_novbo", "0", CVAR_FILES);
  gl_test = Cvar_Get("gl_test", "0", 0);
#endif
  gl_cull_nodes = Cvar_Get("gl_cull_nodes", "1", 0);
  gl_cull_models = Cvar_Get("gl_cull_models", "1", 0);
  gl_showcull = Cvar_Get("gl_showcull", "0", CVAR_CHEAT);
  gl_clear = Cvar_Get("gl_clear", "0", 0);
  gl_clearcolor = Cvar_Get("gl_clearcolor", "black", 0);
  gl_clearcolor->changed = gl_clearcolor_changed;
  gl_clearcolor->generator = Com_Color_g;
  gl_finish = Cvar_Get("gl_finish", "0", 0);
  gl_persistent_buffers = Cvar_Get("gl_persistent_buffers", "1", CVAR_ARCHIVE);
  gl_novis = Cvar_Get("gl_novis", "0", 0);
  gl_novis->changed = gl_novis_changed;
  gl_lockpvs = Cvar_Get("gl_lockpvs", "0", CVAR_CHEAT);
  gl_lightmap = Cvar_Get("gl_lightmap", "0", CVAR_CHEAT);
  r_lightmap = Cvar_Get("r_lightmap", gl_lightmap->string, CVAR_CHEAT);
  R_CvarSync_Register(r_lightmap, gl_lightmap, gl_lightmap_changed);
  gl_fullbright = Cvar_Get("r_fullbright", "0", CVAR_CHEAT);
  gl_fullbright->changed = gl_lightmap_changed;
  gl_vertexlight = Cvar_Get("gl_vertexlight", "0", CVAR_ARCHIVE);
  gl_vertexlight->changed = gl_lightmap_changed;
  gl_lightgrid = Cvar_Get("gl_lightgrid", "1", 0);
  r_lightgrid = Cvar_Get("r_lightgrid", gl_lightgrid->string, CVAR_ARCHIVE);
  R_CvarSync_Register(r_lightgrid, gl_lightgrid, gl_bool_clamp_changed);
  gl_bool_clamp_changed(r_lightgrid);
  gl_polyblend = Cvar_Get("gl_polyblend", "1", CVAR_ARCHIVE);
  r_polyblend = Cvar_Get("r_polyblend", gl_polyblend->string,
                         CVAR_ARCHIVE);
  R_CvarSync_Register(r_polyblend, gl_polyblend, gl_bool_clamp_changed);
  gl_bool_clamp_changed(r_polyblend);
  gl_showerrors = Cvar_Get("gl_showerrors", "1", 0);
  gl_damageblend_frac = Cvar_Get("gl_damageblend_frac", "0.2", CVAR_ARCHIVE);

  GL_UpdateOverbright();
  gl_lightmap_changed(NULL);
  gl_modulate_entities_changed(NULL);
  gl_swapinterval_changed(r_vsync);
  gl_clearcolor_changed(gl_clearcolor);
  gl_color_tint_changed(gl_color_tint);
  gl_color_split_shadows_changed(gl_color_split_shadows);
  gl_color_split_highlights_changed(gl_color_split_highlights);
  gl_color_lut_changed(gl_color_lut);

  R_RegisterSharedCvarSync(false);

  Cmd_AddCommand("strings", GL_Strings_f);
  Cmd_AddCommand("gfxinfo", GL_GfxInfo_f);
  Cmd_AddCommand("r_shadow_dump", GL_ShadowDump_f);
  Cmd_AddCommand("gl_shadow_dump", GL_ShadowDump_f);
  Cmd_AddCommand("r_shadow_report", GL_ShadowReport_f);
  Cmd_AddCommand("r_volumetric_report", GL_Volumetrics_Report_f);
  Cmd_AddCommand("gl_volumetric_report", GL_Volumetrics_Report_f);

#if USE_DEBUG
  Cmd_AddMacro("gl_viewcluster", GL_ViewCluster_m);
  Cmd_AddMacro("gl_viewleaf", GL_ViewLeaf_m);
#endif
}

static void GL_Unregister(void) {
  R_CvarSync_Unregister(r_lightmap_saturation, gl_coloredlightmaps);
  R_CvarSync_Unregister(r_lightmap_brightness, gl_brightness);
  R_CvarSync_Unregister(r_vsync, gl_swapinterval);
  R_CvarSync_Unregister(r_multisamples, gl_multisamples);
  gl_multisamples = NULL;
  r_multisamples = NULL;
  R_CvarSync_Unregister(gl_resolution_scale, r_resolutionscale_fixedscale_w);
  R_CvarSync_Unregister(gl_resolution_scale, r_resolutionscale_fixedscale_h);
  if (r_lightmap_nearest)
    r_lightmap_nearest->changed = NULL;
  if (r_particles_style)
    r_particles_style->changed = NULL;
  R_CvarSync_Unregister(r_lightmap, gl_lightmap);
  R_CvarSync_Unregister(r_lightgrid, gl_lightgrid);
  r_lightgrid = NULL;
  R_CvarSync_Unregister(r_polyblend, gl_polyblend);
  gl_polyblend = NULL;
  r_polyblend = NULL;
  r_cvar_alias_unregister();
  Cmd_RemoveCommand("strings");
  Cmd_RemoveCommand("gfxinfo");
  Cmd_RemoveCommand("r_shadow_dump");
  Cmd_RemoveCommand("gl_shadow_dump");
  Cmd_RemoveCommand("r_shadow_report");
  Cmd_RemoveCommand("r_volumetric_report");
  Cmd_RemoveCommand("gl_volumetric_report");
  gl_shadow_frontend_cvars_registered = false;
}

static void APIENTRY myDebugProc(GLenum source, GLenum type, GLuint id,
                                 GLenum severity, GLsizei length,
                                 const GLchar *message, const void *userParam) {
  int level = PRINT_DEVELOPER;

  switch (severity) {
  case GL_DEBUG_SEVERITY_HIGH:
    level = PRINT_ERROR;
    break;
  case GL_DEBUG_SEVERITY_MEDIUM:
    level = PRINT_WARNING;
    break;
  case GL_DEBUG_SEVERITY_LOW:
    level = PRINT_ALL;
    break;
  }

  Com_LPrintf(level, "%s\n", message);
}

static bool gl_has_extension_name(const char *ext_name) {
  if (!ext_name || !*ext_name)
    return false;
  if (qglGetStringi) {
    GLint count = 0;
    qglGetIntegerv(GL_NUM_EXTENSIONS, &count);
    for (GLint i = 0; i < count; i++) {
      const char *s = (const char *)qglGetStringi(GL_EXTENSIONS, (GLuint)i);
      if (s && strcmp(s, ext_name) == 0)
        return true;
    }
    return false;
  }
  const char *exts = (const char *)qglGetString(GL_EXTENSIONS);
  if (!exts)
    return false;
  const size_t len = strlen(ext_name);
  const char *p = exts;
  while ((p = strstr(p, ext_name)) != NULL) {
    const bool start_ok = (p == exts || p[-1] == ' ');
    const bool end_ok = (p[len] == '\0' || p[len] == ' ');
    if (start_ok && end_ok)
      return true;
    p += len;
  }
  return false;
}

static uint32_t gl_query_dedicated_vram_mib(void) {
  // GL_NVX_gpu_memory_info: GL_GPU_MEMORY_INFO_DEDICATED_VIDMEM_NVX (KiB)
  if (gl_has_extension_name("GL_NVX_gpu_memory_info")) {
    GLint vram_kib = 0;
    GL_ClearErrors();
    qglGetIntegerv(0x9047, &vram_kib);
    if (qglGetError() == GL_NO_ERROR && vram_kib > 0)
      return (uint32_t)(vram_kib / 1024);
  }
  // GL_ATI_meminfo: GL_TEXTURE_FREE_MEMORY_ATI (4 ints; [0] = total free KiB)
  if (gl_has_extension_name("GL_ATI_meminfo")) {
    GLint info[4] = {0, 0, 0, 0};
    GL_ClearErrors();
    qglGetIntegerv(0x87FC, info);
    if (qglGetError() == GL_NO_ERROR && info[0] > 0)
      return (uint32_t)(info[0] / 1024);
  }
  return 0;
}

static void GL_SetupConfig(void) {
  GLint integer = 0;
  GLint sample_buffers = 0;
  GLint samples = 0;

  qglGetIntegerv(GL_MAX_TEXTURE_SIZE, &integer);
  gl_config.max_texture_size_log2 = Q_log2(min(integer, MAX_TEXTURE_SIZE));
  gl_config.max_texture_size = 1U << gl_config.max_texture_size_log2;

  if (gl_config.caps & QGL_CAP_CLIENT_VA) {
    qglGetIntegerv(GL_RED_BITS, &integer);
    gl_config.colorbits = integer;
    qglGetIntegerv(GL_GREEN_BITS, &integer);
    gl_config.colorbits += integer;
    qglGetIntegerv(GL_BLUE_BITS, &integer);
    gl_config.colorbits += integer;

    qglGetIntegerv(GL_DEPTH_BITS, &integer);
    gl_config.depthbits = integer;

    qglGetIntegerv(GL_STENCIL_BITS, &integer);
    gl_config.stencilbits = integer;
  } else if (qglGetFramebufferAttachmentParameteriv) {
    GLenum backbuf = gl_config.ver_es ? GL_BACK : GL_BACK_LEFT;

    qglGetFramebufferAttachmentParameteriv(
        GL_FRAMEBUFFER, backbuf, GL_FRAMEBUFFER_ATTACHMENT_RED_SIZE, &integer);
    gl_config.colorbits = integer;
    qglGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, backbuf,
                                           GL_FRAMEBUFFER_ATTACHMENT_GREEN_SIZE,
                                           &integer);
    gl_config.colorbits += integer;
    qglGetFramebufferAttachmentParameteriv(
        GL_FRAMEBUFFER, backbuf, GL_FRAMEBUFFER_ATTACHMENT_BLUE_SIZE, &integer);
    gl_config.colorbits += integer;

    qglGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_DEPTH,
                                           GL_FRAMEBUFFER_ATTACHMENT_DEPTH_SIZE,
                                           &integer);
    gl_config.depthbits = integer;

    qglGetFramebufferAttachmentParameteriv(
        GL_FRAMEBUFFER, GL_STENCIL, GL_FRAMEBUFFER_ATTACHMENT_STENCIL_SIZE,
        &integer);
    gl_config.stencilbits = integer;
  }

  if (qglDebugMessageCallback && qglIsEnabled(GL_DEBUG_OUTPUT)) {
    Com_Printf("Enabling GL debug output.\n");
    qglEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS);
    if (Cvar_VariableInteger("gl_debug") < 2)
      qglDebugMessageControl(GL_DONT_CARE, GL_DONT_CARE,
                             GL_DEBUG_SEVERITY_NOTIFICATION, 0, NULL, GL_FALSE);
    qglDebugMessageCallback(myDebugProc, NULL);
  }

  if (gl_config.caps & QGL_CAP_SHADER) {
    integer = 0;
    qglGetIntegerv(GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT, &integer);
    if (integer < 1)
      integer = 256;
    else if (integer & (integer - 1))
      integer = Q_npot32(integer);
    gl_config.ubo_align = integer;
  } else {
    gl_config.ubo_align = 256;
  }

  if (gl_config.caps & QGL_CAP_SHADER_STORAGE) {
    integer = 0;
    qglGetIntegerv(GL_MAX_VERTEX_SHADER_STORAGE_BLOCKS, &integer);
    if (integer < 2) {
      Com_DPrintf("Not enough shader storage blocks available\n");
      gl_config.caps &= ~QGL_CAP_SHADER_STORAGE;
    } else {
      integer = 1;
      qglGetIntegerv(GL_SHADER_STORAGE_BUFFER_OFFSET_ALIGNMENT, &integer);
      if (integer & (integer - 1))
        integer = Q_npot32(integer);
      Com_DPrintf("SSBO alignment: %d\n", integer);
      gl_config.ssbo_align = integer;
    }
  }

  if (gl_config.caps & QGL_CAP_BUFFER_TEXTURE) {
    integer = 0;
    qglGetIntegerv(GL_MAX_TEXTURE_BUFFER_SIZE, &integer);
    if (integer < MOD_MAXSIZE_GPU) {
      Com_DPrintf("Not enough buffer texture size available\n");
      gl_config.caps &= ~QGL_CAP_BUFFER_TEXTURE;
    }
  }

  if (gl_config.caps & QGL_CAP_TEXTURE_ANISOTROPY) {
    qglGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY, &gl_config.max_anisotropy);
  }

  gl_config.max_samples = 0;
  gl_config.max_renderbuffer_size = gl_config.max_texture_size;
  if (qglRenderbufferStorageMultisample) {
    GLint max_samples = 0;
    qglGetIntegerv(GL_MAX_SAMPLES, &max_samples);
    if (max_samples > 1)
      gl_config.max_samples = max_samples;
  }
  if (qglRenderbufferStorage) {
    GLint max_rb = 0;
    qglGetIntegerv(GL_MAX_RENDERBUFFER_SIZE, &max_rb);
    if (max_rb > 0)
      gl_config.max_renderbuffer_size = max_rb;
  }

  // Report the realized default framebuffer rather than only the requested
  // platform pixel format. This keeps paired headless evidence honest when a
  // driver declines a requested OpenGL multisample configuration.
  qglGetIntegerv(GL_SAMPLE_BUFFERS, &sample_buffers);
  qglGetIntegerv(GL_SAMPLES, &samples);
  {
    const char *vendor = (const char *)qglGetString(GL_VENDOR);
    const char *renderer = (const char *)qglGetString(GL_RENDERER);
    Q_strlcpy(gl_config.vendor, vendor ? vendor : "", sizeof(gl_config.vendor));
    Q_strlcpy(gl_config.renderer, renderer ? renderer : "",
              sizeof(gl_config.renderer));
    gl_config.dedicated_vram_mib = gl_query_dedicated_vram_mib();
    if (gl_config.dedicated_vram_mib > 0) {
      Com_MemBudget_UpdateGPU((uint64_t)gl_config.dedicated_vram_mib * 1024ULL * 1024ULL, 0);
    }
    Com_MemBudget_ResetSession();
    if (gl_config.caps & QGL_CAP_SHADER) {
      GLint max_ubo = 0;
      qglGetIntegerv(GL_MAX_UNIFORM_BLOCK_SIZE, &max_ubo);
      gl_config.max_ubo_bytes = max_ubo > 0 ? max_ubo : 16384;
    }
    if (gl_config.caps & QGL_CAP_SHADER_STORAGE) {
      GLint max_ssbo = 0;
      qglGetIntegerv(GL_MAX_SHADER_STORAGE_BLOCK_SIZE, &max_ssbo);
      gl_config.max_ssbo_bytes = max_ssbo > 0 ? max_ssbo : 0;
    }
    R_RG_PoolInit(&gl_static.rg_pool, 32u,
                  (sizeof(void *) <= 4) ? (128ULL * 1024ULL * 1024ULL)
                                        : (512ULL * 1024ULL * 1024ULL));
    GL_UpdateHwCaps();
  }
  Com_Printf("GL_RENDERER: %s\n", gl_config.renderer);
  Com_Printf("OpenGL: framebuffer MSAA %dx%s.\n",
             sample_buffers > 0 ? samples : 0,
             sample_buffers > 0 ? "" : " (disabled)");

  GL_ShowErrors(__func__);
}

static void GL_InitTables(void) {
  for (int i = 0; i < NUMVERTEXNORMALS; i++) {
    const vec_t *v = bytedirs[i];
    float lat = acosf(v[2]);
    float lng = atan2f(v[1], v[0]);

    gl_static.latlngtab[i][0] = (int)(lat * (255 / (2 * M_PIf))) & 255;
    gl_static.latlngtab[i][1] = (int)(lng * (255 / (2 * M_PIf))) & 255;
  }

  for (int i = 0; i < 256; i++)
    gl_static.sintab[i] = sinf(i * (2 * M_PIf / 255));
}

static void GL_PostInit(void) {
  r_registration_sequence = 1;

  if (gl_shaders->modified_count != gl_shaders_modified) {
    GL_ShutdownState();
    GL_InitState();
    gl_shaders_modified = gl_shaders->modified_count;
  }
  GL_ClearState();
  if (r_overBrightBits) {
    GL_UpdateOverbright();
    gl_lightmap_changed(NULL);
    gl_modulate_entities_changed(NULL);
  }
  GL_InitImages();
  GL_InitQueries();
  MOD_Init();
}

void GL_InitQueries(void) {
  if (!qglBeginQuery)
    return;

  gl_static.samples_passed = GL_SAMPLES_PASSED;
  if (gl_config.ver_gl >= QGL_VER(3, 3) || gl_config.ver_es >= QGL_VER(3, 0))
    gl_static.samples_passed = GL_ANY_SAMPLES_PASSED;

  Q_assert(!gl_static.queries);
  gl_static.queries =
      HashMap_TagCreate(int, glquery_t, HashInt32, NULL, TAG_RENDERER);
}

void GL_DeleteQueries(void) {
  if (!gl_static.queries)
    return;

  uint32_t map_size = HashMap_Size(gl_static.queries);
  for (int i = 0; i < map_size; i++) {
    glquery_t *q = HashMap_GetValue(glquery_t, gl_static.queries, i);
    qglDeleteQueries(1, &q->query);
  }

  if (map_size)
    Com_DPrintf("%s: %u queries deleted\n", __func__, map_size);

  HashMap_Destroy(gl_static.queries);
  gl_static.queries = NULL;
}

// ==============================================================================

static void Draw_Stats_s(void) {
  SCR_StatKeyValuei("Nodes visible", glr.nodes_visible);
  SCR_StatKeyValuei("Nodes culled", c.nodesCulled);
  SCR_StatKeyValuei("Nodes drawn", c.nodesDrawn);
  SCR_StatKeyValuei("Leaves drawn", c.leavesDrawn);
  SCR_StatKeyValuei("Faces drawn", c.facesDrawn);
  SCR_StatKeyValuei("Faces culled", c.facesCulled);
  SCR_StatKeyValuei("Boxes culled", c.boxesCulled);
  SCR_StatKeyValuei("Spheres culled", c.spheresCulled);
  SCR_StatKeyValuei("RtBoxes culled", c.rotatedBoxesCulled);
  SCR_StatKeyValuei("Shadows culled", c.shadowsCulled);
  SCR_StatKeyValuei("Tris drawn", c.trisDrawn);
  SCR_StatKeyValuei("Tex switches", c.texSwitches);
  SCR_StatKeyValuei("Tex uploads", c.texUploads);
  SCR_StatKeyValuei("LM texels", c.lightTexels);
  SCR_StatKeyValuei("Batches drawn", c.batchesDrawn);
  SCR_StatKeyValuef("Faces / batch", c.batchesDrawn
                                         ? (float)c.facesDrawn / c.batchesDrawn
                                         : 0.0f);
  SCR_StatKeyValuef("Tris / batch", c.batchesDrawn
                                        ? (float)c.facesTris / c.batchesDrawn
                                        : 0.0f);
  SCR_StatKeyValuei("2D batches", c.batchesDrawn2D);
  SCR_StatKeyValuei("Total entities", glr.fd.num_entities);
  SCR_StatKeyValuei("Total dlights", glr.fd.num_dlights);
  SCR_StatKeyValuei("Total particles", glr.fd.num_particles);
  SCR_StatKeyValuei("Uniform uploads", c.uniformUploads);
  SCR_StatKeyValuei("Array binds", c.vertexArrayBinds);
  SCR_StatKeyValuei("Occl. queries", c.occlusionQueries);
  SCR_StatKeyValuei("Total dlights", c.dlightsTotal);
  SCR_StatKeyValuei("Used dlights", c.dlightsUsed);
  SCR_StatKeyValuei("Dlights entculled", c.dlightsNotUsed);
  SCR_StatKeyValuei("Dlight uploads", c.dlightUploads);
  SCR_StatKeyValuei("Dlight frustum culled", c.dlightsCulled);
  SCR_StatKeyValuei("Dlight pre-culled", c.dlightsEntCulled);
  SCR_StatKeyValue("Stream bytes",
                   va("v:%llu i:%llu tex:%llu",
                      (unsigned long long)c.streamedVertexBytes,
                      (unsigned long long)c.streamedIndexBytes,
                      (unsigned long long)c.textureUploadBytes));
  SCR_StatKeyValue("Fast paths",
                   va("shd:%d lerp:%d vbo:%d ppl:%d",
                      gl_telemetry.shaders_used,
                      gl_telemetry.gpu_lerp_used,
                      gl_telemetry.world_static_vbo_used,
                      gl_telemetry.ppl_used));
  SCR_StatKeyValuef("CPU frame ms",
                    GL_ProfileCpuMilliseconds(GL_CPU_PROFILE_FRAME));
  SCR_StatKeyValuef("CPU world node ms",
                    GL_ProfileCpuMilliseconds(GL_CPU_PROFILE_WORLD_NODE));
  SCR_StatKeyValuef("CPU push lights ms",
                    GL_ProfileCpuMilliseconds(GL_CPU_PROFILE_PUSH_LIGHTS));
  SCR_StatKeyValuef("CPU postfx ms",
                    GL_ProfileCpuMilliseconds(GL_CPU_PROFILE_POSTFX));
  SCR_StatKeyValuef("GPU world ms",
                    GL_ProfileGpuMilliseconds(GL_GPU_PROFILE_WORLD_OPAQUE));
  SCR_StatKeyValuef("GPU effects ms",
                    GL_ProfileGpuMilliseconds(GL_GPU_PROFILE_EFFECTS));
  SCR_StatKeyValuef("GPU postfx ms",
                    GL_ProfileGpuMilliseconds(GL_GPU_PROFILE_POSTFX));
  SCR_StatKeyValuef("GPU frame ms", GL_ProfileGpuFrameMilliseconds());
}

void GL_PrintStats(void) {
  const float gpu_world =
      GL_ProfileGpuMilliseconds(GL_GPU_PROFILE_WORLD_OPAQUE) +
      GL_ProfileGpuMilliseconds(GL_GPU_PROFILE_LIGHTMAP_UPDATE);
  const float gpu_effects =
      GL_ProfileGpuMilliseconds(GL_GPU_PROFILE_EFFECTS) +
      GL_ProfileGpuMilliseconds(GL_GPU_PROFILE_TRANSPARENT);
  const float gpu_post = GL_ProfileGpuMilliseconds(GL_GPU_PROFILE_POSTFX);
  const uint64_t uploads = c.streamedVertexBytes + c.streamedIndexBytes +
                           c.textureUploadBytes;
  Com_Printf(
      "GL_STATS frame=%u draws=%d vertices=%llu indices=0 uploads=%llu "
      "entities=%d dlights=%d particles=%d cpu_ms=%.3f cpu_render_ms=%.3f gpu_ms=%.3f "
      "gpu_frame_ms=%.3f gpu_world_ms=%.3f gpu_effects_ms=%.3f "
      "gpu_post_ms=%.3f gpu_frame_valid=%d gpu_valid=%d\n",
      gl_telemetry.frame_number, c.batchesDrawn + c.batchesDrawn2D,
      (unsigned long long)c.trisDrawn * 3u, (unsigned long long)uploads,
      glr.fd.num_entities, glr.fd.num_dlights, glr.fd.num_particles,
      GL_ProfileCpuMilliseconds(GL_CPU_PROFILE_FRAME),
      GL_ProfileCpuMilliseconds(GL_CPU_PROFILE_FRAME),
      gpu_world + gpu_effects + gpu_post, GL_ProfileGpuFrameMilliseconds(),
      gpu_world, gpu_effects, gpu_post, gl_telemetry.gpu_frame_valid,
      gl_telemetry.gpu_available_mask ? 1 : 0);
}

static void GL_Stats_f(void) {
  GL_PrintStats();
}

/*
===============
R_Init
===============
*/
bool GL_R_Init(bool total) {
  Com_DPrintf("GL_Init( %i )\n", total);

  if (!total) {
    GL_PostInit();
    return true;
  }

  Com_Printf("------- R_Init -------\n");
  Com_Printf("Using video driver: %s\n", vid->name);

  // initialize OS-specific parts of OpenGL
  // create the window and set up the context
  if (!vid->init())
    return false;

  // initialize our QGL dynamic bindings
  if (!QGL_Init())
    goto fail;

  // get various limits from OpenGL
  GL_SetupConfig();

  // register our variables
  GL_Register();
  GL_ProfileInit();

  GL_InitArrays();

  GL_InitState();

  GL_InitTables();

  GL_InitDebugDraw();

  GL_Shadow_Init();
  GL_Volumetrics_Init();
  GL_Sky3D_Init();
  GL_PBR_Init();
  if (!gl_shadow_frontend) {
    gl_shadow_frontend = calloc(1, sizeof(*gl_shadow_frontend));
  }
  ShadowFrontend_Init(gl_shadow_frontend);

  GL_PostInit();

  GL_ShowErrors(__func__);

  SCR_RegisterStat("renderer", Draw_Stats_s);
  Cmd_AddCommand("gl_stats", GL_Stats_f);

  Com_Printf("----------------------\n");

  return true;

fail:
  GL_ProfileShutdown();
  memset(&gl_static, 0, sizeof(gl_static));
  memset(&gl_config, 0, sizeof(gl_config));
  QGL_Shutdown();
  vid->shutdown();
  return false;
}

/*
===============
R_Shutdown
===============
*/
void GL_R_Shutdown(bool total) {
  Com_DPrintf("GL_Shutdown( %i )\n", total);

  GL_FreeWorld();
  GL_ShutdownGpuDriven();
  GL_ShutdownGpuLightmaps();
  GL_DeleteQueries();
  GL_UI_ShutdownGeometry();
  GL_DestroyRetroPaletteLut();
  GL_DestroyR18ColorLut();
  gl_color_lut_texnum = 0;
  gl_color_lut_handle = 0;
  gl_color_lut_valid = false;
  GL_Mesh3D_Shutdown();
  GL_EnhancedFX_Shutdown();
  GL_PBR_ReleaseAllResources();
  GL_ShutdownImages();
  MOD_Shutdown();

  if (!total)
    return;

  if (gl_static.sync) {
    qglDeleteSync(gl_static.sync);
    gl_static.sync = 0;
  }

  GL_ProfileShutdown();

  GL_ShutdownDebugDraw();

  if (gl_shadow_frontend) {
    ShadowFrontend_Shutdown(gl_shadow_frontend);
    free(gl_shadow_frontend);
    gl_shadow_frontend = NULL;
  }
  GL_DestroyTemporalHistoryTarget();
  R_TAA_ResetHistory(&gl_taa_state);
  GL_PBR_Shutdown();
  GL_Sky3D_Shutdown();
  GL_Volumetrics_Shutdown();
  GL_Shadow_Shutdown();

  GL_ShutdownState();

  GL_ShutdownArrays();

  // shutdown our QGL subsystem
  QGL_Shutdown();

  // shut down OS specific OpenGL stuff like contexts, etc.
  vid->shutdown();

  GL_Unregister();

  SCR_UnregisterStat("renderer");
  Cmd_RemoveCommand("gl_stats");

  memset(&gl_static, 0, sizeof(gl_static));
  memset(&gl_config, 0, sizeof(gl_config));
}

/*
===============
GL_R_GetGLConfig
===============
*/
r_opengl_config_t GL_R_GetGLConfig(void) {
#define GET_CVAR(name, def, min, max)                                          \
  Cvar_ClampInteger(Cvar_Get(name, def, CVAR_REFRESH), min, max)

  if (!r_multisamples)
    gl_register_multisample_cvars();

  r_opengl_config_t cfg = {
      .colorbits = GET_CVAR("gl_colorbits", "0", 0, 32),
      .depthbits = GET_CVAR("gl_depthbits", "0", 0, 32),
      .stencilbits = GET_CVAR("gl_stencilbits", "8", 0, 8),
      .multisamples = Cvar_ClampInteger(r_multisamples, 0, 32),
      .debug = GET_CVAR("gl_debug", "0", 0, 2),
  };

  if (cfg.colorbits == 0)
    cfg.colorbits = 24;

  if (cfg.depthbits == 0)
    cfg.depthbits = cfg.colorbits > 16 ? 24 : 16;

  if (cfg.depthbits < 24)
    cfg.stencilbits = 0;

  if (cfg.multisamples < 2)
    cfg.multisamples = 0;

  const char *s = Cvar_Get("gl_profile", DEFGLPROFILE, CVAR_REFRESH)->string;

  if (!Q_stricmpn(s, "gl", 2))
    cfg.profile = QGL_PROFILE_CORE;
  else if (!Q_stricmpn(s, "es", 2))
    cfg.profile = QGL_PROFILE_ES;

  if (cfg.profile) {
    int major = 0, minor = 0;

    sscanf(s + 2, "%d.%d", &major, &minor);
    if (major >= 1 && minor >= 0) {
      cfg.major_ver = major;
      cfg.minor_ver = minor;
    } else if (cfg.profile == QGL_PROFILE_CORE) {
      cfg.major_ver = 3;
      cfg.minor_ver = 2;
    } else if (cfg.profile == QGL_PROFILE_ES) {
      cfg.major_ver = 3;
      cfg.minor_ver = 0;
    }
  }

  return cfg;
}

/*
===============
R_BeginRegistration
===============
*/
void GL_R_BeginRegistration(const char *name) {
  R_LoadPerf_BeginMap(name, "opengl");
  IMG_DrainMipStreaming();
  if (gl_portal_lru_init) {
    R_Portals_LruReset(&gl_portal_lru);
  }
  gl_static.registering = true;
  r_registration_sequence++;

  memset(&glr, 0, sizeof(glr));
  glr.viewcluster1 = glr.viewcluster2 = -2;

  ShadowFrontend_Reset(gl_shadow_frontend);
  GL_LoadWorld(name);

  R_ClearDebugLines();
}

/*
===============
R_EndRegistration
===============
*/
void GL_R_EndRegistration(void) {
  IMG_FreeUnused();
  MOD_FreeUnused();
  Scrap_Upload();
  gl_static.registering = false;
  GL_Shader_FlushCacheIfDirty();
  Sys_ReleaseFreeHeapMemory();
  R_LoadPerf_EndMap();
}

/*
===============
R_ModeChanged
===============
*/
void GL_R_ModeChanged(int width, int height, int flags) {
  if (qglFenceSync)
    flags |= QVF_VIDEOSYNC;

  const bool crop_43 = Cvar_VariableInteger("r_crop_43") != 0;
  const aspect_crop_rect_t crop = Aspect_CalcCrop43(width, height, crop_43);
  r_config.phys_width = width;
  r_config.phys_height = height;
  r_config.width = crop.width;
  r_config.height = crop.height;
  r_config.crop_x = crop.x;
  r_config.crop_y = crop.y;
  r_config.flags = flags;

  if (r_overBrightBits) {
    GL_UpdateOverbright();
    GL_RebuildGammaTables();
    gl_lightmap_changed(NULL);
    gl_modulate_entities_changed(NULL);
  }
}

static bool GL_R_GetHardwareInfo(r_hw_info_t *out) {
  if (!out)
    return false;
  memset(out, 0, sizeof(*out));
  if (!gl_config.ver_gl && !gl_config.ver_es)
    return false;

  out->valid = true;
  out->is_vulkan = false;
  out->compute_supported = (gl_config.caps & QGL_CAP_COMPUTE_SHADER) != 0;
  out->dedicated_vram_mib = gl_config.dedicated_vram_mib;
  out->gl_es = gl_config.ver_es != 0;
  if (out->gl_es) {
    out->gl_major = gl_config.ver_es / 100;
    out->gl_minor = gl_config.ver_es % 100;
  } else {
    out->gl_major = gl_config.ver_gl / 100;
    out->gl_minor = gl_config.ver_gl % 100;
  }
  Q_strlcpy(out->vendor, gl_config.vendor, sizeof(out->vendor));
  Q_strlcpy(out->renderer, gl_config.renderer, sizeof(out->renderer));
  out->gpu_class = R_ClassifyGLAdapter(out->vendor, out->renderer);
  return true;
}

static void GL_UpdateHwCaps(void) {
  r_hw_caps_t caps;
  memset(&caps, 0, sizeof(caps));
  GL_R_GetHardwareInfo(&caps.info);
  caps.is_64bit_process = sizeof(void *) >= 8;
  caps.ssbo_supported = (gl_config.caps & QGL_CAP_SHADER_STORAGE) != 0;
  caps.bindless_supported = (gl_config.caps & QGL_CAP_BINDLESS_TEXTURE) != 0;
  caps.mdi_supported = (gl_config.caps & QGL_CAP_MULTI_DRAW_INDIRECT) != 0;
  caps.draw_indirect_count_supported = false;
  caps.dynamic_rendering_supported = false;
  caps.bc_compression_supported =
      (gl_config.caps & (QGL_CAP_COMPRESSED_S3TC | QGL_CAP_COMPRESSED_RGTC)) != 0;
  caps.bptc_supported = (gl_config.caps & QGL_CAP_COMPRESSED_BPTC) != 0;
  caps.vram_budget_mib = gl_config.dedicated_vram_mib;
  caps.max_texture_size = (uint32_t)max(gl_config.max_texture_size, 0);
  caps.max_ubo_bytes = (uint32_t)max(gl_config.max_ubo_bytes, 0);
  caps.max_ssbo_bytes = (uint32_t)max(gl_config.max_ssbo_bytes, 0);

  r_render_tier_t req = gl_render_tier ? R_ParseRenderTier(gl_render_tier->string)
                                       : R_TIER_AUTO;
  R_EvaluateHwCaps(&caps, req);
  gl_config.hw_caps = caps;
  R_SetActiveHwCaps(&caps);
  const int cap_pages = (gl_config.caps & QGL_CAP_SHADER_STORAGE)
      ? (caps.max_shadow_pages ? (int)min(caps.max_shadow_pages, (uint32_t)GL_SHADOW_MAX_PAGES)
                               : GL_SHADOW_MAX_PAGES)
      : GL_SHADOW_MAX_PAGES_UBO;
  gl_shadow_backend_ops.max_pages = Q_clip(cap_pages, 16, GL_SHADOW_MAX_PAGES);
  gl_shadow_backend_ops.max_resolution = caps.max_shadow_resolution
      ? (int)min(caps.max_shadow_resolution, (uint32_t)GL_SHADOW_MAX_RESOLUTION)
      : 1024;
}

static bool GL_R_SupportsDebugLines(void) {
  return true;
}

static bool GL_R_CaptureThumbnailTGA(const char *rel_path, int max_w, int max_h) {
  if (!rel_path || !rel_path[0] || !qglReadPixels || (!gl_config.ver_gl && !gl_config.ver_es)) {
    return false;
  }
  screenshot_t s;
  memset(&s, 0, sizeof(s));
  if (IMG_ReadPixels(&s) < 0 || !s.pixels || s.width <= 0 || s.height <= 0) {
    Z_Free(s.pixels);
    return false;
  }
  bool ok = R_WriteThumbnailTGAFromRGB(rel_path, s.pixels, s.width, s.height,
                                       s.rowbytes, s.bpp, true, max_w, max_h);
  Z_Free(s.pixels);
  return ok;
}

static const refexport_t gl_ref_export = {
  .name                     = "opengl",
  .is_vulkan                = false,
  .Init                     = GL_R_Init,
  .Shutdown                 = GL_R_Shutdown,
  .BeginRegistration        = GL_R_BeginRegistration,
  .PrefetchModels           = GL_R_PrefetchModels,
  .PrefetchImages           = GL_R_PrefetchImages,
  .RegisterModel            = GL_R_RegisterModel,
  .RegisterImage            = GL_R_RegisterImage,
  .RegisterRawImage         = GL_R_RegisterRawImage,
  .UnregisterImage          = GL_R_UnregisterImage,
  .SetSky                   = GL_R_SetSky,
  .EndRegistration          = GL_R_EndRegistration,
  .RenderFrame              = GL_R_RenderFrame,
  .LightPoint               = GL_R_LightPoint,
  .SetClipRect              = GL_R_SetClipRect,
  .ClampScale               = GL_R_ClampScale,
  .SetScale                 = GL_R_SetScale,
  .DrawChar                 = GL_R_DrawChar,
  .DrawStretchChar          = GL_R_DrawStretchChar,
  .DrawStringStretch        = GL_R_DrawStringStretch,
  .DrawKFontChar            = GL_R_DrawKFontChar,
  .GetPicSize               = GL_R_GetPicSize,
  .DrawPic                  = GL_R_DrawPic,
  .DrawStretchPic           = GL_R_DrawStretchPic,
  .DrawStretchSubPic        = GL_R_DrawStretchSubPic,
  .DrawStretchRotatePic     = GL_R_DrawStretchRotatePic,
  .DrawKeepAspectPic        = GL_R_DrawKeepAspectPic,
  .DrawStretchRaw           = GL_R_DrawStretchRaw,
  .UpdateRawPic             = GL_R_UpdateRawPic,
  .UpdateImageRGBA          = GL_R_UpdateImageRGBA,
  .UpdateImageRGBASubRect   = GL_R_UpdateImageRGBASubRect,
  .TileClear                = GL_R_TileClear,
  .DrawFill8                = GL_R_DrawFill8,
  .DrawFill32               = GL_R_DrawFill32,
  .UI_CompileGeometry       = GL_R_UI_CompileGeometry,
  .UI_RenderGeometry        = GL_R_UI_RenderGeometry,
  .UI_ReleaseGeometry       = GL_R_UI_ReleaseGeometry,
  .UI_DrawGeometry          = GL_R_UI_DrawGeometry,
  .UI_DrawRoundedRectSDF    = GL_R_UI_DrawRoundedRectSDF,
  .UI_PushLayer             = GL_R_UI_PushLayer,
  .UI_CompositeLayer        = GL_R_UI_CompositeLayer,
  .UI_PopLayer              = GL_R_UI_PopLayer,
  .DrawMenuBlur             = GL_R_DrawMenuBlur,
  .Mesh3D_BeginView         = GL_R_Mesh3D_BeginView,
  .Mesh3D_Compile           = GL_R_Mesh3D_Compile,
  .Mesh3D_DrawCompiled      = GL_R_Mesh3D_DrawCompiled,
  .Mesh3D_Release           = GL_R_Mesh3D_Release,
  .Mesh3D_DrawImmediate     = GL_R_Mesh3D_DrawImmediate,
  .Mesh3D_EndView           = GL_R_Mesh3D_EndView,
  .BeginFrame               = GL_R_BeginFrame,
  .EndFrame                 = GL_R_EndFrame,
  .ModeChanged              = GL_R_ModeChanged,
  .VideoSync                = GL_R_VideoSync,
  .ExpireDebugObjects       = GL_R_ExpireDebugObjects,
  .SupportsPerPixelLighting = GL_R_SupportsPerPixelLighting,
  .SupportsDebugLines       = GL_R_SupportsDebugLines,
  .GetGLConfig              = GL_R_GetGLConfig,
  .GetHardwareInfo          = GL_R_GetHardwareInfo,
  .AddDebugText             = GL_R_AddDebugText,
  .CaptureThumbnailTGA      = GL_R_CaptureThumbnailTGA,
};

const refexport_t *GL_GetRefAPI(void) {
  return &gl_ref_export;
}
