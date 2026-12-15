/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2 and is distributed under the terms of the GNU
General Public License, version 2 or (at your option) any later version.
===========================================================================
*/
#include "shared/shared.h"
#include "client/video.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>

#define CHECK(expr)                                                                 \
    do {                                                                            \
        if (!(expr)) {                                                              \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr);         \
            return 1;                                                               \
        }                                                                           \
    } while (0)

static int test_outer_origin_and_bounds(void)
{
    vid_window_insets_t insets = { .left = 8, .top = 31, .right = 8, .bottom = 8 };
    vid_window_pos_t outer = VID_OuterOriginFromClient((vid_window_pos_t){ 100, 50 }, insets);
    CHECK(outer.x == 92 && outer.y == 19);

    vid_window_bounds_t bounds = VID_OuterBoundsFromClient(
        (vid_window_pos_t){ -1800, 100 }, 1280, 720, insets);
    CHECK(bounds.x == -1808);
    CHECK(bounds.y == 69);
    CHECK(bounds.width == 1296);
    CHECK(bounds.height == 759);

    /* Negative insets and negative dimensions clamp safely to 0 */
    vid_window_insets_t neg_insets = { .left = -10, .top = -20, .right = -5, .bottom = -3 };
    vid_window_bounds_t neg_bounds = VID_OuterBoundsFromClient(
        (vid_window_pos_t){ 50, 60 }, -100, -200, neg_insets);
    CHECK(neg_bounds.x == 50 && neg_bounds.y == 60);
    CHECK(neg_bounds.width == 0 && neg_bounds.height == 0);

    /* Overflow saturation */
    CHECK(VID_SaturateInt64ToInt((int64_t)INT_MAX + 500) == INT_MAX);
    CHECK(VID_SaturateInt64ToInt((int64_t)INT_MIN - 500) == INT_MIN);
    vid_window_pos_t sat_pos = VID_OuterOriginFromClient(
        (vid_window_pos_t){ INT_MIN, INT_MIN }, insets);
    CHECK(sat_pos.x == INT_MIN && sat_pos.y == INT_MIN);

    vid_window_bounds_t sat_bounds = VID_OuterBoundsFromClient(
        (vid_window_pos_t){ 0, 0 }, INT_MAX, INT_MAX, insets);
    CHECK(sat_bounds.width == INT_MAX && sat_bounds.height == INT_MAX);

    return 0;
}

static int test_constrain_client_origin(void)
{
    vid_window_bounds_t usable = { .x = 0, .y = 40, .width = 1920, .height = 1000 };
    vid_window_insets_t insets = { .left = 8, .top = 31, .right = 8, .bottom = 8 };

    /* Client origin (0, 0) would put title bar above top taskbar/workarea */
    vid_window_pos_t pos = VID_ConstrainClientOrigin(
        (vid_window_pos_t){ 0, 0 }, 1280, 720, usable, insets);
    CHECK(pos.x == 8);
    CHECK(pos.y == 71);

    /* Pushing past right/bottom keeps trailing border inside usable workarea */
    pos = VID_ConstrainClientOrigin(
        (vid_window_pos_t){ 1800, 900 }, 1280, 720, usable, insets);
    CHECK(pos.x == 1920 - 1280 - 8);
    CHECK(pos.y == 40 + 1000 - 720 - 8);

    /* Oversized window pins leading edge so title bar stays reachable */
    pos = VID_ConstrainClientOrigin(
        (vid_window_pos_t){ 500, 500 }, 2560, 1440, usable, insets);
    CHECK(pos.x == 8);
    CHECK(pos.y == 71);

    /* Negative left monitor work area */
    vid_window_bounds_t left_usable = { .x = -1920, .y = 0, .width = 1920, .height = 1040 };
    pos = VID_ConstrainClientOrigin(
        (vid_window_pos_t){ -1920, 0 }, 1280, 720, left_usable, insets);
    CHECK(pos.x == -1912);
    CHECK(pos.y == 31);

    /* Invalid usable bounds return desired untouched */
    vid_window_bounds_t bad_usable = { 0, 0, 0, 1080 };
    pos = VID_ConstrainClientOrigin(
        (vid_window_pos_t){ 123, 456 }, 800, 600, bad_usable, insets);
    CHECK(pos.x == 123 && pos.y == 456);

    return 0;
}

