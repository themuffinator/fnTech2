/*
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

/*
 * Engine-owned sidecar archive reader (fntech2-pkg.fnz).
 *
 * Strictly isolated from general VFS searchpaths: never mounted as a .pak/.pk3,
 * never supplies maps/models/sounds/modules/configs, enforces canonical
 * games/<profile>/<gamedir>/<qpath> namespacing, checks ZIP payload CRC-32,
 * and rejects traversal, symlinks, duplicates, and non-sidecar extensions.
 */

#include "common/sidecar_pkg.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(USE_ZLIB) && USE_ZLIB
#include <zlib.h>
#endif

#ifndef FNTECH2_SIDECAR_TEST_ONLY
#include "common/cmd.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/files.h"
#include "common/game_profile.h"
#include "system/system.h"
#endif

#define ZIP_SIG_LFH     0x04034b50u
#define ZIP_SIG_CDH     0x02014b50u
#define ZIP_SIG_EOCD    0x06054b50u
#define ZIP_METHOD_STORE    0u
#define ZIP_METHOD_DEFLATE  8u
#define ZIP_MAX_ENTRIES     16384u
#define ZIP_MAX_EOCD_SCAN   (65536u + 22u)

static const char *const k_canonical_profiles[] = {
    "q1", "q1re", "qw", "hexen2", "hw",
    "q2", "q2-demo", "q2-test", "q2re", "kmq2",
    "sin", "heretic2", "kingpin", "daikatana", "sof", "anachronox",
    "gravitybone", "tfol", "aqtion", "dday", "paintball2", "ufoai",
};

static uint16_t rd_le16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t rd_le32(const uint8_t *p)
{
    return (uint32_t)p[0]
         | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16)
         | ((uint32_t)p[3] << 24);
}

static void sc_set_err(char *buf, size_t sz, const char *msg)
{
    if (buf && sz > 0) {
        size_t n = msg ? strlen(msg) : 0;
        if (n >= sz)
            n = sz - 1;
        if (n > 0)
            memcpy(buf, msg, n);
        buf[n] = '\0';
    }
}

