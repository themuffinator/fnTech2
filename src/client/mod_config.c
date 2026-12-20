/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2 and is distributed under the terms of the GNU
General Public License, version 2 or (at your option) any later version.
===========================================================================
*/
#include "shared/shared.h"
#include "client/comp_mp.h"
#include "client/keys.h"
#include "client/mod_config.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/files.h"
#include "common/zone.h"

#include <stdlib.h>
#include <string.h>

static mod_cfg_snapshot_t g_base_snapshot;
static cvar_t            *fs_mod_config_isolation;

static bool is_archivable_cvar(const cvar_t *var)
{
    if (!var || !var->name || !var->string)
        return false;
    if (!(var->flags & (CVAR_ARCHIVE | CVAR_CUSTOM)))
        return false;
    if (var->flags & CVAR_NOARCHIVEMASK)
        return false;
    // Never snapshot or override fs_game / profile selectors inside a mod overlay.
    if (!Q_stricmp(var->name, "game") || !Q_stricmp(var->name, "fs_game") ||
        !Q_stricmp(var->name, "com_gameProfile") || !Q_stricmp(var->name, "com_rerelease"))
        return false;
    return true;
}

static char *dup_str_heap(const char *s)
{
    if (!s)
        return NULL;
    size_t len = strlen(s) + 1;
    char *copy = malloc(len);
    if (copy)
        memcpy(copy, s, len);
    return copy;
}

void ModCfg_InitSnapshot(mod_cfg_snapshot_t *snap)
{
    if (!snap)
        return;
    memset(snap, 0, sizeof(*snap));
}

void ModCfg_FreeSnapshot(mod_cfg_snapshot_t *snap)
{
    if (!snap)
        return;
    for (int i = 0; i < 512; i++) {
        free(snap->key_bindings[i]);
        snap->key_bindings[i] = NULL;
    }
    for (size_t i = 0; i < snap->cvar_count; i++) {
        free(snap->cvars[i].name);
        free(snap->cvars[i].value);
    }
    free(snap->cvars);
    memset(snap, 0, sizeof(*snap));
}

static bool snapshot_add_cvar(mod_cfg_snapshot_t *snap, const char *name, const char *value)
{
    if (snap->cvar_count == snap->cvar_capacity) {
        size_t next = snap->cvar_capacity ? snap->cvar_capacity * 2u : 128u;
        mod_cfg_cvar_entry_t *grown = realloc(snap->cvars, next * sizeof(*grown));
        if (!grown)
            return false;
        snap->cvars = grown;
        snap->cvar_capacity = next;
    }
    snap->cvars[snap->cvar_count].name  = dup_str_heap(name);
    snap->cvars[snap->cvar_count].value = dup_str_heap(value ? value : "");
    snap->cvar_count++;
    return true;
}

static const char *snapshot_find_cvar(const mod_cfg_snapshot_t *snap, const char *name)
{
    if (!snap || !name)
        return NULL;
    for (size_t i = 0; i < snap->cvar_count; i++) {
        if (snap->cvars[i].name && !Q_stricmp(snap->cvars[i].name, name))
            return snap->cvars[i].value;
    }
    return NULL;
}

static void capture_live_snapshot(mod_cfg_snapshot_t *snap)
{
    ModCfg_FreeSnapshot(snap);

    for (int i = 0; i < K_MAX_KEYS && i < 512; i++) {
        const char *bind = Key_GetBindingForKey(i);
        if (bind && bind[0])
            snap->key_bindings[i] = dup_str_heap(bind);
    }

    for (cvar_t *var = cvar_vars; var; var = var->next) {
        if (!is_archivable_cvar(var))
            continue;
        snapshot_add_cvar(snap, var->name, var->string);
    }
    snap->valid = true;
}

void ModCfg_CaptureBaseSnapshot(void)
{
    if (!fs_mod_config_isolation)
        fs_mod_config_isolation = Cvar_Get("fs_mod_config_isolation", "1", CVAR_ARCHIVE);
    capture_live_snapshot(&g_base_snapshot);
}

bool ModCfg_HasBaseSnapshot(void)
{
    return g_base_snapshot.valid;
}

void ModCfg_RestoreBaseSnapshot(void)
{
    if (!fs_mod_config_isolation)
        fs_mod_config_isolation = Cvar_Get("fs_mod_config_isolation", "1", CVAR_ARCHIVE);
    if (!fs_mod_config_isolation->integer || !g_base_snapshot.valid)
        return;

    for (int i = 0; i < K_MAX_KEYS && i < 512; i++) {
        const char *base_bind = g_base_snapshot.key_bindings[i];
        const char *cur_bind  = Key_GetBindingForKey(i);
        if ((base_bind && !cur_bind) || (!base_bind && cur_bind) ||
            (base_bind && cur_bind && strcmp(base_bind, cur_bind) != 0)) {
            Key_SetBinding(i, base_bind);
        }
    }

    for (size_t i = 0; i < g_base_snapshot.cvar_count; i++) {
        cvar_t *var = Cvar_FindVar(g_base_snapshot.cvars[i].name);
        if (!var || !is_archivable_cvar(var))
            continue;
        if (strcmp(var->string, g_base_snapshot.cvars[i].value) != 0)
            Cvar_SetByVar(var, g_base_snapshot.cvars[i].value, FROM_CODE);
    }
}

