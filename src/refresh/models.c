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

#include "gl.h"
#include "common/game_profile.h"
#include "format/heretic2.h"
#include "format/dkm.h"
#include "format/md2.h"
#include "format/mdx.h"
#if USE_MD3
#include "format/md3.h"
#endif
#include "format/sin.h"
#include "format/skm.h"
#include "format/sof.h"
#include "format/sp2.h"
#include "format/anox_model.h"
#include "q1/q1_bsp.h"
#include "q1/q1_model.h"
#include "renderer/asset_residency.h"
#include "renderer/gltf_loader.h"
#include "renderer/image_codec.h"
#include "renderer/load_profiler.h"
#include "renderer/material.h"
#include "renderer/model_subdiv.h"
#include "renderer/tex_lru.h"
#include "q1/h2_defs.h"
#include "q1/q1_wad.h"

#define MOD_GpuMalloc(size) \
    Hunk_TryAlloc(gl_static.use_gpu_lerp ? &temp_hunk[0] : &model->hunk, size, gl_static.hunk_align)

#define MOD_GpuMallocIndices(size) \
    Hunk_TryAlloc(gl_static.use_gpu_lerp ? &temp_hunk[1] : &model->hunk, size, gl_static.hunk_align)

#define MOD_CpuMalloc(size) \
    (gl_static.use_gpu_lerp ? R_Mallocz(size) : Hunk_TryAlloc(&model->hunk, size, gl_static.hunk_align))

#define ENSURE(x, e)    if (!(x)) return e

// this used to be MAX_MODELS * 2, but not anymore. MAX_MODELS is 8192 now and
// half of it is implicitly reserved for inline BSP models.
#define MAX_RMODELS     MAX_MODELS
#define RMODELS_HASH    256

static model_t      r_models[MAX_RMODELS];
static int          r_numModels;
static int          r_model_free_hint;
static int          r_model_hash_head[RMODELS_HASH];
static int          r_model_hash_next[MAX_RMODELS];
static cvar_t      *r_model_lru_mb;

static memhunk_t    temp_hunk[2];
static char         s_skm_load_path[MAX_QPATH];

static void MOD_HashInsert(model_t *model)
{
    unsigned hash = FS_HashPath(model->name, RMODELS_HASH);
    int idx = (int)(model - r_models);
    r_model_hash_next[idx] = r_model_hash_head[hash];
    r_model_hash_head[hash] = idx + 1;
}

static void MOD_HashRemove(model_t *model)
{
    if (!model->name[0])
        return;
    unsigned hash = FS_HashPath(model->name, RMODELS_HASH);
    int target = (int)(model - r_models) + 1;
    int *link = &r_model_hash_head[hash];
    while (*link) {
        if (*link == target) {
            *link = r_model_hash_next[target - 1];
            r_model_hash_next[target - 1] = 0;
            return;
        }
        link = &r_model_hash_next[*link - 1];
    }
}

static void MOD_Free(model_t *model);

static model_t *MOD_Alloc(void)
{
    model_t *model;
    int i;

    if (r_model_free_hint < 0)
        r_model_free_hint = 0;
    if (r_model_free_hint < r_numModels) {
        for (i = r_model_free_hint, model = r_models + i; i < r_numModels; i++, model++) {
            if (!model->type) {
                r_model_free_hint = i + 1;
                return model;
            }
        }
        r_model_free_hint = r_numModels;
    }

    if (r_numModels < MAX_RMODELS) {
        model = r_models + r_numModels;
        r_numModels++;
        r_model_free_hint = r_numModels;
        return model;
    }

    for (i = 0, model = r_models; i < r_numModels; i++, model++) {
        if (!model->type) {
            r_model_free_hint = i + 1;
            return model;
        }
    }

    // Evict oldest unused cross-map LRU model if table is completely full
    model_t *oldest_lru = NULL;
    for (i = 0, model = r_models; i < r_numModels; i++, model++) {
        if (!model->type || model->registration_sequence == r_registration_sequence)
            continue;
        if (!oldest_lru || model->registration_sequence < oldest_lru->registration_sequence)
            oldest_lru = model;
    }
    if (oldest_lru) {
        MOD_Free(oldest_lru);
        return oldest_lru;
    }

    return NULL;
}

static model_t *MOD_Find(const char *name)
{
    unsigned hash = FS_HashPath(name, RMODELS_HASH);
    for (int idx1 = r_model_hash_head[hash]; idx1; idx1 = r_model_hash_next[idx1 - 1]) {
        model_t *model = &r_models[idx1 - 1];
        if (!model->type)
            continue;
        if (!FS_pathcmp(model->name, name))
            return model;
    }

    return NULL;
}

static void MOD_List_f(void)
{
    static const char types[4] = "FASE";
    int     i, count;
    model_t *model;
    size_t  bytes;

    Com_Printf("------------------\n");
    bytes = count = 0;

    for (i = 0, model = r_models; i < r_numModels; i++, model++) {
        if (!model->type)
            continue;

        size_t model_size = model->hunk.mapped;
        int flag = ' ';
#if USE_MD5
        if (model->skeleton)
            flag = '*';
#endif
        Com_Printf("%c%c %8zu : %s\n", types[model->type],
                   flag, model_size, model->name);
        bytes += model_size;
        count++;
    }
    Com_Printf("Total models: %d (out of %d slots)\n", count, r_numModels);
    Com_Printf("Total resident: %zu\n", bytes);
}

#if USE_MD5
static void MD5_Free(md5_model_t *mdl);
#endif

static void MOD_FreeAlias(model_t *model)
{
    Hunk_Free(&model->hunk);

    GL_DeleteBuffers(2, model->buffers);

    // all memory is allocated on hunk if not using GPU lerp
    if (!gl_static.use_gpu_lerp)
        return;

#if USE_MD5
    MD5_Free(model->skeleton);
#endif

    if (model->meshes) {
        for (int i = 0; i < model->nummeshes; i++) {
            Z_Free(model->meshes[i].skins);
#if USE_MD5
            Z_Free(model->meshes[i].skinnames);
#endif
        }
    }

    Z_Free(model->meshes);
    Z_Free(model->frames);
}

static void MOD_Free(model_t *model)
{
    switch (model->type) {
    case MOD_SPRITE:
        Z_Free(model->spriteframes);
        break;
    case MOD_ALIAS:
        MOD_FreeAlias(model);
        break;
    case MOD_EMPTY:
    case MOD_FREE:
        break;
    default:
        Q_assert(!"bad model type");
    }

    MOD_HashRemove(model);
    int idx = (int)(model - r_models);
    memset(model, 0, sizeof(*model));
    if (idx >= 0 && idx < r_model_free_hint)
        r_model_free_hint = idx;
}

static bool MOD_HasAllSkinsResident(const model_t *model)
{
    switch (model->type) {
    case MOD_ALIAS:
        for (int i = 0; i < model->nummeshes; i++) {
            const maliasmesh_t *mesh = &model->meshes[i];
            for (int j = 0; j < mesh->numskins; j++) {
                const image_t *img = mesh->skins[j];
                if (!img || (img != R_NOTEXTURE && !img->name[0]))
                    return false;
            }
        }
#if USE_MD5
        if (model->skeleton) {
            for (int j = 0; j < model->skeleton->num_skins; j++) {
                const image_t *img = model->skeleton->skins[j];
                if (!img || (img != R_NOTEXTURE && !img->name[0]))
                    return false;
            }
        }
#endif
        return true;
    case MOD_SPRITE:
        for (int i = 0; i < model->numframes; i++) {
            const image_t *img = model->spriteframes[i].image;
            if (!img || (img != R_NOTEXTURE && !img->name[0]))
                return false;
        }
        return true;
    default:
        return true;
    }
}

void MOD_EvictUnusedReferencingImage(const image_t *img)
{
    if (!img)
        return;
    for (int i = 0; i < r_numModels; i++) {
        model_t *model = &r_models[i];
        if (!model->type || model->registration_sequence == r_registration_sequence)
            continue;
        bool refs = false;
        if (model->type == MOD_ALIAS) {
            for (int m = 0; m < model->nummeshes && !refs; m++) {
                const maliasmesh_t *mesh = &model->meshes[m];
                for (int j = 0; j < mesh->numskins; j++) {
                    if (mesh->skins[j] == img) {
                        refs = true;
                        break;
                    }
                }
            }
#if USE_MD5
            if (!refs && model->skeleton) {
                for (int j = 0; j < model->skeleton->num_skins; j++) {
                    if (model->skeleton->skins[j] == img) {
                        refs = true;
                        break;
                    }
                }
            }
#endif
        } else if (model->type == MOD_SPRITE) {
            for (int f = 0; f < model->numframes; f++) {
                if (model->spriteframes[f].image == img) {
                    refs = true;
                    break;
                }
            }
        }
        if (refs)
            MOD_Free(model);
    }
}

static void MOD_UpdateAssetResidency(uint32_t evictions)
{
    uint64_t ram_b = 0, vram_b = 0;
    uint32_t mcnt = 0;
    for (int i = 0; i < r_numModels; i++) {
        const model_t *model = &r_models[i];
        if (!model->type)
            continue;
        mcnt++;
        uint64_t ram_sz = (uint64_t)model->hunk.cursize;
#if USE_MD5
        if (model->skeleton) {
            ram_sz += (uint64_t)model->skeleton->num_joints * sizeof(md5_joint_t) *
                      (uint64_t)max(model->skeleton->num_frames, 1);
        }
#endif
        ram_b += ram_sz;
        if (model->buffers[0])
            vram_b += (uint64_t)(model->hunk.mapped ? model->hunk.mapped : model->hunk.cursize);
    }
    R_AssetResidency_SetCategory(R_ASSET_CAT_MODELS, ram_b, vram_b,
                                 mcnt, evictions, 0);
}

void MOD_FreeUnused(void)
{
    model_t *model;
    int i, count = 0;
    const uint64_t cur_fs_gen = R_TexLru_GetFsGeneration();

    if (gl_static.use_gpu_lerp) {
        Hunk_Free(&temp_hunk[0]);
        Hunk_Free(&temp_hunk[1]);
    }

    uint64_t lru_budget = 0;
    if (r_model_lru_mb) {
        if (r_model_lru_mb->integer < 0) {
            lru_budget = (sizeof(void *) >= 8) ? (64ULL * 1024ULL * 1024ULL) : 0ULL;
        } else if (r_model_lru_mb->integer > 0) {
            lru_budget = (uint64_t)r_model_lru_mb->integer * 1024ULL * 1024ULL;
        }
    }

    r_lru_candidate_t *cands = NULL;
    uint32_t cand_count = 0;
    if (lru_budget > 0 && r_numModels > 0) {
        cands = malloc((size_t)r_numModels * sizeof(*cands));
    }

    for (i = 0, model = r_models; i < r_numModels; i++, model++) {
        if (!model->type)
            continue;

        if (model->registration_sequence == r_registration_sequence) {
            // make sure it is paged in
            Com_PageInMemory(model->hunk.base, model->hunk.cursize);
        } else if (!cands || model->fs_generation != cur_fs_gen || !MOD_HasAllSkinsResident(model)) {
            // don't need this model or its skins/FS generation invalidated
            MOD_Free(model);
            count++;
        } else {
            uint64_t est = (uint64_t)(model->hunk.mapped ? model->hunk.mapped : model->hunk.cursize);
#if USE_MD5
            if (model->skeleton) {
                est += (uint64_t)model->skeleton->num_joints * sizeof(md5_joint_t) *
                       (uint64_t)max(model->skeleton->num_frames, 1);
            }
#endif
            if (est < 4096ULL)
                est = 4096ULL;
            cands[cand_count++] = (r_lru_candidate_t){
                .item_index = (uint32_t)i,
                .last_registration_seq = model->registration_sequence,
                .estimated_bytes = est,
                .keep = false,
            };
        }
    }

    uint32_t retained = 0, evicted = 0;
    if (cands && cand_count > 0) {
        R_TexLru_SelectRetained(cands, cand_count, lru_budget, &retained, &evicted);
        for (uint32_t k = 0; k < cand_count; k++) {
            if (!cands[k].keep) {
                MOD_Free(&r_models[cands[k].item_index]);
                count++;
            }
        }
    }
    free(cands);

    if (count || retained)
        Com_DPrintf("%s: %i models freed, %u retained in cross-map LRU\n",
                    __func__, count, retained);

    MOD_UpdateAssetResidency((uint32_t)count);
}

void MOD_FreeAll(void)
{
    model_t *model;
    int i, count = 0;

    if (gl_static.use_gpu_lerp) {
        Hunk_Free(&temp_hunk[0]);
        Hunk_Free(&temp_hunk[1]);
    }

    for (i = 0, model = r_models; i < r_numModels; i++, model++) {
        if (model->type) {
            MOD_Free(model);
            count++;
        }
    }

    if (count)
        Com_DPrintf("%s: %i models freed\n", __func__, count);

    memset(r_model_hash_head, 0, sizeof(r_model_hash_head));
    memset(r_model_hash_next, 0, sizeof(r_model_hash_next));
    r_model_free_hint = 0;
    r_numModels = 0;
    R_AssetResidency_SetCategory(R_ASSET_CAT_MODELS, 0, 0, 0, (uint32_t)count, 0);
}

static void LittleBlock(void *out, const void *in, size_t size)
{
    memcpy(out, in, size);
#if USE_BIG_ENDIAN
    for (int i = 0; i < size / 4; i++)
        ((uint32_t *)out)[i] = LittleLong(((uint32_t *)out)[i]);
#endif
}

static int MOD_LoadSP2(model_t *model, const void *rawdata, size_t length)
{
    dsp2header_t header;
    dsp2frame_t *src_frame;
    mspriteframe_t *dst_frame;
    char buffer[SP2_MAX_FRAMENAME];
    int i;

    if (length < sizeof(header))
        return Q_ERR_FILE_TOO_SMALL;

    // byte swap the header
    LittleBlock(&header, rawdata, sizeof(header));

    if (header.ident != SP2_IDENT)
        return Q_ERR_UNKNOWN_FORMAT;
    if (header.version != SP2_VERSION)
        return Q_ERR_UNKNOWN_FORMAT;
    if (header.numframes < 1) {
        // empty models draw nothing
        model->type = MOD_EMPTY;
        return Q_ERR_SUCCESS;
    }
    if (header.numframes > SP2_MAX_FRAMES) {
        Com_SetLastError("Too many frames");
        return Q_ERR_INVALID_FORMAT;
    }
    if (sizeof(dsp2header_t) + sizeof(dsp2frame_t) * header.numframes > length) {
        Com_SetLastError("Frames out of bounds");
        return Q_ERR_INVALID_FORMAT;
    }

    model->type = MOD_SPRITE;
    model->spriteframes = R_Malloc(sizeof(model->spriteframes[0]) * header.numframes);
    model->numframes = header.numframes;

    src_frame = (dsp2frame_t *)((byte *)rawdata + sizeof(dsp2header_t));
    dst_frame = model->spriteframes;
    for (i = 0; i < header.numframes; i++) {
        dst_frame->width = (int32_t)LittleLong(src_frame->width);
        dst_frame->height = (int32_t)LittleLong(src_frame->height);

        dst_frame->origin_x = (int32_t)LittleLong(src_frame->origin_x);
        dst_frame->origin_y = (int32_t)LittleLong(src_frame->origin_y);

        if (!Q_memccpy(buffer, src_frame->name, 0, sizeof(buffer))) {
            Com_WPrintf("%s has bad frame name\n", model->name);
            dst_frame->image = R_NOTEXTURE;
        } else if (Com_GameIsHeretic2() && Q_stricmpn(buffer, "sprites/", 8) != 0) {
            char prefixed[MAX_QPATH];
            if (Q_concat(prefixed, sizeof(prefixed), "sprites/", buffer) < sizeof(prefixed))
                dst_frame->image = IMG_Find(prefixed, IT_SPRITE, IF_NONE);
            else
                dst_frame->image = IMG_Find(buffer, IT_SPRITE, IF_NONE);
        } else {
            dst_frame->image = IMG_Find(buffer, IT_SPRITE, IF_NONE);
        }

        src_frame++;
        dst_frame++;
    }

    return Q_ERR_SUCCESS;
}

static const char *MOD_ValidateMD2(const dmd2header_t *header, size_t length)
{
    ENSURE(header->num_tris   <= TESS_MAX_INDICES / 3,           "Too many tris");
    ENSURE(header->num_st     <= INT_MAX / sizeof(dmd2stvert_t), "Too many st");
    ENSURE(header->num_xyz    <= MD2_MAX_VERTS,                  "Too many xyz");
    ENSURE(header->num_frames <= MD2_MAX_FRAMES,                 "Too many frames");
    ENSURE(header->num_skins  <= MD2_MAX_SKINS,                  "Too many skins");

    ENSURE(header->framesize >= sizeof(dmd2frame_t) + (header->num_xyz - 1) * sizeof(dmd2trivertx_t), "Too small frame size");
    ENSURE(header->framesize <= MD2_MAX_FRAMESIZE, "Too big frame size");

    ENSURE((uint64_t)header->ofs_tris   + header->num_tris   * sizeof(dmd2triangle_t) <= length, "Bad tris offset");
    ENSURE((uint64_t)header->ofs_st     + header->num_st     * sizeof(dmd2stvert_t)   <= length, "Bad st offset");
    ENSURE((uint64_t)header->ofs_frames + header->num_frames * header->framesize      <= length, "Bad frames offset");
    ENSURE((uint64_t)header->ofs_skins  + header->num_skins  * MD2_MAX_SKINNAME       <= length, "Bad skins offset");

    ENSURE(!(header->ofs_tris   % q_alignof(dmd2triangle_t)), "Odd tris offset");
    ENSURE(!(header->ofs_st     % q_alignof(dmd2stvert_t)),   "Odd st offset");
    ENSURE(!(header->ofs_frames % q_alignof(dmd2frame_t)),    "Odd frames offset");
    ENSURE(!(header->framesize  % q_alignof(dmd2frame_t)),    "Odd frame size");

    ENSURE(header->skinwidth  >= 1 && header->skinwidth  <= MAX_TEXTURE_SIZE, "Bad skin width");
    ENSURE(header->skinheight >= 1 && header->skinheight <= MAX_TEXTURE_SIZE, "Bad skin height");
    return NULL;
}

static void MOD_HunkBeginSized(model_t *model, size_t estimated_bytes)
{
    if (gl_static.use_gpu_lerp) {
        if (!temp_hunk[0].base)
            Hunk_Begin(&temp_hunk[0], MOD_MAXSIZE_GPU);
        else
            temp_hunk[0].cursize = 0;
        if (!temp_hunk[1].base)
            Hunk_Begin(&temp_hunk[1], MOD_MAXSIZE_CPU);
        else
            temp_hunk[1].cursize = 0;
    } else {
        size_t max_reserve = MOD_MAXSIZE_CPU;
        if (sizeof(void *) == 4 && estimated_bytes > 0 && R_ModelSubdiv_GetLevel() == 0) {
            // Avoid reserving 4 MiB of Win32 virtual address space per tiny model.
            size_t scaled = estimated_bytes * 6u + (256u * 1024u);
            if (scaled < 256u * 1024u)
                scaled = 256u * 1024u;
            if (scaled < max_reserve)
                max_reserve = scaled;
        }
        Hunk_Begin(&model->hunk, max_reserve);
    }
}

static void MOD_HunkBegin(model_t *model)
{
    MOD_HunkBeginSized(model, 0);
}

static bool MOD_AllocMesh(model_t *model, maliasmesh_t *mesh)
{
    if (!(mesh->verts = MOD_GpuMalloc(sizeof(mesh->verts[0]) * mesh->numverts * model->numframes)))
        return false;
    if (!(mesh->tcoords = MOD_GpuMalloc(sizeof(mesh->tcoords[0]) * mesh->numverts)))
        return false;
    if (!(mesh->indices = MOD_GpuMallocIndices(sizeof(mesh->indices[0]) * mesh->numindices)))
        return false;
    if (!mesh->numskins)
        return true;
    if (!(mesh->skins = MOD_CpuMalloc(sizeof(mesh->skins[0]) * mesh->numskins)))
        return false;
#if USE_MD5
    if (!(mesh->skinnames = MOD_CpuMalloc(sizeof(mesh->skinnames[0]) * mesh->numskins)))
        return false;
#endif
    return true;
}

