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

#include "common/online.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
#include <time.h>
#endif

#ifndef FNTECH2_ONLINE_TEST_ONLY
#include "shared/shared.h"
#include "common/cmd.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/files.h"
#include "common/game_profile.h"
#include "system/system.h"
#endif

/* =========================================================================
 * Platform default optional bridge filenames (executable directory only).
 * ========================================================================= */
#if defined(_WIN32)
#if defined(_WIN64)
#define FNTECH2_DEFAULT_PLATFORM_LIB    "fntech2_platform64.dll"
#define FNTECH2_DEFAULT_ONLINE_LIB      "fntech2_online64.dll"
#else
#define FNTECH2_DEFAULT_PLATFORM_LIB    "fntech2_platform.dll"
#define FNTECH2_DEFAULT_ONLINE_LIB      "fntech2_online.dll"
#endif
#elif defined(__APPLE__)
#define FNTECH2_DEFAULT_PLATFORM_LIB    "libfntech2_platform.dylib"
#define FNTECH2_DEFAULT_ONLINE_LIB      "libfntech2_online.dylib"
#else
#define FNTECH2_DEFAULT_PLATFORM_LIB    "libfntech2_platform.so"
#define FNTECH2_DEFAULT_ONLINE_LIB      "libfntech2_online.so"
#endif

#define FNTECH2_ONLINE_MAX_OBSERVERS    8u
#define FNTECH2_ONLINE_EVENT_QUEUE_CAP  64u

typedef struct {
    fntech2_online_event_observer_fn fn;
    void *user_data;
} online_observer_t;

typedef struct {
    bool initialized;
    bool profile_eligible;
    uint32_t active_roles;

    void *platform_handle;
    const fntech2_platform_provider_t *platform;
    uint64_t platform_caps;
    bool platform_started;

    void *service_handle;
    const fntech2_online_provider_t *service;
    uint64_t service_caps;
    bool service_started;
    bool voice_transmitting;

    fntech2_online_host_t host;

    online_observer_t observers[FNTECH2_ONLINE_MAX_OBSERVERS];

    /* Bounded FIFO for provider-emitted events dispatched in Online_Frame. */
    fntech2_online_event_t event_queue[FNTECH2_ONLINE_EVENT_QUEUE_CAP];
    uint32_t event_head;
    uint32_t event_count;
} online_state_t;

static online_state_t g_online;

#ifdef _WIN32
static SRWLOCK g_online_event_lock = SRWLOCK_INIT;
static inline void online_event_lock(void)   { AcquireSRWLockExclusive(&g_online_event_lock); }
static inline void online_event_unlock(void) { ReleaseSRWLockExclusive(&g_online_event_lock); }
#else
static pthread_mutex_t g_online_event_lock = PTHREAD_MUTEX_INITIALIZER;
static inline void online_event_lock(void)   { pthread_mutex_lock(&g_online_event_lock); }
static inline void online_event_unlock(void) { pthread_mutex_unlock(&g_online_event_lock); }
#endif

#ifndef FNTECH2_ONLINE_TEST_ONLY
static cvar_t *online_platformLib;
static cvar_t *online_serviceLib;
static cvar_t *cl_discord_rpc;
static cvar_t *cl_discord_rpc_client_id;
#endif

/* =========================================================================
 * Optional fail-silent local-IPC Discord Rich Presence (#105)
 * ========================================================================= */
static void online_strlcpy(char *dst, const char *src, size_t cap);
static uint64_t online_now_ms(void);
#define DISCORD_IPC_OP_HANDSHAKE 0u
#define DISCORD_IPC_OP_FRAME     1u
#define DISCORD_IPC_OP_CLOSE     2u
#define DISCORD_IPC_DEFAULT_ID   "1358124000000000000"

typedef struct {
#ifdef _WIN32
    HANDLE   pipe;
#else
    int      fd;
#endif
    bool     connected;
    bool     dirty;
    bool     retry_scheduled;
    uint64_t next_retry_ms;
    int64_t  session_start_ts;
    uint32_t nonce;
    char     details[128];
    char     state[128];
    int      players;
    int      max_players;
} discord_rpc_state_t;

static discord_rpc_state_t g_discord = {
#ifdef _WIN32
    .pipe = INVALID_HANDLE_VALUE,
#else
    .fd = -1,
#endif
    .connected = false,
};

static size_t discord_json_escape(const char *src, char *dst, size_t dst_cap)
{
    if (!dst || dst_cap == 0) {
        return 0;
    }
    size_t w = 0;
    if (src) {
        const unsigned char *p = (const unsigned char *)src;
        while (*p) {
            unsigned char c = *p;
            if (c < 0x20u || c == 0x7fu) {
                p++;
                continue;
            }
            if (c < 0x80u) {
                if (c == '"' || c == '\\') {
                    if (w + 2 >= dst_cap) break;
                    dst[w++] = '\\';
                    dst[w++] = (char)c;
                } else {
                    if (w + 1 >= dst_cap) break;
                    dst[w++] = (char)c;
                }
                p++;
                continue;
            }
            /* Validate UTF-8 multi-byte sequences; skip stray high-bit Quake bytes
             * so Discord IPC JSON is always well-formed UTF-8. */
            size_t seq_len = 0;
            if ((c & 0xE0u) == 0xC0u && c >= 0xC2u &&
                (p[1] & 0xC0u) == 0x80u) {
                seq_len = 2;
            } else if ((c & 0xF0u) == 0xE0u &&
                       (p[1] & 0xC0u) == 0x80u && (p[2] & 0xC0u) == 0x80u &&
                       !(c == 0xE0u && p[1] < 0xA0u) &&
                       !(c == 0xEDu && p[1] >= 0xA0u)) {
                seq_len = 3;
            } else if ((c & 0xF8u) == 0xF0u && c <= 0xF4u &&
                       (p[1] & 0xC0u) == 0x80u && (p[2] & 0xC0u) == 0x80u &&
                       (p[3] & 0xC0u) == 0x80u &&
                       !(c == 0xF0u && p[1] < 0x90u) &&
                       !(c == 0xF4u && p[1] >= 0x90u)) {
                seq_len = 4;
            }
            if (seq_len == 0) {
                p++;
                continue;
            }
            if (w + seq_len >= dst_cap) break;
            memcpy(dst + w, p, seq_len);
            w += seq_len;
            p += seq_len;
        }
    }
    dst[w] = '\0';
    return w;
}

size_t Online_DiscordFormatActivityJson(int pid,
                                        const char *details,
                                        const char *state,
                                        int64_t start_ts,
                                        uint32_t nonce,
                                        char *out,
                                        size_t out_sz)
{
    if (!out || out_sz == 0) {
        return 0;
    }
    char esc_details[256];
    char esc_state[256];
    discord_json_escape(details && details[0] ? details : "fnTech2", esc_details, sizeof(esc_details));
    discord_json_escape(state && state[0] ? state : "In Menu", esc_state, sizeof(esc_state));

    int n = snprintf(out, out_sz,
                     "{\"cmd\":\"SET_ACTIVITY\",\"args\":{\"pid\":%d,"
                     "\"activity\":{\"details\":\"%s\",\"state\":\"%s\","
                     "\"timestamps\":{\"start\":%lld}}},\"nonce\":\"fntech2-%u\"}",
                     pid, esc_details, esc_state,
                     (long long)(start_ts > 0 ? start_ts : 0),
                     (unsigned)nonce);
    if (n < 0 || (size_t)n >= out_sz) {
        /* Never emit truncated, malformed JSON over Discord IPC. */
        out[0] = '\0';
        return 0;
    }
    return (size_t)n;
}

size_t Online_DiscordBuildIpcFrame(uint32_t opcode,
                                   const char *json_payload,
                                   uint8_t *out_buf,
                                   size_t out_cap)
{
    if (!json_payload || !out_buf || out_cap < 8u) {
        return 0;
    }
    size_t plen = strlen(json_payload);
    if (plen > out_cap - 8u) {
        return 0;
    }
    /* Little-endian 8-byte Discord IPC header: opcode (u32), length (u32) */
    out_buf[0] = (uint8_t)(opcode & 0xffu);
    out_buf[1] = (uint8_t)((opcode >> 8) & 0xffu);
    out_buf[2] = (uint8_t)((opcode >> 16) & 0xffu);
    out_buf[3] = (uint8_t)((opcode >> 24) & 0xffu);
    uint32_t len32 = (uint32_t)plen;
    out_buf[4] = (uint8_t)(len32 & 0xffu);
    out_buf[5] = (uint8_t)((len32 >> 8) & 0xffu);
    out_buf[6] = (uint8_t)((len32 >> 16) & 0xffu);
    out_buf[7] = (uint8_t)((len32 >> 24) & 0xffu);
    memcpy(out_buf + 8u, json_payload, plen);
    return 8u + plen;
}

static bool discord_ipc_write(uint32_t opcode, const char *payload)
{
    uint8_t frame[1024];
    size_t flen = Online_DiscordBuildIpcFrame(opcode, payload, frame, sizeof(frame));
    if (flen == 0) {
        return false;
    }
#ifdef _WIN32
    if (g_discord.pipe == INVALID_HANDLE_VALUE) {
        return false;
    }
    DWORD written = 0;
    if (!WriteFile(g_discord.pipe, frame, (DWORD)flen, &written, NULL) || written != (DWORD)flen) {
        return false;
    }
    return true;
#else
    if (g_discord.fd < 0) {
        return false;
    }
    ssize_t w = send(g_discord.fd, frame, flen, MSG_DONTWAIT
#ifdef MSG_NOSIGNAL
                     | MSG_NOSIGNAL
#endif
    );
    return w == (ssize_t)flen;
#endif
}

static void discord_ipc_close(bool send_close)
{
    if (g_discord.connected && send_close) {
        (void)discord_ipc_write(DISCORD_IPC_OP_CLOSE, "{}");
    }
#ifdef _WIN32
    if (g_discord.pipe != INVALID_HANDLE_VALUE) {
        CloseHandle(g_discord.pipe);
        g_discord.pipe = INVALID_HANDLE_VALUE;
    }
#else
    if (g_discord.fd >= 0) {
        close(g_discord.fd);
        g_discord.fd = -1;
    }
#endif
    g_discord.connected = false;
}

