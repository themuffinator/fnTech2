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

#include "server/save_kmq2.h"
#ifndef KMQ2_SAVE_NO_FS
#include "common/files.h"
#include "common/zone.h"
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#if USE_ZLIB
#include <zlib.h>
#endif

#ifdef KMQ2_SAVE_NO_FS
static void *kmq2_zip_alloc(size_t n) { return malloc(n ? n : 1); }
static void kmq2_zip_free(void *p) { free(p); }
#else
static void *kmq2_zip_alloc(size_t n) { return Z_Malloc(n ? n : 1); }
static void kmq2_zip_free(void *p) { Z_Free(p); }
#endif

#define ZIP_SIG_LOCAL       0x04034b50u
#define ZIP_SIG_CENTRAL     0x02014b50u
#define ZIP_SIG_EOCD        0x06054b50u
#define ZIP_METHOD_STORE    0u
#define ZIP_METHOD_DEFLATE  8u

static inline uint16_t rd_le16(const byte *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static inline uint32_t rd_le32(const byte *p)
{
    return (uint32_t)p[0]
         | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16)
         | ((uint32_t)p[3] << 24);
}

static inline void wr_le16(byte *p, uint16_t v)
{
    p[0] = (byte)(v & 0xffu);
    p[1] = (byte)((v >> 8) & 0xffu);
}

static inline void wr_le32(byte *p, uint32_t v)
{
    p[0] = (byte)(v & 0xffu);
    p[1] = (byte)((v >> 8) & 0xffu);
    p[2] = (byte)((v >> 16) & 0xffu);
    p[3] = (byte)((v >> 24) & 0xffu);
}

bool Kmq2Save_IsSafeEntryName(const char *name)
{
    if (!name || !name[0])
        return false;

    size_t len = strlen(name);
    if (len >= MAX_QPATH)
        return false;

    if (name[0] == '/' || name[0] == '\\')
        return false;

    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)name[i];
        if (c < 0x20u || c == 0x7fu || c == ':' || c == '\\')
            return false;
        if (c == '.' && name[i + 1] == '.') {
            bool at_start = (i == 0 || name[i - 1] == '/');
            bool at_end   = (name[i + 2] == '\0' || name[i + 2] == '/');
            if (at_start && at_end)
                return false;
        }
    }

    return true;
}

