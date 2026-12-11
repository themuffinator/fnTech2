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

#include <SDL3/SDL.h>

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define CHECK(cond)                                                             \
    do {                                                                        \
        if (!(cond)) {                                                          \
            fprintf(stderr, "FAIL %s:%d: %s (SDL_GetError=%s)\n",               \
                    __FILE__, __LINE__, #cond, SDL_GetError());                 \
            return 1;                                                           \
        }                                                                       \
    } while (0)

typedef struct {
    unsigned char ring[16384];
    int pos;
    int callbacks;
} test_audio_ring_t;

static void test_audio_filler(void *userdata, SDL_AudioStream *stream,
                              int additional_amount, int total_amount)
{
    (void)total_amount;
    test_audio_ring_t *ring = (test_audio_ring_t *)userdata;
    int size = (int)sizeof(ring->ring);

    if (!ring || additional_amount <= 0)
        return;

    additional_amount -= additional_amount % 4;
    while (additional_amount > 0) {
        int chunk = size - ring->pos;
        if (chunk > additional_amount)
            chunk = additional_amount;
        SDL_PutAudioStreamData(stream, ring->ring + ring->pos, chunk);
        ring->pos += chunk;
        if (ring->pos >= size)
            ring->pos = 0;
        additional_amount -= chunk;
    }
    ring->callbacks++;
}

static int test_version_and_metadata(void)
{
    int ver = SDL_GetVersion();

    CHECK(SDL_VERSION >= SDL_VERSIONNUM(3, 2, 0));
    CHECK(ver >= SDL_VERSIONNUM(3, 2, 0));
#if FNTECH2_SDL3_INTERNAL
    CHECK(SDL_VERSION >= SDL_VERSIONNUM(3, 4, 22));
    CHECK(ver >= SDL_VERSIONNUM(3, 4, 22));
#endif
    CHECK(sizeof(SDL_WindowFlags) == sizeof(Uint64));
    CHECK(SDL_SetAppMetadata("fnTech2", "0.1.0", "io.github.themuffinator.fntech2"));

    printf("sdl3_tests: runtime SDL %d.%d.%d\n",
           SDL_VERSIONNUM_MAJOR(ver), SDL_VERSIONNUM_MINOR(ver), SDL_VERSIONNUM_MICRO(ver));
    return 0;
}

static int test_headless_audio_stream(void)
{
    SDL_AudioSpec desired = {
        .format = SDL_AUDIO_S16,
        .channels = 2,
        .freq = 44100,
    };
    SDL_AudioSpec obtained = { 0 };
    test_audio_ring_t ring;
    memset(&ring, 0, sizeof(ring));

    SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy");
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        fprintf(stderr, "sdl3_tests: dummy audio driver unavailable (%s)\n", SDL_GetError());
#if FNTECH2_SDL3_INTERNAL
        return 1;
#else
        return 0;
#endif
    }

    SDL_AudioStream *stream = SDL_OpenAudioDeviceStream(
        SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &desired, test_audio_filler, &ring);
    CHECK(stream != NULL);
    CHECK(SDL_GetAudioStreamFormat(stream, &obtained, NULL));
    CHECK(obtained.format == SDL_AUDIO_S16);
    CHECK(obtained.channels == 2);
    CHECK(obtained.freq == 44100);
    CHECK(SDL_LockAudioStream(stream));
    CHECK(SDL_UnlockAudioStream(stream));
    CHECK(SDL_ResumeAudioStreamDevice(stream));
    CHECK(SDL_PauseAudioStreamDevice(stream));

    SDL_DestroyAudioStream(stream);
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
    return 0;
}

static int test_headless_video_and_icon_palette(void)
{
    unsigned char bits[4] = { 0x05, 0x00, 0x00, 0x00 };

    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
        fprintf(stderr, "sdl3_tests: dummy video driver unavailable (%s)\n", SDL_GetError());
#if FNTECH2_SDL3_INTERNAL
        return 1;
#else
        return 0;
#endif
    }

    SDL_PropertiesID props = SDL_CreateProperties();
    CHECK(props != 0);
    CHECK(SDL_SetStringProperty(props, SDL_PROP_WINDOW_CREATE_TITLE_STRING, "fnTech2 SDL3 Test"));
    CHECK(SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER, 640));
    CHECK(SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER, 480));
    CHECK(SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_RESIZABLE_BOOLEAN, true));
    CHECK(SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_HIGH_PIXEL_DENSITY_BOOLEAN, true));

    SDL_Window *window = SDL_CreateWindowWithProperties(props);
    SDL_DestroyProperties(props);
    CHECK(window != NULL);

    SDL_WindowFlags flags = SDL_GetWindowFlags(window);
    CHECK((flags & SDL_WINDOW_RESIZABLE) != 0);

    /* Regression check: SDL_CreateSurfaceFrom leaves indexed surfaces without a palette. */
    SDL_Surface *icon = SDL_CreateSurfaceFrom(8, 4, SDL_PIXELFORMAT_INDEX1LSB, bits, 1);
    CHECK(icon != NULL);
    CHECK(SDL_GetSurfacePalette(icon) == NULL);

    SDL_Palette *palette = SDL_CreateSurfacePalette(icon);
    CHECK(palette != NULL);
    const SDL_Color colors[2] = {
        { 255, 255, 255, SDL_ALPHA_OPAQUE },
        {   0, 128, 128, SDL_ALPHA_OPAQUE },
    };
    CHECK(SDL_SetPaletteColors(palette, colors, 0, 2));
    CHECK(SDL_SetSurfaceColorKey(icon, true, 0));

    SDL_Surface *argb = SDL_ConvertSurface(icon, SDL_PIXELFORMAT_ARGB8888);
    CHECK(argb != NULL);
    const uint32_t *pixels = (const uint32_t *)argb->pixels;
    /* bit 0 = 1 (opaque teal), bit 1 = 0 (colorkey transparent), bit 2 = 1 (opaque teal) */
    CHECK((pixels[0] >> 24) == 0xFF);
    CHECK((pixels[1] >> 24) == 0x00);
    CHECK((pixels[2] >> 24) == 0xFF);

    SDL_DestroySurface(argb);
    SDL_DestroySurface(icon);
    SDL_DestroyWindow(window);
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    return 0;
}

int main(void)
{
    if (test_version_and_metadata() != 0) {
        SDL_Quit();
        return 1;
    }
    if (test_headless_audio_stream() != 0) {
        SDL_Quit();
        return 1;
    }
    if (test_headless_video_and_icon_palette() != 0) {
        SDL_Quit();
        return 1;
    }

    SDL_Quit();
    printf("sdl3_tests: PASS\n");
    return 0;
}
