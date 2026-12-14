/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "client/input_policy.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static int g_failures = 0;

static void check_cond(bool cond, const char *expr, int line)
{
    if (cond)
        return;
    fprintf(stderr, "FAIL line %d: %s\n", line, expr);
    g_failures++;
}

static bool near_f(float actual, float expected, float tol)
{
    return fabsf(actual - expected) <= tol;
}

#define CHECK(expr) check_cond((expr), #expr, __LINE__)

static void test_pointer_ownership(void)
{
    const unsigned K_CON = 1u << 0;
    const unsigned K_MSG = 1u << 1;
    const unsigned K_MNU = 1u << 2;

    in_pointer_owner_inputs_t in = { 0, K_CON, K_MNU, true };
    CHECK(IN_ResolvePointerOwner(in) == IN_POINTER_GAMEPLAY);

    in.key_dest = K_MSG;
    CHECK(IN_ResolvePointerOwner(in) == IN_POINTER_GAMEPLAY);

    in.key_dest = K_MNU;
    CHECK(IN_ResolvePointerOwner(in) == IN_POINTER_MENU);

    in.key_dest = K_CON;
    CHECK(IN_ResolvePointerOwner(in) == IN_POINTER_CONSOLE);

    in.key_dest = K_CON | K_MNU;
    CHECK(IN_ResolvePointerOwner(in) == IN_POINTER_CONSOLE);

    in.console_uses_absolute_pointer = false;
    CHECK(IN_ResolvePointerOwner(in) == IN_POINTER_GAMEPLAY);

    CHECK(!IN_PointerOwnerReportsAbsolute(IN_POINTER_GAMEPLAY));
    CHECK(!IN_PointerOwnerReportsAbsolute(IN_POINTER_CONSOLE));
    CHECK(IN_PointerOwnerReportsAbsolute(IN_POINTER_MENU));
}

static void test_pointer_presentation(void)
{
    // Active windowed gameplay captures relative pointer and hides system cursor
    in_pointer_mode_inputs_t in = {
        .owner = IN_POINTER_GAMEPLAY,
        .fullscreen = false,
        .focused = true,
        .minimized = false,
        .headless = false,
        .nograb = false,
        .relative_available = true,
        .menu_hides_system_cursor = false,
        .pointer_in_window = true,
    };
    in_pointer_mode_t m = IN_ResolvePointerMode(in);
    CHECK(m.drive_input && m.relative_motion && m.confine_to_window &&
          !m.show_system_cursor && !m.report_absolute && m.recenter_pointer);

    // Headless runs NEVER grab, confine, capture, hide cursor, or recenter pointer
    in.headless = true;
    m = IN_ResolvePointerMode(in);
    CHECK(!m.drive_input && !m.relative_motion && !m.confine_to_window &&
          m.show_system_cursor && !m.report_absolute && !m.recenter_pointer);
    in.fullscreen = true;
    in.owner = IN_POINTER_MENU;
    in.menu_hides_system_cursor = true;
    m = IN_ResolvePointerMode(in);
    CHECK(!m.drive_input && !m.relative_motion && !m.confine_to_window &&
          m.show_system_cursor && !m.report_absolute && !m.recenter_pointer);
    in.headless = false;
    in.fullscreen = false;
    in.owner = IN_POINTER_GAMEPLAY;
    in.menu_hides_system_cursor = false;

    // Unfocused or minimized releases everything and restores cursor
    in.focused = false;
    m = IN_ResolvePointerMode(in);
    CHECK(!m.drive_input && !m.relative_motion && !m.confine_to_window &&
          m.show_system_cursor && !m.report_absolute && !m.recenter_pointer);

    in.focused = true;
    in.minimized = true;
    m = IN_ResolvePointerMode(in);
    CHECK(!m.drive_input && !m.relative_motion && !m.confine_to_window && m.show_system_cursor);

    // in_nograb suppresses relative capture and leaves cursor visible & unconfined
    in.minimized = false;
    in.nograb = true;
    m = IN_ResolvePointerMode(in);
    CHECK(!m.drive_input && !m.relative_motion && !m.confine_to_window && m.show_system_cursor);

    // Windowed menu uses absolute pointer, never confined, OS cursor visible
    in.nograb = false;
    in.owner = IN_POINTER_MENU;
    in.fullscreen = false;
    in.menu_hides_system_cursor = false;
    in.pointer_in_window = true;
    m = IN_ResolvePointerMode(in);
    CHECK(m.drive_input && m.report_absolute && !m.relative_motion &&
          !m.confine_to_window && m.show_system_cursor && !m.recenter_pointer);

    // Fullscreen menu NEVER clamps/confines OS pointer to window bounds;
    // hides OS cursor only while pointer is inside the window, and restores it outside.
    in.fullscreen = true;
    in.menu_hides_system_cursor = true;
    in.pointer_in_window = true;
    m = IN_ResolvePointerMode(in);
    CHECK(m.drive_input && m.report_absolute && !m.relative_motion &&
          !m.confine_to_window && !m.show_system_cursor && !m.recenter_pointer);

    in.pointer_in_window = false;
    m = IN_ResolvePointerMode(in);
    CHECK(m.drive_input && m.report_absolute && !m.relative_motion &&
          !m.confine_to_window && m.show_system_cursor && !m.recenter_pointer);

    // Fullscreen console does NOT confine mouse; hides cursor only when in-window
    in.owner = IN_POINTER_CONSOLE;
    in.pointer_in_window = true;
    m = IN_ResolvePointerMode(in);
    CHECK(!m.drive_input && !m.report_absolute && !m.relative_motion &&
          !m.confine_to_window && !m.show_system_cursor);

    in.pointer_in_window = false;
    m = IN_ResolvePointerMode(in);
    CHECK(!m.drive_input && !m.report_absolute && !m.relative_motion &&
          !m.confine_to_window && m.show_system_cursor);

    // Windowed console frees cursor completely
    in.fullscreen = false;
    in.pointer_in_window = true;
    m = IN_ResolvePointerMode(in);
    CHECK(!m.drive_input && !m.report_absolute && !m.relative_motion &&
          !m.confine_to_window && m.show_system_cursor);
}

