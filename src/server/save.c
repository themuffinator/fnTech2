/*
Copyright (C) 1997-2001 Id Software, Inc.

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

#include "server.h"
#include "save_classic.h"
#include "server/save_kmq2.h"
#include "client/client.h"
#include "heretic2_proxy/heretic2_proxy.h"
#include "format/heretic2.h"
#include "common/game_profile.h"
#include "common/mapdb.h"
#ifdef _WIN32
#include <direct.h>
#define sv_rmdir(p) _rmdir(p)
#else
#include <unistd.h>
#define sv_rmdir(p) rmdir(p)
#endif

#define SAVE_MAGIC1     MakeLittleLong('S','S','V','2')
#define SAVE_MAGIC2     MakeLittleLong('S','A','V','2')
#define SAVE_VERSION    1

#define SAVE_CURRENT    ".current"
#define SAVE_RESTART    ".restart"
#define SAVE_AUTO       "save0"

// only load saves from home dir
#define SAVE_LOOKUP_FLAGS   (FS_TYPE_REAL | FS_PATH_GAME | FS_DIR_HOME)

typedef enum {
    SAVE_MANUAL,        // manual save
    SAVE_LEVEL_START,   // autosave at level start
    SAVE_AUTOSAVE       // remaster "autosave"
} savetype_t;

typedef enum {
    LOAD_NONE,          // not a savegame load
    LOAD_NORMAL,        // regular savegame, or remaster "autosave"
    LOAD_LEVEL_START,   // autosave at level start
} loadtype_t;

static cvar_t   *sv_noreload;
static cvar_t   *sv_quicksave_slots;
static cvar_t   *sv_autosave_slots;
static cvar_t   *sv_save_compress;

static bool have_enhanced_savegames(void);
static bool use_classic_retail_savegames(void);

static bool use_savz_compression(void)
{
#if !USE_ZLIB
    return false;
#else
    if (use_classic_retail_savegames())
        return false;
    if (sv_save_compress && sv_save_compress->integer == 0)
        return false;
    if (sv_save_compress && sv_save_compress->integer > 0)
        return true;
    return Com_GameIsKMQ2Standard();
#endif
}

static bool is_classic_retail_profile(void)
{
    const fntech2_game_profile_t *profile = Com_ActiveGameProfile();
    return profile && (profile->id == FNTECH2_PROFILE_Q2 ||
                       profile->id == FNTECH2_PROFILE_Q2_DEMO ||
                       profile->id == FNTECH2_PROFILE_Q2_TEST ||
                       profile->id == FNTECH2_PROFILE_AQTION ||
                       profile->id == FNTECH2_PROFILE_DDAY ||
                       profile->id == FNTECH2_PROFILE_PAINTBALL2 ||
                       profile->id == FNTECH2_PROFILE_HERETIC2);
}

static bool use_classic_retail_savegames(void)
{
    if (!g_classic_save)
        return false;
    if ((g_features->integer & GMF_ENHANCED_SAVEGAMES) || svs.gamedetecthack == 4)
        return false;
    return is_classic_retail_profile();
}

static int write_classic_server_file(savetype_t autosave)
{
    if (Com_GameIsHeretic2()) {
        h2_server_save_t *save = Z_TagMallocz(sizeof(*save), TAG_SERVER);
        if (autosave == SAVE_LEVEL_START) {
            Q_snprintf(save->comment, sizeof(save->comment), "ENTERING %s", sv.configstrings[CS_NAME]);
        } else {
            time_t aclock = time(NULL);
            struct tm *newtime = localtime(&aclock);
            if (newtime) {
                Q_snprintf(save->comment, sizeof(save->comment), "%2i:%i%i %2i/%2i  %s",
                           newtime->tm_hour, newtime->tm_min / 10, newtime->tm_min % 10,
                           newtime->tm_mon + 1, newtime->tm_mday, sv.configstrings[CS_NAME]);
            } else {
                Q_strlcpy(save->comment, sv.configstrings[CS_NAME], sizeof(save->comment));
            }
        }
        Q_strlcpy(save->mapcmd, sv.mapcmd, sizeof(save->mapcmd));

        for (cvar_t *var = cvar_vars; var && save->num_cvars < CLASSIC_SAVE_MAX_CVARS; var = var->next) {
            if (!(var->flags & CVAR_LATCH) || (var->flags & CVAR_PRIVATE))
                continue;
            if (strlen(var->name) >= CLASSIC_SAVE_CVAR_NAME_SIZE ||
                strlen(var->string) >= CLASSIC_SAVE_CVAR_VAL_SIZE)
                continue;
            Q_strlcpy(save->cvars[save->num_cvars].name, var->name, CLASSIC_SAVE_CVAR_NAME_SIZE);
            Q_strlcpy(save->cvars[save->num_cvars].value, var->string, CLASSIC_SAVE_CVAR_VAL_SIZE);
            save->num_cvars++;
        }

        size_t max_bytes = H2_SAVE_HEADER_SIZE + save->num_cvars * CLASSIC_SAVE_CVAR_PAIR_SIZE;
        byte *raw = Z_TagMalloc(max_bytes, TAG_SERVER);
        size_t written = SV_Heretic2Save_WriteServer(save, raw, max_bytes);
        Z_Free(save);
        if (!written) {
            Z_Free(raw);
            return -1;
        }
        int ret = FS_WriteFileAtomic("save/" SAVE_CURRENT "/server.ssv", raw, written);
        Z_Free(raw);
        if (ret < 0)
            return -1;

        char game_path[MAX_OSPATH];
        if (Q_snprintf(game_path, sizeof(game_path), "%s/save/" SAVE_CURRENT "/game.ssv", fs_gamedir) >= sizeof(game_path))
            return -1;
        if (FS_CreatePath(game_path))
            return -1;
        g_classic_save->WriteGameFile(game_path, autosave == SAVE_LEVEL_START);
        FS_InvalidateGameDirIndex();
        return 0;
    }

    classic_server_save_t *save = Z_TagMallocz(sizeof(*save), TAG_SERVER);
    if (autosave == SAVE_LEVEL_START) {
        Q_snprintf(save->comment, sizeof(save->comment), "ENTERING %s", sv.configstrings[CS_NAME]);
    } else {
        time_t aclock = time(NULL);
        struct tm *newtime = localtime(&aclock);
        if (newtime) {
            Q_snprintf(save->comment, sizeof(save->comment), "%2i:%i%i %2i/%2i  %s",
                       newtime->tm_hour, newtime->tm_min / 10, newtime->tm_min % 10,
                       newtime->tm_mon + 1, newtime->tm_mday, sv.configstrings[CS_NAME]);
        } else {
            Q_strlcpy(save->comment, sv.configstrings[CS_NAME], sizeof(save->comment));
        }
    }
    Q_strlcpy(save->mapcmd, sv.mapcmd, sizeof(save->mapcmd));

    for (cvar_t *var = cvar_vars; var && save->num_cvars < CLASSIC_SAVE_MAX_CVARS; var = var->next) {
        if (!(var->flags & CVAR_LATCH) || (var->flags & CVAR_PRIVATE))
            continue;
        if (strlen(var->name) >= CLASSIC_SAVE_CVAR_NAME_SIZE ||
            strlen(var->string) >= CLASSIC_SAVE_CVAR_VAL_SIZE)
            continue;
        Q_strlcpy(save->cvars[save->num_cvars].name, var->name, CLASSIC_SAVE_CVAR_NAME_SIZE);
        Q_strlcpy(save->cvars[save->num_cvars].value, var->string, CLASSIC_SAVE_CVAR_VAL_SIZE);
        save->num_cvars++;
    }

    size_t max_bytes = CLASSIC_SAVE_HEADER_SIZE + save->num_cvars * CLASSIC_SAVE_CVAR_PAIR_SIZE;
    byte *raw = Z_TagMalloc(max_bytes, TAG_SERVER);
    size_t written = SV_ClassicSave_WriteServer(save, raw, max_bytes);
    Z_Free(save);
    if (!written) {
        Z_Free(raw);
        return -1;
    }

    int ret = FS_WriteFileAtomic("save/" SAVE_CURRENT "/server.ssv", raw, written);
    Z_Free(raw);
    if (ret < 0)
        return -1;

    char game_path[MAX_OSPATH];
    if (Q_snprintf(game_path, sizeof(game_path), "%s/save/" SAVE_CURRENT "/game.ssv", fs_gamedir) >= sizeof(game_path))
        return -1;
    if (FS_CreatePath(game_path))
        return -1;
    g_classic_save->WriteGameFile(game_path, autosave == SAVE_LEVEL_START);
    FS_InvalidateGameDirIndex();
    return 0;
}

static int write_classic_level_file(void)
{
    char name[MAX_OSPATH];
    byte portalbits[MAX_MAP_PORTAL_BYTES];
    int portal_bytes = CM_WritePortalBits(&sv.cm, portalbits);

    if (Com_GameIsHeretic2()) {
        char (*raw_cs)[CLASSIC_SAVE_CS_STRIDE] =
            Z_TagMallocz(H2_SAVE_MAX_CONFIGSTRINGS * CLASSIC_SAVE_CS_STRIDE, TAG_SERVER);
        for (int i = 0; i < H2_SAVE_MAX_CONFIGSTRINGS; i++) {
            if (i >= H2_CS_STATUSBAR && i < H2_CS_STATUSBAR + H2_CS_STATUSBAR_COUNT)
                continue;
            Q_strlcpy(raw_cs[i], Heretic2_GetRawConfigstring(i), sizeof(raw_cs[i]));
        }
        /* Preserve full multi-slot Heretic II statusbar string without 63-byte truncation. */
        Q_strlcpy(raw_cs[H2_CS_STATUSBAR],
                  Heretic2_GetRawConfigstring(H2_CS_STATUSBAR),
                  H2_CS_STATUSBAR_COUNT * CLASSIC_SAVE_CS_STRIDE);

        byte *sv2_buf = Z_TagMalloc(H2_SAVE_SV2_SIZE, TAG_SERVER);
        bool ok = SV_Heretic2Save_WriteLevelHeader((const char *)raw_cs,
                                                   H2_SAVE_MAX_CONFIGSTRINGS,
                                                   sizeof(raw_cs[0]),
                                                   portalbits, (size_t)portal_bytes,
                                                   sv2_buf, H2_SAVE_SV2_SIZE);
        Z_Free(raw_cs);
        if (!ok) {
            Z_Free(sv2_buf);
            return -1;
        }
        if (Q_snprintf(name, MAX_QPATH, "save/" SAVE_CURRENT "/%s.sv2", sv.name) >= MAX_QPATH) {
            Z_Free(sv2_buf);
            return -1;
        }
        int ret = FS_WriteFileAtomic(name, sv2_buf, H2_SAVE_SV2_SIZE);
        Z_Free(sv2_buf);
        if (ret < 0)
            return -1;

        char sav_path[MAX_OSPATH];
        if (Q_snprintf(sav_path, sizeof(sav_path), "%s/save/" SAVE_CURRENT "/%s.sav", fs_gamedir, sv.name) >= sizeof(sav_path))
            return -1;
        if (FS_CreatePath(sav_path))
            return -1;
        g_classic_save->WriteLevelFile(sav_path);
        FS_InvalidateGameDirIndex();
        return 0;
    }

    byte *sv2_buf = Z_TagMalloc(CLASSIC_SAVE_SV2_SIZE, TAG_SERVER);
    bool ok = SV_ClassicSave_WriteLevelHeader((const char *)sv.configstrings,
                                              (size_t)svs.csr.end,
                                              sizeof(sv.configstrings[0]),
                                              portalbits, (size_t)portal_bytes,
                                              sv2_buf, CLASSIC_SAVE_SV2_SIZE);
    if (!ok) {
        Z_Free(sv2_buf);
        return -1;
    }

    if (Q_snprintf(name, MAX_QPATH, "save/" SAVE_CURRENT "/%s.sv2", sv.name) >= MAX_QPATH) {
        Z_Free(sv2_buf);
        return -1;
    }
    int ret = FS_WriteFileAtomic(name, sv2_buf, CLASSIC_SAVE_SV2_SIZE);
    Z_Free(sv2_buf);
    if (ret < 0)
        return -1;

    char sav_path[MAX_OSPATH];
    if (Q_snprintf(sav_path, sizeof(sav_path), "%s/save/" SAVE_CURRENT "/%s.sav", fs_gamedir, sv.name) >= sizeof(sav_path))
        return -1;
    if (FS_CreatePath(sav_path))
        return -1;
    g_classic_save->WriteLevelFile(sav_path);
    FS_InvalidateGameDirIndex();
    return 0;
}

