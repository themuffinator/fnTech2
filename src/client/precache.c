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

//
// cl_precache.c
//

#include "client.h"
#include "client/liquid_splash.h"
#include "client/pickup_visibility.h"
#include "q1/q1_wad.h"
#include "kingpin_client.h"
#include "common/game_profile.h"
#include "common/relight.h"
#include "format/skm.h"

#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>

#if 0
// Testing for CL_ParsePlayerSkin()
static void test_parse_player_skin(const char* string, bool parse_dogtag, const char* expect_name, const char* expect_model, const char* expect_skin, const char* expect_dogtag)
{
    char name[MAX_QPATH];
    char model[MAX_QPATH];
    char skin[MAX_QPATH];
    char dogtag[MAX_QPATH];

    CL_ParsePlayerSkin(name, model, skin, dogtag, parse_dogtag, string);
    Q_assert(strcmp(name, expect_name) == 0);
    Q_assert(strcmp(model, expect_model) == 0);
    Q_assert(strcmp(skin, expect_skin) == 0);
    Q_assert(strcmp(dogtag, expect_dogtag) == 0);
}

void test_CL_ParsePlayerSkin(void)
{
    test_parse_player_skin("unnamed\\male/grunt\\default", true, "unnamed", "male", "grunt", "default");
    test_parse_player_skin("unnamed\\male/grunt", false, "unnamed", "male", "grunt", "default");
    test_parse_player_skin("unnamed\\male\\grunt", false, "unnamed", "male", "grunt", "default");

    test_parse_player_skin("unnamed\\/grunt\\default", true, "unnamed", "male", "grunt", "default");
    test_parse_player_skin("unnamed\\/grunt", false, "unnamed", "male", "grunt", "default");

    test_parse_player_skin("Name\\Model/Skin\\Dogtag", true, "Name", "Model", "Skin", "Dogtag");

    test_parse_player_skin("Name\\Model\\Dogtag", true, "Name", "male", "grunt", "Dogtag");
    test_parse_player_skin("Name\\\\Dogtag", true, "Name", "male", "grunt", "Dogtag");
    test_parse_player_skin("Name\\\\", true, "Name", "male", "grunt", "default");

    test_parse_player_skin("Name\\Model/Skin\\", true, "Name", "Model", "Skin", "default");
    test_parse_player_skin("Name\\male\\Dogtag", true, "Name", "male", "grunt", "Dogtag");
    test_parse_player_skin("Name\\female\\Dogtag", true, "Name", "female", "athena", "Dogtag");
}
#endif

/*
================
CL_ParsePlayerSkin

Breaks up playerskin into name (optional), model and skin components.
If model or skin are found to be invalid, replaces them with sane defaults.
================
*/
void CL_ParsePlayerSkin(char *name, char *model, char *skin, char *dogtag, bool parse_dogtag, const char *s)
{
    char buf[MAX_QPATH * 4];
    char *t;

    Q_strlcpy(buf, s, sizeof(buf));

    // isolate the player's name
    size_t name_len;
    char *model_str;
    t = strchr(buf, '\\');
    if (t) {
        name_len = t - buf;
        *t = 0;
        model_str = t + 1;
    } else {
        model_str = buf;
        name_len = 0;
    }

    char *skin_str = NULL;
    // isolate the model name
    t = strchr(model_str, '/');
    if (!t && !parse_dogtag) {
        /* Using '\\' as a separator for the skin name is technically incorrect;
         * even early game code always produced "model/skin", yet the backslash
         * was considered as a separator.
         * This means it's probably a compatibility measure for even earlier code,
         * and probably not needed any more...
         * Still, keep it for compatibility's sake when dealing with userinfo
         * from non-rerelease servers. */
        t = strchr(model_str, '\\');
    }
    if (t) {
        skin_str = t + 1;
        *t = 0;
    }

    // isolate the dogtag name
    const char *dogtag_str = "";
    if (parse_dogtag) {
        char *search_str = skin_str ? skin_str : model_str;
        t = strchr(search_str, '\\');
        if (t) {
            dogtag_str = t + 1;
            *t = 0;
        }
    }

    // copy the player's name
    if (name) {
        Q_strnlcpy(name, buf, name_len, MAX_QPATH);
    }
    // fix empty model to male
    if (!*model_str)
        Q_strlcpy(model, "male", MAX_QPATH);
    else
        Q_strlcpy(model, model_str, MAX_QPATH);
    if (skin_str)
        Q_strlcpy(skin, skin_str, MAX_QPATH);
    else
        skin[0] = 0;
    if (!*dogtag_str)
        Q_strlcpy(dogtag, "default", MAX_QPATH);
    else
        Q_strlcpy(dogtag, dogtag_str, MAX_QPATH);

    // apply restrictions on skins
    if (cl_noskins->integer == 2 || !COM_IsPath(skin))
        goto default_skin;

    if (cl_noskins->integer || !COM_IsPath(model))
        goto default_model;

    return;

default_skin:
    if (!Q_stricmp(model, "female")) {
        Q_strlcpy(model, "female", MAX_QPATH);
        Q_strlcpy(skin, "athena", MAX_QPATH);
    } else {
default_model:
        Q_strlcpy(model, "male", MAX_QPATH);
        Q_strlcpy(skin, "grunt", MAX_QPATH);
    }
}

