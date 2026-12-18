/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

#pragma once

#include "shared/kmq2_game.h"

/*
 * Blendo's x86 g_local.h and laz_misc.h, verified against retail parlo1.sav.
 * These fields are private to this particular module layout. Keep them out of
 * the shared edict prefix. See 2026-12-17-gravitybone-save-relocation.md.
 */
enum {
    GB_EDICT32_SIZE = 1892,
    GB_INUSE_OFFSET = 108,
    GB_CLASS_ID_OFFSET = 280,
    GB_PLAY_OFFSET = 556,
    GB_STYLE_OFFSET = 768,
    GB_TARGET_EFFECT = 137
};

typedef struct {
    uint32_t play[UINT8_MAX + 1];  // style is a temporary event number
} gb_effects_t;

static inline bool GB_HasEffectLayout(kmq2_abi_mode_t abi, int stride)
{
    return abi == KMQ2_ABI_GRAVITYBONE && sizeof(void *) == 4 && stride == GB_EDICT32_SIZE;
}

/*
 * SP_target_effect selects play solely by style. WriteLevel omits play from
 * its function fixups, so ReadLevel can leave a pointer to an unloaded DLL.
 * Remember the freshly spawned map's callbacks before ReadLevel replaces the
 * edicts. Only install those trusted values, even when the DLL did not move.
 */
static inline bool GB_LevelEffects(gb_effects_t *effects, kmq2_game_export_t *game, bool restore)
{
    if (!game->edicts || game->edict_size != GB_EDICT32_SIZE ||
        game->num_edicts < 0 || game->num_edicts > game->max_edicts ||
        game->max_edicts > MAX_EDICTS)
        return false;

    for (int i = 0; i < game->num_edicts; i++) {
        byte *ent = (byte *)game->edicts + (size_t)i * GB_EDICT32_SIZE;
        uint32_t inuse, class_id, style;
        memcpy(&inuse, ent + GB_INUSE_OFFSET, sizeof(inuse));
        memcpy(&class_id, ent + GB_CLASS_ID_OFFSET, sizeof(class_id));
        if (!inuse || class_id != GB_TARGET_EFFECT)
            continue;

        memcpy(&style, ent + GB_STYLE_OFFSET, sizeof(style));
        if (style > UINT8_MAX)
            return false;
        uint32_t *play = &effects->play[style];
        if (restore) {
            if (!*play)
                return false;
            memcpy(ent + GB_PLAY_OFFSET, play, sizeof(*play));
        } else {
            memcpy(play, ent + GB_PLAY_OFFSET, sizeof(*play));
        }
    }
    return true;
}
