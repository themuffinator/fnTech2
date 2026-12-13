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
 * Cross-platform clean-room Heretic II ABI v3 probe game module.
 * Exports GetGameAPI() using the frozen 75-slot h2_game_import_t and
 * 25-field h2_game_export_t contracts so heretic2_proxy can be exercised
 * live on both 64-bit and 32-bit hosts without retail Win32 DLLs.
 */

#include "shared/heretic2_game.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static h2_game_import_t gi;
static h2_game_export_t globals;

static h2_edict_t       probe_edicts[64];
static h2_gclient_t     probe_clients[8];
static int              probe_frame_count;

void Com_LPrintf(print_type_t type, const char *fmt, ...)
{
    (void)type;
    if (gi.dprintf && fmt)
        gi.dprintf("%s", fmt);
}

void Com_Error(error_type_t code, const char *fmt, ...)
{
    (void)code;
    if (gi.error)
        gi.error("%s", fmt ? fmt : "probe error");
    abort();
}

static void probe_init(void)
{
    memset(probe_edicts, 0, sizeof(probe_edicts));
    memset(probe_clients, 0, sizeof(probe_clients));
    probe_frame_count = 0;
    gi.dprintf("heretic2_probe_game: InitGame (API %d)\n", H2_GAME_API_VERSION);
}

static void probe_shutdown(void)
{
    gi.dprintf("heretic2_probe_game: ShutdownGame (frames=%d)\n", probe_frame_count);
}

static void probe_spawn_entities(const char *mapname, const char *entstring, const char *spawnpoint)
{
    (void)entstring;
    (void)spawnpoint;
    memset(probe_edicts, 0, sizeof(probe_edicts));
    probe_edicts[0].inuse = 1;
    probe_edicts[0].solid = 4; /* SOLID_BSP */
    probe_edicts[0].s.number = 0;
    probe_edicts[0].s.modelindex = 1;
    globals.num_edicts = 10;

    gi.configstring(H2_CS_NAME, mapname ? mapname : "probe");
    gi.configstring(H2_CS_SKY, "ss");
    gi.configstring(H2_CS_STATUSBAR,
        "yb -74 xl 16 bar 8 16 60 yb -44 xl 40 pic 4 xl 76 pic 2 am xr -112 pic 0 hnum");

    /* Spawn a torch entity with persistent FX and toggleable fmnodeinfo mask */
    h2_edict_t *torch = &probe_edicts[9];
    torch->inuse = 1;
    torch->s.number = 9;
    VectorSet(torch->s.origin, 64.0f, 0.0f, 32.0f);
    torch->s.scale = 1.0f;
    torch->s.fmnodeinfo[1].flags = H2_FMNI_NO_DRAW;
    torch->s.fmnodeinfo[4].flags = H2_FMNI_NO_DRAW;
    gi.linkentity(torch);
    if (gi.CreatePersistantEffect) {
        gi.CreatePersistantEffect(&torch->s, H2_FX_TORCH_FLAME, 0, torch->s.origin, "");
    }
}

static void probe_construct_entities(void)
{
}

static void probe_write_game(const char *filename, int autosave)
{
    FILE *f = fopen(filename, "wb");
    if (f) {
        fprintf(f, "H2PROBE_GAME %d %d\n", probe_frame_count, autosave);
        fclose(f);
    }
}

static void probe_read_game(const char *filename)
{
    FILE *f = fopen(filename, "rb");
    if (f) {
        int fc = 0, as = 0;
        if (fscanf(f, "H2PROBE_GAME %d %d", &fc, &as) == 2)
            probe_frame_count = fc;
        fclose(f);
    }
}

static void probe_write_level(const char *filename)
{
    FILE *f = fopen(filename, "wb");
    if (f) {
        fprintf(f, "H2PROBE_LEVEL %d\n", probe_frame_count);
        fclose(f);
    }
}

static void probe_read_level(const char *filename)
{
    FILE *f = fopen(filename, "rb");
    if (f) {
        int fc = 0;
        if (fscanf(f, "H2PROBE_LEVEL %d", &fc) == 1)
            probe_frame_count = fc;
        fclose(f);
    }
}

static int probe_client_connect(h2_edict_t *ent, char *userinfo)
{
    (void)userinfo;
    int idx = (int)(ent - probe_edicts);
    if (idx >= 1 && idx <= 8) {
        ent->inuse = 1;
        ent->s.number = idx;
        ent->client = &probe_clients[idx - 1];
        memset(ent->client, 0, sizeof(*ent->client));
        ent->client->ps.fov = 90.0f;
        ent->client->ps.pmove.gravity = H2_DEFAULT_GRAVITY;
        ent->client->ps.stats[1] = 100;
        ent->client->ps.stats[34] = 1;
        ent->client->ps.stats[35] = 50;
    }
    return 1;
}

static void probe_client_begin(h2_edict_t *ent)
{
    ent->inuse = 1;
    ent->s.modelindex = 255;
    VectorSet(ent->mins, -16.0f, -16.0f, -24.0f);
    VectorSet(ent->maxs, 16.0f, 16.0f, 32.0f);
    gi.linkentity(ent);
}

static void probe_client_userinfo_changed(h2_edict_t *ent, char *userinfo)
{
    (void)ent;
    (void)userinfo;
}

static void probe_client_disconnect(h2_edict_t *ent)
{
    ent->inuse = 0;
    gi.unlinkentity(ent);
}

static void probe_client_command(h2_edict_t *ent)
{
    const char *cmd = gi.argv(0);
    if (cmd && !strcmp(cmd, "probe_fx")) {
        gi.CreateEffect(&ent->s, H2_FX_TELEPORT_IN, 0, ent->s.origin, "");
    }
}

static void probe_client_think(h2_edict_t *ent, h2_usercmd_t *cmd)
{
    if (!ent || !ent->client || !cmd)
        return;
    ent->client->ps.viewangles[1] = SHORT2ANGLE(cmd->angles[1]);
}

static void probe_run_frame(void)
{
    probe_frame_count++;
}

static void probe_server_command(void)
{
}

#if defined(_WIN32)
__declspec(dllexport)
#else
__attribute__((visibility("default")))
#endif
h2_game_export_t *GetGameAPI(h2_game_import_t *import)
{
    gi = *import;

    memset(&globals, 0, sizeof(globals));
    globals.apiversion = H2_GAME_API_VERSION;
    globals.Init = probe_init;
    globals.Shutdown = probe_shutdown;
    globals.SpawnEntities = probe_spawn_entities;
    globals.WriteGame = probe_write_game;
    globals.ReadGame = probe_read_game;
    globals.WriteLevel = probe_write_level;
    globals.ReadLevel = probe_read_level;
    globals.ClientConnect = probe_client_connect;
    globals.ClientBegin = probe_client_begin;
    globals.ClientUserinfoChanged = probe_client_userinfo_changed;
    globals.ClientDisconnect = probe_client_disconnect;
    globals.ClientCommand = probe_client_command;
    globals.ClientThink = probe_client_think;
    globals.RunFrame = probe_run_frame;
    globals.ServerCommand = probe_server_command;
    globals.ConstructEntities = probe_construct_entities;
    globals.edicts = probe_edicts;
    globals.edict_size = (int)sizeof(h2_edict_t);
    globals.num_edicts = 1;
    globals.max_edicts = (int)(sizeof(probe_edicts) / sizeof(probe_edicts[0]));

    return &globals;
}
