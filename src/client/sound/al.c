/*
Copyright (C) 2010 Andrey Nazarov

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

#include "sound.h"
#include "qal.h"
#include "qal_hotplug.h"
#include "audio_zones.h"
#include "common/game_profile.h"
#include "common/sidecar_pkg.h"
#include "common/json.h"
#include "q1/q1_client.h"

// translates from AL coordinate system to quake
#define AL_UnpackVector(v)  -v[1],v[2],-v[0]
#define AL_CopyVector(a,b)  ((b)[0]=-(a)[1],(b)[1]=(a)[2],(b)[2]=-(a)[0])

// OpenAL implementation should support at least this number of sources
#define MIN_CHANNELS    16

static cvar_t       *al_reverb;
static cvar_t       *al_reverb_lerp_time;
static cvar_t       *s_alReverbGain;
static cvar_t       *s_alOcclusion;
static cvar_t       *s_alOcclusionStrength;
static cvar_t       *s_alAirAbsorption;
static cvar_t       *s_alAudioZones;

static cvar_t       *al_timescale;
static cvar_t       *al_merge_looping;
static cvar_t       *al_resampler;
static cvar_t       *s_doppler;
static cvar_t       *s_doppler_factor;
static cvar_t       *s_doppler_speed;
static cvar_t       *s_alDopplerFactor;
static cvar_t       *s_alDopplerSpeed;
static bool         s_syncing_doppler_cvars;

static vec3_t       s_listener_last_origin;
static unsigned     s_listener_last_time;
static bool         s_listener_has_last_origin;

static ALuint       *s_srcnums;
static ALuint       *s_chan_direct_filters;
static ALuint       *s_chan_wet_filters;
static int          s_numalsources;
static ALuint       s_stream;
static ALuint       s_stream_buffers;
static bool         s_stream_paused;
static float        s_stream_volume = 1.0f;
static bool         s_loop_points;
static bool         s_source_spatialize;
static bool         s_source_resampler;
static bool         s_has_efx_filters;
static int          s_num_resamplers;
static int          s_default_resampler;
static int          s_active_resampler;
static ALuint       s_framecount;
static ALint        s_merge_looping_minval;

static ALuint       s_underwater_filter;
static bool         s_underwater_flag;

/* Active BSP Acoustic Zone (.azb) state (AUD-03) */
static azb_zone_set_t       s_azb_set;
static bool                 s_azb_loaded;
static char                 s_azb_path[MAX_QPATH];
static azb_eval_result_t    s_azb_eval;
static bool                 s_azb_active;
static const azb_zone_t     *s_azb_last_zone;
static const azb_zone_t     *s_azb_last_portal_target;
static float                s_azb_last_portal_blend;
static vec3_t               s_azb_last_eval_pos;
static bool                 s_azb_pos_valid;
static float                s_env_direct_lf = 1.0f;
static float                s_env_direct_hf = 1.0f;
static float                s_env_wet_gain = 0.85f;
static float                s_env_wet_hf = 1.0f;
static float                s_env_occlusion_mult = 1.0f;

// reverb stuff
typedef struct {
    char    material[16];
    int16_t step_id;
} al_reverb_material_t;

typedef struct {
    al_reverb_material_t    *materials; // if null, matches everything
    size_t                  num_materials;
    uint8_t                 preset;
} al_reverb_entry_t;

typedef struct {
    float               dimension;
    al_reverb_entry_t   *reverbs;
    size_t              num_reverbs;
} al_reverb_environment_t;

static size_t                   s_num_default_reverb_environments;
static al_reverb_environment_t  *s_default_reverb_environments;
static bool                     s_default_reverb_loaded;
static char                     s_default_reverb_gamedir[MAX_OSPATH];

static size_t                   s_num_map_reverb_environments;
static al_reverb_environment_t  *s_map_reverb_environments;

// Non-owning active pointer (points to either map override or cached defaults)
static size_t                   s_num_reverb_environments;
static al_reverb_environment_t  *s_reverb_environments;

static ALuint       s_reverb_effect;
static ALuint       s_reverb_slot;

static const EFXEAXREVERBPROPERTIES s_reverb_parameters[] = {
    EFX_REVERB_PRESET_GENERIC,
    EFX_REVERB_PRESET_PADDEDCELL,
    EFX_REVERB_PRESET_ROOM,
    EFX_REVERB_PRESET_BATHROOM,
    EFX_REVERB_PRESET_LIVINGROOM,
    EFX_REVERB_PRESET_STONEROOM,
    EFX_REVERB_PRESET_AUDITORIUM,
    EFX_REVERB_PRESET_CONCERTHALL,
    EFX_REVERB_PRESET_CAVE,
    EFX_REVERB_PRESET_ARENA,
    EFX_REVERB_PRESET_HANGAR,
    EFX_REVERB_PRESET_CARPETEDHALLWAY,
    EFX_REVERB_PRESET_HALLWAY,
    EFX_REVERB_PRESET_STONECORRIDOR,
    EFX_REVERB_PRESET_ALLEY,
    EFX_REVERB_PRESET_FOREST,
    EFX_REVERB_PRESET_CITY,
    EFX_REVERB_PRESET_MOUNTAINS,
    EFX_REVERB_PRESET_QUARRY,
    EFX_REVERB_PRESET_PLAIN,
    EFX_REVERB_PRESET_PARKINGLOT,
    EFX_REVERB_PRESET_SEWERPIPE,
    EFX_REVERB_PRESET_UNDERWATER,
    EFX_REVERB_PRESET_DRUGGED,
    EFX_REVERB_PRESET_DIZZY,
    EFX_REVERB_PRESET_PSYCHOTIC
};

static EFXEAXREVERBPROPERTIES   s_active_reverb;
static EFXEAXREVERBPROPERTIES   s_reverb_lerp_to, s_reverb_lerp_result;
static int                      s_reverb_lerp_start, s_reverb_lerp_time;
static uint8_t                  s_reverb_current_preset;

static const char *const s_reverb_names[] = {
    "generic",
    "padded_cell",
    "room",
    "bathroom",
    "living_room",
    "stone_room",
    "auditorium",
    "concert_hall",
    "cave",
    "arena",
    "hangar",
    "carpeted_hallway",
    "hallway",
    "stone_corridor",
    "alley",
    "forest",
    "city",
    "mountains",
    "quarry",
    "plain",
    "parking_lot",
    "sewer_pipe",
    "underwater",
    "drugged",
    "dizzy",
    "psychotic"
};

static void AL_LoadEffect(const EFXEAXREVERBPROPERTIES *reverb)
{
    if (!s_reverb_effect || !s_reverb_slot || !qalEffectf)
        return;

    float gain_scale = s_alReverbGain ? Cvar_ClampValue(s_alReverbGain, 0.0f, 2.0f) : 1.0f;
    /* When per-channel EFX wet filters are active, s_env_wet_gain already applies
     * s_azb_eval.reverb_gain; only fold it into the effect gain on the fallback path. */
    float zone_scale = (s_azb_active && !s_has_efx_filters) ? s_azb_eval.reverb_gain : 1.0f;
    float scaled_gain = Q_clipf(reverb->flGain * gain_scale * zone_scale, 0.0f, 1.0f);

    qalEffectf(s_reverb_effect, AL_EAXREVERB_DENSITY, reverb->flDensity);
    qalEffectf(s_reverb_effect, AL_EAXREVERB_DIFFUSION, reverb->flDiffusion);
    qalEffectf(s_reverb_effect, AL_EAXREVERB_GAIN, scaled_gain);
    qalEffectf(s_reverb_effect, AL_EAXREVERB_GAINHF, reverb->flGainHF);
    qalEffectf(s_reverb_effect, AL_EAXREVERB_GAINLF, reverb->flGainLF);
    qalEffectf(s_reverb_effect, AL_EAXREVERB_DECAY_TIME, reverb->flDecayTime);
    qalEffectf(s_reverb_effect, AL_EAXREVERB_DECAY_HFRATIO, reverb->flDecayHFRatio);
    qalEffectf(s_reverb_effect, AL_EAXREVERB_DECAY_LFRATIO, reverb->flDecayLFRatio);
    qalEffectf(s_reverb_effect, AL_EAXREVERB_REFLECTIONS_GAIN, reverb->flReflectionsGain);
    qalEffectf(s_reverb_effect, AL_EAXREVERB_REFLECTIONS_DELAY, reverb->flReflectionsDelay);
    qalEffectfv(s_reverb_effect, AL_EAXREVERB_REFLECTIONS_PAN, reverb->flReflectionsPan);
    qalEffectf(s_reverb_effect, AL_EAXREVERB_LATE_REVERB_GAIN, reverb->flLateReverbGain);
    qalEffectf(s_reverb_effect, AL_EAXREVERB_LATE_REVERB_DELAY, reverb->flLateReverbDelay);
    qalEffectfv(s_reverb_effect, AL_EAXREVERB_LATE_REVERB_PAN, reverb->flLateReverbPan);
    qalEffectf(s_reverb_effect, AL_EAXREVERB_ECHO_TIME, reverb->flEchoTime);
    qalEffectf(s_reverb_effect, AL_EAXREVERB_ECHO_DEPTH, reverb->flEchoDepth);
    qalEffectf(s_reverb_effect, AL_EAXREVERB_MODULATION_TIME, reverb->flModulationTime);
    qalEffectf(s_reverb_effect, AL_EAXREVERB_MODULATION_DEPTH, reverb->flModulationDepth);
    qalEffectf(s_reverb_effect, AL_EAXREVERB_AIR_ABSORPTION_GAINHF, reverb->flAirAbsorptionGainHF);
    qalEffectf(s_reverb_effect, AL_EAXREVERB_HFREFERENCE, reverb->flHFReference);
    qalEffectf(s_reverb_effect, AL_EAXREVERB_LFREFERENCE, reverb->flLFReference);
    qalEffectf(s_reverb_effect, AL_EAXREVERB_ROOM_ROLLOFF_FACTOR, reverb->flRoomRolloffFactor);
    qalEffecti(s_reverb_effect, AL_EAXREVERB_DECAY_HFLIMIT, reverb->iDecayHFLimit);

    qalAuxiliaryEffectSloti(s_reverb_slot, AL_EFFECTSLOT_EFFECT, s_reverb_effect);
}

static uint8_t AL_AzbPresetToEfxIndex(int azb_preset)
{
    switch ((azb_preset_t)azb_preset) {
    case AZB_PRESET_SMALL_ROOM: return 2;  /* room */
    case AZB_PRESET_ROOM:       return 4;  /* living_room */
    case AZB_PRESET_STONE_ROOM: return 5;  /* stone_room */
    case AZB_PRESET_HALLWAY:    return 13; /* stone_corridor */
    case AZB_PRESET_HALL:       return 10; /* hangar */
    case AZB_PRESET_OUTDOORS:   return 19; /* plain */
    case AZB_PRESET_UNDERWATER: return 22; /* underwater */
    default:                    return 0;  /* generic */
    }
}

static void AL_LerpReverbProps(const EFXEAXREVERBPROPERTIES *a,
                               const EFXEAXREVERBPROPERTIES *b,
                               float f,
                               EFXEAXREVERBPROPERTIES *out)
{
#define AL_LERP_P(prop) out->prop = FASTLERP(a->prop, b->prop, f)
    AL_LERP_P(flDensity);
    AL_LERP_P(flDiffusion);
    AL_LERP_P(flGain);
    AL_LERP_P(flGainHF);
    AL_LERP_P(flGainLF);
    AL_LERP_P(flDecayTime);
    AL_LERP_P(flDecayHFRatio);
    AL_LERP_P(flDecayLFRatio);
    AL_LERP_P(flReflectionsGain);
    AL_LERP_P(flReflectionsDelay);
    AL_LERP_P(flReflectionsPan[0]);
    AL_LERP_P(flReflectionsPan[1]);
    AL_LERP_P(flReflectionsPan[2]);
    AL_LERP_P(flLateReverbGain);
    AL_LERP_P(flLateReverbDelay);
    AL_LERP_P(flLateReverbPan[0]);
    AL_LERP_P(flLateReverbPan[1]);
    AL_LERP_P(flLateReverbPan[2]);
    AL_LERP_P(flEchoTime);
    AL_LERP_P(flEchoDepth);
    AL_LERP_P(flModulationTime);
    AL_LERP_P(flModulationDepth);
    AL_LERP_P(flAirAbsorptionGainHF);
    AL_LERP_P(flHFReference);
    AL_LERP_P(flLFReference);
    AL_LERP_P(flRoomRolloffFactor);
    out->iDecayHFLimit = (f >= 0.5f) ? b->iDecayHFLimit : a->iDecayHFLimit;
#undef AL_LERP_P
}

static const vec3_t             s_reverb_probes[] = {
    { 0.00000000f,    0.00000000f,     -1.00000000f },
    { 0.00000000f,    0.00000000f,     1.00000000f },
    { 0.707106769f,   0.00000000f,     0.707106769f },
    { 0.353553385f,   0.612372458f,    0.707106769f },
    { -0.353553444f,  0.612372458f,    0.707106769f },
    { -0.707106769f, -6.18172393e-08f, 0.707106769f },
    { -0.353553325f, -0.612372518f,    0.707106769f },
    { 0.353553355f,  -0.612372458f,    0.707106769f },
    { 1.00000000f,   0.00000000f,      -4.37113883e-08f },
    { 0.499999970f,  0.866025448f,     -4.37113883e-08f },
    { -0.500000060f, 0.866025388f,     -4.37113883e-08f },
    { -1.00000000f,  -8.74227766e-08f, -4.37113883e-08f },
    { -0.499999911f, -0.866025448f,    -4.37113883e-08f },
    { 0.499999911f,  -0.866025448f,    -4.37113883e-08f },
};
static int                      s_reverb_probe_time;
static int                      s_reverb_probe_index;
static vec3_t                   s_reverb_probe_results[q_countof(s_reverb_probes)];
static float                    s_reverb_probe_avg;

