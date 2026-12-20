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

#include "client.h"
#include "common/console_privacy.h"
#include "client/input_policy.h"
#include "client/ui_modern.h"
#include "common/game_profile.h"
#include "q1/q1_client.h"
#include "q1/q1_csqc.h"
#include "ufoai/ufoai_bridge.h"

static keywaitcb_t  key_wait_cb;
static void         *key_wait_arg;

static char         *keybindings[K_MAX_KEYS];

// bitmap of keys not passed to interpreter while in console
static byte         consolekeys[K_MAX_KEYS / 8];

// key to map to if shift held down in console (fallback for backends without native text input)
static byte         keyshift[256];

// key down status: if > 1, it is auto-repeating
static byte         keydown[K_MAX_KEYS];

// per-key binding generation counter (invalidates stale queued +/- commands)
static unsigned     key_generations[K_MAX_KEYS];

// number of keys down for BUTTON_ANY
static int          anykeydown;

// bitmap for generating button up commands
static byte         buttondown[K_MAX_KEYS / 8];

static bool         key_overstrike;
static bool         key_suppress_next_char;
static bool         key_insert_commands;
static in_last_input_t key_last_input_device = IN_LAST_INPUT_KBM;

static in_modifier_pair_t   mod_alt;
static in_modifier_pair_t   mod_ctrl;
static in_modifier_pair_t   mod_shift;

static cvar_t       *cl_consoleKeys;
static cvar_t       *in_keyboardDebug;

typedef struct {
    const char  *name;
    int         keynum;
} keyname_t;

#define K(x) { #x, K_##x }

static const keyname_t keynames[] = {
    K(BACKSPACE),
    K(TAB),
    K(ENTER),
    K(PAUSE),
    K(ESCAPE),
    K(SPACE),

    K(UPARROW),
    K(DOWNARROW),
    K(LEFTARROW),
    K(RIGHTARROW),

    K(ALT),
    K(LALT),
    K(RALT),
    K(CTRL),
    K(LCTRL),
    K(RCTRL),
    K(SHIFT),
    K(LSHIFT),
    K(RSHIFT),

    K(F1),
    K(F2),
    K(F3),
    K(F4),
    K(F5),
    K(F6),
    K(F7),
    K(F8),
    K(F9),
    K(F10),
    K(F11),
    K(F12),

    K(INS),
    K(DEL),
    K(PGDN),
    K(PGUP),
    K(HOME),
    K(END),

    K(102ND),

    K(NUMLOCK),
    K(CAPSLOCK),
    K(SCROLLOCK),
    K(LWINKEY),
    K(RWINKEY),
    K(MENU),
    K(PRINTSCREEN),

    K(KP_HOME),
    K(KP_UPARROW),
    K(KP_PGUP),
    K(KP_LEFTARROW),
    K(KP_5),
    K(KP_RIGHTARROW),
    K(KP_END),
    K(KP_DOWNARROW),
    K(KP_PGDN),
    K(KP_ENTER),
    K(KP_INS),
    K(KP_DEL),
    K(KP_SLASH),
    K(KP_MINUS),
    K(KP_PLUS),
    K(KP_MULTIPLY),

    K(MOUSE1),
    K(MOUSE2),
    K(MOUSE3),
    K(MOUSE4),
    K(MOUSE5),
    K(MOUSE6),
    K(MOUSE7),
    K(MOUSE8),
    K(MOUSE9),

    K(MWHEELUP),
    K(MWHEELDOWN),
    K(MWHEELRIGHT),
    K(MWHEELLEFT),

    K(AUX1),
    K(AUX2),
    K(AUX3),
    K(AUX4),
    K(AUX5),
    K(AUX6),
    K(AUX7),
    K(AUX8),
    K(AUX9),
    K(AUX10),
    K(AUX11),
    K(AUX12),
    K(AUX13),
    K(AUX14),
    K(AUX15),
    K(AUX16),

    K(JOY1),
    K(JOY2),
    K(JOY3),
    K(JOY4),
    K(JOY5),
    K(JOY6),
    K(JOY7),
    K(JOY8),
    K(JOY9),
    K(JOY10),
    K(JOY11),
    K(JOY12),
    K(JOY13),
    K(JOY14),
    K(JOY15),
    K(JOY16),
    K(JOY17),
    K(JOY18),
    K(JOY19),
    K(JOY20),
    K(JOY21),
    K(JOY22),
    K(JOY23),
    K(JOY24),
    K(JOY25),
    K(JOY26),
    K(JOY27),
    K(JOY28),
    K(JOY29),
    K(JOY30),
    K(JOY31),
    K(JOY32),

    K(PAD0_SOUTH),
    K(PAD0_EAST),
    K(PAD0_WEST),
    K(PAD0_NORTH),
    K(PAD0_BACK),
    K(PAD0_GUIDE),
    K(PAD0_START),
    K(PAD0_LEFTSTICK_CLICK),
    K(PAD0_RIGHTSTICK_CLICK),
    K(PAD0_LEFTSHOULDER),
    K(PAD0_RIGHTSHOULDER),
    K(PAD0_DPAD_UP),
    K(PAD0_DPAD_DOWN),
    K(PAD0_DPAD_LEFT),
    K(PAD0_DPAD_RIGHT),
    K(PAD0_LEFTTRIGGER),
    K(PAD0_RIGHTTRIGGER),
    K(PAD0_LEFTSTICK_UP),
    K(PAD0_LEFTSTICK_DOWN),
    K(PAD0_LEFTSTICK_LEFT),
    K(PAD0_LEFTSTICK_RIGHT),
    K(PAD0_RIGHTSTICK_UP),
    K(PAD0_RIGHTSTICK_DOWN),
    K(PAD0_RIGHTSTICK_LEFT),
    K(PAD0_RIGHTSTICK_RIGHT),
    K(PAD0_MISC1),
    K(PAD0_PADDLE1),
    K(PAD0_PADDLE2),
    K(PAD0_PADDLE3),
    K(PAD0_PADDLE4),
    K(PAD0_TOUCHPAD),

    // Friendly Xbox/SDL aliases resolved by Key_StringToKeynum
    {"PAD0_A", K_PAD0_SOUTH},
    {"PAD0_B", K_PAD0_EAST},
    {"PAD0_X", K_PAD0_WEST},
    {"PAD0_Y", K_PAD0_NORTH},

    // Retail Quake II Rerelease (KEX default.cfg) gamepad key aliases
    {"A_BUTTON", K_PAD0_SOUTH},
    {"B_BUTTON", K_PAD0_EAST},
    {"X_BUTTON", K_PAD0_WEST},
    {"Y_BUTTON", K_PAD0_NORTH},
    {"BACK_BUTTON", K_PAD0_BACK},
    {"START_BUTTON", K_PAD0_START},
    {"LEFT_STICK", K_PAD0_LEFTSTICK_CLICK},
    {"RIGHT_STICK", K_PAD0_RIGHTSTICK_CLICK},
    {"LEFT_SHOULDER", K_PAD0_LEFTSHOULDER},
    {"RIGHT_SHOULDER", K_PAD0_RIGHTSHOULDER},
    {"LEFT_TRIGGER", K_PAD0_LEFTTRIGGER},
    {"RIGHT_TRIGGER", K_PAD0_RIGHTTRIGGER},
    {"DPAD_UP", K_PAD0_DPAD_UP},
    {"DPAD_DOWN", K_PAD0_DPAD_DOWN},
    {"DPAD_LEFT", K_PAD0_DPAD_LEFT},
    {"DPAD_RIGHT", K_PAD0_DPAD_RIGHT},

    // Kingpin: Life of Crime default.cfg arrow key aliases
    {"U_ARROW", K_UPARROW},
    {"D_ARROW", K_DOWNARROW},
    {"L_ARROW", K_LEFTARROW},
    {"R_ARROW", K_RIGHTARROW},
    {"ESC", K_ESCAPE},

    {"SEMICOLON", ';'}, // because a raw semicolon separates commands
    {"CAPS", K_CAPSLOCK}, // Soldier of Fortune configs/default_keys.cfg alias

    {NULL, 0}
};

