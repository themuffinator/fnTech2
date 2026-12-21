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

#include "midi_synth.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define MIDI_MAX_FILE_SIZE      (4u * 1024u * 1024u)
#define MIDI_MAX_TRACKS         64u
#define MIDI_MAX_EVENTS         262144u
#define MIDI_NUM_CHANNELS       16
#define MIDI_MAX_VOICES         48

typedef enum {
    MIDI_EV_NOTE_OFF = 0,
    MIDI_EV_NOTE_ON,
    MIDI_EV_CONTROL,
    MIDI_EV_PROGRAM,
    MIDI_EV_PITCH_BEND,
    MIDI_EV_TEMPO
} midi_ev_type_t;

typedef struct {
    uint64_t    tick;
    uint32_t    order;
    double      time_sec;
    uint32_t    data;   /* tempo usec/qn for TEMPO, or packed (d1 | (d2<<8)) */
    uint8_t     type;
    uint8_t     channel;
} midi_event_t;

typedef struct {
    float       attack_sec;
    float       decay_sec;
    float       sustain;
    float       release_sec;
    float       mod_ratio;
    float       mod_index;
    float       mod_decay_sec;
    float       bright;
    float       gain;
} gm_patch_t;

typedef struct {
    bool        active;
    bool        releasing;
    bool        sustained;
    bool        is_drum;
    uint8_t     channel;
    uint8_t     note;
    uint8_t     program;
    float       velocity;
    float       freq;
    float       phase;
    float       mod_phase;
    float       env;
    float       age_sec;
    float       rel_start_env;
    float       rel_age_sec;
    uint32_t    birth_seq;
    gm_patch_t  patch;
    /* Percussion helper state */
    float       drum_pitch_start;
    float       drum_pitch_end;
    float       drum_noise_mix;
    float       drum_decay;
    float       drum_lp;
} midi_voice_t;

typedef struct {
    uint8_t     program;
    float       volume;      /* CC7  [0..1] */
    float       expression;  /* CC11 [0..1] */
    float       pan;         /* CC10 [0..1], 0.5 center */
    float       pitch_bend;  /* semitones [-2..+2] */
    bool        sustain;     /* CC64 */
} midi_channel_t;

struct s_midi_synth_s {
    midi_event_t    *events;
    uint32_t        num_events;
    uint32_t        next_event;
    double          duration_sec;
    double          cur_time_sec;
    int             sample_rate;
    bool            finished;
    uint32_t        voice_seq;
    uint32_t        rng_state;
    char            title[128];
    midi_channel_t  channels[MIDI_NUM_CHANNELS];
    midi_voice_t    voices[MIDI_MAX_VOICES];
};

static inline uint16_t midi_be16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static inline uint32_t midi_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) |
           ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  |
           (uint32_t)p[3];
}

static bool midi_read_vlq(const uint8_t *buf, size_t len, size_t *pos, uint32_t *out)
{
    uint32_t val = 0;
    for (int i = 0; i < 4; i++) {
        if (*pos >= len)
            return false;
        uint8_t b = buf[(*pos)++];
        val = (val << 7) | (uint32_t)(b & 0x7Fu);
        if ((b & 0x80u) == 0) {
            *out = val;
            return true;
        }
    }
    return false;
}

static int midi_event_cmp(const void *a, const void *b)
{
    const midi_event_t *ea = (const midi_event_t *)a;
    const midi_event_t *eb = (const midi_event_t *)b;
    if (ea->tick < eb->tick) return -1;
    if (ea->tick > eb->tick) return 1;
    /* Tempo events precede note events on the same tick */
    bool ta = (ea->type == MIDI_EV_TEMPO);
    bool tb = (eb->type == MIDI_EV_TEMPO);
    if (ta != tb) return ta ? -1 : 1;
    if (ea->order < eb->order) return -1;
    if (ea->order > eb->order) return 1;
    return 0;
}

static void midi_sanitize_title(const uint8_t *src, size_t len, char *dst, size_t dst_size)
{
    if (!src || !len || !dst || dst_size < 2)
        return;
    size_t out = 0;
    for (size_t i = 0; i < len && out + 1 < dst_size; i++) {
        uint8_t c = src[i];
        if (c >= 0x20 && c < 0x7F)
            dst[out++] = (char)c;
    }
    while (out > 0 && dst[out - 1] == ' ')
        out--;
    dst[out] = '\0';
}

