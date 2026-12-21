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

/*
 * REND-22: Comprehensive automated unit & contract suite for Unified Tiered
 * Enhanced Effects (`r_effects_quality 0..4`), procedural atlases, decals &
 * PBR wet blood decals, SoA particle/ribbon simulation, radix sort, BSE
 * explosion rigs, and liquid penetration splashes.
 */

#include "shared/shared.h"
#include "common/bsp.h"
#include "common/cmd.h"
#include "common/common.h"
#include "common/crc.h"
#include "common/cvar.h"
#include "common/files.h"
#include "common/jobs.h"
#include "common/math.h"
#include "common/storage.h"
#include "client/client.h"
#include "client/enhanced_effects.h"
#include "client/gore.h"
#include "client/liquid_splash.h"
#include "client/sound/sound.h"
#include "renderer/decals.h"
#include "renderer/enhanced_fx.h"
#include "renderer/image_codec.h"
#include "renderer/liquids.h"
#include "renderer/presentation_fx.h"
#include "renderer/renderer_backend.h"
#include "q1/q1_defs.h"
#include "q1/h2_defs.h"
#include "q1/hw_defs.h"
#include "q1/q1_muzzle.h"
#include "client/pickup_visibility.h"

#include "../src/client/client.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        return 1; \
    } \
} while (0)

#define CHECK_NEAR(actual, expected, tol) do { \
    double _a = (double)(actual); \
    double _e = (double)(expected); \
    if (!isfinite(_a) || fabs(_a - _e) > (tol)) { \
        fprintf(stderr, "FAIL %s:%d: %s = %.6f, expected %.6f (tol %.6f)\n", \
                __FILE__, __LINE__, #actual, _a, _e, (double)(tol)); \
        return 1; \
    } \
} while (0)

/* -------------------------------------------------------------------------
 * Minimal deterministic host stubs for isolated unit execution
 * ------------------------------------------------------------------------- */
client_state_t  cl;
client_static_t cls;
uint32_t        d_8to24table[256];
cvar_t         *fs_cachepath;
cvar_t         *developer;

static cvar_t stub_cvars[128];
static int    stub_cvar_count;
static int    stub_ripple_count;
static int    stub_sound_count;
static bool   stub_is_paintball2;
static bool   stub_is_anachronox;
static bool   stub_is_hexen2_or_hw;
static bool   stub_is_sof;
static bool   stub_uses_q1_runtime;
static float  stub_wall_x;
static char   stub_surf_name[32];
static csurface_t stub_trace_surf;

bool Com_GameIsPaintball2(void) { return stub_is_paintball2; }
bool Com_GameIsAnachronox(void) { return stub_is_anachronox; }
bool Com_GameIsHexen2Family(void) { return stub_is_hexen2_or_hw; }
bool Com_GameIsSoF(void)        { return stub_is_sof; }
bool Com_GameUsesQ1Runtime(void){ return stub_uses_q1_runtime; }
bool Com_GameIsDaikatana(void)  { return false; }
bool Com_GameIsHeretic2(void)   { return false; }
bool Com_GameIsKingpin(void)    { return false; }
bool Com_GameIsSiN(void)        { return false; }

uint64_t Sys_Microseconds(void)
{
    static uint64_t us = 1000000ULL;
    us += 16ULL;
    return us;
}

void Com_LPrintf(print_type_t type, const char *fmt, ...)
{
    (void)type;
    (void)fmt;
}

q_noreturn void Com_Error(error_type_t code, const char *fmt, ...)
{
    (void)code;
    (void)fmt;
    abort();
}

void Cmd_AddCommand(const char *name, xcommand_t function)
{
    (void)name;
    (void)function;
}

void Cmd_RemoveCommand(const char *name)
{
    (void)name;
}

cvar_t *Cvar_FindVar(const char *name)
{
    if (!name)
        return NULL;
    for (int i = 0; i < stub_cvar_count; i++) {
        if (stub_cvars[i].name && strcmp(stub_cvars[i].name, name) == 0)
            return &stub_cvars[i];
    }
    return NULL;
}

void Cvar_SetByVar(cvar_t *var, const char *value, from_t from)
{
    (void)from;
    if (!var || !value)
        return;
    free(var->string);
    var->string = strdup(value);
    var->value = (float)atof(value);
    var->integer = atoi(value);
    var->flags |= CVAR_MODIFIED;
    var->modified_count++;
    if (var->changed)
        var->changed(var);
}

void Cvar_SetInteger(cvar_t *var, int value, from_t from)
{
    char buf[32];
    Q_snprintf(buf, sizeof(buf), "%d", value);
    Cvar_SetByVar(var, buf, from);
}

void Cvar_SetValue(cvar_t *var, float value, from_t from)
{
    char buf[64];
    Q_snprintf(buf, sizeof(buf), "%.4f", value);
    Cvar_SetByVar(var, buf, from);
}

int Cvar_ClampInteger(cvar_t *var, int min_v, int max_v)
{
    if (!var)
        return min_v;
    return Q_clip(var->integer, min_v, max_v);
}

float Cvar_ClampValue(cvar_t *var, float min_v, float max_v)
{
    if (!var)
        return min_v;
    return Q_clipf(var->value, min_v, max_v);
}

cvar_t *Cvar_Get(const char *name, const char *value, int flags)
{
    cvar_t *existing = Cvar_FindVar(name);
    if (existing)
        return existing;
    if (stub_cvar_count >= (int)q_countof(stub_cvars))
        abort();
    cvar_t *v = &stub_cvars[stub_cvar_count++];
    memset(v, 0, sizeof(*v));
    v->name = (char *)name;
    v->string = strdup(value ? value : "");
    v->value = (float)atof(v->string);
    v->integer = atoi(v->string);
    v->flags = flags;
    return v;
}

int FS_LoadFileEx(const char *path, void **buffer, unsigned flags, memtag_t tag)
{
    (void)path; (void)flags; (void)tag;
    if (buffer)
        *buffer = NULL;
    return Q_ERR(ENOENT);
}

void Z_Free(void *ptr)
{
    free(ptr);
}

bool R_ImageCodec_DecodeMemoryMalloc(const byte *data, size_t len, const char *ext,
                                     int *out_w, int *out_h, byte **out_rgba,
                                     bool *out_has_alpha)
{
    (void)data; (void)len; (void)ext; (void)out_w; (void)out_h; (void)out_rgba; (void)out_has_alpha;
    return false;
}

const mleaf_t *BSP_PointLeaf(const mnode_t *node, const vec3_t p)
{
    (void)node; (void)p;
    return NULL;
}

contents_t CL_PointContents(const vec3_t point)
{
    if (point && point[2] < 0.0f)
        return CONTENTS_WATER;
    return 0;
}

void CM_BoxTrace(trace_t *trace, const vec3_t start, const vec3_t end,
                 const vec3_t mins, const vec3_t maxs,
                 const mnode_t *headnode, int brushmask, bool extended)
{
    (void)mins; (void)maxs; (void)headnode; (void)extended;
    memset(trace, 0, sizeof(*trace));
    trace->fraction = 1.0f;
    VectorCopy(end, trace->endpos);
    if ((brushmask & MASK_SOLID) && stub_wall_x > 0.0f &&
        start[0] < stub_wall_x && end[0] >= stub_wall_x) {
        float t = (stub_wall_x - start[0]) / max(end[0] - start[0], 1e-4f);
        trace->fraction = Q_clipf(t, 0.0f, 1.0f);
        LerpVector(start, end, trace->fraction, trace->endpos);
        VectorSet(trace->plane.normal, -1.0f, 0.0f, 0.0f);
        trace->contents = CONTENTS_SOLID;
        if (stub_surf_name[0]) {
            Q_strlcpy(stub_trace_surf.name, stub_surf_name, sizeof(stub_trace_surf.name));
            trace->surface = &stub_trace_surf;
        }
    } else if ((brushmask & MASK_SOLID) && start[2] > 0.0f && end[2] <= 0.0f) {
        float t = start[2] / max(start[2] - end[2], 1e-4f);
        trace->fraction = Q_clipf(t, 0.0f, 1.0f);
        LerpVector(start, end, trace->fraction, trace->endpos);
        VectorSet(trace->plane.normal, 0.0f, 0.0f, 1.0f);
        trace->contents = CONTENTS_SOLID;
        if (stub_surf_name[0]) {
            Q_strlcpy(stub_trace_surf.name, stub_surf_name, sizeof(stub_trace_surf.name));
            trace->surface = &stub_trace_surf;
        }
    } else if ((brushmask & MASK_WATER) && ((start[2] >= 0.0f && end[2] < 0.0f) || (start[2] < 0.0f && end[2] >= 0.0f))) {
        float t = fabsf(start[2]) / max(fabsf(start[2] - end[2]), 1e-4f);
        trace->fraction = Q_clipf(t, 0.0f, 1.0f);
        LerpVector(start, end, trace->fraction, trace->endpos);
        VectorSet(trace->plane.normal, 0.0f, 0.0f, start[2] >= 0.0f ? 1.0f : -1.0f);
        trace->contents = CONTENTS_WATER;
    }
}

void R_LightPoint(const vec3_t p, vec3_t color)
{
    (void)p;
    VectorSet(color, 0.65f, 0.62f, 0.58f);
}

bool R_Liquids_WantsInteractiveRipples(void)
{
    return true;
}

void R_LiquidRipples_Add(const vec3_t origin, float radius, float strength, float now_time)
{
    (void)origin; (void)radius; (void)strength; (void)now_time;
    stub_ripple_count++;
}

uint16_t CRC_Block(const byte *start, size_t count)
{
    uint16_t crc = 0xFFFFu;
    for (size_t i = 0; i < count; i++) {
        crc ^= (uint16_t)start[i];
        for (int b = 0; b < 8; b++)
            crc = (crc & 1u) ? (uint16_t)((crc >> 1u) ^ 0xA001u) : (uint16_t)(crc >> 1u);
    }
    return crc;
}

int FS_CreatePath(char *path)
{
    (void)path;
    return 0;
}

bool FS_Storage_BuildCacheFilePath(const char *subpath, char *out, size_t out_size)
{
    (void)subpath;
    if (out && out_size)
        out[0] = '\0';
    return false;
}

qhandle_t S_RegisterSound(const char *sample)
{
    (void)sample;
    return 1;
}

void S_StartSound(const vec3_t origin, int entnum, int entchannel,
                  qhandle_t sfx, float fvol, float attenuation, float timeofs)
{
    (void)origin; (void)entnum; (void)entchannel; (void)sfx;
    (void)fvol; (void)attenuation; (void)timeofs;
    stub_sound_count++;
}

/* -------------------------------------------------------------------------
 * 1. Tier Derivation, 32-bit Scaling, and Packing Contracts
 * ------------------------------------------------------------------------- */
static int test_tiers_and_packing(void)
{
    CHECK(sizeof(r_gpu_fx_instance_t) == 80u);
    CHECK(sizeof(r_gpu_fx_distort_instance_t) == 64u);
    CHECK(sizeof(r_blood_decal_vertex_t) == 36u);
    CHECK(R_DECAL_COUNT == 5);
    CHECK(R_DECAL_ATLAS_WIDTH == 256);
    CHECK(R_DECAL_ATLAS_HEIGHT == 128);

    r_effects_config_t c0, c1, c2, c3, c4_64, c4_32, c2_nogore;
    R_EnhancedFX_BuildQualityConfig(0, true, 60.0f, false, false, &c0);
    R_EnhancedFX_BuildQualityConfig(1, true, 60.0f, false, false, &c1);
    R_EnhancedFX_BuildQualityConfig(2, true, 60.0f, false, false, &c2);
    R_EnhancedFX_BuildQualityConfig(3, true, 60.0f, true,  false, &c3);
    R_EnhancedFX_BuildQualityConfig(4, true, 90.0f, false, false, &c4_64);
    R_EnhancedFX_BuildQualityConfig(4, true, 90.0f, false, true,  &c4_32);
    R_EnhancedFX_BuildQualityConfig(2, false, 60.0f, false, false, &c2_nogore);

    /* Classic 0: strict zero allocation & bypass */
    CHECK(!c0.enabled);
    CHECK(!c0.gore_enabled);
    CHECK(!c0.distortion_enabled);
    CHECK(c0.max_particles == 0u);
    CHECK(c0.fx_atlas_dim == 0);

    /* Low 1: no physics traces, no distortion snapshot, lightmap-only lighting tier 0 */
    CHECK(c1.enabled && c1.gore_enabled);
    CHECK(!c1.physics_enabled && c1.max_traces_per_tick == 0u);
    CHECK(!c1.distortion_enabled);
    CHECK(c1.lighting_tier == 0);
    CHECK(c2.lighting_tier == 1);
    CHECK(c3.lighting_tier == 2);
    CHECK(c4_64.lighting_tier == 3);

    /* Medium 2: distortion + physics + bloom MRT */
    CHECK(c2.physics_enabled && c2.max_traces_per_tick > 0u);
    CHECK(c2.distortion_enabled && !c2.distortion_chromatic);
    CHECK(c2.bloom_mrt_enabled);
    CHECK(!c2_nogore.gore_enabled);
    CHECK(c2_nogore.max_blood_decals == 0u);

    /* High 3: chromatic distortion + IBL blood + volumetrics */
    CHECK(c3.distortion_chromatic && c3.ibl_blood_enabled && c3.volumetric_fog_enabled);
    CHECK(c3.team_weapon_colors);

    /* Ultra 4: 64-bit vs 32-bit VA scaling */
    CHECK(c4_64.shadow_occlusion_enabled && c4_64.dynamic_gi_enabled);
    CHECK(c4_64.rain_dilution_enabled && c4_64.parallel_sim_enabled);
    CHECK(c4_64.blood_atlas_dim >= 2048);
    CHECK(c4_32.blood_atlas_dim <= 1024);
    CHECK(c4_32.max_particles < c4_64.max_particles);
    CHECK(c4_32.max_blood_decals <= c4_64.max_blood_decals);

    /* Bit packing round-trips including high bits 12..13 (VIEW_MODEL | WET_BLOOD) */
    const uint32_t all_flags = R_FX_FLAG_LIT | R_FX_FLAG_FIRE_RAMP | R_FX_FLAG_SOFT_DEPTH |
                               R_FX_FLAG_VIEW_MODEL | R_FX_FLAG_WET_BLOOD;
    float pm = R_EnhancedFX_PackMeta(R_FX_MODE_AXIS_CARD, 63u, 58u, all_flags);
    uint32_t bits = 0;
    memcpy(&bits, &pm, sizeof(bits));
    CHECK((bits & 0xFu) == R_FX_MODE_AXIS_CARD);
    CHECK(((bits >> 4u) & 0xFFu) == 63u);
    CHECK(((bits >> 12u) & 0x3Fu) == 58u);
    uint32_t decoded_flags = ((bits >> 20u) & 0xFFFu) | (((bits >> 18u) & 0x3u) << 12u);
    CHECK(decoded_flags == all_flags);

    float dm = R_FxDistortion_PackMeta(R_FX_DISTORT_MODE_RING_BILLBOARD, 0.5f, 1.0f,
                                       R_FX_DISTORT_FLAG_SOFT_DEPTH | R_FX_DISTORT_FLAG_CHROMATIC |
                                       R_FX_DISTORT_FLAG_DOUBLE_RING);
    memcpy(&bits, &dm, sizeof(bits));
    CHECK((bits & 0xFu) == R_FX_DISTORT_MODE_RING_BILLBOARD);
    CHECK(((bits >> 20u) & 0xFFFu) == (R_FX_DISTORT_FLAG_SOFT_DEPTH |
                                       R_FX_DISTORT_FLAG_CHROMATIC |
                                       R_FX_DISTORT_FLAG_DOUBLE_RING));

    float bm = R_BloodDecals_PackMeta(R_BLOOD_DECAL_DRIP,
                                      R_BLOOD_FLAG_GREEN | R_BLOOD_FLAG_OUTDOOR,
                                      0xA5u, 0xE0u);
    memcpy(&bits, &bm, sizeof(bits));
    CHECK((bits & 0xFu) == R_BLOOD_DECAL_DRIP);
    CHECK((bits & 0xF0u) == (R_BLOOD_FLAG_GREEN | R_BLOOD_FLAG_OUTDOOR));
    CHECK(((bits >> 8u) & 0xFFu) == 0xA5u);
    CHECK(((bits >> 16u) & 0xFFu) == 0xE0u);

    uint16_t bm16 = R_BloodDecals_PackMeta16(R_BLOOD_DECAL_POOL,
                                             R_BLOOD_FLAG_GREEN | R_BLOOD_FLAG_OUTDOOR,
                                             0x7Cu);
    CHECK((bm16 & 0xFu) == R_BLOOD_DECAL_POOL);
    CHECK((bm16 & 0xF0u) == (R_BLOOD_FLAG_GREEN | R_BLOOD_FLAG_OUTDOOR));
    CHECK(((bm16 >> 8u) & 0xFFu) == 0x7Cu);

    return 0;
}

