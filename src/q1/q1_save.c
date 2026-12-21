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

#include "q1/h2_defs.h"
#include "q1/q1_server.h"
#include "client/client.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/files.h"
#include "common/game_profile.h"
#include "common/zone.h"
#include "server/server.h"
#if USE_REF
#include "refresh/refresh.h"
#endif

static cvar_t *q1_sv_autosave_level;
static cvar_t *q1_sv_autosave_interval;
static cvar_t *q1_cl_save_thumbnails;

static void Q1_Save_EnsureCvars(void)
{
    if (!q1_sv_autosave_level) {
        q1_sv_autosave_level = Cvar_Get("sv_q1_autosave_level", "1", CVAR_ARCHIVE);
    }
    if (!q1_sv_autosave_interval) {
        q1_sv_autosave_interval = Cvar_Get("sv_q1_autosave_interval", "0", CVAR_ARCHIVE);
    }
    if (!q1_cl_save_thumbnails) {
        q1_cl_save_thumbnails = Cvar_Get("cl_save_thumbnails", "1", CVAR_ARCHIVE);
    }
}

bool Q1_SV_WriteThumbnailTGAFromRGB(const char *rel_path,
                                    const byte *src, int src_w, int src_h,
                                    int src_stride, int src_bpp, bool flip_y,
                                    int max_w, int max_h)
{
    if (!rel_path || !rel_path[0] || !src || src_w <= 0 || src_h <= 0 ||
        (src_bpp != 3 && src_bpp != 4) || max_w <= 0 || max_h <= 0) {
        return false;
    }
    if (src_stride < src_w * src_bpp) {
        src_stride = src_w * src_bpp;
    }

    int dst_w = src_w;
    int dst_h = src_h;
    if (dst_w > max_w || dst_h > max_h) {
        float sx = (float)max_w / (float)src_w;
        float sy = (float)max_h / (float)src_h;
        float sc = (sx < sy) ? sx : sy;
        dst_w = max(1, (int)(src_w * sc + 0.5f));
        dst_h = max(1, (int)(src_h * sc + 0.5f));
    }

    size_t pix_bytes = (size_t)dst_w * (size_t)dst_h * 3u;
    byte *out = Z_Malloc(18u + pix_bytes);
    if (!out) {
        return false;
    }
    memset(out, 0, 18u);
    out[2]  = 2; /* uncompressed true-color TGA */
    out[12] = (byte)(dst_w & 0xff);
    out[13] = (byte)((dst_w >> 8) & 0xff);
    out[14] = (byte)(dst_h & 0xff);
    out[15] = (byte)((dst_h >> 8) & 0xff);
    out[16] = 24;
    out[17] = 0x20; /* top-left origin */

    byte *dst = out + 18u;
    for (int y = 0; y < dst_h; y++) {
        int sy = (int)(((int64_t)y * src_h) / dst_h);
        if (flip_y) {
            sy = (src_h - 1) - sy;
        }
        sy = Q_clip(sy, 0, src_h - 1);
        const byte *row = src + (size_t)sy * (size_t)src_stride;
        for (int x = 0; x < dst_w; x++) {
            int sx = (int)(((int64_t)x * src_w) / dst_w);
            sx = Q_clip(sx, 0, src_w - 1);
            const byte *px = row + (size_t)sx * (size_t)src_bpp;
            /* TGA 24-bit pixel order is B, G, R */
            dst[0] = px[2];
            dst[1] = px[1];
            dst[2] = px[0];
            dst += 3;
        }
    }

    qhandle_t f = 0;
    int64_t ret = FS_OpenFile(rel_path, &f, FS_MODE_WRITE);
    if (ret < 0 || !f) {
        Z_Free(out);
        return false;
    }
    int64_t written = FS_Write(out, 18u + pix_bytes, f);
    FS_CloseFile(f);
    Z_Free(out);
    return written == (int64_t)(18u + pix_bytes);
}

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define Q1_SAVEGAME_VERSION     5
#define Q1_SAVEGAME_COMMENT_LEN 39

static bool Q1_BuildSavePath(const char *name, char *out, size_t out_size)
{
    if (!name || !name[0]) {
        return false;
    }
    if (strstr(name, "..") || strchr(name, '/') || strchr(name, '\\') || strchr(name, ':')) {
        Com_WPrintf("Q1 save: invalid save name '%s' (relative paths not allowed)\n", name);
        return false;
    }
    Q_strlcpy(out, name, out_size);
    COM_DefaultExtension(out, ".sav", out_size);
    return true;
}

