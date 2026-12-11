/*
Copyright (C) 2003-2008 Andrey Nazarov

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

#include "ui.h"
#include "../client.h"
#include "common/aspect.h"

/*
=============================================================================

PLAYER CONFIG MENU

=============================================================================
*/

#define ID_MODEL 103
#define ID_SKIN    104

typedef struct {
    menuFrameWork_t     menu;
    menuField_t         name;
    menuSpinControl_t   model;
    menuSpinControl_t   skin;
    menuSpinControl_t   hand;
    menuSpinControl_t   dogtag;

    refdef_t    refdef;
    entity_t    entities[2];

    unsigned    time;
    unsigned    oldTime;

    char *pmnames[MAX_PLAYERMODELS + 1];
} m_player_t;

static m_player_t    m_player;

static const char *const handedness[] = {
    "right",
    "left",
    "center",
    NULL
};

static void ReloadMedia(void)
{
    char scratch[MAX_QPATH];
    char *model = uis.pmi[m_player.model.curvalue].directory;
    char *skin = uis.pmi[m_player.model.curvalue].skindisplaynames[m_player.skin.curvalue];

    m_player.refdef.num_entities = 0;

    Q_concat(scratch, sizeof(scratch), "players/", model, "/tris.md2");
    m_player.entities[0].model = R_RegisterModel(scratch);
    if (!m_player.entities[0].model)
        return;

    m_player.refdef.num_entities++;

    Q_concat(scratch, sizeof(scratch), "players/", model, "/", skin, ".pcx");
    m_player.entities[0].skin = R_RegisterSkin(scratch);

    if (!uis.weaponModel[0])
        return;

    Q_concat(scratch, sizeof(scratch), "players/", model, "/", uis.weaponModel);
    m_player.entities[1].model = R_RegisterModel(scratch);
    if (!m_player.entities[1].model)
        return;

    m_player.refdef.num_entities++;
}

static void RunFrame(void)
{
    int frame;
    int i;

    if (m_player.time < uis.realtime) {
        m_player.oldTime = m_player.time;

        m_player.time += 120;
        if (m_player.time < uis.realtime) {
            m_player.time = uis.realtime;
        }

        frame = (m_player.time / 120) % 40;

        for (i = 0; i < m_player.refdef.num_entities; i++) {
            m_player.entities[i].oldframe = m_player.entities[i].frame;
            m_player.entities[i].frame = frame;
        }
    }
}

static void Draw(menuFrameWork_t *self)
{
    float backlerp;
    int i;

    m_player.refdef.time = uis.realtime * 0.001f;

    RunFrame();

    if (m_player.time == m_player.oldTime) {
        backlerp = 0;
    } else {
        backlerp = 1 - (float)(uis.realtime - m_player.oldTime) /
                   (float)(m_player.time - m_player.oldTime);
    }

    for (i = 0; i < m_player.refdef.num_entities; i++) {
        m_player.entities[i].backlerp = backlerp;
    }

    Menu_Draw(self);

    if (m_player.refdef.width > 0 && m_player.refdef.height > 0) {
        R_RenderFrame(&m_player.refdef);
    }

    R_SetScale(uis.scale);
}

