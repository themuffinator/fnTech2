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

/*
 * REND-10: Unified legacy + PBR material registry, companion discovery & ORM
 * packing, bounded heuristic stock PBR synthesis, job-parallelized tangent
 * frame generation, clean-room energy-compensated Cook-Torrance GGX math,
 * split-sum IBL BRDF LUT / skybox prefiltering, and auto-synthesized
 * box-parallax reflection probes.
 */

#pragma once

#include "shared/shared.h"
#include "common/bsp.h"
#include "common/kmq2_script.h"
#include "refresh/refresh.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define R_MATERIAL_MAX_ENTRIES  4096u
#define R_PBR_BRDF_LUT_SIZE     128
#define R_PBR_IBL_ENV_WIDTH     128
#define R_PBR_IBL_ENV_HEIGHT    64
#define R_PBR_IBL_MIP_COUNT     5
#define R_PBR_MAX_PROBES        32u
#define R_PBR_MAX_EXT_MATS      256u

typedef enum {
    R_PBR_MODE_OFF       = 0, /* Pure legacy shading, 0 companion probes, 0 extra VRAM */
    R_PBR_MODE_AUTHORED  = 1, /* Authored PBR packs / .mat / extended .script only */
    R_PBR_MODE_HEURISTIC = 2, /* Authored PBR + bounded heuristic stock synthesis */
} r_pbr_mode_t;

typedef enum {
    R_MAT_SRC_LEGACY    = 0,
    R_MAT_SRC_COMPANION = 1,
    R_MAT_SRC_MAT_FILE  = 2,
    R_MAT_SRC_SCRIPT    = 3,
    R_MAT_SRC_HEURISTIC = 4,
} r_mat_source_t;

typedef enum {
    R_MAT_CLASS_DEFAULT  = 0,
    R_MAT_CLASS_CONCRETE = 1,
    R_MAT_CLASS_METAL    = 2,
    R_MAT_CLASS_TECH     = 3,
    R_MAT_CLASS_WOOD     = 4,
    R_MAT_CLASS_GLASS    = 5,
    R_MAT_CLASS_LIQUID   = 6,
    R_MAT_CLASS_SLICK    = 7,
    R_MAT_CLASS_DIRT     = 8,
    R_MAT_CLASS_SNOW     = 9,
    R_MAT_CLASS_FLESH    = 10,
    R_MAT_CLASS_EMISSIVE = 11,
} r_mat_heuristic_class_t;

enum {
    R_MAT_FLAG_HAS_NORMAL      = BIT(0),
    R_MAT_FLAG_HAS_ORM         = BIT(1),
    R_MAT_FLAG_HAS_HEIGHT      = BIT(2),
    R_MAT_FLAG_HAS_GLOW        = BIT(3),
    R_MAT_FLAG_AUTHORED_PBR    = BIT(4),
    R_MAT_FLAG_SYNTH_PBR       = BIT(5),
    R_MAT_FLAG_DX_NORMAL_Y     = BIT(6),
    R_MAT_FLAG_TWO_SIDED       = BIT(7),
    R_MAT_FLAG_ALPHA_TEST      = BIT(8),
    R_MAT_FLAG_EMISSIVE_LINEAR = BIT(9),
};

typedef enum {
    R_ORM_LAYOUT_NONE = 0,
    R_ORM_LAYOUT_ORM  = 1, /* R=AO, G=Roughness, B=Metallic */
    R_ORM_LAYOUT_RMO  = 2, /* R=Roughness, G=Metallic, B=AO */
    R_ORM_LAYOUT_MRAO = 3, /* R=Metallic, G=Roughness, B=AO */
} r_orm_layout_t;

typedef struct {
    bool  has_override;
    bool  has_roughness;
    bool  has_metallic;
    bool  has_normal_scale;
    bool  has_ao;
    bool  has_emissive_scale;
    bool  has_parallax_scale;
    bool  has_ior;
    bool  has_alpha_cutoff;
    bool  has_subsurface_strength;
    bool  has_subsurface_color;
    bool  has_clearcoat_strength;
    bool  has_clearcoat_roughness;
    bool  has_wetness_scale;
    bool  two_sided;
    bool  dx_normal_y;
    bool  portal;
    char  camera_target[64];
    float roughness;
    float metallic;
    float normal_scale;
    float ao_strength;
    float emissive_scale;
    float parallax_scale;
    float ior;
    float alpha_cutoff;
    float subsurface_strength;
    vec3_t subsurface_color;
    float clearcoat_strength;
    float clearcoat_roughness;
    float wetness_scale;
    char  albedo_path[MAX_QPATH];
    char  normal_path[MAX_QPATH];
    char  height_path[MAX_QPATH];
    char  orm_path[MAX_QPATH];
    char  roughness_path[MAX_QPATH];
    char  metallic_path[MAX_QPATH];
    char  ao_path[MAX_QPATH];
    char  glow_path[MAX_QPATH];
} r_mat_override_t;

