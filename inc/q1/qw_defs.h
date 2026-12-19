/*
===========================================================================
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

#pragma once

#include "q1/q1_defs.h"
#include "q1/q1_bsp.h"
#include "q1/q1_progs.h"
#include "common/sizebuf.h"

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * QuakeWorld Protocol 28 constants & limits
 * ========================================================================= */

#define QW_PROTOCOL_VERSION         28
#define QW_PROTOCOL_VERSION_FTE1    (('F'<<0) + ('T'<<8) + ('E'<<16) + ('X'<<24))
#define QW_PROTOCOL_VERSION_FTE2    (('F'<<0) + ('T'<<8) + ('E'<<16) + ('2'<<24))
#define QW_PROTOCOL_VERSION_MVD1    (('M'<<0) + ('V'<<8) + ('D'<<16) + ('1'<<24))
#define QW_PROGHEADER_CRC           54730u
#define QW_CHECK_HASH               0x5157u

#define QW_PORT_MASTER              27000
#define QW_PORT_CLIENT              27001
#define QW_PORT_SERVER              27500

#define QW_MAX_CLIENTS              32
#define QW_MAX_MODELS               256
#define QW_MAX_SOUNDS               256
#define QW_MAX_WIRE_EDICTS          512
#define QW_UPDATE_BACKUP            64
#define QW_UPDATE_MASK              (QW_UPDATE_BACKUP - 1)
#define QW_MAX_PACKET_ENTITIES      64
#define QW_MAX_MSGLEN               1450
#define QW_MAX_DATAGRAM             1450
#define QW_PACKET_HEADER            8
#define QW_MAX_INFO_STRING          196
#define QW_MAX_SERVERINFO_STRING    512
#define QW_MAX_LOCALINFO_STRING     32768
#define QW_MAX_INFO_KEY             64
#define QW_MAX_SCOREBOARDNAME       32
#define QW_MAX_NAILS                255
#define QW_MAX_PHYSENTS             64

/* Out-of-band (connectionless) tags following 4x 0xFF header */
#define QW_S2C_CHALLENGE            'c'
#define QW_S2C_CONNECTION           'j'
#define QW_A2A_PING                 'k'
#define QW_A2A_ACK                  'l'
#define QW_A2A_NACK                 'm'
#define QW_A2A_ECHO                 'e'
#define QW_A2C_PRINT                'n'
#define QW_S2M_HEARTBEAT            'a'
#define QW_A2C_CLIENT_COMMAND       'B'
#define QW_S2M_SHUTDOWN             'C'