/*
================
CL_LoadClientinfo

================
*/
void CL_LoadClientinfo(clientinfo_t *ci, const char *s)
{
    int         i;
    char        model_name[MAX_QPATH];
    char        skin_name[MAX_QPATH];
    char        dogtag_name[MAX_QPATH];
    char        model_filename[MAX_QPATH];
    char        skin_filename[MAX_QPATH];
    char        weapon_filename[MAX_QPATH];
    char        icon_filename[MAX_QPATH];
    char        dogtag_filename[MAX_QPATH];
    bool        parse_dogtag = cls.serverProtocol == PROTOCOL_VERSION_RERELEASE;

    CL_ParsePlayerSkin(ci->name, model_name, skin_name, dogtag_name, parse_dogtag, s);
    ci->skm_skinnum = -1;
    ci->disguise_skin = 0;
    ci->disguise_skin_epoch = 0;
    ci->disguise_skin_resolved = false;

    if (Com_GameIsSiN()) {
        /* SiN players use .def/.sbm/.sam models rather than Q2 players/male/tris.md2. */
        ci->model = 0;
        ci->skin = 0;
        ci->icon_name[0] = 0;
        ci->weaponmodel[0] = 0;
        Q_strlcpy(ci->model_name, model_name, sizeof(ci->model_name));
        Q_strlcpy(ci->skin_name, skin_name, sizeof(ci->skin_name));
        ci->dogtag_name[0] = 0;
        return;
    }

    if (Com_GameIsHeretic2()) {
        Q_concat(model_filename, sizeof(model_filename),
                 "players/", model_name, "/tris.fm");
        ci->model = R_RegisterModel(model_filename);
        if (!ci->model && Q_stricmp(model_name, "male")) {
            strcpy(model_name, "male");
            strcpy(model_filename, "players/male/tris.fm");
            ci->model = R_RegisterModel(model_filename);
        }

        Q_concat(skin_filename, sizeof(skin_filename),
                 "players/", model_name, "/", skin_name, ".m8");
        ci->skin = R_RegisterSkin(skin_filename);
        if (!ci->skin && !Q_stricmp(model_name, "female")) {
            strcpy(skin_name, "Kiera");
            strcpy(skin_filename, "players/female/Kiera.m8");
            ci->skin = R_RegisterSkin(skin_filename);
        }
        if (!ci->skin) {
            strcpy(model_name, "male");
            strcpy(model_filename, "players/male/tris.fm");
            if (!ci->model)
                ci->model = R_RegisterModel(model_filename);
            strcpy(skin_name, "Corvus");
            strcpy(skin_filename, "players/male/Corvus.m8");
            ci->skin = R_RegisterSkin(skin_filename);
        }

        Q_concat(icon_filename, sizeof(icon_filename),
                 "/players/", model_name, "/", skin_name, "_i.m8");
        Q_strlcpy(ci->icon_name, icon_filename, sizeof(ci->icon_name));
        strcpy(ci->model_name, model_name);
        strcpy(ci->skin_name, skin_name);
        ci->dogtag_name[0] = 0;

        if (ci == &cl.baseclientinfo)
            return;

        if (!ci->model || !ci->skin) {
            ci->skin = 0;
            ci->icon_name[0] = 0;
            ci->model = 0;
            ci->model_name[0] = 0;
            ci->skin_name[0] = 0;
        }
        return;
    }

    if (Com_GameIsDaikatana()) {
        ci->model = R_RegisterModel("models/global/m_hiro.dkm");
        ci->skin = 0;
        Q_strlcpy(ci->icon_name, "statusbar/hiro", sizeof(ci->icon_name));
        Q_strlcpy(ci->model_name, "hiro", sizeof(ci->model_name));
        Q_strlcpy(ci->skin_name, "hiro", sizeof(ci->skin_name));
        ci->dogtag_name[0] = '\0';
        for (i = 0; i < MAX_CLIENTWEAPONMODELS; i++)
            ci->weaponmodel[i] = 0;
        return;
    }

    if (Com_GameIsAnachronox()) {
        ci->model = 0;
        ci->skin = 0;
        ci->weaponmodel[0] = 0;
        ci->icon_name[0] = 0;
        Q_strlcpy(ci->model_name, model_name, sizeof(ci->model_name));
        Q_strlcpy(ci->skin_name, skin_name, sizeof(ci->skin_name));
        return;
    }

    if (Com_GameIsSoF()) {
        /* Soldier of Fortune uses GHOUL .ghb models rather than Quake II players/<model>/tris.md2. */
        ci->model = 0;
        ci->skin = 0;
        ci->icon_name[0] = '\0';
        ci->dogtag_name[0] = '\0';
        memset(ci->weaponmodel, 0, sizeof(ci->weaponmodel));
        return;
    }

    // model file
    Q_concat(model_filename, sizeof(model_filename),
             "players/", model_name, "/tris.md2");
    ci->model = R_RegisterModel(model_filename);
    if (!ci->model && Q_stricmp(model_name, "male")) {
        strcpy(model_name, "male");
        strcpy(model_filename, "players/male/tris.md2");
        ci->model = R_RegisterModel(model_filename);
    }

    if (Com_GameIsPaintball2()) {
        char skm_skinfile[MAX_QPATH];
        Q_concat(skm_skinfile, sizeof(skm_skinfile),
                 "players/", model_name, "/", skin_name, ".skin");
        if (!FS_FileExists(skm_skinfile) && Q_stricmp(model_name, "male")) {
            strcpy(model_name, "male");
            strcpy(model_filename, "players/male/tris.md2");
            ci->model = R_RegisterModel(model_filename);
            Q_concat(skm_skinfile, sizeof(skm_skinfile),
                     "players/male/", skin_name, ".skin");
        }
        if (!FS_FileExists(skm_skinfile)) {
            strcpy(skin_name, "pb2b");
            Q_concat(skm_skinfile, sizeof(skm_skinfile),
                     "players/", model_name, "/pb2b.skin");
        }
        if (FS_FileExists(skm_skinfile)) {
            int slot = SKM_Paintball2TeamSkinIndex(skin_name);
            ci->skm_skinnum = slot >= 0 ? slot : 0;
            ci->skin = 0;
        }
    }

    // skin file
    if (ci->skm_skinnum < 0) {
        Q_concat(skin_filename, sizeof(skin_filename),
                 "players/", model_name, "/", skin_name, ".pcx");
        ci->skin = R_RegisterSkin(skin_filename);

        // if we don't have the skin and the model was female,
        // see if athena skin exists
        if (!ci->skin && !Q_stricmp(model_name, "female")) {
            strcpy(skin_name, "athena");
            strcpy(skin_filename, "players/female/athena.pcx");
            ci->skin = R_RegisterSkin(skin_filename);
        }

        // if we don't have the skin and the model wasn't male,
        // see if the male has it (this is for CTF's skins)
        if (!ci->skin && Q_stricmp(model_name, "male")) {
            // change model to male
            strcpy(model_name, "male");
            strcpy(model_filename, "players/male/tris.md2");
            ci->model = R_RegisterModel(model_filename);

            // see if the skin exists for the male model
            Q_concat(skin_filename, sizeof(skin_filename),
                     "players/male/", skin_name, ".pcx");
            ci->skin = R_RegisterSkin(skin_filename);
        }

        // if we still don't have a skin, it means that the male model
        // didn't have it, so default to grunt
        if (!ci->skin) {
            // see if the skin exists for the male model
            strcpy(skin_name, "grunt");
            strcpy(skin_filename, "players/male/grunt.pcx");
            ci->skin = R_RegisterSkin(skin_filename);
        }
    }

    // weapon file
    for (i = 0; i < cl.numWeaponModels; i++) {
        Q_concat(weapon_filename, sizeof(weapon_filename),
                 "players/", model_name, "/", cl.weaponModels[i]);
        ci->weaponmodel[i] = R_RegisterModel(weapon_filename);
        if (!ci->weaponmodel[i] && !Q_stricmp(model_name, "cyborg")) {
            // try male
            Q_concat(weapon_filename, sizeof(weapon_filename),
                     "players/male/", cl.weaponModels[i]);
            ci->weaponmodel[i] = R_RegisterModel(weapon_filename);
        }
    }

    // icon file
    Q_concat(icon_filename, sizeof(icon_filename),
             "/players/", model_name, "/", skin_name, "_i.pcx");
    Q_strlcpy(ci->icon_name, icon_filename, sizeof(ci->icon_name));

    strcpy(ci->model_name, model_name);
    strcpy(ci->skin_name, skin_name);
    Q_concat(dogtag_filename, sizeof(dogtag_filename), dogtag_name, ".pcx");
    Q_strlcpy(ci->dogtag_name, dogtag_filename, sizeof(ci->dogtag_name));

    // base info should be at least partially valid
    if (ci == &cl.baseclientinfo)
        return;

    // must have loaded all data types to be valid
    if ((!ci->skin && ci->skm_skinnum < 0) || !ci->model || !ci->weaponmodel[0]) {
        ci->skin = 0;
        ci->skm_skinnum = -1;
        ci->icon_name[0] = 0;
        ci->model = 0;
        ci->weaponmodel[0] = 0;
        ci->model_name[0] = 0;
        ci->skin_name[0] = 0;
        ci->dogtag_name[0] = 0;
    }
}

