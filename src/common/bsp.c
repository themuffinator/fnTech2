/*
Copyright (C) 1997-2001 Id Software, Inc.
Copyright (C) 2008 Andrey Nazarov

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

// bsp.c -- model loading

#include "shared/shared.h"
#include "shared/list.h"
#include "common/bsp.h"
#include "common/cmd.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/files.h"
#include "common/game_profile.h"
#include "common/intreadwrite.h"
#include "common/jobs.h"
#include "format/anachronox.h"
#if USE_REF
#include "renderer/load_profiler.h"
#endif
#include "common/math.h"
#include "common/mdfour.h"
#include "common/relight.h"
#include "common/sizebuf.h"
#include "common/utils.h"
#include "format/sin.h"
#include "format/heretic2.h"
#include "format/daikatana.h"
#include "format/sof.h"
#include "q1/q1_bsp.h"
#include "system/hunk.h"
#ifdef _MSC_VER
#include <intrin.h>
#endif

extern mtexinfo_t nulltexinfo;

static cvar_t *map_visibility_patch;
static cvar_t *r_relight;
static cvar_t *r_relight_verify;
static cvar_t *r_relight_variant;
static cvar_t *r_relight_indirect;
static cvar_t *r_relight_color_pipeline;
static cvar_t *r_relight_atmosphere;
static cvar_t *r_relight_deluxemap;

/*
===============================================================================

                    LUMP LOADING

===============================================================================
*/

#define BSP_ALIGN   64

#define BSP_ALLOC(size) \
    Hunk_Alloc(&bsp->hunk, size, BSP_ALIGN)

#define BSP_ERROR(msg) \
    Com_SetLastError(va("%s: %s", __func__, msg))

#define BSP_ENSURE(cond, msg) \
    do { if (!(cond)) { BSP_ERROR(msg); return Q_ERR_INVALID_FORMAT; } } while (0)

#define BSP_EXTENDED 0
#include "bsp_template.c"

#define BSP_EXTENDED 1
#include "bsp_template.c"

bool BSP_IsSiNHeader(const byte *buf, size_t len)
{
    if (!buf || len < 8 + SIN_BSP_HEADER_LUMPS * sizeof(lump_t))
        return false;
    return RL32(buf) == SIN_RBSP_IDENT && RL32(buf + 4) == SIN_RBSP_VERSION;
}

static uint32_t BSP_MapSiNSurfFlags(uint32_t sin_flags, float translucence)
{
    uint32_t out = 0;

    if (sin_flags & SIN_SURF_LIGHT)
        out |= SURF_LIGHT;
    if (sin_flags & SIN_SURF_SLICK)
        out |= SURF_SLICK;
    if (sin_flags & SIN_SURF_SKY)
        out |= SURF_SKY;
    if (sin_flags & SIN_SURF_WARP)
        out |= SURF_WARP;
    if (sin_flags & (SIN_SURF_CONVEYOR | SIN_SURF_TRANSLATE))
        out |= SURF_FLOWING;
    if (sin_flags & SIN_SURF_NODRAW)
        out |= SURF_NODRAW;
    if (sin_flags & SIN_SURF_ADD)
        out |= SURF_TRANS66;
    else if (translucence > 0.01f && translucence < 0.99f)
        out |= (translucence < 0.5f) ? SURF_TRANS33 : SURF_TRANS66;

    return out;
}

static int BSP_LoadTexinfoSiN(bsp_t *const bsp, const byte *in, const size_t count)
{
    mtexinfo_t *out;
    sin_bsp_texinfo_t *sin_out;

    bsp->numtexinfo = (int)count;
    bsp->texinfo = out = BSP_ALLOC(sizeof(*out) * count);
    bsp->sin_texinfo = sin_out = BSP_ALLOC(sizeof(*sin_out) * count);

    for (size_t i = 0; i < count; i++, out++, sin_out++, in += SIN_BSP_TEXINFO_SIZE) {
#if USE_REF
        for (int j = 0; j < 2; j++) {
            const byte *vp = in + (size_t)j * 16;
            out->axis[j][0] = LongToFloat(RL32(vp + 0));
            out->axis[j][1] = LongToFloat(RL32(vp + 4));
            out->axis[j][2] = LongToFloat(RL32(vp + 8));
            out->offset[j]  = LongToFloat(RL32(vp + 12));
        }
#endif
        uint32_t raw_flags = RL32(in + 32);
        char texname[64];
        size_t tlen = Q_strnlen((const char *)(in + 36), 63);
        memcpy(texname, in + 36, tlen);
        texname[tlen] = '\0';

        sin_out->raw_flags    = raw_flags;
        sin_out->trans_mag    = LongToFloat(RL32(in + 104));
        sin_out->trans_angle  = LongToFloat(RL32(in + 108));
        sin_out->translucence = LongToFloat(RL32(in + 112));
        sin_out->animtime     = LongToFloat(RL32(in + 116));
        sin_out->nonlit       = LongToFloat(RL32(in + 120));
        sin_out->restitution  = LongToFloat(RL32(in + 124));
        sin_out->friction     = LongToFloat(RL32(in + 128));
        sin_out->direct       = LongToFloat(RL32(in + 132));
        sin_out->color[0]     = LongToFloat(RL32(in + 136));
        sin_out->color[1]     = LongToFloat(RL32(in + 140));
        sin_out->color[2]     = LongToFloat(RL32(in + 144));

        size_t glen = Q_strnlen((const char *)(in + 148), 31);
        memcpy(sin_out->groupname, in + 148, glen);
        sin_out->groupname[glen] = '\0';

        out->c.flags = (int)BSP_MapSiNSurfFlags(raw_flags, sin_out->translucence);
        out->c.value = (int)sin_out->direct;
        out->c.id = (int)i + 1;

        Q_strlcpy(out->c.name, texname, sizeof(out->c.name));
        Q_strlcpy(out->name, texname, sizeof(out->name));
        Q_strlcpy(out->c.surface_v3.name, out->c.name, sizeof(out->c.surface_v3.name));
        out->c.surface_v3.flags = out->c.flags;
        out->c.surface_v3.value = out->c.value;

#if USE_REF
        int32_t next = (int32_t)RL32(in + 100);
        out->draw_flags = out->c.flags;
        if (next > 0) {
            BSP_ENSURE((size_t)next < count, "Bad anim chain");
            out->next = bsp->texinfo + next;
        } else {
            out->next = NULL;
        }
#endif
    }

#if USE_REF
    out = bsp->texinfo;
    for (size_t i = 0; i < count; i++, out++) {
        out->numframes = 1;
        for (mtexinfo_t *step = out->next; step && step != out; step = step->next) {
            if (out->numframes == (int)count) {
                BSP_ERROR("Infinite anim chain");
                return Q_ERR_INFINITE_LOOP;
            }
            out->numframes++;
        }
    }
#endif

    return Q_ERR_SUCCESS;
}

static int BSP_LoadBrushSidesSiN(bsp_t *const bsp, const byte *in, const size_t count)
{
    mbrushside_t *out;

    bsp->numbrushsides = (int)count;
    bsp->brushsides = out = BSP_ALLOC(sizeof(*out) * count);

    for (size_t i = 0; i < count; i++, out++, in += SIN_BSP_BRUSHSIDE_SIZE) {
        uint32_t planenum = RL16(in + 0);
        BSP_ENSURE(planenum < (uint32_t)bsp->numplanes, "Bad planenum");
        out->plane = bsp->planes + planenum;

        uint16_t texinfo = RL16(in + 2);
        if (texinfo == (uint16_t)-1) {
            out->texinfo = &nulltexinfo;
        } else {
            BSP_ENSURE(texinfo < (uint32_t)bsp->numtexinfo, "Bad texinfo");
            out->texinfo = bsp->texinfo + texinfo;
        }
    }

    return Q_ERR_SUCCESS;
}

#if USE_REF
static int BSP_LoadFacesSiN(bsp_t *const bsp, const byte *in, const size_t count)
{
    mface_t *out;

    bsp->numfaces = (int)count;
    bsp->faces = out = BSP_ALLOC(sizeof(*out) * count);

    for (size_t i = 0; i < count; i++, out++, in += SIN_BSP_FACE_SIZE) {
        uint32_t planenum = RL16(in + 0);
        BSP_ENSURE(planenum < (uint32_t)bsp->numplanes, "Bad planenum");
        out->plane = bsp->planes + planenum;

        out->drawflags = RL16(in + 2) & DSURF_PLANEBACK;

        uint32_t firstedge = RL32(in + 4);
        uint32_t numedges = RL16(in + 8);
        BSP_ENSURE(numedges >= 3 && numedges <= 4096 &&
                   (uint64_t)firstedge + numedges <= (uint64_t)bsp->numsurfedges, "Bad surfedges");
        out->firstsurfedge = bsp->surfedges + firstedge;
        out->numsurfedges = (uint16_t)numedges;

        uint32_t texinfo = RL16(in + 10);
        BSP_ENSURE(texinfo < (uint32_t)bsp->numtexinfo, "Bad texinfo");
        out->texinfo = bsp->texinfo + texinfo;

        int j = 0;
        for (int s = 0; s < SIN_BSP_MAX_LIGHTMAPS && j < MAX_LIGHTMAPS; s++) {
            byte st = in[12 + s];
            if (st == 255)
                break;
            out->styles[j++] = st;
        }
        out->numstyles = (byte)j;
        for (; j < MAX_LIGHTMAPS; j++)
            out->styles[j] = 255;

        uint32_t lightofs = RL32(in + 28);
        if (lightofs == (uint32_t)-1 || bsp->numlightmapbytes == 0) {
            out->lightmap = NULL;
        } else {
            BSP_ENSURE(lightofs < (uint32_t)bsp->numlightmapbytes, "Bad lightofs");
            out->lightmap = bsp->lightmap + lightofs;
        }
    }

    return Q_ERR_SUCCESS;
}

/*
 * Soldier of Fortune IBSP v46 44-byte face loader:
 *   0..11:  uint16 planenum, int16 side, int32 firstedge, int16 numedges, int16 texinfo
 *   12..21: 10 bytes lighting / sub-surface metadata
 *   22..25: byte styles[4]
 *   26..27: uint16 reserved
 *   28..31: int32 lightofs
 *   32..35: uint8 lm_width, uint8 lm_height, uint8 lm_scale_s, uint8 lm_scale_t
 *   36..39: int16 texturemins[2]
 *   40..43: int16 extents[2]
 */
