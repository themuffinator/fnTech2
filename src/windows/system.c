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
#include "common/cvar.h"
#include "common/field.h"
#include "common/game_icon.h"
#include "common/game_profile.h"
#include "common/prompt.h"
#include "common/console_privacy.h"
#include "common/steam.h"
#include "shared/atomic.h"

#if USE_WINSVC
#include <winsvc.h>
#include <setjmp.h>
#endif

#if defined(_WIN32)
#include <appmodel.h>
#include <knownfolders.h>
#include <malloc.h>
#include <shellapi.h>
#include <shlobj.h>
#include <versionhelpers.h>
#endif

#if USE_SDL
#include <SDL3/SDL.h>
#endif

HINSTANCE                       hGlobalInstance;

#if USE_WINSVC
static SERVICE_STATUS_HANDLE    statusHandle;
static jmp_buf                  exitBuf;
#endif

static atomic_int               shouldExit;
static atomic_int               errorEntered;

static LARGE_INTEGER            timer_freq;
static DWORD                    main_thread_id;

static cvar_t                   *sys_exitonerror;

cvar_t  *sys_basedir;
cvar_t  *sys_libdir;
cvar_t  *sys_homedir;
#ifdef _DEBUG
cvar_t  *sys_debugprint;
#endif

/*
===============================================================================

CONSOLE I/O

===============================================================================
*/

#if USE_SYSCON

#define MAX_CONSOLE_INPUT_EVENTS    16

static HANDLE   hinput = INVALID_HANDLE_VALUE;
static HANDLE   houtput = INVALID_HANDLE_VALUE;

static commandPrompt_t  sys_con;
static int              sys_hidden;
static bool             gotConsole;

static void write_console_data(const char *data, size_t len)
{
    DWORD res;
    WriteFile(houtput, data, len, &res, NULL);
}

static void hide_console_input(void)
{
    CONSOLE_SCREEN_BUFFER_INFO info;

    if (!sys_hidden && GetConsoleScreenBufferInfo(houtput, &info)) {
        size_t len = strlen(sys_con.inputLine.text);
        COORD pos = { 0, info.dwCursorPosition.Y };
        DWORD res = min(len + 1, info.dwSize.X);
        FillConsoleOutputCharacter(houtput, ' ', res, pos, &res);
        SetConsoleCursorPosition(houtput, pos);
    }
    sys_hidden++;
}

static void show_console_input(void)
{
    CONSOLE_SCREEN_BUFFER_INFO info;

    if (sys_hidden && !--sys_hidden && GetConsoleScreenBufferInfo(houtput, &info)) {
        inputField_t *f = &sys_con.inputLine;
        size_t pos = f->cursorPos;
        char visible[MAX_FIELD_TEXT];
        Q_strlcpy(visible, f->text, sizeof(visible));
        Console_MaskInput(visible);
        char *text = visible;

        // update line width after resize
        f->visibleChars = info.dwSize.X - 1;

        // scroll horizontally
        if (pos >= f->visibleChars) {
            pos = f->visibleChars - 1;
            text += f->cursorPos - pos;
        }

        size_t len = strlen(text);
        DWORD res, nch = min(len, f->visibleChars);
        WriteConsoleOutputCharacterA(houtput,  "]",   1, (COORD){ 0, info.dwCursorPosition.Y }, &res);
        WriteConsoleOutputCharacterA(houtput, text, nch, (COORD){ 1, info.dwCursorPosition.Y }, &res);
        SetConsoleCursorPosition(houtput, (COORD){ pos + 1, info.dwCursorPosition.Y });
    }
}

static void console_delete(inputField_t *f)
{
    if (f->text[f->cursorPos]) {
        hide_console_input();
        memmove(f->text + f->cursorPos, f->text + f->cursorPos + 1, sizeof(f->text) - f->cursorPos - 1);
        show_console_input();
    }
}

static void console_move_cursor(inputField_t *f, size_t pos)
{
    size_t oldpos = f->cursorPos;
    f->cursorPos = pos = min(pos, f->maxChars - 1);

    if (oldpos < f->visibleChars && pos < f->visibleChars) {
        CONSOLE_SCREEN_BUFFER_INFO info;
        if (GetConsoleScreenBufferInfo(houtput, &info)) {
            SetConsoleCursorPosition(houtput, (COORD){ pos + 1, info.dwCursorPosition.Y });
        }
    } else {
        hide_console_input();
        show_console_input();
    }
}

static void console_move_right(inputField_t *f)
{
    if (f->text[f->cursorPos] && f->cursorPos < f->maxChars - 1) {
        console_move_cursor(f, f->cursorPos + 1);
    }
}

static void console_move_left(inputField_t *f)
{
    if (f->cursorPos > 0) {
        console_move_cursor(f, f->cursorPos - 1);
    }
}

static void scroll_console_window(int key)
{
    CONSOLE_SCREEN_BUFFER_INFO info;
    if (GetConsoleScreenBufferInfo(houtput, &info)) {
        int lo = -info.srWindow.Top;
        int hi = max(info.dwCursorPosition.Y - info.srWindow.Bottom, 0);
        int page = info.srWindow.Bottom - info.srWindow.Top + 1;
        int rows = 0;
        switch (key) {
            case VK_HOME: rows = lo; break;
            case VK_END:  rows = hi; break;
            case VK_PRIOR: rows = max(-page, lo); break;
            case VK_NEXT:  rows = min( page, hi); break;
        }
        if (rows)
            SetConsoleWindowInfo(houtput, FALSE, &(SMALL_RECT){ .Top = rows, .Bottom = rows });
    }
}

static void clear_console_window(void)
{
    CONSOLE_SCREEN_BUFFER_INFO info;

    if (sys_hidden)
        scroll_console_window(VK_END);

    hide_console_input();
    if (GetConsoleScreenBufferInfo(houtput, &info)) {
        COORD pos = { 0, info.srWindow.Top };
        DWORD res = (info.srWindow.Bottom - info.srWindow.Top) * info.dwSize.X;
        FillConsoleOutputCharacter(houtput, ' ', res, pos, &res);
        SetConsoleCursorPosition(houtput, pos);
    }
    show_console_input();
}

