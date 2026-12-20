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
// cl_main.c  -- client main loop

#include "client.h"
#include "client/comp_mp.h"
#include "client/mumble_link.h"
#include "common/comp_policy.h"
#include "client/enhanced_effects.h"
#include "client/liquid_splash.h"
#include "client/mod_config.h"
#include "kingpin_client.h"
#include "client/heretic2_client.h"
#include "client/presets.h"
#include "client/save_ui.h"
#include "common/online.h"
#include "common/game_manager.h"
#include "common/game_profile.h"
#include "common/q2_expansions.h"
#include "shared/heretic2_game.h"
#include "shared/sin_game.h"
#include "q1/q1_client.h"
#include "q1/q1_server.h"
#include "ufoai/ufoai_bridge.h"

#include "q2proto/q2proto.h"

cvar_t  *rcon_address;

cvar_t  *cl_noskins;
cvar_t  *cl_footsteps;
cvar_t  *cl_timeout;
cvar_t  *cl_predict;
cvar_t  *cl_gun;
cvar_t  *cl_gunalpha;
cvar_t  *cl_gunfov;
cvar_t  *cl_gun_x;
cvar_t  *cl_gun_y;
cvar_t  *cl_gun_z;
cvar_t  *cl_warn_on_fps_rounding;
cvar_t  *cl_maxfps;
cvar_t  *cl_maxfps_unfocused;
cvar_t  *cl_async;
cvar_t  *r_maxfps;
cvar_t  *cl_autopause;
cvar_t  *cl_pause_on_unfocus;
cvar_t  *cl_loadpaused;

static bool cl_loadpause_active;
static bool cl_loadpause_waiting_key;

cvar_t  *cl_kickangles;
cvar_t  *cl_rollhack;
cvar_t  *cl_noglow;
cvar_t  *cl_nobob;
cvar_t  *cl_nolerp;

#if USE_DEBUG
cvar_t  *cl_shownet;
cvar_t  *cl_showmiss;
cvar_t  *cl_showclamp;
#endif

cvar_t  *cl_thirdperson;
cvar_t  *cl_thirdperson_angle;
cvar_t  *cl_thirdperson_range;

cvar_t  *cl_disable_particles;
cvar_t  *cl_disable_explosions;
cvar_t  *cl_dlight_hacks;
cvar_t  *cl_smooth_explosions;

cvar_t  *cl_cgame_notify;
cvar_t  *cl_chat_notify;
cvar_t  *cl_chat_sound;
cvar_t  *cl_chat_filter;

cvar_t  *cl_disconnectcmd;
cvar_t  *cl_changemapcmd;
cvar_t  *cl_beginmapcmd;

cvar_t  *cl_ignore_stufftext;
cvar_t  *cl_allow_vid_restart;

cvar_t  *cl_gibs;
cvar_t  *cl_flares;
#if USE_FPS
cvar_t  *cl_updaterate;
#endif

cvar_t  *cl_protocol;
static cvar_t   *cl_anticheat_allow_unverified;

cvar_t  *gender_auto;

cvar_t  *cl_vwep;

//
// userinfo
//
cvar_t  *info_password;
cvar_t  *info_spectator;
cvar_t  *info_name;
cvar_t  *info_dogtag;
cvar_t  *info_skin;
cvar_t  *info_rate;
cvar_t  *info_fov;
cvar_t  *info_msg;
cvar_t  *info_hand;
cvar_t  *info_bobskip;
cvar_t  *info_gender;
cvar_t  *info_uf;

#if USE_REF
static void CL_SetModulateCheatFlags(bool protect)
{
    static const char *const names[] = {
        "gl_modulate_world",
        "gl_modulate_entities",
        "gl_brightness",
        "r_lightmap_brightness",
    };

    for (size_t i = 0; i < q_countof(names); i++) {
        cvar_t *var = Cvar_FindVar(names[i]);
        if (!var)
            continue;
        if (protect)
            var->flags |= CVAR_CHEAT;
        else
            var->flags &= ~CVAR_CHEAT;
    }
}
#endif

static cvar_t   *cl_hit_markers; // 1 = sound + pic, 2 = pic

client_static_t cls;
client_state_t  cl;

centity_t   cl_entities[MAX_EDICTS];

// used for executing stringcmds
cmdbuf_t    cl_cmdbuf;
char        cl_cmdbuf_text[MAX_STRING_CHARS];

//======================================================================

typedef enum {
    REQ_FREE,
    REQ_STATUS_CL,
    REQ_STATUS_UI,
    REQ_INFO,
    REQ_RCON
} requestType_t;

typedef struct {
    requestType_t type;
    netadr_t adr;
    unsigned time;
} request_t;

#define MAX_REQUESTS    64
#define REQUEST_MASK    (MAX_REQUESTS - 1)

static request_t    clientRequests[MAX_REQUESTS];
static unsigned     nextRequest;

static request_t *CL_AddRequest(const netadr_t *adr, requestType_t type)
{
    request_t *r;

    r = &clientRequests[nextRequest++ & REQUEST_MASK];
    r->adr = *adr;
    r->type = type;
    r->time = cls.realtime;

    return r;
}

static request_t *CL_FindRequest(void)
{
    request_t *r;
    int i;

    // find the most recent request sent to this address
    for (i = 0; i < MAX_REQUESTS; i++) {
        r = &clientRequests[(nextRequest - i - 1) & REQUEST_MASK];
        if (!r->type) {
            continue;
        }
        if (r->adr.type == NA_BROADCAST) {
            if (cls.realtime - r->time > 3000) {
                continue;
            }
            if (!NET_IsLanAddress(&net_from)) {
                continue;
            }
        } else {
            if (cls.realtime - r->time > 6000) {
                break;
            }
            if (!NET_IsEqualBaseAdr(&net_from, &r->adr)) {
                continue;
            }
        }

        return r;
    }

    return NULL;
}

//======================================================================

static void CL_UpdateGunSetting(void)
{
    int nogun;

    if (cls.netchan.protocol < PROTOCOL_VERSION_R1Q2) {
        return;
    }

    if (cl_gun->integer == -1) {
        nogun = 2;
    } else if (cl_gun->integer == 0 || (info_hand->integer == 2 && cl_gun->integer == 1)) {
        nogun = 1;
    } else {
        nogun = 0;
    }

    q2proto_clc_message_t message = {.type = Q2P_CLC_SETTING, .setting = {0}};
    message.setting.index = CLS_NOGUN;
    message.setting.value = nogun;
    q2proto_client_write(&cls.q2proto_ctx, Q2PROTO_IOARG_CLIENT_WRITE, &message);
    MSG_FlushTo(&cls.netchan.message);
}

static void CL_UpdateGibSetting(void)
{
    if (cls.netchan.protocol != PROTOCOL_VERSION_Q2PRO && cls.serverProtocol != PROTOCOL_VERSION_RERELEASE) {
        return;
    }

    q2proto_clc_message_t message = {.type = Q2P_CLC_SETTING, .setting = {0}};
    message.setting.index = CLS_NOGIBS;
    message.setting.value = !cl_gibs->integer;
    q2proto_client_write(&cls.q2proto_ctx, Q2PROTO_IOARG_CLIENT_WRITE, &message);
    MSG_FlushTo(&cls.netchan.message);
}

static void CL_UpdateFootstepsSetting(void)
{
    if (cls.netchan.protocol != PROTOCOL_VERSION_Q2PRO && cls.serverProtocol != PROTOCOL_VERSION_RERELEASE) {
        return;
    }

    q2proto_clc_message_t message = {.type = Q2P_CLC_SETTING, .setting = {0}};
    message.setting.index = CLS_NOFOOTSTEPS;
    message.setting.value = !cl_footsteps->integer;
    q2proto_client_write(&cls.q2proto_ctx, Q2PROTO_IOARG_CLIENT_WRITE, &message);
    MSG_FlushTo(&cls.netchan.message);
}

static void CL_UpdatePredictSetting(void)
{
    if (cls.netchan.protocol != PROTOCOL_VERSION_Q2PRO && cls.serverProtocol != PROTOCOL_VERSION_RERELEASE) {
        return;
    }

    q2proto_clc_message_t message = {.type = Q2P_CLC_SETTING, .setting = {0}};
    message.setting.index = CLS_NOPREDICT;
    message.setting.value = !cl_predict->integer;
    q2proto_client_write(&cls.q2proto_ctx, Q2PROTO_IOARG_CLIENT_WRITE, &message);
    MSG_FlushTo(&cls.netchan.message);
}

#if USE_FPS
static void CL_UpdateRateSetting(void)
{
    // Rerelease protocol sends framerate in server data
    if (cls.netchan.protocol != PROTOCOL_VERSION_Q2PRO) {
        return;
    }

    q2proto_clc_message_t message = {.type = Q2P_CLC_SETTING, .setting = {0}};
    message.setting.index = CLS_FPS;
    message.setting.value = cl_updaterate->integer;
    q2proto_client_write(&cls.q2proto_ctx, Q2PROTO_IOARG_CLIENT_WRITE, &message);
    MSG_FlushTo(&cls.netchan.message);
}
#endif

void CL_UpdateRecordingSetting(void)
{
    int rec;

    if (cls.netchan.protocol < PROTOCOL_VERSION_R1Q2) {
        return;
    }

    if (cls.demo.recording) {
        rec = 1;
    } else {
        rec = 0;
    }

#if USE_CLIENT_GTV
    if (cls.gtv.state == ca_active) {
        rec |= 1;
    }
#endif

    q2proto_clc_message_t message = {.type = Q2P_CLC_SETTING, .setting = {0}};
    message.setting.index = CLS_RECORDING;
    message.setting.value = rec;
    q2proto_client_write(&cls.q2proto_ctx, Q2PROTO_IOARG_CLIENT_WRITE, &message);
    MSG_FlushTo(&cls.netchan.message);
}

static void CL_UpdateFlaresSetting(void)
{
    if (cls.netchan.protocol != PROTOCOL_VERSION_Q2PRO && cls.serverProtocol != PROTOCOL_VERSION_RERELEASE) {
        return;
    }
    if (!cl.csr.extended) {
        return;
    }

    q2proto_clc_message_t message = {.type = Q2P_CLC_SETTING, .setting = {0}};
    message.setting.index = CLS_NOFLARES;
    message.setting.value = !cl_flares->integer;
    q2proto_client_write(&cls.q2proto_ctx, Q2PROTO_IOARG_CLIENT_WRITE, &message);
    MSG_FlushTo(&cls.netchan.message);
}

/*
===================
CL_ClientCommand
===================
*/
void CL_ClientCommand(const char *string)
{
    if (!cls.netchan.protocol) {
        return;
    }

    Com_DDPrintf("%s: %s\n", __func__, Com_MakePrintable(string));

    q2proto_clc_message_t message = {.type = Q2P_CLC_STRINGCMD};
    message.stringcmd.cmd = q2proto_make_string(string);
    q2proto_client_write(&cls.q2proto_ctx, Q2PROTO_IOARG_CLIENT_WRITE, &message);
    MSG_FlushTo(&cls.netchan.message);
}

/*
===================
CL_ForwardToServer

adds the current command line as a clc_stringcmd to the client message.
things like godmode, noclip, etc, are commands directed to the server,
so when they are typed in at the console, they will need to be forwarded.
===================
*/
bool CL_ForwardToServer(void)
{
    char    *cmd;

    cmd = Cmd_Argv(0);
    if (cls.state != ca_active || *cmd == '-' || *cmd == '+') {
        return false;
    }

    const char *raw = Cmd_RawArgsFrom(0);
    char expanded[MAX_STRING_CHARS];
    if (CL_CompMP_ExpandOutgoingSayTeam(raw, expanded, sizeof(expanded))) {
        CL_ClientCommand(expanded);
    } else {
        CL_ClientCommand(raw);
    }
    return true;
}

/*
==================
CL_ForwardToServer_f
==================
*/
static void CL_ForwardToServer_f(void)
{
    if (cls.state < ca_connected) {
        Com_Printf("Can't \"%s\", not connected\n", Cmd_Argv(0));
        return;
    }

    if (cls.demo.playback) {
        return;
    }

    // don't forward the first argument
    if (Cmd_Argc() > 1) {
        CL_ClientCommand(Cmd_RawArgs());
    }
}

/*
==================
CL_Pause_f
==================
*/
static void CL_Pause_f(void)
{
#if USE_MVD_CLIENT
    if (sv_running->integer == ss_broadcast) {
        Cbuf_InsertText(&cmd_buffer, "mvdpause @@\n");
        return;
    }
#endif

    // activate manual pause
    if (cl_paused->integer == 2) {
        Cvar_Set("cl_paused", "0");
    } else {
        Cvar_Set("cl_paused", "2");
    }

    CL_CheckForPause();
}

/*
=================
CL_CheckForResend

Resend a connect message if the last one has timed out
=================
*/
void CL_CheckForResend(void)
{
    char userinfo[MAX_INFO_STRING];
    int maxmsglen;

    if (cls.demo.playback) {
        return;
    }

    // if the local server is running and we aren't
    // then connect
    if (cls.state < ca_connecting && sv_running->integer > ss_loading) {
        const fntech2_game_profile_t *profile = Com_ActiveGameProfile();
        strcpy(cls.servername, "localhost");
        cls.serverAddress.type = NA_LOOPBACK;
        cls.serverProtocol = cl_protocol->integer;
        if (profile && profile->module_abi != FNTECH2_MODULE_ABI_RERELEASE &&
            !Com_GameIsKMQ2() && !Com_GameIsSiN() && !Com_GameIsHeretic2()) {
            if (Com_GameIsPaintball2() && !cls.serverProtocol) {
                cls.serverProtocol = profile->preferred_protocol;
            } else if (!Com_GameProfileAllowsProtocol(profile, cls.serverProtocol) ||
                cls.serverProtocol == PROTOCOL_VERSION_OLD ||
                cls.serverProtocol == PROTOCOL_VERSION_MVD) {
                cls.serverProtocol = PROTOCOL_VERSION_Q2PRO;
                if (!Com_GameProfileAllowsProtocol(profile, cls.serverProtocol)) {
                    cls.serverProtocol = profile->preferred_protocol;
                }
            }
        } else if (cls.serverProtocol != PROTOCOL_VERSION_RERELEASE) {
            cls.serverProtocol = PROTOCOL_VERSION_RERELEASE;
        }

        // we don't need a challenge on the localhost
        cls.state = ca_connecting;
        cls.connect_time -= CONNECT_FAST;
        cls.connect_count = 0;

        cls.passive = false;

        Con_Popup(true);
        UI_OpenMenu(UIMENU_NONE);
    }

    // resend if we haven't gotten a reply yet
    if (cls.state != ca_connecting && cls.state != ca_challenging) {
        return;
    }

    if (cls.realtime - cls.connect_time < CONNECT_DELAY) {
        return;
    }

    cls.connect_time = cls.realtime;    // for retransmit requests
    cls.connect_count++;

    if (cls.state == ca_challenging) {
        Com_Printf("Requesting challenge... %i\n", cls.connect_count);
        OOB_PRINT(NS_CLIENT, &cls.serverAddress, "getchallenge\n");
        return;
    }

    //
    // We have gotten a challenge from the server, so try and connect.
    //
    Com_Printf("Requesting connection... %i\n", cls.connect_count);

    cls.userinfo_modified = 0;

    // use maximum allowed msglen for loopback
    maxmsglen = net_maxmsglen->integer;
    if (NET_IsLocalAddress(&cls.serverAddress)) {
        maxmsglen = MAX_PACKETLEN_WRITABLE;
    }

    Cvar_BitInfo(userinfo, CVAR_USERINFO);

    if (Com_GameIsKingpin()) {
        cls.quakePort = net_qport->integer & 0xffff;
        int kp_proto = (cls.serverProtocol == PROTOCOL_VERSION_KINGPIN_EXT)
                           ? PROTOCOL_VERSION_KINGPIN_EXT
                           : PROTOCOL_VERSION_KINGPIN;
        cls.serverProtocol = kp_proto;
        Netchan_OutOfBand(NS_CLIENT, &cls.serverAddress,
                          "connect %d %d %d \"%s\"\n",
                          kp_proto, cls.quakePort, cls.challenge, userinfo);
        return;
    }

    q2proto_connect_t connect;
    memset(&connect, 0, sizeof(connect));
    connect.protocol = q2proto_protocol_from_netver(cls.serverProtocol);
    connect.qport = net_qport->integer;
    connect.challenge = cls.challenge;
    connect.userinfo = q2proto_make_string(userinfo);
    connect.packet_length = maxmsglen;
    connect.q2pro_nctype = net_chantype->integer;

    int err = q2proto_complete_connect(&connect);
    if (err != Q2P_ERR_SUCCESS)
        goto fail;
    cls.quakePort = connect.qport;

    char connect_args[MAX_PACKETLEN_DEFAULT - 16 /* space for command etc */];

    err = q2proto_get_connect_arguments(connect_args, sizeof(connect_args), NULL, &connect);
    if (err != Q2P_ERR_SUCCESS)
        goto fail;

    Netchan_OutOfBand(NS_CLIENT, &cls.serverAddress,
                      "connect %s\n", connect_args);
    return;

fail:
    Com_Error(ERR_DISCONNECT, "Could not get connect string (%s)", q2proto_error_string(err));
}

static void CL_RecentIP_g(genctx_t *ctx)
{
    for (int i = 0; i < RECENT_ADDR; i++) {
        const netadr_t *a = &cls.recent_addr[(cls.recent_head - i - 1) & RECENT_MASK];
        if (a->type) {
            Prompt_AddMatch(ctx, NET_AdrToString(a));
        }
    }
}

static void CL_Connect_c(genctx_t *ctx, int argnum)
{
    if (argnum == 1) {
        CL_RecentIP_g(ctx);
        Com_Address_g(ctx);
    }
}

#define MAX_RECENT_SERVER_HISTORY 32

