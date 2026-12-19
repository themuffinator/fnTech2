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
 * SlopStudio slopmap2 external relight (.relight / RLIT v1.0) container
 * parser, cryptographic & geometry verifier, and runtime override loader.
 *
 * Clean-room GPL-2.0-or-later implementation supporting all RLIT v1.0
 * container rules, forward compatibility, RFC 1950 zlib lump decompression,
 * and every slopmap2 binary and JSON lump across Quake, Quake Rerelease,
 * Hexen II, and Quake II / QBSP families.
 */

#pragma once

#include "shared/shared.h"
#include "common/bsp.h"

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * RLIT v1.0 binary container constants
 * ========================================================================= */

#define RLIT_MAGIC_0                    'R'
#define RLIT_MAGIC_1                    'L'
#define RLIT_MAGIC_2                    'I'
#define RLIT_MAGIC_3                    'T'
#define RLIT_MAGIC_U32                  MakeLittleLong('R', 'L', 'I', 'T')

#define RLIT_VERSION_MAJOR              1u
#define RLIT_VERSION_MINOR              0u
#define RLIT_READER_MAJOR               1u
#define RLIT_READER_MINOR               0u

#define RLIT_HEADER_MIN_SIZE            192u
#define RLIT_LUMP_ENTRY_MIN_SIZE        72u
#define RLIT_LUMP_NAME_SIZE             32u
#define RLIT_CREATOR_SIZE               16u
#define RLIT_MAX_UNCOMPRESSED_LUMP      (512ull * 1024ull * 1024ull)
#define RLIT_MAX_LUMPS                  256u

/* slopmap2 HDR E5BGR9 encodes linear color / 128.0f (where 128 = 1.0 lighting).
 * fnTech2 RGBA16F lightmap atlases use 1.0 = SDR byte 255 (scaled by gl_modulate). */
#define RLIT_HDR_ONE                    128.0f
#define RLIT_HDR_TO_ATLAS_SCALE         (128.0f / 255.0f)

/* Header advisory flags (uint64_t, bits 0..18; unknown bits ignored) */
#define RLIT_FLAG_HAS_LIGHTMAPS             (1ull << 0)
#define RLIT_FLAG_HAS_HDR_LIGHTMAPS         (1ull << 1)
#define RLIT_FLAG_HAS_DELUXEMAPS            (1ull << 2)
#define RLIT_FLAG_HAS_LIGHTGRID             (1ull << 3)
#define RLIT_FLAG_HAS_DECOUPLED_LM          (1ull << 4)
#define RLIT_FLAG_HAS_VERTEX_LIGHT          (1ull << 5)
#define RLIT_FLAG_HAS_NORMALS               (1ull << 6)
#define RLIT_FLAG_PRESERVED_STYLES          (1ull << 7)
#define RLIT_FLAG_HAS_ENTITY_LIGHTING       (1ull << 8)
#define RLIT_FLAG_HAS_LIGHTSTYLES           (1ull << 9)
#define RLIT_FLAG_HAS_HDR_LIGHTGRID         (1ull << 10)
#define RLIT_FLAG_HAS_ENTITY_ONLY_LIGHTS    (1ull << 11)
#define RLIT_FLAG_HAS_COLOR_PIPELINE        (1ull << 12)
#define RLIT_FLAG_HAS_ATMOSPHERE            (1ull << 13)
#define RLIT_FLAG_HAS_SURFACE_MATERIALS     (1ull << 14)
#define RLIT_FLAG_HAS_INDIRECT_LIGHTMAPS    (1ull << 15)
#define RLIT_FLAG_HAS_REFLECTION_PROBES     (1ull << 16)
#define RLIT_FLAG_HAS_METADATA              (1ull << 17)
#define RLIT_FLAG_HAS_COMPRESSED_LUMPS      (1ull << 18)

/* Header mandatory required_features (uint64_t; unknown bits rejected) */
#define RLIT_REQ_ZLIB_COMPRESSION           (1ull << 0)
#define RLIT_REQ_KNOWN_MASK                 (RLIT_REQ_ZLIB_COMPRESSION)