/*
================
Sys_ConsoleInput
================
*/
void Sys_RunConsole(void)
{
    INPUT_RECORD    recs[MAX_CONSOLE_INPUT_EVENTS];
    int             i, ch;
    DWORD           numread, numevents;
    inputField_t    *f = &sys_con.inputLine;
    prompt_submission_t submission;
    const char      *echo;

    if (hinput == INVALID_HANDLE_VALUE) {
        return;
    }

    if (!gotConsole) {
        return;
    }

    while (1) {
        if (!GetNumberOfConsoleInputEvents(hinput, &numevents)) {
            Com_EPrintf("Error %lu getting number of console events.\n", GetLastError());
            gotConsole = false;
            return;
        }

        if (numevents < 1)
            break;
        if (numevents > MAX_CONSOLE_INPUT_EVENTS) {
            numevents = MAX_CONSOLE_INPUT_EVENTS;
        }

        if (!ReadConsoleInput(hinput, recs, numevents, &numread)) {
            Com_EPrintf("Error %lu reading console input.\n", GetLastError());
            gotConsole = false;
            return;
        }

        for (i = 0; i < numread; i++) {
            if (recs[i].EventType == WINDOW_BUFFER_SIZE_EVENT) {
                // determine terminal width
                COORD size = recs[i].Event.WindowBufferSizeEvent.dwSize;
                WORD width = size.X;

                if (width < 2) {
                    Com_EPrintf("Invalid console buffer width.\n");
                    continue;
                }

                // figure out input line width
                if (width != sys_con.widthInChars) {
                    sys_con.widthInChars = width;
                    sys_con.inputLine.visibleChars = 0; // force refresh
                }

                Com_DPrintf("System console resized (%d cols, %d rows).\n", size.X, size.Y);
                continue;
            }
            if (recs[i].EventType != KEY_EVENT) {
                continue;
            }

            if (!recs[i].Event.KeyEvent.bKeyDown) {
                continue;
            }

            WORD key = recs[i].Event.KeyEvent.wVirtualKeyCode;
            DWORD mod = recs[i].Event.KeyEvent.dwControlKeyState;
            size_t pos;

            if (key != VK_TAB && key != VK_SHIFT)
                Prompt_ClearCompletion(&sys_con);

            if (mod & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED)) {
                switch (key) {
                case 'A':
                    console_move_cursor(f, 0);
                    break;
                case 'E':
                    console_move_cursor(f, strlen(f->text));
                    break;

                case 'B':
                    console_move_left(f);
                    break;
                case 'F':
                    console_move_right(f);
                    break;

                case 'C':
                    GenerateConsoleCtrlEvent(CTRL_C_EVENT, 0);
                    break;

                case 'D':
                    console_delete(f);
                    break;

                case 'W':
                    pos = f->cursorPos;
                    while (pos > 0 && f->text[pos - 1] <= ' ') {
                        pos--;
                    }
                    while (pos > 0 && f->text[pos - 1] > ' ') {
                        pos--;
                    }
                    if (pos < f->cursorPos) {
                        hide_console_input();
                        memmove(f->text + pos, f->text + f->cursorPos, sizeof(f->text) - f->cursorPos);
                        f->cursorPos = pos;
                        show_console_input();
                    }
                    break;

                case 'U':
                    if (f->cursorPos > 0) {
                        hide_console_input();
                        memmove(f->text, f->text + f->cursorPos, sizeof(f->text) - f->cursorPos);
                        f->cursorPos = 0;
                        show_console_input();
                    }
                    break;

                case 'K':
                    if (f->text[f->cursorPos]) {
                        hide_console_input();
                        f->text[f->cursorPos] = 0;
                        show_console_input();
                    }
                    break;

                case 'L':
                    clear_console_window();
                    break;

                case 'N':
                    hide_console_input();
                    Prompt_HistoryDown(&sys_con);
                    show_console_input();
                    break;

                case 'P':
                    hide_console_input();
                    Prompt_HistoryUp(&sys_con);
                    show_console_input();
                    break;

                case 'R':
                    hide_console_input();
                    Prompt_CompleteHistory(&sys_con, false);
                    show_console_input();
                    break;

                case 'S':
                    hide_console_input();
                    Prompt_CompleteHistory(&sys_con, true);
                    show_console_input();
                    break;

                case VK_HOME:
                case VK_END:
                    scroll_console_window(key);
                    break;
                }
                continue;
            }

            if (mod & (LEFT_ALT_PRESSED | RIGHT_ALT_PRESSED)) {
                switch (key) {
                case 'B':
                    pos = f->cursorPos;
                    while (pos > 0 && f->text[pos - 1] <= ' ') {
                        pos--;
                    }
                    while (pos > 0 && f->text[pos - 1] > ' ') {
                        pos--;
                    }
                    console_move_cursor(f, pos);
                    break;

                case 'F':
                    pos = f->cursorPos;
                    while (f->text[pos] && f->text[pos] <= ' ') {
                        pos++;
                    }
                    while (f->text[pos] > ' ') {
                        pos++;
                    }
                    console_move_cursor(f, pos);
                    break;
                }
                continue;
            }

            switch (key) {
            case VK_UP:
                hide_console_input();
                Prompt_HistoryUp(&sys_con);
                show_console_input();
                break;

            case VK_DOWN:
                hide_console_input();
                Prompt_HistoryDown(&sys_con);
                show_console_input();
                break;

            case VK_PRIOR:
            case VK_NEXT:
                scroll_console_window(key);
                break;

            case VK_RETURN:
                hide_console_input();
                echo = Prompt_Action(&sys_con, &submission);
                if (echo) {
                    const char *command = submission.text;
                    Sys_Printf("]%s\n", echo + (*echo == '\\' || *echo == '/'));
                    Cbuf_AddText(&cmd_buffer, command + (*command == '\\' || *command == '/'));
                    Cbuf_AddText(&cmd_buffer, "\n");
                } else {
                    write_console_data("]\n", 2);
                }
                show_console_input();
                break;

            case VK_BACK:
                if (f->cursorPos > 0) {
                    if (f->text[f->cursorPos] == 0 && f->cursorPos < f->visibleChars) {
                        f->text[--f->cursorPos] = 0;
                        write_console_data("\b \b", 3);
                    } else {
                        hide_console_input();
                        memmove(f->text + f->cursorPos - 1, f->text + f->cursorPos, sizeof(f->text) - f->cursorPos);
                        f->cursorPos--;
                        show_console_input();
                    }
                }
                break;

            case VK_DELETE:
                console_delete(f);
                break;

            case VK_END:
                console_move_cursor(f, strlen(f->text));
                break;
            case VK_HOME:
                console_move_cursor(f, 0);
                break;

            case VK_RIGHT:
                console_move_right(f);
                break;
            case VK_LEFT:
                console_move_left(f);
                break;

            case VK_TAB:
                hide_console_input();
                Prompt_CompleteCommand(&sys_con, false, (mod & SHIFT_PRESSED) != 0);
                show_console_input();
                break;

            default:
                ch = recs[i].Event.KeyEvent.uChar.AsciiChar;
                if (ch < 32) {
                    break;
                }
                hide_console_input();
                if (f->cursorPos == f->maxChars - 1) {
                    // buffer limit reached, replace the character under
                    // cursor. replace without moving cursor to prevent
                    // newline when cursor is at the rightmost column.
                    f->text[f->cursorPos + 0] = ch;
                    f->text[f->cursorPos + 1] = 0;
                } else {
                    memmove(f->text + f->cursorPos + 1, f->text + f->cursorPos, sizeof(f->text) - f->cursorPos - 1);
                    f->text[f->cursorPos++] = ch;
                    f->text[f->maxChars] = 0;
                }
                show_console_input();
                break;
            }
        }
    }
}

void Sys_LoadHistory(void)
{
    if (gotConsole && sys_history && sys_history->integer > 0) {
        Prompt_LoadHistory(&sys_con, SYS_HISTORYFILE_NAME);
    }
}

void Sys_SaveHistory(void)
{
    if (gotConsole && sys_history && sys_history->integer > 0) {
        Prompt_SaveHistory(&sys_con, SYS_HISTORYFILE_NAME, sys_history->integer);
    }
    Prompt_Clear(&sys_con);
}

#define FOREGROUND_BLACK    0
#define FOREGROUND_WHITE    (FOREGROUND_BLUE|FOREGROUND_GREEN|FOREGROUND_RED)

static const WORD textColors[8] = {
    FOREGROUND_BLACK,
    FOREGROUND_RED,
    FOREGROUND_GREEN,
    FOREGROUND_RED | FOREGROUND_GREEN,
    FOREGROUND_BLUE,
    FOREGROUND_BLUE | FOREGROUND_GREEN,
    FOREGROUND_RED | FOREGROUND_BLUE,
    FOREGROUND_WHITE
};

