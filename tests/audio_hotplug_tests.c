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

#include "client/sound/qal_hotplug.h"
#include "client/sound/acoustics.h"
#include "client/sound/audio_zones.h"
#include "client/sound/budget.h"
#include "client/sound/stream_async.h"
#include "client/sound/subtitles.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        return 1; \
    } \
} while (0)

#define CHECK_NEAR(a, b, eps) CHECK(fabsf((a) - (b)) <= (eps))

static int test_device_list_parsing(void)
{
    const char *names[8];

    CHECK(QAL_ParseDeviceList(NULL, names, 8) == 0);
    CHECK(QAL_ParseDeviceList("", names, 8) == 0);

    static const char multi[] =
        "OpenAL Soft on Speakers (Realtek)\0"
        "OpenAL Soft on Headphones (USB DAC)\0"
        "OpenAL Soft on Speakers (Realtek)\0"
        "OpenAL Soft on HDMI Audio\0";

    size_t count = QAL_ParseDeviceList(multi, names, 8);
    CHECK(count == 3);
    CHECK(strcmp(names[0], "OpenAL Soft on Speakers (Realtek)") == 0);
    CHECK(strcmp(names[1], "OpenAL Soft on Headphones (USB DAC)") == 0);
    CHECK(strcmp(names[2], "OpenAL Soft on HDMI Audio") == 0);

    /* Respect capacity limit */
    CHECK(QAL_ParseDeviceList(multi, names, 2) == 2);

    /* Containment checks */
    CHECK(QAL_DeviceListContains(multi, "OpenAL Soft on Headphones (USB DAC)"));
    CHECK(!QAL_DeviceListContains(multi, "OpenAL Soft on Missing Headset"));
    CHECK(!QAL_DeviceListContains(multi, ""));
    CHECK(!QAL_DeviceListContains(NULL, "OpenAL Soft on HDMI Audio"));
    return 0;
}

static int test_device_display_name_formatting(void)
{
    char buf[64];

    QAL_FormatDeviceDisplayName(NULL, buf, sizeof(buf), 32);
    CHECK(strcmp(buf, "System Default") == 0);

    QAL_FormatDeviceDisplayName("", buf, sizeof(buf), 32);
    CHECK(strcmp(buf, "System Default") == 0);

    QAL_FormatDeviceDisplayName("OpenAL Soft on Headphones (USB)", buf, sizeof(buf), 32);
    CHECK(strcmp(buf, "Headphones (USB)") == 0);

    /* Control chars stripped and truncation ellipsis applied */
    QAL_FormatDeviceDisplayName("OpenAL Soft on Very Long Studio Monitor Audio Interface\r\n", buf, sizeof(buf), 20);
    CHECK(strlen(buf) == 20);
    CHECK(strcmp(buf + 17, "...") == 0);
    CHECK(strncmp(buf, "Very Long Studio ", 17) == 0);

    /* Prefix-only string falls back cleanly */
    QAL_FormatDeviceDisplayName("OpenAL Soft on ", buf, sizeof(buf), 32);
    CHECK(strcmp(buf, "OpenAL Soft on") == 0);
    return 0;
}

static int test_hrtf_attribs_and_status(void)
{
    int attribs[4];

    /* No extension -> empty list */
    memset(attribs, 0x7f, sizeof(attribs));
    CHECK(QAL_BuildHrtfAttribs(2, false, attribs, 4) == 0);
    CHECK(attribs[0] == 0);

    /* 0 = Off */
    CHECK(QAL_BuildHrtfAttribs(0, true, attribs, 4) == 2);
    CHECK(attribs[0] == QAL_ALC_HRTF_SOFT);
    CHECK(attribs[1] == QAL_ALC_FALSE);
    CHECK(attribs[2] == 0);

    /* 1 = Auto */
    CHECK(QAL_BuildHrtfAttribs(1, true, attribs, 4) == 2);
    CHECK(attribs[0] == QAL_ALC_HRTF_SOFT);
    CHECK(attribs[1] == QAL_ALC_DONT_CARE_SOFT);
    CHECK(attribs[2] == 0);

    /* 2 = Force Headphones */
    CHECK(QAL_BuildHrtfAttribs(2, true, attribs, 4) == 2);
    CHECK(attribs[0] == QAL_ALC_HRTF_SOFT);
    CHECK(attribs[1] == QAL_ALC_TRUE);
    CHECK(attribs[2] == 0);

    CHECK(strcmp(QAL_HrtfStatusToString(QAL_ALC_HRTF_DISABLED_SOFT), "disabled") == 0);
    CHECK(strcmp(QAL_HrtfStatusToString(QAL_ALC_HRTF_ENABLED_SOFT), "enabled") == 0);
    CHECK(strcmp(QAL_HrtfStatusToString(QAL_ALC_HRTF_HEADPHONES_DETECTED), "enabled (headphones detected)") == 0);
    CHECK(strcmp(QAL_HrtfStatusToString(9999), "unknown") == 0);
    return 0;
}

static int test_hotplug_state_machine(void)
{
    static const char devs_both[] =
        "OpenAL Soft on Speakers\0"
        "OpenAL Soft on USB Headset\0";
    static const char devs_speakers_only[] =
        "OpenAL Soft on Speakers\0";

    qal_hotplug_state_t st;
    QAL_HotplugInitState(&st);

    /* 1. Following system default: OS default device changes -> seamless reopen default */
    qal_hotplug_input_t in = {
        .events = QAL_EV_DEFAULT_CHANGED,
        .device_connected = true,
        .has_reopen_ext = true,
        .has_reset_ext = true,
        .configured_device = "",
        .available_devices = devs_both,
        .now_ms = 1000,
    };
    qal_hotplug_action_t act = QAL_EvaluateHotplug(&st, &in);
    CHECK(act == QAL_ACTION_REOPEN_DEFAULT);
    QAL_NoteReopenResult(&st, act, true, false, 1000);
    CHECK(!st.fallback_to_default);
    CHECK(!st.disconnected);

    /* 2. User selects explicit USB Headset -> reopen configured */
    in.events = QAL_EV_USER_REOPEN;
    in.configured_device = "OpenAL Soft on USB Headset";
    in.now_ms = 2000;
    act = QAL_EvaluateHotplug(&st, &in);
    CHECK(act == QAL_ACTION_REOPEN_CONFIGURED);
    QAL_NoteReopenResult(&st, act, true, true, 2000);
    CHECK(!st.fallback_to_default);

    /* 3. OS default changes while explicit USB Headset is active -> ignore! */
    in.events = QAL_EV_DEFAULT_CHANGED;
    in.now_ms = 2500;
    CHECK(QAL_EvaluateHotplug(&st, &in) == QAL_ACTION_NONE);

    /* 4. USB Headset unplugged -> ALC_CONNECTED == false & headset gone -> fallback to default */
    in.events = QAL_EV_DEVICE_REMOVED;
    in.device_connected = false;
    in.available_devices = devs_speakers_only;
    in.now_ms = 3000;
    act = QAL_EvaluateHotplug(&st, &in);
    CHECK(act == QAL_ACTION_REOPEN_DEFAULT);
    QAL_NoteReopenResult(&st, act, true, true, 3000);
    CHECK(st.fallback_to_default);
    CHECK(!st.disconnected);

    /* 5. While fallen back to default, OS default changes -> follow new default */
    in.events = QAL_EV_DEFAULT_CHANGED;
    in.device_connected = true;
    in.now_ms = 3500;
    act = QAL_EvaluateHotplug(&st, &in);
    CHECK(act == QAL_ACTION_REOPEN_DEFAULT);
    QAL_NoteReopenResult(&st, act, true, true, 3500);
    CHECK(st.fallback_to_default);

    /* 6. USB Headset plugged back in -> auto-restore preferred configured device! */
    in.events = QAL_EV_DEVICE_ADDED;
    in.available_devices = devs_both;
    in.now_ms = 4000;
    act = QAL_EvaluateHotplug(&st, &in);
    CHECK(act == QAL_ACTION_REOPEN_CONFIGURED);
    QAL_NoteReopenResult(&st, act, true, true, 4000);
    CHECK(!st.fallback_to_default);

    /* 7. User toggles HRTF -> in-place reset when alcResetDeviceSOFT exists */
    in.events = QAL_EV_USER_RESET_HRTF;
    in.now_ms = 4500;
    CHECK(QAL_EvaluateHotplug(&st, &in) == QAL_ACTION_RESET_DEVICE);

    /* Without alcResetDeviceSOFT -> falls back to reopen; without either -> restart */
    in.has_reset_ext = false;
    CHECK(QAL_EvaluateHotplug(&st, &in) == QAL_ACTION_REOPEN_CONFIGURED);
    in.has_reopen_ext = false;
    CHECK(QAL_EvaluateHotplug(&st, &in) == QAL_ACTION_NEED_RESTART);

    /* 8. Total disconnect failure backoff: avoid tight spin, wake early on DEVICE_ADDED */
    in.has_reopen_ext = true;
    in.has_reset_ext = true;
    in.events = QAL_EV_NONE;
    in.device_connected = false;
    in.available_devices = "";
    in.now_ms = 5000;
    act = QAL_EvaluateHotplug(&st, &in);
    CHECK(act == QAL_ACTION_REOPEN_DEFAULT);
    QAL_NoteReopenResult(&st, act, false, true, 5000);
    CHECK(st.disconnected);

    /* Inside 1000 ms backoff -> suppressed */
    in.now_ms = 5500;
    CHECK(QAL_EvaluateHotplug(&st, &in) == QAL_ACTION_NONE);

    /* Fresh DEVICE_ADDED bypasses backoff immediately */
    in.events = QAL_EV_DEVICE_ADDED;
    in.available_devices = devs_both;
    in.now_ms = 5600;
    CHECK(QAL_EvaluateHotplug(&st, &in) == QAL_ACTION_REOPEN_CONFIGURED);

    /* After backoff expires even with no event -> retries cleanly */
    in.events = QAL_EV_NONE;
    in.available_devices = "";
    in.now_ms = 6000;
    CHECK(QAL_EvaluateHotplug(&st, &in) == QAL_ACTION_REOPEN_DEFAULT);
    return 0;
}

