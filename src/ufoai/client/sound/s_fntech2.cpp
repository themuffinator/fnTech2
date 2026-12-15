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

/*
 * UFO:AI 2.5 sound & music bridge to fnTech2's OpenAL Soft + FFmpeg OGG
 * audio engine (AGENTS.md Invariant 11; zero SDL_mixer dependency).
 */

#include "../../ufoai_platform.h"
#include "s_local.h"
#include "s_main.h"
#include "s_music.h"
#include "s_sample.h"
#include "../cl_shared.h"
#include "../client.h"
#include "../../shared/parse.h"
#include "../../ports/system.h"

extern "C" {
    typedef int fntech2_qhandle_t;
    typedef float fntech2_vec3_t[3];
    fntech2_qhandle_t S_RegisterSound(const char *sample);
    void S_StartSound(const fntech2_vec3_t origin, int entnum, int entchannel,
                      fntech2_qhandle_t sfx, float fvol, float attenuation, float timeofs);
    void S_StopAllSounds(void);
    void S_RawSamples(int samples, int rate, int width, int channels, const void *data);
#if FNTECH2_USE_AVCODEC
    bool OGG_PlayTrackByName(const char *track_name, bool loop);
    void OGG_Stop(void);
    bool OGG_IsPlaying(void);
    void OGG_SyncVolumeFromLegacy(float value);
#endif
}