static const al_reverb_environment_t  *s_reverb_active_environment;

static bool AL_HasActiveWorld(void)
{
    if (Com_GameUsesQ1Runtime())
        return Q1_CL_IsActive() && q1_cl.worldmodel != NULL;
    return cl.bsp != NULL;
}

static bool AL_WorldLineTrace(const vec3_t start, const vec3_t end,
                              float *out_fraction, vec3_t out_endpos,
                              bool *out_startsolid, bool *out_sky,
                              bool include_liquids, int pass_entnum)
{
    if (Com_GameUsesQ1Runtime()) {
        return Q1_CL_AudioLineTrace(start, end, out_fraction, out_endpos,
                                    out_startsolid, out_sky);
    }
    if (!cl.bsp)
        return false;

    trace_t tr;
    contents_t mask = MASK_SOLID;
    if (include_liquids)
        mask |= (CONTENTS_SLIME | CONTENTS_LAVA);

    if (pass_entnum <= 0) {
        CL_Trace(&tr, start, end, vec3_origin, vec3_origin, NULL, mask);
    } else {
        CM_BoxTrace(&tr, start, end, vec3_origin, vec3_origin, cl.bsp->nodes, mask, cl.csr.extended);
        tr.ent = (struct edict_s *)cl_entities;
        if (tr.fraction > 0.0f && !tr.allsolid) {
            vec3_t boxmins, boxmaxs;
            const vec_t *cur_end = (tr.fraction < 1.0f) ? tr.endpos : end;
            for (int a = 0; a < 3; a++) {
                if (cur_end[a] > start[a]) {
                    boxmins[a] = start[a] - 1.0f;
                    boxmaxs[a] = cur_end[a] + 1.0f;
                } else {
                    boxmins[a] = cur_end[a] - 1.0f;
                    boxmaxs[a] = start[a] + 1.0f;
                }
            }
            for (int i = 0; i < cl.numSolidEntities; i++) {
                const centity_t *ent = cl.solidEntities[i];
                if (ent->current.number == pass_entnum)
                    continue;
                if (cl.csr.extended && ent->current.number <= cl.maxclients && !(mask & CONTENTS_PLAYER))
                    continue;
                const mnode_t *headnode;
                if (ent->current.solid == PACKED_BSP) {
                    const mmodel_t *cmodel = cl.model_clip[ent->current.modelindex];
                    if (!cmodel)
                        continue;
                    if (VectorEmpty(ent->current.angles)) {
                        if (ent->current.origin[0] + cmodel->mins[0] > boxmaxs[0] ||
                            ent->current.origin[1] + cmodel->mins[1] > boxmaxs[1] ||
                            ent->current.origin[2] + cmodel->mins[2] > boxmaxs[2] ||
                            ent->current.origin[0] + cmodel->maxs[0] < boxmins[0] ||
                            ent->current.origin[1] + cmodel->maxs[1] < boxmins[1] ||
                            ent->current.origin[2] + cmodel->maxs[2] < boxmins[2])
                            continue;
                    }
                    headnode = cmodel->headnode;
                } else {
                    if (ent->current.origin[0] + ent->mins[0] > boxmaxs[0] ||
                        ent->current.origin[1] + ent->mins[1] > boxmaxs[1] ||
                        ent->current.origin[2] + ent->mins[2] > boxmaxs[2] ||
                        ent->current.origin[0] + ent->maxs[0] < boxmins[0] ||
                        ent->current.origin[1] + ent->maxs[1] < boxmins[1] ||
                        ent->current.origin[2] + ent->maxs[2] < boxmins[2])
                        continue;
                    headnode = CM_HeadnodeForBox(ent->mins, ent->maxs);
                }
                trace_t trace;
                float prev_frac = tr.fraction;
                CM_TransformedBoxTrace(&trace, start, end, vec3_origin, vec3_origin,
                                       headnode, mask, ent->current.origin, ent->current.angles,
                                       cl.csr.extended);
                CM_ClipEntity(&tr, &trace, (struct edict_s *)ent);
                if (tr.allsolid)
                    break;
                if (tr.fraction < prev_frac) {
                    for (int a = 0; a < 3; a++) {
                        if (tr.endpos[a] > start[a]) {
                            boxmins[a] = start[a] - 1.0f;
                            boxmaxs[a] = tr.endpos[a] + 1.0f;
                        } else {
                            boxmins[a] = tr.endpos[a] - 1.0f;
                            boxmaxs[a] = start[a] + 1.0f;
                        }
                    }
                }
            }
        }
    }

    if (out_fraction) *out_fraction = tr.fraction;
    if (out_endpos) VectorCopy(tr.endpos, out_endpos);
    if (out_startsolid) *out_startsolid = tr.startsolid || tr.allsolid;
    if (out_sky) *out_sky = (tr.surface && (tr.surface->flags & SURF_SKY) != 0);
    return true;
}

static bool AL_WorldPointSolid(const vec3_t pt)
{
    if (Com_GameUsesQ1Runtime()) {
        /* Probe a tiny segment at pt to check startsolid on Q1 BSP */
        bool startsolid = false;
        vec3_t end = { pt[0], pt[1], pt[2] + 0.125f };
        if (Q1_CL_AudioLineTrace(pt, end, NULL, NULL, &startsolid, NULL))
            return startsolid;
        return false;
    }
    if (!cl.bsp)
        return false;
    return (CM_PointContents(pt, cl.bsp->nodes, cl.csr.extended) & CONTENTS_SOLID) != 0;
}

static int AL_WorldPointLiquid(const vec3_t pt)
{
    if (Com_GameUsesQ1Runtime())
        return Q1_CL_AudioPointContents(pt);
    if (!cl.bsp)
        return 0;
    int c = CM_PointContents(pt, cl.bsp->nodes, cl.csr.extended);
    if (c & (CONTENTS_SLIME | CONTENTS_LAVA))
        return 2;
    if (c & CONTENTS_WATER)
        return 1;
    return 0;
}

static bool AL_EstimateDimensions(void)
{
    if (!AL_HasActiveWorld())
        return false;

    unsigned now = cls.realtime;
    if (s_reverb_probe_time > (int)now)
        return false;

    s_reverb_probe_time = (int)now + 13;
    vec3_t end, hit_end;
    VectorMA(listener_origin, 8192.0f, s_reverb_probes[s_reverb_probe_index], end);

    float frac = 1.0f;
    bool hit_sky = false;
    if (!AL_WorldLineTrace(listener_origin, end, &frac, hit_end, NULL, &hit_sky, false, 0))
        return false;

    VectorSubtract(hit_end, listener_origin, s_reverb_probe_results[s_reverb_probe_index]);

    if (s_reverb_probe_index == 1 && hit_sky) {
        s_reverb_probe_results[s_reverb_probe_index][2] += 4096.f;
    }

    vec3_t mins, maxs;
    ClearBounds(mins, maxs);

    for (size_t i = 0; i < q_countof(s_reverb_probes); i++)
        AddPointToBounds(s_reverb_probe_results[i], mins, maxs);

    vec3_t extents;
    VectorSubtract(maxs, mins, extents);

    s_reverb_probe_avg = (extents[0] + extents[1] + extents[2]) / 3.0f;

    s_reverb_probe_index = (s_reverb_probe_index + 1) % q_countof(s_reverb_probes);

    if (!s_reverb_environments || !s_reverb_active_environment)
        return false;

    // check if we expanded or shrank the environment
    bool changed = false;

    while (s_reverb_active_environment != s_reverb_environments + s_num_reverb_environments - 1 &&
        s_reverb_probe_avg > s_reverb_active_environment->dimension) {
        s_reverb_active_environment++;
        changed = true;
    }

    if (!changed) {
        while (s_reverb_active_environment != s_reverb_environments && s_reverb_probe_avg < (s_reverb_active_environment - 1)->dimension) {
            s_reverb_active_environment--;
            changed = true;
        }
    }

    return changed;
}

static inline float AL_CalculateReverbFrac(void)
{
    float denom = (float)(s_reverb_lerp_time - s_reverb_lerp_start);
    if (denom <= 0.0f)
        return 1.0f;
    float frac = ((float)cls.realtime - (float)s_reverb_lerp_start) / denom;
    float bfrac = 1.0f - Q_clipf(frac, 0.0f, 1.0f);
    float f = Q_clipf(1.0f - (bfrac * bfrac * bfrac), 0.0f, 1.0f);
    return f;
}

static vec3_t   s_reverb_last_pos;
static unsigned s_reverb_last_trace_time;
static unsigned s_reverb_last_upload_time;
static bool     s_reverb_pos_valid;

static uint8_t AL_HeuristicPresetFromDimension(float dim)
{
    if (dim < 220.0f)
        return 2;  /* room */
    if (dim < 420.0f)
        return 13; /* stone_corridor */
    if (dim < 850.0f)
        return 5;  /* stone_room */
    if (dim < 1800.0f)
        return 10; /* hangar */
    return 19;     /* plain / outdoor */
}

static void AL_UpdateReverb(void)
{
    if (!AL_HasActiveWorld() || !s_reverb_effect || !s_reverb_slot)
        return;

    /* Priority 1: Precompiled BSP Acoustic Zones (.azb) when s_alAudioZones == 1 */
    if (s_alAudioZones && s_alAudioZones->integer && s_azb_loaded) {
        if (!s_azb_pos_valid || DistanceSquared(listener_origin, s_azb_last_eval_pos) >= 1.0f) {
            azb_eval_result_t ev;
            s_azb_active = AZB_Evaluate(&s_azb_set, listener_origin, &ev);
            if (s_azb_active)
                s_azb_eval = ev;
            VectorCopy(listener_origin, s_azb_last_eval_pos);
            s_azb_pos_valid = true;
        }
        if (s_azb_active) {
            const azb_eval_result_t *ev = &s_azb_eval;
            s_env_direct_lf = ev->direct_lf;
            s_env_direct_hf = ev->direct_hf;
            s_env_wet_gain = Q_clipf(ev->reverb_gain * 0.85f, 0.0f, 1.0f);
            s_env_wet_hf = ev->wet_hf;
            s_env_occlusion_mult = ev->occlusion_multiplier;

            uint8_t p0 = AL_AzbPresetToEfxIndex(ev->primary_preset);
            uint8_t p1 = AL_AzbPresetToEfxIndex(ev->secondary_preset);
            EFXEAXREVERBPROPERTIES target_props = s_reverb_parameters[p0];
            if (ev->portal_target && ev->portal_blend > 0.0f) {
                AL_LerpReverbProps(&s_reverb_parameters[p0], &s_reverb_parameters[p1],
                                   ev->portal_blend, &target_props);
            }

            bool portal_changed = (ev->portal_target != s_azb_last_portal_target) ||
                                  (fabsf(ev->portal_blend - s_azb_last_portal_blend) > 0.005f);

            if (ev->primary != s_azb_last_zone || p0 != s_reverb_current_preset) {
                s_azb_last_zone = ev->primary;
                s_azb_last_portal_target = ev->portal_target;
                s_azb_last_portal_blend = ev->portal_blend;
                s_reverb_current_preset = p0;
                if (s_reverb_lerp_time) {
                    memcpy(&s_active_reverb, &s_reverb_lerp_result, sizeof(s_reverb_lerp_result));
                }
                int trans_ms = ev->transition_ms > 0
                    ? ev->transition_ms
                    : (int)(al_reverb_lerp_time->value * 1000.0f);
                if (trans_ms < 50) trans_ms = 50;
                s_reverb_lerp_start = (int)cls.realtime;
                s_reverb_lerp_time = (int)cls.realtime + trans_ms;
                s_reverb_last_upload_time = 0;
                s_reverb_lerp_to = target_props;
            } else if (portal_changed &&
                       (ev->portal_target == NULL || cls.realtime - s_reverb_last_upload_time >= 33u)) {
                s_azb_last_portal_target = ev->portal_target;
                s_azb_last_portal_blend = ev->portal_blend;
                s_reverb_lerp_to = target_props;
                if (!s_reverb_lerp_time) {
                    s_active_reverb = target_props;
                    s_reverb_lerp_result = target_props;
                    s_reverb_last_upload_time = cls.realtime;
                    AL_LoadEffect(&s_active_reverb);
                }
            }
            goto apply_lerp;
        }
    } else {
        s_azb_pos_valid = false;
    }

    s_azb_active = false;
    s_azb_last_zone = NULL;
    s_azb_last_portal_target = NULL;
    s_azb_last_portal_blend = 0.0f;
    s_env_direct_lf = 1.0f;
    s_env_direct_hf = 1.0f;
    s_env_wet_gain = 0.85f;
    s_env_wet_hf = 1.0f;
    s_env_occlusion_mult = 1.0f;

    AL_EstimateDimensions();

    // Throttle world-only floor material probe to ~15Hz or >4 units movement.
    if (!s_reverb_pos_valid ||
        cls.realtime - s_reverb_last_trace_time >= 66u ||
        DistanceSquared(listener_origin, s_reverb_last_pos) > 16.0f) {
        VectorCopy(listener_origin, s_reverb_last_pos);
        s_reverb_last_trace_time = cls.realtime;
        s_reverb_pos_valid = true;

        uint8_t new_preset = s_reverb_current_preset;

        if (S_IsUnderWater()) {
            new_preset = 22; /* underwater */
        } else if (s_reverb_environments && s_reverb_active_environment && cl.bsp) {
            trace_t tr;
            const vec3_t mins = { -16, -16, 0 };
            const vec3_t maxs = { 16, 16, 0 };
            const vec3_t listener_start = { listener_origin[0], listener_origin[1], listener_origin[2] + 1.0f };
            const vec3_t listener_down = { listener_start[0], listener_start[1], listener_start[2] - 256.0f };
            CM_BoxTrace(&tr, listener_start, listener_down, mins, maxs, cl.bsp->nodes, MASK_SOLID, cl.csr.extended);

            if (tr.fraction < 1.0f && tr.surface->id) {
                const mtexinfo_t *surf_info = cl.bsp->texinfo + (tr.surface->id - 1);
                int16_t id = surf_info->step_id;

                for (size_t i = 0; i < s_reverb_active_environment->num_reverbs; i++) {
                    const al_reverb_entry_t *entry = &s_reverb_active_environment->reverbs[i];

                    if (!entry->num_materials) {
                        new_preset = entry->preset;
                        break;
                    }

                    size_t m = 0;

                    for (; m < entry->num_materials; m++)
                        if (entry->materials[m].step_id == id) {
                            new_preset = entry->preset;
                            break;
                        }

                    if (m != entry->num_materials)
                        break;
                }
            } else {
                new_preset = 19;
            }
        } else {
            /* Built-in runtime ray-probe room heuristic for profiles/custom maps
             * without sound/default.environments or .azb sidecars (q2, q1, mods). */
            new_preset = S_IsUnderWater() ? 22 : AL_HeuristicPresetFromDimension(s_reverb_probe_avg);
        }

        if (new_preset != s_reverb_current_preset) {
            s_reverb_current_preset = new_preset;

            if (s_reverb_lerp_time) {
                memcpy(&s_active_reverb, &s_reverb_lerp_result, sizeof(s_reverb_lerp_result));
            }

            s_reverb_lerp_start = (int)cls.realtime;
            s_reverb_lerp_time = (int)cls.realtime + (int)(al_reverb_lerp_time->value * 1000.0f);
            s_reverb_last_upload_time = 0;
            memcpy(&s_reverb_lerp_to, &s_reverb_parameters[s_reverb_current_preset], sizeof(s_active_reverb));
        }
    }

apply_lerp:
    if (s_reverb_lerp_time) {
        if ((int)cls.realtime >= s_reverb_lerp_time) {
            s_reverb_lerp_time = 0;
            memcpy(&s_active_reverb, &s_reverb_lerp_to, sizeof(s_active_reverb));
            memcpy(&s_reverb_lerp_result, &s_active_reverb, sizeof(s_active_reverb));
            AL_LoadEffect(&s_active_reverb);
        } else if (cls.realtime - s_reverb_last_upload_time >= 33u) {
            s_reverb_last_upload_time = cls.realtime;
            float f = AL_CalculateReverbFrac();
            AL_LerpReverbProps(&s_active_reverb, &s_reverb_lerp_to, f, &s_reverb_lerp_result);
            AL_LoadEffect(&s_reverb_lerp_result);
        }
    }
}