void Sys_SetConsoleColor(color_index_t color)
{
    CONSOLE_SCREEN_BUFFER_INFO info;
    WORD    attr, w;

    if (houtput == INVALID_HANDLE_VALUE) {
        return;
    }

    if (!gotConsole) {
        return;
    }

    if (!GetConsoleScreenBufferInfo(houtput, &info)) {
        return;
    }

    attr = info.wAttributes & ~FOREGROUND_WHITE;

    switch (color) {
    case COLOR_INDEX_NONE:
        w = attr | FOREGROUND_WHITE;
        break;
    case COLOR_INDEX_ALT:
        w = attr | FOREGROUND_GREEN;
        break;
    default:
        w = attr | textColors[color & 7];
        break;
    }

    if (color != COLOR_INDEX_NONE) {
        hide_console_input();
    }
    SetConsoleTextAttribute(houtput, w);
    if (color == COLOR_INDEX_NONE) {
        show_console_input();
    }
}

#ifdef _DEBUG
// hack'd version of OutputDebugStringA that can
// be given a specific size rather than strlen'ing the input
static void __stdcall QOutputDebugStringA(LPCSTR lpOutputString, size_t len)
{
    ULONG_PTR args[2];
    args[0] = (ULONG_PTR)len;
    args[1] = (ULONG_PTR)lpOutputString;
 
    __try
    {
        RaiseException(DBG_PRINTEXCEPTION_C, 0, 2, args);
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
    }
}
#endif

/*
================
Sys_ConsoleOutput

Print text to the dedicated console
================
*/
void Sys_ConsoleOutput(const char *text, size_t len)
{
#ifdef _DEBUG
    if (sys_debugprint && sys_debugprint->integer) {
        QOutputDebugStringA(text, len);
        QOutputDebugStringA("\r\n", 2);
    }
#endif

    if (!houtput || houtput == INVALID_HANDLE_VALUE) {
        return;
    }

    if (!len) {
        return;
    }

    if (!gotConsole) {
        write_console_data(text, len);
    } else {
        static bool hack = false;

        if (!hack) {
            hide_console_input();
            hack = true;
        }

        write_console_data(text, len);

        if (text[len - 1] == '\n') {
            show_console_input();
            hack = false;
        }
    }
}

void Sys_SetConsoleTitle(const char *title)
{
    if (gotConsole) {
        SetConsoleTitleA(title);
    }
}

static HICON sys_console_icon_big;
static HICON sys_console_icon_small;

static HICON sys_create_hicon_from_rgba(const uint8_t *rgba, int size)
{
    if (!rgba || size <= 0)
        return NULL;

    BITMAPV5HEADER bi;
    memset(&bi, 0, sizeof(bi));
    bi.bV5Size        = sizeof(bi);
    bi.bV5Width       = size;
    bi.bV5Height      = -size;
    bi.bV5Planes      = 1;
    bi.bV5BitCount    = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask     = 0x00FF0000u;
    bi.bV5GreenMask   = 0x0000FF00u;
    bi.bV5BlueMask    = 0x000000FFu;
    bi.bV5AlphaMask   = 0xFF000000u;

    HDC hdc = GetDC(NULL);
    if (!hdc)
        return NULL;

    void *bits = NULL;
    HBITMAP color_bmp = CreateDIBSection(hdc, (const BITMAPINFO *)&bi, DIB_RGB_COLORS, &bits, NULL, 0);
    ReleaseDC(NULL, hdc);
    if (!color_bmp || !bits) {
        if (color_bmp)
            DeleteObject(color_bmp);
        return NULL;
    }

    uint8_t *dst = (uint8_t *)bits;
    size_t count = (size_t)size * (size_t)size;
    for (size_t i = 0; i < count; i++) {
        dst[i * 4 + 0] = rgba[i * 4 + 2];
        dst[i * 4 + 1] = rgba[i * 4 + 1];
        dst[i * 4 + 2] = rgba[i * 4 + 0];
        dst[i * 4 + 3] = rgba[i * 4 + 3];
    }

    HBITMAP mask_bmp = CreateBitmap(size, size, 1, 1, NULL);
    ICONINFO ii;
    memset(&ii, 0, sizeof(ii));
    ii.fIcon    = TRUE;
    ii.hbmColor = color_bmp;
    ii.hbmMask  = mask_bmp;
    HICON icon = mask_bmp ? CreateIconIndirect(&ii) : NULL;

    if (mask_bmp)
        DeleteObject(mask_bmp);
    DeleteObject(color_bmp);
    return icon;
}

void Sys_ApplyConsoleTheme(void)
{
    if (!gotConsole)
        return;

    const fntech2_game_profile_t *profile = Com_ActiveGameProfile();
    fntech2_console_theme_t theme;
    Com_GameIcon_GetProfileTheme(profile, &theme);

    char title[128];
    Com_GameIcon_FormatWindowTitle(profile, FNTECH2_ICON_MODE_BUILTIN, COM_DEDICATED,
                                   title, sizeof(title));
    SetConsoleTitleA(title);

    HWND con_wnd = GetConsoleWindow();
    if (con_wnd) {
        // Apply high-DPI profile emblem to the console titlebar and taskbar.
        uint8_t *rgba_big = Z_Malloc(64u * 64u * 4u);
        uint8_t *rgba_sm  = Z_Malloc(32u * 32u * 4u);
        const char *install_dir = (sys_basedir && sys_basedir->string[0]) ? sys_basedir->string : NULL;
        if (Com_GameIcon_RenderRGBA(profile, FNTECH2_ICON_MODE_BUILTIN, install_dir, 64, rgba_big)) {
            HICON hbig = sys_create_hicon_from_rgba(rgba_big, 64);
            if (hbig) {
                HICON old_big = sys_console_icon_big;
                sys_console_icon_big = hbig;
                SendMessageA(con_wnd, WM_SETICON, ICON_BIG, (LPARAM)hbig);
                if (old_big)
                    DestroyIcon(old_big);
            }
        }
        if (Com_GameIcon_RenderRGBA(profile, FNTECH2_ICON_MODE_BUILTIN, install_dir, 32, rgba_sm)) {
            HICON hsm = sys_create_hicon_from_rgba(rgba_sm, 32);
            if (hsm) {
                HICON old_sm = sys_console_icon_small;
                sys_console_icon_small = hsm;
                SendMessageA(con_wnd, WM_SETICON, ICON_SMALL, (LPARAM)hsm);
                if (old_sm)
                    DestroyIcon(old_sm);
            }
        }
        Z_Free(rgba_big);
        Z_Free(rgba_sm);

        // Apply Windows 10/11 dark titlebar & subtle profile-colored caption accent when available.
        typedef HRESULT (WINAPI *pfnDwmSetWindowAttribute)(HWND, DWORD, LPCVOID, DWORD);
        HMODULE dwm = LoadLibraryA("dwmapi.dll");
        if (dwm) {
            pfnDwmSetWindowAttribute set_attr =
                (pfnDwmSetWindowAttribute)(uintptr_t)GetProcAddress(dwm, "DwmSetWindowAttribute");
            if (set_attr) {
                BOOL dark = TRUE;
                set_attr(con_wnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));
                COLORREF caption = RGB(theme.caption_rgb[0], theme.caption_rgb[1], theme.caption_rgb[2]);
                COLORREF border  = RGB(theme.accent_rgb[0],  theme.accent_rgb[1],  theme.accent_rgb[2]);
                set_attr(con_wnd, 35 /* DWMWA_CAPTION_COLOR */, &caption, sizeof(caption));
                set_attr(con_wnd, 34 /* DWMWA_BORDER_COLOR */,  &border,  sizeof(border));
            }
            FreeLibrary(dwm);
        }
    }

    // Enable subtle VT truecolor styling on real consoles (never on redirected pipes).
    DWORD out_mode = 0;
    if (houtput != INVALID_HANDLE_VALUE && GetConsoleMode(houtput, &out_mode)) {
#ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
#define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
#endif
        SetConsoleMode(houtput, out_mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    }
}

