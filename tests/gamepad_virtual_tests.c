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

#include "client/input_policy.h"

#include <SDL3/SDL.h>

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int g_failures = 0;

#define CHECK(cond)                                                               \
    do {                                                                          \
        if (!(cond)) {                                                            \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);       \
            g_failures++;                                                         \
        }                                                                         \
    } while (0)

static SDL_JoystickID attach_virtual_pad(const char *name, Uint16 vendor, Uint16 product)
{
    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.vendor_id = vendor;
    desc.product_id = product;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    desc.button_mask = (1u << SDL_GAMEPAD_BUTTON_SOUTH) |
                       (1u << SDL_GAMEPAD_BUTTON_EAST) |
                       (1u << SDL_GAMEPAD_BUTTON_WEST) |
                       (1u << SDL_GAMEPAD_BUTTON_NORTH) |
                       (1u << SDL_GAMEPAD_BUTTON_LEFT_SHOULDER) |
                       (1u << SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER) |
                       (1u << SDL_GAMEPAD_BUTTON_START);
    desc.axis_mask = (1u << SDL_GAMEPAD_AXIS_LEFTX) |
                     (1u << SDL_GAMEPAD_AXIS_LEFTY) |
                     (1u << SDL_GAMEPAD_AXIS_RIGHTX) |
                     (1u << SDL_GAMEPAD_AXIS_RIGHTY) |
                     (1u << SDL_GAMEPAD_AXIS_LEFT_TRIGGER) |
                     (1u << SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
    desc.name = name;
    return SDL_AttachVirtualJoystick(&desc);
}

int main(void)
{
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (!SDL_Init(SDL_INIT_JOYSTICK | SDL_INIT_GAMEPAD)) {
        fprintf(stderr, "SDL_Init(JOYSTICK|GAMEPAD) failed: %s\n", SDL_GetError());
        return 1;
    }

    /* Attach two distinct physical-style pads and a virtual remapper twin */
    SDL_JoystickID id_xbox = attach_virtual_pad("Xbox Wireless Controller", 0x045Eu, 0x0B12u);
    SDL_JoystickID id_ps5  = attach_virtual_pad("DualSense Wireless Controller", 0x054Cu, 0x0CE6u);
    SDL_JoystickID id_twin = attach_virtual_pad("Steam Virtual Gamepad", 0x28DEu, 0x11FFu);

    CHECK(id_xbox != 0);
    CHECK(id_ps5 != 0);
    CHECK(id_twin != 0);
    CHECK(SDL_IsJoystickVirtual(id_xbox));
    CHECK(SDL_IsJoystickVirtual(id_ps5));
    CHECK(SDL_IsJoystickVirtual(id_twin));

    SDL_Gamepad *gp_xbox = SDL_OpenGamepad(id_xbox);
    SDL_Gamepad *gp_ps5  = SDL_OpenGamepad(id_ps5);
    SDL_Gamepad *gp_twin = SDL_OpenGamepad(id_twin);
    CHECK(gp_xbox != NULL);
    CHECK(gp_ps5 != NULL);
    CHECK(gp_twin != NULL);

    SDL_Joystick *j_xbox = gp_xbox ? SDL_GetGamepadJoystick(gp_xbox) : NULL;
    SDL_Joystick *j_ps5  = gp_ps5  ? SDL_GetGamepadJoystick(gp_ps5)  : NULL;
    SDL_Joystick *j_twin = gp_twin ? SDL_GetGamepadJoystick(gp_twin) : NULL;
    CHECK(j_xbox != NULL && j_ps5 != NULL && j_twin != NULL);

    if (j_xbox && j_ps5 && j_twin) {
        in_pad_handover_state_t hs;
        memset(&hs, 0, sizeof(hs));
        IN_Pad_HandoverReset(&hs, (uint32_t)id_xbox, false);

        /* 1. Drive real virtual stick + trigger + South button on Xbox pad.
         * Note: SDL3 virtual joystick trigger axes span [-32768..+32767] and map
         * to SDL_GetGamepadAxis [0..32767] (0.80 -> +19660, 0.90 -> +26214). */
        CHECK(SDL_SetJoystickVirtualAxis(j_xbox, SDL_GAMEPAD_AXIS_LEFTX, 24576));
        CHECK(SDL_SetJoystickVirtualAxis(j_xbox, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 19660));
        CHECK(SDL_SetJoystickVirtualButton(j_xbox, SDL_GAMEPAD_BUTTON_SOUTH, true));
        SDL_UpdateJoysticks();

        float lx = IN_NormalizeSignedAxis16(SDL_GetGamepadAxis(gp_xbox, SDL_GAMEPAD_AXIS_LEFTX));
        float rt = IN_NormalizeSignedAxis16(SDL_GetGamepadAxis(gp_xbox, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER));
        bool south = SDL_GetGamepadButton(gp_xbox, SDL_GAMEPAD_BUTTON_SOUTH);
        CHECK(fabsf(lx - 0.75f) < 0.02f);
        CHECK(fabsf(rt - 0.80f) < 0.02f);
        CHECK(south);

        bool twin_ignored = false;
        in_pad_handover_candidate_t cx = {
            .instance_id = (uint32_t)id_xbox,
            .name = SDL_GetGamepadName(gp_xbox),
            .is_virtual_twin = IN_Pad_IsVirtualRemapperName(SDL_GetGamepadName(gp_xbox)),
            .has_button_press = south,
            .max_trigger = rt,
            .max_stick = fabsf(lx),
            .timestamp_ms = 2000u,
        };
        CHECK(!cx.is_virtual_twin);
        CHECK(!IN_Pad_EvaluateHandover(&hs, &cx, true, &twin_ignored));
        CHECK(hs.active_id == (uint32_t)id_xbox);

        /* 2. Steam Virtual Gamepad echoes South button 30 ms later -> ignored! */
        CHECK(SDL_SetJoystickVirtualButton(j_twin, SDL_GAMEPAD_BUTTON_SOUTH, true));
        SDL_UpdateJoysticks();
        bool twin_south = SDL_GetGamepadButton(gp_twin, SDL_GAMEPAD_BUTTON_SOUTH);
        CHECK(twin_south);

        in_pad_handover_candidate_t ct = {
            .instance_id = (uint32_t)id_twin,
            .name = SDL_GetGamepadName(gp_twin),
            .is_virtual_twin = IN_Pad_IsVirtualRemapperName(SDL_GetGamepadName(gp_twin)),
            .has_button_press = twin_south,
            .timestamp_ms = 2030u,
        };
        CHECK(ct.is_virtual_twin);
        CHECK(!IN_Pad_EvaluateHandover(&hs, &ct, true, &twin_ignored));
        CHECK(twin_ignored && hs.active_id == (uint32_t)id_xbox && hs.twin_echoes_ignored == 1u);

        /* 3. Player picks up DualSense pad and pulls LT + presses East -> seamless handover! */
        CHECK(SDL_SetJoystickVirtualAxis(j_ps5, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 26214));
        CHECK(SDL_SetJoystickVirtualButton(j_ps5, SDL_GAMEPAD_BUTTON_EAST, true));
        SDL_UpdateJoysticks();

        float ps_lt = IN_NormalizeSignedAxis16(SDL_GetGamepadAxis(gp_ps5, SDL_GAMEPAD_AXIS_LEFT_TRIGGER));
        bool ps_east = SDL_GetGamepadButton(gp_ps5, SDL_GAMEPAD_BUTTON_EAST);
        CHECK(fabsf(ps_lt - 0.90f) < 0.02f && ps_east);

        in_pad_handover_candidate_t cp = {
            .instance_id = (uint32_t)id_ps5,
            .name = SDL_GetGamepadName(gp_ps5),
            .is_virtual_twin = IN_Pad_IsVirtualRemapperName(SDL_GetGamepadName(gp_ps5)),
            .has_button_press = ps_east,
            .max_trigger = ps_lt,
            .timestamp_ms = 2150u,
        };
        CHECK(!cp.is_virtual_twin);
        CHECK(IN_Pad_EvaluateHandover(&hs, &cp, true, &twin_ignored));
        CHECK(!twin_ignored && hs.active_id == (uint32_t)id_ps5 && hs.handover_count == 1u);

        /* 4. Rumble API executes cleanly on virtual gamepad without crash */
        (void)SDL_RumbleGamepad(gp_ps5, 32768u, 16384u, 50u);
        (void)SDL_RumbleGamepadTriggers(gp_ps5, 16384u, 32768u, 50u);

        /* 5. Active pad disconnect triggers SP auto-pause check cleanly */
        SDL_CloseGamepad(gp_ps5);
        gp_ps5 = NULL;
        CHECK(SDL_DetachVirtualJoystick(id_ps5));
        id_ps5 = 0;
        SDL_UpdateJoysticks();
        CHECK(IN_Pad_ShouldAutoPauseOnDisconnect(true, true, true, false, false, false,
                                                 hs.active_id != (uint32_t)id_xbox));
    }

    if (gp_xbox) SDL_CloseGamepad(gp_xbox);
    if (gp_ps5)  SDL_CloseGamepad(gp_ps5);
    if (gp_twin) SDL_CloseGamepad(gp_twin);
    if (id_xbox) SDL_DetachVirtualJoystick(id_xbox);
    if (id_ps5)  SDL_DetachVirtualJoystick(id_ps5);
    if (id_twin) SDL_DetachVirtualJoystick(id_twin);

    SDL_Quit();

    if (g_failures) {
        fprintf(stderr, "gamepad_virtual_tests: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("gamepad_virtual_tests: all SDL3 virtual joystick multi-pad & twin-guard checks passed\n");
    return 0;
}