#ifndef FNTECH2_ONLINE_TEST_ONLY
static bool discord_ipc_try_connect(const char *client_id)
{
    char esc_id[64];
    discord_json_escape((client_id && client_id[0]) ? client_id : DISCORD_IPC_DEFAULT_ID,
                        esc_id, sizeof(esc_id));
    char handshake[160];
    snprintf(handshake, sizeof(handshake), "{\"v\":1,\"client_id\":\"%s\"}", esc_id);

#ifdef _WIN32
    for (int i = 0; i < 10; i++) {
        char pname[64];
        snprintf(pname, sizeof(pname), "\\\\.\\pipe\\discord-ipc-%d", i);
        HANDLE h = CreateFileA(pname, GENERIC_READ | GENERIC_WRITE, 0, NULL,
                               OPEN_EXISTING, 0, NULL);
        if (h != INVALID_HANDLE_VALUE) {
            DWORD mode = PIPE_NOWAIT;
            SetNamedPipeHandleState(h, &mode, NULL, NULL);
            g_discord.pipe = h;
            g_discord.connected = true;
            if (discord_ipc_write(DISCORD_IPC_OP_HANDSHAKE, handshake)) {
                return true;
            }
            discord_ipc_close(false);
        }
    }
    return false;
#else
    const char *roots[5];
    int nroots = 0;
    const char *e;
    if ((e = getenv("XDG_RUNTIME_DIR")) && e[0]) roots[nroots++] = e;
    if ((e = getenv("TMPDIR")) && e[0])          roots[nroots++] = e;
    if ((e = getenv("TMP")) && e[0])             roots[nroots++] = e;
    if ((e = getenv("TEMP")) && e[0])            roots[nroots++] = e;
    roots[nroots++] = "/tmp";

    static const char *const subdirs[] = { "", "/app/com.discordapp.Discord" };
    for (int r = 0; r < nroots; r++) {
        for (size_t s = 0; s < sizeof(subdirs) / sizeof(subdirs[0]); s++) {
            for (int i = 0; i < 10; i++) {
                struct sockaddr_un addr;
                memset(&addr, 0, sizeof(addr));
                addr.sun_family = AF_UNIX;
                int n = snprintf(addr.sun_path, sizeof(addr.sun_path),
                                 "%s%s/discord-ipc-%d", roots[r], subdirs[s], i);
                if (n <= 0 || (size_t)n >= sizeof(addr.sun_path)) continue;
                int fd = socket(AF_UNIX, SOCK_STREAM, 0);
                if (fd < 0) continue;
                int flags = fcntl(fd, F_GETFL, 0);
                if (flags >= 0) fcntl(fd, F_SETFL, flags | O_NONBLOCK);
                int cres = connect(fd, (struct sockaddr *)&addr, sizeof(addr));
                if (cres == 0 || (cres < 0 && errno == EINPROGRESS)) {
                    g_discord.fd = fd;
                    g_discord.connected = true;
                    if (discord_ipc_write(DISCORD_IPC_OP_HANDSHAKE, handshake)) {
                        return true;
                    }
                    discord_ipc_close(false);
                } else {
                    close(fd);
                }
            }
        }
    }
    return false;
#endif
}
#endif

void Online_DiscordSetPresence(const char *details,
                               const char *state,
                               int players,
                               int max_players)
{
    const char *d = (details && details[0]) ? details : "fnTech2";
    char st_buf[128];
    if (max_players > 1 && players > 0) {
        snprintf(st_buf, sizeof(st_buf), "%s (%d/%d)",
                 (state && state[0]) ? state : "Multiplayer", players, max_players);
    } else {
        online_strlcpy(st_buf, (state && state[0]) ? state : "In Menu", sizeof(st_buf));
    }

    if (strcmp(g_discord.details, d) == 0 &&
        strcmp(g_discord.state, st_buf) == 0 &&
        g_discord.players == players &&
        g_discord.max_players == max_players) {
        return;
    }
    online_strlcpy(g_discord.details, d, sizeof(g_discord.details));
    online_strlcpy(g_discord.state, st_buf, sizeof(g_discord.state));
    g_discord.players = players;
    g_discord.max_players = max_players;
    g_discord.dirty = true;
}