typedef struct {
    bool        pushed_cwd;
    void       *buf;
    cm_t       *cm;
} save_json_abort_t;

static void save_json_abort(void *arg)
{
    save_json_abort_t *st = (save_json_abort_t *)arg;
    if (st->pushed_cwd)
        SV_Q2RE_PopBasedirCwd(true);
    if (st->buf)
        Z_Free(st->buf);
    if (st->cm)
        CM_FreeMap(st->cm);
}

static int write_server_file(savetype_t autosave)
{
    if (use_classic_retail_savegames())
        return write_classic_server_file(autosave);
    cvar_t      *var;
    int         ret;

    // write magic
    MSG_WriteLong(SAVE_MAGIC1);
    MSG_WriteLong(SAVE_VERSION);

    // write the comment field
    MSG_WriteLong64(time(NULL));
    MSG_WriteByte(autosave);
    MSG_WriteString(sv.configstrings[CS_NAME]);

    // write the mapcmd
    MSG_WriteString(sv.mapcmd);

    // write all CVAR_LATCH cvars - these will be things like coop, skill, deathmatch, etc
    // also write all CVAR_SERVERINFO vars - they mainly serve to provide some troubleshooting info
    for (var = cvar_vars; var; var = var->next) {
        if (!(var->flags & (CVAR_LATCH | CVAR_SERVERINFO)))
            continue;
        if (var->flags & CVAR_PRIVATE)
            continue;
        MSG_WriteString(var->name);
        MSG_WriteString(var->string);
    }
    MSG_WriteString(NULL);

    // check for overflow
    if (msg_write.overflowed) {
        SZ_Clear(&msg_write);
        return -1;
    }

    // write server state atomically
    ret = FS_WriteFileAtomic("save/" SAVE_CURRENT "/server.ssv",
                             msg_write.data, msg_write.cursize);

    SZ_Clear(&msg_write);

    if (ret < 0)
        return -1;

    // write game state atomically
    size_t json_size = 0;
    save_json_abort_t abort_st = { .pushed_cwd = SV_Q2RE_PushBasedirCwd() };
    Com_AbortFunc(save_json_abort, &abort_st);
    char *game_json = ge->WriteGameJson(autosave == SAVE_LEVEL_START, &json_size);
    Com_AbortFunc(NULL, NULL);
    SV_Q2RE_PopBasedirCwd(abort_st.pushed_cwd);
    if (!game_json)
        return -1;

    ret = FS_WriteFileAtomic("save/" SAVE_CURRENT "/game.ssv",
                             game_json, json_size);
    Z_Free(game_json);
    if (ret < 0)
        return -1;

    return 0;
}

