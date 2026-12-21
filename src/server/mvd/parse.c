/*
Copyright (C) 2003-2006 Andrey Nazarov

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
// mvd_parse.c
//

#include "client.h"
#include "server/mvd/protocol.h"

static bool match_ended_hack;

#if USE_DEBUG
#define SHOWNET(level, ...) \
    do { if (mvd_shownet->integer >= level) \
        Com_LPrintf(PRINT_DEVELOPER, __VA_ARGS__); } while (0)

static const char *MVD_ServerCommandString(int cmd)
{
    switch (cmd) {
    case -1: return "END OF MESSAGE";
    default: return "UNKNOWN COMMAND";
#define M(x) \
        case mvd_##x: return "mvd_" #x;
        M(bad)
        M(nop)
        M(serverdata)
        M(configstring)
        M(frame)
        M(unicast)
        M(unicast_r)
        M(multicast_all)
        M(multicast_pvs)
        M(multicast_phs)
        M(multicast_all_r)
        M(multicast_pvs_r)
        M(multicast_phs_r)
        M(sound)
        M(print)
    }
}
#else
#define SHOWNET(...)
#endif

void MVD_ParseEntityString(mvd_t *mvd, const char *data)
{
    const char *key, *value;
    char classname[MAX_QPATH];
    vec3_t origin;
    vec3_t angles;

    while (1) {
        key = COM_Parse(&data);
        if (!data) {
            break;
        }
        if (key[0] != '{') {
            Com_WPrintf("%s: found %s when expecting {\n", __func__, key);
            return;
        }

        classname[0] = 0;
        VectorClear(origin);
        VectorClear(angles);
        while (1) {
            key = COM_Parse(&data);
            if (key[0] == '}') {
                break;
            }
            value = COM_Parse(&data);
            if (!data) {
                Com_WPrintf("%s: EOF without closing brace\n", __func__);
                return;
            }
            if (value[0] == '}') {
                Com_WPrintf("%s: closing brace without data\n", __func__);
                return;
            }

            if (!strcmp(key, "classname")) {
                Q_strlcpy(classname, value, sizeof(classname));
            } else if (!strcmp(key, "origin")) {
                sscanf(value, "%f %f %f", &origin[0], &origin[1], &origin[2]);
            } else if (!strcmp(key, "angles")) {
                sscanf(value, "%f %f", &angles[0], &angles[1]);
            } else if (!strcmp(key, "angle")) {
                angles[1] = Q_atof(value);
            }
        }

        if (strncmp(classname, "info_player_", 12)) {
            continue;
        }

        if (!strcmp(classname + 12, "intermission")) {
            VectorCopy(origin, mvd->spawnOrigin);
            VectorCopy(angles, mvd->spawnAngles);
            break;
        }

        if (!strcmp(classname + 12, "start") ||
            !strcmp(classname + 12, "deathmatch")) {
            VectorCopy(origin, mvd->spawnOrigin);
            VectorCopy(angles, mvd->spawnAngles);
        }
    }
}

static void MVD_ParseMulticast(mvd_t *mvd, multicast_t to, bool reliable, int extrabits)
{
    mvd_client_t    *client;
    client_t        *cl;
    visrow_t        mask;
    const mleaf_t   *leaf1, *leaf2;
    vec3_t          org;
    byte            *data;
    int             length, leafnum;

    length = MSG_ReadByte();
    length |= extrabits << 8;

    if (to)
        leafnum = MSG_ReadWord();

    // skip data payload
    data = MSG_ReadData(length);
    if (!data) {
        MVD_Destroyf(mvd, "read past end of message");
    }

    if (mvd->demoseeking)
        return;

    const bool has_cm = (mvd->cm.cache != NULL);
    if (to && has_cm) {
        leaf1 = CM_LeafNum(&mvd->cm, leafnum);
        BSP_ClusterVis(mvd->cm.cache, &mask, leaf1->cluster, MULTICAST_PVS - to);
    }

    // send the data to all relevant clients
    FOR_EACH_MVDCL(client, mvd) {
        cl = client->cl;
        if (cl->state < cs_primed) {
            continue;
        }

        // do not send unreliables to connecting clients
        if (!reliable && !CLIENT_ACTIVE(cl)) {
            continue;
        }

        if (to && has_cm) {
            VectorCopy(client->ps.pmove.origin, org);
            leaf2 = CM_PointLeaf(&mvd->cm, org);
            if (!CM_AreasConnected(&mvd->cm, leaf1->area, leaf2->area))
                continue;
            if (leaf2->cluster == -1)
                continue;
            if (!Q_IsBitSet(mask.b, leaf2->cluster))
                continue;
        }

        cl->AddMessage(cl, data, length, reliable);
    }
}

static void MVD_UnicastSend(mvd_t *mvd, bool reliable, const byte *data, size_t length, mvd_player_t *player)
{
    mvd_player_t *target;
    mvd_client_t *client;
    client_t *cl;

    // send to all relevant clients
    FOR_EACH_MVDCL(client, mvd) {
        cl = client->cl;
        if (cl->state < cs_spawned) {
            continue;
        }
        target = client->target ? client->target : mvd->dummy;
        if (target == player) {
            cl->AddMessage(cl, data, length, reliable);
        }
    }
}

static void MVD_UnicastLayout(mvd_t *mvd, mvd_player_t *player)
{
    mvd_client_t *client;

    if (mvd->dummy && player != mvd->dummy) {
        MSG_ReadString(NULL, 0);
        return; // we don't care about others
    }

    MSG_ReadString(mvd->layout, sizeof(mvd->layout));

    // HACK: if we got "match ended" string this frame, save oldscores
    if (match_ended_hack) {
        Q_strlcpy(mvd->oldscores, mvd->layout, sizeof(mvd->oldscores));
    }

    if (mvd->demoseeking || !mvd->dummy)
        return;

    // force an update to all relevant clients
    FOR_EACH_MVDCL(client, mvd) {
        if (client->cl->state < cs_spawned) {
            continue;
        }
        if (client->layout_type == LAYOUT_SCORES) {
            client->layout_time = 0;
        }
    }
}

static void MVD_UnicastString(mvd_t *mvd, bool reliable, mvd_player_t *player)
{
    int index;
    char string[CS_MAX_STRING_LENGTH];
    mvd_cs_t *cs;
    byte *data;
    size_t length;
    uint32_t readcount;

    data = msg_read.data + msg_read.readcount - 1;
    readcount = msg_read.readcount - 1;

    index = MSG_ReadWord();
    length = MSG_ReadString(string, sizeof(string));

    if (index < 0 || index >= mvd->csr->end) {
        MVD_Destroyf(mvd, "%s: bad index: %d", __func__, index);
    }
    if (index < mvd->csr->general) {
        Com_DPrintf("%s: common configstring: %d\n", __func__, index);
        return;
    }
    if (length >= sizeof(string)) {
        Com_DPrintf("%s: oversize configstring: %d\n", __func__, index);
        return;
    }

    for (cs = player->configstrings; cs; cs = cs->next) {
        if (cs->index == index) {
            break;
        }
    }
    if (!cs) {
        cs = MVD_Malloc(offsetof(mvd_cs_t, string) + CS_MAX_STRING_LENGTH);
        cs->index = index;
        cs->next = player->configstrings;
        player->configstrings = cs;
    }

    memcpy(cs->string, string, length + 1);

    if (mvd->demoseeking)
        return;

    length = msg_read.readcount - readcount;
    MVD_UnicastSend(mvd, reliable, data, length, player);
}

static void MVD_UnicastPrint(mvd_t *mvd, bool reliable, mvd_player_t *player)
{
    int level;
    byte *data;
    uint32_t readcount, length;
    mvd_client_t *client;
    client_t *cl;
    mvd_player_t *target;

    data = msg_read.data + msg_read.readcount - 1;
    readcount = msg_read.readcount - 1;

    level = MSG_ReadByte();
    MSG_ReadString(NULL, 0);

    if (mvd->demoseeking)
        return;

    length = msg_read.readcount - readcount;

    // send to all relevant clients
    FOR_EACH_MVDCL(client, mvd) {
        cl = client->cl;
        if (cl->state < cs_spawned) {
            continue;
        }
        if (level < cl->messagelevel) {
            continue;
        }
        if (level == PRINT_CHAT && (client->uf & UF_MUTE_PLAYERS)) {
            continue;
        }
        // decide if message should be routed or not
        target = (client->target && !(mvd->flags & MVF_NOMSGS)) ? client->target : mvd->dummy;
        if (target == player) {
            cl->AddMessage(cl, data, length, reliable);
        }
    }
}

static void MVD_UnicastStuff(mvd_t *mvd, bool reliable, mvd_player_t *player)
{
    char string[8];
    byte *data;
    uint32_t readcount, length;

    if (mvd->demoseeking) {
        MSG_ReadString(NULL, 0);
        return;
    }

    data = msg_read.data + msg_read.readcount - 1;
    readcount = msg_read.readcount - 1;

    MSG_ReadString(string, sizeof(string));
    if (strncmp(string, "play ", 5)) {
        return;
    }

    length = msg_read.readcount - readcount;
    MVD_UnicastSend(mvd, reliable, data, length, player);
}

void MVD_WritePlayerFog(mvd_client_t *client, const mvd_player_t *player)
{
    if (!client || !client->cl || !player || !player->fog_valid)
        return;

    client_t *cl = client->cl;
    if (cl->state < cs_spawned)
        return;
    if (cl->protocol != PROTOCOL_VERSION_RERELEASE &&
        cl->protocol != PROTOCOL_VERSION_KEX)
        return;

    q2proto_svc_message_t fog_msg = { .type = Q2P_SVC_FOG };
    q2proto_svc_fog_t *f = &fog_msg.fog;

    q2proto_var_color_set_float_comp(&f->global.color.values, 0, player->fog_linear.color[0]);
    q2proto_var_color_set_float_comp(&f->global.color.values, 1, player->fog_linear.color[1]);
    q2proto_var_color_set_float_comp(&f->global.color.values, 2, player->fog_linear.color[2]);
    f->global.color.delta_bits = BIT(0) | BIT(1) | BIT(2);
    q2proto_var_fraction_set_float(&f->global.density, player->fog_linear.density);
    q2proto_var_fraction_set_float(&f->global.skyfactor, player->fog_linear.sky_factor);
    f->flags |= Q2P_FOG_DENSITY_SKYFACTOR;

    q2proto_var_fraction_set_float(&f->height.falloff, player->fog_height.falloff);
    f->flags |= Q2P_HEIGHTFOG_FALLOFF;
    q2proto_var_fraction_set_float(&f->height.density, player->fog_height.density);
    f->flags |= Q2P_HEIGHTFOG_DENSITY;

    q2proto_var_color_set_float_comp(&f->height.start_color.values, 0, player->fog_height.start.color[0]);
    q2proto_var_color_set_float_comp(&f->height.start_color.values, 1, player->fog_height.start.color[1]);
    q2proto_var_color_set_float_comp(&f->height.start_color.values, 2, player->fog_height.start.color[2]);
    f->height.start_color.delta_bits = BIT(0) | BIT(1) | BIT(2);
    q2proto_var_coord_set_float(&f->height.start_dist, player->fog_height.start.dist);
    f->flags |= Q2P_HEIGHTFOG_START_DIST;

    q2proto_var_color_set_float_comp(&f->height.end_color.values, 0, player->fog_height.end.color[0]);
    q2proto_var_color_set_float_comp(&f->height.end_color.values, 1, player->fog_height.end.color[1]);
    q2proto_var_color_set_float_comp(&f->height.end_color.values, 2, player->fog_height.end.color[2]);
    f->height.end_color.delta_bits = BIT(0) | BIT(1) | BIT(2);
    q2proto_var_coord_set_float(&f->height.end_dist, player->fog_height.end.dist);
    f->flags |= Q2P_HEIGHTFOG_END_DIST;

    SZ_Clear(&msg_write);
    if (q2proto_server_write(&cl->q2proto_ctx, (uintptr_t)&cl->io_data, &fog_msg) == Q2P_ERR_SUCCESS) {
        SV_ClientAddMessage(cl, MSG_RELIABLE | MSG_CLEAR);
    } else {
        SZ_Clear(&msg_write);
    }
}

static void MVD_BroadcastPlayerFog(mvd_t *mvd, const mvd_player_t *player)
{
    if (mvd->demoseeking || !player->fog_valid)
        return;

    mvd_client_t *client;
    FOR_EACH_MVDCL(client, mvd) {
        mvd_player_t *target = client->target ? client->target : mvd->dummy;
        if (target == player) {
            MVD_WritePlayerFog(client, player);
        }
    }
}

static void MVD_ApplyFogChange(mvd_t *mvd, mvd_player_t *player, const player_fogchange_t *fc)
{
    if (!fc || !fc->bits)
        return;

    if (fc->bits & FOG_BIT_R)
        player->fog_linear.color[0] = fc->linear.color[0];
    if (fc->bits & FOG_BIT_G)
        player->fog_linear.color[1] = fc->linear.color[1];
    if (fc->bits & FOG_BIT_B)
        player->fog_linear.color[2] = fc->linear.color[2];
    if (fc->bits & FOG_BIT_DENSITY) {
        player->fog_linear.density = fc->linear.density;
        player->fog_linear.sky_factor = fc->linear.sky_factor;
    }
    if (fc->bits & FOG_BIT_HEIGHTFOG_FALLOFF)
        player->fog_height.falloff = fc->height.falloff;
    if (fc->bits & FOG_BIT_HEIGHTFOG_DENSITY)
        player->fog_height.density = fc->height.density;
    if (fc->bits & FOG_BIT_HEIGHTFOG_START_R)
        player->fog_height.start.color[0] = fc->height.start.color[0];
    if (fc->bits & FOG_BIT_HEIGHTFOG_START_G)
        player->fog_height.start.color[1] = fc->height.start.color[1];
    if (fc->bits & FOG_BIT_HEIGHTFOG_START_B)
        player->fog_height.start.color[2] = fc->height.start.color[2];
    if (fc->bits & FOG_BIT_HEIGHTFOG_START_DIST)
        player->fog_height.start.dist = fc->height.start.dist;
    if (fc->bits & FOG_BIT_HEIGHTFOG_END_R)
        player->fog_height.end.color[0] = fc->height.end.color[0];
    if (fc->bits & FOG_BIT_HEIGHTFOG_END_G)
        player->fog_height.end.color[1] = fc->height.end.color[1];
    if (fc->bits & FOG_BIT_HEIGHTFOG_END_B)
        player->fog_height.end.color[2] = fc->height.end.color[2];
    if (fc->bits & FOG_BIT_HEIGHTFOG_END_DIST)
        player->fog_height.end.dist = fc->height.end.dist;

    player->fog_valid = true;
    MVD_BroadcastPlayerFog(mvd, player);
}

static void MVD_UnicastFog(mvd_t *mvd, mvd_player_t *player)
{
    int bits = MSG_ReadByte();
    if (bits & FOG_BIT_MORE_BITS)
        bits |= MSG_ReadByte() << 8;

    player_fogchange_t fc = { .bits = (fog_bits_t)bits };
    if (bits & FOG_BIT_DENSITY) {
        fc.linear.density = MSG_ReadFloat();
        fc.linear.sky_factor = MSG_ReadByte() / 255.0f;
    }
    if (bits & FOG_BIT_R)
        fc.linear.color[0] = MSG_ReadByte() / 255.0f;
    if (bits & FOG_BIT_G)
        fc.linear.color[1] = MSG_ReadByte() / 255.0f;
    if (bits & FOG_BIT_B)
        fc.linear.color[2] = MSG_ReadByte() / 255.0f;
    if (bits & FOG_BIT_TIME)
        (void)MSG_ReadWord();
    if (bits & FOG_BIT_HEIGHTFOG_FALLOFF)
        fc.height.falloff = MSG_ReadFloat();
    if (bits & FOG_BIT_HEIGHTFOG_DENSITY)
        fc.height.density = MSG_ReadFloat();
    if (bits & FOG_BIT_HEIGHTFOG_START_R)
        fc.height.start.color[0] = MSG_ReadByte() / 255.0f;
    if (bits & FOG_BIT_HEIGHTFOG_START_G)
        fc.height.start.color[1] = MSG_ReadByte() / 255.0f;
    if (bits & FOG_BIT_HEIGHTFOG_START_B)
        fc.height.start.color[2] = MSG_ReadByte() / 255.0f;
    if (bits & FOG_BIT_HEIGHTFOG_START_DIST)
        fc.height.start.dist = (float)MSG_ReadLong();
    if (bits & FOG_BIT_HEIGHTFOG_END_R)
        fc.height.end.color[0] = MSG_ReadByte() / 255.0f;
    if (bits & FOG_BIT_HEIGHTFOG_END_G)
        fc.height.end.color[1] = MSG_ReadByte() / 255.0f;
    if (bits & FOG_BIT_HEIGHTFOG_END_B)
        fc.height.end.color[2] = MSG_ReadByte() / 255.0f;
    if (bits & FOG_BIT_HEIGHTFOG_END_DIST)
        fc.height.end.dist = (float)MSG_ReadLong();

    MVD_ApplyFogChange(mvd, player, &fc);
}

/*
MVD_ParseUnicast

Attempt to parse the datagram and find custom configstrings,
layouts, etc. Give up as soon as unknown command byte is encountered.
*/
static void MVD_ParseUnicast(mvd_t *mvd, bool reliable, int extrabits)
{
    int clientNum;
    uint32_t length, last;
    mvd_player_t *player;
    byte *data;
    int cmd;

    length = MSG_ReadByte();
    length |= extrabits << 8;
    clientNum = MSG_ReadByte();

    if (clientNum < 0 || clientNum >= mvd->maxclients) {
        MVD_Destroyf(mvd, "%s: bad number: %d", __func__, clientNum);
    }

    last = msg_read.readcount + length;
    if (last > msg_read.cursize) {
        MVD_Destroyf(mvd, "%s: read past end of message", __func__);
    }

    player = &mvd->players[clientNum];

    while (msg_read.readcount < last) {
        cmd = MSG_ReadByte();

        SHOWNET(2, "%3u:%s\n", msg_read.readcount - 1, MSG_ServerCommandString(cmd, PROTOCOL_VERSION_MVD));

        switch (cmd) {
        case svc_layout:
            MVD_UnicastLayout(mvd, player);
            break;
        case svc_configstring:
            MVD_UnicastString(mvd, reliable, player);
            break;
        case svc_print:
            MVD_UnicastPrint(mvd, reliable, player);
            break;
        case svc_stufftext:
            MVD_UnicastStuff(mvd, reliable, player);
            break;
        case svc_fog:
            MVD_UnicastFog(mvd, player);
            break;
        default:
            SHOWNET(2, "%3u:SKIPPING UNICAST\n", msg_read.readcount - 1);
            // send remaining data and return
            data = msg_read.data + msg_read.readcount - 1;
            length = last - msg_read.readcount + 1;
            if (!mvd->demoseeking)
                MVD_UnicastSend(mvd, reliable, data, length, player);
            msg_read.readcount = last;
            return;
        }
    }

    SHOWNET(2, "%3u:END OF UNICAST\n", msg_read.readcount);

    if (msg_read.readcount > last) {
        MVD_Destroyf(mvd, "%s: read past end of unicast", __func__);
    }
}

