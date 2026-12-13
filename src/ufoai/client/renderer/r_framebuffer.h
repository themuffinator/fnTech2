/* Adapted for fnTech2 from UFO: Alien Invasion 2.5 (https://github.com/ufoaiorg/ufoai, GPL-2.0-or-later). */
#pragma once

#include "../../ufoai_platform.h"

namespace ufoai {

typedef struct {
    int x;
    int y;
    int width;
    int height;
} r_viewport_t;

typedef struct {
    int width;
    int height;
    int samples;
    vec4_t clearColor;
    r_viewport_t viewport;
    int pixelFormat;
    int byteFormat;
    unsigned int depth;
    unsigned int fbo;
    int nTextures;
    unsigned int* textures;
    unsigned int proxyFBO;
} r_framebuffer_t;

void R_InitFBObjects(void);
void R_ShutdownFBObjects(void);
r_framebuffer_t* R_CreateFramebuffer(int width, int height, int ntextures, bool depth, bool halfFloat, unsigned int* filters);
void R_DeleteFBObject(r_framebuffer_t* buf);
void R_SetupViewport(r_framebuffer_t* buf, int x, int y, int width, int height);
void R_UseViewport(const r_framebuffer_t* buf);
void R_ResolveMSAA(const r_framebuffer_t* buf);
void R_UseFramebuffer(const r_framebuffer_t* buf);
void R_DrawBuffers(unsigned int n);
void R_BindColorAttachments(unsigned int n, unsigned int* attachments);
bool R_EnableRenderbuffer(bool enable);
bool R_RenderbufferEnabled(void);

} // namespace ufoai