static int write_level_file(bool transition)
{
    if (use_classic_retail_savegames())
        return write_classic_level_file();
    char        name[MAX_OSPATH];
    int         i, ret;
    char        *s;
    size_t      len;
    byte        portalbits[MAX_MAP_PORTAL_BYTES];
    qhandle_t   f;

    if (use_savz_compression()) {
        /* Build enhanced .sv2 stream in memory and pack <map>.sv2 + <map>.sav
         * into a bounds-checked zlib ZIP archive (<map>.savz). */
        size_t sv2_cap = 65536;
        size_t sv2_len = 0;
        byte *sv2_buf = Z_TagMalloc(sv2_cap, TAG_SERVER);

        MSG_WriteLong(SAVE_MAGIC2);
        MSG_WriteLong(SAVE_VERSION);

        for (i = 0; i < svs.csr.end; i++) {
            s = sv.configstrings[i];
            if (!s[0])
                continue;

            len = Q_strnlen(s, CS_MAX_STRING_LENGTH);
            MSG_WriteShort(i);
            MSG_WriteData(s, len);
            MSG_WriteByte(0);

            if (msg_write.cursize > msg_write.maxsize / 2) {
                if (sv2_len + msg_write.cursize > sv2_cap) {
                    size_t next_cap = sv2_cap * 2;
                    while (next_cap < sv2_len + msg_write.cursize)
                        next_cap *= 2;
                    byte *grown = Z_TagMalloc(next_cap, TAG_SERVER);
                    memcpy(grown, sv2_buf, sv2_len);
                    Z_Free(sv2_buf);
                    sv2_buf = grown;
                    sv2_cap = next_cap;
                }
                memcpy(sv2_buf + sv2_len, msg_write.data, msg_write.cursize);
                sv2_len += msg_write.cursize;
                SZ_Clear(&msg_write);
            }
        }
        MSG_WriteShort(i);

        len = CM_WritePortalBits(&sv.cm, portalbits);
        MSG_WriteByte(len);
        MSG_WriteData(portalbits, len);

        if (sv2_len + msg_write.cursize > sv2_cap) {
            size_t next_cap = sv2_cap * 2;
            while (next_cap < sv2_len + msg_write.cursize)
                next_cap *= 2;
            byte *grown = Z_TagMalloc(next_cap, TAG_SERVER);
            memcpy(grown, sv2_buf, sv2_len);
            Z_Free(sv2_buf);
            sv2_buf = grown;
            sv2_cap = next_cap;
        }
        memcpy(sv2_buf + sv2_len, msg_write.data, msg_write.cursize);
        sv2_len += msg_write.cursize;
        SZ_Clear(&msg_write);

        size_t json_size = 0;
        save_json_abort_t abort_st = {
            .pushed_cwd = SV_Q2RE_PushBasedirCwd(),
            .buf = sv2_buf,
        };
        Com_AbortFunc(save_json_abort, &abort_st);
        char *level_json = ge->WriteLevelJson(transition, &json_size);
        Com_AbortFunc(NULL, NULL);
        SV_Q2RE_PopBasedirCwd(abort_st.pushed_cwd);
        if (!level_json) {
            Z_Free(sv2_buf);
            return -1;
        }

        if (Q_snprintf(name, MAX_QPATH, "save/" SAVE_CURRENT "/%s.savz", sv.name) >= MAX_QPATH) {
            Z_Free(level_json);
            Z_Free(sv2_buf);
            return -1;
        }

        ret = Kmq2Save_WriteSavzVfs(name, sv.name, sv2_buf, sv2_len,
                                    (const byte *)level_json, json_size);
        Z_Free(level_json);
        Z_Free(sv2_buf);
        if (ret < 0)
            return -1;

        /* Remove any stale uncompressed level files in .current */
        char stale[MAX_OSPATH];
        if (Q_snprintf(stale, sizeof(stale), "%s/save/" SAVE_CURRENT "/%s.sv2", fs_gamedir, sv.name) < sizeof(stale))
            remove(stale);
        if (Q_snprintf(stale, sizeof(stale), "%s/save/" SAVE_CURRENT "/%s.sav", fs_gamedir, sv.name) < sizeof(stale))
            remove(stale);
        FS_InvalidateGameDirIndex();
        return 0;
    }

    if (Q_snprintf(name, MAX_QPATH, "save/" SAVE_CURRENT "/%s.sv2", sv.name) >= MAX_QPATH)
        return -1;

    FS_OpenFile(name, &f, FS_MODE_WRITE);
    if (!f)
        return -1;

    // write magic
    MSG_WriteLong(SAVE_MAGIC2);
    MSG_WriteLong(SAVE_VERSION);

    // write configstrings
    for (i = 0; i < svs.csr.end; i++) {
        s = sv.configstrings[i];
        if (!s[0])
            continue;

        len = Q_strnlen(s, CS_MAX_STRING_LENGTH);
        MSG_WriteShort(i);
        MSG_WriteData(s, len);
        MSG_WriteByte(0);

        if (msg_write.cursize > msg_write.maxsize / 2) {
            FS_Write(msg_write.data, msg_write.cursize, f);
            SZ_Clear(&msg_write);
        }
    }
    MSG_WriteShort(i);

    len = CM_WritePortalBits(&sv.cm, portalbits);
    MSG_WriteByte(len);
    MSG_WriteData(portalbits, len);

    FS_Write(msg_write.data, msg_write.cursize, f);
    SZ_Clear(&msg_write);

    ret = FS_CloseFile(f);
    if (ret < 0)
        return -1;

    // write game level
    size_t json_size = 0;
    save_json_abort_t abort_st = { .pushed_cwd = SV_Q2RE_PushBasedirCwd() };
    Com_AbortFunc(save_json_abort, &abort_st);
    char *level_json = ge->WriteLevelJson(transition, &json_size);
    Com_AbortFunc(NULL, NULL);
    SV_Q2RE_PopBasedirCwd(abort_st.pushed_cwd);
    if (!level_json)
        return -1;

    if (Q_snprintf(name, MAX_QPATH, "save/" SAVE_CURRENT "/%s.sav", sv.name) >= MAX_QPATH)
        ret = -1;
    else
        ret = FS_WriteFileAtomic(name, level_json, json_size);
    Z_Free(level_json);

    if (ret < 0)
        return -1;
    return 0;
}

static int copy_file(const char *src, const char *dst, const char *name)
{
    char    srcpath[MAX_OSPATH];
    char    dstpath[MAX_OSPATH];
    char    tmppath[MAX_OSPATH];
    byte    buf[8192];
    FILE    *ifp, *ofp;
    size_t  len, res;
    int     ret = -1;

    if (Q_snprintf(srcpath, MAX_OSPATH, "%s/save/%s/%s", fs_gamedir, src, name) >= MAX_OSPATH)
        goto fail0;

    ifp = fopen(srcpath, "rb");
    if (!ifp)
        goto fail0;

    if (Q_snprintf(dstpath, MAX_OSPATH, "%s/save/%s/%s", fs_gamedir, dst, name) >= MAX_OSPATH)
        goto fail1;

    if (Q_snprintf(tmppath, MAX_OSPATH, "%s.tmp", dstpath) >= MAX_OSPATH)
        goto fail1;

    if (FS_CreatePath(tmppath))
        goto fail1;

    ofp = fopen(tmppath, "wb");
    if (!ofp)
        goto fail1;

    do {
        len = fread(buf, 1, sizeof(buf), ifp);
        res = fwrite(buf, 1, len, ofp);
    } while (len == sizeof(buf) && res == len);

    if (ferror(ifp))
        goto fail2;

    if (ferror(ofp))
        goto fail2;

    if (fflush(ofp))
        goto fail2;

    ret = 0;
fail2:
    ret |= fclose(ofp);
    if (ret == 0) {
        remove(dstpath);
        if (rename(tmppath, dstpath) != 0) {
            remove(tmppath);
            ret = -1;
        }
    } else {
        remove(tmppath);
    }
fail1:
    ret |= fclose(ifp);
fail0:
    return ret;
}

static int remove_file(const char *dir, const char *name)
{
    char path[MAX_OSPATH];

    if (Q_snprintf(path, MAX_OSPATH, "%s/save/%s/%s", fs_gamedir, dir, name) >= MAX_OSPATH)
        return -1;

    return remove(path);
}

static void **list_save_dir(const char *dir, int *count)
{
    return FS_ListFiles(va("save/%s", dir), ".ssv;.sav;.sv2;.savz",
        SAVE_LOOKUP_FLAGS | FS_SEARCH_RECURSIVE, count);
}

static int wipe_save_dir(const char *dir)
{
    void **list;
    int i, count = 0, ret = 0;
    char dirpath[MAX_OSPATH];
    bool modified = false;

    if ((list = list_save_dir(dir, &count)) != NULL) {
        for (i = 0; i < count; i++)
            ret |= remove_file(dir, list[i]);
        FS_FreeList(list);
        if (count > 0)
            modified = true;
    }

    if (Q_snprintf(dirpath, sizeof(dirpath), "%s/save/%s", fs_gamedir, dir) < sizeof(dirpath)) {
        if (sv_rmdir(dirpath) == 0)
            modified = true;
    }

    if (modified)
        FS_InvalidateGameDirIndex();
    return ret;
}

