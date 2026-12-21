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

You should have received a copy of the GNU General Public License along
with this program; if not, write to the Free Software Foundation, Inc.,
51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
*/

/*
 * REND-10: OpenGL PBR companion texture loader/synthesizer, split-sum BRDF
 * LUT, skybox GGX prefiltered IBL environment, and box-parallax probe UBO.
 */

#include "gl.h"
#include "common/files.h"
#include "q1/q1_bsp.h"
#include "renderer/blue_noise.h"
#include "renderer/image_codec.h"
#include "renderer/light_cookies.h"
#include "renderer/material.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    vec4_t            header; /* x = probe_count, y = has_deluxemap, z/w = pad */
    r_pbr_probe_gpu_t probes[R_PBR_MAX_PROBES];
} gl_pbr_probes_ubo_t;

typedef struct {
    bool     initialized;
    bool     gpu_resources_ready;
    bool     brdf_ready;
    bool     sky_dirty;
    char     sky_name[MAX_QPATH];
    GLuint   probes_ubo;
    uint32_t probes_gen;
    int      last_mode;
    GLuint   cookie_atlas_tex;
    GLuint   cookie_dummy_tex;
    uint32_t cookie_atlas_gen;
    int      cookie_atlas_layers;
} gl_pbr_state_t;

static gl_pbr_state_t gl_pbr;

static void gl_pbr_upload_linear_rgba8(GLuint tex, const byte *rgba, int w, int h,
                                       bool repeat, bool mipmaps)
{
    GL_ForceTexture(TMU_NORMALMAP, tex);
    qglTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    if (mipmaps && qglGenerateMipmap && (w > 1 || h > 1)) {
        qglGenerateMipmap(GL_TEXTURE_2D);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    } else {
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    }
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    GLint wrap = repeat ? GL_REPEAT : GL_CLAMP_TO_EDGE;
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap);
}

static bool gl_pbr_decode_vfs_rgba(const char *path, int *out_w, int *out_h, byte **out_rgba)
{
    if (!path || !path[0] || !out_w || !out_h || !out_rgba) {
        return false;
    }
    *out_w = 0;
    *out_h = 0;
    *out_rgba = NULL;

    byte *raw = NULL;
    int len = FS_LoadFile(path, (void **)&raw);
    if (len <= 0 || !raw) {
        return false;
    }
    const char *ext = COM_FileExtension(path);
    bool ok = R_ImageCodec_DecodeMemoryMalloc(raw, (size_t)len, ext,
                                              out_w, out_h, out_rgba, NULL);
    FS_FreeFile(raw);
    return ok;
}

static void gl_pbr_ensure_defaults(void)
{
    if (gl_pbr.gpu_resources_ready || !gl_static.use_shaders) {
        return;
    }

    static const byte flat_norm[4] = { 128, 128, 255, 128 };
    static const byte def_orm[4]   = { 255, 217, 0, 255 };
    static const byte def_dlx[4]   = { 128, 128, 255, 0 };

    gl_pbr_upload_linear_rgba8(TEXNUM_PBR_FLAT_NORMAL, flat_norm, 1, 1, true, false);
    gl_pbr_upload_linear_rgba8(TEXNUM_PBR_DEFAULT_ORM, def_orm, 1, 1, true, false);
    gl_pbr_upload_linear_rgba8(TEXNUM_PBR_DELUXE_DEFAULT, def_dlx, 1, 1, false, false);

    if (!gl_pbr.brdf_ready) {
        const int sz = R_PBR_BRDF_LUT_SIZE;
        float *lut = (float *)malloc((size_t)sz * (size_t)sz * 4u * sizeof(float));
        if (lut) {
            R_IBL_GenerateBrdfLut(sz, lut);
            R_BlueNoise_PackIntoBrdfLut(lut, sz);
            GL_ForceTexture(TMU_BRDF_LUT, TEXNUM_PBR_BRDF_LUT);
            if (!gl_config.ver_es || gl_config.ver_es >= QGL_VER(3, 0)) {
                qglTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, sz, sz, 0,
                              GL_RGBA, GL_FLOAT, lut);
            } else {
                byte *lut8 = (byte *)malloc((size_t)sz * (size_t)sz * 4u);
                if (lut8) {
                    for (int i = 0; i < sz * sz * 4; ++i) {
                        int v = (int)(Q_clipf(lut[i], 0.0f, 1.0f) * 255.0f + 0.5f);
                        lut8[i] = (byte)Q_clip(v, 0, 255);
                    }
                    qglTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, sz, sz, 0,
                                  GL_RGBA, GL_UNSIGNED_BYTE, lut8);
                    free(lut8);
                }
            }
            qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            free(lut);
            gl_pbr.brdf_ready = true;
        }
    }

    if (!gl_pbr.probes_ubo && qglGenBuffers) {
        qglGenBuffers(1, &gl_pbr.probes_ubo);
        if (gl_pbr.probes_ubo) {
            gl_pbr_probes_ubo_t empty;
            memset(&empty, 0, sizeof(empty));
            qglBindBuffer(GL_UNIFORM_BUFFER, gl_pbr.probes_ubo);
            qglBufferData(GL_UNIFORM_BUFFER, sizeof(empty), &empty, GL_DYNAMIC_DRAW);
            qglBindBufferBase(GL_UNIFORM_BUFFER, UBO_PBR_PROBES, gl_pbr.probes_ubo);
            qglBindBuffer(GL_UNIFORM_BUFFER, gls.currentbuffer[GLB_UBO]);
        }
    }

    gl_pbr.gpu_resources_ready = true;
    gl_pbr.sky_dirty = true;
}

