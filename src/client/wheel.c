/*
Copyright (C) 1997-2001 Id Software, Inc.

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
 * Quake II Rerelease weapon/inventory wheels and multi-mode weapon bar.
 * Geometry constants, animation cvars, drop UX, and weapon bar modes are
 * adapted from WORR (GPL-2.0-or-later) and refined for fnTech2 with:
 *   - canonical 768px wheel-space input (resolution and hud_scale independent)
 *   - wide (ultrawide 16:9 action-zone) and tall/narrow aspect-ratio clamping
 *   - hardware-accelerated anti-aliased directional arrow sprite
 *   - language-independent drop_index for weapons, ammo, and droppable items
 *   - IF_POWERUP_WHEEL weapon support (e.g., CTF grapple) on inventory wheel
 *   - min_ammo / infinite-ammo handling and unavailable shading
 *   - singleplayer-only slow-motion decoupled from universal wheel DOF blend
 */

#include "client.h"
#include "common/loc.h"

#define WEAPON_BAR_DISABLED       0
#define WEAPON_BAR_STATIC_LEFT    1
#define WEAPON_BAR_STATIC_RIGHT   2
#define WEAPON_BAR_STATIC_CENTER  3
#define WEAPON_BAR_TIMED_Q3       4
#define WEAPON_BAR_TIMED_Q2R      5

#define CAROUSEL_ICON_SIZE        (24 + 2)
#define CAROUSEL_PAD              2
#define WEAPON_BAR_SIDE_CENTER_Y  0.5f
#define WEAPON_BAR_CENTER_FRAC_Y  0.79f
#define WEAPON_BAR_STATIC_SCALE   0.5f
#define WEAPON_BAR_NAME_OFFSET    22
#define WEAPON_BAR_TILE_INSET     2
#define WEAPON_BAR_TILE_BG        COLOR_RGBA(96, 96, 96, 160)

/* Q2RE gfx/weaponwheel.png (768x768) exact ring geometry:
 *   inner dark circle: r = 0..144
 *   icon band:         r = 144..256 (center at 200)
 *   drop shadow:       r = 256..347 (transparent outer padding: 37px per side) */
#define WHEEL_PADDING                  74
#define WHEEL_DEADZONE_RADIUS          144.0f
#define WHEEL_ITEM_RADIUS              200.0f
#define WHEEL_CURSOR_RADIUS            256.0f
#define WHEEL_REFERENCE_SIZE           700.0f
#define WHEEL_REFERENCE_HEIGHT         1440.0f
#define WHEEL_REFERENCE_CVAR           175.0f
#define WHEEL_ICON_BASE_SCALE          1.5f
#define WHEEL_CENTER_COUNT_HEIGHT_FRAC 0.085f
#define WHEEL_MOUSE_CANONICAL_GAIN     1.6f

#define WHEEL_ARROW_TEX_W              128
#define WHEEL_ARROW_TEX_H              128
#define WHEEL_ARROW_TRI_TOP            32.0f
#define WHEEL_ARROW_TRI_BOTTOM         96.0f
#define WHEEL_ARROW_TRI_HEIGHT         (WHEEL_ARROW_TRI_BOTTOM - WHEEL_ARROW_TRI_TOP)

cvar_t *cl_weapon_bar;
static cvar_t *cl_weapon_bar_legacy;
static bool weapon_bar_alias_syncing;

static cvar_t *wc_screen_frac_y;
static cvar_t *wc_timeout;
static cvar_t *wc_lock_time;
static cvar_t *wc_ammo_scale;

static cvar_t *ww_ammo_size;
static cvar_t *ww_arrow_offset;
static cvar_t *ww_controller_exit_timeout;
static cvar_t *ww_deadzone_timeout;
static cvar_t *ww_hover_scale;
static cvar_t *ww_hover_time;
static cvar_t *ww_mouse_deadzone_speed;
static cvar_t *ww_mouse_sensitivity;
static cvar_t *ww_popout_amount;
static cvar_t *ww_popout_speed;
static cvar_t *ww_screen_frac_x;
static cvar_t *ww_screen_frac_y;
static cvar_t *ww_size;
static cvar_t *ww_timer_speed;
static cvar_t *ww_unavailable_shade_value;
static cvar_t *ww_underpic_nudge_amount;

static int weapon_bar_last_mode = WEAPON_BAR_TIMED_Q2R;
static unsigned int wheel_last_update_ms;

static void CL_WeaponBar_Close(void);
static void CL_WeaponBar_Cycle(int offset);

static bool wheel_cgame_supported(void)
{
    return cls.state == ca_active &&
           cl.game_api == Q2PROTO_GAME_RERELEASE &&
           cgame &&
           cgame->GetOwnedWeaponWheelWeapons &&
           cgame->GetWeaponWheelAmmoCount &&
           cgame->GetPowerupWheelCount;
}

static bool wheel_player_can_interact(void)
{
    if (!wheel_cgame_supported() || !cl.frame.valid)
        return false;

    if (cls.key_dest & (KEY_MENU | KEY_CONSOLE))
        return false;

    int pm_type = cl.frame.ps.pmove.pm_type;
    if (pm_type == PM_DEAD || pm_type == PM_GIB || pm_type == PM_FREEZE)
        return false;

    if (cl.frame.ps.stats[STAT_LAYOUTS] & LAYOUTS_INTERMISSION)
        return false;

    return true;
}

static int wheel_get_ammo_count(int ammo_index)
{
    if (!wheel_cgame_supported())
        return 0;

    if (ammo_index < 0 || ammo_index >= cl.wheel_data.num_ammo)
        return 0;

    return cgame->GetWeaponWheelAmmoCount(&cl.frame.ps, ammo_index);
}

static bool wheel_weapon_has_ammo(const cl_wheel_weapon_t *weapon)
{
    if (!weapon)
        return false;

    if (weapon->ammo_index < 0)
        return true;

    int count = wheel_get_ammo_count(weapon->ammo_index);
    if (count < 0)
        return true; // AMMO_VALUE_INFINITE

    int required = max(0, weapon->min_ammo);
    return count >= required;
}

static bool wheel_powerup_has_ammo(const cl_wheel_powerup_t *powerup)
{
    if (!powerup)
        return false;

    if (powerup->ammo_index < 0)
        return true;

    int count = wheel_get_ammo_count(powerup->ammo_index);
    return count != 0; // < 0 is infinite, > 0 has charges
}

static bool wheel_localize_fallback(const char *token, const char *fallback, char *out, size_t out_size)
{
    if (!out || out_size == 0)
        return false;

    out[0] = '\0';
    if (token && *token) {
        Loc_Localize(token, false, NULL, 0, out, out_size);
        if (out[0] && out[0] != '$' && strcmp(out, token) != 0)
            return true;
    }

    if (fallback && *fallback) {
        Q_strlcpy(out, fallback, out_size);
        return true;
    }

    return out[0] != '\0';
}

/* ============================================================================
 * TEXT & NUMBER RENDERING HELPERS
 * ============================================================================ */

static bool wheel_kfont_can_draw(const char *text)
{
    if (!scr.kfont.pic || scr.kfont.line_height == 0 || !text || !*text)
        return false;

    for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
        if (*p < KFONT_ASCII_MIN || *p > KFONT_ASCII_MAX)
            return false;
        if (!SCR_KFontLookup(&scr.kfont, *p))
            return false;
    }

    return true;
}

static int wheel_measure_text(const char *text, float target_h)
{
    if (!text || !*text)
        return 0;

    if (target_h <= 0.0f)
        target_h = (float)CONCHAR_HEIGHT;

    if (wheel_kfont_can_draw(text)) {
        float kscale = target_h / (float)scr.kfont.line_height;
        float width = 0.0f;
        for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
            const kfont_char_t *ch = SCR_KFontLookup(&scr.kfont, *p);
            if (ch)
                width += ch->w * kscale;
        }
        return max(1, Q_rint(width));
    }

    float scale = target_h / (float)CONCHAR_HEIGHT;
    int char_w = max(1, Q_rint(CONCHAR_WIDTH * scale));
    return (int)strlen(text) * char_w;
}

static void wheel_draw_text(int x, int y, float target_h, int flags, color_t color, const char *text)
{
    if (!text || !*text || color.a == 0)
        return;

    if (target_h <= 0.0f)
        target_h = (float)CONCHAR_HEIGHT;

    if (wheel_kfont_can_draw(text)) {
        float kscale = target_h / (float)scr.kfont.line_height;
        int total_w = wheel_measure_text(text, target_h);

        if ((flags & UI_CENTER) == UI_CENTER) {
            x -= total_w / 2;
        } else if (flags & UI_RIGHT) {
            x -= total_w;
        }

        float cursor_x = (float)x;
        int shadow_ofs = max(1, Q_rint(kscale));
        color_t shadow_color = COLOR_RGBA(0, 0, 0, color.a);

        for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
            const kfont_char_t *ch = SCR_KFontLookup(&scr.kfont, *p);
            if (!ch)
                continue;

            int gw = max(1, Q_rint(ch->w * kscale));
            int gh = max(1, Q_rint(ch->h * kscale));
            float s1 = ch->x * scr.kfont.sw;
            float t1 = ch->y * scr.kfont.sh;
            float s2 = s1 + (ch->w * scr.kfont.sw);
            float t2 = t1 + (ch->h * scr.kfont.sh);
            int gx = Q_rint(cursor_x);

            if (flags & UI_DROPSHADOW) {
                R_DrawStretchSubPic(gx + shadow_ofs, y + shadow_ofs, gw, gh,
                                    s1, t1, s2, t2, shadow_color, scr.kfont.pic);
            }
            R_DrawStretchSubPic(gx, y, gw, gh, s1, t1, s2, t2, color, scr.kfont.pic);
            cursor_x += ch->w * kscale;
        }
        return;
    }

    float scale = target_h / (float)CONCHAR_HEIGHT;
    int char_w = max(1, Q_rint(CONCHAR_WIDTH * scale));
    int char_h = max(1, Q_rint(CONCHAR_HEIGHT * scale));
    int len = (int)strlen(text);

    if ((flags & UI_CENTER) == UI_CENTER) {
        x -= (len * char_w) / 2;
    } else if (flags & UI_RIGHT) {
        x -= len * char_w;
    }

    for (int i = 0; i < len; i++, x += char_w) {
        R_DrawStretchChar(x, y, char_w, char_h, flags, (unsigned char)text[i], color, scr.font_pic);
    }
}

static void wheel_draw_scaled_string(int x, int y, float scale, int flags, color_t color, const char *text)
{
    if (scale <= 0.0f)
        scale = 1.0f;

    wheel_draw_text(x, y, CONCHAR_HEIGHT * scale, flags, color, text);
}

static void wheel_draw_count(int x, int y, float scale, int flags, color_t color, int value)
{
    char buffer[16];

    Q_snprintf(buffer, sizeof(buffer), "%i", value);
    wheel_draw_scaled_string(x, y, scale, flags, color, buffer);
}