/* Server -> Client message opcodes (Protocol 28) */
enum {
    QW_SVC_BAD                  = 0,
    QW_SVC_NOP                  = 1,
    QW_SVC_DISCONNECT           = 2,
    QW_SVC_UPDATESTAT           = 3,    /* [byte] index [byte] value */
    QW_SVC_SETVIEW              = 5,    /* [short] entity number */
    QW_SVC_SOUND                = 6,    /* [short] chan/ent/flags ... */
    QW_SVC_PRINT                = 8,    /* [byte] level [string] */
    QW_SVC_STUFFTEXT            = 9,    /* [string] */
    QW_SVC_SETANGLE             = 10,   /* [angle3] */
    QW_SVC_SERVERDATA           = 11,   /* [long] proto [long] spawncount ... */
    QW_SVC_LIGHTSTYLE           = 12,   /* [byte] [string] */
    QW_SVC_UPDATEFRAGS          = 14,   /* [byte] slot [short] frags */
    QW_SVC_STOPSOUND            = 16,   /* [short] chan/ent */
    QW_SVC_DAMAGE               = 19,   /* [byte] armor [byte] blood [coord3] from */
    QW_SVC_SPAWNSTATIC          = 20,
    QW_SVC_SPAWNBASELINE        = 22,
    QW_SVC_TEMP_ENTITY          = 23,
    QW_SVC_SETPAUSE             = 24,   /* [byte] on/off */
    QW_SVC_CENTERPRINT          = 26,   /* [string] */
    QW_SVC_KILLEDMONSTER        = 27,
    QW_SVC_FOUNDSECRET          = 28,
    QW_SVC_SPAWNSTATICSOUND     = 29,   /* [coord3] [byte] samp [byte] vol [byte] atten */
    QW_SVC_INTERMISSION         = 30,   /* [coord3] origin [angle3] angle */
    QW_SVC_FINALE               = 31,   /* [string] text */
    QW_SVC_CDTRACK              = 32,   /* [byte] track */
    QW_SVC_SELLSCREEN           = 33,
    QW_SVC_SMALLKICK            = 34,   /* punchangle = -2 */
    QW_SVC_BIGKICK              = 35,   /* punchangle = -4 */
    QW_SVC_UPDATEPING           = 36,   /* [byte] slot [short] ping */
    QW_SVC_UPDATEENTERTIME      = 37,   /* [byte] slot [float] time */
    QW_SVC_UPDATESTATLONG       = 38,   /* [byte] index [long] value */
    QW_SVC_MUZZLEFLASH          = 39,   /* [short] entity */
    QW_SVC_UPDATEUSERINFO       = 40,   /* [byte] slot [long] uid [string] info */
    QW_SVC_DOWNLOAD             = 41,   /* [short] size [byte] percent [size bytes] */
    QW_SVC_PLAYERINFO           = 42,
    QW_SVC_NAILS                = 43,   /* [byte] num [num * 6 bytes] */
    QW_SVC_CHOKECOUNT           = 44,   /* [byte] choked */
    QW_SVC_MODELLIST            = 45,   /* [byte] first [strings...] "" [byte] next */
    QW_SVC_SOUNDLIST            = 46,   /* [byte] first [strings...] "" [byte] next */
    QW_SVC_PACKETENTITIES       = 47,
    QW_SVC_DELTAPACKETENTITIES  = 48,   /* [byte] delta_from ... */
    QW_SVC_MAXSPEED             = 49,   /* [float] maxspeed */
    QW_SVC_ENTGRAVITY           = 50,   /* [float] gravity */
    QW_SVC_SETINFO              = 51,   /* [byte] slot [string] key [string] value */
    QW_SVC_SERVERINFO           = 52,   /* [string] key [string] value */
    QW_SVC_UPDATEPL             = 53,   /* [byte] slot [byte] pl */
};

/* Client -> Server message opcodes (Protocol 28) */
enum {
    QW_CLC_BAD                  = 0,
    QW_CLC_NOP                  = 1,
    QW_CLC_MOVE                 = 3,    /* [byte] crc [byte] loss [3x delta usercmd] */
    QW_CLC_STRINGCMD            = 4,    /* [string] */
    QW_CLC_DELTA                = 5,    /* [byte] sequence */
    QW_CLC_TMOVE                = 6,    /* [coord3] spectator teleport */
    QW_CLC_UPLOAD               = 7,
};

/* svc_playerinfo flags */
#define QW_PF_MSEC              (1u << 0)
#define QW_PF_COMMAND           (1u << 1)
#define QW_PF_VELOCITY1         (1u << 2)
#define QW_PF_VELOCITY2         (1u << 3)
#define QW_PF_VELOCITY3         (1u << 4)
#define QW_PF_MODEL             (1u << 5)
#define QW_PF_SKINNUM           (1u << 6)
#define QW_PF_EFFECTS           (1u << 7)
#define QW_PF_WEAPONFRAME       (1u << 8)
#define QW_PF_DEAD              (1u << 9)
#define QW_PF_GIB               (1u << 10)
#define QW_PF_NOGRAV            (1u << 11)

/* Delta usercmd bits */
#define QW_CM_ANGLE1            (1u << 0)
#define QW_CM_ANGLE3            (1u << 1)
#define QW_CM_FORWARD           (1u << 2)
#define QW_CM_SIDE              (1u << 3)
#define QW_CM_UP                (1u << 4)
#define QW_CM_BUTTONS           (1u << 5)
#define QW_CM_IMPULSE           (1u << 6)
#define QW_CM_ANGLE2            (1u << 7)

/* Packet-entity delta bits (first 16 bits: 9-bit entnum + 7 flag bits) */
#define QW_U_ORIGIN1            (1u << 9)
#define QW_U_ORIGIN2            (1u << 10)
#define QW_U_ORIGIN3            (1u << 11)
#define QW_U_ANGLE2             (1u << 12)
#define QW_U_FRAME              (1u << 13)
#define QW_U_REMOVE             (1u << 14)
#define QW_U_MOREBITS           (1u << 15)

/* Second flag byte when QW_U_MOREBITS is set */
#define QW_U_ANGLE1             (1u << 0)
#define QW_U_ANGLE3             (1u << 1)
#define QW_U_MODEL              (1u << 2)
#define QW_U_COLORMAP           (1u << 3)
#define QW_U_SKIN               (1u << 4)
#define QW_U_EFFECTS            (1u << 5)
#define QW_U_SOLID              (1u << 6)