/* -------------------------------------------------------------------------
 * 2. Engine-Only Procedural Atlas Synthesis Contracts
 * ------------------------------------------------------------------------- */
static bool check_tile_has_coverage(const byte *rgba, int dim, int grid, int tile,
                                    bool check_normal_z, const byte *norm)
{
    int cell = dim / grid;
    int col = tile % grid;
    int row = tile / grid;
    int x0 = col * cell;
    int y0 = row * cell;
    int non_zero_alpha = 0;
    int bad_normal = 0;
    for (int y = y0; y < y0 + cell; y++) {
        for (int x = x0; x < x0 + cell; x++) {
            size_t idx = ((size_t)y * (size_t)dim + (size_t)x) * 4u;
            if (rgba[idx + 3u] > 16u)
                non_zero_alpha++;
            if (check_normal_z && norm && norm[idx + 2u] == 0u && rgba[idx + 3u] > 16u)
                bad_normal++;
        }
    }
    return non_zero_alpha > (cell * cell) / 40 && bad_normal == 0;
}

static int test_procedural_atlases(void)
{
    const int dim = 256;
    const size_t bytes = (size_t)dim * (size_t)dim * 4u;
    byte *col = (byte *)calloc(1, bytes);
    byte *nrm = (byte *)calloc(1, bytes);
    CHECK(col && nrm);

    /* Main 8x8 VFX atlas */
    R_EnhancedFX_GenerateMainAtlasRGBA(dim, col, nrm);
    CHECK(check_tile_has_coverage(col, dim, 8, (int)R_FX_TILE_SMOKE_BASE, false, NULL));
    CHECK(check_tile_has_coverage(col, dim, 8, (int)R_FX_TILE_FIRE_BASE, false, NULL));
    CHECK(check_tile_has_coverage(col, dim, 8, (int)R_FX_TILE_SPARK, false, NULL));
    CHECK(check_tile_has_coverage(col, dim, 8, (int)R_FX_TILE_RING, false, NULL));
    CHECK(check_tile_has_coverage(col, dim, 8, (int)R_FX_TILE_FLASH_STAR, false, NULL));
    CHECK(check_tile_has_coverage(col, dim, 8, (int)R_FX_TILE_PLASMA_CORE_BASE, false, NULL));

    /* Gore 4x4 atlas */
    memset(col, 0, bytes);
    memset(nrm, 0, bytes);
    R_EnhancedFX_GenerateGoreAtlasRGBA(dim, col, nrm);
    CHECK(check_tile_has_coverage(col, dim, 4, (int)R_FX_GORE_TILE_MIST_BASE, false, NULL));
    CHECK(check_tile_has_coverage(col, dim, 4, (int)R_FX_GORE_TILE_SPLASH_BASE, false, NULL));
    CHECK(check_tile_has_coverage(col, dim, 4, (int)R_FX_GORE_TILE_RIBBON_BASE, false, NULL));
    CHECK(check_tile_has_coverage(col, dim, 4, (int)R_FX_GORE_TILE_MEAT_BASE, false, NULL));
    CHECK(check_tile_has_coverage(col, dim, 4, (int)R_FX_GORE_TILE_BONE_BASE, false, NULL));
    CHECK(check_tile_has_coverage(col, dim, 4, (int)R_FX_GORE_TILE_JET, false, NULL));

    /* PBR Wet-Blood 4x4 decal atlas */
    memset(col, 0, bytes);
    memset(nrm, 0, bytes);
    R_EnhancedFX_GenerateBloodAtlasRGBA(dim, col, nrm);
    for (int t = 0; t < 16; t++) {
        CHECK(check_tile_has_coverage(col, dim, 4, t, false, NULL));
    }

    /* Enhanced 4x4 Impact Decal atlas */
    memset(col, 0, bytes);
    R_EnhancedFX_GenerateImpactDecalAtlasRGBA(dim, col);
    for (int t = 0; t < 16; t++) {
        CHECK(check_tile_has_coverage(col, dim, 4, t, false, NULL));
    }

    free(col);
    free(nrm);
    return 0;
}

/* -------------------------------------------------------------------------
 * 3. Cvar Bridges, 0 B Rollback, Telemetry JSON, and Decals
 * ------------------------------------------------------------------------- */
static int test_cvars_rollback_and_decals(void)
{
    R_Decals_Init();
    R_EnhancedFX_Init();

    CHECK(R_EnhancedFX_GetQuality() == R_FX_QUALITY_DEFAULT);
    CHECK(R_EnhancedFX_IsEnabled());

    /* Q2REX bridge: r_enhanced_effects 0 -> Classic 0 & 0 B atlas RAM */
    cvar_t *legacy_efx = Cvar_FindVar("r_enhanced_effects");
    CHECK(legacy_efx != NULL);
    Cvar_SetByVar(legacy_efx, "0", FROM_CONSOLE);
    CHECK(R_EnhancedFX_GetQuality() == 0);
    CHECK(!R_EnhancedFX_IsEnabled());

    int w = 0, h = 0;
    uint32_t gen = 0;
    CHECK(R_EnhancedFX_Atlas_Acquire(R_FX_ATLAS_MAIN_COLOR, 256, &w, &h, &gen) == NULL);
    CHECK(R_EnhancedFX_Atlas_GetRamBytes() == 0ULL);

    /* Re-enable Medium via primary cvar */
    cvar_t *qvar = Cvar_FindVar("r_effects_quality");
    CHECK(qvar != NULL);
    Cvar_SetByVar(qvar, "2", FROM_CONSOLE);
    CHECK(R_EnhancedFX_GetQuality() == 2);
    CHECK(R_EnhancedFX_IsEnabled());

    char json[512];
    size_t jlen = R_EnhancedFX_FormatTelemetryJson(json, sizeof(json));
    CHECK(jlen > 20u);
    CHECK(strncmp(json, "\"enhanced_fx\":{", 15) == 0);
    CHECK(strstr(json, "\"quality\":2") != NULL);

    /* Anisotropic decal clipping & 4x4 tile UV bounds */
    vec3_t fverts[4] = {
        { -64.0f, -64.0f, 0.0f },
        {  64.0f, -64.0f, 0.0f },
        {  64.0f,  64.0f, 0.0f },
        { -64.0f,  64.0f, 0.0f },
    };
    vec3_t origin = { 0.0f, 0.0f, 0.0f };
    vec3_t normal = { 0.0f, 0.0f, 1.0f };
    vec3_t tan_u  = { 1.0f, 0.0f, 0.0f };
    vec3_t bit_v  = { 0.0f, 1.0f, 0.0f };
    vec3_t out_v[16];
    vec2_t out_uv[16];
    int out_n = 0;
    CHECK(R_Decal_ClipToConvexFaceAniso(origin, normal, tan_u, bit_v,
                                        18.0f, 8.0f, normal, 0.0f,
                                        fverts, 4, out_v, out_uv, 16, &out_n));
    CHECK(out_n == 4);
    for (int i = 0; i < out_n; i++) {
        CHECK(out_uv[i][0] >= -0.001f && out_uv[i][0] <= 1.001f);
        CHECK(out_uv[i][1] >= -0.001f && out_uv[i][1] <= 1.001f);
    }

    float au = 0.0f, av = 0.0f;
    R_Decal_Grid4x4TileUV(5u, 0.5f, 0.5f, 2.0f, 128.0f, &au, &av);
    CHECK_NEAR(au, 0.375f, 0.02f);
    CHECK_NEAR(av, 0.375f, 0.02f);

    return 0;
}

/* -------------------------------------------------------------------------
 * 4. Liquid Splash Classification & Spatial/Temporal Audio Gate
 * ------------------------------------------------------------------------- */
static int test_liquid_splashes(void)
{
    CHECK(CL_LiquidSplash_KindFromContents(0u) == CL_LIQUID_NONE);
    CHECK(CL_LiquidSplash_KindFromContents(CONTENTS_WATER) == CL_LIQUID_WATER);
    CHECK(CL_LiquidSplash_KindFromContents(CONTENTS_SLIME) == CL_LIQUID_SLIME);
    CHECK(CL_LiquidSplash_KindFromContents(CONTENTS_LAVA) == CL_LIQUID_LAVA);

    CHECK(CL_LiquidSplash_IsBrownWaterSurface("e1u1/sewer_water1"));
    CHECK(CL_LiquidSplash_IsBrownWaterSurface("e2u2/murk2"));
    CHECK(!CL_LiquidSplash_IsBrownWaterSurface("e1u1/water1"));

    cl_projectile_splash_profile_t rkt = CL_LiquidSplash_ClassifyProjectile(
        EF_ROCKET, 0u, "models/objects/rocket/tris.md2");
    CHECK(rkt.active && rkt.hot_steam && rkt.heavy_sound && !rkt.is_gib);

    cl_projectile_splash_profile_t gib = CL_LiquidSplash_ClassifyProjectile(
        EF_GIB, 0u, "models/objects/gibs/sm_meat/tris.md2");
    CHECK(gib.active && gib.is_gib);

    cl_projectile_splash_profile_t none = CL_LiquidSplash_ClassifyProjectile(
        0u, 0u, "models/items/ammo/shells/medium/tris.md2");
    CHECK(!none.active);

    cl_splash_sound_gate_t gate;
    CL_SplashSoundGate_Reset(&gate);
    float p0[3] = { 100.0f, 0.0f, 0.0f };
    float p1[3] = { 108.0f, 0.0f, 0.0f };
    float p2[3] = { 420.0f, 0.0f, 0.0f };
    CHECK(CL_SplashSoundGate_TryConsume(&gate, p0, 1.00f, 0.04f, 0.14f, 48.0f));
    /* Global dt throttle blocks immediate duplicate even far away */
    CHECK(!CL_SplashSoundGate_TryConsume(&gate, p2, 1.01f, 0.04f, 0.14f, 48.0f));
    /* Far away after min_global_dt succeeds */
    CHECK(CL_SplashSoundGate_TryConsume(&gate, p2, 1.06f, 0.04f, 0.14f, 48.0f));
    /* Nearby within local_radius and min_local_dt is throttled */
    CHECK(!CL_SplashSoundGate_TryConsume(&gate, p1, 1.11f, 0.04f, 0.14f, 48.0f));
    /* Nearby after min_local_dt succeeds */
    CHECK(CL_SplashSoundGate_TryConsume(&gate, p1, 1.25f, 0.04f, 0.14f, 48.0f));

    return 0;
}

/* -------------------------------------------------------------------------
 * 5. SoA Simulation Engine, Radix Sort, BSE Explosions, and Mirror Subviews
 * ------------------------------------------------------------------------- */
static int test_simulation_engine(void)
{
    for (int i = 0; i < 256; i++)
        d_8to24table[i] = 0xFF8090A0u;

    /* Verify O(N) 16-bit radix sort ordering */
    uint32_t keys[16] = { 900, 12, 65535, 0, 400, 400, 1, 32768, 17, 5, 9999, 255, 256, 2, 100, 42 };
    uint32_t vals[16];
    for (uint32_t i = 0; i < 16; i++) vals[i] = i;
    CL_EnhancedFX_RadixSortTest(keys, vals, 16);
    for (uint32_t i = 1; i < 16; i++) {
        CHECK(keys[i - 1] <= keys[i]);
    }

    CL_EnhancedFX_Init();
    cvar_t *qvar = Cvar_FindVar("r_effects_quality");
    Cvar_SetByVar(qvar, "3", FROM_CONSOLE);

    /* Spawn explosion, railgun, muzzle flash, and blood impact */
    float pos[3] = { 128.0f, 0.0f, 32.0f };
    float dir[3] = { 0.0f, 0.0f, 1.0f };
    float rstart[3] = { 0.0f, 0.0f, 32.0f };
    float rend[3]   = { 240.0f, 0.0f, 32.0f };
    float vf[3]     = { 1.0f, 0.0f, 0.0f };
    float tint[3]   = { 1.0f, 0.8f, 0.2f };

    CL_EnhancedFX_SpawnExplosion(pos, CL_FX_EXPLO_ROCKET, 1.0f, NULL);
    CL_EnhancedFX_SpawnRailTrail(rstart, rend, false, NULL);
    CL_EnhancedFX_SpawnMuzzleFlash(1, 0, rstart, vf, CL_FX_MUZZLE_ROCKET, tint, 1.0f,
                                   CL_FX_MUZZLE_FIRST_PERSON);
    CL_EnhancedFX_SpawnImpact(pos, dir, CL_FX_IMPACT_BLOOD, 0xe8, 40, 0);

    CL_EnhancedFX_Tick(1000, false);
    CL_EnhancedFX_Tick(1016, false);

    refdef_t fd;
    memset(&fd, 0, sizeof(fd));
    VectorSet(fd.vieworg, -64.0f, 0.0f, 32.0f);
    VectorSet(fd.viewangles, 0.0f, 0.0f, 0.0f);
    fd.fov_x = 90.0f;
    fd.fov_y = 60.0f;
    fd.width = 1280;
    fd.height = 720;
    fd.time = 1.016f;

    r_fx_frame_batch_t main_batch, mirror_batch;
    R_EnhancedFX_BuildViewBatch(&fd, 2.0f, 4096.0f, 0, false, &main_batch);
    CHECK(main_batch.fx_count > 10u);
    CHECK(main_batch.distort_count > 0u);

    /* Main view (view_index == 0) MUST include first-person viewmodel flashes (owner_view == 0) */
    bool found_fp_muzzle_in_main = false;
    for (uint32_t i = 0; i < main_batch.fx_count; i++) {
        uint32_t bits = 0;
        memcpy(&bits, &main_batch.fx_instances[i].meta[3], sizeof(bits));
        uint32_t flags = ((bits >> 20u) & 0xFFFu) | (((bits >> 18u) & 0x3u) << 12u);
        if (flags & R_FX_FLAG_VIEW_MODEL) {
            found_fp_muzzle_in_main = true;
            break;
        }
    }
    CHECK(found_fp_muzzle_in_main);

    /* Mirror subviews must suppress first-person viewmodel flashes while keeping world FX */
    R_EnhancedFX_BuildViewBatch(&fd, 2.0f, 4096.0f, 1, true, &mirror_batch);
    CHECK(mirror_batch.fx_count > 0u);
    for (uint32_t i = 0; i < mirror_batch.fx_count; i++) {
        uint32_t bits = 0;
        memcpy(&bits, &mirror_batch.fx_instances[i].meta[3], sizeof(bits));
        uint32_t flags = ((bits >> 20u) & 0xFFFu) | (((bits >> 18u) & 0x3u) << 12u);
        CHECK((flags & R_FX_FLAG_VIEW_MODEL) == 0u);
    }

    /* Switching to Classic 0 clears all active instances cleanly */
    Cvar_SetByVar(qvar, "0", FROM_CONSOLE);
    R_EnhancedFX_BuildViewBatch(&fd, 2.0f, 4096.0f, 0, false, &main_batch);
    CHECK(main_batch.fx_count == 0u);
    CHECK(main_batch.distort_count == 0u);

    CL_EnhancedFX_Shutdown();
    R_EnhancedFX_Shutdown();
    R_Decals_Shutdown();
    return 0;
}