static int sc_strcasecmp(const char *a, const char *b)
{
    while (*a && *b) {
        int ca = tolower((unsigned char)*a++);
        int cb = tolower((unsigned char)*b++);
        if (ca != cb)
            return ca - cb;
    }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

static bool sc_endswith_ci(const char *s, const char *suffix)
{
    size_t sl = strlen(s);
    size_t fl = strlen(suffix);
    if (sl < fl)
        return false;
    return sc_strcasecmp(s + sl - fl, suffix) == 0;
}

static bool sc_startswith_ci(const char *s, const char *prefix)
{
    while (*prefix) {
        if (tolower((unsigned char)*s++) != tolower((unsigned char)*prefix++))
            return false;
    }
    return true;
}

static bool sc_is_hex4(const char *p)
{
    for (int i = 0; i < 4; i++) {
        if (!isxdigit((unsigned char)p[i]))
            return false;
    }
    return true;
}

bool FS_SidecarPkg_IsCanonicalProfile(const char *profile_key)
{
    if (!profile_key || !profile_key[0])
        return false;
    for (size_t i = 0; i < sizeof(k_canonical_profiles) / sizeof(k_canonical_profiles[0]); i++) {
        if (strcmp(profile_key, k_canonical_profiles[i]) == 0)
            return true;
    }
    return false;
}

static bool sc_validate_rel_path(const char *path)
{
    if (!path || !path[0])
        return false;
    size_t len = strlen(path);
    if (len >= FNTECH2_SIDECAR_MAX_ZPATH)
        return false;
    if (path[0] == '/' || path[len - 1] == '/')
        return false;

    const char *seg_start = path;
    for (size_t i = 0; i <= len; i++) {
        unsigned char c = (unsigned char)path[i];
        if (c == '\0' || c == '/') {
            size_t seg_len = (size_t)(&path[i] - seg_start);
            if (seg_len == 0)
                return false;
            if ((seg_len == 1 && seg_start[0] == '.') ||
                (seg_len == 2 && seg_start[0] == '.' && seg_start[1] == '.'))
                return false;
            seg_start = &path[i + 1];
        } else {
            if (c < 32u || c == 127u || c == '\\' || c == ':')
                return false;
        }
    }
    return true;
}

bool FS_SidecarPkg_IsAllowedQPath(const char *qpath)
{
    if (!sc_validate_rel_path(qpath))
        return false;

    if (sc_startswith_ci(qpath, "maps/")) {
        const char *sub = qpath + 5;
        if (!sub[0])
            return false;
        if (sc_endswith_ci(sub, ".azb") && strlen(sub) > 4)
            return true;
        if (sc_endswith_ci(sub, ".lights.json") && strlen(sub) > 12)
            return true;
        if (sc_endswith_ci(sub, ".fog") && strlen(sub) > 4)
            return true;
        /* Strictly CRC-hashed opt-in map fixes only: maps/<map>@<4-hex>.ent */
        if (sc_endswith_ci(sub, ".ent")) {
            size_t sub_len = strlen(sub);
            if (sub_len >= 10 && sub[sub_len - 9] == '@' && sc_is_hex4(sub + sub_len - 8)) {
                /* Must have non-empty stem before '@' */
                if (sub[sub_len - 10] != '/')
                    return true;
            }
        }
        return false;
    }

    if (sc_startswith_ci(qpath, "captions/")) {
        const char *sub = qpath + 9;
        return sub[0] && !strchr(sub, '/') && sc_endswith_ci(sub, ".json") && strlen(sub) > 5;
    }

    if (sc_startswith_ci(qpath, "hud/")) {
        const char *sub = qpath + 4;
        return sub[0] && !strchr(sub, '/') && sc_endswith_ci(sub, ".json") && strlen(sub) > 5;
    }

    if (sc_startswith_ci(qpath, "skies/")) {
        const char *sub = qpath + 6;
        return sub[0] && sc_endswith_ci(sub, ".sky.json") && strlen(sub) > 9;
    }

    if (sc_strcasecmp(qpath, "fntech2-hud.json") == 0)
        return true;

    return false;
}

bool FS_SidecarPkg_ValidateMemberName(const char *member_name,
                                      char *out_profile, size_t profile_sz,
                                      char *out_gamedir, size_t gamedir_sz,
                                      char *out_qpath, size_t qpath_sz)
{
    if (!sc_validate_rel_path(member_name))
        return false;

    const char *s1 = strchr(member_name, '/');
    if (!s1 || (size_t)(s1 - member_name) != 5 || memcmp(member_name, "games", 5) != 0)
        return false;

    const char *prof_start = s1 + 1;
    const char *s2 = strchr(prof_start, '/');
    if (!s2)
        return false;
    size_t prof_len = (size_t)(s2 - prof_start);
    if (prof_len == 0 || prof_len >= 64)
        return false;

    char prof_buf[64];
    memcpy(prof_buf, prof_start, prof_len);
    prof_buf[prof_len] = '\0';
    if (!FS_SidecarPkg_IsCanonicalProfile(prof_buf))
        return false;

    const char *game_start = s2 + 1;
    const char *s3 = strchr(game_start, '/');
    if (!s3)
        return false;
    size_t game_len = (size_t)(s3 - game_start);
    if (game_len == 0 || game_len >= 64)
        return false;

    const char *qpath = s3 + 1;
    if (!FS_SidecarPkg_IsAllowedQPath(qpath))
        return false;

    if (out_profile && profile_sz > 0) {
        if (prof_len >= profile_sz)
            return false;
        memcpy(out_profile, prof_buf, prof_len + 1);
    }
    if (out_gamedir && gamedir_sz > 0) {
        if (game_len >= gamedir_sz)
            return false;
        memcpy(out_gamedir, game_start, game_len);
        out_gamedir[game_len] = '\0';
    }
    if (out_qpath && qpath_sz > 0) {
        size_t qlen = strlen(qpath);
        if (qlen >= qpath_sz)
            return false;
        memcpy(out_qpath, qpath, qlen + 1);
    }
    return true;
}

typedef struct {
    char        name[FNTECH2_SIDECAR_MAX_ZPATH];
    char        profile[64];
    char        gamedir[64];
    char        qpath[FNTECH2_SIDECAR_MAX_ZPATH];
    uint16_t    method;
    uint32_t    crc32_val;
    uint32_t    comp_size;
    uint32_t    uncomp_size;
    uint32_t    local_hdr_ofs;
} sc_zip_entry_t;

typedef struct {
    char            path[MAX_OSPATH];
    sc_zip_entry_t *entries;
    uint32_t        count;
    uint32_t        rejected;
} sc_zip_index_t;

static void sc_zip_index_free(sc_zip_index_t *idx)
{
    if (!idx)
        return;
    free(idx->entries);
    memset(idx, 0, sizeof(*idx));
}

static bool sc_zip_parse_index(const char *archive_path, sc_zip_index_t *out,
                               char *err_buf, size_t err_size)
{
    memset(out, 0, sizeof(*out));
    if (!archive_path || !archive_path[0]) {
        sc_set_err(err_buf, err_size, "empty archive path");
        return false;
    }

    FILE *fp = fopen(archive_path, "rb");
    if (!fp) {
        sc_set_err(err_buf, err_size, "unable to open archive");
        return false;
    }

    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        sc_set_err(err_buf, err_size, "seek end failed");
        return false;
    }
    long fsize_l = ftell(fp);
    if (fsize_l < 22 || fsize_l > 256L * 1024L * 1024L) {
        fclose(fp);
        sc_set_err(err_buf, err_size, "invalid archive size");
        return false;
    }
    uint32_t fsize = (uint32_t)fsize_l;
    uint32_t scan_len = fsize < ZIP_MAX_EOCD_SCAN ? fsize : ZIP_MAX_EOCD_SCAN;
    uint8_t *tail = (uint8_t *)malloc(scan_len);
    if (!tail) {
        fclose(fp);
        sc_set_err(err_buf, err_size, "out of memory");
        return false;
    }
    if (fseek(fp, (long)(fsize - scan_len), SEEK_SET) != 0 ||
        fread(tail, 1, scan_len, fp) != scan_len) {
        free(tail);
        fclose(fp);
        sc_set_err(err_buf, err_size, "failed to read EOCD");
        return false;
    }

    int64_t eocd_pos = -1;
    for (int64_t i = (int64_t)scan_len - 22; i >= 0; i--) {
        if (rd_le32(tail + i) == ZIP_SIG_EOCD) {
            uint16_t comment_len = rd_le16(tail + i + 20);
            if ((uint32_t)(i + 22 + comment_len) == scan_len) {
                eocd_pos = i;
                break;
            }
        }
    }
    if (eocd_pos < 0) {
        free(tail);
        fclose(fp);
        sc_set_err(err_buf, err_size, "missing ZIP EOCD");
        return false;
    }

    uint16_t disk_num = rd_le16(tail + eocd_pos + 4);
    uint16_t cd_disk  = rd_le16(tail + eocd_pos + 6);
    uint16_t cd_count = rd_le16(tail + eocd_pos + 10);
    uint32_t cd_size  = rd_le32(tail + eocd_pos + 12);
    uint32_t cd_ofs   = rd_le32(tail + eocd_pos + 16);
    free(tail);

    if (disk_num != 0 || cd_disk != 0 || cd_count == 0 || cd_count > ZIP_MAX_ENTRIES ||
        cd_ofs > fsize || cd_size > fsize - cd_ofs) {
        fclose(fp);
        sc_set_err(err_buf, err_size, "invalid ZIP central directory");
        return false;
    }

    uint8_t *cd = (uint8_t *)malloc(cd_size);
    if (!cd) {
        fclose(fp);
        sc_set_err(err_buf, err_size, "out of memory");
        return false;
    }
    if (fseek(fp, (long)cd_ofs, SEEK_SET) != 0 || fread(cd, 1, cd_size, fp) != cd_size) {
        free(cd);
        fclose(fp);
        sc_set_err(err_buf, err_size, "failed to read central directory");
        return false;
    }
    fclose(fp);

    sc_zip_entry_t *entries = (sc_zip_entry_t *)calloc(cd_count, sizeof(sc_zip_entry_t));
    if (!entries) {
        free(cd);
        sc_set_err(err_buf, err_size, "out of memory");
        return false;
    }

    /* Power-of-2 open-addressed hash table for O(1) case-insensitive duplicate checks */
    size_t ht_cap = 16u;
    while (ht_cap < (size_t)cd_count * 2u && ht_cap <= (SIZE_MAX >> 1)) {
        ht_cap <<= 1;
    }
    uint32_t *ht = (uint32_t *)calloc(ht_cap, sizeof(uint32_t));
    if (!ht) {
        free(entries);
        free(cd);
        sc_set_err(err_buf, err_size, "out of memory");
        return false;
    }
    const size_t ht_mask = ht_cap - 1u;

    uint32_t pos = 0;
    uint32_t valid_count = 0;
    uint32_t rejected = 0;
    for (uint32_t i = 0; i < cd_count; i++) {
        if (pos + 46 > cd_size || rd_le32(cd + pos) != ZIP_SIG_CDH) {
            free(ht);
            free(entries);
            free(cd);
            sc_set_err(err_buf, err_size, "corrupt central directory header");
            return false;
        }
        uint16_t flags       = rd_le16(cd + pos + 8);
        uint16_t method      = rd_le16(cd + pos + 10);
        uint32_t crc         = rd_le32(cd + pos + 16);
        uint32_t comp_size   = rd_le32(cd + pos + 20);
        uint32_t uncomp_size = rd_le32(cd + pos + 24);
        uint16_t name_len    = rd_le16(cd + pos + 28);
        uint16_t extra_len   = rd_le16(cd + pos + 30);
        uint16_t comm_len    = rd_le16(cd + pos + 32);
        uint32_t ext_attr    = rd_le32(cd + pos + 38);
        uint32_t lfh_ofs     = rd_le32(cd + pos + 42);

        uint32_t next_pos = pos + 46u + name_len + extra_len + comm_len;
        if (next_pos > cd_size) {
            free(ht);
            free(entries);
            free(cd);
            sc_set_err(err_buf, err_size, "truncated central directory record");
            return false;
        }

        if (name_len == 0 || name_len >= FNTECH2_SIDECAR_MAX_ZPATH) {
            rejected++;
            pos = next_pos;
            continue;
        }

        char name_buf[FNTECH2_SIDECAR_MAX_ZPATH];
        memcpy(name_buf, cd + pos + 46, name_len);
        name_buf[name_len] = '\0';

        /* Directory entry */
        if (name_buf[name_len - 1] == '/') {
            pos = next_pos;
            continue;
        }

        /* Reject encrypted entries, symlinks, unsupported methods, or oversized entries */
        uint32_t unix_mode = (ext_attr >> 16) & 0170000u;
        if ((flags & 1u) != 0 || unix_mode == 0120000u ||
            (method != ZIP_METHOD_STORE && method != ZIP_METHOD_DEFLATE) ||
            uncomp_size > FNTECH2_SIDECAR_MAX_ENTRY_BYTES ||
            comp_size > fsize || lfh_ofs >= fsize) {
            rejected++;
            pos = next_pos;
            continue;
        }

        sc_zip_entry_t *e = &entries[valid_count];
        if (!FS_SidecarPkg_ValidateMemberName(name_buf,
                                              e->profile, sizeof(e->profile),
                                              e->gamedir, sizeof(e->gamedir),
                                              e->qpath, sizeof(e->qpath))) {
            rejected++;
            pos = next_pos;
            continue;
        }

        /* Reject case-insensitive duplicate keys in O(1) expected time */
        uint32_t h = 2166136261u;
        for (uint16_t k = 0; k < name_len; k++) {
            unsigned char ch = (unsigned char)name_buf[k];
            if (ch >= 'A' && ch <= 'Z') {
                ch = (unsigned char)(ch - 'A' + 'a');
            }
            h ^= ch;
            h *= 16777619u;
        }
        size_t slot = (size_t)h & ht_mask;
        bool dup = false;
        while (ht[slot] != 0u) {
            if (sc_strcasecmp(entries[ht[slot] - 1u].name, name_buf) == 0) {
                dup = true;
                break;
            }
            slot = (slot + 1u) & ht_mask;
        }
        if (dup) {
            free(ht);
            free(entries);
            free(cd);
            sc_set_err(err_buf, err_size, "duplicate entry key in archive");
            return false;
        }

        memcpy(e->name, name_buf, name_len + 1);
        e->method = method;
        e->crc32_val = crc;
        e->comp_size = comp_size;
        e->uncomp_size = uncomp_size;
        e->local_hdr_ofs = lfh_ofs;
        ht[slot] = valid_count + 1u;
        valid_count++;
        pos = next_pos;
    }

    free(ht);
    free(cd);
    size_t plen = strlen(archive_path);
    if (plen >= sizeof(out->path))
        plen = sizeof(out->path) - 1;
    memcpy(out->path, archive_path, plen);
    out->path[plen] = '\0';
    out->entries = entries;
    out->count = valid_count;
    out->rejected = rejected;
    return true;
}