static void test_pointer_projection(void)
{
    in_pointer_pos_t p = IN_ProjectPointerToDrawable(100, 50, 800, 600, 1600, 1200);
    CHECK(p.x == 200 && p.y == 100);
    CHECK(IN_PointerInBounds(p.x, p.y, 1600, 1200));

    // Do NOT clamp out-of-window coordinates to window bounds; preserve real projected
    // negative and past-edge coordinates so callers distinguish in-window vs out-of-window.
    p = IN_ProjectPointerToDrawable(-25, 650, 800, 600, 1600, 1200);
    CHECK(p.x == -50 && p.y == 1300);
    CHECK(!IN_PointerInBounds(p.x, p.y, 1600, 1200));

    // Small negative coordinates floor strictly below zero even when downscaling
    p = IN_ProjectPointerToDrawable(-1, -1, 1600, 1200, 800, 600);
    CHECK(p.x == -1 && p.y == -1);
    CHECK(!IN_PointerInBounds(p.x, p.y, 800, 600));

    // Overflow-safe large coordinates saturate only at INT_MAX/INT_MIN without UB
    p = IN_ProjectPointerToDrawable(INT_MAX, INT_MIN, 1, 1, 4, 4);
    CHECK(p.x == INT_MAX && p.y == INT_MIN);

    // Float projection preserves subpixel precision, does not clamp out-of-bounds,
    // floors negative values below zero, and sanitizes non-finite inputs
    p = IN_ProjectFloatPointerToDrawable(0.5f, 0.5f, 100, 100, 200, 200);
    CHECK(p.x == 1 && p.y == 1);
    CHECK(IN_FloatPointerInBounds(0.5f, 0.5f, 100.0f, 100.0f));

    p = IN_ProjectFloatPointerToDrawable(-0.25f, 100.25f, 100, 100, 200, 200);
    CHECK(p.x == -1 && p.y == 200);
    CHECK(!IN_FloatPointerInBounds(-0.25f, 100.25f, 100.0f, 100.0f));

    p = IN_ProjectFloatPointerToDrawable(NAN, INFINITY, 800, 600, 1600, 1200);
    CHECK(p.x == 0 && p.y == 0);
    CHECK(!IN_FloatPointerInBounds(NAN, 10.0f, 800.0f, 600.0f));
}

