/* Adapted for fnTech2 from UFO: Alien Invasion 2.5 (https://github.com/ufoaiorg/ufoai, GPL-2.0-or-later). */
/**
 * @file
 * @brief Client input handling - bindable commands.
 * @note Continuous button event tracking is complicated by the fact that two different
 * input sources (say, mouse button 1 and the control key) can both press the
 * same button, but the button should only be released when both of the
 * pressing key have been released.
 *
 * When a key event issues a button command (+forward, +attack, etc), it appends
 * its key number as a parameter to the command so it can be matched up with
 * the release.
 *
 * Key_Event(unsigned int key, unsigned short unicode, bool down, unsigned time);
 *
 *  +mlook src time
 */

/*
All original material Copyright (C) 2002-2013 UFO: Alien Invasion.

Original file from Quake 2 v3.21: quake2-2.31/client/cl_input.c
Copyright (C) 1997-2001 Id Software, Inc.

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.

See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.

*/

#include "../../ufoai_platform.h"
#include "../client.h"
#include "cl_input.h"
#include "cl_keys.h"
#include "cl_joystick.h"
#include "../battlescape/cl_localentity.h"
#include "../battlescape/cl_hud.h"
#include "../cl_console.h"
#include "../cl_screen.h"
#include "../battlescape/cl_actor.h"
#include "../battlescape/cl_view.h"
#include "../battlescape/cl_parse.h"
#include "../ui/ui_main.h"
#include "../ui/ui_input.h"
#include "../ui/node/ui_node_abstractnode.h"
#include "../../shared/utf8.h"

#include "../../common/tracing.h"
#include "../renderer/r_misc.h"

