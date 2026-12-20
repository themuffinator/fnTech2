/*
Copyright (C) 2024 Jonathan "Paril" Barkley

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

#include "shared/shared.h"
#include "common/cmd.h"
#include "common/common.h"
#include "common/files.h"
#include "common/game_profile.h"
#include "common/json.h"
#include "common/mapdb.h"
#include "common/q2_expansions.h"
#include "format/bsp.h"

#define MapDB_Mallocz(size) Z_TagMallocz((size), TAG_MAPDB)

static mapdb_t mapdb;
static bool    mapdb_initialized;
static bool    mapdb_populated;

static void MapDB_PopulateNow(void);

const mapdb_t *MapDB_Get(void)
{
	if (mapdb_initialized && !mapdb_populated) {
		MapDB_PopulateNow();
	}
	return &mapdb;
}

typedef enum {
	PRIM_UNKNOWN,
	
	PRIM_U8,
	PRIM_U16,
	PRIM_U32,
	PRIM_U64,
	PRIM_I8,
	PRIM_I16,
	PRIM_I32,
	PRIM_I64,
	PRIM_FLOAT,
	PRIM_DOUBLE,
	PRIM_BOOLEAN,
	PRIM_NULL	
} mapdb_primitive_type_t;

typedef struct {
	const char				*key;
	jsmntype_t				type;
	uintptr_t				offset;
	union {
		mapdb_primitive_type_t	primitive;
		size_t                  len; // for strings
	};
} mapdb_key_t;

#define q_member_sizeof(t, m) (sizeof(((t *) 0)->m ))

#define KEY_FIXED_STRING(name) \
	.key = #name, .type = JSMN_STRING, .offset = offsetof(KEY_TYPE, name), .len = q_member_sizeof(KEY_TYPE, name)
#define KEY_DYNAMIC_STRING(name) \
	.key = #name, .type = JSMN_STRING, .offset = offsetof(KEY_TYPE, name), .len = 0
#define KEY_SKIP(name) \
	.key = #name, .type = JSMN_UNDEFINED
#define KEY_U8(name) \
	.key = #name, .type = JSMN_PRIMITIVE, .offset = offsetof(KEY_TYPE, name), .primitive = PRIM_U8
#define KEY_BOOLEAN(name) \
	.key = #name, .type = JSMN_PRIMITIVE, .offset = offsetof(KEY_TYPE, name), .primitive = PRIM_BOOLEAN

#define KEY_TYPE mapdb_episode_t
static const mapdb_key_t episode_keys[] = {
	{ KEY_FIXED_STRING(id) },
	{ KEY_FIXED_STRING(command) },
	{ KEY_FIXED_STRING(name) },
	{ KEY_SKIP(activity) },
	{ KEY_BOOLEAN(needsSkillSelect) },
	{ NULL }
};
#undef KEY_TYPE

#define KEY_TYPE mapdb_map_t
static const mapdb_key_t map_keys[] = {
	{ KEY_FIXED_STRING(bsp) },
	{ KEY_FIXED_STRING(title) },
	{ KEY_FIXED_STRING(episode) },
	{ KEY_FIXED_STRING(short_name) },
	{ KEY_U8(unit) },
	{ KEY_BOOLEAN(sp) },
	{ KEY_BOOLEAN(dm) },
	{ KEY_BOOLEAN(bots) },
	{ KEY_BOOLEAN(ctf) },
	{ KEY_BOOLEAN(tdm) },
	{ KEY_BOOLEAN(coop) },
	{ KEY_BOOLEAN(display_bsp) },
	{ KEY_DYNAMIC_STRING(start_items) },
	{ NULL }
};
#undef KEY_TYPE

#define KEY_MEM \
	((uint8_t *) obj + key->offset)

static void MapDB_ParseKeys(json_parse_t *parser, void *obj, const mapdb_key_t *keys)
{
	jsmntok_t *jobj = Json_EnsureNext(parser, JSMN_OBJECT);

	for (size_t i = 0; i < jobj->size; i++) {
		bool parsed = false;

		for (const mapdb_key_t *key = keys; key->key; key++) {
			if (Json_Strcmp(parser, key->key))
				continue;

			Json_Next(parser);

			if (key->type == JSMN_UNDEFINED) {
				Json_Next(parser);
				parsed = true;
				break;
			}

			Json_Ensure(parser, key->type);

			if (key->type == JSMN_STRING) {
				size_t l = Json_Strlen(parser);
				if (key->len) {
					Q_strnlcpy((char *) KEY_MEM, parser->buffer + parser->pos->start, l, key->len);
				} else {
					char *buf = Z_TagMalloc(l + 1, TAG_MAPDB);

					if (!buf)
						Json_Errorno(parser, parser->pos, Q_ERR(ENOMEM));

					Q_strnlcpy(buf, parser->buffer + parser->pos->start, l, l + 1);
					*((char **) KEY_MEM) = buf;
				}
			} else if (key->type == JSMN_PRIMITIVE) {
				if (key->primitive == PRIM_BOOLEAN) {
					*((bool *) KEY_MEM) = parser->buffer[parser->pos->start] == 't';
				} else if (key->primitive == PRIM_U8) {
					*((uint8_t *) KEY_MEM) = strtol(parser->buffer + parser->pos->start, NULL, 10);
				} else {
					Json_Error(parser, parser->pos, "Unsupported primitive");
				}
			}

			Json_Next(parser);

			parsed = true;
			break;
		}

		if (!parsed) {
			Json_ErrorLocation(parser, parser->tokens);
			Com_DPrintf("unknown key in mapdb.json[%s]\n", parser->error_loc);
			Json_Next(parser);
			Json_SkipToken(parser);
			continue;
		}
	}
}

typedef struct {
	const char *bsp;
	const char *title;
	uint8_t     unit;
} classic_mapdb_entry_t;

static bool MapDB_ReadBspWorldspawnTitle(const char *bsp_stem, char *out, size_t out_size)
{
	char path[MAX_QPATH];
	qhandle_t f = 0;
	dheader_t hdr;
	int64_t file_len;

	if (!bsp_stem || !bsp_stem[0] || !out || out_size == 0)
		return false;
	out[0] = '\0';

	if (Q_snprintf(path, sizeof(path), "maps/%s.bsp", bsp_stem) >= sizeof(path))
		return false;

	file_len = FS_OpenFile(path, &f, FS_MODE_READ);
	if (file_len < (int64_t)sizeof(hdr) || !f) {
		if (f)
			FS_CloseFile(f);
		return false;
	}

	bool ok = false;
	if (FS_Read(&hdr, sizeof(hdr), f) == (int)sizeof(hdr)) {
		uint32_t ident = LittleLong(hdr.ident);
		uint32_t version = LittleLong(hdr.version);
		if ((ident == IDBSPHEADER || ident == IDBSPHEADER_EXT) && version == BSPVERSION) {
			uint32_t ent_ofs = LittleLong(hdr.lumps[0].fileofs);
			uint32_t ent_len = LittleLong(hdr.lumps[0].filelen);
			if (ent_len > 0 && (int64_t)ent_ofs < file_len) {
				int64_t avail = file_len - (int64_t)ent_ofs;
				int64_t cap = min((int64_t)ent_len, min(avail, (int64_t)4096));
				if (cap >= 2 && FS_Seek(f, (int64_t)ent_ofs, SEEK_SET) == Q_ERR_SUCCESS) {
					char buf[4096];
					int got = FS_Read(buf, (size_t)cap, f);
					if (got > 1)
						ok = Q2Exp_ParseWorldspawnMessage(buf, (size_t)got, out, out_size);
				}
			}
		}
	}

	FS_CloseFile(f);
	return ok;
}

typedef struct {
	char stem[MAX_QPATH];
	int  sort_key;
} jug_map_sort_entry_t;

static int MapDB_CompareJuggernautEntries(const void *a, const void *b)
{
	const jug_map_sort_entry_t *ma = (const jug_map_sort_entry_t *)a;
	const jug_map_sort_entry_t *mb = (const jug_map_sort_entry_t *)b;
	const int ka = (ma->sort_key >= 0) ? ma->sort_key : 10000;
	const int kb = (mb->sort_key >= 0) ? mb->sort_key : 10000;
	if (ka != kb)
		return (ka < kb) ? -1 : 1;
	return Q_stricmp(ma->stem, mb->stem);
}

static bool MapDB_PopulateZaeroFallback(const char *mod_dir)
{
	typedef struct {
		const char *bsp;
		const char *title;
		uint8_t     unit;
		bool        dm_only;
	} zaero_entry_t;

	// Verified directly from retail Zaero pak0.pak (14 SP) and pak2.pak (6 DM).
	static const zaero_entry_t zaero_maps[] = {
		{ "zbase1",  "Outer Perimeter",       1, false },
		{ "zbase2",  "Installation",          1, false },
		{ "zdef1",   "Shield Control",        2, false },
		{ "zdef2",   "Mining Depot",          2, false },
		{ "zdef3",   "Research Lab",          2, false },
		{ "zdef4",   "Administration Center", 2, false },
		{ "zwaste1", "Pipeline Junction",     3, false },
		{ "zwaste2", "Flow Control Station",  3, false },
		{ "zwaste3", "Extraction Pump",       3, false },
		{ "ztomb1",  "The Gateway",           4, false },
		{ "ztomb2",  "Waste Combustion",      4, false },
		{ "ztomb3",  "Energy Transformation", 4, false },
		{ "ztomb4",  "The Gathering",         4, false },
		{ "zboss",   "Filtration System",     5, false },
		{ "zdm1",    "Abandoned Stronghold",  6, true  },
		{ "zdm2",    "Damned!",               6, true  },
		{ "zdm3",    "Palefaced",             6, true  },
		{ "zdm4",    "Astray",                6, true  },
		{ "zdm5",    "Num: The Becoming",     6, true  },
		{ "zdm6",    "The Decay of Num",      6, true  },
	};

	bool has_map[q_countof(zaero_maps)];
	size_t available = 0;
	for (size_t i = 0; i < q_countof(zaero_maps); i++) {
		has_map[i] = FS_FileExists(va("maps/%s.bsp", zaero_maps[i].bsp));
		if (has_map[i])
			available++;
	}
	bool filter_by_fs = available > 0;
	size_t out_count = filter_by_fs ? available : q_countof(zaero_maps);

	const char *ep_id = (mod_dir && mod_dir[0]) ? mod_dir : "zaero";
	const char *ep_name = (!Q_stricmp(ep_id, "zaereo")) ? "ZaeREo" : "Zaero";
	const char *ep_cmd = Cmd_AliasCommand("newgame")
	                         ? "newgame"
	                         : "map *elogo.cin+intro.cin+zlogo.cin+zbase1";

	mapdb.num_episodes = 1;
	mapdb.episodes = Z_TagMallocz(sizeof(mapdb_episode_t), TAG_MAPDB);
	Q_strlcpy(mapdb.episodes[0].id, ep_id, sizeof(mapdb.episodes[0].id));
	Q_strlcpy(mapdb.episodes[0].command, ep_cmd, sizeof(mapdb.episodes[0].command));
	Q_strlcpy(mapdb.episodes[0].name, ep_name, sizeof(mapdb.episodes[0].name));
	mapdb.episodes[0].needsSkillSelect = true;

	mapdb.num_maps = out_count;
	mapdb.maps = Z_TagMallocz(sizeof(mapdb_map_t) * out_count, TAG_MAPDB);

	for (size_t i = 0, dst = 0; i < q_countof(zaero_maps) && dst < out_count; i++) {
		if (filter_by_fs && !has_map[i])
			continue;
		mapdb_map_t *m = &mapdb.maps[dst++];
		Q_strlcpy(m->bsp, zaero_maps[i].bsp, sizeof(m->bsp));
		Q_strlcpy(m->title, zaero_maps[i].title, sizeof(m->title));
		Q_strlcpy(m->episode, ep_id, sizeof(m->episode));
		Q_strlcpy(m->short_name, "ZAE", sizeof(m->short_name));
		m->unit = zaero_maps[i].unit;
		m->sp = !zaero_maps[i].dm_only;
		m->coop = !zaero_maps[i].dm_only;
		m->dm = zaero_maps[i].dm_only;
	}

	Com_DPrintf("mapdb.json not found; using built-in %s campaign fallback (%zu maps)\n",
	            ep_name, mapdb.num_maps);
	return true;
}

static bool MapDB_PopulateJuggernautFallback(const char *mod_dir)
{
	typedef struct {
		const char *bsp;
		const char *title;
	} jug_default_entry_t;

	// Verified directly from retail 1998 Juggernaut CD (JUGFULL/MAPS/*.BSP)
	static const jug_default_entry_t default_jug_maps[] = {
		{ "base1", "THE DESCENT" },
		{ "jug2",  "ICE CAVES" },
		{ "jug3",  "THE JUNGLE" },
		{ "jug4",  "THE DESCENT WALL" },
		{ "jug5",  "PROCESSING PLANT" },
		{ "jug6",  "LIVING QUARTERS" },
		{ "jug7",  "THE REC DECK" },
		{ "jug8",  "THE LABS" },
		{ "jug9",  "MEMORY CORE" },
		{ "jug10", "THE COMMAND TOWER" },
		{ "jug11", "THE FLIGHT DECK" },
		{ "jug12", "BORDER TOWN" },
		{ "jug13", "THE CIVIC CENTER" },
		{ "jug14", "THE SEWERS" },
		{ "jug15", "THE POWER PLANT" },
		{ "jug16", "THE LANDING SITE" },
		{ "jug17", "THE PRISON" },
		{ "jug18", "BIOCHAMBERS" },
		{ "jug19", "THE HEART OF DARKNESS" },
		{ "jug20", "ENGINEERING" },
		{ "jug21", "Bauth Chamber" },
		{ "jdm1",  "Deathmatch 1" },
		{ "jdm2",  "Deathmatch 2" },
		{ "jdm4",  "Deathmatch 4" },
		{ "jdm5",  "Deathmatch 5" },
	};

	const char *ep_id = (mod_dir && mod_dir[0]) ? mod_dir : "juggernaut";
	int mod_count = 0;
	void **mod_bsps = FS_ListFiles("maps", ".bsp", FS_PATH_GAME, &mod_count);

	jug_map_sort_entry_t sorted[128];
	size_t out_count = 0;

	if (mod_bsps && mod_count > 0) {
		for (int i = 0; i < mod_count && out_count < q_countof(sorted); i++) {
			char stem[MAX_QPATH];
			COM_StripExtension(stem, (const char *)mod_bsps[i], sizeof(stem));
			if (!stem[0])
				continue;
			Q_strlcpy(sorted[out_count].stem, stem, sizeof(sorted[out_count].stem));
			sorted[out_count].sort_key = Q2Exp_JuggernautMapSortKey(stem);
			out_count++;
		}
		qsort(sorted, out_count, sizeof(sorted[0]), MapDB_CompareJuggernautEntries);
	}
	if (mod_bsps)
		FS_FreeList(mod_bsps);

	if (out_count == 0) {
		for (size_t i = 0; i < q_countof(default_jug_maps) && out_count < q_countof(sorted); i++) {
			Q_strlcpy(sorted[out_count].stem, default_jug_maps[i].bsp, sizeof(sorted[out_count].stem));
			sorted[out_count].sort_key = Q2Exp_JuggernautMapSortKey(default_jug_maps[i].bsp);
			out_count++;
		}
	}

	mapdb.num_episodes = 1;
	mapdb.episodes = Z_TagMallocz(sizeof(mapdb_episode_t), TAG_MAPDB);
	Q_strlcpy(mapdb.episodes[0].id, ep_id, sizeof(mapdb.episodes[0].id));
	Q_strlcpy(mapdb.episodes[0].name, "Juggernaut: The New Story", sizeof(mapdb.episodes[0].name));
	mapdb.episodes[0].needsSkillSelect = true;
	if (Cmd_AliasCommand("newgame")) {
		Q_strlcpy(mapdb.episodes[0].command, "newgame", sizeof(mapdb.episodes[0].command));
	} else {
		Q_snprintf(mapdb.episodes[0].command, sizeof(mapdb.episodes[0].command),
		           "map %s", sorted[0].stem);
	}

	mapdb.num_maps = out_count;
	mapdb.maps = Z_TagMallocz(sizeof(mapdb_map_t) * out_count, TAG_MAPDB);

	for (size_t i = 0; i < out_count; i++) {
		mapdb_map_t *m = &mapdb.maps[i];
		const char *stem = sorted[i].stem;
		char title[64];

		Q_strlcpy(m->bsp, stem, sizeof(m->bsp));
		if (MapDB_ReadBspWorldspawnTitle(stem, title, sizeof(title))) {
			Q_strlcpy(m->title, title, sizeof(m->title));
		} else {
			const char *fallback_title = stem;
			for (size_t d = 0; d < q_countof(default_jug_maps); d++) {
				if (!Q_stricmp(stem, default_jug_maps[d].bsp)) {
					fallback_title = default_jug_maps[d].title;
					break;
				}
			}
			Q_strlcpy(m->title, fallback_title, sizeof(m->title));
		}
		Q_strlcpy(m->episode, ep_id, sizeof(m->episode));
		Q_strlcpy(m->short_name, "JUG", sizeof(m->short_name));
		m->unit = (uint8_t)((i < 255) ? (i + 1) : 255);
		bool dm_only = Q2Exp_IsJuggernautDmMap(stem);
		m->sp = !dm_only;
		m->coop = !dm_only;
		m->dm = dm_only;
	}

	Com_DPrintf("mapdb.json not found; using built-in Juggernaut campaign fallback (%zu maps)\n",
	            mapdb.num_maps);
	return true;
}

static bool MapDB_PopulateBlendoFallback(fntech2_profile_id_t profile_id)
{
	const bool is_tfol = (profile_id == FNTECH2_PROFILE_TFOL);
	const char *ep_id = is_tfol ? "tfol" : "gravitybone";
	const char *short_name = is_tfol ? "TFOL" : "GB";

	/* Parse maps.lst (format: <bsp> "<Title>") if shipped in pak0.pk3 */
	typedef struct {
		char bsp[MAX_QPATH];
		char title[MAX_QPATH];
	} lst_entry_t;

	lst_entry_t parsed[64];
	size_t num_parsed = 0;

	void *raw = NULL;
	int len = FS_LoadFile("maps.lst", &raw);
	if (len > 0 && raw) {
		const char *p = (const char *)raw;
		while (p && *p && num_parsed < q_countof(parsed)) {
			const char *bsp = COM_Parse(&p);
			if (!bsp || !bsp[0])
				break;
			const char *title = COM_Parse(&p);
			Q_strlcpy(parsed[num_parsed].bsp, bsp, sizeof(parsed[num_parsed].bsp));
			Q_strlcpy(parsed[num_parsed].title,
			          (title && title[0]) ? title : bsp,
			          sizeof(parsed[num_parsed].title));
			num_parsed++;
		}
		FS_FreeFile(raw);
	}

	if (num_parsed == 0) {
		if (!is_tfol) {
			Q_strlcpy(parsed[0].bsp, "parlo1", sizeof(parsed[0].bsp));
			Q_strlcpy(parsed[0].title, "Friendly Mutton Chops", sizeof(parsed[0].title));
			Q_strlcpy(parsed[1].bsp, "hof1", sizeof(parsed[1].bsp));
			Q_strlcpy(parsed[1].title, "Bad Finger Boogie", sizeof(parsed[1].title));
			num_parsed = 2;
		} else {
			Q_strlcpy(parsed[0].bsp, "b01", sizeof(parsed[0].bsp));
			Q_strlcpy(parsed[0].title, "Thirty Flights of Loving", sizeof(parsed[0].title));
			num_parsed = 1;
		}
	}

	bool has_embedded_gb = is_tfol && FS_FileExists("maps/parlo1.bsp");
	mapdb.num_episodes = is_tfol ? (has_embedded_gb ? 3 : 2) : 1;
	mapdb.episodes = Z_TagMallocz(sizeof(mapdb_episode_t) * mapdb.num_episodes, TAG_MAPDB);

	Q_strlcpy(mapdb.episodes[0].id, ep_id, sizeof(mapdb.episodes[0].id));
	Q_strlcpy(mapdb.episodes[0].command,
	          is_tfol ? "commentary 0 ; newgame" : "newgame",
	          sizeof(mapdb.episodes[0].command));
	Q_strlcpy(mapdb.episodes[0].name,
	          is_tfol ? "Thirty Flights of Loving" : "Gravity Bone",
	          sizeof(mapdb.episodes[0].name));
	mapdb.episodes[0].needsSkillSelect = false;

	if (is_tfol) {
		Q_strlcpy(mapdb.episodes[1].id, "tfol_commentary", sizeof(mapdb.episodes[1].id));
		Q_strlcpy(mapdb.episodes[1].command, "commentary 1 ; newgame", sizeof(mapdb.episodes[1].command));
		Q_strlcpy(mapdb.episodes[1].name, "Developer Commentary", sizeof(mapdb.episodes[1].name));
		mapdb.episodes[1].needsSkillSelect = false;

		if (has_embedded_gb) {
			Q_strlcpy(mapdb.episodes[2].id, "gravitybone", sizeof(mapdb.episodes[2].id));
			Q_strlcpy(mapdb.episodes[2].command, "commentary 0 ; maxclients 1 ; deathmatch 0 ; map parlo1",
			          sizeof(mapdb.episodes[2].command));
			Q_strlcpy(mapdb.episodes[2].name, "Gravity Bone", sizeof(mapdb.episodes[2].name));
			mapdb.episodes[2].needsSkillSelect = false;
		}
	}

	mapdb.num_maps = num_parsed;
	mapdb.maps = Z_TagMallocz(sizeof(mapdb_map_t) * num_parsed, TAG_MAPDB);
	for (size_t i = 0; i < num_parsed; i++) {
		mapdb_map_t *m = &mapdb.maps[i];
		Q_strlcpy(m->bsp, parsed[i].bsp, sizeof(m->bsp));
		Q_strlcpy(m->title, parsed[i].title, sizeof(m->title));
		Q_strlcpy(m->episode, ep_id, sizeof(m->episode));
		Q_strlcpy(m->short_name, short_name, sizeof(m->short_name));
		m->unit = (uint8_t)(i + 1);
		m->sp = true;
	}

	Com_DPrintf("Loaded Blendo campaign mapdb (%s, %zu maps)\n", ep_id, mapdb.num_maps);
	return true;
}

