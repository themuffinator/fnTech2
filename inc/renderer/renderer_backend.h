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

#pragma once

#include "refresh/refresh.h"

typedef struct refexport_s {
    const char *name;
    bool is_vulkan;

    bool (*Init)(bool total);
    void (*Shutdown)(bool total);

    void (*BeginRegistration)(const char *map);
    void (*PrefetchModels)(const char *const *names, int count);
    void (*PrefetchImages)(const char *const *names, const imagetype_t *types,
                           const imageflags_t *flags, int count);
    qhandle_t (*RegisterModel)(const char *name);
    qhandle_t (*RegisterImage)(const char *name, imagetype_t type, imageflags_t flags);
    qhandle_t (*RegisterRawImage)(const char *name, int width, int height, byte *pic,
                                  imagetype_t type, imageflags_t flags);
    void (*UnregisterImage)(qhandle_t handle);
    void (*SetSky)(const char *name, float rotate, bool autorotate, const vec3_t axis);
    void (*EndRegistration)(void);

    void (*RenderFrame)(const refdef_t *fd);
    void (*LightPoint)(const vec3_t origin, vec3_t light);

    void (*SetClipRect)(const clipRect_t *clip);
    float (*ClampScale)(cvar_t *var);
    void (*SetScale)(float scale);
    void (*DrawChar)(int x, int y, int flags, int ch, color_t color, qhandle_t font);
    void (*DrawStretchChar)(int x, int y, int w, int h, int flags, int ch,
                            color_t color, qhandle_t font);
    int (*DrawStringStretch)(int x, int y, int scale, int flags, size_t maxChars,
                             const char *string, color_t color, qhandle_t font);
    int (*DrawKFontChar)(int x, int y, int scale, int flags, uint32_t codepoint,
                         color_t color, const kfont_t *kfont);

    bool (*GetPicSize)(int *w, int *h, qhandle_t pic);
    void (*DrawPic)(int x, int y, color_t color, qhandle_t pic);
    void (*DrawStretchPic)(int x, int y, int w, int h, color_t color, qhandle_t pic);
    void (*DrawStretchSubPic)(int x, int y, int w, int h,
                              float s1, float t1, float s2, float t2,
                              color_t color, qhandle_t pic);
    void (*DrawStretchRotatePic)(int x, int y, int w, int h, color_t color, float angle,
                                 int pivot_x, int pivot_y, qhandle_t pic);
    void (*DrawKeepAspectPic)(int x, int y, int w, int h, color_t color, qhandle_t pic);
    void (*DrawStretchRaw)(int x, int y, int w, int h);
    void (*UpdateRawPic)(int pic_w, int pic_h, const uint32_t *pic);
    bool (*UpdateImageRGBA)(qhandle_t handle, int width, int height, const byte *pic);
    bool (*UpdateImageRGBASubRect)(qhandle_t handle, int x, int y, int width, int height, const byte *pic);
    void (*TileClear)(int x, int y, int w, int h, qhandle_t pic);
    void (*DrawFill8)(int x, int y, int w, int h, int c);
    void (*DrawFill32)(int x, int y, int w, int h, color_t color);
    r_ui_geom_t (*UI_CompileGeometry)(const r_ui_vertex_t *verts, uint32_t num_verts,
                                      const uint32_t *indices, uint32_t num_indices);
    void (*UI_RenderGeometry)(r_ui_geom_t geom, float tx, float ty,
                              const float *transform_4x4, qhandle_t texture,
                              r_ui_blend_t blend, const clipRect_t *scissor_px);
    void (*UI_ReleaseGeometry)(r_ui_geom_t geom);
    void (*UI_DrawGeometry)(const r_ui_vertex_t *verts, uint32_t num_verts,
                            const uint32_t *indices, uint32_t num_indices,
                            float tx, float ty, const float *transform_4x4,
                            qhandle_t texture, r_ui_blend_t blend,
                            const clipRect_t *scissor_px);
    void (*UI_DrawRoundedRectSDF)(const r_ui_sdf_panel_t *panel, const clipRect_t *scissor_px);
    uint32_t (*UI_PushLayer)(const clipRect_t *scissor_px);
    void (*UI_CompositeLayer)(uint32_t src_layer, uint32_t dst_layer,
                              r_ui_blend_t blend, float opacity,
                              const clipRect_t *scissor_px);
    void (*UI_PopLayer)(void);
    void (*DrawMenuBlur)(float strength);

    void (*Mesh3D_BeginView)(const r_mesh3d_view_t *view);
    r_mesh3d_geom_t (*Mesh3D_Compile)(const r_mesh3d_vertex_t *verts, uint32_t num_verts,
                                      const uint32_t *indices, uint32_t num_indices);
    void (*Mesh3D_DrawCompiled)(r_mesh3d_geom_t geom, const float *model_mat4,
                                qhandle_t texture, qhandle_t lightmap,
                                uint32_t flags, const float color[4]);
    void (*Mesh3D_Release)(r_mesh3d_geom_t geom);
    void (*Mesh3D_DrawImmediate)(const r_mesh3d_vertex_t *verts, uint32_t num_verts,
                                 const uint32_t *indices, uint32_t num_indices,
                                 const float *model_mat4, qhandle_t texture,
                                 qhandle_t lightmap, uint32_t flags,
                                 const float color[4]);
    void (*Mesh3D_EndView)(void);

    void (*BeginFrame)(void);
    void (*EndFrame)(void);
    void (*ModeChanged)(int width, int height, int flags);
    void (*OnDisplayTopologyChanged)(void);
    bool (*VideoSync)(void);

    void (*ExpireDebugObjects)(void);
    bool (*SupportsPerPixelLighting)(void);
    bool (*SupportsDebugLines)(void);
    r_opengl_config_t (*GetGLConfig)(void);
    bool (*GetHardwareInfo)(r_hw_info_t *out);
    void (*AddDebugText)(const vec3_t origin, const vec3_t angles, const char *text,
                         float size, color_t color, uint32_t time, bool depth_test);
    bool (*CaptureThumbnailTGA)(const char *rel_path, int max_w, int max_h);
} refexport_t;

bool R_WriteThumbnailTGAFromRGB(const char *rel_path,
                                const byte *src, int src_w, int src_h,
                                int src_stride, int src_bpp, bool flip_y,
                                int max_w, int max_h);

extern uint32_t d_8to24table[256];

const refexport_t *GL_GetRefAPI(void);
#if USE_VULKAN
const refexport_t *VK_GetRefAPI(void);
#endif
