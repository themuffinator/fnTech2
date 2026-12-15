/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors
Copyright (C) 2026 FnQL / fnTech3 contributors

This file is part of fnTech2 and is distributed under the terms of the GNU
General Public License, version 2 or (at your option) any later version.

Adapted from fnTech3 (https://github.com/themuffinator/fnTech3).
===========================================================================
*/

#import <AppKit/AppKit.h>

#include <SDL3/SDL.h>

#include <limits.h>
#include <math.h>

#include "sdl_macos_window.h"

static int fntech2_mac_inset(CGFloat value)
{
    if (!isfinite(value) || value <= 0.0)
        return 0;
    if (value >= (CGFloat)INT_MAX)
        return INT_MAX;
    /*
     * A fractional point still occupies part of the outer frame. Rounding it
     * down could leave that edge just outside the usable screen rectangle.
     */
    return (int)ceil(value);
}

bool FNTECH2_MacGetWindowBordersSize(SDL_Window *window,
                                     int *top, int *left,
                                     int *bottom, int *right)
{
    if (!window || !top || !left || !bottom || !right)
        return false;

    @autoreleasepool {
        const SDL_PropertiesID properties = SDL_GetWindowProperties(window);
        NSWindow *nativeWindow = properties
            ? (NSWindow *)SDL_GetPointerProperty(properties,
                SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, NULL)
            : nil;
        if (!nativeWindow)
            return false;

        const NSRect frame = [nativeWindow frame];
        const NSRect content = [nativeWindow contentRectForFrameRect:frame];
        *left   = fntech2_mac_inset(NSMinX(content) - NSMinX(frame));
        *top    = fntech2_mac_inset(NSMaxY(frame)   - NSMaxY(content));
        *right  = fntech2_mac_inset(NSMaxX(frame)   - NSMaxX(content));
        *bottom = fntech2_mac_inset(NSMinY(content) - NSMinY(frame));
        return true;
    }
}
