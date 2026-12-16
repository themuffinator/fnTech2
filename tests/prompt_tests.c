// SPDX-License-Identifier: GPL-2.0-or-later
#include "shared/shared.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/files.h"
#include "common/prompt.h"
#include "common/console_privacy.h"

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "FAIL %d: %s\n", __LINE__, #expr); return 1; \
} } while (0)

// Minimal command registry and host for the production prompt and field.
static cvar_t mode = { .integer = 1 }, threshold = { .integer = 50 };
static int prints, allocations;
static char partial[MAX_FIELD_TEXT];
static char history[4096], output[1024];
static size_t read_pos;
static cvar_t private_var = {
    .name = "auth_key", .flags = CVAR_PRIVATE, .string = "live-value",
    .default_string = "default-value", .latched_string = "latched-value"
};

char *Cmd_AliasCommand(const char *name)
{
    if (!strcmp(name, "login")) return "set auth_key $1";
    if (!strcmp(name, "login2")) return "login $1";
    if (!strcmp(name, "loop")) return "loop";
    return NULL;
}

cvar_t *Cvar_Get(const char *name, const char *value, int flags)
{
    (void)value; (void)flags;
    return !strcmp(name, "com_completion_mode") ? &mode : &threshold;
}
int Cvar_ClampInteger(cvar_t *var, int lo, int hi) { return Q_clip(var->integer, lo, hi); }
void Cmd_Command_g(genctx_t *g) { Prompt_AddMatch(g, "map"); Prompt_AddMatch(g, "quit"); }
void Cmd_Alias_g(genctx_t *g) { Prompt_AddMatch(g, "r_shadowAlias"); }
void Cvar_Variable_g(genctx_t *g) { Prompt_AddMatch(g, "r_shadowB"); Prompt_AddMatch(g, "r_shadowC"); }
void Com_Generic_c(genctx_t *g, int n)
{
    Q_strlcpy(partial, g->partial, sizeof(partial));
    if (n == 2 && !strcmp(g->argv[0], "bind") && !strcmp(g->argv[1], "f")) {
        Cmd_Command_g(g);
        return;
    }
    if (n != 1 || strcmp(g->argv[0], "map")) return;
    Prompt_AddMatch(g, "test map");
    Prompt_AddMatch(g, "test;two");
    Prompt_AddMatch(g, "demo/");
}
static void PrintMatches(const char *fmt, ...) { (void)fmt; ++prints; }
void Com_LPrintf(print_type_t type, const char *fmt, ...)
{
    (void)type;
    va_list args;
    va_start(args, fmt);
    size_t n = strlen(output);
    vsnprintf(output + n, sizeof(output) - n, fmt, args);
    va_end(args);
}
void Com_Error(error_type_t code, const char *fmt, ...) { (void)code; (void)fmt; abort(); }
void *Z_Malloc(size_t n) { ++allocations; return malloc(n); }
void *Z_TagMalloc(size_t n, memtag_t tag) { (void)tag; return calloc(1, n); }
void *Z_Realloc(void *p, size_t n) { if (!p) ++allocations; return realloc(p, n); }
void Z_Free(void *p) { if (p) --allocations; free(p); }
void Z_Freep(void *p) { void **slot = p; Z_Free(*slot); *slot = NULL; }
char *Z_TagCopyString(const char *s, memtag_t tag)
{
    (void)tag;
    size_t n = strlen(s) + 1;
    return memcpy(Z_Malloc(n), s, n);
}
int64_t FS_OpenFile(const char *path, qhandle_t *f, unsigned flags)
{
    (void)path;
    if ((flags & FS_MODE_MASK) == FS_MODE_WRITE)
        history[0] = 0;
    read_pos = 0;
    *f = 1;
    return (int64_t)strlen(history);
}
int FS_CloseFile(qhandle_t f) { (void)f; return 0; }
int FS_FPrintf(qhandle_t f, const char *fmt, ...)
{
    (void)f;
    va_list args;
    va_start(args, fmt);
    size_t n = strlen(history);
    int written = vsnprintf(history + n, sizeof(history) - n, fmt, args);
    va_end(args);
    return written;
}
int FS_ReadLine(qhandle_t f, char *s, size_t n)
{
    (void)f;
    size_t len = 0;
    while (len + 1 < n && history[read_pos]) {
        s[len++] = history[read_pos++];
        if (s[len - 1] == '\n') break;
    }
    s[len] = 0;
    return (int)len;
}