/* Per-lump flags (uint32_t) */
#define RLIT_LUMP_CODEC_MASK                0x000000FFu
#define RLIT_CODEC_NONE                     0u
#define RLIT_CODEC_ZLIB                     1u

#define RLIT_LUMP_CRITICAL_MASK             0x0000FF00u
#define RLIT_LUMP_FLAG_REQUIRED             (1u << 8)
#define RLIT_LUMP_CRITICAL_KNOWN_MASK       (RLIT_LUMP_FLAG_REQUIRED)
#define RLIT_LUMP_ADVISORY_MASK             0xFFFF0000u

typedef enum {
    RLIT_BSP_UNKNOWN     = 0,
    RLIT_BSP_Q1_BSP29    = 1,
    RLIT_BSP_Q1_BSP2     = 2,
    RLIT_BSP_Q1_BSP2RMQ  = 3,
    RLIT_BSP_H2_BSP29    = 4,
    RLIT_BSP_H2_BSP2     = 5,
    RLIT_BSP_H2_BSP2RMQ  = 6,
    RLIT_BSP_HL_BSP30    = 7,
    RLIT_BSP_Q2_IBSP38   = 8,
    RLIT_BSP_Q2_QBISM38  = 9
} rlit_bsp_family_t;

typedef enum {
    RLIT_VERIFY_STRICT   = 0, /* Exact BSP SHA-256 + MD4 + size + geometry hash */
    RLIT_VERIFY_GEOM     = 1  /* Geometry SHA-256 + family + counts */
} rlit_verify_mode_t;

/* =========================================================================
 * Low-level parsed container & BSP identity structures
 * ========================================================================= */

typedef struct {
    uint16_t            version_major;
    uint16_t            version_minor;
    uint16_t            min_reader_major;
    uint16_t            min_reader_minor;
    uint32_t            header_size;
    uint32_t            lump_entry_size;
    uint32_t            num_lumps;
    uint64_t            lump_table_offset;
    uint64_t            total_file_size;
    uint64_t            flags;
    uint64_t            required_features;
    uint32_t            bsp_ident;
    int32_t             bsp_version;
    rlit_bsp_family_t   bsp_family;
    uint32_t            bsp_md4_checksum;
    uint64_t            bsp_file_size;
    uint32_t            face_count;
    uint32_t            vertex_count;
    uint32_t            model_count;
    uint32_t            header_crc32;
    uint8_t             bsp_sha256[32];
    uint8_t             geom_sha256[32];
    char                creator[RLIT_CREATOR_SIZE + 1];
} rlit_header_t;

typedef struct {
    char        name[RLIT_LUMP_NAME_SIZE];
    uint64_t    offset;
    uint64_t    stored_length;
    uint64_t    uncompressed_length;
    uint32_t    flags;
    uint32_t    payload_crc32;
    uint16_t    lump_version;
    uint16_t    min_lump_version;
    bool        skipped;        /* unknown optional lump skipped for forward compat */
    byte        *data;          /* uncompressed bytes (NULL if skipped or length 0) */
    size_t      data_len;
} rlit_lump_t;

typedef struct {
    rlit_header_t   header;
    uint32_t        num_lumps;
    rlit_lump_t     *lumps;
} rlit_parsed_file_t;

typedef struct {
    rlit_bsp_family_t   family;
    uint32_t            ident;
    int32_t             version;
    uint32_t            md4_checksum;
    uint64_t            file_size;
    uint32_t            face_count;
    uint32_t            vertex_count;
    uint32_t            model_count;
    uint8_t             bsp_sha256[32];
    uint8_t             geom_sha256[32];
} rlit_bsp_info_t;

/* =========================================================================
 * Runtime parsed RLIT data attached to bsp_t
 * ========================================================================= */

typedef enum {
    RLIT_LG_NONE        = 0,
    RLIT_LG_OCTREE_LDR  = 1,
    RLIT_LG_OCTREE_HDR  = 2,
    RLIT_LG_CUBE_LDR    = 3,
    RLIT_LG_CUBE_HDR    = 4
} rlit_lg_type_t;