#if USE_ZLIB
static bool deflate_raw_entry(const byte *src, size_t src_len,
                              byte **out_comp, size_t *out_comp_len,
                              uint16_t *out_method)
{
    *out_comp = NULL;
    *out_comp_len = 0;
    *out_method = ZIP_METHOD_STORE;

    if (src_len == 0) {
        return true;
    }

    uLong bound = deflateBound(NULL, (uLong)src_len) + 16;
    byte *comp = (byte *)kmq2_zip_alloc((size_t)bound);
    if (!comp)
        return false;

    z_stream zs;
    memset(&zs, 0, sizeof(zs));
    if (deflateInit2(&zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK) {
        kmq2_zip_free(comp);
        return false;
    }

    zs.next_in   = (Bytef *)src;
    zs.avail_in  = (uInt)src_len;
    zs.next_out  = comp;
    zs.avail_out = (uInt)bound;

    int zret = deflate(&zs, Z_FINISH);
    size_t produced = (size_t)zs.total_out;
    deflateEnd(&zs);

    if (zret == Z_STREAM_END && produced < src_len) {
        *out_comp = comp;
        *out_comp_len = produced;
        *out_method = ZIP_METHOD_DEFLATE;
        return true;
    }

    /* Fall back to stored when incompressible or tiny. */
    kmq2_zip_free(comp);
    byte *copy = (byte *)kmq2_zip_alloc(src_len);
    if (!copy)
        return false;
    memcpy(copy, src, src_len);
    *out_comp = copy;
    *out_comp_len = src_len;
    *out_method = ZIP_METHOD_STORE;
    return true;
}

static bool inflate_raw_entry(const byte *src, size_t src_len,
                              byte *dst, size_t expected_len)
{
    if (expected_len == 0)
        return true;

    z_stream zs;
    memset(&zs, 0, sizeof(zs));
    if (inflateInit2(&zs, -MAX_WBITS) != Z_OK)
        return false;

    zs.next_in   = (Bytef *)src;
    zs.avail_in  = (uInt)src_len;
    zs.next_out  = dst;
    zs.avail_out = (uInt)expected_len;

    int zret = inflate(&zs, Z_FINISH);
    size_t produced = (size_t)zs.total_out;
    inflateEnd(&zs);

    return (zret == Z_STREAM_END && produced == expected_len);
}
#endif /* USE_ZLIB */

bool Kmq2Save_WriteZipBuffer(const kmq2_zip_entry_in_t *entries,
                             size_t num_entries,
                             byte **out_data,
                             size_t *out_size)
{
    if (out_data) *out_data = NULL;
    if (out_size) *out_size = 0;

#if !USE_ZLIB
    (void)entries;
    (void)num_entries;
    return false;
#else
    if (!out_data || !out_size || (!entries && num_entries > 0) || num_entries > KMQ2_SAVZ_MAX_ENTRIES)
        return false;

    typedef struct {
        size_t      name_len;
        uint32_t    crc;
        uint16_t    method;
        byte        *comp_data;
        size_t      comp_size;
        size_t      uncomp_size;
        uint32_t    local_offset;
    } prepared_entry_t;

    prepared_entry_t prep[KMQ2_SAVZ_MAX_ENTRIES];
    memset(prep, 0, sizeof(prep));

    size_t total_local = 0;
    size_t total_cd = 0;

    for (size_t i = 0; i < num_entries; i++) {
        if (!Kmq2Save_IsSafeEntryName(entries[i].name))
            goto fail;
        if (entries[i].size > KMQ2_SAVZ_MAX_UNCOMPRESSED)
            goto fail;
        if (entries[i].size > 0 && !entries[i].data)
            goto fail;

        prep[i].name_len = strlen(entries[i].name);
        prep[i].uncomp_size = entries[i].size;
        prep[i].crc = (uint32_t)crc32(0L, Z_NULL, 0);
        if (entries[i].size > 0)
            prep[i].crc = (uint32_t)crc32(prep[i].crc, entries[i].data, (uInt)entries[i].size);

        if (!deflate_raw_entry(entries[i].data, entries[i].size,
                               &prep[i].comp_data, &prep[i].comp_size, &prep[i].method)) {
            goto fail;
        }

        uint64_t local_add = 30ULL + (uint64_t)prep[i].name_len + (uint64_t)prep[i].comp_size;
        if (local_add > UINT32_MAX || (uint64_t)total_local > (uint64_t)UINT32_MAX - local_add)
            goto fail;
        prep[i].local_offset = (uint32_t)total_local;
        total_local += (size_t)local_add;
        uint64_t cd_add = 46ULL + (uint64_t)prep[i].name_len;
        if ((uint64_t)total_cd > (uint64_t)UINT32_MAX - cd_add)
            goto fail;
        total_cd += (size_t)cd_add;
    }

    uint64_t total_size64 = (uint64_t)total_local + (uint64_t)total_cd + 22ULL;
    if (total_size64 > (uint64_t)SIZE_MAX || total_size64 > (uint64_t)UINT32_MAX)
        goto fail;
    size_t total_size = (size_t)total_size64;
    byte *buf = (byte *)kmq2_zip_alloc(total_size);
    if (!buf)
        goto fail;

    byte *p = buf;
    for (size_t i = 0; i < num_entries; i++) {
        wr_le32(p + 0,  ZIP_SIG_LOCAL);
        wr_le16(p + 4,  20u); /* version needed */
        wr_le16(p + 6,  0u);  /* flags */
        wr_le16(p + 8,  prep[i].method);
        wr_le16(p + 10, 0u);  /* mtime */
        wr_le16(p + 12, 0u);  /* mdate */
        wr_le32(p + 14, prep[i].crc);
        wr_le32(p + 18, (uint32_t)prep[i].comp_size);
        wr_le32(p + 22, (uint32_t)prep[i].uncomp_size);
        wr_le16(p + 26, (uint16_t)prep[i].name_len);
        wr_le16(p + 28, 0u);  /* extra len */
        p += 30u;
        memcpy(p, entries[i].name, prep[i].name_len);
        p += prep[i].name_len;
        if (prep[i].comp_size > 0) {
            memcpy(p, prep[i].comp_data, prep[i].comp_size);
            p += prep[i].comp_size;
        }
    }

    uint32_t cd_offset = (uint32_t)(p - buf);
    for (size_t i = 0; i < num_entries; i++) {
        wr_le32(p + 0,  ZIP_SIG_CENTRAL);
        wr_le16(p + 4,  20u); /* version made by */
        wr_le16(p + 6,  20u); /* version needed */
        wr_le16(p + 8,  0u);  /* flags */
        wr_le16(p + 10, prep[i].method);
        wr_le16(p + 12, 0u);  /* mtime */
        wr_le16(p + 14, 0u);  /* mdate */
        wr_le32(p + 16, prep[i].crc);
        wr_le32(p + 20, (uint32_t)prep[i].comp_size);
        wr_le32(p + 24, (uint32_t)prep[i].uncomp_size);
        wr_le16(p + 28, (uint16_t)prep[i].name_len);
        wr_le16(p + 30, 0u);  /* extra len */
        wr_le16(p + 32, 0u);  /* comment len */
        wr_le16(p + 34, 0u);  /* disk start */
        wr_le16(p + 36, 0u);  /* internal attrs */
        wr_le32(p + 38, 0u);  /* external attrs */
        wr_le32(p + 42, prep[i].local_offset);
        p += 46u;
        memcpy(p, entries[i].name, prep[i].name_len);
        p += prep[i].name_len;
    }

    wr_le32(p + 0,  ZIP_SIG_EOCD);
    wr_le16(p + 4,  0u);
    wr_le16(p + 6,  0u);
    wr_le16(p + 8,  (uint16_t)num_entries);
    wr_le16(p + 10, (uint16_t)num_entries);
    wr_le32(p + 12, (uint32_t)total_cd);
    wr_le32(p + 16, cd_offset);
    wr_le16(p + 20, 0u);

    for (size_t i = 0; i < num_entries; i++)
        kmq2_zip_free(prep[i].comp_data);

    *out_data = buf;
    *out_size = total_size;
    return true;

fail:
    for (size_t i = 0; i < num_entries; i++)
        kmq2_zip_free(prep[i].comp_data);
    return false;
#endif
}

static bool find_eocd(const byte *zip_data, size_t zip_size,
                      uint16_t *out_count, uint32_t *out_cd_size, uint32_t *out_cd_offset)
{
    if (!zip_data || zip_size < 22u)
        return false;

    size_t max_comment = zip_size - 22u;
    if (max_comment > 65535u)
        max_comment = 65535u;

    for (size_t back = 0; back <= max_comment; back++) {
        size_t pos = zip_size - 22u - back;
        if (rd_le32(zip_data + pos) != ZIP_SIG_EOCD)
            continue;

        uint16_t comment_len = rd_le16(zip_data + pos + 20);
        if (pos + 22u + comment_len != zip_size)
            continue;

        uint16_t disk_no = rd_le16(zip_data + pos + 4);
        uint16_t cd_disk = rd_le16(zip_data + pos + 6);
        uint16_t count_disk = rd_le16(zip_data + pos + 8);
        uint16_t count_total = rd_le16(zip_data + pos + 10);
        uint32_t cd_size = rd_le32(zip_data + pos + 12);
        uint32_t cd_offset = rd_le32(zip_data + pos + 16);

        if (disk_no != 0 || cd_disk != 0 || count_disk != count_total)
            return false;
        if (count_total > KMQ2_SAVZ_MAX_ENTRIES)
            return false;
        if ((uint64_t)cd_offset + (uint64_t)cd_size > pos)
            return false;

        *out_count = count_total;
        *out_cd_size = cd_size;
        *out_cd_offset = cd_offset;
        return true;
    }

    return false;
}

bool Kmq2Save_ReadZipEntryFromBuffer(const byte *zip_data,
                                     size_t zip_size,
                                     const char *entry_name,
                                     byte **out_data,
                                     size_t *out_size)
{
    if (out_data) *out_data = NULL;
    if (out_size) *out_size = 0;

#if !USE_ZLIB
    (void)zip_data;
    (void)zip_size;
    (void)entry_name;
    return false;
#else
    if (!zip_data || !out_data || !out_size || !Kmq2Save_IsSafeEntryName(entry_name))
        return false;

    uint16_t num_entries = 0;
    uint32_t cd_size = 0;
    uint32_t cd_offset = 0;
    if (!find_eocd(zip_data, zip_size, &num_entries, &cd_size, &cd_offset))
        return false;

    size_t pos = cd_offset;
    size_t cd_end = (size_t)cd_offset + (size_t)cd_size;

    for (uint16_t i = 0; i < num_entries; i++) {
        if (pos + 46u > cd_end)
            return false;
        if (rd_le32(zip_data + pos) != ZIP_SIG_CENTRAL)
            return false;

        uint16_t flags       = rd_le16(zip_data + pos + 8);
        uint16_t method      = rd_le16(zip_data + pos + 10);
        uint32_t expected_crc = rd_le32(zip_data + pos + 16);
        uint32_t comp_size   = rd_le32(zip_data + pos + 20);
        uint32_t uncomp_size = rd_le32(zip_data + pos + 24);
        uint16_t name_len    = rd_le16(zip_data + pos + 28);
        uint16_t extra_len   = rd_le16(zip_data + pos + 30);
        uint16_t comment_len = rd_le16(zip_data + pos + 32);
        uint32_t local_off   = rd_le32(zip_data + pos + 42);

        size_t next_pos = pos + 46u + name_len + extra_len + comment_len;
        if (next_pos > cd_end)
            return false;

        char name_buf[MAX_QPATH];
        if (name_len == 0 || name_len >= sizeof(name_buf)) {
            pos = next_pos;
            continue;
        }
        if (memchr(zip_data + pos + 46u, '\0', name_len) != NULL)
            return false;
        memcpy(name_buf, zip_data + pos + 46u, name_len);
        name_buf[name_len] = '\0';

        if (!Kmq2Save_IsSafeEntryName(name_buf))
            return false;

        if (!Q_stricmp(name_buf, entry_name)) {
            if (flags & 0x0001u) /* encrypted entry rejected */
                return false;
            if (uncomp_size > KMQ2_SAVZ_MAX_UNCOMPRESSED)
                return false;
            if (method != ZIP_METHOD_STORE && method != ZIP_METHOD_DEFLATE)
                return false;
            if ((uint64_t)local_off + 30u > zip_size)
                return false;

            const byte *lh = zip_data + local_off;
            if (rd_le32(lh) != ZIP_SIG_LOCAL)
                return false;

            uint16_t lh_name_len  = rd_le16(lh + 26);
            uint16_t lh_extra_len = rd_le16(lh + 28);
            uint64_t data_off = (uint64_t)local_off + 30u + lh_name_len + lh_extra_len;
            if (data_off + comp_size > zip_size)
                return false;

            const byte *comp_ptr = zip_data + data_off;
            /* Always NUL-terminate one byte past uncomp_size for text/base85 callers */
            byte *uncomp = (byte *)kmq2_zip_alloc((size_t)uncomp_size + 1u);
            if (!uncomp)
                return false;

            bool ok = false;
            if (method == ZIP_METHOD_STORE) {
                if (comp_size == uncomp_size) {
                    if (uncomp_size > 0)
                        memcpy(uncomp, comp_ptr, uncomp_size);
                    ok = true;
                }
            } else {
                ok = inflate_raw_entry(comp_ptr, comp_size, uncomp, uncomp_size);
            }

            if (!ok) {
                kmq2_zip_free(uncomp);
                return false;
            }

            uint32_t actual_crc = (uint32_t)crc32(0L, Z_NULL, 0);
            if (uncomp_size > 0)
                actual_crc = (uint32_t)crc32(actual_crc, uncomp, (uInt)uncomp_size);
            if (actual_crc != expected_crc) {
                kmq2_zip_free(uncomp);
                return false;
            }

            uncomp[uncomp_size] = '\0';
            *out_data = uncomp;
            *out_size = uncomp_size;
            return true;
        }

        pos = next_pos;
    }

    return false;
#endif
}

static bool read_os_file_all(const char *path, byte **out_data, size_t *out_size)
{
    *out_data = NULL;
    *out_size = 0;

    if (!path || !path[0])
        return false;

    FILE *fp = fopen(path, "rb");
    if (!fp)
        return false;

    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return false;
    }
    long fsize = ftell(fp);
    if (fsize < 0 || (uint64_t)fsize > KMQ2_SAVZ_MAX_UNCOMPRESSED) {
        fclose(fp);
        return false;
    }
    if (fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        return false;
    }

    byte *buf = (byte *)kmq2_zip_alloc((size_t)fsize + 1u);
    if (!buf) {
        fclose(fp);
        return false;
    }

    if (fsize > 0 && fread(buf, 1, (size_t)fsize, fp) != (size_t)fsize) {
        fclose(fp);
        kmq2_zip_free(buf);
        return false;
    }
    fclose(fp);

    buf[fsize] = '\0';
    *out_data = buf;
    *out_size = (size_t)fsize;
    return true;
}

