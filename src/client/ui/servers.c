/*
Copyright (C) 2012 Andrey Nazarov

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
#include "client/ui_modern.h"
#include "common/files.h"
#include "common/game_manager.h"
#include "common/net/net.h"
#include "client/video.h"
#include "system/system.h"

/*
=============================================================================

SERVERS MENU

=============================================================================
*/

#define MAX_STATUS_RULES    64
#define MAX_STATUS_SERVERS  1024

#define SLOT_EXTRASIZE  offsetof(serverslot_t, name)

#define COL_NAME    0
#define COL_MOD     1
#define COL_MAP     2
#define COL_PLAYERS 3
#define COL_RTT     4
#define COL_MAX     5

// how many times to (re)ping
#define PING_STAGES     3

typedef struct {
    enum {
        SLOT_IDLE,
        SLOT_PENDING,
        SLOT_ERROR,
        SLOT_VALID
    } status;
    netadr_t    address;
    char        *hostname; // original domain name, only used for favorites
    int         numRules;
    char        *rules[MAX_STATUS_RULES];
    int         numPlayers;
    char        *players[MAX_STATUS_PLAYERS];
    unsigned    timestamp;
    int         maxclients;
    unsigned    ping;
    int         anticheat;
    int         needpass;
    bool        nofake;
    int         protocol;
    bool        profile_compatible;
    bool        is_favorite;
    char        mod[MAX_QPATH];
    char        map[MAX_QPATH];
    char        gametype[24];
    color_t     color;
    char        name[];
} serverslot_t;

typedef struct {
    menuFrameWork_t menu;
    menuList_t      list;
    menuList_t      info;
    menuList_t      players;
    serverslot_t    *all_slots[MAX_STATUS_SERVERS];
    int             num_all;
    void            *names[MAX_STATUS_SERVERS];
    char            *args;
    unsigned        timestamp;
    int             pingstage;
    int             pingindex;
    int             pingtime;
    int             pingextra;
    bool            hide_empty;
    bool            hide_full;
    bool            hide_restricted;
    bool            profile_only;
    int             max_ping;
    char            filter[64];
    bool            filter_active;
    char            direct_addr[64];
    bool            direct_active;
    int             suppress_char;
    char            status_c[160];
    char            status_r[64];
} m_servers_t;

static m_servers_t  m_servers;

static cvar_t   *ui_sortservers;
static cvar_t   *ui_colorservers;
static cvar_t   *ui_pingrate;
static cvar_t   *ui_masters;

static bool IsAddressInAddressBook(const char *addr)
{
    if (!addr || !addr[0])
        return false;
    for (int i = 0; i < MAX_LOCAL_SERVERS; i++) {
        cvar_t *var = Cvar_FindVar(va("adr%i", i));
        if (var && var->string[0] && !Q_stricmp(var->string, addr))
            return true;
    }
    return false;
}

static bool ToggleAddressFavorite(const char *addr)
{
    if (!addr || !addr[0])
        return false;

    int free_slot = -1;
    for (int i = 0; i < MAX_LOCAL_SERVERS; i++) {
        cvar_t *var = Cvar_FindVar(va("adr%i", i));
        if (!var)
            break;
        if (!var->string[0]) {
            if (free_slot < 0)
                free_slot = i;
        } else if (!Q_stricmp(var->string, addr)) {
            Cvar_SetByVar(var, "", FROM_CONSOLE);
            return false;
        }
    }
    if (free_slot >= 0) {
        Cvar_Set(va("adr%i", free_slot), addr);
        return true;
    }
    return false;
}

static void RebuildFilteredList(void);

static void UpdateSelection(void)
{
    serverslot_t *s = NULL;

    if (m_servers.direct_active) {
        Q_snprintf(m_servers.status_c, sizeof(m_servers.status_c),
                   "Direct connect: %s_  | Enter: connect | Esc: cancel",
                   m_servers.direct_addr);
    } else if (m_servers.filter_active) {
        Q_snprintf(m_servers.status_c, sizeof(m_servers.status_c),
                   "Search: %s_  (%d/%d) | Enter: done | Esc: clear",
                   m_servers.filter, m_servers.list.numItems, m_servers.num_all);
    } else if (m_servers.list.numItems) {
        if (m_servers.list.curvalue >= 0) {
            s = m_servers.list.items[m_servers.list.curvalue];
            if (s->status == SLOT_VALID) {
                if (s->anticheat >= 2) {
                    Q_strlcpy(m_servers.status_c,
                              "[AC] Requires legacy r1ch.net anticheat (unsupported by fnTech2)",
                              sizeof(m_servers.status_c));
                } else if (!s->profile_compatible) {
                    Q_snprintf(m_servers.status_c, sizeof(m_servers.status_c),
                               "Protocol %d incompatible with active profile '%s'",
                               s->protocol,
                               Com_ActiveGameProfile() ? Com_ActiveGameProfile()->key : "active");
                } else if (s->needpass >= 1) {
                    Q_strlcpy(m_servers.status_c,
                              "[PW] Password required | Enter:connect F:fav /:search G:direct",
                              sizeof(m_servers.status_c));
                } else {
                    Q_snprintf(m_servers.status_c, sizeof(m_servers.status_c),
                               "%sEnter:join F:fav /:find E:%s U:%s A:%s P:%s G:connect",
                               s->is_favorite ? "[FAV] " : "",
                               m_servers.hide_empty ? "no-empty" : "all",
                               m_servers.hide_full ? "no-full" : "all",
                               m_servers.hide_restricted ? "no-AC" : "all",
                               m_servers.max_ping ? va("<%d", m_servers.max_ping) : "any");
                }
            } else {
                Q_strlcpy(m_servers.status_c,
                          "Space:ping Alt+Space:refresh F:fav /:find G:direct-connect",
                          sizeof(m_servers.status_c));
            }
        } else if (m_servers.pingstage) {
            Q_strlcpy(m_servers.status_c, "Pinging servers; Backspace to abort",
                      sizeof(m_servers.status_c));
        } else {
            Q_strlcpy(m_servers.status_c,
                      "Select server | Alt+Space:refresh /:find E:empty A:no-AC G:connect",
                      sizeof(m_servers.status_c));
        }
    } else {
        if (m_servers.num_all > 0) {
            Q_snprintf(m_servers.status_c, sizeof(m_servers.status_c),
                       "0/%d servers match filters | /:search E/U/A/P:filters G:connect",
                       m_servers.num_all);
        } else {
            Q_strlcpy(m_servers.status_c,
                      "No servers found | Space:refresh | G:direct-connect",
                      sizeof(m_servers.status_c));
        }
    }

    if (s && s->status == SLOT_VALID && s->numRules && uis.width >= 640) {
        m_servers.info.generic.flags &= ~QMF_HIDDEN;
        if (m_servers.info.items != (void **)s->rules || m_servers.info.numItems != s->numRules) {
            m_servers.info.items = (void **)s->rules;
            m_servers.info.numItems = s->numRules;
            m_servers.info.curvalue = -1;
            m_servers.info.prestep = 0;
        }
    } else {
        m_servers.info.generic.flags |= QMF_HIDDEN;
        m_servers.info.items = NULL;
        m_servers.info.numItems = 0;
    }

    if (s && s->status == SLOT_VALID && s->numPlayers) {
        m_servers.players.generic.flags &= ~QMF_HIDDEN;
        if (m_servers.players.items != (void **)s->players || m_servers.players.numItems != s->numPlayers) {
            m_servers.players.items = (void **)s->players;
            m_servers.players.numItems = s->numPlayers;
            m_servers.players.curvalue = -1;
            m_servers.players.prestep = 0;
        }
    } else {
        m_servers.players.generic.flags |= QMF_HIDDEN;
        m_servers.players.items = NULL;
        m_servers.players.numItems = 0;
    }
}