/* General MIDI 16-family + specific patch table tuned for warm 2-op FM output. */
static gm_patch_t gm_get_patch(uint8_t program)
{
    int family = (program >> 3) & 0x0F;
    gm_patch_t p;

    switch (family) {
    case 0: /* Piano / Harpsichord (0..7) */
        if (program == 6 || program == 7) { /* Harpsichord / Clav */
            p = (gm_patch_t){ 0.004f, 0.35f, 0.12f, 0.18f, 3.0f, 2.2f, 0.25f, 0.35f, 0.85f };
        } else {
            p = (gm_patch_t){ 0.006f, 0.55f, 0.22f, 0.28f, 2.0f, 1.4f, 0.30f, 0.20f, 0.90f };
        }
        break;
    case 1: /* Chromatic Percussion: Celesta, Bells, Xylophone, Tubular Bells (8..15) */
        p = (gm_patch_t){ 0.003f, 0.65f, 0.08f, 0.50f, 3.5f, 2.0f, 0.35f, 0.15f, 0.85f };
        break;
    case 2: /* Organ (16..23) - prominent in Hexen II gothic tracks */
        p = (gm_patch_t){ 0.020f, 0.15f, 0.88f, 0.16f, 2.0f, 1.3f, 2.00f, 0.45f, 0.82f };
        break;
    case 3: /* Guitar (24..31) */
        if (program >= 29 && program <= 31) { /* Overdriven / Distortion Guitar */
            p = (gm_patch_t){ 0.008f, 0.35f, 0.65f, 0.18f, 2.0f, 3.0f, 0.50f, 0.55f, 0.78f };
        } else {
            p = (gm_patch_t){ 0.005f, 0.45f, 0.20f, 0.22f, 2.0f, 1.7f, 0.25f, 0.25f, 0.88f };
        }
        break;
    case 4: /* Bass (32..39) */
        p = (gm_patch_t){ 0.006f, 0.30f, 0.55f, 0.15f, 1.0f, 1.4f, 0.22f, 0.22f, 0.98f };
        break;
    case 5: /* Strings (40..47) */
        if (program == 45 || program == 46) { /* Pizzicato / Harp */
            p = (gm_patch_t){ 0.004f, 0.35f, 0.05f, 0.20f, 2.0f, 1.1f, 0.18f, 0.12f, 0.90f };
        } else if (program == 47) { /* Timpani */
            p = (gm_patch_t){ 0.004f, 0.45f, 0.05f, 0.35f, 1.42f, 1.8f, 0.16f, 0.10f, 1.05f };
        } else {
            p = (gm_patch_t){ 0.065f, 0.25f, 0.82f, 0.30f, 2.0f, 1.1f, 1.50f, 0.38f, 0.82f };
        }
        break;
    case 6: /* Ensemble: String Ensemble, Choir Aahs, Voice Oohs (48..55) */
        if (program >= 52 && program <= 54) { /* Choir / Voice */
            p = (gm_patch_t){ 0.110f, 0.30f, 0.80f, 0.38f, 2.0f, 0.75f, 2.00f, 0.22f, 0.84f };
        } else {
            p = (gm_patch_t){ 0.085f, 0.25f, 0.82f, 0.35f, 2.0f, 1.05f, 1.80f, 0.32f, 0.82f };
        }
        break;
    case 7: /* Brass (56..63) */
        p = (gm_patch_t){ 0.032f, 0.22f, 0.78f, 0.18f, 1.0f, 2.1f, 0.65f, 0.48f, 0.82f };
        break;
    case 8: /* Reed (64..71) */
        p = (gm_patch_t){ 0.025f, 0.20f, 0.75f, 0.16f, 3.0f, 1.4f, 0.80f, 0.30f, 0.82f };
        break;
    case 9: /* Pipe: Flute, Recorder, Pan Flute (72..79) */
        p = (gm_patch_t){ 0.035f, 0.15f, 0.80f, 0.20f, 2.0f, 0.45f, 0.80f, 0.10f, 0.86f };
        break;
    case 10: /* Synth Lead (80..87) */
        p = (gm_patch_t){ 0.012f, 0.20f, 0.75f, 0.18f, 2.0f, 2.2f, 0.90f, 0.45f, 0.78f };
        break;
    case 11: /* Synth Pad (88..95) */
        p = (gm_patch_t){ 0.160f, 0.35f, 0.78f, 0.55f, 2.0f, 0.85f, 2.50f, 0.20f, 0.78f };
        break;
    case 12: /* Synth Effects (96..103) */
        p = (gm_patch_t){ 0.050f, 0.40f, 0.55f, 0.40f, 2.75f, 1.9f, 0.90f, 0.25f, 0.76f };
        break;
    case 13: /* Ethnic: Sitar, Banjo, Koto, Bagpipe (104..111) */
        p = (gm_patch_t){ 0.008f, 0.40f, 0.30f, 0.22f, 3.0f, 1.9f, 0.35f, 0.32f, 0.84f };
        break;
    case 14: /* Percussive: Taiko, Melodic Tom, Synth Drum (112..119) */
        p = (gm_patch_t){ 0.003f, 0.32f, 0.04f, 0.24f, 1.45f, 2.1f, 0.14f, 0.12f, 0.95f };
        break;
    default: /* Sound Effects (120..127) */
        p = (gm_patch_t){ 0.015f, 0.35f, 0.30f, 0.30f, 2.3f, 2.0f, 0.40f, 0.20f, 0.72f };
        break;
    }

    return p;
}