/*
=================
CL_RegisterSounds
=================
*/
void CL_RegisterSounds(void)
{
    int i;
    char    *s;

    CL_LiquidSplash_InvalidateSounds();
    S_BeginRegistration();
    if (Com_GameIsKingpin()) {
        CL_KP_RegisterTEntSounds();
    } else {
        CL_RegisterTEntSounds();
        cl.sfx_hit_marker = S_RegisterSound("weapons/marker.wav");
    }
    for (i = 1; i < cl.csr.max_sounds; i++) {
        s = cl.configstrings[cl.csr.sounds + i];
        if (!s[0])
            break;
        cl.sound_precache[i] = S_RegisterSound(s);
    }
    S_EndRegistration();
}

/*
=================
CL_RegisterBspModels

Registers main BSP file and inline models
=================
*/
void CL_RegisterBspModels(void)
{
    char *name = cl.configstrings[cl.csr.models + 1];
    int i, ret;

    if (!name[0]) {
        Com_Error(ERR_DROP, "%s: no map set", __func__);
    }
    ret = BSP_Load(name, &cl.bsp);
    if (cl.bsp == NULL) {
        Com_Error(ERR_DROP, "Couldn't load %s: %s", name, BSP_ErrorString(ret));
    }

    if (cl.bsp->checksum != Q_atoi(cl.configstrings[cl.csr.mapchecksum])) {
        if (cls.demo.playback) {
            Com_WPrintf("Local map version differs from demo: %i != %s\n",
                        cl.bsp->checksum, cl.configstrings[cl.csr.mapchecksum]);
        } else {
            Com_Error(ERR_DROP, "Local map version differs from server: %i != %s",
                      cl.bsp->checksum, cl.configstrings[cl.csr.mapchecksum]);
        }
    }

    for (i = 2; i < cl.csr.max_models; i++) {
        name = cl.configstrings[cl.csr.models + i];
        if (!name[0] && i != MODELINDEX_PLAYER) {
            break;
        }
        if (name[0] == '*')
            cl.model_clip[i] = BSP_InlineModel(cl.bsp, name);
        else
            cl.model_clip[i] = NULL;
    }
}

static void CL_UpdateModelPickupVisibility(int model_index, const char *name)
{
    if (model_index < 0 || model_index >= MAX_MODELS) {
        return;
    }
    cl.model_simple_icon[model_index] = 0;
    cl.model_simple_icon_state[model_index] = 0;
    cl.model_simple_base_size[model_index] = 0.0f;
    VectorClear(cl.model_simple_offset[model_index]);
    cl.model_simple_tex_size[model_index][0] = 0;
    cl.model_simple_tex_size[model_index][1] = 0;
    if (!name || !name[0] || name[0] == '#' || name[0] == '*') {
        cl.model_pickup_family[model_index] = PICKUP_VISIBILITY_FAMILY_NONE;
        cl.model_pickup_requires_rotate[model_index] = false;
        return;
    }
    if (!Com_GameIsQ2() && !Com_GameIsQ2RE()) {
        cl.model_pickup_family[model_index] = PICKUP_VISIBILITY_FAMILY_NONE;
        cl.model_pickup_requires_rotate[model_index] = false;
        return;
    }
    cl.model_pickup_family[model_index] = (uint8_t)PickupVisibilityClassifyModelForGame(
        PICKUP_VISIBILITY_GAME_Q2, name, 0, true);
    cl.model_pickup_requires_rotate[model_index] = PickupVisibilityRequiresRotate(
        PICKUP_VISIBILITY_GAME_Q2, name);
}

qhandle_t CL_ResolveSimplePickupIcon(const pickup_simple_icon_spec_t *spec,
                                     int *out_w, int *out_h)
{
    if (out_w) *out_w = 0;
    if (out_h) *out_h = 0;
    if (!spec || spec->family == PICKUP_VISIBILITY_FAMILY_NONE) {
        return 0;
    }

    qhandle_t handle = 0;

    if (!spec->prefer_procedural) {
        if (spec->primary_pic && spec->primary_pic[0]) {
            handle = R_RegisterImage(spec->primary_pic, IT_SPRITE,
                                     IF_OPTIONAL | IF_KEEP_EXTENSION | IF_NEAREST | IF_NOSCRAP);
        }
        if (!handle && spec->fallback_pic && spec->fallback_pic[0]) {
            if (spec->fallback_is_q1_wad) {
                int w = 0, h = 0;
                byte *rgba = NULL;
                bool has_alpha = false;
                if (Q1_Wad_DecodeLumpPic(spec->fallback_pic, &w, &h, &rgba, &has_alpha)) {
                    char regname[MAX_QPATH];
                    Q_snprintf(regname, sizeof(regname), "*q1simple/%s", spec->fallback_pic);
                    imageflags_t flags = (has_alpha ? IF_TRANSPARENT : IF_OPAQUE) |
                                         IF_NEAREST | IF_SRGB | IF_NOSCRAP;
                    handle = R_RegisterRawImage(regname, w, h, rgba, IT_SPRITE, flags);
                    Z_Free(rgba);
                }
            } else {
                handle = R_RegisterImage(spec->fallback_pic, IT_SPRITE,
                                         IF_OPTIONAL | IF_NEAREST | IF_NOSCRAP);
            }
        }
    }

    if (!handle && spec->procedural_glyph != PICKUP_SIMPLE_GLYPH_NONE) {
        const size_t buf_size =
            (size_t)PICKUP_SIMPLE_ICON_PROC_SIZE * (size_t)PICKUP_SIMPLE_ICON_PROC_SIZE * 4u;
        uint8_t *rgba = Z_Malloc(buf_size);
        if (PickupVisibilityGenerateProceduralIconRGBA(spec->procedural_glyph,
                                                       spec->family, rgba)) {
            char regname[MAX_QPATH];
            Q_snprintf(regname, sizeof(regname), "*simple_icon/%d_%d",
                       (int)spec->procedural_glyph, (int)spec->family);
            handle = R_RegisterRawImage(regname,
                                        PICKUP_SIMPLE_ICON_PROC_SIZE,
                                        PICKUP_SIMPLE_ICON_PROC_SIZE,
                                        rgba, IT_SPRITE,
                                        IF_TRANSPARENT | IF_SRGB | IF_NOSCRAP);
        }
        Z_Free(rgba);
    }

    if (handle) {
        int tw = 0, th = 0;
        R_GetPicSize(&tw, &th, handle);
        if (out_w) *out_w = tw;
        if (out_h) *out_h = th;
    }
    return handle;
}