static void MOD_LoadKmq2ScriptAssets(const char *model_name, const char *mesh_name, maliasmesh_t *mesh)
{
    if (!Kmq2Script_LoadForModel(model_name, mesh_name, &mesh->script))
        return;

    for (int s = 0; s < KMQ2_MAX_SCRIPT_SKINS; s++) {
        const kmq2_skin_script_t *sc = &mesh->script.skins[s];
        if (!sc->has_script)
            continue;
        if (sc->glow_image[0]) {
            image_t *glow = IMG_Find(sc->glow_image, IT_SKIN, IF_TURBULENT);
            if (glow && glow != R_NOTEXTURE)
                mesh->glow_skins[s] = glow;
        }
        if (sc->detail_image[0]) {
            image_t *det = IMG_Find(sc->detail_image, IT_SKIN, IF_REPEAT);
            if (det && det != R_NOTEXTURE)
                mesh->detail_skins[s] = det;
        }
        mesh->anim_counts[s] = 0;
        for (int f = 0; f < sc->anim_count && f < KMQ2_SCRIPT_MAX_ANIM_FRAMES; f++) {
            image_t *img = IMG_Find(sc->anim_images[f], IT_SKIN, IF_TURBULENT);
            if (img && img != R_NOTEXTURE)
                mesh->anim_skins[s][mesh->anim_counts[s]++] = img;
        }
    }
}

static int MOD_LoadMD2(model_t *model, const void *rawdata, size_t length)
{
    dmd2header_t    header;
    dmd2frame_t     *src_frame;
    dmd2trivertx_t  *src_vert;
    dmd2triangle_t  *src_tri;
    dmd2stvert_t    *src_tc;
    char            *src_skin;
    maliasframe_t   *dst_frame;
    maliasvert_t    *dst_vert;
    maliastc_t      *dst_tc;
    maliasmesh_t    *mesh;
    int             i, j, k, val;
    uint16_t        remap[TESS_MAX_INDICES];
    uint16_t        vertIndices[TESS_MAX_INDICES];
    uint16_t        tcIndices[TESS_MAX_INDICES];
    uint16_t        finalIndices[TESS_MAX_INDICES];
    int             numverts, numindices;
    vec_t           scale_s, scale_t;
    vec3_t          mins, maxs;
    const char      *err;

    if (length < sizeof(header))
        return Q_ERR_FILE_TOO_SMALL;

    // byte swap the header
    LittleBlock(&header, rawdata, sizeof(header));

    // check ident and version
    if (header.ident != MD2_IDENT)
        return Q_ERR_UNKNOWN_FORMAT;
    if (header.version != MD2_VERSION)
        return Q_ERR_UNKNOWN_FORMAT;

    // empty models draw nothing
    if (header.num_tris < 1 || header.num_st < 3 || header.num_xyz < 3 || header.num_frames < 1) {
        model->type = MOD_EMPTY;
        return Q_ERR_SUCCESS;
    }

    // validate the header
    err = MOD_ValidateMD2(&header, length);
    if (err) {
        Com_SetLastError(err);
        return Q_ERR_INVALID_FORMAT;
    }

    // load all triangle indices
    numindices = 0;
    src_tri = (dmd2triangle_t *)((byte *)rawdata + header.ofs_tris);
    for (i = 0; i < header.num_tris; i++) {
        for (j = 0; j < 3; j++) {
            uint16_t idx_xyz = LittleShort(src_tri->index_xyz[j]);
            uint16_t idx_st = LittleShort(src_tri->index_st[j]);

            // some broken models have 0xFFFF indices
            if (idx_xyz >= header.num_xyz || idx_st >= header.num_st)
                break;

            vertIndices[numindices + j] = idx_xyz;
            tcIndices[numindices + j] = idx_st;
        }
        if (j == 3) {
            // only count good triangles
            numindices += 3;
        }
        src_tri++;
    }

    if (numindices < 3) {
        Com_SetLastError("Too few valid indices");
        return Q_ERR_INVALID_FORMAT;
    }

    // remap all triangle indices in O(N) via open-addressed hash table
    numverts = 0;
    src_tc = (dmd2stvert_t *)((byte *)rawdata + header.ofs_st);
    {
        uint32_t table_cap = 64;
        while (table_cap < (uint32_t)numindices * 2u) {
            table_cap <<= 1;
        }
        uint32_t table_mask = table_cap - 1u;
        uint16_t *hash_table = Z_Malloc(table_cap * sizeof(uint16_t));
        memset(hash_table, 0xFF, table_cap * sizeof(uint16_t));

        for (i = 0; i < numindices; i++) {
            uint16_t v_idx = vertIndices[i];
            int16_t s_val = src_tc[tcIndices[i]].s;
            int16_t t_val = src_tc[tcIndices[i]].t;
            uint64_t key = (uint64_t)v_idx |
                           ((uint64_t)(uint16_t)s_val << 16) |
                           ((uint64_t)(uint16_t)t_val << 32);
            key ^= key >> 33;
            key *= UINT64_C(0xff51afd7ed558ccd);
            key ^= key >> 33;
            uint32_t slot = (uint32_t)key & table_mask;

            for (;;) {
                uint16_t rep = hash_table[slot];
                if (rep == 0xFFFF) {
                    hash_table[slot] = (uint16_t)i;
                    remap[i] = (uint16_t)i;
                    finalIndices[i] = (uint16_t)numverts++;
                    break;
                }
                if (vertIndices[rep] == v_idx &&
                    src_tc[tcIndices[rep]].s == s_val &&
                    src_tc[tcIndices[rep]].t == t_val) {
                    remap[i] = rep;
                    finalIndices[i] = finalIndices[rep];
                    break;
                }
                slot = (slot + 1u) & table_mask;
            }
        }

        Z_Free(hash_table);
    }

    if (numverts > TESS_MAX_VERTICES) {
        Com_SetLastError("Too many verts");
        return Q_ERR_INVALID_FORMAT;
    }

    MOD_HunkBeginSized(model, length);

    model->type = MOD_ALIAS;
    model->nummeshes = 1;
    model->numframes = header.num_frames;
    model->meshes = MOD_CpuMalloc(sizeof(model->meshes[0]));
    model->frames = MOD_CpuMalloc(sizeof(model->frames[0]) * header.num_frames);
    if (!model->meshes || !model->frames)
        return Q_ERR(ENOMEM);

    mesh = model->meshes;
    mesh->numtris = numindices / 3;
    mesh->numindices = numindices;
    mesh->numverts = numverts;
    mesh->numskins = header.num_skins;
    if (!MOD_AllocMesh(model, mesh))
        return Q_ERR(ENOMEM);

    if (mesh->numtris != header.num_tris)
        Com_DPrintf("%s has %d bad triangles\n", model->name, header.num_tris - mesh->numtris);

    // store final triangle indices
    for (i = 0; i < numindices; i++)
        mesh->indices[i] = finalIndices[i];

    // load all skins
    src_skin = (char *)rawdata + header.ofs_skins;
    for (i = 0; i < header.num_skins; i++) {
#if USE_MD5
        char *skinname = mesh->skinnames[i];
#else
        maliasskinname_t skinname;
#endif
        if (!Q_memccpy(skinname, src_skin, 0, sizeof(maliasskinname_t)))
            return Q_ERR_STRING_TRUNCATED;
        mesh->skins[i] = IMG_Find(skinname, IT_SKIN, IF_NONE);
        src_skin += MD2_MAX_SKINNAME;
    }

    // load all tcoords
    src_tc = (dmd2stvert_t *)((byte *)rawdata + header.ofs_st);
    dst_tc = mesh->tcoords;
    scale_s = 1.0f / header.skinwidth;
    scale_t = 1.0f / header.skinheight;
    for (i = 0; i < numindices; i++) {
        if (remap[i] != i)
            continue;
        dst_tc[finalIndices[i]].st[0] =
            (int16_t)LittleShort(src_tc[tcIndices[i]].s) * scale_s;
        dst_tc[finalIndices[i]].st[1] =
            (int16_t)LittleShort(src_tc[tcIndices[i]].t) * scale_t;
    }

    // load all frames
    src_frame = (dmd2frame_t *)((byte *)rawdata + header.ofs_frames);
    dst_frame = model->frames;
    for (j = 0; j < header.num_frames; j++) {
        LittleVector(src_frame->scale, dst_frame->scale);
        LittleVector(src_frame->translate, dst_frame->translate);

        // load frame vertices
        ClearBounds(mins, maxs);
        for (i = 0; i < numindices; i++) {
            if (remap[i] != i)
                continue;

            src_vert = &src_frame->verts[vertIndices[i]];
            dst_vert = &mesh->verts[j * numverts + finalIndices[i]];

            dst_vert->pos[0] = src_vert->v[0];
            dst_vert->pos[1] = src_vert->v[1];
            dst_vert->pos[2] = src_vert->v[2];

            val = src_vert->lightnormalindex;
            if (val >= NUMVERTEXNORMALS) {
                dst_vert->norm[0] = 0;
                dst_vert->norm[1] = 0;
            } else {
                dst_vert->norm[0] = gl_static.latlngtab[val][0];
                dst_vert->norm[1] = gl_static.latlngtab[val][1];
            }

            for (k = 0; k < 3; k++) {
                val = dst_vert->pos[k];
                if (val < mins[k])
                    mins[k] = val;
                if (val > maxs[k])
                    maxs[k] = val;
            }
        }

        VectorVectorScale(mins, dst_frame->scale, mins);
        VectorVectorScale(maxs, dst_frame->scale, maxs);

        dst_frame->radius = RadiusFromBounds(mins, maxs);

        VectorAdd(mins, dst_frame->translate, dst_frame->bounds[0]);
        VectorAdd(maxs, dst_frame->translate, dst_frame->bounds[1]);

        src_frame = (dmd2frame_t *)((byte *)src_frame + header.framesize);
        dst_frame++;
    }

    MOD_LoadKmq2ScriptAssets(model->name, "md2mesh", mesh);

    return Q_ERR_SUCCESS;
}

#if USE_MD3
static const char *MOD_ValidateMD3Mesh(const model_t *model, const dmd3mesh_t *header, size_t length)
{
    ENSURE(header->meshsize >= sizeof(*header) && header->meshsize <= length, "Bad mesh size");
    ENSURE(!(header->meshsize % q_alignof(dmd3mesh_t)), "Odd mesh size");

    ENSURE(header->num_verts >= 3, "Too few verts");
    ENSURE(header->num_verts <= TESS_MAX_VERTICES, "Too many verts");
    ENSURE(header->num_tris >= 1, "Too few tris");
    ENSURE(header->num_tris <= TESS_MAX_INDICES / 3, "Too many tris");
    ENSURE(header->num_skins <= MD3_MAX_SKINS, "Too many skins");

    ENSURE((uint64_t)header->ofs_skins + header->num_skins * sizeof(dmd3skin_t) <= length, "Bad skins offset");
    ENSURE((uint64_t)header->ofs_verts + header->num_verts * model->numframes * sizeof(dmd3vertex_t) <= length, "Bad verts offset");
    ENSURE((uint64_t)header->ofs_tcs + header->num_verts * sizeof(dmd3coord_t) <= length, "Bad tcs offset");
    ENSURE((uint64_t)header->ofs_indexes + header->num_tris * 3 * sizeof(uint32_t) <= length, "Bad indexes offset");

    ENSURE(!(header->ofs_skins % q_alignof(dmd3skin_t)), "Odd skins offset");
    ENSURE(!(header->ofs_verts % q_alignof(dmd3vertex_t)), "Odd verts offset");
    ENSURE(!(header->ofs_tcs % q_alignof(dmd3coord_t)), "Odd tcs offset");
    ENSURE(!(header->ofs_indexes & 3), "Odd indexes offset");
    return NULL;
}

static int MOD_LoadMD3Mesh(model_t *model, maliasmesh_t *mesh,
                           const byte *rawdata, size_t length, size_t *offset_p)
{
    dmd3mesh_t      header;
    dmd3vertex_t    *src_vert;
    dmd3coord_t     *src_tc;
    dmd3skin_t      *src_skin;
    uint32_t        *src_idx;
    maliasvert_t    *dst_vert;
    maliastc_t      *dst_tc;
    uint16_t        *dst_idx;
    uint32_t        index;
    int             i, j, k;
    const char      *err;

    if (length < sizeof(header))
        return Q_ERR_UNEXPECTED_EOF;

    // byte swap the header
    LittleBlock(&header, rawdata, sizeof(header));

    // validate the header
    err = MOD_ValidateMD3Mesh(model, &header, length);
    if (err) {
        Com_SetLastError(err);
        return Q_ERR_INVALID_FORMAT;
    }

    mesh->numtris = header.num_tris;
    mesh->numindices = header.num_tris * 3;
    mesh->numverts = header.num_verts;
    mesh->numskins = header.num_skins;
    if (!MOD_AllocMesh(model, mesh))
        return Q_ERR(ENOMEM);

    // load all skins
    src_skin = (dmd3skin_t *)(rawdata + header.ofs_skins);
    for (i = 0; i < header.num_skins; i++) {
#if USE_MD5
        char *skinname = mesh->skinnames[i];
#else
        maliasskinname_t skinname;
#endif
        if (!Q_memccpy(skinname, src_skin->name, 0, sizeof(maliasskinname_t)))
            return Q_ERR_STRING_TRUNCATED;
        mesh->skins[i] = IMG_Find(skinname, IT_SKIN, IF_NONE);
        src_skin++;
    }

    // load all vertices
    src_vert = (dmd3vertex_t *)(rawdata + header.ofs_verts);
    dst_vert = mesh->verts;
    for (i = 0; i < model->numframes; i++) {
        maliasframe_t *f = &model->frames[i];

        for (j = 0; j < header.num_verts; j++) {
            dst_vert->pos[0] = (int16_t)LittleShort(src_vert->point[0]);
            dst_vert->pos[1] = (int16_t)LittleShort(src_vert->point[1]);
            dst_vert->pos[2] = (int16_t)LittleShort(src_vert->point[2]);

            dst_vert->norm[0] = src_vert->norm[0];
            dst_vert->norm[1] = src_vert->norm[1];

            for (k = 0; k < 3; k++) {
                f->bounds[0][k] = min(f->bounds[0][k], dst_vert->pos[k]);
                f->bounds[1][k] = max(f->bounds[1][k], dst_vert->pos[k]);
            }

            src_vert++; dst_vert++;
        }
    }

    // load all texture coords
    src_tc = (dmd3coord_t *)(rawdata + header.ofs_tcs);
    dst_tc = mesh->tcoords;
    for (i = 0; i < header.num_verts; i++) {
        dst_tc->st[0] = LittleFloat(src_tc->st[0]);
        dst_tc->st[1] = LittleFloat(src_tc->st[1]);
        src_tc++; dst_tc++;
    }

    // load all triangle indices
    src_idx = (uint32_t *)(rawdata + header.ofs_indexes);
    dst_idx = mesh->indices;
    for (i = 0; i < header.num_tris * 3; i++) {
        index = LittleLong(*src_idx++);
        if (index >= header.num_verts) {
            Com_SetLastError("Bad triangle index");
            return Q_ERR_INVALID_FORMAT;
        }
        *dst_idx++ = index;
    }

    MOD_LoadKmq2ScriptAssets(model->name, header.name, mesh);

    *offset_p = header.meshsize;
    return Q_ERR_SUCCESS;
}

static const char *MOD_ValidateMD3(const dmd3header_t *header, size_t length)
{
    ENSURE(header->num_frames >= 1, "Too few frames");
    ENSURE(header->num_frames <= MD3_MAX_FRAMES, "Too many frames");
    ENSURE((uint64_t)header->ofs_frames + header->num_frames * sizeof(dmd3frame_t) <= length, "Bad frames offset");
    ENSURE(!(header->ofs_frames % q_alignof(dmd3frame_t)), "Odd frames offset");
    ENSURE(header->num_meshes >= 1, "Too few meshes");
    ENSURE(header->num_meshes <= MD3_MAX_MESHES, "Too many meshes");
    ENSURE(header->ofs_meshes <= length, "Bad meshes offset");
    ENSURE(!(header->ofs_meshes % q_alignof(dmd3mesh_t)), "Odd meshes offset");
    return NULL;
}

static int MOD_LoadMD3(model_t *model, const void *rawdata, size_t length)
{
    dmd3header_t    header;
    size_t          offset, remaining;
    dmd3frame_t     *src_frame;
    maliasframe_t   *dst_frame;
    const byte      *src_mesh;
    int             i, ret;
    const char      *err;

    if (length < sizeof(header))
        return Q_ERR_FILE_TOO_SMALL;

    // byte swap the header
    LittleBlock(&header, rawdata, sizeof(header));

    // check ident and version
    if (header.ident != MD3_IDENT)
        return Q_ERR_UNKNOWN_FORMAT;
    if (header.version != MD3_VERSION)
        return Q_ERR_UNKNOWN_FORMAT;

    // validate the header
    err = MOD_ValidateMD3(&header, length);
    if (err) {
        Com_SetLastError(err);
        return Q_ERR_INVALID_FORMAT;
    }

    MOD_HunkBeginSized(model, length);

    model->type = MOD_ALIAS;
    model->numframes = header.num_frames;
    model->nummeshes = header.num_meshes;
    model->meshes = MOD_CpuMalloc(sizeof(model->meshes[0]) * header.num_meshes);
    model->frames = MOD_CpuMalloc(sizeof(model->frames[0]) * header.num_frames);
    if (!model->meshes || !model->frames)
        return Q_ERR(ENOMEM);

    // load all frames
    src_frame = (dmd3frame_t *)((byte *)rawdata + header.ofs_frames);
    dst_frame = model->frames;
    for (i = 0; i < header.num_frames; i++) {
        LittleVector(src_frame->translate, dst_frame->translate);
        VectorSet(dst_frame->scale, MD3_XYZ_SCALE, MD3_XYZ_SCALE, MD3_XYZ_SCALE);

        ClearBounds(dst_frame->bounds[0], dst_frame->bounds[1]);

        src_frame++; dst_frame++;
    }

    // load all meshes
    src_mesh = (const byte *)rawdata + header.ofs_meshes;
    remaining = length - header.ofs_meshes;
    for (i = 0; i < header.num_meshes; i++) {
        ret = MOD_LoadMD3Mesh(model, &model->meshes[i], src_mesh, remaining, &offset);
        if (ret)
            return ret;
        src_mesh += offset;
        remaining -= offset;
    }

    // calculate frame bounds
    dst_frame = model->frames;
    for (i = 0; i < header.num_frames; i++) {
        VectorScale(dst_frame->bounds[0], MD3_XYZ_SCALE, dst_frame->bounds[0]);
        VectorScale(dst_frame->bounds[1], MD3_XYZ_SCALE, dst_frame->bounds[1]);

        dst_frame->radius = RadiusFromBounds(dst_frame->bounds[0], dst_frame->bounds[1]);

        VectorAdd(dst_frame->bounds[0], dst_frame->translate, dst_frame->bounds[0]);
        VectorAdd(dst_frame->bounds[1], dst_frame->translate, dst_frame->bounds[1]);

        dst_frame++;
    }

    return Q_ERR_SUCCESS;
}
#endif

static int MOD_LoadSKM(model_t *model, const void *rawdata, size_t length)
{
    skm_baked_t baked;
    int ret = SKM_LoadBaked(s_skm_load_path[0] ? s_skm_load_path : model->name,
                            rawdata, length, &baked);
    if (ret < 0)
        return ret;

    MOD_HunkBeginSized(model, length);

    model->type = MOD_ALIAS;
    model->numframes = (int)baked.num_frames;
    model->nummeshes = (int)baked.num_meshes;
    model->meshes = MOD_CpuMalloc(sizeof(model->meshes[0]) * baked.num_meshes);
    model->frames = MOD_CpuMalloc(sizeof(model->frames[0]) * baked.num_frames);
    if (!model->meshes || !model->frames) {
        SKM_FreeBaked(&baked);
        return Q_ERR(ENOMEM);
    }

    for (uint32_t f = 0; f < baked.num_frames; f++) {
        maliasframe_t *df = &model->frames[f];
        for (int k = 0; k < 3; k++) {
            float lo = baked.frame_mins[f][k];
            float hi = baked.frame_maxs[f][k];
            float mid = 0.5f * (lo + hi);
            float span = hi - lo;
            float sc = span / 65530.0f;
            if (sc < (1.0f / 64.0f))
                sc = 1.0f / 64.0f;
            df->translate[k] = mid;
            df->scale[k] = sc;
            df->bounds[0][k] = lo;
            df->bounds[1][k] = hi;
        }
        df->radius = baked.frame_radius[f];
    }

    for (uint32_t m = 0; m < baked.num_meshes; m++) {
        const skm_baked_mesh_t *sm = &baked.meshes[m];
        maliasmesh_t *dm = &model->meshes[m];

        if (sm->num_verts > TESS_MAX_VERTICES || sm->num_tris > TESS_MAX_INDICES / 3) {
            Com_SetLastError("SKM mesh exceeds renderer tessellation limits");
            SKM_FreeBaked(&baked);
            return Q_ERR_INVALID_FORMAT;
        }

        dm->numtris = (int)sm->num_tris;
        dm->numindices = (int)(sm->num_tris * 3u);
        dm->numverts = (int)sm->num_verts;
        dm->numskins = (int)sm->num_skins;
        if (!MOD_AllocMesh(model, dm)) {
            SKM_FreeBaked(&baked);
            return Q_ERR(ENOMEM);
        }

        for (uint32_t s = 0; s < sm->num_skins; s++) {
#if USE_MD5
            Q_strlcpy(dm->skinnames[s], sm->skin_names[s], sizeof(dm->skinnames[s]));
#endif
            dm->skins[s] = IMG_Find(sm->skin_names[s], IT_SKIN, IF_NONE);
        }

        for (uint32_t v = 0; v < sm->num_verts; v++) {
            dm->tcoords[v].st[0] = sm->tcoords[v][0];
            dm->tcoords[v].st[1] = sm->tcoords[v][1];
        }

        for (uint32_t i = 0; i < sm->num_tris * 3u; i++) {
            dm->indices[i] = (uint16_t)sm->indices[i];
        }

        for (uint32_t f = 0; f < baked.num_frames; f++) {
            const maliasframe_t *df = &model->frames[f];
            float inv_scale[3] = {
                1.0f / df->scale[0],
                1.0f / df->scale[1],
                1.0f / df->scale[2]
            };
            size_t base = (size_t)f * (size_t)sm->num_verts;
            for (uint32_t v = 0; v < sm->num_verts; v++) {
                maliasvert_t *dv = &dm->verts[base + v];
                const float *p = sm->positions[base + v];
                const float *n = sm->normals[base + v];
                for (int k = 0; k < 3; k++) {
                    float q = (p[k] - df->translate[k]) * inv_scale[k];
                    if (q < -32767.0f) q = -32767.0f;
                    if (q >  32767.0f) q =  32767.0f;
                    dv->pos[k] = (int16_t)lroundf(q);
                }
                float lat = acosf(Q_clipf(n[2], -1.0f, 1.0f));
                float lng = atan2f(n[1], n[0]);
                dv->norm[0] = (uint8_t)((int)(lat * (255.0f / (2.0f * M_PIf))) & 255);
                dv->norm[1] = (uint8_t)((int)(lng * (255.0f / (2.0f * M_PIf))) & 255);
            }
        }
    }

    SKM_FreeBaked(&baked);
    return Q_ERR_SUCCESS;
}

