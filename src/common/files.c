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

#include "shared/shared.h"
#include "shared/list.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/error.h"
#include "common/files.h"
#include "common/sidecar_pkg.h"
#include "common/storage.h"
#include "common/fs_index.h"
#include "common/game_manager.h"
#if USE_REF
#include "renderer/load_profiler.h"
#include "renderer/tex_lru.h"
#endif
#include "common/prompt.h"
#include "common/intreadwrite.h"
#include "common/mapdb.h"
#include "common/q2_expansions.h"
#include "common/steam.h"
#include "system/system.h"
#include "client/client.h"
#if USE_CLIENT
#include "client/keys.h"
#include "client/mod_config.h"
#endif
#include "server/server.h"
#include "format/pak.h"
#include "format/sin.h"
#include "format/daikatana.h"
#include "format/anachronox.h"
#include "q1/q1_server.h"

#include <fcntl.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dirent.h>
#endif

#if USE_ZLIB
#include <zlib.h>
#endif

#include "common/loc.h"

/*
=============================================================================

QUAKE FILESYSTEM

- transparently merged from several sources
- relative to the single virtual root
- case insensitive at pakfiles level,
  but may be case sensitive at host OS level
- uses / as path separators internally

=============================================================================
*/

// built-in file table; these files are
// baked into the executable as a "fake pak" of sorts.
// it's always at the bottom of the path search list.
typedef struct {
    const char      *name;
    const char      *data;
    const size_t    *length_ptr;
} builtin_file_t;

#define FORWARD_EMBEDDED_FILE(n) \
    extern const char res_##n[]; \
    extern const size_t res_##n##_size;

FORWARD_EMBEDDED_FILE(q2pro_menu);

static const builtin_file_t builtin_files[] = {
#if USE_CLIENT
    { APPLICATION ".menu", res_q2pro_menu, &res_q2pro_menu_size },
    { "q2repro.menu", res_q2pro_menu, &res_q2pro_menu_size },
#endif
    { NULL }
};

#define MAX_FILE_HANDLES    1024

#if USE_ZLIB
#define ZIP_BUFSIZE     (1 << 18)   // inflate in blocks of 256k
#define ZIP_MAXFILES    (1 << 20)   // 1 million files

#define ZIP_SIZELOCALHEADER         30
#define ZIP_SIZECENTRALHEADER       22
#define ZIP_SIZECENTRALDIRITEM      46
#define ZIP_SIZECENTRALLOCATOR64    20
#define ZIP_SIZECENTRALHEADER64     56

#define ZIP_LOCALHEADERMAGIC    0x04034b50
#define ZIP_CENTRALHEADERMAGIC  0x02014b50
#define ZIP_ENDHEADERMAGIC      0x06054b50
#define ZIP_ENDHEADER64MAGIC    0x06064b50
#define ZIP_LOCATOR64MAGIC      0x07064b50
#endif

#if USE_DEBUG
#define FS_DPrintf(...) \
    do { if (fs_debug && fs_debug->integer) \
        Com_LPrintf(PRINT_DEVELOPER, __VA_ARGS__); } while (0)
#else
#define FS_DPrintf(...)
#endif

#define FS_ERR_READ(fp) \
    (ferror(fp) ? Q_ERR_FAILURE : Q_ERR_UNEXPECTED_EOF)

#define FOR_EACH_SYMLINK(link, list) \
    LIST_FOR_EACH(symlink_t, link, list, entry)

#define FOR_EACH_SYMLINK_SAFE(link, next, list) \
    LIST_FOR_EACH_SAFE(symlink_t, link, next, list, entry)

#define IS_UNIQUE(file) \
    q_unlikely(!((file)->mode & FS_FLAG_LOADFILE))

//
// in memory
//

typedef enum {
    FS_FREE,
    FS_REAL,
    FS_PAK,
    FS_DKMEM,
    FS_ADAT,
    FS_BUILTIN,
#if USE_ZLIB
    FS_ZIP,
    FS_GZ,
#endif
    FS_BAD
} filetype_t;

#if USE_ZLIB
typedef struct {
    z_stream    stream;
    int64_t     rest_in;
    byte        buffer[ZIP_BUFSIZE];
} zipstream_t;
#endif

#define PACKFILE_FLAG_COHERENT      (1u << 0)
#define PACKFILE_FLAG_DK_COMP       (1u << 1)
#define PACKFILE_FLAG_ADAT_COMP     (1u << 2)

typedef struct packfile_s {
    int64_t     filepos;    // immutable data offset (or ZIP local header offset)
    int64_t     filelen;
    int64_t     complen;    // compressed length (ZIP, Daikatana, or ADAT)
    uint32_t    nameofs;
    uint32_t    namehash;   // full 32-bit case-insensitive hash
    uint32_t    data_ofs;   // ZIP local header size once coherent_state == 1
    volatile long coherent_state; // atomic acquire/release flag for ZIP data_ofs
    uint16_t    compmtd;    // ZIP compression method, 0 (stored) or Z_DEFLATED
    uint8_t     flags;      // PACKFILE_FLAG_*
    uint8_t     namelen;
    struct packfile_s *hash_next;
} packfile_t;

#define FS_PARALLEL_POOL_SLOTS 16

typedef struct {
    uint32_t    hash;
    uint32_t    nameofs;
    uint32_t    ext_mask;
    uint16_t    stem_len;
    uint8_t     occupied;
} pack_stem_slot_t;

typedef struct {
    filetype_t  type;       // FS_PAK, FS_ZIP or FS_BUILTIN
    unsigned    refcount;   // for tracking pack users
    FILE        *fp;
    unsigned    num_files;
    unsigned    hash_size;
    packfile_t  *files;
    packfile_t  **file_hash;
    pack_stem_slot_t *stem_slots;
    unsigned    stem_cap;
    uint32_t    all_ext_mask;
    char        *names;
    FILE        *worker_fps[FS_PARALLEL_POOL_SLOTS];
    volatile long worker_fp_busy[FS_PARALLEL_POOL_SLOTS];
    char        filename[];
} pack_t;

typedef struct searchpath_s {
    struct searchpath_s *next;
    pack_t      *pack;        // only one of filename / pack will be used
    fs_dir_index_t *dir_index; // PERF-11: O(1) loose-directory lookup index
    bool        dir_index_dirty;
    unsigned    mode;
    char        filename[];
} searchpath_t;

typedef struct {
    filetype_t  type;
    unsigned    mode;
    FILE        *fp;
#if USE_ZLIB
    void        *zfp;       // gzFile for FS_GZ or zipstream_t for FS_ZIP
#endif
    packfile_t  *entry;     // pack entry this handle is tied to
    pack_t      *pack;      // points to the pack entry is from
    byte        *dk_buf;    // lazily decompressed buffer for FS_DKMEM
    byte        *adat_buf;  // lazily decompressed buffer for FS_ADAT
    int         error;      // stream error indicator from read/write operation
    int64_t     position;   // reading position for FS_PAK/FS_ZIP/FS_BUILTIN
    int64_t     length;     // total cached file length
} file_t;

typedef struct {
    list_t      entry;
    unsigned    targlen;
    unsigned    namelen;
    char        *target;
    char        name[];
} symlink_t;

// these point to user home directory
char                fs_gamedir[MAX_OSPATH];
//static char       fs_basedir[MAX_OSPATH];

static searchpath_t *fs_searchpaths;
static searchpath_t *fs_base_searchpaths;

static list_t       fs_hard_links;
static list_t       fs_soft_links;

static file_t       fs_files[MAX_FILE_HANDLES];
static int          fs_num_files;

static bool         fs_non_uniq_open;
static uint64_t     fs_generation = 1;

uint64_t FS_GetGeneration(void)
{
    return fs_generation;
}

#if USE_DEBUG
static unsigned     fs_count_read;
static unsigned     fs_count_open;
static unsigned     fs_count_strcmp;
static unsigned     fs_count_strlwr;
#define FS_COUNT_READ       fs_count_read++
#define FS_COUNT_OPEN       fs_count_open++
#define FS_COUNT_STRCMP     fs_count_strcmp++
#define FS_COUNT_STRLWR     fs_count_strlwr++
#else
#define FS_COUNT_READ       (void)0
#define FS_COUNT_OPEN       (void)0
#define FS_COUNT_STRCMP     (void)0
#define FS_COUNT_STRLWR     (void)0
#endif

static cvar_t       *fs_autoexec;
static cvar_t       *fs_portable;
static cvar_t       *fs_dir_index;
static cvar_t       *fs_allow_pk3;
static cvar_t       *fs_basegame;
static cvar_t       *fs_basegame2;
static cvar_t       *fs_basegame3;
static cvar_t       *fs_parallel_io;

#if USE_DEBUG
static cvar_t       *fs_debug;
#endif

cvar_t              *fs_game;

#if USE_ZLIB
// local stream used for all file loads
static zipstream_t  fs_zipstream;

static void open_zip_file(file_t *file);
static void close_zip_file(file_t *file);
static int read_zip_file(file_t *file, void *buf, size_t len);
static int seek_zip_file(file_t *file, int64_t offset, int whence);
#endif

// for tracking users of pack_t instance
// allows FS to be restarted while reading something from pack
static pack_t *pack_get(pack_t *pack);
static void pack_put(pack_t *pack);

/*

All of Quake's data access is through a hierchal file system,
but the contents of the file system can be transparently merged from several sources.

The "base directory" is the path to the directory holding all game directories.
The base directory is only used during filesystem initialization.

The "game directory" is the first tree on the search path and directory that
all generated files (savegames, screenshots, demos, config files) will be saved to.

*/

#ifdef _WIN32
char *FS_ReplaceSeparators(char *s, int separator)
{
    char *p;

    p = s;
    while (*p) {
        if (*p == '/' || *p == '\\') {
            *p = separator;
        }
        p++;
    }

    return s;
}
#endif

static inline bool fs_try_acquire_slot(volatile long *busy)
{
#if defined(_MSC_VER)
    return InterlockedCompareExchange(busy, 1, 0) == 0;
#else
    return __sync_bool_compare_and_swap(busy, 0, 1);
#endif
}

static inline void fs_release_slot(volatile long *busy)
{
#if defined(_MSC_VER)
    InterlockedExchange(busy, 0);
#else
    __sync_lock_release(busy);
#endif
}

static inline long fs_atomic_load_acquire(const volatile long *ptr)
{
#if defined(_MSC_VER)
    return InterlockedCompareExchange((volatile long *)ptr, 0, 0);
#else
    return __atomic_load_n(ptr, __ATOMIC_ACQUIRE);
#endif
}

static inline void fs_atomic_store_release(volatile long *ptr, long val)
{
#if defined(_MSC_VER)
    InterlockedExchange(ptr, val);
#else
    __atomic_store_n(ptr, val, __ATOMIC_RELEASE);
#endif
}

static inline int64_t packfile_data_pos(const packfile_t *entry)
{
    long ofs = fs_atomic_load_acquire(&entry->coherent_state);
    return entry->filepos + (ofs > 0 ? (int64_t)ofs : 0);
}

#if USE_ZLIB
typedef struct {
    z_stream        stream;
    bool            initialized;
    volatile long   busy;
} fs_parallel_zstream_t;

static fs_parallel_zstream_t fs_parallel_zstreams[FS_PARALLEL_POOL_SLOTS];

static int fs_acquire_parallel_zstream(z_stream **out_zs)
{
    for (int i = 0; i < FS_PARALLEL_POOL_SLOTS; i++) {
        if (fs_try_acquire_slot(&fs_parallel_zstreams[i].busy)) {
            if (!fs_parallel_zstreams[i].initialized) {
                memset(&fs_parallel_zstreams[i].stream, 0, sizeof(z_stream));
                if (inflateInit2(&fs_parallel_zstreams[i].stream, -MAX_WBITS) != Z_OK) {
                    fs_release_slot(&fs_parallel_zstreams[i].busy);
                    return -1;
                }
                fs_parallel_zstreams[i].initialized = true;
            } else {
                inflateReset(&fs_parallel_zstreams[i].stream);
            }
            *out_zs = &fs_parallel_zstreams[i].stream;
            return i;
        }
    }
    return -1;
}

static void fs_release_parallel_zstream(int slot)
{
    if (slot >= 0 && slot < FS_PARALLEL_POOL_SLOTS) {
        fs_release_slot(&fs_parallel_zstreams[slot].busy);
    }
}

static void fs_shutdown_parallel_zstreams(void)
{
    for (int i = 0; i < FS_PARALLEL_POOL_SLOTS; i++) {
        if (fs_parallel_zstreams[i].initialized) {
            inflateEnd(&fs_parallel_zstreams[i].stream);
            fs_parallel_zstreams[i].initialized = false;
        }
        fs_parallel_zstreams[i].busy = 0;
    }
}
#endif

static inline bool validate_char(int c)
{
    unsigned char uc = (unsigned char)c;
    if (uc < 0x20u || uc >= 0x7fu)
        return false;

#ifdef _WIN32
    static const uint8_t win_invalid[128] = {
        ['<'] = 1, ['>'] = 1, [':'] = 1, ['"'] = 1,
        ['|'] = 1, ['?'] = 1, ['*'] = 1
    };
    if (win_invalid[uc])
        return false;
#endif

    return true;
}

/*
================
FS_ValidatePath

Checks for bad (OS specific) and mixed case characters in path.
================
*/
path_valid_t FS_ValidatePath(const char *s)
{
    path_valid_t res = PATH_VALID;

    if (!*s)
        return PATH_INVALID;

    do {
        if (!validate_char(*s))
            return PATH_INVALID;

        if (Q_isupper(*s))
            res = PATH_MIXED_CASE;
    } while (*++s);

    return res;
}

void FS_CleanupPath(char *s)
{
    for (; *s; s++) {
        if (!validate_char(*s))
            *s = '_';
    }
}

/*
================
FS_NormalizePathBuffer

Simplifies the path, converting backslashes to slashes and removing ./ and ../
components, as well as duplicated slashes. Any leading/trailing slashes are
also stripped. Return value == size signifies overflow.

May operate in place if in == out.

    ///foo       -> foo
    foo/         -> foo
    foo\bar      -> foo/bar
    foo/..       -> <empty>
    foo/../bar   -> bar
    foo/./bar    -> foo/bar
    foo//bar     -> foo/bar
    ./foo        -> foo
================
*/
size_t FS_NormalizePathBuffer(char *out, const char *in, size_t size)
{
    char *start = out;
    uint32_t pre = '/';

    if (!size)
        return 0;

    while (1) {
        int c = *in++;

        if (c == '/' || c == '\\' || c == 0) {
            if ((pre & 0xffffff) == (('/' << 16) | ('.' << 8) | '.')) {
                if (out < start + 4) {
                    // can't go past root
                    out = start;
                    if (c == 0)
                        break;
                } else {
                    out -= 4;
                    while (out > start && *out != '/')
                        out--;
                    if (c == 0)
                        break;
                    if (out > start)
                        // keep the slash
                        out++;
                }
                pre = '/';
                continue;
            }

            if ((pre & 0xffff) == (('/' << 8) | '.')) {
                // eat the dot
                out--;
                if (c == 0) {
                    if (out > start)
                        // eat the slash
                        out--;
                    break;
                }
                pre = '/';
                continue;
            }

            if ((pre & 0xff) == '/') {
                if (c == 0) {
                    if (out > start)
                        // eat the slash
                        out--;
                    break;
                }
                continue;
            }

            if (c == 0)
                break;
            c = '/';
        }

        if (out - start == size - 1) {
            *out = 0;
            return size;
        }

        pre = (pre << 8) | c;
        *out++ = c;
    }

    *out = 0;
    return out - start;
}

// =============================================================================

static file_t *alloc_handle(qhandle_t *f)
{
    file_t *file;
    int i;

    for (i = 0, file = fs_files; i < fs_num_files; i++, file++)
        if (file->type == FS_FREE)
            break;

    if (i == fs_num_files) {
        if (fs_num_files == MAX_FILE_HANDLES)
            return NULL;
        fs_num_files++;
    }

    *f = i + 1;
    return file;
}

static file_t *file_for_handle(qhandle_t f)
{
    file_t *file;

    if (f < 1 || f > fs_num_files)
        return NULL;

    file = &fs_files[f - 1];
    if (file->type == FS_FREE)
        return NULL;

    return file;
}

// expects a buffer of at least MAX_OSPATH bytes!
static symlink_t *expand_links(const list_t *list, char *buffer, size_t *len_p)
{
    symlink_t   *link;
    size_t      namelen = *len_p;

    FOR_EACH_SYMLINK(link, list) {
        if (link->namelen > namelen) {
            continue;
        }
        if (!FS_pathcmpn(buffer, link->name, link->namelen)) {
            size_t newlen = namelen - link->namelen + link->targlen;

            if (newlen < MAX_OSPATH) {
                memmove(buffer + link->targlen, buffer + link->namelen,
                        namelen - link->namelen + 1);
                memcpy(buffer, link->target, link->targlen);
            }

            *len_p = newlen;
            return link;
        }
    }

    return NULL;
}

/*
================
FS_Length
================
*/
int64_t FS_Length(qhandle_t f)
{
    file_t *file = file_for_handle(f);

    if (!file)
        return Q_ERR(EBADF);

    if ((file->mode & FS_MODE_MASK) != FS_MODE_READ)
        return Q_ERR(EBADF);

    return file->length;
}

/*
============
FS_Tell
============
*/
int64_t FS_Tell(qhandle_t f)
{
    file_t *file = file_for_handle(f);
    int64_t ret;

    if (!file)
        return Q_ERR(EBADF);

    switch (file->type) {
    case FS_REAL:
        ret = os_ftell(file->fp);
        if (ret == -1) {
            return Q_ERRNO;
        }
        return ret;
    case FS_PAK:
    case FS_DKMEM:
    case FS_ADAT:
    case FS_BUILTIN:
        return file->position;
#if USE_ZLIB
    case FS_ZIP:
        return file->position;
    case FS_GZ:
        ret = gztell(file->zfp);
        if (ret == -1) {
            return Q_ERR_LIBRARY_ERROR;
        }
        return ret;
#endif
    default:
        Q_assert(!"bad file type");
        return 0;
    }
}

static int64_t get_seek_offset(const file_t *file, int64_t offset, int whence)
{
    switch (whence) {
    case SEEK_SET:
        if (offset < 0)
            return Q_ERR(EINVAL);
        return min(offset, file->length);
    case SEEK_CUR:
        if (offset < -file->position)
            return Q_ERR(EINVAL);
        return file->position + min(offset, file->length - file->position);
    case SEEK_END:
        if (offset < -file->length)
            return Q_ERR(EINVAL);
        return (offset >= 0) ? file->length : (file->length + offset);
    }

    return Q_ERR(EINVAL);
}

static int seek_pak_file(file_t *file, int64_t offset, int whence)
{
    packfile_t *entry = file->entry;

    offset = get_seek_offset(file, offset, whence);
    if (offset < 0)
        return offset;

    int64_t base_pos = packfile_data_pos(entry);
    if (base_pos > INT64_MAX - offset)
        return Q_ERR(EOVERFLOW);

    if (os_fseek(file->fp, base_pos + offset, SEEK_SET))
        return Q_ERRNO;

    file->position = offset;
    return Q_ERR_SUCCESS;
}

static int seek_builtin_file(file_t *file, int64_t offset, int whence)
{
    offset = get_seek_offset(file, offset, whence);
    if (offset < 0)
        return offset;

    file->position = offset;
    return Q_ERR_SUCCESS;
}


/*
============
FS_Seek

Seeks to an absolute position within the file.
============
*/
int FS_Seek(qhandle_t f, int64_t offset, int whence)
{
    file_t *file = file_for_handle(f);

    if (!file)
        return Q_ERR(EBADF);

    switch (file->type) {
    case FS_REAL:
        if (os_fseek(file->fp, offset, whence)) {
            return Q_ERRNO;
        }
        return Q_ERR_SUCCESS;
    case FS_PAK:
        return seek_pak_file(file, offset, whence);
    case FS_DKMEM:
    case FS_ADAT:
    case FS_BUILTIN:
        return seek_builtin_file(file, offset, whence);
#if USE_ZLIB
    case FS_ZIP:
        return seek_zip_file(file, offset, whence);
    case FS_GZ:
        if (gzseek(file->zfp, offset, whence) == -1) {
            return Q_ERR_LIBRARY_ERROR;
        }
        return Q_ERR_SUCCESS;
#endif
    default:
        Q_assert(!"bad file type");
        return 0;
    }
}

/*
============
FS_CreatePath

Creates any directories needed to store the given filename.
Expects a fully qualified, normalized system path (i.e. with / separators).
============
*/
int FS_CreatePath(char *path)
{
    char *ofs;
    int ret;

    ofs = path;

#ifdef _WIN32
    // check for UNC path and skip "//computer/share/" part
    if (*path == '/' && path[1] == '/') {
        char *p;

        p = strchr(path + 2, '/');
        if (p) {
            p = strchr(p + 1, '/');
            if (p) {
                ofs = p + 1;
            }
        }
    } else if (Q_isalpha(*path) && path[1] == ':') {
        ofs = path + 2; // skip drive part
    }
    
    // check for drive path and skip N: part
    if (Q_isalpha(*path) && path[1] == ':') {
        ofs = path + 2;
    }
#endif

    // skip leading slash(es)
    for (; *ofs == '/'; ofs++)
        ;

    for (; *ofs; ofs++) {
        if (*ofs == '/') {
            // create the directory
            *ofs = 0;
            ret = os_mkdir(path);
            *ofs = '/';
            if (ret == -1) {
                int err = Q_ERRNO;
                if (err != Q_ERR(EEXIST))
                    return err;
            }
        }
    }

    return Q_ERR_SUCCESS;
}

/*
==============
FS_CloseFile
==============
*/
int FS_CloseFile(qhandle_t f)
{
    file_t *file = file_for_handle(f);
    int ret;

    if (!file)
        return Q_ERR(EBADF);

    ret = file->error;
    switch (file->type) {
    case FS_REAL:
        if (fclose(file->fp))
            ret = Q_ERRNO;
        break;
    case FS_PAK:
    case FS_DKMEM:
    case FS_ADAT:
        if (file->dk_buf) {
            Z_Free(file->dk_buf);
            file->dk_buf = NULL;
        }
        if (file->adat_buf) {
            Z_Free(file->adat_buf);
            file->adat_buf = NULL;
        }
        if (IS_UNIQUE(file)) {
            fclose(file->fp);
            pack_put(file->pack);
        } else {
            fs_non_uniq_open = false;
        }
        break;
    case FS_BUILTIN:
        break;
#if USE_ZLIB
    case FS_GZ:
        if (gzclose(file->zfp))
            ret = Q_ERR_LIBRARY_ERROR;
        break;
    case FS_ZIP:
        if (IS_UNIQUE(file)) {
            close_zip_file(file);
            pack_put(file->pack);
        } else {
            fs_non_uniq_open = false;
        }
        break;
#endif
    default:
        Q_assert(!"bad file type");
    }

    memset(file, 0, sizeof(*file));
    return ret;
}

static int get_path_info(const char *path, file_info_t *info)
{
    Q_STATBUF st;

    if (os_stat(path, &st) == -1)
        return Q_ERRNO;

    if (Q_ISDIR(st.st_mode))
        return Q_ERR(EISDIR);

    if (!Q_ISREG(st.st_mode))
        return Q_ERR_FILE_NOT_REGULAR;

    if (info) {
        info->size = st.st_size;
        info->ctime = st.st_ctime;
        info->mtime = st.st_mtime;
    }

    return Q_ERR_SUCCESS;
}

static int get_fp_info(FILE *fp, file_info_t *info)
{
    Q_STATBUF st;
    int fd;

    fd = os_fileno(fp);
    if (fd == -1)
        return Q_ERRNO;

    if (os_fstat(fd, &st) == -1)
        return Q_ERRNO;

    if (Q_ISDIR(st.st_mode))
        return Q_ERR(EISDIR);

    if (!Q_ISREG(st.st_mode))
        return Q_ERR_FILE_NOT_REGULAR;

    if (info) {
        info->size = st.st_size;
        info->ctime = st.st_ctime;
        info->mtime = st.st_mtime;
    }

    return Q_ERR_SUCCESS;
}

FILE *Q_fopen(const char *path, const char *mode)
{
#ifdef _WIN32
    if (mode[0] == 'w' && mode[1] == 'x') {
        int flags = _O_WRONLY | _O_CREAT | _O_EXCL | _S_IREAD | _S_IWRITE;
        int fd;
        FILE *fp;

        if (mode[2] == 'b')
            flags |= _O_BINARY;

        fd = _open(path, flags);
        if (fd == -1)
            return NULL;

        fp = _fdopen(fd, (flags & _O_BINARY) ? "wb" : "w");
        if (fp == NULL)
            _close(fd);

        return fp;
    }
#endif

    return fopen(path, mode);
}

static int64_t open_file_write_real(file_t *file, const char *fullpath, const char *mode_str)
{
    FILE *fp;
    int64_t pos = 0;
    int ret;

    fp = Q_fopen(fullpath, mode_str);
    if (!fp)
        return Q_ERRNO;

#ifndef _WIN32
    // check if this is a regular file
    ret = get_fp_info(fp, NULL);
    if (ret) {
        goto fail;
    }
#endif

    switch (file->mode & FS_BUF_MASK) {
    case FS_BUF_NONE:
        // make it unbuffered
        setvbuf(fp, NULL, _IONBF, BUFSIZ);
        break;
    case FS_BUF_LINE:
        // make it line buffered
        setvbuf(fp, NULL, _IOLBF, BUFSIZ);
        break;
    case FS_BUF_FULL:
        // make it fully buffered
        setvbuf(fp, NULL, _IOFBF, BUFSIZ);
        break;
    default:
        // use default mode (normally fully buffered)
        break;
    }

    switch (file->mode & FS_MODE_MASK) {
    case FS_MODE_RDWR:
        // seek to the end of file for appending
        if (os_fseek(fp, 0, SEEK_END)) {
            ret = Q_ERRNO;
            goto fail;
        }
        // fall through
    case FS_MODE_APPEND:
        // get current position
        pos = os_ftell(fp);
        if (pos == -1) {
            ret = Q_ERRNO;
            goto fail;
        }
    }

    file->type = FS_REAL;
    file->fp = fp;
    file->error = Q_ERR_SUCCESS;
    return pos;

fail:
    fclose(fp);
    return ret;
}

