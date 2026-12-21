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
// cmodel.c -- model loading

#include "shared/shared.h"
#include "common/bsp.h"
#include "common/cmd.h"
#include "common/cmodel.h"
#include "common/common.h"
#include "common/crc.h"
#include "common/cvar.h"
#include "common/files.h"
#ifndef FNTECH2_STORAGE_TEST_ONLY
#include "common/sidecar_pkg.h"
#endif
#include "common/game_profile.h"
#include "common/math.h"
#include "common/q2_expansions.h"
#include "common/sizebuf.h"
#include "common/zone.h"
#include "system/hunk.h"

mtexinfo_t nulltexinfo;

const mleaf_t       nullleaf = { .cluster = -1 };

static unsigned     floodvalid;
static unsigned     checkcount;

static cvar_t       *map_noareas;
static cvar_t       *map_override_path;
static cvar_t       *sv_map_fixes;
static cvar_t       *sv_entfile;

static char          last_loaded_mapname[MAX_QPATH];
static uint16_t      last_loaded_ent_crc;
static bool          last_loaded_ent_valid;

static void    FloodAreaConnections(const cm_t *cm);

//=======================================================================

enum {
    OVERRIDE_NAME   = BIT(0),
    OVERRIDE_CSUM   = BIT(1),
    OVERRIDE_ENTS   = BIT(2),
    OVERRIDE_ALL    = MASK(3)
};

#define CM_MAX_ENTSTRING_BYTES (4u * 1024u * 1024u)

uint16_t CM_EntityStringCRC(const char *entitystring, size_t numentitychars)
{
    if (!entitystring || numentitychars == 0)
        return 0;
    size_t count = numentitychars;
    if (count > 0 && entitystring[count - 1] == '\0')
        count--;
    if (count == 0)
        return 0;
    return CRC_Block((const byte *)entitystring, count);
}

bool CM_FormatMapFixEntPath(const char *mapname, uint16_t crc,
                            char *out, size_t out_size)
{
    if (!mapname || !mapname[0] || !out || out_size == 0)
        return false;
    if (strstr(mapname, "..") || strchr(mapname, '\\') || strchr(mapname, ':') ||
        mapname[0] == '/' || strchr(mapname, '@')) {
        return false;
    }

    const char *base = mapname;
    if (!Q_strncasecmp(base, "maps/", 5))
        base += 5;
    if (!base[0])
        return false;

    char stem[MAX_QPATH];
    size_t len = strlen(base);
    if (len > 4 && !Q_strcasecmp(base + len - 4, ".bsp"))
        len -= 4;
    if (len == 0 || len >= sizeof(stem))
        return false;
    memcpy(stem, base, len);
    stem[len] = '\0';

    int n = Q_snprintf(out, out_size, "maps/%s@%04x.ent", stem, (unsigned)crc);
    return n > 0 && (size_t)n < out_size;
}

static void cm_set_err(char *errbuf, size_t errbuf_size, const char *msg)
{
    if (errbuf && errbuf_size > 0)
        Q_strlcpy(errbuf, msg ? msg : "", errbuf_size);
}

bool CM_ValidateEntityString(const char *entitystring, size_t len,
                             unsigned nummodels,
                             char *errbuf, size_t errbuf_size)
{
    cm_set_err(errbuf, errbuf_size, "");
    if (!entitystring || len < 2 || len > CM_MAX_ENTSTRING_BYTES) {
        cm_set_err(errbuf, errbuf_size, "entity string empty or out of bounds");
        return false;
    }

    const char *p = entitystring;
    const char *end = entitystring + len;
    int entities = 0;

    while (p < end) {
        // Skip whitespace and // line comments
        while (p < end) {
            if ((unsigned char)*p <= ' ') {
                p++;
            } else if (*p == '/' && p + 1 < end && p[1] == '/') {
                p += 2;
                while (p < end && *p != '\n')
                    p++;
            } else {
                break;
            }
        }
        if (p >= end || *p == '\0')
            break;

        if (*p != '{') {
            cm_set_err(errbuf, errbuf_size, "expected '{' at start of entity block");
            return false;
        }
        p++;
        entities++;

        for (;;) {
            while (p < end) {
                if ((unsigned char)*p <= ' ') {
                    p++;
                } else if (*p == '/' && p + 1 < end && p[1] == '/') {
                    p += 2;
                    while (p < end && *p != '\n')
                        p++;
                } else {
                    break;
                }
            }
            if (p >= end || *p == '\0') {
                cm_set_err(errbuf, errbuf_size, "unterminated entity block (missing '}')");
                return false;
            }
            if (*p == '}') {
                p++;
                break;
            }

            // Parse key quoted string
            if (*p != '"') {
                cm_set_err(errbuf, errbuf_size, "expected quoted key inside entity block");
                return false;
            }
            p++;
            const char *kstart = p;
            while (p < end && *p != '"' && *p != '\0')
                p++;
            if (p >= end || *p != '"') {
                cm_set_err(errbuf, errbuf_size, "unterminated key string");
                return false;
            }
            size_t klen = (size_t)(p - kstart);
            p++;

            while (p < end && (unsigned char)*p <= ' ')
                p++;

            // Parse value quoted string
            if (p >= end || *p != '"') {
                cm_set_err(errbuf, errbuf_size, "expected quoted value for entity key");
                return false;
            }
            p++;
            const char *vstart = p;
            while (p < end && *p != '"' && *p != '\0')
                p++;
            if (p >= end || *p != '"') {
                cm_set_err(errbuf, errbuf_size, "unterminated value string");
                return false;
            }
            size_t vlen = (size_t)(p - vstart);
            p++;

            // Validate submodel bounds ("model" "*N")
            if (nummodels > 0 && klen == 5 && !Q_strncasecmp(kstart, "model", 5) &&
                vlen >= 2 && vstart[0] == '*') {
                char numbuf[16];
                size_t copy_len = min(vlen - 1, sizeof(numbuf) - 1);
                memcpy(numbuf, vstart + 1, copy_len);
                numbuf[copy_len] = '\0';
                char *numend = NULL;
                long idx = strtol(numbuf, &numend, 10);
                if (!numend || *numend != '\0' || idx < 1 || (unsigned long)idx >= (unsigned long)nummodels) {
                    cm_set_err(errbuf, errbuf_size, "inline submodel index out of range");
                    return false;
                }
            }
        }
    }

    if (entities == 0) {
        cm_set_err(errbuf, errbuf_size, "no entity blocks found");
        return false;
    }

    return true;
}

typedef struct {
    const char *mapname;
    uint16_t    crc16;
    const char *match_classname;
    const char *match_key;
    const char *match_val;
    const char *remove_key;
    const char *set_key;
    const char *set_val;
    const char *note;
} cm_ent_patch_rule_t;

// Clean-room declarative delta rules for verified classic retail Quake II map bugs.
// Zero retail map data is stored here: each rule only edits an already-loaded
// retail BSP entity string when both map name and exact BSP entity-string CRC match.
static const cm_ent_patch_rule_t cm_builtin_map_fixes[] = {
    // Retail Quake II 3.20 hangar1 (crc=0x09a0): trigger_once *1 carries
    // targetname "t82", which is also the target_changelevel target, making the
    // escape-pod target_secret "t86" unreachable before level exit. Removing
    // targetname "t82" restores touch activation on *1.
    {
        .mapname         = "hangar1",
        .crc16           = 0x09a0u,
        .match_classname = "trigger_once",
        .match_key       = "model",
        .match_val       = "*1",
        .remove_key      = "targetname",
        .set_key         = NULL,
        .set_val         = NULL,
        .note            = "fix unreachable hangar1 *1 secret trigger",
    },
};