static int test_select_display_and_constrain_to_displays(void)
{
    vid_display_info_t displays[3];
    memset(displays, 0, sizeof(displays));

    /* Primary at [0, 1920) */
    displays[0].index = 0;
    displays[0].x = 0; displays[0].y = 0;
    displays[0].width = 1920; displays[0].height = 1080;
    displays[0].work_x = 0; displays[0].work_y = 0;
    displays[0].work_width = 1920; displays[0].work_height = 1040;
    displays[0].primary = true;

    /* Left monitor at [-1920, 0) */
    displays[1].index = 1;
    displays[1].x = -1920; displays[1].y = 0;
    displays[1].width = 1920; displays[1].height = 1080;
    displays[1].work_x = -1920; displays[1].work_y = 24;
    displays[1].work_width = 1920; displays[1].work_height = 1056;
    displays[1].primary = false;

    /* Right monitor at [1920, 4480) */
    displays[2].index = 2;
    displays[2].x = 1920; displays[2].y = 0;
    displays[2].width = 2560; displays[2].height = 1440;
    displays[2].work_x = 1920; displays[2].work_y = 0;
    displays[2].work_width = 2560; displays[2].work_height = 1400;
    displays[2].primary = false;

    /* Majority overlap picks right monitor */
    CHECK(VID_SelectDisplayForRect((vid_window_bounds_t){ 1800, 100, 1000, 600 }, displays, 3, -1) == 2);

    /* Exact 50/50 split between primary [0..1920] and left [-1920..0] prefers primary */
    CHECK(VID_SelectDisplayForRect((vid_window_bounds_t){ -400, 100, 800, 600 }, displays, 3, -1) == 0);

    /* Off-screen beyond left monitor snaps to nearest (left monitor) */
    CHECK(VID_SelectDisplayForRect((vid_window_bounds_t){ -3200, 100, 800, 600 }, displays, 3, -1) == 1);

    /* Off-screen beyond right monitor snaps to nearest (right monitor) */
    CHECK(VID_SelectDisplayForRect((vid_window_bounds_t){ 6000, 100, 800, 600 }, displays, 3, -1) == 2);

    /* Explicit preferred_display = 0 pulls window from right monitor BACK to primary */
    vid_window_insets_t insets = { .left = 8, .top = 31, .right = 8, .bottom = 8 };
    int selected = -1;
    vid_window_pos_t pos = VID_ConstrainWindowToDisplays(
        (vid_window_pos_t){ 2200, 100 }, 1280, 720, insets, displays, 3, 0, &selected);
    CHECK(selected == 0);
    CHECK(pos.x == 1920 - 1280 - 8);
    CHECK(pos.y == 100);

    /* Explicit preferred_display = 1 pulls window onto left monitor with top panel respected */
    pos = VID_ConstrainWindowToDisplays(
        (vid_window_pos_t){ 100, 0 }, 1280, 720, insets, displays, 3, 1, &selected);
    CHECK(selected == 1);
    CHECK(pos.x == 0 - 1280 - 8);
    CHECK(pos.y == 24 + 31);

    return 0;
}

static int test_sort_displays_primary_first(void)
{
    vid_display_info_t displays[4];
    memset(displays, 0, sizeof(displays));

    snprintf(displays[0].name, sizeof(displays[0].name), "Left");
    snprintf(displays[1].name, sizeof(displays[1].name), "Top");
    snprintf(displays[2].name, sizeof(displays[2].name), "Primary");
    displays[2].primary = true;
    snprintf(displays[3].name, sizeof(displays[3].name), "Right");

    VID_SortDisplaysPrimaryFirst(displays, 4);
    CHECK(displays[0].primary && !strcmp(displays[0].name, "Primary") && displays[0].index == 0);
    CHECK(!displays[1].primary && !strcmp(displays[1].name, "Left") && displays[1].index == 1);
    CHECK(!displays[2].primary && !strcmp(displays[2].name, "Top") && displays[2].index == 2);
    CHECK(!displays[3].primary && !strcmp(displays[3].name, "Right") && displays[3].index == 3);

    /* No primary flag present -> promote index 0 to primary */
    vid_display_info_t no_primary[2];
    memset(no_primary, 0, sizeof(no_primary));
    VID_SortDisplaysPrimaryFirst(no_primary, 2);
    CHECK(no_primary[0].primary && no_primary[0].index == 0);
    CHECK(!no_primary[1].primary && no_primary[1].index == 1);

    return 0;
}