static int test_bmodel_sound_origin(void)
{
    const float ent_org[3] = { 100.0f, 200.0f, 0.0f };
    const float mins[3]    = { -64.0f, -16.0f, 0.0f };
    const float maxs[3]    = {  64.0f,  16.0f, 128.0f };
    float out[3];

    /* Classic midpoint (s_bsp_soundpos = 0) ignores listener position */
    const float listener_outside[3] = { 160.0f, 250.0f, 30.0f };
    S_ComputeBModelSoundOrigin(ent_org, mins, maxs, listener_outside, false, out);
    CHECK_NEAR(out[0], 100.0f, 0.001f);
    CHECK_NEAR(out[1], 200.0f, 0.001f);
    CHECK_NEAR(out[2],  64.0f, 0.001f);

    /* Nearest-point (s_bsp_soundpos = 1) clamps to nearest surface of world AABB [36..164, 184..216, 0..128] */
    S_ComputeBModelSoundOrigin(ent_org, mins, maxs, listener_outside, true, out);
    CHECK_NEAR(out[0], 160.0f, 0.001f);
    CHECK_NEAR(out[1], 216.0f, 0.001f);
    CHECK_NEAR(out[2],  30.0f, 0.001f);

    /* Listener inside AABB -> exact listener position (0 distance) */
    const float listener_inside[3] = { 112.0f, 196.0f, 48.0f };
    S_ComputeBModelSoundOrigin(ent_org, mins, maxs, listener_inside, true, out);
    CHECK_NEAR(out[0], 112.0f, 0.001f);
    CHECK_NEAR(out[1], 196.0f, 0.001f);
    CHECK_NEAR(out[2],  48.0f, 0.001f);

    /* Inverted bounds handled cleanly without swapping error */
    S_ComputeBModelSoundOrigin(ent_org, maxs, mins, listener_outside, true, out);
    CHECK_NEAR(out[0], 160.0f, 0.001f);
    CHECK_NEAR(out[1], 216.0f, 0.001f);
    CHECK_NEAR(out[2],  30.0f, 0.001f);
    return 0;
}

static int test_music_title_and_toast_alpha(void)
{
    char out[128];

    S_FormatMusicDisplayTitle("Sonic Mayhem", "Quad Machine", "music/track02.ogg", out, sizeof(out));
    CHECK(strcmp(out, "Sonic Mayhem - Quad Machine") == 0);

    S_FormatMusicDisplayTitle("Unknown Artist", "Track02", "music/track02.ogg", out, sizeof(out));
    CHECK(strcmp(out, "Track 02") == 0);

    S_FormatMusicDisplayTitle(NULL, "Descent Into Cerberon", "music/track09.flac", out, sizeof(out));
    CHECK(strcmp(out, "Descent Into Cerberon") == 0);

    S_FormatMusicDisplayTitle(NULL, NULL, "C:\\Games\\Quake2\\baseq2\\music\\track02.ogg", out, sizeof(out));
    CHECK(strcmp(out, "Track 02") == 0);

    S_FormatMusicDisplayTitle(NULL, NULL, "music/barsong_intro.opus", out, sizeof(out));
    CHECK(strcmp(out, "barsong intro") == 0);

    /* Toast alpha curves */
    CHECK_NEAR(S_ComputeToastAlpha(0, 1500, 1000, 4500), 0.0f, 0.001f);
    CHECK_NEAR(S_ComputeToastAlpha(2, 99999, 1000, 4500), 1.0f, 0.001f);
    CHECK_NEAR(S_ComputeToastAlpha(1, 1000, 1000, 4500), 0.0f, 0.001f);
    CHECK_NEAR(S_ComputeToastAlpha(1, 1125, 1000, 4500), 0.5f, 0.02f);
    CHECK_NEAR(S_ComputeToastAlpha(1, 2000, 1000, 4500), 1.0f, 0.001f);
    CHECK_NEAR(S_ComputeToastAlpha(1, 5125, 1000, 4500), 0.5f, 0.02f);
    CHECK_NEAR(S_ComputeToastAlpha(1, 5500, 1000, 4500), 0.0f, 0.001f);
    return 0;
}

static int test_resampler_and_dma_pcm(void)
{
    /* #93: OpenAL Soft AL_SOFT_source_resampler name/index resolution */
    const char *names[] = { "Point", "Linear", "Cubic Spline", "Fast BSinc12", "BSinc24" };
    CHECK(QAL_ResolveResamplerIndex("default", names, 5, 1) == 1);
    CHECK(QAL_ResolveResamplerIndex("", names, 5, 1) == 1);
    CHECK(QAL_ResolveResamplerIndex("point", names, 5, 1) == 0);
    CHECK(QAL_ResolveResamplerIndex("LINEAR", names, 5, 1) == 1);
    CHECK(QAL_ResolveResamplerIndex("cubic", names, 5, 1) == 2);
    CHECK(QAL_ResolveResamplerIndex("bsinc24", names, 5, 1) == 4);
    CHECK(QAL_ResolveResamplerIndex("3", names, 5, 1) == 3);
    CHECK(QAL_ResolveResamplerIndex("99", names, 5, 1) == 1);
    CHECK(QAL_ResolveResamplerIndex("nonexistent", names, 5, 1) == 1);
    CHECK(QAL_ResolveResamplerIndex("point", NULL, 0, 0) == 0);

    /* #93: DMA 2x upsampling (fracstep = 128 -> 0.5 source samples/output sample) */
    uint8_t src8[3] = { 0, 100, 200 };
    uint8_t dst8_lin[5] = { 0 };
    uint8_t dst8_pt[5] = { 0 };
    DMA_ResamplePCM(src8, 3, 1, 1, dst8_lin, 5, 128, true);
    DMA_ResamplePCM(src8, 3, 1, 1, dst8_pt, 5, 128, false);
    CHECK(dst8_lin[0] == 0 && dst8_lin[1] == 50 && dst8_lin[2] == 100 && dst8_lin[3] == 150 && dst8_lin[4] == 200);
    CHECK(dst8_pt[0] == 0 && dst8_pt[1] == 0 && dst8_pt[2] == 100 && dst8_pt[3] == 100 && dst8_pt[4] == 200);

    int16_t src16[4] = { 0, -1000, 1000, 1000 }; /* 2 stereo frames: (0,-1000) -> (1000,1000) */
    int16_t dst16_lin[6] = { 0 };
    DMA_ResamplePCM(src16, 2, 2, 2, dst16_lin, 3, 128, true);
    CHECK(dst16_lin[0] == 0 && dst16_lin[1] == -1000);
    CHECK(dst16_lin[2] == 500 && dst16_lin[3] == 0);
    CHECK(dst16_lin[4] == 1000 && dst16_lin[5] == 1000);
    return 0;
}

