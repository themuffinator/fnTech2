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
// console.c

#include "client.h"
#include "common/console_privacy.h"
#include "client/heretic2_client.h"
#include "client/ui_modern.h"
#include "common/game_profile.h"
#include "q1/q1_client.h"

#define CON_TIMES       16
#define CON_TIMES_MASK  (CON_TIMES - 1)

#define CON_TOTALLINES          1024    // total lines in console scrollback
#define CON_TOTALLINES_MASK     (CON_TOTALLINES - 1)

#define CON_LINEWIDTH   126     // fixed width, do not need more

#define CON_RAW_LINES           1024
#define CON_RAW_LINES_MASK      (CON_RAW_LINES - 1)
#define CON_RAW_LINEWIDTH       512

typedef struct {
    byte        color;
    bool        skip_notify;
    unsigned    time_ms;
    uint32_t    seq;
    char        timestamp[32];
    char        text[CON_RAW_LINEWIDTH];
} consoleRawLine_t;

typedef enum {
    CHAT_NONE,
    CHAT_DEFAULT,
    CHAT_TEAM
} chatMode_t;

typedef enum {
    CON_POPUP,
    CON_DEFAULT,
    CON_REMOTE
} consoleMode_t;

typedef struct {
    byte    color;
    byte    ts_len;
    char    text[CON_LINEWIDTH];
} consoleLine_t;

typedef struct {
    consoleLine_t   text[CON_TOTALLINES];

    int            current;        // line where next message will be printed
    int            x;              // offset in current line for next print
    int            display;        // bottom of console displays this line
    color_index_t  color;
    int            newline;

    int     linewidth;      // characters across screen
    int     vidWidth, vidHeight;
    float   scale;
    color_t ts_color;

    unsigned    times[CON_TIMES];   // cls.realtime time the line was generated
                                    // for transparent notify lines
    bool    skipNotify;
    bool    initialized;

    qhandle_t   backImage;
    qhandle_t   charsetImage;

    float   currentHeight;  // approaches scr_conlines at scr_conspeed
    float   destHeight;     // 0.0 to 1.0 lines of console to display

    commandPrompt_t chatPrompt;
    commandPrompt_t prompt;

    chatMode_t chat;
    consoleMode_t mode;
    netadr_t remoteAddress;
    char *remotePassword;

    load_state_t loadstate;

    /* Raw chronological lines & retained console interaction state */
    consoleRawLine_t raw[CON_RAW_LINES];
    int             rawCurrent;
    int             rawCount;
    int             rawX;
    int             rawNewline;
    uint32_t        rawNextSeq;
    uint32_t        logGeneration;
    int             scrollBack;
    float           smoothScrollBack;
    int             editSelAnchor;
    bool            reducedHeight;
    bool            retainedOpen;
} console_t;

static console_t    con;

static cvar_t   *con_notifytime;
static cvar_t   *con_notifylines;
static cvar_t   *con_clock;
static cvar_t   *con_version;
static cvar_t   *con_height;
static cvar_t   *con_speed;
static cvar_t   *con_alpha;
static cvar_t   *con_scale;
static cvar_t   *con_font;
static cvar_t   *con_background;
static cvar_t   *con_scroll;
static cvar_t   *con_history;
static cvar_t   *con_timestamps;
static cvar_t   *con_timestampsformat;
static cvar_t   *con_timestampscolor;
static cvar_t   *con_auto_chat;
static cvar_t   *con_retained;
static cvar_t   *con_completionPopup;
static cvar_t   *con_scrollSmooth;
static cvar_t   *con_scrollSmoothSpeed;
static cvar_t   *con_scrollLines;
static cvar_t   *con_noPrint;

// ============================================================================

/*
================
Con_SkipNotify
================
*/
void Con_SkipNotify(bool skip)
{
    con.skipNotify = skip;
}

/*
================
Con_ClearTyping
================
*/
void Con_ClearTyping(void)
{
    // clear any typing
    IF_Clear(&con.prompt.inputLine);
    Prompt_ClearState(&con.prompt);
    con.editSelAnchor = -1;
}

/*
================
Con_Close

Instantly removes the console. Unless `force' is true, does not remove the console
if user has typed something into it since the last call to Con_Popup.
================
*/
void Con_Close(bool force)
{
    if (con.mode > CON_POPUP && !force) {
        return;
    }

    // if not connected, console or menu should be up (UFO:AI manages its own menu/client state)
    if (cls.state < ca_active && !(cls.key_dest & KEY_MENU) && !Com_GameIsUfoAI()) {
        return;
    }

    Con_ClearTyping();
    Con_ClearNotify_f();

    Key_SetDest(cls.key_dest & ~KEY_CONSOLE);

    con.destHeight = con.currentHeight = 0;
    con.mode = CON_POPUP;
    con.chat = CHAT_NONE;
    con.reducedHeight = false;
    if (con.retainedOpen) {
        con.retainedOpen = false;
        UI_Modern_ConsoleOnOpenStateChanged(false);
    }
}

/*
================
Con_Popup

Drop to connection screen. Unless `force' is true, does not change console mode to popup.
================
*/
void Con_Popup(bool force)
{
    if (force) {
        con.mode = CON_POPUP;
    }

    Key_SetDest(cls.key_dest | KEY_CONSOLE);
    if (!con.retainedOpen) {
        con.retainedOpen = true;
        UI_Modern_ConsoleOnOpenStateChanged(true);
    }
    Con_RunConsole();
}

/*
================
Con_ToggleConsole_f

Toggles console up/down animation.
================
*/
static void toggle_console(consoleMode_t mode, chatMode_t chat)
{
    SCR_EndLoadingPlaque();    // get rid of loading plaque

    Con_ClearTyping();
    Con_ClearNotify_f();

    if (cls.key_dest & KEY_CONSOLE) {
        Key_SetDest(cls.key_dest & ~KEY_CONSOLE);
        con.mode = CON_POPUP;
        con.chat = CHAT_NONE;
        con.reducedHeight = false;
        if (con.retainedOpen) {
            con.retainedOpen = false;
            UI_Modern_ConsoleOnOpenStateChanged(false);
        }
        return;
    }

    // toggling console discards chat message
    Key_SetDest((cls.key_dest | KEY_CONSOLE) & ~KEY_MESSAGE);
    con.mode = mode;
    con.chat = chat;
    con.retainedOpen = true;
    UI_Modern_ConsoleOnOpenStateChanged(true);
}

void Con_ToggleConsole_f(void)
{
    con.reducedHeight = false;
    toggle_console(CON_DEFAULT, CHAT_NONE);
}

void Con_ToggleConsoleReduced_f(void)
{
    if (cls.key_dest & KEY_CONSOLE) {
        con.reducedHeight = false;
        toggle_console(CON_DEFAULT, CHAT_NONE);
        return;
    }
    con.reducedHeight = true;
    toggle_console(CON_DEFAULT, CHAT_NONE);
}

/*
================
Con_Clear_f
================
*/
static void Con_Clear_f(void)
{
    memset(con.text, 0, sizeof(con.text));
    con.display = con.current = 0;
    con.newline = '\r';

    memset(con.raw, 0, sizeof(con.raw));
    con.rawCurrent = 0;
    con.rawCount = 0;
    con.rawX = 0;
    con.rawNewline = '\r';
    con.scrollBack = 0;
    con.smoothScrollBack = 0.0f;
    con.logGeneration++;
}

static void Con_Dump_c(genctx_t *ctx, int argnum)
{
    if (argnum == 1) {
        FS_File_g("condumps", ".txt", FS_SEARCH_STRIPEXT, ctx);
    }
}

/*
================
Con_Dump_f

Save the console contents out to a file
================
*/
static void Con_Dump_f(void)
{
    int     l;
    qhandle_t f;
    char    name[MAX_OSPATH];

    if (Cmd_Argc() != 2) {
        Com_Printf("Usage: %s <filename>\n", Cmd_Argv(0));
        return;
    }

    f = FS_EasyOpenFile(name, sizeof(name), FS_MODE_WRITE | FS_FLAG_TEXT,
                        "condumps/", Cmd_Argv(1), ".txt");
    if (!f) {
        return;
    }

    // skip empty lines
    for (l = con.current - CON_TOTALLINES + 1; l <= con.current; l++) {
        if (con.text[l & CON_TOTALLINES_MASK].text[0]) {
            break;
        }
    }

    // write the remaining lines
    for (; l <= con.current; l++) {
        char buffer[CON_LINEWIDTH + 1];
        const char *p = con.text[l & CON_TOTALLINES_MASK].text;
        int i;

        for (i = 0; i < CON_LINEWIDTH && p[i]; i++)
            buffer[i] = Q_charascii(p[i]);
        buffer[i] = '\n';

        FS_Write(buffer, i + 1, f);
    }

    if (FS_CloseFile(f))
        Com_EPrintf("Error writing %s\n", name);
    else
        Com_Printf("Dumped console text to %s.\n", name);
}

/*
================
Con_ClearNotify_f
================
*/
void Con_ClearNotify_f(void)
{
    int     i;

    for (i = 0; i < CON_TIMES; i++)
        con.times[i] = 0;
    for (i = 0; i < CON_RAW_LINES; i++) {
        con.raw[i].skip_notify = true;
        con.raw[i].time_ms = 0;
    }
}

/*
================
Con_MessageMode_f
================
*/
static void start_message_mode(chatMode_t mode)
{
    if (cls.state != ca_active || cls.demo.playback) {
        Com_Printf("You must be in a level to chat.\n");
        return;
    }

    // starting messagemode closes console
    if (cls.key_dest & KEY_CONSOLE) {
        Con_Close(true);
    }

    con.chat = mode;
    IF_Replace(&con.chatPrompt.inputLine, COM_StripQuotes(Cmd_RawArgs()));
    Key_SetDest(cls.key_dest | KEY_MESSAGE);
}

static void Con_MessageMode_f(void)
{
    start_message_mode(CHAT_DEFAULT);
}