static void wheel_draw_sb_number(int x, int y, float height, float alpha, int value, bool alt)
{
    char buffer[16];
    int len = Q_scnprintf(buffer, sizeof(buffer), "%i", value);
    if (len <= 0)
        return;

    qhandle_t *digits = scr.sb_pics[alt ? 1 : 0];
    int digit_w = 0, digit_h = 0;
    if (digits[0])
        R_GetPicSize(&digit_w, &digit_h, digits[0]);

    if (digit_w <= 0 || digit_h <= 0) {
        color_t color = COLOR_SETA_F(alt ? COLOR_RED : COLOR_WHITE, alpha);
        int text_h = max(1, Q_rint(height));
        wheel_draw_text(x, y - (text_h / 2), (float)text_h, UI_CENTER | UI_DROPSHADOW, color, buffer);
        return;
    }

    float scale = (height > 0.0f) ? (height / (float)digit_h) : 1.0f;
    int draw_w = max(1, Q_rint(digit_w * scale));
    int draw_h = max(1, Q_rint(digit_h * scale));
    int draw_x = x - (draw_w * len) / 2;
    int draw_y = y - (draw_h / 2);
    color_t color = COLOR_SETA_F(COLOR_WHITE, alpha);

    for (int i = 0; i < len; i++) {
        char c = buffer[i];
        int frame;

        if (c == '-')
            frame = STAT_MINUS;
        else if (c >= '0' && c <= '9')
            frame = c - '0';
        else
            continue;

        if (digits[frame])
            R_DrawStretchPic(draw_x, draw_y, draw_w, draw_h, color, digits[frame]);
        draw_x += draw_w;
    }
}

static void wheel_draw_pic_shadow_color(int x, int y, int w, int h, qhandle_t pic, int shadow_offset, color_t color)
{
    if (!pic || w <= 0 || h <= 0 || color.a == 0)
        return;

    color_t shadow = COLOR_RGBA(0, 0, 0, color.a);
    R_DrawStretchPic(x + shadow_offset, y + shadow_offset, w, h, shadow, pic);
    R_DrawStretchPic(x, y, w, h, color, pic);
}

static void wheel_draw_pic_shadow_alpha(int x, int y, int w, int h, qhandle_t pic, int shadow_offset, float alpha)
{
    wheel_draw_pic_shadow_color(x, y, w, h, pic, shadow_offset, COLOR_SETA_F(COLOR_WHITE, alpha));
}

/* ============================================================================
 * PROCEDURAL ANTI-ALIASED DIRECTIONAL ARROW SPRITE
 * ============================================================================ */

static void wheel_sample_triangle_pass(float px, float py,
                                       float tip_x, float tip_y,
                                       float base_y, float half_w,
                                       float alpha_scale,
                                       float *out_r, float *out_g, float *out_b, float *out_a)
{
    float h = base_y - tip_y;
    if (h <= 0.0f || py < tip_y || py > base_y)
        return;

    float t = (py - tip_y) / h; // 0 at tip (white), 1 at base (#434343)
    float span = half_w * t;
    if (fabsf(px - tip_x) > span)
        return;

    float shade = 255.0f * (1.0f - t) + 67.0f * t; // 0xFF -> 0x43
    float a = alpha_scale;

    // Porter-Duff source-over compositing
    float inv_a = 1.0f - a;
    *out_r = shade * a + (*out_r) * inv_a;
    *out_g = shade * a + (*out_g) * inv_a;
    *out_b = shade * a + (*out_b) * inv_a;
    *out_a = a + (*out_a) * inv_a;
}

static qhandle_t wheel_create_arrow_pic(void)
{
    byte *pixels = Z_Mallocz((size_t)WHEEL_ARROW_TEX_W * WHEEL_ARROW_TEX_H * 4);
    const float tip_x = WHEEL_ARROW_TEX_W * 0.5f;
    const float tip_y = WHEEL_ARROW_TRI_TOP;
    const float base_y = WHEEL_ARROW_TRI_BOTTOM;
    const float half_w = WHEEL_ARROW_TRI_HEIGHT * 0.65f; // sleek directional chevron
    const float soft_scale = 1.12f;
    const float soft_base_y = tip_y + WHEEL_ARROW_TRI_HEIGHT * soft_scale;
    const float soft_half_w = half_w * soft_scale;
    const int grid = 4;

    for (int y = 0; y < WHEEL_ARROW_TEX_H; y++) {
        for (int x = 0; x < WHEEL_ARROW_TEX_W; x++) {
            float sum_r = 0.0f, sum_g = 0.0f, sum_b = 0.0f, sum_a = 0.0f;

            for (int sy = 0; sy < grid; sy++) {
                for (int sx = 0; sx < grid; sx++) {
                    float px = (float)x + ((float)sx + 0.5f) / (float)grid;
                    float py = (float)y + ((float)sy + 0.5f) / (float)grid;
                    float sr = 0.0f, sg = 0.0f, sb = 0.0f, sa = 0.0f;

                    wheel_sample_triangle_pass(px, py, tip_x, tip_y, soft_base_y, soft_half_w,
                                               0.35f, &sr, &sg, &sb, &sa);
                    wheel_sample_triangle_pass(px, py, tip_x, tip_y, base_y, half_w,
                                               1.0f, &sr, &sg, &sb, &sa);

                    sum_r += sr;
                    sum_g += sg;
                    sum_b += sb;
                    sum_a += sa;
                }
            }

            float inv_samples = 1.0f / (float)(grid * grid);
            float avg_a = sum_a * inv_samples;
            byte *dst = &pixels[(y * WHEEL_ARROW_TEX_W + x) * 4];
            if (avg_a > 0.0001f) {
                float unpremul = 1.0f / avg_a;
                dst[0] = (byte)Q_clipf(sum_r * inv_samples * unpremul, 0.0f, 255.0f);
                dst[1] = (byte)Q_clipf(sum_g * inv_samples * unpremul, 0.0f, 255.0f);
                dst[2] = (byte)Q_clipf(sum_b * inv_samples * unpremul, 0.0f, 255.0f);
                dst[3] = (byte)Q_clipf(avg_a * 255.0f, 0.0f, 255.0f);
            }
        }
    }

    qhandle_t handle = R_RegisterRawImage("_fntech2_wheel_arrow",
                                          WHEEL_ARROW_TEX_W, WHEEL_ARROW_TEX_H,
                                          pixels, IT_PIC,
                                          IF_PERMANENT | IF_TRANSPARENT | IF_NOSCRAP);
    Z_Free(pixels);
    return handle;
}

static void wheel_draw_arrow(float center_x, float center_y, float angle, const vec2_t dir,
                             float offset, float size, float alpha)
{
    if (!scr.wheel_arrow || alpha <= 0.0f)
        return;

    float height = max(2.0f, size);
    float scale_to_tex = height / WHEEL_ARROW_TRI_HEIGHT;
    int quad_w = max(1, Q_rint(WHEEL_ARROW_TEX_W * scale_to_tex));
    int quad_h = max(1, Q_rint(WHEEL_ARROW_TEX_H * scale_to_tex));

    // Texture center (64, 64) sits midway between tip (32) and base (96).
    // Place the tip cleanly at `offset` (just inside the r=144 inner rim).
    float center_dist = offset - (height * 0.5f);
    int draw_x = Q_rint(center_x + dir[0] * center_dist);
    int draw_y = Q_rint(center_y + dir[1] * center_dist);

    R_DrawStretchRotatePic(draw_x, draw_y, quad_w, quad_h,
                           COLOR_SETA_F(COLOR_WHITE, alpha),
                           angle, 0, 0, scr.wheel_arrow);
}

/* ============================================================================
 * MULTI-MODE WEAPON BAR / CAROUSEL
 * ============================================================================ */

static void weapon_bar_alias_changed(cvar_t *self)
{
    if (weapon_bar_alias_syncing)
        return;

    weapon_bar_alias_syncing = true;
    if (self == cl_weapon_bar && cl_weapon_bar_legacy) {
        Cvar_SetByVar(cl_weapon_bar_legacy, cl_weapon_bar->string, FROM_CODE);
    } else if (self == cl_weapon_bar_legacy && cl_weapon_bar) {
        Cvar_SetByVar(cl_weapon_bar, cl_weapon_bar_legacy->string, FROM_CODE);
    }
    weapon_bar_alias_syncing = false;
}

static int weapon_bar_clamp_mode(int mode)
{
    if (mode < WEAPON_BAR_DISABLED || mode > WEAPON_BAR_TIMED_Q2R)
        return WEAPON_BAR_TIMED_Q2R;

    return mode;
}

static int weapon_bar_get_mode(void)
{
    if (!cl_weapon_bar)
        return WEAPON_BAR_TIMED_Q2R;

    return weapon_bar_clamp_mode(cl_weapon_bar->integer);
}

static void weapon_bar_apply_mode(int mode)
{
    if (mode == weapon_bar_last_mode)
        return;

    cl.carousel.state = WHEEL_CLOSED;
    cl.carousel.selected = -1;
    cl.carousel.close_time = 0;
    weapon_bar_last_mode = mode;
}

static void CL_WeaponBar_Close(void)
{
    cl.carousel.state = WHEEL_CLOSED;
}

static void weapon_bar_get_safe_rect(int view_w, int view_h, int *out_x, int *out_y, int *out_w, int *out_h)
{
    float safe_frac = SCR_GetSafeZoneFrac();
    int inset_x = max(0, Q_rint(view_w * safe_frac));
    int inset_y = max(0, Q_rint(view_h * safe_frac));
    int safe_w = max(0, view_w - (inset_x * 2));
    int safe_h = max(0, view_h - (inset_y * 2));

    if (out_x)
        *out_x = inset_x;
    if (out_y)
        *out_y = inset_y;
    if (out_w)
        *out_w = safe_w;
    if (out_h)
        *out_h = safe_h;
}

static int weapon_bar_clamp_start(int start, int size, int min_pos, int max_pos)
{
    int max_start = max(min_pos, max_pos - size);

    if (start < min_pos)
        return min_pos;
    if (start > max_start)
        return max_start;

    return start;
}

static void weapon_bar_get_scaled_size(qhandle_t pic, float scale, int *out_w, int *out_h)
{
    int w = 0, h = 0;

    if (pic)
        R_GetPicSize(&w, &h, pic);
    if (w <= 0)
        w = CAROUSEL_ICON_SIZE;
    if (h <= 0)
        h = CAROUSEL_ICON_SIZE;
    if (scale <= 0.0f)
        scale = 1.0f;

    if (out_w)
        *out_w = max(1, Q_rint(w * scale));
    if (out_h)
        *out_h = max(1, Q_rint(h * scale));
}

static void weapon_bar_draw_pic_scaled(int x, int y, qhandle_t pic, float scale,
                                       int shadow_offset, bool available,
                                       int *out_w, int *out_h)
{
    int draw_w = 0, draw_h = 0;
    int offset = max(1, Q_rint(shadow_offset * scale));
    color_t color = COLOR_WHITE;

    if (!available) {
        int shade = ww_unavailable_shade_value ? Q_clip(ww_unavailable_shade_value->integer, 0, 255) : 80;
        color = COLOR_RGB(shade, shade, shade);
    }

    weapon_bar_get_scaled_size(pic, scale, &draw_w, &draw_h);
    wheel_draw_pic_shadow_color(x, y, draw_w, draw_h, pic, offset, color);

    if (out_w)
        *out_w = draw_w;
    if (out_h)
        *out_h = draw_h;
}

