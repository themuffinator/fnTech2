/*
Copyright (C) 1997-2001 Id Software, Inc.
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

#include "shared/shared.h"
#include "common/cmd.h"
#include "common/common.h"
#include "common/storage.h"
#include "common/cvar.h"
#include "common/files.h"
#include "client/video.h"
#include "refresh/refresh.h"
#include "refresh/debug.h"
#include "renderer/asset_residency.h"
#include "renderer/blue_noise.h"
#include "renderer/cvar_sync.h"
#include "renderer/decals.h"
#include "renderer/enhanced_fx.h"
#include "renderer/frame_snapshot.h"
#include "renderer/light_cookies.h"
#include "renderer/liquids.h"
#include "renderer/map_lights.h"
#include "renderer/material.h"
#include "renderer/model_subdiv.h"
#include "renderer/motion_blur.h"
#include "renderer/portals.h"
#include "renderer/sky3d.h"
#include "renderer/ssr.h"
#include "renderer/taa.h"
#include "renderer/volumetrics.h"
#include "renderer/player_visibility.h"
#include "renderer/renderer_backend.h"

refcfg_t r_config;
uint32_t d_8to24table[256];

static const refexport_t *r_active_backend;
static cvar_t *r_render_thread;
static bool r_render_queue_cmd_registered;

static cvar_t *r_drawflat;
static cvar_t *r_wallcolor;
static cvar_t *r_floorcolor;
static bool r_drawflat_policy_allowed = true;

void R_DrawFlat_SetPolicyAllowed(bool allowed)
{
    r_drawflat_policy_allowed = allowed;
}

void R_DrawFlat_GetParams(int *out_mode, float out_wall[3], float out_floor[3])
{
    static const float def_wall[3]  = { 0.55f, 0.58f, 0.62f };
    static const float def_floor[3] = { 0.35f, 0.37f, 0.40f };

    int mode = 0;
    if (r_drawflat_policy_allowed && r_drawflat) {
        mode = Q_clip(r_drawflat->integer, 0, 3);
    }
    if (out_mode)
        *out_mode = mode;
    if (out_wall) {
        if (r_wallcolor && r_wallcolor->string && r_wallcolor->string[0])
            R_PlayerVis_ParseColor(r_wallcolor->string, def_wall, out_wall);
        else
            VectorCopy(def_wall, out_wall);
    }
    if (out_floor) {
        if (r_floorcolor && r_floorcolor->string && r_floorcolor->string[0])
            R_PlayerVis_ParseColor(r_floorcolor->string, def_floor, out_floor);
        else
            VectorCopy(def_floor, out_floor);
    }
}

static void R_RenderThread_Changed(cvar_t *self)
{
    if (!self) {
        return;
    }
    R_RenderQueue_SetThreaded(self->integer != 0);
}

static void R_RenderQueueStats_f(void)
{
    r_render_queue_stats_t s;
    R_RenderQueue_GetStats(&s);
    double avg_cap = s.frames_captured ? ((double)s.total_capture_us / (double)s.frames_captured) : 0.0;
    double avg_wait = s.frames_threaded ? ((double)s.total_wait_us / (double)s.frames_threaded) : 0.0;
    Com_Printf("renderQueueStats: initialized=%d threaded=%d captured=%llu threaded_frames=%llu "
               "inline_frames=%llu avg_capture_us=%.1f avg_wait_us=%.1f lp_hits=%llu lp_misses=%llu\n",
               s.initialized ? 1 : 0,
               s.threaded ? 1 : 0,
               (unsigned long long)s.frames_captured,
               (unsigned long long)s.frames_threaded,
               (unsigned long long)s.frames_inline,
               avg_cap,
               avg_wait,
               (unsigned long long)s.lightpoint_cache_hits,
               (unsigned long long)s.lightpoint_cache_misses);
}

static const refexport_t *R_EnsureBackend(void)
{
    if (!r_active_backend) {
        r_active_backend = GL_GetRefAPI();
    }
    return r_active_backend;
}

bool R_VulkanCompiledIn(void)
{
#if USE_VULKAN
    return true;
#else
    return false;
#endif
}

const char *R_NormalizeRendererName(const char *name)
{
    if (!name || !name[0]) {
        return "opengl";
    }

    if (!Q_strcasecmp(name, "gl") || !Q_strcasecmp(name, "opengl")) {
        return "opengl";
    }

    if (!Q_strcasecmp(name, "vk") || !Q_strcasecmp(name, "vulkan")) {
        return "vulkan";
    }

    return "opengl";
}

bool R_SelectRenderer(const char *name)
{
    const char *canonical = R_NormalizeRendererName(name);

    if (!Q_strcasecmp(canonical, "vulkan")) {
#if USE_VULKAN
        r_active_backend = VK_GetRefAPI();
        return r_active_backend != NULL;
#else
        Com_WPrintf("Vulkan renderer is not compiled into this build; falling back to OpenGL.\n");
        r_active_backend = GL_GetRefAPI();
        return false;
#endif
    }

    r_active_backend = GL_GetRefAPI();
    return r_active_backend != NULL;
}

const char *R_GetRendererName(void)
{
    const refexport_t *re = R_EnsureBackend();
    return (re && re->name) ? re->name : "opengl";
}

bool R_IsVulkan(void)
{
    const refexport_t *re = R_EnsureBackend();
    return re && re->is_vulkan;
}

bool VID_IsVulkanRenderer(void)
{
    return R_IsVulkan();
}

bool R_Init(bool total)
{
    if (!r_render_thread) {
        r_render_thread = Cvar_Get("r_render_thread", "1", CVAR_ARCHIVE);
        if (r_render_thread) {
            r_render_thread->changed = R_RenderThread_Changed;
        }
    }
    if (!r_drawflat) {
        r_drawflat = Cvar_Get("r_drawflat", "0", CVAR_ARCHIVE);
        r_wallcolor = Cvar_Get("r_wallcolor", "0.55 0.58 0.62", CVAR_ARCHIVE);
        r_floorcolor = Cvar_Get("r_floorcolor", "0.35 0.37 0.40", CVAR_ARCHIVE);
    }
    if (total) {
        R_MapLights_RegisterCvars();
        R_MapLights_Init();
        R_Volumetrics_RegisterCvars();
        R_Volumetrics_Init();
        R_Material_RegisterCvars();
        R_Material_Init();
        R_BlueNoise_RegisterCvars();
        R_BlueNoise_Init();
        R_SSR_RegisterCvars();
        R_LightCookies_RegisterCvars();
        R_LightCookies_Init();
        R_AssetResidency_RegisterCvars();
        R_AssetResidency_Init();
        R_TAA_RegisterCvars();
        R_MotionBlur_RegisterCvars();
        R_Portals_RegisterCvars();
        R_Sky3D_Init();
        R_ModelSubdiv_RegisterCvars();
        R_EnhancedFX_Init();
        R_BloodDecals_SetSkyExposureHook(R_MapLights_GetFaceSkyExposure);
        R_RenderQueue_Init(r_render_thread && r_render_thread->integer != 0);
        if (!r_render_queue_cmd_registered) {
            Cmd_AddCommand("renderQueueStats", R_RenderQueueStats_f);
            r_render_queue_cmd_registered = true;
        }
    }
    const refexport_t *re = R_EnsureBackend();
    return re && re->Init ? re->Init(total) : false;
}

void R_Shutdown(bool total)
{
    R_RenderQueue_WaitIdle();
    R_RenderQueue_InvalidateLightPointCache();
    const refexport_t *re = R_EnsureBackend();
    if (re && re->Shutdown) {
        re->Shutdown(total);
    }
    if (total) {
        if (r_render_thread && r_render_thread->changed == R_RenderThread_Changed) {
            r_render_thread->changed = NULL;
        }
        if (r_render_queue_cmd_registered) {
            Cmd_RemoveCommand("renderQueueStats");
            r_render_queue_cmd_registered = false;
        }
        R_RenderQueue_Shutdown();
        R_BloodDecals_SetSkyExposureHook(NULL);
        R_EnhancedFX_Shutdown();
        R_Sky3D_Shutdown();
        R_AssetResidency_Shutdown();
        R_LightCookies_Shutdown();
        R_BlueNoise_Shutdown();
        R_Liquids_Shutdown();
        R_Material_Shutdown();
        R_Volumetrics_Shutdown();
        R_MapLights_Shutdown();
    }
}

void R_BeginRegistration(const char *map)
{
    FS_Storage_SetActiveMapName(map);
    R_EnhancedFX_ResetMap();
    R_RenderQueue_WaitIdle();
    R_RenderQueue_InvalidateLightPointCache();
    const refexport_t *re = R_EnsureBackend();
    if (re && re->BeginRegistration) {
        re->BeginRegistration(map);
    }
}

void R_PrefetchModels(const char *const *names, int count)
{
    if (!names || count <= 0) {
        return;
    }
    const refexport_t *re = R_EnsureBackend();
    if (re && re->PrefetchModels) {
        re->PrefetchModels(names, count);
    }
}

void R_PrefetchImages(const char *const *names, const imagetype_t *types,
                      const imageflags_t *flags, int count)
{
    if (!names || count <= 0) {
        return;
    }
    const refexport_t *re = R_EnsureBackend();
    if (re && re->PrefetchImages) {
        re->PrefetchImages(names, types, flags, count);
    }
}

qhandle_t R_RegisterModel(const char *name)
{
    const refexport_t *re = R_EnsureBackend();
    return (re && re->RegisterModel) ? re->RegisterModel(name) : 0;
}

qhandle_t R_RegisterImage(const char *name, imagetype_t type, imageflags_t flags)
{
    const refexport_t *re = R_EnsureBackend();
    return (re && re->RegisterImage) ? re->RegisterImage(name, type, flags) : 0;
}

qhandle_t R_RegisterRawImage(const char *name, int width, int height, byte *pic,
                             imagetype_t type, imageflags_t flags)
{
    const refexport_t *re = R_EnsureBackend();
    return (re && re->RegisterRawImage) ? re->RegisterRawImage(name, width, height, pic, type, flags) : 0;
}

void R_UnregisterImage(qhandle_t handle)
{
    const refexport_t *re = R_EnsureBackend();
    if (re && re->UnregisterImage) {
        re->UnregisterImage(handle);
    }
}

void R_SetSky(const char *name, float rotate, bool autorotate, const vec3_t axis)
{
    R_Sky3D_OnSkyChanged(name, rotate, autorotate, axis);
    R_MapLights_OnSkyChanged(name);
    const refexport_t *re = R_EnsureBackend();
    if (re && re->SetSky) {
        re->SetSky(name, rotate, autorotate, axis);
    }
}

void R_EndRegistration(void)
{
    R_RenderQueue_WaitIdle();
    R_RenderQueue_InvalidateLightPointCache();
    const refexport_t *re = R_EnsureBackend();
    if (re && re->EndRegistration) {
        re->EndRegistration();
    }
}

void R_RenderFrame(const refdef_t *fd)
{
    const refexport_t *re = R_EnsureBackend();
    if (!re || !re->RenderFrame) {
        return;
    }
    if (!fd || !r_render_thread || !r_render_thread->integer) {
        re->RenderFrame(fd);
        return;
    }
    /* Vulkan executes shadow + world prep asynchronously on the dedicated
     * render thread via R_RenderQueue_CaptureAndSubmit inside VK_R_RenderFrame.
     * OpenGL captures an immutable double-buffered snapshot here so client
     * entity/dlight arrays are never mutated or borrowed in place. */
    if (re->is_vulkan) {
        re->RenderFrame(fd);
        return;
    }
    const r_frame_snapshot_t *snap = R_RenderQueue_CaptureAndSubmit(fd, NULL, NULL);
    re->RenderFrame(snap ? &snap->fd : fd);
}