static bool MapDB_PopulateStandaloneMapsFallback(const char *ep_id,
                                                 const char *ep_name,
                                                 const char *short_name,
                                                 const classic_mapdb_entry_t *default_maps,
                                                 size_t num_default_maps,
                                                 const char *default_cmd)
{
	int fs_count = 0;
	void **bsp_files = FS_ListFiles("maps", ".bsp", 0, &fs_count);

	size_t out_count = (bsp_files && fs_count > 0) ? (size_t)fs_count : num_default_maps;
	if (out_count > 128)
		out_count = 128;

	mapdb.num_episodes = 1;
	mapdb.episodes = Z_TagMallocz(sizeof(mapdb_episode_t), TAG_MAPDB);
	Q_strlcpy(mapdb.episodes[0].id, ep_id, sizeof(mapdb.episodes[0].id));
	Q_strlcpy(mapdb.episodes[0].name, ep_name, sizeof(mapdb.episodes[0].name));
	mapdb.episodes[0].needsSkillSelect = false;

	mapdb.num_maps = out_count;
	mapdb.maps = Z_TagMallocz(sizeof(mapdb_map_t) * out_count, TAG_MAPDB);

	if (bsp_files && fs_count > 0) {
		for (size_t i = 0; i < out_count; i++) {
			const char *raw = (const char *)bsp_files[i];
			char stem[MAX_QPATH];
			COM_StripExtension(stem, raw, sizeof(stem));
			mapdb_map_t *m = &mapdb.maps[i];
			Q_strlcpy(m->bsp, stem, sizeof(m->bsp));
			Q_strlcpy(m->title, stem, sizeof(m->title));
			Q_strlcpy(m->episode, ep_id, sizeof(m->episode));
			Q_strlcpy(m->short_name, short_name, sizeof(m->short_name));
			m->unit = (uint8_t)((i < 255) ? (i + 1) : 255);
			m->dm = true;
			m->tdm = true;
			m->ctf = true;
		}
		Q_snprintf(mapdb.episodes[0].command, sizeof(mapdb.episodes[0].command),
		           "map %s", mapdb.maps[0].bsp);
		FS_FreeList(bsp_files);
	} else {
		if (bsp_files)
			FS_FreeList(bsp_files);
		Q_strlcpy(mapdb.episodes[0].command, default_cmd, sizeof(mapdb.episodes[0].command));
		for (size_t i = 0; i < out_count; i++) {
			mapdb_map_t *m = &mapdb.maps[i];
			Q_strlcpy(m->bsp, default_maps[i].bsp, sizeof(m->bsp));
			Q_strlcpy(m->title, default_maps[i].title, sizeof(m->title));
			Q_strlcpy(m->episode, ep_id, sizeof(m->episode));
			Q_strlcpy(m->short_name, short_name, sizeof(m->short_name));
			m->unit = default_maps[i].unit;
			m->dm = true;
			m->tdm = true;
			m->ctf = true;
		}
	}

	Com_DPrintf("Loaded %s mapdb fallback (%zu maps)\n", ep_name, mapdb.num_maps);
	return true;
}

