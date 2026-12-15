/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2 and is distributed under the terms of the GNU
General Public License, version 2 or (at your option) any later version.

Window placement math and debounced resize scheduling adapted from fnTech3
(https://github.com/themuffinator/fnTech3), GPL-2.0-or-later.
===========================================================================
*/
#include "shared/shared.h"
#include "client/video.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static int64_t vid_non_negative(int value)
{
    return value > 0 ? (int64_t)value : 0;
}

int VID_SaturateInt64ToInt(int64_t value)
{
    if (value < (int64_t)INT_MIN)
        return INT_MIN;
    if (value > (int64_t)INT_MAX)
        return INT_MAX;
    return (int)value;
}

float VID_NormalizeDpiScale(float raw_scale)
{
    if (!isfinite(raw_scale) || raw_scale <= 0.0f)
        return 1.0f;
    if (raw_scale < 1.0f)
        return 1.0f;
    if (raw_scale > 10.0f)
        return 10.0f;
    return raw_scale;
}

int VID_RoundDpiScale(float raw_scale)
{
    int rounded = (int)(VID_NormalizeDpiScale(raw_scale) + 0.5f);
    if (rounded < 1)
        return 1;
    if (rounded > 10)
        return 10;
    return rounded;
}

int VID_ComputeUnfocusedFpsCap(int unfocused_cvar, bool in_game)
{
    int cap = unfocused_cvar;
    if (cap < 0)
        cap = 0;
    else if (cap > 1000)
        cap = 1000;

    if (!in_game)
        return (cap > 0 && cap < 60) ? cap : 60;

    return cap;
}

/*
 * SDL and X11 persist the client-area origin, while display selection and
 * native move requests need the complete decorated window. Keep those
 * conversions in one overflow-safe place so every backend uses the same
 * coordinate contract.
 */
vid_window_pos_t VID_OuterOriginFromClient(vid_window_pos_t client_origin,
                                           vid_window_insets_t decorations)
{
    vid_window_pos_t out;
    out.x = VID_SaturateInt64ToInt((int64_t)client_origin.x - vid_non_negative(decorations.left));
    out.y = VID_SaturateInt64ToInt((int64_t)client_origin.y - vid_non_negative(decorations.top));
    return out;
}

vid_window_bounds_t VID_OuterBoundsFromClient(vid_window_pos_t client_origin,
                                              int client_width, int client_height,
                                              vid_window_insets_t decorations)
{
    vid_window_pos_t outer_origin = VID_OuterOriginFromClient(client_origin, decorations);
    vid_window_bounds_t out;
    out.x = outer_origin.x;
    out.y = outer_origin.y;
    out.width = VID_SaturateInt64ToInt(vid_non_negative(client_width)
                                       + vid_non_negative(decorations.left)
                                       + vid_non_negative(decorations.right));
    out.height = VID_SaturateInt64ToInt(vid_non_negative(client_height)
                                        + vid_non_negative(decorations.top)
                                        + vid_non_negative(decorations.bottom));
    return out;
}

static int64_t vid_constrain_axis(int64_t desired,
                                  int64_t bounds_origin, int64_t bounds_extent,
                                  int64_t content_extent,
                                  int64_t leading_inset, int64_t trailing_inset)
{
    const int64_t minimum = bounds_origin + leading_inset;
    const int64_t maximum = bounds_origin + bounds_extent - content_extent - trailing_inset;

    /*
     * An oversized window cannot fit completely. Keeping its leading frame on
     * screen is the recoverable choice: the title bar remains reachable.
     */
    if (maximum < minimum)
        return minimum;
    if (desired < minimum)
        return minimum;
    if (desired > maximum)
        return maximum;
    return desired;
}

vid_window_pos_t VID_ConstrainClientOrigin(vid_window_pos_t desired,
                                           int client_width, int client_height,
                                           vid_window_bounds_t usable,
                                           vid_window_insets_t decorations)
{
    if (usable.width <= 0 || usable.height <= 0)
        return desired;

    vid_window_pos_t out;
    out.x = VID_SaturateInt64ToInt(vid_constrain_axis(
        desired.x, usable.x, usable.width,
        vid_non_negative(client_width),
        vid_non_negative(decorations.left),
        vid_non_negative(decorations.right)));
    out.y = VID_SaturateInt64ToInt(vid_constrain_axis(
        desired.y, usable.y, usable.height,
        vid_non_negative(client_height),
        vid_non_negative(decorations.top),
        vid_non_negative(decorations.bottom)));
    return out;
}

vid_window_pos_t VID_CenterClientOrigin(int client_width, int client_height,
                                        vid_window_bounds_t usable,
                                        vid_window_insets_t decorations)
{
    if (usable.width <= 0 || usable.height <= 0)
        return (vid_window_pos_t){ 0, 0 };

    const int64_t left   = vid_non_negative(decorations.left);
    const int64_t top    = vid_non_negative(decorations.top);
    const int64_t right  = vid_non_negative(decorations.right);
    const int64_t bottom = vid_non_negative(decorations.bottom);
    const int64_t outer_w = vid_non_negative(client_width) + left + right;
    const int64_t outer_h = vid_non_negative(client_height) + top + bottom;

    const int64_t outer_x = (int64_t)usable.x + ((int64_t)usable.width - outer_w) / 2;
    const int64_t outer_y = (int64_t)usable.y + ((int64_t)usable.height - outer_h) / 2;

    vid_window_pos_t desired = {
        VID_SaturateInt64ToInt(outer_x + left),
        VID_SaturateInt64ToInt(outer_y + top)
    };
    return VID_ConstrainClientOrigin(desired, client_width, client_height, usable, decorations);
}

static vid_window_bounds_t vid_display_work_bounds(const vid_display_info_t *d)
{
    vid_window_bounds_t b;
    if (d->work_width > 0 && d->work_height > 0) {
        b.x = d->work_x;
        b.y = d->work_y;
        b.width = d->work_width;
        b.height = d->work_height;
    } else {
        b.x = d->x;
        b.y = d->y;
        b.width = d->width;
        b.height = d->height;
    }
    return b;
}

static vid_window_bounds_t vid_display_full_bounds(const vid_display_info_t *d)
{
    vid_window_bounds_t b;
    if (d->width > 0 && d->height > 0) {
        b.x = d->x;
        b.y = d->y;
        b.width = d->width;
        b.height = d->height;
    } else {
        b.x = d->work_x;
        b.y = d->work_y;
        b.width = d->work_width;
        b.height = d->work_height;
    }
    return b;
}

int VID_SelectDisplayForRect(vid_window_bounds_t rect,
                             const vid_display_info_t *displays,
                             int display_count,
                             int preferred_display)
{
    if (!displays || display_count <= 0)
        return -1;

    if (preferred_display >= 0 && preferred_display < display_count)
        return preferred_display;

    const int64_t rx1 = rect.x;
    const int64_t ry1 = rect.y;
    const int64_t rw = rect.width > 0 ? (int64_t)rect.width : 1;
    const int64_t rh = rect.height > 0 ? (int64_t)rect.height : 1;
    const int64_t rx2 = rx1 + rw;
    const int64_t ry2 = ry1 + rh;

    int best_overlap_idx = -1;
    int64_t best_area = 0;

    for (int i = 0; i < display_count; i++) {
        vid_window_bounds_t db = vid_display_full_bounds(&displays[i]);
        if (db.width <= 0 || db.height <= 0)
            continue;

        const int64_t dx1 = db.x;
        const int64_t dy1 = db.y;
        const int64_t dx2 = dx1 + db.width;
        const int64_t dy2 = dy1 + db.height;

        const int64_t ix = (rx2 < dx2 ? rx2 : dx2) - (rx1 > dx1 ? rx1 : dx1);
        const int64_t iy = (ry2 < dy2 ? ry2 : dy2) - (ry1 > dy1 ? ry1 : dy1);
        if (ix > 0 && iy > 0) {
            const int64_t area = ix * iy;
            if (area > best_area ||
                (area == best_area && best_overlap_idx >= 0 &&
                 displays[i].primary && !displays[best_overlap_idx].primary)) {
                best_area = area;
                best_overlap_idx = i;
            }
        }
    }

    if (best_overlap_idx >= 0)
        return best_overlap_idx;

    /*
     * No monitor overlaps the window (e.g. a disconnected side monitor or
     * saved coordinates pushed off an edge). Choose the nearest monitor by
     * squared distance from the rectangle center to each monitor's bounds,
     * breaking exact ties in favor of the primary display.
     */
    const double cx = (double)rx1 + (double)rw * 0.5;
    const double cy = (double)ry1 + (double)rh * 0.5;
    int best_nearest_idx = -1;
    double best_dist2 = 0.0;

    for (int i = 0; i < display_count; i++) {
        vid_window_bounds_t db = vid_display_full_bounds(&displays[i]);
        if (db.width <= 0 || db.height <= 0)
            continue;

        const double dx1 = (double)db.x;
        const double dy1 = (double)db.y;
        const double dx2 = dx1 + (double)db.width;
        const double dy2 = dy1 + (double)db.height;

        const double gx = cx < dx1 ? (dx1 - cx) : (cx > dx2 ? (cx - dx2) : 0.0);
        const double gy = cy < dy1 ? (dy1 - cy) : (cy > dy2 ? (cy - dy2) : 0.0);
        const double dist2 = gx * gx + gy * gy;

        if (best_nearest_idx < 0 || dist2 < best_dist2 ||
            (dist2 == best_dist2 && displays[i].primary && !displays[best_nearest_idx].primary)) {
            best_dist2 = dist2;
            best_nearest_idx = i;
        }
    }

    if (best_nearest_idx >= 0)
        return best_nearest_idx;

    for (int i = 0; i < display_count; i++) {
        if (displays[i].primary)
            return i;
    }

    return 0;
}

vid_window_pos_t VID_ConstrainWindowToDisplays(vid_window_pos_t desired_client_origin,
                                               int client_width, int client_height,
                                               vid_window_insets_t decorations,
                                               const vid_display_info_t *displays,
                                               int display_count,
                                               int preferred_display,
                                               int *selected_display_out)
{
    if (selected_display_out)
        *selected_display_out = -1;

    if (!displays || display_count <= 0)
        return desired_client_origin;

    vid_window_bounds_t outer = VID_OuterBoundsFromClient(
        desired_client_origin, client_width, client_height, decorations);
    int idx = VID_SelectDisplayForRect(outer, displays, display_count, preferred_display);
    if (idx < 0)
        return desired_client_origin;

    if (selected_display_out)
        *selected_display_out = idx;

    vid_window_bounds_t usable = vid_display_work_bounds(&displays[idx]);
    return VID_ConstrainClientOrigin(desired_client_origin, client_width, client_height,
                                     usable, decorations);
}

vid_window_pos_t VID_CenterWindowOnDisplay(int client_width, int client_height,
                                           vid_window_insets_t decorations,
                                           const vid_display_info_t *displays,
                                           int display_count,
                                           int preferred_display,
                                           int *selected_display_out)
{
    if (selected_display_out)
        *selected_display_out = -1;

    if (!displays || display_count <= 0)
        return (vid_window_pos_t){ 0, 0 };

    int idx = -1;
    if (preferred_display >= 0 && preferred_display < display_count) {
        idx = preferred_display;
    } else {
        for (int i = 0; i < display_count; i++) {
            if (displays[i].primary) {
                idx = i;
                break;
            }
        }
        if (idx < 0)
            idx = 0;
    }

    if (selected_display_out)
        *selected_display_out = idx;

    vid_window_bounds_t usable = vid_display_work_bounds(&displays[idx]);
    return VID_CenterClientOrigin(client_width, client_height, usable, decorations);
}

void VID_SortDisplaysPrimaryFirst(vid_display_info_t *displays, int count)
{
    if (!displays || count <= 0)
        return;

    int primary_idx = -1;
    for (int i = 0; i < count; i++) {
        if (displays[i].primary) {
            primary_idx = i;
            break;
        }
    }

    if (primary_idx > 0) {
        vid_display_info_t primary = displays[primary_idx];
        memmove(&displays[1], &displays[0], (size_t)primary_idx * sizeof(displays[0]));
        displays[0] = primary;
    } else if (primary_idx < 0) {
        displays[0].primary = true;
    }

    for (int i = 0; i < count; i++)
        displays[i].index = i;
}

bool VID_ShouldUseExclusiveFullscreen(vid_display_mode_t requested_mode,
                                      const vid_mode_desc_t *requested_fullscreen,
                                      const vid_mode_desc_t *desktop_mode,
                                      int explicit_refresh_rate,
                                      bool platform_allows_exclusive)
{
    if (!platform_allows_exclusive || requested_mode != VID_MODE_EXCLUSIVE || !requested_fullscreen)
        return false;

    if (requested_fullscreen->width <= 0 || requested_fullscreen->height <= 0)
        return false;

    if (!desktop_mode || desktop_mode->width <= 0 || desktop_mode->height <= 0)
        return true;

    const int target_refresh = explicit_refresh_rate > 0
        ? explicit_refresh_rate
        : requested_fullscreen->refresh_rate;

    if (requested_fullscreen->width == desktop_mode->width &&
        requested_fullscreen->height == desktop_mode->height) {
        if (target_refresh <= 0)
            return false;
        if (desktop_mode->refresh_rate > 0 && target_refresh == desktop_mode->refresh_rate)
            return false;
    }

    return true;
}

static bool vid_resize_deadline_reached(uint32_t now_ms, uint32_t deadline_ms)
{
    return (uint32_t)(now_ms - deadline_ms) < 0x80000000u;
}

void VID_ResizeScheduler_Reset(vid_resize_scheduler_t *sched)
{
    if (!sched)
        return;
    memset(sched, 0, sizeof(*sched));
}

bool VID_ResizeScheduler_Notify(vid_resize_scheduler_t *sched, uint32_t now_ms,
                                int width, int height, int flags, bool preserve_window)
{
    if (!sched || width < 4 || height < 4)
        return false;

    sched->request.width = width;
    sched->request.height = height;
    sched->request.flags = flags;
    sched->request.preserve_window = sched->pending
        ? (sched->request.preserve_window && preserve_window)
        : preserve_window;
    sched->deadline = now_ms + VID_RESIZE_DEBOUNCE_MS;
    sched->pending = true;
    return true;
}

void VID_ResizeScheduler_Complete(vid_resize_scheduler_t *sched, uint32_t now_ms)
{
    if (sched && sched->pending)
        sched->deadline = now_ms;
}

bool VID_ResizeScheduler_ConsumeIfReady(vid_resize_scheduler_t *sched, uint32_t now_ms,
                                        vid_resize_request_t *out_request)
{
    if (!sched || !sched->pending || !out_request ||
        !vid_resize_deadline_reached(now_ms, sched->deadline))
        return false;

    *out_request = sched->request;
    VID_ResizeScheduler_Reset(sched);
    return true;
}

bool VID_ResizeScheduler_Pending(const vid_resize_scheduler_t *sched)
{
    return sched && sched->pending;
}

void VID_ClampWindowRectToWorkAreas(vrect_t *rc,
                                    const vid_display_info_t *displays,
                                    int display_count,
                                    int preferred_display)
{
    if (!rc || !displays || display_count <= 0)
        return;

    vid_window_bounds_t rect = {
        rc->x,
        rc->y,
        rc->width > 0 ? rc->width : 1,
        rc->height > 0 ? rc->height : 1
    };

    int idx = VID_SelectDisplayForRect(rect, displays, display_count, preferred_display);
    if (idx < 0)
        return;

    vid_window_bounds_t usable = vid_display_work_bounds(&displays[idx]);
    if (usable.width <= 0 || usable.height <= 0)
        return;

    if (rc->width > usable.width)
        rc->width = usable.width;
    if (rc->height > usable.height)
        rc->height = usable.height;

    vid_window_pos_t clamped = VID_ConstrainClientOrigin(
        (vid_window_pos_t){ rc->x, rc->y },
        rc->width, rc->height,
        usable,
        (vid_window_insets_t){ 0, 0, 0, 0 });
    rc->x = clamped.x;
    rc->y = clamped.y;
}

bool VID_ShouldUseHardwareGamma(int vid_hwgamma_val, int r_ignorehwgamma_val)
{
    return vid_hwgamma_val != 0 && r_ignorehwgamma_val == 0;
}

bool VID_ShouldInhibitScreenSaver(int inhibit_cvar, bool focused, bool minimized)
{
    return inhibit_cvar != 0 && focused && !minimized;
}

bool VID_ShouldMinimizeOnFocusLoss(int policy_cvar, int display_count,
                                   bool exclusive_fullscreen)
{
    if (!exclusive_fullscreen)
        return false;
    if (policy_cvar == 0)
        return false;
    if (policy_cvar > 0)
        return true;
    return display_count <= 1;
}

int VID_NextDisplayIndex(int current_display, int display_count)
{
    if (display_count <= 1)
        return 0;
    if (current_display < 0 || current_display >= display_count)
        return 0;
    return (current_display + 1) % display_count;
}

int VID_PrevDisplayIndex(int current_display, int display_count)
{
    if (display_count <= 1)
        return 0;
    if (current_display < 0 || current_display >= display_count)
        return 0;
    return (current_display + display_count - 1) % display_count;
}

bool VID_ShouldEnableHdrOutput(int hdr_cvar, bool os_hdr_enabled)
{
    if (hdr_cvar == 1)
        return true;
    if (hdr_cvar >= 2)
        return os_hdr_enabled;
    return false;
}

float VID_ResolvePaperWhiteNits(float paper_white_cvar, float os_sdr_white_nits)
{
    float chosen = 200.0f;
    if (isfinite(paper_white_cvar) && paper_white_cvar > 0.0f) {
        chosen = paper_white_cvar;
    } else if (isfinite(os_sdr_white_nits) && os_sdr_white_nits > 0.0f) {
        chosen = os_sdr_white_nits;
    }
    if (chosen < 80.0f)
        chosen = 80.0f;
    if (chosen > 500.0f)
        chosen = 500.0f;
    return chosen;
}

bool VID_ShouldThrottleOccluded(bool occluded, bool minimized, bool focused)
{
    if (minimized)
        return true;
    return occluded && !focused;
}

bool VID_FormatWindowGeometry(int width, int height, bool include_pos,
                              int x, int y, char *out, size_t out_size)
{
    if (!out || out_size == 0)
        return false;
    if (width < 320 || width > 16384 || height < 240 || height > 16384)
        return false;

    int written;
    if (include_pos)
        written = snprintf(out, out_size, "%dx%d%+d%+d", width, height, x, y);
    else
        written = snprintf(out, out_size, "%dx%d", width, height);
    return written > 0 && (size_t)written < out_size;
}