/* QW svc_sound header flags */
#define QW_SND_VOLUME           (1u << 15)
#define QW_SND_ATTENUATION      (1u << 14)
#define QW_DEFAULT_SOUND_VOL    255
#define QW_DEFAULT_SOUND_ATTEN  1.0f

/* QW print levels */
enum {
    QW_PRINT_LOW                = 0,
    QW_PRINT_MEDIUM             = 1,
    QW_PRINT_HIGH               = 2,
    QW_PRINT_CHAT               = 3,
};

/* QW temp entity events (note QW TE_GUNSHOT/TE_BLOOD/TE_LIGHTNINGBLOOD differences vs NQ) */
enum {
    QW_TE_SPIKE                 = 0,
    QW_TE_SUPERSPIKE            = 1,
    QW_TE_GUNSHOT               = 2,    /* [byte count] [coord3 pos] */
    QW_TE_EXPLOSION             = 3,    /* [coord3 pos] */
    QW_TE_TAREXPLOSION          = 4,    /* [coord3 pos] */
    QW_TE_LIGHTNING1            = 5,    /* [short ent] [coord3 start] [coord3 end] */
    QW_TE_LIGHTNING2            = 6,    /* [short ent] [coord3 start] [coord3 end] */
    QW_TE_WIZSPIKE              = 7,    /* [coord3 pos] */
    QW_TE_KNIGHTSPIKE           = 8,    /* [coord3 pos] */
    QW_TE_LIGHTNING3            = 9,    /* [short ent] [coord3 start] [coord3 end] */
    QW_TE_LAVASPLASH            = 10,   /* [coord3 pos] */
    QW_TE_TELEPORT              = 11,   /* [coord3 pos] */
    QW_TE_BLOOD                 = 12,   /* [byte count] [coord3 pos] */
    QW_TE_LIGHTNINGBLOOD        = 13,   /* [coord3 pos] */
};

/* QuakeC Write* destination & multicast sets */
#define QW_MSG_MULTICAST        4

enum {
    QW_MULTICAST_ALL            = 0,
    QW_MULTICAST_PHS            = 1,
    QW_MULTICAST_PVS            = 2,
    QW_MULTICAST_ALL_R          = 3,
    QW_MULTICAST_PHS_R          = 4,
    QW_MULTICAST_PVS_R          = 5,
};

/* .qwd and .mvd demo frame types */
enum {
    QW_DEM_CMD                  = 0,
    QW_DEM_READ                 = 1,
    QW_DEM_SET                  = 2,
    QW_DEM_MULTIPLE             = 3,    /* MVD: + uint32 client mask */
    QW_DEM_SINGLE               = 4,    /* MVD: single target (cmd >> 3) */
    QW_DEM_STATS                = 5,    /* MVD: stats update for (cmd >> 3) */
    QW_DEM_ALL                  = 6,    /* MVD: broadcast to all */
    QW_DEM_TYPE_MASK            = 7,
};

/* =========================================================================
 * Core QuakeWorld structs
 * ========================================================================= */

typedef enum {
    QW_NA_NONE     = 0,
    QW_NA_LOOPBACK = 1,
    QW_NA_IP       = 2,
} qw_netadrtype_t;

typedef struct {
    qw_netadrtype_t type;
    byte            ip[4];
    uint16_t        port;   /* network byte order (big-endian) */
} qw_netadr_t;

typedef enum {
    QW_NS_CLIENT = 0,
    QW_NS_SERVER = 1,
} qw_netsrc_t;

typedef struct {
    bool            fatal_error;
    double          last_received;
    double          cleartime;      /* rate control */
    double          rate;           /* seconds per byte */

    int             dropped;        /* packets dropped since last received */
    int             incoming_sequence;
    int             incoming_acknowledged;
    int             incoming_reliable_acknowledged;
    int             incoming_reliable_sequence;

    int             outgoing_sequence;
    int             reliable_sequence;
    int             last_reliable_sequence;

    qw_netsrc_t     sock;
    qw_netadr_t     remote_address;
    int             qport;

    sizebuf_t       message;
    byte            message_buf[QW_MAX_MSGLEN];

    int             reliable_length;
    byte            reliable_buf[QW_MAX_MSGLEN];

    int             good_count;
} qw_netchan_t;

