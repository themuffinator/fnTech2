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

#pragma once

/*
 * UFO: Alien Invasion 2.5 platform & C++17 compatibility layer for fnTech2.
 * Included BEFORE namespace ufoai opens so standard headers stay in global/std scope.
 */

#ifndef COMPILE_UFO
#define COMPILE_UFO 1
#endif

#ifndef HARD_LINKED_CGAME
#define HARD_LINKED_CGAME 1
#endif

#ifndef NO_HTTP
#define NO_HTTP 1
#endif

#ifndef HAVE_LIBPNG
#define HAVE_LIBPNG 1
#endif

#ifndef HAVE_LIBJPEG
#define HAVE_LIBJPEG 1
#endif

#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS 1
#endif

#ifndef _USE_MATH_DEFINES
#define _USE_MATH_DEFINES 1
#endif

#ifndef NOMINMAX
#define NOMINMAX 1
#endif

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN 1
#endif
#endif

#include <assert.h>
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <functional>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <typeinfo>
#include <vector>

#if defined(_WIN32)
#include <direct.h>
#include <io.h>
#include <sys/stat.h>
#include <sys/types.h>
#else
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

#ifndef S_ISDIR
#if defined(_S_IFDIR)
#define S_ISDIR(m) (((m) & _S_IFMT) == _S_IFDIR)
#else
#define S_ISDIR(m) (((m) & S_IFMT) == S_IFDIR)
#endif
#endif

#ifndef S_ISREG
#if defined(_S_IFREG)
#define S_ISREG(m) (((m) & _S_IFMT) == _S_IFREG)
#else
#define S_ISREG(m) (((m) & S_IFMT) == S_IFREG)
#endif
#endif

#if defined(_MSC_VER)
#ifndef __attribute__
#define __attribute__(x)
#endif
#ifndef __inline__
#define __inline__ inline
#endif
#ifndef __restrict__
#define __restrict__ __restrict
#endif
#ifndef strcasecmp
#define strcasecmp _stricmp
#endif
#ifndef strncasecmp
#define strncasecmp _strnicmp
#endif
#ifndef strdup
#define strdup _strdup
#endif
#ifndef unlink
#define unlink _unlink
#endif
#ifndef PATH_MAX
#define PATH_MAX 4096
#endif
#endif

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* Endian compatibility (replaces SDL_endian.h without SDL1.2 dependency) */
#ifndef SDL_LIL_ENDIAN
#define SDL_LIL_ENDIAN 1234
#define SDL_BIG_ENDIAN 4321
#endif

#ifndef SDL_BYTEORDER
#if defined(__BYTE_ORDER__) && defined(__ORDER_BIG_ENDIAN__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
#define SDL_BYTEORDER SDL_BIG_ENDIAN
#else
#define SDL_BYTEORDER SDL_LIL_ENDIAN
#endif
#endif

#ifndef SDL_VERSION_ATLEAST
#define SDL_VERSION_ATLEAST(X, Y, Z) 0
#endif