static void midi_reset_channels(s_midi_synth_t *s)
{
    for (int i = 0; i < MIDI_NUM_CHANNELS; i++) {
        s->channels[i].program = 0;
        s->channels[i].volume = 100.0f / 127.0f;
        s->channels[i].expression = 1.0f;
        s->channels[i].pan = 0.5f;
        s->channels[i].pitch_bend = 0.0f;
        s->channels[i].sustain = false;
    }
    memset(s->voices, 0, sizeof(s->voices));
    s->voice_seq = 0;
}

static midi_voice_t *midi_alloc_voice(s_midi_synth_t *s, uint8_t ch, uint8_t note)
{
    /* Reuse same (channel, note) voice first to avoid note piling */
    for (int i = 0; i < MIDI_MAX_VOICES; i++) {
        if (s->voices[i].active && s->voices[i].channel == ch && s->voices[i].note == note)
            return &s->voices[i];
    }
    for (int i = 0; i < MIDI_MAX_VOICES; i++) {
        if (!s->voices[i].active)
            return &s->voices[i];
    }
    /* Steal oldest releasing voice, otherwise oldest active voice */
    int victim = 0;
    uint32_t oldest_rel = UINT32_MAX;
    int rel_victim = -1;
    uint32_t oldest_any = UINT32_MAX;
    for (int i = 0; i < MIDI_MAX_VOICES; i++) {
        if (s->voices[i].releasing && s->voices[i].birth_seq < oldest_rel) {
            oldest_rel = s->voices[i].birth_seq;
            rel_victim = i;
        }
        if (s->voices[i].birth_seq < oldest_any) {
            oldest_any = s->voices[i].birth_seq;
            victim = i;
        }
    }
    return &s->voices[(rel_victim >= 0) ? rel_victim : victim];
}

static void midi_start_note(s_midi_synth_t *s, uint8_t ch, uint8_t note, uint8_t vel)
{
    if (ch >= MIDI_NUM_CHANNELS)
        return;

    midi_voice_t *v = midi_alloc_voice(s, ch, note);
    memset(v, 0, sizeof(*v));
    v->active = true;
    v->releasing = false;
    v->sustained = false;
    v->channel = ch;
    v->note = note;
    v->program = s->channels[ch].program;
    v->velocity = (float)vel / 127.0f;
    v->birth_seq = ++s->voice_seq;

    if (ch == 9) { /* GM Channel 10 percussion */
        v->is_drum = true;
        if (note == 35 || note == 36) { /* Acoustic / Electric Bass Drum */
            v->drum_pitch_start = 135.0f;
            v->drum_pitch_end   = 44.0f;
            v->drum_noise_mix   = 0.12f;
            v->drum_decay       = 0.14f;
        } else if (note == 38 || note == 40 || note == 37 || note == 39) { /* Snare / Rim / Clap */
            v->drum_pitch_start = 220.0f;
            v->drum_pitch_end   = 130.0f;
            v->drum_noise_mix   = 0.72f;
            v->drum_decay       = 0.13f;
        } else if (note == 42 || note == 44) { /* Closed / Pedal Hi-Hat */
            v->drum_pitch_start = 900.0f;
            v->drum_pitch_end   = 900.0f;
            v->drum_noise_mix   = 0.96f;
            v->drum_decay       = 0.045f;
        } else if (note == 46 || note == 49 || note == 51 || note == 52 || note == 55 || note == 57 || note == 59) {
            /* Open Hi-Hat / Crash / Ride */
            v->drum_pitch_start = 750.0f;
            v->drum_pitch_end   = 720.0f;
            v->drum_noise_mix   = 0.94f;
            v->drum_decay       = (note == 46) ? 0.22f : 0.42f;
        } else if (note >= 41 && note <= 50) { /* Toms */
            float tom_hz = 80.0f + (float)(note - 41) * 18.0f;
            v->drum_pitch_start = tom_hz * 1.45f;
            v->drum_pitch_end   = tom_hz;
            v->drum_noise_mix   = 0.18f;
            v->drum_decay       = 0.18f;
        } else { /* Other percussion (blocks, shaker, tambourine, congas) */
            float hz = 240.0f + (float)(note % 24) * 28.0f;
            v->drum_pitch_start = hz * 1.1f;
            v->drum_pitch_end   = hz;
            v->drum_noise_mix   = 0.45f;
            v->drum_decay       = 0.09f;
        }
        v->env = 1.0f;
        return;
    }

    v->is_drum = false;
    v->patch = gm_get_patch(v->program);
    v->freq = 440.0f * powf(2.0f, ((float)note - 69.0f) / 12.0f);
    v->env = 0.0f;
}