static void Q1_MakeSaveComment(char out[Q1_SAVEGAME_COMMENT_LEN + 1])
{
    memset(out, ' ', Q1_SAVEGAME_COMMENT_LEN);
    out[Q1_SAVEGAME_COMMENT_LEN] = '\0';

    const char *level_title = q1_sv.name;
    if (q1_sv.edicts && q1_pr.progs) {
        const char *msg = Q1_PR_GetString(Q1_EDICT_NUM(0)->v.message);
        if (msg && msg[0]) {
            level_title = msg;
        }
    }

    size_t tlen = strlen(level_title);
    if (tlen > 21) tlen = 21;
    memcpy(out, level_title, tlen);

    int killed = q1_pr.global_struct ? (int)q1_pr.global_struct->killed_monsters : 0;
    int total  = q1_pr.global_struct ? (int)q1_pr.global_struct->total_monsters : 0;
    char kills[32];
    Q_snprintf(kills, sizeof(kills), "kills:%3i/%3i", killed, total);
    size_t klen = strlen(kills);
    if (22 + klen <= Q1_SAVEGAME_COMMENT_LEN) {
        memcpy(out + 22, kills, klen);
    }

    // Retail Quake 1 replaces spaces with underscores so fscanf("%s") reads comment in one token
    for (int i = 0; i < Q1_SAVEGAME_COMMENT_LEN; i++) {
        if (out[i] == ' ' || out[i] == '\t' || out[i] == '\r' || out[i] == '\n') {
            out[i] = '_';
        }
    }
    out[Q1_SAVEGAME_COMMENT_LEN] = '\0';
}

bool Q1_SV_ReadSaveComment(const char *name, char out_comment[40])
{
    char path[MAX_QPATH];
    if (!Q1_BuildSavePath(name, path, sizeof(path))) {
        return false;
    }

    byte *raw = NULL;
    int len = FS_LoadFileEx(path, (void **)&raw, FS_TYPE_REAL | FS_PATH_GAME, TAG_GENERAL);
    if (!raw || len <= 0) {
        if (raw) FS_FreeFile(raw);
        return false;
    }

    const char *p = (const char *)raw;
    const char *end = p + len;
    int ver = (int)strtol(p, (char **)&p, 10);
    if (ver != Q1_SAVEGAME_VERSION) {
        FS_FreeFile(raw);
        return false;
    }

    while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    size_t i = 0;
    while (p < end && i < Q1_SAVEGAME_COMMENT_LEN &&
           *p != '\r' && *p != '\n' && *p != '\0') {
        out_comment[i++] = (*p == '_') ? ' ' : *p;
        p++;
    }
    out_comment[i] = '\0';

    FS_FreeFile(raw);
    return i > 0;
}