static int test_speaker_modes_and_named_hrtf(void)
{
    CHECK(QAL_ParseOutputMode(NULL) == QAL_OUT_AUTO);
    CHECK(QAL_ParseOutputMode("auto") == QAL_OUT_AUTO);
    CHECK(QAL_ParseOutputMode("headphones") == QAL_OUT_HEADPHONES);
    CHECK(QAL_ParseOutputMode("stereo") == QAL_OUT_SPEAKERS);
    CHECK(QAL_ParseOutputMode("speakers") == QAL_OUT_SPEAKERS);
    CHECK(QAL_ParseOutputMode("quad") == QAL_OUT_QUAD);
    CHECK(QAL_ParseOutputMode("5.1") == QAL_OUT_5POINT1);
    CHECK(QAL_ParseOutputMode("6.1") == QAL_OUT_6POINT1);
    CHECK(QAL_ParseOutputMode("7.1") == QAL_OUT_7POINT1);
    CHECK(QAL_ParseOutputMode("nonsense") == QAL_OUT_AUTO);

    CHECK(strcmp(QAL_OutputModeToString(QAL_OUT_5POINT1), "5.1") == 0);
    CHECK(strcmp(QAL_OutputModeAlcEnumToString(QAL_ALC_STEREO_HRTF_SOFT), "headphones (HRTF)") == 0);
    CHECK(strcmp(QAL_OutputModeAlcEnumToString(QAL_ALC_SURROUND_7_1_SOFT), "7.1 surround") == 0);

    const char *hrtfs[] = { "Built-In HRTF", "Default 48000", "KEMAR Diffuse" };
    CHECK(QAL_ResolveHrtfSpecifierIndex("", hrtfs, 3) == -1);
    CHECK(QAL_ResolveHrtfSpecifierIndex("default", hrtfs, 3) == -1);
    CHECK(QAL_ResolveHrtfSpecifierIndex("2", hrtfs, 3) == 2);
    CHECK(QAL_ResolveHrtfSpecifierIndex("kemar", hrtfs, 3) == 2);
    CHECK(QAL_ResolveHrtfSpecifierIndex("Built-In HRTF", hrtfs, 3) == 0);
    CHECK(QAL_ResolveHrtfSpecifierIndex("99", hrtfs, 3) == -1);

    int attribs[16];
    /* Headphones mode with explicit HRTF index */
    size_t n = QAL_BuildDeviceAttribs(1, true, 2, QAL_OUT_HEADPHONES, true, attribs, 16);
    CHECK(n == 6);
    CHECK(attribs[0] == QAL_ALC_HRTF_SOFT && attribs[1] == QAL_ALC_TRUE);
    CHECK(attribs[2] == QAL_ALC_HRTF_ID_SOFT && attribs[3] == 2);
    CHECK(attribs[4] == QAL_ALC_OUTPUT_MODE_SOFT && attribs[5] == QAL_ALC_STEREO_HRTF_SOFT);
    CHECK(attribs[6] == 0);

    /* Surround 5.1 disables HRTF even if mode is auto */
    n = QAL_BuildDeviceAttribs(1, true, -1, QAL_OUT_5POINT1, true, attribs, 16);
    CHECK(n == 4);
    CHECK(attribs[0] == QAL_ALC_HRTF_SOFT && attribs[1] == QAL_ALC_FALSE);
    CHECK(attribs[2] == QAL_ALC_OUTPUT_MODE_SOFT && attribs[3] == QAL_ALC_SURROUND_5_1_SOFT);
    CHECK(attribs[4] == 0);
    return 0;
}

static int test_acoustics_occlusion_and_buses(void)
{
    /* Surface escape bias must stay strictly <= 4 units toward listener */
    const float src[3] = { 100.0f, 0.0f, 0.0f };
    const float listener[3] = { 0.0f, 0.0f, 0.0f };
    float escaped[3];
    S_Acoustics_SurfaceEscapeOrigin(src, listener, 12.0f, escaped);
    CHECK_NEAR(escaped[0], 96.0f, 0.001f);
    CHECK_NEAR(escaped[1], 0.0f, 0.001f);
    CHECK_NEAR(escaped[2], 0.0f, 0.001f);

    /* Close source (< 96u) uses 1 ray; far source uses 5 perpendicular fan rays */
    const float near_src[3] = { 80.0f, 0.0f, 0.0f };
    const float far_src[3] = { 300.0f, 0.0f, 0.0f };
    float fan[5][3];
    CHECK(S_Acoustics_BuildProbeFan(near_src, listener, fan) == 1);
    CHECK(S_Acoustics_BuildProbeFan(far_src, listener, fan) == 5);
    /* Fan offsets must lie in Y/Z plane perpendicular to X axis */
    CHECK_NEAR(fan[1][0], fan[0][0], 0.001f);
    CHECK(fabsf(fan[1][1]) > 5.0f || fabsf(fan[1][2]) > 5.0f);

    /* Occlusion from hits: 0 blocked -> 0, center blocked -> >= 0.55, liquid adds penalty */
    CHECK_NEAR(S_Acoustics_OcclusionFromHits(0, 5, false, 0.0f), 0.0f, 0.001f);
    CHECK(S_Acoustics_OcclusionFromHits(1, 5, true, 0.0f) >= S_OCC_CENTER_BLOCKED_MIN - 0.001f);
    CHECK(S_Acoustics_OcclusionFromHits(5, 5, true, 0.0f) >= 0.99f);
    CHECK(S_Acoustics_OcclusionFromHits(0, 5, false, 0.35f) >= 0.34f);

    /* Strength + smoothing */
    CHECK_NEAR(S_Acoustics_ApplyStrength(0.5f, 1.5f, 1.0f), 0.75f, 0.001f);
    CHECK_NEAR(S_Acoustics_ApplyStrength(0.9f, 2.0f, 1.0f), 1.0f, 0.001f);
    float sm = S_Acoustics_SmoothOcclusion(0.0f, 1.0f, 0.05f);
    CHECK(sm > 0.1f && sm < 0.95f);

    /* Strict UI dry-bus isolation even underwater + occluded + reverb enabled */
    s_acoustic_filter_t f_ui;
    S_Acoustics_ComputeFilter(1.0f, 0.4f, 0.2f, 0.9f, 0.5f, 1.0f, true, 0.15f,
                              SND_BUS_UI_DRY, true, &f_ui);
    CHECK(f_ui.bypass_direct_filter);
    CHECK(f_ui.bypass_reverb_send);
    CHECK_NEAR(f_ui.direct_gain, 1.0f, 0.001f);
    CHECK_NEAR(f_ui.direct_hf, 1.0f, 0.001f);
    CHECK_NEAR(f_ui.wet_gain, 0.0f, 0.001f);

    /* Occluded world sound attenuates direct HF significantly */
    s_acoustic_filter_t f_world;
    S_Acoustics_ComputeFilter(1.0f, 1.0f, 1.0f, 0.5f, 0.8f, 0.5f, false, 1.0f,
                              SND_BUS_WORLD, true, &f_world);
    CHECK(!f_world.bypass_direct_filter);
    CHECK(!f_world.bypass_reverb_send);
    CHECK(f_world.direct_hf <= 0.15f);
    CHECK(f_world.direct_gain <= 0.35f);

    /* Bus classification & dialogue volume scaling */
    CHECK(S_Acoustics_ClassifyBus("misc/menu1.wav", 1, 1, 0, true, false, false) == SND_BUS_UI_DRY);
    CHECK(S_Acoustics_ClassifyBus("custom/click.wav", 1, 1, 0, true, true, false) == SND_BUS_UI_DRY);
    CHECK(S_Acoustics_ClassifyBus("weapons/rocklf1a.wav", 2, 1, 0, false, true, false) == SND_BUS_WORLD);
    CHECK(S_Acoustics_ClassifyBus("speech/briefing01.wav", 2, 1, 0, false, false, false) == SND_BUS_DIALOGUE);
    CHECK(S_Acoustics_ClassifyBus("custom/npc_line.wav", 2, 1, 0, false, false, true) == SND_BUS_DIALOGUE);
    CHECK(S_Acoustics_ClassifyBus("weapons/rocklf1a.wav", 2, 1, 0, false, false, false) == SND_BUS_WORLD);
    CHECK_NEAR(S_Acoustics_BusVolumeScale(SND_BUS_WORLD, 0.25f), 1.0f, 0.001f);
    CHECK_NEAR(S_Acoustics_BusVolumeScale(SND_BUS_UI_DRY, 0.25f), 1.0f, 0.001f);
    CHECK_NEAR(S_Acoustics_BusVolumeScale(SND_BUS_DIALOGUE, 0.25f), 0.25f, 0.001f);
    return 0;
}