static void Size(menuFrameWork_t *self)
{
    int w = r_config.width;
    int h = r_config.height;
    int x, y;
    int banner_h = m_player.menu.banner ? GENERIC_SPACING(m_player.menu.banner_rc.height) : 0;
    int controls_h = MENU_SPACING * 5 + m_player.dogtag.generic.height;
    int total_h = banner_h + controls_h;

    if (w < 1 || h < 1 || uis.scale <= 0.0f) {
        m_player.refdef.x = 0;
        m_player.refdef.y = 0;
        m_player.refdef.width = 0;
        m_player.refdef.height = 0;
        return;
    }

    bool stacked = (uis.height > uis.width || uis.width < 560) && uis.height >= total_h + 100;

    if (stacked) {
        // Portrait / square / narrow viewport: stack controls on top and 3D model preview below.
        m_player.hand.generic.name = (uis.width < 320) ? "hand" : "handedness";

        // Controls span roughly [-96, +176] around x (center offset +40); shift x so the block is centered.
        x = uis.width / 2 - 40;
        if (x < 100)
            x = 100;
        if (x + 180 > uis.width)
            x = max(64, uis.width - 180);

        int top_margin = max(CONCHAR_HEIGHT * 2, uis.height / 16);
        y = top_margin;

        if (m_player.menu.banner) {
            m_player.menu.banner_rc.x = (uis.width - m_player.menu.banner_rc.width) / 2;
            m_player.menu.banner_rc.y = y;
            y += banner_h;
        }

        m_player.name.generic.x   = x;
        m_player.name.generic.y   = y;
        y += MENU_SPACING * 2;

        m_player.model.generic.x  = x;
        m_player.model.generic.y  = y;
        y += MENU_SPACING;

        m_player.skin.generic.x   = x;
        m_player.skin.generic.y   = y;
        y += MENU_SPACING;

        m_player.hand.generic.x   = x;
        m_player.hand.generic.y   = y;
        y += MENU_SPACING;

        m_player.dogtag.generic.x = x;
        m_player.dogtag.generic.y = y;

        int controls_bottom = y + MENU_SPACING + m_player.dogtag.generic.height + MENU_SPACING;
        int controls_bottom_px = Q_rint(controls_bottom / uis.scale);
        int bottom_pad = h / 24;
        int avail_h = max(0, h - controls_bottom_px - bottom_pad);
        int preview_h = min(avail_h, Q_rint(w * 1.15f));
        int preview_y = controls_bottom_px + (avail_h - preview_h) / 2;

        m_player.refdef.x = 0;
        m_player.refdef.y = preview_y;
        m_player.refdef.width = w;
        m_player.refdef.height = preview_h;
    } else {
        // Landscape (4:3, 16:10, 16:9, 21:9, 32:9) or very short viewport:
        // keep controls and 3D preview side-by-side within a comfortable central band
        // so they never overlap on narrow screens and never drift apart on ultrawide.
        int panel_w = min(uis.width, max(640, (uis.height * 16) / 9));
        int panel_left = (uis.width - panel_w) / 2;
        int mid_x = panel_left + panel_w / 2;

        if (panel_w < 560) {
            m_player.hand.generic.name = "hand";
            x = panel_left + panel_w / 4 - 24;
        } else {
            m_player.hand.generic.name = "handedness";
            x = panel_left + panel_w / 4 - 40;
            if (x - 96 < panel_left + 8)
                x = panel_left + 104;
            if (x + 176 > mid_x - 8)
                x = mid_x - 184;
        }

        y = max(CONCHAR_HEIGHT, (uis.height - total_h) / 2);

        if (m_player.menu.banner) {
            int bx = x + 40 - m_player.menu.banner_rc.width / 2;
            bx = Q_clip(bx, panel_left + 4, max(panel_left + 4, mid_x - m_player.menu.banner_rc.width - 4));
            m_player.menu.banner_rc.x = bx;
            m_player.menu.banner_rc.y = y;
            y += banner_h;
        }

        m_player.name.generic.x   = x;
        m_player.name.generic.y   = y;
        y += MENU_SPACING * 2;

        m_player.model.generic.x  = x;
        m_player.model.generic.y  = y;
        y += MENU_SPACING;

        m_player.skin.generic.x   = x;
        m_player.skin.generic.y   = y;
        y += MENU_SPACING;

        m_player.hand.generic.x   = x;
        m_player.hand.generic.y   = y;
        y += MENU_SPACING;

        m_player.dogtag.generic.x = x;
        m_player.dogtag.generic.y = y;

        int ref_x = Q_clip(Q_rint(mid_x / uis.scale), 0, w);
        int ref_w = Q_clip(Q_rint((panel_w / 2) / uis.scale), 0, w - ref_x);

        m_player.refdef.x = ref_x;
        m_player.refdef.y = h / 10;
        m_player.refdef.width = ref_w;
        m_player.refdef.height = h - h / 5;
    }

    // Use Hor+/Vert+ relative to a square 1:1 preview reference so the player model
    // never has head/feet cropped on wide/ultrawide screens or squashed on tall screens.
    if (m_player.refdef.width > 0 && m_player.refdef.height > 0) {
        Aspect_CalcFovPair(90.0f, 1.0f, 1.0f,
                           (float)m_player.refdef.width,
                           (float)m_player.refdef.height,
                           FOV_SCALE_AUTO,
                           &m_player.refdef.fov_x,
                           &m_player.refdef.fov_y);
    }
}