static bool sc_zip_extract_entry(const char *archive_path, const sc_zip_entry_t *e,
                                 void **out_data, size_t *out_size,
                                 char *err_buf, size_t err_size)
{
    if (out_data) *out_data = NULL;
    if (out_size) *out_size = 0;

    FILE *fp = fopen(archive_path, "rb");
    if (!fp) {
        sc_set_err(err_buf, err_size, "unable to open archive for read");
        return false;
    }

    uint8_t lfh[30];
    if (fseek(fp, (long)e->local_hdr_ofs, SEEK_SET) != 0 ||
        fread(lfh, 1, sizeof(lfh), fp) != sizeof(lfh) ||
        rd_le32(lfh) != ZIP_SIG_LFH) {
        fclose(fp);
        sc_set_err(err_buf, err_size, "corrupt ZIP local file header");
        return false;
    }

    uint16_t lfh_name_len  = rd_le16(lfh + 26);
    uint16_t lfh_extra_len = rd_le16(lfh + 28);
    long data_ofs = (long)e->local_hdr_ofs + 30L + (long)lfh_name_len + (long)lfh_extra_len;
    if (fseek(fp, data_ofs, SEEK_SET) != 0) {
        fclose(fp);
        sc_set_err(err_buf, err_size, "seek to entry payload failed");
        return false;
    }

    uint8_t *out_buf = (uint8_t *)malloc((size_t)e->uncomp_size + 1u);
    if (!out_buf) {
        fclose(fp);
        sc_set_err(err_buf, err_size, "out of memory");
        return false;
    }

    if (e->method == ZIP_METHOD_STORE) {
        if (e->comp_size != e->uncomp_size ||
            (e->uncomp_size > 0 && fread(out_buf, 1, e->uncomp_size, fp) != e->uncomp_size)) {
            free(out_buf);
            fclose(fp);
            sc_set_err(err_buf, err_size, "truncated stored entry");
            return false;
        }
    } else {
#if defined(USE_ZLIB) && USE_ZLIB
        uint8_t *comp_buf = (uint8_t *)malloc(e->comp_size > 0 ? e->comp_size : 1u);
        if (!comp_buf) {
            free(out_buf);
            fclose(fp);
            sc_set_err(err_buf, err_size, "out of memory");
            return false;
        }
        if (e->comp_size > 0 && fread(comp_buf, 1, e->comp_size, fp) != e->comp_size) {
            free(comp_buf);
            free(out_buf);
            fclose(fp);
            sc_set_err(err_buf, err_size, "truncated deflated entry");
            return false;
        }

        z_stream zs;
        memset(&zs, 0, sizeof(zs));
        zs.next_in = comp_buf;
        zs.avail_in = (uInt)e->comp_size;
        zs.next_out = out_buf;
        zs.avail_out = (uInt)e->uncomp_size;

        if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) {
            free(comp_buf);
            free(out_buf);
            fclose(fp);
            sc_set_err(err_buf, err_size, "inflateInit2 failed");
            return false;
        }
        int zret = inflate(&zs, Z_FINISH);
        uLong total_out = zs.total_out;
        inflateEnd(&zs);
        free(comp_buf);

        if (zret != Z_STREAM_END || total_out != e->uncomp_size) {
            free(out_buf);
            fclose(fp);
            sc_set_err(err_buf, err_size, "inflate failed or size mismatch");
            return false;
        }
#else
        free(out_buf);
        fclose(fp);
        sc_set_err(err_buf, err_size, "zlib unavailable for deflated entry");
        return false;
#endif
    }
    fclose(fp);

    /* Always verify CRC-32 against central directory */