void CL_RecordRecentServer(const char *address)
{
    char entries[MAX_RECENT_SERVER_HISTORY][MAX_QPATH];
    int count = 0;
    void *data = NULL;
    char out[MAX_RECENT_SERVER_HISTORY * (MAX_QPATH + 2)];
    size_t out_len = 0;

    if (!address || !address[0] || !strcmp(address, "localhost"))
        return;

    Q_strlcpy(entries[count++], address, sizeof(entries[0]));

    int len = FS_LoadFileEx("recent_servers.lst", &data, FS_TYPE_REAL | FS_PATH_GAME, TAG_GENERAL);
    if (len > 0 && data) {
        const char *p = (const char *)data;
        while (*p && count < MAX_RECENT_SERVER_HISTORY) {
            char line[MAX_QPATH];
            size_t n = 0;
            while (*p && *p != '\r' && *p != '\n') {
                if (n + 1 < sizeof(line))
                    line[n++] = *p;
                p++;
            }
            line[n] = '\0';
            while (*p == '\r' || *p == '\n')
                p++;
            if (!line[0])
                continue;
            bool dup = false;
            for (int i = 0; i < count; i++) {
                if (!Q_stricmp(entries[i], line)) {
                    dup = true;
                    break;
                }
            }
            if (!dup)
                Q_strlcpy(entries[count++], line, sizeof(entries[0]));
        }
        FS_FreeFile(data);
    }

    for (int i = 0; i < count; i++) {
        size_t wrote = Q_scnprintf(out + out_len, sizeof(out) - out_len, "%s\n", entries[i]);
        out_len += wrote;
        if (out_len + 2 >= sizeof(out))
            break;
    }

    FS_WriteFile("recent_servers.lst", out, out_len);
}

/*
================
CL_Connect_f

================
*/
static void CL_Connect_f(void)
{
    char    *server, *p;
    netadr_t    address;

    if (Cmd_Argc() < 2) {
        Com_Printf("Usage: %s <server>\n", Cmd_Argv(0));
        return;
    }

    if (Cmd_Argc() > 2) {
        Com_Printf("Second argument to `%s' is now ignored. "
                   "Set protocol via `cl_protocol' variable.\n", Cmd_Argv(0));
    }

    server = Cmd_Argv(1);

    // support quake2://<address>[/] scheme
    if (!Q_strncasecmp(server, "quake2://", 9)) {
        server += 9;
        if ((p = strchr(server, '/')) != NULL) {
            *p = 0;
        }
    }

    if (!NET_StringToAdr(server, &address, NET_DefaultPort())) {
        Com_Printf("Bad server address\n");
        return;
    }

    // copy early to avoid potential cmd_argv[1] clobbering
    Q_strlcpy(cls.servername, server, sizeof(cls.servername));
    if (address.type != NA_LOOPBACK) {
        CL_RecordRecentServer(cls.servername);
    }

    // if running a local server, kill it and reissue
    SV_Shutdown("Server was killed.\n", ERR_DISCONNECT);

    NET_Config(NET_CLIENT);

    CL_Disconnect(ERR_RECONNECT);

    cls.serverAddress = address;
    cls.serverProtocol = cl_protocol->integer;
    cls.passive = false;
    cls.state = ca_challenging;
    cls.connect_time -= CONNECT_FAST;
    cls.connect_count = 0;

    Con_Popup(true);

    CL_CheckForResend();

    Cvar_Set("timedemo", "0");
}

static void CL_FollowIP_f(void)
{
    const netadr_t *a;
    int i = 0;

    if (Cmd_Argc() > 1) {
        // optional second argument references less recent address
        i = Q_clip(Q_atoi(Cmd_Argv(1)), 0, RECENT_ADDR - 1);
    }

    a = &cls.recent_addr[(cls.recent_head - i - 1) & RECENT_MASK];
    if (a->type) {
        const char *s = NET_AdrToString(a);
        Com_Printf("Following %s...\n", s);
        Cbuf_InsertText(cmd_current, va("connect %s\n", s));
    } else {
        Com_Printf("No IP address to follow.\n");
    }
}

static void CL_PassiveConnect_f(void)
{
    netadr_t address;

    if (cls.passive) {
        cls.passive = false;
        Com_Printf("No longer listening for passive connections.\n");
        return;
    }

    // if running a local server, kill it and reissue
    SV_Shutdown("Server was killed.\n", ERR_DISCONNECT);

    NET_Config(NET_CLIENT);

    CL_Disconnect(ERR_RECONNECT);

    if (!NET_GetAddress(NS_CLIENT, &address)) {
        return;
    }

    cls.passive = true;
    Com_Printf("Listening for passive connections at %s.\n",
               NET_AdrToString(&address));
}

void CL_SendRcon(const netadr_t *adr, const char *pass, const char *cmd)
{
    NET_Config(NET_CLIENT);

    CL_AddRequest(adr, REQ_RCON);

    Netchan_OutOfBand(NS_CLIENT, adr, "rcon \"%s\" %s", pass, cmd);
}


/*
=====================
CL_Rcon_f

  Send the rest of the command line over as
  an unconnected command.
=====================
*/
static void CL_Rcon_f(void)
{
    netadr_t    address;

    if (Com_GameIsQ1() || Com_GameIsQW() || Com_GameIsHexenWorld()) {
        Q1_CL_Rcon_f();
        return;
    }

    if (Cmd_Argc() < 2) {
        Com_Printf("Usage: %s <command>\n", Cmd_Argv(0));
        return;
    }

    if (!rcon_password->string[0]) {
        Com_Printf("You must set 'rcon_password' before "
                   "issuing an rcon command.\n");
        return;
    }

    address = cls.netchan.remote_address;
    if (!address.type) {
        if (!rcon_address->string[0]) {
            Com_Printf("You must either be connected, "
                       "or set the 'rcon_address' cvar "
                       "to issue rcon commands.\n");
            return;
        }
        if (!NET_StringToAdr(rcon_address->string, &address, NET_DefaultPort())) {
            Com_Printf("Invalid rcon_address.\n");
            return;
        }
    }

    CL_SendRcon(&address, rcon_password->string, COM_StripQuotes(Cmd_RawArgs()));
}

static void CL_Rcon_c(genctx_t *ctx, int argnum)
{
    Com_Generic_c(ctx, argnum - 1);
}

/*
=====================
CL_ClearState

=====================
*/
void CL_ClearState(void)
{
    S_StopAllSounds();
    SCR_StopCinematic();
    CL_ClearEffects();
    CL_EnhancedFX_Clear();
    CL_LiquidSplash_Reset();
    CL_ClearTEnts();
    H2_CL_ClearState();
    LOC_FreeLocations();
    CL_FreeDemoSnapshots();
    SCR_Clear();

    // wipe the entire cl structure
    BSP_Free(cl.bsp);
    memset(&cl, 0, sizeof(cl));
    memset(&cl_entities, 0, sizeof(cl_entities));
    if (Com_GameIsKingpin()) {
        CL_KP_ClearState();
    }
    CL_Wheel_Reset();
    V_ResetDof();

    if (cls.state > ca_connected) {
        cls.state = ca_connected;
        CL_CheckForPause();
        CL_UpdateFrameTimes();
        VID_UpdatePowerAndFocusPolicies();
    }

    // unprotect game cvar
    fs_game->flags &= ~CVAR_ROM;

#if USE_REF
    // unprotect our custom modulate cvars
    CL_SetModulateCheatFlags(false);
#endif
}

/*
=====================
CL_Disconnect

Goes from a connected state to full screen console state
Sends a disconnect message to the server
This is also called on Com_Error, so it shouldn't cause any errors
=====================
*/
void CL_Disconnect(error_type_t type)
{
    if (Com_GameUsesQ1Runtime()) {
        Q1_CL_Disconnect();
        return;
    }

    if (!cls.state) {
        return;
    }

    SCR_EndLoadingPlaque(); // get rid of loading plaque

    SCR_ClearChatHUD_f();   // clear chat HUD on server change

    if (cls.state > ca_disconnected && !cls.demo.playback) {
        EXEC_TRIGGER(cl_disconnectcmd);
    }

    //cls.connect_time = 0;
    //cls.connect_count = 0;
    cls.passive = false;
#if USE_ICMP
    cls.errorReceived = false;
#endif

    if (cls.netchan.protocol) {
        // send a disconnect message to the server
        q2proto_clc_message_t message = {.type = Q2P_CLC_STRINGCMD};
        message.stringcmd.cmd = q2proto_make_string("disconnect");
        q2proto_client_write(&cls.q2proto_ctx, Q2PROTO_IOARG_CLIENT_WRITE, &message);

        Netchan_Transmit(&cls.netchan, msg_write.cursize, msg_write.data, 3);

        SZ_Clear(&msg_write);

        Netchan_Close(&cls.netchan);
    }

    // stop playback and/or recording
    CL_CleanupDemos();

    // stop download
    CL_CleanupDownloads();

    if (Com_GameIsQ2RE()) {
        Online_UpdateSessionPresence(NULL, NULL, 0, 0, NULL);
    }

    CL_ClearState();

    CL_GTV_Suspend();

    // Shutdown client game session cleanly (no-op if not initialized)
    CG_ShutdownSession();

    if (type != ERR_RECONNECT) {
        CompPolicy_ClientReset();
        CL_CompMP_OnDisconnect();
        cl_loadpause_active = false;
        cl_loadpause_waiting_key = false;
    }

    cls.state = ca_disconnected;
    cls.userinfo_modified = 0;

    // start menu track, or stop music
    if (type == ERR_DISCONNECT) {
        UI_OpenMenu(UIMENU_DEFAULT);
        OGG_Play();
    } else {
        if (type == ERR_DROP) {
            OGG_Play();
        }
        UI_OpenMenu(UIMENU_NONE);
    }

    // A local map restart can deliver the old server's reconnect packet
    // after SV_SpawnServer has deferred commands for the new map. Leave
    // those commands for set_active_state on the replacement loopback server.
    if (type != ERR_RECONNECT || cls.serverAddress.type != NA_LOOPBACK ||
        !sv_running || sv_running->integer <= ss_loading)
        Cbuf_ClearDeferred(&cmd_buffer);

    CL_CheckForPause();

    CL_UpdateFrameTimes();
}

/*
================
CL_Disconnect_f
================
*/
static void CL_Disconnect_f(void)
{
    CL_CompMP_CancelConnectQueue();
    if (cls.state > ca_disconnected) {
        Com_Error(ERR_DISCONNECT, "Disconnected from server");
    }
}

static void CL_ServerStatus_c(genctx_t *ctx, int argnum)
{
    if (argnum == 1) {
        CL_RecentIP_g(ctx);
        Com_Address_g(ctx);
    }
}

/*
================
CL_ServerStatus_f
================
*/
static void CL_ServerStatus_f(void)
{
    char        *s;
    netadr_t    adr;

    if (Cmd_Argc() < 2) {
        adr = cls.netchan.remote_address;
        if (!adr.type) {
            Com_Printf("Usage: %s [address]\n", Cmd_Argv(0));
            return;
        }
    } else {
        s = Cmd_Argv(1);
        if (!NET_StringToAdr(s, &adr, NET_DefaultPort())) {
            Com_Printf("Bad address: %s\n", s);
            return;
        }
    }

    CL_AddRequest(&adr, REQ_STATUS_CL);

    NET_Config(NET_CLIENT);

    OOB_PRINT(NS_CLIENT, &adr, "status");
}

/*
====================
SortPlayers
====================
*/
static int SortPlayers(const void *v1, const void *v2)
{
    const playerStatus_t *p1 = (const playerStatus_t *)v1;
    const playerStatus_t *p2 = (const playerStatus_t *)v2;

    if (p1->score < p2->score)
        return 1;
    if (p1->score > p2->score)
        return -1;
    return 0;
}

/*
====================
CL_ParseStatusResponse
====================
*/
static void CL_ParseStatusResponse(serverStatus_t *status, const char *string)
{
    playerStatus_t *player;
    const char *s;
    size_t infolen;

    // parse '\n' terminated infostring
    s = Q_strchrnul(string, '\n');

    // due to off-by-one error in the original version of Info_SetValueForKey,
    // some servers produce infostrings up to 512 characters long. work this
    // bug around by cutting off the last character(s).
    infolen = s - string;
    if (infolen >= MAX_INFO_STRING)
        infolen = MAX_INFO_STRING - 1;

    // copy infostring off
    memcpy(status->infostring, string, infolen);
    status->infostring[infolen] = 0;

    if (!Info_Validate(status->infostring))
        strcpy(status->infostring, "\\hostname\\badinfo");

    // parse optional player list
    status->numPlayers = 0;
    while (status->numPlayers < MAX_STATUS_PLAYERS) {
        player = &status->players[status->numPlayers];
        player->score = Q_atoi(COM_Parse(&s));
        player->ping = Q_atoi(COM_Parse(&s));
        COM_ParseToken(&s, player->name, sizeof(player->name), PARSE_FLAG_NONE);
        if (!s)
            break;
        status->numPlayers++;
    }

    // sort players by frags
    qsort(status->players, status->numPlayers,
          sizeof(status->players[0]), SortPlayers);
}

static void CL_DumpStatusResponse(const serverStatus_t *status)
{
    int i;

    Com_Printf("Status response from %s\n\n", NET_AdrToString(&net_from));

    Info_Print(status->infostring);

    Com_Printf("\nNum Score Ping Name\n");
    for (i = 0; i < status->numPlayers; i++) {
        Com_Printf("%3i %5i %4i %s\n", i + 1,
                   status->players[i].score,
                   status->players[i].ping,
                   status->players[i].name);
    }
}

/*
====================
CL_ParsePrintMessage
====================
*/
static void CL_ParsePrintMessage(void)
{
    char string[MAX_NET_STRING];
    serverStatus_t status;
    request_t *r;

    MSG_ReadString(string, sizeof(string));

    r = CL_FindRequest();
    if (r) {
        switch (r->type) {
        case REQ_STATUS_CL:
            CL_ParseStatusResponse(&status, string);
            CL_DumpStatusResponse(&status);
            break;
#if USE_UI
        case REQ_STATUS_UI:
            CL_ParseStatusResponse(&status, string);
            UI_StatusEvent(&status);
            break;
#endif
        case REQ_RCON:
            Com_Printf("%s", string);
            return; // rcon may come in multiple packets

        default:
            return;
        }

        if (r->adr.type != NA_BROADCAST)
            r->type = REQ_FREE;
        return;
    }

    // finally, check is this is response from the server we are connecting to
    // and if so, start channenge cycle again
    if ((cls.state == ca_challenging || cls.state == ca_connecting) &&
        NET_IsEqualBaseAdr(&net_from, &cls.serverAddress)) {
        Com_Printf("%s", string);
        if (Q_stristr(string, "server is full") || Q_stristr(string, "server full")) {
            CL_CompMP_OnServerFull(NET_AdrToString(&cls.serverAddress));
        }
        cls.state = ca_challenging;
        //cls.connect_count = 0;
        return;
    }

    Com_DPrintf("%s: dropped unrequested packet\n", __func__);
}

/*
=================
CL_ParseInfoMessage

Handle a reply from a ping
=================
*/
static void CL_ParseInfoMessage(void)
{
    char string[MAX_QPATH];
    request_t *r;

    r = CL_FindRequest();
    if (!r)
        return;
    if (r->type != REQ_INFO)
        return;

    MSG_ReadString(string, sizeof(string));
    Com_Printf("%s", string);
    if (r->adr.type != NA_BROADCAST)
        r->type = REQ_FREE;
}

/*
=================
CL_Changing_f

Just sent as a hint to the client that they should
drop to full console
=================
*/
static void CL_Changing_f(void)
{
    int i, j;
    char *s;

    if (cls.state < ca_connected) {
        return;
    }

    if (cls.demo.recording)
        CL_Stop_f();

    Com_Printf("Changing map...\n");

    if (!cls.demo.playback) {
        EXEC_TRIGGER(cl_changemapcmd);
        Cmd_ExecTrigger("#cl_changelevel");
    }

    SCR_BeginLoadingPlaque();

    cls.state = ca_connected;   // not active anymore, but not disconnected
    cl.mapname[0] = 0;
    cl.configstrings[CS_NAME][0] = 0;

    CL_CheckForPause();

    CL_UpdateFrameTimes();

    // parse additional parameters
    j = Cmd_Argc();
    for (i = 1; i < j; i++) {
        s = Cmd_Argv(i);
        if (!strncmp(s, "map=", 4)) {
            Q_strlcpy(cl.mapname, s + 4, sizeof(cl.mapname));
        }
    }

    SCR_UpdateScreen();
}


/*
=================
CL_Reconnect_f

The server is changing levels
=================
*/
static void CL_Reconnect_f(void)
{
    if (cls.demo.playback) {
        Com_Printf("No server to reconnect to.\n");
        return;
    }

    if (cls.state >= ca_precached || Cmd_From() != FROM_STUFFTEXT) {
        CL_Disconnect(ERR_RECONNECT);
    }

    if (cls.state >= ca_connected) {
        cls.state = ca_connected;

        if (cls.download.file) {
            return; // if we are downloading, we don't change!
        }

        Com_Printf("Reconnecting...\n");

        CL_ClientCommand("new");
        return;
    }

    // issued manually at console
    if (cls.serverAddress.type == NA_UNSPECIFIED) {
        Com_Printf("No server to reconnect to.\n");
        return;
    }
    if (cls.serverAddress.type == NA_LOOPBACK && !sv_running->integer) {
        Com_Printf("Can not reconnect to loopback.\n");
        return;
    }

    Com_Printf("Reconnecting...\n");

    cls.serverProtocol = cl_protocol->integer;
    cls.state = ca_challenging;
    cls.connect_time -= CONNECT_FAST;
    cls.connect_count = 0;

    SCR_UpdateScreen();
}

#if USE_UI
/*
=================
CL_SendStatusRequest
=================
*/
void CL_SendStatusRequest(const netadr_t *address)
{
    NET_Config(NET_CLIENT);

    CL_AddRequest(address, REQ_STATUS_UI);

    OOB_PRINT(NS_CLIENT, address, "status");
}
#endif

