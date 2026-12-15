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

#include "acoustics.h"

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

static float ac_clampf(float v, float lo, float hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static bool ac_prefix_ci(const char *s, const char *prefix)
{
    if (!s || !prefix)
        return false;
    while (*prefix) {
        if (!*s || tolower((unsigned char)*s) != tolower((unsigned char)*prefix))
            return false;
        s++;
        prefix++;
    }
    return true;
}

static bool ac_contains_ci(const char *haystack, const char *needle)
{
    if (!haystack || !needle || !*needle)
        return false;
    size_t nlen = strlen(needle);
    for (const char *p = haystack; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i] &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nlen)
            return true;
    }
    return false;
}

void S_Acoustics_SurfaceEscapeOrigin(const float src[3],
                                     const float listener[3],
                                     float escape_dist,
                                     float out_origin[3])
{
    if (!src || !out_origin)
        return;

    out_origin[0] = src[0];
    out_origin[1] = src[1];
    out_origin[2] = src[2];

    if (!listener || escape_dist <= 0.0f)
        return;

    /* Clamp strictly below half the thinnest 8-unit structural brush so an
     * offset can never tunnel through a wall onto the listener's side. */
    float max_step = S_OCC_SURFACE_ESCAPE;
    if (escape_dist > max_step)
        escape_dist = max_step;

    float dx = listener[0] - src[0];
    float dy = listener[1] - src[1];
    float dz = listener[2] - src[2];
    float dist = sqrtf(dx * dx + dy * dy + dz * dz);
    if (dist <= escape_dist + 1.0f || dist < 1e-4f)
        return;

    float inv = escape_dist / dist;
    out_origin[0] = src[0] + dx * inv;
    out_origin[1] = src[1] + dy * inv;
    out_origin[2] = src[2] + dz * inv;
}

int S_Acoustics_BuildProbeFan(const float src[3],
                              const float listener[3],
                              float out_targets[5][3])
{
    if (!src || !listener || !out_targets)
        return 0;

    out_targets[0][0] = src[0];
    out_targets[0][1] = src[1];
    out_targets[0][2] = src[2];

    float dx = src[0] - listener[0];
    float dy = src[1] - listener[1];
    float dz = src[2] - listener[2];
    float dist = sqrtf(dx * dx + dy * dy + dz * dz);
    if (dist <= S_OCC_PROBE_FAN_DISTANCE || dist < 1e-4f)
        return 1;

    float fx = dx / dist;
    float fy = dy / dist;
    float fz = dz / dist;

    /* Choose stable reference up vector not colinear with forward direction. */
    float ux = 0.0f, uy = 0.0f, uz = 1.0f;
    if (fabsf(fz) > 0.92f) {
        ux = 1.0f;
        uy = 0.0f;
        uz = 0.0f;
    }

    /* right = normalize(cross(forward, up)) */
    float rx = fy * uz - fz * uy;
    float ry = fz * ux - fx * uz;
    float rz = fx * uy - fy * ux;
    float rlen = sqrtf(rx * rx + ry * ry + rz * rz);
    if (rlen < 1e-5f)
        return 1;
    rx /= rlen;
    ry /= rlen;
    rz /= rlen;

    /* ortho_up = cross(right, forward) */
    float ox = ry * fz - rz * fy;
    float oy = rz * fx - rx * fz;
    float oz = rx * fy - ry * fx;

    float spread = ac_clampf(dist * S_OCC_PROBE_SPREAD_SCALE,
                             S_OCC_PROBE_SPREAD_MIN,
                             S_OCC_PROBE_SPREAD_MAX);

    /* +right, -right, +up, -up */
    out_targets[1][0] = src[0] + rx * spread;
    out_targets[1][1] = src[1] + ry * spread;
    out_targets[1][2] = src[2] + rz * spread;

    out_targets[2][0] = src[0] - rx * spread;
    out_targets[2][1] = src[1] - ry * spread;
    out_targets[2][2] = src[2] - rz * spread;

    out_targets[3][0] = src[0] + ox * spread;
    out_targets[3][1] = src[1] + oy * spread;
    out_targets[3][2] = src[2] + oz * spread;

    out_targets[4][0] = src[0] - ox * spread;
    out_targets[4][1] = src[1] - oy * spread;
    out_targets[4][2] = src[2] - oz * spread;

    return 5;
}