#if defined(USE_ZLIB) && USE_ZLIB
    uLong actual_crc = crc32(0L, Z_NULL, 0);
    if (e->uncomp_size > 0)
        actual_crc = crc32(actual_crc, out_buf, (uInt)e->uncomp_size);
    if ((uint32_t)actual_crc != e->crc32_val) {
        free(out_buf);
        sc_set_err(err_buf, err_size, "CRC-32 verification failed");
        return false;
    }
#endif

    out_buf[e->uncomp_size] = '\0';
    if (out_data)
        *out_data = out_buf;
    else
        free(out_buf);
    if (out_size)
        *out_size = (size_t)e->uncomp_size;
    return true;
}

bool FS_SidecarPkg_LoadFromArchive(const char *archive_path,
                                   const char *profile_key,
                                   const char *gamedir,
                                   const char *qpath,
                                   void **out_data,
                                   size_t *out_size,
                                   char *err_buf,
                                   size_t err_size)
{
    if (out_data) *out_data = NULL;
    if (out_size) *out_size = 0;

    if (!FS_SidecarPkg_IsCanonicalProfile(profile_key)) {
        sc_set_err(err_buf, err_size, "non-canonical profile key");
        return false;
    }
    if (!gamedir || !gamedir[0] || !FS_SidecarPkg_IsAllowedQPath(qpath)) {
        sc_set_err(err_buf, err_size, "disallowed sidecar path");
        return false;
    }

    sc_zip_index_t idx;
    if (!sc_zip_parse_index(archive_path, &idx, err_buf, err_size))
        return false;

    const sc_zip_entry_t *hit = NULL;
    for (uint32_t i = 0; i < idx.count; i++) {
        const sc_zip_entry_t *e = &idx.entries[i];
        if (strcmp(e->profile, profile_key) == 0 &&
            sc_strcasecmp(e->gamedir, gamedir) == 0 &&
            sc_strcasecmp(e->qpath, qpath) == 0) {
            hit = e;
            break;
        }
    }

    bool ok = false;
    if (hit) {
        ok = sc_zip_extract_entry(archive_path, hit, out_data, out_size, err_buf, err_size);
    } else {
        sc_set_err(err_buf, err_size, "sidecar entry not found");
    }

    sc_zip_index_free(&idx);
    return ok;
}