/*
MVD_ParseSound

Entity positioned sounds need special handling since origins need to be
explicitly specified for entities out of client PVS, and not all clients
are able to position sounds on BSP models properly.

FIXME: this duplicates code in sv_game.c
*/
static void MVD_ParseSound(mvd_t *mvd, int extrabits)
{
    int         flags, index;
    int         volume, attenuation, offset, sendchan;
    int         entnum;
    vec3_t      origin, org;
    mvd_client_t        *client;
    client_t    *cl;
    visrow_t    mask;
    const mleaf_t       *leaf1, *leaf2;
    message_packet_t    *msg;
    edict_t     *entity;

    flags = MSG_ReadByte();
    if (flags & SND_INDEX16)
        index = MSG_ReadWord();
    else
        index = MSG_ReadByte();

    volume = attenuation = offset = 0;
    if (flags & SND_VOLUME)
        volume = MSG_ReadByte();
    if (flags & SND_ATTENUATION)
        attenuation = MSG_ReadByte();
    if (flags & SND_OFFSET)
        offset = MSG_ReadByte();

    // entity relative
    sendchan = MSG_ReadWord();
    entnum = sendchan >> 3;
    if (entnum < 0 || entnum >= mvd->csr->max_edicts) {
        MVD_Destroyf(mvd, "%s: bad entnum: %d", __func__, entnum);
    }

    entity = &mvd->edicts[entnum];
    if (!entity->inuse) {
        Com_DPrintf("%s: entnum not in use: %d\n", __func__, entnum);
        return;
    }

    if (mvd->demoseeking)
        return;

    // use the entity origin unless it is a bmodel
    if (entity->solid == SOLID_BSP) {
        VectorAvg(entity->mins, entity->maxs, origin);
        VectorAdd(entity->s.origin, origin, origin);
    } else {
        VectorCopy(entity->s.origin, origin);
    }

    // prepare protocol-neutral sound message so each observer receives
    // coordinates/indices encoded for its own negotiated protocol
    q2proto_svc_message_t sound_msg = { .type = Q2P_SVC_SOUND, .sound = { 0 } };
    sound_msg.sound.flags = flags | SND_POS | SND_ENT;
    sound_msg.sound.index = index;
    sound_msg.sound.volume = volume;
    sound_msg.sound.attenuation = attenuation;
    sound_msg.sound.timeofs = offset;
    sound_msg.sound.entity = entnum;
    sound_msg.sound.channel = sendchan & 0x7;
    q2proto_var_coords_set_float(&sound_msg.sound.pos, origin);

    const bool cull_phs = (!(extrabits & 1) && mvd->cm.cache != NULL);
    leaf1 = NULL;
    if (cull_phs) {
        leaf1 = CM_PointLeaf(&mvd->cm, origin);
        BSP_ClusterVis(mvd->cm.cache, &mask, leaf1->cluster, DVIS_PHS);
    }

    FOR_EACH_MVDCL(client, mvd) {
        cl = client->cl;

        // do not send sounds to connecting clients
        if (!CLIENT_ACTIVE(cl)) {
            continue;
        }

        // PHS cull this sound
        if (cull_phs) {
            VectorCopy(client->ps.pmove.origin, org);
            leaf2 = CM_PointLeaf(&mvd->cm, org);
            if (!CM_AreasConnected(&mvd->cm, leaf1->area, leaf2->area))
                continue;
            if (leaf2->cluster == -1)
                continue;
            if (!Q_IsBitSet(mask.b, leaf2->cluster))
                continue;
        }

        // reliable sounds will always have position explicitly set,
        // as no one guarantees reliables to be delivered in time
        if (extrabits & 2) {
            SZ_Clear(&msg_write);
            if (q2proto_server_write(&cl->q2proto_ctx, (uintptr_t)&cl->io_data, &sound_msg) == Q2P_ERR_SUCCESS) {
                SV_ClientAddMessage(cl, MSG_RELIABLE | MSG_CLEAR);
            } else {
                SZ_Clear(&msg_write);
            }
            continue;
        }

        if (LIST_EMPTY(&cl->msg_free_list)) {
            Com_DWPrintf("%s to %s: out of message slots\n",
                         __func__, cl->name);
            continue;
        }

        msg = LIST_FIRST(message_packet_t, &cl->msg_free_list, entry);

        msg->cursize = SOUND_PACKET;
        msg->sound = sound_msg.sound;
        msg->sound.flags = (flags & ~SND_POS) | SND_ENT;

        List_Remove(&msg->entry);
        List_Append(&cl->msg_unreliable_list, &msg->entry);
        cl->msg_unreliable_bytes += MAX_SOUND_PACKET;
    }

    // clear multicast buffer
    SZ_Clear(&msg_write);
}