/*
=================
CL_PingServers_f
=================
*/
static void CL_PingServers_f(void)
{
    netadr_t address;
    cvar_t *var;
    int i;

    NET_Config(NET_CLIENT);

    // send a broadcast packet
    memset(&address, 0, sizeof(address));
    address.type = NA_BROADCAST;
    address.port = BigShort(NET_DefaultPort());

    const fntech2_game_profile_t *profile = Com_ActiveGameProfile();
    const int info_proto = (profile && profile->preferred_protocol > 0)
                               ? profile->preferred_protocol
                               : PROTOCOL_VERSION_DEFAULT;

    Com_DPrintf("Pinging broadcast...\n");
    CL_AddRequest(&address, REQ_INFO);

    Netchan_OutOfBand(NS_CLIENT, &address, "info %d", info_proto);

    // send a packet to each address book entry
    for (i = 0; i < 64; i++) {
        var = Cvar_FindVar(va("adr%i", i));
        if (!var)
            break;

        if (!var->string[0])
            continue;

        if (!NET_StringToAdr(var->string, &address, NET_DefaultPort())) {
            Com_Printf("Bad address: %s\n", var->string);
            continue;
        }

        Com_DPrintf("Pinging %s...\n", var->string);
        CL_AddRequest(&address, REQ_INFO);

        Netchan_OutOfBand(NS_CLIENT, &address, "info %d", info_proto);
    }
}

/*
=================
CL_Skins_f

Load or download any custom player skins and models
=================
*/
static void CL_Skins_f(void)
{
    int i;
    char *s;
    clientinfo_t *ci;

    if (cls.state < ca_precached) {
        Com_Printf("Must be in a level to load skins.\n");
        return;
    }

    CL_RegisterVWepModels();

    uint64_t last_draw_ms = 0;
    bool drew_any = false;
    for (i = 0; i < MAX_CLIENTS; i++) {
        s = cl.configstrings[cl.csr.playerskins + i];
        if (!s[0])
            continue;
        ci = &cl.clientinfo[i];
        CL_LoadClientinfo(ci, s);
        if (!ci->model_name[0] || !ci->skin_name[0])
            ci = &cl.baseclientinfo;
        Com_Printf("client %d: %s --> %s/%s\n", i, s,
                   ci->model_name, ci->skin_name);
        uint64_t now_ms = Sys_Milliseconds();
        if (!drew_any || (now_ms - last_draw_ms) >= 50u) {
            SCR_UpdateScreen();
            last_draw_ms = now_ms;
            drew_any = true;
        }
    }
    if (drew_any) {
        SCR_UpdateScreen();
    }
}

static void cl_noskins_changed(cvar_t *self)
{
    int i;
    char *s;
    clientinfo_t *ci;

    if (cls.state < ca_precached) {
        return;
    }

    for (i = 0; i < MAX_CLIENTS; i++) {
        s = cl.configstrings[cl.csr.playerskins + i];
        if (!s[0])
            continue;
        ci = &cl.clientinfo[i];
        CL_LoadClientinfo(ci, s);
    }
}

static void cl_vwep_changed(cvar_t *self)
{
    if (cls.state < ca_precached) {
        return;
    }

    CL_RegisterVWepModels();
    cl_noskins_changed(self);
}

static void CL_Name_g(genctx_t *ctx)
{
    int i;
    char buffer[MAX_CLIENT_NAME];

    if (cls.state < ca_precached) {
        return;
    }

    for (i = 0; i < MAX_CLIENTS; i++) {
        Q_strlcpy(buffer, cl.clientinfo[i].name, sizeof(buffer));
        if (COM_strclr(buffer))
            Prompt_AddMatch(ctx, buffer);
    }
}


/*
=================
CL_ConnectionlessPacket

Responses to broadcasts, etc
=================
*/
static void CL_ConnectionlessPacket(void)
{
    char    string[MAX_STRING_CHARS];
    char    *s, *c;
    int     i, j;

    MSG_BeginReading();
    MSG_ReadLong(); // skip the -1

    if (MSG_ReadStringLine(string, sizeof(string)) >= sizeof(string)) {
        Com_DPrintf("Oversize message received.  Ignored.\n");
        return;
    }

    Cmd_TokenizeString(string, false);

    c = Cmd_Argv(0);

    Com_DPrintf("%s: %s\n", NET_AdrToString(&net_from), Com_MakePrintable(string));

    // challenge from the server we are connecting to
    if (!strcmp(c, "challenge")) {
        if (cls.state < ca_challenging) {
            Com_DPrintf("Challenge received while not connecting.  Ignored.\n");
            return;
        }
        if (!NET_IsEqualBaseAdr(&net_from, &cls.serverAddress)) {
            Com_DPrintf("Challenge from different address.  Ignored.\n");
            return;
        }
        if (cls.state > ca_challenging) {
            Com_DPrintf("Dup challenge received.  Ignored.\n");
            return;
        }

        cls.state = ca_connecting;
        cls.connect_time -= CONNECT_INSTANT; // fire immediately
        //cls.connect_count = 0;

        if (Com_GameIsKingpin()) {
            cls.challenge = Q_atoi(Cmd_Argv(1));
            if (cls.serverProtocol != PROTOCOL_VERSION_KINGPIN &&
                cls.serverProtocol != PROTOCOL_VERSION_KINGPIN_EXT) {
                cls.serverProtocol = PROTOCOL_VERSION_KINGPIN;
            }
            Com_DPrintf("Selected Kingpin protocol %d\n", cls.serverProtocol);
            CL_CheckForResend();
            return;
        }

        q2proto_protocol_t accepted_protocols[Q2P_NUM_PROTOCOLS];
        size_t num_accepted_protocols = 0;
        const fntech2_game_profile_t *profile = Com_ActiveGameProfile();

        if (cls.serverProtocol != 0) {
            // Restrict accepted protocols if one was explicitly specified
            q2proto_protocol_t user_protocol = q2proto_protocol_from_netver(cls.serverProtocol);
            if (user_protocol == Q2P_PROTOCOL_INVALID) {
                Com_EPrintf("Invalid protocol %d\n", cls.serverProtocol);
                return;
            }
            if (profile && !Com_GameProfileAllowsProtocol(profile, cls.serverProtocol)) {
                Com_EPrintf("Protocol %d is not permitted by active game profile '%s'.\n",
                            cls.serverProtocol, profile->key);
                CL_Disconnect(ERR_DISCONNECT);
                return;
            }
            accepted_protocols[0] = user_protocol;
            num_accepted_protocols = 1;
        } else {
            const q2proto_game_api_t supported_game_apis[] = {Q2PROTO_GAME_VANILLA, Q2PROTO_GAME_Q2PRO_EXTENDED, Q2PROTO_GAME_Q2PRO_EXTENDED_V2, Q2PROTO_GAME_RERELEASE};
            q2proto_protocol_t raw_protocols[Q2P_NUM_PROTOCOLS];
            size_t num_raw = q2proto_get_protocols_for_gametypes(raw_protocols, q_countof(raw_protocols), supported_game_apis, q_countof(supported_game_apis));
            for (size_t pi = 0; pi < num_raw; pi++) {
                int netver = q2proto_get_protocol_netver(raw_protocols[pi]);
                if (profile && !Com_GameProfileAllowsProtocol(profile, netver))
                    continue;
                accepted_protocols[num_accepted_protocols++] = raw_protocols[pi];
            }
        }

        q2proto_challenge_t challenge;
        q2proto_error_t parse_err;
        parse_err = Q2PROTO_ParseChallenge(Cmd_Args(), accepted_protocols, num_accepted_protocols, &challenge);
        if (parse_err != Q2P_ERR_SUCCESS) {
            Com_DPrintf("Challenge parse error %s.  Ignored.\n", q2proto_error_string(parse_err));
            return;
        }

        cls.challenge = challenge.challenge;
        cls.serverProtocol = q2proto_get_protocol_netver(challenge.server_protocol);
        if (profile && !Com_GameProfileAllowsProtocol(profile, cls.serverProtocol)) {
            Com_EPrintf("Server negotiated protocol %d, which is not permitted by active game profile '%s'.\n",
                        cls.serverProtocol, profile->key);
            CL_Disconnect(ERR_DISCONNECT);
            return;
        }

        Com_DPrintf("Selected protocol %d\n", cls.serverProtocol);

        CL_CheckForResend();
        return;
    }

    // server connection
    if (!strcmp(c, "client_connect")) {
        netchan_type_t type;
        int anticheat = 0;
        char mapname[MAX_QPATH];
        bool got_server = false;

        if (cls.state < ca_connecting) {
            Com_DPrintf("Connect received while not connecting.  Ignored.\n");
            return;
        }
        if (!NET_IsEqualBaseAdr(&net_from, &cls.serverAddress)) {
            Com_DPrintf("Connect from different address.  Ignored.\n");
            return;
        }
        if (cls.state > ca_connecting) {
            Com_DPrintf("Dup connect received.  Ignored.\n");
            return;
        }

        if ((cls.serverProtocol == PROTOCOL_VERSION_Q2PRO)
            || (cls.serverProtocol == PROTOCOL_VERSION_RERELEASE)){
            type = NETCHAN_NEW;
        } else {
            type = NETCHAN_OLD;
        }

        mapname[0] = 0;
        char crule[64];
        crule[0] = 0;

        // parse additional parameters
        j = Cmd_Argc();
        for (i = 1; i < j; i++) {
            s = Cmd_Argv(i);
            if (!strncmp(s, "ac=", 3)) {
                s += 3;
                if (*s) {
                    anticheat = Q_atoi(s);
                }
            } else if (!strncmp(s, "nc=", 3)) {
                s += 3;
                if (*s) {
                    type = Q_atoi(s);
                    if (type != NETCHAN_OLD && type != NETCHAN_NEW) {
                        Com_Error(ERR_DISCONNECT,
                                  "Server returned invalid netchan type");
                    }
                }
            } else if (!strncmp(s, "map=", 4)) {
                Q_strlcpy(mapname, s + 4, sizeof(mapname));
            } else if (!strncmp(s, "dlserver=", 9)) {
                if (!got_server) {
                    HTTP_SetServer(s + 9);
                    got_server = true;
                }
            } else if (!strncmp(s, "crule=", 6)) {
                Q_strlcpy(crule, s + 6, sizeof(crule));
            }
        }

        if (crule[0]) {
            CompPolicy_ClientSetFromServerRule(crule);
            comp_policy_state_t pstate;
            CompPolicy_ClientGetState(&pstate);
            if (pstate.enforced) {
                char pbuf[256];
                CompPolicy_FormatSummary(&pstate, pbuf, sizeof(pbuf));
                Com_Printf("Server competitive ruleset active: %s\n", pbuf);
            }
        } else {
            CompPolicy_ClientReset();
        }

        if (!got_server) {
            HTTP_SetServer(NULL);
        }

        Com_Printf("Connected to %s (protocol %d).\n",
                   NET_AdrToString(&cls.serverAddress), cls.serverProtocol);
        Netchan_Close(&cls.netchan);
        Netchan_Setup(&cls.netchan, NS_CLIENT, type, &cls.serverAddress,
                      cls.quakePort, 1024, cls.serverProtocol);
        q2proto_init_clientcontext(&cls.q2proto_ctx);

#if USE_AC_CLIENT
        if (anticheat) {
            q2proto_clc_message_t nop_message;
            memset(&nop_message, 0, sizeof(nop_message));
            nop_message.type = Q2P_CLC_NOP;
            q2proto_client_write(&cls.q2proto_ctx, Q2PROTO_IOARG_CLIENT_WRITE, &nop_message);
            MSG_FlushTo(&cls.netchan.message);
            Netchan_Transmit(&cls.netchan, 0, NULL, 3);
            S_StopAllSounds();
            cls.connect_count = -1;
            Com_Printf("Loading anticheat, this may take a few moments...\n");
            SCR_UpdateScreen();
            if (!Sys_GetAntiCheatAPI()) {
                Com_Printf("Trying to connect without anticheat.\n");
            } else {
                Com_NPrintf("Anticheat loaded successfully.\n");
            }
        }
#else
        if (anticheat >= 2) {
            Com_WPrintf("Server %s requires the legacy proprietary Windows-only r1ch.net anticheat client, "
                        "which fnTech2 does not ship or synthesize.\n",
                        NET_AdrToString(&cls.serverAddress));
            if (!cl_anticheat_allow_unverified || !cl_anticheat_allow_unverified->integer) {
                Com_Error(ERR_DISCONNECT,
                          "Server requires legacy r1ch.net anticheat (unsupported by fnTech2). "
                          "Set cl_anticheat_allow_unverified 1 only if you hold a server bypass token.");
                return;
            }
            Com_Printf("Proceeding without anticheat because cl_anticheat_allow_unverified is enabled.\n");
        } else if (anticheat == 1) {
            Com_Printf("Server advertises optional legacy r1ch.net anticheat (inactive in fnTech2).\n");
        }
#endif

        CL_ClientCommand("new");
        cls.state = ca_connected;
        cls.connect_count = 0;
        Q_strlcpy(cl.mapname, mapname, sizeof(cl.mapname)); // for levelshot screen
        cl.csr = cs_remap_old;
        cl.max_stats = MAX_STATS_OLD;
        return;
    }

    if (!strcmp(c, "passive_connect")) {
        const char *adr;

        if (!cls.passive) {
            Com_DPrintf("Passive connect received while not connecting.  Ignored.\n");
            return;
        }
        adr = NET_AdrToString(&net_from);
        Com_Printf("Received passive connect from %s.\n", adr);

        cls.serverAddress = net_from;
        cls.serverProtocol = cl_protocol->integer;
        Q_strlcpy(cls.servername, adr, sizeof(cls.servername));
        cls.passive = false;

        cls.state = ca_challenging;
        cls.connect_time -= CONNECT_FAST;
        cls.connect_count = 0;

        CL_CheckForResend();
        return;
    }

    // print command from somewhere
    if (!strcmp(c, "print")) {
        CL_ParsePrintMessage();
        return;
    }

    // server responding to a status broadcast
    if (!strcmp(c, "info")) {
        CL_ParseInfoMessage();
        return;
    }

    Com_DPrintf("Unknown connectionless packet command.\n");
}

/*
=================
CL_PacketEvent
=================
*/
static void CL_PacketEvent(void)
{
    if (msg_read.cursize < 4) {
        return;
    }

    //
    // remote command packet
    //
    if (*(int *)msg_read.data == -1) {
        CL_ConnectionlessPacket();
        return;
    }

    if (cls.state < ca_connected) {
        return;
    }

    if (cls.demo.playback) {
        return;     // dump it if not connected
    }

    if (msg_read.cursize < 8) {
        Com_DPrintf("%s: runt packet\n", NET_AdrToString(&net_from));
        return;
    }

    //
    // packet from server
    //
    if (!NET_IsEqualAdr(&net_from, &cls.netchan.remote_address)) {
        Com_DPrintf("%s: sequenced packet without connection\n",
                    NET_AdrToString(&net_from));
        return;
    }

    if (!Netchan_Process(&cls.netchan))
        return;     // wasn't accepted for some reason

#if USE_ICMP
    cls.errorReceived = false; // don't drop
#endif

    cl.suppress_count = 0;

    CL_ParseServerMessage();

    SCR_AddNetgraph();

    SCR_LagSample();

    // if recording demo, write the message out
    if (cls.demo.recording && !cls.demo.paused && CL_FRAMESYNC) {
        CL_WriteDemoMessage(&cls.demo.buffer);
    }

    // if running GTV server, transmit to client
    CL_GTV_Transmit();
}

#if USE_ICMP
void CL_ErrorEvent(const netadr_t *from)
{
    UI_ErrorEvent(from);

    //
    // error packet from server
    //
    if (cls.state < ca_connected) {
        return;
    }
    if (cls.demo.playback) {
        return;     // dump it if not connected
    }
    if (!NET_IsEqualBaseAdr(from, &cls.netchan.remote_address)) {
        return;
    }
    if (from->port && from->port != cls.netchan.remote_address.port) {
        return;
    }

    cls.errorReceived = true; // drop connection soon
}
#endif


//=============================================================================

/*
==============
CL_FixUpGender_f
==============
*/
static void CL_FixUpGender(void)
{
    char *p;
    char sk[MAX_QPATH];

    Q_strlcpy(sk, info_skin->string, sizeof(sk));
    if ((p = strchr(sk, '/')) != NULL)
        *p = 0;
    if (Q_stricmp(sk, "male") == 0 || Q_stricmp(sk, "cyborg") == 0)
        Cvar_Set("gender", "male");
    else if (Q_stricmp(sk, "female") == 0 || Q_stricmp(sk, "crackhor") == 0)
        Cvar_Set("gender", "female");
    else
        Cvar_Set("gender", "none");
    info_gender->modified_count = 0;
}

void CL_UpdateUserinfo(cvar_t *var, from_t from)
{
    int i;

    if (var == info_skin && from > FROM_CONSOLE && gender_auto->integer) {
        CL_FixUpGender();
    }

    if (cls.state < ca_connected) {
        return;
    }

    if (cls.demo.playback) {
        return;
    }

    if (var->flags & CVAR_PRIVATE) {
        return;
    }

    if (cls.serverProtocol != PROTOCOL_VERSION_Q2PRO) {
        // transmit at next opportunity
        cls.userinfo_modified = MAX_PACKET_USERINFOS;
        goto done;
    }

    if (cls.userinfo_modified == MAX_PACKET_USERINFOS) {
        // can't hold any more
        goto done;
    }

    // check for the same variable being modified twice
    for (i = 0; i < cls.userinfo_modified; i++) {
        if (cls.userinfo_updates[i] == var) {
            Com_DDPrintf("%s: %u: %s [DUP]\n",
                         __func__, com_framenum, var->name);
            return;
        }
    }

    cls.userinfo_updates[cls.userinfo_modified++] = var;

done:
    Com_DDPrintf("%s: %u: %s [%d]\n",
                 __func__, com_framenum, var->name, cls.userinfo_modified);
}

/*
==============
CL_Userinfo_f
==============
*/
static void CL_Userinfo_f(void)
{
    char userinfo[MAX_INFO_STRING];

    Cvar_BitInfo(userinfo, CVAR_USERINFO);

    Com_Printf("User info settings:\n");
    Info_Print(userinfo);
}

/*
=================
CL_RestartSound_f

Restart the sound subsystem so it can pick up
new parameters and flush all sounds
=================
*/
static void CL_RestartSound_f(void)
{
    CL_LiquidSplash_InvalidateSounds();
    S_Shutdown();
    S_Init();
    CL_RegisterSounds();
}