static void Con_MessageMode2_f(void)
{
    start_message_mode(CHAT_TEAM);
}

/*
================
Con_RemoteMode_f
================
*/
static void Con_RemoteMode_f(void)
{
    netadr_t adr;
    char *s;

    if (Cmd_Argc() != 3) {
        Com_Printf("Usage: %s <address> <password>\n", Cmd_Argv(0));
        return;
    }

    s = Cmd_Argv(1);
    if (!NET_StringToAdr(s, &adr, NET_DefaultPort())) {
        Com_Printf("Bad address: %s\n", s);
        return;
    }

    s = Cmd_Argv(2);

    if (!(cls.key_dest & KEY_CONSOLE)) {
        toggle_console(CON_REMOTE, CHAT_NONE);
    } else {
        con.mode = CON_REMOTE;
        con.chat = CHAT_NONE;
    }

    Z_Free(con.remotePassword);

    con.remoteAddress = adr;
    con.remotePassword = Z_CopyString(s);
}

static void CL_RemoteMode_c(genctx_t *ctx, int argnum)
{
    if (argnum == 1) {
        Com_Address_g(ctx);
    }
}

/*
================
Con_CheckResize

If the line width has changed, reformat the buffer.
================
*/
void Con_CheckResize(void)
{
    con.scale = R_ClampScale(con_scale);

    con.vidWidth = max(1, Q_rint(r_config.width * con.scale));
    con.vidHeight = max(1, Q_rint(r_config.height * con.scale));

    con.linewidth = Q_clip(con.vidWidth / CONCHAR_WIDTH - 2, 1, CON_LINEWIDTH);
    if (con.x > con.linewidth)
        con.x = con.linewidth;
    con.prompt.inputLine.visibleChars = con.linewidth;
    con.prompt.widthInChars = con.linewidth;
    con.chatPrompt.inputLine.visibleChars = con.linewidth;

    if (con_timestamps->integer) {
        char temp[CON_LINEWIDTH];
        con.prompt.widthInChars -= Com_FormatLocalTime(temp, con.linewidth, con_timestampsformat->string);
    }
}

/*
================
Con_CheckTop

Make sure at least one line is visible if console is backscrolled.
================
*/
static void Con_CheckTop(void)
{
    int top = con.current - CON_TOTALLINES + 1;

    if (top < 0) {
        top = 0;
    }
    if (con.display < top) {
        con.display = top;
    }
}

static void con_media_changed(cvar_t *self)
{
    if (con.initialized && cls.ref_initialized) {
        Con_RegisterMedia();
    }
}

static void con_width_changed(cvar_t *self)
{
    if (con.initialized && cls.ref_initialized) {
        Con_CheckResize();
    }
}

static void con_timestampscolor_changed(cvar_t *self)
{
    if (!SCR_ParseColor(self->string, &con.ts_color)) {
        Com_WPrintf("Invalid value '%s' for '%s'\n", self->string, self->name);
        Cvar_Reset(self);
        con.ts_color = COLOR_RGB(170, 170, 170);
    }
}

static void con_retained_changed(cvar_t *self)
{
    (void)self;
    if (con.initialized) {
        IN_Activate();
    }
}

static void Con_PointerTest_f(void)
{
    if (Cmd_Argc() == 2 && (!Q_stricmp(Cmd_Argv(1), "off") || !Q_stricmp(Cmd_Argv(1), "0"))) {
        UI_Modern_ConsolePointerTest(-1, -1, false, -1, -1);
        return;
    }
    if (Cmd_Argc() != 3 && Cmd_Argc() != 5) {
        Com_Printf("Usage: conPointerTest <x> <y> [<endX> <endY>] | off\n");
        return;
    }
    if (!(cls.key_dest & KEY_CONSOLE)) {
        Con_ToggleConsole_f();
    }
    int x = Q_atoi(Cmd_Argv(1));
    int y = Q_atoi(Cmd_Argv(2));
    bool has_drag = (Cmd_Argc() == 5);
    int ex = has_drag ? Q_atoi(Cmd_Argv(3)) : x;
    int ey = has_drag ? Q_atoi(Cmd_Argv(4)) : y;
    UI_Modern_ConsolePointerTest(x, y, has_drag, ex, ey);
}

static void Con_Report_f(void)
{
    if (Con_IsRetainedWanted()) {
        UI_Modern_ConsoleReport();
        return;
    }
    Com_Printf("CONSOLE retained=0 open=%d height=%.3f lines=%d scroll=%d\n",
               (cls.key_dest & KEY_CONSOLE) ? 1 : 0,
               con.currentHeight,
               con.rawCount,
               con.scrollBack);
}

#define HUD_CHAT_HISTORY_CAP    128
#define HUD_CHAT_HISTORY_MASK   (HUD_CHAT_HISTORY_CAP - 1)

typedef struct {
    uint32_t    seq;
    unsigned    time_ms;
    uint8_t     kind;
    char        timestamp[12];
    char        text[256];
} hud_chat_entry_t;

static hud_chat_entry_t g_hud_chat_ring[HUD_CHAT_HISTORY_CAP];
static unsigned         g_hud_chat_head;
static unsigned         g_hud_chat_count;
static uint32_t         g_hud_chat_seq;
static int              g_hud_chat_scroll;

static void hud_chat_sanitize(char *dst, size_t dst_size, const char *src)
{
    if (!dst || !dst_size)
        return;
    size_t out = 0;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    const bool pb2 = Com_GameIsPaintball2();
    for (size_t i = 0; src[i] && out + 1 < dst_size; ++i) {
        byte ch = (byte)src[i];
        if (ch == '\r' || ch == '\n')
            break;
        if (ch == 1u || ch == 2u)
            continue;
        if (pb2 && ch == 136u && src[i + 1]) {
            ++i;
            continue;
        }
        if (ch == '^' && src[i + 1] >= '0' && src[i + 1] <= '9') {
            ++i;
            continue;
        }
        byte ascii = ch & 0x7Fu;
        if (ascii == '\t')
            ascii = ' ';
        if (ascii < 32u || ascii >= 127u)
            continue;
        dst[out++] = (char)ascii;
    }
    while (out > 0 && dst[out - 1] == ' ')
        --out;
    dst[out] = '\0';

    /* Trim leading spaces */
    size_t lead = 0;
    while (dst[lead] == ' ')
        ++lead;
    if (lead > 0)
        memmove(dst, dst + lead, out - lead + 1);
}

static bool hud_chat_is_trivial_divider(const char *s)
{
    if (!s || !s[0])
        return true;
    bool has_alnum = false;
    for (const char *p = s; *p; ++p) {
        unsigned char c = (unsigned char)*p;
        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) {
            has_alnum = true;
            break;
        }
    }
    return !has_alnum;
}

void Con_HudChat_Push(con_hud_chat_kind_t kind, const char *text)
{
    char clean[256];
    hud_chat_sanitize(clean, sizeof(clean), text);
    if (hud_chat_is_trivial_divider(clean))
        return;

    /* Auto-classify team chat lines like "(Player): msg" or "[TEAM] ..." */
    if (kind == CON_HUD_CHAT_MSG &&
        (clean[0] == '(' || !Q_strncasecmp(clean, "[TEAM]", 6) || !Q_strncasecmp(clean, "(TEAM)", 6))) {
        kind = CON_HUD_CHAT_TEAM;
    }

    /* Deduplicate identical consecutive lines arriving within 200ms
     * (e.g. SCR_AddToChatHUD + Com_Printf for the same PRINT_CHAT packet). */
    if (g_hud_chat_count > 0) {
        unsigned prev_idx = (g_hud_chat_head - 1u) & HUD_CHAT_HISTORY_MASK;
        hud_chat_entry_t *prev = &g_hud_chat_ring[prev_idx];
        if (!strcmp(prev->text, clean) &&
            (cls.realtime - prev->time_ms) <= 200u) {
            if (kind < prev->kind)
                prev->kind = (uint8_t)kind;
            return;
        }
    }

    hud_chat_entry_t *e = &g_hud_chat_ring[g_hud_chat_head & HUD_CHAT_HISTORY_MASK];
    g_hud_chat_head++;
    if (g_hud_chat_count < HUD_CHAT_HISTORY_CAP)
        g_hud_chat_count++;

    e->seq = ++g_hud_chat_seq;
    e->time_ms = cls.realtime ? cls.realtime : 1u;
    e->kind = (uint8_t)kind;
    e->timestamp[0] = '\0';
    Com_FormatLocalTime(e->timestamp, sizeof(e->timestamp), "%H:%M");
    Q_strlcpy(e->text, clean, sizeof(e->text));

    /* Keep user's scrollback viewport anchored when reading older history */
    if (g_hud_chat_scroll > 0 && g_hud_chat_scroll < HUD_CHAT_HISTORY_CAP - 1)
        g_hud_chat_scroll++;
}

void Con_HudChat_Scroll(int delta)
{
    if (delta == INT_MIN) {
        g_hud_chat_scroll = 0;
        return;
    }
    int next = g_hud_chat_scroll + delta;
    if (next < 0)
        next = 0;
    int cap = (int)g_hud_chat_count;
    if (next > cap)
        next = cap;
    g_hud_chat_scroll = next;
}

void Con_HudChat_Clear(void)
{
    memset(g_hud_chat_ring, 0, sizeof(g_hud_chat_ring));
    g_hud_chat_head = 0;
    g_hud_chat_count = 0;
    g_hud_chat_scroll = 0;
}

static bool hud_chat_matches_filter(uint8_t kind, int filter_mode)
{
    if (filter_mode <= 0)
        return kind == CON_HUD_CHAT_MSG || kind == CON_HUD_CHAT_TEAM;
    if (filter_mode == 1)
        return kind == CON_HUD_CHAT_MSG || kind == CON_HUD_CHAT_TEAM || kind == CON_HUD_CHAT_NOTIFY;
    return true;
}