float S_Acoustics_OcclusionFromHits(int blocked, int total,
                                    bool center_blocked,
                                    float liquid_penalty)
{
    float occ = 0.0f;
    if (blocked > 0 && total > 0) {
        occ = ac_clampf((float)blocked / (float)total, 0.0f, 1.0f);
        if (blocked < total) {
            occ = S_OCC_PARTIAL_BIAS + occ * (1.0f - S_OCC_PARTIAL_BIAS);
        }
        if (center_blocked && occ < S_OCC_CENTER_BLOCKED_MIN) {
            occ = S_OCC_CENTER_BLOCKED_MIN;
        }
    }

    if (liquid_penalty > 0.0f) {
        float lp = ac_clampf(liquid_penalty, 0.0f, 1.0f);
        /* Combine probabilistically so solid + liquid saturates smoothly at 1.0 */
        occ = 1.0f - (1.0f - occ) * (1.0f - lp);
    }

    return ac_clampf(occ, 0.0f, 1.0f);
}

float S_Acoustics_ApplyStrength(float raw_occlusion,
                                float strength,
                                float zone_multiplier)
{
    if (raw_occlusion <= 0.0f || strength <= 0.0f || zone_multiplier <= 0.0f)
        return 0.0f;
    return ac_clampf(ac_clampf(raw_occlusion, 0.0f, 1.0f) * strength * zone_multiplier,
                     0.0f, 1.0f);
}

float S_Acoustics_SmoothOcclusion(float current, float target, float dt_sec)
{
    target = ac_clampf(target, 0.0f, 1.0f);
    current = ac_clampf(current, 0.0f, 1.0f);
    if (dt_sec <= 0.0f)
        return current;
    if (dt_sec >= 0.5f)
        return target;

    /* ~90 ms smoothing time constant: responsive behind pillars/doors, zero clicks. */
    float alpha = 1.0f - expf(-dt_sec / 0.09f);
    float next = current + (target - current) * alpha;
    if (fabsf(next - target) < 0.002f)
        return target;
    return ac_clampf(next, 0.0f, 1.0f);
}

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
                               s_acoustic_filter_t *out)
{
    if (!out)
        return;

    /* Strict UI/menu/chat/announcer dry-bus guarantee: never apply room EFX
     * reverb, wall occlusion, or underwater low-pass muffling. */
    if (bus == SND_BUS_UI_DRY) {
        out->direct_gain = 1.0f;
        out->direct_hf = 1.0f;
        out->wet_gain = 0.0f;
        out->wet_hf = 1.0f;
        out->bypass_direct_filter = true;
        out->bypass_reverb_send = true;
        return;
    }

    float occ = ac_clampf(occlusion, 0.0f, 1.0f);
    float dlf = ac_clampf(env_direct_lf, 0.05f, 1.0f);
    float dhf = ac_clampf(env_direct_hf, 0.05f, 1.0f);
    float wgain = ac_clampf(env_wet_gain, 0.0f, 1.0f);
    float whf = ac_clampf(env_wet_hf, 0.05f, 1.0f);
    float dmix = ac_clampf(distance_mix, 0.0f, 1.0f);

    float direct_gain = dlf * fmaxf(S_OCC_DIRECT_GAIN_MIN, 1.0f - occ * S_OCC_DIRECT_ATTEN);
    float direct_hf = fmaxf(S_OCC_DIRECT_HF_MIN,
                            fminf(dhf * (1.0f - occ * S_OCC_DIRECT_HF_CUT), 1.0f));

    if (underwater) {
        float uw_hf = ac_clampf(underwater_hf, 0.001f, 1.0f);
        direct_hf *= uw_hf;
        if (direct_hf < 0.001f)
            direct_hf = 0.001f;
    }

    float wet_gain = 0.0f;
    float wet_hf = 1.0f;
    if (reverb_enabled) {
        wet_gain = ac_clampf(wgain * (S_OCC_WET_NEAR_LEVEL + dmix * S_OCC_WET_DIST_LEVEL) +
                             occ * S_OCC_WET_BOOST,
                             0.0f, 1.0f);
        wet_hf = fmaxf(S_OCC_WET_HF_MIN,
                       fminf(whf * (1.0f - occ * S_OCC_WET_HF_CUT), 1.0f));
        if (underwater) {
            wet_hf *= ac_clampf(underwater_hf, 0.05f, 1.0f);
            if (wet_hf < 0.02f)
                wet_hf = 0.02f;
        }
    }

    out->direct_gain = ac_clampf(direct_gain, 0.01f, 1.0f);
    out->direct_hf = ac_clampf(direct_hf, 0.001f, 1.0f);
    out->wet_gain = wet_gain;
    out->wet_hf = ac_clampf(wet_hf, 0.01f, 1.0f);
    out->bypass_direct_filter = (!underwater && occ <= 0.001f &&
                                 dlf >= 0.999f && dhf >= 0.999f);
    out->bypass_reverb_send = (!reverb_enabled || wet_gain <= 0.001f);
}

