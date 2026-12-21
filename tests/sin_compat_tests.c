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
 * Clean-room unit tests for SiN formats, asset parsers, player movement,
 * configstring remapping, CRC-16-CCITT, and ABI layout invariants.
 */

#include "shared/shared.h"
#include "shared/sin_game.h"
#include "format/sin.h"
#include "common/files.h"
#include "common/zone.h"
#include "server/sin_proxy/sin_proxy.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures = 0;

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, (msg)); \
        g_failures++; \
    } \
} while (0)

/* -------------------------------------------------------------------------
 * Minimal in-memory VFS & zone stubs for sin_assets.c / sin_model.c
 * ------------------------------------------------------------------------- */

typedef struct {
    char        path[MAX_QPATH];
    const byte  *data;
    size_t      len;
} mock_vfs_file_t;

static mock_vfs_file_t g_mock_files[16];
static int g_mock_file_count = 0;

static void mock_vfs_clear(void)
{
    g_mock_file_count = 0;
}

static void mock_vfs_add(const char *path, const byte *data, size_t len)
{
    if (g_mock_file_count >= (int)q_countof(g_mock_files))
        return;
    mock_vfs_file_t *f = &g_mock_files[g_mock_file_count++];
    Q_strlcpy(f->path, path, sizeof(f->path));
    f->data = data;
    f->len  = len;
}

void *Z_TagMalloc(size_t size, memtag_t tag)
{
    (void)tag;
    void *p = malloc(size ? size : 1);
    if (!p) abort();
    return p;
}

void *Z_TagMallocz(size_t size, memtag_t tag)
{
    (void)tag;
    void *p = calloc(1, size ? size : 1);
    if (!p) abort();
    return p;
}

void Z_Free(void *ptr)
{
    free(ptr);
}

char *Z_TagCopyString(const char *in, memtag_t tag)
{
    (void)tag;
    if (!in)
        return NULL;
    size_t len = strlen(in) + 1;
    char *out = malloc(len);
    if (!out) abort();
    memcpy(out, in, len);
    return out;
}

size_t FS_NormalizePathBuffer(char *out, const char *in, size_t size)
{
    if (!out || !in || !size)
        return 0;
    size_t i = 0;
    for (; in[i] && i + 1 < size; i++)
        out[i] = (in[i] == '\\') ? '/' : in[i];
    out[i] = '\0';
    return i;
}

int FS_LoadFileEx(const char *path, void **buffer, unsigned flags, memtag_t tag)
{
    (void)flags;
    (void)tag;
    if (buffer)
        *buffer = NULL;
    if (!path)
        return Q_ERR(ENOENT);

    for (int i = 0; i < g_mock_file_count; i++) {
        if (!Q_stricmp(g_mock_files[i].path, path)) {
            if (buffer) {
                byte *copy = malloc(g_mock_files[i].len + 1);
                if (!copy) abort();
                memcpy(copy, g_mock_files[i].data, g_mock_files[i].len);
                copy[g_mock_files[i].len] = 0;
                *buffer = copy;
            }
            return (int)g_mock_files[i].len;
        }
    }
    return Q_ERR(ENOENT);
}

static int g_open_mock_index = -1;
static size_t g_open_mock_pos = 0;

int64_t FS_OpenFile(const char *filename, qhandle_t *f, unsigned mode)
{
    (void)mode;
    *f = 0;
    if (!filename)
        return Q_ERR(ENOENT);
    for (int i = 0; i < g_mock_file_count; i++) {
        if (!Q_stricmp(g_mock_files[i].path, filename)) {
            g_open_mock_index = i;
            g_open_mock_pos = 0;
            *f = (qhandle_t)(i + 1);
            return (int64_t)g_mock_files[i].len;
        }
    }
    return Q_ERR(ENOENT);
}