void R_LightPoint(const vec3_t origin, vec3_t light)
{
    const refexport_t *re = R_EnsureBackend();
    if (re && re->LightPoint) {
        if (r_render_thread && r_render_thread->integer && origin && light) {
            if (R_RenderQueue_QueryCachedLightPoint(origin, light, 16.0f * 16.0f)) {
                return;
            }
            R_RenderQueue_WaitIdle();
            re->LightPoint(origin, light);
            R_RenderQueue_CacheLightPoint(origin, light, 0);
            return;
        }
        re->LightPoint(origin, light);
    } else if (light) {
        VectorSet(light, 1.0f, 1.0f, 1.0f);
    }
}

void R_SetClipRect(const clipRect_t *clip)
{
    const refexport_t *re = R_EnsureBackend();
    if (re && re->SetClipRect) {
        re->SetClipRect(clip);
    }
}

float R_ClampScale(cvar_t *var)
{
    const refexport_t *re = R_EnsureBackend();
    return (re && re->ClampScale) ? re->ClampScale(var) : 1.0f;
}

void R_SetScale(float scale)
{
    const refexport_t *re = R_EnsureBackend();
    if (re && re->SetScale) {
        re->SetScale(scale);
    }
}

void R_DrawChar(int x, int y, int flags, int ch, color_t color, qhandle_t font)
{
    const refexport_t *re = R_EnsureBackend();
    if (re && re->DrawChar) {
        re->DrawChar(x, y, flags, ch, color, font);
    }
}