static void midi_release_note(s_midi_synth_t *s, uint8_t ch, uint8_t note)
{
    if (ch >= MIDI_NUM_CHANNELS)
        return;
    for (int i = 0; i < MIDI_MAX_VOICES; i++) {
        midi_voice_t *v = &s->voices[i];
        if (!v->active || v->is_drum || v->channel != ch || v->note != note)
            continue;
        if (s->channels[ch].sustain) {
            v->sustained = true;
        } else if (!v->releasing) {
            v->releasing = true;
            v->rel_start_env = v->env;
            v->rel_age_sec = 0.0f;
        }
    }
}

static void midi_apply_event(s_midi_synth_t *s, const midi_event_t *ev)
{
    uint8_t ch = ev->channel & 0x0Fu;
    uint8_t d1 = (uint8_t)(ev->data & 0xFFu);
    uint8_t d2 = (uint8_t)((ev->data >> 8) & 0xFFu);

    switch ((midi_ev_type_t)ev->type) {
    case MIDI_EV_NOTE_ON:
        if (d2 == 0)
            midi_release_note(s, ch, d1);
        else
            midi_start_note(s, ch, d1, d2);
        break;
    case MIDI_EV_NOTE_OFF:
        midi_release_note(s, ch, d1);
        break;
    case MIDI_EV_PROGRAM:
        s->channels[ch].program = d1 & 0x7Fu;
        break;
    case MIDI_EV_CONTROL:
        switch (d1) {
        case 7: /* Main Volume */
            s->channels[ch].volume = (float)(d2 & 0x7Fu) / 127.0f;
            break;
        case 10: /* Pan */
            s->channels[ch].pan = (float)(d2 & 0x7Fu) / 127.0f;
            break;
        case 11: /* Expression */
            s->channels[ch].expression = (float)(d2 & 0x7Fu) / 127.0f;
            break;
        case 64: { /* Sustain Pedal */
            bool down = (d2 >= 64);
            s->channels[ch].sustain = down;
            if (!down) {
                for (int i = 0; i < MIDI_MAX_VOICES; i++) {
                    midi_voice_t *v = &s->voices[i];
                    if (v->active && v->channel == ch && v->sustained) {
                        v->sustained = false;
                        v->releasing = true;
                        v->rel_start_env = v->env;
                        v->rel_age_sec = 0.0f;
                    }
                }
            }
            break;
        }
        case 120: /* All Sound Off */
            for (int i = 0; i < MIDI_MAX_VOICES; i++) {
                if (s->voices[i].active && s->voices[i].channel == ch)
                    s->voices[i].active = false;
            }
            break;
        case 121: /* Reset All Controllers */
            s->channels[ch].expression = 1.0f;
            s->channels[ch].pitch_bend = 0.0f;
            s->channels[ch].sustain = false;
            break;
        case 123: /* All Notes Off */
            for (int i = 0; i < MIDI_MAX_VOICES; i++) {
                midi_voice_t *v = &s->voices[i];
                if (v->active && v->channel == ch && !v->releasing) {
                    v->sustained = false;
                    v->releasing = true;
                    v->rel_start_env = v->env;
                    v->rel_age_sec = 0.0f;
                }
            }
            break;
        default:
            break;
        }
        break;
    case MIDI_EV_PITCH_BEND: {
        int raw = (int)(d1 & 0x7Fu) | ((int)(d2 & 0x7Fu) << 7);
        s->channels[ch].pitch_bend = ((float)(raw - 8192) / 8192.0f) * 2.0f;
        break;
    }
    case MIDI_EV_TEMPO:
    default:
        break;
    }
}

