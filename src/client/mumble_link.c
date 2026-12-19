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
*/

#include "client/mumble_link.h"

#include <math.h>
#include <string.h>

#define QUAKE_TO_METERS 0.0254f

void MumbleLink_ConvertPosition(const float q_pos[3], float out_mumble[3])
{
    if (!q_pos || !out_mumble)
        return;
    /* Quake (+X forward, +Y left, +Z up) -> Mumble (+X right, +Y up, +Z forward) */
    out_mumble[0] = -q_pos[1] * QUAKE_TO_METERS;
    out_mumble[1] =  q_pos[2] * QUAKE_TO_METERS;
    out_mumble[2] =  q_pos[0] * QUAKE_TO_METERS;
}

void MumbleLink_ConvertDirection(const float q_dir[3], float out_mumble[3])
{
    if (!q_dir || !out_mumble)
        return;
    float x = -q_dir[1];
    float y =  q_dir[2];
    float z =  q_dir[0];
    float len = sqrtf(x * x + y * y + z * z);
    if (len > 1e-6f) {
        out_mumble[0] = x / len;
        out_mumble[1] = y / len;
        out_mumble[2] = z / len;
    } else {
        out_mumble[0] = 0.0f;
        out_mumble[1] = 0.0f;
        out_mumble[2] = 1.0f;
    }
}

#ifndef FNTECH2_MUMBLE_LINK_PURE_ONLY

#include "shared/shared.h"
#include "common/common.h"
#include "common/cvar.h"

#include <wchar.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <fcntl.h>
#include <stdio.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

/* Public Mumble Link v2 shared-memory layout. */
typedef struct {
    uint32_t uiVersion;
    uint32_t uiTick;
    float    fAvatarPosition[3];
    float    fAvatarFront[3];
    float    fAvatarTop[3];
    wchar_t  name[256];
    float    fCameraPosition[3];
    float    fCameraFront[3];
    float    fCameraTop[3];
    wchar_t  identity[256];
    uint32_t context_len;
    uint8_t  context[256];
    wchar_t  description[2048];
} mumble_linked_mem_t;

static cvar_t              *s_mumble_link;
static mumble_linked_mem_t *g_mumble_mem;
static unsigned             g_mumble_last_open_try_ms;
static bool                 g_mumble_open_tried;
#ifdef _WIN32
static HANDLE               g_mumble_map;
#else
static int                  g_mumble_fd = -1;
#endif

static void MumbleLink_CopyAsciiToWide(wchar_t *dst, size_t dst_count, const char *src)
{
    if (!dst || dst_count == 0)
        return;
    size_t i = 0;
    if (src) {
        for (; src[i] && i + 1 < dst_count; i++) {
            dst[i] = (wchar_t)(unsigned char)src[i];
        }
    }
    dst[i] = L'\0';
}

static bool MumbleLink_Open(void)
{
    if (g_mumble_mem)
        return true;

#ifdef _WIN32
    g_mumble_map = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, L"MumbleLink");
    if (!g_mumble_map) {
        g_mumble_map = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE,
                                          0, (DWORD)sizeof(mumble_linked_mem_t), L"MumbleLink");
    }
    if (!g_mumble_map)
        return false;
    g_mumble_mem = (mumble_linked_mem_t *)MapViewOfFile(
        g_mumble_map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(mumble_linked_mem_t));
    if (!g_mumble_mem) {
        CloseHandle(g_mumble_map);
        g_mumble_map = NULL;
        return false;
    }
#else
    char shm_name[64];
    snprintf(shm_name, sizeof(shm_name), "/MumbleLink.%u", (unsigned)getuid());
    g_mumble_fd = shm_open(shm_name, O_RDWR, S_IRUSR | S_IWUSR);
    if (g_mumble_fd < 0)
        return false;
    struct stat st;
    if (fstat(g_mumble_fd, &st) != 0 || (size_t)st.st_size < sizeof(mumble_linked_mem_t)) {
        close(g_mumble_fd);
        g_mumble_fd = -1;
        return false;
    }
    void *ptr = mmap(NULL, sizeof(mumble_linked_mem_t), PROT_READ | PROT_WRITE,
                     MAP_SHARED, g_mumble_fd, 0);
    if (ptr == MAP_FAILED) {
        close(g_mumble_fd);
        g_mumble_fd = -1;
        return false;
    }
    g_mumble_mem = (mumble_linked_mem_t *)ptr;