static bool MapDB_PopulateAqtionFallback(void)
{
	static const classic_mapdb_entry_t default_maps[] = {
		{ "urban",      "Urban",          1 },
		{ "jungle1",    "Jungle",         2 },
		{ "actcity2",   "Action City 2",  3 },
		{ "teamjungle", "Team Jungle",    4 },
		{ "cliff",      "Cliff",          5 },
		{ "tjt",        "Tokyo Jungle",   6 },
		{ "urban2",     "Urban 2",        7 },
		{ "city",       "City",           8 },
	};
	return MapDB_PopulateStandaloneMapsFallback("action", "AQtion", "AQ2",
	                                            default_maps, q_countof(default_maps), "map urban");
}

static bool MapDB_PopulateDDayFallback(void)
{
	static const classic_mapdb_entry_t default_maps[] = {
		{ "dday1",   "Omaha Beach (DDay 1)", 1 },
		{ "dday2",   "DDay 2",               2 },
		{ "dday3",   "DDay 3",               3 },
		{ "dday4",   "DDay 4",               4 },
		{ "dday5",   "DDay 5",               5 },
		{ "inland1", "Inland 1",             6 },
		{ "invade1", "Invade 1",             7 },
		{ "soviet1", "Soviet 1",             8 },
	};
	return MapDB_PopulateStandaloneMapsFallback("dday", "D-Day: Normandy", "DDAY",
	                                            default_maps, q_countof(default_maps), "map dday1");
}