typedef struct {
    char           normal_path[MAX_QPATH];
    bool           normal_is_bump;
    bool           normal_has_height;
    bool           normal_dx_y;
    char           height_path[MAX_QPATH];
    char           orm_path[MAX_QPATH];
    r_orm_layout_t orm_layout;
    char           ao_path[MAX_QPATH];
    char           roughness_path[MAX_QPATH];
    char           metallic_path[MAX_QPATH];
    char           spec_path[MAX_QPATH];
    char           gloss_path[MAX_QPATH];
    char           glow_path[MAX_QPATH];
    bool           any_pbr_found;
} r_mat_companion_paths_t;

typedef struct {
    bool                    in_use;
    char                    name[MAX_QPATH];
    imagetype_t             type;
    surfflags_t             surf_flags;
    int                     step_id;
    uint32_t                flags;
    r_mat_source_t          source;
    r_mat_heuristic_class_t heuristic_class;

    qhandle_t               base_handle;
    qhandle_t               glow_handle;
    qhandle_t               normal_handle;
    qhandle_t               orm_handle;

    float                   roughness;
    float                   metallic;
    float                   ao_strength;
    float                   normal_scale;
    float                   emissive_scale;
    float                   parallax_scale;
    float                   ior;
    float                   alpha_cutoff;
    float                   subsurface_strength;
    vec3_t                  subsurface_color;
    float                   clearcoat_strength;
    float                   clearcoat_roughness;
    float                   wetness_scale;
    bool                    portal;
    char                    camera_target[64];
    char                    authored_normal_path[MAX_QPATH];
    char                    authored_mr_path[MAX_QPATH];

    uint32_t                pbr_vram_bytes;
} r_material_t;

typedef struct {
    int   pbr_mode;        /* 0=off, 1=authored, 2=authored+heuristic */
    int   parallax_mode;   /* 0=off, 1=fast, 2=quality+self-shadow */
    float parallax_scale;  /* 0..0.1 */
    float normal_scale;    /* 0..2 */
    float ibl_strength;    /* 0..2 */
    bool  spec_aa;         /* Toksvig / geometric specular AA */
    bool  probes_enabled;  /* local box-parallax reflection probes */
    bool  deluxemap;       /* BSPX DELUXEMAP/LIGHTINGDIR */
    int   debug_mode;      /* 0=off, 1=albedo, 2=normal, 3=rough, 4=metal, 5=ao, 6=ibl */
    /* REND-16 extended PBR surface shading */
    bool  sss_enabled;       /* r_pbr_sss 0|1 */
    bool  clearcoat_enabled; /* r_pbr_clearcoat 0|1 */
    int   wetness_mode;      /* r_weather_wetness 0=off, 1=auto(rain/map), 2=force outdoors */
    float wetness_effective; /* effective outdoor wetness [0..1] */
} r_pbr_frame_params_t;

/* Compact GPU-uploadable extended material table entry (std430, 48 B) */
typedef struct {
    float p0[4]; /* x = f0_dielectric, y = sss_strength, z = clearcoat_strength, w = clearcoat_roughness */
    float p1[4]; /* xyz = sss_color, w = wetness_scale */
    float p2[4]; /* x = mask4 (bit0=norm,1=orm,2=height,3=mat_pbr), y = parallax_scale, z/w = pad */
} r_pbr_ext_mat_gpu_t;

typedef struct {
    uint32_t            count;
    uint32_t            generation;
    r_pbr_ext_mat_gpu_t entries[R_PBR_MAX_EXT_MATS];
} r_pbr_ext_mat_table_t;

/* Compact GPU-uploadable box-parallax reflection & irradiance probe (std140/std430). */
typedef struct {
    float mins_weight[4];    /* xyz = box mins, w = valid/weight */
    float maxs_pad[4];       /* xyz = box maxs, w = falloff margin */
    float center_radius[4];  /* xyz = probe center, w = radius */
    float faces[6][4];       /* +X, -X, +Y, -Y, +Z, -Z linear HDR ambient-cube RGB + a */
} r_pbr_probe_gpu_t;