static void test_checked_parsing_and_generations(void)
{
    CHECK(IN_IsCanonicalCommandSegment("+forward", "+forward"));
    CHECK(IN_IsCanonicalCommandSegment("  +FoRwArD\t ", "+forward"));
    CHECK(!IN_IsCanonicalCommandSegment("+forward extra", "+forward"));
    CHECK(!IN_IsCanonicalCommandSegment(NULL, "+forward"));

    unsigned uval = 0;
    CHECK(IN_ParseUnsignedInputArg("0", &uval) && uval == 0u);
    CHECK(IN_ParseUnsignedInputArg("4294967295", &uval) && uval == 4294967295u);
    CHECK(!IN_ParseUnsignedInputArg("4294967296", &uval));
    CHECK(!IN_ParseUnsignedInputArg("-1", &uval));
    CHECK(!IN_ParseUnsignedInputArg("12x", &uval));
    CHECK(!IN_ParseUnsignedInputArg("", &uval));

    int sval = 0;
    CHECK(IN_ParseSignedInputArg("-1", &sval) && sval == -1);
    CHECK(IN_ParseSignedInputArg("+42", &sval) && sval == 42);
    CHECK(IN_ParseSignedInputArg("2147483647", &sval) && sval == INT_MAX);
    CHECK(IN_ParseSignedInputArg("-2147483648", &sval) && sval == INT_MIN);
    CHECK(!IN_ParseSignedInputArg("2147483648", &sval));
    CHECK(!IN_ParseSignedInputArg("-2147483649", &sval));
    CHECK(!IN_ParseSignedInputArg("1x", &sval));

    CHECK(IN_SaturatingAddInt(INT_MAX - 1, 10) == INT_MAX);
    CHECK(IN_SaturatingAddInt(INT_MIN + 1, -10) == INT_MIN);
    CHECK(IN_SaturatingAddUnsigned(UINT_MAX - 1u, 10u) == UINT_MAX);

    // Wraparound across UINT_MAX
    CHECK(IN_BoundedElapsedMs(UINT_MAX - 2u, 3u, 500u) == 6u);
    CHECK(IN_BoundedElapsedMs(100u, 90u, 20u) == 20u);

    in_generation_tag_t tag = IN_ParseGenerationTag("fnt2-gen:42");
    CHECK(tag.tagged && tag.valid && tag.value == 42u);

    tag = IN_ParseGenerationTag("fnt2-gen:");
    CHECK(tag.tagged && !tag.valid);

    tag = IN_ParseGenerationTag("fnt2-gen:99999999999999");
    CHECK(tag.tagged && !tag.valid);

    tag = IN_ParseGenerationTag("12345");
    CHECK(!tag.tagged && !tag.valid);

    int sources[2] = { 200, 17 };
    CHECK(IN_RemoveHeldInputSource(sources, 200));
    CHECK(sources[0] == 17 && sources[1] == 0);
    CHECK(!IN_RemoveHeldInputSource(sources, 200));
    CHECK(!IN_RemoveHeldInputSource(sources, 0));
}