static void MOD_ResolveGltfUriPath(const char *gltf_path, const char *uri,
                                   char *out_path, size_t out_size)
{
    if (!out_path || !out_size)
        return;
    out_path[0] = '\0';
    if (!uri || !uri[0])
        return;
    char rel_path[MAX_QPATH] = { 0 };
    if (R_Gltf_ResolveUriPath(gltf_path, uri, rel_path, sizeof(rel_path))) {
        if (FS_FileExists(rel_path)) {
            Q_strlcpy(out_path, rel_path, out_size);
            return;
        }
    }
    if ((strchr(uri, '/') || strchr(uri, '\\')) && strncmp(uri, "data:", 5) != 0 &&
        strchr(uri, ':') == NULL) {
        char vfs_path[MAX_QPATH] = { 0 };
        FS_NormalizePathBuffer(vfs_path, uri, sizeof(vfs_path));
        if (vfs_path[0] && FS_FileExists(vfs_path)) {
            Q_strlcpy(out_path, vfs_path, out_size);
            return;
        }
    }
    if (rel_path[0]) {
        Q_strlcpy(out_path, rel_path, out_size);
    }
}

static uint32_t MOD_GltfSourceHash(const char *s)
{
    uint32_t h = 2166136261u;
    if (s) {
        for (const unsigned char *p = (const unsigned char *)s; *p; ++p) {
            h ^= (uint32_t)*p;
            h *= 16777619u;
        }
    }
    return h;
}

static const char *MOD_GltfMimeToExt(const char *mime)
{
    if (!mime || !mime[0])
        return ".png";
    if (Q_stristr(mime, "jpeg") || Q_stristr(mime, "jpg"))
        return ".jpg";
    if (Q_stristr(mime, "webp"))
        return ".webp";
    if (Q_stristr(mime, "tga"))
        return ".tga";
    if (Q_stristr(mime, "qoi"))
        return ".qoi";
    return ".png";
}

static void MOD_SkinNormalCofactor(const float m3[9], const vec3_t in_n, vec3_t out_n)
{
    /* Column-major 3x3 cofactor/adjugate for accurate normals under non-uniform/mirrored scale */
    const float c00 = m3[4] * m3[8] - m3[7] * m3[5];
    const float c10 = -(m3[3] * m3[8] - m3[6] * m3[5]);
    const float c20 = m3[3] * m3[7] - m3[6] * m3[4];
    const float c01 = -(m3[1] * m3[8] - m3[7] * m3[2]);
    const float c11 = m3[0] * m3[8] - m3[6] * m3[2];
    const float c21 = -(m3[0] * m3[7] - m3[6] * m3[1]);
    const float c02 = m3[1] * m3[5] - m3[4] * m3[2];
    const float c12 = -(m3[0] * m3[5] - m3[3] * m3[2]);
    const float c22 = m3[0] * m3[4] - m3[3] * m3[1];
    out_n[0] = c00 * in_n[0] + c01 * in_n[1] + c02 * in_n[2];
    out_n[1] = c10 * in_n[0] + c11 * in_n[1] + c12 * in_n[2];
    out_n[2] = c20 * in_n[0] + c21 * in_n[1] + c22 * in_n[2];
}

static int MOD_LoadGLTF(model_t *model, const r_gltf_model_t *gm)
{
    if (!model || !gm || !gm->num_primitives || !gm->primitives)
        return Q_ERR_INVALID_FORMAT;

    uint32_t num_frames = 1u;
    float anim_duration = 0.0f;
    if (gm->num_joints > 0 && gm->num_animations > 0 && gm->animations[0].duration > 0.01f) {
        anim_duration = gm->animations[0].duration;
        num_frames = (uint32_t)Q_clip((int)ceilf(anim_duration * 20.0f) + 1, 2, 64);
    }

    MOD_HunkBeginSized(model, 0);
    model->type = MOD_ALIAS;
    model->numframes = (int)num_frames;
    model->nummeshes = 0;
    model->meshes = MOD_CpuMalloc(sizeof(model->meshes[0]) * gm->num_primitives);
    model->frames = MOD_CpuMalloc(sizeof(model->frames[0]) * num_frames);
    if (!model->meshes || !model->frames)
        return Q_ERR(ENOMEM);
    model->nummeshes = (int)gm->num_primitives;

    /* Precompute skinning joint matrices once per frame across all primitives */
    const size_t frame_jfloats = (size_t)gm->num_joints * 16u;
    float *all_joint_mats = NULL;
    float *joint_mats = NULL;
    if (gm->num_joints > 0) {
        if ((uint64_t)num_frames * (uint64_t)frame_jfloats <=
            (uint64_t)(SIZE_MAX / sizeof(float))) {
            all_joint_mats = calloc((size_t)num_frames * frame_jfloats, sizeof(float));
        }
        if (!all_joint_mats) {
            joint_mats = calloc(frame_jfloats, sizeof(float));
        }
    }

    /* Evaluate posed vertices & normals once (single pass) so skinned glTF models
     * do not run full 4-bone vertex skinning twice (bounds pass + quantize pass). */
    size_t total_prim_verts = 0;
    bool any_skinned = false;
    for (uint32_t p = 0; p < gm->num_primitives; p++) {
        total_prim_verts += gm->primitives[p].num_vertices;
        if (gm->primitives[p].has_skinning)
            any_skinned = true;
    }
    typedef struct { vec3_t pos; vec3_t nrm; } gl_gltf_baked_vert_t;
    gl_gltf_baked_vert_t *baked = NULL;
    size_t *prim_vert_base = NULL;
    if (any_skinned && gm->num_joints > 0 && total_prim_verts > 0 &&
        (uint64_t)num_frames * (uint64_t)total_prim_verts <=
            (uint64_t)(128u * 1024u * 1024u) / sizeof(*baked)) {
        baked = malloc((size_t)num_frames * total_prim_verts * sizeof(*baked));
        prim_vert_base = malloc((size_t)gm->num_primitives * sizeof(*prim_vert_base));
        if (!baked || !prim_vert_base) {
            free(baked);
            free(prim_vert_base);
            baked = NULL;
            prim_vert_base = NULL;
        } else {
            size_t acc = 0;
            for (uint32_t p = 0; p < gm->num_primitives; p++) {
                prim_vert_base[p] = acc;
                acc += gm->primitives[p].num_vertices;
            }
        }
    }

    /* Compute frame bounds across all primitives (strictly over base vertices) */
    for (uint32_t f = 0; f < num_frames; f++) {
        maliasframe_t *df = &model->frames[f];
        vec3_t mins, maxs;
        ClearBounds(mins, maxs);
        float *fmats = all_joint_mats ? (all_joint_mats + (size_t)f * frame_jfloats) : joint_mats;
        if (fmats && gm->num_joints > 0) {
            float t = (num_frames > 1) ? ((float)f / (float)(num_frames - 1)) * anim_duration : 0.0f;
            R_Gltf_EvaluatePose(gm, 0u, t, fmats);
        }
        gl_gltf_baked_vert_t *fbake = baked ? (baked + (size_t)f * total_prim_verts) : NULL;
        for (uint32_t p = 0; p < gm->num_primitives; p++) {
            const r_gltf_primitive_t *gp = &gm->primitives[p];
            gl_gltf_baked_vert_t *pbake = fbake ? (fbake + prim_vert_base[p]) : NULL;
            for (uint32_t v = 0; v < gp->num_vertices; v++) {
                const r_gltf_vertex_t *gv = &gp->vertices[v];
                vec3_t pos, nrm;
                if (gp->has_skinning && fmats && gm->num_joints > 0) {
                    float m3[9] = { 0 };
                    VectorClear(pos);
                    for (int k = 0; k < 4; k++) {
                        float w = gv->weights[k];
                        if (w <= 0.0f || gv->joints[k] >= gm->num_joints)
                            continue;
                        const float *m = &fmats[(size_t)gv->joints[k] * 16u];
                        pos[0] += w * (m[0] * gv->pos[0] + m[4] * gv->pos[1] + m[8]  * gv->pos[2] + m[12]);
                        pos[1] += w * (m[1] * gv->pos[0] + m[5] * gv->pos[1] + m[9]  * gv->pos[2] + m[13]);
                        pos[2] += w * (m[2] * gv->pos[0] + m[6] * gv->pos[1] + m[10] * gv->pos[2] + m[14]);
                        if (pbake) {
                            m3[0] += w * m[0]; m3[1] += w * m[1]; m3[2] += w * m[2];
                            m3[3] += w * m[4]; m3[4] += w * m[5]; m3[5] += w * m[6];
                            m3[6] += w * m[8]; m3[7] += w * m[9]; m3[8] += w * m[10];
                        }
                    }
                    if (pbake) {
                        MOD_SkinNormalCofactor(m3, gv->normal, nrm);
                        if (VectorNormalize(nrm) < 1e-5f)
                            VectorSet(nrm, 0.0f, 0.0f, 1.0f);
                        VectorCopy(pos, pbake[v].pos);
                        VectorCopy(nrm, pbake[v].nrm);
                    }
                } else {
                    VectorCopy(gv->pos, pos);
                    if (pbake) {
                        VectorCopy(gv->pos, pbake[v].pos);
                        VectorCopy(gv->normal, pbake[v].nrm);
                    }
                }
                AddPointToBounds(pos, mins, maxs);
            }
        }
        for (int k = 0; k < 3; k++) {
            float lo = mins[k], hi = maxs[k];
            float mid = 0.5f * (lo + hi);
            float sc = (hi - lo) / 65530.0f;
            if (sc < (1.0f / 64.0f))
                sc = 1.0f / 64.0f;
            df->translate[k] = mid;
            df->scale[k] = sc;
            df->bounds[0][k] = lo;
            df->bounds[1][k] = hi;
        }
        df->radius = RadiusFromBounds(mins, maxs);
    }

    for (uint32_t p = 0; p < gm->num_primitives; p++) {
        const r_gltf_primitive_t *gp = &gm->primitives[p];
        maliasmesh_t *dm = &model->meshes[p];
        if (gp->num_vertices > TESS_MAX_VERTICES || gp->num_indices > TESS_MAX_INDICES ||
            gp->num_indices < 3u || (gp->num_indices % 3u) != 0u) {
            free(baked);
            free(prim_vert_base);
            free(all_joint_mats);
            free(joint_mats);
            return Q_ERR_INVALID_FORMAT;
        }
        dm->numtris = (int)(gp->num_indices / 3u);
        dm->numindices = (int)gp->num_indices;
        dm->numverts = (int)gp->num_vertices;
        dm->numskins = 1;
        if (!MOD_AllocMesh(model, dm)) {
            free(baked);
            free(prim_vert_base);
            free(all_joint_mats);
            free(joint_mats);
            return Q_ERR(ENOMEM);
        }

        const r_gltf_material_t *gmat = (gp->material_index >= 0 &&
            (uint32_t)gp->material_index < gm->num_materials)
            ? &gm->materials[gp->material_index] : NULL;
        image_t *skin_img = NULL;
        char skin_path[MAX_QPATH] = { 0 };
        const uint32_t shash = MOD_GltfSourceHash(gm->source_path);
        const float r_lin = gmat ? Q_clipf(gmat->base_color_factor[0], 0.0f, 1.0f) : 1.0f;
        const float g_lin = gmat ? Q_clipf(gmat->base_color_factor[1], 0.0f, 1.0f) : 1.0f;
        const float b_lin = gmat ? Q_clipf(gmat->base_color_factor[2], 0.0f, 1.0f) : 1.0f;
        const float a_lin = gmat ? Q_clipf(gmat->base_color_factor[3], 0.0f, 1.0f) : 1.0f;

        if (gmat && gmat->base_color_img_idx >= 0 &&
            (uint32_t)gmat->base_color_img_idx < gm->num_embedded_images) {
            const r_gltf_embedded_image_t *ei = &gm->embedded_images[gmat->base_color_img_idx];
            if (ei->data && ei->size > 0) {
                byte *dec = NULL;
                int dw = 0, dh = 0;
                if (R_ImageCodec_DecodeMemoryMalloc(ei->data, ei->size,
                                                    MOD_GltfMimeToExt(ei->mime_type),
                                                    &dw, &dh, &dec, NULL) &&
                    dec && dw > 0 && dh > 0) {
                    if (r_lin < 0.999f || g_lin < 0.999f || b_lin < 0.999f || a_lin < 0.999f) {
                        const float sr = powf(r_lin, 1.0f / 2.2f);
                        const float sg = powf(g_lin, 1.0f / 2.2f);
                        const float sb = powf(b_lin, 1.0f / 2.2f);
                        const size_t px_cnt = (size_t)dw * (size_t)dh;
                        for (size_t px = 0; px < px_cnt; px++) {
                            dec[px * 4u + 0u] = (byte)Q_clip((int)((float)dec[px * 4u + 0u] * sr + 0.5f), 0, 255);
                            dec[px * 4u + 1u] = (byte)Q_clip((int)((float)dec[px * 4u + 1u] * sg + 0.5f), 0, 255);
                            dec[px * 4u + 2u] = (byte)Q_clip((int)((float)dec[px * 4u + 2u] * sb + 0.5f), 0, 255);
                            dec[px * 4u + 3u] = (byte)Q_clip((int)((float)dec[px * 4u + 3u] * a_lin + 0.5f), 0, 255);
                        }
                    }
                    Q_snprintf(skin_path, sizeof(skin_path), "**gltf_emb_%08x_%d_%u**",
                               shash, gmat->base_color_img_idx, p);
                    qhandle_t raw_h = GL_R_RegisterRawImage(skin_path, dw, dh, dec, IT_SKIN, IF_REPEAT);
                    if (raw_h > 0 && raw_h < MAX_RIMAGES) {
                        skin_img = &r_images[raw_h];
                    }
                    free(dec);
                }
            }
        }
        if ((!skin_img || skin_img == R_NOTEXTURE) && gmat && gmat->base_color_uri[0]) {
            MOD_ResolveGltfUriPath(gm->source_path, gmat->base_color_uri, skin_path, sizeof(skin_path));
            skin_img = IMG_Find(skin_path, IT_SKIN, IF_NONE);
        }
        if (!skin_img || skin_img == R_NOTEXTURE) {
            byte solid[4 * 4 * 4];
            const byte cr = (byte)Q_clip((int)(powf(r_lin, 1.0f / 2.2f) * 255.0f + 0.5f), 0, 255);
            const byte cg = (byte)Q_clip((int)(powf(g_lin, 1.0f / 2.2f) * 255.0f + 0.5f), 0, 255);
            const byte cb = (byte)Q_clip((int)(powf(b_lin, 1.0f / 2.2f) * 255.0f + 0.5f), 0, 255);
            const byte ca = (byte)Q_clip((int)(a_lin * 255.0f + 0.5f), 0, 255);
            for (int px = 0; px < 16; px++) {
                solid[px * 4 + 0] = cr;
                solid[px * 4 + 1] = cg;
                solid[px * 4 + 2] = cb;
                solid[px * 4 + 3] = ca;
            }
            Q_snprintf(skin_path, sizeof(skin_path), "**gltf_%08x_%02x%02x%02x%02x_%u**",
                       shash, cr, cg, cb, ca, p);
            qhandle_t raw_h = GL_R_RegisterRawImage(skin_path, 4, 4, solid, IT_SKIN, IF_REPEAT);
            if (raw_h > 0 && raw_h < MAX_RIMAGES) {
                skin_img = &r_images[raw_h];
            }
        }
        dm->skins[0] = skin_img ? skin_img : R_NOTEXTURE;
#if USE_MD5
        Q_strlcpy(dm->skinnames[0], skin_path[0] ? skin_path : model->name, sizeof(dm->skinnames[0]));
#endif
        if (gmat && skin_img && skin_img >= &r_images[R_NUM_AUTO_IMG] &&
            skin_img < &r_images[MAX_RIMAGES]) {
            char norm_path[MAX_QPATH] = { 0 };
            char orm_path[MAX_QPATH] = { 0 };
            const byte *norm_bytes = NULL, *mr_bytes = NULL;
            size_t norm_size = 0, mr_size = 0;
            const char *norm_ext = NULL, *mr_ext = NULL;
            if (gmat->normal_img_idx >= 0 && (uint32_t)gmat->normal_img_idx < gm->num_embedded_images) {
                norm_bytes = gm->embedded_images[gmat->normal_img_idx].data;
                norm_size = gm->embedded_images[gmat->normal_img_idx].size;
                norm_ext = MOD_GltfMimeToExt(gm->embedded_images[gmat->normal_img_idx].mime_type);
            } else if (gmat->normal_uri[0]) {
                MOD_ResolveGltfUriPath(gm->source_path, gmat->normal_uri, norm_path, sizeof(norm_path));
            }
            if (gmat->mr_img_idx >= 0 && (uint32_t)gmat->mr_img_idx < gm->num_embedded_images) {
                mr_bytes = gm->embedded_images[gmat->mr_img_idx].data;
                mr_size = gm->embedded_images[gmat->mr_img_idx].size;
                mr_ext = MOD_GltfMimeToExt(gm->embedded_images[gmat->mr_img_idx].mime_type);
            } else if (gmat->mr_uri[0]) {
                MOD_ResolveGltfUriPath(gm->source_path, gmat->mr_uri, orm_path, sizeof(orm_path));
            }
            GL_PBR_ApplyAuthoredMaterialEx(skin_img, gmat->roughness_factor,
                                           gmat->metallic_factor, gmat->normal_scale,
                                           norm_path[0] ? norm_path : NULL,
                                           norm_bytes, norm_size, norm_ext,
                                           orm_path[0] ? orm_path : NULL,
                                           mr_bytes, mr_size, mr_ext);
        }

        for (uint32_t v = 0; v < gp->num_vertices; v++) {
            dm->tcoords[v].st[0] = gp->vertices[v].uv[0];
            dm->tcoords[v].st[1] = gp->vertices[v].uv[1];
        }
        /* glTF 2.0 specifies CCW front-facing triangles; Quake II alias models use CW */
        for (uint32_t i = 0; i + 2u < gp->num_indices; i += 3u) {
            dm->indices[i + 0u] = (uint16_t)gp->indices[i + 0u];
            dm->indices[i + 1u] = (uint16_t)gp->indices[i + 2u];
            dm->indices[i + 2u] = (uint16_t)gp->indices[i + 1u];
        }

        for (uint32_t f = 0; f < num_frames; f++) {
            const maliasframe_t *df = &model->frames[f];
            float inv_scale[3] = { 1.0f / df->scale[0], 1.0f / df->scale[1], 1.0f / df->scale[2] };
            const gl_gltf_baked_vert_t *pbake = baked
                ? (baked + (size_t)f * total_prim_verts + prim_vert_base[p])
                : NULL;
            const float *fmats = all_joint_mats
                ? (all_joint_mats + (size_t)f * frame_jfloats)
                : joint_mats;
            if (!pbake && !all_joint_mats && joint_mats && gm->num_joints > 0 && gp->has_skinning) {
                float t = (num_frames > 1) ? ((float)f / (float)(num_frames - 1)) * anim_duration : 0.0f;
                R_Gltf_EvaluatePose(gm, 0u, t, joint_mats);
            }
            size_t base = (size_t)f * (size_t)gp->num_vertices;
            for (uint32_t v = 0; v < gp->num_vertices; v++) {
                const r_gltf_vertex_t *gv = &gp->vertices[v];
                vec3_t pos, nrm;
                if (pbake) {
                    VectorCopy(pbake[v].pos, pos);
                    VectorCopy(pbake[v].nrm, nrm);
                } else if (gp->has_skinning && fmats && gm->num_joints > 0) {
                    float m3[9] = { 0 };
                    VectorClear(pos);
                    for (int k = 0; k < 4; k++) {
                        float w = gv->weights[k];
                        if (w <= 0.0f || gv->joints[k] >= gm->num_joints)
                            continue;
                        const float *m = &fmats[(size_t)gv->joints[k] * 16u];
                        pos[0] += w * (m[0] * gv->pos[0] + m[4] * gv->pos[1] + m[8]  * gv->pos[2] + m[12]);
                        pos[1] += w * (m[1] * gv->pos[0] + m[5] * gv->pos[1] + m[9]  * gv->pos[2] + m[13]);
                        pos[2] += w * (m[2] * gv->pos[0] + m[6] * gv->pos[1] + m[10] * gv->pos[2] + m[14]);
                        m3[0] += w * m[0]; m3[1] += w * m[1]; m3[2] += w * m[2];
                        m3[3] += w * m[4]; m3[4] += w * m[5]; m3[5] += w * m[6];
                        m3[6] += w * m[8]; m3[7] += w * m[9]; m3[8] += w * m[10];
                    }
                    MOD_SkinNormalCofactor(m3, gv->normal, nrm);
                    if (VectorNormalize(nrm) < 1e-5f)
                        VectorSet(nrm, 0.0f, 0.0f, 1.0f);
                } else {
                    VectorCopy(gv->pos, pos);
                    VectorCopy(gv->normal, nrm);
                }
                maliasvert_t *dv = &dm->verts[base + v];
                for (int k = 0; k < 3; k++) {
                    float q = Q_clipf((pos[k] - df->translate[k]) * inv_scale[k], -32767.0f, 32767.0f);
                    dv->pos[k] = (int16_t)lroundf(q);
                }
                float lat = acosf(Q_clipf(nrm[2], -1.0f, 1.0f));
                float lng = atan2f(nrm[1], nrm[0]);
                dv->norm[0] = (uint8_t)((int)(lat * (255.0f / (2.0f * M_PIf))) & 255);
                dv->norm[1] = (uint8_t)((int)(lng * (255.0f / (2.0f * M_PIf))) & 255);
            }
        }
    }

    free(baked);
    free(prim_vert_base);
    free(all_joint_mats);
    free(joint_mats);
    return Q_ERR_SUCCESS;
}