void R_DrawStretchChar(int x, int y, int w, int h, int flags, int ch, color_t color, qhandle_t font)
{
    const refexport_t *re = R_EnsureBackend();
    if (re && re->DrawStretchChar) {
        re->DrawStretchChar(x, y, w, h, flags, ch, color, font);
    }
}

int R_DrawStringStretch(int x, int y, int scale, int flags, size_t maxChars,
                        const char *string, color_t color, qhandle_t font)
{
    const refexport_t *re = R_EnsureBackend();
    return (re && re->DrawStringStretch)
        ? re->DrawStringStretch(x, y, scale, flags, maxChars, string, color, font)
        : x;
}

const kfont_char_t *SCR_KFontLookup(const kfont_t *kfont, uint32_t codepoint)
{
    if (!kfont) {
        return NULL;
    }

    if (codepoint < KFONT_ASCII_MIN || codepoint > KFONT_ASCII_MAX) {
        return NULL;
    }

    const kfont_char_t *ch = &kfont->chars[codepoint - KFONT_ASCII_MIN];
    if (!ch->w) {
        return NULL;
    }

    return ch;
}

void SCR_LoadKFont(kfont_t *font, const char *filename)
{
    memset(font, 0, sizeof(*font));

    char *buffer = NULL;
    if (FS_LoadFile(filename, (void **)&buffer) < 0) {
        return;
    }

    const char *data = buffer;
    while (true) {
        const char *token = COM_Parse(&data);
        if (!*token) {
            break;
        }

        if (!strcmp(token, "texture")) {
            token = COM_Parse(&data);
            font->pic = R_RegisterFont(va("/%s", token));
        } else if (!strcmp(token, "unicode")) {
            // ignored
        } else if (!strcmp(token, "mapchar")) {
            COM_Parse(&data); // '{'
            while (true) {
                token = COM_Parse(&data);
                if (!*token || !strcmp(token, "}")) {
                    break;
                }

                uint32_t codepoint = strtoul(token, NULL, 10);
                uint32_t x = strtoul(COM_Parse(&data), NULL, 10);
                uint32_t y = strtoul(COM_Parse(&data), NULL, 10);
                uint32_t w = strtoul(COM_Parse(&data), NULL, 10);
                uint32_t h = strtoul(COM_Parse(&data), NULL, 10);
                COM_Parse(&data); // skip trailing field

                if (codepoint >= KFONT_ASCII_MIN && codepoint <= KFONT_ASCII_MAX) {
                    size_t idx = (size_t)(codepoint - KFONT_ASCII_MIN);
                    font->chars[idx].x = (uint16_t)x;
                    font->chars[idx].y = (uint16_t)y;
                    font->chars[idx].w = (uint16_t)w;
                    font->chars[idx].h = (uint16_t)h;
                    font->line_height = max(font->line_height, (uint16_t)h);
                }
            }
        }
    }

    int pic_w = 0, pic_h = 0;
    if (font->pic) {
        R_GetPicSize(&pic_w, &pic_h, font->pic);
        if (pic_w > 0 && pic_h > 0) {
            font->sw = 1.0f / (float)pic_w;
            font->sh = 1.0f / (float)pic_h;
        }
    }

    FS_FreeFile(buffer);
}