static void MVD_ParseConfigstring(mvd_t *mvd)
{
    int index;
    size_t maxlen;
    char *s;

    index = MSG_ReadWord();
    if (index < 0 || index >= mvd->csr->end) {
        MVD_Destroyf(mvd, "%s: bad index: %d", __func__, index);
    }

    s = mvd->configstrings[index];
    maxlen = Com_ConfigstringSize(mvd->csr, index);
    if (MSG_ReadString(s, maxlen) >= maxlen) {
        MVD_Destroyf(mvd, "%s: index %d overflowed", __func__, index);
    }

    if (mvd->demoseeking) {
        Q_SetBit(mvd->dcs, index);
        return;
    }

    MVD_UpdateConfigstring(mvd, index);
}

static void MVD_ParsePrint(mvd_t *mvd)
{
    int level;
    char string[MAX_STRING_CHARS];

    level = MSG_ReadByte();
    MSG_ReadString(string, sizeof(string));

    if (level == PRINT_HIGH && (strstr(string, "Match ended.") ||
                                !strcmp(string, "Fraglimit hit.\n") ||
                                !strcmp(string, "Timelimit hit.\n"))) {
        match_ended_hack = true;
    }

    if (mvd->demoseeking)
        return;

    MVD_BroadcastPrintf(mvd, level, level == PRINT_CHAT ?
                        UF_MUTE_PLAYERS : 0, "%s", string);
}