static int64_t open_file_write_gzip(file_t *file, const char *fullpath, const char *mode_str)
{
#if USE_ZLIB
    void *zfp = gzopen(fullpath, mode_str);
    if (!zfp)
        return Q_ERR_LIBRARY_ERROR;

    file->type = FS_GZ;
    file->zfp = zfp;
    file->error = Q_ERR_SUCCESS;
    return 0;
#else
    return Q_ERR(ENOSYS);
#endif
}

static int64_t open_file_write(file_t *file, const char *name)
{
    char normalized[MAX_OSPATH], fullpath[MAX_OSPATH], target_dir[MAX_OSPATH];
    char mode_str[8];
    size_t len;
    int64_t pos;
    int ret;

    // normalize the path
    if (FS_NormalizePathBuffer(normalized, name, sizeof(normalized)) >= sizeof(normalized)) {
        return Q_ERR(ENAMETOOLONG);
    }

    // check for bad characters
    if (!FS_ValidatePath(normalized)) {
        ret = Q_ERR_INVALID_PATH;
        goto fail;
    }

    // expand the path
    if ((file->mode & FS_PATH_MASK) == FS_PATH_BASE) {
        const char *base_game = FS_BaseGame();
        const char *root = sys_homedir->string[0] ? sys_homedir->string : sys_basedir->string;
        if (Q_concat(target_dir, sizeof(target_dir), root, "/", base_game) >= sizeof(target_dir)) {
            ret = Q_ERR(ENAMETOOLONG);
            goto fail;
        }
#ifdef _WIN32
        FS_ReplaceSeparators(target_dir, '/');
#endif
    } else {
        Q_strlcpy(target_dir, fs_gamedir, sizeof(target_dir));
    }
    len = Q_concat(fullpath, sizeof(fullpath), target_dir, "/", normalized);
    if (len >= sizeof(fullpath)) {
        ret = Q_ERR(ENAMETOOLONG);
        goto fail;
    }

    ret = FS_CreatePath(fullpath);
    if (ret) {
        goto fail;
    }

    switch (file->mode & FS_MODE_MASK) {
    case FS_MODE_APPEND:
        strcpy(mode_str, "a");
        break;
    case FS_MODE_WRITE:
        strcpy(mode_str, "w");
        if (file->mode & FS_FLAG_EXCL)
            strcat(mode_str, "x");
        break;
    case FS_MODE_RDWR:
        // this mode is only used by client downloading code
        // similar to FS_MODE_APPEND, but does not create
        // the file if it does not exist
        strcpy(mode_str, "r+");
        break;
    default:
        Q_assert(!"bad mode");
    }

    // open in binary mode by default
    if (!(file->mode & FS_FLAG_TEXT))
        strcat(mode_str, "b");

    if (file->mode & FS_FLAG_GZIP)
        pos = open_file_write_gzip(file, fullpath, mode_str);
    else
        pos = open_file_write_real(file, fullpath, mode_str);

    if (pos < 0) {
        ret = pos;
        goto fail;
    }

    // PERF-11: Keep loose-directory searchpath indices coherent with writes
    for (searchpath_t *sp = fs_searchpaths; sp; sp = sp->next) {
        if (!sp->pack && sp->dir_index && !sp->dir_index_dirty &&
            FS_DirIndex_IsValid(sp->dir_index) &&
            !FS_pathcmp(sp->filename, target_dir) &&
            !FS_DirIndex_Insert(sp->dir_index, normalized)) {
            FS_DirIndex_Invalidate(sp->dir_index);
        }
    }

    FS_DPrintf("%s: %s: %"PRId64" bytes\n", __func__, fullpath, pos);
    return pos;

fail:
    FS_DPrintf("%s: %s: %s\n", __func__, normalized, Q_ErrorString(ret));
    return ret;
}

#if USE_ZLIB

static int check_header_coherency(FILE *fp, packfile_t *entry)
{
    unsigned ofs, flags, comp_mtd, comp_len, file_len, name_size, xtra_size;
    byte header[ZIP_SIZELOCALHEADER];

    if (fs_atomic_load_acquire(&entry->coherent_state) >= ZIP_SIZELOCALHEADER)
        return Q_ERR_SUCCESS;

    if (entry->filelen < 0 || entry->complen < 0 || entry->filepos < 0)
        return Q_ERR_NOT_COHERENT;
    if (entry->compmtd == 0 && entry->filelen != entry->complen)
        return Q_ERR_NOT_COHERENT;
    if (entry->compmtd != 0 && entry->compmtd != Z_DEFLATED)
        return Q_ERR_BAD_COMPRESSION;

    if (os_fseek(fp, entry->filepos, SEEK_SET))
        return Q_ERRNO;
    if (!fread(header, sizeof(header), 1, fp))
        return FS_ERR_READ(fp);

    // check the magic
    if (RL32(&header[0]) != ZIP_LOCALHEADERMAGIC)
        return Q_ERR_NOT_COHERENT;

    flags     = RL16(&header[ 6]);
    comp_mtd  = RL16(&header[ 8]);
    comp_len  = RL32(&header[18]);
    file_len  = RL32(&header[22]);
    name_size = RL16(&header[26]);
    xtra_size = RL16(&header[28]);

    if (flags & 1)
        return Q_ERR_NOT_COHERENT;
    if (comp_mtd != entry->compmtd)
        return Q_ERR_NOT_COHERENT;

    // bit 3 tells that file lengths were not known
    // at the time local header was written, so don't check them
    if (!(flags & 8)) {
        if (comp_len != UINT32_MAX && comp_len != entry->complen)
            return Q_ERR_NOT_COHERENT;
        if (file_len != UINT32_MAX && file_len != entry->filelen)
            return Q_ERR_NOT_COHERENT;
    }

    ofs = ZIP_SIZELOCALHEADER + name_size + xtra_size;
    if (entry->filepos > INT64_MAX - ofs)
        return Q_ERR(EOVERFLOW);

    /* Publish validated local-header offset atomically in coherent_state so
     * concurrent parallel readers observe both coherency and offset race-free. */
    fs_atomic_store_release(&entry->coherent_state, (long)ofs);
    return Q_ERR_SUCCESS;
}

static voidpf FS_zalloc(voidpf opaque, uInt items, uInt size)
{
    return FS_Malloc((size_t)items * size);
}

static void FS_zfree(voidpf opaque, voidpf address)
{
    Z_Free(address);
}

static void open_zip_file(file_t *file)
{
    zipstream_t *s;
    z_streamp z;

    if (IS_UNIQUE(file)) {
        s = FS_Malloc(sizeof(*s));
        memset(&s->stream, 0, sizeof(s->stream));
    } else {
        s = &fs_zipstream;
    }

    z = &s->stream;
    if (z->state) {
        // already initialized, just reset
        inflateReset(z);
    } else {
        z->zalloc = FS_zalloc;
        z->zfree = FS_zfree;
        Q_assert(inflateInit2(z, -MAX_WBITS) == Z_OK);
    }

    z->avail_in = z->avail_out = 0;
    z->next_in = z->next_out = NULL;

    s->rest_in = file->entry->complen;
    file->zfp = s;
}

// only called for unique handles
static void close_zip_file(file_t *file)
{
    zipstream_t *s = file->zfp;

    inflateEnd(&s->stream);
    Z_Free(s);

    fclose(file->fp);
}

static int read_zip_file(file_t *file, void *buf, size_t len)
{
    zipstream_t *s = file->zfp;
    z_streamp z = &s->stream;
    size_t block, result;
    int ret;

    Q_assert(file->position <= file->length);

    len = min(len, file->length - file->position);
    if (!len) {
        return 0;
    }

    z->next_out = buf;
    z->avail_out = (uInt)len;

    do {
        if (!z->avail_in) {
            if (!s->rest_in) {
                break;
            }

            // fill in the temp buffer
            block = min(s->rest_in, ZIP_BUFSIZE);
            result = fread(s->buffer, 1, block, file->fp);
            if (result != block) {
                file->error = FS_ERR_READ(file->fp);
                if (!result) {
                    break;
                }
            }

            s->rest_in -= result;
            z->next_in = s->buffer;
            z->avail_in = result;
        }

        ret = inflate(z, Z_NO_FLUSH);
        if (ret == Z_STREAM_END) {
            break;
        }
        if (ret != Z_OK) {
            file->error = Q_ERR_INFLATE_FAILED;
            break;
        }
        if (file->error) {
            break;
        }
    } while (z->avail_out);

    len -= z->avail_out;
    file->position += len;

    if (file->error && len == 0) {
        return file->error;
    }

    return len;
}

static int seek_zip_file(file_t *file, int64_t offset, int whence)
{
    packfile_t *entry = file->entry;
    zipstream_t *s = file->zfp;
    z_streamp z = &s->stream;

    offset = get_seek_offset(file, offset, whence);
    if (offset < 0)
        return offset;

    if (offset < file->position) {
        if (os_fseek(file->fp, packfile_data_pos(entry), SEEK_SET))
            return Q_ERRNO;

        inflateReset(z);

        z->avail_in = z->avail_out = 0;
        z->next_in = z->next_out = NULL;

        s->rest_in = entry->complen;
        file->position = 0;
    }

    while (file->position < offset) {
        byte buf[8192];

        int len = min(offset - file->position, sizeof(buf));
        int ret = read_zip_file(file, buf, len);
        if (ret < 0)
            return ret;
        if (ret == 0)
            break;  // hit Z_STREAM_END early?
    }

    return Q_ERR_SUCCESS;
}

#define entry_compmtd(entry)  ((entry)->compmtd)
#else
#define entry_compmtd(entry)  0
#endif

// open a new file on the pakfile
static int64_t open_from_pack(file_t *file, pack_t *pack, packfile_t *entry)
{
    FILE *fp = NULL;
    int ret;

    if (pack->type != FS_BUILTIN) {
        if (IS_UNIQUE(file)) {
            fp = fopen(pack->filename, "rb");
            if (!fp) {
                ret = Q_ERRNO;
                goto fail1;
            }
        } else {
            if (fs_non_uniq_open) {
                ret = Q_ERR(EBUSY);
                goto fail1;
            }
            fp = pack->fp;
            clearerr(fp);
        }
    }

#if USE_ZLIB
    if (pack->type == FS_ZIP) {
        ret = check_header_coherency(fp, entry);
        if (ret) {
            goto fail2;
        }
    }
#endif

    if ((file->mode & FS_FLAG_DEFLATE) && !entry_compmtd(entry)) {
        ret = Q_ERR_BAD_COMPRESSION;
        goto fail2;
    }

    if (pack->type != FS_BUILTIN) {
        if (os_fseek(fp, packfile_data_pos(entry), SEEK_SET)) {
            ret = Q_ERRNO;
            goto fail2;
        }
    }

    file->type = pack->type;
    file->fp = fp;
    file->entry = entry;
    file->pack = pack;
    file->dk_buf = NULL;
    file->adat_buf = NULL;
    file->error = Q_ERR_SUCCESS;
    file->position = 0;
    file->length = entry->filelen;

    if (pack->type == FS_PAK && (entry->flags & PACKFILE_FLAG_DK_COMP)) {
        file->type = FS_DKMEM;
    } else if (pack->type == FS_PAK && (entry->flags & PACKFILE_FLAG_ADAT_COMP)) {
        file->type = FS_ADAT;
    }

#if USE_ZLIB
    if (pack->type == FS_ZIP) {
        if (file->mode & FS_FLAG_DEFLATE) {
            // server wants raw deflated data for downloads
            file->type = FS_PAK;
            file->length = entry->complen;
        } else if (entry->compmtd) {
            open_zip_file(file);
        } else {
            // stored, just pretend it's a packfile
            file->type = FS_PAK;
        }
    }
#endif

    if (IS_UNIQUE(file)) {
        // reference source pak
        pack_get(pack);
    } else if (pack->type != FS_BUILTIN) {
        fs_non_uniq_open = true;
    }

    FS_DPrintf("%s: %s/%s: %"PRId64" bytes\n",
               __func__, pack->filename, pack->names + entry->nameofs, file->length);

    return file->length;

fail2:
    if (IS_UNIQUE(file) && fp) {
        fclose(fp);
    }
fail1:
    FS_DPrintf("%s: %s/%s: %s\n", __func__, pack->filename, pack->names + entry->nameofs, Q_ErrorString(ret));
    return ret;
}

#if USE_ZLIB
static int check_for_gzip(file_t *file, const char *fullpath)
{
    uint32_t magic, length;
    void *zfp;

    // should have at least 10 bytes of header and 8 bytes of trailer
    if (file->length < 18) {
        return 0;
    }

    // read magic
    if (!fread(&magic, sizeof(magic), 1, file->fp)) {
        return FS_ERR_READ(file->fp);
    }

    // check for gzip header
    if ((LittleLong(magic) & 0xe0ffffff) != 0x00088b1f) {
        // rewind back to beginning
        if (os_fseek(file->fp, 0, SEEK_SET)) {
            return Q_ERRNO;
        }
        return 0;
    }

    // seek to the trailer
    if (os_fseek(file->fp, -4, SEEK_END)) {
        return Q_ERRNO;
    }

    // read uncompressed length
    if (!fread(&length, sizeof(length), 1, file->fp)) {
        return FS_ERR_READ(file->fp);
    }

    zfp = gzopen(fullpath, "rb");
    if (!zfp) {
        return Q_ERR_LIBRARY_ERROR;
    }

    file->type = FS_GZ;
    file->fp = NULL;
    file->zfp = zfp;
    file->length = LittleLong(length);
    return 1;
}
#endif

static int64_t open_from_disk(file_t *file, const char *fullpath)
{
    FILE *fp;
    file_info_t info;
    int ret;

    FS_COUNT_OPEN;

    fp = fopen(fullpath, "rb");
    if (!fp) {
        ret = Q_ERRNO;
        goto fail;
    }

    ret = get_fp_info(fp, &info);
    if (ret) {
        fclose(fp);
        goto fail;
    }

    if (file->mode & FS_FLAG_DEFLATE) {
        fclose(fp);
        ret = Q_ERR_BAD_COMPRESSION;
        goto fail;
    }

    file->type = FS_REAL;
    file->fp = fp;
    file->error = Q_ERR_SUCCESS;
    file->length = info.size;

#if USE_ZLIB
    if (file->mode & FS_FLAG_GZIP) {
        ret = check_for_gzip(file, fullpath);
        if (ret) {
            fclose(fp);
            if (ret < 0) {
                memset(file, 0, sizeof(*file));
                goto fail;
            }
        }
    }
#endif

    FS_DPrintf("%s: %s: %"PRId64" bytes\n", __func__, fullpath, file->length);
    return file->length;

fail:
    if (ret != Q_ERR(ENOENT))
        FS_DPrintf("%s: %s: %s\n", __func__, fullpath, Q_ErrorString(ret));
    return ret;
}

static void fs_ensure_dir_index_fresh(searchpath_t *sp)
{
    if (!sp || sp->pack || !sp->dir_index || !sp->dir_index_dirty) {
        return;
    }
    sp->dir_index_dirty = false;
    if (!fs_dir_index || fs_dir_index->integer) {
        FS_DirIndex_ScanDirectory(sp->dir_index, sp->filename, 12);
    } else {
        FS_DirIndex_Invalidate(sp->dir_index);
    }
}

// Finds the file in the search path.
// Fills file_t and returns file length.
// Used for streaming data out of either a pak file or a separate file.
static int64_t open_file_read(file_t *file, const char *normalized, size_t namelen)
{
    char            fullpath[MAX_OSPATH];
    char            lower_norm[MAX_OSPATH];
    uint64_t        idx_hash = 0;
    bool            idx_prepared = false;
    searchpath_t    *search;
    pack_t          *pak;
    uint32_t        hash;
    packfile_t      *entry;
    int64_t         ret;
    path_valid_t    valid;

    FS_COUNT_READ;

    if (!namelen)
        return Q_ERR_INVALID_PATH;

    hash = Com_HashStringLen(normalized, namelen, 0);
    if (namelen < sizeof(lower_norm)) {
        for (size_t i = 0; i < namelen; i++)
            lower_norm[i] = (char)Q_tolower(normalized[i]);
        lower_norm[namelen] = '\0';
    }

    valid = PATH_NOT_CHECKED;

// search through the path, one element at a time
    for (search = fs_searchpaths; search; search = search->next) {
        if ((file->mode & search->mode & FS_PATH_MASK) == 0 ||
            (file->mode & search->mode & FS_DIR_MASK ) == 0) {
            continue;
        }

        // is the element a pak file?
        if (search->pack) {
            if ((file->mode & FS_TYPE_MASK) == FS_TYPE_REAL) {
                continue;
            }
            // don't bother searching in paks if length exceeds namelen storage/buffer
            if (namelen >= sizeof(lower_norm)) {
                continue;
            }
            pak = search->pack;
            // look through all the pak file elements
            entry = pak->file_hash[hash & (pak->hash_size - 1)];
            for (; entry; entry = entry->hash_next) {
                if (entry->namehash != hash || entry->namelen != namelen) {
                    continue;
                }
                FS_COUNT_STRCMP;
                if (!memcmp(pak->names + entry->nameofs, lower_norm, namelen)) {
                    // found it!
                    return open_from_pack(file, pak, entry);
                }
            }
        } else {
            if ((file->mode & FS_TYPE_MASK) == FS_TYPE_PAK) {
                continue;
            }
            // don't error out immediately if the path is found to be invalid,
            // just stop looking for it in directory tree but continue to search
            // for it in packs, to give broken maps or mods a chance to work
            if (valid == PATH_NOT_CHECKED) {
                valid = FS_ValidatePath(normalized);
            }
            if (valid == PATH_INVALID) {
                continue;
            }
            // PERF-11: O(1) loose-directory index check eliminates OS fopen() miss storms
            if (fs_dir_index && fs_dir_index->integer && search->dir_index) {
                if (search->dir_index_dirty) {
                    fs_ensure_dir_index_fresh(search);
                }
                if (FS_DirIndex_IsValid(search->dir_index) && namelen < sizeof(lower_norm)) {
                    if (!idx_prepared) {
                        idx_hash = FS_DirIndex_HashPreNormalized(lower_norm, namelen);
                        idx_prepared = true;
                    }
                    if (!FS_DirIndex_ContainsPrehashed(search->dir_index, lower_norm, namelen, idx_hash)) {
#if USE_REF
                        R_LoadPerf_RecordVfsHit(false);
#endif
                        continue;
                    }
#if USE_REF
                    R_LoadPerf_RecordVfsHit(true);
#endif
                }
            }
            // check a file in the directory tree
            if (Q_concat(fullpath, sizeof(fullpath), search->filename,
                         "/", normalized) >= sizeof(fullpath)) {
                ret = Q_ERR(ENAMETOOLONG);
                goto fail;
            }

            ret = open_from_disk(file, fullpath);
            if (ret != Q_ERR(ENOENT))
                return ret;

#ifndef _WIN32
            if (valid == PATH_MIXED_CASE) {
                // convert to lower case and retry
                FS_COUNT_STRLWR;
                Q_strlwr(fullpath + strlen(search->filename) + 1);
                ret = open_from_disk(file, fullpath);
                if (ret != Q_ERR(ENOENT))
                    return ret;
            }
            {
                char resolved[MAX_OSPATH];
                if (FS_ResolveCaseInsensitivePath(search->filename, normalized, resolved, sizeof(resolved))) {
                    ret = open_from_disk(file, resolved);
                    if (ret != Q_ERR(ENOENT))
                        return ret;
                }
            }
#endif
        }
    }

    // return error if path was checked and found to be invalid
    ret = valid ? Q_ERR(ENOENT) : Q_ERR_INVALID_PATH;

fail:
    FS_DPrintf("%s: %s: %s\n", __func__, normalized, Q_ErrorString(ret));
    return ret;
}

// Metadata-only lookup for FS_LoadFileEx(path, NULL, ...) / FS_FileExists():
// avoids allocating a file handle, opening OS descriptors, or reading ZIP local headers.
static int64_t stat_file_read(unsigned mode, const char *normalized, size_t namelen)
{
    char            fullpath[MAX_OSPATH];
    char            lower_norm[MAX_OSPATH];
    uint64_t        idx_hash = 0;
    bool            idx_prepared = false;
    searchpath_t    *search;
    pack_t          *pak;
    uint32_t        hash;
    packfile_t      *entry;
    file_info_t     info;
    int             ret;
    path_valid_t    valid;

    if (!namelen)
        return Q_ERR_INVALID_PATH;

    hash = Com_HashStringLen(normalized, namelen, 0);
    if (namelen < sizeof(lower_norm)) {
        for (size_t i = 0; i < namelen; i++)
            lower_norm[i] = (char)Q_tolower(normalized[i]);
        lower_norm[namelen] = '\0';
    }

    valid = PATH_NOT_CHECKED;

    for (search = fs_searchpaths; search; search = search->next) {
        if ((mode & search->mode & FS_PATH_MASK) == 0 ||
            (mode & search->mode & FS_DIR_MASK) == 0) {
            continue;
        }

        if (search->pack) {
            if ((mode & FS_TYPE_MASK) == FS_TYPE_REAL)
                continue;
            if (namelen >= sizeof(lower_norm))
                continue;
            pak = search->pack;
            entry = pak->file_hash[hash & (pak->hash_size - 1)];
            for (; entry; entry = entry->hash_next) {
                if (entry->namehash != hash || entry->namelen != namelen)
                    continue;
                if (!memcmp(pak->names + entry->nameofs, lower_norm, namelen)) {
                    if ((mode & FS_FLAG_DEFLATE) && !entry_compmtd(entry))
                        return Q_ERR_BAD_COMPRESSION;
                    return (mode & FS_FLAG_DEFLATE) ? entry->complen : entry->filelen;
                }
            }
        } else {
            if ((mode & FS_TYPE_MASK) == FS_TYPE_PAK)
                continue;
            if (valid == PATH_NOT_CHECKED)
                valid = FS_ValidatePath(normalized);
            if (valid == PATH_INVALID)
                continue;
            if (fs_dir_index && fs_dir_index->integer && search->dir_index) {
                if (search->dir_index_dirty) {
                    fs_ensure_dir_index_fresh(search);
                }
                if (FS_DirIndex_IsValid(search->dir_index) && namelen < sizeof(lower_norm)) {
                    if (!idx_prepared) {
                        idx_hash = FS_DirIndex_HashPreNormalized(lower_norm, namelen);
                        idx_prepared = true;
                    }
                    if (!FS_DirIndex_ContainsPrehashed(search->dir_index, lower_norm, namelen, idx_hash)) {
#if USE_REF
                        R_LoadPerf_RecordVfsHit(false);
#endif
                        continue;
                    }
#if USE_REF
                    R_LoadPerf_RecordVfsHit(true);
#endif
                }
            }
            if (Q_concat(fullpath, sizeof(fullpath), search->filename,
                         "/", normalized) >= sizeof(fullpath)) {
                return Q_ERR(ENAMETOOLONG);
            }
            ret = get_path_info(fullpath, &info);
            if (ret == Q_ERR_SUCCESS) {
                if (mode & FS_FLAG_DEFLATE)
                    return Q_ERR_BAD_COMPRESSION;
                return info.size;
            }
            if (ret != Q_ERR(ENOENT))
                return ret;
#ifndef _WIN32
            if (valid == PATH_MIXED_CASE) {
                Q_strlwr(fullpath + strlen(search->filename) + 1);
                ret = get_path_info(fullpath, &info);
                if (ret == Q_ERR_SUCCESS) {
                    if (mode & FS_FLAG_DEFLATE)
                        return Q_ERR_BAD_COMPRESSION;
                    return info.size;
                }
                if (ret != Q_ERR(ENOENT))
                    return ret;
            }
            {
                char resolved[MAX_OSPATH];
                if (FS_ResolveCaseInsensitivePath(search->filename, normalized, resolved, sizeof(resolved))) {
                    ret = get_path_info(resolved, &info);
                    if (ret == Q_ERR_SUCCESS) {
                        if (mode & FS_FLAG_DEFLATE)
                            return Q_ERR_BAD_COMPRESSION;
                        return info.size;
                    }
                    if (ret != Q_ERR(ENOENT))
                        return ret;
                }
            }
#endif
        }
    }

    return valid ? Q_ERR(ENOENT) : Q_ERR_INVALID_PATH;
}

static bool fs_is_safe_ci_segment(const char *seg, size_t len)
{
    if (len == 0)
        return false;
    if ((len == 1 && seg[0] == '.') || (len == 2 && seg[0] == '.' && seg[1] == '.'))
        return false;
    for (size_t i = 0; i < len; i++) {
        if (seg[i] == '\\' || seg[i] == ':' || (unsigned char)seg[i] < 0x20)
            return false;
    }
    return true;
}

#ifndef _WIN32
static bool fs_resolve_ci_r(const char *cur, const char *rel, char *out, size_t out_size, int depth)
{
    if (++depth > 16 || !rel || !rel[0])
        return false;

    const char *slash = strchr(rel, '/');
    size_t slen = slash ? (size_t)(slash - rel) : strlen(rel);
    if (!fs_is_safe_ci_segment(rel, slen) || slen >= MAX_OSPATH)
        return false;

    const char *next = slash ? (slash + 1) : NULL;
    if (next && !*next)
        return false;

    char seg[MAX_OSPATH];
    memcpy(seg, rel, slen);
    seg[slen] = '\0';

    char cand[MAX_OSPATH];
    if (Q_snprintf(cand, sizeof(cand), "%s/%s", cur, seg) < sizeof(cand) &&
        os_access(cand, F_OK) == 0) {
        if (!next) {
            return Q_strlcpy(out, cand, out_size) < out_size;
        }
        if (fs_resolve_ci_r(cand, next, out, out_size, depth))
            return true;
    }

    DIR *dir = opendir(cur);
    if (!dir)
        return false;

    int scanned = 0;
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL) {
        if (++scanned > 8192)
            break;
        if (!strcmp(ent->d_name, ".") || !strcmp(ent->d_name, ".."))
            continue;
        if (!Q_stricmp(ent->d_name, seg) && strcmp(ent->d_name, seg) != 0) {
            if (Q_snprintf(cand, sizeof(cand), "%s/%s", cur, ent->d_name) >= sizeof(cand))
                continue;
            if (!next) {
                closedir(dir);
                return Q_strlcpy(out, cand, out_size) < out_size;
            }
            if (fs_resolve_ci_r(cand, next, out, out_size, depth)) {
                closedir(dir);
                return true;
            }
        }
    }
    closedir(dir);
    return false;
}