size_t ModCfg_FormatDeltaBuffer(const mod_cfg_snapshot_t *base,
                                const mod_cfg_snapshot_t *current,
                                char *out_buf,
                                size_t out_size)
{
    if (!base || !current || !out_buf || out_size == 0)
        return 0;

    size_t len = 0;
    len += Q_scnprintf(out_buf + len, out_size - len,
                       "// generated by " APPLICATION " (per-mod config overlay)\n");

    for (int i = 0; i < 512; i++) {
        const char *b = base->key_bindings[i];
        const char *c = current->key_bindings[i];
        bool same = (!b && !c) || (b && c && strcmp(b, c) == 0);
        if (same)
            continue;

        const char *kname = Key_KeynumToString(i);
        if (!kname || !kname[0])
            continue;

        if (c && c[0])
            len += Q_scnprintf(out_buf + len, out_size - len, "bind %s \"%s\"\n", kname, c);
        else
            len += Q_scnprintf(out_buf + len, out_size - len, "unbind %s\n", kname);
    }

    for (size_t i = 0; i < current->cvar_count; i++) {
        const char *name = current->cvars[i].name;
        const char *val  = current->cvars[i].value;
        if (!name || !val)
            continue;

        const char *base_val = snapshot_find_cvar(base, name);
        if (base_val && strcmp(base_val, val) == 0)
            continue;

        len += Q_scnprintf(out_buf + len, out_size - len, "set %s \"%s\"\n", name, val);
    }

    return len;
}

bool ModCfg_WriteConfigAtomic(const char *cfg_name)
{
    if (!cfg_name || !cfg_name[0])
        return false;

    if (!fs_mod_config_isolation)
        fs_mod_config_isolation = Cvar_Get("fs_mod_config_isolation", "1", CVAR_ARCHIVE);

    bool mod_overlay = FS_IsModActive() && fs_mod_config_isolation->integer && g_base_snapshot.valid;

    if (mod_overlay) {
        mod_cfg_snapshot_t cur;
        ModCfg_InitSnapshot(&cur);
        capture_live_snapshot(&cur);

        size_t cap = 65536u;
        char *buf = Z_Malloc(cap);
        size_t len = ModCfg_FormatDeltaBuffer(&g_base_snapshot, &cur, buf, cap);
        ModCfg_FreeSnapshot(&cur);

        int ret = FS_WriteFileAtomic(cfg_name, buf, len);
        Z_Free(buf);
        if (ret < 0) {
            Com_EPrintf("Couldn't write mod config %s: %s\n", cfg_name, Q_ErrorString(ret));
            return false;
        }
        return true;
    }

    // Base game (or isolation disabled): write full config atomically to temp + rename.
    char tmp_name[MAX_QPATH];
    if (Q_snprintf(tmp_name, sizeof(tmp_name), "%s.tmp", cfg_name) >= sizeof(tmp_name))
        return false;

    qhandle_t f = 0;
    int ret = (int)FS_OpenFile(tmp_name, &f, FS_MODE_WRITE | FS_FLAG_TEXT);
    if (!f) {
        Com_EPrintf("Couldn't open %s for writing: %s\n", tmp_name, Q_ErrorString(ret));
        return false;
    }

    FS_FPrintf(f, "// generated by " APPLICATION ", do not modify\n");
    Key_WriteBindings(f);
    Cvar_WriteVariables(f, CVAR_ARCHIVE, false);
    CL_CompMP_WriteConfig(f);

    if (FS_CloseFile(f) < 0) {
        FS_RemoveFile(tmp_name);
        Com_EPrintf("Error writing %s\n", cfg_name);
        return false;
    }

    ret = FS_RenameFile(tmp_name, cfg_name);
    if (ret < 0) {
        FS_RemoveFile(tmp_name);
        Com_EPrintf("Error renaming %s -> %s: %s\n", tmp_name, cfg_name, Q_ErrorString(ret));
        return false;
    }

    // Refresh authoritative base snapshot after a base-game config save.
    if (!FS_IsModActive())
        ModCfg_CaptureBaseSnapshot();

    return true;
}

void ModCfg_Shutdown(void)
{
    ModCfg_FreeSnapshot(&g_base_snapshot);
}