static void test_mouse_transform_and_filter(void)
{
    in_mouse_params_t p;
    memset(&p, 0, sizeof(p));
    p.style = IN_ACCEL_STYLE_CLASSIC;
    p.sensitivity = 3.0f;
    p.acceleration = 0.0f;
    p.fov_scale = 1.0f;
    p.frame_msec = 10;

    in_mouse_result_t r = IN_TransformMouseMotion(4.0f, -2.0f, &p);
    CHECK(near_f(r.x, 12.0f, 1e-4f));
    CHECK(near_f(r.y, -6.0f, 1e-4f));
    CHECK(!r.cpi_enabled);

    // Classic accel
    p.acceleration = 0.5f;
    r = IN_TransformMouseMotion(3.0f, 4.0f, &p); // mag = 5 -> eff = 3 + 2.5 = 5.5
    CHECK(near_f(r.effective_sensitivity, 5.5f, 1e-4f));
    CHECK(near_f(r.x, 16.5f, 1e-4f));
    CHECK(near_f(r.y, 22.0f, 1e-4f));

    // Power style 1 with offset
    p.style = IN_ACCEL_STYLE_POWER;
    p.sensitivity = 4.0f;
    p.acceleration = 2.0f;
    p.accel_offset = 0.5f;
    p.accel_power = 2.0f;
    p.frame_msec = 10;
    r = IN_TransformMouseMotion(10.0f, 0.0f, &p); // rate = 1.0, excess = 0.5 -> eff = 4 + 2 * 0.5 = 5
    CHECK(near_f(r.effective_sensitivity, 5.0f, 1e-4f));
    CHECK(near_f(r.x, 50.0f, 1e-4f));

    // Style 2: fnTech3 / QL CPI + signed power accel + cap
    p.style = IN_ACCEL_STYLE_CPI;
    p.counts_per_inch = 400.0f;
    p.sensitivity = 4.0f;
    p.acceleration = 0.0f;
    p.accel_offset = 0.0f;
    p.accel_power = 2.0f;
    r = IN_TransformMouseMotion(400.0f, 0.0f, &p); // 1 inch = 2.54 cm * 4 = 10.16
    CHECK(r.cpi_enabled);
    CHECK(near_f(r.x, 10.16f, 0.002f));
    CHECK(near_f(IN_MouseCpiAxisMultiplier(400.0f), 45.454545f, 0.001f));

    p.counts_per_inch = 0.0f;
    p.acceleration = 2.0f;
    r = IN_TransformMouseMotion(10.0f, 0.0f, &p); // rate=1, term=2*1=2 -> eff=6
    CHECK(near_f(r.effective_sensitivity, 6.0f, 1e-4f));

    p.acceleration = -2.0f;
    r = IN_TransformMouseMotion(10.0f, 0.0f, &p); // eff = 4 - 2 = 2
    CHECK(near_f(r.effective_sensitivity, 2.0f, 1e-4f));

    p.acceleration = 2.0f;
    p.sensitivity_cap = 5.0f;
    r = IN_TransformMouseMotion(10.0f, 0.0f, &p); // capped to 5
    CHECK(near_f(r.effective_sensitivity, 5.0f, 1e-4f));

    // Non-finite inputs sanitize to 0
    p.sensitivity = INFINITY;
    p.acceleration = NAN;
    r = IN_TransformMouseMotion(INFINITY, NAN, &p);
    CHECK(near_f(r.x, 0.0f, 1e-4f) && near_f(r.y, 0.0f, 1e-4f));

    // View angle filter moving average + external sync
    in_view_angle_filter_t vf;
    IN_ViewFilter_Init(&vf);
    in_view_angles_t b = IN_ViewFilter_Begin(&vf, (in_view_angles_t){ 0.0f, 0.0f }, 3);
    CHECK(near_f(b.yaw, 0.0f, 1e-4f));
    in_view_angles_t v = IN_ViewFilter_End(&vf, (in_view_angles_t){ -3.0f, 3.0f });
    CHECK(near_f(v.yaw, 3.0f, 1e-4f) && near_f(v.pitch, -3.0f, 1e-4f));

    b = IN_ViewFilter_Begin(&vf, v, 3);
    CHECK(near_f(b.yaw, 3.0f, 1e-4f));
    v = IN_ViewFilter_End(&vf, (in_view_angles_t){ -6.0f, 6.0f });
    CHECK(near_f(v.yaw, 4.5f, 1e-4f));

    // External delta (e.g. keyboard turn or centerview) shifts filter history seamlessly
    b = IN_ViewFilter_Begin(&vf, (in_view_angles_t){ v.pitch + 20.0f, v.yaw + 10.0f }, 3);
    CHECK(near_f(b.yaw, 16.0f, 1e-4f));
    CHECK(near_f(b.pitch, 14.0f, 1e-4f));

    CHECK(near_f(IN_FiniteAngleForShort(NAN), 0.0f, 1e-4f));
    CHECK(near_f(IN_FiniteAngleForShort(-90.0f), 270.0f, 1e-4f));
    CHECK(near_f(IN_FiniteAngleForShort(725.0f), 5.0f, 1e-4f));
}