static bool block_has_kv(const char *block, size_t block_len, const char *key, const char *val)
{
    if (!key || !key[0])
        return true;

    const char *p = block;
    const char *end = block + block_len;
    while (p < end) {
        while (p < end && *p != '"')
            p++;
        if (p >= end)
            break;
        p++;
        const char *ks = p;
        while (p < end && *p != '"')
            p++;
        if (p >= end)
            break;
        size_t kl = (size_t)(p - ks);
        p++;
        while (p < end && *p != '"')
            p++;
        if (p >= end)
            break;
        p++;
        const char *vs = p;
        while (p < end && *p != '"')
            p++;
        if (p >= end)
            break;
        size_t vl = (size_t)(p - vs);
        p++;

        if (kl == strlen(key) && !Q_strncasecmp(ks, key, kl)) {
            if (!val)
                return true;
            if (vl == strlen(val) && !Q_strncasecmp(vs, val, vl))
                return true;
        }
    }
    return false;
}

static void ensure_ent_cap(char **out, size_t *out_cap, size_t required)
{
    if (required <= *out_cap)
        return;
    size_t next_cap = *out_cap ? *out_cap : 256u;
    while (next_cap < required) {
        if (next_cap > SIZE_MAX / 2u) {
            next_cap = required;
            break;
        }
        next_cap *= 2u;
    }
    *out = Z_Realloc(*out, next_cap);
    *out_cap = next_cap;
}

static const char *find_unquoted_char(const char *p, const char *end, char target)
{
    bool in_quote = false;
    while (p < end) {
        char c = *p;
        if (!in_quote && c == '/' && p + 1 < end && p[1] == '/') {
            p += 2;
            while (p < end && *p != '\n')
                p++;
            continue;
        }
        if (c == '"') {
            in_quote = !in_quote;
        } else if (!in_quote && c == target) {
            return p;
        }
        p++;
    }
    return NULL;
}

static char *apply_single_ent_rule(const char *src, const cm_ent_patch_rule_t *rule, bool *did_apply)
{
    *did_apply = false;
    size_t src_len = strlen(src);
    size_t out_cap = src_len + 256u;
    char *out = Z_TagMalloc(out_cap, TAG_CMODEL);
    size_t out_len = 0;

    const char *p = src;
    const char *end = src + src_len;

    while (p < end) {
        const char *brace = find_unquoted_char(p, end, '{');
        if (!brace) {
            size_t tail = (size_t)(end - p);
            ensure_ent_cap(&out, &out_cap, out_len + tail + 1u);
            memcpy(out + out_len, p, tail);
            out_len += tail;
            break;
        }
        const char *close = find_unquoted_char(brace + 1, end, '}');
        if (!close) {
            size_t tail = (size_t)(end - p);
            ensure_ent_cap(&out, &out_cap, out_len + tail + 1u);
            memcpy(out + out_len, p, tail);
            out_len += tail;
            break;
        }

        // Copy text before '{'
        size_t prefix = (size_t)(brace - p);
        ensure_ent_cap(&out, &out_cap, out_len + prefix + 1u);
        memcpy(out + out_len, p, prefix);
        out_len += prefix;

        const char *body = brace + 1;
        size_t body_len = (size_t)(close - body);
        bool matched = block_has_kv(body, body_len, "classname", rule->match_classname) &&
                       block_has_kv(body, body_len, rule->match_key, rule->match_val);

        if (!matched) {
            size_t blen = (size_t)(close - brace) + 1;
            ensure_ent_cap(&out, &out_cap, out_len + blen + 1u);
            memcpy(out + out_len, brace, blen);
            out_len += blen;
        } else {
            ensure_ent_cap(&out, &out_cap, out_len + 3u);
            out[out_len++] = '{';
            out[out_len++] = '\n';
            const char *q = body;
            const char *bend = close;
            bool replaced_set = false;
            while (q < bend) {
                while (q < bend && *q != '"')
                    q++;
                if (q >= bend)
                    break;
                q++;
                const char *ks = q;
                while (q < bend && *q != '"')
                    q++;
                if (q >= bend)
                    break;
                size_t kl = (size_t)(q - ks);
                q++;
                while (q < bend && *q != '"')
                    q++;
                if (q >= bend)
                    break;
                q++;
                const char *vs = q;
                while (q < bend && *q != '"')
                    q++;
                if (q >= bend)
                    break;
                size_t vl = (size_t)(q - vs);
                q++;

                if (rule->remove_key && kl == strlen(rule->remove_key) &&
                    !Q_strncasecmp(ks, rule->remove_key, kl)) {
                    *did_apply = true;
                    continue;
                }
                if (rule->set_key && kl == strlen(rule->set_key) &&
                    !Q_strncasecmp(ks, rule->set_key, kl)) {
                    size_t needed = kl + strlen(rule->set_val ? rule->set_val : "") + 8u;
                    ensure_ent_cap(&out, &out_cap, out_len + needed + 1u);
                    out_len += Q_scnprintf(out + out_len, out_cap - out_len,
                                           "\"%.*s\" \"%s\"\n", (int)kl, ks,
                                           rule->set_val ? rule->set_val : "");
                    replaced_set = true;
                    *did_apply = true;
                    continue;
                }

                size_t needed = kl + vl + 8u;
                ensure_ent_cap(&out, &out_cap, out_len + needed + 1u);
                out_len += Q_scnprintf(out + out_len, out_cap - out_len,
                                       "\"%.*s\" \"%.*s\"\n",
                                       (int)kl, ks, (int)vl, vs);
            }
            if (rule->set_key && !replaced_set) {
                size_t needed = strlen(rule->set_key) + strlen(rule->set_val ? rule->set_val : "") + 8u;
                ensure_ent_cap(&out, &out_cap, out_len + needed + 1u);
                out_len += Q_scnprintf(out + out_len, out_cap - out_len,
                                       "\"%s\" \"%s\"\n",
                                       rule->set_key, rule->set_val ? rule->set_val : "");
                *did_apply = true;
            }
            ensure_ent_cap(&out, &out_cap, out_len + 2u);
            out[out_len++] = '}';
        }

        p = close + 1;
    }

    ensure_ent_cap(&out, &out_cap, out_len + 1u);
    out[out_len] = '\0';
    return out;
}