static bool midi_push_event(midi_event_t **arr, uint32_t *count, uint32_t *cap, const midi_event_t *ev)
{
    if (*count >= MIDI_MAX_EVENTS)
        return false;
    if (*count >= *cap) {
        uint32_t next_cap = (*cap == 0) ? 1024u : (*cap * 2u);
        if (next_cap > MIDI_MAX_EVENTS)
            next_cap = MIDI_MAX_EVENTS;
        midi_event_t *grown = (midi_event_t *)realloc(*arr, (size_t)next_cap * sizeof(*grown));
        if (!grown)
            return false;
        *arr = grown;
        *cap = next_cap;
    }
    (*arr)[(*count)++] = *ev;
    return true;
}

s_midi_synth_t *S_MidiSynth_Create(const void *smf_data, size_t smf_size, int sample_rate)
{
    if (!smf_data || smf_size < 14u || smf_size > MIDI_MAX_FILE_SIZE)
        return NULL;

    const uint8_t *p = (const uint8_t *)smf_data;
    if (memcmp(p, "MThd", 4) != 0)
        return NULL;

    uint32_t hdr_len = midi_be32(p + 4);
    if (hdr_len < 6u || 8u + hdr_len > smf_size)
        return NULL;

    uint16_t format = midi_be16(p + 8);
    uint16_t num_tracks = midi_be16(p + 10);
    uint16_t division = midi_be16(p + 12);
    if (format > 2u || num_tracks == 0 || num_tracks > MIDI_MAX_TRACKS || division == 0)
        return NULL;

    bool is_smpte = (division & 0x8000u) != 0;
    double smpte_ticks_per_sec = 0.0;
    uint32_t tpqn = 480u;
    if (is_smpte) {
        int fps_neg = (int8_t)((division >> 8) & 0xFFu);
        int fps = -fps_neg;
        if (fps <= 0)
            return NULL;
        int sub = (int)(division & 0xFFu);
        if (sub <= 0)
            return NULL;
        double actual_fps = (fps == 29) ? 29.97 : (double)fps;
        smpte_ticks_per_sec = actual_fps * (double)sub;
    } else {
        tpqn = (uint32_t)(division & 0x7FFFu);
        if (tpqn == 0)
            return NULL;
    }

    midi_event_t *events = NULL;
    uint32_t ev_count = 0;
    uint32_t ev_cap = 0;
    uint32_t order_seq = 0;
    uint64_t max_tick = 0;
    char title[128] = { 0 };

    size_t pos = 8u + hdr_len;
    uint16_t tracks_parsed = 0;
    uint16_t tracks_limit = (format == 2u) ? 1u : num_tracks;

    while (pos + 8u <= smf_size && tracks_parsed < tracks_limit) {
        const uint8_t *chdr = p + pos;
        uint32_t clen = midi_be32(chdr + 4);
        pos += 8u;
        if (clen > smf_size - pos) {
            /* Clamp truncated final track chunk if partial data remains */
            clen = (uint32_t)(smf_size - pos);
        }
        if (memcmp(chdr, "MTrk", 4) != 0) {
            pos += clen;
            continue;
        }

        const uint8_t *tbuf = p + pos;
        size_t tlen = clen;
        size_t tpos = 0;
        uint64_t tick = 0;
        uint8_t running_status = 0;

        while (tpos < tlen) {
            uint32_t delta = 0;
            if (!midi_read_vlq(tbuf, tlen, &tpos, &delta))
                break;
            tick += (uint64_t)delta;
            if (tick > max_tick)
                max_tick = tick;

            if (tpos >= tlen)
                break;

            uint8_t status = tbuf[tpos];
            if (status & 0x80u) {
                tpos++;
                if (status < 0xF0u)
                    running_status = status;
            } else {
                if (running_status == 0)
                    break;
                status = running_status;
            }

            if (status == 0xFFu) { /* Meta event */
                if (tpos >= tlen)
                    break;
                uint8_t meta_type = tbuf[tpos++];
                uint32_t mlen = 0;
                if (!midi_read_vlq(tbuf, tlen, &tpos, &mlen))
                    break;
                if (mlen > tlen - tpos)
                    break;

                if (meta_type == 0x2Fu) { /* End of track */
                    tpos += mlen;
                    break;
                } else if (meta_type == 0x51u && mlen == 3u) { /* Set Tempo */
                    uint32_t usec = ((uint32_t)tbuf[tpos] << 16) |
                                    ((uint32_t)tbuf[tpos + 1] << 8) |
                                    (uint32_t)tbuf[tpos + 2];
                    if (usec > 0) {
                        midi_event_t ev = {
                            .tick = tick,
                            .order = order_seq++,
                            .time_sec = 0.0,
                            .data = usec,
                            .type = MIDI_EV_TEMPO,
                            .channel = 0
                        };
                        (void)midi_push_event(&events, &ev_count, &ev_cap, &ev);
                    }
                } else if (meta_type == 0x03u && !title[0] && mlen > 0) {
                    midi_sanitize_title(tbuf + tpos, mlen, title, sizeof(title));
                }
                tpos += mlen;
                continue;
            }

            if (status == 0xF0u || status == 0xF7u) { /* SysEx */
                uint32_t slen = 0;
                if (!midi_read_vlq(tbuf, tlen, &tpos, &slen))
                    break;
                if (slen > tlen - tpos)
                    break;
                tpos += slen;
                continue;
            }

            if (status >= 0xF0u) {
                /* System common/realtime - skip gracefully */
                if (status == 0xF2u && tpos + 2u <= tlen) tpos += 2u;
                else if ((status == 0xF1u || status == 0xF3u) && tpos + 1u <= tlen) tpos += 1u;
                continue;
            }

            uint8_t kind = status & 0xF0u;
            uint8_t ch = status & 0x0Fu;

            if (kind == 0xC0u || kind == 0xD0u) {
                if (tpos + 1u > tlen)
                    break;
                uint8_t d1 = tbuf[tpos++];
                if (kind == 0xC0u) {
                    midi_event_t ev = {
                        .tick = tick,
                        .order = order_seq++,
                        .data = d1,
                        .type = MIDI_EV_PROGRAM,
                        .channel = ch
                    };
                    (void)midi_push_event(&events, &ev_count, &ev_cap, &ev);
                }
            } else {
                if (tpos + 2u > tlen)
                    break;
                uint8_t d1 = tbuf[tpos++];
                uint8_t d2 = tbuf[tpos++];
                uint8_t ev_type = 0xFFu;
                if (kind == 0x80u)      ev_type = MIDI_EV_NOTE_OFF;
                else if (kind == 0x90u) ev_type = MIDI_EV_NOTE_ON;
                else if (kind == 0xB0u) ev_type = MIDI_EV_CONTROL;
                else if (kind == 0xE0u) ev_type = MIDI_EV_PITCH_BEND;

                if (ev_type != 0xFFu) {
                    midi_event_t ev = {
                        .tick = tick,
                        .order = order_seq++,
                        .data = (uint32_t)d1 | ((uint32_t)d2 << 8),
                        .type = ev_type,
                        .channel = ch
                    };
                    (void)midi_push_event(&events, &ev_count, &ev_cap, &ev);
                }
            }
        }

        pos += clen;
        tracks_parsed++;
    }

    if (tracks_parsed == 0 || ev_count == 0) {
        free(events);
        return NULL;
    }

    qsort(events, ev_count, sizeof(events[0]), midi_event_cmp);

    /* Convert ticks to exact seconds using tempo map */
    double cur_sec = 0.0;
    uint64_t prev_tick = 0;
    double usec_per_qn = 500000.0; /* MIDI default: 120 BPM */

    for (uint32_t i = 0; i < ev_count; i++) {
        uint64_t dt = events[i].tick - prev_tick;
        if (dt > 0) {
            if (is_smpte) {
                cur_sec += (double)dt / smpte_ticks_per_sec;
            } else {
                cur_sec += ((double)dt * usec_per_qn) / ((double)tpqn * 1000000.0);
            }
            prev_tick = events[i].tick;
        }
        events[i].time_sec = cur_sec;
        if (events[i].type == MIDI_EV_TEMPO && events[i].data > 0) {
            usec_per_qn = (double)events[i].data;
        }
    }

    double end_sec = cur_sec;
    if (max_tick > prev_tick) {
        uint64_t tail_dt = max_tick - prev_tick;
        if (is_smpte)
            end_sec += (double)tail_dt / smpte_ticks_per_sec;
        else
            end_sec += ((double)tail_dt * usec_per_qn) / ((double)tpqn * 1000000.0);
    }

    s_midi_synth_t *s = (s_midi_synth_t *)calloc(1, sizeof(*s));
    if (!s) {
        free(events);
        return NULL;
    }

    s->events = events;
    s->num_events = ev_count;
    s->duration_sec = end_sec;
    s->rng_state = 0x13579BDFu;
    if (title[0]) {
        strncpy(s->title, title, sizeof(s->title) - 1);
        s->title[sizeof(s->title) - 1] = '\0';
    }
    S_MidiSynth_SetSampleRate(s, sample_rate > 0 ? sample_rate : 44100);
    S_MidiSynth_Rewind(s);
    return s;
}