typedef struct {
    uint32_t          count;
    uint32_t          generation;
    bool              has_deluxemap;
    float             build_ms;
    r_pbr_probe_gpu_t probes[R_PBR_MAX_PROBES];
} r_pbr_probe_set_t;

typedef struct {
    uint32_t total_materials;
    uint32_t authored_pbr_count;
    uint32_t heuristic_pbr_count;
    uint32_t normal_map_count;
    uint32_t orm_map_count;
    uint32_t height_map_count;
    uint32_t glow_map_count;
    uint64_t pbr_vram_bytes;
    uint32_t probe_count;
    bool     has_deluxemap;
    bool     has_skybox_ibl;
} r_material_stats_t;

/* --- Lifecycle & Cvars --- */
void R_Material_RegisterCvars(void);
void R_Material_Init(void);
void R_Material_Shutdown(void);
void R_Material_ResetForMap(void);

int  R_Material_GetMode(void);
void R_Material_GetFrameParams(r_pbr_frame_params_t *out);
bool R_Material_IsActive(void);
bool R_Material_UseDeluxemap(void);
int  R_Material_MaxSynthDim(void);

/* --- Unified Registry --- */
r_material_t *R_Material_Register(const char *name, imagetype_t type,
                                  surfflags_t surf_flags, int step_id,
                                  qhandle_t base_handle);
r_material_t *R_Material_FindByHandle(qhandle_t base_handle);
r_material_t *R_Material_FindByName(const char *name, imagetype_t type);
void          R_Material_UnregisterHandle(qhandle_t base_handle);
void          R_Material_SetSurfaceContext(qhandle_t base_handle,
                                           surfflags_t surf_flags, int step_id);
void          R_Material_ApplyScript(r_material_t *mat,
                                     const kmq2_skin_script_t *script);
void          R_Material_ApplyOverride(r_material_t *mat,
                                       const r_mat_override_t *ovr,
                                       r_mat_source_t src);

/* --- .mat Parsing & Zero-Config Companion Discovery --- */
bool R_Material_ParseMatBuffer(const char *text, r_mat_override_t *out);
bool R_Material_LoadMatFile(const char *base_name, r_mat_override_t *out);
bool R_Material_DiscoverCompanions(const char *base_name, imagetype_t type,
                                   const r_mat_override_t *ovr,
                                   r_mat_companion_paths_t *out);

/* --- Companion Image Processing & Bounded Heuristic Synthesis --- */
bool R_Material_BuildNormalHeightRgba(const byte *normal_rgba, int nw, int nh,
                                      bool is_bump, bool dx_normal_y,
                                      const byte *height_rgba, int hw, int hh,
                                      int *out_w, int *out_h,
                                      byte **out_rgba, bool *out_has_height);

bool R_Material_PackOrmRgba(const byte *orm_rgba, int ow, int oh, r_orm_layout_t layout,
                            const byte *ao_rgba, int aw, int ah,
                            const byte *rough_rgba, int rw, int rh,
                            const byte *metal_rgba, int mw, int mh,
                            const byte *spec_rgba, int sw, int sh,
                            const byte *gloss_rgba, int gw, int gh,
                            int *out_w, int *out_h, byte **out_rgba);

r_mat_heuristic_class_t R_Material_ClassifyHeuristic(const char *tex_name,
                                                     surfflags_t surf_flags,
                                                     int step_id,
                                                     float *out_base_rough,
                                                     float *out_base_metal,
                                                     float *out_normal_strength);

bool R_Material_SynthesizeHeuristicRgba(const char *tex_name,
                                        surfflags_t surf_flags, int step_id,
                                        const byte *diffuse_rgba, int w, int h,
                                        int max_dim,
                                        int *out_w, int *out_h,
                                        byte **out_normal_rgba,
                                        byte **out_orm_rgba,
                                        r_mat_heuristic_class_t *out_class);

/* --- Clean-Room Energy-Compensated Cook-Torrance GGX Math --- */
float R_PBR_SrgbToLinear(float c);
float R_PBR_LegacyLightToLinearIrradiance(float srgb_light);
float R_PBR_IorToF0(float ior);
float R_PBR_GGX_NDF(float NdotH, float alpha);
float R_PBR_SmithGGX_Vis(float NdotV, float NdotL, float alpha);
void  R_PBR_SchlickFresnel(float VdotH, const vec3_t F0, vec3_t out_F);
void  R_PBR_MultiScatterComp(const vec3_t F0, float Ess, vec3_t out_comp);
float R_PBR_ToksvigRoughness(float roughness, float avg_normal_len);
void  R_PBR_MultiBounceAO(float ao, const vec3_t albedo, vec3_t out_ao);
float R_PBR_SpecularAO(float NdotV, float ao, float roughness);
float R_PBR_HorizonOcclusion(const vec3_t R, const vec3_t N_geom);
void  R_PBR_EvalDirectBRDF(const vec3_t N, const vec3_t V, const vec3_t L,
                           const vec3_t albedo, float roughness, float metallic,
                           float ior, float Ess, vec3_t out_brdf);