static BOOL WINAPI Sys_ConsoleCtrlHandler(DWORD dwCtrlType)
{
    if (atomic_load(&errorEntered)) {
        exit(1);
    }
    atomic_store(&shouldExit, TRUE);
    Sleep(INFINITE);
    return TRUE;
}

static bool is_console_candidate(HANDLE handle)
{
    if (!handle || handle == INVALID_HANDLE_VALUE)
        return false;
    DWORD type = GetFileType(handle);
    return type != FILE_TYPE_DISK && type != FILE_TYPE_PIPE;
}

static void Sys_ConsoleInit(void)
{
    CONSOLE_SCREEN_BUFFER_INFO info;
    DWORD mode;
    WORD width;

#if USE_WINSVC
    if (statusHandle) {
        return;
    }
#endif

#if USE_CLIENT
    if (!AllocConsole()) {
        Com_EPrintf("Couldn't create system console.\n");
        return;
    }
    freopen("CONOUT$", "w", stdout);
    freopen("CONOUT$", "w", stderr);
#endif

    hinput = GetStdHandle(STD_INPUT_HANDLE);
    houtput = GetStdHandle(STD_OUTPUT_HANDLE);

    // The interactive prompt needs both console handles. Keep plain output
    // available to log files and pipes through Sys_ConsoleOutput.
    if (!is_console_candidate(houtput) || !is_console_candidate(hinput))
        return;

    if (!GetConsoleScreenBufferInfo(houtput, &info)) {
        Com_EPrintf("Couldn't get console buffer info.\n");
        return;
    }

    // determine terminal width
    width = info.dwSize.X;
    if (width < 2) {
        Com_EPrintf("Invalid console buffer width.\n");
        return;
    }

    if (!GetConsoleMode(hinput, &mode)) {
        Com_EPrintf("Couldn't get console input mode.\n");
        return;
    }

    mode &= ~(ENABLE_PROCESSED_INPUT | ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT);
    mode |= ENABLE_WINDOW_INPUT;
    if (!SetConsoleMode(hinput, mode)) {
        Com_EPrintf("Couldn't set console input mode.\n");
        return;
    }

    SetConsoleTitleA(PRODUCT " console");
    SetConsoleCtrlHandler(Sys_ConsoleCtrlHandler, TRUE);

    sys_con.widthInChars = width;
    sys_con.printf = Sys_Printf;
    gotConsole = true;

    // figure out input line width
    IF_Init(&sys_con.inputLine, width - 1, MAX_FIELD_TEXT - 1);

    Com_DPrintf("System console initialized (%d cols, %d rows).\n",
                info.dwSize.X, info.dwSize.Y);
}

#endif // USE_SYSCON

/*
===============================================================================

SERVICE CONTROL

===============================================================================
*/

#if USE_WINSVC

static void Sys_InstallService_f(void)
{
    char servicePath[1024];
    char serviceName[256];
    SC_HANDLE scm, service;
    DWORD length;
    char *commandline;

    if (Cmd_Argc() < 2) {
        Com_Printf("Usage: %s <servicename> [+command ...]\n"
                   "Example: %s deathmatch +set net_port 27910 +map q2dm1\n",
                   Cmd_Argv(0), Cmd_Argv(0));
        return;
    }

    scm = OpenSCManager(NULL, SERVICES_ACTIVE_DATABASE, SC_MANAGER_ALL_ACCESS);
    if (!scm) {
        Com_EPrintf("Couldn't open Service Control Manager: %s\n", Sys_ErrorString(GetLastError()));
        return;
    }

    Q_concat(serviceName, sizeof(serviceName), PRODUCT " - ", Cmd_Argv(1));

    char exePath[MAX_PATH];
    length = GetModuleFileNameA(NULL, exePath, sizeof(exePath));
    if (!length || length >= sizeof(exePath)) {
        Com_EPrintf("Couldn't get module file name: %s\n", Sys_ErrorString(GetLastError()));
        goto fail;
    }
    commandline = Cmd_RawArgsFrom(2);
    if (Q_snprintf(servicePath, sizeof(servicePath), "\"%s\" -service %s",
                   exePath, commandline) >= sizeof(servicePath)) {
        Com_Printf("Oversize service command line.\n");
        goto fail;
    }

    service = CreateServiceA(scm, serviceName, serviceName, SERVICE_START,
                             SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START,
                             SERVICE_ERROR_IGNORE, servicePath,
                             NULL, NULL, NULL, NULL, NULL);
    if (!service) {
        Com_EPrintf("Couldn't create service: %s\n", Sys_ErrorString(GetLastError()));
        goto fail;
    }

    Com_Printf("Service created successfully.\n");

    CloseServiceHandle(service);

fail:
    CloseServiceHandle(scm);
}

static void Sys_DeleteService_f(void)
{
    char serviceName[256];
    SC_HANDLE scm, service;

    if (Cmd_Argc() < 2) {
        Com_Printf("Usage: %s <servicename>\n", Cmd_Argv(0));
        return;
    }

    scm = OpenSCManager(NULL, SERVICES_ACTIVE_DATABASE, SC_MANAGER_ALL_ACCESS);
    if (!scm) {
        Com_EPrintf("Couldn't open Service Control Manager: %s\n", Sys_ErrorString(GetLastError()));
        return;
    }

    Q_concat(serviceName, sizeof(serviceName), PRODUCT " - ", Cmd_Argv(1));

    service = OpenServiceA(scm, serviceName, DELETE);
    if (!service) {
        Com_EPrintf("Couldn't open service: %s\n", Sys_ErrorString(GetLastError()));
        goto fail;
    }

    if (!DeleteService(service)) {
        Com_EPrintf("Couldn't delete service: %s\n", Sys_ErrorString(GetLastError()));
    } else {
        Com_Printf("Service deleted successfully.\n");
    }

    CloseServiceHandle(service);

fail:
    CloseServiceHandle(scm);
}

#endif // USE_WINSVC

/*
===============================================================================

MISC

===============================================================================
*/

/*
================
Sys_Error
================
*/
void Sys_Error(const char *error, ...)
{
    va_list     argptr;
    char        text[MAXERRORMSG];

    va_start(argptr, error);
    Q_vsnprintf(text, sizeof(text), error, argptr);
    va_end(argptr);

#if USE_REF
    if (vid && vid->fatal_shutdown)
        vid->fatal_shutdown();
#endif

#if USE_CLIENT
    Win_Shutdown();
#endif

#if USE_SYSCON
    Sys_SetConsoleColor(COLOR_INDEX_RED);
    Sys_Printf("********************\n"
               "FATAL: %s\n"
               "********************\n", text);
    Sys_SetConsoleColor(COLOR_INDEX_NONE);
#endif

#if USE_WINSVC
    if (statusHandle)
        longjmp(exitBuf, 1);
#endif

    atomic_store(&errorEntered, TRUE);

    if (atomic_load(&shouldExit) || (sys_exitonerror && sys_exitonerror->integer) || Com_IsHeadless())
        exit(1);

#if USE_SYSCON
    if (gotConsole) {
        DWORD list;
        if (GetConsoleProcessList(&list, 1) > 1)
            exit(1);
        hide_console_input();
        SetConsoleMode(hinput, ENABLE_PROCESSED_INPUT);
        Sys_Printf("Press Ctrl+C to exit.\n");
        Sleep(INFINITE);
    }
#endif

    MessageBoxA(NULL, text, PRODUCT " Fatal Error", MB_ICONERROR | MB_OK);
    exit(1);
}