/*
Fix origin and angles on each player entity by
extracting data from player state.
*/
static void MVD_PlayerToEntityStates(mvd_t *mvd)
{
    mvd_player_t *player;
    edict_t *edict;
    int i;

    mvd->numplayers = 0;
    for (i = 1, player = mvd->players; i <= mvd->maxclients; i++, player++) {
        if (!player->inuse || player == mvd->dummy) {
            continue;
        }

        mvd->numplayers++;
        if (player->ps.pmove.pm_type != PM_NORMAL) {
            continue;   // can be out of sync, in this case
                        // server should provide valid data
        }

        edict = &mvd->edicts[i];
        if (!edict->inuse) {
            continue; // not present in this frame
        }

        Com_PlayerToEntityState(&player->ps, &edict->s);

        if (!mvd->demoseeking) {
            MVD_LinkEdict(mvd, edict);
        }
    }
}

#define RELINK_MASK        (U_MODEL|U_ORIGIN1|U_ORIGIN2|U_ORIGIN3|U_SOLID)

/*
==================
MVD_ParsePacketEntities
==================
*/
static void MVD_ParsePacketEntities(mvd_t *mvd)
{
    int         number;
    uint64_t    bits;
    edict_t     *ent;

    while (1) {
#if USE_DEBUG
        uint32_t readcount = msg_read.readcount;
#endif
        if (msg_read.readcount > msg_read.cursize) {
            MVD_Destroyf(mvd, "%s: read past end of message", __func__);
        }

        number = MSG_ParseEntityBits(&bits, mvd->esFlags);
        if (number < 0 || number >= mvd->csr->max_edicts) {
            MVD_Destroyf(mvd, "%s: bad number: %d", __func__, number);
        }

        if (!number) {
            break;
        }

        ent = &mvd->edicts[number];

#if USE_DEBUG
        if (mvd_shownet->integer >= 3) {
            Com_LPrintf(PRINT_DEVELOPER, "%3u:%s:%d ", readcount,
                       ent->inuse ? "delta" : "baseline", number);
            MSG_ShowDeltaEntityBits(bits);
            Com_LPrintf(PRINT_DEVELOPER, "\n");
        }
#endif

        MSG_ParseDeltaEntity(&ent->s, number, bits, mvd->esFlags);

        // lazily relink even if removed
        if ((bits & RELINK_MASK) && !mvd->demoseeking) {
            MVD_LinkEdict(mvd, ent);
        }

        // mark this entity as seen even if removed
        ent->svflags |= SVF_MVD_SEEN;

        // shuffle current origin to old if removed
        if (bits & U_REMOVE) {
            SHOWNET(3, "%3u:remove:%d\n", readcount, number);
            if (!(ent->s.renderfx & RF_BEAM)) {
                VectorCopy(ent->s.origin, ent->s.old_origin);
            }
            ent->inuse = false;
            continue;
        }

        ent->inuse = true;
        if (number >= mvd->ge.num_edicts) {
            mvd->ge.num_edicts = number + 1;
        }
    }
}

