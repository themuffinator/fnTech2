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

#pragma once

//
// these are the key numbers that should be passed to Key_Event
//
#define K_BACKSPACE     8
#define K_TAB           9
#define K_ENTER         13
#define K_PAUSE         19
#define K_ESCAPE        27
#define K_SPACE         32
#define K_DEL           127

// normal keys should be passed as lowercased ascii
#define K_ASCIIFIRST    32
#define K_ASCIILAST     127

#define K_UPARROW       128
#define K_DOWNARROW     129
#define K_LEFTARROW     130
#define K_RIGHTARROW    131

#define K_ALT           132
#define K_CTRL          133
#define K_SHIFT         134
#define K_F1            135
#define K_F2            136
#define K_F3            137
#define K_F4            138
#define K_F5            139
#define K_F6            140
#define K_F7            141
#define K_F8            142
#define K_F9            143
#define K_F10           144
#define K_F11           145
#define K_F12           146
#define K_INS           147
#define K_PGDN          148
#define K_PGUP          149
#define K_HOME          150
#define K_END           151

#define K_102ND         152

#define K_NUMLOCK       153
#define K_CAPSLOCK      154
#define K_SCROLLOCK     155
#define K_LWINKEY       156
#define K_RWINKEY       157
#define K_MENU          158
#define K_PRINTSCREEN   159

#define K_KP_HOME       160
#define K_KP_UPARROW    161
#define K_KP_PGUP       162
#define K_KP_LEFTARROW  163
#define K_KP_5          164
#define K_KP_RIGHTARROW 165
#define K_KP_END        166
#define K_KP_DOWNARROW  167
#define K_KP_PGDN       168
#define K_KP_ENTER      169
#define K_KP_INS        170
#define K_KP_DEL        171
#define K_KP_SLASH      172
#define K_KP_MINUS      173
#define K_KP_PLUS       174
#define K_KP_MULTIPLY   175

// these come paired with legacy K_ALT/K_CTRL/K_SHIFT events
#define K_LALT          180
#define K_RALT          181
#define K_LCTRL         182
#define K_RCTRL         183
#define K_LSHIFT        184
#define K_RSHIFT        185

// mouse buttons generate virtual keys
#define K_MOUSEFIRST    200
#define K_MOUSE1        200
#define K_MOUSE2        201
#define K_MOUSE3        202
#define K_MOUSE4        203
#define K_MOUSE5        204
#define K_MOUSE6        205
#define K_MOUSE7        206
#define K_MOUSE8        207
#define K_MOUSE9        208

// mouse wheel generates virtual keys
#define K_MWHEELDOWN    210
#define K_MWHEELUP      211
#define K_MWHEELRIGHT   212
#define K_MWHEELLEFT    213
#define K_MOUSELAST     213

// auxiliary mouse/extra buttons
#define K_AUXFIRST      220
#define K_AUX1          220
#define K_AUX2          221
#define K_AUX3          222
#define K_AUX4          223
#define K_AUX5          224
#define K_AUX6          225
#define K_AUX7          226
#define K_AUX8          227
#define K_AUX9          228
#define K_AUX10         229
#define K_AUX11         230
#define K_AUX12         231
#define K_AUX13         232
#define K_AUX14         233
#define K_AUX15         234
#define K_AUX16         235
#define K_AUXLAST       235

// raw joystick buttons (unmapped controllers / flight sticks)
#define K_JOYFIRST      256
#define K_JOY1          256
#define K_JOY2          257
#define K_JOY3          258
#define K_JOY4          259
#define K_JOY5          260
#define K_JOY6          261
#define K_JOY7          262
#define K_JOY8          263
#define K_JOY9          264
#define K_JOY10         265
#define K_JOY11         266
#define K_JOY12         267
#define K_JOY13         268
#define K_JOY14         269
#define K_JOY15         270
#define K_JOY16         271
#define K_JOY17         272
#define K_JOY18         273
#define K_JOY19         274
#define K_JOY20         275
#define K_JOY21         276
#define K_JOY22         277
#define K_JOY23         278
#define K_JOY24         279
#define K_JOY25         280
#define K_JOY26         281
#define K_JOY27         282
#define K_JOY28         283
#define K_JOY29         284
#define K_JOY30         285
#define K_JOY31         286
#define K_JOY32         287
#define K_JOYLAST       287

