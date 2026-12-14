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

int main(void)
{
    if (test_device_list_parsing() != 0) return 1;
    if (test_device_display_name_formatting() != 0) return 1;
    if (test_hrtf_attribs_and_status() != 0) return 1;
    if (test_hotplug_state_machine() != 0) return 1;
    if (test_bmodel_sound_origin() != 0) return 1;
    if (test_music_title_and_toast_alpha() != 0) return 1;
    if (test_resampler_and_dma_pcm() != 0) return 1;

    printf("audio_hotplug_tests: all passed\n");
    return 0;
}