namespace ufoai {


/* power of two please */
#define MAX_KEYQ 64

#if SDL_VERSION_ATLEAST(2,0,0)
#define SDL_keysym SDL_Keysym
#endif

static struct {
	unsigned int key;
	unsigned short unicode;
	int down;
} keyq[MAX_KEYQ];

static int keyq_head = 0;
static int keyq_tail = 0;

static cvar_t* in_debug;
cvar_t* cl_isometric;

mouseSpace_t mouseSpace;
int mousePosX, mousePosY;
static int oldMousePosX, oldMousePosY;

static int battlescapeMouseDraggingX;
static int battlescapeMouseDraggingY;
static bool battlescapeMouseDraggingPossible, battlescapeMouseDraggingActive;
enum {
	BATTLESCAPE_MOUSE_DRAGGING_TRIGGER_X = VID_NORM_WIDTH / 10,
	BATTLESCAPE_MOUSE_DRAGGING_TRIGGER_Y = VID_NORM_HEIGHT / 10
};

/*
===============================================================================
KEY BUTTONS
===============================================================================
*/

typedef struct {
	int down[2];				/**< key nums holding it down */
	unsigned downtime;			/**< msec timestamp when the key was pressed down */
	unsigned msec;				/**< downtime for this key in msec (delta between pressed and released) */
	int state;					/**< 1 if down, 0 if not down */
} kbutton_t;

static kbutton_t in_turnleft, in_turnright, in_shiftleft, in_shiftright;
static kbutton_t in_shiftup, in_shiftdown;
static kbutton_t in_zoomin, in_zoomout;
static kbutton_t in_turnup, in_turndown;
static kbutton_t in_pantilt;

/**
 * @brief Handles the catch of a @c kbutton_t state
 * @sa IN_KeyUp
 * @sa CL_GetKeyMouseState
 * @note Called from console callbacks with two parameters, the
 * key and the milliseconds when the key was released
 */
static void IN_KeyDown (kbutton_t* b)
{
	int k;
	const char* c = Cmd_Argv(1);

	if (c[0])
		k = atoi(c);
	else
		/* typed manually at the console for continuous down */
		k = -1;

	/* repeating key */
	if (k == b->down[0] || k == b->down[1])
		return;

	if (!b->down[0])
		b->down[0] = k;
	else if (!b->down[1])
		b->down[1] = k;
	else {
		Com_Printf("Three keys down for a button!\n");
		return;
	}

	/* still down */
	if (b->state)
		return;

	/* save timestamp */
	c = Cmd_Argv(2);
	b->downtime = atoi(c);
	if (!b->downtime)
		b->downtime = CL_Milliseconds() - 100;

	/* down */
	b->state = 1;
}

/**
 * @brief Handles the release of a @c kbutton_t state
 * @sa IN_KeyDown
 * @sa CL_GetKeyMouseState
 * @note Called from console callbacks with two parameters, the
 * key and the milliseconds when the key was released
 * @param[in,out] b the button state to
 */
static void IN_KeyUp (kbutton_t* b)
{
	int k;
	unsigned uptime;
	const char* c = Cmd_Argv(1);

	if (c[0])
		k = atoi(c);
	/* typed manually at the console, assume for unsticking, so clear all */
	else {
		b->down[0] = b->down[1] = 0;
		return;
	}

	if (b->down[0] == k)
		b->down[0] = 0;
	else if (b->down[1] == k)
		b->down[1] = 0;
	/* key up without corresponding down (menu pass through) */
	else
		return;

	/* some other key is still holding it down */
	if (b->down[0] || b->down[1])
		return;

	/* still up (this should not happen) */
	if (!b->state)
		return;

	/* save timestamp */
	c = Cmd_Argv(2);
	uptime = atoi(c);
	if (uptime)
		b->msec = uptime - b->downtime;
	else
		b->msec = 10;

	/* now up */
	b->state = 0;
}

static void IN_TurnLeftDown_f (void)
{
	IN_KeyDown(&in_turnleft);
}
static void IN_TurnLeftUp_f (void)
{
	IN_KeyUp(&in_turnleft);
}
static void IN_TurnRightDown_f (void)
{
	IN_KeyDown(&in_turnright);
}
static void IN_TurnRightUp_f (void)
{
	IN_KeyUp(&in_turnright);
}
static void IN_TurnUpDown_f (void)
{
	IN_KeyDown(&in_turnup);
}
static void IN_TurnUpUp_f (void)
{
	IN_KeyUp(&in_turnup);
}
static void IN_TurnDownDown_f (void)
{
	IN_KeyDown(&in_turndown);
}
static void IN_TurnDownUp_f (void)
{
	IN_KeyUp(&in_turndown);
}
static void IN_PanTiltDown_f (void)
{
	if (IN_GetMouseSpace() != MS_WORLD)
		return;
	IN_KeyDown(&in_pantilt);
}
static void IN_PanTiltUp_f (void)
{
	IN_KeyUp(&in_pantilt);
}
static void IN_ShiftLeftDown_f (void)
{
	IN_KeyDown(&in_shiftleft);
}
static void IN_ShiftLeftUp_f (void)
{
	IN_KeyUp(&in_shiftleft);
}
static void IN_ShiftLeftUpDown_f (void)
{
	IN_KeyDown(&in_shiftleft);
	IN_KeyDown(&in_shiftup);
}
static void IN_ShiftLeftUpUp_f (void)
{
	IN_KeyUp(&in_shiftleft);
	IN_KeyUp(&in_shiftup);
}
static void IN_ShiftLeftDownDown_f (void)
{
	IN_KeyDown(&in_shiftleft);
	IN_KeyDown(&in_shiftdown);
}
static void IN_ShiftLeftDownUp_f (void)
{
	IN_KeyUp(&in_shiftleft);
	IN_KeyUp(&in_shiftdown);
}
static void IN_ShiftRightDown_f (void)
{
	IN_KeyDown(&in_shiftright);
}
static void IN_ShiftRightUp_f (void)
{
	IN_KeyUp(&in_shiftright);
}
static void IN_ShiftRightUpDown_f (void)
{
	IN_KeyDown(&in_shiftright);
	IN_KeyDown(&in_shiftup);
}
static void IN_ShiftRightUpUp_f (void)
{
	IN_KeyUp(&in_shiftright);
	IN_KeyUp(&in_shiftup);
}
static void IN_ShiftRightDownDown_f (void)
{
	IN_KeyDown(&in_shiftright);
	IN_KeyDown(&in_shiftdown);
}
static void IN_ShiftRightDownUp_f (void)
{
	IN_KeyUp(&in_shiftright);
	IN_KeyUp(&in_shiftdown);
}
static void IN_ShiftUpDown_f (void)
{
	IN_KeyDown(&in_shiftup);
}
static void IN_ShiftUpUp_f (void)
{
	IN_KeyUp(&in_shiftup);
}
static void IN_ShiftDownDown_f (void)
{
	IN_KeyDown(&in_shiftdown);
}
static void IN_ShiftDownUp_f (void)
{
	IN_KeyUp(&in_shiftdown);
}
static void IN_ZoomInDown_f (void)
{
	IN_KeyDown(&in_zoomin);
}
static void IN_ZoomInUp_f (void)
{
	IN_KeyUp(&in_zoomin);
}
static void IN_ZoomOutDown_f (void)
{
	IN_KeyDown(&in_zoomout);
}
static void IN_ZoomOutUp_f (void)
{
	IN_KeyUp(&in_zoomout);
}


/**
 * @brief Switch one worldlevel up
 */
static void CL_LevelUp_f (void)
{
	if (!CL_OnBattlescape())
		return;
	Cvar_SetValue("cl_worldlevel", (cl_worldlevel->integer < cl.mapMaxLevel - 1) ? cl_worldlevel->integer + 1 : cl.mapMaxLevel - 1);
}

/**
 * @brief Switch one worldlevel down
 */
static void CL_LevelDown_f (void)
{
	if (!CL_OnBattlescape())
		return;
	Cvar_SetValue("cl_worldlevel", (cl_worldlevel->integer > 0) ? cl_worldlevel->integer - 1 : 0);
}

static void CL_ZoomInQuant_f (void)
{
	CL_CameraZoomIn();
}

static void CL_ZoomOutQuant_f (void)
{
	CL_CameraZoomOut();
}

static void CL_WheelDown_f (void)
{
	UI_MouseScroll(0, 1);
}

static void CL_WheelUp_f (void)
{
	UI_MouseScroll(0, -1);
}

/**
 * @brief Left mouse click
 */
static void CL_SelectDown_f (void)
{
	battlescapeMouseDraggingPossible = (CL_BattlescapeRunning() && IN_GetMouseSpace() != MS_UI);
	if (!battlescapeMouseDraggingPossible)
		return;
	battlescapeMouseDraggingX = mousePosX;
	battlescapeMouseDraggingY = mousePosY;
	battlescapeMouseDraggingActive = false;
	CL_InitBattlescapeMouseDragging();
}

static void CL_SelectUp_f (void)
{
#ifdef ANDROID
	/* Android input quirk - when user tries to zoom/rotate, and touches the screen with a second finger,
	 * SDL will send left mouse button up event, and right mouse button down event immediately after that,
	 * so we need to cancel the mouse click action, and let the user zoom/rotate as she wants */
	if ((SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON(SDL_BUTTON_RIGHT)) == 0)
#endif
	if (IN_GetMouseSpace() == MS_WORLD && !battlescapeMouseDraggingActive)
		CL_ActorSelectMouse();
	battlescapeMouseDraggingPossible = false;
	battlescapeMouseDraggingActive = false;
	if (IN_GetMouseSpace() == MS_UI)
		return;
	IN_SetMouseSpace(MS_NULL);
}

static void CL_ProcessMouseDragging (void)
{
	if (!battlescapeMouseDraggingPossible)
		return;

	if (!battlescapeMouseDraggingActive &&
		(abs(battlescapeMouseDraggingX - mousePosX) > BATTLESCAPE_MOUSE_DRAGGING_TRIGGER_X ||
		 abs(battlescapeMouseDraggingY - mousePosY) > BATTLESCAPE_MOUSE_DRAGGING_TRIGGER_Y))
		battlescapeMouseDraggingActive = true;

	if (battlescapeMouseDraggingActive)
		CL_BattlescapeMouseDragging();
}

/**
 * @brief Middle mouse click
 */
static void CL_ActionDown_f (void)
{
	if (!CL_OnBattlescape())
		return;
	IN_KeyDown(&in_pantilt);
}

static void CL_ActionUp_f (void)
{
	IN_KeyUp(&in_pantilt);
	if (IN_GetMouseSpace() == MS_UI)
		return;
	if (in_pantilt.msec < 250)
		CL_ActorActionMouse();
	IN_SetMouseSpace(MS_NULL);
}

/**
 * @brief Turn button is hit
 */
static void CL_TurnDown_f (void)
{
	if (IN_GetMouseSpace() == MS_UI)
		return;
	if (IN_GetMouseSpace() == MS_WORLD)
		CL_ActorTurnMouse();
}

static void CL_TurnUp_f (void)
{
	if (IN_GetMouseSpace() == MS_UI)
		return;
	IN_SetMouseSpace(MS_NULL);
}

/**
 * @todo only call/register it when we are on the battlescape
 */
static void CL_HudRadarDown_f (void)
{
	if (!CL_BattlescapeRunning())
		return;
	UI_PushWindow("radarmenu");
}

/**
 * @todo only call/register it when we are on the battlescape
 */
static void CL_HudRadarUp_f (void)
{
	if (!CL_BattlescapeRunning())
		return;
	UI_CloseWindow("radarmenu");
}

/**
 * @brief Right mouse button is hit in menu
 */
static void CL_RightClickDown_f (void)
{
	if (IN_GetMouseSpace() == MS_UI) {
		UI_MouseDown(mousePosX, mousePosY, K_MOUSE2);
	}
}

/**
 * @brief Right mouse button is freed in menu
 */
static void CL_RightClickUp_f (void)
{
	if (IN_GetMouseSpace() == MS_UI) {
		UI_MouseUp(mousePosX, mousePosY, K_MOUSE2);
	}
}

/**
 * @brief Middle mouse button is hit in menu
 */
static void CL_MiddleClickDown_f (void)
{
	if (IN_GetMouseSpace() == MS_UI) {
		UI_MouseDown(mousePosX, mousePosY, K_MOUSE3);
	}
}

/**
 * @brief Middle mouse button is freed in menu
 */
static void CL_MiddleClickUp_f (void)
{
	if (IN_GetMouseSpace() == MS_UI) {
		UI_MouseUp(mousePosX, mousePosY, K_MOUSE3);
	}
}

/**
 * @brief Left mouse button is hit in menu
 */
static void CL_LeftClickDown_f (void)
{
	if (IN_GetMouseSpace() == MS_UI) {
		UI_MouseDown(mousePosX, mousePosY, K_MOUSE1);
	}
}

/**
 * @brief Left mouse button is freed in menu
 */
static void CL_LeftClickUp_f (void)
{
	if (IN_GetMouseSpace() == MS_UI) {
		UI_MouseUp(mousePosX, mousePosY, K_MOUSE1);
	}
}

#define SCROLL_BORDER	4
#define MOUSE_YAW_SCALE		0.1
#define MOUSE_PITCH_SCALE	0.1

/**
 * @note see SCROLL_BORDER define
 */
float CL_GetKeyMouseState (int dir)
{
	float value;

	switch (dir) {
	case STATE_FORWARD:
		/* sum directions, 'true' is use as '1' */
		value = (in_shiftup.state & 1) + (mousePosY <= (viddef.y / viddef.ry) + SCROLL_BORDER) - (in_shiftdown.state & 1) - (mousePosY >= ((viddef.y + viddef.viewHeight) / viddef.ry) - SCROLL_BORDER);
		break;
	case STATE_RIGHT:
		/* sum directions, 'true' is use as '1' */
		value = (in_shiftright.state & 1) + (mousePosX >= ((viddef.x + viddef.viewWidth) / viddef.rx) - SCROLL_BORDER) - (in_shiftleft.state & 1) - (mousePosX <= (viddef.x / viddef.rx) + SCROLL_BORDER);
		break;
	case STATE_ZOOM:
		value = (in_zoomin.state & 1) - (in_zoomout.state & 1);
		break;
	case STATE_ROT:
		value = (in_turnleft.state & 1) - (in_turnright.state & 1);
		if (in_pantilt.state)
			value -= (float) (mousePosX - oldMousePosX) * MOUSE_YAW_SCALE;
		break;
	case STATE_TILT:
		value = (in_turnup.state & 1) - (in_turndown.state & 1);
		if (in_pantilt.state)
			value += (float) (mousePosY - oldMousePosY) * MOUSE_PITCH_SCALE;
		break;
	default:
		value = 0.0;
		break;
	}

	return value;
}

/**
 * @brief Called every frame to parse the input
 * @sa CL_Frame
 */
static void IN_Parse (void)
{
	IN_SetMouseSpace(MS_NULL);

	/* standard menu and world mouse handling */
	if (UI_IsMouseOnWindow()) {
		IN_SetMouseSpace(MS_UI);
		return;
	}

	if (cls.state != ca_active)
		return;

	if (!viddef.viewWidth || !viddef.viewHeight)
		return;

	if (CL_ActorMouseTrace()) {
		/* mouse is in the world */
		IN_SetMouseSpace(MS_WORLD);
	}
}


static unsigned int IN_MapFnTech2Key (int k)
{
	/* Match fnTech2 inc/client/keys.h values to UFO:AI cl_keys.h values */
	if (k >= 32 && k <= 126) return (unsigned int)k;
	switch (k) {
	case 8:   return K_BACKSPACE;
	case 9:   return K_TAB;
	case 13:  return K_ENTER;
	case 19:  return K_PAUSE;
	case 27:  return K_ESCAPE;
	case 127: return K_DEL;
	case 128: return K_UPARROW;
	case 129: return K_DOWNARROW;
	case 130: return K_LEFTARROW;
	case 131: return K_RIGHTARROW;
	case 132: case 180: case 181: return K_ALT;
	case 133: case 182: case 183: return K_CTRL;
	case 134: case 184: case 185: return K_SHIFT;
	case 135: return K_F1;
	case 136: return K_F2;
	case 137: return K_F3;
	case 138: return K_F4;
	case 139: return K_F5;
	case 140: return K_F6;
	case 141: return K_F7;
	case 142: return K_F8;
	case 143: return K_F9;
	case 144: return K_F10;
	case 145: return K_F11;
	case 146: return K_F12;
	case 147: return K_INS;
	case 148: return K_PGDN;
	case 149: return K_PGUP;
	case 150: return K_HOME;
	case 151: return K_END;
	case 153: return K_KP_NUMLOCK;
	case 154: return K_CAPSLOCK;
	case 155: return K_SCROLLOCK;
	case 156: case 157: return K_SUPER;
	case 158: return K_MENU;
	case 159: return K_PRINT;
	case 160: return K_KP_HOME;
	case 161: return K_KP_UPARROW;
	case 162: return K_KP_PGUP;
	case 163: return K_KP_LEFTARROW;
	case 164: return K_KP_5;
	case 165: return K_KP_RIGHTARROW;
	case 166: return K_KP_END;
	case 167: return K_KP_DOWNARROW;
	case 168: return K_KP_PGDN;
	case 169: return K_KP_ENTER;
	case 170: return K_KP_INS;
	case 171: return K_KP_DEL;
	case 172: return K_KP_SLASH;
	case 173: return K_KP_MINUS;
	case 174: return K_KP_PLUS;
	case 175: return K_KP_MULTIPLY;
	case 200: return K_MOUSE1;
	case 201: return K_MOUSE2;
	case 202: return K_MOUSE3;
	case 203: return K_MOUSE4;
	case 204: return K_MOUSE5;
	case 210: return K_MWHEELDOWN;
	case 211: return K_MWHEELUP;
	default:  return 0;
	}
}

void IN_EventEnqueue (unsigned int keyNum, unsigned short keyUnicode, bool keyDown)
{
	if (keyNum > 0 || keyUnicode > 0) {
		if (in_debug && in_debug->integer)
			Com_Printf("Enqueue: %s (%i) (down: %i)\n", Key_KeynumToString(keyNum), keyNum, keyDown);
		keyq[keyq_head].down = keyDown;
		keyq[keyq_head].unicode = keyUnicode;
		keyq[keyq_head].key = keyNum;
		keyq_head = (keyq_head + 1) & (MAX_KEYQ - 1);
	}
}

void IN_Frame (void)
{
	IN_Parse();
	IN_JoystickMove();
	CL_ProcessMouseDragging();
	oldMousePosX = mousePosX;
	oldMousePosY = mousePosY;
}

static bool g_shift_down = false;

void CL_Bridge_KeyEvent (int fntech2_key, bool down, unsigned /*time_ms*/)
{
	unsigned int ufoKey = IN_MapFnTech2Key(fntech2_key);
	if (ufoKey == K_SHIFT) g_shift_down = down;
	if (down && g_shift_down && ufoKey == K_ESCAPE) {
		Con_ToggleConsole_f();
		return;
	}
	if (ufoKey) {
		unsigned short uni = (ufoKey >= 32 && ufoKey <= 126 && !g_shift_down) ? (unsigned short)ufoKey : 0;
		IN_EventEnqueue(ufoKey, uni, down);
	}
}

void CL_Bridge_CharEvent (int unicode_char)
{
	if (unicode_char >= 32 && unicode_char < 65536) {
		if (unicode_char >= 32 && unicode_char <= 126 && !g_shift_down)
			return;
		IN_EventEnqueue(0, (unsigned short)unicode_char, true);
	}
}

void CL_Bridge_MouseMove (int abs_x, int abs_y, int /*rel_x*/, int /*rel_y*/)
{
	float rx = viddef.rx > 0.0f ? viddef.rx : 1.0f;
	float ry = viddef.ry > 0.0f ? viddef.ry : 1.0f;
	mousePosX = (int)((float)abs_x / rx);
	mousePosY = (int)((float)abs_y / ry);
}

void CL_Bridge_MouseWheel (int /*dx*/, int dy)
{
	if (dy > 0) {
		IN_EventEnqueue(K_MWHEELUP, 0, true);
		IN_EventEnqueue(K_MWHEELUP, 0, false);
	} else if (dy < 0) {
		IN_EventEnqueue(K_MWHEELDOWN, 0, true);
		IN_EventEnqueue(K_MWHEELDOWN, 0, false);
	}
}

bool CL_Bridge_WantsCursorVisible (void)
{
	return true;
}

/**
 * Simulate press of a key with a command.
 */
static void CL_PressKey_f (void)
{
	unsigned int keyNum;

	if (Cmd_Argc() != 2) {
		Com_Printf("Usage: %s <key> : simulate press of a key\n", Cmd_Argv(0));
		return;
	}

	keyNum = Key_StringToKeynum(Cmd_Argv(1));
	/* @todo unicode value is wrong */
	IN_EventEnqueue(keyNum, '?', true);
	IN_EventEnqueue(keyNum, '?', false);
}

typedef struct cursorChange_s {
	mouseSpace_t prevSpace;
	int cursor;
} cursorChange_t;

static cursorChange_t cursorChange;

void IN_SetMouseSpace (mouseSpace_t mspace)
{
	if (mspace != MS_NULL) {
		if (mspace != cursorChange.prevSpace) {
			SCR_ChangeCursor(cursorChange.cursor);
		}
	}
	if (mouseSpace != MS_NULL && mouseSpace != cursorChange.prevSpace) {
		cursorChange.prevSpace = mouseSpace;
		cursorChange.cursor = Cvar_GetValue("cursor");
	}
	mouseSpace = mspace;
}

/**
 * @sa CL_InitLocal
 */
void IN_Init (void)
{
	Com_Printf("\n------- input initialization -------\n");

	/* cvars */
	in_debug = Cvar_Get("in_debug", "0", 0, "Show input key codes on game console");
	cl_isometric = Cvar_Get("r_isometric", "0", CVAR_ARCHIVE, "Draw the world in isometric mode");

	/* commands */
	Cmd_AddCommand("+turnleft", IN_TurnLeftDown_f, N_("Rotate battlescape camera anti-clockwise"));
	Cmd_AddCommand("-turnleft", IN_TurnLeftUp_f);
	Cmd_AddCommand("+turnright", IN_TurnRightDown_f, N_("Rotate battlescape camera clockwise"));
	Cmd_AddCommand("-turnright", IN_TurnRightUp_f);
	Cmd_AddCommand("+turnup", IN_TurnUpDown_f, N_("Tilt battlescape camera up"));
	Cmd_AddCommand("-turnup", IN_TurnUpUp_f);
	Cmd_AddCommand("+turndown", IN_TurnDownDown_f, N_("Tilt battlescape camera down"));
	Cmd_AddCommand("-turndown", IN_TurnDownUp_f);
	Cmd_AddCommand("+pantilt", IN_PanTiltDown_f, N_("Move battlescape camera"));
	Cmd_AddCommand("-pantilt", IN_PanTiltUp_f);
	Cmd_AddCommand("+shiftleft", IN_ShiftLeftDown_f, N_("Move battlescape camera left"));
	Cmd_AddCommand("-shiftleft", IN_ShiftLeftUp_f);
	Cmd_AddCommand("+shiftleftup", IN_ShiftLeftUpDown_f, N_("Move battlescape camera top left"));
	Cmd_AddCommand("-shiftleftup", IN_ShiftLeftUpUp_f);
	Cmd_AddCommand("+shiftleftdown", IN_ShiftLeftDownDown_f, N_("Move battlescape camera bottom left"));
	Cmd_AddCommand("-shiftleftdown", IN_ShiftLeftDownUp_f);
	Cmd_AddCommand("+shiftright", IN_ShiftRightDown_f, N_("Move battlescape camera right"));
	Cmd_AddCommand("-shiftright", IN_ShiftRightUp_f);
	Cmd_AddCommand("+shiftrightup", IN_ShiftRightUpDown_f, N_("Move battlescape camera top right"));
	Cmd_AddCommand("-shiftrightup", IN_ShiftRightUpUp_f);
	Cmd_AddCommand("+shiftrightdown", IN_ShiftRightDownDown_f, N_("Move battlescape camera bottom right"));
	Cmd_AddCommand("-shiftrightdown", IN_ShiftRightDownUp_f);
	Cmd_AddCommand("+shiftup", IN_ShiftUpDown_f, N_("Move battlescape camera forward"));
	Cmd_AddCommand("-shiftup", IN_ShiftUpUp_f);
	Cmd_AddCommand("+shiftdown", IN_ShiftDownDown_f, N_("Move battlescape camera backward"));
	Cmd_AddCommand("-shiftdown", IN_ShiftDownUp_f);
	Cmd_AddCommand("+zoomin", IN_ZoomInDown_f, N_("Zoom in"));
	Cmd_AddCommand("-zoomin", IN_ZoomInUp_f);
	Cmd_AddCommand("+zoomout", IN_ZoomOutDown_f, N_("Zoom out"));
	Cmd_AddCommand("-zoomout", IN_ZoomOutUp_f);

	Cmd_AddCommand("+leftmouse", CL_LeftClickDown_f, N_("Left mouse button click (menu)"));
	Cmd_AddCommand("-leftmouse", CL_LeftClickUp_f);
	Cmd_AddCommand("+middlemouse", CL_MiddleClickDown_f, N_("Middle mouse button click (menu)"));
	Cmd_AddCommand("-middlemouse", CL_MiddleClickUp_f);
	Cmd_AddCommand("+rightmouse", CL_RightClickDown_f, N_("Right mouse button click (menu)"));
	Cmd_AddCommand("-rightmouse", CL_RightClickUp_f);
	Cmd_AddCommand("wheelupmouse", CL_WheelUp_f, N_("Mouse wheel up"));
	Cmd_AddCommand("wheeldownmouse", CL_WheelDown_f, N_("Mouse wheel down"));
	Cmd_AddCommand("+select", CL_SelectDown_f, N_("Select objects/Walk to a square/In fire mode, fire etc"));
	Cmd_AddCommand("-select", CL_SelectUp_f);
	Cmd_AddCommand("+action", CL_ActionDown_f, N_("Rotate Battlescape/In fire mode, cancel action"));
	Cmd_AddCommand("-action", CL_ActionUp_f);
	Cmd_AddCommand("+turn", CL_TurnDown_f, N_("Turn soldier toward mouse pointer"));
	Cmd_AddCommand("-turn", CL_TurnUp_f);
	Cmd_AddCommand("+hudradar", CL_HudRadarDown_f, N_("Toggles the hud radar mode"));
	Cmd_AddCommand("-hudradar", CL_HudRadarUp_f);

	Cmd_AddCommand("levelup", CL_LevelUp_f, N_("Slice through terrain at a higher level"));
	Cmd_AddCommand("leveldown", CL_LevelDown_f, N_("Slice through terrain at a lower level"));
	Cmd_AddCommand("zoominquant", CL_ZoomInQuant_f, N_("Zoom in"));
	Cmd_AddCommand("zoomoutquant", CL_ZoomOutQuant_f, N_("Zoom out"));

	Cmd_AddCommand("press", CL_PressKey_f, "Press a key from a command");

	mousePosX = mousePosY = 0.0;

	IN_StartupJoystick();
}

/**
 * @sa CL_SendCommand
 */
void IN_SendKeyEvents (void)
{
	while (keyq_head != keyq_tail) {
		Key_Event(keyq[keyq_tail].key, keyq[keyq_tail].unicode, keyq[keyq_tail].down, CL_Milliseconds());
		keyq_tail = (keyq_tail + 1) & (MAX_KEYQ - 1);
	}
}

} // namespace ufoai