static void CL_RefreshWeaponPickupFamilies(void)
{
    memset(cl.weapon_pickup_family, 0, sizeof(cl.weapon_pickup_family));
    cl.numWeaponPickupFamilies = 1; // slot 0 is generic weapon.md2 -> NONE

    if (!Com_GameIsQ2() && !Com_GameIsQ2RE()) {
        return;
    }

    for (int i = 2; i < cl.csr.max_models; i++) {
        const char *name = cl.configstrings[cl.csr.models + i];
        if (!name[0] && i != MODELINDEX_PLAYER) {
            break;
        }
        if (name[0] != '#') {
            continue;
        }
        cl.weapon_pickup_family[cl.numWeaponPickupFamilies++] =
            (uint8_t)PickupVisibilityClassifyVwepForGame(PICKUP_VISIBILITY_GAME_Q2, name + 1);
        if (cl.numWeaponPickupFamilies == MAX_CLIENTWEAPONMODELS) {
            break;
        }
    }
}

void CL_RefreshPickupVisibilityCaches(void)
{
    memset(cl.model_pickup_family, 0, sizeof(cl.model_pickup_family));
    memset(cl.model_pickup_requires_rotate, 0, sizeof(cl.model_pickup_requires_rotate));
    memset(cl.model_simple_icon, 0, sizeof(cl.model_simple_icon));
    memset(cl.model_simple_icon_state, 0, sizeof(cl.model_simple_icon_state));
    memset(cl.model_simple_base_size, 0, sizeof(cl.model_simple_base_size));
    memset(cl.model_simple_offset, 0, sizeof(cl.model_simple_offset));
    memset(cl.model_simple_tex_size, 0, sizeof(cl.model_simple_tex_size));

    if (Com_GameIsQ2() || Com_GameIsQ2RE()) {
        for (int i = 2; i < cl.csr.max_models && i < MAX_MODELS; i++) {
            const char *name = cl.configstrings[cl.csr.models + i];
            if (!name[0] && i != MODELINDEX_PLAYER) {
                break;
            }
            if (name[0] == '#') {
                continue;
            }
            CL_UpdateModelPickupVisibility(i, name);
        }
    }

    CL_RefreshWeaponPickupFamilies();
}

/*
=================
CL_RegisterVWepModels

Builds a list of visual weapon models
=================
*/
void CL_RegisterVWepModels(void)
{
    int         i;
    char        *name;

    cl.numWeaponModels = 1;
    strcpy(cl.weaponModels[0], "weapon.md2");

    // Always classify VWep weapon families even when cl_vwep is disabled so
    // held-weapon shading can tint generic weapon.md2 accurately.
    CL_RefreshWeaponPickupFamilies();

    // only default model when vwep is off
    if (!cl_vwep->integer) {
        return;
    }

    for (i = 2; i < cl.csr.max_models; i++) {
        name = cl.configstrings[cl.csr.models + i];
        if (!name[0] && i != MODELINDEX_PLAYER) {
            break;
        }
        if (name[0] != '#') {
            continue;
        }

        // special player weapon model
        Q_strlcpy(cl.weaponModels[cl.numWeaponModels++], name + 1, sizeof(cl.weaponModels[0]));

        if (cl.numWeaponModels == MAX_CLIENTWEAPONMODELS) {
            break;
        }
    }
}

/*
=================
CL_SetSky

=================
*/
void CL_SetSky(void)
{
    float       rotate = 0;
    int         autorotate = 1;
    vec3_t      axis;
    char        skyname[MAX_QPATH];
    const char  *raw_sky;

    if (Com_GameIsKingpin()) {
        raw_sky = cl.configstrings[KP_CS_SKY];
        VectorClear(axis);
        if (raw_sky && raw_sky[0]) {
            R_SetSky(raw_sky, 0.0f, 1, axis);
        }
        return;
    }

    raw_sky = cl.configstrings[CS_SKY];

    if (cl.csr.extended)
        sscanf(cl.configstrings[CS_SKYROTATE], "%f %d", &rotate, &autorotate);
    else
        rotate = Q_atof(cl.configstrings[CS_SKYROTATE]);

    if (sscanf(cl.configstrings[CS_SKYAXIS], "%f %f %f",
               &axis[0], &axis[1], &axis[2]) != 3) {
        Com_DPrintf("Couldn't parse CS_SKYAXIS\n");
        VectorClear(axis);
    }

    if (Com_GameIsPaintball2()) {
        /* Paintball 2 packs fog parameters after the skybox name in CS_SKY
         * (e.g. "pbsky4 fogd 0.5 0.5 0.6 0.002" or "fog 0.5 0.5 0.5 2048").
         * Split skybox name and activate/clear client fog symmetrically on GL & VK. */
        cl_fog_params_t pb2_fog;
        memset(&pb2_fog, 0, sizeof(pb2_fog));
        const char *fog_tok = NULL;

        Q_strlcpy(skyname, raw_sky, sizeof(skyname));
        if (!Q_strncasecmp(skyname, "fog ", 4) || !Q_strncasecmp(skyname, "fogd ", 5)) {
            fog_tok = raw_sky;
            Q_strlcpy(skyname, "unit1_", sizeof(skyname));
        } else {
            char *sep = strpbrk(skyname, " \t");
            if (sep) {
                fog_tok = raw_sky + (size_t)(sep - skyname);
                while (*fog_tok == ' ' || *fog_tok == '\t')
                    fog_tok++;
                *sep = '\0';
            }
            if (!skyname[0])
                Q_strlcpy(skyname, "unit1_", sizeof(skyname));
        }

        if (fog_tok && (!Q_strncasecmp(fog_tok, "fogd ", 5) || !Q_strncasecmp(fog_tok, "fog ", 4))) {
            bool is_density = !Q_strncasecmp(fog_tok, "fogd ", 5);
            const char *args = fog_tok + (is_density ? 5 : 4);
            float r = 0.0f, g = 0.0f, b = 0.0f, v = 0.0f;
            if (sscanf(args, "%f %f %f %f", &r, &g, &b, &v) == 4 && v > 0.0f) {
                if (r > 1.0f || g > 1.0f || b > 1.0f) {
                    r /= 255.0f;
                    g /= 255.0f;
                    b /= 255.0f;
                }
                pb2_fog.linear.color[0] = Q_clipf(r, 0.0f, 1.0f);
                pb2_fog.linear.color[1] = Q_clipf(g, 0.0f, 1.0f);
                pb2_fog.linear.color[2] = Q_clipf(b, 0.0f, 1.0f);
                /* Engine shaders divide fd.fog.density by 64.0 before exp(-(d*z)^2). */
                float raw_density = (!is_density && v > 1.0f) ? (2.0f / v) : v;
                pb2_fog.linear.density = Q_clipf(raw_density * 64.0f, 0.0f, 16.0f);
                pb2_fog.linear.sky_factor = 0.0f;
            }
        }
        V_FogParamsChanged(Q2P_FOG_DENSITY_SKYFACTOR, BIT(0) | BIT(1) | BIT(2), 0, 0, &pb2_fog, 0);
        raw_sky = skyname;
    }

    if (Com_GameIsSiN() && (!raw_sky || !raw_sky[0])) {
        raw_sky = "sky_";
    }

    if (RLIT_AtmosphereEnabled() && cl.bsp && cl.bsp->relight &&
        cl.bsp->relight->atmosphere.present && cl.bsp->relight->atmosphere.has_sky) {
        const rlit_atmosphere_t *atm = &cl.bsp->relight->atmosphere;
        if (atm->skybox[0]) {
            raw_sky = atm->skybox;
        }
        if (atm->has_rotation_axis) {
            VectorCopy(atm->rotation_axis, axis);
        }
        if (atm->has_rotation_speed) {
            rotate = atm->rotation_speed;
        }
    }

    R_SetSky(raw_sky, rotate, autorotate, axis);
}