static const char *ac_strip_sound_root(const char *name)
{
    if (!name)
        return "";
    if (ac_prefix_ci(name, "sound/"))
        return name + 6;
    if (ac_prefix_ci(name, "sounds/"))
        return name + 7;
    return name;
}

bool S_Acoustics_IsUiDryPath(const char *sfx_name)
{
    if (!sfx_name || !sfx_name[0])
        return false;

    const char *rel = ac_strip_sound_root(sfx_name);
    if (ac_prefix_ci(rel, "misc/menu") ||
        ac_prefix_ci(rel, "misc/talk") ||
        ac_prefix_ci(rel, "misc/secret") ||
        ac_prefix_ci(rel, "misc/keytry") ||
        ac_prefix_ci(rel, "misc/hit") ||
        ac_prefix_ci(rel, "ui/") ||
        ac_prefix_ci(rel, "menu/") ||
        ac_prefix_ci(rel, "interface/") ||
        ac_prefix_ci(rel, "feedback/") ||
        ac_prefix_ci(rel, "announcer/") ||
        ac_prefix_ci(rel, "vo/announcer") ||
        ac_prefix_ci(rel, "items/message") ||
        ac_prefix_ci(rel, "raven/menu") ||
        ac_prefix_ci(rel, "gui/")) {
        return true;
    }

    return false;
}

bool S_Acoustics_IsDialoguePath(const char *sfx_name)
{
    if (!sfx_name || !sfx_name[0])
        return false;

    /* UI dry paths take precedence over dialogue matching (e.g., misc/talk). */
    if (S_Acoustics_IsUiDryPath(sfx_name))
        return false;

    const char *rel = ac_strip_sound_root(sfx_name);
    if (ac_prefix_ci(rel, "voice/") ||
        ac_prefix_ci(rel, "voices/") ||
        ac_prefix_ci(rel, "speech/") ||
        ac_prefix_ci(rel, "vo/") ||
        ac_prefix_ci(rel, "dialogue/") ||
        ac_prefix_ci(rel, "dialog/") ||
        ac_prefix_ci(rel, "radio/") ||
        ac_prefix_ci(rel, "narrator/") ||
        ac_prefix_ci(rel, "briefing/") ||
        ac_prefix_ci(rel, "comlink/") ||
        ac_prefix_ci(rel, "npc/") ||
        ac_prefix_ci(rel, "world/voice") ||
        ac_prefix_ci(rel, "world/radio") ||
        ac_prefix_ci(rel, "misc/pc_up") ||
        ac_prefix_ci(rel, "cinematics/") ||
        ac_contains_ci(rel, "/voice/") ||
        ac_contains_ci(rel, "/speech/") ||
        ac_contains_ci(rel, "/dialogue/") ||
        ac_contains_ci(rel, "/dialog/") ||
        ac_contains_ci(rel, "/vo/") ||
        ac_contains_ci(rel, "/radio/") ||
        ac_contains_ci(rel, "/briefing/")) {
        return true;
    }

    return false;
}

