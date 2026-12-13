/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2 and is distributed under the terms of the GNU
General Public License, version 2 or (at your option) any later version.
===========================================================================
*/
#include "shared/shared.h"
#include "client/video.h"

void VID_ClampWindowRectToWorkAreas(vrect_t *rc,
                                    const vid_display_info_t *displays,
                                    int display_count,
                                    int preferred_display)
{
    if (!rc || !displays || display_count <= 0)
        return;

    const vid_display_info_t *target = NULL;
    if (preferred_display >= 0 && preferred_display < display_count) {
        target = &displays[preferred_display];
    } else {
        int64_t best_area = -1;
        int rx1 = rc->x;
        int ry1 = rc->y;
        int rx2 = rc->x + max(rc->width, 1);
        int ry2 = rc->y + max(rc->height, 1);

        for (int i = 0; i < display_count; i++) {
            const vid_display_info_t *d = &displays[i];
            int dx1 = d->work_width > 0 ? d->work_x : d->x;
            int dy1 = d->work_height > 0 ? d->work_y : d->y;
            int dx2 = dx1 + (d->work_width > 0 ? d->work_width : d->width);
            int dy2 = dy1 + (d->work_height > 0 ? d->work_height : d->height);

            int ix = min(rx2, dx2) - max(rx1, dx1);
            int iy = min(ry2, dy2) - max(ry1, dy1);
            if (ix > 0 && iy > 0) {
                int64_t area = (int64_t)ix * (int64_t)iy;
                if (area > best_area) {
                    best_area = area;
                    target = d;
                }
            }
        }

        if (!target) {
            for (int i = 0; i < display_count; i++) {
                if (displays[i].primary) {
                    target = &displays[i];
                    break;
                }
            }
            if (!target)
                target = &displays[0];
        }
    }

    int wx = target->work_width > 0 ? target->work_x : target->x;
    int wy = target->work_height > 0 ? target->work_y : target->y;
    int ww = target->work_width > 0 ? target->work_width : target->width;
    int wh = target->work_height > 0 ? target->work_height : target->height;

    if (ww <= 0 || wh <= 0)
        return;

    if (rc->width > ww)
        rc->width = ww;
    if (rc->height > wh)
        rc->height = wh;

    int max_x = wx + max(0, ww - rc->width);
    int max_y = wy + max(0, wh - rc->height);

    if (rc->x < wx)
        rc->x = wx;
    else if (rc->x > max_x)
        rc->x = max_x;

    if (rc->y < wy)
        rc->y = wy;
    else if (rc->y > max_y)
        rc->y = max_y;
}

bool VID_ShouldUseHardwareGamma(int vid_hwgamma_val, int r_ignorehwgamma_val)
{
    return vid_hwgamma_val != 0 && r_ignorehwgamma_val == 0;
}