/*
=================
CL_RegisterImage

Hack to handle RF_CUSTOMSKIN for remaster
=================
*/
static void CL_ClassifyImageConfigstring(const char *s, imagetype_t *out_type, imageflags_t *out_flags)
{
    if (Com_GameIsHeretic2()) {
        if (*s != '/' && *s != '\\') {
            if (!FS_pathcmpn(s, CONST_STR_LEN("sprites/"))) {
                *out_type = IT_SPRITE;
                *out_flags = IF_NONE;
                return;
            }
            if (!FS_pathcmpn(s, CONST_STR_LEN("models/")) ||
                !FS_pathcmpn(s, CONST_STR_LEN("players/"))) {
                *out_type = IT_SKIN;
                *out_flags = IF_NONE;
                return;
            }
        }
        *out_type = IT_PIC;
        *out_flags = IF_PERMANENT;
        return;
    }

    // if it's in a subdir and has an extension, it's either a sprite or a skin
    // allow /some/pic.pcx escape syntax
    if (cl.csr.extended && *s != '/' && *s != '\\' && *COM_FileExtension(s)) {
        if (!FS_pathcmpn(s, CONST_STR_LEN("sprites/psx_flare"))) {
            *out_type = IT_SPRITE;
            *out_flags = IF_DEFAULT_FLARE;
            return;
        }

        if (!FS_pathcmpn(s, CONST_STR_LEN("sprites/"))) {
            *out_type = IT_SPRITE;
            *out_flags = IF_NONE;
            return;
        }

        if (strchr(s, '/')) {
            *out_type = IT_SKIN;
            *out_flags = IF_NONE;
            return;
        }
    }

    *out_type = IT_PIC;
    *out_flags = IF_NONE;
}

static qhandle_t CL_RegisterImage(const char *s)
{
    imagetype_t type;
    imageflags_t flags;
    CL_ClassifyImageConfigstring(s, &type, &flags);
    return R_RegisterImage(s, type, flags);
}

#define MAX_WHEEL_VALUES 8

/*
=================
CL_LoadWheelIcons
=================
*/
static cl_wheel_icon_t CL_LoadWheelIcons(int icon_index)
{
    cl_wheel_icon_t icons = { 0 };
    if (icon_index < 0 || icon_index >= cl.csr.max_images ||
        icon_index >= MAX_IMAGES_EX || cl.csr.images + icon_index >= cl.csr.end) {
        return icons;
    }

    icons.main = cl.image_precache[icon_index];

    char path[MAX_QPATH];
    Q_snprintf(path, sizeof(path), "wheel/%s", cl.configstrings[cl.csr.images + icon_index]);

    icons.wheel = R_RegisterImage(path, IT_PIC, IF_OPTIONAL);

    if (!icons.wheel) {
        icons.wheel = icons.selected = icons.main;
    } else {
        Q_snprintf(path, sizeof(path), "wheel/%s_selected", cl.configstrings[cl.csr.images + icon_index]);

        icons.selected = R_RegisterImage(path, IT_PIC, IF_OPTIONAL);

        if (!icons.selected) {
            icons.selected = icons.wheel;
        }
    }

    return icons;
}

/*
=================
CL_LoadWheelEntry
=================
*/
static void CL_LoadWheelEntry(int index, const char *s)
{
    configstring_t entry;
    Q_strlcpy(entry, s, sizeof(entry));
    int values[MAX_WHEEL_VALUES];
    size_t num_values = 0;

    for (char *start = entry; num_values < MAX_WHEEL_VALUES && start && *start; ) {
        char *end = strchr(start, '|');

        if (end) {
            *end = '\0';
        }

        char *endptr;
        values[num_values++] = strtol(start, &endptr, 10);

        // sanity
        if (endptr == start) {
            return;
        }

        start = end ? (end + 1) : NULL;
    }

    if (num_values < 2 || values[0] < 0 || cl.csr.items + values[0] >= cl.csr.end) {
        return;
    }

    // parse & sanity check
    if (cl.csr.wheelpowerups > 0 &&
        index >= cl.csr.wheelpowerups && index < cl.csr.wheelpowerups + MAX_WHEEL_ITEMS) {
        if (num_values != 6) {
            return;
        }

        int slot = index - cl.csr.wheelpowerups;

        cl.wheel_data.powerups[slot].item_index = values[0];
        cl.wheel_data.powerups[slot].icons = CL_LoadWheelIcons(values[1]);
        cl.wheel_data.powerups[slot].is_toggle = values[2];
        cl.wheel_data.powerups[slot].sort_id = values[3];
        cl.wheel_data.powerups[slot].can_drop = values[4];
        cl.wheel_data.powerups[slot].ammo_index = values[5];
        cl.wheel_data.num_powerups = max(slot + 1, cl.wheel_data.num_powerups);
    } else if (cl.csr.wheelammo > 0 &&
               index >= cl.csr.wheelammo && index < cl.csr.wheelammo + MAX_WHEEL_ITEMS) {
        if (num_values != 2) {
            return;
        }

        int slot = index - cl.csr.wheelammo;

        cl.wheel_data.ammo[slot].item_index = values[0];
        cl.wheel_data.ammo[slot].icons = CL_LoadWheelIcons(values[1]);
        cl.wheel_data.num_ammo = max(slot + 1, cl.wheel_data.num_ammo);
    } else if (cl.csr.wheelweapons > 0 &&
               index >= cl.csr.wheelweapons && index < cl.csr.wheelweapons + MAX_WHEEL_ITEMS) {
        if (num_values != 8) {
            return;
        }

        int slot = index - cl.csr.wheelweapons;

        cl.wheel_data.weapons[slot].item_index = values[0];
        cl.wheel_data.weapons[slot].icons = CL_LoadWheelIcons(values[1]);
        cl.wheel_data.weapons[slot].ammo_index = values[2];
        cl.wheel_data.weapons[slot].min_ammo = values[3];
        cl.wheel_data.weapons[slot].is_powerup = values[4];
        cl.wheel_data.weapons[slot].sort_id = values[5];
        cl.wheel_data.weapons[slot].quantity_warn = values[6];
        cl.wheel_data.weapons[slot].can_drop = values[7];
        cl.wheel_data.num_weapons = max(slot + 1, cl.wheel_data.num_weapons);
    }
}