static void MapDB_PopulatePaintball2Fallback(void)
{
	static const classic_mapdb_entry_t default_maps[] = {
		{ "pb2dm1",        "PB2DM1",        1 },
		{ "arenaball",     "Arenaball",     2 },
		{ "midnight2",     "Midnight 2",    3 },
		{ "castle1",       "Castle 1",      4 },
		{ "hca_fort",      "HCA Fort",      5 },
		{ "siegecastle",   "Siege Castle",  6 },
		{ "bombsaway",     "Bombs Away",    7 },
		{ "pball_shreds1", "Shreds 1",      8 },
	};
	MapDB_PopulateStandaloneMapsFallback("pball", "Digital Paint: Paintball 2", "PB2",
	                                     default_maps, q_countof(default_maps), "map pb2dm1");
}

static void MapDB_PopulateKingpinFallback(void)
{
	static const classic_mapdb_entry_t default_maps[] = {
		{ "sr1",       "Skidrow (Street)",         1 },
		{ "bar_sr",    "Skidrow (Bar)",            2 },
		{ "pawn_sr",   "Skidrow (Pawn-O-Matic)",   3 },
		{ "sr2",       "Skidrow (Back Alleys)",    4 },
		{ "sewer",     "Skidrow (Sewers)",         5 },
		{ "sr3",       "Skidrow (Warehouse)",      6 },
		{ "bike",      "Skidrow (Motorcycle)",     7 },
		{ "pv_h",      "Poisonville (Hub)",        8 },
		{ "sy_h",      "Shipyard",                 9 },
		{ "steeltown", "Steeltown",               10 },
		{ "rc1",       "Radio City",              11 },
		{ "kpdm1",     "Turf War",                12 },
	};
	MapDB_PopulateStandaloneMapsFallback("main", "Kingpin: Life of Crime", "KP",
	                                     default_maps, q_countof(default_maps), "map sr1");
	for (size_t i = 0; i < mapdb.num_maps; i++) {
		mapdb_map_t *m = &mapdb.maps[i];
		for (size_t j = 0; j < q_countof(default_maps); j++) {
			if (!Q_stricmp(m->bsp, default_maps[j].bsp)) {
				Q_strlcpy(m->title, default_maps[j].title, sizeof(m->title));
				break;
			}
		}
		bool dm_only = !Q_strncasecmp(m->bsp, "kpdm", 4) || !Q_strncasecmp(m->bsp, "team_", 5);
		m->sp = !dm_only;
		m->dm = true;
		m->tdm = true;
		m->ctf = false;
	}
	if (mapdb.num_episodes > 0) {
		mapdb.episodes[0].needsSkillSelect = true;
		if (FS_FileExists("maps/sr1.bsp")) {
			Q_strlcpy(mapdb.episodes[0].command, "maxclients 1 ; deathmatch 0 ; map sr1",
			          sizeof(mapdb.episodes[0].command));
		}
	}
}

static void MapDB_PopulateQ1Fallback(void)
{
	static const classic_mapdb_entry_t default_maps[] = {
		{ "start", "Introduction",               1 },
		{ "e1m1",  "The Slipgate Complex",       2 },
		{ "e1m2",  "Castle of the Damned",       3 },
		{ "e2m1",  "The Installation",           4 },
		{ "e3m1",  "Termination Central",        5 },
		{ "e4m1",  "The Sewage System",          6 },
		{ "end",   "Shub-Niggurath's Pit",       7 },
		{ "dm1",   "Place of Two Deaths",        8 },
	};
	MapDB_PopulateStandaloneMapsFallback("id1", "Quake", "Q1",
	                                     default_maps, q_countof(default_maps), "map start");
}

static void MapDB_PopulateSiNFallback(void)
{
	static const classic_mapdb_entry_t default_maps[] = {
		{ "bank",    "Freeport Bank",            1 },
		{ "docks",   "Freeport Docks",           2 },
		{ "silo",    "Missile Silo",             3 },
		{ "dam",     "Hoover Dam",               4 },
		{ "museum",  "Something of a Paradox",   5 },
		{ "behind",  "Behind the Scenes",        6 },
		{ "sin1",    "SinTEK Complex",           7 },
	};
	const bool is_wos = fs_game && !Q_stricmp(fs_game->string, "2015");
	MapDB_PopulateStandaloneMapsFallback(
		is_wos ? "2015" : "base",
		is_wos ? "SiN: Wages of Sin" : "SiN",
		is_wos ? "WOS" : "SIN",
		default_maps, q_countof(default_maps),
		is_wos ? "map behind" : "map bank");
}

static void MapDB_PopulateHeretic2Fallback(void)
{
	static const classic_mapdb_entry_t default_maps[] = {
		{ "ssdocks",       "Silverspring Docks",        1 },
		{ "sswarehouse",   "Silverspring Warehouses",   2 },
		{ "sstown",        "The Town of Silverspring",  3 },
		{ "sspalace",      "Silverspring Palace",       4 },
		{ "Dmireswamp",    "Darkmire Swamps",           5 },
		{ "andhealer",     "Andoria Healer's Tower",    6 },
		{ "andslums",      "Andoria Slums",             7 },
		{ "andplaza",      "Andoria Plaza",             8 },
		{ "andacademic",   "Andoria Academic Quarters", 9 },
		{ "kellcaves",     "Kell Caves",                10 },
		{ "canyon",        "Katlit'k Canyon",           11 },
		{ "hive1",         "K'Chekrik Hive",            12 },
		{ "hive2",         "K'Chekrik Hive 2",          13 },
		{ "gauntlet",      "The Gauntlet",              14 },
		{ "hivetrialpit",  "The Trial Pit",             15 },
		{ "hivepriestess", "Lair of the Mothers",       16 },
		{ "oglemine1",     "Ogle Mines",                17 },
		{ "oglemine2",     "Ogle Mines 2",              18 },
		{ "dungeon",       "Morcalavin's Dungeon",      19 },
		{ "cloudhub",      "Cloud Fortress",            20 },
		{ "cloudlabs",     "Cloud Fortress Labs",       21 },
		{ "cloudquarters", "Cloud Living Quarters",     22 },
		{ "cloudsanctum",  "Morcalavin's Inner Sanctum",23 },
		{ "tutorial",      "Heretic II Training Level", 24 },
		{ "dmandoria",     "Andoria Arena (DM)",        25 },
		{ "dmcanyon",      "Canyon Arena (DM)",         26 },
		{ "dmcloud",       "Cloud Arena (DM)",          27 },
		{ "dmhive",        "Hive Arena (DM)",           28 },
	};
	MapDB_PopulateStandaloneMapsFallback("base", "Heretic II", "H2",
	                                     default_maps, q_countof(default_maps), "map ssdocks");
}

