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

//
// common.c -- misc functions used in client and server
//

#include "shared/shared.h"

#include "common/arena.h"
#include "common/async.h"
#include "common/bsp.h"
#include "common/jobs.h"
#include "common/kmq2_script.h"
#if USE_REF
#include "renderer/load_profiler.h"
#endif
#if USE_CLIENT
#include "client/comp_mp.h"
#endif
#include "common/cmd.h"
#include "common/cmodel.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/error.h"
#include "common/field.h"
#include "common/fifo.h"
#include "common/files.h"
#include "common/storage.h"
#include "common/game_profile.h"
#include "common/gamedll.h"
#include "common/h2_quake2_shim.h"
#include "common/online.h"
#include "q1/q1_net.h"
#include "q1/q1_online.h"
#include "ufoai/ufoai_bridge.h"
#include "common/math.h"
#include "common/mdfour.h"
#include "common/mem_budget.h"
#include "common/msg.h"
#include "common/net/chan.h"
#include "common/net/net.h"
#include "common/pmove.h"
#include "common/prompt.h"
#include "common/console_privacy.h"
#include "common/protocol.h"
#include "common/tests.h"
#include "common/utils.h"
#include "common/zone.h"

#include "client/client.h"
#if USE_CLIENT
#include "client/video.h"
#endif
#include "server/server.h"
#include "system/system.h"
#include "system/hunk.h"

#if USE_DEBUG
#include "features.h"
#endif

#include <setjmp.h>

#include "common/jsmn.h"

static jmp_buf  com_abortframe;    // an ERR_DROP occurred, exit the entire frame

static void     (*com_abort_func)(void *);
static void     *com_abort_arg;

static bool     com_errorEntered;
static char     com_errorMsg[MAXERRORMSG]; // from Com_Printf/Com_Error

static int      com_printEntered;

static qhandle_t    com_logFile;
static bool         com_logNewline;
#if USE_SYSCON
static bool         com_conNewline;
#endif

static char     **com_argv;
static int      com_argc;

#if USE_TESTS
cvar_t  *z_perturb;
#endif

#if USE_DEBUG
cvar_t  *developer;
#endif
cvar_t  *timescale;
cvar_t  *fixedtime;
cvar_t  *dedicated;
cvar_t  *com_version;

cvar_t  *logfile_enable;    // 1 = create new, 2 = append to existing
cvar_t  *logfile_flush;     // 1 = flush after each print
cvar_t  *logfile_name;
cvar_t  *logfile_prefix;
#if USE_SYSCON
cvar_t  *console_prefix;
#endif

#if USE_CLIENT
cvar_t  *cl_running;
cvar_t  *cl_paused;
#endif
cvar_t  *sv_running;
cvar_t  *sv_paused;
cvar_t  *com_timedemo;
cvar_t  *com_date_format;
cvar_t  *com_time_format;
#if USE_DEBUG
cvar_t  *com_debug_break;
#endif
cvar_t  *com_fatal_error;

cvar_t  *com_gameProfile;
cvar_t  *com_rerelease;
cvar_t  *com_headless;

static bool com_runtime_headless;

static int Com_EnvHeadlessMode(void)
{
    const char *env = getenv("FNTECH2_HEADLESS");
    if (env && env[0]) {
        int val = atoi(env);
        if (val == 2)
            return 2;
        if (val != 0 ||
            !Q_stricmp(env, "true") ||
            !Q_stricmp(env, "yes") ||
            !Q_stricmp(env, "on"))
            return 1;
        return 0;
    }

    const char *sdl_drv = getenv("SDL_VIDEO_DRIVER");
    if (!sdl_drv || !sdl_drv[0])
        sdl_drv = getenv("SDL_VIDEODRIVER");
    if (sdl_drv && (!Q_stricmp(sdl_drv, "dummy") || !Q_stricmp(sdl_drv, "offscreen")))
        return 1;

    if (Sys_IsHeadlessSession())
        return 1;

    return 0;
}

void Com_SetRuntimeHeadless(bool headless)
{
    com_runtime_headless = headless;
}

int Com_HeadlessMode(void)
{
    if (COM_DEDICATED)
        return 1;
    if (com_headless) {
        if (com_headless->integer == 2)
            return 2;
        if (com_headless->integer != 0)
            return 1;
    }
    if (com_runtime_headless)
        return 1;
#if USE_CLIENT
    static bool checking_vid_headless;
    if (!checking_vid_headless && vid && vid->is_headless) {
        checking_vid_headless = true;
        bool driver_headless = vid->is_headless();
        checking_vid_headless = false;
        if (driver_headless)
            return 1;
    }
#endif
    return 0;
}

bool Com_IsHeadless(void)
{
    return Com_HeadlessMode() != 0;
}

bool Com_IsWindowless(void)
{
    return Com_HeadlessMode() != 0;
}

cvar_t  *allow_download;
cvar_t  *allow_download_players;
cvar_t  *allow_download_models;
cvar_t  *allow_download_sounds;
cvar_t  *allow_download_maps;
cvar_t  *allow_download_textures;
cvar_t  *allow_download_pics;
cvar_t  *allow_download_others;

cvar_t  *rcon_password;

cvar_t  *sys_forcegamelib;
cvar_t  *sys_gamelibpath;

#if USE_SAVEGAMES
cvar_t  *sys_allow_unsafe_savegames;
#endif

#if USE_SYSCON
cvar_t  *sys_history;
#endif

const char  com_version_string[] =
    APPLICATION " " VERSION " " __DATE__ " " BUILDSTRING " " CPUSTRING;

unsigned    com_framenum;
unsigned    com_eventTime;
unsigned    com_localTime;
unsigned    com_localTime2;
unsigned    com_localTime3;
bool        com_initialized;
time_t      com_startTime;

#if USE_CLIENT
cvar_t  *host_speeds;

// host_speeds times
unsigned    time_before_game;
unsigned    time_after_game;
unsigned    time_before_ref;
unsigned    time_after_ref;
#endif

/*
============================================================================

CLIENT / SERVER interactions

============================================================================
*/

static int          rd_target;
static char         *rd_buffer;
static size_t       rd_buffersize;
static size_t       rd_length;
static rdflush_t    rd_flush;

