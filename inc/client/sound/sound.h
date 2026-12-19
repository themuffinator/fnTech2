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

void S_PreopenAudioAsync(void);
void S_CancelAudioPreopen(void);
void S_Init(void);
void S_Shutdown(void);

// if origin is NULL, the sound will be dynamically sourced from the entity
void S_StartSound(const vec3_t origin, int entnum, int entchannel,
                  qhandle_t sfx, float fvol, float attenuation, float timeofs);
void S_StartSoundPitch(const vec3_t origin, int entnum, int entchannel,
                       qhandle_t sfx, float fvol, float attenuation, float timeofs,
                       float pitch);
void S_ParseStartSound(void);
void S_StartLocalSound(const char *s);
void S_StartLocalSoundOnce(const char *s);

void S_FreeAllSounds(void);
void S_StopAllSounds(void);
void S_Update(void);

void S_Activate(void);

void S_BeginRegistration(void);
qhandle_t S_RegisterSound(const char *sample);
qhandle_t S_RegisterPCM(const char *name, int rate, int width, int channels,
                        int samples, const byte *data);
void S_EndRegistration(void);

#define MAX_RAW_SAMPLES     8192

void S_RawSamples(int samples, int rate, int width, int channels, const void *data);
int S_GetSampleRate(void);
bool S_SupportsFloat(void);
void S_PauseRawSamples(bool paused);
void S_SetRawVolume(float volume);

void S_EnumOutputDevices(void (*sink)(const char *device_name, void *ctx), void *ctx);
const char *S_GetActiveOutputDevice(void);
const char *S_GetHrtfStatusString(void);
const char *S_GetOutputModeString(void);
void S_EnumHrtfs(void (*sink)(int index, const char *hrtf_name, void *ctx), void *ctx);
unsigned S_GetOutputDeviceListGeneration(void);
bool S_UseNearestBspSoundOrigin(void);

/* Competitive audio category volume classification (Q2MP-04) */
typedef enum {
    S_CAT_GENERAL = 0,
    S_CAT_WEAPONS,
    S_CAT_FOOTSTEPS,
    S_CAT_ITEMS,
    S_CAT_CHAT,
    S_CAT_HITSOUND,
} s_sound_category_t;

s_sound_category_t S_ClassifySoundCategory(const char *sfx_name, int entchannel);

/* Bounded audio memory residency & low-memory trimming (AUD-04 / PERF-13) */
typedef struct {
    size_t      resident_sfx_bytes;
    size_t      stream_ring_bytes;
    size_t      budget_bytes;
    size_t      peak_sfx_bytes;
    unsigned    resident_sfx_count;
    unsigned    total_sfx_slots;
    unsigned    evicted_count;
    unsigned    trim_count;
} s_residency_stats_t;

void S_TrimMemory(bool aggressive);
void S_GetResidencyStats(s_residency_stats_t *out);

/* Universal playback-driven dialogue subtitles / closed captions (AUD-04 / AUD-05) */
typedef struct {
    char        speaker[64];
    char        text[256];
    float       alpha;
    bool        is_dialogue;
    int8_t      dir_hint;   /* -1 = off-screen left '<', 0 = front/center, +1 = off-screen right '>' */
} s_subtitle_line_t;

void S_Subtitles_Push(const char *speaker, const char *text, float duration_sec, bool is_dialogue);
void S_Subtitles_PushEx(const char *speaker, const char *text, float duration_sec,
                        bool is_dialogue, int8_t dir_hint);
size_t S_Subtitles_GetVisible(s_subtitle_line_t *out_lines, size_t max_lines);
void S_Subtitles_FormatLine(const s_subtitle_line_t *line, char *out_buf, size_t out_size);
void S_Subtitles_Clear(void);
void S_Subtitles_Reload(void);

#if USE_AVCODEC
void OGG_Play(void);
void OGG_Stop(void);
void OGG_OnSoundShutdown(void);
bool OGG_PlayTrackByName(const char *track_name, bool loop);
bool OGG_TryPlayTrackByName(const char *track_name, bool loop);
bool OGG_PlayChainedTrack(const char *first_track, const char *loop_track);
bool OGG_IsPlaying(void);
void OGG_SetPaused(bool paused);
void OGG_Update(void);
void OGG_LoadTrackList(void);
void OGG_Init(void);
void OGG_Shutdown(void);
void OGG_Restart(void);
void OGG_SyncVolumeFromLegacy(float value);
bool OGG_GetNowPlaying(char *out_title, size_t title_size,
                       char *out_format, size_t format_size,
                       bool *out_paused, float *out_toast_alpha);
size_t OGG_GetStreamRingBytes(void);
#else
#define OGG_Play()                      (void)0
#define OGG_Stop()                      (void)0
#define OGG_OnSoundShutdown()           (void)0
#define OGG_PlayTrackByName(name, loop) (false)
#define OGG_TryPlayTrackByName(name, loop) (false)
#define OGG_PlayChainedTrack(first, loop) (false)
#define OGG_IsPlaying()                 (false)
#define OGG_SetPaused(paused)           (void)0
#define OGG_Update()                    (void)0
#define OGG_LoadTrackList()             (void)0
#define OGG_Init()                      (void)0
#define OGG_Shutdown()                  (void)0
#define OGG_Restart()                   (void)0
#define OGG_SyncVolumeFromLegacy(v)     (void)(v)
#define OGG_GetNowPlaying(t, ts, f, fs, p, a) (false)
#define OGG_GetStreamRingBytes()        ((size_t)0)
#endif

extern vec3_t   listener_origin;
extern vec3_t   listener_forward;
extern vec3_t   listener_right;
extern vec3_t   listener_up;
extern int      listener_entnum;
