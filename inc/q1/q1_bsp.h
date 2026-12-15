/*
===========================================================================
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

#pragma once

#include "shared/shared.h"
#include "common/bsp.h"

#ifdef __cplusplus
extern "C" {
#endif

#define Q1_BSPVERSION           29
#define Q1_BSP2VERSION_2PSB     MakeLittleLong('2', 'P', 'S', 'B')
#define Q1_BSP2VERSION_BSP2     MakeLittleLong('B', 'S', 'P', '2')

#define Q1_LUMP_ENTITIES        0
#define Q1_LUMP_PLANES          1
#define Q1_LUMP_TEXTURES        2
#define Q1_LUMP_VERTEXES        3
#define Q1_LUMP_VISIBILITY      4
#define Q1_LUMP_NODES           5
#define Q1_LUMP_TEXINFO         6
#define Q1_LUMP_FACES           7
#define Q1_LUMP_LIGHTING        8
#define Q1_LUMP_CLIPNODES       9
#define Q1_LUMP_LEAFS           10
#define Q1_LUMP_MARKSURFACES    11
#define Q1_LUMP_EDGES           12
#define Q1_LUMP_SURFEDGES       13
#define Q1_LUMP_MODELS          14
#define Q1_HEADER_LUMPS         15

#define Q1_MAX_MAP_HULLS        8
#define Q1_NUM_AMBIENTS         4

#define Q1_CONTENTS_EMPTY       -1
#define Q1_CONTENTS_SOLID       -2
#define Q1_CONTENTS_WATER       -3
#define Q1_CONTENTS_SLIME       -4
#define Q1_CONTENTS_LAVA        -5
#define Q1_CONTENTS_SKY         -6
#define Q1_CONTENTS_ORIGIN      -7
#define Q1_CONTENTS_CLIP        -8

#define Q1_TEX_SPECIAL          1

typedef struct {
    int     planenum;
    int     children[2];    // negative numbers are Q1_CONTENTS_*
} q1_clipnode_t;

typedef struct {
    const q1_clipnode_t *clipnodes;
    const cplane_t      *planes;
    int                 firstclipnode;
    int                 lastclipnode;
    vec3_t              clip_mins;
    vec3_t              clip_maxs;
} q1_hull_t;

typedef enum {
    Q1_LIQUID_NONE  = 0,
    Q1_LIQUID_WATER = 1,
    Q1_LIQUID_SLIME = 2,
    Q1_LIQUID_LAVA  = 3,
    Q1_LIQUID_TELE  = 4,
} q1_liquid_type_t;

typedef struct {
    char        sky[64];
    bool        has_fog;
    bool        has_fog_color;
    float       fog_density;
    vec3_t      fog_color;
    bool        has_skyfog;
    float       skyfog;
    bool        has_heightfog;
    float       heightfog_density;
    float       heightfog_falloff;
    vec3_t      heightfog_start_color;
    float       heightfog_start_dist;
    vec3_t      heightfog_end_color;
    float       heightfog_end_dist;
    bool        has_wateralpha;
    float       wateralpha;
    bool        has_lavaalpha;
    float       lavaalpha;
    bool        has_slimealpha;
    float       slimealpha;
    bool        has_telealpha;
    float       telealpha;
    char        midi[64];
    char        music[MAX_QPATH];
    int         cd_track;
    char        wad[256];
} q1_worldspawn_meta_t;

typedef struct {
    char        name[16];
    int         width;
    int         height;
    int         sky_layer_w;    // Per-layer width for packed classic sky (default 128)
    int         sky_layer_h;    // Per-layer height for packed classic sky (default 128)
    byte        *rgba;          // RGBA32 base pixels (for sky: sky_layer_w x (2*sky_layer_h) vertical [alpha; solid])
    byte        *glow_rgba;     // RGBA32 fullbright glow pixels (NULL if none)
    char        ext_path[MAX_QPATH];           // Optional external texture override path
    char        ext_glow_path[MAX_QPATH];      // Optional external _glow/_luma override path
    char        ext_sky_solid_path[MAX_QPATH]; // Optional external classic sky _solid layer
    char        ext_sky_alpha_path[MAX_QPATH]; // Optional external classic sky _alpha layer
    bool        is_sky;
    bool        is_warp;
    bool        is_fence;
    bool        has_fullbright;
    q1_liquid_type_t liquid_type;
} q1_miptex_t;

typedef struct {
    vec3_t      mins;
    vec3_t      maxs;
    vec3_t      origin;
    int         headnode[Q1_MAX_MAP_HULLS];
    int         visleafs;
    int         firstface;
    int         numfaces;
    q1_hull_t   hulls[Q1_MAX_MAP_HULLS];
} q1_submodel_t;

typedef struct {
    vec3_t      normal;
    float       dist;
    int         miptex_index;
    uint32_t    first_vert;
    uint16_t    num_verts;
} q1_ded_surface_t;

typedef struct {
    vec3_t      mins;
    vec3_t      maxs;
    uint32_t    firstface;
    uint32_t    numfaces;
} q1_ded_node_t;

typedef struct q1_bsp_data_s {
    int             version;
    int             num_miptex;
    q1_miptex_t     *miptex;
    int             *texinfo_miptex;    // [bsp->numtexinfo] -> miptex index (-1 if none)

    // Alternate animation chain (+a..+j) for each texinfo (NULL if none)
    mtexinfo_t      **texinfo_alt;      // [bsp->numtexinfo] -> first alt frame texinfo

    // Collision hulls and clipnodes for Q1 server physics
    int             num_clipnodes;
    q1_clipnode_t   *clipnodes;         // from LUMP_CLIPNODES
    int             num_hull0_nodes;
    q1_clipnode_t   *hull0_nodes;       // synthesized from LUMP_NODES for hull 0
    int             num_submodels;
    q1_submodel_t   *submodels;

#if !USE_REF
    // Lightweight headless surfaces & node bounds for dedicated-server & test DP_QC_GETSURFACE queries
    int                 num_ded_surfaces;
    q1_ded_surface_t    *ded_surfaces;
    int                 num_ded_verts;
    vec3_t              *ded_verts;
    int                 num_ded_nodes;
    q1_ded_node_t       *ded_nodes;
#endif

    // Q1 leaf metadata (contents -1..-6 and ambient levels)
    int             *leaf_contents;     // [bsp->numleafs]
    byte            (*leaf_ambients)[Q1_NUM_AMBIENTS]; // [bsp->numleafs][4]

    // First sky miptex index (-1 if map has no sky texture)
    int             sky_miptex_index;

    // World BSP checksum (for Q1 serverinfo/client matching and QW prespawn mapcheck)
    uint32_t        bsp_version_raw;
    uint32_t        qw_checksum;
    uint32_t        qw_checksum2;
    bool            is_hexen2;

    // Worldspawn visual metadata (sky, fog, liquid alphas)
    q1_worldspawn_meta_t worldspawn;

    // Extension provenance flags (for diagnostics and automated tests)
    bool            has_external_ent;
    bool            has_lit2;
    bool            has_bspx_rgblighting;
    bool            has_bspx_decoupled_lm;
    bool            has_bspx_lmshift;
    bool            has_bspx_lightgrid;
    bool            has_bspx_brushlist;

    // Water-vis heuristic (#54): true when PVS allows air-to-liquid visibility (or map has no liquids)
    bool            has_liquid_leafs;
    bool            is_watervised;
} q1_bsp_data_t;

bool BSP_IsQ1Header(const byte *buf, size_t len);
int BSP_LoadQ1(const char *name, const byte *buf, size_t filelen, bsp_t **bsp_p);
void Q1_BSP_FreeData(q1_bsp_data_t *data);

/* Extract worldspawn keys (sky/skyname, fog, skyfog, liquid alphas) from entity text. */
void Q1_BSP_ParseWorldspawnMeta(const char *entitystring, q1_worldspawn_meta_t *out);