bool Q1_SV_SaveGame(const char *name)
{
    if (!q1_sv.active || !q1_pr.progs) {
        Com_Printf("Can't save: not playing a local Quake 1 game.\n");
        return false;
    }
    if (q1_svs.maxclients != 1) {
        Com_Printf("Can't save multiplayer games.\n");
        return false;
    }
    if (q1_svs.clients && q1_svs.clients[0].active &&
        q1_svs.clients[0].edict && q1_svs.clients[0].edict->v.health <= 0.0f) {
        Com_Printf("Can't savegame with a dead player.\n");
        return false;
    }

    char path[MAX_QPATH];
    char tmp_path[MAX_QPATH];
    if (!Q1_BuildSavePath(name, path, sizeof(path))) {
        return false;
    }
    if (Q_snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", path) >= sizeof(tmp_path)) {
        Com_EPrintf("ERROR: save path too long: %s\n", path);
        return false;
    }

    qhandle_t f = 0;
    int64_t ret = FS_OpenFile(tmp_path, &f, FS_MODE_WRITE);
    if (ret < 0 || !f) {
        Com_EPrintf("ERROR: couldn't open %s for writing.\n", tmp_path);
        return false;
    }

    char comment[Q1_SAVEGAME_COMMENT_LEN + 1];
    Q1_MakeSaveComment(comment);

    FS_FPrintf(f, "%i\n", Q1_SAVEGAME_VERSION);
    FS_FPrintf(f, "%s\n", comment);

    for (int i = 0; i < Q1_NUM_SPAWN_PARMS; i++) {
        float p = q1_svs.clients ? q1_svs.clients[0].spawn_parms[i] : 0.0f;
        FS_FPrintf(f, "%f\n", p);
    }

    int cur_skill = q1_sv.current_skill_latched
                        ? q1_sv.current_skill
                        : (q1_skill && q1_skill->value >= 0.0f ? (int)(q1_skill->value + 0.5f) : 0);
    if (!q1_sv.current_skill_latched && !q1_skill) {
        cur_skill = 1;
    }
    FS_FPrintf(f, "%d\n", cur_skill);
    FS_FPrintf(f, "%s\n", q1_sv.name);
    FS_FPrintf(f, "%f\n", (float)q1_sv.time);

    for (int i = 0; i < Q1_MAX_LIGHTSTYLES; i++) {
        if (q1_sv.lightstyles[i][0]) {
            FS_FPrintf(f, "%s\n", q1_sv.lightstyles[i]);
        } else {
            FS_FPrintf(f, "m\n");
        }
    }

    Q1_ED_WriteGlobals(f);
    for (int i = 0; i < q1_sv.num_edicts; i++) {
        Q1_ED_Write(f, Q1_EDICT_NUM(i));
    }

    if (FS_CloseFile(f) < 0) {
        FS_RemoveFile(tmp_path);
        Com_EPrintf("ERROR: failed closing %s.\n", tmp_path);
        return false;
    }

    if (FS_RenameFile(tmp_path, path) < 0) {
        FS_RemoveFile(tmp_path);
        Com_EPrintf("ERROR: couldn't atomically replace %s.\n", path);
        return false;
    }

    Q1_Save_EnsureCvars();
#if USE_CLIENT && USE_REF
    if (!COM_DEDICATED && q1_cl_save_thumbnails && q1_cl_save_thumbnails->integer &&
        Q_strncasecmp(name, "h2hub_", 6) != 0) {
        char thumb_path[MAX_QPATH];
        if (Q1_SV_BuildThumbnailPath(name, thumb_path, sizeof(thumb_path))) {
            R_CaptureThumbnailTGA(thumb_path, 160, 90);
        }
    }
#endif

    CL_InvalidateSaveScan();
    if (Com_GameIsHexen2() && Q_strncasecmp(name, "h2hub_", 6) != 0) {
        H2_Hub_CopyTempToSlot(name);
    }
    Com_Printf("Saved %s game to %s.\n", Com_GameIsHexen2() ? "Hexen II" : "Quake 1", path);
    return true;
}

static void Q1_SV_RotateSlotRing(const char *prefix, int slots)
{
    if (slots <= 1) {
        return;
    }
    char oldest[MAX_QPATH], oldest_path[MAX_QPATH], oldest_thumb[MAX_QPATH];
    SV_FormatRotatingSlotName(prefix, slots - 1, oldest, sizeof(oldest));
    if (Q1_BuildSavePath(oldest, oldest_path, sizeof(oldest_path)))
        FS_RemoveFile(oldest_path);
    if (Q1_SV_BuildThumbnailPath(oldest, oldest_thumb, sizeof(oldest_thumb)))
        FS_RemoveFile(oldest_thumb);

    for (int i = slots - 2; i >= 0; i--) {
        char from_slot[MAX_QPATH], to_slot[MAX_QPATH];
        char from_path[MAX_QPATH], to_path[MAX_QPATH];
        char from_thumb[MAX_QPATH], to_thumb[MAX_QPATH];
        SV_FormatRotatingSlotName(prefix, i, from_slot, sizeof(from_slot));
        SV_FormatRotatingSlotName(prefix, i + 1, to_slot, sizeof(to_slot));
        if (Q1_BuildSavePath(from_slot, from_path, sizeof(from_path)) &&
            Q1_BuildSavePath(to_slot, to_path, sizeof(to_path)) &&
            FS_FileExistsEx(from_path, FS_TYPE_REAL | FS_PATH_GAME)) {
            FS_RenameFile(from_path, to_path);
        }
        if (Q1_SV_BuildThumbnailPath(from_slot, from_thumb, sizeof(from_thumb)) &&
            Q1_SV_BuildThumbnailPath(to_slot, to_thumb, sizeof(to_thumb)) &&
            FS_FileExistsEx(from_thumb, FS_TYPE_REAL | FS_PATH_GAME)) {
            FS_RenameFile(from_thumb, to_thumb);
        }
    }
}

bool Q1_SV_Quicksave(void)
{
    Q1_SV_RotateSlotRing("quick", SV_GetQuicksaveSlots());
    return Q1_SV_SaveGame("quick");
}