static void MOD_ApplyLoadTimeSubdivision(model_t *model)
{
    int req_level = R_ModelSubdiv_GetLevel();
    if (!model || model->type != MOD_ALIAS || req_level <= 0 ||
        model->numframes <= 0 || model->nummeshes <= 0) {
        return;
    }
    const float crease_deg = R_ModelSubdiv_GetCreaseDegrees();

    for (int m = 0; m < model->nummeshes; m++) {
        maliasmesh_t *mesh = &model->meshes[m];
        if (!mesh->verts || !mesh->tcoords || !mesh->indices ||
            mesh->numverts < 3 || mesh->numindices < 3 || (mesh->numindices % 3) != 0) {
            continue;
        }
        int level = req_level;
        while (level > 0) {
            uint64_t est_tris = (uint64_t)(mesh->numindices / 3) << (2 * level);
            uint64_t est_verts = (uint64_t)mesh->numverts + est_tris * 3ULL;
            if (est_tris * 3ULL <= TESS_MAX_INDICES && est_verts <= TESS_MAX_VERTICES &&
                est_verts <= UINT16_MAX) {
                break;
            }
            level--;
        }
        if (level <= 0)
            continue;

        const size_t total_in_verts = (size_t)model->numframes * (size_t)mesh->numverts;
        r_subdiv_vertex_t *in_frames = malloc(total_in_verts * sizeof(*in_frames));
        uint32_t *in_i = malloc((size_t)mesh->numindices * sizeof(*in_i));
        if (!in_frames || !in_i) {
            free(in_frames);
            free(in_i);
            continue;
        }
        for (int i = 0; i < mesh->numindices; i++) {
            in_i[i] = (uint32_t)mesh->indices[i];
        }
        for (int f = 0; f < model->numframes; f++) {
            const maliasframe_t *df = &model->frames[f];
            size_t base = (size_t)f * (size_t)mesh->numverts;
            for (int v = 0; v < mesh->numverts; v++) {
                const maliasvert_t *sv = &mesh->verts[base + (size_t)v];
                r_subdiv_vertex_t *dv = &in_frames[base + (size_t)v];
                memset(dv, 0, sizeof(*dv));
                for (int k = 0; k < 3; k++) {
                    dv->pos[k] = df->translate[k] + (float)sv->pos[k] * df->scale[k];
                }
                float lat = (float)sv->norm[0] * (2.0f * M_PIf / 255.0f);
                float lng = (float)sv->norm[1] * (2.0f * M_PIf / 255.0f);
                dv->normal[0] = sinf(lat) * cosf(lng);
                dv->normal[1] = sinf(lat) * sinf(lng);
                dv->normal[2] = cosf(lat);
                dv->uv[0] = mesh->tcoords[v].st[0];
                dv->uv[1] = mesh->tcoords[v].st[1];
            }
        }

        r_subdiv_vertex_t *out_frames = NULL;
        uint32_t *out_idx = NULL;
        uint32_t out_nv = 0, out_ni = 0;
        if (!R_ModelSubdiv_ApplyMultiFrame(in_frames, (uint32_t)model->numframes,
                                           (uint32_t)mesh->numverts, in_i,
                                           (uint32_t)mesh->numindices, level, crease_deg,
                                           false, &out_frames, &out_nv, &out_idx, &out_ni) ||
            out_nv > TESS_MAX_VERTICES || out_ni > TESS_MAX_INDICES || out_nv > UINT16_MAX) {
            free(out_frames);
            free(out_idx);
            free(in_frames);
            free(in_i);
            continue;
        }

        memhunk_t *vhunk = gl_static.use_gpu_lerp ? &temp_hunk[0] : &model->hunk;
        memhunk_t *ihunk = gl_static.use_gpu_lerp ? &temp_hunk[1] : &model->hunk;
        const size_t vmark = vhunk->cursize;
        const size_t imark = ihunk->cursize;
        maliasvert_t *new_verts = MOD_GpuMalloc(sizeof(maliasvert_t) * out_nv * (size_t)model->numframes);
        maliastc_t *new_tcoords = MOD_GpuMalloc(sizeof(maliastc_t) * out_nv);
        uint16_t *new_indices = MOD_GpuMallocIndices(sizeof(uint16_t) * out_ni);
        if (!new_verts || !new_tcoords || !new_indices) {
            vhunk->cursize = vmark;
            ihunk->cursize = imark;
            free(out_frames);
            free(out_idx);
            free(in_frames);
            free(in_i);
            continue;
        }

        for (uint32_t v = 0; v < out_nv; v++) {
            new_tcoords[v].st[0] = out_frames[v].uv[0];
            new_tcoords[v].st[1] = out_frames[v].uv[1];
        }
        for (uint32_t i = 0; i < out_ni; i++) {
            new_indices[i] = (uint16_t)out_idx[i];
        }

        /* Note: model->frames[f].bounds and radius remain untouched (base-vertex bounds isolation) */
        for (int f = 0; f < model->numframes; f++) {
            const maliasframe_t *df = &model->frames[f];
            float inv_scale[3] = {
                df->scale[0] > 1e-8f ? (1.0f / df->scale[0]) : 1.0f,
                df->scale[1] > 1e-8f ? (1.0f / df->scale[1]) : 1.0f,
                df->scale[2] > 1e-8f ? (1.0f / df->scale[2]) : 1.0f
            };
            size_t dst_base = (size_t)f * (size_t)out_nv;
            for (uint32_t v = 0; v < out_nv; v++) {
                maliasvert_t *dv = &new_verts[dst_base + v];
                const r_subdiv_vertex_t *sv = &out_frames[dst_base + v];
                for (int k = 0; k < 3; k++) {
                    float q = Q_clipf((sv->pos[k] - df->translate[k]) * inv_scale[k], -32767.0f, 32767.0f);
                    dv->pos[k] = (int16_t)lroundf(q);
                }
                float lat = acosf(Q_clipf(sv->normal[2], -1.0f, 1.0f));
                float lng = atan2f(sv->normal[1], sv->normal[0]);
                dv->norm[0] = (uint8_t)((int)(lat * (255.0f / (2.0f * M_PIf))) & 255);
                dv->norm[1] = (uint8_t)((int)(lng * (255.0f / (2.0f * M_PIf))) & 255);
            }
        }

        mesh->verts = new_verts;
        mesh->tcoords = new_tcoords;
        mesh->indices = new_indices;
        mesh->numverts = (int)out_nv;
        mesh->numindices = (int)out_ni;
        mesh->numtris = (int)(out_ni / 3u);

        free(out_frames);
        free(out_idx);
        free(in_frames);
        free(in_i);
    }
}

static int MOD_LoadMDX(model_t *model, const void *rawdata, size_t length)
{
    mdx_baked_t baked;
    int ret = MDX_BakeFromBuffer(model->name, rawdata, length, &baked);
    if (ret < 0)
        return ret;

    MOD_HunkBeginSized(model, length);

    model->type = MOD_ALIAS;
    model->numframes = (int)baked.num_frames;
    model->nummeshes = (int)baked.num_subobjects;
    model->meshes = MOD_CpuMalloc(sizeof(model->meshes[0]) * baked.num_subobjects);
    model->frames = MOD_CpuMalloc(sizeof(model->frames[0]) * baked.num_frames);
    if (!model->meshes || !model->frames) {
        MDX_FreeBaked(&baked);
        return Q_ERR(ENOMEM);
    }

    for (uint32_t f = 0; f < baked.num_frames; f++) {
        maliasframe_t *df = &model->frames[f];
        const mdx_baked_frame_t *sf = &baked.frames[f];
        VectorCopy(sf->scale, df->scale);
        VectorCopy(sf->translate, df->translate);
        VectorCopy(sf->mins, df->bounds[0]);
        VectorCopy(sf->maxs, df->bounds[1]);
        df->radius = sf->radius;
    }

    // Resolve embedded skins once and share across non-empty subobjects
    image_t *loaded_skins[MDX_MAX_SKINS] = { NULL };
    for (uint32_t s = 0; s < baked.num_skins; s++) {
        loaded_skins[s] = IMG_Find(baked.skin_names[s], IT_SKIN, IF_NONE);
    }

    for (uint32_t m = 0; m < baked.num_subobjects; m++) {
        const mdx_baked_mesh_t *sm = &baked.meshes[m];
        maliasmesh_t *dm = &model->meshes[m];

        if (sm->num_tris == 0u || sm->num_verts == 0u) {
            continue;
        }

        if (sm->num_verts > TESS_MAX_VERTICES || sm->num_tris > TESS_MAX_INDICES / 3u) {
            Com_SetLastError("MDX subobject exceeds renderer tessellation limits");
            MDX_FreeBaked(&baked);
            return Q_ERR_INVALID_FORMAT;
        }

        dm->numtris = (int)sm->num_tris;
        dm->numindices = (int)(sm->num_tris * 3u);
        dm->numverts = (int)sm->num_verts;
        dm->numskins = (int)baked.num_skins;
        if (!MOD_AllocMesh(model, dm)) {
            MDX_FreeBaked(&baked);
            return Q_ERR(ENOMEM);
        }

        for (uint32_t s = 0; s < baked.num_skins; s++) {
#if USE_MD5
            Q_strlcpy(dm->skinnames[s], baked.skin_names[s], sizeof(dm->skinnames[s]));
#endif
            dm->skins[s] = loaded_skins[s];
        }

        for (uint32_t v = 0; v < sm->num_verts; v++) {
            dm->tcoords[v].st[0] = sm->tcoords[v][0];
            dm->tcoords[v].st[1] = sm->tcoords[v][1];
        }

        memcpy(dm->indices, sm->indices, (size_t)dm->numindices * sizeof(uint16_t));

        for (uint32_t f = 0; f < baked.num_frames; f++) {
            size_t base = (size_t)f * (size_t)sm->num_verts;
            for (uint32_t v = 0; v < sm->num_verts; v++) {
                const dmdxtrivertx_t *sv = &sm->frame_verts[base + v];
                maliasvert_t *dv = &dm->verts[base + v];
                dv->pos[0] = sv->v[0];
                dv->pos[1] = sv->v[1];
                dv->pos[2] = sv->v[2];
                if (sv->lightnormalindex >= NUMVERTEXNORMALS) {
                    dv->norm[0] = 0;
                    dv->norm[1] = 0;
                } else {
                    dv->norm[0] = gl_static.latlngtab[sv->lightnormalindex][0];
                    dv->norm[1] = gl_static.latlngtab[sv->lightnormalindex][1];
                }
            }
        }
    }

    MDX_FreeBaked(&baked);
    return Q_ERR_SUCCESS;
}

static int MOD_LoadSiNModel(model_t *model, const void *rawdata, size_t length)
{
    sin_baked_model_t *baked = NULL;
    if (!Sin_LoadBakedModelFromMemory(s_skm_load_path[0] ? s_skm_load_path : model->name,
                                      (const byte *)rawdata, length, &baked) || !baked) {
        Com_SetLastError("Invalid SiN SDEF/SBM model");
        return Q_ERR_INVALID_FORMAT;
    }

    MOD_HunkBegin(model);

    model->type = MOD_ALIAS;
    model->numframes = baked->num_frames;
    model->nummeshes = baked->num_groups;
    model->meshes = MOD_CpuMalloc(sizeof(model->meshes[0]) * (size_t)baked->num_groups);
    model->frames = MOD_CpuMalloc(sizeof(model->frames[0]) * (size_t)baked->num_frames);
    if (!model->meshes || !model->frames) {
        Sin_FreeBakedModel(baked);
        return Q_ERR(ENOMEM);
    }

    for (int f = 0; f < baked->num_frames; f++) {
        maliasframe_t *df = &model->frames[f];
        for (int k = 0; k < 3; k++) {
            float lo = baked->frames[f].mins[k];
            float hi = baked->frames[f].maxs[k];
            float mid = 0.5f * (lo + hi);
            float span = hi - lo;
            float sc = span / 65530.0f;
            if (sc < (1.0f / 64.0f))
                sc = 1.0f / 64.0f;
            df->translate[k] = mid;
            df->scale[k] = sc;
            df->bounds[0][k] = lo;
            df->bounds[1][k] = hi;
        }
        df->radius = baked->frames[f].radius;
    }

    image_t **resolved_skins = NULL;
    if (baked->num_skins > 0) {
        resolved_skins = Z_Malloc(sizeof(resolved_skins[0]) * (size_t)baked->num_skins);
        for (int s = 0; s < baked->num_skins; s++)
            resolved_skins[s] = IMG_Find(baked->skins[s].path, IT_SKIN, IF_NONE);
    }

    for (int m = 0; m < baked->num_groups; m++) {
        const sin_baked_mesh_t *sm = &baked->groups[m];
        maliasmesh_t *dm = &model->meshes[m];

        if (sm->num_verts > TESS_MAX_VERTICES || sm->num_tris > TESS_MAX_INDICES / 3) {
            Com_SetLastError("SiN SBM mesh exceeds renderer tessellation limits");
            Z_Free(resolved_skins);
            Sin_FreeBakedModel(baked);
            return Q_ERR_INVALID_FORMAT;
        }

        dm->numtris = sm->num_tris;
        dm->numindices = sm->num_indices;
        dm->numverts = sm->num_verts;
        dm->numskins = baked->num_skins;
        if (!MOD_AllocMesh(model, dm)) {
            Z_Free(resolved_skins);
            Sin_FreeBakedModel(baked);
            return Q_ERR(ENOMEM);
        }

        for (int s = 0; s < baked->num_skins; s++) {
#if USE_MD5
            Q_strlcpy(dm->skinnames[s], baked->skins[s].path, sizeof(dm->skinnames[s]));
#endif
            dm->skins[s] = resolved_skins[s];
        }

        for (int v = 0; v < sm->num_verts; v++) {
            dm->tcoords[v].st[0] = sm->texcoords[v * 2 + 0];
            dm->tcoords[v].st[1] = sm->texcoords[v * 2 + 1];
        }

        for (int i = 0; i < sm->num_indices; i++) {
            dm->indices[i] = sm->indices[i];
        }

        for (int f = 0; f < baked->num_frames; f++) {
            const maliasframe_t *df = &model->frames[f];
            float inv_scale[3] = {
                1.0f / df->scale[0],
                1.0f / df->scale[1],
                1.0f / df->scale[2]
            };
            size_t base = (size_t)f * (size_t)sm->num_verts;
            for (int v = 0; v < sm->num_verts; v++) {
                maliasvert_t *dv = &dm->verts[base + (size_t)v];
                vec3_t p, n;
                Sin_EvaluateVertex(baked, f, sm->vert_map[v], p, n);
                for (int k = 0; k < 3; k++) {
                    float q = (p[k] - df->translate[k]) * inv_scale[k];
                    if (q < -32767.0f) q = -32767.0f;
                    if (q >  32767.0f) q =  32767.0f;
                    dv->pos[k] = (int16_t)lroundf(q);
                }
                float lat = acosf(Q_clipf(n[2], -1.0f, 1.0f));
                float lng = atan2f(n[1], n[0]);
                dv->norm[0] = (uint8_t)((int)(lat * (255.0f / (2.0f * M_PIf))) & 255);
                dv->norm[1] = (uint8_t)((int)(lng * (255.0f / (2.0f * M_PIf))) & 255);
            }
        }
    }

    Z_Free(resolved_skins);
    Sin_FreeBakedModel(baked);
    return Q_ERR_SUCCESS;
}

static int MOD_LoadSiNSprite(model_t *model, const void *rawdata, size_t length)
{
    sin_sprite_data_t spr;
    if (!Sin_ParseSpriteText((const byte *)rawdata, length, &spr) || spr.num_frames < 1) {
        Com_SetLastError("Invalid SiN SPRT sprite");
        return Q_ERR_INVALID_FORMAT;
    }

    model->type = MOD_SPRITE;
    model->spriteframes = R_Malloc(sizeof(model->spriteframes[0]) * (size_t)spr.num_frames);
    model->numframes = spr.num_frames;

    for (int i = 0; i < spr.num_frames; i++) {
        mspriteframe_t *df = &model->spriteframes[i];
        image_t *img = IMG_Find(spr.frames[i], IT_SPRITE, IF_NONE);
        df->image = img ? img : R_NOTEXTURE;
        int w = (img && img->width > 0) ? (int)lroundf((float)img->width * spr.scale) : 32;
        int h = (img && img->height > 0) ? (int)lroundf((float)img->height * spr.scale) : 32;
        if (w < 1) w = 1;
        if (h < 1) h = 1;
        df->width = w;
        df->height = h;
        df->origin_x = w / 2;
        df->origin_y = h / 2;
    }

    return Q_ERR_SUCCESS;
}