typedef struct {
    byte            msec;
    vec3_t          angles;
    int16_t         forwardmove;
    int16_t         sidemove;
    int16_t         upmove;
    byte            buttons;
    byte            impulse;
} qw_usercmd_t;

typedef struct {
    int             number;
    int             flags;
    vec3_t          origin;
    vec3_t          angles;
    int             modelindex;
    int             frame;
    int             colormap;
    int             skinnum;
    int             effects;
} qw_entity_state_t;

typedef struct {
    int                 num_entities;
    qw_entity_state_t   entities[QW_MAX_PACKET_ENTITIES];
} qw_packet_entities_t;

typedef struct {
    int             messagenum;
    double          state_time;
    qw_usercmd_t    command;
    vec3_t          origin;
    vec3_t          viewangles;
    vec3_t          velocity;
    int             weaponframe;
    int             modelindex;
    int             skinnum;
    int             effects;
    int             flags;
    float           waterjumptime;
    int             onground;
    int             oldbuttons;
} qw_player_state_t;

typedef struct {
    float           gravity;
    float           stopspeed;
    float           maxspeed;
    float           spectatormaxspeed;
    float           accelerate;
    float           airaccelerate;
    float           wateraccelerate;
    float           friction;
    float           waterfriction;
    float           entgravity;
} qw_movevars_t;

typedef struct {
    const bsp_t     *bsp;
    int             submodel;   /* 0 = world, >0 = inline BSP submodel, <0 = bbox */
    vec3_t          origin;
    vec3_t          mins;
    vec3_t          maxs;
    int             info;       /* entity number or player index */
} qw_physent_t;

typedef struct {
    bool            allsolid;
    bool            startsolid;
    bool            inopen;
    bool            inwater;
    float           fraction;
    vec3_t          endpos;
    cplane_t        plane;
    int             ent;        /* index into pmove.physents (-1 if none) */
} qw_pmtrace_t;

typedef struct {
    int             sequence;
    vec3_t          origin;
    vec3_t          angles;
    vec3_t          velocity;
    int             oldbuttons;
    float           waterjumptime;
    bool            dead;
    bool            spectator;
    qw_usercmd_t    cmd;

    int             numphysent;
    qw_physent_t    physents[QW_MAX_PHYSENTS];

    int             numtouch;
    int             touchindex[QW_MAX_PHYSENTS];

    int             onground;
    int             waterlevel;
    int             watertype;
} qw_playermove_t;

/* Scoreboard / player info shared between qw_cl.c and q1_sbar.c */
typedef struct {
    int             userid;
    char            userinfo[QW_MAX_INFO_STRING];
    char            name[QW_MAX_SCOREBOARDNAME];
    char            team[16];
    char            skin[64];
    int             frags;
    int             ping;
    int             pl;
    double          entertime;
    int             topcolor;
    int             bottomcolor;
    bool            spectator;
    qhandle_t       translated_skin;
    int             translated_top;
    int             translated_bottom;
    char            translated_skin_name[64];
} qw_player_info_t;

/* =========================================================================
 * Common wire, info-string, netchan, and UDP/loopback API (qw_common.c)
 * ========================================================================= */

/* Exact QuakeWorld Protocol 28 proxy-protection checksum byte */
byte QW_BlockSequenceCRCByte(const byte *base, int length, int sequence);

/* Bounds-checked backslash-delimited info-string utilities */
const char *QW_Info_ValueForKey(const char *s, const char *key);
void        QW_Info_RemoveKey(char *s, const char *key);
void        QW_Info_RemovePrefixedKeys(char *start, char prefix);
bool        QW_Info_SetValueForStarKey(char *s, const char *key, const char *value, size_t maxsize);
bool        QW_Info_SetValueForKey(char *s, const char *key, const char *value, size_t maxsize);

/* Protocol 28 delta usercmd wire codec */
void QW_MSG_WriteDeltaUsercmd(sizebuf_t *buf, const qw_usercmd_t *from, const qw_usercmd_t *cmd);
void QW_MSG_ReadDeltaUsercmd(sizebuf_t *msg, const qw_usercmd_t *from, qw_usercmd_t *move);

/* Portable 24-byte .qwd usercmd serialization */
void QW_WriteDemoUsercmd(byte out[24], const qw_usercmd_t *cmd);
void QW_ReadDemoUsercmd(const byte in[24], qw_usercmd_t *cmd);