static int copy_save_dir(const char *src, const char *dst)
{
    void **list;
    int i, count, ret = 0;

    if ((list = list_save_dir(src, &count)) == NULL)
        return -1;

    for (i = 0; i < count; i++)
        ret |= copy_file(src, dst, list[i]);

    FS_FreeList(list);
    FS_InvalidateGameDirIndex();
    return ret;
}

static bool save_slot_exists(const char *dir)
{
    return FS_FileExistsEx(va("save/%s/server.ssv", dir), SAVE_LOOKUP_FLAGS) &&
           FS_FileExistsEx(va("save/%s/game.ssv", dir), SAVE_LOOKUP_FLAGS);
}

// Atomically stage into a sibling directory, verify required files, then swap
// over destination (rolling back if the final rename fails so an existing save
// is never lost or half-written).
static int commit_save_dir_atomic(const char *src, const char *dst)
{
    char stage[MAX_QPATH];
    char backup[MAX_QPATH];
    char stage_os[MAX_OSPATH];
    char backup_os[MAX_OSPATH];
    char dst_os[MAX_OSPATH];

    if (Q_snprintf(stage, sizeof(stage), ".stage_%s", dst) >= sizeof(stage) ||
        Q_snprintf(backup, sizeof(backup), ".bak_%s", dst) >= sizeof(backup) ||
        Q_snprintf(stage_os, sizeof(stage_os), "%s/save/%s", fs_gamedir, stage) >= sizeof(stage_os) ||
        Q_snprintf(backup_os, sizeof(backup_os), "%s/save/%s", fs_gamedir, backup) >= sizeof(backup_os) ||
        Q_snprintf(dst_os, sizeof(dst_os), "%s/save/%s", fs_gamedir, dst) >= sizeof(dst_os)) {
        return -1;
    }

    wipe_save_dir(stage);
    wipe_save_dir(backup);

    if (copy_save_dir(src, stage) != 0) {
        wipe_save_dir(stage);
        return -1;
    }

    if (!save_slot_exists(stage)) {
        wipe_save_dir(stage);
        return -1;
    }

    bool had_existing = false;
    if (rename(dst_os, backup_os) == 0) {
        had_existing = true;
    }

    if (rename(stage_os, dst_os) != 0) {
        if (had_existing)
            rename(backup_os, dst_os);
        wipe_save_dir(stage);
        return -1;
    }

    if (had_existing)
        wipe_save_dir(backup);

    FS_InvalidateGameDirIndex();
    return 0;
}

void SV_FormatRotatingSlotName(const char *prefix, int index, char *out, size_t out_size)
{
    if (!out || out_size == 0)
        return;
    if (!prefix || !prefix[0]) {
        out[0] = '\0';
        return;
    }
    if (index <= 0)
        Q_strlcpy(out, prefix, out_size);
    else
        Q_snprintf(out, out_size, "%s%d", prefix, index);
}

int SV_GetQuicksaveSlots(void)
{
    if (!sv_quicksave_slots)
        return 3;
    return Cvar_ClampInteger(sv_quicksave_slots, 1, 10);
}

int SV_GetAutosaveSlots(void)
{
    if (!sv_autosave_slots)
        return 3;
    return Cvar_ClampInteger(sv_autosave_slots, 1, 10);
}

static void rotate_save_ring(const char *prefix, int max_slots)
{
    if (!prefix || !prefix[0] || max_slots <= 1)
        return;

    char oldest[MAX_QPATH];
    SV_FormatRotatingSlotName(prefix, max_slots - 1, oldest, sizeof(oldest));
    wipe_save_dir(oldest);

    for (int i = max_slots - 2; i >= 0; i--) {
        char from_slot[MAX_QPATH], to_slot[MAX_QPATH];
        char from_os[MAX_OSPATH], to_os[MAX_OSPATH];
        SV_FormatRotatingSlotName(prefix, i, from_slot, sizeof(from_slot));
        SV_FormatRotatingSlotName(prefix, i + 1, to_slot, sizeof(to_slot));
        if (!save_slot_exists(from_slot))
            continue;
        if (Q_snprintf(from_os, sizeof(from_os), "%s/save/%s", fs_gamedir, from_slot) >= sizeof(from_os) ||
            Q_snprintf(to_os, sizeof(to_os), "%s/save/%s", fs_gamedir, to_slot) >= sizeof(to_os))
            continue;
        wipe_save_dir(to_slot);
        if (rename(from_os, to_os) != 0) {
            if (commit_save_dir_atomic(from_slot, to_slot) == 0)
                wipe_save_dir(from_slot);
        } else {
            FS_InvalidateGameDirIndex();
        }
    }
}

bool SV_DeleteSaveSlot(const char *dir)
{
    if (!dir || !dir[0] || !COM_IsPath(dir))
        return false;
    if (!strcmp(dir, SAVE_CURRENT) || !strcmp(dir, SAVE_RESTART) || dir[0] == '.')
        return false;
    if (!save_slot_exists(dir))
        return false;

    int ret = wipe_save_dir(dir);
    CL_InvalidateSaveScan();
    return ret == 0;
}

static int read_binary_file(const char *name)
{
    qhandle_t f;
    int64_t len;

    len = FS_OpenFile(name, &f, SAVE_LOOKUP_FLAGS | FS_MODE_READ);
    if (!f)
        return -1;

    if (len > MAX_MSGLEN)
        goto fail;

    if (FS_Read(msg_read_buffer, len, f) != len)
        goto fail;

    SZ_InitRead(&msg_read, msg_read_buffer, len);

    FS_CloseFile(f);
    return 0;

fail:
    FS_CloseFile(f);
    return -1;
}

static bool is_cinematic_or_pic_name(const char *s)
{
    if (!s || !*s)
        return false;
    const char *ext = COM_FileExtension(s);
    return !Q_stricmp(ext, ".cin") || !Q_stricmp(ext, ".roq") ||
           !Q_stricmp(ext, ".smk") || !Q_stricmp(ext, ".ogv") ||
           !Q_stricmp(ext, ".pcx") || !Q_stricmp(ext, ".m8") ||
           !Q_stricmp(ext, ".m32") || !Q_stricmp(ext, ".tga") ||
           !Q_stricmp(ext, ".png") || !Q_stricmp(ext, ".jpg");
}

// Pure, side-effect-free extraction of the target BSP name from a mapcmd string
// (e.g. "*ntro.cin+base1", "eou1_.cin+*bunk1$start", "!base2.bsp").
static void SV_ExtractSaveMapName(const char *mapcmd, char *out, size_t out_size)
{
    if (!out || !out_size)
        return;

    out[0] = 0;
    if (!mapcmd || !*mapcmd)
        return;

    const char *s = strrchr(mapcmd, '+');
    s = s ? (s + 1) : mapcmd;

    while (*s == '!' || *s == '*')
        s++;

    size_t len = 0;
    while (s[len] && s[len] != '$' && len + 1 < out_size)
        len++;

    Q_strnlcpy(out, s, len, out_size);

    char *ext = COM_FileExtension(out);
    if (!Q_stricmp(ext, ".bsp"))
        *ext = 0;
}