/*
=================
CS_LoadShadowLight

In hindsight, I should have overloaded entity_state_t for
these parameters, but the shadow lights were done very
early on in KexQ2's development and I have to live with it.
=================
*/
static bool CS_ParseShadowInt(const char *text, int *out_value)
{
    char *end = NULL;
    errno = 0;
    long parsed = strtol(text, &end, 10);
    if (end == text) {
        return false;
    }
    while (end && Q_isspace((unsigned char)*end)) {
        end++;
    }
    if (errno == ERANGE || !end || *end || parsed < INT_MIN || parsed > INT_MAX) {
        return false;
    }
    *out_value = (int)parsed;
    return true;
}

static bool CS_ParseShadowFloat(const char *text, float *out_value)
{
    char *end = NULL;
    errno = 0;
    float parsed = strtof(text, &end);
    if (end == text) {
        return false;
    }
    while (end && Q_isspace((unsigned char)*end)) {
        end++;
    }
    if (errno == ERANGE || !end || *end || !isfinite(parsed)) {
        return false;
    }
    *out_value = parsed;
    return true;
}

static void CS_LoadShadowLight(int index, const char *s)
{
/*
		gi.configstring(CS_SHADOWLIGHTS + i, G_Fmt("{};{};{:1};{};{:1};{:1};{:1};{};{:1};{:1};{:1};{:1}",
			self->s.number,
			(int)shadowlightinfo[i].shadowlight.lighttype,
			shadowlightinfo[i].shadowlight.radius,
			shadowlightinfo[i].shadowlight.resolution,
			shadowlightinfo[i].shadowlight.intensity,
			shadowlightinfo[i].shadowlight.fade_start,
			shadowlightinfo[i].shadowlight.fade_end,
			shadowlightinfo[i].shadowlight.lightstyle,
			shadowlightinfo[i].shadowlight.coneangle,
			shadowlightinfo[i].shadowlight.conedirection[0],
			shadowlightinfo[i].shadowlight.conedirection[1],
			shadowlightinfo[i].shadowlight.conedirection[2]).data());
*/
    int shadow_index = index - cl.csr.shadowlights;
    if (shadow_index < 0 || shadow_index >= (int)cl.csr.max_shadowlights ||
        shadow_index >= MAX_SHADOW_LIGHTS) {
        return;
    }

    int parsed_number = 0;
    cl_shadow_light_t parsed_light;
    memset(&parsed_light, 0, sizeof(parsed_light));
    bool valid = false;

    // Parse and validate every field before touching the live slot so a
    // cleared or malformed configstring never leaves stale or partial state.
    do {
        enum { LEGACY_FIELD_COUNT = 12, EXTENDED_FIELD_COUNT = 13 };
        char fields[EXTENDED_FIELD_COUNT][CS_MAX_STRING_LENGTH];
        int field_count = 0;
        const char *field_start = s;

        if (!s || !*s || Q_strnlen(s, CS_MAX_STRING_LENGTH) >= CS_MAX_STRING_LENGTH) {
            break;
        }

        while (field_count < EXTENDED_FIELD_COUNT) {
            const char *sep = strchr(field_start, ';');
            size_t len = sep ? (size_t)(sep - field_start) : strlen(field_start);
            if (!len || len >= sizeof(fields[0])) {
                field_start = ""; // force rejection
                break;
            }
            memcpy(fields[field_count], field_start, len);
            fields[field_count][len] = '\0';
            field_count++;
            if (!sep) {
                field_start = NULL;
                break;
            }
            field_start = sep + 1;
        }

        if (field_start ||
            (field_count != LEGACY_FIELD_COUNT && field_count != EXTENDED_FIELD_COUNT)) {
            break;
        }

        int light_type = 0;
        int field = 0;
        if (!CS_ParseShadowInt(fields[field++], &parsed_number) ||
            !CS_ParseShadowInt(fields[field++], &light_type) ||
            !CS_ParseShadowFloat(fields[field++], &parsed_light.radius) ||
            !CS_ParseShadowInt(fields[field++], &parsed_light.resolution) ||
            !CS_ParseShadowFloat(fields[field++], &parsed_light.intensity) ||
            !CS_ParseShadowFloat(fields[field++], &parsed_light.fade_start) ||
            !CS_ParseShadowFloat(fields[field++], &parsed_light.fade_end)) {
            break;
        }
        if (field_count == EXTENDED_FIELD_COUNT) {
            if (!CS_ParseShadowFloat(fields[field++], &parsed_light.max_fade_dist)) {
                break;
            }
        }
        if (!CS_ParseShadowInt(fields[field++], &parsed_light.lightstyle) ||
            !CS_ParseShadowFloat(fields[field++], &parsed_light.coneangle) ||
            !CS_ParseShadowFloat(fields[field++], &parsed_light.conedirection[0]) ||
            !CS_ParseShadowFloat(fields[field++], &parsed_light.conedirection[1]) ||
            !CS_ParseShadowFloat(fields[field++], &parsed_light.conedirection[2]) ||
            field != field_count) {
            break;
        }

        // Accept real retail q2re map ranges:
        // - fade_start > 0 with fade_end == 0 occurs in retail maps (biggun, mgu1trial)
        // - coneangle up to 120 deg occurs in retail maps (mgu2m2)
        // - non-POT and 2048px resolutions occur in retail maps (rmine1, rbase1, rhangar1)
        const float max_dist = 1048576.0f;
        const float max_intensity = 65536.0f;
        const int max_resolution = 4096;
        if (parsed_number <= 0 || parsed_number >= (int)cl.csr.max_edicts ||
            parsed_number >= MAX_EDICTS ||
            (light_type != 0 && light_type != 1) ||
            parsed_light.radius <= 0.0f || parsed_light.radius > max_dist ||
            parsed_light.resolution < 0 || parsed_light.resolution > max_resolution ||
            parsed_light.intensity < 0.0f || parsed_light.intensity > max_intensity ||
            parsed_light.fade_start < 0.0f || parsed_light.fade_start > max_dist ||
            parsed_light.fade_end < 0.0f || parsed_light.fade_end > max_dist ||
            parsed_light.max_fade_dist < 0.0f || parsed_light.max_fade_dist > max_dist ||
            parsed_light.lightstyle < -1 || parsed_light.lightstyle >= MAX_LIGHTSTYLES ||
            parsed_light.coneangle < 0.0f || parsed_light.coneangle > 180.0f) {
            break;
        }

        if (!light_type) {
            parsed_light.coneangle = 0.0f;
        } else {
            if (parsed_light.coneangle < 1.0f ||
                VectorLengthSquared(parsed_light.conedirection) < 1e-6f) {
                break;
            }
            VectorNormalize(parsed_light.conedirection);
        }

        parsed_light.owner_entity = parsed_number;
        parsed_light.source_index = shadow_index;
        parsed_light.strict_pvs = true;
        parsed_light.ignore_owner_casters = false;
        parsed_light.dynamic_shadow = false;
        valid = true;
    } while (false);

    memset(&cl.shadowdefs[shadow_index], 0, sizeof(cl.shadowdefs[shadow_index]));
    if (valid) {
        cl.shadowdefs[shadow_index].number = parsed_number;
        cl.shadowdefs[shadow_index].light = parsed_light;
    } else if (s && *s) {
        Com_WPrintf("Ignoring malformed shadow light configstring %d\n", index);
    }
}