void FS_SidecarPkg_Free(void *data)
{
    free(data);
}

#ifndef FNTECH2_SIDECAR_TEST_ONLY

static sc_zip_index_t g_sidecar_pkg;
static bool           g_sidecar_loaded;
static bool           g_sidecar_cmd_registered;

static bool sc_try_open_candidate(const char *dir)
{
    if (!dir || !dir[0])
        return false;
    char cand[MAX_OSPATH];
    if (Q_snprintf(cand, sizeof(cand), "%s/%s", dir, FNTECH2_SIDECAR_PKG_NAME) >= sizeof(cand))
        return false;
    FILE *probe = fopen(cand, "rb");
    if (!probe)
        return false;
    fclose(probe);

    char err[160] = { 0 };
    if (sc_zip_parse_index(cand, &g_sidecar_pkg, err, sizeof(err))) {
        g_sidecar_loaded = true;
        Com_Printf("Engine sidecar package: %s (%u valid entries%s)\n",
                   g_sidecar_pkg.path, g_sidecar_pkg.count,
                   g_sidecar_pkg.rejected ? ", ignored non-sidecar entries" : "");
        return true;
    }
    Com_WPrintf("Engine sidecar package rejected (%s): %s\n", cand, err);
    return false;
}

static void FS_SidecarStatus_f(void)
{
    fs_sidecar_pkg_info_t info;
    FS_SidecarPkg_GetInfo(&info);
    if (!info.loaded) {
        Com_Printf("Engine sidecar package (%s): not loaded (optional; profile=%s)\n",
                   FNTECH2_SIDECAR_PKG_NAME, info.profile_key[0] ? info.profile_key : "none");
        return;
    }
    Com_Printf("Engine sidecar package: %s\n", info.archive_path);
    Com_Printf("  Active profile : %s (%u scoped entries of %u total, %u ignored)\n",
               info.profile_key, info.profile_entries, info.total_entries, info.rejected_entries);
}