/* REND-16 extended PBR: SSS, energy-conserving clearcoat, outdoor weather wetness */
void R_Material_HeuristicExtendedParams(const char *tex_name,
                                        surfflags_t surf_flags,
                                        int step_id,
                                        r_mat_heuristic_class_t cls,
                                        float *out_sss_strength,
                                        vec3_t out_sss_color,
                                        float *out_cc_strength,
                                        float *out_cc_roughness,
                                        float *out_wetness_scale);
uint8_t R_Material_AllocExtSlot(const r_pbr_ext_mat_gpu_t *entry);
void    R_Material_ResetExtTable(void);
const r_pbr_ext_mat_table_t *R_Material_GetExtTable(void);
void    R_Material_CopyExtTable(r_pbr_ext_mat_table_t *out);
bool    R_Material_CopyExtTableIfChanged(uint32_t last_gen, bool force,
                                         r_pbr_ext_mat_table_t *out);
void    R_Material_NotifyRainActivity(float intensity);
void    R_Material_SetMapWeatherWetness(float wetness);
void    R_Material_TickWeather(float dt_sec);
float   R_PBR_ComputeWetnessMask(float sky_exposure, float weather_wetness,
                                 float mat_wetness_scale);
void    R_PBR_EvalExtendedBRDF(const vec3_t N, const vec3_t V, const vec3_t L,
                               const vec3_t albedo, float roughness, float metallic,
                               float ior, float Ess,
                               float sss_strength, const vec3_t sss_color,
                               float cc_strength, float cc_roughness, float Ess_cc,
                               vec3_t out_brdf);

/* --- Job-Parallelized Tangent-Space Generation --- */
void     R_Tangent_ComputeBspVertex(const vec3_t normal,
                                    const vec3_t s_axis,
                                    const vec3_t t_axis,
                                    vec4_t out_tangent);
void     R_Tangent_ComputeMesh(const float *positions, size_t pos_stride_floats,
                               const float *normals, size_t norm_stride_floats,
                               const float *uvs, size_t uv_stride_floats,
                               uint32_t num_verts,
                               const uint32_t *indices, uint32_t num_indices,
                               vec4_t *out_tangents);
uint32_t R_Tangent_PackSnorm10_10_10_2(const vec4_t t);
void     R_Tangent_UnpackSnorm10_10_10_2(uint32_t packed, vec4_t out);

/* --- Split-Sum IBL & Auto-Synthesized Box-Parallax Reflection Probes --- */
void R_IBL_GenerateBrdfLut(int size, float *out_rgba32f);
void R_IBL_SampleBrdfLutCpu(const float *lut_rgba32f, int size,
                            float NdotV, float roughness,
                            float *out_scale, float *out_bias, float *out_ess);
void R_IBL_GenerateEnvFromSkybox(const byte *const faces_rgba[6],
                                 const int face_w[6], const int face_h[6],
                                 int env_w, int env_h, int mip_count,
                                 float *out_mips_rgba32f,
                                 vec3_t out_sh_irradiance[9]);
size_t R_IBL_CalcEnvMipFloats(int env_w, int env_h, int mip_count);

void R_Probes_BuildFromBsp(const bsp_t *bsp, r_pbr_probe_set_t *out);
void R_Probes_BoxParallaxDir(const vec3_t world_pos, const vec3_t refl_dir,
                             const vec3_t box_mins, const vec3_t box_maxs,
                             const vec3_t probe_center, vec3_t out_dir);
void R_Probes_EvalCpu(const r_pbr_probe_set_t *set,
                      const vec3_t world_pos, const vec3_t refl_dir,
                      vec3_t out_color, float *out_weight);

const r_pbr_probe_set_t *R_Material_GetProbes(void);
void                     R_Material_BuildProbesForBsp(const bsp_t *bsp);
void                     R_Material_SetSkyIblValid(bool valid);

/* --- Diagnostics & Telemetry --- */
void R_Material_GetStats(r_material_stats_t *out);
void R_Material_PrintInfo(void);
size_t R_Material_FormatTelemetryJson(char *buf, size_t buf_size);

#ifdef __cplusplus
}
#endif