// Try to fetch a friendly name from mapdb.json without mutating server cvars
// or touching disk. Falls back to saved CS_NAME comment or extracted BSP name.
static void SV_GetFriendlyMapDBTitle(char *name, size_t name_len, const char *comment)
{
    const mapdb_t *mapdb = MapDB_Get();
    char server_bsp[MAX_QPATH];

    SV_ExtractSaveMapName(name, server_bsp, sizeof(server_bsp));

    const char *clean_cmd = name;
    while (*clean_cmd == '!')
        clean_cmd++;

    const mapdb_map_t *mapdb_map = NULL;
    const mapdb_map_t *mapdb_unit = NULL;

    for (size_t i = 0; i < mapdb->num_maps; i++) {
        const mapdb_map_t *m = &mapdb->maps[i];
        if (!m->sp && server_bsp[0] && !Q_stricmp(m->bsp, server_bsp)) {
            mapdb_map = m;
            break;
        }
    }

    for (size_t i = 0; i < mapdb->num_maps; i++) {
        const mapdb_map_t *m = &mapdb->maps[i];
        if (m->sp && !Q_stricmp(m->bsp, clean_cmd)) {
            mapdb_unit = m;
            break;
        }
    }

    if (!mapdb_unit && server_bsp[0] && strchr(clean_cmd, '+')) {
        char unit_bsp[MAX_QPATH];
        for (size_t i = 0; i < mapdb->num_maps; i++) {
            const mapdb_map_t *m = &mapdb->maps[i];
            if (!m->sp)
                continue;
            SV_ExtractSaveMapName(m->bsp, unit_bsp, sizeof(unit_bsp));
            if (unit_bsp[0] && !Q_stricmp(unit_bsp, server_bsp)) {
                mapdb_unit = m;
                break;
            }
        }
    }

    const char *title = NULL;
    const char *short_name = NULL;

    if (mapdb_unit && mapdb_unit->title[0]) {
        title = mapdb_unit->title;
        if (mapdb_map && mapdb_map->short_name[0])
            short_name = mapdb_map->short_name;
        else if (mapdb_unit->short_name[0])
            short_name = mapdb_unit->short_name;
    } else if (mapdb_map && mapdb_map->title[0]) {
        title = mapdb_map->title;
        if (mapdb_map->short_name[0])
            short_name = mapdb_map->short_name;
    }

    if (title) {
        if (short_name)
            Q_snprintf(name, name_len, "[%s] %s", short_name, title);
        else
            Q_strlcpy(name, title, name_len);
        return;
    }

    if (comment && comment[0] && !is_cinematic_or_pic_name(comment)) {
        Q_strlcpy(name, comment, name_len);
    } else if (server_bsp[0]) {
        Q_strlcpy(name, server_bsp, name_len);
    }
}

char *SV_GetSaveInfo(const char *dir)
{
    char        name[MAX_QPATH], comment[MAX_QPATH], date[MAX_QPATH];
    size_t      len;
    int64_t     timestamp;
    int         autosave, year;
    time_t      t;
    struct tm   *tm;

    if (Q_snprintf(name, MAX_QPATH, "save/%s/server.ssv", dir) >= MAX_QPATH)
        return NULL;

    if (read_binary_file(name))
        return NULL;

    if (msg_read.cursize < 4 || RL32(msg_read.data) != SAVE_MAGIC1) {
        if (!is_classic_retail_profile())
            return NULL;
        if (Com_GameIsHeretic2()) {
            h2_server_save_t *hsave = Z_TagMalloc(sizeof(*hsave), TAG_GENERAL);
            bool ok = SV_Heretic2Save_ParseServer(msg_read.data, msg_read.cursize, hsave);
            if (!ok) {
                Z_Free(hsave);
                return NULL;
            }
            char *res = NULL;
            if (hsave->comment[0]) {
                res = Z_CopyString(hsave->comment);
            } else {
                Q_strlcpy(name, hsave->mapcmd, sizeof(name));
                SV_GetFriendlyMapDBTitle(name, sizeof(name), hsave->comment);
                res = Z_CopyString(name);
            }
            Z_Free(hsave);
            return res;
        }
        classic_server_save_t *csave = Z_TagMalloc(sizeof(*csave), TAG_GENERAL);
        bool ok = SV_ClassicSave_ParseServer(msg_read.data, msg_read.cursize, csave);
        if (!ok) {
            Z_Free(csave);
            return NULL;
        }
        char *res = NULL;
        if (csave->comment[0]) {
            res = Z_CopyString(csave->comment);
        } else {
            Q_strlcpy(name, csave->mapcmd, sizeof(name));
            SV_GetFriendlyMapDBTitle(name, sizeof(name), csave->comment);
            res = Z_CopyString(name);
        }
        Z_Free(csave);
        return res;
    }

    if (MSG_ReadLong() != SAVE_MAGIC1)
        return NULL;

    if (MSG_ReadLong() != SAVE_VERSION)
        return NULL;

    // read the comment field
    timestamp = MSG_ReadLong64();
    autosave = MSG_ReadByte();
    MSG_ReadString(comment, sizeof(comment));
    MSG_ReadString(name, sizeof(name));

    SV_GetFriendlyMapDBTitle(name, sizeof(name), comment);

    if (autosave == SAVE_LEVEL_START)
        return Z_CopyString(va("ENTERING %s", name));

    if (autosave == SAVE_AUTOSAVE)
        return Z_CopyString(va("AUTOSAVE %s", name));

    // get current year
    t = time(NULL);
    tm = localtime(&t);
    year = tm ? tm->tm_year : -1;

    // format savegame date
    t = timestamp;
    len = 0;
    if ((tm = localtime(&t)) != NULL) {
        if (tm->tm_year == year)
            len = strftime(date, sizeof(date), "%b %d %H:%M", tm);
        else
            len = strftime(date, sizeof(date), "%b %d  %Y", tm);
    }
    if (!len)
        strcpy(date, "???");

    return Z_CopyString(va("%s %s", date, name));
}

static void abort_func(void *arg)
{
    CM_FreeMap(arg);
}