/*
=================
CL_PlaySound_f

Moved here from sound code so that command is always registered.
=================
*/
static void CL_PlaySound_c(genctx_t *ctx, int state)
{
    FS_File_g("sound", ".wav", FS_SEARCH_RECURSIVE | FS_SEARCH_STRIPEXT, ctx);
}

static void CL_PlaySound_f(void)
{
    int     i;
    char name[MAX_QPATH];

    if (Cmd_Argc() < 2) {
        Com_Printf("Usage: %s <sound> [...]\n", Cmd_Argv(0));
        return;
    }

    for (i = 1; i < Cmd_Argc(); i++) {
        Cmd_ArgvBuffer(i, name, sizeof(name));
        COM_DefaultExtension(name, ".wav", sizeof(name));
        S_StartLocalSound(name);
    }
}

static int precache_spawncount;

/*
=================
CL_Begin

Called after all downloads are done. Not used for demos.
=================
*/
void CL_Begin(void)
{
#if USE_REF
    if (!Q_stricmp(cl.gamedir, "gloom")) {
        // cheat protect our custom modulate cvars
        CL_SetModulateCheatFlags(true);
    }
#endif

    Cvar_FixCheats();

    CL_PrepRefresh();
    CL_LoadState(LOAD_SOUNDS);
    CL_RegisterSounds();
    LOC_LoadLocations();
    CL_LoadState(LOAD_NONE);
    cls.state = ca_precached;

#if USE_FPS
    CL_UpdateRateSetting();
#endif

    CL_ClientCommand(va("begin %i\n", precache_spawncount));

    CL_UpdateGunSetting();
    CL_UpdateBlendSetting();
    CL_UpdateGibSetting();
    CL_UpdateFootstepsSetting();
    CL_UpdatePredictSetting();
    CL_UpdateRecordingSetting();
    CL_UpdateFlaresSetting();
    CL_CompMP_OnMapStart();
}

/*
=================
CL_Precache_f

The server will send this command right
before allowing the client into the server
=================
*/
static void CL_Precache_f(void)
{
    if (cls.state < ca_connected) {
        return;
    }

    cls.state = ca_loading;
    CL_LoadState(LOAD_MAP);

    S_StopAllSounds();

    CL_RegisterVWepModels();

    // demos use different precache sequence
    if (cls.demo.playback) {
        CL_RegisterBspModels();
        CL_PrepRefresh();
        CL_LoadState(LOAD_SOUNDS);
        CL_RegisterSounds();
        CL_LoadState(LOAD_NONE);
        cls.state = ca_precached;
        return;
    }

    precache_spawncount = Q_atoi(Cmd_Argv(1));

    CL_ResetPrecacheCheck();
    CL_RequestNextDownload();

    if (cls.state != ca_precached) {
        cls.state = ca_connected;
    }
}

void CL_LoadFilterList(string_entry_t **list, const char *name, const char *comments, size_t maxlen)
{
    string_entry_t *entry, *next;
    char *raw, *data, *p;
    int len, count q_unused, line;

    // free previous entries
    for (entry = *list; entry; entry = next) {
        next = entry->next;
        Z_Free(entry);
    }

    *list = NULL;

    // load new list
    len = FS_LoadFileEx(name, (void **)&raw, FS_TYPE_REAL, TAG_FILESYSTEM);
    if (!raw) {
        if (len != Q_ERR(ENOENT))
            Com_EPrintf("Couldn't load %s: %s\n", name, Q_ErrorString(len));
        return;
    }

    count = 0;
    line = 1;
    data = raw;

    while (*data) {
        p = strchr(data, '\n');
        if (p) {
            if (p > data && *(p - 1) == '\r')
                *(p - 1) = 0;
            *p = 0;
        }

        // ignore empty lines and comments
        if (*data && (!comments || !strchr(comments, *data))) {
            len = strlen(data);
            if (len < maxlen) {
                entry = Z_Malloc(sizeof(*entry) + len + 1);
                memcpy(entry->string, data, len + 1);
                entry->next = *list;
                *list = entry;
                count++;
            } else {
                Com_WPrintf("Oversize filter on line %d in %s\n", line, name);
            }
        }

        if (!p)
            break;

        data = p + 1;
        line++;
    }

    Com_DPrintf("Loaded %d filters from %s\n", count, name);

    FS_FreeFile(raw);
}

static void CL_LoadStuffTextWhiteList(void)
{
    CL_LoadFilterList(&cls.stufftextwhitelist, "stufftext-whitelist.txt", NULL, MAX_STRING_CHARS);
}

typedef struct {
    list_t entry;
    unsigned hits;
    char match[];
} ignore_t;

static list_t   cl_ignore_text;
static list_t   cl_ignore_nick;

static ignore_t *find_ignore(const list_t *list, const char *match)
{
    ignore_t *ignore;

    LIST_FOR_EACH(ignore_t, ignore, list, entry) {
        if (!strcmp(ignore->match, match)) {
            return ignore;
        }
    }

    return NULL;
}

static void list_ignores(const list_t *list)
{
    ignore_t *ignore;

    if (LIST_EMPTY(list)) {
        Com_Printf("No ignore filters.\n");
        return;
    }

    Com_Printf("Current ignore filters:\n");
    LIST_FOR_EACH(ignore_t, ignore, list, entry) {
        Com_Printf("\"%s\" (%u hit%s)\n", ignore->match,
                   ignore->hits, ignore->hits == 1 ? "" : "s");
    }
}

static void add_ignore(list_t *list, const char *match, size_t minlen)
{
    ignore_t *ignore;
    size_t matchlen;

    // don't create the same ignore twice
    if (find_ignore(list, match)) {
        return;
    }

    matchlen = strlen(match);
    if (matchlen < minlen) {
        Com_Printf("Match string \"%s\" is too short.\n", match);
        return;
    }

    ignore = Z_Malloc(sizeof(*ignore) + matchlen + 1);
    ignore->hits = 0;
    memcpy(ignore->match, match, matchlen + 1);
    List_Append(list, &ignore->entry);
}

static void remove_ignore(list_t *list, const char *match)
{
    ignore_t *ignore;

    ignore = find_ignore(list, match);
    if (!ignore) {
        Com_Printf("Can't find ignore filter \"%s\"\n", match);
        return;
    }

    List_Remove(&ignore->entry);
    Z_Free(ignore);
}

static void remove_all_ignores(list_t *list)
{
    ignore_t *ignore, *next;
    int count = 0;

    LIST_FOR_EACH_SAFE(ignore_t, ignore, next, list, entry) {
        Z_Free(ignore);
        count++;
    }

    Com_Printf("Removed %d ignore filter%s.\n", count, count == 1 ? "" : "s");
    List_Init(list);
}

static void CL_IgnoreText_f(void)
{
    if (Cmd_Argc() == 1) {
        list_ignores(&cl_ignore_text);
        return;
    }

    add_ignore(&cl_ignore_text, Cmd_ArgsFrom(1), 3);
}

static void CL_UnIgnoreText_f(void)
{
    if (Cmd_Argc() == 1) {
        list_ignores(&cl_ignore_text);
        return;
    }

    if (Cmd_Argc() == 2 && !strcmp(Cmd_Argv(1), "all")) {
        remove_all_ignores(&cl_ignore_text);
        return;
    }

    remove_ignore(&cl_ignore_text, Cmd_ArgsFrom(1));
}

static void CL_IgnoreNick_c(genctx_t *ctx, int argnum)
{
    if (argnum == 1) {
        CL_Name_g(ctx);
    }
}

static void CL_UnIgnoreNick_c(genctx_t *ctx, int argnum)
{
    ignore_t *ignore;

    if (argnum == 1) {
        LIST_FOR_EACH(ignore_t, ignore, &cl_ignore_nick, entry) {
            Prompt_AddMatch(ctx, ignore->match);
        }
    }
}

static void CL_IgnoreNick_f(void)
{
    if (Cmd_Argc() == 1) {
        list_ignores(&cl_ignore_nick);
        return;
    }

    add_ignore(&cl_ignore_nick, Cmd_Argv(1), 1);
}

static void CL_UnIgnoreNick_f(void)
{
    if (Cmd_Argc() == 1) {
        list_ignores(&cl_ignore_nick);
        return;
    }

    if (Cmd_Argc() == 2 && !strcmp(Cmd_Argv(1), "all")) {
        remove_all_ignores(&cl_ignore_nick);
        return;
    }

    remove_ignore(&cl_ignore_nick, Cmd_Argv(1));
}

static bool match_ignore_nick_2(const char *nick, const char *s)
{
    size_t len = strlen(nick);

    if (!strncmp(s, nick, len) && !strncmp(s + len, ": ", 2))
        return true;

    if (*s == '(') {
        s++;
        return !strncmp(s, nick, len) && !strncmp(s + len, "): ", 3);
    }

    return false;
}

static bool match_ignore_nick(const char *nick, const char *s)
{
    if (match_ignore_nick_2(nick, s))
        return true;

    if (*s == '[') {
        const char *p = strstr(s + 1, "] ");
        if (p)
            return match_ignore_nick_2(nick, p + 2);
    }

    return false;
}

/*
=================
CL_CheckForIgnore
=================
*/
bool CL_CheckForIgnore(const char *s)
{
    char buffer[MAX_STRING_CHARS];
    ignore_t *ignore;

    if (LIST_EMPTY(&cl_ignore_text) && LIST_EMPTY(&cl_ignore_nick)) {
        return false;
    }

    Q_strlcpy(buffer, s, sizeof(buffer));
    COM_strclr(buffer);

    LIST_FOR_EACH(ignore_t, ignore, &cl_ignore_text, entry) {
        if (Com_WildCmp(ignore->match, buffer)) {
            ignore->hits++;
            return true;
        }
    }

    LIST_FOR_EACH(ignore_t, ignore, &cl_ignore_nick, entry) {
        if (match_ignore_nick(ignore->match, buffer)) {
            ignore->hits++;
            return true;
        }
    }

    return false;
}

static void CL_DumpClients_f(void)
{
    int i;

    if (cls.state != ca_active) {
        Com_Printf("Must be in a level to dump.\n");
        return;
    }

    for (i = 0; i < MAX_CLIENTS; i++) {
        if (!cl.clientinfo[i].name[0]) {
            continue;
        }

        Com_Printf("%3i: %s\n", i, cl.clientinfo[i].name);
    }
}

static void dump_program(const char *text, const char *name)
{
    char buffer[MAX_OSPATH];

    if (cls.state != ca_active) {
        Com_Printf("Must be in a level to dump.\n");
        return;
    }

    if (Cmd_Argc() != 2) {
        Com_Printf("Usage: %s <filename>\n", Cmd_Argv(0));
        return;
    }

    if (!*text) {
        Com_Printf("No %s to dump.\n", name);
        return;
    }

    if (FS_EasyWriteFile(buffer, sizeof(buffer), FS_MODE_WRITE | FS_FLAG_TEXT,
                         "layouts/", Cmd_Argv(1), ".txt", text, strlen(text))) {
        Com_Printf("Dumped %s program to %s.\n", name, buffer);
    }
}

static void CL_DumpStatusbar_f(void)
{
    dump_program(cl.configstrings[CS_STATUSBAR], "status bar");
}

static void CL_DumpLayout_f(void)
{
    dump_program(cl.cgame_data.layout, "layout");
}

static const cmd_option_t o_writeconfig[] = {
    { "a", "aliases", "write aliases" },
    { "b", "bindings", "write bindings" },
    { "c", "cvars", "write archived cvars" },
    { "h", "help", "display this help message" },
    { "m", "modified", "write modified cvars" },
    { NULL }
};

static void CL_WriteConfig_c(genctx_t *ctx, int argnum)
{
    Cmd_Option_c(o_writeconfig, Cmd_Config_g, ctx, argnum);
}

/*
===============
CL_WriteConfig_f
===============
*/
static void CL_WriteConfig_f(void)
{
    char buffer[MAX_OSPATH];
    bool aliases = false, bindings = false, modified = false;
    int c, mask = 0;
    qhandle_t f;

    while ((c = Cmd_ParseOptions(o_writeconfig)) != -1) {
        switch (c) {
        case 'a':
            aliases = true;
            break;
        case 'b':
            bindings = true;
            break;
        case 'c':
            mask |= CVAR_ARCHIVE;
            break;
        case 'h':
            Cmd_PrintUsage(o_writeconfig, "<filename>");
            Com_Printf("Save current configuration into file.\n");
            Cmd_PrintHelp(o_writeconfig);
            return;
        case 'm':
            modified = true;
            mask = ~0;
            break;
        default:
            return;
        }
    }

    if (!cmd_optarg[0]) {
        Com_Printf("Missing filename argument.\n");
        Cmd_PrintHint();
        return;
    }

    if (!aliases && !bindings && !mask) {
        bindings = true;
        mask = CVAR_ARCHIVE;
    }

    f = FS_EasyOpenFile(buffer, sizeof(buffer), FS_MODE_WRITE | FS_FLAG_TEXT,
                        "configs/", cmd_optarg, ".cfg");
    if (!f) {
        return;
    }

    FS_FPrintf(f, "// generated by " APPLICATION "\n");

    if (bindings) {
        FS_FPrintf(f, "\n// key bindings\n");
        Key_WriteBindings(f);
    }
    if (aliases) {
        FS_FPrintf(f, "\n// command aliases\n");
        Cmd_WriteAliases(f);
    }
    if (mask) {
        FS_FPrintf(f, "\n//%s cvars\n", modified ? "modified" : "archived");
        Cvar_WriteVariables(f, mask, modified);
        CL_CompMP_WriteConfig(f);
    }

    if (FS_CloseFile(f))
        Com_EPrintf("Error writing %s\n", buffer);
    else
        Com_Printf("Wrote %s.\n", buffer);
}

static void CL_Say_c(genctx_t *ctx, int argnum)
{
    CL_Name_g(ctx);
}

static void CL_Item_c(genctx_t *ctx, int argnum)
{
    if (cls.state < ca_connected || cls.demo.playback || argnum != 1)
        return;

    ctx->ignorecase = true;
    ctx->stripquotes = true;
    for (int i = 0; i < MAX_ITEMS; i++)
        Prompt_AddMatch(ctx, cl.configstrings[cl.csr.items + i]);
}

static size_t CL_Mapname_m(char *buffer, size_t size)
{
    return Q_strlcpy(buffer, cl.mapname, size);
}

static size_t CL_Server_m(char *buffer, size_t size)
{
    return Q_strlcpy(buffer, cls.servername, size);
}

static size_t CL_Ups_m(char *buffer, size_t size)
{
    vec3_t vel;

    if (!cls.demo.playback && cl_predict->integer &&
        !(cl.frame.ps.pmove.pm_flags & PMF_NO_PREDICTION)) {
        VectorCopy(cl.predicted_velocity, vel);
    } else {
        VectorCopy(cl.frame.ps.pmove.velocity, vel);
    }

    return Q_snprintf(buffer, size, "%.f", VectorLength(vel));
}

static size_t CL_Timer_m(char *buffer, size_t size)
{
    int hour, min, sec;

    sec = cl.time / 1000;
    min = sec / 60; sec %= 60;
    hour = min / 60; min %= 60;

    if (hour) {
        return Q_snprintf(buffer, size, "%i:%i:%02i", hour, min, sec);
    }
    return Q_snprintf(buffer, size, "%i:%02i", min, sec);
}

static size_t CL_DemoPos_m(char *buffer, size_t size)
{
    int sec, min, framenum;

    if (cls.demo.playback)
        framenum = cls.demo.frames_read;
    else if (!MVD_GetDemoStatus(NULL, NULL, &framenum))
        framenum = 0;

    sec = framenum / BASE_FRAMERATE; framenum %= BASE_FRAMERATE;
    min = sec / 60; sec %= 60;

    return Q_snprintf(buffer, size, "%d:%02d.%d", min, sec, framenum);
}

static size_t CL_Fps_m(char *buffer, size_t size)
{
    return Q_snprintf(buffer, size, "%i", C_FPS);
}

static size_t R_Fps_m(char *buffer, size_t size)
{
    return Q_snprintf(buffer, size, "%i", R_FPS);
}

static size_t CL_Mps_m(char *buffer, size_t size)
{
    return Q_snprintf(buffer, size, "%i", C_MPS);
}

static size_t CL_Pps_m(char *buffer, size_t size)
{
    return Q_snprintf(buffer, size, "%i", C_PPS);
}

static size_t CL_Ping_m(char *buffer, size_t size)
{
    return Q_snprintf(buffer, size, "%i", cls.measure.ping);
}

static size_t CL_Lag_m(char *buffer, size_t size)
{
    float f = 0.0f;

    if (cls.netchan.total_received)
        f = (float)cls.netchan.total_dropped / cls.netchan.total_received;

    return Q_snprintf(buffer, size, "%.2f%%", f * 100.0f);
}

static size_t CL_Health_m(char *buffer, size_t size)
{
    return Q_snprintf(buffer, size, "%i", cl.frame.ps.stats[STAT_HEALTH]);
}

static size_t CL_Ammo_m(char *buffer, size_t size)
{
    return Q_snprintf(buffer, size, "%i", cl.frame.ps.stats[STAT_AMMO]);
}

static size_t CL_Armor_m(char *buffer, size_t size)
{
    return Q_snprintf(buffer, size, "%i", cl.frame.ps.stats[STAT_ARMOR]);
}

static size_t CL_WeaponModel_m(char *buffer, size_t size)
{
    int gunidx = cl.frame.ps.gunindex;
    if (gunidx < 0 || gunidx >= cl.csr.max_models)
        return Q_strlcpy(buffer, "", size);
    int i = cl.csr.models + gunidx;
    if (i < 0 || i >= cl.csr.end)
        return Q_strlcpy(buffer, "", size);
    return Q_strlcpy(buffer, cl.configstrings[i], size);
}

static size_t CL_NumEntities_m(char *buffer, size_t size)
{
    return Q_snprintf(buffer, size, "%i", cl.frame.numEntities);
}

static size_t CL_Surface_m(char *buffer, size_t size)
{
    trace_t trace;
    vec3_t end;

    if (cls.state != ca_active)
        return Q_strlcpy(buffer, "", size);

    VectorMA(cl.refdef.vieworg, 8192, cl.v_forward, end);
    CL_Trace(&trace, cl.refdef.vieworg, end, vec3_origin, vec3_origin, NULL, MASK_SOLID | MASK_WATER);
    return Q_snprintf(buffer, size, "%s %#x", trace.surface->name, trace.surface->flags);
}