static int MOD_LoadFM(model_t *model, const void *rawdata, size_t length)
{
    h2_baked_fm_t baked;
    int ret = H2_BakeFM(rawdata, length, &baked);
    if (ret < 0)
        return ret;

    if (baked.num_frames < 1 || baked.num_meshes < 1) {
        H2_FreeBakedFM(&baked);
        model->type = MOD_EMPTY;
        return Q_ERR_SUCCESS;
    }

    MOD_HunkBeginSized(model, length);

    model->type = MOD_ALIAS;
    model->numframes = (int)baked.num_frames;
    model->nummeshes = (int)baked.num_meshes;
    model->meshes = MOD_CpuMalloc(sizeof(model->meshes[0]) * baked.num_meshes);
    model->frames = MOD_CpuMalloc(sizeof(model->frames[0]) * baked.num_frames);
    if (!model->meshes || !model->frames) {
        H2_FreeBakedFM(&baked);
        return Q_ERR(ENOMEM);
    }

    for (uint32_t f = 0; f < baked.num_frames; f++) {
        maliasframe_t *df = &model->frames[f];
        for (int k = 0; k < 3; k++) {
            float lo = baked.frames[f].bounds[0][k];
            float hi = baked.frames[f].bounds[1][k];
            float mid = 0.5f * (lo + hi);
            float span = hi - lo;
            float sc = span / 65530.0f;
            if (sc < (1.0f / 64.0f))
                sc = 1.0f / 64.0f;
            df->translate[k] = mid;
            df->scale[k] = sc;
            df->bounds[0][k] = lo;
            df->bounds[1][k] = hi;
        }
        df->radius = baked.frames[f].radius;
    }

    image_t **resolved_fm_skins = NULL;
    if (baked.num_skins > 0) {
        resolved_fm_skins = Z_Malloc(sizeof(resolved_fm_skins[0]) * (size_t)baked.num_skins);
        for (uint32_t s = 0; s < baked.num_skins; s++) {
            const char *sname = baked.skins[s];
            while (*sname == '/' || *sname == '\\')
                sname++;
            resolved_fm_skins[s] = sname[0] ? IMG_Find(sname, IT_SKIN, IF_NONE) : R_NOTEXTURE;
        }
    }

    for (uint32_t m = 0; m < baked.num_meshes; m++) {
        const h2_fm_baked_mesh_t *sm = &baked.meshes[m];
        maliasmesh_t *dm = &model->meshes[m];

        if (sm->num_tris == 0 || sm->num_verts == 0 || sm->num_indices < 3) {
            dm->numtris = 0;
            dm->numindices = 0;
            dm->numverts = 0;
            dm->numskins = 0;
            continue;
        }

        if (sm->num_verts > TESS_MAX_VERTICES || sm->num_tris > TESS_MAX_INDICES / 3) {
            Com_SetLastError("FM mesh exceeds renderer tessellation limits");
            Z_Free(resolved_fm_skins);
            H2_FreeBakedFM(&baked);
            return Q_ERR_INVALID_FORMAT;
        }

        dm->numtris = (int)sm->num_tris;
        dm->numindices = (int)sm->num_indices;
        dm->numverts = (int)sm->num_verts;
        dm->numskins = (int)baked.num_skins;
        if (!MOD_AllocMesh(model, dm)) {
            Z_Free(resolved_fm_skins);
            H2_FreeBakedFM(&baked);
            return Q_ERR(ENOMEM);
        }

        for (uint32_t s = 0; s < baked.num_skins; s++) {
#if USE_MD5
            const char *sname = baked.skins[s];
            while (*sname == '/' || *sname == '\\')
                sname++;
            Q_strlcpy(dm->skinnames[s], sname, sizeof(dm->skinnames[s]));
#endif
            dm->skins[s] = resolved_fm_skins[s];
        }

        for (uint32_t v = 0; v < sm->num_verts; v++) {
            dm->tcoords[v].st[0] = sm->tcoords[v][0];
            dm->tcoords[v].st[1] = sm->tcoords[v][1];
        }

        for (uint32_t i = 0; i < sm->num_indices; i++) {
            dm->indices[i] = sm->indices[i];
        }

        for (uint32_t f = 0; f < baked.num_frames; f++) {
            const maliasframe_t *df = &model->frames[f];
            float inv_scale[3] = {
                1.0f / df->scale[0],
                1.0f / df->scale[1],
                1.0f / df->scale[2]
            };
            size_t base = (size_t)f * (size_t)sm->num_verts;
            for (uint32_t v = 0; v < sm->num_verts; v++) {
                maliasvert_t *dv = &dm->verts[base + v];
                const float *p = sm->positions[base + v];
                const float *n = sm->normals[base + v];
                for (int k = 0; k < 3; k++) {
                    float q = (p[k] - df->translate[k]) * inv_scale[k];
                    if (q < -32767.0f) q = -32767.0f;
                    if (q >  32767.0f) q =  32767.0f;
                    dv->pos[k] = (int16_t)lroundf(q);
                }
                float lat = acosf(Q_clipf(n[2], -1.0f, 1.0f));
                float lng = atan2f(n[1], n[0]);
                dv->norm[0] = (uint8_t)((int)(lat * (255.0f / (2.0f * M_PIf))) & 255);
                dv->norm[1] = (uint8_t)((int)(lng * (255.0f / (2.0f * M_PIf))) & 255);
            }
        }
    }

    Z_Free(resolved_fm_skins);
    H2_FreeBakedFM(&baked);
    return Q_ERR_SUCCESS;
}

static int MOD_LoadDKM(model_t *model, const void *rawdata, size_t length)
{
    dkm_baked_t baked;
    int ret = DKM_LoadBaked(model->name, rawdata, length, &baked);
    if (ret < 0)
        return ret;

    MOD_HunkBeginSized(model, length);

    model->type = MOD_ALIAS;
    model->numframes = (int)baked.num_frames;
    model->nummeshes = (int)baked.num_meshes;
    model->meshes = MOD_CpuMalloc(sizeof(model->meshes[0]) * baked.num_meshes);
    model->frames = MOD_CpuMalloc(sizeof(model->frames[0]) * baked.num_frames);
    if (!model->meshes || !model->frames) {
        DKM_FreeBaked(&baked);
        return Q_ERR(ENOMEM);
    }

    for (uint32_t f = 0; f < baked.num_frames; f++) {
        maliasframe_t *df = &model->frames[f];
        for (int k = 0; k < 3; k++) {
            float lo = baked.frame_mins[f][k];
            float hi = baked.frame_maxs[f][k];
            float mid = 0.5f * (lo + hi);
            float span = hi - lo;
            float sc = span / 65530.0f;
            if (sc < (1.0f / 64.0f))
                sc = 1.0f / 64.0f;
            df->translate[k] = mid;
            df->scale[k] = sc;
            df->bounds[0][k] = lo;
            df->bounds[1][k] = hi;
        }
        df->radius = baked.frame_radius[f];
    }

    for (uint32_t m = 0; m < baked.num_meshes; m++) {
        const dkm_baked_mesh_t *sm = &baked.meshes[m];
        maliasmesh_t *dm = &model->meshes[m];

        if (sm->num_verts > TESS_MAX_VERTICES || sm->num_tris > TESS_MAX_INDICES / 3) {
            Com_SetLastError("DKM mesh exceeds renderer tessellation limits");
            DKM_FreeBaked(&baked);
            return Q_ERR_INVALID_FORMAT;
        }

        dm->numtris = (int)sm->num_tris;
        dm->numindices = (int)(sm->num_tris * 3u);
        dm->numverts = (int)sm->num_verts;
        dm->numskins = (int)sm->num_skins;
        if (!MOD_AllocMesh(model, dm)) {
            DKM_FreeBaked(&baked);
            return Q_ERR(ENOMEM);
        }

        for (uint32_t s = 0; s < sm->num_skins; s++) {
#if USE_MD5
            Q_strlcpy(dm->skinnames[s], sm->skin_names[s], sizeof(dm->skinnames[s]));
#endif
            dm->skins[s] = sm->skin_names[s][0]
                ? IMG_Find(sm->skin_names[s], IT_SKIN, IF_NONE)
                : R_NOTEXTURE;
        }

        for (uint32_t v = 0; v < sm->num_verts; v++) {
            dm->tcoords[v].st[0] = sm->tcoords[v][0];
            dm->tcoords[v].st[1] = sm->tcoords[v][1];
        }

        for (uint32_t i = 0; i < sm->num_tris * 3u; i++) {
            dm->indices[i] = (uint16_t)sm->indices[i];
        }

        for (uint32_t f = 0; f < baked.num_frames; f++) {
            const maliasframe_t *df = &model->frames[f];
            float inv_scale[3] = {
                1.0f / df->scale[0],
                1.0f / df->scale[1],
                1.0f / df->scale[2]
            };
            size_t base = (size_t)f * (size_t)sm->num_verts;
            for (uint32_t v = 0; v < sm->num_verts; v++) {
                maliasvert_t *dv = &dm->verts[base + v];
                const float *p = sm->positions[base + v];
                const float *n = sm->normals[base + v];
                for (int k = 0; k < 3; k++) {
                    float q = (p[k] - df->translate[k]) * inv_scale[k];
                    if (q < -32767.0f) q = -32767.0f;
                    if (q >  32767.0f) q =  32767.0f;
                    dv->pos[k] = (int16_t)lroundf(q);
                }
                float lat = acosf(Q_clipf(n[2], -1.0f, 1.0f));
                float lng = atan2f(n[1], n[0]);
                dv->norm[0] = (uint8_t)((int)(lat * (255.0f / (2.0f * M_PIf))) & 255);
                dv->norm[1] = (uint8_t)((int)(lng * (255.0f / (2.0f * M_PIf))) & 255);
            }
        }
    }

    DKM_FreeBaked(&baked);
    return Q_ERR_SUCCESS;
}

static int MOD_BuildAnoxAlias(model_t *model, anox_baked_model_t *baked)
{
    MOD_HunkBegin(model);

    model->type = MOD_ALIAS;
    model->numframes = (int)baked->num_frames;
    model->nummeshes = (int)baked->num_meshes;
    model->meshes = MOD_CpuMalloc(sizeof(model->meshes[0]) * baked->num_meshes);
    model->frames = MOD_CpuMalloc(sizeof(model->frames[0]) * baked->num_frames);
    if (!model->meshes || !model->frames) {
        return Q_ERR(ENOMEM);
    }

    for (uint32_t f = 0; f < baked->num_frames; f++) {
        maliasframe_t *df = &model->frames[f];
        for (int k = 0; k < 3; k++) {
            float lo = baked->frame_mins[f][k];
            float hi = baked->frame_maxs[f][k];
            float mid = 0.5f * (lo + hi);
            float span = hi - lo;
            float sc = span / 65530.0f;
            if (sc < (1.0f / 64.0f))
                sc = 1.0f / 64.0f;
            df->translate[k] = mid;
            df->scale[k] = sc;
            df->bounds[0][k] = lo;
            df->bounds[1][k] = hi;
        }
        df->radius = baked->frame_radius[f];
    }

    for (uint32_t m = 0; m < baked->num_meshes; m++) {
        const anox_baked_mesh_t *sm = &baked->meshes[m];
        maliasmesh_t *dm = &model->meshes[m];

        if (sm->num_verts > TESS_MAX_VERTICES || sm->num_tris > TESS_MAX_INDICES / 3) {
            Com_SetLastError("Anachronox model mesh exceeds renderer tessellation limits");
            return Q_ERR_INVALID_FORMAT;
        }

        dm->numtris = (int)sm->num_tris;
        dm->numindices = (int)(sm->num_tris * 3u);
        dm->numverts = (int)sm->num_verts;
        dm->numskins = (int)sm->num_skins;
        if (!MOD_AllocMesh(model, dm)) {
            return Q_ERR(ENOMEM);
        }

        for (uint32_t s = 0; s < sm->num_skins; s++) {
#if USE_MD5
            Q_strlcpy(dm->skinnames[s], sm->skin_names[s], sizeof(dm->skinnames[s]));
#endif
            dm->skins[s] = sm->skin_names[s][0]
                ? IMG_Find(sm->skin_names[s], IT_SKIN, IF_NONE)
                : R_NOTEXTURE;
        }

        for (uint32_t v = 0; v < sm->num_verts; v++) {
            dm->tcoords[v].st[0] = sm->tcoords[v][0];
            dm->tcoords[v].st[1] = sm->tcoords[v][1];
        }

        for (uint32_t i = 0; i < sm->num_tris * 3u; i++) {
            dm->indices[i] = (uint16_t)sm->indices[i];
        }

        for (uint32_t f = 0; f < baked->num_frames; f++) {
            const maliasframe_t *df = &model->frames[f];
            float inv_scale[3] = {
                1.0f / df->scale[0],
                1.0f / df->scale[1],
                1.0f / df->scale[2]
            };
            size_t base = (size_t)f * (size_t)sm->num_verts;
            for (uint32_t v = 0; v < sm->num_verts; v++) {
                maliasvert_t *dv = &dm->verts[base + v];
                const float *p = sm->positions[base + v];
                const float *n = sm->normals[base + v];
                for (int k = 0; k < 3; k++) {
                    float q = (p[k] - df->translate[k]) * inv_scale[k];
                    if (q < -32767.0f) q = -32767.0f;
                    if (q >  32767.0f) q =  32767.0f;
                    dv->pos[k] = (int16_t)lroundf(q);
                }
                float lat = acosf(Q_clipf(n[2], -1.0f, 1.0f));
                float lng = atan2f(n[1], n[0]);
                dv->norm[0] = (uint8_t)((int)(lat * (255.0f / (2.0f * M_PIf))) & 255);
                dv->norm[1] = (uint8_t)((int)(lng * (255.0f / (2.0f * M_PIf))) & 255);
            }
        }
    }

    return Q_ERR_SUCCESS;
}

static int MOD_LoadAnoxMD2(model_t *model, const void *rawdata, size_t length)
{
    anox_baked_model_t baked;
    int ret = Anox_LoadMD2Baked(model->name, rawdata, length, &baked);
    if (ret < 0)
        return ret;
    ret = MOD_BuildAnoxAlias(model, &baked);
    Anox_FreeBakedModel(&baked);
    return ret;
}

static int MOD_LoadAnoxMDA(model_t *model, const void *rawdata, size_t length)
{
    anox_baked_model_t baked;
    int ret = Anox_LoadMDABaked(model->name, rawdata, length, &baked);
    if (ret < 0)
        return ret;
    ret = MOD_BuildAnoxAlias(model, &baked);
    Anox_FreeBakedModel(&baked);
    return ret;
}

static int MOD_LoadGHB(model_t *model, const void *rawdata, size_t length)
{
    sof_baked_ghb_t baked;
    int ret = SoF_BakeGHB(rawdata, length, model->name, &baked);
    if (ret < 0)
        return ret;
    if (!baked.num_meshes || !baked.num_frames) {
        SoF_FreeBakedGHB(&baked);
        return Q_ERR_INVALID_FORMAT;
    }

    size_t est_bytes = sizeof(model->meshes[0]) * baked.num_meshes +
                       sizeof(model->frames[0]) * baked.num_frames + 4096u;
    for (uint32_t m = 0; m < baked.num_meshes; m++) {
        const sof_ghb_mesh_t *sm = &baked.meshes[m];
        est_bytes += (size_t)sm->num_verts * (size_t)baked.num_frames * sizeof(maliasvert_t);
        est_bytes += (size_t)sm->num_verts * sizeof(maliastc_t);
        est_bytes += (size_t)sm->num_indices * sizeof(QGL_INDEX_TYPE);
        est_bytes += 512u;
    }
    MOD_HunkBeginSized(model, est_bytes > length ? est_bytes : length);

    model->type = MOD_ALIAS;
    model->numframes = (int)baked.num_frames;
    model->nummeshes = (int)baked.num_meshes;
    model->meshes = MOD_CpuMalloc(sizeof(model->meshes[0]) * baked.num_meshes);
    model->frames = MOD_CpuMalloc(sizeof(model->frames[0]) * baked.num_frames);
    if (!model->meshes || !model->frames) {
        SoF_FreeBakedGHB(&baked);
        return Q_ERR(ENOMEM);
    }

    for (uint32_t f = 0; f < baked.num_frames; f++) {
        maliasframe_t *df = &model->frames[f];
        const float *fmin = baked.frame_mins ? baked.frame_mins[f] : baked.mins;
        const float *fmax = baked.frame_maxs ? baked.frame_maxs[f] : baked.maxs;
        for (int k = 0; k < 3; k++) {
            float lo = fmin[k];
            float hi = fmax[k];
            float mid = 0.5f * (lo + hi);
            float span = hi - lo;
            float sc = span / 65530.0f;
            if (sc < (1.0f / 2048.0f))
                sc = 1.0f / 2048.0f;
            df->translate[k] = mid;
            df->scale[k] = sc;
            df->bounds[0][k] = lo;
            df->bounds[1][k] = hi;
        }
        df->radius = baked.frame_radius ? baked.frame_radius[f] : baked.radius;
    }

    for (uint32_t m = 0; m < baked.num_meshes; m++) {
        const sof_ghb_mesh_t *sm = &baked.meshes[m];
        maliasmesh_t *dm = &model->meshes[m];

        if (sm->num_verts > TESS_MAX_VERTICES || sm->num_indices > TESS_MAX_INDICES ||
            sm->num_indices < 3 || (sm->num_indices % 3u) != 0) {
            SoF_FreeBakedGHB(&baked);
            return Q_ERR_INVALID_FORMAT;
        }

        dm->numtris = (int)(sm->num_indices / 3u);
        dm->numindices = (int)sm->num_indices;
        dm->numverts = (int)sm->num_verts;
        dm->numskins = 1;
        if (!MOD_AllocMesh(model, dm)) {
            SoF_FreeBakedGHB(&baked);
            return Q_ERR(ENOMEM);
        }

        const char *skin_path = sm->skin[0] ? sm->skin : "ghoul/comskin/default.tga";
#if USE_MD5
        Q_strlcpy(dm->skinnames[0], skin_path, sizeof(dm->skinnames[0]));
#endif
        dm->skins[0] = IMG_Find(skin_path, IT_SKIN, IF_NONE);

        for (uint32_t v = 0; v < sm->num_verts; v++) {
            dm->tcoords[v].st[0] = sm->tcoords[v][0];
            dm->tcoords[v].st[1] = sm->tcoords[v][1];
        }

        for (uint32_t i = 0; i < sm->num_indices; i++)
            dm->indices[i] = sm->indices[i];

        for (uint32_t f = 0; f < baked.num_frames; f++) {
            const maliasframe_t *df = &model->frames[f];
            float inv_scale[3] = {
                1.0f / df->scale[0],
                1.0f / df->scale[1],
                1.0f / df->scale[2]
            };
            size_t base = (size_t)f * (size_t)sm->num_verts;
            for (uint32_t v = 0; v < sm->num_verts; v++) {
                maliasvert_t *dv = &dm->verts[base + v];
                const float *p = sm->positions[base + v];
                const float *n = sm->normals[base + v];
                for (int k = 0; k < 3; k++) {
                    float q = (p[k] - df->translate[k]) * inv_scale[k];
                    if (q < -32767.0f) q = -32767.0f;
                    if (q >  32767.0f) q =  32767.0f;
                    dv->pos[k] = (int16_t)lroundf(q);
                }
                float lat = acosf(Q_clipf(n[2], -1.0f, 1.0f));
                float lng = atan2f(n[1], n[0]);
                dv->norm[0] = (uint8_t)((int)(lat * (255.0f / (2.0f * M_PIf))) & 255);
                dv->norm[1] = (uint8_t)((int)(lng * (255.0f / (2.0f * M_PIf))) & 255);
            }
        }
    }

    SoF_FreeBakedGHB(&baked);
    return Q_ERR_SUCCESS;
}
static int MOD_BuildQ1Alias(model_t *model, q1_baked_alias_t *baked)
{
    MOD_HunkBegin(model);

    model->type = MOD_ALIAS;
    model->numframes = (int)baked->num_frames;
    model->nummeshes = (int)baked->num_meshes;
    model->meshes = MOD_CpuMalloc(sizeof(model->meshes[0]) * baked->num_meshes);
    model->frames = MOD_CpuMalloc(sizeof(model->frames[0]) * baked->num_frames);
    if (!model->meshes || !model->frames) {
        return Q_ERR(ENOMEM);
    }

    for (uint32_t f = 0; f < baked->num_frames; f++) {
        maliasframe_t *df = &model->frames[f];
        for (int k = 0; k < 3; k++) {
            float lo = baked->frame_mins[f][k];
            float hi = baked->frame_maxs[f][k];
            float mid = 0.5f * (lo + hi);
            float span = hi - lo;
            float sc = span / 65530.0f;
            if (sc < (1.0f / 64.0f))
                sc = 1.0f / 64.0f;
            df->translate[k] = mid;
            df->scale[k] = sc;
            df->bounds[0][k] = lo;
            df->bounds[1][k] = hi;
        }
        df->radius = baked->frame_radius[f];
    }

    for (uint32_t m = 0; m < baked->num_meshes; m++) {
        const q1_baked_mesh_t *sm = &baked->meshes[m];
        maliasmesh_t *dm = &model->meshes[m];

        if (sm->num_verts > TESS_MAX_VERTICES || sm->num_tris > TESS_MAX_INDICES / 3) {
            Com_SetLastError("Q1 model mesh exceeds renderer tessellation limits");
            return Q_ERR_INVALID_FORMAT;
        }

        dm->numtris = (int)sm->num_tris;
        dm->numindices = (int)(sm->num_tris * 3u);
        dm->numverts = (int)sm->num_verts;
        dm->numskins = (int)sm->num_skins;
        if (!MOD_AllocMesh(model, dm)) {
            return Q_ERR(ENOMEM);
        }

        for (uint32_t s = 0; s < sm->num_skins; s++) {
            char skname[MAX_QPATH];
            Q_snprintf(skname, sizeof(skname), "*q1mdl_%s_m%u_s%u", model->name, m, s);
#if USE_MD5
            Q_strlcpy(dm->skinnames[s], skname, sizeof(dm->skinnames[s]));
#endif
            imageflags_t sk_flags = IF_REPEAT | (sm->skins[s].transparent ? IF_TRANSPARENT : IF_NONE);
            qhandle_t h = GL_R_RegisterRawImage(skname, sm->skins[s].width, sm->skins[s].height,
                                                sm->skins[s].rgba, IT_SKIN, sk_flags);
            dm->skins[s] = h ? IMG_ForHandle(h) : R_NOTEXTURE;
            if (h && sm->skins[s].glow_rgba) {
                GL_R_AttachRawGlowmap(dm->skins[s], sm->skins[s].width, sm->skins[s].height,
                                      sm->skins[s].glow_rgba);
            }
        }

        for (uint32_t v = 0; v < sm->num_verts; v++) {
            dm->tcoords[v].st[0] = sm->tcoords[v][0];
            dm->tcoords[v].st[1] = sm->tcoords[v][1];
        }

        for (uint32_t i = 0; i < sm->num_tris * 3u; i++) {
            dm->indices[i] = (uint16_t)sm->indices[i];
        }

        for (uint32_t f = 0; f < baked->num_frames; f++) {
            const maliasframe_t *df = &model->frames[f];
            float inv_scale[3] = {
                1.0f / df->scale[0],
                1.0f / df->scale[1],
                1.0f / df->scale[2]
            };
            size_t base = (size_t)f * (size_t)sm->num_verts;
            for (uint32_t v = 0; v < sm->num_verts; v++) {
                maliasvert_t *dv = &dm->verts[base + v];
                const float *p = sm->positions[base + v];
                const float *n = sm->normals[base + v];
                for (int k = 0; k < 3; k++) {
                    float q = (p[k] - df->translate[k]) * inv_scale[k];
                    if (q < -32767.0f) q = -32767.0f;
                    if (q >  32767.0f) q =  32767.0f;
                    dv->pos[k] = (int16_t)lroundf(q);
                }
                float lat = acosf(Q_clipf(n[2], -1.0f, 1.0f));
                float lng = atan2f(n[1], n[0]);
                dv->norm[0] = (uint8_t)((int)(lat * (255.0f / (2.0f * M_PIf))) & 255);
                dv->norm[1] = (uint8_t)((int)(lng * (255.0f / (2.0f * M_PIf))) & 255);
            }
        }
    }

    return Q_ERR_SUCCESS;
}