typedef struct {
    uint8_t     style;
    float       rgb[3];         /* omnidirectional (0..255+ scale) */
    float       cube[6][3];     /* 6-axis +X,-X,+Y,-Y,+Z,-Z (0..255+ scale) */
} rlit_lg_sample_t;

typedef struct {
    uint8_t     stylecount;     /* 0xFF = occluded, 0..4 = valid styles */
    uint32_t    first_sample;
} rlit_lg_cell_t;

typedef struct {
    uint32_t        mins[3];
    uint32_t        size[3];
    uint32_t        first_cell;
    uint32_t        num_cells;
} rlit_lg_leaf_t;

typedef struct {
    vec3_t              step;
    vec3_t              inv_step;
    vec3_t              mins;
    uint32_t            size[3];
    uint32_t            rootnode;
    uint32_t            numnodes;
    uint32_t            numleafs;
    uint32_t            numcells;
    uint32_t            numsamples;
    uint32_t            max_styles;
    uint32_t            *node_points;   /* 3 * numnodes */
    uint32_t            *node_children; /* 8 * numnodes */
    rlit_lg_leaf_t      *leafs;
    rlit_lg_cell_t      *cells;
    rlit_lg_sample_t    *samples;
} rlit_lg_subgrid_t;

typedef struct {
    rlit_lg_type_t      type;
    bool                is_hdr;
    bool                is_directional;
    uint32_t            num_subgrids;
    rlit_lg_subgrid_t   *subgrids;
} rlit_lightgrid_t;

typedef struct {
    uint32_t    luxel_offset;   /* UINT32_MAX if unlit */
    uint32_t    first_style;    /* index into bsp_relight_t::face_styles */
    uint16_t    num_styles;     /* arbitrary count (>4 supported via LMSTYLE/LMSTYLE16) */
    uint8_t     lmshift;        /* 0xFF if not overridden */
    uint8_t     pad;
} rlit_face_info_t;

typedef enum {
    RLIT_LIGHT_POINT   = 0,
    RLIT_LIGHT_SPOT    = 1,
    RLIT_LIGHT_SUN     = 2,
    RLIT_LIGHT_AREA    = 3,
    RLIT_LIGHT_SURFACE = 4
} rlit_light_kind_t;

typedef enum {
    RLIT_BAKE_BAKED      = 0,
    RLIT_BAKE_STATIONARY = 1,
    RLIT_BAKE_REALTIME   = 2
} rlit_bake_mode_t;

typedef struct {
    rlit_light_kind_t   kind;
    rlit_bake_mode_t    bake_mode;
    vec3_t              origin;
    vec3_t              color;          /* normalized linear RGB */
    float               intensity;
    float               radius;
    int                 style;
    vec3_t              direction;
    bool                has_direction;
    float               cone_inner_deg;
    float               cone_outer_deg;
    float               volumetric_intensity;
    char                cookie[MAX_QPATH];
    bool                negative;
    qhandle_t           cookie_handle;      /* runtime cached R_RegisterImage handle */
    uint32_t            cookie_reg_epoch;   /* cls.ref_registration_epoch when cached */
} rlit_light_def_t;

typedef struct {
    int         model_index;
    float       minlight;
    vec3_t      minlight_color;
    bool        has_minlight;
    bool        has_minlight_color;
    bool        cast_shadows;
    bool        has_cast_shadows;
    bool        receive_shadows;
    bool        has_receive_shadows;
    bool        lightignore;
} rlit_model_override_t;

typedef struct {
    int         style;
    char        kind[32];
    char        targetname[64];
    bool        start_off;
    char        pattern[128];
    bool        has_pattern;
    bool        used_by_surfaces;
    bool        used_by_lightgrid;
} rlit_lightstyle_entry_t;

typedef struct {
    bool        present;
    bool        is_srgb;
    float       lightmap_gamma;
    float       overbright_scale;
    float       exposure;               /* EV stops */
    float       compensation;
    float       whitepoint;
    char        sdr_tonemap[32];        /* "clamp", "aces", "agx", "pbr_neutral", "reinhard" */
    float       lightgrid_scale;
    float       lightgrid_ambient_scale;
    char        hdr_encoding[32];
} rlit_color_pipeline_t;