static void weapon_bar_draw_selection_scaled(int icon_x, int icon_y, int icon_w, int icon_h, float scale)
{
    if (!scr.carousel_selected)
        return;

    int sel_w = 0, sel_h = 0;
    weapon_bar_get_scaled_size(scr.carousel_selected, scale, &sel_w, &sel_h);
    if (sel_w <= 0 || sel_h <= 0)
        return;

    int sel_x = icon_x + ((icon_w - sel_w) / 2);
    int sel_y = icon_y + ((icon_h - sel_h) / 2);
    R_DrawStretchPic(sel_x, sel_y, sel_w, sel_h, COLOR_WHITE, scr.carousel_selected);
}

static color_t weapon_bar_count_color(const cl_wheel_weapon_t *weap, bool selected, int count)
{
    if (count <= weap->quantity_warn)
        return selected ? COLOR_RGB(255, 83, 83) : COLOR_RED;

    return selected ? COLOR_RGB(255, 255, 83) : COLOR_WHITE;
}

static int carousel_slot_compare(const void *a, const void *b)
{
    const struct {
        bool has_ammo;
        int data_id;
        int item_index;
        int sort_id;
    } *sa = a, *sb = b;

    if (sa->sort_id == sb->sort_id)
        return sa->item_index - sb->item_index;

    return sa->sort_id - sb->sort_id;
}

static void weapon_bar_set_selected_from_active(void)
{
    int active = cl.frame.ps.stats[STAT_ACTIVE_WEAPON];
    if (active >= 0 && active < cl.wheel_data.num_weapons)
        cl.carousel.selected = cl.wheel_data.weapons[active].item_index;
    else
        cl.carousel.selected = -1;
}

static bool CL_Carousel_Populate(bool prefer_active, bool strict_selection)
{
    if (!wheel_cgame_supported()) {
        cl.carousel.num_slots = 0;
        return false;
    }

    cl.carousel.num_slots = 0;

    uint32_t owned = cgame->GetOwnedWeaponWheelWeapons(&cl.frame.ps);

    for (int i = 0; i < cl.wheel_data.num_weapons; i++) {
        if (!(owned & BIT(i)))
            continue;
        if (cl.wheel_data.weapons[i].is_powerup)
            continue;
        if (cl.carousel.num_slots >= q_countof(cl.carousel.slots))
            break;

        const cl_wheel_weapon_t *weapon = &cl.wheel_data.weapons[i];
        cl.carousel.slots[cl.carousel.num_slots].data_id = i;
        cl.carousel.slots[cl.carousel.num_slots].has_ammo = wheel_weapon_has_ammo(weapon);
        cl.carousel.slots[cl.carousel.num_slots].item_index = weapon->item_index;
        cl.carousel.slots[cl.carousel.num_slots].sort_id = weapon->sort_id;
        cl.carousel.num_slots++;
    }

    if (!cl.carousel.num_slots)
        return false;

    qsort(cl.carousel.slots, cl.carousel.num_slots, sizeof(cl.carousel.slots[0]), carousel_slot_compare);

    if (prefer_active)
        weapon_bar_set_selected_from_active();

    size_t i = 0;
    if (cl.carousel.selected == -1) {
        cl.carousel.selected = cl.carousel.slots[0].item_index;
    } else {
        for (i = 0; i < cl.carousel.num_slots; i++) {
            if (cl.carousel.slots[i].item_index == cl.carousel.selected)
                break;
        }
    }

    if (i == cl.carousel.num_slots) {
        if (strict_selection)
            return false;

        cl.carousel.selected = cl.carousel.slots[0].item_index;
    }

    return true;
}

static void CL_Carousel_Open(void)
{
    if (cl.carousel.state == WHEEL_CLOSED)
        weapon_bar_set_selected_from_active();

    cl.carousel.state = WHEEL_OPEN;

    if (!CL_Carousel_Populate(false, true))
        CL_WeaponBar_Close();
}

static bool weapon_bar_advance_selection(int offset)
{
    if (cl.carousel.num_slots < 2)
        return false;

    for (size_t i = 0; i < cl.carousel.num_slots; i++) {
        if (cl.carousel.slots[i].item_index != cl.carousel.selected)
            continue;

        for (size_t n = 0; n < cl.carousel.num_slots - 1; n++) {
            int o = (int)i + (int)(n + 1) * offset;
            while (o < 0)
                o += (int)cl.carousel.num_slots;
            o %= (int)cl.carousel.num_slots;

            if (!cl.carousel.slots[o].has_ammo)
                continue;

            cl.carousel.selected = cl.carousel.slots[o].item_index;
            return true;
        }

        break;
    }

    return false;
}

typedef struct {
    int pad;
    int inset;
    int shadow_offset;
    int max_icon_w;
    int max_icon_h;
    int max_text_w;
    int char_h;
    int tile_w;
    int tile_h;
} weapon_bar_tile_metrics_t;

static void weapon_bar_get_static_tile_metrics(float scale, weapon_bar_tile_metrics_t *out)
{
    memset(out, 0, sizeof(*out));

    out->pad = max(1, Q_rint(CAROUSEL_PAD * scale));
    out->inset = max(1, Q_rint(WEAPON_BAR_TILE_INSET * scale));
    out->shadow_offset = max(1, Q_rint(2 * scale));
    out->char_h = max(1, Q_rint(CONCHAR_HEIGHT * scale));

    for (size_t i = 0; i < cl.carousel.num_slots; i++) {
        const cl_wheel_weapon_t *weap = &cl.wheel_data.weapons[cl.carousel.slots[i].data_id];
        int icon_w = 0, icon_h = 0;

        weapon_bar_get_scaled_size(weap->icons.wheel, scale, &icon_w, &icon_h);
        out->max_icon_w = max(out->max_icon_w, icon_w);
        out->max_icon_h = max(out->max_icon_h, icon_h);

        if (weap->ammo_index >= 0) {
            int count = wheel_get_ammo_count(weap->ammo_index);
            if (count >= 0) {
                char count_text[16];
                Q_snprintf(count_text, sizeof(count_text), "%i", count);
                out->max_text_w = max(out->max_text_w, wheel_measure_text(count_text, (float)out->char_h));
            }
        }
    }

    out->tile_w = out->max_icon_w + out->max_text_w + (out->pad + (out->inset * 2));
    out->tile_h = max(out->max_icon_h, out->char_h) + (out->inset * 2);
}

static void weapon_bar_draw_static_vertical(int selected_item, bool right_side)
{
    float scale = WEAPON_BAR_STATIC_SCALE;
    weapon_bar_tile_metrics_t metrics;
    int safe_x = 0, safe_y = 0, safe_w = 0, safe_h = 0;

    weapon_bar_get_static_tile_metrics(scale, &metrics);
    weapon_bar_get_safe_rect(scr.hud_width, scr.hud_height, &safe_x, &safe_y, &safe_w, &safe_h);

    int total_h = (int)cl.carousel.num_slots * metrics.tile_h +
                  max(0, (int)cl.carousel.num_slots - 1) * metrics.pad;
    if (safe_h > 8 && total_h > safe_h) {
        scale *= (float)safe_h / (float)total_h;
        weapon_bar_get_static_tile_metrics(scale, &metrics);
        total_h = (int)cl.carousel.num_slots * metrics.tile_h +
                  max(0, (int)cl.carousel.num_slots - 1) * metrics.pad;
    }

    int start_y = safe_y + Q_rint((float)safe_h * WEAPON_BAR_SIDE_CENTER_Y) - (total_h / 2);
    start_y = weapon_bar_clamp_start(start_y, total_h, safe_y, safe_y + safe_h);

    int start_x = right_side ? (safe_x + safe_w - metrics.tile_w) : safe_x;
    start_x = weapon_bar_clamp_start(start_x, metrics.tile_w, safe_x, safe_x + safe_w);
    int text_flags = UI_DROPSHADOW | (right_side ? UI_RIGHT : 0);

    for (size_t i = 0; i < cl.carousel.num_slots; i++) {
        bool selected = cl.carousel.slots[i].item_index == selected_item;
        bool available = cl.carousel.slots[i].has_ammo;
        const cl_wheel_weapon_t *weap = &cl.wheel_data.weapons[cl.carousel.slots[i].data_id];
        int tile_x = start_x;
        int tile_y = start_y + ((int)i * (metrics.tile_h + metrics.pad));

        if (selected)
            R_DrawFill32(tile_x, tile_y, metrics.tile_w, metrics.tile_h, WEAPON_BAR_TILE_BG);

        int icon_w = 0, icon_h = 0;
        weapon_bar_get_scaled_size(weap->icons.wheel, scale, &icon_w, &icon_h);
        int icon_x = right_side ? (tile_x + metrics.tile_w - metrics.inset - icon_w) : (tile_x + metrics.inset);
        int icon_y = tile_y + metrics.inset + ((metrics.tile_h - (metrics.inset * 2) - icon_h) / 2);

        weapon_bar_draw_pic_scaled(icon_x, icon_y,
                                   selected ? weap->icons.selected : weap->icons.wheel,
                                   scale, metrics.shadow_offset, available,
                                   &icon_w, &icon_h);
        if (selected)
            weapon_bar_draw_selection_scaled(icon_x, icon_y, icon_w, icon_h, scale);

        if (weap->ammo_index >= 0) {
            int count = wheel_get_ammo_count(weap->ammo_index);
            if (count >= 0) {
                color_t color = weapon_bar_count_color(weap, selected, count);
                char count_text[16];
                Q_snprintf(count_text, sizeof(count_text), "%i", count);

                int text_x = right_side ? (icon_x - metrics.pad) : (tile_x + metrics.inset + metrics.max_icon_w + metrics.pad);
                int text_y = tile_y + ((metrics.tile_h - metrics.char_h) / 2);
                wheel_draw_text(text_x, text_y, (float)metrics.char_h, text_flags, color, count_text);
            }
        }
    }
}

static void weapon_bar_draw_static_horizontal(int selected_item)
{
    float scale = WEAPON_BAR_STATIC_SCALE;
    weapon_bar_tile_metrics_t metrics;
    int safe_x = 0, safe_y = 0, safe_w = 0, safe_h = 0;

    weapon_bar_get_static_tile_metrics(scale, &metrics);
    weapon_bar_get_safe_rect(scr.hud_width, scr.hud_height, &safe_x, &safe_y, &safe_w, &safe_h);

    int total_w = (int)cl.carousel.num_slots * metrics.tile_w +
                  max(0, (int)cl.carousel.num_slots - 1) * metrics.pad;
    if (safe_w > 8 && total_w > safe_w) {
        scale *= (float)safe_w / (float)total_w;
        weapon_bar_get_static_tile_metrics(scale, &metrics);
        total_w = (int)cl.carousel.num_slots * metrics.tile_w +
                  max(0, (int)cl.carousel.num_slots - 1) * metrics.pad;
    }

    int start_x = safe_x + (safe_w / 2) - (total_w / 2);
    int start_y = safe_y + Q_rint((float)safe_h * WEAPON_BAR_CENTER_FRAC_Y) + (metrics.tile_h / 2);
    start_x = weapon_bar_clamp_start(start_x, total_w, safe_x, safe_x + safe_w);
    start_y = weapon_bar_clamp_start(start_y, metrics.tile_h, safe_y, safe_y + safe_h);

    for (size_t i = 0; i < cl.carousel.num_slots; i++) {
        bool selected = cl.carousel.slots[i].item_index == selected_item;
        bool available = cl.carousel.slots[i].has_ammo;
        const cl_wheel_weapon_t *weap = &cl.wheel_data.weapons[cl.carousel.slots[i].data_id];
        int tile_x = start_x + ((int)i * (metrics.tile_w + metrics.pad));
        int tile_y = start_y;

        if (selected)
            R_DrawFill32(tile_x, tile_y, metrics.tile_w, metrics.tile_h, WEAPON_BAR_TILE_BG);

        int icon_w = 0, icon_h = 0;
        int icon_x = tile_x + metrics.inset;
        weapon_bar_get_scaled_size(weap->icons.wheel, scale, &icon_w, &icon_h);
        int icon_y = tile_y + metrics.inset + ((metrics.tile_h - (metrics.inset * 2) - icon_h) / 2);

        weapon_bar_draw_pic_scaled(icon_x, icon_y,
                                   selected ? weap->icons.selected : weap->icons.wheel,
                                   scale, metrics.shadow_offset, available,
                                   &icon_w, &icon_h);
        if (selected)
            weapon_bar_draw_selection_scaled(icon_x, icon_y, icon_w, icon_h, scale);

        if (weap->ammo_index >= 0) {
            int count = wheel_get_ammo_count(weap->ammo_index);
            if (count >= 0) {
                color_t color = weapon_bar_count_color(weap, selected, count);
                char count_text[16];
                Q_snprintf(count_text, sizeof(count_text), "%i", count);

                int text_x = tile_x + metrics.inset + metrics.max_icon_w + metrics.pad;
                int text_y = tile_y + ((metrics.tile_h - metrics.char_h) / 2);
                wheel_draw_text(text_x, text_y, (float)metrics.char_h, UI_DROPSHADOW, color, count_text);
            }
        }
    }
}