/*
================
Sys_Quit

This function never returns.
================
*/
void Sys_Quit(void)
{
#if USE_SDL
    SDL_Quit();
#endif

#if USE_WINSVC
    if (statusHandle)
        longjmp(exitBuf, 1);
#endif

    exit(0);
}

void Sys_DebugBreak(void)
{
    DebugBreak();
}

bool Sys_IsMainThread(void)
{
    return GetCurrentThreadId() == main_thread_id;
}

bool Sys_IsHeadlessSession(void)
{
    HWINSTA winsta = GetProcessWindowStation();
    if (winsta) {
        USEROBJECTFLAGS uof;
        DWORD needed = 0;
        if (GetUserObjectInformationA(winsta, UOI_FLAGS, &uof, sizeof(uof), &needed) &&
            !(uof.dwFlags & WSF_VISIBLE)) {
            return true;
        }
    }

    HDESK own_desk = GetThreadDesktop(GetCurrentThreadId());
    HDESK input_desk = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    if (own_desk && input_desk) {
        WCHAR own_name[128] = { 0 };
        WCHAR input_name[128] = { 0 };
        DWORD own_len = 0, input_len = 0;
        bool offscreen = false;
        if (GetUserObjectInformationW(own_desk, UOI_NAME, own_name, sizeof(own_name), &own_len) &&
            GetUserObjectInformationW(input_desk, UOI_NAME, input_name, sizeof(input_name), &input_len)) {
            // Treat custom offscreen/sandbox desktops as headless while avoiding
            // false positives if the user's normal "Default" desktop is momentarily
            // behind a UAC or lock-screen ("Winlogon") desktop at startup.
            if (_wcsicmp(own_name, L"Default") != 0 && _wcsicmp(own_name, input_name) != 0)
                offscreen = true;
        }
        CloseDesktop(input_desk);
        if (offscreen)
            return true;
    } else if (input_desk) {
        CloseDesktop(input_desk);
    }

    return false;
}

bool Sys_GetProcessAvailableVirtualBytes(uint64_t *avail_va, uint64_t *total_va)
{
    MEMORYSTATUSEX ms;
    memset(&ms, 0, sizeof(ms));
    ms.dwLength = sizeof(ms);
    if (!GlobalMemoryStatusEx(&ms))
        return false;

    if (avail_va)
        *avail_va = (uint64_t)ms.ullAvailVirtual;
    if (total_va)
        *total_va = (uint64_t)ms.ullTotalVirtual;
    return true;
}

bool Sys_GetExecutableDir(char *out, size_t size)
{
    if (!out || size == 0)
        return false;
    out[0] = '\0';

    WCHAR wpath[MAX_OSPATH];
    DWORD wlen = GetModuleFileNameW(NULL, wpath, (DWORD)q_countof(wpath));
    if (wlen == 0 || wlen >= q_countof(wpath))
        return false;

    int utf8_len = WideCharToMultiByte(CP_UTF8, 0, wpath, -1, out, (int)size, NULL, NULL);
    if (utf8_len <= 0) {
        out[0] = '\0';
        return false;
    }

    char *slash = strrchr(out, '\\');
    char *fslash = strrchr(out, '/');
    if (fslash && (!slash || fslash > slash))
        slash = fslash;
    if (!slash) {
        out[0] = '\0';
        return false;
    }
    if (slash > out && slash[-1] == ':')
        slash[1] = '\0';
    else
        *slash = '\0';
    return true;
}

bool Sys_IsSteamDeck(void)
{
    const char *deck = getenv("SteamDeck");
    if (deck && (!strcmp(deck, "1") || !Q_stricmp(deck, "true")))
        return true;
    const char *gpui = getenv("STEAM_GAMEPADUI");
    if (gpui && (!strcmp(gpui, "1") || !Q_stricmp(gpui, "true")))
        return true;
    return false;
}

bool Sys_IsSteamOSGamingMode(void)
{
    const char *gpui = getenv("STEAM_GAMEPADUI");
    if (gpui && (!strcmp(gpui, "1") || !Q_stricmp(gpui, "true")))
        return true;
    const char *gamescope = getenv("GAMESCOPE_WAYLAND_DISPLAY");
    if (gamescope && gamescope[0])
        return true;
    return false;
}

static bool sys_get_known_folder_utf8(const KNOWNFOLDERID *fid, const char *suffix,
                                      char *out, size_t size)
{
    if (!out || size == 0)
        return false;
    out[0] = '\0';

    PWSTR wpath = NULL;
    HRESULT hr = SHGetKnownFolderPath(fid, KF_FLAG_CREATE | KF_FLAG_INIT, NULL, &wpath);
    if (!SUCCEEDED(hr) || !wpath) {
        if (wpath)
            CoTaskMemFree(wpath);
        return false;
    }

    char base[MAX_OSPATH];
    int n = WideCharToMultiByte(CP_UTF8, 0, wpath, -1, base, (int)sizeof(base), NULL, NULL);
    CoTaskMemFree(wpath);
    if (n <= 0)
        return false;

    for (char *p = base; *p; ++p) {
        if (*p == '\\')
            *p = '/';
    }

    if (suffix && suffix[0]) {
        if (Q_snprintf(out, size, "%s/%s", base, suffix) >= size) {
            out[0] = '\0';
            return false;
        }
    } else {
        if (Q_strlcpy(out, base, size) >= size) {
            out[0] = '\0';
            return false;
        }
    }
    return true;
}

bool Sys_GetCacheDir(char *out, size_t size)
{
    if (sys_get_known_folder_utf8(&FOLDERID_LocalAppData, "fnTech2/Cache", out, size))
        return true;
    const char *local_app = getenv("LOCALAPPDATA");
    if (local_app && local_app[0]) {
        if (Q_snprintf(out, size, "%s/fnTech2/Cache", local_app) < size) {
            for (char *p = out; *p; ++p) {
                if (*p == '\\')
                    *p = '/';
            }
            return true;
        }
    }
    return false;
}

bool Sys_GetPicturesDir(char *out, size_t size)
{
    return sys_get_known_folder_utf8(&FOLDERID_Pictures, "fnTech2", out, size);
}

bool Sys_GetVideosDir(char *out, size_t size)
{
    return sys_get_known_folder_utf8(&FOLDERID_Videos, "fnTech2", out, size);
}

bool Sys_OpenFolderInFileManager(const char *path, char *err_buf, size_t err_size)
{
    if (err_buf && err_size > 0)
        err_buf[0] = '\0';

#if !USE_CLIENT
    (void)path;
    if (err_buf && err_size > 0)
        Q_strlcpy(err_buf, "File manager commands are disabled on dedicated servers.", err_size);
    return false;
#else
    if (COM_DEDICATED) {
        if (err_buf && err_size > 0)
            Q_strlcpy(err_buf, "File manager commands are disabled on dedicated servers.", err_size);
        return false;
    }
    if (Sys_IsSteamOSGamingMode()) {
        if (err_buf && err_size > 0)
            Q_strlcpy(err_buf, "File manager commands are disabled in SteamOS Gaming Mode.", err_size);
        return false;
    }
    if (Sys_IsHeadlessSession()) {
        if (err_buf && err_size > 0)
            Q_strlcpy(err_buf, "File manager commands are disabled in headless mode.", err_size);
        return false;
    }
    if (!path || !path[0] || strstr(path, "..")) {
        if (err_buf && err_size > 0)
            Q_strlcpy(err_buf, "Refused invalid folder path.", err_size);
        return false;
    }

    char win_path[MAX_OSPATH];
    if (Q_strlcpy(win_path, path, sizeof(win_path)) >= sizeof(win_path)) {
        if (err_buf && err_size > 0)
            Q_strlcpy(err_buf, "Folder path is too long.", err_size);
        return false;
    }
    for (char *p = win_path; *p; ++p) {
        if (*p == '/')
            *p = '\\';
    }

    WCHAR wpath[MAX_OSPATH];
    if (MultiByteToWideChar(CP_UTF8, 0, win_path, -1, wpath, (int)q_countof(wpath)) <= 0) {
        if (err_buf && err_size > 0)
            Q_strlcpy(err_buf, "Failed to encode folder path.", err_size);
        return false;
    }

    DWORD attrs = GetFileAttributesW(wpath);
    if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY)) {
        if (err_buf && err_size > 0)
            Q_strlcpy(err_buf, "Target path does not exist or is not a directory.", err_size);
        return false;
    }

    HINSTANCE res = ShellExecuteW(NULL, L"open", wpath, NULL, NULL, SW_SHOWNORMAL);
    if ((INT_PTR)res <= 32) {
        if (err_buf && err_size > 0)
            Q_snprintf(err_buf, err_size, "ShellExecuteW failed (code %d).", (int)(INT_PTR)res);
        return false;
    }
    return true;