/* Netchan (Protocol 28 reliable/unreliable sequenced framing) */
void QW_Netchan_Init(void);
void QW_Netchan_Setup(qw_netsrc_t sock, qw_netchan_t *chan, const qw_netadr_t *adr, int qport);
bool QW_Netchan_CanPacket(const qw_netchan_t *chan, double curtime);
bool QW_Netchan_CanReliable(const qw_netchan_t *chan, double curtime);
void QW_Netchan_Transmit(qw_netchan_t *chan, int length, const byte *data, double curtime);
bool QW_Netchan_Process(qw_netchan_t *chan, sizebuf_t *msg, double curtime);
void QW_Netchan_OutOfBand(qw_netsrc_t sock, const qw_netadr_t *adr, int length, const byte *data);
void QW_Netchan_OutOfBandPrint(qw_netsrc_t sock, const qw_netadr_t *adr, const char *fmt, ...) q_printf(3, 4);

/* Dual transport (in-process loopback ring + non-blocking IPv4 UDP) */
void QW_NET_Init(void);
void QW_NET_Shutdown(void);
bool QW_NET_Listen(bool enable, int port);
bool QW_NET_IsListening(void);
int  QW_NET_ListenPort(void);
void QW_NET_EnsureClientSocket(void);
void QW_NET_ClearLoopback(void);
bool QW_NET_CompareAdr(const qw_netadr_t *a, const qw_netadr_t *b);
bool QW_NET_CompareBaseAdr(const qw_netadr_t *a, const qw_netadr_t *b);
const char *QW_NET_AdrToString(const qw_netadr_t *a);
const char *QW_NET_BaseAdrToString(const qw_netadr_t *a);
bool QW_NET_StringToAdr(const char *s, qw_netadr_t *a, int default_port);
void QW_NET_SendPacket(qw_netsrc_t sock, int length, const void *data, const qw_netadr_t *to);
bool QW_NET_GetPacket(qw_netsrc_t sock, qw_netadr_t *from, sizebuf_t *msg);

/* MD4 file checksum (for pmodel / emodel userinfo) */
uint32_t QW_ComputeVFSFileChecksum(const char *vfs_path);

/* Serverdata extension header parser (FTEX / FTE2 / MVD1 + base protocol 28) */
bool QW_ParseServerDataProtocol(sizebuf_t *msg, int *out_proto,
                                uint32_t *out_fte1, uint32_t *out_fte2,
                                uint32_t *out_mvd1);

/* Binary QuakeWorld master response parser (\xff\xff\xff\xffd\n + 6-byte IPv4/port tuples) */
typedef struct {
    uint8_t     ip[4];
    uint16_t    port;
} qw_master_server_t;

static inline int QW_SList_ParseMasterReply(const byte *data, size_t len,
                                            qw_master_server_t *out_servers, int max_servers)
{
    if (!data || len < 6u || !out_servers || max_servers <= 0)
        return -1;
    if (data[0] != 0xff || data[1] != 0xff || data[2] != 0xff || data[3] != 0xff ||
        data[4] != 'd' || data[5] != '\n')
        return -1;

    int count = 0;
    for (size_t pos = 6u; pos + 6u <= len && count < max_servers; pos += 6u) {
        uint16_t port = (uint16_t)(((uint16_t)data[pos + 4u] << 8) | (uint16_t)data[pos + 5u]);
        if ((data[pos] == 0 && data[pos + 1u] == 0 && data[pos + 2u] == 0 && data[pos + 3u] == 0) ||
            port == 0) {
            continue;
        }
        memcpy(out_servers[count].ip, data + pos, 4u);
        out_servers[count].port = port;
        count++;
    }
    return count;
}

/* =========================================================================
 * Shared QuakeWorld player movement physics (qw_pmove.c)
 * ========================================================================= */

extern const vec3_t qw_player_mins;
extern const vec3_t qw_player_maxs;

void         QW_Pmove_DefaultMovevars(qw_movevars_t *mv);
int          QW_PM_HullPointContents(const q1_hull_t *hull, int num, const vec3_t p);
int          QW_PM_PointContents(const qw_playermove_t *pm, const vec3_t p);
bool         QW_PM_TestPlayerPosition(const qw_playermove_t *pm, const vec3_t pos);
qw_pmtrace_t QW_PM_PlayerMove(const qw_playermove_t *pm, const vec3_t start, const vec3_t end);
void         QW_PlayerMove(qw_playermove_t *pm, const qw_movevars_t *mv);