#undef K

//============================================================================

void Key_SetLastInputDevice(in_last_input_t kind)
{
    key_last_input_device = kind;
}

in_last_input_t Key_GetLastInputDevice(void)
{
    return key_last_input_device;
}

/*
===================
Key_GetOverstrikeMode
===================
*/
bool Key_GetOverstrikeMode(void)
{
    return key_overstrike;
}

/*
===================
Key_SetOverstrikeMode
===================
*/
void Key_SetOverstrikeMode(bool overstrike)
{
    key_overstrike = overstrike;
}

/*
===================
Key_GetDest
===================
*/
keydest_t Key_GetDest(void)
{
    return cls.key_dest;
}

bool Key_WantsTextInput(void)
{
    if (key_wait_cb)
        return false;

    if (Com_GameIsUfoAI())
        return true;

    return (cls.key_dest & (KEY_CONSOLE | KEY_MESSAGE | KEY_MENU)) != 0;
}

unsigned Key_GetBindingGeneration(int key)
{
    if (key < 0 || key >= K_MAX_KEYS)
        return 0;
    return key_generations[key];
}

void Key_AdvanceBindingGeneration(int key)
{
    if (key < 0 || key >= K_MAX_KEYS)
        return;

    key_generations[key]++;
    if (key_generations[key] == 0)
        key_generations[key] = 1;
}

void Key_AdvanceAllBindingGenerations(void)
{
    for (int i = 0; i < K_MAX_KEYS; i++)
        Key_AdvanceBindingGeneration(i);
}

/*
===================
Key_SetDest
===================
*/
void Key_SetDest(keydest_t dest)
{
    int diff;

// if not connected, console or menu should be up (UFO:AI manages its own menu/client state)
    if (cls.state < ca_active && !(dest & (KEY_MENU | KEY_CONSOLE)) && !Com_GameIsUfoAI()) {
        dest |= KEY_CONSOLE;
    }

    diff = cls.key_dest ^ dest;
    cls.key_dest = dest;

// activate or deactivate mouse and text input
    if (diff & (KEY_CONSOLE | KEY_MENU | KEY_MESSAGE)) {
        IN_Activate();
        if (diff & (KEY_CONSOLE | KEY_MENU)) {
            CL_CheckForPause();
        }
    }

    if (dest == KEY_GAME) {
        anykeydown = 0;
    }
}

/*
===================
Key_IsDown

Returns key down status: if > 1, it is auto-repeating
===================
*/
int Key_IsDown(int key)
{
    if (key < 0 || key >= K_MAX_KEYS) {
        return 0;
    }

    return keydown[key];
}

/*
===================
Key_AnyKeyDown

Returns total number of keys down.
===================
*/
int Key_AnyKeyDown(void)
{
    return anykeydown;
}