static int TestPrivacy(void)
{
    commandPrompt_t p = { .widthInChars = 80, .printf = PrintMatches };
    inputField_t *f = &p.inputLine;
    prompt_submission_t submission;
    Console_RegisterCvar(&private_var);
    IF_Init(f, 80, MAX_FIELD_TEXT - 1);
    IF_Replace(f, "map public");
    CHECK(!strcmp(Prompt_Action(&p, &submission), "map public"));
    CHECK(!submission.is_private && !strcmp(submission.text, "map public"));

    const char *lines[] = {
        "/auth_key secret", "\\set \"auth_key\" \"secret;phrase\"",
        "echo hi;seta rcon_password secret;map t", "setu password secret",
        "sets rcon_address secret", "toggle auth_key secret", "inc auth_key secret",
        "set\tSV_RESERVED_PASSWORD\tsecret", "remotemode localhost secret",
        "bind f \"set auth_key secret\"", "alias test \"auth_key secret\"",
        "rcon set sv_password secret", "login2 secret", "loop secret",
        "map t;set mvd_admin_password secret", "set auth_key\"secret\"",
        "set $target secret", "$target secret", "set Auth_Key secret", "echo live-value secret"
    };
    for (size_t i = 0; i < q_countof(lines); ++i) {
        char visible[MAX_FIELD_TEXT];
        Q_strlcpy(visible, lines[i], sizeof(visible));
        Console_MaskInput(visible);
        CHECK(!strstr(visible, "secret") && strlen(visible) == strlen(lines[i]));
        IF_Replace(f, lines[i]);
        int before = prints;
        Prompt_CompleteCommand(&p, false, false);
        Prompt_CompleteHistory(&p, false);
        CHECK(prints == before && !p.cycle && !p.search);
        CHECK(!strcmp(Prompt_Action(&p, &submission), "<redacted>"));
        CHECK(submission.is_private && !strcmp(submission.text, lines[i]));
        CHECK(!*f->text && p.inputLineNum == 1);
        CHECK(!p.history[1] && !strcmp(p.history[0], "map public"));
    }
    IF_Replace(f, "set auth_key secret");
    Prompt_HistoryUp(&p);
    CHECK(!strcmp(f->text, "map public") && !p.history[1] && !p.draft);
    Prompt_HistoryDown(&p);
    CHECK(!*f->text);
    IF_Replace(f, "map draft");
    Prompt_HistoryUp(&p);
    Prompt_SaveHistory(&p, "test", HISTORY_SIZE);
    CHECK(!strcmp(history, "map public\n"));
    Prompt_HistoryDown(&p);
    CHECK(!strcmp(f->text, "map draft"));
    Prompt_Clear(&p);

    // Old files, CRLF, and lines longer than the input field.
    snprintf(history, sizeof(history), "map a\r\nset auth_key old\nset password %0300dsecret\nmap b\n", 1);
    Prompt_LoadHistory(&p, "test");
    CHECK(p.inputLineNum == 2 && !strcmp(p.history[1], "map b"));
    p.history[2] = Z_CopyString("set sv_password old");
    p.inputLineNum++;
    Prompt_SaveHistory(&p, "test", HISTORY_SIZE);
    CHECK(!strcmp(history, "map a\nmap b\n"));
    Prompt_Clear(&p);

    char msg[] = "live-value default-value latched-value live-value";
    Console_RedactValues(msg);
    CHECK(!strstr(msg, "value") && !strcmp(private_var.string, "live-value"));
    CHECK(Console_PrivateOffset("echo live-value") == 5);
    CHECK(Console_PrivateOffset("set password_hint public") == -1);
    CHECK(Console_PrivateOffset("map a;echo hello") == -1);
    output[0] = 0;
    Info_Print("\\name\\tester\\password\\secret\\rate\\25000");
    CHECK(!strstr(output, "secret") && strstr(output, "tester") && strstr(output, "25000"));
    CHECK(allocations == 0);
    return 0;
}