bool Q1_SV_Autosave(void)
{
    int slots = SV_GetAutosaveSlots();
    if (slots <= 0) {
        return false;
    }
    Q1_SV_RotateSlotRing("auto", slots);
    return Q1_SV_SaveGame("auto");
}

void Q1_SV_CheckAutosave(void)
{
    Q1_Save_EnsureCvars();
    if (!q1_sv.active || q1_svs.maxclients != 1 || !q1_svs.clients) {
        return;
    }
    if (SV_GetAutosaveSlots() <= 0) {
        q1_sv.pending_level_autosave = false;
        return;
    }

    const q1_client_t *cl = &q1_svs.clients[0];
    const q1_edict_t *ent = cl->edict;
    bool want_level = q1_sv.pending_level_autosave && q1_sv_autosave_level &&
                      q1_sv_autosave_level->integer > 0;
    if (want_level && q1_sv_autosave_level->integer == 1 && !Q_stricmp(q1_sv.name, "start")) {
        q1_sv.pending_level_autosave = false;
        want_level = false;
    }

    int interval_sec = q1_sv_autosave_interval ? q1_sv_autosave_interval->integer : 0;
    bool want_interval = (interval_sec >= 15 && q1_sv.next_autosave_time > 0.0 &&
                          q1_sv.time >= q1_sv.next_autosave_time);
    if (!want_level && !want_interval) {
        return;
    }
    if (want_level && q1_sv.time < 1.2) {
        return;
    }

    int contents = ent ? Q1_SV_PointContents(ent->v.origin) : Q1_CONTENTS_EMPTY;
    bool safe = ent && Q1_SV_IsSafeForAutosave(q1_sv.active, q1_svs.maxclients,
                                               cl->active, cl->spawned,
                                               ent->v.health, (int)ent->v.flags,
                                               (int)ent->v.waterlevel, contents);
    if (!safe) {
        return;
    }

    if (Q1_SV_Autosave()) {
        q1_sv.pending_level_autosave = false;
        if (interval_sec >= 15) {
            q1_sv.next_autosave_time = q1_sv.time + (double)interval_sec;
        }
    }
}

bool Q1_SV_Quickload(int index)
{
    char slot[MAX_QPATH];
    SV_FormatRotatingSlotName("quick", Q_clip(index, 0, 9), slot, sizeof(slot));
    return Q1_SV_LoadGame(slot);
}

bool Q1_SV_DeleteSave(const char *name)
{
    char path[MAX_QPATH], thumb[MAX_QPATH];
    if (!Q1_BuildSavePath(name, path, sizeof(path)))
        return false;
    if (!FS_FileExistsEx(path, FS_TYPE_REAL | FS_PATH_GAME))
        return false;
    if (FS_RemoveFile(path) < 0)
        return false;
    if (Q1_SV_BuildThumbnailPath(name, thumb, sizeof(thumb))) {
        FS_RemoveFile(thumb);
    }
    CL_InvalidateSaveScan();
    return true;
}

static bool Q1_ReadSaveLine(const char **cursor, const char *end, char *out, size_t out_size)
{
    const char *p = *cursor;
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) {
        p++;
    }
    if (p >= end) {
        return false;
    }
    size_t n = 0;
    while (p < end && *p != '\r' && *p != '\n' && *p != '\0') {
        if (n + 1 < out_size) {
            out[n++] = *p;
        }
        p++;
    }
    out[n] = '\0';
    while (p < end && (*p == '\r' || *p == '\n')) {
        p++;
    }
    *cursor = p;
    return true;
}