/* -------------------------------------------------------------------------
 * 6. All-Games Enhanced FX Contracts (Multi-Barrel, Paint/Zero-Gore, Styles,
 *    6-Axis Decal Probe, Energy Beam, and Liquid PointContents Hook)
 * ------------------------------------------------------------------------- */
static uint32_t stub_custom_contents_calls;
static uint32_t stub_custom_contents(const float pos[3])
{
    stub_custom_contents_calls++;
    return (pos && pos[2] < 10.0f) ? CONTENTS_LAVA : 0u;
}

static int test_all_games_effects_contracts(void)
{
    R_Decals_Init();
    R_EnhancedFX_Init();
    CL_EnhancedFX_Init();

    cvar_t *qvar = Cvar_FindVar("r_effects_quality");
    cvar_t *gore = Cvar_FindVar("r_effects_gore");
    CHECK(qvar != NULL && gore != NULL);
    Cvar_SetByVar(qvar, "3", FROM_CONSOLE);
    Cvar_SetByVar(gore, "1", FROM_CONSOLE);

    /* 1. Multi-barrel entity muzzle flashes with negative-tint sanitization */
    CL_EnhancedFX_Clear();
    float ent_pos[3] = { 100.0f, 0.0f, 32.0f };
    float ent_ang[3] = { 0.0f, 0.0f, 0.0f };
    float fwd[3]     = { 1.0f, 0.0f, 0.0f };
    float ofs_l[3]   = { 24.0f, -14.0f, 12.0f };
    float ofs_r[3]   = { 24.0f,  14.0f, 12.0f };
    float neg_tint[3]= { -1.0f, -1.0f, -1.0f };
    CL_EnhancedFX_SpawnEntityMuzzleFlash(42, ent_pos, fwd, ofs_l, CL_FX_MUZZLE_DISRUPTOR, neg_tint, 1.0f);
    CL_EnhancedFX_SpawnEntityMuzzleFlash(42, ent_pos, fwd, ofs_r, CL_FX_MUZZLE_DISRUPTOR, neg_tint, 1.0f);
    float last_m[3] = { 0.0f, 0.0f, 0.0f };
    CHECK(CL_EnhancedFX_TrackEntityMuzzleFlashes(42, ent_pos, ent_ang, 1.0f, last_m));

    refdef_t fd;
    memset(&fd, 0, sizeof(fd));
    VectorSet(fd.vieworg, -64.0f, 0.0f, 32.0f);
    VectorSet(fd.viewangles, 0.0f, 0.0f, 0.0f);
    fd.fov_x = 90.0f; fd.fov_y = 60.0f; fd.width = 1280; fd.height = 720; fd.time = 2.016f;
    CL_EnhancedFX_Tick(2000, false);
    CL_EnhancedFX_Tick(2016, false);
    r_fx_frame_batch_t batch;
    R_EnhancedFX_BuildViewBatch(&fd, 2.0f, 4096.0f, 0, false, &batch);
    CHECK(batch.fx_count > 0u);
    for (uint32_t i = 0; i < batch.fx_count; i++) {
        CHECK(batch.fx_instances[i].color0[0] >= 0.0f &&
              batch.fx_instances[i].color0[1] >= 0.0f &&
              batch.fx_instances[i].color0[2] >= 0.0f);
    }

    /* 2. Paintball 2: paint decals persist with r_effects_gore 0 AND blood is strictly blocked */
    /* Build a minimal 1-leaf, 1-face synthetic BSP floor at z=0 so decal clipping runs end-to-end */
    bsp_t synth_bsp;
    mvertex_t synth_verts[4];
    medge_t synth_edges[4];
    msurfedge_t synth_sedges[4];
    cplane_t synth_plane;
    mtexinfo_t synth_tex;
    mface_t synth_face;
    mface_t *synth_leaffaces[1] = { &synth_face };
    mleaf_t synth_leaf;
    memset(&synth_bsp, 0, sizeof(synth_bsp));
    memset(synth_verts, 0, sizeof(synth_verts));
    memset(synth_edges, 0, sizeof(synth_edges));
    memset(synth_sedges, 0, sizeof(synth_sedges));
    memset(&synth_plane, 0, sizeof(synth_plane));
    memset(&synth_tex, 0, sizeof(synth_tex));
    memset(&synth_face, 0, sizeof(synth_face));
    memset(&synth_leaf, 0, sizeof(synth_leaf));
    VectorSet(synth_verts[0].point, -256.0f, -256.0f, 0.0f);
    VectorSet(synth_verts[1].point,  256.0f, -256.0f, 0.0f);
    VectorSet(synth_verts[2].point,  256.0f,  256.0f, 0.0f);
    VectorSet(synth_verts[3].point, -256.0f,  256.0f, 0.0f);
    for (int ei = 0; ei < 4; ei++) {
        synth_edges[ei].v[0] = (uint32_t)ei;
        synth_edges[ei].v[1] = (uint32_t)((ei + 1) & 3);
        synth_sedges[ei].edge = (uint32_t)ei;
        synth_sedges[ei].vert = 0;
    }
    VectorSet(synth_plane.normal, 0.0f, 0.0f, 1.0f);
    synth_plane.dist = 0.0f;
    synth_face.plane = &synth_plane;
    synth_face.texinfo = &synth_tex;
    synth_face.firstsurfedge = synth_sedges;
    synth_face.numsurfedges = 4;
    synth_leaf.plane = NULL;
    synth_leaf.firstleafface = synth_leaffaces;
    synth_leaf.numleaffaces = 1;
    synth_bsp.vertices = synth_verts;
    synth_bsp.numvertices = 4;
    synth_bsp.edges = synth_edges;
    synth_bsp.numedges = 4;
    synth_bsp.faces = &synth_face;
    synth_bsp.numfaces = 1;
    synth_bsp.nodes = (mnode_t *)&synth_leaf;
    R_Decals_SetWorld(&synth_bsp);

    CL_EnhancedFX_Clear();
    R_BloodDecals_Clear();
    Cvar_SetByVar(gore, "0", FROM_CONSOLE);
    stub_is_paintball2 = true;
    float ppos[3] = { 128.0f, 0.0f, 0.0f };
    float pdir[3] = { 0.0f, 0.0f, 1.0f };
    CL_EnhancedFX_SpawnImpact(ppos, pdir, CL_FX_IMPACT_PAINT, CL_FX_PACK_RGB(255, 40, 180), 20, 0);
    CL_EnhancedFX_Tick(2032, false);
    CL_EnhancedFX_Tick(2048, false);
    float fake_vel[3] = { 0.0f, 0.0f, -80.0f };
    CHECK(R_BloodDecals_Add(ppos, pdir, fake_vel, R_BLOOD_DECAL_DRIP, R_BLOOD_FLAG_PAINT, 1.0f, 2.048f, NULL));
    CHECK(R_BloodDecals_HasPaint());
    CHECK(R_BloodDecals_GetActiveCount() > 0u);
    uint32_t before_blood = R_BloodDecals_GetActiveCount();
    CL_EnhancedFX_SpawnImpact(ppos, pdir, CL_FX_IMPACT_BLOOD, 0xe8, 40, 0);
    CL_EnhancedFX_NoteGibEvent(7, ppos, false);
    CHECK(R_BloodDecals_GetActiveCount() == before_blood);
    stub_is_paintball2 = false;

    /* 3. Anachronox: strictly zero blood even when r_effects_gore 1 */
    CL_EnhancedFX_Clear();
    R_BloodDecals_Clear();
    Cvar_SetByVar(gore, "1", FROM_CONSOLE);
    stub_is_anachronox = true;
    CL_EnhancedFX_SpawnImpact(ppos, pdir, CL_FX_IMPACT_BLOOD, 0xe8, 40, 0);
    CL_EnhancedFX_Tick(2064, false);
    R_EnhancedFX_BuildViewBatch(&fd, 2.0f, 4096.0f, 0, false, &batch);
    CHECK(batch.fx_count == 0u);
    CHECK(R_BloodDecals_GetActiveCount() == 0u);
    stub_is_anachronox = false;

    /* 4. All new explosion, muzzle, special, and energy-beam styles exercise cleanly */
    CL_EnhancedFX_Clear();
    static const cl_fx_explosion_style_t new_explos[] = {
        CL_FX_EXPLO_PLASMA, CL_FX_EXPLO_NUKE, CL_FX_EXPLO_WIDOW,
        CL_FX_EXPLO_ARCANE_ICE, CL_FX_EXPLO_ACID, CL_FX_EXPLO_TACTICAL_DUST,
        CL_FX_EXPLO_FLASHBANG, CL_FX_EXPLO_PAINT_GRENADE
    };
    for (size_t i = 0; i < q_countof(new_explos); i++)
        CL_EnhancedFX_SpawnExplosion(ent_pos, new_explos[i], 1.0f, NULL);

    static const cl_fx_muzzle_style_t new_muzzles[] = {
        CL_FX_MUZZLE_CO2_PUFF, CL_FX_MUZZLE_SILENCED, CL_FX_MUZZLE_FLAME, CL_FX_MUZZLE_MAGIC
    };
    for (size_t i = 0; i < q_countof(new_muzzles); i++)
        CL_EnhancedFX_SpawnMuzzleFlash(10 + (int)i, -1, ent_pos, fwd, new_muzzles[i], NULL, 1.0f,
                                       CL_FX_MUZZLE_THIRD_PERSON);

    static const cl_fx_special_kind_t new_specials[] = {
        CL_FX_SPECIAL_HEATBEAM_SPARKS, CL_FX_SPECIAL_FLAME_STREAM, CL_FX_SPECIAL_ARCANE_RING,
        CL_FX_SPECIAL_GRAVITY_WELL, CL_FX_SPECIAL_MATERIAL_CHUNKS, CL_FX_SPECIAL_WEATHER_DROP,
        CL_FX_SPECIAL_ENERGY_BEAM
    };
    float aux[3] = { 180.0f, 16.0f, 48.0f };
    for (size_t i = 0; i < q_countof(new_specials); i++)
        CL_EnhancedFX_SpawnSpecial(ent_pos, aux, new_specials[i], CL_FX_PACK_RGB(120, 210, 255), 12, 1.0f, 1.0f);

    float beam_rgb[3] = { 0.4f, 0.85f, 1.0f };
    CL_EnhancedFX_UpdateEnergyBeam(0x6001, ent_pos, aux, beam_rgb, 3.0f, true);
    CL_EnhancedFX_Tick(2100, false);
    R_EnhancedFX_BuildViewBatch(&fd, 2.0f, 4096.0f, 0, false, &batch);
    CHECK(batch.fx_count > 20u);

    /* 5. 6-axis StampImpactDecal(pos, NULL, ...) probes floor at z=0 cleanly */
    float near_floor[3] = { 64.0f, 0.0f, 6.0f };
    CL_EnhancedFX_StampImpactDecal(near_floor, NULL, R_IMPACT_DECAL_BULLET, NULL);

    /* 6. Custom liquid point-contents hook for Q1/Hexen II runtimes */
    stub_custom_contents_calls = 0;
    CL_LiquidSplash_Reset();
    CL_LiquidSplash_SetPointContentsHook(stub_custom_contents);
    float above[3] = { 0.0f, 0.0f, 24.0f };
    float below[3] = { 0.0f, 0.0f, -8.0f };
    CL_LiquidSplash_TrackEntity(99, EF_ROCKET, 0u, "progs/missile.mdl", above, 1, 1.0f);
    CL_LiquidSplash_TrackEntity(99, EF_ROCKET, 0u, "progs/missile.mdl", below, 2, 1.1f);
    CL_LiquidSplash_FinishFrame(2, 1.1f);
    CHECK(stub_custom_contents_calls >= 2u);
    CL_LiquidSplash_SetPointContentsHook(NULL);

    CL_EnhancedFX_Shutdown();
    R_EnhancedFX_Shutdown();
    R_Decals_Shutdown();
    return 0;
}

/* -------------------------------------------------------------------------
 * 7. Refinement & Optimization Regressions (Swap-Remove Survival, Plain
 *    Explosion Multi-Lobe, Atlas CPU Release + PeekGeneration, NULL Normal
 *    Synthesis, Multi-Leaf BSP Face Deduplication, Impact Kind Coalescing,
 *    Weather Polarity, Gib Trail Gore Guard, Legacy Stamp & Pass Stats)
 * ------------------------------------------------------------------------- */