int main(void)
{
    commandPrompt_t p = { .widthInChars = 80, .printf = PrintMatches };
    inputField_t *f = &p.inputLine;
    Prompt_Init();
    IF_Init(f, 80, MAX_FIELD_TEXT - 1);

    IF_Replace(f, "R_sh");
    Prompt_CompleteCommand(&p, true, false);
    CHECK(!strcmp(f->text, "\\r_shadow") && f->cursorPos == 9);
    int listed = prints;
    Prompt_CompleteCommand(&p, true, false);
    CHECK(!strcmp(f->text, "\\r_shadowAlias"));
    Prompt_CompleteCommand(&p, true, true);
    CHECK(!strcmp(f->text, "\\r_shadowC"));
    Prompt_CompleteCommand(&p, true, true);
    CHECK(!strcmp(f->text, "\\r_shadowB") && prints == listed);
    prompt_submission_t submission;
    CHECK(!strcmp(Prompt_Action(&p, &submission), "\\r_shadowB") && !p.cycle);

    IF_Replace(f, "/Mxx  arg; echo hi");
    f->cursorPos = 2;
    Prompt_CompleteCommand(&p, true, false);
    CHECK(!strcmp(f->text, "/map  arg; echo hi") && f->cursorPos == 4);
    IF_Replace(f, "echo \"a;b\"; map \"test mxx\"; quit");
    f->cursorPos = (size_t)(strstr(f->text, "xx") - f->text);
    Prompt_CompleteCommand(&p, false, false);
    CHECK(!strcmp(partial, "test m"));
    CHECK(!strcmp(f->text, "echo \"a;b\"; map \"test map\"; quit"));
    CHECK(!strcmp(f->text + f->cursorPos, "; quit"));
    IF_Replace(f, "bind \"f\" qu");
    Prompt_CompleteCommand(&p, false, false);
    CHECK(!strcmp(f->text, "bind \"f\" quit "));

    IF_Replace(f, "map t");
    Prompt_CompleteCommand(&p, false, false);
    CHECK(!strcmp(f->text, "map test"));
    Prompt_CompleteCommand(&p, false, false);
    CHECK(!strcmp(f->text, "map \"test map\""));
    Prompt_CompleteCommand(&p, false, true);
    CHECK(!strcmp(f->text, "map \"test;two\""));
    IF_Replace(f, "map de");
    Prompt_CompleteCommand(&p, false, false);
    CHECK(!strcmp(f->text, "map demo/") && !p.cycle);

    IF_Replace(f, "zzz; quit");
    f->cursorPos = 2;
    Prompt_CompleteCommand(&p, true, false);
    CHECK(!strcmp(f->text, "zzz; quit") && f->cursorPos == 2);
    threshold.integer = 2;
    IF_Replace(f, "r_s");
    Prompt_CompleteCommand(&p, false, false);
    CHECK(p.tooMany && !p.cycle && !strcmp(f->text, "r_s"));
    Prompt_CompleteCommand(&p, false, false);
    CHECK(!p.tooMany && p.cycle && !strcmp(f->text, "r_shadow"));
    Prompt_Clear(&p);
    CHECK(allocations == 0);

    IF_Init(f, 8, 8);
    IF_Replace(f, "m; quit");
    f->cursorPos = 1;
    Prompt_CompleteCommand(&p, true, false);
    CHECK(f->cursorPos == 1 && !strcmp(f->text, "m; quit") && allocations == 0);
    return TestPrivacy();
}