int Con_HudChat_GetVisible(int filter_mode, int max_visible, unsigned hold_ms,
                           bool history_open, con_hud_chat_view_t *out,
                           int *out_total, int *out_scroll, int *out_max_scroll)
{
    if (out_total)      *out_total = 0;
    if (out_scroll)     *out_scroll = 0;
    if (out_max_scroll) *out_max_scroll = 0;
    if (!out || max_visible <= 0 || g_hud_chat_count == 0)
        return 0;

    unsigned indices[HUD_CHAT_HISTORY_CAP];
    int total = 0;
    unsigned oldest = g_hud_chat_head - g_hud_chat_count;
    for (unsigned i = 0; i < g_hud_chat_count; ++i) {
        unsigned idx = (oldest + i) & HUD_CHAT_HISTORY_MASK;
        const hud_chat_entry_t *e = &g_hud_chat_ring[idx];
        if (!e->text[0] || !hud_chat_matches_filter(e->kind, filter_mode))
            continue;
        indices[total++] = idx;
    }

    if (out_total)
        *out_total = total;
    if (total == 0) {
        g_hud_chat_scroll = 0;
        return 0;
    }

    int max_scroll = max(0, total - max_visible);
    if (g_hud_chat_scroll > max_scroll)
        g_hud_chat_scroll = max_scroll;
    int scroll = g_hud_chat_scroll;
    if (out_scroll)     *out_scroll = scroll;
    if (out_max_scroll) *out_max_scroll = max_scroll;

    int end_i = total - scroll;
    int start_i = max(0, end_i - max_visible);
    bool ignore_fade = history_open || (scroll > 0) || (hold_ms == 0u);

    int emitted = 0;
    for (int i = start_i; i < end_i && emitted < max_visible; ++i) {
        const hud_chat_entry_t *e = &g_hud_chat_ring[indices[i]];
        float alpha = 1.0f;
        if (!ignore_fade) {
            alpha = SCR_FadeAlpha(e->time_ms, hold_ms, 800u);
            if (alpha <= 0.01f)
                continue;
        }
        out[emitted].text = e->text;
        out[emitted].timestamp = e->timestamp;
        out[emitted].kind = e->kind;
        out[emitted].alpha = alpha;
        out[emitted].seq = e->seq;
        emitted++;
    }
    return emitted;
}

static void Con_HudChatScroll_f(void)
{
    if (Cmd_Argc() < 2) {
        Con_HudChat_Scroll(INT_MIN);
        return;
    }
    const char *arg = Cmd_Argv(1);
    if (!Q_stricmp(arg, "end") || !Q_stricmp(arg, "bottom") || !Q_stricmp(arg, "reset")) {
        Con_HudChat_Scroll(INT_MIN);
    } else {
        Con_HudChat_Scroll(Q_atoi(arg));
    }
}

static void Con_HudChatClear_f(void)
{
    Con_HudChat_Clear();
}

static const cmdreg_t c_console[] = {
    { "toggleconsole", Con_ToggleConsole_f },
    { "messagemode", Con_MessageMode_f },
    { "messagemode2", Con_MessageMode2_f },
    { "remotemode", Con_RemoteMode_f, CL_RemoteMode_c },
    { "clear", Con_Clear_f },
    { "clearnotify", Con_ClearNotify_f },
    { "condump", Con_Dump_f, Con_Dump_c },
    { "conPointerTest", Con_PointerTest_f },
    { "con_report", Con_Report_f },
    { "hud_chat_scroll", Con_HudChatScroll_f },
    { "hud_chat_clear", Con_HudChatClear_f },

    { NULL }
};

/*
================
Con_Init
================
*/
void Con_Init(void)
{
    memset(&con, 0, sizeof(con));

//
// register our commands
//
    Cmd_Register(c_console);

    con_notifytime = Cvar_Get("con_notifytime", "3", 0);
    con_notifytime->changed = cl_timeout_changed;
    con_notifytime->changed(con_notifytime);
    con_notifylines = Cvar_Get("con_notifylines", "4", 0);
    con_clock = Cvar_Get("con_clock", "0", 0);
    con_version = Cvar_Get("con_version", "1", CVAR_ARCHIVE);
    con_height = Cvar_Get("con_height", "0.5", CVAR_ARCHIVE);
    con_speed = Cvar_Get("scr_conspeed", "3", 0);
    con_alpha = Cvar_Get("con_alpha", "1", CVAR_ARCHIVE);
    con_scale = Cvar_Get("con_scale", "0", CVAR_ARCHIVE);
    con_scale->changed = con_width_changed;
    /* Profile-specific font/backdrop defaults (Heretic II, Daikatana) are
     * applied by Cvar_ApplyProfilePolicy() once Com_InitGameProfile() runs. */
    con_font = Cvar_Get("con_font", "conchars", 0);
    con_font->changed = con_media_changed;
    con_background = Cvar_Get("con_background", "conback", 0);
    con_background->changed = con_media_changed;
    con_scroll = Cvar_Get("con_scroll", "0", 0);
    con_history = Cvar_Get("con_history", STRINGIFY(HISTORY_SIZE), 0);
    con_timestamps = Cvar_Get("con_timestamps", "0", 0);
    con_timestamps->changed = con_width_changed;
    con_timestampsformat = Cvar_Get("con_timestampsformat", "%H:%M:%S ", 0);
    con_timestampsformat->changed = con_width_changed;
    con_timestampscolor = Cvar_Get("con_timestampscolor", "#aaa", 0);
    con_timestampscolor->changed = con_timestampscolor_changed;
    con_timestampscolor_changed(con_timestampscolor);
    con_auto_chat = Cvar_Get("con_auto_chat", "0", 0);
    con_retained = Cvar_Get("con_retained", "1", CVAR_ARCHIVE);
    con_retained->changed = con_retained_changed;
    con_completionPopup = Cvar_Get("con_completionPopup", "1", CVAR_ARCHIVE);
    con_scrollSmooth = Cvar_Get("con_scrollSmooth", "1", CVAR_ARCHIVE);
    con_scrollSmoothSpeed = Cvar_Get("con_scrollSmoothSpeed", "24", CVAR_ARCHIVE);
    con_scrollLines = Cvar_Get("con_scrollLines", "6", CVAR_ARCHIVE);
    con_noPrint = Cvar_Get("con_noPrint", "0", CVAR_ARCHIVE);

    IF_Init(&con.prompt.inputLine, 0, MAX_FIELD_TEXT - 1);
    IF_Init(&con.chatPrompt.inputLine, 0, MAX_FIELD_TEXT - 1);

    con.prompt.printf = Con_Printf;

    // use default width since no video is initialized yet
    r_config.width = 640;
    r_config.height = 480;
    con.linewidth = -1;
    con.scale = 1;
    con.color = COLOR_INDEX_NONE;
    con.newline = '\r';
    con.rawNewline = '\r';
    con.editSelAnchor = -1;

    Con_CheckResize();

    con.initialized = true;
}

void Con_PostInit(void)
{
    if (con_history->integer > 0) {
        Prompt_LoadHistory(&con.prompt, COM_HISTORYFILE_NAME);
    }
}

/*
================
Con_Shutdown
================
*/
void Con_Shutdown(void)
{
    if (con_retained) {
        con_retained->changed = NULL;
    }
    if (con_history && con_history->integer > 0) {
        Prompt_SaveHistory(&con.prompt, COM_HISTORYFILE_NAME, con_history->integer);
    }
    Prompt_Clear(&con.prompt);
    Z_Freep((void *)&con.remotePassword);
}

static void Con_CarriageRet(void)
{
    consoleLine_t *line = &con.text[con.current & CON_TOTALLINES_MASK];

    // add color from last line
    line->color = con.color;

    // add timestamp
    con.x = 0;
    if (con_timestamps->integer)
        con.x = Com_FormatLocalTime(line->text, con.linewidth, con_timestampsformat->string);
    line->ts_len = con.x;

    // init text (must be after timestamp format which may overflow)
    memset(line->text + con.x, 0, CON_LINEWIDTH - con.x);

    // update time for transparent overlay
    if (!con.skipNotify)
        con.times[con.current & CON_TIMES_MASK] = cls.realtime;
}

static void Con_Linefeed(void)
{
    if (con.display == con.current)
        con.display++;
    con.current++;

    Con_CarriageRet();

    if (con_scroll->integer & 2) {
        con.display = con.current;
    } else {
        Con_CheckTop();
    }

    // wrap to avoid integer overflow
    if (con.current >= CON_TOTALLINES * 2) {
        con.current -= CON_TOTALLINES;
        con.display -= CON_TOTALLINES;
    }
}

void Con_SetColor(color_index_t color)
{
    con.color = color;
}

/*
=================
CL_LoadState
=================
*/
void CL_LoadState(load_state_t state)
{
    static uint64_t last_draw_ms;
    const uint64_t now_ms = Sys_Milliseconds();
    const bool force_draw = (state == LOAD_NONE || state == LOAD_MAP ||
                             cls.state < ca_connected ||
                             con.loadstate == LOAD_NONE);
    con.loadstate = state;
    if (force_draw || (now_ms - last_draw_ms) >= 50u) {
        SCR_UpdateScreen();
        last_draw_ms = Sys_Milliseconds();
    }
    if (vid)
        vid->pump_events();
    S_Update();
}

/*
================
Con_Print

Handles cursor positioning, line wrapping, etc
All console printing must go through this in order to be displayed on screen
If no console is visible, the text will appear at the top of the game window
================
*/
static void Con_RawCarriageRet(void)
{
    consoleRawLine_t *rl = &con.raw[con.rawCurrent & CON_RAW_LINES_MASK];
    rl->color = con.color;
    rl->skip_notify = con.skipNotify;
    rl->time_ms = con.skipNotify ? 0 : cls.realtime;
    rl->seq = ++con.rawNextSeq;
    rl->timestamp[0] = '\0';
    if (con_timestamps && con_timestamps->integer && con_timestampsformat) {
        Com_FormatLocalTime(rl->timestamp, sizeof(rl->timestamp), con_timestampsformat->string);
    }
    rl->text[0] = '\0';
    con.rawX = 0;
    if (con.rawCount == 0) {
        con.rawCount = 1;
    }
}