void S_MidiSynth_Destroy(s_midi_synth_t *synth)
{
    if (!synth)
        return;
    free(synth->events);
    free(synth);
}

void S_MidiSynth_Rewind(s_midi_synth_t *synth)
{
    if (!synth)
        return;
    synth->next_event = 0;
    synth->cur_time_sec = 0.0;
    synth->finished = false;
    midi_reset_channels(synth);
}

void S_MidiSynth_SetSampleRate(s_midi_synth_t *synth, int sample_rate)
{
    if (!synth)
        return;
    if (sample_rate < 8000) sample_rate = 8000;
    if (sample_rate > 192000) sample_rate = 192000;
    synth->sample_rate = sample_rate;
}

int S_MidiSynth_GetSampleRate(const s_midi_synth_t *synth)
{
    return synth ? synth->sample_rate : 0;
}

const char *S_MidiSynth_GetTitle(const s_midi_synth_t *synth)
{
    return (synth && synth->title[0]) ? synth->title : "";
}

double S_MidiSynth_GetDurationSec(const s_midi_synth_t *synth)
{
    return synth ? synth->duration_sec : 0.0;
}

bool S_MidiSynth_IsFinished(const s_midi_synth_t *synth)
{
    return !synth || synth->finished;
}

static inline float midi_rand_signed(uint32_t *state)
{
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return ((float)(x & 0xFFFFu) / 32767.5f) - 1.0f;
}