static const cmdreg_t c_sidecar[] = {
    { "sidecar_status", FS_SidecarStatus_f },
    { NULL }
};

void FS_SidecarPkg_Init(void)
{
    FS_SidecarPkg_Shutdown();

    if (!g_sidecar_cmd_registered) {
        Cmd_Register(c_sidecar);
        g_sidecar_cmd_registered = true;
    }

    const fntech2_game_profile_t *prof = Com_ActiveGameProfile();
    if (!prof || !prof->key || !FS_SidecarPkg_IsCanonicalProfile(prof->key))
        return;

    /* Probe beside executable first (standard release layout), then parent (unified win64/win32),
       then homedir/basedir/cwd fallbacks. */
    char exe_dir[MAX_OSPATH] = { 0 };
    if (Sys_GetExecutableDir(exe_dir, sizeof(exe_dir)) && exe_dir[0]) {
        if (sc_try_open_candidate(exe_dir))
            return;
        /* In unified Windows zip, fntech2.exe sits in win64/ or win32/ while fntech2-pkg.fnz sits at root */
        char parent_dir[MAX_OSPATH];
        Q_strlcpy(parent_dir, exe_dir, sizeof(parent_dir));
        size_t plen = strlen(parent_dir);
        while (plen > 0 && (parent_dir[plen - 1] == '/' || parent_dir[plen - 1] == '\\'))
            parent_dir[--plen] = '\0';
        char *sep = strrchr(parent_dir, '/');
        char *bsep = strrchr(parent_dir, '\\');
        if (bsep && (!sep || bsep > sep))
            sep = bsep;
        if (sep && sep > parent_dir) {
            *sep = '\0';
            if (sc_try_open_candidate(parent_dir))
                return;
        }
    }

    cvar_t *homedir = Cvar_FindVar("homedir");
    if (homedir && homedir->string[0] && sc_try_open_candidate(homedir->string))
        return;

    cvar_t *basedir = Cvar_FindVar("basedir");
    if (basedir && basedir->string[0] && sc_try_open_candidate(basedir->string))
        return;

    sc_try_open_candidate(".");
}

