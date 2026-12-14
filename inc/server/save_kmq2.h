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
 * Bounds-checked zlib ZIP (.savz) reader/writer for KMQuake2 0.20u8+
 * compressed level savegames (<map>.savz containing <map>.sv2 and <map>.sav)
 * and KMQuake2 game_import_t::OpenCompressedFile().
 */

#pragma once

#include "shared/shared.h"

#ifdef __cplusplus
extern "C" {
#endif

#define KMQ2_SAVZ_MAX_ENTRIES       64u
#define KMQ2_SAVZ_MAX_UNCOMPRESSED  (64u * 1024u * 1024u)

typedef struct {
    const char  *name;
    const byte  *data;
    size_t      size;
} kmq2_zip_entry_in_t;

bool Kmq2Save_IsSafeEntryName(const char *name);

/* Pure in-memory ZIP encode/decode (caller frees *out_data with Z_Free or free
 * depending on KMQ2_SAVE_NO_FS). */
bool Kmq2Save_WriteZipBuffer(const kmq2_zip_entry_in_t *entries,
                             size_t num_entries,
                             byte **out_data,
                             size_t *out_size);

bool Kmq2Save_ReadZipEntryFromBuffer(const byte *zip_data,
                                     size_t zip_size,
                                     const char *entry_name,
                                     byte **out_data,
                                     size_t *out_size);

/* OS-path helpers for OpenCompressedFile() and standalone unit tests. */
bool Kmq2Save_ReadZipEntryFromOSFile(const char *os_zip_path,
                                     const char *entry_name,
                                     byte **out_data,
                                     size_t *out_size);

bool Kmq2Save_UpsertZipEntryToOSFile(const char *os_zip_path,
                                     const char *entry_name,
                                     const byte *entry_data,
                                     size_t entry_size);

#ifndef KMQ2_SAVE_NO_FS
/* VFS helpers for server savegame read/write (save/.current/<map>.savz). */
int Kmq2Save_WriteSavzVfs(const char *vfs_zip_path,
                          const char *mapname,
                          const byte *sv2_data,
                          size_t sv2_size,
                          const byte *sav_data,
                          size_t sav_size);

bool Kmq2Save_ReadSavzEntryVfs(const char *vfs_zip_path,
                               const char *entry_name,
                               unsigned fs_flags,
                               byte **out_data,
                               size_t *out_size);
#endif

#ifdef __cplusplus
}
#endif