static void UpdateStatus(void)
{
    serverslot_t *slot;
    int i, totalplayers = 0, totalservers = 0;

    for (i = 0; i < m_servers.list.numItems; i++) {
        slot = m_servers.list.items[i];
        if (slot->status == SLOT_VALID) {
            totalservers++;
            totalplayers += slot->numPlayers;
        }
    }

    Q_snprintf(m_servers.status_r, sizeof(m_servers.status_r),
               "%d pl / %d/%d sv", totalplayers, totalservers, m_servers.num_all);
}

// doesn't free hostname!
static void FreeSlot(serverslot_t *slot)
{
    int i;

    for (i = 0; i < slot->numRules; i++)
        Z_Free(slot->rules[i]);
    for (i = 0; i < slot->numPlayers; i++)
        Z_Free(slot->players[i]);
    Z_Free(slot);
}

static serverslot_t *FindSlot(const netadr_t *search, int *index_p)
{
    serverslot_t *slot, *found = NULL;
    int i;

    for (i = 0; i < m_servers.num_all; i++) {
        slot = m_servers.all_slots[i];
        if (!NET_IsEqualBaseAdr(search, &slot->address))
            continue;
        if (search->port && search->port != slot->address.port)
            continue;
        found = slot;
        break;
    }

    if (index_p)
        *index_p = i;
    return found;
}

static color_t ColorForStatus(const serverStatus_t *status, unsigned ping)
{
    if (Q_atoi(Info_ValueForKey(status->infostring, "needpass")) >= 1)
        return uis.color.disabled;

    if (Q_atoi(Info_ValueForKey(status->infostring, "anticheat")) >= 2)
        return uis.color.disabled;

    if (Q_stricmp(Info_ValueForKey(status->infostring, "NoFake"), "ENABLED") == 0)
        return uis.color.disabled;

    if (ping < 30)
        return COLOR_GREEN;

    return COLOR_WHITE;
}

/*
=================
UI_StatusEvent

A server status response has been received, validated and parsed.
=================
*/
void UI_StatusEvent(const serverStatus_t *status)
{
    UI_Modern_StatusEvent(status);

    serverslot_t *slot;
    char *hostname;
    const char *host, *mod, *map, *maxclients;
    unsigned timestamp, ping;
    const char *info = status->infostring;
    char key[MAX_INFO_STRING];
    char value[MAX_INFO_STRING];
    int i;

    // ignore unless menu is up
    if (!m_servers.args) {
        return;
    }

    // see if already added
    serverslot_t *old_slot = FindSlot(&net_from, &i);
    if (!old_slot) {
        // reply to broadcast, create new slot
        if (m_servers.num_all >= MAX_STATUS_SERVERS) {
            return;
        }
        i = m_servers.num_all++;
        hostname = UI_CopyString(NET_AdrToString(&net_from));
        timestamp = m_servers.timestamp;
    } else {
        // defer freeing previous data until after RebuildFilteredList() so
        // m_servers.list.items[] never holds a dangling pointer during rebuild
        hostname = old_slot->hostname;
        timestamp = old_slot->timestamp;
    }

    char host_buf[MAX_INFO_STRING];
    char mod_buf[MAX_QPATH];
    char map_buf[MAX_QPATH];
    char maxc_buf[32];

    host = Info_ValueForKey(info, "hostname");
    if (COM_IsWhite(host)) {
        Q_strlcpy(host_buf, hostname, sizeof(host_buf));
    } else {
        Q_strlcpy(host_buf, host, sizeof(host_buf));
    }

    mod = Info_ValueForKey(info, "game");
    if (COM_IsWhite(mod)) {
        Q_strlcpy(mod_buf, FS_BaseGame(), sizeof(mod_buf));
    } else {
        Q_strlcpy(mod_buf, mod, sizeof(mod_buf));
    }

    map = Info_ValueForKey(info, "mapname");
    if (COM_IsWhite(map)) {
        Q_strlcpy(map_buf, "???", sizeof(map_buf));
    } else {
        Q_strlcpy(map_buf, map, sizeof(map_buf));
    }

    maxclients = Info_ValueForKey(info, "maxclients");
    if (!COM_IsUint(maxclients)) {
        Q_strlcpy(maxc_buf, "?", sizeof(maxc_buf));
    } else {
        Q_strlcpy(maxc_buf, maxclients, sizeof(maxc_buf));
    }

    if (timestamp > com_eventTime)
        timestamp = com_eventTime;

    ping = com_eventTime - timestamp;
    if (ping > 999)
        ping = 999;

    int anticheat = Q_atoi(Info_ValueForKey(info, "anticheat"));
    int needpass = Q_atoi(Info_ValueForKey(info, "needpass"));
    int antilag = Q_atoi(Info_ValueForKey(info, "antilag"));
    bool nofake = Q_stricmp(Info_ValueForKey(info, "NoFake"), "ENABLED") == 0;
    char crule_buf[64];
    Q_strlcpy(crule_buf, Info_ValueForKey(info, "crule"), sizeof(crule_buf));
    int protocol = Q_atoi(Info_ValueForKey(info, "protocol"));
    bool is_fav = IsAddressInAddressBook(hostname) || IsAddressInAddressBook(NET_AdrToString(&net_from));
    bool prof_compat = true;
    if (protocol > 0 && Com_ActiveGameProfile()) {
        prof_compat = Com_GameProfileAllowsProtocol(Com_ActiveGameProfile(), protocol);
    }

    const char *crule_badge = "";
    if (crule_buf[0]) {
        if (!Q_strncasecmp(crule_buf, "strict", 6))
            crule_badge = "[STR] ";
        else if (!Q_strncasecmp(crule_buf, "standard", 8))
            crule_badge = "[STD] ";
        else
            crule_badge = "[COMP] ";
    }

    char display_host[160];
    Q_snprintf(display_host, sizeof(display_host), "%s%s%s%s%s%s",
               is_fav ? "* " : "",
               anticheat >= 2 ? "[AC] " : "",
               needpass >= 1 ? "[PW] " : "",
               antilag > 0 ? "[AL] " : "",
               crule_badge,
               host_buf);

    slot = UI_FormatColumns(SLOT_EXTRASIZE, display_host, mod_buf, map_buf,
                            va("%d/%s", status->numPlayers, maxc_buf),
                            va("%u", ping),
                            NULL);
    slot->status = SLOT_VALID;
    slot->address = net_from;
    slot->hostname = hostname;
    slot->maxclients = COM_IsUint(maxc_buf) ? Q_atoi(maxc_buf) : 0;
    slot->ping = ping;
    slot->anticheat = anticheat;
    slot->needpass = needpass;
    slot->nofake = nofake;
    slot->protocol = protocol;
    slot->profile_compatible = prof_compat;
    slot->is_favorite = is_fav;
    Q_strlcpy(slot->mod, mod_buf, sizeof(slot->mod));
    Q_strlcpy(slot->map, map_buf, sizeof(slot->map));
    const char *gt = Info_ValueForKey(info, "gametype");
    if (gt && gt[0]) {
        Q_strlcpy(slot->gametype, gt, sizeof(slot->gametype));
    } else if (Q_atoi(Info_ValueForKey(info, "coop")) > 0) {
        Q_strlcpy(slot->gametype, "coop", sizeof(slot->gametype));
    } else if (!Q_stricmp(mod_buf, "ctf")) {
        Q_strlcpy(slot->gametype, "ctf", sizeof(slot->gametype));
    } else {
        Q_strlcpy(slot->gametype, "dm", sizeof(slot->gametype));
    }
    slot->color = prof_compat ? ColorForStatus(status, ping) : uis.color.disabled;

    m_servers.all_slots[i] = slot;

    slot->numRules = 0;
    while (slot->numRules < MAX_STATUS_RULES) {
        Info_NextPair(&info, key, value);
        if (!info)
            break;

        if (!key[0])
            strcpy(key, "<MISSING KEY>");

        if (!value[0])
            strcpy(value, "<MISSING VALUE>");

        slot->rules[slot->numRules++] =
            UI_FormatColumns(0, key, value, NULL);
    }

    slot->numPlayers = status->numPlayers;
    for (i = 0; i < status->numPlayers; i++) {
        slot->players[i] =
            UI_FormatColumns(0,
                             va("%d", status->players[i].score),
                             va("%d", status->players[i].ping),
                             status->players[i].name,
                             NULL);
    }

    slot->timestamp = timestamp;

    RebuildFilteredList();
    if (old_slot)
        FreeSlot(old_slot);
}