static void AL_LoadReverbEntry(json_parse_t *parser, al_reverb_entry_t *out_entry)
{
    size_t fields = parser->pos->size;
    Json_EnsureNext(parser, JSMN_OBJECT);

    for (size_t i = 0; i < fields; i++) {
        if (!Json_Strcmp(parser, "materials")) {
            parser->pos++;

            Z_Freep(&out_entry->materials);
            out_entry->num_materials = 0;

            if (parser->pos->type == JSMN_STRING) {
                if (parser->buffer[parser->pos->start] != '*')
                    Json_Error(parser, parser->pos, "expected string to start with *\n");

                parser->pos++;
            } else {
                size_t n = parser->pos->size;
                Json_EnsureNext(parser, JSMN_ARRAY);
                out_entry->num_materials = n;
                out_entry->materials = n ? Z_TagMalloc(sizeof(*out_entry->materials) * n, TAG_SOUND) : NULL;

                for (size_t m = 0; m < n; m++, parser->pos++) {
                    Json_Ensure(parser, JSMN_STRING);
                    Q_strnlcpy(out_entry->materials[m].material,
                        parser->buffer + parser->pos->start,
                        parser->pos->end - parser->pos->start,
                        sizeof(out_entry->materials[m].material));
                }
            }

        } else if (!Json_Strcmp(parser, "preset")) {
            parser->pos++;

            Json_Ensure(parser, JSMN_STRING);
            size_t p = 0;

            for (; p < q_countof(s_reverb_names); p++)
                if (!Json_Strcmp(parser, s_reverb_names[p]))
                    break;

            if (p == q_countof(s_reverb_names)) {
                Com_WPrintf("missing sound environment preset\n");
                out_entry->preset = 19; // plain
            } else {
                out_entry->preset = p;
            }

            parser->pos++;
        } else {
            parser->pos++;
            Json_SkipToken(parser);
        }
    }
}

static void AL_LoadReverbEnvironment(json_parse_t *parser, al_reverb_environment_t *out_environment)
{
    size_t fields = parser->pos->size;
    Json_EnsureNext(parser, JSMN_OBJECT);

    for (size_t i = 0; i < fields; i++) {
        if (!Json_Strcmp(parser, "dimension")) {
            Json_Next(parser);
            Json_Ensure(parser, JSMN_PRIMITIVE);
            out_environment->dimension = atof(parser->buffer + parser->pos->start);
            parser->pos++;
        } else if (!Json_Strcmp(parser, "reverbs")) {
            Json_Next(parser);

            if (out_environment->reverbs) {
                for (size_t r = 0; r < out_environment->num_reverbs; r++)
                    Z_Freep(&out_environment->reverbs[r].materials);
                Z_Freep(&out_environment->reverbs);
                out_environment->num_reverbs = 0;
            }

            out_environment->num_reverbs = parser->pos->size;
            Json_EnsureNext(parser, JSMN_ARRAY);
            out_environment->reverbs = out_environment->num_reverbs
                ? Z_TagMallocz(sizeof(al_reverb_entry_t) * out_environment->num_reverbs, TAG_SOUND)
                : NULL;

            for (size_t r = 0; r < out_environment->num_reverbs; r++)
                AL_LoadReverbEntry(parser, &out_environment->reverbs[r]);
        } else {
            parser->pos++;
            Json_SkipToken(parser);
        }
    }
}

static void AL_FreeReverbEnvironments(al_reverb_environment_t *environments, size_t num_environments)
{
    for (size_t i = 0; i < num_environments; i++) {
        for (size_t n = 0; n < environments[i].num_reverbs; n++) {
            Z_Free(environments[i].reverbs[n].materials);
        }

        Z_Free(environments[i].reverbs);
    }

    Z_Free(environments);
}

typedef struct {
    const char  *material;
    int16_t     step_id;
} al_step_map_slot_t;

static uint32_t AL_HashMaterialName(const char *s)
{
    uint32_t h = 2166136261u;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        h ^= (uint32_t)*p;
        h *= 16777619u;
    }
    return h;
}

static int16_t AL_LookupStepID(const char *material,
                               const al_step_map_slot_t *slots,
                               size_t mask)
{
    if (!strcmp(material, "") || !strcmp(material, "default"))
        return FOOTSTEP_ID_DEFAULT;
    if (!strcmp(material, "ladder"))
        return FOOTSTEP_ID_LADDER;

    if (slots && mask) {
        size_t pos = (size_t)AL_HashMaterialName(material) & mask;
        for (;;) {
            if (!slots[pos].material)
                return FOOTSTEP_ID_DEFAULT;
            if (!strcmp(slots[pos].material, material))
                return slots[pos].step_id;
            pos = (pos + 1u) & mask;
        }
    }

    if (cl.bsp) {
        for (int i = 0; i < cl.bsp->numtexinfo; i++) {
            if (!strcmp(cl.bsp->texinfo[i].c.material, material))
                return cl.bsp->texinfo[i].step_id;
        }
    }
    return FOOTSTEP_ID_DEFAULT;
}

static void AL_SetReverbStepIDs(void)
{
    al_step_map_slot_t *slots = NULL;
    size_t mask = 0;

    if (cl.bsp && cl.bsp->numtexinfo > 0) {
        size_t cap = 64u;
        size_t need = (size_t)cl.bsp->numtexinfo * 2u;
        while (cap < need)
            cap <<= 1;
        slots = Z_TagMallocz(cap * sizeof(*slots), TAG_SOUND);
        mask = cap - 1u;
        for (int i = 0; i < cl.bsp->numtexinfo; i++) {
            const char *mat = cl.bsp->texinfo[i].c.material;
            if (!mat[0])
                continue;
            size_t pos = (size_t)AL_HashMaterialName(mat) & mask;
            for (;;) {
                if (!slots[pos].material) {
                    slots[pos].material = mat;
                    slots[pos].step_id = cl.bsp->texinfo[i].step_id;
                    break;
                }
                if (!strcmp(slots[pos].material, mat))
                    break; /* preserve first match */
                pos = (pos + 1u) & mask;
            }
        }
    }

    for (size_t i = 0; i < s_num_reverb_environments; i++) {
        for (size_t n = 0; n < s_reverb_environments[i].num_reverbs; n++) {
            al_reverb_entry_t *entry = &s_reverb_environments[i].reverbs[n];

            for (size_t e = 0; e < entry->num_materials; e++) {
                entry->materials[e].step_id = AL_LookupStepID(entry->materials[e].material, slots, mask);
            }
        }
    }

    Z_Free(slots);
}

static bool AL_LoadReverbEnvironmentsFile(const char *path,
                                          al_reverb_environment_t **out_environments,
                                          size_t *out_num_environments)
{
    json_parse_t parser = {0};
    al_reverb_environment_t *volatile environments = NULL;
    volatile size_t n = 0;

    *out_environments = NULL;
    *out_num_environments = 0;

    if (Json_ErrorHandler(parser)) {
        Com_WPrintf("Couldn't load %s[%s]; %s\n", path, parser.error_loc, parser.error);
        AL_FreeReverbEnvironments(environments, n);
        Json_Free(&parser);
        return false;
    }

    Json_Load(path, &parser);

    Json_EnsureNext(&parser, JSMN_OBJECT);

    if (Json_Strcmp(&parser, "environments"))
        Json_Error(&parser, parser.pos, "expected \"environments\" key\n");

    Json_Next(&parser);

    n = parser.pos->size;
    if (n == 0) {
        Json_Free(&parser);
        return true;
    }
    Json_EnsureNext(&parser, JSMN_ARRAY);

    environments = Z_TagMallocz(sizeof(al_reverb_environment_t) * n, TAG_SOUND);

    for (size_t i = 0; i < n; i++)
        AL_LoadReverbEnvironment(&parser, &environments[i]);

    *out_environments = environments;
    *out_num_environments = n;

    Json_Free(&parser);
    return true;
}

static void AL_EnsureDefaultReverbEnvironments(void)
{
    if (s_default_reverb_loaded && !strcmp(s_default_reverb_gamedir, fs_gamedir))
        return;

    AL_FreeReverbEnvironments(s_default_reverb_environments, s_num_default_reverb_environments);
    s_default_reverb_environments = NULL;
    s_num_default_reverb_environments = 0;
    Q_strlcpy(s_default_reverb_gamedir, fs_gamedir, sizeof(s_default_reverb_gamedir));
    s_default_reverb_loaded = true;

    if (!FS_FileExists("sound/default.environments"))
        return;

    AL_LoadReverbEnvironmentsFile("sound/default.environments",
                                  &s_default_reverb_environments,
                                  &s_num_default_reverb_environments);
}

static void AL_LoadReverbEnvironments(void)
{
    AL_FreeReverbEnvironments(s_map_reverb_environments, s_num_map_reverb_environments);
    s_map_reverb_environments = NULL;
    s_num_map_reverb_environments = 0;

    AL_EnsureDefaultReverbEnvironments();

    s_reverb_environments = s_default_reverb_environments;
    s_num_reverb_environments = s_num_default_reverb_environments;

    if (cl.mapname[0]) {
        static const char *const prefixes[] = { "sound", "maps" };
        for (size_t i = 0; i < q_countof(prefixes); i++) {
            char map_env_path[MAX_QPATH];
            if (Q_snprintf(map_env_path, sizeof(map_env_path), "%s/%s.environments", prefixes[i], cl.mapname) >= sizeof(map_env_path))
                continue;
            if (!FS_FileExists(map_env_path))
                continue;
            if (AL_LoadReverbEnvironmentsFile(map_env_path,
                                              &s_map_reverb_environments,
                                              &s_num_map_reverb_environments) &&
                s_map_reverb_environments) {
                s_reverb_environments = s_map_reverb_environments;
                s_num_reverb_environments = s_num_map_reverb_environments;
                Com_DPrintf("Loaded map reverb environments from %s\n", map_env_path);
                break;
            }
        }
    }
}