#endif
}

void Sys_ReleaseFreeHeapMemory(void)
{
    (void)_heapmin();
}

unsigned Sys_Milliseconds(void)
{
    LARGE_INTEGER tm;
    QueryPerformanceCounter(&tm);
    const uint64_t q = (uint64_t)tm.QuadPart;
    const uint64_t f = (uint64_t)timer_freq.QuadPart;
    if (!f)
        return 0u;
    return (unsigned)((q / f) * 1000ULL + ((q % f) * 1000ULL) / f);
}

uint64_t Sys_Microseconds(void)
{
    LARGE_INTEGER tm;
    QueryPerformanceCounter(&tm);
    const uint64_t q = (uint64_t)tm.QuadPart;
    const uint64_t f = (uint64_t)timer_freq.QuadPart;
    if (!f)
        return 0;
    return (q / f) * 1000000ULL + ((q % f) * 1000000ULL) / f;
}

void Sys_AddDefaultConfig(void)
{
}

void Sys_Sleep(int msec)
{
    Sleep(msec);
}

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

static HANDLE sys_get_hires_timer(void)
{
    static HANDLE hires_timer = NULL;
    static bool hires_timer_init = false;
    if (!hires_timer_init) {
        hires_timer_init = true;
        hires_timer = CreateWaitableTimerExW(NULL, NULL,
                                             CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                             TIMER_ALL_ACCESS);
    }
    return hires_timer;
}

void Sys_SleepCoarseMicroseconds(uint64_t usec)
{
    if (usec == 0)
        return;

    HANDLE hires_timer = sys_get_hires_timer();
    if (hires_timer) {
        LARGE_INTEGER due;
        due.QuadPart = -(LONGLONG)(usec * 10ULL);
        if (SetWaitableTimer(hires_timer, &due, 0, NULL, NULL, FALSE)) {
            WaitForSingleObject(hires_timer, INFINITE);
            return;
        }
    }
    DWORD sleep_ms = (DWORD)(usec / 1000ULL);
    Sleep(sleep_ms > 0 ? sleep_ms : 1);
}

void Sys_SleepMicroseconds(uint64_t usec)
{
    if (usec == 0)
        return;

    const uint64_t now = Sys_Microseconds();
    const uint64_t deadline = now + usec;

    /* Use a reusable high-resolution waitable timer (Windows 10 1803+) for the
     * bulk of the wait, leaving a short spin margin for sub-millisecond pacing
     * without burning 100% CPU. */
    HANDLE hires_timer = sys_get_hires_timer();

    const uint64_t spin_margin_usec = hires_timer ? 400ULL : 1500ULL;
    if (usec > spin_margin_usec) {
        const uint64_t sleep_usec = usec - spin_margin_usec;
        if (hires_timer) {
            LARGE_INTEGER due;
            due.QuadPart = -(LONGLONG)(sleep_usec * 10ULL);
            if (SetWaitableTimer(hires_timer, &due, 0, NULL, NULL, FALSE)) {
                WaitForSingleObject(hires_timer, INFINITE);
            }
        } else {
            DWORD sleep_ms = (DWORD)(sleep_usec / 1000ULL);
            if (sleep_ms > 0)
                Sleep(sleep_ms);
        }
    }

    while (Sys_Microseconds() < deadline) {
        YieldProcessor();
    }
}

const char *Sys_ErrorString(int err)
{
    static char buf[256];

    if (!FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM |
                        FORMAT_MESSAGE_IGNORE_INSERTS |
                        FORMAT_MESSAGE_MAX_WIDTH_MASK, NULL, err,
                        MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US),
                        buf, sizeof(buf), NULL))
        Q_snprintf(buf, sizeof(buf), "unknown error %d", err);

    return buf;
}

/*
================
Sys_Init
================
*/
void Sys_Init(void)
{
#ifdef _DEBUG
    sys_debugprint = Cvar_Get("sys_debugprint", "0", 0);
#endif

    if (!QueryPerformanceFrequency(&timer_freq))
        Sys_Error("QueryPerformanceFrequency failed");

    if (COM_DEDICATED)
        SetErrorMode(SEM_FAILCRITICALERRORS);

    // basedir <path>
    // allows the game to run from outside the data tree
    sys_basedir = Cvar_Get("basedir", ".", CVAR_NOSET);
    sys_libdir = Cvar_Get("libdir", ".", CVAR_NOSET);

    // homedir <path>
    // specifies per-user writable directory for demos, screenshots, etc
    sys_homedir = Cvar_Get("homedir", "", CVAR_NOSET);

    sys_exitonerror = Cvar_Get("sys_exitonerror", "0", 0);

#if USE_WINSVC
    Cmd_AddCommand("installservice", Sys_InstallService_f);
    Cmd_AddCommand("deleteservice", Sys_DeleteService_f);
#endif

#if USE_SYSCON
    houtput = GetStdHandle(STD_OUTPUT_HANDLE);
#if USE_CLIENT
    cvar_t *sys_viewlog = Cvar_Get("sys_viewlog", "0", CVAR_NOSET);

    if (dedicated->integer || sys_viewlog->integer)
#endif
        Sys_ConsoleInit();
#endif // USE_SYSCON

#if USE_DBGHELP
    // install our exception filter
    cvar_t *var = Cvar_Get("sys_disablecrashdump", "0", CVAR_NOSET);
    if (!var->integer)
        Sys_InstallExceptionFilter();
#endif
}

/*
========================================================================

DLL LOADING

========================================================================
*/

void Sys_FreeLibrary(void *handle)
{
    if (handle && !FreeLibrary(handle)) {
        Com_Error(ERR_FATAL, "FreeLibrary failed on %p", handle);
    }
}

void *Sys_LoadLibrary(const char *path, const char *sym, void **handle)
{
    HMODULE module;
    void    *entry;

    *handle = NULL;

    module = LoadLibraryA(path);
    if (!module) {
        Com_SetLastError(va("%s: LoadLibrary failed: %s",
                            path, Sys_ErrorString(GetLastError())));
        return NULL;
    }

    if (sym) {
        entry = GetProcAddress(module, sym);
        if (!entry) {
            Com_SetLastError(va("%s: GetProcAddress(%s) failed: %s",
                                path, sym, Sys_ErrorString(GetLastError())));
            FreeLibrary(module);
            return NULL;
        }
    } else {
        entry = NULL;
    }

    *handle = module;
    return entry;
}