static int test_fullscreen_policy(void)
{
    vid_mode_desc_t desktop = { .width = 1920, .height = 1080, .refresh_rate = 144 };
    vid_mode_desc_t req_same = { .width = 1920, .height = 1080, .refresh_rate = 0 };
    vid_mode_desc_t req_same_hz = { .width = 1920, .height = 1080, .refresh_rate = 144 };
    vid_mode_desc_t req_diff_hz = { .width = 1920, .height = 1080, .refresh_rate = 240 };
    vid_mode_desc_t req_lower = { .width = 1280, .height = 720, .refresh_rate = 0 };

    /* Windowed / borderless never request exclusive */
    CHECK(!VID_ShouldUseExclusiveFullscreen(VID_MODE_WINDOWED, &req_lower, &desktop, 0, true));
    CHECK(!VID_ShouldUseExclusiveFullscreen(VID_MODE_BORDERLESS, &req_lower, &desktop, 0, true));

    /* Platform disallowing exclusive (e.g. macOS) never requests exclusive */
    CHECK(!VID_ShouldUseExclusiveFullscreen(VID_MODE_EXCLUSIVE, &req_lower, &desktop, 0, false));

    /* Desktop-sized without refresh override stays borderless desktop */
    CHECK(!VID_ShouldUseExclusiveFullscreen(VID_MODE_EXCLUSIVE, &req_same, &desktop, 0, true));
    CHECK(!VID_ShouldUseExclusiveFullscreen(VID_MODE_EXCLUSIVE, &req_same_hz, &desktop, 0, true));

    /* Desktop-sized WITH different refresh override uses exclusive */
    CHECK(VID_ShouldUseExclusiveFullscreen(VID_MODE_EXCLUSIVE, &req_diff_hz, &desktop, 0, true));
    CHECK(VID_ShouldUseExclusiveFullscreen(VID_MODE_EXCLUSIVE, &req_same, &desktop, 240, true));

    /* Lower resolution uses exclusive */
    CHECK(VID_ShouldUseExclusiveFullscreen(VID_MODE_EXCLUSIVE, &req_lower, &desktop, 0, true));

    return 0;
}