bool Kmq2Save_ReadZipEntryFromOSFile(const char *os_zip_path,
                                     const char *entry_name,
                                     byte **out_data,
                                     size_t *out_size)
{
    byte *raw = NULL;
    size_t raw_size = 0;
    if (!read_os_file_all(os_zip_path, &raw, &raw_size))
        return false;

    bool ok = Kmq2Save_ReadZipEntryFromBuffer(raw, raw_size, entry_name, out_data, out_size);
    kmq2_zip_free(raw);
    return ok;
}

bool Kmq2Save_UpsertZipEntryToOSFile(const char *os_zip_path,
                                     const char *entry_name,
                                     const byte *entry_data,
                                     size_t entry_size)
{
#if !USE_ZLIB
    (void)os_zip_path;
    (void)entry_name;
    (void)entry_data;
    (void)entry_size;
    return false;
#else
    if (!os_zip_path || !os_zip_path[0] || !Kmq2Save_IsSafeEntryName(entry_name))
        return false;
    if (entry_size > KMQ2_SAVZ_MAX_UNCOMPRESSED)
        return false;

    kmq2_zip_entry_in_t entries[KMQ2_SAVZ_MAX_ENTRIES];
    char names[KMQ2_SAVZ_MAX_ENTRIES][MAX_QPATH];
    byte *owned_bufs[KMQ2_SAVZ_MAX_ENTRIES];
    size_t count = 0;
    memset(owned_bufs, 0, sizeof(owned_bufs));

    /* Preserve any existing valid entries other than entry_name */
    byte *existing = NULL;
    size_t existing_size = 0;
    if (read_os_file_all(os_zip_path, &existing, &existing_size)) {
        uint16_t num_entries = 0;
        uint32_t cd_size = 0;
        uint32_t cd_offset = 0;
        if (find_eocd(existing, existing_size, &num_entries, &cd_size, &cd_offset)) {
            size_t pos = cd_offset;
            size_t cd_end = (size_t)cd_offset + (size_t)cd_size;
            for (uint16_t i = 0; i < num_entries; i++) {
                if (pos + 46u > cd_end || rd_le32(existing + pos) != ZIP_SIG_CENTRAL)
                    break;
                uint16_t name_len    = rd_le16(existing + pos + 28);
                uint16_t extra_len   = rd_le16(existing + pos + 30);
                uint16_t comment_len = rd_le16(existing + pos + 32);
                size_t next_pos = pos + 46u + name_len + extra_len + comment_len;
                if (next_pos > cd_end)
                    break;
                if (name_len > 0 && name_len < MAX_QPATH &&
                    memchr(existing + pos + 46u, '\0', name_len) == NULL) {
                    char nm[MAX_QPATH];
                    memcpy(nm, existing + pos + 46u, name_len);
                    nm[name_len] = '\0';
                    if (Kmq2Save_IsSafeEntryName(nm) && Q_stricmp(nm, entry_name) != 0) {
                        if (count + 1 >= KMQ2_SAVZ_MAX_ENTRIES) {
                            for (size_t k = 0; k < count; k++)
                                kmq2_zip_free(owned_bufs[k]);
                            kmq2_zip_free(existing);
                            return false;
                        }
                        byte *d = NULL;
                        size_t dsz = 0;
                        if (Kmq2Save_ReadZipEntryFromBuffer(existing, existing_size, nm, &d, &dsz)) {
                            Q_strlcpy(names[count], nm, sizeof(names[count]));
                            owned_bufs[count] = d;
                            entries[count].name = names[count];
                            entries[count].data = d;
                            entries[count].size = dsz;
                            count++;
                        }
                    }
                }
                pos = next_pos;
            }
        }
        kmq2_zip_free(existing);
    }

    Q_strlcpy(names[count], entry_name, sizeof(names[count]));
    entries[count].name = names[count];
    entries[count].data = entry_data;
    entries[count].size = entry_size;
    count++;

    byte *zip_out = NULL;
    size_t zip_out_size = 0;
    bool ok = Kmq2Save_WriteZipBuffer(entries, count, &zip_out, &zip_out_size);
    for (size_t i = 0; i < count; i++)
        kmq2_zip_free(owned_bufs[i]);

    if (!ok)
        return false;

    char tmp_path[MAX_OSPATH];
    if (Q_snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", os_zip_path) >= sizeof(tmp_path)) {
        kmq2_zip_free(zip_out);
        return false;
    }

    FILE *fp = fopen(tmp_path, "wb");
    if (!fp) {
        kmq2_zip_free(zip_out);
        return false;
    }

    bool write_ok = (fwrite(zip_out, 1, zip_out_size, fp) == zip_out_size) && (fflush(fp) == 0);
    if (fclose(fp) != 0)
        write_ok = false;
    kmq2_zip_free(zip_out);

    if (!write_ok) {
        remove(tmp_path);
        return false;
    }

#ifdef _WIN32
    if (!MoveFileExA(tmp_path, os_zip_path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        remove(tmp_path);
        return false;
    }
#else
    if (rename(tmp_path, os_zip_path) != 0) {
        remove(tmp_path);
        return false;
    }
#endif
    return true;
#endif
}

#ifndef KMQ2_SAVE_NO_FS
int Kmq2Save_WriteSavzVfs(const char *vfs_zip_path,
                          const char *mapname,
                          const byte *sv2_data,
                          size_t sv2_size,
                          const byte *sav_data,
                          size_t sav_size)
{
    if (!vfs_zip_path || !vfs_zip_path[0] || !mapname || !mapname[0])
        return -1;

    char sv2_name[MAX_QPATH];
    char sav_name[MAX_QPATH];
    if (Q_snprintf(sv2_name, sizeof(sv2_name), "%s.sv2", mapname) >= sizeof(sv2_name) ||
        Q_snprintf(sav_name, sizeof(sav_name), "%s.sav", mapname) >= sizeof(sav_name))
        return -1;

    kmq2_zip_entry_in_t entries[2] = {
        { .name = sv2_name, .data = sv2_data, .size = sv2_size },
        { .name = sav_name, .data = sav_data, .size = sav_size },
    };

    byte *zip_buf = NULL;
    size_t zip_size = 0;
    if (!Kmq2Save_WriteZipBuffer(entries, 2, &zip_buf, &zip_size))
        return -1;

    int ret = FS_WriteFileAtomic(vfs_zip_path, zip_buf, zip_size);
    Z_Free(zip_buf);
    return (ret < 0) ? -1 : 0;
}

bool Kmq2Save_ReadSavzEntryVfs(const char *vfs_zip_path,
                               const char *entry_name,
                               unsigned fs_flags,
                               byte **out_data,
                               size_t *out_size)
{
    if (out_data) *out_data = NULL;
    if (out_size) *out_size = 0;

    if (!vfs_zip_path || !vfs_zip_path[0] || !entry_name || !entry_name[0])
        return false;

    void *raw = NULL;
    int len = FS_LoadFileEx(vfs_zip_path, &raw, fs_flags, TAG_SERVER);
    if (len <= 0 || !raw) {
        if (raw)
            FS_FreeFile(raw);
        return false;
    }

    bool ok = Kmq2Save_ReadZipEntryFromBuffer((const byte *)raw, (size_t)len,
                                              entry_name, out_data, out_size);
    FS_FreeFile(raw);
    return ok;
}
#endif