typedef struct {
    bool        present;
    vec3_t      color;
    float       density;
} rlit_liquid_fog_t;

typedef struct {
    bool                present;

    bool                has_sky;
    char                skybox[MAX_QPATH];
    vec3_t              rotation_axis;
    bool                has_rotation_axis;
    float               rotation_speed;
    bool                has_rotation_speed;
    vec3_t              sky_tint;
    bool                has_sky_tint;
    vec3_t              sun_direction;
    vec3_t              sun_color;
    float               sun_intensity;
    bool                has_sun;

    bool                has_fog;
    bool                fog_enabled;
    vec3_t              fog_color;
    float               fog_density;
    float               fog_sky_factor;
    bool                has_fog_sky_factor;

    bool                has_height_fog;
    bool                height_fog_enabled;
    vec3_t              hf_start_color;
    float               hf_start_dist;
    vec3_t              hf_end_color;
    float               hf_end_dist;
    float               hf_density;
    float               hf_falloff;

    rlit_liquid_fog_t   water_fog;
    rlit_liquid_fog_t   slime_fog;
    rlit_liquid_fog_t   lava_fog;

    bool                has_post_process;
    float               bloom_threshold;
    bool                has_bloom_threshold;
    float               bloom_intensity;
    bool                has_bloom_intensity;
} rlit_atmosphere_t;

typedef struct {
    char        name[MAX_QPATH];
    float       emissive_intensity;
    float       emissive_scale;
    vec3_t      emissive_color;
    bool        has_emissive;
    float       bounce_scale;
    vec3_t      bounce_color;
    bool        has_bounce;
    float       roughness;
    bool        has_roughness;
} rlit_surface_mat_t;

typedef struct {
    int         model_index;
    bool        dynamic_lightgrid;
    bool        has_dynamic_lightgrid;
    bool        cast_shadows;
    bool        has_cast_shadows;
} rlit_mover_override_t;

typedef struct {
    char        name[64];
    vec3_t      origin;
    float       radius;
    bool        parallax_correct;
    int         priority;
    char        cubemap[MAX_QPATH];
    vec3_t      irradiance_rgb;
    bool        has_irradiance;
} rlit_reflection_probe_t;

typedef struct {
    bool        present;
    char        title[128];
    char        variant[64];
    char        author[128];
    char        description[256];
    char        license[64];
} rlit_metadata_t;