void Online_DiscordFrame(void)
{
#ifndef FNTECH2_ONLINE_TEST_ONLY
    if (!cl_discord_rpc) {
        cl_discord_rpc = Cvar_Get("cl_discord_rpc", "0", CVAR_ARCHIVE);
        cl_discord_rpc_client_id = Cvar_Get("cl_discord_rpc_client_id", "", CVAR_ARCHIVE);
    }
    if (!cl_discord_rpc->integer) {
        if (g_discord.connected) {
            discord_ipc_close(true);
        }
        return;
    }
    if (COM_DEDICATED) {
        return;
    }

    uint64_t now = online_now_ms();
    if (!g_discord.connected) {
        if (g_discord.retry_scheduled && now < g_discord.next_retry_ms) {
            return;
        }
        const char *cid = (cl_discord_rpc_client_id && cl_discord_rpc_client_id->string[0])
                              ? cl_discord_rpc_client_id->string
                              : DISCORD_IPC_DEFAULT_ID;
        if (!discord_ipc_try_connect(cid)) {
            g_discord.retry_scheduled = true;
            g_discord.next_retry_ms = now + 15000ull;
            return;
        }
        g_discord.retry_scheduled = false;
        if (g_discord.session_start_ts == 0) {
            g_discord.session_start_ts = (int64_t)time(NULL);
        }
        g_discord.dirty = true;
    }

    /* Drain any pending inbound Discord IPC bytes non-blockingly so the pipe never stalls,
     * and detect peer disconnects so we can cleanly reconnect on the next retry window. */
#ifdef _WIN32
    if (g_discord.pipe != INVALID_HANDLE_VALUE) {
        for (int iter = 0; iter < 16; iter++) {
            DWORD avail = 0;
            if (!PeekNamedPipe(g_discord.pipe, NULL, 0, NULL, &avail, NULL)) {
                DWORD err = GetLastError();
                if (err == ERROR_BROKEN_PIPE || err == ERROR_PIPE_NOT_CONNECTED) {
                    discord_ipc_close(false);
                    g_discord.retry_scheduled = true;
                    g_discord.next_retry_ms = now + 15000ull;
                    return;
                }
                break;
            }
            if (avail == 0) {
                break;
            }
            char trash[512];
            DWORD got = 0;
            DWORD to_read = avail < sizeof(trash) ? avail : (DWORD)sizeof(trash);
            if (!ReadFile(g_discord.pipe, trash, to_read, &got, NULL) || got == 0) {
                break;
            }
        }
    }
#else
    if (g_discord.fd >= 0) {
        char trash[512];
        for (int iter = 0; iter < 16; iter++) {
            ssize_t r = recv(g_discord.fd, trash, sizeof(trash), MSG_DONTWAIT);
            if (r > 0) {
                continue;
            }
            if (r == 0 || (r < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
                discord_ipc_close(false);
                g_discord.retry_scheduled = true;
                g_discord.next_retry_ms = now + 15000ull;
                return;
            }
            break;
        }
    }
#endif

    if (g_discord.dirty) {
        char json[768];
        int pid =
#ifdef _WIN32
            (int)GetCurrentProcessId();
#else
            (int)getpid();
#endif
        g_discord.nonce++;
        if (Online_DiscordFormatActivityJson(pid, g_discord.details, g_discord.state,
                                             g_discord.session_start_ts, g_discord.nonce,
                                             json, sizeof(json)) > 0) {
            if (!discord_ipc_write(DISCORD_IPC_OP_FRAME, json)) {
                discord_ipc_close(false);
                g_discord.retry_scheduled = true;
                g_discord.next_retry_ms = now + 15000ull;
                return;
            }
        }
        g_discord.dirty = false;
    }
#endif
}

void Online_DiscordShutdown(void)
{
    discord_ipc_close(true);
    g_discord.dirty = false;
    g_discord.retry_scheduled = false;
    g_discord.next_retry_ms = 0;
    g_discord.session_start_ts = 0;
}

/* =========================================================================
 * Bounded string / utility helpers
 * ========================================================================= */
static void online_strlcpy(char *dst, const char *src, size_t cap)
{
    if (!dst || cap == 0) {
        return;
    }
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t i = 0;
    while (i + 1u < cap && src[i] != '\0') {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static void online_dprintf(const char *fmt, const char *arg)
{
#ifndef FNTECH2_ONLINE_TEST_ONLY
    Com_DPrintf(fmt, arg ? arg : "");
#else
    (void)fmt;
    (void)arg;
#endif
}

static uint64_t online_now_ms(void)
{
#ifndef FNTECH2_ONLINE_TEST_ONLY
    return (uint64_t)Sys_Milliseconds();
#elif defined(_WIN32)
    return (uint64_t)GetTickCount64();
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0) {
        return (uint64_t)ts.tv_sec * 1000ull + (uint64_t)(ts.tv_nsec / 1000000l);
    }
    return 0ull;
#endif
}

/* =========================================================================
 * Hardened path validation & executable directory resolution
 * ========================================================================= */
static bool online_has_traversal(const char *path)
{
    if (!path || !path[0]) {
        return true;
    }
    for (const char *p = path; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c < 0x20u || c == 0x7fu) {
            return true;
        }
        if (p[0] == '.' && p[1] == '.') {
            bool left_sep = (p == path) || p[-1] == '/' || p[-1] == '\\';
            bool right_sep = (p[2] == '\0') || p[2] == '/' || p[2] == '\\';
            if (left_sep && right_sep) {
                return true;
            }
        }
    }
    return false;
}

static bool online_is_absolute_path(const char *path)
{
    if (!path || !path[0]) {
        return false;
    }
#ifdef _WIN32
    if (isalpha((unsigned char)path[0]) && path[1] == ':' &&
        (path[2] == '\\' || path[2] == '/')) {
        return true;
    }
    return false;
#else
    return path[0] == '/';
#endif
}

static bool online_is_bare_filename(const char *name)
{
    if (!name || !name[0]) {
        return false;
    }
    if (online_has_traversal(name)) {
        return false;
    }
    for (const char *p = name; *p; p++) {
        if (*p == '/' || *p == '\\' || *p == ':') {
            return false;
        }
    }
    return true;
}

static bool online_validate_lib_path(const char *path, bool allow_absolute)
{
    if (!path || !path[0]) {
        return false;
    }
    if (strlen(path) >= FNTECH2_ONLINE_PATH_CAPACITY) {
        return false;
    }
    if (online_has_traversal(path)) {
        return false;
    }
    if (online_is_bare_filename(path)) {
        return true;
    }
    if (allow_absolute && online_is_absolute_path(path)) {
        return true;
    }
    return false;
}

static bool online_get_executable_dir(char *out_dir, size_t out_cap)
{
    if (!out_dir || out_cap < 2u) {
        return false;
    }
    out_dir[0] = '\0';

#ifdef _WIN32
    char buf[FNTECH2_ONLINE_PATH_CAPACITY];
    DWORD len = GetModuleFileNameA(NULL, buf, (DWORD)sizeof(buf));
    if (len == 0 || len >= (DWORD)sizeof(buf)) {
        return false;
    }
    buf[len] = '\0';
    char *slash = strrchr(buf, '\\');
    char *fslash = strrchr(buf, '/');
    if (fslash && (!slash || fslash > slash)) {
        slash = fslash;
    }
    if (!slash) {
        return false;
    }
    *slash = '\0';
    online_strlcpy(out_dir, buf, out_cap);
    return out_dir[0] != '\0';
#elif defined(__APPLE__)
    char buf[FNTECH2_ONLINE_PATH_CAPACITY];
    uint32_t size = (uint32_t)sizeof(buf);
    if (_NSGetExecutablePath(buf, &size) != 0) {
        return false;
    }
    char *slash = strrchr(buf, '/');
    if (!slash) {
        return false;
    }
    *slash = '\0';
    online_strlcpy(out_dir, buf, out_cap);
    return out_dir[0] != '\0';
#else
    char buf[FNTECH2_ONLINE_PATH_CAPACITY];
    ssize_t len = readlink("/proc/self/exe", buf, sizeof(buf) - 1u);
    if (len <= 0 || (size_t)len >= sizeof(buf)) {
        return false;
    }
    buf[len] = '\0';
    char *slash = strrchr(buf, '/');
    if (!slash) {
        return false;
    }
    *slash = '\0';
    online_strlcpy(out_dir, buf, out_cap);
    return out_dir[0] != '\0';
#endif
}

static bool online_resolve_library_path(const char *override_path,
                                        const char *default_bare_name,
                                        char *out_path,
                                        size_t out_cap)
{
    if (!out_path || out_cap < 2u) {
        return false;
    }
    out_path[0] = '\0';

    if (override_path && override_path[0]) {
        if (!online_validate_lib_path(override_path, true)) {
            return false;
        }
        if (online_is_absolute_path(override_path)) {
            online_strlcpy(out_path, override_path, out_cap);
            return true;
        }
        /* Bare override filename resolves strictly inside executable dir. */
        default_bare_name = override_path;
    }

    if (!online_is_bare_filename(default_bare_name)) {
        return false;
    }

    char exe_dir[FNTECH2_ONLINE_PATH_CAPACITY];
    if (!online_get_executable_dir(exe_dir, sizeof(exe_dir))) {
        return false;
    }

#ifdef _WIN32
    int written = snprintf(out_path, out_cap, "%s\\%s", exe_dir, default_bare_name);
#else
    int written = snprintf(out_path, out_cap, "%s/%s", exe_dir, default_bare_name);
#endif
    if (written <= 0 || (size_t)written >= out_cap) {
        out_path[0] = '\0';
        return false;
    }
    return true;
}

static bool online_file_exists(const char *path)
{
    if (!path || !path[0]) {
        return false;
    }
#ifdef _WIN32
    DWORD attrs = GetFileAttributesA(path);
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
#else
    return access(path, R_OK) == 0;
#endif
}

static void *online_os_load_lib(const char *abs_path)
{
    if (!abs_path || !abs_path[0] || !online_file_exists(abs_path)) {
        return NULL;
    }
#ifdef _WIN32
    HMODULE mod = LoadLibraryExA(abs_path, NULL,
                                 LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR |
                                 LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    if (!mod && GetLastError() == ERROR_INVALID_PARAMETER) {
        mod = LoadLibraryA(abs_path);
    }
    return (void *)mod;
#else
    return dlopen(abs_path, RTLD_NOW | RTLD_LOCAL);
#endif
}

static void online_os_free_lib(void *handle)
{
    if (!handle) {
        return;
    }
#ifdef _WIN32
    FreeLibrary((HMODULE)handle);
#else
    dlclose(handle);
#endif
}

static void *online_os_sym_raw(void *handle, const char *sym)
{
    if (!handle || !sym) {
        return NULL;
    }
#ifdef _WIN32
    FARPROC fp = GetProcAddress((HMODULE)handle, sym);
    void *ptr = NULL;
    memcpy(&ptr, &fp, sizeof(ptr));
    return ptr;
#else
    return dlsym(handle, sym);
#endif
}

/* =========================================================================
 * Strict per-capability ABI table validation
 * ========================================================================= */
#define ONLINE_HAS_FIELD(ptr, type, field) \
    ((ptr)->size >= (offsetof(type, field) + sizeof((ptr)->field)))

static bool online_platform_base_valid(const fntech2_platform_provider_t *p)
{
    if (!p) {
        return false;
    }
    if (!ONLINE_HAS_FIELD(p, fntech2_platform_provider_t, get_status)) {
        return false;
    }
    if (p->abi_version != FNTECH2_ONLINE_ABI_VERSION) {
        return false;
    }
    if (p->info.abi_version != FNTECH2_ONLINE_ABI_VERSION ||
        p->info.size < sizeof(fntech2_online_provider_info_t)) {
        return false;
    }
    return p->startup && p->shutdown && p->run_callbacks && p->get_status;
}

static uint64_t online_filter_platform_caps(const fntech2_platform_provider_t *p,
                                            uint64_t raw_caps)
{
    uint64_t caps = 0ull;
    if (!online_platform_base_valid(p)) {
        return 0ull;
    }

    if (raw_caps & FNTECH2_PLATFORM_CAP_CLIENT) {
        caps |= FNTECH2_PLATFORM_CAP_CLIENT;
    }
    if ((raw_caps & FNTECH2_PLATFORM_CAP_IDENTITY) &&
        ONLINE_HAS_FIELD(p, fntech2_platform_provider_t, is_subscribed_app) &&
        p->is_subscribed_app) {
        caps |= FNTECH2_PLATFORM_CAP_IDENTITY;
    }
    if ((raw_caps & FNTECH2_PLATFORM_CAP_ACHIEVEMENTS) &&
        ONLINE_HAS_FIELD(p, fntech2_platform_provider_t, store_stats) &&
        p->unlock_achievement && p->get_achievement && p->store_stats) {
        caps |= FNTECH2_PLATFORM_CAP_ACHIEVEMENTS;
    }
    if ((raw_caps & FNTECH2_PLATFORM_CAP_STATS) &&
        ONLINE_HAS_FIELD(p, fntech2_platform_provider_t, store_stats) &&
        p->get_stat_i32 && p->set_stat_i32 && p->get_stat_f32 &&
        p->set_stat_f32 && p->store_stats) {
        caps |= FNTECH2_PLATFORM_CAP_STATS;
    }
    if ((raw_caps & FNTECH2_PLATFORM_CAP_RICH_PRESENCE) &&
        ONLINE_HAS_FIELD(p, fntech2_platform_provider_t, clear_rich_presence) &&
        p->set_rich_presence && p->clear_rich_presence) {
        caps |= FNTECH2_PLATFORM_CAP_RICH_PRESENCE;
    }
    if ((raw_caps & FNTECH2_PLATFORM_CAP_OVERLAY) &&
        ONLINE_HAS_FIELD(p, fntech2_platform_provider_t, open_overlay_dialog) &&
        p->open_overlay_url && p->open_overlay_dialog) {
        caps |= FNTECH2_PLATFORM_CAP_OVERLAY;
    }
    if ((raw_caps & FNTECH2_PLATFORM_CAP_FRIENDS) &&
        ONLINE_HAS_FIELD(p, fntech2_platform_provider_t, invite_friend) &&
        p->get_friends && p->invite_friend) {
        caps |= FNTECH2_PLATFORM_CAP_FRIENDS;
    }
    if ((raw_caps & FNTECH2_PLATFORM_CAP_AVATARS) &&
        ONLINE_HAS_FIELD(p, fntech2_platform_provider_t, get_avatar_rgba) &&
        p->get_avatar_rgba) {
        caps |= FNTECH2_PLATFORM_CAP_AVATARS;
    }
    if ((raw_caps & FNTECH2_PLATFORM_CAP_AUTH_TICKET) &&
        ONLINE_HAS_FIELD(p, fntech2_platform_provider_t, cancel_auth_ticket) &&
        p->get_auth_ticket && p->cancel_auth_ticket) {
        caps |= FNTECH2_PLATFORM_CAP_AUTH_TICKET;
    }
    if ((raw_caps & FNTECH2_PLATFORM_CAP_CLOUD_STORAGE) &&
        ONLINE_HAS_FIELD(p, fntech2_platform_provider_t, cloud_delete) &&
        p->cloud_write && p->cloud_read && p->cloud_delete) {
        caps |= FNTECH2_PLATFORM_CAP_CLOUD_STORAGE;
    }
    if (raw_caps & FNTECH2_PLATFORM_CAP_SERVER) {
        caps |= FNTECH2_PLATFORM_CAP_SERVER;
    }

    return caps;
}

static bool online_service_base_valid(const fntech2_online_provider_t *p)
{
    if (!p) {
        return false;
    }
    if (!ONLINE_HAS_FIELD(p, fntech2_online_provider_t, get_status)) {
        return false;
    }
    if (p->abi_version != FNTECH2_ONLINE_ABI_VERSION) {
        return false;
    }
    if (p->info.abi_version != FNTECH2_ONLINE_ABI_VERSION ||
        p->info.size < sizeof(fntech2_online_provider_info_t)) {
        return false;
    }
    return p->startup && p->shutdown && p->run_callbacks && p->get_status;
}

static uint64_t online_filter_service_caps(const fntech2_online_provider_t *p,
                                           uint64_t raw_caps)
{
    uint64_t caps = 0ull;
    if (!online_service_base_valid(p)) {
        return 0ull;
    }

    if ((raw_caps & FNTECH2_ONLINE_CAP_SESSION_AUTH) &&
        ONLINE_HAS_FIELD(p, fntech2_online_provider_t, sign_out) &&
        p->sign_in && p->sign_out) {
        caps |= FNTECH2_ONLINE_CAP_SESSION_AUTH;
    }
    if ((raw_caps & FNTECH2_ONLINE_CAP_LOBBY_SEARCH) &&
        ONLINE_HAS_FIELD(p, fntech2_online_provider_t, get_lobby_search_results) &&
        p->search_lobbies && p->cancel_lobby_search && p->get_lobby_search_results) {
        caps |= FNTECH2_ONLINE_CAP_LOBBY_SEARCH;
    }
    if ((raw_caps & FNTECH2_ONLINE_CAP_LOBBY_HOST_JOIN) &&
        ONLINE_HAS_FIELD(p, fntech2_online_provider_t, get_active_lobby) &&
        p->create_lobby && p->join_lobby_by_id && p->join_lobby_by_code &&
        p->leave_lobby && p->update_lobby_properties && p->kick_lobby_member &&
        p->get_active_lobby) {
        caps |= FNTECH2_ONLINE_CAP_LOBBY_HOST_JOIN;
    }
    if ((raw_caps & FNTECH2_ONLINE_CAP_RELAY_TRANSPORT) &&
        ONLINE_HAS_FIELD(p, fntech2_online_provider_t, get_peer_identity) &&
        p->send_packet && p->poll_packet && p->close_peer && p->get_peer_identity) {
        caps |= FNTECH2_ONLINE_CAP_RELAY_TRANSPORT;
    }
    if ((raw_caps & FNTECH2_ONLINE_CAP_TEXT_CHAT) &&
        ONLINE_HAS_FIELD(p, fntech2_online_provider_t, send_chat) &&
        p->send_chat) {
        caps |= FNTECH2_ONLINE_CAP_TEXT_CHAT;
    }
    if ((raw_caps & FNTECH2_ONLINE_CAP_VOICE) &&
        ONLINE_HAS_FIELD(p, fntech2_online_provider_t, set_peer_muted) &&
        p->set_voice_transmit && p->set_peer_muted) {
        caps |= FNTECH2_ONLINE_CAP_VOICE;
    }
    if ((raw_caps & FNTECH2_ONLINE_CAP_MATCH_REPORT) &&
        ONLINE_HAS_FIELD(p, fntech2_online_provider_t, report_match_details) &&
        p->report_match_details) {
        caps |= FNTECH2_ONLINE_CAP_MATCH_REPORT;
    }
    if ((raw_caps & FNTECH2_ONLINE_CAP_ADDONS) &&
        ONLINE_HAS_FIELD(p, fntech2_online_provider_t, download_addon) &&
        p->query_addons && p->get_addon_results && p->download_addon) {
        caps |= FNTECH2_ONLINE_CAP_ADDONS;
    }

    return caps;
}

/* =========================================================================
 * Host callbacks exposed to external bridge libraries
 * ========================================================================= */
static void FNTECH2_ONLINE_CALL online_host_log(void *context, uint32_t level,
                                                const char *message)
{
    (void)context;
    (void)level;
    if (!message || !message[0]) {
        return;
    }
    /* Keep normal user console completely quiet; debug-only via Com_DPrintf. */
    online_dprintf("online: %s\n", message);
}

static void FNTECH2_ONLINE_CALL online_host_emit_event(
    void *context, const fntech2_online_event_t *event)
{
    (void)context;
    if (!event || event->size < sizeof(fntech2_online_event_t)) {
        return;
    }
    online_event_lock();
    if (g_online.event_count < FNTECH2_ONLINE_EVENT_QUEUE_CAP) {
        uint32_t tail = (g_online.event_head + g_online.event_count) % FNTECH2_ONLINE_EVENT_QUEUE_CAP;
        fntech2_online_event_t *slot = &g_online.event_queue[tail];
        memcpy(slot, event, sizeof(*slot));
        slot->size = sizeof(*slot);
        slot->text[sizeof(slot->text) - 1u] = '\0';
        slot->detail[sizeof(slot->detail) - 1u] = '\0';
        g_online.event_count++;
    }
    online_event_unlock();
}

static uint64_t FNTECH2_ONLINE_CALL online_host_ms(void *context)
{
    (void)context;
    return online_now_ms();
}

static fntech2_online_result_t FNTECH2_ONLINE_CALL online_host_request_ticket(
    void *context, const char *audience, void *ticket_buf, uint32_t ticket_capacity,
    uint32_t *out_ticket_size, uint32_t *out_ticket_handle)
{
    (void)context;
    return Online_RequestPlatformAuthTicket(audience, ticket_buf, ticket_capacity,
                                            out_ticket_size, out_ticket_handle);
}

static void FNTECH2_ONLINE_CALL online_host_cancel_ticket(
    void *context, uint32_t ticket_handle)
{
    (void)context;
    Online_CancelPlatformAuthTicket(ticket_handle);
}

static fntech2_online_result_t FNTECH2_ONLINE_CALL online_host_get_platform(
    void *context, fntech2_platform_status_t *out_status)
{
    (void)context;
    return Online_GetPlatformStatus(out_status);
}

static void online_init_host_table(void)
{
    memset(&g_online.host, 0, sizeof(g_online.host));
    g_online.host.size = sizeof(g_online.host);
    g_online.host.abi_version = FNTECH2_ONLINE_ABI_VERSION;
    g_online.host.context = &g_online;
    g_online.host.log = online_host_log;
    g_online.host.emit_event = online_host_emit_event;
    g_online.host.milliseconds = online_host_ms;
    g_online.host.request_platform_auth_ticket = online_host_request_ticket;
    g_online.host.cancel_platform_auth_ticket = online_host_cancel_ticket;
    g_online.host.get_platform_status = online_host_get_platform;
}

/* =========================================================================
 * Slot loading helpers (quiet failure when absent or invalid)
 * ========================================================================= */
static void online_refresh_capabilities(void)
{
    if (g_online.platform && g_online.platform_started) {
        fntech2_platform_status_t st;
        memset(&st, 0, sizeof(st));
        st.size = sizeof(st);
        if (g_online.platform->get_status(&st) == FNTECH2_ONLINE_RESULT_OK) {
            g_online.platform_caps = online_filter_platform_caps(g_online.platform, st.capabilities);
        }
    }
    if (g_online.service && g_online.service_started) {
        fntech2_online_status_t st;
        memset(&st, 0, sizeof(st));
        st.size = sizeof(st);
        if (g_online.service->get_status(&st) == FNTECH2_ONLINE_RESULT_OK) {
            g_online.service_caps = online_filter_service_caps(g_online.service, st.capabilities);
        }
    }
}

static void online_try_load_platform(const fntech2_online_startup_t *startup,
                                     const char *override_path)
{
    char resolved[FNTECH2_ONLINE_PATH_CAPACITY];
    if (!online_resolve_library_path(override_path, FNTECH2_DEFAULT_PLATFORM_LIB,
                                     resolved, sizeof(resolved))) {
        return;
    }

    void *handle = online_os_load_lib(resolved);
    if (!handle) {
        return;
    }

    void *raw_sym = online_os_sym_raw(handle, FNTECH2_PLATFORM_GET_PROVIDER_SYMBOL);
    if (!raw_sym) {
        online_os_free_lib(handle);
        return;
    }

    fntech2_platform_get_provider_fn get_provider = NULL;
    memcpy(&get_provider, &raw_sym, sizeof(get_provider));

    const fntech2_platform_provider_t *prov = get_provider(FNTECH2_ONLINE_ABI_VERSION);
    if (!online_platform_base_valid(prov)) {
        online_os_free_lib(handle);
        return;
    }

    fntech2_online_result_t rc = prov->startup(&g_online.host, startup);
    if (rc != FNTECH2_ONLINE_RESULT_OK && rc != FNTECH2_ONLINE_RESULT_PENDING) {
        online_os_free_lib(handle);
        return;
    }

    g_online.platform_handle = handle;
    g_online.platform = prov;
    g_online.platform_started = true;
    g_online.platform_caps = online_filter_platform_caps(prov, prov->info.capabilities);
    online_refresh_capabilities();
}

static void online_try_load_service(const fntech2_online_startup_t *startup,
                                    const char *override_path)
{
    char resolved[FNTECH2_ONLINE_PATH_CAPACITY];
    if (!online_resolve_library_path(override_path, FNTECH2_DEFAULT_ONLINE_LIB,
                                     resolved, sizeof(resolved))) {
        return;
    }

    void *handle = online_os_load_lib(resolved);
    if (!handle) {
        return;
    }

    void *raw_sym = online_os_sym_raw(handle, FNTECH2_ONLINE_GET_PROVIDER_SYMBOL);
    if (!raw_sym) {
        online_os_free_lib(handle);
        return;
    }

    fntech2_online_get_provider_fn get_provider = NULL;
    memcpy(&get_provider, &raw_sym, sizeof(get_provider));

    const fntech2_online_provider_t *prov = get_provider(FNTECH2_ONLINE_ABI_VERSION);
    if (!online_service_base_valid(prov)) {
        online_os_free_lib(handle);
        return;
    }

    fntech2_online_result_t rc = prov->startup(&g_online.host, startup);
    if (rc != FNTECH2_ONLINE_RESULT_OK && rc != FNTECH2_ONLINE_RESULT_PENDING) {
        online_os_free_lib(handle);
        return;
    }

    g_online.service_handle = handle;
    g_online.service = prov;
    g_online.service_started = true;
    g_online.service_caps = online_filter_service_caps(prov, prov->info.capabilities);
    online_refresh_capabilities();
}

/* =========================================================================
 * Public lifecycle
 * ========================================================================= */
bool Online_ProfileSupportsServices(void)
{
#ifdef FNTECH2_ONLINE_TEST_ONLY
    return g_online.profile_eligible;
#else
    return Com_GameIsQ1RE() || Com_GameIsQ2RE();
#endif
}

void Online_Init(void)
{
    if (g_online.initialized) {
        return;
    }

    online_event_lock();
    memset(&g_online, 0, sizeof(g_online));
    online_event_unlock();
    g_online.initialized = true;

#ifndef FNTECH2_ONLINE_TEST_ONLY
    online_platformLib = Cvar_Get("online_platformLib", "", CVAR_NOSET);
    online_serviceLib = Cvar_Get("online_serviceLib", "", CVAR_NOSET);

    if (!Online_ProfileSupportsServices()) {
        g_online.profile_eligible = false;
        return;
    }

    const fntech2_game_profile_t *profile = Com_ActiveGameProfile();
    if (!profile) {
        return;
    }

    g_online.profile_eligible = true;
    online_init_host_table();

    fntech2_online_startup_t startup;
    memset(&startup, 0, sizeof(startup));
    startup.size = sizeof(startup);
    startup.abi_version = FNTECH2_ONLINE_ABI_VERSION;
    startup.title_id = Com_GameIsQ1RE() ? FNTECH2_ONLINE_TITLE_Q1RE
                                        : FNTECH2_ONLINE_TITLE_Q2RE;
    startup.steam_app_id = profile->steam_app_id ? (uint32_t)strtoul(profile->steam_app_id, NULL, 10) : 0u;
    startup.roles = COM_DEDICATED
        ? FNTECH2_ONLINE_ROLE_SERVER
        : (FNTECH2_ONLINE_ROLE_CLIENT | FNTECH2_ONLINE_ROLE_SERVER);
    startup.protocol_version = (uint32_t)profile->preferred_protocol;
    online_strlcpy(startup.profile_key, profile->key, sizeof(startup.profile_key));
    online_strlcpy(startup.game_directory, FS_BaseGame(), sizeof(startup.game_directory));
    online_strlcpy(startup.engine_version, com_version_string, sizeof(startup.engine_version));
    online_strlcpy(startup.retail_install_path,
                   (sys_basedir && sys_basedir->string) ? sys_basedir->string : "",
                   sizeof(startup.retail_install_path));
    online_strlcpy(startup.write_dir,
                   (sys_homedir && sys_homedir->string) ? sys_homedir->string : "",
                   sizeof(startup.write_dir));

    g_online.active_roles = startup.roles;

    /* Load Platform slot first so Online slot can request platform auth tickets on startup. */
    online_try_load_platform(&startup, online_platformLib ? online_platformLib->string : "");
    online_try_load_service(&startup, online_serviceLib ? online_serviceLib->string : "");
#endif
}

void Online_Frame(void)
{
    Online_DiscordFrame();

    if (!g_online.initialized || !g_online.profile_eligible) {
        return;
    }

    if (g_online.platform && g_online.platform_started) {
        g_online.platform->run_callbacks();
    }
    if (g_online.service && g_online.service_started) {
        g_online.service->run_callbacks();
    }

    /* Drain bounded events queued by providers during callbacks (thread-safe). */
    uint32_t processed = 0u;
    while (processed < FNTECH2_ONLINE_EVENT_QUEUE_CAP) {
        fntech2_online_event_t ev;
        bool has_event = false;
        online_event_lock();
        if (g_online.event_count > 0u) {
            ev = g_online.event_queue[g_online.event_head];
            g_online.event_head = (g_online.event_head + 1u) % FNTECH2_ONLINE_EVENT_QUEUE_CAP;
            g_online.event_count--;
            has_event = true;
        }
        online_event_unlock();
        if (!has_event) {
            break;
        }
        processed++;

        if (ev.type == FNTECH2_ONLINE_EVENT_PLATFORM_READY ||
            ev.type == FNTECH2_ONLINE_EVENT_PLATFORM_STOPPED ||
            ev.type == FNTECH2_ONLINE_EVENT_SESSION_SIGNED_IN ||
            ev.type == FNTECH2_ONLINE_EVENT_SESSION_SIGNED_OUT) {
            online_refresh_capabilities();
        }

        for (uint32_t i = 0; i < FNTECH2_ONLINE_MAX_OBSERVERS; i++) {
            if (g_online.observers[i].fn) {
                g_online.observers[i].fn(&ev, g_online.observers[i].user_data);
            }
        }
    }
}

void Online_Shutdown(void)
{
    Online_DiscordShutdown();

    if (!g_online.initialized) {
        return;
    }

    /* Shut down Online slot first (it may cancel platform auth tickets via host). */
    if (g_online.service) {
        if (g_online.service_started) {
            g_online.service->shutdown();
        }
        g_online.service = NULL;
        g_online.service_started = false;
        g_online.service_caps = 0ull;
    }
    if (g_online.service_handle) {
        online_os_free_lib(g_online.service_handle);
        g_online.service_handle = NULL;
    }

    if (g_online.platform) {
        if (g_online.platform_started) {
            g_online.platform->shutdown();
        }
        g_online.platform = NULL;
        g_online.platform_started = false;
        g_online.platform_caps = 0ull;
    }
    if (g_online.platform_handle) {
        online_os_free_lib(g_online.platform_handle);
        g_online.platform_handle = NULL;
    }

    online_event_lock();
    memset(&g_online, 0, sizeof(g_online));
    online_event_unlock();
}

/* =========================================================================
 * Capabilities & observer registration
 * ========================================================================= */
bool Online_PlatformLoaded(void)
{
    return g_online.initialized && g_online.platform_started && g_online.platform != NULL;
}

bool Online_ServiceLoaded(void)
{
    return g_online.initialized && g_online.service_started && g_online.service != NULL;
}

uint64_t Online_PlatformCapabilities(void)
{
    return Online_PlatformLoaded() ? g_online.platform_caps : 0ull;
}

uint64_t Online_ServiceCapabilities(void)
{
    return Online_ServiceLoaded() ? g_online.service_caps : 0ull;
}

bool Online_HasPlatformCapability(uint64_t cap_mask)
{
    return cap_mask != 0ull && (Online_PlatformCapabilities() & cap_mask) == cap_mask;
}

bool Online_HasServiceCapability(uint64_t cap_mask)
{
    return cap_mask != 0ull && (Online_ServiceCapabilities() & cap_mask) == cap_mask;
}

bool Online_HasRelayTransport(void)
{
    return Online_HasServiceCapability(FNTECH2_ONLINE_CAP_RELAY_TRANSPORT);
}

bool Online_AddEventObserver(fntech2_online_event_observer_fn fn, void *user_data)
{
    if (!fn) {
        return false;
    }
    for (uint32_t i = 0; i < FNTECH2_ONLINE_MAX_OBSERVERS; i++) {
        if (g_online.observers[i].fn == fn && g_online.observers[i].user_data == user_data) {
            return true;
        }
    }
    for (uint32_t i = 0; i < FNTECH2_ONLINE_MAX_OBSERVERS; i++) {
        if (!g_online.observers[i].fn) {
            g_online.observers[i].fn = fn;
            g_online.observers[i].user_data = user_data;
            return true;
        }
    }
    return false;
}

void Online_RemoveEventObserver(fntech2_online_event_observer_fn fn, void *user_data)
{
    for (uint32_t i = 0; i < FNTECH2_ONLINE_MAX_OBSERVERS; i++) {
        if (g_online.observers[i].fn == fn && g_online.observers[i].user_data == user_data) {
            g_online.observers[i].fn = NULL;
            g_online.observers[i].user_data = NULL;
        }
    }
}

/* =========================================================================
 * Status snapshots (never synthesize state when absent)
 * ========================================================================= */
fntech2_online_result_t Online_GetPlatformProviderInfo(fntech2_online_provider_info_t *out_info)
{
    if (!out_info) {
        return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    }
    memset(out_info, 0, sizeof(*out_info));
    out_info->size = sizeof(*out_info);
    if (!Online_PlatformLoaded()) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }
    *out_info = g_online.platform->info;
    out_info->size = sizeof(*out_info);
    out_info->capabilities = g_online.platform_caps;
    out_info->name[sizeof(out_info->name) - 1u] = '\0';
    out_info->version[sizeof(out_info->version) - 1u] = '\0';
    return FNTECH2_ONLINE_RESULT_OK;
}

fntech2_online_result_t Online_GetServiceProviderInfo(fntech2_online_provider_info_t *out_info)
{
    if (!out_info) {
        return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    }
    memset(out_info, 0, sizeof(*out_info));
    out_info->size = sizeof(*out_info);
    if (!Online_ServiceLoaded()) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }
    *out_info = g_online.service->info;
    out_info->size = sizeof(*out_info);
    out_info->capabilities = g_online.service_caps;
    out_info->name[sizeof(out_info->name) - 1u] = '\0';
    out_info->version[sizeof(out_info->version) - 1u] = '\0';
    return FNTECH2_ONLINE_RESULT_OK;
}

