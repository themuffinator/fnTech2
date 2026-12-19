/*
Copyright (C) 2007-2008 Andrey Nazarov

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
// snd_sdl.c
//

#include "shared/shared.h"
#include "common/common.h"
#include "common/zone.h"
#include "client/sound/dma.h"
#include <SDL3/SDL.h>

static SDL_AudioStream *audio_stream = NULL;

static void Filler(void *userdata, SDL_AudioStream *stream, int additional_amount, int total_amount)
{
    (void)userdata;
    (void)total_amount;

    if (!dma.buffer || dma.samples <= 0 || dma.channels <= 0 || additional_amount <= 0)
        return;

    int size = dma.samples << 1;
    int pos = dma.samplepos << 1;
    if (pos < 0 || pos >= size)
        pos = 0;

    int frame_bytes = dma.channels << 1;
    additional_amount -= additional_amount % frame_bytes;

    while (additional_amount > 0) {
        int chunk = min(additional_amount, size - pos);
        SDL_PutAudioStreamData(stream, dma.buffer + pos, chunk);
        pos += chunk;
        if (pos >= size)
            pos = 0;
        additional_amount -= chunk;
    }

    dma.samplepos = pos >> 1;
}

static void Shutdown(void)
{
    Com_Printf("Shutting down SDL audio.\n");

    if (audio_stream) {
        SDL_DestroyAudioStream(audio_stream);
        audio_stream = NULL;
    }
    SDL_QuitSubSystem(SDL_INIT_AUDIO);

    Z_Freep(&dma.buffer);
    memset(&dma, 0, sizeof(dma));
}

static sndinitstat_t Init(void)
{
    SDL_AudioSpec desired = { 0 };
    SDL_AudioSpec obtained = { 0 };

    SDL_SetAppMetadata(PRODUCT, VERSION, "io.github.themuffinator.fntech2");

    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        char first_err[256];
        Q_strlcpy(first_err, SDL_GetError(), sizeof(first_err));
        /* On Linux environments where libpipewire is present without an active
         * PipeWire daemon (e.g. WSLg or PulseAudio-only desktops), SDL3's
         * PipeWire probe can fail instead of falling through to PulseAudio/ALSA. */
        bool initialized = false;
        if (!SDL_GetHint(SDL_HINT_AUDIO_DRIVER)) {
            static const char *const fallback_drivers[] = { "pulseaudio", "alsa", "dsp" };
            for (size_t i = 0; i < q_countof(fallback_drivers); i++) {
                SDL_SetHint(SDL_HINT_AUDIO_DRIVER, fallback_drivers[i]);
                if (SDL_InitSubSystem(SDL_INIT_AUDIO)) {
                    initialized = true;
                    break;
                }
            }
            if (!initialized) {
                SDL_ResetHint(SDL_HINT_AUDIO_DRIVER);
            }
        }
        if (!initialized) {
            Com_EPrintf("Couldn't initialize SDL audio: %s\n", first_err);
            return SIS_FAILURE;
        }
    }

    switch (s_khz->integer) {
    case 48:
        desired.freq = 48000;
        break;
    case 44:
        desired.freq = 44100;
        break;
    case 22:
        desired.freq = 22050;
        break;
    default:
        desired.freq = 11025;
        break;
    }

    desired.format = SDL_AUDIO_S16;
    desired.channels = 2;

    dma.speed = desired.freq;
    dma.channels = desired.channels;
    dma.samples = 0x8000 * desired.channels;
    dma.submission_chunk = 1;
    dma.samplebits = 16;
    dma.buffer = Z_Mallocz(dma.samples * 2);
    dma.samplepos = 0;

    audio_stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &desired, Filler, NULL);
    if (!audio_stream) {
        Com_EPrintf("Couldn't open SDL audio: %s\n", SDL_GetError());
        goto fail1;
    }

    if (!SDL_GetAudioStreamFormat(audio_stream, &obtained, NULL)) {
        Com_EPrintf("Couldn't query SDL audio stream format: %s\n", SDL_GetError());
        goto fail2;
    }

    if (obtained.format != SDL_AUDIO_S16 || (obtained.channels != 1 && obtained.channels != 2) || obtained.freq <= 0) {
        Com_EPrintf("SDL audio stream format (%s, %d ch, %d Hz) unsupported.\n",
                    SDL_GetAudioFormatName(obtained.format), obtained.channels, obtained.freq);
        goto fail2;
    }

    if (obtained.freq != dma.speed || obtained.channels != dma.channels) {
        dma.speed = obtained.freq;
        dma.channels = obtained.channels;
        dma.samples = 0x8000 * obtained.channels;
        Z_Freep(&dma.buffer);
        dma.buffer = Z_Mallocz(dma.samples * 2);
        dma.samplepos = 0;
    }

    if (!SDL_ResumeAudioStreamDevice(audio_stream)) {
        Com_EPrintf("Couldn't resume SDL audio device: %s\n", SDL_GetError());
        goto fail2;
    }

    int ver = SDL_GetVersion();
    const char *driver = SDL_GetCurrentAudioDriver();
    Com_Printf("Using SDL %d.%d.%d audio driver: %s\n",
               SDL_VERSIONNUM_MAJOR(ver), SDL_VERSIONNUM_MINOR(ver), SDL_VERSIONNUM_MICRO(ver),
               driver ? driver : "unknown");

    return SIS_SUCCESS;

fail2:
    SDL_DestroyAudioStream(audio_stream);
    audio_stream = NULL;
fail1:
    Z_Freep(&dma.buffer);
    memset(&dma, 0, sizeof(dma));
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
    return SIS_FAILURE;
}

static void BeginPainting(void)
{
    if (audio_stream)
        SDL_LockAudioStream(audio_stream);
}

static void Submit(void)
{
    if (audio_stream)
        SDL_UnlockAudioStream(audio_stream);
}

static void Activate(bool active)
{
    if (!audio_stream)
        return;

    if (active) {
        SDL_ResumeAudioStreamDevice(audio_stream);
    } else {
        SDL_PauseAudioStreamDevice(audio_stream);
        SDL_ClearAudioStream(audio_stream);
    }
}

const snddma_driver_t snddma_sdl = {
    .name = "sdl",
    .init = Init,
    .shutdown = Shutdown,
    .begin_painting = BeginPainting,
    .submit = Submit,
    .activate = Activate,
};