static int read_server_file(void)
{
    char        name[MAX_OSPATH], string[MAX_STRING_CHARS];
    mapcmd_t    cmd;
    void        *buf;

    // errors like missing file, bad version, etc are
    // non-fatal and just return to the command handler
    if (read_binary_file("save/" SAVE_CURRENT "/server.ssv"))
        return -1;

    if (msg_read.cursize < 4 || RL32(msg_read.data) != SAVE_MAGIC1) {
        if (!is_classic_retail_profile())
            return -1;

        if (Com_GameIsHeretic2()) {
            h2_server_save_t *hsave = Z_TagMalloc(sizeof(*hsave), TAG_GENERAL);
            if (!SV_Heretic2Save_ParseServer(msg_read.data, msg_read.cursize, hsave)) {
                Z_Free(hsave);
                return -1;
            }

            memset(&cmd, 0, sizeof(cmd));
            cmd.loadgame = hsave->is_autosave ? LOAD_LEVEL_START : LOAD_NORMAL;
            Q_strlcpy(cmd.buffer, hsave->mapcmd, sizeof(cmd.buffer));

            if (!SV_ParseMapCmd(&cmd)) {
                Z_Free(hsave);
                return -1;
            }

            Com_AbortFunc(abort_func, &cmd.cm);
            SV_Shutdown("Server restarted\n", ERR_RECONNECT);

            for (size_t i = 0; i < hsave->num_cvars; i++) {
                cvar_t *cvar = Cvar_FindVar(hsave->cvars[i].name);
                if (!cvar || (cvar->flags & CVAR_LATCH))
                    Cvar_UserSet(hsave->cvars[i].name, hsave->cvars[i].value);
            }
            Z_Free(hsave);

            SV_InitGame(MVD_SPAWN_DISABLED);

            if (!g_classic_save)
                Com_Error(ERR_DROP, "Active game module does not support Heretic II savegames");

            char game_path[MAX_OSPATH];
            if (Q_snprintf(game_path, sizeof(game_path), "%s/save/" SAVE_CURRENT "/game.ssv", fs_gamedir) >= sizeof(game_path))
                Com_Error(ERR_DROP, "Savegame path too long");
            g_classic_save->ReadGameFile(game_path);

            Com_AbortFunc(NULL, NULL);
            SV_SpawnServer(&cmd);
            return 0;
        }

        classic_server_save_t *csave = Z_TagMalloc(sizeof(*csave), TAG_GENERAL);
        if (!SV_ClassicSave_ParseServer(msg_read.data, msg_read.cursize, csave)) {
            Z_Free(csave);
            return -1;
        }

        memset(&cmd, 0, sizeof(cmd));
        cmd.loadgame = csave->is_autosave ? LOAD_LEVEL_START : LOAD_NORMAL;
        Q_strlcpy(cmd.buffer, csave->mapcmd, sizeof(cmd.buffer));

        if (!SV_ParseMapCmd(&cmd)) {
            Z_Free(csave);
            return -1;
        }

        Com_AbortFunc(abort_func, &cmd.cm);
        SV_Shutdown("Server restarted\n", ERR_RECONNECT);

        for (size_t i = 0; i < csave->num_cvars; i++) {
            cvar_t *cvar = Cvar_FindVar(csave->cvars[i].name);
            if (!cvar || (cvar->flags & CVAR_LATCH))
                Cvar_UserSet(csave->cvars[i].name, csave->cvars[i].value);
        }
        Z_Free(csave);

        SV_InitGame(MVD_SPAWN_DISABLED);

        if (!g_classic_save)
            Com_Error(ERR_DROP, "Active game module does not support classic retail savegames");

        char game_path[MAX_OSPATH];
        if (Q_snprintf(game_path, sizeof(game_path), "%s/save/" SAVE_CURRENT "/game.ssv", fs_gamedir) >= sizeof(game_path))
            Com_Error(ERR_DROP, "Savegame path too long");
        g_classic_save->ReadGameFile(game_path);

        Com_AbortFunc(NULL, NULL);
        SV_SpawnServer(&cmd);
        return 0;
    }

    if (MSG_ReadLong() != SAVE_MAGIC1)
        return -1;

    if (MSG_ReadLong() != SAVE_VERSION)
        return -1;

    memset(&cmd, 0, sizeof(cmd));

    // read the comment field
    MSG_ReadLong64();
    if (MSG_ReadByte() == SAVE_LEVEL_START)
        cmd.loadgame = LOAD_LEVEL_START;
    else
        cmd.loadgame = LOAD_NORMAL;
    MSG_ReadString(NULL, 0);

    // read the mapcmd
    if (MSG_ReadString(cmd.buffer, sizeof(cmd.buffer)) >= sizeof(cmd.buffer))
        return -1;

    // now try to load the map
    if (!SV_ParseMapCmd(&cmd))
        return -1;

    // save pending CM to be freed later if ERR_DROP is thrown
    Com_AbortFunc(abort_func, &cmd.cm);

    // any error will drop from this point
    SV_Shutdown("Server restarted\n", ERR_RECONNECT);

    // the rest can't underflow
    msg_read.allowunderflow = false;

    // read all CVAR_LATCH cvars
    // these will be things like coop, skill, deathmatch, etc
    while (1) {
        if (MSG_ReadString(name, MAX_QPATH) >= MAX_QPATH)
            Com_Error(ERR_DROP, "Savegame cvar name too long");
        if (!name[0])
            break;

        if (MSG_ReadString(string, sizeof(string)) >= sizeof(string))
            Com_Error(ERR_DROP, "Savegame cvar value too long");

        /* we store cvars with either CVAR_LATCH or CVAR_SERVERINFO,
         * but only restore those with CVAR_LATCH */
        cvar_t *cvar = Cvar_FindVar(name);
        if (!cvar || cvar->flags & CVAR_LATCH)
            Cvar_UserSet(name, string);
    }

    // start a new game fresh with new cvars
    SV_InitGame(MVD_SPAWN_DISABLED);

    // error out immediately if game doesn't support safe savegames
    if (!have_enhanced_savegames())
        Com_Error(ERR_DROP, "Game does not support enhanced savegames");

    // read game state
    FS_LoadFileEx("save/" SAVE_CURRENT "/game.ssv", (void **)&buf, SAVE_LOOKUP_FLAGS, TAG_SERVER);
    if (!buf)
        Com_Error(ERR_DROP, "Couldn't read game.ssv");
    {
        save_json_abort_t abort_st = {
            .pushed_cwd = SV_Q2RE_PushBasedirCwd(),
            .buf = buf,
            .cm = &cmd.cm,
        };
        Com_AbortFunc(save_json_abort, &abort_st);
        ge->ReadGameJson(buf);
        Com_AbortFunc(abort_func, &cmd.cm);
        SV_Q2RE_PopBasedirCwd(abort_st.pushed_cwd);
    }
    Z_Free(buf);

    // clear pending CM
    Com_AbortFunc(NULL, NULL);

    // go to the map
    SV_SpawnServer(&cmd);
    return 0;
}