fntech2_online_result_t Online_GetPlatformStatus(fntech2_platform_status_t *out_status)
{
    if (!out_status) {
        return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    }
    memset(out_status, 0, sizeof(*out_status));
    out_status->size = sizeof(*out_status);

    if (!Online_PlatformLoaded()) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }

    fntech2_online_result_t rc = g_online.platform->get_status(out_status);
    if (rc != FNTECH2_ONLINE_RESULT_OK) {
        memset(out_status, 0, sizeof(*out_status));
        out_status->size = sizeof(*out_status);
        return rc;
    }
    out_status->size = sizeof(*out_status);
    out_status->capabilities = online_filter_platform_caps(g_online.platform, out_status->capabilities);
    out_status->persona_name[sizeof(out_status->persona_name) - 1u] = '\0';
    out_status->social_id[sizeof(out_status->social_id) - 1u] = '\0';
    out_status->country[sizeof(out_status->country) - 1u] = '\0';
    out_status->detail[sizeof(out_status->detail) - 1u] = '\0';
    return rc;
}

fntech2_online_result_t Online_GetServiceStatus(fntech2_online_status_t *out_status)
{
    if (!out_status) {
        return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    }
    memset(out_status, 0, sizeof(*out_status));
    out_status->size = sizeof(*out_status);

    if (!Online_ServiceLoaded()) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }

    fntech2_online_result_t rc = g_online.service->get_status(out_status);
    if (rc != FNTECH2_ONLINE_RESULT_OK) {
        memset(out_status, 0, sizeof(*out_status));
        out_status->size = sizeof(*out_status);
        return rc;
    }
    out_status->size = sizeof(*out_status);
    out_status->capabilities = online_filter_service_caps(g_online.service, out_status->capabilities);
    out_status->social_id[sizeof(out_status->social_id) - 1u] = '\0';
    out_status->entity_id[sizeof(out_status->entity_id) - 1u] = '\0';
    out_status->display_name[sizeof(out_status->display_name) - 1u] = '\0';
    out_status->platform_tag[sizeof(out_status->platform_tag) - 1u] = '\0';
    out_status->active_lobby_id[sizeof(out_status->active_lobby_id) - 1u] = '\0';
    out_status->active_room_code[sizeof(out_status->active_room_code) - 1u] = '\0';
    out_status->detail[sizeof(out_status->detail) - 1u] = '\0';
    return rc;
}