static void weapon_bar_draw_timed(int selected_item, bool draw_ammo)
{
    int carousel_w = (int)cl.carousel.num_slots * (CAROUSEL_ICON_SIZE + CAROUSEL_PAD);
    float draw_scale = scr.hud_scale;
    int view_w = scr.hud_width;
    int view_h = scr.hud_height;

    if (carousel_w > view_w - 8 && view_w > 8) {
        float shrink = (float)(view_w - 8) / (float)carousel_w;
        draw_scale = scr.hud_scale / shrink;
        view_w = Q_rint(scr.hud_width / shrink);
        view_h = Q_rint(scr.hud_height / shrink);
        R_SetScale(draw_scale);
    }

    int safe_x = 0, safe_y = 0, safe_w = 0, safe_h = 0;
    weapon_bar_get_safe_rect(view_w, view_h, &safe_x, &safe_y, &safe_w, &safe_h);

    float frac_y = draw_ammo
        ? Q_clipf(wc_screen_frac_y ? wc_screen_frac_y->value : 0.72f, 0.0f, 1.0f)
        : WEAPON_BAR_CENTER_FRAC_Y;
    int center_x = safe_x + (safe_w / 2);
    int carousel_x = center_x - (carousel_w / 2);
    int carousel_y = safe_y + Q_rint((float)safe_h * frac_y);
    int max_y = max(safe_y + 20, safe_y + safe_h - CAROUSEL_ICON_SIZE - 16);
    carousel_x = weapon_bar_clamp_start(carousel_x, carousel_w, safe_x, safe_x + safe_w);
    carousel_y = Q_clip(carousel_y, safe_y + 20, max_y);

    float ammo_scale = wc_ammo_scale ? Q_clipf(wc_ammo_scale->value, 0.25f, 4.0f) : 0.66f;

    for (size_t i = 0; i < cl.carousel.num_slots; i++, carousel_x += CAROUSEL_ICON_SIZE + CAROUSEL_PAD) {
        bool selected = cl.carousel.slots[i].item_index == selected_item;
        bool available = cl.carousel.slots[i].has_ammo;
        const cl_wheel_weapon_t *weap = &cl.wheel_data.weapons[cl.carousel.slots[i].data_id];
        int icon_w = 0, icon_h = 0;

        weapon_bar_draw_pic_scaled(carousel_x, carousel_y,
                                   selected ? weap->icons.selected : weap->icons.wheel,
                                   1.0f, 2, available, &icon_w, &icon_h);

        if (selected) {
            weapon_bar_draw_selection_scaled(carousel_x, carousel_y, icon_w, icon_h, 1.0f);

            char localized[CS_MAX_STRING_LENGTH];
            Loc_Localize(cl.configstrings[cl.csr.items + cl.carousel.slots[i].item_index],
                         false, NULL, 0, localized, sizeof(localized));
            if (localized[0]) {
                int name_offset = draw_ammo ? 16 : WEAPON_BAR_NAME_OFFSET;
                int name_y = max(safe_y, carousel_y - name_offset);
                wheel_draw_text(center_x, name_y, (float)CONCHAR_HEIGHT,
                                UI_CENTER | UI_DROPSHADOW, COLOR_WHITE, localized);
            }
        }

        if (draw_ammo && weap->ammo_index >= 0) {
            int count = wheel_get_ammo_count(weap->ammo_index);
            if (count >= 0) {
                color_t color = weapon_bar_count_color(weap, selected, count);
                wheel_draw_count(carousel_x + (icon_w / 2),
                                 carousel_y + icon_h + 2,
                                 ammo_scale,
                                 UI_DROPSHADOW | UI_CENTER,
                                 color,
                                 count);
            }
        }
    }

    if (draw_scale != scr.hud_scale)
        R_SetScale(scr.hud_scale);
}

void CL_Carousel_Draw(void)
{
    if (!wheel_cgame_supported() || !cl.frame.valid)
        return;

    int mode = weapon_bar_get_mode();
    weapon_bar_apply_mode(mode);

    // Hide the weapon bar while the radial wheel is open/fading or HUD is hidden.
    if (cl.wheel.state != WHEEL_CLOSED || cl.wheel.timer > 0.0f)
        return;
    if (cl.frame.ps.stats[STAT_LAYOUTS] & (LAYOUTS_HIDE_HUD | LAYOUTS_INTERMISSION))
        return;
    if (cl.frame.ps.stats[STAT_HEALTH] <= 0)
        return;
    if (mode == WEAPON_BAR_DISABLED)
        return;

    if ((mode == WEAPON_BAR_TIMED_Q2R || mode == WEAPON_BAR_TIMED_Q3) &&
        cl.carousel.state != WHEEL_OPEN)
        return;

    bool prefer_active = (mode == WEAPON_BAR_STATIC_LEFT ||
                          mode == WEAPON_BAR_STATIC_RIGHT ||
                          mode == WEAPON_BAR_STATIC_CENTER);
    bool strict_selection = (mode == WEAPON_BAR_TIMED_Q2R);

    if (!CL_Carousel_Populate(prefer_active, strict_selection))
        return;

    int selected_item = cl.carousel.selected;
    if (prefer_active || selected_item < 0) {
        int active = cl.frame.ps.stats[STAT_ACTIVE_WEAPON];
        if (active >= 0 && active < cl.wheel_data.num_weapons)
            selected_item = cl.wheel_data.weapons[active].item_index;
    }

    switch (mode) {
    case WEAPON_BAR_STATIC_LEFT:
        weapon_bar_draw_static_vertical(selected_item, false);
        break;
    case WEAPON_BAR_STATIC_RIGHT:
        weapon_bar_draw_static_vertical(selected_item, true);
        break;
    case WEAPON_BAR_STATIC_CENTER:
        weapon_bar_draw_static_horizontal(selected_item);
        break;
    case WEAPON_BAR_TIMED_Q3:
        weapon_bar_draw_timed(selected_item, false);
        break;
    case WEAPON_BAR_TIMED_Q2R:
        weapon_bar_draw_timed(selected_item, true);
        break;
    default:
        break;
    }
}

void CL_Carousel_ClearInput(void)
{
    if (weapon_bar_get_mode() != WEAPON_BAR_TIMED_Q2R)
        return;

    if (cl.carousel.state == WHEEL_CLOSING) {
        cl.carousel.state = WHEEL_CLOSED;
        cl.carousel.close_time = com_localTime3 + (unsigned)(cl.frametime.time * 2);
    }
}

void CL_Carousel_Input(void)
{
    if (!wheel_cgame_supported()) {
        CL_WeaponBar_Close();
        return;
    }

    int mode = weapon_bar_get_mode();
    weapon_bar_apply_mode(mode);

    if (mode == WEAPON_BAR_TIMED_Q2R) {
        if (cl.carousel.state != WHEEL_OPEN) {
            if (cl.carousel.state == WHEEL_CLOSING && com_localTime3 >= cl.carousel.close_time)
                cl.carousel.state = WHEEL_CLOSED;
            return;
        }

        if (!CL_Carousel_Populate(false, true)) {
            CL_WeaponBar_Close();
            return;
        }

        // Always holster while open
        cl.cmd.buttons |= BUTTON_HOLSTER;

        bool confirm_attack = (cl.cmd.buttons & BUTTON_ATTACK) != 0;
        if (com_localTime3 >= cl.carousel.close_time || confirm_attack) {
            // Suppress accidental fire with the old weapon on confirmation click
            if (confirm_attack)
                cl.cmd.buttons &= ~BUTTON_ATTACK;

            int active = cl.frame.ps.stats[STAT_ACTIVE_WEAPON];
            if (active >= 0 && active < cl.wheel_data.num_weapons &&
                cl.carousel.selected == cl.wheel_data.weapons[active].item_index) {
                CL_WeaponBar_Close();
                return;
            }

            CL_ClientCommand(va("use_index_only %i\n", cl.carousel.selected));
            cl.carousel.state = WHEEL_CLOSING;
            cl.weapon_lock_time = cl.time + max(0, wc_lock_time ? wc_lock_time->integer : 300);
        }

        return;
    }

    if (mode == WEAPON_BAR_DISABLED)
        return;

    if (mode == WEAPON_BAR_TIMED_Q3 && cl.carousel.state == WHEEL_OPEN &&
        com_localTime3 >= cl.carousel.close_time) {
        CL_WeaponBar_Close();
    }
}

static void CL_Wheel_StepSelection(int offset);

static void CL_WeaponBar_Cycle(int offset)
{
    if (!wheel_player_can_interact())
        return;

    if (cl.wheel.state == WHEEL_OPEN)
        return;

    int mode = weapon_bar_get_mode();
    weapon_bar_apply_mode(mode);

    if (mode == WEAPON_BAR_DISABLED) {
        Cbuf_AddText(&cmd_buffer, offset > 0 ? "weapnext\n" : "weapprev\n");
        return;
    }

    unsigned timeout = (unsigned)max(0, wc_timeout ? wc_timeout->integer : 400);

    if (mode == WEAPON_BAR_TIMED_Q2R) {
        if (cl.carousel.state != WHEEL_OPEN) {
            if (cl.carousel.state == WHEEL_CLOSING && com_localTime3 >= cl.carousel.close_time)
                cl.carousel.state = WHEEL_CLOSED;
            CL_Carousel_Open();
        } else if (!CL_Carousel_Populate(false, true)) {
            CL_WeaponBar_Close();
            return;
        }

        weapon_bar_advance_selection(offset);
        cl.carousel.close_time = com_localTime3 + timeout;
        return;
    }

    if (!CL_Carousel_Populate(true, false)) {
        CL_WeaponBar_Close();
        return;
    }

    int previous = cl.carousel.selected;
    if (!weapon_bar_advance_selection(offset))
        return;

    if (cl.carousel.selected != previous) {
        CL_ClientCommand(va("use_index_only %i\n", cl.carousel.selected));
        cl.weapon_lock_time = cl.time + max(0, wc_lock_time ? wc_lock_time->integer : 300);
    }

    if (mode == WEAPON_BAR_TIMED_Q3) {
        cl.carousel.state = WHEEL_OPEN;
        cl.carousel.close_time = com_localTime3 + timeout;
    }
}