static void gl_pbr_rebuild_sky_ibl(void)
{
    if (!gl_pbr.gpu_resources_ready) {
        return;
    }

    static const char *const suf[6] = { "rt", "bk", "lf", "ft", "up", "dn" };
    static const struct { const char *ext; uint32_t bit; } exts[5] = {
        { "ktx2", FS_EXT_BIT_KTX2 },
        { "dds",  FS_EXT_BIT_DDS  },
        { "png",  FS_EXT_BIT_PNG  },
        { "tga",  FS_EXT_BIT_TGA  },
        { "pcx",  FS_EXT_BIT_PCX  },
    };
    byte *faces[6] = { NULL, NULL, NULL, NULL, NULL, NULL };
    int fw[6] = { 0, 0, 0, 0, 0, 0 };
    int fh[6] = { 0, 0, 0, 0, 0, 0 };
    bool any_face = false;

    if (gl_pbr.sky_name[0] && Q_stricmp(gl_pbr.sky_name, "classic")) {
        char stem[MAX_QPATH];
        char path[MAX_QPATH];
        for (int i = 0; i < 6; ++i) {
            if (Q_snprintf(stem, sizeof(stem), "env/%s%s", gl_pbr.sky_name, suf[i]) >= sizeof(stem)) {
                continue;
            }
            uint32_t mask = FS_QueryStemExts(stem, FS_TYPE_ANY);
            for (size_t e = 0; e < q_countof(exts); ++e) {
                if (!(mask & exts[e].bit)) {
                    continue;
                }
                if (Q_snprintf(path, sizeof(path), "%s.%s", stem, exts[e].ext) >= sizeof(path)) {
                    continue;
                }
                if (gl_pbr_decode_vfs_rgba(path, &fw[i], &fh[i], &faces[i])) {
                    any_face = true;
                    break;
                }
            }
        }
    }

    const int ew = R_PBR_IBL_ENV_WIDTH;
    const int eh = R_PBR_IBL_ENV_HEIGHT;
    const int mips = R_PBR_IBL_MIP_COUNT;
    size_t total_floats = R_IBL_CalcEnvMipFloats(ew, eh, mips);
    float *env_data = (float *)malloc(total_floats * sizeof(float));
    if (env_data) {
        const byte *const face_ptrs[6] = {
            faces[0], faces[1], faces[2], faces[3], faces[4], faces[5]
        };
        R_IBL_GenerateEnvFromSkybox(any_face ? face_ptrs : NULL, fw, fh,
                                    ew, eh, mips, env_data, NULL);

        GL_ForceTexture(TMU_IBL_ENV, TEXNUM_PBR_IBL_ENV);
        const GLint env_ifmt = (gl_config.ver_es && gl_config.ver_es < QGL_VER(3, 0))
                                   ? GL_RGBA : GL_RGBA16F;
        const float *cursor = env_data;
        int w = ew, h = eh;
        for (int m = 0; m < mips; ++m) {
            qglTexImage2D(GL_TEXTURE_2D, m, env_ifmt, w, h, 0,
                          GL_RGBA, GL_FLOAT, cursor);
            cursor += (size_t)w * (size_t)h * 4u;
            w = max(w >> 1, 1);
            h = max(h >> 1, 1);
        }
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, mips - 1);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        free(env_data);
    }

    for (int i = 0; i < 6; ++i) {
        free(faces[i]);
    }

    R_Material_SetSkyIblValid(any_face);
    gl_pbr.sky_dirty = false;
}

void GL_PBR_UpdateSkyIblFromFaces(const byte *const faces_rgba[6],
                                  const int face_w[6],
                                  const int face_h[6])
{
    if (!gl_pbr.gpu_resources_ready || !faces_rgba || !face_w || !face_h) {
        return;
    }

    const int ew = R_PBR_IBL_ENV_WIDTH;
    const int eh = R_PBR_IBL_ENV_HEIGHT;
    const int mips = R_PBR_IBL_MIP_COUNT;
    size_t total_floats = R_IBL_CalcEnvMipFloats(ew, eh, mips);
    float *env_data = (float *)malloc(total_floats * sizeof(float));
    if (!env_data) {
        return;
    }

    R_IBL_GenerateEnvFromSkybox(faces_rgba, face_w, face_h,
                                ew, eh, mips, env_data, NULL);

    GL_ForceTexture(TMU_IBL_ENV, TEXNUM_PBR_IBL_ENV);
    const GLint env_ifmt = (gl_config.ver_es && gl_config.ver_es < QGL_VER(3, 0))
                               ? GL_RGBA : GL_RGBA16F;
    const float *cursor = env_data;
    int w = ew, h = eh;
    for (int m = 0; m < mips; ++m) {
        qglTexImage2D(GL_TEXTURE_2D, m, env_ifmt, w, h, 0,
                      GL_RGBA, GL_FLOAT, cursor);
        cursor += (size_t)w * (size_t)h * 4u;
        w = max(w >> 1, 1);
        h = max(h >> 1, 1);
    }
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, mips - 1);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    free(env_data);

    R_Material_SetSkyIblValid(true);
    gl_pbr.sky_dirty = false;
}

void GL_PBR_Init(void)
{
    memset(&gl_pbr, 0, sizeof(gl_pbr));
    gl_pbr.initialized = true;
    gl_pbr.sky_dirty = true;
}

static void gl_pbr_release_gpu_textures(image_t *image, bool clear_mat_meta)
{
    if (!image) {
        return;
    }
    GLuint del[2] = { 0, 0 };
    int n = 0;
    if (image->texnum_normal) {
        if (gls.texnums[TMU_NORMALMAP] == image->texnum_normal) {
            gls.texnums[TMU_NORMALMAP] = 0;
        }
        del[n++] = image->texnum_normal;
        image->texnum_normal = 0;
    }
    if (image->texnum_orm) {
        if (gls.texnums[TMU_ORMMAP] == image->texnum_orm) {
            gls.texnums[TMU_ORMMAP] = 0;
        }
        del[n++] = image->texnum_orm;
        image->texnum_orm = 0;
    }
    if (n > 0 && qglDeleteTextures) {
        qglDeleteTextures(n, del);
    }
    image->pbr_flags = 0;
    image->pbr_built_mode = 0;
    image->pbr_vram_bytes = 0;
    image->pbr_roughness = 0.85f;
    image->pbr_metallic = 0.0f;
    image->pbr_normal_scale = 1.0f;
    image->pbr_parallax_scale = 0.0f;
    image->pbr_ior = 1.5f;
    image->pbr_emissive_scale = 1.0f;

    qhandle_t h = (qhandle_t)(image - r_images);
    r_material_t *mat = R_Material_FindByHandle(h);
    if (mat) {
        mat->normal_handle = 0;
        mat->orm_handle = 0;
        mat->pbr_vram_bytes = 0;
        if (clear_mat_meta) {
            mat->flags &= ~(R_MAT_FLAG_HAS_NORMAL | R_MAT_FLAG_HAS_ORM |
                            R_MAT_FLAG_HAS_HEIGHT | R_MAT_FLAG_AUTHORED_PBR |
                            R_MAT_FLAG_SYNTH_PBR);
            mat->source = R_MAT_SRC_LEGACY;
            mat->authored_normal_path[0] = '\0';
            mat->authored_mr_path[0] = '\0';
        } else {
            mat->flags &= ~(R_MAT_FLAG_HAS_NORMAL | R_MAT_FLAG_HAS_ORM |
                            R_MAT_FLAG_HAS_HEIGHT | R_MAT_FLAG_SYNTH_PBR);
        }
    }
}

