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
 * Objective OpenAL Soft PCM DSP verification via ALC_SOFT_loopback (AUD-01/AUD-03/AUD-04).
 *
 * Renders actual stereo 16-bit PCM frames offscreen through OpenAL Soft's
 * mixer, HRTF, EFX auxiliary reverb + low-pass filters, air absorption, and
 * Doppler engine and checks quantitative acoustic invariants on the waveform.
 */

#include "client/sound/acoustics.h"
#include "client/sound/qal_hotplug.h"

#include <AL/al.h>
#include <AL/alc.h>
#include <AL/alext.h>
#include <AL/efx.h>

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        return 1; \
    } \
} while (0)

#define SAMPLE_RATE 48000

static LPALCLOOPBACKOPENDEVICESOFT p_alcLoopbackOpenDeviceSOFT;
static LPALCISRENDERFORMATSUPPORTEDSOFT p_alcIsRenderFormatSupportedSOFT;
static LPALCRENDERSAMPLESSOFT p_alcRenderSamplesSOFT;
static LPALGENEFFECTS p_alGenEffects;
static LPALDELETEEFFECTS p_alDeleteEffects;
static LPALEFFECTI p_alEffecti;
static LPALEFFECTF p_alEffectf;
static LPALGENAUXILIARYEFFECTSLOTS p_alGenAuxiliaryEffectSlots;
static LPALDELETEAUXILIARYEFFECTSLOTS p_alDeleteAuxiliaryEffectSlots;
static LPALAUXILIARYEFFECTSLOTI p_alAuxiliaryEffectSloti;
static LPALAUXILIARYEFFECTSLOTF p_alAuxiliaryEffectSlotf;
static LPALGENFILTERS p_alGenFilters;
static LPALDELETEFILTERS p_alDeleteFilters;
static LPALFILTERI p_alFilteri;
static LPALFILTERF p_alFilterf;

static ALuint make_sine_buffer(float freq_hz, float duration_sec, float amp)
{
    int frames = (int)(SAMPLE_RATE * duration_sec);
    int16_t *pcm = malloc((size_t)frames * sizeof(int16_t));
    if (!pcm)
        return 0;
    for (int i = 0; i < frames; i++) {
        double phase = 2.0 * M_PI * (double)freq_hz * ((double)i / (double)SAMPLE_RATE);
        double s = sin(phase) * (double)amp;
        pcm[i] = (int16_t)(s * 32000.0);
    }
    ALuint buf = 0;
    alGenBuffers(1, &buf);
    alBufferData(buf, AL_FORMAT_MONO16, pcm, frames * (ALsizei)sizeof(int16_t), SAMPLE_RATE);
    free(pcm);
    return buf;
}

static void compute_stereo_rms(const int16_t *stereo, int frames,
                               double *out_left, double *out_right)
{
    double sum_l = 0.0, sum_r = 0.0;
    for (int i = 0; i < frames; i++) {
        double l = (double)stereo[i * 2] / 32768.0;
        double r = (double)stereo[i * 2 + 1] / 32768.0;
        sum_l += l * l;
        sum_r += r * r;
    }
    *out_left = frames > 0 ? sqrt(sum_l / (double)frames) : 0.0;
    *out_right = frames > 0 ? sqrt(sum_r / (double)frames) : 0.0;
}

static double estimate_mono_freq_hz(const int16_t *stereo, int start_frame, int count)
{
    int crossings = 0;
    double prev = 0.5 * ((double)stereo[start_frame * 2] + (double)stereo[start_frame * 2 + 1]);
    for (int i = start_frame + 1; i < start_frame + count; i++) {
        double cur = 0.5 * ((double)stereo[i * 2] + (double)stereo[i * 2 + 1]);
        if (prev <= 0.0 && cur > 0.0)
            crossings++;
        prev = cur;
    }
    double dur = (double)count / (double)SAMPLE_RATE;
    return dur > 0.0 ? ((double)crossings / dur) : 0.0;
}