/*
===================
Key_StringToKeynum

Returns a key number to be used to index keybindings[] by looking at
the given string.  Single ascii characters return themselves, while
the K_* names are matched up.
===================
*/
int Key_StringToKeynum(const char *str)
{
    const keyname_t *kn;

    if (!str || !str[0])
        return -1;
    if (!str[1])
        return Q_tolower((unsigned char)str[0]);

    // Hex keynum notation (e.g. 0x7e / 0x60 for cl_consoleKeys)
    if (str[0] == '0' && (str[1] == 'x' || str[1] == 'X') && str[2]) {
        unsigned val = 0;
        const char *p = str + 2;
        bool ok = true;
        while (*p) {
            unsigned digit;
            if (*p >= '0' && *p <= '9')
                digit = (unsigned)(*p - '0');
            else if (*p >= 'a' && *p <= 'f')
                digit = (unsigned)(*p - 'a' + 10);
            else if (*p >= 'A' && *p <= 'F')
                digit = (unsigned)(*p - 'A' + 10);
            else {
                ok = false;
                break;
            }
            if (val > ((unsigned)(K_MAX_KEYS - 1) >> 4)) {
                ok = false;
                break;
            }
            val = (val << 4) | digit;
            p++;
        }
        if (ok && val > 0 && val < K_MAX_KEYS)
            return (int)val;
    }

    for (kn = keynames; kn->name; kn++) {
        if (!Q_stricmp(str, kn->name))
            return kn->keynum;
    }
    return -1;
}

/*
===================
Key_KeynumToString

Returns a string (either a single ascii char, or a K_* name) for the
given keynum.
FIXME: handle quote special (general escape sequence?)
===================
*/
const char *Key_KeynumToString(int keynum)
{
    const keyname_t *kn;
    static char tinystr[2];

    if (keynum == -1)
        return "<KEY NOT FOUND>";

    if (keynum > 32 && keynum < 127 && keynum != ';' && keynum != '"') {
        // printable ascii
        tinystr[0] = keynum;
        tinystr[1] = 0;
        return tinystr;
    }

    for (kn = keynames; kn->name; kn++)
        if (keynum == kn->keynum)
            return kn->name;

    return "<UNKNOWN KEYNUM>";
}

/*
===================
Key_SetBinding

Returns the name of the first key found.
===================
*/
const char *Key_GetBinding(const char *binding)
{
    int key;

    for (key = 0; key < K_MAX_KEYS; key++) {
        if (keybindings[key]) {
            if (!Q_stricmp(keybindings[key], binding)) {
                return Key_KeynumToString(key);
            }
        }
    }

    return "";
}

/*
===================
Key_EnumBindings
===================
*/
int Key_EnumBindings(int key, const char *binding)
{
    if (key < 0) {
        key = 0;
    }
    for (; key < K_MAX_KEYS; key++) {
        if (keybindings[key]) {
            if (!Q_stricmp(keybindings[key], binding)) {
                return key;
            }
        }
    }

    return -1;
}

/*
===================
Key_SetBinding
===================
*/
void Key_SetBinding(int keynum, const char *binding)
{
    if (keynum < 0 || keynum >= K_MAX_KEYS)
        return;

    // If rebinding a key currently holding a +command, release its action
    // synchronously and bump generation so queued commands cannot stick.
    if (Q_IsBitSet(buttondown, keynum)) {
        Q_ClearBit(buttondown, keynum);
        CL_RemoveKeyCommandInputSource(keynum);
    }
    Key_AdvanceBindingGeneration(keynum);

// free old binding
    Z_Free(keybindings[keynum]);

// allocate memory for new binding
    keybindings[keynum] = Z_CopyString(binding);
}

const char *Key_GetBindingForKey(int keynum)
{
    if (keynum < 0 || keynum >= K_MAX_KEYS)
        return NULL;
    return keybindings[keynum];
}

void Key_ApplyDefaultUtilityBinds(void)
{
    if (!keybindings[K_F6] || !keybindings[K_F6][0])
        Key_SetBinding(K_F6, "quicksave");
    if (!keybindings[K_F9] || !keybindings[K_F9][0])
        Key_SetBinding(K_F9, "quickload");
}

static void Key_Name_g(genctx_t *ctx)
{
    const keyname_t *k;

    ctx->ignorecase = true;
    for (k = keynames; k->name; k++)
        Prompt_AddMatch(ctx, k->name);
}

static void Key_Bound_g(genctx_t *ctx)
{
    int i;

    ctx->ignorecase = true;
    for (i = 0; i < K_MAX_KEYS; i++)
        if (keybindings[i])
            Prompt_AddMatch(ctx, Key_KeynumToString(i));
}

static void Key_Bind_c(genctx_t *ctx, int argnum)
{
    if (argnum == 1) {
        Key_Name_g(ctx);
    } else {
        Com_Generic_c(ctx, argnum - 2);
    }
}

static void Key_Unbind_c(genctx_t *ctx, int argnum)
{
    if (argnum == 1) {
        Key_Bound_g(ctx);
    }
}

/*
===================
Key_Unbind_f
===================
*/
static void Key_Unbind_f(void)
{
    int     b;

    if (Cmd_Argc() != 2) {
        Com_Printf("unbind <key> : remove commands from a key\n");
        return;
    }

    b = Key_StringToKeynum(Cmd_Argv(1));
    if (b == -1) {
        Com_Printf("\"%s\" isn't a valid key\n", Cmd_Argv(1));
        return;
    }

    Key_SetBinding(b, NULL);
}