static void CL_ApplyDaikatanaWorldFog(void)
{
    cl_fog_params_t p;
    memset(&p, 0, sizeof(p));

    if (!cl.bsp || !cl.bsp->entitystring) {
        V_FogParamsChanged(Q2P_FOG_DENSITY_SKYFACTOR, BIT(0) | BIT(1) | BIT(2), 0, 0, &p, 0);
        return;
    }

    const char *s = cl.bsp->entitystring;
    char *tok = COM_Parse(&s);
    if (!tok || strcmp(tok, "{") != 0) {
        V_FogParamsChanged(Q2P_FOG_DENSITY_SKYFACTOR, BIT(0) | BIT(1) | BIT(2), 0, 0, &p, 0);
        return;
    }

    int fog_value = 0;
    float fog_end = 0.0f;
    vec3_t fog_color = { 0.45f, 0.50f, 0.55f };

    while (s && *s) {
        char *key = COM_Parse(&s);
        if (!key[0] || !strcmp(key, "}"))
            break;
        char kbuf[64];
        Q_strlcpy(kbuf, key, sizeof(kbuf));
        char *val = COM_Parse(&s);
        if (!Q_stricmp(kbuf, "fog_value")) {
            fog_value = atoi(val);
        } else if (!Q_stricmp(kbuf, "fog_end")) {
            fog_end = (float)atof(val);
        } else if (!Q_stricmp(kbuf, "_color")) {
            float r = 0.0f, g = 0.0f, b = 0.0f;
            if (sscanf(val, "%f %f %f", &r, &g, &b) == 3) {
                fog_color[0] = Q_clipf(r, 0.0f, 1.0f);
                fog_color[1] = Q_clipf(g, 0.0f, 1.0f);
                fog_color[2] = Q_clipf(b, 0.0f, 1.0f);
            }
        }
    }

    if (fog_value > 0 && fog_end > 64.0f) {
        VectorCopy(fog_color, p.linear.color);
        p.linear.density = Q_clipf(84.0f / max(fog_end, 256.0f), 0.002f, 0.25f);
        p.linear.sky_factor = 0.25f;
    }

    V_FogParamsChanged(Q2P_FOG_DENSITY_SKYFACTOR, BIT(0) | BIT(1) | BIT(2), 0, 0, &p, 0);
}

/*
=================
CL_PrepRefresh

Call before entering a new level, or after changing dlls
=================
*/
void CL_PrepRefresh(void)
{
    int         i;
    char        *name;

    if (!cls.ref_initialized)
        return;
    if (!cl.mapname[0])
        return;     // no map loaded

    // register models, pics, and skins
    if (++cls.ref_registration_epoch == 0)
        cls.ref_registration_epoch = 1;
    R_BeginRegistration(cl.mapname);

    CL_LoadState(LOAD_MODELS);

    if (!Com_GameIsKingpin()) {
        CL_RegisterTEntModels();
    }

    if (cl.csr.max_models > 2) {
        const char **prefetch_models = malloc((size_t)cl.csr.max_models * sizeof(*prefetch_models));
        if (prefetch_models) {
            int np = 0;
            for (i = 2; i < cl.csr.max_models; i++) {
                name = cl.configstrings[cl.csr.models + i];
                if (!name[0] && i != MODELINDEX_PLAYER) {
                    break;
                }
                if (!name[0] || name[0] == '#' || name[0] == '*') {
                    continue;
                }
                prefetch_models[np++] = name;
            }
            if (np >= 2) {
                R_PrefetchModels(prefetch_models, np);
            }
            free(prefetch_models);
        }
    }

    for (i = 2; i < cl.csr.max_models; i++) {
        name = cl.configstrings[cl.csr.models + i];
        if (!name[0] && i != MODELINDEX_PLAYER) {
            break;
        }
        if (name[0] == '#') {
            continue;
        }
        cl.model_draw[i] = R_RegisterModel(name);
    }
    CL_RefreshPickupVisibilityCaches();

    CL_LoadState(LOAD_IMAGES);
    if (cl.csr.max_images > 1) {
        const char **pnames = malloc((size_t)cl.csr.max_images * sizeof(*pnames));
        imagetype_t *ptypes = malloc((size_t)cl.csr.max_images * sizeof(*ptypes));
        imageflags_t *pflags = malloc((size_t)cl.csr.max_images * sizeof(*pflags));
        if (pnames && ptypes && pflags) {
            int np = 0;
            for (i = 1; i < cl.csr.max_images; i++) {
                name = cl.configstrings[cl.csr.images + i];
                if (!name[0]) {
                    break;
                }
                pnames[np] = name;
                CL_ClassifyImageConfigstring(name, &ptypes[np], &pflags[np]);
                np++;
            }
            if (np >= 2) {
                R_PrefetchImages(pnames, ptypes, pflags, np);
            }
        }
        free(pnames);
        free(ptypes);
        free(pflags);
    }
    for (i = 1; i < cl.csr.max_images; i++) {
        name = cl.configstrings[cl.csr.images + i];
        if (!name[0]) {
            break;
        }
        cl.image_precache[i] = CL_RegisterImage(name);
    }
    
    if (cgame && cgame->TouchPics)
        cgame->TouchPics();

    CL_Wheel_Precache();

    CL_LoadState(LOAD_CLIENTS);
    if (Com_GameIsKingpin()) {
        CL_KP_PrepRefresh();
    } else {
        for (i = 0; i < MAX_CLIENTS; i++) {
            name = cl.configstrings[cl.csr.playerskins + i];
            if (!name[0]) {
                continue;
            }
            CL_LoadClientinfo(&cl.clientinfo[i], name);
        }

        CL_LoadClientinfo(&cl.baseclientinfo,
                          Com_GameIsHeretic2() ? "Corvus\\male/Corvus\\default" :
                          Com_GameIsPaintball2() ? "unnamed\\male/pb2b\\default" : "unnamed\\male/grunt\\default");

        // set sky textures and speed
        CL_SetSky();
    }
    if (Com_GameIsDaikatana()) {
        CL_ApplyDaikatanaWorldFog();
    }

    if (cl.bsp && cl.bsp->relight) {
        const bsp_relight_t *rl = cl.bsp->relight;
        if (rl->has_lightstyles && rl->lightstyles) {
            for (uint32_t li = 0; li < rl->num_lightstyles; li++) {
                const rlit_lightstyle_entry_t *ls = &rl->lightstyles[li];
                if (!ls->has_pattern || ls->style < 0 || ls->style >= MAX_LIGHTSTYLES) {
                    continue;
                }
                const char *cs = cl.configstrings[cl.csr.lights + ls->style];
                if (!cs[0] || !rl->preserved_bsp_styles) {
                    CL_SetLightStyle(ls->style, ls->start_off ? "a" : ls->pattern);
                }
            }
        }
        if (RLIT_AtmosphereEnabled() && rl->atmosphere.present) {
            const rlit_atmosphere_t *atm = &rl->atmosphere;
            cl_fog_params_t fp;
            memset(&fp, 0, sizeof(fp));
            unsigned bits = 0, cbits = 0, hfs_bits = 0, hfe_bits = 0;
            if (atm->has_fog && atm->fog_enabled && atm->fog_density > 0.0f) {
                VectorCopy(atm->fog_color, fp.linear.color);
                fp.linear.density = atm->fog_density;
                fp.linear.sky_factor = atm->has_fog_sky_factor ? atm->fog_sky_factor : 0.25f;
                bits |= Q2P_FOG_DENSITY_SKYFACTOR;
                cbits |= BIT(0) | BIT(1) | BIT(2);
            }
            if (atm->has_height_fog && atm->height_fog_enabled && atm->hf_density > 0.0f) {
                VectorCopy(atm->hf_start_color, fp.height.start.color);
                fp.height.start.dist = atm->hf_start_dist;
                VectorCopy(atm->hf_end_color, fp.height.end.color);
                fp.height.end.dist = atm->hf_end_dist;
                fp.height.density = atm->hf_density;
                fp.height.falloff = atm->hf_falloff;
                bits |= Q2P_HEIGHTFOG_DENSITY | Q2P_HEIGHTFOG_FALLOFF |
                        Q2P_HEIGHTFOG_START_DIST | Q2P_HEIGHTFOG_END_DIST;
                hfs_bits |= BIT(0) | BIT(1) | BIT(2);
                hfe_bits |= BIT(0) | BIT(1) | BIT(2);
            }
            if (bits) {
                V_FogParamsChanged(bits, cbits, hfs_bits, hfe_bits, &fp, 0);
            }
        }
    }
    // load wheel data
    // az: doesn't make sense to access configstrings that don't exist
    if (cl.csr.extended) {
        int n;
        if (cl.csr.max_wheelitems > 0 && cl.csr.wheelweapons < cl.csr.end) {
            for (n = cl.csr.wheelweapons, i = 0; i < cl.csr.max_wheelitems * 3; i++, n++) {
                if (*cl.configstrings[n]) {
                    CL_LoadWheelEntry(n, cl.configstrings[n]);
                }
            }
        }

        // load shadow lights
        if (cl.csr.max_shadowlights > 0 && cl.csr.shadowlights < cl.csr.end) {
            for (n = cl.csr.shadowlights, i = 0; i < cl.csr.max_shadowlights && i < MAX_SHADOW_LIGHTS; i++, n++) {
                CS_LoadShadowLight(n, cl.configstrings[n]);
            }
        }
    }

    // the renderer can now free unneeded stuff
    R_EndRegistration();

    // clear any lines of console text
    Con_ClearNotify_f();

    // start the cd track
    OGG_Play();
}