static void fs_list_ci_dirs_r(listfiles_t *list, const char *cur, const char *rel,
                              size_t base_root_len, unsigned flags, int depth)
{
    if (++depth > 16 || !rel || !rel[0] || list->count >= MAX_LISTED_FILES)
        return;

    const char *slash = strchr(rel, '/');
    size_t slen = slash ? (size_t)(slash - rel) : strlen(rel);
    if (!fs_is_safe_ci_segment(rel, slen) || slen >= MAX_OSPATH)
        return;

    const char *next = slash ? (slash + 1) : NULL;
    if (next && !*next)
        return;

    char seg[MAX_OSPATH];
    memcpy(seg, rel, slen);
    seg[slen] = '\0';

    DIR *dir = opendir(cur);
    if (!dir)
        return;

    int scanned = 0;
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL && list->count < MAX_LISTED_FILES) {
        if (++scanned > 8192)
            break;
        if (!strcmp(ent->d_name, ".") || !strcmp(ent->d_name, ".."))
            continue;
        if (!Q_stricmp(ent->d_name, seg)) {
            char cand[MAX_OSPATH];
            if (Q_snprintf(cand, sizeof(cand), "%s/%s", cur, ent->d_name) >= sizeof(cand))
                continue;
            if (!next) {
                list->baselen = (flags & FS_SEARCH_SAVEPATH) ? base_root_len : (strlen(cand) + 1);
                Sys_ListFiles_r(list, cand, 0);
            } else {
                fs_list_ci_dirs_r(list, cand, next, base_root_len, flags, depth);
            }
        }
    }
    closedir(dir);
}
#endif

bool FS_ResolveCaseInsensitivePath(const char *root, const char *rel, char *out, size_t out_size)
{
    if (!root || !root[0] || !rel || !rel[0] || !out || out_size == 0)
        return false;
    if (rel[0] == '/' || rel[0] == '\\')
        return false;

#ifdef _WIN32
    /* Validate strict path containment even on case-insensitive Windows hosts */
    const char *scan = rel;
    int segs = 0;
    while (*scan) {
        const char *slash = strchr(scan, '/');
        size_t slen = slash ? (size_t)(slash - scan) : strlen(scan);
        if (!fs_is_safe_ci_segment(scan, slen) || ++segs > 16)
            return false;
        if (!slash)
            break;
        scan = slash + 1;
        if (!*scan)
            return false;
    }
    if (Q_concat(out, out_size, root, "/", rel) >= out_size)
        return false;
    return os_access(out, F_OK) == 0;
#else
    char cur[MAX_OSPATH];
    if (Q_strlcpy(cur, root, sizeof(cur)) >= sizeof(cur))
        return false;

    /* Strip trailing slashes from root except bare "/" */
    size_t cur_len = strlen(cur);
    while (cur_len > 1 && cur[cur_len - 1] == '/') {
        cur[--cur_len] = '\0';
    }

    return fs_resolve_ci_r(cur, rel, out, out_size, 0);
#endif
}

// Normalizes quake path, expands symlinks
static int64_t expand_open_file_read(file_t *file, const char *name)
{
    char        normalized[MAX_OSPATH];
    int64_t     ret;
    size_t      namelen;

// normalize path
    namelen = FS_NormalizePathBuffer(normalized, name, MAX_OSPATH);
    if (namelen >= MAX_OSPATH) {
        return Q_ERR(ENAMETOOLONG);
    }

// expand hard symlinks
    if (expand_links(&fs_hard_links, normalized, &namelen) && namelen >= MAX_OSPATH) {
        return Q_ERR(ENAMETOOLONG);
    }

    ret = open_file_read(file, normalized, namelen);
    if (ret == Q_ERR(ENOENT)) {
// expand soft symlinks
        if (expand_links(&fs_soft_links, normalized, &namelen)) {
            if (namelen >= MAX_OSPATH) {
                return Q_ERR(ENAMETOOLONG);
            }
            ret = open_file_read(file, normalized, namelen);
        }
    }

    return ret;
}

static int read_dkmem_file(file_t *file, void *buf, size_t len)
{
    packfile_t *entry = file->entry;

    Q_assert(file->position <= file->length);

    if (!file->dk_buf && file->length > 0) {
        if (entry->complen <= 0 || entry->complen > MAX_LOADFILE ||
            file->length > MAX_LOADFILE) {
            file->error = Q_ERR_INVALID_FORMAT;
            return file->error;
        }

        byte *comp = FS_AllocTempMem((size_t)entry->complen);
        if (os_fseek(file->fp, entry->filepos, SEEK_SET)) {
            FS_FreeTempMem(comp);
            file->error = Q_ERRNO;
            return file->error;
        }
        if (fread(comp, 1, (size_t)entry->complen, file->fp) != (size_t)entry->complen) {
            FS_FreeTempMem(comp);
            file->error = FS_ERR_READ(file->fp);
            return file->error;
        }

        byte *decomp = FS_Malloc((size_t)file->length);
        size_t written = 0;
        bool ok = DK_DecompressPakEntry(comp, (size_t)entry->complen,
                                        decomp, (size_t)file->length, &written);
        FS_FreeTempMem(comp);
        if (!ok || written != (size_t)file->length) {
            Z_Free(decomp);
            file->error = Q_ERR_INVALID_FORMAT;
            return file->error;
        }
        file->dk_buf = decomp;
    }

    len = min(len, (size_t)(file->length - file->position));
    if (!len)
        return 0;

    memcpy(buf, file->dk_buf + file->position, len);
    file->position += len;
    return (int)len;
}

static int read_adat_file(file_t *file, void *buf, size_t len)
{
    packfile_t *entry = file->entry;

    Q_assert(file->position <= file->length);

    if (!file->adat_buf && file->length > 0) {
        if (entry->complen <= 0 || entry->complen > MAX_LOADFILE ||
            file->length > MAX_LOADFILE) {
            file->error = Q_ERR_INVALID_FORMAT;
            return file->error;
        }

        byte *comp = FS_AllocTempMem((size_t)entry->complen);
        if (os_fseek(file->fp, entry->filepos, SEEK_SET)) {
            FS_FreeTempMem(comp);
            file->error = Q_ERRNO;
            return file->error;
        }
        if (fread(comp, 1, (size_t)entry->complen, file->fp) != (size_t)entry->complen) {
            FS_FreeTempMem(comp);
            file->error = FS_ERR_READ(file->fp);
            return file->error;
        }

        byte *decomp = FS_Malloc((size_t)file->length);
        bool ok = Anox_DecompressZlib(comp, (size_t)entry->complen,
                                      decomp, (size_t)file->length);
        FS_FreeTempMem(comp);
        if (!ok) {
            Z_Free(decomp);
            file->error = Q_ERR_INFLATE_FAILED;
            return file->error;
        }
        file->adat_buf = decomp;
    }

    len = min(len, (size_t)(file->length - file->position));
    if (!len)
        return 0;

    memcpy(buf, file->adat_buf + file->position, len);
    file->position += len;
    return (int)len;
}

static int read_pak_file(file_t *file, void *buf, size_t len)
{
    size_t result;

    Q_assert(file->position <= file->length);

    len = min(len, file->length - file->position);
    if (!len) {
        return 0;
    }

    result = fread(buf, 1, len, file->fp);
    if (result != len) {
        file->error = FS_ERR_READ(file->fp);
        if (!result) {
            return file->error;
        }
    }

    file->position += result;
    return result;
}

static int read_builtin_file(file_t *file, void *buf, size_t len)
{
    Q_assert(file->position <= file->length);

    len = min(len, file->length - file->position);
    if (!len) {
        return 0;
    }

    memcpy(buf, (const void *) (intptr_t) (file->entry->filepos + file->position), len);

    file->position += len;

    return len;
}

static int read_phys_file(file_t *file, void *buf, size_t len)
{
    size_t result;

    result = fread(buf, 1, len, file->fp);
    if (result != len && ferror(file->fp)) {
        file->error = Q_ERR_FAILURE;
        if (!result) {
            return file->error;
        }
    }

    return result;
}

/*
=================
FS_Read
=================
*/
int FS_Read(void *buf, size_t len, qhandle_t f)
{
    file_t *file = file_for_handle(f);
#if USE_ZLIB
    int ret;
#endif

    if (!file)
        return Q_ERR(EBADF);

    if ((file->mode & FS_MODE_MASK) != FS_MODE_READ)
        return Q_ERR(EBADF);

    // can't continue after error
    if (file->error)
        return file->error;

    if (len > INT_MAX)
        return Q_ERR(EINVAL);

    if (len == 0)
        return 0;

    switch (file->type) {
    case FS_REAL:
        return read_phys_file(file, buf, len);
    case FS_PAK:
        return read_pak_file(file, buf, len);
    case FS_DKMEM:
        return read_dkmem_file(file, buf, len);
    case FS_ADAT:
        return read_adat_file(file, buf, len);
    case FS_BUILTIN:
        return read_builtin_file(file, buf, len);
#if USE_ZLIB
    case FS_GZ:
        ret = gzread(file->zfp, buf, len);
        if (ret < 0) {
            return Q_ERR_LIBRARY_ERROR;
        }
        return ret;
    case FS_ZIP:
        return read_zip_file(file, buf, len);
#endif
    default:
        Q_assert(!"bad file type");
        return 0;
    }
}

int FS_ReadLine(qhandle_t f, char *buffer, size_t size)
{
    file_t *file = file_for_handle(f);
    char *s;

    if (!file)
        return Q_ERR(EBADF);

    if ((file->mode & FS_MODE_MASK) != FS_MODE_READ)
        return Q_ERR(EBADF);

    if (size < 1 || size > INT_MAX)
        return Q_ERR(EINVAL);

    *buffer = 0;

    switch (file->type) {
    case FS_REAL:
        s = fgets(buffer, size, file->fp);
        if (!s)
            return ferror(file->fp) ? Q_ERR_FAILURE : 0;
        break;
#if USE_ZLIB
    case FS_GZ:
        s = gzgets(file->zfp, buffer, size);
        if (!s)
            return 0;
        break;
#endif
    default:
        return Q_ERR(ENOSYS);
    }

    return strlen(s);
}

int FS_Flush(qhandle_t f)
{
    file_t *file = file_for_handle(f);
    int ret = Q_ERR_SUCCESS;

    if (!file)
        return Q_ERR(EBADF);

    if ((file->mode & FS_MODE_MASK) == FS_MODE_READ)
        return Q_ERR(EBADF);

    switch (file->type) {
    case FS_REAL:
        if (fflush(file->fp))
            ret = Q_ERRNO;
        break;
#if USE_ZLIB
    case FS_GZ:
        if (gzflush(file->zfp, Z_SYNC_FLUSH))
            ret = Q_ERR_LIBRARY_ERROR;
        break;
#endif
    default:
        Q_assert(!"bad file type");
    }

    return ret;
}

/*
=================
FS_Write
=================
*/
int FS_Write(const void *buf, size_t len, qhandle_t f)
{
    file_t  *file = file_for_handle(f);

    if (!file)
        return Q_ERR(EBADF);

    if ((file->mode & FS_MODE_MASK) == FS_MODE_READ)
        return Q_ERR(EBADF);

    // can't continue after error
    if (file->error)
        return file->error;

    if (len > INT_MAX)
        return Q_ERR(EINVAL);

    if (len == 0)
        return 0;

    switch (file->type) {
    case FS_REAL:
        if (fwrite(buf, 1, len, file->fp) != len) {
            file->error = Q_ERR_FAILURE;
            return file->error;
        }
        break;
#if USE_ZLIB
    case FS_GZ:
        if (gzwrite(file->zfp, buf, len) != len) {
            file->error = Q_ERR_LIBRARY_ERROR;
            return file->error;
        }
        break;
#endif
    default:
        Q_assert(!"bad file type");
    }

    return len;
}

static unsigned default_lookup_flags(unsigned flags)
{
    if (!(flags & FS_PATH_MASK) || !fs_game->string[0])
        flags |= FS_PATH_MASK;

    if (!(flags & FS_DIR_MASK) || !sys_homedir->string[0])
        flags |= FS_DIR_MASK;

    return flags;
}

/*
============
FS_OpenFile
============
*/
int64_t FS_OpenFile(const char *name, qhandle_t *f, unsigned mode)
{
    file_t *file;
    qhandle_t handle;
    int64_t ret;

    Q_assert(name);
    Q_assert(f);

    *f = 0;

    if (!fs_searchpaths) {
        return Q_ERR(EAGAIN); // not yet initialized
    }

    // allocate new file handle
    file = alloc_handle(&handle);
    if (!file) {
        return Q_ERR(EMFILE);
    }

    file->mode = default_lookup_flags(mode);

    if ((mode & FS_MODE_MASK) == FS_MODE_READ) {
        ret = expand_open_file_read(file, name);
    } else {
        ret = open_file_write(file, name);
    }

    if (ret >= 0) {
        *f = handle;
    }

    return ret;
}

// reading from outside of source directory is allowed, extension is optional
static qhandle_t easy_open_read(char *buf, size_t size, unsigned mode,
                                const char *dir, const char *name, const char *ext)
{
    int64_t ret = Q_ERR(ENAMETOOLONG);
    qhandle_t f;

    if (*name == '/') {
        // full path is given, ignore directory and extension
        if (Q_strlcpy(buf, name + 1, size) >= size) {
            goto fail;
        }
    } else {
        // first try without extension
        if (Q_concat(buf, size, dir, name) >= size) {
            goto fail;
        }

        // print normalized path in case of error
        FS_NormalizePath(buf);

        ret = FS_OpenFile(buf, &f, mode);
        if (f) {
            return f; // succeeded
        }
        if (ret != Q_ERR(ENOENT)) {
            goto fail; // fatal error
        }
        if (!COM_CompareExtension(buf, ext)) {
            goto fail; // name already has the extension
        }

        // now try to append extension
        if (Q_strlcat(buf, ext, size) >= size) {
            ret = Q_ERR(ENAMETOOLONG);
            goto fail;
        }
    }

    ret = FS_OpenFile(buf, &f, mode);
    if (f) {
        return f;
    }

fail:
    Com_Printf("Couldn't open %s: %s\n", buf, Q_ErrorString(ret));
    return 0;
}

// writing to outside of destination directory is disallowed, extension is forced
static qhandle_t easy_open_write(char *buf, size_t size, unsigned mode,
                                 const char *dir, const char *name, const char *ext)
{
    char normalized[MAX_OSPATH];
    int64_t ret = Q_ERR(ENAMETOOLONG);
    qhandle_t f;

    // make it impossible to escape the destination directory when writing files
    if (FS_NormalizePathBuffer(normalized, name, sizeof(normalized)) >= sizeof(normalized)) {
        goto fail;
    }

    // reject empty filenames
    if (normalized[0] == 0) {
        ret = Q_ERR_INVALID_PATH;
        goto fail;
    }

    // in case of error, print full path from this point
    name = buf;

    // replace any bad characters with underscores to make automatic commands happy
    FS_CleanupPath(normalized);

    if (Q_concat(buf, size, dir, normalized) >= size) {
        goto fail;
    }

    // append the extension unless name already has it
    if (COM_CompareExtension(normalized, ext) && Q_strlcat(buf, ext, size) >= size) {
        goto fail;
    }

    if ((mode & FS_FLAG_GZIP) && Q_strlcat(buf, ".gz", size) >= size) {
        goto fail;
    }

    ret = FS_OpenFile(buf, &f, mode);
    if (f) {
        return f;
    }

fail:
    Com_EPrintf("Couldn't open %s: %s\n", name, Q_ErrorString(ret));
    return 0;
}

/*
============
FS_EasyOpenFile

Helper function for various console commands. Concatenates
the arguments, checks for path buffer overflow, and attempts
to open the file, printing an error message in case of failure.
============
*/
qhandle_t FS_EasyOpenFile(char *buf, size_t size, unsigned mode,
                          const char *dir, const char *name, const char *ext)
{
    if ((mode & FS_MODE_MASK) == FS_MODE_READ) {
        return easy_open_read(buf, size, mode, dir, name, ext);
    }

    return easy_open_write(buf, size, mode, dir, name, ext);
}

#if USE_TESTS
static cvar_t *fs_fuzz_factor;
static cvar_t *fs_fuzz_filter;

static void fuzz_data(const char *path, byte *buf, int size)
{
    if (fs_fuzz_factor->value <= 0)
        return;
    if (!strcmp(path, "pics/colormap.pcx") || !strncmp(path, CONST_STR_LEN("pics/conchars.")))
        return;
    if (!FS_WildCmp(fs_fuzz_filter->string, path))
        return;
    int nbits = size * 8;
    int ncorrupt = nbits * Cvar_ClampValue(fs_fuzz_factor, 0, 1);
    for (int i = 0; i < ncorrupt; i++) {
        int pos = Q_rand_uniform(nbits);
        buf[pos >> 3] ^= 1 << (pos & 7);
    }
}
#endif

/*
============
FS_LoadFile

opens non-unique file handle as an optimization
a NULL buffer will just return the file length without loading
============
*/
int FS_LoadFileEx(const char *path, void **buffer, unsigned flags, memtag_t tag)
{
    file_t *file;
    qhandle_t f;
    byte *buf;
    int64_t len;
    int read;

    Q_assert(path);

    if (buffer) {
        *buffer = NULL;
    }

    if (!fs_searchpaths) {
        return Q_ERR(EAGAIN); // not yet initialized
    }

    if (flags & FS_MODE_MASK) {
        return Q_ERR(EINVAL);
    }

    // Fast metadata-only existence/size probe: avoids handle alloc, OS fopen,
    // ZIP local-header seek, and inflate setup when caller only wants length/existence.
    if (!buffer && !(flags & FS_FLAG_GZIP)) {
        char normalized[MAX_OSPATH];
        size_t namelen = FS_NormalizePathBuffer(normalized, path, MAX_OSPATH);
        if (namelen >= MAX_OSPATH)
            return Q_ERR(ENAMETOOLONG);
        if (expand_links(&fs_hard_links, normalized, &namelen) && namelen >= MAX_OSPATH)
            return Q_ERR(ENAMETOOLONG);
        unsigned mode = default_lookup_flags(flags) | FS_MODE_READ | FS_FLAG_LOADFILE;
        len = stat_file_read(mode, normalized, namelen);
        if (len == Q_ERR(ENOENT)) {
            if (expand_links(&fs_soft_links, normalized, &namelen)) {
                if (namelen >= MAX_OSPATH)
                    return Q_ERR(ENAMETOOLONG);
                len = stat_file_read(mode, normalized, namelen);
            }
        }
        if (len < 0)
            return (int)len;
        if (len > MAX_LOADFILE)
            return Q_ERR(EFBIG);
        return (int)len;
    }

    // allocate new file handle
    file = alloc_handle(&f);
    if (!file) {
        return Q_ERR(EMFILE);
    }

    file->mode = default_lookup_flags(flags) | FS_MODE_READ | FS_FLAG_LOADFILE;

    // look for it in the filesystem or pack files
    len = expand_open_file_read(file, path);
    if (len < 0) {
        return len;
    }

    // sanity check file size
    if (len > MAX_LOADFILE) {
        len = Q_ERR(EFBIG);
        goto done;
    }

    // NULL buffer just checks for file existence
    if (!buffer) {
        goto done;
    }

    // allocate chunk of memory, +1 for NUL
    buf = Z_TagMalloc(len + 1, tag);

    // read entire file
    read = FS_Read(buf, len, f);
    if (read != len) {
        len = read < 0 ? read : Q_ERR_UNEXPECTED_EOF;
        Z_Free(buf);
        goto done;
    }

#if USE_TESTS
    fuzz_data(path, buf, len);
#endif

    *buffer = buf;
    buf[len] = 0;

done:
    FS_CloseFile(f);
    return len;
}

static int write_and_close(const void *data, size_t len, qhandle_t f)
{
    int ret1 = FS_Write(data, len, f);
    int ret2 = FS_CloseFile(f);
    return ret1 < 0 ? ret1 : ret2;
}

/*
================
FS_WriteFile
================
*/
int FS_WriteFile(const char *path, const void *data, size_t len)
{
    qhandle_t f;
    int ret;

    ret = FS_OpenFile(path, &f, FS_MODE_WRITE);
    if (f) {
        ret = write_and_close(data, len, f);
    }
    return ret;
}