typedef struct bsp_relight_s {
    char                    source_path[MAX_QPATH];
    uint16_t                version_major;
    uint16_t                version_minor;
    uint64_t                flags;
    rlit_bsp_family_t       bsp_family;
    char                    creator[RLIT_CREATOR_SIZE + 1];
    uint8_t                 bsp_sha256[32];
    uint8_t                 geom_sha256[32];
    rlit_verify_mode_t      verify_mode;
    bool                    geom_only_match;
    char                    loaded_lumps[512];

    /* Surface lighting buffers (owned via Z_Malloc) */
    bool                    has_surface_lightmaps;
    bool                    has_indirect_lightmaps;
    bool                    has_deluxemap;
    bool                    has_decoupled_lm;
    bool                    has_lmshift;
    bool                    has_facenormals;
    bool                    any_face_exceeds_4_styles;

    byte                    *direct_rgb;
    size_t                  direct_rgb_bytes;
    uint32_t                *direct_hdr;
    size_t                  direct_hdr_luxels;

    byte                    *indirect_rgb;
    size_t                  indirect_rgb_bytes;
    uint32_t                *indirect_hdr;
    size_t                  indirect_hdr_luxels;

    byte                    *deluxemap;         /* 3 bytes/luxel tangent-space (S,T,N) */
    size_t                  deluxemap_bytes;

    int                     num_faces;
    rlit_face_info_t        *face_info;
    uint16_t                *face_styles;
    uint32_t                total_face_styles;

    /* Full FACENORMALS tangent/bitangent indices (indexes into bsp->normals.normals) */
    size_t                  num_normal_indices;
    uint32_t                *tangent_indices;
    uint32_t                *bitangent_indices;

    /* Unified 4-format lightgrid */
    rlit_lightgrid_t        lightgrid;

    /* LIGHTSTYLES JSON */
    bool                    has_lightstyles;
    bool                    preserved_bsp_styles;
    uint32_t                num_lightstyles;
    rlit_lightstyle_entry_t *lightstyles;

    /* ENTITY_LIGHTS JSON */
    bool                    has_entity_lights;
    bool                    has_world_ambient;
    vec3_t                  world_ambient;
    uint32_t                num_lights;
    rlit_light_def_t        *lights;
    uint32_t                num_models;
    rlit_model_override_t   *models;

    /* LIGHTING_ENTITIES text */
    char                    *lighting_entities;
    size_t                  lighting_entities_len;

    /* COLOR_PIPELINE JSON */
    rlit_color_pipeline_t   color_pipeline;

    /* ATMOSPHERE JSON */
    rlit_atmosphere_t       atmosphere;

    /* SURFACE_MATERIALS JSON */
    bool                    has_surface_materials;
    uint32_t                num_surface_materials;
    rlit_surface_mat_t      *surface_materials;
    uint32_t                num_movers;
    rlit_mover_override_t   *movers;

    /* REFLECTION_PROBES JSON */
    bool                    has_reflection_probes;
    uint32_t                num_reflection_probes;
    rlit_reflection_probe_t *reflection_probes;

    /* METADATA & LIGHTING_SETTINGS JSON */
    rlit_metadata_t         metadata;
    char                    *lighting_settings_json;
    size_t                  lighting_settings_len;
} bsp_relight_t;

/* =========================================================================
 * Public API
 * ========================================================================= */

/* Runtime configuration (synchronized from r_relight* cvars in BSP_Init) */
typedef struct {
    bool                enabled;                /* r_relight (default 1) */
    rlit_verify_mode_t  verify_mode;            /* r_relight_verify ("strict"|"geom") */
    char                variant[64];            /* r_relight_variant (default "") */
    bool                use_indirect;           /* r_relight_indirect (default 0) */
    bool                use_color_pipeline;     /* r_relight_color_pipeline (default 1) */
    bool                use_atmosphere;         /* r_relight_atmosphere (default 1) */
    bool                use_deluxemap;          /* r_relight_deluxemap (default 1) */
} rlit_config_t;

void RLIT_SetConfig(const rlit_config_t *cfg);
const rlit_config_t *RLIT_GetConfig(void);

/* Verify a BSP + .relight pair from VFS (backing `relightcheck` command). */
bool RLIT_CheckFiles(const char *bsp_path, const char *relight_path,
                     rlit_verify_mode_t mode, bool is_hexen2,
                     char *report, size_t report_sz);

/* Crypto / encoding utilities */
uint32_t RLIT_Crc32(const void *data, size_t len);
void     RLIT_Sha256(const void *data, size_t len, uint8_t out[32]);
void     RLIT_HexFormat(const uint8_t *bytes, size_t len, char *out, size_t out_size);
uint32_t RLIT_PackRGB9E5(const float rgb[3]);
void     RLIT_UnpackRGB9E5(uint32_t packed, float out_rgb[3]);
uint32_t RLIT_ScaleRGB9E5(uint32_t packed, float scale);

const char *RLIT_BspFamilyName(rlit_bsp_family_t family);
bool        RLIT_FamilyHasRgbLightmap(rlit_bsp_family_t family);

/* Inspect raw on-disk BSP bytes and compute RLIT fingerprint + SLOP_GEOM_V1 hash. */
bool RLIT_InspectRawBsp(const byte *bsp_data, size_t bsp_len, bool is_hexen2,
                        rlit_bsp_info_t *out_info, char *err, size_t err_sz);

/* Parse & validate an RLIT container in memory (with zlib decompression + forward compat). */
bool RLIT_ParseBytes(const byte *data, size_t len, rlit_parsed_file_t *out,
                     char *err, size_t err_sz);