void GL_PBR_ReleaseImageTextures(image_t *image)
{
    gl_pbr_release_gpu_textures(image, true);
}

static void gl_pbr_release_all_resources_ex(bool clear_mat_meta)
{
    for (int i = R_NUM_AUTO_IMG; i < r_numImages; ++i) {
        image_t *img = &r_images[i];
        if (img->name[0] && (img->texnum_normal || img->texnum_orm || img->pbr_built_mode)) {
            gl_pbr_release_gpu_textures(img, clear_mat_meta);
        }
    }
    if (gl_pbr.probes_ubo && qglDeleteBuffers) {
        GL_DeleteBuffers(1, &gl_pbr.probes_ubo);
        gl_pbr.probes_ubo = 0;
    }
    gl_pbr.gpu_resources_ready = false;
    gl_pbr.brdf_ready = false;
    gl_pbr.probes_gen = 0;
    gl_pbr.sky_dirty = true;
    R_Material_SetSkyIblValid(false);
}

void GL_PBR_ReleaseAllResources(void)
{
    gl_pbr_release_all_resources_ex(true);
}

void GL_LightCookies_Shutdown(void)
{
    if (gl_pbr.cookie_atlas_tex) {
        if (qglDeleteTextures) {
            qglDeleteTextures(1, &gl_pbr.cookie_atlas_tex);
        }
        gl_pbr.cookie_atlas_tex = 0;
    }
    if (gl_pbr.cookie_dummy_tex) {
        if (qglDeleteTextures) {
            qglDeleteTextures(1, &gl_pbr.cookie_dummy_tex);
        }
        gl_pbr.cookie_dummy_tex = 0;
    }
    gl_pbr.cookie_atlas_gen = 0;
    gl_pbr.cookie_atlas_layers = 0;
    gls.texnum_light_cookies = 0;
}

void GL_LightCookies_BeginFrame(void)
{
    if (!gl_static.use_shaders || !qglTexImage3D) {
        Vector4Clear(gls.u_block.r15_cookies);
        return;
    }

    r_light_cookies_params_t cp;
    R_LightCookies_GetParams(&cp);
    const bool want = cp.cookies_enabled || cp.ies_enabled;
    if (!want) {
        if (gl_pbr.cookie_atlas_tex && qglDeleteTextures) {
            if (gls.texnum_light_cookies == gl_pbr.cookie_atlas_tex) {
                gls.texnum_light_cookies = 0;
            }
            qglDeleteTextures(1, &gl_pbr.cookie_atlas_tex);
            gl_pbr.cookie_atlas_tex = 0;
            gl_pbr.cookie_atlas_gen = 0;
            gl_pbr.cookie_atlas_layers = 0;
        }
        Vector4Set(gls.u_block.r15_cookies, 0.0f, 0.0f, glr.fd.time,
                   cp.coronas_enabled ? 1.0f : 0.0f);
        gls.u_block_dirty = true;
        return;
    }

    int dim = 0, layers = 0;
    uint32_t gen = 0;
    const byte *rgba = R_LightCookies_GetAtlasRgba(&dim, &layers, &gen);
    if (!rgba || dim <= 0 || layers <= 0) {
        Vector4Set(gls.u_block.r15_cookies, 0.0f, 0.0f, glr.fd.time,
                   cp.coronas_enabled ? 1.0f : 0.0f);
        gls.u_block_dirty = true;
        return;
    }

    if (!gl_pbr.cookie_atlas_tex || gl_pbr.cookie_atlas_gen != gen ||
        gl_pbr.cookie_atlas_layers != layers) {
        if (!gl_pbr.cookie_atlas_tex) {
            qglGenTextures(1, &gl_pbr.cookie_atlas_tex);
        }
        if (gl_pbr.cookie_atlas_tex) {
            GL_ActiveTexture(TMU_LIGHT_COOKIES);
            qglBindTexture(GL_TEXTURE_2D_ARRAY, gl_pbr.cookie_atlas_tex);
            gls.texnum_light_cookies = gl_pbr.cookie_atlas_tex;
            qglTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8,
                          dim, dim, layers, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
            qglTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            qglTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            qglTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            qglTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            gl_pbr.cookie_atlas_gen = gen;
            gl_pbr.cookie_atlas_layers = layers;
        }
    }

    Vector4Set(gls.u_block.r15_cookies,
               gl_pbr.cookie_atlas_tex ? 1.0f : 0.0f,
               (float)gl_pbr.cookie_atlas_layers,
               glr.fd.time,
               cp.coronas_enabled ? 1.0f : 0.0f);
    gls.u_block_dirty = true;
}

void GL_LightCookies_Bind(void)
{
    if (!gl_static.use_shaders || !qglTexImage3D) {
        return;
    }
    GLuint tex = gl_pbr.cookie_atlas_tex;
    if (!tex) {
        if (!gl_pbr.cookie_dummy_tex) {
            static const byte white[4] = { 255, 255, 255, 255 };
            qglGenTextures(1, &gl_pbr.cookie_dummy_tex);
            if (gl_pbr.cookie_dummy_tex) {
                GL_ActiveTexture(TMU_LIGHT_COOKIES);
                qglBindTexture(GL_TEXTURE_2D_ARRAY, gl_pbr.cookie_dummy_tex);
                gls.texnum_light_cookies = gl_pbr.cookie_dummy_tex;
                qglTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, 1, 1, 1, 0,
                              GL_RGBA, GL_UNSIGNED_BYTE, white);
                qglTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
                qglTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
                qglTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                qglTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            }
        }
        tex = gl_pbr.cookie_dummy_tex;
    }
    if (tex) {
        if (gls.texnum_light_cookies != tex) {
            GL_ActiveTexture(TMU_LIGHT_COOKIES);
            qglBindTexture(GL_TEXTURE_2D_ARRAY, tex);
            gls.texnum_light_cookies = tex;
        }
        GL_BindSampler(TMU_LIGHT_COOKIES, 0);
    }
}

void GL_PBR_Shutdown(void)
{
    GL_LightCookies_Shutdown();
    GL_PBR_ReleaseAllResources();
    memset(&gl_pbr, 0, sizeof(gl_pbr));
}

void GL_PBR_OnSkyChanged(const char *sky_name)
{
    if (!sky_name) {
        sky_name = "";
    }
    if (Q_stricmp(gl_pbr.sky_name, sky_name) != 0) {
        Q_strlcpy(gl_pbr.sky_name, sky_name, sizeof(gl_pbr.sky_name));
        gl_pbr.sky_dirty = true;
    }
}

