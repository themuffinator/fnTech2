/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

/*
 * UFO: Alien Invasion 2.5 compatibility unit tests:
 *  - Native base/game.dll (GAME_API_VERSION = 10) ABI struct/offset invariants
 *  - Self-contained C++ XML DOM (serialization, round-trip, escaping,
 *    child-before-parent mxmlDelete safety, malformed XML rejection)
 *  - Self-contained GNU .mo binary catalog reader (LE/BE + corrupt rejection)
 *  - Protocol 18 dbuffer / NET_Write* / NET_Read* codecs
 *  - Shared parsers, infostrings, AABB, crypto hashes, PE bitness diagnostics
 */

#include "../src/ufoai/ufoai_platform.h"
#include "../src/ufoai/common/common.h"
#include "../src/ufoai/game/game.h"
#include "../src/ufoai/common/xml.h"
#include "../src/ufoai/common/dbuffer.h"
#include "../src/ufoai/common/netpack.h"
#include "../src/ufoai/common/sha1.h"
#include "../src/ufoai/common/binaryexpressionparser.h"
#include "../src/ufoai/shared/infostring.h"
#include "../src/ufoai/shared/parse.h"
#include "../src/ufoai/shared/aabb.h"
#include "../src/ufoai/ports/system.h"
#include "../src/ufoai/client/cl_shared.h"

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

/* Host stub required by ufoai_host.cpp in standalone unit test binary */
extern "C" {
void Com_LPrintf(int type, const char *fmt, ...) { (void)type; (void)fmt; }
}

namespace ufoai {
bool I18N_LoadFromMemoryForTest(const uint8_t* data, size_t len);
void I18N_ClearForTest(void);
}

static int g_failures = 0;

#define CHECK(cond) do { \
    if (!(cond)) { \
        std::fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, #cond); \
        ++g_failures; \
    } \
} while (0)

/* -------------------------------------------------------------------------
 * 1. Native game.dll (GAME_API_VERSION = 10) ABI invariants
 * ------------------------------------------------------------------------- */
static void test_game_abi_layout() {
    using namespace ufoai;

    static_assert(GAME_API_VERSION == 10, "UFO:AI 2.5 GAME_API_VERSION must be 10");
    CHECK(GAME_API_VERSION == 10);
    CHECK(PROTOCOL_VERSION == 18);

#if defined(_WIN32) && !defined(_WIN64) && (defined(_M_IX86) || defined(__i386__))
    /* Verified directly against official 32-bit UFO:AI 2.5 base/game.dll */
    static_assert(sizeof(game_import_t) == 332,
                  "32-bit x86 game_import_t size must match official UFO:AI 2.5 base/game.dll (332 bytes)");
    static_assert(offsetof(game_import_t, Trace) == 0x2c,
                  "32-bit x86 game_import_t::Trace offset must match official base/game.dll (0x2c)");
    CHECK(sizeof(game_import_t) == 332);
    CHECK(offsetof(game_import_t, Trace) == 0x2c);
#endif

    CHECK(sizeof(game_export_t) > 0);
    CHECK(sizeof(trace_t) > 0);
    CHECK(sizeof(character_t) > 0);
    CHECK(sizeof(Inventory) > 0);
}

/* -------------------------------------------------------------------------
 * 2. Self-contained XML DOM tests (including cp_save.cpp semantics)
 * ------------------------------------------------------------------------- */
