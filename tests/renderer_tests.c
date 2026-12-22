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

#include "shared/shared.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/files.h"
#include "common/intreadwrite.h"
#include "common/math.h"
#include "renderer/asset_residency.h"
#include "renderer/bloom_params.h"
#include "renderer/blendo_lighting.h"
#include "renderer/blue_noise.h"
#include "renderer/crt_params.h"
#include "renderer/cvar_sync.h"
#include "renderer/dds.h"
#include "renderer/decals.h"
#include "renderer/dof_params.h"
#include "renderer/fog_params.h"
#include "renderer/frame_snapshot.h"
#include "renderer/fx_atlas.h"
#include "renderer/gltf_loader.h"
#include "renderer/gpu_driven.h"
#include "renderer/hdr_params.h"
#include "renderer/hdr_output.h"
#include "renderer/hw_caps.h"
#include "renderer/light_cluster.h"
#include "renderer/light_cookies.h"
#include "renderer/liquids.h"
#include "renderer/map_lights.h"
#include "renderer/material.h"
#include "renderer/model_subdiv.h"
#include "renderer/planar_reflect.h"
#include "renderer/player_visibility.h"
#include "renderer/portals.h"
#include "renderer/presentation_fx.h"
#include "renderer/program_key.h"
#include "renderer/render_graph.h"
#include "renderer/render_scale.h"
#include "renderer/retro_params.h"
#include "renderer/shadow_frontend.h"
#include "renderer/ssr.h"
#include "renderer/taa.h"
#include "renderer/view_setup.h"
#include "renderer/volumetrics.h"
#include "../src/rend_vk/vk_rt_bvh.h"

#if USE_VULKAN
#include "../src/rend_vk/qvk.h"
#endif

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#define CHECK(cond)                                                             \
    do {                                                                        \
        if (!(cond)) {                                                          \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);     \
            return 1;                                                           \
        }                                                                       \
    } while (0)

#define CHECK_NEAR(actual, expected, tol)                                       \
    do {                                                                        \
        double _a = (double)(actual);                                           \
        double _e = (double)(expected);                                         \
        if (!isfinite(_a) || fabs(_a - _e) > (tol)) {                           \
            fprintf(stderr, "FAIL %s:%d: %s = %.6f, expected %.6f (tol %.6f)\n",\
                    __FILE__, __LINE__, #actual, _a, _e, (double)(tol));        \
            return 1;                                                           \
        }                                                                       \
    } while (0)

/* Minimal engine stubs for isolated renderer subsystem testing. */
static char stub_last_error[256];

void Com_SetLastError(const char *msg)
{
    Q_strlcpy(stub_last_error, msg ? msg : "", sizeof(stub_last_error));
}

const char *Com_GetLastError(void)
{
    return stub_last_error;
}

uint64_t Sys_Microseconds(void)
{
    static uint64_t stub_us = 1000000ULL;
    stub_us += 10ULL;
    return stub_us;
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
    if (var->changed)
        var->changed(var);
}

static cvar_t stub_cvars[256];
static int stub_cvar_count;

cvar_t *Cvar_FindVar(const char *name)
{
    if (!name)
        return NULL;
    for (int i = 0; i < stub_cvar_count; i++) {
        if (stub_cvars[i].name && strcmp(stub_cvars[i].name, name) == 0) {
            return &stub_cvars[i];
        }
    }
    return NULL;
}

cvar_t *Cvar_Get(const char *name, const char *value, int flags)
{
    for (int i = 0; i < stub_cvar_count; i++) {
        if (stub_cvars[i].name && strcmp(stub_cvars[i].name, name) == 0) {
            return &stub_cvars[i];
        }
    }
    if (stub_cvar_count >= (int)q_countof(stub_cvars)) {
        abort();
    }
    cvar_t *v = &stub_cvars[stub_cvar_count++];
    memset(v, 0, sizeof(*v));
    v->name = (char *)name;
    v->string = strdup(value ? value : "");
    v->value = (float)atof(v->string);
    v->integer = atoi(v->string);
    v->flags = flags;
    return v;
}

typedef int (*mock_bsp_contents_fn_t)(const vec3_t p);
static mock_bsp_contents_fn_t mock_bsp_contents_fn = NULL;
static mleaf_t mock_bsp_leaf;

const mleaf_t *BSP_PointLeaf(const mnode_t *node, const vec3_t p)
{
    (void)node;
    if (mock_bsp_contents_fn && p) {
        memset(&mock_bsp_leaf, 0, sizeof(mock_bsp_leaf));
        mock_bsp_leaf.contents[0] = mock_bsp_contents_fn(p);
        return &mock_bsp_leaf;
    }
    return NULL;
}

void BSP_ClusterVis(const bsp_t *bsp, visrow_t *mask, int cluster, int vis)
{
    (void)bsp;
    (void)cluster;
    (void)vis;
    if (mask) {
        memset(mask->b, 0xff, sizeof(mask->b));
    }
}

int FS_LoadFileEx(const char *path, void **buffer, unsigned flags, memtag_t tag)
{
    (void)path;
    (void)flags;
    (void)tag;
    if (buffer) {
        *buffer = NULL;
    }
    return Q_ERR(ENOENT);
}

void Z_Free(void *ptr)
{
    free(ptr);
}

void R_AddDebugLine(const vec3_t start, const vec3_t end, color_t color,
                    uint32_t time, qboolean depth_test)
{
    (void)start; (void)end; (void)color; (void)time; (void)depth_test;
}

void R_AddDebugBounds(const vec3_t mins, const vec3_t maxs, color_t color,
                      uint32_t time, qboolean depth_test)
{
    (void)mins; (void)maxs; (void)color; (void)time; (void)depth_test;
}

void R_AddDebugSphere(const vec3_t origin, float radius, color_t color,
                      uint32_t time, qboolean depth_test)
{
    (void)origin; (void)radius; (void)color; (void)time; (void)depth_test;
}

void R_AddDebugText(const vec3_t origin, const vec3_t angles,
                    const char *text, float size, color_t color,
                    uint32_t time, qboolean depth_test)
{
    (void)origin; (void)angles; (void)text; (void)size; (void)color;
    (void)time; (void)depth_test;
}

#if USE_VULKAN
void *Sys_LoadLibrary(const char *path, const char *sym, void **handle)
{
    *handle = NULL;
#if defined(_WIN32)
    HMODULE mod = LoadLibraryA(path);
    if (!mod) {
        Com_SetLastError("LoadLibraryA failed");
        return NULL;
    }
    void *entry = sym ? (void *)GetProcAddress(mod, sym) : NULL;
    if (sym && !entry) {
        FreeLibrary(mod);
        Com_SetLastError("GetProcAddress failed");
        return NULL;
    }
    *handle = mod;
    return entry;
#else
    void *mod = dlopen(path, RTLD_LAZY);
    if (!mod) {
        Com_SetLastError("dlopen failed");
        return NULL;
    }
    void *entry = sym ? dlsym(mod, sym) : NULL;
    if (sym && !entry) {
        dlclose(mod);
        Com_SetLastError("dlsym failed");
        return NULL;
    }
    *handle = mod;
    return entry;
#endif
}

void Sys_FreeLibrary(void *handle)
{
    if (!handle)
        return;
#if defined(_WIN32)
    FreeLibrary((HMODULE)handle);
#else
    dlclose(handle);
#endif
}
#endif

static int sync_callback_hits;
static int orig_callback_hits;

static void test_on_change(cvar_t *var)
{
    (void)var;
    sync_callback_hits++;
}

static void test_orig_change(cvar_t *var)
{
    (void)var;
    orig_callback_hits++;
}

static cvar_t make_cvar(const char *name, const char *val, int flags)
{
    cvar_t v;
    memset(&v, 0, sizeof(v));
    v.name = (char *)name;
    v.string = strdup(val);
    v.value = (float)atof(val);
    v.integer = atoi(val);
    v.flags = flags;
    return v;
}

static void test_clamp_to_10(cvar_t *self)
{
    if (self && self->integer > 10) {
        Cvar_SetByVar(self, "10", FROM_CODE);
    }
}

static int test_cvar_sync_dynamic_scale_unregister_and_settle(void)
{
    // 1. Scale beyond legacy 256-entry cap cleanly without dropping links.
    enum { N = 300 };
    cvar_t primaries[N];
    cvar_t aliases[N];
    for (int i = 0; i < N; i++) {
        primaries[i] = make_cvar("r_dyn_p", "0", 0);
        aliases[i] = make_cvar("gl_dyn_a", "0", 0);
        R_CvarSync_Register(&primaries[i], &aliases[i], NULL);
    }
    Cvar_SetByVar(&aliases[N - 1], "42", FROM_CONSOLE);
    CHECK(strcmp(primaries[N - 1].string, "42") == 0);
    CHECK(strcmp(aliases[0].string, "0") == 0);

    // 2. Unregistering a single pair detaches only that pair and restores callbacks.
    R_CvarSync_Unregister(&primaries[N - 1], &aliases[N - 1]);
    CHECK(primaries[N - 1].changed == NULL);
    CHECK(aliases[N - 1].changed == NULL);
    Cvar_SetByVar(&aliases[N - 1], "99", FROM_CONSOLE);
    CHECK(strcmp(primaries[N - 1].string, "42") == 0);
    Cvar_SetByVar(&aliases[N - 2], "77", FROM_CONSOLE);
    CHECK(strcmp(primaries[N - 2].string, "77") == 0);

    // 3. Settled-value propagation: when on_change clamps primary, alias gets
    //    the clamped value automatically with zero recursion.
    cvar_t p_clamp = make_cvar("r_clamp_test", "5", 0);
    cvar_t a_clamp = make_cvar("gl_clamp_test", "5", 0);
    R_CvarSync_Register(&p_clamp, &a_clamp, test_clamp_to_10);
    Cvar_SetByVar(&a_clamp, "50", FROM_CONSOLE);
    CHECK(strcmp(p_clamp.string, "10") == 0);
    CHECK(strcmp(a_clamp.string, "10") == 0);

    R_CvarSync_ClearAll();
    free(p_clamp.string);
    free(a_clamp.string);
    for (int i = 0; i < N; i++) {
        free(primaries[i].string);
        free(aliases[i].string);
    }
    return 0;
}

static int test_cvar_sync_transitive_and_isolated(void)
{
    cvar_t gl_bloom = make_cvar("gl_bloom", "1", 0);
    cvar_t r_bloom = make_cvar("r_bloom", "0", 0);
    cvar_t vk_bloom = make_cvar("vk_bloom", "0", 0);

    // Unrelated group that happens to share the same string value "1"
    cvar_t gl_hdr = make_cvar("gl_hdr", "0", 0);
    cvar_t vk_hdr = make_cvar("vk_hdr", "0", 0);

    gl_bloom.changed = test_orig_change;
    sync_callback_hits = 0;
    orig_callback_hits = 0;

    R_CvarSync_Register(&gl_bloom, &r_bloom, test_on_change);
    R_CvarSync_Register(&r_bloom, &vk_bloom, NULL);
    R_CvarSync_Register(&gl_hdr, &vk_hdr, NULL);

    CHECK(strcmp(gl_bloom.string, "1") == 0);
    CHECK(strcmp(r_bloom.string, "1") == 0);
    CHECK(strcmp(vk_bloom.string, "1") == 0);
    CHECK(strcmp(gl_hdr.string, "0") == 0);
    CHECK(strcmp(vk_hdr.string, "0") == 0);

    // Mutate vk_bloom -> must propagate transitively to r_bloom and gl_bloom
    // without touching gl_hdr/vk_hdr, and must invoke preserved original callback.
    Cvar_SetByVar(&vk_bloom, "2", FROM_CONSOLE);
    CHECK(strcmp(gl_bloom.string, "2") == 0);
    CHECK(strcmp(r_bloom.string, "2") == 0);
    CHECK(strcmp(vk_bloom.string, "2") == 0);
    CHECK(strcmp(gl_hdr.string, "0") == 0);
    CHECK(strcmp(vk_hdr.string, "0") == 0);
    CHECK(sync_callback_hits == 1);
    CHECK(orig_callback_hits == 1);

    // Mutate gl_hdr to "2" (matching bloom's string) then change gl_hdr to "1":
    // bloom group must remain completely isolated!
    Cvar_SetByVar(&gl_hdr, "2", FROM_CONSOLE);
    CHECK(strcmp(vk_hdr.string, "2") == 0);
    CHECK(strcmp(gl_bloom.string, "2") == 0);
    Cvar_SetByVar(&gl_hdr, "1", FROM_CONSOLE);
    CHECK(strcmp(vk_hdr.string, "1") == 0);
    CHECK(strcmp(gl_bloom.string, "2") == 0);
    CHECK(strcmp(r_bloom.string, "2") == 0);
    CHECK(strcmp(vk_bloom.string, "2") == 0);

    // ClearAll restores original callback pointer cleanly.
    R_CvarSync_ClearAll();
    CHECK(gl_bloom.changed == test_orig_change);
    CHECK(r_bloom.changed == NULL);
    CHECK(vk_bloom.changed == NULL);
    CHECK(gl_hdr.changed == NULL);
    CHECK(vk_hdr.changed == NULL);

    free(gl_bloom.string);
    free(r_bloom.string);
    free(vk_bloom.string);
    free(gl_hdr.string);
    free(vk_hdr.string);
    return 0;
}

static int test_view_setup_projection(void)
{
    refdef_t fd;
    memset(&fd, 0, sizeof(fd));
    fd.fov_x = 90.0f;
    fd.fov_y = 90.0f;
    fd.width = 1280;
    fd.height = 720;

    renderer_view_push_t push;
    memset(&push, 0, sizeof(push));
    R_BuildViewPush(&fd, 2.0f, 4096.0f, &push);

    // At 90 deg FOV, tan(45) = 1.0 -> proj[0] = 1.0, proj[5] = 1.0
    CHECK_NEAR(push.proj[0], 1.0, 1e-4);
    CHECK_NEAR(push.proj[5], 1.0, 1e-4);
    CHECK_NEAR(push.proj[11], -1.0, 1e-6);

    // Reflected weapon projection flips X sign cleanly.
    renderer_view_push_t reflected;
    R_BuildViewPushEx(&fd, 90.0f, 90.0f, -1.0f, 2.0f, 4096.0f, &reflected);
    CHECK_NEAR(reflected.proj[0], -1.0, 1e-4);
    CHECK_NEAR(reflected.proj[5], 1.0, 1e-4);

    return 0;
}

static void write_u32_le(byte *dst, uint32_t v)
{
    dst[0] = (byte)(v & 0xffu);
    dst[1] = (byte)((v >> 8) & 0xffu);
    dst[2] = (byte)((v >> 16) & 0xffu);
    dst[3] = (byte)((v >> 24) & 0xffu);
}

static int test_dds_decoder(void)
{
    // Malformed / truncated buffers must fail safely without allocation.
    byte *pixels = NULL;
    int w = 0, h = 0;
    bool has_alpha = false;
    byte tiny[16] = { 'D', 'D', 'S', ' ' };
    CHECK(R_DecodeDDS(tiny, sizeof(tiny), &w, &h, &pixels, &has_alpha, malloc) < 0);
    CHECK(pixels == NULL);

    byte bad_magic[128] = { 'B', 'A', 'D', '!' };
    CHECK(R_DecodeDDS(bad_magic, sizeof(bad_magic), &w, &h, &pixels, &has_alpha, malloc) < 0);
    CHECK(pixels == NULL);

    // Valid 4x4 DXT1 DDS (128-byte header + 8-byte block = 136 bytes).
    byte dds[136];
    memset(dds, 0, sizeof(dds));
    memcpy(dds, "DDS ", 4);
    write_u32_le(dds + 4, 124);         // dwSize
    write_u32_le(dds + 8, 0x1007);      // CAPS | HEIGHT | WIDTH | PIXELFORMAT
    write_u32_le(dds + 12, 4);          // height
    write_u32_le(dds + 16, 4);          // width
    write_u32_le(dds + 76, 32);         // pf.dwSize
    write_u32_le(dds + 80, 0x4);        // DDPF_FOURCC
    memcpy(dds + 84, "DXT1", 4);        // FourCC
    // Solid white block: c0 = 0xFFFF, c1 = 0x0000, all indices = 0
    dds[128] = 0xff;
    dds[129] = 0xff;
    dds[130] = 0x00;
    dds[131] = 0x00;

    int rc = R_DecodeDDS(dds, sizeof(dds), &w, &h, &pixels, &has_alpha, malloc);
    CHECK(rc >= 0);
    CHECK(w == 4 && h == 4);
    CHECK(pixels != NULL);
    CHECK(pixels[0] == 255 && pixels[1] == 255 && pixels[2] == 255 && pixels[3] == 255);
    free(pixels);
    pixels = NULL;

    // Truncated payload for valid header must fail cleanly.
    CHECK(R_DecodeDDS(dds, 132, &w, &h, &pixels, &has_alpha, malloc) < 0);
    CHECK(pixels == NULL);

    // BC4_UNORM (ATI1 legacy FourCC): 128-byte header + 8-byte block = 136 bytes.
    // red0 = 200, red1 = 40, pixel 0 idx=0 (200), pixel 1 idx=1 (40), pixel 2 idx=2 (~177).
    {
        byte bc4[136];
        memset(bc4, 0, sizeof(bc4));
        memcpy(bc4, "DDS ", 4);
        write_u32_le(bc4 + 4, 124);
        write_u32_le(bc4 + 8, 0x1007);
        write_u32_le(bc4 + 12, 4);
        write_u32_le(bc4 + 16, 4);
        write_u32_le(bc4 + 76, 32);
        write_u32_le(bc4 + 80, 0x4);
        memcpy(bc4 + 84, "ATI1", 4);
        bc4[128] = 200;
        bc4[129] = 40;
        // 3-bit indices packed LSB-first: p0=0 (000), p1=1 (001), p2=2 (010) -> bits = 0b010_001_000 = 0x88
        bc4[130] = 0x88;
        bc4[131] = 0x00;

        CHECK(R_DecodeDDS(bc4, sizeof(bc4), &w, &h, &pixels, &has_alpha, malloc) >= 0);
        CHECK(w == 4 && h == 4 && pixels != NULL && !has_alpha);
        CHECK(pixels[0] == 200 && pixels[1] == 200 && pixels[2] == 200 && pixels[3] == 255);
        CHECK(pixels[4] == 40 && pixels[5] == 40 && pixels[6] == 40 && pixels[7] == 255);
        CHECK(pixels[8] >= 176 && pixels[8] <= 178 && pixels[11] == 255);
        free(pixels);
        pixels = NULL;

        // Truncated BC4 fails cleanly.
        CHECK(R_DecodeDDS(bc4, 134, &w, &h, &pixels, &has_alpha, malloc) < 0);
        CHECK(pixels == NULL);
    }

    // BC4_SNORM (DX10 header, DXGI_FORMAT_BC4_SNORM = 81): 148-byte header + 8-byte block = 156 bytes.
    // red0 = +127 (mapped to 255), red1 = -127 (mapped to 0), pixel 0 idx=0 -> 255, pixel 1 idx=1 -> 0.
    {
        byte bc4s[156];
        memset(bc4s, 0, sizeof(bc4s));
        memcpy(bc4s, "DDS ", 4);
        write_u32_le(bc4s + 4, 124);
        write_u32_le(bc4s + 8, 0x1007);
        write_u32_le(bc4s + 12, 4);
        write_u32_le(bc4s + 16, 4);
        write_u32_le(bc4s + 76, 32);
        write_u32_le(bc4s + 80, 0x4);
        memcpy(bc4s + 84, "DX10", 4);
        write_u32_le(bc4s + 128, 81); // DXGI_FORMAT_BC4_SNORM
        write_u32_le(bc4s + 132, 3);  // D3D10_RESOURCE_DIMENSION_TEXTURE2D
        write_u32_le(bc4s + 140, 1);  // arraySize
        bc4s[148] = 127;              // +127
        bc4s[149] = (byte)(int8_t)-127;
        bc4s[150] = 0x08;             // p0=0 (+127), p1=1 (-127)

        CHECK(R_DecodeDDS(bc4s, sizeof(bc4s), &w, &h, &pixels, &has_alpha, malloc) >= 0);
        CHECK(w == 4 && h == 4 && pixels != NULL && !has_alpha);
        CHECK(pixels[0] == 255 && pixels[4] == 0 && pixels[3] == 255);
        free(pixels);
        pixels = NULL;
    }

    // BC5_UNORM (ATI2 legacy FourCC): 128-byte header + 16-byte block = 144 bytes.
    // Standard RGTC2 / BC5 decodes two independent 8-bit channels as (R, G, 0, 255).
    {
        byte bc5[144];
        memset(bc5, 0, sizeof(bc5));
        memcpy(bc5, "DDS ", 4);
        write_u32_le(bc5 + 4, 124);
        write_u32_le(bc5 + 8, 0x1007);
        write_u32_le(bc5 + 12, 4);
        write_u32_le(bc5 + 16, 4);
        write_u32_le(bc5 + 76, 32);
        write_u32_le(bc5 + 80, 0x4);
        memcpy(bc5 + 84, "ATI2", 4);
        bc5[128] = 180; bc5[129] = 60;  // R channel: p0=180, p1=60
        bc5[130] = 0x08;                // p0 idx=0, p1 idx=1
        bc5[136] = 90;  bc5[137] = 220; // G channel: p0=90, p1=220
        bc5[138] = 0x08;                // p0 idx=0, p1 idx=1

        CHECK(R_DecodeDDS(bc5, sizeof(bc5), &w, &h, &pixels, &has_alpha, malloc) >= 0);
        CHECK(w == 4 && h == 4 && pixels != NULL && !has_alpha);
        CHECK(pixels[0] == 180 && pixels[1] == 90 && pixels[2] == 0 && pixels[3] == 255);
        CHECK(pixels[4] == 60 && pixels[5] == 220 && pixels[6] == 0 && pixels[7] == 255);
        free(pixels);
        pixels = NULL;

        CHECK(R_DecodeDDS(bc5, 140, &w, &h, &pixels, &has_alpha, malloc) < 0);
        CHECK(pixels == NULL);
    }

    // BC7_UNORM (DXGI_FORMAT_BC7_UNORM = 98): 148-byte DX10 header + 16-byte block = 164 bytes.
    // Mode 6 (LSB byte bit 6 set = 0x40): 1 subset, 7-bit RGBA endpoints + unique p-bits, 4-bit indices.
    {
        byte bc7[164];
        memset(bc7, 0, sizeof(bc7));
        memcpy(bc7, "DDS ", 4);
        write_u32_le(bc7 + 4, 124);
        write_u32_le(bc7 + 8, 0x1007);
        write_u32_le(bc7 + 12, 4);
        write_u32_le(bc7 + 16, 4);
        write_u32_le(bc7 + 76, 32);
        write_u32_le(bc7 + 80, 0x4);
        memcpy(bc7 + 84, "DX10", 4);
        write_u32_le(bc7 + 128, 98); // DXGI_FORMAT_BC7_UNORM
        write_u32_le(bc7 + 132, 3);
        write_u32_le(bc7 + 140, 1);

        // Pack Mode 6 block: bit 6 = 1 (7 mode bits: 0000001),
        // R0=127 (bits 7..13), R1=0 (14..20), G0=64 (21..27), G1=0 (28..34),
        // B0=32 (35..41), B1=0 (42..48), A0=100 (49..55), A1=127 (56..62),
        // P0=1 (bit 63), P1=0 (bit 64), indices all 0 (bits 65..127 -> pixel == EP0!).
        uint64_t lo = (1ULL << 6) | (127ULL << 7) | (64ULL << 21) | (32ULL << 35) |
                      (100ULL << 49) | (127ULL << 56) | (1ULL << 63);
        uint64_t hi = 0ULL;
        for (int b = 0; b < 8; b++) {
            bc7[148 + b]     = (byte)((lo >> (b * 8)) & 0xffu);
            bc7[148 + 8 + b] = (byte)((hi >> (b * 8)) & 0xffu);
        }

        CHECK(R_DecodeDDS(bc7, sizeof(bc7), &w, &h, &pixels, &has_alpha, malloc) >= 0);
        CHECK(w == 4 && h == 4 && pixels != NULL && has_alpha);
        // Expected EP0 with p0=1: R=(127<<1)|1=255, G=(64<<1)|1=129, B=(32<<1)|1=65, A=(100<<1)|1=201
        CHECK(pixels[0] == 255 && pixels[1] == 129 && pixels[2] == 65 && pixels[3] == 201);
        CHECK(pixels[60] == 255 && pixels[61] == 129 && pixels[62] == 65 && pixels[63] == 201);
        free(pixels);
        pixels = NULL;

        // Reserved BC7 mode byte 0x00 must decode cleanly to (0,0,0,0) without crash.
        memset(bc7 + 148, 0, 16);
        write_u32_le(bc7 + 128, 99); // DXGI_FORMAT_BC7_UNORM_SRGB
        CHECK(R_DecodeDDS(bc7, sizeof(bc7), &w, &h, &pixels, &has_alpha, malloc) >= 0);
        CHECK(w == 4 && h == 4 && pixels != NULL);
        CHECK(pixels[0] == 0 && pixels[1] == 0 && pixels[2] == 0 && pixels[3] == 0);
        free(pixels);
        pixels = NULL;

        // Truncated BC7 payload must fail cleanly.
        CHECK(R_DecodeDDS(bc7, 160, &w, &h, &pixels, &has_alpha, malloc) < 0);
        CHECK(pixels == NULL);
    }

    return 0;
}

#if USE_VULKAN
static int test_qvk_loader_lifecycle(void)
{
    CHECK(!QVK_IsLoaded());
    // Dynamic loader must either load the system Vulkan runtime cleanly or fail
    // gracefully without crashing on Vulkan-less machines.
    if (QVK_Init()) {
        CHECK(QVK_IsLoaded());
        CHECK(qvkGetInstanceProcAddr != NULL);
        CHECK(qvkCreateInstance != NULL);
        CHECK(qvkEnumerateInstanceExtensionProperties != NULL);
        // Repeated init is idempotent.
        CHECK(QVK_Init());
        QVK_Shutdown();
        CHECK(!QVK_IsLoaded());
        CHECK(qvkGetInstanceProcAddr == NULL);
        CHECK(qvkCreateInstance == NULL);
    } else {
        CHECK(!QVK_IsLoaded());
        CHECK(stub_last_error[0] != '\0');
    }
    return 0;
}
#endif

typedef struct {
    int rendered_views;
    int rendered_faces_mask;
    int rendered_view_types[SHADOW_FRONTEND_MAX_VIEWS];
    int rendered_count;
    int last_resolution;
    int last_static_caster_count;
    int last_dynamic_caster_count;
    bool last_static_dirty;
    bool last_dynamic_only;
} mock_shadow_backend_t;

static void mock_shadow_begin_frame(void *userdata,
                                    const shadow_frontend_policy_t *policy,
                                    uint32_t required_page_count)
{
    mock_shadow_backend_t *mock = userdata;
    (void)policy;
    (void)required_page_count;
    mock->rendered_views = 0;
    mock->rendered_faces_mask = 0;
    mock->rendered_count = 0;
    mock->last_resolution = 0;
    mock->last_static_caster_count = 0;
    mock->last_dynamic_caster_count = 0;
    mock->last_static_dirty = false;
    mock->last_dynamic_only = false;
}

static bool mock_shadow_resolve_bounds(void *userdata, const entity_t *ent,
                                       const bsp_t *world_bsp,
                                       vec3_t local_mins, vec3_t local_maxs)
{
    (void)userdata;
    (void)world_bsp;
    if (!ent || !ent->model) {
        return false;
    }
    VectorSet(local_mins, -16.0f, -16.0f, -24.0f);
    VectorSet(local_maxs, 16.0f, 16.0f, 32.0f);
    return true;
}

static const char *mock_shadow_model_name(void *userdata, qhandle_t model,
                                          const bsp_t *world_bsp)
{
    (void)userdata;
    (void)model;
    (void)world_bsp;
    return "models/monsters/soldier/tris.md2";
}

static bool mock_shadow_ensure_page(void *userdata, const shadow_view_desc_t *view)
{
    (void)userdata;
    (void)view;
    return false;
}

static bool mock_shadow_render_view(void *userdata, const shadow_view_desc_t *view,
                                    const shadow_caster_t *casters,
                                    const int *caster_indices, int caster_count)
{
    mock_shadow_backend_t *mock = userdata;
    (void)casters;
    (void)caster_indices;
    (void)caster_count;
    mock->rendered_views++;
    mock->last_resolution = view->resolution;
    mock->last_static_caster_count = view->static_caster_count;
    mock->last_dynamic_caster_count = view->dynamic_caster_count;
    mock->last_static_dirty = view->static_dirty;
    mock->last_dynamic_only = view->dynamic_only;
    if (view->view_type == SHADOW_VIEW_POINT_FACE &&
        view->face >= 0 && view->face < SHADOW_FRONTEND_POINT_FACES) {
        mock->rendered_faces_mask |= (1 << view->face);
    }
    if (mock->rendered_count < SHADOW_FRONTEND_MAX_VIEWS) {
        mock->rendered_view_types[mock->rendered_count++] = (int)view->view_type;
    }
    return true;
}

static void mock_shadow_end_frame(void *userdata,
                                  const shadow_frontend_stats_t *stats)
{
    (void)userdata;
    (void)stats;
}

static const char *mock_shadow_describe(void *userdata)
{
    (void)userdata;
    return "mock";
}

static shadow_frontend_policy_t make_shadow_policy(int max_lights)
{
    shadow_frontend_policy_t policy;
    memset(&policy, 0, sizeof(policy));
    policy.enabled = true;
    policy.dynamic_lights = true;
    policy.min_resolution = 64;
    policy.default_resolution = 512;
    policy.max_resolution = 1024;
    policy.max_lights = max_lights;
    policy.cache_mode = SHADOW_CACHE_STATIC_REUSE;
    policy.filter_family = SHADOW_FILTER_PCF;
    policy.pcss_max_lights = 1;
    policy.slope_bias = 1.0f;
    policy.normal_offset = 0.5f;
    policy.bias_scale = 1.0f;
    policy.softness = 1.0f;
    policy.debug_light = -1;
    policy.cull_mode = 1;
    policy.sun_enabled = false;
    policy.sun_cascades = 3;
    policy.sun_resolution = 1024;
    VectorSet(policy.sun_direction, 0.3f, 0.5f, -1.0f);
    policy.sun_distance = 4096.0f;
    policy.sun_size = 4096.0f;
    policy.sun_angle_deg = 1.0f;
    policy.csm_stable_cascades = SHADOW_FRONTEND_MAX_SUN_CASCADES;
    policy.residency_sec = 2.0f;
    policy.idle_release_sec = 30.0f;
    return policy;
}

static dlight_t make_spot_dlight(int source_index, float x, float y, float z,
                                 float cone_deg, float intensity)
{
    dlight_t dl;
    memset(&dl, 0, sizeof(dl));
    VectorSet(dl.origin, x, y, z);
    dl.radius = 512.0f;
    dl.intensity = intensity;
    VectorSet(dl.color, 1.0f, 1.0f, 1.0f);
    dl.light_type = DLIGHT_SPOT;
    VectorSet(dl.cone, 1.0f, 0.0f, 0.0f);
    dl.cone[3] = DEG2RAD(cone_deg);
    dl.conecos = cosf(dl.cone[3]);
    VectorCopy(dl.origin, dl.sphere);
    dl.sphere[3] = dl.radius;
    dl.shadow = DL_SHADOW_LIGHT;
    dl.shadow_resolution = 512;
    dl.shadow_lightstyle = -1;
    dl.shadow_owner_entity = source_index + 10;
    dl.shadow_source_index = source_index;
    dl.shadow_strict_pvs = true;
    return dl;
}

static dlight_t make_point_dlight(int source_index, float x, float y, float z,
                                  float intensity)
{
    dlight_t dl;
    memset(&dl, 0, sizeof(dl));
    VectorSet(dl.origin, x, y, z);
    dl.radius = 512.0f;
    dl.intensity = intensity;
    VectorSet(dl.color, 1.0f, 1.0f, 1.0f);
    dl.light_type = DLIGHT_SPHERE;
    VectorCopy(dl.origin, dl.sphere);
    dl.sphere[3] = dl.radius;
    dl.shadow = DL_SHADOW_LIGHT;
    dl.shadow_resolution = 512;
    dl.shadow_lightstyle = -1;
    dl.shadow_owner_entity = source_index + 100;
    dl.shadow_source_index = source_index;
    dl.shadow_strict_pvs = true;
    return dl;
}

static int test_shadow_frontend_view_cull(void)
{
    shadow_view_desc_t view;
    memset(&view, 0, sizeof(view));
    view.view_type = SHADOW_VIEW_CONE;
    VectorSet(view.origin, 0.0f, 0.0f, 0.0f);
    VectorSet(view.axis[0], 1.0f, 0.0f, 0.0f);
    VectorSet(view.axis[1], 0.0f, 1.0f, 0.0f);
    VectorSet(view.axis[2], 0.0f, 0.0f, 1.0f);
    view.fov_x = 90.0f;
    view.fov_y = 90.0f;
    view.near_z = 2.0f;
    view.far_z = 256.0f;

    shadow_view_cull_t cull;
    ShadowFrontend_InitViewCull(&view, &cull);

    // Box centered directly ahead inside the frustum.
    vec3_t mins = { 90.0f, -10.0f, -10.0f };
    vec3_t maxs = { 110.0f, 10.0f, 10.0f };
    CHECK(ShadowFrontend_ViewCullTouchesBounds(&cull, mins, maxs));

    // Box behind the light must be culled.
    vec3_t back_mins = { -64.0f, -10.0f, -10.0f };
    vec3_t back_maxs = { -16.0f, 10.0f, 10.0f };
    CHECK(!ShadowFrontend_ViewCullTouchesBounds(&cull, back_mins, back_maxs));

    // Box beyond far plane must be culled.
    vec3_t far_mins = { 270.0f, -10.0f, -10.0f };
    vec3_t far_maxs = { 300.0f, 10.0f, 10.0f };
    CHECK(!ShadowFrontend_ViewCullTouchesBounds(&cull, far_mins, far_maxs));

    // At x = 100 with 90 deg FOV, frustum edge is y = 100.
    // A box at y in [95, 115] grazes inside and must NOT be culled.
    vec3_t edge_in_mins = { 95.0f, 95.0f, -5.0f };
    vec3_t edge_in_maxs = { 105.0f, 115.0f, 5.0f };
    CHECK(ShadowFrontend_ViewCullTouchesBounds(&cull, edge_in_mins, edge_in_maxs));

    // A box at y in [120, 140] at x in [95, 105] is strictly outside y <= x.
    vec3_t edge_out_mins = { 95.0f, 120.0f, -5.0f };
    vec3_t edge_out_maxs = { 105.0f, 140.0f, 5.0f };
    CHECK(!ShadowFrontend_ViewCullTouchesBounds(&cull, edge_out_mins, edge_out_maxs));

    return 0;
}

static int test_shadow_frontend_page_budget_and_wide_cone(void)
{
    shadow_frontend_state_t *state = calloc(1, sizeof(*state));
    CHECK(state != NULL);
    ShadowFrontend_Init(state);

    mock_shadow_backend_t mock;
    memset(&mock, 0, sizeof(mock));
    shadow_backend_ops_t ops = {
        .backend_name = "mock",
        .supports_depth_compare_pages = true,
        .supports_moment_pages = true,
        .supports_array_2d_pages = true,
        .max_pages = 16,
        .max_resolution = 1024,
        .userdata = &mock,
        .begin_frame = mock_shadow_begin_frame,
        .resolve_caster_bounds = mock_shadow_resolve_bounds,
        .model_name = mock_shadow_model_name,
        .ensure_page = mock_shadow_ensure_page,
        .render_view = mock_shadow_render_view,
        .end_frame = mock_shadow_end_frame,
        .describe_materialization = mock_shadow_describe,
    };

    // 10 narrow cone lights (1 page each) + 1 wide 120 deg cone light (6 pages
    // cubemap fallback like retail q2re mgu2m2.bsp) = 16 pages total.
    dlight_t dlights[11];
    dlights[0] = make_spot_dlight(0, 32.0f, 0.0f, 0.0f, 120.0f, 20.0f);
    for (int i = 1; i < 11; i++) {
        dlights[i] = make_spot_dlight(i, 64.0f + (float)i * 8.0f, 0.0f, 0.0f,
                                      45.0f, 5.0f);
    }

    refdef_t fd;
    memset(&fd, 0, sizeof(fd));
    VectorSet(fd.vieworg, 0.0f, 0.0f, 0.0f);
    fd.dlights = dlights;
    fd.num_dlights = 11;

    shadow_frontend_policy_t policy = make_shadow_policy(16);
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);

    // Must select all 11 lights using all 16 pages (not capped to 16/6 = 2!).
    CHECK(state->selected_light_count == 11);
    CHECK(state->view_count == 16);
    CHECK(mock.rendered_views == 16);

    int point_views = 0;
    int cone_views = 0;
    for (int i = 0; i < mock.rendered_count; i++) {
        if (mock.rendered_view_types[i] == SHADOW_VIEW_POINT_FACE)
            point_views++;
        else if (mock.rendered_view_types[i] == SHADOW_VIEW_CONE)
            cone_views++;
    }
    CHECK(point_views == 6);
    CHECK(cone_views == 10);

    ShadowFrontend_Shutdown(state);
    free(state);
    return 0;
}

static int test_shadow_frontend_per_face_isolation_and_flicker_cache(void)
{
    shadow_frontend_state_t *state = calloc(1, sizeof(*state));
    CHECK(state != NULL);
    ShadowFrontend_Init(state);

    mock_shadow_backend_t mock;
    memset(&mock, 0, sizeof(mock));
    shadow_backend_ops_t ops = {
        .backend_name = "mock",
        .supports_depth_compare_pages = true,
        .supports_moment_pages = true,
        .supports_array_2d_pages = true,
        .max_pages = 16,
        .max_resolution = 1024,
        .userdata = &mock,
        .begin_frame = mock_shadow_begin_frame,
        .resolve_caster_bounds = mock_shadow_resolve_bounds,
        .model_name = mock_shadow_model_name,
        .ensure_page = mock_shadow_ensure_page,
        .render_view = mock_shadow_render_view,
        .end_frame = mock_shadow_end_frame,
        .describe_materialization = mock_shadow_describe,
    };

    dlight_t dlights[2];
    dlights[0] = make_point_dlight(0, 0.0f, 0.0f, 0.0f, 10.0f);

    entity_t entities[2];
    memset(entities, 0, sizeof(entities));
    entities[0].id = 42;
    entities[0].model = 1;
    VectorSet(entities[0].origin, 128.0f, 0.0f, 0.0f); // strictly on +X face

    refdef_t fd;
    memset(&fd, 0, sizeof(fd));
    VectorSet(fd.vieworg, 0.0f, 0.0f, 0.0f);
    fd.dlights = dlights;
    fd.num_dlights = 1;
    fd.entities = entities;
    fd.num_entities = 1;

    shadow_frontend_policy_t policy = make_shadow_policy(6);

    // Frame 1: initial build renders all 6 point faces.
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(state->view_count == 6);
    CHECK(mock.rendered_views == 6);

    // Frame 2: light flickers intensity (lightstyle/fade) AND an unrelated
    // non-casting entity is inserted at slot 0 (shifting caster's source_index
    // from 0 to 1) AND light moves to dlight slot 1. Zero faces should re-render!
    dlights[0] = make_spot_dlight(99, 5000.0f, 5000.0f, 5000.0f, 30.0f, 0.01f);
    dlights[1] = make_point_dlight(0, 0.0f, 0.0f, 0.0f, 4.5f); // flickered!
    policy.max_lights = 1; // keep only the primary point light selected
    fd.num_dlights = 2;

    memset(&entities[0], 0, sizeof(entities[0]));
    entities[0].id = 99;
    entities[0].model = 2;
    entities[0].flags = RF_NOSHADOW;
    VectorSet(entities[0].origin, 2000.0f, 0.0f, 0.0f);
    entities[1].id = 42;
    entities[1].model = 1;
    VectorSet(entities[1].origin, 128.0f, 0.0f, 0.0f);
    fd.num_entities = 2;

    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(state->view_count == 6);
    CHECK(mock.rendered_views == 0);
    CHECK(state->stats.reused_views == 6);

    // Frame 3: move the +X caster slightly; ONLY face 0 (+X) should dirty & render!
    VectorSet(entities[1].origin, 132.0f, 0.0f, 0.0f);
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(state->view_count == 6);
    CHECK(mock.rendered_views == 1);
    CHECK(mock.rendered_faces_mask == (1 << 0));
    CHECK(state->stats.reused_views == 5);

    ShadowFrontend_Shutdown(state);
    free(state);
    return 0;
}

static int test_shadow_frontend_perf06_memory_and_hash_invariance(void)
{
    // Dynamic visrow slabs + caster pools keep shadow_frontend_state_t compact
    // (previously ~21 MiB static BSS per backend).
    CHECK(sizeof(shadow_frontend_state_t) < 512u * 1024u);

    shadow_frontend_state_t *state = calloc(1, sizeof(*state));
    CHECK(state != NULL);
    ShadowFrontend_Init(state);

    mock_shadow_backend_t mock;
    memset(&mock, 0, sizeof(mock));
    shadow_backend_ops_t ops = {
        .backend_name = "mock",
        .supports_depth_compare_pages = true,
        .supports_moment_pages = true,
        .supports_array_2d_pages = true,
        .max_pages = 16,
        .max_resolution = 1024,
        .userdata = &mock,
        .begin_frame = mock_shadow_begin_frame,
        .resolve_caster_bounds = mock_shadow_resolve_bounds,
        .model_name = mock_shadow_model_name,
        .ensure_page = mock_shadow_ensure_page,
        .render_view = mock_shadow_render_view,
        .end_frame = mock_shadow_end_frame,
        .describe_materialization = mock_shadow_describe,
    };

    dlight_t dl = make_point_dlight(0, 0.0f, 0.0f, 0.0f, 10.0f);
    entity_t entities[3];
    memset(entities, 0, sizeof(entities));
    entities[0].id = 10;
    entities[0].model = 1;
    VectorSet(entities[0].origin, 100.0f, -16.0f, 0.0f);
    VectorCopy(entities[0].origin, entities[0].oldorigin);
    entities[1].id = 20;
    entities[1].model = 1;
    VectorSet(entities[1].origin, 140.0f, 16.0f, 0.0f);
    VectorCopy(entities[1].origin, entities[1].oldorigin);

    refdef_t fd;
    memset(&fd, 0, sizeof(fd));
    VectorSet(fd.vieworg, 0.0f, 0.0f, 0.0f);
    fd.dlights = &dl;
    fd.num_dlights = 1;
    fd.entities = entities;
    fd.num_entities = 2;

    shadow_frontend_policy_t policy = make_shadow_policy(6);

    // Frame 1: initial render builds all 6 faces with 2 static casters on +X.
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(mock.rendered_views == 6);

    // Frame 2: reverse entity array order [20, 10]. Order-independent hashes
    // must keep all 6 pages clean (0 re-renders).
    entity_t swapped = entities[0];
    entities[0] = entities[1];
    entities[1] = swapped;
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(mock.rendered_views == 0);
    CHECK(state->stats.reused_views == 6);

    // Frame 3: add a moving dynamic caster on +X (origin != oldorigin).
    // Only face 0 (+X) renders, reusing static layer (dynamic_only == true)
    // with 2 static casters partitioned before 1 dynamic caster.
    memset(&entities[2], 0, sizeof(entities[2]));
    entities[2].id = 30;
    entities[2].model = 1;
    VectorSet(entities[2].origin, 120.0f, 0.0f, 0.0f);
    VectorSet(entities[2].oldorigin, 112.0f, 0.0f, 0.0f);
    fd.num_entities = 3;

    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(mock.rendered_views == 1);
    CHECK(mock.rendered_faces_mask == (1 << 0));
    CHECK(mock.last_static_caster_count == 2);
    CHECK(mock.last_dynamic_caster_count == 1);
    CHECK(!mock.last_static_dirty);
    CHECK(mock.last_dynamic_only);

    // Frame 4: move the dynamic caster again; static layer stays reusable.
    VectorSet(entities[2].oldorigin, 120.0f, 0.0f, 0.0f);
    VectorSet(entities[2].origin, 128.0f, 4.0f, 0.0f);
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(mock.rendered_views == 1);
    CHECK(mock.rendered_faces_mask == (1 << 0));
    CHECK(mock.last_static_caster_count == 2);
    CHECK(mock.last_dynamic_caster_count == 1);
    CHECK(!mock.last_static_dirty);
    CHECK(mock.last_dynamic_only);

    // Reset clears resident pages cleanly so next frame rebuilds all 6 faces.
    ShadowFrontend_Reset(state);
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(mock.rendered_views == 6);

    ShadowFrontend_Shutdown(state);
    free(state);
    return 0;
}

static int test_shadow_frontend_perf06_frustum_cull_lod_and_budget(void)
{
    shadow_frontend_state_t *state = calloc(1, sizeof(*state));
    CHECK(state != NULL);
    ShadowFrontend_Init(state);

    mock_shadow_backend_t mock;
    memset(&mock, 0, sizeof(mock));
    shadow_backend_ops_t ops = {
        .backend_name = "mock",
        .supports_depth_compare_pages = true,
        .supports_moment_pages = true,
        .supports_array_2d_pages = true,
        .max_pages = 32,
        .max_resolution = 1024,
        .userdata = &mock,
        .begin_frame = mock_shadow_begin_frame,
        .resolve_caster_bounds = mock_shadow_resolve_bounds,
        .model_name = mock_shadow_model_name,
        .ensure_page = mock_shadow_ensure_page,
        .render_view = mock_shadow_render_view,
        .end_frame = mock_shadow_end_frame,
        .describe_materialization = mock_shadow_describe,
    };

    // 1. Camera-frustum cube-face culling: camera at origin looking +X, light
    // at (-100, 0, 0) with radius 250 -> -X face is strictly behind camera.
    dlight_t dl = make_point_dlight(0, -100.0f, 0.0f, 0.0f, 10.0f);
    dl.radius = 250.0f;
    dl.sphere[3] = 250.0f;

    refdef_t fd;
    memset(&fd, 0, sizeof(fd));
    VectorSet(fd.vieworg, 0.0f, 0.0f, 0.0f);
    VectorSet(fd.viewangles, 0.0f, 0.0f, 0.0f);
    fd.fov_x = 90.0f;
    fd.fov_y = 60.0f;
    fd.dlights = &dl;
    fd.num_dlights = 1;

    shadow_frontend_policy_t policy = make_shadow_policy(16);
    policy.cull_cube_faces = true;
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(state->view_count < 6);
    CHECK(state->stats.culled_cube_faces >= 1);

    policy.cull_cube_faces = false;
    ShadowFrontend_Reset(state);
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(state->view_count == 6);
    CHECK(state->stats.culled_cube_faces == 0);

    // 2. Distance-based resolution LOD: distant light (> 5 * r) quarters
    // resolution (512 -> 128) when distance_lod is enabled.
    dlight_t far_dl = make_spot_dlight(1, 1600.0f, 0.0f, 0.0f, 45.0f, 10.0f);
    far_dl.radius = 256.0f;
    far_dl.sphere[3] = 256.0f;
    far_dl.shadow_resolution = 512;
    fd.dlights = &far_dl;
    fd.num_dlights = 1;

    policy.distance_lod = true;
    ShadowFrontend_Reset(state);
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(mock.rendered_views == 1);
    CHECK(mock.last_resolution == 128);

    policy.distance_lod = false;
    ShadowFrontend_Reset(state);
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(mock.rendered_views == 1);
    CHECK(mock.last_resolution == 512);

    // 3. Per-frame dynamic update budgeting: 8 resident spot lights all dirtied
    // simultaneously by a moving caster with update_budget = 3 must render 3
    // views and defer 5, then drain over subsequent frames via rotating cursor.
    dlight_t spots[8];
    for (int i = 0; i < 8; i++) {
        spots[i] = make_spot_dlight(i, 100.0f, (float)(i - 4) * 4.0f, 0.0f,
                                    45.0f, 10.0f);
    }
    entity_t mover;
    memset(&mover, 0, sizeof(mover));
    mover.id = 77;
    mover.model = 1;
    VectorSet(mover.origin, 220.0f, 0.0f, 0.0f);
    VectorSet(mover.oldorigin, 216.0f, 0.0f, 0.0f);

    fd.dlights = spots;
    fd.num_dlights = 8;
    fd.entities = &mover;
    fd.num_entities = 1;
    policy.update_budget = 3;

    // Frame 1: new pages are critical and bypass the budget (all 8 render).
    ShadowFrontend_Reset(state);
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(mock.rendered_views == 8);
    CHECK(state->stats.deferred_budget_views == 0);

    // Frame 2: mover shifts; all 8 views dirty dynamically -> 3 render, 5 defer.
    VectorSet(mover.oldorigin, 220.0f, 0.0f, 0.0f);
    VectorSet(mover.origin, 228.0f, 0.0f, 0.0f);
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(mock.rendered_views == 3);
    CHECK(state->stats.deferred_budget_views == 5);

    // Frame 3 (mover now stationary at 228): next 3 deferred views render, 2 left.
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(mock.rendered_views == 3);
    CHECK(state->stats.deferred_budget_views == 2);

    // Frame 4: final 2 deferred views finish; 0 left.
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(mock.rendered_views == 2);
    CHECK(state->stats.deferred_budget_views == 0);

    // Frame 5: steady state, 0 renders.
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(mock.rendered_views == 0);

    ShadowFrontend_Shutdown(state);
    free(state);
    return 0;
}

typedef struct {
    int ensure_calls;
    int render_calls;
    bool reallocated;
    bool render_saw_pre_realloc;
    uint32_t rendered_pages_mask;
    bool rendered_static_dirty[16];
} mock_realloc_backend_t;

static bool mock_realloc_ensure_page(void *userdata, const shadow_view_desc_t *view)
{
    mock_realloc_backend_t *m = userdata;
    m->ensure_calls++;
    // Simulate a later view (page 1) growing the shared texture array.
    if (!m->reallocated && view->page.index == 1) {
        m->reallocated = true;
        return true;
    }
    return m->reallocated;
}

static bool mock_realloc_render_view(void *userdata, const shadow_view_desc_t *view,
                                     const shadow_caster_t *casters,
                                     const int *caster_indices, int caster_count)
{
    mock_realloc_backend_t *m = userdata;
    (void)casters;
    (void)caster_indices;
    (void)caster_count;
    m->render_calls++;
    if (!m->reallocated) {
        m->render_saw_pre_realloc = true;
    }
    if (view->page.index < 16) {
        m->rendered_pages_mask |= (1u << view->page.index);
        m->rendered_static_dirty[view->page.index] = view->static_dirty;
    }
    return true;
}

static int test_shadow_frontend_handedness_and_sun_culling(void)
{
    shadow_frontend_state_t *state = calloc(1, sizeof(*state));
    CHECK(state != NULL);
    ShadowFrontend_Init(state);

    mock_shadow_backend_t mock;
    memset(&mock, 0, sizeof(mock));
    shadow_backend_ops_t ops = {
        .backend_name = "mock",
        .supports_depth_compare_pages = true,
        .supports_moment_pages = true,
        .supports_array_2d_pages = true,
        .max_pages = 32,
        .max_resolution = 1024,
        .userdata = &mock,
        .begin_frame = mock_shadow_begin_frame,
        .resolve_caster_bounds = mock_shadow_resolve_bounds,
        .model_name = mock_shadow_model_name,
        .ensure_page = mock_shadow_ensure_page,
        .render_view = mock_shadow_render_view,
        .end_frame = mock_shadow_end_frame,
        .describe_materialization = mock_shadow_describe,
    };

    dlight_t dlights[2];
    dlights[0] = make_point_dlight(0, 0.0f, 0.0f, 0.0f, 10.0f);
    dlights[1] = make_spot_dlight(1, 64.0f, 32.0f, 16.0f, 40.0f, 10.0f);
    VectorSet(dlights[1].cone, 0.6f, -0.5f, -0.6245f);
    VectorNormalize(dlights[1].cone);

    refdef_t fd;
    memset(&fd, 0, sizeof(fd));
    VectorSet(fd.vieworg, 0.0f, 0.0f, 0.0f);
    fd.fov_x = 90.0f;
    fd.fov_y = 60.0f;
    fd.dlights = dlights;
    fd.num_dlights = 2;

    shadow_frontend_policy_t policy = make_shadow_policy(6);
    policy.sun_enabled = true;
    policy.sun_cascades = 3;
    VectorSet(policy.sun_direction, 0.3f, 0.5f, -1.0f);
    VectorNormalize(policy.sun_direction);

    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    // 6 point faces + 1 cone + 3 sun cascades = 10 views.
    CHECK(state->view_count == 10);

    for (int i = 0; i < state->view_count; i++) {
        const shadow_view_desc_t *v = &state->views[i];
        vec3_t cross;
        CrossProduct(v->axis[1], v->axis[2], cross);
        float det = DotProduct(v->axis[0], cross);
        CHECK(det > 0.999f);
        CHECK(fabsf(VectorLength(v->axis[0]) - 1.0f) < 1e-4f);
        CHECK(fabsf(VectorLength(v->axis[1]) - 1.0f) < 1e-4f);
        CHECK(fabsf(VectorLength(v->axis[2]) - 1.0f) < 1e-4f);
        CHECK(fabsf(DotProduct(v->axis[0], v->axis[1])) < 1e-4f);
        CHECK(fabsf(DotProduct(v->axis[0], v->axis[2])) < 1e-4f);
        CHECK(fabsf(DotProduct(v->axis[1], v->axis[2])) < 1e-4f);

        mat4_t vm;
        Matrix_FromOriginAxis(v->origin, v->axis, vm);
        float mdet = vm[0] * (vm[5] * vm[10] - vm[9] * vm[6])
                   - vm[4] * (vm[1] * vm[10] - vm[9] * vm[2])
                   + vm[8] * (vm[1] * vm[6]  - vm[5] * vm[2]);
        CHECK(mdet > 0.999f);
    }

    // Verify sun near-plane culling (boxes strictly behind near_z must cull).
    shadow_view_desc_t sun_view;
    memset(&sun_view, 0, sizeof(sun_view));
    sun_view.view_type = SHADOW_VIEW_SUN_CASCADE;
    VectorSet(sun_view.origin, 0.0f, 0.0f, -1000.0f);
    VectorSet(sun_view.axis[0], 0.0f, 0.0f, -1.0f);
    VectorSet(sun_view.axis[1], -1.0f, 0.0f, 0.0f);
    VectorSet(sun_view.axis[2], 0.0f, 1.0f, 0.0f);
    sun_view.ortho_size = 512.0f;
    sun_view.near_z = 0.0f;
    sun_view.far_z = 2000.0f;

    shadow_view_cull_t sun_cull;
    ShadowFrontend_InitViewCull(&sun_view, &sun_cull);
    vec3_t in_min = { -16.0f, -16.0f, -100.0f }, in_max = { 16.0f, 16.0f, 100.0f };
    vec3_t below_min = { -16.0f, -16.0f, -1200.0f }, below_max = { 16.0f, 16.0f, -1050.0f };
    vec3_t above_min = { -16.0f, -16.0f, 1100.0f }, above_max = { 16.0f, 16.0f, 1200.0f };
    CHECK(ShadowFrontend_ViewCullTouchesBounds(&sun_cull, in_min, in_max));
    CHECK(!ShadowFrontend_ViewCullTouchesBounds(&sun_cull, below_min, below_max));
    CHECK(!ShadowFrontend_ViewCullTouchesBounds(&sun_cull, above_min, above_max));

    ShadowFrontend_Shutdown(state);
    free(state);
    return 0;
}

static int test_shadow_frontend_motion_tracking_and_static_reuse(void)
{
    shadow_frontend_state_t *state = calloc(1, sizeof(*state));
    CHECK(state != NULL);
    ShadowFrontend_Init(state);

    mock_shadow_backend_t mock;
    memset(&mock, 0, sizeof(mock));
    shadow_backend_ops_t ops = {
        .backend_name = "mock",
        .supports_depth_compare_pages = true,
        .supports_moment_pages = true,
        .supports_array_2d_pages = true,
        .max_pages = 16,
        .max_resolution = 1024,
        .userdata = &mock,
        .begin_frame = mock_shadow_begin_frame,
        .resolve_caster_bounds = mock_shadow_resolve_bounds,
        .model_name = mock_shadow_model_name,
        .ensure_page = mock_shadow_ensure_page,
        .render_view = mock_shadow_render_view,
        .end_frame = mock_shadow_end_frame,
        .describe_materialization = mock_shadow_describe,
    };

    dlight_t dl = make_point_dlight(0, 0.0f, 0.0f, 0.0f, 10.0f);
    entity_t entities[2];
    memset(entities, 0, sizeof(entities));
    entities[0].id = 10;
    entities[0].model = 1;
    VectorSet(entities[0].origin, 100.0f, -16.0f, 0.0f);
    VectorCopy(entities[0].origin, entities[0].oldorigin);
    entities[1].id = 20;
    entities[1].model = 1;
    VectorSet(entities[1].origin, 140.0f, 16.0f, 0.0f);
    VectorCopy(entities[1].origin, entities[1].oldorigin);

    refdef_t fd;
    memset(&fd, 0, sizeof(fd));
    VectorSet(fd.vieworg, 0.0f, 0.0f, 0.0f);
    fd.dlights = &dl;
    fd.num_dlights = 1;
    fd.entities = entities;
    fd.num_entities = 2;

    shadow_frontend_policy_t policy = make_shadow_policy(6);

    // Frame 1: both entities stationary (origin == oldorigin) -> both static.
    entities[0].backlerp = 0.75f;
    entities[1].backlerp = 0.75f;
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(mock.rendered_views == 6);
    CHECK(state->views[0].static_caster_count == 2);
    CHECK(state->views[0].dynamic_caster_count == 0);

    // Frame 1B: varying backlerp while frame == oldframe (as CL_AddPacketEntities
    // does every client frame for stationary props/doors) must keep both static
    // with zero re-renders.
    entities[0].backlerp = 0.25f;
    entities[1].backlerp = 0.25f;
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(mock.rendered_views == 0);
    CHECK(state->views[0].static_caster_count == 2);
    CHECK(state->views[0].dynamic_caster_count == 0);

    // Frame 2: entity 20 moves while origin == oldorigin (matching real Q2
    // CL_AddPacketEntities behavior). It must transition to dynamic!
    VectorSet(entities[1].origin, 144.0f, 16.0f, 0.0f);
    VectorCopy(entities[1].origin, entities[1].oldorigin);
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(mock.rendered_views == 1);
    CHECK(mock.rendered_faces_mask == (1 << 0));
    CHECK(mock.last_static_caster_count == 1);
    CHECK(mock.last_dynamic_caster_count == 1);
    CHECK(mock.last_static_dirty); // static set shrank 2 -> 1 once

    // Frame 3: entity 20 keeps moving (still origin == oldorigin); static layer
    // MUST be reused (static_dirty == false, dynamic_only == true)!
    VectorSet(entities[1].origin, 148.0f, 16.0f, 0.0f);
    VectorCopy(entities[1].origin, entities[1].oldorigin);
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(mock.rendered_views == 1);
    CHECK(mock.rendered_faces_mask == (1 << 0));
    CHECK(mock.last_static_caster_count == 1);
    CHECK(mock.last_dynamic_caster_count == 1);
    CHECK(!mock.last_static_dirty);
    CHECK(mock.last_dynamic_only);

    // Frame 4: entity 20 only rotates in place -> still dynamic, static reused.
    fd.frametime = 1.0f / 60.0f;
    entities[1].angles[1] = 25.0f;
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(mock.rendered_views == 1);
    CHECK(!mock.last_static_dirty);
    CHECK(mock.last_dynamic_only);

    // Hold still inside the 0.25s framerate-independent dynamic hysteresis window
    // (14 frames at 60 Hz = 0.233s): zero re-renders during hold window.
    for (int f = 0; f < 14; f++) {
        ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
        CHECK(mock.rendered_views == 0);
    }

    // Frame 19 (0.267s > 0.25s hold window): entity 20 promotes back to static once,
    // and the following frame renders 0 views.
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    if (mock.rendered_views == 0) {
        // Floating-point edge at 15 * (1/60) == 0.25s exact: one more tick expires it.
        ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    }
    CHECK(mock.rendered_views == 1);
    CHECK(mock.last_static_caster_count == 2);
    CHECK(mock.last_dynamic_caster_count == 0);

    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(mock.rendered_views == 0);

    ShadowFrontend_Shutdown(state);
    free(state);
    return 0;
}

static int test_shadow_frontend_sun_slots_cone_twophase_and_robustness(void)
{
    shadow_frontend_state_t *state = calloc(1, sizeof(*state));
    CHECK(state != NULL);
    ShadowFrontend_Init(state);

    mock_shadow_backend_t mock;
    memset(&mock, 0, sizeof(mock));
    shadow_backend_ops_t ops = {
        .backend_name = "mock",
        .supports_depth_compare_pages = true,
        .supports_moment_pages = true,
        .supports_array_2d_pages = true,
        .max_pages = 16,
        .max_resolution = 1024,
        .userdata = &mock,
        .begin_frame = mock_shadow_begin_frame,
        .resolve_caster_bounds = mock_shadow_resolve_bounds,
        .model_name = mock_shadow_model_name,
        .ensure_page = mock_shadow_ensure_page,
        .render_view = mock_shadow_render_view,
        .end_frame = mock_shadow_end_frame,
        .describe_materialization = mock_shadow_describe,
    };

    // 1. Deterministic sun cascade slot ordering & zero eviction churn.
    refdef_t fd;
    memset(&fd, 0, sizeof(fd));
    VectorSet(fd.vieworg, 0.0f, 0.0f, 0.0f);
    fd.fov_x = 90.0f;
    fd.fov_y = 60.0f;

    shadow_frontend_policy_t policy = make_shadow_policy(6);
    policy.sun_enabled = true;
    policy.sun_cascades = 3;
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(state->view_count == 3);
    CHECK(state->views[0].page.index == 13);
    CHECK(state->views[1].page.index == 14);
    CHECK(state->views[2].page.index == 15);
    uint32_t gen0 = state->views[0].page.generation;

    // Move camera: pages stay at 13, 14, 15 with 0 evictions & stable generation.
    VectorSet(fd.vieworg, 64.0f, 32.0f, 0.0f);
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(state->stats.evictions == 0);
    CHECK(state->views[0].page.index == 13);
    CHECK(state->views[0].page.generation == gen0);

    // Grow sun_cascades 3 -> 4: strict ordered slots 12, 13, 14, 15.
    policy.sun_cascades = 4;
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(state->view_count == 4);
    CHECK(state->views[0].page.index == 12);
    CHECK(state->views[1].page.index == 13);
    CHECK(state->views[2].page.index == 14);
    CHECK(state->views[3].page.index == 15);

    // Shrink sun_cascades 4 -> 2: strict ordered slots 14, 15.
    policy.sun_cascades = 2;
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(state->view_count == 2);
    CHECK(state->views[0].page.index == 14);
    CHECK(state->views[1].page.index == 15);

    // 2. Wide-cone (80 deg) exact ConeIntersectsCaster test:
    // Caster with scale (7, 1, 1) has extents (112, 16, 28) -> radius 116.55.
    // At dist 195, angle 115.5 deg (cos = -0.4305): sin(alpha) = 0.5977
    // (alpha = 36.71 deg). Old (cos(80) - sin(alpha) = -0.4241) falsely culled
    // it; exact cos(80 + 36.71) = -0.4495 includes it and its AABB touches the
    // frustum (x_max = +28.05 >= near_z).
    ShadowFrontend_Reset(state);
    policy.sun_enabled = false;
    dlight_t wide_spot = make_spot_dlight(0, 0.0f, 0.0f, 0.0f, 80.0f, 10.0f);
    entity_t wide_ent;
    memset(&wide_ent, 0, sizeof(wide_ent));
    wide_ent.id = 55;
    wide_ent.model = 1;
    VectorSet(wide_ent.scale, 7.0f, 1.0f, 1.0f);
    VectorSet(wide_ent.origin, -83.95f, 176.0f, -4.0f);
    VectorCopy(wide_ent.origin, wide_ent.oldorigin);
    fd.dlights = &wide_spot;
    fd.num_dlights = 1;
    fd.entities = &wide_ent;
    fd.num_entities = 1;

    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(state->view_count == 1);
    CHECK(state->views[0].caster_count == 1);

    // 3. r_shadow_cull change invalidates cached shadow pages.
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(mock.rendered_views == 0);
    policy.cull_mode = 0;
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(mock.rendered_views == 1);
    policy.cull_mode = 1;

    // 4. NaN dlight sanitization & bounds-only RF_CASTSHADOW fallback.
    ShadowFrontend_Reset(state);
    dlight_t mixed_lights[2];
    mixed_lights[0] = make_spot_dlight(0, NAN, 0.0f, 0.0f, 45.0f, 10.0f);
    mixed_lights[1] = make_spot_dlight(1, 0.0f, 0.0f, 0.0f, 45.0f, NAN);
    mixed_lights[1].sphere[3] = INFINITY;

    entity_t bounds_only_ent;
    memset(&bounds_only_ent, 0, sizeof(bounds_only_ent));
    bounds_only_ent.id = 88;
    bounds_only_ent.model = 0;
    bounds_only_ent.flags = RF_CASTSHADOW;
    VectorSet(bounds_only_ent.origin, 128.0f, 0.0f, 0.0f);
    VectorCopy(bounds_only_ent.origin, bounds_only_ent.oldorigin);

    fd.dlights = mixed_lights;
    fd.num_dlights = 2;
    fd.entities = &bounds_only_ent;
    fd.num_entities = 1;
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(state->light_count == 1);
    CHECK(state->view_count == 1);
    CHECK(state->caster_count == 1);
    CHECK(state->views[0].caster_count == 1);

    // 5. Two-phase RunBackend: reallocation triggered by view 1 must complete
    // BEFORE render_view runs for any view, and view 0 must re-sync & render
    // with static_dirty == true in the same frame.
    ShadowFrontend_Reset(state);
    mock_realloc_backend_t rm;
    memset(&rm, 0, sizeof(rm));
    shadow_backend_ops_t realloc_ops = ops;
    realloc_ops.userdata = &rm;
    realloc_ops.begin_frame = NULL;
    realloc_ops.ensure_page = mock_realloc_ensure_page;
    realloc_ops.render_view = mock_realloc_render_view;
    realloc_ops.end_frame = NULL;

    dlight_t two_spots[2];
    two_spots[0] = make_spot_dlight(0, 0.0f, -64.0f, 0.0f, 45.0f, 10.0f);
    two_spots[1] = make_spot_dlight(1, 0.0f,  64.0f, 0.0f, 45.0f, 10.0f);
    fd.dlights = two_spots;
    fd.num_dlights = 2;
    fd.entities = NULL;
    fd.num_entities = 0;

    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &realloc_ops);
    CHECK(!rm.render_saw_pre_realloc);
    CHECK(rm.render_calls == 2);
    CHECK(rm.rendered_pages_mask == 0x3u);
    CHECK(rm.rendered_static_dirty[0]);
    CHECK(rm.rendered_static_dirty[1]);
    CHECK(rm.ensure_calls == 3); // view 0, view 1 (alloc), Pass 1B view 0 resync

    ShadowFrontend_Shutdown(state);
    free(state);
    return 0;
}

typedef struct {
    uint32_t last_required_pages;
    int begin_calls;
} mock_compact_pages_backend_t;

static void mock_compact_begin_frame(void *userdata,
                                     const shadow_frontend_policy_t *policy,
                                     uint32_t required_page_count)
{
    mock_compact_pages_backend_t *m = userdata;
    (void)policy;
    m->last_required_pages = required_page_count;
    m->begin_calls++;
}

static bool mock_compact_render_view(void *userdata,
                                     const shadow_view_desc_t *view,
                                     const shadow_caster_t *casters,
                                     const int *caster_indices,
                                     int caster_count)
{
    (void)userdata;
    (void)view;
    (void)casters;
    (void)caster_indices;
    (void)caster_count;
    return true;
}

static int test_shadow_frontend_filter_recycle_and_compact_pages(void)
{
    shadow_frontend_state_t *state = calloc(1, sizeof(*state));
    CHECK(state != NULL);
    ShadowFrontend_Init(state);

    mock_compact_pages_backend_t mb;
    memset(&mb, 0, sizeof(mb));
    shadow_backend_ops_t ops = {
        .backend_name = "mock-compact",
        .max_pages = 64,
        .max_resolution = 1024,
        .supports_array_2d_pages = true,
        .supports_depth_compare_pages = true,
        .supports_moment_pages = true,
        .userdata = &mb,
        .begin_frame = mock_compact_begin_frame,
        .render_view = mock_compact_render_view,
    };

    shadow_frontend_policy_t policy = make_shadow_policy(4);
    policy.pcss_max_lights = 1;
    policy.sun_enabled = true;
    policy.sun_cascades = 3;
    policy.cull_cube_faces = false;

    dlight_t spots[2];
    spots[0] = make_spot_dlight(0, 0.0f, -96.0f, 0.0f, 45.0f, 10.0f);
    spots[1] = make_spot_dlight(1, 0.0f,  96.0f, 0.0f, 45.0f, 10.0f);

    refdef_t fd;
    memset(&fd, 0, sizeof(fd));
    fd.fov_x = 90.0f;
    fd.fov_y = 60.0f;
    fd.dlights = spots;
    fd.num_dlights = 2;

    // 1. With 3 sun cascades (logical slots 61..63) + 2 spots (slots 0..1),
    // required_page_count passed to begin_frame must be the compact active view
    // count (5), not 64.
    policy.filter_family = SHADOW_FILTER_PCF;
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(state->view_count == 5);
    CHECK(mb.last_required_pages == 5u);
    CHECK(state->views[0].page.index == 61u);
    CHECK(state->views[1].page.index == 62u);
    CHECK(state->views[2].page.index == 63u);
    CHECK(state->views[3].page.index == 0u);
    CHECK(state->views[4].page.index == 1u);

    // 2. Switching PCF -> VSM -> EVSM -> PCSS -> HARD must invalidate stale
    // filter slots and immediately recycle local slots from index 0 with
    // static_dirty set (never piling up slots 2..9 behind dead entries).
    const shadow_filter_family_t seq[] = {
        SHADOW_FILTER_VSM,
        SHADOW_FILTER_EVSM,
        SHADOW_FILTER_PCSS,
        SHADOW_FILTER_HARD,
        SHADOW_FILTER_PCF,
    };
    for (size_t i = 0; i < q_countof(seq); i++) {
        policy.filter_family = seq[i];
        ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
        CHECK(state->view_count == 5);
        CHECK(mb.last_required_pages == 5u);
        CHECK(state->views[0].page.index == 61u);
        CHECK(state->views[1].page.index == 62u);
        CHECK(state->views[2].page.index == 63u);
        CHECK(state->views[3].page.index == 0u);
        CHECK(state->views[4].page.index == 1u);
        CHECK(state->views[3].static_dirty);
        CHECK(state->views[4].static_dirty);
    }

    ShadowFrontend_Shutdown(state);
    free(state);
    return 0;
}

static int test_shadow_frontend_csm_invariance_lod_hysteresis_and_moving_static_skip(void)
{
    shadow_frontend_state_t *state = calloc(1, sizeof(*state));
    CHECK(state != NULL);
    ShadowFrontend_Init(state);

    mock_shadow_backend_t mock;
    memset(&mock, 0, sizeof(mock));
    shadow_backend_ops_t ops = {
        .backend_name = "mock-r3",
        .supports_depth_compare_pages = true,
        .supports_moment_pages = true,
        .supports_array_2d_pages = true,
        .max_pages = 64,
        .max_resolution = 1024,
        .userdata = &mock,
        .begin_frame = mock_shadow_begin_frame,
        .resolve_caster_bounds = mock_shadow_resolve_bounds,
        .model_name = mock_shadow_model_name,
        .ensure_page = mock_shadow_ensure_page,
        .render_view = mock_shadow_render_view,
        .end_frame = mock_shadow_end_frame,
        .describe_materialization = mock_shadow_describe,
    };

    // 1. Analytic sun CSM sizing is bit-for-bit rotation-invariant across
    // arbitrary camera yaw/pitch/roll angles (eliminates shadow edge shimmer).
    refdef_t fd;
    memset(&fd, 0, sizeof(fd));
    VectorSet(fd.vieworg, 128.0f, -64.0f, 32.0f);
    fd.fov_x = 90.0f;
    fd.fov_y = 60.0f;

    shadow_frontend_policy_t policy = make_shadow_policy(6);
    policy.sun_enabled = true;
    policy.sun_cascades = 3;
    policy.sun_resolution = 1024;
    policy.sun_distance = 4096.0f;
    policy.sun_size = 128.0f; // small floor so frustum bounding sphere governs size

    float ref_ortho[3] = {0};
    float ref_far[3] = {0};
    const vec3_t test_angles[4] = {
        {   0.0f,    0.0f,   0.0f },
        {  37.0f,   53.0f,   0.0f },
        { -60.0f,  142.0f,  15.0f },
        {  85.0f, -123.0f, -20.0f },
    };
    for (int a = 0; a < 4; a++) {
        VectorCopy(test_angles[a], fd.viewangles);
        ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
        CHECK(state->view_count == 3);
        for (int c = 0; c < 3; c++) {
            CHECK(state->views[c].view_type == SHADOW_VIEW_SUN_CASCADE);
            if (a == 0) {
                ref_ortho[c] = state->views[c].ortho_size;
                ref_far[c] = state->views[c].far_z;
                CHECK(ref_ortho[c] > 128.0f);
            } else {
                CHECK(fabsf(state->views[c].ortho_size - ref_ortho[c]) < 1e-4f);
                CHECK(fabsf(state->views[c].far_z - ref_far[c]) < 1e-4f);
            }
        }
    }

    // 2. Continuously moving views skip static-layer copy/split; once settled,
    // they skip rendering when idle and re-enable static caching on the next
    // dynamic-caster update.
    ShadowFrontend_Reset(state);
    memset(&fd, 0, sizeof(fd));
    VectorSet(fd.vieworg, 0.0f, 0.0f, 0.0f);
    fd.fov_x = 90.0f;
    fd.fov_y = 60.0f;

    policy = make_shadow_policy(6);
    policy.sun_enabled = false;
    policy.distance_lod = false;

    dlight_t mover = make_spot_dlight(0, 0.0f, 0.0f, 0.0f, 45.0f, 10.0f);
    mover.shadow = DL_SHADOW_DYNAMIC;
    entity_t anim_ent;
    memset(&anim_ent, 0, sizeof(anim_ent));
    anim_ent.id = 77;
    anim_ent.model = 1;
    anim_ent.frame = 0;
    anim_ent.oldframe = 0;
    VectorSet(anim_ent.origin, 160.0f, 0.0f, 0.0f);
    VectorCopy(anim_ent.origin, anim_ent.oldorigin);
    fd.dlights = &mover;
    fd.num_dlights = 1;
    fd.entities = &anim_ent;
    fd.num_entities = 1;

    // Frame 1: initial page caches static layer.
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(state->view_count == 1);
    CHECK(!state->views[0].skip_static_save);
    CHECK(state->views[0].static_dirty);

    // Frame 2: first move (consecutive_light_moves == 1) still saves static.
    mover.origin[0] += 16.0f;
    mover.sphere[0] = mover.origin[0];
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(!state->views[0].skip_static_save);

    // Frame 3 & 4: continuous motion skips static-layer split & copy.
    mover.origin[0] += 16.0f;
    mover.sphere[0] = mover.origin[0];
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(state->views[0].skip_static_save);
    CHECK(state->views[0].static_dirty);

    mover.origin[0] += 16.0f;
    mover.sphere[0] = mover.origin[0];
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(state->views[0].skip_static_save);

    // Frame 5: light stops with nothing changing -> zero render work!
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(state->views[0].dirty_reasons == SHADOW_DIRTY_NONE);
    CHECK(mock.rendered_views == 0);

    // Frame 6: caster animates while light is settled -> saves static once.
    anim_ent.oldframe = 0;
    anim_ent.frame = 1;
    anim_ent.backlerp = 0.5f;
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(!state->views[0].skip_static_save);
    CHECK(state->views[0].static_dirty);
    CHECK(!state->views[0].dynamic_only);
    CHECK(mock.rendered_views == 1);

    // Frame 7: caster keeps animating -> dynamic_only reuses static cache!
    anim_ent.oldframe = 1;
    anim_ent.frame = 2;
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(!state->views[0].skip_static_save);
    CHECK(!state->views[0].static_dirty);
    CHECK(state->views[0].dynamic_only);
    CHECK(mock.rendered_views == 1);

    // 3. Distance-LOD hysteresis prevents resolution thrashing across 2.5*r.
    ShadowFrontend_Reset(state);
    memset(&fd, 0, sizeof(fd));
    fd.fov_x = 90.0f;
    fd.fov_y = 60.0f;
    policy = make_shadow_policy(6);
    policy.distance_lod = true;
    policy.cull_cube_faces = false;

    dlight_t lod_light = make_spot_dlight(0, 0.0f, 0.0f, 0.0f, 45.0f, 10.0f);
    lod_light.radius = 100.0f;
    lod_light.sphere[3] = 100.0f;
    lod_light.shadow_resolution = 512;
    fd.dlights = &lod_light;
    fd.num_dlights = 1;

    VectorSet(fd.vieworg, 200.0f, 0.0f, 0.0f); // 2.0 * r -> 512
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(state->views[0].resolution == 512);

    VectorSet(fd.vieworg, 260.0f, 0.0f, 0.0f); // 2.6 * r (< 2.75 * r) -> stays 512
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(state->views[0].resolution == 512);

    VectorSet(fd.vieworg, 285.0f, 0.0f, 0.0f); // 2.85 * r (> 2.75 * r) -> drops to 256
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(state->views[0].resolution == 256);

    VectorSet(fd.vieworg, 240.0f, 0.0f, 0.0f); // 2.4 * r (> 2.25 * r) -> stays 256
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(state->views[0].resolution == 256);

    VectorSet(fd.vieworg, 215.0f, 0.0f, 0.0f); // 2.15 * r (< 2.25 * r) -> returns to 512
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(state->views[0].resolution == 512);

    // 4. Filter-aware cube-face guard band widens for PCSS vs PCF.
    ShadowFrontend_Reset(state);
    memset(&fd, 0, sizeof(fd));
    fd.fov_x = 90.0f;
    fd.fov_y = 60.0f;
    policy = make_shadow_policy(6);
    policy.distance_lod = false;
    policy.cull_cube_faces = false;
    policy.pcss_max_lights = 1;
    policy.softness = 1.0f;

    dlight_t pt = make_point_dlight(0, 128.0f, 0.0f, 0.0f, 10.0f);
    pt.shadow_resolution = 256;
    fd.dlights = &pt;
    fd.num_dlights = 1;

    policy.filter_family = SHADOW_FILTER_PCF;
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(state->view_count == 6);
    float pcf_fov = state->views[0].fov_x;

    policy.filter_family = SHADOW_FILTER_PCSS;
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(state->view_count == 6);
    float pcss_fov = state->views[0].fov_x;
    CHECK(pcss_fov > pcf_fov);
    CHECK(pcss_fov >= 94.0f && pcss_fov <= 106.0f);

    ShadowFrontend_Shutdown(state);
    free(state);
    return 0;
}

static int test_shadow_frontend_hierarchical_cull_pssm_and_cone_guard(void)
{
    // 1. 3-state hierarchical frustum classification for ortho sun & perspective.
    {
        shadow_view_desc_t sun_view;
        memset(&sun_view, 0, sizeof(sun_view));
        sun_view.view_type = SHADOW_VIEW_SUN_CASCADE;
        VectorSet(sun_view.origin, 0.0f, 0.0f, 0.0f);
        VectorSet(sun_view.axis[0], -1.0f, 0.0f, 0.0f);
        VectorSet(sun_view.axis[1], 0.0f, -1.0f, 0.0f);
        VectorSet(sun_view.axis[2], 0.0f, 0.0f, 1.0f);
        sun_view.ortho_size = 512.0f;
        sun_view.near_z = 0.0f;
        sun_view.far_z = 512.0f;

        shadow_view_cull_t sun_cull;
        ShadowFrontend_InitViewCull(&sun_view, &sun_cull);

        const vec3_t inside_min = {  64.0f, -64.0f, -64.0f };
        const vec3_t inside_max = { 192.0f,  64.0f,  64.0f };
        CHECK(ShadowFrontend_ViewCullClassifyBounds(&sun_cull, inside_min, inside_max) ==
              SHADOW_CULL_INSIDE);
        CHECK(ShadowFrontend_ViewCullTouchesBounds(&sun_cull, inside_min, inside_max));

        const vec3_t cross_min = {  64.0f, 200.0f, -32.0f };
        const vec3_t cross_max = { 192.0f, 320.0f,  32.0f };
        CHECK(ShadowFrontend_ViewCullClassifyBounds(&sun_cull, cross_min, cross_max) ==
              SHADOW_CULL_INTERSECT);
        CHECK(ShadowFrontend_ViewCullTouchesBounds(&sun_cull, cross_min, cross_max));

        const vec3_t out_side_min = {  64.0f, 300.0f, -32.0f };
        const vec3_t out_side_max = { 192.0f, 400.0f,  32.0f };
        CHECK(ShadowFrontend_ViewCullClassifyBounds(&sun_cull, out_side_min, out_side_max) ==
              SHADOW_CULL_OUTSIDE);
        CHECK(!ShadowFrontend_ViewCullTouchesBounds(&sun_cull, out_side_min, out_side_max));

        const vec3_t behind_min = { -200.0f, -32.0f, -32.0f };
        const vec3_t behind_max = {  -64.0f,  32.0f,  32.0f };
        CHECK(ShadowFrontend_ViewCullClassifyBounds(&sun_cull, behind_min, behind_max) ==
              SHADOW_CULL_OUTSIDE);
    }

    /* Verify FitSunCascade pulls up-sun depth past tall world roofs and keeps
     * fitted cascades strictly sharper than the whole-map far cascade. */
    {
        shadow_frontend_state_t *st = calloc(1, sizeof(*st));
        CHECK(st != NULL);
        ShadowFrontend_Init(st);
        mock_shadow_backend_t mock;
        memset(&mock, 0, sizeof(mock));
        shadow_backend_ops_t ops = {
            .backend_name = "mock-csm",
            .supports_depth_compare_pages = true,
            .supports_moment_pages = true,
            .supports_array_2d_pages = true,
            .max_pages = 32,
            .max_resolution = 1024,
            .userdata = &mock,
            .begin_frame = mock_shadow_begin_frame,
            .resolve_caster_bounds = mock_shadow_resolve_bounds,
            .model_name = mock_shadow_model_name,
            .ensure_page = mock_shadow_ensure_page,
            .render_view = mock_shadow_render_view,
            .end_frame = mock_shadow_end_frame,
            .describe_materialization = mock_shadow_describe,
        };
        bsp_t tall_bsp;
        memset(&tall_bsp, 0, sizeof(tall_bsp));
        mnode_t root;
        memset(&root, 0, sizeof(root));
        VectorSet(root.mins, -1000.0f, -1000.0f, -128.0f);
        VectorSet(root.maxs,  1000.0f,  1000.0f, 1200.0f);
        tall_bsp.nodes = &root;
        tall_bsp.numnodes = 1;

        refdef_t fd;
        memset(&fd, 0, sizeof(fd));
        VectorSet(fd.vieworg, 0.0f, 0.0f, 32.0f);
        VectorSet(fd.viewangles, 0.0f, 0.0f, 0.0f);
        fd.fov_x = 100.0f;
        fd.fov_y = 65.0f;

        shadow_frontend_policy_t pol = make_shadow_policy(6);
        pol.sun_enabled = true;
        pol.sun_cascades = 3;
        pol.sun_resolution = 1024;
        pol.sun_distance = 4096.0f;
        pol.sun_size = 2048.0f;
        pol.csm_far_map = true;
        pol.csm_stable_cascades = 2;
        VectorSet(pol.sun_direction, 0.0f, 0.0f, -1.0f);

        ShadowFrontend_BuildFrame(st, &fd, &tall_bsp, &pol, &ops);
        CHECK(st->view_count == 3);
        /* Fitted cascades stay strictly tighter than whole-map far cascade */
        CHECK(st->views[0].ortho_size < st->views[1].ortho_size);
        CHECK(st->views[1].ortho_size <= st->views[2].ortho_size * 1.05f);
        CHECK(st->views[1].ortho_size < 3000.0f);

        /* High roof at z=1150 directly above camera must be inside Cascade 0! */
        shadow_view_cull_t c0_cull;
        ShadowFrontend_InitViewCull(&st->views[0], &c0_cull);
        const vec3_t roof_min = { -64.0f, -64.0f, 1100.0f };
        const vec3_t roof_max = {  64.0f,  64.0f, 1180.0f };
        CHECK(ShadowFrontend_ViewCullTouchesBounds(&c0_cull, roof_min, roof_max));

        ShadowFrontend_Shutdown(st);
        free(st);
    }

    {
        shadow_view_desc_t spot_view;
        memset(&spot_view, 0, sizeof(spot_view));
        spot_view.view_type = SHADOW_VIEW_CONE;
        VectorSet(spot_view.origin, 0.0f, 0.0f, 0.0f);
        VectorSet(spot_view.axis[0], 1.0f, 0.0f, 0.0f);
        VectorSet(spot_view.axis[1], 0.0f, 1.0f, 0.0f);
        VectorSet(spot_view.axis[2], 0.0f, 0.0f, 1.0f);
        spot_view.fov_x = 90.0f;
        spot_view.fov_y = 90.0f;
        spot_view.near_z = 8.0f;
        spot_view.far_z = 512.0f;

        shadow_view_cull_t spot_cull;
        ShadowFrontend_InitViewCull(&spot_view, &spot_cull);

        const vec3_t inside_min = { 120.0f, -20.0f, -20.0f };
        const vec3_t inside_max = { 200.0f,  20.0f,  20.0f };
        CHECK(ShadowFrontend_ViewCullClassifyBounds(&spot_cull, inside_min, inside_max) ==
              SHADOW_CULL_INSIDE);

        const vec3_t side_cross_min = { 120.0f, 100.0f, -20.0f };
        const vec3_t side_cross_max = { 200.0f, 220.0f,  20.0f };
        CHECK(ShadowFrontend_ViewCullClassifyBounds(&spot_cull, side_cross_min, side_cross_max) ==
              SHADOW_CULL_INTERSECT);

        // Straddling the far sphere must classify as INTERSECT, never INSIDE.
        const vec3_t far_cross_min = { 480.0f, -20.0f, -20.0f };
        const vec3_t far_cross_max = { 540.0f,  20.0f,  20.0f };
        CHECK(ShadowFrontend_ViewCullClassifyBounds(&spot_cull, far_cross_min, far_cross_max) ==
              SHADOW_CULL_INTERSECT);

        const vec3_t outside_min = { 120.0f, 300.0f, -20.0f };
        const vec3_t outside_max = { 200.0f, 400.0f,  20.0f };
        CHECK(ShadowFrontend_ViewCullClassifyBounds(&spot_cull, outside_min, outside_max) ==
              SHADOW_CULL_OUTSIDE);

        const vec3_t behind_min = { -100.0f, -20.0f, -20.0f };
        const vec3_t behind_max = {  -20.0f,  20.0f,  20.0f };
        CHECK(ShadowFrontend_ViewCullClassifyBounds(&spot_cull, behind_min, behind_max) ==
              SHADOW_CULL_OUTSIDE);
    }

    shadow_frontend_state_t *state = calloc(1, sizeof(*state));
    CHECK(state != NULL);
    ShadowFrontend_Init(state);

    mock_shadow_backend_t mock;
    memset(&mock, 0, sizeof(mock));
    shadow_backend_ops_t ops = {
        .backend_name = "mock-r4",
        .supports_depth_compare_pages = true,
        .supports_moment_pages = true,
        .supports_array_2d_pages = true,
        .max_pages = 64,
        .max_resolution = 1024,
        .userdata = &mock,
        .begin_frame = mock_shadow_begin_frame,
        .resolve_caster_bounds = mock_shadow_resolve_bounds,
        .model_name = mock_shadow_model_name,
        .ensure_page = mock_shadow_ensure_page,
        .render_view = mock_shadow_render_view,
        .end_frame = mock_shadow_end_frame,
        .describe_materialization = mock_shadow_describe,
    };

    // 2. PSSM lambda=0.75 + split-proportional policy_min_size tightens
    // Cascade 0 dramatically below sun_size/3 while keeping Cascade 2 >= sun_size.
    refdef_t fd;
    memset(&fd, 0, sizeof(fd));
    VectorSet(fd.vieworg, 0.0f, 0.0f, 0.0f);
    VectorSet(fd.viewangles, 0.0f, 0.0f, 0.0f);
    fd.fov_x = 90.0f;
    fd.fov_y = 60.0f;

    shadow_frontend_policy_t policy = make_shadow_policy(6);
    policy.sun_enabled = true;
    policy.sun_cascades = 3;
    policy.sun_resolution = 1024;
    policy.sun_distance = 4096.0f;
    policy.sun_size = 4096.0f;

    entity_t static_ent;
    memset(&static_ent, 0, sizeof(static_ent));
    static_ent.id = 42;
    static_ent.model = 1;
    VectorSet(static_ent.origin, 160.0f, 0.0f, 0.0f);
    VectorCopy(static_ent.origin, static_ent.oldorigin);
    fd.entities = &static_ent;
    fd.num_entities = 1;

    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(state->view_count == 3);
    CHECK(state->views[0].ortho_size < 1200.0f);
    CHECK(state->views[0].ortho_size < state->views[1].ortho_size);
    CHECK(state->views[1].ortho_size < state->views[2].ortho_size);
    CHECK(state->views[2].ortho_size >= 4096.0f - 1e-3f);

    // 3. Precomputed caster->hash64 is non-zero and invariant across frames.
    CHECK(state->caster_count == 1);
    const uint64_t hash0 = state->casters[0].hash64;
    CHECK(hash0 != 0u);
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(state->caster_count == 1);
    CHECK(state->casters[0].hash64 == hash0);
    CHECK(mock.rendered_views == 0);

    // 4. Widened 5.0 deg ConeIntersectsCaster guard retains casters sitting
    // inside a high-softness cone's 4.5 deg guard band (between +3.0 and +4.5 deg).
    ShadowFrontend_Reset(state);
    memset(&fd, 0, sizeof(fd));
    VectorSet(fd.vieworg, 0.0f, 0.0f, 0.0f);
    fd.fov_x = 90.0f;
    fd.fov_y = 60.0f;

    policy = make_shadow_policy(6);
    policy.sun_enabled = false;
    policy.softness = 4.0f; // cone guard band = 4.5 deg

    dlight_t guard_spot = make_spot_dlight(0, 0.0f, 0.0f, 0.0f, 55.0f, 10.0f);
    guard_spot.radius = 512.0f;
    guard_spot.sphere[3] = 512.0f;
    guard_spot.shadow_resolution = 128;

    const float angle_rad = DEG2RAD(58.8f);
    entity_t edge_ent;
    memset(&edge_ent, 0, sizeof(edge_ent));
    edge_ent.id = 99;
    edge_ent.model = 1;
    VectorSet(edge_ent.scale, 0.05f, 0.05f, 0.05f);
    VectorSet(edge_ent.origin, 300.0f * cosf(angle_rad),
              300.0f * sinf(angle_rad), 0.0f);
    VectorCopy(edge_ent.origin, edge_ent.oldorigin);

    fd.dlights = &guard_spot;
    fd.num_dlights = 1;
    fd.entities = &edge_ent;
    fd.num_entities = 1;

    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(state->view_count == 1);
    CHECK(state->views[0].fov_x >= 118.5f);
    CHECK(state->views[0].caster_count == 1);

    ShadowFrontend_Shutdown(state);
    free(state);
    return 0;
}

static int test_dof_dispatch_math(void)
{
    // Spec resolution divisor: max(1, (uint32_t)(height / 400.0 + 0.5))
    CHECK(R_CalcDofResolutionDivisor(0) == 1u);
    CHECK(R_CalcDofResolutionDivisor(200) == 1u);
    CHECK(R_CalcDofResolutionDivisor(400) == 1u);
    CHECK(R_CalcDofResolutionDivisor(720) == 2u);
    CHECK(R_CalcDofResolutionDivisor(1080) == 3u);
    CHECK(R_CalcDofResolutionDivisor(1440) == 4u);
    CHECK(R_CalcDofResolutionDivisor(2160) == 5u);

    // Downsample extent safety at small and standard window dimensions.
    uint32_t div = 0, dw = 0, dh = 0;
    R_CalcDofDownsampleExtent(1280, 720, &div, &dw, &dh);
    CHECK(div == 2u && dw == 640u && dh == 360u);
    R_CalcDofDownsampleExtent(1920, 1080, &div, &dw, &dh);
    CHECK(div == 3u && dw == 640u && dh == 360u);
    R_CalcDofDownsampleExtent(3840, 2160, &div, &dw, &dh);
    CHECK(div == 5u && dw == 768u && dh == 432u);
    R_CalcDofDownsampleExtent(1, 1, &div, &dw, &dh);
    CHECK(div == 1u && dw == 1u && dh == 1u);
    R_CalcDofDownsampleExtent(0, 0, &div, &dw, &dh);
    CHECK(div == 1u && dw == 1u && dh == 1u);

    // Master toggle off skips completely even with full wheel intensity.
    r_dof_dispatch_t d = R_BuildDofDispatchParams(
        false, 1, 1.0f, 6.0f, 100.0f, 500.0f, 1280, 720);
    CHECK(!d.active);

    // Split-screen (> 1 view) skips completely.
    d = R_BuildDofDispatchParams(
        true, 2, 1.0f, 6.0f, 100.0f, 500.0f, 1280, 720);
    CHECK(!d.active);

    // Closed wheel with default r_dofBlurRange == 0 skips completely.
    d = R_BuildDofDispatchParams(
        true, 1, 0.0f, 0.0f, 0.0f, 0.0f, 1280, 720);
    CHECK(!d.active);

    // Wheel fully open: blur_range = 1.0 * 4.0 + 2.0 = 6.0 (overrides manual cvar),
    // focus_distance <= 0 -> 0.0, focus_range <= 0 -> 1000.0, luma_strength = 2.0.
    d = R_BuildDofDispatchParams(
        true, 1, 1.0f, 0.5f, -50.0f, 0.0f, 1280, 720);
    CHECK(d.active);
    CHECK(fabsf(d.blur_range - 6.0f) < 1e-5f);
    CHECK(fabsf(d.focus_distance - 0.0f) < 1e-5f);
    CHECK(fabsf(d.focus_range - 1000.0f) < 1e-5f);
    CHECK(fabsf(d.luma_strength - 2.0f) < 1e-5f);
    CHECK(d.resolution_divisor == 2u);
    CHECK(d.downsample_width == 640u);
    CHECK(d.downsample_height == 360u);

    // First active wheel frame (intensity ~ 0.0001 -> blur_range ~ 2.0, luma ~ 1.333...).
    d = R_BuildDofDispatchParams(
        true, 0, 0.0001f, 0.0f, 0.0f, -10.0f, 1920, 1080);
    CHECK(d.active);
    CHECK(fabsf(d.blur_range - 2.0004f) < 1e-4f);
    CHECK(fabsf(d.focus_range - 1000.0f) < 1e-5f);
    CHECK(fabsf(d.luma_strength - (2.0004f / 6.0f + 1.0f)) < 1e-4f);
    CHECK(d.resolution_divisor == 3u);

    // Manual debug tuning when wheels are closed.
    d = R_BuildDofDispatchParams(
        true, 1, 0.0f, 3.0f, 250.0f, 400.0f, 2560, 1440);
    CHECK(d.active);
    CHECK(fabsf(d.blur_range - 3.0f) < 1e-5f);
    CHECK(fabsf(d.focus_distance - 250.0f) < 1e-5f);
    CHECK(fabsf(d.focus_range - 400.0f) < 1e-5f);
    CHECK(fabsf(d.luma_strength - 1.5f) < 1e-5f);
    CHECK(d.resolution_divisor == 4u);
    CHECK(d.downsample_width == 640u);
    CHECK(d.downsample_height == 360u);

    // Unclamped large manual blur_range clamps luma_strength cleanly to 2.0.
    d = R_BuildDofDispatchParams(
        true, 1, 0.0f, 12.0f, 0.0f, 0.0f, 640, 200);
    CHECK(d.active);
    CHECK(fabsf(d.blur_range - 12.0f) < 1e-5f);
    CHECK(fabsf(d.luma_strength - 2.0f) < 1e-5f);
    CHECK(d.resolution_divisor == 1u);

    return 0;
}

static void mat4_mul_vec4(const mat4_t m, const float v[4], float out[4])
{
    for (int r = 0; r < 4; ++r) {
        out[r] = m[0 * 4 + r] * v[0] + m[1 * 4 + r] * v[1] +
                 m[2 * 4 + r] * v[2] + m[3 * 4 + r] * v[3];
    }
}

static int test_perf07_view_proj_and_push_equivalence(void)
{
    refdef_t fd;
    memset(&fd, 0, sizeof(fd));
    VectorSet(fd.vieworg, 128.0f, -256.0f, 64.0f);
    VectorSet(fd.viewangles, -15.0f, 37.0f, 5.0f);
    fd.fov_x = 95.0f;
    fd.fov_y = 63.0f;

    renderer_view_push_t vp;
    R_BuildViewPush(&fd, 4.0f, 8192.0f, &vp);

    renderer_view_proj_push_t vpp;
    R_BuildViewProjPush(&vp, &vpp);

    renderer_world_push_t wp;
    R_BuildWorldPush(&vp, &wp);

    renderer_particle_push_t pp;
    R_BuildParticlePush(&vp, &pp);

    const float pts[3][4] = {
        { 320.0f, -100.0f, 96.0f, 1.0f },
        { -42.0f, 512.0f, -30.0f, 1.0f },
        { 128.0f, -256.0f, 200.0f, 1.0f },
    };
    for (int i = 0; i < 3; ++i) {
        float vspace[4], expected[4], actual[4];
        mat4_mul_vec4(vp.view, pts[i], vspace);
        mat4_mul_vec4(vp.proj, vspace, expected);
        mat4_mul_vec4(vpp.view_proj, pts[i], actual);
        for (int c = 0; c < 4; ++c) {
            CHECK(fabsf(expected[c] - actual[c]) < 1e-3f);
            CHECK(fabsf(wp.view_proj[c] - vpp.view_proj[c]) < 1e-6f);
            CHECK(fabsf(pp.view_proj[c] - vpp.view_proj[c]) < 1e-6f);
        }
    }

    // Verify sky_view_proj strips camera translation.
    const float sky_dir[4] = { 0.6f, -0.5f, 0.6245f, 1.0f };
    float sky_view[4] = {
        vp.view[0] * sky_dir[0] + vp.view[4] * sky_dir[1] + vp.view[8] * sky_dir[2],
        vp.view[1] * sky_dir[0] + vp.view[5] * sky_dir[1] + vp.view[9] * sky_dir[2],
        vp.view[2] * sky_dir[0] + vp.view[6] * sky_dir[1] + vp.view[10] * sky_dir[2],
        1.0f,
    };
    float sky_expected[4], sky_actual[4];
    mat4_mul_vec4(vp.proj, sky_view, sky_expected);
    mat4_mul_vec4(wp.sky_view_proj, sky_dir, sky_actual);
    for (int c = 0; c < 4; ++c) {
        CHECK(fabsf(sky_expected[c] - sky_actual[c]) < 1e-4f);
    }

    // Verify particle billboard basis matches view matrix rows.
    CHECK(fabsf(pp.right[0] + vp.view[0]) < 1e-6f);
    CHECK(fabsf(pp.right[1] + vp.view[4]) < 1e-6f);
    CHECK(fabsf(pp.right[2] + vp.view[8]) < 1e-6f);
    CHECK(fabsf(pp.up[0] - vp.view[1]) < 1e-6f);
    CHECK(fabsf(pp.up[1] - vp.view[5]) < 1e-6f);
    CHECK(fabsf(pp.up[2] - vp.view[9]) < 1e-6f);
    return 0;
}

static int test_perf07_light_cluster_frustum_and_stress(void)
{
    refdef_t fd;
    memset(&fd, 0, sizeof(fd));
    VectorSet(fd.vieworg, 0.0f, 0.0f, 0.0f);
    VectorSet(fd.viewangles, 0.0f, 0.0f, 0.0f); // forward=+X, left=+Y, up=+Z
    fd.fov_x = 90.0f;
    fd.fov_y = 90.0f;

    renderer_light_cluster_uniform_t u_gl, u_vk;
    R_BuildLightClusterUniform(&fd, 4.0f, 4096.0f, 0.0f, 0.0f,
                               1280.0f, 720.0f, 1.0f, false, true, &u_gl);
    R_BuildLightClusterUniform(&fd, 4.0f, 4096.0f, 0.0f, 0.0f,
                               1280.0f, 720.0f, 1.0f, true, true, &u_vk);

    CHECK(u_gl.view_origin[3] > 0.5f);
    CHECK(u_gl.view_forward[3] < 0.5f);
    CHECK(u_vk.view_forward[3] > 0.5f);
    CHECK(fabsf(u_gl.view_right[3] - 1.0f) < 1e-4f);
    CHECK(fabsf(u_gl.view_up[3] - 1.0f) < 1e-4f);

    // 48 lights:
    //  0: center at depth 200, radius 32
    //  1: upper-left (+Z, +Y in Quake = -right, +up) at depth 200, radius 24
    //  2: ultra-near depth 0.5 (< znear), radius 16
    //  3: far depth 9000 (> zfar), radius 64
    //  4: behind camera depth -500, radius 32 (must cull everywhere)
    // 45: high-word bit test at center depth 200, radius 32
    float lights[48][4];
    memset(lights, 0, sizeof(lights));
    lights[0][0] = 200.0f; lights[0][1] = 0.0f;   lights[0][2] = 0.0f;   lights[0][3] = 32.0f;
    lights[1][0] = 200.0f; lights[1][1] = 150.0f; lights[1][2] = 150.0f; lights[1][3] = 24.0f;
    lights[2][0] = 0.5f;   lights[2][1] = 0.0f;   lights[2][2] = 0.0f;   lights[2][3] = 16.0f;
    lights[3][0] = 9000.0f;lights[3][1] = 0.0f;   lights[3][2] = 0.0f;   lights[3][3] = 64.0f;
    lights[4][0] = -500.0f;lights[4][1] = 0.0f;   lights[4][2] = 0.0f;   lights[4][3] = 32.0f;
    lights[45][0]= 200.0f; lights[45][1]= 0.0f;   lights[45][2]= 0.0f;   lights[45][3]= 32.0f;

    uint32_t masks_gl[R_LIGHT_CLUSTER_COUNT][2];
    uint32_t masks_vk[R_LIGHT_CLUSTER_COUNT][2];
    R_LightClusterComputeCpu(&u_gl, lights, 48, masks_gl);
    R_LightClusterComputeCpu(&u_vk, lights, 48, masks_vk);

    const int slice_200 = Q_clip(
        (int)floorf(log2f(200.0f) * u_gl.depth_params[2] + u_gl.depth_params[3]),
        0, (int)R_LIGHT_CLUSTER_Z - 1);
    const uint32_t center_idx = 8u + 4u * 16u + (uint32_t)slice_200 * 128u;
    CHECK((masks_gl[center_idx][0] & 1u) != 0u);
    CHECK((masks_vk[center_idx][0] & 1u) != 0u);
    CHECK((masks_gl[center_idx][1] & (1u << (45u - 32u))) != 0u);
    CHECK((masks_vk[center_idx][1] & (1u << (45u - 32u))) != 0u);

    // Light 1 (upper-left: x_v=-150, y_v=+150, d=200 => ndc_x=-0.75, ndc_y=+0.75):
    // GL bottom-up: tile_x=2, tile_y=7; VK top-down: tile_x=2, tile_y=0.
    const uint32_t ul_gl_idx = 2u + 7u * 16u + (uint32_t)slice_200 * 128u;
    const uint32_t ul_vk_idx = 2u + 0u * 16u + (uint32_t)slice_200 * 128u;
    CHECK((masks_gl[ul_gl_idx][0] & (1u << 1)) != 0u);
    CHECK((masks_gl[ul_vk_idx][0] & (1u << 1)) == 0u);
    CHECK((masks_vk[ul_vk_idx][0] & (1u << 1)) != 0u);
    CHECK((masks_vk[ul_gl_idx][0] & (1u << 1)) == 0u);

    // Ultra-near light 2 hits slice 0; far light 3 hits slice 23.
    CHECK((masks_gl[8u + 4u * 16u + 0u * 128u][0] & (1u << 2)) != 0u);
    CHECK((masks_gl[8u + 4u * 16u + 23u * 128u][0] & (1u << 3)) != 0u);

    // Behind-camera light 4 hits zero clusters, and light 0 stays tightly culled.
    uint32_t light0_hits = 0u;
    for (uint32_t idx = 0; idx < R_LIGHT_CLUSTER_COUNT; ++idx) {
        CHECK((masks_gl[idx][0] & (1u << 4)) == 0u);
        CHECK((masks_vk[idx][0] & (1u << 4)) == 0u);
        if (masks_gl[idx][0] & 1u) {
            light0_hits++;
        }
    }
    CHECK(light0_hits > 0u && light0_hits < 200u);

    // Stress dlight generator: preserves existing lights, clamps, deterministic.
    dlight_t existing[2];
    memset(existing, 0, sizeof(existing));
    VectorSet(existing[0].origin, 10.0f, 20.0f, 30.0f);
    existing[0].radius = 123.0f;
    fd.dlights = existing;
    fd.num_dlights = 1;

    dlight_t out_a[MAX_DLIGHTS], out_b[MAX_DLIGHTS];
    int count_a = R_BuildStressDlights(&fd, 64, out_a, MAX_DLIGHTS);
    int count_b = R_BuildStressDlights(&fd, 128, out_b, MAX_DLIGHTS);
    CHECK(count_a == MAX_DLIGHTS);
    CHECK(count_b == MAX_DLIGHTS);
    CHECK(fabsf(out_a[0].radius - 123.0f) < 1e-6f);
    CHECK(memcmp(out_a, out_b, sizeof(out_a)) == 0);
    return 0;
}

static int test_blendo_planar_shadows(void)
{
    const vec3_t up = { 0, 0, 1 }, down = { 0, 0, -1 }, ramp = { 0.6f, 0, 0.8f };
    CHECK(R_PlanarShadowSlope(false, up) == 0);
    CHECK(R_PlanarShadowSlope(true, ramp) == 0);
    CHECK(R_PlanarShadowSlope(true, up) == R_PlanarShadowSlope(true, down));
    CHECK(fabsf(64.0f * R_PlanarShadowSlope(true, up) - 45.25483f) < 1e-4f);
    return 0;
}

static int test_bloom_params_math(void)
{
    // Steam settings and the TFoL target_bloomer peak (560, 240).
    vec4_t blendo;
    R_BlendoBloomParams(blendo, true, 1280, 1024, 560, 240);
    CHECK(blendo[0] == 1.0f / 128 && blendo[1] == 10.0f / 1024);
    CHECK(blendo[2] == 0.2f && blendo[3] < 0.0f);
    R_BlendoBloomParams(blendo, false, 1280, 720, 0, 0);
    CHECK(blendo[0] == 1.0f / 256 && blendo[1] == 5.0f / 720);
    CHECK(blendo[2] == 0.3f && blendo[3] == 0.0f);
    R_BlendoBloomParams(blendo, false, 720, 1280, 560, 240);
    CHECK(blendo[1] == 1.0f / 256 && fabsf(blendo[2] - 0.54f) < 1e-5f);
    CHECK(fabsf(blendo[3] - 5.6f) < 1e-5f);
    R_BlendoBloomParams(blendo, false, 1, 1, -32768, 32767);
    CHECK(blendo[2] == 1.0f && blendo[3] == 0.0f);
    R_BlendoBloomParams(blendo, false, 1920, 0, 200, 200);
    CHECK(blendo[0] == 0 && blendo[1] == 0 && blendo[2] == 0 && blendo[3] == 0);

    // 1. Mip chain sizing: standard, odd, tiny, and extreme aspect ratios.
    r_bloom_mip_chain_t chain;
    R_Bloom_CalcMipChain(1920, 1080, 2, 5, &chain);
    CHECK(chain.level_count == 5u);
    CHECK(chain.width[0] == 960u && chain.height[0] == 540u);
    CHECK(chain.width[1] == 480u && chain.height[1] == 270u);
    CHECK(chain.width[2] == 240u && chain.height[2] == 135u);
    CHECK(chain.width[3] == 120u && chain.height[3] == 67u);
    CHECK(chain.width[4] == 60u  && chain.height[4] == 33u);

    R_Bloom_CalcMipChain(961, 541, 2, 6, &chain);
    CHECK(chain.level_count == 6u);
    CHECK(chain.width[0] == 480u && chain.height[0] == 270u);
    CHECK(chain.width[5] == 15u  && chain.height[5] == 8u);

    // Tiny / degenerate viewports must never yield 0 dimensions or 0 levels.
    R_Bloom_CalcMipChain(0, 0, 2, 5, &chain);
    CHECK(chain.level_count == 1u && chain.width[0] == 1u && chain.height[0] == 1u);
    R_Bloom_CalcMipChain(3, 3, 4, 6, &chain);
    CHECK(chain.level_count == 1u && chain.width[0] == 1u && chain.height[0] == 1u);

    // Extreme aspect ratio stops as soon as either dimension reaches 1.
    R_Bloom_CalcMipChain(1000, 4, 2, 6, &chain);
    CHECK(chain.level_count == 2u);
    CHECK(chain.width[0] == 500u && chain.height[0] == 2u);
    CHECK(chain.width[1] == 250u && chain.height[1] == 1u);

    // Out-of-range cvar inputs clamp cleanly.
    R_Bloom_CalcMipChain(1920, 1080, -3, 99, &chain);
    CHECK(chain.level_count == R_BLOOM_MAX_LEVELS);
    CHECK(chain.width[0] == 1920u && chain.height[0] == 1080u);
    R_Bloom_CalcMipChain(1920, 1080, 99, 0, &chain);
    CHECK(chain.level_count == 1u);
    CHECK(chain.width[0] == 240u && chain.height[0] == 135u);

    // 2. C1-continuous soft-knee threshold curve.
    const float eps = 1e-3f;
    CHECK_NEAR(R_Bloom_EvalSoftKnee(0.0f, 1.0f, 0.5f), 0.0, 1e-6);
    CHECK_NEAR(R_Bloom_EvalSoftKnee(0.5f, 1.0f, 0.5f), 0.0, 1e-6);
    CHECK_NEAR(R_Bloom_EvalSoftKnee(1.0f, 1.0f, 0.5f), 0.125, 1e-5);
    CHECK_NEAR(R_Bloom_EvalSoftKnee(1.5f, 1.0f, 0.5f), 0.5, 1e-5);
    // Bright highlights above threshold + knee must equal exact linear excess
    // (no spurious +knee additive bias).
    CHECK_NEAR(R_Bloom_EvalSoftKnee(5.0f, 1.0f, 0.5f), 4.0, 1e-5);

    // Verify C1 derivative continuity across threshold (1.0) and upper knee (1.5).
    float d_left_t  = (R_Bloom_EvalSoftKnee(1.0f, 1.0f, 0.5f) -
                       R_Bloom_EvalSoftKnee(1.0f - eps, 1.0f, 0.5f)) / eps;
    float d_right_t = (R_Bloom_EvalSoftKnee(1.0f + eps, 1.0f, 0.5f) -
                       R_Bloom_EvalSoftKnee(1.0f, 1.0f, 0.5f)) / eps;
    CHECK_NEAR(d_left_t, 0.5, 5e-3);
    CHECK_NEAR(d_right_t, 0.5, 5e-3);

    float d_left_hi  = (R_Bloom_EvalSoftKnee(1.5f, 1.0f, 0.5f) -
                        R_Bloom_EvalSoftKnee(1.5f - eps, 1.0f, 0.5f)) / eps;
    float d_right_hi = (R_Bloom_EvalSoftKnee(1.5f + eps, 1.0f, 0.5f) -
                        R_Bloom_EvalSoftKnee(1.5f, 1.0f, 0.5f)) / eps;
    CHECK_NEAR(d_left_hi, 1.0, 5e-3);
    CHECK_NEAR(d_right_hi, 1.0, 5e-3);

    // Hard knee (knee == 0), zero threshold, negative / NaN / Inf inputs.
    CHECK_NEAR(R_Bloom_EvalSoftKnee(0.9f, 1.0f, 0.0f), 0.0, 1e-6);
    CHECK_NEAR(R_Bloom_EvalSoftKnee(2.5f, 1.0f, 0.0f), 1.5, 1e-6);
    CHECK_NEAR(R_Bloom_EvalSoftKnee(0.7f, 0.0f, 0.5f), 0.7, 1e-6);
    CHECK_NEAR(R_Bloom_EvalSoftKnee(-3.0f, 1.0f, 0.5f), 0.0, 1e-6);
    CHECK_NEAR(R_Bloom_EvalSoftKnee(NAN, 1.0f, 0.5f), 0.0, 1e-6);
    CHECK_NEAR(R_Bloom_EvalSoftKnee(INFINITY, 1.0f, 0.5f), 0.0, 1e-6);

    // 3. Exact symmetric bilinear-paired 1D Gaussian kernel (exp(-i^2 / (2*sigma^2))).
    const float test_sigmas[] = { 0.5f, 1.0f, 2.5f, 8.0f, 25.0f };
    for (size_t s = 0; s < q_countof(test_sigmas); ++s) {
        r_bloom_gaussian_kernel_t k;
        R_Bloom_BuildSymmetricGaussian(test_sigmas[s], R_BLOOM_GAUSS_MAX_RADIUS, &k);
        CHECK(k.tap_count >= 2 && k.tap_count <= R_BLOOM_GAUSS_MAX_TAPS);
        CHECK_NEAR(k.offsets[0], 0.0, 1e-6);
        CHECK(k.weights[0] > 0.0f);
        double total = k.weights[0];
        for (int i = 1; i < k.tap_count; ++i) {
            CHECK(k.offsets[i] > k.offsets[i - 1]);
            CHECK(k.weights[i] > 0.0f);
            total += 2.0 * k.weights[i];
        }
        CHECK_NEAR(total, 1.0, 1e-5);
    }

    // Verify true 2*sigma^2 Gaussian denominator for sigma = 1.0 (radius = 3).
    {
        r_bloom_gaussian_kernel_t k;
        R_Bloom_BuildSymmetricGaussian(1.0f, R_BLOOM_GAUSS_MAX_RADIUS, &k);
        double w1 = exp(-1.0 / 2.0);
        double w2 = exp(-4.0 / 2.0);
        double expected_ofs1 = (1.0 * w1 + 2.0 * w2) / (w1 + w2);
        CHECK_NEAR(k.offsets[1], expected_ofs1, 1e-5);
    }

    // Out-of-range / NaN sigma clamps cleanly with unit energy.
    {
        r_bloom_gaussian_kernel_t k;
        R_Bloom_BuildSymmetricGaussian(NAN, R_BLOOM_GAUSS_MAX_RADIUS, &k);
        CHECK_NEAR(k.sigma, R_BLOOM_MIN_SIGMA, 1e-6);
        double total = k.weights[0];
        for (int i = 1; i < k.tap_count; ++i)
            total += 2.0 * k.weights[i];
        CHECK_NEAR(total, 1.0, 1e-5);
    }

    // 4. Resolution-scale parity, prefilter step, and energy-conserving pyramid blend.
    CHECK_NEAR(R_Bloom_CalcEffectiveSigma(8.0f, 1080, 2),
               R_Bloom_CalcEffectiveSigma(8.0f, 2160, 4), 1e-5);
    CHECK(R_Bloom_CalcEffectiveSigma(1.0f, 240, 8) >= R_BLOOM_MIN_SIGMA);

    CHECK_NEAR(R_Bloom_CalcPrefilterSampleStep(1), 0.0, 1e-6);
    CHECK_NEAR(R_Bloom_CalcPrefilterSampleStep(2), 1.0, 1e-6);
    CHECK_NEAR(R_Bloom_CalcPrefilterSampleStep(4), 1.0, 1e-6);
    CHECK_NEAR(R_Bloom_CalcPrefilterSampleStep(8), 2.0, 1e-6);

    r_bloom_pyramid_params_t p_lo = R_Bloom_CalcPyramidParams(0.5f, 5u);
    r_bloom_pyramid_params_t p_mid = R_Bloom_CalcPyramidParams(8.0f, 5u);
    r_bloom_pyramid_params_t p_hi = R_Bloom_CalcPyramidParams(25.0f, 5u);
    CHECK(p_lo.tent_radius > 0.0f && p_lo.tent_radius < p_mid.tent_radius &&
          p_mid.tent_radius < p_hi.tent_radius);
    // Larger sigma shifts energy monotonically toward wider outer octaves and
    // keeps unblurred mip-0 core weight small at default sigma.
    CHECK(p_mid.octave_weights[0] < 0.05f);
    double mean_oct_lo = 0.0, mean_oct_mid = 0.0, mean_oct_hi = 0.0;
    for (uint32_t j = 0; j < 5u; ++j) {
        mean_oct_lo += (double)j * p_lo.octave_weights[j];
        mean_oct_mid += (double)j * p_mid.octave_weights[j];
        mean_oct_hi += (double)j * p_hi.octave_weights[j];
    }
    CHECK(mean_oct_lo < mean_oct_mid && mean_oct_mid < mean_oct_hi);

    // Back-substituted hardware blend factors must recover exact target octave
    // weights and preserve exact unit energy across all level counts (2..6).
    for (uint32_t levels = 2u; levels <= R_BLOOM_MAX_LEVELS; ++levels) {
        r_bloom_pyramid_params_t py = R_Bloom_CalcPyramidParams(8.0f, levels);
        float uniform_acc = 1.0f;
        for (int lvl = (int)levels - 2; lvl >= 0; --lvl) {
            float a = py.upsample_alpha[lvl];
            CHECK(a > 0.0f && a < 1.0f);
            uniform_acc = uniform_acc * a + 1.0f * (1.0f - a);
        }
        CHECK_NEAR(uniform_acc, 1.0, 1e-6);

        // Verify per-octave impulse recovery: placing 1.0 at octave k only.
        for (uint32_t k = 0; k < levels; ++k) {
            float acc = (k == levels - 1u) ? 1.0f : 0.0f;
            for (int lvl = (int)levels - 2; lvl >= 0; --lvl) {
                float a = py.upsample_alpha[lvl];
                float dst = ((uint32_t)lvl == k) ? 1.0f : 0.0f;
                acc = acc * a + dst * (1.0f - a);
            }
            CHECK_NEAR(acc, py.octave_weights[k], 1e-6);
        }
    }

    return 0;
}

static int test_hdr_and_gamma_params_math(void)
{
    // 1. Parameter clamping and NaN/Inf safety.
    CHECK(R_Hdr_ClampTonemap(-5) == R_HDR_TONEMAP_ACES);
    CHECK(R_Hdr_ClampTonemap(0) == R_HDR_TONEMAP_ACES);
    CHECK(R_Hdr_ClampTonemap(1) == R_HDR_TONEMAP_AGX);
    CHECK(R_Hdr_ClampTonemap(2) == R_HDR_TONEMAP_PBR_NEUTRAL);
    CHECK(R_Hdr_ClampTonemap(3) == R_HDR_TONEMAP_REINHARD);
    CHECK(R_Hdr_ClampTonemap(99) == R_HDR_TONEMAP_REINHARD);

    CHECK_NEAR(R_Hdr_ClampExposure(NAN), 1.0, 1e-6);
    CHECK_NEAR(R_Hdr_ClampExposure(-2.0f), 0.0, 1e-6);
    CHECK_NEAR(R_Hdr_ClampExposure(25.0f), 10.0, 1e-6);
    CHECK_NEAR(R_Hdr_ClampWhite(NAN), R_HDR_DEFAULT_WHITE, 1e-6);
    CHECK_NEAR(R_Hdr_ClampWhite(0.01f), 0.1, 1e-6);
    CHECK_NEAR(R_Hdr_ClampWhite(100.0f), 20.0, 1e-6);
    CHECK_NEAR(R_Hdr_ClampGamma(NAN), R_HDR_DEFAULT_GAMMA, 1e-6);
    CHECK_NEAR(R_Hdr_ClampGamma(0.5f), 1.0, 1e-6);
    CHECK_NEAR(R_Hdr_ClampGamma(8.0f), 3.0, 1e-6);
    CHECK_NEAR(R_Gamma_Clamp(NAN), 1.0, 1e-6);
    CHECK_NEAR(R_Gamma_Clamp(0.01f), R_GAMMA_MIN, 1e-6);
    CHECK_NEAR(R_Gamma_Clamp(9.0f), R_GAMMA_MAX, 1e-6);
    CHECK(R_Gamma_IsIdentity(1.0f));
    CHECK(R_Gamma_IsIdentity(1.00005f));
    CHECK(!R_Gamma_IsIdentity(0.8f));
    CHECK(!R_Gamma_IsIdentity(1.2f));

    // 2. All 4 tone mappers: monotonic, bounded [0,1], safe on NaN/Inf/negative.
    const float ramp[] = { 0.0f, 0.05f, 0.18f, 0.5f, 1.0f, 2.0f, 4.0f, 16.0f };
    for (int mode = 0; mode <= R_HDR_TONEMAP_MAX; ++mode) {
        float prev = -1.0f;
        for (size_t i = 0; i < q_countof(ramp); ++i) {
            float in[3] = { ramp[i], ramp[i], ramp[i] };
            float out[3] = { -1.0f, -1.0f, -1.0f };
            R_Hdr_Tonemap(mode, in, R_HDR_DEFAULT_WHITE, out);
            for (int c = 0; c < 3; ++c) {
                CHECK(isfinite(out[c]));
                CHECK(out[c] >= 0.0f && out[c] <= 1.0f);
            }
            CHECK_NEAR(out[0], out[1], 5e-4);
            CHECK_NEAR(out[1], out[2], 5e-4);
            CHECK(out[0] >= prev - 1e-5f);
            prev = out[0];
        }
        // Negative / NaN / Inf inputs must stay finite in [0, 1].
        float bad_in[3] = { -3.0f, NAN, INFINITY };
        float bad_out[3] = { -1.0f, -1.0f, -1.0f };
        R_Hdr_Tonemap(mode, bad_in, R_HDR_DEFAULT_WHITE, bad_out);
        for (int c = 0; c < 3; ++c) {
            CHECK(isfinite(bad_out[c]));
            CHECK(bad_out[c] >= 0.0f && bad_out[c] <= 1.0f);
        }
    }

    // 3. White-point headroom (default 4.0 preserves headroom above 1.0 and
    //    maps white_point = 4.0 cleanly to 1.0 for ACES and Extended Reinhard).
    {
        float one[3] = { 1.0f, 1.0f, 1.0f };
        float four[3] = { 4.0f, 4.0f, 4.0f };
        float out[3];

        R_Hdr_TonemapAces(one, 4.0f, out);
        CHECK(out[0] > 0.7f && out[0] < 0.9f);
        R_Hdr_TonemapAces(four, 4.0f, out);
        CHECK_NEAR(out[0], 1.0, 1e-5);

        R_Hdr_TonemapReinhard(one, 4.0f, out);
        CHECK(out[0] > 0.5f && out[0] < 0.6f);
        R_Hdr_TonemapReinhard(four, 4.0f, out);
        CHECK_NEAR(out[0], 1.0, 1e-5);

        // AgX and PBR Neutral both desaturate extreme saturated highlights
        // smoothly toward white rather than clipping a single channel.
        float intense_red[3] = { 10.0f, 0.2f, 0.2f };
        R_Hdr_TonemapAgx(intense_red, out);
        CHECK(out[0] > out[1] && out[1] > 0.2f);
        R_Hdr_TonemapPbrNeutral(intense_red, out);
        CHECK(out[0] > out[1] && out[1] > 0.5f);
    }

    // 4. Auto-exposure: hitch clamping, 18% middle-gray target, asymmetric speed, NaN recovery.
    CHECK_NEAR(R_Hdr_CalcAutoExposureAlpha(0.0f, 0.016f), 1.0, 1e-6);
    CHECK_NEAR(R_Hdr_CalcAutoExposureAlpha(2.0f, 0.0f), 0.0, 1e-6);
    CHECK_NEAR(R_Hdr_CalcAutoExposureAlpha(2.0f, NAN), 0.0, 1e-6);
    CHECK_NEAR(R_Hdr_CalcAutoExposureAlpha(2.0f, 5.0f),
               R_Hdr_CalcAutoExposureAlpha(2.0f, R_HDR_AUTO_MAX_DT), 1e-6);

    // 18% linear luminance at exposure=1.0 should target exact 1.0x exposure.
    CHECK_NEAR(R_Hdr_EvalAutoExposureTarget(0.18f, 1.0f, 0.05f, 4.0f), 1.0, 1e-5);
    // Dark scene clamped at min_luma=0.05 targets 0.18/0.05 = 3.6.
    CHECK_NEAR(R_Hdr_EvalAutoExposureTarget(0.001f, 1.0f, 0.05f, 4.0f), 3.6, 1e-5);
    // Bright scene clamped at max_luma=4.0 targets max(0.18/4.0, 0.05) = 0.05.
    CHECK_NEAR(R_Hdr_EvalAutoExposureTarget(50.0f, 1.0f, 0.05f, 4.0f),
               R_HDR_AUTO_MIN_EXPOSURE, 1e-5);
    // NaN luminance falls back safely without producing NaN exposure.
    CHECK(isfinite(R_Hdr_EvalAutoExposureTarget(NAN, 1.0f, 0.05f, 4.0f)));

    // Asymmetric temporal step: darkening adapts faster than brightening.
    // Dark scene (luma=0.09 -> target=2.0) vs bright scene (luma=0.36 -> target=0.5).
    const float brighten_step = R_Hdr_EvalAutoExposureStep(
        1.0f, 0.09f, 1.0f, 0.05f, 4.0f, 2.0f, 0.1f, false);
    const float darken_step = R_Hdr_EvalAutoExposureStep(
        2.0f, 0.18f, 1.0f, 0.05f, 4.0f, 2.0f, 0.1f, false);
    CHECK(fabsf(darken_step - 2.0f) > fabsf(brighten_step - 1.0f));
    // Verify shader identity alpha_darken = 1 - (1 - alpha)^1.5 matches exact rate scaling.
    {
        float alpha_base = R_Hdr_CalcAutoExposureAlpha(2.0f, 0.1f);
        float alpha_darken = 1.0f - powf(1.0f - alpha_base, R_HDR_AUTO_DARKEN_RATE_SCALE);
        float shader_step = 2.0f + (1.0f - 2.0f) * alpha_darken;
        CHECK_NEAR(darken_step, shader_step, 1e-5);
    }
    // Corrupted previous exposure (NaN / Inf / <= 0) or snap_immediate snaps immediately to target.
    CHECK_NEAR(R_Hdr_EvalAutoExposureStep(NAN, 0.12f, 1.0f, 0.05f, 4.0f, 2.0f, 0.016f, false),
               1.5, 1e-5);
    CHECK_NEAR(R_Hdr_EvalAutoExposureStep(INFINITY, 0.12f, 1.0f, 0.05f, 4.0f, 2.0f, 0.016f, false),
               1.5, 1e-5);
    CHECK_NEAR(R_Hdr_EvalAutoExposureStep(0.0f, 0.12f, 1.0f, 0.05f, 4.0f, 2.0f, 0.016f, false),
               1.5, 1e-5);
    CHECK_NEAR(R_Hdr_EvalAutoExposureStep(-2.0f, 0.12f, 1.0f, 0.05f, 4.0f, 2.0f, 0.016f, false),
               1.5, 1e-5);
    CHECK_NEAR(R_Hdr_EvalAutoExposureStep(3.0f, 0.12f, 1.0f, 0.05f, 4.0f, 2.0f, 0.016f, true),
               1.5, 1e-5);

    // 5. IEC 61966-2-1 sRGB <-> Linear exact round-trip, default-gamma IEC
    //    routing, log-average auto-exposure, and FP16 half-float conversion.
    const float srgb_samples[] = { 0.0f, 0.01f, 0.04045f, 0.2f, 0.5f, 0.85f, 1.0f };
    for (size_t i = 0; i < q_countof(srgb_samples); ++i) {
        float lin = R_Hdr_SrgbToLinear(srgb_samples[i]);
        float rt = R_Hdr_LinearToSrgb(lin);
        CHECK_NEAR(rt, srgb_samples[i], 1e-5);
        CHECK_NEAR(R_Hdr_SceneToLinear(srgb_samples[i], R_HDR_DEFAULT_GAMMA), lin, 1e-6);
        CHECK_NEAR(R_Hdr_LinearToDisplay(lin, R_HDR_DEFAULT_GAMMA), srgb_samples[i], 1e-5);
    }
    // Custom non-default hdr_gamma still honors power law override cleanly.
    CHECK_NEAR(R_Hdr_SceneToLinear(0.5f, 1.8f), powf(0.5f, 1.8f), 1e-5);
    CHECK_NEAR(R_Hdr_LinearToDisplay(0.5f, 1.8f), powf(0.5f, 1.0f / 1.8f), 1e-5);
    // Extended HDR values > 1.0 remain strictly monotonic through SceneToLinear.
    CHECK(R_Hdr_SceneToLinear(2.0f, R_HDR_DEFAULT_GAMMA) > 4.0f);
    CHECK_NEAR(R_Hdr_SrgbToLinear(-1.0f), 0.0, 1e-6);
    CHECK_NEAR(R_Hdr_LinearToSrgb(-1.0f), 0.0, 1e-6);
    CHECK_NEAR(R_Hdr_LinearToSrgb(NAN), 0.0, 1e-6);

    // Photographic log-average luminance: exact on uniform scenes and resistant
    // to single-pixel firefly spikes (unlike linear arithmetic mean or broken
    // gamma-space mip averaging).
    {
        float uniform_luma[16];
        for (int i = 0; i < 16; i++)
            uniform_luma[i] = 0.25f;
        CHECK_NEAR(R_Hdr_EvalLogAvgLuma(uniform_luma, 16, 0.05f, 4.0f), 0.25, 1e-5);

        float spiked_luma[100];
        for (int i = 0; i < 100; i++)
            spiked_luma[i] = 0.18f;
        spiked_luma[0] = 50.0f; // 1% rocket flash
        float log_avg = R_Hdr_EvalLogAvgLuma(spiked_luma, 100, 0.05f, 4.0f);
        CHECK(log_avg > 0.18f && log_avg < 0.22f);
    }

    // FP16 half-float conversion accuracy and bounds safety (used by Q1 HDR .lit2).
    {
        const float half_vals[] = { 0.0f, 0.0005f, 0.18f, 1.0f, 2.5f, 4.0f, 16.25f, 1000.0f };
        for (size_t i = 0; i < q_countof(half_vals); ++i) {
            uint16_t h = R_FloatToHalf(half_vals[i]);
            float back = R_HalfToFloat(h);
            CHECK_NEAR(back, half_vals[i], max(1e-3f, half_vals[i] * 2e-3f));
        }
        CHECK(R_FloatToHalf(100000.0f) == 0x7bffu);
        CHECK(R_FloatToHalf(NAN) == 0u);
    }

    // 6. Display gamma 8-bit table and full-range 16-bit hardware ramp (0..65535).
    byte lut8[256];
    uint16_t ramp16[256];

    R_Gamma_BuildTable8(1.0f, 0, lut8);
    R_Gamma_BuildRamp16(1.0f, 0, ramp16);
    for (int i = 0; i < 256; ++i) {
        CHECK(lut8[i] == (byte)i);
        CHECK(ramp16[i] == (uint16_t)(i * 257));
    }
    CHECK(ramp16[0] == 0u);
    CHECK(ramp16[255] == 65535u);

    R_Gamma_BuildTable8(0.6f, 0, lut8);
    R_Gamma_BuildRamp16(0.6f, 0, ramp16);
    CHECK(lut8[0] == 0u && lut8[255] == 255u && lut8[128] > 160u);
    CHECK(ramp16[0] == 0u && ramp16[255] == 65535u && ramp16[128] > 41000u);
    for (int i = 1; i < 256; ++i) {
        CHECK(lut8[i] >= lut8[i - 1]);
        CHECK(ramp16[i] >= ramp16[i - 1]);
    }

    R_Gamma_BuildTable8(1.5f, 0, lut8);
    R_Gamma_BuildRamp16(1.5f, 0, ramp16);
    CHECK(lut8[0] == 0u && lut8[255] == 255u && lut8[128] < 100u);
    CHECK(ramp16[0] == 0u && ramp16[255] == 65535u && ramp16[128] < 25000u);
    for (int i = 1; i < 256; ++i) {
        CHECK(lut8[i] >= lut8[i - 1]);
        CHECK(ramp16[i] >= ramp16[i - 1]);
    }

    return 0;
}

static int test_crt_params_math(void)
{
    r_crt_params_t def = R_Crt_BuildParams(
        true, R_CRT_DEFAULT_AMOUNT, R_CRT_DEFAULT_SCANLINE_STRENGTH,
        R_CRT_DEFAULT_MASK_STRENGTH, R_CRT_DEFAULT_CURVATURE,
        R_CRT_DEFAULT_CHROMATIC, 12.5f, 1280, 720);
    CHECK(def.active);
    CHECK_NEAR(def.amount, 1.0f, 1e-6);
    CHECK_NEAR(def.scanline_strength, 0.55f, 1e-6);
    CHECK_NEAR(def.mask_strength, 0.35f, 1e-6);
    CHECK_NEAR(def.curvature, 0.01f, 1e-6);
    CHECK_NEAR(def.chromatic, 1.35f, 1e-6);
    CHECK_NEAR(def.time_seconds, 12.5f, 1e-5);
    CHECK_NEAR(def.width, 1280.0f, 1e-6);
    CHECK_NEAR(def.height, 720.0f, 1e-6);
    CHECK_NEAR(def.inv_width, 1.0f / 1280.0f, 1e-7);
    CHECK_NEAR(def.inv_height, 1.0f / 720.0f, 1e-7);

    /* Disabled or near-zero blend disables the CRT pass. */
    r_crt_params_t off = R_Crt_BuildParams(false, 1.0f, 0.55f, 0.35f, 0.01f,
                                           1.35f, 1.0f, 640, 480);
    CHECK(!off.active);
    r_crt_params_t zero_amt = R_Crt_BuildParams(true, 0.0005f, 0.55f, 0.35f,
                                                0.01f, 1.35f, 1.0f, 640, 480);
    CHECK(!zero_amt.active);

    /* Out-of-range clamping, negative/zero dimensions, and time wrapping. */
    r_crt_params_t clamped = R_Crt_BuildParams(true, 5.0f, -2.0f, 3.0f, 0.9f,
                                               42.0f, 90000.0f, 0, -10);
    CHECK(clamped.active);
    CHECK_NEAR(clamped.amount, 1.0f, 1e-6);
    CHECK_NEAR(clamped.scanline_strength, 0.0f, 1e-6);
    CHECK_NEAR(clamped.mask_strength, 1.0f, 1e-6);
    CHECK_NEAR(clamped.curvature, 0.25f, 1e-6);
    CHECK_NEAR(clamped.chromatic, 8.0f, 1e-6);
    CHECK_NEAR(clamped.time_seconds, 3600.0f, 1e-4);
    CHECK_NEAR(clamped.width, 1.0f, 1e-6);
    CHECK_NEAR(clamped.height, 1.0f, 1e-6);
    CHECK_NEAR(clamped.inv_width, 1.0f, 1e-6);
    CHECK_NEAR(clamped.inv_height, 1.0f, 1e-6);

    /* NaN / Inf sanitization falls back cleanly to fnTech3 defaults. */
    r_crt_params_t nan_p = R_Crt_BuildParams(true, NAN, INFINITY, -INFINITY,
                                             NAN, INFINITY, NAN, 640, 480);
    CHECK(nan_p.active);
    CHECK_NEAR(nan_p.amount, R_CRT_DEFAULT_AMOUNT, 1e-6);
    CHECK_NEAR(nan_p.scanline_strength, R_CRT_DEFAULT_SCANLINE_STRENGTH, 1e-6);
    CHECK_NEAR(nan_p.mask_strength, R_CRT_DEFAULT_MASK_STRENGTH, 1e-6);
    CHECK_NEAR(nan_p.curvature, R_CRT_DEFAULT_CURVATURE, 1e-6);
    CHECK_NEAR(nan_p.chromatic, R_CRT_DEFAULT_CHROMATIC, 1e-6);
    CHECK_NEAR(nan_p.time_seconds, 0.0f, 1e-6);

    /* REND-13 composable analog / 1998 TFT LCD / Monochrome phosphor stages. */
    r_display_signal_params_t sig_off = R_DisplaySignal_BuildParams(
        0, 0.75f, false, 0.45f, 0.35f, 0, 0.45f);
    CHECK(!sig_off.active);
    CHECK(!sig_off.needs_history);
    CHECK(sig_off.ntsc_mode == R_SIGNAL_NTSC_OFF);
    CHECK(sig_off.mono_mode == R_DISPLAY_MONO_OFF);

    /* NTSC Composite with near-zero strength collapses cleanly to inactive. */
    r_display_signal_params_t sig_ntsc_zero = R_DisplaySignal_BuildParams(
        R_SIGNAL_NTSC_COMPOSITE, 0.0005f, false, 0.45f, 0.35f, 0, 0.45f);
    CHECK(!sig_ntsc_zero.active);
    CHECK(sig_ntsc_zero.ntsc_mode == R_SIGNAL_NTSC_OFF);

    /* S-Video and NTSC Composite require no temporal history buffer. */
    r_display_signal_params_t sig_ntsc = R_DisplaySignal_BuildParams(
        R_SIGNAL_NTSC_COMPOSITE, 0.8f, false, 0.45f, 0.35f, 0, 0.45f);
    CHECK(sig_ntsc.active);
    CHECK(!sig_ntsc.needs_history);
    CHECK(sig_ntsc.ntsc_mode == R_SIGNAL_NTSC_COMPOSITE);
    CHECK_NEAR(sig_ntsc.ntsc_strength, 0.8f, 1e-6);

    /* 1998 TFT/LCD without ghosting does not allocate history; with ghosting it does. */
    r_display_signal_params_t sig_lcd_nohist = R_DisplaySignal_BuildParams(
        0, 0.0f, true, 0.6f, 0.0f, 0, 0.0f);
    CHECK(sig_lcd_nohist.active);
    CHECK(!sig_lcd_nohist.needs_history);
    CHECK_NEAR(sig_lcd_nohist.lcd_grid, 0.6f, 1e-6);

    r_display_signal_params_t sig_lcd_hist = R_DisplaySignal_BuildParams(
        0, 0.0f, true, 0.5f, 0.4f, 0, 0.0f);
    CHECK(sig_lcd_hist.active);
    CHECK(sig_lcd_hist.needs_history);
    CHECK_NEAR(sig_lcd_hist.lcd_ghosting, 0.4f, 1e-6);

    /* Monochrome Amber/Green/White clamps out-of-range & sanitizes NaN/Inf. */
    r_display_signal_params_t sig_mono = R_DisplaySignal_BuildParams(
        99, NAN, true, INFINITY, 5.0f, 99, -INFINITY);
    CHECK(sig_mono.active);
    CHECK(sig_mono.needs_history);
    CHECK(sig_mono.ntsc_mode == R_SIGNAL_NTSC_COMPOSITE);
    CHECK_NEAR(sig_mono.ntsc_strength, R_SIGNAL_NTSC_DEFAULT_STRENGTH, 1e-6);
    CHECK_NEAR(sig_mono.lcd_grid, R_DISPLAY_LCD_DEFAULT_GRID, 1e-6);
    CHECK_NEAR(sig_mono.lcd_ghosting, R_DISPLAY_LCD_MAX_GHOSTING, 1e-6);
    CHECK(sig_mono.mono_mode == R_DISPLAY_MONO_WHITE);
    CHECK_NEAR(sig_mono.mono_persistence, R_DISPLAY_MONO_DEFAULT_PERSIST, 1e-6);

    return 0;
}

static int test_voodoo_params_math(void)
{
    /* Default 800x600 Voodoo2 virtual grid on a 1280x720 (16:9) display. */
    r_voodoo_params_t def = R_Voodoo_BuildParams(
        true, R_VOODOO_DEFAULT_DITHER, R_VOODOO_DEFAULT_FILTER,
        R_VOODOO_DEFAULT_GAMMA, R_VOODOO_DEFAULT_RES_HEIGHT, 1280, 720);
    CHECK(def.active);
    CHECK_NEAR(def.enabled, 1.0f, 1e-6);
    CHECK_NEAR(def.dither_mode, 1.0f, 1e-6);
    CHECK_NEAR(def.filter_strength, 1.0f, 1e-6);
    CHECK_NEAR(def.gamma, 1.3f, 1e-6);
    CHECK_NEAR(def.gamma_inv, 1.0f / 1.3f, 1e-6);
    CHECK(def.res_height == 600);
    CHECK_NEAR(def.virt_height, 600.0f, 1e-6);
    CHECK_NEAR(def.virt_width, 1067.0f, 1e-6);
    CHECK_NEAR(def.inv_virt_width, 1.0f / 1067.0f, 1e-7);
    CHECK_NEAR(def.inv_virt_height, 1.0f / 600.0f, 1e-7);

    /* Classic 4:3 800x600 stays 1:1, and 640x480 never upscales past native. */
    r_voodoo_params_t exact_43 = R_Voodoo_BuildParams(
        true, R_VOODOO_DITHER_4X4, 1.0f, 1.3f, 600, 800, 600);
    CHECK_NEAR(exact_43.virt_width, 800.0f, 1e-6);
    CHECK_NEAR(exact_43.virt_height, 600.0f, 1e-6);

    r_voodoo_params_t no_upscale = R_Voodoo_BuildParams(
        true, R_VOODOO_DITHER_4X4, 1.0f, 1.3f, 768, 640, 480);
    CHECK_NEAR(no_upscale.virt_width, 640.0f, 1e-6);
    CHECK_NEAR(no_upscale.virt_height, 480.0f, 1e-6);

    /* Native mode (res_height == 0) preserves full output dimensions. */
    r_voodoo_params_t native = R_Voodoo_BuildParams(
        true, R_VOODOO_DITHER_2X2, 0.0f, 1.0f, 0, 1920, 1080);
    CHECK(native.active);
    CHECK_NEAR(native.dither_mode, 2.0f, 1e-6);
    CHECK_NEAR(native.filter_strength, 0.0f, 1e-6);
    CHECK_NEAR(native.gamma_inv, 1.0f, 1e-6);
    CHECK_NEAR(native.virt_width, 1920.0f, 1e-6);
    CHECK_NEAR(native.virt_height, 1080.0f, 1e-6);

    /* Disabled mode zeroes controls and leaves identity gamma_inv. */
    r_voodoo_params_t off = R_Voodoo_BuildParams(
        false, R_VOODOO_DITHER_4X4, 1.0f, 1.5f, 480, 1920, 1080);
    CHECK(!off.active);
    CHECK_NEAR(off.enabled, 0.0f, 1e-6);
    CHECK_NEAR(off.filter_strength, 0.0f, 1e-6);
    CHECK_NEAR(off.gamma_inv, 1.0f, 1e-6);
    CHECK_NEAR(off.virt_width, 1920.0f, 1e-6);
    CHECK_NEAR(off.virt_height, 1080.0f, 1e-6);

    /* Out-of-range clamping, invalid dimensions, and NaN/Inf sanitization. */
    r_voodoo_params_t clamped = R_Voodoo_BuildParams(
        true, 99, -2.0f, 9.0f, 50, 0, -5);
    CHECK(clamped.active);
    CHECK_NEAR(clamped.dither_mode, 2.0f, 1e-6);
    CHECK_NEAR(clamped.filter_strength, 0.0f, 1e-6);
    CHECK_NEAR(clamped.gamma, R_VOODOO_MAX_GAMMA, 1e-6);
    CHECK_NEAR(clamped.gamma_inv, 1.0f / R_VOODOO_MAX_GAMMA, 1e-6);
    CHECK(clamped.res_height == R_VOODOO_MIN_RES_HEIGHT);
    CHECK_NEAR(clamped.virt_width, 1.0f, 1e-6);
    CHECK_NEAR(clamped.virt_height, 1.0f, 1e-6);

    r_voodoo_params_t nan_p = R_Voodoo_BuildParams(
        true, -3, NAN, INFINITY, 99999, 1920, 1080);
    CHECK(nan_p.active);
    CHECK_NEAR(nan_p.dither_mode, 0.0f, 1e-6);
    CHECK_NEAR(nan_p.filter_strength, R_VOODOO_DEFAULT_FILTER, 1e-6);
    CHECK_NEAR(nan_p.gamma, R_VOODOO_DEFAULT_GAMMA, 1e-6);
    CHECK(nan_p.res_height == R_VOODOO_MAX_RES_HEIGHT);
    CHECK_NEAR(nan_p.virt_width, 1920.0f, 1e-6);
    CHECK_NEAR(nan_p.virt_height, 1080.0f, 1e-6);

    return 0;
}

static int test_retro_modes_params_and_palette_lut(void)
{
    /* 1. 3D retro parameters: disabled, PSX, N64, combined, and NaN/bounds. */
    r_retro_3d_params_t off3d = R_Retro_Build3DParams(
        true, false, true, 0.75f, 240, false, true, 1280, 720);
    CHECK(!off3d.active);
    CHECK_NEAR(off3d.snap_x, 0.0f, 1e-6);
    CHECK_NEAR(off3d.snap_y, 0.0f, 1e-6);
    CHECK_NEAR(off3d.affine_strength, 0.0f, 1e-6);
    CHECK_NEAR(off3d.n64_3point, 0.0f, 1e-6);
    CHECK_NEAR(off3d.packed_tex_mode, 0.0f, 1e-6);

    r_retro_3d_params_t ui2d = R_Retro_Build3DParams(
        false, true, true, 0.75f, 240, true, true, 1280, 720);
    CHECK(!ui2d.active);
    CHECK_NEAR(ui2d.snap_x, 0.0f, 1e-6);
    CHECK_NEAR(ui2d.packed_tex_mode, 0.0f, 1e-6);

    r_retro_3d_params_t psx3d = R_Retro_Build3DParams(
        true, true, true, R_PSX_DEFAULT_AFFINE, R_PSX_DEFAULT_RES_HEIGHT,
        false, false, 1280, 720);
    CHECK(psx3d.active);
    CHECK_NEAR(psx3d.snap_y, 240.0f, 1e-6);
    CHECK_NEAR(psx3d.snap_x, 427.0f, 1e-6);
    CHECK_NEAR(psx3d.affine_strength, 0.75f, 1e-6);
    CHECK_NEAR(psx3d.n64_3point, 0.0f, 1e-6);
    CHECK_NEAR(psx3d.packed_tex_mode, 0.75f, 1e-6);

    r_retro_3d_params_t n643d = R_Retro_Build3DParams(
        true, false, true, 0.75f, 240, true, true, 1280, 720);
    CHECK(n643d.active);
    CHECK_NEAR(n643d.snap_x, 0.0f, 1e-6);
    CHECK_NEAR(n643d.n64_3point, 1.0f, 1e-6);
    CHECK_NEAR(n643d.packed_tex_mode, 2.0f, 1e-6);

    r_retro_3d_params_t combo3d = R_Retro_Build3DParams(
        true, true, false, NAN, 0, true, true, 640, 480);
    CHECK(combo3d.active);
    CHECK_NEAR(combo3d.snap_x, 0.0f, 1e-6);
    CHECK_NEAR(combo3d.affine_strength, R_PSX_DEFAULT_AFFINE, 1e-6);
    CHECK_NEAR(combo3d.n64_3point, 1.0f, 1e-6);
    CHECK_NEAR(combo3d.packed_tex_mode, 2.0f + R_PSX_DEFAULT_AFFINE, 1e-6);

    /* 2. Unified post-process dispatcher: all 4 modes + precedence + bounds. */
    r_retro_post_params_t soft = R_Retro_BuildPostParams(
        true,
        true, true, 1, 480,
        true, 1, 240,
        true, 0.85f, 1, 240,
        true, 1, 1.0f, 1.3f, 600,
        1280, 720);
    CHECK(soft.active);
    CHECK(soft.mode == R_RETRO_POST_SOFTWARE);
    CHECK(soft.uses_palette_lut);
    CHECK_NEAR(soft.controls[0], 2.0f, 1e-6);
    CHECK_NEAR(soft.controls[1], 1.0f, 1e-6);
    CHECK_NEAR(soft.controls[2], 1.0f, 1e-6);
    CHECK_NEAR(soft.controls[3], 1.0f, 1e-6);
    CHECK_NEAR(soft.grid[1], 480.0f, 1e-6);
    CHECK_NEAR(soft.grid[0], 853.0f, 1e-6);

    r_retro_post_params_t soft_565 = R_Retro_BuildPostParams(
        true,
        true, false, 2, 0,
        false, 0, 240,
        false, 0.0f, 0, 240,
        false, 0, 0.0f, 1.0f, 600,
        1280, 720);
    CHECK(soft_565.active);
    CHECK(soft_565.mode == R_RETRO_POST_SOFTWARE);
    CHECK(!soft_565.uses_palette_lut);
    CHECK_NEAR(soft_565.controls[1], 2.0f, 1e-6);
    CHECK_NEAR(soft_565.controls[2], 0.0f, 1e-6);
    CHECK_NEAR(soft_565.grid[0], 1280.0f, 1e-6);
    CHECK_NEAR(soft_565.grid[1], 720.0f, 1e-6);

    r_retro_post_params_t psx_post = R_Retro_BuildPostParams(
        true,
        false, true, 1, 480,
        true, 1, 240,
        true, 0.85f, 1, 240,
        true, 1, 1.0f, 1.3f, 600,
        1280, 720);
    CHECK(psx_post.active);
    CHECK(psx_post.mode == R_RETRO_POST_PSX);
    CHECK(!psx_post.uses_palette_lut);
    CHECK_NEAR(psx_post.controls[0], 3.0f, 1e-6);
    CHECK_NEAR(psx_post.controls[1], 1.0f, 1e-6);
    CHECK_NEAR(psx_post.grid[1], 240.0f, 1e-6);
    CHECK_NEAR(psx_post.grid[0], 427.0f, 1e-6);

    r_retro_post_params_t n64_post = R_Retro_BuildPostParams(
        true,
        false, true, 1, 480,
        false, 1, 240,
        true, NAN, 1, 240,
        true, 1, 1.0f, 1.3f, 600,
        1280, 720);
    CHECK(n64_post.active);
    CHECK(n64_post.mode == R_RETRO_POST_N64);
    CHECK(!n64_post.uses_palette_lut);
    CHECK_NEAR(n64_post.controls[0], 4.0f, 1e-6);
    CHECK_NEAR(n64_post.controls[1], 1.0f, 1e-6);
    CHECK_NEAR(n64_post.controls[2], R_N64_DEFAULT_VI_BLUR, 1e-6);
    CHECK_NEAR(n64_post.grid[1], 240.0f, 1e-6);

    r_retro_post_params_t voodoo_post = R_Retro_BuildPostParams(
        true,
        false, true, 1, 480,
        false, 1, 240,
        false, 0.85f, 1, 240,
        true, 1, 1.0f, 1.3f, 600,
        1280, 720);
    CHECK(voodoo_post.active);
    CHECK(voodoo_post.mode == R_RETRO_POST_VOODOO2);
    CHECK_NEAR(voodoo_post.controls[0], 1.0f, 1e-6);

    r_retro_post_params_t none_post = R_Retro_BuildPostParams(
        true,
        false, true, 1, 480,
        false, 1, 240,
        false, 0.85f, 1, 240,
        false, 1, 1.0f, 1.3f, 600,
        1280, 720);
    CHECK(!none_post.active);
    CHECK(none_post.mode == R_RETRO_POST_NONE);
    CHECK_NEAR(none_post.controls[0], 0.0f, 1e-6);

    r_retro_post_params_t blocked_post = R_Retro_BuildPostParams(
        false,
        true, true, 1, 480,
        true, 1, 240,
        true, 0.85f, 1, 240,
        true, 1, 1.0f, 1.3f, 600,
        1280, 720);
    CHECK(!blocked_post.active);
    CHECK(blocked_post.mode == R_RETRO_POST_NONE);

    /* 3. Palette hash and 32x32x32 perceptual palette LUT correctness. */
    uint32_t pal[256];
    memset(pal, 0, sizeof(pal));
    pal[0] = 0xFF000000u; /* black */
    pal[1] = 0xFF0000FFu; /* pure red   (R=255, G=0, B=0) */
    pal[2] = 0xFF00FF00u; /* pure green (R=0, G=255, B=0) */
    pal[3] = 0xFFFF0000u; /* pure blue  (R=0, G=0, B=255) */
    pal[4] = 0xFFFFFFFFu; /* white */
    for (int i = 5; i < 255; i++) {
        uint8_t v = (uint8_t)i;
        pal[i] = 0xFF000000u | ((uint32_t)v << 16) | ((uint32_t)v << 8) | v;
    }
    pal[255] = 0x00FF00FFu; /* transparent key index 255 must be ignored */

    uint64_t h1 = R_Retro_HashPalette(pal);
    pal[255] = 0x00123456u;
    CHECK(R_Retro_HashPalette(pal) == h1);
    pal[1] = 0xFF0000FEu;
    CHECK(R_Retro_HashPalette(pal) != h1);
    pal[1] = 0xFF0000FFu;

    uint8_t *lut = malloc(R_RETRO_PALETTE_LUT_BYTES);
    CHECK(lut != NULL);
    R_Retro_BuildPaletteLut32(pal, lut);

    /* Black (0,0,0), Red (31,0,0), Green (0,31,0), Blue (0,0,31), White (31,31,31). */
    const int k_stride = R_RETRO_PALETTE_LUT_WIDTH * 4;
    const uint8_t *p_blk = &lut[0 * k_stride + (0 * 32 + 0) * 4];
    const uint8_t *p_red = &lut[0 * k_stride + (0 * 32 + 31) * 4];
    const uint8_t *p_grn = &lut[31 * k_stride + (0 * 32 + 0) * 4];
    const uint8_t *p_blu = &lut[0 * k_stride + (31 * 32 + 0) * 4];
    const uint8_t *p_wht = &lut[31 * k_stride + (31 * 32 + 31) * 4];
    CHECK(p_blk[0] == 0 && p_blk[1] == 0 && p_blk[2] == 0 && p_blk[3] == 255);
    CHECK(p_red[0] == 255 && p_red[1] == 0 && p_red[2] == 0 && p_red[3] == 255);
    CHECK(p_grn[0] == 0 && p_grn[1] == 255 && p_grn[2] == 0 && p_grn[3] == 255);
    CHECK(p_blu[0] == 0 && p_blu[1] == 0 && p_blu[2] == 255 && p_blu[3] == 255);
    CHECK(p_wht[0] == 255 && p_wht[1] == 255 && p_wht[2] == 255 && p_wht[3] == 255);

    /* Every LUT entry must be an exact member of pal[0..254] with alpha 255. */
    for (int y = 0; y < R_RETRO_PALETTE_LUT_HEIGHT; y++) {
        for (int x = 0; x < R_RETRO_PALETTE_LUT_WIDTH; x++) {
            const uint8_t *px = &lut[y * k_stride + x * 4];
            CHECK(px[3] == 255);
            uint32_t packed = 0xFF000000u | ((uint32_t)px[2] << 16) |
                              ((uint32_t)px[1] << 8) | (uint32_t)px[0];
            bool found = false;
            for (int i = 0; i < 255; i++) {
                if (pal[i] == packed) {
                    found = true;
                    break;
                }
            }
            CHECK(found);
        }
    }
    free(lut);
    return 0;
}

static int test_perf12_hw_caps_program_key_rg_and_clusters(void)
{
    /* 1. 4-tier hardware capability ladder & 32-bit VA/VRAM caps */
    r_hw_caps_t c32 = { 0 };
    c32.info.valid = true;
    c32.info.is_vulkan = true;
    c32.info.gpu_class = R_GPU_CLASS_DISCRETE;
    c32.info.dedicated_vram_mib = 8192;
    c32.info.compute_supported = true;
    c32.is_64bit_process = false;
    c32.ssbo_supported = true;
    c32.bindless_supported = true;
    c32.mdi_supported = true;
    R_EvaluateHwCaps(&c32, R_TIER_AUTO);
    CHECK(c32.max_tier == R_TIER_GPU_DRIVEN);
    CHECK(c32.effective_tier == R_TIER_GPU_DRIVEN);
    CHECK(c32.max_shadow_resolution <= 1024u);
    CHECK(c32.max_shadow_pages <= 64u);
    CHECK(c32.vk_device_slab_bytes == 8ULL * 1024ULL * 1024ULL);

    r_hw_caps_t c64 = c32;
    c64.is_64bit_process = true;
    R_EvaluateHwCaps(&c64, R_TIER_AUTO);
    CHECK(c64.effective_tier == R_TIER_GPU_DRIVEN);
    CHECK(c64.max_shadow_resolution == 2048u);
    CHECK(c64.max_shadow_pages == 128u);
    CHECK(c64.max_lights == 256u);
    CHECK(c64.vk_device_slab_bytes == 32ULL * 1024ULL * 1024ULL);

    /* Downgrade override via r_renderTier baseline must cap budgets */
    R_EvaluateHwCaps(&c64, R_TIER_BASELINE);
    CHECK(c64.effective_tier == R_TIER_BASELINE);
    CHECK(c64.max_lights == 64u);
    CHECK(c64.max_shadow_resolution == 1024u);

    /* Never claim a higher tier than detected hardware supports */
    r_hw_caps_t legacy = { 0 };
    legacy.info.valid = true;
    legacy.info.dedicated_vram_mib = 512;
    legacy.is_64bit_process = true;
    R_EvaluateHwCaps(&legacy, R_TIER_GPU_DRIVEN);
    CHECK(legacy.max_tier == R_TIER_LEGACY);
    CHECK(legacy.effective_tier == R_TIER_LEGACY);

    /* 2. Packed versioned glProgramKey_t */
    glProgramKey_t k1 = GL_MakeProgramKey(0x1234ULL, GLSEXT_GPU_LIGHTSTYLES, 0u);
    glProgramKey_t k2 = GL_MakeProgramKey(0x1234ULL, GLSEXT_GPU_LIGHTSTYLES, 0u);
    glProgramKey_t k3 = GL_MakeProgramKey(0x1234ULL, GLSEXT_BINDLESS_WORLD, 0u);
    CHECK(GL_ProgramKey_Equal(&k1, &k2));
    CHECK(GL_ProgramKey_Hash(&k1) == GL_ProgramKey_Hash(&k2));
    CHECK(!GL_ProgramKey_Equal(&k1, &k3));
    CHECK(k1.key_version == GL_PROGRAM_KEY_VERSION);

    /* 3. Frame render-graph lifetime aliasing & 30s idle pool eviction */
    r_rg_pool_t pool;
    R_RG_PoolInit(&pool, 4, 32ULL * 1024ULL * 1024ULL);
    r_rg_t rg;
    R_RG_BeginFrame(&rg);
    r_rg_image_desc_t desc = { 1280, 720, 1u, 1u,
                               R_RG_USAGE_COLOR_ATTACH | R_RG_USAGE_SAMPLED,
                               4ULL * 1024ULL * 1024ULL };
    uint32_t t0 = R_RG_DeclareTransient(&rg, "temp_a", &desc);
    uint32_t t1 = R_RG_DeclareTransient(&rg, "temp_b", &desc);
    uint32_t t2 = R_RG_DeclareTransient(&rg, "temp_c", &desc);
    uint32_t p0 = R_RG_AddPass(&rg, "p0", R_RG_PASS_GRAPHICS, false);
    R_RG_PassWrite(&rg, p0, t0, R_RG_STATE_COLOR_WRITE);
    uint32_t p1 = R_RG_AddPass(&rg, "p1", R_RG_PASS_GRAPHICS, false);
    R_RG_PassRead(&rg, p1, t0, R_RG_STATE_SHADER_READ);
    R_RG_PassWrite(&rg, p1, t1, R_RG_STATE_COLOR_WRITE);
    uint32_t p2 = R_RG_AddPass(&rg, "p2", R_RG_PASS_GRAPHICS, false);
    R_RG_PassRead(&rg, p2, t1, R_RG_STATE_SHADER_READ);
    R_RG_PassWrite(&rg, p2, t2, R_RG_STATE_COLOR_WRITE);
    CHECK(R_RG_Compile(&rg, &pool, 1, 1000, NULL, NULL));
    CHECK(rg.transient_resources == 3u);
    CHECK(rg.aliased_resources >= 1u);
    CHECK(rg.resources[t2].physical_slot == rg.resources[t0].physical_slot);
    CHECK(pool.live_count == 2u);
    CHECK(R_RG_PoolEvictIdle(&pool, 1000 + R_RG_IDLE_EVICT_MS + 1, R_RG_IDLE_EVICT_MS, NULL, NULL) == 2u);
    CHECK(pool.live_count == 0u && pool.idle_evictions == 2u);

    /* 4. Tier 2+ 256-light SSBO cluster mask parity with 64-light UBO */
    refdef_t fd;
    memset(&fd, 0, sizeof(fd));
    fd.fov_x = 90.0f;
    fd.fov_y = 60.0f;
    fd.width = 1280;
    fd.height = 720;
    renderer_light_cluster_uniform_t u;
    R_BuildLightClusterUniform(&fd, 2.0f, 4096.0f, 0.0f, 0.0f, 1280.0f, 720.0f, 1.0f, true, true, &u);
    float lights[128][4];
    for (int i = 0; i < 128; i++) {
        lights[i][0] = 128.0f + (float)(i % 16) * 12.0f;
        lights[i][1] = ((float)(i % 8) - 3.5f) * 32.0f;
        lights[i][2] = ((float)((i / 8) % 4) - 1.5f) * 24.0f;
        lights[i][3] = 96.0f;
    }
    static uint32_t m64[R_LIGHT_CLUSTER_COUNT][2];
    static uint32_t m256[R_LIGHT_CLUSTER_COUNT][R_LIGHT_CLUSTER_MASK_WORDS_SSBO];
    R_LightClusterComputeCpu(&u, lights, 64, m64);
    R_LightClusterComputeCpu256(&u, lights, 64, m256);
    for (uint32_t c = 0; c < R_LIGHT_CLUSTER_COUNT; c++) {
        CHECK(m256[c][0] == m64[c][0]);
        CHECK(m256[c][1] == m64[c][1]);
        CHECK(m256[c][2] == 0u && m256[c][3] == 0u);
    }
    R_LightClusterComputeCpu256(&u, lights, 128, m256);
    uint32_t high_or = 0;
    for (uint32_t c = 0; c < R_LIGHT_CLUSTER_COUNT; c++) {
        high_or |= m256[c][2] | m256[c][3];
    }
    CHECK(high_or != 0u);

    /* 5. PERF-09 GPU culling CPU reference & PERF-10 immutable snapshot */
    r_gpu_cull_uniform_t cu;
    memset(&cu, 0, sizeof(cu));
    /* Identity VP: clip box [-1,1]^3 */
    float ident[16] = { 1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1 };
    memcpy(cu.view_proj, ident, sizeof(ident));
    R_GpuCull_ExtractFrustumPlanes(ident, cu.frustum_planes);
    cu.view_origin[3] = 1.0f; /* frustum + backface */
    cu.surface_count = 2;
    r_gpu_cull_surface_t surfs[2];
    memset(surfs, 0, sizeof(surfs));
    uint32_t idx_count = 6u;
    surfs[0].bounds_min[0] = -0.2f; surfs[0].bounds_min[1] = -0.2f; surfs[0].bounds_min[2] = -0.2f;
    surfs[0].bounds_max[0] =  0.2f; surfs[0].bounds_max[1] =  0.2f; surfs[0].bounds_max[2] =  0.2f;
    memcpy(&surfs[0].bounds_max[3], &idx_count, sizeof(idx_count));
    surfs[1].bounds_min[0] = 5.0f;  surfs[1].bounds_min[1] = 5.0f;  surfs[1].bounds_min[2] = 5.0f;
    surfs[1].bounds_max[0] = 6.0f;  surfs[1].bounds_max[1] = 6.0f;  surfs[1].bounds_max[2] = 6.0f;
    memcpy(&surfs[1].bounds_max[3], &idx_count, sizeof(idx_count));
    r_draw_indexed_indirect_cmd_t cmds[2];
    uint32_t kept = R_GpuCull_EvaluateCpu(&cu, surfs, NULL, cmds, 2);
    CHECK(kept == 1u && cmds[0].index_count == 6u);

    /* Double-buffered immutable snapshot isolation */
    CHECK(R_RenderQueue_Init(false));
    entity_t src_ent;
    memset(&src_ent, 0, sizeof(src_ent));
    src_ent.model = 42;
    src_ent.origin[0] = 100.0f;
    dlight_t src_dl;
    memset(&src_dl, 0, sizeof(src_dl));
    src_dl.radius = 250.0f;
    fd.entities = &src_ent;
    fd.num_entities = 1;
    fd.dlights = &src_dl;
    fd.num_dlights = 1;
    const r_frame_snapshot_t *snap = R_RenderQueue_CaptureAndSubmit(&fd, NULL, NULL);
    CHECK(snap != NULL && snap->valid);
    /* Mutate caller memory after capture — snapshot must be untouched */
    src_ent.model = 999;
    src_dl.radius = 1.0f;
    CHECK(snap->fd.entities[0].model == 42);
    CHECK_NEAR(snap->fd.dlights[0].radius, 250.0f, 1e-6);
    vec3_t lp_pos = { 10.0f, 20.0f, 30.0f }, lp_col = { 0.5f, 0.6f, 0.7f }, lp_out = { 0 };
    R_RenderQueue_CacheLightPoint(lp_pos, lp_col, snap->frame_id);
    CHECK(R_RenderQueue_QueryCachedLightPoint(lp_pos, lp_out, 64.0f));
    CHECK_NEAR(lp_out[1], 0.6f, 1e-6);
    R_RenderQueue_Shutdown();
    return 0;
}

static int test_perf08_dds_bcn_mip_chains(void)
{
    /* 1. Legacy DXT5 8x8 with 3 mip levels (8x8=64B, 4x4=16B, 2x2=16B => 96B payload) */
    byte dds_dxt5[128 + 96];
    memset(dds_dxt5, 0, sizeof(dds_dxt5));
    memcpy(dds_dxt5, "DDS ", 4);
    WL32(dds_dxt5 + 4, 124);       /* dwSize */
    WL32(dds_dxt5 + 8, 0x21007u);  /* CAPS|HEIGHT|WIDTH|PIXELFORMAT|MIPMAPCOUNT */
    WL32(dds_dxt5 + 12, 8);        /* height */
    WL32(dds_dxt5 + 16, 8);        /* width */
    WL32(dds_dxt5 + 28, 3);        /* mipMapCount */
    WL32(dds_dxt5 + 76, 32);       /* pf.dwSize */
    WL32(dds_dxt5 + 80, 0x4u);     /* DDPF_FOURCC */
    memcpy(dds_dxt5 + 84, "DXT5", 4);
    for (size_t i = 0; i < 96; ++i) dds_dxt5[128 + i] = (byte)(i * 7 + 3);

    r_compressed_image_t img;
    memset(&img, 0, sizeof(img));
    CHECK(R_ParseDDS(dds_dxt5, sizeof(dds_dxt5), &img, malloc, free) == Q_ERR_SUCCESS);
    CHECK(img.format == R_TEX_FMT_BC3);
    CHECK(img.width == 8 && img.height == 8);
    CHECK(img.mip_count == 3);
    CHECK(img.mips[0].width == 8 && img.mips[0].size == 64 && img.mips[0].offset == 0);
    CHECK(img.mips[1].width == 4 && img.mips[1].size == 16 && img.mips[1].offset == 64);
    CHECK(img.mips[2].width == 2 && img.mips[2].size == 16 && img.mips[2].offset == 80);
    CHECK(img.has_alpha);
    R_FreeCompressedImage(&img, free);

    /* 2. DX10 BC7 8x8 with 2 mip levels (8x8=64B, 4x4=16B => 80B payload) */
    byte dds_bc7[128 + 20 + 80];
    memset(dds_bc7, 0, sizeof(dds_bc7));
    memcpy(dds_bc7, "DDS ", 4);
    WL32(dds_bc7 + 4, 124);
    WL32(dds_bc7 + 8, 0x21007u);
    WL32(dds_bc7 + 12, 8);
    WL32(dds_bc7 + 16, 8);
    WL32(dds_bc7 + 28, 2);
    WL32(dds_bc7 + 76, 32);
    WL32(dds_bc7 + 80, 0x4u);
    memcpy(dds_bc7 + 84, "DX10", 4);
    WL32(dds_bc7 + 128, 98); /* DXGI_FORMAT_BC7_UNORM */
    WL32(dds_bc7 + 132, 3);  /* D3D10_RESOURCE_DIMENSION_TEXTURE2D */
    WL32(dds_bc7 + 140, 1);  /* arraySize */

    CHECK(R_ParseDDS(dds_bc7, sizeof(dds_bc7), &img, malloc, free) == Q_ERR_SUCCESS);
    CHECK(img.format == R_TEX_FMT_BC7);
    CHECK(img.mip_count == 2);
    CHECK(img.mips[0].size == 64 && img.mips[1].size == 16);
    R_FreeCompressedImage(&img, free);

    /* 3. Truncated mip chain must reject cleanly or clamp to valid mips without overrun */
    CHECK(R_ParseDDS(dds_bc7, 128 + 20 + 64, &img, malloc, free) == Q_ERR_SUCCESS);
    CHECK(img.mip_count == 1);
    R_FreeCompressedImage(&img, free);

    /* 4. Truncated below mip 0 must fail */
    CHECK(R_ParseDDS(dds_bc7, 128 + 20 + 32, &img, malloc, free) < 0);

    return 0;
}

static int test_rend03_rend04_msaa_and_render_scale(void)
{
    /* MSAA sample sanitization */
    CHECK(R_Msaa_SanitizeSamples(0, 8) == 0);
    CHECK(R_Msaa_SanitizeSamples(1, 8) == 0);
    CHECK(R_Msaa_SanitizeSamples(-4, 8) == 0);
    CHECK(R_Msaa_SanitizeSamples(4, 0) == 0);
    CHECK(R_Msaa_SanitizeSamples(4, 1) == 0);
    CHECK(R_Msaa_SanitizeSamples(2, 8) == 2);
    CHECK(R_Msaa_SanitizeSamples(3, 8) == 2);
    CHECK(R_Msaa_SanitizeSamples(4, 8) == 4);
    CHECK(R_Msaa_SanitizeSamples(6, 8) == 4);
    CHECK(R_Msaa_SanitizeSamples(8, 8) == 8);
    CHECK(R_Msaa_SanitizeSamples(16, 8) == 8);
    CHECK(R_Msaa_SanitizeSamples(16, 16) == 16);

    /* Resolution scale clamping (supports supersampling up to 2.0x) */
    CHECK_NEAR(R_ResolutionScale_Clamp(0.01f), R_RESOLUTION_SCALE_MIN, 1e-6);
    CHECK_NEAR(R_ResolutionScale_Clamp(0.5f), 0.5f, 1e-6);
    CHECK_NEAR(R_ResolutionScale_Clamp(1.0f), 1.0f, 1e-6);
    CHECK_NEAR(R_ResolutionScale_Clamp(1.5f), 1.5f, 1e-6);
    CHECK_NEAR(R_ResolutionScale_Clamp(2.0f), 2.0f, 1e-6);
    CHECK_NEAR(R_ResolutionScale_Clamp(4.0f), R_RESOLUTION_SCALE_MAX, 1e-6);
    CHECK_NEAR(R_ResolutionScale_Clamp(NAN), 1.0f, 1e-6);
    CHECK_NEAR(R_ResolutionScale_Clamp(INFINITY), 1.0f, 1e-6);

    /* Adaptive mode ceiling stays <= 1.0x */
    CHECK_NEAR(R_ResolutionScale_ClampAdaptive(1.5f), 1.0f, 1e-6);
    CHECK_NEAR(R_ResolutionScale_ClampAdaptive(0.75f), 0.75f, 1e-6);

    /* Extent calculation: downscale, native, supersampling, hardware limit clamp */
    uint32_t rw = 0, rh = 0;
    R_ResolutionScale_CalcExtent(1280, 720, 0.5f, 0.5f, 16384, 16384, &rw, &rh);
    CHECK(rw == 640 && rh == 360);

    R_ResolutionScale_CalcExtent(1280, 720, 1.5f, 1.5f, 16384, 16384, &rw, &rh);
    CHECK(rw == 1920 && rh == 1080);

    R_ResolutionScale_CalcExtent(1280, 720, 2.0f, 2.0f, 16384, 16384, &rw, &rh);
    CHECK(rw == 2560 && rh == 1440);

    /* Clamping to maxImageDimension2D / GL_MAX_TEXTURE_SIZE preserves aspect */
    R_ResolutionScale_CalcExtent(3840, 2160, 2.0f, 2.0f, 4096, 4096, &rw, &rh);
    CHECK(rw == 4096 && rh == 2304);

    R_ResolutionScale_CalcExtent(0, 0, 1.0f, 1.0f, 4096, 4096, &rw, &rh);
    CHECK(rw == 1 && rh == 1);

    /* Nearest vs linear upscale predicate: crisp only for sub-native upscale */
    CHECK(!R_ResolutionScale_UseNearestUpscale(0, 640, 360, 1280, 720));
    CHECK(R_ResolutionScale_UseNearestUpscale(1, 640, 360, 1280, 720));
    CHECK(!R_ResolutionScale_UseNearestUpscale(1, 1280, 720, 1280, 720));
    CHECK(!R_ResolutionScale_UseNearestUpscale(1, 1920, 1080, 1280, 720));

    return 0;
}

static int test_rend06_rend07_decals_particles_reflect_shadows_znear(void)
{
    /* 1. REND-07: Non-cheat gl_znear clamp [0.5..8.0] */
    CHECK_NEAR(R_ClampZNear(0.01f), 0.5, 1e-6);
    CHECK_NEAR(R_ClampZNear(-4.0f), 0.5, 1e-6);
    CHECK_NEAR(R_ClampZNear(2.0f),  2.0, 1e-6);
    CHECK_NEAR(R_ClampZNear(6.5f),  6.5, 1e-6);
    CHECK_NEAR(R_ClampZNear(64.0f), 8.0, 1e-6);
    CHECK_NEAR(R_ClampZNear(NAN),   2.0, 1e-6);
    CHECK_NEAR(R_ClampZNear(INFINITY), 2.0, 1e-6);

    /* 2. REND-06: BSP polygon decal clipping (zero wall-corner overhang) */
    const vec3_t face_verts[4] = {
        {  0.0f,  0.0f, 0.0f },
        { 64.0f,  0.0f, 0.0f },
        { 64.0f, 64.0f, 0.0f },
        {  0.0f, 64.0f, 0.0f },
    };
    const vec3_t face_n = { 0.0f, 0.0f, 1.0f };
    vec3_t out_v[R_DECAL_MAX_VERTS_PER_POLY];
    vec2_t out_uv[R_DECAL_MAX_VERTS_PER_POLY];
    int out_n = 0;

    /* Corner impact: radius 16 at (60, 60, 0) must clip strictly to x<=64, y<=64 */
    const vec3_t corner_impact = { 60.0f, 60.0f, 0.5f };
    CHECK(R_Decal_ClipToConvexFace(corner_impact, face_n, 16.0f, 0.0f,
                                   face_n, 0.0f, face_verts, 4,
                                   out_v, out_uv, R_DECAL_MAX_VERTS_PER_POLY, &out_n));
    CHECK(out_n >= 3);
    for (int i = 0; i < out_n; i++) {
        CHECK(out_v[i][0] >= -0.05f && out_v[i][0] <= 64.05f);
        CHECK(out_v[i][1] >= -0.05f && out_v[i][1] <= 64.05f);
        CHECK(fabsf(out_v[i][2]) < 0.05f);
    }

    /* Back-facing normal must reject cleanly */
    const vec3_t back_n = { 0.0f, 0.0f, -1.0f };
    CHECK(!R_Decal_ClipToConvexFace(corner_impact, back_n, 16.0f, 0.0f,
                                    face_n, 0.0f, face_verts, 4,
                                    out_v, out_uv, R_DECAL_MAX_VERTS_PER_POLY, &out_n));

    /* Far off-plane impact must reject cleanly */
    const vec3_t far_impact = { 32.0f, 32.0f, 64.0f };
    CHECK(!R_Decal_ClipToConvexFace(far_impact, face_n, 8.0f, 0.0f,
                                    face_n, 0.0f, face_verts, 4,
                                    out_v, out_uv, R_DECAL_MAX_VERTS_PER_POLY, &out_n));

    /* Procedural decal atlas must populate all 5 combat decal tiles */
    byte *decal_atlas = calloc(R_DECAL_ATLAS_WIDTH * R_DECAL_ATLAS_HEIGHT, 4);
    CHECK(decal_atlas != NULL);
    R_Decal_GenerateAtlasRGBA(decal_atlas);
    for (int k = 0; k < R_DECAL_COUNT; k++) {
        const int col = k % R_DECAL_ATLAS_COLS;
        const int row = k / R_DECAL_ATLAS_COLS;
        int cx = col * R_DECAL_ATLAS_TILE_SIZE + R_DECAL_ATLAS_TILE_SIZE / 2;
        int cy = row * R_DECAL_ATLAS_TILE_SIZE + R_DECAL_ATLAS_TILE_SIZE / 2;
        CHECK(decal_atlas[(cy * R_DECAL_ATLAS_WIDTH + cx) * 4 + 3] > 64);
    }
    free(decal_atlas);

    /* 3. REND-06: Tiered procedural GPU particle atlas & classification */
    byte classic_tex[16 * 16 * 4], soft_tex[16 * 16 * 4];
    R_Particle_GenerateBasicRGBA(R_PARTICLES_CLASSIC, classic_tex);
    R_Particle_GenerateBasicRGBA(R_PARTICLES_SOFT, soft_tex);
    CHECK(memcmp(classic_tex, soft_tex, sizeof(classic_tex)) != 0);
    CHECK(classic_tex[(0 * 16 + 0) * 4 + 3] == 0);
    CHECK(classic_tex[(8 * 16 + 8) * 4 + 3] > 100);
    CHECK(soft_tex[(8 * 16 + 8) * 4 + 3] > 200);

    byte *part_atlas = calloc(R_PARTICLE_ATLAS_WIDTH * R_PARTICLE_ATLAS_HEIGHT, 4);
    CHECK(part_atlas != NULL);
    R_Particle_GenerateEnhancedAtlasRGBA(part_atlas);
    for (int t = 0; t < R_PARTICLE_ATLAS_COLS; t++) {
        int nonzero = 0;
        for (int y = 0; y < R_PARTICLE_ATLAS_TILE_SIZE; y++) {
            for (int x = 0; x < R_PARTICLE_ATLAS_TILE_SIZE; x++) {
                int gx = t * R_PARTICLE_ATLAS_TILE_SIZE + x;
                if (part_atlas[(y * R_PARTICLE_ATLAS_WIDTH + gx) * 4 + 3] > 40)
                    nonzero++;
            }
        }
        CHECK(nonzero > 200);
    }
    free(part_atlas);

    r_particle_tile_t tile;
    bool is_add = false;
    float smult = 0.0f;
    R_Particle_ClassifyEnhanced(COLOR_RGBA(128, 128, 128, 255), 1.0f, false, &tile, &is_add, &smult);
    CHECK(tile == R_PART_TILE_SMOKE && !is_add && smult > 1.5f);
    R_Particle_ClassifyEnhanced(COLOR_RGBA(255, 210, 60, 255), 1.0f, false, &tile, &is_add, &smult);
    CHECK(tile == R_PART_TILE_SPARK && is_add);
    R_Particle_ClassifyEnhanced(COLOR_RGBA(140, 190, 255, 255), 1.0f, true, &tile, &is_add, &smult);
    CHECK(tile == R_PART_TILE_BUBBLE && !is_add);

    /* 4. REND-06: Single-bounce planar reflection matrix & oblique clipping */
    const vec3_t water_n = { 0.0f, 0.0f, 1.0f };
    const float water_z = 32.0f;
    const vec3_t cam = { 100.0f, -50.0f, 96.0f };
    vec3_t mirrored;
    R_PlanarReflect_MirrorPoint(cam, water_n, water_z, mirrored);
    CHECK_NEAR(mirrored[0], 100.0, 1e-4);
    CHECK_NEAR(mirrored[1], -50.0, 1e-4);
    CHECK_NEAR(mirrored[2], -32.0, 1e-4);

    float rmat[16];
    R_PlanarReflect_BuildMatrix(water_n, water_z, rmat);
    float cam4[4] = { cam[0], cam[1], cam[2], 1.0f };
    float rcam4[4];
    mat4_mul_vec4(rmat, cam4, rcam4);
    CHECK_NEAR(rcam4[0], mirrored[0], 1e-4);
    CHECK_NEAR(rcam4[1], mirrored[1], 1e-4);
    CHECK_NEAR(rcam4[2], mirrored[2], 1e-4);

    /* Verify oblique clip maps a point on plane z=-40 to near plane (z=-w in GL, z=0 in VK). */
    float p_gl[16] = { 1,0,0,0,  0,1,0,0,  0,0,-1.001f,-1,  0,0,-4.0f,0 };
    float p_vk[16] = { 1,0,0,0,  0,1,0,0,  0,0,-1.0005f,-1, 0,0,-2.0f,0 };
    const vec4_t plane_cam = { 0.0f, 0.0f, -1.0f, -40.0f }; /* z_cam <= -40 */
    R_PlanarReflect_ObliqueProjectionGL(p_gl, plane_cam);
    R_PlanarReflect_ObliqueProjectionVK(p_vk, plane_cam);
    float on_plane[4] = { 10.0f, -5.0f, -40.0f, 1.0f };
    float clip_gl[4], clip_vk[4];
    mat4_mul_vec4(p_gl, on_plane, clip_gl);
    mat4_mul_vec4(p_vk, on_plane, clip_vk);
    CHECK_NEAR(clip_gl[2] / clip_gl[3], -1.0, 1e-3);
    CHECK_NEAR(clip_vk[2] / clip_vk[3],  0.0, 1e-3);

    /* 5. REND-06: Classic-q2 dynamic-light shadowmap opt-in promotion */
    shadow_frontend_state_t *sstate = calloc(1, sizeof(*sstate));
    CHECK(sstate != NULL);
    ShadowFrontend_Init(sstate);
    mock_compact_pages_backend_t mb;
    memset(&mb, 0, sizeof(mb));
    shadow_backend_ops_t ops = {
        .backend_name = "mock-classic-dl",
        .max_pages = 64,
        .max_resolution = 512,
        .supports_array_2d_pages = true,
        .supports_depth_compare_pages = true,
        .userdata = &mb,
        .begin_frame = mock_compact_begin_frame,
        .render_view = mock_compact_render_view,
    };
    dlight_t classic_dl;
    memset(&classic_dl, 0, sizeof(classic_dl));
    VectorSet(classic_dl.origin, 128.0f, 0.0f, 16.0f);
    VectorSet(classic_dl.color, 1.0f, 0.6f, 0.2f);
    classic_dl.radius = 220.0f;
    classic_dl.shadow = DL_SHADOW_NONE;

    refdef_t fd;
    memset(&fd, 0, sizeof(fd));
    fd.fov_x = 90.0f;
    fd.fov_y = 60.0f;
    fd.dlights = &classic_dl;
    fd.num_dlights = 1;

    shadow_frontend_policy_t pol = make_shadow_policy(4);
    pol.cull_cube_faces = false;
    pol.classic_dlights = false;
    ShadowFrontend_BuildFrame(sstate, &fd, NULL, &pol, &ops);
    CHECK(sstate->view_count == 0);

    pol.classic_dlights = true;
    ShadowFrontend_BuildFrame(sstate, &fd, NULL, &pol, &ops);
    CHECK(sstate->view_count == 6);

    ShadowFrontend_Shutdown(sstate);
    free(sstate);
    return 0;
}

static int test_rend08_rend09_linear_hdr_output_and_presentation_fx(void)
{
    /* 1. REND-09: Color pipeline parsing & naming */
    CHECK(R_ColorPipeline_Parse(NULL) == R_COLOR_PIPELINE_LEGACY);
    CHECK(R_ColorPipeline_Parse("legacy") == R_COLOR_PIPELINE_LEGACY);
    CHECK(R_ColorPipeline_Parse("linear") == R_COLOR_PIPELINE_LINEAR);
    CHECK(R_ColorPipeline_Parse("1") == R_COLOR_PIPELINE_LINEAR);
    CHECK(strcmp(R_ColorPipeline_Name(R_COLOR_PIPELINE_LEGACY), "legacy") == 0);
    CHECK(strcmp(R_ColorPipeline_Name(R_COLOR_PIPELINE_LINEAR), "linear") == 0);

    /* 2. REND-09: SMPTE ST 2084 PQ round-trip across 0..10000 nits */
    const float test_nits[] = { 0.0f, 1.0f, 80.0f, 200.0f, 1000.0f, 4000.0f, 10000.0f };
    for (size_t i = 0; i < q_countof(test_nits); ++i) {
        const float pq = R_Hdr_NitsToPQ(test_nits[i]);
        CHECK(pq >= 0.0f && pq <= 1.0f);
        const float rt = R_Hdr_PQToNits(pq);
        CHECK(fabsf(rt - test_nits[i]) <= max(0.05f, test_nits[i] * 0.001f));
    }

    /* 3. REND-09: Rec.709 -> Rec.2020 preserves D65 neutral white point */
    const float white709[3] = { 1.0f, 1.0f, 1.0f };
    float white2020[3] = { 0 };
    R_Hdr_Rec709ToRec2020(white709, white2020);
    CHECK(fabsf(white2020[0] - 1.0f) < 0.001f);
    CHECK(fabsf(white2020[1] - 1.0f) < 0.001f);
    CHECK(fabsf(white2020[2] - 1.0f) < 0.001f);

    /* 4. REND-09: HDR peak compression & display encoding (SDR, scRGB, HDR10 PQ) */
    const float scene_mid[3] = { 0.5f, 0.5f, 0.5f };
    const float scene_hi[3]  = { 10.0f, 10.0f, 10.0f };
    float out_sdr[3], out_scrgb[3], out_pq[3];
    R_Hdr_EncodeDisplaySignal(R_HDR_OUT_SDR, scene_mid, 200.0f, 1000.0f, out_sdr);
    CHECK(out_sdr[0] > 0.72f && out_sdr[0] < 0.75f); /* IEC sRGB OETF(0.5) ~= 0.735 */
    R_Hdr_EncodeDisplaySignal(R_HDR_OUT_SCRGB, scene_mid, 200.0f, 1000.0f, out_scrgb);
    CHECK(fabsf(out_scrgb[0] - (100.0f / 80.0f)) < 0.02f); /* 0.5 * 200 = 100 nits -> 1.25 scRGB */
    R_Hdr_EncodeDisplaySignal(R_HDR_OUT_SCRGB, scene_hi, 200.0f, 1000.0f, out_scrgb);
    CHECK(out_scrgb[0] > 5.0f && out_scrgb[0] <= (1000.0f / 80.0f + 0.01f));
    R_Hdr_EncodeDisplaySignal(R_HDR_OUT_HDR10_PQ, scene_mid, 200.0f, 1000.0f, out_pq);
    CHECK(out_pq[0] > 0.48f && out_pq[0] < 0.54f); /* PQ(100 nits) ~= 0.508 */

    /* 5. REND-09: Triangular PDF 1-LSB dither bounds & exposure discontinuity guard */
    for (int y = 0; y < 8; ++y) {
        for (int x = 0; x < 8; ++x) {
            float d = R_Hdr_TriangularDitherOffset(x, y, 255.0f);
            CHECK(d >= -(1.0f / 255.0f) - 1e-6f && d <= (1.0f / 255.0f) + 1e-6f);
        }
    }
    r_exposure_guard_t guard;
    memset(&guard, 0, sizeof(guard));
    vec3_t org = { 0.0f, 0.0f, 0.0f };
    CHECK(R_ExposureGuard_ShouldSnap(&guard, 1u, 0u, org));  /* first init snaps */
    CHECK(!R_ExposureGuard_ShouldSnap(&guard, 1u, 0u, org)); /* steady frame does not */
    org[0] = 300.0f;
    CHECK(R_ExposureGuard_ShouldSnap(&guard, 1u, 0u, org));  /* >256u teleport snaps */
    CHECK(!R_ExposureGuard_ShouldSnap(&guard, 1u, 0u, org));
    CHECK(R_ExposureGuard_ShouldSnap(&guard, 2u, 0u, org));  /* map load snaps */
    CHECK(R_ExposureGuard_ShouldSnap(&guard, 2u, 1u, org));  /* domain switch snaps */

    /* 6. REND-09: Diagnostic PFM writer verifies header & little-endian float payload */
    {
        const float px[6] = { 0.25f, 0.5f, 1.5f, 2.0f, 4.0f, 8.0f };
        const char *pfm_path = "rend09_unit_test.pfm";
        CHECK(R_Hdr_WritePFM(pfm_path, 2, 1, px, false));
        FILE *fp = fopen(pfm_path, "rb");
        CHECK(fp != NULL);
        char hdr[64] = { 0 };
        CHECK(fgets(hdr, sizeof(hdr), fp) != NULL && strncmp(hdr, "PF", 2) == 0);
        CHECK(fgets(hdr, sizeof(hdr), fp) != NULL && strncmp(hdr, "2 1", 3) == 0);
        CHECK(fgets(hdr, sizeof(hdr), fp) != NULL && strncmp(hdr, "-1.0", 4) == 0);
        float read_px[6] = { 0 };
        CHECK(fread(read_px, sizeof(float), 6, fp) == 6);
        fclose(fp);
        remove(pfm_path);
        for (int i = 0; i < 6; ++i) {
            CHECK(fabsf(read_px[i] - px[i]) < 1e-6f);
        }
    }

    /* 7. REND-08: Interactive liquid ripples ring buffer & packing */
    R_PresentationFX_Init();
    vec3_t r0 = { 10.0f, 20.0f, 0.0f };
    vec3_t r1 = { 500.0f, 0.0f, 0.0f };
    R_LiquidRipples_Add(r0, 64.0f, 1.0f, 10.0f);
    R_LiquidRipples_Add(r1, 96.0f, 1.2f, 10.2f);
    r_liquid_ripple_uniforms_t ru;
    vec3_t viewer = { 0.0f, 0.0f, 0.0f };
    R_LiquidRipples_PackUniforms(viewer, 10.5f, &ru);
    CHECK(ru.params[0][3] > 0.5f);
    CHECK(ru.params[1][3] > 0.5f);
    CHECK(fabsf(ru.pos_time[0][0] - 10.0f) < 1e-4f); /* nearest ripple sorted first */
    CHECK(fabsf(ru.pos_time[0][3] - 0.5f) < 1e-4f);  /* age = 0.5s */

    /* 8. REND-08: Smooth 200ms cinematic underwater transition (water/slime/lava) */
    R_Underwater_Reset();
    r_underwater_state_t uw;
    R_Underwater_Update(true, R_LIQUID_TYPE_WATER, 0.10f, &uw);
    CHECK(fabsf(uw.blend - 0.5f) < 0.02f); /* 100ms of 200ms fade */
    CHECK(uw.absorption_rgb[2] > uw.absorption_rgb[0]); /* water absorbs red */
    R_Underwater_Update(true, R_LIQUID_TYPE_LAVA, 0.15f, &uw);
    CHECK(uw.blend >= 0.99f);
    CHECK(uw.absorption_rgb[0] > uw.absorption_rgb[2]); /* lava absorbs blue */
    R_Underwater_Update(false, R_LIQUID_TYPE_NONE, 0.10f, &uw);
    R_Underwater_Update(false, R_LIQUID_TYPE_NONE, 0.10f, &uw);
    CHECK(uw.blend <= 0.001f);

    /* 9. REND-08: Camera motion blur fast-turn clamp & teleport reset */
    r_motion_blur_state_t mb;
    R_MotionBlur_Reset(&mb);
    vec2_t vel = { 0 };
    vec3_t p0 = { 0, 0, 0 }, a0 = { 0, 0, 0 };
    vec3_t a1 = { 0, 10.0f, 0 };
    vec3_t p_tele = { 500.0f, 0, 0 };
    R_MotionBlur_Update(&mb, 1u, p0, a0, 0.016f, 0.8f, vel);
    CHECK(vel[0] == 0.0f && vel[1] == 0.0f); /* first frame zero */
    R_MotionBlur_Update(&mb, 1u, p0, a1, 0.016f, 0.8f, vel);
    CHECK(fabsf(vel[0]) > 0.001f && fabsf(vel[0]) <= 0.035f + 1e-5f);
    R_MotionBlur_Update(&mb, 1u, p_tele, a0, 0.016f, 0.8f, vel);
    CHECK(vel[0] == 0.0f && vel[1] == 0.0f); /* >192u teleport snaps to zero */

    /* 10. REND-08: Classic-map static light sidecar JSON parser & malformed guard */
    r_map_light_set_t ls;
    const char *sidecar =
        "{\n"
        "  \"sun\": { \"dir\": [0.2, 0.4, -0.9], \"color\": [1.0, 0.95, 0.85], \"intensity\": 1.2 },\n"
        "  \"lights\": [\n"
        "    { \"origin\": [100, -50, 64], \"color\": [1.0, 0.6, 0.2], \"radius\": 240, \"intensity\": 1.5, \"shadow\": true },\n"
        "    { \"origin\": [-20, 40, 12], \"radius\": 180 }\n"
        "  ]\n"
        "}\n";
    CHECK(R_MapLights_ParseJson(sidecar, &ls));
    CHECK(ls.has_sun_override);
    CHECK(ls.count == 2u);
    CHECK(fabsf(ls.lights[0].origin[0] - 100.0f) < 1e-4f);
    CHECK(fabsf(ls.lights[0].radius - 240.0f) < 1e-4f);
    CHECK(ls.lights[0].cast_shadow);
    CHECK(ls.lights[0].from_sidecar);
    CHECK(!R_MapLights_ParseJson("not valid json", &ls));
    CHECK(ls.count == 0u);

    return 0;
}

static int test_rend11_realtime_lighting_and_shadows(void)
{
    /* 1. Lighting mode parsing & canonical names */
    CHECK(R_LightingMode_Parse("classic") == R_LIGHTING_CLASSIC);
    CHECK(R_LightingMode_Parse("0") == R_LIGHTING_CLASSIC);
    CHECK(R_LightingMode_Parse("hybrid") == R_LIGHTING_HYBRID);
    CHECK(R_LightingMode_Parse("1") == R_LIGHTING_HYBRID);
    CHECK(R_LightingMode_Parse("realtime") == R_LIGHTING_REALTIME);
    CHECK(R_LightingMode_Parse("2") == R_LIGHTING_REALTIME);
    CHECK(R_LightingMode_Parse("rt_hybrid") == R_LIGHTING_RT_HYBRID);
    CHECK(R_LightingMode_Parse("hybrid_rt") == R_LIGHTING_RT_HYBRID);
    CHECK(R_LightingMode_Parse("rthybrid") == R_LIGHTING_RT_HYBRID);
    CHECK(R_LightingMode_Parse("3") == R_LIGHTING_RT_HYBRID);
    CHECK(R_LightingMode_Parse("rt_full") == R_LIGHTING_RT_FULL);
    CHECK(R_LightingMode_Parse("full_rt") == R_LIGHTING_RT_FULL);
    CHECK(R_LightingMode_Parse("rt") == R_LIGHTING_RT_FULL);
    CHECK(R_LightingMode_Parse("raytraced") == R_LIGHTING_RT_FULL);
    CHECK(R_LightingMode_Parse("pathtraced") == R_LIGHTING_RT_FULL);
    CHECK(R_LightingMode_Parse("4") == R_LIGHTING_RT_FULL);
    CHECK(R_LightingMode_Parse("unknown_mode") == R_LIGHTING_CLASSIC);
    CHECK(strcmp(R_LightingMode_Name(R_LIGHTING_CLASSIC), "classic") == 0);
    CHECK(strcmp(R_LightingMode_Name(R_LIGHTING_HYBRID), "hybrid") == 0);
    CHECK(strcmp(R_LightingMode_Name(R_LIGHTING_REALTIME), "realtime") == 0);
    CHECK(strcmp(R_LightingMode_Name(R_LIGHTING_RT_HYBRID), "rt_hybrid") == 0);
    CHECK(strcmp(R_LightingMode_Name(R_LIGHTING_RT_FULL), "rt_full") == 0);
    CHECK(!R_LightingMode_IsRaytraced(R_LIGHTING_CLASSIC));
    CHECK(!R_LightingMode_IsRaytraced(R_LIGHTING_HYBRID));
    CHECK(!R_LightingMode_IsRaytraced(R_LIGHTING_REALTIME));
    CHECK(R_LightingMode_IsRaytraced(R_LIGHTING_RT_HYBRID));
    CHECK(R_LightingMode_IsRaytraced(R_LIGHTING_RT_FULL));

    /* 2. 8-step logarithmic ladder radius snapping (monotone, bounded, quantized) */
    float prev_r = 0.0f;
    for (float r = 16.0f; r <= 4096.0f; r *= 1.35f) {
        float snapped = ShadowFrontend_SnapLogLadder8(r);
        CHECK(snapped >= r - 1e-3f);
        CHECK(snapped >= prev_r - 1e-4f);
        prev_r = snapped;
    }
    /* Two nearby radii inside the same rung snap identically for stable CSM ortho size */
    float s1 = ShadowFrontend_SnapLogLadder8(505.0f);
    float s2 = ShadowFrontend_SnapLogLadder8(510.0f);
    CHECK_NEAR(s1, s2, 1e-4);

    /* 3. Source-plane frustum clipping (mixed-w-signs guard) */
    vec3_t corners[8] = {
        { -100, -100, -50 }, {  100, -100, -50 },
        {  100,  100, -50 }, { -100,  100, -50 },
        { -100, -100, 150 }, {  100, -100, 150 },
        {  100,  100, 150 }, { -100,  100, 150 },
    };
    vec3_t src_origin = { 0.0f, 0.0f, 0.0f };
    vec3_t light_dir = { 0.0f, 0.0f, 1.0f };
    vec3_t clipped[32];
    int n_clipped = ShadowFrontend_ClipFrustumToSourcePlane(
        corners, src_origin, light_dir, 4.0f, clipped);
    CHECK(n_clipped >= 4 && n_clipped <= 32);
    for (int i = 0; i < n_clipped; i++) {
        /* Every output point must sit on or strictly in front of source plane + near_w */
        CHECK(clipped[i][2] >= 3.99f);
    }

    /* 4. Tile-atlas budget halving + largest-first hand-back */
    int res[5] = { 1024, 1024, 512, 512, 512 };
    bool is_sun[5] = { true, true, false, false, false };
    int halves = 0, handbacks = 0;
    uint64_t used = 0;
    /* Budget = 1.5 Mpx (< 2*1M + 3*256k = 2.88M): must halve, then hand back largest that fit */
    uint64_t budget = 1500000ULL;
    ShadowFrontend_PlanTileAtlasBudget(res, is_sun, 5, 128, budget,
                                       &halves, &handbacks, &used);
    CHECK(halves > 0);
    CHECK(used <= budget);
    for (int i = 0; i < 5; i++) {
        CHECK(res[i] >= 128 && res[i] <= 1024);
    }
    /* Sun cascades should receive priority hand-back over smaller local tiles */
    CHECK(res[0] >= res[2]);

    /* 5. Seconds-based idle VRAM release hysteresis */
    shadow_frontend_state_t *sf = calloc(1, sizeof(*sf));
    CHECK(sf != NULL);
    ShadowFrontend_Init(sf);
    shadow_frontend_policy_t pol;
    memset(&pol, 0, sizeof(pol));
    pol.enabled = true;
    pol.idle_release_sec = 30.0f;
    sf->last_active_time_sec = 100.0;
    sf->current_time_sec = 115.0;
    sf->idle_vram_released = false;
    CHECK(!ShadowFrontend_IsIdleForRelease(sf, &pol));
    sf->current_time_sec = 131.0;
    CHECK(ShadowFrontend_IsIdleForRelease(sf, &pol));
    sf->idle_vram_released = true;
    CHECK(!ShadowFrontend_IsIdleForRelease(sf, &pol));
    ShadowFrontend_Shutdown(sf);
    free(sf);

    /* 6. Automatic entitystring parser (point light, targeted spot, worldspawn Sun) */
    const char *ent_str =
        "{\n"
        "\"classname\" \"worldspawn\"\n"
        "\"sky\" \"unit1_\"\n"
        "\"_sun_angles\" \"55 120 0\"\n"
        "\"_sun_color\" \"1.0 0.9 0.75\"\n"
        "\"_sun_light\" \"220\"\n"
        "}\n"
        "{\n"
        "\"classname\" \"light\"\n"
        "\"origin\" \"64 128 96\"\n"
        "\"light\" \"300\"\n"
        "\"_color\" \"1.0 0.5 0.25\"\n"
        "\"style\" \"5\"\n"
        "}\n"
        "{\n"
        "\"classname\" \"light\"\n"
        "\"origin\" \"0 0 128\"\n"
        "\"light\" \"250\"\n"
        "\"target\" \"spot_t1\"\n"
        "\"_cone\" \"35\"\n"
        "}\n"
        "{\n"
        "\"classname\" \"info_null\"\n"
        "\"targetname\" \"spot_t1\"\n"
        "\"origin\" \"0 0 0\"\n"
        "}\n";
    r_map_light_t parsed[16];
    r_worldspawn_sun_t ws_sun;
    uint32_t n_parsed = R_MapLights_ParseEntityString(ent_str, false, parsed, 16, &ws_sun);
    CHECK(n_parsed == 2u);
    CHECK(ws_sun.has_sun);
    CHECK(ws_sun.sun_dir[2] < -0.1f);
    CHECK(strcmp(ws_sun.sky_name, "unit1_") == 0);
    CHECK(!parsed[0].is_spot && parsed[0].lightstyle == 5u);
    CHECK_NEAR(parsed[0].origin[0], 64.0f, 1e-3);
    CHECK(parsed[1].is_spot);
    CHECK(parsed[1].direction[2] < -0.9f);
    CHECK(parsed[1].cone_cos > 0.5f && parsed[1].cone_cos < 0.95f);

    /* 7. Skybox cubemap luminance-centroid Sun analyzer */
    uint8_t sky_faces[6][16 * 16 * 4];
    const uint8_t *face_ptrs[6];
    int face_w[6], face_h[6];
    for (int f = 0; f < 6; f++) {
        face_ptrs[f] = sky_faces[f];
        face_w[f] = 16;
        face_h[f] = 16;
        for (int p = 0; p < 16 * 16; p++) {
            sky_faces[f][p * 4 + 0] = 40;
            sky_faces[f][p * 4 + 1] = 65;
            sky_faces[f][p * 4 + 2] = 110;
            sky_faces[f][p * 4 + 3] = 255;
        }
    }
    /* Plant a bright warm solar disc on face 4 ("up" / +Z) near center */
    for (int y = 6; y <= 9; y++) {
        for (int x = 6; x <= 9; x++) {
            int p = y * 16 + x;
            sky_faces[4][p * 4 + 0] = 255;
            sky_faces[4][p * 4 + 1] = 240;
            sky_faces[4][p * 4 + 2] = 200;
        }
    }
    vec3_t sky_sun_dir, sky_sun_col, sky_amb;
    CHECK(R_MapLights_AnalyzeSkyboxFaces(face_ptrs, face_w, face_h,
                                         sky_sun_dir, sky_sun_col, sky_amb));
    /* Sun disc in +Z means light travels downward (-Z) */
    CHECK(sky_sun_dir[2] < -0.5f);
    CHECK(sky_sun_col[0] > sky_sun_col[2]);
    CHECK(sky_amb[2] > 0.05f);

    /* 7b. Skybox analyzer ignores bright horizon glow bands (elevation >= 35 deg) */
    for (int f = 0; f < 6; f++) {
        for (int p = 0; p < 16 * 16; p++) {
            sky_faces[f][p * 4 + 0] = 60;
            sky_faces[f][p * 4 + 1] = 55;
            sky_faces[f][p * 4 + 2] = 50;
            sky_faces[f][p * 4 + 3] = 255;
        }
    }
    /* Paint blazing orange horizon band near y=7 (just above horizon) on side face 0 */
    for (int x = 0; x < 16; x++) {
        int p = 7 * 16 + x;
        sky_faces[0][p * 4 + 0] = 255;
        sky_faces[0][p * 4 + 1] = 160;
        sky_faces[0][p * 4 + 2] = 40;
    }
    CHECK(R_MapLights_AnalyzeSkyboxFaces(face_ptrs, face_w, face_h,
                                         sky_sun_dir, sky_sun_col, sky_amb));
    CHECK(sky_sun_dir[2] <= -0.57f);

    /* 7c. Baked-lightmap sun extraction matches floor contrast & directional wall bias */
    {
        bsp_t lm_bsp;
        memset(&lm_bsp, 0, sizeof(lm_bsp));
        mvertex_t verts[12] = {
            /* Face 0: horizontal floor (+Z), 256x256 */
            {{   0.0f,   0.0f,   0.0f }}, {{ 256.0f,   0.0f,   0.0f }},
            {{ 256.0f, 256.0f,   0.0f }}, {{   0.0f, 256.0f,   0.0f }},
            /* Face 1: east-facing wall (+X), bright sunlit */
            {{   0.0f,   0.0f,   0.0f }}, {{   0.0f, 256.0f,   0.0f }},
            {{   0.0f, 256.0f, 256.0f }}, {{   0.0f,   0.0f, 256.0f }},
            /* Face 2: west-facing wall (-X), shaded */
            {{ 256.0f,   0.0f,   0.0f }}, {{ 256.0f,   0.0f, 256.0f }},
            {{ 256.0f, 256.0f, 256.0f }}, {{ 256.0f, 256.0f,   0.0f }},
        };
        medge_t edges[12];
        msurfedge_t sedges[12];
        for (int f = 0; f < 3; ++f) {
            for (int k = 0; k < 4; ++k) {
                int idx = f * 4 + k;
                edges[idx].v[0] = (uint32_t)(f * 4 + k);
                edges[idx].v[1] = (uint32_t)(f * 4 + ((k + 1) & 3));
                sedges[idx].edge = (uint32_t)idx;
                sedges[idx].vert = 0;
            }
        }
        cplane_t planes[3];
        memset(planes, 0, sizeof(planes));
        VectorSet(planes[0].normal,  0.0f, 0.0f, 1.0f);
        VectorSet(planes[1].normal,  1.0f, 0.0f, 0.0f);
        VectorSet(planes[2].normal, -1.0f, 0.0f, 0.0f);
        mtexinfo_t tex;
        memset(&tex, 0, sizeof(tex));

        /* Floor lightmap: half warm sunlit (220,180,90), half warm shaded (90,72,38) */
        byte floor_lm[4 * 4 * 3];
        for (int i = 0; i < 16; ++i) {
            floor_lm[i * 3 + 0] = (i < 8) ? 220 : 90;
            floor_lm[i * 3 + 1] = (i < 8) ? 180 : 72;
            floor_lm[i * 3 + 2] = (i < 8) ?  90 : 38;
        }
        byte east_lm[4 * 4 * 3];
        byte west_lm[4 * 4 * 3];
        for (int i = 0; i < 16; ++i) {
            east_lm[i * 3 + 0] = 210; east_lm[i * 3 + 1] = 170; east_lm[i * 3 + 2] = 85;
            west_lm[i * 3 + 0] =  80; west_lm[i * 3 + 1] =  65; west_lm[i * 3 + 2] = 36;
        }
        mface_t faces[3];
        memset(faces, 0, sizeof(faces));
        byte *lms[3] = { floor_lm, east_lm, west_lm };
        for (int f = 0; f < 3; ++f) {
            faces[f].plane = &planes[f];
            faces[f].texinfo = &tex;
            faces[f].firstsurfedge = &sedges[f * 4];
            faces[f].numsurfedges = 4;
            faces[f].lightmap = lms[f];
            faces[f].lm_width = 4;
            faces[f].lm_height = 4;
            faces[f].numstyles = 1;
            faces[f].styles[0] = 0;
        }
        lm_bsp.vertices = verts;
        lm_bsp.numvertices = 12;
        lm_bsp.edges = edges;
        lm_bsp.numedges = 12;
        lm_bsp.surfedges = sedges;
        lm_bsp.numsurfedges = 12;
        lm_bsp.faces = faces;
        lm_bsp.numfaces = 3;

        uint8_t sky_exp[3] = { 255, 220, 220 };
        vec3_t b_dir, b_col, b_amb;
        float b_floor = 0.0f, b_ref = 0.0f;
        CHECK(R_MapLights_AnalyzeBakedSun(&lm_bsp, sky_exp, 3,
                                          b_dir, b_col, b_amb,
                                          &b_floor, &b_ref));
        /* Bright east (+X) wall -> light arrives from +X and travels toward -X, -Z */
        CHECK(b_dir[0] < -0.1f && b_dir[2] < -0.5f);
        /* Warm sun color & warm shadow ambient, natural non-zero shadow floor */
        CHECK(b_col[0] > b_col[2]);
        CHECK(b_amb[0] > b_amb[2]);
        CHECK(b_floor >= 0.28f && b_floor <= 0.68f);
        CHECK(b_ref > 0.50f && b_ref < 1.0f);
    }

    /* 8. Full R_MapLights lifecycle: BuildForBsp + dedup GatherFrameLights + dynamic GI bounce */
    R_MapLights_Init();
    cvar_t *cv_mode = Cvar_FindVar("r_lighting_mode");
    cvar_t *cv_gi = Cvar_FindVar("r_realtime_gi");
    CHECK(cv_mode != NULL && cv_gi != NULL);
    Cvar_SetByVar(cv_mode, "realtime", FROM_CONSOLE);
    Cvar_SetByVar(cv_gi, "2", FROM_CONSOLE);

    bsp_t fake_bsp;
    memset(&fake_bsp, 0, sizeof(fake_bsp));
    mnode_t root_node;
    memset(&root_node, 0, sizeof(root_node));
    VectorSet(root_node.mins, -256.0f, -256.0f, -64.0f);
    VectorSet(root_node.maxs,  256.0f,  256.0f, 256.0f);
    fake_bsp.nodes = &root_node;
    fake_bsp.numnodes = 1;
    fake_bsp.entitystring = (char *)ent_str;

    R_MapLights_BuildForBsp(&fake_bsp, "maps/rend11_unit.bsp");
    const r_gi_grid_t *gi = R_MapLights_GetGiGrid();
    CHECK(gi != NULL && gi->valid);

    vec3_t probe = { 64.0f, 128.0f, 96.0f };
    vec3_t gi_before, gi_after;
    float sky_before = 0.0f, sky_after = 0.0f;
    R_MapLights_SampleGiGridCpu(gi, probe, gi_before, &sky_before);

    /* Inject a strong red dynamic light near probe and verify 1-bounce GI responds */
    dlight_t dyn;
    memset(&dyn, 0, sizeof(dyn));
    VectorCopy(probe, dyn.origin);
    VectorSet(dyn.color, 1.0f, 0.1f, 0.05f);
    dyn.radius = 256.0f;
    dyn.intensity = 2.0f;
    R_MapLights_UpdateDynamicGi(&dyn, 1);
    R_MapLights_SampleGiGridCpu(gi, probe, gi_after, &sky_after);
    CHECK(gi_after[0] > gi_before[0] + 0.02f);

    /* Deduplication: a CS_SHADOWLIGHT coinciding with extracted entity light 0 must not double-emit */
    refdef_t rfd;
    memset(&rfd, 0, sizeof(rfd));
    VectorSet(rfd.vieworg, 32.0f, 64.0f, 64.0f);
    dlight_t live_dl;
    memset(&live_dl, 0, sizeof(live_dl));
    VectorSet(live_dl.origin, 64.0f, 128.0f, 96.0f);
    VectorSet(live_dl.color, 1.0f, 0.5f, 0.25f);
    live_dl.radius = 300.0f;
    live_dl.intensity = 1.0f;
    live_dl.shadow = 1u;
    live_dl.shadow_stable_id = 1u;
    rfd.dlights = &live_dl;
    rfd.num_dlights = 1;
    dlight_t gathered[32];
    int n_gathered = R_MapLights_GatherFrameLights(&fake_bsp, &rfd, false, false, gathered, 32);
    /* Expect 1 live shadowlight + 1 non-overlapping spot light = 2 (not 3!) */
    CHECK(n_gathered == 2);

    /* Restore classic default mode */
    Cvar_SetByVar(cv_mode, "classic", FROM_CONSOLE);
    R_MapLights_Shutdown();
    return 0;
}

static int test_rend12_volumetrics(void)
{
    /* 1. Quality grid ladder & bounds clamping */
    const r_vol_grid_spec_t g_low = R_Volumetrics_GetGridSpec(R_VOL_QUALITY_LOW);
    const r_vol_grid_spec_t g_med = R_Volumetrics_GetGridSpec(R_VOL_QUALITY_MEDIUM);
    const r_vol_grid_spec_t g_hi  = R_Volumetrics_GetGridSpec(R_VOL_QUALITY_HIGH);
    const r_vol_grid_spec_t g_ult = R_Volumetrics_GetGridSpec(R_VOL_QUALITY_ULTRA);
    CHECK(g_low.width == 80u && g_low.height == 45u && g_low.depth == 48u);
    CHECK(g_med.width == 120u && g_med.height == 68u && g_med.depth == 64u);
    CHECK(g_hi.width == 160u && g_hi.height == 90u && g_hi.depth == 96u);
    CHECK(g_ult.width == 160u && g_ult.height == 90u && g_ult.depth == 128u);
    CHECK(g_low.raymarch_steps >= 8u && g_ult.raymarch_steps <= 16u);
    CHECK(R_Volumetrics_GetGridSpec((r_vol_quality_t)-5).width == g_low.width);
    CHECK(R_Volumetrics_GetGridSpec((r_vol_quality_t)99).depth == g_ult.depth);

    /* 2. 48-unit near-camera smoothstep ramp */
    CHECK_NEAR(R_Vol_NearRamp(-10.0f), 0.0f, 1e-6);
    CHECK_NEAR(R_Vol_NearRamp(0.0f), 0.0f, 1e-6);
    CHECK_NEAR(R_Vol_NearRamp(24.0f), 0.5f, 1e-5);
    CHECK_NEAR(R_Vol_NearRamp(48.0f), 1.0f, 1e-6);
    CHECK_NEAR(R_Vol_NearRamp(200.0f), 1.0f, 1e-6);
    CHECK(R_Vol_NearRamp(12.0f) < R_Vol_NearRamp(24.0f));
    CHECK(R_Vol_NearRamp(24.0f) < R_Vol_NearRamp(36.0f));

    /* 3. Monotonic per-channel soft saturation ceilings */
    CHECK_NEAR(R_Vol_SoftCeiling(0.0f, 0.35f), 0.0f, 1e-6);
    CHECK_NEAR(R_Vol_SoftCeiling(-1.0f, 0.35f), 0.0f, 1e-6);
    float prev_c = 0.0f;
    for (int i = 1; i <= 20; ++i) {
        float x = (float)i * 0.25f;
        float y = R_Vol_SoftCeiling(x, 0.35f);
        CHECK(y > prev_c);
        CHECK(y < 0.35f);
        prev_c = y;
    }
    CHECK(R_Vol_SoftCeiling(100.0f, 0.35f) > 0.349f);
    vec3_t in_rgb = { 0.1f, 0.5f, 4.0f }, out_rgb;
    R_Vol_SoftCeilingRGB(in_rgb, 0.45f, out_rgb);
    CHECK(out_rgb[0] > 0.0f && out_rgb[0] < out_rgb[1]);
    CHECK(out_rgb[1] < out_rgb[2] && out_rgb[2] < 0.45f);

    /* 4. Two-octave multi-scattering transmittance (luminous dense fog) */
    CHECK_NEAR(R_Vol_MultiScatterTransmittance(0.0f), 1.0f, 1e-6);
    float ms1 = R_Vol_MultiScatterTransmittance(1.5f);
    float ss1 = expf(-1.5f);
    CHECK(ms1 > ss1 && ms1 < 1.0f);
    CHECK_NEAR(ms1, 0.65f * expf(-1.5f) + 0.35f * expf(-0.375f), 1e-5);
    CHECK(R_Vol_MultiScatterTransmittance(100.0f) >= 0.0f);

    /* 5. Henyey-Greenstein phase normalization & forward peak */
    CHECK_NEAR(R_Vol_HenyeyGreenstein(0.5f, 0.0f), 1.0f / (4.0f * (float)M_PI), 1e-5);
    CHECK(R_Vol_HenyeyGreenstein(1.0f, 0.65f) > R_Vol_HenyeyGreenstein(-1.0f, 0.65f));
    /* Numerical integral over sphere: 2*pi * integral_{-1..1} p(u) du == 1.0 */
    double hg_sum = 0.0;
    const int hg_n = 2000;
    for (int i = 0; i < hg_n; ++i) {
        float u = -1.0f + ((float)i + 0.5f) * (2.0f / (float)hg_n);
        hg_sum += (double)R_Vol_HenyeyGreenstein(u, 0.62f) * (2.0 / (double)hg_n);
    }
    CHECK_NEAR((float)(2.0 * M_PI * hg_sum), 1.0f, 1e-3);

    /* 6. Analytical Beer-Lambert segment integration */
    vec3_t sc = { 0.8f, 0.4f, 0.2f };
    vec3_t insc = { 0 };
    float tr = 0.0f;
    R_Vol_BeerLambertSegment(sc, 0.0f, 10.0f, insc, &tr);
    CHECK_NEAR(tr, 1.0f, 1e-6);
    CHECK_NEAR(insc[0], 8.0f, 1e-4);
    CHECK_NEAR(insc[1], 4.0f, 1e-4);
    R_Vol_BeerLambertSegment(sc, 0.05f, 20.0f, insc, &tr);
    float expected_t = expf(-1.0f);
    CHECK_NEAR(tr, expected_t, 1e-5);
    CHECK_NEAR(insc[0], (0.8f / 0.05f) * (1.0f - expected_t), 1e-4);

    /* 7. Exponential depth slice round-trip */
    const float znear = 4.0f, zfar = 2048.0f;
    for (int s = 0; s <= 16; ++s) {
        float sn = (float)s / 16.0f;
        float d = R_Vol_SliceDepth(sn, znear, zfar);
        float sn2 = R_Vol_DepthToSlice(d, znear, zfar);
        CHECK_NEAR(sn, sn2, 1e-4);
    }

    /* 8. Analytical 6-plane light-frustum ray clipping */
    const vec4_t box_planes[6] = {
        {  1.0f,  0.0f,  0.0f, 10.0f }, /* x >= -10 */
        { -1.0f,  0.0f,  0.0f, 10.0f }, /* x <=  10 */
        {  0.0f,  1.0f,  0.0f, 10.0f }, /* y >= -10 */
        {  0.0f, -1.0f,  0.0f, 10.0f }, /* y <=  10 */
        {  0.0f,  0.0f,  1.0f, 10.0f }, /* z >= -10 */
        {  0.0f,  0.0f, -1.0f, 10.0f }, /* z <=  10 */
    };
    vec3_t ro = { -50.0f, 0.0f, 0.0f }, rd = { 1.0f, 0.0f, 0.0f };
    float ct0 = 0.0f, ct1 = 0.0f;
    CHECK(R_Vol_ClipRayToFrustum6(ro, rd, 0.0f, 100.0f, box_planes, &ct0, &ct1));
    CHECK_NEAR(ct0, 40.0f, 1e-4);
    CHECK_NEAR(ct1, 60.0f, 1e-4);
    vec3_t ro_miss = { -50.0f, 25.0f, 0.0f };
    CHECK(!R_Vol_ClipRayToFrustum6(ro_miss, rd, 0.0f, 100.0f, box_planes, &ct0, &ct1));

    /* 9. Tier 1 LRU viewport pool (0 per-frame reallocations under mirrors/dynamic res) */
    r_vol_lru_pool_t pool;
    R_Vol_LruPool_Reset(&pool);
    bool alloc = false;
    int s0 = R_Vol_LruPool_Acquire(&pool, 640, 360, &alloc); CHECK(s0 == 0 && alloc);
    int s1 = R_Vol_LruPool_Acquire(&pool, 320, 180, &alloc); CHECK(s1 == 1 && alloc);
    int s2 = R_Vol_LruPool_Acquire(&pool, 512, 288, &alloc); CHECK(s2 == 2 && alloc);
    int s3 = R_Vol_LruPool_Acquire(&pool, 480, 270, &alloc); CHECK(s3 == 3 && alloc);
    CHECK(pool.allocations == 4u && pool.evictions == 0u);
    /* Alternating between main, mirror, and dynamic-res extents -> 100% cache hits */
    for (int f = 0; f < 32; ++f) {
        int h0 = R_Vol_LruPool_Acquire(&pool, 640, 360, &alloc); CHECK(h0 == s0 && !alloc);
        int h1 = R_Vol_LruPool_Acquire(&pool, 320, 180, &alloc); CHECK(h1 == s1 && !alloc);
    }
    CHECK(pool.allocations == 4u && pool.evictions == 0u && pool.hits == 64u);
    /* 5th distinct extent evicts LRU slot (s2 = 512x288, least recently used) */
    int s4 = R_Vol_LruPool_Acquire(&pool, 800, 450, &alloc);
    CHECK(s4 == s2 && alloc && pool.allocations == 5u && pool.evictions == 1u);

    /* 10. BSP local fog volume entity parser (normal + dark absorbing exclusion) */
    const char *fog_ents =
        "{\n"
        "\"classname\" \"func_fog\"\n"
        "\"origin\" \"100 200 50\"\n"
        "\"size\" \"256 128 64\"\n"
        "\"angles\" \"0 90 0\"\n"
        "\"color\" \"0.4 0.6 0.8\"\n"
        "\"density\" \"0.008\"\n"
        "\"feather\" \"0.25\"\n"
        "}\n"
        "{\n"
        "\"classname\" \"fog_volume\"\n"
        "\"origin\" \"-50 0 16\"\n"
        "\"mins\" \"-64 -64 -32\"\n"
        "\"maxs\" \"64 64 32\"\n"
        "\"color\" \"0.01 0.01 0.01\"\n"
        "\"density\" \"0.02\"\n"
        "}\n";
    r_vol_local_volume_t vols[4];
    uint32_t vcount = R_Volumetrics_ParseEntities(fog_ents, vols, 4);
    CHECK(vcount == 2u);
    CHECK_NEAR(vols[0].center[0], 100.0f, 1e-4);
    CHECK_NEAR(vols[0].half_extents[0], 128.0f, 1e-4);
    CHECK_NEAR(vols[0].edge_feather, 0.25f, 1e-4);
    CHECK(!vols[0].absorbing_dark);
    CHECK(vols[1].absorbing_dark);
    CHECK_NEAR(vols[1].half_extents[0], 64.0f, 1e-4);

    /* 11. Lifecycle, Tier 1 auto-fallback, rollback, debug determinism, teleport reset */
    R_Volumetrics_Init();
    cvar_t *cv_vol = Cvar_FindVar("r_volumetrics");
    cvar_t *cv_dbg = Cvar_FindVar("r_volumetric_debug");
    CHECK(cv_vol != NULL && cv_dbg != NULL);
    CHECK(R_Volumetrics_GetRequestedMode() == R_VOL_MODE_OFF);
    CHECK(!R_Volumetrics_IsEnabled());

    refdef_t fd;
    memset(&fd, 0, sizeof(fd));
    fd.width = 1280;
    fd.height = 720;
    fd.fov_x = 90.0f;
    fd.fov_y = 60.0f;
    VectorSet(fd.vieworg, 0.0f, 0.0f, 64.0f);
    VectorSet(fd.viewangles, 0.0f, 0.0f, 0.0f);

    r_volumetric_ubo_t ubo;
    CHECK(!R_Volumetrics_BuildFrameUniforms(&fd, NULL, NULL, 1280, 720, 4.0f, 4096.0f, 1.0f, true, &ubo));

    /* Mode 2 on Tier 1 hardware without compute -> auto-downgrades to Mode 1 */
    Cvar_SetByVar(cv_vol, "2", FROM_CONSOLE);
    CHECK(R_Volumetrics_ResolveEffectiveMode(false) == R_VOL_MODE_RAYMARCH);
    CHECK(R_Volumetrics_ResolveEffectiveMode(true) == R_VOL_MODE_FROXELS);

    /* RDF_NOWORLDMODEL viewports must never activate volumetrics */
    fd.rdflags = RDF_NOWORLDMODEL;
    CHECK(!R_Volumetrics_BuildFrameUniforms(&fd, NULL, NULL, 1280, 720, 4.0f, 4096.0f, 1.0f, true, &ubo));
    fd.rdflags = 0;

    /* Normal frame 0 (history unprimed -> temporal weight 0), frame 1 (history valid -> > 0) */
    R_Volumetrics_ResetHistory();
    CHECK(R_Volumetrics_BuildFrameUniforms(&fd, NULL, NULL, 1280, 720, 4.0f, 4096.0f, 1.0f, true, &ubo));
    CHECK_NEAR(ubo.prev_forward[3], 0.0f, 1e-6);
    CHECK_NEAR(ubo.prev_origin[3], 1.0f, 1e-6); /* GL uv_y_sign = +1 */
    fd.time += 0.016f;
    CHECK(R_Volumetrics_BuildFrameUniforms(&fd, NULL, NULL, 1280, 720, 4.0f, 4096.0f, -1.0f, true, &ubo));
    CHECK(ubo.prev_forward[3] > 0.5f);
    CHECK_NEAR(ubo.prev_origin[3], -1.0f, 1e-6); /* VK uv_y_sign = -1 */

    /* Teleport (> 256 u) resets temporal history immediately to prevent smearing */
    fd.vieworg[0] += 512.0f;
    fd.time += 0.016f;
    CHECK(R_Volumetrics_BuildFrameUniforms(&fd, NULL, NULL, 1280, 720, 4.0f, 4096.0f, 1.0f, true, &ubo));
    CHECK_NEAR(ubo.prev_forward[3], 0.0f, 1e-6);

    /* Debug mode 1 & 2 disable jitter and temporal history for exact pixel leak comparison */
    fd.time += 0.016f;
    CHECK(R_Volumetrics_BuildFrameUniforms(&fd, NULL, NULL, 1280, 720, 4.0f, 4096.0f, 1.0f, true, &ubo));
    Cvar_SetByVar(cv_dbg, "1", FROM_CONSOLE);
    fd.time += 0.016f;
    CHECK(R_Volumetrics_BuildFrameUniforms(&fd, NULL, NULL, 1280, 720, 4.0f, 4096.0f, 1.0f, true, &ubo));
    CHECK_NEAR(ubo.limits_debug[3], 1.0f, 1e-6);
    CHECK_NEAR(ubo.prev_forward[3], 0.0f, 1e-6);
    CHECK_NEAR(ubo.jitter_params[0], 0.0f, 1e-6);
    CHECK_NEAR(ubo.jitter_params[1], 0.0f, 1e-6);
    CHECK_NEAR(ubo.jitter_params[2], 0.0f, 1e-6);
    CHECK_NEAR(ubo.jitter_params[3], 0.0f, 1e-6);

    /* Restore defaults */
    Cvar_SetByVar(cv_dbg, "0", FROM_CONSOLE);
    Cvar_SetByVar(cv_vol, "0", FROM_CONSOLE);
    R_Volumetrics_Shutdown();
    return 0;
}

static int test_fog_heightfog_and_volumetric_replacement(void)
{
    /* 1. Exact IEC 61966-2-1 sRGB -> linear fog color pipeline conversion. */
    const vec3_t srgb_col = { 0.5f, 0.25f, 1.0f };
    vec3_t out_leg = { 0 }, out_lin = { 0 };
    R_Fog_ColorToPipeline(srgb_col, false, out_leg);
    R_Fog_ColorToPipeline(srgb_col, true, out_lin);
    CHECK_NEAR(out_leg[0], 0.5f, 1e-6);
    CHECK_NEAR(out_leg[1], 0.25f, 1e-6);
    CHECK_NEAR(out_leg[2], 1.0f, 1e-6);
    CHECK_NEAR(out_lin[0], 0.214041f, 2e-4);
    CHECK_NEAR(out_lin[1], 0.050876f, 2e-4);
    CHECK_NEAR(out_lin[2], 1.0f, 1e-6);
    /* Malformed/NaN fog channels sanitize safely. */
    const vec3_t bad_col = { -2.0f, NAN, INFINITY };
    R_Fog_ColorToPipeline(bad_col, true, out_lin);
    CHECK(isfinite(out_lin[0]) && out_lin[0] >= 0.0f);
    CHECK(isfinite(out_lin[1]) && out_lin[1] >= 0.0f);
    CHECK(isfinite(out_lin[2]) && out_lin[2] >= 0.0f);

    /* 2. Auto-normalization of 0..255 vs 0..1 RGB fog inputs. */
    vec3_t norm_rgb = { 0 };
    R_Fog_NormalizeRgb(128.0f, 64.0f, 255.0f, norm_rgb);
    CHECK_NEAR(norm_rgb[0], 128.0f / 255.0f, 1e-5);
    CHECK_NEAR(norm_rgb[1], 64.0f / 255.0f, 1e-5);
    CHECK_NEAR(norm_rgb[2], 1.0f, 1e-5);
    vec3_t unit_rgb = { 0 };
    R_Fog_NormalizeRgb(0.3f, 0.6f, 0.9f, unit_rgb);
    CHECK_NEAR(unit_rgb[0], 0.3f, 1e-6);
    CHECK_NEAR(unit_rgb[1], 0.6f, 1e-6);
    CHECK_NEAR(unit_rgb[2], 0.9f, 1e-6);

    /* 3. Height fog: overflow-free, NaN-free, single-start.w color gradient
     *    matching retail Q2RE mgu5trial (start_dist=2000 cyan, end_dist=-1500
     *    red, falloff=0.06, density=0.002 -> exp(0.06 * 1816) = exp(108.96)
     *    would overflow float32 without clamping!). */
    player_heightfog_t hf_mgu5;
    memset(&hf_mgu5, 0, sizeof(hf_mgu5));
    VectorSet(hf_mgu5.start.color, 0.0f, 0.773f, 1.0f);
    hf_mgu5.start.dist = 2000.0f;
    VectorSet(hf_mgu5.end.color, 0.388f, 0.067f, 0.0f);
    hf_mgu5.end.dist = -1500.0f;
    hf_mgu5.density = 0.002f;
    hf_mgu5.falloff = 0.06f;

    const vec3_t view_mgu5  = { 0.0f, 0.0f, 184.0f };
    const vec3_t frag_mgu5  = { 512.0f, 0.0f, 184.0f };
    vec3_t hf_rgb = { 0 }, hf_mgu5_rgb = { 0 };
    float hf_fac = 0.0f;
    R_Fog_EvalHeightFog(view_mgu5, frag_mgu5, 512.0f, &hf_mgu5, false, hf_mgu5_rgb, &hf_fac);
    VectorCopy(hf_mgu5_rgb, hf_rgb);
    CHECK(isfinite(hf_fac) && hf_fac > 0.1f && hf_fac <= 1.0f);
    CHECK(isfinite(hf_rgb[0]) && isfinite(hf_rgb[1]) && isfinite(hf_rgb[2]));
    /* Fraction at z=184 between 2000 and -1500 is (184-2000)/(-3500) = 0.5189
     * -> cyan-teal (~0.201, 0.407, 0.481), NOT solid red (0.388, 0.067, 0)! */
    CHECK_NEAR(hf_rgb[0], 0.201f, 0.01f);
    CHECK_NEAR(hf_rgb[1], 0.407f, 0.01f);
    CHECK_NEAR(hf_rgb[2], 0.481f, 0.01f);

    /* Horizontal ray (dir_z == 0) vs tiny slant (dir_z = 1e-7) continuity,
     * plus degenerate start_dist == end_dist and zero distance safety. */
    player_heightfog_t hf_simple = hf_mgu5;
    hf_simple.start.dist = 0.0f;
    hf_simple.end.dist = 200.0f;
    hf_simple.density = 0.003f;
    hf_simple.falloff = 0.01f;
    const vec3_t v0 = { 0.0f, 0.0f, 100.0f };
    const vec3_t f_horiz = { 300.0f, 0.0f, 100.0f };
    const vec3_t f_slant = { 300.0f, 0.0f, 100.0001f };
    float f0 = 0.0f, f1 = 0.0f, f_degen = 0.0f, f_zero = 1.0f;
    R_Fog_EvalHeightFog(v0, f_horiz, 300.0f, &hf_simple, false, hf_rgb, &f0);
    R_Fog_EvalHeightFog(v0, f_slant, 300.0f, &hf_simple, false, hf_rgb, &f1);
    CHECK(isfinite(f0) && isfinite(f1) && fabsf(f0 - f1) < 1e-3f);
    player_heightfog_t hf_degen = hf_simple;
    hf_degen.start.dist = 100.0f;
    hf_degen.end.dist = 100.0f;
    R_Fog_EvalHeightFog(v0, f_horiz, 300.0f, &hf_degen, false, hf_rgb, &f_degen);
    CHECK(isfinite(f_degen) && isfinite(hf_rgb[0]));
    R_Fog_EvalHeightFog(v0, v0, 0.0f, &hf_simple, false, hf_rgb, &f_zero);
    CHECK_NEAR(f_zero, 0.0f, 1e-6);

    /* 4. Volumetric fog entity parsing: gameplay trigger_fog without bounds is
     *    skipped; explicit fog_density "0" is skipped; 0..255 RGB auto-scales. */
    R_Volumetrics_Init();
    cvar_t *cv_vol = Cvar_FindVar("r_volumetrics");
    cvar_t *cv_rep = Cvar_FindVar("r_volumetric_fog_replace");
    CHECK(cv_vol != NULL && cv_rep != NULL);

    const char *ent_str =
        "{\n\"classname\" \"worldspawn\"\n}\n"
        "{\n\"classname\" \"trigger_fog\"\n\"origin\" \"0 0 0\"\n\"fog_density\" \"0.02\"\n}\n"
        "{\n\"classname\" \"fog_volume\"\n\"origin\" \"0 0 0\"\n\"extents\" \"64 64 64\"\n\"fog_density\" \"0\"\n}\n"
        "{\n\"classname\" \"fog_volume\"\n\"origin\" \"10 20 30\"\n\"extents\" \"128 128 64\"\n\"fog_density\" \"0.004\"\n\"fog_color\" \"255 128 0\"\n}\n";
    r_vol_local_volume_t parsed_vols[4];
    uint32_t parsed_count = R_Volumetrics_ParseEntities(ent_str, parsed_vols, 4);
    CHECK(parsed_count == 1u);
    CHECK_NEAR(parsed_vols[0].color[0], 1.0f, 1e-4);
    CHECK_NEAR(parsed_vols[0].color[1], 128.0f / 255.0f, 2e-3);
    CHECK_NEAR(parsed_vols[0].color[2], 0.0f, 1e-4);

    /* Build frame UBOs for Layered (replace=0) vs Volumetric Replacement (replace=1)
     * and verify calibrated extinction, height-graded end color, linear conversion,
     * and gl_fog/vk_fog 0 suppression. */
    refdef_t fd;
    memset(&fd, 0, sizeof(fd));
    VectorSet(fd.vieworg, 0.0f, 0.0f, 64.0f);
    fd.fov_x = 90.0f; fd.fov_y = 60.0f;
    fd.fog.density = 0.032f; /* sigma_t = 0.032 / 64 = 0.0005 */
    VectorSet(fd.fog.color, 0.8f, 0.4f, 0.2f);
    fd.fog.sky_factor = 0.75f;
    fd.heightfog.density = 0.002f;
    fd.heightfog.falloff = 0.02f;
    VectorSet(fd.heightfog.start.color, 0.0f, 0.8f, 1.0f);
    fd.heightfog.start.dist = 500.0f;
    VectorSet(fd.heightfog.end.color, 0.4f, 0.1f, 0.0f);
    fd.heightfog.end.dist = -200.0f;

    Cvar_SetByVar(cv_vol, "2", FROM_CONSOLE);
    Cvar_SetByVar(cv_rep, "0", FROM_CONSOLE);
    R_Volumetrics_SetFrameContext(false, true);
    r_volumetric_ubo_t ubo_layered;
    CHECK(R_Volumetrics_BuildFrameUniforms(&fd, NULL, NULL, 1280, 720, 4.0f, 4096.0f, 1.0f, true, &ubo_layered));
    CHECK_NEAR(ubo_layered.map_fog_params[0], 0.0f, 1e-6);

    /* Replacement mode (replace=1): exact global sigma = d/64, exact heightfog
     * start/end/density/falloff, sky_factor preserved, linear conversion honored. */
    Cvar_SetByVar(cv_rep, "1", FROM_CONSOLE);
    R_Volumetrics_SetFrameContext(true, true);
    r_volumetric_ubo_t ubo_rep;
    CHECK(R_Volumetrics_BuildFrameUniforms(&fd, NULL, NULL, 1280, 720, 4.0f, 4096.0f, 1.0f, true, &ubo_rep));
    CHECK_NEAR(ubo_rep.map_fog_params[0], 1.0f, 1e-6);
    CHECK_NEAR(ubo_rep.map_fog_params[1], 0.032f / 64.0f, 1e-6);
    CHECK_NEAR(ubo_rep.map_fog_params[2], 0.75f, 1e-6);
    CHECK_NEAR(ubo_rep.media_global[3], 0.032f / 64.0f, 1e-6);
    CHECK_NEAR(ubo_rep.media_height[3], 0.002f, 1e-6);
    CHECK_NEAR(ubo_rep.media_height2[0], 500.0f, 1e-5);
    CHECK_NEAR(ubo_rep.media_height2[1], 0.02f, 1e-6);
    CHECK_NEAR(ubo_rep.media_height_end[3], -200.0f, 1e-5);
    /* Linearized global color must be strictly darker than sRGB 0.8;
     * heightfog endpoints remain in authored sRGB with map_fog_params[3]=2.0
     * so shaders mix the height gradient in sRGB before IEC linearizing. */
    CHECK_NEAR(ubo_rep.media_global[0], R_Fog_SrgbToLinear(0.8f), 1e-4);
    CHECK_NEAR(ubo_rep.media_height[1], 0.8f, 1e-4);
    CHECK_NEAR(ubo_rep.media_height_end[0], 0.4f, 1e-4);
    CHECK_NEAR(ubo_rep.map_fog_params[3], 2.0f, 1e-5);
    /* Verify post-gradient sRGB->linear CPU mirror on mgu5trial */
    vec3_t hf_rgb_lin = { 0 };
    float hf_fac_lin = 0.0f;
    R_Fog_EvalHeightFog(view_mgu5, frag_mgu5, 512.0f, &hf_mgu5, true, hf_rgb_lin, &hf_fac_lin);
    CHECK_NEAR(hf_rgb_lin[0], R_Fog_SrgbToLinear(hf_mgu5_rgb[0]), 2e-3);
    CHECK_NEAR(hf_rgb_lin[1], R_Fog_SrgbToLinear(hf_mgu5_rgb[1]), 2e-3);
    CHECK_NEAR(hf_rgb_lin[2], R_Fog_SrgbToLinear(hf_mgu5_rgb[2]), 2e-3);

    /* Heightfog-only map (global density = 0) must NOT inject spurious base_density! */
    fd.fog.density = 0.0f;
    CHECK(R_Volumetrics_BuildFrameUniforms(&fd, NULL, NULL, 1280, 720, 4.0f, 4096.0f, 1.0f, true, &ubo_rep));
    CHECK_NEAR(ubo_rep.map_fog_params[0], 1.0f, 1e-6);
    CHECK_NEAR(ubo_rep.media_global[3], 0.0f, 1e-6);
    CHECK_NEAR(ubo_rep.media_height[3], 0.002f, 1e-6);

    /* gl_fog 0 / vk_fog 0 suppresses map fog replacement cleanly. */
    R_Volumetrics_SetFrameContext(false, false);
    CHECK(R_Volumetrics_BuildFrameUniforms(&fd, NULL, NULL, 1280, 720, 4.0f, 4096.0f, 1.0f, true, &ubo_rep));
    CHECK_NEAR(ubo_rep.map_fog_params[0], 0.0f, 1e-6);
    CHECK_NEAR(ubo_rep.media_height[3], 0.0f, 1e-6);

    /* Clean restore to default 0. */
    Cvar_SetByVar(cv_rep, "0", FROM_CONSOLE);
    Cvar_SetByVar(cv_vol, "0", FROM_CONSOLE);
    R_Volumetrics_SetFrameContext(false, true);
    R_Volumetrics_Shutdown();
    return 0;
}

static int test_rend10_pbr_materials_tangents_and_ibl(void)
{
    /* 1. BRDF math: GGX NDF, Height-Correlated Smith-GGX, Schlick Fresnel, IOR->F0 */
    CHECK_NEAR(R_PBR_IorToF0(1.5f), 0.04f, 1e-5);
    CHECK_NEAR(R_PBR_IorToF0(1.0f), 0.0f, 1e-5);
    CHECK(R_PBR_GGX_NDF(1.0f, 0.25f) > R_PBR_GGX_NDF(0.5f, 0.25f));
    CHECK(R_PBR_GGX_NDF(1.0f, 0.1f) > R_PBR_GGX_NDF(1.0f, 0.5f));
    CHECK(R_PBR_SmithGGX_Vis(0.8f, 0.8f, 0.5f) > 0.0f);
    {
        const vec3_t f0 = { 0.04f, 0.04f, 0.04f };
        vec3_t f_grazing = { 0 }, f_normal = { 0 };
        R_PBR_SchlickFresnel(0.0f, f0, f_grazing);
        R_PBR_SchlickFresnel(1.0f, f0, f_normal);
        CHECK(f_grazing[0] > 0.999f);
        CHECK_NEAR(f_normal[0], 0.04f, 1e-5);
    }

    /* 2. White-furnace multi-scattering energy conservation (< 1% energy loss) */
    {
        float *lut = (float *)malloc(64u * 64u * 4u * sizeof(float));
        CHECK(lut != NULL);
        R_IBL_GenerateBrdfLut(64, lut);
        const float rough_grid[] = { 0.08f, 0.25f, 0.50f, 0.80f, 1.00f };
        for (size_t ri = 0; ri < q_countof(rough_grid); ++ri) {
            const float r = rough_grid[ri];
            float scale = 0.0f, bias = 0.0f, ess = 0.0f;
            R_IBL_SampleBrdfLutCpu(lut, 64, 0.7f, r, &scale, &bias, &ess);
            CHECK(ess > 0.35f && ess <= 1.01f);
            /* Pure white conductor (F0=1): single-scatter + Fdez-Aguera multi-scatter = 1.0 */
            const vec3_t f0_white = { 1.0f, 1.0f, 1.0f };
            vec3_t comp = { 0 };
            R_PBR_MultiScatterComp(f0_white, ess, comp);
            float furnace_metal = ess * comp[0];
            CHECK(furnace_metal >= 0.99f && furnace_metal <= 1.01f);

            /* Direct BRDF evaluation stays finite & positive */
            const vec3_t N = { 0.0f, 0.0f, 1.0f };
            const vec3_t V = { 0.0f, 0.5f, 0.8660254f };
            const vec3_t L = { 0.0f, -0.5f, 0.8660254f };
            const vec3_t alb = { 0.8f, 0.8f, 0.8f };
            vec3_t brdf = { 0 };
            R_PBR_EvalDirectBRDF(N, V, L, alb, r, 1.0f, 1.5f, ess, brdf);
            CHECK(brdf[0] > 0.0f && isfinite(brdf[0]));
        }
        free(lut);
    }

    /* 3. Toksvig specular AA, multi-bounce AO, specular AO, horizon occlusion, irradiance continuity */
    CHECK(R_PBR_ToksvigRoughness(0.2f, 0.75f) > 0.2f);
    CHECK_NEAR(R_PBR_ToksvigRoughness(0.2f, 1.0f), 0.2f, 1e-5);
    vec3_t red_alb = { 0.85f, 0.10f, 0.10f };
    vec3_t mb_ao = { 0 };
    R_PBR_MultiBounceAO(0.5f, red_alb, mb_ao);
    CHECK(mb_ao[0] > 0.5f && mb_ao[0] > mb_ao[1]); /* red bounce preserved */
    CHECK(R_PBR_SpecularAO(0.8f, 0.4f, 0.2f) <= 1.0f);
    CHECK(R_PBR_SpecularAO(0.8f, 1.0f, 0.5f) > 0.99f);
    const vec3_t ng_up = { 0.0f, 0.0f, 1.0f };
    const vec3_t r_up  = { 0.0f, 0.0f, 1.0f };
    const vec3_t r_dn  = { 0.0f, 0.0f, -1.0f };
    CHECK_NEAR(R_PBR_HorizonOcclusion(r_up, ng_up), 1.0f, 1e-5);
    CHECK_NEAR(R_PBR_HorizonOcclusion(r_dn, ng_up), 0.0f, 1e-5);

    /* Legacy <-> PBR irradiance continuity: pi * sRGBToLinear */
    const float irr = R_PBR_LegacyLightToLinearIrradiance(0.5f);
    CHECK(irr > 0.65f && irr < 0.70f); /* pi * 0.214 ~= 0.672 */

    /* 4. .mat JSON and KV parser */
    {
        r_mat_override_t ovr;
        const char *json_mat =
            "{\n"
            "  \"roughness\": 0.25,\n"
            "  \"metallic\": 0.9,\n"
            "  \"normal_scale\": 1.4,\n"
            "  \"parallax_scale\": 0.04,\n"
            "  \"ior\": 1.6,\n"
            "  \"dx_normal_y\": true,\n"
            "  \"normal\": \"textures/e1u1/wall_n.png\",\n"
            "  \"orm\": \"textures/e1u1/wall_orm.png\"\n"
            "}\n";
        CHECK(R_Material_ParseMatBuffer(json_mat, &ovr));
        CHECK(ovr.has_roughness && fabsf(ovr.roughness - 0.25f) < 1e-4f);
        CHECK(ovr.has_metallic  && fabsf(ovr.metallic  - 0.90f) < 1e-4f);
        CHECK(ovr.has_normal_scale && fabsf(ovr.normal_scale - 1.4f) < 1e-4f);
        CHECK(ovr.has_parallax_scale && fabsf(ovr.parallax_scale - 0.04f) < 1e-4f);
        CHECK(ovr.has_ior && fabsf(ovr.ior - 1.6f) < 1e-4f);
        CHECK(ovr.dx_normal_y);
        CHECK(strcmp(ovr.normal_path, "textures/e1u1/wall_n.png") == 0);
        CHECK(strcmp(ovr.orm_path, "textures/e1u1/wall_orm.png") == 0);

        const char *kv_mat =
            "// comment\n"
            "roughness 0.42\n"
            "metallic 0.15\n"
            "two_sided 1\n"
            "height textures/e1u1/wall_h.png\n";
        CHECK(R_Material_ParseMatBuffer(kv_mat, &ovr));
        CHECK(ovr.has_roughness && fabsf(ovr.roughness - 0.42f) < 1e-4f);
        CHECK(ovr.has_metallic  && fabsf(ovr.metallic  - 0.15f) < 1e-4f);
        CHECK(ovr.two_sided);
        CHECK(strcmp(ovr.height_path, "textures/e1u1/wall_h.png") == 0);
    }

    /* 5. ORM packing (RMO swizzle, MRAO swizzle, separate maps, legacy spec+gloss) */
    {
        /* RMO input: R=rough(100), G=metal(200), B=ao(180) -> ORM output: R=180, G=100, B=200 */
        const byte rmo_px[4] = { 100, 200, 180, 255 };
        int ow = 0, oh = 0;
        byte *packed = NULL;
        CHECK(R_Material_PackOrmRgba(rmo_px, 1, 1, R_ORM_LAYOUT_RMO,
                                     NULL, 0, 0, NULL, 0, 0, NULL, 0, 0,
                                     NULL, 0, 0, NULL, 0, 0,
                                     &ow, &oh, &packed));
        CHECK(ow == 1 && oh == 1 && packed != NULL);
        CHECK(packed[0] == 180 && packed[1] == 100 && packed[2] == 200);
        free(packed);

        /* Legacy spec (metallic bright 240) + gloss (204 -> rough ~= 51) */
        const byte spec_px[4]  = { 240, 240, 240, 255 };
        const byte gloss_px[4] = { 204, 204, 204, 255 };
        packed = NULL;
        CHECK(R_Material_PackOrmRgba(NULL, 0, 0, R_ORM_LAYOUT_NONE,
                                     NULL, 0, 0, NULL, 0, 0, NULL, 0, 0,
                                     spec_px, 1, 1, gloss_px, 1, 1,
                                     &ow, &oh, &packed));
        CHECK(ow == 1 && oh == 1 && packed != NULL);
        CHECK(packed[0] == 255);
        CHECK(packed[1] < 80);   /* low roughness from high gloss */
        CHECK(packed[2] > 180);  /* high metallic from high spec */
        free(packed);
    }

    /* 6. Normal + Height packing (Sobel height-to-normal + DX Y-flip) */
    {
        byte bump[4 * 4 * 4];
        for (int y = 0; y < 4; ++y) {
            for (int x = 0; x < 4; ++x) {
                byte v = (byte)(x * 64);
                size_t o = ((size_t)y * 4u + (size_t)x) * 4u;
                bump[o + 0] = v; bump[o + 1] = v; bump[o + 2] = v; bump[o + 3] = 255;
            }
        }
        int nw = 0, nh = 0;
        byte *norm_out = NULL;
        bool has_h = false;
        CHECK(R_Material_BuildNormalHeightRgba(bump, 4, 4, true, false,
                                               NULL, 0, 0, &nw, &nh, &norm_out, &has_h));
        CHECK(nw == 4 && nh == 4 && norm_out != NULL && has_h);
        CHECK(norm_out[2] > 128); /* +Z normal */
        free(norm_out);

        /* DirectX Y-flip: (128, 255, 128) -> green channel inverted to ~0 */
        const byte dx_n[4] = { 128, 255, 128, 255 };
        norm_out = NULL;
        CHECK(R_Material_BuildNormalHeightRgba(dx_n, 1, 1, false, true,
                                               NULL, 0, 0, &nw, &nh, &norm_out, &has_h));
        CHECK(norm_out != NULL && norm_out[1] < 10);
        free(norm_out);
    }

    /* 7. Bounded heuristic stock classification & synthesis */
    {
        float br = 0.0f, bm = 0.0f, bn = 0.0f;
        CHECK(R_Material_ClassifyHeuristic("textures/e1u1/metal_plate1", 0, 0, &br, &bm, &bn) == R_MAT_CLASS_METAL);
        CHECK(bm > 0.5f);
        CHECK(R_Material_ClassifyHeuristic("textures/e1u1/rock_wall", 0, 0, &br, &bm, &bn) == R_MAT_CLASS_CONCRETE);
        CHECK(R_Material_ClassifyHeuristic("textures/e1u1/crate_wood", 0, 0, &br, &bm, &bn) == R_MAT_CLASS_WOOD);
        CHECK(R_Material_ClassifyHeuristic("textures/e1u1/pool", SURF_WARP, 0, &br, &bm, &bn) == R_MAT_CLASS_LIQUID);
        CHECK(R_Material_ClassifyHeuristic("textures/e1u1/window", SURF_TRANS33, 0, &br, &bm, &bn) == R_MAT_CLASS_GLASS);

        byte src[16 * 16 * 4];
        for (int y = 0; y < 16; ++y) {
            for (int x = 0; x < 16; ++x) {
                byte v = (byte)(((x ^ y) & 1) ? 200 : 120);
                size_t o = ((size_t)y * 16u + (size_t)x) * 4u;
                src[o + 0] = v; src[o + 1] = v; src[o + 2] = v; src[o + 3] = 255;
            }
        }
        int dw = 0, dh = 0;
        byte *snorm = NULL, *sorm = NULL;
        r_mat_heuristic_class_t cls = R_MAT_CLASS_DEFAULT;
        CHECK(R_Material_SynthesizeHeuristicRgba("textures/e1u1/steel_floor", 0, 0,
                                                 src, 16, 16, 64,
                                                 &dw, &dh, &snorm, &sorm, &cls));
        CHECK(cls == R_MAT_CLASS_METAL && dw == 16 && dh == 16 && snorm && sorm);
        CHECK(sorm[2] > 140); /* metal class has strong metallic channel */
        free(snorm);
        free(sorm);
    }

    /* 8. BSP & MikkTSpace tangent frame generation + SNORM10_10_10_2 round-trip */
    {
        const vec3_t n = { 0.0f, 0.0f, 1.0f };
        const vec3_t s_axis = { 1.0f, 0.0f, 0.0f };
        const vec3_t t_axis = { 0.0f, 1.0f, 0.0f };
        vec4_t bsp_tan = { 0 };
        R_Tangent_ComputeBspVertex(n, s_axis, t_axis, bsp_tan);
        CHECK_NEAR(bsp_tan[0], 1.0f, 1e-5);
        CHECK_NEAR(bsp_tan[1], 0.0f, 1e-5);
        CHECK_NEAR(bsp_tan[2], 0.0f, 1e-5);
        CHECK_NEAR(bsp_tan[3], 1.0f, 1e-5);

        uint32_t packed = R_Tangent_PackSnorm10_10_10_2(bsp_tan);
        vec4_t unpacked = { 0 };
        R_Tangent_UnpackSnorm10_10_10_2(packed, unpacked);
        CHECK_NEAR(unpacked[0], 1.0f, 0.01f);
        CHECK_NEAR(unpacked[1], 0.0f, 0.01f);
        CHECK_NEAR(unpacked[2], 0.0f, 0.01f);
        CHECK_NEAR(unpacked[3], 1.0f, 1e-5);

        const float pos[12]  = { 0,0,0, 10,0,0, 10,10,0, 0,10,0 };
        const float norm[12] = { 0,0,1,  0,0,1,   0,0,1,  0,0,1 };
        const float uv[8]    = { 0,0, 1,0, 1,1, 0,1 };
        const uint32_t idx[6] = { 0, 1, 2, 0, 2, 3 };
        vec4_t out_t[4];
        memset(out_t, 0, sizeof(out_t));
        R_Tangent_ComputeMesh(pos, 3, norm, 3, uv, 2, 4, idx, 6, out_t);
        for (int v = 0; v < 4; ++v) {
            float tx = out_t[v][0], ty = out_t[v][1], tz = out_t[v][2], tw = out_t[v][3];
            float len = sqrtf(tx * tx + ty * ty + tz * tz);
            CHECK_NEAR(len, 1.0f, 1e-4);
            CHECK_NEAR(tz, 0.0f, 1e-4);
            CHECK(fabsf(tw) > 0.99f);
        }
    }

    /* 9. Split-sum BRDF LUT, skybox GGX IBL prefilter, & box-parallax probes */
    {
        float *lut = (float *)malloc(32u * 32u * 4u * sizeof(float));
        CHECK(lut != NULL);
        R_IBL_GenerateBrdfLut(32, lut);
        for (int i = 0; i < 32 * 32; ++i) {
            float s = lut[i * 4 + 0];
            float b = lut[i * 4 + 1];
            CHECK(s >= 0.0f && s <= 1.01f);
            CHECK(b >= 0.0f && b <= 1.01f);
            CHECK((s + b) > 0.0f && (s + b) <= 1.02f);
        }
        free(lut);

        size_t env_floats = R_IBL_CalcEnvMipFloats(32, 16, 4);
        float *env = (float *)malloc(env_floats * sizeof(float));
        vec3_t sh[9];
        CHECK(env != NULL);
        R_IBL_GenerateEnvFromSkybox(NULL, NULL, NULL, 32, 16, 4, env, sh);
        CHECK(env[0] > 0.0f && env[1] > 0.0f && env[2] > 0.0f);
        CHECK(sh[0][0] > 0.0f);
        free(env);

        r_pbr_probe_gpu_t probe;
        memset(&probe, 0, sizeof(probe));
        Vector4Set(probe.mins_weight, -128.0f, -128.0f, -64.0f, 1.0f);
        Vector4Set(probe.maxs_pad,     128.0f,  128.0f,  64.0f, 32.0f);
        Vector4Set(probe.center_radius,  0.0f,    0.0f,   0.0f, 160.0f);
        for (int f = 0; f < 6; ++f) {
            Vector4Set(probe.faces[f], 0.3f + 0.05f * (float)f, 0.4f, 0.5f, 1.0f);
        }
        const vec3_t ppos = { 64.0f, 0.0f, 0.0f };
        const vec3_t rdir = { 0.0f, 1.0f, 0.0f };
        vec3_t corr = { 0 };
        R_Probes_BoxParallaxDir(ppos, rdir, probe.mins_weight, probe.maxs_pad, probe.center_radius, corr);
        CHECK_NEAR(VectorLength(corr), 1.0f, 1e-4);
        CHECK(corr[0] > 0.2f && corr[1] > 0.5f); /* pulled toward +X/+Y corner */

        r_pbr_probe_set_t pset;
        memset(&pset, 0, sizeof(pset));
        pset.count = 1;
        pset.probes[0] = probe;
        vec3_t pcol = { 0 };
        float pw = 0.0f;
        R_Probes_EvalCpu(&pset, ppos, rdir, pcol, &pw);
        CHECK(pw > 0.2f && pcol[0] > 0.2f && pcol[2] > 0.4f);

        char json[256];
        R_Material_Init();
        R_Material_FormatTelemetryJson(json, sizeof(json));
        CHECK(strstr(json, "\"mode\":") != NULL && strstr(json, "\"vram_bytes\":") != NULL);
        R_Material_Shutdown();
    }

    return 0;
}

static int test_rend14_ssr_and_contact_shadows(void)
{
    /* 1. Octahedral unit-normal pack/unpack round-trip across cardinal & diagonal directions */
    static const vec3_t dirs[] = {
        { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 },
        { 0.57735f, 0.57735f, 0.57735f }, { -0.57735f, 0.57735f, -0.57735f },
        { 0.2f, -0.7f, 0.685565f }, { -0.8f, -0.5f, -0.331662f }
    };
    for (size_t i = 0; i < q_countof(dirs); ++i) {
        vec3_t n, dec;
        VectorCopy(dirs[i], n);
        VectorNormalize(n);
        float ox = 0.0f, oy = 0.0f;
        R_SSR_EncodeOctNormal(n, &ox, &oy);
        CHECK(ox >= -1.001f && ox <= 1.001f && oy >= -1.001f && oy <= 1.001f);
        R_SSR_DecodeOctNormal(ox, oy, dec);
        CHECK(DotProduct(n, dec) > 0.9995f);
    }

    /* 2. Tier downgrade forces SSR off on Tier 0/1 (fallback to REND-10 probes) */
    CHECK(R_SSR_ResolveEffectiveMode(2, R_TIER_LEGACY) == 0);
    CHECK(R_SSR_ResolveEffectiveMode(2, R_TIER_BASELINE) == 0);
    CHECK(R_SSR_ResolveEffectiveMode(R_SSR_MODE_RT, R_TIER_BASELINE) == 0);
    CHECK(R_SSR_ResolveEffectiveMode(1, R_TIER_MODERN) == 1);
    CHECK(R_SSR_ResolveEffectiveMode(2, R_TIER_GPU_DRIVEN) == 2);
    CHECK(R_SSR_ResolveEffectiveMode(R_SSR_MODE_RT, R_TIER_MODERN) == R_SSR_MODE_RT);
    CHECK(R_SSR_ResolveEffectiveMode(R_SSR_MODE_RT, R_TIER_GPU_DRIVEN) == R_SSR_MODE_RT);
    CHECK(R_SSR_ResolveEffectiveMode(99, R_TIER_GPU_DRIVEN) == R_SSR_MODE_RT);
    CHECK(R_SSR_ResolveEffectiveMode(0, R_TIER_GPU_DRIVEN) == 0);

    /* 3. Confidence falloff: rough / off-edge / camera-facing -> 0; glossy forward center -> high */
    float c_good = R_SSR_EvalHitConfidence(0.5f, 0.5f, 0.1f, 0.65f, -0.5f, 0.25f);
    float c_back = R_SSR_EvalHitConfidence(0.5f, 0.5f, 0.1f, 0.65f, 0.85f, 0.25f);
    float c_rough = R_SSR_EvalHitConfidence(0.5f, 0.5f, 0.70f, 0.65f, -0.5f, 0.25f);
    float c_edge = R_SSR_EvalHitConfidence(0.0f, 0.5f, 0.1f, 0.65f, -0.5f, 0.25f);
    CHECK(c_good > 0.8f && c_good <= 1.0f);
    CHECK(c_back == 0.0f);
    CHECK(c_rough == 0.0f);
    CHECK(c_edge == 0.0f);

    /* 4. Contact shadow gate: viewmodel depth <= 0.305 & indoor unlit mask excluded */
    CHECK(R_SSR_EvalContactShadowGate(0.25f, 0.8f, 1.0f, 24.0f, 64.0f) == 0.0f);
    CHECK(R_SSR_EvalContactShadowGate(0.305f, 0.8f, 1.0f, 24.0f, 64.0f) == 0.0f);
    CHECK(R_SSR_EvalContactShadowGate(0.85f, 0.8f, 0.0f, 24.0f, 64.0f) == 0.0f);
    CHECK(R_SSR_EvalContactShadowGate(0.85f, -0.2f, 1.0f, 24.0f, 64.0f) == 0.0f);
    CHECK(R_SSR_EvalContactShadowGate(0.85f, 0.8f, 1.0f, 24.0f, 64.0f) > 0.5f);

    /* 5. Telemetry JSON formatting */
    r_ssr_stats_t st = { .ssr_mode = 2, .contact_shadows = true, .target_width = 640, .target_height = 360, .vram_bytes = 1843200ULL };
    R_SSR_SetRuntimeStats(&st);
    char js[192];
    CHECK(R_SSR_FormatTelemetryJson(js, sizeof(js)) > 10u);
    CHECK(strstr(js, "\"mode\":2") != NULL);
    CHECK(strstr(js, "\"contact_shadows\":1") != NULL);
    r_ssr_stats_t zero = { 0 };
    R_SSR_SetRuntimeStats(&zero);
    return 0;
}

static int test_rend15_cookies_ies_coronas_and_gi(void)
{
    /* 1. 360-deg octahedral gobo UV round-trip */
    static const vec3_t dirs[] = {
        { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 },
        { 0.5f, -0.5f, 0.7071f }, { -0.6f, 0.3f, -0.7416f }
    };
    for (size_t i = 0; i < q_countof(dirs); ++i) {
        vec3_t d, out;
        VectorCopy(dirs[i], d);
        VectorNormalize(d);
        float u = 0.0f, v = 0.0f;
        R_LightCookies_DirToOctUV(d, &u, &v);
        CHECK(u >= 0.0f && u <= 1.0f && v >= 0.0f && v <= 1.0f);
        R_LightCookies_OctUVToDir(u, v, out);
        CHECK(DotProduct(d, out) > 0.999f);
    }

    /* 2. Clean-room IESNA LM-63 parser: valid profile + malformed rejection */
    const char *valid_ies =
        "IESNA:LM-63-2002\n"
        "[TEST] Synthetic Sconce\n"
        "TILT=NONE\n"
        "1 1000 1.0 5 1 1 2 0.1 0.1 0.1\n"
        "1.0 1.0 50.0\n"
        "0 30 60 90 180\n"
        "0\n"
        "1000 800 400 50 0\n";
    r_ies_profile_t ies;
    CHECK(R_LightCookies_ParseIESBuffer(valid_ies, &ies));
    CHECK(ies.valid && ies.num_vertical_angles == 5 && ies.max_candela >= 999.0f);
    CHECK(R_LightCookies_EvalIESAngle(&ies, 0.0f) > 0.95f);
    CHECK(R_LightCookies_EvalIESAngle(&ies, 45.0f) > 0.45f && R_LightCookies_EvalIESAngle(&ies, 45.0f) < 0.75f);
    CHECK(R_LightCookies_EvalIESAngle(&ies, 180.0f) < 0.01f);

    /* Malformed IES inputs rejected cleanly */
    CHECK(!R_LightCookies_ParseIESBuffer(NULL, &ies));
    CHECK(!R_LightCookies_ParseIESBuffer("", &ies));
    CHECK(!R_LightCookies_ParseIESBuffer("TILT=NONE\n1 1000 1.0 0 1\n", &ies));
    CHECK(!R_LightCookies_ParseIESBuffer("not an ies file at all", &ies));

    /* 3. Procedural cookie atlas strictly <= 4 MiB VRAM */
    R_LightCookies_Init();
    int dim = 0, layers = 0;
    uint32_t gen = 0;
    const byte *atlas = R_LightCookies_GetAtlasRgba(&dim, &layers, &gen);
    CHECK(atlas != NULL && dim == R_LIGHT_COOKIE_DIM && layers >= R_COOKIE_BUILTIN_COUNT);
    CHECK((uint64_t)dim * (uint64_t)dim * (uint64_t)layers * 4ULL <= 4ULL * 1024ULL * 1024ULL);

    /* 4. Bit-exact shadow_pages1.w packing round-trip */
    float packed_f = R_LightCookies_PackPages1W(true, 7, 90.0f);
    int packed = (int)floorf(packed_f + 0.5f);
    CHECK((packed & 1) == 1);
    CHECK(((packed >> 1) & 31) == 7);
    CHECK(((packed >> 6) & 63) == 16);

    /* 5. Corona collector filters dim/behind-camera lights & respects max_coronas */
    refdef_t fd;
    memset(&fd, 0, sizeof(fd));
    VectorSet(fd.vieworg, 0, 0, 0);
    VectorSet(fd.viewangles, 0, 0, 0); /* looking along +X */
    r_map_light_t mls[3];
    memset(mls, 0, sizeof(mls));
    VectorSet(mls[0].origin, 200, 0, 32);
    VectorSet(mls[0].color, 1.0f, 0.9f, 0.7f);
    mls[0].radius = 256.0f;
    mls[0].intensity = 1.8f;
    VectorSet(mls[1].origin, 10, 0, 0); /* too close / dim */
    VectorSet(mls[1].color, 0.01f, 0.01f, 0.01f);
    mls[1].radius = 10.0f;
    mls[1].intensity = 0.01f;
    VectorSet(mls[2].origin, -200, 0, 32); /* strictly behind camera */
    VectorSet(mls[2].color, 1.0f, 0.9f, 0.7f);
    mls[2].radius = 256.0f;
    mls[2].intensity = 1.8f;
    r_corona_draw_t cor[8];
    uint32_t ncor = R_Coronas_Collect(&fd, mls, 3u, cor, 8u);
    CHECK(ncor == 1u);
    CHECK(fabsf(cor[0].origin[0] - 200.0f) < 0.01f && cor[0].radius > 0.0f && cor[0].intensity > 0.0f);
    R_LightCookies_Shutdown();
    return 0;
}

static int test_rend16_extended_pbr_sss_clearcoat_wetness(void)
{
    /* 1. .mat parser handles subsurface_strength, subsurface_color, clearcoat_*, wetness_scale */
    const char *mat_src =
        "roughness = 0.25\n"
        "metallic = 0.1\n"
        "subsurface_strength = 0.65\n"
        "subsurface_color = 0.9 0.25 0.15\n"
        "clearcoat_strength = 0.8\n"
        "clearcoat_roughness = 0.08\n"
        "wetness_scale = 1.5\n";
    r_mat_override_t ovr;
    CHECK(R_Material_ParseMatBuffer(mat_src, &ovr));
    CHECK(ovr.has_subsurface_strength && fabsf(ovr.subsurface_strength - 0.65f) < 1e-4f);
    CHECK(ovr.has_subsurface_color && fabsf(ovr.subsurface_color[0] - 0.9f) < 1e-4f);
    CHECK(ovr.has_clearcoat_strength && fabsf(ovr.clearcoat_strength - 0.8f) < 1e-4f);
    CHECK(ovr.has_clearcoat_roughness && fabsf(ovr.clearcoat_roughness - 0.08f) < 1e-4f);
    CHECK(ovr.has_wetness_scale && fabsf(ovr.wetness_scale - 1.5f) < 1e-4f);

    /* 2. Dynamic outdoor weather wetness strictly 0 on roofed interiors (lm.a == 0) */
    CHECK(R_PBR_ComputeWetnessMask(0.0f, 1.0f, 1.0f) == 0.0f);
    CHECK(R_PBR_ComputeWetnessMask(0.01f, 1.0f, 2.0f) == 0.0f);
    CHECK(R_PBR_ComputeWetnessMask(1.0f, 0.0f, 1.0f) == 0.0f);
    CHECK(R_PBR_ComputeWetnessMask(1.0f, 1.0f, 0.0f) == 0.0f);
    CHECK(R_PBR_ComputeWetnessMask(1.0f, 1.0f, 1.0f) > 0.95f);

    /* 3. Energy-conserving clearcoat & SSS extended BRDF: finite, non-negative, white-furnace bounded */
    vec3_t N = { 0, 0, 1 };
    vec3_t V = { 0, 0.5f, 0.866025f };
    vec3_t L = { 0, -0.5f, 0.866025f };
    vec3_t albedo = { 0.8f, 0.8f, 0.8f };
    vec3_t sss_col = { 0.9f, 0.25f, 0.15f };
    vec3_t brdf_base, brdf_cc, brdf_sss;
    R_PBR_EvalExtendedBRDF(N, V, L, albedo, 0.35f, 0.0f, 1.5f, 0.92f,
                           0.0f, sss_col, 0.0f, 0.12f, 0.95f, brdf_base);
    R_PBR_EvalExtendedBRDF(N, V, L, albedo, 0.35f, 0.0f, 1.5f, 0.92f,
                           0.0f, sss_col, 0.85f, 0.12f, 0.95f, brdf_cc);
    R_PBR_EvalExtendedBRDF(N, V, L, albedo, 0.35f, 0.0f, 1.5f, 0.92f,
                           0.6f, sss_col, 0.0f, 0.12f, 0.95f, brdf_sss);
    for (int c = 0; c < 3; ++c) {
        CHECK(isfinite(brdf_base[c]) && brdf_base[c] >= 0.0f);
        CHECK(isfinite(brdf_cc[c]) && brdf_cc[c] >= 0.0f);
        CHECK(isfinite(brdf_sss[c]) && brdf_sss[c] >= 0.0f);
    }
    /* Back-lit grazing angle SSS produces positive red-tinted transmission */
    vec3_t L_back = { 0, -0.95f, -0.31225f };
    vec3_t brdf_back;
    R_PBR_EvalExtendedBRDF(N, V, L_back, albedo, 0.5f, 0.0f, 1.5f, 0.9f,
                           0.75f, sss_col, 0.0f, 0.12f, 0.95f, brdf_back);
    CHECK(brdf_back[0] > brdf_back[2] && brdf_back[0] > 0.01f);

    /* Hemispherical furnace check with clearcoat active: < 1% energy gain over 1.0 */
    {
        double sum = 0.0;
        const int n_theta = 24, n_phi = 24;
        const vec3_t white = { 1.0f, 1.0f, 1.0f };
        const vec3_t V_up = { 0.0f, 0.0f, 1.0f };
        const float dtheta = (float)(M_PI * 0.5 / n_theta);
        const float dphi = (float)(2.0 * M_PI / n_phi);
        for (int it = 0; it < n_theta; ++it) {
            float th = (it + 0.5f) * dtheta;
            float st = sinf(th), ct = cosf(th);
            for (int ip = 0; ip < n_phi; ++ip) {
                float ph = (ip + 0.5f) * dphi;
                vec3_t Li = { st * cosf(ph), st * sinf(ph), ct };
                vec3_t f;
                R_PBR_EvalExtendedBRDF(N, V_up, Li, white, 0.45f, 0.0f, 1.5f, 0.92f,
                                       0.0f, sss_col, 0.9f, 0.15f, 0.95f, f);
                sum += (double)f[0] * (double)ct * (double)st * (double)dtheta * (double)dphi;
            }
        }
        CHECK(sum > 0.75 && sum <= 1.01);
    }
    return 0;
}

static int test_rend17_portals_mirrors_cameras_and_lru(void)
{
    /* 1. Strict 1-bounce recursion cap */
    CHECK(R_Portals_CanRecurse(0u));
    CHECK(!R_Portals_CanRecurse(1u));
    CHECK(!R_Portals_CanRecurse(2u));

    /* 2. Mirror vs Portal vs Security Camera subview transform composition */
    vec3_t cam_org = { 100.0f, 0.0f, 32.0f };
    vec3_t cam_ang = { 0.0f, 180.0f, 0.0f };
    r_portal_desc_t desc;
    r_portal_subview_t sv;

    /* Mirror at X = 0 facing +X */
    memset(&desc, 0, sizeof(desc));
    desc.active = true;
    desc.kind = R_PORTAL_KIND_MIRROR;
    VectorSet(desc.src_origin, 0, 0, 32);
    VectorSet(desc.src_normal, 1, 0, 0);
    desc.src_dist = 0.0f;
    CHECK(R_Portals_BuildSubview(&desc, cam_org, cam_ang, 90.0f, 60.0f, 1280, 720, 0.5f, 0u, &sv));
    CHECK(sv.flip_cull && sv.use_oblique_clip);
    CHECK(fabsf(sv.vieworg[0] + 100.0f) < 0.01f);
    CHECK(sv.target_width == 640u && sv.target_height == 360u);
    CHECK(!R_Portals_BuildSubview(&desc, cam_org, cam_ang, 90.0f, 60.0f, 1280, 720, 0.5f, 1u, &sv));

    /* Security camera ignores mirror culling & oblique clip */
    memset(&desc, 0, sizeof(desc));
    desc.active = true;
    desc.kind = R_PORTAL_KIND_CAMERA;
    VectorSet(desc.dst_origin, 512, -256, 128);
    VectorSet(desc.dst_angles, 15, 90, 0);
    desc.fov_x = 75.0f;
    desc.fov_y = 56.0f;
    CHECK(R_Portals_BuildSubview(&desc, cam_org, cam_ang, 90.0f, 60.0f, 1280, 720, 0.5f, 0u, &sv));
    CHECK(!sv.flip_cull && !sv.use_oblique_clip);
    CHECK(fabsf(sv.vieworg[0] - 512.0f) < 0.01f);

    /* Omitted camera fov_y derives perspective-correct vertical FOV via atan(tan(fov_x/2) * h/w) */
    desc.fov_x = 90.0f;
    desc.fov_y = 0.0f;
    CHECK(R_Portals_BuildSubview(&desc, cam_org, cam_ang, 90.0f, 60.0f, 1280, 720, 0.5f, 0u, &sv));
    CHECK(fabsf(sv.fov_y - 58.7155f) < 0.05f);

    /* 3. BSP entitystring camera target parsing */
    const char *entstr =
        "{\n\"classname\" \"target_camera\"\n\"targetname\" \"cam_sec1\"\n\"origin\" \"256 128 64\"\n\"angle\" \"90\"\n}\n";
    R_Portals_ClearMapTargets();
    R_Portals_ParseMapEntities(entstr);
    CHECK(R_Portals_GetMapCameraCount() == 1u);
    vec3_t co, ca;
    float cfov = 0.0f;
    CHECK(R_Portals_FindCameraTarget("cam_sec1", co, ca, &cfov));
    CHECK(fabsf(co[0] - 256.0f) < 0.01f && fabsf(ca[1] - 90.0f) < 0.01f);
    R_Portals_ClearMapTargets();

    /* 4. Bounded LRU subview pool reuse & eviction */
    r_portal_lru_pool_t pool;
    R_Portals_LruInit(&pool, 2u);
    bool reused = false;
    uint32_t s0 = R_Portals_LruAcquire(&pool, 10u, 320, 180, 1u, &reused);
    CHECK(!reused && s0 == 0u);
    uint32_t s1 = R_Portals_LruAcquire(&pool, 20u, 320, 180, 2u, &reused);
    CHECK(!reused && s1 == 1u);
    uint32_t s0_hit = R_Portals_LruAcquire(&pool, 10u, 320, 180, 3u, &reused);
    CHECK(reused && s0_hit == 0u);
    uint32_t s_evict = R_Portals_LruAcquire(&pool, 30u, 320, 180, 4u, &reused);
    CHECK(!reused && s_evict == 1u && pool.evictions == 1u);
    return 0;
}

static int test_rend18_bluenoise_vogel_smoke_and_lut(void)
{
    /* 1. Deterministic 64x64 Void-and-Cluster blue noise in [0, 1] */
    const float *bn1 = R_BlueNoise_GetTable64();
    const float *bn2 = R_BlueNoise_GetTable64();
    CHECK(bn1 != NULL && bn1 == bn2);
    double mean = 0.0;
    for (int i = 0; i < R_BLUE_NOISE_TEXELS; ++i) {
        CHECK(bn1[i] >= 0.0f && bn1[i] <= 1.0f);
        mean += bn1[i];
    }
    mean /= (double)R_BLUE_NOISE_TEXELS;
    CHECK(fabs(mean - 0.5) < 0.02);
    CHECK(R_BlueNoise_Sample(0, 0, 0) != R_BlueNoise_Sample(0, 0, 1));

    /* 2. Golden-angle Vogel disk taps stay strictly inside unit disk */
    for (int taps = 5; taps <= 9; ++taps) {
        for (int i = 0; i < taps; ++i) {
            float x = 0.0f, y = 0.0f;
            R_BlueNoise_VogelDiskSample(i, taps, 0.7f, &x, &y);
            float r2 = x * x + y * y;
            CHECK(r2 > 0.0f && r2 <= 1.0001f);
        }
    }

    /* 3. 3D-in-2D color-grading strip LUT validation & identity round-trip */
    int dim = 0;
    CHECK(R_ColorLut_ValidateDims(256, 16, &dim) && dim == 16);
    CHECK(R_ColorLut_ValidateDims(1024, 32, &dim) && dim == 32);
    CHECK(!R_ColorLut_ValidateDims(100, 16, &dim));
    CHECK(!R_ColorLut_ValidateDims(0, 0, &dim));

    r_color_lut_t lut = { 0 };
    CHECK(R_ColorLut_GenerateIdentity(16, &lut));
    vec3_t in_c = { 0.37f, 0.62f, 0.81f }, out_c;
    R_ColorLut_SampleTrilinear(&lut, in_c, out_c);
    for (int c = 0; c < 3; ++c) {
        CHECK(fabsf(in_c[c] - out_c[c]) < 0.02f);
    }
    R_ColorLut_Free(&lut);

    /* 4. Scotopic adaptation desaturates low-light RGB without NaN; bright untouched */
    vec3_t dark_in = { 0.05f, 0.01f, 0.005f }, dark_out, bright_in = { 2.0f, 0.5f, 0.2f }, bright_out;
    R_Rend18_ApplyScotopic(dark_in, 0.01f, 1.0f, 0.5f, dark_out);
    R_Rend18_ApplyScotopic(bright_in, 1.5f, 1.0f, 0.5f, bright_out);
    CHECK(dark_out[2] > dark_in[2]); /* blue-shifted rod vision */
    CHECK(fabsf(bright_out[0] - bright_in[0]) < 0.05f);

    /* 5. Reactive decal material modulation (blood glossy, scorch rough) */
    float r_b = 0.8f, m_b = 0.0f, cc_b = 0.0f;
    R_Rend18_ReactiveDecalMaterial(R_DECAL_BLOOD, 1.0f, &r_b, &m_b, &cc_b);
    CHECK(r_b < 0.35f && cc_b > 0.4f);
    float r_s = 0.2f, m_s = 0.9f, cc_s = 0.0f;
    R_Rend18_ReactiveDecalMaterial(R_DECAL_SCORCH, 1.0f, &r_s, &m_s, &cc_s);
    CHECK(r_s > 0.7f && m_s < 0.2f);
    return 0;
}

static int test_rend19_cas_and_taa_reprojection(void)
{
    /* 1. Halton(2, 3) sub-pixel jitter in [-0.5, 0.5] with balanced mean */
    double sx = 0.0, sy = 0.0;
    for (uint32_t i = 0; i < R_TAA_HALTON_COUNT; ++i) {
        float jx = 0.0f, jy = 0.0f;
        R_TAA_HaltonJitter(i, &jx, &jy);
        CHECK(jx >= -0.5f && jx <= 0.5f && jy >= -0.5f && jy <= 0.5f);
        sx += jx;
        sy += jy;
    }
    CHECK(fabs(sx / R_TAA_HALTON_COUNT) < 0.15);
    CHECK(fabs(sy / R_TAA_HALTON_COUNT) < 0.15);

    /* 2. Projection jitter & unjitter exact round-trip */
    float proj[16] = { 1,0,0,0, 0,1,0,0, 0,0,-1,-1, 0,0,-8,0 };
    float orig[16];
    memcpy(orig, proj, sizeof(orig));
    R_TAA_ApplyProjectionJitter(proj, 0.0012f, -0.0021f);
    CHECK(fabsf(proj[8] - 0.0012f) < 1e-6f && fabsf(proj[9] + 0.0021f) < 1e-6f);
    R_TAA_UnjitterProjection(proj, 0.0012f, -0.0021f);
    for (int i = 0; i < 16; ++i) {
        CHECK(fabsf(proj[i] - orig[i]) < 1e-6f);
    }

    /* 3. YCoCg <-> RGB exact round-trip */
    vec3_t rgb = { 0.72f, 0.41f, 0.93f }, ycocg, rgb2;
    R_TAA_RgbToYCoCg(rgb, ycocg);
    R_TAA_YCoCgToRgb(ycocg, rgb2);
    for (int c = 0; c < 3; ++c) {
        CHECK(fabsf(rgb[c] - rgb2[c]) < 1e-5f);
    }

    /* 4. Stationary reprojection matrix == identity & teleport triggers history reset */
    refdef_t fd;
    memset(&fd, 0, sizeof(fd));
    VectorSet(fd.vieworg, 64, -32, 48);
    VectorSet(fd.viewangles, 5, 45, 0);
    fd.fov_x = 90.0f;
    fd.fov_y = 60.0f;
    renderer_view_push_t vp;
    renderer_view_proj_push_t vpp;
    R_BuildViewPush(&fd, 4.0f, 4096.0f, &vp);
    R_BuildViewProjPush(&vp, &vpp);
    float reproj[16];
    CHECK(R_TAA_ComputeReprojMatrix(vpp.view_proj, vpp.view_proj, reproj));
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) {
            float exp_v = (c == r) ? 1.0f : 0.0f;
            CHECK(fabsf(reproj[c * 4 + r] - exp_v) < 1e-4f);
        }
    }

    r_taa_history_state_t st;
    R_TAA_ResetHistory(&st);
    R_TAA_CommitFrame(&st, fd.vieworg, fd.viewangles, 1280, 720, vpp.view_proj);
    CHECK(!R_TAA_ShouldResetHistory(&st, fd.vieworg, fd.viewangles, 1280, 720));
    vec3_t tele_org = { 1024, 512, 48 };
    CHECK(R_TAA_ShouldResetHistory(&st, tele_org, fd.viewangles, 1280, 720));
    CHECK(R_TAA_ShouldResetHistory(&st, fd.vieworg, fd.viewangles, 640, 360));
    return 0;
}

static int test_rend20_model_subdivision_and_gltf(void)
{
    /* 1. UV-seam welding (0 cracks), crease preservation, top-4 skinning, base-bounds invariance */
    /* Build 2 triangles sharing a 3D seam edge with split vertices & distinct UVs */
    r_subdiv_vertex_t v[6];
    memset(v, 0, sizeof(v));
    /* Tri 0: (0,0,0), (10,0,0), (0,10,0) */
    VectorSet(v[0].pos, 0, 0, 0);   VectorSet(v[0].normal, -0.3f, 0, 0.9539f); v[0].uv[0] = 0.0f; v[0].uv[1] = 0.0f;
    VectorSet(v[1].pos, 10, 0, 0);  VectorSet(v[1].normal,  0.3f, 0, 0.9539f); v[1].uv[0] = 0.5f; v[1].uv[1] = 0.0f;
    VectorSet(v[2].pos, 0, 10, 0);  VectorSet(v[2].normal, -0.3f, 0, 0.9539f); v[2].uv[0] = 0.0f; v[2].uv[1] = 1.0f;
    /* Tri 1: shares 3D edge (10,0,0)-(0,10,0) via split UV-seam vertices v[3], v[4] */
    VectorSet(v[3].pos, 10, 0, 0);  VectorSet(v[3].normal,  0.3f, 0, 0.9539f); v[3].uv[0] = 1.0f; v[3].uv[1] = 0.0f;
    VectorSet(v[4].pos, 0, 10, 0);  VectorSet(v[4].normal, -0.3f, 0, 0.9539f); v[4].uv[0] = 0.5f; v[4].uv[1] = 1.0f;
    VectorSet(v[5].pos, 10, 10, 0); VectorSet(v[5].normal,  0.3f, 0, 0.9539f); v[5].uv[0] = 1.0f; v[5].uv[1] = 1.0f;
    for (int i = 0; i < 6; ++i) {
        v[i].joints[0] = 0; v[i].joints[1] = 1;
        v[i].weights[0] = 0.6f; v[i].weights[1] = 0.4f;
    }
    const uint32_t idx[6] = { 0, 1, 2, 3, 5, 4 };

    r_subdiv_mesh_t m0, m1, m2;
    CHECK(R_ModelSubdiv_Apply(v, 6, idx, 6, 0, 45.0f, true, &m0));
    CHECK(R_ModelSubdiv_Apply(v, 6, idx, 6, 1, 45.0f, true, &m1));
    CHECK(R_ModelSubdiv_Apply(v, 6, idx, 6, 2, 45.0f, true, &m2));
    CHECK(m0.num_indices == 6u);
    CHECK(m1.num_indices == 24u);  /* 4x triangles */
    CHECK(m2.num_indices == 96u);  /* 16x triangles */
    CHECK(m1.base_num_vertices == 6u && m2.base_num_vertices == 6u);

    /* Base-vertex bounds invariance across 0 / 1 / 2 */
    vec3_t bmin0, bmax0, bmin1, bmax1, bmin2, bmax2;
    R_ModelSubdiv_ComputeBaseBounds(&m0, bmin0, bmax0);
    R_ModelSubdiv_ComputeBaseBounds(&m1, bmin1, bmax1);
    R_ModelSubdiv_ComputeBaseBounds(&m2, bmin2, bmax2);
    for (int k = 0; k < 3; ++k) {
        CHECK(fabsf(bmin0[k] - bmin1[k]) < 1e-6f && fabsf(bmax0[k] - bmax1[k]) < 1e-6f);
        CHECK(fabsf(bmin0[k] - bmin2[k]) < 1e-6f && fabsf(bmax0[k] - bmax2[k]) < 1e-6f);
    }

    /* Seam welding check: midpoints on split edge (1,2) and (3,4) must match to < 1e-5 */
    CHECK(m1.seam_welds >= 1u);
    /* Top-4 skinning weight normalization check */
    for (uint32_t i = 0; i < m1.num_vertices; ++i) {
        float wsum = m1.vertices[i].weights[0] + m1.vertices[i].weights[1] +
                     m1.vertices[i].weights[2] + m1.vertices[i].weights[3];
        CHECK(fabsf(wsum - 1.0f) < 1e-4f);
    }
    R_ModelSubdiv_Free(&m0);
    R_ModelSubdiv_Free(&m1);
    R_ModelSubdiv_Free(&m2);

    /* 2. Clean-room glTF 2.0 valid .glb load + malformed fuzz rejection */
    {
        /* Build a minimal valid 1-triangle GLB in memory */
        const char *json =
            "{\"asset\":{\"version\":\"2.0\"},"
            "\"buffers\":[{\"byteLength\":68}],"
            "\"bufferViews\":["
            "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36},"
            "{\"buffer\":0,\"byteOffset\":36,\"byteLength\":24},"
            "{\"buffer\":0,\"byteOffset\":60,\"byteLength\":6}],"
            "\"accessors\":["
            "{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},"
            "{\"bufferView\":1,\"componentType\":5126,\"count\":3,\"type\":\"VEC2\"},"
            "{\"bufferView\":2,\"componentType\":5123,\"count\":3,\"type\":\"SCALAR\"}],"
            "\"materials\":[{\"name\":\"test_mat\",\"pbrMetallicRoughness\":{\"metallicFactor\":0.8,\"roughnessFactor\":0.2}}],"
            "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0,\"TEXCOORD_0\":1},\"indices\":2,\"material\":0}]}]}";
        size_t jlen = strlen(json);
        size_t jpad = (jlen + 3u) & ~3u;
        byte bin[68];
        memset(bin, 0, sizeof(bin));
        float pos[9] = { 0,0,0, 16,0,0, 0,16,0 };
        float uvs[6] = { 0,0, 1,0, 0,1 };
        uint16_t idxs[3] = { 0, 1, 2 };
        memcpy(bin + 0, pos, sizeof(pos));
        memcpy(bin + 36, uvs, sizeof(uvs));
        memcpy(bin + 60, idxs, sizeof(idxs));

        size_t total = 12u + 8u + jpad + 8u + sizeof(bin);
        byte *glb = calloc(1, total);
        CHECK(glb != NULL);
        WL32(glb + 0, R_GLTF_MAGIC);
        WL32(glb + 4, R_GLTF_VERSION);
        WL32(glb + 8, (uint32_t)total);
        WL32(glb + 12, (uint32_t)jpad);
        WL32(glb + 16, R_GLTF_CHUNK_JSON);
        memcpy(glb + 20, json, jlen);
        for (size_t p = jlen; p < jpad; ++p) glb[20 + p] = ' ';
        size_t bofs = 20u + jpad;
        WL32(glb + bofs + 0, (uint32_t)sizeof(bin));
        WL32(glb + bofs + 4, R_GLTF_CHUNK_BIN);
        memcpy(glb + bofs + 8, bin, sizeof(bin));

        r_gltf_model_t gm;
        CHECK(R_Gltf_LoadFromMemory(glb, total, NULL, 0, "unit_tri.glb", &gm));
        CHECK(gm.num_primitives == 1u && gm.primitives[0].num_vertices == 3u && gm.primitives[0].num_indices == 3u);
        CHECK(gm.num_materials == 1u && fabsf(gm.materials[0].metallic_factor - 0.8f) < 1e-4f);
        CHECK(fabsf(gm.maxs[0] - 16.0f) < 1e-4f && fabsf(gm.maxs[1] - 16.0f) < 1e-4f);
        R_Gltf_Free(&gm);

        /* Malformed fuzz cases: truncated, bad magic, wrong version, OOB index, NaN vertex */
        CHECK(!R_Gltf_LoadFromMemory(glb, 8, NULL, 0, "trunc.glb", &gm));
        glb[0] = 'X';
        CHECK(!R_Gltf_LoadFromMemory(glb, total, NULL, 0, "badmagic.glb", &gm));
        WL32(glb + 0, R_GLTF_MAGIC);
        WL32(glb + 4, 99u);
        CHECK(!R_Gltf_LoadFromMemory(glb, total, NULL, 0, "badver.glb", &gm));
        WL32(glb + 4, R_GLTF_VERSION);
        uint16_t bad_idx = 999;
        memcpy(glb + bofs + 8 + 60, &bad_idx, sizeof(bad_idx));
        CHECK(!R_Gltf_LoadFromMemory(glb, total, NULL, 0, "oob_idx.glb", &gm));
        memcpy(glb + bofs + 8 + 60, idxs, sizeof(idxs));
        uint32_t nan_bits = 0x7FC00000u;
        memcpy(glb + bofs + 8, &nan_bits, sizeof(nan_bits));
        CHECK(!R_Gltf_LoadFromMemory(glb, total, NULL, 0, "nan_pos.glb", &gm));
        free(glb);
    }
    return 0;
}

static int test_perf13_residency_mipstream_and_shadow_budget(void)
{
    /* 1. Unified 5-category AssetResidency accounting & JSON formatting */
    R_AssetResidency_Init();
    R_AssetResidency_SetCategory(R_ASSET_CAT_TEXTURES, 0, 64ULL << 20, 120, 2, 512ULL << 20);
    R_AssetResidency_SetCategory(R_ASSET_CAT_MODELS, 8ULL << 20, 8ULL << 20, 32, 0, 0);
    R_AssetResidency_SetCategory(R_ASSET_CAT_SHADOWS, 0, 16ULL << 20, 24, 1, 64ULL << 20);
    R_AssetResidency_SetCategory(R_ASSET_CAT_VOLUMETRICS, 0, 4ULL << 20, 2, 0, 0);
    R_AssetResidency_SetCategory(R_ASSET_CAT_AUDIO, 12ULL << 20, 0, 85, 0, 0);
    R_AssetResidency_SetDeviceVramPressure(400ULL << 20, 1000ULL << 20);
    r_asset_residency_snapshot_t snap;
    R_AssetResidency_GetSnapshot(&snap);
    CHECK(snap.total_ram_bytes == (20ULL << 20));
    CHECK(snap.total_vram_bytes == (92ULL << 20));
    CHECK(snap.total_evictions == 3u);
    CHECK(fabsf(snap.vram_pressure_pct - 40.0f) < 0.2f);
    char rjson[384];
    CHECK(R_AssetResidency_FormatTelemetryJson(rjson, sizeof(rjson)) > 20u);
    CHECK(strstr(rjson, "\"textures_vram\":") != NULL && strstr(rjson, "\"audio_ram\":") != NULL);

    /* 2. Progressive mip streaming priority & LRU budget eviction */
    R_MipStream_Reset();
    R_MipStream_RegisterTexture(1, "textures/far.wal", 1024, 1024, 256, 256, 256u << 10, 4u << 20, false);
    R_MipStream_RegisterTexture(2, "textures/near.wal", 1024, 1024, 256, 256, 256u << 10, 4u << 20, false);
    R_MipStream_Touch(1, 2000.0f, 10u);
    R_MipStream_Touch(2, 64.0f, 10u);
    qhandle_t next_h = 0;
    char next_name[MAX_QPATH];
    CHECK(R_MipStream_PopNextUpgrade(10u, &next_h, next_name, sizeof(next_name)));
    CHECK(next_h == 2); /* closer texture streams first */
    R_MipStream_MarkFullResident(2, 10u);
    CHECK(R_MipStream_PopNextUpgrade(11u, &next_h, next_name, sizeof(next_name)));
    CHECK(next_h == 1);
    R_MipStream_MarkFullResident(1, 11u);
    R_MipStream_Touch(2, 64.0f, 20u); /* keep tex 2 fresh, tex 1 older */

    /* Enforce tight 5 MiB budget -> must demote older tex 1 (4 MiB -> 256 KiB) */
    qhandle_t demoted[4];
    uint32_t dcnt = R_MipStream_EnforceBudget(5ULL << 20, 20u, demoted, 4u);
    CHECK(dcnt == 1u && demoted[0] == 1);
    r_mip_stream_stats_t ms;
    R_MipStream_GetStats(&ms);
    CHECK(ms.resident_bytes <= (5ULL << 20));
    CHECK(ms.demotion_count == 1u);

    /* 3. Adaptive shadow tier hysteresis: 0 oscillation across 100 boundary frames */
    int res = 512;
    uint32_t held = 0;
    int transitions = 0;
    for (int f = 0; f < 100; ++f) {
        /* Rapidly alternate just across the 512/1024 coverage boundary */
        float dist = (f & 1) ? 540.0f : 580.0f;
        int next_res = R_ShadowBudget_SelectAdaptiveTier(256.0f, dist, res, held, 128, 2048, 0, &held);
        if (next_res != res) {
            transitions++;
            res = next_res;
        }
    }
    CHECK(transitions == 0); /* deadband + consecutive hold guarantees 0 thrash */
    /* Sustained close approach cleanly steps up 512 -> 1024 */
    for (int f = 0; f < 30; ++f) {
        res = R_ShadowBudget_SelectAdaptiveTier(256.0f, 380.0f, res, held, 128, 2048, 0, &held);
    }
    CHECK(res == 1024);

    /* 4. Dual-watermark 80-90% VRAM auto-budgeting */
    r_shadow_vram_budget_state_t vst;
    memset(&vst, 0, sizeof(vst));
    for (int f = 0; f < 15; ++f) {
        R_ShadowBudget_UpdateVramWatermark(&vst, 0.92f, true);
    }
    CHECK(vst.pressure_tier_step >= 1);
    int step_at_peak = vst.pressure_tier_step;
    /* Inside 80-90% deadband: MUST NOT oscillate */
    for (int f = 0; f < 60; ++f) {
        R_ShadowBudget_UpdateVramWatermark(&vst, 0.85f, true);
    }
    CHECK(vst.pressure_tier_step == step_at_peak);
    /* Below 80% for >= 45 frames: recovers cleanly */
    for (int f = 0; f < 50; ++f) {
        R_ShadowBudget_UpdateVramWatermark(&vst, 0.70f, true);
    }
    CHECK(vst.pressure_tier_step < step_at_peak);
    R_AssetResidency_Shutdown();
    return 0;
}

static int test_adversarial_regressions_rend14_to_perf13(void)
{
    /* 1. PERF-13: Budget-gated mip streaming must NEVER thrash over 120 frames under 5 MiB limit */
    R_AssetResidency_Init();
    R_MipStream_Reset();
    const uint64_t tight_budget = 5ULL * 1024ULL * 1024ULL;
    for (int i = 1; i <= 20; ++i) {
        char tname[64];
        Q_snprintf(tname, sizeof(tname), "textures/thrash_%d.png", i);
        R_MipStream_RegisterTexture(i, tname, 1024, 1024, 64, 64,
                                    16u * 1024u, 2u * 1024u * 1024u, false);
    }
    uint32_t total_evictions = 0;
    uint32_t upgrades_after_settle = 0;
    for (uint64_t f = 1; f <= 120; ++f) {
        qhandle_t h = 0;
        char nm[MAX_QPATH];
        for (int s = 0; s < 2; ++s) {
            if (R_MipStream_PopNextUpgradeBudgeted(tight_budget, f, &h, nm, sizeof(nm))) {
                R_MipStream_MarkFullResident(h, f);
                if (f > 20) upgrades_after_settle++;
            }
        }
        qhandle_t dem[8];
        total_evictions += R_MipStream_EnforceBudget(tight_budget, f, dem, 8u);
    }
    r_mip_stream_stats_t ms;
    R_MipStream_GetStats(&ms);
    CHECK(ms.resident_bytes <= tight_budget);
    CHECK(total_evictions == 0u);
    CHECK(upgrades_after_settle == 0u);
    /* Verify CancelUpgrade returns STREAMING -> TAIL_ONLY cleanly */
    R_MipStream_Reset();
    R_MipStream_RegisterTexture(77, "textures/cancel_me.png", 512, 512, 64, 64, 16384u, 1048576u, false);
    qhandle_t ch = 0;
    CHECK(R_MipStream_PopNextUpgradeBudgeted(tight_budget, 1, &ch, NULL, 0));
    CHECK(ch == 77);
    R_MipStream_CancelUpgrade(77);
    CHECK(R_MipStream_PopNextUpgradeBudgeted(tight_budget, 2, &ch, NULL, 0));
    CHECK(ch == 77);
    R_AssetResidency_Shutdown();

    /* 2. REND-16: R_Material_ResetForMap must NOT invalidate cross-map LRU ext material slots */
    R_Material_Init();
    r_pbr_ext_mat_gpu_t ext_in;
    memset(&ext_in, 0, sizeof(ext_in));
    ext_in.p0[0] = 0.04f;
    ext_in.p0[1] = 0.65f; /* sss_strength */
    ext_in.p0[2] = 0.80f; /* cc_strength */
    ext_in.p0[3] = 0.08f; /* cc_roughness */
    ext_in.p2[0] = 11.0f; /* mask */
    byte slot_before = R_Material_AllocExtSlot(&ext_in);
    CHECK(slot_before >= 1);
    R_Material_BuildProbesForBsp(NULL);
    uint32_t previous_probes = R_Material_GetProbes()->generation;
    R_Material_ResetForMap();
    CHECK(R_Material_GetProbes()->count == 0);
    R_Material_BuildProbesForBsp(NULL);
    CHECK(R_Material_GetProbes()->generation != previous_probes);
    const r_pbr_ext_mat_table_t *ext_tbl = R_Material_GetExtTable();
    CHECK(ext_tbl != NULL);
    CHECK(ext_tbl->count > (uint32_t)slot_before);
    CHECK(fabsf(ext_tbl->entries[slot_before].p0[2] - 0.80f) < 1e-4f);
    R_Material_Shutdown();

    /* 3. REND-17: Monitor quad projection maps all 4 corners accurately to NDC [-1, +1]^2 */
    {
        vec3_t quad[4] = {
            { 100.0f, -64.0f,  0.0f },
            { 100.0f,  64.0f,  0.0f },
            { 100.0f,  64.0f, 96.0f },
            { 100.0f, -64.0f, 96.0f },
        };
        vec3_t fn = { -1.0f, 0.0f, 0.0f };
        float vp[16];
        CHECK(R_Portals_BuildMonitorProjection(quad, 4, fn, vp));
        for (int c = 0; c < 4; ++c) {
            float cx = vp[0] * quad[c][0] + vp[4] * quad[c][1] + vp[8]  * quad[c][2] + vp[12];
            float cy = vp[1] * quad[c][0] + vp[5] * quad[c][1] + vp[9]  * quad[c][2] + vp[13];
            float cw = vp[3] * quad[c][0] + vp[7] * quad[c][1] + vp[11] * quad[c][2] + vp[15];
            CHECK(fabsf(cw - 1.0f) < 1e-4f);
            CHECK(fabsf(fabsf(cx) - 1.0f) < 1e-3f);
            CHECK(fabsf(fabsf(cy) - 1.0f) < 1e-3f);
        }
    }

    /* 4. REND-20: Multi-frame topology-locked subdivision stays 100% consistent under heavy deformation */
    {
        r_subdiv_vertex_t frames[3 * 4];
        memset(frames, 0, sizeof(frames));
        const uint32_t idx[6] = { 0, 1, 2, 0, 2, 3 };
        for (int f = 0; f < 3; ++f) {
            float bend = (float)f * 18.0f;
            r_subdiv_vertex_t *fv = &frames[f * 4];
            VectorSet(fv[0].pos, -16.0f, -16.0f, 0.0f);
            VectorSet(fv[1].pos,  16.0f, -16.0f, bend);
            VectorSet(fv[2].pos,  16.0f,  16.0f, 0.0f);
            VectorSet(fv[3].pos, -16.0f,  16.0f, -bend);
            for (int v = 0; v < 4; ++v) {
                VectorSet(fv[v].normal, 0.0f, 0.0f, 1.0f);
                fv[v].uv[0] = (v == 1 || v == 2) ? 1.0f : 0.0f;
                fv[v].uv[1] = (v >= 2) ? 1.0f : 0.0f;
            }
        }
        r_subdiv_vertex_t *out_f = NULL;
        uint32_t *out_i = NULL;
        uint32_t out_nv = 0, out_ni = 0;
        CHECK(R_ModelSubdiv_ApplyMultiFrame(frames, 3u, 4u, idx, 6u, 2, 45.0f, false,
                                            &out_f, &out_nv, &out_i, &out_ni));
        CHECK(out_nv > 4u);
        CHECK(out_ni == 6u * 16u);
        /* Base vertices [0..3] must remain bit-identical across all 3 frames */
        for (uint32_t f = 0; f < 3u; ++f) {
            for (uint32_t v = 0; v < 4u; ++v) {
                CHECK(VectorCompare(frames[f * 4u + v].pos, out_f[f * out_nv + v].pos));
            }
        }
        free(out_f);
        free(out_i);
    }

    /* 5. REND-20: Animated 2-bone skeletal .gltf with external textures + animation channels */
    {
        /* Build external .bin buffer:
         *  0..35:   3x VEC3 positions (36 B)
         *  36..71:  3x VEC3 normals (36 B)
         *  72..95:  3x VEC2 uvs (24 B)
         *  96..119: 3x VEC4 u16 joints (24 B)
         *  120..167:3x VEC4 f32 weights (48 B)
         *  168..175:3x u16 indices + 2B pad (8 B)
         *  176..303:2x MAT4 invBindMatrices (128 B)
         *  304..311:2x f32 times [0.0, 1.0] (8 B)
         *  312..343:2x VEC4 rotations [identity, 90deg Z] (32 B)
         *  344..367:2x VEC3 translations [(0,0,0), (0,0,10)] (24 B)
         * Total: 368 B */
        byte bin[368];
        memset(bin, 0, sizeof(bin));
        float pos[9]  = { 0,0,0, 10,0,0, 5,10,0 };
        float nrm[9]  = { 0,0,1, 0,0,1, 0,0,1 };
        float uv[6]   = { 0,0, 1,0, 0.5f,1 };
        uint16_t jt[12] = { 0,0,0,0,  1,0,0,0,  1,0,0,0 };
        float wt[12]  = { 1,0,0,0,  1,0,0,0,  0.5f,0.5f,0,0 };
        uint16_t idxs[3] = { 0, 1, 2 };
        float ibm[32];
        memset(ibm, 0, sizeof(ibm));
        ibm[0] = ibm[5] = ibm[10] = ibm[15] = 1.0f;
        ibm[16] = ibm[21] = ibm[26] = ibm[31] = 1.0f;
        float times[2] = { 0.0f, 1.0f };
        float rots[8]  = { 0,0,0,1,  0,0,0.70710678f,0.70710678f };
        float trans[6] = { 0,0,0,  0,0,10.0f };
        memcpy(bin + 0,   pos, sizeof(pos));
        memcpy(bin + 36,  nrm, sizeof(nrm));
        memcpy(bin + 72,  uv, sizeof(uv));
        memcpy(bin + 96,  jt, sizeof(jt));
        memcpy(bin + 120, wt, sizeof(wt));
        memcpy(bin + 168, idxs, sizeof(idxs));
        memcpy(bin + 176, ibm, sizeof(ibm));
        memcpy(bin + 304, times, sizeof(times));
        memcpy(bin + 312, rots, sizeof(rots));
        memcpy(bin + 344, trans, sizeof(trans));

        const char *gltf_json =
            "{\"asset\":{\"version\":\"2.0\"},"
            "\"buffers\":[{\"byteLength\":368,\"uri\":\"rig.bin\"}],"
            "\"bufferViews\":["
              "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36},"
              "{\"buffer\":0,\"byteOffset\":36,\"byteLength\":36},"
              "{\"buffer\":0,\"byteOffset\":72,\"byteLength\":24},"
              "{\"buffer\":0,\"byteOffset\":96,\"byteLength\":24},"
              "{\"buffer\":0,\"byteOffset\":120,\"byteLength\":48},"
              "{\"buffer\":0,\"byteOffset\":168,\"byteLength\":6},"
              "{\"buffer\":0,\"byteOffset\":176,\"byteLength\":128},"
              "{\"buffer\":0,\"byteOffset\":304,\"byteLength\":8},"
              "{\"buffer\":0,\"byteOffset\":312,\"byteLength\":32},"
              "{\"buffer\":0,\"byteOffset\":344,\"byteLength\":24}"
            "],"
            "\"accessors\":["
              "{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},"
              "{\"bufferView\":1,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},"
              "{\"bufferView\":2,\"componentType\":5126,\"count\":3,\"type\":\"VEC2\"},"
              "{\"bufferView\":3,\"componentType\":5123,\"count\":3,\"type\":\"VEC4\"},"
              "{\"bufferView\":4,\"componentType\":5126,\"count\":3,\"type\":\"VEC4\"},"
              "{\"bufferView\":5,\"componentType\":5123,\"count\":3,\"type\":\"SCALAR\"},"
              "{\"bufferView\":6,\"componentType\":5126,\"count\":2,\"type\":\"MAT4\"},"
              "{\"bufferView\":7,\"componentType\":5126,\"count\":2,\"type\":\"SCALAR\"},"
              "{\"bufferView\":8,\"componentType\":5126,\"count\":2,\"type\":\"VEC4\"},"
              "{\"bufferView\":9,\"componentType\":5126,\"count\":2,\"type\":\"VEC3\"}"
            "],"
            "\"images\":[{\"uri\":\"albedo.png\"},{\"uri\":\"normal.png\"},{\"uri\":\"orm.png\"}],"
            "\"textures\":[{\"source\":0},{\"source\":1},{\"source\":2}],"
            "\"materials\":[{\"name\":\"rig_mat\",\"pbrMetallicRoughness\":{"
              "\"baseColorTexture\":{\"index\":0},"
              "\"metallicRoughnessTexture\":{\"index\":2},"
              "\"metallicFactor\":0.8,\"roughnessFactor\":0.25},"
              "\"normalTexture\":{\"index\":1}}],"
            "\"nodes\":["
              "{\"name\":\"root\",\"children\":[1]},"
              "{\"name\":\"tip\"}"
            "],"
            "\"skins\":[{\"joints\":[0,1],\"inverseBindMatrices\":6}],"
            "\"meshes\":[{\"primitives\":[{\"attributes\":{"
              "\"POSITION\":0,\"NORMAL\":1,\"TEXCOORD_0\":2,\"JOINTS_0\":3,\"WEIGHTS_0\":4},"
              "\"indices\":5,\"material\":0}]}],"
            "\"animations\":[{\"name\":\"swing\","
              "\"samplers\":[{\"input\":7,\"output\":8},{\"input\":7,\"output\":9}],"
              "\"channels\":["
                "{\"sampler\":0,\"target\":{\"node\":1,\"path\":\"rotation\"}},"
                "{\"sampler\":1,\"target\":{\"node\":0,\"path\":\"translation\"}}"
              "]}]}";

        r_gltf_model_t gm;
        CHECK(R_Gltf_LoadFromMemory((const byte *)gltf_json, strlen(gltf_json),
                                    bin, sizeof(bin), "models/test/rig.gltf", &gm));
        CHECK(gm.num_primitives == 1u);
        CHECK(gm.primitives[0].has_skinning);
        CHECK(gm.num_joints == 2u);
        CHECK(gm.joints[1].parent == 0);
        CHECK(gm.num_materials == 1u);
        CHECK(!strcmp(gm.materials[0].base_color_uri, "albedo.png"));
        CHECK(!strcmp(gm.materials[0].normal_uri, "normal.png"));
        CHECK(!strcmp(gm.materials[0].mr_uri, "orm.png"));
        CHECK(gm.num_animations == 1u);
        CHECK(gm.animations[0].num_channels == 2u);
        CHECK_NEAR(gm.animations[0].duration, 1.0, 1e-4);

        float mats_t0[32], mats_t1[32];
        R_Gltf_EvaluatePose(&gm, 0u, 0.0f, mats_t0);
        R_Gltf_EvaluatePose(&gm, 0u, 1.0f, mats_t1);
        /* At t=0: root translation is (0,0,0) and tip is identity */
        CHECK_NEAR(mats_t0[14], 0.0, 1e-4);
        CHECK_NEAR(mats_t0[16 + 0], 1.0, 1e-4);
        /* At t=1.0 (end of clip, must NOT wrap to 0): root translated +10 Z, tip rotated 90deg Z */
        CHECK_NEAR(mats_t1[14], 10.0, 1e-4);
        CHECK_NEAR(mats_t1[16 + 14], 10.0, 1e-4);
        CHECK_NEAR(mats_t1[16 + 0], 0.0, 1e-3);
        CHECK_NEAR(mats_t1[16 + 1], 1.0, 1e-3);
        R_Gltf_Free(&gm);
    }

    /* 6. REND-17: Downward-pitched floor mirror oblique projection keeps visible world
     * unclipped and monotonic in both GL [-1, 1] and VK GPU-mapped (z+w)*0.5 [0, 1] */
    {
        refdef_t fd;
        memset(&fd, 0, sizeof(fd));
        VectorSet(fd.vieworg, 0.0f, 0.0f, 32.0f);
        VectorSet(fd.viewangles, 20.0f, 0.0f, 0.0f); /* Pitched 20 deg down toward floor */
        fd.fov_x = 90.0f;
        fd.fov_y = 60.0f;
        renderer_view_push_t vp;
        R_BuildViewPush(&fd, 2.0f, 8192.0f, &vp);

        vec3_t fn = { 0.0f, 0.0f, 1.0f };
        float fd_dist = 0.0f;
        float rmat[16], vrefl[16], pob[16];
        R_PlanarReflect_BuildMatrix(fn, fd_dist, rmat);
        R_Mat4Mul(vrefl, vp.view, rmat);
        memcpy(pob, vp.proj, sizeof(pob));

        vec3_t cam_n = {
            vrefl[0] * fn[0] + vrefl[4] * fn[1] + vrefl[8] * fn[2],
            vrefl[1] * fn[0] + vrefl[5] * fn[1] + vrefl[9] * fn[2],
            vrefl[2] * fn[0] + vrefl[6] * fn[1] + vrefl[10] * fn[2],
        };
        vec3_t cam_p = { vrefl[12], vrefl[13], vrefl[14] };
        vec4_t clip_cam = { cam_n[0], cam_n[1], cam_n[2], -DotProduct(cam_n, cam_p) };
        CHECK(clip_cam[2] < 0.0f); /* Downward pitch produces negative cam_n.z */
        CHECK(clip_cam[3] < 0.0f); /* Camera origin is strictly on negative side of floor */
        R_PlanarReflect_ObliqueProjectionGL(pob, clip_cam);

        float rvp[16];
        R_Mat4Mul(rvp, pob, vrefl);

        float p_near_above[4] = { 160.0f, 0.0f, 16.0f, 1.0f };
        float p_far_above[4]  = { 320.0f, 0.0f, 96.0f, 1.0f };
        float p_below[4]      = { 160.0f, 0.0f, -16.0f, 1.0f };
        float c_near[4], c_far[4], c_below[4];
        mat4_mul_vec4(rvp, p_near_above, c_near);
        mat4_mul_vec4(rvp, p_far_above,  c_far);
        mat4_mul_vec4(rvp, p_below,      c_below);
        const float z_gl_near  = c_near[2] / c_near[3];
        const float z_gl_far   = c_far[2] / c_far[3];
        const float z_gl_below = c_below[2] / c_below[3];
        CHECK(z_gl_near > -1.0f && z_gl_near < 1.0f);
        CHECK(z_gl_far  > -1.0f && z_gl_far  < 1.0f);
        CHECK(z_gl_near < z_gl_far);  /* Monotonic depth (no depth inversion!) */
        CHECK(z_gl_below < -1.0f);    /* Clipped behind oblique near plane */
        /* Vulkan GPU mapping (z + w) * 0.5 */
        const float z_vk_near  = (c_near[2] + c_near[3]) * 0.5f / c_near[3];
        const float z_vk_far   = (c_far[2] + c_far[3]) * 0.5f / c_far[3];
        const float z_vk_below = (c_below[2] + c_below[3]) * 0.5f / c_below[3];
        CHECK(z_vk_near > 0.0f && z_vk_near < 1.0f);
        CHECK(z_vk_far  > 0.0f && z_vk_far  < 1.0f);
        CHECK(z_vk_near < z_vk_far);
        CHECK(z_vk_below < 0.0f);
    }

    /* 7. REND-20: Relative glTF URI resolution (flat, subdir, ./, ../, traversal/scheme rejection) */
    {
        char out[MAX_QPATH];
        CHECK(R_Gltf_ResolveUriPath("models/weapons/v_blast/tris.gltf", "albedo.png", out, sizeof(out)));
        CHECK(!strcmp(out, "models/weapons/v_blast/albedo.png"));
        CHECK(R_Gltf_ResolveUriPath("models/weapons/v_blast/tris.gltf", "textures/albedo.png", out, sizeof(out)));
        CHECK(!strcmp(out, "models/weapons/v_blast/textures/albedo.png"));
        CHECK(R_Gltf_ResolveUriPath("models/weapons/v_blast/tris.gltf", "./tex/orm.png", out, sizeof(out)));
        CHECK(!strcmp(out, "models/weapons/v_blast/tex/orm.png"));
        CHECK(R_Gltf_ResolveUriPath("models/weapons/v_blast/tris.gltf", "../shared/normal.png", out, sizeof(out)));
        CHECK(!strcmp(out, "models/weapons/shared/normal.png"));
        CHECK(!R_Gltf_ResolveUriPath("models/weapons/v_blast/tris.gltf", "../../../../etc/passwd", out, sizeof(out)));
        CHECK(!R_Gltf_ResolveUriPath("models/weapons/v_blast/tris.gltf", "data:image/png;base64,AA==", out, sizeof(out)));
        CHECK(!R_Gltf_ResolveUriPath("models/weapons/v_blast/tris.gltf", "/abs/evil.png", out, sizeof(out)));
        CHECK(!R_Gltf_ResolveUriPath("models/weapons/v_blast/tris.gltf", "C:\\evil.png", out, sizeof(out)));
    }

    /* 8. REND-20: glTF 2.0 STEP & CUBICSPLINE animation interpolation */
    {
        /* Buffer layout:
         *   0..35:   3x VEC3 pos
         *   36..71:  3x VEC3 nrm
         *   72..95:  3x VEC2 uv
         *   96..119: 3x VEC4 u16 joints
         *   120..167:3x VEC4 f32 weights
         *   168..175:3x u16 indices + 2B pad
         *   176..303:2x MAT4 IBM (identity)
         *   304..311:2x f32 times [0.0, 1.0]
         *   312..335:2x VEC3 STEP translations [(0,0,0), (0,0,20)]
         *   336..407:6x VEC3 CUBICSPLINE translations:
         *     k0: in=(0,0,0), val=(0,0,0), out=(0,0,40)
         *     k1: in=(0,0,0), val=(0,0,10), out=(0,0,0)
         *   At s=0.5, dt=1.0: h00=0.5, h10=0.125, h01=0.5, h11=-0.125
         *   => z(0.5) = 0.5*0 + 0.125*40 + 0.5*10 + (-0.125)*0 = 10.0 (vs linear 5.0!) */
        byte bin[408];
        memset(bin, 0, sizeof(bin));
        float pos[9]  = { 0,0,0, 10,0,0, 5,10,0 };
        float nrm[9]  = { 0,0,1, 0,0,1, 0,0,1 };
        float uv[6]   = { 0,0, 1,0, 0.5f,1 };
        uint16_t jt[12] = { 0,0,0,0, 1,0,0,0, 1,0,0,0 };
        float wt[12]  = { 1,0,0,0, 1,0,0,0, 1,0,0,0 };
        uint16_t idxs[3] = { 0, 1, 2 };
        float ibm[32];
        memset(ibm, 0, sizeof(ibm));
        ibm[0] = ibm[5] = ibm[10] = ibm[15] = 1.0f;
        ibm[16] = ibm[21] = ibm[26] = ibm[31] = 1.0f;
        float times[2] = { 0.0f, 1.0f };
        float step_t[6] = { 0,0,0,  0,0,20.0f };
        float cubic_t[18] = {
            0,0,0,  0,0,0,     0,0,40.0f,
            0,0,0,  0,0,10.0f, 0,0,0
        };
        memcpy(bin + 0,   pos, sizeof(pos));
        memcpy(bin + 36,  nrm, sizeof(nrm));
        memcpy(bin + 72,  uv, sizeof(uv));
        memcpy(bin + 96,  jt, sizeof(jt));
        memcpy(bin + 120, wt, sizeof(wt));
        memcpy(bin + 168, idxs, sizeof(idxs));
        memcpy(bin + 176, ibm, sizeof(ibm));
        memcpy(bin + 304, times, sizeof(times));
        memcpy(bin + 312, step_t, sizeof(step_t));
        memcpy(bin + 336, cubic_t, sizeof(cubic_t));

        const char *gltf_json =
            "{\"asset\":{\"version\":\"2.0\"},"
            "\"buffers\":[{\"byteLength\":408}],"
            "\"bufferViews\":["
              "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36},"
              "{\"buffer\":0,\"byteOffset\":36,\"byteLength\":36},"
              "{\"buffer\":0,\"byteOffset\":72,\"byteLength\":24},"
              "{\"buffer\":0,\"byteOffset\":96,\"byteLength\":24},"
              "{\"buffer\":0,\"byteOffset\":120,\"byteLength\":48},"
              "{\"buffer\":0,\"byteOffset\":168,\"byteLength\":6},"
              "{\"buffer\":0,\"byteOffset\":176,\"byteLength\":128},"
              "{\"buffer\":0,\"byteOffset\":304,\"byteLength\":8},"
              "{\"buffer\":0,\"byteOffset\":312,\"byteLength\":24},"
              "{\"buffer\":0,\"byteOffset\":336,\"byteLength\":72}"
            "],"
            "\"accessors\":["
              "{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},"
              "{\"bufferView\":1,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},"
              "{\"bufferView\":2,\"componentType\":5126,\"count\":3,\"type\":\"VEC2\"},"
              "{\"bufferView\":3,\"componentType\":5123,\"count\":3,\"type\":\"VEC4\"},"
              "{\"bufferView\":4,\"componentType\":5126,\"count\":3,\"type\":\"VEC4\"},"
              "{\"bufferView\":5,\"componentType\":5123,\"count\":3,\"type\":\"SCALAR\"},"
              "{\"bufferView\":6,\"componentType\":5126,\"count\":2,\"type\":\"MAT4\"},"
              "{\"bufferView\":7,\"componentType\":5126,\"count\":2,\"type\":\"SCALAR\"},"
              "{\"bufferView\":8,\"componentType\":5126,\"count\":2,\"type\":\"VEC3\"},"
              "{\"bufferView\":9,\"componentType\":5126,\"count\":6,\"type\":\"VEC3\"}"
            "],"
            "\"nodes\":[{\"name\":\"j_step\"},{\"name\":\"j_cubic\"}],"
            "\"skins\":[{\"joints\":[0,1],\"inverseBindMatrices\":6}],"
            "\"meshes\":[{\"primitives\":[{\"attributes\":{"
              "\"POSITION\":0,\"NORMAL\":1,\"TEXCOORD_0\":2,\"JOINTS_0\":3,\"WEIGHTS_0\":4},"
              "\"indices\":5}]}],"
            "\"animations\":[{\"name\":\"interp_modes\","
              "\"samplers\":["
                "{\"input\":7,\"output\":8,\"interpolation\":\"STEP\"},"
                "{\"input\":7,\"output\":9,\"interpolation\":\"CUBICSPLINE\"}"
              "],"
              "\"channels\":["
                "{\"sampler\":0,\"target\":{\"node\":0,\"path\":\"translation\"}},"
                "{\"sampler\":1,\"target\":{\"node\":1,\"path\":\"translation\"}}"
              "]}]}";

        r_gltf_model_t gm;
        CHECK(R_Gltf_LoadFromMemory((const byte *)gltf_json, strlen(gltf_json),
                                    bin, sizeof(bin), "models/test/interp.gltf", &gm));
        CHECK(gm.num_animations == 1u);
        CHECK(gm.animations[0].num_channels == 2u);
        CHECK(gm.animations[0].channels[0].interpolation == R_GLTF_INTERP_STEP);
        CHECK(gm.animations[0].channels[1].interpolation == R_GLTF_INTERP_CUBICSPLINE);

        float m0[32], m_half[32], m1[32];
        R_Gltf_EvaluatePose(&gm, 0u, 0.0f, m0);
        R_Gltf_EvaluatePose(&gm, 0u, 0.5f, m_half);
        R_Gltf_EvaluatePose(&gm, 0u, 1.0f, m1);
        /* STEP: holds 0 at t=0.5, jumps to 20 at t=1.0 */
        CHECK_NEAR(m0[14], 0.0, 1e-4);
        CHECK_NEAR(m_half[14], 0.0, 1e-4);
        CHECK_NEAR(m1[14], 20.0, 1e-4);
        /* CUBICSPLINE: 0 at t=0, Hermite 10.0 at t=0.5 (not linear 5.0!), 10.0 at t=1.0 */
        CHECK_NEAR(m0[16 + 14], 0.0, 1e-4);
        CHECK_NEAR(m_half[16 + 14], 10.0, 1e-4);
        CHECK_NEAR(m1[16 + 14], 10.0, 1e-4);
        R_Gltf_Free(&gm);
    }

    /* 9. REND-17: R_Portals_FindCameraTargetEx distinguishes misc_camera vs info_portal_destination */
    {
        const char *ents =
            "{\n\"classname\" \"misc_camera\"\n\"targetname\" \"cam1\"\n\"origin\" \"10 20 30\"\n\"angles\" \"0 90 0\"\n\"fov\" \"80\"\n}\n"
            "{\n\"classname\" \"info_portal_destination\"\n\"targetname\" \"pdest1\"\n\"origin\" \"400 500 60\"\n\"angles\" \"0 180 0\"\n}\n";
        R_Portals_ParseMapEntities(ents);
        vec3_t o, a;
        float fov = 0.0f;
        bool is_p = true;
        CHECK(R_Portals_FindCameraTargetEx("cam1", o, a, &fov, &is_p));
        CHECK(!is_p);
        CHECK_NEAR(fov, 80.0, 1e-4);
        CHECK(R_Portals_FindCameraTargetEx("pdest1", o, a, &fov, &is_p));
        CHECK(is_p);
        CHECK_NEAR(o[0], 400.0, 1e-4);
        R_Portals_ClearMapTargets();
    }

    return 0;
}

static int test_player_visibility_outlines_and_rimlights(void)
{
    /* 1. Color parsing: floats, 0..255, hex (#RGB/#RRGGBB), named, fallback. */
    const float fallback[3] = { 0.25f, 0.50f, 0.75f };
    float rgb[3];

    CHECK(R_PlayerVis_ParseColor("0.1 0.5 0.9", fallback, rgb));
    CHECK_NEAR(rgb[0], 0.1f, 1e-4f);
    CHECK_NEAR(rgb[1], 0.5f, 1e-4f);
    CHECK_NEAR(rgb[2], 0.9f, 1e-4f);

    CHECK(R_PlayerVis_ParseColor("255, 128, 0", fallback, rgb));
    CHECK_NEAR(rgb[0], 1.0f, 1e-4f);
    CHECK_NEAR(rgb[1], 128.0f / 255.0f, 1e-3f);
    CHECK_NEAR(rgb[2], 0.0f, 1e-4f);

    CHECK(R_PlayerVis_ParseColor("#0f8", fallback, rgb));
    CHECK_NEAR(rgb[0], 0.0f, 1e-4f);
    CHECK_NEAR(rgb[1], 1.0f, 1e-4f);
    CHECK_NEAR(rgb[2], 0x88 / 255.0f, 1e-3f);

    CHECK(R_PlayerVis_ParseColor("#3366cc", fallback, rgb));
    CHECK_NEAR(rgb[0], 0x33 / 255.0f, 1e-3f);
    CHECK_NEAR(rgb[1], 0x66 / 255.0f, 1e-3f);
    CHECK_NEAR(rgb[2], 0xcc / 255.0f, 1e-3f);

    CHECK(R_PlayerVis_ParseColor("cyan", fallback, rgb));
    CHECK(rgb[2] > 0.9f && rgb[1] > 0.8f && rgb[0] < 0.2f);

    CHECK(!R_PlayerVis_ParseColor("not_a_color", fallback, rgb));
    CHECK_NEAR(rgb[0], fallback[0], 1e-4f);
    CHECK_NEAR(rgb[1], fallback[1], 1e-4f);
    CHECK_NEAR(rgb[2], fallback[2], 1e-4f);

    /* 2. Cvar registration defaults (zero-regression off) & bidirectional sync. */
    R_PlayerVis_RegisterCvars();
    r_player_vis_settings_t s;
    R_PlayerVis_ReadSettings(&s);
    CHECK(!R_PlayerVis_SettingsActive(&s));
    CHECK_NEAR(s.outline_enemy, 0.0f, 1e-4f);
    CHECK_NEAR(s.outline_team, 0.0f, 1e-4f);
    CHECK_NEAR(s.outline_width, R_PLAYERVIS_OUTLINE_WIDTH_DEFAULT, 1e-4f);
    CHECK(s.outline_team_colors);
    CHECK(s.through_walls == R_PLAYERVIS_XRAY_TEAM_AND_SPEC);
    CHECK(s.outline_distance_fade);

    cvar_t *hl = Cvar_FindVar("cl_playerHighlight");
    cvar_t *ol_e = Cvar_FindVar("r_player_outline_enemy");
    cvar_t *rim_e = Cvar_FindVar("r_player_rimlight_enemy");
    cvar_t *w_new = Cvar_FindVar("r_player_outline_width");
    cvar_t *w_old = Cvar_FindVar("cl_player_outline_width");
    CHECK(hl && ol_e && rim_e && w_new && w_old);

    /* Quick mode 1 = rim only; 2 = outline only; 3 = both; 0 = off. */
    Cvar_SetByVar(hl, "1", FROM_CONSOLE);
    R_PlayerVis_ReadSettings(&s);
    CHECK(R_PlayerVis_SettingsActive(&s));
    CHECK_NEAR(s.outline_enemy, 0.0f, 1e-4f);
    CHECK_NEAR(s.rimlight_enemy, 1.0f, 1e-4f);

    Cvar_SetByVar(hl, "2", FROM_CONSOLE);
    R_PlayerVis_ReadSettings(&s);
    CHECK_NEAR(s.outline_enemy, 1.0f, 1e-4f);
    CHECK_NEAR(s.rimlight_enemy, 0.0f, 1e-4f);

    Cvar_SetByVar(hl, "3", FROM_CONSOLE);
    R_PlayerVis_ReadSettings(&s);
    CHECK_NEAR(s.outline_enemy, 1.0f, 1e-4f);
    CHECK_NEAR(s.rimlight_enemy, -1.0f, 1e-4f);

    Cvar_SetByVar(w_old, "4.0", FROM_CONSOLE);
    CHECK_NEAR(w_new->value, 4.0f, 1e-4f);
    Cvar_SetByVar(w_new, "2.5", FROM_CONSOLE);
    CHECK_NEAR(w_old->value, 2.5f, 1e-4f);

    /* 3. Co-op bug fix: Q2RE sets team_index = 1 for co-op allies. Even with
     * outline_team_colors = true, Co-op allies MUST use team_color (green),
     * NOT Red Team 1! And free-flight Co-op spectators classify as SPECTATOR_COOP. */
    R_PlayerVis_DefaultSettings(&s);
    s.outline_enemy = 0.85f;
    s.outline_team = 0.75f;
    s.outline_team_colors = true;
    s.through_walls = R_PLAYERVIS_XRAY_TEAM_AND_SPEC;
    s.outline_occluded_alpha = 0.55f;

    r_player_vis_class_t cls_coop =
        R_PlayerVis_ClassifyTarget(R_PLAYERVIS_MODE_COOP, 1, 1, false, false);
    CHECK(cls_coop == R_PLAYERVIS_CLASS_COOP_ALLY);
    r_player_vis_class_t cls_coop_spec =
        R_PlayerVis_ClassifyTarget(R_PLAYERVIS_MODE_COOP, 1, 0, true, true);
    CHECK(cls_coop_spec == R_PLAYERVIS_CLASS_SPECTATOR_COOP);

    r_player_vis_resolved_t res;
    CHECK(R_PlayerVis_Resolve(&s, cls_coop, 1, &res));
    CHECK(res.active && res.has_outline && res.has_rimlight && res.through_walls);
    CHECK_NEAR(res.outline_strength, 0.75f, 1e-4f);
    CHECK_NEAR(res.rim_strength, 0.75f, 1e-4f);
    CHECK_NEAR(res.outline_occluded_alpha, 0.55f, 1e-4f);
    /* Must match green team_color (0.10, 0.85, 0.35), NOT red team1 (1.0, 0.12, 0.05). */
    CHECK(res.color.g > res.color.r * 3);

    CHECK(R_PlayerVis_Resolve(&s, cls_coop_spec, 1, &res));
    CHECK(res.active && res.has_outline && res.through_walls);
    CHECK_NEAR(res.outline_strength, 0.75f, 1e-4f);
    CHECK(res.color.g > res.color.r * 3);

    /* 4. FFA custom color bug fix: custom enemy_color honored even with team_colors = true. */
    s.enemy_color[0] = 1.0f; s.enemy_color[1] = 0.0f; s.enemy_color[2] = 1.0f; /* magenta */
    r_player_vis_class_t cls_ffa =
        R_PlayerVis_ClassifyTarget(R_PLAYERVIS_MODE_FFA, 0, 0, false, false);
    CHECK(cls_ffa == R_PLAYERVIS_CLASS_ENEMY);
    CHECK(R_PlayerVis_Resolve(&s, cls_ffa, 0, &res));
    CHECK(res.has_outline && !res.through_walls);
    CHECK(res.color.r == 255 && res.color.g == 0 && res.color.b == 255);

    /* 5. TDM/CTF team colors vs relationship colors + through-wall policies. */
    r_player_vis_class_t cls_tdm_enemy =
        R_PlayerVis_ClassifyTarget(R_PLAYERVIS_MODE_TDM, 2, 1, false, false);
    r_player_vis_class_t cls_tdm_ally =
        R_PlayerVis_ClassifyTarget(R_PLAYERVIS_MODE_TDM, 1, 1, false, false);
    r_player_vis_class_t cls_tdm_spec =
        R_PlayerVis_ClassifyTarget(R_PLAYERVIS_MODE_TDM, 1, 0, true, true);
    CHECK(cls_tdm_enemy == R_PLAYERVIS_CLASS_ENEMY);
    CHECK(cls_tdm_ally == R_PLAYERVIS_CLASS_TEAMMATE);
    CHECK(cls_tdm_spec == R_PLAYERVIS_CLASS_SPECTATOR_TEAMMATE);

    CHECK(R_PlayerVis_Resolve(&s, cls_tdm_enemy, 2, &res));
    CHECK(res.has_outline && !res.through_walls); /* enemy is NEVER through walls */
    CHECK(res.color.b > 230 && res.color.r < 50); /* Team 2 blue */

    CHECK(R_PlayerVis_Resolve(&s, cls_tdm_ally, 1, &res));
    CHECK(res.has_outline && res.through_walls); /* teammate gets through walls */
    CHECK(res.color.r > 230 && res.color.b < 50); /* Team 1 red */

    s.outline_team_colors = false;
    CHECK(R_PlayerVis_Resolve(&s, cls_tdm_enemy, 2, &res));
    CHECK(res.color.r == 255 && res.color.b == 255); /* enemy relationship color (magenta) */
    CHECK(R_PlayerVis_Resolve(&s, cls_tdm_ally, 1, &res));
    CHECK(res.color.g > 200 && res.color.r < 50); /* ally relationship color (green) */

    /* Through-walls policy 0 (never) and 2 (spectator only). */
    s.through_walls = R_PLAYERVIS_XRAY_NEVER;
    CHECK(R_PlayerVis_Resolve(&s, cls_tdm_ally, 1, &res));
    CHECK(!res.through_walls);
    CHECK(R_PlayerVis_Resolve(&s, cls_tdm_spec, 1, &res));
    CHECK(!res.through_walls);

    s.through_walls = R_PLAYERVIS_XRAY_SPEC_ONLY;
    CHECK(R_PlayerVis_Resolve(&s, cls_tdm_ally, 1, &res));
    CHECK(!res.through_walls);
    CHECK(R_PlayerVis_Resolve(&s, cls_tdm_spec, 1, &res));
    CHECK(res.through_walls);

    /* 6. Independent rimlight & rimlight_power == 0 disable. */
    s.outline_enemy = 0.0f;
    s.rimlight_enemy = 0.6f;
    CHECK(R_PlayerVis_Resolve(&s, cls_ffa, 0, &res));
    CHECK(!res.has_outline && res.has_rimlight);
    CHECK_NEAR(res.rim_strength, 0.6f, 1e-4f);

    s.rimlight_power = 0.0f;
    CHECK(!R_PlayerVis_Resolve(&s, cls_ffa, 0, &res));

    /* 7. Entity application & clear + occluded_alpha == 0 clears RF_OUTLINE_NODEPTH. */
    R_PlayerVis_DefaultSettings(&s);
    s.outline_team = 0.8f;
    s.outline_occluded_alpha = 0.5f;
    s.outline_distance_fade = true;
    CHECK(R_PlayerVis_Resolve(&s, cls_coop, 1, &res));
    entity_t ent;
    memset(&ent, 0, sizeof(ent));
    R_PlayerVis_ApplyToEntity(&ent, &res);
    CHECK((ent.flags & (RF_OUTLINE | RF_OUTLINE_NODEPTH | RF_RIMLIGHT)) ==
          (RF_OUTLINE | RF_OUTLINE_NODEPTH | RF_RIMLIGHT));
    CHECK(ent.outline_occluded_alpha > 120 && ent.outline_occluded_alpha < 135);
    CHECK((ent.outline_flags & R_ENTITY_OUTLINE_FLAG_DIST_FADE) != 0);
    CHECK_NEAR(ent.outline_width, R_PLAYERVIS_OUTLINE_WIDTH_DEFAULT, 1e-4f);

    res.outline_occluded_alpha = 0.0f;
    R_PlayerVis_ApplyToEntity(&ent, &res);
    CHECK((ent.flags & RF_OUTLINE) != 0);
    CHECK((ent.flags & RF_OUTLINE_NODEPTH) == 0);

    R_PlayerVis_ClearEntity(&ent);
    CHECK((ent.flags & (RF_OUTLINE | RF_OUTLINE_NODEPTH | RF_RIMLIGHT)) == 0);
    CHECK(ent.highlight_rgba.u32 == 0 && ent.rim_strength == 0);

    /* 8. Classic Q2 team skin & mode inference. */
    uint8_t team = 0;
    CHECK(R_PlayerVis_ClassicTeamFromSkin("male/ctf_r", &team) && team == 1);
    CHECK(R_PlayerVis_ClassicTeamFromSkin("female/ctf_b", &team) && team == 2);
    CHECK(R_PlayerVis_ClassicTeamFromSkin("cyborg/red_grunt", &team) && team == 1);
    CHECK(R_PlayerVis_ClassicTeamFromSkin("male/blue", &team) && team == 2);
    CHECK(!R_PlayerVis_ClassicTeamFromSkin("male/grunt", &team));

    CHECK(R_PlayerVis_InferClassicQ2Mode(4, true, false, false, NULL, "baseq2", false) == R_PLAYERVIS_MODE_COOP);
    CHECK(R_PlayerVis_InferClassicQ2Mode(8, false, true, true, NULL, "baseq2", false) == R_PLAYERVIS_MODE_TDM);
    CHECK(R_PlayerVis_InferClassicQ2Mode(8, false, true, false, NULL, "ctf", false) == R_PLAYERVIS_MODE_TDM);
    CHECK(R_PlayerVis_InferClassicQ2Mode(8, false, true, false, NULL, "baseq2", true) == R_PLAYERVIS_MODE_TDM);
    CHECK(R_PlayerVis_InferClassicQ2Mode(8, false, true, false, NULL, "baseq2", false) == R_PLAYERVIS_MODE_FFA);
    CHECK(R_PlayerVis_InferClassicQ2Mode(1, false, false, false, NULL, "baseq2", false) == R_PLAYERVIS_MODE_SP);

    /* Reset cvars back to default 0. */
    Cvar_SetByVar(hl, "0", FROM_CONSOLE);
    return 0;
}

static int mock_lava_room_contents(const vec3_t p)
{
    if (p[2] < 0.0f) {
        if (p[0] >= 0.0f && p[0] <= 160.0f && p[1] >= 0.0f && p[1] <= 160.0f)
            return CONTENTS_LAVA;
        return CONTENTS_SOLID;
    }
    if (p[0] >= 24.0f && p[0] <= 56.0f && p[1] >= 24.0f && p[1] <= 56.0f)
        return CONTENTS_SOLID;
    if (p[0] >= 96.0f && p[2] >= 44.0f && p[2] <= 64.0f)
        return CONTENTS_SOLID;
    return 0;
}

static bool mock_liquid_body(void *data, const entity_t *entity, const bsp_t *bsp, vec3_t lo, vec3_t hi)
{
    VectorSet(lo, -20, -6, -12);
    VectorSet(hi, 20, 6, 12);
    return true;
}

static int test_liquid_scene(void)
{
    // A square with a shared diagonal, another directly overhead, and a
    // separate triangular pool on the same floor. Only texinfo has flags.
    mvertex_t vertices[] = {
        {{-64,-64,0}}, {{64,-64,0}}, {{64,64,0}}, {{-64,64,0}},
        {{-64,-64,80}}, {{64,-64,80}}, {{64,64,80}}, {{-64,64,80}},
        {{128,0,0}}, {{208,0,0}}, {{128,80,0}},
    };
    medge_t edges[] = {
        {{0,1}}, {{1,2}}, {{2,0}}, {{2,3}}, {{3,0}},
        {{4,5}}, {{5,6}}, {{6,7}}, {{7,4}}, {{8,9}}, {{9,10}}, {{10,8}},
        {{3,7}}, {{4,0}},
    };
    msurfedge_t surfedges[] = {
        {0,0}, {1,0}, {2,0}, {2,1}, {3,0}, {4,0}, {5,0}, {6,0}, {7,0}, {8,0},
        {9,0}, {10,0}, {11,0},
        {4,1}, {12,0}, {8,0}, {13,0},
    };
    cplane_t up = { .normal = {0,0,1} }, side = { .normal = {1,0,0} };
    mtexinfo_t water = { .name = "water", .draw_flags = SURF_WARP };
    mtexinfo_t fall = { .name = "waterfall", .draw_flags = SURF_WARP | SURF_FLOWING };
    mface_t faces[] = {
        { .plane = &up, .texinfo = &water, .firstsurfedge = surfedges, .numsurfedges = 3 },
        { .plane = &up, .texinfo = &water, .firstsurfedge = surfedges + 3, .numsurfedges = 3 },
        { .plane = &up, .texinfo = &water, .firstsurfedge = surfedges + 6, .numsurfedges = 4 },
        { .plane = &up, .texinfo = &water, .firstsurfedge = surfedges + 10, .numsurfedges = 3 },
        { .plane = &side, .texinfo = &fall, .firstsurfedge = surfedges + 13, .numsurfedges = 4 },
    };
    static bsp_t bsp;
    bsp = (bsp_t){ .faces = faces, .numfaces = q_countof(faces)-1,
                   .vertices = vertices, .numvertices = q_countof(vertices),
                   .edges = edges, .numedges = q_countof(edges) };
    particle_t original = { .alpha = 0.25f };
    refdef_t fd = { .time = 1.0f, .frametime = 1.0f / 60.0f, .vieworg = { 0,0,32 },
                    .num_particles = 1, .particles = &original };
    vec3_t lower = {0,0,0}, upper = {0,0,80}, wedge = {148,20,0}, dry = {190,60,0};
    R_Liquids_ResetMap();
    r_liquid_config_t cfg;
    R_Liquids_BuildQualityConfig(R_LIQUID_QUALITY_CLASSIC, true, &cfg);
    R_Liquids_PrepareScene(&bsp, &fd, &cfg, NULL);
    CHECK(!R_Liquids_Banks()->info[0] && fd.particles == &original);
    CHECK(R_Liquids_FindPool(lower, 1, NULL, NULL) == -1);
    R_Liquids_BuildQualityConfig(R_LIQUID_QUALITY_HIGH, true, &cfg);
    R_Liquids_PrepareScene(&bsp, &fd, &cfg, NULL);
    CHECK(R_Liquids_Banks()->info[0] == 11);
    int pool = R_Liquids_FindPool(lower, 1, NULL, NULL);
    vec3_t left = {-20,10,0}, right = {20,10,0};
    CHECK(pool >= 0 && R_Liquids_FindPool(left, 1, NULL, NULL) == pool);
    CHECK(R_Liquids_FindPool(right, 1, NULL, NULL) == pool);
    CHECK(R_Liquids_FindPool(upper, 1, NULL, NULL) != pool);
    vec3_t swimmer = {0,0,14};
    CHECK(R_Liquids_PoolAbove(swimmer, 96, NULL, NULL) == R_Liquids_FindPool(upper, 1, NULL, NULL));
    CHECK(R_Liquids_PoolAbove(swimmer, 60, NULL, NULL) == -1);
    CHECK(R_Liquids_FindPool(wedge, 1, NULL, NULL) != pool);
    CHECK(R_Liquids_FindPool(dry, 1, NULL, NULL) == -1);
    CHECK(R_Liquids_FindPool(left, NAN, NULL, NULL) == -1);

    R_Liquids_Splash(lower, 1.0f, fd.time);
    fd.time += 0.05f;
    R_Liquids_BuildQualityConfig(R_LIQUID_QUALITY_HIGH, true, &cfg);
    R_Liquids_PrepareScene(&bsp, &fd, &cfg, NULL);
    CHECK(fd.num_particles > 1 && fd.particles != &original);
    CHECK(fd.particles[0].alpha == original.alpha && fd.particles[1].origin[2] > 0);

    vec3_t mins = {128,0,-512}, maxs = {208,80,0};
    R_Liquids_AddVisibleVolume(mins, maxs, R_LIQUID_TYPE_WATER, false);
    r_liquid_banks_t banks = {0};
    int dim;
    uint32_t generation;
    for (int q = R_LIQUID_QUALITY_HIGH; q <= R_LIQUID_QUALITY_ULTRA; ++q) {
        R_Liquids_BuildQualityConfig(q, true, &cfg);
        R_Liquids_InjectRippleImpulse(dry, 24, 1);
        R_Liquids_InjectRippleImpulse(lower, 24, 1);
        R_Liquids_InjectRippleImpulse(upper, 24, 1);
        R_Liquids_InjectRippleImpulse(wedge, 24, 1);
        R_Liquids_UpdateRippleSim(&bsp, &fd, &cfg, &banks);
        CHECK(banks.info[1] == (q == R_LIQUID_QUALITY_HIGH ? 2 : 3));
        CHECK(banks.grids[0][3] == 0 && banks.grids[1][3] == 80);
        const byte *atlas = R_Liquids_GetRippleTextureData(&dim, &generation);
        CHECK(atlas && dim == cfg.ripple_grid_dim * 2 && generation != 0);
        int center = (dim / 4) * dim + dim / 4;
        CHECK(atlas[center * 4 + 2] != 128 && atlas[(center + dim / 2) * 4 + 2] != 128);
        fd.vieworg[2] += 64.0f;
        R_Liquids_UpdateRippleSim(&bsp, &fd, &cfg, &banks);
        CHECK(banks.grids[0][2] > 0 && banks.grids[1][2] > 0);
    }
    // Only the upper pool contributes to the submerged camera's column.
    fd = (refdef_t){ .time = 2.0f, .vieworg = {0,0,60}, .rdflags = RDF_UNDERWATER };
    R_Liquids_PrepareScene(&bsp, &fd, &cfg, NULL);
    CHECK(R_Liquids_Banks()->info[2] == 20 && R_Liquids_Banks()->info[3] == 1);
    r_underwater_state_t uw;
    R_Underwater_Reset();
    R_Underwater_Update(true, R_LIQUID_TYPE_WATER, 0.1f, &uw);
    CHECK(uw.inscatter[2] > uw.inscatter[0] && uw.inscatter[3] == 20);
    cfg.underwater_fx = false;
    fd.particles = NULL;
    fd.num_particles = 0;
    R_Liquids_PrepareScene(&bsp, &fd, &cfg, NULL);
    CHECK(R_Liquids_Banks()->info[3] == 0);
    R_Underwater_Update(true, R_LIQUID_TYPE_WATER, 0.1f, &uw);
    CHECK(uw.inscatter[2] == 0 && uw.inscatter[3] == 0);
    R_Underwater_Reset();
    R_Liquids_ResetMap();
    CHECK(!R_Liquids_GetRippleTextureData(&dim, NULL) && !dim);
    CHECK(R_Liquids_FindPool(lower, 1, NULL, NULL) == -1);
    // A tracked model crossing the lower pool must displace it without
    // injecting a splash or touching the overhead surface.
    entity_t actor = { .id = 3, .model = 1, .origin = {-12,0,0} };
    fd = (refdef_t){ .time = 3, .frametime = 1.0f/60, .num_entities = 1, .entities = &actor };
    R_Liquids_PrepareScene(&bsp, &fd, &cfg, NULL);
    CHECK(!R_Liquids_Banks()->info[1]);
    fd.time += .1f;
    actor.origin[0] = 12;
    R_Liquids_PrepareScene(&bsp, &fd, &cfg, NULL);
    CHECK(R_Liquids_Banks()->info[1] == 1 && R_Liquids_Banks()->grids[0][3] == 0);
    const byte *trail = R_Liquids_GetRippleTextureData(&dim, NULL);
    CHECK(trail && trail[((dim/4)*dim + dim/4 - 5)*4 + 3] > 0);

    // Stamp a rotated channel and the receiving strip of a vertical fall.
    // The fall's bottom edge abuts the lower pool only.
    R_Liquids_ResetMap();
    bsp.numfaces++;
    water.draw_flags |= SURF_FLOWING;
    water.axis[0][1] = -1;
    fd = (refdef_t){ .time = 4, .frametime = 1.0f/60 };
    R_Liquids_PrepareScene(&bsp, &fd, &cfg, NULL);
    CHECK(R_Liquids_Banks()->info[1] == 3);
    r_liquid_ripple_sim_t grid = {0};
    CHECK(R_Liquids_RippleSim_Init(&grid, 64, 256));
    R_Liquids_RippleSim_Step(&grid, NULL, lower, 0, 0);
    R_Liquids_MaskPool(R_Liquids_FindPool(lower, 1, NULL, NULL), &grid);
    CHECK(grid.drive && grid.drive[32*64+32].v < 0 && grid.drive[32*64+32].u == 0);
    CHECK(grid.drive[32*64+17].supply > 0 && grid.drive[32*64+17].u > 0);
    CHECK(!grid.drive[32*64+15].supply && grid.obstacle[32*64+15]);
    CHECK(grid.drive[32*64+17].sheet == 1);
    CHECK(R_Liquids_Banks()->sheets[1][1] == 80);
    float initial = R_Liquids_Discharge(&grid.drive[32*64+17]);
    fd.frametime = 0;
    R_Liquids_PrepareScene(&bsp, &fd, &cfg, NULL);
    CHECK(R_Liquids_Discharge(&grid.drive[32*64+17]) == initial);
    fd.frametime = 1.0f/30;
    for (int i = 0; i < 16; i++) {
        fd.time += fd.frametime;
        R_Liquids_PrepareScene(&bsp, &fd, &cfg, NULL);
    }
    CHECK(fabsf(R_Liquids_Discharge(&grid.drive[32*64+17]) - initial) > .001f);

    pool = R_Liquids_FindPool(lower, 1, NULL, NULL);
    R_Liquids_BuildVolume(&grid, NULL);
    CHECK(grid.columns && grid.volume);
    fd.entities = &actor;
    fd.num_entities = 1;
    VectorClear(actor.origin);
    R_Liquids_PrepareScene(&bsp, &fd, &cfg, mock_liquid_body);
    R_Liquids_ApplyBodies(&grid, pool);
    CHECK(grid.covered && grid.columns[32*64+32].cover == 255);
    CHECK(grid.columns[32*64+35].cover > 0 && grid.columns[35*64+32].cover == 0);
    actor.angles[1] = 90;
    R_Liquids_PrepareScene(&bsp, &fd, &cfg, mock_liquid_body);
    R_Liquids_ApplyBodies(&grid, pool);
    CHECK(grid.columns[32*64+35].cover == 0 && grid.columns[35*64+32].cover > 0);
    fd.num_entities = 0;
    R_Liquids_PrepareScene(&bsp, &fd, &cfg, mock_liquid_body);
    R_Liquids_ApplyBodies(&grid, pool);
    CHECK(!grid.covered && grid.columns[32*64+32].cover == 0);
    R_Liquids_MaskPool(R_Liquids_FindPool(upper, 1, NULL, NULL), &grid);
    CHECK(grid.drive && !grid.drive[32*64+17].supply);
    R_Liquids_RippleSim_Shutdown(&grid);
    R_Liquids_ResetMap();
    bsp.numfaces--;
    water.draw_flags = SURF_WARP;
    surfedges[0].edge = 1234;
    fd = (refdef_t){0};
    R_Liquids_BuildQualityConfig(R_LIQUID_QUALITY_HIGH, true, &cfg);
    R_Liquids_PrepareScene(&bsp, &fd, &cfg, NULL);
    CHECK(R_Liquids_FindPool(right, 1, NULL, NULL) == -1);
    CHECK(R_Liquids_FindPool(left, 1, NULL, NULL) >= 0);
    water.draw_flags |= SURF_FLOWING;
    CHECK(!R_Liquids_IsWaterfall(faces));
    faces[0].plane = &side;
    CHECK(R_Liquids_IsWaterfall(faces));
    strcpy(water.name, "redfield");
    CHECK(!R_Liquids_IsWaterfall(faces));
    R_Liquids_ResetMap();
    return 0;
}

static int mock_liquid_floor(const vec3_t p)
{
    // A shallow shelf above a second, disconnected body of water.
    if (p[0] < -40 && p[2] <= -8 && p[2] > -16)
        return CONTENTS_SOLID;
    return CONTENTS_WATER;
}

static int test_liquid_volume(void)
{
    enum { n = 64 };
    static bsp_t bsp;
    static mnode_t node;
    bsp.nodes = &node;
    r_liquid_ripple_sim_t sim = {0};
    vec3_t center = {0}, deep = {4,4,-28}, shallow = {-60,4,-22}, v;
    const float dt = 1.0f/60;
    CHECK(!R_Liquids_SampleVelocity(&sim, deep, v));
    CHECK(R_Liquids_RippleSim_Init(&sim, n, 256));
    R_Liquids_RippleSim_Step(&sim, NULL, center, 0, 0);
    mock_bsp_contents_fn = mock_liquid_floor;
    R_Liquids_BuildVolume(&sim, &bsp);
    mock_bsp_contents_fn = NULL;
    CHECK(sim.columns && sim.volume && sim.columns[32*n+17].depth == 8);
    CHECK(!R_Liquids_SampleVelocity(&sim, shallow, v));
    CHECK(R_Liquids_SampleVelocity(&sim, deep, v) && DotProduct(v,v) == 0);
    CHECK(R_Liquids_VolumeStep(&sim, dt) == 0);
    CHECK(R_Liquids_VolumeStep(&sim, NAN) == 0);
    vec3_t from = {0,4,-22};
    R_Liquids_SubmergedWake(&sim, from, deep, 14);
    CHECK(sim.active && R_Liquids_SampleVelocity(&sim, deep, v) && v[0] > 0 && v[2] < 0);
    R_Liquids_RippleSim_Step(&sim, NULL, NULL, 0, dt);
    CHECK(sim.active && R_Liquids_SampleVelocity(&sim, deep, v) && v[2] < 0);
    // A plunging stream must generate both a sinking core and a rising return flow.
    R_Liquids_BuildVolume(&sim, &bsp);
    for (int y = 30; y < 34; y++)
        for (int x = 30; x < 34; x++)
            R_Liquids_RippleSim_SetDrive(&sim, x, y, 0, 0, 8);
    for (int i = 0; i < 50; i++)
        R_Liquids_RippleSim_Step(&sim, NULL, NULL, 0, dt);
    vec3_t core = {4,4,-12};
    CHECK(R_Liquids_SampleVelocity(&sim, core, v) && v[2] < -1);
    float rising = 0;
    for (int x = 12; x < 112; x += 8) {
        vec3_t flank = {x,4,-12};
        CHECK(R_Liquids_SampleVelocity(&sim, flank, v));
        rising = max(rising, v[2]);
    }
    CHECK(rising > .01f);
    R_Liquids_RippleSim_Reset(&sim);
    CHECK(!sim.volume && !sim.columns && !sim.active);
    // Six layers at this spacing end before the rounded column limit of 7.
    CHECK(R_Liquids_RippleSim_Init(&sim, n, 33));
    R_Liquids_RippleSim_Step(&sim, NULL, center, 0, 0);
    R_Liquids_BuildVolume(&sim, NULL);
    vec3_t edge = {0,0,-6.1875f};
    CHECK(R_Liquids_SampleVelocity(&sim, edge, v));
    edge[2] = -6.9f;
    CHECK(!R_Liquids_SampleVelocity(&sim, edge, v));
    R_Liquids_RippleSim_Shutdown(&sim);
    return 0;
}

static int test_liquid_flow(void)
{
    enum { n = 64, mid = 32*n + 32 };
    r_liquid_ripple_sim_t sim = {0};
    const vec3_t center = {0,0,0}, start = {-12,0,0}, end = {12,0,0};
    const float dt = 1.0f / 60.0f;
    CHECK(R_Liquids_RippleSim_Init(&sim, n, 160));
    R_Liquids_RippleSim_Step(&sim, NULL, center, 0, 0);
    R_Liquids_RippleSim_SetDrive(&sim, n, 0, 4, 0, 0);
    R_Liquids_RippleSim_SetDrive(&sim, 4, 5, NAN, 0, 0);
    R_Liquids_RippleSim_Displace(&sim, start, end, INFINITY, 1);
    R_Liquids_RippleSim_Displace(&sim, start, start, 12, 1);
    CHECK(!sim.active && !sim.drive);

    // Moving a body exchanges volume between bow and stern. It also
    // imparts forward momentum and splits the flow around its shoulders.
    R_Liquids_RippleSim_Displace(&sim, start, end, 13, 1);
    CHECK(sim.h_curr[mid-5] < -.5f && sim.h_curr[mid+4] > .5f);
    CHECK(sim.motion[mid].u > 1);
    CHECK(sim.motion[mid+2*n].v > 0 && sim.motion[mid-2*n].v < 0);
    for (int f = 0; f < 30; f++)
        R_Liquids_RippleSim_Step(&sim, NULL, center, 0, dt);
    float volume = 0, pos = 0, neg = 0;
    for (int i = 0; i < n*n; i++) {
        volume += sim.h_curr[i];
        pos = max(pos, sim.next[i].curl);
        neg = min(neg, sim.next[i].curl);
        CHECK(isfinite(sim.motion[i].u) && isfinite(sim.motion[i].v));
    }
    CHECK(fabsf(volume) < .01f);
    CHECK(pos > .3f && neg < -.3f);
    CHECK(sim.rgba_out[mid*4 + 3] > 0);

    // A passive tracer released into a uniform current travels downstream
    // and decays. A full-height wall must block pressure, momentum and foam.
    R_Liquids_RippleSim_Reset(&sim);
    R_Liquids_RippleSim_Step(&sim, NULL, center, 0, 0);
    for (int y = 1; y < n-1; y++) {
        R_Liquids_RippleSim_SetObstacle(&sim, 48, y, true);
        for (int x = 1; x < 48; x++)
            R_Liquids_RippleSim_SetDrive(&sim, x, y, 16, 0, 0);
    }
    for (int f = 0; f < 60; f++)
        R_Liquids_RippleSim_Step(&sim, NULL, center, 0, dt);
    CHECK(sim.motion[mid].u > 10);
    for (int i = 0; i < n*n; i++)
        sim.motion[i].foam = 0;
    sim.motion[mid].foam = 1;
    for (int f = 0; f < 30; f++)
        R_Liquids_RippleSim_Step(&sim, NULL, center, 0, dt);
    float weight = 0, moment = 0;
    for (int x = 18; x < 45; x++) {
        float foam = sim.motion[32*n+x].foam;
        weight += foam;
        moment += (x-32)*foam;
    }
    CHECK(weight > .5f && weight < .9f && moment/weight > 2);
    for (int y = 1; y < n-1; y++) {
        CHECK(sim.motion[y*n+47].u == 0);
        for (int x = 48; x < n; x++) {
            int i = y*n+x;
            CHECK(!sim.h_curr[i] && !sim.motion[i].foam && !sim.motion[i].u && !sim.motion[i].v);
        }
    }
    // Scrolling preserves world-space motion. Changing floors clears it.
    const vec3_t shifted = {10,0,0};
    float u = sim.motion[mid].u;
    R_Liquids_RippleSim_Step(&sim, NULL, shifted, 0, 0);
    CHECK(sim.motion[mid-4].u == u && sim.drive[mid-4].u == 16);
    R_Liquids_RippleSim_Step(&sim, NULL, shifted, 64, 0);
    CHECK(!sim.active && !sim.drive && !sim.motion[mid-4].u);

    // Discharge adds actual depth, carries foam out of the landing zone
    // and drains when the feed is cut, including after prolonged forcing.
    for (int y = 26; y < 38; y++)
        for (int x = 10; x < 14; x++)
            R_Liquids_RippleSim_SetDrive(&sim, x, y, 14, 0, 7);
    for (int f = 0; f < 240; f++)
        R_Liquids_RippleSim_Step(&sim, NULL, shifted, 64, dt);
    float stored = 0;
    for (int i = 0; i < n*n; i++) {
        CHECK(isfinite(sim.h_curr[i]) && fabsf(sim.h_curr[i]) <= 2.4f);
        CHECK(sim.motion[i].foam >= 0 && sim.motion[i].foam <= 1);
        stored += sim.h_curr[i];
    }
    CHECK(stored > 10 && sim.motion[32*n+14].foam > .02f);
    sim.flow_scale = 0;
    for (int f = 0; f < 240; f++)
        R_Liquids_RippleSim_Step(&sim, NULL, shifted, 64, dt);
    float drained = 0;
    for (int i = 0; i < n*n; i++)
        drained += sim.h_curr[i];
    CHECK(fabsf(drained) < stored*.1f);
    R_Liquids_RippleSim_Shutdown(&sim);
    return 0;
}

static int test_liquid_ripple_timing(void)
{
    const vec3_t center = { 0.0f, 0.0f, 32.0f };
    const int rates[] = { 60, 30, 144, 240 };
    r_liquid_ripple_sim_t sim = { 0 };
    byte reference[64 * 64 * 4];
    CHECK(!R_Liquids_RippleSim_Init(&sim, 64, NAN));
    CHECK(R_Liquids_RippleSim_Init(&sim, 64, 256.0f));
    for (size_t i = 0; i < q_countof(rates); ++i) {
        R_Liquids_RippleSim_Reset(&sim);
        R_Liquids_RippleSim_Step(&sim, NULL, center, 32.0f, 0.0f);
        uint32_t initial = sim.generation;
        R_Liquids_RippleSim_Inject(&sim, center, 18.0f, 1.0f);
        for (int f = 0; f < rates[i] / 2; ++f)
            R_Liquids_RippleSim_Step(&sim, NULL, center, 32.0f, 1.0f / rates[i]);
        CHECK(sim.active);
        CHECK(sim.generation > initial && sim.generation - initial <= 31);
        if (i == 0)
            memcpy(reference, sim.rgba_out, sizeof(reference));
        else
            CHECK(memcmp(reference, sim.rgba_out, sizeof(reference)) == 0);
    }

    // Pauses and sub-tick frames must neither propagate nor re-upload waves.
    uint32_t gen = sim.generation;
    R_Liquids_RippleSim_Step(&sim, NULL, center, 32.0f, 0.0f);
    R_Liquids_RippleSim_Step(&sim, NULL, center, 32.0f, NAN);
    R_Liquids_RippleSim_Step(&sim, NULL, center, 32.0f, 0.002f);
    CHECK(sim.generation == gen);
    CHECK(memcmp(reference, sim.rgba_out, sizeof(reference)) == 0);
    // A real edit is visible on the very next draw, even before another tick.
    R_Liquids_RippleSim_Inject(&sim, center, 16.0f, 0.8f);
    R_Liquids_RippleSim_Step(&sim, NULL, center, 32.0f, 0.002f);
    CHECK(sim.generation == gen + 1);
    CHECK(memcmp(reference, sim.rgba_out, sizeof(reference)) != 0);

    // A vertically stacked pool must start with flat water, including the
    // foam channel. The resting grid should then stay asleep.
    R_Liquids_RippleSim_Step(&sim, NULL, center, 128.0f, 0.0f);
    CHECK(!sim.active && sim.water_z == 128.0f);
    for (size_t i = 0; i < sizeof(reference); ++i)
        CHECK(sim.rgba_out[i] == (i % 4 == 3 ? 0 : 128));
    gen = sim.generation;
    const vec3_t bad = { NAN, 1.0f, 0.0f };
    R_Liquids_RippleSim_Inject(&sim, bad, 18.0f, 1.0f);
    R_Liquids_RippleSim_Inject(&sim, center, INFINITY, 1.0f);
    R_Liquids_RippleSim_Step(&sim, NULL, bad, 128.0f, 1.0f);
    R_Liquids_RippleSim_Step(&sim, NULL, center, 128.0f, 1.0f);
    CHECK(!sim.active && sim.generation == gen);
    R_Liquids_RippleSim_Shutdown(&sim);
    return 0;
}

static int test_enhanced_liquids_and_refraction(void)
{
    /* 1. Tiered r_liquid_quality (0..4) feature derivation contract */
    r_liquid_config_t c0, c1, c2, c3, c4;
    R_Liquids_BuildQualityConfig(0, true, &c0);
    R_Liquids_BuildQualityConfig(1, true, &c1);
    R_Liquids_BuildQualityConfig(2, true, &c2);
    R_Liquids_BuildQualityConfig(3, true, &c3);
    R_Liquids_BuildQualityConfig(4, true, &c4);

    /* Classic (0): vanilla SURF_WARP, zero refraction/extra passes */
    CHECK(c0.quality == R_LIQUID_QUALITY_CLASSIC);
    CHECK(!c0.refraction_enabled);
    CHECK(!c0.enhanced_liquid);
    CHECK(c0.wave_octaves == 0);
    CHECK(c0.refract_mip_levels == 0);
    CHECK(!c0.ibl_enabled && !c0.ssr_enabled && !c0.planar_reflect);
    CHECK(!c0.waves_3d_enabled && !c0.ripples_enabled);
    CHECK(!c0.forward_caustics && !c0.deferred_caustics && !c0.underwater_fx && !c0.lava_heat_haze);
    CHECK(!R_Liquids_ConfigRefractionActive(&c0));

    /* Low (1): mip-0 refraction, 2-octave normal-map waves, IBL, no foam/GGX/3D */
    CHECK(c1.quality == R_LIQUID_QUALITY_LOW);
    CHECK(c1.refraction_enabled && c1.enhanced_liquid);
    CHECK(c1.refract_mip_levels == 1 && c1.wave_octaves == 2);
    CHECK(c1.ibl_enabled && !c1.ssr_enabled && !c1.planar_reflect);
    CHECK(!c1.ggx_specular && !c1.foam_enabled && !c1.lava_dual_flow && !c1.lava_heat_haze);
    CHECK(!c1.waves_3d_enabled && !c1.ripples_enabled);
    CHECK(!c1.forward_caustics && !c1.deferred_caustics);
    CHECK(R_Liquids_ConfigRefractionActive(&c1));

    /* Medium (2): 5-mip refraction, 4-octave waves, GGX, cellular foam, Vlachos lava,
     * slime mud, forward caustics, smooth underwater FX */
    CHECK(c2.quality == R_LIQUID_QUALITY_MEDIUM);
    CHECK(c2.refract_mip_levels == R_LIQUID_REFRACT_MIP_LEVELS);
    CHECK(c2.wave_octaves == 4);
    CHECK(c2.ggx_specular && c2.foam_enabled && !c2.foam_4cell_normals);
    CHECK(c2.lava_dual_flow && c2.lava_bloom && c2.lava_heat_haze);
    CHECK(c2.slime_mud_enabled && !c2.slime_mud_2layer);
    CHECK(c2.forward_caustics && !c2.deferred_caustics && c2.underwater_fx);
    CHECK(!c2.waves_3d_enabled && !c2.ssr_enabled && !c2.planar_reflect);
    CHECK(!c2.ripples_enabled && c2.ripple_grid_dim == 0);

    /* High (3): Medium + 3D vertex waves, 4-cell foam normals, SSR + planar + IBL,
     * 128x128 2D wave-equation ripples */
    CHECK(c3.quality == R_LIQUID_QUALITY_HIGH);
    CHECK(c3.waves_3d_enabled && c3.foam_4cell_normals);
    CHECK(c3.ibl_enabled && c3.ssr_enabled && c3.planar_reflect);
    CHECK(c3.ripples_enabled && c3.ripple_grid_dim == R_LIQUID_RIPPLE_DIM_HIGH);
    CHECK(!c3.ambient_flow_splashes && c3.forward_caustics && !c3.deferred_caustics);

    /* Ultra (4): High + 256x256 ripples with ambient splashes, deferred screen-space
     * underwater caustics, 2-layer parallax acid mud */
    CHECK(c4.quality == R_LIQUID_QUALITY_ULTRA);
    CHECK(c4.ripples_enabled && c4.ripple_grid_dim == R_LIQUID_RIPPLE_DIM_ULTRA);
    CHECK(c4.ambient_flow_splashes && c4.slime_mud_2layer);
    CHECK(!c4.forward_caustics && c4.deferred_caustics);

    /* Legacy refraction kill-switch / NULL guard */
    r_liquid_config_t off_cfg = c3;
    off_cfg.refraction_enabled = false;
    CHECK(!R_Liquids_ConfigRefractionActive(&off_cfg));
    off_cfg = c3;
    off_cfg.refraction_strength = 0.0f;
    CHECK(!R_Liquids_ConfigRefractionActive(&off_cfg));
    off_cfg = c3;
    off_cfg.legacy_refraction = 0.0f;
    CHECK(!R_Liquids_ConfigRefractionActive(&off_cfg));
    CHECK(!R_Liquids_ConfigRefractionActive(NULL));

    /* 2. BSP liquid lightmap eligibility (classic Q2 shielded vs Q2RE/N64/relit/BSPX) */
    CHECK(!R_Liquids_MapSupportsLightmaps(NULL, 0));
    CHECK(!R_Liquids_FaceAllowsLightmap(NULL, 0, SURF_WARP));

    bsp_t bsp;
    memset(&bsp, 0, sizeof(bsp));
    CHECK(!R_Liquids_MapSupportsLightmaps(&bsp, 0));
    CHECK(!R_Liquids_FaceAllowsLightmap(&bsp, 0, SURF_WARP));
    CHECK(!R_Liquids_FaceAllowsLightmap(&bsp, 0, SURF_WARP | SURF_TRANS33));
    CHECK(R_Liquids_FaceAllowsLightmap(&bsp, 0, 0));
    CHECK(!R_Liquids_FaceAllowsLightmap(&bsp, 0, SURF_SKY));

    bsp.lm_decoupled = true;
    CHECK(R_Liquids_MapSupportsLightmaps(&bsp, 0));
    CHECK(R_Liquids_FaceAllowsLightmap(&bsp, 0, SURF_WARP));
    CHECK(R_Liquids_FaceAllowsLightmap(&bsp, 0, SURF_WARP | SURF_TRANS33));
    CHECK(!R_Liquids_FaceAllowsLightmap(&bsp, 0, SURF_SKY));
    CHECK(!R_Liquids_FaceAllowsLightmap(&bsp, 0, SURF_NODRAW));

    bsp.lm_decoupled = false;
    CHECK(!R_Liquids_MapSupportsLightmaps(&bsp, 12));
    CHECK(R_Liquids_MapSupportsLightmaps(&bsp, 120));
    CHECK(R_Liquids_FaceAllowsLightmap(&bsp, 120, SURF_WARP));
    int relight_sentinel = 1;
    bsp.relight = (void *)&relight_sentinel;
    CHECK(R_Liquids_MapSupportsLightmaps(&bsp, 0));
    CHECK(R_Liquids_FaceAllowsLightmap(&bsp, 0, SURF_WARP));
    bsp.relight = NULL;
    bsp.has_bspx = true;
    CHECK(R_Liquids_MapSupportsLightmaps(&bsp, 0));
    CHECK(R_Liquids_FaceAllowsLightmap(&bsp, 0, SURF_WARP));

    /* 3. 5-material texture classification (water / slime / lava / blood / teleporter) */
    CHECK(R_Liquids_ClassifyTextureName(NULL) == R_LIQUID_TYPE_WATER);
    CHECK(R_Liquids_ClassifyTextureName("") == R_LIQUID_TYPE_WATER);
    CHECK(R_Liquids_ClassifyTextureName("e1u1/water1") == R_LIQUID_TYPE_WATER);
    CHECK(R_Liquids_ClassifyTextureName("e1u1/slime1") == R_LIQUID_TYPE_SLIME);
    CHECK(R_Liquids_ClassifyTextureName("e2u3/sewer1") == R_LIQUID_TYPE_SLIME);
    CHECK(R_Liquids_ClassifyTextureName("toxic_pool_acid") == R_LIQUID_TYPE_SLIME);
    CHECK(R_Liquids_ClassifyTextureName("base/nukage3") == R_LIQUID_TYPE_SLIME);
    CHECK(R_Liquids_ClassifyTextureName("e3u1/lava1") == R_LIQUID_TYPE_LAVA);
    CHECK(R_Liquids_ClassifyTextureName("magma_molten") == R_LIQUID_TYPE_LAVA);
    CHECK(R_Liquids_ClassifyTextureName("gothic/blood_pool") == R_LIQUID_TYPE_BLOOD);
    CHECK(R_Liquids_ClassifyTextureName("*teleport") == R_LIQUID_TYPE_TELEPORTER);
    CHECK(R_Liquids_ClassifyTextureName("e1u1/tele_pad") == R_LIQUID_TYPE_TELEPORTER);
    CHECK_NEAR(R_Liquids_KindToShaderFloat(R_LIQUID_TYPE_WATER), 0.0, 1e-6);
    CHECK_NEAR(R_Liquids_KindToShaderFloat(R_LIQUID_TYPE_SLIME), 1.0, 1e-6);
    CHECK_NEAR(R_Liquids_KindToShaderFloat(R_LIQUID_TYPE_LAVA), 2.0, 1e-6);
    CHECK_NEAR(R_Liquids_KindToShaderFloat(R_LIQUID_TYPE_BLOOD), 3.0, 1e-6);
    CHECK_NEAR(R_Liquids_KindToShaderFloat(R_LIQUID_TYPE_TELEPORTER), 4.0, 1e-6);

    /* 4. Half-texel viewport UV clamp bounds (Vulkan top-left vs OpenGL bottom-left) */
    vec4_t b_vk, b_gl, b_bad;
    R_Liquids_ComputeViewBounds(1280, 720, 100, 50, 640, 360, false, b_vk);
    R_Liquids_ComputeViewBounds(1280, 720, 100, 50, 640, 360, true, b_gl);
    CHECK_NEAR(b_vk[0], 100.5 / 1280.0, 1e-5);
    CHECK_NEAR(b_vk[1], 50.5 / 720.0, 1e-5);
    CHECK_NEAR(b_vk[2], 739.5 / 1280.0, 1e-5);
    CHECK_NEAR(b_vk[3], 409.5 / 720.0, 1e-5);
    CHECK_NEAR(b_gl[0], 100.5 / 1280.0, 1e-5);
    CHECK_NEAR(b_gl[1], 310.5 / 720.0, 1e-5);
    CHECK_NEAR(b_gl[2], 739.5 / 1280.0, 1e-5);
    CHECK_NEAR(b_gl[3], 669.5 / 720.0, 1e-5);
    R_Liquids_ComputeViewBounds(0, 0, 0, 0, 0, 0, false, b_bad);
    CHECK_NEAR(b_bad[0], 0.0, 1e-6);
    CHECK_NEAR(b_bad[2], 1.0, 1e-6);

    /* 5. Uniform packing across quality tiers (5-mip LOD, 3D waves, SSR/IBL, z_near/z_far) */
    refdef_t fd;
    memset(&fd, 0, sizeof(fd));
    fd.time = 12.5f;
    fd.fov_x = 90.0f;
    fd.fov_y = 60.0f;
    VectorSet(fd.viewangles, 0.0f, 0.0f, 0.0f);

    r_liquid_uniforms_t u0, u1, u2, u3, u4, u_ref;
    R_Liquids_PackUniformsFromConfig(&c0, &fd, 1.0f, 1280, 720, 0, 0, 1280, 720,
                                     false, true, 4.0f, 4096.0f, &u0);
    R_Liquids_PackUniformsFromConfig(&c1, &fd, 1.0f, 1280, 720, 0, 0, 1280, 720,
                                     false, true, 4.0f, 4096.0f, &u1);
    R_Liquids_PackUniformsFromConfig(&c2, &fd, 1.0f, 1280, 720, 0, 0, 1280, 720,
                                     false, true, 4.0f, 4096.0f, &u2);
    R_Liquids_PackUniformsFromConfig(&c3, &fd, 1.0f, 1280, 720, 0, 0, 1280, 720,
                                     false, true, 4.0f, 4096.0f, &u3);
    R_Liquids_PackUniformsFromConfig(&c4, &fd, 1.0f, 1280, 720, 0, 0, 1280, 720,
                                     false, true, 4.0f, 4096.0f, &u4);
    R_Liquids_PackUniformsFromConfig(&c3, &fd, -1.0f, 1280, 720, 0, 0, 1280, 720,
                                     false, true, 4.0f, 4096.0f, &u_ref);

    /* Classic disables world displacement & extra features */
    CHECK_NEAR(u0.wave[1], 0.0, 1e-6);
    CHECK_NEAR(u0.optics[3], 0.0, 1e-6);
    CHECK_NEAR(u0.view_right[3], 0.0, 1e-6);
    CHECK_NEAR(u0.view_up[3], 0.0, 1e-6);

    /* Low enables mip-0 refraction + IBL, no foam/3D waves/SSR */
    CHECK_NEAR(u1.wave[1], R_LIQUIDS_BASE_AMPLITUDE_WORLD, 1e-5);
    CHECK_NEAR(u1.optics[3], 1.0, 1e-6);
    CHECK_NEAR(u1.view_up[3], 0.0, 1e-6);   /* max mip LOD = 0 */
    CHECK_NEAR(u1.surface[0], 0.0, 1e-6);   /* foam off */
    CHECK_NEAR(u1.view_right[3], 0.0, 1e-6);
    CHECK_NEAR(u1.aux_params[3], 1.0, 1e-6); /* Fresnel strength */
    CHECK(u1.aux_params[2] < 0.5f);         /* SSR off */
    c1.fresnel_strength = 0.35f;
    R_Liquids_PackUniformsFromConfig(&c1, &fd, 1.0f, 1280, 720, 0, 0, 1280, 720,
                                     false, true, 4.0f, 4096.0f, &u1);
    CHECK_NEAR(u1.aux_params[3], 0.35, 1e-6);

    /* Medium enables 5-mip refraction (max LOD 4.0), cellular foam, forward caustics */
    CHECK_NEAR(u2.optics[3], 2.0, 1e-6);
    CHECK_NEAR(u2.view_up[3], 4.0, 1e-6);
    CHECK(u2.surface[0] > 0.5f);
    CHECK(u2.aux_params[1] > 0.5f);         /* forward caustics on */
    CHECK(u2.texel_info[3] < 0.5f);         /* 4-cell foam off */
    CHECK_NEAR(u2.view_right[3], 0.0, 1e-6);/* 3D waves off */

    /* High enables 3D vertex waves, SSR, planar reflect, 4-cell foam normals */
    CHECK_NEAR(u3.wave[0], 12.5, 1e-5);
    CHECK_NEAR(u3.optics[0], R_LIQUIDS_MAX_SCREEN_OFFSET, 1e-5);
    CHECK_NEAR(u3.optics[1], R_LIQUIDS_DEFAULT_DISPERSION, 1e-5);
    CHECK_NEAR(u3.optics[2], R_LIQUIDS_DEFAULT_ABSORPTION, 1e-5);
    CHECK_NEAR(u3.optics[3], 3.0, 1e-6);
    CHECK_NEAR(u3.surface[2], 0.5, 1e-4);
    CHECK_NEAR(u3.surface[3], 0.866025, 1e-3);
    CHECK_NEAR(u3.flags[0], 1.0, 1e-6);
    CHECK_NEAR(u3.flags[1], 1.0, 1e-6);
    CHECK_NEAR(u3.flags[2], 4096.0, 1e-4);
    CHECK_NEAR(u3.aux_params[0], 4.0, 1e-4);
    CHECK_NEAR(u3.view_right[1], -1.0, 1e-5);
    CHECK_NEAR(u3.view_right[3], R_LIQUIDS_BASE_WAVE_HEIGHT_WORLD, 1e-5);
    CHECK_NEAR(u3.view_up[2], 1.0, 1e-5);
    CHECK_NEAR(u3.view_up[3], 4.0, 1e-6);
    CHECK(u3.aux_params[2] > 0.5f);         /* SSR on */
    CHECK(u3.texel_info[2] > 0.5f);         /* planar reflect on */
    CHECK(u3.texel_info[3] > 0.5f);         /* 4-cell foam on */
    CHECK_NEAR(u3.texel_info[0], 1.0 / 1280.0, 1e-6);
    CHECK_NEAR(u3.texel_info[1], 1.0 / 720.0, 1e-6);
    /* Reflected view flips camera right axis */
    CHECK_NEAR(u_ref.view_right[1], 1.0, 1e-5);

    /* Ultra turns off forward caustics (deferred screen-space pass takes over) */
    CHECK_NEAR(u4.optics[3], 4.0, 1e-6);
    CHECK_NEAR(u4.aux_params[1], 0.0, 1e-6);

    /* 6. Deterministic 4-layer procedural liquid texture atlas */
    {
        const int dim = 64;
        size_t sz = (size_t)dim * (size_t)dim * R_LIQUID_ATLAS_LAYERS * 4u;
        byte *a1 = (byte *)calloc(sz, 1);
        byte *a2 = (byte *)calloc(sz, 1);
        CHECK(a1 && a2);
        CHECK(!R_Liquids_BuildProceduralAtlas(NULL, dim, R_LIQUID_ATLAS_LAYERS));
        CHECK(!R_Liquids_BuildProceduralAtlas(a1, dim, R_LIQUID_ATLAS_LAYERS - 1));
        CHECK(!R_Liquids_BuildProceduralAtlas(a1, 8, R_LIQUID_ATLAS_LAYERS));
        CHECK(R_Liquids_BuildProceduralAtlas(a1, dim, R_LIQUID_ATLAS_LAYERS));
        CHECK(R_Liquids_BuildProceduralAtlas(a2, dim, R_LIQUID_ATLAS_LAYERS));
        CHECK(memcmp(a1, a2, sz) == 0); /* strictly deterministic */

        /* Verify every layer has meaningful variation (not constant / zero) */
        size_t layer_bytes = (size_t)dim * (size_t)dim * 4u;
        for (int layer = 0; layer < R_LIQUID_ATLAS_LAYERS; ++layer) {
            const byte *lp = a1 + (size_t)layer * layer_bytes;
            int min_r = 255, max_r = 0, min_g = 255, max_g = 0;
            for (int p = 0; p < dim * dim; ++p) {
                int r = lp[p * 4 + 0];
                int g = lp[p * 4 + 1];
                if (r < min_r) min_r = r;
                if (r > max_r) max_r = r;
                if (g < min_g) min_g = g;
                if (g > max_g) max_g = g;
            }
            CHECK((max_r - min_r) >= 24);
            CHECK((max_g - min_g) >= 24);
        }
        free(a1);
        free(a2);
    }

    /* 7. Shallow-water solver (propagation, stability & wall clamp) */
    {
        r_liquid_ripple_sim_t sim;
        memset(&sim, 0, sizeof(sim));
        CHECK(R_Liquids_RippleSim_Init(&sim, 64, 256.0f));
        vec3_t center = { 0.0f, 0.0f, 16.0f };
        R_Liquids_RippleSim_Step(&sim, NULL, center, 16.0f, 0.016f);

        /* Place a solid obstacle strip on the +X side of center */
        for (int y = 0; y < 64; ++y) {
            R_Liquids_RippleSim_SetObstacle(&sim, 36, y, true);
        }

        /* Inject a radial impulse at world origin (grid cell ~32,32) */
        R_Liquids_RippleSim_Inject(&sim, center, 16.0f, 1.0f);

        /* Advance 40 frames and assert propagation, stability (bounded, no NaN), and wall clamp */
        float peak_away = 0.0f;
        for (int f = 0; f < 40; ++f) {
            R_Liquids_RippleSim_Step(&sim, NULL, center, 16.0f, 0.016f);
            for (int y = 0; y < 64; ++y) {
                /* Obstacle column MUST stay clamped to 0 */
                CHECK(fabsf(sim.h_curr[y * 64 + 36]) < 1e-6f);
            }
            float away_h = fabsf(sim.h_curr[32 * 64 + 26]);
            if (away_h > peak_away)
                peak_away = away_h;
        }
        CHECK(peak_away > 0.01f); /* wave propagated outward from origin to x=26 */
        for (int i = 0; i < 64 * 64; ++i) {
            CHECK(isfinite(sim.h_curr[i]));
            CHECK(fabsf(sim.h_curr[i]) <= 2.5f);
        }

        /* Scrolling snaps by integer texels cleanly without divergence */
        vec3_t shifted = { 64.0f, 32.0f, 16.0f };
        R_Liquids_RippleSim_Step(&sim, NULL, shifted, 16.0f, 0.016f);
        vec4_t grid_u;
        R_Liquids_RippleSim_GetUniform(&sim, grid_u);
        CHECK_NEAR(grid_u[2], 1.0 / 256.0, 1e-6);
        CHECK(grid_u[3] > 0.5f);

        R_Liquids_RippleSim_Shutdown(&sim);
    }

    /* 8. Visible liquid volume tracking & 4x4 matrix inverse for deferred caustics */
    {
        R_Liquids_BeginFrameVolumes();
        int vc = -1;
        CHECK(R_Liquids_GetVisibleVolumes(&vc) != NULL && vc == 0);
        vec3_t mn = { -128.0f, -64.0f, -32.0f };
        vec3_t mx = {  128.0f,  64.0f,  16.0f };
        R_Liquids_AddVisibleVolume(mn, mx, R_LIQUID_TYPE_WATER, false);
        const r_liquid_volume_t *vols = R_Liquids_GetVisibleVolumes(&vc);
        CHECK(vc == 1 && vols[0].type == R_LIQUID_TYPE_WATER);
        CHECK_NEAR(vols[0].maxs[2], 16.0, 1e-5);
        CHECK(vols[0].mins[2] < vols[0].maxs[2] && vols[0].mins[2] > vols[0].maxs[2] - 256.0f);

        /* Adjacent coplanar water face within 16u merges; separate pool across a 32u dry walkway does not */
        vec3_t adj_mn = { 136.0f, -64.0f, -32.0f };
        vec3_t adj_mx = { 200.0f,  64.0f,  16.0f };
        R_Liquids_AddVisibleVolume(adj_mn, adj_mx, R_LIQUID_TYPE_WATER, false);
        vols = R_Liquids_GetVisibleVolumes(&vc);
        CHECK(vc == 1 && vols[0].maxs[0] >= 200.0f - 1e-4f);

        vec3_t sep_mn = { 232.0f, -64.0f, -32.0f };
        vec3_t sep_mx = { 320.0f,  64.0f,  16.0f };
        R_Liquids_AddVisibleVolume(sep_mn, sep_mx, R_LIQUID_TYPE_WATER, false);
        vols = R_Liquids_GetVisibleVolumes(&vc);
        CHECK(vc == 2);

        /* Invert an affine+perspective matrix and verify M * M^-1 == I */
        float m[16] = {
            1.5f, 0.0f,  0.0f,  0.0f,
            0.0f, 2.0f,  0.0f,  0.0f,
            0.0f, 0.0f, -1.01f, -1.0f,
            3.0f, -4.0f, -8.0f,  0.0f
        };
        float inv[16];
        CHECK(R_Liquids_InvertMat4(m, inv));
        for (int c = 0; c < 4; ++c) {
            for (int r = 0; r < 4; ++r) {
                float sum = 0.0f;
                for (int k = 0; k < 4; ++k)
                    sum += m[k * 4 + r] * inv[c * 4 + k];
                CHECK_NEAR(sum, (r == c) ? 1.0 : 0.0, 1e-4);
            }
        }
    }

    /* 9. Camera splash & wading wake ripple emitter */
    R_Liquids_ResetMap();
    R_LiquidRipples_Clear();
    vec3_t p0 = { 0.0f, 0.0f, 32.0f };
    vec3_t p1 = { 40.0f, 0.0f, 32.0f };
    vec3_t p_tele = { 500.0f, 0.0f, 32.0f };
    r_liquid_ripple_uniforms_t ru;

    R_Liquids_UpdateCameraRipplesState(p0, false, false, 1.0f);
    R_LiquidRipples_PackUniforms(p0, 1.0f, &ru);
    CHECK(ru.params[0][3] < 0.5f);

    /* Submerging emits a splash ripple */
    R_Liquids_UpdateCameraRipplesState(p0, true, true, 1.1f);
    R_LiquidRipples_PackUniforms(p0, 1.15f, &ru);
    CHECK(ru.params[0][3] > 0.5f);

    /* Exiting surface (wading waist-deep) emits exit splash */
    R_LiquidRipples_Clear();
    R_Liquids_UpdateCameraRipplesState(p0, false, true, 1.4f);
    R_LiquidRipples_PackUniforms(p0, 1.42f, &ru);
    CHECK(ru.params[0][3] > 0.5f);

    /* Wading displaces the entire path, independently of entry rings. */
    R_LiquidRipples_Clear();
    R_Liquids_ResetRippleSim();
    vec3_t pool_min = {-64,-64,-32}, pool_max = {64,64,12};
    R_Liquids_AddVisibleVolume(pool_min, pool_max, R_LIQUID_TYPE_WATER, false);
    R_Liquids_UpdateCameraRipplesState(p1, false, true, 1.7f);
    r_liquid_banks_t wake = {0};
    refdef_t wader = { .time = 1.7f, .frametime = 1.0f / 60.0f };
    R_Liquids_UpdateRippleSim(NULL, &wader, &c4, &wake);
    CHECK(wake.info[1] == 1);
    int wake_dim;
    const byte *wake_pixels = R_Liquids_GetRippleTextureData(&wake_dim, NULL);
    int wake_mid = (wake_dim/4)*wake_dim + wake_dim/4 - 8;
    CHECK(wake_pixels && wake_pixels[wake_mid*4 + 3] > 0);
    R_LiquidRipples_PackUniforms(p1, 1.72f, &ru);
    CHECK(ru.params[0][3] < 0.5f);

    /* Teleport > 256 units does not emit a wake ripple */
    R_LiquidRipples_Clear();
    R_Liquids_UpdateCameraRipplesState(p_tele, false, true, 2.2f);
    R_LiquidRipples_PackUniforms(p_tele, 2.22f, &ru);
    CHECK(ru.params[0][3] < 0.5f);

    /* 10. Horizontal SURF_WARP subdivision & shoreline pinning for 3D vertex waves */
    {
        vec3_t pool_quad[4] = {
            { 0.0f,   0.0f,   16.0f },
            { 128.0f, 0.0f,   16.0f },
            { 128.0f, 128.0f, 16.0f },
            { 0.0f,   128.0f, 16.0f },
        };
        vec3_t up_n = { 0.0f, 0.0f, 1.0f };
        r_liquid_subdiv_mesh_t mesh;
        memset(&mesh, 0, sizeof(mesh));
        CHECK(R_Liquids_SubdividePoly(pool_quad, 4, up_n, NULL, false, &mesh));
        CHECK(mesh.num_verts >= 25u);
        CHECK(mesh.num_indices >= 96u);
        CHECK(mesh.num_indices % 3u == 0u);
        bool saw_pinned_edge = false;
        bool saw_interior_wave = false;
        for (uint32_t v = 0; v < mesh.num_verts; ++v) {
            CHECK(mesh.verts[v].wave_weight >= 0.0f && mesh.verts[v].wave_weight <= 1.0f);
            float ex = min(mesh.verts[v].pos[0], 128.0f - mesh.verts[v].pos[0]);
            float ey = min(mesh.verts[v].pos[1], 128.0f - mesh.verts[v].pos[1]);
            if (ex < 0.5f || ey < 0.5f) {
                CHECK_NEAR(mesh.verts[v].wave_weight, 0.0, 1e-5);
                saw_pinned_edge = true;
            }
            if (fabsf(mesh.verts[v].pos[0] - 64.0f) < 1.0f &&
                fabsf(mesh.verts[v].pos[1] - 64.0f) < 1.0f) {
                CHECK(mesh.verts[v].wave_weight > 0.9f);
                saw_interior_wave = true;
            }
        }
        CHECK(saw_pinned_edge);
        CHECK(saw_interior_wave);
        R_Liquids_FreeSubdivMesh(&mesh);
        CHECK(mesh.verts == NULL && mesh.indices == NULL && mesh.num_verts == 0);

        /* Only the falling-sheet path accepts vertical faces. */
        vec3_t wall_quad[4] = {
            { 0.0f, 0.0f, 0.0f },
            { 128.0f, 0.0f, 0.0f },
            { 128.0f, 0.0f, 128.0f },
            { 0.0f, 0.0f, 128.0f },
        };
        vec3_t wall_n = { 0.0f, 1.0f, 0.0f };
        CHECK(!R_Liquids_SubdividePoly(wall_quad, 4, wall_n, NULL, false, &mesh));
        CHECK(R_Liquids_SubdivideFall(wall_quad, 4, wall_n, &mesh));
        for (int i = 0; i < 4; i++)
            CHECK(VectorCompare(wall_quad[i], mesh.verts[i].pos) && mesh.verts[i].wave_weight == 0);
        for (uint32_t i = 0; i < mesh.num_indices; i++)
            CHECK(mesh.indices[i] >= 4 && mesh.indices[i] < mesh.num_verts);
        saw_interior_wave = false;
        for (uint32_t i = 0; i < mesh.num_verts; ++i) {
            const float *p = mesh.verts[i].pos;
            CHECK_NEAR(p[1], 0, 1e-5);
            if (p[0] == 0 || p[2] == 0 || p[0] == 128 || p[2] == 128)
                CHECK(mesh.verts[i].wave_weight == 0);
            saw_interior_wave |= mesh.verts[i].wave_weight > .9f;
        }
        CHECK(saw_interior_wave);
        R_Liquids_FreeSubdivMesh(&mesh);

        vec3_t tiny_quad[4] = {
            { 0.0f, 0.0f, 0.0f },
            { 12.0f, 0.0f, 0.0f },
            { 12.0f, 12.0f, 0.0f },
            { 0.0f, 12.0f, 0.0f },
        };
        CHECK(!R_Liquids_SubdividePoly(tiny_quad, 4, up_n, NULL, false, &mesh));
    }

    /* 11. Q2REX underwater strip-wave warp parameters & kill-switches */
    {
        r_liquid_uw_warp_t uw;
        R_Liquids_ComputeUnderwaterWarp(true, false, 240, 6.0f, 80.0f, 3, 1280, 720, &uw);
        CHECK(uw.enabled);
        CHECK(uw.amp_x > 0.001f && uw.amp_x <= 0.045f);
        CHECK(uw.amp_y > 0.0005f && uw.amp_y < uw.amp_x);
        CHECK(uw.phase_x > 1.0f && uw.phase_y > 1.0f);
        CHECK(uw.speed_rad > 0.5f);

        R_Liquids_ComputeUnderwaterWarp(true, true, 240, 6.0f, 80.0f, 3, 1280, 720, &uw);
        CHECK(!uw.enabled);

        R_Liquids_ComputeUnderwaterWarp(false, false, 240, 6.0f, 80.0f, 3, 1280, 720, &uw);
        CHECK(!uw.enabled);

        R_Liquids_ComputeUnderwaterWarp(true, false, 240, 0.0f, 80.0f, 3, 1280, 720, &uw);
        CHECK(!uw.enabled);
    }

    /* 12. BSP-clipped volumetric lava heat haze plume map & solid-geometry blocking */
    {
        /* Mock world (mock_lava_room_contents):
         *  - Lava pit in [0..160] x [0..160], surface at z = 0 (CONTENTS_LAVA for z < 0)
         *  - Solid pillar standing in lava at x in [24..56], y in [24..56], z >= 0
         *  - Solid bridge overhanging right half x >= 96 at z in [44..64]
         *  - Open air above left half x < 96 (outside pillar) up to full plume height
         */
        bsp_t haze_bsp;
        mnode_t haze_root;
        memset(&haze_bsp, 0, sizeof(haze_bsp));
        memset(&haze_root, 0, sizeof(haze_root));
        haze_bsp.nodes = &haze_root;

        r_liquid_volume_t lava_vol;
        memset(&lava_vol, 0, sizeof(lava_vol));
        VectorSet(lava_vol.mins, 0.0f, 0.0f, -64.0f);
        VectorSet(lava_vol.maxs, 160.0f, 160.0f, 0.0f);
        lava_vol.type = R_LIQUID_TYPE_LAVA;

        vec3_t cam = { 80.0f, -64.0f, 64.0f };
        r_liquid_haze_map_t hmap;
        memset(&hmap, 0, sizeof(hmap));

        mock_bsp_contents_fn = mock_lava_room_contents;
        CHECK(R_Liquids_BuildLavaHazeMap(&haze_bsp, &lava_vol, 1, cam, &hmap));
        CHECK(hmap.valid && hmap.dim == R_LIQUID_HAZE_GRID_DIM);
        CHECK(hmap.generation == 1u);

        /* Identical query hits cache without rebuilding */
        CHECK(R_Liquids_BuildLavaHazeMap(&haze_bsp, &lava_vol, 1, cam, &hmap));
        CHECK(hmap.generation == 1u);

        const float inv_wx = 1.0f / hmap.world_size_x;
        const float inv_wy = 1.0f / hmap.world_size_y;
        /* Open air cell (x=40, y=120): full unblocked plume height */
        int ox = Q_clip((int)floorf((40.0f - hmap.grid_min_x) * inv_wx * hmap.dim), 0, hmap.dim - 1);
        int oy = Q_clip((int)floorf((120.0f - hmap.grid_min_y) * inv_wy * hmap.dim), 0, hmap.dim - 1);
        const byte *open_px = &hmap.rgba[(oy * hmap.dim + ox) * 4];
        CHECK(open_px[3] == 255u);
        CHECK(open_px[1] >= 250u); /* full max_height */

        /* Under-bridge cell (x=128, y=80): plume height clamped strictly below z=44 bridge! */
        int bx = Q_clip((int)floorf((128.0f - hmap.grid_min_x) * inv_wx * hmap.dim), 0, hmap.dim - 1);
        int by = Q_clip((int)floorf((80.0f - hmap.grid_min_y) * inv_wy * hmap.dim), 0, hmap.dim - 1);
        const byte *bridge_px = &hmap.rgba[(by * hmap.dim + bx) * 4];
        CHECK(bridge_px[3] == 255u);
        float clamped_h = ((float)bridge_px[1] / 255.0f) * hmap.max_height;
        CHECK(clamped_h >= 34.0f && clamped_h <= 46.0f);

        /* Inside solid pillar (x=40, y=40): completely blocked (0 height, 0 coverage) */
        int px_i = Q_clip((int)floorf((40.0f - hmap.grid_min_x) * inv_wx * hmap.dim), 0, hmap.dim - 1);
        int py_i = Q_clip((int)floorf((40.0f - hmap.grid_min_y) * inv_wy * hmap.dim), 0, hmap.dim - 1);
        const byte *pillar_px = &hmap.rgba[(py_i * hmap.dim + px_i) * 4];
        CHECK(pillar_px[1] == 0u && pillar_px[2] == 0u && pillar_px[3] == 0u);

        mock_bsp_contents_fn = NULL;
    }

    R_Liquids_ResetMap();
    R_LiquidRipples_Clear();
    return 0;
}

static int test_optimization_round_regressions(void)
{
    /* 1. R_ShadowBudget_SelectAdaptiveTier: VRAM pressure step_down must bypass
     *    spatial down-deadband hysteresis so VRAM pressure actually downscales. */
    {
        uint32_t next_held = 0;
        /* Light at ratio = 300/500 = 0.60 (0.45 <= 0.60 < 0.70): desired_unshifted
         * is 1024, VRAM step_down=1 reduces desired to 512, and ratio 0.60 > 0.405
         * down-deadband would have cancelled it before the fix. */
        int res = R_ShadowBudget_SelectAdaptiveTier(300.0f, 500.0f,
                                                    1024, 60u,
                                                    128, 1024,
                                                    1, &next_held);
        CHECK(res == 512);
        CHECK(next_held == 0u);
    }

    /* 2. R_GpuCull_EvaluateCpu: Hi-Z comparison maps OpenGL NDC Z [-1..1] -> [0..1]
     *    and ignores unoccluded clear depth (max_hiz >= 0.99999f). */
    {
        r_gpu_cull_uniform_t u;
        memset(&u, 0, sizeof(u));
        /* Identity view_proj: clip space == world space (NDC Z in [-1, 1]) */
        u.view_proj[0] = 1.0f;
        u.view_proj[5] = 1.0f;
        u.view_proj[10] = 1.0f;
        u.view_proj[15] = 1.0f;
        R_GpuCull_ExtractFrustumPlanes(u.view_proj, u.frustum_planes);
        u.view_origin[3] = 2.0f; /* frustum + Hi-Z */
        u.surface_count = 1u;
        u.hiz_width = 8u;
        u.hiz_height = 8u;
        u.hiz_mip_count = 1u;

        /* Box centered at NDC Z = 0.0 -> depth01 = 0.50 */
        r_gpu_cull_surface_t surf;
        memset(&surf, 0, sizeof(surf));
        surf.bounds_min[0] = -0.25f; surf.bounds_min[1] = -0.25f; surf.bounds_min[2] = 0.0f;
        surf.bounds_max[0] =  0.25f; surf.bounds_max[1] =  0.25f; surf.bounds_max[2] = 0.2f;
        uint32_t first_idx = 0u, idx_cnt = 6u;
        memcpy(&surf.bounds_min[3], &first_idx, sizeof(first_idx));
        memcpy(&surf.bounds_max[3], &idx_cnt, sizeof(idx_cnt));

        float hiz[64];
        r_draw_indexed_indirect_cmd_t out_cmds[2];

        /* Closer occluder at depth 0.25 (< 0.50) -> MUST cull */
        for (int i = 0; i < 64; ++i) hiz[i] = 0.25f;
        CHECK(R_GpuCull_EvaluateCpu(&u, &surf, hiz, out_cmds, 2u) == 0u);

        /* Farther occluder at depth 0.75 (> 0.50) -> MUST pass */
        for (int i = 0; i < 64; ++i) hiz[i] = 0.75f;
        CHECK(R_GpuCull_EvaluateCpu(&u, &surf, hiz, out_cmds, 2u) == 1u);

        /* Unwritten clear depth 1.0 -> MUST pass */
        for (int i = 0; i < 64; ++i) hiz[i] = 1.0f;
        CHECK(R_GpuCull_EvaluateCpu(&u, &surf, hiz, out_cmds, 2u) == 1u);
    }

    /* 3. R_Material_ApplyScript: portal & camera_target must be applied even when
     *    script->has_pbr is false, and hashed FindByName / FindByHandle LUT stay valid. */
    {
        R_Material_Init();
        r_material_t *mat = R_Material_Register("textures/test/portal_cam.wal", IT_WALL, 0, -1, 77);
        CHECK(mat != NULL);
        CHECK(R_Material_FindByHandle(77) == mat);
        CHECK(R_Material_FindByName("textures/test/portal_cam.wal", IT_WALL) == mat);
        CHECK(R_Material_FindByName("test/portal_cam", IT_WALL) == mat);

        kmq2_skin_script_t sc;
        memset(&sc, 0, sizeof(sc));
        sc.has_script = true;
        sc.has_pbr = false;
        sc.portal = true;
        Q_strlcpy(sc.camera_target, "cam_bridge", sizeof(sc.camera_target));
        R_Material_ApplyScript(mat, &sc);
        CHECK(mat->portal == true);
        CHECK(strcmp(mat->camera_target, "cam_bridge") == 0);

        R_Material_UnregisterHandle(77);
        CHECK(R_Material_FindByHandle(77) == NULL);
        R_Material_Shutdown();
    }

    /* 4. R_Gltf_LoadFromMemory: material emissiveFactor / normalTexture.scale /
     *    alphaCutoff / doubleSided / alphaMode are parsed accurately. */
    {
        const float verts[9] = { 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f };
        const uint16_t idxs[3] = { 0, 1, 2 };
        byte bin[48];
        memset(bin, 0, sizeof(bin));
        memcpy(bin, verts, sizeof(verts));
        memcpy(bin + 36, idxs, sizeof(idxs));

        const char *json =
            "{"
            "\"asset\":{\"version\":\"2.0\"},"
            "\"buffers\":[{\"byteLength\":42}],"
            "\"bufferViews\":["
              "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36},"
              "{\"buffer\":0,\"byteOffset\":36,\"byteLength\":6}"
            "],"
            "\"accessors\":["
              "{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},"
              "{\"bufferView\":1,\"componentType\":5123,\"count\":3,\"type\":\"SCALAR\"}"
            "],"
            "\"materials\":[{"
              "\"name\":\"opt_mat\","
              "\"pbrMetallicRoughness\":{\"roughnessFactor\":0.4,\"metallicFactor\":0.8},"
              "\"emissiveFactor\":[0.25,0.5,0.75],"
              "\"normalTexture\":{\"index\":0,\"scale\":1.75},"
              "\"alphaMode\":\"MASK\","
              "\"alphaCutoff\":0.35,"
              "\"doubleSided\":true"
            "}],"
            "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0},\"indices\":1,\"material\":0}]}]"
            "}";
        r_gltf_model_t gm;
        CHECK(R_Gltf_LoadFromMemory((const byte *)json, strlen(json), bin, 42, "opt_mat.gltf", &gm));
        CHECK(gm.num_materials == 1u);
        CHECK_NEAR(gm.materials[0].emissive_factor[0], 0.25, 1e-4);
        CHECK_NEAR(gm.materials[0].emissive_factor[1], 0.50, 1e-4);
        CHECK_NEAR(gm.materials[0].emissive_factor[2], 0.75, 1e-4);
        CHECK_NEAR(gm.materials[0].normal_scale, 1.75, 1e-4);
        CHECK_NEAR(gm.materials[0].alpha_cutoff, 0.35, 1e-4);
        CHECK(gm.materials[0].double_sided == true);
        CHECK(gm.materials[0].alpha_mask == true);
        R_Gltf_Free(&gm);
    }

    /* 5. R_ModelSubdiv_Apply: sharp 90-degree crease preserves face normals
     *    without blending the adjacent perpendicular face's normal into the crease. */
    {
        /* Two triangles meeting at a 90-degree edge along Y (x=0, z=0 -> x=0, y=1, z=0) */
        r_subdiv_vertex_t v[6];
        memset(v, 0, sizeof(v));
        /* Face 0 in XY plane (normal +Z) */
        VectorSet(v[0].pos, 0.0f, 0.0f, 0.0f); VectorSet(v[0].normal, 0.0f, 0.0f, 1.0f);
        VectorSet(v[1].pos, 1.0f, 0.0f, 0.0f); VectorSet(v[1].normal, 0.0f, 0.0f, 1.0f);
        VectorSet(v[2].pos, 0.0f, 1.0f, 0.0f); VectorSet(v[2].normal, 0.0f, 0.0f, 1.0f);
        /* Face 1 in YZ plane (normal -X), sharing the 3D seam edge (0,0,0)-(0,1,0) */
        VectorSet(v[3].pos, 0.0f, 0.0f, 0.0f); VectorSet(v[3].normal, -1.0f, 0.0f, 0.0f);
        VectorSet(v[4].pos, 0.0f, 1.0f, 0.0f); VectorSet(v[4].normal, -1.0f, 0.0f, 0.0f);
        VectorSet(v[5].pos, 0.0f, 0.0f, -1.0f); VectorSet(v[5].normal, -1.0f, 0.0f, 0.0f);
        const uint32_t idx[6] = { 0, 1, 2, 3, 4, 5 };

        r_subdiv_mesh_t out;
        CHECK(R_ModelSubdiv_Apply(v, 6u, idx, 6u, 1, 45.0f, false, &out));
        CHECK(out.crease_edges >= 1u);
        /* Base vertices on Face 0 must retain purely +Z normal (no -X bleed) */
        CHECK(out.vertices[0].normal[2] > 0.99f);
        CHECK(fabsf(out.vertices[0].normal[0]) < 0.05f);
        /* Base vertices on Face 1 must retain purely -X normal (no +Z bleed) */
        CHECK(out.vertices[3].normal[0] < -0.99f);
        CHECK(fabsf(out.vertices[3].normal[2]) < 0.05f);
        R_ModelSubdiv_Free(&out);
    }

    return 0;
}

static int test_round2_renderer_regressions(void)
{
    /* 1. TAA negative & multi-turn angle wrap must NOT trigger spurious history resets;
     *    large turn or NaN angle MUST trigger reset. */
    {
        r_taa_history_state_t st;
        R_TAA_ResetHistory(&st);
        vec3_t org = { 10.0f, 20.0f, 30.0f };
        vec3_t ang0 = { 0.0f, 0.0f, 0.0f };
        float ident[16] = { 1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1 };
        R_TAA_CommitFrame(&st, org, ang0, 1280, 720, ident);

        vec3_t ang_neg720 = { 0.0f, -720.0f, 0.0f };
        vec3_t ang_pos359 = { 0.0f, 359.5f, 0.0f };
        vec3_t ang_neg359 = { 0.0f, -359.5f, 0.0f };
        vec3_t ang_turn90 = { 0.0f, 90.0f, 0.0f };
        vec3_t ang_nan    = { 0.0f, NAN, 0.0f };
        CHECK(!R_TAA_ShouldResetHistory(&st, org, ang_neg720, 1280, 720));
        CHECK(!R_TAA_ShouldResetHistory(&st, org, ang_pos359, 1280, 720));
        CHECK(!R_TAA_ShouldResetHistory(&st, org, ang_neg359, 1280, 720));
        CHECK(R_TAA_ShouldResetHistory(&st, org, ang_turn90, 1280, 720));
        CHECK(R_TAA_ShouldResetHistory(&st, org, ang_nan, 1280, 720));

        vec3_t ang_180 = { 0.0f, 180.0f, 0.0f };
        vec3_t ang_m180 = { 0.0f, -180.0f, 0.0f };
        R_TAA_CommitFrame(&st, org, ang_180, 1280, 720, ident);
        CHECK(!R_TAA_ShouldResetHistory(&st, org, ang_m180, 1280, 720));
    }

    /* 2. R_BuildViewPushEx clamps NaN/degenerate FOV and near/far to produce finite matrices. */
    {
        refdef_t fd;
        memset(&fd, 0, sizeof(fd));
        fd.fov_x = NAN;
        fd.fov_y = 0.0f;
        renderer_view_push_t push;
        R_BuildViewPushEx(&fd, NAN, 200.0f, 1.0f, 0.0f, -10.0f, &push);
        for (int i = 0; i < 16; ++i) {
            CHECK(isfinite(push.proj[i]));
            CHECK(isfinite(push.view[i]));
        }
        R_BuildViewPushEx(&fd, -5.0f, INFINITY, 1.0f, NAN, NAN, &push);
        for (int i = 0; i < 16; ++i) {
            CHECK(isfinite(push.proj[i]));
            CHECK(isfinite(push.view[i]));
        }
    }

    /* 3. R_MotionBlur_Update handles huge multi-turn and NaN angles safely with finite velocity. */
    {
        r_motion_blur_state_t mb;
        R_MotionBlur_Reset(&mb);
        vec3_t org = { 0.0f, 0.0f, 0.0f };
        vec3_t a0 = { 0.0f, 0.0f, 0.0f };
        vec3_t a_huge = { 0.0f, -72000.0f + 5.0f, 0.0f };
        vec3_t a_nan = { NAN, 0.0f, 0.0f };
        vec2_t vel = { 0.0f, 0.0f };
        R_MotionBlur_Update(&mb, 1u, org, a0, 0.016f, 0.8f, vel);
        R_MotionBlur_Update(&mb, 1u, org, a_huge, 0.016f, 0.8f, vel);
        CHECK(isfinite(vel[0]) && isfinite(vel[1]));
        CHECK(fabsf(vel[0]) > 0.0005f && fabsf(vel[0]) <= 0.035f + 1e-5f);
        R_MotionBlur_Update(&mb, 1u, org, a_nan, 0.016f, 0.8f, vel);
        CHECK(isfinite(vel[0]) && isfinite(vel[1]));
    }

    /* 4. Light-cluster inverted per-light solver exact bit-for-bit parity vs brute-force reference
     *    for both 64-light and 256-light paths across GL and VK projections. */
    {
        refdef_t fd;
        memset(&fd, 0, sizeof(fd));
        VectorSet(fd.vieworg, 32.0f, -48.0f, 16.0f);
        VectorSet(fd.viewangles, -10.0f, 25.0f, 0.0f);
        fd.fov_x = 95.0f;
        fd.fov_y = 65.0f;

        float lights[200][4];
        for (int i = 0; i < 200; ++i) {
            float d = -120.0f + (float)(i % 40) * 110.0f;
            float r = ((float)((i * 37) % 100) / 50.0f - 1.0f) * max(fabsf(d), 80.0f);
            float u = ((float)((i * 53) % 100) / 50.0f - 1.0f) * max(fabsf(d) * 0.7f, 60.0f);
            lights[i][0] = fd.vieworg[0] + d;
            lights[i][1] = fd.vieworg[1] + r;
            lights[i][2] = fd.vieworg[2] + u;
            lights[i][3] = (i % 19 == 0) ? 0.0f : (24.0f + (float)(i % 9) * 38.0f);
        }

        for (int flip = 0; flip < 2; ++flip) {
            renderer_light_cluster_uniform_t u;
            R_BuildLightClusterUniform(&fd, 4.0f, 4096.0f, 0.0f, 0.0f,
                                       1280.0f, 720.0f, 1.0f, flip != 0, true, &u);

            uint32_t got64[R_LIGHT_CLUSTER_COUNT][2];
            uint32_t got256[R_LIGHT_CLUSTER_COUNT][8];
            R_LightClusterComputeCpu(&u, lights, 64, got64);
            R_LightClusterComputeCpu256(&u, lights, 200, got256);

            /* Reference brute-force per-cluster sphere-AABB check */
            uint32_t ref256[R_LIGHT_CLUSTER_COUNT][8];
            memset(ref256, 0, sizeof(ref256));
            const float z_near = u.depth_params[0];
            const float z_far = u.depth_params[1];
            const float ratio = z_far / max(z_near, 1e-4f);
            const float tan_x = u.view_right[3];
            const float tan_y = u.view_up[3];
            const bool y_flip = u.view_forward[3] > 0.5f;

            for (uint32_t tz = 0; tz < R_LIGHT_CLUSTER_Z; ++tz) {
                const float d_min = (tz == 0u) ? 0.0f : z_near * powf(ratio, (float)tz / (float)R_LIGHT_CLUSTER_Z);
                const float d_max = (tz + 1u == R_LIGHT_CLUSTER_Z) ? max(z_far * 4.0f, 65536.0f)
                                                                   : z_near * powf(ratio, (float)(tz + 1u) / (float)R_LIGHT_CLUSTER_Z);
                for (uint32_t ty = 0; ty < R_LIGHT_CLUSTER_Y; ++ty) {
                    const float ny0 = y_flip ? (1.0f - ((float)(ty + 1u) / (float)R_LIGHT_CLUSTER_Y) * 2.0f) * tan_y
                                             : (((float)ty / (float)R_LIGHT_CLUSTER_Y) * 2.0f - 1.0f) * tan_y;
                    const float ny1 = y_flip ? (1.0f - ((float)ty / (float)R_LIGHT_CLUSTER_Y) * 2.0f) * tan_y
                                             : (((float)(ty + 1u) / (float)R_LIGHT_CLUSTER_Y) * 2.0f - 1.0f) * tan_y;
                    const float ymin = min(ny0 * d_min, ny0 * d_max) - 1.0f;
                    const float ymax = max(ny1 * d_min, ny1 * d_max) + 1.0f;
                    for (uint32_t tx = 0; tx < R_LIGHT_CLUSTER_X; ++tx) {
                        const float nx0 = (((float)tx / (float)R_LIGHT_CLUSTER_X) * 2.0f - 1.0f) * tan_x;
                        const float nx1 = (((float)(tx + 1u) / (float)R_LIGHT_CLUSTER_X) * 2.0f - 1.0f) * tan_x;
                        const float xmin = min(nx0 * d_min, nx0 * d_max) - 1.0f;
                        const float xmax = max(nx1 * d_min, nx1 * d_max) + 1.0f;
                        const float zmin = d_min - 1.0f;
                        const float zmax = d_max + 1.0f;
                        const uint32_t cidx = tx + ty * R_LIGHT_CLUSTER_X + tz * (R_LIGHT_CLUSTER_X * R_LIGHT_CLUSTER_Y);

                        for (int li = 0; li < 200; ++li) {
                            const float radius = lights[li][3];
                            if (radius <= 0.0f) continue;
                            const float rel0 = lights[li][0] - u.view_origin[0];
                            const float rel1 = lights[li][1] - u.view_origin[1];
                            const float rel2 = lights[li][2] - u.view_origin[2];
                            const float lx = rel0 * u.view_right[0] + rel1 * u.view_right[1] + rel2 * u.view_right[2];
                            const float ly = rel0 * u.view_up[0] + rel1 * u.view_up[1] + rel2 * u.view_up[2];
                            const float lz = rel0 * u.view_forward[0] + rel1 * u.view_forward[1] + rel2 * u.view_forward[2];
                            const float cx = Q_clipf(lx, xmin, xmax);
                            const float cy = Q_clipf(ly, ymin, ymax);
                            const float cz = Q_clipf(lz, zmin, zmax);
                            const float dx = lx - cx, dy = ly - cy, dz = lz - cz;
                            if (dx * dx + dy * dy + dz * dz <= radius * radius) {
                                ref256[cidx][li >> 5] |= (1u << (li & 31));
                            }
                        }
                    }
                }
            }

            CHECK(memcmp(got256, ref256, sizeof(ref256)) == 0);
            for (uint32_t c = 0; c < R_LIGHT_CLUSTER_COUNT; ++c) {
                CHECK(got64[c][0] == ref256[c][0]);
                CHECK(got64[c][1] == ref256[c][1]);
            }
        }
    }

    /* 5. R_ParseDDS scans ALL valid mips for BC1 transparent blocks, and R_DecodeDDS
     *    propagates the exact R_ParseDDS error on truncated BC6H data. */
    {
        /* 8x8 DXT1 with 2 mips: mip 0 (4 blocks = 32B) opaque, mip 1 (1 block = 8B) transparent */
        byte dds_mip[128 + 32 + 8];
        memset(dds_mip, 0, sizeof(dds_mip));
        memcpy(dds_mip, "DDS ", 4);
        write_u32_le(dds_mip + 4, 124);
        write_u32_le(dds_mip + 8, 0x21007); /* CAPS | HEIGHT | WIDTH | PIXELFORMAT | MIPMAPCOUNT */
        write_u32_le(dds_mip + 12, 8);
        write_u32_le(dds_mip + 16, 8);
        write_u32_le(dds_mip + 28, 2);      /* dwMipMapCount = 2 */
        write_u32_le(dds_mip + 76, 32);
        write_u32_le(dds_mip + 80, 0x4);    /* DDPF_FOURCC */
        memcpy(dds_mip + 84, "DXT1", 4);
        /* Mip 0: 4 opaque blocks (c0=0xFFFF > c1=0x0000) */
        for (int b = 0; b < 4; ++b) {
            dds_mip[128 + b * 8 + 0] = 0xFF;
            dds_mip[128 + b * 8 + 1] = 0xFF;
        }
        /* Mip 1 (offset 160): transparent block (c0=0x0000 <= c1=0xFFFF, index 3 = 0xFF) */
        dds_mip[160 + 2] = 0xFF;
        dds_mip[160 + 3] = 0xFF;
        dds_mip[160 + 4] = 0xFF; /* pixel 0..3 index = 3 (transparent) */

        r_compressed_image_t parsed;
        CHECK(R_ParseDDS(dds_mip, sizeof(dds_mip), &parsed, malloc, free) == Q_ERR_SUCCESS);
        CHECK(parsed.mip_count == 2u);
        CHECK(parsed.has_alpha);
        R_FreeCompressedImage(&parsed, free);

        /* Truncated BC6H DX10 image returns Q_ERR_FILE_TOO_SMALL (propagated from R_ParseDDS) */
        byte bc6h_trunc[148 + 4];
        memset(bc6h_trunc, 0, sizeof(bc6h_trunc));
        memcpy(bc6h_trunc, "DDS ", 4);
        write_u32_le(bc6h_trunc + 4, 124);
        write_u32_le(bc6h_trunc + 8, 0x1007);
        write_u32_le(bc6h_trunc + 12, 4);
        write_u32_le(bc6h_trunc + 16, 4);
        write_u32_le(bc6h_trunc + 76, 32);
        write_u32_le(bc6h_trunc + 80, 0x4);
        memcpy(bc6h_trunc + 84, "DX10", 4);
        write_u32_le(bc6h_trunc + 128, 95); /* DXGI_FORMAT_BC6H_UF16 */
        write_u32_le(bc6h_trunc + 132, 3);
        write_u32_le(bc6h_trunc + 140, 1);

        int dw = 0, dh = 0;
        byte *rgba = NULL;
        bool ha = false;
        int rc = R_DecodeDDS(bc6h_trunc, sizeof(bc6h_trunc), &dw, &dh, &rgba, &ha, malloc);
        CHECK(rc == Q_ERR_FILE_TOO_SMALL && rgba == NULL);
    }

    /* 6. Volumetrics temporal history resets on quality change and handles NaN FOV cleanly. */
    {
        R_Volumetrics_Init();
        cvar_t *cv_vol = Cvar_FindVar("r_volumetrics");
        cvar_t *cv_qual = Cvar_FindVar("r_volumetric_quality");
        CHECK(cv_vol && cv_qual);
        Cvar_SetByVar(cv_vol, "2", FROM_CONSOLE);
        Cvar_SetByVar(cv_qual, "1", FROM_CONSOLE);

        refdef_t fd;
        memset(&fd, 0, sizeof(fd));
        fd.width = 1280; fd.height = 720;
        fd.fov_x = 90.0f; fd.fov_y = 60.0f;
        r_volumetric_ubo_t ubo;

        R_Volumetrics_ResetHistory();
        CHECK(R_Volumetrics_BuildFrameUniforms(&fd, NULL, NULL, 1280, 720, 4.0f, 4096.0f, 1.0f, true, &ubo));
        fd.time += 0.016f;
        CHECK(R_Volumetrics_BuildFrameUniforms(&fd, NULL, NULL, 1280, 720, 4.0f, 4096.0f, 1.0f, true, &ubo));
        CHECK(ubo.prev_forward[3] > 0.5f); /* history active */

        /* Changing quality invalidates temporal history immediately */
        Cvar_SetByVar(cv_qual, "2", FROM_CONSOLE);
        fd.time += 0.016f;
        CHECK(R_Volumetrics_BuildFrameUniforms(&fd, NULL, NULL, 1280, 720, 4.0f, 4096.0f, 1.0f, true, &ubo));
        CHECK_NEAR(ubo.prev_forward[3], 0.0f, 1e-6);

        /* NaN FOV produces finite frustum vectors */
        fd.fov_x = NAN;
        fd.fov_y = NAN;
        fd.time += 0.016f;
        CHECK(R_Volumetrics_BuildFrameUniforms(&fd, NULL, NULL, 1280, 720, 4.0f, 4096.0f, 1.0f, true, &ubo));
        CHECK(isfinite(ubo.view_right[3]) && isfinite(ubo.view_up[3]));

        Cvar_SetByVar(cv_vol, "0", FROM_CONSOLE);
        Cvar_SetByVar(cv_qual, "1", FROM_CONSOLE);
        R_Volumetrics_Shutdown();
    }

    return 0;
}

static int test_rend_perf_polish_regressions(void)
{
    /* 1. glTF 2.0 hardening: trailing-comma rejection, U8/U16 WEIGHTS_0, node matrix TRS,
     *    material metadata (emissiveFactor/normalScale/alphaCutoff/doubleSided/MASK),
     *    data-URI embedded image parsing, and binary-search pose evaluation. */
    {
        static const char bad_trailing_comma[] =
            "{\"asset\":{\"version\":\"2.0\"},\"accessors\":[{\"componentType\":5126,\"count\":1,\"type\":\"SCALAR\",}]}";
        r_gltf_model_t gm;
        CHECK(!R_Gltf_LoadFromMemory((const byte *)bad_trailing_comma,
                                     sizeof(bad_trailing_comma) - 1,
                                     NULL, 0, "bad_comma.gltf", &gm));
    }

    {
        /* Build compact binary payload:
         * 3 vec3 positions (36B @ 0), 3 u16 indices (6B @ 36, pad 2B -> 44),
         * 3 u8x4 JOINTS_0 (12B @ 44), 3 u8x4 WEIGHTS_0 (12B @ 56),
         * 1 mat4 invBind (64B @ 68), 4 float times (16B @ 132), 4 vec3 trans (48B @ 148).
         * Total = 196 bytes. */
        byte bin[200];
        memset(bin, 0, sizeof(bin));
        const float pos[9] = { 0,0,0,  10,0,0,  0,10,0 };
        memcpy(bin + 0, pos, sizeof(pos));
        const uint16_t idx[3] = { 0, 1, 2 };
        memcpy(bin + 36, idx, sizeof(idx));
        const uint8_t joints[12] = { 0,0,0,0,  0,0,0,0,  0,0,0,0 };
        memcpy(bin + 44, joints, sizeof(joints));
        const uint8_t weights[12] = { 255,0,0,0,  255,0,0,0,  255,0,0,0 };
        memcpy(bin + 56, weights, sizeof(weights));
        const float ibm[16] = {
            1,0,0,0,  0,1,0,0,  0,0,1,0,  0,0,0,1
        };
        memcpy(bin + 68, ibm, sizeof(ibm));
        const float times[4] = { 0.0f, 1.0f, 2.0f, 3.0f };
        memcpy(bin + 132, times, sizeof(times));
        const float trans[12] = {
            0,0,0,  10,0,0,  20,0,0,  30,0,0
        };
        memcpy(bin + 148, trans, sizeof(trans));

        /* Embedded data URI (4-byte dummy PNG header bytes base64 = "iVBORw==") */
        static const char gltf_json[] =
            "{"
            "\"asset\":{\"version\":\"2.0\"},"
            "\"buffers\":[{\"byteLength\":196}],"
            "\"bufferViews\":["
              "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36},"
              "{\"buffer\":0,\"byteOffset\":36,\"byteLength\":6},"
              "{\"buffer\":0,\"byteOffset\":44,\"byteLength\":12},"
              "{\"buffer\":0,\"byteOffset\":56,\"byteLength\":12},"
              "{\"buffer\":0,\"byteOffset\":68,\"byteLength\":64},"
              "{\"buffer\":0,\"byteOffset\":132,\"byteLength\":16},"
              "{\"buffer\":0,\"byteOffset\":148,\"byteLength\":48}"
            "],"
            "\"accessors\":["
              "{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},"
              "{\"bufferView\":1,\"componentType\":5123,\"count\":3,\"type\":\"SCALAR\"},"
              "{\"bufferView\":2,\"componentType\":5121,\"count\":3,\"type\":\"VEC4\"},"
              "{\"bufferView\":3,\"componentType\":5121,\"count\":3,\"type\":\"VEC4\"},"
              "{\"bufferView\":4,\"componentType\":5126,\"count\":1,\"type\":\"MAT4\"},"
              "{\"bufferView\":5,\"componentType\":5126,\"count\":4,\"type\":\"SCALAR\"},"
              "{\"bufferView\":6,\"componentType\":5126,\"count\":4,\"type\":\"VEC3\"}"
            "],"
            "\"images\":[{\"uri\":\"data:image/png;base64,iVBORw==\"}],"
            "\"textures\":[{\"source\":0}],"
            "\"materials\":[{"
              "\"name\":\"mat0\","
              "\"doubleSided\":true,"
              "\"alphaMode\":\"MASK\","
              "\"alphaCutoff\":0.35,"
              "\"emissiveFactor\":[0.2,0.4,0.6],"
              "\"normalTexture\":{\"index\":0,\"scale\":1.75},"
              "\"pbrMetallicRoughness\":{\"baseColorTexture\":{\"index\":0},\"roughnessFactor\":0.4,\"metallicFactor\":0.8}"
            "}],"
            "\"meshes\":[{\"primitives\":[{\"mode\":4,\"material\":0,\"indices\":1,"
              "\"attributes\":{\"POSITION\":0,\"JOINTS_0\":2,\"WEIGHTS_0\":3}}]}],"
            "\"nodes\":[{\"name\":\"root\",\"matrix\":[2,0,0,0, 0,2,0,0, 0,0,2,0, 5,6,7,1]}],"
            "\"skins\":[{\"inverseBindMatrices\":4,\"joints\":[0]}],"
            "\"animations\":[{\"name\":\"slide\","
              "\"samplers\":[{\"input\":5,\"interpolation\":\"LINEAR\",\"output\":6}],"
              "\"channels\":[{\"sampler\":0,\"target\":{\"node\":0,\"path\":\"translation\"}}]}]"
            "}";
        r_gltf_model_t gm;
        CHECK(R_Gltf_LoadFromMemory((const byte *)gltf_json, sizeof(gltf_json) - 1,
                                    bin, 196, "polish_test.gltf", &gm));
        CHECK(gm.num_primitives == 1u);
        CHECK(gm.primitives[0].has_skinning);
        CHECK_NEAR(gm.primitives[0].vertices[0].weights[0], 1.0f, 1e-4f);
        CHECK(gm.num_embedded_images == 1u);
        CHECK(gm.embedded_images[0].size == 4u);
        CHECK(gm.embedded_images[0].data[0] == 0x89u);
        CHECK(gm.num_materials == 1u);
        CHECK(gm.materials[0].base_color_img_idx == 0);
        CHECK(gm.materials[0].normal_img_idx == 0);
        CHECK(gm.materials[0].double_sided);
        CHECK(gm.materials[0].alpha_mask);
        CHECK_NEAR(gm.materials[0].alpha_cutoff, 0.35f, 1e-4f);
        CHECK_NEAR(gm.materials[0].normal_scale, 1.75f, 1e-4f);
        CHECK_NEAR(gm.materials[0].emissive_factor[2], 0.6f, 1e-4f);
        CHECK(gm.num_joints == 1u);
        CHECK_NEAR(gm.joints[0].scale[0], 2.0f, 1e-4f);
        CHECK_NEAR(gm.joints[0].translation[0], 5.0f, 1e-4f);
        /* Pose evaluation via binary search at t = 1.5 -> translation = (15, 0, 0) */
        float jmat[16];
        R_Gltf_EvaluatePose(&gm, 0u, 1.5f, jmat);
        CHECK_NEAR(jmat[12], 15.0f, 1e-3f);
        CHECK_NEAR(jmat[0], 2.0f, 1e-3f);
        R_Gltf_Free(&gm);
    }

    /* 2. Model subdivision hardening: degenerate triangle skip + NaN skinning guard. */
    {
        r_subdiv_vertex_t verts[4];
        memset(verts, 0, sizeof(verts));
        VectorSet(verts[0].pos, 0.0f, 0.0f, 0.0f);
        VectorSet(verts[1].pos, 16.0f, 0.0f, 0.0f);
        VectorSet(verts[2].pos, 0.0f, 16.0f, 0.0f);
        VectorSet(verts[3].pos, 16.0f, 16.0f, 0.0f);
        for (int i = 0; i < 4; ++i) {
            VectorSet(verts[i].normal, 0.0f, 0.0f, 1.0f);
            verts[i].joints[0] = (uint16_t)i;
            verts[i].weights[0] = 1.0f;
        }
        verts[1].weights[1] = NAN; /* malformed NaN weight must be sanitized */
        const uint32_t indices[9] = {
            0, 1, 2,   /* valid */
            1, 1, 2,   /* degenerate self-edge -> skipped */
            1, 3, 2    /* valid */
        };
        r_subdiv_mesh_t sm;
        CHECK(R_ModelSubdiv_Apply(verts, 4u, indices, 9u, 1, 60.0f, true, &sm));
        CHECK(sm.num_indices == 2u * 4u * 3u); /* 2 valid tris * 4 children * 3 */
        for (uint32_t i = 0; i < sm.num_vertices; ++i) {
            for (int k = 0; k < 4; ++k) {
                CHECK(isfinite(sm.vertices[i].weights[k]));
            }
            float wsum = sm.vertices[i].weights[0] + sm.vertices[i].weights[1] +
                         sm.vertices[i].weights[2] + sm.vertices[i].weights[3];
            CHECK_NEAR(wsum, 1.0f, 1e-3f);
        }
        R_ModelSubdiv_Free(&sm);
    }

    /* 3. Asset residency / mip streaming backoff & adaptive shadow budget fixes. */
    {
        R_MipStream_Reset();
        R_MipStream_RegisterTexture(42, "textures/e1u1/test_backoff", 1024, 1024,
                                    256, 256, 262144u, 4194304u, false);
        R_MipStream_Touch(42, 32.0f, 100u);
        qhandle_t h = 0;
        char nm[MAX_QPATH];
        CHECK(R_MipStream_PopNextUpgradeBudgeted(64ULL * 1024ULL * 1024ULL, 100u, &h, nm, sizeof(nm)));
        CHECK(h == 42);
        /* Failed upload triggers backoff so next frame does NOT spin-loop retry */
        R_MipStream_CancelUpgradeWithBackoff(42, 100u);
        CHECK(!R_MipStream_PopNextUpgradeBudgeted(64ULL * 1024ULL * 1024ULL, 105u, &h, nm, sizeof(nm)));
        /* Once backoff elapses (frame >= 100 + 60), texture can be retried */
        R_MipStream_Touch(42, 32.0f, 200u);
        CHECK(R_MipStream_PopNextUpgradeBudgeted(64ULL * 1024ULL * 1024ULL, 200u, &h, nm, sizeof(nm)));
        CHECK(h == 42);
        R_MipStream_Reset();

        /* VRAM pressure step-down for mid/distant lights (ratio=0.50 < 0.70, > down_thresh=0.405)
         * must NOT be deadlocked by the spatial ratio deadband */
        uint32_t next_held = 0;
        int res = R_ShadowBudget_SelectAdaptiveTier(256.0f, 512.0f, 1024, 1u,
                                                    256, 1024, 1, &next_held);
        CHECK(res == 1024 && next_held == 2u);
        res = R_ShadowBudget_SelectAdaptiveTier(256.0f, 512.0f, 1024, 29u,
                                                256, 1024, 1, &next_held);
        CHECK(res == 512 && next_held == 0u);

        /* Dual-watermark spike immunity: brief >=90% spike followed by <=80% resets hold counter */
        r_shadow_vram_budget_state_t vst;
        memset(&vst, 0, sizeof(vst));
        for (int f = 0; f < 5; ++f) {
            CHECK(R_ShadowBudget_UpdateVramWatermark(&vst, 0.95f, true) == 0);
        }
        CHECK(vst.last_band == 1);
        CHECK(R_ShadowBudget_UpdateVramWatermark(&vst, 0.70f, true) == 0);
        CHECK(vst.last_band == -1);
        CHECK(vst.frames_in_state == 1u);
    }

    /* 4. Portals: behind-plane rejection, 3-angle dst_angles, LRU capacity/resize,
     *    // comment skipping, Quake -1/-2 angle mapping, and default camera target. */
    {
        r_portal_desc_t desc;
        memset(&desc, 0, sizeof(desc));
        desc.kind = R_PORTAL_KIND_PORTAL;
        desc.active = true;
        VectorSet(desc.src_origin, 100.0f, 0.0f, 0.0f);
        VectorSet(desc.src_normal, -1.0f, 0.0f, 0.0f);
        desc.src_dist = DotProduct(desc.src_origin, desc.src_normal);
        VectorSet(desc.dst_origin, 500.0f, 200.0f, 64.0f);
        VectorSet(desc.dst_angles, 15.0f, 90.0f, 10.0f);
        AngleVectors(desc.dst_angles, desc.dst_normal, NULL, NULL);
        desc.dst_dist = DotProduct(desc.dst_origin, desc.dst_normal);

        /* Viewer behind portal plane (x = 120, signed dist < 0) must be rejected */
        vec3_t behind_org = { 120.0f, 0.0f, 0.0f };
        vec3_t front_org  = {  60.0f, 0.0f, 0.0f };
        vec3_t view_ang   = {   0.0f, 0.0f, 0.0f };
        r_portal_subview_t sv;
        CHECK(!R_Portals_BuildSubview(&desc, behind_org, view_ang, 90.0f, 60.0f,
                                      1280u, 720u, 0.5f, 0u, &sv));
        /* Viewer in front succeeds and inherits full 3-angle dst orientation */
        CHECK(R_Portals_BuildSubview(&desc, front_org, view_ang, 90.0f, 60.0f,
                                     1280u, 720u, 0.5f, 0u, &sv));
        CHECK(!sv.flip_cull);
        CHECK(sv.use_oblique_clip);
        CHECK_NEAR(sv.viewangles[0], 15.0f, 1.0f);
        CHECK_NEAR(sv.viewangles[1], 90.0f, 1.0f);

        /* LRU capacity resize & surface_key-only in-place resize (no duplicate slot) */
        r_portal_lru_pool_t pool;
        R_Portals_LruInit(&pool, 2u);
        bool reused = false;
        uint32_t s0 = R_Portals_LruAcquire(&pool, 0xABCDu, 512u, 288u, 1u, &reused);
        CHECK(!reused);
        uint32_t s1 = R_Portals_LruAcquire(&pool, 0xABCDu, 640u, 360u, 2u, &reused);
        CHECK(s1 == s0 && !reused); /* resized in place on same slot */
        CHECK(pool.slots[s0].width == 640u && pool.slots[s0].height == 360u);
        R_Portals_LruSetCapacity(&pool, 4u);
        CHECK(pool.capacity == 4u);

        /* Entity parser: // comments, Quake -1/-2 angle, and default target lookup */
        static const char ent_str[] =
            "// leading comment with { fake } braces\n"
            "{\n"
            "  \"classname\" \"misc_camera\"\n"
            "  \"targetname\" \"cam_up\"\n"
            "  \"origin\" \"10 20 30\"\n"
            "  \"angle\" \"-1\"\n"
            "}\n";
        R_Portals_ClearMapTargets();
        R_Portals_ParseMapEntities(ent_str);
        CHECK(R_Portals_GetMapCameraCount() == 1u);
        vec3_t corg, cang;
        float cfov = 0.0f;
        bool is_p = true;
        CHECK(R_Portals_FindDefaultCameraTarget(corg, cang, &cfov, &is_p));
        CHECK(!is_p);
        CHECK_NEAR(corg[0], 10.0f, 1e-3f);
        CHECK_NEAR(cang[0], -90.0f, 1e-3f);
        R_Portals_ClearMapTargets();
    }

    /* 5. .cube 3D LUT parser, NaN LUT guard, IES TILT=INCLUDE & 361-angle support,
     *    and R_TAA_BeginFrameEx temporal reprojection + angle-wrap robustness. */
    {
        static const char cube_txt[] =
            "# 2x2x2 inverted red/blue test LUT\n"
            "TITLE \"Polish Test\"\n"
            "LUT_3D_SIZE 2\n"
            "DOMAIN_MIN 0.0 0.0 0.0\n"
            "DOMAIN_MAX 1.0 1.0 1.0\n"
            "0.0 0.0 0.0\n"
            "0.0 0.0 1.0\n"
            "0.0 1.0 0.0\n"
            "0.0 1.0 1.0\n"
            "1.0 0.0 0.0\n"
            "1.0 0.0 1.0\n"
            "1.0 1.0 0.0\n"
            "1.0 1.0 1.0\n";
        r_color_lut_t lut;
        CHECK(R_ColorLut_ParseCubeBuffer(cube_txt, &lut));
        CHECK(lut.dim == 2 && lut.width == 4 && lut.height == 2);
        vec3_t in_r = { 1.0f, 0.0f, 0.0f }, out_r;
        R_ColorLut_SampleTrilinear(&lut, in_r, out_r);
        CHECK_NEAR(out_r[0], 0.0f, 1e-2f);
        CHECK_NEAR(out_r[2], 1.0f, 1e-2f);
        /* NaN input must stay finite and not crash */
        vec3_t in_nan = { NAN, INFINITY, -INFINITY }, out_nan;
        R_ColorLut_SampleTrilinear(&lut, in_nan, out_nan);
        CHECK(isfinite(out_nan[0]) && isfinite(out_nan[1]) && isfinite(out_nan[2]));
        R_ColorLut_Free(&lut);

        static const char bad_cube[] = "LUT_3D_SIZE 2\n0 0 0\n";
        CHECK(!R_ColorLut_ParseCubeBuffer(bad_cube, &lut));

        /* IES with TILT= in metadata comment + TILT=INCLUDE block + 361 horizontal angles */
        char *ies_buf = (char *)malloc(16384u);
        CHECK(ies_buf != NULL);
        size_t pos = 0;
        pos += (size_t)Q_snprintf(ies_buf + pos, 16384u - pos,
            "IESNA:LM-63-2002\n"
            "[TEST] note containing TILT=FAKE in metadata\n"
            "TILT=INCLUDE\n"
            "1\n2\n0 90\n1.0 1.0\n"
            "1 1000 1.0 2 361 1 2 0.1 0.1 0.1\n"
            "1.0 1.0 50.0\n"
            "0 90\n");
        for (int h = 0; h < 361; ++h) {
            pos += (size_t)Q_snprintf(ies_buf + pos, 16384u - pos, "%d ", h);
        }
        pos += (size_t)Q_snprintf(ies_buf + pos, 16384u - pos, "\n");
        for (int h = 0; h < 361; ++h) {
            pos += (size_t)Q_snprintf(ies_buf + pos, 16384u - pos, "100 50\n");
        }
        r_ies_profile_t ies;
        CHECK(R_LightCookies_ParseIESBuffer(ies_buf, &ies));
        CHECK(ies.valid && ies.num_horizontal_angles == 361);
        CHECK_NEAR(R_LightCookies_EvalIESAngle(&ies, 0.0f), 1.0f, 1e-2f);
        CHECK_NEAR(R_LightCookies_EvalIESAngle(&ies, 90.0f), 0.5f, 1e-2f);
        free(ies_buf);

        /* TAA: negative angle wrap (-179 -> +179) does NOT reset; roll/NaN DO reset;
         * R_TAA_BeginFrameEx tracks history when track_temporal_reproj==true even with r_taa 0. */
        R_TAA_RegisterCvars();
        cvar_t *cv_taa = Cvar_FindVar("r_taa");
        if (cv_taa) Cvar_SetByVar(cv_taa, "0", FROM_CONSOLE);
        r_taa_history_state_t hst;
        R_TAA_ResetHistory(&hst);
        vec3_t org0 = { 0, 0, 0 };
        vec3_t ang_neg = { 0, -179.0f, 0 };
        vec3_t ang_pos = { 0,  179.0f, 0 };
        vec3_t ang_roll_small = { 0, 179.0f, 20.0f };
        vec3_t ang_roll_cut = { 0, 179.0f, 80.0f };
        vec3_t org_nan = { NAN, 0, 0 };
        float id_vp[16] = { 1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1 };
        r_taa_frame_params_t tp;
        R_TAA_BeginFrameEx(&hst, R_TIER_MODERN, org0, ang_neg, 1280u, 720u, 0, true, &tp);
        CHECK(tp.reset_history);
        R_TAA_CommitFrame(&hst, org0, ang_neg, 1280u, 720u, id_vp);
        /* 2-degree yaw wrap across -180/+180 seam: must NOT reset! */
        CHECK(!R_TAA_ShouldResetHistory(&hst, org0, ang_pos, 1280u, 720u));
        R_TAA_BeginFrameEx(&hst, R_TIER_MODERN, org0, ang_pos, 1280u, 720u, 0, true, &tp);
        CHECK(!tp.reset_history && !tp.taa_effective);
        /* Modest roll tilt does not reset; extreme roll cut (>75 deg) and NaN origin MUST reset */
        CHECK(!R_TAA_ShouldResetHistory(&hst, org0, ang_roll_small, 1280u, 720u));
        CHECK(R_TAA_ShouldResetHistory(&hst, org0, ang_roll_cut, 1280u, 720u));
        CHECK(R_TAA_ShouldResetHistory(&hst, org_nan, ang_pos, 1280u, 720u));
    }

    return 0;
}

static void mb_build_vp(const vec3_t org, const vec3_t ang,
                        float fov_x, float fov_y, float out_vp[16])
{
    refdef_t fd;
    memset(&fd, 0, sizeof(fd));
    VectorCopy(org, fd.vieworg);
    VectorCopy(ang, fd.viewangles);
    fd.fov_x = fov_x;
    fd.fov_y = fov_y;
    renderer_view_push_t vp;
    renderer_view_proj_push_t vpp;
    R_BuildViewPush(&fd, 2.0f, 4096.0f, &vp);
    R_BuildViewProjPush(&vp, &vpp);
    memcpy(out_vp, vpp.view_proj, sizeof(vpp.view_proj));
}

static int test_camera_motion_blur(void)
{
    /* 1. Quality tiers & config clamping */
    CHECK(R_MotionBlur_SampleCountForQuality(-2) == 0);
    CHECK(R_MotionBlur_SampleCountForQuality(R_MOTION_BLUR_OFF) == 0);
    CHECK(R_MotionBlur_SampleCountForQuality(R_MOTION_BLUR_LOW) == 8);
    CHECK(R_MotionBlur_SampleCountForQuality(R_MOTION_BLUR_MEDIUM) == 12);
    CHECK(R_MotionBlur_SampleCountForQuality(R_MOTION_BLUR_HIGH) == 16);
    CHECK(R_MotionBlur_SampleCountForQuality(99) == 16);

    r_motion_blur_config_t cfg;
    R_MotionBlur_ResolveConfig(R_MOTION_BLUR_OFF, 1.0f, 0.035f, &cfg);
    CHECK(!cfg.enabled && cfg.sample_count == 0);

    R_MotionBlur_ResolveConfig(R_MOTION_BLUR_HIGH, 0.0f, 0.035f, &cfg);
    CHECK(!cfg.enabled && cfg.sample_count == 16);

    R_MotionBlur_ResolveConfig(R_MOTION_BLUR_MEDIUM, 5.0f, 0.5f, &cfg);
    CHECK(cfg.enabled && cfg.sample_count == 12);
    CHECK_NEAR(cfg.strength, R_MOTION_BLUR_STRENGTH_MAX, 1e-5f);
    CHECK_NEAR(cfg.max_radius, R_MOTION_BLUR_MAX_RADIUS_MAX, 1e-5f);

    R_MotionBlur_ResolveConfig(R_MOTION_BLUR_LOW, NAN, INFINITY, &cfg);
    CHECK(cfg.enabled && cfg.sample_count == 8);
    CHECK_NEAR(cfg.strength, R_MOTION_BLUR_STRENGTH_DEFAULT, 1e-5f);
    CHECK_NEAR(cfg.max_radius, R_MOTION_BLUR_MAX_RADIUS_DEFAULT, 1e-5f);

    /* 2. First-frame reset & stationary fast-path skip */
    r_motion_blur_state_t st;
    R_MotionBlur_Reset(&st);
    R_MotionBlur_ResolveConfig(R_MOTION_BLUR_HIGH, 1.0f, 0.035f, &cfg);

    vec3_t org0 = { 0.0f, 0.0f, 0.0f };
    vec3_t ang0 = { 0.0f, 0.0f, 0.0f };
    float vp0[16];
    mb_build_vp(org0, ang0, 90.0f, 60.0f, vp0);

    r_motion_blur_frame_input_t in;
    memset(&in, 0, sizeof(in));
    in.map_gen = 1u;
    in.width = 1920u;
    in.height = 1080u;
    VectorCopy(org0, in.vieworg);
    VectorCopy(ang0, in.viewangles);
    in.fov_x = 90.0f;
    in.fov_y = 60.0f;
    in.dt = 1.0f / 60.0f;
    in.cur_view_proj = vp0;
    in.depth_available = true;

    r_motion_blur_frame_output_t out;
    R_MotionBlur_EvaluateFrame(&st, &cfg, &in, &out);
    CHECK(out.was_reset && !out.active);

    /* Identical camera on next frame skips shader work cleanly */
    R_MotionBlur_EvaluateFrame(&st, &cfg, &in, &out);
    CHECK(!out.was_reset && !out.active);

    /* 3. Exact 3D VP reprojection on yaw turn + framerate independence (60Hz vs 240Hz) */
    vec3_t ang60 = { 0.0f, 3.0f, 0.0f }; /* 180 deg/s at 60 FPS */
    float vp60[16];
    mb_build_vp(org0, ang60, 90.0f, 60.0f, vp60);
    VectorCopy(ang60, in.viewangles);
    in.dt = 1.0f / 60.0f;
    in.cur_view_proj = vp60;
    R_MotionBlur_EvaluateFrame(&st, &cfg, &in, &out);
    CHECK(!out.was_reset && out.active && out.depth_reproj);
    CHECK(out.sample_count == 16);
    CHECK(out.fallback_vel[0] > 0.005f); /* yaw left moves world right (+U) */
    const float vel_60hz = out.fallback_vel[0];
    /* Verify reprojection matrix maps center point to prev_ndc.x < 0 */
    float p_x = out.reproj_matrix[12] + out.reproj_matrix[8] * 0.9f;
    float p_w = out.reproj_matrix[15] + out.reproj_matrix[11] * 0.9f;
    CHECK(p_w > 1e-4f && (p_x / p_w) < -0.02f);

    /* Same 180 deg/s angular rate at 240 FPS (0.75 deg in 1/240s) matches 60 FPS */
    R_MotionBlur_Reset(&st);
    VectorCopy(ang0, in.viewangles);
    in.dt = 1.0f / 240.0f;
    in.cur_view_proj = vp0;
    R_MotionBlur_EvaluateFrame(&st, &cfg, &in, &out);
    vec3_t ang240 = { 0.0f, 0.75f, 0.0f };
    float vp240[16];
    mb_build_vp(org0, ang240, 90.0f, 60.0f, vp240);
    VectorCopy(ang240, in.viewangles);
    in.cur_view_proj = vp240;
    R_MotionBlur_EvaluateFrame(&st, &cfg, &in, &out);
    CHECK(!out.was_reset && out.active && out.depth_reproj);
    CHECK_NEAR(out.fallback_vel[0], vel_60hz, 0.0005f);

    /* 4. Pure forward translation activates depth reprojection with zero angular bias */
    vec3_t org_fwd = { 8.0f, 0.0f, 0.0f };
    float vp_fwd[16];
    mb_build_vp(org_fwd, ang240, 90.0f, 60.0f, vp_fwd);
    VectorCopy(org_fwd, in.vieworg);
    in.dt = 1.0f / 60.0f;
    in.cur_view_proj = vp_fwd;
    R_MotionBlur_EvaluateFrame(&st, &cfg, &in, &out);
    CHECK(!out.was_reset && out.active && out.depth_reproj);

    /* 5. Fast-turn cap clamps extreme velocity to max_radius */
    R_MotionBlur_ResolveConfig(R_MOTION_BLUR_MEDIUM, 1.5f, 0.020f, &cfg);
    vec3_t ang_flick = { 0.0f, 40.0f, 0.0f };
    float vp_flick[16];
    mb_build_vp(org_fwd, ang_flick, 90.0f, 60.0f, vp_flick);
    VectorCopy(ang_flick, in.viewangles);
    in.cur_view_proj = vp_flick;
    R_MotionBlur_EvaluateFrame(&st, &cfg, &in, &out);
    CHECK(!out.was_reset && out.active);
    float mag = sqrtf(out.fallback_vel[0] * out.fallback_vel[0] +
                      out.fallback_vel[1] * out.fallback_vel[1]);
    CHECK(mag <= 0.020f + 1e-5f);

    /* 6. Discontinuity resets: >75 deg cut, >192u teleport, resize, map change, pause */
    vec3_t ang_cut = { 0.0f, 160.0f, 0.0f };
    float vp_cut[16];
    mb_build_vp(org_fwd, ang_cut, 90.0f, 60.0f, vp_cut);
    VectorCopy(ang_cut, in.viewangles);
    in.cur_view_proj = vp_cut;
    R_MotionBlur_EvaluateFrame(&st, &cfg, &in, &out);
    CHECK(out.was_reset && !out.active);

    /* Teleport > 192u */
    vec3_t org_tele = { 400.0f, 0.0f, 0.0f };
    VectorCopy(org_tele, in.vieworg);
    R_MotionBlur_EvaluateFrame(&st, &cfg, &in, &out);
    CHECK(out.was_reset && !out.active);

    /* Viewport resize */
    in.width = 2560u;
    in.height = 1440u;
    R_MotionBlur_EvaluateFrame(&st, &cfg, &in, &out);
    CHECK(out.was_reset && !out.active);

    /* Map change */
    in.map_gen = 2u;
    R_MotionBlur_EvaluateFrame(&st, &cfg, &in, &out);
    CHECK(out.was_reset && !out.active);

    /* Pause (dt == 0) */
    in.dt = 0.0f;
    R_MotionBlur_EvaluateFrame(&st, &cfg, &in, &out);
    CHECK(out.was_reset && !out.active);

    /* 7. Near-zenith gimbal-lock safety: pitch=-88 with large Euler yaw change does NOT false-reset */
    R_MotionBlur_Reset(&st);
    vec3_t ang_z0 = { -88.0f, 0.0f, 0.0f };
    vec3_t ang_z1 = { -88.0f, 120.0f, 0.0f }; /* < 4 deg geodesic separation on sphere! */
    in.dt = 1.0f / 60.0f;
    in.depth_available = false;
    in.cur_view_proj = NULL;
    VectorCopy(ang_z0, in.viewangles);
    R_MotionBlur_EvaluateFrame(&st, &cfg, &in, &out);
    CHECK(out.was_reset);
    VectorCopy(ang_z1, in.viewangles);
    R_MotionBlur_EvaluateFrame(&st, &cfg, &in, &out);
    CHECK(!out.was_reset);

    /* 8. Invalid NaN inputs reset cleanly */
    in.vieworg[0] = NAN;
    R_MotionBlur_EvaluateFrame(&st, &cfg, &in, &out);
    CHECK(out.was_reset && !out.active);
    CHECK(isfinite(out.fallback_vel[0]) && isfinite(out.fallback_vel[1]));

    return 0;
}

static int test_shadow_frontend_own_player_carried_weapon_and_mirror_bounds(void)
{
    shadow_frontend_state_t *state = calloc(1, sizeof(*state));
    CHECK(state != NULL);
    ShadowFrontend_Init(state);

    mock_shadow_backend_t mock;
    memset(&mock, 0, sizeof(mock));
    shadow_backend_ops_t ops = {
        .backend_name = "mock",
        .supports_depth_compare_pages = true,
        .supports_moment_pages = true,
        .supports_array_2d_pages = true,
        .max_pages = 16,
        .max_resolution = 1024,
        .userdata = &mock,
        .begin_frame = mock_shadow_begin_frame,
        .resolve_caster_bounds = mock_shadow_resolve_bounds,
        .model_name = mock_shadow_model_name,
        .ensure_page = mock_shadow_ensure_page,
        .render_view = mock_shadow_render_view,
        .end_frame = mock_shadow_end_frame,
        .describe_materialization = mock_shadow_describe,
    };

    shadow_frontend_policy_t policy = make_shadow_policy(6);
    policy.sun_enabled = false;

    // External spotlight (casts own-player body + carried weapon) and player's
    // own torso flashlight (ignores owner's shadow-only body & weapon casters).
    dlight_t lights[2];
    lights[0] = make_spot_dlight(0, -64.0f, 0.0f, 32.0f, 60.0f, 10.0f);
    lights[1] = make_spot_dlight(1, 0.0f, 0.0f, 16.0f, 45.0f, 10.0f);
    lights[1].shadow_owner_entity = 1;
    lights[1].shadow_ignore_owner_casters = true;

    entity_t ents[2];
    memset(ents, 0, sizeof(ents));
    // Local player body (RF_VIEWERMODEL | RF_CASTSHADOW)
    ents[0].id = 1;
    ents[0].owner_entity = 1;
    ents[0].model = 10;
    ents[0].flags = RF_VIEWERMODEL | RF_CASTSHADOW;
    VectorSet(ents[0].origin, 64.0f, 0.0f, 0.0f);
    VectorCopy(ents[0].origin, ents[0].oldorigin);
    VectorSet(ents[0].scale, 1.0f, 1.0f, 1.0f);
    // Local player carried weapon (same id/owner_entity, distinct weapon model)
    ents[1] = ents[0];
    ents[1].model = 11;

    refdef_t fd;
    memset(&fd, 0, sizeof(fd));
    VectorSet(fd.vieworg, 0.0f, 0.0f, 16.0f);
    fd.fov_x = 90.0f;
    fd.fov_y = 60.0f;
    fd.dlights = lights;
    fd.num_dlights = 2;
    fd.entities = ents;
    fd.num_entities = 2;

    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(state->caster_count == 2);
    CHECK(state->casters[0].shadow_only);
    CHECK(state->casters[1].shadow_only);
    CHECK(state->casters[0].hash64 != state->casters[1].hash64);
    CHECK(state->view_count == 2);

    int ext_casters = -1;
    int owner_light_casters = -1;
    uint64_t ext_dyn_hash_before = 0;
    for (int i = 0; i < state->view_count; i++) {
        const shadow_view_desc_t *v = &state->views[i];
        if (v->light_index == 1u) {
            owner_light_casters = v->caster_count;
        } else {
            ext_casters = v->caster_count;
            ext_dyn_hash_before = v->dynamic_caster_hash;
        }
    }
    CHECK(ext_casters == 2);
    CHECK(owner_light_casters == 0);
    CHECK(state->stats.owner_excluded_casters == 2);

    // Switching carried weapon model must immediately change the external
    // light's dynamic caster hash and re-render its shadow page.
    ents[1].model = 12;
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    uint64_t ext_dyn_hash_after = 0;
    for (int i = 0; i < state->view_count; i++) {
        const shadow_view_desc_t *v = &state->views[i];
        if (v->light_index == 0u) {
            ext_dyn_hash_after = v->dynamic_caster_hash;
        }
    }
    CHECK(ext_dyn_hash_after != ext_dyn_hash_before);
    CHECK(mock.rendered_views >= 1);

    // RF_MIRRORMODEL flips local Y bounds symmetrically across the entity origin.
    ShadowFrontend_Reset(state);
    entity_t asym_normal, asym_mirror;
    memset(&asym_normal, 0, sizeof(asym_normal));
    asym_normal.id = 20;
    asym_normal.model = 0;
    asym_normal.flags = RF_CASTSHADOW;
    VectorSet(asym_normal.origin, 64.0f, 10.0f, 0.0f);
    VectorCopy(asym_normal.origin, asym_normal.oldorigin);
    VectorSet(asym_normal.scale, 1.0f, 2.0f, 1.0f);
    asym_mirror = asym_normal;
    asym_mirror.id = 21;
    asym_mirror.flags |= RF_MIRRORMODEL;

    entity_t mirror_ents[2] = { asym_normal, asym_mirror };
    fd.dlights = &lights[0];
    fd.num_dlights = 1;
    fd.entities = mirror_ents;
    fd.num_entities = 2;
    ShadowFrontend_BuildFrame(state, &fd, NULL, &policy, &ops);
    CHECK(state->caster_count == 2);
    CHECK(fabsf(state->casters[0].bounds[0][1] - state->casters[1].bounds[0][1]) < 0.01f);
    CHECK(fabsf(state->casters[0].bounds[1][1] - state->casters[1].bounds[1][1]) < 0.01f);

    ShadowFrontend_Shutdown(state);
    free(state);
    return 0;
}

static uint32_t test_rt_bvh_lcg(uint32_t *state)
{
    *state = (*state) * 1664525u + 1013904223u;
    return *state;
}

static float test_rt_bvh_randf(uint32_t *state)
{
    return (float)(test_rt_bvh_lcg(state) >> 8) * (1.0f / 16777216.0f);
}

static bool test_rt_bvh_intersect_tri(const vk_rt_bvh_input_tri_t *tri,
                                      const float orig[3], const float dir[3],
                                      float t_min, float t_max,
                                      float *out_t)
{
    float e1[3] = { tri->p1[0] - tri->p0[0], tri->p1[1] - tri->p0[1], tri->p1[2] - tri->p0[2] };
    float e2[3] = { tri->p2[0] - tri->p0[0], tri->p2[1] - tri->p0[1], tri->p2[2] - tri->p0[2] };
    float pvec[3] = {
        dir[1] * e2[2] - dir[2] * e2[1],
        dir[2] * e2[0] - dir[0] * e2[2],
        dir[0] * e2[1] - dir[1] * e2[0],
    };
    float det = e1[0] * pvec[0] + e1[1] * pvec[1] + e1[2] * pvec[2];
    if (fabsf(det) < 1e-8f) {
        return false;
    }
    float inv_det = 1.0f / det;
    float tvec[3] = { orig[0] - tri->p0[0], orig[1] - tri->p0[1], orig[2] - tri->p0[2] };
    float u = (tvec[0] * pvec[0] + tvec[1] * pvec[1] + tvec[2] * pvec[2]) * inv_det;
    if (u < 0.0f || u > 1.0f) {
        return false;
    }
    float qvec[3] = {
        tvec[1] * e1[2] - tvec[2] * e1[1],
        tvec[2] * e1[0] - tvec[0] * e1[2],
        tvec[0] * e1[1] - tvec[1] * e1[0],
    };
    float v = (dir[0] * qvec[0] + dir[1] * qvec[1] + dir[2] * qvec[2]) * inv_det;
    if (v < 0.0f || u + v > 1.0f) {
        return false;
    }
    float t = (e2[0] * qvec[0] + e2[1] * qvec[1] + e2[2] * qvec[2]) * inv_det;
    if (t < t_min || t > t_max) {
        return false;
    }
    *out_t = t;
    return true;
}

static uint32_t test_rt_bvh_max_depth(const vk_rt_bvh_t *bvh, uint32_t idx, uint32_t depth)
{
    if (!bvh || idx >= bvh->num_nodes) {
        return depth;
    }
    const vk_rt_bvh_node_t *n = &bvh->nodes[idx];
    if (n->tri_count > 0u) {
        return depth;
    }
    uint32_t dl = test_rt_bvh_max_depth(bvh, n->first_child_or_tri, depth + 1u);
    uint32_t dr = test_rt_bvh_max_depth(bvh, n->first_child_or_tri + 1u, depth + 1u);
    return dl > dr ? dl : dr;
}

static int test_vk_rt_sah_bvh_build_and_trace(void)
{
    vk_rt_bvh_t bvh;
    VK_RT_BvhInit(&bvh);

    /* 1. Null BVH returns false; empty inputs safely yield empty BVH and zero hits */
    CHECK(!VK_RT_BvhBuild(NULL, NULL, 0u));
    CHECK(VK_RT_BvhBuild(&bvh, NULL, 0u));
    CHECK(bvh.num_nodes == 0u && bvh.num_tris == 0u);
    {
        float o[3] = { 0.0f, 0.0f, 0.0f };
        float d[3] = { 1.0f, 0.0f, 0.0f };
        vk_rt_bvh_hit_t hit;
        CHECK(!VK_RT_BvhTraceRay(&bvh, o, d, 0.01f, 1000.0f, false, &hit));
    }

    /* 2. Degenerate and NaN triangles are filtered cleanly */
    vk_rt_bvh_input_tri_t bad_tris[3] = {
        { { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f }, { 1.0f, 0.0f, 0.0f }, 10u, 0u, 0u },
        { { NAN, 0.0f, 0.0f },  { 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f }, 11u, 0u, 0u },
        { { 5.0f, -2.0f, -2.0f }, { 5.0f, 2.0f, -2.0f }, { 5.0f, 0.0f, 2.0f }, 42u, 7u, 1u },
    };
    CHECK(VK_RT_BvhBuild(&bvh, bad_tris, 3u));
    CHECK(bvh.num_tris == 1u);
    CHECK(bvh.num_nodes >= 1u);
    {
        float o[3] = { 0.0f, 0.0f, 0.0f };
        float d[3] = { 1.0f, 0.0f, 0.0f };
        vk_rt_bvh_hit_t hit;
        CHECK(VK_RT_BvhTraceRay(&bvh, o, d, 0.01f, 100.0f, false, &hit));
        CHECK(hit.tri_index == 42u);
        CHECK(hit.mat_id == 7u);
        CHECK_NEAR(hit.t, 5.0f, 1e-4);
        CHECK(hit.u >= 0.0f && hit.v >= 0.0f && (hit.u + hit.v) <= 1.0001f);
        /* Respect t_max and t_min bounds */
        CHECK(!VK_RT_BvhTraceRay(&bvh, o, d, 0.01f, 4.5f, false, &hit));
        CHECK(!VK_RT_BvhTraceRay(&bvh, o, d, 5.5f, 100.0f, false, &hit));
    }

    /* 3. 2000-triangle randomized stress test: exact BVH vs brute-force agreement */
    const uint32_t kNumTris = 2000u;
    vk_rt_bvh_input_tri_t *tris =
        (vk_rt_bvh_input_tri_t *)malloc(kNumTris * sizeof(*tris));
    CHECK(tris != NULL);
    uint32_t rng = 0x51A7C0DEu;
    for (uint32_t i = 0; i < kNumTris; ++i) {
        float cx = (test_rt_bvh_randf(&rng) - 0.5f) * 512.0f;
        float cy = (test_rt_bvh_randf(&rng) - 0.5f) * 512.0f;
        float cz = (test_rt_bvh_randf(&rng) - 0.5f) * 256.0f;
        float s  = 6.0f + test_rt_bvh_randf(&rng) * 28.0f;
        tris[i].p0[0] = cx;
        tris[i].p0[1] = cy;
        tris[i].p0[2] = cz;
        tris[i].p1[0] = cx + (test_rt_bvh_randf(&rng) - 0.5f) * s;
        tris[i].p1[1] = cy + (test_rt_bvh_randf(&rng) - 0.5f) * s;
        tris[i].p1[2] = cz + (test_rt_bvh_randf(&rng) - 0.5f) * s;
        tris[i].p2[0] = cx + (test_rt_bvh_randf(&rng) - 0.5f) * s;
        tris[i].p2[1] = cy + (test_rt_bvh_randf(&rng) - 0.5f) * s;
        tris[i].p2[2] = cz + (test_rt_bvh_randf(&rng) - 0.5f) * s;
        tris[i].tri_index = i;
        tris[i].mat_id = i & 15u;
        tris[i].flags = 0u;
    }

    CHECK(VK_RT_BvhBuild(&bvh, tris, kNumTris));
    CHECK(bvh.num_nodes > 1u && bvh.num_tris > 1900u);
    /* Tree depth must stay safely under the 48-entry GPU compute stack */
    uint32_t max_depth = test_rt_bvh_max_depth(&bvh, 0u, 1u);
    CHECK(max_depth <= 44u);

    uint32_t hit_count = 0u;
    for (uint32_t r = 0; r < 256u; ++r) {
        float orig[3] = {
            (test_rt_bvh_randf(&rng) - 0.5f) * 600.0f,
            (test_rt_bvh_randf(&rng) - 0.5f) * 600.0f,
            (test_rt_bvh_randf(&rng) - 0.5f) * 300.0f,
        };
        float target[3] = {
            (test_rt_bvh_randf(&rng) - 0.5f) * 320.0f,
            (test_rt_bvh_randf(&rng) - 0.5f) * 320.0f,
            (test_rt_bvh_randf(&rng) - 0.5f) * 180.0f,
        };
        float dir[3] = {
            target[0] - orig[0],
            target[1] - orig[1],
            target[2] - orig[2],
        };
        float len = sqrtf(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
        if (len < 1e-3f) {
            continue;
        }
        dir[0] /= len; dir[1] /= len; dir[2] /= len;

        bool ref_hit = false;
        float ref_t = 2000.0f;
        for (uint32_t i = 0; i < kNumTris; ++i) {
            float t = 0.0f;
            if (test_rt_bvh_intersect_tri(&tris[i], orig, dir, 0.05f, ref_t, &t)) {
                ref_hit = true;
                ref_t = t;
            }
        }

        vk_rt_bvh_hit_t bvh_hit;
        bool got_hit = VK_RT_BvhTraceRay(&bvh, orig, dir, 0.05f, 2000.0f, false, &bvh_hit);
        CHECK(got_hit == ref_hit);
        if (ref_hit) {
            hit_count++;
            CHECK_NEAR(bvh_hit.t, ref_t, 1e-3);
            vk_rt_bvh_hit_t any_hit_res;
            CHECK(VK_RT_BvhTraceRay(&bvh, orig, dir, 0.05f, ref_t + 0.5f, true, &any_hit_res));
        } else {
            vk_rt_bvh_hit_t any_hit_res;
            CHECK(!VK_RT_BvhTraceRay(&bvh, orig, dir, 0.05f, 2000.0f, true, &any_hit_res));
        }
    }
    CHECK(hit_count >= 40u);

    /* 4. Fast per-frame dynamic-entity SAH builder must produce exact ray agreement */
    CHECK(!VK_RT_BvhBuildFast(NULL, NULL, 0u));
    CHECK(VK_RT_BvhBuildFast(&bvh, NULL, 0u));
    CHECK(bvh.num_nodes == 0u && bvh.num_tris == 0u);

    CHECK(VK_RT_BvhBuildFast(&bvh, tris, kNumTris));
    CHECK(bvh.num_nodes > 1u && bvh.num_tris > 1900u);
    CHECK(test_rt_bvh_max_depth(&bvh, 0u, 1u) <= 44u);
    uint32_t fast_hits = 0u;
    for (uint32_t r = 0; r < 128u; ++r) {
        float orig[3] = {
            (test_rt_bvh_randf(&rng) - 0.5f) * 600.0f,
            (test_rt_bvh_randf(&rng) - 0.5f) * 600.0f,
            (test_rt_bvh_randf(&rng) - 0.5f) * 300.0f,
        };
        float target[3] = {
            (test_rt_bvh_randf(&rng) - 0.5f) * 320.0f,
            (test_rt_bvh_randf(&rng) - 0.5f) * 320.0f,
            (test_rt_bvh_randf(&rng) - 0.5f) * 180.0f,
        };
        float dir[3] = {
            target[0] - orig[0],
            target[1] - orig[1],
            target[2] - orig[2],
        };
        float len = sqrtf(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
        if (len < 1e-3f) {
            continue;
        }
        dir[0] /= len; dir[1] /= len; dir[2] /= len;

        bool ref_hit = false;
        float ref_t = 2000.0f;
        for (uint32_t i = 0; i < kNumTris; ++i) {
            float t = 0.0f;
            if (test_rt_bvh_intersect_tri(&tris[i], orig, dir, 0.05f, ref_t, &t)) {
                ref_hit = true;
                ref_t = t;
            }
        }

        vk_rt_bvh_hit_t bvh_hit;
        bool got_hit = VK_RT_BvhTraceRay(&bvh, orig, dir, 0.05f, 2000.0f, false, &bvh_hit);
        CHECK(got_hit == ref_hit);
        if (ref_hit) {
            fast_hits++;
            CHECK_NEAR(bvh_hit.t, ref_t, 1e-3);
            vk_rt_bvh_hit_t any_hit_res;
            CHECK(VK_RT_BvhTraceRay(&bvh, orig, dir, 0.05f, ref_t + 0.5f, true, &any_hit_res));
        } else {
            vk_rt_bvh_hit_t any_hit_res;
            CHECK(!VK_RT_BvhTraceRay(&bvh, orig, dir, 0.05f, 2000.0f, true, &any_hit_res));
        }
    }
    CHECK(fast_hits >= 20u);

    free(tris);
    VK_RT_BvhFree(&bvh);
    CHECK(bvh.nodes == NULL && bvh.tris == NULL && bvh.num_nodes == 0u);
    return 0;
}

static int test_round5_material_and_gltf_regressions(void)
{
    /* 1. R_Material_ParseMatBuffer must reject NaN, Inf, and non-numeric float tokens */
    {
        r_mat_override_t ovr;
        const char *bad_mat =
            "roughness nan\n"
            "metallic inf\n"
            "normalScale -inf\n"
            "ior not_a_number\n"
            "clearcoat_strength NaN\n"
            "wetness_scale 1.25\n";
        CHECK(R_Material_ParseMatBuffer(bad_mat, &ovr));
        CHECK(!ovr.has_roughness);
        CHECK(!ovr.has_metallic);
        CHECK(!ovr.has_normal_scale);
        CHECK(!ovr.has_ior);
        CHECK(!ovr.has_clearcoat_strength);
        CHECK(ovr.has_wetness_scale && fabsf(ovr.wetness_scale - 1.25f) < 1e-4f);
    }

    /* 2. R_Gltf_EvaluatePose single-pass O(N) topological hierarchy on reverse-ordered
     *    chain (0 -> parent 1 -> parent 2 -> parent 3 -> root -1) and cycle guard (4 <-> 5). */
    {
        r_gltf_joint_t joints[6];
        memset(joints, 0, sizeof(joints));
        for (int i = 0; i < 6; ++i) {
            joints[i].rotation[3] = 1.0f;
            VectorSet(joints[i].scale, 1.0f, 1.0f, 1.0f);
            joints[i].inv_bind_mat[0]  = 1.0f;
            joints[i].inv_bind_mat[5]  = 1.0f;
            joints[i].inv_bind_mat[10] = 1.0f;
            joints[i].inv_bind_mat[15] = 1.0f;
        }
        joints[0].parent = 1;  VectorSet(joints[0].translation, 1.0f, 0.0f, 0.0f);
        joints[1].parent = 2;  VectorSet(joints[1].translation, 2.0f, 0.0f, 0.0f);
        joints[2].parent = 3;  VectorSet(joints[2].translation, 4.0f, 0.0f, 0.0f);
        joints[3].parent = -1; VectorSet(joints[3].translation, 8.0f, 0.0f, 0.0f);
        joints[4].parent = 5;  VectorSet(joints[4].translation, 16.0f, 0.0f, 0.0f);
        joints[5].parent = 4;  VectorSet(joints[5].translation, 32.0f, 0.0f, 0.0f);

        r_gltf_model_t gm;
        memset(&gm, 0, sizeof(gm));
        gm.joints = joints;
        gm.num_joints = 6u;

        float mats[6 * 16];
        R_Gltf_EvaluatePose(&gm, 0u, 0.0f, mats);
        CHECK_NEAR(mats[3 * 16 + 12], 8.0f,  1e-4f);
        CHECK_NEAR(mats[2 * 16 + 12], 12.0f, 1e-4f);
        CHECK_NEAR(mats[1 * 16 + 12], 14.0f, 1e-4f);
        CHECK_NEAR(mats[0 * 16 + 12], 15.0f, 1e-4f);
        /* Cyclic joints 4 <-> 5 must keep local translations without infinite recursion */
        CHECK_NEAR(mats[4 * 16 + 12], 16.0f, 1e-4f);
        CHECK_NEAR(mats[5 * 16 + 12], 32.0f, 1e-4f);
    }

    return 0;
}

static int test_round6_sidecar_spotlight_dlight_fields(void)
{
    /* Verify R_MapLights_AppendToDlights populates dl->sphere, dl->conecos,
     * dl->cookie_index, and dl->cookie_rotation for sidecar spotlights. */
    const char *spot_json =
        "{\n"
        "  \"lights\": [\n"
        "    {\n"
        "      \"origin\": [120, -40, 88],\n"
        "      \"color\": [1.0, 0.8, 0.4],\n"
        "      \"radius\": 320,\n"
        "      \"intensity\": 1.75,\n"
        "      \"shadow\": true,\n"
        "      \"direction\": [1, 0, 0],\n"
        "      \"cone\": 60,\n"
        "      \"cookie\": \"grate\",\n"
        "      \"cookie_rotation\": 1.25\n"
        "    },\n"
        "    {\n"
        "      \"origin\": [32, 64, 16],\n"
        "      \"radius\": 180\n"
        "    }\n"
        "  ]\n"
        "}\n";

    R_PresentationFX_ResetMap(NULL, NULL);
    CHECK(R_MapLights_LoadFromJson(spot_json));

    dlight_t out[4];
    memset(out, 0, sizeof(out));
    const vec3_t vieworg = { 0.0f, 0.0f, 32.0f };
    int count = R_MapLights_AppendToDlights(vieworg, true, false, out, 0, 4);
    CHECK(count == 2);

    /* Spotlight entry */
    CHECK(out[0].light_type == DLIGHT_SPOT);
    CHECK_NEAR(out[0].sphere[0], 120.0f, 1e-4f);
    CHECK_NEAR(out[0].sphere[1], -40.0f, 1e-4f);
    CHECK_NEAR(out[0].sphere[2],  88.0f, 1e-4f);
    CHECK_NEAR(out[0].sphere[3], 320.0f, 1e-4f);
    const float expected_cos = cosf(DEG2RAD(30.0f));
    CHECK_NEAR(out[0].conecos, expected_cos, 1e-4f);
    CHECK_NEAR(out[0].cone[3], expected_cos, 1e-4f);
    CHECK_NEAR(out[0].spot.cos_total_width, expected_cos, 1e-4f);
    CHECK(out[0].cookie_index == R_COOKIE_GRATE_SPOT);
    CHECK_NEAR(out[0].cookie_rotation, 1.25f, 1e-4f);
    CHECK(out[0].shadow == DL_SHADOW_LIGHT);

    /* Omnidirectional sphere light entry also populates dl->sphere */
    CHECK(out[1].light_type == DLIGHT_SPHERE);
    CHECK_NEAR(out[1].sphere[0],  32.0f, 1e-4f);
    CHECK_NEAR(out[1].sphere[1],  64.0f, 1e-4f);
    CHECK_NEAR(out[1].sphere[2],  16.0f, 1e-4f);
    CHECK_NEAR(out[1].sphere[3], 180.0f, 1e-4f);

    R_PresentationFX_ResetMap(NULL, NULL);
    return 0;
}

static int test_round7_portal_handedness_and_mip_churn(void)
{
    /* 1. Linked portal with non-zero dst_angles must preserve right-handed camera
     *    mapping (det = +1) instead of mirroring horizontal offsets/yaw. */
    {
        r_portal_desc_t desc;
        memset(&desc, 0, sizeof(desc));
        desc.active = true;
        desc.kind = R_PORTAL_KIND_PORTAL;
        VectorSet(desc.src_origin, 0.0f, 0.0f, 0.0f);
        VectorSet(desc.src_normal, 1.0f, 0.0f, 0.0f);
        desc.src_dist = 0.0f;
        VectorSet(desc.dst_origin, 1000.0f, 0.0f, 0.0f);
        VectorSet(desc.dst_angles, 0.0f, 90.0f, 0.0f); /* dn=(0,1,0), dr=(1,0,0), du=(0,0,1) */
        AngleVectors(desc.dst_angles, desc.dst_normal, NULL, NULL);
        desc.dst_dist = DotProduct(desc.dst_origin, desc.dst_normal);

        /* Source tangent frame for sn=(1,0,0) has sr=(0,-1,0), su=(0,0,1).
         * Camera at (100, -20, 0) has lx=+20, ly=0, lz=+100 -> dst vieworg =
         * dst_origin - 20*dr - 100*dn = (980, -100, 0). Looking at yaw=160 deg
         * (20 deg clockwise from looking straight into portal at 180 deg) must
         * look 20 deg clockwise from dst_angles.yaw=90 -> yaw=70 deg (not 110!). */
        vec3_t cam_org = { 100.0f, -20.0f, 0.0f };
        vec3_t cam_ang = { 0.0f, 160.0f, 0.0f };
        r_portal_subview_t sv;
        CHECK(R_Portals_BuildSubview(&desc, cam_org, cam_ang, 90.0f, 60.0f,
                                     1280u, 720u, 0.5f, 0u, &sv));
        CHECK(!sv.flip_cull);
        CHECK_NEAR(sv.vieworg[0], 980.0f, 0.05f);
        CHECK_NEAR(sv.vieworg[1], -100.0f, 0.05f);
        CHECK_NEAR(sv.vieworg[2], 0.0f, 0.05f);
        CHECK_NEAR(sv.viewangles[1], 70.0f, 0.5f);
    }

    /* 2. MipStream hash table backward-shift deletion must survive >2x table capacity
     *    in register/unregister churn without tombstone saturation or lost lookups. */
    {
        R_MipStream_Reset();
        for (qhandle_t h = 1; h <= 64; ++h) {
            char name[48];
            snprintf(name, sizeof(name), "textures/persist_%d.wal", (int)h);
            R_MipStream_RegisterTexture(h, name, 512, 512, 64, 64, 8192u, 262144u, false);
        }

        for (qhandle_t c = 0; c < 20000; ++c) {
            qhandle_t tmp = 1000 + c;
            R_MipStream_RegisterTexture(tmp, "textures/temp.wal", 256, 256, 64, 64,
                                        4096u, 65536u, false);
            R_MipStream_UnregisterTexture(tmp);
        }

        /* All 64 persistent textures must remain findable and upgradeable. */
        uint64_t frame = 100u;
        for (qhandle_t h = 1; h <= 64; ++h) {
            R_MipStream_Touch(h, 16.0f + (float)h, frame);
        }
        uint32_t upgraded = 0;
        for (int i = 0; i < 64; ++i) {
            qhandle_t nh = 0;
            char nm[64];
            if (!R_MipStream_PopNextUpgrade(frame, &nh, nm, sizeof(nm)))
                break;
            CHECK(nh >= 1 && nh <= 64);
            R_MipStream_MarkFullResident(nh, frame);
            upgraded++;
        }
        CHECK(upgraded == 64u);

        /* Newly inserted handle after heavy churn must also resolve immediately. */
        R_MipStream_RegisterTexture(99999, "textures/post_churn.wal", 512, 512, 64, 64,
                                    8192u, 262144u, false);
        R_MipStream_Touch(99999, 8.0f, frame + 1u);
        qhandle_t post_h = 0;
        char post_name[64];
        CHECK(R_MipStream_PopNextUpgrade(frame + 1u, &post_h, post_name, sizeof(post_name)));
        CHECK(post_h == 99999);

        R_MipStream_Reset();
    }

    return 0;
}

static int test_round8_renderer_regressions(void)
{
    /* 1. KTX2 BC5 decode must write B=0 (matching DDS BC5 convention for normal Z reconstruction). */
    {
        byte bc5_block[16];
        memset(bc5_block, 0, sizeof(bc5_block));
        bc5_block[0] = 128u; bc5_block[1] = 128u; /* R = 128 */
        bc5_block[8] = 64u;  bc5_block[9] = 64u;  /* G = 64 */
        r_compressed_image_t img;
        memset(&img, 0, sizeof(img));
        img.format = R_TEX_FMT_BC5_UNORM;
        img.width = 4u;
        img.height = 4u;
        img.mip_count = 1u;
        img.mips[0].width = 4u;
        img.mips[0].height = 4u;
        img.mips[0].offset = 0u;
        img.mips[0].size = sizeof(bc5_block);
        img.data = bc5_block;
        img.data_size = sizeof(bc5_block);

        byte *rgba = NULL;
        bool has_alpha = true;
        CHECK(R_DecodeCompressedToRGBA(&img, &rgba, &has_alpha, malloc) == Q_ERR_SUCCESS);
        CHECK(rgba != NULL && !has_alpha);
        CHECK(rgba[0] == 128u && rgba[1] == 64u && rgba[2] == 0u && rgba[3] == 255u);
        free(rgba);
    }

    /* 2. Render graph: WAW barriers, repeated R_RG_Compile idempotence, and physical-alias old_state. */
    {
        r_rg_pool_t pool;
        R_RG_PoolInit(&pool, 4, 32ULL * 1024ULL * 1024ULL);
        r_rg_t rg;
        R_RG_BeginFrame(&rg);
        r_rg_image_desc_t desc = { 640, 360, 1u, 1u,
                                   R_RG_USAGE_COLOR_ATTACH | R_RG_USAGE_SAMPLED,
                                   1024ULL * 1024ULL };
        uint32_t t0 = R_RG_DeclareTransient(&rg, "t0", &desc);
        uint32_t t1 = R_RG_DeclareTransient(&rg, "t1", &desc);
        uint32_t t2 = R_RG_DeclareTransient(&rg, "t2", &desc);

        /* Pass 0 writes t0; Pass 1 ALSO writes t0 (WAW!); Pass 2 reads t0 & writes t1;
         * Pass 3 writes t2 which aliases t0's physical slot (must transition from SHADER_READ). */
        uint32_t p0 = R_RG_AddPass(&rg, "p0", R_RG_PASS_GRAPHICS, false);
        R_RG_PassWrite(&rg, p0, t0, R_RG_STATE_COLOR_WRITE);
        uint32_t p1 = R_RG_AddPass(&rg, "p1", R_RG_PASS_GRAPHICS, false);
        R_RG_PassWrite(&rg, p1, t0, R_RG_STATE_COLOR_WRITE);
        uint32_t p2 = R_RG_AddPass(&rg, "p2", R_RG_PASS_GRAPHICS, false);
        R_RG_PassRead(&rg, p2, t0, R_RG_STATE_SHADER_READ);
        R_RG_PassWrite(&rg, p2, t1, R_RG_STATE_COLOR_WRITE);
        uint32_t p3 = R_RG_AddPass(&rg, "p3", R_RG_PASS_GRAPHICS, false);
        R_RG_PassWrite(&rg, p3, t2, R_RG_STATE_COLOR_WRITE);

        CHECK(R_RG_Compile(&rg, &pool, 1, 1000, NULL, NULL));
        CHECK(rg.resources[t2].physical_slot == rg.resources[t0].physical_slot);

        bool saw_waw = false;
        bool saw_alias_war = false;
        for (uint32_t b = 0; b < rg.barrier_count; ++b) {
            const r_rg_barrier_t *bar = &rg.barriers[b];
            if (bar->pass_index == p1 && bar->resource_id == t0 &&
                bar->old_state == R_RG_STATE_COLOR_WRITE &&
                bar->new_state == R_RG_STATE_COLOR_WRITE) {
                saw_waw = true;
            }
            if (bar->pass_index == p3 && bar->resource_id == t2 &&
                bar->old_state == R_RG_STATE_SHADER_READ &&
                bar->new_state == R_RG_STATE_COLOR_WRITE) {
                saw_alias_war = true;
            }
        }
        CHECK(saw_waw);
        CHECK(saw_alias_war);

        uint32_t first_count = rg.barrier_count;
        CHECK(R_RG_Compile(&rg, &pool, 2, 1016, NULL, NULL));
        CHECK(rg.barrier_count == first_count);
    }

    /* 3. RenderQueue CaptureAndSubmit invalidates stale LightPoint cache across frames. */
    {
        CHECK(R_RenderQueue_Init(false));
        refdef_t fd;
        memset(&fd, 0, sizeof(fd));
        fd.width = 640;
        fd.height = 480;
        const r_frame_snapshot_t *s1 = R_RenderQueue_CaptureAndSubmit(&fd, NULL, NULL);
        CHECK(s1 != NULL);
        vec3_t pos = { 10.0f, 20.0f, 30.0f };
        vec3_t col = { 0.8f, 0.7f, 0.6f };
        vec3_t out = { 0.0f, 0.0f, 0.0f };
        R_RenderQueue_CacheLightPoint(pos, col, 0u);
        CHECK(R_RenderQueue_QueryCachedLightPoint(pos, out, 64.0f));
        const r_frame_snapshot_t *s2 = R_RenderQueue_CaptureAndSubmit(&fd, NULL, NULL);
        CHECK(s2 != NULL);
        CHECK(!R_RenderQueue_QueryCachedLightPoint(pos, out, 64.0f));
        R_RenderQueue_Shutdown();
    }

    /* 4. glTF EvaluatePose > 32 joints heap path & JOINTS_0 without skins guard. */
    {
        const uint32_t nj = 48u;
        r_gltf_joint_t *joints = (r_gltf_joint_t *)calloc(nj, sizeof(*joints));
        float *out_mats = (float *)calloc((size_t)nj * 16u, sizeof(float));
        CHECK(joints != NULL && out_mats != NULL);
        for (uint32_t j = 0; j < nj; ++j) {
            joints[j].parent = (j == 0u) ? -1 : (int)(j - 1u);
            VectorSet(joints[j].translation, 1.0f, 0.0f, 0.0f);
            Vector4Set(joints[j].rotation, 0.0f, 0.0f, 0.0f, 1.0f);
            VectorSet(joints[j].scale, 1.0f, 1.0f, 1.0f);
            joints[j].inv_bind_mat[0] = 1.0f;
            joints[j].inv_bind_mat[5] = 1.0f;
            joints[j].inv_bind_mat[10] = 1.0f;
            joints[j].inv_bind_mat[15] = 1.0f;
        }
        r_gltf_model_t model;
        memset(&model, 0, sizeof(model));
        model.joints = joints;
        model.num_joints = nj;
        R_Gltf_EvaluatePose(&model, 0u, 0.0f, out_mats);
        /* Joint 47 accumulates 48 * (+1, 0, 0) translation -> tx == 48.0 */
        CHECK_NEAR(out_mats[(size_t)(nj - 1u) * 16u + 12u], 48.0f, 1e-3f);
        free(joints);
        free(out_mats);
    }

    {
        /* Minimal GLB with JOINTS_0 + WEIGHTS_0 accessors but NO skins[] array:
         * loader must succeed with has_skinning == false. */
        static const float pos_data[9] = { 0,0,0, 1,0,0, 0,1,0 };
        static const uint8_t j_data[12] = { 0,0,0,0, 0,0,0,0, 0,0,0,0 };
        static const float w_data[12] = { 1,0,0,0, 1,0,0,0, 1,0,0,0 };
        byte bin[128];
        memset(bin, 0, sizeof(bin));
        memcpy(bin + 0, pos_data, sizeof(pos_data));     /* 36 B at 0 */
        memcpy(bin + 36, j_data, sizeof(j_data));        /* 12 B at 36 */
        memcpy(bin + 48, w_data, sizeof(w_data));        /* 48 B at 48 */
        const char *json =
            "{\"asset\":{\"version\":\"2.0\"},"
            "\"buffers\":[{\"byteLength\":96}],"
            "\"bufferViews\":["
            "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36},"
            "{\"buffer\":0,\"byteOffset\":36,\"byteLength\":12},"
            "{\"buffer\":0,\"byteOffset\":48,\"byteLength\":48}],"
            "\"accessors\":["
            "{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},"
            "{\"bufferView\":1,\"componentType\":5121,\"count\":3,\"type\":\"VEC4\"},"
            "{\"bufferView\":2,\"componentType\":5126,\"count\":3,\"type\":\"VEC4\"}],"
            "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0,\"JOINTS_0\":1,\"WEIGHTS_0\":2}}]}]}";
        uint32_t jlen = (uint32_t)strlen(json);
        uint32_t jpad = (jlen + 3u) & ~3u;
        uint32_t blen = 96u;
        uint32_t total = 12u + 8u + jpad + 8u + blen;
        byte *glb = (byte *)calloc(1, total);
        CHECK(glb != NULL);
        WL32(glb + 0, 0x46546C67u); /* "glTF" */
        WL32(glb + 4, 2u);
        WL32(glb + 8, total);
        WL32(glb + 12, jpad);
        WL32(glb + 16, 0x4E4F534Au); /* "JSON" */
        memcpy(glb + 20, json, jlen);
        memset(glb + 20 + jlen, ' ', jpad - jlen);
        uint32_t bofs = 20u + jpad;
        WL32(glb + bofs + 0, blen);
        WL32(glb + bofs + 4, 0x004E4942u); /* "BIN\0" */
        memcpy(glb + bofs + 8, bin, blen);

        r_gltf_model_t gm;
        memset(&gm, 0, sizeof(gm));
        CHECK(R_Gltf_LoadFromMemory(glb, total, NULL, 0u, "noskin.glb", &gm));
        CHECK(gm.num_primitives == 1u && gm.num_joints == 0u);
        CHECK(!gm.primitives[0].has_skinning);
        R_Gltf_Free(&gm);
        free(glb);
    }

    return 0;
}

int main(void)
{
    if (test_cvar_sync_transitive_and_isolated())
        return 1;
    if (test_cvar_sync_dynamic_scale_unregister_and_settle())
        return 1;
    if (test_view_setup_projection())
        return 1;
    if (test_dds_decoder())
        return 1;
    if (test_dof_dispatch_math())
        return 1;
    if (test_blendo_planar_shadows())
        return 1;
    if (test_bloom_params_math())
        return 1;
    if (test_hdr_and_gamma_params_math())
        return 1;
    if (test_crt_params_math())
        return 1;
    if (test_voodoo_params_math())
        return 1;
    if (test_retro_modes_params_and_palette_lut())
        return 1;
    if (test_shadow_frontend_view_cull())
        return 1;
    if (test_shadow_frontend_page_budget_and_wide_cone())
        return 1;
    if (test_shadow_frontend_per_face_isolation_and_flicker_cache())
        return 1;
    if (test_shadow_frontend_perf06_memory_and_hash_invariance())
        return 1;
    if (test_shadow_frontend_perf06_frustum_cull_lod_and_budget())
        return 1;
    if (test_shadow_frontend_handedness_and_sun_culling())
        return 1;
    if (test_shadow_frontend_motion_tracking_and_static_reuse())
        return 1;
    if (test_shadow_frontend_sun_slots_cone_twophase_and_robustness())
        return 1;
    if (test_shadow_frontend_filter_recycle_and_compact_pages())
        return 1;
    if (test_shadow_frontend_csm_invariance_lod_hysteresis_and_moving_static_skip())
        return 1;
    if (test_shadow_frontend_hierarchical_cull_pssm_and_cone_guard())
        return 1;
    if (test_shadow_frontend_own_player_carried_weapon_and_mirror_bounds())
        return 1;
    if (test_perf07_view_proj_and_push_equivalence())
        return 1;
    if (test_perf07_light_cluster_frustum_and_stress())
        return 1;
    if (test_perf12_hw_caps_program_key_rg_and_clusters())
        return 1;
    if (test_perf08_dds_bcn_mip_chains())
        return 1;
    if (test_rend03_rend04_msaa_and_render_scale())
        return 1;
    if (test_rend06_rend07_decals_particles_reflect_shadows_znear())
        return 1;
    if (test_rend08_rend09_linear_hdr_output_and_presentation_fx())
        return 1;
    if (test_rend11_realtime_lighting_and_shadows())
        return 1;
    if (test_rend12_volumetrics())
        return 1;
    if (test_fog_heightfog_and_volumetric_replacement())
        return 1;
    if (test_rend10_pbr_materials_tangents_and_ibl())
        return 1;
    if (test_rend14_ssr_and_contact_shadows())
        return 1;
    if (test_rend15_cookies_ies_coronas_and_gi())
        return 1;
    if (test_rend16_extended_pbr_sss_clearcoat_wetness())
        return 1;
    if (test_rend17_portals_mirrors_cameras_and_lru())
        return 1;
    if (test_rend18_bluenoise_vogel_smoke_and_lut())
        return 1;
    if (test_rend19_cas_and_taa_reprojection())
        return 1;
    if (test_rend20_model_subdivision_and_gltf())
        return 1;
    if (test_perf13_residency_mipstream_and_shadow_budget())
        return 1;
    if (test_adversarial_regressions_rend14_to_perf13())
        return 1;
    if (test_player_visibility_outlines_and_rimlights())
        return 1;
    if (test_liquid_scene())
        return 1;
    if (test_liquid_volume())
        return 1;
    if (test_liquid_flow())
        return 1;
    if (test_liquid_ripple_timing())
        return 1;
    if (test_enhanced_liquids_and_refraction())
        return 1;
    if (test_optimization_round_regressions())
        return 1;
    if (test_round2_renderer_regressions())
        return 1;
    if (test_rend_perf_polish_regressions())
        return 1;
    if (test_camera_motion_blur())
        return 1;
    if (test_vk_rt_sah_bvh_build_and_trace())
        return 1;
    if (test_round5_material_and_gltf_regressions())
        return 1;
    if (test_round6_sidecar_spotlight_dlight_fields())
        return 1;
    if (test_round7_portal_handedness_and_mip_churn())
        return 1;
    if (test_round8_renderer_regressions())
        return 1;
#if USE_VULKAN
    if (test_qvk_loader_lifecycle())
        return 1;
#endif
    return 0;
}