static bool gl_pbr_readback_diffuse(image_t *image, int *out_w, int *out_h, byte **out_rgba)
{
    if (!image || !out_w || !out_h || !out_rgba) {
        return false;
    }
    *out_w = 0;
    *out_h = 0;
    *out_rgba = NULL;

    if (IMG_DecodeRgbaForPbr(image, out_w, out_h, out_rgba)) {
        return true;
    }

    /* Fallback for Q1/Hexen2 BSP-embedded miptex textures */
    const bsp_t *bsp = gl_static.world.cache;
    if (bsp && bsp->q1_data && bsp->q1_data->miptex && bsp->q1_data->num_miptex > 0) {
        const q1_miptex_t *found_mt = NULL;
        if (Q_strncasecmp(image->name, "*q1tex_", 7) == 0) {
            unsigned chk = 0;
            int idx = -1;
            if (sscanf(image->name + 7, "%x_%d_", &chk, &idx) == 2 &&
                idx >= 0 && idx < bsp->q1_data->num_miptex) {
                const q1_miptex_t *mt = &bsp->q1_data->miptex[idx];
                if (mt->rgba && mt->width > 0 && mt->height > 0) {
                    found_mt = mt;
                }
            }
        }
        if (!found_mt) {
            const char *slash = strrchr(image->name, '/');
            const char *base = slash ? slash + 1 : image->name;
            char stem[MAX_QPATH];
            COM_StripExtension(stem, base, sizeof(stem));
            for (int i = 0; i < bsp->q1_data->num_miptex; ++i) {
                const q1_miptex_t *mt = &bsp->q1_data->miptex[i];
                if (!mt->rgba || mt->width <= 0 || mt->height <= 0) {
                    continue;
                }
                if (Q_stricmp(mt->name, stem) == 0 || Q_stricmp(mt->name, base) == 0) {
                    found_mt = mt;
                    break;
                }
            }
        }
        if (found_mt) {
            size_t bytes = (size_t)found_mt->width * (size_t)found_mt->height * 4u;
            byte *copy = (byte *)malloc(bytes);
            if (!copy) {
                return false;
            }
            memcpy(copy, found_mt->rgba, bytes);
            *out_w = found_mt->width;
            *out_h = found_mt->height;
            *out_rgba = copy;
            return true;
        }
    }
    return false;
}