char *CM_ApplyBuiltinMapFixes(const char *mapname, uint16_t crc,
                              const char *entitystring,
                              unsigned nummodels,
                              int *out_applied)
{
    if (out_applied)
        *out_applied = 0;
    if (!mapname || !mapname[0] || !entitystring || !entitystring[0])
        return NULL;

    char *working = NULL;
    int applied = 0;

    for (size_t i = 0; i < q_countof(cm_builtin_map_fixes); i++) {
        const cm_ent_patch_rule_t *rule = &cm_builtin_map_fixes[i];
        if (rule->crc16 != crc || Q_stricmp(rule->mapname, mapname) != 0)
            continue;

        bool changed = false;
        char *next = apply_single_ent_rule(working ? working : entitystring, rule, &changed);
        if (changed) {
            Z_Free(working);
            working = next;
            applied++;
        } else {
            Z_Free(next);
        }
    }

    if (!working || applied == 0) {
        Z_Free(working);
        return NULL;
    }

    char err[128];
    if (!CM_ValidateEntityString(working, strlen(working), nummodels, err, sizeof(err))) {
        Com_WPrintf("Rejected built-in map fix for %s@%04x: %s\n", mapname, (unsigned)crc, err);
        Z_Free(working);
        return NULL;
    }

    if (out_applied)
        *out_applied = applied;
    return working;
}

uint16_t CM_EntityStringCrc16(const char *entstring, size_t numentitychars)
{
    return Q2Exp_EntityStringCrc16(entstring, numentitychars);
}

bool CM_ValidateExternalEntityString(const char *data, size_t len,
                                     unsigned num_models,
                                     char *err_buf, size_t err_size)
{
    return Q2Exp_ValidateExternalEntityString(data, len, num_models, err_buf, err_size);
}

static void load_entstring_override(cm_t *cm)
{
    char buffer[MAX_QPATH], name[MAX_QPATH], err[160], *data = NULL;
    const bsp_t *bsp = cm->cache;
    // Priority 1: Explicit server-admin map_override_path or Yamagi-compatible sv_entfile
    // (supports @crc and unhashed fallback with FS_PATH_GAME mod isolation).
    // Keep sv_entfile scoped away from Q1/Hexen II, Q2RE (remaster maps), and UFO:AI so
    // unhashed maps/<map>.ent files never override remaster or non-Q2 maps.
    const bool allow_entfile = sv_entfile && sv_entfile->integer &&
                               !Com_GameUsesQ1Runtime() && !Com_GameIsQ2RE() && !Com_GameIsUfoAI();
    const char *path = (map_override_path && map_override_path->string[0])
                           ? map_override_path->string
                           : (allow_entfile ? "maps" : "");
    int ret;
    uint16_t crc = 0;

    if (!Com_ParseMapName(name, bsp->name, sizeof(name)))
        return;

    crc = CM_EntityStringCRC(bsp->entitystring, (size_t)bsp->numentitychars);
    Q_strlcpy(last_loaded_mapname, name, sizeof(last_loaded_mapname));
    last_loaded_ent_crc = crc;
    last_loaded_ent_valid = true;

    // Priority 1: Explicit server-admin map_override_path or Yamagi-compatible sv_entfile
    // (supports @crc and unhashed fallback with FS_PATH_GAME mod isolation).
    char p1_crc_missing[MAX_QPATH] = { 0 };
    if (*path) {
        if (Q_snprintf(buffer, sizeof(buffer), "%s/%s@%04x.ent", path, name, (unsigned)crc) >= sizeof(buffer)) {
            ret = Q_ERR(ENAMETOOLONG);
            goto fail;
        }
        ret = FS_LoadFileEx(buffer, (void **)&data, 0, TAG_CMODEL);
        if (ret == Q_ERR(ENOENT)) {
            Q_strlcpy(p1_crc_missing, buffer, sizeof(p1_crc_missing));
        }

        // Fall back to unhashed `<path>/<mapname>.ent'.
        // When the BSP belongs to the active mod directory (e.g. jugfull/maps/base1.bsp),
        // restrict unhashed .ent lookup to FS_PATH_GAME so an unhashed baseq2/maps/base1.ent
        // never bleeds onto a mod's replacement map.
        if (ret == Q_ERR(ENOENT)) {
            unsigned unhashed_flags = 0;
            if (fs_game && fs_game->string[0] && FS_FileExistsEx(bsp->name, FS_PATH_GAME))
                unhashed_flags = FS_PATH_GAME;
            if (Q_snprintf(buffer, sizeof(buffer), "%s/%s.ent", path, name) >= sizeof(buffer)) {
                ret = Q_ERR(ENAMETOOLONG);
                goto fail;
            }
            ret = FS_LoadFileEx(buffer, (void **)&data, unhashed_flags, TAG_CMODEL);
        }
        if (ret != Q_ERR(ENOENT)) {
            if (ret < 0)
                goto fail;
            if (ret < 2) {
                ret = Q_ERR_FILE_TOO_SMALL;
                goto fail;
            }
            if (!CM_ValidateExternalEntityString(data, (size_t)ret, (unsigned)bsp->nummodels, err, sizeof(err))) {
                FS_FreeFile(data);
                data = NULL;
                Com_WPrintf("Rejected entity override %s: %s (falling back to embedded BSP entities)\n",
                            buffer, err[0] ? err : "invalid entity syntax");
            } else {
                Com_Printf("Loaded entity string from %s\n", buffer);
                cm->entitystring = data;
                cm->override_bits |= OVERRIDE_ENTS;
                return;
            }
        }
    }

    // Priority 2: Opt-in CRC-verified classic map fix layer (sv_map_fixes 1).
    // Strictly requires exact BSP entity-string CRC match; never falls back to
    // unhashed maps/<map>.ent so modified or remaster maps are never corrupted.
    if (!sv_map_fixes || !sv_map_fixes->integer)
        return;

    if (CM_FormatMapFixEntPath(name, crc, buffer, sizeof(buffer))) {
        if (p1_crc_missing[0] && !FS_pathcmp(p1_crc_missing, buffer)) {
            ret = Q_ERR(ENOENT);
            data = NULL;
        } else {
            ret = FS_LoadFileEx(buffer, (void **)&data, 0, TAG_CMODEL);
        }
        if (ret >= 2 && data) {
            if (CM_ValidateEntityString(data, (size_t)ret, bsp->nummodels, err, sizeof(err))) {
                Com_Printf("Applied CRC-verified map fix from %s\n", buffer);
                cm->entitystring = data;
                cm->override_bits |= OVERRIDE_ENTS;
                return;
            }
            Com_WPrintf("Rejected malformed map fix %s: %s\n", buffer, err);
            FS_FreeFile(data);
            data = NULL;
        } else if (data) {
            FS_FreeFile(data);
            data = NULL;
        }
#ifndef FNTECH2_STORAGE_TEST_ONLY
        else {
            void *sc_data = NULL;
            size_t sc_len = 0;
            if (FS_SidecarPkg_LoadFile(buffer, &sc_data, &sc_len) && sc_data && sc_len >= 2) {
                if (CM_ValidateEntityString((const char *)sc_data, sc_len, bsp->nummodels, err, sizeof(err))) {
                    char *copy = Z_TagMalloc(sc_len + 1, TAG_CMODEL);
                    memcpy(copy, sc_data, sc_len);
                    copy[sc_len] = '\0';
                    FS_SidecarPkg_Free(sc_data);
                    Com_Printf("Applied CRC-verified map fix from %s:%s\n", FNTECH2_SIDECAR_PKG_NAME, buffer);
                    cm->entitystring = copy;
                    cm->override_bits |= OVERRIDE_ENTS;
                    return;
                }
                Com_WPrintf("Rejected malformed sidecar package map fix %s: %s\n", buffer, err);
            }
            FS_SidecarPkg_Free(sc_data);
        }
#endif
    }

    // Clean-room built-in declarative entity delta fixes (classic q2 / q2-demo only).
    const fntech2_game_profile_t *profile = Com_ActiveGameProfile();
    if (profile && (profile->id == FNTECH2_PROFILE_Q2 || profile->id == FNTECH2_PROFILE_Q2_DEMO)) {
        int applied = 0;
        char *patched = CM_ApplyBuiltinMapFixes(name, crc, bsp->entitystring,
                                                bsp->nummodels, &applied);
        if (patched && applied > 0) {
            Com_Printf("Applied %d built-in sv_map_fixes patch(es) to %s (crc=%04x)\n",
                       applied, name, (unsigned)crc);
            cm->entitystring = patched;
            cm->override_bits |= OVERRIDE_ENTS;
            return;
        }
    }
    return;

fail:
    FS_FreeFile(data);
    Com_EPrintf("Couldn't load entity string from %s: %s\n", buffer, Q_ErrorString(ret));
}