/*
===================
Key_Unbindall_f
===================
*/
static void Key_Unbindall_f(void)
{
    int     i;

    for (i = 0; i < K_MAX_KEYS; i++)
        if (keybindings[i])
            Key_SetBinding(i, NULL);
}


/*
===================
Key_Bind_f
===================
*/
static void Key_Bind_f(void)
{
    int c, b;

    c = Cmd_Argc();

    if (c < 2) {
        Com_Printf("bind <key> [command] : attach a command to a key\n");
        return;
    }
    b = Key_StringToKeynum(Cmd_Argv(1));
    if (b == -1) {
        Com_Printf("\"%s\" isn't a valid key\n", Cmd_Argv(1));
        return;
    }

    if (c == 2) {
        if (keybindings[b])
            Com_Printf("\"%s\" = \"%s\"\n", Cmd_Argv(1), Console_PublicCommand(keybindings[b]));
        else
            Com_Printf("\"%s\" is not bound\n", Cmd_Argv(1));
        return;
    }

// copy the rest of the command line
    Key_SetBinding(b, Cmd_ArgsFrom(2));
}

/*
============
Key_WriteBindings

Writes lines containing "bind key value"
============
*/
void Key_WriteBindings(qhandle_t f)
{
    int     i;

    for (i = 0; i < K_MAX_KEYS; i++) {
        if (keybindings[i] && keybindings[i][0]) {
            FS_FPrintf(f, "bind %s \"%s\"\n", Key_KeynumToString(i),
                       keybindings[i]);
        }
    }
}


/*
============
Key_Bindlist_f

============
*/
static void Key_Bindlist_f(void)
{
    int     i;

    for (i = 0; i < K_MAX_KEYS; i++) {
        if (keybindings[i] && keybindings[i][0]) {
            Com_Printf("%s \"%s\"\n", Key_KeynumToString(i),
                       Console_PublicCommand(keybindings[i]));
        }
    }
}

static const cmdreg_t c_keys[] = {
    { "bind", Key_Bind_f, Key_Bind_c },
    { "unbind", Key_Unbind_f, Key_Unbind_c },
    { "unbindkey", Key_Unbind_f, Key_Unbind_c },
    { "unbindall", Key_Unbindall_f },
    { "bindlist", Key_Bindlist_f },

    { NULL }
};