// standardized SDL3 gamepad virtual keys
#define K_PAD0_FIRST            300
#define K_PAD0_SOUTH            300
#define K_PAD0_A                K_PAD0_SOUTH
#define K_PAD0_EAST             301
#define K_PAD0_B                K_PAD0_EAST
#define K_PAD0_WEST             302
#define K_PAD0_X                K_PAD0_WEST
#define K_PAD0_NORTH            303
#define K_PAD0_Y                K_PAD0_NORTH
#define K_PAD0_BACK             304
#define K_PAD0_GUIDE            305
#define K_PAD0_START            306
#define K_PAD0_LEFTSTICK_CLICK  307
#define K_PAD0_RIGHTSTICK_CLICK 308
#define K_PAD0_LEFTSHOULDER     309
#define K_PAD0_RIGHTSHOULDER    310
#define K_PAD0_DPAD_UP          311
#define K_PAD0_DPAD_DOWN        312
#define K_PAD0_DPAD_LEFT        313
#define K_PAD0_DPAD_RIGHT       314
#define K_PAD0_LEFTTRIGGER      315
#define K_PAD0_RIGHTTRIGGER     316
#define K_PAD0_LEFTSTICK_UP     317
#define K_PAD0_LEFTSTICK_DOWN   318
#define K_PAD0_LEFTSTICK_LEFT   319
#define K_PAD0_LEFTSTICK_RIGHT  320
#define K_PAD0_RIGHTSTICK_UP    321
#define K_PAD0_RIGHTSTICK_DOWN  322
#define K_PAD0_RIGHTSTICK_LEFT  323
#define K_PAD0_RIGHTSTICK_RIGHT 324
#define K_PAD0_MISC1            325
#define K_PAD0_PADDLE1          326
#define K_PAD0_PADDLE2          327
#define K_PAD0_PADDLE3          328
#define K_PAD0_PADDLE4          329
#define K_PAD0_TOUCHPAD         330
#define K_PAD0_LAST             330

#define K_MAX_KEYS              512

typedef enum {
    KEY_GAME    = 0,
    KEY_CONSOLE = BIT(0),
    KEY_MESSAGE = BIT(1),
    KEY_MENU    = BIT(2)
} keydest_t;

typedef enum {
    IN_LAST_INPUT_KBM = 0,
    IN_LAST_INPUT_CONTROLLER = 1,
    IN_LAST_INPUT_TOUCH = 2
} in_last_input_t;

typedef bool (*keywaitcb_t)(void *arg, int key);

void    Key_Init(void);

void            Key_SetLastInputDevice(in_last_input_t kind);
in_last_input_t Key_GetLastInputDevice(void);

void    Key_Event(unsigned key, bool down, unsigned time);
void    Key_Event2(unsigned key, bool down, unsigned time);
void    Key_SyntheticEvent2(unsigned key, bool down, unsigned time);
void    Key_CharEvent(int key);
void    Key_SyncModifiers(bool lshift, bool rshift, bool lctrl, bool rctrl,
                          bool lalt, bool ralt, unsigned time);

bool        Key_GetOverstrikeMode(void);
void        Key_SetOverstrikeMode(bool overstrike);
keydest_t   Key_GetDest(void);
void        Key_SetDest(keydest_t dest);
bool        Key_WantsTextInput(void);

int         Key_IsDown(int key);
int         Key_AnyKeyDown(void);
void        Key_ClearStates(void);
void        Key_ClearMouseStates(uint32_t aux_mask);
void        Key_ClearGamepadStates(void);

unsigned    Key_GetBindingGeneration(int key);
void        Key_AdvanceBindingGeneration(int key);
void        Key_AdvanceAllBindingGenerations(void);

const char  *Key_KeynumToString(int keynum);
int     Key_StringToKeynum(const char *str);
void    Key_SetBinding(int keynum, const char *binding);
const char  *Key_GetBindingForKey(int keynum);
const char  *Key_GetBinding(const char *binding);
void    Key_ApplyDefaultUtilityBinds(void);
int     Key_EnumBindings(int key, const char *binding);
void    Key_WriteBindings(qhandle_t f);

void    Key_WaitKey(keywaitcb_t wait, void *arg);