/*
=================
UI_ErrorEvent

An ICMP destination-unreachable error has been received.
=================
*/
void UI_ErrorEvent(const netadr_t *from)
{
    UI_Modern_ErrorEvent(from);

    serverslot_t *slot;
    netadr_t address;
    char *hostname;
    unsigned timestamp, ping;
    int i;

    // ignore unless menu is up
    if (!m_servers.args)
        return;

    serverslot_t *old_slot = FindSlot(from, &i);
    if (!old_slot)
        return;

    // only mark unreplied slots as invalid
    if (old_slot->status != SLOT_PENDING)
        return;

    address = old_slot->address;
    hostname = old_slot->hostname;
    timestamp = old_slot->timestamp;

    if (timestamp > com_eventTime)
        timestamp = com_eventTime;

    ping = com_eventTime - timestamp;
    if (ping > 999)
        ping = 999;

    slot = UI_FormatColumns(SLOT_EXTRASIZE, hostname,
                            "???", "???", "down", va("%u", ping), NULL);
    slot->status = SLOT_ERROR;
    slot->address = address;
    slot->hostname = hostname;
    slot->color = uis.color.disabled;
    slot->numRules = 0;
    slot->numPlayers = 0;
    slot->ping = ping;
    slot->profile_compatible = true;
    slot->timestamp = timestamp;

    m_servers.all_slots[i] = slot;
    RebuildFilteredList();
    FreeSlot(old_slot);
}

static menuSound_t SetRconAddress(void)
{
    serverslot_t *slot;

    if (!m_servers.list.numItems)
        return QMS_BEEP;
    if (m_servers.list.curvalue < 0)
        return QMS_BEEP;

    slot = m_servers.list.items[m_servers.list.curvalue];
    if (slot->status == SLOT_ERROR)
        return QMS_BEEP;

    Cvar_Set("rcon_address", slot->hostname);
    return QMS_OUT;
}

static menuSound_t CopyAddress(void)
{
    serverslot_t *slot;

    if (!m_servers.list.numItems)
        return QMS_BEEP;
    if (m_servers.list.curvalue < 0)
        return QMS_BEEP;

    slot = m_servers.list.items[m_servers.list.curvalue];

    if (vid && vid->set_clipboard_data)
        vid->set_clipboard_data(slot->hostname);
    return QMS_OUT;
}

static menuSound_t PingSelected(void)
{
    serverslot_t *slot;
    netadr_t address;
    char *hostname;
    int all_idx = -1;

    if (!m_servers.list.numItems)
        return QMS_BEEP;
    if (m_servers.list.curvalue < 0)
        return QMS_BEEP;

    serverslot_t *old_slot = m_servers.list.items[m_servers.list.curvalue];
    address = old_slot->address;
    hostname = old_slot->hostname;
    if (!FindSlot(&address, &all_idx))
        return QMS_BEEP;

    slot = UI_FormatColumns(SLOT_EXTRASIZE, hostname,
                            "???", "???", "?/?", "???", NULL);
    slot->status = SLOT_PENDING;
    slot->address = address;
    slot->hostname = hostname;
    slot->color = COLOR_WHITE;
    slot->numRules = 0;
    slot->numPlayers = 0;
    slot->profile_compatible = true;
    slot->is_favorite = IsAddressInAddressBook(hostname);
    slot->timestamp = com_eventTime;

    m_servers.all_slots[all_idx] = slot;
    RebuildFilteredList();
    FreeSlot(old_slot);

    CL_SendStatusRequest(&slot->address);
    return QMS_SILENT;
}