/*
==================
MVD_ParsePacketPlayers
==================
*/
static void MVD_ParsePacketPlayers(mvd_t *mvd)
{
    int             number;
    int             bits;
    mvd_player_t    *player;

    while (1) {
#if USE_DEBUG
        uint32_t readcount = msg_read.readcount;
#endif
        if (msg_read.readcount > msg_read.cursize) {
            MVD_Destroyf(mvd, "%s: read past end of message", __func__);
        }

        number = MSG_ReadByte();
        if (number == CLIENTNUM_NONE) {
            break;
        }

        if (number < 0 || number >= mvd->maxclients) {
            MVD_Destroyf(mvd, "%s: bad number: %d", __func__, number);
        }

        player = &mvd->players[number];

        bits = MSG_ReadWord();
        if (bits & PPS_MOREBITS) {
            if (mvd->psFlags & MSG_PS_MOREBITS)
                bits |= (uint32_t)MSG_ReadByte() << 16;
            else
                bits |= PPS_REMOVE; // MOREBITS == REMOVE for old demos
        }

#if USE_DEBUG
        if (mvd_shownet->integer >= 3) {
            Com_LPrintf(PRINT_DEVELOPER, "%3u:%s:%d ", readcount,
                       player->inuse ? "delta" : "baseline", number);
            MSG_ShowDeltaPlayerstateBits_Packet(bits);
            Com_LPrintf(PRINT_DEVELOPER, "\n");
        }
#endif

        player_fogchange_t fog_change = { 0 };
        MSG_ParseDeltaPlayerstate_Packet(&player->ps, &fog_change, bits, mvd->psFlags);
        if (fog_change.bits) {
            MVD_ApplyFogChange(mvd, player, &fog_change);
        }

        if (bits & PPS_REMOVE) {
            SHOWNET(3, "%3u:remove:%d\n", readcount, number);
            player->inuse = false;
            continue;
        }

        player->inuse = true;
    }
}