static int read_level_file(void)
{
    char    name[MAX_OSPATH];
    char    savz_path[MAX_QPATH];
    size_t  len, maxlen;
    int     index;
    void    *data = NULL;
    bool    from_savz = false;

    if (Q_snprintf(name, MAX_QPATH, "save/" SAVE_CURRENT "/%s.sv2", sv.name) >= MAX_QPATH)
        return -1;

    len = FS_LoadFileEx(name, &data, SAVE_LOOKUP_FLAGS, TAG_SERVER);
    if (!data) {
        char sv2_entry[MAX_QPATH];
        if (Q_snprintf(savz_path, sizeof(savz_path), "save/" SAVE_CURRENT "/%s.savz", sv.name) < sizeof(savz_path) &&
            Q_snprintf(sv2_entry, sizeof(sv2_entry), "%s.sv2", sv.name) < sizeof(sv2_entry)) {
            byte *zdata = NULL;
            size_t zlen = 0;
            if (Kmq2Save_ReadSavzEntryVfs(savz_path, sv2_entry, SAVE_LOOKUP_FLAGS, &zdata, &zlen)) {
                data = zdata;
                len = zlen;
                from_savz = true;
            }
        }
    }
    if (!data)
        return -1;

    SZ_InitRead(&msg_read, data, len);

    if (len < 4 || RL32((const byte *)data) != SAVE_MAGIC2) {
        if (!is_classic_retail_profile() || !g_classic_save) {
            FS_FreeFile(data);
            return -1;
        }

        byte portalbits[CLASSIC_SAVE_PORTAL_BYTES];
        if (Com_GameIsHeretic2()) {
            char (*raw_cs)[CLASSIC_SAVE_CS_STRIDE] =
                Z_TagMallocz(H2_SAVE_MAX_CONFIGSTRINGS * CLASSIC_SAVE_CS_STRIDE, TAG_SERVER);
            if (!SV_Heretic2Save_ParseLevelHeader((const byte *)data, len,
                                                  (char *)raw_cs, H2_SAVE_MAX_CONFIGSTRINGS,
                                                  sizeof(raw_cs[0]),
                                                  portalbits, sizeof(portalbits))) {
                Z_Free(raw_cs);
                FS_FreeFile(data);
                return -1;
            }
            Heretic2_ClearRawConfigstrings();
            /* Copy full contiguous multi-slot statusbar directly from raw .sv2 bytes. */
            char sb_buf[H2_CS_STATUSBAR_COUNT * CLASSIC_SAVE_CS_STRIDE];
            size_t sb_off = (size_t)H2_CS_STATUSBAR * CLASSIC_SAVE_CS_STRIDE;
            size_t sb_max = sizeof(sb_buf);
            size_t sb_len = Q_strnlen((const char *)data + sb_off, sb_max - 1);
            memcpy(sb_buf, (const char *)data + sb_off, sb_len);
            sb_buf[sb_len] = '\0';
            if (sb_buf[0]) {
                Heretic2_SetRawConfigstring(H2_CS_STATUSBAR, sb_buf);
                size_t dst_max = (size_t)(svs.csr.end - CS_STATUSBAR) * CS_MAX_STRING_LENGTH;
                size_t copy_len = min(sb_len, min(dst_max - 1, Com_ConfigstringSize(&svs.csr, CS_STATUSBAR) - 1));
                memcpy(sv.configstrings[CS_STATUSBAR], sb_buf, copy_len);
                sv.configstrings[CS_STATUSBAR][copy_len] = '\0';
            }
            for (int i = 0; i < H2_SAVE_MAX_CONFIGSTRINGS; i++) {
                if (i >= H2_CS_STATUSBAR && i < H2_CS_STATUSBAR + H2_CS_STATUSBAR_COUNT)
                    continue;
                if (!raw_cs[i][0])
                    continue;
                const char *val = raw_cs[i];
                char expanded[MAX_QPATH * 2];
                if (i >= H2_CS_MODELS && i < H2_CS_MODELS + H2_MAX_MODELS) {
                    H2_ExpandModelPath(val, expanded, sizeof(expanded));
                    val = expanded;
                } else if (i >= H2_CS_SOUNDS && i < H2_CS_SOUNDS + H2_MAX_SOUNDS) {
                    H2_ExpandSoundPath(val, expanded, sizeof(expanded));
                    val = expanded;
                }
                Heretic2_SetRawConfigstring(i, val);
                int eng_idx = Heretic2_RemapConfigstringToEngine(i, &svs.csr);
                if (eng_idx >= 0 && eng_idx < svs.csr.end) {
                    Q_strlcpy(sv.configstrings[eng_idx], val, sizeof(sv.configstrings[eng_idx]));
                }
            }
            Z_Free(raw_cs);
        } else if (!SV_ClassicSave_ParseLevelHeader((const byte *)data, len,
                                                    (char *)sv.configstrings, (size_t)svs.csr.end,
                                                    sizeof(sv.configstrings[0]),
                                                    portalbits, sizeof(portalbits))) {
            FS_FreeFile(data);
            return -1;
        }

        SV_InvalidateConfigstringIndex();
        SV_ClearWorld();
        CM_SetPortalStates(&sv.cm, portalbits, sizeof(portalbits));
        FS_FreeFile(data);

        char sav_path[MAX_OSPATH];
        if (Q_snprintf(sav_path, sizeof(sav_path), "%s/save/" SAVE_CURRENT "/%s.sav", fs_gamedir, sv.name) >= sizeof(sav_path))
            Com_Error(ERR_DROP, "Savegame path too long");
        g_classic_save->ReadLevelFile(sav_path);
        return 0;
    }

    if (MSG_ReadLong() != SAVE_MAGIC2) {
        FS_FreeFile(data);
        return -1;
    }

    if (MSG_ReadLong() != SAVE_VERSION) {
        FS_FreeFile(data);
        return -1;
    }

    // any error will drop from this point
    Com_AbortFunc(Z_Free, data);

    // the rest can't underflow
    msg_read.allowunderflow = false;

    // clear stale configstrings before restoring saved slots
    for (int i = 0; i < svs.csr.end; i++)
        sv.configstrings[i][0] = '\0';

    // read all configstrings
    while (1) {
        index = MSG_ReadWord();
        if (index == svs.csr.end)
            break;

        if (index < 0 || index >= svs.csr.end)
            Com_Error(ERR_DROP, "Bad savegame configstring index");

        maxlen = Com_ConfigstringSize(&svs.csr, index);
        if (MSG_ReadString(sv.configstrings[index], maxlen) >= maxlen)
            Com_Error(ERR_DROP, "Savegame configstring too long");
    }

    SV_InvalidateConfigstringIndex();
    SV_ClearWorld();

    len = MSG_ReadByte();
    CM_SetPortalStates(&sv.cm, MSG_ReadData(len), len);

    Com_AbortFunc(NULL, NULL);
    FS_FreeFile(data);

    // read game level
    if (from_savz) {
        char sav_entry[MAX_QPATH];
        if (Q_snprintf(sav_entry, sizeof(sav_entry), "%s.sav", sv.name) >= sizeof(sav_entry))
            Com_Error(ERR_DROP, "Savegame path too long");
        byte *sav_data = NULL;
        size_t sav_len = 0;
        if (!Kmq2Save_ReadSavzEntryVfs(savz_path, sav_entry, SAVE_LOOKUP_FLAGS, &sav_data, &sav_len))
            Com_Error(ERR_DROP, "Couldn't read %s from %s", sav_entry, savz_path);
        {
            save_json_abort_t abort_st = {
                .pushed_cwd = SV_Q2RE_PushBasedirCwd(),
                .buf = sav_data,
            };
            Com_AbortFunc(save_json_abort, &abort_st);
            ge->ReadLevelJson((const char *)sav_data);
            Com_AbortFunc(NULL, NULL);
            SV_Q2RE_PopBasedirCwd(abort_st.pushed_cwd);
        }
        Z_Free(sav_data);
        return 0;
    }

    if (Q_snprintf(name, MAX_OSPATH, "save/" SAVE_CURRENT "/%s.sav", sv.name) >= MAX_OSPATH)
        Com_Error(ERR_DROP, "Savegame path too long");

    FS_LoadFileEx(name, (void **)&data, SAVE_LOOKUP_FLAGS, TAG_SERVER);
    if (!data)
        Com_Error(ERR_DROP, "Couldn't read %s", name);
    {
        save_json_abort_t abort_st = {
            .pushed_cwd = SV_Q2RE_PushBasedirCwd(),
            .buf = data,
        };
        Com_AbortFunc(save_json_abort, &abort_st);
        ge->ReadLevelJson(data);
        Com_AbortFunc(NULL, NULL);
        SV_Q2RE_PopBasedirCwd(abort_st.pushed_cwd);
    }
    Z_Free(data);
    return 0;
}

static bool no_save_games(void)
{
    if (!have_enhanced_savegames())
        return true;

    if (Cvar_VariableInteger("deathmatch"))
        return true;

    return false;
}

bool SV_AutoSaveBegin(const mapcmd_t *cmd)
{
    byte        bitmap[MAX_CLIENTS / CHAR_BIT];
    edict_t     *ent;
    int         i;

    // check for clearing the current savegame
    if (cmd->endofunit) {
        wipe_save_dir(SAVE_CURRENT);
        wipe_save_dir(SAVE_RESTART);
        return false;
    }

    if (sv.state != ss_game)
        return false;

    if (no_save_games())
        return false;

    memset(bitmap, 0, sizeof(bitmap));

    // clear all the client inuse flags before saving so that
    // when the level is re-entered, the clients will spawn
    // at spawn points instead of occupying body shells
    for (i = 0; i < svs.maxclients; i++) {
        ent = EDICT_NUM(i + 1);
        if (ent->inuse) {
            Q_SetBit(bitmap, i);
            ent->inuse = false;
        }
    }

    // save the map just exited
    if (write_level_file(true))
        Com_EPrintf("Couldn't write level file.\n");

    // we must restore these for clients to transfer over correctly
    for (i = 0; i < svs.maxclients; i++) {
        ent = EDICT_NUM(i + 1);
        ent->inuse = Q_IsBitSet(bitmap, i);
    }

    return true;
}

void SV_AutoSaveEnd(void)
{
    // save server state
    if (write_server_file(SAVE_LEVEL_START)) {
        Com_EPrintf("Couldn't write server file.\n");
        return;
    }

    // rotate autosave ring ("auto" -> "auto1" -> ...) and keep retail "save0"
    rotate_save_ring("auto", SV_GetAutosaveSlots());
    if (commit_save_dir_atomic(SAVE_CURRENT, "auto")) {
        Com_WPrintf("Couldn't write 'auto' directory.\n");
    }

    // copy off the level to retail level-entry slot save0 atomically
    if (commit_save_dir_atomic(SAVE_CURRENT, SAVE_AUTO)) {
        Com_EPrintf("Couldn't write '%s' directory.\n", SAVE_AUTO);
        return;
    }

    // refresh the level-start restart snapshot for restart_level
    if (commit_save_dir_atomic(SAVE_CURRENT, SAVE_RESTART)) {
        Com_WPrintf("Couldn't write '%s' directory.\n", SAVE_RESTART);
    }

    CL_InvalidateSaveScan();
}

void SV_CheckForSavegame(const mapcmd_t *cmd)
{
    int frames;

    if (no_save_games())
        return;
    if (sv_noreload->integer)
        return;

    if (read_level_file()) {
        // only warn when loading a regular savegame. autosave without level
        // file is ok and simply starts the map from the beginning.
        if (cmd->loadgame == LOAD_NORMAL)
            Com_EPrintf("Couldn't read level file.\n");
        return;
    }

    if (cmd->loadgame == LOAD_NORMAL) {
        // called from SV_Loadgame_f
        frames = 2;
    } else {
        // coming back to a level after being in a different
        // level, so run it for ten seconds
        frames = 10 * SV_FRAMERATE;
    }

    {
        bool pushed_cwd = SV_Q2RE_PushBasedirCwd();
        for (int i = 0; i < frames; i++, sv.framenum++)
            ge->RunFrame(false);
        SV_Q2RE_PopBasedirCwd(pushed_cwd);
    }
}

static bool have_enhanced_savegames(void)
{
    return (g_features->integer & GMF_ENHANCED_SAVEGAMES)
        || (svs.gamedetecthack == 4) || use_classic_retail_savegames()
        || sys_allow_unsafe_savegames->integer;
}