static void AL_LoadAudioZones(void)
{
    AZB_FreeSet(&s_azb_set);
    s_azb_loaded = false;
    s_azb_active = false;
    s_azb_last_zone = NULL;
    s_azb_last_portal_target = NULL;
    s_azb_last_portal_blend = 0.0f;
    s_azb_pos_valid = false;
    s_azb_path[0] = '\0';

    char mapname[MAX_QPATH];
    mapname[0] = '\0';
    if (Com_GameUsesQ1Runtime()) {
        Q1_CL_GetAudioMapName(mapname, sizeof(mapname));
    } else if (cl.mapname[0]) {
        Q_strlcpy(mapname, cl.mapname, sizeof(mapname));
    }
    if (!mapname[0])
        return;

    const fntech2_game_profile_t *prof = Com_ActiveGameProfile();
    const char *prof_key = (prof && prof->key) ? prof->key : "q2";
    const char *gamedir = fs_gamedir[0] ? fs_gamedir : (prof && prof->base_game ? prof->base_game : "baseq2");

    char candidates[3][MAX_QPATH];
    Q_snprintf(candidates[0], sizeof(candidates[0]), "maps/%s.azb", mapname);
    Q_snprintf(candidates[1], sizeof(candidates[1]), "games/%s/%s/maps/%s.azb", prof_key, gamedir, mapname);
    Q_snprintf(candidates[2], sizeof(candidates[2]), "sound/zones/%s.azb", mapname);

    for (size_t i = 0; i < q_countof(candidates); i++) {
        if (!FS_FileExists(candidates[i]))
            continue;
        void *buf = NULL;
        int len = FS_LoadFile(candidates[i], &buf);
        if (len <= 0 || !buf) {
            if (buf) FS_FreeFile(buf);
            continue;
        }
        char err[128] = { 0 };
        bool ok = AZB_ParseBinary((const uint8_t *)buf, (size_t)len, &s_azb_set, err, sizeof(err));
        FS_FreeFile(buf);
        if (ok) {
            s_azb_loaded = true;
            Q_strlcpy(s_azb_path, candidates[i], sizeof(s_azb_path));
            Com_DPrintf("OpenAL: loaded %u BSP audio zones from %s (v%u)\n",
                        s_azb_set.num_zones, s_azb_path, s_azb_set.version);
            return;
        }
        Com_WPrintf("OpenAL: rejected invalid audio zone sidecar %s (%s); falling back to ray probes.\n",
                    candidates[i], err);
    }

    /* Fallback to strictly profile-scoped engine sidecar package (fntech2-pkg.fnz). */
    {
        void *sc_buf = NULL;
        size_t sc_len = 0;
        if (FS_SidecarPkg_LoadFile(candidates[0], &sc_buf, &sc_len) && sc_buf && sc_len > 0) {
            char err[128] = { 0 };
            bool ok = AZB_ParseBinary((const uint8_t *)sc_buf, sc_len, &s_azb_set, err, sizeof(err));
            FS_SidecarPkg_Free(sc_buf);
            if (ok) {
                s_azb_loaded = true;
                Q_snprintf(s_azb_path, sizeof(s_azb_path), "%s:%s", FNTECH2_SIDECAR_PKG_NAME, candidates[0]);
                Com_DPrintf("OpenAL: loaded %u BSP audio zones from %s (v%u)\n",
                            s_azb_set.num_zones, s_azb_path, s_azb_set.version);
                return;
            }
            Com_WPrintf("OpenAL: rejected invalid sidecar package audio zones %s (%s); falling back to ray probes.\n",
                        candidates[0], err);
        } else if (sc_buf) {
            FS_SidecarPkg_Free(sc_buf);
        }
    }
}

static void AL_Reverb_stat(void)
{
    if (s_azb_active && s_azb_eval.primary) {
        SCR_StatKeyValue("zone", s_azb_eval.primary->name);
        SCR_StatKeyValue("zone preset", AZB_PresetName(s_azb_eval.primary_preset));
        if (s_azb_eval.portal_target) {
            SCR_StatKeyValue("portal target", va("%s (%.0f%%)", s_azb_eval.portal_target->name, s_azb_eval.portal_blend * 100.0f));
        }
    }
    SCR_StatKeyValue("dimensions", va("%g", s_reverb_probe_avg));
    if (s_reverb_active_environment)
        SCR_StatKeyValue("env dim", va("%g", s_reverb_active_environment->dimension));
    SCR_StatKeyValue("preset", s_reverb_names[s_reverb_current_preset]);

#define AL_STATF(e) SCR_StatKeyValue(#e, va("%g", s_reverb_lerp_result.e))
#define AL_STATI(e) SCR_StatKeyValue(#e, va("%d", s_reverb_lerp_result.e))
    
    AL_STATF(flDensity);
    AL_STATF(flDiffusion);
    AL_STATF(flGain);
    AL_STATF(flGainHF);
    AL_STATF(flGainLF);
    AL_STATF(flDecayTime);
    AL_STATF(flDecayHFRatio);
    AL_STATF(flDecayLFRatio);
    AL_STATF(flReflectionsGain);
    AL_STATF(flReflectionsDelay);
    AL_STATF(flLateReverbGain);
    AL_STATF(flLateReverbDelay);
    AL_STATF(flEchoTime);
    AL_STATF(flEchoDepth);
    AL_STATF(flModulationTime);
    AL_STATF(flModulationDepth);
    AL_STATF(flAirAbsorptionGainHF);
    AL_STATF(flHFReference);
    AL_STATF(flLFReference);
    AL_STATF(flRoomRolloffFactor);
    AL_STATI(iDecayHFLimit);

    SCR_StatKeyValue("lerp", !s_reverb_lerp_time ? "none" : va("%g", AL_CalculateReverbFrac()));
}

static void AL_StreamStop(void);
static void AL_StopChannel(channel_t *ch);

static const char *AL_ActiveResamplerName(void)
{
    if (!s_source_resampler || !qalGetStringiSOFT || s_num_resamplers <= 0)
        return "unsupported";
    const char *name = qalGetStringiSOFT(AL_RESAMPLER_NAME_SOFT, s_active_resampler);
    return (name && name[0]) ? name : "default";
}

static void AL_ApplyResampler(void)
{
    if (!s_source_resampler || !qalGetIntegerv || !qalGetStringiSOFT || s_num_resamplers <= 0)
        return;

    const char *names[32];
    int n = min(s_num_resamplers, (int)q_countof(names));
    for (int i = 0; i < n; i++) {
        names[i] = qalGetStringiSOFT(AL_RESAMPLER_NAME_SOFT, i);
    }

    const char *mode = (al_resampler && al_resampler->string) ? al_resampler->string : "default";
    int idx = QAL_ResolveResamplerIndex(mode, names, n, s_default_resampler);
    s_active_resampler = idx;

    if (s_srcnums) {
        for (int i = 0; i < s_numchannels; i++) {
            qalSourcei(s_srcnums[i], AL_SOURCE_RESAMPLER_SOFT, idx);
        }
    }
    if (s_stream) {
        qalSourcei(s_stream, AL_SOURCE_RESAMPLER_SOFT, idx);
    }
    Com_DPrintf("OpenAL: source resampler set to [%d] %s\n", idx, AL_ActiveResamplerName());
}

static void al_resampler_changed(cvar_t *self)
{
    (void)self;
    AL_ApplyResampler();
}

static void AL_SoundInfo(void)
{
    const char *device_name = QAL_GetDeviceName();
    int sample_rate = QAL_GetSampleRate();

    if (device_name && *device_name)
        Com_Printf("AL_DEVICE: %s\n", device_name);
    if (sample_rate > 0)
        Com_Printf("AL_SAMPLE_RATE: %d\n", sample_rate);
    Com_Printf("AL_OUTPUT_MODE: %s (requested: %s)\n",
               QAL_GetOutputModeString(), QAL_GetRequestedOutputModeString());
    Com_Printf("AL_HRTF_STATUS: %s (profile: %s)\n",
               QAL_GetHrtfStatus(), QAL_GetActiveHrtfName());
    Com_Printf("AL_RESAMPLER: %s\n", AL_ActiveResamplerName());
    Com_Printf("AL_HOTPLUG: %s\n",
               QAL_HasHotplugSupport() ? "enabled (seamless reopen)" :
               (QAL_HasDisconnectSupport() ? "disconnect-poll" : "unavailable"));
    Com_Printf("AL_EFX_FILTERS: %s\n", s_has_efx_filters ? "enabled" : "unavailable");
    Com_Printf("AL_OCCLUSION: %s (strength=%.2f)\n",
               (s_alOcclusion && s_alOcclusion->integer) ? "enabled" : "disabled",
               s_alOcclusionStrength ? s_alOcclusionStrength->value : 1.0f);
    Com_Printf("AL_AIR_ABSORPTION: %.2f\n",
               s_alAirAbsorption ? s_alAirAbsorption->value : 0.0f);
    Com_Printf("AL_DOPPLER: %s (factor=%.2f, speed=%.0f)\n",
               (s_doppler && s_doppler->integer) ? "enabled" : "disabled",
               s_alDopplerFactor ? s_alDopplerFactor->value : 1.0f,
               s_alDopplerSpeed ? s_alDopplerSpeed->value : 13500.0f);
    if (s_azb_loaded) {
        Com_Printf("AL_AUDIO_ZONES: %u zones from %s (active=%s, zone=%s)\n",
                   s_azb_set.num_zones, s_azb_path,
                   (s_alAudioZones && s_alAudioZones->integer) ? "on" : "off",
                   (s_azb_active && s_azb_eval.primary) ? s_azb_eval.primary->name : "fallback");
    } else {
        Com_Printf("AL_AUDIO_ZONES: none (runtime ray-probe fallback)\n");
    }
    Com_Printf("AL_VENDOR: %s\n", qalGetString(AL_VENDOR));
    Com_Printf("AL_RENDERER: %s\n", qalGetString(AL_RENDERER));
    Com_Printf("AL_VERSION: %s\n", qalGetString(AL_VERSION));
    Com_Printf("AL_EXTENSIONS: %s\n", qalGetString(AL_EXTENSIONS));
    Com_Printf("Number of sources: %d\n", s_numchannels);
}

static void AL_Devices_f(void)
{
    QAL_PrintDeviceList();
}

static void AL_ListHrtfs_f(void)
{
    QAL_PrintHrtfList();
}

static void AL_ZoneInfo_f(void)
{
    if (!s_azb_loaded) {
        Com_Printf("Audio zones: no .azb sidecar loaded (using runtime ray-probe preset: %s, avg_dim=%.1f)\n",
                   s_reverb_names[s_reverb_current_preset], s_reverb_probe_avg);
        return;
    }

    Com_Printf("Audio zones: %u zones from %s (v%u, s_alAudioZones=%d)\n",
               s_azb_set.num_zones, s_azb_path, s_azb_set.version,
               s_alAudioZones ? s_alAudioZones->integer : 1);
    if (s_azb_active && s_azb_eval.primary) {
        Com_Printf("  Active zone : %s (preset=%s, material=%s, reverbGain=%.2f, occMult=%.2f)\n",
                   s_azb_eval.primary->name,
                   AZB_PresetName(s_azb_eval.primary_preset),
                   AZB_MaterialName(s_azb_eval.primary->material_class),
                   s_azb_eval.reverb_gain,
                   s_azb_eval.occlusion_multiplier);
        if (s_azb_eval.portal_target) {
            Com_Printf("  Portal blend: -> %s (%.1f%%)\n",
                       s_azb_eval.portal_target->name, s_azb_eval.portal_blend * 100.0f);
        }
    } else {
        Com_Printf("  Active zone : none at listener (fallback preset: %s)\n",
                   s_reverb_names[s_reverb_current_preset]);
    }
}

static const cmdreg_t c_openal[] = {
    { "al_devices", AL_Devices_f },
    { "s_alListHrtfs", AL_ListHrtfs_f },
    { "s_alZoneInfo", AL_ZoneInfo_f },
    { NULL }
};

static void AL_ComputeClampedVelocity(const vec3_t cur, const vec3_t prev,
                                      unsigned dt_ms, vec3_t out_vel)
{
    VectorClear(out_vel);
    if (dt_ms == 0 || dt_ms > 250)
        return;

    vec3_t delta;
    VectorSubtract(cur, prev, delta);
    float dist = VectorLength(delta);
    if (dist > 256.0f)
        return;

    float inv_dt = 1000.0f / (float)dt_ms;
    VectorScale(delta, inv_dt, out_vel);
    float speed = VectorLength(out_vel);
    if (speed > 4000.0f)
        VectorScale(out_vel, 4000.0f / speed, out_vel);
}

static void AL_ApplyDopplerParams(void)
{
    if (!qalDopplerFactor || !qalSpeedOfSound)
        return;

    if (s_doppler && s_doppler->integer) {
        float factor = s_alDopplerFactor ? Cvar_ClampValue(s_alDopplerFactor, 0.0f, 10.0f) : 1.0f;
        float speed = s_alDopplerSpeed ? Cvar_ClampValue(s_alDopplerSpeed, 1000.0f, 100000.0f) : 13500.0f;
        qalDopplerFactor(factor);
        qalSpeedOfSound(speed);
    } else {
        qalDopplerFactor(0.0f);
        qalListener3f(AL_VELOCITY, 0.0f, 0.0f, 0.0f);
        if (s_srcnums) {
            for (int i = 0; i < s_numchannels; i++)
                qalSource3f(s_srcnums[i], AL_VELOCITY, 0.0f, 0.0f, 0.0f);
        }
        s_listener_has_last_origin = false;
    }
}