static void MapDB_PopulateDaikatanaFallback(void)
{
	static const struct {
		const char *bsp;
		const char *title;
		const char *episode;
		const char *short_name;
		uint8_t     unit;
		bool        dm_only;
	} dk_maps[] = {
		{ "e1m1a", "The Marsh [Part 1]",       "dk_ep1", "E1", 1, false },
		{ "e1m1b", "The Marsh [Part 2]",       "dk_ep1", "E1", 2, false },
		{ "e1m1c", "The Marsh [Part 3]",       "dk_ep1", "E1", 3, false },
		{ "e1m2a", "Sewer System [Part 1]",    "dk_ep1", "E1", 4, false },
		{ "e1m3a", "Solitary [Part 1]",        "dk_ep1", "E1", 5, false },
		{ "e1m4a", "Crematorium [Part 1]",     "dk_ep1", "E1", 6, false },
		{ "e1m5a", "Processing [Part 1]",      "dk_ep1", "E1", 7, false },
		{ "e1m6a", "Icelab [Part 1]",          "dk_ep1", "E1", 8, false },
		{ "e1m7a", "Vault [Part 1]",           "dk_ep1", "E1", 9, false },
		{ "e2m1a", "Lemnos Isle [Part 1]",     "dk_ep2", "E2", 1, false },
		{ "e2m2a", "Catacomb [Part 1]",        "dk_ep2", "E2", 2, false },
		{ "e2m2b", "Catacomb [Part 2]",        "dk_ep2", "E2", 3, false },
		{ "e2m2c", "Catacomb [Part 3]",        "dk_ep2", "E2", 4, false },
		{ "e2m3a", "Athens [Part 1]",          "dk_ep2", "E2", 5, false },
		{ "e2m4a", "Acropolis [Part 1]",       "dk_ep2", "E2", 6, false },
		{ "e2m5a", "Lair of Medusa [Part 1]",  "dk_ep2", "E2", 7, false },
		{ "e3m1a", "Plague Village [Part 1]",  "dk_ep3", "E3", 1, false },
		{ "e3m2a", "Passage",                  "dk_ep3", "E3", 2, false },
		{ "e3m3a", "Dungeon [Part 1]",         "dk_ep3", "E3", 3, false },
		{ "e3m4a", "Wyndrax Tower [Part 1]",   "dk_ep3", "E3", 4, false },
		{ "e3m5a", "Crypt of Nharre",          "dk_ep3", "E3", 5, false },
		{ "e3m6a", "Gharroth's Throne",        "dk_ep3", "E3", 6, false },
		{ "e4m1a", "Alcatraz [Part 1]",        "dk_ep4", "E4", 1, false },
		{ "e4m2a", "Beneath The Rock [Part 1]","dk_ep4", "E4", 2, false },
		{ "e4m3a", "Tower of Crime [Part 1]",  "dk_ep4", "E4", 3, false },
		{ "e4m4a", "Mishima Labs [Part 1]",    "dk_ep4", "E4", 4, false },
		{ "e4m5a", "Mishima's Hideout",        "dk_ep4", "E4", 5, false },
		{ "e4m6a", "S.E.A.L. Center [Part 1]", "dk_ep4", "E4", 6, false },
		{ "e1dm1", "Gibbler on the Roof",      "dk_dm",  "DM", 1, true  },
		{ "e3dm2", "Shallow Grave",            "dk_dm",  "DM", 2, true  },
	};

	static const struct {
		const char *id;
		const char *name;
		const char *default_map;
		bool        needs_skill;
	} dk_eps[] = {
		{ "dk_ep1", "Episode 1: Japan 2455 AD",        "e1m1a", true  },
		{ "dk_ep2", "Episode 2: Ancient Greece",       "e2m2a", true  },
		{ "dk_ep3", "Episode 3: Medieval Norway",      "e3m2a", true  },
		{ "dk_ep4", "Episode 4: San Francisco 2030",   "e4m1a", true  },
		{ "dk_dm",  "Daikatana Deathmatch",            "e1dm1", false },
	};

	bool has_map[q_countof(dk_maps)];
	size_t available = 0;
	for (size_t i = 0; i < q_countof(dk_maps); i++) {
		has_map[i] = FS_FileExists(va("maps/%s.bsp", dk_maps[i].bsp));
		if (has_map[i])
			available++;
	}
	const bool filter = available > 0;

	size_t ep_count = 0;
	size_t ep_indices[q_countof(dk_eps)];
	const char *ep_first_map[q_countof(dk_eps)];
	for (size_t e = 0; e < q_countof(dk_eps); e++) {
		const char *first_bsp = NULL;
		for (size_t i = 0; i < q_countof(dk_maps); i++) {
			if (strcmp(dk_maps[i].episode, dk_eps[e].id) != 0)
				continue;
			if (!filter || has_map[i]) {
				first_bsp = dk_maps[i].bsp;
				break;
			}
		}
		if (first_bsp) {
			ep_indices[ep_count] = e;
			ep_first_map[ep_count] = first_bsp;
			ep_count++;
		}
	}

	if (ep_count == 0) {
		ep_count = 1;
		ep_indices[0] = 0;
		ep_first_map[0] = "e1m1a";
	}

	mapdb.num_episodes = ep_count;
	mapdb.episodes = Z_TagMallocz(sizeof(mapdb_episode_t) * ep_count, TAG_MAPDB);
	for (size_t i = 0; i < ep_count; i++) {
		size_t e = ep_indices[i];
		Q_strlcpy(mapdb.episodes[i].id, dk_eps[e].id, sizeof(mapdb.episodes[i].id));
		Q_strlcpy(mapdb.episodes[i].name, dk_eps[e].name, sizeof(mapdb.episodes[i].name));
		Q_snprintf(mapdb.episodes[i].command, sizeof(mapdb.episodes[i].command),
		           "map %s", ep_first_map[i]);
		mapdb.episodes[i].needsSkillSelect = dk_eps[e].needs_skill;
	}

	size_t out_count = filter ? available : q_countof(dk_maps);
	mapdb.num_maps = out_count;
	mapdb.maps = Z_TagMallocz(sizeof(mapdb_map_t) * out_count, TAG_MAPDB);
	for (size_t i = 0, dst = 0; i < q_countof(dk_maps) && dst < out_count; i++) {
		if (filter && !has_map[i])
			continue;
		mapdb_map_t *m = &mapdb.maps[dst++];
		Q_strlcpy(m->bsp, dk_maps[i].bsp, sizeof(m->bsp));
		Q_strlcpy(m->title, dk_maps[i].title, sizeof(m->title));
		Q_strlcpy(m->episode, dk_maps[i].episode, sizeof(m->episode));
		Q_strlcpy(m->short_name, dk_maps[i].short_name, sizeof(m->short_name));
		m->unit = dk_maps[i].unit;
		m->sp = !dk_maps[i].dm_only;
		m->coop = !dk_maps[i].dm_only;
		m->dm = true;
		m->tdm = true;
	}

	Com_DPrintf("Loaded Daikatana mapdb fallback (%zu episodes, %zu maps)\n",
	            mapdb.num_episodes, mapdb.num_maps);
}