bool Q1_SV_LoadGame(const char *name)
{
    char path[MAX_QPATH];
    if (!Q1_BuildSavePath(name, path, sizeof(path))) {
        return false;
    }

    CL_NotifySaveLoadStarting();

    byte *raw = NULL;
    int len = FS_LoadFileEx(path, (void **)&raw, FS_TYPE_REAL | FS_PATH_GAME, TAG_GENERAL);
    if (!raw || len <= 0) {
        if (raw) FS_FreeFile(raw);
        // Also try FS_LoadFile across search paths (e.g., fixture tests)
        len = FS_LoadFile(path, (void **)&raw);
        if (!raw || len <= 0) {
            if (raw) FS_FreeFile(raw);
            Com_Printf("ERROR: couldn't open %s.\n", path);
            return false;
        }
    }

    // Make NUL-terminated copy so QuakeC parser is always safe
    char *text = Z_Malloc((size_t)len + 1);
    memcpy(text, raw, (size_t)len);
    text[len] = '\0';
    FS_FreeFile(raw);

    const char *p = text;
    const char *end = text + len;
    char line[512];

    if (!Q1_ReadSaveLine(&p, end, line, sizeof(line))) {
        Com_EPrintf("Q1_SV_LoadGame: empty save file %s\n", path);
        Z_Free(text);
        return false;
    }
    int version = atoi(line);
    if (version != Q1_SAVEGAME_VERSION) {
        Com_EPrintf("Q1_SV_LoadGame: savegame %s is version %d, expected %d\n",
                    path, version, Q1_SAVEGAME_VERSION);
        Z_Free(text);
        return false;
    }

    // Comment
    if (!Q1_ReadSaveLine(&p, end, line, sizeof(line))) {
        Com_EPrintf("Q1_SV_LoadGame: truncated comment in %s\n", path);
        Z_Free(text);
        return false;
    }

    // Spawn parms (16 floats)
    float spawn_parms[Q1_NUM_SPAWN_PARMS];
    for (int i = 0; i < Q1_NUM_SPAWN_PARMS; i++) {
        if (!Q1_ReadSaveLine(&p, end, line, sizeof(line))) {
            Com_EPrintf("Q1_SV_LoadGame: truncated spawn_parms in %s\n", path);
            Z_Free(text);
            return false;
        }
        spawn_parms[i] = (float)atof(line);
    }

    // Skill (defer cvar mutation until header and globals block validate)
    if (!Q1_ReadSaveLine(&p, end, line, sizeof(line))) {
        Com_EPrintf("Q1_SV_LoadGame: truncated skill in %s\n", path);
        Z_Free(text);
        return false;
    }
    float tfloat = (float)atof(line);
    int saved_skill = (tfloat >= 0.0f) ? (int)(tfloat + 0.1f) : 0;

    // Map name (allow safe relative map subpaths like vault/tim14; reject traversal)
    char mapname[64];
    if (!Q1_ReadSaveLine(&p, end, mapname, sizeof(mapname)) ||
        !Q1_SV_IsValidSaveMapName(mapname)) {
        Com_EPrintf("Q1_SV_LoadGame: invalid mapname in %s\n", path);
        Z_Free(text);
        return false;
    }

    // Time
    if (!Q1_ReadSaveLine(&p, end, line, sizeof(line))) {
        Com_EPrintf("Q1_SV_LoadGame: truncated time in %s\n", path);
        Z_Free(text);
        return false;
    }
    float savetime = (float)atof(line);

    // 64 lightstyles
    char lightstyles[Q1_MAX_LIGHTSTYLES][64];
    for (int i = 0; i < Q1_MAX_LIGHTSTYLES; i++) {
        if (!Q1_ReadSaveLine(&p, end, lightstyles[i], sizeof(lightstyles[i]))) {
            Com_EPrintf("Q1_SV_LoadGame: truncated lightstyles in %s\n", path);
            Z_Free(text);
            return false;
        }
    }

    // Verify we have a globals block before tearing down current server
    while (p < end && (unsigned char)*p <= ' ') p++;
    if (p >= end || *p != '{') {
        Com_EPrintf("Q1_SV_LoadGame: missing globals block in %s\n", path);
        Z_Free(text);
        return false;
    }

    // Preserve saved coop flag prior to spawning the map so worldspawn/entity
    // precache order matches the saved session (#65).
    float saved_coop = 0.0f;
    Q1_SV_PeekSaveGlobalFloat(p, end, "coop", &saved_coop);

    if (q1_skill) {
        Cvar_SetByVar(q1_skill, va("%d", saved_skill), FROM_CODE);
    }
    if (q1_deathmatch) Cvar_SetByVar(q1_deathmatch, "0", FROM_CODE);
    if (q1_coop) {
        Cvar_SetByVar(q1_coop, (saved_coop != 0.0f) ? va("%g", saved_coop) : "0", FROM_CODE);
    }
    Cvar_GetLatchedVars();
    q1_svs.maxclients = 1;

    Com_AbortFunc(Z_Free, text);

    if (!Q1_SV_SpawnServer(mapname)) {
        Com_EPrintf("Q1_SV_LoadGame: couldn't spawn map '%s'\n", mapname);
        Com_AbortFunc(NULL, NULL);
        Z_Free(text);
        return false;
    }
    q1_sv.current_skill = saved_skill;
    q1_sv.current_skill_latched = true;
    q1_sv.pending_level_autosave = false;

    /* Unlink all map-spawned edicts and reset q1_areanodes before restoring
     * saved edicts, preventing dangling/cyclic area links or ghost triggers
     * when saved edicts are freed or fewer than the initial map spawn. */
    for (int i = 0; i < q1_sv.num_edicts; i++) {
        q1_edict_t *old_ent = Q1_EDICT_NUM(i);
        Q1_SV_UnlinkEdict(old_ent);
        if (i > 0) {
            memset(&old_ent->v, 0, (size_t)q1_pr.progs->entityfields * 4);
            old_ent->free = true;
            old_ent->freetime = 0.0f;
            old_ent->alpha = 0;
            old_ent->scale = 0;
            old_ent->sendinterval = false;
        }
    }
    Q1_SV_ClearWorld();

    q1_sv.paused = true;
    q1_sv.loadgame = true;

    for (int i = 0; i < Q1_MAX_LIGHTSTYLES; i++) {
        Q_strlcpy(q1_sv.lightstyles[i], lightstyles[i], sizeof(q1_sv.lightstyles[i]));
    }

    // Parse globals block (skip opening '{')
    p++;
    p = Q1_ED_ParseGlobals(p);

    // Parse edict blocks
    int entnum = 0;
    while (p && p < end) {
        while (p < end) {
            while (p < end && (unsigned char)*p <= ' ') p++;
            if (p + 1 < end && p[0] == '/' && p[1] == '*') {
                p += 2;
                while (p + 1 < end && !(p[0] == '*' && p[1] == '/')) p++;
                if (p + 1 < end) p += 2;
                else p = end;
                continue;
            }
            if (p + 1 < end && p[0] == '/' && p[1] == '/') {
                while (p < end && *p != '\n') p++;
                continue;
            }
            break;
        }
        if (p >= end || *p == '\0') break;
        if (*p != '{') {
            Com_EPrintf("Q1_SV_LoadGame: expected '{' for edict %d in %s\n", entnum, path);
            Com_AbortFunc(NULL, NULL);
            Z_Free(text);
            return false;
        }
        p++;

        if (entnum >= q1_sv.max_edicts) {
            Com_EPrintf("Q1_SV_LoadGame: too many edicts in %s\n", path);
            Com_AbortFunc(NULL, NULL);
            Z_Free(text);
            return false;
        }

        q1_edict_t *ent = Q1_EDICT_NUM(entnum);
        Q1_SV_UnlinkEdict(ent);
        memset(&ent->v, 0, (size_t)q1_pr.progs->entityfields * 4);
        ent->free = false;
        ent->freetime = 0.0f;
        ent->alpha = 0;
        ent->scale = 0;
        ent->sendinterval = false;
        p = Q1_ED_ParseEdict(p, ent);

        if (!ent->free) {
            Q1_SV_LinkEdict(ent, false);
        }
        entnum++;
    }

    q1_sv.num_edicts = max(entnum, q1_svs.maxclients + 1);
    q1_sv.time = savetime;

    for (int i = 0; i < Q1_NUM_SPAWN_PARMS; i++) {
        q1_svs.clients[0].spawn_parms[i] = spawn_parms[i];
    }
    q1_svs.serverflags = (int)q1_pr.global_struct->serverflags;

    Com_AbortFunc(NULL, NULL);
    Z_Free(text);
    if (Com_GameIsHexen2() && Q_strncasecmp(name, "h2hub_", 6) != 0) {
        H2_Hub_CopySlotToTemp(name);
    }
    Com_Printf("Loaded %s savegame %s (map=%s, time=%.2f, edicts=%d).\n",
               Com_GameIsHexen2() ? "Hexen II" : "Quake 1",
               path, mapname, savetime, q1_sv.num_edicts);
    return true;
}