void SV_CheckForEnhancedSavegames(void)
{
    if (Cvar_VariableInteger("deathmatch"))
        return;

    if (g_features->integer & GMF_ENHANCED_SAVEGAMES)
        Com_Printf("Game supports Q2PRO enhanced savegames.\n");
    else if (svs.gamedetecthack == 4)
        Com_Printf("Game supports YQ2 enhanced savegames.\n");
    else if (use_classic_retail_savegames())
        Com_Printf("Game supports classic retail %s savegames.\n",
                   Com_GameIsHeretic2() ? "Heretic II" : "Quake II");
    else if (sys_allow_unsafe_savegames->integer)
        Com_WPrintf("Use of unsafe savegames forced from command line.\n");
    else
        Com_WPrintf("Game does not support enhanced savegames. Savegames will not work.\n");
}

static void SV_Savegame_c(genctx_t *ctx, int argnum)
{
    if (argnum == 1) {
        FS_File_g("save", NULL, SAVE_LOOKUP_FLAGS | FS_SEARCH_DIRSONLY, ctx);
    }
}

static void SV_Loadgame_f(void)
{
    char *dir;

    if (Cmd_Argc() != 2) {
        Com_Printf("Usage: %s <directory>\n", Cmd_Argv(0));
        return;
    }

    dir = Cmd_Argv(1);
    if (!COM_IsPath(dir) || dir[0] == '.') {
        Com_Printf("Bad savedir.\n");
        return;
    }

    // make sure the server files exist
    if (!FS_FileExistsEx(va("save/%s/server.ssv", dir), SAVE_LOOKUP_FLAGS) ||
        !FS_FileExistsEx(va("save/%s/game.ssv", dir), SAVE_LOOKUP_FLAGS)) {
        Com_Printf("No such savegame: %s\n", dir);
        return;
    }

    // clear whatever savegames are there
    if (wipe_save_dir(SAVE_CURRENT)) {
        Com_Printf("Couldn't wipe '%s' directory.\n", SAVE_CURRENT);
        return;
    }

    // copy it off
    if (copy_save_dir(dir, SAVE_CURRENT)) {
        Com_Printf("Couldn't read '%s' directory.\n", dir);
        return;
    }

    // read server state
    CL_NotifySaveLoadStarting();
    if (read_server_file()) {
        Com_Printf("Couldn't read server file.\n");
        return;
    }
}

static bool sv_save_to_slot(const char *dir, savetype_t type, bool rotate_quick, bool rotate_auto)
{
    if (sv.state != ss_game) {
        Com_Printf("You must be in a game to save.\n");
        return false;
    }

    // don't bother saving if we can't read them back!
    if (!have_enhanced_savegames()) {
        Com_Printf("Game does not support enhanced savegames.\n");
        return false;
    }

    if (Cvar_VariableInteger("deathmatch")) {
        Com_Printf("Can't savegame in a deathmatch.\n");
        return false;
    }

    {
        bool pushed_cwd = SV_Q2RE_PushBasedirCwd();
        bool can_save = ge->CanSave();
        SV_Q2RE_PopBasedirCwd(pushed_cwd);
        if (!can_save)
            return false;
    }

    // Preserve the pre-save level-start state for restart_level once per level
    if (!save_slot_exists(SAVE_RESTART) && save_slot_exists(SAVE_CURRENT)) {
        commit_save_dir_atomic(SAVE_CURRENT, SAVE_RESTART);
    }

    // archive current level, including all client edicts
    if (write_level_file(false)) {
        Com_Printf("Couldn't write level file.\n");
        return false;
    }

    // save server state
    if (write_server_file(type)) {
        Com_Printf("Couldn't write server file.\n");
        return false;
    }

    if (rotate_quick)
        rotate_save_ring("quick", SV_GetQuicksaveSlots());
    else if (rotate_auto)
        rotate_save_ring("auto", SV_GetAutosaveSlots());

    if (commit_save_dir_atomic(SAVE_CURRENT, dir)) {
        Com_Printf("Couldn't write '%s' directory.\n", dir);
        return false;
    }

    CL_InvalidateSaveScan();
    Com_Printf("Game saved (%s).\n", dir);
    return true;
}

static void SV_Savegame_f(void)
{
    if (!strcmp(Cmd_Argv(0), "autosave")) {
        sv_save_to_slot("auto", SAVE_AUTOSAVE, false, true);
        return;
    }

    if (Cmd_Argc() != 2) {
        Com_Printf("Usage: %s <directory>\n", Cmd_Argv(0));
        return;
    }

    const char *dir = Cmd_Argv(1);
    if (!COM_IsPath(dir) || dir[0] == '.') {
        Com_Printf("Bad savedir.\n");
        return;
    }

    // Retail default.cfg binds F6 to "save quick": rotate the quicksave ring
    // automatically when saving to "quick" so bad F6 saves never softlock a run.
    bool is_quick = !Q_stricmp(dir, "quick");
    sv_save_to_slot(dir, SAVE_MANUAL, is_quick, false);
}

static void SV_Quicksave_f(void)
{
    sv_save_to_slot("quick", SAVE_MANUAL, true, false);
}

static bool load_save_slot(const char *dir)
{
    if (!save_slot_exists(dir)) {
        return false;
    }

    if (wipe_save_dir(SAVE_CURRENT)) {
        Com_Printf("Couldn't wipe '%s' directory.\n", SAVE_CURRENT);
        return true;
    }

    if (copy_save_dir(dir, SAVE_CURRENT)) {
        Com_Printf("Couldn't read '%s' directory.\n", dir);
        return true;
    }

    CL_NotifySaveLoadStarting();
    if (read_server_file()) {
        Com_Printf("Couldn't read server file.\n");
    }

    return true;
}

static void SV_Quickload_f(void)
{
    int idx = 0;
    if (Cmd_Argc() >= 2)
        idx = Q_clip(atoi(Cmd_Argv(1)), 0, 9);

    char slot[MAX_QPATH];
    SV_FormatRotatingSlotName("quick", idx, slot, sizeof(slot));
    if (!load_save_slot(slot))
        Com_Printf("No quicksave found (%s).\n", slot);
}

static void SV_DeleteSave_f(void)
{
    if (Cmd_Argc() != 2) {
        Com_Printf("Usage: %s <directory>\n", Cmd_Argv(0));
        return;
    }
    const char *dir = Cmd_Argv(1);
    if (SV_DeleteSaveSlot(dir))
        Com_Printf("Deleted savegame '%s'.\n", dir);
    else
        Com_Printf("Couldn't delete savegame '%s'.\n", dir);
}

static void SV_RestartLevel_f(void)
{
    if (sv.state != ss_game) {
        Com_Printf("You must be in a game to restart the level.\n");
        return;
    }

    if (have_enhanced_savegames() && !Cvar_VariableInteger("deathmatch")) {
        if (load_save_slot(SAVE_RESTART))
            return;
        if (load_save_slot(SAVE_AUTO))
            return;
    }

    if (sv.name[0]) {
        Cbuf_AddText(&cmd_buffer, va("gamemap \"%s\"\n", sv.name));
    }
}

static const cmdreg_t c_savegames[] = {
    { "autosave", SV_Savegame_f },
    { "quicksave", SV_Quicksave_f },
    { "quickload", SV_Quickload_f },
    { "deletesave", SV_DeleteSave_f, SV_Savegame_c },
    { "save", SV_Savegame_f, SV_Savegame_c },
    { "load", SV_Loadgame_f, SV_Savegame_c },
    { "restart_level", SV_RestartLevel_f },
    { NULL }
};

void SV_RegisterSavegames(void)
{
    sv_noreload = Cvar_Get("sv_noreload", "0", 0);
    sv_quicksave_slots = Cvar_Get("sv_quicksave_slots", "3", CVAR_ARCHIVE);
    sv_autosave_slots = Cvar_Get("sv_autosave_slots", "3", CVAR_ARCHIVE);
    sv_save_compress = Cvar_Get("sv_save_compress", "-1", CVAR_ARCHIVE);

    Cmd_Register(c_savegames);
}