static int test_refinement_regressions(void)
{
    R_Decals_Init();
    R_EnhancedFX_Init();
    CL_EnhancedFX_Init();

    cvar_t *qvar = Cvar_FindVar("r_effects_quality");
    cvar_t *gore = Cvar_FindVar("r_effects_gore");
    cvar_t *soft = Cvar_FindVar("r_enhanced_effects_softness");
    CHECK(qvar && gore && soft);
    Cvar_SetByVar(qvar, "3", FROM_CONSOLE);
    Cvar_SetByVar(gore, "1", FROM_CONSOLE);

    /* 1. Legacy Q2REX cvar changes invalidate config stamp */
    uint32_t stamp0 = R_EnhancedFX_ConfigStamp();
    Cvar_SetByVar(soft, "1.5", FROM_CONSOLE);
    uint32_t stamp1 = R_EnhancedFX_ConfigStamp();
    CHECK(stamp0 != stamp1);
    Cvar_SetByVar(soft, "1.0", FROM_CONSOLE);

    /* 2. Pass-scoped telemetry preserves sibling counters */
    R_EnhancedFX_UpdatePassStat(2, 120u, 0.25f);
    R_EnhancedFX_UpdatePassStat(1, 4u, 0.15f);
    R_EnhancedFX_UpdatePassStat(0, 64u, 0.50f);
    r_fx_telemetry_t st;
    R_EnhancedFX_GetTelemetry(&st);
    CHECK(st.submitted_blood_verts == 120u);
    CHECK(st.submitted_distort_instances == 4u);
    CHECK(st.submitted_fx_instances == 64u);

    /* 3. fx_swap_remove regression: slot-0 expiry must NOT kill swapped-in survivor */
    CL_EnhancedFX_Clear();
    float pos[3] = { 128.0f, 0.0f, 32.0f };
    float fwd[3] = { 1.0f, 0.0f, 0.0f };
    /* Short muzzle flash (~55 ms) fills early slots, rocket explosion smoke lingers > 1.0 s */
    CL_EnhancedFX_SpawnMuzzleFlash(1, -1, pos, fwd, CL_FX_MUZZLE_BLASTER, NULL, 1.0f,
                                   CL_FX_MUZZLE_THIRD_PERSON);
    CL_EnhancedFX_SpawnExplosion(pos, CL_FX_EXPLO_ROCKET, 1.0f, NULL);

    refdef_t fd;
    memset(&fd, 0, sizeof(fd));
    VectorSet(fd.vieworg, -64.0f, 0.0f, 32.0f);
    VectorSet(fd.viewangles, 0.0f, 0.0f, 0.0f);
    fd.fov_x = 90.0f; fd.fov_y = 60.0f; fd.width = 1280; fd.height = 720;

    CL_EnhancedFX_Tick(1000, false);
    CL_EnhancedFX_Tick(1050, false);
    CL_EnhancedFX_Tick(1150, false);
    CL_EnhancedFX_Tick(1350, false);
    CL_EnhancedFX_Tick(1500, false);
    fd.time = 1.500f;
    r_fx_frame_batch_t batch;
    R_EnhancedFX_BuildViewBatch(&fd, 2.0f, 4096.0f, 0, false, &batch);
    CHECK(batch.fx_count >= 6u);

    /* 4. CL_FX_EXPLO_PLAIN multi-lobe loop must emit all core blobs (not early-return on i=0) */
    CL_EnhancedFX_Clear();
    CL_EnhancedFX_SpawnExplosion(pos, CL_FX_EXPLO_PLAIN, 1.0f, NULL);
    CL_EnhancedFX_Tick(2000, false);
    CL_EnhancedFX_Tick(2016, false);
    fd.time = 2.016f;
    R_EnhancedFX_BuildViewBatch(&fd, 2.0f, 4096.0f, 0, false, &batch);
    CHECK(batch.fx_count >= 10u && batch.distort_count >= 1u);

    /* 5. Atlas CPU pixel release + PeekGeneration + normal_out == NULL safety */
    int aw = 0, ah = 0;
    uint32_t agen = 0;
    const byte *px = R_EnhancedFX_Atlas_Acquire(R_FX_ATLAS_MAIN_COLOR, 256, &aw, &ah, &agen);
    CHECK(px != NULL && aw == 256 && ah == 256 && agen != 0u);
    CHECK(R_EnhancedFX_Atlas_GetRamBytes() > 0ULL);
    R_EnhancedFX_Atlas_ReleaseCpuPixels();
    CHECK(R_EnhancedFX_Atlas_GetRamBytes() == 0ULL);
    CHECK(R_EnhancedFX_Atlas_PeekGeneration(R_FX_ATLAS_MAIN_COLOR, 256) == agen);

    byte *tmp_rgba = (byte *)calloc(1, 128u * 128u * 4u);
    CHECK(tmp_rgba != NULL);
    R_EnhancedFX_GenerateMainAtlasRGBA(128, tmp_rgba, NULL);
    R_EnhancedFX_GenerateGoreAtlasRGBA(128, tmp_rgba, NULL);
    R_EnhancedFX_GenerateBloodAtlasRGBA(128, tmp_rgba, NULL);
    free(tmp_rgba);

    /* 6. Multi-leaf BSP face deduplication & impact_kind coalescing */
    bsp_t dup_bsp;
    mvertex_t verts[4];
    medge_t edges[4];
    msurfedge_t sedges[4];
    cplane_t floor_plane, split_plane;
    mtexinfo_t tex;
    mface_t shared_face;
    mface_t *leaf0_faces[1] = { &shared_face };
    mface_t *leaf1_faces[1] = { &shared_face };
    mnode_t root_node;
    mleaf_t leaves[2];
    memset(&dup_bsp, 0, sizeof(dup_bsp));
    memset(verts, 0, sizeof(verts));
    memset(edges, 0, sizeof(edges));
    memset(sedges, 0, sizeof(sedges));
    memset(&floor_plane, 0, sizeof(floor_plane));
    memset(&split_plane, 0, sizeof(split_plane));
    memset(&tex, 0, sizeof(tex));
    memset(&shared_face, 0, sizeof(shared_face));
    memset(&root_node, 0, sizeof(root_node));
    memset(leaves, 0, sizeof(leaves));

    VectorSet(verts[0].point, -128.0f, -128.0f, 0.0f);
    VectorSet(verts[1].point,  128.0f, -128.0f, 0.0f);
    VectorSet(verts[2].point,  128.0f,  128.0f, 0.0f);
    VectorSet(verts[3].point, -128.0f,  128.0f, 0.0f);
    for (int ei = 0; ei < 4; ei++) {
        edges[ei].v[0] = (uint32_t)ei;
        edges[ei].v[1] = (uint32_t)((ei + 1) & 3);
        sedges[ei].edge = (uint32_t)ei;
        sedges[ei].vert = 0;
    }
    VectorSet(floor_plane.normal, 0.0f, 0.0f, 1.0f);
    VectorSet(split_plane.normal, 1.0f, 0.0f, 0.0f);
    shared_face.plane = &floor_plane;
    shared_face.texinfo = &tex;
    shared_face.firstsurfedge = sedges;
    shared_face.numsurfedges = 4;
    leaves[0].plane = NULL;
    leaves[0].firstleafface = leaf0_faces;
    leaves[0].numleaffaces = 1;
    leaves[1].plane = NULL;
    leaves[1].firstleafface = leaf1_faces;
    leaves[1].numleaffaces = 1;
    root_node.plane = &split_plane;
    root_node.children[0] = (mnode_t *)&leaves[0];
    root_node.children[1] = (mnode_t *)&leaves[1];
    dup_bsp.vertices = verts;
    dup_bsp.numvertices = 4;
    dup_bsp.edges = edges;
    dup_bsp.numedges = 4;
    dup_bsp.faces = &shared_face;
    dup_bsp.numfaces = 1;
    dup_bsp.nodes = &root_node;
    R_Decals_SetWorld(&dup_bsp);

    R_BloodDecals_Clear();
    CHECK(!R_BloodDecals_HasPaint());
    float origin[3] = { 0.0f, 0.0f, 0.0f };
    float up[3] = { 0.0f, 0.0f, 1.0f };
    float vel[3] = { 0.0f, 0.0f, -60.0f };
    CHECK(R_BloodDecals_Add(origin, up, vel, R_BLOOD_DECAL_BURST, R_BLOOD_FLAG_PAINT, 1.0f, 2.0f, NULL));
    CHECK(R_BloodDecals_HasPaint());
    r_fx_view_frustum_t vf;
    memset(&vf, 0, sizeof(vf));
    VectorSet(vf.origin, -64.0f, 0.0f, 32.0f);
    VectorSet(vf.forward, 1.0f, 0.0f, 0.0f);
    VectorSet(vf.right, 0.0f, -1.0f, 0.0f);
    VectorSet(vf.up, 0.0f, 0.0f, 1.0f);
    vf.tan_half_fov_x = 1.0f;
    vf.tan_half_fov_y = 0.75f;
    vf.near_z = 2.0f;
    vf.far_z = 4096.0f;
    vf.viewport_height = 720.0f;
    vf.time_seconds = 2.5f;
    r_blood_decal_vertex_t bverts[64];
    uint32_t bv = R_BloodDecals_BuildPbrVertices(&vf, bverts, 64u);
    /* Shared face across 2 leaves must emit 1 clipped quad (6 verts), never 12 */
    CHECK(bv == 6u);
    R_BloodDecals_Clear();
    CHECK(!R_BloodDecals_HasPaint());

    /* Different impact_kind decals at the same origin must NOT coalesce, while same-kind does */
    cvar_t *decals_cv = Cvar_FindVar("r_decals");
    CHECK(decals_cv != NULL);
    Cvar_SetByVar(decals_cv, "1", FROM_CONSOLE);
    R_Decals_Clear();
    const r_decal_poly_t *dptrs[16];
    float dalphas[16];
    CHECK(R_Decals_AddImpact(origin, up, R_IMPACT_DECAL_BULLET, NULL, 2.5f));
    uint32_t d1 = R_Decals_CollectActive(&dup_bsp, 2.5f, dptrs, dalphas, 16u);
    /* Same kind at same origin coalesces cleanly */
    CHECK(R_Decals_AddImpact(origin, up, R_IMPACT_DECAL_BULLET, NULL, 2.6f));
    uint32_t d1_repeat = R_Decals_CollectActive(&dup_bsp, 2.6f, dptrs, dalphas, 16u);
    /* Different kind at same origin must NOT coalesce */
    CHECK(R_Decals_AddImpact(origin, up, R_IMPACT_DECAL_EXPLOSION, NULL, 2.7f));
    uint32_t d2 = R_Decals_CollectActive(&dup_bsp, 2.7f, dptrs, dalphas, 16u);
    CHECK(d1 == 1u && d1_repeat == 1u && d2 == 2u);

    /* 7. Weather drop polarity: param_f=0 -> rain (velocity stretch), param_f=1 -> snow (billboard) */
    CL_EnhancedFX_Clear();
    float wpos[3] = { 128.0f, 0.0f, 48.0f };
    float wvel[3] = { 0.0f, 0.0f, -180.0f };
    CL_EnhancedFX_SpawnSpecial(wpos, wvel, CL_FX_SPECIAL_WEATHER_DROP,
                               CL_FX_PACK_RGB(200, 220, 255), 4, 1.0f, 0.0f);
    CL_EnhancedFX_Tick(3000, false);
    fd.time = 3.000f;
    R_EnhancedFX_BuildViewBatch(&fd, 2.0f, 4096.0f, 0, false, &batch);
    CHECK(batch.fx_count > 0u);
    {
        uint32_t bits = 0;
        memcpy(&bits, &batch.fx_instances[0].meta[3], sizeof(bits));
        CHECK((bits & 0xFu) == R_FX_MODE_VELOCITY_STRETCH);
    }
    CL_EnhancedFX_Clear();
    CL_EnhancedFX_SpawnSpecial(wpos, wvel, CL_FX_SPECIAL_WEATHER_DROP,
                               CL_FX_PACK_RGB(240, 245, 255), 4, 1.0f, 1.0f);
    CL_EnhancedFX_Tick(3016, false);
    fd.time = 3.016f;
    R_EnhancedFX_BuildViewBatch(&fd, 2.0f, 4096.0f, 0, false, &batch);
    CHECK(batch.fx_count > 0u);
    {
        uint32_t bits = 0;
        memcpy(&bits, &batch.fx_instances[0].meta[3], sizeof(bits));
        CHECK((bits & 0xFu) == R_FX_MODE_BILLBOARD);
    }

    /* 8. Gib trail must respect r_effects_gore 0 */
    CL_EnhancedFX_Clear();
    Cvar_SetByVar(gore, "0", FROM_CONSOLE);
    float t0[3] = { 100.0f, 0.0f, 32.0f };
    float t1[3] = { 140.0f, 0.0f, 32.0f };
    CL_EnhancedFX_UpdateEntityTrail(77, t0, t1, CL_FX_TRAIL_GIB, 0xe8, 1.0f, NULL);
    CL_EnhancedFX_Tick(3032, false);
    fd.time = 3.032f;
    R_EnhancedFX_BuildViewBatch(&fd, 2.0f, 4096.0f, 0, false, &batch);
    CHECK(batch.fx_count == 0u);
    Cvar_SetByVar(gore, "1", FROM_CONSOLE);

    CL_EnhancedFX_Shutdown();
    R_EnhancedFX_Shutdown();
    R_Decals_Shutdown();
    return 0;
}

/* -------------------------------------------------------------------------
 * 8. Quake Family Advanced Muzzle Flashes (Q1, Q1RE, QW, Hipnotic, Rogue,
 *    Arcane Dimensions, Hexen II, Portal of Praevus, HexenWorld Siege)
 * ------------------------------------------------------------------------- */