static void Con_HudChat_CommitRawLine(void)
{
    if (con.rawCount <= 0)
        return;
    const consoleRawLine_t *done = &con.raw[con.rawCurrent & CON_RAW_LINES_MASK];
    if (!done->skip_notify && done->text[0] && cls.state == ca_active) {
        con_hud_chat_kind_t kind = (done->color == COLOR_INDEX_ALT)
            ? CON_HUD_CHAT_MSG
            : (done->text[0] == ']' ? CON_HUD_CHAT_SYSTEM : CON_HUD_CHAT_NOTIFY);
        if (!Q_strncasecmp(done->text, "Wrote ", 6) ||
            !Q_strncasecmp(done->text, "Execing ", 8) ||
            !Q_strncasecmp(done->text, "couldn't exec ", 14)) {
            kind = CON_HUD_CHAT_SYSTEM;
        }
        Con_HudChat_Push(kind, done->text);
    }
}

static void Con_RawLinefeed(void)
{
    if (con.rawCount > 0) {
        con.rawCurrent++;
    }
    if (con.rawCount < CON_RAW_LINES) {
        con.rawCount++;
    }
    if (con.scrollBack > 0) {
        if (con_scroll && (con_scroll->integer & 2)) {
            con.scrollBack = 0;
            con.smoothScrollBack = 0.0f;
        } else if (con.scrollBack < CON_RAW_LINES - 1) {
            con.scrollBack++;
            con.smoothScrollBack += 1.0f;
        }
    }
    Con_RawCarriageRet();
}

void Con_Print(const char *txt)
{
    const char *raw_txt = txt;
    char *p;
    int l;

    if (!con.initialized)
        return;

    while (*raw_txt) {
        if (con.rawNewline) {
            if (con.rawNewline == '\n') {
                Con_RawLinefeed();
            } else {
                Con_RawCarriageRet();
            }
            con.rawNewline = 0;
        }
        if (*raw_txt == '\r' || *raw_txt == '\n') {
            if (*raw_txt == '\n') {
                Con_HudChat_CommitRawLine();
            }
            con.rawNewline = *raw_txt;
        } else {
            consoleRawLine_t *rl = &con.raw[con.rawCurrent & CON_RAW_LINES_MASK];
            if (con.rawX < CON_RAW_LINEWIDTH - 1) {
                rl->text[con.rawX++] = *raw_txt;
                rl->text[con.rawX] = '\0';
            }
            if (!con.skipNotify) {
                rl->time_ms = cls.realtime;
                rl->skip_notify = false;
            }
        }
        raw_txt++;
    }
    con.logGeneration++;

    while (*txt) {
        if (con.newline) {
            if (con.newline == '\n') {
                Con_Linefeed();
            } else {
                Con_CarriageRet();
            }
            con.newline = 0;
        }

        // count word length
        for (p = (char *)txt; *p > 32; p++)
            ;
        l = p - txt;

        // word wrap
        if (l < con.linewidth && con.x + l > con.linewidth) {
            Con_Linefeed();
        }

        switch (*txt) {
        case '\r':
        case '\n':
            con.newline = *txt;
            break;
        default:    // display character and advance
            if (con.x >= con.linewidth || con.x >= CON_LINEWIDTH) {
                Con_Linefeed();
            }
            p = con.text[con.current & CON_TOTALLINES_MASK].text;
            p[con.x++] = *txt;
            break;
        }

        txt++;
    }

    // update time for transparent overlay
    if (!con.skipNotify)
        con.times[con.current & CON_TIMES_MASK] = cls.realtime;
}

/*
================
Con_Printf

Print text to graphical console only,
bypassing system console and logfiles
================
*/
void Con_Printf(const char *fmt, ...)
{
    va_list     argptr;
    char        msg[MAXPRINTMSG];

    va_start(argptr, fmt);
    Q_vsnprintf(msg, sizeof(msg), fmt, argptr);
    va_end(argptr);

    Console_RedactValues(msg);
    Con_Print(msg);
}

/*
================
Con_RegisterMedia
================
*/
void Con_RegisterMedia(void)
{
    if (Com_GameIsUfoAI()) {
        con.charsetImage = R_RegisterFont("/fonts/default.tga");
        con.backImage = 0;
        return;
    }

    if (Com_GameUsesQ1Runtime()) {
        con.charsetImage = Q1_GetConcharsFont();
        con.backImage = Q1_GetConbackPic();
        if (!con.charsetImage) {
            con.charsetImage = R_RegisterFont("/fonts/default.tga");
        }
        return;
    }

    if (Com_GameIsHeretic2()) {
        const char *font_name = (!con_font->string[0] || !strcmp(con_font->string, "conchars"))
            ? "misc/conchars" : con_font->string;
        const char *back_name = (!con_background->string[0] || !strcmp(con_background->string, "conback"))
            ? "misc/conback" : con_background->string;
        con.charsetImage = R_RegisterFont(font_name);
        if (!con.charsetImage)
            con.charsetImage = R_RegisterFont("misc/conchars");
        if (!con.charsetImage)
            con.charsetImage = R_RegisterFont("/fonts/default.tga");
        if (!con.charsetImage)
            Com_Error(ERR_FATAL, "%s", Com_GetLastError());
        con.backImage = R_RegisterImage(back_name, IT_PIC, IF_PERMANENT | IF_OPTIONAL);
        if (!con.backImage)
            con.backImage = R_RegisterImage("misc/conback", IT_PIC, IF_PERMANENT | IF_OPTIONAL);
        return;
    }

    if (Com_GameIsDaikatana()) {
        const char *font_name = con_font->string;
        if (!Q_stricmp(font_name, "conchars"))
            font_name = "dkchars";
        con.charsetImage = R_RegisterFont(font_name);
        if (!con.charsetImage)
            con.charsetImage = R_RegisterFont("dkchars");
        if (!con.charsetImage)
            con.charsetImage = R_RegisterFont("/fonts/default.tga");
        if (!con.charsetImage)
            Com_Error(ERR_FATAL, "%s", Com_GetLastError());

        const char *bg_name = con_background->string;
        if (!Q_stricmp(bg_name, "conback"))
            bg_name = "dkqcon";
        con.backImage = R_RegisterImage(bg_name, IT_PIC, IF_PERMANENT | IF_OPTIONAL);
        if (!con.backImage)
            con.backImage = R_RegisterImage("dkqcon", IT_PIC, IF_PERMANENT | IF_OPTIONAL);
        return;
    }

    if (Com_GameIsAnachronox()) {
        con.charsetImage = R_RegisterFont("conchars");
        if (!con.charsetImage) {
            con.charsetImage = R_RegisterFont("/fonts/default.tga");
        }
        con.backImage = R_RegisterImage("graphics/anoxstartup.png", IT_PIC, IF_PERMANENT | IF_OPTIONAL);
        if (!con.backImage) {
            con.backImage = R_RegisterImage("graphics/menu/loading1.tga", IT_PIC, IF_PERMANENT | IF_OPTIONAL);
        }
        return;
    }

    if (Com_GameIsSoF()) {
        con.charsetImage = R_RegisterImage("/pics/console/conchars.m32", IT_FONT, IF_PERMANENT | IF_OPTIONAL);
        if (!con.charsetImage) {
            con.charsetImage = R_RegisterFont("/fonts/default.tga");
        }
        if (!con.charsetImage) {
            Com_Error(ERR_FATAL, "%s", Com_GetLastError());
        }
        con.backImage = R_RegisterImage("console/conback", IT_PIC, IF_PERMANENT | IF_OPTIONAL);
        return;
    }

    con.charsetImage = R_RegisterFont(con_font->string);
    if (!con.charsetImage) {
        if (strcmp(con_font->string, con_font->default_string)) {
            Cvar_Reset(con_font);
            con.charsetImage = R_RegisterFont(con_font->default_string);
        }
        if (!con.charsetImage) {
            con.charsetImage = R_RegisterFont("/fonts/default.tga");
        }
        if (!con.charsetImage) {
            Com_Error(ERR_FATAL, "%s", Com_GetLastError());
        }
    }

    con.backImage = R_RegisterPic(con_background->string);
    if (!con.backImage) {
        if (strcmp(con_background->string, con_background->default_string)) {
            Cvar_Reset(con_background);
            con.backImage = R_RegisterPic(con_background->default_string);
        }
    }
}

/*
==============================================================================

DRAWING

==============================================================================
*/

static int Con_DrawLine(int v, int row, float alpha, bool notify)
{
    const consoleLine_t *line = &con.text[row & CON_TOTALLINES_MASK];
    const char *s = line->text;
    int flags = 0;
    int x = CONCHAR_WIDTH;
    int w = con.linewidth;
    color_t color;

    if (notify) {
        s += line->ts_len;
    } else if (line->ts_len) {
        color = COLOR_SETA_F(con.ts_color, alpha);
        x = R_DrawString(x, v, 0, line->ts_len, s, color, con.charsetImage);
        s += line->ts_len;
        w -= line->ts_len;
    }
    if (w < 1)
        return x;

    switch (line->color) {
    case COLOR_INDEX_ALT:
        if (Com_GameIsHeretic2()) {
            color = COLOR_RGBA(120, 235, 120, 255);
            break;
        }
        flags = UI_ALTCOLOR;
        // fall through
    case COLOR_INDEX_NONE:
        color = COLOR_WHITE;
        break;
    default:
        color = colorTable[line->color & 7];
        break;
    }
    color.a *= alpha;

    return SCR_DrawStringStretch(x, v, 1, flags, w, s, color, con.charsetImage);
}

#define CON_PRESTEP     (CONCHAR_HEIGHT * 3 + CONCHAR_HEIGHT / 4)