static void AddServer(const netadr_t *address, const char *hostname)
{
    netadr_t tmp;
    serverslot_t *slot;

    if (m_servers.num_all >= MAX_STATUS_SERVERS)
        return;

    if (!address) {
        // either address or hostname can be NULL, but not both
        if (!hostname)
            return;

        if (!NET_StringToAdr(hostname, &tmp, NET_DefaultPort())) {
            Com_Printf("Bad server address: %s\n", hostname);
            return;
        }

        address = &tmp;
    }

    // ignore if already listed
    if (FindSlot(address, NULL))
        return;

    if (!hostname)
        hostname = NET_AdrToString(address);

    // privileged ports are not allowed
    if (BigShort(address->port) < 1024) {
        Com_Printf("Bad server port: %s\n", hostname);
        return;
    }

    slot = UI_FormatColumns(SLOT_EXTRASIZE, hostname,
                            "???", "???", "?/?", "???", NULL);
    slot->status = SLOT_IDLE;
    slot->address = *address;
    slot->hostname = UI_CopyString(hostname);
    slot->color = COLOR_WHITE;
    slot->numRules = 0;
    slot->numPlayers = 0;
    slot->profile_compatible = true;
    slot->is_favorite = IsAddressInAddressBook(hostname);
    slot->timestamp = com_eventTime;

    m_servers.all_slots[m_servers.num_all++] = slot;
}

static void ParsePlain(void *data, size_t len, size_t chunk)
{
    char *list, *p;

    if (!data)
        return;

    list = data;
    while (*list) {
        p = strchr(list, '\n');
        if (p) {
            if (p > list && *(p - 1) == '\r')
                *(p - 1) = 0;
            *p = 0;
        }

        if (*list)
            AddServer(NULL, list);

        if (!p)
            break;
        list = p + 1;
    }
}

static void ParseBinary(void *data, size_t len, size_t chunk)
{
    netadr_t address;
    byte *ptr;

    if (!data)
        return;

    memset(&address, 0, sizeof(address));
    address.type = NA_IP;

    ptr = data;
    while (len >= chunk) {
        memcpy(address.ip.u8, ptr, 4);
        memcpy(&address.port, ptr + 4, 2);
        ptr += chunk;
        len -= chunk;

        AddServer(&address, NULL);
    }
}

static void ParseAddressBook(void)
{
    cvar_t *var;
    int i;

    for (i = 0; i < MAX_STATUS_SERVERS; i++) {
        var = Cvar_FindVar(va("adr%i", i));
        if (!var)
            break;

        if (var->string[0])
            AddServer(NULL, var->string);
    }
}

static void ParseRecentServers(void)
{
    void *data = NULL;
    int len = FS_LoadFileEx("recent_servers.lst", &data, FS_TYPE_REAL | FS_PATH_GAME, TAG_GENERAL);
    if (len > 0 && data) {
        ParsePlain(data, (size_t)len, 0);
        FS_FreeFile(data);
    }
}

static void ParseMasterToken(char *s, netadr_t *broadcast)
{
    void *data;
    int len;
    void (*parse)(void *, size_t, size_t);
    size_t chunk;
    char *p;

    if (!s || !*s)
        return;

    // parse binary format specifier
    parse = ParsePlain;
    chunk = 0;
    if (*s == '+' || *s == '-') {
        parse = ParseBinary;
        chunk = strtoul(s, &p, 10);
        if (s == p) {
            chunk = 6;
            s = p + 1;
        } else {
            if (chunk < 6)
                goto ignore;
            s = p;
        }
    }

    if (!strncmp(s, "file://", 7)) {
        len = FS_LoadFile(s + 7, &data);
        if (len < 0)
            return;
        (*parse)(data, len, chunk);
        FS_FreeFile(data);
        return;
    }

    if (!strncmp(s, "http://", 7) || !strncmp(s, "https://", 8)) {
#if USE_CURL
        len = HTTP_FetchFile(s, &data);
        if (len < 0)
            return;
        (*parse)(data, len, chunk);
        HTTP_FreeFile(data);
#else
        Com_Printf("Can't fetch '%s', no HTTP support compiled in.\n", s);
#endif
        return;
    }

    if (!strncmp(s, "favorites://", 12)) {
        ParseAddressBook();
        return;
    }

    if (!strncmp(s, "recent://", 9)) {
        ParseRecentServers();
        return;
    }

    if (!strncmp(s, "broadcast://", 12)) {
        broadcast->type = NA_BROADCAST;
        broadcast->port = BigShort(NET_DefaultPort());
        return;
    }

    if (!strncmp(s, "quake2://", 9)) {
        AddServer(NULL, s + 9);
        return;
    }

ignore:
    Com_Printf("Ignoring invalid master URL: %s\n", s);
}

static void ParseMasterArgs(netadr_t *broadcast)
{
    char expanded[MAX_STRING_CHARS];
    char *tokens[32];
    int ntokens = 0;

    expanded[0] = '\0';
    Cmd_TokenizeString(m_servers.args, false);

    int argc = Cmd_Argc();
    if (!argc) {
        // default action to take when no URLs are given
        ParseAddressBook();
        ParseRecentServers();
        broadcast->type = NA_BROADCAST;
        broadcast->port = BigShort(NET_DefaultPort());
        return;
    }

    // Expand masters:// cleanly into the archived multi-master cvar ui_masters.
    for (int i = 0; i < argc; i++) {
        const char *arg = Cmd_Argv(i);
        if (!arg || !*arg)
            continue;
        if (!strncmp(arg, "masters://", 10)) {
            if (ui_masters && ui_masters->string[0]) {
                if (expanded[0])
                    Q_strlcat(expanded, " ", sizeof(expanded));
                Q_strlcat(expanded, ui_masters->string, sizeof(expanded));
            }
        } else {
            if (expanded[0])
                Q_strlcat(expanded, " ", sizeof(expanded));
            Q_strlcat(expanded, arg, sizeof(expanded));
        }
    }

    Cmd_TokenizeString(expanded, false);
    argc = Cmd_Argc();
    for (int i = 0; i < argc && ntokens < (int)q_countof(tokens); i++) {
        tokens[ntokens++] = UI_CopyString(Cmd_Argv(i));
    }

    for (int i = 0; i < ntokens; i++) {
        ParseMasterToken(tokens[i], broadcast);
        Z_Free(tokens[i]);
    }
}

static void ClearServers(void)
{
    serverslot_t *slot;
    int i;

    for (i = 0; i < m_servers.num_all; i++) {
        slot = m_servers.all_slots[i];
        m_servers.all_slots[i] = NULL;
        Z_Free(slot->hostname);
        FreeSlot(slot);
    }

    m_servers.num_all = 0;
    m_servers.list.numItems = 0;
    m_servers.list.curvalue = -1;
    m_servers.list.prestep = 0;
    m_servers.info.items = NULL;
    m_servers.info.numItems = 0;
    m_servers.players.items = NULL;
    m_servers.players.numItems = 0;
    m_servers.pingstage = 0;
}