static void test_modifiers_gamepad_and_unicode(void)
{
    // Physical modifier pair: releasing left while right held must NOT release logical modifier
    in_modifier_pair_t shift;
    IN_ModifierPair_Reset(&shift);
    CHECK(IN_ModifierPair_Update(&shift, false, true) == 1);
    CHECK(IN_ModifierPair_Update(&shift, true, true) == 0);
    CHECK(IN_ModifierPair_Update(&shift, false, false) == 0);
    CHECK(IN_ModifierPair_IsDown(&shift));
    CHECK(IN_ModifierPair_Update(&shift, true, false) == -1);
    CHECK(!IN_ModifierPair_IsDown(&shift));
    CHECK(IN_ModifierPair_Update(&shift, true, false) == 0);

    // Gamepad axis & stick shaping
    CHECK(near_f(IN_NormalizeSignedAxis16(-32768), -1.0f, 1e-4f));
    CHECK(near_f(IN_NormalizeSignedAxis16(0), 0.0f, 1e-4f));
    CHECK(near_f(IN_NormalizeSignedAxis16(32767), 1.0f, 1e-4f));

    in_stick_vec_t sv = IN_ShapeRadialStick(0.10f, 0.05f, 0.15f, 1.7f);
    CHECK(near_f(sv.x, 0.0f, 1e-4f) && near_f(sv.y, 0.0f, 1e-4f) && near_f(sv.magnitude, 0.0f, 1e-4f));

    sv = IN_ShapeRadialStick(1.0f, 0.0f, 0.15f, 2.0f);
    CHECK(near_f(sv.x, 1.0f, 1e-4f) && near_f(sv.y, 0.0f, 1e-4f));

    sv = IN_ShapeRadialStick(0.575f, 0.0f, 0.15f, 2.0f); // norm = 0.5 -> shaped = 0.25
    CHECK(near_f(sv.x, 0.25f, 1e-3f));

    CHECK(near_f(IN_ShapeTrigger(0.10f, 0.20f), 0.0f, 1e-4f));
    CHECK(near_f(IN_ShapeTrigger(0.60f, 0.20f), 0.5f, 1e-4f));
    CHECK(IN_StrongerJoystickAxis(-100, 50) == -100);
    CHECK(IN_StrongerJoystickAxis(50, -100) == -100);

    // UTF-8 / UTF-16
    in_utf8_encoded_t enc = IN_EncodeUtf8(0x20acu);
    CHECK(enc.size == 3 && enc.bytes[0] == 0xe2u && enc.bytes[1] == 0x82u && enc.bytes[2] == 0xacu);
    CHECK(IN_EncodeUtf8(0xd800u).size == 0);
    CHECK(IN_EncodeUtf8(0x110000u).size == 0);

    in_utf8_decoded_t dec = IN_DecodeUtf8(enc.bytes, enc.size);
    CHECK(dec.valid && dec.size == 3 && dec.codepoint == 0x20acu);

    const uint8_t overlong[] = { 0xc0u, 0xafu };
    dec = IN_DecodeUtf8(overlong, sizeof(overlong));
    CHECK(!dec.valid && dec.size == 1);

    const uint8_t surrogate[] = { 0xedu, 0xa0u, 0x80u };
    dec = IN_DecodeUtf8(surrogate, sizeof(surrogate));
    CHECK(!dec.valid && dec.size == 1);

    in_utf16_decoder_t u16;
    IN_Utf16Decoder_Reset(&u16);
    uint32_t cp = 0;
    CHECK(!IN_Utf16Decoder_Consume(&u16, 0xd83du, &cp));
    CHECK(IN_Utf16Decoder_Consume(&u16, 0xde80u, &cp) && cp == 0x1f680u);
    CHECK(IN_Utf16Decoder_Consume(&u16, 'A', &cp) && cp == 'A');
}