/*
================
MVD_ParseFrame
================
*/
static void MVD_ParseFrame(mvd_t *mvd)
{
    byte *data;
    int length;

    // read portalbits
    length = MSG_ReadByte();
    data = MSG_ReadData(length);
    if (!data) {
        MVD_Destroyf(mvd, "%s: read past end of message", __func__);
    }
    if (!mvd->demoseeking)
        CM_SetPortalStates(&mvd->cm, data, length);

    SHOWNET(2, "%3u:playerinfo\n", msg_read.readcount);
    MVD_ParsePacketPlayers(mvd);
    SHOWNET(2, "%3u:packetentities\n", msg_read.readcount);
    MVD_ParsePacketEntities(mvd);
    SHOWNET(2, "%3u:frame:%u\n", msg_read.readcount, mvd->framenum);
    MVD_PlayerToEntityStates(mvd);

    // update clients now so that effects datagram that
    // follows can reference current view positions
    if (mvd->state && mvd->framenum && !mvd->demoseeking) {
        MVD_UpdateClients(mvd);
    }

    mvd->framenum++;
}

void MVD_ClearState(mvd_t *mvd, bool full)
{
    mvd_player_t *player;
    int i;

    // clear all entities, don't trust num_edicts as it is possible
    // to miscount removed but seen entities
    memset(mvd->edicts, 0, sizeof(mvd->edicts[0]) * mvd->csr->max_edicts);
    mvd->ge.num_edicts = 0;

    // clear all players
    for (i = 0; i < mvd->maxclients; i++) {
        player = &mvd->players[i];
        MVD_FreePlayer(player);
        memset(player, 0, sizeof(*player));
    }

    mvd->numplayers = 0;

    if (!full)
        return;

    // free all snapshots
    for (i = 0; i < mvd->numsnapshots; i++) {
        Z_Free(mvd->snapshots[i]);
    }
    mvd->numsnapshots = 0;
    mvd->snapshots_cap = 0;

    Z_Freep(&mvd->snapshots);
    if (mvd->sventities)
        memset(mvd->sventities, 0, sizeof(mvd->sventities[0]) * MAX_EDICTS);

    // free current map
    CM_FreeMap(&mvd->cm);

    VectorClear(mvd->spawnOrigin);
    VectorClear(mvd->spawnAngles);

    if (mvd->intermission) {
        // save oldscores
        //Q_strlcpy(mvd->oldscores, mvd->layout, sizeof(mvd->oldscores));
    }

    memset(mvd->configstrings, 0, sizeof(mvd->configstrings[0]) * mvd->csr->end);
    mvd->layout[0] = 0;

    mvd->framenum = 0;
    // intermission flag will be cleared in MVD_ChangeLevel
}

static void MVD_SyncServerGameApi(const mvd_t *mvd)
{
    /* Ensure svs.game_api, svs.server_info.game_api, and svs.csr match
     * the stream protocol before clients connect or reconnect. */
    if (mvd->version == PROTOCOL_VERSION_MVD_RERELEASE)
        svs.game_api = Q2PROTO_GAME_RERELEASE;
    else if (mvd->version >= PROTOCOL_VERSION_MVD_EXTENDED_LIMITS_2 &&
             mvd->version <= PROTOCOL_VERSION_MVD_CURRENT &&
             mvd->flags & MVF_EXTLIMITS_2)
        svs.game_api = Q2PROTO_GAME_Q2PRO_EXTENDED_V2;
    else if (mvd->version >= PROTOCOL_VERSION_MVD_EXTENDED_LIMITS &&
             mvd->flags & MVF_EXTLIMITS)
        svs.game_api = Q2PROTO_GAME_Q2PRO_EXTENDED;
    else
        svs.game_api = Q2PROTO_GAME_VANILLA;

    svs.server_info.game_api = svs.game_api;
    if (mvd->csr)
        svs.csr = *mvd->csr;

    /* Re-sync Waiting Room configstrings if MVD_GameInit ran before svs.game_api was restored. */
    const cs_remap_t *wr_csr = (svs.game_api == Q2PROTO_GAME_RERELEASE) ? &cs_remap_rerelease : &cs_remap_old;
    if (mvd_waitingRoom.csr && mvd_waitingRoom.csr != wr_csr) {
        const cs_remap_t *old_csr = mvd_waitingRoom.csr;
        configstring_t wr_maxcl, wr_csum, wr_mod1, wr_light;
        Q_strlcpy(wr_maxcl, mvd_waitingRoom.configstrings[old_csr->maxclients], sizeof(wr_maxcl));
        Q_strlcpy(wr_csum,  mvd_waitingRoom.configstrings[old_csr->mapchecksum], sizeof(wr_csum));
        Q_strlcpy(wr_mod1,  mvd_waitingRoom.configstrings[old_csr->models + 1], sizeof(wr_mod1));
        Q_strlcpy(wr_light, mvd_waitingRoom.configstrings[old_csr->lights], sizeof(wr_light));
        mvd_waitingRoom.configstrings[old_csr->maxclients][0]  = '\0';
        mvd_waitingRoom.configstrings[old_csr->mapchecksum][0] = '\0';
        mvd_waitingRoom.configstrings[old_csr->models + 1][0]  = '\0';
        mvd_waitingRoom.configstrings[old_csr->lights][0]      = '\0';
        mvd_waitingRoom.csr = wr_csr;
        Q_strlcpy(mvd_waitingRoom.configstrings[wr_csr->maxclients],  wr_maxcl, sizeof(mvd_waitingRoom.configstrings[0]));
        Q_strlcpy(mvd_waitingRoom.configstrings[wr_csr->mapchecksum], wr_csum,  sizeof(mvd_waitingRoom.configstrings[0]));
        Q_strlcpy(mvd_waitingRoom.configstrings[wr_csr->models + 1],  wr_mod1,  sizeof(mvd_waitingRoom.configstrings[0]));
        Q_strlcpy(mvd_waitingRoom.configstrings[wr_csr->lights],      wr_light, sizeof(mvd_waitingRoom.configstrings[0]));
    }
}