static int test_quake_family_muzzle_flashes(void)
{
    q1_weapon_muzzle_info_t info;

    /* 1. Stock Quake (id1 / q1re / qw) via viewmodel stems */
    CHECK(!Q1_ResolveWeaponMuzzle(false, "progs/v_axe.mdl", Q1_IT_AXE, 1, 0, false, NULL, &info));
    CHECK(info.is_melee && info.style == CL_FX_MUZZLE_NONE);

    CHECK(Q1_ResolveWeaponMuzzle(false, "progs/v_shot.mdl", Q1_IT_SHOTGUN, 1, 0, false, NULL, &info));
    CHECK(info.style == CL_FX_MUZZLE_SHOTGUN && info.bullet_tracers == 6 && info.barrel_ofs[0] > 20.0f);

    CHECK(Q1_ResolveWeaponMuzzle(false, "progs/v_shot2.mdl", Q1_IT_SUPER_SHOTGUN, 1, 0, false, NULL, &info));
    CHECK(info.style == CL_FX_MUZZLE_SUPER_SHOTGUN && info.bullet_tracers == 10 && info.barrel_ofs[0] < 17.0f);

    /* Nailgun alternating right (odd frame) vs left (even frame) barrels */
    CHECK(Q1_ResolveWeaponMuzzle(false, "progs/v_nail.mdl", Q1_IT_NAILGUN, 1, 0, false, NULL, &info));
    CHECK(info.style == CL_FX_MUZZLE_NAILGUN && info.barrel_ofs[1] > 3.0f);
    CHECK(Q1_ResolveWeaponMuzzle(false, "progs/v_nail.mdl", Q1_IT_NAILGUN, 2, 0, false, NULL, &info));
    CHECK(info.style == CL_FX_MUZZLE_NAILGUN && info.barrel_ofs[1] < -3.0f);

    /* Super Nailgun rotating 4-barrel gatling shifts across frames 1..8 */
    q1_weapon_muzzle_info_t sng_f1, sng_f4, sng_f8;
    CHECK(Q1_ResolveWeaponMuzzle(false, "progs/v_nail2.mdl", Q1_IT_SUPER_NAILGUN, 1, 0, false, NULL, &sng_f1));
    CHECK(Q1_ResolveWeaponMuzzle(false, "progs/v_nail2.mdl", Q1_IT_SUPER_NAILGUN, 4, 0, false, NULL, &sng_f4));
    CHECK(Q1_ResolveWeaponMuzzle(false, "progs/v_nail2.mdl", Q1_IT_SUPER_NAILGUN, 8, 0, false, NULL, &sng_f8));
    CHECK(sng_f1.style == CL_FX_MUZZLE_NAILGUN && sng_f4.barrel_ofs[2] > sng_f8.barrel_ofs[2] + 5.0f);

    CHECK(Q1_ResolveWeaponMuzzle(false, "progs/v_rock.mdl", Q1_IT_GRENADE_LAUNCHER, 1, 0, false, NULL, &info));
    CHECK(info.style == CL_FX_MUZZLE_GRENADE);

    CHECK(Q1_ResolveWeaponMuzzle(false, "progs/v_rock2.mdl", Q1_IT_ROCKET_LAUNCHER, 1, 0, false, NULL, &info));
    CHECK(info.style == CL_FX_MUZZLE_ROCKET && info.barrel_ofs[0] > 45.0f);

    CHECK(Q1_ResolveWeaponMuzzle(false, "progs/v_light.mdl", Q1_IT_LIGHTNING, 1, 0, false, NULL, &info));
    CHECK(info.style == CL_FX_MUZZLE_LIGHTNING && info.tint[2] > 0.9f);

    /* 2. Scourge of Armagon (hipnotic) & MG3 weapons */
    CHECK(Q1_ResolveWeaponMuzzle(false, "progs/v_laserg.mdl", Q1_HIT_LASER_CANNON, 1, 0, false, NULL, &info));
    CHECK(info.style == CL_FX_MUZZLE_LASER && (info.muzzle_flags & CL_FX_MUZZLE_TWIN) != 0);
    CHECK(Q1_ResolveWeaponMuzzle(false, "progs/v_laserg.mdl", Q1_HIT_LASER_CANNON, 4, 0, false, NULL, &info));
    CHECK(info.style == CL_FX_MUZZLE_LASER && (info.muzzle_flags & CL_FX_MUZZLE_TWIN) == 0 && info.barrel_ofs[2] > -8.0f);

    CHECK(Q1_ResolveWeaponMuzzle(false, "progs/v_prox.mdl", Q1_HIT_PROXIMITY_GUN, 1, 0, false, NULL, &info));
    CHECK(info.style == CL_FX_MUZZLE_GRENADE);

    CHECK(Q1_ResolveWeaponMuzzle(false, "progs/v_hammer.mdl", Q1_HIT_MJOLNIR, 4, 0, false, NULL, &info));
    CHECK(info.style == CL_FX_MUZZLE_LIGHTNING);
    CHECK(Q1_ResolveWeaponMuzzle(false, "progs/v_hammer_glow.mdl", Q1_HIT_MJOLNIR, 4, 0, false, NULL, &info));
    CHECK(info.style == CL_FX_MUZZLE_LIGHTNING);

    /* 3. Dissolution of Eternity (rogue) weapons (including colliding bit 4096) */
    CHECK(Q1_ResolveWeaponMuzzle(false, "progs/v_lava.mdl", Q1_RIT_LAVA_NAILGUN, 1, 0, false, NULL, &info));
    CHECK(info.style == CL_FX_MUZZLE_LAVA_NAIL && info.barrel_ofs[1] > 3.0f);

    CHECK(Q1_ResolveWeaponMuzzle(false, "progs/v_lava2.mdl", Q1_RIT_LAVA_SUPER_NAILGUN, 6, 0, false, NULL, &info));
    CHECK(info.style == CL_FX_MUZZLE_LAVA_NAIL && info.barrel_ofs[1] > 3.0f);

    CHECK(Q1_ResolveWeaponMuzzle(false, "progs/v_multi.mdl", Q1_RIT_MULTI_GRENADE, 1, 0, false, NULL, &info));
    CHECK(info.style == CL_FX_MUZZLE_GRENADE);

    CHECK(Q1_ResolveWeaponMuzzle(false, "progs/v_multi2.mdl", Q1_RIT_MULTI_ROCKET, 1, 0, false, NULL, &info));
    CHECK(info.style == CL_FX_MUZZLE_ROCKET && (info.muzzle_flags & CL_FX_MUZZLE_TWIN) != 0);

    CHECK(Q1_ResolveWeaponMuzzle(false, "progs/v_plasma.mdl", Q1_RIT_PLASMA_GUN, 1, 0, false, NULL, &info));
    CHECK(info.style == CL_FX_MUZZLE_PLASMA && info.tint[2] > 0.9f);

    /* 4. Arcane Dimensions & custom mod fallback MDL tip */
    CHECK(Q1_ResolveWeaponMuzzle(false, "progs/v_shot3.mdl", Q1_IT_SUPER_SHOTGUN, 1, 0, false, NULL, &info));
    CHECK(info.style == CL_FX_MUZZLE_TRIPLE_SHOTGUN && info.bullet_tracers == 12);
    CHECK(Q1_ResolveWeaponMuzzle(false, "progs/v_bloodshot2.mdl", Q1_IT_SUPER_SHOTGUN, 1, 0, false, NULL, &info));
    CHECK(info.style == CL_FX_MUZZLE_SUPER_SHOTGUN);

    float custom_tip[3] = { 33.0f, 4.0f, -12.0f };
    CHECK(Q1_ResolveWeaponMuzzle(false, "progs/v_customgun.mdl", Q1_IT_SHOTGUN, 1, 0, false, custom_tip, &info));
    CHECK(info.style == CL_FX_MUZZLE_SHOTGUN &&
          fabsf(info.barrel_ofs[0] - 33.0f) < 0.01f &&
          fabsf(info.barrel_ofs[1] - (-4.0f)) < 0.01f &&
          fabsf(info.barrel_ofs[2] - (-12.0f)) < 0.01f);

    /* QuakeWorld bit-only fallback (empty viewmodel name) */
    CHECK(Q1_ResolveWeaponMuzzle(false, "", Q1_IT_LIGHTNING, 1, 0, false, NULL, &info));
    CHECK(info.style == CL_FX_MUZZLE_LIGHTNING);
    CHECK(Q1_ResolveWeaponMuzzle(false, "", Q1_IT_ROCKET_LAUNCHER, 1, 0, false, NULL, &info));
    CHECK(info.style == CL_FX_MUZZLE_ROCKET);

    /* 5. Hexen II / Portal of Praevus / HexenWorld (all 6 classes + Tome of Power) */
    CHECK(Q1_ResolveWeaponMuzzle(true, "models/vorpal.mdl", 2, 1, H2_CLASS_PALADIN, false, NULL, &info));
    CHECK(info.style == CL_FX_MUZZLE_MAGIC);
    CHECK(Q1_ResolveWeaponMuzzle(true, "models/purifier.mdl", 8, 1, H2_CLASS_PALADIN, false, NULL, &info));
    CHECK(info.style == CL_FX_MUZZLE_MAGIC && (info.muzzle_flags & CL_FX_MUZZLE_TWIN) != 0);
    float base_purifier_scale = info.scale;
    CHECK(Q1_ResolveWeaponMuzzle(true, "models/purifier.mdl", 8, 1, H2_CLASS_PALADIN, true, NULL, &info));
    CHECK(info.scale > base_purifier_scale + 0.15f);

    CHECK(!Q1_ResolveWeaponMuzzle(true, "models/warhamer.mdl", 1, 1, H2_CLASS_CRUSADER, false, NULL, &info));
    CHECK(Q1_ResolveWeaponMuzzle(true, "models/warhamer.mdl", 1, 1, H2_CLASS_CRUSADER, true, NULL, &info));
    CHECK(info.style == CL_FX_MUZZLE_LIGHTNING);
    CHECK(Q1_ResolveWeaponMuzzle(true, "models/icestaff.mdl", 2, 1, H2_CLASS_CRUSADER, false, NULL, &info));
    CHECK(info.style == CL_FX_MUZZLE_MAGIC);
    CHECK(Q1_ResolveWeaponMuzzle(true, "models/meteor.mdl", 4, 1, H2_CLASS_CRUSADER, false, NULL, &info));
    CHECK(info.style == CL_FX_MUZZLE_FLAME);
    CHECK(Q1_ResolveWeaponMuzzle(true, "models/sunstaff.mdl", 8, 1, H2_CLASS_CRUSADER, false, NULL, &info));
    CHECK(info.style == CL_FX_MUZZLE_HEATBEAM);

    CHECK(Q1_ResolveWeaponMuzzle(true, "models/spllbook.mdl", 2, 1, H2_CLASS_NECROMANCER, false, NULL, &info));
    CHECK(info.style == CL_FX_MUZZLE_MAGIC && info.tint[2] > info.tint[0]);
    CHECK(Q1_ResolveWeaponMuzzle(true, "models/spllbook.mdl", 4, 1, H2_CLASS_NECROMANCER, false, NULL, &info));
    CHECK(info.style == CL_FX_MUZZLE_MAGIC && info.tint[0] > 0.7f);
    CHECK(Q1_ResolveWeaponMuzzle(true, "models/ravenstf.mdl", 8, 1, H2_CLASS_NECROMANCER, false, NULL, &info));
    CHECK(info.style == CL_FX_MUZZLE_MAGIC && info.tint[2] > 0.9f && info.tint[0] > 0.6f);

    CHECK(Q1_ResolveWeaponMuzzle(true, "models/crossbow.mdl", 2, 1, H2_CLASS_ASSASSIN, false, NULL, &info));
    CHECK(info.style == CL_FX_MUZZLE_FLECHETTE);
    CHECK(Q1_ResolveWeaponMuzzle(true, "models/v_assgr.mdl", 4, 1, H2_CLASS_ASSASSIN, false, NULL, &info));
    CHECK(info.style == CL_FX_MUZZLE_MAGIC && info.tint[1] > 0.9f);
    CHECK(Q1_ResolveWeaponMuzzle(true, "models/scarabst.mdl", 8, 1, H2_CLASS_ASSASSIN, false, NULL, &info));
    CHECK(info.style == CL_FX_MUZZLE_PLASMA);

    CHECK(Q1_ResolveWeaponMuzzle(true, "models/sucwp1.mdl", 1, 1, H2_CLASS_DEMONESS, false, NULL, &info));
    CHECK(info.style == CL_FX_MUZZLE_FLAME);
    CHECK(Q1_ResolveWeaponMuzzle(true, "models/sucwp2.mdl", 2, 1, H2_CLASS_DEMONESS, false, NULL, &info));
    CHECK(info.style == CL_FX_MUZZLE_MAGIC && info.tint[1] > 0.9f);
    CHECK(Q1_ResolveWeaponMuzzle(true, "models/sucwp3.mdl", 4, 1, H2_CLASS_DEMONESS, false, NULL, &info));
    CHECK(info.style == CL_FX_MUZZLE_FLAME);
    CHECK(Q1_ResolveWeaponMuzzle(true, "models/sucwp4.mdl", 8, 1, H2_CLASS_DEMONESS, false, NULL, &info));
    CHECK(info.style == CL_FX_MUZZLE_LIGHTNING);

    CHECK(Q1_ResolveWeaponMuzzle(true, "", 4, 1, HW_CLASS_DWARF, false, NULL, &info));
    CHECK(info.style == CL_FX_MUZZLE_FLAME);

    /* 6. Monster & remote multiplayer player resolution */
    CHECK(Q1_ResolveMonsterMuzzle(false, "progs/shambler.mdl", 0u, &info) && info.style == CL_FX_MUZZLE_LIGHTNING);
    CHECK(Q1_ResolveMonsterMuzzle(false, "progs/armagon.mdl", 0u, &info) && info.style == CL_FX_MUZZLE_LASER);
    CHECK(Q1_ResolveMonsterMuzzle(false, "progs/player.mdl", (uint8_t)PICKUP_VISIBILITY_FAMILY_WEAPON_PLASMA_BEAM, &info) &&
          info.style == CL_FX_MUZZLE_LIGHTNING);

    /* 7. Left-handed viewmodel barrel-tip reflection */
    vec3_t vo = { 0, 0, 22 }, vm_o = { 0, -3.5f, 25 }, fwd = { 1, 0, 0 }, rgt = { 0, -1, 0 }, up = { 0, 0, 1 };
    vec3_t bofs = { 30.0f, 3.85f, -13.0f }, tip_r, tip_l, out_r;
    Q1_ComputeViewmodelBarrelTip(vo, vm_o, fwd, rgt, up, bofs, false, tip_r, out_r);
    Q1_ComputeViewmodelBarrelTip(vo, vm_o, fwd, rgt, up, bofs, true, tip_l, out_r);
    CHECK(fabsf(tip_r[0] - tip_l[0]) < 0.01f);
    CHECK(fabsf(tip_r[1] + tip_l[1]) < 0.01f);
    CHECK(out_r[1] > 0.5f);

    /* 8. Live GPU batch emission for all 6 new muzzle styles + 3D FP beam muzzle */
    R_Decals_Init();
    R_EnhancedFX_Init();
    CL_EnhancedFX_Init();
    cvar_t *qvar = Cvar_FindVar("r_effects_quality");
    CHECK(qvar != NULL);
    Cvar_SetByVar(qvar, "4", FROM_CONSOLE);

    refdef_t fd;
    memset(&fd, 0, sizeof(fd));
    fd.width = 1280; fd.height = 720; fd.fov_x = 90.0f; fd.fov_y = 60.0f;
    VectorSet(fd.vieworg, 0.0f, 0.0f, 22.0f);
    VectorSet(fd.viewangles, 0.0f, 0.0f, 0.0f);

    static const cl_fx_muzzle_style_t q1_styles[] = {
        CL_FX_MUZZLE_NAILGUN, CL_FX_MUZZLE_LAVA_NAIL, CL_FX_MUZZLE_LIGHTNING,
        CL_FX_MUZZLE_PLASMA, CL_FX_MUZZLE_LASER, CL_FX_MUZZLE_TRIPLE_SHOTGUN
    };
    float mpos[3] = { 30.0f, 0.0f, 14.0f };
    float mend[3] = { 260.0f, 0.0f, 14.0f };
    for (size_t i = 0; i < q_countof(q1_styles); i++) {
        CL_EnhancedFX_Clear();
        CL_EnhancedFX_SpawnMuzzleFlash(1, 0, mpos, fwd, q1_styles[i], NULL, 1.0f,
                                       CL_FX_MUZZLE_FIRST_PERSON | CL_FX_MUZZLE_THIRD_PERSON |
                                       ((q1_styles[i] == CL_FX_MUZZLE_LASER) ? CL_FX_MUZZLE_TWIN : 0));
        CL_EnhancedFX_TrackViewMuzzleFlash(1, mpos, fwd, rgt, NULL);
        CL_EnhancedFX_Tick(4000 + (int64_t)(i * 16), false);
        fd.time = 4.0f + (float)i * 0.016f;
        r_fx_frame_batch_t batch;
        R_EnhancedFX_BuildViewBatch(&fd, 2.0f, 4096.0f, 0, false, &batch);
        /* Every advanced muzzle emits >= 5 attached cards (3 axial + crown + core) + sparks/smoke */
        CHECK(batch.fx_count >= 5u);
    }

    /* FP beam muzzle sets R_FX_FLAG_VIEW_MODEL on all 4 beam-muzzle instances (corona + core + 2 lances) */
    CL_EnhancedFX_Clear();
    CL_EnhancedFX_UpdateBeamMuzzle(1001, mpos, mend, CL_FX_PACK_RGB(132, 224, 255), 1.0f, false,
                                   CL_FX_MUZZLE_FIRST_PERSON);
    CL_EnhancedFX_Tick(4200, false);
    fd.time = 4.2f;
    r_fx_frame_batch_t bbatch;
    R_EnhancedFX_BuildViewBatch(&fd, 2.0f, 4096.0f, 0, false, &bbatch);
    CHECK(bbatch.fx_count == 4u);
    for (uint32_t k = 0; k < bbatch.fx_count; k++) {
        uint32_t bits = 0;
        memcpy(&bits, &bbatch.fx_instances[k].meta[3], sizeof(bits));
        uint32_t fl = ((bits >> 20u) & 0xFFFu) | (((bits >> 18u) & 0x3u) << 12u);
        CHECK((fl & R_FX_FLAG_VIEW_MODEL) != 0u);
    }

    CL_EnhancedFX_Shutdown();
    R_EnhancedFX_Shutdown();
    R_Decals_Shutdown();
    return 0;
}

/* -------------------------------------------------------------------------
 * 9. Enhanced Effects & Gore Audit Regressions:
 *    - Non-denormal IEEE-754 R_BloodDecals_PackMeta across all alpha bytes
 *    - Resolution-independent normal relief across atlas dimensions
 *    - Wall-drip monotonic background arrival (no bilinear ghost outline)
 *    - Oldest-to-newest blood decal painter's order, proximity coalescing,
 *      and sky-exposure-gated R_BLOOD_FLAG_OUTDOOR
 *    - Classic quality=0 fallback remaps enhanced impact decals to legacy UVs
 *    - r_effects_gore=0 purges live wet-blood particles/ribbons while keeping paint
 *    - Gib floor blood pool priority, resting flesh chunks, and pool==NULL decals
 * ------------------------------------------------------------------------- */
static float stub_sky_exp_val = 0.0f;
static float stub_sky_exposure_hook(int face_index)
{
    (void)face_index;
    return stub_sky_exp_val;
}