void FS_SidecarPkg_Shutdown(void)
{
    if (g_sidecar_loaded) {
        sc_zip_index_free(&g_sidecar_pkg);
        g_sidecar_loaded = false;
    }
    if (g_sidecar_cmd_registered) {
        Cmd_Deregister(c_sidecar);
        g_sidecar_cmd_registered = false;
    }
}

bool FS_SidecarPkg_LoadFile(const char *qpath, void **out_data, size_t *out_size)
{
    if (out_data) *out_data = NULL;
    if (out_size) *out_size = 0;

    if (!g_sidecar_loaded || !FS_SidecarPkg_IsAllowedQPath(qpath))
        return false;

    const fntech2_game_profile_t *prof = Com_ActiveGameProfile();
    if (!prof || !prof->key || !FS_SidecarPkg_IsCanonicalProfile(prof->key))
        return false;

    const char *gamedirs[2] = { NULL, NULL };
    int ng = 0;
    if (fs_game && fs_game->string[0])
        gamedirs[ng++] = fs_game->string;
    if (prof->base_game && prof->base_game[0] &&
        (ng == 0 || sc_strcasecmp(gamedirs[0], prof->base_game) != 0)) {
        gamedirs[ng++] = prof->base_game;
    }

    for (int g = 0; g < ng; g++) {
        for (uint32_t i = 0; i < g_sidecar_pkg.count; i++) {
            const sc_zip_entry_t *e = &g_sidecar_pkg.entries[i];
            if (strcmp(e->profile, prof->key) == 0 &&
                sc_strcasecmp(e->gamedir, gamedirs[g]) == 0 &&
                sc_strcasecmp(e->qpath, qpath) == 0) {
                char err[160] = { 0 };
                if (sc_zip_extract_entry(g_sidecar_pkg.path, e, out_data, out_size, err, sizeof(err)))
                    return true;
                Com_WPrintf("Engine sidecar extract failed (%s): %s\n", e->name, err);
                return false;
            }
        }
    }
    return false;
}

void FS_SidecarPkg_GetInfo(fs_sidecar_pkg_info_t *out)
{
    if (!out)
        return;
    memset(out, 0, sizeof(*out));
    const fntech2_game_profile_t *prof = Com_ActiveGameProfile();
    if (prof && prof->key)
        Q_strlcpy(out->profile_key, prof->key, sizeof(out->profile_key));
    if (!g_sidecar_loaded)
        return;
    out->loaded = true;
    Q_strlcpy(out->archive_path, g_sidecar_pkg.path, sizeof(out->archive_path));
    out->total_entries = g_sidecar_pkg.count;
    out->rejected_entries = g_sidecar_pkg.rejected;
    for (uint32_t i = 0; i < g_sidecar_pkg.count; i++) {
        if (strcmp(g_sidecar_pkg.entries[i].profile, out->profile_key) == 0)
            out->profile_entries++;
    }
}

#endif /* !FNTECH2_SIDECAR_TEST_ONLY */