void Com_BeginRedirect(int target, char *buffer, size_t buffersize, rdflush_t flush)
{
    if (rd_target || !target || !buffer || !buffersize || !flush) {
        return;
    }
    rd_target = target;
    rd_buffer = buffer;
    rd_buffersize = buffersize;
    rd_flush = flush;
    rd_length = 0;
}

static void Com_AbortRedirect(void)
{
    rd_target = 0;
    rd_buffer = NULL;
    rd_buffersize = 0;
    rd_flush = NULL;
    rd_length = 0;
}

void Com_EndRedirect(void)
{
    if (!rd_target) {
        return;
    }
    rd_flush(rd_target, rd_buffer, rd_length);
    rd_target = 0;
    rd_buffer = NULL;
    rd_buffersize = 0;
    rd_flush = NULL;
    rd_length = 0;
}

static void Com_Redirect(const char *msg, size_t total)
{
    size_t length;

    while (total) {
        length = total;
        if (length > rd_buffersize) {
            length = rd_buffersize;
        }
        if (rd_length > rd_buffersize - length) {
            rd_flush(rd_target, rd_buffer, rd_length);
            rd_length = 0;
        }
        memcpy(rd_buffer + rd_length, msg, length);
        rd_length += length;
        msg += length;
        total -= length;
    }
}

static void logfile_close(void)
{
    if (!com_logFile) {
        return;
    }

    Com_Printf("Closing console log.\n");

    FS_CloseFile(com_logFile);
    com_logFile = 0;
}

static void logfile_open(void)
{
    char buffer[MAX_OSPATH];
    unsigned mode;
    qhandle_t f;

    mode = logfile_enable->integer > 1 ? FS_MODE_APPEND : FS_MODE_WRITE;
    if (logfile_flush->integer > 0) {
        if (logfile_flush->integer > 1) {
            mode |= FS_BUF_NONE;
        } else {
            mode |= FS_BUF_LINE;
        }
    }

    f = FS_EasyOpenFile(buffer, sizeof(buffer), mode | FS_FLAG_TEXT,
                        "logs/", logfile_name->string, ".log");
    if (!f) {
        Cvar_Set("logfile", "0");
        return;
    }

    com_logFile = f;
    com_logNewline = false;
    Com_Printf("Logging console to %s\n", buffer);
}

static void logfile_enable_changed(cvar_t *self)
{
    logfile_close();
    if (self->integer) {
        logfile_open();
    }
}

static void logfile_param_changed(cvar_t *self)
{
    if (logfile_enable->integer) {
        logfile_close();
        logfile_open();
    }
}

static size_t prefix_lines(char *buf, size_t size, const char *text, const char *prefix, bool *state)
{
    char *p, *maxp;
    size_t len = strlen(prefix);
    int c;

    p = buf;
    maxp = buf + size;
    while (*text) {
        if (!*state) {
            if (len > 0 && len < maxp - p) {
                memcpy(p, prefix, len);
                p += len;
            }
            *state = true;
        }

        if (p == maxp) {
            break;
        }

        c = *text++;
        if (c == '\n') {
            *state = false;
        } else {
            c = Q_charascii(c);
        }

        *p++ = c;
    }

    return p - buf;
}

static void format_prefix(print_type_t type, char *prefix, size_t size)
{
    char *p;
#ifndef _WIN32
    if (!strncmp(prefix, "<?>", 3)) {
        prefix[1] = "657435"[type];
    }
#endif
    if ((p = strchr(prefix, '@'))) {
        *p = "ATDWEN"[type];
    }
    if (strchr(prefix, '%')) {
        char tmp[MAX_QPATH];
        Com_FormatLocalTime(tmp, sizeof(tmp), prefix);
        Q_strlcpy(prefix, tmp, size);
    }
}

static void logfile_write(print_type_t type, const char *text)
{
    char buf[MAXPRINTMSG];
    char prefix[MAX_QPATH];

    Q_strlcpy(prefix, logfile_prefix->string, sizeof(prefix));
    format_prefix(type, prefix, sizeof(prefix));

    size_t len = prefix_lines(buf, sizeof(buf), text, prefix, &com_logNewline);
    int ret = FS_Write(buf, len, com_logFile);
    if (ret == len) {
        return;
    }

    // zero handle BEFORE doing anything else to avoid recursion
    qhandle_t tmp = com_logFile;
    com_logFile = 0;
    FS_CloseFile(tmp);
    Com_EPrintf("Couldn't write console log: %s\n", Q_ErrorString(ret));
    Cvar_Set("logfile", "0");
}

#if USE_SYSCON
static void console_write(print_type_t type, const char *text)
{
    char buf[MAXPRINTMSG];
    char prefix[MAX_QPATH];

    Q_strlcpy(prefix, console_prefix->string, sizeof(prefix));
    format_prefix(type, prefix, sizeof(prefix));

    size_t len = prefix_lines(buf, sizeof(buf), text, prefix, &com_conNewline);
    Sys_ConsoleOutput(buf, len);
}

void Sys_Printf(const char *fmt, ...)
{
    va_list     argptr;
    char        msg[MAXPRINTMSG];
    size_t      len;

    va_start(argptr, fmt);
    len = Q_vscnprintf(msg, sizeof(msg), fmt, argptr);
    va_end(argptr);

    Console_RedactValues(msg);
    Sys_ConsoleOutput(msg, len);
}
#endif

#ifndef _WIN32
/*
=============
Com_FlushLogs

When called from SIGHUP handler on UNIX-like systems,
will close and reopen logfile handle for rotation.
=============
*/
void Com_FlushLogs(void)
{
    if (logfile_enable) {
        logfile_enable_changed(logfile_enable);
    }
}
#endif

void Com_SetColor(color_index_t color)
{
    if (rd_target) {
        return;
    }
    Con_SetColor(color);
    Sys_SetConsoleColor(color);
}

void Com_SetLastError(const char *msg)
{
    if (msg) {
        Q_strlcpy(com_errorMsg, msg, sizeof(com_errorMsg));
    } else {
        com_errorMsg[0] = 0;
    }
}

const char *Com_GetLastError(void)
{
    return com_errorMsg[0] ? com_errorMsg : "No error";
}