#endif

    memset(g_mumble_mem, 0, sizeof(*g_mumble_mem));
    g_mumble_mem->uiVersion = 2;
    MumbleLink_CopyAsciiToWide(g_mumble_mem->name, 256, "fnTech2");
    MumbleLink_CopyAsciiToWide(g_mumble_mem->description, 2048,
                               "fnTech2 positional audio link");
    return true;
}

static void MumbleLink_Close(void)
{
    if (g_mumble_mem) {
        g_mumble_mem->uiVersion = 0;
#ifdef _WIN32
        UnmapViewOfFile(g_mumble_mem);
#else
        munmap(g_mumble_mem, sizeof(mumble_linked_mem_t));
#endif
        g_mumble_mem = NULL;
    }
#ifdef _WIN32
    if (g_mumble_map) {
        CloseHandle(g_mumble_map);
        g_mumble_map = NULL;
    }
#else
    if (g_mumble_fd >= 0) {
        close(g_mumble_fd);
        g_mumble_fd = -1;
    }
#endif
}

static void s_mumble_link_changed(cvar_t *self)
{
    if (!self || !self->integer) {
        MumbleLink_Close();
    } else {
        MumbleLink_Open();
    }
}

void MumbleLink_Init(void)
{
    s_mumble_link = Cvar_Get("s_mumble_link", "0", CVAR_ARCHIVE);
    s_mumble_link->changed = s_mumble_link_changed;
    if (s_mumble_link->integer) {
        MumbleLink_Open();
    }
}

void MumbleLink_Shutdown(void)
{
    if (s_mumble_link && s_mumble_link->changed == s_mumble_link_changed)
        s_mumble_link->changed = NULL;
    MumbleLink_Close();
}

void MumbleLink_Update(const float origin[3],
                       const float forward[3],
                       const float up[3],
                       const char *identity,
                       const char *context)
{
    if (!s_mumble_link || !s_mumble_link->integer) {
        if (g_mumble_mem)
            MumbleLink_Close();
        return;
    }
    if (!g_mumble_mem) {
        unsigned now_ms = Sys_Milliseconds();
        if (g_mumble_open_tried && (now_ms - g_mumble_last_open_try_ms) < 1000u)
            return;
        g_mumble_open_tried = true;
        g_mumble_last_open_try_ms = now_ms;
        if (!MumbleLink_Open())
            return;
    }

    if (g_mumble_mem->uiVersion != 2) {
        g_mumble_mem->uiVersion = 2;
        MumbleLink_CopyAsciiToWide(g_mumble_mem->name, 256, "fnTech2");
    }

    float pos[3], fwd[3], top[3];
    MumbleLink_ConvertPosition(origin, pos);
    MumbleLink_ConvertDirection(forward, fwd);
    MumbleLink_ConvertDirection(up, top);

    memcpy(g_mumble_mem->fAvatarPosition, pos, sizeof(pos));
    memcpy(g_mumble_mem->fAvatarFront, fwd, sizeof(fwd));
    memcpy(g_mumble_mem->fAvatarTop, top, sizeof(top));
    memcpy(g_mumble_mem->fCameraPosition, pos, sizeof(pos));
    memcpy(g_mumble_mem->fCameraFront, fwd, sizeof(fwd));
    memcpy(g_mumble_mem->fCameraTop, top, sizeof(top));

    MumbleLink_CopyAsciiToWide(g_mumble_mem->identity, 256,
                               (identity && identity[0]) ? identity : "player");
    if (context && context[0]) {
        size_t len = strlen(context);
        if (len > sizeof(g_mumble_mem->context))
            len = sizeof(g_mumble_mem->context);
        memcpy(g_mumble_mem->context, context, len);
        g_mumble_mem->context_len = (uint32_t)len;
    } else {
        g_mumble_mem->context_len = 0;
    }

    g_mumble_mem->uiTick++;
}

#endif /* !FNTECH2_MUMBLE_LINK_PURE_ONLY */
