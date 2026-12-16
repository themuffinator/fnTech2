// SPDX-License-Identifier: GPL-2.0-or-later
#include "shared/shared.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/cmd.h"
#include "common/console_privacy.h"
#include "common/zone.h"

bool Console_PrivateCvar(const cvar_t *var)
{
    return (var->flags & CVAR_PRIVATE) || Console_PrivateName(var->name);
}

// Keep references only, with the same lifetime as the cvars. This keeps the
// fallback check on printed messages independent of the full cvar count.
typedef struct private_var_s {
    const cvar_t *var;
    struct private_var_s *next;
} private_var_t;

static private_var_t *private_vars;

void Console_RegisterCvar(const cvar_t *var)
{
    if (!Console_PrivateCvar(var))
        return;
    for (private_var_t *p = private_vars; p; p = p->next)
        if (p->var == var)
            return;
    private_var_t *p = Z_TagMalloc(sizeof(*p), TAG_CVAR);
    p->var = var;
    p->next = private_vars;
    private_vars = p;
}

// Catch literal values repeated by diagnostics, echo, game code, etc. Short
// values must match a whole word so a one-letter password won't erase prose.
static const char *FindValue(const char *text, const char *value, char *mask)
{
    if (!value || !*value)
        return NULL;

    size_t n = strlen(value);
    const char *s = text;
    while ((s = strstr(s, value)) != NULL) {
        if (n >= 4 || ((s == text || !Q_isalnum(s[-1])) && !Q_isalnum(s[n]))) {
            if (!mask)
                return s;
            memset(mask + (s - text), '*', n);
        }
        s += n;
    }
    return NULL;
}

static const char *CheckValues(const char *text, char *mask)
{
    const char *first = NULL;
    for (private_var_t *p = private_vars; p; p = p->next) {
        const cvar_t *v = p->var;
        const char *values[] = { v->string, v->default_string, v->latched_string };
        for (size_t i = 0; i < q_countof(values); ++i) {
            const char *s = FindValue(text, values[i], mask);
            if (s && (!first || s < first))
                first = s;
        }
    }
    return first;
}

void Console_RedactValues(char *text)
{
    CheckValues(text, text);
}

// Inspect text without tokenizing into the live command context or executing
// macros. Quotes can contain another command (alias, bind, trigger, rcon).
// A bounded alias walk also covers aliases forwarding $1 to a private cvar.
static const char *PrivateArgs(const char *line, int *budget)
{
    const char *s = line;
    bool target = true;
    while (*s) {
        if (*s <= ' ' || *s == '"' || *s == ';' || *s == '/' || *s == '\\' || *s == '+') {
            if (*s == ';' || *s == '\n')
                target = true;
            ++s;
            continue;
        }
        const char *start = s;
        while (*s > ' ' && *s != '"' && *s != ';')
            ++s;
        char name[MAX_STRING_CHARS];
        size_t len = s - start;
        if (len >= sizeof(name))
            return start;
        memcpy(name, start, len);
        name[len] = 0;
        // A command or assignment target built by macro expansion can resolve
        // to a private name later. Never run the macro to decide visibility.
        bool sensitive = Console_PrivateName(name) || !Q_stricmp(name, "remotemode") ||
                         (target && strchr(name, '$'));
        for (private_var_t *p = private_vars; p && !sensitive; p = p->next)
            sensitive = !Q_stricmp(name, p->var->name);
        target = !Q_stricmp(name, "set") || !Q_stricmp(name, "seta") ||
                 !Q_stricmp(name, "setu") || !Q_stricmp(name, "sets") ||
                 !Q_stricmp(name, "toggle") || !Q_stricmp(name, "inc") ||
                 !Q_stricmp(name, "dec") || !Q_stricmp(name, "rcon");
        if (!sensitive) {
            const char *alias = Cmd_AliasCommand(name);
            if (alias)
                sensitive = --*budget <= 0 || PrivateArgs(alias, budget);
        }
        if (sensitive) {
            if (*s == '"' && start > line && start[-1] == '"')
                ++s;
            while (*s && *s <= ' ')
                ++s;
            return s;
        }
    }
    return NULL;
}

int Console_PrivateOffset(const char *line)
{
    if (!*line)
        return -1;
    int budget = ALIAS_LOOP_COUNT;
    const char *args = PrivateArgs(line, &budget);
    const char *value = CheckValues(line, NULL);
    if (value && (!args || value < args))
        return (int)(value - line);
    return args && *args ? (int)(args - line) : -1;
}

const char *Console_PublicCommand(const char *line)
{
    return Console_PrivateOffset(line) < 0 ? line : "<redacted>";
}

void Console_MaskInput(char *line)
{
    int offset = Console_PrivateOffset(line);
    if (offset >= 0)
        memset(line + offset, '*', strlen(line + offset));
}