/*
================
Con_DrawNotify

Draws the last few lines of output transparently over the game top
================
*/
bool Con_GetChatInputEx(char *out_text, size_t out_size, int *out_cursor, bool *out_is_team)
{
    if (!(cls.key_dest & KEY_MESSAGE) || cls.state != ca_active ||
        (cls.key_dest & (KEY_MENU | KEY_CONSOLE)) || con.currentHeight > 0.0f) {
        if (out_text && out_size)
            out_text[0] = '\0';
        if (out_cursor)
            *out_cursor = 0;
        if (out_is_team)
            *out_is_team = false;
        return false;
    }

    char visible_chat[MAX_FIELD_TEXT];
    Q_strlcpy(visible_chat, con.chatPrompt.inputLine.text, sizeof(visible_chat));
    Console_MaskInput(visible_chat);
    if (out_text && out_size)
        Q_strlcpy(out_text, visible_chat, out_size);
    if (out_cursor)
        *out_cursor = (int)con.chatPrompt.inputLine.cursorPos;
    if (out_is_team)
        *out_is_team = (con.chat == CHAT_TEAM);
    return true;
}

bool Con_GetChatInput(const char **msg, bool *is_team)
{
    static char visible_chat[MAX_FIELD_TEXT];

    if (!(cls.key_dest & KEY_MESSAGE))
        return false;

    Q_strlcpy(visible_chat, con.chatPrompt.inputLine.text, sizeof(visible_chat));
    Console_MaskInput(visible_chat);
    if (msg)
        *msg = visible_chat;
    if (is_team)
        *is_team = (con.chat == CHAT_TEAM);
    return true;
}

static void Con_DrawChatPrompt(int v)
{
    const char *text;
    int skip;

    if (!(cls.key_dest & KEY_MESSAGE))
        return;

    if (CG_DidDrawTextInput() || UI_Modern_HudOwnsChat())
        return;

    if (con.chat == CHAT_TEAM) {
        text = "say_team:";
        skip = 11;
    } else {
        text = "say:";
        skip = 5;
    }

    R_DrawString(CONCHAR_WIDTH, v, 0, MAX_STRING_CHARS, text,
                 COLOR_WHITE, con.charsetImage);
    con.chatPrompt.inputLine.visibleChars = con.linewidth - skip + 1;
    inputField_t visible = con.chatPrompt.inputLine;
    Console_MaskInput(visible.text);
    IF_Draw(&visible, skip * CONCHAR_WIDTH, v,
            UI_DRAWCURSOR, con.charsetImage);
}

static void Con_DrawNotify(void)
{
    int     v;
    int     i, j;
    unsigned    time;
    float   alpha;

    // only draw notify in game
    if (cls.state != ca_active) {
        return;
    }
    if (cls.key_dest & (KEY_MENU | KEY_CONSOLE)) {
        return;
    }
    if (con.currentHeight) {
        return;
    }
    fntech2_hud_clearance_t hud;
    UI_Modern_GetHudClearance(&hud);
    if ((con_noPrint && con_noPrint->integer) || hud.modern_owns_notify) {
        Con_DrawChatPrompt(0);
        return;
    }

    j = con_notifylines->integer;
    if (j > CON_TIMES) {
        j = CON_TIMES;
    }

    v = 0;
    for (i = con.current - j + 1; i <= con.current; i++) {
        if (i < 0)
            continue;
        time = con.times[i & CON_TIMES_MASK];
        if (time == 0)
            continue;
        // alpha fade the last string left on screen
        alpha = SCR_FadeAlpha(time, con_notifytime->integer, 300);
        if (!alpha)
            continue;
        if (v || i != con.current) {
            alpha = 1;  // don't fade
        }

        Con_DrawLine(v, i, alpha, true);

        v += CONCHAR_HEIGHT;
    }

    Con_DrawChatPrompt(v);
}

/*
================
Con_DrawSolidConsole

Draws the console with the solid background
================
*/
static void Con_DrawSolidConsole(void)
{
    int             i, x, y;
    int             rows;
    const char      *text;
    int             row;
    char            buffer[CON_LINEWIDTH];
    int             vislines;
    float           alpha;
    int             widths[2];

    vislines = con.vidHeight * con.currentHeight;
    if (vislines <= 0)
        return;

    if (vislines > con.vidHeight)
        vislines = con.vidHeight;

// setup transparency
    color_t color = COLOR_WHITE;

    const bool flights = Com_GameIsTFOL();
    const color_t flights_orange = COLOR_RGB(255, 138, 0);
    if (flights && !Q_stricmp(con_background->string, "conback")) {
        color.a = (byte)(128 * Cvar_ClampValue(con_alpha, 0, 1));
    } else if (cls.state >= ca_active && !(cls.key_dest & KEY_MENU) && con_alpha->value) {
        alpha = 0.5f + 0.5f * (con.currentHeight / Cvar_ClampValue(con_height, 0.1f, 1.0f));
        color.a *= alpha * Cvar_ClampValue(con_alpha, 0, 1);
    }

// draw the background
    if (cls.state < ca_active || (cls.key_dest & KEY_MENU) || con_alpha->value) {
        if (!Com_GameIsHeretic2() ||
            !H2_CL_DrawBK("book/Back/b_conback8.bk", 0, vislines - con.vidHeight, con.vidWidth, con.vidHeight)) {
            if (con.backImage) {
                R_DrawKeepAspectPic(0, vislines - con.vidHeight,
                                    con.vidWidth, con.vidHeight, color, con.backImage);
            } else {
                R_DrawFill32(0, 0, con.vidWidth, vislines, COLOR_RGBA(12, 18, 16, 224));
            }
        }
    }

    if (flights)
        R_DrawFill32(0, vislines - 1, con.vidWidth, 1, flights_orange);

// draw the text
    y = vislines - CON_PRESTEP;
    rows = y / CONCHAR_HEIGHT + 1;  // rows of text to draw

// draw arrows to show the buffer is backscrolled
    if (con.display != con.current) {
        for (i = 1; i < con.linewidth / 2; i += 4) {
            R_DrawChar(i * CONCHAR_WIDTH, y, 0, '^', COLOR_SETA_U8(COLOR_RED, color.a), con.charsetImage);
        }

        y -= CONCHAR_HEIGHT;
        rows--;
    }

// draw from the bottom up
    row = con.display;
    widths[0] = widths[1] = 0;
    for (i = 0; i < rows; i++) {
        if (row < 0)
            break;
        if (con.current - row > CON_TOTALLINES - 1)
            break;      // past scrollback wrap point

        x = Con_DrawLine(y, row, 1, false);
        if (i < 2) {
            widths[i] = x;
        }

        y -= CONCHAR_HEIGHT;
        row--;
    }

    // draw the download bar
    if (cls.download.current) {
        char pos[16], suf[32];
        int n, j;

        if ((text = strrchr(cls.download.current->path, '/')) != NULL)
            text++;
        else
            text = cls.download.current->path;

        Com_FormatSizeLong(pos, sizeof(pos), cls.download.position);
        n = 4 + Q_scnprintf(suf, sizeof(suf), " %d%% (%s)", cls.download.percent, pos);

        // figure out width
        x = con.linewidth;
        y = x - strlen(text) - n;
        i = x / 3;
        if (strlen(text) > i) {
            y = x - i - n - 3;
            memcpy(buffer, text, i);
            buffer[i] = 0;
            strcat(buffer, "...");
        } else {
            strcpy(buffer, text);
        }
        strcat(buffer, ": ");
        i = strlen(buffer);
        buffer[i++] = '\x80';
        if (y < 0)
            y = 0;
        // where's the dot go?
        n = y * cls.download.percent / 100;
        for (j = 0; j < y; j++) {
            if (j == n) {
                buffer[i++] = '\x83';
            } else {
                buffer[i++] = '\x81';
            }
        }
        buffer[i++] = '\x82';
        buffer[i] = 0;

        Q_strlcat(buffer, suf, sizeof(buffer));

        // draw it
        y = vislines - CON_PRESTEP + CONCHAR_HEIGHT * 2;
        R_DrawString(CONCHAR_WIDTH, y, 0, con.linewidth, buffer, COLOR_WHITE, con.charsetImage);
    } else if (cls.state == ca_loading) {
        // draw loading state
        switch (con.loadstate) {
        case LOAD_MAP:
            text = cl.configstrings[cl.csr.models + 1];
            break;
        case LOAD_MODELS:
            text = "models";
            break;
        case LOAD_IMAGES:
            text = "images";
            break;
        case LOAD_CLIENTS:
            text = "clients";
            break;
        case LOAD_SOUNDS:
            text = "sounds";
            break;
        default:
            text = NULL;
            break;
        }

        if (text) {
            Q_snprintf(buffer, sizeof(buffer), "Loading %s...", text);

            // draw it
            y = vislines - CON_PRESTEP + CONCHAR_HEIGHT * 2;
            R_DrawString(CONCHAR_WIDTH, y, 0, con.linewidth, buffer, COLOR_WHITE, con.charsetImage);
        }
    }

// draw the input prompt, user text, and cursor if desired
    x = 0;
    if (cls.key_dest & KEY_CONSOLE) {
        y = vislines - CON_PRESTEP + CONCHAR_HEIGHT;

        // draw command prompt
        i = con.mode == CON_REMOTE ? '#' : flights ? ']' : 17;
        R_DrawChar(CONCHAR_WIDTH, y, 0, i, flights ? COLOR_WHITE : COLOR_YELLOW, con.charsetImage);

        // draw input line
        inputField_t visible = con.prompt.inputLine;
        Console_MaskInput(visible.text);
        x = IF_Draw(&visible, 2 * CONCHAR_WIDTH, y,
                    UI_DRAWCURSOR, con.charsetImage);
    }

#define APP_VERSION APPLICATION " " VERSION
#define VER_WIDTH ((int)(sizeof(APP_VERSION) * CONCHAR_WIDTH))

    y = vislines - CON_PRESTEP + CONCHAR_HEIGHT;
    row = 0;
    // shift version upwards to prevent overdraw
    if (x > con.vidWidth - VER_WIDTH - CONCHAR_WIDTH) {
        y -= CONCHAR_HEIGHT;
        row++;
    }

// draw clock
    if (con_clock->integer) {
        x = (Com_Time_m(buffer, sizeof(buffer)) + 1) * CONCHAR_WIDTH;
        if (widths[row] + x + CONCHAR_WIDTH <= con.vidWidth) {
            R_DrawString(con.vidWidth - x, y - CONCHAR_HEIGHT, UI_RIGHT,
                         MAX_STRING_CHARS, buffer, COLOR_CYAN, con.charsetImage);
        }
    }

// draw version (0 = hide, 1 = auto [top-right on Q1/Q1RE to avoid conback.lmp baked version overlap], 2 = top-right, 3 = bottom-right)
    int ver_mode = con_version ? con_version->integer : 1;
    if (ver_mode != 0) {
        bool place_top = (ver_mode == 2) || (ver_mode == 1 && (Com_GameIsQ1() || Com_GameIsQW() || Com_GameIsQ1RE() || Com_GameIsHexenWorld()));
        if (place_top) {
            if (vislines >= CONCHAR_HEIGHT * 3 && con.vidWidth >= VER_WIDTH + CONCHAR_WIDTH) {
                R_DrawString(con.vidWidth - VER_WIDTH, CONCHAR_HEIGHT / 2, UI_RIGHT,
                             MAX_STRING_CHARS, APP_VERSION, flights ? flights_orange : COLOR_CYAN, con.charsetImage);
            }
        } else if (!row || widths[0] + VER_WIDTH + CONCHAR_WIDTH <= con.vidWidth) {
            R_DrawString(con.vidWidth - VER_WIDTH, y, UI_RIGHT,
                         MAX_STRING_CHARS, APP_VERSION, flights ? flights_orange : COLOR_CYAN, con.charsetImage);
        }
    }
}