static void s_doppler_changed(cvar_t *self)
{
    if (s_syncing_doppler_cvars)
        return;
    s_syncing_doppler_cvars = true;
    if (self == s_doppler_factor && s_alDopplerFactor) {
        Cvar_SetByVar(s_alDopplerFactor, self->string, FROM_CODE);
    } else if (self == s_alDopplerFactor && s_doppler_factor) {
        Cvar_SetByVar(s_doppler_factor, self->string, FROM_CODE);
    } else if (self == s_doppler_speed && s_alDopplerSpeed) {
        Cvar_SetByVar(s_alDopplerSpeed, self->string, FROM_CODE);
    } else if (self == s_alDopplerSpeed && s_doppler_speed) {
        Cvar_SetByVar(s_doppler_speed, self->string, FROM_CODE);
    }
    s_syncing_doppler_cvars = false;
    AL_ApplyDopplerParams();
}

static void s_al_reverb_gain_changed(cvar_t *self)
{
    (void)self;
    if (s_reverb_effect && s_reverb_slot) {
        AL_LoadEffect(s_reverb_lerp_time ? &s_reverb_lerp_result : &s_active_reverb);
    }
}

static void s_underwater_gain_hf_changed(cvar_t *self)
{
    if (s_underwater_flag) {
        for (int i = 0; i < s_numchannels; i++)
            qalSourcei(s_srcnums[i], AL_DIRECT_FILTER, 0);
        s_underwater_flag = false;
    }

    qalFilterf(s_underwater_filter, AL_LOWPASS_GAINHF, Cvar_ClampValue(self, 0.001f, 1));
}

static void al_reverb_changed(cvar_t *self)
{
    S_StopAllSounds();
}

static void al_merge_looping_changed(cvar_t *self)
{
    int         i;
    channel_t   *ch;

    for (i = 0, ch = s_channels; i < s_numchannels; i++, ch++) {
        if (ch->autosound)
            AL_StopChannel(ch);
    }
}

static void s_volume_changed(cvar_t *self)
{
    qalListenerf(AL_GAIN, self->value);
}

static bool AL_Init(void)
{
    int i;

    i = QAL_Init();
    if (i < 0)
        goto fail0;
    s_merge_looping_minval = i + 1;

    Com_DPrintf("AL_DEVICE: %s\n", QAL_GetDeviceName() ? QAL_GetDeviceName() : "(unknown)");
    Com_DPrintf("AL_VENDOR: %s\n", qalGetString(AL_VENDOR));
    Com_DPrintf("AL_RENDERER: %s\n", qalGetString(AL_RENDERER));
    Com_DPrintf("AL_VERSION: %s\n", qalGetString(AL_VERSION));
    Com_DDPrintf("AL_EXTENSIONS: %s\n", qalGetString(AL_EXTENSIONS));

    // generate source names
    qalGetError();
    s_stream = 0;
    s_numalsources = 0;
    qalGenSources(1, &s_stream);
    if (qalGetError() != AL_NO_ERROR || !s_stream) {
        s_stream = 0;
        Com_SetLastError("Failed to generate AL stream source");
        goto fail1;
    }

    s_srcnums = Z_TagMalloc(sizeof(*s_srcnums) * s_maxchannels, TAG_SOUND);

    for (i = 0; i < s_maxchannels; i++) {
        qalGenSources(1, &s_srcnums[i]);
        if (qalGetError() != AL_NO_ERROR) {
            break;
        }
        s_numalsources++;
    }

    if (s_numalsources != s_maxchannels)
        s_srcnums = Z_Realloc(s_srcnums, sizeof(*s_srcnums) * s_numalsources);

    Com_DPrintf("Got %d AL sources\n", i);

    if (i < MIN_CHANNELS) {
        Com_SetLastError("Insufficient number of AL sources");
        goto fail1;
    }

    s_numchannels = i;

    s_volume->changed = s_volume_changed;
    s_volume_changed(s_volume);

    al_merge_looping = Cvar_Get("al_merge_looping", "1", 0);
    al_merge_looping->changed = al_merge_looping_changed;

    s_loop_points = qalIsExtensionPresent("AL_SOFT_loop_points");
    s_source_spatialize = qalIsExtensionPresent("AL_SOFT_source_spatialize");
    s_source_resampler = qalIsExtensionPresent("AL_SOFT_source_resampler") &&
                         qalGetIntegerv && qalGetStringiSOFT;
    s_supports_float = qalIsExtensionPresent("AL_EXT_float32");

    s_num_resamplers = 0;
    s_default_resampler = 0;
    s_active_resampler = 0;
    if (s_source_resampler) {
        ALint num_r = 0, def_r = 0;
        qalGetIntegerv(AL_NUM_RESAMPLERS_SOFT, &num_r);
        qalGetIntegerv(AL_DEFAULT_RESAMPLER_SOFT, &def_r);
        if (num_r > 0) {
            s_num_resamplers = (int)num_r;
            s_default_resampler = (def_r >= 0 && def_r < num_r) ? (int)def_r : 0;
            s_active_resampler = s_default_resampler;
        } else {
            s_source_resampler = false;
        }
    }
    al_resampler = Cvar_Get("al_resampler", "default", CVAR_ARCHIVE);
    al_resampler->changed = al_resampler_changed;
    AL_ApplyResampler();

    // init distance model
    qalDistanceModel(AL_LINEAR_DISTANCE_CLAMPED);

    // init stream source
    qalSourcef(s_stream, AL_ROLLOFF_FACTOR, 0.0f);
    qalSourcei(s_stream, AL_SOURCE_RELATIVE, AL_TRUE);
    if (s_source_spatialize)
        qalSourcei(s_stream, AL_SOURCE_SPATIALIZE_SOFT, AL_FALSE);

    if (qalIsExtensionPresent("AL_SOFT_direct_channels_remix"))
        qalSourcei(s_stream, AL_DIRECT_CHANNELS_SOFT, AL_REMIX_UNMATCHED_SOFT);
    else if (qalIsExtensionPresent("AL_SOFT_direct_channels"))
        qalSourcei(s_stream, AL_DIRECT_CHANNELS_SOFT, AL_TRUE);

    // init underwater & per-channel occlusion/wet low-pass EFX filters
    s_has_efx_filters = false;
    if (qalGenFilters && qalFilteri && qalFilterf && qalGetEnumValue("AL_FILTER_LOWPASS")) {
        qalGenFilters(1, &s_underwater_filter);
        qalFilteri(s_underwater_filter, AL_FILTER_TYPE, AL_FILTER_LOWPASS);
        s_underwater_gain_hf->changed = s_underwater_gain_hf_changed;
        s_underwater_gain_hf_changed(s_underwater_gain_hf);

        s_chan_direct_filters = Z_TagMallocz(sizeof(*s_chan_direct_filters) * s_numchannels, TAG_SOUND);
        s_chan_wet_filters = Z_TagMallocz(sizeof(*s_chan_wet_filters) * s_numchannels, TAG_SOUND);
        qalGetError();
        qalGenFilters(s_numchannels, s_chan_direct_filters);
        qalGenFilters(s_numchannels, s_chan_wet_filters);
        if (qalGetError() == AL_NO_ERROR) {
            for (int f = 0; f < s_numchannels; f++) {
                qalFilteri(s_chan_direct_filters[f], AL_FILTER_TYPE, AL_FILTER_LOWPASS);
                qalFilterf(s_chan_direct_filters[f], AL_LOWPASS_GAIN, 1.0f);
                qalFilterf(s_chan_direct_filters[f], AL_LOWPASS_GAINHF, 1.0f);
                qalFilteri(s_chan_wet_filters[f], AL_FILTER_TYPE, AL_FILTER_LOWPASS);
                qalFilterf(s_chan_wet_filters[f], AL_LOWPASS_GAIN, 1.0f);
                qalFilterf(s_chan_wet_filters[f], AL_LOWPASS_GAINHF, 1.0f);
            }
            s_has_efx_filters = true;
        } else {
            for (int f = 0; f < s_numchannels; f++) {
                if (s_chan_direct_filters[f])
                    qalDeleteFilters(1, &s_chan_direct_filters[f]);
                if (s_chan_wet_filters[f])
                    qalDeleteFilters(1, &s_chan_wet_filters[f]);
            }
            Z_Freep(&s_chan_direct_filters);
            Z_Freep(&s_chan_wet_filters);
        }

        /* Set physical meters-per-Quake-unit for EFX AL_AIR_ABSORPTION_FACTOR. */
        qalListenerf(AL_METERS_PER_UNIT, S_METERS_PER_QUAKE_UNIT);
    }

    if (qalGenEffects && qalGetEnumValue("AL_EFFECT_EAXREVERB")) {
        qalGenEffects(1, &s_reverb_effect);
        qalGenAuxiliaryEffectSlots(1, &s_reverb_slot);
        qalEffecti(s_reverb_effect, AL_EFFECT_TYPE, AL_EFFECT_EAXREVERB);
    }

    al_reverb = Cvar_Get("al_reverb", "1", CVAR_ARCHIVE);
    al_reverb->changed = al_reverb_changed;
    al_reverb_lerp_time = Cvar_Get("al_reverb_lerp_time", "3.0", 0);
    s_alReverbGain = Cvar_Get("s_alReverbGain", "1.0", CVAR_ARCHIVE);
    s_alReverbGain->changed = s_al_reverb_gain_changed;
    s_alOcclusion = Cvar_Get("s_alOcclusion", "1", CVAR_ARCHIVE);
    s_alOcclusionStrength = Cvar_Get("s_alOcclusionStrength", "1.0", CVAR_ARCHIVE);
    s_alAirAbsorption = Cvar_Get("s_alAirAbsorption", "2.0", CVAR_ARCHIVE);
    s_alAudioZones = Cvar_Get("s_alAudioZones", "1", CVAR_ARCHIVE);

    al_timescale = Cvar_Get("al_timescale", "1", 0);

    s_doppler = Cvar_Get("s_doppler", "0", CVAR_ARCHIVE);
    s_doppler->changed = s_doppler_changed;
    s_doppler_factor = Cvar_Get("s_doppler_factor", "1.0", CVAR_ARCHIVE);
    s_doppler_factor->changed = s_doppler_changed;
    s_doppler_speed = Cvar_Get("s_doppler_speed", "13500", CVAR_ARCHIVE);
    s_doppler_speed->changed = s_doppler_changed;
    s_alDopplerFactor = Cvar_Get("s_alDopplerFactor", s_doppler_factor->string, CVAR_ARCHIVE);
    s_alDopplerFactor->changed = s_doppler_changed;
    s_alDopplerSpeed = Cvar_Get("s_alDopplerSpeed", s_doppler_speed->string, CVAR_ARCHIVE);
    s_alDopplerSpeed->changed = s_doppler_changed;
    s_listener_has_last_origin = false;
    AL_ApplyDopplerParams();

    Cmd_Register(c_openal);
    SCR_RegisterStat("al_reverb", AL_Reverb_stat);

    Com_Printf("OpenAL initialized.\n");
    return true;

fail1:
    if (s_stream) {
        qalDeleteSources(1, &s_stream);
        s_stream = 0;
    }
    if (s_srcnums) {
        if (s_numalsources > 0)
            qalDeleteSources(s_numalsources, s_srcnums);
        Z_Freep(&s_srcnums);
    }
    s_numalsources = 0;
    s_numchannels = 0;
    QAL_Shutdown();
fail0:
    Com_EPrintf("Failed to initialize OpenAL: %s\n", Com_GetLastError());
    return false;
}

static void AL_StreamFreePool(void);

static void AL_Shutdown(void)
{
    Com_Printf("Shutting down OpenAL.\n");

    if (s_numchannels) {
        if (s_chan_direct_filters) {
            if (qalDeleteFilters)
                qalDeleteFilters(s_numchannels, s_chan_direct_filters);
            Z_Freep(&s_chan_direct_filters);
        }
        if (s_chan_wet_filters) {
            if (qalDeleteFilters)
                qalDeleteFilters(s_numchannels, s_chan_wet_filters);
            Z_Freep(&s_chan_wet_filters);
        }
        s_has_efx_filters = false;
        // delete source names
        qalDeleteSources(s_numchannels, s_srcnums);
        Z_Free(s_srcnums);
        s_srcnums = NULL;
        s_numalsources = 0;
        s_numchannels = 0;
    }

    AZB_FreeSet(&s_azb_set);
    s_azb_loaded = false;
    s_azb_active = false;
    s_azb_last_zone = NULL;
    s_azb_last_portal_target = NULL;
    s_azb_last_portal_blend = 0.0f;
    s_azb_pos_valid = false;
    s_reverb_pos_valid = false;
    s_azb_path[0] = '\0';

    if (s_stream) {
        AL_StreamStop();
        qalDeleteSources(1, &s_stream);
        s_stream = 0;
    }
    AL_StreamFreePool();

    if (s_underwater_filter) {
        qalDeleteFilters(1, &s_underwater_filter);
        s_underwater_filter = 0;
    }

    /* Delete auxiliary effect slot before its attached effect per EFX spec. */
    if (s_reverb_slot) {
        qalDeleteAuxiliaryEffectSlots(1, &s_reverb_slot);
        s_reverb_slot = 0;
    }

    if (s_reverb_effect) {
        qalDeleteEffects(1, &s_reverb_effect);
        s_reverb_effect = 0;
    }

    AL_FreeReverbEnvironments(s_map_reverb_environments, s_num_map_reverb_environments);
    s_map_reverb_environments = NULL;
    s_num_map_reverb_environments = 0;
    AL_FreeReverbEnvironments(s_default_reverb_environments, s_num_default_reverb_environments);
    s_default_reverb_environments = NULL;
    s_num_default_reverb_environments = 0;
    s_default_reverb_loaded = false;
    s_default_reverb_gamedir[0] = 0;
    s_reverb_environments = NULL;
    s_num_reverb_environments = 0;
    s_reverb_active_environment = NULL;

    s_underwater_flag = false;
    s_underwater_gain_hf->changed = NULL;
    s_volume->changed = NULL;
    if (al_merge_looping)
        al_merge_looping->changed = NULL;
    if (al_resampler)
        al_resampler->changed = NULL;
    s_source_resampler = false;
    s_num_resamplers = 0;
    if (al_reverb)
        al_reverb->changed = NULL;
    if (s_alReverbGain)
        s_alReverbGain->changed = NULL;
    if (s_doppler)
        s_doppler->changed = NULL;
    if (s_doppler_factor)
        s_doppler_factor->changed = NULL;
    if (s_doppler_speed)
        s_doppler_speed->changed = NULL;
    if (s_alDopplerFactor)
        s_alDopplerFactor->changed = NULL;
    if (s_alDopplerSpeed)
        s_alDopplerSpeed->changed = NULL;
    s_listener_has_last_origin = false;

    Cmd_Deregister(c_openal);
    SCR_UnregisterStat("al_reverb");

    QAL_Shutdown();
}

