/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2 and is distributed under the terms of the GNU
General Public License, version 2 or (at your option) any later version.
===========================================================================
*/
#pragma once

#include "common/game_profile.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    FNTECH2_ICON_MODE_ENGINE = 0,  // Always show fnTech2 engine emblem
    FNTECH2_ICON_MODE_BUILTIN = 1, // Built-in high-res remade emblem for active profile
    FNTECH2_ICON_MODE_INSTALL = 2, // Prefer retail install icon when present, else built-in remake
} fntech2_game_icon_mode_t;

typedef enum {
    FNTECH2_ICON_SRC_NONE = 0,
    FNTECH2_ICON_SRC_ENGINE,
    FNTECH2_ICON_SRC_BUILTIN,
    FNTECH2_ICON_SRC_INSTALL,
} fntech2_game_icon_source_t;

typedef struct {
    uint8_t bg_rgb[3];
    uint8_t caption_rgb[3];
    uint8_t accent_rgb[3];
    uint8_t text_rgb[3];
} fntech2_console_theme_t;

// Render a size x size straight-alpha RGBA (4 bytes/pixel, top-to-bottom)
// window/taskbar icon for the given profile and cl_gameIcon mode.
// Returns which icon source was actually produced.
fntech2_game_icon_source_t Com_GameIcon_RenderRGBA(const fntech2_game_profile_t *profile,
                                                   int mode,
                                                   const char *install_dir,
                                                   int size,
                                                   uint8_t *out_rgba);

// Return subtle dark console/caption colors matched to the active profile.
void Com_GameIcon_GetProfileTheme(const fntech2_game_profile_t *profile,
                                  fntech2_console_theme_t *out_theme);

// Format OS window / dedicated console title cleanly for the active profile.
void Com_GameIcon_FormatWindowTitle(const fntech2_game_profile_t *profile,
                                    int mode,
                                    bool dedicated,
                                    char *out,
                                    size_t out_size);

// Format desktop application ID (Wayland app_id / X11 WM_CLASS).
void Com_GameIcon_FormatAppId(const fntech2_game_profile_t *profile,
                              int mode,
                              char *out,
                              size_t out_size);

#ifdef __cplusplus
}
#endif
