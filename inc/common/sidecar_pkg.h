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

#pragma once

#include "shared/shared.h"

#ifdef __cplusplus
extern "C" {
#endif

#define FNTECH2_SIDECAR_PKG_NAME        "fntech2-pkg.fnz"
#define FNTECH2_SIDECAR_MAX_ZPATH       256u
#define FNTECH2_SIDECAR_MAX_ENTRY_BYTES (16u * 1024u * 1024u)

typedef struct {
    bool        loaded;
    char        archive_path[MAX_OSPATH];
    char        profile_key[64];
    uint32_t    total_entries;
    uint32_t    profile_entries;
    uint32_t    rejected_entries;
} fs_sidecar_pkg_info_t;

/* Pure, unit-testable namespace and allowlist validators */
bool FS_SidecarPkg_IsCanonicalProfile(const char *profile_key);
bool FS_SidecarPkg_IsAllowedQPath(const char *qpath);
bool FS_SidecarPkg_ValidateMemberName(const char *member_name,
                                      char *out_profile, size_t profile_sz,
                                      char *out_gamedir, size_t gamedir_sz,
                                      char *out_qpath, size_t qpath_sz);

/* Direct archive inspection/extraction (usable standalone in unit tests) */
bool FS_SidecarPkg_LoadFromArchive(const char *archive_path,
                                   const char *profile_key,
                                   const char *gamedir,
                                   const char *qpath,
                                   void **out_data,
                                   size_t *out_size,
                                   char *err_buf,
                                   size_t err_size);

void FS_SidecarPkg_Free(void *data);

/* Engine runtime lifecycle & active-profile lookup */
void FS_SidecarPkg_Init(void);
void FS_SidecarPkg_Shutdown(void);
bool FS_SidecarPkg_LoadFile(const char *qpath, void **out_data, size_t *out_size);
void FS_SidecarPkg_GetInfo(fs_sidecar_pkg_info_t *out);

#ifdef __cplusplus
}
#endif