static ALenum AL_GetSampleFormat(int width, int channels)
{
    if (channels < 1 || channels > 2)
        return 0;

    switch (width) {
    case 1:
        return AL_FORMAT_MONO8 + (channels - 1) * 2;
    case 2:
        return AL_FORMAT_MONO16 + (channels - 1) * 2;
    case 4:
        if (!s_supports_float)
            return 0;
        return AL_FORMAT_MONO_FLOAT32 + (channels - 1);
    default:
        return 0;
    }
}

static sfxcache_t *AL_UploadSfx(sfx_t *s)
{
    ALsizei size = s_info.samples * s_info.width * s_info.channels;
    ALenum format = AL_GetSampleFormat(s_info.width, s_info.channels);
    ALuint buffer = 0;

    if (!format) {
        Com_SetLastError("Unsupported sample format");
        goto fail;
    }

    qalGetError();
    qalGenBuffers(1, &buffer);
    if (qalGetError()) {
        Com_SetLastError("Failed to generate buffer");
        goto fail;
    }

    qalBufferData(buffer, format, s_info.data, size, s_info.rate);
    if (qalGetError()) {
        Com_SetLastError("Failed to upload samples");
        qalDeleteBuffers(1, &buffer);
        goto fail;
    }

    // specify OpenAL-Soft style loop points
    if (s_info.loopstart > 0 && s_loop_points) {
        ALint points[2] = { s_info.loopstart, s_info.samples };
        qalBufferiv(buffer, AL_LOOP_POINTS_SOFT, points);
    }

    // allocate placeholder sfxcache
    sfxcache_t *sc = s->cache = S_Malloc(sizeof(*sc));
    int len_ms = (int)(s_info.samples * 1000LL / s_info.rate); // in msec
    sc->length = len_ms > 0 ? len_ms : 1;
    sc->loopstart = s_info.loopstart;
    sc->width = s_info.width;
    sc->channels = s_info.channels;
    sc->size = size;
    sc->bufnum = buffer;

    return sc;

fail:
    s->error = Q_ERR_LIBRARY_ERROR;
    return NULL;
}

static void AL_DeleteSfx(sfx_t *s)
{
    sfxcache_t *sc = s->cache;
    if (sc) {
        ALuint name = sc->bufnum;
        qalDeleteBuffers(1, &name);
    }
}

static int AL_GetBeginofs(float timeofs)
{
    return s_paintedtime + timeofs * 1000;
}

static float AL_ChannelEffectiveGain(const channel_t *ch)
{
    float dlg_vol = s_dialogueVolume ? s_dialogueVolume->value : 1.0f;
    return ch->master_vol * S_Acoustics_BusVolumeScale((s_sound_bus_t)ch->bus, dlg_vol);
}

static void AL_ApplyChannelAcoustics(channel_t *ch, const vec3_t src_origin, bool has_origin)
{
    int idx = (int)(ch - s_channels);
    bool is_dry = (ch->bus == SND_BUS_UI_DRY);
    bool is_fullvol = (ch->fullvolume != 0);
    bool reverb_on = !is_dry && AL_HasActiveWorld() && s_reverb_slot && al_reverb && al_reverb->integer;

    /* 1. Strict UI / menu / chat / announcer dry-bus isolation */
    if (is_dry) {
        if ((s_has_efx_filters || s_underwater_filter) && ch->last_direct_mode != 0) {
            qalSourcei(ch->srcnum, AL_DIRECT_FILTER, AL_FILTER_NULL);
            ch->last_direct_mode = 0;
        }
        if (s_reverb_slot && ch->last_reverb_mode != 0) {
            qalSource3i(ch->srcnum, AL_AUXILIARY_SEND_FILTER, AL_EFFECT_NULL, 0, AL_FILTER_NULL);
            ch->last_reverb_mode = 0;
        }
        if (s_has_efx_filters && ch->last_air_absorption != 0.0f) {
            qalSourcef(ch->srcnum, AL_AIR_ABSORPTION_FACTOR, 0.0f);
            ch->last_air_absorption = 0.0f;
        }
        ch->occlusion_current = 0.0f;
        ch->occlusion_target = 0.0f;
        return;
    }

    /* 2. Per-source EFX distance air absorption */
    if (s_has_efx_filters) {
        float air = (!is_fullvol && s_alAirAbsorption)
            ? Cvar_ClampValue(s_alAirAbsorption, 0.0f, 10.0f)
            : 0.0f;
        if (fabsf(air - ch->last_air_absorption) > 1e-3f) {
            qalSourcef(ch->srcnum, AL_AIR_ABSORPTION_FACTOR, air);
            ch->last_air_absorption = air;
        }
    }

    /* 3. Ray-traced wall/door/liquid occlusion for 3D world sources */
    float dist = 0.0f;
    bool occ_enabled = !is_fullvol && has_origin && AL_HasActiveWorld() &&
                       s_alOcclusion && s_alOcclusion->integer != 0 &&
                       s_has_efx_filters;
    if (has_origin)
        dist = Distance(src_origin, listener_origin);

    unsigned smooth_dt_ms = (cls.realtime >= ch->last_occ_smooth_time)
        ? (cls.realtime - ch->last_occ_smooth_time)
        : 0u;
    ch->last_occ_smooth_time = cls.realtime;
    float smooth_dt_sec = Q_clipf((float)smooth_dt_ms * 0.001f, 0.0f, 0.1f);

    if (occ_enabled && dist >= S_OCC_MIN_DISTANCE) {
        unsigned dt_ms = ch->has_occ_sample && cls.realtime >= ch->last_occ_time
            ? (cls.realtime - ch->last_occ_time)
            : 1000u;
        bool moved = !ch->has_occ_sample ||
                     DistanceSquared(src_origin, ch->last_occ_src) > 144.0f ||
                     DistanceSquared(listener_origin, ch->last_occ_listener) > 144.0f;

        if (!ch->has_occ_sample || dt_ms >= 40u || moved) {
            vec3_t trace_src;
            if (ch->fixed_origin) {
                S_Acoustics_SurfaceEscapeOrigin(src_origin, listener_origin, S_OCC_SURFACE_BIAS, trace_src);
            } else {
                VectorCopy(src_origin, trace_src);
            }

            int pass_entnum = (!ch->fixed_origin && ch->entnum > 0) ? ch->entnum : 0;
            float targets[5][3];
            int nprobes = S_Acoustics_BuildProbeFan(trace_src, listener_origin, targets);
            int blocked = 0;
            bool center_blocked = false;

            for (int p = 0; p < nprobes; p++) {
                float frac = 1.0f;
                bool startsolid = false;
                if (p == 0 && ch->fixed_origin && AL_WorldPointSolid(targets[0])) {
                    /* Retry center probe with maximum safe 4-unit surface escape */
                    S_Acoustics_SurfaceEscapeOrigin(src_origin, listener_origin, S_OCC_SURFACE_ESCAPE, targets[0]);
                }
                if (AL_WorldLineTrace(listener_origin, targets[p], &frac, NULL, &startsolid, NULL, true, pass_entnum)) {
                    if (frac < 0.98f || startsolid) {
                        blocked++;
                        if (p == 0)
                            center_blocked = true;
                    }
                }
            }

            /* Liquid boundary check: water-to-air / slime / lava crossings muffle organically */
            float liquid_penalty = 0.0f;
            int l_liq = AL_WorldPointLiquid(listener_origin);
            int s_liq = AL_WorldPointLiquid(trace_src);
            if (l_liq != s_liq) {
                liquid_penalty = (l_liq == 2 || s_liq == 2) ? 0.65f : 0.35f;
            }

            float raw_occ = S_Acoustics_OcclusionFromHits(blocked, nprobes, center_blocked, liquid_penalty);
            float strength = s_alOcclusionStrength ? Cvar_ClampValue(s_alOcclusionStrength, 0.0f, 2.0f) : 1.0f;
            ch->occlusion_target = S_Acoustics_ApplyStrength(raw_occ, strength, s_env_occlusion_mult);

            if (!ch->has_occ_sample) {
                ch->occlusion_current = ch->occlusion_target;
                ch->has_occ_sample = true;
            }
            VectorCopy(src_origin, ch->last_occ_src);
            VectorCopy(listener_origin, ch->last_occ_listener);
            ch->last_occ_time = cls.realtime;
        }
        if (smooth_dt_sec > 0.0f) {
            ch->occlusion_current = S_Acoustics_SmoothOcclusion(ch->occlusion_current, ch->occlusion_target, smooth_dt_sec);
        }
    } else {
        ch->occlusion_target = 0.0f;
        if (smooth_dt_sec > 0.0f && ch->occlusion_current > 0.0f) {
            ch->occlusion_current = S_Acoustics_SmoothOcclusion(ch->occlusion_current, 0.0f, smooth_dt_sec);
            if (ch->occlusion_current < 0.001f)
                ch->occlusion_current = 0.0f;
        }
    }

    /* 4. Apply combined EFX direct & wet low-pass filters (dirty-checked) */
    bool underwater = S_IsUnderWater();
    float uw_hf = s_underwater_gain_hf ? Cvar_ClampValue(s_underwater_gain_hf, 0.001f, 1.0f) : 0.25f;
    float dist_mix = has_origin ? Q_clipf(dist / 1024.0f, 0.0f, 1.0f) : 0.0f;

    s_acoustic_filter_t filt;
    S_Acoustics_ComputeFilter(ch->occlusion_current,
                              s_env_direct_lf, s_env_direct_hf,
                              s_env_wet_gain, s_env_wet_hf,
                              dist_mix, underwater, uw_hf,
                              (s_sound_bus_t)ch->bus, reverb_on, &filt);

    if (s_has_efx_filters && idx >= 0 && idx < s_numchannels) {
        if (filt.bypass_direct_filter) {
            if (ch->last_direct_mode != 0) {
                qalSourcei(ch->srcnum, AL_DIRECT_FILTER, AL_FILTER_NULL);
                ch->last_direct_mode = 0;
            }
        } else {
            bool params_dirty = (ch->last_direct_mode != 1) ||
                                fabsf(filt.direct_gain - ch->last_direct_gain) > 1e-3f ||
                                fabsf(filt.direct_hf - ch->last_direct_hf) > 1e-3f;
            if (params_dirty) {
                qalFilterf(s_chan_direct_filters[idx], AL_LOWPASS_GAIN, filt.direct_gain);
                qalFilterf(s_chan_direct_filters[idx], AL_LOWPASS_GAINHF, filt.direct_hf);
                qalSourcei(ch->srcnum, AL_DIRECT_FILTER, s_chan_direct_filters[idx]);
                ch->last_direct_mode = 1;
                ch->last_direct_gain = filt.direct_gain;
                ch->last_direct_hf = filt.direct_hf;
            }
        }

        if (s_reverb_slot) {
            if (filt.bypass_reverb_send) {
                if (ch->last_reverb_mode != 0) {
                    qalSource3i(ch->srcnum, AL_AUXILIARY_SEND_FILTER, AL_EFFECT_NULL, 0, AL_FILTER_NULL);
                    ch->last_reverb_mode = 0;
                }
            } else {
                bool wet_dirty = (ch->last_reverb_mode != 1) ||
                                 fabsf(filt.wet_gain - ch->last_wet_gain) > 1e-3f ||
                                 fabsf(filt.wet_hf - ch->last_wet_hf) > 1e-3f;
                if (wet_dirty) {
                    qalFilterf(s_chan_wet_filters[idx], AL_LOWPASS_GAIN, filt.wet_gain);
                    qalFilterf(s_chan_wet_filters[idx], AL_LOWPASS_GAINHF, filt.wet_hf);
                    qalSource3i(ch->srcnum, AL_AUXILIARY_SEND_FILTER, s_reverb_slot, 0, s_chan_wet_filters[idx]);
                    ch->last_reverb_mode = 1;
                    ch->last_wet_gain = filt.wet_gain;
                    ch->last_wet_hf = filt.wet_hf;
                }
            }
        }
    } else {
        /* Fallback when only basic underwater filter / reverb slot exists */
        int8_t want_dir = underwater ? 2 : 0;
        if (s_underwater_filter && ch->last_direct_mode != want_dir) {
            qalSourcei(ch->srcnum, AL_DIRECT_FILTER, underwater ? s_underwater_filter : AL_FILTER_NULL);
            ch->last_direct_mode = want_dir;
        }
        int8_t want_rev = reverb_on ? 2 : 0;
        if (s_reverb_slot && ch->last_reverb_mode != want_rev) {
            qalSource3i(ch->srcnum, AL_AUXILIARY_SEND_FILTER,
                        reverb_on ? s_reverb_slot : AL_EFFECT_NULL, 0, AL_FILTER_NULL);
            ch->last_reverb_mode = want_rev;
        }
    }
}