static size_t CL_Streak_m(char *buffer, size_t size)
{
    const comp_match_stats_t *st = CL_CompMP_GetMatchStats();
    return Q_snprintf(buffer, size, "%i", st ? st->current_streak : 0);
}

static size_t CL_Damage_m(char *buffer, size_t size)
{
    const comp_match_stats_t *st = CL_CompMP_GetMatchStats();
    return Q_snprintf(buffer, size, "%i", st ? st->total_damage : 0);
}

static size_t CL_Ruleset_m(char *buffer, size_t size)
{
    comp_policy_state_t st;
    CompPolicy_ClientGetState(&st);
    return Q_strlcpy(buffer, CompPolicy_RulesetName(st.ruleset), size);
}

/*
===============
CL_WriteConfig

Writes key bindings and archived cvars to config.cfg
===============
*/
static void CL_WriteConfig(void)
{
    const char *cfg_name = Com_GameConfigFile();
    if (!cfg_name || !cfg_name[0])
        cfg_name = COM_CONFIG_CFG;

    ModCfg_WriteConfigAtomic(cfg_name);
}

static void CL_SyncModUserinfo(void)
{
    // Retail Zaero checks Info_ValueForKey(userinfo, "gl_polyblend") to detect
    // clients disabling screen-flash blends (Flash Grenades / Visor effects).
    // Keep CVAR_USERINFO synced strictly in client code (never in renderer code).
    const bool zaero_active = Com_GameIsQ2() && fs_game && Q2Exp_IsClassicZaeroMod(fs_game->string);
    cvar_t *polyblend = Cvar_FindVar("gl_polyblend");

    if (zaero_active) {
        if (!polyblend) {
            polyblend = Cvar_Get("gl_polyblend", "1", CVAR_USERINFO);
            CL_UpdateUserinfo(polyblend, FROM_CODE);
        } else if (!(polyblend->flags & CVAR_USERINFO)) {
            polyblend->flags |= CVAR_USERINFO;
            cvar_modified |= CVAR_USERINFO;
            CL_UpdateUserinfo(polyblend, FROM_CODE);
        }
    } else if (polyblend && (polyblend->flags & CVAR_USERINFO)) {
        polyblend->flags &= ~CVAR_USERINFO;
        cvar_modified |= CVAR_USERINFO;
        CL_UpdateUserinfo(polyblend, FROM_CODE);
    }
}

/*
====================
CL_RestartFilesystem

Flush caches and restart the VFS.
====================
*/
void CL_RestartFilesystem(bool total)
{
    int cls_state;

    if (!cl_running->integer) {
        FS_Restart(total);
        return;
    }

    Com_DPrintf("%s(%d)\n", __func__, total);

    // temporary switch to loading state
    cls_state = cls.state;
    if (cls.state >= ca_precached) {
        cls.state = ca_loading;
    }

    if (!Com_GameIsUfoAI()) {
        Con_Popup(false);
    }

    UI_Shutdown();

    S_StopAllSounds();
    S_FreeAllSounds();
    OGG_Stop();

    // write current config before changing game directory
    CL_WriteConfig();

    // Release stale client-game DLL when disconnected (e.g. during mod switching)
    // so the next connect/map loads the active mod's cgame module cleanly.
    if (cls_state == ca_disconnected) {
        CG_Unload();
    }

    if (cls.ref_initialized) {
        if (Com_GameIsUfoAI()) {
            UFOAI_OnRendererRestart(true);
        }
        R_Shutdown(false);

        FS_Restart(total);

        R_Init(false);

        SCR_RegisterMedia();
        Con_RegisterMedia();
        UI_Init();
        if (Com_GameIsUfoAI()) {
            UFOAI_OnVideoModeChanged(r_config.width, r_config.height);
            UFOAI_OnRendererRestart(false);
        }
    } else {
        FS_Restart(total);
    }

    // Reload music track index BEFORE OGG_Play() / CL_PrepRefresh() so newly
    // mounted mods/expansions resolve their own music directories immediately.
    OGG_LoadTrackList();

    if (cls_state == ca_disconnected) {
        UI_OpenMenu(UIMENU_DEFAULT);
        OGG_Play();
    } else if (cls_state >= ca_loading && cls_state <= ca_active) {
        if (Com_GameUsesQ1Runtime()) {
            Q1_CL_RegisterMedia();
        } else {
            CL_LoadState(LOAD_MAP);
            CL_PrepRefresh();
            CL_LoadState(LOAD_SOUNDS);
            CL_RegisterSounds();
            CL_LoadState(LOAD_NONE);
        }
    } else if (cls_state == ca_cinematic) {
        SCR_ReloadCinematic();
    }

    CL_SyncModUserinfo();
    CL_LoadDownloadIgnores();
    CL_LoadStuffTextWhiteList();

    // switch back to original state
    cls.state = cls_state;

    Con_Close(false);

    CL_UpdateFrameTimes();

    cvar_modified &= ~CVAR_FILES;
}

void CL_RestartRefresh(bool total)
{
    int cls_state;

    if (!cls.ref_initialized) {
        return;
    }

    // temporary switch to loading state
    cls_state = cls.state;
    if (cls.state >= ca_precached) {
        cls.state = ca_loading;
    }

    if (!Com_GameIsUfoAI()) {
        Con_Popup(false);
    }

    S_StopAllSounds();

    if (Com_GameIsUfoAI()) {
        UFOAI_OnRendererRestart(true);
    }

    if (total) {
        IN_Shutdown();
        CL_ShutdownRefresh();
        CL_InitRefresh();
        IN_Init();
    } else {
        UI_Shutdown();
        R_Shutdown(false);
        R_Init(false);
        SCR_RegisterMedia();
        Con_RegisterMedia();
        UI_Init();
    }

    if (Com_GameIsUfoAI()) {
        UFOAI_OnVideoModeChanged(r_config.width, r_config.height);
        UFOAI_OnRendererRestart(false);
        cls.state = cls_state;
        Con_Close(true);
        CL_UpdateFrameTimes();
        cvar_modified &= ~CVAR_FILES;
        return;
    }

    if (Com_GameUsesQ1Runtime()) {
        Q1_CL_RegisterMedia();
    }

    if (cls_state == ca_disconnected) {
        UI_OpenMenu(UIMENU_DEFAULT);
        OGG_Play();
    } else if (cls_state >= ca_loading && cls_state <= ca_active) {
        if (!Com_GameUsesQ1Runtime()) {
            CL_LoadState(LOAD_MAP);
            CL_PrepRefresh();
            CL_LoadState(LOAD_NONE);
        }
    } else if (cls_state == ca_cinematic) {
        SCR_ReloadCinematic();
    }

    // switch back to original state
    cls.state = cls_state;

    Con_Close(false);

    CL_UpdateFrameTimes();

    cvar_modified &= ~CVAR_FILES;
}

/*
====================
CL_ReloadRefresh

Flush caches and reload all models and textures.
====================
*/
static void CL_ReloadRefresh_f(void)
{
    CL_RestartRefresh(false);
}

/*
====================
CL_RestartRefresh

Perform complete restart of the renderer subsystem.
====================
*/
static void CL_RestartRefresh_f(void)
{
    static bool warned;

    if (!Q_stricmp(Cmd_Argv(1), "fast") || !Q_stricmp(Cmd_Argv(1), "keep_window")) {
        if (VID_TryFastRestart())
            return;
        Com_Printf("vid_restart fast: full video restart required for pending renderer/context changes.\n");
        CL_RestartRefresh(true);
        return;
    }

    if (!cl_allow_vid_restart->integer && strcmp(Cmd_Argv(1), "force")) {
        if (Cmd_From() == FROM_STUFFTEXT)
            return;

        Com_Printf("Manual `vid_restart' command ignored.\n");
        if (warned)
            return;

        Com_Printf("Video settings are automatically applied by " PRODUCT ", thus manual "
                   "`vid_restart' is never needed. Use `vid_restart fast' to reuse the window "
                   "for display/mode changes, `vid_restart force' for a full restart, or set "
                   "`cl_allow_vid_restart' to 1 to restore old behavior.\n");
        warned = true;
        return;
    }
    CL_RestartRefresh(true);
}

static bool allow_stufftext(const char *text)
{
    string_entry_t *entry;

    if (cl_ignore_stufftext->integer <= 0)
        return true;

    for (entry = cls.stufftextwhitelist; entry; entry = entry->next)
        if (Com_WildCmp(entry->string, text))
            return true;

    if (cl_ignore_stufftext->integer >= 2)
        Com_WPrintf("Ignored stufftext: %s\n", text);

    return false;
}

// execute string in server command buffer
static void exec_server_string(cmdbuf_t *buf, const char *text)
{
    char *s;

    Cmd_TokenizeString(text, true);

    // execute the command line
    if (!Cmd_Argc()) {
        return;        // no tokens
    }

    Com_DPrintf("stufftext: %s\n", Com_MakePrintable(text));

    s = Cmd_Argv(0);

    // handle private client commands
    if (!strcmp(s, "changing")) {
        CL_Changing_f();
        return;
    }
    if (!strcmp(s, "precache")) {
        CL_Precache_f();
        return;
    }

    // forbid nearly every command from demos
    if (cls.demo.playback && !cls.demo.compat) {
        if (strcmp(s, "play")) {
            return;
        }
    }

    // handle commands that are always allowed
    if (!strcmp(s, "reconnect")) {
        CL_Reconnect_f();
        return;
    }
    if (!strcmp(s, "cmd") && !cls.stufftextwhitelist) {
        CL_ForwardToServer_f();
        return;
    }

    // optional whitelist filtering
    if (!allow_stufftext(text)) {
        return;
    }

    // execute regular commands
    Cmd_ExecuteCommand(buf);
}

static cvar_t *r_gunfov_alias;
static bool cl_gunfov_syncing;

static void cl_gunfov_changed(cvar_t *self)
{
    if (cl_gunfov_syncing || !self || !cl_gunfov || !r_gunfov_alias)
        return;
    cl_gunfov_syncing = true;
    cvar_t *other = (self == cl_gunfov) ? r_gunfov_alias : cl_gunfov;
    if (strcmp(other->string, self->string) != 0)
        Cvar_SetByVar(other, self->string, FROM_CODE);
    cl_gunfov_syncing = false;
}

static void cl_gun_changed(cvar_t *self)
{
    CL_UpdateGunSetting();
}

static void info_hand_changed(cvar_t *self)
{
    CL_UpdateGunSetting();
}

static void cl_gibs_changed(cvar_t *self)
{
    CL_UpdateGibSetting();
}

static void cl_footsteps_changed(cvar_t *self)
{
    CL_UpdateFootstepsSetting();
}

static void cl_predict_changed(cvar_t *self)
{
    CL_UpdatePredictSetting();
}

#if USE_FPS
static void cl_updaterate_changed(cvar_t *self)
{
    CL_UpdateRateSetting();
}
#endif

static void cl_flares_changed(cvar_t *self)
{
    CL_UpdateFlaresSetting();
}

static void cl_sync_changed(cvar_t *self)
{
    CL_UpdateFrameTimes();
}

// allow downloads to be permanently disabled as a
// protection measure from malicious (or just stupid) servers
// that force downloads by stuffing commands
static void cl_allow_download_changed(cvar_t *self)
{
    if (self->integer == -1) {
        self->flags |= CVAR_ROM;
    }
}

// ugly hack for compatibility
static void cl_chat_sound_changed(cvar_t *self)
{
    if (!*self->string)
        self->integer = 0;
    else if (!Q_stricmp(self->string, "misc/talk.wav"))
        self->integer = 1;
    else if (!Q_stricmp(self->string, "misc/talk1.wav"))
        self->integer = 2;
    else if (!self->integer && !COM_IsUint(self->string))
        self->integer = 1;
}

void cl_timeout_changed(cvar_t *self)
{
    self->integer = 1000 * Cvar_ClampValue(self, 0, 24 * 24 * 60 * 60);
}

static void CL_ModSwitch_f(void)
{
    char target_buf[MAX_QPATH] = { 0 };
    char map_buf[MAX_QPATH] = { 0 };
    char reason[256];

    if (Cmd_Argc() < 2) {
        Com_Printf("Usage: %s <mod|base> [map]\n", Cmd_Argv(0));
        Com_Printf("Current profile: %s  base: %s  active mod: %s\n",
                   Com_ActiveGameProfile() ? Com_ActiveGameProfile()->key : "unknown",
                   FS_BaseGame(),
                   (fs_game && fs_game->string[0]) ? fs_game->string : "(base)");
        return;
    }

    // Copy Cmd_Argv strings locally before FS_Restart/config execution overwrites cmd_argv[].
    Q_strlcpy(target_buf, Cmd_Argv(1), sizeof(target_buf));
    if (!Q_stricmp(target_buf, "base") || !Q_stricmp(target_buf, "none") || !Q_stricmp(target_buf, FS_BaseGame())) {
        target_buf[0] = '\0';
    }

    if (!FS_ValidateModDirectory(target_buf, reason, sizeof(reason))) {
        Com_WPrintf("Cannot switch to mod '%s': %s\n", target_buf, reason[0] ? reason : "invalid mod");
        return;
    }

    if (Cmd_Argc() >= 3 && Cmd_Argv(2)[0]) {
        Q_strlcpy(map_buf, Cmd_Argv(2), sizeof(map_buf));
    }

    // Stop active local server and disconnect client cleanly before changing fs_game
    // so CVAR_ROM / CVAR_LATCH are cleared and no old-mod handles remain open.
    if (sv_running && sv_running->integer) {
        SV_Shutdown("Switching mod.\n", ERR_DISCONNECT);
    }
    if (cls.state != ca_disconnected) {
        CL_Disconnect(ERR_DISCONNECT);
    }

    Cvar_FullSet("game", target_buf,
                 Com_GameUsesQ1Runtime() ? (CVAR_SERVERINFO | CVAR_NOARCHIVE)
                                         : (CVAR_LATCH | CVAR_SERVERINFO | CVAR_NOARCHIVE),
                 FROM_CONSOLE);
    Com_Printf("Active mod switched to: %s (profile '%s' unchanged)\n",
               target_buf[0] ? target_buf : FS_BaseGame(),
               Com_ActiveGameProfile() ? Com_ActiveGameProfile()->key : "unknown");

    if (map_buf[0]) {
        Cbuf_InsertText(&cmd_buffer, va("map \"%s\" force\n", map_buf));
    }
}

static void CL_CompPolicy_f(void);

static const cmdreg_t c_client[] = {
    { "cmd", CL_ForwardToServer_f },
    { "mod_switch", CL_ModSwitch_f },
    { "pause", CL_Pause_f },
    { "pingservers", CL_PingServers_f },
    { "skins", CL_Skins_f },
    { "userinfo", CL_Userinfo_f },
    { "snd_restart", CL_RestartSound_f },
    { "play", CL_PlaySound_f, CL_PlaySound_c },
    { "disconnect", CL_Disconnect_f },
    { "connect", CL_Connect_f, CL_Connect_c },
    { "followip", CL_FollowIP_f },
    { "passive", CL_PassiveConnect_f },
    { "reconnect", CL_Reconnect_f },
    { "rcon", CL_Rcon_f, CL_Rcon_c },
    { "serverstatus", CL_ServerStatus_f, CL_ServerStatus_c },
    { "dumpclients", CL_DumpClients_f },
    { "dumpstatusbar", CL_DumpStatusbar_f },
    { "dumplayout", CL_DumpLayout_f },
    { "writeconfig", CL_WriteConfig_f, CL_WriteConfig_c },
    { "comp_policy", CL_CompPolicy_f },
    { "vid_restart", CL_RestartRefresh_f },
    { "r_reload", CL_ReloadRefresh_f },

    //
    // forward to server commands
    //
    // the only thing this does is allow command completion
    // to work -- all unknown commands are automatically
    // forwarded to the server
    { "say", NULL, CL_Say_c },
    { "say_team", NULL, CL_Say_c },

    { "wave" }, { "inven" }, { "kill" }, { "use", NULL, CL_Item_c },
    { "drop", NULL, CL_Item_c }, { "info" }, { "prog" },
    { "give", NULL, CL_Item_c }, { "god" }, { "notarget" }, { "noclip" },
    { "invuse" }, { "invprev" }, { "invnext" }, { "invdrop" },
    { "weapnext" }, { "weapprev" },

    { NULL }
};

static void CL_CompPolicy_f(void)
{
    comp_policy_state_t pstate;
    char summary[256];

    CompPolicy_ClientGetState(&pstate);
    CompPolicy_FormatSummary(&pstate, summary, sizeof(summary));
    Com_Printf("Client competitive policy: %s\n", summary);
}

static void CL_PB2SvExtensions_f(void)
{
    /* Retail Paintball 2 servers advertise optional server extension strings
     * via stufftext "svextensions ..."; accept cleanly without console spam. */
}

static const cmdreg_t c_pb2_client[] = {
    { "svextensions", CL_PB2SvExtensions_f },
    { NULL }
};

static const cmdreg_t c_sof_client[] = {
    { "weaponselect" }, { "weaponbestsafe" }, { "weaponbestunsafe" },
    { "weapondrop" }, { "reload" }, { "+altattack" }, { "-altattack" },
    { "itemuse" }, { "itemnext" }, { "itemprev" },
    { "itemdrop" }, { "objectives" }, { "score" }, { "nvg" }, { "scope" },
    { NULL }
};

static void CL_Q2RE_SyncLobbyPresence(void)
{
    fntech2_online_lobby_info_t info;
    if (Online_GetActiveLobby(&info, NULL, 0u, NULL) != FNTECH2_ONLINE_RESULT_OK) {
        return;
    }
    char conn[FNTECH2_ONLINE_TEXT_CAPACITY];
    conn[0] = '\0';
    if (info.lobby_id[0] && !strpbrk(info.lobby_id, ";\n\r\"")) {
        Q_snprintf(conn, sizeof(conn), "+connect_lobby %s", info.lobby_id);
    } else if (info.direct_address[0] && !strpbrk(info.direct_address, ";\n\r\"")) {
        Q_snprintf(conn, sizeof(conn), "+connect %s", info.direct_address);
    }
    (void)Online_UpdateSessionPresence(
        info.map_name[0] ? info.map_name : NULL,
        info.gametype[0] ? info.gametype : "Multiplayer",
        (int)info.current_players,
        (int)(info.max_players ? info.max_players : 8u),
        conn[0] ? conn : NULL);
}