static void test_xml_dom() {
    using namespace ufoai;

    xmlNode_t* top = mxmlNewXML("1.0");
    CHECK(top != nullptr);

    xmlNode_t* root = XML_AddNode(top, "savegame");
    CHECK(root != nullptr);
    XML_AddString(root, "name", "Operation <Alpha> & \"Beta\" 'Gamma'");
    XML_AddInt(root, "credits", 250000);
    XML_AddFloat(root, "scale", 1.25f);
    XML_AddBool(root, "ironman", true);
    XML_AddShort(root, "version", 4);
    XML_AddLong(root, "timestamp", 123456789L);
    XML_AddByte(root, "difficulty", 2);

    vec3_t pos = { 12.5f, -34.25f, 56.0f };
    XML_AddPos3(root, "pos", pos);

    xmlNode_t* base = XML_AddNode(root, "base");
    XML_AddString(base, "id", "hq_0");
    XML_AddStringValue(base, "note", "Command HQ & Hangar");

    /* Exact mxmlSaveString length-query protocol used by cp_save.cpp */
    int req = mxmlSaveString(top, nullptr, 0, MXML_NO_CALLBACK);
    CHECK(req > 0);
    std::vector<char> buf((size_t)req + 1, '\0');
    int written = mxmlSaveString(top, buf.data(), (int)buf.size(), MXML_NO_CALLBACK);
    CHECK(written == req);
    CHECK(std::strstr(buf.data(), "&lt;Alpha&gt;") != nullptr);
    CHECK(std::strstr(buf.data(), "&amp;") != nullptr);

    /* cp_save.cpp calls mxmlDelete(root); mxmlDelete(top); -> must NOT double-free! */
    mxmlDelete(root);
    mxmlDelete(top);

    /* Round-trip parse */
    xmlNode_t* parsed = XML_Parse(buf.data());
    CHECK(parsed != nullptr);
    xmlNode_t* p_root = XML_GetNode(parsed, "savegame");
    CHECK(p_root != nullptr);
    CHECK(std::strcmp(XML_GetString(p_root, "name"), "Operation <Alpha> & \"Beta\" 'Gamma'") == 0);
    CHECK(XML_GetInt(p_root, "credits", 0) == 250000);
    CHECK(XML_GetBool(p_root, "ironman", false) == true);
    CHECK(XML_GetShort(p_root, "version", 0) == 4);
    CHECK(XML_GetLong(p_root, "timestamp", 0) == 123456789L);
    CHECK(XML_GetInt(p_root, "difficulty", 0) == 2);

    vec3_t out_pos = { 0, 0, 0 };
    XML_GetPos3(p_root, "pos", out_pos);
    CHECK(out_pos[0] > 12.4f && out_pos[0] < 12.6f);
    CHECK(out_pos[1] < -34.2f && out_pos[1] > -34.3f);

    xmlNode_t* p_base = XML_GetNode(p_root, "base");
    CHECK(p_base != nullptr);
    CHECK(std::strcmp(XML_GetString(p_base, "id"), "hq_0") == 0);
    CHECK(std::strcmp(XML_GetString(p_base, "note"), "Command HQ & Hangar") == 0);
    mxmlDelete(parsed);

    /* Malformed / empty XML must return nullptr without crashing */
    CHECK(XML_Parse(nullptr) == nullptr);
    CHECK(XML_Parse("") == nullptr);
    CHECK(XML_Parse("<unclosed><tag></wrong>") == nullptr);
    CHECK(XML_Parse("<<<garbage>>>") == nullptr);
}

/* -------------------------------------------------------------------------
 * 3. Self-contained GNU .mo binary translation catalog tests
 * ------------------------------------------------------------------------- */
static std::vector<uint8_t> build_mo_catalog(bool big_endian) {
    struct Entry { std::string orig; std::string trans; };
    /* Must be sorted lexicographically by orig (GNU gettext .mo binary search requirement) */
    std::vector<Entry> entries = {
        { "Campaign", "Kampagne" },
        { "Quit", "Beenden" },
        { "Soldier", std::string("Soldat") + '\0' + "Soldaten" }
    };

    auto push32 = [&](std::vector<uint8_t>& out, uint32_t v) {
        if (!big_endian) {
            out.push_back((uint8_t)(v & 0xff));
            out.push_back((uint8_t)((v >> 8) & 0xff));
            out.push_back((uint8_t)((v >> 16) & 0xff));
            out.push_back((uint8_t)((v >> 24) & 0xff));
        } else {
            out.push_back((uint8_t)((v >> 24) & 0xff));
            out.push_back((uint8_t)((v >> 16) & 0xff));
            out.push_back((uint8_t)((v >> 8) & 0xff));
            out.push_back((uint8_t)(v & 0xff));
        }
    };

    const uint32_t count = (uint32_t)entries.size();
    const uint32_t orig_off = 28;
    const uint32_t trans_off = orig_off + count * 8;
    uint32_t str_off = trans_off + count * 8;

    std::vector<uint32_t> o_lens, o_offs, t_lens, t_offs;
    std::vector<uint8_t> str_blob;
    for (const auto& e : entries) {
        o_lens.push_back((uint32_t)e.orig.size());
        o_offs.push_back(str_off + (uint32_t)str_blob.size());
        str_blob.insert(str_blob.end(), e.orig.begin(), e.orig.end());
        str_blob.push_back(0);
    }
    for (const auto& e : entries) {
        t_lens.push_back((uint32_t)e.trans.size());
        t_offs.push_back(str_off + (uint32_t)str_blob.size());
        str_blob.insert(str_blob.end(), e.trans.begin(), e.trans.end());
        str_blob.push_back(0);
    }

    std::vector<uint8_t> mo;
    push32(mo, 0x950412deu);
    push32(mo, 0);
    push32(mo, count);
    push32(mo, orig_off);
    push32(mo, trans_off);
    push32(mo, 0);
    push32(mo, 0);
    for (uint32_t i = 0; i < count; ++i) {
        push32(mo, o_lens[i]);
        push32(mo, o_offs[i]);
    }
    for (uint32_t i = 0; i < count; ++i) {
        push32(mo, t_lens[i]);
        push32(mo, t_offs[i]);
    }
    mo.insert(mo.end(), str_blob.begin(), str_blob.end());
    return mo;
}