/* =========================================================================
 * Hexen II Multi-Level Hub Persistence (temp hub snapshots + slot copies)
 * ========================================================================= */

#define H2_HUB_MAX_MAPS 32

static char h2_hub_visited[H2_HUB_MAX_MAPS][64];
static int  h2_hub_visited_count;

static bool H2_Hub_ValidateName(const char *name)
{
    return name && name[0] &&
           !strstr(name, "..") && !strchr(name, '/') && !strchr(name, '\\') && !strchr(name, ':');
}

static bool H2_Hub_CopyFile(const char *src, const char *dst)
{
    byte *raw = NULL;
    int len = FS_LoadFileEx(src, (void **)&raw, FS_TYPE_REAL | FS_PATH_GAME, TAG_GENERAL);
    if (!raw || len <= 0) {
        if (raw) FS_FreeFile(raw);
        return false;
    }
    qhandle_t f = 0;
    int64_t ret = FS_OpenFile(dst, &f, FS_MODE_WRITE);
    if (ret < 0 || !f) {
        FS_FreeFile(raw);
        return false;
    }
    FS_Write(raw, (size_t)len, f);
    FS_CloseFile(f);
    FS_FreeFile(raw);
    return true;
}

void H2_Hub_ClearTempSaves(void)
{
    for (int i = 0; i < h2_hub_visited_count; i++) {
        char path[MAX_QPATH];
        Q_snprintf(path, sizeof(path), "h2hub_%s.sav", h2_hub_visited[i]);
        FS_RemoveFile(path);
    }
    h2_hub_visited_count = 0;
}