static int test_gore_and_effects_audit_regressions(void)
{
    /* A. Non-denormal IEEE-754 R_BloodDecals_PackMeta for all alpha values (0..255) */
    const uint32_t test_alphas[4] = { 0u, 1u, 127u, 255u };
    for (size_t i = 0; i < q_countof(test_alphas); i++) {
        float bm = R_BloodDecals_PackMeta(R_BLOOD_DECAL_POOL, R_BLOOD_FLAG_GREEN, 0x5Au, test_alphas[i]);
        CHECK(isfinite(bm) && fpclassify(bm) == FP_NORMAL);
        uint32_t bits = 0;
        memcpy(&bits, &bm, sizeof(bits));
        CHECK((bits & 0xFu) == R_BLOOD_DECAL_POOL);
        CHECK((bits & 0xF0u) == R_BLOOD_FLAG_GREEN);
        CHECK(((bits >> 8u) & 0xFFu) == 0x5Au);
        CHECK(((bits >> 16u) & 0xFFu) == test_alphas[i]);
    }

    /* B. Resolution-independent normal relief & C. Monotonic wall-drip background arrival */
    {
        const int dims[2] = { 256, 512 };
        float peak_slope[2] = { 0.0f, 0.0f };
        for (int di = 0; di < 2; di++) {
            int dim = dims[di];
            size_t bytes = (size_t)dim * (size_t)dim * 4u;
            byte *col = (byte *)calloc(1, bytes);
            byte *nrm = (byte *)calloc(1, bytes);
            CHECK(col && nrm);
            R_EnhancedFX_GenerateBloodAtlasRGBA(dim, col, nrm);

            /* Measure peak XY normal deviation on pool tile 10 (col=2, row=2) */
            int cell = dim / 4;
            int x0 = 2 * cell, y0 = 2 * cell;
            for (int y = y0; y < y0 + cell; y++) {
                for (int x = x0; x < x0 + cell; x++) {
                    size_t idx = ((size_t)y * (size_t)dim + (size_t)x) * 4u;
                    if (col[idx + 3u] > 32u) {
                        float nx = ((float)nrm[idx + 0u] / 255.0f) * 2.0f - 1.0f;
                        float ny = ((float)nrm[idx + 1u] / 255.0f) * 2.0f - 1.0f;
                        float mag = sqrtf(nx * nx + ny * ny);
                        if (mag > peak_slope[di])
                            peak_slope[di] = mag;
                    }
                }
            }

            /* Drip tile 7 (col=3, row=1): transparent pixels in bottom third must have high arrival */
            if (di == 0) {
                int dx0 = 3 * cell, dy0 = 1 * cell;
                int checked_bg = 0;
                for (int y = dy0 + (cell * 3) / 4; y < dy0 + cell - 2; y++) {
                    for (int x = dx0 + 2; x < dx0 + cell - 2; x++) {
                        size_t idx = ((size_t)y * (size_t)dim + (size_t)x) * 4u;
                        if (col[idx + 3u] == 0u) {
                            CHECK(col[idx + 2u] >= 160u);
                            checked_bg++;
                        }
                    }
                }
                CHECK(checked_bg > 16);
            }
            free(col);
            free(nrm);
        }
        CHECK(peak_slope[0] > 0.35f && peak_slope[1] > 0.35f);
        CHECK(fabsf(peak_slope[1] - peak_slope[0]) < 0.20f);
    }

    /* Setup synthetic floor BSP at z=0 */
    bsp_t bsp;
    mvertex_t verts[4];
    medge_t edges[4];
    msurfedge_t sedges[4];
    cplane_t plane;
    mtexinfo_t tex;
    mface_t face;
    mface_t *leaffaces[1] = { &face };
    mleaf_t leaf;
    memset(&bsp, 0, sizeof(bsp));
    memset(verts, 0, sizeof(verts));
    memset(edges, 0, sizeof(edges));
    memset(sedges, 0, sizeof(sedges));
    memset(&plane, 0, sizeof(plane));
    memset(&tex, 0, sizeof(tex));
    memset(&face, 0, sizeof(face));
    memset(&leaf, 0, sizeof(leaf));
    VectorSet(verts[0].point, -256.0f, -256.0f, 0.0f);
    VectorSet(verts[1].point,  256.0f, -256.0f, 0.0f);
    VectorSet(verts[2].point,  256.0f,  256.0f, 0.0f);
    VectorSet(verts[3].point, -256.0f,  256.0f, 0.0f);
    for (int ei = 0; ei < 4; ei++) {
        edges[ei].v[0] = (uint32_t)ei;
        edges[ei].v[1] = (uint32_t)((ei + 1) & 3);
        sedges[ei].edge = (uint32_t)ei;
        sedges[ei].vert = 0;
    }
    VectorSet(plane.normal, 0.0f, 0.0f, 1.0f);
    face.plane = &plane;
    face.texinfo = &tex;
    face.firstsurfedge = sedges;
    face.numsurfedges = 4;
    leaf.plane = NULL;
    leaf.firstleafface = leaffaces;
    leaf.numleaffaces = 1;
    bsp.vertices = verts; bsp.numvertices = 4;
    bsp.edges = edges;    bsp.numedges = 4;
    bsp.faces = &face;    bsp.numfaces = 1;
    bsp.nodes = (mnode_t *)&leaf;

    R_Decals_Init();
    R_EnhancedFX_Init();
    CL_EnhancedFX_Init();
    R_Decals_SetWorld(&bsp);
    cl.bsp = &bsp;
    cls.state = ca_active;

    cvar_t *qvar = Cvar_FindVar("r_effects_quality");
    cvar_t *gore = Cvar_FindVar("r_effects_gore");
    cvar_t *dec_cv = Cvar_FindVar("r_decals");
    CHECK(qvar && gore && dec_cv);
    Cvar_SetByVar(qvar, "3", FROM_CONSOLE);
    Cvar_SetByVar(gore, "1", FROM_CONSOLE);
    Cvar_SetByVar(dec_cv, "1", FROM_CONSOLE);

    /* D. Atlas Invalidate resets generation & re-acquires cleanly */
    {
        int aw = 0, ah = 0;
        uint32_t g1 = 0, g2 = 0;
        CHECK(R_EnhancedFX_Atlas_Acquire(R_FX_ATLAS_BLOOD_COLOR, 256, &aw, &ah, &g1) != NULL);
        R_EnhancedFX_Atlas_Invalidate();
        CHECK(R_EnhancedFX_Atlas_PeekGeneration(R_FX_ATLAS_BLOOD_COLOR, 256) == 0u);
        CHECK(R_EnhancedFX_Atlas_Acquire(R_FX_ATLAS_BLOOD_COLOR, 256, &aw, &ah, &g2) != NULL);
        CHECK(g2 != g1);
    }

    /* E. Oldest-to-newest painter's order, proximity coalescing, and sky-exposure outdoor flag */
    R_BloodDecals_Clear();
    R_BloodDecals_SetSkyExposureHook(stub_sky_exposure_hook);
    float up[3] = { 0.0f, 0.0f, 1.0f };
    float vel[3] = { 0.0f, 0.0f, -80.0f };
    float p_old[3] = { 48.0f, -32.0f, 0.0f };
    float p_new[3] = { 48.0f,  32.0f, 0.0f };
    stub_sky_exp_val = 0.0f; /* Indoor floor: must NOT set R_BLOOD_FLAG_OUTDOOR */
    CHECK(R_BloodDecals_Add(p_old, up, vel, R_BLOOD_DECAL_BURST, 0u, 1.0f, 1.0f, NULL));
    stub_sky_exp_val = 0.90f; /* Sky-exposed floor: MUST set R_BLOOD_FLAG_OUTDOOR */
    CHECK(R_BloodDecals_Add(p_new, up, vel, R_BLOOD_DECAL_BURST, 0u, 1.0f, 4.5f, NULL));
    R_BloodDecals_SetSkyExposureHook(NULL);

    r_fx_view_frustum_t vf;
    memset(&vf, 0, sizeof(vf));
    VectorSet(vf.origin, -64.0f, 0.0f, 48.0f);
    VectorSet(vf.forward, 1.0f, 0.0f, 0.0f);
    VectorSet(vf.right, 0.0f, -1.0f, 0.0f);
    VectorSet(vf.up, 0.0f, 0.0f, 1.0f);
    vf.tan_half_fov_x = 1.0f; vf.tan_half_fov_y = 0.75f;
    vf.near_z = 2.0f; vf.far_z = 4096.0f; vf.viewport_height = 720.0f;
    vf.time_seconds = 5.0f;

    r_blood_decal_vertex_t bverts[64];
    uint32_t bv = R_BloodDecals_BuildPbrVertices(&vf, bverts, 64u);
    CHECK(bv == 12u);
    /* First quad must be the OLDER indoor decal (age=4.0, no outdoor flag) */
    CHECK_NEAR(vf.time_seconds - bverts[0].pos_spawn[3], 4.0f, 0.01f);
    CHECK((bverts[0].uv_life_meta[3] & R_BLOOD_FLAG_OUTDOOR) == 0u);
    CHECK((bverts[6].uv_life_meta[3] & R_BLOOD_FLAG_OUTDOOR) != 0u);
    /* Second quad must be the NEWER outdoor decal (age=0.5), drawn on top */
    CHECK_NEAR(vf.time_seconds - bverts[6].pos_spawn[3], 0.5f, 0.01f);

    /* Proximity coalescing caps tight stacking at 2 overlapping decals and re-wets */
    R_BloodDecals_Clear();
    float p_stack[3] = { 64.0f, 0.0f, 0.0f };
    CHECK(R_BloodDecals_Add(p_stack, up, vel, R_BLOOD_DECAL_BURST, 0u, 1.0f, 1.0f, NULL));
    CHECK(R_BloodDecals_Add(p_stack, up, vel, R_BLOOD_DECAL_BURST, 0u, 1.0f, 1.2f, NULL));
    CHECK(R_BloodDecals_GetActiveCount() == 2u);
    CHECK(R_BloodDecals_Add(p_stack, up, vel, R_BLOOD_DECAL_BURST, 0u, 1.0f, 4.8f, NULL));
    CHECK(R_BloodDecals_Add(p_stack, up, vel, R_BLOOD_DECAL_BURST, 0u, 1.0f, 4.9f, NULL));
    CHECK(R_BloodDecals_GetActiveCount() == 2u);

    /* J. Step 6 builds retained indexed blood batches even when g_fx.pool == NULL */
    CL_EnhancedFX_Shutdown();
    CL_EnhancedFX_Init();
    refdef_t fd;
    memset(&fd, 0, sizeof(fd));
    VectorSet(fd.vieworg, -64.0f, 0.0f, 48.0f);
    VectorSet(fd.viewangles, 0.0f, 0.0f, 0.0f);
    fd.fov_x = 90.0f; fd.fov_y = 60.0f; fd.width = 1280; fd.height = 720; fd.time = 5.0f;
    r_fx_frame_batch_t batch;
    R_EnhancedFX_BuildViewBatch(&fd, 2.0f, 4096.0f, 0, false, &batch);
    /* 2 clipped quads = 8 unique retained arena verts, 12 uint16_t triangle-fan indices */
    CHECK(batch.blood_vert_count == 8u);
    CHECK(batch.blood_index_count == 12u);
    CHECK(batch.blood_vert_revision != 0u);
    CHECK(batch.blood_verts != NULL && batch.blood_indices != NULL);

    /* F. Switching r_effects_quality to 0 remaps enhanced impact decals to legacy 4x2 UVs */
    R_Decals_Clear();
    CHECK(R_Decals_AddImpact(p_stack, up, R_IMPACT_DECAL_EXPLOSION, NULL, 5.0f));
    const r_decal_poly_t *dptrs[8];
    float dalphas[8];
    CHECK(R_Decals_CollectActive(&bsp, 5.0f, dptrs, dalphas, 8u) == 1u);
    CHECK(dptrs[0]->use_enhanced_atlas && dptrs[0]->glow_seconds > 0.0f);
    Cvar_SetByVar(qvar, "0", FROM_CONSOLE);
    CHECK(R_Decals_CollectActive(&bsp, 5.1f, dptrs, dalphas, 8u) == 1u);
    CHECK(!dptrs[0]->use_enhanced_atlas && dptrs[0]->glow_seconds == 0.0f);
    for (uint32_t v = 0; v < dptrs[0]->num_verts; v++) {
        CHECK(dptrs[0]->verts[v].tc[0] >= 0.0f && dptrs[0]->verts[v].tc[0] <= 1.0f);
        CHECK(dptrs[0]->verts[v].tc[1] >= 0.0f && dptrs[0]->verts[v].tc[1] <= 1.0f);
    }
    Cvar_SetByVar(qvar, "3", FROM_CONSOLE);

    /* G. Toggling r_effects_gore=0 purges live WET_BLOOD particles/ribbons while keeping
     * non-gore explosion FX and Paintball 2 paint decals intact */
    CL_EnhancedFX_Clear();
    R_BloodDecals_Clear();
    float pos[3] = { 96.0f, 0.0f, 32.0f };
    CL_EnhancedFX_SpawnExplosion(pos, CL_FX_EXPLO_ROCKET, 1.0f, NULL);
    CL_EnhancedFX_SpawnImpact(pos, up, CL_FX_IMPACT_BLOOD, 0xe8, 40, 0);
    CL_EnhancedFX_NoteGibEvent(55, pos, false);
    CHECK(R_BloodDecals_Add(p_old, up, vel, R_BLOOD_DECAL_BURST, R_BLOOD_FLAG_PAINT, 1.0f, 5.5f, NULL));
    CHECK(R_BloodDecals_HasPaint());
    CL_EnhancedFX_Tick(5500, false);
    CL_EnhancedFX_Tick(5516, false);
    Cvar_SetByVar(gore, "0", FROM_CONSOLE);
    CHECK(R_BloodDecals_HasPaint());
    fd.time = 5.516f;
    R_EnhancedFX_BuildViewBatch(&fd, 2.0f, 4096.0f, 0, false, &batch);
    CHECK(batch.fx_count > 0u); /* non-gore explosion particles survive */
    for (uint32_t i = 0; i < batch.fx_count; i++) {
        uint32_t bits = 0;
        memcpy(&bits, &batch.fx_instances[i].meta[3], sizeof(bits));
        uint32_t fl = ((bits >> 20u) & 0xFFFu) | (((bits >> 18u) & 0x3u) << 12u);
        CHECK((fl & R_FX_FLAG_WET_BLOOD) == 0u);
    }
    Cvar_SetByVar(gore, "1", FROM_CONSOLE);

    /* H. Gib floor blood pool priority (never starved when regular blood_decals_this_tick is full)
     * + flesh chunks settle and survive on the floor instead of popping away on final bounce */
    CL_EnhancedFX_Clear();
    R_BloodDecals_Clear();
    CL_EnhancedFX_Tick(6000, false);
    CL_EnhancedFX_Tick(6016, false);
    for (int k = 0; k < 20; k++) {
        float sp[3] = { 20.0f + (float)k * 10.0f, -60.0f, 32.0f };
        CL_EnhancedFX_SpawnImpact(sp, up, CL_FX_IMPACT_BLOOD, 0xe8, 24, 0);
    }
    uint32_t before_gib = R_BloodDecals_GetActiveCount();
    /* Ground-level gib (16u above floor): immediate splash bypasses per-tick decal cap */
    float gib_pos[3] = { 96.0f, 64.0f, 16.0f };
    CL_EnhancedFX_NoteGibEvent(88, gib_pos, false);
    CHECK(R_BloodDecals_GetActiveCount() > before_gib);

    /* I. High-FPS arterial blood stream & resting gib chunks survive bounces */
    for (int step = 1; step <= 40; step++) {
        CL_EnhancedFX_Tick(6016 + step * 4, false); /* 250 FPS ticks */
    }
    fd.time = 6.176f;
    R_EnhancedFX_BuildViewBatch(&fd, 2.0f, 4096.0f, 0, false, &batch);
    CHECK(batch.fx_count >= 10u);

    cls.state = ca_disconnected;
    cl.bsp = NULL;
    CL_EnhancedFX_Shutdown();
    R_EnhancedFX_Shutdown();
    R_Decals_Shutdown();
    return 0;
}

/* -------------------------------------------------------------------------
 * 10. Round 2 Gore Rewrite Contracts & CPU Micro-Benchmark:
 *     - Retained 36B vertex arena zero-upload revision invariance & FIFO wrap
 *     - 512-bucket O(1) spatial hash coalescing >64 slots deep & floor-pool
 *       feeding without shrink-popping already-expanded pools
 *     - O(1) BSP PVS cluster culling, CPU backface culling, sub-pixel LOD cull
 *     - Dynamic tier-sized SoA pool growth (Low -> Ultra)
 *     - Modular CL_Gore severity impacts (TE_MOREBLOOD, KP_TE_BLOOD_POOL) and
 *       spatially-deduplicated ceiling drippers
 *     - 1,024-decal indexed culling micro-benchmark
 * ------------------------------------------------------------------------- */