void GL_PBR_EnsureImage(image_t *image, const byte *opt_diffuse_rgba,
                        int opt_w, int opt_h,
                        surfflags_t surf_flags, int step_id)
{
    if (!image || !image->name[0] || (!image->texnum && (!opt_diffuse_rgba || opt_w <= 0 || opt_h <= 0))) {
        return;
    }
    if (image->type != IT_WALL && image->type != IT_SKIN) {
        return;
    }
    const int mode = R_Material_GetMode();
    if (mode <= R_PBR_MODE_OFF) {
        return;
    }
    if (image->pbr_built_mode == mode) {
        return;
    }
    if (image->pbr_built_mode > 0) {
        gl_pbr_release_gpu_textures(image, false);
    }

    gl_pbr_ensure_defaults();

    qhandle_t handle = (qhandle_t)(image - r_images);
    r_material_t *mat = R_Material_Register(image->name, (imagetype_t)image->type,
                                            surf_flags, step_id, handle);

    r_mat_override_t ovr;
    bool has_mat = R_Material_LoadMatFile(image->name, &ovr);
    r_mat_companion_paths_t comp;
    bool has_comp = R_Material_DiscoverCompanions(image->name, (imagetype_t)image->type,
                                                  has_mat ? &ovr : NULL, &comp);

    image->pbr_roughness      = 0.85f;
    image->pbr_metallic       = 0.0f;
    image->pbr_normal_scale   = 1.0f;
    image->pbr_parallax_scale = 0.0f;
    image->pbr_ior                 = 1.5f;
    image->pbr_emissive_scale      = 1.0f;
    image->pbr_sss_strength        = 0.0f;
    VectorSet(image->pbr_sss_color, 1.0f, 0.35f, 0.22f);
    image->pbr_clearcoat_strength  = 0.0f;
    image->pbr_clearcoat_roughness = 0.12f;
    image->pbr_wetness_scale       = 1.0f;
    image->pbr_flags               = 0;

    if (has_mat && mat) {
        R_Material_ApplyOverride(mat, &ovr, R_MAT_SRC_MAT_FILE);
        image->pbr_roughness           = mat->roughness;
        image->pbr_metallic            = mat->metallic;
        image->pbr_normal_scale        = mat->normal_scale;
        image->pbr_parallax_scale      = mat->parallax_scale;
        image->pbr_ior                 = mat->ior;
        image->pbr_emissive_scale      = mat->emissive_scale;
        image->pbr_sss_strength        = mat->subsurface_strength;
        VectorCopy(mat->subsurface_color, image->pbr_sss_color);
        image->pbr_clearcoat_strength  = mat->clearcoat_strength;
        image->pbr_clearcoat_roughness = mat->clearcoat_roughness;
        image->pbr_wetness_scale       = mat->wetness_scale;
        image->pbr_flags              |= mat->flags;
    } else if (mat && (mat->flags & R_MAT_FLAG_AUTHORED_PBR)) {
        image->pbr_roughness           = mat->roughness;
        image->pbr_metallic            = mat->metallic;
        image->pbr_normal_scale        = mat->normal_scale;
        image->pbr_parallax_scale      = mat->parallax_scale;
        image->pbr_ior                 = mat->ior;
        image->pbr_emissive_scale      = mat->emissive_scale;
        image->pbr_sss_strength        = mat->subsurface_strength;
        VectorCopy(mat->subsurface_color, image->pbr_sss_color);
        image->pbr_clearcoat_strength  = mat->clearcoat_strength;
        image->pbr_clearcoat_roughness = mat->clearcoat_roughness;
        image->pbr_wetness_scale       = mat->wetness_scale;
        image->pbr_flags              |= mat->flags;
        if (!has_comp) {
            if (mat->authored_normal_path[0]) {
                Q_strlcpy(comp.normal_path, mat->authored_normal_path, sizeof(comp.normal_path));
                has_comp = true;
            }
            if (mat->authored_mr_path[0]) {
                Q_strlcpy(comp.orm_path, mat->authored_mr_path, sizeof(comp.orm_path));
                comp.orm_layout = R_ORM_LAYOUT_ORM;
                has_comp = true;
            }
        }
    }

    uint32_t vram = 0;

    if (has_comp) {
        /* 1. Normal + Height map */
        byte *norm_raw = NULL, *h_raw = NULL, *norm_packed = NULL;
        int nw = 0, nh = 0, hw = 0, hh = 0, out_w = 0, out_h = 0;
        bool has_h = false;
        if (comp.normal_path[0]) {
            gl_pbr_decode_vfs_rgba(comp.normal_path, &nw, &nh, &norm_raw);
        }
        if (comp.height_path[0]) {
            gl_pbr_decode_vfs_rgba(comp.height_path, &hw, &hh, &h_raw);
        }
        if (R_Material_BuildNormalHeightRgba(norm_raw, nw, nh, comp.normal_is_bump,
                                             comp.normal_dx_y || ((image->pbr_flags & R_MAT_FLAG_DX_NORMAL_Y) != 0),
                                             h_raw, hw, hh,
                                             &out_w, &out_h, &norm_packed, &has_h)) {
            qglGenTextures(1, &image->texnum_normal);
            if (image->texnum_normal) {
                gl_pbr_upload_linear_rgba8(image->texnum_normal, norm_packed, out_w, out_h, true, true);
                image->pbr_flags |= R_MAT_FLAG_HAS_NORMAL | R_MAT_FLAG_AUTHORED_PBR;
                if (has_h) {
                    image->pbr_flags |= R_MAT_FLAG_HAS_HEIGHT;
                    if (image->pbr_parallax_scale <= 0.0f) {
                        image->pbr_parallax_scale = 0.03f;
                    }
                }
                vram += (uint32_t)((size_t)out_w * (size_t)out_h * 4u * 4u / 3u);
            }
        }
        free(norm_raw);
        free(h_raw);
        free(norm_packed);

        /* 2. ORM / Roughness / Metallic / AO / Spec / Gloss packed into single ORM */
        byte *orm_raw = NULL, *ao_raw = NULL, *r_raw = NULL, *m_raw = NULL, *s_raw = NULL, *g_raw = NULL;
        byte *orm_packed = NULL;
        int ow = 0, oh = 0, aw = 0, ah = 0, rw = 0, rh = 0, mw = 0, mh = 0, sw = 0, sh = 0, gw = 0, gh = 0;
        if (comp.orm_path[0])       gl_pbr_decode_vfs_rgba(comp.orm_path, &ow, &oh, &orm_raw);
        if (comp.ao_path[0])        gl_pbr_decode_vfs_rgba(comp.ao_path, &aw, &ah, &ao_raw);
        if (comp.roughness_path[0]) gl_pbr_decode_vfs_rgba(comp.roughness_path, &rw, &rh, &r_raw);
        if (comp.metallic_path[0])  gl_pbr_decode_vfs_rgba(comp.metallic_path, &mw, &mh, &m_raw);
        if (comp.spec_path[0])      gl_pbr_decode_vfs_rgba(comp.spec_path, &sw, &sh, &s_raw);
        if (comp.gloss_path[0])     gl_pbr_decode_vfs_rgba(comp.gloss_path, &gw, &gh, &g_raw);

        if (R_Material_PackOrmRgba(orm_raw, ow, oh, comp.orm_layout,
                                   ao_raw, aw, ah, r_raw, rw, rh, m_raw, mw, mh,
                                   s_raw, sw, sh, g_raw, gw, gh,
                                   &out_w, &out_h, &orm_packed)) {
            qglGenTextures(1, &image->texnum_orm);
            if (image->texnum_orm) {
                gl_pbr_upload_linear_rgba8(image->texnum_orm, orm_packed, out_w, out_h, true, true);
                image->pbr_flags |= R_MAT_FLAG_HAS_ORM | R_MAT_FLAG_AUTHORED_PBR;
                /* When ORM map supplies roughness/metallic, default scalar multipliers to 1.0
                 * unless .mat explicitly specified a factor. */
                if (!has_mat || !ovr.has_roughness) image->pbr_roughness = 1.0f;
                if (!has_mat || !ovr.has_metallic)  image->pbr_metallic  = 1.0f;
                vram += (uint32_t)((size_t)out_w * (size_t)out_h * 4u * 4u / 3u);
            }
        }
        free(orm_raw);
        free(ao_raw);
        free(r_raw);
        free(m_raw);
        free(s_raw);
        free(g_raw);
        free(orm_packed);
    } else if (mode >= R_PBR_MODE_HEURISTIC && !has_mat &&
               !(image->pbr_flags & R_MAT_FLAG_AUTHORED_PBR)) {
        /* Bounded stock PBR synthesis (r_pbr 2) */
        byte *readback = NULL;
        const byte *src_rgba = opt_diffuse_rgba;
        int sw = opt_w, sh = opt_h;
        if (!src_rgba || sw <= 0 || sh <= 0) {
            if (gl_pbr_readback_diffuse(image, &sw, &sh, &readback)) {
                src_rgba = readback;
            }
        }
        if (src_rgba && sw > 0 && sh > 0) {
            byte *snorm = NULL, *sorm = NULL;
            int dw = 0, dh = 0;
            r_mat_heuristic_class_t cls = R_MAT_CLASS_DEFAULT;
            if (R_Material_SynthesizeHeuristicRgba(image->name, surf_flags, step_id,
                                                   src_rgba, sw, sh, R_Material_MaxSynthDim(),
                                                   &dw, &dh, &snorm, &sorm, &cls)) {
                qglGenTextures(1, &image->texnum_normal);
                qglGenTextures(1, &image->texnum_orm);
                if (image->texnum_normal && image->texnum_orm) {
                    gl_pbr_upload_linear_rgba8(image->texnum_normal, snorm, dw, dh, true, true);
                    gl_pbr_upload_linear_rgba8(image->texnum_orm, sorm, dw, dh, true, true);
                    image->pbr_flags |= R_MAT_FLAG_HAS_NORMAL | R_MAT_FLAG_HAS_ORM |
                                        R_MAT_FLAG_HAS_HEIGHT | R_MAT_FLAG_SYNTH_PBR;
                    image->pbr_roughness = 1.0f;
                    image->pbr_metallic = 1.0f;
                    image->pbr_parallax_scale = 0.015f;
                    R_Material_HeuristicExtendedParams(image->name, surf_flags, step_id, cls,
                                                       &image->pbr_sss_strength,
                                                       image->pbr_sss_color,
                                                       &image->pbr_clearcoat_strength,
                                                       &image->pbr_clearcoat_roughness,
                                                       &image->pbr_wetness_scale);
                    vram += (uint32_t)((size_t)dw * (size_t)dh * 8u * 4u / 3u);
                    if (mat) {
                        mat->heuristic_class = cls;
                        mat->source = R_MAT_SRC_HEURISTIC;
                        mat->subsurface_strength = image->pbr_sss_strength;
                        VectorCopy(image->pbr_sss_color, mat->subsurface_color);
                        mat->clearcoat_strength = image->pbr_clearcoat_strength;
                        mat->clearcoat_roughness = image->pbr_clearcoat_roughness;
                        mat->wetness_scale = image->pbr_wetness_scale;
                    }
                } else {
                    GL_PBR_ReleaseImageTextures(image);
                }
            }
            free(snorm);
            free(sorm);
        }
        free(readback);
    }

    image->pbr_vram_bytes = vram;
    image->pbr_built_mode = mode;

    if (mat) {
        mat->flags |= image->pbr_flags | (image->texnum2 ? R_MAT_FLAG_HAS_GLOW : 0u);
        mat->pbr_vram_bytes = vram;
        if (image->texnum_normal) mat->normal_handle = handle;
        if (image->texnum_orm)    mat->orm_handle    = handle;
        if (has_comp && mat->source == R_MAT_SRC_LEGACY) {
            mat->source = R_MAT_SRC_COMPANION;
        }
    }
}