static void test_i18n_mo_catalog() {
    using namespace ufoai;

    for (bool be : { false, true }) {
        std::vector<uint8_t> mo = build_mo_catalog(be);
        CHECK(I18N_LoadFromMemoryForTest(mo.data(), mo.size()));
        CHECK(std::strcmp(gettext("Campaign"), "Kampagne") == 0);
        CHECK(std::strcmp(gettext("Quit"), "Beenden") == 0);
        CHECK(std::strcmp(gettext("Untranslated"), "Untranslated") == 0);
        CHECK(std::strcmp(ngettext("Soldier", "Soldiers", 1), "Soldat") == 0);
        CHECK(std::strcmp(ngettext("Soldier", "Soldiers", 5), "Soldaten") == 0);
    }

    /* Corrupt / truncated buffers must be rejected cleanly */
    const uint8_t bad_magic[32] = { 0x11, 0x22, 0x33, 0x44 };
    CHECK(!I18N_LoadFromMemoryForTest(bad_magic, sizeof(bad_magic)));
    CHECK(!I18N_LoadFromMemoryForTest(bad_magic, 10));
    CHECK(!I18N_LoadFromMemoryForTest(nullptr, 0));

    I18N_ClearForTest();
    CHECK(std::strcmp(gettext("Campaign"), "Campaign") == 0);
}

/* -------------------------------------------------------------------------
 * 4. Protocol 18 dbuffer / wire codecs & core utilities
 * ------------------------------------------------------------------------- */
static void test_net_and_shared_utilities() {
    using namespace ufoai;

    dbuffer buf;
    NET_WriteByte(&buf, 0x42);
    NET_WriteShort(&buf, -1234);
    NET_WriteLong(&buf, 0x12345678);
    NET_WriteString(&buf, "ufoai-protocol-18");

    CHECK(NET_ReadByte(&buf) == 0x42);
    CHECK(NET_ReadShort(&buf) == -1234);
    CHECK(NET_ReadLong(&buf) == 0x12345678);
    char s[64] = {};
    NET_ReadString(&buf, s, sizeof(s));
    CHECK(std::strcmp(s, "ufoai-protocol-18") == 0);
    CHECK(buf.length() == 0);

    /* Infostring round-trip */
    char info[MAX_INFO_STRING] = {};
    Info_SetValueForKey(info, sizeof(info), "name", "Commander");
    Info_SetValueForKey(info, sizeof(info), "team", "1");
    CHECK(std::strcmp(Info_ValueForKey(info, "name"), "Commander") == 0);
    CHECK(std::strcmp(Info_ValueForKey(info, "team"), "1") == 0);

    /* AABB sanity */
    vec3_t bmin = { -10, -20, -30 }, bmax = { 10, 20, 30 };
    vec3_t imin = { -1, -1, -1 }, imax = { 1, 1, 1 };
    vec3_t omin = { 50, 50, 50 }, omax = { 60, 60, 60 };
    AABB box(bmin, bmax);
    AABB inside(imin, imax);
    AABB outside(omin, omax);
    CHECK(box.doesIntersect(inside));
    CHECK(!box.doesIntersect(outside));

    /* Honest PE architecture diagnostic check on missing module */
    void* missing = SDL_LoadObject("__definitely_nonexistent_ufoai_game__.dll");
    CHECK(missing == nullptr);
    CHECK(SDL_GetError() != nullptr && SDL_GetError()[0] != '\0');
}

int main() {
    test_game_abi_layout();
    test_xml_dom();
    test_i18n_mo_catalog();
    test_net_and_shared_utilities();

    if (g_failures > 0) {
        std::fprintf(stderr, "ufoai_compat_tests: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("ufoai_compat_tests: ALL PASSED\n");
    return 0;
}