static int test_audio_zones_binary_eval_and_audit(void)
{
    azb_zone_set_t set;
    memset(&set, 0, sizeof(set));
    set.version = AZB_VERSION_CURRENT;
    set.num_zones = 2;
    set.zones = calloc(2, sizeof(azb_zone_t));
    CHECK(set.zones != NULL);

    /* Zone 0: stone room [0..512, 0..512, 0..256] with portal to Zone 1 at x=512 */
    azb_zone_t *z0 = &set.zones[0];
    z0->mins[0] = 0;   z0->mins[1] = 0;   z0->mins[2] = 0;
    z0->maxs[0] = 512; z0->maxs[1] = 512; z0->maxs[2] = 256;
    z0->preset = AZB_PRESET_STONE_ROOM;
    z0->reverb_gain = 0.7f;
    z0->occlusion_multiplier = 1.0f;
    z0->direct_lf = 1.0f; z0->direct_hf = 0.95f;
    z0->wet_lf = 0.9f;    z0->wet_hf = 0.7f;
    z0->transition_ms = 500;
    z0->priority = 10;
    z0->material_class = AZB_MAT_STONE;
    z0->flags = AZB_FLAG_GENERATED;
    snprintf(z0->name, sizeof(z0->name), "stone_chamber");
    z0->num_portals = 1;
    z0->portals[0].target_zone = 1;
    z0->portals[0].mins[0] = 504; z0->portals[0].mins[1] = 192; z0->portals[0].mins[2] = 0;
    z0->portals[0].maxs[0] = 520; z0->portals[0].maxs[1] = 320; z0->portals[0].maxs[2] = 128;
    z0->portals[0].openness = 0.9f;
    z0->portals[0].blend_distance = 192.0f;
    z0->portals[0].min_blend = 0.02f;
    z0->portals[0].max_blend = 0.45f;
    z0->portals[0].blend_curve = AZB_CURVE_SMOOTH;

    /* Zone 1: outdoor courtyard [512..1024, 0..512, 0..512] with reciprocal portal */
    azb_zone_t *z1 = &set.zones[1];
    z1->mins[0] = 512;  z1->mins[1] = 0;   z1->mins[2] = 0;
    z1->maxs[0] = 1024; z1->maxs[1] = 512; z1->maxs[2] = 512;
    z1->preset = AZB_PRESET_OUTDOORS;
    z1->reverb_gain = 0.3f;
    z1->occlusion_multiplier = 0.8f;
    z1->direct_lf = 1.0f; z1->direct_hf = 1.0f;
    z1->wet_lf = 0.5f;    z1->wet_hf = 0.4f;
    z1->transition_ms = 650;
    z1->priority = 10;
    z1->material_class = AZB_MAT_SKY;
    z1->flags = AZB_FLAG_GENERATED | AZB_FLAG_OUTDOOR;
    snprintf(z1->name, sizeof(z1->name), "courtyard");
    z1->num_portals = 1;
    z1->portals[0].target_zone = 0;
    z1->portals[0].mins[0] = 504; z1->portals[0].mins[1] = 192; z1->portals[0].mins[2] = 0;
    z1->portals[0].maxs[0] = 520; z1->portals[0].maxs[1] = 320; z1->portals[0].maxs[2] = 128;
    z1->portals[0].openness = 0.9f;
    z1->portals[0].blend_distance = 192.0f;
    z1->portals[0].min_blend = 0.02f;
    z1->portals[0].max_blend = 0.45f;
    z1->portals[0].blend_curve = AZB_CURVE_SMOOTH;

    /* Serialize -> Parse round-trip */
    uint8_t *blob = NULL;
    size_t blob_len = 0;
    CHECK(AZB_SerializeBinary(&set, &blob, &blob_len));
    CHECK(blob != NULL && blob_len > 32);

    azb_zone_set_t parsed;
    char err[128] = { 0 };
    CHECK(AZB_ParseBinary(blob, blob_len, &parsed, err, sizeof(err)));
    CHECK(parsed.version == AZB_VERSION_CURRENT);
    CHECK(parsed.num_zones == 2);
    CHECK(strcmp(parsed.zones[0].name, "stone_chamber") == 0);
    CHECK(strcmp(parsed.zones[1].name, "courtyard") == 0);
    CHECK(parsed.zones[0].num_portals == 1);

    /* Evaluate deep inside Zone 0 -> zero portal blend */
    azb_eval_result_t ev;
    const float p_deep[3] = { 64.0f, 256.0f, 64.0f };
    CHECK(AZB_Evaluate(&parsed, p_deep, &ev));
    CHECK(ev.primary == &parsed.zones[0]);
    CHECK(ev.primary_preset == AZB_PRESET_STONE_ROOM);
    CHECK_NEAR(ev.portal_blend, 0.0f, 0.001f);

    /* Evaluate right next to portal -> active blend toward Zone 1 */
    const float p_portal[3] = { 496.0f, 256.0f, 64.0f };
    CHECK(AZB_Evaluate(&parsed, p_portal, &ev));
    CHECK(ev.primary == &parsed.zones[0]);
    CHECK(ev.portal_target == &parsed.zones[1]);
    CHECK(ev.portal_blend > 0.25f && ev.portal_blend <= 0.45f);
    CHECK(ev.reverb_gain < 0.7f && ev.reverb_gain > 0.3f);

    /* Audit must report reciprocal portals & high coverage */
    azb_audit_report_t rep;
    AZB_Audit(&parsed, 1000, &rep);
    CHECK(rep.num_zones == 2);
    CHECK(rep.total_portals == 2);
    CHECK(rep.non_reciprocal_portals == 0);
    CHECK(rep.coverage_ratio > 0.4f);

    /* Malformed binary rejections: bad magic, truncated, trailing byte, bad version */
    azb_zone_set_t bad;
    uint8_t *corrupt = malloc(blob_len + 1);
    CHECK(corrupt != NULL);
    memcpy(corrupt, blob, blob_len);
    corrupt[0] = 'X';
    CHECK(!AZB_ParseBinary(corrupt, blob_len, &bad, err, sizeof(err)));
    memcpy(corrupt, blob, blob_len);
    CHECK(!AZB_ParseBinary(corrupt, blob_len - 5, &bad, err, sizeof(err)));
    corrupt[blob_len] = 0xAA;
    CHECK(!AZB_ParseBinary(corrupt, blob_len + 1, &bad, err, sizeof(err)));
    memcpy(corrupt, blob, blob_len);
    corrupt[4] = 99; /* invalid version */
    CHECK(!AZB_ParseBinary(corrupt, blob_len, &bad, err, sizeof(err)));

    free(corrupt);
    free(blob);
    AZB_FreeSet(&parsed);
    AZB_FreeSet(&set);
    return 0;
}