void GL_PBR_BeginFrame(void)
{
    GL_LightCookies_BeginFrame();
    r_pbr_frame_params_t p;
    R_Material_GetFrameParams(&p);

    const bool can_pbr = gl_static.use_shaders && gl_backend &&
                         gl_backend->use_per_pixel_lighting &&
                         gl_backend->use_per_pixel_lighting();
    const int eff_mode = can_pbr ? p.pbr_mode : R_PBR_MODE_OFF;

    if (eff_mode <= R_PBR_MODE_OFF) {
        const bool want_liq_ibl = gl_static.use_shaders && R_Liquids_WantsIBL();
        if (gl_pbr.last_mode > R_PBR_MODE_OFF) {
            if (want_liq_ibl) {
                for (int i = R_NUM_AUTO_IMG; i < r_numImages; ++i) {
                    if (r_images[i].name[0] &&
                        (r_images[i].texnum_normal || r_images[i].texnum_orm ||
                         r_images[i].pbr_built_mode)) {
                        gl_pbr_release_gpu_textures(&r_images[i], false);
                    }
                }
            } else {
                gl_pbr_release_all_resources_ex(false);
            }
        }
        gl_pbr.last_mode = R_PBR_MODE_OFF;
        gls.pbr_active = false;
        Vector4Clear(gls.u_block.r10_pbr);
        Vector4Clear(gls.u_block.r10_pbr2);
        Vector4Clear(gls.u_block.r10_mat);
        Vector4Clear(gls.u_block.r16_pbr_ext);
        Vector4Clear(gls.u_block.r16_mat_ext);
        Vector4Clear(gls.u_block.r16_mat_sss);
        if (want_liq_ibl) {
            gl_pbr_ensure_defaults();
            if (gl_pbr.sky_dirty) {
                gl_pbr_rebuild_sky_ibl();
            }
            const r_pbr_probe_set_t *probes = R_Material_GetProbes();
            if (gl_pbr.probes_ubo && probes && probes->generation != gl_pbr.probes_gen) {
                gl_pbr_probes_ubo_t ubo;
                memset(&ubo, 0, sizeof(ubo));
                ubo.header[0] = (float)probes->count;
                ubo.header[1] = probes->has_deluxemap ? 1.0f : 0.0f;
                if (probes->count > 0) {
                    memcpy(ubo.probes, probes->probes,
                           (size_t)probes->count * sizeof(r_pbr_probe_gpu_t));
                }
                qglBindBuffer(GL_UNIFORM_BUFFER, gl_pbr.probes_ubo);
                qglBufferSubData(GL_UNIFORM_BUFFER, 0, sizeof(ubo), &ubo);
                qglBindBufferBase(GL_UNIFORM_BUFFER, UBO_PBR_PROBES, gl_pbr.probes_ubo);
                qglBindBuffer(GL_UNIFORM_BUFFER, gls.currentbuffer[GLB_UBO]);
                gl_pbr.probes_gen = probes->generation;
            } else if (gl_pbr.probes_ubo) {
                qglBindBufferBase(GL_UNIFORM_BUFFER, UBO_PBR_PROBES, gl_pbr.probes_ubo);
                qglBindBuffer(GL_UNIFORM_BUFFER, gls.currentbuffer[GLB_UBO]);
            }
            gls.u_block.r10_pbr[2] = p.ibl_strength;
            gls.u_block.r10_pbr2[2] = p.probes_enabled ? 1.0f : 0.0f;
            GL_BindTexture(TMU_IBL_ENV, TEXNUM_PBR_IBL_ENV);
        }
        gls.u_block_dirty = true;
        return;
    }

    if (gl_pbr.last_mode > R_PBR_MODE_OFF && gl_pbr.last_mode != eff_mode) {
        /* Mode switched (1 <-> 2): drop cached GPU companions while preserving authored PBR paths */
        for (int i = R_NUM_AUTO_IMG; i < r_numImages; ++i) {
            if (r_images[i].name[0] && r_images[i].pbr_built_mode) {
                gl_pbr_release_gpu_textures(&r_images[i], false);
            }
        }
    }
    gl_pbr.last_mode = eff_mode;

    gl_pbr_ensure_defaults();
    if (gl_pbr.sky_dirty) {
        gl_pbr_rebuild_sky_ibl();
    }

    const r_pbr_probe_set_t *probes = R_Material_GetProbes();
    if (gl_pbr.probes_ubo && probes && probes->generation != gl_pbr.probes_gen) {
        gl_pbr_probes_ubo_t ubo;
        memset(&ubo, 0, sizeof(ubo));
        ubo.header[0] = (float)probes->count;
        ubo.header[1] = probes->has_deluxemap ? 1.0f : 0.0f;
        if (probes->count > 0) {
            memcpy(ubo.probes, probes->probes,
                   (size_t)probes->count * sizeof(r_pbr_probe_gpu_t));
        }
        qglBindBuffer(GL_UNIFORM_BUFFER, gl_pbr.probes_ubo);
        qglBufferSubData(GL_UNIFORM_BUFFER, 0, sizeof(ubo), &ubo);
        qglBindBufferBase(GL_UNIFORM_BUFFER, UBO_PBR_PROBES, gl_pbr.probes_ubo);
        qglBindBuffer(GL_UNIFORM_BUFFER, gls.currentbuffer[GLB_UBO]);
        gl_pbr.probes_gen = probes->generation;
    } else if (gl_pbr.probes_ubo) {
        qglBindBufferBase(GL_UNIFORM_BUFFER, UBO_PBR_PROBES, gl_pbr.probes_ubo);
        qglBindBuffer(GL_UNIFORM_BUFFER, gls.currentbuffer[GLB_UBO]);
    }

    gls.pbr_active = true;
    gls.u_block.r10_pbr[0]  = (float)eff_mode;
    gls.u_block.r10_pbr[1]  = p.normal_scale;
    gls.u_block.r10_pbr[2]  = p.ibl_strength;
    gls.u_block.r10_pbr[3]  = (float)p.parallax_mode;
    gls.u_block.r10_pbr2[0] = p.parallax_scale;
    gls.u_block.r10_pbr2[1] = p.spec_aa ? 1.0f : 0.0f;
    gls.u_block.r10_pbr2[2] = p.probes_enabled ? 1.0f : 0.0f;
    gls.u_block.r10_pbr2[3] = (float)p.debug_mode;
    Vector4Set(gls.u_block.r10_mat, 0.85f, 0.0f, 0.0f, 0.04f);
    gls.u_block.r16_pbr_ext[0] = p.sss_enabled ? 1.0f : 0.0f;
    gls.u_block.r16_pbr_ext[1] = p.clearcoat_enabled ? 1.0f : 0.0f;
    gls.u_block.r16_pbr_ext[2] = p.wetness_effective;
    gls.u_block.r16_pbr_ext[3] = glr.fd.time;
    Vector4Set(gls.u_block.r16_mat_ext, 0.0f, 0.0f, 0.12f, 1.0f);
    Vector4Set(gls.u_block.r16_mat_sss, 1.0f, 0.35f, 0.22f, 0.0f);
    gls.u_block_dirty = true;

    GL_BindTexture(TMU_BRDF_LUT, TEXNUM_PBR_BRDF_LUT);
    GL_BindTexture(TMU_IBL_ENV, TEXNUM_PBR_IBL_ENV);
    GL_BindTexture(TMU_NORMALMAP, TEXNUM_PBR_FLAT_NORMAL);
    GL_BindTexture(TMU_ORMMAP, TEXNUM_PBR_DEFAULT_ORM);
    GL_BindTexture(TMU_DELUXEMAP, TEXNUM_PBR_DELUXE_DEFAULT);
}

