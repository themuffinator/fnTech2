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

#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Initialize the UFO: Alien Invasion 2.5 runtime under the active ufoai profile.
 * dedicated: true for fntech2.ded (server-only), false for fntech2 (client+listen).
 * basedir:   root installation directory (containing base/0*.pk3 and base/game.dll).
 * homedir:   writable user/test directory (saves, configs, logs).
 */
bool UFOAI_Init(bool dedicated, const char *basedir, const char *homedir,
                int argc, char **argv);

/** Shut down the UFO:AI runtime cleanly and release all resources. */
void UFOAI_Shutdown(void);

/** Advance UFO:AI server/client timers by one engine frame. Returns false on quit. */
bool UFOAI_Frame(int msec);

/** Render the active UFO:AI frame (2D UI + 3D Geoscape/Battlescape/models) via fnTech2 refexport_t. */
void UFOAI_RenderFrame(void);

/** Notify UFO:AI that the window/framebuffer pixel size changed. */
void UFOAI_OnVideoModeChanged(int width, int height);

/**
 * Notify UFO:AI around renderer backend restarts (e.g., live OpenGL <-> Vulkan switch).
 * shutdown_only=true releases renderer handles before the old backend shuts down;
 * shutdown_only=false rebuilds images/fonts/compiled meshes after the new backend is ready.
 */
void UFOAI_OnRendererRestart(bool shutdown_only);

/** Forward keyboard/mouse-button event from fnTech2's input system (K_* key code). */
void UFOAI_KeyEvent(int fntech2_key, bool down, unsigned time_ms);

/** Forward Unicode character input from fnTech2's input system. */
void UFOAI_CharEvent(int unicode_char);

/** Forward mouse pointer movement (window client pixels and relative delta). */
void UFOAI_MouseMove(int abs_x, int abs_y, int rel_x, int rel_y);

/** Forward mouse wheel delta (positive dy = scroll up). */
void UFOAI_MouseWheel(int dx, int dy);

/** Queue a console command into UFO:AI's command buffer (works for both client and dedicated). */
void UFOAI_ExecuteCommand(const char *cmd);

/** Returns true when UFO:AI wants the OS/software mouse pointer visible (always true in strategy UI). */
bool UFOAI_WantsCursorVisible(void);

/** Returns true if UFO:AI runtime is currently initialized. */
bool UFOAI_IsInitialized(void);

/** Returns true when UFO:AI has requested a clean exit (quit command / Quit button). */
bool UFOAI_QuitRequested(void);

#ifdef __cplusplus
}
#endif