static int test_resize_scheduler(void)
{
    vid_resize_scheduler_t sched;
    vid_resize_request_t req;

    VID_ResizeScheduler_Reset(&sched);
    CHECK(!VID_ResizeScheduler_Pending(&sched));

    /* Reject degenerate dimensions (< 4) */
    CHECK(!VID_ResizeScheduler_Notify(&sched, 1000, 0, 0, 0, true));
    CHECK(!VID_ResizeScheduler_Notify(&sched, 1000, 3, 720, 0, true));
    CHECK(!VID_ResizeScheduler_Notify(&sched, 1000, 1280, 3, 0, true));
    CHECK(!VID_ResizeScheduler_Pending(&sched));

    /* Burst coalescing and preserve_window latching */
    CHECK(VID_ResizeScheduler_Notify(&sched, 1000, 1000, 700, 0, true));
    CHECK(VID_ResizeScheduler_Pending(&sched));
    CHECK(!VID_ResizeScheduler_ConsumeIfReady(&sched, 1050, &req));

    CHECK(VID_ResizeScheduler_Notify(&sched, 1060, 1280, 720, 1, false));
    CHECK(VID_ResizeScheduler_Notify(&sched, 1080, 1600, 900, 2, true));
    CHECK(!VID_ResizeScheduler_ConsumeIfReady(&sched, 1179, &req));
    CHECK(VID_ResizeScheduler_ConsumeIfReady(&sched, 1180, &req));
    CHECK(req.width == 1600 && req.height == 900 && req.flags == 2);
    CHECK(!req.preserve_window); /* false latched across burst */
    CHECK(!VID_ResizeScheduler_Pending(&sched));

    /* Complete() finishes pending resize immediately */
    CHECK(VID_ResizeScheduler_Notify(&sched, 2000, 1366, 768, 0, true));
    VID_ResizeScheduler_Complete(&sched, 2010);
    CHECK(VID_ResizeScheduler_ConsumeIfReady(&sched, 2010, &req));
    CHECK(req.width == 1366 && req.height == 768 && req.preserve_window);

    /* Unsigned 32-bit clock wrap-around safety */
    const uint32_t near_wrap = 0xFFFFFFC0u; /* +100ms wraps to 0x00000024u */
    CHECK(VID_ResizeScheduler_Notify(&sched, near_wrap, 1920, 1080, 0, true));
    CHECK(!VID_ResizeScheduler_ConsumeIfReady(&sched, 0xFFFFFFFFu, &req));
    CHECK(!VID_ResizeScheduler_ConsumeIfReady(&sched, 0x00000023u, &req));
    CHECK(VID_ResizeScheduler_ConsumeIfReady(&sched, 0x00000024u, &req));
    CHECK(req.width == 1920 && req.height == 1080);

    /* Reset cancels pending resize */
    CHECK(VID_ResizeScheduler_Notify(&sched, 5000, 800, 600, 0, true));
    VID_ResizeScheduler_Reset(&sched);
    CHECK(!VID_ResizeScheduler_Pending(&sched));
    CHECK(!VID_ResizeScheduler_ConsumeIfReady(&sched, 6000, &req));

    return 0;
}

static int test_dpi_centering_and_unfocused_cap(void)
{
    /* Fractional DPI normalization and rounding */
    CHECK(VID_NormalizeDpiScale(0.0f) == 1.0f);
    CHECK(VID_NormalizeDpiScale(-2.5f) == 1.0f);
    CHECK(VID_NormalizeDpiScale(1.25f) == 1.25f);
    CHECK(VID_NormalizeDpiScale(1.5f) == 1.5f);
    CHECK(VID_NormalizeDpiScale(1.75f) == 1.75f);
    CHECK(VID_NormalizeDpiScale(12.0f) == 10.0f);

    CHECK(VID_RoundDpiScale(1.0f) == 1);
    CHECK(VID_RoundDpiScale(1.25f) == 1);
    CHECK(VID_RoundDpiScale(1.5f) == 2);
    CHECK(VID_RoundDpiScale(1.75f) == 2);
    CHECK(VID_RoundDpiScale(2.5f) == 3);

    /* Unfocused FPS cap policy */
    CHECK(VID_ComputeUnfocusedFpsCap(60, true) == 60);
    CHECK(VID_ComputeUnfocusedFpsCap(30, true) == 30);
    CHECK(VID_ComputeUnfocusedFpsCap(15, true) == 15);
    CHECK(VID_ComputeUnfocusedFpsCap(0, true) == 0);    /* unlimited in-game when 0 */
    CHECK(VID_ComputeUnfocusedFpsCap(-10, true) == 0);
    CHECK(VID_ComputeUnfocusedFpsCap(0, false) == 60);  /* menu/disconnected stays capped at 60 */
    CHECK(VID_ComputeUnfocusedFpsCap(120, false) == 60);
    CHECK(VID_ComputeUnfocusedFpsCap(30, false) == 30);

    /* Decoration-aware window centering in work area with taskbar offset */
    vid_window_bounds_t work = { .x = 0, .y = 40, .width = 1920, .height = 1000 };
    vid_window_insets_t insets = { .left = 8, .top = 31, .right = 8, .bottom = 8 };
    /* Outer size = (1280 + 16) x (720 + 39) = 1296 x 759
     * Outer origin = (0 + (1920 - 1296)/2, 40 + (1000 - 759)/2) = (312, 160)
     * Client origin = (312 + 8, 160 + 31) = (320, 191) */
    vid_window_pos_t centered = VID_CenterClientOrigin(1280, 720, work, insets);
    CHECK(centered.x == 320 && centered.y == 191);

    /* Oversized window clamps cleanly to work-area top-left (keeping title bar reachable) */
    vid_window_pos_t oversized = VID_CenterClientOrigin(2200, 1200, work, insets);
    CHECK(oversized.x == 0 + 8 && oversized.y == 40 + 31);

    /* Secondary monitor at negative coordinates */
    vid_display_info_t displays[2];
    memset(displays, 0, sizeof(displays));
    displays[0].index = 0;
    displays[0].width = 2560; displays[0].height = 1440;
    displays[0].work_width = 2560; displays[0].work_height = 1400;
    displays[0].primary = true;
    displays[1].index = 1;
    displays[1].x = -1920; displays[1].y = 0;
    displays[1].width = 1920; displays[1].height = 1080;
    displays[1].work_x = -1920; displays[1].work_y = 0;
    displays[1].work_width = 1920; displays[1].work_height = 1040;

    int chosen_display = -1;
    vid_window_pos_t sec = VID_CenterWindowOnDisplay(1280, 720, insets, displays, 2, 1, &chosen_display);
    CHECK(chosen_display == 1);
    /* Outer = 1296 x 759; outer_x = -1920 + 312 = -1608; client_x = -1600;
     * outer_y = 0 + (1040 - 759)/2 = 140; client_y = 140 + 31 = 171 */
    CHECK(sec.x == -1600 && sec.y == 171);

    return 0;
}

