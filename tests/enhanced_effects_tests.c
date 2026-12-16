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
#include "client/liquid_splash.h"
#include "client/sound/sound.h"
#include "renderer/decals.h"
#include "renderer/enhanced_fx.h"
#include "renderer/image_codec.h"
#include "renderer/liquids.h"
#include "renderer/presentation_fx.h"
#include "renderer/renderer_backend.h"

#include "../src/client/client.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
    if ((brushmask & MASK_SOLID) && start[2] > 0.0f && end[2] <= 0.0f) {
        float t = start[2] / max(start[2] - end[2], 1e-4f);
        trace->fraction = Q_clipf(t, 0.0f, 1.0f);
        LerpVector(start, end, trace->fraction, trace->endpos);
        VectorSet(trace->plane.normal, 0.0f, 0.0f, 1.0f);
        trace->contents = CONTENTS_SOLID;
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
    CHECK(sizeof(r_blood_decal_vertex_t) == 80u);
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

    printf("enhanced_effects_tests: ALL PASSED\n");
    return 0;
}