/* =========================================================================
 * Platform API forwarding (quietly blocked when absent)
 * ========================================================================= */
bool Online_IsSubscribedApp(uint32_t app_id)
{
    if (app_id == 0u || !Online_HasPlatformCapability(FNTECH2_PLATFORM_CAP_IDENTITY)) {
        return false;
    }
    return g_online.platform->is_subscribed_app(app_id) != 0u;
}

fntech2_online_result_t Online_UnlockAchievement(const char *achievement_id)
{
    if (!achievement_id || !achievement_id[0]) {
        return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    }
    if (!Online_HasPlatformCapability(FNTECH2_PLATFORM_CAP_ACHIEVEMENTS)) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }
    fntech2_online_result_t rc = g_online.platform->unlock_achievement(achievement_id);
    if (rc == FNTECH2_ONLINE_RESULT_OK) {
        (void)g_online.platform->store_stats();
    }
    return rc;
}

fntech2_online_result_t Online_GetAchievement(
    const char *achievement_id, bool *out_unlocked, uint32_t *out_unlock_time)
{
    if (out_unlocked) *out_unlocked = false;
    if (out_unlock_time) *out_unlock_time = 0u;
    if (!achievement_id || !achievement_id[0] || !out_unlocked) {
        return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    }
    if (!Online_HasPlatformCapability(FNTECH2_PLATFORM_CAP_ACHIEVEMENTS)) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }
    fntech2_online_bool_t unlocked_raw = 0u;
    fntech2_online_result_t rc = g_online.platform->get_achievement(
        achievement_id, &unlocked_raw, out_unlock_time);
    if (rc == FNTECH2_ONLINE_RESULT_OK) {
        *out_unlocked = (unlocked_raw != 0u);
    }
    return rc;
}