namespace ufoai {

s_env_t s_env = { false, 150 };

static cvar_t* snd_init;
static cvar_t* snd_volume;
static cvar_t* snd_music;
static cvar_t* snd_music_volume;

static std::vector<s_sample_t> g_samples;
static int g_std_samples[MAX_SOUNDIDS];

enum {
    MUSIC_MAIN = 0,
    MUSIC_GEOSCAPE,
    MUSIC_BATTLESCAPE,
    MUSIC_AIRCOMBAT,
    MUSIC_MAX
};

static std::vector<std::string> g_music_lists[MUSIC_MAX];
static std::string g_current_track;
static int g_current_category = MUSIC_MAIN;
static size_t g_current_track_idx = 0;
static bool g_music_started = false;
static bool g_music_stopped_explicitly = false;
static bool g_track_active = false;
static bool g_roq_audio_active = false;

static std::string normalize_sound_path(const char* name) {
    if (!name || !*name) return "";
    std::string s = name;
    for (char& c : s) if (c == '\\') c = '/';
    /* Strip leading sound/ since fnTech2 S_RegisterSound prepends sound/ */
    if (s.rfind("sound/", 0) == 0) s = s.substr(6);
    if (s.rfind("./", 0) == 0) s = s.substr(2);
    /* Try .ogg or .wav via UFO:AI VFS to resolve extension */
    std::string with_ext = s;
    if (s.find('.') == std::string::npos) {
        if (FS_CheckFile("sound/%s.ogg", s.c_str()) != -1) {
            with_ext = s + ".ogg";
        } else if (FS_CheckFile("sound/%s.wav", s.c_str()) != -1) {
            with_ext = s + ".wav";
        } else {
            with_ext = s + ".ogg";
        }
    }
    return with_ext;
}

void S_SetSampleRepeatRate(int sampleRepeatRate) {
    s_env.sampleRepeatRate = sampleRepeatRate > 0 ? sampleRepeatRate : 150;
}

void S_PrecacheSamples(void) {
    static const char* std_names[MAX_SOUNDIDS] = {
        "footsteps/water_in",
        "footsteps/water_out",
        "footsteps/water_move"
    };
    for (int i = 0; i < MAX_SOUNDIDS; ++i) {
        g_std_samples[i] = S_LoadSampleIdx(std_names[i]);
    }
}

void S_LoadSamples(void) {
    S_PrecacheSamples();
}

void S_FreeSamples(void) {
    g_samples.clear();
    for (int i = 0; i < MAX_SOUNDIDS; ++i) g_std_samples[i] = -1;
}

int S_LoadSampleIdx(const char* soundFile) {
    if (!s_env.initialized || !soundFile || !*soundFile) return -1;
    std::string norm = normalize_sound_path(soundFile);
    if (norm.empty()) return -1;

    for (size_t i = 0; i < g_samples.size(); ++i) {
        if (Q_strcasecmp(g_samples[i].name, norm.c_str()) == 0) {
            return (int)i;
        }
    }

    fntech2_qhandle_t h = ::S_RegisterSound(norm.c_str());
    if (!h) {
        /* Try fallback extension */
        std::string base = norm;
        size_t dot = base.rfind('.');
        if (dot != std::string::npos) base.resize(dot);
        h = ::S_RegisterSound((base + ".wav").c_str());
        if (!h) h = ::S_RegisterSound((base + ".ogg").c_str());
    }

    s_sample_t samp;
    OBJZERO(samp);
    Q_strncpyz(samp.name, norm.c_str(), sizeof(samp.name));
    samp.handle = (int)h;
    samp.lastPlayed = 0;
    g_samples.push_back(samp);
    return (int)g_samples.size() - 1;
}

s_sample_t* S_LoadSample(const char* s) {
    int idx = S_LoadSampleIdx(s);
    return S_GetSample(idx);
}

s_sample_t* S_GetSample(const int soundIdx) {
    if (soundIdx < 0 || soundIdx >= (int)g_samples.size()) return nullptr;
    return &g_samples[(size_t)soundIdx];
}

void S_PlaySample(const vec3_t origin, s_sample_t* sample, float atten, float volume) {
    if (!s_env.initialized || !sample || !sample->handle) return;
    if (snd_init && !snd_init->integer) return;

    const int now = Sys_Milliseconds();
    if (sample->lastPlayed && (now - sample->lastPlayed) < s_env.sampleRepeatRate)
        return;
    sample->lastPlayed = now;

    float master = snd_volume ? snd_volume->value : 0.7f;
    float vol = volume * master;
    if (vol <= 0.001f) return;
    if (vol > 1.0f) vol = 1.0f;

    if (origin) {
        fntech2_vec3_t o = { origin[0], origin[1], origin[2] };
        ::S_StartSound(o, 0, 0, sample->handle, vol, atten > 0.0f ? atten : 1.0f, 0.0f);
    } else {
        ::S_StartSound(nullptr, 0, 0, sample->handle, vol, 0.0f, 0.0f);
    }
}

void S_PlayStdSample(const stdsound_t sId, const vec3_t origin, float atten, float volume) {
    if (sId < 0 || sId >= MAX_SOUNDIDS) return;
    s_sample_t* s = S_GetSample(g_std_samples[sId]);
    if (s) S_PlaySample(origin, s, atten, volume);
}

void S_StartLocalSample(const char* s, float volume) {
    s_sample_t* samp = S_LoadSample(s);
    if (samp) S_PlaySample(nullptr, samp, 0.0f, volume);
}

bool S_LoadAndPlaySample(const char* s, const vec3_t origin, float atten, float volume) {
    s_sample_t* samp = S_LoadSample(s);
    if (!samp || !samp->handle) return false;
    S_PlaySample(origin, samp, atten, volume);
    return true;
}

void S_Stop(void) {
    ::S_StopAllSounds();
}

void S_Init(void) {
    snd_init = Cvar_Get("snd_init", "1", CVAR_ARCHIVE, "Enable sound playback");
    snd_volume = Cvar_Get("snd_volume", "0.7", CVAR_ARCHIVE, "Sound effect volume");
    s_env.initialized = true;
    S_FreeSamples();
    M_Init();
}

void S_Shutdown(void) {
    M_Shutdown();
    S_Stop();
    S_FreeSamples();
    s_env.initialized = false;
}

void S_Frame(void) {
    M_Frame();
}

/* =========================================================================
 * Music Bridge -> fnTech2 FFmpeg OGG Streaming
 * ========================================================================= */

void M_ParseMusic(const char* name, const char** text) {
    int cat = -1;
    if (Q_streq(name, "geoscape")) cat = MUSIC_GEOSCAPE;
    else if (Q_streq(name, "battlescape")) cat = MUSIC_BATTLESCAPE;
    else if (Q_streq(name, "aircombat")) cat = MUSIC_AIRCOMBAT;
    else if (Q_streq(name, "main")) cat = MUSIC_MAIN;

    linkedList_t* list = nullptr;
    if (!Com_ParseList(text, &list)) {
        Com_Error(ERR_DROP, "M_ParseMusic: error while reading music \"%s\"", name);
    }
    if (cat >= 0) {
        for (linkedList_t* e = list; e != nullptr; e = e->next) {
            if (e->data) g_music_lists[cat].push_back((const char*)e->data);
        }
    }
    LIST_Delete(&list);
}

static void M_PlayTrack(const char* track) {
    if (!track || !*track) return;
    g_music_stopped_explicitly = false;
    g_current_track = track;
#if FNTECH2_USE_AVCODEC
    std::string path = track;
    if (path.rfind("music/", 0) != 0) path = "music/" + path;
    if (path.find('.') == std::string::npos) path += ".ogg";
    const bool has_playlist = (g_current_category >= 0 && g_current_category < MUSIC_MAX &&
                               g_music_lists[g_current_category].size() > 1);
    g_track_active = ::OGG_PlayTrackByName(path.c_str(), !has_playlist);
#endif
}

static void M_Change_f(void) {
    if (Cmd_Argc() < 2) return;
    const char* catName = Cmd_Argv(1);
    int cat = MUSIC_MAIN;
    if (Q_streq(catName, "geoscape")) cat = MUSIC_GEOSCAPE;
    else if (Q_streq(catName, "battlescape")) cat = MUSIC_BATTLESCAPE;
    else if (Q_streq(catName, "aircombat")) cat = MUSIC_AIRCOMBAT;
    else if (Q_streq(catName, "main")) cat = MUSIC_MAIN;

    g_current_category = cat;
    g_music_stopped_explicitly = false;
    if (!g_music_lists[cat].empty()) {
        g_current_track_idx = (size_t)(rand() % (int)g_music_lists[cat].size());
        Cvar_Set("snd_music", "%s", g_music_lists[cat][g_current_track_idx].c_str());
        snd_music->modified = true;
    }
}

static void M_Stop_f(void) {
    g_music_stopped_explicitly = true;
    M_Stop();
}

void M_Init(void) {
    snd_music = Cvar_Get("snd_music", "van_theme", 0, "Background music track");
    snd_music_volume = Cvar_Get("snd_music_volume", "0.5", CVAR_ARCHIVE, "Music volume");
    Cmd_AddCommand("music_change", M_Change_f, "Change music category");
    Cmd_AddCommand("music_stop", M_Stop_f, "Stop background music");
    g_music_started = false;
    g_music_stopped_explicitly = false;
    g_roq_audio_active = false;
#if FNTECH2_USE_AVCODEC
    if (snd_music_volume) {
        ::OGG_SyncVolumeFromLegacy(snd_music_volume->value);
    }
#endif
}

void M_Stop(void) {
    g_current_track.clear();
    g_track_active = false;
#if FNTECH2_USE_AVCODEC
    ::OGG_Stop();
#endif
}

void M_Shutdown(void) {
    M_Stop();
    g_music_started = false;
    for (int i = 0; i < MUSIC_MAX; ++i) g_music_lists[i].clear();
}

void M_Frame(void) {
    if (!s_env.initialized || !snd_music) return;

#if FNTECH2_USE_AVCODEC
    if (snd_music_volume && snd_music_volume->modified) {
        snd_music_volume->modified = false;
        ::OGG_SyncVolumeFromLegacy(snd_music_volume->value);
    }
#endif

    if (g_roq_audio_active)
        return;

    if (!g_music_started && !g_music_stopped_explicitly) {
        g_music_started = true;
        if (Q_strvalid(snd_music->string)) {
            snd_music->modified = false;
            M_PlayTrack(snd_music->string);
            return;
        }
    }

    if (snd_music->modified) {
        snd_music->modified = false;
        if (Q_strvalid(snd_music->string)) {
            M_PlayTrack(snd_music->string);
        } else {
            g_music_stopped_explicitly = true;
            M_Stop();
        }
        return;
    }

#if FNTECH2_USE_AVCODEC
    /* Rotate to next track in the active UFO:AI category playlist upon EOF */
    if (g_track_active && !g_music_stopped_explicitly && !g_current_track.empty() && !::OGG_IsPlaying() &&
        g_current_category >= 0 && g_current_category < MUSIC_MAX &&
        g_music_lists[g_current_category].size() > 1) {
        g_track_active = false;
        const auto& list = g_music_lists[g_current_category];
        g_current_track_idx = (g_current_track_idx + 1) % list.size();
        Cvar_Set("snd_music", "%s", list[g_current_track_idx].c_str());
        snd_music->modified = false;
        M_PlayTrack(list[g_current_track_idx].c_str());
    }
#endif
}

void M_AddToSampleBuffer(musicStream_t* userdata, int rate, int samples, const byte* data) {
    if (!userdata || !data || samples <= 0 || rate <= 0) return;
    if (!g_roq_audio_active) {
        g_roq_audio_active = true;
#if FNTECH2_USE_AVCODEC
        ::OGG_Stop();
#endif
    }
    userdata->playing = true;
    ::S_RawSamples(samples, rate, 2, 2, data);
}

void M_StopMusicStream(musicStream_t* userdata) {
    if (userdata) userdata->playing = false;
    if (g_roq_audio_active) {
        g_roq_audio_active = false;
        if (!g_music_stopped_explicitly && !g_current_track.empty()) {
            M_PlayTrack(g_current_track.c_str());
        }
    }
}

} // namespace ufoai