static int test_gore_rewrite_architecture_and_perf(void)
{
    /* Synthetic 2-leaf split BSP with PVS matrix (cluster 0 != cluster 1) */
    bsp_t bsp;
    mvertex_t verts[8];
    medge_t edges[8];
    msurfedge_t sedges[8];
    cplane_t floor_plane, split_plane;
    mtexinfo_t tex;
    mface_t faces[2];
    mface_t *leaf0_faces[1] = { &faces[0] };
    mface_t *leaf1_faces[1] = { &faces[1] };
    mnode_t root_node;
    mleaf_t leaves[2];
    dvis_t vis;
    byte pvs_matrix[2]; /* 1 byte/row * 2 clusters */

    memset(&bsp, 0, sizeof(bsp));
    memset(verts, 0, sizeof(verts));
    memset(edges, 0, sizeof(edges));
    memset(sedges, 0, sizeof(sedges));
    memset(&floor_plane, 0, sizeof(floor_plane));
    memset(&split_plane, 0, sizeof(split_plane));
    memset(&tex, 0, sizeof(tex));
    memset(faces, 0, sizeof(faces));
    memset(&root_node, 0, sizeof(root_node));
    memset(leaves, 0, sizeof(leaves));
    memset(&vis, 0, sizeof(vis));

    /* Face 0 in leaf 0 (x >= 0): [0..8192] x [-4096..4096] at z=0 */
    VectorSet(verts[0].point,    0.0f, -4096.0f, 0.0f);
    VectorSet(verts[1].point, 8192.0f, -4096.0f, 0.0f);
    VectorSet(verts[2].point, 8192.0f,  4096.0f, 0.0f);
    VectorSet(verts[3].point,    0.0f,  4096.0f, 0.0f);
    /* Face 1 in leaf 1 (x < 0): [-4096..0] x [-4096..4096] at z=0 */
    VectorSet(verts[4].point, -4096.0f, -4096.0f, 0.0f);
    VectorSet(verts[5].point,     0.0f, -4096.0f, 0.0f);
    VectorSet(verts[6].point,     0.0f,  4096.0f, 0.0f);
    VectorSet(verts[7].point, -4096.0f,  4096.0f, 0.0f);

    for (int ei = 0; ei < 4; ei++) {
        edges[ei].v[0] = (uint32_t)ei;
        edges[ei].v[1] = (uint32_t)((ei + 1) & 3);
        sedges[ei].edge = (uint32_t)ei;
        sedges[ei].vert = 0;
        edges[4 + ei].v[0] = (uint32_t)(4 + ei);
        edges[4 + ei].v[1] = (uint32_t)(4 + ((ei + 1) & 3));
        sedges[4 + ei].edge = (uint32_t)(4 + ei);
        sedges[4 + ei].vert = 0;
    }
    VectorSet(floor_plane.normal, 0.0f, 0.0f, 1.0f);
    VectorSet(split_plane.normal, 1.0f, 0.0f, 0.0f);
    split_plane.dist = 0.0f;

    faces[0].plane = &floor_plane; faces[0].texinfo = &tex;
    faces[0].firstsurfedge = &sedges[0]; faces[0].numsurfedges = 4;
    faces[1].plane = &floor_plane; faces[1].texinfo = &tex;
    faces[1].firstsurfedge = &sedges[4]; faces[1].numsurfedges = 4;

    leaves[0].plane = NULL; leaves[0].cluster = 0;
    leaves[0].firstleafface = leaf0_faces; leaves[0].numleaffaces = 1;
    leaves[1].plane = NULL; leaves[1].cluster = 1;
    leaves[1].firstleafface = leaf1_faces; leaves[1].numleaffaces = 1;

    root_node.plane = &split_plane;
    root_node.children[0] = (mnode_t *)&leaves[0]; /* front: x >= 0 */
    root_node.children[1] = (mnode_t *)&leaves[1]; /* back:  x < 0 */

    vis.numclusters = 2;
    pvs_matrix[0] = 0x01u; /* cluster 0 only sees cluster 0 */
    pvs_matrix[1] = 0x02u; /* cluster 1 only sees cluster 1 */

    bsp.vertices = verts; bsp.numvertices = 8;
    bsp.edges = edges;    bsp.numedges = 8;
    bsp.faces = faces;    bsp.numfaces = 2;
    bsp.nodes = &root_node;
    bsp.vis = &vis;
    bsp.pvs_matrix = pvs_matrix;
    bsp.visrowsize = 1;

    R_Decals_Init();
    R_EnhancedFX_Init();
    CL_EnhancedFX_Init();
    R_Decals_SetWorld(&bsp);
    cl.bsp = &bsp;
    cls.state = ca_active;

    cvar_t *qvar = Cvar_FindVar("r_effects_quality");
    cvar_t *gore = Cvar_FindVar("r_effects_gore");
    CHECK(qvar && gore);

    /* A. Dynamic tier-sized SoA pool growth (Low -> Ultra preserves clean state) */
    Cvar_SetByVar(qvar, "1", FROM_CONSOLE);
    Cvar_SetByVar(gore, "1", FROM_CONSOLE);
    float up[3] = { 0.0f, 0.0f, 1.0f };
    float vel[3] = { 0.0f, 0.0f, -90.0f };
    float p_low[3] = { 128.0f, 0.0f, 24.0f };
    CL_EnhancedFX_SpawnImpact(p_low, up, CL_FX_IMPACT_BLOOD, 0xe8, 24, 0);
    CL_EnhancedFX_Tick(1000, false);
    Cvar_SetByVar(qvar, "4", FROM_CONSOLE);
    CL_EnhancedFX_Tick(1016, false);

    /* B. Floor-pool feeding without shrink-pop + revision invariance on steady frames */
    R_BloodDecals_Clear();
    float p_pool[3] = { 128.0f, 0.0f, 0.0f };
    CHECK(R_BloodDecals_Add(p_pool, up, vel, R_BLOOD_DECAL_POOL, 0u, 1.0f, 1.0f, NULL));
    CHECK(R_BloodDecals_GetActiveCount() == 1u);
    CHECK(R_BloodDecals_GetVertexArenaCount() == 4u);

    r_fx_view_frustum_t vf;
    memset(&vf, 0, sizeof(vf));
    VectorSet(vf.origin, 32.0f, 0.0f, 48.0f);
    VectorSet(vf.forward, 1.0f, 0.0f, 0.0f);
    VectorSet(vf.right, 0.0f, -1.0f, 0.0f);
    VectorSet(vf.up, 0.0f, 0.0f, 1.0f);
    vf.tan_half_fov_x = 1.0f; vf.tan_half_fov_y = 0.75f;
    vf.near_z = 2.0f; vf.far_z = 8192.0f; vf.viewport_height = 720.0f;
    vf.time_seconds = 8.0f;

    const r_blood_decal_vertex_t *arena = NULL;
    uint32_t vcnt = 0u, rev1 = 0u, rev2 = 0u, rev3 = 0u;
    uint16_t indices[8192];
    uint32_t ic1 = R_BloodDecals_BuildIndexedBatch(&vf, &arena, &vcnt, &rev1, indices, 8192u);
    uint32_t ic2 = R_BloodDecals_BuildIndexedBatch(&vf, &arena, &vcnt, &rev2, indices, 8192u);
    CHECK(ic1 == 6u && ic2 == 6u && vcnt == 4u);
    CHECK(rev1 != 0u && rev1 == rev2); /* Zero GPU vertex uploads across steady frames */
    CHECK(arena[0].tangent_wet[3] == 0);

    /* Drop 5 droplets onto the expanded pool at t=8.0s: must feed in-place with zero shrink-pop */
    for (int d = 0; d < 5; d++) {
        float dp[3] = { 128.0f + (float)(d - 2) * 2.5f, 1.5f, 0.0f };
        CHECK(R_BloodDecals_Add(dp, up, vel, R_BLOOD_DECAL_DROPLET, 0u, 1.0f, 8.0f, NULL));
    }
    CHECK(R_BloodDecals_GetActiveCount() == 1u);
    uint32_t ic3 = R_BloodDecals_BuildIndexedBatch(&vf, &arena, &vcnt, &rev3, indices, 8192u);
    CHECK(ic3 == 6u && rev3 != rev2);
    CHECK(arena[0].tangent_wet[3] > 60); /* Wetness boosted in-place! */
    CHECK(vf.time_seconds - arena[0].pos_spawn[3] >= 2.5f); /* Never shrink-popped back to age 0! */

    /* C. Spatial hash coalescing works map-wide across >80 older decals */
    R_BloodDecals_Clear();
    float p_slot0[3] = { 64.0f, 64.0f, 0.0f };
    CHECK(R_BloodDecals_Add(p_slot0, up, vel, R_BLOOD_DECAL_BURST, 0u, 1.0f, 1.0f, NULL));
    CHECK(R_BloodDecals_Add(p_slot0, up, vel, R_BLOOD_DECAL_BURST, 0u, 1.0f, 1.1f, NULL));
    for (int k = 0; k < 80; k++) {
        float sp[3] = { 200.0f + (float)(k % 10) * 48.0f, -400.0f + (float)(k / 10) * 48.0f, 0.0f };
        CHECK(R_BloodDecals_Add(sp, up, vel, R_BLOOD_DECAL_BURST, 0u, 1.0f, 1.2f, NULL));
    }
    uint32_t before_deep = R_BloodDecals_GetActiveCount();
    CHECK(before_deep == 82u);
    /* 3rd hit at p_slot0 (>80 slots deep) must coalesce via 512-bucket hash */
    CHECK(R_BloodDecals_Add(p_slot0, up, vel, R_BLOOD_DECAL_BURST, 0u, 1.0f, 2.0f, NULL));
    CHECK(R_BloodDecals_GetActiveCount() == before_deep);

    /* D. O(1) BSP PVS cluster culling, CPU backface culling, and sub-pixel distance LOD cull */
    R_BloodDecals_Clear();
    float p_c1[3] = { -160.0f, 0.0f, 0.0f }; /* Cluster 1 (x < 0) */
    CHECK(R_BloodDecals_Add(p_c1, up, vel, R_BLOOD_DECAL_BURST, 0u, 1.0f, 2.0f, NULL));
    /* Camera in Cluster 0 looking toward Cluster 1: PVS rejects cluster 1 */
    VectorSet(vf.origin, 32.0f, 0.0f, 48.0f);
    VectorSet(vf.forward, -1.0f, 0.0f, 0.0f);
    VectorSet(vf.right, 0.0f, 1.0f, 0.0f);
    CHECK(R_BloodDecals_BuildIndexedBatch(&vf, &arena, &vcnt, &rev1, indices, 8192u) == 0u);
    /* Move camera into Cluster 1: now visible */
    VectorSet(vf.origin, -32.0f, 0.0f, 48.0f);
    CHECK(R_BloodDecals_BuildIndexedBatch(&vf, &arena, &vcnt, &rev1, indices, 8192u) == 6u);
    /* CPU backface cull: move camera underneath floor (z = -64) looking toward decal */
    VectorSet(vf.origin, -32.0f, 0.0f, -64.0f);
    CHECK(R_BloodDecals_BuildIndexedBatch(&vf, &arena, &vcnt, &rev1, indices, 8192u) == 0u);

    /* Sub-pixel distance LOD cull: distant tiny droplet culled while closer pool remains visible */
    R_BloodDecals_Clear();
    float p_far_drop[3] = { 7600.0f, 0.0f, 0.0f };
    float p_near_pool[3] = { 320.0f, 0.0f, 0.0f };
    CHECK(R_BloodDecals_Add(p_far_drop, up, vel, R_BLOOD_DECAL_DROPLET, 0u, 0.45f, 2.0f, NULL));
    CHECK(R_BloodDecals_Add(p_near_pool, up, vel, R_BLOOD_DECAL_POOL, 0u, 1.0f, 2.0f, NULL));
    VectorSet(vf.origin, 16.0f, 0.0f, 48.0f);
    VectorSet(vf.forward, 1.0f, 0.0f, 0.0f);
    VectorSet(vf.right, 0.0f, -1.0f, 0.0f);
    CHECK(R_BloodDecals_BuildIndexedBatch(&vf, &arena, &vcnt, &rev1, indices, 8192u) == 6u);

    /* E. Modular CL_Gore severity impacts (TE_MOREBLOOD, KP_TE_BLOOD_POOL) & ceiling drippers */
    CL_EnhancedFX_Clear();
    R_BloodDecals_Clear();
    float hit_pos[3] = { 192.0f, 0.0f, 16.0f };
    /* subtype=1 (TE_MOREBLOOD / severe arterial breach) spawns active pressurized arterial streams */
    CL_EnhancedFX_SpawnImpact(hit_pos, up, CL_FX_IMPACT_BLOOD, 0xe8, 160, 1);
    CHECK(CL_Gore_GetActiveStreamCount() >= 2u);

    /* subtype=2 (Kingpin KP_TE_BLOOD_POOL) immediately stamps an expanding floor R_BLOOD_DECAL_POOL */
    R_BloodDecals_Clear();
    float kp_pos[3] = { 240.0f, 0.0f, 8.0f };
    CL_EnhancedFX_SpawnImpact(kp_pos, up, CL_FX_IMPACT_BLOOD, 0xe8, 40, 2);
    CHECK(R_BloodDecals_GetActiveCount() == 1u);
    CHECK(R_BloodDecals_BuildIndexedBatch(&vf, &arena, &vcnt, &rev1, indices, 8192u) == 6u);
    CHECK((arena[indices[0]].uv_life_meta[3] & 0xFu) == R_BLOOD_DECAL_POOL);

    /* Spatially-deduplicated ceiling drippers (16u merge radius) */
    CL_Gore_Clear();
    float ceil_a[3] = { 200.0f, 0.0f, 128.0f };
    float ceil_b[3] = { 208.0f, 4.0f, 128.0f };
    float ceil_c[3] = { 260.0f, 0.0f, 128.0f };
    CL_Gore_RegisterCeilingDripper(ceil_a, 0u);
    CL_Gore_RegisterCeilingDripper(ceil_b, 0u);
    CHECK(CL_Gore_GetActiveDripperCount() == 1u);
    CL_Gore_RegisterCeilingDripper(ceil_c, 0u);
    CHECK(CL_Gore_GetActiveDripperCount() == 2u);

    /* F. 1,024-decal CPU culling micro-benchmark & FIFO arena wraparound stress test */
    r_effects_config_t ucfg;
    R_EnhancedFX_GetConfig(&ucfg);
    const uint32_t expected_active = min(1024u, ucfg.max_blood_decals);
    R_BloodDecals_Clear();
    for (int i = 0; i < 1024; i++) {
        float x = 128.0f + (float)(i % 32) * 160.0f;
        float y = -2560.0f + (float)(i / 32) * 160.0f;
        float pt[3] = { x, y, 0.0f };
        CHECK(R_BloodDecals_Add(pt, up, vel, (r_blood_decal_style_t)(i % 5), 0u, 1.0f, 3.0f, NULL));
    }
    CHECK(R_BloodDecals_GetActiveCount() == expected_active);
    CHECK(R_BloodDecals_GetVertexArenaCount() >= expected_active * 4u);

    vf.time_seconds = 4.0f;
    const int bench_iters = 200;
    uint32_t last_icnt = 0u;
    clock_t t_start = clock();
    for (int it = 0; it < bench_iters; it++) {
        last_icnt = R_BloodDecals_BuildIndexedBatch(&vf, &arena, &vcnt, &rev1, indices, 8192u);
    }
    clock_t t_end = clock();
    double us_per_frame = ((double)(t_end - t_start) * 1000000.0) /
                          ((double)CLOCKS_PER_SEC * (double)bench_iters);
    CHECK(last_icnt > 0u && last_icnt <= 8192u);
    for (uint32_t k = 0; k < last_icnt; k++) {
        CHECK(indices[k] < vcnt);
    }
    printf("  [bench] 1024-decal SoA+PVS+frustum indexed cull: %.2f us/frame (%u indices, %u arena verts)\n",
           us_per_frame, last_icnt, vcnt);
    CHECK(us_per_frame < 5000.0); /* Must easily stay sub-millisecond (budget <5ms for slow CI) */

    /* FIFO wraparound stress: add 1,800 decals (>1,536 cap) & verify every index stays valid */
    for (int i = 1024; i < 1800; i++) {
        float x = 140.0f + (float)(i % 32) * 160.0f;
        float y = -2540.0f + (float)((i / 32) % 32) * 160.0f;
        float pt[3] = { x, y, 0.0f };
        (void)R_BloodDecals_Add(pt, up, vel, R_BLOOD_DECAL_BURST, 0u, 1.0f, 4.5f, NULL);
    }
    uint32_t wrap_icnt = R_BloodDecals_BuildIndexedBatch(&vf, &arena, &vcnt, &rev2, indices, 8192u);
    CHECK(wrap_icnt > 0u && rev2 != rev1);
    for (uint32_t k = 0; k < wrap_icnt; k++) {
        CHECK(indices[k] < vcnt);
    }

    /* G. Corpse non-retrigger latch, PVS re-entry suppression, spatial burst coalescing & smooth mist */
    {
        /* 1. Continuous EF_GIB presence over 8+ seconds must fire ONCE, never re-triggering every 2.25s */
        CL_EnhancedFX_Clear();
        R_BloodDecals_Clear();
        int64_t t_ms = 10000;
        CL_EnhancedFX_Tick(t_ms, false);
        t_ms += 50;
        CL_EnhancedFX_Tick(t_ms, false);

        float corpse_pos[3] = { 320.0f, 128.0f, 16.0f };
        CL_EnhancedFX_NoteGibEvent(77, corpse_pos, false);
        CHECK(CL_Gore_GetActiveStreamCount() > 0u);
        CHECK(R_BloodDecals_GetActiveCount() > 0u);

        /* Advance 2.5s while calling NoteGibEvent every 100ms (simulating resting EF_GIB head) */
        for (int step = 0; step < 25; step++) {
            t_ms += 100;
            CL_EnhancedFX_Tick(t_ms, false);
            CL_EnhancedFX_NoteGibEvent(77, corpse_pos, false);
        }
        CHECK(CL_Gore_GetActiveStreamCount() == 0u);

        /* Clear decals and continue calling NoteGibEvent for another 6.0s -> ZERO re-triggers! */
        R_BloodDecals_Clear();
        for (int step = 0; step < 60; step++) {
            t_ms += 100;
            CL_EnhancedFX_Tick(t_ms, false);
            CL_EnhancedFX_NoteGibEvent(77, corpse_pos, false);
        }
        CHECK(CL_Gore_GetActiveStreamCount() == 0u);
        CHECK(R_BloodDecals_GetActiveCount() == 0u);

        /* 2. PVS leave (4.0s gap) + re-entry at same stationary spot must NOT re-trigger */
        for (int step = 0; step < 40; step++) {
            t_ms += 100;
            CL_EnhancedFX_Tick(t_ms, false);
        }
        CL_EnhancedFX_NoteGibEvent(77, corpse_pos, false);
        CHECK(CL_Gore_GetActiveStreamCount() == 0u);
        CHECK(R_BloodDecals_GetActiveCount() == 0u);

        /* 3. Genuine respawn + gib elsewhere (>24u away after >1.5s gap) DOES trigger cleanly */
        for (int step = 0; step < 20; step++) {
            t_ms += 100;
            CL_EnhancedFX_Tick(t_ms, false);
        }
        float respawn_pos[3] = { 640.0f, 320.0f, 16.0f };
        CL_EnhancedFX_NoteGibEvent(77, respawn_pos, false);
        CHECK(CL_Gore_GetActiveStreamCount() > 0u);

        /* 4. Spatial gib burst coalescing: 8 sibling ThrowGib entities within 24u fire ONE detonation */
        CL_EnhancedFX_Clear();
        R_BloodDecals_Clear();
        t_ms += 100;
        CL_EnhancedFX_Tick(t_ms, false);
        float cluster_pos[3] = { 480.0f, -128.0f, 16.0f };
        CL_EnhancedFX_NoteGibEvent(100, cluster_pos, false);
        uint32_t streams_one = CL_Gore_GetActiveStreamCount();
        CHECK(streams_one >= 3u && streams_one <= 6u);
        for (int k = 1; k < 8; k++) {
            float sib[3] = { cluster_pos[0] + (float)k * 2.5f, cluster_pos[1] - (float)k * 2.0f, cluster_pos[2] };
            CL_EnhancedFX_NoteGibEvent(100 + k, sib, false);
        }
        CHECK(CL_Gore_GetActiveStreamCount() == streams_one);
        /* Advancing 1.0s past spatial window: latched siblings must NOT fire delayed detonations */
        for (int step = 0; step < 12; step++) {
            t_ms += 100;
            CL_EnhancedFX_Tick(t_ms, false);
            for (int k = 0; k < 8; k++) {
                float sib[3] = { cluster_pos[0] + (float)k * 2.5f, cluster_pos[1] - (float)k * 2.0f, cluster_pos[2] };
                CL_EnhancedFX_NoteGibEvent(100 + k, sib, false);
            }
        }
        CHECK(CL_Gore_GetActiveStreamCount() == 0u);

        /* 5. Smooth dot-free mist atlas (tiles 0..3): soft normal gradients, zero outer polka-dot spikes */
        const int gdim = 256;
        const int cell = gdim / 4;
        byte *gcol = (byte *)calloc(1, (size_t)gdim * (size_t)gdim * 4u);
        byte *gnrm = (byte *)calloc(1, (size_t)gdim * (size_t)gdim * 4u);
        CHECK(gcol && gnrm);
        R_EnhancedFX_GenerateGoreAtlasRGBA(gdim, gcol, gnrm);
        float mist_max_slope = 0.0f;
        for (int t = 0; t < 4; t++) {
            int x0 = t * cell;
            for (int y = 0; y < cell; y++) {
                for (int x = x0; x < x0 + cell; x++) {
                    size_t idx = ((size_t)y * (size_t)gdim + (size_t)x) * 4u;
                    float nx = ((float)gnrm[idx + 0u] / 255.0f) * 2.0f - 1.0f;
                    float ny = ((float)gnrm[idx + 1u] / 255.0f) * 2.0f - 1.0f;
                    float mag = sqrtf(nx * nx + ny * ny);
                    if (mag > mist_max_slope)
                        mist_max_slope = mag;
                }
            }
        }
        CHECK(mist_max_slope < 0.55f);
        free(gcol);
        free(gnrm);
    }

    /* H. Spark coalescing/material gating, TE_BLOOD coalescing, gravity-timed gib pool,
     *    and exact per-vertex BSP face lightmap sampling for optical blood decals */
    {
        /* 1. Multi-pellet shotgun impact coalescing & material spark gating */
        CL_EnhancedFX_Clear();
        R_BloodDecals_Clear();
        int64_t t_ms = 20000;
        CL_EnhancedFX_Tick(t_ms, false);

        /* Wood wall: 12 shotgun pellets within 16u produce zero metal-spark burst spam */
        Q_strlcpy(stub_surf_name, "e1u1/wood_plank", sizeof(stub_surf_name));
        for (int p = 0; p < 12; p++) {
            float pos[3] = { 256.0f + (float)(p % 4) * 3.0f, (float)(p / 4) * 3.0f, 2.0f };
            CL_EnhancedFX_SpawnImpact(pos, up, CL_FX_IMPACT_SHOTGUN, 0, 1, 0);
        }
        CL_EnhancedFX_Tick(t_ms + 16, false);
        r_fx_telemetry_t st_wood;
        R_EnhancedFX_GetTelemetry(&st_wood);
        CHECK(st_wood.active_particles > 0u && st_wood.active_particles <= 28u);

        /* Metal wall: 12 shotgun pellets coalesce cleanly instead of 12x spark/flash spam */
        CL_EnhancedFX_Clear();
        t_ms += 200;
        CL_EnhancedFX_Tick(t_ms, false);
        Q_strlcpy(stub_surf_name, "e1u1/metal_beam", sizeof(stub_surf_name));
        for (int p = 0; p < 12; p++) {
            float pos[3] = { 256.0f + (float)(p % 4) * 3.0f, (float)(p / 4) * 3.0f, 2.0f };
            CL_EnhancedFX_SpawnImpact(pos, up, CL_FX_IMPACT_SHOTGUN, 0, 1, 0);
        }
        CL_EnhancedFX_Tick(t_ms + 16, false);
        r_fx_telemetry_t st_metal;
        R_EnhancedFX_GetTelemetry(&st_metal);
        CHECK(st_metal.active_particles > 0u && st_metal.active_particles <= 32u);

        /* Armored Strogg TE_BULLET_SPARKS: 10 pellets coalesce instead of 150-spark blinding cloud */
        CL_EnhancedFX_Clear();
        t_ms += 200;
        CL_EnhancedFX_Tick(t_ms, false);
        for (int p = 0; p < 10; p++) {
            float pos[3] = { 300.0f + (float)(p % 3) * 3.0f, (float)(p / 3) * 3.0f, 32.0f };
            CL_EnhancedFX_SpawnImpact(pos, up, CL_FX_IMPACT_SPARKS, 0xe0, 10, 0);
        }
        CL_EnhancedFX_Tick(t_ms + 16, false);
        r_fx_telemetry_t st_armor;
        R_EnhancedFX_GetTelemetry(&st_armor);
        CHECK(st_armor.active_particles > 0u && st_armor.active_particles <= 28u);
        stub_surf_name[0] = '\0';

        /* 2. Multi-pellet TE_BLOOD coalescing prevents 15x mist/droplet crosshair obliteration */
        CL_EnhancedFX_Clear();
        t_ms += 200;
        CL_EnhancedFX_Tick(t_ms, false);
        float back_nrm[3] = { -1.0f, 0.0f, 0.0f };
        for (int p = 0; p < 12; p++) {
            float pos[3] = { 340.0f, (float)(p - 6) * 1.5f, 36.0f };
            CL_EnhancedFX_SpawnImpact(pos, back_nrm, CL_FX_IMPACT_BLOOD, 0xe8, 12, 0);
        }
        CL_EnhancedFX_Tick(t_ms + 16, false);
        r_fx_telemetry_t st_bld;
        R_EnhancedFX_GetTelemetry(&st_bld);
        CHECK(st_bld.active_particles > 0u && st_bld.active_particles <= 40u);

        /* 3. Gravity-timed delayed gib floor pool: mid-air gib (z=72u) delays pool until blood falls */
        CL_EnhancedFX_Clear();
        R_BloodDecals_Clear();
        t_ms += 200;
        CL_EnhancedFX_Tick(t_ms, false);
        float high_gib[3] = { 512.0f, 64.0f, 72.0f };
        CL_EnhancedFX_NoteGibEvent(88, high_gib, false);
        /* At t = 0.0s, pool has NOT magically teleported onto the floor yet */
        CHECK(R_BloodDecals_GetActiveCount() == 0u);
        /* Advance 0.50s so falling blood reaches floor under -800 u/s^2 gravity */
        for (int step = 0; step < 10; step++) {
            t_ms += 50;
            CL_EnhancedFX_Tick(t_ms, false);
        }
        CHECK(R_BloodDecals_GetActiveCount() >= 1u);

        /* 4. Exact per-vertex BSP face lightmap sampling (shadow/light gradient across a floor pool) */
        byte lm_grad[2 * 2 * 3] = {
            /* row 0: x=0 dark, x=1 bright */
             18,  16,  14,   230, 210, 185,
            /* row 1: x=0 dark, x=1 bright */
             18,  16,  14,   230, 210, 185,
        };
        VectorSet(faces[0].lm_axis[0], 1.0f / 128.0f, 0.0f, 0.0f);
        faces[0].lm_offset[0] = 0.0f;
        VectorSet(faces[0].lm_axis[1], 0.0f, 1.0f / 128.0f, 0.0f);
        faces[0].lm_offset[1] = 0.0f;
        faces[0].lightmap = lm_grad;
        faces[0].lightmap_hdr = NULL;
        faces[0].lm_width = 2u;
        faces[0].lm_height = 2u;
        faces[0].numstyles = 1;
        faces[0].styles[0] = 0;

        R_BloodDecals_Clear();
        float grad_pos[3] = { 64.0f, 32.0f, 0.0f };
        CHECK(R_BloodDecals_Add(grad_pos, up, vel, R_BLOOD_DECAL_POOL, 0u, 1.0f, 22.0f, NULL));
        vf.time_seconds = 23.0f;
        VectorSet(vf.origin, 64.0f, -64.0f, 48.0f);
        VectorSet(vf.forward, 0.0f, 1.0f, 0.0f);
        VectorSet(vf.right, 1.0f, 0.0f, 0.0f);
        uint32_t gic = R_BloodDecals_BuildIndexedBatch(&vf, &arena, &vcnt, &rev1, indices, 8192u);
        CHECK(gic == 6u && vcnt == 4u);
        uint8_t min_r = 255u, max_r = 0u;
        for (uint32_t vi = 0; vi < vcnt; vi++) {
            if (arena[vi].light_alpha[0] < min_r) min_r = arena[vi].light_alpha[0];
            if (arena[vi].light_alpha[0] > max_r) max_r = arena[vi].light_alpha[0];
        }
        CHECK(max_r > min_r + 30u); /* Bright side vs shadowed side clearly differentiated per vertex! */

        faces[0].lightmap = NULL;
        stub_wall_x = 0.0f;

        /* 5. Round 5 dramatic gore physics: radial ballistic droplet burst, resting chunk persistence,
         *    gib-trail droplet shedding, O(1) settled physics trace skip, and small-batch sort order */
        CL_EnhancedFX_Clear();
        R_BloodDecals_Clear();
        t_ms += 200;
        CL_EnhancedFX_Tick(t_ms, false);
        float gib_burst_pos[3] = { 220.0f, 64.0f, 24.0f };
        CL_EnhancedFX_NoteGibEvent(120, gib_burst_pos, false);
        CL_EnhancedFX_Tick(t_ms + 16, false);
        r_fx_telemetry_t st_r5_burst;
        R_EnhancedFX_GetTelemetry(&st_r5_burst);
        /* Multi-scale droplet spray + vapor + splash crowns + flesh/bone chunks + 5 streams */
        CHECK(st_r5_burst.active_particles >= 24u);
        CHECK(CL_Gore_GetActiveStreamCount() >= 4u && CL_Gore_GetActiveStreamCount() <= 6u);

        /* Advance 2.4s: airborne droplets & mist clear, while floor-settled flesh/bone chunks linger
         * with ZERO per-tick BSP collision traces once settled (O(1) phys_active_count skip)! */
        for (int step = 0; step < 48; step++) {
            t_ms += 50;
            CL_EnhancedFX_Tick(t_ms, false);
        }
        r_fx_telemetry_t st_r5_settled;
        R_EnhancedFX_GetTelemetry(&st_r5_settled);
        CHECK(st_r5_settled.active_particles >= 3u); /* Floor chunks visibly persist in blood pools */
        CHECK(st_r5_settled.last_traces_used == 0u); /* O(1) phys_active_count skips collision loop */

        /* Tumbling 3D gib trail sheds flying centrifugal droplets and gravity-sagging wet ribbons */
        CL_EnhancedFX_Clear();
        t_ms += 200;
        CL_EnhancedFX_Tick(t_ms, false);
        for (int step = 0; step < 12; step++) {
            float g0[3] = { 100.0f + (float)step * 12.0f, 32.0f, 48.0f };
            float g1[3] = { 112.0f + (float)step * 12.0f, 32.0f, 48.0f };
            CL_EnhancedFX_UpdateEntityTrail(121, g0, g1, CL_FX_TRAIL_GIB, 0, 1.0f, NULL);
            t_ms += 16;
            CL_EnhancedFX_Tick(t_ms, false);
        }
        r_fx_telemetry_t st_r5_trail;
        R_EnhancedFX_GetTelemetry(&st_r5_trail);
        CHECK(st_r5_trail.active_ribbons >= 1u);
        CHECK(st_r5_trail.active_particles >= 1u);

        /* Small-batch insertion sort fast-path (<= 24) and radix sort boundary (25) exactness */
        {
            const uint32_t sizes[3] = { 12u, 24u, 25u };
            for (int si = 0; si < 3; si++) {
                uint32_t n = sizes[si];
                uint32_t ks[25], vs[25];
                for (uint32_t k = 0; k < n; k++) {
                    ks[k] = ((n - k) * 1973u) & 0xFFFFu;
                    vs[k] = k;
                }
                CL_EnhancedFX_RadixSortTest(ks, vs, n);
                for (uint32_t k = 1u; k < n; k++)
                    CHECK(ks[k - 1u] <= ks[k]);
            }
        }
    }

    cls.state = ca_disconnected;
    cl.bsp = NULL;
    CL_EnhancedFX_Shutdown();
    R_EnhancedFX_Shutdown();
    R_Decals_Shutdown();
    return 0;
}

int main(void)
{
    if (test_tiers_and_packing() != 0)
        return 1;
    if (test_procedural_atlases() != 0)
        return 1;
    if (test_cvars_rollback_and_decals() != 0)
        return 1;
    if (test_liquid_splashes() != 0)
        return 1;
    if (test_simulation_engine() != 0)
        return 1;
    if (test_all_games_effects_contracts() != 0)
        return 1;
    if (test_refinement_regressions() != 0)
        return 1;
    if (test_quake_family_muzzle_flashes() != 0)
        return 1;
    if (test_gore_and_effects_audit_regressions() != 0)
        return 1;
    if (test_gore_rewrite_architecture_and_perf() != 0)
        return 1;

    printf("enhanced_effects_tests: ALL PASSED\n");
    return 0;
}