static bool SlotMatchesFilters(const serverslot_t *slot)
{
    if (!slot)
        return false;

    if (slot->status == SLOT_VALID) {
        if (m_servers.hide_empty && slot->numPlayers <= 0)
            return false;
        if (m_servers.hide_full && slot->maxclients > 0 && slot->numPlayers >= slot->maxclients)
            return false;
        if (m_servers.hide_restricted && (slot->anticheat >= 2 || slot->needpass >= 1 || slot->nofake))
            return false;
        if (m_servers.profile_only && !slot->profile_compatible)
            return false;
        if (m_servers.max_ping > 0 && (int)slot->ping > m_servers.max_ping)
            return false;
    }

    if (m_servers.filter[0]) {
        const char *host = UI_GetColumn((char *)slot->name, COL_NAME);
        bool match = (host && Q_stristr(host, m_servers.filter)) ||
                     (slot->hostname && Q_stristr(slot->hostname, m_servers.filter)) ||
                     (slot->mod[0] && Q_stristr(slot->mod, m_servers.filter)) ||
                     (slot->map[0] && Q_stristr(slot->map, m_servers.filter)) ||
                     (slot->gametype[0] && Q_stristr(slot->gametype, m_servers.filter));
        /* Q2MP-05: Buddy / player roster search across live servers */
        for (int p = 0; !match && p < slot->numPlayers; p++) {
            if (slot->players[p] && Q_stristr(slot->players[p], m_servers.filter))
                match = true;
        }
        if (!match)
            return false;
    }

    return true;
}

static void RebuildFilteredList(void)
{
    netadr_t prev_adr = { 0 };
    bool had_sel = false;

    if (m_servers.list.curvalue >= 0 && m_servers.list.curvalue < m_servers.list.numItems) {
        serverslot_t *cur = m_servers.list.items[m_servers.list.curvalue];
        if (cur) {
            prev_adr = cur->address;
            had_sel = true;
        }
    }

    m_servers.list.numItems = 0;
    for (int i = 0; i < m_servers.num_all; i++) {
        serverslot_t *slot = m_servers.all_slots[i];
        if (SlotMatchesFilters(slot)) {
            m_servers.names[m_servers.list.numItems++] = slot;
        }
    }

    if (m_servers.list.numItems > 0 && m_servers.list.sort) {
        m_servers.list.sort(&m_servers.list);
    }

    int new_sel = -1;
    if (had_sel) {
        for (int i = 0; i < m_servers.list.numItems; i++) {
            serverslot_t *slot = m_servers.list.items[i];
            if (NET_IsEqualAdr(&prev_adr, &slot->address)) {
                new_sel = i;
                break;
            }
        }
    }
    if (new_sel < 0 && m_servers.list.numItems > 0)
        new_sel = 0;

    m_servers.list.curvalue = new_sel;
    if (m_servers.list.prestep > m_servers.list.numItems)
        m_servers.list.prestep = 0;

    UpdateStatus();
    UpdateSelection();
}

static void FinishPingStage(void)
{
    m_servers.pingstage = 0;
    m_servers.pingindex = 0;
    m_servers.pingextra = 0;

    // if the user didn't select anything yet, select the first item
    if (m_servers.list.curvalue < 0)
        m_servers.list.curvalue = 0;

    UpdateSelection();
}

static void CalcPingRate(void)
{
    extern cvar_t *info_rate;

    // don't allow more than 100 packets/sec
    int rate = Cvar_ClampInteger(ui_pingrate, 0, 100);

    // assume average 450 bytes per reply packet
    if (!rate)
        rate = Q_clip(info_rate->integer / 450, 1, 100);

    // drop rate by stage
    m_servers.pingtime = (1000 * PING_STAGES) / (rate * m_servers.pingstage);
}

/*
=================
UI_Frame

=================
*/
void UI_Frame(int msec)
{
    UI_Modern_Frame(msec);

    serverslot_t *slot;

    if (!m_servers.pingstage)
        return;

    m_servers.pingextra += msec;
    if (m_servers.pingextra < m_servers.pingtime)
        return;

    m_servers.pingextra -= m_servers.pingtime;

    // send out next status packet
    while (m_servers.pingindex < m_servers.num_all) {
        slot = m_servers.all_slots[m_servers.pingindex++];
        if (slot->status > SLOT_PENDING)
            continue;
        slot->status = SLOT_PENDING;
        slot->timestamp = com_eventTime;
        CL_SendStatusRequest(&slot->address);
        break;
    }

    if (m_servers.pingindex == m_servers.num_all) {
        m_servers.pingindex = 0;
        if (--m_servers.pingstage == 0)
            FinishPingStage();
        else
            CalcPingRate();
    }
}

static void PingServers(void)
{
    netadr_t broadcast;

    S_StopAllSounds();

    ClearServers();
    UpdateStatus();

    // update status string now, because fetching and
    // resolving will take some time
    Q_strlcpy(m_servers.status_c, "Resolving servers, please wait...", sizeof(m_servers.status_c));
    SCR_UpdateScreen();

    // fetch and resolve servers
    memset(&broadcast, 0, sizeof(broadcast));
    ParseMasterArgs(&broadcast);
    RebuildFilteredList();

    m_servers.timestamp = Sys_Milliseconds();

    // optionally ping broadcast
    if (broadcast.type)
        CL_SendStatusRequest(&broadcast);

    if (!m_servers.num_all) {
        FinishPingStage();
        return;
    }

    // begin pinging servers
    m_servers.pingstage = PING_STAGES;
    m_servers.pingindex = 0;
    m_servers.pingextra = 0;
    CalcPingRate();
}

static int statuscmp(serverslot_t *s1, serverslot_t *s2)
{
    if (s1->status == s2->status)
        return 0;
    if (s1->status != SLOT_VALID && s2->status == SLOT_VALID)
        return 1;
    if (s2->status != SLOT_VALID && s1->status == SLOT_VALID)
        return -1;
    return 0;
}

static int namecmp(serverslot_t *s1, serverslot_t *s2, int col)
{
    char *n1 = UI_GetColumn(s1->name, col);
    char *n2 = UI_GetColumn(s2->name, col);

    return Q_stricmp(n1, n2) * m_servers.list.sortdir;
}

static int pingcmp(serverslot_t *s1, serverslot_t *s2)
{
    int n1 = Q_atoi(UI_GetColumn(s1->name, COL_RTT));
    int n2 = Q_atoi(UI_GetColumn(s2->name, COL_RTT));

    return (n1 - n2) * m_servers.list.sortdir;
}

static int playercmp(serverslot_t *s1, serverslot_t *s2)
{
    return (s2->numPlayers - s1->numPlayers) * m_servers.list.sortdir;
}

static int addresscmp(serverslot_t *s1, serverslot_t *s2)
{
    if (s1->address.ip.u32 > s2->address.ip.u32)
        return 1;
    if (s1->address.ip.u32 < s2->address.ip.u32)
        return -1;
    if (s1->address.port > s2->address.port)
        return 1;
    if (s1->address.port < s2->address.port)
        return -1;
    return 0;
}