static int MOD_LoadQ1MDL(model_t *model, const void *rawdata, size_t length)
{
    q1_baked_alias_t baked;
    int ret = Q1_LoadBakedMDL(model->name, rawdata, length, &baked);
    if (ret < 0)
        return ret;
    ret = MOD_BuildQ1Alias(model, &baked);
    Q1_FreeBakedAlias(&baked);
    return ret;
}

static int MOD_LoadQ1BSPItem(model_t *model, const void *rawdata, size_t length)
{
    q1_baked_alias_t baked;
    int ret = Q1_LoadBakedBSPItem(model->name, rawdata, length, &baked);
    if (ret < 0)
        return ret;
    ret = MOD_BuildQ1Alias(model, &baked);
    Q1_FreeBakedAlias(&baked);
    return ret;
}

static int MOD_LoadQ1SPR(model_t *model, const void *rawdata, size_t length)
{
    q1_baked_spr_t spr;
    int ret = Q1_LoadBakedSPR(model->name, rawdata, length, &spr);
    if (ret < 0)
        return ret;

    if (spr.num_frames == 0) {
        Q1_FreeBakedSPR(&spr);
        model->type = MOD_EMPTY;
        return Q_ERR_SUCCESS;
    }

    model->type = MOD_SPRITE;
    model->spriteframes = R_Malloc(sizeof(model->spriteframes[0]) * spr.num_frames);
    model->numframes = (int)spr.num_frames;

    for (uint32_t i = 0; i < spr.num_frames; i++) {
        mspriteframe_t *df = &model->spriteframes[i];
        const q1_baked_spr_frame_t *sf = &spr.frames[i];
        char sname[MAX_QPATH];
        Q_snprintf(sname, sizeof(sname), "*q1spr_%s_%u", model->name, i);
        df->width = sf->width;
        df->height = sf->height;
        df->origin_x = sf->origin_x;
        df->origin_y = sf->origin_y;
        qhandle_t h = GL_R_RegisterRawImage(sname, sf->width, sf->height, sf->rgba,
                                            IT_SPRITE, IF_TRANSPARENT);
        df->image = h ? IMG_ForHandle(h) : R_NOTEXTURE;
    }

    Q1_FreeBakedSPR(&spr);
    return Q_ERR_SUCCESS;
}

static void MOD_PrintError(const char *path, int err)
{
    print_type_t level = PRINT_ERROR;
    const char *msg;

    switch (err) {
    case Q_ERR_INVALID_FORMAT:
        msg = Com_GetLastError();
        break;
    case Q_ERR(ENOENT):
        if (COM_DEVELOPER < 2)
            return;
        level = PRINT_DEVELOPER;
        // fall through
    default:
        msg = Q_ErrorString(err);
        break;
    }

    Com_LPrintf(level, "Couldn't load %s: %s\n", Com_MakePrintable(path), msg);
}

#if USE_MD5

#include <setjmp.h>

#include "common/json.h"

static jmp_buf md5_jmpbuf;

q_noreturn
static void MD5_ParseError(const char *text)
{
    Com_SetLastError(va("Line %u: %s", com_linenum, text));
    longjmp(md5_jmpbuf, -1);
}

static void *MD5_HunkAlloc(memhunk_t *hunk, size_t size)
{
    void *ptr = Hunk_TryAlloc(hunk, size, gl_static.hunk_align);
    if (!ptr) {
        Com_SetLastError("Out of memory");
        longjmp(md5_jmpbuf, -1);
    }
    memset(ptr, 0, size);
    return ptr;
}

#define MD5_GpuMalloc(size) \
    MD5_HunkAlloc(gl_static.use_gpu_lerp ? &temp_hunk[0] : &model->hunk, size)

#define MD5_GpuMallocIndices(size) \
    MD5_HunkAlloc(gl_static.use_gpu_lerp ? &temp_hunk[1] : &model->hunk, size)

#define MD5_CpuMalloc(size) \
    (gl_static.use_gpu_lerp ? R_Mallocz(size) : MD5_HunkAlloc(&model->hunk, size))

static void MD5_ParseExpect(const char **buffer, const char *expect)
{
    char *token = COM_Parse(buffer);

    if (strcmp(token, expect))
        MD5_ParseError(va("Expected \"%s\", got \"%s\"", expect, Com_MakePrintable(token)));
}

static float MD5_ParseFloat(const char **buffer)
{
    char *token = COM_Parse(buffer);
    char *endptr;

    float v = strtof(token, &endptr);
    if (endptr == token || *endptr)
        MD5_ParseError(va("Expected float, got \"%s\"", Com_MakePrintable(token)));

    return v;
}

static uint32_t MD5_ParseUint(const char **buffer, uint32_t min_v, uint32_t max_v)
{
    char *token = COM_Parse(buffer);
    char *endptr;

    unsigned long v = strtoul(token, &endptr, 10);
    if (endptr == token || *endptr)
        MD5_ParseError(va("Expected uint, got \"%s\"", Com_MakePrintable(token)));
    if (v < min_v || v > max_v)
        MD5_ParseError(va("Value out of range: %lu", v));

    return v;
}

static int32_t MD5_ParseInt(const char **buffer, int32_t min_v, int32_t max_v)
{
    char *token = COM_Parse(buffer);
    char *endptr;

    long v = strtol(token, &endptr, 10);
    if (endptr == token || *endptr)
        MD5_ParseError(va("Expected int, got \"%s\"", Com_MakePrintable(token)));
    if (v < min_v || v > max_v)
        MD5_ParseError(va("Value out of range: %ld", v));

    return v;
}

static void MD5_ParseVector(const char **buffer, vec3_t output)
{
    MD5_ParseExpect(buffer, "(");
    output[0] = MD5_ParseFloat(buffer);
    output[1] = MD5_ParseFloat(buffer);
    output[2] = MD5_ParseFloat(buffer);
    MD5_ParseExpect(buffer, ")");
}

typedef struct {
    vec3_t pos;
    quat_t orient;
} baseframe_joint_t;

static void MD5_ComputeNormals(md5_mesh_t *mesh, const baseframe_joint_t *base_skeleton)
{
    vec3_t finalVerts[TESS_MAX_VERTICES];
    md5_vertex_t *vert;
    int i, j;

    hash_map_t *pos_to_normal_map = HashMap_Create(vec3_t, vec3_t, &HashVec3, NULL);
    HashMap_Reserve(pos_to_normal_map, mesh->num_verts);

    for (i = 0, vert = mesh->vertices; i < mesh->num_verts; i++, vert++) {
        /* Calculate final vertex to draw with weights */
        VectorClear(finalVerts[i]);

        for (j = 0; j < vert->count; j++) {
            const md5_weight_t *weight = &mesh->weights[vert->start + j];
            const baseframe_joint_t *joint = &base_skeleton[mesh->jointnums[vert->start + j]];

            /* Calculate transformed vertex for this weight */
            vec3_t wv;
            Quat_RotatePoint(joint->orient, weight->pos, wv);

            /* The sum of all weight->bias should be 1.0 */
            VectorAdd(joint->pos, wv, wv);
            VectorMA(finalVerts[i], weight->bias, wv, finalVerts[i]);
        }
    }

    for (i = 0; i < mesh->num_indices; i += 3) {
        vec3_t xyz[3];

        for (j = 0; j < 3; j++)
            VectorCopy(finalVerts[mesh->indices[i + j]], xyz[j]);

        vec3_t d1, d2;
        VectorSubtract(xyz[2], xyz[0], d1);
        VectorSubtract(xyz[1], xyz[0], d2);
        VectorNormalize(d1);
        VectorNormalize(d2);

        vec3_t norm;
        CrossProduct(d1, d2, norm);
        VectorNormalize(norm);

        float angle = acosf(Q_clipf(DotProduct(d1, d2), -1.0f, 1.0f));
        VectorScale(norm, angle, norm);

        for (j = 0; j < 3; j++) {
            vec3_t *found_normal;
            if ((found_normal = HashMap_Lookup(vec3_t, pos_to_normal_map, &xyz[j])))
                VectorAdd(*found_normal, norm, *found_normal);
            else
                HashMap_Insert(pos_to_normal_map, &xyz[j], &norm);
        }
    }

    uint32_t map_size = HashMap_Size(pos_to_normal_map);
    for (i = 0; i < map_size; i++) {
        vec3_t *norm = HashMap_GetValue(vec3_t, pos_to_normal_map, i);
        VectorNormalize(*norm);
    }

    for (i = 0, vert = mesh->vertices; i < mesh->num_verts; i++, vert++) {
        VectorClear(vert->normal);
        vec3_t *norm = HashMap_Lookup(vec3_t, pos_to_normal_map, &finalVerts[i]);
        if (norm) {
            // Put the bind-pose normal into joint-local space
            // so the animated normal can be computed faster later.
            // Done by transforming the vertex normal by the inverse
            // joint's orientation quaternion of the weight.
            for (j = 0; j < vert->count; j++) {
                const md5_weight_t *weight = &mesh->weights[vert->start + j];
                const baseframe_joint_t *joint = &base_skeleton[mesh->jointnums[vert->start + j]];
                vec3_t wv;
                quat_t orient_inv;
                Quat_Conjugate(joint->orient, orient_inv);
                Quat_RotatePoint(orient_inv, *norm, wv);
                VectorMA(vert->normal, weight->bias, wv, vert->normal);
            }
        }
    }

    HashMap_Destroy(pos_to_normal_map);
}

static bool MD5_ParseMesh(model_t *model, const char *s, const char *path)
{
    baseframe_joint_t base_skeleton[MD5_MAX_JOINTS];
    md5_model_t *mdl;
    int i, j, k;
    uint8_t *volatile split_vcat = NULL;

    if (setjmp(md5_jmpbuf)) {
        free(split_vcat);
        return false;
    }

    com_linenum = 1;

    // parse header
    MD5_ParseExpect(&s, "MD5Version");
    MD5_ParseExpect(&s, "10");

    model->skeleton = mdl = MD5_CpuMalloc(sizeof(*mdl));

    MD5_ParseExpect(&s, "commandline");
    COM_SkipToken(&s);

    MD5_ParseExpect(&s, "numJoints");
    mdl->num_joints = MD5_ParseUint(&s, 1, MD5_MAX_JOINTS);

    MD5_ParseExpect(&s, "numMeshes");
    mdl->num_meshes = MD5_ParseUint(&s, 1, MD5_MAX_MESHES);

    MD5_ParseExpect(&s, "joints");
    MD5_ParseExpect(&s, "{");

    int q1_gun_joint = -1;
    int q1_axe_joint = -1;
    for (i = 0; i < mdl->num_joints; i++) {
        baseframe_joint_t *joint = &base_skeleton[i];
        char joint_name[MD5_MAX_JOINTNAME];

        COM_ParseToken(&s, joint_name, sizeof(joint_name), PARSE_FLAG_NONE);
        if (!Q_stricmp(joint_name, "Gun"))
            q1_gun_joint = (int)i;
        else if (!Q_stricmp(joint_name, "Axe"))
            q1_axe_joint = (int)i;

        // skip parent
        COM_SkipToken(&s);

        MD5_ParseVector(&s, joint->pos);
        MD5_ParseVector(&s, joint->orient);

        Quat_ComputeW(joint->orient);
    }

    MD5_ParseExpect(&s, "}");

    mdl->meshes = MD5_CpuMalloc(mdl->num_meshes * sizeof(mdl->meshes[0]));
    for (i = 0; i < mdl->num_meshes; i++) {
        md5_mesh_t *mesh = &mdl->meshes[i];

        MD5_ParseExpect(&s, "mesh");
        MD5_ParseExpect(&s, "{");

        MD5_ParseExpect(&s, "shader");
        COM_SkipToken(&s);

        MD5_ParseExpect(&s, "numverts");
        mesh->num_verts = MD5_ParseUint(&s, 0, TESS_MAX_VERTICES);
        mesh->vertices  = MD5_GpuMalloc(mesh->num_verts * sizeof(mesh->vertices[0]));
        mesh->tcoords   = MD5_GpuMalloc(mesh->num_verts * sizeof(mesh->tcoords [0]));

        for (j = 0; j < mesh->num_verts; j++) {
            MD5_ParseExpect(&s, "vert");

            uint32_t vert_index = MD5_ParseUint(&s, 0, mesh->num_verts - 1);

            maliastc_t *tc = &mesh->tcoords[vert_index];
            MD5_ParseExpect(&s, "(");
            tc->st[0] = MD5_ParseFloat(&s);
            tc->st[1] = MD5_ParseFloat(&s);
            MD5_ParseExpect(&s, ")");

            md5_vertex_t *vert = &mesh->vertices[vert_index];
            vert->start = MD5_ParseUint(&s, 0, UINT16_MAX);
            vert->count = MD5_ParseUint(&s, 0, UINT16_MAX);
        }

        MD5_ParseExpect(&s, "numtris");
        uint32_t num_tris = MD5_ParseUint(&s, 0, TESS_MAX_INDICES / 3);
        mesh->indices = MD5_GpuMallocIndices(num_tris * 3 * sizeof(mesh->indices[0]));
        mesh->num_indices = num_tris * 3;

        for (j = 0; j < num_tris; j++) {
            MD5_ParseExpect(&s, "tri");
            uint32_t tri_index = MD5_ParseUint(&s, 0, num_tris - 1);
            for (k = 0; k < 3; k++)
                mesh->indices[tri_index * 3 + k] = MD5_ParseUint(&s, 0, mesh->num_verts - 1);
            }

        MD5_ParseExpect(&s, "numweights");
        mesh->num_weights = MD5_ParseUint(&s, 0, MD5_MAX_WEIGHTS);
        mesh->weights     = MD5_GpuMalloc(mesh->num_weights * sizeof(mesh->weights  [0]));
        mesh->jointnums   = MD5_GpuMalloc(mesh->num_weights * sizeof(mesh->jointnums[0]));

        for (j = 0; j < mesh->num_weights; j++) {
            MD5_ParseExpect(&s, "weight");

            uint32_t weight_index = MD5_ParseUint(&s, 0, mesh->num_weights - 1);
            mesh->jointnums[weight_index] = MD5_ParseUint(&s, 0, mdl->num_joints - 1);

            md5_weight_t *weight = &mesh->weights[weight_index];
            weight->bias = MD5_ParseFloat(&s);
            MD5_ParseVector(&s, weight->pos);
        }

        MD5_ParseExpect(&s, "}");

        // check integrity of data; this has to be done last
        // because of circular data dependencies
        for (j = 0; j < mesh->num_verts; j++) {
            md5_vertex_t *vert = &mesh->vertices[j];
            if (vert->start + vert->count > mesh->num_weights)
                MD5_ParseError("Bad vert start/count");
        }

        MD5_ComputeNormals(mesh, base_skeleton);

        /* REND-20: Shape-preserving load-time Phong subdivision for MD5 skeletal meshes */
        {
            int req_level = R_ModelSubdiv_GetLevel();
            if (req_level > 0 && mesh->num_verts >= 3 && mesh->num_indices >= 3 &&
                (mesh->num_indices % 3) == 0 && mdl->num_joints > 0 &&
                mdl->num_joints <= MD5_MAX_JOINTS) {
                int level = req_level;
                while (level > 0) {
                    uint64_t est_tris = (uint64_t)(mesh->num_indices / 3) << (2 * level);
                    uint64_t est_verts = (uint64_t)mesh->num_verts + est_tris * 3ULL;
                    uint64_t est_weights = (uint64_t)mesh->num_weights +
                                           (est_verts - (uint64_t)mesh->num_verts) * 4ULL;
                    if (est_verts <= TESS_MAX_VERTICES && est_verts <= UINT16_MAX &&
                        est_tris * 3ULL <= TESS_MAX_INDICES &&
                        est_weights <= MD5_MAX_WEIGHTS && est_weights <= UINT16_MAX) {
                        break;
                    }
                    level--;
                }
                if (level > 0) {
                    r_subdiv_vertex_t *in_v = calloc((size_t)mesh->num_verts, sizeof(*in_v));
                    uint32_t *in_i = malloc((size_t)mesh->num_indices * sizeof(*in_i));
                    if (in_v && in_i) {
                        for (int ii = 0; ii < mesh->num_indices; ii++)
                            in_i[ii] = (uint32_t)mesh->indices[ii];
                        for (int vi = 0; vi < mesh->num_verts; vi++) {
                            const md5_vertex_t *mv = &mesh->vertices[vi];
                            vec3_t bp = { 0, 0, 0 };
                            uint16_t top_j[4] = { 0, 0, 0, 0 };
                            float top_w[4] = { 0, 0, 0, 0 };
                            for (int wi = 0; wi < mv->count; wi++) {
                                const md5_weight_t *wt = &mesh->weights[mv->start + wi];
                                uint8_t jn = mesh->jointnums[mv->start + wi];
                                const baseframe_joint_t *jt = &base_skeleton[jn];
                                vec3_t wv;
                                Quat_RotatePoint(jt->orient, wt->pos, wv);
                                VectorAdd(jt->pos, wv, wv);
                                VectorMA(bp, wt->bias, wv, bp);
                                /* Track top-4 weights */
                                int min_k = 0;
                                for (int k = 1; k < 4; k++)
                                    if (top_w[k] < top_w[min_k]) min_k = k;
                                if (wt->bias > top_w[min_k]) {
                                    top_w[min_k] = wt->bias;
                                    top_j[min_k] = (uint16_t)jn;
                                }
                            }
                            float wsum = top_w[0] + top_w[1] + top_w[2] + top_w[3];
                            if (wsum > 1e-6f) {
                                for (int k = 0; k < 4; k++) top_w[k] /= wsum;
                            } else {
                                top_w[0] = 1.0f;
                            }
                            VectorCopy(bp, in_v[vi].pos);
                            in_v[vi].uv[0] = mesh->tcoords[vi].st[0];
                            in_v[vi].uv[1] = mesh->tcoords[vi].st[1];
                            for (int k = 0; k < 4; k++) {
                                in_v[vi].joints[k] = top_j[k];
                                in_v[vi].weights[k] = top_w[k];
                            }
                        }
                        r_subdiv_mesh_t sm;
                        if (R_ModelSubdiv_Apply(in_v, (uint32_t)mesh->num_verts, in_i,
                                                (uint32_t)mesh->num_indices, level,
                                                R_ModelSubdiv_GetCreaseDegrees(), true, &sm) &&
                            sm.num_vertices <= TESS_MAX_VERTICES && sm.num_vertices <= UINT16_MAX &&
                            sm.num_indices <= TESS_MAX_INDICES) {
                            uint32_t extra_weights = 0;
                            for (uint32_t vi = (uint32_t)mesh->num_verts; vi < sm.num_vertices; vi++) {
                                uint32_t vw = 0;
                                for (int k = 0; k < 4; k++)
                                    if (sm.vertices[vi].weights[k] > 1e-5f) vw++;
                                extra_weights += (vw > 0u) ? vw : 1u;
                            }
                            uint32_t total_weights = (uint32_t)mesh->num_weights + extra_weights;
                            if (total_weights <= MD5_MAX_WEIGHTS && total_weights <= UINT16_MAX) {
                                memhunk_t *vhunk = gl_static.use_gpu_lerp ? &temp_hunk[0] : &model->hunk;
                                memhunk_t *ihunk = gl_static.use_gpu_lerp ? &temp_hunk[1] : &model->hunk;
                                size_t vmark = vhunk->cursize;
                                size_t imark = ihunk->cursize;
                                md5_vertex_t *nv = Hunk_TryAlloc(vhunk, sm.num_vertices * sizeof(*nv), gl_static.hunk_align);
                                maliastc_t   *nt = Hunk_TryAlloc(vhunk, sm.num_vertices * sizeof(*nt), gl_static.hunk_align);
                                uint16_t     *ni = Hunk_TryAlloc(ihunk, sm.num_indices * sizeof(*ni), gl_static.hunk_align);
                                md5_weight_t *nw = Hunk_TryAlloc(vhunk, total_weights * sizeof(*nw), gl_static.hunk_align);
                                uint8_t      *nj = Hunk_TryAlloc(vhunk, total_weights * sizeof(*nj), gl_static.hunk_align);
                                if (nv && nt && ni && nw && nj) {
                                    memset(nv, 0, sm.num_vertices * sizeof(*nv));
                                    memset(nt, 0, sm.num_vertices * sizeof(*nt));
                                    memset(ni, 0, sm.num_indices * sizeof(*ni));
                                    memset(nw, 0, total_weights * sizeof(*nw));
                                    memset(nj, 0, total_weights * sizeof(*nj));
                                    memcpy(nv, mesh->vertices, (size_t)mesh->num_verts * sizeof(*nv));
                                    memcpy(nw, mesh->weights, (size_t)mesh->num_weights * sizeof(*nw));
                                    memcpy(nj, mesh->jointnums, (size_t)mesh->num_weights * sizeof(*nj));
                                    for (uint32_t vi = 0; vi < sm.num_vertices; vi++) {
                                        nt[vi].st[0] = sm.vertices[vi].uv[0];
                                        nt[vi].st[1] = sm.vertices[vi].uv[1];
                                    }
                                    for (uint32_t ii = 0; ii < sm.num_indices; ii++)
                                        ni[ii] = (uint16_t)sm.indices[ii];
                                    uint32_t wcur = (uint32_t)mesh->num_weights;
                                    for (uint32_t vi = (uint32_t)mesh->num_verts; vi < sm.num_vertices; vi++) {
                                        const r_subdiv_vertex_t *sv = &sm.vertices[vi];
                                        nv[vi].start = (uint16_t)wcur;
                                        uint16_t wcnt = 0;
                                        for (int k = 0; k < 4; k++) {
                                            if (sv->weights[k] <= 1e-5f)
                                                continue;
                                            uint16_t jn = (sv->joints[k] < (uint16_t)mdl->num_joints)
                                                ? sv->joints[k] : 0;
                                            const baseframe_joint_t *jt = &base_skeleton[jn];
                                            vec3_t rel, jpos;
                                            quat_t invq;
                                            VectorSubtract(sv->pos, jt->pos, rel);
                                            Quat_Conjugate(jt->orient, invq);
                                            Quat_RotatePoint(invq, rel, jpos);
                                            nw[wcur].bias = sv->weights[k];
                                            VectorCopy(jpos, nw[wcur].pos);
                                            nj[wcur] = (uint8_t)jn;
                                            wcur++;
                                            wcnt++;
                                        }
                                        if (wcnt == 0) {
                                            uint16_t jn = (sv->joints[0] < (uint16_t)mdl->num_joints)
                                                ? sv->joints[0] : 0;
                                            const baseframe_joint_t *jt = &base_skeleton[jn];
                                            vec3_t rel, jpos;
                                            quat_t invq;
                                            VectorSubtract(sv->pos, jt->pos, rel);
                                            Quat_Conjugate(jt->orient, invq);
                                            Quat_RotatePoint(invq, rel, jpos);
                                            nw[wcur].bias = 1.0f;
                                            VectorCopy(jpos, nw[wcur].pos);
                                            nj[wcur] = (uint8_t)jn;
                                            wcur++;
                                            wcnt = 1;
                                        }
                                        nv[vi].count = wcnt;
                                    }
                                    mesh->vertices = nv;
                                    mesh->tcoords = nt;
                                    mesh->indices = ni;
                                    mesh->weights = nw;
                                    mesh->jointnums = nj;
                                    mesh->num_verts = (int)sm.num_vertices;
                                    mesh->num_indices = (int)sm.num_indices;
                                    mesh->num_weights = (int)wcur;
                                    MD5_ComputeNormals(mesh, base_skeleton);
                                } else {
                                    vhunk->cursize = vmark;
                                    ihunk->cursize = imark;
                                }
                            }
                        }
                        R_ModelSubdiv_Free(&sm);
                    }
                    free(in_v);
                    free(in_i);
                }
            }
        }
    }

    /* Split Q1RE progs/player.md5mesh into Body (0), Gun (1), and Axe (2) submeshes
     * by dominant joint weight (>0.5 on "Gun"/"Axe") to match classic player.mdl submeshes. */
    if (Com_GameUsesQ1Runtime() && mdl->num_meshes == 1 &&
        (q1_gun_joint >= 0 || q1_axe_joint >= 0) && 3 <= MD5_MAX_MESHES) {
        md5_mesh_t *src = &mdl->meshes[0];
        if (src->num_verts > 0 && src->num_indices >= 3 && (src->num_indices % 3) == 0) {
            uint8_t *vcat = calloc((size_t)src->num_verts, 1);
            split_vcat = vcat;
            if (vcat) {
                for (uint32_t vi = 0; vi < src->num_verts; vi++) {
                    const md5_vertex_t *mv = &src->vertices[vi];
                    float w_gun = 0.0f;
                    float w_axe = 0.0f;
                    for (uint32_t wi = 0; wi < mv->count; wi++) {
                        uint32_t idx = mv->start + wi;
                        if (idx >= src->num_weights)
                            break;
                        int jn = (int)src->jointnums[idx];
                        if (jn == q1_gun_joint)
                            w_gun += src->weights[idx].bias;
                        else if (jn == q1_axe_joint)
                            w_axe += src->weights[idx].bias;
                    }
                    if (w_gun > 0.5f)
                        vcat[vi] = 1;
                    else if (w_axe > 0.5f)
                        vcat[vi] = 2;
                }

                uint32_t tri_counts[3] = { 0, 0, 0 };
                uint32_t num_tris = src->num_indices / 3;
                for (uint32_t ti = 0; ti < num_tris; ti++) {
                    uint8_t c0 = vcat[src->indices[ti * 3 + 0]];
                    uint8_t c1 = vcat[src->indices[ti * 3 + 1]];
                    uint8_t c2 = vcat[src->indices[ti * 3 + 2]];
                    uint8_t b = (c0 == 1 && c1 == 1 && c2 == 1) ? 1 :
                                (c0 == 2 && c1 == 2 && c2 == 2) ? 2 : 0;
                    tri_counts[b]++;
                }

                if (tri_counts[0] > 0 && tri_counts[1] > 0) {
                    uint32_t num_out = (tri_counts[2] > 0) ? 3u : 2u;
                    md5_mesh_t *old_meshes = mdl->meshes;
                    md5_mesh_t *split = MD5_CpuMalloc(num_out * sizeof(mdl->meshes[0]));
                    uint32_t cur[3] = { 0, 0, 0 };

                    for (uint32_t m = 0; m < num_out; m++) {
                        split[m] = *src;
                        split[m].num_indices = tri_counts[m] * 3u;
                        split[m].indices = MD5_GpuMallocIndices(split[m].num_indices * sizeof(split[m].indices[0]));
                    }
                    for (uint32_t ti = 0; ti < num_tris; ti++) {
                        uint16_t i0 = src->indices[ti * 3 + 0];
                        uint16_t i1 = src->indices[ti * 3 + 1];
                        uint16_t i2 = src->indices[ti * 3 + 2];
                        uint8_t c0 = vcat[i0], c1 = vcat[i1], c2 = vcat[i2];
                        uint8_t b = (c0 == 1 && c1 == 1 && c2 == 1) ? 1 :
                                    (num_out > 2u && c0 == 2 && c1 == 2 && c2 == 2) ? 2 : 0;
                        split[b].indices[cur[b]++] = i0;
                        split[b].indices[cur[b]++] = i1;
                        split[b].indices[cur[b]++] = i2;
                    }

                    mdl->meshes = split;
                    mdl->num_meshes = num_out;
                    if (gl_static.use_gpu_lerp)
                        Z_Free(old_meshes);
                }
                split_vcat = NULL;
                free(vcat);
            }
        }
    }

    return true;
}