static void test_autohop_and_aim_assist(void)
{
    /* #91: cl_autohop strictly opt-in, MP-policy-aware, continuous swim underwater */
    CHECK(!IN_AutoHop_ShouldEmitJump(false, false, true, true, false, false));
    CHECK(IN_AutoHop_ShouldEmitJump(false, true, true, false, false, true)); /* disabled: raw hold */
    CHECK(IN_AutoHop_ShouldEmitJump(true, true, false, false, false, true)); /* MP blocked: raw hold */
    CHECK(IN_AutoHop_ShouldEmitJump(true, true, true, false, true, true));   /* underwater: swim up */
    CHECK(IN_AutoHop_ShouldEmitJump(true, true, true, true, false, false));  /* landing tick: jump */
    CHECK(!IN_AutoHop_ShouldEmitJump(true, true, true, true, false, true));  /* release edge */
    CHECK(!IN_AutoHop_ShouldEmitJump(true, true, true, false, false, false)); /* midair: release */

    /* #91: controller aim assist strictly opt-in and auto-disabled in MP */
    in_aim_assist_input_t in = {
        .strength = 0.0f,
        .allowed_in_session = true,
        .has_target = true,
        .stick_moving = true,
        .target_yaw_err_deg = 2.0f,
        .target_pitch_err_deg = 1.0f,
        .target_dist = 200.0f,
        .cone_deg = 8.0f,
        .dt_sec = 0.016f,
    };
    in_aim_assist_output_t out;
    IN_AimAssist_Compute(&in, &out);
    CHECK(!out.engaged && near_f(out.slowdown_factor, 1.0f, 1e-5f) && out.delta_yaw_deg == 0.0f);

    /* Disabled in competitive MP even with strength=1 */
    in.strength = 1.0f;
    in.allowed_in_session = false;
    IN_AimAssist_Compute(&in, &out);
    CHECK(!out.engaged && near_f(out.slowdown_factor, 1.0f, 1e-5f));

    /* Active in SP: slowdown engaged, magnetism only when stick_moving */
    in.allowed_in_session = true;
    in.stick_moving = false;
    IN_AimAssist_Compute(&in, &out);
    CHECK(out.engaged && out.slowdown_factor < 0.85f && out.delta_yaw_deg == 0.0f);

    in.stick_moving = true;
    IN_AimAssist_Compute(&in, &out);
    CHECK(out.engaged && out.slowdown_factor < 0.85f && out.delta_yaw_deg > 0.0f && out.delta_pitch_deg > 0.0f);

    /* Outside cone: zero engagement */
    in.target_yaw_err_deg = 12.0f;
    IN_AimAssist_Compute(&in, &out);
    CHECK(!out.engaged && near_f(out.slowdown_factor, 1.0f, 1e-5f));

    /* #104: Q1 gamepad swim-up & opt-in cl_smartjump */
    bool btn = false;
    float up = 0.0f;
    IN_Q1_ComputeJumpSwim(false, true, false, 200.0f, &btn, &up);
    CHECK(!btn && up == 0.0f);

    /* Default smartjump=0 underwater: emits BOTH upward swim velocity AND jump button */
    IN_Q1_ComputeJumpSwim(true, true, false, 200.0f, &btn, &up);
    CHECK(btn && near_f(up, 200.0f, 1e-5f));

    /* Opt-in smartjump=1 underwater: suppresses jump button while keeping full swim-up */
    IN_Q1_ComputeJumpSwim(true, true, true, 200.0f, &btn, &up);
    CHECK(!btn && near_f(up, 200.0f, 1e-5f));

    /* On dry land with smartjump=1: jump button still emitted normally */
    IN_Q1_ComputeJumpSwim(true, false, true, 200.0f, &btn, &up);
    CHECK(btn && near_f(up, 200.0f, 1e-5f));
}

int main(void)
{
    test_pointer_ownership();
    test_pointer_presentation();
    test_pointer_projection();
    test_checked_parsing_and_generations();
    test_mouse_transform_and_filter();
    test_modifiers_gamepad_and_unicode();
    test_autohop_and_aim_assist();

    if (g_failures) {
        fprintf(stderr, "input_policy_tests: %d failure(s)\n", g_failures);
        return 1;
    }

    printf("input_policy_tests: all checks passed\n");
    return 0;
}