/*
==================
CM_LoadOverride

Load R1Q2-style binary override file.

Must be called before CM_LoadMap().
May modify server buffer if name override is in effect.
May allocate enstring, must be freed with CM_FreeMap().
==================
*/
void CM_LoadOverride(cm_t *cm, char *server, size_t server_size)
{
    sizebuf_t sz;
    char buffer[MAX_QPATH];
    byte *data = NULL;
    int ret, bits, len;
    char *buf, name_buf[MAX_QPATH];

    if (!*map_override_path->string)
        return;

    if (Q_snprintf(buffer, sizeof(buffer), "%s/%s.bsp.override", map_override_path->string, server) >= sizeof(buffer)) {
        ret = Q_ERR(ENAMETOOLONG);
        goto fail;
    }

    ret = FS_LoadFile(buffer, (void **)&data);
    if (!data) {
        if (ret == Q_ERR(ENOENT))
            return;
        goto fail;
    }

    SZ_InitRead(&sz, data, ret);

    ret = Q_ERR_INVALID_FORMAT;

    bits = SZ_ReadLong(&sz);
    if (bits & ~OVERRIDE_ALL)
        goto fail;

    if (bits & OVERRIDE_NAME) {
        if (!(buf = SZ_ReadData(&sz, MAX_QPATH)))
            goto fail;
        if (!memchr(buf, 0, MAX_QPATH))
            goto fail;
        if (!Com_ParseMapName(name_buf, buf, sizeof(name_buf)))
            goto fail;
    }

    if (bits & OVERRIDE_CSUM)
        cm->checksum = SZ_ReadLong(&sz);

    if (bits & OVERRIDE_ENTS) {
        len = SZ_ReadLong(&sz);
        if (len <= 0)
            goto fail;
        if (!(buf = SZ_ReadData(&sz, len)))
            goto fail;
        cm->entitystring = Z_TagMalloc(len + 1, TAG_CMODEL);
        memcpy(cm->entitystring, buf, len);
        cm->entitystring[len] = 0;
    }

    if (bits & OVERRIDE_NAME)
        Q_strlcpy(server, name_buf, server_size);

    Com_Printf("Loaded %s\n", buffer);
    FS_FreeFile(data);
    cm->override_bits = bits;
    return;

fail:
    Com_EPrintf("Couldn't load %s: %s\n", buffer, Q_ErrorString(ret));
    FS_FreeFile(data);
}

/*
==================
CM_FreeMap
==================
*/
void CM_FreeMap(cm_t *cm)
{
    Z_Free(cm->portalopen);
    Z_Free(cm->floodnums);

    if (cm->override_bits & OVERRIDE_ENTS)
        Z_Free(cm->entitystring);

    BSP_Free(cm->cache);

    memset(cm, 0, sizeof(*cm));
}

/*
==================
CM_LoadMap

Loads in the map and all submodels
==================
*/
int CM_LoadMap(cm_t *cm, const char *name)
{
    int ret;

    ret = BSP_Load(name, &cm->cache);
    if (!cm->cache)
        return ret;

    if (!(cm->override_bits & OVERRIDE_ENTS))
        load_entstring_override(cm);

    if (!(cm->override_bits & OVERRIDE_CSUM))
        cm->checksum = cm->cache->checksum;

    if (!(cm->override_bits & OVERRIDE_ENTS))
        cm->entitystring = cm->cache->entitystring;

    cm->floodnums = Z_TagMallocz(sizeof(cm->floodnums[0]) * cm->cache->numareas, TAG_CMODEL);
    cm->portalopen = Z_TagMallocz(sizeof(cm->portalopen[0]) * cm->cache->numportals, TAG_CMODEL);
    FloodAreaConnections(cm);

    return Q_ERR_SUCCESS;
}

const mnode_t *CM_NodeNum(const cm_t *cm, int number)
{
    if (!cm->cache) {
        return (const mnode_t *)&nullleaf;
    }
    if (number == -1) {
        return (const mnode_t *)cm->cache->leafs;   // special case for solid leaf
    }
    if (number < 0 || number >= cm->cache->numnodes) {
        Com_EPrintf("%s: bad number: %d\n", __func__, number);
        return (const mnode_t *)&nullleaf;
    }
    return cm->cache->nodes + number;
}

const mleaf_t *CM_LeafNum(const cm_t *cm, int number)
{
    if (!cm->cache) {
        return &nullleaf;
    }
    if (number < 0 || number >= cm->cache->numleafs) {
        Com_EPrintf("%s: bad number: %d\n", __func__, number);
        return &nullleaf;
    }
    return cm->cache->leafs + number;
}

//=======================================================================

static cplane_t box_planes[12];
static mnode_t  box_nodes[6];
static mnode_t  *box_headnode;
static mbrush_t box_brush;
static mbrush_t *box_leafbrush;
static mbrushside_t box_brushsides[6];
static mleaf_t  box_leaf;
static mleaf_t  box_emptyleaf;

/*
===================
CM_InitBoxHull

Set up the planes and nodes so that the six floats of a bounding box
can just be stored out and get a proper clipping hull structure.
===================
*/
static void CM_InitBoxHull(void)
{
    int         i;
    int         side;
    mnode_t     *c;
    cplane_t    *p;
    mbrushside_t    *s;

    box_headnode = &box_nodes[0];

    box_brush.numsides = 6;
    box_brush.firstbrushside = &box_brushsides[0];
    box_brush.contents = CONTENTS_MONSTER;

    box_leaf.contents[0] = box_leaf.contents[1] = CONTENTS_MONSTER;
    box_leaf.firstleafbrush = &box_leafbrush;
    box_leaf.numleafbrushes = 1;

    box_leafbrush = &box_brush;

    for (i = 0; i < 6; i++) {
        side = i & 1;

        // brush sides
        s = &box_brushsides[i];
        s->plane = &box_planes[i * 2 + side];
        s->texinfo = &nulltexinfo;

        // nodes
        c = &box_nodes[i];
        c->plane = &box_planes[i * 2];
        c->children[side] = (mnode_t *)&box_emptyleaf;
        if (i != 5)
            c->children[side ^ 1] = &box_nodes[i + 1];
        else
            c->children[side ^ 1] = (mnode_t *)&box_leaf;

        // planes
        p = &box_planes[i * 2];
        p->type = i >> 1;
        p->normal[i >> 1] = 1;

        p = &box_planes[i * 2 + 1];
        p->type = 3 + (i >> 1);
        p->signbits = 1 << (i >> 1);
        p->normal[i >> 1] = -1;
    }
}