static void AL_Spatialize(channel_t *ch)
{
    // merged autosounds are handled differently
    if (ch->autosound && al_merge_looping->integer >= s_merge_looping_minval)
        return;

    // anything coming from the view entity or UI dry bus will always be full volume
    bool fullvolume = S_IsFullVolume(ch);

    // update fullvolume flag if needed
    if (ch->fullvolume != fullvolume) {
        if (s_source_spatialize) {
            qalSourcei(ch->srcnum, AL_SOURCE_SPATIALIZE_SOFT, !fullvolume);
        }
        qalSourcei(ch->srcnum, AL_SOURCE_RELATIVE, fullvolume);
        if (fullvolume) {
            qalSource3f(ch->srcnum, AL_POSITION, 0, 0, 0);
            qalSource3f(ch->srcnum, AL_VELOCITY, 0, 0, 0);
            ch->has_last_origin = false;
        } else if (ch->fixed_origin) {
            qalSource3f(ch->srcnum, AL_POSITION, AL_UnpackVector(ch->origin));
            qalSource3f(ch->srcnum, AL_VELOCITY, 0, 0, 0);
            ch->has_last_origin = false;
        }
        ch->fullvolume = fullvolume;
    }

    vec3_t cur_origin;
    bool has_origin = false;
    if (!ch->fullvolume) {
        if (ch->fixed_origin) {
            VectorCopy(ch->origin, cur_origin);
            has_origin = true;
        } else {
            CL_GetEntitySoundOrigin(ch->entnum, cur_origin);
            has_origin = true;
            qalSource3f(ch->srcnum, AL_POSITION, AL_UnpackVector(cur_origin));
            if (s_doppler && s_doppler->integer && ch->bus != SND_BUS_UI_DRY) {
                vec3_t vel;
                if (ch->has_last_origin && cls.realtime >= ch->last_time) {
                    AL_ComputeClampedVelocity(cur_origin, ch->last_origin, cls.realtime - ch->last_time, vel);
                } else if (!Com_GameUsesQ1Runtime() && ch->entnum > 0 && ch->entnum < MAX_EDICTS) {
                    /* Estimate frame-1 velocity from entity snapshot delta so fast
                     * projectiles (rockets/grenades) receive immediate Doppler shift. */
                    const centity_t *ent = &cl_entities[ch->entnum];
                    AL_ComputeClampedVelocity(ent->current.origin, ent->prev.origin, 100u, vel);
                } else {
                    VectorClear(vel);
                }
                qalSource3f(ch->srcnum, AL_VELOCITY, AL_UnpackVector(vel));
                VectorCopy(cur_origin, ch->last_origin);
                ch->last_time = cls.realtime;
                ch->has_last_origin = true;
            } else {
                qalSource3f(ch->srcnum, AL_VELOCITY, 0, 0, 0);
                ch->has_last_origin = false;
            }
        }
    }

    /* Update bus-scaled gain dynamically (supports live s_dialogueVolume changes) */
    float eff_gain = AL_ChannelEffectiveGain(ch);
    if (fabsf(eff_gain - ch->last_gain) > 1e-3f) {
        qalSourcef(ch->srcnum, AL_GAIN, eff_gain);
        ch->last_gain = eff_gain;
    }

    /* Apply wall/door/liquid occlusion, air absorption, reverb send, & dry-bus policy */
    AL_ApplyChannelAcoustics(ch, cur_origin, has_origin);

    float base_pitch = (ch->pitch > 0.05f && ch->pitch <= 4.0f) ? ch->pitch : 1.0f;
    float desired_pitch = base_pitch;
    if (al_timescale->integer && ch->bus != SND_BUS_UI_DRY) {
        static cvar_t *s_timescale_cvar;
        if (!s_timescale_cvar)
            s_timescale_cvar = Cvar_FindVar("timescale");
        float ts = s_timescale_cvar ? s_timescale_cvar->value : 1.0f;
        desired_pitch = max(0.5f, base_pitch * CL_Wheel_TimeScale() * ts);
    }
    if (desired_pitch != ch->last_pitch) {
        qalSourcef(ch->srcnum, AL_PITCH, desired_pitch);
        ch->last_pitch = desired_pitch;
    }
}

static void AL_StopChannel(channel_t *ch)
{
    if (!ch->sfx)
        return;

#if USE_DEBUG
    if (s_show->integer > 1)
        Com_Printf("%s: %s\n", __func__, ch->sfx->name);
#endif

    // stop it
    qalSourceStop(ch->srcnum);
    qalSourcei(ch->srcnum, AL_BUFFER, AL_NONE);
    qalSourcef(ch->srcnum, AL_PITCH, 1.0f);
    if (s_has_efx_filters)
        qalSourcef(ch->srcnum, AL_AIR_ABSORPTION_FACTOR, 0.0f);
    if (s_has_efx_filters || s_underwater_filter)
        qalSourcei(ch->srcnum, AL_DIRECT_FILTER, AL_FILTER_NULL);
    if (s_reverb_slot)
        qalSource3i(ch->srcnum, AL_AUXILIARY_SEND_FILTER, AL_EFFECT_NULL, 0, AL_FILTER_NULL);
    memset(ch, 0, sizeof(*ch));
}

static void AL_PlayChannel(channel_t *ch)
{
    sfxcache_t *sc = ch->sfx->cache;

#if USE_DEBUG
    if (s_show->integer > 1)
        Com_Printf("%s: %s\n", __func__, ch->sfx->name);
#endif

    ch->srcnum = s_srcnums[ch - s_channels];
    qalGetError();
    qalSourcei(ch->srcnum, AL_BUFFER, sc->bufnum);
    qalSourcei(ch->srcnum, AL_LOOPING, ch->autosound || sc->loopstart >= 0);
    float init_gain = AL_ChannelEffectiveGain(ch);
    qalSourcef(ch->srcnum, AL_GAIN, init_gain);
    qalSourcef(ch->srcnum, AL_REFERENCE_DISTANCE, SOUND_FULLVOLUME);
    qalSourcef(ch->srcnum, AL_MAX_DISTANCE, 8192);
    qalSourcef(ch->srcnum, AL_ROLLOFF_FACTOR, ch->dist_mult * (8192 - SOUND_FULLVOLUME));

    // force update (also sets dry-bus / reverb / occlusion / air absorption)
    ch->fullvolume = -1;
    ch->has_last_origin = false;
    ch->has_occ_sample = false;
    ch->last_occ_smooth_time = cls.realtime;
    ch->occlusion_current = 0.0f;
    ch->occlusion_target = 0.0f;
    ch->last_pitch = 0.0f;
    ch->last_gain = init_gain;
    ch->last_air_absorption = -1.0f;
    ch->last_direct_mode = -1;
    ch->last_reverb_mode = -1;
    qalSource3f(ch->srcnum, AL_VELOCITY, 0, 0, 0);
    AL_Spatialize(ch);

    // play it
    qalSourcePlay(ch->srcnum);
    if (qalGetError() != AL_NO_ERROR) {
        AL_StopChannel(ch);
    } else {
        if (ch->autosound) {
            qalSourcef(ch->srcnum, AL_SEC_OFFSET, fmodf(cls.realtime / 1000.f, ch->sfx->cache->length / 1000.f));
        }
    }
}

static void AL_IssuePlaysounds(void)
{
    // start any playsounds
    while (1) {
        playsound_t *ps = PS_FIRST(&s_pendingplays);
        if (PS_TERM(ps, &s_pendingplays))
            break;  // no more pending sounds
        if (ps->begin > s_paintedtime)
            break;
        S_IssuePlaysound(ps);
    }
}

static void AL_StopAllSounds(void)
{
    int         i;
    channel_t   *ch;

    for (i = 0, ch = s_channels; i < s_numchannels; i++, ch++) {
        if (!ch->sfx)
            continue;
        AL_StopChannel(ch);
    }
}

static channel_t *AL_FindLoopingSound(int entnum, const sfx_t *sfx)
{
    int         i;
    channel_t   *ch;

    for (i = 0, ch = s_channels; i < s_numchannels; i++, ch++) {
        if (!ch->autosound)
            continue;
        if (entnum && ch->entnum != entnum)
            continue;
        if (ch->sfx != sfx)
            continue;
        return ch;
    }

    return NULL;
}

typedef struct {
    entity_state_t *ent;
    int             sound;
} al_loop_item_t;

static int AL_CollectLoopItems(al_loop_item_t *out, int max_items)
{
    if (cls.state != ca_active || !s_active || sv_paused->integer || !s_ambient->integer)
        return 0;

    int count = 0;
    int amb = s_ambient->integer;
    for (int i = 0; i < cl.frame.numEntities; i++) {
        int num = (cl.frame.firstEntity + i) & PARSE_ENTITIES_MASK;
        entity_state_t *ent = &cl.entityStates[num];
        if (!ent->sound)
            continue;
        if (amb == 2 && !ent->modelindex)
            continue;
        if (amb == 3 && ent->number != listener_entnum)
            continue;
        if (count < max_items) {
            out[count].ent = ent;
            out[count].sound = ent->sound;
            count++;
        }
    }
    return count;
}

static void AL_MergeLoopSounds(void)
{
    int         i, j;
    al_loop_item_t items[256];
    float       left, right, left_total, right_total, vol, att;
    float       pan, pan2, gain;
    channel_t   *ch;
    sfx_t       *sfx;
    sfxcache_t  *sc;
    entity_state_t *ent;
    vec3_t      origin;

    int count = AL_CollectLoopItems(items, q_countof(items));
    if (!count)
        return;

    for (i = 0; i < count; i++) {
        if (!items[i].sound)
            continue;

        sfx = S_SfxForHandle(cl.sound_precache[items[i].sound]);
        if (!sfx)
            continue;       // bad sound effect
        sc = sfx->cache;
        if (!sc)
            continue;

        ent = items[i].ent;

        vol = S_GetEntityLoopVolume(ent);
        att = S_GetEntityLoopDistMult(ent);

        // find the total contribution of all sounds of this type
        CL_GetEntitySoundOrigin(ent->number, origin);
        S_SpatializeOrigin(origin, vol, att,
                           &left_total, &right_total,
                           S_GetEntityLoopStereoPan(ent));
        for (j = i + 1; j < count; j++) {
            if (items[j].sound != items[i].sound)
                continue;
            items[j].sound = 0;  // don't check this again later

            ent = items[j].ent;

            CL_GetEntitySoundOrigin(ent->number, origin);
            S_SpatializeOrigin(origin,
                               S_GetEntityLoopVolume(ent),
                               S_GetEntityLoopDistMult(ent),
                               &left, &right,
                               S_GetEntityLoopStereoPan(ent));
            left_total += left;
            right_total += right;
        }

        if (left_total == 0 && right_total == 0)
            continue;       // not audible

        left_total = min(1.0f, left_total);
        right_total = min(1.0f, right_total);

        gain = left_total + right_total;

        pan  = (right_total - left_total) / (left_total + right_total);
        pan2 = -sqrtf(1.0f - pan * pan);

        ch = AL_FindLoopingSound(0, sfx);
        if (ch) {
            qalSourcef(ch->srcnum, AL_GAIN, gain);
            qalSource3f(ch->srcnum, AL_POSITION, pan, 0.0f, pan2);
            ch->autoframe = s_framecount;
            ch->end = s_paintedtime + sc->length;
            continue;
        }

        // allocate a channel
        ch = S_PickChannel(0, 0);
        if (!ch)
            continue;

        ch->srcnum = s_srcnums[ch - s_channels];
        qalGetError();
        qalSourcei(ch->srcnum, AL_BUFFER, sc->bufnum);
        qalSourcei(ch->srcnum, AL_LOOPING, AL_TRUE);
        qalSourcei(ch->srcnum, AL_SOURCE_RELATIVE, AL_TRUE);
        if (s_source_spatialize) {
            qalSourcei(ch->srcnum, AL_SOURCE_SPATIALIZE_SOFT, AL_TRUE);
        }
        qalSourcef(ch->srcnum, AL_ROLLOFF_FACTOR, 0.0f);
        qalSourcef(ch->srcnum, AL_PITCH, 1.0f);
        qalSourcef(ch->srcnum, AL_GAIN, gain);
        qalSource3f(ch->srcnum, AL_POSITION, pan, 0.0f, pan2);
        qalSource3f(ch->srcnum, AL_VELOCITY, 0.0f, 0.0f, 0.0f);
        if (s_underwater_filter)
            qalSourcei(ch->srcnum, AL_DIRECT_FILTER, s_underwater_flag ? s_underwater_filter : AL_FILTER_NULL);

        ch->autosound = true;   // remove next frame
        ch->autoframe = s_framecount;
        ch->sfx = sfx;
        ch->entnum = ent->number;
        ch->master_vol = vol;
        ch->dist_mult = att;
        ch->end = s_paintedtime + sc->length;

        // play it
        qalSourcePlay(ch->srcnum);
        if (qalGetError() != AL_NO_ERROR) {
            AL_StopChannel(ch);
        }
    }
}