typedef struct {
    char name[MD5_MAX_JOINTNAME];
    int parent, flags, start_index;
    bool scale_pos;
} joint_info_t;

#define MD5_NUM_ANIMATED_COMPONENT_BITS 6

/**
 * Build skeleton for a given frame data.
 */
static void MD5_BuildFrameSkeleton(const joint_info_t *joint_infos,
                                   const baseframe_joint_t *base_frame,
                                   const float *anim_frame_data,
                                   md5_joint_t *skeleton_frame,
                                   int num_joints)
{
    for (int i = 0; i < num_joints; i++) {
        const baseframe_joint_t *baseJoint = &base_frame[i];
        float components[7];

        float *animated_position = components + 0;
        float *animated_quat = components + 3;

        VectorCopy(baseJoint->pos, animated_position);
        VectorCopy(baseJoint->orient, animated_quat); // W will be re-calculated below

        for (int c = 0, j = 0; c < MD5_NUM_ANIMATED_COMPONENT_BITS; c++)
            if (joint_infos[i].flags & BIT(c))
                components[c] = anim_frame_data[joint_infos[i].start_index + j++];

        Quat_ComputeW(animated_quat);

        md5_joint_t *thisJoint = &skeleton_frame[i];

        if (joint_infos[i].scale_pos)
            VectorScale(animated_position, thisJoint->scale, animated_position);

        int parent = joint_infos[i].parent;
        if (parent < 0) {
            VectorCopy(animated_position, thisJoint->pos);
            Vector4Copy(animated_quat, thisJoint->orient);
            Quat_ToAxis(thisJoint->orient, thisJoint->axis);
            continue;
        }

        // parent should already be calculated
        Q_assert(parent < i);
        const md5_joint_t *parentJoint = &skeleton_frame[parent];

        // add positions
        vec3_t rotated_pos;
        Quat_RotatePoint(parentJoint->orient, animated_position, rotated_pos);
        VectorAdd(rotated_pos, parentJoint->pos, thisJoint->pos);

        // concat rotations
        Quat_MultiplyQuat(parentJoint->orient, animated_quat, thisJoint->orient);
        Quat_Normalize(thisJoint->orient);

        Quat_ToAxis(thisJoint->orient, thisJoint->axis);
    }
}

/**
 * Parse some JSON vomit. Don't ask.
 */
static void MD5_LoadScales(const md5_model_t *model, const char *path, joint_info_t *joint_infos)
{
    const jsmntok_t *tok, *end;
    jsmn_parser parser;
    jsmntok_t tokens[4096];
    char *data;
    int len, ret;

    len = FS_LoadFile(path, (void **)&data);
    if (!data) {
        if (len != Q_ERR(ENOENT))
            MOD_PrintError(path, len);
        return;
    }

    jsmn_init(&parser);
    ret = jsmn_parse(&parser, data, len, tokens, q_countof(tokens));
    if (ret < 0)
        goto fail;
    if (ret == 0)
        goto skip;

    tok = &tokens[0];
    if (tok->type != JSMN_OBJECT)
        goto fail;

    end = tokens + ret;
    tok++;

    while (tok < end) {
        if (tok->type != JSMN_STRING)
            goto fail;

        int joint_id = -1;
        const char *joint_name = data + tok->start;

        data[tok->end] = 0;
        for (int i = 0; i < model->num_joints; i++) {
            if (!strcmp(joint_name, joint_infos[i].name)) {
                joint_id = i;
                break;
            }
        }

        if (joint_id == -1)
            Com_WPrintf("No such joint \"%s\" in %s\n", Com_MakePrintable(joint_name), path);

        if (++tok == end || tok->type != JSMN_OBJECT)
            goto fail;

        int num_keys = tok->size;
        if (end - ++tok < num_keys * 2)
            goto fail;

        for (int i = 0; i < num_keys; i++) {
            const jsmntok_t *key = tok++;
            const jsmntok_t *val = tok++;
            if (key->type != JSMN_STRING || val->type != JSMN_PRIMITIVE)
                goto fail;

            if (joint_id == -1)
                continue;

            data[key->end] = 0;
            if (!strcmp(data + key->start, "scale_positions")) {
                joint_infos[joint_id].scale_pos = data[val->start] == 't';
            } else {
                unsigned frame_id = Q_atoi(data + key->start);
                if (frame_id < model->num_frames)
                    model->skeleton_frames[frame_id * model->num_joints + joint_id].scale = Q_atof(data + val->start);
                else
                    Com_WPrintf("No such frame %d in %s\n", frame_id, path);
            }
        }
    }

skip:
    FS_FreeFile(data);
    return;

fail:
    Com_EPrintf("Couldn't load %s: Invalid JSON data\n", path);
    FS_FreeFile(data);
}

/**
 * Load an MD5 animation from file.
 */
static bool MD5_ParseAnim(model_t *model, const char *s, const char *path)
{
    joint_info_t joint_infos[MD5_MAX_JOINTS];
    baseframe_joint_t base_frame[MD5_MAX_JOINTS];
    float anim_frame_data[MD5_MAX_JOINTS * MD5_NUM_ANIMATED_COMPONENT_BITS];
    int num_joints, num_animated_components;
    md5_model_t *mdl = model->skeleton;
    int i, j;

    if (setjmp(md5_jmpbuf))
        return false;

    com_linenum = 1;

    // parse header
    MD5_ParseExpect(&s, "MD5Version");
    MD5_ParseExpect(&s, "10");

    MD5_ParseExpect(&s, "commandline");
    COM_SkipToken(&s);

    MD5_ParseExpect(&s, "numFrames");
    // MD5 replacements need at least 1 frame, because the
    // pose frame isn't used
    mdl->num_frames = MD5_ParseUint(&s, 1, MD5_MAX_FRAMES);

    // warn on mismatched frame counts (not fatal)
    if (mdl->num_frames < model->numframes)
        Com_WPrintf("%s has less frames than %s (%i < %i)\n", path,
                    model->name, mdl->num_frames, model->numframes);

    MD5_ParseExpect(&s, "numJoints");
    num_joints = MD5_ParseUint(&s, 1, MD5_MAX_JOINTS);
    if (num_joints != mdl->num_joints)
        MD5_ParseError("Bad numJoints");

    MD5_ParseExpect(&s, "frameRate");
    COM_SkipToken(&s);

    MD5_ParseExpect(&s, "numAnimatedComponents");
    num_animated_components = MD5_ParseUint(&s, 0, q_countof(anim_frame_data));

    MD5_ParseExpect(&s, "hierarchy");
    MD5_ParseExpect(&s, "{");

    for (i = 0; i < mdl->num_joints; i++) {
        joint_info_t *joint_info = &joint_infos[i];

        COM_ParseToken(&s, joint_info->name, sizeof(joint_info->name), PARSE_FLAG_NONE);

        joint_info->parent      = MD5_ParseInt (&s, -1, mdl->num_joints - 1);
        joint_info->flags       = MD5_ParseUint(&s,  0, UINT32_MAX);
        joint_info->start_index = MD5_ParseUint(&s,  0, num_animated_components);
        joint_info->scale_pos = false;

        // validate animated components
        int num_components = 0;

        for (j = 0; j < MD5_NUM_ANIMATED_COMPONENT_BITS; j++)
            if (joint_info->flags & BIT(j))
                num_components++;

        if (joint_info->start_index + num_components > num_animated_components)
            MD5_ParseError("Bad joint info");

        // parent must be -1 or already processed joint
        if (joint_info->parent >= i)
            MD5_ParseError("Bad parent joint");
    }

    MD5_ParseExpect(&s, "}");

    // bounds are ignored and are apparently usually wrong anyways
    // so we'll just rely on them being "replacement" MD2s/MD3s.
    // the MD2/MD3 ones are used instead.
    MD5_ParseExpect(&s, "bounds");
    MD5_ParseExpect(&s, "{");

    // Scan directly to the closing '}' instead of tokenizing 10 tokens per frame.
    while (*s && *s != '}') {
        if (*s == '\n') {
            com_linenum++;
            s++;
        } else if (s[0] == '/' && s[1] == '/') {
            s += 2;
            while (*s && *s != '\n')
                s++;
        } else if (*s == '"') {
            s++;
            while (*s && *s != '"') {
                if (*s == '\n')
                    com_linenum++;
                s++;
            }
            if (*s == '"')
                s++;
        } else {
            s++;
        }
    }

    MD5_ParseExpect(&s, "}");

    MD5_ParseExpect(&s, "baseframe");
    MD5_ParseExpect(&s, "{");

    for (i = 0; i < mdl->num_joints; i++) {
        baseframe_joint_t *base_joint = &base_frame[i];

        MD5_ParseVector(&s, base_joint->pos);
        MD5_ParseVector(&s, base_joint->orient);

        Quat_ComputeW(base_joint->orient);
    }

    MD5_ParseExpect(&s, "}");

    mdl->skeleton_frames = MD5_CpuMalloc(sizeof(mdl->skeleton_frames[0]) * mdl->num_frames * mdl->num_joints);

    // initialize scales
    for (i = 0; i < mdl->num_frames * mdl->num_joints; i++)
        mdl->skeleton_frames[i].scale = 1.0f;

    // load scales
    char scale_path[MAX_QPATH];
    if (COM_StripExtension(scale_path, path, sizeof(scale_path)) < sizeof(scale_path) &&
        Q_strlcat(scale_path, ".md5scale", sizeof(scale_path)) < sizeof(scale_path))
        MD5_LoadScales(model->skeleton, scale_path, joint_infos);
    else
        Com_WPrintf("MD5 scale path too long: %s\n", scale_path);

    for (i = 0; i < mdl->num_frames; i++) {
        MD5_ParseExpect(&s, "frame");

        uint32_t frame_index = MD5_ParseUint(&s, 0, mdl->num_frames - 1);

        MD5_ParseExpect(&s, "{");
        for (j = 0; j < num_animated_components; j++)
            anim_frame_data[j] = MD5_ParseFloat(&s);
        MD5_ParseExpect(&s, "}");

        /* Build frame skeleton from the collected data */
        MD5_BuildFrameSkeleton(joint_infos, base_frame, anim_frame_data,
                               &mdl->skeleton_frames[frame_index * mdl->num_joints], mdl->num_joints);
    }

    return true;
}

static bool MD5_LoadFile(model_t *model, const char *path, unsigned fs_flags,
                         bool (*parse)(model_t *, const char *, const char *))
{
    void *data;
    int ret = FS_LoadFileEx(path, &data, fs_flags, TAG_FILESYSTEM);
    if (!data) {
        MOD_PrintError(path, ret);
        return false;
    }

    ret = parse(model, data, path);
    FS_FreeFile(data);
    if (!ret) {
        MOD_PrintError(path, Q_ERR_INVALID_FORMAT);
        return false;
    }

    return true;
}

static bool MD5_LoadSkins(model_t *model, bool q1_adjacent,
                          const char *base_path, const char *model_name)
{
    md5_model_t *mdl = model->skeleton;
    const maliasmesh_t *mesh = &model->meshes[0];

    if (!mesh->numskins)
        return true;

    mdl->num_skins = mesh->numskins;
    mdl->skins = MOD_CpuMalloc(sizeof(mdl->skins[0]) * mdl->num_skins);
    if (!mdl->skins) {
        Com_EPrintf("Out of memory for MD5 skins\n");
        return false;
    }

    for (int i = 0; i < mesh->numskins; i++) {
        if (q1_adjacent) {
            char lmp_path[MAX_QPATH];
            Q_snprintf(lmp_path, sizeof(lmp_path), "%s%s_%02d_00.lmp", base_path, model_name, i);
            byte *raw = NULL;
            int len = FS_LoadFile(lmp_path, (void **)&raw);
            image_t *loaded_img = NULL;
            if (raw && len >= 8) {
                int w = 0, h = 0;
                byte *rgba = NULL;
                byte *glow_rgba = NULL;
                if (Q1_DecodeLmpSkin(raw, (size_t)len, &w, &h, &rgba, &glow_rgba) == Q_ERR_SUCCESS && rgba) {
                    char regname[MAX_QPATH];
                    Q_snprintf(regname, sizeof(regname), "*q1md5_%s_s%d", model->name, i);
                    qhandle_t hnd = GL_R_RegisterRawImage(regname, w, h, rgba, IT_SKIN, IF_REPEAT);
                    if (hnd) {
                        loaded_img = IMG_ForHandle(hnd);
                        if (loaded_img && glow_rgba) {
                            GL_R_AttachRawGlowmap(loaded_img, w, h, glow_rgba);
                        }
                    }
                    Z_Free(rgba);
                    if (glow_rgba)
                        Z_Free(glow_rgba);
                }
            }
            if (raw)
                FS_FreeFile(raw);
            mdl->skins[i] = loaded_img ? loaded_img : mesh->skins[i];
            continue;
        }

        // because skins are actually absolute and not always relative to the
        // model being used, we have to stick to the same behavior.
        char skin_name[MAX_QPATH], skin_path[MAX_QPATH];

        COM_SplitPath(mesh->skinnames[i], skin_name, sizeof(skin_name), skin_path, sizeof(skin_path), false);

        // build MD5 path
        if (Q_strlcat(skin_path, "md5/", sizeof(skin_path)) < sizeof(skin_path) &&
            Q_strlcat(skin_path, skin_name, sizeof(skin_path)) < sizeof(skin_path)) {
            mdl->skins[i] = IMG_Find(skin_path, IT_SKIN, IF_NONE);
        } else {
            Com_WPrintf("MD5 skin path too long: %s\n", skin_path);
            mdl->skins[i] = R_NOTEXTURE;
        }
    }

    return true;
}