void RLIT_FreeParsed(rlit_parsed_file_t *file);
const rlit_lump_t *RLIT_FindLump(const rlit_parsed_file_t *file, const char *name);

/* Verify parsed RLIT against BSP fingerprint/geometry and validate all known lumps. */
bool RLIT_VerifyAgainstBsp(const rlit_parsed_file_t *file,
                           const rlit_bsp_info_t *bsp_info,
                           rlit_verify_mode_t mode,
                           char *err, size_t err_sz);

/* Build full runtime bsp_relight_t from a verified parsed RLIT container and apply
 * lightmaps, decoupled_lm, lmshift, lmstyle, facenormals, and lightgrid onto `bsp`.
 * Does NOT alter bsp->checksum. */
bsp_relight_t *RLIT_ApplyToBsp(bsp_t *bsp,
                               const rlit_parsed_file_t *parsed,
                               const rlit_bsp_info_t *bsp_info,
                               const char *source_path,
                               rlit_verify_mode_t verify_mode,
                               char *err, size_t err_sz);

/* Convenience loader called from BSP_Load and BSP_LoadQ1:
 * probes VFS for <map>[.<variant>|_<variant>].relight when r_relight != 0,
 * verifies against raw BSP bytes, and applies onto `bsp`. */
bool RLIT_TryLoadForBsp(bsp_t *bsp, const char *bsp_name,
                        const byte *raw_bsp, size_t raw_bsp_len,
                        bool is_hexen2);

void RLIT_Free(bsp_relight_t *rl);

/* Active runtime helpers (safe to call when rl == NULL) */
bool RLIT_UseIndirectLightmaps(void);
bool RLIT_ColorPipelineEnabled(void);
bool RLIT_AtmosphereEnabled(void);
bool RLIT_DeluxemapEnabled(void);

/* Query effective RGB / HDR surface lightmap pointers for a face, respecting
 * r_relight_indirect when INDIRECT_* lumps are loaded. */
const byte     *RLIT_FaceLightmapRGB(const bsp_t *bsp, int face_index);
const uint32_t *RLIT_FaceLightmapHDR(const bsp_t *bsp, int face_index);
const byte     *RLIT_FaceDeluxemap(const bsp_t *bsp, int face_index);
int             RLIT_FaceStyleCount(const bsp_t *bsp, int face_index);
int             RLIT_FaceStyleAt(const bsp_t *bsp, int face_index, int slot);

/* Sample unified RLIT lightgrid (supports all 4 formats: OCTREE/CUBE x LDR/HDR).
 * Returns true if point fell inside a valid non-occluded cell.
 * `out_ambient` is omnidirectional RGB in [0..255+] units (caller scales by 1/255).
 * `out_dir` (optional) is normalized dominant light direction (from 6-axis cube).
 * `out_cube` (optional) receives the 6-axis directional samples (+X,-X,+Y,-Y,+Z,-Z). */
bool RLIT_SampleLightgrid(const bsp_relight_t *rl,
                          const vec3_t origin,
                          const float *style_weights, int num_style_weights,
                          vec3_t out_ambient,
                          vec3_t out_dir,
                          float out_cube[6][3]);

/* Sample nearest/blended REFLECTION_PROBES irradiance at `origin`.
 * Returns true if at least one probe with irradiance covers `origin`. */
bool RLIT_SampleReflectionProbes(const bsp_relight_t *rl,
                                 const vec3_t origin,
                                 vec3_t out_irradiance_rgb,
                                 const rlit_reflection_probe_t **out_primary);

/* Look up SURFACE_MATERIALS entry by texture name (case-insensitive). */
const rlit_surface_mat_t    *RLIT_FindSurfaceMaterial(const bsp_relight_t *rl, const char *texname);
const rlit_mover_override_t *RLIT_FindMoverOverride(const bsp_relight_t *rl, int model_index);
const rlit_model_override_t *RLIT_FindModelOverride(const bsp_relight_t *rl, int model_index);

/* Print detailed status of a BSP's active RLIT container (used by relightinfo & bsplist). */
void RLIT_PrintSummary(const bsp_t *bsp);

#ifdef __cplusplus
}
#endif
