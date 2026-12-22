/*
Copyright (C) 2026 fnTech2 contributors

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

/*
 * Spatial acoustic realism helpers (AUD-03):
 *   - Ray-traced wall/door/liquid occlusion probe geometry & filter curves
 *     (clean-room C99, referencing fnTech3's AudioOcclusion design)
 *   - Per-source air absorption & dry-bus isolation policy
 *   - Cross-profile UI dry-bus & dialogue bus classification
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define S_OCC_MIN_DISTANCE          64.0f
#define S_OCC_PROBE_FAN_DISTANCE    96.0f
#define S_OCC_PROBE_SPREAD_SCALE    0.04f
#define S_OCC_PROBE_SPREAD_MIN      10.0f
#define S_OCC_PROBE_SPREAD_MAX      28.0f
#define S_OCC_PARTIAL_BIAS          0.18f
#define S_OCC_CENTER_BLOCKED_MIN    0.55f
#define S_OCC_SURFACE_BIAS          2.0f
#define S_OCC_SURFACE_ESCAPE        4.0f
#define S_OCC_THINNEST_BRUSH        8.0f

#define S_OCC_DIRECT_ATTEN          0.72f
#define S_OCC_DIRECT_GAIN_MIN       0.18f
#define S_OCC_DIRECT_HF_CUT         0.92f
#define S_OCC_DIRECT_HF_MIN         0.08f
#define S_OCC_WET_BOOST             0.35f
#define S_OCC_WET_HF_CUT            0.42f
#define S_OCC_WET_HF_MIN            0.08f
#define S_OCC_WET_NEAR_LEVEL        0.55f
#define S_OCC_WET_DIST_LEVEL        0.45f

/* Quake world units to meters (~1 inch per unit). */
#define S_METERS_PER_QUAKE_UNIT     0.0254f

typedef enum {
    SND_BUS_WORLD = 0,
    SND_BUS_UI_DRY = 1,
    SND_BUS_DIALOGUE = 2,
} s_sound_bus_t;

typedef struct {
    float   direct_gain;
    float   direct_hf;
    float   wet_gain;
    float   wet_hf;
    bool    bypass_direct_filter;
    bool    bypass_reverb_send;
} s_acoustic_filter_t;

/* One mix per looping sound, in order of first appearance in the snapshot. */
typedef struct {
    int     sound;
    int     entnum;
    float   volume;
    float   dist_mult;
    float   left;
    float   right;
    float   weighted_origin[3];
    float   weight;
} s_loop_mix_t;

/* Both arrays have capacity entries. Initialize slots to zero once, then reset
 * only count each frame. A stale slot must also match the current sound ID.
 * Pass NULL for origin when the mixer doesn't need a spatial centroid. */
static inline void S_AccumulateLoopMix(s_loop_mix_t *mixes, int *slots, int capacity,
                                        int *count, int sound, int entnum,
                                        float volume, float dist_mult, float left,
                                        float right, const float *origin)
{
    if (sound <= 0 || sound >= capacity)
        return;

    int slot = slots[sound];
    if (slot >= *count || mixes[slot].sound != sound) {
        slots[sound] = slot = (*count)++;
        mixes[slot] = (s_loop_mix_t){ .sound = sound, .volume = volume, .dist_mult = dist_mult };
    }
    s_loop_mix_t *mix = &mixes[slot];
    mix->entnum = entnum;
    mix->left += left;
    mix->right += right;
    if (origin && left + right > 0.0f) {
        float w = left + right;
        for (int i = 0; i < 3; i++)
            mix->weighted_origin[i] += w * origin[i];
        mix->weight += w;
    }
}

/* Offset a surface-hugging impact/explosion sound origin slightly toward the
 * listener (<= 4 units, strictly under half the thinnest 8-unit brush) so
 * visible blasts are not falsely occluded by the wall they impacted. */
void S_Acoustics_SurfaceEscapeOrigin(const float src[3],
                                     const float listener[3],
                                     float escape_dist,
                                     float out_origin[3]);

/* Build 1 (close) or 5 (center + 4 perpendicular fan) target points around src
 * for occlusion ray tracing from listener -> target. Returns probe count (1..5). */
int S_Acoustics_BuildProbeFan(const float src[3],
                              const float listener[3],
                              float out_targets[5][3]);

/* Convert probe hit counts and optional liquid boundary crossing into raw [0..1] occlusion. */
float S_Acoustics_OcclusionFromHits(int blocked, int total,
                                    bool center_blocked,
                                    float liquid_penalty);