static int BSP_LoadFacesSoF(bsp_t *const bsp, const byte *in, const size_t count)
{
    mface_t *out;

    bsp->numfaces = (int)count;
    bsp->faces = out = BSP_ALLOC(sizeof(*out) * count);

    for (size_t i = 0; i < count; i++, out++, in += SOF_BSP_FACE_DISKSIZE) {
        uint32_t planenum = RL16(in + 0);
        BSP_ENSURE(planenum < (uint32_t)bsp->numplanes, "Bad planenum");
        out->plane = bsp->planes + planenum;

        out->drawflags = RL16(in + 2) & DSURF_PLANEBACK;

        uint32_t firstedge = RL32(in + 4);
        uint32_t numedges = RL16(in + 8);
        BSP_ENSURE(numedges >= 3 && numedges <= 4096 &&
                   (uint64_t)firstedge + numedges <= (uint64_t)bsp->numsurfedges, "Bad surfedges");
        out->firstsurfedge = bsp->surfedges + firstedge;
        out->numsurfedges = (uint16_t)numedges;

        uint32_t texinfo = RL16(in + 10);
        BSP_ENSURE(texinfo < (uint32_t)bsp->numtexinfo, "Bad texinfo");
        out->texinfo = bsp->texinfo + texinfo;

        int j;
        for (j = 0; j < MAX_LIGHTMAPS && in[22 + j] != 255; j++)
            out->styles[j] = in[22 + j];
        for (out->numstyles = (byte)j; j < MAX_LIGHTMAPS; j++)
            out->styles[j] = 255;

        uint32_t lightofs = RL32(in + 28);
        uint8_t lm_w = in[32];
        uint8_t lm_h = in[33];
        uint8_t scale_s = in[34] ? in[34] : 1;
        uint8_t scale_t = in[35] ? in[35] : 1;
        int16_t texmins_s = (int16_t)RL16(in + 36);
        int16_t texmins_t = (int16_t)RL16(in + 38);

        float step_s = 16.0f * (float)scale_s;
        float step_t = 16.0f * (float)scale_t;
        VectorScale(out->texinfo->axis[0], 1.0f / step_s, out->lm_axis[0]);
        VectorScale(out->texinfo->axis[1], 1.0f / step_t, out->lm_axis[1]);
        out->lm_offset[0] = (out->texinfo->offset[0] - (float)texmins_s) / step_s;
        out->lm_offset[1] = (out->texinfo->offset[1] - (float)texmins_t) / step_t;
        out->lm_scale[0] = step_s;
        out->lm_scale[1] = step_t;
        out->lm_width = lm_w;
        out->lm_height = lm_h;

        if (lightofs == (uint32_t)-1 || bsp->numlightmapbytes == 0 ||
            lm_w == 0 || lm_h == 0 || out->numstyles == 0) {
            out->lightmap = NULL;
            out->lm_width = 0;
            out->lm_height = 0;
        } else {
            uint64_t need = (uint64_t)lm_w * (uint64_t)lm_h * 3u * (uint64_t)out->numstyles;
            if ((uint64_t)lightofs + need <= (uint64_t)bsp->numlightmapbytes) {
                out->lightmap = bsp->lightmap + lightofs;
            } else {
                out->lightmap = NULL;
                out->lm_width = 0;
                out->lm_height = 0;
            }
        }
    }

    bsp->lm_decoupled = true;
    return Q_ERR_SUCCESS;
}
#endif

/* Daikatana IBSP v41 leaf loader (32-byte dleaf_t = 28B Q2 leaf + 4B brushnum). */
static int BSP_LoadLeafsDK(bsp_t *const bsp, const byte *in, const size_t count)
{
    mleaf_t *out;

    BSP_ENSURE(count > 0, "Map with no leafs");

    bsp->numleafs = (int)count;
    bsp->leafs = out = BSP_ALLOC(sizeof(*out) * count);

    for (size_t i = 0; i < count; i++, out++) {
        out->plane = NULL;
        uint32_t raw_contents = RL32(in);
        in += 4;
        out->contents[0] = out->contents[1] = (int)DK_MapContentsFlags(raw_contents);

        uint16_t cluster = RL16(in);
        in += 2;
        if (cluster == (uint16_t)-1) {
            out->cluster = -1;
        } else if (bsp->vis == NULL) {
            out->cluster = 0;
        } else {
            BSP_ENSURE(cluster < bsp->vis->numclusters, "Bad cluster");
            out->cluster = cluster;
        }

        uint16_t area = RL16(in);
        in += 2;
        BSP_ENSURE(area < (uint32_t)bsp->numareas, "Bad area");
        out->area = area;

#if USE_REF
        out->mins[0] = (int16_t)RL16(in + 0);
        out->mins[1] = (int16_t)RL16(in + 2);
        out->mins[2] = (int16_t)RL16(in + 4);
        out->maxs[0] = (int16_t)RL16(in + 6);
        out->maxs[1] = (int16_t)RL16(in + 8);
        out->maxs[2] = (int16_t)RL16(in + 10);
        in += 12;

        uint16_t firstleafface = RL16(in + 0);
        uint16_t numleaffaces = RL16(in + 2);
        in += 4;
        BSP_ENSURE((uint64_t)firstleafface + numleaffaces <= (uint64_t)bsp->numleaffaces, "Bad leaffaces");
        out->firstleafface = bsp->leaffaces + firstleafface;
        out->numleaffaces = numleaffaces;

        out->parent = NULL;
        out->visframe = -1;
#else
        in += 16;
#endif

        uint16_t firstleafbrush = RL16(in + 0);
        uint16_t numleafbrushes = RL16(in + 2);
        in += 4;
        BSP_ENSURE((uint64_t)firstleafbrush + numleafbrushes <= (uint64_t)bsp->numleafbrushes, "Bad leafbrushes");
        out->firstleafbrush = bsp->leafbrushes + firstleafbrush;
        out->numleafbrushes = numleafbrushes;

        out->dk_brushnum = (int32_t)RL32(in);
        in += 4;
    }

    BSP_ENSURE(bsp->leafs[0].contents[0] == CONTENTS_SOLID, "Map leaf 0 is not CONTENTS_SOLID");

    return Q_ERR_SUCCESS;
}

/*
 * Soldier of Fortune IBSP v46 32-byte leaf loader:
 *   0..3:   int32 contents
 *   4..5:   int16 cluster
 *   6..7:   int16 area
 *   8..9:   int16 region (SoF zone index)
 *   10..15: int16 mins[3]
 *   16..21: int16 maxs[3]
 *   22..23: uint16 firstleafface
 *   24..25: uint16 numleaffaces
 *   26..27: uint16 firstleafbrush
 *   28..29: uint16 numleafbrushes
 *   30..31: int16 pad
 */
static int BSP_LoadLeafsSoF(bsp_t *const bsp, const byte *in, const size_t count)
{
    mleaf_t *out;

    BSP_ENSURE(count > 0, "Map with no leafs");

    bsp->numleafs = (int)count;
    bsp->leafs = out = BSP_ALLOC(sizeof(*out) * count);

    for (size_t i = 0; i < count; i++, out++, in += SOF_BSP_LEAF_DISKSIZE) {
        out->plane = NULL;
        out->contents[0] = out->contents[1] = RL32(in + 0);

        uint32_t cluster = RL16(in + 4);
        if (cluster == (uint16_t)-1) {
            out->cluster = -1;
        } else if (bsp->vis == NULL) {
            out->cluster = 0;
        } else {
            BSP_ENSURE(cluster < bsp->vis->numclusters, "Bad cluster");
            out->cluster = (int)cluster;
        }

        uint32_t area = RL16(in + 6);
        BSP_ENSURE(area < (uint32_t)bsp->numareas, "Bad area");
        out->area = (int)area;

#if USE_REF
        out->mins[0] = (int16_t)RL16(in + 10);
        out->mins[1] = (int16_t)RL16(in + 12);
        out->mins[2] = (int16_t)RL16(in + 14);
        out->maxs[0] = (int16_t)RL16(in + 16);
        out->maxs[1] = (int16_t)RL16(in + 18);
        out->maxs[2] = (int16_t)RL16(in + 20);

        uint32_t firstleafface = RL16(in + 22);
        uint32_t numleaffaces = RL16(in + 24);
        BSP_ENSURE((uint64_t)firstleafface + numleaffaces <= (uint64_t)bsp->numleaffaces, "Bad leaffaces");
        out->firstleafface = bsp->leaffaces + firstleafface;
        out->numleaffaces = numleaffaces;

        out->parent = NULL;
        out->visframe = -1;
#endif

        uint32_t firstleafbrush = RL16(in + 26);
        uint32_t numleafbrushes = RL16(in + 28);
        BSP_ENSURE((uint64_t)firstleafbrush + numleafbrushes <= (uint64_t)bsp->numleafbrushes, "Bad leafbrushes");
        out->firstleafbrush = bsp->leafbrushes + firstleafbrush;
        out->numleafbrushes = numleafbrushes;
    }

    BSP_ENSURE(bsp->leafs[0].contents[0] == CONTENTS_SOLID, "Map leaf 0 is not CONTENTS_SOLID");

    return Q_ERR_SUCCESS;
}

/*
===============================================================================

                    MAP LOADING

===============================================================================
*/

typedef struct {
    const char *name;
    void (*load)(bsp_t *, const byte *, size_t);
    size_t (*parse_header)(bsp_t *, const byte *, size_t);
} xlump_info_t;

typedef struct {
    int (*load[4])(bsp_t *const, const byte *, const size_t);
    const char *name;
    uint8_t lump;
    uint8_t disksize[4];
    uint32_t memsize;
} lump_info_t;

typedef struct {
    int ofs;
    const char *name;
} bsp_stat_t;