static int test_screensaver_focus_loss_display_cycle_and_geometry(void)
{
    /* Screensaver / display sleep inhibition policy */
    CHECK(VID_ShouldInhibitScreenSaver(1, true, false));
    CHECK(!VID_ShouldInhibitScreenSaver(0, true, false));
    CHECK(!VID_ShouldInhibitScreenSaver(1, false, false));
    CHECK(!VID_ShouldInhibitScreenSaver(1, true, true));
    CHECK(!VID_ShouldInhibitScreenSaver(1, false, true));

    /* Exclusive fullscreen focus-loss minimize policy */
    CHECK(!VID_ShouldMinimizeOnFocusLoss(-1, 1, false)); /* windowed never auto-minimizes */
    CHECK(!VID_ShouldMinimizeOnFocusLoss(1, 1, false));  /* even "always" only applies to exclusive */
    CHECK(VID_ShouldMinimizeOnFocusLoss(-1, 1, true));   /* auto + single monitor -> minimize */
    CHECK(VID_ShouldMinimizeOnFocusLoss(-1, 0, true));   /* unknown count treated conservatively as single */
    CHECK(!VID_ShouldMinimizeOnFocusLoss(-1, 2, true));  /* auto + multi-monitor -> stay visible */
    CHECK(!VID_ShouldMinimizeOnFocusLoss(0, 1, true));   /* never */
    CHECK(!VID_ShouldMinimizeOnFocusLoss(0, 2, true));   /* never */
    CHECK(VID_ShouldMinimizeOnFocusLoss(1, 1, true));    /* always */
    CHECK(VID_ShouldMinimizeOnFocusLoss(1, 2, true));    /* always even on multi-monitor */

    /* Monitor cycling helper */
    CHECK(VID_NextDisplayIndex(0, 0) == 0);
    CHECK(VID_NextDisplayIndex(0, 1) == 0);
    CHECK(VID_NextDisplayIndex(0, 3) == 1);
    CHECK(VID_NextDisplayIndex(1, 3) == 2);
    CHECK(VID_NextDisplayIndex(2, 3) == 0);
    CHECK(VID_NextDisplayIndex(-5, 3) == 0);
    CHECK(VID_NextDisplayIndex(99, 3) == 0);

    /* Window geometry formatting with and without persisted +X+Y */
    char buf[64];
    CHECK(VID_FormatWindowGeometry(1280, 720, true, 100, 50, buf, sizeof(buf)));
    CHECK(!strcmp(buf, "1280x720+100+50"));
    CHECK(VID_FormatWindowGeometry(1920, 1080, true, -1600, -40, buf, sizeof(buf)));
    CHECK(!strcmp(buf, "1920x1080-1600-40"));
    CHECK(VID_FormatWindowGeometry(1600, 900, false, 100, 50, buf, sizeof(buf)));
    CHECK(!strcmp(buf, "1600x900"));
    CHECK(!VID_FormatWindowGeometry(1280, 720, true, 0, 0, NULL, sizeof(buf)));
    CHECK(!VID_FormatWindowGeometry(1280, 720, true, 0, 0, buf, 0));
    CHECK(!VID_FormatWindowGeometry(1280, 720, false, 0, 0, buf, 4)); /* too small */
    CHECK(!VID_FormatWindowGeometry(0, 720, false, 0, 0, buf, sizeof(buf)));

    return 0;
}