/*
===================
CM_HeadnodeForBox

To keep everything totally uniform, bounding boxes are turned into small
BSP trees instead of being compared directly.
===================
*/
const mnode_t *CM_HeadnodeForBox(const vec3_t mins, const vec3_t maxs)
{
    box_planes[0].dist = maxs[0];
    box_planes[1].dist = -maxs[0];
    box_planes[2].dist = mins[0];
    box_planes[3].dist = -mins[0];
    box_planes[4].dist = maxs[1];
    box_planes[5].dist = -maxs[1];
    box_planes[6].dist = mins[1];
    box_planes[7].dist = -mins[1];
    box_planes[8].dist = maxs[2];
    box_planes[9].dist = -maxs[2];
    box_planes[10].dist = mins[2];
    box_planes[11].dist = -mins[2];

    return box_headnode;
}

/*
=============
CM_BoxLeafnums

Fills in a list of all the leafs touched
=============
*/
static int              leaf_count, leaf_maxcount;
static const mleaf_t    **leaf_list;
static const vec_t      *leaf_mins, *leaf_maxs;
static const mnode_t    *leaf_topnode;

static void CM_BoxLeafs_r(const mnode_t *node)
{
    while (node->plane) {
        if (leaf_count >= leaf_maxcount) {
            return;
        }
        box_plane_t s = BoxOnPlaneSideFast(leaf_mins, leaf_maxs, node->plane);
        if (s == BOX_INFRONT) {
            node = node->children[0];
        } else if (s == BOX_BEHIND) {
            node = node->children[1];
        } else {
            // go down both
            if (!leaf_topnode) {
                leaf_topnode = node;
            }
            CM_BoxLeafs_r(node->children[0]);
            if (leaf_count >= leaf_maxcount) {
                return;
            }
            node = node->children[1];
        }
    }

    if (leaf_count < leaf_maxcount) {
        leaf_list[leaf_count++] = (const mleaf_t *)node;
    }
}

int CM_BoxLeafs_headnode(const vec3_t mins, const vec3_t maxs,
                         const mleaf_t **list, int listsize,
                         const mnode_t *headnode, const mnode_t **topnode)
{
    leaf_list = list;
    leaf_count = 0;
    leaf_maxcount = listsize;
    leaf_mins = mins;
    leaf_maxs = maxs;

    leaf_topnode = NULL;

    CM_BoxLeafs_r(headnode);

    if (topnode)
        *topnode = leaf_topnode;

    return leaf_count;
}

/*
==================
CM_TransformedPointContents

Handles offsetting and rotation of the end points for moving and
rotating entities
==================
*/
int CM_TransformedPointContents(const vec3_t p, const mnode_t *headnode,
                                const vec3_t origin, const vec3_t angles,
                                bool extended)
{
    vec3_t      p_l;
    vec3_t      axis[3];

    if (!headnode)
        return 0;

    // subtract origin offset
    VectorSubtract(p, origin, p_l);

    // rotate start and end into the models frame of reference
    if (headnode != box_headnode && !VectorEmpty(angles)) {
        AnglesToAxis(angles, axis);
        RotatePoint(p_l, axis);
    }

    return BSP_PointLeaf(headnode, p_l)->contents[extended];
}

/*
===============================================================================

BOX TRACING

===============================================================================
*/

// 1/32 epsilon to keep floating point happy
#define DIST_EPSILON    (1 / 32.f)

static vec3_t   trace_start, trace_end;
static vec3_t   trace_offsets[8];
static vec3_t   trace_extents;

static trace_t  *trace_trace;
static int      trace_contents;
static bool     trace_ispoint;      // optimized case
static bool     trace_extended;     // remaster fixes

/*
================
CM_ClipBoxToBrush
================
*/
static void CM_ClipBoxToBrush(const vec3_t p1, const vec3_t p2, trace_t *trace, const mbrush_t *brush)
{
    int         i;
    const cplane_t  *plane, *clipplane[2];
    float       dist;
    float       enterfrac[2], leavefrac;
    float       d1, d2;
    bool        getout, startout;
    float       f;
    const mbrushside_t  *side, *leadside[2];

    if (!brush->numsides)
        return;

    enterfrac[0] = enterfrac[1] = -1;
    leavefrac = 1;
    clipplane[0] = clipplane[1] = NULL;

    getout = false;
    startout = false;
    leadside[0] = leadside[1] = NULL;

    side = brush->firstbrushside;
    if (trace_ispoint) {
        for (i = 0; i < brush->numsides; i++, side++) {
            plane = side->plane;

            if (plane->type < 3) {
                int axis = plane->type;
                d1 = p1[axis] - plane->dist;
                d2 = p2[axis] - plane->dist;
            } else {
                d1 = DotProduct(p1, plane->normal) - plane->dist;
                d2 = DotProduct(p2, plane->normal) - plane->dist;
            }

            if (d2 > 0)
                getout = true; // endpoint is not in solid
            if (d1 > 0)
                startout = true;

            // if completely in front of face, no intersection with the entire brush
            // Paril: Q3A fix
            if (d1 > 0 && (d2 >= DIST_EPSILON || d2 >= d1))
            // Paril
                return;

            // if it doesn't cross the plane, the plane isn't relevent
            if (d1 <= 0 && d2 <= 0)
                continue;

            // crosses face
            if (d1 > d2) {
                // enter
                // Paril: from Q3A
                f = max(0.0f, (d1 - DIST_EPSILON) / (d1 - d2));
                // Paril
                // KEX
                if (f > enterfrac[0]) {
                    enterfrac[1] = enterfrac[0];
                    clipplane[1] = clipplane[0];
                    leadside[1] = leadside[0];
                    enterfrac[0] = f;
                    clipplane[0] = plane;
                    leadside[0] = side;
                } else if (f > enterfrac[1]) {
                    enterfrac[1] = f;
                    clipplane[1] = plane;
                    leadside[1] = side;
                }
                // KEX
            } else {
                // leave
                // Paril: from Q3A
                f = min(1.0f, (d1 + DIST_EPSILON) / (d1 - d2));
                // Paril
                if (f < leavefrac)
                    leavefrac = f;
            }
        }
    } else {
        for (i = 0; i < brush->numsides; i++, side++) {
            plane = side->plane;

            if (plane->type < 3) {
                // Axial +X/+Y/+Z plane: signbits == 0 and normal[axis] == 1.0f.
                int axis = plane->type;
                dist = plane->dist - trace_offsets[0][axis];
                d1 = p1[axis] - dist;
                d2 = p2[axis] - dist;
            } else {
                // general box case: push the plane out appropriately for mins/maxs
                dist = plane->dist - DotProduct(trace_offsets[plane->signbits], plane->normal);
                d1 = DotProduct(p1, plane->normal) - dist;
                d2 = DotProduct(p2, plane->normal) - dist;
            }

            if (d2 > 0)
                getout = true; // endpoint is not in solid
            if (d1 > 0)
                startout = true;

            // if completely in front of face, no intersection with the entire brush
            // Paril: Q3A fix
            if (d1 > 0 && (d2 >= DIST_EPSILON || d2 >= d1))
            // Paril
                return;

            // if it doesn't cross the plane, the plane isn't relevent
            if (d1 <= 0 && d2 <= 0)
                continue;

            // crosses face
            if (d1 > d2) {
                // enter
                // Paril: from Q3A
                f = max(0.0f, (d1 - DIST_EPSILON) / (d1 - d2));
                // Paril
                // KEX
                if (f > enterfrac[0]) {
                    enterfrac[1] = enterfrac[0];
                    clipplane[1] = clipplane[0];
                    leadside[1] = leadside[0];
                    enterfrac[0] = f;
                    clipplane[0] = plane;
                    leadside[0] = side;
                } else if (f > enterfrac[1]) {
                    enterfrac[1] = f;
                    clipplane[1] = plane;
                    leadside[1] = side;
                }
                // KEX
            } else {
                // leave
                // Paril: from Q3A
                f = min(1.0f, (d1 + DIST_EPSILON) / (d1 - d2));
                // Paril
                if (f < leavefrac)
                    leavefrac = f;
            }
        }
    }

    if (!startout) {
        // original point was inside brush
        trace->startsolid = true;
        if (!getout) {
            trace->allsolid = true;
            if (trace_extended) {
                // original Q2 didn't set these
                trace->fraction = 0;
                trace->contents = brush->contents;
            }
        }
        return;
    }
    if (enterfrac[0] < leavefrac) {
        if (enterfrac[0] > -1 && enterfrac[0] < trace->fraction) {

            trace->fraction = enterfrac[0];
            trace->plane = *clipplane[0];
            trace->surface = &(leadside[0]->texinfo->c);
            trace->contents = brush->contents;

            if (leadside[1]) {
                trace->plane2 = *clipplane[1];
                trace->surface2 = &(leadside[1]->texinfo->c);
            }
        }
    }
}