/* ============================================================================
 * RADIAL WEAPON & INVENTORY WHEELS
 * ============================================================================ */

static const cl_wheel_slot_t *CL_Wheel_GetSelectedSlot(void)
{
    if (cl.wheel.selected < 0 || cl.wheel.selected >= (int)cl.wheel.num_slots)
        return NULL;

    const cl_wheel_slot_t *slot = &cl.wheel.slots[cl.wheel.selected];
    if (!slot->has_item)
        return NULL;

    return slot;
}

static bool CL_Wheel_IsAmmoWeapon(const cl_wheel_weapon_t *weapon)
{
    if (!weapon || weapon->ammo_index < 0 || weapon->ammo_index >= cl.wheel_data.num_ammo)
        return false;

    return cl.wheel_data.ammo[weapon->ammo_index].item_index == weapon->item_index;
}

static bool CL_Wheel_CanDropAmmoForSlot(const cl_wheel_slot_t *slot)
{
    if (!slot || slot->is_powerup || !slot->has_item)
        return false;

    if (slot->data_id < 0 || slot->data_id >= cl.wheel_data.num_weapons)
        return false;

    const cl_wheel_weapon_t *weapon = &cl.wheel_data.weapons[slot->data_id];
    if (weapon->ammo_index < 0 || weapon->ammo_index >= cl.wheel_data.num_ammo)
        return false;

    int count = wheel_get_ammo_count(weapon->ammo_index);
    return count > 0;
}

static bool CL_Wheel_CanDropItemForSlot(const cl_wheel_slot_t *slot)
{
    if (!slot || !slot->has_item)
        return false;

    if (slot->is_powerup) {
        if (slot->data_id < 0 || slot->data_id >= cl.wheel_data.num_powerups)
            return false;
        return cl.wheel_data.powerups[slot->data_id].can_drop;
    }

    if (slot->data_id < 0 || slot->data_id >= cl.wheel_data.num_weapons)
        return false;

    const cl_wheel_weapon_t *weapon = &cl.wheel_data.weapons[slot->data_id];
    if (!weapon->can_drop)
        return false;

    if (CL_Wheel_IsAmmoWeapon(weapon))
        return false;

    return true;
}

static bool CL_Wheel_DropPrimary(void)
{
    if (cl.wheel.state != WHEEL_OPEN)
        return false;

    const cl_wheel_slot_t *slot = CL_Wheel_GetSelectedSlot();
    if (!slot || !CL_Wheel_CanDropItemForSlot(slot))
        return true;

    CL_ClientCommand(va("drop_index %i\n", slot->item_index));
    return true;
}

static bool CL_Wheel_DropAmmo(void)
{
    if (cl.wheel.state != WHEEL_OPEN)
        return false;

    if (cl.wheel.is_powerup_wheel)
        return true;

    const cl_wheel_slot_t *slot = CL_Wheel_GetSelectedSlot();
    if (!slot || !CL_Wheel_CanDropAmmoForSlot(slot))
        return true;

    const cl_wheel_weapon_t *weapon = &cl.wheel_data.weapons[slot->data_id];
    const cl_wheel_ammo_t *ammo = &cl.wheel_data.ammo[weapon->ammo_index];
    CL_ClientCommand(va("drop_index %i\n", ammo->item_index));
    return true;
}

void CL_Wheel_WeapNext(void)
{
    if (CL_Wheel_DropPrimary())
        return;

    CL_WeaponBar_Cycle(1);
}

void CL_Wheel_WeapPrev(void)
{
    if (CL_Wheel_DropAmmo())
        return;

    CL_WeaponBar_Cycle(-1);
}

static float CL_Wheel_GetDrawSize(void)
{
    if (scr.hud_scale <= 0.0f || scr.hud_width <= 0 || scr.hud_height <= 0)
        return 0.0f;

    int real_hud_width = Q_rint(scr.hud_width / scr.hud_scale);
    int real_hud_height = Q_rint(scr.hud_height / scr.hud_scale);
    int real_hud_min = min(real_hud_width, real_hud_height);
    if (real_hud_min <= 0)
        return 0.0f;

    float size_value = ww_size ? ww_size->value : WHEEL_REFERENCE_CVAR;
    size_value = Q_clipf(size_value, 16.0f, 4096.0f);

    float ref_virtual_min = (float)min(scr.hud_width, scr.hud_height);
    float base_size = ref_virtual_min * (WHEEL_REFERENCE_SIZE / WHEEL_REFERENCE_HEIGHT);
    float draw_size = max(1.0f, base_size * (WHEEL_REFERENCE_CVAR / size_value));

    // Clamp so visible circle + shadow always fits on both wide and tall displays.
    float visible_frac = (scr.wheel_size > WHEEL_PADDING)
        ? ((float)(scr.wheel_size - WHEEL_PADDING) / (float)scr.wheel_size)
        : 1.0f;
    float max_visible = max(32.0f, ref_virtual_min - 16.0f);
    float max_draw_size = max_visible / visible_frac;
    if (draw_size > max_draw_size)
        draw_size = max_draw_size;

    return draw_size;
}

static float CL_Wheel_GetScale(float draw_size)
{
    if (scr.wheel_size <= 0)
        return draw_size / 768.0f;

    return draw_size / (float)scr.wheel_size;
}

static void CL_Wheel_GetCenter(float draw_size, float *out_x, float *out_y)
{
    float frac_x = ww_screen_frac_x ? Q_clipf(ww_screen_frac_x->value, 0.0f, 1.0f) : 0.76f;
    float frac_y = ww_screen_frac_y ? Q_clipf(ww_screen_frac_y->value, 0.0f, 1.0f) : 0.5f;

    // Anchor offset inside the central 16:9 action zone on ultrawide displays.
    float action_w = min((float)scr.hud_width, (float)scr.hud_height * (16.0f / 9.0f));
    float offset = frac_x - 0.5f;
    float center_x = (scr.hud_width * 0.5f) +
                     ((cl.wheel.is_powerup_wheel ? -offset : offset) * action_w);
    float center_y = scr.hud_height * frac_y;

    float half_visible = (scr.wheel_size > WHEEL_PADDING)
        ? (draw_size * (float)(scr.wheel_size - WHEEL_PADDING) / (2.0f * (float)scr.wheel_size))
        : (draw_size * 0.5f);

    float min_cx = half_visible + 8.0f;
    float max_cx = (float)scr.hud_width - half_visible - 8.0f;
    if (min_cx <= max_cx)
        center_x = Q_clipf(center_x, min_cx, max_cx);
    else
        center_x = scr.hud_width * 0.5f;

    float min_cy = half_visible + 8.0f;
    float max_cy = (float)scr.hud_height - half_visible - 8.0f;
    if (min_cy <= max_cy)
        center_y = Q_clipf(center_y, min_cy, max_cy);
    else
        center_y = scr.hud_height * 0.5f;

    if (out_x)
        *out_x = center_x;
    if (out_y)
        *out_y = center_y;
}

static int wheel_slot_compare(const void *a, const void *b)
{
    const cl_wheel_slot_t *sa = a;
    const cl_wheel_slot_t *sb = b;

    if (sa->sort_id == sb->sort_id)
        return sa->item_index - sb->item_index;

    return sa->sort_id - sb->sort_id;
}

static float wheel_get_preserved_popout(const cl_wheel_slot_t *slots, size_t num_slots, int item_index)
{
    for (size_t i = 0; i < num_slots; i++) {
        if (slots[i].item_index == item_index)
            return slots[i].popout;
    }
    return 0.0f;
}

static float wheel_get_preserved_scale(const cl_wheel_slot_t *slots, size_t num_slots, int item_index)
{
    for (size_t i = 0; i < num_slots; i++) {
        if (slots[i].item_index == item_index)
            return slots[i].icon_scale;
    }
    return 1.0f;
}

static float wheel_get_hover_scale(void)
{
    if (!ww_hover_scale)
        return 2.0f;

    return Q_clipf(ww_hover_scale->value, 0.5f, 4.0f);
}

static float wheel_get_hover_speed(float selected_scale)
{
    float time_ms = ww_hover_time ? max(0.0f, ww_hover_time->value) : 200.0f;
    if (time_ms <= 0.0f)
        return 0.0f;

    float duration = time_ms * 0.001f;
    float delta = fabsf(selected_scale - 1.0f);
    if (delta <= 0.0f)
        return 0.0f;

    return delta / duration;
}

static void wheel_advance_value(float *val, float target, float speed, float dt)
{
    if (!val || speed <= 0.0f || dt <= 0.0f)
        return;

    if (*val < target) {
        *val += speed * dt;
        if (*val > target)
            *val = target;
    } else if (*val > target) {
        *val -= speed * dt;
        if (*val < target)
            *val = target;
    }
}