/* Validate an external .ent override against a BSP's model count.
 * Rejects empty/malformed entity lumps or any "model" "*N" with N >= num_models. */
bool Q1_BSP_ValidateExternalEnt(const char *ent_data, size_t ent_len,
                                uint32_t num_models, int *out_bad_submodel);

/* Decode a single HDR E5B9G9R9 (LIT2 / LIGHTING_E5BGR9) luxel to lossless linear float RGB. */
void Q1_BSP_DecodeRGB9E5Float(uint32_t packed, float out_rgb[3]);

/* Decode a single HDR E5B9G9R9 (LIT2 / LIGHTING_E5BGR9) luxel to hue-preserved 8-bit RGB. */
void Q1_BSP_DecodeRGB9E5(uint32_t packed, byte out_rgb[3]);

/* Classify a Quake 1 warp texture name into water/slime/lava/tele liquid type. */
q1_liquid_type_t Q1_BSP_ClassifyLiquid(const char *texname);

/* Synthesize 6 RGBA32 cubemap faces (face_size x face_size) from a Q1 sky miptex
 * (mt->rgba is sky_layer_w x (2*sky_layer_h) vertical [alpha clouds; solid sky]). */
bool Q1_BSP_SynthesizeSkyCubemap(const q1_miptex_t *mt, int face_size,
                                 byte *out_faces[6]);