fntech2_online_result_t Online_ClearAchievement(const char *achievement_id)
{
    if (!achievement_id || !achievement_id[0]) {
        return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    }
    if (!Online_HasPlatformCapability(FNTECH2_PLATFORM_CAP_ACHIEVEMENTS) ||
        !g_online.platform->clear_achievement) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }
    fntech2_online_result_t rc = g_online.platform->clear_achievement(achievement_id);
    if (rc == FNTECH2_ONLINE_RESULT_OK) {
        (void)g_online.platform->store_stats();
    }
    return rc;
}

fntech2_online_result_t Online_GetStatI32(const char *name, int32_t *out_value)
{
    if (!name || !name[0] || !out_value) {
        return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    }
    *out_value = 0;
    if (!Online_HasPlatformCapability(FNTECH2_PLATFORM_CAP_STATS)) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }
    return g_online.platform->get_stat_i32(name, out_value);
}

fntech2_online_result_t Online_SetStatI32(const char *name, int32_t value)
{
    if (!name || !name[0]) {
        return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    }
    if (!Online_HasPlatformCapability(FNTECH2_PLATFORM_CAP_STATS)) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }
    return g_online.platform->set_stat_i32(name, value);
}

fntech2_online_result_t Online_GetStatF32(const char *name, float *out_value)
{
    if (!name || !name[0] || !out_value) {
        return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    }
    *out_value = 0.0f;
    if (!Online_HasPlatformCapability(FNTECH2_PLATFORM_CAP_STATS)) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }
    return g_online.platform->get_stat_f32(name, out_value);
}

fntech2_online_result_t Online_SetStatF32(const char *name, float value)
{
    if (!name || !name[0]) {
        return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    }
    if (!Online_HasPlatformCapability(FNTECH2_PLATFORM_CAP_STATS)) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }
    return g_online.platform->set_stat_f32(name, value);
}

fntech2_online_result_t Online_StoreStats(void)
{
    if (!Online_HasPlatformCapability(FNTECH2_PLATFORM_CAP_STATS) &&
        !Online_HasPlatformCapability(FNTECH2_PLATFORM_CAP_ACHIEVEMENTS)) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }
    return g_online.platform->store_stats();
}

fntech2_online_result_t Online_SetRichPresence(const char *key, const char *value)
{
    if (!key || !key[0]) {
        return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    }
    if (!Online_HasPlatformCapability(FNTECH2_PLATFORM_CAP_RICH_PRESENCE)) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }
    return g_online.platform->set_rich_presence(key, value ? value : "");
}

fntech2_online_result_t Online_ClearRichPresence(void)
{
    if (!Online_HasPlatformCapability(FNTECH2_PLATFORM_CAP_RICH_PRESENCE)) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }
    return g_online.platform->clear_rich_presence();
}

fntech2_online_result_t Online_UpdateSessionPresence(
    const char *map_name, const char *gametype,
    int current_players, int max_players, const char *connect_addr)
{
    if (!Online_HasPlatformCapability(FNTECH2_PLATFORM_CAP_RICH_PRESENCE)) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }

    char status_buf[FNTECH2_ONLINE_TEXT_CAPACITY];
    if (map_name && map_name[0]) {
        if (gametype && gametype[0] && max_players > 1) {
            snprintf(status_buf, sizeof(status_buf), "%s - %s (%d/%d)",
                     gametype, map_name, current_players, max_players);
        } else {
            snprintf(status_buf, sizeof(status_buf), "%s", map_name);
        }
    } else {
        online_strlcpy(status_buf, "In Menus", sizeof(status_buf));
    }

    fntech2_online_result_t rc = g_online.platform->set_rich_presence("status", status_buf);
    if (map_name && map_name[0]) {
        (void)g_online.platform->set_rich_presence("map", map_name);
    }
    if (connect_addr && connect_addr[0]) {
        (void)g_online.platform->set_rich_presence("connect", connect_addr);
    } else {
        (void)g_online.platform->set_rich_presence("connect", "");
    }
    return rc;
}

fntech2_online_result_t Online_OpenOverlayUrl(const char *url)
{
    if (!url || !url[0]) {
        return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    }
    if (!Online_HasPlatformCapability(FNTECH2_PLATFORM_CAP_OVERLAY)) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }
    return g_online.platform->open_overlay_url(url);
}

fntech2_online_result_t Online_OpenOverlayDialog(const char *dialog, uint64_t subject_id)
{
    if (!dialog || !dialog[0]) {
        return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    }
    if (!Online_HasPlatformCapability(FNTECH2_PLATFORM_CAP_OVERLAY)) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }
    return g_online.platform->open_overlay_dialog(dialog, subject_id);
}

fntech2_online_result_t Online_GetFriends(
    fntech2_platform_friend_t *friends, uint32_t capacity, uint32_t *out_count)
{
    if (!out_count || (!friends && capacity > 0u)) {
        return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    }
    *out_count = 0u;
    if (!Online_HasPlatformCapability(FNTECH2_PLATFORM_CAP_FRIENDS)) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }
    fntech2_online_result_t rc = g_online.platform->get_friends(friends, capacity, out_count);
    if (rc == FNTECH2_ONLINE_RESULT_OK) {
        if (*out_count > capacity) {
            *out_count = 0u;
            return FNTECH2_ONLINE_RESULT_FAILED;
        }
        if (friends) {
            for (uint32_t i = 0; i < *out_count; i++) {
                friends[i].persona_name[sizeof(friends[i].persona_name) - 1u] = '\0';
                friends[i].social_id[sizeof(friends[i].social_id) - 1u] = '\0';
                friends[i].presence[sizeof(friends[i].presence) - 1u] = '\0';
                friends[i].connect_string[sizeof(friends[i].connect_string) - 1u] = '\0';
            }
        }
    }
    return rc;
}

fntech2_online_result_t Online_InviteFriend(uint64_t account_id, const char *connect_string)
{
    if (account_id == 0ull) {
        return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    }
    if (!Online_HasPlatformCapability(FNTECH2_PLATFORM_CAP_FRIENDS)) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }
    return g_online.platform->invite_friend(account_id, connect_string ? connect_string : "");
}

fntech2_online_result_t Online_GetAvatarRgba(
    uint64_t account_id, uint32_t avatar_size,
    void *rgba, uint32_t rgba_capacity,
    uint32_t *out_width, uint32_t *out_height, uint32_t *out_required_size)
{
    if (!rgba && rgba_capacity > 0u) {
        return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    }
    if (!Online_HasPlatformCapability(FNTECH2_PLATFORM_CAP_AVATARS)) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }
    return g_online.platform->get_avatar_rgba(account_id, avatar_size, rgba, rgba_capacity,
                                              out_width, out_height, out_required_size);
}

fntech2_online_result_t Online_RequestPlatformAuthTicket(
    const char *audience, void *ticket_buf, uint32_t ticket_capacity,
    uint32_t *out_ticket_size, uint32_t *out_ticket_handle)
{
    if (!ticket_buf || ticket_capacity == 0u || !out_ticket_size || !out_ticket_handle) {
        return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    }
    *out_ticket_size = 0u;
    *out_ticket_handle = 0u;
    if (!Online_HasPlatformCapability(FNTECH2_PLATFORM_CAP_AUTH_TICKET)) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }
    if (ticket_capacity > FNTECH2_ONLINE_AUTH_TICKET_CAPACITY) {
        ticket_capacity = FNTECH2_ONLINE_AUTH_TICKET_CAPACITY;
    }
    fntech2_online_result_t rc = g_online.platform->get_auth_ticket(
        audience ? audience : "", ticket_buf, ticket_capacity,
        out_ticket_size, out_ticket_handle);
    if (rc == FNTECH2_ONLINE_RESULT_OK && *out_ticket_size > ticket_capacity) {
        *out_ticket_size = 0u;
        *out_ticket_handle = 0u;
        return FNTECH2_ONLINE_RESULT_FAILED;
    }
    return rc;
}