s_sound_bus_t S_Acoustics_ClassifyBus(const char *sfx_name,
                                      int entnum,
                                      int listener_ent,
                                      int entchannel,
                                      bool is_local_call,
                                      bool in_menu,
                                      bool caption_is_dialogue)
{
    (void)entnum;
    (void)listener_ent;

    if (S_Acoustics_IsUiDryPath(sfx_name))
        return SND_BUS_UI_DRY;

    /* Local sound calls while in menus or using dedicated UI/once channel (>255)
     * stay strictly on the dry bus so menu audio never echoes or muffles. */
    if (is_local_call && (in_menu || entchannel >= 256))
        return SND_BUS_UI_DRY;

    if (caption_is_dialogue || S_Acoustics_IsDialoguePath(sfx_name))
        return SND_BUS_DIALOGUE;

    if (is_local_call && in_menu)
        return SND_BUS_UI_DRY;

    return SND_BUS_WORLD;
}

float S_Acoustics_BusVolumeScale(s_sound_bus_t bus, float dialogue_volume)
{
    if (bus == SND_BUS_DIALOGUE)
        return ac_clampf(dialogue_volume, 0.0f, 2.0f);
    return 1.0f;
}

bool S_Acoustics_ShouldSkipAudibleOcclusion(float dist,
                                            float dist_mult,
                                            float master_vol)
{
    if (master_vol <= 0.002f)
        return true;
    if (dist_mult <= 0.0f)
        return false;
    if (dist >= 8192.0f)
        return true;

    /* Matches OpenAL AL_LINEAR_DISTANCE_CLAMPED with reference=80, max=8192:
     * gain = 1 - rolloff * (dist - 80) / (8192 - 80) = 1 - dist_mult * (dist - 80). */
    float eff_dist = (dist > 80.0f) ? (dist - 80.0f) : 0.0f;
    float atten = 1.0f - eff_dist * dist_mult;
    if (atten <= 0.0f)
        return true;
    return (master_vol * atten) <= 0.005f;
}

float S_Acoustics_ChannelTracePriority(bool is_fresh,
                                       float dist,
                                       float master_vol,
                                       float dist_mult,
                                       unsigned age_ms)
{
    float base = is_fresh ? 100.0f : 0.0f;
    float eff_dist = (dist > 80.0f) ? (dist - 80.0f) : 0.0f;
    float atten = (dist_mult > 0.0f) ? ac_clampf(1.0f - eff_dist * dist_mult, 0.0f, 1.0f) : 1.0f;
    float loudness = ac_clampf(master_vol, 0.0f, 2.0f) * atten;
    float prox = 1.0f / (1.0f + dist * 0.004f);
    float age_bonus = ac_clampf((float)age_ms * 0.004f, 0.0f, 4.0f);
    return base + loudness * 4.0f + prox * 2.0f + age_bonus;
}

float S_Acoustics_VoiceStealScore(s_sound_bus_t bus,
                                  bool is_listener,
                                  float master_vol,
                                  float atten,
                                  float occlusion,
                                  int life_left_ms)
{
    if (bus == SND_BUS_UI_DRY)
        return 1000.0f;
    if (bus == SND_BUS_DIALOGUE)
        return 500.0f + ac_clampf(master_vol, 0.0f, 2.0f);

    float score = is_listener ? 100.0f : 0.0f;
    float occ_factor = 1.0f - 0.6f * ac_clampf(occlusion, 0.0f, 1.0f);
    float eff_loud = ac_clampf(master_vol, 0.0f, 2.0f) * ac_clampf(atten, 0.0f, 1.0f) * occ_factor;
    float life_norm = (life_left_ms > 0) ? ac_clampf((float)life_left_ms / 1500.0f, 0.0f, 1.0f) : 0.0f;
    return score + eff_loud * 10.0f + life_norm * 0.75f;
}

