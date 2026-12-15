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
 * Clean-room, self-contained Standard MIDI File (SMF Format 0 & 1) parser and
 * polyphonic stereo General MIDI synthesizer.
 *
 * Powers authentic out-of-the-box MIDI soundtracks for Hexen II, Portal of
 * Praevus, HexenWorld, and classic Quake II mods without requiring external
 * SoundFont files or OS-specific MIDI devices.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct s_midi_synth_s s_midi_synth_t;

/* Parse a Standard MIDI File buffer and create a streaming synthesizer.
 * sample_rate is clamped to [8000, 192000] (defaults to 44100 if <= 0).
 * Returns NULL on malformed, truncated, or empty MIDI input. */
s_midi_synth_t *S_MidiSynth_Create(const void *smf_data, size_t smf_size, int sample_rate);

void S_MidiSynth_Destroy(s_midi_synth_t *synth);

/* Reset playback position and all voices/controllers to the start of the song. */
void S_MidiSynth_Rewind(s_midi_synth_t *synth);

/* Update output sample rate seamlessly (e.g. after audio device hotplug). */
void S_MidiSynth_SetSampleRate(s_midi_synth_t *synth, int sample_rate);

int S_MidiSynth_GetSampleRate(const s_midi_synth_t *synth);

/* Optional track/song title extracted from SMF meta-event 0x03 (empty string if none). */
const char *S_MidiSynth_GetTitle(const s_midi_synth_t *synth);

double S_MidiSynth_GetDurationSec(const s_midi_synth_t *synth);

/* Render up to max_frames interleaved stereo S16 samples into out_pcm.
 * Returns number of frames rendered (0 once song has finished and all voices decayed). */
int S_MidiSynth_RenderS16(s_midi_synth_t *synth, int16_t *out_pcm, int max_frames);

/* Returns true once all MIDI events have elapsed and active voices have finished. */
bool S_MidiSynth_IsFinished(const s_midi_synth_t *synth);

#ifdef __cplusplus
}
#endif