static void MapDB_PopulateSoFFallback(void)
{
	typedef struct {
		const char *bsp;
		const char *title;
		uint8_t unit;
		bool is_dm;
		bool is_ctf;
	} sof_mapdb_entry_t;

	static const sof_mapdb_entry_t sof_maps[] = {
		/* Training & Campaign Missions (filtered by mounted PAKs) */
		{ "tut1",       "Training Facility",          1,  false, false },
		{ "tsr1",       "New York: Subway",           2,  false, false },
		{ "tsr2",       "New York: Subway Station",   3,  false, false },
		{ "trn1",       "Africa: The Train",          4,  false, false },
		{ "arm1",       "The Shop: Briefing 1",       5,  false, false },
		{ "kos1",       "Kosovo: Town",               6,  false, false },
		{ "kos2",       "Kosovo: Streets",            7,  false, false },
		{ "kos3",       "Kosovo: Hangar",             8,  false, false },
		{ "sib1",       "Siberia: Base Perimeter",    9,  false, false },
		{ "sib2",       "Siberia: Missile Complex",  10,  false, false },
		{ "sib3",       "Siberia: Silo Control",     11,  false, false },
		{ "arm2",       "The Shop: Briefing 2",      12,  false, false },
		{ "irq1a",      "Iraq: Oil Refinery 1",      13,  false, false },
		{ "irq1b",      "Iraq: Oil Refinery 2",      14,  false, false },
		{ "nyc1",       "New York: Hotel",           15,  false, false },
		{ "nyc2",       "New York: Sewers",          16,  false, false },
		{ "nyc3",       "New York: Warehouse",       17,  false, false },
		{ "sud1",       "Sudan: Slaughterhouse",     18,  false, false },
		{ "sud2",       "Sudan: Compound",           19,  false, false },
		{ "sud3",       "Sudan: Weapons Depot",      20,  false, false },
		{ "arm3",       "The Shop: Briefing 3",      21,  false, false },
		{ "jpn1",       "Tokyo: Streets",            22,  false, false },
		{ "jpn2",       "Tokyo: Office Tower",       23,  false, false },
		{ "jpn3",       "Tokyo: Penthouse",          24,  false, false },
		{ "irq2a",      "Iraq: Desert Airfield 1",   25,  false, false },
		{ "irq2b",      "Iraq: Desert Airfield 2",   26,  false, false },
		{ "irq3a",      "Iraq: Bunker Complex 1",    27,  false, false },
		{ "irq3b",      "Iraq: Bunker Complex 2",    28,  false, false },
		{ "ger1",       "Germany: Castle Outer",     29,  false, false },
		{ "ger2",       "Germany: Castle Interior",  30,  false, false },
		{ "ger3",       "Germany: Underground Lab",  31,  false, false },
		{ "ger4",       "Germany: Missile Core",     32,  false, false },
		/* Multiplayer Deathmatch & CTF Maps */
		{ "dm/nycdm1",  "NYC Alley (DM)",            33,  true,  false },
		{ "dm/nycdm2",  "NYC Subway (DM)",           34,  true,  false },
		{ "dm/nycdm3",  "NYC Rooftop (DM)",          35,  true,  false },
		{ "dm/nycdm4",  "NYC Warehouse (DM)",        36,  true,  false },
		{ "dm/nycdm5",  "NYC Sewers (DM)",           37,  true,  false },
		{ "dm/kosdm1",  "Kosovo Ruins (DM)",         38,  true,  false },
		{ "dm/irqdm1",  "Iraq Refinery (DM)",        39,  true,  false },
		{ "dm/irqdm2",  "Iraq Compound (DM)",        40,  true,  false },
		{ "dm/jpndm2",  "Tokyo Tower (DM)",          41,  true,  false },
		{ "dm/suddm1",  "Sudan Yard (DM)",           42,  true,  false },
		{ "dm/suddm2",  "Sudan Depot (DM)",          43,  true,  false },
		{ "dm/suddm3",  "Sudan Complex (DM)",        44,  true,  false },
		{ "dm/raven",   "Raven Offices (DM)",        45,  true,  false },
		{ "dm/nycctf1", "NYC Capture (CTF)",         46,  true,  true  },
		{ "dm/irqctf1", "Iraq Capture (CTF)",        47,  true,  true  },
		{ "dm/jpnctf1", "Tokyo Capture (CTF)",       48,  true,  true  },
		{ "dm/sibctf1", "Siberia Capture (CTF)",     49,  true,  true  },
		{ "dm/sudctf1", "Sudan Capture 1 (CTF)",     50,  true,  true  },
		{ "dm/sudctf2", "Sudan Capture 2 (CTF)",     51,  true,  true  },
		{ "dm/gerctf1", "Germany Capture (CTF)",     52,  true,  true  },
	};

	bool has_map[q_countof(sof_maps)];
	size_t available = 0;
	for (size_t i = 0; i < q_countof(sof_maps); i++) {
		has_map[i] = FS_FileExists(va("maps/%s.bsp", sof_maps[i].bsp));
		if (has_map[i])
			available++;
	}
	bool filter_by_fs = available > 0;
	size_t out_count = filter_by_fs ? available : q_countof(sof_maps);

	mapdb.num_episodes = 2;
	mapdb.episodes = Z_TagMallocz(sizeof(mapdb_episode_t) * 2, TAG_MAPDB);
	Q_strlcpy(mapdb.episodes[0].id, "sof_campaign", sizeof(mapdb.episodes[0].id));
	Q_strlcpy(mapdb.episodes[0].name, "Soldier of Fortune", sizeof(mapdb.episodes[0].name));
	Q_strlcpy(mapdb.episodes[0].command,
	          has_map[1] ? "maxclients 1 ; deathmatch 0 ; map tsr1" : "maxclients 1 ; deathmatch 0 ; map tut1",
	          sizeof(mapdb.episodes[0].command));
	mapdb.episodes[0].needsSkillSelect = true;

	Q_strlcpy(mapdb.episodes[1].id, "sof_dm", sizeof(mapdb.episodes[1].id));
	Q_strlcpy(mapdb.episodes[1].name, "Soldier of Fortune Deathmatch", sizeof(mapdb.episodes[1].name));
	Q_strlcpy(mapdb.episodes[1].command, "deathmatch 1 ; map dm/nycdm1", sizeof(mapdb.episodes[1].command));
	mapdb.episodes[1].needsSkillSelect = false;

	mapdb.num_maps = out_count;
	mapdb.maps = Z_TagMallocz(sizeof(mapdb_map_t) * out_count, TAG_MAPDB);

	for (size_t i = 0, dst = 0; i < q_countof(sof_maps) && dst < out_count; i++) {
		if (filter_by_fs && !has_map[i])
			continue;
		mapdb_map_t *m = &mapdb.maps[dst++];
		Q_strlcpy(m->bsp, sof_maps[i].bsp, sizeof(m->bsp));
		Q_strlcpy(m->title, sof_maps[i].title, sizeof(m->title));
		Q_strlcpy(m->episode, sof_maps[i].is_dm ? "sof_dm" : "sof_campaign", sizeof(m->episode));
		Q_strlcpy(m->short_name, "SOF", sizeof(m->short_name));
		m->unit = sof_maps[i].unit;
		m->sp = !sof_maps[i].is_dm;
		m->coop = !sof_maps[i].is_dm;
		m->dm = sof_maps[i].is_dm;
		m->tdm = sof_maps[i].is_dm;
		m->ctf = sof_maps[i].is_ctf;
	}

	Com_DPrintf("Loaded Soldier of Fortune mapdb fallback (%zu maps)\n", mapdb.num_maps);
}