/*
=============
Com_Printf

Both client and server can use this, and it will output
to the appropriate place.
=============
*/
void Com_LPrintf(print_type_t type, const char *fmt, ...)
{
    va_list     argptr;
    char        msg[MAXPRINTMSG];
    size_t      len;

    // may be entered recursively only once
    if (com_printEntered >= 2) {
        return;
    }

    com_printEntered++;

    va_start(argptr, fmt);
    len = Q_vscnprintf(msg, sizeof(msg), fmt, argptr);
    va_end(argptr);
    Console_RedactValues(msg);

    if (type == PRINT_ERROR && !com_errorEntered && len) {
        size_t errlen = min(len, sizeof(com_errorMsg) - 1);

        // save error msg
        memcpy(com_errorMsg, msg, errlen);
        com_errorMsg[errlen] = 0;

        // strip trailing '\n'
        if (com_errorMsg[errlen - 1] == '\n') {
            com_errorMsg[errlen - 1] = 0;
        }
    }

    if (rd_target) {
        Com_Redirect(msg, len);
    } else {
        switch (type) {
        case PRINT_ALL:
            break;
        case PRINT_TALK:
            Com_SetColor(COLOR_INDEX_ALT);
            break;
        case PRINT_DEVELOPER:
            Com_SetColor(COLOR_INDEX_GREEN);
            break;
        case PRINT_WARNING:
            Com_SetColor(COLOR_INDEX_YELLOW);
            break;
        case PRINT_ERROR:
            Com_SetColor(COLOR_INDEX_RED);
            break;
        case PRINT_NOTICE:
            Com_SetColor(COLOR_INDEX_CYAN);
            break;
        default:
            Q_assert(!"bad type");
        }

        // graphical console
        Con_Print(msg);

#if USE_SYSCON
        // debugging console
        console_write(type, msg);
#endif

        // remote console
        //SV_ConsoleOutput(msg);

        // logfile
        if (com_logFile) {
            logfile_write(type, msg);
        }

        if (type) {
            Com_SetColor(COLOR_INDEX_NONE);
        }
    }

    com_printEntered--;
}


/*
=============
Com_Error

Both client and server can use this, and it will
do the appropriate things.
=============
*/
void Com_Error(error_type_t code, const char *fmt, ...)
{
    char            msg[MAXERRORMSG];
    va_list         argptr;
    size_t          len;

    // may not be entered recursively
    if (com_errorEntered) {
#if USE_DEBUG
        if (com_debug_break && com_debug_break->integer) {
            Sys_DebugBreak();
        }
#endif
        Sys_Error("recursive error after: %s", com_errorMsg);
    }

    com_errorEntered = true;

    va_start(argptr, fmt);
    len = Q_vscnprintf(msg, sizeof(msg), fmt, argptr);
    va_end(argptr);
    Console_RedactValues(msg);

    // save error msg
    // can't print into it directly since it may
    // overlap with one of the arguments!
    memcpy(com_errorMsg, msg, len + 1);

    // restore process CWD before shutdown/longjmp if a native module error occurred
    GameDll_RestoreBasedirCwdAll();

    // fix up dirty message buffers
    MSG_Init();

    // abort any console redirects
    Com_AbortRedirect();

    // call custom cleanup function if set
    if (com_abort_func) {
        com_abort_func(com_abort_arg);
        com_abort_func = NULL;
    }

    // reset Com_Printf recursion level
    com_printEntered = 0;

    if (code == ERR_DISCONNECT || code == ERR_RECONNECT) {
        Com_WPrintf("%s\n", com_errorMsg);
        SV_Shutdown(va("Server was killed: %s\n", com_errorMsg), code);
        CL_Disconnect(code);
        goto abort;
    }

#if USE_DEBUG
    if (com_debug_break && com_debug_break->integer) {
        Sys_DebugBreak();
    }
#endif

    // make otherwise non-fatal errors fatal
    if (com_fatal_error && com_fatal_error->integer) {
        code = ERR_FATAL;
    }

    if (code == ERR_DROP) {
        Com_EPrintf("********************\n"
                    "ERROR: %s\n"
                    "********************\n", com_errorMsg);
        SV_Shutdown(va("Server crashed: %s\n", com_errorMsg), ERR_DROP);
        CL_Disconnect(ERR_DROP);
        goto abort;
    }

    if (com_logFile) {
        FS_FPrintf(com_logFile, "FATAL: %s\n", com_errorMsg);
    }

    if (Com_GameIsUfoAI())
        UFOAI_Shutdown();
    SV_Shutdown(va("Server fatal crashed: %s\n", com_errorMsg), ERR_FATAL);
    CL_Shutdown();
    if (Com_GameIsQ1RE())
        Q1_Online_Shutdown();
    Online_Shutdown();
    NET_Shutdown();
    Sys_SaveHistory();
    logfile_close();
    FS_Shutdown();

    Sys_Error("%s", com_errorMsg);
    // doesn't get there

abort:
    if (com_logFile) {
        FS_Flush(com_logFile);
    }
    com_errorEntered = false;
    longjmp(com_abortframe, -1);
}

void Com_AbortFunc(void (*func)(void *), void *arg)
{
    com_abort_func = func;
    com_abort_arg = arg;
}

#define MAX_DEFERRED_LIBS   8
static void *com_deferred_libs[MAX_DEFERRED_LIBS];
static int  com_num_deferred_libs;

void Com_FreeLibraryDeferred(void *handle)
{
    if (!handle) {
        return;
    }

    if (com_errorEntered) {
        if (com_num_deferred_libs < MAX_DEFERRED_LIBS) {
            com_deferred_libs[com_num_deferred_libs++] = handle;
            return;
        }
        Com_WPrintf("%s: deferred library queue full, unloading immediately\n", __func__);
    }

    Sys_FreeLibrary(handle);
}

void Com_FlushDeferredLibraries(void)
{
    for (int i = 0; i < com_num_deferred_libs; i++) {
        Sys_FreeLibrary(com_deferred_libs[i]);
        com_deferred_libs[i] = NULL;
    }
    com_num_deferred_libs = 0;
}