static menuSound_t Change(menuCommon_t *self)
{
    switch (self->id) {
    case ID_MODEL:
        m_player.skin.itemnames =
            uis.pmi[m_player.model.curvalue].skindisplaynames;
        m_player.skin.curvalue = 0;
        SpinControl_Init(&m_player.skin);
        // fall through
    case ID_SKIN:
        ReloadMedia();
        break;
    default:
        break;
    }
    return QMS_MOVE;
}

static void Pop(menuFrameWork_t *self)
{
    char scratch[MAX_QPATH];

    Cvar_SetEx("name", m_player.name.field.text, FROM_CONSOLE);

    Q_concat(scratch, sizeof(scratch),
             uis.pmi[m_player.model.curvalue].directory, "/",
             uis.pmi[m_player.model.curvalue].skindisplaynames[m_player.skin.curvalue]);

    Cvar_SetEx("skin", scratch, FROM_CONSOLE);

    Cvar_SetEx("hand", va("%d", m_player.hand.curvalue), FROM_CONSOLE);

    ImageSpinControl_Pop(&m_player.dogtag);
}

static bool Push(menuFrameWork_t *self)
{
    char currentdirectory[MAX_QPATH];
    char currentskin[MAX_QPATH];
    int i, j;
    int currentdirectoryindex = 0;
    int currentskinindex = 0;
    char *p;

    // find and register all player models
    if (!uis.numPlayerModels) {
        PlayerModel_Load();
        if (!uis.numPlayerModels) {
            Com_Printf("No player models found.\n");
            return false;
        }
    }

    Cvar_VariableStringBuffer("skin", currentdirectory, sizeof(currentdirectory));

    if ((p = strchr(currentdirectory, '/')) || (p = strchr(currentdirectory, '\\'))) {
        *p++ = 0;
        Q_strlcpy(currentskin, p, sizeof(currentskin));
    } else {
        strcpy(currentdirectory, "male");
        strcpy(currentskin, "grunt");
    }

    for (i = 0; i < uis.numPlayerModels; i++) {
        m_player.pmnames[i] = uis.pmi[i].directory;
        if (Q_stricmp(uis.pmi[i].directory, currentdirectory) == 0) {
            currentdirectoryindex = i;

            for (j = 0; j < uis.pmi[i].nskins; j++) {
                if (Q_stricmp(uis.pmi[i].skindisplaynames[j], currentskin) == 0) {
                    currentskinindex = j;
                    break;
                }
            }
        }
    }

    IF_Init(&m_player.name.field, m_player.name.width, m_player.name.width);
    IF_Replace(&m_player.name.field, Cvar_VariableString("name"));

    m_player.model.curvalue = currentdirectoryindex;
    m_player.model.itemnames = m_player.pmnames;

    m_player.skin.curvalue = currentskinindex;
    m_player.skin.itemnames = uis.pmi[currentdirectoryindex].skindisplaynames;

    m_player.hand.curvalue = Cvar_VariableInteger("hand");
    if (m_player.hand.curvalue < 0 || m_player.hand.curvalue > 2)
        m_player.hand.curvalue = 0;

    m_player.menu.banner = R_RegisterPic("m_banner_plauer_setup");
    if (m_player.menu.banner) {
        R_GetPicSize(&m_player.menu.banner_rc.width,
                     &m_player.menu.banner_rc.height, m_player.menu.banner);
        m_player.menu.title = NULL;
    } else {
        m_player.menu.title = "Player Setup";
    }

    ReloadMedia();

    // set up oldframe correctly
    m_player.time = uis.realtime - 120;
    m_player.oldTime = m_player.time;
    RunFrame();

    return true;
}