static bool CL_Wheel_RebuildSlots(bool preserve_state)
{
    if (!wheel_cgame_supported()) {
        cl.wheel.num_slots = 0;
        cl.wheel.selected = -1;
        cl.wheel.deselect_time = 0;
        return false;
    }

    cl_wheel_slot_t old_slots[MAX_WHEEL_ITEMS * 2];
    size_t old_num_slots = 0;
    int selected_item = -1;

    if (preserve_state && cl.wheel.num_slots > 0) {
        old_num_slots = min(cl.wheel.num_slots, q_countof(old_slots));
        memcpy(old_slots, cl.wheel.slots, old_num_slots * sizeof(*old_slots));

        if (cl.wheel.selected >= 0 && cl.wheel.selected < (int)cl.wheel.num_slots)
            selected_item = cl.wheel.slots[cl.wheel.selected].item_index;
    }

    cl.wheel.num_slots = 0;
    uint32_t owned = cgame->GetOwnedWeaponWheelWeapons(&cl.frame.ps);

    if (cl.wheel.is_powerup_wheel) {
        const cl_wheel_powerup_t *powerup = cl.wheel_data.powerups;
        for (int i = 0; i < cl.wheel_data.num_powerups; i++, powerup++) {
            int count = cgame->GetPowerupWheelCount(&cl.frame.ps, i);
            if (count <= 0)
                continue;
            if (cl.wheel.num_slots >= q_countof(cl.wheel.slots))
                break;

            cl_wheel_slot_t *slot = &cl.wheel.slots[cl.wheel.num_slots++];
            slot->data_id = i;
            slot->is_powerup = true;
            slot->item_index = powerup->item_index;
            slot->sort_id = powerup->sort_id;
            slot->icons = &powerup->icons;
            slot->has_item = true;
            slot->has_ammo = wheel_powerup_has_ammo(powerup);
            slot->popout = preserve_state ? wheel_get_preserved_popout(old_slots, old_num_slots, slot->item_index) : 0.0f;
            slot->icon_scale = preserve_state ? wheel_get_preserved_scale(old_slots, old_num_slots, slot->item_index) : 1.0f;
            if (slot->icon_scale <= 0.0f)
                slot->icon_scale = 1.0f;
        }

        // Include owned weapons flagged IF_POWERUP_WHEEL (e.g. CTF Grapple).
        // Keep slot->is_powerup = false so data_id indexes cl.wheel_data.weapons[].
        const cl_wheel_weapon_t *weapon = cl.wheel_data.weapons;
        for (int i = 0; i < cl.wheel_data.num_weapons; i++, weapon++) {
            if (!weapon->is_powerup || !(owned & BIT(i)))
                continue;
            if (cl.wheel.num_slots >= q_countof(cl.wheel.slots))
                break;

            cl_wheel_slot_t *slot = &cl.wheel.slots[cl.wheel.num_slots++];
            slot->data_id = i;
            slot->is_powerup = false;
            slot->item_index = weapon->item_index;
            slot->sort_id = weapon->sort_id;
            slot->icons = &weapon->icons;
            slot->has_item = true;
            slot->has_ammo = wheel_weapon_has_ammo(weapon);
            slot->popout = preserve_state ? wheel_get_preserved_popout(old_slots, old_num_slots, slot->item_index) : 0.0f;
            slot->icon_scale = preserve_state ? wheel_get_preserved_scale(old_slots, old_num_slots, slot->item_index) : 1.0f;
            if (slot->icon_scale <= 0.0f)
                slot->icon_scale = 1.0f;
        }
    } else {
        const cl_wheel_weapon_t *weapon = cl.wheel_data.weapons;
        for (int i = 0; i < cl.wheel_data.num_weapons; i++, weapon++) {
            if (weapon->is_powerup || !(owned & BIT(i)))
                continue;
            if (cl.wheel.num_slots >= q_countof(cl.wheel.slots))
                break;

            cl_wheel_slot_t *slot = &cl.wheel.slots[cl.wheel.num_slots++];
            slot->data_id = i;
            slot->is_powerup = false;
            slot->item_index = weapon->item_index;
            slot->sort_id = weapon->sort_id;
            slot->icons = &weapon->icons;
            slot->has_item = true;
            slot->has_ammo = wheel_weapon_has_ammo(weapon);
            slot->popout = preserve_state ? wheel_get_preserved_popout(old_slots, old_num_slots, slot->item_index) : 0.0f;
            slot->icon_scale = preserve_state ? wheel_get_preserved_scale(old_slots, old_num_slots, slot->item_index) : 1.0f;
            if (slot->icon_scale <= 0.0f)
                slot->icon_scale = 1.0f;
        }
    }

    if (!cl.wheel.num_slots) {
        cl.wheel.selected = -1;
        cl.wheel.deselect_time = 0;
        return false;
    }

    qsort(cl.wheel.slots, cl.wheel.num_slots, sizeof(*cl.wheel.slots), wheel_slot_compare);

    cl.wheel.slice_deg = (M_PIf * 2.0f) / (float)cl.wheel.num_slots;
    cl.wheel.slice_sin = cosf(cl.wheel.slice_deg * 0.5f);

    cl.wheel.selected = -1;
    if (preserve_state && selected_item != -1) {
        for (int i = 0; i < (int)cl.wheel.num_slots; i++) {
            if (cl.wheel.slots[i].item_index == selected_item) {
                cl.wheel.selected = i;
                break;
            }
        }
        if (cl.wheel.selected == -1)
            cl.wheel.deselect_time = 0;
    }

    return true;
}

static void CL_Wheel_StepSelection(int offset)
{
    if (cl.wheel.state != WHEEL_OPEN || !cl.wheel.num_slots)
        return;

    int count = (int)cl.wheel.num_slots;
    int next;
    if (cl.wheel.selected < 0 || cl.wheel.selected >= count) {
        next = (offset >= 0) ? 0 : (count - 1);
    } else {
        next = (cl.wheel.selected + offset) % count;
        if (next < 0)
            next += count;
    }

    cl.wheel.selected = next;
    cl.wheel.deselect_time = 0;

    float angle = cl.wheel.slice_deg * (float)next;
    float dir_x = sinf(angle);
    float dir_y = -cosf(angle);
    float radius = WHEEL_CURSOR_RADIUS * 0.65f;
    Vector2Set(cl.wheel.dir, dir_x, dir_y);
    Vector2Set(cl.wheel.position, dir_x * radius, dir_y * radius);
    cl.wheel.distance = radius;
}

void CL_Wheel_Open(bool powerup)
{
    if (!wheel_player_can_interact())
        return;

    // Cancel any active weapon bar timer so it cannot fire a delayed switch.
    CL_WeaponBar_Close();

    cl.wheel.is_powerup_wheel = powerup;
    cl.wheel.selected = -1;
    cl.wheel.deselect_time = 0;
    Vector2Clear(cl.wheel.position);
    cl.wheel.distance = 0.0f;
    Vector2Clear(cl.wheel.dir);

    if (!CL_Wheel_RebuildSlots(false))
        return;

    cl.wheel.state = WHEEL_OPEN;
}

bool CL_Wheel_IsOpen(void)
{
    return cl.wheel.state == WHEEL_OPEN;
}

bool CL_Wheel_AllowAttack(void)
{
    if (cl.wheel.state == WHEEL_OPEN)
        return false;

    return cl.weapon_lock_time <= cl.time;
}

static float CL_Wheel_Opacity(void)
{
    if (cl.wheel.timer <= 0.0f)
        return 0.0f;

    float t = Q_clipf(1.0f - cl.wheel.timer, 0.0f, 1.0f);
    float tween = 0.5f - (cosf((t * t) * M_PIf) * 0.5f);
    return Q_clipf(1.0f - tween, 0.0f, 1.0f);
}

float CL_Wheel_DofIntensity(void)
{
    if (cls.state != ca_active)
        return 0.0f;

    // Local single-player slow-time (loopback, maxclients == 1) drives full DoF.
    const cvar_t *ts = Cvar_FindVar("timescale");
    if (cls.netchan.remote_address.type == NA_LOOPBACK &&
        cl.maxclients == 1 &&
        ts && ts->value > 0.0f && ts->value < 1.0f) {
        return 1.0f;
    }

    if (cl.wheel.timer > 0.0f)
        return Q_clipf(cl.wheel.timer, 0.0f, 1.0f);

    if (cl.wheel.state == WHEEL_OPEN)
        return 0.0001f;

    return 0.0f;
}

float CL_Wheel_TimeScale(void)
{
    // Slow-motion only applies in active local singleplayer; multiplayer and
    // demos keep real-time pacing while still rendering wheel fade and DOF.
    if (cls.state != ca_active || cl.maxclients > 1 || cls.demo.playback ||
        (sv_paused && sv_paused->integer)) {
        return 1.0f;
    }

    if (cl.wheel.timer <= 0.0f)
        return 1.0f;

    return Q_clipf(1.0f - cl.wheel.timer, 0.1f, 1.0f);
}

void CL_Wheel_ClearInput(void)
{
    if (cl.wheel.state == WHEEL_CLOSING)
        cl.wheel.state = WHEEL_CLOSED;
}

void CL_Wheel_ApplyButtons(void)
{
    if (cl.wheel.state != WHEEL_CLOSED && !cl.wheel.is_powerup_wheel)
        cl.cmd.buttons |= BUTTON_HOLSTER;
}

void CL_Wheel_Close(bool released)
{
    if (cl.wheel.state != WHEEL_OPEN)
        return;

    cl.wheel.state = WHEEL_CLOSING;
    if (ww_controller_exit_timeout) {
        int timeout = max(0, ww_controller_exit_timeout->integer);
        cl.wheel.input_block_until = com_localTime3 + (unsigned)timeout;
    }

    if (released) {
        const cl_wheel_slot_t *slot = CL_Wheel_GetSelectedSlot();
        if (slot && slot->has_item)
            CL_ClientCommand(va("use_index_only %i\n", slot->item_index));
    }
}

void CL_Wheel_Reset(void)
{
    cl.wheel.state = WHEEL_CLOSED;
    cl.wheel.timer = 0.0f;
    cl.wheel.timescale = 1.0f;
    cl.wheel.selected = -1;
    cl.wheel.deselect_time = 0;
    cl.wheel.input_block_until = 0;
    cl.wheel.num_slots = 0;
    Vector2Clear(cl.wheel.position);
    Vector2Clear(cl.wheel.dir);
    cl.wheel.distance = 0.0f;

    cl.carousel.state = WHEEL_CLOSED;
    cl.carousel.selected = -1;
    cl.carousel.close_time = 0;
    cl.carousel.num_slots = 0;
}

void CL_Wheel_Input(int x, int y)
{
    if (cl.wheel.state != WHEEL_OPEN)
        return;

    if (cl.wheel.input_block_until && com_localTime3 < cl.wheel.input_block_until)
        return;

    float deadzone_speed = ww_mouse_deadzone_speed ? ww_mouse_deadzone_speed->value : 0.5f;
    float move_speed = ww_mouse_sensitivity ? ww_mouse_sensitivity->value : 0.75f;
    float speed = (cl.wheel.distance <= WHEEL_DEADZONE_RADIUS) ? deadzone_speed : move_speed;
    speed = Q_clipf(speed, 0.0f, 10.0f) * WHEEL_MOUSE_CANONICAL_GAIN;

    cl.wheel.position[0] += (float)x * speed;
    cl.wheel.position[1] += (float)y * speed;

    cl.wheel.distance = Vector2Length(cl.wheel.position);
    if (cl.wheel.distance > WHEEL_CURSOR_RADIUS) {
        float scale = WHEEL_CURSOR_RADIUS / cl.wheel.distance;
        Vector2Scale(cl.wheel.position, scale, cl.wheel.position);
        cl.wheel.distance = WHEEL_CURSOR_RADIUS;
    }

    Vector2Clear(cl.wheel.dir);
    if (cl.wheel.distance > 0.0f) {
        float inv_distance = 1.0f / cl.wheel.distance;
        Vector2Scale(cl.wheel.position, inv_distance, cl.wheel.dir);
    }
}

void CL_Wheel_GamepadInput(float stick_x, float stick_y)
{
    if (cl.wheel.state != WHEEL_OPEN)
        return;

    if (cl.wheel.input_block_until && com_localTime3 < cl.wheel.input_block_until)
        return;

    float mag = hypotf(stick_x, stick_y);
    if (!isfinite(mag) || mag < 0.20f)
        return;

    if (mag > 1.0f) {
        stick_x /= mag;
        stick_y /= mag;
        mag = 1.0f;
    }

    cl.wheel.position[0] = stick_x * WHEEL_CURSOR_RADIUS;
    cl.wheel.position[1] = stick_y * WHEEL_CURSOR_RADIUS;
    cl.wheel.distance = mag * WHEEL_CURSOR_RADIUS;
    Vector2Set(cl.wheel.dir, stick_x / mag, stick_y / mag);
}