#define L(name, lump, mem_t, disksize1, disksize2) \
    { { BSP_Load##name, BSP_Load##name, BSP_Load##name, BSP_Load##name }, #name, lump, { disksize1, disksize2, disksize1, disksize1 }, sizeof(mem_t) }

#define E(name, lump, mem_t, disksize1, disksize2) \
    { { BSP_Load##name, BSP_Load##name##Ext, BSP_Load##name, BSP_Load##name }, #name, lump, { disksize1, disksize2, disksize1, disksize1 }, sizeof(mem_t) }

#define SIN(name, lump, mem_t, disksize1, disksize2, disksizesin) \
    { { BSP_Load##name, BSP_Load##name, BSP_Load##name##SiN, BSP_Load##name }, #name, lump, { disksize1, disksize2, disksizesin, disksize1 }, sizeof(mem_t) }

#define ESIN(name, lump, mem_t, disksize1, disksize2, disksizesin) \
    { { BSP_Load##name, BSP_Load##name##Ext, BSP_Load##name##SiN, BSP_Load##name }, #name, lump, { disksize1, disksize2, disksizesin, disksize1 }, sizeof(mem_t) }

#define ESOF(name, lump, mem_t, disksize1, disksize2, disksizesof) \
    { { BSP_Load##name, BSP_Load##name##Ext, BSP_Load##name, BSP_Load##name##SoF }, #name, lump, { disksize1, disksize2, disksize1, disksizesof }, sizeof(mem_t) }

#define ESINSOF(name, lump, mem_t, disksize1, disksize2, disksizesin, disksizesof) \
    { { BSP_Load##name, BSP_Load##name##Ext, BSP_Load##name##SiN, BSP_Load##name##SoF }, #name, lump, { disksize1, disksize2, disksizesin, disksizesof }, sizeof(mem_t) }

static const lump_info_t bsp_lumps[] = {
    L(Visibility,    3, byte,            1,  1),
    SIN(Texinfo,     5, mtexinfo_t,     76, 76, SIN_BSP_TEXINFO_SIZE),
    L(Planes,        1, cplane_t,       20, 20),
    ESIN(BrushSides,15, mbrushside_t,    4,  8, SIN_BSP_BRUSHSIDE_SIZE),
    L(Brushes,      14, mbrush_t,       12, 12),
    E(LeafBrushes,  10, mbrush_t *,      2,  4),
    L(AreaPortals,  18, mareaportal_t,   8,  8),
    L(Areas,        17, marea_t,         8,  8),
#if USE_REF
    L(Lightmap,      7, byte,            1,  1),
    L(Vertices,      2, mvertex_t,      12, 12),
    E(Edges,        11, medge_t,         4,  8),
    L(SurfEdges,    12, msurfedge_t,     4,  4),
    ESINSOF(Faces,   6, mface_t,        20, 28, SIN_BSP_FACE_SIZE, SOF_BSP_FACE_DISKSIZE),
    E(LeafFaces,     9, mface_t *,       2,  4),
#endif
    ESOF(Leafs,      8, mleaf_t,        28, 52, SOF_BSP_LEAF_DISKSIZE),
    E(Nodes,         4, mnode_t,        28, 44),
    L(SubModels,    13, mmodel_t,       48, 48),
    L(EntString,     0, char,            1,  1),
};

#undef L
#undef E
#undef SIN
#undef ESIN
#undef ESOF
#undef ESINSOF

#define F(x) { offsetof(bsp_t, num##x), #x }

static const bsp_stat_t bsp_stats[] = {
    F(brushsides),
    F(texinfo),
    F(planes),
    F(nodes),
    F(leafs),
    F(leafbrushes),
    F(models),
    F(brushes),
    F(visibility),
    F(entitychars),
    F(areas),
    F(areaportals),
#if USE_REF
    F(faces),
    F(leaffaces),
    F(lightmapbytes),
    F(vertices),
    F(edges),
    F(surfedges),
#endif
};

#undef F

static list_t   bsp_cache;

static void BSP_PrintStats(const bsp_t *bsp)
{
    for (int i = 0; i < q_countof(bsp_stats); i++)
        Com_Printf("%8d : %s\n", *(int *)((byte *)bsp + bsp_stats[i].ofs), bsp_stats[i].name);

    if (bsp->vis)
        Com_Printf("%8u : clusters\n", bsp->vis->numclusters);

#if USE_REF
    const lightgrid_t *grid = &bsp->lightgrid;
    if (grid->numleafs) {
        Com_Printf(
            "%8u : lightgrid styles\n"
            "%8u : lightgrid nodes\n"
            "%8u : lightgrid leafs\n"
            "%8u : lightgrid samples\n",
            grid->numstyles, grid->numnodes, grid->numleafs, grid->numsamples);
    }
#endif

    if (bsp->extended || bsp->has_bspx || bsp->is_sin_rbsp || bsp->is_dk_bsp || bsp->is_anox_bsp || bsp->is_sof_bsp || bsp->relight) {
        Com_Printf("Features :");
        if (bsp->is_sin_rbsp)
            Com_Printf(" RBSP");
        if (bsp->is_dk_bsp)
            Com_Printf(" DK_IBSP41");
        if (bsp->is_anox_bsp)
            Com_Printf(" ANOX_IBSP38");
        if (bsp->is_sof_bsp)
            Com_Printf(" SOF_IBSP46");
        if (bsp->extended)
            Com_Printf(" QBSP");
        if (bsp->has_bspx)
            Com_Printf(" BSPX");
        if (bsp->relight)
            Com_Printf(" RLIT");
#if USE_REF
        if (bsp->lm_decoupled)
            Com_Printf(" DECOUPLED_LM");
        if (grid->numleafs)
            Com_Printf(" LIGHTGRID_OCTREE");
#endif
        Com_Printf("\n");
    }
    if (bsp->relight)
        RLIT_PrintSummary(bsp);
    Com_Printf("Checksum : %#x\n", bsp->checksum);

    Com_Printf("------------------\n");
}

static void BSP_List_f(void)
{
    bsp_t *bsp;
    size_t bytes;
    bool verbose = Cmd_Argc() > 1;

    if (LIST_EMPTY(&bsp_cache)) {
        Com_Printf("BSP cache is empty\n");
        return;
    }

    Com_Printf("------------------\n");
    bytes = 0;

    LIST_FOR_EACH(bsp_t, bsp, &bsp_cache, entry) {
        Com_Printf("%8zu : %s (%d refs)\n",
                   bsp->hunk.mapped, bsp->name, bsp->refcount);
        if (verbose)
            BSP_PrintStats(bsp);
        bytes += bsp->hunk.mapped;
    }
    Com_Printf("Total resident: %zu\n", bytes);
}

static bsp_t *BSP_Find(const char *name)
{
    bsp_t *bsp;

    LIST_FOR_EACH(bsp_t, bsp, &bsp_cache, entry) {
        if (!FS_pathcmp(bsp->name, name)) {
            return bsp;
        }
    }

    return NULL;
}

static int BSP_SetParent(mnode_t *node, unsigned key)
{
    mnode_t *child;
#if USE_REF
    mface_t *face;
    int i;
#endif

    while (node->plane) {
#if USE_REF
        // a face may never belong to more than one node
        for (i = 0, face = node->firstface; i < node->numfaces; i++, face++) {
            if (face->drawframe) {
                BSP_ERROR("Duplicate face");
                return Q_ERR_INFINITE_LOOP;
            }
            face->drawframe = key;
        }
#endif

        child = node->children[0];
        if (child->parent) {
            BSP_ERROR("Cycle encountered");
            return Q_ERR_INFINITE_LOOP;
        }
        child->parent = node;
        if (BSP_SetParent(child, key)) {
            return Q_ERR_INFINITE_LOOP;
        }

        child = node->children[1];
        if (child->parent) {
            BSP_ERROR("Cycle encountered");
            return Q_ERR_INFINITE_LOOP;
        }
        child->parent = node;
        node = child;
    }

    return Q_ERR_SUCCESS;
}

static int BSP_ValidateTree(bsp_t *bsp)
{
    mmodel_t *mod;
    int i, ret;
#if USE_REF
    mface_t *face;
    int j;
#endif

    // what the fuck?
    if (bsp->checksum == 0x247a28b4 && bsp->nummodels == 99 &&
        bsp->models[90].headnode == bsp->models[91].headnode)
        bsp->models[90].headnode = (mnode_t *)bsp->leafs;

    for (i = 0, mod = bsp->models; i < bsp->nummodels; i++, mod++) {
        if (i == 0 && mod->headnode != bsp->nodes) {
            BSP_ERROR("Map model 0 headnode is not the first node");
            return Q_ERR_INVALID_FORMAT;
        }

        ret = BSP_SetParent(mod->headnode, ~i);
        if (ret) {
            return ret;
        }

#if USE_REF
        // a face may never belong to more than one model
        for (j = 0, face = mod->firstface; j < mod->numfaces; j++, face++) {
            if (face->drawframe && face->drawframe != ~i) {
                BSP_ERROR("Duplicate face");
                return Q_ERR_INFINITE_LOOP;
            }
            face->drawframe = ~i;
        }
#endif
    }

    return Q_ERR_SUCCESS;
}

// also calculates the last portal number used
// by CM code to allocate portalopen[] array
static int BSP_ValidateAreaPortals(bsp_t *bsp)
{
    mareaportal_t   *p;
    int             i;

    bsp->numportals = 0;
    for (i = 0, p = bsp->areaportals; i < bsp->numareaportals; i++, p++) {
        BSP_ENSURE(p->portalnum < bsp->numareaportals, "Bad portalnum");
        BSP_ENSURE(p->otherarea < bsp->numareas, "Bad otherarea");
        bsp->numportals = max(bsp->numportals, p->portalnum + 1);
    }

    return Q_ERR_SUCCESS;
}

void BSP_Free(bsp_t *bsp)
{
    if (!bsp) {
        return;
    }
    Q_assert(bsp->refcount > 0);
    if (--bsp->refcount == 0) {
        RLIT_Free(bsp->relight);
        bsp->relight = NULL;
        Q1_BSP_FreeData(bsp->q1_data);
        bsp->q1_data = NULL;
        Z_Free(bsp->pvs_matrix);
        Z_Free(bsp->pvs2_matrix);
        Hunk_Free(&bsp->hunk);
        if (bsp->entry.prev && bsp->entry.next) {
            List_Remove(&bsp->entry);
        }
#if USE_REF
        Z_Free(bsp->normals.normals);
        Z_Free(bsp->normals.normal_indices);
        Z_Free(bsp->deluxemap);
#endif
        Z_Free(bsp);
    }
}

#if USE_CLIENT

int BSP_LoadMaterials(bsp_t *bsp)
{
    char path[MAX_QPATH];
    mtexinfo_t *out;
    int i, step_id = FOOTSTEP_RESERVED_COUNT;
    qhandle_t f;

    if (bsp->numtexinfo <= 0)
        return step_id;

    FS_RefreshDirtyDirIndices();

    // Open-addressed hash tables replace the two O(N^2) backward texinfo scans
    // (texinfo->name deduplication and material->step_id deduplication).
    uint32_t cap = 64u;
    while (cap < (uint32_t)bsp->numtexinfo * 2u)
        cap <<= 1;
    uint32_t mask = cap - 1u;
    int *name_ht = Z_Malloc(cap * sizeof(*name_ht));
    int *mat_ht  = Z_Malloc(cap * sizeof(*mat_ht));
    for (uint32_t k = 0; k < cap; k++) {
        name_ht[k] = -1;
        mat_ht[k] = -1;
    }

    for (i = 0, out = bsp->texinfo; i < bsp->numtexinfo; i++, out++) {
        // See if we already loaded a material for this texinfo name
        uint32_t nh = Com_HashStringLen(out->name, SIZE_MAX, 0);
        uint32_t slot = nh & mask;
        int prev_idx = -1;
        while (name_ht[slot] != -1) {
            int idx = name_ht[slot];
            if (!Q_stricmp(bsp->texinfo[idx].name, out->name)) {
                prev_idx = idx;
                break;
            }
            slot = (slot + 1u) & mask;
        }
        if (prev_idx != -1) {
            strcpy(out->c.material, bsp->texinfo[prev_idx].c.material);
            out->step_id = bsp->texinfo[prev_idx].step_id;
            continue;
        }
        name_ht[slot] = i;

        // load material file (gated by O(1) VFS stem index to avoid miss/double probes)
        char stem[MAX_QPATH];
        Q_concat(stem, sizeof(stem), "textures/", out->name);
        if (FS_QueryStemExts(stem, 0) & FS_EXT_BIT_MAT) {
            Q_concat(path, sizeof(path), stem, ".mat");
            char matbuf[512];
            int rlen = 0;
            FS_OpenFile(path, &f, FS_MODE_READ | FS_FLAG_LOADFILE);
            if (f) {
                rlen = FS_Read(matbuf, sizeof(matbuf) - 1, f);
                FS_CloseFile(f);
            }
            if (rlen > 0) {
                matbuf[rlen] = '\0';
                const char *p = matbuf;
                while (*p && (unsigned char)*p <= ' ')
                    p++;
                /* Single-token retail Q2RE footstep .mat (e.g. "metal"), vs multi-token/JSON
                 * fnTech2 PBR/portal .mat (which may optionally declare "footstep <name>"). */
                bool is_kv_or_json = (*p == '{');
                if (!is_kv_or_json) {
                    const char *q = p;
                    while (*q && (unsigned char)*q > ' ')
                        q++;
                    while (*q && (unsigned char)*q <= ' ')
                        q++;
                    if (*q != '\0')
                        is_kv_or_json = true;
                }
                if (!is_kv_or_json) {
                    /* Strip trailing whitespace/newlines cleanly */
                    size_t toklen = 0;
                    while (p[toklen] && (unsigned char)p[toklen] > ' ' &&
                           toklen + 1 < sizeof(out->c.material)) {
                        out->c.material[toklen] = p[toklen];
                        toklen++;
                    }
                    out->c.material[toklen] = '\0';
                } else {
                    /* Extract optional "footstep" or "surface" value from PBR/portal .mat without
                     * emitting spurious "Bad material" warnings. */
                    const char *scan = p;
                    while (*scan) {
                        while (*scan && ((unsigned char)*scan <= ' ' || *scan == '{' ||
                                         *scan == '}' || *scan == ',' || *scan == ':' || *scan == '"'))
                            scan++;
                        if (!*scan)
                            break;
                        const char *ks = scan;
                        while (*scan && (unsigned char)*scan > ' ' &&
                               *scan != '"' && *scan != ':' && *scan != ',' && *scan != '}')
                            scan++;
                        size_t klen = (size_t)(scan - ks);
                        if ((klen == 8 && !Q_strncasecmp(ks, "footstep", 8)) ||
                            (klen == 7 && !Q_strncasecmp(ks, "surface", 7))) {
                            while (*scan && ((unsigned char)*scan <= ' ' || *scan == ':' || *scan == '"'))
                                scan++;
                            size_t vlen = 0;
                            while (scan[vlen] && (unsigned char)scan[vlen] > ' ' &&
                                   scan[vlen] != '"' && scan[vlen] != ',' && scan[vlen] != '}' &&
                                   vlen + 1 < sizeof(out->c.material)) {
                                out->c.material[vlen] = scan[vlen];
                                vlen++;
                            }
                            out->c.material[vlen] = '\0';
                            break;
                        }
                    }
                }
            }
        }

        if (out->c.material[0] && !COM_IsPath(out->c.material)) {
            Com_WPrintf("Bad material \"%s\" in %s\n", Com_MakePrintable(out->c.material), path);
            out->c.material[0] = 0;
        }

        if (!out->c.material[0] || !Q_stricmp(out->c.material, "default")) {
            out->step_id = FOOTSTEP_ID_DEFAULT;
            continue;
        }

        if (!Q_stricmp(out->c.material, "ladder")) {
            out->step_id = FOOTSTEP_ID_LADDER;
            continue;
        }

        // See if we already allocated a step_id for this material
        uint32_t mh = Com_HashStringLen(out->c.material, SIZE_MAX, 0);
        uint32_t mslot = mh & mask;
        int mat_idx = -1;
        while (mat_ht[mslot] != -1) {
            int idx = mat_ht[mslot];
            if (!Q_stricmp(bsp->texinfo[idx].c.material, out->c.material)) {
                mat_idx = idx;
                break;
            }
            mslot = (mslot + 1u) & mask;
        }
        if (mat_idx != -1) {
            out->step_id = bsp->texinfo[mat_idx].step_id;
        } else {
            out->step_id = step_id++;
            mat_ht[mslot] = i;
        }
    }

    Z_Free(name_ht);
    Z_Free(mat_ht);

    Com_DPrintf("%s: %d materials loaded\n", __func__, step_id);
    return step_id;
}

#endif

#if USE_REF

#define DECOUPLED_LM_BYTES  40

static void BSP_ParseDecoupledLM(bsp_t *bsp, const byte *in, size_t filelen)
{
    mface_t *out;
    bool errors;

    if (filelen % DECOUPLED_LM_BYTES) {
        Com_WPrintf("DECOUPLED_LM lump has odd size\n");
        return;
    }

    if (bsp->numfaces > filelen / DECOUPLED_LM_BYTES) {
        Com_WPrintf("DECOUPLED_LM lump too short\n");
        return;
    }

    out = bsp->faces;
    errors = false;
    for (int i = 0; i < bsp->numfaces; i++, out++) {
        out->lm_width = BSP_Short();
        out->lm_height = BSP_Short();

        uint32_t offset = BSP_Long();
        if (offset == -1)
            out->lightmap = NULL;
        else if (offset < bsp->numlightmapbytes)
            out->lightmap = bsp->lightmap + offset;
        else {
            out->lightmap = NULL;
            errors = true;
        }

        for (int j = 0; j < 2; j++) {
            BSP_Vector(out->lm_axis[j]);
            out->lm_offset[j] = BSP_Float();
        }
    }

    if (errors)
        Com_WPrintf("DECOUPLED_LM lump possibly corrupted\n");

    bsp->lm_decoupled = true;
}

#define FLAG_OCCLUDED   BIT(30)
#define FLAG_LEAF       BIT(31)

const lightgrid_sample_t *BSP_LookupLightgrid(const lightgrid_t *grid, const uint32_t point[3])
{
    if (!grid || !grid->leafs || !grid->samples || !grid->numstyles)
        return NULL;

    uint32_t nodenum = grid->rootnode;

    while (1) {
        if (nodenum & FLAG_OCCLUDED)
            return NULL;

        if (nodenum & FLAG_LEAF) {
            uint32_t leafnum = nodenum & ~FLAG_LEAF;
            if (leafnum >= grid->numleafs)
                return NULL;

            const lightgrid_leaf_t *leaf = &grid->leafs[leafnum];

            if (point[0] < leaf->mins[0] ||
                point[1] < leaf->mins[1] ||
                point[2] < leaf->mins[2])
                return NULL;

            uint32_t pos[3];
            VectorSubtract(point, leaf->mins, pos);

            uint32_t w = leaf->size[0];
            uint32_t h = leaf->size[1];
            uint32_t d = leaf->size[2];
            if (pos[0] >= w || pos[1] >= h || pos[2] >= d)
                return NULL;

            uint64_t index64 = (uint64_t)w * ((uint64_t)h * pos[2] + pos[1]) + pos[0];
            if (index64 >= leaf->numsamples)
                return NULL;

            uint64_t sample_ofs = (uint64_t)leaf->firstsample + index64 * (uint64_t)grid->numstyles;
            uint64_t total_slots = (uint64_t)grid->numsamples * (uint64_t)grid->numstyles;
            if (sample_ofs + grid->numstyles > total_slots)
                return NULL;

            return &grid->samples[sample_ofs];
        }

        if (!grid->nodes || nodenum >= grid->numnodes)
            return NULL;

        const lightgrid_node_t *node = &grid->nodes[nodenum];
        nodenum = node->children[
            (point[0] >= node->point[0]) << 2 |
            (point[1] >= node->point[1]) << 1 |
            (point[2] >= node->point[2]) << 0
        ];
    }
}

// ugh, requires parsing entire thing
static bool BSP_ParseLightgridHeader_(lightgrid_t *grid, sizebuf_t *s)
{
    int i;

    for (i = 0; i < 3; i++) {
        float step = SZ_ReadFloat(s);
        if (!isfinite(step) || step <= 0.0f)
            return false;
        grid->scale[i] = 1.0f / step;
    }
    for (i = 0; i < 3; i++)
        grid->size[i] = SZ_ReadLong(s);
    for (i = 0; i < 3; i++)
        grid->mins[i] = SZ_ReadFloat(s);

    grid->numstyles = SZ_ReadByte(s);
    if (grid->numstyles - 1 >= MAX_LIGHTMAPS)
        return false;

    grid->rootnode = SZ_ReadLong(s);
    grid->numnodes = SZ_ReadLong(s);
    if (grid->numnodes > SZ_Remaining(s) / 44)
        return false;

    s->readcount += grid->numnodes * 44;
    grid->numleafs = SZ_ReadLong(s);
    if (grid->numleafs - 1 >= SZ_Remaining(s) / 24)
        return false;

    for (i = 0; i < grid->numleafs; i++) {
        uint32_t x, y, z;
        uint64_t numsamples64;

        if (SZ_Remaining(s) < 24)
            return false;

        s->readcount += 12;
        x = SZ_ReadLong(s);
        y = SZ_ReadLong(s);
        z = SZ_ReadLong(s);

        if (x > 1024 || y > 1024 || z > 1024)
            return false;

        numsamples64 = (uint64_t)x * (uint64_t)y * (uint64_t)z;
        if (numsamples64 > (1ULL << 22) ||
            numsamples64 > (uint64_t)UINT32_MAX - (uint64_t)grid->numsamples)
            return false;

        uint32_t numsamples = (uint32_t)numsamples64;
        grid->numsamples += numsamples;
        if ((uint64_t)grid->numsamples * (uint64_t)grid->numstyles > (1ULL << 26))
            return false;

        while (numsamples--) {
            if (SZ_Remaining(s) < 1)
                return false;
            unsigned numstyles = SZ_ReadByte(s);
            if (numstyles == LIGHTGRID_STYLE_OCCLUDED)
                continue;
            if (numstyles > grid->numstyles)
                return false;
            if (!SZ_ReadData(s, sizeof(lightgrid_sample_t) * numstyles))
                return false;
        }
    }

    return true;
}

static size_t BSP_ParseLightgridHeader(bsp_t *bsp, const byte *in, size_t filelen)
{
    lightgrid_t *grid = &bsp->lightgrid;
    sizebuf_t s;

    SZ_InitRead(&s, in, filelen);

    if (!BSP_ParseLightgridHeader_(grid, &s)) {
        Com_WPrintf("Bad LIGHTGRID_OCTREE header\n");
        memset(grid, 0, sizeof(*grid));
        return 0;
    }

    return
        Q_ALIGN(sizeof(grid->nodes[0]) * grid->numnodes, BSP_ALIGN) +
        Q_ALIGN(sizeof(grid->leafs[0]) * grid->numleafs, BSP_ALIGN) +
        Q_ALIGN(sizeof(grid->samples[0]) * grid->numsamples * grid->numstyles, BSP_ALIGN);
}

#define BSP_LIGHTGRID_MAX_DEPTH 128

static bool BSP_ValidateLightgrid_r(const lightgrid_t *grid, uint32_t nodenum, int depth)
{
    if (depth > BSP_LIGHTGRID_MAX_DEPTH)
        return false;

    if (nodenum & FLAG_OCCLUDED)
        return true;

    if (nodenum & FLAG_LEAF)
        return (nodenum & ~FLAG_LEAF) < grid->numleafs;

    if (nodenum >= grid->numnodes)
        return false;

    lightgrid_node_t *node = &grid->nodes[nodenum];

    // until points are loaded use point[0] as visited marker
    if (node->point[0])
        return false;
    node->point[0] = true;

    for (int i = 0; i < 8; i++)
        if (!BSP_ValidateLightgrid_r(grid, node->children[i], depth + 1))
            return false;

    return true;
}

static void BSP_ParseLightgrid(bsp_t *bsp, const byte *in, size_t filelen)
{
    lightgrid_t *grid = &bsp->lightgrid;
    lightgrid_node_t *node;
    lightgrid_leaf_t *leaf;
    lightgrid_sample_t *sample;
    uint32_t remaining;
    sizebuf_t s;
    byte *data;
    size_t size;
    int i, j;

    if (!grid->numleafs)
        return;

    // ignore if map isn't lit
    if (!bsp->lightmap) {
        Com_WPrintf("Ignoring LIGHTGRID_OCTREE, map isn't lit\n");
        memset(grid, 0, sizeof(*grid));
        return;
    }

    SZ_InitRead(&s, in, filelen);

    grid->nodes = BSP_ALLOC(sizeof(grid->nodes[0]) * grid->numnodes);

    // load children first
    s.readcount = 45;
    for (i = 0, node = grid->nodes; i < grid->numnodes; i++, node++) {
        s.readcount += 12;
        for (j = 0; j < 8; j++)
            node->children[j] = SZ_ReadLong(&s);
    }

    // validate tree
    if (!BSP_ValidateLightgrid_r(grid, grid->rootnode, 0)) {
        Com_WPrintf("Bad LIGHTGRID_OCTREE structure\n");
        memset(grid, 0, sizeof(*grid));
        return;
    }

    // now load points
    s.readcount = 45;
    for (i = 0, node = grid->nodes; i < grid->numnodes; i++, node++) {
        for (j = 0; j < 3; j++)
            node->point[j] = SZ_ReadLong(&s);
        s.readcount += 32;
    }

    grid->leafs = BSP_ALLOC(sizeof(grid->leafs[0]) * grid->numleafs);

    // init samples to fully occluded
    size = sizeof(grid->samples[0]) * grid->numsamples * grid->numstyles;
    grid->samples = sample = memset(BSP_ALLOC(size), 255, size);

    remaining = grid->numsamples;
    s.readcount += 4;
    for (i = 0, leaf = grid->leafs; i < grid->numleafs; i++, leaf++) {
        for (j = 0; j < 3; j++)
            leaf->mins[j] = SZ_ReadLong(&s);
        for (j = 0; j < 3; j++)
            leaf->size[j] = SZ_ReadLong(&s);

        leaf->firstsample = sample - grid->samples;
        leaf->numsamples = leaf->size[0] * leaf->size[1] * leaf->size[2];

        Q_assert(leaf->numsamples <= remaining);
        remaining -= leaf->numsamples;

        for (j = 0; j < leaf->numsamples; j++, sample += grid->numstyles) {
            unsigned numstyles = SZ_ReadByte(&s);
            if (numstyles == LIGHTGRID_STYLE_OCCLUDED)
                continue;

            Q_assert(numstyles <= grid->numstyles);
            if (numstyles == 0) {
                sample[0].style = LIGHTGRID_STYLE_UNLIT;
                sample[0].rgb[0] = sample[0].rgb[1] = sample[0].rgb[2] = 0;
                continue;
            }
            data = SZ_ReadData(&s, sizeof(*sample) * numstyles);
            Q_assert(data);
            memcpy(sample, data, sizeof(*sample) * numstyles);
        }
    }
}

static bool BSP_ParseFaceNormalsHeader_(bsp_t *bsp, bsp_normals_t *normals, sizebuf_t *s)
{
    normals->num_normals = SZ_ReadLong(s);

    if (normals->num_normals == 0 ||
        normals->num_normals > SZ_Remaining(s) / sizeof(vec3_t))
        return false;

    return true;
}

static bool BSP_ParseFaceNormalsHeader(bsp_t *bsp, const byte *in, size_t filelen)
{
    bsp_normals_t *normals = &bsp->normals;
    sizebuf_t s;

    SZ_InitRead(&s, (void *)in, filelen);
    s.cursize = filelen;

    if (!BSP_ParseFaceNormalsHeader_(bsp, normals, &s)) {
        Com_WPrintf("Bad FACENORMALS header\n");
        memset(normals, 0, sizeof(*normals));
        return false;
    }

    return true;
}

static void BSP_ParseFaceNormals(bsp_t *bsp, const byte *in, size_t filelen)
{
    if (!BSP_ParseFaceNormalsHeader(bsp, in, filelen))
        return;

    bsp->normals.normals = Z_Malloc(sizeof(vec3_t) * bsp->normals.num_normals);

    size_t off = sizeof(uint32_t);

    memcpy(bsp->normals.normals, in + off, sizeof(vec3_t) * bsp->normals.num_normals);

    off += sizeof(vec3_t) * bsp->normals.num_normals;

    size_t num_indices = 0;

    for (int i = 0; i < bsp->numfaces; i++)
        num_indices += bsp->faces[i].numsurfedges;

    // bad normals
    if (off > filelen || num_indices > (filelen - off) / (sizeof(uint32_t) * 3)) {
        Z_Free(bsp->normals.normals);
        bsp->normals.normals = NULL;
        bsp->normals.num_normals = 0;
        return;
    }

    bsp->normals.normal_indices = Z_Malloc(sizeof(uint32_t) * num_indices);

    for (size_t i = 0; i < num_indices; i++) {
        uint32_t idx = RL32(in + off);
        if (idx >= bsp->normals.num_normals) {
            Com_WPrintf("Bad FACENORMALS index %u >= %u\n", idx, bsp->normals.num_normals);
            Z_Free(bsp->normals.normals);
            Z_Free(bsp->normals.normal_indices);
            bsp->normals.normals = NULL;
            bsp->normals.normal_indices = NULL;
            bsp->normals.num_normals = 0;
            return;
        }
        bsp->normals.normal_indices[i] = idx;
        off += sizeof(uint32_t) * 3;
    }
}

static void BSP_ParseDeluxemap(bsp_t *bsp, const byte *in, size_t filelen)
{
    if (!bsp || !bsp->lightmap || bsp->numlightmapbytes <= 0 || bsp->deluxemap)
        return;

    size_t expected = (size_t)bsp->numlightmapbytes;
    if (filelen < expected) {
        Com_WPrintf("Ignoring truncated DELUXEMAP lump (%zu < %zu)\n", filelen, expected);
        return;
    }

    bsp->deluxemap = Z_Malloc(expected);
    memcpy(bsp->deluxemap, in, expected);
    bsp->numdeluxemapbytes = bsp->numlightmapbytes;

    for (int i = 0; i < bsp->numfaces; i++) {
        mface_t *f = &bsp->faces[i];
        if (!f->lightmap) {
            f->deluxemap = NULL;
            continue;
        }
        ptrdiff_t ofs = f->lightmap - bsp->lightmap;
        if (ofs >= 0 && (size_t)ofs < expected)
            f->deluxemap = bsp->deluxemap + ofs;
        else
            f->deluxemap = NULL;
    }
}

static const xlump_info_t bspx_lumps[] = {
    { "DECOUPLED_LM", BSP_ParseDecoupledLM },
    { "LIGHTGRID_OCTREE", BSP_ParseLightgrid, BSP_ParseLightgridHeader },
    { "FACENORMALS", BSP_ParseFaceNormals },
    { "DELUXEMAP", BSP_ParseDeluxemap },
    { "LIGHTINGDIR", BSP_ParseDeluxemap }
};

// returns amount of extra space to allocate
static size_t BSP_ParseExtensionHeader(bsp_t *bsp, lump_t *out, const byte *buf, uint32_t pos, uint32_t filelen)
{
    pos = Q_ALIGN(pos, 4);
    if (pos > filelen - 8)
        return 0;
    if (RL32(buf + pos) != BSPXHEADER)
        return 0;
    pos += 8;

    uint32_t numlumps = RL32(buf + pos - 4);
    if (numlumps > (filelen - pos) / sizeof(xlump_t)) {
        Com_WPrintf("Bad BSPX header\n");
        return 0;
    }

    size_t extrasize = 0;
    const xlump_t *l = (const xlump_t *)(buf + pos);
    for (int i = 0; i < numlumps; i++, l++) {
        for (int j = 0; j < q_countof(bspx_lumps); j++) {
            const xlump_info_t *e = &bspx_lumps[j];
            uint32_t ofs, len;

            if (strncmp(l->name, e->name, sizeof(l->name)))
                continue;

            ofs = LittleLong(l->fileofs);
            len = LittleLong(l->filelen);
            if (len == 0) {
                Com_WPrintf("Ignoring empty %s lump\n", e->name);
                break;
            }

            if ((uint64_t)ofs + len > filelen) {
                Com_WPrintf("Ignoring out of bounds %s lump\n", e->name);
                break;
            }

            if (out[j].filelen) {
                Com_WPrintf("Ignoring duplicate %s lump\n", e->name);
                break;
            }

            Com_DDPrintf("Found %s lump\n", e->name);

            if (e->parse_header)
                extrasize += e->parse_header(bsp, buf + ofs, len);

            out[j].fileofs = ofs;
            out[j].filelen = len;
            break;
        }
    }

    bsp->has_bspx = true;

    return extrasize;
}

#endif

// remaster needs ORed contents from all brushes for solid leafs
static void BSP_MergeLeafContents(bsp_t *bsp)
{
    mleaf_t *leaf;
    int i, j;

    for (i = 1, leaf = bsp->leafs + i; i < bsp->numleafs; i++, leaf++)
        for (j = 0; j < leaf->numleafbrushes; j++)
            leaf->contents[1] |= leaf->firstleafbrush[j]->contents;
}

typedef struct {
    const bsp_t *bsp;
    byte        *pvs_matrix;
    byte        *pvs2_matrix;
    size_t       rowsize;
    uint32_t     numclusters;
} bsp_pvs2_job_t;

static inline unsigned bsp_ctz32(uint32_t v)
{
#if defined(__GNUC__) || defined(__clang__)
    return (unsigned)__builtin_ctz(v);
#elif defined(_MSC_VER)
    unsigned long idx = 0;
    _BitScanForward(&idx, v);
    return (unsigned)idx;
#else
    unsigned idx = 0;
    while ((v & 1u) == 0u) {
        v >>= 1;
        idx++;
    }
    return idx;
#endif
}

static void bsp_build_pvs_range(void *user, uint32_t begin, uint32_t end, job_exec_ctx_t *ctx)
{
    bsp_pvs2_job_t *job = (bsp_pvs2_job_t *)user;
    const size_t rowsize = job->rowsize;
    visrow_t row;
    (void)ctx;

    for (uint32_t cluster = begin; cluster < end; cluster++) {
        BSP_ClusterVis(job->bsp, &row, (int)cluster, DVIS_PVS);
        memcpy(job->pvs_matrix + rowsize * cluster, row.b, rowsize);
    }
}

static void bsp_build_pvs2_row(const byte *pvs_matrix, byte *dst, size_t rowsize,
                               uint32_t numclusters, uint32_t cluster)
{
    const byte *src = pvs_matrix + rowsize * cluster;
    memcpy(dst, src, rowsize);

    for (size_t byte_idx = 0; byte_idx < rowsize; byte_idx++) {
        uint32_t bits = src[byte_idx];
        while (bits) {
            unsigned bit = bsp_ctz32(bits);
            bits &= bits - 1u;
            uint32_t other = (uint32_t)(byte_idx * 8u + bit);
            if (other >= numclusters || other == cluster)
                continue;
            const byte *other_row = pvs_matrix + rowsize * other;
            size_t j = 0;
            for (; j + sizeof(uint64_t) <= rowsize; j += sizeof(uint64_t)) {
                uint64_t a, b;
                memcpy(&a, dst + j, sizeof(a));
                memcpy(&b, other_row + j, sizeof(b));
                a |= b;
                memcpy(dst + j, &a, sizeof(a));
            }
            for (; j < rowsize; j++)
                dst[j] |= other_row[j];
        }
    }
}

/*
==================
BSP_Load

Loads in the map and all submodels
==================
*/
int BSP_Load(const char *name, bsp_t **bsp_p)
{
    bsp_t           *bsp;
    byte            *buf;
    dheader_t       *header;
    const lump_info_t *info;
    uint32_t        filelen, ofs, len, count, maxpos;
    int             i, ret;
    uint32_t        lump_ofs[q_countof(bsp_lumps)];
    uint32_t        lump_count[q_countof(bsp_lumps)];
    size_t          memsize;
    bool            extended = false;
    bool            sin_rbsp = false;
    bool            is_dk_bsp = false;
    bool            is_sof_bsp = false;
    int             fmt_idx = 0;
    uint32_t        dk_col_ofs = 0, dk_col_len = 0;

    Q_assert(name);
    Q_assert(bsp_p);

    *bsp_p = NULL;

    if (!*name)
        return Q_ERR(ENOENT);

    if ((bsp = BSP_Find(name)) != NULL) {
#if USE_REF
        R_LoadPerf_RecordBspCacheHit();
#endif
        Com_PageInMemory(bsp->hunk.base, bsp->hunk.cursize);
        bsp->refcount++;
        *bsp_p = bsp;
        return Q_ERR_SUCCESS;
    }

#if USE_REF
    uint64_t bsp_t0 = R_LoadPerf_BeginStage();
#endif
    //
    // load the file
    //
    filelen = FS_LoadFile(name, (void **)&buf);
    if (!buf) {
        return filelen;
    }

    if (filelen < sizeof(dheader_t)) {
        if (BSP_IsQ1Header(buf, filelen)) {
            ret = BSP_LoadQ1(name, buf, filelen, &bsp);
            FS_FreeFile(buf);
            if (ret == Q_ERR_SUCCESS && bsp) {
                List_Append(&bsp_cache, &bsp->entry);
                *bsp_p = bsp;
            }
#if USE_REF
            R_LoadPerf_EndStage(LOAD_STAGE_BSP_LOAD, bsp_t0);
#endif
            return ret;
        }
        ret = Q_ERR_FILE_TOO_SMALL;
        goto fail2;
    }

    if (BSP_IsQ1Header(buf, filelen)) {
        ret = BSP_LoadQ1(name, buf, filelen, &bsp);
        FS_FreeFile(buf);
        if (ret == Q_ERR_SUCCESS && bsp) {
            List_Append(&bsp_cache, &bsp->entry);
            *bsp_p = bsp;
        }
#if USE_REF
        R_LoadPerf_EndStage(LOAD_STAGE_BSP_LOAD, bsp_t0);
#endif
        return ret;
    }

    // byte swap and validate the header
    header = (dheader_t *)buf;
    switch (LittleLong(header->ident)) {
    case IDBSPHEADER: {
        uint32_t bsp_ver = LittleLong(header->version);
        if (bsp_ver == BSPVERSION_DAIKATANA) {
            if (filelen < 8u + DK_HEADER_LUMPS * sizeof(lump_t)) {
                ret = Q_ERR_FILE_TOO_SMALL;
                goto fail2;
            }
            is_dk_bsp = true;
            fmt_idx = 0;
        } else if (bsp_ver == SOF_BSP_VERSION) {
            if (filelen < 8u + SOF_BSP_HEADER_LUMPS * sizeof(lump_t)) {
                ret = Q_ERR_FILE_TOO_SMALL;
                goto fail2;
            }
            is_sof_bsp = true;
            fmt_idx = 3;
        } else if (bsp_ver == BSPVERSION) {
            fmt_idx = 0;
        } else {
            ret = Q_ERR_UNKNOWN_FORMAT;
            goto fail2;
        }
        break;
    }
    case IDBSPHEADER_EXT:
        if (LittleLong(header->version) != BSPVERSION) {
            ret = Q_ERR_UNKNOWN_FORMAT;
            goto fail2;
        }
        extended = true;
        fmt_idx = 1;
        break;
    case SIN_RBSP_IDENT:
        if (LittleLong(header->version) != SIN_RBSP_VERSION ||
            filelen < 8 + SIN_BSP_HEADER_LUMPS * sizeof(lump_t)) {
            ret = Q_ERR_UNKNOWN_FORMAT;
            goto fail2;
        }
        sin_rbsp = true;
        fmt_idx = 2;
        break;
    default:
        ret = Q_ERR_UNKNOWN_FORMAT;
        goto fail2;
    }

    // byte swap and validate all lumps
    memsize = 0;
    maxpos = 0;
    for (i = 0, info = bsp_lumps; i < q_countof(bsp_lumps); i++, info++) {
        uint32_t disksize = info->disksize[fmt_idx];
        if (is_dk_bsp && info->lump == 8) {
            disksize = DK_DLEAF_DISKSIZE;
        }
        ofs = LittleLong(header->lumps[info->lump].fileofs);
        len = LittleLong(header->lumps[info->lump].filelen);
        if ((uint64_t)ofs + len > filelen) {
            if (!info->lump && ofs < filelen) {
                // EntString workaround for eg ztnmap1
                Com_WPrintf("%s lump out of bounds, fixing\n", info->name);
                len = filelen - ofs;
            } else {
                Com_SetLastError(va("%s lump out of bounds", info->name));
                ret = Q_ERR_INVALID_FORMAT;
                goto fail2;
            }
        }
        if (len % disksize) {
            Com_SetLastError(va("%s lump has odd size", info->name));
            ret = Q_ERR_INVALID_FORMAT;
            goto fail2;
        }
        count = len / disksize;
        uint64_t alloc_count = (uint64_t)count + (!info->lump ? 1ULL : 0ULL);
        uint64_t lump_bytes = alloc_count * (uint64_t)info->memsize;
        uint64_t max_hunk = (uint64_t)min((size_t)INT_MAX, SIZE_MAX - (size_t)BSP_ALIGN);
        if (info->memsize == 0 || alloc_count > max_hunk / (uint64_t)info->memsize) {
            Com_SetLastError(va("%s lump count overflow", info->name));
            ret = Q_ERR_INVALID_FORMAT;
            goto fail2;
        }
        uint64_t aligned_bytes = Q_ALIGN(lump_bytes, (uint64_t)BSP_ALIGN);
        if (aligned_bytes > max_hunk - (uint64_t)memsize) {
            Com_SetLastError(va("%s lump exceeds BSP memory limit", info->name));
            ret = Q_ERR_INVALID_FORMAT;
            goto fail2;
        }
        memsize += (size_t)aligned_bytes;

        if (sin_rbsp && info->lump == 5) {
            uint64_t sin_tex_bytes = alloc_count * (uint64_t)sizeof(sin_bsp_texinfo_t);
            uint64_t sin_aligned = Q_ALIGN(sin_tex_bytes, (uint64_t)BSP_ALIGN);
            if (alloc_count > max_hunk / (uint64_t)sizeof(sin_bsp_texinfo_t) ||
                sin_aligned > max_hunk - (uint64_t)memsize) {
                Com_SetLastError("SiN texinfo lump exceeds BSP memory limit");
                ret = Q_ERR_INVALID_FORMAT;
                goto fail2;
            }
            memsize += (size_t)sin_aligned;
        }

        lump_ofs[i] = ofs;
        lump_count[i] = count;
        maxpos = max(maxpos, ofs + len);
    }

    // Account for POP (16), SiN LIGHTINFO (19), and SoF extra lumps when locating trailing BSPX header
    {
        int extra_lumps = sin_rbsp ? SIN_BSP_HEADER_LUMPS
                        : (is_sof_bsp ? SOF_BSP_HEADER_LUMPS : HEADER_LUMPS);
        const byte *lump_table = buf + 8;
        for (int li = 0; li < extra_lumps; li++) {
            uint32_t lofs = RL32(lump_table + (size_t)li * 8);
            uint32_t llen = RL32(lump_table + (size_t)li * 8 + 4);
            if ((uint64_t)lofs + llen <= filelen)
                maxpos = max(maxpos, lofs + llen);
        }
    }

    if (is_dk_bsp) {
        const lump_t *dk_lumps = (const lump_t *)(buf + 8);
        dk_col_ofs = LittleLong(dk_lumps[DK_LUMP_EXTENDED_SURFINFO].fileofs);
        dk_col_len = LittleLong(dk_lumps[DK_LUMP_EXTENDED_SURFINFO].filelen);
        if (dk_col_len > 0) {
            if ((uint64_t)dk_col_ofs + dk_col_len > filelen || (dk_col_len % (3u * sizeof(float))) != 0) {
                Com_SetLastError("Daikatana extended surfinfo lump out of bounds");
                ret = Q_ERR_INVALID_FORMAT;
                goto fail2;
            }
            maxpos = max(maxpos, dk_col_ofs + dk_col_len);
        }
        uint32_t pf_ofs = LittleLong(dk_lumps[DK_LUMP_PLANE_FACES].fileofs);
        uint32_t pf_len = LittleLong(dk_lumps[DK_LUMP_PLANE_FACES].filelen);
        if (pf_len > 0) {
            if ((uint64_t)pf_ofs + pf_len > filelen || (pf_len % sizeof(int32_t)) != 0) {
                Com_SetLastError("Daikatana plane faces lump out of bounds");
                ret = Q_ERR_INVALID_FORMAT;
                goto fail2;
            }
            maxpos = max(maxpos, pf_ofs + pf_len);
        }
        // Reserve hunk space for raw Daikatana texinfo flags + RGB colors
        for (i = 0; i < q_countof(bsp_lumps); i++) {
            if (bsp_lumps[i].lump == 5) {
                memsize += Q_ALIGN((size_t)lump_count[i] * sizeof(uint32_t), BSP_ALIGN);
                memsize += Q_ALIGN((size_t)lump_count[i] * sizeof(vec3_t), BSP_ALIGN);
                break;
            }
        }
    }

    // load into hunk
    len = strlen(name);
    bsp = Z_Mallocz(sizeof(*bsp) + len + 1);
    memcpy(bsp->name, name, len + 1);
    bsp->refcount = 1;
    bsp->extended = extended;
    bsp->is_sin_rbsp = sin_rbsp;
    bsp->is_dk_bsp = is_dk_bsp;
    bsp->is_sof_bsp = is_sof_bsp;
    bsp->is_anox_bsp = !sin_rbsp && !is_dk_bsp && !is_sof_bsp && Com_GameIsAnachronox();

#if USE_REF
    lump_t ext[q_countof(bspx_lumps)] = { 0 };
    if (!is_sof_bsp)
        memsize += BSP_ParseExtensionHeader(bsp, ext, buf, maxpos, filelen);
#endif

    Hunk_Begin(&bsp->hunk, memsize);

    // calculate the checksum
    bsp->checksum = Com_BlockChecksum(buf, filelen);

    // load all lumps
    for (i = 0; i < q_countof(bsp_lumps); i++) {
        if (is_dk_bsp && bsp_lumps[i].lump == 8) {
            ret = BSP_LoadLeafsDK(bsp, buf + lump_ofs[i], lump_count[i]);
        } else {
            ret = bsp_lumps[i].load[fmt_idx](bsp, buf + lump_ofs[i], lump_count[i]);
        }
        if (ret) {
            goto fail1;
        }
    }

    if (is_dk_bsp) {
        if (bsp->numtexinfo > 0) {
            bsp->dk_surf_flags = BSP_ALLOC((size_t)bsp->numtexinfo * sizeof(uint32_t));
            bsp->dk_surf_colors = BSP_ALLOC((size_t)bsp->numtexinfo * sizeof(vec3_t));
            size_t col_count = dk_col_len / (3u * sizeof(float));
            for (int t = 0; t < bsp->numtexinfo; t++) {
                uint32_t raw_flags = (uint32_t)bsp->texinfo[t].c.flags;
                bsp->dk_surf_flags[t] = raw_flags;
                bsp->texinfo[t].c.flags = (int)DK_MapSurfFlags(raw_flags);
                bsp->texinfo[t].c.surface_v3.flags = bsp->texinfo[t].c.flags;
#if USE_REF
                bsp->texinfo[t].draw_flags = bsp->texinfo[t].c.flags;
#endif
                if ((size_t)t < col_count) {
                    const byte *cp = buf + dk_col_ofs + (size_t)t * 12u;
                    bsp->dk_surf_colors[t][0] = LongToFloat(RL32(cp + 0));
                    bsp->dk_surf_colors[t][1] = LongToFloat(RL32(cp + 4));
                    bsp->dk_surf_colors[t][2] = LongToFloat(RL32(cp + 8));
                } else {
                    VectorSet(bsp->dk_surf_colors[t], 1.0f, 1.0f, 1.0f);
                }
            }
        }
        for (int b = 0; b < bsp->numbrushes; b++) {
            bsp->brushes[b].contents = (int)DK_MapContentsFlags((uint32_t)bsp->brushes[b].contents);
        }
    }

    ret = BSP_ValidateAreaPortals(bsp);
    if (ret) {
        goto fail1;
    }

    ret = BSP_ValidateTree(bsp);
    if (ret) {
        goto fail1;
    }

#if USE_REF
    // load extension lumps
    for (i = 0; i < q_countof(bspx_lumps); i++) {
        if (ext[i].filelen) {
            bspx_lumps[i].load(bsp, buf + ext[i].fileofs, ext[i].filelen);
        }
    }
#endif

    BSP_MergeLeafContents(bsp);

    Hunk_End(&bsp->hunk);

#if USE_REF
    // Optional SlopStudio slopmap2 external relight (.relight / RLIT v1.0)
    // Loaded strictly after bsp->checksum so multiplayer/demo checksums never change.
    // Dedicated servers do not render lightmaps, so skip relight loading when headless/dedicated.
    if ((!dedicated || !dedicated->integer) &&
        !sin_rbsp && !is_dk_bsp && !is_sof_bsp && !bsp->is_anox_bsp) {
        RLIT_TryLoadForBsp(bsp, name, buf, filelen, false);
    }
#endif

    if (bsp->vis && bsp->visrowsize > 0 && bsp->vis->numclusters > 0 &&
        bsp->vis->numclusters <= MAX_MAP_CLUSTERS) {
        size_t rowsize = (size_t)bsp->visrowsize;
        size_t numclusters = (size_t)bsp->vis->numclusters;
        // Mirror Q1 BSP bounded-memory discipline: cap eager dense PVS at 16 MiB
        // so giant QBSP maps never blow 32-bit VA space. 2-hop PVS2 rows are
        // materialized lazily on first BSP_GetPvs2() query per cluster.
        const size_t max_dense_bytes = 16u * 1024u * 1024u;
        if (rowsize <= SIZE_MAX / numclusters && rowsize * numclusters <= max_dense_bytes) {
            size_t matrix_size = rowsize * numclusters;
            byte *pvs_matrix = Z_Malloc(matrix_size);

            if (bsp->vis->numclusters >= 256u && Jobs_IsThreaded()) {
                bsp_pvs2_job_t pvs_job = {
                    .bsp = bsp,
                    .pvs_matrix = pvs_matrix,
                    .pvs2_matrix = NULL,
                    .rowsize = rowsize,
                    .numclusters = bsp->vis->numclusters,
                };
                Jobs_ParallelFor("bsp_pvs", bsp->vis->numclusters, 32u,
                                 JOB_PRIORITY_HIGH, bsp_build_pvs_range,
                                 &pvs_job, NULL);
            } else {
                visrow_t row;
                for (uint32_t cluster = 0; cluster < bsp->vis->numclusters; cluster++) {
                    BSP_ClusterVis(bsp, &row, (int)cluster, DVIS_PVS);
                    memcpy(pvs_matrix + rowsize * cluster, row.b, rowsize);
                }
            }
            bsp->pvs_matrix = pvs_matrix;
        }
    }

    List_Append(&bsp_cache, &bsp->entry);

    FS_FreeFile(buf);

    *bsp_p = bsp;
#if USE_REF
    R_LoadPerf_EndStage(LOAD_STAGE_BSP_LOAD, bsp_t0);
#endif
    return Q_ERR_SUCCESS;

fail1:
    Hunk_Free(&bsp->hunk);
    Z_Free(bsp);
fail2:
    FS_FreeFile(buf);
    return ret;
}

const char *BSP_ErrorString(int err)
{
    switch (err) {
    case Q_ERR_INVALID_FORMAT:
    case Q_ERR_INFINITE_LOOP:
        return Com_GetLastError();
    default:
        return Q_ErrorString(err);
    }
}

/*
===============================================================================

HELPER FUNCTIONS

===============================================================================
*/

#if USE_REF

static lightpoint_t *light_point;
static int          light_mask;

static bool BSP_RecursiveLightPoint(const mnode_t *node, float p1f, float p2f, const vec3_t p1, const vec3_t p2)
{
    vec_t d1, d2, frac, midf, s, t;
    vec3_t mid;
    int i, side;
    mface_t *surf;

    while (node->plane) {
        // calculate distancies
        d1 = PlaneDiffFast(p1, node->plane);
        d2 = PlaneDiffFast(p2, node->plane);
        side = (d1 < 0);

        if ((d2 < 0) == side) {
            // both points are one the same side
            node = node->children[side];
            continue;
        }

        // find crossing point
        frac = d1 / (d1 - d2);
        midf = p1f + (p2f - p1f) * frac;
        LerpVector(p1, p2, frac, mid);

        // check near side
        if (BSP_RecursiveLightPoint(node->children[side], p1f, midf, p1, mid))
            return true;

        for (i = 0, surf = node->firstface; i < node->numfaces; i++, surf++) {
            if (!surf->lightmap)
                continue;
            if (surf->drawflags & light_mask)
                continue;

            s = DotProduct(surf->lm_axis[0], mid) + surf->lm_offset[0];
            t = DotProduct(surf->lm_axis[1], mid) + surf->lm_offset[1];
            if (s < 0 || s > surf->lm_width - 1)
                continue;
            if (t < 0 || t > surf->lm_height - 1)
                continue;

            light_point->surf = surf;
            light_point->plane = *surf->plane;
            light_point->s = s;
            light_point->t = t;
            light_point->fraction = midf;
            return true;
        }

        // check far side
        return BSP_RecursiveLightPoint(node->children[side ^ 1], midf, p2f, mid, p2);
    }

    return false;
}

void BSP_LightPoint(lightpoint_t *point, const vec3_t start, const vec3_t end, const mnode_t *headnode, int nolm_mask)
{
    light_point = point;
    light_point->surf = NULL;
    light_point->fraction = 1;
    light_mask = nolm_mask;

    BSP_RecursiveLightPoint(headnode, 0, 1, start, end);

    LerpVector(start, end, light_point->fraction, light_point->pos);
}

void BSP_TransformedLightPoint(lightpoint_t *point, const vec3_t start, const vec3_t end,
                               const mnode_t *headnode, int nolm_mask, const vec3_t origin, const vec3_t angles)
{
    vec3_t start_l, end_l;
    vec3_t axis[3];

    light_point = point;
    light_point->surf = NULL;
    light_point->fraction = 1;
    light_mask = nolm_mask;

    // subtract origin offset
    VectorSubtract(start, origin, start_l);
    VectorSubtract(end, origin, end_l);

    // rotate start and end into the models frame of reference
    if (angles) {
        AnglesToAxis(angles, axis);
        RotatePoint(start_l, axis);
        RotatePoint(end_l, axis);
    }

    // sweep the line through the model
    if (!BSP_RecursiveLightPoint(headnode, 0, 1, start_l, end_l))
        return;

    // rotate plane normal into the worlds frame of reference
    if (angles) {
        TransposeAxis(axis);
        RotatePoint(point->plane.normal, axis);
    }

    // offset plane distance
    point->plane.dist += DotProduct(point->plane.normal, origin);

    LerpVector(start, end, light_point->fraction, light_point->pos);
}

#endif

byte *BSP_GetPvs(bsp_t *bsp, int cluster)
{
    if (!bsp || !bsp->vis || !bsp->pvs_matrix)
        return NULL;

    if (cluster < 0 || cluster >= (int)bsp->vis->numclusters)
        return NULL;

    return bsp->pvs_matrix + (size_t)bsp->visrowsize * (size_t)cluster;
}

byte *BSP_GetPvs2(bsp_t *bsp, int cluster)
{
    if (!bsp || !bsp->vis || !bsp->pvs_matrix || bsp->visrowsize <= 0)
        return NULL;

    uint32_t numclusters = bsp->vis->numclusters;
    if (cluster < 0 || (uint32_t)cluster >= numclusters || numclusters > 4096u)
        return NULL;

    size_t rowsize = (size_t)bsp->visrowsize;
    if (rowsize > SIZE_MAX / (size_t)numclusters)
        return NULL;

    size_t matrix_size = rowsize * (size_t)numclusters;
    if (matrix_size > 16u * 1024u * 1024u)
        return NULL;

    if (!bsp->pvs2_matrix) {
        /* Pack the per-cluster built bitset right after the row table so a
         * single Z_Free(bsp->pvs2_matrix) frees both without altering bsp_t. */
        size_t built_bytes = ((size_t)numclusters + 7u) >> 3;
        bsp->pvs2_matrix = Z_Mallocz(matrix_size + built_bytes);
    }

    byte *built = bsp->pvs2_matrix + matrix_size;
    byte *row = bsp->pvs2_matrix + rowsize * (size_t)cluster;
    uint32_t c = (uint32_t)cluster;
    if (!(built[c >> 3] & (byte)(1u << (c & 7u)))) {
        bsp_build_pvs2_row(bsp->pvs_matrix, row, rowsize, numclusters, c);
        built[c >> 3] |= (byte)(1u << (c & 7u));
    }

    return row;
}

void BSP_ClusterVis(const bsp_t *bsp, visrow_t *mask, int cluster, int vis)
{
    const byte  *in, *in_end;
    byte        *out, *out_end;
    int         c;

    Q_assert(vis == DVIS_PVS || vis == DVIS_PHS || vis == DVIS_PVS2);

    if (!bsp || !bsp->vis) {
        memset(mask, 0xff, sizeof(*mask));
        return;
    }
    if (cluster == -1) {
        memset(mask, 0, bsp->visrowsize);
        return;
    }
    if (cluster < 0 || cluster >= bsp->vis->numclusters) {
        Com_Error(ERR_DROP, "%s: bad cluster", __func__);
    }

    if (vis == DVIS_PVS2) {
        const byte *row = BSP_GetPvs2((bsp_t *)bsp, cluster);
        if (row) {
            memcpy(mask->b, row, bsp->visrowsize);
            return;
        }
        vis = DVIS_PVS;
    }

    if (vis == DVIS_PVS) {
        const byte *row = BSP_GetPvs((bsp_t *)bsp, cluster);
        if (row) {
            memcpy(mask->b, row, bsp->visrowsize);
            return;
        }
    }

    // decompress vis
    in_end = (const byte *)bsp->vis + bsp->numvisibility;
    in = (const byte *)bsp->vis + bsp->vis->bitofs[cluster][vis];
    out_end = mask->b + bsp->visrowsize;
    out = mask->b;
    do {
        if (in >= in_end) {
            goto overrun;
        }
        if (*in) {
            *out++ = *in++;
            continue;
        }

        if (in + 1 >= in_end) {
            goto overrun;
        }
        c = in[1];
        in += 2;
        if (c > out_end - out) {
overrun:
            c = out_end - out;
        }
        if (c > 0) {
            memset(out, 0, (size_t)c);
            out += c;
        }
    } while (out < out_end);

    // apply our ugly PVS patches
    if (map_visibility_patch->integer) {
        if (bsp->checksum == 0x1e5b50c5) {
            // q2dm3, pent bridge
            if (cluster == 345 || cluster == 384) {
                Q_SetBit(mask, 466);
                Q_SetBit(mask, 484);
                Q_SetBit(mask, 692);
            }
        } else if (bsp->checksum == 0x04cfa792) {
            // q2dm1, above lower RL
            if (cluster == 395) {
                Q_SetBit(mask, 176);
                Q_SetBit(mask, 183);
            }
        } else if (bsp->checksum == 0x2c3ab9b0) {
            // q2dm8, CG/RG area
            if (cluster == 629 || cluster == 631 ||
                cluster == 633 || cluster == 639) {
                Q_SetBit(mask, 908);
                Q_SetBit(mask, 909);
                Q_SetBit(mask, 910);
                Q_SetBit(mask, 915);
                Q_SetBit(mask, 923);
                Q_SetBit(mask, 924);
                Q_SetBit(mask, 927);
                Q_SetBit(mask, 930);
                Q_SetBit(mask, 938);
                Q_SetBit(mask, 939);
                Q_SetBit(mask, 947);
            }
        } else if (bsp->checksum == 0x1ebe8001) {
            // mgu6m2, waterfall
            Q_SetBit(mask, 213);
            Q_SetBit(mask, 214);
            Q_SetBit(mask, 217);
        }
    }
}

static bool bsp_vis_patch_matches(const bsp_t *bsp, int cluster, int target)
{
    if (!map_visibility_patch || !map_visibility_patch->integer)
        return false;

    if (bsp->checksum == 0x1e5b50c5) {
        if (cluster == 345 || cluster == 384)
            return target == 466 || target == 484 || target == 692;
    } else if (bsp->checksum == 0x04cfa792) {
        if (cluster == 395)
            return target == 176 || target == 183;
    } else if (bsp->checksum == 0x2c3ab9b0) {
        if (cluster == 629 || cluster == 631 ||
            cluster == 633 || cluster == 639) {
            return target == 908 || target == 909 || target == 910 ||
                   target == 915 || target == 923 || target == 924 ||
                   target == 927 || target == 930 || target == 938 ||
                   target == 939 || target == 947;
        }
    } else if (bsp->checksum == 0x1ebe8001) {
        return target == 213 || target == 214 || target == 217;
    }
    return false;
}

bool BSP_ClusterInVis(const bsp_t *bsp, int c1, int c2, int vis)
{
    Q_assert(vis == DVIS_PVS || vis == DVIS_PHS || vis == DVIS_PVS2);

    if (!bsp || !bsp->vis)
        return true;
    if (c1 < 0 || c2 < 0 ||
        c1 >= (int)bsp->vis->numclusters || c2 >= (int)bsp->vis->numclusters)
        return false;

    if (vis == DVIS_PVS2) {
        const byte *row = BSP_GetPvs2((bsp_t *)bsp, c1);
        if (row)
            return (row[c2 >> 3] & (1 << (c2 & 7))) != 0;
        vis = DVIS_PVS;
    }

    if (vis == DVIS_PVS) {
        const byte *row = BSP_GetPvs((bsp_t *)bsp, c1);
        if (row)
            return (row[c2 >> 3] & (1 << (c2 & 7))) != 0;
    }

    if (bsp_vis_patch_matches(bsp, c1, c2))
        return true;

    // Early-exit RLE decode: stop as soon as we reach the byte holding bit c2.
    const byte *in_end = (const byte *)bsp->vis + bsp->numvisibility;
    const byte *in = (const byte *)bsp->vis + bsp->vis->bitofs[c1][vis];
    int target_byte = c2 >> 3;
    int out_byte = 0;

    while (in < in_end) {
        byte v = *in++;
        if (v) {
            if (out_byte == target_byte)
                return (v & (1 << (c2 & 7))) != 0;
            out_byte++;
        } else {
            if (in >= in_end)
                return false;
            int run = *in++;
            out_byte += run;
            if (out_byte > target_byte)
                return false;
        }
    }
    return false;
}

const mleaf_t *BSP_PointLeaf(const mnode_t *node, const vec3_t p)
{
    float d;

    while (node->plane) {
        d = PlaneDiffFast(p, node->plane);
        node = node->children[d < 0];
    }

    return (const mleaf_t *)node;
}

/*
==================
BSP_InlineModel
==================
*/
const mmodel_t *BSP_InlineModel(const bsp_t *bsp, const char *name)
{
    int     num;

    Q_assert(bsp);
    Q_assert(name);
    Q_assert(name[0] == '*');

    num = Q_atoi(name + 1);
    if (num < 1 || num >= bsp->nummodels) {
        Com_Error(ERR_DROP, "%s: bad number: %d", __func__, num);
    }

    return &bsp->models[num];
}

static void BSP_SyncRelightConfig(cvar_t *self)
{
    (void)self;
    rlit_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.enabled            = !r_relight || r_relight->integer != 0;
    cfg.verify_mode        = (r_relight_verify && Q_stricmp(r_relight_verify->string, "geom") == 0)
                           ? RLIT_VERIFY_GEOM : RLIT_VERIFY_STRICT;
    Q_strlcpy(cfg.variant, (r_relight_variant && r_relight_variant->string) ? r_relight_variant->string : "", sizeof(cfg.variant));
    cfg.use_indirect       = r_relight_indirect && r_relight_indirect->integer != 0;
    cfg.use_color_pipeline = !r_relight_color_pipeline || r_relight_color_pipeline->integer != 0;
    cfg.use_atmosphere     = !r_relight_atmosphere || r_relight_atmosphere->integer != 0;
    cfg.use_deluxemap      = !r_relight_deluxemap || r_relight_deluxemap->integer != 0;
    RLIT_SetConfig(&cfg);
}

static void BSP_RelightInfo_f(void)
{
    if (LIST_EMPTY(&bsp_cache)) {
        Com_Printf("No BSP loaded\n");
        return;
    }
    bsp_t *bsp;
    LIST_FOR_EACH(bsp_t, bsp, &bsp_cache, entry) {
        Com_Printf("Map      : %s\n", bsp->name);
        RLIT_PrintSummary(bsp);
    }
}

static void BSP_RelightCheck_f(void)
{
    if (Cmd_Argc() < 2) {
        Com_Printf("Usage: relightcheck <map.bsp> [map.relight] [strict|geom]\n");
        return;
    }

    const char *bsp_arg = Cmd_Argv(1);
    const char *rl_arg  = NULL;
    rlit_verify_mode_t mode = RLIT_GetConfig()->verify_mode;

    if (Cmd_Argc() >= 3) {
        const char *a2 = Cmd_Argv(2);
        if (Q_stricmp(a2, "strict") == 0) {
            mode = RLIT_VERIFY_STRICT;
        } else if (Q_stricmp(a2, "geom") == 0) {
            mode = RLIT_VERIFY_GEOM;
        } else {
            rl_arg = a2;
        }
    }
    if (Cmd_Argc() >= 4) {
        const char *a3 = Cmd_Argv(3);
        if (Q_stricmp(a3, "geom") == 0) {
            mode = RLIT_VERIFY_GEOM;
        } else {
            mode = RLIT_VERIFY_STRICT;
        }
    }

    char report[512];
    bool ok = RLIT_CheckFiles(bsp_arg, rl_arg, mode, Com_GameIsHexen2Family(), report, sizeof(report));
    if (ok) {
        Com_Printf("%s\n", report);
    } else {
        Com_WPrintf("%s\n", report);
    }
}

void BSP_Init(void)
{
    map_visibility_patch     = Cvar_Get("map_visibility_patch", "1", 0);
    r_relight                = Cvar_Get("r_relight", "1", CVAR_ARCHIVE);
    r_relight_verify         = Cvar_Get("r_relight_verify", "strict", CVAR_ARCHIVE);
    r_relight_variant        = Cvar_Get("r_relight_variant", "", CVAR_ARCHIVE);
    r_relight_indirect       = Cvar_Get("r_relight_indirect", "0", CVAR_ARCHIVE);
    r_relight_color_pipeline = Cvar_Get("r_relight_color_pipeline", "1", CVAR_ARCHIVE);
    r_relight_atmosphere     = Cvar_Get("r_relight_atmosphere", "1", CVAR_ARCHIVE);
    r_relight_deluxemap      = Cvar_Get("r_relight_deluxemap", "1", CVAR_ARCHIVE);

    r_relight->changed                = BSP_SyncRelightConfig;
    r_relight_verify->changed         = BSP_SyncRelightConfig;
    r_relight_variant->changed        = BSP_SyncRelightConfig;
    r_relight_indirect->changed       = BSP_SyncRelightConfig;
    r_relight_color_pipeline->changed = BSP_SyncRelightConfig;
    r_relight_atmosphere->changed     = BSP_SyncRelightConfig;
    r_relight_deluxemap->changed      = BSP_SyncRelightConfig;
    BSP_SyncRelightConfig(NULL);

    Cmd_AddCommand("bsplist", BSP_List_f);
    Cmd_AddCommand("relightinfo", BSP_RelightInfo_f);
    Cmd_AddCommand("relightcheck", BSP_RelightCheck_f);

    List_Init(&bsp_cache);
}