static void MVD_ChangeLevel(mvd_t *mvd)
{
    mvd_client_t *client;

    if (sv.state != ss_broadcast) {
        // the game is just starting
        SV_InitGame(MVD_SPAWN_INTERNAL);
        MVD_SyncServerGameApi(mvd);
        MVD_Spawn();
        return;
    }

    // cause all UDP clients to reconnect
    MSG_WriteByte(svc_stufftext);
    MSG_WriteString(va("changing map=%s; reconnect\n", mvd->mapname));

    FOR_EACH_MVDCL(client, mvd) {
        if (client->target != mvd->dummy) {
            // make them switch to previous target instead of MVD dummy
            client->oldtarget = client->target;
        }
        client->target = NULL;
        SV_ClientReset(client->cl);
        client->cl->spawncount = mvd->servercount;
        SV_ClientAddMessage(client->cl, MSG_RELIABLE);
    }

    SZ_Clear(&msg_write);

    mvd->intermission = false;

    mvd_dirty = true;

    SV_SendAsyncPackets();
}

static void MVD_ParseServerData(mvd_t *mvd, int extrabits)
{
    int protocol;
    size_t maxlen;
    char *string;
    int index;
    int ret;
    edict_t *ent;

    // clear the leftover from previous level
    MVD_ClearState(mvd, true);

    // parse major protocol version
    protocol = MSG_ReadLong();
    if (protocol != PROTOCOL_VERSION_MVD) {
        MVD_Destroyf(mvd, "Unsupported protocol: %d", protocol);
    }

    // parse minor protocol version
    mvd->version = MSG_ReadWord();
    if (!MVD_SUPPORTED(mvd->version)) {
        MVD_Destroyf(mvd, "Unsupported MVD protocol version: %d.\n"
                     "Current version is %d.\n", mvd->version, PROTOCOL_VERSION_MVD_CURRENT);
    }

    // parse MVD stream flags
    if (mvd->version >= PROTOCOL_VERSION_MVD_EXTENDED_LIMITS_2 &&
        mvd->version <= PROTOCOL_VERSION_MVD_CURRENT) {
        mvd->flags = MSG_ReadWord();
    } else {
        mvd->flags = extrabits;
    }

    mvd->servercount = MSG_ReadLong();
    if (MSG_ReadString(mvd->gamedir, sizeof(mvd->gamedir)) >= sizeof(mvd->gamedir)) {
        MVD_Destroyf(mvd, "Oversize gamedir string");
    }
    mvd->clientNum = MSG_ReadShort();
    mvd->esFlags = MSG_ES_UMASK | MSG_ES_BEAMORIGIN;
    mvd->psFlags = 0;
    mvd->csr = &cs_remap_old;

    if (mvd->version == PROTOCOL_VERSION_MVD_RERELEASE) {
        mvd->esFlags |= MSG_ES_LONGSOLID | MSG_ES_SHORTANGLES | MSG_ES_EXTENSIONS | MSG_ES_RERELEASE;
        mvd->psFlags |= MSG_PS_EXTENSIONS | MSG_PS_RERELEASE;
        mvd->csr = &cs_remap_rerelease;
    } else if (mvd->version >= PROTOCOL_VERSION_MVD_EXTENDED_LIMITS && mvd->flags & MVF_EXTLIMITS) {
        mvd->esFlags |= MSG_ES_LONGSOLID | MSG_ES_SHORTANGLES | MSG_ES_EXTENSIONS;
        mvd->psFlags |= MSG_PS_EXTENSIONS;
        mvd->csr = &cs_remap_q2pro_new;
    }
    if (mvd->version >= PROTOCOL_VERSION_MVD_EXTENDED_LIMITS_2 &&
        mvd->version <= PROTOCOL_VERSION_MVD_CURRENT &&
        mvd->flags & MVF_EXTLIMITS_2) {
        mvd->esFlags |= MSG_ES_EXTENSIONS_2;
        mvd->psFlags |= MSG_PS_EXTENSIONS_2;
        if (!(mvd->flags & MVF_EXTLIMITS)) {
            MVD_Destroyf(mvd, "MVF_EXTLIMITS_2 without MVF_EXTLIMITS");
        }
        if (mvd->version >= PROTOCOL_VERSION_MVD_PLAYERFOG)
            mvd->psFlags |= MSG_PS_MOREBITS;
    }

    MVD_SyncServerGameApi(mvd);

#if 0
    // change gamedir unless playing a demo
    Cvar_UserSet("game", mvd->gamedir);
#endif

    // parse configstrings
    while (1) {
        index = MSG_ReadWord();
        if (index == mvd->csr->end) {
            break;
        }

        if (index < 0 || index >= mvd->csr->end) {
            MVD_Destroyf(mvd, "Bad configstring index: %d", index);
        }

        string = mvd->configstrings[index];
        maxlen = Com_ConfigstringSize(mvd->csr, index);
        if (MSG_ReadString(string, maxlen) >= maxlen) {
            MVD_Destroyf(mvd, "Configstring %d overflowed", index);
        }

        if (msg_read.readcount > msg_read.cursize) {
            MVD_Destroyf(mvd, "Read past end of message");
        }
    }

    // parse maxclients
    index = Q_atoi(mvd->configstrings[mvd->csr->maxclients]);
    if (index < 1 || index > MAX_CLIENTS) {
        MVD_Destroyf(mvd, "Invalid maxclients");
    }

    // check if maxclients changed
    if (index != mvd->maxclients) {
        mvd_client_t *client;

        // free any old players
        Z_Free(mvd->players);

        // allocate new players
        mvd->players = MVD_Mallocz(sizeof(mvd->players[0]) * index);
        mvd->maxclients = index;

        // clear chase targets
        FOR_EACH_MVDCL(client, mvd) {
            client->target = NULL;
            client->oldtarget = NULL;
            client->chase_mask = 0;
            client->chase_auto = false;
            client->chase_wait = false;
            memset(client->chase_bitmap, 0, sizeof(client->chase_bitmap));
        }
    }

    if (mvd->clientNum == -1) {
        mvd->dummy = NULL;
    } else {
        // validate clientNum
        if (mvd->clientNum < 0 || mvd->clientNum >= mvd->maxclients) {
            MVD_Destroyf(mvd, "Invalid client num: %d", mvd->clientNum);
        }
        mvd->dummy = mvd->players + mvd->clientNum;
    }

    // parse world model
    string = mvd->configstrings[mvd->csr->models + 1];
    if (!Com_ParseMapName(mvd->mapname, string, sizeof(mvd->mapname))) {
        MVD_Destroyf(mvd, "Bad world model: %s", string);
    }

    // load the world model (we are only interesed in visibility info)
    Com_Printf("[%s] -=- Loading %s...\n", mvd->name, string);
    ret = CM_LoadMap(&mvd->cm, string);
    if (ret) {
        Com_EPrintf("[%s] =!= Couldn't load %s: %s\n", mvd->name, string, BSP_ErrorString(ret));
        // continue with null visibility
    } else if (mvd->cm.cache->checksum != Q_atoi(mvd->configstrings[mvd->csr->mapchecksum])) {
        Com_EPrintf("[%s] =!= Local map version differs from server!\n", mvd->name);
        CM_FreeMap(&mvd->cm);
    }

    // set player names
    MVD_SetPlayerNames(mvd);

    // init world entity
    ent = &mvd->edicts[0];
    ent->solid = SOLID_BSP;
    ent->inuse = true;

    if (mvd->cm.cache) {
        // get the spawn point for spectators
        MVD_ParseEntityString(mvd, mvd->cm.cache->entitystring);
    }

    // parse baseline frame
    MVD_ParseFrame(mvd);

    // save base configstrings
    memcpy(mvd->baseconfigstrings, mvd->configstrings, sizeof(mvd->baseconfigstrings[0]) * mvd->csr->end);

    // force initial snapshot
    mvd->last_snapshot = INT_MIN;

    // if the channel has been just created, init some things
    if (!mvd->state) {
        mvd_t *cur;

        // sort this one into the list of active channels
        FOR_EACH_MVD(cur) {
            if (cur->id > mvd->id) {
                break;
            }
        }
        List_Append(&cur->entry, &mvd->entry);
        mvd->state = MVD_WAITING;
    }

    // case all UDP clients to reconnect
    MVD_ChangeLevel(mvd);
}