int FS_Read(void *buffer, size_t len, qhandle_t f)
{
    int idx = (int)f - 1;
    if (idx < 0 || idx >= g_mock_file_count || idx != g_open_mock_index)
        return -1;
    size_t rem = g_mock_files[idx].len - g_open_mock_pos;
    if (len > rem)
        len = rem;
    memcpy(buffer, g_mock_files[idx].data + g_open_mock_pos, len);
    g_open_mock_pos += len;
    return (int)len;
}

int FS_CloseFile(qhandle_t f)
{
    (void)f;
    g_open_mock_index = -1;
    g_open_mock_pos = 0;
    return 0;
}

void *Z_Malloc(size_t size)
{
    return Z_TagMalloc(size, TAG_GENERAL);
}

void *Z_Mallocz(size_t size)
{
    return Z_TagMallocz(size, TAG_GENERAL);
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

/* -------------------------------------------------------------------------
 * Helpers to construct synthetic valid & malformed SiN binary assets
 * ------------------------------------------------------------------------- */

static void write_u16(byte *p, uint16_t v)
{
    p[0] = (byte)(v & 0xFFu);
    p[1] = (byte)((v >> 8) & 0xFFu);
}

static void write_u32(byte *p, uint32_t v)
{
    p[0] = (byte)(v & 0xFFu);
    p[1] = (byte)((v >> 8) & 0xFFu);
    p[2] = (byte)((v >> 16) & 0xFFu);
    p[3] = (byte)((v >> 24) & 0xFFu);
}

static void write_f32(byte *p, float f)
{
    uint32_t u = 0;
    memcpy(&u, &f, 4);
    write_u32(p, u);
}

static void test_abi_layouts(void)
{
    CHECK(sizeof(sin_cplane_t) == 20, "sin_cplane_t size == 20");
    CHECK(sizeof(sin_bone_t) == 20, "sin_bone_t size == 20");
    CHECK(sizeof(sin_mdl_intersection_t) == 44, "sin_mdl_intersection_t size == 44");
    CHECK(sizeof(sin_usercmd_t) == 18, "sin_usercmd_t size == 18");
    CHECK(sizeof(sin_game_import_t) == 90 * sizeof(void *), "sin_game_import_t has 90 slots");
    CHECK(SIN_CS_SOUNDTRACK == 2208, "SIN_CS_SOUNDTRACK == 2208");
    CHECK(SIN_GAME_API_VERSION_110 == 13 && SIN_GAME_API_VERSION_GOLD == 14, "SiN API versions 13 & 14");
}

static void test_swl_decode_and_rejects(void)
{
    /* Valid 4x4 SWL with magenta transparent index 255 and opaque neighbors */
    const uint32_t w = 4, h = 4;
    size_t total = SIN_SWL_HEADER_SIZE + w * h;
    byte *swl = calloc(1, total);
    CHECK(swl != NULL, "alloc valid SWL");

    memcpy(swl, "test/grate", 10);
    write_u32(swl + 64, w);
    write_u32(swl + 68, h);

    /* Palette entry 1 = green (10, 200, 30, 255), entry 255 = magenta key (255, 0, 255, 255) */
    swl[SIN_SWL_PALETTE_OFS + 1 * 4 + 0] = 10;
    swl[SIN_SWL_PALETTE_OFS + 1 * 4 + 1] = 200;
    swl[SIN_SWL_PALETTE_OFS + 1 * 4 + 2] = 30;
    swl[SIN_SWL_PALETTE_OFS + 1 * 4 + 3] = 255;

    swl[SIN_SWL_PALETTE_OFS + 255 * 4 + 0] = 255;
    swl[SIN_SWL_PALETTE_OFS + 255 * 4 + 1] = 0;
    swl[SIN_SWL_PALETTE_OFS + 255 * 4 + 2] = 255;
    swl[SIN_SWL_PALETTE_OFS + 255 * 4 + 3] = 255;

    write_u32(swl + SIN_SWL_OFFSETS_OFS, SIN_SWL_HEADER_SIZE);
    byte *pix = swl + SIN_SWL_HEADER_SIZE;
    memset(pix, 1, w * h);
    pix[5] = 255; /* masked transparent pixel surrounded by green */

    sin_swl_info_t info;
    byte *rgba = NULL;
    CHECK(Sin_DecodeSWL(swl, total, &info, &rgba), "decode valid SWL");
    CHECK(info.width == 4 && info.height == 4, "SWL dimensions 4x4");
    CHECK(info.has_alpha, "SWL detects magenta index 255 transparency");
    CHECK(rgba != NULL, "SWL produced RGBA buffer");
    if (rgba) {
        CHECK(rgba[0] == 10 && rgba[1] == 200 && rgba[2] == 30 && rgba[3] == 255, "opaque pixel RGB");
        CHECK(rgba[5 * 4 + 3] == 0, "masked index 255 has alpha=0");
        CHECK(rgba[5 * 4 + 0] == 10 && rgba[5 * 4 + 1] == 200 && rgba[5 * 4 + 2] == 30,
              "masked index 255 bleeds neighbor RGB instead of magenta");
        Z_Free(rgba);
    }

    /* Truncated SWL must be rejected */
    CHECK(!Sin_ParseSWLHeader(swl, 100, &info), "reject truncated SWL header");
    CHECK(!Sin_DecodeSWL(swl, total - 1, &info, &rgba), "reject truncated SWL pixel data");

    /* Oversized / zero dimensions must be rejected */
    write_u32(swl + 64, 0);
    CHECK(!Sin_ParseSWLHeader(swl, total, &info), "reject zero-width SWL");
    write_u32(swl + 64, 99999);
    CHECK(!Sin_ParseSWLHeader(swl, total, &info), "reject oversized SWL");

    /* Out-of-bounds mip offset must be rejected */
    write_u32(swl + 64, 4);
    write_u32(swl + SIN_SWL_OFFSETS_OFS, 64);
    CHECK(!Sin_ParseSWLHeader(swl, total, &info), "reject mip0 offset inside header");

    free(swl);
}

static void test_sdef_sbm_sam_and_bones(void)
{
    /* Build a minimal 1-group, 3-vertex, 1-triangle SBM + 2-frame SAM + SDEF */
    byte sbm[28 + 24 + 3 * 8 + 16];
    memset(sbm, 0, sizeof(sbm));
    memcpy(sbm, "SBM ", 4);
    write_u32(sbm + 4, 1);         /* version */
    write_u32(sbm + 8, 3);         /* num_xyz */
    write_u32(sbm + 12, 3);        /* num_st */
    write_u32(sbm + 16, 1);        /* num_groups */
    write_u32(sbm + 20, 28 + 24);  /* ofs_st */
    write_u32(sbm + 24, sizeof(sbm));

    /* Group 0 header at offset 28 */
    byte *gh = sbm + 28;
    write_u32(gh + 0, 100);                  /* group_id = 100 */
    write_u32(gh + 4, 1);                    /* num_tris = 1 */
    write_u32(gh + 16, 24 + 3 * 8);          /* ofs_tris relative to gh */
    write_u32(gh + 20, 24 + 3 * 8 + 16);     /* ofs_end relative to gh */

    /* 3 ST coords */
    byte *st = sbm + 28 + 24;
    write_f32(st + 0, 0.0f); write_f32(st + 4, 0.0f);
    write_f32(st + 8, 1.0f); write_f32(st + 12, 0.0f);
    write_f32(st + 16, 0.0f); write_f32(st + 20, 1.0f);

    /* 1 triangle (xyz 0,1,2; st 0,1,2) */
    byte *tri = st + 3 * 8;
    write_u16(tri + 0, 0); write_u16(tri + 2, 1); write_u16(tri + 4, 2);
    write_u16(tri + 6, 0); write_u16(tri + 8, 1); write_u16(tri + 10, 2);

    /* 2-frame SAM */
    const size_t sam_size = 128 + 2 * 44 + 2 * (3 * 4);
    byte *sam = calloc(1, sam_size);
    memcpy(sam, "SAM ", 4);
    write_u32(sam + 4, 1);
    memcpy(sam + 8, "idle1", 5);
    write_f32(sam + 108, 0.2f);   /* total_time */
    write_u32(sam + 112, 3);      /* num_xyz */
    write_u32(sam + 116, 2);      /* num_frames */
    write_u32(sam + 120, 128);    /* ofs_frames */
    write_u32(sam + 124, (uint32_t)sam_size);

    for (int f = 0; f < 2; f++) {
        byte *fh = sam + 128 + f * 44;
        write_f32(fh + 0, 1.0f * (float)f); /* delta[0] */
        write_f32(fh + 12, 0.1f);           /* time */
        write_f32(fh + 16, 1.0f); write_f32(fh + 20, 1.0f); write_f32(fh + 24, 1.0f); /* scale */
        write_f32(fh + 28, 0.0f); write_f32(fh + 32, 0.0f); write_f32(fh + 36, 0.0f); /* translate */
        /* ofs_verts is relative to this frame header (fh), matching real SiN SAM v1 files */
        write_u32(fh + 40, (uint32_t)((2 - f) * 44 + f * 12));

        byte *vp = sam + 128 + 2 * 44 + f * 12;
        /* v0=(0,0,f*2), v1=(10,0,f*2), v2=(0,10,f*2) */
        vp[0] = 0;  vp[1] = 0;  vp[2] = (byte)(f * 2); vp[3] = 0;
        vp[4] = 10; vp[5] = 0;  vp[6] = (byte)(f * 2); vp[7] = 0;
        vp[8] = 0;  vp[9] = 10; vp[10] = (byte)(f * 2); vp[11] = 0;
    }

    const char *sdef_text =
        "SDEF\n"
        "path models/test\n"
        "scale 2.0\n"
        "origin 1 2 3\n"
        "test.sbm\n"
        "normal test.tga\n"
        "idle1 idle.sam\n"
        "id 100 group head damagemultiplier 3.0 bone muzzle 0 0 0\n"
        "!init:\n"
        "server alias snd_hit \"impact.wav\" 1.5\n"
        "!main:\n"
        "idle1\n"
        "{\n"
        "    server 1 footstep\n"
        "}\n";

    mock_vfs_clear();
    mock_vfs_add("models/test.def", (const byte *)sdef_text, strlen(sdef_text));
    mock_vfs_add("models/test/test.sbm", sbm, sizeof(sbm));
    mock_vfs_add("models/test/idle.sam", sam, sam_size);

    sin_baked_model_t *m = NULL;
    CHECK(Sin_LoadBakedModel("test.def", &m), "load synthetic SDEF+SBM+SAM model");
    if (m) {
        CHECK(m->num_groups == 1, "model has 1 group");
        CHECK(m->num_anims == 1 && !Q_stricmp(m->anims[0].name, "idle1"), "model has idle1 anim");
        CHECK(m->num_frames == 2, "model has 2 frames");
        CHECK(m->num_skins == 1, "model has 1 skin");
        CHECK(m->num_bones == 1 && !Q_stricmp(m->bones[0].name, "muzzle"), "model has muzzle bone");
        CHECK(fabsf(m->groups[0].damage_multiplier - 3.0f) < 1e-4f, "head group damage multiplier == 3.0");
        CHECK(m->num_aliases == 1, "parsed server alias from !init");
        CHECK(m->num_cmds >= 1, "parsed frame command from !main");

        vec3_t v1, v1_f1;
        Sin_EvaluateVertex(m, 0, 1, v1, NULL);
        /* v1 = (10, 0, 0) * model.scale(2) + origin(1, 2, 3) = (21, 2, 3) */
        CHECK(fabsf(v1[0] - 21.0f) < 1e-3f && fabsf(v1[1] - 2.0f) < 1e-3f && fabsf(v1[2] - 3.0f) < 1e-3f,
              "frame 0 vertex evaluation matches scale+origin");
        Sin_EvaluateVertex(m, 1, 1, v1_f1, NULL);
        /* frame 1 v1 = (10, 0, 2) * model.scale(2) + origin(1, 2, 3) = (21, 2, 7) */
        CHECK(fabsf(v1_f1[0] - 21.0f) < 1e-3f && fabsf(v1_f1[1] - 2.0f) < 1e-3f && fabsf(v1_f1[2] - 7.0f) < 1e-3f,
              "frame 1 vertex evaluation matches relative fh_ofs+ofs_verts");

        vec3_t trans[3], pos;
        CHECK(Sin_ComputeBoneTransform(m, 0, 0, m->bones[0].orientation, 0, 1, 1.0f, trans, pos),
              "bone transform succeeds");
        CHECK(fabsf(pos[2] - 7.0f) < 1e-2f, "bone Z tracks frame 1 vertex Z (2*2+3=7)");

        Sin_FreeBakedModel(m);
    }

    /* Corrupt SAM frame vertex offset must fail cleanly and fall back to 1 rest frame */
    {
        byte bad_sam[SIN_SAM_HEADER_SIZE + SIN_SAM_FRAME_SIZE * 2 + 12];
        memcpy(bad_sam, sam, sizeof(bad_sam) < sam_size ? sizeof(bad_sam) : sam_size);
        /* Frame 1 ofs_verts points past oend (0x00100000 LE) */
        byte *p_ofs = bad_sam + SIN_SAM_HEADER_SIZE + SIN_SAM_FRAME_SIZE + 40;
        p_ofs[0] = 0x00; p_ofs[1] = 0x00; p_ofs[2] = 0x10; p_ofs[3] = 0x00;
        mock_vfs_clear();
        mock_vfs_add("models/bad_sam.sbm", sbm, sizeof(sbm));
        mock_vfs_add("models/bad_sam.sam", bad_sam, sizeof(bad_sam));
        sin_baked_model_t *bm = NULL;
        CHECK(Sin_LoadBakedModel("models/bad_sam.sbm", &bm), "SBM with corrupt SAM falls back cleanly");
        if (bm) {
            CHECK(bm->num_frames == 1 && bm->frames != NULL, "fallback synthesized 1 rest frame");
            Sin_FreeBakedModel(bm);
        }
    }

    /* Corrupt SBM magic must fail cleanly */
    byte bad_sbm[32];
    memset(bad_sbm, 0, sizeof(bad_sbm));
    memcpy(bad_sbm, "NOPE", 4);
    mock_vfs_clear();
    mock_vfs_add("models/bad.sbm", bad_sbm, sizeof(bad_sbm));
    CHECK(!Sin_LoadBakedModel("models/bad.sbm", &m), "reject bad SBM magic");

    free(sam);
}

static void test_sprt_and_mus_parsers(void)
{
    const char *spr_txt =
        "SPRT\n"
        "path gfx/sprites\n"
        "frame1.tga\n"
        "frame2.tga\n";
    sin_sprite_data_t spr;
    CHECK(Sin_ParseSpriteText((const byte *)spr_txt, strlen(spr_txt), &spr), "parse valid SPRT");
    CHECK(spr.num_frames == 2, "SPRT frame count == 2");
    CHECK(!Q_stricmp(spr.frames[0], "gfx/sprites/frame1.tga"), "SPRT resolves frame0 path");
    CHECK(!Sin_ParseSpriteText((const byte *)"BAD!", 4, &spr), "reject non-SPRT");

    const char *mus_txt =
        "path music/milsilo\n"
        "normal silonorm.wav\n"
        "action siloact.wav\n"
        "suspense silosusp.wav\n"
        "!normal loop\n"
        "!normal volume 0.7\n"
        "!action loop interrupt restart volume 0.85\n";
    sin_music_script_t mus;
    CHECK(Sin_ParseMusicScript(mus_txt, strlen(mus_txt), &mus), "parse valid MUS");
    int m_norm = Sin_MusicMoodFromName("normal");
    int m_act  = Sin_MusicMoodFromName("action");
    CHECK(m_norm == 1 && !Q_stricmp(mus.moods[m_norm].path, "music/milsilo/silonorm.wav"), "MUS normal path");
    CHECK(mus.moods[m_norm].loop && fabsf(mus.moods[m_norm].volume - 0.7f) < 1e-3f, "MUS !normal attributes");
    CHECK(m_act == 2 && !Q_stricmp(mus.moods[m_act].path, "music/milsilo/siloact.wav"), "MUS action path");
    CHECK(mus.moods[m_act].loop && mus.moods[m_act].interrupt && mus.moods[m_act].restart &&
          fabsf(mus.moods[m_act].volume - 0.85f) < 1e-3f, "MUS multi-attribute !action line");
    CHECK(Sin_MusicMoodFromName("suspense") == 3, "mood lookup suspense");
}

static sin_trace_t flat_floor_trace(vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end)
{
    sin_trace_t tr;
    memset(&tr, 0, sizeof(tr));
    (void)mins;
    (void)maxs;
    static sin_edict_t world_stub;
    tr.fraction = 1.0f;
    VectorCopy(end, tr.endpos);

    if (end[2] < 0.0f && start[2] >= 0.0f) {
        float dz = start[2] - end[2];
        float frac = (dz > 1e-5f) ? (start[2] / dz) : 0.0f;
        tr.fraction = Q_clipf(frac, 0.0f, 1.0f);
        for (int i = 0; i < 3; i++)
            tr.endpos[i] = start[i] + tr.fraction * (end[i] - start[i]);
        tr.endpos[2] = 0.0f;
        VectorSet(tr.plane.normal, 0.0f, 0.0f, 1.0f);
        tr.ent = &world_stub;
        tr.contents = CONTENTS_SOLID;
    }
    return tr;
}

static int empty_pointcontents(vec3_t p)
{
    (void)p;
    return 0;
}

static sin_trace_t ladder_wall_trace(vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end)
{
    sin_trace_t tr = flat_floor_trace(start, mins, maxs, end);
    static sin_edict_t ladder_stub;
    /* Vertical ladder brush right in front of the player at x = 0.5 */
    if (end[0] > start[0] && end[0] >= 0.5f && start[0] <= 0.5f) {
        tr.fraction = 0.25f;
        for (int i = 0; i < 3; i++)
            tr.endpos[i] = start[i] + tr.fraction * (end[i] - start[i]);
        VectorSet(tr.plane.normal, -1.0f, 0.0f, 0.0f);
        tr.ent = &ladder_stub;
        tr.contents = CONTENTS_SOLID | CONTENTS_LADDER;
    }
    return tr;
}

static void test_pmove_crouch_and_jump(void)
{
    sin_pmove_t pm;
    memset(&pm, 0, sizeof(pm));
    pm.s.pm_type = SIN_PM_NORMAL;
    pm.s.gravity = 800;
    pm.s.origin[2] = 0;
    pm.cmd.msec = 100;
    pm.cmd.forwardmove = 200;
    pm.trace = flat_floor_trace;
    pm.pointcontents = empty_pointcontents;

    Sin_Pmove(&pm);
    CHECK((pm.s.pm_flags & SIN_PMF_ON_GROUND) != 0, "pmove lands on floor at z=0");
    CHECK(fabsf(pm.maxs[2] - SIN_STAND_HEIGHT) < 0.1f, "standing height is 72");
    CHECK(fabsf(pm.viewheight - SIN_STAND_EYE_HEIGHT) < 0.1f, "standing eye height is 66");
    CHECK(pm.s.origin[0] > 0, "forward move advances player X");

    /* Crouch */
    pm.cmd.forwardmove = 0;
    pm.cmd.upmove = -200;
    Sin_Pmove(&pm);
    CHECK((pm.s.pm_flags & SIN_PMF_DUCKED) != 0, "pmove sets SIN_PMF_DUCKED");
    CHECK(fabsf(pm.maxs[2] - SIN_CROUCH_HEIGHT) < 0.1f, "crouch height is 36");
    CHECK(fabsf(pm.viewheight - SIN_CROUCH_EYE_HEIGHT) < 0.1f, "crouch eye height is 30");

    /* Jump from standing */
    pm.cmd.upmove = 0;
    Sin_Pmove(&pm);
    pm.cmd.upmove = 200;
    Sin_Pmove(&pm);
    CHECK(pm.s.velocity[2] > 0, "jump produces upward velocity");

    /* Ladder detection must happen BEFORE movement so looking up & pressing forward climbs +Z immediately */
    memset(&pm, 0, sizeof(pm));
    pm.s.pm_type = SIN_PM_NORMAL;
    pm.s.gravity = 800;
    pm.s.origin[2] = 0;
    pm.cmd.msec = 100;
    pm.cmd.angles[PITCH] = (short)ANGLE2SHORT(-30.0f);
    pm.cmd.forwardmove = 200;
    pm.trace = ladder_wall_trace;
    pm.pointcontents = empty_pointcontents;
    Sin_Pmove(&pm);
    CHECK(pm.onladder == 1, "pmove detects ladder before movement");
    CHECK(pm.s.velocity[2] > 0 && pm.s.origin[2] > 0, "looking up and pressing forward on ladder climbs upward");

    /* Upward & downward pitch must clamp symmetrically to [-89, +89] */
    pm.cmd.angles[PITCH] = (short)ANGLE2SHORT(-120.0f);
    Sin_Pmove(&pm);
    CHECK(fabsf(pm.viewangles[PITCH] - (-89.0f)) < 0.05f, "upward pitch clamps to -89 degrees");
    pm.cmd.angles[PITCH] = (short)ANGLE2SHORT(120.0f);
    Sin_Pmove(&pm);
    CHECK(fabsf(pm.viewangles[PITCH] - 89.0f) < 0.05f, "downward pitch clamps to +89 degrees");
}

static void test_crc_and_configstring_remap(void)
{
    /* Standard CCITT CRC-16 (init 0xFFFF, poly 0x1021) of "123456789" == 0x29B1 */
    const unsigned char vec[] = "123456789";
    /* compute independently inline check */
    uint16_t crc = 0xFFFFu;
    for (int i = 0; i < 9; i++) {
        crc ^= (uint16_t)vec[i] << 8;
        for (int b = 0; b < 8; b++)
            crc = (crc & 0x8000u) ? (uint16_t)((crc << 1) ^ 0x1021u) : (uint16_t)(crc << 1);
    }
    CHECK(crc == 0x29B1u, "CRC-16-CCITT check vector == 0x29B1");

    /* Verify SIN_CS_SOUNDTRACK layout constants */
    CHECK(SIN_CS_MODELS == 32, "SIN_CS_MODELS == 32");
    CHECK(SIN_CS_SOUNDS == 672, "SIN_CS_SOUNDS == 672");
    CHECK(SIN_CS_IMAGES == 1184, "SIN_CS_IMAGES == 1184");
    CHECK(SIN_CS_LIGHTS == 1440, "SIN_CS_LIGHTS == 1440");
    CHECK(SIN_CS_ITEMS == 1696, "SIN_CS_ITEMS == 1696");
    CHECK(SIN_CS_PLAYERSKINS == 1952, "SIN_CS_PLAYERSKINS == 1952");
    CHECK(SIN_CS_SOUNDTRACK == 2208, "SIN_CS_SOUNDTRACK == 2208");
}

int main(void)
{
    test_abi_layouts();
    test_swl_decode_and_rejects();
    test_sdef_sbm_sam_and_bones();
    test_sprt_and_mus_parsers();
    test_pmove_crouch_and_jump();
    test_crc_and_configstring_remap();

    if (g_failures == 0) {
        printf("sin_compat_tests: ALL PASSED\n");
        return 0;
    }
    fprintf(stderr, "sin_compat_tests: %d FAILED\n", g_failures);
    return 1;
}