void CL_Wheel_Update(void)
{
    unsigned int t = Sys_Milliseconds();
    if (!wheel_last_update_ms)
        wheel_last_update_ms = t;
    float frac = (float)(t - wheel_last_update_ms) * 0.001f;
    wheel_last_update_ms = t;
    frac = Q_clipf(frac, 0.0f, 0.1f);

    float timer_speed = ww_timer_speed ? ww_timer_speed->value : 3.0f;

    if (cl.wheel.state == WHEEL_OPEN && !wheel_player_can_interact())
        CL_Wheel_Close(false);

    if (cl.wheel.state != WHEEL_OPEN) {
        if (cl.wheel.timer > 0.0f) {
            cl.wheel.timer = Q_clipf(cl.wheel.timer - (frac * timer_speed), 0.0f, 1.0f);
            if (cl.wheel.timer < 0.0001f)
                cl.wheel.timer = 0.0f;
        }

        cl.wheel.timescale = CL_Wheel_TimeScale();
        return;
    }

    if (!CL_Wheel_RebuildSlots(true)) {
        CL_Wheel_Close(false);
        cl.wheel.timescale = CL_Wheel_TimeScale();
        return;
    }

    if (cl.wheel.timer < 1.0f)
        cl.wheel.timer = Q_clipf(cl.wheel.timer + (frac * timer_speed), 0.0f, 1.0f);

    cl.wheel.timescale = CL_Wheel_TimeScale();

    // Update cached slice directions and dot products
    for (int i = 0; i < (int)cl.wheel.num_slots; i++) {
        cl.wheel.slots[i].angle = cl.wheel.slice_deg * (float)i;
        Vector2Set(cl.wheel.slots[i].dir,
                   sinf(cl.wheel.slots[i].angle),
                   -cosf(cl.wheel.slots[i].angle));
        cl.wheel.slots[i].dot = Dot2Product(cl.wheel.dir, cl.wheel.slots[i].dir);
    }

    if (cl.wheel.selected >= 0 && cl.wheel.selected < (int)cl.wheel.num_slots) {
        if (!cl.wheel.slots[cl.wheel.selected].has_item) {
            cl.wheel.selected = -1;
            cl.wheel.deselect_time = 0;
        }
    }

    bool can_select = (cl.wheel.distance >= WHEEL_DEADZONE_RADIUS);

    if (can_select) {
        int best = -1;
        float best_dot = cl.wheel.slice_sin;

        for (int i = 0; i < (int)cl.wheel.num_slots; i++) {
            if (!cl.wheel.slots[i].has_item)
                continue;

            if (cl.wheel.slots[i].dot > best_dot) {
                best = i;
                best_dot = cl.wheel.slots[i].dot;
            }
        }

        if (best != -1) {
            cl.wheel.selected = best;
            cl.wheel.deselect_time = 0;
        }
    } else if (cl.wheel.selected >= 0) {
        if (!cl.wheel.deselect_time) {
            int timeout = ww_deadzone_timeout ? max(0, ww_deadzone_timeout->integer) : 350;
            cl.wheel.deselect_time = com_localTime3 + (unsigned)timeout;
        }
    }

    if (cl.wheel.deselect_time && cl.wheel.deselect_time < com_localTime3) {
        cl.wheel.selected = -1;
        cl.wheel.deselect_time = 0;
    }

    // Animate per-slot popout and hover scale
    float popout_target = ww_popout_amount ? max(0.0f, ww_popout_amount->value) : 4.0f;
    float popout_speed = ww_popout_speed ? max(0.0f, ww_popout_speed->value) : 7.2f;
    float hover_scale = wheel_get_hover_scale();
    float selected_scale = Q_clipf(hover_scale / WHEEL_ICON_BASE_SCALE, 0.5f, 4.0f);
    float hover_speed = wheel_get_hover_speed(selected_scale);

    for (int i = 0; i < (int)cl.wheel.num_slots; i++) {
        bool is_sel = (cl.wheel.selected == i && cl.wheel.slots[i].has_item);

        wheel_advance_value(&cl.wheel.slots[i].popout, is_sel ? popout_target : 0.0f,
                            popout_speed, frac);

        float scale_target = is_sel ? selected_scale : 1.0f;
        if (hover_speed <= 0.0f)
            cl.wheel.slots[i].icon_scale = scale_target;
        else
            wheel_advance_value(&cl.wheel.slots[i].icon_scale, scale_target, hover_speed, frac);
    }
}

static color_t wheel_slot_color(bool available, float alpha)
{
    color_t color = COLOR_WHITE;

    if (!available) {
        int shade = ww_unavailable_shade_value ? Q_clip(ww_unavailable_shade_value->integer, 0, 255) : 80;
        color = COLOR_RGB(shade, shade, shade);
    }

    return COLOR_SETA_F(color, alpha);
}

static color_t slot_count_color(bool selected, bool warn_low)
{
    if (selected) {
        // Selected tint matches rerelease wheel selected icons
        return warn_low ? COLOR_RGB(255, 62, 33) : COLOR_RGB(255, 248, 134);
    }

    return warn_low ? COLOR_RED : COLOR_WHITE;
}

static void draw_wheel_slot(int slot_idx, float center_x, float center_y,
                            float wheel_scale, float wheel_alpha,
                            int *out_slot_count, bool *out_warn_low)
{
    const cl_wheel_slot_t *slot = &cl.wheel.slots[slot_idx];
    if (!slot->has_item)
        return;

    bool selected = (cl.wheel.selected == slot_idx);
    bool active = selected;
    bool available = slot->has_item && slot->has_ammo;
    float alpha = wheel_alpha;

    if (slot->is_powerup) {
        const cl_wheel_powerup_t *powerup = &cl.wheel_data.powerups[slot->data_id];
        if (powerup->is_toggle) {
            if (cgame->GetPowerupWheelCount(&cl.frame.ps, slot->data_id) == 2)
                active = true;
            if (powerup->ammo_index != -1 && !slot->has_ammo)
                alpha *= 0.6f;
        }
    }

    vec2_t p;
    Vector2Scale(slot->dir, (WHEEL_ITEM_RADIUS + slot->popout) * wheel_scale, p);

    qhandle_t icon = active ? slot->icons->selected : slot->icons->wheel;
    int icon_w = 0, icon_h = 0;
    if (icon)
        R_GetPicSize(&icon_w, &icon_h, icon);
    if (icon_w <= 0)
        icon_w = 24;
    if (icon_h <= 0)
        icon_h = 24;

    float icon_scale = (slot->icon_scale > 0.0f) ? slot->icon_scale : 1.0f;
    int draw_w = max(1, Q_rint(icon_w * wheel_scale * WHEEL_ICON_BASE_SCALE * icon_scale));
    int draw_h = max(1, Q_rint(icon_h * wheel_scale * WHEEL_ICON_BASE_SCALE * icon_scale));
    int draw_x = Q_rint(center_x + p[0] - (draw_w * 0.5f));
    int draw_y = Q_rint(center_y + p[1] - (draw_h * 0.5f));

    if (selected) {
        float nudge = ww_underpic_nudge_amount ? ww_underpic_nudge_amount->value : 4.0f;
        if (nudge != 0.0f) {
            vec2_t under_offset;
            Vector2Scale(slot->dir, -nudge * wheel_scale, under_offset);
            int under_x = Q_rint(center_x + p[0] + under_offset[0] - (draw_w * 0.5f));
            int under_y = Q_rint(center_y + p[1] + under_offset[1] - (draw_h * 0.5f));
            wheel_draw_pic_shadow_color(under_x, under_y, draw_w, draw_h,
                                        slot->icons->wheel, 2,
                                        wheel_slot_color(available, alpha * 0.4f));
        }
    }

    wheel_draw_pic_shadow_color(draw_x, draw_y, draw_w, draw_h, icon, 2,
                                wheel_slot_color(available, alpha));

    int count = -1;
    bool warn_low = false;

    if (slot->is_powerup) {
        const cl_wheel_powerup_t *powerup = &cl.wheel_data.powerups[slot->data_id];
        if (!powerup->is_toggle)
            count = cgame->GetPowerupWheelCount(&cl.frame.ps, slot->data_id);
        else if (powerup->ammo_index != -1)
            count = wheel_get_ammo_count(powerup->ammo_index);
    } else {
        const cl_wheel_weapon_t *weapon = &cl.wheel_data.weapons[slot->data_id];
        if (weapon->ammo_index != -1) {
            count = wheel_get_ammo_count(weapon->ammo_index);
            if (count >= 0)
                warn_low = count <= weapon->quantity_warn;
        }
    }

    int min_count = slot->is_powerup ? 2 : 0;
    if (count >= min_count) {
        color_t count_color = slot_count_color(selected, warn_low);
        float count_h = (ww_ammo_size ? max(4.0f, ww_ammo_size->value) : 24.0f) * wheel_scale;
        if (!slot->is_powerup)
            count_h *= 0.55f;
        count_h = max(6.0f, count_h);
        char buf[16];
        Q_snprintf(buf, sizeof(buf), "%i", count);
        wheel_draw_text(Q_rint(center_x + p[0] + (draw_w * 0.45f)),
                        Q_rint(center_y + p[1] + (draw_h * 0.35f)),
                        count_h,
                        UI_CENTER | UI_DROPSHADOW,
                        COLOR_SETA_F(count_color, wheel_alpha),
                        buf);
    }

    if (out_slot_count)
        *out_slot_count = count;
    if (out_warn_low)
        *out_warn_low = warn_low;
}

static void wheel_draw_drop_hints(float center_x, float center_y, float wheel_draw_size, float wheel_scale, float wheel_alpha)
{
    const cl_wheel_slot_t *slot = CL_Wheel_GetSelectedSlot();
    if (!slot)
        return;

    bool can_drop_item = CL_Wheel_CanDropItemForSlot(slot);
    bool can_drop_ammo = !cl.wheel.is_powerup_wheel && CL_Wheel_CanDropAmmoForSlot(slot);
    if (!can_drop_item && !can_drop_ammo)
        return;

    float text_h = max(6.0f, wheel_draw_size * 0.024f);
    int line_gap = max(9, Q_rint(text_h * 1.35f));

    char item_line[96] = { 0 };
    char ammo_line[96] = { 0 };

    if (can_drop_item) {
        const char *key = Key_GetBinding("cl_weapnext");
        char label[64];

        if (cl.wheel.is_powerup_wheel)
            wheel_localize_fallback("$g_drop", "Drop", label, sizeof(label));
        else
            wheel_localize_fallback("$g_drop_weapon", "Drop Weapon", label, sizeof(label));

        if (!key || !*key)
            Q_snprintf(item_line, sizeof(item_line), "<UNBOUND> %s", label);
        else
            Q_snprintf(item_line, sizeof(item_line), "[%s] %s", key, label);
    }

    if (can_drop_ammo) {
        const char *key = Key_GetBinding("cl_weapprev");
        char label[64];

        wheel_localize_fallback("$g_drop_ammo", "Drop Ammo", label, sizeof(label));

        if (!key || !*key)
            Q_snprintf(ammo_line, sizeof(ammo_line), "<UNBOUND> %s", label);
        else
            Q_snprintf(ammo_line, sizeof(ammo_line), "[%s] %s", key, label);
    }

    // Sit cleanly below the dark outer rim (r = 256) and stay clear of bottom HUD.
    int y = Q_rint(center_y + (264.0f * wheel_scale));
    color_t color = COLOR_SETA_F(COLOR_WHITE, wheel_alpha);

    if (can_drop_item && can_drop_ammo) {
        char combined[208];
        Q_snprintf(combined, sizeof(combined), "%s   %s", item_line, ammo_line);
        int combined_w = wheel_measure_text(combined, text_h);
        int half_avail = min(Q_rint(center_x), scr.hud_width - Q_rint(center_x)) - 6;
        if (combined_w > 0 && combined_w <= half_avail * 2) {
            int max_y = max(8, scr.hud_height - line_gap - 6);
            y = Q_clip(y, 8, max_y);
            wheel_draw_text(Q_rint(center_x), y, text_h,
                            UI_CENTER | UI_DROPSHADOW, color, combined);
            return;
        }
    }

    int num_lines = (can_drop_item ? 1 : 0) + (can_drop_ammo ? 1 : 0);
    int total_h = num_lines * line_gap;
    int max_y = max(8, scr.hud_height - total_h - 6);
    y = Q_clip(y, 8, max_y);

    int line_index = 0;
    if (can_drop_item) {
        wheel_draw_text(Q_rint(center_x), y + (line_gap * line_index++),
                        text_h, UI_CENTER | UI_DROPSHADOW, color, item_line);
    }
    if (can_drop_ammo) {
        wheel_draw_text(Q_rint(center_x), y + (line_gap * line_index++),
                        text_h, UI_CENTER | UI_DROPSHADOW, color, ammo_line);
    }
}