void GL_PBR_BindLiquidIBL(void)
{
    if (!gl_static.use_shaders || (!R_Liquids_WantsIBL() && !R_EnhancedFX_IsEnabled())) {
        return;
    }
    gl_pbr_ensure_defaults();
    if (gl_pbr.sky_dirty) {
        gl_pbr_rebuild_sky_ibl();
    }
    if (gl_pbr.probes_ubo) {
        qglBindBufferBase(GL_UNIFORM_BUFFER, UBO_PBR_PROBES, gl_pbr.probes_ubo);
        qglBindBuffer(GL_UNIFORM_BUFFER, gls.currentbuffer[GLB_UBO]);
    }
    GL_BindTexture(TMU_IBL_ENV, TEXNUM_PBR_IBL_ENV);
    GL_BindSampler(TMU_IBL_ENV, 0);
}

void GL_PBR_ApplyAuthoredMaterialEx(image_t *image, float roughness, float metallic,
                                    float normal_scale,
                                    const char *normal_path,
                                    const byte *normal_bytes, size_t normal_size, const char *normal_ext,
                                    const char *mr_path,
                                    const byte *mr_bytes, size_t mr_size, const char *mr_ext)
{
    if (!image || !image->name[0]) {
        return;
    }
    const float r = Q_clipf(roughness, 0.04f, 1.0f);
    const float m = Q_clipf(metallic, 0.0f, 1.0f);
    const float ns = Q_clipf(normal_scale > 0.0f ? normal_scale : 1.0f, 0.0f, 4.0f);
    const qhandle_t handle = (qhandle_t)(image - r_images);
    gl_pbr_release_gpu_textures(image, false);
    r_material_t *mat = R_Material_Register(image->name, (imagetype_t)image->type, 0, -1, handle);
    if (mat) {
        mat->roughness = r;
        mat->metallic = m;
        mat->normal_scale = ns;
        mat->flags |= R_MAT_FLAG_AUTHORED_PBR;
        mat->source = R_MAT_SRC_MAT_FILE;
        if (normal_path && normal_path[0]) {
            Q_strlcpy(mat->authored_normal_path, normal_path, sizeof(mat->authored_normal_path));
        } else {
            mat->authored_normal_path[0] = '\0';
        }
        if (mr_path && mr_path[0]) {
            Q_strlcpy(mat->authored_mr_path, mr_path, sizeof(mat->authored_mr_path));
        } else {
            mat->authored_mr_path[0] = '\0';
        }
    }

    image->pbr_roughness           = r;
    image->pbr_metallic            = m;
    image->pbr_normal_scale        = ns;
    image->pbr_parallax_scale      = 0.0f;
    image->pbr_ior                 = 1.5f;
    image->pbr_emissive_scale      = 1.0f;
    image->pbr_sss_strength        = 0.0f;
    VectorSet(image->pbr_sss_color, 1.0f, 0.35f, 0.22f);
    image->pbr_clearcoat_strength  = 0.0f;
    image->pbr_clearcoat_roughness = 0.12f;
    image->pbr_wetness_scale       = 1.0f;
    image->pbr_flags               = R_MAT_FLAG_AUTHORED_PBR;

    const int mode = R_Material_GetMode();
    if (mode <= R_PBR_MODE_OFF) {
        image->pbr_built_mode = 0;
        return;
    }

    gl_pbr_ensure_defaults();
    uint32_t vram = 0;

    if ((normal_bytes && normal_size > 0) || (normal_path && normal_path[0])) {
        byte *norm_raw = NULL, *norm_packed = NULL;
        int nw = 0, nh = 0, out_w = 0, out_h = 0;
        bool has_h = false;
        bool dec_ok = false;
        if (normal_bytes && normal_size > 0) {
            dec_ok = R_ImageCodec_DecodeMemoryMalloc(normal_bytes, normal_size, normal_ext,
                                                     &nw, &nh, &norm_raw, NULL);
        } else {
            dec_ok = gl_pbr_decode_vfs_rgba(normal_path, &nw, &nh, &norm_raw);
        }
        if (dec_ok &&
            R_Material_BuildNormalHeightRgba(norm_raw, nw, nh, false, false,
                                             NULL, 0, 0, &out_w, &out_h,
                                             &norm_packed, &has_h)) {
            qglGenTextures(1, &image->texnum_normal);
            if (image->texnum_normal) {
                gl_pbr_upload_linear_rgba8(image->texnum_normal, norm_packed, out_w, out_h, true, true);
                image->pbr_flags |= R_MAT_FLAG_HAS_NORMAL;
                vram += (uint32_t)((size_t)out_w * (size_t)out_h * 4u * 4u / 3u);
            }
        }
        free(norm_raw);
        free(norm_packed);
    }

    if ((mr_bytes && mr_size > 0) || (mr_path && mr_path[0])) {
        byte *mr_raw = NULL;
        int mw = 0, mh = 0;
        bool dec_ok = false;
        if (mr_bytes && mr_size > 0) {
            dec_ok = R_ImageCodec_DecodeMemoryMalloc(mr_bytes, mr_size, mr_ext,
                                                     &mw, &mh, &mr_raw, NULL);
        } else {
            dec_ok = gl_pbr_decode_vfs_rgba(mr_path, &mw, &mh, &mr_raw);
        }
        if (dec_ok && mr_raw && mw > 0 && mh > 0) {
            /* glTF metallicRoughnessTexture stores G = roughness, B = metallic; ensure R (AO) = 255 */
            const size_t cnt = (size_t)mw * (size_t)mh;
            for (size_t p = 0; p < cnt; ++p) {
                mr_raw[p * 4u + 0u] = 255;
                mr_raw[p * 4u + 3u] = 255;
            }
            qglGenTextures(1, &image->texnum_orm);
            if (image->texnum_orm) {
                gl_pbr_upload_linear_rgba8(image->texnum_orm, mr_raw, mw, mh, true, true);
                image->pbr_flags |= R_MAT_FLAG_HAS_ORM;
                vram += (uint32_t)((size_t)mw * (size_t)mh * 4u * 4u / 3u);
            }
        }
        free(mr_raw);
    }

    image->pbr_vram_bytes = vram;
    image->pbr_built_mode = mode;
    if (mat) {
        mat->flags = image->pbr_flags;
        mat->pbr_vram_bytes = vram;
        if (image->texnum_normal) mat->normal_handle = handle;
        if (image->texnum_orm)    mat->orm_handle    = handle;
    }
}