//=============================================================================

static void Con_UpdateSmoothScroll(void)
{
    int max_back = max(0, con.rawCount - 1);
    if (con.scrollBack < 0)
        con.scrollBack = 0;
    if (con.scrollBack > max_back)
        con.scrollBack = max_back;

    if (!con_scrollSmooth || !con_scrollSmooth->integer || cls.frametime <= 0.0f) {
        con.smoothScrollBack = (float)con.scrollBack;
        return;
    }

    float target = (float)con.scrollBack;
    float diff = target - con.smoothScrollBack;
    float adiff = fabsf(diff);
    if (adiff < 0.005f) {
        con.smoothScrollBack = target;
        return;
    }

    float min_speed = con_scrollSmoothSpeed ? Cvar_ClampValue(con_scrollSmoothSpeed, 1.0f, 96.0f) : 24.0f;
    float speed = max(min_speed, adiff * 14.0f);
    float step = speed * cls.frametime;
    if (step >= adiff) {
        con.smoothScrollBack = target;
    } else {
        con.smoothScrollBack += (diff > 0.0f) ? step : -step;
    }
}

/*
==================
Con_RunConsole

Scroll it up or down
==================
*/
void Con_RunConsole(void)
{
    Con_UpdateSmoothScroll();

    if (cls.disable_screen) {
        con.destHeight = con.currentHeight = 0;
        return;
    }

    if (!(cls.key_dest & KEY_MENU) && !Com_GameIsUfoAI()) {
        if (cls.state == ca_disconnected) {
            // draw fullscreen console
            con.destHeight = con.currentHeight = 1;
            return;
        }
        if (cls.state > ca_disconnected && cls.state < ca_active) {
            // draw half-screen console
            con.destHeight = con.currentHeight = 0.5f;
            return;
        }
    }

// decide on the height of the console
    if (cls.key_dest & KEY_CONSOLE) {
        float h = Cvar_ClampValue(con_height, 0.1f, 1.0f);
        if (con.reducedHeight) {
            h = min(h, 0.25f);
            if (h < 0.18f) h = 0.18f;
        }
        con.destHeight = h;
    } else {
        con.destHeight = 0;             // none visible
    }

    if (con_speed->value <= 0) {
        con.currentHeight = con.destHeight;
        return;
    }

    CL_AdvanceValue(&con.currentHeight, con.destHeight, con_speed->value);
}

float Con_VisibleFraction(void)
{
    return con.currentHeight;
}

/*
==================
Con_DrawConsole
==================
*/
void Con_DrawConsole(void)
{
    if (Com_GameIsUfoAI() && !(cls.key_dest & KEY_CONSOLE) && con.currentHeight <= 0.0f) {
        return;
    }
    if (Con_IsRetainedWanted() && UI_Modern_ConsoleDraw(cls.realtime)) {
        if ((cls.key_dest & KEY_MESSAGE) && cls.state == ca_active &&
            !(cls.key_dest & (KEY_MENU | KEY_CONSOLE)) && !con.currentHeight) {
            R_SetScale(con.scale);
            Con_DrawChatPrompt(0);
            R_SetScale(1.0f);
        }
        return;
    }
    R_SetScale(con.scale);
    Con_DrawSolidConsole();
    if (!Com_GameIsUfoAI()) {
        Con_DrawNotify();
    }
    R_SetScale(1.0f);
}

/*
==============================================================================

            RETAINED CONSOLE BRIDGE & EDIT-LINE SELECTION HELPERS

==============================================================================
*/

bool Con_IsRetainedWanted(void)
{
    if (!con.initialized)
        return false;
    if (!con_retained || !con_retained->integer)
        return false;
    return UI_Modern_Enabled();
}

bool Con_WantsPointer(void)
{
    return (cls.key_dest & KEY_CONSOLE) != 0 && Con_IsRetainedWanted() && UI_Modern_ConsoleIsActive();
}

bool Con_HandleEscape(void)
{
    if (Con_IsRetainedWanted() && UI_Modern_ConsoleHandleEscape()) {
        return true;
    }
    return false;
}

void Con_MouseMoveEvent(int x, int y)
{
    if (Con_IsRetainedWanted()) {
        UI_Modern_ConsoleMouseMove(x, y);
    }
}

void Con_MouseLeaveEvent(void)
{
    if (Con_IsRetainedWanted()) {
        UI_Modern_ConsoleMouseLeave();
    }
}

bool Con_MouseButtonEvent(int key, bool down)
{
    if (Con_IsRetainedWanted()) {
        return UI_Modern_ConsoleKeyEvent(key, down);
    }
    return false;
}

static void Con_GetEditSelectionRange(int *out_start, int *out_end)
{
    int cur = (int)con.prompt.inputLine.cursorPos;
    int len = (int)strlen(con.prompt.inputLine.text);
    if (cur > len) cur = len;
    if (con.editSelAnchor < 0 || con.editSelAnchor == cur) {
        *out_start = cur;
        *out_end = cur;
        return;
    }
    int anc = Q_clip(con.editSelAnchor, 0, len);
    *out_start = min(anc, cur);
    *out_end = max(anc, cur);
}

static bool Con_DeleteEditSelection(void)
{
    int s = 0, e = 0;
    Con_GetEditSelectionRange(&s, &e);
    if (s >= e) {
        con.editSelAnchor = -1;
        return false;
    }
    inputField_t *f = &con.prompt.inputLine;
    int len = (int)strlen(f->text);
    memmove(f->text + s, f->text + e, (size_t)(len - e + 1));
    f->cursorPos = (size_t)s;
    con.editSelAnchor = -1;
    Prompt_ClearState(&con.prompt);
    return true;
}

void Con_GetRetainedState(con_retained_state_t *out)
{
    if (!out)
        return;
    memset(out, 0, sizeof(*out));

    int sel_s = 0, sel_e = 0;
    Con_GetEditSelectionRange(&sel_s, &sel_e);

    out->text = con.prompt.inputLine.text;
    out->private_start = Console_PrivateOffset(out->text);
    out->cursor_pos = (int)con.prompt.inputLine.cursorPos;
    out->sel_start = sel_s;
    out->sel_end = sel_e;
    out->overstrike = Key_GetOverstrikeMode();
    out->remote_mode = (con.mode == CON_REMOTE);
    out->open = (cls.key_dest & KEY_CONSOLE) != 0;
    out->current_height = con.currentHeight;
    out->dest_height = con.destHeight;
    out->smooth_display = con.smoothScrollBack;
    out->display_line = con.scrollBack;
    out->total_lines = con.rawCount;
    out->log_generation = con.logGeneration;
    out->alpha = con_alpha ? Cvar_ClampValue(con_alpha, 0.25f, 1.0f) : 0.94f;
    out->show_version = (!con_version || con_version->integer != 0);
    out->no_print = (con_noPrint && con_noPrint->integer != 0);
    out->completion_popup = (!con_completionPopup || con_completionPopup->integer != 0);
    out->command_prefix = cls.state == ca_active && con.mode != CON_REMOTE && con_auto_chat &&
                          (con_auto_chat->integer == CHAT_DEFAULT || con_auto_chat->integer == CHAT_TEAM);
    out->scroll_smooth = (!con_scrollSmooth || con_scrollSmooth->integer != 0);
    out->scroll_smooth_speed = con_scrollSmoothSpeed ? Cvar_ClampValue(con_scrollSmoothSpeed, 1.0f, 96.0f) : 24.0f;
    out->scroll_lines = con_scrollLines ? Cvar_ClampInteger(con_scrollLines, 1, 64) : 6;

    Q_strlcpy(out->version_str, APP_VERSION, sizeof(out->version_str));
    if (con_clock && con_clock->integer) {
        Com_Time_m(out->clock_str, sizeof(out->clock_str));
    }

    if (cls.download.current) {
        char pos[16];
        const char *name = strrchr(cls.download.current->path, '/');
        name = name ? (name + 1) : cls.download.current->path;
        Com_FormatSizeLong(pos, sizeof(pos), cls.download.position);
        out->has_download = true;
        out->download_percent = Q_clip(cls.download.percent, 0, 100);
        Q_snprintf(out->status_line, sizeof(out->status_line), "Downloading %s: %d%% (%s)",
                   name, out->download_percent, pos);
    } else if (cls.state == ca_loading) {
        const char *stage = NULL;
        switch (con.loadstate) {
        case LOAD_MAP:      stage = cl.configstrings[cl.csr.models + 1]; break;
        case LOAD_MODELS:   stage = "models"; break;
        case LOAD_IMAGES:   stage = "images"; break;
        case LOAD_CLIENTS:  stage = "clients"; break;
        case LOAD_SOUNDS:   stage = "sounds"; break;
        default:            break;
        }
        if (stage && stage[0]) {
            Q_snprintf(out->status_line, sizeof(out->status_line), "Loading %s...", stage);
        }
    }
}