namespace ufoai {

typedef uint8_t  Uint8;
typedef int8_t   Sint8;
typedef uint16_t Uint16;
typedef int16_t  Sint16;
typedef uint32_t Uint32;
typedef int32_t  Sint32;
typedef uint64_t Uint64;
typedef int64_t  Sint64;

static inline uint16_t SDL_Swap16(uint16_t x) {
    return (uint16_t)((x << 8) | (x >> 8));
}

static inline uint32_t SDL_Swap32(uint32_t x) {
    return ((x & 0x000000FFu) << 24) |
           ((x & 0x0000FF00u) << 8) |
           ((x & 0x00FF0000u) >> 8) |
           ((x & 0xFF000000u) >> 24);
}

#if SDL_BYTEORDER == SDL_LIL_ENDIAN
static inline uint16_t SDL_SwapLE16(uint16_t x) { return x; }
static inline uint32_t SDL_SwapLE32(uint32_t x) { return x; }
static inline uint16_t SDL_SwapBE16(uint16_t x) { return SDL_Swap16(x); }
static inline uint32_t SDL_SwapBE32(uint32_t x) { return SDL_Swap32(x); }
#else
static inline uint16_t SDL_SwapLE16(uint16_t x) { return SDL_Swap16(x); }
static inline uint32_t SDL_SwapLE32(uint32_t x) { return SDL_Swap32(x); }
static inline uint16_t SDL_SwapBE16(uint16_t x) { return x; }
static inline uint32_t SDL_SwapBE32(uint32_t x) { return x; }
#endif

/* C++17 replacements for SDL 1.2/2 threading primitives (zero SDL dependency, works in fntech2.ded too) */
struct SDL_mutex {
    std::recursive_mutex mtx;
};

struct SDL_cond {
    std::condition_variable_any cv;
};

struct SDL_sem {
    std::mutex mtx;
    std::condition_variable cv;
    uint32_t count = 0;
};

struct SDL_Thread {
    std::thread thr;
    std::atomic<int> status{0};
    std::atomic<uint64_t> tid{0};
};

static inline SDL_mutex* SDL_CreateMutex() { return new SDL_mutex(); }
static inline void SDL_DestroyMutex(SDL_mutex* m) { delete m; }
static inline int SDL_LockMutex(SDL_mutex* m) { if (m) m->mtx.lock(); return 0; }
static inline int SDL_UnlockMutex(SDL_mutex* m) { if (m) m->mtx.unlock(); return 0; }

static inline SDL_cond* SDL_CreateCond() { return new SDL_cond(); }
static inline void SDL_DestroyCond(SDL_cond* c) { delete c; }
static inline int SDL_CondSignal(SDL_cond* c) { if (c) c->cv.notify_one(); return 0; }
static inline int SDL_CondBroadcast(SDL_cond* c) { if (c) c->cv.notify_all(); return 0; }
static inline int SDL_CondWait(SDL_cond* c, SDL_mutex* m) {
    if (!c || !m) return -1;
    std::unique_lock<std::recursive_mutex> lk(m->mtx, std::adopt_lock);
    c->cv.wait(lk);
    lk.release();
    return 0;
}
static inline int SDL_CondWaitTimeout(SDL_cond* c, SDL_mutex* m, uint32_t ms) {
    if (!c || !m) return -1;
    std::unique_lock<std::recursive_mutex> lk(m->mtx, std::adopt_lock);
    auto r = c->cv.wait_for(lk, std::chrono::milliseconds(ms));
    lk.release();
    return (r == std::cv_status::timeout) ? 1 : 0;
}

static inline SDL_sem* SDL_CreateSemaphore(uint32_t initial_value) {
    SDL_sem* s = new SDL_sem();
    s->count = initial_value;
    return s;
}
static inline void SDL_DestroySemaphore(SDL_sem* s) { delete s; }
static inline int SDL_SemPost(SDL_sem* s) {
    if (!s) return -1;
    {
        std::lock_guard<std::mutex> lk(s->mtx);
        s->count++;
    }
    s->cv.notify_one();
    return 0;
}
static inline int SDL_SemTryWait(SDL_sem* s) {
    if (!s) return -1;
    std::lock_guard<std::mutex> lk(s->mtx);
    if (s->count > 0) {
        s->count--;
        return 0;
    }
    return 1;
}
static inline uint32_t SDL_SemValue(SDL_sem* s) {
    if (!s) return 0;
    std::lock_guard<std::mutex> lk(s->mtx);
    return s->count;
}

typedef int (*SDL_ThreadFunction)(void* data);

static inline uint32_t SDL_ThreadID() {
    return (uint32_t)std::hash<std::thread::id>{}(std::this_thread::get_id());
}

static inline uint32_t SDL_GetThreadID(SDL_Thread* t) {
    if (!t) return SDL_ThreadID();
    return (uint32_t)t->tid.load();
}

static inline SDL_Thread* SDL_CreateThread(SDL_ThreadFunction fn, const char* /*name*/, void* data) {
    SDL_Thread* t = new SDL_Thread();
    t->thr = std::thread([t, fn, data]() {
        t->tid.store((uint64_t)SDL_ThreadID());
        int res = fn ? fn(data) : 0;
        t->status.store(res);
    });
    return t;
}

static inline SDL_Thread* SDL_CreateThread(SDL_ThreadFunction fn, void* data) {
    return SDL_CreateThread(fn, nullptr, data);
}

static inline void SDL_WaitThread(SDL_Thread* t, int* status) {
    if (!t) return;
    if (t->thr.joinable()) t->thr.join();
    if (status) *status = t->status.load();
    delete t;
}

/* Lightweight RGBA pixel surface for UFO:AI's shared/images.cpp (zero SDL_video dependency) */
struct SDL_PixelFormat {
    uint8_t BytesPerPixel;
    uint32_t Rmask;
    uint32_t Gmask;
    uint32_t Bmask;
    uint32_t Amask;
};

struct SDL_Surface {
    int w;
    int h;
    int pitch;
    void* pixels;
    SDL_PixelFormat* format;
    SDL_PixelFormat format_storage;
};

struct SDL_Rect {
    int x;
    int y;
    int w;
    int h;
};

static inline SDL_Surface* SDL_CreateRGBSurface(uint32_t /*flags*/, int width, int height, int depth,
                                                uint32_t Rmask, uint32_t Gmask, uint32_t Bmask, uint32_t Amask) {
    if (width <= 0 || height <= 0) return nullptr;
    int bpp = (depth + 7) / 8;
    if (bpp < 1) bpp = 4;
    SDL_Surface* surf = (SDL_Surface*)calloc(1, sizeof(SDL_Surface));
    if (!surf) return nullptr;
    surf->w = width;
    surf->h = height;
    surf->pitch = width * bpp;
    surf->pixels = calloc((size_t)width * (size_t)height, (size_t)bpp);
    if (!surf->pixels) {
        free(surf);
        return nullptr;
    }
    surf->format_storage.BytesPerPixel = (uint8_t)bpp;
    surf->format_storage.Rmask = Rmask;
    surf->format_storage.Gmask = Gmask;
    surf->format_storage.Bmask = Bmask;
    surf->format_storage.Amask = Amask;
    surf->format = &surf->format_storage;
    return surf;
}

static inline void SDL_FreeSurface(SDL_Surface* surf) {
    if (!surf) return;
    free(surf->pixels);
    free(surf);
}

/* Dynamic library loader & environment helpers implemented in ufoai_host.cpp */
void* SDL_LoadObject(const char* sofile);
void* SDL_LoadFunction(void* handle, const char* name);
void SDL_UnloadObject(void* handle);
const char* SDL_GetError();
const char* SDL_getenv(const char* name);

static inline void SDL_StartTextInput() {}
static inline void SDL_StopTextInput() {}
static inline void SDL_SetTextInputRect(const SDL_Rect*) {}
static inline int SDL_WM_IconifyWindow() { return 0; }

/* Runtime dedicated-mode query (true in fntech2.ded, false in fntech2 client) */
bool Qcommon_IsDedicated();

} // namespace ufoai