bool H2_Hub_SaveCurrentLevel(void)
{
    if (!q1_sv.active || !q1_sv.name[0] || !H2_Hub_ValidateName(q1_sv.name)) {
        return false;
    }
    char hub_name[MAX_QPATH];
    Q_snprintf(hub_name, sizeof(hub_name), "h2hub_%s", q1_sv.name);

    /* Temporarily bypass CopyTempToSlot recursion by writing via standard save file */
    char path[MAX_QPATH];
    if (!Q1_BuildSavePath(hub_name, path, sizeof(path))) {
        return false;
    }
    qhandle_t f = 0;
    if (FS_OpenFile(path, &f, FS_MODE_WRITE) < 0 || !f) {
        return false;
    }

    char comment[Q1_SAVEGAME_COMMENT_LEN + 1];
    Q1_MakeSaveComment(comment);
    FS_FPrintf(f, "%i\n", Q1_SAVEGAME_VERSION);
    FS_FPrintf(f, "%s\n", comment);
    for (int i = 0; i < Q1_NUM_SPAWN_PARMS; i++) {
        float p = q1_svs.clients ? q1_svs.clients[0].spawn_parms[i] : 0.0f;
        FS_FPrintf(f, "%f\n", p);
    }
    int hub_skill = q1_sv.current_skill_latched
                        ? q1_sv.current_skill
                        : (q1_skill && q1_skill->value >= 0.0f ? (int)(q1_skill->value + 0.5f) : (q1_skill ? 0 : 1));
    FS_FPrintf(f, "%d\n", hub_skill);
    FS_FPrintf(f, "%s\n", q1_sv.name);
    FS_FPrintf(f, "%f\n", (float)q1_sv.time);
    for (int i = 0; i < Q1_MAX_LIGHTSTYLES; i++) {
        FS_FPrintf(f, "%s\n", q1_sv.lightstyles[i][0] ? q1_sv.lightstyles[i] : "m");
    }
    Q1_ED_WriteGlobals(f);
    for (int i = 0; i < q1_sv.num_edicts; i++) {
        q1_edict_t *ent = Q1_EDICT_NUM(i);
        if (!ent->free && ((int)ent->v.flags & H2_FL_HUBSAVERESET)) {
            /* Emit an empty edict placeholder so all subsequent edict indices stay intact. */
            FS_FPrintf(f, "{\n}\n");
            continue;
        }
        Q1_ED_Write(f, ent);
    }
    FS_CloseFile(f);

    bool known = false;
    for (int i = 0; i < h2_hub_visited_count; i++) {
        if (!Q_stricmp(h2_hub_visited[i], q1_sv.name)) {
            known = true;
            break;
        }
    }
    if (!known && h2_hub_visited_count < H2_HUB_MAX_MAPS) {
        Q_strlcpy(h2_hub_visited[h2_hub_visited_count++], q1_sv.name, sizeof(h2_hub_visited[0]));
    }
    return true;
}