/* Pack a decoded external 24-bit classic sky sheet (2:1 horizontal [alpha | solid]
 * or arbitrary single-layer image) into vertical [alpha; solid] RGBA32 layout (#55). */
bool Q1_BSP_PackSkySheetRGBA(const byte *src_rgba, int src_w, int src_h,
                             int *out_layer_w, int *out_layer_h, byte **out_packed);

/* Pack separate external _solid and optional _alpha 24-bit sky layers into vertical [alpha; solid] RGBA32 (#55). */
bool Q1_BSP_PackSkyLayersRGBA(const byte *solid_rgba, int solid_w, int solid_h,
                              const byte *alpha_rgba, int alpha_w, int alpha_h,
                              int *out_layer_w, int *out_layer_h, byte **out_packed);

/* Check whether external 24-bit Q1 texture overrides are permitted (honors r_override_textures and gl_load24bit, #69). */
bool Q1_BSP_AllowExternalTextures(void);

/* Re-probe external texture override paths on a loaded Q1 BSP (e.g. after toggling gl_load24bit/r_override_textures). */
void Q1_BSP_RefreshExternalTextures(const bsp_t *bsp);

/* Detect whether a loaded Q1 BSP visibility lump includes cross-liquid (water-vised) leaf visibility (#54). */
bool Q1_BSP_DetectWaterVis(const bsp_t *bsp, const q1_bsp_data_t *q1);

/* Determine whether an un-watervised Q1 BSP currently needs PVS bypass for translucent water (#54). */
bool Q1_BSP_ShouldBypassPVSForUnvisedWater(const bsp_t *bsp);

/* Parse semicolon-separated worldspawn "wad" list into safe bare .wad basenames (#100). */
int Q1_BSP_ParseWadList(const char *wad_str, char out_names[][64], int max_names);

/* Q1 lightpoint face filter predicate (#56): skips back-facing surfaces and SURF_ALPHATEST grates. */
static inline bool Q1_BSP_ShouldSkipLightPointFace(int drawflags, int side, int nolm_mask)
{
#ifdef DSURF_PLANEBACK
    const int planeback_bit = DSURF_PLANEBACK;
#else
    const int planeback_bit = 1;
#endif
    if (drawflags & (nolm_mask | SURF_ALPHATEST)) {
        return true;
    }
    if (((drawflags & planeback_bit) != 0) != (side != 0)) {
        return true;
    }
    return false;
}

#if USE_REF
void Q1_BSP_LightPoint(lightpoint_t *point, const vec3_t start, const vec3_t end,
                       const mnode_t *headnode, int nolm_mask);
void Q1_BSP_TransformedLightPoint(lightpoint_t *point, const vec3_t start, const vec3_t end,
                                  const mnode_t *headnode, int nolm_mask,
                                  const vec3_t origin, const vec3_t angles);
#endif

#ifdef __cplusplus
}
#endif