static int test_loop_mixing(void)
{
    enum { CAPACITY = 512 };
    s_loop_mix_t mixes[CAPACITY];
    int slots[CAPACITY] = { 0 };
    int count = 0;
    const float left[3] = { -100, 0, 4 };
    const float right[3] = { 100, 10, 8 };

    /* A quiet first emitter still determines playback order and attenuation. */
    S_AccumulateLoopMix(mixes, slots, CAPACITY, &count, 7, 10, 0.5f, 0.1f, 0, 0, left);
    S_AccumulateLoopMix(mixes, slots, CAPACITY, &count, 3, 20, 1, 0, 1, 1, NULL);
    S_AccumulateLoopMix(mixes, slots, CAPACITY, &count, 7, 30, 1, 0, 0.25f, 0, left);
    S_AccumulateLoopMix(mixes, slots, CAPACITY, &count, 7, 40, 1, 0, 0, 0.75f, right);
    CHECK(count == 2 && mixes[0].sound == 7 && mixes[1].sound == 3);
    CHECK(mixes[0].volume == 0.5f && mixes[0].dist_mult == 0.1f);
    CHECK(mixes[0].left == 0.25f && mixes[0].right == 0.75f);
    CHECK(mixes[0].weight == 1 && mixes[0].weighted_origin[0] == 50);
    CHECK(mixes[0].weighted_origin[1] == 7.5f && mixes[0].weighted_origin[2] == 7);
    CHECK(mixes[1].weight == 0 && mixes[1].left == 1 && mixes[1].right == 1);

    /* Reuse the table with shuffled IDs, including stale slots and bad indices. */
    count = 0;
    S_AccumulateLoopMix(mixes, slots, CAPACITY, &count, -1, 0, 1, 0, 1, 1, NULL);
    S_AccumulateLoopMix(mixes, slots, CAPACITY, &count, 0, 0, 1, 0, 1, 1, NULL);
    S_AccumulateLoopMix(mixes, slots, CAPACITY, &count, CAPACITY, 0, 1, 0, 1, 1, NULL);
    CHECK(count == 0);
    for (int i = CAPACITY - 1; i > 0; i--)
        S_AccumulateLoopMix(mixes, slots, CAPACITY, &count, i, i, 1, 0, 1, 1, NULL);
    CHECK(count == CAPACITY - 1);
    for (int i = 0; i < count; i++) {
        CHECK(mixes[i].sound == CAPACITY - 1 - i);
        CHECK(mixes[i].left == 1 && mixes[i].right == 1 && mixes[i].weight == 0);
    }

    count = 0;
    for (int i = 0; i < 512; i++)
        S_AccumulateLoopMix(mixes, slots, CAPACITY, &count, 3, i, 1, 0, 0.25f, 0.5f, NULL);
    CHECK(count == 1 && mixes[0].left == 128 && mixes[0].right == 256);
    return 0;
}

static int test_ambient_cache_recovery(void)
{
    /* The loop is idle at map load and gets discarded before its first
     * audible frame. A one-shot still owns slot 2, and slot 3 is idle. */
    const size_t target = 1000;
    s_budget_item_t sounds[] = {
        { .slot_index = 1, .bytes = 300, .last_used_seq = 1 },
        { .slot_index = 2, .bytes = 700, .last_used_seq = 2, .in_use = true },
        { .slot_index = 3, .bytes = 200, .last_used_seq = 3 },
    };
    int evict[3];
    size_t freed;
    CHECK(S_AudioBudget_SelectEvictions(sounds, 3, target, false, evict, 3, &freed) == 1);
    CHECK(evict[0] == 1 && freed == 300);

    s_loop_reload_t request = { 0 };
    S_AudioBudget_RequestLoop(&request, -1, 16, 1);
    S_AudioBudget_RequestLoop(&request, 1, 0, 1);
    S_AudioBudget_RequestLoop(&request, 1, freed, 0);
    S_AudioBudget_RequestLoop(&request, 1, freed, -0.01f);
    S_AudioBudget_RequestLoop(&request, 1, freed, NAN);
    CHECK(request.bytes == 0);

    /* Out-of-range contributors don't hide a later audible one. Neither
     * an oversized sound nor hundreds of duplicates can monopolize reads. */
    S_AudioBudget_RequestLoop(&request, 4, 1200, 1);
    for (int i = 0; i < 512; i++)
        S_AudioBudget_RequestLoop(&request, 1, freed, 0.01f);
    S_AudioBudget_RequestLoop(&request, 5, 300, 1);
    CHECK(request.slot_index == 1 && request.bytes == 300);
    CHECK(!S_AudioBudget_LoopFits(request.bytes, 900, target));
    CHECK(S_AudioBudget_LoopFits(request.bytes, 700, target));
    CHECK(!S_AudioBudget_LoopFits(request.bytes, 701, target));
    CHECK(!S_AudioBudget_LoopFits(request.bytes, 1200, target));
    CHECK(!S_AudioBudget_LoopFits(SIZE_MAX, 700, target));
    CHECK(S_AudioBudget_LoopFits(request.bytes, 1200, 0));

    /* Admit the reload and release only the idle payload. Once the loop
     * has a channel, steady-state frames must not cycle its buffer. */
    sounds[0].in_use = true;
    CHECK(S_AudioBudget_SelectEvictions(sounds, 3, target, false, evict, 3, &freed) == 1);
    CHECK(evict[0] == 3 && freed == 200);
    CHECK(S_AudioBudget_SelectEvictions(sounds, 2, target, false, evict, 3, &freed) == 0);
    CHECK(S_AudioBudget_SelectEvictions(sounds, 2, 500, true, evict, 3, &freed) == 0);
    return 0;
}