static void CL_Q2RE_OnlineEventObserver(const fntech2_online_event_t *event, void *user_data)
{
    (void)user_data;
    if (!event || !Com_GameIsQ2RE()) {
        return;
    }
    if (event->type == FNTECH2_ONLINE_EVENT_JOIN_CONNECT_REQUESTED && event->text[0]) {
        if (!strpbrk(event->text, ";\n\r\"")) {
            Cbuf_AddText(&cmd_buffer, va("connect \"%s\"\n", event->text));
        }
    } else if (event->type == FNTECH2_ONLINE_EVENT_JOIN_LOBBY_REQUESTED && event->text[0]) {
        (void)Online_JoinLobbyById(event->text);
    } else if (event->type == FNTECH2_ONLINE_EVENT_LOBBY_JOINED) {
        fntech2_online_status_t ost;
        fntech2_online_lobby_info_t lobby;
        if (Online_GetServiceStatus(&ost) == FNTECH2_ONLINE_RESULT_OK &&
            Online_GetActiveLobby(&lobby, NULL, 0u, NULL) == FNTECH2_ONLINE_RESULT_OK) {
            CL_Q2RE_SyncLobbyPresence();
            if (!ost.is_lobby_host) {
                if (lobby.direct_address[0] && !strpbrk(lobby.direct_address, ";\n\r\"")) {
                    Cbuf_AddText(&cmd_buffer, va("connect \"%s\"\n", lobby.direct_address));
                } else if (lobby.host_peer_id != 0ull && Online_HasRelayTransport()) {
                    Cbuf_AddText(&cmd_buffer, va("connect \"relay:%016" PRIx64 "\"\n", lobby.host_peer_id));
                }
            }
        }
    } else if (event->type == FNTECH2_ONLINE_EVENT_LOBBY_CREATED ||
               event->type == FNTECH2_ONLINE_EVENT_LOBBY_UPDATED) {
        CL_Q2RE_SyncLobbyPresence();
    } else if (event->type == FNTECH2_ONLINE_EVENT_LOBBY_CHAT_MESSAGE && event->text[0]) {
        if (event->detail[0]) {
            Com_Printf("%s: %s\n", event->detail, event->text);
        } else {
            Com_Printf("%s\n", event->text);
        }
    }
}

static void CL_OnlineStatus_f(void)
{
    if (!Online_ProfileSupportsServices()) {
        Com_Printf("Online services are not applicable to this profile.\n");
        return;
    }
    if (!Online_PlatformLoaded() && !Online_ServiceLoaded()) {
        Com_Printf("Online services: offline (direct UDP/LAN multiplayer available).\n");
        return;
    }
    if (Online_PlatformLoaded()) {
        fntech2_platform_status_t pst;
        if (Online_GetPlatformStatus(&pst) == FNTECH2_ONLINE_RESULT_OK) {
            Com_Printf("Platform: %s (logged_on=%u, caps=0x%" PRIx64 ")\n",
                       pst.persona_name[0] ? pst.persona_name : "<unnamed>",
                       (unsigned)pst.logged_on, pst.capabilities);
        }
    }
    if (Online_ServiceLoaded()) {
        fntech2_online_status_t ost;
        if (Online_GetServiceStatus(&ost) == FNTECH2_ONLINE_RESULT_OK) {
            Com_Printf("Crossplay: signed_in=%u crossplay=%u in_lobby=%u host=%u room=%s (caps=0x%" PRIx64 ")\n",
                       (unsigned)ost.signed_in, (unsigned)ost.crossplay_enabled,
                       (unsigned)ost.in_lobby, (unsigned)ost.is_lobby_host,
                       ost.active_room_code[0] ? ost.active_room_code : "-",
                       ost.capabilities);
        }
    }
}

static void CL_OnlineSignIn_f(void)
{
    fntech2_online_result_t rc = Online_SignIn();
    if (rc == FNTECH2_ONLINE_RESULT_OK || rc == FNTECH2_ONLINE_RESULT_PENDING) {
        Com_Printf("Online sign-in requested.\n");
    } else {
        Com_Printf("Online sign-in unavailable.\n");
    }
}

static void CL_OnlineSignOut_f(void)
{
    Online_SignOut();
    Com_Printf("Signed out of online session.\n");
}

static void CL_OnlineLobbyCode_f(void)
{
    if (Cmd_Argc() < 2) {
        Com_Printf("Usage: online_lobby_code <room_code>\n");
        return;
    }
    fntech2_online_result_t rc = Online_JoinLobbyByCode(Cmd_Argv(1));
    if (rc == FNTECH2_ONLINE_RESULT_OK || rc == FNTECH2_ONLINE_RESULT_PENDING) {
        Com_Printf("Joining lobby code %s...\n", Cmd_Argv(1));
    } else {
        Com_Printf("Lobby join by code unavailable.\n");
    }
}

static void CL_OnlineLobbyLeave_f(void)
{
    if (Online_LeaveLobby() == FNTECH2_ONLINE_RESULT_OK) {
        Com_Printf("Left online lobby.\n");
    } else {
        Com_Printf("Not in an active online lobby.\n");
    }
}

static void CL_OnlineLobbyChat_f(void)
{
    const char *msg = Cmd_Args();
    if (!msg || !msg[0]) {
        Com_Printf("Usage: online_lobby_chat <message>\n");
        return;
    }
    if (Online_SendLobbyChat(msg, false) != FNTECH2_ONLINE_RESULT_OK) {
        Com_Printf("Lobby chat unavailable.\n");
    }
}

static void CL_OnlineOverlay_f(void)
{
    const char *dlg = (Cmd_Argc() >= 2) ? Cmd_Argv(1) : "friends";
    if (Online_OpenOverlayDialog(dlg, 0ull) != FNTECH2_ONLINE_RESULT_OK) {
        Com_Printf("Platform overlay unavailable.\n");
    }
}

static void CL_OnlineVoiceDown_f(void)
{
    (void)Online_SetVoiceTransmit(true);
}

static void CL_OnlineVoiceUp_f(void)
{
    (void)Online_SetVoiceTransmit(false);
}

static const cmdreg_t c_online_client[] = {
    { "online_status",      CL_OnlineStatus_f },
    { "online_signin",      CL_OnlineSignIn_f },
    { "online_signout",     CL_OnlineSignOut_f },
    { "online_lobby_code",  CL_OnlineLobbyCode_f },
    { "online_lobby_leave", CL_OnlineLobbyLeave_f },
    { "online_lobby_chat",  CL_OnlineLobbyChat_f },
    { "online_overlay",     CL_OnlineOverlay_f },
    { "+voicerecord",       CL_OnlineVoiceDown_f },
    { "-voicerecord",       CL_OnlineVoiceUp_f },
    { NULL }
};

/*
=================
CL_InitLocal
=================
*/
static void CL_InitLocal(void)
{
    cvar_t *var;
    int i;

    cls.state = ca_disconnected;
    cls.connect_time -= CONNECT_INSTANT;

    CL_RegisterInput();
    CL_InitDemos();
    LOC_Init();
    CL_InitAscii();
    CL_InitEffects();
    CL_EnhancedFX_Init();
    CL_InitTEnts();
    CL_InitDownloads();
    CL_Wheel_Init();
    CL_GTV_Init();
    if (Com_GameIsQ2RE() && (Online_PlatformLoaded() || Online_ServiceLoaded())) {
        Online_AddEventObserver(CL_Q2RE_OnlineEventObserver, NULL);
    }
    Presets_Init();

    if (Com_GameIsUfoAI()) {
        for (const cmdreg_t *reg = c_client; reg->name; reg++) {
            if (!strcmp(reg->name, "vid_restart") ||
                !strcmp(reg->name, "r_reload") ||
                !strcmp(reg->name, "snd_restart") ||
                !strcmp(reg->name, "writeconfig")) {
                cmdreg_t single[2] = { *reg, { NULL } };
                Cmd_Register(single);
            }
        }
    } else if (Com_GameUsesQ1Runtime()) {
        for (const cmdreg_t *reg = c_client; reg->name; reg++) {
            if (!strcmp(reg->name, "pause") || !strcmp(reg->name, "say") ||
                !strcmp(reg->name, "say_team") || !strcmp(reg->name, "kill") ||
                !strcmp(reg->name, "give") || !strcmp(reg->name, "god") ||
                !strcmp(reg->name, "notarget") || !strcmp(reg->name, "noclip")) {
                continue;
            }
            cmdreg_t single[2] = { *reg, { NULL } };
            Cmd_Register(single);
        }
    } else {
        Cmd_Register(c_client);
        if (Com_GameIsPaintball2()) {
            Cmd_Register(c_pb2_client);
        } else if (Com_GameIsSoF()) {
            Cmd_Register(c_sof_client);
        }
    }
    if (Online_ProfileSupportsServices() &&
        (Online_PlatformLoaded() || Online_ServiceLoaded())) {
        Cmd_Register(c_online_client);
    }

    for (i = 0; i < MAX_LOCAL_SERVERS; i++) {
        var = Cvar_Get(va("adr%i", i), "", CVAR_ARCHIVE);
        var->generator = Com_Address_g;
    }
    Cvar_Get("ui_connect_addr", "", CVAR_ARCHIVE);
    cl_anticheat_allow_unverified = Cvar_Get("cl_anticheat_allow_unverified", "0", CVAR_ARCHIVE);

    //
    // register our variables
    //
    cl_gun = Cvar_Get("cl_gun", "1", CVAR_ARCHIVE);
    cl_gun->changed = cl_gun_changed;
    cl_gunalpha = Cvar_Get("cl_gunalpha", "1", CVAR_ARCHIVE);
    cl_gunfov = Cvar_Get("cl_gunfov", Com_GameIsBlendo() ? "0" : "90", CVAR_ARCHIVE);
    cl_gunfov->changed = cl_gunfov_changed;
    r_gunfov_alias = Cvar_Get("r_gunfov", cl_gunfov->string, CVAR_NOARCHIVE);
    r_gunfov_alias->changed = cl_gunfov_changed;
    cl_gun_x = Cvar_Get("cl_gun_x", "0", CVAR_ARCHIVE);
    cl_gun_y = Cvar_Get("cl_gun_y", "0", CVAR_ARCHIVE);
    cl_gun_z = Cvar_Get("cl_gun_z", "0", CVAR_ARCHIVE);
    cl_footsteps = Cvar_Get("cl_footsteps", "1", CVAR_ARCHIVE);
    cl_footsteps->changed = cl_footsteps_changed;
    cl_noskins = Cvar_Get("cl_noskins", "0", CVAR_ARCHIVE);
    cl_noskins->changed = cl_noskins_changed;
    cl_predict = Cvar_Get("cl_predict", "1", CVAR_ARCHIVE);
    cl_predict->changed = cl_predict_changed;
    cl_kickangles = Cvar_Get("cl_kickangles", "1", CVAR_CHEAT);
    cl_warn_on_fps_rounding = Cvar_Get("cl_warn_on_fps_rounding", "1", CVAR_ARCHIVE);
    cl_maxfps = Cvar_Get("cl_maxfps",
                         Com_GameIsQW() ? "77" : (Com_GameIsHexenWorld() ? "72" : "62"),
                         CVAR_ARCHIVE);
    cl_maxfps->changed = cl_sync_changed;
    cl_maxfps_unfocused = Cvar_Get("cl_maxfps_unfocused", "60", CVAR_ARCHIVE);
    cl_maxfps_unfocused->changed = cl_sync_changed;
    cl_async = Cvar_Get("cl_async", "1", CVAR_ARCHIVE);
    cl_async->changed = cl_sync_changed;
    r_maxfps = Cvar_Get("r_maxfps", "0", CVAR_ARCHIVE);
    r_maxfps->changed = cl_sync_changed;
    cl_autopause = Cvar_Get("cl_autopause", "1", CVAR_ARCHIVE);
    cl_pause_on_unfocus = Cvar_Get("cl_pause_on_unfocus", "1", CVAR_ARCHIVE);
    cl_loadpaused = Cvar_Get("cl_loadpaused", "1", CVAR_ARCHIVE);
    Cvar_ClampInteger(cl_loadpaused, 0, 2);
    cl_rollhack = Cvar_Get("cl_rollhack", "1", CVAR_ARCHIVE);
    cl_noglow = Cvar_Get("cl_noglow", "0", CVAR_ARCHIVE);
    cl_nobob = Cvar_Get("cl_nobob", "0", CVAR_ARCHIVE);
    cl_nolerp = Cvar_Get("cl_nolerp", "0", CVAR_ARCHIVE);
    cl_hit_markers = Cvar_Get("cl_hit_markers", "2", CVAR_ARCHIVE);

    // hack for timedemo
    com_timedemo->changed = cl_sync_changed;

    CL_UpdateFrameTimes();

#if USE_DEBUG
    cl_shownet = Cvar_Get("cl_shownet", "0", 0);
    cl_showmiss = Cvar_Get("cl_showmiss", "0", 0);
    cl_showclamp = Cvar_Get("showclamp", "0", 0);
#endif

    cl_timeout = Cvar_Get("cl_timeout", "120", 0);
    cl_timeout->changed = cl_timeout_changed;
    cl_timeout_changed(cl_timeout);

    rcon_address = Cvar_Get("rcon_address", "", CVAR_PRIVATE);
    rcon_address->generator = Com_Address_g;

    cl_thirdperson = Cvar_Get("cl_thirdperson", "0", CVAR_CHEAT);
    cl_thirdperson_angle = Cvar_Get("cl_thirdperson_angle", "0", 0);
    cl_thirdperson_range = Cvar_Get("cl_thirdperson_range", "60", 0);

    cl_disable_particles = Cvar_Get("cl_disable_particles", "0", CVAR_ARCHIVE);
    cl_disable_explosions = Cvar_Get("cl_disable_explosions", "0", CVAR_ARCHIVE);
    cl_dlight_hacks = Cvar_Get("cl_dlight_hacks", "0", CVAR_ARCHIVE);
    cl_smooth_explosions = Cvar_Get("cl_smooth_explosions", "1", CVAR_ARCHIVE);

    cl_gibs = Cvar_Get("cl_gibs", "1", CVAR_ARCHIVE);
    cl_gibs->changed = cl_gibs_changed;

    cl_flares = Cvar_Get("cl_flares", "1", CVAR_ARCHIVE);
    cl_flares->changed = cl_flares_changed;

#if USE_FPS
    cl_updaterate = Cvar_Get("cl_updaterate", "0", CVAR_ARCHIVE);
    cl_updaterate->changed = cl_updaterate_changed;
#endif

    cl_cgame_notify = Cvar_Get("cl_cgame_notify", "1", CVAR_ARCHIVE);
    cl_chat_notify = Cvar_Get("cl_chat_notify", "1", CVAR_ARCHIVE);
    cl_chat_sound = Cvar_Get("cl_chat_sound", "1", CVAR_ARCHIVE);
    cl_chat_sound->changed = cl_chat_sound_changed;
    cl_chat_sound_changed(cl_chat_sound);
    cl_chat_filter = Cvar_Get("cl_chat_filter", "0", CVAR_ARCHIVE);

    cl_disconnectcmd = Cvar_Get("cl_disconnectcmd", "", 0);
    cl_changemapcmd = Cvar_Get("cl_changemapcmd", "", 0);
    cl_beginmapcmd = Cvar_Get("cl_beginmapcmd", "", 0);

    cl_ignore_stufftext = Cvar_Get("cl_ignore_stufftext", "0", CVAR_ARCHIVE);
    cl_allow_vid_restart = Cvar_Get("cl_allow_vid_restart", "0", 0);

    cl_protocol = Cvar_Get("cl_protocol", "0", CVAR_ARCHIVE);

    gender_auto = Cvar_Get("gender_auto", "1", CVAR_ARCHIVE);

    cl_vwep = Cvar_Get("cl_vwep", "1", CVAR_ARCHIVE);
    cl_vwep->changed = cl_vwep_changed;

    allow_download->changed = cl_allow_download_changed;
    cl_allow_download_changed(allow_download);

    //
    // userinfo
    //
    info_password = Cvar_Get("password", "", CVAR_USERINFO);
    info_spectator = Cvar_Get("spectator", "0", CVAR_USERINFO);
    info_name = Cvar_Get("name", "unnamed", CVAR_USERINFO | CVAR_ARCHIVE);
    info_dogtag = Cvar_Get("dogtag", "default", CVAR_USERINFO | CVAR_ARCHIVE);
    info_skin = Cvar_Get("skin",
                         Com_GameIsKingpin() ? "male_thug/001 001 001"
                         : (Com_GameIsPaintball2() ? "male/pb2b" : "male/grunt"),
                         CVAR_USERINFO | CVAR_ARCHIVE);
    if (Com_GameIsPaintball2()) {
        Cvar_Get("build", "48", CVAR_USERINFO | CVAR_SERVERINFO | CVAR_ROM);
    }
    info_rate = Cvar_Get("rate", "25000", CVAR_USERINFO | CVAR_ARCHIVE);
    info_msg = Cvar_Get("msg", "1", CVAR_USERINFO | CVAR_ARCHIVE);
    info_hand = Cvar_Get("hand", Com_GameUsesQ1Runtime() ? "2" : "0", CVAR_USERINFO | CVAR_ARCHIVE);
    info_hand->changed = info_hand_changed;
    info_bobskip = Cvar_Get("bobskip", "0", CVAR_USERINFO | CVAR_ARCHIVE);
    info_fov = Cvar_Get("fov", Com_GameIsGravityBone() ? "80" : "90", CVAR_USERINFO | CVAR_ARCHIVE);
    info_gender = Cvar_Get("gender", "male", CVAR_USERINFO | CVAR_ARCHIVE);
    info_gender->modified_count = 0; // clear this so we know when user sets it manually
    info_uf = Cvar_Get("uf", "", CVAR_USERINFO);


    //
    // macros
    //
    Cmd_AddMacro("cl_mapname", CL_Mapname_m);
    Cmd_AddMacro("cl_server", CL_Server_m);
    Cmd_AddMacro("cl_timer", CL_Timer_m);
    Cmd_AddMacro("cl_demopos", CL_DemoPos_m);
    Cmd_AddMacro("cl_ups", CL_Ups_m);
    Cmd_AddMacro("cl_fps", CL_Fps_m);
    Cmd_AddMacro("r_fps", R_Fps_m);
    Cmd_AddMacro("cl_mps", CL_Mps_m);   // moves per second
    Cmd_AddMacro("cl_pps", CL_Pps_m);   // packets per second
    Cmd_AddMacro("cl_ping", CL_Ping_m);
    Cmd_AddMacro("cl_lag", CL_Lag_m);
    Cmd_AddMacro("cl_health", CL_Health_m);
    Cmd_AddMacro("cl_ammo", CL_Ammo_m);
    Cmd_AddMacro("cl_armor", CL_Armor_m);
    Cmd_AddMacro("cl_weaponmodel", CL_WeaponModel_m);
    Cmd_AddMacro("cl_numentities", CL_NumEntities_m);
    Cmd_AddMacro("cl_surface", CL_Surface_m);
    Cmd_AddMacro("cl_streak", CL_Streak_m);
    Cmd_AddMacro("cl_dmg", CL_Damage_m);
    Cmd_AddMacro("cl_ruleset", CL_Ruleset_m);

    SaveUI_Init();
    Key_ApplyDefaultUtilityBinds();
    if (!FS_IsModActive()) {
        ModCfg_CaptureBaseSnapshot();
    }
}