void *Sys_GetProcAddress(void *handle, const char *sym)
{
    void    *entry;

    entry = GetProcAddress(handle, sym);
    if (!entry)
        Com_SetLastError(va("GetProcAddress(%s) failed: %s",
                            sym, Sys_ErrorString(GetLastError())));

    return entry;
}

#if USE_MEMORY_TRACES
void Sys_BackTrace(void **output, size_t count, size_t offset)
{
    CaptureStackBackTrace(offset, count, output, NULL);
}
#endif

/*
========================================================================

FILESYSTEM

========================================================================
*/

/*
=================
Sys_ListFiles_r
=================
*/
void Sys_ListFiles_r(listfiles_t *list, const char *path, int depth)
{
    struct _finddatai64_t   data;
    intptr_t    handle;
    char        fullpath[MAX_OSPATH], *name;
    size_t      pathlen, len;
    unsigned    mask;
    void        *info;
    const char  *filter = list->filter;

    if (list->count >= MAX_LISTED_FILES) {
        return;
    }

    // optimize single extension search
    if (!(list->flags & (FS_SEARCH_BYFILTER | FS_SEARCH_RECURSIVE)) &&
        filter && !strchr(filter, ';')) {
        if (*filter == '.') {
            filter++;
        }
        len = Q_concat(fullpath, sizeof(fullpath), path, "\\*.", filter);
        filter = NULL; // do not check it later
    } else {
        len = Q_concat(fullpath, sizeof(fullpath), path, "\\*");
    }

    if (len >= sizeof(fullpath)) {
        return;
    }

    // format path to windows style
    // done on the first run only
    if (!depth) {
        FS_ReplaceSeparators(fullpath, '\\');
    }

    handle = _findfirsti64(fullpath, &data);
    if (handle == -1) {
        return;
    }

    // make it point right after the slash
    pathlen = strlen(path) + 1;

    do {
        if (!strcmp(data.name, ".") || !strcmp(data.name, "..")) {
            continue; // ignore special entries
        }

        if (data.attrib & (_A_HIDDEN | _A_SYSTEM)) {
            continue;
        }

        // construct full path
        len = strlen(data.name);
        if (pathlen + len >= sizeof(fullpath)) {
            continue;
        }

        memcpy(fullpath + pathlen, data.name, len + 1);

        if (data.attrib & _A_SUBDIR) {
            mask = FS_SEARCH_DIRSONLY;
        } else {
            mask = 0;
        }

        // pattern search implies recursive search
        if ((list->flags & (FS_SEARCH_BYFILTER | FS_SEARCH_RECURSIVE))
            && mask && depth < MAX_LISTED_DEPTH) {
            Sys_ListFiles_r(list, fullpath, depth + 1);

            // re-check count
            if (list->count >= MAX_LISTED_FILES) {
                break;
            }
        }

        // check type
        if ((list->flags & FS_SEARCH_DIRSONLY) != mask) {
            continue;
        }

        // check filter
        if (filter) {
            if (list->flags & FS_SEARCH_BYFILTER) {
                if (!FS_WildCmp(filter, fullpath + list->baselen)) {
                    continue;
                }
            } else {
                if (!FS_ExtCmp(filter, data.name)) {
                    continue;
                }
            }
        }

        // skip path
        name = fullpath + list->baselen;

        // reformat it back to quake filesystem style
        FS_ReplaceSeparators(name, '/');

        // strip extension
        if (list->flags & FS_SEARCH_STRIPEXT) {
            *COM_FileExtension(name) = 0;

            if (!*name) {
                continue;
            }
        }

        // copy info off
        if (list->flags & FS_SEARCH_EXTRAINFO) {
            info = FS_CopyInfo(name, data.size, data.time_create, data.time_write);
        } else {
            info = FS_CopyString(name);
        }

        list->files = FS_ReallocList(list->files, list->count + 1);
        list->files[list->count++] = info;
    } while (list->count < MAX_LISTED_FILES && _findnexti64(handle, &data) == 0);

    _findclose(handle);
}

/*
========================================================================

GAME PATH DETECTION

========================================================================
*/

#define QUAKE_II_GOG_CLASSIC_APP_ID     "1441704824"
#define QUAKE_II_GOG_RERELEASE_APP_ID   "1947927225"
#define QUAKE_II_XBOX_FAMILY_NAME       L"BethesdaSoftworks.Quake2_3275kfvn8vcwc"
#define QUAKE_II_XBOX_FAMILY_ALT        L"BethesdaSoftworks.ProjAthena_3275kfvn8vcwc"

bool Steam_GetInstallationPath(char *out_dir, size_t out_dir_length)
{
    DWORD path_length = out_dir_length;

#ifndef _WIN64
    LSTATUS status = RegGetValueA(HKEY_LOCAL_MACHINE, "SOFTWARE\\Valve\\Steam\\", "InstallPath", RRF_RT_REG_SZ, NULL, (PVOID) out_dir, &path_length);
#else
    LSTATUS status = RegGetValueA(HKEY_LOCAL_MACHINE, "SOFTWARE\\WOW6432Node\\Valve\\Steam\\", "InstallPath", RRF_RT_REG_SZ, NULL, (PVOID) out_dir, &path_length);
#endif

    if (status != ERROR_SUCCESS) {
        if (status != ERROR_FILE_NOT_FOUND) // ERROR_FILE_NOT_FOUND may just mean Steam's not installed
            Com_WPrintf("Error %lu finding Steam installation.\n", (unsigned long)status);
        return false;
    }

    return true;
}

static bool find_gog_installation_path(const char *app_id, char *out_dir, size_t out_dir_length)
{
    DWORD folder_path_len = MAX_OSPATH;
    char folder_path[MAX_OSPATH];
    bool result = false;
    
#ifndef _WIN64
    LSTATUS status = RegGetValueA(HKEY_LOCAL_MACHINE, va("SOFTWARE\\GOG.com\\Games\\%s\\", app_id), "path", RRF_RT_REG_SZ, NULL, (PVOID) &folder_path, &folder_path_len);
#else
    LSTATUS status = RegGetValueA(HKEY_LOCAL_MACHINE, va("SOFTWARE\\WOW6432Node\\GOG.com\\Games\\%s\\", app_id), "path", RRF_RT_REG_SZ, NULL, (PVOID) &folder_path, &folder_path_len);
#endif

    if (status != ERROR_SUCCESS) {
        if (status != ERROR_FILE_NOT_FOUND)
            Com_WPrintf("Error %lu finding GOG installation.\n", (unsigned long)status);
        return result;
    }

    Q_strlcpy(out_dir, folder_path, out_dir_length);

    FS_NormalizePath(out_dir);

    return true;
}

static bool find_gog_installation_path_rr(rerelease_mode_t rr_mode, char *out_dir, size_t out_dir_length)
{
    if (rr_mode != RERELEASE_MODE_YES || com_rerelease->integer != RERELEASE_MODE_YES)
        return false;
    return find_gog_installation_path(QUAKE_II_GOG_RERELEASE_APP_ID, out_dir, out_dir_length);
}

static bool find_gog_installation_path_classic(rerelease_mode_t rr_mode, char *out_dir, size_t out_dir_length)
{
    if (rr_mode != RERELEASE_MODE_NO || com_rerelease->integer != RERELEASE_MODE_NO)
        return false;
    return find_gog_installation_path(QUAKE_II_GOG_CLASSIC_APP_ID, out_dir, out_dir_length);
}