/*
=============
Com_Quit

Both client and server can use this, and it will
do the appropriate things. This function never returns.
=============
*/
void Com_Quit(const char *reason, error_type_t type)
{
    char buffer[MAX_STRING_CHARS];
    const char *what = type == ERR_RECONNECT ? "restarted" : "quit";

    if (reason && *reason) {
        Q_snprintf(buffer, sizeof(buffer),
                   "Server %s: %s\n", what, reason);
    } else {
        Q_snprintf(buffer, sizeof(buffer),
                   "Server %s\n", what);
    }

    if (Com_GameIsUfoAI())
        UFOAI_Shutdown();
    SV_Shutdown(buffer, type);
    SV_Bot_Shutdown();
    CL_Shutdown();
    if (Com_GameIsQ1RE())
        Q1_Online_Shutdown();
    Online_Shutdown();
    Com_FlushDeferredLibraries();
    GameDll_ReleaseClassicPreferredBases();
    Arena_Shutdown();
    Kmq2Script_ShutdownWorldScripts();
    NET_Shutdown();
    Sys_SaveHistory();
    logfile_close();
    Jobs_Shutdown();
    FS_Shutdown();
    Com_ShutdownAsyncWork();

    Sys_Quit();
    // doesn't get there
}

static void Com_Quit_f(void)
{
    Com_Quit(Cmd_Args(), ERR_DISCONNECT);
}

static void Com_UfoCmd_f(void)
{
    if (!Com_GameIsUfoAI() || !UFOAI_IsInitialized()) {
        Com_Printf("ufo_cmd: UFO: Alien Invasion runtime is not active.\n");
        return;
    }
    const char *args = Cmd_Args();
    if (args && *args) {
        UFOAI_ExecuteCommand(args);
    }
}

#if USE_SERVER
static void Com_Recycle_f(void)
{
    Com_Quit(Cmd_Args(), ERR_RECONNECT);
}
#endif

/*
==============================================================================

                        INIT / SHUTDOWN

==============================================================================
*/

size_t Com_Time_m(char *buffer, size_t size)
{
    return Com_FormatLocalTime(buffer, size, com_time_format->string);
}

static size_t Com_Date_m(char *buffer, size_t size)
{
    return Com_FormatLocalTime(buffer, size, com_date_format->string);
}

size_t Com_Uptime_m(char *buffer, size_t size)
{
    return Com_TimeDiff(buffer, size, &com_startTime, time(NULL));
}

size_t Com_UptimeLong_m(char *buffer, size_t size)
{
    return Com_TimeDiffLong(buffer, size, &com_startTime, time(NULL));
}

static size_t Com_Random_m(char *buffer, size_t size)
{
    return Q_snprintf(buffer, size, "%d", Q_rand_uniform(10));
}

static size_t Com_MapList_m(char *buffer, size_t size)
{
    int i, numFiles;
    void **list;
    size_t len, total = 0;

    list = FS_ListFiles("maps", ".bsp", FS_SEARCH_STRIPEXT, &numFiles);
    for (i = 0; i < numFiles && total < SIZE_MAX; i++) {
        len = strlen(list[i]);
        if (i)
            total++;
        total += len = min(len, SIZE_MAX - total);
        if (total < size) {
            if (i)
                *buffer++ = ' ';
            memcpy(buffer, list[i], len);
            buffer += len;
        }
    }
    if (size)
        *buffer = 0;

    FS_FreeList(list);
    return total;
}

static void Com_LastError_f(void)
{
    Com_Printf("%s\n", com_errorMsg);
}

void Com_Address_g(genctx_t *ctx)
{
    int i;
    cvar_t *var;

    for (i = 0; i < 1024; i++) {
        var = Cvar_FindVar(va("adr%d", i));
        if (!var) {
            break;
        }
        if (var->string[0]) {
            Prompt_AddMatch(ctx, var->string);
        }
    }
}

void Com_Generic_c(genctx_t *ctx, int argnum)
{
    xcompleter_t c;
    const char *s;

    // complete command, alias or cvar name
    if (!argnum) {
        Cmd_Command_g(ctx);
        Cvar_Variable_g(ctx);
        Cmd_Alias_g(ctx);
        return;
    }

    // Both prompt frontends remove duplicates after sorting. Scanning the
    // growing list here would make large command and variable lists quadratic.
    s = ctx->argv[ctx->argnum - argnum];

    // complete command argument or cvar value
    if ((c = Cmd_FindCompleter(s)) != NULL) {
        c(ctx, argnum);
    } else if (argnum == 1) {
        Cvar_CompleteValue(ctx, s);
    }
}

#if USE_CLIENT
void Com_Color_g(genctx_t *ctx)
{
    int color;

    for (color = 0; color < COLOR_INDEX_ALT; color++)
        Prompt_AddMatch(ctx, colorNames[color]);
}
#endif