/* =========================================================================
 * QuakeWorld QuakeC builtins (qw_pr_cmds.c)
 * ========================================================================= */

extern q1_builtin_t qw_pr_builtins[];
extern const int    qw_pr_numbuiltins;

/* =========================================================================
 * QuakeWorld Server API (qw_sv.c)
 * ========================================================================= */

void     QW_SV_Init(void);
void     QW_SV_Shutdown(bool crash);
unsigned QW_SV_Frame(unsigned msec);
bool     QW_SV_SpawnServer(const char *mapname);
bool     QW_SV_IsActive(void);
void     QW_SV_Listen(bool enable, int port);

/* Server hooks invoked by qw_pr_cmds.c */
void        QW_SV_StartSound(q1_edict_t *entity, int channel, const char *sample,
                             int volume, float attenuation);
void        QW_SV_BroadcastPrint(int level, const char *text);
void        QW_SV_ClientPrint(int slot, int level, const char *text);
void        QW_SV_StuffCmd(int slot, const char *text);
void        QW_SV_CenterPrint(int slot, const char *text);
void        QW_SV_Multicast(const vec3_t origin, int to);
sizebuf_t  *QW_SV_WriteDest(int dest);
void        QW_SV_ChangeLevel(const char *mapname);
void        QW_SV_SetSpawnParms(q1_edict_t *ent);
void        QW_SV_LogFrag(q1_edict_t *killer, q1_edict_t *victim);
const char *QW_SV_InfoKey(q1_edict_t *ent, const char *key);
bool        QW_SV_ClientNoAim(const q1_edict_t *ent);
void        QW_SV_MakeStatic(q1_edict_t *ent);
void        QW_SV_AmbientSound(const vec3_t pos, const char *sample, float vol, float atten);
void        QW_SV_AddBaseline(q1_edict_t *ent);

/* =========================================================================
 * QuakeWorld Client API (qw_cl.c)
 * ========================================================================= */

#if USE_CLIENT
void QW_CL_Init(void);
void QW_CL_Shutdown(void);
void QW_CL_Frame(double frametime);
void QW_CL_Disconnect(void);
void QW_CL_Connect(const char *host);
bool QW_CL_IsConnected(void);
bool QW_CL_IsActive(void);
void QW_CL_ForwardToServer(void);
void QW_CL_Rcon_f(void);
void QW_CL_OnGameChanged(void);
void QW_CL_RegisterMedia(void);

/* Demo recording & playback (.qwd and .mvd) */
void QW_CL_PlayDemo(const char *name, bool timedemo);
void QW_CL_RecordDemo(const char *name);
void QW_CL_StopDemo(void);
void QW_CL_StopPlayback(void);
bool QW_CL_IsDemoPlayback(void);
bool QW_CL_IsDemoRecording(void);
bool QW_CL_GetDemoBarInfo(float *out_progress, bool *out_paused, float *out_speed,
                          double *out_cur_time, double *out_total_time);
void QW_CL_DemoPauseToggle(void);
void QW_CL_DemoAdjustSpeed(bool faster);
void QW_CL_DemoSetSpeed(double speed);
double QW_CL_DemoGetSpeed(void);
bool QW_CL_DemoIsPaused(void);
bool QW_CL_DemoSeek(double target_time);
bool QW_CL_DemoRewind(double delta_seconds);
void QW_CL_DemoStep(int delta_frames);
void QW_CL_DemoSeekPercent(float percent);

/* Scoreboard & skin accessors for q1_sbar.c / q1_cl_main.c */
int  QW_CL_GetMaxPlayers(void);
const qw_player_info_t *QW_CL_GetPlayerInfo(int slot);
const char *QW_CL_GetServerInfoValue(const char *key);
bool QW_CL_IsSpectator(void);
int  QW_CL_GetSpectatorTrack(void);
double QW_CL_GetRealTime(void);
qhandle_t QW_CL_GetPlayerSkinHandle(int slot, int skinnum);
void QW_CL_SyncRenderEntities(void);
#endif

/* =========================================================================
 * Testable packet/demo helpers (exposed for qw_compat_tests.c)
 * ========================================================================= */

bool QW_ParseDemoFrameHeader(const byte *buf, size_t len, bool is_mvd,
                             double *out_time_or_msec, int *out_type,
                             uint32_t *out_mask_or_to, size_t *out_header_bytes);
bool QW_ValidateDownloadPath(const char *rel_path);

#ifdef __cplusplus
}
#endif