int R_DrawKFontChar(int x, int y, int scale, int flags, uint32_t codepoint, color_t color, const kfont_t *kfont)
{
    const refexport_t *re = R_EnsureBackend();
    return (re && re->DrawKFontChar)
        ? re->DrawKFontChar(x, y, scale, flags, codepoint, color, kfont)
        : 0;
}

bool R_GetPicSize(int *w, int *h, qhandle_t pic)
{
    const refexport_t *re = R_EnsureBackend();
    return (re && re->GetPicSize) ? re->GetPicSize(w, h, pic) : false;
}

void R_DrawPic(int x, int y, color_t color, qhandle_t pic)
{
    const refexport_t *re = R_EnsureBackend();
    if (re && re->DrawPic) {
        re->DrawPic(x, y, color, pic);
    }
}

void R_DrawStretchPic(int x, int y, int w, int h, color_t color, qhandle_t pic)
{
    const refexport_t *re = R_EnsureBackend();
    if (re && re->DrawStretchPic) {
        re->DrawStretchPic(x, y, w, h, color, pic);
    }
}

void R_DrawStretchSubPic(int x, int y, int w, int h,
                         float s1, float t1, float s2, float t2,
                         color_t color, qhandle_t pic)
{
    const refexport_t *re = R_EnsureBackend();
    if (re && re->DrawStretchSubPic) {
        re->DrawStretchSubPic(x, y, w, h, s1, t1, s2, t2, color, pic);
    }
}

void R_DrawStretchRotatePic(int x, int y, int w, int h, color_t color, float angle,
                            int pivot_x, int pivot_y, qhandle_t pic)
{
    const refexport_t *re = R_EnsureBackend();
    if (re && re->DrawStretchRotatePic) {
        re->DrawStretchRotatePic(x, y, w, h, color, angle, pivot_x, pivot_y, pic);
    }
}

void R_DrawKeepAspectPic(int x, int y, int w, int h, color_t color, qhandle_t pic)
{
    const refexport_t *re = R_EnsureBackend();
    if (re && re->DrawKeepAspectPic) {
        re->DrawKeepAspectPic(x, y, w, h, color, pic);
    }
}

void R_DrawStretchRaw(int x, int y, int w, int h)
{
    const refexport_t *re = R_EnsureBackend();
    if (re && re->DrawStretchRaw) {
        re->DrawStretchRaw(x, y, w, h);
    }
}

void R_UpdateRawPic(int pic_w, int pic_h, const uint32_t *pic)
{
    const refexport_t *re = R_EnsureBackend();
    if (re && re->UpdateRawPic) {
        re->UpdateRawPic(pic_w, pic_h, pic);
    }
}

bool R_UpdateImageRGBA(qhandle_t handle, int width, int height, const byte *pic)
{
    const refexport_t *re = R_EnsureBackend();
    return (re && re->UpdateImageRGBA) ? re->UpdateImageRGBA(handle, width, height, pic) : false;
}

bool R_UpdateImageRGBASubRect(qhandle_t handle, int x, int y, int width, int height, const byte *pic)
{
    const refexport_t *re = R_EnsureBackend();
    return (re && re->UpdateImageRGBASubRect)
        ? re->UpdateImageRGBASubRect(handle, x, y, width, height, pic)
        : false;
}

r_ui_geom_t R_UI_CompileGeometry(const r_ui_vertex_t *verts, uint32_t num_verts,
                                 const uint32_t *indices, uint32_t num_indices)
{
    const refexport_t *re = R_EnsureBackend();
    r_ui_geom_t empty = { 0 };
    return (re && re->UI_CompileGeometry)
        ? re->UI_CompileGeometry(verts, num_verts, indices, num_indices)
        : empty;
}

void R_UI_RenderGeometry(r_ui_geom_t geom, float tx, float ty,
                         const float *transform_4x4, qhandle_t texture,
                         r_ui_blend_t blend, const clipRect_t *scissor_px)
{
    const refexport_t *re = R_EnsureBackend();
    if (re && re->UI_RenderGeometry) {
        re->UI_RenderGeometry(geom, tx, ty, transform_4x4, texture, blend, scissor_px);
    }
}

void R_UI_ReleaseGeometry(r_ui_geom_t geom)
{
    const refexport_t *re = R_EnsureBackend();
    if (re && re->UI_ReleaseGeometry) {
        re->UI_ReleaseGeometry(geom);
    }
}

void R_UI_DrawGeometry(const r_ui_vertex_t *verts, uint32_t num_verts,
                       const uint32_t *indices, uint32_t num_indices,
                       float tx, float ty, const float *transform_4x4,
                       qhandle_t texture, r_ui_blend_t blend,
                       const clipRect_t *scissor_px)
{
    const refexport_t *re = R_EnsureBackend();
    if (re && re->UI_DrawGeometry) {
        re->UI_DrawGeometry(verts, num_verts, indices, num_indices,
                            tx, ty, transform_4x4, texture, blend, scissor_px);
    }
}