static int test_audio_budget_and_async_stream(void)
{
    CHECK(S_AudioBudget_EffectiveTargetBytes(0, 0, false) == 0);
    CHECK(S_AudioBudget_EffectiveTargetBytes(64, 0, false) == 64u * 1024u * 1024u);
    CHECK(S_AudioBudget_EffectiveTargetBytes(64, 1, false) == 48u * 1024u * 1024u);
    CHECK(S_AudioBudget_EffectiveTargetBytes(64, 2, false) == 32u * 1024u * 1024u);
    CHECK(S_AudioBudget_EffectiveTargetBytes(64, 0, true) == 32u * 1024u * 1024u);
    CHECK(S_AudioBudget_EffectiveTargetBytes(1, 0, true) == 1024u * 1024u);
    CHECK(S_AudioBudget_EffectiveTargetBytes(1, 2, true) == 512u * 1024u);

    const s_budget_item_t items[] = {
        { .slot_index = 10, .bytes = 1000, .last_used_seq = 50, .in_use = true,  .prior_level = true  }, /* active: NEVER evict */
        { .slot_index = 11, .bytes = 2000, .last_used_seq = 20, .in_use = false, .prior_level = true  }, /* prior oldest -> #1 */
        { .slot_index = 12, .bytes = 2000, .last_used_seq = 40, .in_use = false, .prior_level = true  }, /* prior newer  -> #2 */
        { .slot_index = 13, .bytes = 2000, .last_used_seq = 10, .in_use = false, .prior_level = false }, /* current oldest -> #3 */
        { .slot_index = 14, .bytes = 2000, .last_used_seq = 90, .in_use = false, .prior_level = false }, /* current newest -> keep */
    };
    int evict[8];
    size_t freed = 0;
    /* Total = 9000, target = 3500 -> need to free >= 5500 -> evict 11 (2000), 12 (2000), 13 (2000) = 6000 */
    size_t n = S_AudioBudget_SelectEvictions(items, 5, 3500, false, evict, 8, &freed);
    CHECK(n == 3);
    CHECK(evict[0] == 11 && evict[1] == 12 && evict[2] == 13);
    CHECK(freed == 6000);

    /* Aggressive evict_all_idle frees all idle (11,12,13,14) while preserving active slot 10 */
    n = S_AudioBudget_SelectEvictions(items, 5, 0, true, evict, 8, &freed);
    CHECK(n == 4);
    for (size_t i = 0; i < n; i++)
        CHECK(evict[i] != 10);

    /* Async PCM stream ring: 3-block lookahead & generation cancellation */
    s_async_stream_ring_t *ring = S_AsyncStream_Create(3);
    CHECK(ring != NULL);
    uint32_t gen1 = S_AsyncStream_GetGeneration(ring);
    CHECK(gen1 != 0 && S_AsyncStream_WritableGeneration(ring) == gen1);
    uint8_t blk[64];
    memset(blk, 0x5A, sizeof(blk));

    CHECK(!S_AsyncStream_Push(ring, gen1, blk, sizeof(blk), 15, 44100, 2, 2));
    CHECK(!S_AsyncStream_Push(ring, gen1, blk, sizeof(blk), 16, 0, 2, 2));
    CHECK(!S_AsyncStream_Push(ring, gen1, blk, sizeof(blk), 16, 44100, 0, 2));
    CHECK(!S_AsyncStream_Push(ring, gen1, blk, sizeof(blk), 16, 44100, 2, -1));
    CHECK(!S_AsyncStream_Push(ring, gen1, blk, sizeof(blk), INT32_MAX, 44100, 4, 2));
    CHECK(S_AsyncStream_AllocatedBytes(ring) == 0);

    CHECK(S_AsyncStream_Push(ring, gen1, blk, sizeof(blk), 16, 44100, 2, 2));
    CHECK(S_AsyncStream_Push(ring, gen1, blk, sizeof(blk), 16, 44100, 2, 2));
    CHECK(S_AsyncStream_Push(ring, gen1, blk, sizeof(blk), 16, 44100, 2, 2));
    CHECK(!S_AsyncStream_Push(ring, gen1, blk, sizeof(blk), 16, 44100, 2, 2)); /* full */
    CHECK(S_AsyncStream_WritableGeneration(ring) == 0);
    CHECK(S_AsyncStream_BufferedCount(ring) == 3);

    uint8_t out_blk[64];
    size_t out_bytes = 0;
    int out_samples = 0, out_rate = 0, out_width = 0, out_ch = 0;
    /* A short destination must leave the entire block queued for retry. */
    CHECK(!S_AsyncStream_Pop(ring, out_blk, sizeof(out_blk) - 1, &out_bytes,
                             &out_samples, &out_rate, &out_width, &out_ch));
    CHECK(!S_AsyncStream_Pop(ring, out_blk, 1, NULL, NULL, NULL, NULL, NULL));
    CHECK(S_AsyncStream_BufferedCount(ring) == 3);
    CHECK(S_AsyncStream_Peek(ring)->bytes == sizeof(blk));
    CHECK(S_AsyncStream_Pop(ring, out_blk, sizeof(out_blk), &out_bytes,
                            &out_samples, &out_rate, &out_width, &out_ch));
    CHECK(out_bytes == sizeof(blk) && out_samples == 16 && out_rate == 44100);
    CHECK(out_blk[0] == 0x5A && out_blk[63] == 0x5A);
    CHECK(S_AsyncStream_WritableGeneration(ring) == gen1);

    /* Reset bumps generation; stale-generation push must be rejected */
    uint32_t gen2 = S_AsyncStream_Reset(ring);
    CHECK(gen2 != gen1);
    S_AsyncStream_SetEof(ring, gen1, true, true);
    CHECK(S_AsyncStream_WritableGeneration(ring) == gen2);
    CHECK(S_AsyncStream_BufferedCount(ring) == 0);
    CHECK(!S_AsyncStream_Push(ring, gen1, blk, sizeof(blk), 16, 44100, 2, 2));
    CHECK(S_AsyncStream_Push(ring, gen2, blk, sizeof(blk), 16, 44100, 2, 2));
    S_AsyncStream_SetEof(ring, gen2, true, false);
    bool eof = false, had_err = true;
    S_AsyncStream_GetStatus(ring, &eof, &had_err);
    CHECK(eof && !had_err);
    CHECK(S_AsyncStream_WritableGeneration(ring) == 0);
    CHECK(!S_AsyncStream_Push(ring, gen2, blk, sizeof(blk), 16, 44100, 2, 2));
    CHECK(S_AsyncStream_Consume(ring));
    CHECK(S_AsyncStream_WritableGeneration(ring) == 0);
    uint32_t gen3 = S_AsyncStream_Reset(ring);
    CHECK(S_AsyncStream_WritableGeneration(ring) == gen3);
    S_AsyncStream_SetEof(ring, gen3, false, true);
    CHECK(S_AsyncStream_WritableGeneration(ring) == 0);
    S_AsyncStream_Destroy(ring);
    return 0;
}

static int test_captions_and_subtitles(void)
{
    char key[S_CAPTION_KEY_MAX];
    S_Caption_NormalizeKey("sound\\Speech\\Briefing01.WAV", key, sizeof(key));
    CHECK(strcmp(key, "speech/briefing01") == 0);
    S_Caption_NormalizeKey("*death1.wav", key, sizeof(key));
    CHECK(strcmp(key, "*death1") == 0);

    static const char sample_json[] =
        "{\n"
        "  \"entries\": {\n"
        "    \"sound/speech/intro.wav\": {\"speaker\": \"Command\", \"text\": \"Primary objective: disable the Big Gun.\", \"duration\": 3.0, \"category\": \"dialogue\"},\n"
        "    \"weapons/rocklf1a.wav\": {\"text\": \"[Rocket Fired]\", \"duration\": 1.5, \"category\": \"sfx\"},\n"
        "    \"voice/short.wav\": \"Copy that.\"\n"
        "  }\n"
        "}\n";

    s_caption_pack_t pack;
    memset(&pack, 0, sizeof(pack));
    char err[128] = { 0 };
    CHECK(S_CaptionPack_ParseJson(sample_json, sizeof(sample_json) - 1, &pack, err, sizeof(err)));
    CHECK(pack.count == 3);

    const s_caption_entry_t *e1 = S_CaptionPack_Lookup(&pack, "speech/intro.wav");
    CHECK(e1 != NULL && e1->is_dialogue && strcmp(e1->speaker, "Command") == 0);
    const s_caption_entry_t *e2 = S_CaptionPack_Lookup(&pack, "sound/weapons/rocklf1a.wav");
    CHECK(e2 != NULL && !e2->is_dialogue && strcmp(e2->text, "[Rocket Fired]") == 0);
    const s_caption_entry_t *e3 = S_CaptionPack_Lookup(&pack, "VOICE\\SHORT.OGG");
    CHECK(e3 != NULL && e3->is_dialogue && strcmp(e3->text, "Copy that.") == 0);

    /* Malformed JSON rejected cleanly */
    s_caption_pack_t bad;
    memset(&bad, 0, sizeof(bad));
    CHECK(!S_CaptionPack_ParseJson("{broken", 7, &bad, err, sizeof(err)));
    S_CaptionPack_Free(&bad);

    /* Timed queue: dialogue-only vs all, deduplication, hold & fade-out */
    s_subtitle_queue_t q;
    S_SubtitleQueue_Clear(&q);
    S_SubtitleQueue_Push(&q, e1->speaker, e1->text, 2.0f, 1.0f, true, 1000);
    S_SubtitleQueue_Push(&q, "", e2->text, 1.0f, 0.5f, false, 1100);

    s_subtitle_view_t vis[S_SUBTITLE_MAX_VISIBLE];
    CHECK(S_SubtitleQueue_GetVisible(&q, 0, 1500, vis, S_SUBTITLE_MAX_VISIBLE) == 0);
    CHECK(S_SubtitleQueue_GetVisible(&q, 1, 1500, vis, S_SUBTITLE_MAX_VISIBLE) == 1);
    CHECK(strcmp(vis[0].speaker, "Command") == 0 && vis[0].alpha >= 0.99f);
    CHECK(S_SubtitleQueue_GetVisible(&q, 2, 1500, vis, S_SUBTITLE_MAX_VISIBLE) == 2);

    /* Near expiration (3850ms of 4000ms expire) -> smooth fade-out alpha < 1 */
    CHECK(S_SubtitleQueue_GetVisible(&q, 1, 3850, vis, S_SUBTITLE_MAX_VISIBLE) == 1);
    CHECK(vis[0].alpha > 0.1f && vis[0].alpha < 0.8f);

    /* Expired -> empty */
    CHECK(S_SubtitleQueue_GetVisible(&q, 2, 5000, vis, S_SUBTITLE_MAX_VISIBLE) == 0);

    S_CaptionPack_Free(&pack);
    return 0;
}