bool MVD_ParseMessage(mvd_t *mvd)
{
    int     cmd, extrabits = 0;
    bool    ret = false;

#if USE_DEBUG
    if (mvd_shownet->integer == 1) {
        Com_LPrintf(PRINT_DEVELOPER, "%u ", msg_read.cursize);
    } else if (mvd_shownet->integer >= 2) {
        Com_LPrintf(PRINT_DEVELOPER, "------------------\n");
    }
#endif

//
// parse the message
//
    match_ended_hack = false;
    while (1) {
        if (msg_read.readcount > msg_read.cursize) {
            MVD_Destroyf(mvd, "Read past end of message");
        }
        if (msg_read.readcount == msg_read.cursize) {
            SHOWNET(2, "%3u:END OF MESSAGE\n", msg_read.readcount);
            break;
        }

        cmd = MSG_ReadByte();
        extrabits = cmd >> SVCMD_BITS;
        cmd &= SVCMD_MASK;

        SHOWNET(2, "%3u:%s\n", msg_read.readcount - 1, MVD_ServerCommandString(cmd));

        switch (cmd) {
        case mvd_serverdata:
            MVD_ParseServerData(mvd, extrabits);
            ret = true;
            break;
        case mvd_multicast_all:
        case mvd_multicast_pvs:
        case mvd_multicast_phs:
            MVD_ParseMulticast(mvd, cmd - mvd_multicast_all, false, extrabits);
            break;
        case mvd_multicast_all_r:
        case mvd_multicast_pvs_r:
        case mvd_multicast_phs_r:
            MVD_ParseMulticast(mvd, cmd - mvd_multicast_all_r, true, extrabits);
            break;
        case mvd_unicast:
        case mvd_unicast_r:
            MVD_ParseUnicast(mvd, cmd == mvd_unicast_r, extrabits);
            break;
        case mvd_configstring:
            MVD_ParseConfigstring(mvd);
            break;
        case mvd_frame:
            MVD_ParseFrame(mvd);
            break;
        case mvd_sound:
            MVD_ParseSound(mvd, extrabits);
            break;
        case mvd_print:
            MVD_ParsePrint(mvd);
            break;
        case mvd_nop:
            break;
        default:
            MVD_Destroyf(mvd, "Illegible command at %u: %d",
                         msg_read.readcount - 1, cmd);
        }
    }

    return ret;
}