void R_UI_DrawRoundedRectSDF(const r_ui_sdf_panel_t *panel, const clipRect_t *scissor_px)
{
    const refexport_t *re = R_EnsureBackend();
    if (re && re->UI_DrawRoundedRectSDF && panel) {
        re->UI_DrawRoundedRectSDF(panel, scissor_px);
    }
}

uint32_t R_UI_PushLayer(const clipRect_t *scissor_px)
{
    const refexport_t *re = R_EnsureBackend();
    return (re && re->UI_PushLayer) ? re->UI_PushLayer(scissor_px) : 0u;
}

void R_UI_CompositeLayer(uint32_t src_layer, uint32_t dst_layer,
                         r_ui_blend_t blend, float opacity,
                         const clipRect_t *scissor_px)
{
    const refexport_t *re = R_EnsureBackend();
    if (re && re->UI_CompositeLayer) {
        re->UI_CompositeLayer(src_layer, dst_layer, blend, opacity, scissor_px);
    }
}

void R_UI_PopLayer(void)
{
    const refexport_t *re = R_EnsureBackend();
    if (re && re->UI_PopLayer) {
        re->UI_PopLayer();
    }
}

void R_DrawMenuBlur(float strength)
{
    const refexport_t *re = R_EnsureBackend();
    if (re && re->DrawMenuBlur) {
        re->DrawMenuBlur(strength);
    }
}

void R_Mesh3D_BeginView(const r_mesh3d_view_t *view)
{
    const refexport_t *re = R_EnsureBackend();
    if (re && re->Mesh3D_BeginView) {
        re->Mesh3D_BeginView(view);
    }
}

r_mesh3d_geom_t R_Mesh3D_Compile(const r_mesh3d_vertex_t *verts, uint32_t num_verts,
                                 const uint32_t *indices, uint32_t num_indices)
{
    const refexport_t *re = R_EnsureBackend();
    r_mesh3d_geom_t empty = { 0 };
    return (re && re->Mesh3D_Compile)
        ? re->Mesh3D_Compile(verts, num_verts, indices, num_indices)
        : empty;
}

void R_Mesh3D_DrawCompiled(r_mesh3d_geom_t geom, const float *model_mat4,
                           qhandle_t texture, qhandle_t lightmap,
                           uint32_t flags, const float color[4])
{
    const refexport_t *re = R_EnsureBackend();
    if (re && re->Mesh3D_DrawCompiled) {
        re->Mesh3D_DrawCompiled(geom, model_mat4, texture, lightmap, flags, color);
    }
}

void R_Mesh3D_Release(r_mesh3d_geom_t geom)
{
    const refexport_t *re = R_EnsureBackend();
    if (re && re->Mesh3D_Release) {
        re->Mesh3D_Release(geom);
    }
}

void R_Mesh3D_DrawImmediate(const r_mesh3d_vertex_t *verts, uint32_t num_verts,
                            const uint32_t *indices, uint32_t num_indices,
                            const float *model_mat4, qhandle_t texture,
                            qhandle_t lightmap, uint32_t flags,
                            const float color[4])
{
    const refexport_t *re = R_EnsureBackend();
    if (re && re->Mesh3D_DrawImmediate) {
        re->Mesh3D_DrawImmediate(verts, num_verts, indices, num_indices,
                                 model_mat4, texture, lightmap, flags, color);
    }
}

void R_Mesh3D_EndView(void)
{
    const refexport_t *re = R_EnsureBackend();
    if (re && re->Mesh3D_EndView) {
        re->Mesh3D_EndView();
    }
}

void R_TileClear(int x, int y, int w, int h, qhandle_t pic)
{
    const refexport_t *re = R_EnsureBackend();
    if (re && re->TileClear) {
        re->TileClear(x, y, w, h, pic);
    }
}

void R_DrawFill8(int x, int y, int w, int h, int c)
{
    const refexport_t *re = R_EnsureBackend();
    if (re && re->DrawFill8) {
        re->DrawFill8(x, y, w, h, c);
    }
}

void R_DrawFill32(int x, int y, int w, int h, color_t color)
{
    const refexport_t *re = R_EnsureBackend();
    if (re && re->DrawFill32) {
        re->DrawFill32(x, y, w, h, color);
    }
}

void R_BeginFrame(void)
{
    const refexport_t *re = R_EnsureBackend();
    if (re && re->BeginFrame) {
        re->BeginFrame();
    }
}

bool R_WriteThumbnailTGAFromRGB(const char *rel_path,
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
    out[2]  = 2;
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

bool R_CaptureThumbnailTGA(const char *rel_path, int max_w, int max_h)
{
    const refexport_t *re = R_EnsureBackend();
    if (!re || !re->CaptureThumbnailTGA) {
        return false;
    }
    return re->CaptureThumbnailTGA(rel_path, max_w, max_h);
}

void R_EndFrame(void)
{
    R_RenderQueue_WaitIdle();
    const refexport_t *re = R_EnsureBackend();
    if (re && re->EndFrame) {
        re->EndFrame();
    }
}

void R_ModeChanged(int width, int height, int flags)
{
    R_RenderQueue_WaitIdle();
    R_RenderQueue_InvalidateLightPointCache();
    const refexport_t *re = R_EnsureBackend();
    if (re && re->ModeChanged) {
        re->ModeChanged(width, height, flags);
    }
}

void R_OnDisplayTopologyChanged(void)
{
    const refexport_t *re = R_EnsureBackend();
    if (re && re->OnDisplayTopologyChanged) {
        re->OnDisplayTopologyChanged();
    }
}

bool R_VideoSync(void)
{
    const refexport_t *re = R_EnsureBackend();
    return (re && re->VideoSync) ? re->VideoSync() : false;
}

void GL_ExpireDebugObjects(void)
{
    const refexport_t *re = R_EnsureBackend();
    if (re && re->ExpireDebugObjects) {
        re->ExpireDebugObjects();
    }
}

bool R_SupportsPerPixelLighting(void)
{
    const refexport_t *re = R_EnsureBackend();
    return (re && re->SupportsPerPixelLighting) ? re->SupportsPerPixelLighting() : false;
}

bool R_SupportsDebugLines(void)
{
    const refexport_t *re = R_EnsureBackend();
    return (re && re->SupportsDebugLines) ? re->SupportsDebugLines() : false;
}

static bool r_stristr_ascii(const char *haystack, const char *needle)
{
    if (!haystack || !needle || !*needle) {
        return false;
    }

    const size_t nlen = strlen(needle);
    for (const char *p = haystack; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i] &&
               Q_tolower((unsigned char)p[i]) == Q_tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nlen) {
            return true;
        }
    }
    return false;
}