static int test_aud05_optimizations_mix_and_subtitles(void)
{
    /* 1. Audible rolloff skip & trace priority budgeting */
    CHECK(!S_Acoustics_ShouldSkipAudibleOcclusion(120.0f, 0.0005f, 1.0f));
    CHECK(S_Acoustics_ShouldSkipAudibleOcclusion(3000.0f, 0.0005f, 1.0f)); /* beyond 2080 u rolloff */
    CHECK(!S_Acoustics_ShouldSkipAudibleOcclusion(3000.0f, 0.0f, 1.0f));   /* ATTN_NONE never skips */
    CHECK(S_Acoustics_ShouldSkipAudibleOcclusion(120.0f, 0.0005f, 0.0f));  /* muted skips */

    float prio_fresh = S_Acoustics_ChannelTracePriority(true, 400.0f, 0.8f, 0.0005f, 0u);
    float prio_near  = S_Acoustics_ChannelTracePriority(false, 120.0f, 1.0f, 0.0005f, 40u);
    float prio_far   = S_Acoustics_ChannelTracePriority(false, 1500.0f, 0.5f, 0.0005f, 40u);
    CHECK(prio_fresh > prio_near && prio_near > prio_far);

    /* 2. Continuous-movement occlusion smoothing converges cleanly over 16 ms frames */
    float occ = 0.0f;
    for (int f = 0; f < 25; f++) {
        occ = S_Acoustics_SmoothOcclusion(occ, 1.0f, 0.016f);
    }
    CHECK(occ > 0.95f && occ <= 1.0f);

    /* 3. Voice-stealing priority protects UI dry & dialogue over loud world sounds */
    float sc_ui   = S_Acoustics_VoiceStealScore(SND_BUS_UI_DRY, false, 0.5f, 1.0f, 0.0f, 100);
    float sc_dlg  = S_Acoustics_VoiceStealScore(SND_BUS_DIALOGUE, false, 0.8f, 1.0f, 0.0f, 500);
    float sc_near = S_Acoustics_VoiceStealScore(SND_BUS_WORLD, false, 1.0f, 0.9f, 0.0f, 1000);
    float sc_far  = S_Acoustics_VoiceStealScore(SND_BUS_WORLD, false, 0.3f, 0.2f, 0.8f, 1000);
    CHECK(sc_ui > sc_dlg && sc_dlg > sc_near && sc_near > sc_far);

    /* 4. Dialogue ducking attack & release curves */
    float dg = 1.0f;
    for (int f = 0; f < 30; f++)
        dg = S_Acoustics_UpdateDuckingGain(dg, true, 0.35f, 0.016f);
    CHECK(dg >= 0.64f && dg <= 0.68f);
    for (int f = 0; f < 120; f++)
        dg = S_Acoustics_UpdateDuckingGain(dg, false, 0.35f, 0.016f);
    CHECK(dg >= 0.99f && dg <= 1.0f);
    CHECK(fabsf(S_Acoustics_UpdateDuckingGain(0.7f, true, 0.0f, 0.016f) - 1.0f) < 1e-4f);

    /* 5. Directional early-reflection pan math (OpenAL +X right, +Y up, -Z forward) */
    float fwd[3] = { 1, 0, 0 }, right[3] = { 0, -1, 0 }, up[3] = { 0, 0, 1 };
    float open_right[3] = { 0, -200, 0 };
    float pan[3] = { 0 };
    S_Acoustics_ComputeReflectionPan(open_right, fwd, right, up, 0.35f, pan);
    CHECK(pan[0] > 0.30f && fabsf(pan[1]) < 0.01f && fabsf(pan[2]) < 0.01f);

    /* 6. High-FPS EMA Doppler velocity & teleport jump rejection */
    float p0[3] = { 0, 0, 0 }, p1[3] = { 10, 0, 0 }, p_tele[3] = { 5000, 0, 0 };
    float vel[3] = { 0 }, vel_hold[3] = { 0 }, vel_tele[3] = { 0 };
    S_Acoustics_SmoothVelocity(p1, p0, 0.01f, NULL, false, 256.0f, 4000.0f, vel);
    CHECK(fabsf(vel[0] - 1000.0f) < 1.0f);
    /* Sub-0.05 ms frame preserves prior velocity instead of zero-flicker */
    S_Acoustics_SmoothVelocity(p1, p1, 0.00001f, vel, true, 256.0f, 4000.0f, vel_hold);
    CHECK(fabsf(vel_hold[0] - vel[0]) < 1.0f);
    /* Teleport jump > 256 u zeroes velocity cleanly */
    S_Acoustics_SmoothVelocity(p_tele, p1, 0.016f, vel, true, 256.0f, 4000.0f, vel_tele);
    CHECK(fabsf(vel_tele[0]) < 1e-4f && fabsf(vel_tele[1]) < 1e-4f && fabsf(vel_tele[2]) < 1e-4f);

    /* 7. Vorbis/Opus LOOPSTART / LOOPLENGTH / LOOPEND tags (samples & MM:SS.mmm) */
    int64_t lstart = -1, lend = -1;
    CHECK(S_Acoustics_ParseMusicLoopTags("48000", "96000", NULL, 48000, &lstart, &lend));
    CHECK(lstart == 48000 && lend == 144000);
    CHECK(S_Acoustics_ParseMusicLoopTags("0:10.500", NULL, "1:30.000", 44100, &lstart, &lend));
    CHECK(lstart == 463050 && lend == 3969000);
    CHECK(!S_Acoustics_ParseMusicLoopTags(NULL, NULL, NULL, 48000, &lstart, &lend));

    /* 8. ALC_SOFT_output_limiter device attribute emission */
    int attrs[12] = { 0 };
    size_t na = QAL_BuildDeviceAttribsEx(2, true, 0, QAL_OUT_HEADPHONES, true,
                                         true, true, attrs, 12);
    bool found_limiter = false;
    for (size_t i = 0; i + 1 < na; i += 2) {
        if (attrs[i] == QAL_ALC_OUTPUT_LIMITER_SOFT && attrs[i + 1] == QAL_ALC_TRUE)
            found_limiter = true;
    }
    CHECK(found_limiter);

    /* 9. Zero-copy S_AsyncStream_Peek / Consume handoff */
    s_async_stream_ring_t *ring = S_AsyncStream_Create(3);
    CHECK(ring != NULL);
    uint32_t gen = S_AsyncStream_GetGeneration(ring);
    int16_t samples[16];
    for (int i = 0; i < 16; i++) samples[i] = (int16_t)(i * 100 - 800);
    CHECK(S_AsyncStream_Push(ring, gen, samples, sizeof(samples), 8, 48000, 2, 2));
    const s_async_pcm_block_t *peeked = S_AsyncStream_Peek(ring);
    CHECK(peeked != NULL && peeked->pcm != NULL && peeked->samples == 8 && peeked->sample_rate == 48000);
    CHECK(memcmp(peeked->pcm, samples, sizeof(samples)) == 0);
    CHECK(S_AsyncStream_BufferedCount(ring) == 1);
    CHECK(S_AsyncStream_Consume(ring));
    CHECK(S_AsyncStream_BufferedCount(ring) == 0);
    CHECK(S_AsyncStream_Peek(ring) == NULL);
    S_AsyncStream_Destroy(ring);

    /* 10. Directional subtitle hints (< / >) & formatting */
    float lorg[3] = { 0, 0, 0 };
    float src_left[3]  = { 0, 128, 0 };  /* listener_right is (0,-1,0), so +Y is left */
    float src_right[3] = { 0, -128, 0 };
    float src_front[3] = { 200, 0, 0 };
    CHECK(S_Subtitle_ComputeDirectionHint(src_left, lorg, fwd, right) == -1);
    CHECK(S_Subtitle_ComputeDirectionHint(src_right, lorg, fwd, right) == 1);
    CHECK(S_Subtitle_ComputeDirectionHint(src_front, lorg, fwd, right) == 0);

    char fmt[128];
    S_Subtitle_FormatView("", "[Explosion]", -1, true, fmt, sizeof(fmt));
    CHECK(strcmp(fmt, "< [Explosion]") == 0);
    S_Subtitle_FormatView("", "[Explosion]", 1, true, fmt, sizeof(fmt));
    CHECK(strcmp(fmt, "[Explosion] >") == 0);
    S_Subtitle_FormatView("Command", "Hold position.", 1, false, fmt, sizeof(fmt));
    CHECK(strcmp(fmt, "Command: Hold position.") == 0);

    /* 11. AZB_AuditWithPoints playable-leaf coverage distinct from AABB void corners */
    azb_zone_t z[2];
    memset(z, 0, sizeof(z));
    z[0].mins[0] = 0; z[0].mins[1] = 0; z[0].mins[2] = 0;
    z[0].maxs[0] = 100; z[0].maxs[1] = 100; z[0].maxs[2] = 100;
    z[0].preset = AZB_PRESET_ROOM; z[0].reverb_gain = 1.0f; z[0].occlusion_multiplier = 1.0f;
    z[0].direct_lf = z[0].direct_hf = z[0].wet_lf = z[0].wet_hf = 1.0f;
    z[1].mins[0] = 400; z[1].mins[1] = 400; z[1].mins[2] = 0;
    z[1].maxs[0] = 500; z[1].maxs[1] = 500; z[1].maxs[2] = 100;
    z[1].preset = AZB_PRESET_HALL; z[1].reverb_gain = 1.0f; z[1].occlusion_multiplier = 1.0f;
    z[1].direct_lf = z[1].direct_hf = z[1].wet_lf = z[1].wet_hf = 1.0f;
    azb_zone_set_t set = { .version = AZB_VERSION_CURRENT, .num_zones = 2, .zones = z };
    float leaf_pts[3][3] = { { 50, 50, 50 }, { 450, 450, 50 }, { 250, 250, 50 } };
    azb_audit_report_t rep;
    AZB_AuditWithPoints(&set, 512, leaf_pts, 3, &rep);
    CHECK(rep.playable_samples_tested == 3);
    CHECK(rep.playable_samples_covered == 2);
    CHECK(rep.playable_coverage_ratio > 0.65f && rep.playable_coverage_ratio < 0.68f);
    CHECK(rep.coverage_ratio < 0.25f); /* AABB void is mostly empty */

    return 0;
}