void Online_CancelPlatformAuthTicket(uint32_t ticket_handle)
{
    if (ticket_handle == 0u) {
        return;
    }
    if (!Online_HasPlatformCapability(FNTECH2_PLATFORM_CAP_AUTH_TICKET)) {
        return;
    }
    g_online.platform->cancel_auth_ticket(ticket_handle);
}

fntech2_online_result_t Online_CloudWrite(
    const char *relative_name, const void *data, uint32_t data_size)
{
    if (!relative_name || !relative_name[0] || online_has_traversal(relative_name) ||
        (!data && data_size > 0u)) {
        return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    }
    if (!Online_HasPlatformCapability(FNTECH2_PLATFORM_CAP_CLOUD_STORAGE)) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }
    return g_online.platform->cloud_write(relative_name, data, data_size);
}

fntech2_online_result_t Online_CloudRead(
    const char *relative_name, void *buf, uint32_t capacity, uint32_t *out_size)
{
    if (out_size) *out_size = 0u;
    if (!relative_name || !relative_name[0] || online_has_traversal(relative_name) ||
        !out_size || (!buf && capacity > 0u)) {
        return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    }
    if (!Online_HasPlatformCapability(FNTECH2_PLATFORM_CAP_CLOUD_STORAGE)) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }
    fntech2_online_result_t rc = g_online.platform->cloud_read(relative_name, buf, capacity, out_size);
    if (rc == FNTECH2_ONLINE_RESULT_OK && *out_size > capacity) {
        *out_size = 0u;
        return FNTECH2_ONLINE_RESULT_FAILED;
    }
    return rc;
}

fntech2_online_result_t Online_CloudDelete(const char *relative_name)
{
    if (!relative_name || !relative_name[0] || online_has_traversal(relative_name)) {
        return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    }
    if (!Online_HasPlatformCapability(FNTECH2_PLATFORM_CAP_CLOUD_STORAGE)) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }
    return g_online.platform->cloud_delete(relative_name);
}

/* =========================================================================
 * Online / crossplay / lobby / relay API forwarding (quietly blocked when absent)
 * ========================================================================= */
fntech2_online_result_t Online_SignIn(void)
{
    if (!Online_HasServiceCapability(FNTECH2_ONLINE_CAP_SESSION_AUTH)) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }
    return g_online.service->sign_in();
}

void Online_SignOut(void)
{
    if (!Online_HasServiceCapability(FNTECH2_ONLINE_CAP_SESSION_AUTH)) {
        return;
    }
    g_online.service->sign_out();
}

fntech2_online_result_t Online_SearchLobbies(const fntech2_online_lobby_filter_t *filter)
{
    if (!Online_HasServiceCapability(FNTECH2_ONLINE_CAP_LOBBY_SEARCH)) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }
    fntech2_online_lobby_filter_t local;
    memset(&local, 0, sizeof(local));
    if (filter) {
        local = *filter;
    }
    local.size = sizeof(local);
    if (local.max_results == 0u || local.max_results > FNTECH2_ONLINE_MAX_LOBBY_RESULTS) {
        local.max_results = FNTECH2_ONLINE_MAX_LOBBY_RESULTS;
    }
    return g_online.service->search_lobbies(&local);
}

void Online_CancelLobbySearch(void)
{
    if (!Online_HasServiceCapability(FNTECH2_ONLINE_CAP_LOBBY_SEARCH)) {
        return;
    }
    g_online.service->cancel_lobby_search();
}

fntech2_online_result_t Online_GetLobbySearchResults(
    fntech2_online_lobby_info_t *out_lobbies, uint32_t capacity, uint32_t *out_count)
{
    if (!out_count || (!out_lobbies && capacity > 0u)) {
        return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    }
    *out_count = 0u;
    if (!Online_HasServiceCapability(FNTECH2_ONLINE_CAP_LOBBY_SEARCH)) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }
    if (capacity > FNTECH2_ONLINE_MAX_LOBBY_RESULTS) {
        capacity = FNTECH2_ONLINE_MAX_LOBBY_RESULTS;
    }
    fntech2_online_result_t rc =
        g_online.service->get_lobby_search_results(out_lobbies, capacity, out_count);
    if (rc == FNTECH2_ONLINE_RESULT_OK) {
        if (*out_count > capacity) {
            *out_count = 0u;
            return FNTECH2_ONLINE_RESULT_FAILED;
        }
        if (out_lobbies) {
            for (uint32_t i = 0; i < *out_count; i++) {
                out_lobbies[i].lobby_id[sizeof(out_lobbies[i].lobby_id) - 1u] = '\0';
                out_lobbies[i].room_code[sizeof(out_lobbies[i].room_code) - 1u] = '\0';
                out_lobbies[i].host_name[sizeof(out_lobbies[i].host_name) - 1u] = '\0';
                out_lobbies[i].server_name[sizeof(out_lobbies[i].server_name) - 1u] = '\0';
                out_lobbies[i].map_name[sizeof(out_lobbies[i].map_name) - 1u] = '\0';
                out_lobbies[i].gametype[sizeof(out_lobbies[i].gametype) - 1u] = '\0';
                out_lobbies[i].mod_dir[sizeof(out_lobbies[i].mod_dir) - 1u] = '\0';
                out_lobbies[i].direct_address[sizeof(out_lobbies[i].direct_address) - 1u] = '\0';
            }
        }
    }
    return rc;
}

fntech2_online_result_t Online_CreateLobby(const fntech2_online_lobby_create_t *config)
{
    if (!config) {
        return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    }
    if (!Online_HasServiceCapability(FNTECH2_ONLINE_CAP_LOBBY_HOST_JOIN)) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }
    fntech2_online_lobby_create_t local = *config;
    local.size = sizeof(local);
    return g_online.service->create_lobby(&local);
}

fntech2_online_result_t Online_JoinLobbyById(const char *lobby_id)
{
    if (!lobby_id || !lobby_id[0]) {
        return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    }
    if (!Online_HasServiceCapability(FNTECH2_ONLINE_CAP_LOBBY_HOST_JOIN)) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }
    return g_online.service->join_lobby_by_id(lobby_id);
}

fntech2_online_result_t Online_JoinLobbyByCode(const char *room_code)
{
    if (!room_code || !room_code[0]) {
        return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    }
    if (!Online_HasServiceCapability(FNTECH2_ONLINE_CAP_LOBBY_HOST_JOIN)) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }
    return g_online.service->join_lobby_by_code(room_code);
}

fntech2_online_result_t Online_LeaveLobby(void)
{
    if (!Online_HasServiceCapability(FNTECH2_ONLINE_CAP_LOBBY_HOST_JOIN)) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }
    return g_online.service->leave_lobby();
}

fntech2_online_result_t Online_UpdateLobbyProperties(
    const fntech2_online_kv_t *props, uint32_t prop_count)
{
    if (!props || prop_count == 0u || prop_count > FNTECH2_ONLINE_MAX_LOBBY_PROPS) {
        return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    }
    if (!Online_HasServiceCapability(FNTECH2_ONLINE_CAP_LOBBY_HOST_JOIN)) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }
    return g_online.service->update_lobby_properties(props, prop_count);
}

fntech2_online_result_t Online_SyncHostedLobbyMetadata(
    const char *map_name, const char *gametype, const char *mod_dir,
    int current_players, int max_players)
{
    if (!Online_HasServiceCapability(FNTECH2_ONLINE_CAP_LOBBY_HOST_JOIN)) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }
    fntech2_online_status_t st;
    if (Online_GetServiceStatus(&st) != FNTECH2_ONLINE_RESULT_OK ||
        !st.in_lobby || !st.is_lobby_host) {
        return FNTECH2_ONLINE_RESULT_NO_DATA;
    }

    fntech2_online_kv_t props[5];
    uint32_t n = 0u;
    memset(props, 0, sizeof(props));

    if (map_name && map_name[0]) {
        props[n].size = sizeof(props[n]);
        online_strlcpy(props[n].key, "map", sizeof(props[n].key));
        online_strlcpy(props[n].value, map_name, sizeof(props[n].value));
        n++;
    }
    if (gametype && gametype[0]) {
        props[n].size = sizeof(props[n]);
        online_strlcpy(props[n].key, "gametype", sizeof(props[n].key));
        online_strlcpy(props[n].value, gametype, sizeof(props[n].value));
        n++;
    }
    if (mod_dir && mod_dir[0]) {
        props[n].size = sizeof(props[n]);
        online_strlcpy(props[n].key, "mod", sizeof(props[n].key));
        online_strlcpy(props[n].value, mod_dir, sizeof(props[n].value));
        n++;
    }
    if (current_players >= 0) {
        props[n].size = sizeof(props[n]);
        online_strlcpy(props[n].key, "players", sizeof(props[n].key));
        snprintf(props[n].value, sizeof(props[n].value), "%d", current_players);
        n++;
    }
    if (max_players > 0) {
        props[n].size = sizeof(props[n]);
        online_strlcpy(props[n].key, "max_players", sizeof(props[n].key));
        snprintf(props[n].value, sizeof(props[n].value), "%d", max_players);
        n++;
    }
    if (n == 0u) {
        return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    }
    return Online_UpdateLobbyProperties(props, n);
}

fntech2_online_result_t Online_KickLobbyMember(uint64_t peer_id)
{
    if (peer_id == 0ull) {
        return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    }
    if (!Online_HasServiceCapability(FNTECH2_ONLINE_CAP_LOBBY_HOST_JOIN)) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }
    return g_online.service->kick_lobby_member(peer_id);
}