/*
===================
Key_Init
===================
*/
void Key_Init(void)
{
    int     i;

//
// init ascii characters in console mode
//
    for (i = K_ASCIIFIRST; i <= K_ASCIILAST; i++)
        Q_SetBit(consolekeys, i);

#define K(x) \
    Q_SetBit(consolekeys, K_##x)

    K(BACKSPACE);
    K(TAB);
    K(ENTER);

    K(UPARROW);
    K(DOWNARROW);
    K(LEFTARROW);
    K(RIGHTARROW);

    K(ALT);
    K(LALT);
    K(RALT);
    K(CTRL);
    K(LCTRL);
    K(RCTRL);
    K(SHIFT);
    K(LSHIFT);
    K(RSHIFT);

    K(INS);
    K(DEL);
    K(PGDN);
    K(PGUP);
    K(HOME);
    K(END);

    K(KP_HOME);
    K(KP_UPARROW);
    K(KP_PGUP);
    K(KP_LEFTARROW);
    K(KP_5);
    K(KP_RIGHTARROW);
    K(KP_END);
    K(KP_DOWNARROW);
    K(KP_PGDN);
    K(KP_ENTER);
    K(KP_INS);
    K(KP_DEL);
    K(KP_SLASH);
    K(KP_MINUS);
    K(KP_PLUS);
    K(KP_MULTIPLY);

    K(MOUSE3);

    K(MWHEELUP);
    K(MWHEELDOWN);

#undef K

//
// init ascii keyshift characters
//
    for (i = 0; i < 256; i++)
        keyshift[i] = i;
    for (i = 'a'; i <= 'z'; i++)
        keyshift[i] = i - 'a' + 'A';

    keyshift['1'] = '!';
    keyshift['2'] = '@';
    keyshift['3'] = '#';
    keyshift['4'] = '$';
    keyshift['5'] = '%';
    keyshift['6'] = '^';
    keyshift['7'] = '&';
    keyshift['8'] = '*';
    keyshift['9'] = '(';
    keyshift['0'] = ')';
    keyshift['-'] = '_';
    keyshift['='] = '+';
    keyshift[','] = '<';
    keyshift['.'] = '>';
    keyshift['/'] = '?';
    keyshift[';'] = ':';
    keyshift['\''] = '"';
    keyshift['['] = '{';
    keyshift[']'] = '}';
    keyshift['`'] = '~';
    keyshift['\\'] = '|';

//
// initialize per-key binding generations
//
    for (i = 0; i < K_MAX_KEYS; i++)
        key_generations[i] = 1;

    IN_ModifierPair_Reset(&mod_alt);
    IN_ModifierPair_Reset(&mod_ctrl);
    IN_ModifierPair_Reset(&mod_shift);

//
// register our cvars and functions
//
    cl_consoleKeys = Cvar_Get("cl_consoleKeys", "~ ` 0x7e 0x60", CVAR_ARCHIVE);
    in_keyboardDebug = Cvar_Get("in_keyboardDebug", "0", 0);

    Cmd_Register(c_keys);
}

static bool Key_IsConsoleToggleKey(unsigned key)
{
    const char *keys = (cl_consoleKeys && cl_consoleKeys->string[0])
        ? cl_consoleKeys->string
        : "~ ` 0x7e 0x60";

    const char *p = keys;
    while (*p) {
        char token[64];
        size_t len = 0;

        while (*p && (*p == ' ' || *p == '\t'))
            p++;
        if (!*p)
            break;

        while (*p && *p != ' ' && *p != '\t') {
            if (len + 1 < sizeof(token))
                token[len++] = *p;
            p++;
        }
        token[len] = '\0';

        int parsed = Key_StringToKeynum(token);
        if (parsed > 0 && (unsigned)parsed == key) {
            // Preserve Shift+` / Shift+~ for typing literal tilde inside console/chat;
            // outside console/chat, Shift+` opens the console at reduced height.
            if ((key == '`' || key == '~') && Key_IsDown(K_SHIFT) &&
                (cls.key_dest & (KEY_CONSOLE | KEY_MESSAGE)))
                return false;
            return true;
        }
    }

    return false;
}

static void Key_EnqueueButtonCommand(const char *kb, unsigned key, bool down, unsigned time)
{
    char cmd[MAX_STRING_CHARS];
    unsigned gen = key_generations[key];
    bool simple = (strchr(kb, ';') == NULL);

    if (down) {
        if (simple) {
            Q_snprintf(cmd, sizeof(cmd), "%s %u %u %s%u\n",
                       kb, key, time, IN_COMMAND_GEN_PREFIX, gen);
        } else {
            Q_snprintf(cmd, sizeof(cmd), "%s %u %u\n", kb, key, time);
        }
    } else {
        if (simple) {
            Q_snprintf(cmd, sizeof(cmd), "-%s %u %u %s%u\n",
                       kb + 1, key, time, IN_COMMAND_GEN_PREFIX, gen);
        } else {
            Q_snprintf(cmd, sizeof(cmd), "-%s %u %u\n", kb + 1, key, time);
        }
    }

    bool queued = key_insert_commands
        ? Cbuf_InsertInputText(&cmd_buffer, cmd)
        : Cbuf_AddInputText(&cmd_buffer, cmd);
    if (!queued) {
        // If even reserved headroom is exhausted on key-up, clear synchronously
        // so the bound action can never stick.
        if (!down)
            CL_RemoveKeyCommandInputSource((int)key);
    }
}

/*
===================
Key_CharEvent

Delivers layout-aware printable text input from native platform backends
(Win32 WM_CHAR/WM_UNICHAR, SDL3 SDL_EVENT_TEXT_INPUT) or synthetic probes.
===================
*/
void Key_CharEvent(int key)
{
    if (key_suppress_next_char) {
        key_suppress_next_char = false;
        return;
    }

    if (in_keyboardDebug && in_keyboardDebug->integer && !(cls.key_dest & (KEY_CONSOLE | KEY_MESSAGE))) {
        Com_Printf("Key_CharEvent: U+%04X ('%c') dest=%u\n",
                   (unsigned)key,
                   (key >= 32 && key < 127) ? (char)key : '?',
                   (unsigned)cls.key_dest);
    }

    if (Com_GameIsUfoAI() && !(cls.key_dest & KEY_CONSOLE)) {
        if (key >= 32) {
            UFOAI_CharEvent(key);
        }
        return;
    }

    bool allow_unicode = ((cls.key_dest & KEY_MENU) && UI_Modern_IsActive());
    if (key < 32 || (!allow_unicode && key >= 127))
        return;

    if (cls.key_dest & KEY_CONSOLE) {
        Char_Console(key);
    } else if (cls.key_dest & KEY_MENU) {
        UI_CharEvent(key);
    } else if (cls.key_dest & KEY_MESSAGE) {
        Char_Message(key);
    }
}

/*
===================
Key_Event

Called by the system between frames for both key up and key down events
Should NOT be called during an interrupt!
===================
*/
void Key_Event(unsigned key, bool down, unsigned time)
{
    char    *kb;

    if (key >= K_MAX_KEYS) {
        Com_DPrintf("%s: out-of-range key %u\n", __func__, key);
        return;
    }

    Com_DDDPrintf("%u: %c%s\n", time,
                  down ? '+' : '-', Key_KeynumToString(key));

    if (in_keyboardDebug && in_keyboardDebug->integer && !(cls.key_dest & (KEY_CONSOLE | KEY_MESSAGE))) {
        Com_Printf("Key_Event: key=%u (%s) %s time=%u dest=%u\n",
                   key, Key_KeynumToString(key),
                   down ? "DOWN" : "UP", time, (unsigned)cls.key_dest);
    }

    // hack for menu key binding
    if (key_wait_cb && down && !key_wait_cb(key_wait_arg, key)) {
        return;
    }

    // Ignore duplicate key-up events so anykeydown cannot underflow or drift.
    if (!down && !keydown[key] && !Q_IsBitSet(buttondown, key)) {
        return;
    }

    bool was_down = (keydown[key] != 0);

    // update key down and auto-repeat status
    if (down) {
        if (keydown[key] < 255)
            keydown[key]++;
    } else {
        keydown[key] = 0;
    }

    // Track last active input device family (controller vs touch vs KB/M)
    if (down) {
        if ((key >= K_PAD0_FIRST && key <= K_PAD0_LAST) ||
            (key >= K_JOYFIRST && key <= K_JOYLAST)) {
            key_last_input_device = IN_LAST_INPUT_CONTROLLER;
        } else if (key < K_MOUSEFIRST) {
            key_last_input_device = IN_LAST_INPUT_KBM;
        }
    }

    // console key is configured by cl_consoleKeys so it cannot be accidentally lost
    if (Key_IsConsoleToggleKey(key)) {
        if (keydown[key] == 1) {
            key_suppress_next_char = true;
            if (Key_IsDown(K_SHIFT) && !(cls.key_dest & KEY_CONSOLE)) {
                Con_ToggleConsoleReduced_f();
            } else {
                Con_ToggleConsole_f();
            }
        }
        return;
    }

    if (down) {
        key_suppress_next_char = false;
    }

    // Alt+Enter is hardcoded for all systems
    if (Key_IsDown(K_ALT) && key == K_ENTER) {
        if (keydown[key] == 1) {
            VID_ToggleFullscreen();
        }
        return;
    }

    // F11 toggles fullscreen when not explicitly bound by the player
    if (key == K_F11 && !Key_IsDown(K_ALT) && !Key_IsDown(K_CTRL) &&
        !Key_IsDown(K_SHIFT) && !keybindings[K_F11]) {
        if (keydown[key] == 1) {
            VID_ToggleFullscreen();
        }
        return;
    }

    // Route keyboard, mouse button, and wheel input to UFO:AI when console is closed
    if (Com_GameIsUfoAI() && !(cls.key_dest & KEY_CONSOLE)) {
        if (key == K_MWHEELUP) {
            if (down) UFOAI_MouseWheel(0, 1);
            return;
        }
        if (key == K_MWHEELDOWN) {
            if (down) UFOAI_MouseWheel(0, -1);
            return;
        }
        if (key == K_MWHEELRIGHT) {
            if (down) UFOAI_MouseWheel(1, 0);
            return;
        }
        if (key == K_MWHEELLEFT) {
            if (down) UFOAI_MouseWheel(-1, 0);
            return;
        }
        UFOAI_KeyEvent((int)key, down, time);
        return;
    }

    // menu key is hardcoded, so the user can never unbind it
    if (key == K_ESCAPE) {
        if (!down) {
            return;
        }

        if (cls.key_dest == KEY_GAME &&
            (CL_GetLayoutFlags(&cl.frame.ps) & (LAYOUTS_LAYOUT | LAYOUTS_INVENTORY | LAYOUTS_HELP)) &&
            !cls.demo.playback) {
            if (keydown[key] == 2) {
                // force main menu if escape is held
                UI_OpenMenu(UIMENU_GAME);
            } else if (keydown[key] == 1) {
                // put away help computer / inventory
                CL_ClientCommand("putaway");
            }
            return;
        }

        // ignore autorepeats
        if (keydown[key] > 1) {
            return;
        }

        // Shift+Esc toggles the console on any keyboard layout
        if (Key_IsDown(K_SHIFT)) {
            key_suppress_next_char = true;
            Con_ToggleConsole_f();
            return;
        }

        if (cls.key_dest & KEY_CONSOLE) {
            if (Con_HandleEscape()) {
                return;
            }
            if (cls.state < ca_active && !(cls.key_dest & KEY_MENU) && !Com_GameIsUfoAI()) {
                UI_OpenMenu(UIMENU_MAIN);
            } else {
                Con_Close(true);
            }
        } else if (cls.key_dest & KEY_MENU) {
            UI_KeyEvent(key, down);
        } else if (cls.key_dest & KEY_MESSAGE) {
            Key_Message(key);
        } else if (cls.state >= ca_active) {
            UI_OpenMenu(UIMENU_GAME);
        } else {
            UI_OpenMenu(UIMENU_MAIN);
        }
        return;
    }

    // If cl_loadpaused 2 is waiting for a keypress after save load, any non-escape /
    // non-console / non-modifier press resumes gameplay without firing a stray action.
    if (cls.key_dest == KEY_GAME && CL_TryDismissLoadPause((int)key, down)) {
        return;
    }

    // Forward gameplay key/button transitions to active Q1 CSQC_InputEvent()
    if (Com_GameIsQ1() && cls.key_dest == KEY_GAME && Q1_CSQC_IsActive()) {
        int ch = (key >= 32 && key < 127) ? (int)key : 0;
        if (Q1_CSQC_InputEvent(down ? Q1_IE_KEYDOWN : Q1_IE_KEYUP,
                               (float)key, (float)ch, 0)) {
            return;
        }
    }

    // track if any key is down for BUTTON_ANY
    if (down) {
        if (!was_down)
            anykeydown++;
    } else if (was_down) {
        anykeydown--;
        if (anykeydown < 0)
            anykeydown = 0;
    }

    // hack for demo freelook in windowed mode
    if (cls.key_dest == KEY_GAME && cls.demo.playback && key == K_SHIFT && keydown[key] <= 1) {
        IN_Activate();
    }

    // interactive demo scrubber & transport controls on scr_demobar (Q1 & Q2; #95)
    {
        const bool in_demo = cls.demo.playback ||
                             (Com_GameUsesQ1Runtime() && Q1_CL_IsDemoPlayback())
#if USE_MVD_CLIENT
                             || (sv_running->integer == ss_broadcast)
#endif
            ;
        if (cls.key_dest == KEY_GAME && in_demo) {
            if ((key == K_MOUSE1 || key == K_MWHEELUP || key == K_MWHEELDOWN) &&
                SCR_DemoBar_KeyEvent(key, down)) {
                return;
            }
            if (down && keydown[key] <= 1 && !keybindings[key] &&
                SCR_DemoBar_HandleShortcutKey(key)) {
                return;
            }
        }
    }

    // While the console is active, allow explicit toggleConsole bindings (e.g.
    // controller View button) to toggle it closed, then route OSK & retained
    // console pointer/gamepad inputs before gameplay bindings.
    if (cls.key_dest & KEY_CONSOLE) {
        if (!down && Q_IsBitSet(buttondown, key)) {
            kb = keybindings[key];
            if (kb && kb[0] == '+') {
                Key_EnqueueButtonCommand(kb, key, false, time);
            }
            Q_ClearBit(buttondown, key);
            return;
        }

        if (down && keydown[key] == 1 && keybindings[key] &&
            !Q_stricmp(keybindings[key], "toggleconsole")) {
            Con_ToggleConsole_f();
            return;
        }

        if (UI_Modern_OskServingConsole() && UI_Modern_OskKeyEvent((int)key, down)) {
            return;
        }

        if (Con_WantsPointer()) {
            if (key == K_MOUSE1 || key == K_MOUSE2 || key == K_MOUSE3 ||
                key == K_MWHEELUP || key == K_MWHEELDOWN) {
                Con_MouseButtonEvent((int)key, down);
                return;
            }
            if ((key >= K_PAD0_FIRST && key <= K_PAD0_LAST) ||
                (key >= K_JOYFIRST && key <= K_JOYLAST)) {
                UI_Modern_ConsoleKeyEvent((int)key, down);
                return;
            }
        }
    }

//
// if not a consolekey, send to the interpreter no matter what mode is
//
    if ((cls.key_dest == KEY_GAME) ||
        ((cls.key_dest & KEY_CONSOLE) && !Q_IsBitSet(consolekeys, key)) ||
        ((cls.key_dest & KEY_MENU) && (key >= K_F1 && key <= K_F12)) ||
        (!down && Q_IsBitSet(buttondown, key))) {
//
// Key up events only generate commands if the game key binding is a button
// command (leading + sign). These will occur even in console mode, to keep the
// character from continuing an action started before a console switch. Button
// commands include the keynum, timestamp, and generation tag so stale queued
// events cannot stick actions across focus loss or rebinds.
//
        if (!down) {
            kb = keybindings[key];
            if (kb && kb[0] == '+') {
                Key_EnqueueButtonCommand(kb, key, false, time);
            }
            Q_ClearBit(buttondown, key);
            return;
        }

        // ignore autorepeats
        if (keydown[key] > 1) {
            return;
        }

        // generate button up command when released
        Q_SetBit(buttondown, key);

        kb = keybindings[key];
        if (kb) {
            if (kb[0] == '+') {
                Key_EnqueueButtonCommand(kb, key, true, time);

                // skip the rest of the cinematic
                if (cls.state == ca_cinematic) {
                    SCR_FinishCinematic();
                }
            } else {
                Cbuf_AddText(&cmd_buffer, kb);
                Cbuf_AddText(&cmd_buffer, "\n");
            }
        }
        return;
    }

    if (!down) {
        if (cls.key_dest & KEY_MENU)
            UI_KeyEvent(key, down);
        return;     // other subsystems only care about key down events
    }

    if (cls.key_dest & KEY_CONSOLE) {
        Key_Console(key);
    } else if (cls.key_dest & KEY_MENU) {
        UI_KeyEvent(key, down);
    } else if (cls.key_dest & KEY_MESSAGE) {
        Key_Message(key);
    }

    // Backends with native_text_input deliver layout-aware text through Key_CharEvent.
    if (vid && vid->native_text_input) {
        return;
    }

    if (Key_IsDown(K_CTRL) || Key_IsDown(K_ALT)) {
        return;
    }

    switch (key) {
    case K_KP_SLASH:
        key = '/';
        break;
    case K_KP_MULTIPLY:
        key = '*';
        break;
    case K_KP_MINUS:
        key = '-';
        break;
    case K_KP_PLUS:
        key = '+';
        break;
    case K_KP_HOME:
        key = '7';
        break;
    case K_KP_UPARROW:
        key = '8';
        break;
    case K_KP_PGUP:
        key = '9';
        break;
    case K_KP_LEFTARROW:
        key = '4';
        break;
    case K_KP_5:
        key = '5';
        break;
    case K_KP_RIGHTARROW:
        key = '6';
        break;
    case K_KP_END:
        key = '1';
        break;
    case K_KP_DOWNARROW:
        key = '2';
        break;
    case K_KP_PGDN:
        key = '3';
        break;
    case K_KP_INS:
        key = '0';
        break;
    case K_KP_DEL:
        key = '.';
        break;
    }

    // if key is printable, generate fallback char events
    if (key < 32 || key >= 127) {
        return;
    }

    if (Key_IsDown(K_SHIFT)) {
        key = keyshift[key];
    }

    Key_CharEvent((int)key);
}

/*
===================
Key_Event2

Aggregates left/right physical modifiers into logical K_ALT/K_CTRL/K_SHIFT
transitions so releasing one side while the other remains held does not
prematurely release the logical modifier.
===================
*/
void Key_Event2(unsigned key, bool down, unsigned time)
{
    int logical_delta = 0;
    unsigned logical_key = 0;

    switch (key) {
    case K_LALT:
        logical_delta = IN_ModifierPair_Update(&mod_alt, false, down);
        logical_key = K_ALT;
        break;
    case K_RALT:
        logical_delta = IN_ModifierPair_Update(&mod_alt, true, down);
        logical_key = K_ALT;
        break;
    case K_LCTRL:
        logical_delta = IN_ModifierPair_Update(&mod_ctrl, false, down);
        logical_key = K_CTRL;
        break;
    case K_RCTRL:
        logical_delta = IN_ModifierPair_Update(&mod_ctrl, true, down);
        logical_key = K_CTRL;
        break;
    case K_LSHIFT:
        logical_delta = IN_ModifierPair_Update(&mod_shift, false, down);
        logical_key = K_SHIFT;
        break;
    case K_RSHIFT:
        logical_delta = IN_ModifierPair_Update(&mod_shift, true, down);
        logical_key = K_SHIFT;
        break;
    }

    if (logical_key && logical_delta != 0) {
        Key_Event(logical_key, logical_delta > 0, time);
    }

    Key_Event(key, down, time);
}

void Key_SyntheticEvent2(unsigned key, bool down, unsigned time)
{
    bool prev = key_insert_commands;
    key_insert_commands = true;
    Key_Event2(key, down, time);
    key_insert_commands = prev;
}

/*
===================
Key_SyncModifiers

Reconstructs physically held modifier keys (e.g. after focus regain) without
synthesizing spurious releases or drifting pair state.
===================
*/
void Key_SyncModifiers(bool lshift, bool rshift, bool lctrl, bool rctrl,
                       bool lalt, bool ralt, unsigned time)
{
    if (lshift != (mod_shift.left_down != 0))
        Key_Event2(K_LSHIFT, lshift, time);
    if (rshift != (mod_shift.right_down != 0))
        Key_Event2(K_RSHIFT, rshift, time);
    if (lctrl != (mod_ctrl.left_down != 0))
        Key_Event2(K_LCTRL, lctrl, time);
    if (rctrl != (mod_ctrl.right_down != 0))
        Key_Event2(K_RCTRL, rctrl, time);
    if (lalt != (mod_alt.left_down != 0))
        Key_Event2(K_LALT, lalt, time);
    if (ralt != (mod_alt.right_down != 0))
        Key_Event2(K_RALT, ralt, time);
}

static void Key_ClearSingleKey(int key)
{
    if (key < 0 || key >= K_MAX_KEYS)
        return;

    Key_AdvanceBindingGeneration(key);

    if (keydown[key]) {
        keydown[key] = 0;
        if (anykeydown > 0)
            anykeydown--;
    }

    if (Q_IsBitSet(buttondown, key)) {
        Q_ClearBit(buttondown, key);
        CL_RemoveKeyCommandInputSource(key);
    }
}

/*
===================
Key_ClearMouseStates

Narrow reset for mouse device removal or capture loss: releases held mouse
buttons and auxiliary mouse sources without disturbing held keyboard keys.
===================
*/
void Key_ClearMouseStates(uint32_t aux_mask)
{
    bool mouse1_was_down = (keydown[K_MOUSE1] != 0);

    for (int key = K_MOUSEFIRST; key <= K_MOUSELAST; key++) {
        Key_ClearSingleKey(key);
    }

    for (int i = 0; i < 16; i++) {
        if (aux_mask & (1u << i)) {
            Key_ClearSingleKey(K_AUXFIRST + i);
        }
    }

    if (mouse1_was_down) {
        if (cls.key_dest & KEY_MENU)
            UI_KeyEvent(K_MOUSE1, false);
        if (cls.key_dest & KEY_CONSOLE)
            Con_MouseButtonEvent(K_MOUSE1, false);
    }
}

/*
===================
Key_ClearGamepadStates

Narrow reset for gamepad disconnect or disable: releases held gamepad and
raw joystick keys without disturbing keyboard or mouse state.
===================
*/
void Key_ClearGamepadStates(void)
{
    for (int key = K_JOYFIRST; key <= K_JOYLAST; key++) {
        Key_ClearSingleKey(key);
    }
    for (int key = K_PAD0_FIRST; key <= K_PAD0_LAST; key++) {
        Key_ClearSingleKey(key);
    }
}

/*
===================
Key_ClearStates
===================
*/
void Key_ClearStates(void)
{
    // hack for menu key binding
    if (key_wait_cb) {
        key_wait_cb(key_wait_arg, K_ESCAPE);
        key_wait_cb = NULL;
        IN_Activate();
    }

    Key_AdvanceAllBindingGenerations();

    bool mouse1_was_down = (keydown[K_MOUSE1] != 0);

    memset(keydown, 0, sizeof(keydown));
    memset(buttondown, 0, sizeof(buttondown));
    anykeydown = 0;
    key_suppress_next_char = false;

    IN_ModifierPair_Reset(&mod_alt);
    IN_ModifierPair_Reset(&mod_ctrl);
    IN_ModifierPair_Reset(&mod_shift);

    CL_ClearKeyCommandInputState();

    if (mouse1_was_down) {
        if (cls.key_dest & KEY_MENU)
            UI_KeyEvent(K_MOUSE1, false);
        if (cls.key_dest & KEY_CONSOLE)
            Con_MouseButtonEvent(K_MOUSE1, false);
    }
}

/*
===================
Key_WaitKey
===================
*/
void Key_WaitKey(keywaitcb_t wait, void *arg)
{
    key_wait_cb = wait;
    key_wait_arg = arg;
    IN_Activate();
}