float S_Acoustics_UpdateDuckingGain(float current_gain,
                                    bool dialogue_active,
                                    float duck_amount,
                                    float dt_sec)
{
    float amt = ac_clampf(duck_amount, 0.0f, 0.85f);
    float target = dialogue_active ? (1.0f - amt) : 1.0f;
    float cur = ac_clampf(current_gain, 0.1f, 1.0f);

    if (amt <= 0.001f)
        return 1.0f;
    if (dt_sec <= 0.0f)
        return cur;
    if (dt_sec >= 1.0f)
        return target;

    /* Fast smooth attack (~120 ms) when dialogue begins, gentler release (~450 ms) after. */
    float tau = (target < cur) ? 0.12f : 0.45f;
    float alpha = 1.0f - expf(-dt_sec / tau);
    float next = cur + (target - cur) * alpha;
    if (fabsf(next - target) < 0.002f)
        return target;
    return ac_clampf(next, 0.1f, 1.0f);
}

void S_Acoustics_ComputeReflectionPan(const float open_dir_world[3],
                                      const float listener_forward[3],
                                      const float listener_right[3],
                                      const float listener_up[3],
                                      float strength,
                                      float out_pan[3])
{
    if (!out_pan)
        return;
    out_pan[0] = 0.0f;
    out_pan[1] = 0.0f;
    out_pan[2] = 0.0f;

    if (!open_dir_world || !listener_forward || !listener_right || !listener_up)
        return;

    float len = sqrtf(open_dir_world[0] * open_dir_world[0] +
                      open_dir_world[1] * open_dir_world[1] +
                      open_dir_world[2] * open_dir_world[2]);
    if (len < 1e-4f || strength <= 0.001f)
        return;

    float dx = open_dir_world[0] / len;
    float dy = open_dir_world[1] / len;
    float dz = open_dir_world[2] / len;

    /* OpenAL EFX pan space: +X = right, +Y = up, -Z = forward. */
    float rx = dx * listener_right[0]   + dy * listener_right[1]   + dz * listener_right[2];
    float ry = dx * listener_up[0]      + dy * listener_up[1]      + dz * listener_up[2];
    float rf = dx * listener_forward[0] + dy * listener_forward[1] + dz * listener_forward[2];

    float s = ac_clampf(strength, 0.0f, 0.5f);
    out_pan[0] = ac_clampf(rx * s, -0.5f, 0.5f);
    out_pan[1] = ac_clampf(ry * s, -0.5f, 0.5f);
    out_pan[2] = ac_clampf(-rf * s, -0.5f, 0.5f);
}

void S_Acoustics_SmoothVelocity(const float cur_pos[3],
                                const float prev_pos[3],
                                float dt_sec,
                                const float prev_vel[3],
                                bool has_prev_vel,
                                float max_jump_dist,
                                float max_speed,
                                float out_vel[3])
{
    if (!out_vel)
        return;
    out_vel[0] = 0.0f;
    out_vel[1] = 0.0f;
    out_vel[2] = 0.0f;

    if (!cur_pos || !prev_pos)
        return;

    /* High-FPS guard: if two updates land within < 0.05 ms, preserve prior smoothed velocity
     * instead of snapping to zero or dividing by near-zero dt. */
    if (dt_sec < 0.00005f) {
        if (has_prev_vel && prev_vel) {
            out_vel[0] = prev_vel[0];
            out_vel[1] = prev_vel[1];
            out_vel[2] = prev_vel[2];
        }
        return;
    }
    if (dt_sec > 0.25f)
        return;

    float dx = cur_pos[0] - prev_pos[0];
    float dy = cur_pos[1] - prev_pos[1];
    float dz = cur_pos[2] - prev_pos[2];
    float dist = sqrtf(dx * dx + dy * dy + dz * dz);
    if (max_jump_dist <= 0.0f)
        max_jump_dist = 256.0f;
    if (dist > max_jump_dist) {
        /* Reject teleporter / respawn discontinuity cleanly. */
        return;
    }

    float inv_dt = 1.0f / dt_sec;
    float vx = dx * inv_dt;
    float vy = dy * inv_dt;
    float vz = dz * inv_dt;

    if (max_speed <= 0.0f)
        max_speed = 4000.0f;
    float spd = sqrtf(vx * vx + vy * vy + vz * vz);
    if (spd > max_speed && spd > 1e-4f) {
        float sc = max_speed / spd;
        vx *= sc;
        vy *= sc;
        vz *= sc;
    }

    if (has_prev_vel && prev_vel) {
        /* ~45 ms exponential smoothing eliminates 10 Hz snapshot step & high-FPS jitter. */
        float alpha = 1.0f - expf(-dt_sec / 0.045f);
        vx = prev_vel[0] + (vx - prev_vel[0]) * alpha;
        vy = prev_vel[1] + (vy - prev_vel[1]) * alpha;
        vz = prev_vel[2] + (vz - prev_vel[2]) * alpha;
    }

    out_vel[0] = vx;
    out_vel[1] = vy;
    out_vel[2] = vz;
}

