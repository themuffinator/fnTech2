/*
Copyright (C) 2026 fnTech2 Contributors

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

#include "common/q2_expansions.h"
#include "common/crc.h"
#include "shared/game.h"

#include <limits.h>

bool Q2Exp_IsZaeroMod(const char *mod)
{
    if (!mod || !mod[0])
        return false;
    return !Q_stricmp(mod, "zaero") || !Q_stricmp(mod, "zaereo");
}

bool Q2Exp_IsClassicZaeroMod(const char *mod)
{
    if (!mod || !mod[0])
        return false;
    return !Q_stricmp(mod, "zaero");
}

bool Q2Exp_IsJuggernautMod(const char *mod)
{
    if (!mod || !mod[0])
        return false;
    return !Q_stricmp(mod, "juggernaut") ||
           !Q_stricmp(mod, "jugfull") ||
           !Q_stricmp(mod, "jugg") ||
           !Q_stricmp(mod, "jug") ||
           !Q_stricmp(mod, "canopy");
}

const char *Q2Exp_ModFriendlyTitle(const char *mod, bool is_q1)
{
    if (!mod || !mod[0])
        return "";
    if (!Q_stricmp(mod, "xatrix"))     return "The Reckoning (xatrix)";
    if (!Q_stricmp(mod, "rogue"))      return is_q1 ? "Dissolution of Eternity (rogue)" : "Ground Zero (rogue)";
    if (!Q_stricmp(mod, "ctf"))        return "Threewave CTF (ctf)";
    if (!Q_stricmp(mod, "zaero"))      return "Zaero (zaero)";
    if (!Q_stricmp(mod, "zaereo"))     return "ZaeREo (zaereo)";
    if (!Q_stricmp(mod, "juggernaut")) return "Juggernaut: The New Story (juggernaut)";
    if (!Q_stricmp(mod, "jugfull"))    return "Juggernaut: The New Story (jugfull)";
    if (!Q_stricmp(mod, "jugg"))       return "Juggernaut: The New Story (jugg)";
    if (!Q_stricmp(mod, "jug"))        return "Juggernaut: The New Story (jug)";
    if (!Q_stricmp(mod, "canopy"))     return "Juggernaut: The New Story (canopy)";
    if (!Q_stricmp(mod, "oblivion"))   return "Oblivion (oblivion)";
    if (!Q_stricmp(mod, "arena"))      return "Rocket Arena 2 (arena)";
    if (!Q_stricmp(mod, "lithium"))    return "Lithium II (lithium)";
    if (!Q_stricmp(mod, "opentdm"))    return "OpenTDM (opentdm)";
    if (!Q_stricmp(mod, "tourney"))    return "OSP Tourney (tourney)";
    if (!Q_stricmp(mod, "lazarus"))    return "Lazarus (lazarus)";
    if (!Q_stricmp(mod, "3tctf"))      return "Three Team CTF (3tctf)";
    if (!Q_stricmp(mod, "action"))     return "Action Quake 2 (action)";
    if (!Q_stricmp(mod, "dday"))       return "D-Day: Normandy (dday)";
    if (!Q_stricmp(mod, "pball"))      return "Paintball 2 (pball)";
    if (!Q_stricmp(mod, "hipnotic"))   return "Scourge of Armagon (hipnotic)";
    return mod;
}

bool Q2Exp_IsCoopEndScreenPic(const char *name)
{
    if (!name || !name[0])
        return false;
    return !Q_stricmp(name, "victory.pcx") || !Q_stricmp(name, "jugend.pcx");
}

const char *Q2Exp_CoopVictoryNextMap(const char *mod, bool has_jug1_bsp)
{
    if (Q2Exp_IsZaeroMod(mod))
        return "zbase1";
    if (Q2Exp_IsJuggernautMod(mod) && has_jug1_bsp)
        return "jug1";
    if (mod && !Q_stricmp(mod, "xatrix"))
        return "xswamp";
    if (mod && !Q_stricmp(mod, "rogue"))
        return "rmine1";
    return "base1";
}

bool Q2Exp_ShouldAllowIndexOverflow(int cvar_val, int g_features_val,
                                    bool is_sound_table, bool is_q2,
                                    const char *mod)
{
    if (g_features_val & GMF_ALLOW_INDEX_OVERFLOW)
        return true;
    if (cvar_val < 0)
        return false;
    if (cvar_val > 0)
        return true;
    // Retail Zaero (1998 gamex86.dll without CACHE_SOUND) can exhaust classic Q2's
    // 256-sound configstring table on dense hubs (zdef1, zdef4, ztomb1, ztomb3).
    return is_sound_table && is_q2 && Q2Exp_IsClassicZaeroMod(mod);
}

bool Q2Exp_CinAllowsVfs(const char *ext, bool is_blendo)
{
    if (!ext || !ext[0])
        return false;
    if (!Q_stricmp(ext, ".cin"))
        return true;
    if (is_blendo && !Q_stricmp(ext, ".roq"))
        return true;
    return false;
}

bool Q2Exp_IsKmq2ModuleFilename(const char *filename)
{
    if (!filename || !filename[0])
        return false;
    const char *base = COM_SkipPath(filename);
    return !Q_strncasecmp(base, "kmq2game", 8);
}

int Q2Exp_ZaeroMapSortKey(const char *stem)
{
    static const char *const sp_order[] = {
        "zbase1", "zbase2",
        "zdef1", "zdef2", "zdef3", "zdef4",
        "zwaste1", "zwaste2", "zwaste3",
        "ztomb1", "ztomb2", "ztomb3", "ztomb4",
        "zboss"
    };
    static const char *const dm_order[] = {
        "zdm1", "zdm2", "zdm3", "zdm4", "zdm5", "zdm6"
    };

    if (!stem || !stem[0])
        return -1;

    for (size_t i = 0; i < q_countof(sp_order); i++) {
        if (!Q_stricmp(stem, sp_order[i]))
            return (int)i;
    }
    for (size_t i = 0; i < q_countof(dm_order); i++) {
        if (!Q_stricmp(stem, dm_order[i]))
            return 100 + (int)i;
    }
    return -1;
}

static bool q2exp_parse_positive_suffix(const char *s, int *out_num)
{
    if (!s || !Q_isdigit((unsigned char)*s))
        return false;

    unsigned long val = 0;
    for (const char *p = s; *p; p++) {
        if (!Q_isdigit((unsigned char)*p))
            return false;
        val = val * 10ul + (unsigned long)(*p - '0');
        if (val > 10000ul)
            return false;
    }
    *out_num = (int)val;
    return true;
}

int Q2Exp_JuggernautMapSortKey(const char *stem)
{
    // Verified directly from retail 1998 Juggernaut CD target_changelevel graph:
    // base1 ("THE DESCENT") -> jug2 ("ICE CAVES") -> ... -> jug21 ("Bauth Chamber")
    // followed by deathmatch arenas jdm1, jdm2, jdm4, jdm5.
    if (!stem || !stem[0])
        return -1;

    if (!Q_stricmp(stem, "base1"))
        return 0;

    int num = 0;
    if (!Q_strncasecmp(stem, "jug", 3) && q2exp_parse_positive_suffix(stem + 3, &num) && num > 0)
        return num;
    if (!Q_strncasecmp(stem, "jdm", 3) && q2exp_parse_positive_suffix(stem + 3, &num))
        return 500 + num;
    if (!Q_strncasecmp(stem, "jugdm", 5) && q2exp_parse_positive_suffix(stem + 5, &num))
        return 500 + num;

    return -1;
}

bool Q2Exp_IsJuggernautDmMap(const char *stem)
{
    int num = 0;
    if (!stem || !stem[0])
        return false;
    if (!Q_stricmp(stem, "jdm"))
        return true;
    if (!Q_strncasecmp(stem, "jdm", 3) && q2exp_parse_positive_suffix(stem + 3, &num))
        return true;
    if (!Q_strncasecmp(stem, "jugdm", 5) && q2exp_parse_positive_suffix(stem + 5, &num))
        return true;
    return false;
}

typedef struct {
    const char  *data;
    size_t      len;
    size_t      pos;
} ent_cursor_t;

typedef enum {
    ENT_TOK_EOF = 0,
    ENT_TOK_LBRACE,
    ENT_TOK_RBRACE,
    ENT_TOK_WORD,
    ENT_TOK_ERROR_UNCLOSED_QUOTE
} ent_tok_kind_t;

static void ent_skip_ws_and_comments(ent_cursor_t *c)
{
    while (c->pos < c->len) {
        unsigned char ch = (unsigned char)c->data[c->pos];
        if (ch <= ' ') {
            c->pos++;
            continue;
        }
        if (ch == '/' && c->pos + 1 < c->len && c->data[c->pos + 1] == '/') {
            c->pos += 2;
            while (c->pos < c->len && c->data[c->pos] != '\n')
                c->pos++;
            continue;
        }
        break;
    }
}

static ent_tok_kind_t ent_next_token(ent_cursor_t *c, const char **tok_start, size_t *tok_len)
{
    ent_skip_ws_and_comments(c);
    if (c->pos >= c->len) {
        *tok_start = NULL;
        *tok_len = 0;
        return ENT_TOK_EOF;
    }

    char ch = c->data[c->pos];
    if (ch == '"') {
        c->pos++;
        size_t start = c->pos;
        while (c->pos < c->len && c->data[c->pos] != '"')
            c->pos++;
        if (c->pos >= c->len) {
            *tok_start = NULL;
            *tok_len = 0;
            return ENT_TOK_ERROR_UNCLOSED_QUOTE;
        }
        *tok_start = c->data + start;
        *tok_len = c->pos - start;
        c->pos++; // consume closing quote
        return ENT_TOK_WORD;
    }

    if (ch == '{') {
        *tok_start = c->data + c->pos;
        *tok_len = 1;
        c->pos++;
        return ENT_TOK_LBRACE;
    }
    if (ch == '}') {
        *tok_start = c->data + c->pos;
        *tok_len = 1;
        c->pos++;
        return ENT_TOK_RBRACE;
    }

    size_t start = c->pos;
    while (c->pos < c->len) {
        unsigned char cur = (unsigned char)c->data[c->pos];
        if (cur <= ' ' || cur == '{' || cur == '}' || cur == '"')
            break;
        if (cur == '/' && c->pos + 1 < c->len && c->data[c->pos + 1] == '/')
            break;
        c->pos++;
    }
    *tok_start = c->data + start;
    *tok_len = c->pos - start;
    return ENT_TOK_WORD;
}

static bool ent_tok_ieq(const char *tok, size_t len, const char *lit)
{
    size_t lit_len = strlen(lit);
    return len == lit_len && !Q_strncasecmp(tok, lit, lit_len);
}

bool Q2Exp_ParseWorldspawnMessage(const char *entstring, size_t len,
                                  char *out, size_t out_size)
{
    if (!entstring || !out || out_size == 0)
        return false;
    out[0] = '\0';

    // Trim at first NUL byte within bounded buffer
    const char *nul = memchr(entstring, '\0', len);
    if (nul)
        len = (size_t)(nul - entstring);
    if (len < 2)
        return false;

    ent_cursor_t cur = { entstring, len, 0 };
    const char *tok = NULL;
    size_t tok_len = 0;
    ent_tok_kind_t kind = ent_next_token(&cur, &tok, &tok_len);
    if (kind != ENT_TOK_LBRACE)
        return false;

    bool is_worldspawn = false;
    const char *msg = NULL;
    size_t msg_len = 0;

    for (;;) {
        kind = ent_next_token(&cur, &tok, &tok_len);
        if (kind == ENT_TOK_RBRACE || kind == ENT_TOK_EOF || kind == ENT_TOK_ERROR_UNCLOSED_QUOTE)
            break;
        if (kind != ENT_TOK_WORD)
            return false;

        const char *key = tok;
        size_t key_len = tok_len;

        const char *val = NULL;
        size_t val_len = 0;
        kind = ent_next_token(&cur, &val, &val_len);
        if (kind != ENT_TOK_WORD)
            return false;

        if (ent_tok_ieq(key, key_len, "classname") && ent_tok_ieq(val, val_len, "worldspawn")) {
            is_worldspawn = true;
        } else if (ent_tok_ieq(key, key_len, "message")) {
            msg = val;
            msg_len = val_len;
        }
    }

    if (!is_worldspawn || !msg || msg_len == 0)
        return false;

    size_t dst = 0;
    for (size_t i = 0; i < msg_len && dst + 1 < out_size; i++) {
        unsigned char ch = (unsigned char)msg[i];
        if (ch == '\r' || ch == '\n' || ch == '\t') {
            if (dst > 0 && out[dst - 1] != ' ')
                out[dst++] = ' ';
        } else if (ch >= 0x20 && ch != 0x7f) {
            out[dst++] = (char)ch;
        }
    }
    while (dst > 0 && out[dst - 1] == ' ')
        dst--;
    out[dst] = '\0';
    return dst > 0;
}

uint16_t Q2Exp_EntityStringCrc16(const char *entstring, size_t numentitychars)
{
    // Matches Yamagi Quake II and Q2PRO: last byte of the entity lump is excluded.
    if (!entstring || numentitychars == 0)
        return 0;
    return CRC_Block((const byte *)entstring, numentitychars - 1);
}

static void q2exp_set_err(char *err_buf, size_t err_size, const char *msg)
{
    if (err_buf && err_size > 0)
        Q_strlcpy(err_buf, msg, err_size);
}

bool Q2Exp_ValidateExternalEntityString(const char *data, size_t len,
                                        unsigned num_models,
                                        char *err_buf, size_t err_size)
{
    if (err_buf && err_size > 0)
        err_buf[0] = '\0';

    if (!data || len < 2) {
        q2exp_set_err(err_buf, err_size, "entity file is empty or too small");
        return false;
    }
    if (len > Q2EXP_MAX_ENTSTRING_OVERRIDE_LEN) {
        q2exp_set_err(err_buf, err_size, "entity file exceeds maximum override size");
        return false;
    }

    // Reject embedded NUL bytes (tolerate a single trailing NUL terminator)
    const char *nul = memchr(data, '\0', len);
    if (nul) {
        if ((size_t)(nul - data) != len - 1) {
            q2exp_set_err(err_buf, err_size, "entity file contains embedded NUL bytes");
            return false;
        }
        len--;
        if (len < 2) {
            q2exp_set_err(err_buf, err_size, "entity file is empty");
            return false;
        }
    }

    ent_cursor_t cur = { data, len, 0 };
    size_t entity_count = 0;

    for (;;) {
        const char *tok = NULL;
        size_t tok_len = 0;
        ent_tok_kind_t kind = ent_next_token(&cur, &tok, &tok_len);

        if (kind == ENT_TOK_EOF)
            break;
        if (kind == ENT_TOK_ERROR_UNCLOSED_QUOTE) {
            q2exp_set_err(err_buf, err_size, "unclosed quoted string");
            return false;
        }
        if (kind != ENT_TOK_LBRACE) {
            q2exp_set_err(err_buf, err_size, "expected '{' at entity block start");
            return false;
        }

        // Parse key/value pairs inside { ... }
        for (;;) {
            kind = ent_next_token(&cur, &tok, &tok_len);
            if (kind == ENT_TOK_RBRACE) {
                entity_count++;
                break;
            }
            if (kind == ENT_TOK_EOF) {
                q2exp_set_err(err_buf, err_size, "unclosed '{' entity block");
                return false;
            }
            if (kind == ENT_TOK_ERROR_UNCLOSED_QUOTE) {
                q2exp_set_err(err_buf, err_size, "unclosed quoted key");
                return false;
            }
            if (kind == ENT_TOK_LBRACE) {
                q2exp_set_err(err_buf, err_size, "unexpected nested '{' inside entity block");
                return false;
            }

            const char *key = tok;
            size_t key_len = tok_len;

            const char *val = NULL;
            size_t val_len = 0;
            kind = ent_next_token(&cur, &val, &val_len);
            if (kind == ENT_TOK_ERROR_UNCLOSED_QUOTE) {
                q2exp_set_err(err_buf, err_size, "unclosed quoted value");
                return false;
            }
            if (kind != ENT_TOK_WORD) {
                q2exp_set_err(err_buf, err_size, "missing value for entity key");
                return false;
            }

            // Validate inline brush model references ("model" "*N") against BSP submodel count
            if (ent_tok_ieq(key, key_len, "model") && val_len >= 1 && val[0] == '*') {
                if (val_len < 2) {
                    q2exp_set_err(err_buf, err_size, "invalid empty inline model reference '*'");
                    return false;
                }
                unsigned long model_idx = 0;
                for (size_t i = 1; i < val_len; i++) {
                    if (!Q_isdigit((unsigned char)val[i])) {
                        q2exp_set_err(err_buf, err_size, "non-numeric inline model reference");
                        return false;
                    }
                    model_idx = model_idx * 10ul + (unsigned long)(val[i] - '0');
                    if (model_idx > (unsigned long)UINT_MAX) {
                        q2exp_set_err(err_buf, err_size, "inline model index overflow");
                        return false;
                    }
                }
                if (model_idx == 0 || (num_models > 0 && model_idx >= (unsigned long)num_models)) {
                    if (err_buf && err_size > 0) {
                        Q_snprintf(err_buf, err_size,
                                   "inline model '*%lu' out of range (BSP has %u models)",
                                   model_idx, num_models);
                    }
                    return false;
                }
            }
        }
    }

    if (entity_count == 0) {
        q2exp_set_err(err_buf, err_size, "entity file contains no entity blocks");
        return false;
    }

    return true;
}