/* Apply user occlusion strength and active zone multiplier, clamped to [0..1]. */
float S_Acoustics_ApplyStrength(float raw_occlusion,
                                float strength,
                                float zone_multiplier);

/* Exponentially smooth occlusion over dt_sec to eliminate abrupt filter pops. */
float S_Acoustics_SmoothOcclusion(float current, float target, float dt_sec);

/* Compute combined OpenAL EFX direct and wet low-pass filter gains.
 * Guarantees strict dry-bus isolation when bus == SND_BUS_UI_DRY. */
void S_Acoustics_ComputeFilter(float occlusion,
                               float env_direct_lf,
                               float env_direct_hf,
                               float env_wet_gain,
                               float env_wet_hf,
                               float distance_mix,
                               bool underwater,
                               float underwater_hf,
                               s_sound_bus_t bus,
                               bool reverb_enabled,
                               s_acoustic_filter_t *out);

/* Classify a sound playback request into World, UI Dry Bus, or Dialogue Bus. */
s_sound_bus_t S_Acoustics_ClassifyBus(const char *sfx_name,
                                      int entnum,
                                      int listener_ent,
                                      int entchannel,
                                      bool is_local_call,
                                      bool in_menu,
                                      bool caption_is_dialogue);

/* True when a sound path matches known UI/menu/chat/announcer patterns. */
bool S_Acoustics_IsUiDryPath(const char *sfx_name);

/* True when a sound path matches known dialogue/speech/briefing/VO patterns. */
bool S_Acoustics_IsDialoguePath(const char *sfx_name);

/* Compute effective channel volume multiplier for the given bus. */
float S_Acoustics_BusVolumeScale(s_sound_bus_t bus, float dialogue_volume);

/* AUD-05: True when a 3D source is beyond its audible rolloff range so world
 * occlusion ray-tracing can be skipped safely. */
bool S_Acoustics_ShouldSkipAudibleOcclusion(float dist,
                                            float dist_mult,
                                            float master_vol);

/* AUD-05: Priority score for per-frame occlusion trace budgeting (higher traces first). */
float S_Acoustics_ChannelTracePriority(bool is_fresh,
                                       float dist,
                                       float master_vol,
                                       float dist_mult,
                                       unsigned age_ms);

/* AUD-05: Perceptual voice-stealing keep-priority score (higher = harder to steal).
 * Strictly protects SND_BUS_UI_DRY and SND_BUS_DIALOGUE from world-SFX eviction. */
float S_Acoustics_VoiceStealScore(s_sound_bus_t bus,
                                  bool is_listener,
                                  float master_vol,
                                  float atten,
                                  float occlusion,
                                  int life_left_ms);

/* AUD-05: Smoothly update dialogue ducking multiplier (1.0 when idle,
 * (1 - duck_amount) while active dialogue plays, ~120 ms attack / ~450 ms release). */
float S_Acoustics_UpdateDuckingGain(float current_gain,
                                    bool dialogue_active,
                                    float duck_amount,
                                    float dt_sec);

/* AUD-05: Compute subtle OpenAL EAX early-reflection pan vector in OpenAL listener
 * space (+X right, +Y up, -Z forward) steering toward an open portal or hallway. */
void S_Acoustics_ComputeReflectionPan(const float open_dir_world[3],
                                      const float listener_forward[3],
                                      const float listener_right[3],
                                      const float listener_up[3],
                                      float strength,
                                      float out_pan[3]);

/* AUD-05: High-FPS-safe EMA-smoothed velocity estimator for Doppler that tolerates
 * sub-millisecond frames and rejects teleport/respawn jumps cleanly. */
void S_Acoustics_SmoothVelocity(const float cur_pos[3],
                                const float prev_pos[3],
                                float dt_sec,
                                const float prev_vel[3],
                                bool has_prev_vel,
                                float max_jump_dist,
                                float max_speed,
                                float out_vel[3]);

/* AUD-05: Parse Vorbis/Opus LOOPSTART / LOOPLENGTH / LOOPEND tags (supporting
 * integer sample indices or MM:SS.mmm timestamps) into [loop_start, loop_end) samples. */
bool S_Acoustics_ParseMusicLoopTags(const char *loop_start_str,
                                    const char *loop_length_str,
                                    const char *loop_end_str,
                                    int sample_rate,
                                    int64_t *out_loop_start,
                                    int64_t *out_loop_end);

#ifdef __cplusplus
}
#endif