r_gpu_class_t R_ClassifyGLAdapter(const char *vendor, const char *renderer)
{
    const char *v = vendor ? vendor : "";
    const char *r = renderer ? renderer : "";

    if (!*v && !*r) {
        return R_GPU_CLASS_UNKNOWN;
    }

    // Software rasterizers and CPU fallbacks (check first so e.g. Mesa llvmpipe
    // or Microsoft Basic Render Driver is never misclassified as hardware).
    if (r_stristr_ascii(r, "llvmpipe") ||
        r_stristr_ascii(r, "softpipe") ||
        r_stristr_ascii(r, "swrast") ||
        r_stristr_ascii(r, "lavapipe") ||
        r_stristr_ascii(r, "swiftshader") ||
        r_stristr_ascii(r, "gdi generic") ||
        r_stristr_ascii(r, "basic render driver") ||
        r_stristr_ascii(r, "software rasterizer") ||
        r_stristr_ascii(r, "mesa offscreen") ||
        r_stristr_ascii(v, "brian paul")) {
        return R_GPU_CLASS_SOFTWARE;
    }

    // Virtual / paravirtualized adapters.
    if (r_stristr_ascii(r, "svga3d") ||
        r_stristr_ascii(r, "virgl") ||
        r_stristr_ascii(r, "virtio") ||
        r_stristr_ascii(r, "parallels") ||
        r_stristr_ascii(r, "vmware") ||
        r_stristr_ascii(r, "virtualbox") ||
        r_stristr_ascii(r, "qemu") ||
        r_stristr_ascii(v, "vmware") ||
        r_stristr_ascii(v, "parallels")) {
        return R_GPU_CLASS_VIRTUAL;
    }

    // Intel: Arc is discrete; HD / UHD / Iris / GMA / Graphics are integrated.
    if (r_stristr_ascii(v, "intel") || r_stristr_ascii(r, "intel")) {
        if (r_stristr_ascii(r, "arc")) {
            return R_GPU_CLASS_DISCRETE;
        }
        return R_GPU_CLASS_INTEGRATED;
    }

    // Apple Silicon & mobile / SoC unified-memory GPUs.
    if (r_stristr_ascii(v, "apple") ||
        r_stristr_ascii(r, "apple m") ||
        r_stristr_ascii(r, "apple gpu") ||
        r_stristr_ascii(r, "mali") ||
        r_stristr_ascii(r, "adreno") ||
        r_stristr_ascii(r, "powervr") ||
        r_stristr_ascii(r, "v3d") ||
        r_stristr_ascii(r, "vc4") ||
        r_stristr_ascii(r, "etnaviv") ||
        r_stristr_ascii(r, "panfrost")) {
        return R_GPU_CLASS_INTEGRATED;
    }

    // NVIDIA: Tegra is integrated SoC; GeForce / RTX / GTX / Quadro / Tesla /
    // Titan / NVS / L40 / Ada / Ampere / Hopper are discrete.
    if (r_stristr_ascii(v, "nvidia") || r_stristr_ascii(r, "nvidia") ||
        r_stristr_ascii(r, "geforce") || r_stristr_ascii(r, "quadro")) {
        if (r_stristr_ascii(r, "tegra")) {
            return R_GPU_CLASS_INTEGRATED;
        }
        return R_GPU_CLASS_DISCRETE;
    }

    // AMD / ATI: APU integrated GPUs report "Radeon(TM) Graphics", "Radeon 780M",
    // "Radeon Vega 8", "Vangogh", "Rembrandt", "Phoenix", "Cezanne", "Renoir",
    // "Picasso", "Raven", "Kaveri", "Carrizo", "Strix", etc. Discrete cards
    // report RX / R9 / R7 / R5 / HD / Pro / FirePro / Instinct / Fury / Radeon VII.
    if (r_stristr_ascii(v, "amd") || r_stristr_ascii(v, "ati") ||
        r_stristr_ascii(v, "advanced micro") ||
        r_stristr_ascii(r, "radeon") || r_stristr_ascii(r, "amd ")) {
        if (r_stristr_ascii(r, "radeon(tm) graphics") ||
            r_stristr_ascii(r, "radeon graphics") ||
            r_stristr_ascii(r, "vega 3") ||
            r_stristr_ascii(r, "vega 6") ||
            r_stristr_ascii(r, "vega 7") ||
            r_stristr_ascii(r, "vega 8") ||
            r_stristr_ascii(r, "vega 10") ||
            r_stristr_ascii(r, "vega 11") ||
            r_stristr_ascii(r, "610m") ||
            r_stristr_ascii(r, "660m") ||
            r_stristr_ascii(r, "680m") ||
            r_stristr_ascii(r, "740m") ||
            r_stristr_ascii(r, "760m") ||
            r_stristr_ascii(r, "780m") ||
            r_stristr_ascii(r, "880m") ||
            r_stristr_ascii(r, "890m") ||
            r_stristr_ascii(r, "vangogh") ||
            r_stristr_ascii(r, "rembrandt") ||
            r_stristr_ascii(r, "phoenix") ||
            r_stristr_ascii(r, "cezanne") ||
            r_stristr_ascii(r, "renoir") ||
            r_stristr_ascii(r, "raven") ||
            r_stristr_ascii(r, "picasso") ||
            r_stristr_ascii(r, "apu")) {
            return R_GPU_CLASS_INTEGRATED;
        }
        return R_GPU_CLASS_DISCRETE;
    }

    return R_GPU_CLASS_UNKNOWN;
}