static const cmdreg_t c_ignores[] = {
    { "ignoretext", CL_IgnoreText_f },
    { "unignoretext", CL_UnIgnoreText_f },
    { "ignorenick", CL_IgnoreNick_f, CL_IgnoreNick_c },
    { "unignorenick", CL_UnIgnoreNick_f, CL_UnIgnoreNick_c },
    { NULL }
};

/*
=================
CL_PreInit

Called before executing configs to register commands such as `bind' or
`ignoretext'.
=================
*/
void CL_PreInit(void)
{
    Key_Init();

    List_Init(&cl_ignore_text);
    List_Init(&cl_ignore_nick);

    Cmd_Register(c_ignores);
}

/*
==================
CL_CheatsOK
==================
*/
bool CL_CheatsOK(void)
{
    // can cheat when disconnected or playing a demo
    if (cls.state < ca_connected || cls.demo.playback)
        return true;

    // can't cheat on remote servers
    if (!sv_running->integer)
        return false;

    // developer option
    if (Cvar_VariableInteger("cheats"))
        return true;

    // single player can cheat
    if (cls.state > ca_connected && cl.maxclients == 1)
        return true;

    // can cheat when playing MVD
    if (MVD_GetDemoStatus(NULL, NULL, NULL))
        return true;

    return false;
}

//============================================================================

/*
==================
CL_Activate
==================
*/
void CL_Activate(active_t active)
{
    if (cls.active != active) {
        Com_DDPrintf("%s: %u\n", __func__, active);
        cls.active = active;
        cls.disable_screen = 0;
        CL_ResetInputState();
        IN_Activate();
        S_Activate();
        CL_CheckForPause();
        CL_UpdateFrameTimes();
        VID_UpdatePowerAndFocusPolicies();
    }
}

static void CL_SetClientTime(void)
{
    int prevtime;

    if (cls.state != ca_active || sv_paused->integer)
        return;

    if (com_timedemo->integer) {
        cl.time = cl.servertime;
        cl.lerpfrac = 1.0f;
#if USE_FPS
        cl.keytime = cl.keyservertime;
        cl.keylerpfrac = 1.0f;
#endif
        return;
    }

    prevtime = cl.servertime - CL_FRAMETIME;
    if (cl.time > cl.servertime) {
        SHOWCLAMP(2, "high clamp %i\n", cl.time - cl.servertime);
        cl.time = cl.servertime;
        cl.lerpfrac = 1.0f;
    } else if (cl.time < prevtime) {
        SHOWCLAMP(2, "low clamp %i\n", prevtime - cl.time);
        cl.time = prevtime;
        cl.lerpfrac = 0;
    } else {
        cl.lerpfrac = (cl.time - prevtime) * CL_1_FRAMETIME;
    }

    SHOWCLAMP(3, "time %d %d, lerpfrac %.3f\n",
              cl.time, cl.servertime, cl.lerpfrac);

#if USE_FPS
    prevtime = cl.keyservertime - BASE_FRAMETIME;
    if (cl.keytime > cl.keyservertime) {
        SHOWCLAMP(2, "high keyclamp %i\n", cl.keytime - cl.keyservertime);
        cl.keytime = cl.keyservertime;
        cl.keylerpfrac = 1.0f;
    } else if (cl.keytime < prevtime) {
        SHOWCLAMP(2, "low keyclamp %i\n", prevtime - cl.keytime);
        cl.keytime = prevtime;
        cl.keylerpfrac = 0;
    } else {
        cl.keylerpfrac = (cl.keytime - prevtime) * BASE_1_FRAMETIME;
    }

    SHOWCLAMP(3, "keytime %d %d keylerpfrac %.3f\n",
              cl.keytime, cl.keyservertime, cl.keylerpfrac);
#endif
}

static void CL_MeasureStats(void)
{
    int i;

    if (com_localTime - cls.measure.time < 1000) {
        return;
    }

    // measure average ping
    if (cls.netchan.protocol) {
        int ack = cls.netchan.incoming_acknowledged;
        int ping = 0;
        int j, k = 0;

        i = ack - 16 + 1;
        if (i < cl.initialSeq) {
            i = cl.initialSeq;
        }
        for (j = i; j <= ack; j++) {
            client_history_t *h = &cl.history[j & CMD_MASK];
            if (h->rcvd > h->sent) {
                ping += h->rcvd - h->sent;
                k++;
            }
        }

        cls.measure.ping = k ? ping / k : 0;
    }

    // measure main/refresh frame counts
    for (i = 0; i < 4; i++) {
        cls.measure.fps[i] = cls.measure.frames[i];
        cls.measure.frames[i] = 0;
    }

    cls.measure.time = com_localTime;
}

#if USE_AUTOREPLY
static void CL_CheckForReply(void)
{
    if (!cl.reply_delta) {
        return;
    }

    if (cls.realtime - cl.reply_time < cl.reply_delta) {
        return;
    }

    CL_ClientCommand(va("say \"%s\"", com_version->string));

    cl.reply_delta = 0;
}
#endif

static void CL_CheckTimeout(void)
{
    if (!cls.netchan.protocol) {
        return;
    }
    if (NET_IsLocalAddress(&cls.netchan.remote_address)) {
        return;
    }

#if USE_ICMP
    if (cls.errorReceived && com_localTime - cls.netchan.last_received > 5000) {
        Com_Error(ERR_DISCONNECT, "Server connection was reset.");
    }
#endif

    if (cl_timeout->integer && com_localTime - cls.netchan.last_received > cl_timeout->integer) {
        // timeoutcount saves debugger
        if (++cl.timeoutcount > 5) {
            Com_Error(ERR_DISCONNECT, "Server connection timed out.");
        }
    } else {
        cl.timeoutcount = 0;
    }
}

/*
=================
CL_CheckForPause

=================
*/
void CL_InvalidateSaveScan(void)
{
    SaveUI_Invalidate();
}

static void CL_SetQ1PausedState(bool paused)
{
    if (!Com_GameUsesQ1Runtime() || !q1_sv.active)
        return;
    q1_sv.paused = paused;
    q1_cl.paused = paused;
    if (q1_svs.clients && q1_svs.clients[0].active) {
        SZ_WriteByte(&q1_svs.clients[0].message, Q1_SVC_SETPAUSE);
        SZ_WriteByte(&q1_svs.clients[0].message, paused ? 1 : 0);
    }
}

void CL_NotifySaveLoadStarting(void)
{
    if (!cl_loadpaused || cl_loadpaused->integer <= 0 || com_timedemo->integer) {
        cl_loadpause_active = false;
        cl_loadpause_waiting_key = false;
        return;
    }

    cl_loadpause_active = true;
    cl_loadpause_waiting_key = false;

    if (Com_GameUsesQ1Runtime() && q1_sv.active) {
        q1_sv.paused = true;
    }
    // For Q2/Q2RE/standalone, keep sv_paused=0 while connecting/precaching so
    // the loopback server delivers the initial active snapshot; CL_CheckForPause()
    // immediately engages cl_paused/sv_paused the instant cls.state == ca_active.
}

void CL_NotifySaveLoadFrameRendered(void)
{
    if (!cl_loadpause_active)
        return;

    int mode = cl_loadpaused ? Cvar_ClampInteger(cl_loadpaused, 0, 2) : 0;
    if (mode <= 1 || Com_HeadlessMode() == 1) {
        cl_loadpause_active = false;
        cl_loadpause_waiting_key = false;
        if (Com_GameUsesQ1Runtime())
            CL_SetQ1PausedState(false);
        else
            CL_CheckForPause();
    } else {
        cl_loadpause_waiting_key = true;
        if (Com_GameUsesQ1Runtime()) {
            CL_SetQ1PausedState(true);
        } else if (!cl_paused->integer || !sv_paused->integer) {
            Cvar_Set("cl_paused", "1");
            Cvar_Set("sv_paused", "1");
        }
    }
}

bool CL_IsLoadPausedWaiting(void)
{
    return cl_loadpause_active && cl_loadpause_waiting_key;
}

bool CL_TryDismissLoadPause(int key, bool down)
{
    if (!cl_loadpause_active || !cl_loadpause_waiting_key)
        return false;
    if (!down)
        return false;

    // Ignore modifier-only keys; Escape and console toggle are handled earlier in Key_Event.
    if (key == K_ALT || key == K_LALT || key == K_RALT ||
        key == K_CTRL || key == K_LCTRL || key == K_RCTRL ||
        key == K_SHIFT || key == K_LSHIFT || key == K_RSHIFT ||
        key == K_LWINKEY || key == K_RWINKEY || key == K_CAPSLOCK ||
        key == K_NUMLOCK || key == K_SCROLLOCK) {
        return false;
    }

    cl_loadpause_active = false;
    cl_loadpause_waiting_key = false;
    if (Com_GameUsesQ1Runtime()) {
        CL_SetQ1PausedState(false);
    } else {
        Cvar_Set("cl_paused", "0");
        CL_CheckForPause();
    }
    return true;
}

void CL_CheckForPause(void)
{
    if (cls.state != ca_active) {
        // Only pause once active so loopback server can finish delivering
        // the initial snapshot during savegame / level load.
        Cvar_Set("cl_paused", "0");
        Cvar_Set("sv_paused", "0");
        return;
    }

    bool unfocus_pause = cl_pause_on_unfocus && cl_pause_on_unfocus->integer &&
                         !Com_IsHeadless() && cls.active != ACT_ACTIVATED &&
                         !com_timedemo->integer;
    bool menu_pause = (cls.key_dest & (KEY_CONSOLE | KEY_MENU)) && cl_autopause->integer;

    if (cl_loadpause_active || menu_pause || unfocus_pause) {
        // only pause in single player
        if (cl_paused->integer == 0) {
            Cvar_Set("cl_paused", "1");
        }
        if (Com_GameUsesQ1Runtime() && q1_sv.active && !q1_sv.paused &&
            (cl_loadpause_active || unfocus_pause)) {
            CL_SetQ1PausedState(true);
        }
    } else if (cl_paused->integer == 1) {
        // only resume after automatic pause
        Cvar_Set("cl_paused", "0");
        if (Com_GameUsesQ1Runtime() && q1_sv.active && q1_sv.paused && !cl_loadpause_active) {
            CL_SetQ1PausedState(false);
        }
    }

    // hack for demo playback pause/unpause
    if (cls.demo.playback) {
        // don't pause when running timedemo!
        if (cl_paused->integer && !com_timedemo->integer) {
            if (!sv_paused->integer) {
                Cvar_Set("sv_paused", "1");
                IN_Activate();
            }
        } else {
            if (sv_paused->integer) {
                Cvar_Set("sv_paused", "0");
                IN_Activate();
            }
        }
    }
}

typedef enum {
    SYNC_TIMEDEMO,
    SYNC_MAXFPS,
    SYNC_SLEEP_10,
    SYNC_SLEEP_60,
    ASYNC_VIDEO,
    ASYNC_FULL
} sync_mode_t;

#if USE_DEBUG
static const char *const sync_names[] = {
    "SYNC_TIMEDEMO",
    "SYNC_MAXFPS",
    "SYNC_SLEEP_10",
    "SYNC_SLEEP_60",
    "ASYNC_VIDEO",
    "ASYNC_FULL"
};
#endif

static int phys_msec, main_msec;
static int phys_extra, main_extra;
static uint64_t ref_usec, main_usec, phys_usec;
static uint64_t ref_extra_usec, main_extra_usec, phys_extra_usec;
static uint64_t cl_frame_delta_usec;
static sync_mode_t sync_mode;

#define MIN_PHYS_HZ 10
#define MAX_PHYS_HZ 125
#define MIN_REF_HZ MIN_PHYS_HZ
#define MAX_REF_HZ 1000

static inline int fps_to_msec(int fps)
{
    return 1000 / fps;
}

static inline uint64_t fps_to_usec(int fps)
{
    if (fps <= 0)
        return 0;
    return (1000000ULL + (uint64_t)(fps / 2)) / (uint64_t)fps;
}

static void warn_on_fps_rounding(const cvar_t *cvar, int msec)
{
    static bool warned = false;
    int real_maxfps;

    if (cl_warn_on_fps_rounding->integer <= 0)
        return;

    if (!msec)
        return;

    real_maxfps = 1000 / msec;
    if (cvar->integer == real_maxfps)
        return;

    Com_WPrintf("%s value `%d' is inexact and will be rounded to `%d'.\n",
                cvar->name, cvar->integer, real_maxfps);
    if (!warned) {
        Com_Printf("(Set `%s' to `0' to disable this warning.)\n",
                   cl_warn_on_fps_rounding->name);
        warned = true;
    }
}

static int fps_to_clamped_msec(cvar_t *cvar, int min, int max, int32_t* modified_count)
{
    int msec;

    if (cvar->integer == 0)
        return fps_to_msec(max);

    msec = fps_to_msec(Cvar_ClampInteger(cvar, min, max));

    if (cvar->modified_count != *modified_count) {
        warn_on_fps_rounding(cvar, msec);
        *modified_count = cvar->modified_count;
    }

    return msec;
}

static uint64_t fps_to_clamped_usec(cvar_t *cvar, int min, int max, int32_t *modified_count)
{
    if (cvar->integer == 0) {
        *modified_count = cvar->modified_count;
        return 0; // uncapped
    }
    int fps = Cvar_ClampInteger(cvar, min, max);
    *modified_count = cvar->modified_count;
    return fps_to_usec(fps);
}

static int32_t cl_maxfps_modified;
static int32_t r_maxfps_modified;

void CL_SetFrameDeltaUsec(uint64_t usec)
{
    cl_frame_delta_usec = usec;
}

uint64_t CL_NextWakeupUsec(void)
{
    if (!cl_running || !cl_running->integer)
        return 10000ULL;

    switch (sync_mode) {
    case SYNC_TIMEDEMO:
        return 0;
    case SYNC_SLEEP_10:
    case SYNC_SLEEP_60:
        return (main_extra_usec < main_usec) ? (main_usec - main_extra_usec) : 0;
    case SYNC_MAXFPS:
        if (cl.sendPacketNow)
            return 0;
        return (main_extra_usec < main_usec) ? (main_usec - main_extra_usec) : 0;
    case ASYNC_VIDEO:
        if (cl.sendPacketNow)
            return 0;
        return (phys_extra_usec < phys_usec) ? (phys_usec - phys_extra_usec) : 0;
    case ASYNC_FULL: {
        if (cl.sendPacketNow)
            return 0;
        uint64_t rem_ref = (ref_usec == 0 || ref_extra_usec >= ref_usec) ? 0 : (ref_usec - ref_extra_usec);
        uint64_t rem_phys = (phys_usec == 0 || phys_extra_usec >= phys_usec) ? 0 : (phys_usec - phys_extra_usec);
        return rem_ref < rem_phys ? rem_ref : rem_phys;
    }
    }
    return 0;
}

/*
==================
CL_UpdateFrameTimes

Called whenever async/fps cvars change, but not every frame
==================
*/
void CL_UpdateFrameTimes(void)
{
    if (!cls.state) {
        return; // not yet fully initialized
    }

    phys_msec = main_msec = 0;
    phys_extra = main_extra = 0;
    ref_usec = main_usec = phys_usec = 0;
    ref_extra_usec = main_extra_usec = phys_extra_usec = 0;
    cls.frametime = 0.0f;

    if (com_timedemo->integer) {
        // timedemo just runs at full speed
        sync_mode = SYNC_TIMEDEMO;
    } else if ((cls.active == ACT_MINIMIZED ||
                VID_ShouldThrottleOccluded(VID_IsWindowOccluded(), false,
                                           cls.active == ACT_ACTIVATED)) &&
               !Com_IsHeadless()) {
        // run at 10 fps if minimized or fully occluded while unfocused
        main_msec = fps_to_msec(10);
        main_usec = fps_to_usec(10);
        sync_mode = SYNC_SLEEP_10;
    } else if (cls.active == ACT_RESTORED || cls.state != ca_active) {
        int cap = VID_ComputeUnfocusedFpsCap(
            cl_maxfps_unfocused ? cl_maxfps_unfocused->integer : 60,
            cls.state == ca_active);
        if (cap > 0) {
            main_msec = fps_to_msec(cap);
            main_usec = fps_to_usec(cap);
            sync_mode = SYNC_SLEEP_60;
        } else if (cl_async->integer > 0) {
            phys_msec = fps_to_clamped_msec(cl_maxfps, MIN_PHYS_HZ, MAX_PHYS_HZ, &cl_maxfps_modified);
            phys_usec = (uint64_t)phys_msec * 1000ULL;
            if (cl_async->integer > 1 && r_config.flags & QVF_VIDEOSYNC) {
                sync_mode = ASYNC_VIDEO;
            } else {
                ref_usec = fps_to_clamped_usec(r_maxfps, MIN_REF_HZ, MAX_REF_HZ, &r_maxfps_modified);
                sync_mode = ASYNC_FULL;
            }
        } else {
            main_msec = fps_to_clamped_msec(cl_maxfps, MIN_PHYS_HZ, MAX_PHYS_HZ, &cl_maxfps_modified);
            main_usec = (uint64_t)main_msec * 1000ULL;
            sync_mode = SYNC_MAXFPS;
        }
    } else if (cl_async->integer > 0) {
        // run physics and refresh separately
        phys_msec = fps_to_clamped_msec(cl_maxfps, MIN_PHYS_HZ, MAX_PHYS_HZ, &cl_maxfps_modified);
        phys_usec = (uint64_t)phys_msec * 1000ULL;
        if (cl_async->integer > 1 && r_config.flags & QVF_VIDEOSYNC) {
            sync_mode = ASYNC_VIDEO;
        } else {
            ref_usec = fps_to_clamped_usec(r_maxfps, MIN_REF_HZ, MAX_REF_HZ, &r_maxfps_modified);
            sync_mode = ASYNC_FULL;
        }
    } else {
        // everything ticks in sync with refresh
        main_msec = fps_to_clamped_msec(cl_maxfps, MIN_PHYS_HZ, MAX_PHYS_HZ, &cl_maxfps_modified);
        main_usec = (uint64_t)main_msec * 1000ULL;
        sync_mode = SYNC_MAXFPS;
    }

    Com_DDPrintf("%s: mode=%s main_msec=%d ref_usec=%llu, phys_msec=%d\n",
                 __func__, sync_names[sync_mode], main_msec,
                 (unsigned long long)ref_usec, phys_msec);
}

