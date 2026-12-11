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
#include "renderer/cvar_sync.h"
#include "renderer/dds.h"
#include "renderer/view_setup.h"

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

int main(void)
{
    if (test_cvar_sync_transitive_and_isolated())
        return 1;
    if (test_view_setup_projection())
        return 1;
    if (test_dds_decoder())
        return 1;
#if USE_VULKAN
    if (test_qvk_loader_lifecycle())
        return 1;
#endif
    return 0;
}