/*
===============
Com_AddEarlyCommands

Adds command line parameters as script statements.
Commands lead with a +, and continue until another +

Set commands are added early, so they are guaranteed to be set before
the client and server initialize for the first time.

Other commands are added late, after all initialization is complete.
===============
*/
static void Com_AddEarlyCommands(bool clear)
{
    int     i;
    char    *s;

    for (i = 1; i < com_argc; i++) {
        s = com_argv[i];
        if (!s) {
            continue;
        }
        if (!strcmp(s, "-hipnotic")) {
            Cvar_SetEx("game", "hipnotic", FROM_CMDLINE);
            Cvar_SetEx("q1_hipnotic", "1", FROM_CMDLINE);
            if (clear) {
                com_argv[i] = NULL;
            }
            continue;
        }
        if (!strcmp(s, "-rogue")) {
            Cvar_SetEx("game", "rogue", FROM_CMDLINE);
            Cvar_SetEx("q1_rogue", "1", FROM_CMDLINE);
            if (clear) {
                com_argv[i] = NULL;
            }
            continue;
        }
        if (!strcmp(s, "-zaero")) {
            Cvar_SetEx("game", "zaero", FROM_CMDLINE);
            if (clear) {
                com_argv[i] = NULL;
            }
            continue;
        }
        if (!strcmp(s, "-juggernaut") || !strcmp(s, "-jugfull") ||
            !strcmp(s, "-jugg") || !strcmp(s, "-jug")) {
            const char *mod_dir = "juggernaut";
            if (!strcmp(s, "-jugfull")) {
                mod_dir = "jugfull";
            } else if (!strcmp(s, "-jugg")) {
                mod_dir = "jugg";
            } else if (!strcmp(s, "-jug")) {
                mod_dir = "jug";
            } else {
                // Probe common Juggernaut installation folders under basedir so
                // `-juggernaut` works seamlessly with official `jugfull` or `juggernaut`.
                const char *base_root = Cvar_VariableString("basedir");
                for (int j = 1; j < com_argc; j++) {
                    if (!com_argv[j])
                        continue;
                    if (!strcmp(com_argv[j], "-basedir") && j + 1 < com_argc && com_argv[j + 1]) {
                        base_root = com_argv[j + 1];
                        j += 1;
                    } else if (!strcmp(com_argv[j], "+set") && j + 2 < com_argc &&
                               com_argv[j + 1] && com_argv[j + 2] &&
                               !Q_stricmp(com_argv[j + 1], "basedir")) {
                        base_root = com_argv[j + 2];
                        j += 2;
                    }
                }
                if (!base_root || !base_root[0])
                    base_root = ".";
                static const char *const jug_dirs[] = {
                    "juggernaut", "jugfull", "jugg", "jug", "canopy"
                };
                for (size_t d = 0; d < q_countof(jug_dirs); d++) {
                    char probe[MAX_OSPATH];
                    Q_STATBUF st;
                    if (Q_concat(probe, sizeof(probe), base_root, PATH_SEP_STRING, jug_dirs[d]) < sizeof(probe) &&
                        os_stat(probe, &st) == 0 && Q_ISDIR(st.st_mode)) {
                        mod_dir = jug_dirs[d];
                        break;
                    }
                }
            }
            Cvar_SetEx("game", mod_dir, FROM_CMDLINE);
            if (clear) {
                com_argv[i] = NULL;
            }
            continue;
        }
        if (!strcmp(s, "-game") && i + 1 < com_argc) {
            const char *cur = Cvar_VariableString("game");
            if (cur && cur[0] && Q_stricmp(cur, com_argv[i + 1]) != 0) {
                char stacked[256];
                Q_snprintf(stacked, sizeof(stacked), "%s,%s", cur, com_argv[i + 1]);
                Cvar_SetEx("game", stacked, FROM_CMDLINE);
            } else {
                Cvar_SetEx("game", com_argv[i + 1], FROM_CMDLINE);
            }
            if (clear) {
                com_argv[i] = com_argv[i + 1] = NULL;
            }
            i += 1;
            continue;
        }
        if (!strcmp(s, "-basedir") && i + 1 < com_argc) {
            Cvar_SetEx("basedir", com_argv[i + 1], FROM_CMDLINE);
            if (clear) {
                com_argv[i] = com_argv[i + 1] = NULL;
            }
            i += 1;
            continue;
        }
        if (!strcmp(s, "-listen")) {
            if (i + 1 < com_argc && com_argv[i + 1] && com_argv[i + 1][0] >= '0' && com_argv[i + 1][0] <= '9') {
                Cvar_SetEx("maxplayers", com_argv[i + 1], FROM_CMDLINE);
                if (clear) {
                    com_argv[i] = com_argv[i + 1] = NULL;
                }
                i += 1;
            } else {
                Cvar_SetEx("maxplayers", "8", FROM_CMDLINE);
                if (clear) {
                    com_argv[i] = NULL;
                }
            }
            continue;
        }
        if (!strcmp(s, "-dedicated")) {
            Cvar_SetEx("dedicated", "1", FROM_CMDLINE);
            if (i + 1 < com_argc && com_argv[i + 1] && com_argv[i + 1][0] >= '0' && com_argv[i + 1][0] <= '9') {
                Cvar_SetEx("maxplayers", com_argv[i + 1], FROM_CMDLINE);
                if (clear) {
                    com_argv[i] = com_argv[i + 1] = NULL;
                }
                i += 1;
            } else if (clear) {
                com_argv[i] = NULL;
            }
            continue;
        }
        if (strcmp(s, "+set")) {
            continue;
        }
        if (i + 2 >= com_argc) {
            Com_Printf("Usage: +set <variable> <value>\n");
            com_argc = i;
            break;
        }
        Cvar_SetEx(com_argv[i + 1], com_argv[i + 2], FROM_CMDLINE);
        if (clear) {
            com_argv[i] = com_argv[i + 1] = com_argv[i + 2] = NULL;
        }
        i += 2;
    }
}

/*
=================
Com_AddLateCommands

Adds command line parameters as script statements
Commands lead with a + and continue until another +

Returns true if any late commands were added, which
will keep the demoloop from immediately starting

Assumes +set commands are already filtered out
=================
*/
static bool Com_SanitizeQuake2URI(const char *uri, char *out, size_t out_size)
{
    if (!uri || !out || out_size < 4)
        return false;
    if (Q_strncasecmp(uri, "quake2://", 9) != 0)
        return false;
    const char *p = uri + 9;
    size_t len = 0;
    while (*p && *p != '/' && *p != '?' && *p != '#') {
        unsigned char c = (unsigned char)*p;
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '.' || c == '-' ||
                  c == ':' || c == '_' || c == '[' || c == ']';
        if (!ok || len + 1 >= out_size)
            return false;
        out[len++] = (char)c;
        p++;
    }
    if (len == 0)
        return false;
    out[len] = '\0';
    return true;
}

static bool Com_AddLateCommands(void)
{
    int     i;
    char    *s;
    bool    ret = false;

    for (i = 1; i < com_argc; i++) {
        s = com_argv[i];
        if (!s) {
            continue;
        }
        if (Q_strncasecmp(s, "quake2://", 9) == 0) {
            char addr[128];
            if (Com_SanitizeQuake2URI(s, addr, sizeof(addr))) {
                if (ret) {
                    Cbuf_AddText(&cmd_buffer, "\n");
                }
                Cbuf_AddText(&cmd_buffer, va("connect %s", addr));
                ret = true;
            } else {
                Com_WPrintf("Ignored invalid quake2:// URI argument\n");
            }
            continue;
        }
        if (*s == '+') {
            if (ret) {
                Cbuf_AddText(&cmd_buffer, "\n");
            }
            s++;
        } else if (ret) {
            Cbuf_AddText(&cmd_buffer, " ");
        }
        Cbuf_AddText(&cmd_buffer, s);
        ret = true;
    }

    if (ret) {
        Cbuf_AddText(&cmd_buffer, "\n");
        Cbuf_Execute(&cmd_buffer);
    }

    return ret;
}

void Com_AddConfigFile(const char *name, unsigned flags)
{
    int ret;

    ret = Cmd_ExecuteFile(name, flags);
    if (ret == Q_ERR_SUCCESS) {
        Cbuf_Execute(&cmd_buffer);
    } else if (ret != Q_ERR(ENOENT)) {
        Com_WPrintf("Couldn't exec %s: %s\n", name, Q_ErrorString(ret));
    }
}

