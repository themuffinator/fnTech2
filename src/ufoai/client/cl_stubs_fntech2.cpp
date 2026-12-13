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
 * Honest offline stubs for optional legacy UFO:AI services (HTTP downloader,
 * IRC chat, OGM/Theora video, Mumble positional audio, SDL1.2 joystick) plus
 * fnTech2 video-state synchronization (cl_video.h).
 */

#include "../ufoai_platform.h"
#include "client.h"
#include "cl_http.h"
#include "cl_irc.h"
#include "cl_video.h"
#include "cinematic/cl_cinematic_ogm.h"
#include "input/cl_joystick.h"
#include "sound/s_mumble.h"
#include "renderer/r_local.h"
#include "renderer/r_main.h"

extern "C" {
    /* Query current fnTech2 framebuffer pixel size */
    typedef struct {
        int width;
        int height;
        int flags;
    } fntech2_rconfig_prefix_t;
    extern fntech2_rconfig_prefix_t r_config;
}

namespace ufoai {

/* =========================================================================
 * Video State Bridge (cl_video.h)
 * (vid_*Pool globals are defined in cl_main.cpp)
 * ========================================================================= */

viddef_t viddef;

cvar_t* vid_fullscreen;
cvar_t* vid_stretch;
cvar_t* vid_mode;
cvar_t* vid_gamma;
cvar_t* vid_ignoregamma;
cvar_t* vid_grabmouse;

static const vidmode_t g_vid_modes[] = {
    { 1024,  768, 0 },
    { 1280,  720, 1 },
    { 1280,  800, 2 },
    { 1280, 1024, 3 },
    { 1366,  768, 4 },
    { 1440,  900, 5 },
    { 1600,  900, 6 },
    { 1680, 1050, 7 },
    { 1920, 1080, 8 },
    { 2560, 1440, 9 },
};

void VID_SyncFromHost(int width, int height) {
    if (width <= 0) width = 1024;
    if (height <= 0) height = 768;

    viddef.context.width = (unsigned)width;
    viddef.context.height = (unsigned)height;
    viddef.stretch = vid_stretch ? (vid_stretch->integer != 0) : false;

    const float aspect = (float)width / (float)height;
    const float norm_aspect = (float)VID_NORM_WIDTH / (float)VID_NORM_HEIGHT;

    if (viddef.stretch) {
        viddef.virtualWidth = VID_NORM_WIDTH;
        viddef.virtualHeight = VID_NORM_HEIGHT;
        viddef.rx = (float)width / (float)VID_NORM_WIDTH;
        viddef.ry = (float)height / (float)VID_NORM_HEIGHT;
    } else if (aspect >= norm_aspect) {
        /* Widescreen: keep virtual height = 768 and expand virtual width cleanly */
        viddef.virtualHeight = VID_NORM_HEIGHT;
        viddef.virtualWidth = (int)((float)VID_NORM_HEIGHT * aspect + 0.5f);
        if (viddef.virtualWidth < VID_NORM_WIDTH) viddef.virtualWidth = VID_NORM_WIDTH;
        viddef.rx = (float)width / (float)viddef.virtualWidth;
        viddef.ry = (float)height / (float)viddef.virtualHeight;
    } else {
        viddef.virtualWidth = VID_NORM_WIDTH;
        viddef.virtualHeight = (int)((float)VID_NORM_WIDTH / aspect + 0.5f);
        if (viddef.virtualHeight < VID_NORM_HEIGHT) viddef.virtualHeight = VID_NORM_HEIGHT;
        viddef.rx = (float)width / (float)viddef.virtualWidth;
        viddef.ry = (float)height / (float)viddef.virtualHeight;
    }

    viddef.x = 0;
    viddef.y = 0;
    viddef.viewWidth = width;
    viddef.viewHeight = height;
}

void VID_Init(void) {
    if (!vid_genericPool) vid_genericPool = Mem_CreatePool("Vid: Generic");
    if (!vid_imagePool)   vid_imagePool   = Mem_CreatePool("Vid: Image system");
    if (!vid_lightPool)   vid_lightPool   = Mem_CreatePool("Vid: Light system");
    if (!vid_modelPool)   vid_modelPool   = Mem_CreatePool("Vid: Model system");

    vid_fullscreen = Cvar_Get("vid_fullscreen", "0", CVAR_ARCHIVE, "Fullscreen video mode");
    vid_stretch = Cvar_Get("vid_stretch", "0", CVAR_ARCHIVE, "Stretch UI to 4:3");
    vid_mode = Cvar_Get("vid_mode", "-1", CVAR_ARCHIVE, "Video mode index");
    vid_gamma = Cvar_Get("vid_gamma", "1.0", CVAR_ARCHIVE, "Display gamma");
    vid_ignoregamma = Cvar_Get("vid_ignoregamma", "0", CVAR_ARCHIVE, "Ignore gamma adjustment");
    vid_grabmouse = Cvar_Get("vid_grabmouse", "0", CVAR_ARCHIVE, "Grab mouse cursor");

    int w = ::r_config.width > 0 ? ::r_config.width : 1280;
    int h = ::r_config.height > 0 ? ::r_config.height : 720;
    VID_SyncFromHost(w, h);

    R_Init();
}

void VID_Minimize(void) {}

int VID_GetModeNums(void) {
    return (int)lengthof(g_vid_modes);
}

bool VID_GetModeInfo(int modeIndex, vidmode_t* modeInfo) {
    if (!modeInfo || modeIndex < 0 || modeIndex >= (int)lengthof(g_vid_modes))
        return false;
    *modeInfo = g_vid_modes[modeIndex];
    return true;
}

/* =========================================================================
 * Honest Offline Stubs for Optional Services
 * ========================================================================= */

void CL_CancelHTTPDownloads(bool /*permKill*/) {}
bool CL_QueueHTTPDownload(const char* /*ufoPath*/) { return false; }
void CL_RunHTTPDownloads(void) {}
bool CL_PendingHTTPDownloads(void) { return false; }
void CL_SetHTTPServer(const char* /*URL*/) {}
void CL_HTTP_Cleanup(void) {}
bool CL_CheckOrDownloadFile(const char* filename) {
    return filename && FS_CheckFile("%s", filename) != -1;
}
void HTTP_InitStartup(void) {}

void Irc_Init(void) {}
void Irc_Shutdown(void) {}
void Irc_Logic_Frame(void) {}

int CIN_OGM_OpenCinematic(struct cinematic_s* /*cin*/, const char* filename) {
    Com_Printf("UFO:AI: OGM cinematic '%s' unavailable (no OGM decoder enabled).\n",
               filename ? filename : "");
    return 0;
}
void CIN_OGM_CloseCinematic(struct cinematic_s* /*cin*/) {}
bool CIN_OGM_RunCinematic(struct cinematic_s* /*cin*/) { return false; }
void CIN_OGM_Init(void) {}

void S_MumbleInit(void) {}
void S_MumbleLink(void) {}
void S_MumbleUnlink(void) {}
void S_MumbleUpdate(const vec3_t /*origin*/, const vec3_t /*forward*/,
                    const vec3_t /*right*/, const vec3_t /*up*/) {}

void IN_JoystickMove(void) {}
void IN_StartupJoystick(void) {}
void IN_JoystickInitMenu(void) {}

} // namespace ufoai