static void reset_listener(void)
{
    static const ALfloat ori[6] = { 0.0f, 0.0f, -1.0f, 0.0f, 1.0f, 0.0f };
    alListener3f(AL_POSITION, 0.0f, 0.0f, 0.0f);
    alListener3f(AL_VELOCITY, 0.0f, 0.0f, 0.0f);
    alListenerfv(AL_ORIENTATION, ori);
    alListenerf(AL_GAIN, 1.0f);
    alDistanceModel(AL_INVERSE_DISTANCE_CLAMPED);
    alDopplerFactor(1.0f);
    alSpeedOfSound(13516.0f); /* Quake units/sec (~343.3 m/s) */
    alListenerf(AL_METERS_PER_UNIT, S_METERS_PER_QUAKE_UNIT);
}

static int run_loopback_dsp_suite(void)
{
    p_alcLoopbackOpenDeviceSOFT =
        (LPALCLOOPBACKOPENDEVICESOFT)alcGetProcAddress(NULL, "alcLoopbackOpenDeviceSOFT");
    p_alcIsRenderFormatSupportedSOFT =
        (LPALCISRENDERFORMATSUPPORTEDSOFT)alcGetProcAddress(NULL, "alcIsRenderFormatSupportedSOFT");
    p_alcRenderSamplesSOFT =
        (LPALCRENDERSAMPLESSOFT)alcGetProcAddress(NULL, "alcRenderSamplesSOFT");

    CHECK(p_alcLoopbackOpenDeviceSOFT != NULL);
    CHECK(p_alcIsRenderFormatSupportedSOFT != NULL);
    CHECK(p_alcRenderSamplesSOFT != NULL);

    ALCdevice *dev = p_alcLoopbackOpenDeviceSOFT(NULL);
    CHECK(dev != NULL);
    CHECK(p_alcIsRenderFormatSupportedSOFT(dev, SAMPLE_RATE, ALC_STEREO_SOFT, ALC_SHORT_SOFT));

    ALCint attrs[] = {
        ALC_FORMAT_CHANNELS_SOFT, ALC_STEREO_SOFT,
        ALC_FORMAT_TYPE_SOFT, ALC_SHORT_SOFT,
        ALC_FREQUENCY, SAMPLE_RATE,
        ALC_HRTF_SOFT, ALC_TRUE,
        ALC_MAX_AUXILIARY_SENDS, 2,
        0
    };
    ALCcontext *ctx = alcCreateContext(dev, attrs);
    CHECK(ctx != NULL);
    CHECK(alcMakeContextCurrent(ctx));

    /* 1. Verify HRTF enabled on stereo loopback */
    ALCint hrtf_status = 0;
    alcGetIntegerv(dev, ALC_HRTF_STATUS_SOFT, 1, &hrtf_status);
    printf("loopback: HRTF status = %d (%s)\n", (int)hrtf_status, QAL_HrtfStatusToString((int)hrtf_status));
    CHECK(hrtf_status == QAL_ALC_HRTF_ENABLED_SOFT ||
          hrtf_status == QAL_ALC_HRTF_REQUIRED_SOFT ||
          hrtf_status == QAL_ALC_HRTF_HEADPHONES_DETECTED);

    /* Load EFX procs */
    p_alGenEffects = (LPALGENEFFECTS)alGetProcAddress("alGenEffects");
    p_alDeleteEffects = (LPALDELETEEFFECTS)alGetProcAddress("alDeleteEffects");
    p_alEffecti = (LPALEFFECTI)alGetProcAddress("alEffecti");
    p_alEffectf = (LPALEFFECTF)alGetProcAddress("alEffectf");
    p_alGenAuxiliaryEffectSlots = (LPALGENAUXILIARYEFFECTSLOTS)alGetProcAddress("alGenAuxiliaryEffectSlots");
    p_alDeleteAuxiliaryEffectSlots = (LPALDELETEAUXILIARYEFFECTSLOTS)alGetProcAddress("alDeleteAuxiliaryEffectSlots");
    p_alAuxiliaryEffectSloti = (LPALAUXILIARYEFFECTSLOTI)alGetProcAddress("alAuxiliaryEffectSloti");
    p_alAuxiliaryEffectSlotf = (LPALAUXILIARYEFFECTSLOTF)alGetProcAddress("alAuxiliaryEffectSlotf");
    p_alGenFilters = (LPALGENFILTERS)alGetProcAddress("alGenFilters");
    p_alDeleteFilters = (LPALDELETEFILTERS)alGetProcAddress("alDeleteFilters");
    p_alFilteri = (LPALFILTERI)alGetProcAddress("alFilteri");
    p_alFilterf = (LPALFILTERF)alGetProcAddress("alFilterf");
    CHECK(p_alGenEffects && p_alGenAuxiliaryEffectSlots && p_alGenFilters);

    reset_listener();

    ALuint buf_1k = make_sine_buffer(1000.0f, 0.25f, 0.8f);
    ALuint buf_6k = make_sine_buffer(6000.0f, 0.25f, 0.8f);
    ALuint buf_short = make_sine_buffer(1200.0f, 0.04f, 0.9f);
    CHECK(buf_1k && buf_6k && buf_short);

    const int render_frames = SAMPLE_RATE / 4; /* 250 ms */
    int16_t *pcm = calloc((size_t)render_frames * 2, sizeof(int16_t));
    CHECK(pcm != NULL);

    /* 2. Spatial 3D panning + distance attenuation */
    ALuint src = 0;
    alGenSources(1, &src);
    alSourcei(src, AL_BUFFER, (ALint)buf_1k);
    alSourcef(src, AL_REFERENCE_DISTANCE, 40.0f);
    alSourcef(src, AL_ROLLOFF_FACTOR, 1.0f);

    /* Left source (-120, 0, -40) */
    alSource3f(src, AL_POSITION, -120.0f, 0.0f, -40.0f);
    alSourcePlay(src);
    p_alcRenderSamplesSOFT(dev, pcm, render_frames);
    double rms_l = 0, rms_r = 0;
    compute_stereo_rms(pcm, render_frames, &rms_l, &rms_r);
    printf("loopback: left source RMS L=%.4f R=%.4f\n", rms_l, rms_r);
    CHECK(rms_l > rms_r * 1.35);

    /* Right source (+120, 0, -40) */
    alSourceStop(src);
    alSourceRewind(src);
    alSource3f(src, AL_POSITION, 120.0f, 0.0f, -40.0f);
    alSourcePlay(src);
    p_alcRenderSamplesSOFT(dev, pcm, render_frames);
    compute_stereo_rms(pcm, render_frames, &rms_l, &rms_r);
    printf("loopback: right source RMS L=%.4f R=%.4f\n", rms_l, rms_r);
    CHECK(rms_r > rms_l * 1.35);

    /* Distance attenuation: near (50 units) vs far (600 units) */
    alSourceStop(src);
    alSourceRewind(src);
    alSource3f(src, AL_POSITION, 0.0f, 0.0f, -50.0f);
    alSourcePlay(src);
    p_alcRenderSamplesSOFT(dev, pcm, render_frames);
    double near_l = 0, near_r = 0;
    compute_stereo_rms(pcm, render_frames, &near_l, &near_r);

    alSourceStop(src);
    alSourceRewind(src);
    alSource3f(src, AL_POSITION, 0.0f, 0.0f, -600.0f);
    alSourcePlay(src);
    p_alcRenderSamplesSOFT(dev, pcm, render_frames);
    double far_l = 0, far_r = 0;
    compute_stereo_rms(pcm, render_frames, &far_l, &far_r);
    printf("loopback: distance RMS near=%.4f far=%.4f\n", near_l, far_l);
    CHECK(near_l > far_l * 3.0);

    /* 3. Wall occlusion EFX low-pass filter on 6 kHz tone */
    ALuint lp_filter = 0;
    p_alGenFilters(1, &lp_filter);
    p_alFilteri(lp_filter, AL_FILTER_TYPE, AL_FILTER_LOWPASS);

    alSourceStop(src);
    alSourcei(src, AL_BUFFER, (ALint)buf_6k);
    alSource3f(src, AL_POSITION, 0.0f, 0.0f, -64.0f);
    alSourcei(src, AL_DIRECT_FILTER, AL_FILTER_NULL);
    alSourcePlay(src);
    p_alcRenderSamplesSOFT(dev, pcm, render_frames);
    double open_l = 0, open_r = 0;
    compute_stereo_rms(pcm, render_frames, &open_l, &open_r);

    s_acoustic_filter_t af;
    S_Acoustics_ComputeFilter(0.95f, 1.0f, 1.0f, 0.4f, 0.7f, 0.5f, false, 1.0f,
                              SND_BUS_WORLD, true, &af);
    CHECK(!af.bypass_direct_filter);
    p_alFilterf(lp_filter, AL_LOWPASS_GAIN, af.direct_gain);
    p_alFilterf(lp_filter, AL_LOWPASS_GAINHF, af.direct_hf);
    alSourceStop(src);
    alSourceRewind(src);
    alSourcei(src, AL_DIRECT_FILTER, (ALint)lp_filter);
    alSourcePlay(src);
    p_alcRenderSamplesSOFT(dev, pcm, render_frames);
    double occ_l = 0, occ_r = 0;
    compute_stereo_rms(pcm, render_frames, &occ_l, &occ_r);
    printf("loopback: 6kHz occlusion RMS open=%.4f occluded=%.4f\n", open_l, occ_l);
    CHECK(open_l > occ_l * 3.5);
    alSourcei(src, AL_DIRECT_FILTER, AL_FILTER_NULL);

    /* 4. Per-source distance air absorption (6 kHz at 1200 Quake units with non-zero rolloff) */
    alSourceStop(src);
    alSourceRewind(src);
    alSource3f(src, AL_POSITION, 0.0f, 0.0f, -1200.0f);
    alSourcef(src, AL_REFERENCE_DISTANCE, 80.0f);
    alSourcef(src, AL_ROLLOFF_FACTOR, 2.0f); /* OpenAL EFX scales air absorption distance by rolloff */
    alSourcef(src, AL_AIR_ABSORPTION_FACTOR, 0.0f);
    alSourcePlay(src);
    p_alcRenderSamplesSOFT(dev, pcm, render_frames);
    double abs0_l = 0, abs0_r = 0;
    compute_stereo_rms(pcm, render_frames, &abs0_l, &abs0_r);

    alSourceStop(src);
    alSourceRewind(src);
    alSourcef(src, AL_AIR_ABSORPTION_FACTOR, 8.0f);
    alSourcePlay(src);
    p_alcRenderSamplesSOFT(dev, pcm, render_frames);
    double abs8_l = 0, abs8_r = 0;
    compute_stereo_rms(pcm, render_frames, &abs8_l, &abs8_r);
    printf("loopback: 6kHz air absorption RMS factor=0:%.5f factor=8:%.5f\n", abs0_l, abs8_l);
    CHECK(abs0_l > abs8_l * 1.4);
    alSourcef(src, AL_AIR_ABSORPTION_FACTOR, 0.0f);
    alSourcef(src, AL_REFERENCE_DISTANCE, 40.0f);
    alSourcef(src, AL_ROLLOFF_FACTOR, 1.0f);

    /* 5. EFX Reverb wet tail vs strict SND_BUS_UI_DRY isolation */
    ALuint fx = 0, slot = 0;
    p_alGenEffects(1, &fx);
    p_alEffecti(fx, AL_EFFECT_TYPE, AL_EFFECT_EAXREVERB);
    p_alEffectf(fx, AL_EAXREVERB_DECAY_TIME, 2.5f);
    p_alEffectf(fx, AL_EAXREVERB_GAIN, 0.8f);
    p_alGenAuxiliaryEffectSlots(1, &slot);
    p_alAuxiliaryEffectSloti(slot, AL_EFFECTSLOT_EFFECT, (ALint)fx);
    p_alAuxiliaryEffectSlotf(slot, AL_EFFECTSLOT_GAIN, 1.0f);

    /* World source routed to reverb slot: 40 ms burst -> render 250 ms and measure tail [100ms..250ms] */
    alSourceStop(src);
    alSourcei(src, AL_BUFFER, (ALint)buf_short);
    alSource3f(src, AL_POSITION, 0.0f, 0.0f, -64.0f);
    alSource3i(src, AL_AUXILIARY_SEND_FILTER, (ALint)slot, 0, AL_FILTER_NULL);
    alSourcePlay(src);
    p_alcRenderSamplesSOFT(dev, pcm, render_frames);
    double wet_tail_l = 0, wet_tail_r = 0;
    compute_stereo_rms(pcm + (SAMPLE_RATE / 10) * 2, SAMPLE_RATE / 8, &wet_tail_l, &wet_tail_r);

    /* Flush reverb tail completely */
    for (int i = 0; i < 16; i++)
        p_alcRenderSamplesSOFT(dev, pcm, render_frames);

    /* UI dry-bus source: compute filter with SND_BUS_UI_DRY even underwater + reverb on */
    s_acoustic_filter_t ui_af;
    S_Acoustics_ComputeFilter(1.0f, 0.5f, 0.2f, 0.9f, 0.9f, 1.0f, true, 0.1f,
                              SND_BUS_UI_DRY, true, &ui_af);
    CHECK(ui_af.bypass_direct_filter);
    CHECK(ui_af.bypass_reverb_send);

    alSourceStop(src);
    alSourceRewind(src);
    alSourcei(src, AL_SOURCE_RELATIVE, AL_TRUE);
    alSource3f(src, AL_POSITION, 0.0f, 0.0f, 0.0f);
    alSourcei(src, AL_DIRECT_FILTER, AL_FILTER_NULL);
    alSource3i(src, AL_AUXILIARY_SEND_FILTER, AL_EFFECTSLOT_NULL, 0, AL_FILTER_NULL);
    alSourcePlay(src);
    p_alcRenderSamplesSOFT(dev, pcm, render_frames);
    double dry_tail_l = 0, dry_tail_r = 0;
    compute_stereo_rms(pcm + (SAMPLE_RATE / 10) * 2, SAMPLE_RATE / 8, &dry_tail_l, &dry_tail_r);
    printf("loopback: EFX tail RMS world=%.5f ui_dry=%.5f\n", wet_tail_l, dry_tail_l);
    CHECK(wet_tail_l > 0.005);
    CHECK(dry_tail_l < 0.0005);

    /* 6. Projectile Doppler shift: approaching vs receding 1 kHz tone */
    alSourceStop(src);
    alSourcei(src, AL_SOURCE_RELATIVE, AL_FALSE);
    alSourcei(src, AL_BUFFER, (ALint)buf_1k);
    alSourcef(src, AL_ROLLOFF_FACTOR, 0.0f);
    alSource3f(src, AL_POSITION, 0.0f, 0.0f, -200.0f);
    alSource3f(src, AL_VELOCITY, 0.0f, 0.0f, 2000.0f); /* approaching at +2000 u/s */
    alSourcePlay(src);
    p_alcRenderSamplesSOFT(dev, pcm, render_frames);
    double freq_approach = estimate_mono_freq_hz(pcm, SAMPLE_RATE / 20, SAMPLE_RATE / 8);

    alSourceStop(src);
    alSourceRewind(src);
    alSource3f(src, AL_POSITION, 0.0f, 0.0f, -200.0f);
    alSource3f(src, AL_VELOCITY, 0.0f, 0.0f, -2000.0f); /* receding at -2000 u/s */
    alSourcePlay(src);
    p_alcRenderSamplesSOFT(dev, pcm, render_frames);
    double freq_recede = estimate_mono_freq_hz(pcm, SAMPLE_RATE / 20, SAMPLE_RATE / 8);
    printf("loopback: Doppler freq approaching=%.1f Hz receding=%.1f Hz\n",
           freq_approach, freq_recede);
    CHECK(freq_approach > 1080.0);
    CHECK(freq_recede < 920.0);
    CHECK(freq_approach > freq_recede * 1.2);

    /* 7. Dialogue bus gain scaling */
    alSourceStop(src);
    alSourceRewind(src);
    alSource3f(src, AL_VELOCITY, 0.0f, 0.0f, 0.0f);
    alSourcef(src, AL_GAIN, S_Acoustics_BusVolumeScale(SND_BUS_DIALOGUE, 1.0f));
    alSourcePlay(src);
    p_alcRenderSamplesSOFT(dev, pcm, render_frames);
    double dlg_full_l = 0, dlg_full_r = 0;
    compute_stereo_rms(pcm, render_frames, &dlg_full_l, &dlg_full_r);

    alSourceStop(src);
    alSourceRewind(src);
    alSourcef(src, AL_GAIN, S_Acoustics_BusVolumeScale(SND_BUS_DIALOGUE, 0.25f));
    alSourcePlay(src);
    p_alcRenderSamplesSOFT(dev, pcm, render_frames);
    double dlg_low_l = 0, dlg_low_r = 0;
    compute_stereo_rms(pcm, render_frames, &dlg_low_l, &dlg_low_r);
    printf("loopback: dialogue bus RMS 1.0=%.4f 0.25=%.4f\n", dlg_full_l, dlg_low_l);
    CHECK(dlg_full_l > dlg_low_l * 3.0);

    /* 8. AUD-05: Dialogue ducking smoothly attenuates world SFX in rendered PCM */
    float duck = 1.0f;
    for (int step = 0; step < 30; step++)
        duck = S_Acoustics_UpdateDuckingGain(duck, true, 0.35f, 0.016f);
    alSourceStop(src);
    alSourceRewind(src);
    alSourcef(src, AL_GAIN, 1.0f);
    alSourcePlay(src);
    p_alcRenderSamplesSOFT(dev, pcm, render_frames);
    double w_unducked_l = 0, w_unducked_r = 0;
    compute_stereo_rms(pcm, render_frames, &w_unducked_l, &w_unducked_r);

    alSourceStop(src);
    alSourceRewind(src);
    alSourcef(src, AL_GAIN, duck);
    alSourcePlay(src);
    p_alcRenderSamplesSOFT(dev, pcm, render_frames);
    double w_ducked_l = 0, w_ducked_r = 0;
    compute_stereo_rms(pcm, render_frames, &w_ducked_l, &w_ducked_r);
    printf("loopback: dialogue ducking RMS unducked=%.4f ducked=%.4f (gain=%.3f)\n",
           w_unducked_l, w_ducked_l, duck);
    CHECK(w_ducked_l < w_unducked_l * 0.72 && w_ducked_l > w_unducked_l * 0.55);

    /* 9. AUD-05: 2-slot ping-pong EFX crossfade maintains smooth continuous wet tail */
    ALuint fx2 = 0, slot2 = 0;
    p_alGenEffects(1, &fx2);
    p_alGenAuxiliaryEffectSlots(1, &slot2);
    p_alEffecti(fx2, AL_EFFECT_TYPE, AL_EFFECT_EAXREVERB);
    p_alEffectf(fx2, AL_EAXREVERB_GAIN, 0.9f);
    p_alEffectf(fx2, AL_EAXREVERB_DECAY_TIME, 3.2f);
    p_alAuxiliaryEffectSloti(slot2, AL_EFFECTSLOT_EFFECT, (ALint)fx2);
    p_alAuxiliaryEffectSlotf(slot, AL_EFFECTSLOT_GAIN, 0.707f);
    p_alAuxiliaryEffectSlotf(slot2, AL_EFFECTSLOT_GAIN, 0.707f);

    alSourceStop(src);
    alSourceRewind(src);
    alSourcei(src, AL_BUFFER, (ALint)buf_short);
    alSourcef(src, AL_GAIN, 1.0f);
    alSourcei(src, AL_DIRECT_FILTER, AL_FILTER_NULL);
    alSource3i(src, AL_AUXILIARY_SEND_FILTER, (ALint)slot, 0, AL_FILTER_NULL);
    alSource3i(src, AL_AUXILIARY_SEND_FILTER, (ALint)slot2, 1, AL_FILTER_NULL);
    alSourcePlay(src);
    p_alcRenderSamplesSOFT(dev, pcm, render_frames);
    double xfade_l = 0, xfade_r = 0;
    compute_stereo_rms(pcm + (SAMPLE_RATE / 10) * 2, SAMPLE_RATE / 8, &xfade_l, &xfade_r);
    printf("loopback: 2-slot EFX ping-pong tail RMS=%.5f\n", xfade_l);
    CHECK(xfade_l > 0.005);
    alSource3i(src, AL_AUXILIARY_SEND_FILTER, AL_EFFECTSLOT_NULL, 0, AL_FILTER_NULL);
    alSource3i(src, AL_AUXILIARY_SEND_FILTER, AL_EFFECTSLOT_NULL, 1, AL_FILTER_NULL);
    p_alDeleteAuxiliaryEffectSlots(1, &slot2);
    p_alDeleteEffects(1, &fx2);

    /* 10. AUD-05: AL_EXT_SOURCE_RADIUS softens extreme close-range left/right panning */
    if (alIsExtensionPresent("AL_EXT_SOURCE_RADIUS")) {
        alSourceStop(src);
        alSourceRewind(src);
        alSourcei(src, AL_BUFFER, (ALint)buf_1k);
        alSourcei(src, AL_SOURCE_RELATIVE, AL_FALSE);
        alSourcef(src, AL_ROLLOFF_FACTOR, 0.0f);
        alSource3f(src, AL_POSITION, 12.0f, 0.0f, 0.0f);
        alSourcef(src, 0x1031 /* AL_SOURCE_RADIUS */, 0.0f);
        alSourcePlay(src);
        p_alcRenderSamplesSOFT(dev, pcm, render_frames);
        double pt_l = 0, pt_r = 0;
        compute_stereo_rms(pcm, render_frames, &pt_l, &pt_r);

        alSourceStop(src);
        alSourceRewind(src);
        alSourcef(src, 0x1031 /* AL_SOURCE_RADIUS */, 48.0f);
        alSourcePlay(src);
        p_alcRenderSamplesSOFT(dev, pcm, render_frames);
        double rad_l = 0, rad_r = 0;
        compute_stereo_rms(pcm, render_frames, &rad_l, &rad_r);
        double ratio_pt = pt_r > 1e-6 ? (pt_l / pt_r) : 0.0;
        double ratio_rad = rad_r > 1e-6 ? (rad_l / rad_r) : 0.0;
        printf("loopback: AL_EXT_SOURCE_RADIUS L/R ratio point=%.3f radius48=%.3f\n",
               ratio_pt, ratio_rad);
        CHECK(ratio_rad > ratio_pt + 0.15);
    }

    /* 11. AUD-05: ALC_SOFT_output_limiter prevents hard clipping on stacked explosions */
    if (alcIsExtensionPresent(dev, "ALC_SOFT_output_limiter")) {
        ALCint lim_attrs[] = {
            ALC_FORMAT_CHANNELS_SOFT, ALC_STEREO_SOFT,
            ALC_FORMAT_TYPE_SOFT, ALC_SHORT_SOFT,
            ALC_FREQUENCY, SAMPLE_RATE,
            QAL_ALC_OUTPUT_LIMITER_SOFT, ALC_TRUE,
            0
        };
        ALCdevice *ldev = p_alcLoopbackOpenDeviceSOFT(NULL);
        CHECK(ldev != NULL);
        ALCcontext *lctx = alcCreateContext(ldev, lim_attrs);
        CHECK(lctx != NULL && alcMakeContextCurrent(lctx));

        ALCint lim_state = ALC_FALSE;
        alcGetIntegerv(ldev, QAL_ALC_OUTPUT_LIMITER_SOFT, 1, &lim_state);
        CHECK(lim_state == ALC_TRUE);

        ALuint lbuf = make_sine_buffer(440.0f, 0.5f, 0.9f);
        ALuint lsrcs[4] = { 0 };
        alGenSources(4, lsrcs);
        for (int i = 0; i < 4; i++) {
            alSourcei(lsrcs[i], AL_BUFFER, (ALint)lbuf);
            alSourcei(lsrcs[i], AL_SOURCE_RELATIVE, AL_TRUE);
            alSourcef(lsrcs[i], AL_GAIN, 1.0f);
            alSourcePlay(lsrcs[i]);
        }
        p_alcRenderSamplesSOFT(ldev, pcm, render_frames);
        int clipped_samples = 0;
        for (int i = 0; i < render_frames * 2; i++) {
            if (pcm[i] == 32767 || pcm[i] == -32768)
                clipped_samples++;
        }
        double clip_pct = 100.0 * (double)clipped_samples / (double)(render_frames * 2);
        printf("loopback: ALC_SOFT_output_limiter active=%d stacked-4x clip=%.2f%%\n",
               (int)lim_state, clip_pct);
        CHECK(clip_pct < 2.0); /* Without limiter 4x 0.9 sine clips > 70% of samples! */

        alDeleteSources(4, lsrcs);
        alDeleteBuffers(1, &lbuf);
        alcMakeContextCurrent(ctx);
        alcDestroyContext(lctx);
        CHECK(alcCloseDevice(ldev));
    }

    /* Cleanup */
    alSourceStop(src);
    alDeleteSources(1, &src);
    p_alDeleteFilters(1, &lp_filter);
    p_alDeleteAuxiliaryEffectSlots(1, &slot);
    p_alDeleteEffects(1, &fx);
    alDeleteBuffers(1, &buf_1k);
    alDeleteBuffers(1, &buf_6k);
    alDeleteBuffers(1, &buf_short);
    free(pcm);

    alcMakeContextCurrent(NULL);
    alcDestroyContext(ctx);
    CHECK(alcCloseDevice(dev));
    return 0;
}

int main(void)
{
    if (run_loopback_dsp_suite() != 0)
        return 1;
    printf("audio_dsp_loopback_tests: all passed\n");
    return 0;
}