/*
================
CM_TestBoxInBrush
================
*/
static void CM_TestBoxInBrush(const vec3_t p1, trace_t *trace, const mbrush_t *brush)
{
    int         i;
    const cplane_t  *plane;
    float       dist;
    float       d1;
    const mbrushside_t  *side;

    if (!brush->numsides)
        return;

    side = brush->firstbrushside;
    if (trace_ispoint) {
        for (i = 0; i < brush->numsides; i++, side++) {
            plane = side->plane;
            d1 = (plane->type < 3) ? (p1[plane->type] - plane->dist)
                                   : (DotProduct(p1, plane->normal) - plane->dist);
            if (d1 > 0)
                return;
        }
    } else {
        for (i = 0; i < brush->numsides; i++, side++) {
            plane = side->plane;
            if (plane->type < 3) {
                int axis = plane->type;
                dist = plane->dist - trace_offsets[0][axis];
                d1 = p1[axis] - dist;
            } else {
                dist = plane->dist - DotProduct(trace_offsets[plane->signbits], plane->normal);
                d1 = DotProduct(p1, plane->normal) - dist;
            }
            if (d1 > 0)
                return;
        }
    }

    // inside this brush
    trace->startsolid = trace->allsolid = true;
    trace->fraction = 0;
    trace->contents = brush->contents;
}

/*
================
CM_TraceToLeaf
================
*/
static void CM_TraceToLeaf(const mleaf_t *leaf)
{
    int         k;
    mbrush_t    *b, **leafbrush;

    if (!(leaf->contents[trace_extended] & trace_contents))
        return;
    // trace line against all brushes in the leaf
    leafbrush = leaf->firstleafbrush;
    for (k = 0; k < leaf->numleafbrushes; k++, leafbrush++) {
        b = *leafbrush;
        if (b->checkcount == checkcount)
            continue;   // already checked this brush in another leaf
        b->checkcount = checkcount;

        if (!(b->contents & trace_contents))
            continue;
        CM_ClipBoxToBrush(trace_start, trace_end, trace_trace, b);
        if (!trace_trace->fraction)
            return;
    }
}

/*
================
CM_TestInLeaf
================
*/
static void CM_TestInLeaf(const mleaf_t *leaf)
{
    int         k;
    mbrush_t    *b, **leafbrush;

    if (!(leaf->contents[trace_extended] & trace_contents))
        return;
    // trace line against all brushes in the leaf
    leafbrush = leaf->firstleafbrush;
    for (k = 0; k < leaf->numleafbrushes; k++, leafbrush++) {
        b = *leafbrush;
        if (b->checkcount == checkcount)
            continue;   // already checked this brush in another leaf
        b->checkcount = checkcount;

        if (!(b->contents & trace_contents))
            continue;
        CM_TestBoxInBrush(trace_start, trace_trace, b);
        if (!trace_trace->fraction)
            return;
    }
}

/*
==================
CM_RecursiveHullCheck

==================
*/
static void CM_RecursiveHullCheck(const mnode_t *node, float p1f, float p2f, const vec3_t p1, const vec3_t p2)
{
    const cplane_t  *plane;
    float       t1, t2, offset;
    float       frac, frac2;
    float       idist;
    vec3_t      mid;
    int         side;
    float       midf;

    if (trace_trace->fraction <= p1f)
        return;     // already hit something nearer

recheck:
    // if plane is NULL, we are in a leaf node
    plane = node->plane;
    if (!plane) {
        CM_TraceToLeaf((const mleaf_t *)node);
        return;
    }

    //
    // find the point distances to the separating plane
    // and the offset for the size of the box
    //
    if (plane->type < 3) {
        t1 = p1[plane->type] - plane->dist;
        t2 = p2[plane->type] - plane->dist;
        offset = trace_extents[plane->type];
    } else {
        t1 = PlaneDiff(p1, plane);
        t2 = PlaneDiff(p2, plane);
        if (trace_ispoint)
            offset = 0;
        else
            offset = fabsf(trace_extents[0] * plane->normal[0]) +
                     fabsf(trace_extents[1] * plane->normal[1]) +
                     fabsf(trace_extents[2] * plane->normal[2]);
    }

    // see which sides we need to consider
    if (t1 >= offset && t2 >= offset) {
        node = node->children[0];
        goto recheck;
    }
    if (t1 < -offset && t2 < -offset) {
        node = node->children[1];
        goto recheck;
    }

    // put the crosspoint DIST_EPSILON pixels on the near side
    if (t1 < t2) {
        idist = 1.0f / (t1 - t2);
        side = 1;
        frac2 = (t1 + offset + DIST_EPSILON) * idist;
        frac = (t1 - offset + DIST_EPSILON) * idist;
    } else if (t1 > t2) {
        idist = 1.0f / (t1 - t2);
        side = 0;
        frac2 = (t1 - offset - DIST_EPSILON) * idist;
        frac = (t1 + offset + DIST_EPSILON) * idist;
    } else {
        side = 0;
        frac = 1;
        frac2 = 0;
    }

    frac = Q_clipf(frac, 0, 1);
    frac2 = Q_clipf(frac2, 0, 1);

    // move up to the node
    midf = p1f + (p2f - p1f) * frac;
    LerpVector(p1, p2, frac, mid);

    CM_RecursiveHullCheck(node->children[side], p1f, midf, p1, mid);

    // go past the node
    midf = p1f + (p2f - p1f) * frac2;
    LerpVector(p1, p2, frac2, mid);

    CM_RecursiveHullCheck(node->children[side ^ 1], midf, p2f, mid, p2);
}