bool H2_Hub_LoadLevelIfExists(const char *mapname)
{
    if (!H2_Hub_ValidateName(mapname)) {
        return false;
    }
    char hub_name[MAX_QPATH], path[MAX_QPATH];
    Q_snprintf(hub_name, sizeof(hub_name), "h2hub_%s", mapname);
    if (!Q1_BuildSavePath(hub_name, path, sizeof(path))) {
        return false;
    }
    if (!FS_FileExistsEx(path, FS_TYPE_REAL | FS_PATH_GAME)) {
        return false;
    }

    char saved_spot[64];
    Q_strlcpy(saved_spot, q1_sv.h2_startspot, sizeof(saved_spot));
    float cur_spawn_parms[Q1_NUM_SPAWN_PARMS];
    bool have_cur_parms = (q1_svs.clients != NULL);
    if (have_cur_parms) {
        memcpy(cur_spawn_parms, q1_svs.clients[0].spawn_parms, sizeof(cur_spawn_parms));
    }
    int cur_serverflags = q1_svs.serverflags;

    if (!Q1_SV_LoadGame(hub_name)) {
        return false;
    }

    if (have_cur_parms && q1_svs.clients) {
        memcpy(q1_svs.clients[0].spawn_parms, cur_spawn_parms, sizeof(cur_spawn_parms));
        if (q1_pr.global_struct) {
            for (int i = 0; i < Q1_NUM_SPAWN_PARMS; i++) {
                (&q1_pr.global_struct->parm1)[i] = cur_spawn_parms[i];
            }
        }
    }
    q1_svs.serverflags = cur_serverflags;
    if (q1_pr.global_struct) {
        q1_pr.global_struct->serverflags = (float)cur_serverflags;
    }

    Q_strlcpy(q1_sv.h2_startspot, saved_spot, sizeof(q1_sv.h2_startspot));
    if (q1_pr.is_hexen2 && q1_pr.h2_g.startspot > 0) {
        ((int32_t *)q1_pr.globals)[q1_pr.h2_g.startspot] = Q1_PR_SetEngineString(q1_sv.h2_startspot);
    }
    if (q1_pr.is_hexen2 && q1_pr.h2_g.fn_ClientReEnter > 0 && q1_svs.clients && q1_svs.clients[0].edict) {
        q1_pr.global_struct->self = Q1_EDICT_TO_PROG(q1_svs.clients[0].edict);
        Q1_PR_ExecuteProgram(q1_pr.h2_g.fn_ClientReEnter);
    }
    q1_sv.paused = false;
    return true;
}

bool H2_Hub_CopyTempToSlot(const char *slot_name)
{
    if (!H2_Hub_ValidateName(slot_name)) return false;
    char manifest_path[MAX_QPATH];
    Q_snprintf(manifest_path, sizeof(manifest_path), "%s.hub", slot_name);
    qhandle_t mf = 0;
    if (FS_OpenFile(manifest_path, &mf, FS_MODE_WRITE) < 0 || !mf) {
        return false;
    }
    for (int i = 0; i < h2_hub_visited_count; i++) {
        char src[MAX_QPATH], dst[MAX_QPATH];
        Q_snprintf(src, sizeof(src), "h2hub_%s.sav", h2_hub_visited[i]);
        Q_snprintf(dst, sizeof(dst), "h2slot_%s_%s.sav", slot_name, h2_hub_visited[i]);
        if (H2_Hub_CopyFile(src, dst)) {
            FS_FPrintf(mf, "%s\n", h2_hub_visited[i]);
        }
    }
    FS_CloseFile(mf);
    return true;
}

bool H2_Hub_CopySlotToTemp(const char *slot_name)
{
    if (!H2_Hub_ValidateName(slot_name)) return false;
    H2_Hub_ClearTempSaves();

    char manifest_path[MAX_QPATH];
    Q_snprintf(manifest_path, sizeof(manifest_path), "%s.hub", slot_name);
    byte *raw = NULL;
    int len = FS_LoadFileEx(manifest_path, (void **)&raw, FS_TYPE_REAL | FS_PATH_GAME, TAG_GENERAL);
    if (!raw || len <= 0) {
        if (raw) FS_FreeFile(raw);
        return false;
    }

    const char *p = (const char *)raw;
    const char *end = p + len;
    char mapline[64];
    while (Q1_ReadSaveLine(&p, end, mapline, sizeof(mapline))) {
        if (!H2_Hub_ValidateName(mapline)) continue;
        char src[MAX_QPATH], dst[MAX_QPATH];
        Q_snprintf(src, sizeof(src), "h2slot_%s_%s.sav", slot_name, mapline);
        Q_snprintf(dst, sizeof(dst), "h2hub_%s.sav", mapline);
        if (H2_Hub_CopyFile(src, dst) && h2_hub_visited_count < H2_HUB_MAX_MAPS) {
            Q_strlcpy(h2_hub_visited[h2_hub_visited_count++], mapline, sizeof(h2_hub_visited[0]));
        }
    }
    FS_FreeFile(raw);
    return true;
}