void CL_AddHitMarkerEx(int damage)
{
    if (cl.hit_marker_frame != cl.frame.number) {
        cl.hit_marker_frame = cl.frame.number;
        cl.hit_marker_time = cls.realtime;
        cl.hit_marker_count++;

        cvar_t *cv_hs = Cvar_FindVar("cl_hitsound");
        if (cv_hs && cv_hs->integer > 0) {
            CL_CompMP_TriggerHitsound(damage);
        } else if (cl_hit_markers->integer > 1 && cl.sfx_hit_marker) {
            S_StartSound(NULL, listener_entnum, 257, cl.sfx_hit_marker, 1, ATTN_NONE, 0);
        }
    }
}

void CL_AddHitMarker(void)
{
    CL_AddHitMarkerEx(25);
}

static void CL_UpdateHitMarkers(void)
{
    if (cl.game_api != Q2PROTO_GAME_RERELEASE || !cl_hit_markers->integer)
        return;

    if (cgame && cgame->GetHitMarkerDamage) {
        int dmg = cgame->GetHitMarkerDamage(&cl.frame.ps);
        if (dmg > 0)
            CL_AddHitMarkerEx(dmg);
    }
}

/*
==================
CL_Frame

==================
*/
unsigned CL_Frame(unsigned msec)
{
    bool phys_frame = true, ref_frame = true;

    time_after_ref = time_before_ref = 0;

    if (!cl_running->integer) {
        return UINT_MAX;
    }

    uint64_t delta_usec = cl_frame_delta_usec ? cl_frame_delta_usec : ((uint64_t)msec * 1000ULL);
    cl_frame_delta_usec = 0;
    main_extra += msec;
    main_extra_usec += delta_usec;
    cls.realtime += msec;

    CL_ProcessEvents();

    /* Lightweight opt-in local-IPC Discord Rich Presence update (cl_discord_rpc 0 default; #105) */
    {
        static unsigned next_rpc_ms;
        if (cls.realtime >= next_rpc_ms) {
            next_rpc_ms = cls.realtime + 4000u;
            cvar_t *rpc = Cvar_FindVar("cl_discord_rpc");
            if (rpc && rpc->integer) {
                const fntech2_game_profile_t *prof = Com_ActiveGameProfile();
                const char *title = (prof && prof->title) ? prof->title : "fnTech2";
                char details[128];
                if (fs_game && fs_game->string[0] &&
                    (!prof || !prof->base_game || Q_stricmp(fs_game->string, prof->base_game) != 0)) {
                    Q_snprintf(details, sizeof(details), "%s (%s)", title, fs_game->string);
                } else {
                    Q_strlcpy(details, title, sizeof(details));
                }
                if (Com_GameUsesQ1Runtime()) {
                    if (Q1_CL_IsActive() && q1_cl.levelname[0]) {
                        int active_p = 0;
                        for (int i = 0; i < q1_cl.maxclients && i < Q1_MAX_SCOREBOARD; i++) {
                            if (q1_cl.scores[i].name[0]) active_p++;
                        }
                        Online_DiscordSetPresence(details, q1_cl.levelname, active_p, q1_cl.maxclients);
                    } else {
                        Online_DiscordSetPresence(details, "In Menu", 0, 0);
                    }
                } else if (cls.state == ca_active && cl.mapname[0]) {
                    Online_DiscordSetPresence(details, cl.mapname, cl.maxclients > 1 ? 1 : 0, cl.maxclients);
                } else {
                    Online_DiscordSetPresence(details, "In Menu", 0, 0);
                }
            }
        }
    }

    switch (sync_mode) {
    case SYNC_TIMEDEMO:
        // timedemo just runs at full speed
        break;
    case SYNC_SLEEP_10:
        // don't run refresh at all
        ref_frame = false;
        // fall through
    case SYNC_SLEEP_60:
        // run at limited fps if not active
        if (main_extra_usec < main_usec) {
            return (unsigned)((main_usec - main_extra_usec) / 1000ULL);
        }
        break;
    case ASYNC_VIDEO:
    case ASYNC_FULL:
        // run physics and refresh separately
        phys_extra += main_extra;
        phys_extra_usec += delta_usec;

        if (phys_extra < phys_msec) {
            phys_frame = false;
        } else if (phys_extra > phys_msec * 4) {
            phys_extra = phys_msec;
            phys_extra_usec = phys_usec;
        }

        if (sync_mode == ASYNC_VIDEO) {
            ref_frame = R_VideoSync();
        } else if (ref_usec > 0) {
            ref_extra_usec += delta_usec;
            if (ref_extra_usec < ref_usec) {
                ref_frame = false;
            } else if (ref_extra_usec > ref_usec * 4ULL) {
                ref_extra_usec = ref_usec;
            }
        }
        break;
    case SYNC_MAXFPS:
        // everything ticks in sync with refresh
        if (main_extra_usec < main_usec) {
            if (!cl.sendPacketNow) {
                return (unsigned)((main_usec - main_extra_usec) / 1000ULL);
            }
            ref_frame = false;
        }
        break;
    }

    Com_DDDDPrintf("main_extra=%d ref_frame=%d ref_extra_usec=%llu "
                   "phys_frame=%d phys_extra=%d\n",
                   main_extra, ref_frame, (unsigned long long)ref_extra_usec,
                   phys_frame, phys_extra);

    // decide the simulation time
    cls.frametime += (float)delta_usec * 1e-6f;

    if (cls.frametime > 1.0f / 5)
        cls.frametime = 1.0f / 5;

    if (!sv_paused->integer) {
        cl.time += main_extra;
#if USE_FPS
        cl.keytime += main_extra;
#endif
    }

    if (Com_GameIsUfoAI()) {
        if (ref_frame) {
            Cbuf_Frame(&cmd_buffer);
            Cbuf_Frame(&cl_cmdbuf);
            Con_RunConsole();
            if (host_speeds->integer)
                time_before_ref = Sys_Milliseconds();
            SCR_UpdateScreen();
            if (host_speeds->integer)
                time_after_ref = Sys_Milliseconds();
            cls.frametime = 0.0f;
            if (ref_usec > 0) {
                ref_extra_usec = (ref_extra_usec >= ref_usec) ? (ref_extra_usec - ref_usec) : 0;
            }
            R_FRAMES++;
            S_Update();
        }
        C_FRAMES++;
        CL_MeasureStats();
        main_extra = 0;
        main_extra_usec = 0;
        return (unsigned)(CL_NextWakeupUsec() / 1000ULL);
    }

    if (Com_GameUsesQ1Runtime()) {
        // read user intentions
        CL_UpdateCmd(main_extra);

        // finalize pending cmd
        phys_frame |= cl.sendPacketNow;
        if (phys_frame) {
            CL_FinalizeCmd();
            phys_extra -= phys_msec;
            phys_extra_usec = (phys_extra_usec >= phys_usec) ? (phys_extra_usec - phys_usec) : 0;
            M_FRAMES++;
            if (phys_extra < -phys_msec * 4) {
                phys_extra = 0;
                phys_extra_usec = 0;
            }
        }

        Q1_CL_Frame((double)main_extra * 0.001);
        Presets_Frame(Sys_Microseconds() / 1000ULL);
        UI_Frame(main_extra);

        if (ref_frame) {
            Con_RunConsole();
            if (host_speeds->integer)
                time_before_ref = Sys_Milliseconds();
            SCR_UpdateScreen();
            if (host_speeds->integer)
                time_after_ref = Sys_Milliseconds();
            cls.frametime = 0.0f;
            if (ref_usec > 0) {
                ref_extra_usec = (ref_extra_usec >= ref_usec) ? (ref_extra_usec - ref_usec) : 0;
            }
            R_FRAMES++;
            S_Update();
        }

        C_FRAMES++;
        CL_MeasureStats();
        main_extra = 0;
        main_extra_usec = 0;
        return (unsigned)(CL_NextWakeupUsec() / 1000ULL);
    }

    // read next demo frame
    CL_DemoFrame();

    // calculate local time
    CL_SetClientTime();

#if USE_AUTOREPLY
    // check for version reply
    CL_CheckForReply();
#endif

    // resend a connection request if necessary
    CL_CheckForResend();

    // read user intentions
    CL_UpdateCmd(main_extra);

    // finalize pending cmd
    phys_frame |= cl.sendPacketNow;
    if (phys_frame) {
        CL_FinalizeCmd();
        phys_extra -= phys_msec;
        phys_extra_usec = (phys_extra_usec >= phys_usec) ? (phys_extra_usec - phys_usec) : 0;
        M_FRAMES++;

        // don't let the time go too far off
        // this can happen due to cl.sendPacketNow
        if (phys_extra < -phys_msec * 4) {
            phys_extra = 0;
            phys_extra_usec = 0;
        }
    }

    // send pending cmds
    CL_SendCmd();

    // predict all unacknowledged movements
    CL_PredictMovement();

    // update weapon wheel stuff
    CL_Wheel_Update();

    SCR_RunCinematic();

    // Update hit marker status from cgame
    CL_UpdateHitMarkers();

    CL_CompMP_Frame((float)main_extra * 0.001f);

    Presets_Frame(Sys_Microseconds() / 1000ULL);
    UI_Frame(main_extra);

    if (ref_frame) {
        Con_RunConsole();

        // update the screen
        if (host_speeds->integer)
            time_before_ref = Sys_Milliseconds();

        SCR_UpdateScreen();

        if (host_speeds->integer)
            time_after_ref = Sys_Milliseconds();

        cls.frametime = 0.0f;

        if (ref_usec > 0) {
            ref_extra_usec = (ref_extra_usec >= ref_usec) ? (ref_extra_usec - ref_usec) : 0;
        }
        R_FRAMES++;

        // update audio after the 3D view was drawn
        S_Update();
    } else if (sync_mode == SYNC_SLEEP_10) {
        // force audio and effects update if not rendering
        CL_CalcViewValues();
        S_Update();
    }

    // check connection timeout
    CL_CheckTimeout();

    C_FRAMES++;

    CL_MeasureStats();

    main_extra = 0;
    main_extra_usec = 0;
    return (unsigned)(CL_NextWakeupUsec() / 1000ULL);
}

/*
============
CL_ProcessEvents
============
*/
bool CL_ProcessEvents(void)
{
    if (!cl_running->integer) {
        return false;
    }

    CL_RunRefresh();

    IN_Frame();

    if (!Com_GameUsesQ1Runtime() && !Com_GameIsUfoAI()) {
        NET_GetPackets(NS_CLIENT, CL_PacketEvent);
    }

    // process console and stuffed commands
    Cbuf_Execute(&cmd_buffer);
    Cbuf_Execute(&cl_cmdbuf);

    if (!Com_GameUsesQ1Runtime() && !Com_GameIsUfoAI()) {
        HTTP_RunDownloads();

        CL_GTV_Run();
    }

    return cl.sendPacketNow;
}

//============================================================================

void CL_Q1_SyncState(bool active, bool demo_playback, int client_num)
{
    connstate_t next_state = active ? ca_active : ca_disconnected;
    bool state_changed = (cls.state != next_state);
    cls.state = next_state;
    cls.demo.playback = demo_playback;
    if (client_num >= 0) {
        cl.frame.clientNum = client_num;
    }
    if (!active) {
        cl.frame.ps.rdflags &= ~RDF_UNDERWATER;
        cl.predicted_rdflags &= ~RDF_UNDERWATER;
    }
    if (state_changed) {
        if (active) {
            Con_Close(true);
        }
        CL_UpdateFrameTimes();
    }
}

void CL_Q1_SetUnderwater(bool underwater)
{
    if (underwater) {
        cl.frame.ps.rdflags |= RDF_UNDERWATER;
        cl.predicted_rdflags |= RDF_UNDERWATER;
    } else {
        cl.frame.ps.rdflags &= ~RDF_UNDERWATER;
        cl.predicted_rdflags &= ~RDF_UNDERWATER;
    }
}

/*
====================
CL_Client_Timings_stat
====================
*/
static void CL_Client_Timings_stat(void)
{
    SCR_StatKeyValueu("realtime", cls.realtime);
    SCR_StatKeyValueu("com_localTime", com_localTime);
    SCR_StatKeyValueu("com_localTime2", com_localTime2);
    SCR_StatKeyValueu("time", cl.time);
    SCR_StatKeyValueu("servertime", cl.servertime);
    SCR_StatKeyValuef("frametime", cls.frametime);
}

/*
====================
CL_Client_Timings_stat
====================
*/
static void CL_Client_Prediction_stat(void)
{
    SCR_StatKeyValuev("error", cl.prediction_error);
}

/*
====================
CL_Init
====================
*/
void CL_Init(void)
{
    if (dedicated->integer) {
        return; // nothing running on the client
    }

    if (cl_running->integer) {
        return;
    }

    // all archived variables will now be loaded

    // start with full screen console
    cls.key_dest = KEY_CONSOLE;

    CL_InitLocal();
    S_PreopenAudioAsync();
    CL_InitRefresh();
    CL_SyncModUserinfo();

    OGG_Init();
    S_Init();   // sound must be initialized after window is created

    IN_Init();
    CL_CompMP_Init();
    MumbleLink_Init();

    if (Com_GameUsesQ1Runtime()) {
        Q1_CL_Init();
    } else if (Com_GameIsHeretic2()) {
        H2_CL_Init();
    }

#if USE_ZLIB
    Q_assert(inflateInit2(&cls.z, -MAX_WBITS) == Z_OK);
#endif

    SCR_InitCinematics();

    CL_LoadDownloadIgnores();
    CL_LoadStuffTextWhiteList();

    HTTP_Init();

    if (!Com_GameIsUfoAI()) {
        UI_OpenMenu(UIMENU_DEFAULT);

        Con_PostInit();
        Con_RunConsole();
    } else {
        cls.key_dest = KEY_GAME;
        Con_PostInit();
        Con_Close(true);
    }

    cl_cmdbuf.from = FROM_STUFFTEXT;
    cl_cmdbuf.text = cl_cmdbuf_text;
    cl_cmdbuf.maxsize = sizeof(cl_cmdbuf_text);
    cl_cmdbuf.exec = exec_server_string;
    
    SCR_RegisterStat("client.timings", CL_Client_Timings_stat);
    SCR_RegisterStat("client.prediction", CL_Client_Prediction_stat);

    Cvar_Set("cl_running", "1");
}

/*
===============
CL_Shutdown

FIXME: this is a callback from Com_Quit and Com_Error.  It would be better
to run quit through here before the final handoff to the sys code.
===============
*/
void CL_Shutdown(void)
{
    static bool isdown = false;

    if (isdown) {
        Com_Printf("CL_Shutdown: recursive shutdown\n");
        return;
    }
    isdown = true;

    if (!cl_running || !cl_running->integer) {
        S_CancelAudioPreopen();
        isdown = false;
        return;
    }

    CL_GTV_Shutdown();
    if (Com_GameIsQ2RE()) {
        Online_RemoveEventObserver(CL_Q2RE_OnlineEventObserver, NULL);
    }

    if (Com_GameIsUfoAI()) {
        UFOAI_Shutdown();
    } else if (Com_GameUsesQ1Runtime()) {
        Q1_CL_Shutdown();
    } else {
        if (Com_GameIsHeretic2()) {
            H2_CL_Shutdown();
        }
        CL_Disconnect(ERR_FATAL);
    }

#if USE_ZLIB
    Q2PROTO_deflate_args_destroy(&cls.demo.q2proto_deflate);
    Z_Freep(&cls.demo.z_buffer);
#endif

    HTTP_Shutdown();
    MumbleLink_Shutdown();
    CL_CompMP_Shutdown();
    S_Shutdown();
    OGG_Shutdown();
    IN_Shutdown();
    Con_Shutdown();
    Presets_Shutdown();
    SaveUI_Shutdown();
    CL_EnhancedFX_Shutdown();
    CL_ShutdownRefresh();
    CL_WriteConfig();
    ModCfg_Shutdown();
    CG_Unload();
    
    SCR_UnregisterStat("client.timings");
    SCR_UnregisterStat("client.prediction");

    memset(&cls, 0, sizeof(cls));

    Cvar_Set("cl_running", "0");

    isdown = false;
}

uint32_t CL_RefRegistrationEpoch(void)
{
    return cls.ref_registration_epoch;
}

int CL_GetLayoutFlags(const player_state_t *ps)
{
    if (!ps)
        return 0;
    if (Com_GameIsSiN())
        return ps->stats[SIN_STAT_LAYOUTS];
    if (Com_GameIsHeretic2() || Com_GameIsAnachronox())
        return 0;
    return ps->stats[STAT_LAYOUTS];
}