static void MapDB_PopulateClassicFallback(void)
{
	const fntech2_profile_id_t profile_id = Com_ActiveGameProfileId();
	if (profile_id == FNTECH2_PROFILE_SOF) {
		MapDB_PopulateSoFFallback();
		return;
	}
	if (profile_id == FNTECH2_PROFILE_GRAVITYBONE || profile_id == FNTECH2_PROFILE_TFOL) {
		MapDB_PopulateBlendoFallback(profile_id);
		return;
	}
	if (profile_id == FNTECH2_PROFILE_AQTION || (fs_game && !Q_stricmp(fs_game->string, "action"))) {
		MapDB_PopulateAqtionFallback();
		return;
	}
	if (profile_id == FNTECH2_PROFILE_DDAY || (fs_game && !Q_stricmp(fs_game->string, "dday"))) {
		MapDB_PopulateDDayFallback();
		return;
	}
	if (profile_id == FNTECH2_PROFILE_PAINTBALL2 || (fs_game && !Q_stricmp(fs_game->string, "pball"))) {
		MapDB_PopulatePaintball2Fallback();
		return;
	}
	if (profile_id == FNTECH2_PROFILE_KINGPIN) {
		MapDB_PopulateKingpinFallback();
		return;
	}
	if (profile_id == FNTECH2_PROFILE_Q1 || profile_id == FNTECH2_PROFILE_Q1RE) {
		MapDB_PopulateQ1Fallback();
		return;
	}
	if (profile_id == FNTECH2_PROFILE_SIN) {
		MapDB_PopulateSiNFallback();
		return;
	}
	if (profile_id == FNTECH2_PROFILE_HERETIC2) {
		MapDB_PopulateHeretic2Fallback();
		return;
	}
	if (profile_id == FNTECH2_PROFILE_DAIKATANA) {
		MapDB_PopulateDaikatanaFallback();
		return;
	}
	if (profile_id == FNTECH2_PROFILE_UFOAI) {
		// UFO:AI manages its own campaigns, geoscape, and skirmish map definitions
		// via base/ufos/*.ufo scripts rather than Quake II's mapdb.json.
		return;
	}
	if (profile_id == FNTECH2_PROFILE_ANACHRONOX) {
		static const classic_mapdb_entry_t anox_known[] = {
			{ "demo_whitendon", "Whitendon Village (Demo)",           1 },
			{ "demo_levant",    "Hephaestus: Levant (Demo)",          2 },
			{ "demo_flashback", "The Bricks Flashback (Demo)",        3 },
			{ "black",          "Anachronox Title / Intro",           4 },
			{ "bricks",         "Anachronox: The Bricks",             5 },
			{ "slums",          "Anachronox: The Slums",              6 },
			{ "rowdy",          "Rowdy's Bar & Boots' Office",        7 },
			{ "tours",          "Tours District",                     8 },
			{ "sender",         "Sender Station",                     9 },
			{ "sunder",         "Sunder: MysTech Research",          10 },
			{ "democratus",     "Democratus",                        11 },
			{ "whitendon",      "Democratus: Whitendon",             12 },
			{ "hephaestus",     "Hephaestus",                        13 },
			{ "levant",         "Hephaestus: Levant",                14 },
			{ "limbus",         "Limbus",                            15 },
			{ "krapton",        "Krapton",                           16 },
			{ "hive",           "The Hive",                          17 },
		};
		int fs_count = 0;
		void **bsp_files = FS_ListFiles("maps", ".bsp", 0, &fs_count);
		size_t out_count = (bsp_files && fs_count > 0) ? (size_t)fs_count : 4;
		if (out_count > 128)
			out_count = 128;

		mapdb.num_episodes = 1;
		mapdb.episodes = Z_TagMallocz(sizeof(mapdb_episode_t), TAG_MAPDB);
		Q_strlcpy(mapdb.episodes[0].id, "anachronox", sizeof(mapdb.episodes[0].id));
		Q_strlcpy(mapdb.episodes[0].name, "Anachronox", sizeof(mapdb.episodes[0].name));
		mapdb.episodes[0].needsSkillSelect = false;

		mapdb.num_maps = out_count;
		mapdb.maps = Z_TagMallocz(sizeof(mapdb_map_t) * out_count, TAG_MAPDB);

		if (bsp_files && fs_count > 0) {
			const char *preferred_start = NULL;
			for (size_t i = 0; i < out_count; i++) {
				char stem[MAX_QPATH];
				COM_StripExtension(stem, (const char *)bsp_files[i], sizeof(stem));
				mapdb_map_t *m = &mapdb.maps[i];
				Q_strlcpy(m->bsp, stem, sizeof(m->bsp));
				const char *nice_title = stem;
				for (size_t k = 0; k < q_countof(anox_known); k++) {
					if (!Q_stricmp(stem, anox_known[k].bsp)) {
						nice_title = anox_known[k].title;
						break;
					}
				}
				Q_strlcpy(m->title, nice_title, sizeof(m->title));
				Q_strlcpy(m->episode, "anachronox", sizeof(m->episode));
				Q_strlcpy(m->short_name, "ANOX", sizeof(m->short_name));
				m->unit = (uint8_t)((i < 255) ? (i + 1) : 255);
				m->sp = true;
				if (!Q_stricmp(stem, "bricks") || !Q_stricmp(stem, "demo_whitendon")) {
					preferred_start = m->bsp;
				}
			}
			if (!preferred_start) {
				for (size_t i = 0; i < out_count; i++) {
					if (Q_stricmp(mapdb.maps[i].bsp, "black")) {
						preferred_start = mapdb.maps[i].bsp;
						break;
					}
				}
			}
			Q_snprintf(mapdb.episodes[0].command, sizeof(mapdb.episodes[0].command),
			           "maxclients 1 ; deathmatch 0 ; map %s",
			           preferred_start ? preferred_start : mapdb.maps[0].bsp);
			FS_FreeList(bsp_files);
		} else {
			for (size_t i = 0; i < out_count; i++) {
				mapdb_map_t *m = &mapdb.maps[i];
				Q_strlcpy(m->bsp, anox_known[i].bsp, sizeof(m->bsp));
				Q_strlcpy(m->title, anox_known[i].title, sizeof(m->title));
				Q_strlcpy(m->episode, "anachronox", sizeof(m->episode));
				Q_strlcpy(m->short_name, "ANOX", sizeof(m->short_name));
				m->unit = anox_known[i].unit;
				m->sp = true;
			}
			Q_strlcpy(mapdb.episodes[0].command, "maxclients 1 ; deathmatch 0 ; map demo_whitendon",
			          sizeof(mapdb.episodes[0].command));
			if (bsp_files)
				FS_FreeList(bsp_files);
		}
		Com_DPrintf("Loaded Anachronox mapdb fallback (%zu maps)\n", mapdb.num_maps);
		return;
	}
	if (profile_id == FNTECH2_PROFILE_QW) {
		static const classic_mapdb_entry_t qw_maps[] = {
			{ "dm4",   "The Bad Place",               1 },
			{ "dm6",   "The Dark Zone",               2 },
			{ "dm2",   "Claustrophobopolis",          3 },
			{ "dm3",   "The Abandoned Base",          4 },
			{ "dm1",   "Place of Two Deaths",         5 },
			{ "dm5",   "The Cistern",                 6 },
			{ "start", "Introduction",                7 },
			{ "e1m1",  "The Slipgate Complex",        8 },
		};
		MapDB_PopulateStandaloneMapsFallback("qw", "QuakeWorld", "QW",
		                                     qw_maps, q_countof(qw_maps), "deathmatch 1 ; map dm4");
		return;
	}
	if (profile_id == FNTECH2_PROFILE_HEXEN2) {
		static const classic_mapdb_entry_t h2_hubs[] = {
			{ "demo1",    "Hub 1: Blackmarsh",             1 },
			{ "meso2",    "Hub 2: Mazaera",                2 },
			{ "egypt1",   "Hub 3: Thysis",                 3 },
			{ "romeric1", "Hub 4: Septimus",               4 },
			{ "cath",     "Hub 5: Cathedral",              5 },
			{ "keep1",    "Portal of Praevus: Tulku",      6 },
		};
		MapDB_PopulateStandaloneMapsFallback("data1", "Hexen II", "HX2",
		                                     h2_hubs, q_countof(h2_hubs), "map demo1");
		return;
	}
	if (profile_id == FNTECH2_PROFILE_HEXENWORLD) {
		static const classic_mapdb_entry_t hw_maps[] = {
			{ "hw1",      "Raven's Keep (HW1)",            1 },
			{ "hw2",      "The Citadel (HW2)",             2 },
			{ "hw3",      "Halls of Chaos (HW3)",          3 },
			{ "hw4",      "Tomb of Shadows (HW4)",         4 },
			{ "hw5",      "Temple of Thysis (HW5)",        5 },
			{ "siege",    "Siege: Castle of Chaos",        6 },
			{ "ravdm1",   "Raven Deathmatch 1",            7 },
			{ "demo1",    "Blackmarsh Courtyard",          8 },
		};
		MapDB_PopulateStandaloneMapsFallback("hw", "HexenWorld", "HW",
		                                     hw_maps, q_countof(hw_maps), "deathmatch 1 ; map hw1");
		return;
	}

	static const classic_mapdb_entry_t q2_units[] = {
		{ "base1",   "Unit 1: Base",            1 },
		{ "bunk1",   "Unit 2: Warehouse",       2 },
		{ "jail1",   "Unit 3: Jail",            3 },
		{ "mintro",  "Unit 4: Mines",           4 },
		{ "fact1",   "Unit 5: Factory",         5 },
		{ "power1",  "Unit 6: Power & Cooling", 6 },
		{ "biggun",  "Unit 7: Big Gun",         7 },
		{ "hangar1", "Unit 8: Hangar",          8 },
		{ "city1",   "Unit 9: City",            9 },
		{ "boss1",   "Unit 10: Boss",           10 },
	};
	static const classic_mapdb_entry_t xatrix_units[] = {
		{ "xswamp",   "Unit 1: Swamps",         1 },
		{ "xcompnd1", "Unit 2: Compound",       2 },
		{ "xware",    "Unit 3: Warehouse",      3 },
		{ "xsewer1",  "Unit 4: Sewer",          4 },
		{ "xship",    "Unit 5: Moon Base",      5 },
	};
	static const classic_mapdb_entry_t rogue_units[] = {
		{ "rmine1",   "Unit 1: Mines",          1 },
		{ "rware1",   "Unit 2: Warehouse",      2 },
		{ "rhangar1", "Unit 3: Hangar",         3 },
		{ "rbase1",   "Unit 4: Research",       4 },
		{ "rboss",    "Unit 5: Widow's Lair",   5 },
	};
	static const classic_mapdb_entry_t demo_units[] = {
		{ "base1", "Outer Base",    1 },
		{ "base2", "Installation",  2 },
		{ "base3", "Comm Center",   3 },
		{ "q2dm1", "The Edge",      4 },
	};
	static const classic_mapdb_entry_t q2test_units[] = {
		{ "demo1", "Outer Base",    1 },
		{ "demo2", "Installation",  2 },
		{ "demo3", "Comm Center",   3 },
	};
	static const classic_mapdb_entry_t ctf_maps[] = {
		{ "q2ctf1", "McKinley Revival", 1 },
		{ "q2ctf2", "Stronghold Opposition", 2 },
		{ "q2ctf3", "The Smelter", 3 },
		{ "q2ctf4", "Outlands", 4 },
		{ "q2ctf5", "Capture Showdown", 5 },
		{ "q2ctf6", "Frontier", 6 },
		{ "q2ctf7", "The Frag Pipe", 7 },
		{ "q2ctf8", "Strike", 8 },
	};

	const char *ep_id = "baseq2";
	const char *ep_cmd = "newgame";
	const char *ep_name = "Quake II";
	const char *short_name = "Q2";
	const classic_mapdb_entry_t *entries = q2_units;
	size_t num_entries = q_countof(q2_units);
	bool is_dm_episode = false;

	if (profile_id == FNTECH2_PROFILE_Q2_TEST) {
		ep_id = "q2test";
		ep_cmd = "newgame";
		ep_name = "Quake II Test";
		short_name = "Q2T";
		entries = q2test_units;
		num_entries = q_countof(q2test_units);
	} else if (profile_id == FNTECH2_PROFILE_Q2_DEMO) {
		ep_id = "q2demo";
		ep_cmd = "newgame";
		ep_name = "Quake II Demo";
		short_name = "DEMO";
		entries = demo_units;
		num_entries = q_countof(demo_units);
	} else if (fs_game && !Q_stricmp(fs_game->string, "xatrix")) {
		ep_id = "xatrix";
		ep_cmd = "newgame";
		ep_name = "The Reckoning";
		short_name = "XAT";
		entries = xatrix_units;
		num_entries = q_countof(xatrix_units);
	} else if (fs_game && !Q_stricmp(fs_game->string, "rogue")) {
		ep_id = "rogue";
		ep_cmd = "newgame";
		ep_name = "Ground Zero";
		short_name = "ROG";
		entries = rogue_units;
		num_entries = q_countof(rogue_units);
	} else if (fs_game && !Q_stricmp(fs_game->string, "ctf")) {
		ep_id = "ctf";
		ep_cmd = "map q2ctf1";
		ep_name = "Threewave CTF";
		short_name = "CTF";
		entries = ctf_maps;
		num_entries = q_countof(ctf_maps);
		is_dm_episode = true;
	} else if (fs_game && Q2Exp_IsZaeroMod(fs_game->string)) {
		MapDB_PopulateZaeroFallback(fs_game->string);
		return;
	} else if (fs_game && (Q2Exp_IsJuggernautMod(fs_game->string) ||
	                       (fs_game->string[0] && (FS_FileExistsEx("maps/jug2.bsp", FS_PATH_GAME) ||
	                                               FS_FileExistsEx("maps/jug1.bsp", FS_PATH_GAME))))) {
		MapDB_PopulateJuggernautFallback(fs_game->string);
		return;
	} else if (fs_game && fs_game->string[0]) {
		// Community mod without mapdb.json: populate its own maps/*.bsp dynamically
		// instead of silently falling back to stock base1..boss1.
		int mod_count = 0;
		void **mod_bsps = FS_ListFiles("maps", ".bsp", FS_PATH_GAME, &mod_count);
		if (mod_bsps && mod_count > 0) {
			size_t out_n = (size_t)mod_count;
			if (out_n > 128)
				out_n = 128;
			mapdb.num_episodes = 1;
			mapdb.episodes = Z_TagMallocz(sizeof(mapdb_episode_t), TAG_MAPDB);
			Q_strlcpy(mapdb.episodes[0].id, fs_game->string, sizeof(mapdb.episodes[0].id));
			Q_strlcpy(mapdb.episodes[0].name, fs_game->string, sizeof(mapdb.episodes[0].name));
			mapdb.episodes[0].needsSkillSelect = true;

			mapdb.num_maps = out_n;
			mapdb.maps = Z_TagMallocz(sizeof(mapdb_map_t) * out_n, TAG_MAPDB);
			for (size_t i = 0; i < out_n; i++) {
				char stem[MAX_QPATH];
				char title[64];
				COM_StripExtension(stem, (const char *)mod_bsps[i], sizeof(stem));
				mapdb_map_t *m = &mapdb.maps[i];
				Q_strlcpy(m->bsp, stem, sizeof(m->bsp));
				if (MapDB_ReadBspWorldspawnTitle(stem, title, sizeof(title)))
					Q_strlcpy(m->title, title, sizeof(m->title));
				else
					Q_strlcpy(m->title, stem, sizeof(m->title));
				Q_strlcpy(m->episode, fs_game->string, sizeof(m->episode));
				Q_strlcpy(m->short_name, "MOD", sizeof(m->short_name));
				m->unit = (uint8_t)((i < 255) ? (i + 1) : 255);
				m->sp = true;
				m->coop = true;
				m->dm = true;
				m->ctf = true;
			}
			Q_snprintf(mapdb.episodes[0].command, sizeof(mapdb.episodes[0].command),
			           "map %s", mapdb.maps[0].bsp);
			FS_FreeList(mod_bsps);
			Com_DPrintf("mapdb.json not found; populated dynamic mod fallback for '%s' (%zu maps)\n",
			            fs_game->string, mapdb.num_maps);
			return;
		}
		if (mod_bsps)
			FS_FreeList(mod_bsps);
	}

	// Keep only maps that actually exist in mounted archives (or all if none detected yet)
	bool has_entry[32] = { false };
	size_t available = 0;
	for (size_t i = 0; i < num_entries; i++) {
		bool exists = FS_FileExists(va("maps/%s.bsp", entries[i].bsp));
		if (i < q_countof(has_entry))
			has_entry[i] = exists;
		if (exists)
			available++;
	}
	bool filter_by_fs = available > 0;
	size_t out_count = filter_by_fs ? available : num_entries;

	mapdb.num_episodes = 1;
	mapdb.episodes = Z_TagMallocz(sizeof(mapdb_episode_t), TAG_MAPDB);
	Q_strlcpy(mapdb.episodes[0].id, ep_id, sizeof(mapdb.episodes[0].id));
	Q_strlcpy(mapdb.episodes[0].command, ep_cmd, sizeof(mapdb.episodes[0].command));
	Q_strlcpy(mapdb.episodes[0].name, ep_name, sizeof(mapdb.episodes[0].name));
	mapdb.episodes[0].needsSkillSelect = !is_dm_episode;

	mapdb.num_maps = out_count;
	mapdb.maps = Z_TagMallocz(sizeof(mapdb_map_t) * out_count, TAG_MAPDB);

	for (size_t i = 0, dst = 0; i < num_entries && dst < out_count; i++) {
		if (filter_by_fs && !(i < q_countof(has_entry) ? has_entry[i] : FS_FileExists(va("maps/%s.bsp", entries[i].bsp))))
			continue;
		mapdb_map_t *m = &mapdb.maps[dst++];
		Q_strlcpy(m->bsp, entries[i].bsp, sizeof(m->bsp));
		Q_strlcpy(m->title, entries[i].title, sizeof(m->title));
		Q_strlcpy(m->episode, ep_id, sizeof(m->episode));
		Q_strlcpy(m->short_name, short_name, sizeof(m->short_name));
		m->unit = entries[i].unit;
		bool dm_only = is_dm_episode || !Q_stricmp(entries[i].bsp, "q2dm1");
		m->sp = !dm_only;
		m->coop = !dm_only;
		m->dm = dm_only;
		m->ctf = is_dm_episode;
	}

	Com_DPrintf("mapdb.json not found; using built-in %s campaign fallback (%zu units)\n",
	            ep_name, mapdb.num_maps);
}