int FS_WriteFileAtomic(const char *path, const void *data, size_t len)
{
    char tmp_path[MAX_QPATH];
    if (!path || !path[0])
        return Q_ERR_INVALID_PATH;

    if (Q_snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", path) >= sizeof(tmp_path))
        return FS_WriteFile(path, data, len);

    qhandle_t f = 0;
    int ret = (int)FS_OpenFile(tmp_path, &f, FS_MODE_WRITE);
    if (ret < 0 || !f)
        return ret < 0 ? ret : Q_ERR(EIO);

    ret = write_and_close(data, len, f);
    if (ret < 0) {
        FS_RemoveFile(tmp_path);
        return ret;
    }

    ret = FS_RenameFile(tmp_path, path);
    if (ret < 0) {
        FS_RemoveFile(tmp_path);
        return ret;
    }

    return Q_ERR_SUCCESS;
}

/*
============
FS_EasyWriteFile

Helper function for various console commands. Concatenates
the arguments, checks for path buffer overflow, and attempts
to write the file, printing an error message in case of failure.
============
*/
bool FS_EasyWriteFile(char *buf, size_t size, unsigned mode,
                      const char *dir, const char *name, const char *ext,
                      const void *data, size_t len)
{
    qhandle_t f;
    int ret;

    // TODO: write to temp file perhaps?
    f = easy_open_write(buf, size, mode, dir, name, ext);
    if (!f) {
        return false;
    }

    ret = write_and_close(data, len, f);
    if (ret < 0) {
        Com_EPrintf("Couldn't write %s: %s\n", buf, Q_ErrorString(ret));
        return false;
    }

    return true;
}

static int build_absolute_path(char *buffer, const char *path)
{
    char normalized[MAX_OSPATH];

    if (FS_NormalizePathBuffer(normalized, path, MAX_OSPATH) >= MAX_OSPATH)
        return Q_ERR(ENAMETOOLONG);

    if (!FS_ValidatePath(normalized))
        return Q_ERR_INVALID_PATH;

    if (Q_concat(buffer, MAX_OSPATH, fs_gamedir, "/", normalized) >= MAX_OSPATH)
        return Q_ERR(ENAMETOOLONG);

    return Q_ERR_SUCCESS;
}

void FS_InvalidateGameDirIndex(void)
{
    for (searchpath_t *sp = fs_searchpaths; sp; sp = sp->next) {
        if (!sp->pack && sp->dir_index && !FS_pathcmp(sp->filename, fs_gamedir)) {
            sp->dir_index_dirty = true;
        }
    }
}

void FS_RefreshDirtyDirIndices(void)
{
    for (searchpath_t *sp = fs_searchpaths; sp; sp = sp->next) {
        if (!sp->pack && sp->dir_index && sp->dir_index_dirty) {
            fs_ensure_dir_index_fresh(sp);
        }
    }
}

static uint32_t pack_query_stem_exts(const pack_t *pak, const char *lower_stem,
                                     size_t stem_len, uint32_t hash)
{
    if (!pak || !pak->stem_slots || !pak->stem_cap || !lower_stem || !stem_len) {
        return FS_EXT_BIT_NONE;
    }
    unsigned mask = pak->stem_cap - 1u;
    unsigned pos = hash & mask;
    for (unsigned probe = 0; probe < pak->stem_cap; probe++) {
        const pack_stem_slot_t *slot = &pak->stem_slots[pos];
        if (!slot->occupied) {
            return FS_EXT_BIT_NONE;
        }
        if (slot->hash == hash && slot->stem_len == (uint16_t)stem_len &&
            !memcmp(pak->names + slot->nameofs, lower_stem, stem_len)) {
            return slot->ext_mask;
        }
        pos = (pos + 1u) & mask;
    }
    return FS_EXT_BIT_NONE;
}

uint32_t FS_QueryStemExts(const char *stem, unsigned flags)
{
    if (!stem || !*stem || !fs_searchpaths) {
        return UINT32_MAX;
    }
    if (!LIST_EMPTY(&fs_hard_links) || !LIST_EMPTY(&fs_soft_links)) {
        return UINT32_MAX;
    }

    char normalized[MAX_OSPATH];
    size_t stem_len = FS_NormalizePathBuffer(normalized, stem, sizeof(normalized));
    if (!stem_len || stem_len >= sizeof(normalized)) {
        return UINT32_MAX;
    }
    for (size_t i = 0; i < stem_len; i++) {
        normalized[i] = (char)Q_tolower(normalized[i]);
    }

    flags = default_lookup_flags(flags);
    const uint32_t pak_hash = Com_HashStringLen(normalized, stem_len, 0);
    uint64_t idx_hash = 0;
    bool idx_hash_ready = false;
    uint32_t mask = FS_EXT_BIT_NONE;

    for (const searchpath_t *search = fs_searchpaths; search; search = search->next) {
        if ((flags & search->mode & FS_PATH_MASK) == 0 ||
            (flags & search->mode & FS_DIR_MASK) == 0) {
            continue;
        }
        if (search->pack) {
            if ((flags & FS_TYPE_MASK) == FS_TYPE_REAL) {
                continue;
            }
            mask |= pack_query_stem_exts(search->pack, normalized, stem_len, pak_hash);
        } else {
            if ((flags & FS_TYPE_MASK) == FS_TYPE_PAK) {
                continue;
            }
            if (!fs_dir_index || !fs_dir_index->integer ||
                !search->dir_index || search->dir_index_dirty ||
                !FS_DirIndex_IsValid(search->dir_index)) {
                return UINT32_MAX;
            }
            if (!idx_hash_ready) {
                idx_hash = FS_DirIndex_HashPreNormalized(normalized, stem_len);
                idx_hash_ready = true;
            }
            mask |= FS_DirIndex_QueryStemExtsPrehashed(search->dir_index, normalized, stem_len, idx_hash);
        }
    }
    return mask;
}

bool FS_HasAnyFileWithExt(uint32_t ext_mask, unsigned flags)
{
    if (!ext_mask) {
        return false;
    }
    if (!fs_searchpaths || !LIST_EMPTY(&fs_hard_links) || !LIST_EMPTY(&fs_soft_links)) {
        return true;
    }
    FS_RefreshDirtyDirIndices();
    flags = default_lookup_flags(flags);

    for (const searchpath_t *search = fs_searchpaths; search; search = search->next) {
        if ((flags & search->mode & FS_PATH_MASK) == 0 ||
            (flags & search->mode & FS_DIR_MASK) == 0) {
            continue;
        }
        if (search->pack) {
            if ((flags & FS_TYPE_MASK) == FS_TYPE_REAL) {
                continue;
            }
            if ((search->pack->all_ext_mask & ext_mask) != 0) {
                return true;
            }
        } else {
            if ((flags & FS_TYPE_MASK) == FS_TYPE_PAK) {
                continue;
            }
            if (!fs_dir_index || !fs_dir_index->integer ||
                !search->dir_index || search->dir_index_dirty ||
                !FS_DirIndex_IsValid(search->dir_index)) {
                return true;
            }
            if ((FS_DirIndex_AllExtMask(search->dir_index) & ext_mask) != 0) {
                return true;
            }
        }
    }
    return false;
}

/*
================
FS_RenameFile
================
*/
int FS_RenameFile(const char *from, const char *to)
{
    char frompath[MAX_OSPATH];
    char topath[MAX_OSPATH];
    int ret;

    if ((ret = build_absolute_path(frompath, from)))
        return ret;
    if ((ret = build_absolute_path(topath, to)))
        return ret;
#ifdef _WIN32
    if (!MoveFileExA(frompath, topath, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return Q_ERR(EIO);
#else
    if (rename(frompath, topath))
        return Q_ERRNO;
#endif

    // PERF-11: Invalidate gamedir loose-directory index after rename
    FS_InvalidateGameDirIndex();

    return Q_ERR_SUCCESS;
}

int FS_RemoveFile(const char *path)
{
    char fullpath[MAX_OSPATH];
    int ret;

    if ((ret = build_absolute_path(fullpath, path)))
        return ret;
    if (remove(fullpath))
        return Q_ERRNO;

    // PERF-11: Invalidate gamedir loose-directory index after removal
    FS_InvalidateGameDirIndex();

    return Q_ERR_SUCCESS;
}

bool FS_IsModActive(void)
{
    if (!fs_game || !fs_game->string[0])
        return false;
    return Q_stricmp(fs_game->string, FS_BaseGame()) != 0;
}

bool FS_ParallelIoEnabled(void)
{
    return !fs_parallel_io || fs_parallel_io->integer != 0;
}

int FS_LoadFileMallocParallelEx(const char *path, unsigned fs_flags, byte **out_buf, size_t *out_len)
{
    if (!path || !*path || !out_buf || !out_len || !fs_searchpaths) {
        return Q_ERR_INVALID_PATH;
    }
    *out_buf = NULL;
    *out_len = 0;

    char normalized[MAX_OSPATH];
    size_t namelen = FS_NormalizePathBuffer(normalized, path, sizeof(normalized));
    if (!namelen || namelen >= sizeof(normalized)) {
        return Q_ERR_INVALID_PATH;
    }

    if (!LIST_EMPTY(&fs_hard_links) &&
        expand_links(&fs_hard_links, normalized, &namelen) &&
        namelen >= sizeof(normalized)) {
        return Q_ERR_INVALID_PATH;
    }

    unsigned path_mask = fs_flags & FS_PATH_MASK;
    if (!path_mask || !fs_game || !fs_game->string[0]) {
        path_mask = FS_PATH_MASK;
    }

    bool tried_soft_link = false;
retry_soft_link:;

    uint32_t hash = Com_HashStringLen(normalized, namelen, 0);
    char lower_norm[MAX_OSPATH];
    if (namelen < sizeof(lower_norm)) {
        for (size_t i = 0; i < namelen; i++)
            lower_norm[i] = (char)Q_tolower(normalized[i]);
        lower_norm[namelen] = '\0';
    }
    uint64_t idx_hash = 0;
    bool idx_prepared = false;
    path_valid_t valid = PATH_NOT_CHECKED;

    for (searchpath_t *search = fs_searchpaths; search; search = search->next) {
        if ((path_mask & search->mode & FS_PATH_MASK) == 0)
            continue;
        if (search->pack) {
            if (namelen >= sizeof(lower_norm))
                continue;
            pack_t *pak = search->pack;
            packfile_t *entry = pak->file_hash[hash & (pak->hash_size - 1)];
            for (; entry; entry = entry->hash_next) {
                if (entry->namehash != hash || entry->namelen != namelen)
                    continue;
                if (!memcmp(pak->names + entry->nameofs, lower_norm, namelen)) {
                    if (entry->filelen < 0 || entry->filelen > MAX_LOADFILE)
                        return Q_ERR(EFBIG);
                    size_t flen = (size_t)entry->filelen;
                    byte *buf = malloc(flen + 1u);
                    if (!buf)
                        return Q_ERR(ENOMEM);
                    buf[flen] = 0;

                    if (pak->type == FS_BUILTIN) {
                        if (flen > 0) {
                            memcpy(buf, (const byte *)(uintptr_t)entry->filepos, flen);
                        }
                        *out_buf = buf;
                        *out_len = flen;
                        return (int)flen;
                    }

                    // Acquire a pooled per-pack worker FILE* handle to avoid repeated OS fopen/fclose
                    int fp_slot = -1;
                    FILE *fp = NULL;
                    for (int s = 0; s < FS_PARALLEL_POOL_SLOTS; s++) {
                        if (fs_try_acquire_slot(&pak->worker_fp_busy[s])) {
                            fp_slot = s;
                            fp = pak->worker_fps[s];
                            if (!fp) {
                                fp = fopen(pak->filename, "rb");
                                pak->worker_fps[s] = fp;
                            }
                            if (!fp) {
                                fs_release_slot(&pak->worker_fp_busy[s]);
                                fp_slot = -1;
                            }
                            break;
                        }
                    }
                    if (!fp) {
                        fp = fopen(pak->filename, "rb");
                        if (!fp) {
                            free(buf);
                            return Q_ERRNO;
                        }
                    }
#define RELEASE_PACK_FP() do { \
    if (fp_slot >= 0) { fs_release_slot(&pak->worker_fp_busy[fp_slot]); } \
    else { fclose(fp); } \
} while (0)

                    int64_t data_pos = entry->filepos;
#if USE_ZLIB
                    if (pak->type == FS_ZIP) {
                        long cached_ofs = fs_atomic_load_acquire(&entry->coherent_state);
                        if (cached_ofs < ZIP_SIZELOCALHEADER) {
                            int coh = check_header_coherency(fp, entry);
                            if (coh != Q_ERR_SUCCESS) {
                                RELEASE_PACK_FP();
                                free(buf);
                                return coh;
                            }
                            cached_ofs = fs_atomic_load_acquire(&entry->coherent_state);
                        }
                        data_pos += (int64_t)cached_ofs;
                    }
#endif
                    if (os_fseek(fp, data_pos, SEEK_SET)) {
                        RELEASE_PACK_FP();
                        free(buf);
                        return Q_ERRNO;
                    }
                    if (pak->type == FS_PAK && (entry->flags & PACKFILE_FLAG_DK_COMP)) {
                        if (flen == 0) {
                            RELEASE_PACK_FP();
                            *out_buf = buf;
                            *out_len = 0;
                            return 0;
                        }
                        if (entry->complen <= 0 || entry->complen > MAX_LOADFILE) {
                            RELEASE_PACK_FP();
                            free(buf);
                            return Q_ERR_INVALID_FORMAT;
                        }
                        size_t clen = (size_t)entry->complen;
                        byte *comp = malloc(clen);
                        if (!comp) {
                            RELEASE_PACK_FP();
                            free(buf);
                            return Q_ERR(ENOMEM);
                        }
                        if (fread(comp, 1, clen, fp) != clen) {
                            free(comp);
                            RELEASE_PACK_FP();
                            free(buf);
                            return Q_ERR_UNEXPECTED_EOF;
                        }
                        RELEASE_PACK_FP();
                        size_t written = 0;
                        bool ok = DK_DecompressPakEntry(comp, clen, buf, flen, &written);
                        free(comp);
                        if (!ok || written != flen) {
                            free(buf);
                            return Q_ERR_INVALID_FORMAT;
                        }
                        *out_buf = buf;
                        *out_len = flen;
                        return (int)flen;
                    }
                    if (pak->type == FS_PAK && (entry->flags & PACKFILE_FLAG_ADAT_COMP)) {
                        if (flen == 0) {
                            RELEASE_PACK_FP();
                            *out_buf = buf;
                            *out_len = 0;
                            return 0;
                        }
                        if (entry->complen <= 0 || entry->complen > MAX_LOADFILE) {
                            RELEASE_PACK_FP();
                            free(buf);
                            return Q_ERR_INVALID_FORMAT;
                        }
                        size_t clen = (size_t)entry->complen;
                        byte *comp = malloc(clen);
                        if (!comp) {
                            RELEASE_PACK_FP();
                            free(buf);
                            return Q_ERR(ENOMEM);
                        }
                        if (fread(comp, 1, clen, fp) != clen) {
                            free(comp);
                            RELEASE_PACK_FP();
                            free(buf);
                            return Q_ERR_UNEXPECTED_EOF;
                        }
                        RELEASE_PACK_FP();
                        bool ok = Anox_DecompressZlib(comp, clen, buf, flen);
                        free(comp);
                        if (!ok) {
                            free(buf);
                            return Q_ERR_INFLATE_FAILED;
                        }
                        *out_buf = buf;
                        *out_len = flen;
                        return (int)flen;
                    }
#if USE_ZLIB
                    if (pak->type == FS_ZIP && entry->compmtd) {
                        if (entry->complen < 0 || entry->complen > MAX_LOADFILE) {
                            RELEASE_PACK_FP();
                            free(buf);
                            return Q_ERR_BAD_COMPRESSION;
                        }
                        size_t clen = (size_t)entry->complen;
                        byte *comp = malloc(clen ? clen : 1u);
                        if (!comp) {
                            RELEASE_PACK_FP();
                            free(buf);
                            return Q_ERR(ENOMEM);
                        }
                        if (clen > 0 && fread(comp, 1, clen, fp) != clen) {
                            free(comp);
                            RELEASE_PACK_FP();
                            free(buf);
                            return Q_ERR_UNEXPECTED_EOF;
                        }
                        RELEASE_PACK_FP();
                        z_stream local_zs;
                        z_stream *zs = NULL;
                        int zs_slot = fs_acquire_parallel_zstream(&zs);
                        if (zs_slot < 0) {
                            memset(&local_zs, 0, sizeof(local_zs));
                            if (inflateInit2(&local_zs, -MAX_WBITS) != Z_OK) {
                                free(comp);
                                free(buf);
                                return Q_ERR_LIBRARY_ERROR;
                            }
                            zs = &local_zs;
                        }
                        zs->next_in = comp;
                        zs->avail_in = (uInt)clen;
                        zs->next_out = buf;
                        zs->avail_out = (uInt)flen;
                        int zret = inflate(zs, Z_FINISH);
                        size_t total_out = (size_t)zs->total_out;
                        if (zs_slot >= 0) {
                            fs_release_parallel_zstream(zs_slot);
                        } else {
                            inflateEnd(&local_zs);
                        }
                        free(comp);
                        if ((zret != Z_STREAM_END && zret != Z_OK) || total_out != flen) {
                            free(buf);
                            return Q_ERR_INFLATE_FAILED;
                        }
                        *out_buf = buf;
                        *out_len = flen;
                        return (int)flen;
                    }
#endif
                    if (flen > 0 && fread(buf, 1, flen, fp) != flen) {
                        RELEASE_PACK_FP();
                        free(buf);
                        return Q_ERR_UNEXPECTED_EOF;
                    }
                    RELEASE_PACK_FP();
#undef RELEASE_PACK_FP
                    *out_buf = buf;
                    *out_len = flen;
                    return (int)flen;
                }
            }
        } else {
            if (valid == PATH_NOT_CHECKED)
                valid = FS_ValidatePath(normalized);
            if (valid == PATH_INVALID)
                continue;
            if (fs_dir_index && fs_dir_index->integer &&
                search->dir_index && !search->dir_index_dirty &&
                FS_DirIndex_IsValid(search->dir_index) && namelen < sizeof(lower_norm)) {
                if (!idx_prepared) {
                    idx_hash = FS_DirIndex_HashPreNormalized(lower_norm, namelen);
                    idx_prepared = true;
                }
                if (!FS_DirIndex_ContainsPrehashed(search->dir_index, lower_norm, namelen, idx_hash)) {
#if USE_REF
                    R_LoadPerf_RecordVfsHit(false);
#endif
                    continue;
                }
#if USE_REF
                R_LoadPerf_RecordVfsHit(true);
#endif
            }
            char fullpath[MAX_OSPATH];
            if (Q_concat(fullpath, sizeof(fullpath), search->filename, "/", normalized) >= sizeof(fullpath))
                continue;
            FILE *fp = fopen(fullpath, "rb");
#ifndef _WIN32
            if (!fp && valid == PATH_MIXED_CASE) {
                Q_strlwr(fullpath + strlen(search->filename) + 1);
                fp = fopen(fullpath, "rb");
            }
            if (!fp) {
                char resolved[MAX_OSPATH];
                if (FS_ResolveCaseInsensitivePath(search->filename, normalized, resolved, sizeof(resolved))) {
                    fp = fopen(resolved, "rb");
                }
            }
#endif
            if (!fp)
                continue;
            file_info_t fp_info;
            if (get_fp_info(fp, &fp_info) != Q_ERR_SUCCESS) {
                fclose(fp);
                continue;
            }
            if (os_fseek(fp, 0, SEEK_END)) {
                fclose(fp);
                continue;
            }
            int64_t flen64 = os_ftell(fp);
            if (flen64 < 0 || flen64 > MAX_LOADFILE || os_fseek(fp, 0, SEEK_SET)) {
                fclose(fp);
                return Q_ERR(EFBIG);
            }
            size_t flen = (size_t)flen64;
            byte *buf = malloc(flen + 1u);
            if (!buf) {
                fclose(fp);
                return Q_ERR(ENOMEM);
            }
            buf[flen] = 0;
            if (flen > 0 && fread(buf, 1, flen, fp) != flen) {
                fclose(fp);
                free(buf);
                return Q_ERR_UNEXPECTED_EOF;
            }
            fclose(fp);
            *out_buf = buf;
            *out_len = flen;
            return (int)flen;
        }
    }
    if (!tried_soft_link && !LIST_EMPTY(&fs_soft_links)) {
        tried_soft_link = true;
        if (expand_links(&fs_soft_links, normalized, &namelen)) {
            if (!namelen || namelen >= sizeof(normalized)) {
                return Q_ERR_INVALID_PATH;
            }
            goto retry_soft_link;
        }
    }
    return Q_ERR(ENOENT);
}

int FS_LoadFileMallocParallel(const char *path, byte **out_buf, size_t *out_len)
{
    return FS_LoadFileMallocParallelEx(path, FS_PATH_ANY, out_buf, out_len);
}

/*
================
FS_FPrintf
================
*/
int FS_FPrintf(qhandle_t f, const char *format, ...)
{
    va_list argptr;
    char string[MAXPRINTMSG];
    size_t len;

    va_start(argptr, format);
    len = Q_vsnprintf(string, sizeof(string), format, argptr);
    va_end(argptr);

    if (len >= sizeof(string)) {
        return Q_ERR_STRING_TRUNCATED;
    }

    return FS_Write(string, len, f);
}

static void pack_free(pack_t *pack)
{
    for (int i = 0; i < FS_PARALLEL_POOL_SLOTS; i++) {
        if (pack->worker_fps[i]) {
            fclose(pack->worker_fps[i]);
            pack->worker_fps[i] = NULL;
        }
    }
    if (pack->fp)
        fclose(pack->fp);
    Z_Free(pack->stem_slots);
    Z_Free(pack->names);
    Z_Free(pack->file_hash);
    Z_Free(pack->files);
    Z_Free(pack);
}

// references pack_t instance
static pack_t *pack_get(pack_t *pack)
{
    pack->refcount++;
    return pack;
}

// dereferences pack_t instance
static void pack_put(pack_t *pack)
{
    if (!pack) {
        return;
    }
    Q_assert(pack->refcount > 0);
    if (!--pack->refcount) {
        FS_DPrintf("Freeing packfile %s\n", pack->filename);
        pack_free(pack);
    }
}

// allocates pack_t instance along with filenames
static pack_t *pack_alloc(FILE *fp, filetype_t type, const char *name,
                          unsigned num_files, size_t names_len)
{
    pack_t *pack;
    size_t len;

    len = strlen(name);
    pack = FS_Malloc(sizeof(*pack) + len + 1);
    pack->type = type;
    pack->refcount = 0;
    pack->fp = fp;
    pack->num_files = num_files;
    pack->files = FS_Mallocz(num_files * sizeof(pack->files[0]));
    pack->hash_size = 0;
    pack->file_hash = NULL;
    pack->stem_slots = NULL;
    pack->stem_cap = 0;
    pack->all_ext_mask = FS_EXT_BIT_NONE;
    pack->names = FS_Malloc(names_len);
    memset(pack->worker_fps, 0, sizeof(pack->worker_fps));
    memset((void *)pack->worker_fp_busy, 0, sizeof(pack->worker_fp_busy));
    memcpy(pack->filename, name, len + 1);

    return pack;
}

// allocates hash table + stem->ext_mask table and inserts all filenames in a single pass
static void pack_calc_hashes(pack_t *pack)
{
    packfile_t *file;
    unsigned i;

    pack->hash_size = Q_npot32(pack->num_files ? pack->num_files : 1u);
    pack->file_hash = FS_Mallocz(pack->hash_size * sizeof(pack->file_hash[0]));
    unsigned hash_mask = pack->hash_size - 1u;

    unsigned stem_cap = pack->hash_size;
    if (stem_cap < 16u) {
        stem_cap = 16u;
    } else if ((uint64_t)pack->num_files * 10u >= (uint64_t)stem_cap * 7u && stem_cap < (1u << 26)) {
        stem_cap <<= 1;
    }
    pack->stem_cap = stem_cap;
    pack->stem_slots = FS_Mallocz(stem_cap * sizeof(pack->stem_slots[0]));
    pack->all_ext_mask = FS_EXT_BIT_NONE;
    unsigned stem_mask = stem_cap - 1u;

    for (i = 0, file = pack->files; i < pack->num_files; i++, file++) {
        char *name = pack->names + file->nameofs;
        unsigned namelen = file->namelen;
        int last_slash = -1;
        int last_dot = -1;

        for (unsigned j = 0; j < namelen; j++) {
            unsigned char c = (unsigned char)name[j];
            if (c >= 'A' && c <= 'Z') {
                c = (unsigned char)(c - 'A' + 'a');
                name[j] = (char)c;
            }
            if (c == '/') {
                last_slash = (int)j;
            } else if (c == '.') {
                last_dot = (int)j;
            }
        }

        uint32_t full_hash = Com_HashStringLen(name, namelen, 0);
        file->namehash = full_hash;
        unsigned bucket = full_hash & hash_mask;
        file->hash_next = pack->file_hash[bucket];
        pack->file_hash[bucket] = file;

        if (last_dot > 0 && last_dot > last_slash) {
            uint32_t ext_bit = FS_DirIndex_ExtBit(name + last_dot + 1);
            if (ext_bit != FS_EXT_BIT_NONE) {
                pack->all_ext_mask |= ext_bit;
                size_t stem_len = (size_t)last_dot;
                uint32_t sh = Com_HashStringLen(name, stem_len, 0);
                unsigned spos = sh & stem_mask;
                for (unsigned probe = 0; probe < stem_cap; probe++) {
                    pack_stem_slot_t *ss = &pack->stem_slots[spos];
                    if (!ss->occupied) {
                        ss->hash = sh;
                        ss->nameofs = file->nameofs;
                        ss->stem_len = (uint16_t)stem_len;
                        ss->ext_mask = ext_bit;
                        ss->occupied = 1u;
                        break;
                    }
                    if (ss->hash == sh && ss->stem_len == (uint16_t)stem_len &&
                        !memcmp(pack->names + ss->nameofs, name, stem_len)) {
                        ss->ext_mask |= ext_bit;
                        break;
                    }
                    spos = (spos + 1u) & stem_mask;
                }
            }
        }
    }
}

static pack_t *load_spak_file(FILE *fp, const char *packfile, const dpackheader_t *hdr)
{
    uint32_t dirofs = LittleLong(hdr->dirofs);
    uint32_t dirlen = LittleLong(hdr->dirlen);
    int64_t filesize;

    if (os_fseek(fp, 0, SEEK_END) || (filesize = os_ftell(fp)) < (int64_t)sizeof(*hdr)) {
        Com_SetLastError("Determining archive size failed");
        return NULL;
    }

    if (dirlen == 0 || (dirlen % SIN_SPAK_ENTRY_SIZE) != 0) {
        Com_SetLastError("Bad SPAK directory length");
        return NULL;
    }

    unsigned num_files = dirlen / SIN_SPAK_ENTRY_SIZE;
    if (num_files < 1 || num_files > SIN_MAX_PACK_FILES) {
        Com_SetLastError("Bad SPAK file count");
        return NULL;
    }

    if ((uint64_t)dirofs + dirlen > (uint64_t)filesize) {
        Com_SetLastError("SPAK directory out of bounds");
        return NULL;
    }

    if (os_fseek(fp, (int64_t)dirofs, SEEK_SET)) {
        Com_SetLastError("Seeking to SPAK directory failed");
        return NULL;
    }

    sin_spak_entry_t *info = FS_AllocTempMem(dirlen);
    if (!fread(info, dirlen, 1, fp)) {
        Com_SetLastError("Reading SPAK directory failed");
        FS_FreeTempMem(info);
        return NULL;
    }

    size_t names_len = 0;
    for (unsigned i = 0; i < num_files; i++) {
        uint32_t fpos = LittleLong(info[i].filepos);
        uint32_t flen = LittleLong(info[i].filelen);
        if ((uint64_t)fpos + flen > (uint64_t)filesize) {
            Com_SetLastError("SPAK entry out of bounds");
            FS_FreeTempMem(info);
            return NULL;
        }
        info[i].filepos = fpos;
        info[i].filelen = flen;
        names_len += Q_strnlen(info[i].name, sizeof(info[i].name)) + 1;
    }

    pack_t *pack = pack_alloc(fp, FS_PAK, packfile, num_files, names_len);
    packfile_t *file = pack->files;
    char *name = pack->names;
    for (unsigned i = 0; i < num_files; i++) {
        size_t len = Q_strnlen(info[i].name, sizeof(info[i].name));
        memcpy(name, info[i].name, len);
        name[len] = 0;

        file->namelen = FS_NormalizePath(name);
        file->nameofs = name - pack->names;
        name += file->namelen + 1;

        file->filepos = info[i].filepos;
        file->filelen = info[i].filelen;
        file->complen = file->filelen;
        file->compmtd = 0;
        file->flags = PACKFILE_FLAG_COHERENT;
        file++;
    }

    pack_calc_hashes(pack);
    FS_DPrintf("%s (SPAK): %u files, %u hash\n", packfile, pack->num_files, pack->hash_size);
    FS_FreeTempMem(info);
    return pack;
}

static pack_t *load_srpk_file(FILE *fp, const char *packfile)
{
    byte hdr[SIN_SRPK_HEADER_SIZE];
    int64_t filesize;

    if (os_fseek(fp, 0, SEEK_END) || (filesize = os_ftell(fp)) < SIN_SRPK_HEADER_SIZE) {
        Com_SetLastError("SRPK archive too small");
        return NULL;
    }
    if (os_fseek(fp, 0, SEEK_SET) || !fread(hdr, sizeof(hdr), 1, fp)) {
        Com_SetLastError("Reading SRPK header failed");
        return NULL;
    }

    uint32_t version = RL32(hdr + 4);
    uint64_t entries_ofs = RL64(hdr + 8);
    uint64_t names_ofs = RL64(hdr + 16);
    uint32_t entry_count = RL32(hdr + 24);
    uint32_t names_size = RL32(hdr + 28);

    if (version != 0 || entry_count < 1 || entry_count > SIN_MAX_PACK_FILES ||
        names_size < 2 || names_size > 16u * 1024u * 1024u) {
        Com_SetLastError("Invalid SRPK header fields");
        return NULL;
    }

    uint64_t entries_bytes = (uint64_t)entry_count * SIN_SRPK_ENTRY_SIZE;
    if (entries_ofs > (uint64_t)filesize || entries_bytes > (uint64_t)filesize - entries_ofs ||
        names_ofs > (uint64_t)filesize || (uint64_t)names_size > (uint64_t)filesize - names_ofs) {
        Com_SetLastError("SRPK directory out of bounds");
        return NULL;
    }

    char *raw_names = FS_AllocTempMem(names_size);
    if (os_fseek(fp, (int64_t)names_ofs, SEEK_SET) || !fread(raw_names, names_size, 1, fp)) {
        Com_SetLastError("Reading SRPK names failed");
        FS_FreeTempMem(raw_names);
        return NULL;
    }

    byte *raw_entries = FS_AllocTempMem((size_t)entries_bytes);
    if (os_fseek(fp, (int64_t)entries_ofs, SEEK_SET) || !fread(raw_entries, (size_t)entries_bytes, 1, fp)) {
        Com_SetLastError("Reading SRPK entries failed");
        FS_FreeTempMem(raw_entries);
        FS_FreeTempMem(raw_names);
        return NULL;
    }

    size_t names_len = 0;
    for (uint32_t i = 0; i < entry_count; i++) {
        const byte *rec = raw_entries + (size_t)i * SIN_SRPK_ENTRY_SIZE;
        uint64_t fpos = RL64(rec + 0);
        uint32_t flen = RL32(rec + 8);
        uint32_t nofs = RL32(rec + 12);
        if (fpos > (uint64_t)filesize || (uint64_t)flen > (uint64_t)filesize - fpos ||
            nofs >= names_size) {
            Com_SetLastError("SRPK entry out of bounds");
            FS_FreeTempMem(raw_entries);
            FS_FreeTempMem(raw_names);
            return NULL;
        }
        size_t max_nlen = names_size - nofs;
        size_t nlen = Q_strnlen(raw_names + nofs, max_nlen);
        if (nlen == 0 || nlen >= max_nlen || nlen > 250) {
            Com_SetLastError("Bad SRPK entry name");
            FS_FreeTempMem(raw_entries);
            FS_FreeTempMem(raw_names);
            return NULL;
        }
        names_len += nlen + 1;
    }

    pack_t *pack = pack_alloc(fp, FS_PAK, packfile, entry_count, names_len);
    packfile_t *file = pack->files;
    char *name = pack->names;
    for (uint32_t i = 0; i < entry_count; i++) {
        const byte *rec = raw_entries + (size_t)i * SIN_SRPK_ENTRY_SIZE;
        uint64_t fpos = RL64(rec + 0);
        uint32_t flen = RL32(rec + 8);
        uint32_t nofs = RL32(rec + 12);
        size_t len = strlen(raw_names + nofs);
        memcpy(name, raw_names + nofs, len + 1);

        file->namelen = FS_NormalizePath(name);
        file->nameofs = name - pack->names;
        name += file->namelen + 1;

        file->filepos = (int64_t)fpos;
        file->filelen = (int64_t)flen;
        file->complen = file->filelen;
        file->compmtd = 0;
        file->flags = PACKFILE_FLAG_COHERENT;
        file++;
    }

    pack_calc_hashes(pack);
    FS_DPrintf("%s (SRPK): %u files, %u hash\n", packfile, pack->num_files, pack->hash_size);
    FS_FreeTempMem(raw_entries);
    FS_FreeTempMem(raw_names);
    return pack;
}

// Loads the header and directory, adding the files at the beginning
// of the list so they override previous pack files.
static pack_t *load_pak_file(const char *packfile)
{
    dpackheader_t   header;
    packfile_t      *file;
    dpackfile_t     *dfile;
    unsigned        i, num_files;
    char            *name;
    size_t          len, names_len;
    pack_t          *pack;
    FILE            *fp;
    dpackfile_t     *info;

    fp = fopen(packfile, "rb");
    if (!fp) {
        Com_SetLastError(strerror(errno));
        return NULL;
    }

    if (!fread(&header, sizeof(header), 1, fp)) {
        Com_SetLastError("Reading header failed");
        goto fail1;
    }

    uint32_t ident = LittleLong(header.ident);
    if (ident == SIN_SPAK_IDENT || ident == SIN_SRPK_IDENT) {
        const fntech2_game_profile_t *profile = Com_ActiveGameProfile();
        if (!profile || (profile->archive_flags & FNTECH2_ARCHIVE_SIN) == 0u) {
            Com_SetLastError("SiN archive rejected by active game profile");
            goto fail1;
        }
        pack = (ident == SIN_SPAK_IDENT) ? load_spak_file(fp, packfile, &header)
                                         : load_srpk_file(fp, packfile);
        if (!pack)
            goto fail1;
        return pack;
    }

    if (ident != IDPAKHEADER) {
        Com_SetLastError("Bad header ident");
        goto fail1;
    }

    header.dirlen = LittleLong(header.dirlen);
    if (header.dirlen % sizeof(dpackfile_t)) {
        Com_SetLastError("Bad directory length");
        goto fail1;
    }

    num_files = header.dirlen / sizeof(dpackfile_t);
    if (num_files < 1) {
        Com_SetLastError("No files");
        goto fail1;
    }
    if (num_files > MAX_FILES_IN_PACK) {
        Com_SetLastError("Too many files");
        goto fail1;
    }

    header.dirofs = LittleLong(header.dirofs);
    if (header.dirofs > INT32_MAX) {
        Com_SetLastError("Bad directory offset");
        goto fail1;
    }
    if (os_fseek(fp, header.dirofs, SEEK_SET)) {
        Com_SetLastError("Seeking to directory failed");
        goto fail1;
    }
    info = FS_AllocTempMem(header.dirlen);
    if (!fread(info, header.dirlen, 1, fp)) {
        Com_SetLastError("Reading directory failed");
        goto fail2;
    }

    names_len = 0;
    for (i = 0, dfile = info; i < num_files; i++, dfile++) {
        dfile->filepos = LittleLong(dfile->filepos);
        dfile->filelen = LittleLong(dfile->filelen);
        if (dfile->filelen > INT32_MAX || dfile->filepos > INT32_MAX - dfile->filelen) {
            Com_SetLastError("File length or position too big");
            goto fail2;
        }
        names_len += Q_strnlen(dfile->name, sizeof(dfile->name)) + 1;
    }

// allocate the pack
    pack = pack_alloc(fp, FS_PAK, packfile, num_files, names_len);

// parse the directory
    file = pack->files;
    name = pack->names;
    for (i = 0, dfile = info; i < num_files; i++, dfile++) {
        len = Q_strnlen(dfile->name, sizeof(dfile->name));
        memcpy(name, dfile->name, len);
        name[len] = 0;

        file->namelen = FS_NormalizePath(name);
        file->nameofs = name - pack->names;
        name += file->namelen + 1;

        file->filepos = dfile->filepos;
        file->filelen = dfile->filelen;
        file->complen = file->filelen;
        file->compmtd = 0;
        file->flags = PACKFILE_FLAG_COHERENT;
        file++;
    }

    pack_calc_hashes(pack);

    FS_DPrintf("%s: %u files, %u hash\n",
               packfile, pack->num_files, pack->hash_size);

    FS_FreeTempMem(info);
    return pack;

fail2:
    FS_FreeTempMem(info);
fail1:
    fclose(fp);
    return NULL;
}

// Loads a Daikatana 72-byte PACK archive (with optional RLE/back-ref compression).
static pack_t *load_dkpak_file(const char *packfile)
{
    dpackheader_t   header;
    packfile_t      *file;
    unsigned        i, num_files;
    char            *name;
    size_t          len, names_len;
    pack_t          *pack;
    FILE            *fp;
    byte            *raw_dir;
    int64_t         file_size;

    fp = fopen(packfile, "rb");
    if (!fp) {
        Com_SetLastError(strerror(errno));
        return NULL;
    }

    if (os_fseek(fp, 0, SEEK_END)) {
        Com_SetLastError("Seeking to end failed");
        goto fail1;
    }
    file_size = os_ftell(fp);
    if (file_size < (int64_t)sizeof(header) || os_fseek(fp, 0, SEEK_SET)) {
        Com_SetLastError("Reading header failed");
        goto fail1;
    }

    if (!fread(&header, sizeof(header), 1, fp)) {
        Com_SetLastError("Reading header failed");
        goto fail1;
    }

    if (LittleLong(header.ident) != IDPAKHEADER) {
        Com_SetLastError("Bad header ident");
        goto fail1;
    }

    header.dirlen = LittleLong(header.dirlen);
    if (header.dirlen == 0 || (header.dirlen % DKPAK_ENTRY_SIZE) != 0) {
        Com_SetLastError("Bad Daikatana directory length");
        goto fail1;
    }

    num_files = header.dirlen / DKPAK_ENTRY_SIZE;
    if (num_files < 1 || num_files > MAX_FILES_IN_PACK) {
        Com_SetLastError("Invalid Daikatana file count");
        goto fail1;
    }

    header.dirofs = LittleLong(header.dirofs);
    if (header.dirofs > INT32_MAX || (int64_t)header.dirofs + (int64_t)header.dirlen > file_size) {
        Com_SetLastError("Bad Daikatana directory offset");
        goto fail1;
    }
    if (os_fseek(fp, header.dirofs, SEEK_SET)) {
        Com_SetLastError("Seeking to directory failed");
        goto fail1;
    }

    raw_dir = FS_AllocTempMem(header.dirlen);
    if (!fread(raw_dir, header.dirlen, 1, fp)) {
        Com_SetLastError("Reading directory failed");
        goto fail2;
    }

    names_len = 0;
    for (i = 0; i < num_files; i++) {
        const byte *rec = raw_dir + (size_t)i * DKPAK_ENTRY_SIZE;
        uint32_t fpos = RL32(rec + 56);
        uint32_t flen = RL32(rec + 60);
        uint32_t clen = RL32(rec + 64);
        uint32_t comp = RL32(rec + 68);
        if (comp > 1u || flen > INT32_MAX || clen > INT32_MAX) {
            Com_SetLastError("Bad Daikatana pak entry header");
            goto fail2;
        }
        uint32_t stored = comp ? clen : flen;
        if ((int64_t)fpos + (int64_t)stored > file_size) {
            Com_SetLastError("Daikatana pak entry out of bounds");
            goto fail2;
        }
        names_len += Q_strnlen((const char *)rec, DKPAK_NAME_LEN) + 1;
    }

    pack = pack_alloc(fp, FS_PAK, packfile, num_files, names_len);
    file = pack->files;
    name = pack->names;
    for (i = 0; i < num_files; i++) {
        const byte *rec = raw_dir + (size_t)i * DKPAK_ENTRY_SIZE;
        len = Q_strnlen((const char *)rec, DKPAK_NAME_LEN);
        memcpy(name, rec, len);
        name[len] = 0;

        file->namelen = FS_NormalizePath(name);
        file->nameofs = (uint32_t)(name - pack->names);
        name += file->namelen + 1;

        file->filepos = RL32(rec + 56);
        file->filelen = RL32(rec + 60);
        bool dk_comp = (RL32(rec + 68) != 0);
        file->complen = dk_comp ? (int64_t)RL32(rec + 64) : file->filelen;
        file->compmtd = 0;
        file->flags = PACKFILE_FLAG_COHERENT | (dk_comp ? PACKFILE_FLAG_DK_COMP : 0u);
        file++;
    }

    pack_calc_hashes(pack);
    FS_DPrintf("%s (Daikatana 72B): %u files, %u hash\n",
               packfile, pack->num_files, pack->hash_size);
    FS_FreeTempMem(raw_dir);
    return pack;

fail2:
    FS_FreeTempMem(raw_dir);
fail1:
    fclose(fp);
    return NULL;
}

// Loads an Anachronox ADAT (.dat) archive file.
static pack_t *load_adat_file(const char *packfile)
{
    byte            header[ANOX_ADAT_HEADER_SIZE];
    byte            *raw_dir = NULL;
    uint32_t        dirofs = 0, dirlen = 0, num_files = 0;
    packfile_t      *file;
    char            *name;
    size_t          names_len = 0;
    pack_t          *pack = NULL;
    int64_t         file_size;
    FILE            *fp;

    fp = fopen(packfile, "rb");
    if (!fp) {
        Com_SetLastError(Q_ErrorString(Q_ERRNO));
        return NULL;
    }

    if (os_fseek(fp, 0, SEEK_END)) {
        Com_SetLastError("Seeking to end failed");
        goto fail1;
    }
    file_size = os_ftell(fp);
    if (file_size < (int64_t)ANOX_ADAT_HEADER_SIZE || os_fseek(fp, 0, SEEK_SET)) {
        Com_SetLastError("Reading ADAT header failed");
        goto fail1;
    }
    if (fread(header, 1, sizeof(header), fp) != sizeof(header)) {
        Com_SetLastError("Reading ADAT header failed");
        goto fail1;
    }
    if (!Anox_ValidateAdatHeader(header, (uint64_t)file_size, &dirofs, &dirlen, &num_files)) {
        Com_SetLastError("Invalid ADAT archive header");
        goto fail1;
    }
    if (num_files > MAX_FILES_IN_PACK) {
        Com_SetLastError("Too many files in ADAT archive");
        goto fail1;
    }
    if (os_fseek(fp, (int64_t)dirofs, SEEK_SET)) {
        Com_SetLastError("Seeking to ADAT directory failed");
        goto fail1;
    }

    raw_dir = FS_AllocTempMem(dirlen);
    if (fread(raw_dir, 1, dirlen, fp) != dirlen) {
        Com_SetLastError("Reading ADAT directory failed");
        goto fail2;
    }

    const char *vprefix = Anox_AdatVirtualPrefix(packfile);
    size_t vprefix_len = vprefix ? strlen(vprefix) : 0;

    unsigned valid_count = 0;
    for (uint32_t i = 0; i < num_files; i++) {
        anox_adat_entry_t entry;
        if (!Anox_ParseAdatEntry(raw_dir + (size_t)i * ANOX_ADAT_ENTRY_SIZE,
                                 (uint64_t)file_size, &entry)) {
            Com_SetLastError("Corrupt ADAT directory entry");
            goto fail2;
        }
        bool add_prefix = vprefix && vprefix_len > 0 &&
                          Q_stricmpn(entry.name, vprefix, vprefix_len) != 0;
        size_t full_len = (add_prefix ? vprefix_len : 0) + strlen(entry.name);
        if (full_len >= 255)
            continue;
        names_len += full_len + 1;
        valid_count++;
    }

    if (valid_count == 0) {
        Com_SetLastError("Empty ADAT archive");
        goto fail2;
    }

    pack = pack_alloc(fp, FS_PAK, packfile, valid_count, names_len);
    file = pack->files;
    name = pack->names;
    for (uint32_t i = 0; i < num_files; i++) {
        anox_adat_entry_t entry;
        if (!Anox_ParseAdatEntry(raw_dir + (size_t)i * ANOX_ADAT_ENTRY_SIZE,
                                 (uint64_t)file_size, &entry))
            continue;
        bool add_prefix = vprefix && vprefix_len > 0 &&
                          Q_stricmpn(entry.name, vprefix, vprefix_len) != 0;
        size_t elen = strlen(entry.name);
        size_t full_len = (add_prefix ? vprefix_len : 0) + elen;
        if (full_len >= 255)
            continue;

        if (add_prefix) {
            memcpy(name, vprefix, vprefix_len);
            memcpy(name + vprefix_len, entry.name, elen);
        } else {
            memcpy(name, entry.name, elen);
        }
        name[full_len] = 0;

        file->namelen = FS_NormalizePath(name);
        file->nameofs = (uint32_t)(name - pack->names);
        name += file->namelen + 1;

        file->filepos = entry.filepos;
        file->filelen = entry.uncomp_len;
        bool adat_comp = (entry.comp_len > 0u);
        file->complen = adat_comp ? (int64_t)entry.comp_len : file->filelen;
        file->compmtd = 0;
        file->flags = PACKFILE_FLAG_COHERENT | (adat_comp ? PACKFILE_FLAG_ADAT_COMP : 0u);
        file++;
    }

    pack_calc_hashes(pack);
    FS_DPrintf("%s (ADAT): %u files, %u hash\n",
               packfile, pack->num_files, pack->hash_size);
    FS_FreeTempMem(raw_dir);
    return pack;

fail2:
    FS_FreeTempMem(raw_dir);
fail1:
    fclose(fp);
    return NULL;
}

// Loads the built-in "pak".
static pack_t *load_builtin_file(void)
{
    packfile_t      *file;
    unsigned        i, num_files;
    char            *name;
    size_t          len, names_len;
    pack_t          *pack;

    num_files = q_countof(builtin_files) - 1;
    if (num_files < 1) {
        Com_DWPrintf("%s: no builtin files\n", __func__);
        goto fail1;
    }
    if (num_files > MAX_FILES_IN_PACK) {
        Com_SetLastError("Too many files");
        goto fail1;
    }

    const builtin_file_t *dfile;

    names_len = 0;
    for (i = 0, dfile = builtin_files; i < num_files; i++, dfile++) {
        names_len += strlen(dfile->name) + 1;
    }

// allocate the pack
    pack = pack_alloc(NULL, FS_BUILTIN, "builtin", num_files, names_len);

// parse the directory
    file = pack->files;
    name = pack->names;
    for (i = 0, dfile = builtin_files; i < num_files; i++, dfile++) {
        len = strlen(dfile->name);
        memcpy(name, dfile->name, len);
        name[len] = 0;

        file->namelen = FS_NormalizePath(name);
        file->nameofs = name - pack->names;
        name += file->namelen + 1;

        file->filepos = (int64_t) (ptrdiff_t) dfile->data;
        file->filelen = *dfile->length_ptr;
        file->complen = file->filelen;
        file->compmtd = 0;
        file->flags = PACKFILE_FLAG_COHERENT;
        file++;
    }

    pack_calc_hashes(pack);

    FS_DPrintf("%s: %u files, %u hash\n",
               "builtin", pack->num_files, pack->hash_size);

    return pack;

fail1:
    return NULL;
}

#if USE_ZLIB

static int64_t search_central_header(FILE *fp)
{
    uint32_t magic;
    int64_t ret, read_pos;
    int read_size;

    // fast case (no global comment)
    if (os_fseek(fp, -ZIP_SIZECENTRALHEADER, SEEK_END))
        return 0;
    ret = os_ftell(fp);
    if (ret < 0)
        return 0;
    if (!fread(&magic, sizeof(magic), 1, fp))
        return 0;
    if (LittleLong(magic) == ZIP_ENDHEADERMAGIC)
        return ret;

    // slow generic case (global comment of unknown length)
    read_size = (int)min(ret, (int64_t)0xffff);
    if (read_size <= 0)
        return 0;
    read_pos = ret - read_size;

    if (os_fseek(fp, read_pos, SEEK_SET))
        return 0;
    byte *buf = FS_AllocTempMem((size_t)read_size);
    if (!fread(buf, read_size, 1, fp)) {
        FS_FreeTempMem(buf);
        return 0;
    }

    int64_t found = 0;
    for (int i = read_size - 1; i >= 0; i--) {
        magic = (magic << 8) | buf[i];
        if (magic == ZIP_ENDHEADERMAGIC) {
            found = read_pos + i;
            break;
        }
    }

    FS_FreeTempMem(buf);
    return found;
}

static int64_t search_central_header64(FILE *fp, int64_t header_pos)
{
    byte header[ZIP_SIZECENTRALLOCATOR64];
    uint32_t magic;
    int64_t pos;

    if (header_pos < sizeof(header))
        return 0;
    if (os_fseek(fp, header_pos - sizeof(header), SEEK_SET))
        return 0;
    if (!fread(header, sizeof(header), 1, fp))
        return 0;
    if (RL32(&header[0]) != ZIP_LOCATOR64MAGIC)
        return 0;
    if (RL32(&header[4]) != 0)
        return 0;
    if (RL32(&header[16]) != 1)
        return 0;
    // FIXME: this won't work if there is prepended data
    pos = RL64(&header[8]);
    if (os_fseek(fp, pos, SEEK_SET))
        return 0;
    if (!fread(&magic, sizeof(magic), 1, fp))
        return 0;
    if (LittleLong(magic) != ZIP_ENDHEADER64MAGIC)
        return 0;
    return pos;
}

static bool parse_zip64_extra_data(packfile_t *file, const byte *buf, int size)
{
    int need =
        (file->filelen == UINT32_MAX) +
        (file->complen == UINT32_MAX) +
        (file->filepos == UINT32_MAX);

    if (size < need * 8)
        return false;

    if (file->filelen == UINT32_MAX)
        file->filelen = RL64(buf), buf += 8;

    if (file->complen == UINT32_MAX)
        file->complen = RL64(buf), buf += 8;

    if (file->filepos == UINT32_MAX)
        file->filepos = RL64(buf), buf += 8;

    return true;
}

static bool parse_extra_data_mem(packfile_t *file, const byte *buf, int xtra_size)
{
    int pos = 0;
    while (pos + 4 < xtra_size) {
        int id   = RL16(&buf[pos+0]);
        int size = RL16(&buf[pos+2]);
        if (pos + 4 + size > xtra_size)
            break;
        if (id == 0x0001)
            return parse_zip64_extra_data(file, &buf[pos+4], size);
        pos += 4 + size;
    }
    return false;
}

static bool parse_extra_data(const pack_t *pack, packfile_t *file, int xtra_size)
{
    if (xtra_size <= 0 || xtra_size > 0xffff)
        return false;

    byte *buf = FS_AllocTempMem((size_t)xtra_size);
    if (!fread(buf, xtra_size, 1, pack->fp)) {
        FS_FreeTempMem(buf);
        return false;
    }

    bool ok = parse_extra_data_mem(file, buf, xtra_size);
    FS_FreeTempMem(buf);
    return ok;
}

static bool get_file_info_mem(const byte **cur_p, const byte *end, packfile_t *file, char *name, size_t *len, bool zip64)
{
    const byte *cur = *cur_p;
    *len = 0;

    if ((size_t)(end - cur) < ZIP_SIZECENTRALDIRITEM) {
        Com_SetLastError("Reading central directory failed");
        return false;
    }

    if (RL32(&cur[0]) != ZIP_CENTRALHEADERMAGIC) {
        Com_SetLastError("Bad central directory magic");
        return false;
    }

    unsigned comp_mtd  = RL16(&cur[10]);
    unsigned comp_len  = RL32(&cur[20]);
    unsigned file_len  = RL32(&cur[24]);
    unsigned name_size = RL16(&cur[28]);
    unsigned xtra_size = RL16(&cur[30]);
    unsigned comm_size = RL16(&cur[32]);
    unsigned file_pos  = RL32(&cur[42]);

    cur += ZIP_SIZECENTRALDIRITEM;
    size_t tail = (size_t)name_size + (size_t)xtra_size + (size_t)comm_size;
    if ((size_t)(end - cur) < tail) {
        Com_SetLastError("Reading central directory failed");
        return false;
    }

    if (!file_len || !comp_len || !name_size || name_size >= MAX_QPATH) {
        *cur_p = cur + tail;
        return true;
    }

    file->compmtd = (uint16_t)comp_mtd;
    file->complen = comp_len;
    file->filelen = file_len;
    file->filepos = file_pos;
    memcpy(name, cur, name_size);
    name[name_size] = 0;

    if (file_pos == UINT32_MAX || file_len == UINT32_MAX || comp_len == UINT32_MAX) {
        if (!zip64) {
            Com_SetLastError("File length or position too big");
            return false;
        }
        if (!parse_extra_data_mem(file, cur + name_size, (int)xtra_size)) {
            Com_SetLastError("Parsing zip64 extra data failed");
            return false;
        }
    }

    file->namelen = FS_NormalizePath(name);
    *len = file->namelen + 1;
    *cur_p = cur + tail;
    return true;
}

static bool get_file_info(const pack_t *pack, packfile_t *file, char *name, size_t *len, bool zip64)
{
    unsigned comp_mtd, comp_len, file_len, name_size, xtra_size, comm_size, file_pos;
    byte header[ZIP_SIZECENTRALDIRITEM]; // we can't use a struct here because of packing

    *len = 0;

    if (!fread(header, sizeof(header), 1, pack->fp)) {
        Com_SetLastError("Reading central directory failed");
        return false;
    }

    // check the magic
    if (RL32(&header[0]) != ZIP_CENTRALHEADERMAGIC) {
        Com_SetLastError("Bad central directory magic");
        return false;
    }

    comp_mtd  = RL16(&header[10]);
    comp_len  = RL32(&header[20]);
    file_len  = RL32(&header[24]);
    name_size = RL16(&header[28]);
    xtra_size = RL16(&header[30]);
    comm_size = RL16(&header[32]);
    file_pos  = RL32(&header[42]);

    if (!file_len || !comp_len || !name_size || name_size >= MAX_QPATH) {
        goto skip; // skip directories and empty files
    }

    // fill in the info
    file->compmtd = comp_mtd;
    file->complen = comp_len;
    file->filelen = file_len;
    file->filepos = file_pos;
    if (!fread(name, name_size, 1, pack->fp)) {
        Com_SetLastError("Reading central directory failed");
        return false;
    }
    name[name_size] = 0;
    name_size = 0;

    if (file_pos == UINT32_MAX || file_len == UINT32_MAX || comp_len == UINT32_MAX) {
        if (!zip64) {
            Com_SetLastError("File length or position too big");
            return false;
        }
        if (!parse_extra_data(pack, file, xtra_size)) {
            Com_SetLastError("Parsing zip64 extra data failed");
            return false;
        }
        xtra_size = 0;
    }

    file->namelen = FS_NormalizePath(name);
    *len = file->namelen + 1;

skip:
    if (os_fseek(pack->fp, name_size + xtra_size + comm_size, SEEK_CUR)) {
        Com_SetLastError("Seeking to central directory failed");
        return false;
    }

    return true;
}

static pack_t *load_zip_file(const char *packfile)
{
    packfile_t      *file;
    char            *name;
    size_t          len, names_len;
    uint32_t        num_disk, num_disk_cd;
    uint64_t        num_files, num_files_cd, central_ofs, central_size, central_end;
    int64_t         header_pos, extra_bytes, zip64;
    pack_t          *pack;
    FILE            *fp;
    byte            header[ZIP_SIZECENTRALHEADER64];
    int             i, header_size;

    fp = fopen(packfile, "rb");
    if (!fp) {
        Com_SetLastError(strerror(errno));
        return NULL;
    }

    header_pos = search_central_header(fp);
    if (!header_pos) {
        Com_SetLastError("No central header found");
        goto fail2;
    }

    zip64 = search_central_header64(fp, header_pos);
    if (zip64) {
        header_pos = zip64;
        header_size = ZIP_SIZECENTRALHEADER64;
    } else {
        header_size = ZIP_SIZECENTRALHEADER;
    }

    if (os_fseek(fp, header_pos, SEEK_SET)) {
        Com_SetLastError("Seeking to central header failed");
        goto fail2;
    }
    if (!fread(header, header_size, 1, fp)) {
        Com_SetLastError("Reading central header failed");
        goto fail2;
    }

    if (zip64) {
        num_disk     = RL32(&header[16]);
        num_disk_cd  = RL32(&header[20]);
        num_files    = RL64(&header[24]);
        num_files_cd = RL64(&header[32]);
        central_size = RL64(&header[40]);
        central_ofs  = RL64(&header[48]);
    } else {
        num_disk     = RL16(&header[ 4]);
        num_disk_cd  = RL16(&header[ 6]);
        num_files    = RL16(&header[ 8]);
        num_files_cd = RL16(&header[10]);
        central_size = RL32(&header[12]);
        central_ofs  = RL32(&header[16]);
    }

    if (num_files_cd != num_files || num_disk_cd != 0 || num_disk != 0) {
        Com_SetLastError("Unsupported multi-part archive");
        goto fail2;
    }
    if (num_files_cd < 1) {
        Com_SetLastError("No files");
        goto fail2;
    }
    if (num_files_cd > ZIP_MAXFILES) {
        Com_SetLastError("Too many files");
        goto fail2;
    }

    central_end = central_ofs + central_size;
    if (central_end > header_pos || central_end < central_ofs) {
        Com_SetLastError("Bad central directory offset");
        goto fail2;
    }

// non-zero for sfx?
    extra_bytes = header_pos - central_end;
    if (extra_bytes) {
        Com_WPrintf("%s has %"PRId64" extra bytes at the beginning\n", packfile, extra_bytes);
    }

    if (os_fseek(fp, central_ofs + extra_bytes, SEEK_SET)) {
        Com_SetLastError("Seeking to central directory failed");
        goto fail2;
    }

// allocate the pack
    pack = pack_alloc(fp, FS_ZIP, packfile, num_files_cd, num_files_cd * MAX_QPATH);

// parse the directory (single bulk fread when central directory fits within 64 MiB)
    file = pack->files;
    name = pack->names;
    byte *cd_buf = NULL;
    if (central_size > 0 && central_size <= 64u * 1024u * 1024u) {
        cd_buf = FS_AllocTempMem((size_t)central_size);
        if (fread(cd_buf, 1, (size_t)central_size, fp) != (size_t)central_size) {
            FS_FreeTempMem(cd_buf);
            Com_SetLastError("Reading central directory failed");
            goto fail1;
        }
        const byte *cur = cd_buf;
        const byte *end = cd_buf + (size_t)central_size;
        for (i = 0; i < (int)num_files_cd; i++) {
            if (!get_file_info_mem(&cur, end, file, name, &len, zip64 != 0)) {
                FS_FreeTempMem(cd_buf);
                goto fail1;
            }
            if (len) {
                if (file->filepos > INT64_MAX - extra_bytes) {
                    FS_FreeTempMem(cd_buf);
                    Com_SetLastError("Bad file position");
                    goto fail1;
                }
                file->filepos += extra_bytes;
                file->flags = 0;
                file->nameofs = (uint32_t)(name - pack->names);

                file++;
                name += len;
            }
        }
        FS_FreeTempMem(cd_buf);
    } else {
        for (i = 0; i < (int)num_files_cd; i++) {
            if (!get_file_info(pack, file, name, &len, zip64 != 0)) {
                goto fail1;
            }
            if (len) {
                // fix absolute position
                if (file->filepos > INT64_MAX - extra_bytes) {
                    Com_SetLastError("Bad file position");
                    goto fail1;
                }
                file->filepos += extra_bytes;
                file->flags = 0;
                file->nameofs = (uint32_t)(name - pack->names);

                // advance pointers
                file++;
                name += len;
            }
        }
    }

    num_files = file - pack->files;
    names_len = name - pack->names;

    if (!num_files) {
        Com_SetLastError("No valid files");
        goto fail1;
    }

    pack->num_files = num_files;
    pack->files = Z_Realloc(pack->files, sizeof(pack->files[0]) * num_files);
    pack->names = Z_Realloc(pack->names, names_len);

    pack_calc_hashes(pack);

    FS_DPrintf("%s: %u files, %u skipped, %u hash%s\n",
               packfile, pack->num_files, (int)(num_files_cd - num_files),
               pack->hash_size, zip64 ? ", zip64" : "");

    return pack;

fail1:
    pack_free(pack);
    return NULL;

fail2:
    fclose(fp);
    return NULL;
}
#endif

// Sort archive files according to the active game profile's mount order.
// Entries sorted later are prepended later and therefore take higher priority.
static int pakcmp(const void *p1, const void *p2)
{
    const char *s1 = *(const char *const *)p1;
    const char *s2 = *(const char *const *)p2;

    return Com_GameManagerComparePaks(Com_ActiveGameProfile(), s1, s2);
}

// adds the directory to the head of the search path, optionally updating fs_gamedir,
// then loads and adds pak*.pak, then anything else in alphabetical order.
static void add_game_dir_ex(unsigned mode, const char *base, const char *game,
                            bool skip_if_not_exist, bool update_gamedir)
{
    searchpath_t    *search;
    pack_t          *pack;
    listfiles_t     list;
    int             i;
    char            dirpath[MAX_OSPATH];
    char            path[MAX_OSPATH];
    size_t          len;

    len = Q_concat(dirpath, sizeof(dirpath), base, "/", game);
    if (len >= sizeof(dirpath)) {
        Com_EPrintf("%s: refusing oversize path\n", __func__);
        return;
    }

#ifndef _WIN32
    if (os_access(dirpath, F_OK) == -1) {
        char resolved[MAX_OSPATH];
        if (FS_ResolveCaseInsensitivePath(base, game, resolved, sizeof(resolved))) {
            len = Q_strlcpy(dirpath, resolved, sizeof(dirpath));
        }
    }
#endif

    if (skip_if_not_exist && os_access(dirpath, F_OK) == -1) {
        Com_DPrintf("%s does not exist, skipping\n", dirpath);
        return;
    }

#ifdef _WIN32
    FS_ReplaceSeparators(dirpath, '/');
#endif

    if (update_gamedir) {
        memcpy(fs_gamedir, dirpath, len + 1);
    }

    // add the directory to the search path
    search = FS_Malloc(sizeof(*search) + len + 1);
    search->mode = mode;
    search->pack = NULL;
    search->dir_index = NULL;
    search->dir_index_dirty = false;
    if (!fs_dir_index || fs_dir_index->integer) {
        search->dir_index = FS_DirIndex_Create(256u);
        if (search->dir_index) {
            FS_DirIndex_ScanDirectory(search->dir_index, dirpath, 12);
        }
    }
    memcpy(search->filename, dirpath, len + 1);
    search->next = fs_searchpaths;
    fs_searchpaths = search;

    // add any pack files allowed by the active game profile
    memset(&list, 0, sizeof(list));
    const fntech2_game_profile_t *profile = Com_ActiveGameProfile();
    const bool optin_pk3 = Com_GameIsQ2() && fs_allow_pk3 && fs_allow_pk3->integer > 0;
#if USE_ZLIB
    if (Com_GameUsesQ1Runtime())
        list.filter = ".pak;.pk3;.zip";
    else if (profile && (profile->archive_flags & FNTECH2_ARCHIVE_SIN))
        list.filter = ".sin;.pak;.pkz";
    else if (profile && (profile->archive_flags & FNTECH2_ARCHIVE_ADAT))
        list.filter = ".dat;.pak;.pkz";
    else if (profile && ((profile->archive_flags & (FNTECH2_ARCHIVE_PKZ | FNTECH2_ARCHIVE_PK3)) ==
                         (FNTECH2_ARCHIVE_PKZ | FNTECH2_ARCHIVE_PK3)))
        list.filter = ".pak;.pkz;.pk3";
    else if (profile && (profile->archive_flags & FNTECH2_ARCHIVE_PK3))
        list.filter = ".pak;.pk3";
    else if (optin_pk3)
        list.filter = ".pak;.pkz;.pk3";
    else
        list.filter = ".pak;.pkz";
#else
    (void)optin_pk3;
    if (profile && (profile->archive_flags & FNTECH2_ARCHIVE_SIN))
        list.filter = ".sin;.pak";
    else if (profile && (profile->archive_flags & FNTECH2_ARCHIVE_ADAT))
        list.filter = ".dat;.pak";
    else
        list.filter = ".pak";
#endif
    list.baselen = len + 1;
    Sys_ListFiles_r(&list, dirpath, 0);
    if (!list.count) {
        return;
    }

    qsort(list.files, list.count, sizeof(list.files[0]), pakcmp);

    for (i = 0; i < list.count; i++) {
        const char *fname = list.files[i];
        size_t flen = strlen(fname);
        bool is_q1_zip = Com_GameUsesQ1Runtime() && flen > 4 && !Q_stricmp(fname + flen - 4, ".zip");
        bool is_optin_pk3 = optin_pk3 && flen > 4 && !Q_stricmp(fname + flen - 4, ".pk3");
        if (profile && !is_q1_zip && !is_optin_pk3 && !Com_GameManagerAllowsPak(profile, fname))
            continue;
        len = Q_concat(path, sizeof(path), dirpath, "/", fname);
        if (len >= sizeof(path)) {
            Com_EPrintf("%s: refusing oversize path\n", __func__);
            continue;
        }
        if (len > 4 && !Q_stricmp(path + len - 4, ".dat"))
            pack = load_adat_file(path);
        else
#if USE_ZLIB
        if (len > 4 && (!Q_stricmp(path + len - 4, ".pkz") || !Q_stricmp(path + len - 4, ".pk3") || is_q1_zip))
            pack = load_zip_file(path);
        else
#endif
        if (profile && (profile->archive_flags & FNTECH2_ARCHIVE_DKPAK)) {
            pack = load_dkpak_file(path);
            if (!pack && (profile->archive_flags & FNTECH2_ARCHIVE_PAK))
                pack = load_pak_file(path);
        } else {
            pack = load_pak_file(path);
        }
        if (!pack) {
            Com_EPrintf("Couldn't load %s: %s\n", path, Com_GetLastError());
            continue;
        }
        search = FS_Malloc(sizeof(*search) + 1);
        search->mode = mode;
        search->filename[0] = 0;
        search->pack = pack_get(pack);
        search->dir_index = NULL;
        search->next = fs_searchpaths;
        fs_searchpaths = search;
    }

    for (i = 0; i < list.count; i++) {
        Z_Free(list.files[i]);
    }
    Z_Free(list.files);
}

static void add_game_dir(unsigned mode, const char *base, const char *game, bool skip_if_not_exist)
{
    add_game_dir_ex(mode, base, game, skip_if_not_exist, true);
}

/*
=================
FS_NextPath
=================
*/
const char *FS_NextPath(const char *path)
{
    searchpath_t *search;
    const char *prev = NULL;

    for (search = fs_searchpaths; search; search = search->next) {
        if (search->pack)
            continue;
        if (path == prev)
            return search->filename;
        prev = search->filename;
    }

    return NULL;
}

/*
=================
FS_CopyInfo
=================
*/
file_info_t *FS_CopyInfo(const char *name, int64_t size, time_t ctime, time_t mtime)
{
    file_info_t *out;
    size_t len;

    if (!name) {
        return NULL;
    }

    len = strlen(name);
    out = FS_Mallocz(sizeof(*out) + len + 1);
    out->size = size;
    out->ctime = ctime;
    out->mtime = mtime;
    memcpy(out->name, name, len + 1);

    return out;
}

void **FS_CopyList(void **list, int count)
{
    void **out;
    int i;

    if (!count) {
        return NULL;
    }

    out = FS_Malloc(sizeof(void *) * (count + 1));
    for (i = 0; i < count; i++) {
        out[i] = list[i];
    }
    out[i] = NULL;

    return out;
}

bool FS_WildCmp(const char *filter, const char *string)
{
    do {
        if (Com_WildCmpEx(filter, string, ';', true)) {
            return true;
        }
        filter = strchr(filter, ';');
        if (filter) filter++;
    } while (filter);

    return false;
}

bool FS_ExtCmp(const char *ext, const char *name)
{
    size_t name_len = strlen(name);

    while (1) {
        char *p = Q_strchrnul(ext, ';');
        size_t len = p - ext;
        if (name_len >= len && !Q_stricmpn(name + name_len - len, ext, len))
            return true;
        if (!*p)
            break;
        ext = p + 1;
    }

    return false;
}

static int infocmp(const void *p1, const void *p2)
{
    file_info_t *n1 = *(file_info_t **)p1;
    file_info_t *n2 = *(file_info_t **)p2;

    return strnatcasecmp(n1->name, n2->name);
}

static int alphacmp(const void *p1, const void *p2)
{
    char *s1 = *(char **)p1;
    char *s2 = *(char **)p2;

    return strnatcasecmp(s1, s2);
}

typedef struct {
    listfiles_t *list;
    const char  *path;
    size_t       pathlen;
    const char  *filter;
    unsigned     flags;
} fs_list_dir_walk_ctx_t;

static uint32_t fs_ext_filter_to_mask(const char *filter)
{
    if (!filter || !*filter) {
        return UINT32_MAX;
    }
    uint32_t mask = FS_EXT_BIT_NONE;
    const char *p = filter;
    while (*p) {
        const char *semi = strchr(p, ';');
        size_t tlen = semi ? (size_t)(semi - p) : strlen(p);
        if (tlen == 0 || tlen >= 32) {
            return UINT32_MAX;
        }
        char tok[32];
        memcpy(tok, p, tlen);
        tok[tlen] = '\0';
        uint32_t bit = FS_DirIndex_ExtBit(tok);
        if (bit == FS_EXT_BIT_NONE || bit == FS_EXT_BIT_OTHER) {
            return UINT32_MAX;
        }
        mask |= bit;
        if (!semi) {
            break;
        }
        p = semi + 1;
    }
    return mask ? mask : UINT32_MAX;
}

static bool fs_list_from_dir_index_cb(const char *rel_path, size_t rel_len, void *user)
{
    fs_list_dir_walk_ctx_t *ctx = (fs_list_dir_walk_ctx_t *)user;
    if (ctx->list->count >= MAX_LISTED_FILES) {
        return false;
    }
    const char *s = rel_path;
    if (ctx->pathlen) {
        if (rel_len <= ctx->pathlen || FS_pathcmpn(s, ctx->path, ctx->pathlen) || s[ctx->pathlen] != '/') {
            return true;
        }
        if (!(ctx->flags & FS_SEARCH_SAVEPATH)) {
            s += ctx->pathlen + 1;
        }
    }
    if (!(ctx->flags & (FS_SEARCH_BYFILTER | FS_SEARCH_RECURSIVE))) {
        const char *p = s;
        if ((ctx->flags & FS_SEARCH_SAVEPATH) && ctx->pathlen) {
            p += ctx->pathlen + 1;
        }
        if (strchr(p, '/')) {
            return true;
        }
    }
    if (ctx->filter) {
        if (ctx->flags & FS_SEARCH_BYFILTER) {
            if (!FS_WildCmp(ctx->filter, s)) {
                return true;
            }
        } else {
            if (!FS_ExtCmp(ctx->filter, s)) {
                return true;
            }
        }
    }
    char buffer[MAX_OSPATH];
    if (ctx->flags & FS_SEARCH_STRIPEXT) {
        Q_strlcpy(buffer, s, sizeof(buffer));
        *COM_FileExtension(buffer) = 0;
        s = buffer;
    }
    if (!*s) {
        return true;
    }
    ctx->list->files = FS_ReallocList(ctx->list->files, ctx->list->count + 1);
    ctx->list->files[ctx->list->count++] = FS_CopyString(s);
    return ctx->list->count < MAX_LISTED_FILES;
}

/*
=================
FS_ListFiles
=================
*/
void **FS_ListFiles(const char *path, const char *filter, unsigned flags, int *count_p)
{
    searchpath_t    *search;
    pack_t          *pack;
    packfile_t      *file;
    void            *info;
    int             i, j;
    char            normalized[MAX_OSPATH], buffer[MAX_OSPATH];
    size_t          len, pathlen;
    char            *s, *p;

    if (count_p) {
        *count_p = 0;
    }

    if (!fs_searchpaths) {
        return NULL; // not yet initialized
    }

    if (!path) {
        path = "";
        pathlen = 0;
    } else {
        // normalize the path
        pathlen = FS_NormalizePathBuffer(normalized, path, sizeof(normalized));
        if (pathlen >= sizeof(normalized)) {
            return NULL;
        }

        path = normalized;
    }

    // can't mix directory search with other flags
    if ((flags & FS_SEARCH_DIRSONLY) && (flags & FS_SEARCH_MASK & ~FS_SEARCH_DIRSONLY)) {
        return NULL;
    }

    listfiles_t list = { .filter = filter, .flags = flags };
    path_valid_t valid = PATH_NOT_CHECKED;
    int *dirs_ht = NULL;
    uint32_t dirs_ht_cap = 0;
    uint32_t dirs_ht_count = 0;
    char last_dir[MAX_OSPATH];
    last_dir[0] = '\0';
    const uint32_t filter_ext_mask = (filter && !(flags & FS_SEARCH_BYFILTER))
        ? fs_ext_filter_to_mask(filter)
        : UINT32_MAX;

    flags = default_lookup_flags(flags);

    for (search = fs_searchpaths; search && list.count < MAX_LISTED_FILES; search = search->next) {
        if ((flags & search->mode & FS_PATH_MASK) == 0 ||
            (flags & search->mode & FS_DIR_MASK ) == 0) {
            continue;
        }
        if (search->pack) {
            if ((flags & FS_TYPE_MASK) == FS_TYPE_REAL) {
                continue; // don't search in paks
            }

            pack = search->pack;
            if (filter_ext_mask != UINT32_MAX && !(flags & FS_SEARCH_DIRSONLY) &&
                (pack->all_ext_mask & filter_ext_mask) == 0) {
                continue;
            }
            for (i = 0; i < pack->num_files; i++) {
                file = &pack->files[i];
                s = pack->names + file->nameofs;

                // check path
                if (pathlen) {
                    if (file->namelen < pathlen) {
                        continue;
                    }
                    if (FS_pathcmpn(s, path, pathlen)) {
                        continue;
                    }
                    if (s[pathlen] != '/') {
                        continue;   // matched prefix must be a directory
                    }
                    if (!(flags & FS_SEARCH_SAVEPATH)) {
                        s += pathlen + 1;   // skip path
                    }
                }

                // check for subdirectory
                if (!(flags & (FS_SEARCH_BYFILTER | FS_SEARCH_RECURSIVE | FS_SEARCH_DIRSONLY))) {
                    p = s;
                    if (flags & FS_SEARCH_SAVEPATH && pathlen) {
                        p += pathlen + 1;
                    }
                    if (strchr(p, '/')) {
                        continue;   // don't search in subdirectories
                    }
                }

                // check filter
                if (filter) {
                    if (flags & FS_SEARCH_BYFILTER) {
                        if (!FS_WildCmp(filter, s)) {
                            continue;
                        }
                    } else {
                        if (!FS_ExtCmp(filter, s)) {
                            continue;
                        }
                    }
                }

                // copy name off
                if (flags & (FS_SEARCH_DIRSONLY | FS_SEARCH_STRIPEXT)) {
                    Q_strlcpy(buffer, s, sizeof(buffer));
                    s = buffer;
                }

                // hacky directory search support for pak files
                if (flags & FS_SEARCH_DIRSONLY) {
                    p = s;
                    if (flags & FS_SEARCH_SAVEPATH && pathlen) {
                        p += pathlen + 1;
                    }
                    p = strchr(p, '/');
                    if (!p) {
                        continue;   // does not have directory component
                    }
                    *p = 0;
                    if (last_dir[0] && !FS_pathcmp(last_dir, s)) {
                        continue;   // consecutive hit in sorted pak
                    }
                    uint32_t dh = Com_HashStringLen(s, SIZE_MAX, 0);
                    if (!dirs_ht) {
                        uint32_t need = (uint32_t)list.count * 2u + 2u;
                        dirs_ht_cap = 64u;
                        while (dirs_ht_cap < need && dirs_ht_cap < (1u << 30))
                            dirs_ht_cap <<= 1;
                        dirs_ht = Z_Malloc(dirs_ht_cap * sizeof(*dirs_ht));
                        for (uint32_t k = 0; k < dirs_ht_cap; k++)
                            dirs_ht[k] = -1;
                        for (j = 0; j < list.count; j++) {
                            uint32_t eh = Com_HashStringLen(list.files[j], SIZE_MAX, 0);
                            uint32_t es = eh & (dirs_ht_cap - 1u);
                            while (dirs_ht[es] != -1)
                                es = (es + 1u) & (dirs_ht_cap - 1u);
                            dirs_ht[es] = j;
                            dirs_ht_count++;
                        }
                    } else if (dirs_ht_count * 2u >= dirs_ht_cap) {
                        uint32_t new_cap = dirs_ht_cap << 1;
                        int *new_ht = Z_Malloc(new_cap * sizeof(*new_ht));
                        for (uint32_t k = 0; k < new_cap; k++)
                            new_ht[k] = -1;
                        for (uint32_t k = 0; k < dirs_ht_cap; k++) {
                            int idx = dirs_ht[k];
                            if (idx != -1) {
                                uint32_t eh = Com_HashStringLen(list.files[idx], SIZE_MAX, 0);
                                uint32_t es = eh & (new_cap - 1u);
                                while (new_ht[es] != -1)
                                    es = (es + 1u) & (new_cap - 1u);
                                new_ht[es] = idx;
                            }
                        }
                        Z_Free(dirs_ht);
                        dirs_ht = new_ht;
                        dirs_ht_cap = new_cap;
                    }
                    uint32_t slot = dh & (dirs_ht_cap - 1u);
                    bool dup = false;
                    while (dirs_ht[slot] != -1) {
                        if (!FS_pathcmp(list.files[dirs_ht[slot]], s)) {
                            dup = true;
                            break;
                        }
                        slot = (slot + 1u) & (dirs_ht_cap - 1u);
                    }
                    Q_strlcpy(last_dir, s, sizeof(last_dir));
                    if (dup) {
                        continue;   // already listed this directory
                    }
                    if (*s) {
                        dirs_ht[slot] = list.count;
                        dirs_ht_count++;
                    }
                }

                // strip extension
                if (flags & FS_SEARCH_STRIPEXT) {
                    *COM_FileExtension(s) = 0;
                }

                if (!*s) {
                    continue;
                }

                // copy info off
                if (flags & FS_SEARCH_EXTRAINFO) {
                    info = FS_CopyInfo(s, file->filelen, 0, 0);
                } else {
                    info = FS_CopyString(s);
                }

                list.files = FS_ReallocList(list.files, list.count + 1);
                list.files[list.count++] = info;

                if (list.count >= MAX_LISTED_FILES) {
                    break;
                }
            }
        } else {
            if ((flags & FS_TYPE_MASK) == FS_TYPE_PAK) {
                continue; // don't search in filesystem
            }

            if (pathlen) {
                if (valid == PATH_NOT_CHECKED) {
                    valid = FS_ValidatePath(path);
                }
                if (valid == PATH_INVALID) {
                    continue;
                }
            }

            // PERF-11: Use in-memory dir_index when valid instead of walking OS filesystem
            if (fs_dir_index && fs_dir_index->integer && search->dir_index &&
                !(flags & (FS_SEARCH_EXTRAINFO | FS_SEARCH_DIRSONLY))) {
                if (search->dir_index_dirty) {
                    fs_ensure_dir_index_fresh(search);
                }
                if (FS_DirIndex_IsValid(search->dir_index)) {
                    if (filter_ext_mask == UINT32_MAX ||
                        (FS_DirIndex_AllExtMask(search->dir_index) & filter_ext_mask) != 0) {
                        fs_list_dir_walk_ctx_t wctx = {
                            .list = &list,
                            .path = path,
                            .pathlen = pathlen,
                            .filter = filter,
                            .flags = flags,
                        };
                        FS_DirIndex_Walk(search->dir_index, fs_list_from_dir_index_cb, &wctx);
                    }
                    continue;
                }
            }

            len = strlen(search->filename) + 1;

            if (pathlen) {
#ifndef _WIN32
                /* On POSIX case-sensitive filesystems, scan all case-variant
                 * sibling subdirectories (e.g., both maps/ and MAPS/). */
                fs_list_ci_dirs_r(&list, search->filename, path, len, flags, 0);
                continue;
#else
                if (Q_concat(buffer, sizeof(buffer), search->filename, "/", path) >= sizeof(buffer)) {
                    continue;
                }
                if (!(flags & FS_SEARCH_SAVEPATH)) {
                    len = strlen(buffer) + 1; // skip path
                }
                s = buffer;
#endif
            } else {
                s = search->filename;
            }

            list.baselen = len;
            Sys_ListFiles_r(&list, s, 0);
        }
    }

    if (dirs_ht) {
        Z_Free(dirs_ht);
    }

    FS_FinalizeList(&list);

    if (count_p) {
        *count_p = list.count;
    }

    return list.files;
}

void **FS_FinalizeList(listfiles_t *list)
{
    int total;

    if (!list->count) {
        Q_assert(!list->files);
        return NULL;
    }

    if (list->flags & FS_SEARCH_EXTRAINFO) {
        // TODO
        qsort(list->files, list->count, sizeof(list->files[0]), infocmp);
        total = list->count;
    } else {
        // sort alphabetically
        qsort(list->files, list->count, sizeof(list->files[0]), alphacmp);
        total = 0;

        // remove duplicates
        for (int i = 0; i < list->count; i++) {
            char *info = list->files[i];
            while (i + 1 < list->count && !FS_pathcmp(list->files[i + 1], info)) {
                Z_Free(list->files[++i]);
            }
            list->files[total++] = info;
        }
        list->count = total;
    }

    // NULL terminate
    list->files = Z_Realloc(list->files, Q_ALIGN((size_t)(total + 1), MIN_LISTED_FILES) * sizeof(void *));
    list->files[total] = NULL;

    return list->files;
}

/*
=================
FS_FreeList
=================
*/
void FS_FreeList(void **list)
{
    void **p;

    if (!list) {
        return;
    }

    for (p = list; *p; p++) {
        Z_Free(*p);
    }

    Z_Free(list);
}

void FS_File_g(const char *path, const char *ext, unsigned flags, genctx_t *ctx)
{
    int i, numFiles;
    void **list;
    char *s;

    list = FS_ListFiles(path, ext, flags, &numFiles);
    if (!list) {
        return;
    }

    for (i = 0; i < numFiles; i++) {
        s = list[i];
        if (ctx->count < ctx->size &&
            !(ctx->ignorecase ? Q_strncasecmp(s, ctx->partial, ctx->length) : strncmp(s, ctx->partial, ctx->length))) {
            ctx->matches = Z_Realloc(ctx->matches, Q_ALIGN(ctx->count + 1, MIN_MATCHES) * sizeof(char *));
            ctx->matches[ctx->count++] = s;
        } else {
            Z_Free(s);
        }
    }

    Z_Free(list);
}

static void print_file_list(const char *path, const char *ext, unsigned flags)
{
    void    **list;
    int     i, total;

    list = FS_ListFiles(path, ext, flags, &total);
    for (i = 0; i < total; i++) {
        Com_Printf("%s\n", (char *)list[i]);
    }
    Com_Printf("%i files listed\n", total);
    FS_FreeList(list);
}

/*
============
FS_FDir_f
============
*/
static void FS_FDir_f(void)
{
    if (Cmd_Argc() < 2) {
        Com_Printf("Usage: %s <filter>\n", Cmd_Argv(0));
        return;
    }

    print_file_list(NULL, Cmd_Argv(1), FS_SEARCH_BYFILTER);
}

/*
============
FS_Dir_f
============
*/
static void FS_Dir_f(void)
{
    char    *path, *ext;

    if (Cmd_Argc() < 2) {
        Com_Printf("Usage: %s <directory> [.extension]\n", Cmd_Argv(0));
        return;
    }

    path = Cmd_Argv(1);
    if (Cmd_Argc() > 2) {
        ext = Cmd_Argv(2);
    } else {
        ext = NULL;
    }

    print_file_list(path, ext, 0);
}

/*
============
FS_WhereIs_f

Verbosely looks up a filename with exactly the same logic as expand_open_file_read.
============
*/
static void FS_WhereIs_f(void)
{
    char            normalized[MAX_OSPATH], fullpath[MAX_OSPATH];
    searchpath_t    *search;
    pack_t          *pak;
    packfile_t      *entry;
    symlink_t       *link;
    unsigned        hash;
    file_info_t     info;
    int             ret, total;
    path_valid_t    valid;
    size_t          len, namelen;
    bool            report_all;

    if (Cmd_Argc() < 2) {
        Com_Printf("Usage: %s <path> [all]\n", Cmd_Argv(0));
        return;
    }

// normalize path
    namelen = FS_NormalizePathBuffer(normalized, Cmd_Argv(1), MAX_OSPATH);
    if (namelen >= MAX_OSPATH) {
        Com_Printf("Refusing to lookup oversize path.\n");
        return;
    }

// expand hard symlinks
    link = expand_links(&fs_hard_links, normalized, &namelen);
    if (link) {
        if (namelen >= MAX_OSPATH) {
            Com_Printf("Oversize symbolic link ('%s --> '%s').\n",
                       link->name, link->target);
            return;
        }

        Com_Printf("Symbolic link ('%s' --> '%s') in effect.\n",
                   link->name, link->target);
    }

    report_all = Cmd_Argc() >= 3;
    total = 0;
    link = NULL;

// reject empty paths
    if (namelen == 0) {
        Com_Printf("Refusing to lookup empty path.\n");
        return;
    }

recheck:

// warn about non-standard path length
    if (namelen >= MAX_QPATH) {
        Com_Printf("Not searching for '%s' in pack files "
                   "since path length exceedes %d characters.\n",
                   normalized, MAX_QPATH - 1);
    }

    hash = FS_HashPath(normalized, 0);

    valid = PATH_NOT_CHECKED;

// search through the path, one element at a time
    for (search = fs_searchpaths; search; search = search->next) {
        // is the element a pak file?
        if (search->pack) {
            // don't bother searching in paks if length exceedes MAX_QPATH
            if (namelen >= MAX_QPATH) {
                continue;
            }
            // look through all the pak file elements
            pak = search->pack;
            entry = pak->file_hash[hash & (pak->hash_size - 1)];
            for (; entry; entry = entry->hash_next) {
                if (entry->namelen != namelen) {
                    continue;
                }
                if (!FS_pathcmp(pak->names + entry->nameofs, normalized)) {
                    // found it!
                    Com_Printf("%s/%s (%"PRId64" bytes)\n", pak->filename,
                               normalized, entry->filelen);
                    if (!report_all) {
                        return;
                    }
                    total++;
                }
            }
        } else {
            if (valid == PATH_NOT_CHECKED) {
                valid = FS_ValidatePath(normalized);
                if (valid == PATH_INVALID) {
                    // warn about invalid path
                    Com_Printf("Not searching for '%s' in physical file "
                               "system since path contains invalid characters.\n",
                               normalized);
                }
            }
            if (valid == PATH_INVALID) {
                continue;
            }

            // check a file in the directory tree
            len = Q_concat(fullpath, MAX_OSPATH,
                           search->filename, "/", normalized);
            if (len >= MAX_OSPATH) {
                Com_WPrintf("Full path length '%s/%s' exceeded %d characters.\n",
                            search->filename, normalized, MAX_OSPATH - 1);
                if (!report_all) {
                    return;
                }
                continue;
            }

            ret = get_path_info(fullpath, &info);

#ifndef _WIN32
            if (ret == Q_ERR(ENOENT) && valid == PATH_MIXED_CASE) {
                Q_strlwr(fullpath + strlen(search->filename) + 1);
                ret = get_path_info(fullpath, &info);
                if (ret == Q_ERR_SUCCESS)
                    Com_Printf("Physical path found after converting to lower case.\n");
            }
            if (ret == Q_ERR(ENOENT)) {
                char resolved[MAX_OSPATH];
                if (FS_ResolveCaseInsensitivePath(search->filename, normalized, resolved, sizeof(resolved))) {
                    Q_strlcpy(fullpath, resolved, sizeof(fullpath));
                    ret = get_path_info(fullpath, &info);
                    if (ret == Q_ERR_SUCCESS)
                        Com_Printf("Physical path found via case-insensitive resolution.\n");
                }
            }
#endif

            if (ret == Q_ERR_SUCCESS) {
                Com_Printf("%s (%"PRId64" bytes)\n", fullpath, info.size);
                if (!report_all) {
                    return;
                }
                total++;
            } else if (ret != Q_ERR(ENOENT)) {
                Com_EPrintf("Couldn't get info on '%s': %s\n",
                            fullpath, Q_ErrorString(ret));
                if (!report_all) {
                    return;
                }
            }
        }
    }

    if ((total == 0 || report_all) && link == NULL) {
        // expand soft symlinks
        link = expand_links(&fs_soft_links, normalized, &namelen);
        if (link) {
            if (namelen >= MAX_OSPATH) {
                Com_Printf("Oversize symbolic link ('%s --> '%s').\n",
                           link->name, link->target);
                return;
            }

            Com_Printf("Symbolic link ('%s' --> '%s') in effect.\n",
                       link->name, link->target);
            goto recheck;
        }
    }

    if (total) {
        Com_Printf("%d instances of %s\n", total, normalized);
    } else {
        Com_Printf("%s was not found\n", normalized);
    }
}

/*
============
FS_Path_f
============
*/
static void FS_Path_f(void)
{
    searchpath_t *s;
    int numFilesInPAK = 0;
#if USE_ZLIB
    int numFilesInZIP = 0;
#endif
    Com_Printf("Current search path:\n");
    for (s = fs_searchpaths; s; s = s->next) {
        if (s->pack) {
#if USE_ZLIB
            if (s->pack->type == FS_ZIP)
                numFilesInZIP += s->pack->num_files;
            else
#endif
            if (s->pack->type == FS_PAK)
                numFilesInPAK += s->pack->num_files;
            Com_Printf("%s (%i files)\n", s->pack->filename, s->pack->num_files);
        } else {
            Com_Printf("%s\n", s->filename);
        }
    }

    if (numFilesInPAK) {
        Com_Printf("%i files in PAK files\n", numFilesInPAK);
    }

#if USE_ZLIB
    if (numFilesInZIP) {
        Com_Printf("%i files in PKZ files\n", numFilesInZIP);
    }
#endif
}

#if USE_DEBUG
/*
================
FS_Stats_f
================
*/
static void FS_Stats_f(void)
{
    searchpath_t *path;
    pack_t *pack, *maxpack = NULL;
    packfile_t *file, *max = NULL;
    int i;
    int len, maxLen = 0;
    int totalHashSize, totalLen;

    totalHashSize = totalLen = 0;
    for (path = fs_searchpaths; path; path = path->next) {
        if (!(pack = path->pack)) {
            continue;
        }
        for (i = 0; i < pack->hash_size; i++) {
            if (!(file = pack->file_hash[i])) {
                continue;
            }
            len = 0;
            for (; file; file = file->hash_next) {
                len++;
            }
            if (maxLen < len) {
                max = pack->file_hash[i];
                maxpack = pack;
                maxLen = len;
            }
            totalLen += len;
            totalHashSize++;
        }
        //totalHashSize += pack->hash_size;
    }

    Com_Printf("File slots allocated: %d\n", fs_num_files);
    Com_Printf("Total calls to open_file_read: %u\n", fs_count_read);
    Com_Printf("Total path comparisons: %u\n", fs_count_strcmp);
    Com_Printf("Total calls to open_from_disk: %u\n", fs_count_open);
    Com_Printf("Total mixed-case reopens: %u\n", fs_count_strlwr);

    if (!totalHashSize) {
        Com_Printf("No stats to display\n");
        return;
    }

    Com_Printf("Maximum hash bucket length is %d, average is %.2f\n", maxLen, (float)totalLen / totalHashSize);
    if (max) {
        Com_Printf("Dumping longest bucket (%s):\n", maxpack->filename);
        for (file = max; file; file = file->hash_next) {
            Com_Printf("%s\n", maxpack->names + file->nameofs);
        }
    }
}
#endif // USE_DEBUG

static void FS_Link_g(genctx_t *ctx)
{
    list_t *list;
    symlink_t *link;

    if (!strncmp(ctx->argv[ctx->argnum - 1], "soft", 4))
        list = &fs_soft_links;
    else
        list = &fs_hard_links;

    FOR_EACH_SYMLINK(link, list)
        Prompt_AddMatch(ctx, link->name);
}

static void FS_Link_c(genctx_t *ctx, int argnum)
{
    if (argnum == 1) {
        FS_Link_g(ctx);
    }
}

static void free_all_links(list_t *list)
{
    symlink_t *link, *next;

    FOR_EACH_SYMLINK_SAFE(link, next, list) {
        Z_Free(link->target);
        Z_Free(link);
    }

    List_Init(list);
}

static void FS_UnLink_f(void)
{
    static const cmd_option_t options[] = {
        { "a", "all", "delete all links" },
        { "h", "help", "display this message" },
        { NULL }
    };
    list_t *list;
    symlink_t *link;
    char *name;
    int c;

    if (!strncmp(Cmd_Argv(0), "soft", 4))
        list = &fs_soft_links;
    else
        list = &fs_hard_links;

    while ((c = Cmd_ParseOptions(options)) != -1) {
        switch (c) {
        case 'h':
            Cmd_PrintUsage(options, "<name>");
            Com_Printf("Deletes a symbolic link with the specified name.");
            Cmd_PrintHelp(options);
            return;
        case 'a':
            free_all_links(list);
            Com_Printf("Deleted all symbolic links.\n");
            return;
        default:
            return;
        }
    }

    name = cmd_optarg;
    if (!name[0]) {
        Com_Printf("Missing name argument.\n");
        Cmd_PrintHint();
        return;
    }

    FOR_EACH_SYMLINK(link, list) {
        if (!FS_pathcmp(link->name, name)) {
            List_Remove(&link->entry);
            Z_Free(link->target);
            Z_Free(link);
            return;
        }
    }

    Com_Printf("Symbolic link '%s' does not exist.\n", name);
}

static void FS_Link_f(void)
{
    int argc, count;
    list_t *list;
    symlink_t *link;
    size_t namelen, targlen;
    char name[MAX_OSPATH];
    char target[MAX_OSPATH];

    if (!strncmp(Cmd_Argv(0), "soft", 4))
        list = &fs_soft_links;
    else
        list = &fs_hard_links;

    argc = Cmd_Argc();
    if (argc == 1) {
        count = 0;
        FOR_EACH_SYMLINK(link, list) {
            Com_Printf("%s --> %s\n", link->name, link->target);
            count++;
        }
        Com_Printf("------------------\n"
                   "%d symbolic link%s listed.\n", count, count == 1 ? "" : "s");
        return;
    }

    if (argc != 3) {
        Com_Printf("Usage: %s <name> <target>\n"
                   "Creates symbolic link to target with the specified name.\n"
                   "Virtual quake paths are accepted.\n"
                   "Links are effective only for reading.\n",
                   Cmd_Argv(0));
        return;
    }

    namelen = FS_NormalizePathBuffer(name, Cmd_Argv(1), sizeof(name));
    if (namelen == 0 || namelen >= sizeof(name)) {
        Com_Printf("Invalid symbolic link name.\n");
        return;
    }

    targlen = FS_NormalizePathBuffer(target, Cmd_Argv(2), sizeof(target));
    if (targlen == 0 || targlen >= sizeof(target)) {
        Com_Printf("Invalid symbolic link target.\n");
        return;
    }

    // search for existing link with this name
    FOR_EACH_SYMLINK(link, list) {
        if (!FS_pathcmp(link->name, name)) {
            Z_Free(link->target);
            goto update;
        }
    }

    // create new link
    link = FS_Malloc(sizeof(*link) + namelen + 1);
    memcpy(link->name, name, namelen + 1);
    link->namelen = namelen;
    List_Append(list, &link->entry);

update:
    link->target = FS_CopyString(target);
    link->targlen = targlen;
}

static void free_search_path(searchpath_t *path)
{
    FS_DirIndex_Destroy(path->dir_index);
    path->dir_index = NULL;
    pack_put(path->pack);
    Z_Free(path);
}

static void free_all_paths(void)
{
    searchpath_t *path, *next;

    for (path = fs_searchpaths; path; path = next) {
        next = path->next;
        free_search_path(path);
    }

    fs_searchpaths = NULL;
}

static void free_game_paths(void)
{
    searchpath_t *path, *next;

    for (path = fs_searchpaths; path != fs_base_searchpaths; path = next) {
        next = path->next;
        free_search_path(path);
    }

    fs_searchpaths = fs_base_searchpaths;
}

// add builtin stuff
static void add_builtin_content(void)
{
    pack_t *pack;
    searchpath_t *search;

    pack = load_builtin_file();
    if (!pack)
        return;
    search = FS_Malloc(sizeof(*search) + 1);
    search->mode = FS_PATH_BASE | FS_DIR_BASE;
    search->filename[0] = 0;
    search->pack = pack_get(pack);
    search->dir_index = NULL;
    search->next = fs_searchpaths;
    fs_searchpaths = search;
}

// game needs this for localized map messages
static void add_game_kpf(unsigned mode, const char *dir)
{
#if USE_ZLIB
    char path[MAX_OSPATH];
    pack_t *pack;
    searchpath_t *search;

    const char *kpf_name = Com_GameIsQ1RE() ? "QuakeEX.kpf" : "Q2Game.kpf";

    if (Q_snprintf(path, sizeof(path), "%s/%s", dir, kpf_name) >= sizeof(path))
        return;

#ifndef _WIN32
    if (os_access(path, F_OK) == -1) {
        char resolved[MAX_OSPATH];
        if (FS_ResolveCaseInsensitivePath(dir, kpf_name, resolved, sizeof(resolved))) {
            Q_strlcpy(path, resolved, sizeof(path));
        }
    }
#endif

    pack = load_zip_file(path);
    if (!pack)
        return;

    search = FS_Malloc(sizeof(*search) + 1);
    search->mode = mode;
    search->filename[0] = 0;
    search->pack = pack_get(pack);
    search->dir_index = NULL;
    search->next = fs_searchpaths;
    fs_searchpaths = search;
#endif
}

const char *FS_BaseGame(void)
{
    const fntech2_game_profile_t *profile = Com_ActiveGameProfile();
    return (profile && profile->base_game && profile->base_game[0]) ? profile->base_game : BASEGAME;
}

const char *FS_ServerGameDir(void)
{
    if (fs_game && fs_game->string[0])
        return fs_game->string;

    if (Com_GameIsQW())
        return "qw";
    if (Com_GameIsHexenWorld())
        return "hw";

    const char *base_game = FS_BaseGame();
    return Q_stricmp(base_game, BASEGAME) != 0 ? base_game : "";
}

static void setup_base_paths(void)
{
    const char *base = sys_basedir->string;
    const char *home = sys_homedir->string;
    const fntech2_game_profile_t *profile = Com_ActiveGameProfile();
    const char *base_game = FS_BaseGame();
    const bool mount_kpf = !profile || (profile->archive_flags & FNTECH2_ARCHIVE_KPF) != 0u;

    /* LIFO search-path order: mount KPF before base_game so base_game/pak0.pak
     * sits at higher priority. Retail Steam Quake/rerelease/QuakeEX.kpf carries
     * 27-byte placeholder localization/loc_*.txt stubs while rerelease/id1/pak0.pak
     * holds the full localization tables, 44.1 kHz remastered WAVs, and MD5 models;
     * Q2RE Q2Game.kpf likewise sits below baseq2/. */
    add_builtin_content();
    if (mount_kpf)
        add_game_kpf(FS_PATH_BASE | FS_DIR_BASE, base);
    add_game_dir(FS_PATH_BASE | FS_DIR_BASE, base, base_game, *home);

    if (*home) {
        if (mount_kpf)
            add_game_kpf(FS_PATH_BASE | FS_DIR_HOME, home);
        add_game_dir(FS_PATH_BASE | FS_DIR_HOME, home, base_game, false);
    }

    // QuakeWorld layers qw/ on top of id1/ so QW assets, skins, configs, and
    // qwprogs.dat override base Quake data while preserving mod stacking above qw/.
    if (Com_GameIsQW()) {
        add_game_dir(FS_PATH_BASE | FS_DIR_BASE, base, "qw", *home);
        if (*home) {
            add_game_dir(FS_PATH_BASE | FS_DIR_HOME, home, "qw", false);
        }
    }

    // HexenWorld layers optional portals/ (Portal of Praevus) and hw/ (pak4.pak,
    // hwprogs.dat, strings.txt) on top of data1/ while preserving Siege/mod stacking above hw/.
    if (Com_GameIsHexenWorld()) {
        if (os_access(va("%s/portals", base), F_OK) == 0) {
            add_game_dir(FS_PATH_BASE | FS_DIR_BASE, base, "portals", *home);
        }
        add_game_dir(FS_PATH_BASE | FS_DIR_BASE, base, "hw", *home);
        if (*home) {
            if (os_access(va("%s/portals", home), F_OK) == 0) {
                add_game_dir(FS_PATH_BASE | FS_DIR_HOME, home, "portals", false);
            }
            add_game_dir(FS_PATH_BASE | FS_DIR_HOME, home, "hw", false);
        }
    }

    fs_base_searchpaths = fs_searchpaths;
}

// Sets the gamedir and path to a different directory.
static void setup_game_paths(void)
{
    const char *base = sys_basedir->string;
    const char *home = sys_homedir->string;

    if (Com_GameIsKMQ2Standard()) {
        cvar_t *bg_vars[3] = { fs_basegame, fs_basegame2, fs_basegame3 };
        for (int b = 0; b < 3; b++) {
            const char *bg = (bg_vars[b] && bg_vars[b]->string) ? bg_vars[b]->string : "";
            if (!bg[0] || !Q_stricmp(bg, FS_BaseGame()) ||
                (fs_game->string[0] && !Q_stricmp(bg, fs_game->string)))
                continue;
            if (!FS_ValidateModDirectory(bg, NULL, 0))
                continue;
            add_game_dir_ex(FS_PATH_GAME | FS_DIR_BASE, base, bg, true, false);
            if (*home)
                add_game_dir_ex(FS_PATH_GAME | FS_DIR_HOME, home, bg, true, false);
        }
    }

    if (fs_game->string[0]) {
        if (Com_GameUsesQ1Runtime() && (strchr(fs_game->string, ',') || strchr(fs_game->string, ';'))) {
            char copy[256];
            Q_strlcpy(copy, fs_game->string, sizeof(copy));
            char *p = copy;
            while (*p) {
                char *sep = p;
                while (*sep && *sep != ',' && *sep != ';') sep++;
                char saved = *sep;
                *sep = '\0';
                if (p[0] && COM_IsPath(p) && Q_stricmp(p, FS_BaseGame()) != 0) {
                    add_game_dir(FS_PATH_GAME | FS_DIR_BASE, base, p, *home);
                    if (*home) {
                        add_game_dir(FS_PATH_GAME | FS_DIR_HOME, home, p, false);
                    }
                }
                if (!saved) break;
                p = sep + 1;
            }
        } else {
            // add system path first
            add_game_dir(FS_PATH_GAME | FS_DIR_BASE, base, fs_game->string, *home);

            // home paths override system paths
            if (*home) {
                add_game_dir(FS_PATH_GAME | FS_DIR_HOME, home, fs_game->string, false);
            }
        }
    }

    // this var is set for compatibility with server browsers, etc
    Cvar_FullSet("gamedir", FS_ServerGameDir(), CVAR_ROM | CVAR_SERVERINFO, FROM_CODE);

    // this var is used by the game library to find it's home directory
    Cvar_FullSet("fs_gamedir", fs_gamedir, CVAR_ROM, FROM_CODE);
}

static void setup_base_gamedir(void)
{
    const char *base_game = Com_GameIsQW() ? "qw"
                          : Com_GameIsHexenWorld() ? "hw"
                          : FS_BaseGame();
    if (sys_homedir->string[0]) {
        Q_snprintf(fs_gamedir, sizeof(fs_gamedir), "%s/%s", sys_homedir->string, base_game);
    } else {
        Q_snprintf(fs_gamedir, sizeof(fs_gamedir), "%s/%s", sys_basedir->string, base_game);
    }
#ifdef _WIN32
    FS_ReplaceSeparators(fs_gamedir, '/');
#endif
}

/*
================
FS_Restart

Unless total is true, reloads paks only up to base dir
================
*/
void FS_Restart(bool total)
{
    Com_Printf("----- FS_Restart -----\n");
    fs_generation++;
#if USE_REF
    R_TexLru_BumpFsGeneration();
#endif

    if (total) {
        // perform full reset
        free_all_paths();
        setup_base_paths();
    } else {
        // just change gamedir
        free_game_paths();
        setup_base_gamedir();
    }

    MapDB_Shutdown();

    setup_game_paths();

    Loc_ReloadFile();

    SV_RestartFilesystem();

    MapDB_Init();

    FS_Path_f();

    Com_Printf("----------------------\n");
}

/*
============
FS_Restart_f

Console command to fully re-start the file system.
============
*/
static void FS_Restart_f(void)
{
    CL_RestartFilesystem(true);
}

static const cmdreg_t c_fs[] = {
    { "path", FS_Path_f },
    { "fdir", FS_FDir_f },
    { "dir", FS_Dir_f },
#if USE_DEBUG
    { "fs_stats", FS_Stats_f },
#endif
    { "whereis", FS_WhereIs_f },
    { "link", FS_Link_f, FS_Link_c },
    { "unlink", FS_UnLink_f, FS_Link_c },
    { "softlink", FS_Link_f, FS_Link_c },
    { "softunlink", FS_UnLink_f, FS_Link_c },
    { "fs_restart", FS_Restart_f },

    { NULL }
};

/*
================
FS_Shutdown
================
*/
void FS_Shutdown(void)
{
    file_t *file;
    int i;

    if (!fs_searchpaths) {
        return;
    }

    FS_SidecarPkg_Shutdown();
    FS_Storage_Shutdown();

    // close file handles
    for (i = 0, file = fs_files; i < fs_num_files; i++, file++) {
        if (file->type != FS_FREE) {
            Com_WPrintf("%s: closing handle %d\n", __func__, i + 1);
            FS_CloseFile(i + 1);
        }
    }
    fs_num_files = 0;

    // free symbolic links
    free_all_links(&fs_hard_links);
    free_all_links(&fs_soft_links);

    // free search paths
    free_all_paths();

#if USE_ZLIB
    inflateEnd(&fs_zipstream.stream);
    fs_shutdown_parallel_zstreams();
#endif

    Z_LeakTest(TAG_FILESYSTEM);

    Cmd_Deregister(c_fs);
}

/*
================
FS_AddConfigFiles
================
*/
void FS_AddConfigFiles(bool init)
{
    if (!init && !fs_autoexec->integer)
        return;

    // default.cfg may come from packfile, but profile config and autoexec.cfg
    // must be real files. Use FS_PATH_ANY for the profile config so a live
    // mod_switch into a mod without its own config file restores the base
    // profile config instead of leaving default.cfg's unbindall/vid_fullscreen
    // active. Paintball 2 places its default bindings under configs/default.cfg.
    const char *config_file = Com_GameManagerConfigFile(Com_ActiveGameProfile(), COM_DEDICATED);
    const char *cfg = config_file ? config_file : COM_CONFIG_CFG;

    if (init) {
        // Load base-game configs first and capture the base snapshot so active
        // mods inherit base settings cleanly and only persist mod-scoped deltas.
        if (Com_GameIsPaintball2())
            Com_AddConfigFile("configs/" COM_DEFAULT_CFG, FS_PATH_BASE);
        if (!Com_GameIsUfoAI())
            Com_AddConfigFile(COM_DEFAULT_CFG, FS_PATH_BASE);
        Cvar_SanitizeProfileDefaultCfg();
        Com_AddConfigFile(cfg, FS_TYPE_REAL | FS_PATH_BASE);
        Com_AddConfigFile(COM_AUTOEXEC_CFG, FS_TYPE_REAL | FS_PATH_BASE);
#if USE_CLIENT
        Key_ApplyDefaultUtilityBinds();
        ModCfg_CaptureBaseSnapshot();
#endif
        if (*fs_game->string) {
            bool has_mod_default = !Com_GameIsUfoAI() && FS_FileExistsEx(COM_DEFAULT_CFG, FS_PATH_GAME);
            if (Com_GameIsPaintball2())
                Com_AddConfigFile("configs/" COM_DEFAULT_CFG, FS_PATH_GAME);
            if (!Com_GameIsUfoAI())
                Com_AddConfigFile(COM_DEFAULT_CFG, FS_PATH_GAME);
            if (has_mod_default) {
                Cvar_SanitizeProfileDefaultCfg();
                Com_AddConfigFile(cfg, FS_TYPE_REAL | FS_PATH_BASE);
            }
            Com_AddConfigFile(cfg, FS_TYPE_REAL | FS_PATH_GAME);
            Com_AddConfigFile(COM_AUTOEXEC_CFG, FS_TYPE_REAL | FS_PATH_GAME);
        }
        Com_AddConfigFile(COM_POSTEXEC_CFG, FS_TYPE_REAL);
        return;
    }

    // Switching mods or returning to base game: restore clean base snapshot
    // first so a previous mod's binds/HUD cvars never leak or clobber base config.
#if USE_CLIENT
    ModCfg_RestoreBaseSnapshot();
#endif
    bool has_mod_default = !Com_GameIsUfoAI() && (*fs_game->string != '\0') && FS_FileExistsEx(COM_DEFAULT_CFG, FS_PATH_GAME);
    if (Com_GameIsPaintball2())
        Com_AddConfigFile("configs/" COM_DEFAULT_CFG, FS_PATH_GAME);
    if (!Com_GameIsUfoAI())
        Com_AddConfigFile(COM_DEFAULT_CFG, FS_PATH_GAME);
    if (has_mod_default) {
        Cvar_SanitizeProfileDefaultCfg();
        Com_AddConfigFile(cfg, FS_TYPE_REAL | FS_PATH_BASE);
    }
    Com_AddConfigFile(cfg, FS_TYPE_REAL | FS_PATH_GAME);
    if (*fs_game->string)
        Com_AddConfigFile(COM_AUTOEXEC_CFG, FS_TYPE_REAL | FS_PATH_BASE);
    Com_AddConfigFile(COM_AUTOEXEC_CFG, FS_TYPE_REAL | FS_PATH_GAME);
    Com_AddConfigFile(COM_POSTEXEC_CFG, FS_TYPE_REAL);
}

static bool fs_mod_dir_is_reserved(const char *name)
{
    static const char *const reserved[] = {
        "rerelease", "docs", "manual", "redist", "_commonredist",
        "saves", "save", "screenshots", "scrnshot", "demos", "configs",
        "logs", "cache", "navcache", "navdata", "bots", "bin",
        "drivers", "gamespy", "help", "music", "sponsors", "user",
        "dlls", "install", "plugins", "miles"
    };
    const char *base = FS_BaseGame();

    if (!name || !name[0])
        return false;
    for (size_t i = 0; i < q_countof(reserved); i++) {
        if (!Q_stricmp(name, reserved[i]))
            return true;
    }
    if (Q_stricmp(base, "id1") && !Q_stricmp(name, "id1"))
        return true;
    if (Q_stricmp(base, "baseq2") && !Q_stricmp(name, "baseq2"))
        return true;
    if (Q_stricmp(base, "main") && !Q_stricmp(name, "main"))
        return true;
    if (Q_stricmp(base, "base") && !Q_stricmp(name, "base"))
        return true;
    if (Q_stricmp(base, "anoxdata") && !Q_stricmp(name, "anoxdata"))
        return true;
    if (Q_stricmp(base, "data") && !Q_stricmp(name, "data"))
        return true;
    if (Q_stricmp(base, "data1") && !Q_stricmp(name, "data1"))
        return true;
    return false;
}

static bool fs_dir_contains_file(const char *dir, const char *filename)
{
    char path[MAX_OSPATH];
    if (!dir || !dir[0] || !filename || !filename[0])
        return false;
    if (Q_concat(path, sizeof(path), dir, PATH_SEP_STRING, filename) >= sizeof(path))
        return false;
    if (os_access(path, F_OK) == 0)
        return true;
#ifndef _WIN32
    return FS_ResolveCaseInsensitivePath(dir, filename, path, sizeof(path));
#else
    return false;
#endif
}

bool FS_ValidateModDirectory(const char *mod_name, char *reason, size_t reason_size)
{
    const fntech2_game_profile_t *profile = Com_ActiveGameProfile();

    if (reason && reason_size)
        reason[0] = '\0';

    if (!mod_name || !mod_name[0] || !Q_stricmp(mod_name, FS_BaseGame()))
        return true;

    if (profile && !profile->supports_mods) {
        if (reason && reason_size) {
            Q_snprintf(reason, reason_size,
                       "Profile '%s' does not support switching to custom mod directories.",
                       profile->key ? profile->key : "active");
        }
        return false;
    }

    if (!COM_IsPath(mod_name)) {
        if (reason && reason_size)
            Q_snprintf(reason, reason_size, "Mod directory name must contain [A-Za-z0-9_-] only.");
        return false;
    }

    if (fs_mod_dir_is_reserved(mod_name)) {
        if (reason && reason_size) {
            Q_snprintf(reason, reason_size,
                       "'%s' is a reserved or foreign-profile directory and cannot be loaded as a mod.",
                       mod_name);
        }
        return false;
    }

    // Reject foreign-profile archive markers (for example Q2Game.kpf inside a non-q2re profile).
    if (profile && profile->id != FNTECH2_PROFILE_Q2RE && sys_basedir && sys_basedir->string[0]) {
        char mod_root[MAX_OSPATH];
        if (Q_concat(mod_root, sizeof(mod_root), sys_basedir->string, PATH_SEP_STRING, mod_name) < sizeof(mod_root)) {
            if (fs_dir_contains_file(mod_root, "Q2Game.kpf")) {
                if (reason && reason_size) {
                    Q_snprintf(reason, reason_size,
                               "'%s' contains Quake II Rerelease data (Q2Game.kpf), which cannot be loaded under profile '%s'.",
                               mod_name, profile->key ? profile->key : "active");
                }
                return false;
            }
        }
    }

    return true;
}

static const char *fs_mod_friendly_title(const char *dir)
{
    if (Com_GameIsSiN()) {
        if (!Q_stricmp(dir, "2015"))
            return "Wages of Sin (2015)";
        if (!Q_stricmp(dir, "ctf"))
            return "SiN Capture the Flag (ctf)";
    }
    if (Com_GameIsHexen2Family()) {
        if (!Q_stricmp(dir, "portals"))
            return "Portal of Praevus (portals)";
        if (!Q_stricmp(dir, "hw"))
            return "HexenWorld (hw)";
        if (!Q_stricmp(dir, "siege"))
            return "HexenWorld: Siege (siege)";
        if (!Q_stricmp(dir, "hwctf"))
            return "HexenWorld CTF (hwctf)";
    }
    if (Com_GameIsQW()) {
        if (!Q_stricmp(dir, "fortress"))
            return "TeamFortress (fortress)";
        if (!Q_stricmp(dir, "ktx"))
            return "KTX (ktx)";
        if (!Q_stricmp(dir, "ktpro"))
            return "KTPro (ktpro)";
        if (!Q_stricmp(dir, "arena"))
            return "Rocket Arena (arena)";
        if (!Q_stricmp(dir, "ctf"))
            return "Threewave CTF (ctf)";
    }
    return Q2Exp_ModFriendlyTitle(dir, Com_GameIsQ1() || Com_GameIsQW());
}

static bool fs_filename_matches_profile_module(const fntech2_game_profile_t *profile,
                                               const char *filename,
                                               const char *ext)
{
    static const char *const probe_arches[] = { "x86", "x86_64", "arm64" };
    char expected[MAX_QPATH];

    if (!profile || !filename || !filename[0] || !ext || !ext[0])
        return false;

    for (size_t a = 0; a < q_countof(probe_arches); a++) {
        for (unsigned c = 0;
             Com_GameManagerNativeModuleFilename(profile, probe_arches[a], ext, c, expected, sizeof(expected));
             c++) {
            if (!Q_stricmp(filename, expected))
                return true;
        }
    }
    return false;
}

static void fs_inspect_mod_root(const char *root, const char *mod_name,
                                bool *has_content, fs_mod_info_t *info)
{
    const fntech2_game_profile_t *profile = Com_ActiveGameProfile();
    char mod_dir[MAX_OSPATH];
    if (!root || !root[0])
        return;
    if (Q_concat(mod_dir, sizeof(mod_dir), root, PATH_SEP_STRING, mod_name) >= sizeof(mod_dir))
        return;

    // Check common mod indicators (archives, maps dir, mapdb.json, progs.dat, or native libraries).
    if (fs_dir_contains_file(mod_dir, "mapdb.json") ||
        fs_dir_contains_file(mod_dir, "progs.dat") ||
        fs_dir_contains_file(mod_dir, "qwprogs.dat") ||
        fs_dir_contains_file(mod_dir, "maps")) {
        *has_content = true;
    }

    listfiles_t list = {
        .flags = 0,
        .filter = ".pak;.pkz;.pk3;.kpf;.sin;.dat;.dll;.so;.dylib",
        .baselen = strlen(mod_dir) + 1,
    };
    Sys_ListFiles_r(&list, mod_dir, 0);

    for (int i = 0; i < list.count; i++) {
        char *f = list.files[i];
        *has_content = true;
        const char *ext = COM_FileExtension(f);
        if (!Q_stricmp(ext, ".dll") || !Q_stricmp(ext, ".so") || !Q_stricmp(ext, ".dylib")) {
            char lib_path[MAX_OSPATH];
            if (Q_concat(lib_path, sizeof(lib_path), mod_dir, PATH_SEP_STRING, f) < sizeof(lib_path)) {
                const bool matches_profile = !profile || fs_filename_matches_profile_module(profile, f, ext);
                if (matches_profile) {
                    fntech2_binary_arch_t arch = Com_ProbeBinaryArchitecture(lib_path);
                    if (arch != FNTECH2_ARCH_UNKNOWN) {
                        bool host_match = Com_BinaryArchMatchesHost(arch, CPUSTRING);
                        bool prev_is_foreign_abi = info->has_native_lib && !info->arch_compatible && info->arch_note[0];
                        if (!info->has_native_lib || prev_is_foreign_abi || host_match) {
                            info->has_native_lib = true;
                            info->lib_arch = arch;
                            info->arch_compatible = host_match;
                            info->arch_note[0] = '\0';
                        }
                    }
                } else if (Q2Exp_IsKmq2ModuleFilename(f) && !info->has_native_lib) {
                    fntech2_binary_arch_t arch = Com_ProbeBinaryArchitecture(lib_path);
                    info->has_native_lib = true;
                    info->lib_arch = arch;
                    info->arch_compatible = false;
                    Q_strlcpy(info->arch_note, "kmq2 ABI", sizeof(info->arch_note));
                } else if (profile && profile->module_abi == FNTECH2_MODULE_ABI_KMQ2 &&
                           !info->has_native_lib &&
                           (!Q_stricmp(f, "gamex86.dll") || !Q_stricmp(f, "gamex86_64.dll") ||
                            !Q_stricmp(f, "gamex64.dll") || !Q_stricmp(f, "game.so") ||
                            !Q_stricmp(f, "gamex86_64.so") || !Q_stricmp(f, "game.dylib"))) {
                    fntech2_binary_arch_t arch = Com_ProbeBinaryArchitecture(lib_path);
                    info->has_native_lib = true;
                    info->lib_arch = arch;
                    info->arch_compatible = false;
                    Q_strlcpy(info->arch_note, "q2 ABI", sizeof(info->arch_note));
                }
            }
        }
        Z_Free(f);
    }
    Z_Free(list.files);
}

static int fs_mod_info_cmp(const void *a, const void *b)
{
    const fs_mod_info_t *ma = (const fs_mod_info_t *)a;
    const fs_mod_info_t *mb = (const fs_mod_info_t *)b;
    if (ma->is_base != mb->is_base)
        return ma->is_base ? -1 : 1;
    return Q_stricmp(ma->dir, mb->dir);
}

int FS_ListMods(fs_mod_info_t **out_mods)
{
    const fntech2_game_profile_t *profile = Com_ActiveGameProfile();
    const char *roots[2] = {
        sys_basedir ? sys_basedir->string : "",
        sys_homedir ? sys_homedir->string : ""
    };
    fs_mod_info_t *mods = NULL;
    int count = 0;
    int cap = 16;

    if (!out_mods)
        return 0;
    *out_mods = NULL;

    mods = Z_TagMallocz(sizeof(*mods) * (size_t)cap, TAG_FILESYSTEM);

    // Entry 0: active profile's base game.
    mods[0].is_base = true;
    mods[0].arch_compatible = true;
    Q_snprintf(mods[0].title, sizeof(mods[0].title), "%s (Base Game)",
               (profile && profile->title) ? profile->title : FS_BaseGame());
    Q_strlcpy(mods[0].arch_note, "base", sizeof(mods[0].arch_note));
    count = 1;

    if (profile && !profile->supports_mods) {
        *out_mods = mods;
        return count;
    }

    for (int r = 0; r < 2; r++) {
        if (!roots[r] || !roots[r][0])
            continue;
        if (r == 1 && !Q_stricmp(roots[0], roots[1]))
            continue;

        listfiles_t dirs = {
            .flags = FS_SEARCH_DIRSONLY,
            .baselen = strlen(roots[r]) + 1,
        };
        Sys_ListFiles_r(&dirs, roots[r], 0);

        for (int i = 0; i < dirs.count; i++) {
            char *name = dirs.files[i];
            if (FS_ValidateModDirectory(name, NULL, 0) && Q_stricmp(name, FS_BaseGame())) {
                int existing = -1;
                for (int j = 1; j < count; j++) {
                    if (!Q_stricmp(mods[j].dir, name)) {
                        existing = j;
                        break;
                    }
                }
                fs_mod_info_t tmp;
                memset(&tmp, 0, sizeof(tmp));
                if (existing >= 0) {
                    tmp = mods[existing];
                } else {
                    Q_strlcpy(tmp.dir, name, sizeof(tmp.dir));
                    Q_strlcpy(tmp.title, fs_mod_friendly_title(name), sizeof(tmp.title));
                    tmp.arch_compatible = true;
                }
                bool has_content = (existing >= 0);
                fs_inspect_mod_root(roots[r], name, &has_content, &tmp);
                if (has_content) {
                    if (tmp.has_native_lib) {
                        if (tmp.arch_compatible) {
                            Q_snprintf(tmp.arch_note, sizeof(tmp.arch_note), "%s",
                                       Com_BinaryArchName(tmp.lib_arch));
                        } else if (!tmp.arch_note[0]) {
                            Q_snprintf(tmp.arch_note, sizeof(tmp.arch_note), "needs %s",
                                       Com_BinaryArchName(tmp.lib_arch));
                        }
                    } else {
                        Q_strlcpy(tmp.arch_note, "data", sizeof(tmp.arch_note));
                    }
                    if (existing >= 0) {
                        mods[existing] = tmp;
                    } else {
                        if (count >= cap) {
                            cap *= 2;
                            mods = Z_Realloc(mods, sizeof(*mods) * (size_t)cap);
                        }
                        mods[count++] = tmp;
                    }
                }
            }
            Z_Free(name);
        }
        Z_Free(dirs.files);
    }

    if (count > 2)
        qsort(mods + 1, (size_t)(count - 1), sizeof(*mods), fs_mod_info_cmp);

    *out_mods = mods;
    return count;
}

void FS_FreeMods(fs_mod_info_t *mods)
{
    Z_Free(mods);
}

// this is called when local server starts up and gets it's latched variables,
// client receives a serverdata packet, or user changes the game by hand while
// disconnected
static void fs_game_changed(cvar_t *self)
{
    char *s = self->string;
    char reason[256];

    // validate it
    if (*s) {
        if (!Q_stricmp(s, FS_BaseGame()) ||
            (Com_GameIsQW() && !Q_stricmp(s, "qw")) ||
            (Com_GameIsHexenWorld() && !Q_stricmp(s, "hw"))) {
            Cvar_SetByVar(self, "", FROM_CODE);
        } else if (Com_GameUsesQ1Runtime() && (strchr(s, ',') || strchr(s, ';'))) {
            char copy[256];
            Q_strlcpy(copy, s, sizeof(copy));
            bool ok = true;
            char *p = copy;
            while (*p) {
                char *sep = p;
                while (*sep && *sep != ',' && *sep != ';') sep++;
                char saved = *sep;
                *sep = '\0';
                if (!p[0] || !FS_ValidateModDirectory(p, reason, sizeof(reason))) {
                    ok = false;
                    break;
                }
                if (!saved) break;
                p = sep + 1;
            }
            if (!ok) {
                Com_WPrintf("Rejecting game='%s': %s\n", s, reason[0] ? reason : "invalid mod stack");
                Cvar_Reset(self);
            }
        } else if (!FS_ValidateModDirectory(s, reason, sizeof(reason))) {
            Com_WPrintf("Rejecting game='%s': %s\n", s, reason[0] ? reason : "invalid mod directory");
            Cvar_Reset(self);
        }
    }

    // check for the first time startup
    if (!fs_base_searchpaths) {
        // start up with baseq2 by default
        setup_base_paths();

        // check for game override
        setup_game_paths();

        MapDB_Init();

        FS_Path_f();
        return;
    }

    // otherwise, restart the filesystem
    if (Com_GameUsesQ1Runtime()) {
        Q1_SV_PrepareGameSwitch();
    }

    CL_RestartFilesystem(false);

    FS_AddConfigFiles(false);

    if (Com_GameUsesQ1Runtime()) {
        Q1_SV_FinishGameSwitch(self->string);
    }
}

static void list_dirs(genctx_t *ctx, const char *path)
{
    listfiles_t list = {
        .flags = FS_SEARCH_DIRSONLY,
        .baselen = strlen(path) + 1,
    };

    Sys_ListFiles_r(&list, path, 0);

    for (int i = 0; i < list.count; i++) {
        char *s = list.files[i];

        if (COM_IsPath(s))
            Prompt_AddMatch(ctx, s);

        Z_Free(s);
    }

    Z_Free(list.files);
}

static void fs_game_generator(genctx_t *ctx)
{
    ctx->ignoredups = true;
#ifdef _WIN32
    ctx->ignorecase = true;
#endif

    list_dirs(ctx, sys_basedir->string);

    if (sys_homedir->string[0])
        list_dirs(ctx, sys_homedir->string);
}

// TODO: find a better home (lol) for me
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

static bool fs_real_path_exists(const char *path)
{
    return path && path[0] && os_access(path, F_OK) == 0;
}

static bool fs_real_rel_path_exists(const char *dir, const char *rel)
{
    char probe[MAX_OSPATH];
    if (!dir || !dir[0] || !rel || !rel[0])
        return false;
    if (Q_snprintf(probe, sizeof(probe), "%s/%s", dir, rel) < sizeof(probe) &&
        fs_real_path_exists(probe)) {
        return true;
    }
#ifndef _WIN32
    return FS_ResolveCaseInsensitivePath(dir, rel, probe, sizeof(probe));
#else
    return false;
#endif
}

static bool fs_dir_has_profile_data(const char *dir, int rerelease_mode)
{
    char rel[MAX_OSPATH];
    const fntech2_game_profile_t *profile = Com_ActiveGameProfile();

    if (!dir || !dir[0])
        return false;

    if (profile) {
        unsigned markers = Com_ProbeGameProfileMarkers(dir);
        if (markers & profile->install_marker)
            return true;
        if (profile->archive_flags & FNTECH2_ARCHIVE_SIN) {
            if (Q_snprintf(rel, sizeof(rel), "%s/pak0.sin", profile->base_game) < sizeof(rel) &&
                fs_real_rel_path_exists(dir, rel)) {
                return true;
            }
            return false;
        }
        if (profile->archive_flags & FNTECH2_ARCHIVE_PK3) {
            if (Q_snprintf(rel, sizeof(rel), "%s/pak0.pk3", profile->base_game) < sizeof(rel) &&
                fs_real_rel_path_exists(dir, rel)) {
                return true;
            }
            if (profile->id == FNTECH2_PROFILE_UFOAI &&
                Q_snprintf(rel, sizeof(rel), "%s/0ufos.pk3", profile->base_game) < sizeof(rel) &&
                fs_real_rel_path_exists(dir, rel)) {
                return true;
            }
            if (!(profile->archive_flags & FNTECH2_ARCHIVE_PAK)) {
                return false;
            }
        }
        if (profile->id == FNTECH2_PROFILE_HERETIC2) {
            if (Q_snprintf(rel, sizeof(rel), "%s/Htic2-0.pak", profile->base_game) < sizeof(rel) &&
                fs_real_rel_path_exists(dir, rel)) {
                return true;
            }
        }
    }

    if (rerelease_mode == RERELEASE_MODE_YES) {
        const char *kpf_name = Com_GameIsQ1RE() ? "QuakeEX.kpf" : "Q2Game.kpf";
        if (fs_real_rel_path_exists(dir, kpf_name)) {
            return true;
        }
    }

    if (Q_snprintf(rel, sizeof(rel), "%s/pak0.pak", FS_BaseGame()) < sizeof(rel) &&
        fs_real_rel_path_exists(dir, rel)) {
        return true;
    }

    if (profile && (profile->archive_flags & FNTECH2_ARCHIVE_DKPAK)) {
        if (Q_snprintf(rel, sizeof(rel), "%s/pak1.pak", profile->base_game) < sizeof(rel) &&
            fs_real_rel_path_exists(dir, rel)) {
            return true;
        }
    }

    if (profile && (profile->archive_flags & FNTECH2_ARCHIVE_ADAT)) {
        static const char *const dat_probes[] = {
            "maps.dat", "MAPS.dat", "models.dat", "MODELS.dat", "textures.dat", "TEXTURES.dat"
        };
        for (size_t i = 0; i < q_countof(dat_probes); i++) {
            if (Q_snprintf(rel, sizeof(rel), "%s/%s", profile->base_game, dat_probes[i]) < sizeof(rel) &&
                fs_real_rel_path_exists(dir, rel)) {
                return true;
            }
        }
    }

    return false;
}

static bool fs_is_portable_mode(void)
{
    if (fs_portable && fs_portable->integer != 0)
        return true;

    return fs_real_path_exists("./portable.txt");
}

static bool fs_homedir_is_explicit(void)
{
    return sys_homedir && strcmp(sys_homedir->string, sys_homedir->default_string) != 0;
}

/*
================
FS_FindBaseDir
================
*/
static void FS_FindBaseDir(void)
{
    bool portable = fs_is_portable_mode();

    // Don't try to detect the base directory if it was already explicitly specified
    bool detect_base_dir = !strcmp(sys_basedir->string, sys_basedir->default_string);
    /* Only detect libdir on Windows:
     * At least on Linux, a detected game directory probably contains a game .DLL, but no .SO,
     * so we're better off using our own game .SOs from the default dir */
#ifdef _WIN32
    detect_base_dir &= !strcmp(sys_libdir->string, sys_libdir->default_string);
#endif

    // Prefer local game data beside the executable before falling back to store auto-discovery
    if (detect_base_dir && fs_dir_has_profile_data(sys_basedir->string, com_rerelease->integer)) {
        Com_DPrintf("Using local game data in '%s' (skipping store auto-discovery)\n", sys_basedir->string);
        detect_base_dir = false;
    }

    if (detect_base_dir) {
        // find Steam / store installation dir for the active profile
        char client_dir[MAX_OSPATH] = { 0 };
        const fntech2_game_profile_t *profile = Com_ActiveGameProfile();

        if (profile && profile->discovery_mode == FNTECH2_DISCOVERY_STEAM_APP) {
            Steam_FindProfilePath(profile, client_dir, sizeof(client_dir));
        } else {
            const sys_getinstalledgamepath_func_t *gamepath_func = gamepath_funcs;
            while (*gamepath_func && !(*gamepath_func)(com_rerelease->integer, client_dir, sizeof(client_dir)))
            {
                gamepath_func++;
            }
        }

        // Don't set an "empty" base dir, use defaults instead
        if (*client_dir) {
            Cvar_Set("basedir", client_dir);
        #ifdef _WIN32
            Cvar_Set("libdir", client_dir);
        #endif
        }
    }

    if (portable && !fs_homedir_is_explicit()) {
        Cvar_Set("homedir", ".");
        Com_Printf("Portable mode enabled: using '%s' as homedir\n", sys_homedir->string);
    }

    // TODO: find a better home (lol) for me
#ifdef _WIN32
    if (!portable && com_rerelease->integer == RERELEASE_MODE_YES && !sys_homedir->string[0]) {
        char homedir[MAX_OSPATH];
        if (Sys_GetRereleaseHomeDir(homedir, sizeof(homedir) - 2)) {
            FS_NormalizePath(homedir);
            Cvar_Set("homedir", homedir);
        }
    }
#endif
}

/*
================
FS_Init
================
*/
void FS_Init(void)
{
    Com_Printf("------- FS_Init -------\n");
    fs_generation++;

    List_Init(&fs_hard_links);
    List_Init(&fs_soft_links);

    Cmd_Register(c_fs);

    fs_autoexec = Cvar_Get("fs_autoexec", "1", 0);
    fs_portable = Cvar_Get("fs_portable", "0", CVAR_NOSET);
    fs_dir_index = Cvar_Get("fs_dir_index", "1", CVAR_ARCHIVE);
    fs_parallel_io = Cvar_Get("fs_parallel_io", "1", CVAR_ARCHIVE);
    fs_allow_pk3 = Cvar_Get("fs_allow_pk3", "0", CVAR_ARCHIVE);
    if (Com_GameIsKMQ2Standard()) {
        fs_basegame  = Cvar_Get("basegame", "", CVAR_LATCH | CVAR_NOARCHIVE);
        fs_basegame2 = Cvar_Get("basegame2", "", CVAR_LATCH | CVAR_NOARCHIVE);
        fs_basegame3 = Cvar_Get("basegame3", "", CVAR_LATCH | CVAR_NOARCHIVE);
    }

#if USE_DEBUG
    fs_debug = Cvar_Get("fs_debug", "0", 0);
#endif

#if USE_TESTS
    fs_fuzz_factor = Cvar_Get("fs_fuzz_factor", "0", 0);
    fs_fuzz_filter = Cvar_Get("fs_fuzz_filter", "*", 0);
#endif

    // get the game cvar and start the filesystem
    // (profile policy strips CVAR_LATCH on Q1 runtime for live `game <mod>` switching)
    fs_game = Cvar_Get("game", DEFGAME, CVAR_LATCH | CVAR_SERVERINFO | CVAR_NOARCHIVE);

    if (com_rerelease->integer != RERELEASE_MODE_NEVER) {
        FS_FindBaseDir();
    } else if (fs_is_portable_mode() && !fs_homedir_is_explicit()) {
        Cvar_Set("homedir", ".");
        Com_Printf("Portable mode enabled: using '%s' as homedir\n", sys_homedir->string);
    }

    // Warn on a common misconfiguration: pointing basedir directly at the base game dir
    {
        const char *base_game = FS_BaseGame();
        char nested_rel[MAX_OSPATH];
        if (Q_snprintf(nested_rel, sizeof(nested_rel), "%s/pak0.pak", base_game) < sizeof(nested_rel) &&
            fs_real_rel_path_exists(sys_basedir->string, "pak0.pak") &&
            !fs_real_rel_path_exists(sys_basedir->string, nested_rel)) {
            Com_WPrintf("basedir '%s' contains pak0.pak directly; pass the parent directory containing '%s/' instead.\n",
                        sys_basedir->string, base_game);
        }
    }

    fs_game->changed = fs_game_changed;
    fs_game->generator = fs_game_generator;
    fs_game_changed(fs_game);

    FS_Storage_Init();
    FS_SidecarPkg_Init();

    Com_Printf("-----------------------\n");

    Loc_Init();
}