static void AL_AddLoopSounds(void)
{
    al_loop_item_t items[256];
    int count = AL_CollectLoopItems(items, q_countof(items));
    if (!count)
        return;

    for (int i = 0; i < count; i++) {
        sfx_t *sfx = S_SfxForHandle(cl.sound_precache[items[i].sound]);
        if (!sfx)
            continue;
        sfxcache_t *sc = sfx->cache;
        if (!sc)
            continue;

        entity_state_t *ent = items[i].ent;

        channel_t *ch = AL_FindLoopingSound(ent->number, sfx);
        if (ch) {
            ch->autoframe = s_framecount;
            ch->end = s_paintedtime + sc->length;
            continue;
        }

        // allocate a channel
        ch = S_PickChannel(0, 0);
        if (!ch)
            continue;

        ch->autosound = true;   // remove next frame
        ch->autoframe = s_framecount;
        ch->sfx = sfx;
        ch->entnum = ent->number;
        ch->master_vol = S_GetEntityLoopVolume(ent);
        ch->dist_mult = S_GetEntityLoopDistMult(ent);
        ch->end = s_paintedtime + sc->length;

        AL_PlayChannel(ch);
    }
}

#define MAX_STREAM_BUFFERS  32

static ALuint s_stream_free_bufs[MAX_STREAM_BUFFERS];
static int    s_stream_free_count;
static ALuint s_stream_queued_bufs[MAX_STREAM_BUFFERS];

static void AL_StreamFreePool(void)
{
    if (s_stream_free_count > 0) {
        qalDeleteBuffers(s_stream_free_count, s_stream_free_bufs);
        s_stream_free_count = 0;
    }
}

static void AL_StreamUpdate(void)
{
    ALint num_buffers = 0;
    qalGetSourcei(s_stream, AL_BUFFERS_PROCESSED, &num_buffers);

    while (num_buffers > 0) {
        ALuint buffers[MAX_STREAM_BUFFERS];
        ALsizei n = min(num_buffers, q_countof(buffers));
        if ((ALuint)n > s_stream_buffers)
            n = (ALsizei)s_stream_buffers;
        if (n <= 0)
            break;

        qalSourceUnqueueBuffers(s_stream, n, buffers);
        for (ALsizei k = 0; k < n; k++) {
            if (s_stream_free_count < MAX_STREAM_BUFFERS) {
                s_stream_free_bufs[s_stream_free_count++] = buffers[k];
            } else {
                qalDeleteBuffers(1, &buffers[k]);
            }
        }

        ALuint remain = s_stream_buffers - (ALuint)n;
        if (remain > 0) {
            memmove(s_stream_queued_bufs, s_stream_queued_bufs + n, remain * sizeof(ALuint));
        }
        s_stream_buffers = remain;
        num_buffers -= n;
    }
}

static void AL_StreamStop(void)
{
    qalSourceStop(s_stream);
    AL_StreamUpdate();
    if (s_stream_buffers > 0) {
        /* Source was AL_INITIAL (never played before stop), so AL_BUFFERS_PROCESSED == 0;
         * detach all queued buffers and recycle our tracked buffer handles cleanly. */
        qalSourcei(s_stream, AL_BUFFER, AL_NONE);
        for (ALuint k = 0; k < s_stream_buffers; k++) {
            if (s_stream_free_count < MAX_STREAM_BUFFERS) {
                s_stream_free_bufs[s_stream_free_count++] = s_stream_queued_bufs[k];
            } else {
                qalDeleteBuffers(1, &s_stream_queued_bufs[k]);
            }
        }
        s_stream_buffers = 0;
    }
    s_stream_paused = false;
}

static void AL_StreamPause(bool paused)
{
    s_stream_paused = paused;

    // force pause if not active
    if (!s_active)
        paused = true;

    ALint state = 0;
    qalGetSourcei(s_stream, AL_SOURCE_STATE, &state);

    if (paused && state == AL_PLAYING)
        qalSourcePause(s_stream);

    if (!paused && state != AL_PLAYING && s_stream_buffers)
        qalSourcePlay(s_stream);
}

static void AL_StreamSetVolume(float volume)
{
    s_stream_volume = Q_clipf(volume, 0.0f, 1.0f);
    if (s_stream)
        qalSourcef(s_stream, AL_GAIN, s_stream_volume);
}

static int AL_NeedRawSamples(void)
{
    return s_stream_buffers < MAX_STREAM_BUFFERS ? MAX_RAW_SAMPLES : 0;
}

static int AL_HaveRawSamples(void)
{
    return s_stream_buffers * MAX_RAW_SAMPLES;
}

static bool AL_RawSamples(int samples, int rate, int width, int channels, const void *data, float volume)
{
    ALenum format = AL_GetSampleFormat(width, channels);
    if (!format)
        return false;

    if (AL_NeedRawSamples()) {
        ALuint buffer = 0;

        qalGetError();
        if (s_stream_free_count > 0) {
            buffer = s_stream_free_bufs[--s_stream_free_count];
        } else {
            qalGenBuffers(1, &buffer);
            if (qalGetError())
                return false;
        }

        qalBufferData(buffer, format, data, samples * width * channels, rate);
        if (qalGetError()) {
            qalDeleteBuffers(1, &buffer);
            return false;
        }

        qalSourceQueueBuffers(s_stream, 1, &buffer);
        if (qalGetError()) {
            qalDeleteBuffers(1, &buffer);
            return false;
        }
        s_stream_queued_bufs[s_stream_buffers++] = buffer;
    }

    s_stream_volume = Q_clipf(volume, 0.0f, 1.0f);
    qalSourcef(s_stream, AL_GAIN, s_stream_volume);

    ALint state = AL_PLAYING;
    qalGetSourcei(s_stream, AL_SOURCE_STATE, &state);
    if (s_active && !s_stream_paused && state != AL_PLAYING) {
        qalSourcePlay(s_stream);
    }
    return true;
}

static void AL_UpdateUnderWater(void)
{
    bool underwater = S_IsUnderWater();
    ALint filter = 0;

    if (!s_underwater_filter)
        return;

    if (s_underwater_flag == underwater)
        return;

    if (underwater)
        filter = s_underwater_filter;

    /* Per-channel acoustic filters handle active non-dry channels in AL_Spatialize;
     * when falling back without per-channel filters, explicitly skip SND_BUS_UI_DRY
     * so menu clicks & notifications are never muffled underwater! */
    if (!s_has_efx_filters) {
        for (int i = 0; i < s_numchannels; i++) {
            if (s_channels[i].sfx && s_channels[i].bus == SND_BUS_UI_DRY)
                qalSourcei(s_srcnums[i], AL_DIRECT_FILTER, AL_FILTER_NULL);
            else
                qalSourcei(s_srcnums[i], AL_DIRECT_FILTER, filter);
        }
    } else {
        /* Apply underwater filter only to merged autosound channels (not handled by AL_Spatialize) */
        for (int i = 0; i < s_numchannels; i++) {
            if (s_channels[i].sfx && s_channels[i].autosound &&
                al_merge_looping->integer >= s_merge_looping_minval) {
                qalSourcei(s_srcnums[i], AL_DIRECT_FILTER, filter);
            }
        }
    }

    s_underwater_flag = underwater;
}

static void AL_Activate(void)
{
    S_StopAllSounds();
    AL_StreamPause(s_stream_paused);
}

static void AL_Update(void)
{
    int         i;
    channel_t   *ch;
    ALfloat     orientation[6];

    // Poll hotplug/disconnect/device-reopen events even when unfocused so switching
    // OS playback devices while Alt+Tabbed migrates audio immediately.
    int out_mode_flag = 0;
    if (QAL_PollHotplug(&out_mode_flag)) {
        ALint new_minval = out_mode_flag + 1;
        if (new_minval != s_merge_looping_minval) {
            s_merge_looping_minval = new_minval;
            for (i = 0, ch = s_channels; i < s_numchannels; i++, ch++) {
                if (ch->sfx && ch->autosound)
                    AL_StopChannel(ch);
            }
        }
        AL_ApplyDopplerParams();
        if (s_stream)
            qalSourcef(s_stream, AL_GAIN, s_stream_volume);
        AL_StreamPause(s_stream_paused);
    }

    if (!s_active)
        return;

    if (qalDeferUpdatesSOFT)
        qalDeferUpdatesSOFT();

    // handle time wraparound. FIXME: get rid of this?
    i = cls.realtime & MASK(30);
    if (i < s_paintedtime)
        S_StopAllSounds();
    s_paintedtime = i;

    // set listener parameters
    qalListener3f(AL_POSITION, AL_UnpackVector(listener_origin));
    AL_CopyVector(listener_forward, orientation);
    AL_CopyVector(listener_up, orientation + 3);
    qalListenerfv(AL_ORIENTATION, orientation);

    if (s_doppler && s_doppler->integer) {
        vec3_t lvel;
        if (s_listener_has_last_origin && cls.realtime >= s_listener_last_time) {
            AL_ComputeClampedVelocity(listener_origin, s_listener_last_origin,
                                      cls.realtime - s_listener_last_time, lvel);
        } else {
            VectorClear(lvel);
        }
        qalListener3f(AL_VELOCITY, AL_UnpackVector(lvel));
        VectorCopy(listener_origin, s_listener_last_origin);
        s_listener_last_time = cls.realtime;
        s_listener_has_last_origin = true;
    } else {
        qalListener3f(AL_VELOCITY, 0.0f, 0.0f, 0.0f);
        s_listener_has_last_origin = false;
    }

    AL_UpdateUnderWater();
    
    if (al_reverb->integer) {
        AL_UpdateReverb();
    }

    // update spatialization for dynamic sounds
    for (i = 0, ch = s_channels; i < s_numchannels; i++, ch++) {
        if (!ch->sfx)
            continue;

        if (ch->autosound) {
            // autosounds are regenerated fresh each frame
            if (ch->autoframe != s_framecount) {
                AL_StopChannel(ch);
                continue;
            }
        } else {
            ALenum state = AL_STOPPED;
            qalGetSourcei(ch->srcnum, AL_SOURCE_STATE, &state);
            if (state == AL_STOPPED) {
                AL_StopChannel(ch);
                continue;
            }
        }

#if USE_DEBUG
        if (s_show->integer) {
            ALfloat offset = 0;
            qalGetSourcef(ch->srcnum, AL_SEC_OFFSET, &offset);
            Com_Printf("%d %.1f %.1f %s\n", i, ch->master_vol, offset, ch->sfx->name);
        }
#endif

        AL_Spatialize(ch);  // respatialize channel
    }

    s_framecount++;

    // add loopsounds
    if (al_merge_looping->integer >= s_merge_looping_minval) {
        AL_MergeLoopSounds();
    } else {
        AL_AddLoopSounds();
    }

    AL_IssuePlaysounds();

    AL_StreamUpdate();

    if (qalProcessUpdatesSOFT)
        qalProcessUpdatesSOFT();
}

static void AL_EndRegistration(void)
{
    s_reverb_pos_valid = false;
    s_reverb_last_trace_time = 0;
    s_reverb_last_upload_time = 0;
    AL_LoadAudioZones();
    AL_LoadReverbEnvironments();

    s_reverb_current_preset = 19;
    memcpy(&s_active_reverb, &s_reverb_parameters[s_reverb_current_preset], sizeof(s_active_reverb));
    memcpy(&s_reverb_lerp_result, &s_active_reverb, sizeof(s_active_reverb));
    AL_LoadEffect(&s_active_reverb);
    s_reverb_lerp_start = s_reverb_lerp_time = 0;

    s_reverb_probe_time = 0;
    s_reverb_probe_index = 0;
    for (int i = 0; i < q_countof(s_reverb_probes); i++)
        VectorClear(s_reverb_probe_results[i]);
    s_reverb_probe_avg = (float) 8192;
    s_reverb_active_environment = (s_reverb_environments && s_num_reverb_environments > 0)
        ? &s_reverb_environments[s_num_reverb_environments - 1]
        : NULL;

    if (cl.bsp && s_reverb_environments)
        AL_SetReverbStepIDs();
}

const sndapi_t snd_openal = {
    .init = AL_Init,
    .shutdown = AL_Shutdown,
    .update = AL_Update,
    .activate = AL_Activate,
    .sound_info = AL_SoundInfo,
    .upload_sfx = AL_UploadSfx,
    .delete_sfx = AL_DeleteSfx,
    .raw_samples = AL_RawSamples,
    .need_raw_samples = AL_NeedRawSamples,
    .have_raw_samples = AL_HaveRawSamples,
    .drop_raw_samples = AL_StreamStop,
    .pause_raw_samples = AL_StreamPause,
    .set_raw_volume = AL_StreamSetVolume,
    .get_begin_ofs = AL_GetBeginofs,
    .play_channel = AL_PlayChannel,
    .stop_channel = AL_StopChannel,
    .stop_all_sounds = AL_StopAllSounds,
    .end_registration = AL_EndRegistration,
    .get_sample_rate = QAL_GetSampleRate,
};