/*
=================
Qcommon_Init
=================
*/
void Qcommon_Init(int argc, char **argv)
{
    if (setjmp(com_abortframe)) {
        Com_FlushDeferredLibraries();
    GameDll_ReleaseClassicPreferredBases();
        Sys_Error("Error during initialization: %s", com_errorMsg);
    }

    static char *com_orig_argv[256];
    int com_orig_argc = min(argc, (int)q_countof(com_orig_argv));
    for (int ai = 0; ai < com_orig_argc; ai++) {
        com_orig_argv[ai] = argv[ai];
    }

    com_argc = argc;
    com_argv = argv;

    Q_srand(time(NULL));

    // prepare enough of the subsystems to handle
    // cvar and command buffer management
    Z_Init();
    Hunk_Init();
    MSG_Init();
    Cbuf_Init();
    Cmd_Init();
    Cvar_Init();
    CL_PreInit();
    Prompt_Init();
    Con_Init();

    //
    // init commands and vars
    //
#if USE_TESTS
    z_perturb = Cvar_Get("z_perturb", "0", 0);
#endif
#if USE_CLIENT
    host_speeds = Cvar_Get("host_speeds", "0", 0);
#endif
#if USE_DEBUG
    developer = Cvar_Get("developer", "0", 0);
#endif
    timescale = Cvar_Get("timescale", "1", CVAR_CHEAT);
    fixedtime = Cvar_Get("fixedtime", "0", CVAR_CHEAT);
    logfile_enable = Cvar_Get("logfile", "0", 0);
    logfile_flush = Cvar_Get("logfile_flush", "0", 0);
    logfile_name = Cvar_Get("logfile_name", "console", 0);
    logfile_prefix = Cvar_Get("logfile_prefix", "[%Y-%m-%d %H:%M] ", 0);
#if USE_SYSCON
    console_prefix = Cvar_Get("console_prefix", "", 0);
#endif
#if USE_CLIENT
    dedicated = Cvar_Get("dedicated", "0", CVAR_NOSET);
    cl_running = Cvar_Get("cl_running", "0", CVAR_ROM);
    cl_paused = Cvar_Get("cl_paused", "0", CVAR_ROM);
#else
    dedicated = Cvar_Get("dedicated", "1", CVAR_ROM);
#endif
    sv_running = Cvar_Get("sv_running", "0", CVAR_ROM);
    sv_paused = Cvar_Get("sv_paused", "0", CVAR_ROM);
    com_timedemo = Cvar_Get("timedemo", "0", CVAR_CHEAT);
    com_date_format = Cvar_Get("com_date_format", "%Y-%m-%d", 0);
#ifdef _WIN32
    com_time_format = Cvar_Get("com_time_format", "%H.%M", 0);
#else
    com_time_format = Cvar_Get("com_time_format", "%H:%M", 0);
#endif
#if USE_DEBUG
    com_debug_break = Cvar_Get("com_debug_break", "0", 0);
#endif
    com_fatal_error = Cvar_Get("com_fatal_error", "0", 0);
    com_gameProfile = Cvar_Get("com_gameProfile", "auto", CVAR_NOSET);
    com_rerelease = Cvar_Get("com_rerelease", "auto", CVAR_NOSET);
    int env_headless = Com_EnvHeadlessMode();
    com_headless = Cvar_Get("com_headless", env_headless == 2 ? "2" : (env_headless ? "1" : "0"), CVAR_NOSET);
#if USE_CLIENT
    Cvar_Get("in_synthetic", "0", CVAR_NOSET);
#endif
    com_version = Cvar_Get("version", com_version_string, CVAR_SERVERINFO | CVAR_ROM);

    allow_download = Cvar_Get("allow_download", COM_DEDICATED ? "0" : "1", CVAR_ARCHIVE);
    allow_download_players = Cvar_Get("allow_download_players", "1", CVAR_ARCHIVE);
    allow_download_models = Cvar_Get("allow_download_models", "1", CVAR_ARCHIVE);
    allow_download_sounds = Cvar_Get("allow_download_sounds", "1", CVAR_ARCHIVE);
    allow_download_maps = Cvar_Get("allow_download_maps", "1", CVAR_ARCHIVE);
    allow_download_textures = Cvar_Get("allow_download_textures", "1", CVAR_ARCHIVE);
    allow_download_pics = Cvar_Get("allow_download_pics", "1", CVAR_ARCHIVE);
    allow_download_others = Cvar_Get("allow_download_others", "0", 0);

    rcon_password = Cvar_Get("rcon_password", "", CVAR_PRIVATE);

    sys_forcegamelib = Cvar_Get("sys_forcegamelib", "", CVAR_NOSET);
    sys_gamelibpath = Cvar_Get("sys_gamelibpath", "", CVAR_NOSET);
    Cvar_Get("online_platformLib", "", CVAR_NOSET);
    Cvar_Get("online_serviceLib", "", CVAR_NOSET);

#if USE_SAVEGAMES
    sys_allow_unsafe_savegames = Cvar_Get("sys_allow_unsafe_savegames", "0", CVAR_NOSET);
#endif

#if USE_SYSCON
    sys_history = Cvar_Get("sys_history", STRINGIFY(HISTORY_SIZE), 0);
#endif

    Cmd_AddCommand("z_stats", Z_Stats_f);

    //Cmd_AddCommand("setenv", Com_Setenv_f);

    Cmd_AddMacro("com_date", Com_Date_m);
    Cmd_AddMacro("com_time", Com_Time_m);
    Cmd_AddMacro("com_uptime", Com_Uptime_m);
    Cmd_AddMacro("com_uptime_long", Com_UptimeLong_m);
    Cmd_AddMacro("random", Com_Random_m);
    Cmd_AddMacro("com_maplist", Com_MapList_m);

    // add any system-wide configuration files
    Sys_AddDefaultConfig();

    // we need to add the early commands twice, because
    // a basedir or cddir needs to be set before execing
    // config files, but we want other params to override
    // the settings of the config files
    Com_AddEarlyCommands(false);

    Sys_Init();

    Com_InitGameProfile();

    Sys_ApplyConsoleTheme();

    Sys_RunConsole();

    FS_Init();
    if (Com_GameIsHeretic2())
        H2_ReserveNativeModuleBase(sys_basedir ? sys_basedir->string : "");
    else
        GameDll_ReserveClassicPreferredBases();

    Sys_RunConsole();

    // no longer allow CVAR_NOSET modifications
    com_initialized = true;

    // after FS is initialized, open logfile
    logfile_enable->changed = logfile_enable_changed;
    logfile_flush->changed = logfile_param_changed;
    logfile_name->changed = logfile_param_changed;
    logfile_enable_changed(logfile_enable);

    if (Com_GameUsesQ1Runtime()) {
        // Retail id1/default.cfg & data1/default.cfg set these cvars before CL_Init runs.
        Cvar_Get("viewsize", "100", CVAR_ARCHIVE);
        Cvar_Get("gamma", "1", CVAR_ARCHIVE);
        Cvar_Get("volume", "0.7", CVAR_ARCHIVE);
        Cvar_Get("sensitivity", "3", CVAR_ARCHIVE);
        if (Com_GameIsHexen2Family()) {
            Cvar_Get("cl_playerclass", "1", CVAR_ARCHIVE | CVAR_USERINFO);
            Cvar_Get("bgmtype", "cd", CVAR_ARCHIVE);
        }
    }

#if USE_CLIENT
    CL_CompMP_InitEarly();
#endif
    FS_AddConfigFiles(true);

    if (Com_GameIsSoF()) {
        /* Retail Soldier of Fortune default_video.cfg sets legacy 2000 display
         * values (vid_fullscreen 1, vid_gamma 0.0, gl_modulate 1) that conflict
         * with modern windowed defaults before early +set commands run. */
        cvar_t *sof_gamma = Cvar_FindVar("vid_gamma");
        if (sof_gamma && sof_gamma->value <= 0.05f)
            Cvar_Set("vid_gamma", "1.0");
        cvar_t *sof_fs = Cvar_FindVar("vid_fullscreen");
        if (sof_fs && sof_fs->integer != 0)
            Cvar_Set("vid_fullscreen", "0");
    }

    Com_AddEarlyCommands(true);

    Com_LockGameProfileCvars();

    Cmd_AddCommand("lasterror", Com_LastError_f);

    Cmd_AddCommand("quit", Com_Quit_f);
    if (Com_GameIsUfoAI()) {
        Cmd_AddCommand("ufo_cmd", Com_UfoCmd_f);
    }
#if USE_SERVER
    Cmd_AddCommand("recycle", Com_Recycle_f);
#endif

    Com_MemBudget_Init();
    Netchan_Init();
    NET_Init();
    Online_Init();
    if (Com_GameIsQ1RE())
        Q1_Online_Init();
    BSP_Init();
    Jobs_Init();
#if USE_REF
    R_LoadPerf_Init();
#endif
    CM_Init();
    SV_Init();
    CL_Init();
    if (Com_GameIsUfoAI()) {
        const char *u_base = Cvar_VariableString("basedir");
        const char *u_home = Cvar_VariableString("homedir");
        if (!UFOAI_Init(COM_DEDICATED, u_base, u_home, com_orig_argc, com_orig_argv)) {
            Com_Error(ERR_FATAL, "Failed to initialize UFO: Alien Invasion runtime.");
        }
    }
    TST_Init();
    Sys_LoadHistory();

    Sys_RunConsole();

    // add + commands from command line
    if (!Com_AddLateCommands()) {
        if (Com_GameIsUfoAI()) {
            // UFO:AI runs its own main menu / campaign / server flow on startup.
        } else if (Com_GameUsesQ1Runtime()) {
            if (!COM_DEDICATED) {
                if (Com_GameIsQW()) {
                    /* QuakeWorld opens straight to menu/console (never auto-loops NQ demo1.dem). */
                    if (FS_FileExists("qw.rc")) {
                        Cbuf_AddText(&cmd_buffer, "exec qw.rc\n");
                        Cbuf_Execute(&cmd_buffer);
                    }
                } else if (Com_GameIsHexenWorld()) {
                    /* HexenWorld opens straight to menu/console (never auto-loops SP demo1.dem). */
                    if (FS_FileExists("hw.rc")) {
                        Cbuf_AddText(&cmd_buffer, "exec hw.rc\n");
                        Cbuf_Execute(&cmd_buffer);
                    }
                } else if (Com_GameIsHexen2() && FS_FileExists("hexen.rc")) {
                    Cbuf_AddText(&cmd_buffer, "exec hexen.rc\n");
                    Cbuf_Execute(&cmd_buffer);
                } else if (FS_FileExists("quake.rc")) {
                    Cbuf_AddText(&cmd_buffer, "exec quake.rc\n");
                    Cbuf_Execute(&cmd_buffer);
                } else {
                    Cbuf_AddText(&cmd_buffer, "startdemos demo1 demo2 demo3\n");
                    Cbuf_Execute(&cmd_buffer);
                }
            }
        } else {
            // if the user didn't give any commands, run default action
            const char *cmd = COM_DEDICATED ? "dedicated_start" : "client_start";
            const char *alias = Cmd_AliasCommand(cmd);

            if (!alias && !COM_DEDICATED && Com_GameIsBlendo()) {
                const fntech2_game_profile_t *profile = Com_ActiveGameProfile();
                const char *cfg = profile ? profile->config_file : NULL;
                if (cfg && !FS_FileExistsEx(cfg, FS_TYPE_REAL))
                    alias = Cmd_AliasCommand("firstgame");
                if (!alias)
                    alias = Cmd_AliasCommand("d1");
                if (!alias)
                    alias = "menu_main";
            }

            if (alias != NULL) {
                Cbuf_AddText(&cmd_buffer, alias);
                Cbuf_Execute(&cmd_buffer);
            }
        }
    } else {
        // the user asked for something explicit
        // so drop the loading plaque
        SCR_EndLoadingPlaque();
    }

    // even not given a starting map, dedicated server starts
    // listening for rcon commands (create socket after all configs
    // are executed to make sure port number is properly set)
    if (COM_DEDICATED) {
        if (Com_GameIsUfoAI()) {
            // UFO:AI server manages TCP stream protocol 18 listening sockets itself.
        } else if (Com_GameUsesQ1Runtime()) {
            cvar_t *q1port = Cvar_FindVar("port");
            if ((!q1port || q1port->integer <= 0) && (Com_GameIsQW() || Com_GameIsHexenWorld())) {
                q1port = Cvar_FindVar("net_port");
            }
            int def_port = Com_GameIsQW() ? 27500
                         : (Com_GameIsHexenWorld() ? 26950
                         : (Com_GameIsHexen2() ? 26900 : Q1_DEFAULT_PORT));
            Q1_NET_Listen(true, (q1port && q1port->integer > 0) ? q1port->integer : def_port);
        } else {
            NET_Config(NET_SERVER);
        }
    }

    Com_AddConfigFile(COM_POSTINIT_CFG, FS_TYPE_REAL);

    Com_Printf("====== " PRODUCT " initialized ======\n\n");
    Com_NPrintf(APPLICATION " " VERSION ", " __DATE__ "\n");
    Com_Printf("https://github.com/themuffinator/fnTech2\n");
    Com_Printf("based on q2repro (https://github.com/Paril/q2repro) and Q2PRO (https://github.com/skullernet/q2pro)\n\n");
    Com_DPrintf("Compiled features: %s\n", Com_GetFeatures());

    time(&com_startTime);

    com_eventTime = Sys_Milliseconds();
}