void CL_Wheel_Draw(void)
{
    if (cl.wheel.state != WHEEL_OPEN && cl.wheel.timer <= 0.0f)
        return;

    if (!wheel_cgame_supported() || !cl.wheel.num_slots)
        return;

    float wheel_draw_size = CL_Wheel_GetDrawSize();
    if (wheel_draw_size <= 0.0f)
        return;

    float wheel_scale = CL_Wheel_GetScale(wheel_draw_size);
    float center_x = 0.0f, center_y = 0.0f;
    CL_Wheel_GetCenter(wheel_draw_size, &center_x, &center_y);

    float wheel_alpha = CL_Wheel_Opacity();
    color_t base_color = COLOR_SETA_F(COLOR_WHITE, wheel_alpha);
    color_t wheel_color = COLOR_SETA_F(COLOR_WHITE, wheel_alpha * 0.85f);
    int wheel_draw_size_i = max(1, Q_rint(wheel_draw_size));

    R_DrawStretchPic(Q_rint(center_x - (wheel_draw_size_i * 0.5f)),
                     Q_rint(center_y - (wheel_draw_size_i * 0.5f)),
                     wheel_draw_size_i, wheel_draw_size_i,
                     wheel_color, scr.wheel_circle);

    // Draw unselected slots first
    for (int i = 0; i < (int)cl.wheel.num_slots; i++) {
        if (i == cl.wheel.selected)
            continue;
        draw_wheel_slot(i, center_x, center_y, wheel_scale, wheel_alpha, NULL, NULL);
    }

    // Draw selected slot last so popout/hover always layers cleanly on top
    if (cl.wheel.selected >= 0 && cl.wheel.selected < (int)cl.wheel.num_slots) {
        int count = -1;
        bool warn_low = false;
        draw_wheel_slot(cl.wheel.selected, center_x, center_y, wheel_scale, wheel_alpha, &count, &warn_low);

        const cl_wheel_slot_t *slot = &cl.wheel.slots[cl.wheel.selected];
        if (slot->has_item) {
            // Directional pointer arrow hugging the inside of the r=144 inner rim
            float arrow_offset = (ww_arrow_offset ? max(0.0f, ww_arrow_offset->value) : 136.0f) * wheel_scale;
            float arrow_size = (ww_ammo_size ? max(4.0f, ww_ammo_size->value) : 24.0f) * wheel_scale;
            wheel_draw_arrow(center_x, center_y, slot->angle, slot->dir, arrow_offset, arrow_size, wheel_alpha);

            // Localized selected item name (clamped to fit cleanly inside inner circle)
            char localized[CS_MAX_STRING_LENGTH];
            Loc_Localize(cl.configstrings[cl.csr.items + slot->item_index],
                         false, NULL, 0, localized, sizeof(localized));
            if (localized[0]) {
                float name_h = max(7.0f, 18.0f * wheel_scale);
                float max_name_w = (WHEEL_DEADZONE_RADIUS * 1.35f) * wheel_scale;
                int measured = wheel_measure_text(localized, name_h);
                if (measured > 0 && (float)measured > max_name_w && max_name_w > 16.0f)
                    name_h = max(6.0f, name_h * (max_name_w / (float)measured));

                int name_y = Q_rint(center_y - (48.0f * wheel_scale));
                wheel_draw_text(Q_rint(center_x), name_y, name_h,
                                UI_CENTER | UI_DROPSHADOW, base_color, localized);
            }

            // Center ammo/powerup icon & statusbar count
            int ammo_index = -1;
            if (slot->is_powerup) {
                const cl_wheel_powerup_t *powerup = &cl.wheel_data.powerups[slot->data_id];
                ammo_index = powerup->ammo_index;
                if (!powerup->is_toggle) {
                    int pcount = cgame->GetPowerupWheelCount(&cl.frame.ps, slot->data_id);
                    if (pcount >= 0) {
                        float count_h = max(10.0f, scr.hud_height * WHEEL_CENTER_COUNT_HEIGHT_FRAC);
                        wheel_draw_sb_number(Q_rint(center_x), Q_rint(center_y + (10.0f * wheel_scale)),
                                             count_h, wheel_alpha, pcount, false);
                    }
                }
            } else {
                ammo_index = cl.wheel_data.weapons[slot->data_id].ammo_index;
            }

            if (ammo_index >= 0 && ammo_index < cl.wheel_data.num_ammo) {
                const cl_wheel_ammo_t *ammo = &cl.wheel_data.ammo[ammo_index];
                int ammo_w = 0, ammo_h = 0;
                if (ammo->icons.wheel)
                    R_GetPicSize(&ammo_w, &ammo_h, ammo->icons.wheel);
                if (ammo_w <= 0)
                    ammo_w = 24;
                if (ammo_h <= 0)
                    ammo_h = 24;

                int icon_w = max(1, Q_rint(ammo_w * wheel_scale * 2.4f));
                int icon_h = max(1, Q_rint(ammo_h * wheel_scale * 2.4f));
                int icon_cx = Q_rint(center_x);
                int icon_cy = Q_rint(center_y - (2.0f * wheel_scale));
                wheel_draw_pic_shadow_alpha(icon_cx - (icon_w / 2), icon_cy - (icon_h / 2),
                                            icon_w, icon_h, ammo->icons.wheel, 2, wheel_alpha);

                if (count >= 0) {
                    float count_h = max(10.0f, min(36.0f * wheel_scale,
                                                   scr.hud_height * WHEEL_CENTER_COUNT_HEIGHT_FRAC));
                    int count_y = Q_rint(icon_cy + (icon_h * 0.5f) + (count_h * 0.55f) + 2.0f);
                    wheel_draw_sb_number(Q_rint(center_x), count_y, count_h,
                                         wheel_alpha, count, warn_low);
                }
            }
        }
    }

    // Cursor indicator knob (positioned in canonical wheel units scaled to HUD)
    int wheel_button_draw_size = max(1, Q_rint((scr.wheel_button_size > 0 ? scr.wheel_button_size : 64) * wheel_scale));
    R_DrawStretchPic(Q_rint(center_x + (cl.wheel.position[0] * wheel_scale) - (wheel_button_draw_size * 0.5f)),
                     Q_rint(center_y + (cl.wheel.position[1] * wheel_scale) - (wheel_button_draw_size * 0.5f)),
                     wheel_button_draw_size, wheel_button_draw_size,
                     COLOR_SETA_F(COLOR_WHITE, wheel_alpha * 0.5f), scr.wheel_button);

    wheel_draw_drop_hints(center_x, center_y, wheel_draw_size, wheel_scale, wheel_alpha);

    R_SetScale(scr.hud_scale);
}

void CL_Wheel_Precache(void)
{
    scr.carousel_selected = R_RegisterImage("carousel/selected", IT_PIC, IF_PERMANENT | IF_OPTIONAL);
    scr.wheel_circle = R_RegisterImage("/gfx/weaponwheel.png", IT_PIC, IF_PERMANENT | IF_OPTIONAL);
    if (scr.wheel_circle)
        R_GetPicSize(&scr.wheel_size, &scr.wheel_size, scr.wheel_circle);
    else
        scr.wheel_size = 768;

    scr.wheel_button = R_RegisterImage("/gfx/wheelbutton.png", IT_PIC, IF_PERMANENT | IF_OPTIONAL);
    if (scr.wheel_button)
        R_GetPicSize(&scr.wheel_button_size, &scr.wheel_button_size, scr.wheel_button);
    else
        scr.wheel_button_size = 64;

    scr.wheel_arrow = wheel_create_arrow_pic();
    cl.wheel.timescale = 1.0f;
}

static void CL_Wheel_Next_f(void)
{
    CL_Wheel_StepSelection(1);
}

static void CL_Wheel_Prev_f(void)
{
    CL_Wheel_StepSelection(-1);
}

void CL_Wheel_Init(void)
{
    Cmd_AddCommand("cl_wheel_next", CL_Wheel_Next_f);
    Cmd_AddCommand("cl_wheel_prev", CL_Wheel_Prev_f);
    wc_screen_frac_y = Cvar_Get("wc_screen_frac_y", "0.72", 0);
    wc_timeout = Cvar_Get("wc_timeout", "400", 0);
    wc_lock_time = Cvar_Get("wc_lock_time", "300", 0);
    wc_ammo_scale = Cvar_Get("wc_ammo_scale", "0.66", 0);

    cl_weapon_bar = Cvar_Get("cl_weapon_bar", "5", CVAR_ARCHIVE);
    cl_weapon_bar_legacy = Cvar_Get("cl_weaponBar", cl_weapon_bar->string, CVAR_NOARCHIVE);
    cl_weapon_bar->changed = weapon_bar_alias_changed;
    cl_weapon_bar_legacy->changed = weapon_bar_alias_changed;

    ww_ammo_size = Cvar_Get("ww_ammo_size", "24.0", 0);
    ww_arrow_offset = Cvar_Get("ww_arrow_offset", "136.0", 0);
    ww_controller_exit_timeout = Cvar_Get("ww_controller_exit_timeout", "150", CVAR_ARCHIVE);
    ww_deadzone_timeout = Cvar_Get("ww_deadzone_timeout", "350", CVAR_ARCHIVE);
    ww_hover_scale = Cvar_Get("ww_hover_scale", "2.0", 0);
    ww_hover_time = Cvar_Get("ww_hover_time", "200", 0);
    ww_mouse_deadzone_speed = Cvar_Get("ww_mouse_deadzone_speed", "0.5", CVAR_ARCHIVE);
    ww_mouse_sensitivity = Cvar_Get("ww_mouse_sensitivity", "0.75", CVAR_ARCHIVE);
    ww_popout_amount = Cvar_Get("ww_popout_amount", "4.0", 0);
    ww_popout_speed = Cvar_Get("ww_popout_speed", "7.2", 0);
    ww_screen_frac_x = Cvar_Get("ww_screen_frac_x", "0.76", 0);
    ww_screen_frac_y = Cvar_Get("ww_screen_frac_y", "0.5", 0);
    ww_size = Cvar_Get("ww_size", "95.0", CVAR_ARCHIVE);
    ww_timer_speed = Cvar_Get("ww_timer_speed", "3.0", CVAR_ARCHIVE);
    ww_unavailable_shade_value = Cvar_Get("ww_unavailable_shade_value", "80", CVAR_ARCHIVE);
    ww_underpic_nudge_amount = Cvar_Get("ww_underpic_nudge_amount", "4.0", 0);

    weapon_bar_last_mode = WEAPON_BAR_TIMED_Q2R;
    wheel_last_update_ms = 0;
    CL_Wheel_Reset();
}