static int test_hdr_occlusion_and_prev_display(void)
{
    /* Reverse monitor cycling helper */
    CHECK(VID_PrevDisplayIndex(0, 0) == 0);
    CHECK(VID_PrevDisplayIndex(0, 1) == 0);
    CHECK(VID_PrevDisplayIndex(0, 3) == 2);
    CHECK(VID_PrevDisplayIndex(2, 3) == 1);
    CHECK(VID_PrevDisplayIndex(1, 3) == 0);
    CHECK(VID_PrevDisplayIndex(-3, 3) == 0);
    CHECK(VID_PrevDisplayIndex(99, 3) == 0);

    /* HDR Auto / Force / Off policy */
    CHECK(!VID_ShouldEnableHdrOutput(0, true));
    CHECK(!VID_ShouldEnableHdrOutput(0, false));
    CHECK(VID_ShouldEnableHdrOutput(1, false));
    CHECK(VID_ShouldEnableHdrOutput(1, true));
    CHECK(!VID_ShouldEnableHdrOutput(2, false)); /* Auto stays SDR on SDR monitor */
    CHECK(VID_ShouldEnableHdrOutput(2, true));   /* Auto enables HDR on OS-HDR monitor */

    /* HDR Paper-White Auto-Sync (0 = OS slider with [80, 500] safety clamp; fallback 200) */
    CHECK(VID_ResolvePaperWhiteNits(0.0f, 240.0f) == 240.0f);
    CHECK(VID_ResolvePaperWhiteNits(0.0f, 40.0f) == 80.0f);
    CHECK(VID_ResolvePaperWhiteNits(0.0f, 900.0f) == 500.0f);
    CHECK(VID_ResolvePaperWhiteNits(0.0f, 0.0f) == 200.0f);
    CHECK(VID_ResolvePaperWhiteNits(-5.0f, 0.0f) == 200.0f);
    CHECK(VID_ResolvePaperWhiteNits(180.0f, 320.0f) == 180.0f);
    CHECK(VID_ResolvePaperWhiteNits(50.0f, 320.0f) == 80.0f);
    CHECK(VID_ResolvePaperWhiteNits(1200.0f, 320.0f) == 500.0f);

    /* Windowed occlusion throttling (only when fully occluded and NOT focused, or minimized) */
    CHECK(!VID_ShouldThrottleOccluded(false, false, true));
    CHECK(!VID_ShouldThrottleOccluded(false, false, false));
    CHECK(!VID_ShouldThrottleOccluded(true, false, true));   /* focused window never throttled */
    CHECK(VID_ShouldThrottleOccluded(true, false, false));   /* occluded + unfocused -> throttle */
    CHECK(VID_ShouldThrottleOccluded(false, true, false));   /* minimized -> throttle */

    return 0;
}

int main(void)
{
    int failures = 0;
    failures += test_outer_origin_and_bounds();
    failures += test_constrain_client_origin();
    failures += test_select_display_and_constrain_to_displays();
    failures += test_sort_displays_primary_first();
    failures += test_fullscreen_policy();
    failures += test_resize_scheduler();
    failures += test_dpi_centering_and_unfocused_cap();
    failures += test_screensaver_focus_loss_display_cycle_and_geometry();
    failures += test_hdr_occlusion_and_prev_display();

    if (failures) {
        fprintf(stderr, "window_management_tests: %d failure(s)\n", failures);
        return 1;
    }

    printf("window_management_tests: PASS\n");
    return 0;
}