int Con_GetRawLineCount(void)
{
    return con.rawCount;
}

bool Con_GetRawLine(int index_from_oldest, con_raw_line_view_t *out)
{
    if (!out || index_from_oldest < 0 || index_from_oldest >= con.rawCount)
        return false;

    int oldest = con.rawCurrent - con.rawCount + 1;
    int idx = (oldest + index_from_oldest) & CON_RAW_LINES_MASK;
    const consoleRawLine_t *rl = &con.raw[idx];
    out->text = rl->text;
    out->timestamp = rl->timestamp;
    out->color = rl->color;
    out->seq = rl->seq;
    out->notify_alpha = 0.0f;
    return true;
}

int Con_GetNotifyLines(con_raw_line_view_t *out, int max_lines)
{
    if (!out || max_lines <= 0)
        return 0;
    if (cls.state != ca_active || (cls.key_dest & (KEY_MENU | KEY_CONSOLE)) || con.currentHeight > 0.0f)
        return 0;
    if (con_noPrint && con_noPrint->integer)
        return 0;

    int limit = con_notifylines ? Q_clip(con_notifylines->integer, 0, min(max_lines, CON_TIMES)) : min(max_lines, 4);
    if (limit <= 0 || con.rawCount <= 0)
        return 0;

    int start = max(0, con.rawCount - limit);
    int emitted = 0;
    for (int i = start; i < con.rawCount && emitted < limit; ++i) {
        int oldest = con.rawCurrent - con.rawCount + 1;
        const consoleRawLine_t *rl = &con.raw[(oldest + i) & CON_RAW_LINES_MASK];
        if (rl->skip_notify || rl->time_ms == 0 || !rl->text[0])
            continue;
        float alpha = SCR_FadeAlpha(rl->time_ms, con_notifytime ? (unsigned)con_notifytime->integer : 3000u, 300u);
        if (alpha <= 0.0f)
            continue;
        if (emitted > 0 || i != con.rawCount - 1)
            alpha = 1.0f;
        out[emitted].text = rl->text;
        out[emitted].timestamp = "";
        out[emitted].color = rl->color;
        out[emitted].seq = rl->seq;
        out[emitted].notify_alpha = alpha;
        emitted++;
    }
    return emitted;
}

static void Con_InteractiveMode(void);

void Con_SetEditState(const char *text, int cursor_pos, int sel_anchor)
{
    inputField_t *f = &con.prompt.inputLine;
    if (text) {
        Q_strlcpy(f->text, text, f->maxChars + 1);
    }
    int len = (int)strlen(f->text);
    int max_cur = max(0, (int)f->maxChars - 1);
    f->cursorPos = (size_t)Q_clip(cursor_pos, 0, min(len, max_cur));
    con.editSelAnchor = (sel_anchor >= 0) ? Q_clip(sel_anchor, 0, len) : -1;
    Prompt_ClearState(&con.prompt);
    Con_InteractiveMode();
}

void Con_ScrollBy(int delta_lines)
{
    /* delta_lines < 0 scrolls up (older); delta_lines > 0 scrolls down (newer) */
    int max_back = max(0, con.rawCount - 1);
    con.scrollBack = Q_clip(con.scrollBack - delta_lines, 0, max_back);
    if (!con_scrollSmooth || !con_scrollSmooth->integer) {
        con.smoothScrollBack = (float)con.scrollBack;
    }

    con.display += delta_lines;
    if (con.display > con.current)
        con.display = con.current;
    Con_CheckTop();
}

void Con_ScrollToFraction(float frac, int visible_rows)
{
    frac = Q_clipf(frac, 0.0f, 1.0f);
    int max_back = max(0, con.rawCount - max(1, visible_rows));
    int back = Q_rint((1.0f - frac) * (float)max_back);
    con.scrollBack = Q_clip(back, 0, max_back);
    con.smoothScrollBack = (float)con.scrollBack;

    int top = max(0, con.current - CON_TOTALLINES + 1);
    con.display = top + Q_rint(frac * (float)(con.current - top));
    if (con.display > con.current)
        con.display = con.current;
    Con_CheckTop();
}

void Con_ScrollToEdge(bool to_bottom)
{
    if (to_bottom) {
        con.scrollBack = 0;
        con.display = con.current;
    } else {
        con.scrollBack = max(0, con.rawCount - 1);
        con.display = 0;
        Con_CheckTop();
    }
    if (!con_scrollSmooth || !con_scrollSmooth->integer) {
        con.smoothScrollBack = (float)con.scrollBack;
    }
}

void Con_ClearLog(void)
{
    Con_Clear_f();
}

void Con_InsertTextAtCaret(const char *text)
{
    if (!text || !*text)
        return;
    Con_DeleteEditSelection();
    while (*text) {
        unsigned char c = (unsigned char)*text++;
        if (c == '\r' || c == '\n' || c == '\t')
            c = ' ';
        if (c >= 32 && c < 127) {
            IF_CharEvent(&con.prompt.inputLine, (int)c);
        }
    }
    Prompt_ClearState(&con.prompt);
    Con_InteractiveMode();
}

void Con_CopyEditSelection(void)
{
    if (!vid || !vid->set_clipboard_data)
        return;
    int s = 0, e = 0;
    Con_GetEditSelectionRange(&s, &e);
    if (s < e) {
        char buf[MAX_FIELD_TEXT];
        int n = min(e - s, (int)sizeof(buf) - 1);
        memcpy(buf, con.prompt.inputLine.text + s, (size_t)n);
        buf[n] = '\0';
        vid->set_clipboard_data(buf);
    } else if (con.prompt.inputLine.text[0]) {
        vid->set_clipboard_data(con.prompt.inputLine.text);
    }
}

void Con_CutEditSelection(void)
{
    int s = 0, e = 0;
    Con_GetEditSelectionRange(&s, &e);
    if (s < e) {
        Con_CopyEditSelection();
        Con_DeleteEditSelection();
        Con_InteractiveMode();
    }
}

void Con_SelectAllEditLine(void)
{
    int len = (int)strlen(con.prompt.inputLine.text);
    if (len > 0) {
        con.editSelAnchor = 0;
        con.prompt.inputLine.cursorPos = (size_t)min(len, (int)con.prompt.inputLine.maxChars - 1);
    } else {
        con.editSelAnchor = -1;
    }
}

void Con_HistoryStep(int dir)
{
    con.editSelAnchor = -1;
    if (dir < 0) {
        Prompt_HistoryUp(&con.prompt);
    } else {
        Prompt_HistoryDown(&con.prompt);
    }
    Con_InteractiveMode();
}


/*
==============================================================================

            LINE TYPING INTO THE CONSOLE AND COMMAND COMPLETION

==============================================================================
*/

static void Con_Say(const char *msg)
{
    CL_ClientCommand(va("say%s \"%s\"", con.chat == CHAT_TEAM ? "_team" : "", msg));
}

// don't close console after connecting
static void Con_InteractiveMode(void)
{
    if (con.mode == CON_POPUP) {
        con.mode = CON_DEFAULT;
    }
}

static void Con_Action(void)
{
    prompt_submission_t submission;
    const char *echo = Prompt_Action(&con.prompt, &submission);

    con.editSelAnchor = -1;
    Con_ScrollToEdge(true);
    Con_InteractiveMode();

    if (!echo) {
        Con_Printf("]\n");
        return;
    }

    // backslash text are commands, else chat
    const char *cmd = submission.text;
    int backslash = cmd[0] == '\\' || cmd[0] == '/';

    if (con.mode == CON_REMOTE) {
        CL_SendRcon(&con.remoteAddress, con.remotePassword, cmd + backslash);
    } else {
        if (!backslash && cls.state == ca_active) {
            if (submission.is_private && (con_auto_chat->integer == CHAT_DEFAULT || con_auto_chat->integer == CHAT_TEAM)) {
                Con_Printf("Private input withheld from chat. Prefix commands with / or \\.\n");
                return;
            }
            switch (con_auto_chat->integer) {
            case CHAT_DEFAULT:
                Cbuf_AddText(&cmd_buffer, "cmd say ");
                break;
            case CHAT_TEAM:
                Cbuf_AddText(&cmd_buffer, "cmd say_team ");
                break;
            }
        }
        Cbuf_AddText(&cmd_buffer, cmd + backslash);
        Cbuf_AddText(&cmd_buffer, "\n");
    }

    Con_Printf("]%s\n", echo);

    if (cls.state == ca_disconnected) {
        // force an update, because the command may take some time
        SCR_UpdateScreen();
    }
}

void Con_SubmitEditLine(void)
{
    Con_Action();
}

static void Con_Paste(char *(*func)(void))
{
    char *cbd, *s;

    Con_InteractiveMode();

    if (!func || !(cbd = func())) {
        return;
    }

    Con_DeleteEditSelection();

    Prompt_ClearState(&con.prompt);
    s = cbd;
    while (*s) {
        unsigned char c = (unsigned char)*s++;
        switch (c) {
        case '\r':
            if (*s == '\n') {
                s++;
                if (*s) {
                    Con_Action();
                }
            } else {
                IF_CharEvent(&con.prompt.inputLine, ' ');
            }
            break;
        case '\n':
            if (*s) {
                Con_Action();
            }
            break;
        case '\t':
            IF_CharEvent(&con.prompt.inputLine, ' ');
            break;
        default:
            if (!Q_isprint(c)) {
                c = '?';
            }
            IF_CharEvent(&con.prompt.inputLine, c);
            break;
        }
    }

    Z_Free(cbd);
}