static bool find_xbox_installation_path(rerelease_mode_t rr_mode, char *out_dir, size_t out_dir_length)
{
    if (rr_mode != RERELEASE_MODE_YES || com_rerelease->integer != RERELEASE_MODE_YES)
        return false;
    if (!out_dir || out_dir_length == 0 || !IsWindows8Point1OrGreater())
        return false;

    static const PCWSTR family_names[] = {
        QUAKE_II_XBOX_FAMILY_NAME,
        QUAKE_II_XBOX_FAMILY_ALT,
    };

    for (size_t fi = 0; fi < q_countof(family_names); fi++) {
        uint32_t num_packages = 0;
        uint32_t buffer_length = 0;
        LONG result = GetPackagesByPackageFamily(family_names[fi], &num_packages, NULL, &buffer_length, NULL);
        if (result != ERROR_INSUFFICIENT_BUFFER || num_packages == 0 || buffer_length == 0)
            continue;

        PWSTR *packageNames = (PWSTR *)calloc(num_packages, sizeof(PWSTR));
        WCHAR *buffer = (WCHAR *)calloc(buffer_length, sizeof(WCHAR));
        if (!packageNames || !buffer) {
            free(packageNames);
            free(buffer);
            return false;
        }

        result = GetPackagesByPackageFamily(family_names[fi], &num_packages, packageNames, &buffer_length, buffer);
        bool found = false;
        if (result == ERROR_SUCCESS && num_packages > 0 && packageNames[0]) {
            uint32_t pathLength = 0;
            LONG p_res = GetPackagePathByFullName(packageNames[0], &pathLength, NULL);
            if (p_res == ERROR_INSUFFICIENT_BUFFER && pathLength > 0) {
                WCHAR *wpath = (WCHAR *)calloc(pathLength + 1u, sizeof(WCHAR));
                if (wpath) {
                    p_res = GetPackagePathByFullName(packageNames[0], &pathLength, wpath);
                    if (p_res == ERROR_SUCCESS && pathLength > 0) {
                        wpath[pathLength] = L'\0';
                        int written = WideCharToMultiByte(CP_UTF8, 0, wpath, -1, out_dir, (int)out_dir_length, NULL, NULL);
                        if (written > 0) {
                            FS_NormalizePath(out_dir);
                            /* Prefer <pkgPath>/Content when present (MSIX / Xbox PC Game Pass layout). */
                            char content_dir[MAX_OSPATH];
                            if (Q_snprintf(content_dir, sizeof(content_dir), "%s/Content", out_dir) < sizeof(content_dir)) {
                                DWORD attrs = GetFileAttributesA(content_dir);
                                if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY))
                                    Q_strlcpy(out_dir, content_dir, out_dir_length);
                            }
                            found = true;
                        }
                    }
                    free(wpath);
                }
            }
        }
        free(packageNames);
        free(buffer);
        if (found)
            return true;
    }

    return false;
}

// Installation detection functions, called by FS_FindBaseDir in order
const sys_getinstalledgamepath_func_t gamepath_funcs[] = {
    &Steam_FindQuake2Path,
    &find_gog_installation_path_rr,
    &find_xbox_installation_path,
    &find_gog_installation_path_classic,
    NULL
};

// Locate rerelease home dir
bool Sys_GetRereleaseHomeDir(char *path, size_t path_length)
{
    bool result = false;
    PWSTR saved_games_path = NULL;
    HRESULT hr = SHGetKnownFolderPath(&FOLDERID_SavedGames, KF_FLAG_CREATE | KF_FLAG_INIT, NULL, &saved_games_path);
    if (!SUCCEEDED(hr))
    {
        Com_WPrintf("Failed to retrieve Saved Games path (%.8lx)\n", (long)hr);
        goto done;
    }

    if (WideCharToMultiByte(CP_UTF8, 0, saved_games_path, -1, path, (int)path_length, NULL, NULL) == 0)
    {
        DWORD err = GetLastError();
        Com_WPrintf("Failed to convert Saved Games path (%lu)\n", err);
        goto done;
    }

    Q_strlcat(path, "\\NightDive Studios\\Quake II", path_length);
    result = true;

done:
    CoTaskMemFree(saved_games_path);
    return result;
}

/*
========================================================================

MAIN

========================================================================
*/

static void fix_current_directory(void)
{
    WCHAR buffer[MAX_PATH];
    DWORD ret = GetModuleFileNameW(NULL, buffer, MAX_PATH);

    if (ret < MAX_PATH)
        while (ret)
            if (buffer[--ret] == '\\')
                break;

    if (ret == 0)
        Sys_Error("Can't determine base directory");

    if (ret >= MAX_PATH - MAX_QPATH)
        Sys_Error("Base directory path too long. Move your " PRODUCT " installation to a shorter path.");

    buffer[ret] = 0;
    if (!SetCurrentDirectoryW(buffer))
        Sys_Error("SetCurrentDirectoryW failed");
}

#if (_MSC_VER >= 1400)
static void msvcrt_sucks(const wchar_t *expr, const wchar_t *func,
                         const wchar_t *file, unsigned int line, uintptr_t unused)
{
}
#endif

static int Sys_Main(int argc, char **argv)
{
#if USE_WINSVC
    if (statusHandle && setjmp(exitBuf))
        return 0;
#endif

    // fix current directory to point to the basedir
    fix_current_directory();

#if (_MSC_VER >= 1400)
    // work around strftime given invalid format string
    // killing the whole fucking process :((
    _set_invalid_parameter_handler(msvcrt_sucks);
#endif

#ifndef _WIN64
    HeapSetInformation(NULL, HeapEnableTerminationOnCorruption, NULL, 0);
#endif

    main_thread_id = GetCurrentThreadId();

    Qcommon_Init(argc, argv);

    // main program loop
    while (!atomic_load(&shouldExit))
        Qcommon_Frame();

    Com_Quit(NULL, ERR_DISCONNECT);
    return 0;   // never gets here
}

#if USE_CLIENT

/*
==================
WinMain

==================
*/
int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow)
{
    // previous instances do not exist in Win32
    if (hPrevInstance) {
        return 1;
    }

    hGlobalInstance = hInstance;

    return Sys_Main(__argc, __argv);
}

#else // USE_CLIENT

#if USE_WINSVC

static char     **sys_argv;
static int      sys_argc;

static void WINAPI ServiceHandler(DWORD fdwControl)
{
    if (fdwControl == SERVICE_CONTROL_STOP) {
        atomic_store(&shouldExit, TRUE);
    }
}

static void WINAPI ServiceMain(DWORD argc, LPSTR *argv)
{
    SERVICE_STATUS    status;

    statusHandle = RegisterServiceCtrlHandlerA(APPLICATION, ServiceHandler);
    if (!statusHandle) {
        return;
    }

    memset(&status, 0, sizeof(status));
    status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    status.dwCurrentState = SERVICE_RUNNING;
    status.dwControlsAccepted = SERVICE_ACCEPT_STOP;
    SetServiceStatus(statusHandle, &status);

    Sys_Main(sys_argc, sys_argv);

    status.dwCurrentState = SERVICE_STOPPED;
    status.dwControlsAccepted = 0;
    SetServiceStatus(statusHandle, &status);
}

static const SERVICE_TABLE_ENTRYA serviceTable[] = {
    { APPLICATION, ServiceMain },
    { NULL, NULL }
};

#endif // USE_WINSVC

/*
==================
main

==================
*/
int main(int argc, char **argv)
{
    hGlobalInstance = GetModuleHandle(NULL);

#if USE_WINSVC
    if (argc > 1 && !strcmp(argv[1], "-service")) {
        sys_argc = argc - 1;
        sys_argv = argv + 1;
        if (StartServiceCtrlDispatcherA(serviceTable)) {
            return 0;
        }
        fprintf(stderr, "%s\n", Sys_ErrorString(GetLastError()));
        return 1;
    }
#endif

    return Sys_Main(argc, argv);
}

#endif // !USE_CLIENT