static int slotcmp(const void *p1, const void *p2)
{
    serverslot_t *s1 = *(serverslot_t **)p1;
    serverslot_t *s2 = *(serverslot_t **)p2;
    int r;

    // sort by validity
    r = statuscmp(s1, s2);
    if (r)
        return r;

    // sort by primary column
    switch (m_servers.list.sortcol) {
    case COL_NAME:
        break;
    case COL_MOD:
        r = namecmp(s1, s2, COL_MOD);
        break;
    case COL_MAP:
        r = namecmp(s1, s2, COL_MAP);
        break;
    case COL_PLAYERS:
        r = playercmp(s1, s2);
        break;
    case COL_RTT:
        r = pingcmp(s1, s2);
        break;
    }
    if (r)
        return r;

    // stabilize sort
    r = namecmp(s1, s2, COL_NAME);
    if (r)
        return r;

    return addresscmp(s1, s2);
}

static menuSound_t Sort(menuList_t *self)
{
    MenuList_Sort(&m_servers.list, 0, slotcmp);
    return QMS_SILENT;
}

static void ui_sortservers_changed(cvar_t *self)
{
    int i = Cvar_ClampInteger(self, -COL_MAX, COL_MAX);

    if (i > 0) {
        // ascending
        m_servers.list.sortdir = 1;
        m_servers.list.sortcol = i - 1;
    } else if (i < 0) {
        // descending
        m_servers.list.sortdir = -1;
        m_servers.list.sortcol = -i - 1;
    } else {
        // don't sort
        m_servers.list.sortdir = 1;
        m_servers.list.sortcol = -1;
    }

    if (m_servers.list.numItems) {
        m_servers.list.sort(&m_servers.list);
    }
}

static menuSound_t Connect(menuCommon_t *self)
{
    serverslot_t *slot;

    if (!m_servers.list.numItems)
        return QMS_BEEP;
    if (m_servers.list.curvalue < 0)
        return QMS_BEEP;

    slot = m_servers.list.items[m_servers.list.curvalue];
    if (slot->status == SLOT_ERROR)
        return QMS_BEEP;

    if (!slot->hostname || !slot->hostname[0])
        return QMS_BEEP;
    for (const unsigned char *p = (const unsigned char *)slot->hostname; *p; p++) {
        if (*p <= 0x20u || *p >= 0x7fu || *p == ';' || *p == '"')
            return QMS_BEEP;
    }

    cvar_t *cq = Cvar_FindVar("cl_connect_queue");
    if (cq && cq->integer && slot->status == SLOT_VALID &&
        slot->maxclients > 0 && slot->numPlayers >= slot->maxclients) {
        Cbuf_AddText(&cmd_buffer, va("connect_queue \"%s\"\n", slot->hostname));
        return QMS_SILENT;
    }

    Cbuf_AddText(&cmd_buffer, va("connect \"%s\"\n", slot->hostname));
    return QMS_SILENT;
}

static menuSound_t Change(menuCommon_t *self)
{
    UpdateSelection();
    return QMS_MOVE;
}

static void SizeCompact(void)
{
    int w = uis.width - MLIST_SCROLLBAR_WIDTH;

//
// server list
//
    m_servers.list.generic.x            = 0;
    m_servers.list.generic.y            = CONCHAR_HEIGHT;
    m_servers.list.generic.height       = max(MLIST_SPACING * 2, uis.height / 2 - CONCHAR_HEIGHT);

    m_servers.list.columns[0].width     = max(CONCHAR_WIDTH * 4, w - 10 * CONCHAR_WIDTH - MLIST_PADDING * 2);
    m_servers.list.columns[1].width     = 0;
    m_servers.list.columns[2].width     = 0;
    m_servers.list.columns[3].width     = 7 * CONCHAR_WIDTH + MLIST_PADDING;
    m_servers.list.columns[4].width     = 3 * CONCHAR_WIDTH + MLIST_PADDING;

//
// player list
//
    m_servers.players.generic.x         = 0;
    m_servers.players.generic.y         = uis.height / 2 + 1;
    m_servers.players.generic.height    = max(MLIST_SPACING * 2, (uis.height + 1) / 2 - CONCHAR_HEIGHT - 2);

    m_servers.players.columns[0].width  = 3 * CONCHAR_WIDTH + MLIST_PADDING;
    m_servers.players.columns[1].width  = 3 * CONCHAR_WIDTH + MLIST_PADDING;
    m_servers.players.columns[2].width  = max(CONCHAR_WIDTH * 4, w - 6 * CONCHAR_WIDTH - MLIST_PADDING * 2);

    m_servers.players.mlFlags           |= MLF_SCROLLBAR;
}

static void SizeFull(void)
{
    int w = uis.width - MLIST_SCROLLBAR_WIDTH - 21 * CONCHAR_WIDTH - MLIST_PADDING * 3;

//
// server list
//
    m_servers.list.generic.x            = 0;
    m_servers.list.generic.y            = CONCHAR_HEIGHT;
    m_servers.list.generic.height       = uis.height / 2 - CONCHAR_HEIGHT;

    m_servers.list.columns[0].width     = w - 26 * CONCHAR_WIDTH - MLIST_PADDING * 4;
    m_servers.list.columns[1].width     = 8 * CONCHAR_WIDTH + MLIST_PADDING;
    m_servers.list.columns[2].width     = 8 * CONCHAR_WIDTH + MLIST_PADDING;
    m_servers.list.columns[3].width     = 7 * CONCHAR_WIDTH + MLIST_PADDING;
    m_servers.list.columns[4].width     = 3 * CONCHAR_WIDTH + MLIST_PADDING;

//
// server info
//
    m_servers.info.generic.x            = 0;
    m_servers.info.generic.y            = uis.height / 2 + 1;
    m_servers.info.generic.height       = (uis.height + 1) / 2 - CONCHAR_HEIGHT - 2;

    m_servers.info.columns[0].width     = w / 3;
    m_servers.info.columns[1].width     = w - w / 3;

//
// player list
//
    m_servers.players.generic.x         = w + MLIST_SCROLLBAR_WIDTH;
    m_servers.players.generic.y         = CONCHAR_HEIGHT;
    m_servers.players.generic.height    = uis.height - CONCHAR_HEIGHT * 2 - 1;

    m_servers.players.columns[0].width  = 3 * CONCHAR_WIDTH + MLIST_PADDING;
    m_servers.players.columns[1].width  = 3 * CONCHAR_WIDTH + MLIST_PADDING;
    m_servers.players.columns[2].width  = 15 * CONCHAR_WIDTH + MLIST_PADDING;

    m_servers.players.mlFlags           &= ~MLF_SCROLLBAR;
}

static void Size(menuFrameWork_t *self)
{
    if (uis.width >= 640)
        SizeFull();
    else
        SizeCompact();
    UpdateSelection();
}

static bool IsSafeDirectAddrChar(int ch)
{
    if (ch < 33 || ch >= 127)
        return false;
    if (ch == '"' || ch == ';' || ch == '\\' || ch == '$' || ch == '`')
        return false;
    return true;
}