static bool ac_parse_loop_value(const char *str, int sample_rate, int64_t *out_samples)
{
    if (!str || !*str || !out_samples)
        return false;
    while (*str && isspace((unsigned char)*str))
        str++;
    if (!*str || *str == '-')
        return false;

    /* Support HH:MM:SS.mmm or MM:SS.mmm timestamps in addition to raw sample integers. */
    if (strchr(str, ':') != NULL) {
        if (sample_rate <= 0)
            return false;
        double parts[3] = { 0.0, 0.0, 0.0 };
        int nparts = 0;
        const char *p = str;
        while (*p && nparts < 3) {
            char *endp = NULL;
            double v = strtod(p, &endp);
            if (!endp || endp == p || v < 0.0)
                return false;
            parts[nparts++] = v;
            if (*endp == ':') {
                p = endp + 1;
            } else {
                p = endp;
                break;
            }
        }
        while (*p && isspace((unsigned char)*p))
            p++;
        if (*p != '\0' || nparts < 2)
            return false;
        double sec = (nparts == 3)
            ? (parts[0] * 3600.0 + parts[1] * 60.0 + parts[2])
            : (parts[0] * 60.0 + parts[1]);
        if (sec < 0.0 || sec > 86400.0)
            return false;
        *out_samples = (int64_t)(sec * (double)sample_rate + 0.5);
        return true;
    }

    char *endp = NULL;
    long long v = strtoll(str, &endp, 10);
    if (!endp || endp == str || v < 0)
        return false;
    while (*endp && isspace((unsigned char)*endp))
        endp++;
    if (*endp != '\0')
        return false;
    *out_samples = (int64_t)v;
    return true;
}

bool S_Acoustics_ParseMusicLoopTags(const char *loop_start_str,
                                    const char *loop_length_str,
                                    const char *loop_end_str,
                                    int sample_rate,
                                    int64_t *out_loop_start,
                                    int64_t *out_loop_end)
{
    if (out_loop_start) *out_loop_start = -1;
    if (out_loop_end) *out_loop_end = -1;

    int64_t start = -1;
    int64_t length = -1;
    int64_t end = -1;

    bool has_start = ac_parse_loop_value(loop_start_str, sample_rate, &start);
    bool has_len = ac_parse_loop_value(loop_length_str, sample_rate, &length);
    bool has_end = ac_parse_loop_value(loop_end_str, sample_rate, &end);

    if (!has_start && !has_len && !has_end)
        return false;
    if (!has_start)
        start = 0;

    int64_t resolved_end = -1;
    if (has_len && length > 0) {
        resolved_end = start + length;
    } else if (has_end && end > start) {
        resolved_end = end;
    }

    if (start < 0)
        return false;
    if (start == 0 && resolved_end <= 0)
        return false;

    if (out_loop_start) *out_loop_start = start;
    if (out_loop_end) *out_loop_end = resolved_end;
    return true;
}