fntech2_online_result_t Online_GetActiveLobby(
    fntech2_online_lobby_info_t *out_info,
    fntech2_online_lobby_member_t *out_members, uint32_t member_capacity,
    uint32_t *out_member_count)
{
    if (!out_members && member_capacity > 0u) {
        return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    }
    if (out_member_count) {
        *out_member_count = 0u;
    }
    if (out_info) {
        memset(out_info, 0, sizeof(*out_info));
        out_info->size = sizeof(*out_info);
    }
    if (!Online_HasServiceCapability(FNTECH2_ONLINE_CAP_LOBBY_HOST_JOIN)) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }
    if (member_capacity > FNTECH2_ONLINE_MAX_LOBBY_MEMBERS) {
        member_capacity = FNTECH2_ONLINE_MAX_LOBBY_MEMBERS;
    }
    fntech2_online_result_t rc =
        g_online.service->get_active_lobby(out_info, out_members, member_capacity, out_member_count);
    if (rc != FNTECH2_ONLINE_RESULT_OK) {
        if (out_info) {
            memset(out_info, 0, sizeof(*out_info));
            out_info->size = sizeof(*out_info);
        }
        if (out_member_count) {
            *out_member_count = 0u;
        }
        return rc;
    }
    if (out_member_count && *out_member_count > member_capacity) {
        *out_member_count = 0u;
        return FNTECH2_ONLINE_RESULT_FAILED;
    }
    if (out_info) {
        out_info->size = sizeof(*out_info);
        out_info->lobby_id[sizeof(out_info->lobby_id) - 1u] = '\0';
        out_info->room_code[sizeof(out_info->room_code) - 1u] = '\0';
        out_info->host_name[sizeof(out_info->host_name) - 1u] = '\0';
        out_info->server_name[sizeof(out_info->server_name) - 1u] = '\0';
        out_info->map_name[sizeof(out_info->map_name) - 1u] = '\0';
        out_info->gametype[sizeof(out_info->gametype) - 1u] = '\0';
        out_info->mod_dir[sizeof(out_info->mod_dir) - 1u] = '\0';
        out_info->direct_address[sizeof(out_info->direct_address) - 1u] = '\0';
    }
    if (out_members && out_member_count) {
        for (uint32_t i = 0; i < *out_member_count; i++) {
            out_members[i].social_id[sizeof(out_members[i].social_id) - 1u] = '\0';
            out_members[i].display_name[sizeof(out_members[i].display_name) - 1u] = '\0';
            out_members[i].platform_tag[sizeof(out_members[i].platform_tag) - 1u] = '\0';
        }
    }
    return rc;
}

fntech2_online_result_t Online_SendLobbyChat(const char *message, bool is_team)
{
    if (!message || !message[0]) {
        return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    }
    if (!Online_HasServiceCapability(FNTECH2_ONLINE_CAP_TEXT_CHAT)) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }
    return g_online.service->send_chat(message, is_team ? 1u : 0u);
}

fntech2_online_result_t Online_SetVoiceTransmit(bool transmitting)
{
    if (!Online_HasServiceCapability(FNTECH2_ONLINE_CAP_VOICE)) {
        g_online.voice_transmitting = false;
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }
    fntech2_online_result_t rc = g_online.service->set_voice_transmit(transmitting ? 1u : 0u);
    if (rc == FNTECH2_ONLINE_RESULT_OK) {
        g_online.voice_transmitting = transmitting;
    }
    return rc;
}

bool Online_IsVoiceTransmitting(void)
{
    return Online_HasServiceCapability(FNTECH2_ONLINE_CAP_VOICE) && g_online.voice_transmitting;
}

fntech2_online_result_t Online_SetPeerMuted(uint64_t peer_id, bool muted)
{
    if (peer_id == 0ull) {
        return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    }
    if (!Online_HasServiceCapability(FNTECH2_ONLINE_CAP_VOICE)) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }
    return g_online.service->set_peer_muted(peer_id, muted ? 1u : 0u);
}

fntech2_online_result_t Online_ReportMatchDetails(
    bool is_end, const void *payload, uint32_t payload_size)
{
    if (!Online_HasServiceCapability(FNTECH2_ONLINE_CAP_MATCH_REPORT)) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }
    return g_online.service->report_match_details(is_end ? 1u : 0u, payload, payload_size);
}

fntech2_online_result_t Online_QueryAddons(void)
{
    if (!Online_HasServiceCapability(FNTECH2_ONLINE_CAP_ADDONS)) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }
    return g_online.service->query_addons();
}

fntech2_online_result_t Online_GetAddonResults(
    fntech2_online_addon_t *out_addons, uint32_t capacity, uint32_t *out_count)
{
    if (!out_count || (!out_addons && capacity > 0u)) {
        return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    }
    *out_count = 0u;
    if (!Online_HasServiceCapability(FNTECH2_ONLINE_CAP_ADDONS)) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }
    fntech2_online_result_t rc =
        g_online.service->get_addon_results(out_addons, capacity, out_count);
    if (rc == FNTECH2_ONLINE_RESULT_OK) {
        if (*out_count > capacity) {
            *out_count = 0u;
            return FNTECH2_ONLINE_RESULT_FAILED;
        }
        if (out_addons) {
            for (uint32_t i = 0; i < *out_count; i++) {
                out_addons[i].size = sizeof(out_addons[i]);
                out_addons[i].slug[sizeof(out_addons[i].slug) - 1u] = '\0';
                out_addons[i].title[sizeof(out_addons[i].title) - 1u] = '\0';
                out_addons[i].version[sizeof(out_addons[i].version) - 1u] = '\0';
                out_addons[i].install_dir[sizeof(out_addons[i].install_dir) - 1u] = '\0';
            }
        }
    }
    return rc;
}

fntech2_online_result_t Online_DownloadAddon(uint64_t addon_id)
{
    if (addon_id == 0ull) {
        return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    }
    if (!Online_HasServiceCapability(FNTECH2_ONLINE_CAP_ADDONS)) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }
    return g_online.service->download_addon(addon_id);
}

/* =========================================================================
 * Virtual relay packet transport
 * ========================================================================= */
fntech2_online_result_t Online_SendRelayPacket(
    uint64_t peer_id, uint32_t channel, bool reliable,
    const void *data, uint32_t data_size)
{
    if (peer_id == 0ull || !data || data_size == 0u ||
        data_size > FNTECH2_ONLINE_MAX_RELAY_PACKET) {
        return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    }
    if (!Online_HasRelayTransport()) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }
    return g_online.service->send_packet(peer_id, channel, reliable ? 1u : 0u,
                                         data, data_size);
}

fntech2_online_result_t Online_PollRelayPacket(
    uint64_t *out_peer_id, uint32_t *out_channel,
    void *buf, uint32_t capacity, uint32_t *out_size)
{
    if (!out_peer_id || !out_channel || !buf || capacity == 0u || !out_size) {
        return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    }
    *out_peer_id = 0ull;
    *out_channel = 0u;
    *out_size = 0u;
    if (!Online_HasRelayTransport()) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }
    fntech2_online_result_t rc = g_online.service->poll_packet(
        out_peer_id, out_channel, buf, capacity, out_size);
    if (rc == FNTECH2_ONLINE_RESULT_OK && *out_size > capacity) {
        *out_size = 0u;
        return FNTECH2_ONLINE_RESULT_FAILED;
    }
    return rc;
}

fntech2_online_result_t Online_CloseRelayPeer(uint64_t peer_id)
{
    if (peer_id == 0ull) {
        return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    }
    if (!Online_HasRelayTransport()) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }
    return g_online.service->close_peer(peer_id);
}

fntech2_online_result_t Online_GetRelayPeerIdentity(
    uint64_t peer_id, fntech2_online_lobby_member_t *out_member)
{
    if (!out_member) {
        return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    }
    memset(out_member, 0, sizeof(*out_member));
    out_member->size = sizeof(*out_member);
    out_member->lobby_usernum = -1;

    if (peer_id == 0ull) {
        return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    }
    if (!Online_HasRelayTransport()) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }

    fntech2_online_result_t rc = g_online.service->get_peer_identity(peer_id, out_member);
    out_member->size = sizeof(*out_member);
    out_member->social_id[sizeof(out_member->social_id) - 1u] = '\0';
    out_member->display_name[sizeof(out_member->display_name) - 1u] = '\0';
    out_member->platform_tag[sizeof(out_member->platform_tag) - 1u] = '\0';
    return rc;
}

/* =========================================================================
 * Unit-test helpers (compiled only in test harnesses)
 * ========================================================================= */
#ifdef FNTECH2_ONLINE_TEST_ONLY
bool Online_TestInitWithPaths(
    const char *profile_key,
    uint32_t title_id,
    uint32_t steam_app_id,
    uint32_t roles,
    const char *retail_path,
    const char *write_dir,
    const char *platform_lib_path,
    const char *online_lib_path)
{
    Online_Shutdown();

    online_event_lock();
    memset(&g_online, 0, sizeof(g_online));
    online_event_unlock();
    g_online.initialized = true;

    const bool eligible = profile_key &&
        (strcmp(profile_key, "q1re") == 0 || strcmp(profile_key, "q2re") == 0);
    g_online.profile_eligible = eligible;
    if (!eligible) {
        return true;
    }

    online_init_host_table();

    fntech2_online_startup_t startup;
    memset(&startup, 0, sizeof(startup));
    startup.size = sizeof(startup);
    startup.abi_version = FNTECH2_ONLINE_ABI_VERSION;
    startup.title_id = title_id;
    startup.steam_app_id = steam_app_id;
    startup.roles = roles;
    startup.protocol_version = (title_id == FNTECH2_ONLINE_TITLE_Q1RE) ? 15u : 2023u;
    online_strlcpy(startup.profile_key, profile_key, sizeof(startup.profile_key));
    online_strlcpy(startup.game_directory,
                   (title_id == FNTECH2_ONLINE_TITLE_Q1RE) ? "id1" : "baseq2",
                   sizeof(startup.game_directory));
    online_strlcpy(startup.engine_version, "fnTech2-test", sizeof(startup.engine_version));
    online_strlcpy(startup.retail_install_path, retail_path ? retail_path : "",
                   sizeof(startup.retail_install_path));
    online_strlcpy(startup.write_dir, write_dir ? write_dir : "",
                   sizeof(startup.write_dir));

    g_online.active_roles = roles;

    if (platform_lib_path && platform_lib_path[0]) {
        online_try_load_platform(&startup, platform_lib_path);
    }
    if (online_lib_path && online_lib_path[0]) {
        online_try_load_service(&startup, online_lib_path);
    }
    return true;
}

bool Online_TestValidateLibraryPath(const char *path, bool allow_absolute)
{
    return online_validate_lib_path(path, allow_absolute);
}
#endif