static menuSound_t CharEvent(menuFrameWork_t *self, int key)
{
    (void)self;
    if (!m_servers.direct_active && !m_servers.filter_active) {
        return QMS_NOTHANDLED;
    }

    if (m_servers.suppress_char) {
        int suppressed = m_servers.suppress_char;
        m_servers.suppress_char = 0;
        if (key == suppressed || (suppressed == 'g' && key == 'G') || (suppressed == 'G' && key == 'g')) {
            return QMS_SILENT;
        }
    }

    if (m_servers.direct_active) {
        if (IsSafeDirectAddrChar(key)) {
            size_t len = strlen(m_servers.direct_addr);
            if (len + 1 < sizeof(m_servers.direct_addr)) {
                m_servers.direct_addr[len] = (char)key;
                m_servers.direct_addr[len + 1] = '\0';
                UpdateSelection();
            }
            return QMS_MOVE;
        }
        return QMS_SILENT;
    }

    if (m_servers.filter_active) {
        if (key >= 32 && key < 127) {
            size_t len = strlen(m_servers.filter);
            if (len + 1 < sizeof(m_servers.filter)) {
                m_servers.filter[len] = (char)key;
                m_servers.filter[len + 1] = '\0';
                RebuildFilteredList();
            }
            return QMS_MOVE;
        }
        return QMS_SILENT;
    }

    return QMS_NOTHANDLED;
}

static menuSound_t Keydown(menuFrameWork_t *self, int key)
{
    if (m_servers.direct_active) {
        m_servers.suppress_char = 0;
        if (key == K_ESCAPE) {
            m_servers.direct_active = false;
            UpdateSelection();
            return QMS_OUT;
        }
        if (key == K_ENTER || key == K_KP_ENTER) {
            m_servers.direct_active = false;
            char clean_addr[sizeof(m_servers.direct_addr)];
            size_t out_len = 0;
            for (const char *p = m_servers.direct_addr; *p && out_len + 1 < sizeof(clean_addr); p++) {
                if (IsSafeDirectAddrChar((unsigned char)*p)) {
                    clean_addr[out_len++] = *p;
                }
            }
            clean_addr[out_len] = '\0';
            if (clean_addr[0]) {
                Cbuf_AddText(&cmd_buffer, va("forcemenuoff; connect \"%s\"\n", clean_addr));
                return QMS_IN;
            }
            UpdateSelection();
            return QMS_OUT;
        }
        if (key == K_BACKSPACE) {
            size_t len = strlen(m_servers.direct_addr);
            if (len > 0) {
                m_servers.direct_addr[len - 1] = '\0';
                UpdateSelection();
            }
            return QMS_MOVE;
        }
        return QMS_SILENT;
    }

    if (m_servers.filter_active) {
        m_servers.suppress_char = 0;
        if (key == K_ESCAPE) {
            m_servers.filter[0] = '\0';
            m_servers.filter_active = false;
            RebuildFilteredList();
            return QMS_OUT;
        }
        if (key == K_ENTER || key == K_KP_ENTER) {
            m_servers.filter_active = false;
            UpdateSelection();
            return QMS_IN;
        }
        if (key == K_BACKSPACE) {
            size_t len = strlen(m_servers.filter);
            if (len > 0) {
                m_servers.filter[len - 1] = '\0';
                RebuildFilteredList();
            }
            return QMS_MOVE;
        }
        return QMS_SILENT;
    }

    // ignore autorepeats
    if (Key_IsDown(key) > 1)
        return QMS_NOTHANDLED;

    switch (key) {
    case '/':
        m_servers.filter_active = true;
        m_servers.suppress_char = '/';
        UpdateSelection();
        return QMS_MOVE;

    case 'g':
    case 'G':
        m_servers.direct_active = true;
        m_servers.suppress_char = key;
        UpdateSelection();
        return QMS_MOVE;

    case 'e':
    case 'E':
        m_servers.hide_empty = !m_servers.hide_empty;
        RebuildFilteredList();
        return QMS_MOVE;

    case 'u':
    case 'U':
        m_servers.hide_full = !m_servers.hide_full;
        RebuildFilteredList();
        return QMS_MOVE;

    case 'a':
    case 'A':
        m_servers.hide_restricted = !m_servers.hide_restricted;
        RebuildFilteredList();
        return QMS_MOVE;

    case 'm':
    case 'M':
        m_servers.profile_only = !m_servers.profile_only;
        RebuildFilteredList();
        return QMS_MOVE;

    case 'p':
    case 'P':
        if (m_servers.max_ping == 0) m_servers.max_ping = 50;
        else if (m_servers.max_ping == 50) m_servers.max_ping = 100;
        else if (m_servers.max_ping == 100) m_servers.max_ping = 150;
        else if (m_servers.max_ping == 150) m_servers.max_ping = 250;
        else m_servers.max_ping = 0;
        RebuildFilteredList();
        return QMS_MOVE;

    case 'f':
    case 'F':
        if (m_servers.list.numItems && m_servers.list.curvalue >= 0) {
            serverslot_t *slot = m_servers.list.items[m_servers.list.curvalue];
            slot->is_favorite = ToggleAddressFavorite(slot->hostname);
            UpdateSelection();
            return QMS_IN;
        }
        return QMS_BEEP;

    case 'r':
        if (Key_IsDown(K_CTRL))
            return SetRconAddress();
        return QMS_NOTHANDLED;

    case 'c':
        if (Key_IsDown(K_CTRL))
            return CopyAddress();
        return QMS_NOTHANDLED;

    case K_SPACE:
        if (Key_IsDown(K_ALT) || !m_servers.list.numItems) {
            PingServers();
            return QMS_SILENT;
        }
        return PingSelected();

    case K_F5:
        PingServers();
        return QMS_SILENT;

    case K_BACKSPACE:
        if (m_servers.pingstage) {
            FinishPingStage();
            return QMS_OUT;
        }
        return QMS_SILENT;

    default:
        return QMS_NOTHANDLED;
    }
}

static void DrawStatus(void)
{
    int w;

    if (m_servers.pingstage == PING_STAGES && m_servers.num_all > 0)
        w = m_servers.pingindex * uis.width / m_servers.num_all;
    else
        w = uis.width;

    R_DrawFill8(0, uis.height - CONCHAR_HEIGHT, w, CONCHAR_HEIGHT, 4);
    R_DrawFill8(w, uis.height - CONCHAR_HEIGHT, uis.width - w, CONCHAR_HEIGHT, 0);

    if (m_servers.status_c[0])
        UI_DrawString(uis.width / 2, uis.height - CONCHAR_HEIGHT, UI_CENTER, COLOR_WHITE, m_servers.status_c);

    if (uis.width < 800)
        return;

    if (m_servers.list.numItems)
        UI_DrawString(uis.width, uis.height - CONCHAR_HEIGHT, UI_RIGHT, COLOR_WHITE, m_servers.status_r);

    if (m_servers.list.numItems && m_servers.list.curvalue >= 0) {
        serverslot_t *slot = m_servers.list.items[m_servers.list.curvalue];
        if (slot->status > SLOT_PENDING) {
            UI_DrawString(0, uis.height - CONCHAR_HEIGHT, UI_LEFT, COLOR_WHITE, slot->hostname);
        }
    }
}