//======================================================================

/*
==================
CM_BoxTrace
==================
*/
void CM_BoxTrace(trace_t *trace,
                 const vec3_t start, const vec3_t end,
                 const vec3_t mins, const vec3_t maxs,
                 const mnode_t *headnode, int brushmask,
                 bool extended)
{
    const vec_t *bounds[2] = { mins, maxs };
    int i, j;

    checkcount++;       // for multi-check avoidance

    // fill in a default trace
    trace_trace = trace;
    memset(trace_trace, 0, sizeof(*trace_trace));
    trace_trace->fraction = 1;
    trace_trace->surface = &(nulltexinfo.c);

    if (!headnode)
        return;

    trace_contents = brushmask;
    trace_extended = extended;
    VectorCopy(start, trace_start);
    VectorCopy(end, trace_end);

    //
    // check for point special case before filling trace_offsets[8][3]
    //
    if (VectorEmpty(mins) && VectorEmpty(maxs)) {
        trace_ispoint = true;
        VectorClear(trace_extents);
    } else {
        trace_ispoint = false;
        for (i = 0; i < 8; i++)
            for (j = 0; j < 3; j++)
                trace_offsets[i][j] = bounds[(i >> j) & 1][j];
        trace_extents[0] = max(-mins[0], maxs[0]);
        trace_extents[1] = max(-mins[1], maxs[1]);
        trace_extents[2] = max(-mins[2], maxs[2]);
    }

    //
    // check for position test special case
    //
    if (VectorCompare(start, end)) {
        const mleaf_t   *leafs[1024];
        int             numleafs;
        vec3_t          c1, c2;

        for (i = 0; i < 3; i++) {
            c1[i] = start[i] + mins[i] - 1;
            c2[i] = start[i] + maxs[i] + 1;
        }

        numleafs = CM_BoxLeafs_headnode(c1, c2, leafs, q_countof(leafs), headnode, NULL);
        for (i = 0; i < numleafs; i++) {
            CM_TestInLeaf(leafs[i]);
            if (trace_trace->allsolid)
                break;
        }
        VectorCopy(start, trace_trace->endpos);
        return;
    }

    //
    // general sweeping through world
    //
    CM_RecursiveHullCheck(headnode, 0, 1, start, end);

    if (trace_trace->fraction == 1)
        VectorCopy(end, trace_trace->endpos);
    else
        LerpVector(start, end, trace_trace->fraction, trace_trace->endpos);
}

/*
==================
CM_TransformedBoxTrace

Handles offsetting and rotation of the end points for moving and
rotating entities
==================
*/
void CM_TransformedBoxTrace(trace_t *trace,
                            const vec3_t start, const vec3_t end,
                            const vec3_t mins, const vec3_t maxs,
                            const mnode_t *headnode, int brushmask,
                            const vec3_t origin, const vec3_t angles,
                            bool extended)
{
    vec3_t      start_l, end_l;
    vec3_t      axis[3];
    bool        rotated;

    // subtract origin offset
    VectorSubtract(start, origin, start_l);
    VectorSubtract(end, origin, end_l);

    /* Why are rotations disabled for the box hull?
     * Short answer: Enabling rotation would negatively affects monster and player movement.
     *
     * Longer answer, paraphrased from an explanation by Paril:
     * You don't want bboxes to rotate; not only do they not contain bevels
     * which are required for angular collision, it would mean if you pressed
     * up against a wall facing axially and turned, you'd suddenly intersect
     * the wall.
     * (The additional bevel planes are required to accomodate AABB collision as well:
     * if you don't add the bevels for a, say, 45 degree rotated box, the collision won't
     * work properly; there'll be no flat plane for you to press up against on the points,
     * you'd slide off in either direction and it'd act weird.)
     *
     * If one would want to enable rotation for static objects, there's no real
     * reason why you couldn't, except for the bevels.
     * You would need to bring the QBSP bevel plane generation code into the code,
     * and that also means that the box hull would now contain a variable number of
     * planes, because the number of extra planes you get depends on the rotation.
     * Then you could totally have a static object, rotated, and collide against it
     * like you compiled a map with a box and rotated it; leaving the bevels out, you
     * could get more "precise" hitscans that actually account for rotation instead
     * of them always being axial - eg if you had a giant box enemy for some reason,
     * you'd have accurate hits against it ... but you'd stick against it if you
     * tried to move near it.
     * (A moving object really can't rotate without causing intersections, though.)
     *
     * Looking even further, Doom 3's system actually does support doing "rotational traces"
     * in addition to translation (which is what the BoxTrace stuff is in Q2),
     * but that system uses the impossible-to-understand rigid body system.
     */
    // rotate start and end into the models frame of reference
    rotated = headnode != box_headnode && !VectorEmpty(angles);
    if (rotated) {
        AnglesToAxis(angles, axis);
        RotatePoint(start_l, axis);
        RotatePoint(end_l, axis);
    }

    // sweep the box through the model
    CM_BoxTrace(trace, start_l, end_l, mins, maxs, headnode, brushmask, extended);

    if (trace->fraction != 1.0f) {
        // rotate plane normal into the worlds frame of reference
        if (rotated) {
            TransposeAxis(axis);
            RotatePoint(trace->plane.normal, axis);
        }

        // offset plane distance
        if (extended)
            trace->plane.dist += DotProduct(trace->plane.normal, origin);
    }

    LerpVector(start, end, trace->fraction, trace->endpos);
}

void CM_ClipEntity(trace_t *dst, const trace_t *src, struct edict_s *ent)
{
    dst->allsolid |= src->allsolid;
    dst->startsolid |= src->startsolid;
    if (src->fraction < dst->fraction) {
        dst->fraction = src->fraction;
        VectorCopy(src->endpos, dst->endpos);
        dst->plane = src->plane;
        dst->surface = src->surface;
        dst->contents = src->contents;
        dst->ent = ent;
    }

    // [Paril-KEX] Q3A logic fix
    if (src->allsolid || src->startsolid) {
        dst->ent = ent;
    }
}

/*
===============================================================================

AREAPORTALS

===============================================================================
*/

static void FloodArea_r(const cm_t *cm, int number, int floodnum)
{
    int i;
    mareaportal_t *p;
    marea_t *area;

    area = &cm->cache->areas[number];
    if (area->floodvalid == floodvalid) {
        if (cm->floodnums[number] == floodnum)
            return;
        Com_Error(ERR_DROP, "FloodArea_r: reflooded");
    }

    cm->floodnums[number] = floodnum;
    area->floodvalid = floodvalid;
    p = area->firstareaportal;
    for (i = 0; i < area->numareaportals; i++, p++) {
        if (cm->portalopen[p->portalnum])
            FloodArea_r(cm, p->otherarea, floodnum);
    }
}

static void FloodAreaConnections(const cm_t *cm)
{
    int     i;
    marea_t *area;
    int     floodnum;

    // all current floods are now invalid
    floodvalid++;
    floodnum = 0;

    // area 0 is not used
    for (i = 1; i < cm->cache->numareas; i++) {
        area = &cm->cache->areas[i];
        if (area->floodvalid == floodvalid)
            continue;       // already flooded into
        floodnum++;
        FloodArea_r(cm, i, floodnum);
    }
}