int S_MidiSynth_RenderS16(s_midi_synth_t *synth, int16_t *out_pcm, int max_frames)
{
    if (!synth || !out_pcm || max_frames <= 0 || synth->finished)
        return 0;

    const double dt = 1.0 / (double)synth->sample_rate;
    const float dtf = (float)dt;
    const float two_pi = (float)(2.0 * M_PI);
    int frames_written = 0;

    /* Render in small 64-sample sub-blocks so MIDI timing stays < 1.5 ms accurate */
    while (frames_written < max_frames) {
        while (synth->next_event < synth->num_events &&
               synth->events[synth->next_event].time_sec <= synth->cur_time_sec) {
            midi_apply_event(synth, &synth->events[synth->next_event]);
            synth->next_event++;
        }

        int block = max_frames - frames_written;
        if (block > 64)
            block = 64;

        if (synth->next_event < synth->num_events) {
            double until_next = synth->events[synth->next_event].time_sec - synth->cur_time_sec;
            if (until_next > 0.0) {
                double to_ev_d = until_next * (double)synth->sample_rate + 0.5;
                if (to_ev_d < (double)block)
                    block = (to_ev_d < 1.0) ? 1 : (int)to_ev_d;
            }
        }

        /* Precompute constant-power pan and pitch-bend multipliers once per 64-sample block */
        float ch_pan_l[MIDI_NUM_CHANNELS];
        float ch_pan_r[MIDI_NUM_CHANNELS];
        float ch_pitch_mult[MIDI_NUM_CHANNELS];
        for (int ci = 0; ci < MIDI_NUM_CHANNELS; ci++) {
            const midi_channel_t *ch = &synth->channels[ci];
            float pan_angle = ch->pan * (float)(M_PI * 0.5);
            ch_pan_l[ci] = cosf(pan_angle);
            ch_pan_r[ci] = sinf(pan_angle);
            ch_pitch_mult[ci] = (ch->pitch_bend != 0.0f)
                                    ? powf(2.0f, ch->pitch_bend / 12.0f)
                                    : 1.0f;
        }

        bool any_active = false;
        for (int s = 0; s < block; s++) {
            float mix_l = 0.0f;
            float mix_r = 0.0f;

            for (int vi = 0; vi < MIDI_MAX_VOICES; vi++) {
                midi_voice_t *v = &synth->voices[vi];
                if (!v->active)
                    continue;
                any_active = true;

                const midi_channel_t *ch = &synth->channels[v->channel];
                float ch_gain = ch->volume * ch->expression * v->velocity;
                float sample = 0.0f;

                if (v->is_drum) {
                    v->age_sec += dtf;
                    float env = expf(-v->age_sec / v->drum_decay);
                    if (env < 0.002f) {
                        v->active = false;
                        continue;
                    }
                    float pitch_t = expf(-v->age_sec / (v->drum_decay * 0.45f));
                    float hz = v->drum_pitch_end + (v->drum_pitch_start - v->drum_pitch_end) * pitch_t;
                    v->phase += two_pi * hz * dtf;
                    if (v->phase > two_pi) v->phase -= two_pi;

                    float body = sinf(v->phase);
                    float noise = midi_rand_signed(&synth->rng_state);
                    /* Gentle 1-pole shaping on snare/cymbal noise */
                    v->drum_lp += 0.35f * (noise - v->drum_lp);
                    float shaped_noise = (v->drum_noise_mix > 0.85f) ? (noise - v->drum_lp) : noise;
                    sample = (body * (1.0f - v->drum_noise_mix) + shaped_noise * v->drum_noise_mix) * env * ch_gain * 0.65f;
                } else {
                    const gm_patch_t *pt = &v->patch;
                    v->age_sec += dtf;

                    if (v->releasing) {
                        v->rel_age_sec += dtf;
                        float rt = (pt->release_sec > 0.002f) ? pt->release_sec : 0.002f;
                        float frac = v->rel_age_sec / rt;
                        if (frac >= 1.0f) {
                            v->active = false;
                            continue;
                        }
                        v->env = v->rel_start_env * (1.0f - frac);
                    } else if (v->age_sec < pt->attack_sec) {
                        v->env = v->age_sec / pt->attack_sec;
                    } else {
                        float dec_age = v->age_sec - pt->attack_sec;
                        float dt_dec = (pt->decay_sec > 0.005f) ? pt->decay_sec : 0.005f;
                        v->env = pt->sustain + (1.0f - pt->sustain) * expf(-dec_age * 3.0f / dt_dec);
                        if (pt->sustain <= 0.08f && v->env < 0.003f) {
                            v->active = false;
                            continue;
                        }
                    }

                    float freq = v->freq * ch_pitch_mult[v->channel];

                    v->phase += two_pi * freq * dtf;
                    if (v->phase > two_pi) v->phase -= two_pi;
                    v->mod_phase += two_pi * freq * pt->mod_ratio * dtf;
                    if (v->mod_phase > two_pi) v->mod_phase -= two_pi;

                    float mod_env = expf(-v->age_sec / ((pt->mod_decay_sec > 0.02f) ? pt->mod_decay_sec : 0.02f));
                    float mod_amt = pt->mod_index * (0.25f + 0.75f * mod_env) * (0.4f + 0.6f * v->velocity);
                    float carrier = sinf(v->phase + mod_amt * sinf(v->mod_phase));
                    /* Subtle 2nd harmonic warmth for organ/strings/brass */
                    if (pt->bright > 0.0f) {
                        carrier += pt->bright * 0.25f * sinf(2.0f * v->phase);
                    }
                    sample = carrier * v->env * ch_gain * pt->gain * 0.26f;
                }

                /* Constant-power pan (hoisted per block) */
                mix_l += sample * ch_pan_l[v->channel];
                mix_r += sample * ch_pan_r[v->channel];
            }

            /* Gentle soft clipping to prevent harsh distortion on dense chords */
            mix_l = tanhf(mix_l * 1.15f);
            mix_r = tanhf(mix_r * 1.15f);

            int il = (int)(mix_l * 32767.0f);
            int ir = (int)(mix_r * 32767.0f);
            if (il > 32767) il = 32767; else if (il < -32768) il = -32768;
            if (ir > 32767) ir = 32767; else if (ir < -32768) ir = -32768;

            out_pcm[(frames_written + s) * 2 + 0] = (int16_t)il;
            out_pcm[(frames_written + s) * 2 + 1] = (int16_t)ir;
        }

        frames_written += block;
        synth->cur_time_sec += (double)block * dt;

        if (synth->next_event >= synth->num_events &&
            synth->cur_time_sec >= synth->duration_sec + 0.05 &&
            !any_active) {
            synth->finished = true;
            break;
        }
    }

    return frames_written;
}