/*
=================
Qcommon_Frame
=================
*/
void Qcommon_Frame(void)
{
#if USE_CLIENT
    unsigned time_before, time_event, time_between, time_after;
    unsigned clientrem;
#endif
    unsigned oldtime, msec;
    static unsigned remaining;
    static float frac;
    static uint64_t last_usec;
    static uint64_t usec_rem;

    if (setjmp(com_abortframe)) {
        Com_FlushDeferredLibraries();
    GameDll_ReleaseClassicPreferredBases();
        return; // an ERR_DROP was thrown
    }

    Com_CompleteAsyncWork();

#if USE_CLIENT
    time_before = time_event = time_between = time_after = 0;

    if (host_speeds->integer)
        time_before = Sys_Milliseconds();
#endif

    if (last_usec == 0) {
        last_usec = Sys_Microseconds();
    }

#if USE_CLIENT
    if (!dedicated->integer && !com_timedemo->integer) {
        // Hybrid sub-millisecond wait: poll network/events and sleep in <=2 ms
        // chunks instead of busy-spinning 100% CPU until the next millisecond.
        uint64_t wait_usec = CL_NextWakeupUsec();
        if (remaining < UINT_MAX / 1000U) {
            uint64_t sv_wait_usec = (uint64_t)remaining * 1000ULL;
            if (sv_wait_usec < wait_usec)
                wait_usec = sv_wait_usec;
        }
        if (wait_usec > 250000ULL)
            wait_usec = 250000ULL;

        NET_Sleep(0);
        if (wait_usec > 0) {
            const uint64_t target_usec = last_usec + wait_usec;
            for (;;) {
                if (CL_ProcessEvents())
                    break;
                uint64_t now = Sys_Microseconds();
                if (now >= target_usec)
                    break;
                uint64_t rem = target_usec - now;
                if (rem > 2500ULL) {
                    // Intermediate event-pump slices use pure OS blocking sleep
                    // with zero busy-spin tail; reserve the precision spin solely
                    // for the final slice approaching target_usec.
                    Sys_SleepCoarseMicroseconds(2000ULL);
                } else {
                    Sys_SleepMicroseconds(rem);
                }
            }
        }
    } else
#endif
    {
        // sleep on network sockets when running a dedicated server or timedemo
        NET_Sleep(remaining);
    }

    uint64_t now_usec = Sys_Microseconds();
    uint64_t delta_usec = (now_usec >= last_usec) ? (now_usec - last_usec) : 0;
    last_usec = now_usec;

    // calculate integer millisecond delta carrying sub-ms remainder cleanly
    oldtime = com_eventTime;
    if (delta_usec > 0) {
        uint64_t total_usec = usec_rem + delta_usec;
        msec = (unsigned)(total_usec / 1000ULL);
        usec_rem = total_usec % 1000ULL;
        com_eventTime = Sys_Milliseconds();
    } else {
        com_eventTime = Sys_Milliseconds();
        if (oldtime > com_eventTime) {
            oldtime = com_eventTime;
        }
        msec = com_eventTime - oldtime;
        delta_usec = (uint64_t)msec * 1000ULL;
    }

#if USE_CLIENT
    // (delta_usec finalized below after hitch clamp and timescale)
#endif

    if (msec > 250) {
        Com_DPrintf("Hitch warning: %u msec frame time\n", msec);
        msec = 100; // time was unreasonable
        delta_usec = 100000ULL;
    }

#if USE_CLIENT
    float ts = CL_Wheel_TimeScale() * timescale->value;
#else
    float ts = timescale->value;
#endif

    if (fixedtime->integer) {
        Cvar_ClampInteger(fixedtime, 1, 1000);
        msec = fixedtime->integer;
        delta_usec = (uint64_t)msec * 1000ULL;
        com_localTime3 += msec;
    } else if (ts > 0) {
        com_localTime3 += msec;
        frac += msec * ts;
        msec = frac;
        frac -= msec;
        if (ts != 1.0f) {
            delta_usec = (uint64_t)((double)delta_usec * (double)ts);
        }
    }

#if USE_CLIENT
    CL_SetFrameDeltaUsec(delta_usec);
#endif

    // run local time
    com_localTime += msec;
    com_localTime2 += msec & (sv_paused->integer - 1);
    com_framenum++;

#if USE_CLIENT
    if (host_speeds->integer)
        time_event = Sys_Milliseconds();
#endif

    // run system console
    Sys_RunConsole();

    NET_UpdateStats();

    Online_Frame();
    FS_Storage_PollFolderDialog();
    if (Com_GameIsQ1RE())
        Q1_Online_Frame();

    remaining = SV_Frame(msec);

#if USE_CLIENT
    if (host_speeds->integer)
        time_between = Sys_Milliseconds();

    clientrem = CL_Frame(msec);
    if (remaining > clientrem) {
        remaining = clientrem;
    }

    if (host_speeds->integer)
        time_after = Sys_Milliseconds();

    if (host_speeds->integer) {
        int all, ev, sv, gm, cl, rf;

        all = time_after - time_before;
        ev = time_event - time_before;
        sv = time_between - time_event;
        cl = time_after - time_between;
        gm = time_after_game - time_before_game;
        rf = time_after_ref - time_before_ref;
        sv -= gm;
        cl -= rf;

        Com_Printf("all:%3i ev:%3i sv:%3i gm:%3i cl:%3i rf:%3i\n",
                   all, ev, sv, gm, cl, rf);
    }
#endif
}