static int test_focus_audio_silencing_policy(void)
{
    /* Clamping out-of-range focus levels */
    CHECK(S_ClampFocusLevel(-5) == 0);
    CHECK(S_ClampFocusLevel(0) == 0);
    CHECK(S_ClampFocusLevel(1) == 1);
    CHECK(S_ClampFocusLevel(2) == 2);
    CHECK(S_ClampFocusLevel(99) == 2);

    /* Default policy (2 = Silence When Unfocused: On): active ONLY when focused */
    CHECK(!S_ShouldAudioBeActive(0, 2)); /* minimized -> silenced */
    CHECK(!S_ShouldAudioBeActive(1, 2)); /* visible unfocused -> silenced */
    CHECK( S_ShouldAudioBeActive(2, 2)); /* focused -> active */

    /* Policy 1 (Minimized Only): active when visible or focused, silenced when minimized */
    CHECK(!S_ShouldAudioBeActive(0, 1));
    CHECK( S_ShouldAudioBeActive(1, 1));
    CHECK( S_ShouldAudioBeActive(2, 1));

    /* Policy 0 (Off / Always Play): always active regardless of window focus state */
    CHECK(S_ShouldAudioBeActive(0, 0));
    CHECK(S_ShouldAudioBeActive(1, 0));
    CHECK(S_ShouldAudioBeActive(2, 0));

    /* Bidirectional sync between s_muteWhenUnfocused (bool) and s_auto_focus (0..2) */
    CHECK( S_MuteUnfocusedFromFocusLevel(2));
    CHECK( S_MuteUnfocusedFromFocusLevel(9));
    CHECK(!S_MuteUnfocusedFromFocusLevel(1));
    CHECK(!S_MuteUnfocusedFromFocusLevel(0));
    CHECK(!S_MuteUnfocusedFromFocusLevel(-1));

    CHECK(S_FocusLevelFromMuteUnfocused(true, 0) == 2);
    CHECK(S_FocusLevelFromMuteUnfocused(true, 1) == 2);
    CHECK(S_FocusLevelFromMuteUnfocused(true, 2) == 2);
    CHECK(S_FocusLevelFromMuteUnfocused(false, 2) == 0); /* unmuting from default switches to always play */
    CHECK(S_FocusLevelFromMuteUnfocused(false, 1) == 1); /* preserves minimized-only if already unmuted while visible */
    CHECK(S_FocusLevelFromMuteUnfocused(false, 0) == 0);

    CHECK(strcmp(S_FocusPolicyToString(0), "off (always play)") == 0);
    CHECK(strcmp(S_FocusPolicyToString(1), "minimized only") == 0);
    CHECK(strcmp(S_FocusPolicyToString(2), "on (silence when unfocused)") == 0);
    return 0;
}

int main(void)
{
    if (test_device_list_parsing() != 0) return 1;
    if (test_device_display_name_formatting() != 0) return 1;
    if (test_hrtf_attribs_and_status() != 0) return 1;
    if (test_hotplug_state_machine() != 0) return 1;
    if (test_bmodel_sound_origin() != 0) return 1;
    if (test_music_title_and_toast_alpha() != 0) return 1;
    if (test_resampler_and_dma_pcm() != 0) return 1;
    if (test_speaker_modes_and_named_hrtf() != 0) return 1;
    if (test_acoustics_occlusion_and_buses() != 0) return 1;
    if (test_audio_zones_binary_eval_and_audit() != 0) return 1;
    if (test_loop_mixing() != 0) return 1;
    if (test_ambient_cache_recovery() != 0) return 1;
    if (test_audio_budget_and_async_stream() != 0) return 1;
    if (test_captions_and_subtitles() != 0) return 1;
    if (test_aud05_optimizations_mix_and_subtitles() != 0) return 1;
    if (test_focus_audio_silencing_policy() != 0) return 1;

    printf("audio_hotplug_tests: all passed\n");
    return 0;
}