static void MapDB_PopulateNow(void)
{
	mapdb_populated = true;

	if (!FS_FileExists("mapdb.json")) {
		MapDB_PopulateClassicFallback();
		return;
	}

	json_parse_t parser = {0};
	
    if (Json_ErrorHandler(parser)) {
		Com_WPrintf("Failed to load/parse mapdb.json[%s]: %s\n", parser.error_loc, parser.error);
		Json_Free(&parser);
		MapDB_Shutdown();
		mapdb_initialized = true;
		mapdb_populated = true;
		MapDB_PopulateClassicFallback();
        return;
    }
	
	Json_Load("mapdb.json", &parser);

	jsmntok_t *obj = Json_EnsureNext(&parser, JSMN_OBJECT);

	for (int i = 0; i < obj->size; i++) {
		if (Json_Strcmp(&parser, "episodes") == 0) {
			Json_Next(&parser);

			jsmntok_t *episodes = Json_EnsureNext(&parser, JSMN_ARRAY);

			mapdb.num_episodes = episodes->size;
			mapdb.episodes = Z_TagMallocz(sizeof(mapdb_episode_t) * mapdb.num_episodes, TAG_MAPDB);

			if (!mapdb.episodes)
				Json_Errorno(&parser, episodes, Q_ERR(ENOMEM));

			for (size_t i = 0; i < mapdb.num_episodes; i++)
				MapDB_ParseKeys(&parser, &mapdb.episodes[i], episode_keys);

		} else if (Json_Strcmp(&parser, "maps") == 0) {
			Json_Next(&parser);

			jsmntok_t *maps = Json_EnsureNext(&parser, JSMN_ARRAY);

			mapdb.num_maps = maps->size;
			mapdb.maps = Z_TagMallocz(sizeof(mapdb_map_t) * mapdb.num_maps, TAG_MAPDB);

			if (!mapdb.maps)
				Json_Errorno(&parser, maps, Q_ERR(ENOMEM));

			for (size_t i = 0; i < mapdb.num_maps; i++)
				MapDB_ParseKeys(&parser, &mapdb.maps[i], map_keys);

		} else {
			Json_SkipToken(&parser);
		}
	}

	Json_Free(&parser);
}

void MapDB_Init(void)
{
	/* Defer JSON/BSP map database population until the first MapDB_Get() query
	 * so FS_Init() and FS_Restart() avoid scanning archives/BSP headers at boot. */
	mapdb_initialized = true;
	mapdb_populated = false;
}

void MapDB_Shutdown(void)
{
	for (size_t i = 0; i < mapdb.num_maps; i++)
		Z_Free(mapdb.maps[i].start_items);

	Z_Free(mapdb.episodes);
	Z_Free(mapdb.maps);

	memset(&mapdb, 0, sizeof(mapdb));
	mapdb_initialized = false;
	mapdb_populated = false;

    Z_LeakTest(TAG_MAPDB);
}