void GL_PBR_ApplyAuthoredMaterial(image_t *image, float roughness, float metallic,
                                  const char *normal_path, const char *mr_path)
{
    GL_PBR_ApplyAuthoredMaterialEx(image, roughness, metallic, 1.0f,
                                   normal_path, NULL, 0, NULL,
                                   mr_path, NULL, 0, NULL);
}

void GL_PBR_BindMaterial(image_t *image, GLuint deluxe_tex,
                         surfflags_t surf_flags, int step_id,
                         const kmq2_skin_script_t *script)
{
    if (!gls.pbr_active) {
        return;
    }
    if (image) {
        GL_PBR_EnsureImage(image, NULL, 0, 0, surf_flags, step_id);
    }

    float rough = image ? image->pbr_roughness : 0.85f;
    float metal = image ? image->pbr_metallic  : 0.0f;
    float ior   = image ? image->pbr_ior       : 1.5f;
    float sss_s = image ? image->pbr_sss_strength : 0.0f;
    float cc_s  = image ? image->pbr_clearcoat_strength : 0.0f;
    float cc_r  = image ? image->pbr_clearcoat_roughness : 0.12f;
    float wet_s = image ? image->pbr_wetness_scale : 1.0f;
    vec3_t sss_c;
    if (image) {
        VectorCopy(image->pbr_sss_color, sss_c);
    } else {
        VectorSet(sss_c, 1.0f, 0.35f, 0.22f);
    }
    uint32_t flags = image ? image->pbr_flags  : 0u;

    if (script && script->has_pbr) {
        if (script->has_roughness) rough = script->roughness;
        if (script->has_metallic)  metal = script->metallic;
        if (script->has_ior)       ior   = script->ior;
        if (script->has_subsurface_strength) sss_s = script->subsurface_strength;
        if (script->has_subsurface_color)    VectorCopy(script->subsurface_color, sss_c);
        if (script->has_clearcoat_strength)  cc_s  = script->clearcoat_strength;
        if (script->has_clearcoat_roughness) cc_r  = script->clearcoat_roughness;
        if (script->has_wetness_scale)       wet_s = script->wetness_scale;
        flags |= R_MAT_FLAG_AUTHORED_PBR;
    }

    /* Pack compact shader bitmask: bit 0=has_normal, 1=has_orm, 2=has_height, 3=pbr_enabled_for_mat */
    const bool mat_pbr = (flags & (R_MAT_FLAG_AUTHORED_PBR | R_MAT_FLAG_SYNTH_PBR)) != 0;
    uint32_t mask = 0u;
    if (image && image->texnum_normal) mask |= 1u;
    if (image && image->texnum_orm)    mask |= 2u;
    if (flags & R_MAT_FLAG_HAS_HEIGHT) mask |= 4u;
    if (mat_pbr)                       mask |= 8u;

    const float f0 = R_PBR_IorToF0(ior);
    if (gls.u_block.r10_mat[0] != rough ||
        gls.u_block.r10_mat[1] != metal ||
        gls.u_block.r10_mat[2] != (float)mask ||
        gls.u_block.r10_mat[3] != f0 ||
        gls.u_block.r16_mat_ext[0] != sss_s ||
        gls.u_block.r16_mat_ext[1] != cc_s ||
        gls.u_block.r16_mat_ext[2] != cc_r ||
        gls.u_block.r16_mat_ext[3] != wet_s ||
        gls.u_block.r16_mat_sss[0] != sss_c[0] ||
        gls.u_block.r16_mat_sss[1] != sss_c[1] ||
        gls.u_block.r16_mat_sss[2] != sss_c[2]) {
        gls.u_block.r10_mat[0] = rough;
        gls.u_block.r10_mat[1] = metal;
        gls.u_block.r10_mat[2] = (float)mask;
        gls.u_block.r10_mat[3] = f0;
        Vector4Set(gls.u_block.r16_mat_ext, sss_s, cc_s, cc_r, wet_s);
        Vector4Set(gls.u_block.r16_mat_sss, sss_c[0], sss_c[1], sss_c[2], 0.0f);
        gls.u_block_dirty = true;
    }

    GL_BindTexture(TMU_BRDF_LUT, TEXNUM_PBR_BRDF_LUT);
    GL_BindTexture(TMU_IBL_ENV, TEXNUM_PBR_IBL_ENV);
    GL_BindTexture(TMU_NORMALMAP, (image && image->texnum_normal) ? image->texnum_normal : TEXNUM_PBR_FLAT_NORMAL);
    GL_BindTexture(TMU_ORMMAP, (image && image->texnum_orm) ? image->texnum_orm : TEXNUM_PBR_DEFAULT_ORM);
    GL_BindTexture(TMU_DELUXEMAP, deluxe_tex ? deluxe_tex : TEXNUM_PBR_DELUXE_DEFAULT);
}