static void Draw(menuFrameWork_t *self)
{
    Menu_Draw(self);
    DrawStatus();
}

static bool Push(menuFrameWork_t *self)
{
    // save our arguments for refreshing
    m_servers.args = UI_CopyString(COM_StripQuotes(Cmd_RawArgsFrom(2)));
    return true;
}

static void Pop(menuFrameWork_t *self)
{
    ClearServers();
    Z_Freep(&m_servers.args);
}

static void Expose(menuFrameWork_t *self)
{
    PingServers();
    ui_sortservers_changed(ui_sortservers);
}

static void Free(menuFrameWork_t *self)
{
    Z_Free(m_servers.menu.items);
    memset(&m_servers, 0, sizeof(m_servers));
}

static void ui_colorservers_changed(cvar_t *self)
{
    if (self->integer)
        m_servers.list.mlFlags |= MLF_COLOR;
    else
        m_servers.list.mlFlags &= ~MLF_COLOR;
}

static void Servers_FindPlayer_f(void)
{
    if (Cmd_Argc() < 2) {
        Com_Printf("Usage: servers_find_player <substring>\n");
        return;
    }
    const char *needle = Cmd_Argv(1);
    int matches = 0;
    for (int i = 0; i < m_servers.num_all; i++) {
        const serverslot_t *slot = m_servers.all_slots[i];
        if (!slot || slot->status != SLOT_VALID)
            continue;
        for (int p = 0; p < slot->numPlayers; p++) {
            if (slot->players[p] && Q_stristr(slot->players[p], needle)) {
                Com_Printf("  [%s] %s (%s, %d/%d, %ums) -> %s\n",
                           slot->hostname,
                           UI_GetColumn((char *)slot->name, COL_NAME),
                           slot->map, slot->numPlayers, slot->maxclients,
                           slot->ping, slot->players[p]);
                matches++;
            }
        }
    }
    if (matches == 0) {
        Com_Printf("No cached servers currently contain a player matching \"%s\".\n", needle);
    }
}

void M_Menu_Servers(void)
{
    static bool find_cmd_added = false;
    if (!find_cmd_added) {
        Cmd_AddCommand("servers_find_player", Servers_FindPlayer_f);
        find_cmd_added = true;
    }
    ui_sortservers = Cvar_Get("ui_sortservers", "0", 0);
    ui_sortservers->changed = ui_sortservers_changed;
    ui_colorservers = Cvar_Get("ui_colorservers", "1", CVAR_ARCHIVE);
    ui_colorservers->changed = ui_colorservers_changed;
    ui_pingrate = Cvar_Get("ui_pingrate", "0", 0);
    ui_masters = Cvar_Get("ui_masters", "+http://q2servers.com/?raw=2 +udp://master.q2servers.com:27900", CVAR_ARCHIVE);

    m_servers.menu.name     = "servers";
    m_servers.menu.title    = "Server Browser";

    m_servers.menu.draw         = Draw;
    m_servers.menu.expose       = Expose;
    m_servers.menu.push         = Push;
    m_servers.menu.pop          = Pop;
    m_servers.menu.size         = Size;
    m_servers.menu.keydown      = Keydown;
    m_servers.menu.char_event   = CharEvent;
    m_servers.menu.free         = Free;
    m_servers.menu.image        = uis.backgroundHandle;
    m_servers.menu.color.u32    = uis.color.background.u32;
    m_servers.menu.transparent  = uis.transparent;

//
// server list
//
    m_servers.list.generic.type         = MTYPE_LIST;
    m_servers.list.generic.flags        = QMF_LEFT_JUSTIFY | QMF_HASFOCUS;
    m_servers.list.generic.activate     = Connect;
    m_servers.list.generic.change       = Change;
    m_servers.list.items                = m_servers.names;
    m_servers.list.numcolumns           = COL_MAX;
    m_servers.list.sortdir              = 1;
    m_servers.list.sortcol              = -1;
    m_servers.list.sort                 = Sort;
    m_servers.list.extrasize            = SLOT_EXTRASIZE;
    m_servers.list.mlFlags              = MLF_HEADER | MLF_SCROLLBAR;

    m_servers.list.columns[0].uiFlags   = UI_LEFT;
    m_servers.list.columns[0].name      = "Hostname";
    m_servers.list.columns[1].uiFlags   = UI_CENTER;
    m_servers.list.columns[1].name      = "Mod";
    m_servers.list.columns[2].uiFlags   = UI_CENTER;
    m_servers.list.columns[2].name      = "Map";
    m_servers.list.columns[3].uiFlags   = UI_CENTER;
    m_servers.list.columns[3].name      = "Players";
    m_servers.list.columns[4].uiFlags   = UI_RIGHT;
    m_servers.list.columns[4].name      = "RTT";

    ui_colorservers_changed(ui_colorservers);

//
// server info
//
    m_servers.info.generic.type         = MTYPE_LIST;
    m_servers.info.generic.flags        = QMF_LEFT_JUSTIFY | QMF_HIDDEN;
    m_servers.info.generic.activate     = Connect;
    m_servers.info.numcolumns           = 2;
    m_servers.info.mlFlags              = MLF_HEADER | MLF_SCROLLBAR;

    m_servers.info.columns[0].uiFlags   = UI_LEFT;
    m_servers.info.columns[0].name      = "Key";
    m_servers.info.columns[1].uiFlags   = UI_LEFT;
    m_servers.info.columns[1].name      = "Value";

//
// player list
//
    m_servers.players.generic.type      = MTYPE_LIST;
    m_servers.players.generic.flags     = QMF_LEFT_JUSTIFY | QMF_HIDDEN;
    m_servers.players.generic.activate  = Connect;
    m_servers.players.numcolumns        = 3;
    m_servers.players.mlFlags           = MLF_HEADER;

    m_servers.players.columns[0].uiFlags    = UI_RIGHT;
    m_servers.players.columns[0].name       = "Frg";
    m_servers.players.columns[1].uiFlags    = UI_RIGHT;
    m_servers.players.columns[1].name       = "RTT";
    m_servers.players.columns[2].uiFlags    = UI_LEFT;
    m_servers.players.columns[2].name       = "Name";

    Menu_AddItem(&m_servers.menu, &m_servers.list);
    Menu_AddItem(&m_servers.menu, &m_servers.info);
    Menu_AddItem(&m_servers.menu, &m_servers.players);

    List_Append(&ui_menus, &m_servers.menu.entry);
}