// parse configstring, internal method
static void update_configstring(int index)
{
    const char *s = cl.configstrings[index];

    if (index == cl.csr.maxclients) {
        cl.maxclients = Q_atoi(s);
        return;
    }

    if (cl.csr.gamestyle && index == cl.csr.gamestyle) {
        cl.game_style = (uint8_t)Q_clip(Q_atoi(s), 0, 255);
        return;
    }

    if (index == cl.csr.airaccel) {
        cl.pmp.airaccelerate = cl.pmp.qwmode || Q_atoi(s);
        return;
    }

    if (index == cl.csr.models + 1) {
        if (!Com_ParseMapName(cl.mapname, s, sizeof(cl.mapname)))
            Com_Error(ERR_DROP, "%s: bad world model: %s", __func__, s);
        return;
    }

    if (index >= cl.csr.lights && index < cl.csr.lights + MAX_LIGHTSTYLES) {
        CL_SetLightStyle(index - cl.csr.lights, s);
        return;
    }

    if (cls.state < ca_precached) {
        return;
    }

    if (index >= cl.csr.models + 2 && index < cl.csr.models + cl.csr.max_models) {
        int i = index - cl.csr.models;

        if (*s == '#') {
            CL_RefreshWeaponPickupFamilies();
            return;
        }
        cl.model_draw[i] = R_RegisterModel(s);
        if (*s == '*')
            cl.model_clip[i] = BSP_InlineModel(cl.bsp, s);
        else
            cl.model_clip[i] = NULL;
        CL_UpdateModelPickupVisibility(i, s);
        return;
    }

    if (index >= cl.csr.sounds && index < cl.csr.sounds + cl.csr.max_sounds) {
        cl.sound_precache[index - cl.csr.sounds] = S_RegisterSound(s);
        return;
    }

    if (index >= cl.csr.images && index < cl.csr.images + cl.csr.max_images) {
        cl.image_precache[index - cl.csr.images] = CL_RegisterImage(s);
        return;
    }

    if (index >= cl.csr.playerskins && index < cl.csr.playerskins + MAX_CLIENTS) {
        CL_LoadClientinfo(&cl.clientinfo[index - cl.csr.playerskins], s);
        return;
    }

    if (index == CS_CDTRACK) {
        OGG_Play();
        return;
    }

    if (index == CS_SKY || index == CS_SKYROTATE || index == CS_SKYAXIS) {
        CL_SetSky();
        return;
    }

    if (cl.csr.max_wheelitems > 0 &&
        index >= cl.csr.wheelweapons && index < cl.csr.wheelpowerups + cl.csr.max_wheelitems) {
        CL_LoadWheelEntry(index, s);
        return;
    }

    if (cl.csr.max_shadowlights > 0 &&
        index >= cl.csr.shadowlights && index < cl.csr.shadowlights + cl.csr.max_shadowlights) {
        CS_LoadShadowLight(index, s);
        return;
    }
}

/*
=================
CL_UpdateConfigstring

A configstring update has been parsed.
=================
*/
void CL_UpdateConfigstring(int index)
{
    if (Com_GameIsKingpin()) {
        if (index == KP_CS_DENSITY || index == KP_CS_FOGVAL ||
            index == KP_CS_DENSITY2 || index == KP_CS_FOGVAL2 ||
            index == KP_CS_SKY ||
            (index >= KP_CS_MODELSKINS && index < KP_CS_MODELSKINS + KP_MAX_MODELS) ||
            (index >= KP_CS_LIGHTFLARES && index < KP_CS_LIGHTFLARES + KP_MAX_LIGHTFLARES) ||
            (index >= KP_CS_JUNIORS && index < KP_CS_JUNIORS + KP_MAX_JUNIOR_STRINGS) ||
            (index >= KP_CS_PLAYERSKINS && index < KP_CS_PLAYERSKINS + MAX_CLIENTS)) {
            CL_KP_UpdateConfigstring(index);
            if (cgame && cgame->ParseConfigString)
                cgame->ParseConfigString(index, cl.configstrings[index]);
            return;
        }
    }

    update_configstring(index);

    if (cgame && cgame->ParseConfigString)
        cgame->ParseConfigString(index, cl.configstrings[index]);
}