static void Free(menuFrameWork_t *self)
{
    Z_Free(m_player.menu.items);
    memset(&m_player, 0, sizeof(m_player));
}

void M_Menu_PlayerConfig(void)
{
    static const vec3_t origin = { 40.0f, 0.0f, 0.0f };
    static const vec3_t angles = { 0.0f, 260.0f, 0.0f };

    m_player.menu.name = "players";
    m_player.menu.push = Push;
    m_player.menu.pop = Pop;
    m_player.menu.size = Size;
    m_player.menu.draw = Draw;
    m_player.menu.free = Free;
    m_player.menu.image = uis.backgroundHandle;
    m_player.menu.color.u32 = uis.color.background.u32;
    m_player.menu.transparent = uis.transparent;

    m_player.entities[0].flags = RF_FULLBRIGHT;
    VectorCopy(angles, m_player.entities[0].angles);
    VectorCopy(origin, m_player.entities[0].origin);
    VectorCopy(origin, m_player.entities[0].oldorigin);

    m_player.entities[1].flags = RF_FULLBRIGHT;
    VectorCopy(angles, m_player.entities[1].angles);
    VectorCopy(origin, m_player.entities[1].origin);
    VectorCopy(origin, m_player.entities[1].oldorigin);

    m_player.refdef.num_entities = 0;
    m_player.refdef.entities = m_player.entities;
    m_player.refdef.rdflags = RDF_NOWORLDMODEL;
    m_player.refdef.dof_strength = 0.0f;
    m_player.refdef.view_count = 1;
    m_player.refdef.dof_rect_enabled = false;

    m_player.name.generic.type = MTYPE_FIELD;
    m_player.name.generic.flags = QMF_HASFOCUS;
    m_player.name.generic.name = "name";
    m_player.name.width = MAX_CLIENT_NAME - 1;

    m_player.model.generic.type = MTYPE_SPINCONTROL;
    m_player.model.generic.id = ID_MODEL;
    m_player.model.generic.name = "model";
    m_player.model.generic.change = Change;

    m_player.skin.generic.type = MTYPE_SPINCONTROL;
    m_player.skin.generic.id = ID_SKIN;
    m_player.skin.generic.name = "skin";
    m_player.skin.generic.change = Change;

    m_player.hand.generic.type = MTYPE_SPINCONTROL;
    m_player.hand.generic.name = "handedness";
    m_player.hand.itemnames = (char **)handedness;

    m_player.dogtag.generic.type = MTYPE_IMAGESPINCONTROL;
    m_player.dogtag.generic.name = "dogtag";
    m_player.dogtag.generic.width = 192;
    m_player.dogtag.generic.height = 32;
    m_player.dogtag.cvar = info_dogtag;
    m_player.dogtag.path = "tags";
    m_player.dogtag.filter = "*";

    Menu_AddItem(&m_player.menu, &m_player.name);
    Menu_AddItem(&m_player.menu, &m_player.model);
    Menu_AddItem(&m_player.menu, &m_player.skin);
    Menu_AddItem(&m_player.menu, &m_player.hand);
    Menu_AddItem(&m_player.menu, &m_player.dogtag);

    List_Append(&ui_menus, &m_player.menu.entry);
}