bool Con_PasteClipboard(void)
{
    if (!vid || !vid->get_clipboard_data)
        return false;
    Con_Paste(vid->get_clipboard_data);
    return true;
}

// console lines are not necessarily NUL-terminated
static void Con_ClearLine(char *buf, int row)
{
    const consoleLine_t *line = &con.text[row & CON_TOTALLINES_MASK];
    const char *s = line->text + line->ts_len;
    int w = con.linewidth - line->ts_len;

    while (w-- > 0 && *s)
        *buf++ = *s++ & 127;
    *buf = 0;
}

static void Con_SearchUp(void)
{
    char buf[CON_LINEWIDTH + 1];
    const char *s = con.prompt.inputLine.text;
    int top = con.current - CON_TOTALLINES + 1;

    if (top < 0)
        top = 0;

    if (!*s)
        return;

    for (int row = con.display - 1; row >= top; row--) {
        Con_ClearLine(buf, row);
        if (Q_stristr(buf, s)) {
            con.display = row;
            con.scrollBack = Q_clip(con.current - row, 0, max(0, con.rawCount - 1));
            con.smoothScrollBack = (float)con.scrollBack;
            break;
        }
    }
}

static void Con_SearchDown(void)
{
    char buf[CON_LINEWIDTH + 1];
    const char *s = con.prompt.inputLine.text;

    if (!*s)
        return;

    for (int row = con.display + 1; row <= con.current; row++) {
        Con_ClearLine(buf, row);
        if (Q_stristr(buf, s)) {
            con.display = row;
            con.scrollBack = Q_clip(con.current - row, 0, max(0, con.rawCount - 1));
            con.smoothScrollBack = (float)con.scrollBack;
            break;
        }
    }
}

/*
====================
Key_Console

Interactive line editing and console scrollback
====================
*/
void Key_Console(int key)
{
    // Give the retained console first chance at completion popup navigation,
    // ghost-text acceptance, and scrollback-selection clipboard copy.
    if (Con_IsRetainedWanted() && UI_Modern_ConsoleKeyEvent(key, true)) {
        return;
    }

    if (key == 'l' && Key_IsDown(K_CTRL)) {
        Con_Clear_f();
        return;
    }

    if (key == 'a' && Key_IsDown(K_CTRL)) {
        Con_SelectAllEditLine();
        return;
    }

    if (key == 'c' && Key_IsDown(K_CTRL)) {
        Con_CopyEditSelection();
        return;
    }

    if (key == 'x' && Key_IsDown(K_CTRL)) {
        Con_CutEditSelection();
        return;
    }

    if (key == 'd' && Key_IsDown(K_CTRL)) {
        con.mode = CON_DEFAULT;
        return;
    }

    if (key == K_ENTER || key == K_KP_ENTER) {
        Con_Action();
        goto scroll;
    }

    if (key == 'v' && Key_IsDown(K_CTRL)) {
        if (vid)
            Con_Paste(vid->get_clipboard_data);
        goto scroll;
    }

    if ((key == K_INS && Key_IsDown(K_SHIFT)) || key == K_MOUSE3) {
        if (vid)
            Con_Paste(vid->get_selection_data);
        goto scroll;
    }

    if (key == K_TAB) {
        con.editSelAnchor = -1;
        if (con_timestamps->integer)
            Con_CheckResize();
        Prompt_CompleteCommand(&con.prompt, true, Key_IsDown(K_SHIFT));
        goto scroll;
    }

    if (key == 'r' && Key_IsDown(K_CTRL)) {
        con.editSelAnchor = -1;
        Prompt_CompleteHistory(&con.prompt, false);
        goto scroll;
    }

    if (key == 's' && Key_IsDown(K_CTRL)) {
        con.editSelAnchor = -1;
        Prompt_CompleteHistory(&con.prompt, true);
        goto scroll;
    }

    if (key == K_UPARROW && Key_IsDown(K_CTRL)) {
        Con_SearchUp();
        return;
    }

    if (key == K_DOWNARROW && Key_IsDown(K_CTRL)) {
        Con_SearchDown();
        return;
    }

    if (key == K_UPARROW || (key == 'p' && Key_IsDown(K_CTRL))) {
        con.editSelAnchor = -1;
        Prompt_HistoryUp(&con.prompt);
        goto scroll;
    }

    if (key == K_DOWNARROW || (key == 'n' && Key_IsDown(K_CTRL))) {
        con.editSelAnchor = -1;
        Prompt_HistoryDown(&con.prompt);
        goto scroll;
    }

    if (key == K_PGUP || key == K_MWHEELUP) {
        int step = con_scrollLines ? Cvar_ClampInteger(con_scrollLines, 1, 64) : 6;
        if (Key_IsDown(K_CTRL))
            step = max(step * 2, 12);
        Con_ScrollBy(-step);
        return;
    }

    if (key == K_PGDN || key == K_MWHEELDOWN) {
        int step = con_scrollLines ? Cvar_ClampInteger(con_scrollLines, 1, 64) : 6;
        if (Key_IsDown(K_CTRL))
            step = max(step * 2, 12);
        Con_ScrollBy(step);
        return;
    }

    if (key == K_HOME && Key_IsDown(K_CTRL)) {
        Con_ScrollToEdge(false);
        return;
    }

    if (key == K_END && Key_IsDown(K_CTRL)) {
        Con_ScrollToEdge(true);
        return;
    }

    // Pressing modifier keys alone must not disturb an active edit-line selection.
    if (key == K_ALT || key == K_LALT || key == K_RALT ||
        key == K_CTRL || key == K_LCTRL || key == K_RCTRL ||
        key == K_SHIFT || key == K_LSHIFT || key == K_RSHIFT) {
        return;
    }

    // Shift-extended edit-line selection (Left, Right, Home, End, Ctrl+Left/Right)
    if (Key_IsDown(K_SHIFT) &&
        (key == K_LEFTARROW || key == K_RIGHTARROW || key == K_HOME || key == K_END)) {
        if (con.editSelAnchor < 0) {
            con.editSelAnchor = (int)con.prompt.inputLine.cursorPos;
        }
        if (IF_KeyEvent(&con.prompt.inputLine, key)) {
            Prompt_ClearState(&con.prompt);
            Con_InteractiveMode();
        }
        goto scroll;
    }

    // Collapse selection on unshifted Left/Right or delete selection on Backspace/Del
    if (con.editSelAnchor >= 0) {
        int sel_s = 0, sel_e = 0;
        Con_GetEditSelectionRange(&sel_s, &sel_e);
        if (sel_s < sel_e) {
            if (key == K_BACKSPACE || key == K_DEL) {
                Con_DeleteEditSelection();
                Con_InteractiveMode();
                goto scroll;
            }
            if (key == K_LEFTARROW && !Key_IsDown(K_CTRL)) {
                con.prompt.inputLine.cursorPos = (size_t)sel_s;
                con.editSelAnchor = -1;
                goto scroll;
            }
            if (key == K_RIGHTARROW && !Key_IsDown(K_CTRL)) {
                con.prompt.inputLine.cursorPos = (size_t)sel_e;
                con.editSelAnchor = -1;
                goto scroll;
            }
        }
        con.editSelAnchor = -1;
    }

    if (IF_KeyEvent(&con.prompt.inputLine, key)) {
        Prompt_ClearState(&con.prompt);
        Con_InteractiveMode();
    }

scroll:
    if (con_scroll->integer & 1) {
        Con_ScrollToEdge(true);
    }
}

void Char_Console(int key)
{
    Con_DeleteEditSelection();
    if (IF_CharEvent(&con.prompt.inputLine, key)) {
        Prompt_ClearState(&con.prompt);
        Con_InteractiveMode();
        if (Con_IsRetainedWanted()) {
            UI_Modern_ConsoleCharEvent(key);
        }
    }
}

/*
====================
Key_Message
====================
*/
void Key_Message(int key)
{
    if (key == 'l' && Key_IsDown(K_CTRL)) {
        IF_Clear(&con.chatPrompt.inputLine);
        return;
    }

    if (key == K_PGUP || key == K_MWHEELUP) {
        Con_HudChat_Scroll(3);
        return;
    }

    if (key == K_PGDN || key == K_MWHEELDOWN) {
        Con_HudChat_Scroll(-3);
        return;
    }

    if (key == K_END && Key_IsDown(K_CTRL)) {
        Con_HudChat_Scroll(INT_MIN);
        return;
    }

    if (key == K_ENTER || key == K_KP_ENTER) {
        prompt_submission_t submission;
        if (Prompt_Action(&con.chatPrompt, &submission)) {
            if (submission.is_private)
                Con_Printf("Private input withheld from chat.\n");
            else
                Con_Say(submission.text);
        }
        Con_HudChat_Scroll(INT_MIN);
        Key_SetDest(cls.key_dest & ~KEY_MESSAGE);
        return;
    }

    if (key == K_ESCAPE) {
        Con_HudChat_Scroll(INT_MIN);
        Key_SetDest(cls.key_dest & ~KEY_MESSAGE);
        IF_Clear(&con.chatPrompt.inputLine);
        return;
    }

    if (key == 'r' && Key_IsDown(K_CTRL)) {
        Prompt_CompleteHistory(&con.chatPrompt, false);
        return;
    }

    if (key == 's' && Key_IsDown(K_CTRL)) {
        Prompt_CompleteHistory(&con.chatPrompt, true);
        return;
    }

    if (key == K_UPARROW || (key == 'p' && Key_IsDown(K_CTRL))) {
        Prompt_HistoryUp(&con.chatPrompt);
        return;
    }

    if (key == K_DOWNARROW || (key == 'n' && Key_IsDown(K_CTRL))) {
        Prompt_HistoryDown(&con.chatPrompt);
        return;
    }

    if (IF_KeyEvent(&con.chatPrompt.inputLine, key)) {
        Prompt_ClearState(&con.chatPrompt);
    }
}

void Char_Message(int key)
{
    IF_CharEvent(&con.chatPrompt.inputLine, key);
}