r_opengl_config_t R_GetGLConfig(void)
{
    const refexport_t *re = R_EnsureBackend();
    if (re && re->GetGLConfig) {
        return re->GetGLConfig();
    }
    return (r_opengl_config_t){ .colorbits = 24, .depthbits = 24 };
}

bool R_GetHardwareInfo(r_hw_info_t *out)
{
    if (!out) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    const refexport_t *re = R_EnsureBackend();
    if (re && re->GetHardwareInfo) {
        return re->GetHardwareInfo(out);
    }
    return false;
}

void R_AddDebugText_(const vec3_t origin, const vec3_t angles, const char *text,
                     float size, color_t color, uint32_t time, bool depth_test)
{
    const refexport_t *re = R_EnsureBackend();
    if (re && re->AddDebugText) {
        re->AddDebugText(origin, angles, text, size, color, time, depth_test);
    }
}

typedef struct {
    const char *gl_name;
    const char *vk_name;
    const char *default_val;
    int         flags;
} r_shared_cvar_pair_t;

static const r_shared_cvar_pair_t r_shared_cvar_pairs[] = {
    /* Bloom */
    { "gl_bloom",                    "vk_bloom",                    "1",     CVAR_ARCHIVE },
    { "gl_bloom_iterations",         "vk_bloom_iterations",         "1",     CVAR_ARCHIVE },
    { "gl_bloom_levels",             "vk_bloom_levels",             "5",     CVAR_ARCHIVE },
    { "gl_bloom_downscale",          "vk_bloom_downscale",          "2",     CVAR_ARCHIVE },
    { "gl_bloom_firefly",            "vk_bloom_firefly",            "10.0",  CVAR_ARCHIVE },
    { "gl_bloom_sigma",              "vk_bloom_sigma",              "8.0",   CVAR_ARCHIVE },
    { "gl_bloom_threshold",          "vk_bloom_threshold",          "1.0",   CVAR_ARCHIVE },
    { "gl_bloom_knee",               "vk_bloom_knee",               "0.5",   CVAR_ARCHIVE },
    { "gl_bloom_intensity",          "vk_bloom_intensity",          "1.0",   CVAR_ARCHIVE },
    { "gl_bloom_saturation",         "vk_bloom_saturation",         "1.0",   CVAR_ARCHIVE },
    { "gl_bloom_scene_saturation",   "vk_bloom_scene_saturation",   "1.0",   CVAR_ARCHIVE },
    { "gl_showbloom",                "vk_showbloom",                "0",     CVAR_CHEAT },

    /* HDR & Auto-Exposure */
    { "gl_hdr",                      "vk_hdr",                      "0",     CVAR_ARCHIVE | CVAR_REFRESH },
    { "gl_hdr_tonemap",              "vk_hdr_tonemap",              "0",     CVAR_ARCHIVE },
    { "gl_hdr_exposure",             "vk_hdr_exposure",             "1.0",   CVAR_ARCHIVE },
    { "gl_hdr_white",                "vk_hdr_white",                "4.0",   CVAR_ARCHIVE },
    { "gl_hdr_gamma",                "vk_hdr_gamma",                "2.2",   CVAR_ARCHIVE },
    { "gl_hdr_auto_exposure",        "vk_hdr_auto_exposure",        "0",     CVAR_ARCHIVE | CVAR_REFRESH },
    { "gl_hdr_auto_min_luma",        "vk_hdr_auto_min_luma",        "0.05",  CVAR_ARCHIVE },
    { "gl_hdr_auto_max_luma",        "vk_hdr_auto_max_luma",        "4.0",   CVAR_ARCHIVE },
    { "gl_hdr_auto_speed",           "vk_hdr_auto_speed",           "2.0",   CVAR_ARCHIVE },

    /* Color Correction, Split Toning & LUT */
    { "gl_color_correction",         "vk_color_correction",         "1",     CVAR_ARCHIVE },
    { "gl_color_brightness",         "vk_color_brightness",         "0.0",   CVAR_ARCHIVE },
    { "gl_color_contrast",           "vk_color_contrast",           "1.0",   CVAR_ARCHIVE },
    { "gl_color_saturation",         "vk_color_saturation",         "1.0",   CVAR_ARCHIVE },
    { "gl_color_tint",               "vk_color_tint",               "white", CVAR_ARCHIVE },
    { "gl_color_split_shadows",      "vk_color_split_shadows",      "white", CVAR_ARCHIVE },
    { "gl_color_split_highlights",   "vk_color_split_highlights",   "white", CVAR_ARCHIVE },
    { "gl_color_split_strength",     "vk_color_split_strength",     "0.0",   CVAR_ARCHIVE },
    { "gl_color_split_balance",      "vk_color_split_balance",      "0.0",   CVAR_ARCHIVE },
    { "gl_color_lut",                "vk_color_lut",                "",      CVAR_ARCHIVE },
    { "gl_color_lut_intensity",      "vk_color_lut_intensity",      "1.0",   CVAR_ARCHIVE },

    /* Water, Fog, World & Entities */
    { "gl_waterwarp",                "vk_waterwarp",                "1",     CVAR_ARCHIVE },
    { "gl_warp_refraction",          "vk_warp_refraction",          "0.1",   0 },
    { "gl_fog",                      "vk_fog",                      "1",     0 },
    { "gl_drawsky",                  "vk_drawsky",                  "1",     CVAR_ARCHIVE },
    { "gl_drawworld",                "vk_draw_world",               "1",     CVAR_CHEAT },
    { "gl_drawentities",             "vk_drawentities",             "1",     CVAR_CHEAT },
    { "vk_drawentities",             "vk_draw_entities",            "1",     CVAR_CHEAT },
    { "gl_draworder",                "vk_draworder",                "1",     0 },
    { "gl_cull_models",              "vk_cull_models",              "1",     0 },
    { "gl_celshading",               "vk_celshading",               "0",     CVAR_ARCHIVE },
    { "gl_vertexlight",              "vk_vertexlight",              "0",     CVAR_ARCHIVE },
    { "gl_doublelight_entities",     "vk_doublelight_entities",     "0",     CVAR_ARCHIVE },
    { "gl_invert",                   "vk_invert",                   "0",     CVAR_FILES | CVAR_ARCHIVE },
    { "gl_partscale",                "vk_partscale",                "2",     CVAR_ARCHIVE },
    { "gl_partstyle",                "vk_particle_style",           "0",     CVAR_ARCHIVE },
    { "gl_partshape",                "vk_particle_shape",           "0",     0 },
    { "gl_beamstyle",                "vk_beam_style",               "0",     CVAR_ARCHIVE },
    { "gl_flarespeed",               "vk_flare_fade_speed",         "8",     0 },
    { "gl_md5_load",                 "vk_md5_load",                 "1",     CVAR_FILES },
    { "gl_md5_use",                  "vk_md5_use",                  "1",     0 },
    { "gl_md5_distance",             "vk_md5_distance",             "2048",  0 },
    { "gl_bilerp_chars",             "vk_bilerp_chars",             "0",     0 },
    { "gl_bilerp_pics",              "vk_bilerp_pics",              "0",     0 },
    { "gl_bilerp_skies",             "vk_bilerp_skies",             "1",     0 },
    { "gl_showtris",                 "vk_showtris",                 "0",     CVAR_CHEAT },
    { "gl_showorigins",              "vk_showorigins",              "0",     CVAR_CHEAT },
    { "gl_showtearing",              "vk_showtearing",              "0",     CVAR_CHEAT },
    { "gl_gpulerp",                  "vk_md2_gpu_lerp",             "1",     CVAR_ARCHIVE | CVAR_REFRESH },
    { "gl_shaders",                  "vk_shaders",                  "1",     0 },

    /* Canonical r_* <-> legacy gl_* pairs for Vulkan compatibility */
    { "gl_polyblend",                "r_polyblend",                 "1",     0 },
    { "gl_glowmap_intensity",        "r_glowmap_intensity",         "1",     0 },
    { "gl_lightmap",                 "r_lightmap",                  "0",     CVAR_CHEAT },
    { "gl_lightgrid",                "r_lightgrid",                 "1",     0 },
    { "gl_picmip",                   "r_picmip",                    "0",     CVAR_FILES },
    { "gl_anisotropy",               "r_anisotropy",                "1",     0 },
    { "vk_anisotropy",               "r_anisotropy",                "1",     0 },
    { "gl_screenshot_format",        "r_screenshot_format",         "png",   0 },
    { "gl_screenshot_quality",       "r_screenshot_quality",        "90",    0 },
    { "gl_screenshot_compression",   "r_screenshot_compression",    "6",     0 },
    { "gl_screenshot_template",      "r_screenshot_template",       "quakeXXX", 0 },
};

void R_RegisterSharedCvarSync(bool vulkan_active)
{
    for (size_t i = 0; i < q_countof(r_shared_cvar_pairs); i++) {
        const r_shared_cvar_pair_t *p = &r_shared_cvar_pairs[i];
        const char *primary_name = vulkan_active ? p->vk_name : p->gl_name;
        const char *alias_name = vulkan_active ? p->gl_name : p->vk_name;

        cvar_t *primary = Cvar_FindVar(primary_name);
        if (!primary) {
            primary = Cvar_Get(primary_name, p->default_val, p->flags);
        }
        cvar_t *alias = Cvar_FindVar(alias_name);
        if (!alias) {
            alias = Cvar_Get(alias_name, primary->string,
                             (p->flags & ~CVAR_ARCHIVE) | CVAR_NOARCHIVE);
        }
        R_CvarSync_Register(primary, alias, NULL);
    }
}