static void MD5_Free(md5_model_t *mdl)
{
    if (!mdl || !gl_static.use_gpu_lerp)
        return;
    Z_Free(mdl->meshes);
    Z_Free(mdl->skeleton_frames);
    Z_Free(mdl->skins);
    Z_Free(mdl);
}

static uint64_t r_md5_vfs_gen;
static bool     r_md5_vfs_scanned;
static bool     r_md5_vfs_has_any;

static bool MOD_VfsHasAnyMd5(void)
{
    uint64_t gen = FS_GetGeneration();
    if (r_md5_vfs_scanned && r_md5_vfs_gen == gen)
        return r_md5_vfs_has_any;
    r_md5_vfs_scanned = true;
    r_md5_vfs_gen = gen;
    int count = 0;
    void **files = FS_ListFiles("models", ".md5mesh", FS_SEARCH_RECURSIVE, &count);
    bool has_any = (files != NULL && count > 0);
    if (files)
        FS_FreeList(files);
    if (!has_any) {
        count = 0;
        files = FS_ListFiles("progs", ".md5mesh", FS_SEARCH_RECURSIVE, &count);
        has_any = (files != NULL && count > 0);
        if (files)
            FS_FreeList(files);
    }
    r_md5_vfs_has_any = has_any;
    return r_md5_vfs_has_any;
}

static void MOD_LoadMD5(model_t *model)
{
    char model_name[MAX_QPATH], base_path[MAX_QPATH];
    char mesh_path[MAX_QPATH], anim_path[MAX_QPATH];
    bool q1_adjacent = false;

    if (!MOD_VfsHasAnyMd5())
        return;

    /* Respect mod-vs-base searchpath precedence (#58): when the active mod ships
     * its own .mdl/.md2 (e.g. Copper 1.17+), only allow MD5 replacement from the
     * mod tier (FS_PATH_GAME) unless r_q1_md5 >= 2 explicitly forces base MD5s. */
    unsigned md5_fs_flags = FS_PATH_ANY;
    if (Com_GameUsesQ1Runtime()) {
        cvar_t *q1_md5 = Cvar_FindVar("r_q1_md5");
        bool force_md5 = (q1_md5 && q1_md5->integer >= 2);
        if (!force_md5 && FS_FileExistsEx(model->name, FS_PATH_GAME)) {
            md5_fs_flags = FS_PATH_GAME;
        }
    }

    COM_SplitPath(model->name, model_name, sizeof(model_name), base_path, sizeof(base_path), true);

    if (Q_concat(mesh_path, sizeof(mesh_path), base_path, "md5/", model_name, ".md5mesh") >= sizeof(mesh_path) ||
        Q_concat(anim_path, sizeof(anim_path), base_path, "md5/", model_name, ".md5anim") >= sizeof(anim_path))
        return;

    // don't bother if we don't have both in the allowed searchpath tier
    if (!FS_FileExistsEx(mesh_path, md5_fs_flags) || !FS_FileExistsEx(anim_path, md5_fs_flags)) {
        if (!Com_GameUsesQ1Runtime())
            return;
        if (Q_concat(mesh_path, sizeof(mesh_path), base_path, model_name, ".md5mesh") >= sizeof(mesh_path) ||
            Q_concat(anim_path, sizeof(anim_path), base_path, model_name, ".md5anim") >= sizeof(anim_path))
            return;
        if (!FS_FileExistsEx(mesh_path, md5_fs_flags) || !FS_FileExistsEx(anim_path, md5_fs_flags))
            return;
        q1_adjacent = true;
    }

    size_t watermark = model->hunk.cursize;
    size_t gpu_watermark0 = temp_hunk[0].cursize;
    size_t gpu_watermark1 = temp_hunk[1].cursize;

    if (!MD5_LoadFile(model, mesh_path, md5_fs_flags, MD5_ParseMesh))
        goto fail;
    if (!MD5_LoadFile(model, anim_path, md5_fs_flags, MD5_ParseAnim))
        goto fail;
    if (model->numframes && model->skeleton && model->skeleton->num_frames < (uint32_t)model->numframes) {
        Com_WPrintf("%s has fewer frames than %s (%u < %d); keeping original model\n",
                    anim_path, model->name, model->skeleton->num_frames, model->numframes);
        goto fail;
    }
    if (!MD5_LoadSkins(model, q1_adjacent, base_path, model_name))
        goto fail;

    return;

fail:
    MD5_Free(model->skeleton);
    model->skeleton = NULL;
    Hunk_FreeToWatermark(&model->hunk, watermark);
    if (gl_static.use_gpu_lerp) {
        temp_hunk[0].cursize = gpu_watermark0;
        temp_hunk[1].cursize = gpu_watermark1;
    }
}

#endif  // USE_MD5

static void MOD_Reference(model_t *model)
{
    int i, j;

    // register any images used by the models
    switch (model->type) {
    case MOD_ALIAS:
        for (i = 0; i < model->nummeshes; i++) {
            maliasmesh_t *mesh = &model->meshes[i];
            for (j = 0; j < mesh->numskins; j++)
                mesh->skins[j]->registration_sequence = r_registration_sequence;
        }
#if USE_MD5
        if (model->skeleton)
            for (j = 0; j < model->skeleton->num_skins; j++)
                model->skeleton->skins[j]->registration_sequence = r_registration_sequence;
#endif
        break;
    case MOD_SPRITE:
        for (i = 0; i < model->numframes; i++)
            model->spriteframes[i].image->registration_sequence = r_registration_sequence;
        break;
    case MOD_EMPTY:
        break;
    default:
        Q_assert(!"bad model type");
    }

    model->registration_sequence = r_registration_sequence;
}

#define FIXUP_OFFSET(ptr) ((ptr) = (void *)((uintptr_t)(ptr) - base))

// upload hunk to GPU and free it
static bool MOD_UploadVertexBuffer(model_t *model, memhunk_t *hunk)
{
    const bool check_errors = (sizeof(void *) == 4) ||
                              (gl_showerrors && gl_showerrors->integer > 1) ||
                              (hunk->cursize >= (1024u * 1024u));
    if (check_errors)
        GL_ClearErrors();
    GL_BindBuffer(GL_ARRAY_BUFFER, model->buffers[0]);
    qglBufferData(GL_ARRAY_BUFFER, hunk->cursize, hunk->base, GL_STATIC_DRAW);
    if (check_errors && GL_ShowErrors(__func__))
        return false;

    const uintptr_t base = (uintptr_t)hunk->base;

    for (int i = 0; i < model->nummeshes; i++) {
        maliasmesh_t *mesh = &model->meshes[i];
        if (mesh->verts)
            FIXUP_OFFSET(mesh->verts);
        if (mesh->tcoords)
            FIXUP_OFFSET(mesh->tcoords);
    }

#if USE_MD5
    const md5_model_t *skel = model->skeleton;
    if (skel) {
        for (int i = 0; i < skel->num_meshes; i++) {
            md5_mesh_t *mesh = &skel->meshes[i];
            FIXUP_OFFSET(mesh->vertices);
            FIXUP_OFFSET(mesh->tcoords);
            FIXUP_OFFSET(mesh->weights);
            FIXUP_OFFSET(mesh->jointnums);
        }
    }
#endif

    model->hunk.mapped += hunk->cursize; // for statistics
    if (gl_static.registering)
        hunk->cursize = 0;
    else
        Hunk_Free(hunk);

    return true;
}

static bool MOD_UploadIndexBuffer(model_t *model, memhunk_t *hunk)
{
    const bool check_errors = (sizeof(void *) == 4) ||
                              (gl_showerrors && gl_showerrors->integer > 1) ||
                              (hunk->cursize >= (1024u * 1024u));
    if (check_errors)
        GL_ClearErrors();
    GL_BindBuffer(GL_ELEMENT_ARRAY_BUFFER, model->buffers[1]);
    qglBufferData(GL_ELEMENT_ARRAY_BUFFER, hunk->cursize, hunk->base, GL_STATIC_DRAW);
    if (check_errors && GL_ShowErrors(__func__))
        return false;

    const uintptr_t base = (uintptr_t)hunk->base;

    for (int i = 0; i < model->nummeshes; i++) {
        if (model->meshes[i].indices)
            FIXUP_OFFSET(model->meshes[i].indices);
    }

#if USE_MD5
    const md5_model_t *skel = model->skeleton;
    if (skel)
        for (int i = 0; i < skel->num_meshes; i++)
            FIXUP_OFFSET(skel->meshes[i].indices);
#endif

    model->hunk.mapped += hunk->cursize; // for statistics
    if (gl_static.registering)
        hunk->cursize = 0;
    else
        Hunk_Free(hunk);

    return true;
}

qhandle_t GL_R_RegisterModel(const char *name)
{
    char normalized[MAX_QPATH];
    qhandle_t index;
    size_t namelen;
    model_t *model;
    byte *rawdata;
    int (*load)(model_t *, const void *, size_t);
    int ret = 0;
    uint64_t t_mod_load = 0;

    Q_assert(name);

    // empty names are legal, silently ignore them
    if (!*name)
        return 0;

    if (*name == '*') {
        // inline bsp model
        index = Q_atoi(name + 1);
        return ~index;
    }

    // normalize the path
    namelen = FS_NormalizePathBuffer(normalized, name, MAX_QPATH);

    // this should never happen
    if (namelen >= MAX_QPATH) {
        ret = Q_ERR(ENAMETOOLONG);
        goto fail1;
    }

    // normalized to empty name?
    if (namelen == 0) {
        Com_DPrintf("%s: empty name\n", __func__);
        return 0;
    }

    // see if it's already loaded
    model = MOD_Find(normalized);
    if (model) {
        MOD_Reference(model);
        goto done;
    }

    t_mod_load = R_LoadPerf_BeginStage();

    /* REND-20: direct .glb/.gltf load or drop-in replacement probe */
    {
        char gltf_path[MAX_QPATH] = { 0 };
        const char *ext = COM_FileExtension(normalized);
        bool try_gltf = (ext && (!Q_stricmp(ext, ".glb") || !Q_stricmp(ext, ".gltf")));
        if (try_gltf) {
            Q_strlcpy(gltf_path, normalized, sizeof(gltf_path));
        } else if (R_Gltf_FindReplacementPath(normalized, gltf_path, sizeof(gltf_path))) {
            try_gltf = true;
        }
        if (try_gltf) {
            r_gltf_model_t gm;
            if (R_Gltf_LoadFromVfs(gltf_path, &gm)) {
                model = MOD_Alloc();
                if (model) {
                    memcpy(model->name, normalized, namelen + 1);
                    model->registration_sequence = r_registration_sequence;
                    model->fs_generation = R_TexLru_GetFsGeneration();
                    ret = MOD_LoadGLTF(model, &gm);
                    R_Gltf_Free(&gm);
                    if (ret >= 0) {
                        MOD_ApplyLoadTimeSubdivision(model);
                        Hunk_End(&model->hunk);
                        if (model->type == MOD_ALIAS && gl_static.use_gpu_lerp) {
                            qglGenBuffers(2, model->buffers);
                            if (!MOD_UploadVertexBuffer(model, &temp_hunk[0]) ||
                                !MOD_UploadIndexBuffer(model, &temp_hunk[1])) {
                                MOD_Free(model);
                                ret = Q_ERR_LIBRARY_ERROR;
                                goto fail1;
                            }
                        }
                        MOD_HashInsert(model);
                        R_LoadPerf_EndStage(LOAD_STAGE_MODEL_LOAD, t_mod_load);
                        goto done;
                    }
                    MOD_Free(model);
                } else {
                    R_Gltf_Free(&gm);
                }
            } else if (ext && (!Q_stricmp(ext, ".glb") || !Q_stricmp(ext, ".gltf"))) {
                ret = Q_ERR_INVALID_FORMAT;
                goto fail1;
            }
        }
    }

    Q_strlcpy(s_skm_load_path, normalized, sizeof(s_skm_load_path));
    rawdata = NULL;
    if (Com_GameIsPaintball2()) {
        const char *ext = COM_FileExtension(normalized);
        if (ext && !Q_stricmp(ext, ".md2")) {
            char skm_candidate[MAX_QPATH];
            COM_StripExtension(skm_candidate, normalized, sizeof(skm_candidate));
            if (Q_strlcat(skm_candidate, ".skm", sizeof(skm_candidate)) < sizeof(skm_candidate)) {
                ret = FS_LoadFile(skm_candidate, (void **)&rawdata);
                if (rawdata) {
                    Q_strlcpy(s_skm_load_path, skm_candidate, sizeof(s_skm_load_path));
                }
            }
        }
    }
    if (!rawdata) {
        ret = FS_LoadFile(normalized, (void **)&rawdata);
    }
    if (!rawdata && Com_GameIsSiN()) {
        char sin_resolved[MAX_QPATH];
        Sin_ResolveModelPath(normalized, sin_resolved, sizeof(sin_resolved));
        if (sin_resolved[0] && FS_pathcmp(sin_resolved, normalized)) {
            ret = FS_LoadFile(sin_resolved, (void **)&rawdata);
            if (rawdata)
                Q_strlcpy(s_skm_load_path, sin_resolved, sizeof(s_skm_load_path));
        }
    }
    if (!rawdata)
        goto fail1;

    if (ret < 4) {
        ret = Q_ERR_FILE_TOO_SMALL;
        goto fail2;
    }

    // check ident
    switch (LittleLong(*(uint32_t *)rawdata)) {
    case MD2_IDENT:
        if (ret >= 8 && (LittleLong(((const uint32_t *)rawdata)[1]) & 0xFFFFu) == ANOX_MD2_VERSION)
            load = MOD_LoadAnoxMD2;
        else
            load = MOD_LoadMD2;
        break;
    case ANOX_MDA_IDENT:
        load = MOD_LoadAnoxMDA;
        break;
    case MDX_IDENT:
        load = MOD_LoadMDX;
        break;
#if USE_MD3
    case MD3_IDENT:
        load = MOD_LoadMD3;
        break;
#endif
    case SKM_IDENT:
        load = MOD_LoadSKM;
        break;
    case SIN_SDEF_IDENT:
    case SIN_SBM_IDENT:
        load = MOD_LoadSiNModel;
        break;
    case SIN_SPRT_IDENT:
        load = MOD_LoadSiNSprite;
        break;
    case DKM_IDENT:
        load = MOD_LoadDKM;
        break;
    case SOF_GHB_MAGIC:
        load = MOD_LoadGHB;
        break;
    case SP2_IDENT:
        load = MOD_LoadSP2;
        break;
    case Q1_MDL_IDENT:
    case H2_MDL_IDENT:
        load = MOD_LoadQ1MDL;
        break;
    case Q1_SPR_IDENT:
        load = MOD_LoadQ1SPR;
        break;
    case Q1_BSPVERSION:
    case Q1_BSP2VERSION_2PSB:
    case Q1_BSP2VERSION_BSP2:
        load = MOD_LoadQ1BSPItem;
        break;
    default:
        if (H2_IsFlexModelBuffer(rawdata, (size_t)ret)) {
            load = MOD_LoadFM;
            break;
        }
        ret = Q_ERR_UNKNOWN_FORMAT;
        goto fail2;
    }

    model = MOD_Alloc();
    if (!model) {
        ret = Q_ERR_OUT_OF_SLOTS;
        goto fail2;
    }

    memcpy(model->name, normalized, namelen + 1);
    model->registration_sequence = r_registration_sequence;
    model->fs_generation = R_TexLru_GetFsGeneration();

    ret = load(model, rawdata, ret);

    FS_FreeFile(rawdata);

    if (ret < 0) {
        MOD_Free(model);
        goto fail1;
    }

#if USE_MD5
    // check for an MD5; this requires the MD2/MD3
    // to have loaded first, since we need it for skin names
    if (model->type == MOD_ALIAS && gl_md5_load->integer)
        MOD_LoadMD5(model);
#endif

    if (model->type == MOD_ALIAS
#if USE_MD5
        && !model->skeleton
#endif
    ) {
        MOD_ApplyLoadTimeSubdivision(model);
    }

    Hunk_End(&model->hunk);

    if (model->type == MOD_ALIAS && gl_static.use_gpu_lerp) {
        qglGenBuffers(2, model->buffers);
        if (!MOD_UploadVertexBuffer(model, &temp_hunk[0]) ||
            !MOD_UploadIndexBuffer (model, &temp_hunk[1])) {
            MOD_Free(model);
            ret = Q_ERR_LIBRARY_ERROR;
            goto fail1;
        }
    }

    MOD_HashInsert(model);
    R_LoadPerf_EndStage(LOAD_STAGE_MODEL_LOAD, t_mod_load);
    if (!gl_static.registering)
        MOD_UpdateAssetResidency(0);

done:
    index = (model - r_models) + 1;
    return index;

fail2:
    FS_FreeFile(rawdata);
fail1:
    if (t_mod_load) {
        R_LoadPerf_EndStage(LOAD_STAGE_MODEL_LOAD, t_mod_load);
        t_mod_load = 0;
    }
    MOD_PrintError(normalized, ret);

    if (gl_static.use_gpu_lerp) {
        if (gl_static.registering) {
            temp_hunk[0].cursize = 0;
            temp_hunk[1].cursize = 0;
        } else {
            Hunk_Free(&temp_hunk[0]);
            Hunk_Free(&temp_hunk[1]);
        }
    }
    return 0;
}

model_t *MOD_ForHandle(qhandle_t h)
{
    model_t *model;

    if (!h)
        return NULL;

    Q_assert(h > 0 && h <= r_numModels);
    model = &r_models[h - 1];
    if (!model->type)
        return NULL;

    return model;
}

void MOD_Init(void)
{
    Q_assert(!r_numModels);
    r_model_free_hint = 0;
    r_model_lru_mb = Cvar_Get("r_model_lru_mb", "-1", CVAR_ARCHIVE);

    // set defaults
    gl_static.use_gpu_lerp = false;
    gl_static.hunk_align   = 64;

    cvar_t *gl_gpulerp = Cvar_Get("gl_gpulerp", "1", 0);
    gl_gpulerp->flags &= ~CVAR_FILES;

    if (!(gl_config.caps & QGL_CAP_CLIENT_VA)) {
        // MUST use GPU lerp if using core profile
        Q_assert(gl_static.use_shaders);
        gl_static.use_gpu_lerp = true;
    } else if (gl_static.use_shaders) {
        // restrict `auto' to GL 4.3 and higher
        int minval = 1 + !(gl_config.caps & QGL_CAP_SHADER_STORAGE);
        gl_static.use_gpu_lerp = gl_gpulerp->integer >= minval;
        gl_gpulerp->flags |= CVAR_FILES;
    }

#if USE_MD5
    // prefer shader storage, but support buffer textures as fallback.
    // if neither are supported and GPU lerp is enabled, disable MD5.
    if (gl_static.use_gpu_lerp && gl_md5_load->integer) {
        if (gl_config.caps & QGL_CAP_SHADER_STORAGE) {
            gl_static.hunk_align = max(16, gl_config.ssbo_align);
        } else if (!(gl_config.caps & QGL_CAP_BUFFER_TEXTURE)) {
            Com_WPrintf("Animating MD5 models on GPU is not supported "
                        "on this system. MD5 models will be disabled.\n");
            Cvar_Set("gl_md5_load", "0");
        }
    }
#endif

    Com_DPrintf("GPU lerp %s\n", gl_static.use_gpu_lerp ?
                (gl_config.caps & QGL_CAP_SHADER_STORAGE) ? "enabled (shader storage)" :
                (gl_config.caps & QGL_CAP_BUFFER_TEXTURE) ? "enabled (buffer texture)" :
                "enabled" : "disabled");

    Cmd_AddCommand("modellist", MOD_List_f);
}

void MOD_Shutdown(void)
{
    MOD_FreeAll();
    Cmd_RemoveCommand("modellist");
}