void CM_SetAreaPortalState(const cm_t *cm, int portalnum, bool open)
{
    if (!cm->cache) {
        return;
    }

    if (portalnum < 0 || portalnum >= cm->cache->numportals) {
        Com_DPrintf("%s: portalnum %d is out of range\n", __func__, portalnum);
        return;
    }

    cm->portalopen[portalnum] = open;
    FloodAreaConnections(cm);
}

bool CM_AreasConnected(const cm_t *cm, int area1, int area2)
{
    if (!cm->cache) {
        return false;
    }
    if (map_noareas->integer) {
        return true;
    }
    if (area1 < 1 || area2 < 1) {
        return false;
    }
    if (area1 >= cm->cache->numareas || area2 >= cm->cache->numareas) {
        Com_EPrintf("%s: area > numareas\n", __func__);
        return false;
    }
    if (cm->floodnums[area1] == cm->floodnums[area2]) {
        return true;
    }

    return false;
}

/*
=================
CM_WriteAreaBits

Writes a length byte followed by a bit vector of all the areas
that area in the same flood as the area parameter

This is used by the client refreshes to cull visibility
=================
*/
int CM_WriteAreaBits(const cm_t *cm, byte *buffer, int area)
{
    int     i;
    int     floodnum;
    int     bytes;

    if (!cm->cache) {
        return 0;
    }

    bytes = (cm->cache->numareas + 7) >> 3;
    Q_assert(bytes <= MAX_MAP_AREA_BYTES);

    if (map_noareas->integer || !area) {
        // for debugging, send everything
        memset(buffer, 255, bytes);
    } else {
        memset(buffer, 0, bytes);

        floodnum = cm->floodnums[area];
        for (i = 0; i < cm->cache->numareas; i++) {
            if (cm->floodnums[i] == floodnum) {
                Q_SetBit(buffer, i);
            }
        }
    }

    return bytes;
}

int CM_WritePortalBits(const cm_t *cm, byte *buffer)
{
    int     i, bytes, numportals;

    if (!cm->cache) {
        return 0;
    }

    numportals = min(cm->cache->numportals, MAX_MAP_PORTAL_BYTES << 3);

    bytes = (numportals + 7) >> 3;
    memset(buffer, 0, bytes);
    for (i = 0; i < numportals; i++) {
        if (cm->portalopen[i]) {
            Q_SetBit(buffer, i);
        }
    }

    return bytes;
}

void CM_SetPortalStates(const cm_t *cm, const byte *buffer, int bytes)
{
    int     i, numportals;

    if (!cm->cache) {
        return;
    }

    numportals = min(cm->cache->numportals, bytes << 3);
    for (i = 0; i < numportals; i++) {
        cm->portalopen[i] = Q_IsBitSet(buffer, i);
    }
    for (; i < cm->cache->numportals; i++) {
        cm->portalopen[i] = true;
    }

    FloodAreaConnections(cm);
}

/*
=============
CM_HeadnodeVisible

Returns true if any leaf under headnode has a cluster that
is potentially visible
=============
*/
bool CM_HeadnodeVisible(const mnode_t *node, const byte *visbits)
{
    const mleaf_t *leaf;
    int cluster;

    while (node->plane) {
        if (CM_HeadnodeVisible(node->children[0], visbits))
            return true;
        node = node->children[1];
    }

    leaf = (const mleaf_t *)node;
    cluster = leaf->cluster;
    if (cluster == -1)
        return false;
    if (Q_IsBitSet(visbits, cluster))
        return true;
    return false;
}

/*
============
CM_FatPVS

The client will interpolate the view position,
so we can't use a single PVS point
===========
*/
void CM_FatPVS(const cm_t *cm, visrow_t *mask, const vec3_t org)
{
    const bsp_t     *bsp = cm->cache;
    const mleaf_t   *leafs[64];
    int             clusters[64];
    static visrow_t temp;
    int             i, j, count, longs;
    vec3_t          mins, maxs;

    if (!bsp) {   // map not loaded
        memset(mask, 0, sizeof(*mask));
        return;
    }
    if (!bsp->vis) {
        memset(mask, 0xff, sizeof(*mask));
        return;
    }

    for (i = 0; i < 3; i++) {
        mins[i] = org[i] - 8;
        maxs[i] = org[i] + 8;
    }

    count = CM_BoxLeafs_headnode(mins, maxs, leafs, q_countof(leafs), bsp->nodes, NULL);
    Q_assert(count > 0);

    // convert leafs to clusters
    for (i = 0; i < count; i++) {
        clusters[i] = leafs[i]->cluster;
    }

    BSP_ClusterVis(bsp, mask, clusters[0], DVIS_PVS);
    longs = VIS_FAST_LONGS(bsp->visrowsize);

    // or in all the other leaf bits
    for (i = 1; i < count; i++) {
        int c = clusters[i];
        if (c == -1)
            continue;
        for (j = 0; j < i; j++) {
            if (c == clusters[j]) {
                break; // already have the cluster we want
            }
        }
        if (j == i) {
            const byte *row = (bsp->vis && bsp->pvs_matrix && c >= 0 && c < (int)bsp->vis->numclusters)
                ? (bsp->pvs_matrix + (size_t)bsp->visrowsize * (size_t)c)
                : NULL;
            if (row) {
                int rbytes = bsp->visrowsize;
                int k = 0;
                for (; k + (int)sizeof(unsigned long) <= rbytes; k += (int)sizeof(unsigned long)) {
                    unsigned long src_word;
                    memcpy(&src_word, row + k, sizeof(src_word));
                    mask->l[k / (int)sizeof(unsigned long)] |= src_word;
                }
                for (; k < rbytes; k++) {
                    mask->b[k] |= row[k];
                }
            } else {
                BSP_ClusterVis(bsp, &temp, c, DVIS_PVS);
                for (j = 0; j < longs; j++) {
                    mask->l[j] |= temp.l[j];
                }
            }
        }
    }
}

static void CM_MapFixCRC_f(void)
{
    if (!last_loaded_ent_valid) {
        Com_Printf("No map loaded yet.\n");
        return;
    }
    char entpath[MAX_QPATH];
    CM_FormatMapFixEntPath(last_loaded_mapname, last_loaded_ent_crc, entpath, sizeof(entpath));
    Com_Printf("Map '%s' entity CRC: %04x (fix path: %s, sv_map_fixes=%d)\n",
               last_loaded_mapname, (unsigned)last_loaded_ent_crc, entpath,
               sv_map_fixes ? sv_map_fixes->integer : 0);
}

/*
=============
CM_Init
=============
*/
void CM_Init(void)
{
    CM_InitBoxHull();

    map_noareas = Cvar_Get("map_noareas", "0", 0);
    map_override_path = Cvar_Get("map_override_path", "", 0);
    sv_map_fixes = Cvar_Get("sv_map_fixes", "0", CVAR_ARCHIVE);
    sv_entfile = Cvar_Get("sv_entfile", "1", CVAR_ARCHIVE);
    Cmd_AddCommand("mapfix_crc", CM_MapFixCRC_f);
}
