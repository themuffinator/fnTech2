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

#include "common/game_manager.h"

#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <vector>

namespace stdfs = std::filesystem;

#define CHECK(cond)                                                               \
    do {                                                                          \
        if (!(cond)) {                                                            \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
            return 1;                                                             \
        }                                                                         \
    } while (0)

namespace {

void WriteLE16(std::vector<unsigned char> &buf, uint16_t v)
{
    buf.push_back(static_cast<unsigned char>(v & 0xFFu));
    buf.push_back(static_cast<unsigned char>((v >> 8) & 0xFFu));
}

void WriteLE32(std::vector<unsigned char> &buf, uint32_t v)
{
    WriteLE16(buf, static_cast<uint16_t>(v & 0xFFFFu));
    WriteLE16(buf, static_cast<uint16_t>((v >> 16) & 0xFFFFu));
}

bool WritePakFile(const stdfs::path &path, const std::vector<std::pair<std::string, std::string>> &entries)
{
    std::error_code ec;
    stdfs::create_directories(path.parent_path(), ec);

    std::vector<unsigned char> data;
    data.insert(data.end(), { 'P', 'A', 'C', 'K' });
    WriteLE32(data, 0); // placeholder dirofs
    WriteLE32(data, 0); // placeholder dirlen

    struct DirRec {
        std::string name;
        uint32_t ofs;
        uint32_t len;
    };
    std::vector<DirRec> recs;
    for (const auto &kv : entries) {
        const uint32_t ofs = static_cast<uint32_t>(data.size());
        data.insert(data.end(), kv.second.begin(), kv.second.end());
        recs.push_back({ kv.first, ofs, static_cast<uint32_t>(kv.second.size()) });
    }

    const uint32_t dir_ofs = static_cast<uint32_t>(data.size());
    const uint32_t dir_len = static_cast<uint32_t>(recs.size() * 64u);
    for (const auto &r : recs) {
        unsigned char entry[64] = {};
        const size_t nlen = r.name.size() < 55u ? r.name.size() : 55u;
        std::memcpy(entry, r.name.data(), nlen);
        entry[56] = static_cast<unsigned char>(r.ofs & 0xFFu);
        entry[57] = static_cast<unsigned char>((r.ofs >> 8) & 0xFFu);
        entry[58] = static_cast<unsigned char>((r.ofs >> 16) & 0xFFu);
        entry[59] = static_cast<unsigned char>((r.ofs >> 24) & 0xFFu);
        entry[60] = static_cast<unsigned char>(r.len & 0xFFu);
        entry[61] = static_cast<unsigned char>((r.len >> 8) & 0xFFu);
        entry[62] = static_cast<unsigned char>((r.len >> 16) & 0xFFu);
        entry[63] = static_cast<unsigned char>((r.len >> 24) & 0xFFu);
        data.insert(data.end(), entry, entry + 64);
    }

    data[4] = static_cast<unsigned char>(dir_ofs & 0xFFu);
    data[5] = static_cast<unsigned char>((dir_ofs >> 8) & 0xFFu);
    data[6] = static_cast<unsigned char>((dir_ofs >> 16) & 0xFFu);
    data[7] = static_cast<unsigned char>((dir_ofs >> 24) & 0xFFu);
    data[8] = static_cast<unsigned char>(dir_len & 0xFFu);
    data[9] = static_cast<unsigned char>((dir_len >> 8) & 0xFFu);
    data[10] = static_cast<unsigned char>((dir_len >> 16) & 0xFFu);
    data[11] = static_cast<unsigned char>((dir_len >> 24) & 0xFFu);

    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
    return out.good();
}

bool WriteDkPakFile(const stdfs::path &path, const std::vector<std::pair<std::string, std::string>> &entries)
{
    std::error_code ec;
    stdfs::create_directories(path.parent_path(), ec);

    std::vector<unsigned char> data;
    data.insert(data.end(), { 'P', 'A', 'C', 'K' });
    WriteLE32(data, 0);
    WriteLE32(data, 0);

    struct DirRec {
        std::string name;
        uint32_t ofs;
        uint32_t len;
    };
    std::vector<DirRec> recs;
    for (const auto &kv : entries) {
        const uint32_t ofs = static_cast<uint32_t>(data.size());
        data.insert(data.end(), kv.second.begin(), kv.second.end());
        recs.push_back({ kv.first, ofs, static_cast<uint32_t>(kv.second.size()) });
    }

    const uint32_t dir_ofs = static_cast<uint32_t>(data.size());
    const uint32_t dir_len = static_cast<uint32_t>(recs.size() * 72u);
    for (const auto &r : recs) {
        unsigned char entry[72] = {};
        const size_t nlen = r.name.size() < 55u ? r.name.size() : 55u;
        std::memcpy(entry, r.name.data(), nlen);
        entry[56] = static_cast<unsigned char>(r.ofs & 0xFFu);
        entry[57] = static_cast<unsigned char>((r.ofs >> 8) & 0xFFu);
        entry[58] = static_cast<unsigned char>((r.ofs >> 16) & 0xFFu);
        entry[59] = static_cast<unsigned char>((r.ofs >> 24) & 0xFFu);
        entry[60] = static_cast<unsigned char>(r.len & 0xFFu);
        entry[61] = static_cast<unsigned char>((r.len >> 8) & 0xFFu);
        entry[62] = static_cast<unsigned char>((r.len >> 16) & 0xFFu);
        entry[63] = static_cast<unsigned char>((r.len >> 24) & 0xFFu);
        /* clen = ulen, comp = 0 */
        entry[64] = entry[60];
        entry[65] = entry[61];
        entry[66] = entry[62];
        entry[67] = entry[63];
        data.insert(data.end(), entry, entry + 72);
    }

    data[4] = static_cast<unsigned char>(dir_ofs & 0xFFu);
    data[5] = static_cast<unsigned char>((dir_ofs >> 8) & 0xFFu);
    data[6] = static_cast<unsigned char>((dir_ofs >> 16) & 0xFFu);
    data[7] = static_cast<unsigned char>((dir_ofs >> 24) & 0xFFu);
    data[8] = static_cast<unsigned char>(dir_len & 0xFFu);
    data[9] = static_cast<unsigned char>((dir_len >> 8) & 0xFFu);
    data[10] = static_cast<unsigned char>((dir_len >> 16) & 0xFFu);
    data[11] = static_cast<unsigned char>((dir_len >> 24) & 0xFFu);

    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
    return out.good();
}

bool WriteZipFile(const stdfs::path &path, const std::vector<std::pair<std::string, std::string>> &entries)
{
    std::error_code ec;
    stdfs::create_directories(path.parent_path(), ec);

    std::vector<unsigned char> data;
    struct CentralRec {
        std::string name;
        uint32_t offset;
        uint32_t size;
    };
    std::vector<CentralRec> recs;

    for (const auto &kv : entries) {
        const uint32_t offset = static_cast<uint32_t>(data.size());
        const uint32_t sz = static_cast<uint32_t>(kv.second.size());
        WriteLE32(data, 0x04034b50u); // local file header
        WriteLE16(data, 20u);         // version
        WriteLE16(data, 0u);          // flags
        WriteLE16(data, 0u);          // store
        WriteLE16(data, 0u);          // time
        WriteLE16(data, 0u);          // date
        WriteLE32(data, 0u);          // crc
        WriteLE32(data, sz);          // comp size
        WriteLE32(data, sz);          // uncomp size
        WriteLE16(data, static_cast<uint16_t>(kv.first.size()));
        WriteLE16(data, 0u);          // extra len
        data.insert(data.end(), kv.first.begin(), kv.first.end());
        data.insert(data.end(), kv.second.begin(), kv.second.end());
        recs.push_back({ kv.first, offset, sz });
    }

    const uint32_t cd_offset = static_cast<uint32_t>(data.size());
    for (const auto &r : recs) {
        WriteLE32(data, 0x02014b50u); // central dir header
        WriteLE16(data, 20u);
        WriteLE16(data, 20u);
        WriteLE16(data, 0u);
        WriteLE16(data, 0u);
        WriteLE16(data, 0u);
        WriteLE16(data, 0u);
        WriteLE32(data, 0u);
        WriteLE32(data, r.size);
        WriteLE32(data, r.size);
        WriteLE16(data, static_cast<uint16_t>(r.name.size()));
        WriteLE16(data, 0u);
        WriteLE16(data, 0u);
        WriteLE16(data, 0u);
        WriteLE16(data, 0u);
        WriteLE32(data, 0u);
        WriteLE32(data, r.offset);
        data.insert(data.end(), r.name.begin(), r.name.end());
    }
    const uint32_t cd_size = static_cast<uint32_t>(data.size()) - cd_offset;

    WriteLE32(data, 0x06054b50u); // EOCD
    WriteLE16(data, 0u);
    WriteLE16(data, 0u);
    WriteLE16(data, static_cast<uint16_t>(recs.size()));
    WriteLE16(data, static_cast<uint16_t>(recs.size()));
    WriteLE32(data, cd_size);
    WriteLE32(data, cd_offset);
    WriteLE16(data, 0u);

    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
    return out.good();
}

bool WriteSpakFile(const stdfs::path &path, const std::vector<std::pair<std::string, std::string>> &entries)
{
    std::error_code ec;
    stdfs::create_directories(path.parent_path(), ec);

    std::vector<unsigned char> data;
    data.insert(data.end(), { 'S', 'P', 'A', 'K' });
    WriteLE32(data, 0);
    WriteLE32(data, 0);

    struct DirRec {
        std::string name;
        uint32_t ofs;
        uint32_t len;
    };
    std::vector<DirRec> recs;
    for (const auto &kv : entries) {
        const uint32_t ofs = static_cast<uint32_t>(data.size());
        data.insert(data.end(), kv.second.begin(), kv.second.end());
        recs.push_back({ kv.first, ofs, static_cast<uint32_t>(kv.second.size()) });
    }

    const uint32_t dir_ofs = static_cast<uint32_t>(data.size());
    const uint32_t dir_len = static_cast<uint32_t>(recs.size() * 128u);
    for (const auto &r : recs) {
        unsigned char entry[128] = {};
        const size_t nlen = r.name.size() < 119u ? r.name.size() : 119u;
        std::memcpy(entry, r.name.data(), nlen);
        entry[120] = static_cast<unsigned char>(r.ofs & 0xFFu);
        entry[121] = static_cast<unsigned char>((r.ofs >> 8) & 0xFFu);
        entry[122] = static_cast<unsigned char>((r.ofs >> 16) & 0xFFu);
        entry[123] = static_cast<unsigned char>((r.ofs >> 24) & 0xFFu);
        entry[124] = static_cast<unsigned char>(r.len & 0xFFu);
        entry[125] = static_cast<unsigned char>((r.len >> 8) & 0xFFu);
        entry[126] = static_cast<unsigned char>((r.len >> 16) & 0xFFu);
        entry[127] = static_cast<unsigned char>((r.len >> 24) & 0xFFu);
        data.insert(data.end(), entry, entry + 128);
    }

    data[4] = static_cast<unsigned char>(dir_ofs & 0xFFu);
    data[5] = static_cast<unsigned char>((dir_ofs >> 8) & 0xFFu);
    data[6] = static_cast<unsigned char>((dir_ofs >> 16) & 0xFFu);
    data[7] = static_cast<unsigned char>((dir_ofs >> 24) & 0xFFu);
    data[8] = static_cast<unsigned char>(dir_len & 0xFFu);
    data[9] = static_cast<unsigned char>((dir_len >> 8) & 0xFFu);
    data[10] = static_cast<unsigned char>((dir_len >> 16) & 0xFFu);
    data[11] = static_cast<unsigned char>((dir_len >> 24) & 0xFFu);

    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
    return out.good();
}

bool WriteAdatFile(const stdfs::path &path, const std::vector<std::pair<std::string, std::string>> &entries)
{
    std::error_code ec;
    stdfs::create_directories(path.parent_path(), ec);

    std::vector<unsigned char> data;
    data.insert(data.end(), { 'A', 'D', 'A', 'T' });
    WriteLE32(data, 0); // dirofs placeholder
    WriteLE32(data, 0); // dirlen placeholder
    WriteLE32(data, 9); // ADAT version 9

    struct DirRec {
        std::string name;
        uint32_t ofs;
        uint32_t len;
    };
    std::vector<DirRec> recs;
    for (const auto &kv : entries) {
        const uint32_t ofs = static_cast<uint32_t>(data.size());
        data.insert(data.end(), kv.second.begin(), kv.second.end());
        recs.push_back({ kv.first, ofs, static_cast<uint32_t>(kv.second.size()) });
    }

    const uint32_t dir_ofs = static_cast<uint32_t>(data.size());
    const uint32_t dir_len = static_cast<uint32_t>(recs.size() * 144u);
    for (const auto &r : recs) {
        unsigned char entry[144] = {};
        const size_t nlen = r.name.size() < 127u ? r.name.size() : 127u;
        std::memcpy(entry, r.name.data(), nlen);
        entry[128] = static_cast<unsigned char>(r.ofs & 0xFFu);
        entry[129] = static_cast<unsigned char>((r.ofs >> 8) & 0xFFu);
        entry[130] = static_cast<unsigned char>((r.ofs >> 16) & 0xFFu);
        entry[131] = static_cast<unsigned char>((r.ofs >> 24) & 0xFFu);
        entry[132] = static_cast<unsigned char>(r.len & 0xFFu);
        entry[133] = static_cast<unsigned char>((r.len >> 8) & 0xFFu);
        entry[134] = static_cast<unsigned char>((r.len >> 16) & 0xFFu);
        entry[135] = static_cast<unsigned char>((r.len >> 24) & 0xFFu);
        // comp_len = 0 (uncompressed)
        data.insert(data.end(), entry, entry + 144);
    }

    data[4]  = static_cast<unsigned char>(dir_ofs & 0xFFu);
    data[5]  = static_cast<unsigned char>((dir_ofs >> 8) & 0xFFu);
    data[6]  = static_cast<unsigned char>((dir_ofs >> 16) & 0xFFu);
    data[7]  = static_cast<unsigned char>((dir_ofs >> 24) & 0xFFu);
    data[8]  = static_cast<unsigned char>(dir_len & 0xFFu);
    data[9]  = static_cast<unsigned char>((dir_len >> 8) & 0xFFu);
    data[10] = static_cast<unsigned char>((dir_len >> 16) & 0xFFu);
    data[11] = static_cast<unsigned char>((dir_len >> 24) & 0xFFu);

    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
    return out.good();
}

int test_catalog_and_titles()
{
    CHECK(Com_GameProfileCount() == 22);
    CHECK(Com_GameManagerProfileCount() == 22);
    CHECK(Com_GameManagerTitleCount() == 20);
    CHECK(Com_GameProfileByIndex(22) == nullptr);
    CHECK(Com_GameProfileById(FNTECH2_PROFILE_INVALID) == nullptr);
    CHECK(Com_GameManagerTitleById(FNTECH2_TITLE_KMQ2) != nullptr);
    CHECK(Com_GameManagerTitleById(FNTECH2_TITLE_QUAKE1) != nullptr);
    CHECK(Com_GameManagerTitleById(FNTECH2_TITLE_QUAKE1_RERELEASE) != nullptr);
    CHECK(Com_GameManagerTitleById(FNTECH2_TITLE_QUAKEWORLD) != nullptr);
    CHECK(Com_GameManagerTitleById(FNTECH2_TITLE_HEXEN2) != nullptr);
    CHECK(Com_GameManagerTitleById(FNTECH2_TITLE_HEXENWORLD) != nullptr);
    CHECK(Com_GameManagerTitleById(FNTECH2_TITLE_QUAKE2) != nullptr);
    CHECK(Com_GameManagerTitleById(FNTECH2_TITLE_AQTION) != nullptr);
    CHECK(Com_GameManagerTitleById(FNTECH2_TITLE_DDAY) != nullptr);
    CHECK(Com_GameManagerTitleById(FNTECH2_TITLE_PAINTBALL2) != nullptr);
    CHECK(Com_GameManagerTitleById(FNTECH2_TITLE_KINGPIN) != nullptr);
    CHECK(Com_GameManagerTitleById(FNTECH2_TITLE_SIN) != nullptr);
    CHECK(Com_GameManagerTitleById(FNTECH2_TITLE_HERETIC2) != nullptr);
    CHECK(Com_GameManagerTitleById(FNTECH2_TITLE_DAIKATANA) != nullptr);
    CHECK(Com_GameManagerTitleById(FNTECH2_TITLE_ANACHRONOX) != nullptr);
    CHECK(Com_GameManagerTitleById(FNTECH2_TITLE_UFOAI) != nullptr);
    CHECK(Com_GameManagerTitleById(FNTECH2_TITLE_SOF) != nullptr);
    CHECK(Com_GameManagerTitleProfileCount(FNTECH2_TITLE_QUAKE1) == 1);
    CHECK(Com_GameManagerTitleProfileCount(FNTECH2_TITLE_QUAKE1_RERELEASE) == 1);
    CHECK(Com_GameManagerTitleProfileCount(FNTECH2_TITLE_QUAKEWORLD) == 1);
    CHECK(Com_GameManagerTitleProfileCount(FNTECH2_TITLE_HEXEN2) == 1);
    CHECK(Com_GameManagerTitleProfileCount(FNTECH2_TITLE_HEXENWORLD) == 1);
    CHECK(Com_GameManagerTitleProfileCount(FNTECH2_TITLE_QUAKE2) == 3);
    CHECK(Com_GameManagerTitleProfileCount(FNTECH2_TITLE_QUAKE2_RERELEASE) == 1);
    CHECK(Com_GameManagerTitleProfileCount(FNTECH2_TITLE_KMQ2) == 1);
    CHECK(Com_GameManagerTitleProfileCount(FNTECH2_TITLE_GRAVITYBONE) == 1);
    CHECK(Com_GameManagerTitleProfileCount(FNTECH2_TITLE_TFOL) == 1);
    CHECK(Com_GameManagerTitleProfileCount(FNTECH2_TITLE_AQTION) == 1);
    CHECK(Com_GameManagerTitleProfileCount(FNTECH2_TITLE_DDAY) == 1);
    CHECK(Com_GameManagerTitleProfileCount(FNTECH2_TITLE_PAINTBALL2) == 1);
    CHECK(Com_GameManagerTitleProfileCount(FNTECH2_TITLE_KINGPIN) == 1);
    CHECK(Com_GameManagerTitleProfileCount(FNTECH2_TITLE_SIN) == 1);
    CHECK(Com_GameManagerTitleProfileCount(FNTECH2_TITLE_HERETIC2) == 1);
    CHECK(Com_GameManagerTitleProfileCount(FNTECH2_TITLE_DAIKATANA) == 1);
    CHECK(Com_GameManagerTitleProfileCount(FNTECH2_TITLE_ANACHRONOX) == 1);
    CHECK(Com_GameManagerTitleProfileCount(FNTECH2_TITLE_UFOAI) == 1);
    CHECK(Com_GameManagerTitleProfileCount(FNTECH2_TITLE_SOF) == 1);

    const fntech2_game_profile_t *sinp = Com_FindGameProfile("sin");
    CHECK(sinp != nullptr && sinp->id == FNTECH2_PROFILE_SIN);
    CHECK(sinp->module_abi == FNTECH2_MODULE_ABI_SIN);
    CHECK(std::strcmp(sinp->base_game, "base") == 0);
    CHECK(std::strcmp(sinp->steam_app_id, "1313") == 0);
    CHECK((sinp->archive_flags & FNTECH2_ARCHIVE_SIN) != 0u);
    CHECK(Com_FindGameProfile("singold") == sinp);
    CHECK(Com_FindGameProfile("sin-gold") == sinp);
    CHECK(Com_GameManagerCanActivate(sinp));
    CHECK(Com_GameProfileAllowsProtocol(sinp, 1038));
    CHECK(Com_GameProfileAllowsProtocol(sinp, 41));
    CHECK(!Com_GameProfileAllowsProtocol(sinp, 34));

    const fntech2_game_profile_t *dk = Com_FindGameProfile("daikatana");
    CHECK(dk != nullptr && dk->id == FNTECH2_PROFILE_DAIKATANA);
    CHECK(dk->module_abi == FNTECH2_MODULE_ABI_DAIKATANA);
    CHECK(std::strcmp(dk->base_game, "data") == 0);
    CHECK(std::strcmp(dk->steam_app_id, "242980") == 0);
    CHECK(std::strcmp(dk->retail_win_module, "builtin") == 0);
    CHECK((dk->archive_flags & FNTECH2_ARCHIVE_DKPAK) != 0u);
    CHECK(Com_FindGameProfile("dk") == dk);
    CHECK(Com_FindGameProfile("dk1") == dk);
    CHECK(Com_FindGameProfile("john-romeros-daikatana") == dk);
    CHECK(Com_GameProfileAllowsProtocol(dk, 36));
    CHECK(!Com_GameProfileAllowsProtocol(dk, 15));

    const fntech2_game_profile_t *anox = Com_FindGameProfile("anachronox");
    CHECK(anox != nullptr && anox->id == FNTECH2_PROFILE_ANACHRONOX);
    CHECK(anox->module_abi == FNTECH2_MODULE_ABI_ANACHRONOX);
    CHECK(std::strcmp(anox->base_game, "anoxdata") == 0);
    CHECK(std::strcmp(anox->steam_app_id, "242940") == 0);
    CHECK(Com_FindGameProfile("anox") == anox);
    CHECK(Com_FindGameProfile("anoxdata") == anox);
    CHECK(Com_GameManagerCanActivate(anox));
    CHECK(Com_GameManagerAllowsPak(anox, "MAPS.dat"));
    CHECK(Com_GameManagerSupportsRetailNativeModule(anox, "x86_64", ".dll"));
    CHECK(Com_GameManagerSupportsRetailNativeModule(anox, "x86", ".dll"));
    CHECK(Com_GameManagerSupportsRetailNativeModule(anox, "x86_64", ".so"));

    const fntech2_game_profile_t *q1 = Com_FindGameProfile("q1");
    CHECK(q1 != nullptr && q1->id == FNTECH2_PROFILE_Q1);
    CHECK(q1->module_abi == FNTECH2_MODULE_ABI_QUAKEC);
    CHECK(std::strcmp(q1->base_game, "id1") == 0);
    CHECK(std::strcmp(q1->steam_app_id, "2310") == 0);
    CHECK(std::strcmp(q1->retail_win_module, "progs.dat") == 0);
    CHECK(Com_FindGameProfile("quake") == q1);
    CHECK(Com_FindGameProfile("quake1") == q1);
    CHECK(Com_FindGameProfile("id1") == q1);
    CHECK(Com_GameManagerCanActivate(q1));

    const fntech2_game_profile_t *q1re = Com_FindGameProfile("q1re");
    CHECK(q1re != nullptr && q1re->id == FNTECH2_PROFILE_Q1RE);
    CHECK(q1re->module_abi == FNTECH2_MODULE_ABI_QUAKEC);
    CHECK(std::strcmp(q1re->base_game, "id1") == 0);
    CHECK(std::strcmp(q1re->steam_app_id, "2310") == 0);
    CHECK(q1re->steam_subdir != nullptr && std::strcmp(q1re->steam_subdir, "rerelease") == 0);
    CHECK((q1re->archive_flags & FNTECH2_ARCHIVE_KPF) != 0u);
    CHECK(Com_FindGameProfile("quake1re") == q1re);
    CHECK(Com_FindGameProfile("q1-rerelease") == q1re);
    CHECK(Com_FindGameProfile("quake-rerelease") == q1re);
    CHECK(Com_GameManagerCanActivate(q1re));

    const fntech2_game_profile_t *q2 = Com_FindGameProfile("q2");
    CHECK(q2 != nullptr && q2->id == FNTECH2_PROFILE_Q2);
    CHECK(Com_FindGameProfile("Quake2") == q2);
    CHECK(Com_FindGameProfile("Q2-RETAIL") == q2);
    CHECK(Com_GameManagerCanActivate(q2));

    const fntech2_game_profile_t *q2_demo = Com_FindGameProfile("q2-demo");
    CHECK(q2_demo != nullptr && q2_demo->id == FNTECH2_PROFILE_Q2_DEMO);
    CHECK(Com_FindGameProfile("q2demo") == q2_demo);

    const fntech2_game_profile_t *q2_test = Com_FindGameProfile("q2-test");
    CHECK(q2_test != nullptr && q2_test->id == FNTECH2_PROFILE_Q2_TEST);
    CHECK(q2_test->module_abi == FNTECH2_MODULE_ABI_Q2TEST);

    const fntech2_game_profile_t *q2re = Com_FindGameProfile("q2re");
    CHECK(q2re != nullptr && q2re->id == FNTECH2_PROFILE_Q2RE);
    CHECK(q2re->module_abi == FNTECH2_MODULE_ABI_RERELEASE);
    CHECK(std::strcmp(q2re->retail_win_module, "game_x64.dll") == 0);

    const fntech2_game_profile_t *kmq2 = Com_FindGameProfile("kmq2");
    CHECK(kmq2 != nullptr && kmq2->id == FNTECH2_PROFILE_KMQ2);
    CHECK(kmq2->module_abi == FNTECH2_MODULE_ABI_KMQ2);
    CHECK(std::strcmp(kmq2->base_game, "baseq2") == 0);
    CHECK(std::strcmp(kmq2->config_file, "fntech2_kmq2.cfg") == 0);
    CHECK((kmq2->archive_flags & FNTECH2_ARCHIVE_PK3) != 0u);
    CHECK((kmq2->archive_flags & FNTECH2_ARCHIVE_PAK) != 0u);
    CHECK(Com_FindGameProfile("kmquake2") == kmq2);
    CHECK(Com_FindGameProfile("lazarus") == kmq2);
    CHECK(Com_FindGameProfile("kmq2-lazarus") == kmq2);
    CHECK(Com_GameManagerCanActivate(kmq2));
    CHECK(Com_GameManagerSupportsRetailNativeModule(kmq2, "x86_64", ".dll"));
    CHECK(Com_GameManagerSupportsRetailNativeModule(kmq2, "x86", ".dll"));

    const fntech2_game_profile_t *gb = Com_FindGameProfile("gravitybone");
    CHECK(gb != nullptr && gb->id == FNTECH2_PROFILE_GRAVITYBONE);
    CHECK(gb->module_abi == FNTECH2_MODULE_ABI_KMQ2_GB);
    CHECK(std::strcmp(gb->steam_app_id, "974090") == 0);
    CHECK(std::strcmp(gb->retail_win_module, "kmq2gamex86.dll") == 0);
    CHECK(Com_FindGameProfile("gb") == gb);
    CHECK(Com_FindGameProfile("gravity-bone") == gb);

    const fntech2_game_profile_t *tfol = Com_FindGameProfile("tfol");
    CHECK(tfol != nullptr && tfol->id == FNTECH2_PROFILE_TFOL);
    CHECK(tfol->module_abi == FNTECH2_MODULE_ABI_KMQ2_TFOL);
    CHECK(std::strcmp(tfol->steam_app_id, "214700") == 0);
    CHECK(std::strcmp(tfol->retail_win_module, "kmq2gamex64.dll") == 0);
    CHECK(Com_FindGameProfile("ThirtyFlightsOfLoving") == tfol);
    CHECK(Com_FindGameProfile("thirty-flights-of-loving") == tfol);

    const fntech2_game_profile_t *aqtion = Com_FindGameProfile("aqtion");
    CHECK(aqtion != nullptr && aqtion->id == FNTECH2_PROFILE_AQTION);
    CHECK(aqtion->module_abi == FNTECH2_MODULE_ABI_AQTION);
    CHECK(std::strcmp(aqtion->base_game, "action") == 0);
    CHECK(std::strcmp(aqtion->steam_app_id, "1978800") == 0);
    CHECK(std::strcmp(aqtion->steam_install_dir, "AQtion") == 0);
    CHECK(std::strcmp(aqtion->retail_win_module, "gamex86_64.dll") == 0);
    CHECK(Com_FindGameProfile("aq2") == aqtion);
    CHECK(Com_FindGameProfile("action") == aqtion);
    CHECK(Com_FindGameProfile("ActionQuake2") == aqtion);

    const fntech2_game_profile_t *dday = Com_FindGameProfile("dday");
    CHECK(dday != nullptr && dday->id == FNTECH2_PROFILE_DDAY);
    CHECK(dday->module_abi == FNTECH2_MODULE_ABI_DDAY);

    const fntech2_game_profile_t *sof = Com_FindGameProfile("sof");
    CHECK(sof != nullptr && sof->id == FNTECH2_PROFILE_SOF);
    CHECK(sof->module_abi == FNTECH2_MODULE_ABI_SOF);
    CHECK(std::strcmp(sof->base_game, "base") == 0);
    CHECK(Com_FindGameProfile("soldieroffortune") == sof);
    CHECK(Com_FindGameProfile("sof1") == sof);
    CHECK(Com_FindGameProfile("sof-platinum") == sof);
    CHECK(Com_GameManagerCanActivate(sof));
    CHECK(Com_GameManagerSupportsRetailNativeModule(sof, "x86_64", ".dll"));
    CHECK(Com_GameManagerSupportsRetailNativeModule(sof, "x86", ".dll"));
    CHECK(Com_GameManagerSupportsRetailNativeModule(sof, "x86_64", ".so"));
    CHECK(Com_GameProfileAllowsProtocol(sof, 36));
    CHECK(Com_GameProfileAllowsProtocol(sof, 37));
    CHECK(Com_GameProfileAllowsProtocol(sof, 3436));
    CHECK(!Com_GameProfileAllowsProtocol(sof, 34));
    CHECK(std::strcmp(dday->base_game, "dday") == 0);
    CHECK(dday->discovery_mode == FNTECH2_DISCOVERY_EXPLICIT);
    CHECK(std::strcmp(dday->retail_win_module, "gamex86_64.dll") == 0);
    CHECK(Com_FindGameProfile("dday-normandy") == dday);
    CHECK(Com_FindGameProfile("DDayNormandy") == dday);
    CHECK(Com_FindGameProfile("normandy") == dday);

    const fntech2_game_profile_t *pb2 = Com_FindGameProfile("paintball2");
    CHECK(pb2 != nullptr && pb2->id == FNTECH2_PROFILE_PAINTBALL2);
    CHECK(pb2->module_abi == FNTECH2_MODULE_ABI_PAINTBALL2);
    CHECK(std::strcmp(pb2->base_game, "pball") == 0);
    CHECK(pb2->discovery_mode == FNTECH2_DISCOVERY_EXPLICIT);
    CHECK(std::strcmp(pb2->retail_win_module, "gamex86.dll") == 0);
    CHECK(Com_FindGameProfile("pb2") == pb2);
    CHECK(Com_FindGameProfile("pball") == pb2);
    CHECK(Com_FindGameProfile("DPBall") == pb2);

    const fntech2_game_profile_t *kp = Com_FindGameProfile("kingpin");
    CHECK(kp != nullptr && kp->id == FNTECH2_PROFILE_KINGPIN);
    CHECK(kp->module_abi == FNTECH2_MODULE_ABI_KINGPIN);
    CHECK(std::strcmp(kp->base_game, "main") == 0);
    CHECK(std::strcmp(kp->steam_app_id, "38430") == 0);
    CHECK(std::strcmp(kp->steam_install_dir, "Kingpin") == 0);
    CHECK(kp->discovery_mode == FNTECH2_DISCOVERY_STEAM_APP);
    CHECK(std::strcmp(kp->retail_win_module, "gamex86.dll") == 0);
    CHECK(Com_FindGameProfile("kp") == kp);
    CHECK(Com_FindGameProfile("kpin") == kp);
    CHECK(Com_FindGameProfile("kingpin-life-of-crime") == kp);
    CHECK(Com_GameManagerCanActivate(kp));

    const fntech2_game_profile_t *h2 = Com_FindGameProfile("heretic2");
    CHECK(h2 != nullptr && h2->id == FNTECH2_PROFILE_HERETIC2);
    CHECK(h2->module_abi == FNTECH2_MODULE_ABI_HERETIC2);
    CHECK(std::strcmp(h2->base_game, "base") == 0);
    CHECK(std::strcmp(h2->retail_win_module, "gamex86.dll") == 0);
    CHECK(Com_FindGameProfile("htic2") == h2);
    CHECK(Com_FindGameProfile("heretic-ii") == h2);
    CHECK(Com_FindGameProfile("heretic-2") == h2);
    CHECK(Com_FindGameProfile("hereticii") == h2);
    CHECK(Com_GameProfileAllowsProtocol(h2, 51));
    CHECK(Com_GameProfileAllowsProtocol(h2, 1038));
    CHECK(!Com_GameProfileAllowsProtocol(h2, 34));
    CHECK(Com_GameManagerSupportsRetailNativeModule(h2, "x86", ".dll"));
    CHECK(!Com_GameManagerSupportsRetailNativeModule(h2, "x86_64", ".dll"));

    const fntech2_game_profile_t *hx2 = Com_FindGameProfile("hexen2");
    CHECK(hx2 != nullptr && hx2->id == FNTECH2_PROFILE_HEXEN2);
    CHECK(hx2->module_abi == FNTECH2_MODULE_ABI_HEXENC);
    CHECK(std::strcmp(hx2->base_game, "data1") == 0);
    CHECK(std::strcmp(hx2->steam_app_id, "9060") == 0);
    CHECK(Com_FindGameProfile("hx2") == hx2);
    CHECK(Com_FindGameProfile("hexen-2") == hx2);
    CHECK(Com_FindGameProfile("hexenii") == hx2);
    CHECK(Com_FindGameProfile("hexen-ii") == hx2);
    CHECK(Com_GameManagerCanActivate(hx2));
    CHECK(Com_GameManagerSupportsRetailNativeModule(hx2, "x86_64", ".dll"));
    CHECK(Com_GameManagerSupportsRetailNativeModule(hx2, "x86", ".dll"));
    CHECK(Com_GameProfileAllowsProtocol(hx2, 18));
    CHECK(Com_GameProfileAllowsProtocol(hx2, 19));
    CHECK(!Com_GameProfileAllowsProtocol(hx2, 15));
    CHECK(!Com_GameProfileAllowsProtocol(hx2, 34));

    const fntech2_game_profile_t *qw = Com_FindGameProfile("qw");
    CHECK(qw != nullptr && qw->id == FNTECH2_PROFILE_QW);
    CHECK(qw->module_abi == FNTECH2_MODULE_ABI_QUAKEC_QW);
    CHECK(std::strcmp(qw->base_game, "id1") == 0);
    CHECK(std::strcmp(qw->steam_app_id, "2310") == 0);
    CHECK(std::strcmp(qw->retail_win_module, "qwprogs.dat") == 0);
    CHECK(qw->preferred_protocol == 28);
    CHECK(Com_FindGameProfile("quakeworld") == qw);
    CHECK(Com_FindGameProfile("qworld") == qw);
    CHECK(Com_FindGameProfile("qwcl") == qw);
    CHECK(Com_FindGameProfile("qwsv") == qw);
    CHECK(Com_GameManagerCanActivate(qw));
    CHECK(Com_GameManagerSupportsRetailNativeModule(qw, "x86_64", ".dll"));
    CHECK(Com_GameManagerSupportsRetailNativeModule(qw, "x86", ".dll"));
    CHECK(Com_GameManagerSupportsRetailNativeModule(qw, "x86_64", ".so"));
    CHECK(Com_GameProfileAllowsProtocol(qw, 26));
    CHECK(Com_GameProfileAllowsProtocol(qw, 27));
    CHECK(Com_GameProfileAllowsProtocol(qw, 28));
    CHECK(!Com_GameProfileAllowsProtocol(qw, 15));
    CHECK(!Com_GameProfileAllowsProtocol(qw, 19));
    CHECK(!Com_GameProfileAllowsProtocol(qw, 34));

    const fntech2_game_profile_t *hw = Com_FindGameProfile("hw");
    CHECK(hw != nullptr && hw->id == FNTECH2_PROFILE_HEXENWORLD);
    CHECK(hw->module_abi == FNTECH2_MODULE_ABI_HEXENC_HW);
    CHECK(std::strcmp(hw->base_game, "data1") == 0);
    CHECK(std::strcmp(hw->steam_app_id, "9060") == 0);
    CHECK(std::strcmp(hw->retail_win_module, "hwprogs.dat") == 0);
    CHECK(hw->preferred_protocol == 25);
    CHECK(Com_FindGameProfile("hexenworld") == hw);
    CHECK(Com_FindGameProfile("h2w") == hw);
    CHECK(Com_FindGameProfile("hwcl") == hw);
    CHECK(Com_FindGameProfile("hwsv") == hw);
    CHECK(Com_GameManagerCanActivate(hw));
    CHECK(Com_GameManagerSupportsRetailNativeModule(hw, "x86_64", ".dll"));
    CHECK(Com_GameManagerSupportsRetailNativeModule(hw, "x86", ".dll"));
    CHECK(Com_GameManagerSupportsRetailNativeModule(hw, "x86_64", ".so"));
    CHECK(Com_GameProfileAllowsProtocol(hw, 24));
    CHECK(Com_GameProfileAllowsProtocol(hw, 25));
    CHECK(Com_GameProfileAllowsProtocol(hw, 26));
    CHECK(!Com_GameProfileAllowsProtocol(hw, 19));
    CHECK(!Com_GameProfileAllowsProtocol(hw, 28));
    CHECK(!Com_GameProfileAllowsProtocol(hw, 34));

    // "h2" is ambiguous between Heretic II and Hexen II and must not resolve.
    CHECK(Com_FindGameProfile("h2") == nullptr);

    // Every profile key and alias must be globally unique (case-insensitive)
    // and resolve back to its owning profile.
    std::set<std::string> seen_names;
    auto check_unique_name = [&](const char *raw, const fntech2_game_profile_t *owner) -> bool {
        if (!raw || !raw[0]) return false;
        std::string lower;
        for (const char *p = raw; *p; ++p) {
            lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(*p))));
        }
        if (!seen_names.insert(lower).second) {
            return false;
        }
        return Com_FindGameProfile(raw) == owner;
    };
    for (size_t i = 0; i < Com_GameProfileCount(); ++i) {
        const fntech2_game_profile_t *p = Com_GameProfileByIndex(i);
        CHECK(p != nullptr);
        CHECK(check_unique_name(p->key, p));
        for (size_t a = 0; a < FNTECH2_MAX_PROFILE_ALIASES; ++a) {
            if (p->aliases[a] != nullptr) {
                CHECK(check_unique_name(p->aliases[a], p));
            }
        }
    }

    const fntech2_game_profile_t *ufoai = Com_FindGameProfile("ufoai");
    CHECK(ufoai != nullptr && ufoai->id == FNTECH2_PROFILE_UFOAI);
    CHECK(ufoai->module_abi == FNTECH2_MODULE_ABI_UFOAI);
    CHECK(std::strcmp(ufoai->base_game, "base") == 0);
    CHECK(ufoai->discovery_mode == FNTECH2_DISCOVERY_EXPLICIT);
    CHECK(std::strcmp(ufoai->retail_win_module, "game.dll") == 0);
    CHECK(Com_FindGameProfile("ufo") == ufoai);
    CHECK(Com_FindGameProfile("ufo-ai") == ufoai);
    CHECK(Com_FindGameProfile("UFOAlienInvasion") == ufoai);
    CHECK(Com_GameManagerCanActivate(ufoai));

    CHECK(Com_FindGameProfile(nullptr) == nullptr);
    CHECK(Com_FindGameProfile("") == nullptr);
    CHECK(Com_FindGameProfile("q3") == nullptr);

    // Dialogue ducking is strictly enabled only on profiles with spoken in-game dialogue.
    for (size_t i = 0; i < Com_GameProfileCount(); ++i) {
        const fntech2_game_profile_t *p = Com_GameProfileByIndex(i);
        CHECK(p != nullptr);
        const bool expected_duck =
            p->id == FNTECH2_PROFILE_KINGPIN ||
            p->id == FNTECH2_PROFILE_SIN ||
            p->id == FNTECH2_PROFILE_HERETIC2 ||
            p->id == FNTECH2_PROFILE_DAIKATANA ||
            p->id == FNTECH2_PROFILE_ANACHRONOX ||
            p->id == FNTECH2_PROFILE_SOF;
        CHECK(p->supports_dialogue_ducking == expected_duck);
    }
    Com_ResetGameProfileForTests();
    CHECK(!Com_GameSupportsDialogueDucking());
    CHECK(Com_ActivateGameProfileId(FNTECH2_PROFILE_Q2RE, nullptr, 0));
    CHECK(!Com_GameSupportsDialogueDucking());
    Com_ResetGameProfileForTests();
    CHECK(Com_ActivateGameProfileId(FNTECH2_PROFILE_HERETIC2, nullptr, 0));
    CHECK(Com_GameSupportsDialogueDucking());
    Com_ResetGameProfileForTests();

    return 0;
}

int test_module_and_archive_policies()
{
    char name[64] = {};

    const fntech2_game_profile_t *q1 = Com_FindGameProfile("q1");
    const fntech2_game_profile_t *q2 = Com_FindGameProfile("q2");
    const fntech2_game_profile_t *q2re = Com_FindGameProfile("q2re");
    const fntech2_game_profile_t *gb = Com_FindGameProfile("gravitybone");
    const fntech2_game_profile_t *tfol = Com_FindGameProfile("tfol");
    const fntech2_game_profile_t *aqtion = Com_FindGameProfile("aqtion");
    const fntech2_game_profile_t *dday = Com_FindGameProfile("dday");
    const fntech2_game_profile_t *pb2 = Com_FindGameProfile("paintball2");
    const fntech2_game_profile_t *kp = Com_FindGameProfile("kingpin");
    const fntech2_game_profile_t *ufoai = Com_FindGameProfile("ufoai");

    // Native module naming strictly per profile & host architecture
    CHECK(Com_GameManagerNativeModuleFilename(q2, "x86", ".dll", 0, name, sizeof(name)));
    CHECK(std::strcmp(name, "gamex86.dll") == 0);
    CHECK(!Com_GameManagerNativeModuleFilename(q2, "x86", ".dll", 1, name, sizeof(name)));

    CHECK(Com_GameManagerNativeModuleFilename(q2re, "x86_64", ".dll", 0, name, sizeof(name)));
    CHECK(std::strcmp(name, "game_x64.dll") == 0);

    CHECK(Com_GameManagerNativeModuleFilename(gb, "x86", ".dll", 0, name, sizeof(name)));
    CHECK(std::strcmp(name, "kmq2gamex86.dll") == 0);
    CHECK(Com_GameManagerSupportsRetailNativeModule(gb, "x86", ".dll"));
    CHECK(!Com_GameManagerSupportsRetailNativeModule(gb, "x86_64", ".dll"));

    CHECK(Com_GameManagerNativeModuleFilename(tfol, "x86", ".dll", 0, name, sizeof(name)));
    CHECK(std::strcmp(name, "kmq2gamex86.dll") == 0);
    CHECK(Com_GameManagerNativeModuleFilename(tfol, "x86_64", ".dll", 0, name, sizeof(name)));
    CHECK(std::strcmp(name, "kmq2gamex64.dll") == 0);
    CHECK(Com_GameManagerNativeModuleFilename(tfol, "x86_64", ".so", 0, name, sizeof(name)));
    CHECK(std::strcmp(name, "kmq2gamex64.so") == 0);
    CHECK(Com_GameManagerSupportsRetailNativeModule(tfol, "x86", ".dll"));
    CHECK(Com_GameManagerSupportsRetailNativeModule(tfol, "x86_64", ".dll"));
    CHECK(Com_GameManagerSupportsRetailNativeModule(tfol, "x86_64", ".so"));

    CHECK(Com_GameManagerNativeModuleFilename(aqtion, "x86_64", ".dll", 0, name, sizeof(name)));
    CHECK(std::strcmp(name, "gamex86_64.dll") == 0);
    CHECK(Com_GameManagerNativeModuleFilename(aqtion, "x86_64", ".dll", 1, name, sizeof(name)));
    CHECK(std::strcmp(name, "gamex64.dll") == 0);
    CHECK(Com_GameManagerNativeModuleFilename(aqtion, "x86", ".dll", 0, name, sizeof(name)));
    CHECK(std::strcmp(name, "gamex86.dll") == 0);
    CHECK(Com_GameManagerNativeModuleFilename(aqtion, "x86_64", ".so", 0, name, sizeof(name)));
    CHECK(std::strcmp(name, "gamex86_64.so") == 0);
    CHECK(Com_GameManagerNativeModuleFilename(q2, "x86_64", ".so", 0, name, sizeof(name)));
    CHECK(std::strcmp(name, "gamex86_64.so") == 0);
    CHECK(Com_GameManagerNativeModuleFilename(q2, "x86_64", ".so", 3, name, sizeof(name)));
    CHECK(std::strcmp(name, "game.so") == 0);
    CHECK(Com_GameManagerNativeModuleFilename(q2, "arm64", ".dylib", 0, name, sizeof(name)));
    CHECK(std::strcmp(name, "gamearm64.dylib") == 0);
    CHECK(Com_GameManagerNativeModuleFilename(q2, "aarch64", ".so", 1, name, sizeof(name)));
    CHECK(std::strcmp(name, "gameaarch64.so") == 0);
    CHECK(Com_GameManagerNativeModuleFilename(q2, "arm64", ".dylib", 4, name, sizeof(name)));
    CHECK(std::strcmp(name, "game.dylib") == 0);
    CHECK(Com_GameManagerNativeModuleFilename(q2re, "x86_64", ".so", 0, name, sizeof(name)));
    CHECK(std::strcmp(name, "game_x86_64.so") == 0);
    CHECK(Com_GameManagerNativeModuleFilename(q2re, "x86_64", ".so", 1, name, sizeof(name)));
    CHECK(std::strcmp(name, "game_x64.so") == 0);
    CHECK(Com_GameManagerNativeModuleFilename(q2re, "arm64", ".dylib", 0, name, sizeof(name)));
    CHECK(std::strcmp(name, "game_arm64.dylib") == 0);
    CHECK(Com_GameManagerNativeModuleFilename(q2re, "aarch64", ".so", 1, name, sizeof(name)));
    CHECK(std::strcmp(name, "game_aarch64.so") == 0);
    CHECK(Com_GameManagerSupportsRetailNativeModule(aqtion, "x86_64", ".dll"));
    CHECK(Com_GameManagerSupportsRetailNativeModule(aqtion, "x86", ".dll"));
    CHECK(Com_GameManagerSupportsRetailNativeModule(aqtion, "x86_64", ".so"));
    CHECK(Com_GameManagerSupportsRetailNativeModule(aqtion, "aarch64", ".dylib"));

    CHECK(Com_GameManagerNativeModuleFilename(dday, "x86_64", ".dll", 0, name, sizeof(name)));
    CHECK(std::strcmp(name, "gamex86_64.dll") == 0);
    CHECK(Com_GameManagerNativeModuleFilename(dday, "x86_64", ".dll", 1, name, sizeof(name)));
    CHECK(std::strcmp(name, "gamex64.dll") == 0);
    CHECK(Com_GameManagerNativeModuleFilename(dday, "x86_64", ".dll", 2, name, sizeof(name)));
    CHECK(std::strcmp(name, "gamex86_64.real.dll") == 0);
    CHECK(Com_GameManagerNativeModuleFilename(dday, "x86", ".dll", 0, name, sizeof(name)));
    CHECK(std::strcmp(name, "gamex86.dll") == 0);
    CHECK(Com_GameManagerNativeModuleFilename(dday, "x86", ".dll", 1, name, sizeof(name)));
    CHECK(std::strcmp(name, "gamex86.real.dll") == 0);
    CHECK(Com_GameManagerNativeModuleFilename(dday, "x86_64", ".so", 0, name, sizeof(name)));
    CHECK(std::strcmp(name, "gamex86_64.so") == 0);
    CHECK(Com_GameManagerNativeModuleFilename(dday, "x86_64", ".so", 1, name, sizeof(name)));
    CHECK(std::strcmp(name, "gamex86_64.real.so") == 0);
    CHECK(Com_GameManagerSupportsRetailNativeModule(dday, "x86_64", ".dll"));
    CHECK(Com_GameManagerSupportsRetailNativeModule(dday, "x86", ".dll"));
    CHECK(Com_GameManagerSupportsRetailNativeModule(dday, "x86_64", ".so"));
    CHECK(Com_GameManagerSupportsRetailNativeModule(dday, "aarch64", ".dylib"));

    CHECK(Com_GameManagerNativeModuleFilename(pb2, "x86", ".dll", 0, name, sizeof(name)));
    CHECK(std::strcmp(name, "gamex86.dll") == 0);
    CHECK(Com_GameManagerNativeModuleFilename(pb2, "x86_64", ".dll", 0, name, sizeof(name)));
    CHECK(std::strcmp(name, "gamex86_64.dll") == 0);
    CHECK(Com_GameManagerSupportsRetailNativeModule(pb2, "x86", ".dll"));
    CHECK(!Com_GameManagerSupportsRetailNativeModule(pb2, "x86_64", ".dll"));

    CHECK(Com_GameManagerNativeModuleFilename(kp, "x86", ".dll", 0, name, sizeof(name)));
    CHECK(std::strcmp(name, "gamex86.dll") == 0);
    CHECK(Com_GameManagerNativeModuleFilename(kp, "x86_64", ".dll", 0, name, sizeof(name)));
    CHECK(std::strcmp(name, "gamex86_64.dll") == 0);
    CHECK(Com_GameManagerSupportsRetailNativeModule(kp, "x86", ".dll"));
    CHECK(!Com_GameManagerSupportsRetailNativeModule(kp, "x86_64", ".dll"));
    CHECK(Com_GameManagerAllowsPak(kp, "Pak0.pak"));
    CHECK(Com_GameManagerAllowsPak(kp, "extras.pkz"));
    CHECK(!Com_GameManagerAllowsPak(kp, "pak0.pk3"));
    CHECK(!Com_GameManagerAllowsPak(kp, "Q2Game.kpf"));

    CHECK(Com_GameManagerSupportsRetailNativeModule(q1, "x86", ".dll"));
    CHECK(Com_GameManagerSupportsRetailNativeModule(q1, "x86_64", ".dll"));
    CHECK(Com_GameManagerSupportsRetailNativeModule(q1, "x86_64", ".so"));
    CHECK(Com_GameManagerAllowsPak(q1, "pak0.pak"));
    CHECK(Com_GameManagerAllowsPak(q1, "pak1.pak"));
    CHECK(!Com_GameManagerAllowsPak(q1, "Q2Game.kpf"));

    // Archive admission and ordering
    CHECK(Com_GameManagerAllowsPak(q2, "pak0.pak"));
    CHECK(Com_GameManagerAllowsPak(q2, "extras.pkz"));
    CHECK(!Com_GameManagerAllowsPak(q2, "pak0.pk3"));
    CHECK(!Com_GameManagerAllowsPak(q2, "Q2Game.kpf"));
    CHECK(!Com_GameManagerAllowsPak(q2, "../pak0.pak"));

    CHECK(Com_GameManagerAllowsPak(q2re, "Q2Game.kpf"));
    CHECK(Com_GameManagerAllowsPak(q2re, "pak0.pak"));
    CHECK(!Com_GameManagerAllowsPak(q2re, "pak0.pk3"));

    CHECK(Com_GameManagerAllowsPak(gb, "pak0.pk3"));
    CHECK(Com_GameManagerAllowsPak(gb, "pak0.pak"));
    CHECK(!Com_GameManagerAllowsPak(gb, "Q2Game.kpf"));

    CHECK(Com_GameManagerAllowsPak(aqtion, "pak0.pak"));
    CHECK(Com_GameManagerAllowsPak(aqtion, "aq2rtx.pkz"));
    CHECK(!Com_GameManagerAllowsPak(aqtion, "pak0.pk3"));
    CHECK(!Com_GameManagerAllowsPak(aqtion, "Q2Game.kpf"));

    CHECK(Com_GameManagerAllowsPak(dday, "pak0.pak"));
    CHECK(Com_GameManagerAllowsPak(dday, "dday.pkz"));
    CHECK(!Com_GameManagerAllowsPak(dday, "pak0.pk3"));
    CHECK(!Com_GameManagerAllowsPak(dday, "Q2Game.kpf"));

    CHECK(Com_GameManagerAllowsPak(pb2, "pak0.pak"));
    CHECK(Com_GameManagerAllowsPak(pb2, "pball.pkz"));
    CHECK(!Com_GameManagerAllowsPak(pb2, "pak0.pk3"));
    CHECK(!Com_GameManagerAllowsPak(pb2, "Q2Game.kpf"));

    CHECK(Com_GameManagerNativeModuleFilename(ufoai, "x86", ".dll", 0, name, sizeof(name)));
    CHECK(std::strcmp(name, "game.dll") == 0);
    CHECK(Com_GameManagerNativeModuleFilename(ufoai, "x86_64", ".dll", 0, name, sizeof(name)));
    CHECK(std::strcmp(name, "game_x64.dll") == 0);
    CHECK(Com_GameManagerNativeModuleFilename(ufoai, "x86_64", ".dll", 2, name, sizeof(name)));
    CHECK(std::strcmp(name, "game.dll") == 0);
    CHECK(Com_GameManagerNativeModuleFilename(ufoai, "x86_64", ".so", 0, name, sizeof(name)));
    CHECK(std::strcmp(name, "game.so") == 0);
    CHECK(Com_GameManagerSupportsRetailNativeModule(ufoai, "x86", ".dll"));
    CHECK(!Com_GameManagerSupportsRetailNativeModule(ufoai, "x86_64", ".dll"));
    CHECK(Com_GameManagerSupportsRetailNativeModule(ufoai, "x86_64", ".so"));
    CHECK(Com_GameManagerAllowsPak(ufoai, "0ufos.pk3"));
    CHECK(!Com_GameManagerAllowsPak(ufoai, "pak0.pak"));
    CHECK(!Com_GameManagerAllowsPak(ufoai, "Q2Game.kpf"));
    CHECK(Com_GameProfileAllowsProtocol(ufoai, 18));
    CHECK(!Com_GameProfileAllowsProtocol(ufoai, 34));
    CHECK(!Com_GameProfileAllowsProtocol(q2, 18));

    // KMQuake2 archive precedence: pak0.pak < pak0.pk3 < pak1.pk3 < custom.pak < pak3_deck.pk3
    CHECK(Com_GameManagerComparePaks(tfol, "pak0.pak", "pak0.pk3") < 0);
    CHECK(Com_GameManagerComparePaks(tfol, "pak0.pk3", "pak1.pk3") < 0);
    CHECK(Com_GameManagerComparePaks(tfol, "pak1.pk3", "pak10.pk3") < 0);
    CHECK(Com_GameManagerComparePaks(tfol, "pak10.pk3", "custom.pak") < 0);
    CHECK(Com_GameManagerComparePaks(tfol, "custom.pak", "pak3_deck.pk3") < 0);

    // Protocol admission — strict cross-profile isolation
    CHECK(Com_GameProfileAllowsProtocol(q2, 26));
    CHECK(Com_GameProfileAllowsProtocol(q2, 34));
    CHECK(Com_GameProfileAllowsProtocol(q2, 35));
    CHECK(Com_GameProfileAllowsProtocol(q2, 36));
    CHECK(Com_GameProfileAllowsProtocol(q2, 3436));
    CHECK(!Com_GameProfileAllowsProtocol(q2, 1038));
    CHECK(!Com_GameProfileAllowsProtocol(q2, 2022));
    CHECK(!Com_GameProfileAllowsProtocol(q2, 2023));

    const fntech2_game_profile_t *q2_demo = Com_FindGameProfile("q2-demo");
    const fntech2_game_profile_t *q2_test = Com_FindGameProfile("q2-test");
    CHECK(!Com_GameProfileAllowsProtocol(q2, 25));
    CHECK(!Com_GameProfileAllowsProtocol(q2_demo, 25));
    CHECK(Com_GameProfileAllowsProtocol(q2_demo, 26));
    CHECK(Com_GameProfileAllowsProtocol(q2_demo, 31));
    CHECK(Com_GameProfileAllowsProtocol(q2_demo, 34));
    CHECK(!Com_GameProfileAllowsProtocol(q2_demo, 1038));
    CHECK(!Com_GameProfileAllowsProtocol(q2_demo, 2023));
    CHECK(Com_GameProfileAllowsProtocol(q2_test, 25));
    CHECK(Com_GameProfileAllowsProtocol(q2_test, 26));
    CHECK(Com_GameProfileAllowsProtocol(q2_test, 34));
    CHECK(q2_test->preferred_protocol == 34);
    CHECK(!Com_GameProfileAllowsProtocol(q2_test, 1038));
    CHECK(!Com_GameProfileAllowsProtocol(q2_test, 2023));

    CHECK(Com_GameProfileAllowsProtocol(q2re, 1038));
    CHECK(Com_GameProfileAllowsProtocol(q2re, 2022));
    CHECK(Com_GameProfileAllowsProtocol(q2re, 2023));
    CHECK(!Com_GameProfileAllowsProtocol(q2re, 25));
    CHECK(!Com_GameProfileAllowsProtocol(q2re, 26));
    CHECK(!Com_GameProfileAllowsProtocol(q2re, 34));
    CHECK(!Com_GameProfileAllowsProtocol(q2re, 36));

    CHECK(Com_GameProfileAllowsProtocol(gb, 1038));
    CHECK(Com_GameProfileAllowsProtocol(gb, 35));
    CHECK(!Com_GameProfileAllowsProtocol(gb, 2023));
    CHECK(Com_GameProfileAllowsProtocol(tfol, 57));
    CHECK(Com_GameProfileAllowsProtocol(tfol, 1038));
    CHECK(!Com_GameProfileAllowsProtocol(tfol, 2023));

    CHECK(aqtion->preferred_protocol == 36);
    CHECK(Com_GameProfileAllowsProtocol(aqtion, 26));
    CHECK(Com_GameProfileAllowsProtocol(aqtion, 34));
    CHECK(Com_GameProfileAllowsProtocol(aqtion, 35));
    CHECK(Com_GameProfileAllowsProtocol(aqtion, 36));
    CHECK(Com_GameProfileAllowsProtocol(aqtion, 37));
    CHECK(Com_GameProfileAllowsProtocol(aqtion, 3436));
    CHECK(!Com_GameProfileAllowsProtocol(aqtion, 25));
    CHECK(!Com_GameProfileAllowsProtocol(aqtion, 57));
    CHECK(!Com_GameProfileAllowsProtocol(aqtion, 1038));
    CHECK(!Com_GameProfileAllowsProtocol(aqtion, 2022));
    CHECK(!Com_GameProfileAllowsProtocol(aqtion, 2023));

    CHECK(dday->preferred_protocol == 36);
    CHECK(Com_GameProfileAllowsProtocol(dday, 26));
    CHECK(Com_GameProfileAllowsProtocol(dday, 34));
    CHECK(Com_GameProfileAllowsProtocol(dday, 35));
    CHECK(Com_GameProfileAllowsProtocol(dday, 36));
    CHECK(Com_GameProfileAllowsProtocol(dday, 37));
    CHECK(Com_GameProfileAllowsProtocol(dday, 3436));
    CHECK(!Com_GameProfileAllowsProtocol(dday, 25));
    CHECK(!Com_GameProfileAllowsProtocol(dday, 57));
    CHECK(!Com_GameProfileAllowsProtocol(dday, 1038));
    CHECK(!Com_GameProfileAllowsProtocol(dday, 2022));
    CHECK(!Com_GameProfileAllowsProtocol(dday, 2023));

    CHECK(pb2->preferred_protocol == 34);
    CHECK(Com_GameProfileAllowsProtocol(pb2, 26));
    CHECK(Com_GameProfileAllowsProtocol(pb2, 34));
    CHECK(Com_GameProfileAllowsProtocol(pb2, 35));
    CHECK(Com_GameProfileAllowsProtocol(pb2, 36));
    CHECK(!Com_GameProfileAllowsProtocol(pb2, 25));
    CHECK(!Com_GameProfileAllowsProtocol(pb2, 57));
    CHECK(!Com_GameProfileAllowsProtocol(pb2, 1038));
    CHECK(!Com_GameProfileAllowsProtocol(pb2, 2022));
    CHECK(!Com_GameProfileAllowsProtocol(pb2, 2023));

    CHECK(kp->preferred_protocol == 31);
    CHECK(Com_GameProfileAllowsProtocol(kp, 31));
    CHECK(Com_GameProfileAllowsProtocol(kp, 32));
    CHECK(!Com_GameProfileAllowsProtocol(kp, 26));
    CHECK(!Com_GameProfileAllowsProtocol(kp, 34));
    CHECK(!Com_GameProfileAllowsProtocol(kp, 35));
    CHECK(!Com_GameProfileAllowsProtocol(kp, 36));
    CHECK(!Com_GameProfileAllowsProtocol(kp, 1038));
    CHECK(!Com_GameProfileAllowsProtocol(kp, 2023));

    const fntech2_game_profile_t *sin_p = Com_FindGameProfile("sin");
    CHECK(sin_p != nullptr);
    CHECK(sin_p->preferred_protocol == 1038);
    CHECK(Com_GameProfileAllowsProtocol(sin_p, 41));
    CHECK(Com_GameProfileAllowsProtocol(sin_p, 1038));
    CHECK(Com_GameProfileAllowsProtocol(sin_p, 3436));
    CHECK(!Com_GameProfileAllowsProtocol(sin_p, 25));
    CHECK(!Com_GameProfileAllowsProtocol(sin_p, 34));
    CHECK(!Com_GameProfileAllowsProtocol(sin_p, 2023));
    return 0;
}

int test_marker_probing_and_detection()
{
    const stdfs::path tmp_root = stdfs::temp_directory_path() / "fntech2_profile_probe_tests";
    std::error_code ec;
    stdfs::remove_all(tmp_root, ec);

    // 1. Classic Quake II retail
    const stdfs::path dir_q2 = tmp_root / "q2";
    CHECK(WritePakFile(dir_q2 / "baseq2" / "pak0.pak", {
        { "default.cfg", "bind w +forward\n" },
        { "maps/base1.bsp", "IBSP" },
        { "maps/boss1.bsp", "IBSP" },
    }));
    CHECK(Com_ProbeGameProfileMarkers(dir_q2.u8string().c_str()) == FNTECH2_MARKER_Q2);

    // 2. Quake II Demo (both 3.05..3.12 without q2dm1 and 3.14..3.20 with q2dm1)
    const stdfs::path dir_demo = tmp_root / "q2demo";
    CHECK(WritePakFile(dir_demo / "baseq2" / "pak0.pak", {
        { "default.cfg", "bind w +forward\n" },
        { "maps/base1.bsp", "IBSP" },
        { "maps/base2.bsp", "IBSP" },
    }));
    CHECK(Com_ProbeGameProfileMarkers(dir_demo.u8string().c_str()) == FNTECH2_MARKER_Q2_DEMO);

    const stdfs::path dir_demo_320 = tmp_root / "q2demo320";
    CHECK(WritePakFile(dir_demo_320 / "baseq2" / "pak0.pak", {
        { "default.cfg", "bind w +forward\n" },
        { "maps/base1.bsp", "IBSP" },
        { "maps/base2.bsp", "IBSP" },
        { "maps/base3.bsp", "IBSP" },
        { "maps/q2dm1.bsp", "IBSP" },
    }));
    CHECK(Com_ProbeGameProfileMarkers(dir_demo_320.u8string().c_str()) == FNTECH2_MARKER_Q2_DEMO);

    // 3. Quake II Test
    const stdfs::path dir_test = tmp_root / "q2test";
    CHECK(WritePakFile(dir_test / "baseq2" / "pak0.pak", {
        { "default.cfg", "bind w +forward\n" },
        { "maps/demo1.bsp", "IBSP" },
        { "maps/demo2.bsp", "IBSP" },
        { "maps/demo3.bsp", "IBSP" },
    }));
    CHECK(Com_ProbeGameProfileMarkers(dir_test.u8string().c_str()) == FNTECH2_MARKER_Q2_TEST);

    // 4. Quake II Rerelease
    const stdfs::path dir_q2re = tmp_root / "q2re";
    CHECK(WritePakFile(dir_q2re / "baseq2" / "pak0.pak", {
        { "default.cfg", "bind w +forward\n" },
        { "maps/base1.bsp", "IBSP" },
        { "maps/boss1.bsp", "IBSP" },
    }));
    CHECK(WriteZipFile(dir_q2re / "Q2Game.kpf", {
        { "localization/loc_english.txt", "hello" },
        { "progs/default.shader", "shader" },
    }));
    CHECK(Com_ProbeGameProfileMarkers(dir_q2re.u8string().c_str()) == FNTECH2_MARKER_Q2RE);

    // 5. Gravity Bone
    const stdfs::path dir_gb = tmp_root / "gravitybone";
    CHECK(WriteZipFile(dir_gb / "baseq2" / "pak0.pk3", {
        { "default.cfg", "alias newgame \"map parlo1\"\n" },
        { "maps/parlo1.bsp", "IBSP" },
        { "maps/hof1.bsp", "IBSP" },
        { "pics/hint_title.tga", "TGA" },
        { "pics/viewfinder.tga", "TGA" },
    }));
    CHECK(Com_ProbeGameProfileMarkers(dir_gb.u8string().c_str()) == FNTECH2_MARKER_GRAVITYBONE);

    // 6. Thirty Flights of Loving (even though it ALSO bundles parlo1/hof1!)
    const stdfs::path dir_tfol = tmp_root / "tfol";
    CHECK(WriteZipFile(dir_tfol / "baseq2" / "pak0.pk3", {
        { "default.cfg", "alias gravitybonegame \"map parlo1\"\n" },
        { "maps/parlo1.bsp", "IBSP" },
        { "maps/hof1.bsp", "IBSP" },
        { "pics/hint_title.tga", "TGA" },
        { "music/barsong.ogg", "OggS" },
        { "pics/title.tga", "TGA" },
        { "pics/copyright.tga", "TGA" },
    }));
    CHECK(Com_ProbeGameProfileMarkers(dir_tfol.u8string().c_str()) == FNTECH2_MARKER_TFOL);

    // 6b. Standard KMQuake2-only install (no retail pak0.pak) detects as kmq2;
    //     dual classic Q2 + KMQuake2 install preserves classic Q2 auto-detection.
    const stdfs::path dir_kmq2_only = tmp_root / "kmq2_only";
    CHECK(WriteZipFile(dir_kmq2_only / "baseq2" / "kmquake2.pk3", {
        { "scripts/dm.arena", "{ map \"q2dm1\" longname \"The Edge\" }\n" },
    }));
    CHECK(Com_ProbeGameProfileMarkers(dir_kmq2_only.u8string().c_str()) == FNTECH2_MARKER_KMQ2);
    {
        fntech2_detection_inputs_t k_in = {};
        k_in.requested_profile = "auto";
        std::string ks = dir_kmq2_only.u8string();
        k_in.base_path = ks.c_str();
        const fntech2_detection_result_t kr = Com_DetectGameProfile(&k_in);
        CHECK(kr.status == FNTECH2_DETECTION_OK);
        CHECK(kr.profile != nullptr && kr.profile->id == FNTECH2_PROFILE_KMQ2);
    }

    const stdfs::path dir_q2_plus_kmq2 = tmp_root / "q2_plus_kmq2";
    CHECK(WritePakFile(dir_q2_plus_kmq2 / "baseq2" / "pak0.pak", {
        { "default.cfg", "bind w +forward\n" },
        { "maps/base1.bsp", "IBSP" },
        { "maps/boss1.bsp", "IBSP" },
    }));
    CHECK(WriteZipFile(dir_q2_plus_kmq2 / "baseq2" / "kmquake2.pk3", {
        { "scripts/dm.arena", "{ map \"q2dm1\" }\n" },
    }));
    CHECK(Com_ProbeGameProfileMarkers(dir_q2_plus_kmq2.u8string().c_str()) == FNTECH2_MARKER_Q2);
    {
        fntech2_detection_inputs_t k_in = {};
        k_in.requested_profile = "auto";
        std::string ks = dir_q2_plus_kmq2.u8string();
        k_in.base_path = ks.c_str();
        const fntech2_detection_result_t kr = Com_DetectGameProfile(&k_in);
        CHECK(kr.status == FNTECH2_DETECTION_OK);
        CHECK(kr.profile != nullptr && kr.profile->id == FNTECH2_PROFILE_Q2);

        k_in.requested_profile = "kmq2";
        const fntech2_detection_result_t kr2 = Com_DetectGameProfile(&k_in);
        CHECK(kr2.status == FNTECH2_DETECTION_OK);
        CHECK(kr2.profile != nullptr && kr2.profile->id == FNTECH2_PROFILE_KMQ2);
    }

    // 7. Mixed directory (Q2 + Gravity Bone) must report BOTH markers -> AMBIGUOUS
    const stdfs::path dir_mixed = tmp_root / "mixed";
    CHECK(WritePakFile(dir_mixed / "baseq2" / "pak0.pak", {
        { "default.cfg", "x" },
        { "maps/base1.bsp", "IBSP" },
        { "maps/boss1.bsp", "IBSP" },
    }));
    CHECK(WriteZipFile(dir_mixed / "baseq2" / "pak0.pk3", {
        { "default.cfg", "x" },
        { "maps/parlo1.bsp", "IBSP" },
        { "maps/hof1.bsp", "IBSP" },
        { "pics/hint_title.tga", "TGA" },
    }));
    const unsigned mixed_markers = Com_ProbeGameProfileMarkers(dir_mixed.u8string().c_str());
    CHECK(mixed_markers == (FNTECH2_MARKER_Q2 | FNTECH2_MARKER_GRAVITYBONE));

    fntech2_detection_inputs_t det_in = {};
    det_in.requested_profile = "auto";
    std::string mixed_str = dir_mixed.u8string();
    det_in.base_path = mixed_str.c_str();
    const fntech2_detection_result_t det_mixed = Com_DetectGameProfile(&det_in);
    CHECK(det_mixed.status == FNTECH2_DETECTION_AMBIGUOUS);
    CHECK(det_mixed.profile == nullptr);

    // 8. Corrupted / unrecognized pak0.pk3
    const stdfs::path dir_bad = tmp_root / "corrupt";
    stdfs::create_directories(dir_bad / "baseq2", ec);
    {
        std::ofstream bad(dir_bad / "baseq2" / "pak0.pk3", std::ios::binary);
        bad << "not a zip archive at all";
    }
    CHECK(Com_ProbeGameProfileMarkers(dir_bad.u8string().c_str()) == FNTECH2_MARKER_UNRECOGNIZED_PAK);
    std::string bad_str = dir_bad.u8string();
    det_in.base_path = bad_str.c_str();
    const fntech2_detection_result_t det_bad = Com_DetectGameProfile(&det_in);
    CHECK(det_bad.status == FNTECH2_DETECTION_UNRECOGNIZED_PAK);

    // 8b. Corrupted pak0.pak and corrupted Q2Game.kpf
    const stdfs::path dir_bad_pak = tmp_root / "corrupt_pak";
    stdfs::create_directories(dir_bad_pak / "baseq2", ec);
    {
        std::ofstream bad(dir_bad_pak / "baseq2" / "pak0.pak", std::ios::binary);
        bad << "PACK" << std::string(16, '\xFF');
    }
    CHECK(Com_ProbeGameProfileMarkers(dir_bad_pak.u8string().c_str()) == FNTECH2_MARKER_UNRECOGNIZED_PAK);

    const stdfs::path dir_bad_kpf = tmp_root / "corrupt_kpf";
    CHECK(WritePakFile(dir_bad_kpf / "baseq2" / "pak0.pak", {
        { "default.cfg", "bind w +forward\n" },
        { "maps/base1.bsp", "IBSP" },
        { "maps/boss1.bsp", "IBSP" },
    }));
    {
        std::ofstream bad(dir_bad_kpf / "Q2Game.kpf", std::ios::binary);
        bad << "corrupt zip header";
    }
    const unsigned bad_kpf_markers = Com_ProbeGameProfileMarkers(dir_bad_kpf.u8string().c_str());
    CHECK((bad_kpf_markers & FNTECH2_MARKER_UNRECOGNIZED_PAK) != 0u);
    std::string bad_kpf_str = dir_bad_kpf.u8string();
    det_in.base_path = bad_kpf_str.c_str();
    CHECK(Com_DetectGameProfile(&det_in).status == FNTECH2_DETECTION_AMBIGUOUS);

    // 9. Clean auto-detection of Gravity Bone via base_path
    std::string gb_str = dir_gb.u8string();
    det_in.base_path = gb_str.c_str();
    const fntech2_detection_result_t det_gb = Com_DetectGameProfile(&det_in);
    CHECK(det_gb.status == FNTECH2_DETECTION_OK);
    CHECK(det_gb.evidence == FNTECH2_EVIDENCE_BASE_PATH);
    CHECK(det_gb.profile != nullptr && det_gb.profile->id == FNTECH2_PROFILE_GRAVITYBONE);

    // 10. Standalone AQtion via action/pak0.pak
    const stdfs::path dir_aqtion = tmp_root / "aqtion_pak";
    CHECK(WritePakFile(dir_aqtion / "action" / "pak0.pak", {
        { "action.ini", "[team1]\n" },
        { "models/weapons/v_mp5/tris.md2", "IDP2" },
    }));
    CHECK(Com_ProbeGameProfileMarkers(dir_aqtion.u8string().c_str()) == FNTECH2_MARKER_AQTION);
    std::string aqtion_str = dir_aqtion.u8string();
    det_in.base_path = aqtion_str.c_str();
    const fntech2_detection_result_t det_aq = Com_DetectGameProfile(&det_in);
    CHECK(det_aq.status == FNTECH2_DETECTION_OK);
    CHECK(det_aq.evidence == FNTECH2_EVIDENCE_BASE_PATH);
    CHECK(det_aq.profile != nullptr && det_aq.profile->id == FNTECH2_PROFILE_AQTION);

    // 11. Standalone AQtion via loose AQ2-TNG config/action.ini (no baseq2/)
    const stdfs::path dir_aqtion_loose = tmp_root / "aqtion_loose";
    stdfs::create_directories(dir_aqtion_loose / "action" / "config", ec);
    {
        std::ofstream ini(dir_aqtion_loose / "action" / "config" / "action.ini", std::ios::binary);
        ini << "[team1]\n";
    }
    CHECK(Com_ProbeGameProfileMarkers(dir_aqtion_loose.u8string().c_str()) == FNTECH2_MARKER_AQTION);

    // 12. Classic Quake II retail + action/ mod folder must remain q2 (not ambiguous)
    const stdfs::path dir_q2_with_aq2_mod = tmp_root / "q2_with_aq2_mod";
    CHECK(WritePakFile(dir_q2_with_aq2_mod / "baseq2" / "pak0.pak", {
        { "default.cfg", "bind w +forward\n" },
        { "maps/base1.bsp", "IBSP" },
        { "maps/boss1.bsp", "IBSP" },
    }));
    CHECK(WritePakFile(dir_q2_with_aq2_mod / "action" / "pak0.pak", {
        { "models/weapons/v_mp5/tris.md2", "IDP2" },
    }));
    CHECK(Com_ProbeGameProfileMarkers(dir_q2_with_aq2_mod.u8string().c_str()) == FNTECH2_MARKER_Q2);

    // 13. Corrupt standalone action/pak0.pak must be flagged unrecognized
    const stdfs::path dir_bad_aq = tmp_root / "aqtion_bad_pak";
    stdfs::create_directories(dir_bad_aq / "action", ec);
    {
        std::ofstream bad(dir_bad_aq / "action" / "pak0.pak", std::ios::binary);
        bad << "corrupt";
    }
    CHECK(Com_ProbeGameProfileMarkers(dir_bad_aq.u8string().c_str()) == FNTECH2_MARKER_UNRECOGNIZED_PAK);

    // 14. Standalone D-Day: Normandy via dday/pak0.pak
    const stdfs::path dir_dday_pak = tmp_root / "dday_pak";
    CHECK(WritePakFile(dir_dday_pak / "dday" / "pak0.pak", {
        { "maps/dday1.bsp", "IBSP" },
        { "pics/a_m1.pcx", "PCX" },
    }));
    CHECK(Com_ProbeGameProfileMarkers(dir_dday_pak.u8string().c_str()) == FNTECH2_MARKER_DDAY);
    std::string dday_str = dir_dday_pak.u8string();
    det_in.base_path = dday_str.c_str();
    const fntech2_detection_result_t det_dday = Com_DetectGameProfile(&det_in);
    CHECK(det_dday.status == FNTECH2_DETECTION_OK);
    CHECK(det_dday.evidence == FNTECH2_EVIDENCE_BASE_PATH);
    CHECK(det_dday.profile != nullptr && det_dday.profile->id == FNTECH2_PROFILE_DDAY);

    // 15. Standalone D-Day: Normandy via loose dday/ents/dday1.ent (no baseq2/)
    const stdfs::path dir_dday_loose = tmp_root / "dday_loose";
    stdfs::create_directories(dir_dday_loose / "dday" / "ents", ec);
    {
        std::ofstream ent(dir_dday_loose / "dday" / "ents" / "dday1.ent", std::ios::binary);
        ent << "{\n\"classname\" \"worldspawn\"\n}\n";
    }
    CHECK(Com_ProbeGameProfileMarkers(dir_dday_loose.u8string().c_str()) == FNTECH2_MARKER_DDAY);

    // 16. Classic Quake II retail + dday/ mod folder must remain q2 (not ambiguous)
    const stdfs::path dir_q2_with_dday_mod = tmp_root / "q2_with_dday_mod";
    CHECK(WritePakFile(dir_q2_with_dday_mod / "baseq2" / "pak0.pak", {
        { "default.cfg", "bind w +forward\n" },
        { "maps/base1.bsp", "IBSP" },
        { "maps/boss1.bsp", "IBSP" },
    }));
    CHECK(WritePakFile(dir_q2_with_dday_mod / "dday" / "pak0.pak", {
        { "maps/dday1.bsp", "IBSP" },
    }));
    CHECK(Com_ProbeGameProfileMarkers(dir_q2_with_dday_mod.u8string().c_str()) == FNTECH2_MARKER_Q2);

    // 17. Mixed standalone action/ + dday/ (no baseq2/) must report BOTH -> AMBIGUOUS
    const stdfs::path dir_aq_dday = tmp_root / "aq_and_dday";
    CHECK(WritePakFile(dir_aq_dday / "action" / "pak0.pak", {
        { "action.ini", "[team1]\n" },
    }));
    CHECK(WritePakFile(dir_aq_dday / "dday" / "pak0.pak", {
        { "maps/dday1.bsp", "IBSP" },
    }));
    CHECK(Com_ProbeGameProfileMarkers(dir_aq_dday.u8string().c_str()) ==
          (FNTECH2_MARKER_AQTION | FNTECH2_MARKER_DDAY));

    // 18. Corrupt standalone dday/pak0.pak must be flagged unrecognized
    const stdfs::path dir_bad_dday = tmp_root / "dday_bad_pak";
    stdfs::create_directories(dir_bad_dday / "dday", ec);
    {
        std::ofstream bad(dir_bad_dday / "dday" / "pak0.pak", std::ios::binary);
        bad << "corrupt";
    }
    CHECK(Com_ProbeGameProfileMarkers(dir_bad_dday.u8string().c_str()) == FNTECH2_MARKER_UNRECOGNIZED_PAK);

    // 19. Standalone Paintball 2 via loose pball/ layout (matching official Build 48 + empty baseq2/)
    const stdfs::path dir_pb2_loose = tmp_root / "pb2_loose";
    stdfs::create_directories(dir_pb2_loose / "baseq2", ec);
    stdfs::create_directories(dir_pb2_loose / "pball" / "maps", ec);
    {
        std::ofstream gs(dir_pb2_loose / "baseq2" / "gamespy.txt", std::ios::binary);
        gs << "gamespy\n";
        std::ofstream bsp(dir_pb2_loose / "pball" / "maps" / "pb2dm1.bsp", std::ios::binary);
        bsp << "IBSP";
    }
    CHECK(Com_ProbeGameProfileMarkers(dir_pb2_loose.u8string().c_str()) == FNTECH2_MARKER_PAINTBALL2);
    std::string pb2_str = dir_pb2_loose.u8string();
    det_in.base_path = pb2_str.c_str();
    const fntech2_detection_result_t det_pb2 = Com_DetectGameProfile(&det_in);
    CHECK(det_pb2.status == FNTECH2_DETECTION_OK);
    CHECK(det_pb2.evidence == FNTECH2_EVIDENCE_BASE_PATH);
    CHECK(det_pb2.profile != nullptr && det_pb2.profile->id == FNTECH2_PROFILE_PAINTBALL2);

    // 20. Standalone Paintball 2 via pball/pak0.pak
    const stdfs::path dir_pb2_pak = tmp_root / "pb2_pak";
    CHECK(WritePakFile(dir_pb2_pak / "pball" / "pak0.pak", {
        { "maps/arenaball.bsp", "IBSP" },
        { "pics/mask_r.tga", "TGA" },
    }));
    CHECK(Com_ProbeGameProfileMarkers(dir_pb2_pak.u8string().c_str()) == FNTECH2_MARKER_PAINTBALL2);

    // 21. Standalone Anachronox via anoxdata/MAPS.dat (ADAT v9)
    const stdfs::path dir_anox = tmp_root / "anachronox_inst";
    CHECK(WriteAdatFile(dir_anox / "anoxdata" / "MAPS.dat", {
        { "demo_whitendon.bsp", "IBSP" },
        { "demo_levant.bsp", "IBSP" },
    }));
    CHECK(Com_ProbeGameProfileMarkers(dir_anox.u8string().c_str()) == FNTECH2_MARKER_ANACHRONOX);
    std::string anox_str = dir_anox.u8string();
    det_in.base_path = anox_str.c_str();
    const fntech2_detection_result_t det_anox = Com_DetectGameProfile(&det_in);
    CHECK(det_anox.status == FNTECH2_DETECTION_OK);
    CHECK(det_anox.evidence == FNTECH2_EVIDENCE_BASE_PATH);
    CHECK(det_anox.profile != nullptr && det_anox.profile->id == FNTECH2_PROFILE_ANACHRONOX);

    // 22. Mixed anoxdata/ + baseq2/ must report BOTH markers -> AMBIGUOUS
    const stdfs::path dir_anox_q2 = tmp_root / "anox_plus_q2";
    CHECK(WriteAdatFile(dir_anox_q2 / "anoxdata" / "MAPS.dat", {
        { "demo_whitendon.bsp", "IBSP" },
    }));
    CHECK(WritePakFile(dir_anox_q2 / "baseq2" / "pak0.pak", {
        { "default.cfg", "bind w +forward\n" },
        { "maps/base1.bsp", "IBSP" },
        { "maps/boss1.bsp", "IBSP" },
    }));
    CHECK(Com_ProbeGameProfileMarkers(dir_anox_q2.u8string().c_str()) ==
          (FNTECH2_MARKER_ANACHRONOX | FNTECH2_MARKER_Q2));

    // 23. Corrupt anoxdata/MAPS.dat must be flagged unrecognized
    const stdfs::path dir_bad_anox = tmp_root / "anox_bad_dat";
    stdfs::create_directories(dir_bad_anox / "anoxdata", ec);
    {
        std::ofstream bad(dir_bad_anox / "anoxdata" / "MAPS.dat", std::ios::binary);
        bad << "not_an_adat_archive";
    }
    CHECK(Com_ProbeGameProfileMarkers(dir_bad_anox.u8string().c_str()) == FNTECH2_MARKER_UNRECOGNIZED_PAK);

    // 21. Classic Quake II retail + pball/ mod folder must remain q2 (not ambiguous)
    const stdfs::path dir_q2_with_pb2_mod = tmp_root / "q2_with_pb2_mod";
    CHECK(WritePakFile(dir_q2_with_pb2_mod / "baseq2" / "pak0.pak", {
        { "default.cfg", "bind w +forward\n" },
        { "maps/base1.bsp", "IBSP" },
        { "maps/boss1.bsp", "IBSP" },
    }));
    stdfs::create_directories(dir_q2_with_pb2_mod / "pball" / "maps", ec);
    {
        std::ofstream bsp(dir_q2_with_pb2_mod / "pball" / "maps" / "pb2dm1.bsp", std::ios::binary);
        bsp << "IBSP";
    }
    CHECK(Com_ProbeGameProfileMarkers(dir_q2_with_pb2_mod.u8string().c_str()) == FNTECH2_MARKER_Q2);

    // 22. Mixed standalone dday/ + pball/ (no baseq2/) must report BOTH -> AMBIGUOUS
    const stdfs::path dir_dday_pb2 = tmp_root / "dday_and_pb2";
    CHECK(WritePakFile(dir_dday_pb2 / "dday" / "pak0.pak", {
        { "maps/dday1.bsp", "IBSP" },
    }));
    stdfs::create_directories(dir_dday_pb2 / "pball" / "pics", ec);
    {
        std::ofstream pic(dir_dday_pb2 / "pball" / "pics" / "mask_r.tga", std::ios::binary);
        pic << "TGA";
    }
    CHECK(Com_ProbeGameProfileMarkers(dir_dday_pb2.u8string().c_str()) ==
          (FNTECH2_MARKER_DDAY | FNTECH2_MARKER_PAINTBALL2));

    // 23. Retail Quake 1 via id1/pak0.pak (with gfx.wad + progs.dat)
    const stdfs::path dir_q1_pak = tmp_root / "q1_pak";
    CHECK(WritePakFile(dir_q1_pak / "id1" / "pak0.pak", {
        { "gfx.wad", "WAD2" },
        { "gfx/palette.lmp", "PAL" },
        { "progs.dat", "QC" },
        { "maps/start.bsp", "BSP" },
    }));
    CHECK(Com_ProbeGameProfileMarkers(dir_q1_pak.u8string().c_str()) == FNTECH2_MARKER_Q1);
    std::string q1_str = dir_q1_pak.u8string();
    det_in.base_path = q1_str.c_str();
    const fntech2_detection_result_t det_q1 = Com_DetectGameProfile(&det_in);
    CHECK(det_q1.status == FNTECH2_DETECTION_OK);
    CHECK(det_q1.evidence == FNTECH2_EVIDENCE_BASE_PATH);
    CHECK(det_q1.profile != nullptr && det_q1.profile->id == FNTECH2_PROFILE_Q1);

    // 24. Unpacked Quake 1 via loose id1/gfx.wad + id1/progs.dat
    const stdfs::path dir_q1_loose = tmp_root / "q1_loose";
    stdfs::create_directories(dir_q1_loose / "id1" / "gfx", ec);
    {
        std::ofstream w(dir_q1_loose / "id1" / "gfx.wad", std::ios::binary);
        w << "WAD2";
        std::ofstream p(dir_q1_loose / "id1" / "progs.dat", std::ios::binary);
        p << "QC";
    }
    CHECK(Com_ProbeGameProfileMarkers(dir_q1_loose.u8string().c_str()) == FNTECH2_MARKER_Q1);

    // 24b. Quake 1 install with companion qw/ folder preserves Q1 auto-detection (no ambiguity),
    // while standalone qw/ without id1/ resolves cleanly to FNTECH2_PROFILE_QW.
    const stdfs::path dir_q1_with_qw = tmp_root / "q1_with_qw";
    CHECK(WritePakFile(dir_q1_with_qw / "id1" / "pak0.pak", {
        { "gfx.wad", "WAD2" },
        { "progs.dat", "QC" },
        { "maps/start.bsp", "BSP" },
    }));
    stdfs::create_directories(dir_q1_with_qw / "qw", ec);
    {
        std::ofstream qp(dir_q1_with_qw / "qw" / "qwprogs.dat", std::ios::binary);
        qp << "QWQC";
    }
    CHECK(Com_ProbeGameProfileMarkers(dir_q1_with_qw.u8string().c_str()) == FNTECH2_MARKER_Q1);

    const stdfs::path dir_qw_standalone = tmp_root / "qw_standalone";
    stdfs::create_directories(dir_qw_standalone / "qw", ec);
    {
        std::ofstream qp(dir_qw_standalone / "qw" / "qwprogs.dat", std::ios::binary);
        qp << "QWQC";
    }
    CHECK(Com_ProbeGameProfileMarkers(dir_qw_standalone.u8string().c_str()) == FNTECH2_MARKER_QW);
    std::string qw_standalone_str = dir_qw_standalone.u8string();
    det_in.base_path = qw_standalone_str.c_str();
    const fntech2_detection_result_t det_qw = Com_DetectGameProfile(&det_in);
    CHECK(det_qw.status == FNTECH2_DETECTION_OK);
    CHECK(det_qw.evidence == FNTECH2_EVIDENCE_BASE_PATH);
    CHECK(det_qw.profile != nullptr && det_qw.profile->id == FNTECH2_PROFILE_QW);

    // 24c. Hexen II install with companion hw/ folder preserves Hexen II auto-detection (no ambiguity),
    // while standalone hw/ without data1/ resolves cleanly to FNTECH2_PROFILE_HEXENWORLD.
    const stdfs::path dir_h2_with_hw = tmp_root / "h2_with_hw";
    CHECK(WritePakFile(dir_h2_with_hw / "data1" / "pak0.pak", {
        { "strings.txt", "Hexen II" },
        { "progs.dat", "H2QC" },
        { "maps/demo1.bsp", "BSP" },
    }));
    stdfs::create_directories(dir_h2_with_hw / "hw", ec);
    {
        std::ofstream hwp(dir_h2_with_hw / "hw" / "hwprogs.dat", std::ios::binary);
        hwp << "HWQC";
    }
    CHECK(Com_ProbeGameProfileMarkers(dir_h2_with_hw.u8string().c_str()) == FNTECH2_MARKER_HEXEN2);

    const stdfs::path dir_hw_standalone = tmp_root / "hw_standalone";
    stdfs::create_directories(dir_hw_standalone / "hw", ec);
    {
        std::ofstream hwp(dir_hw_standalone / "hw" / "hwprogs.dat", std::ios::binary);
        hwp << "HWQC";
    }
    CHECK(Com_ProbeGameProfileMarkers(dir_hw_standalone.u8string().c_str()) == FNTECH2_MARKER_HEXENWORLD);
    std::string hw_standalone_str = dir_hw_standalone.u8string();
    det_in.base_path = hw_standalone_str.c_str();
    const fntech2_detection_result_t det_hw = Com_DetectGameProfile(&det_in);
    CHECK(det_hw.status == FNTECH2_DETECTION_OK);
    CHECK(det_hw.evidence == FNTECH2_EVIDENCE_BASE_PATH);
    CHECK(det_hw.profile != nullptr && det_hw.profile->id == FNTECH2_PROFILE_HEXENWORLD);

    // 25. Mixed Quake 1 (id1/) + Quake II (baseq2/) -> AMBIGUOUS
    const stdfs::path dir_q1_q2 = tmp_root / "q1_and_q2";
    CHECK(WritePakFile(dir_q1_q2 / "id1" / "pak0.pak", {
        { "gfx.wad", "WAD2" },
        { "progs.dat", "QC" },
    }));
    CHECK(WritePakFile(dir_q1_q2 / "baseq2" / "pak0.pak", {
        { "default.cfg", "bind w +forward\n" },
        { "maps/base1.bsp", "IBSP" },
        { "maps/boss1.bsp", "IBSP" },
    }));
    CHECK(Com_ProbeGameProfileMarkers(dir_q1_q2.u8string().c_str()) ==
          (FNTECH2_MARKER_Q1 | FNTECH2_MARKER_Q2));

    // 26. Quake Rerelease (q1re) via QuakeEX.kpf + id1/pak0.pak
    const stdfs::path dir_q1re = tmp_root / "q1re_kpf";
    CHECK(WriteZipFile(dir_q1re / "QuakeEX.kpf", {
        { "localization/loc_english.txt", "$qc_hello = \"Hello\"\n" },
        { "gamecontrollerdb.txt", "# sdl\n" },
    }));
    CHECK(WritePakFile(dir_q1re / "id1" / "pak0.pak", {
        { "gfx.wad", "WAD2" },
        { "progs.dat", "QC" },
        { "maps/start.bsp", "BSP" },
    }));
    CHECK(Com_ProbeGameProfileMarkers(dir_q1re.u8string().c_str()) == FNTECH2_MARKER_Q1RE);
    std::string q1re_str = dir_q1re.u8string();
    det_in.base_path = q1re_str.c_str();
    const fntech2_detection_result_t det_q1re = Com_DetectGameProfile(&det_in);
    CHECK(det_q1re.status == FNTECH2_DETECTION_OK);
    CHECK(det_q1re.evidence == FNTECH2_EVIDENCE_BASE_PATH);
    CHECK(det_q1re.profile != nullptr && det_q1re.profile->id == FNTECH2_PROFILE_Q1RE);

    // 27. Corrupt QuakeEX.kpf + id1/pak0.pak flags UNRECOGNIZED_PAK alongside Q1
    const stdfs::path dir_q1re_bad = tmp_root / "q1re_bad_kpf";
    CHECK(WritePakFile(dir_q1re_bad / "id1" / "pak0.pak", {
        { "gfx.wad", "WAD2" },
        { "progs.dat", "QC" },
    }));
    {
        std::ofstream badkpf(dir_q1re_bad / "QuakeEX.kpf", std::ios::binary);
        badkpf << "NOT_A_ZIP";
    }
    CHECK((Com_ProbeGameProfileMarkers(dir_q1re_bad.u8string().c_str()) &
           FNTECH2_MARKER_UNRECOGNIZED_PAK) != 0u);

    // 28. Mixed q1re + q2re -> AMBIGUOUS
    const stdfs::path dir_q1re_q2re = tmp_root / "q1re_and_q2re";
    CHECK(WriteZipFile(dir_q1re_q2re / "QuakeEX.kpf", {
        { "localization/loc_english.txt", "$qc_hello = \"Hello\"\n" },
    }));
    CHECK(WritePakFile(dir_q1re_q2re / "id1" / "pak0.pak", {
        { "gfx.wad", "WAD2" },
        { "progs.dat", "QC" },
    }));
    CHECK(WriteZipFile(dir_q1re_q2re / "Q2Game.kpf", {
        { "localization/loc_english.txt", "ok" },
    }));
    CHECK(WritePakFile(dir_q1re_q2re / "baseq2" / "pak0.pak", {
        { "default.cfg", "bind w +forward\n" },
        { "maps/base1.bsp", "IBSP" },
    }));
    CHECK(Com_ProbeGameProfileMarkers(dir_q1re_q2re.u8string().c_str()) ==
          (FNTECH2_MARKER_Q1RE | FNTECH2_MARKER_Q2RE));

    // 29. Kingpin: Life of Crime via main/Pak0.pak
    const stdfs::path dir_kp_pak = tmp_root / "kingpin_pak";
    CHECK(WritePakFile(dir_kp_pak / "main" / "Pak0.pak", {
        { "maps/sr1.bsp", "IBSP" },
        { "pics/hud_0.tga", "TGA" },
        { "models/actors/thug/head.mdx", "IDPX" },
    }));
    CHECK(Com_ProbeGameProfileMarkers(dir_kp_pak.u8string().c_str()) == FNTECH2_MARKER_KINGPIN);
    std::string kp_str = dir_kp_pak.u8string();
    det_in.base_path = kp_str.c_str();
    const fntech2_detection_result_t det_kp = Com_DetectGameProfile(&det_in);
    CHECK(det_kp.status == FNTECH2_DETECTION_OK);
    CHECK(det_kp.evidence == FNTECH2_EVIDENCE_BASE_PATH);
    CHECK(det_kp.profile != nullptr && det_kp.profile->id == FNTECH2_PROFILE_KINGPIN);

    // 30. Kingpin via loose main/navdata/sr1.nav
    const stdfs::path dir_kp_loose = tmp_root / "kingpin_loose";
    stdfs::create_directories(dir_kp_loose / "main" / "navdata", ec);
    {
        std::ofstream nav(dir_kp_loose / "main" / "navdata" / "sr1.nav", std::ios::binary);
        nav << "NAV";
    }
    CHECK(Com_ProbeGameProfileMarkers(dir_kp_loose.u8string().c_str()) == FNTECH2_MARKER_KINGPIN);

    // 31. Mixed Kingpin (main/) + Quake II (baseq2/) -> AMBIGUOUS
    const stdfs::path dir_kp_q2 = tmp_root / "kingpin_and_q2";
    CHECK(WritePakFile(dir_kp_q2 / "main" / "Pak0.pak", {
        { "maps/sr1.bsp", "IBSP" },
    }));
    CHECK(WritePakFile(dir_kp_q2 / "baseq2" / "pak0.pak", {
        { "default.cfg", "bind w +forward\n" },
        { "maps/base1.bsp", "IBSP" },
        { "maps/boss1.bsp", "IBSP" },
    }));
    CHECK(Com_ProbeGameProfileMarkers(dir_kp_q2.u8string().c_str()) ==
          (FNTECH2_MARKER_KINGPIN | FNTECH2_MARKER_Q2));

    // 32. Corrupt main/pak0.pak flags UNRECOGNIZED_PAK
    const stdfs::path dir_kp_bad = tmp_root / "kingpin_bad";
    stdfs::create_directories(dir_kp_bad / "main", ec);
    {
        std::ofstream bad(dir_kp_bad / "main" / "pak0.pak", std::ios::binary);
        bad << "corrupt";
    }
    CHECK(Com_ProbeGameProfileMarkers(dir_kp_bad.u8string().c_str()) == FNTECH2_MARKER_UNRECOGNIZED_PAK);

    // 33. SiN via base/pak0.sin (SPAK)
    const stdfs::path dir_sin = tmp_root / "sin_spak";
    CHECK(WriteSpakFile(dir_sin / "base" / "pak0.sin", {
        { "maps/silo.bsp", "RBSP" },
        { "models/10mm.def", "SDEF" },
    }));
    CHECK(Com_ProbeGameProfileMarkers(dir_sin.u8string().c_str()) == FNTECH2_MARKER_SIN);
    std::string sin_str = dir_sin.u8string();
    det_in.base_path = sin_str.c_str();
    const fntech2_detection_result_t det_sin = Com_DetectGameProfile(&det_in);
    CHECK(det_sin.status == FNTECH2_DETECTION_OK);
    CHECK(det_sin.evidence == FNTECH2_EVIDENCE_BASE_PATH);
    CHECK(det_sin.profile != nullptr && det_sin.profile->id == FNTECH2_PROFILE_SIN);

    // 34. Retail Heretic II via base/Htic2-0.pak
    const stdfs::path dir_h2 = tmp_root / "heretic2_retail";
    CHECK(WritePakFile(dir_h2 / "base" / "Htic2-0.pak", {
        { "maps/ssdocks.bsp", "IBSP" },
        { "pics/misc/conchars.m32", "M32" },
    }));
    CHECK(Com_ProbeGameProfileMarkers(dir_h2.u8string().c_str()) == FNTECH2_MARKER_HERETIC2);
    std::string h2_str = dir_h2.u8string();
    det_in.base_path = h2_str.c_str();
    const fntech2_detection_result_t det_h2 = Com_DetectGameProfile(&det_in);
    CHECK(det_h2.status == FNTECH2_DETECTION_OK);
    CHECK(det_h2.evidence == FNTECH2_EVIDENCE_BASE_PATH);
    CHECK(det_h2.profile != nullptr && det_h2.profile->id == FNTECH2_PROFILE_HERETIC2);

    // 35. Mixed Heretic II (base/Htic2-0.pak) + Q2 (baseq2/pak0.pak) -> AMBIGUOUS
    const stdfs::path dir_h2_q2 = tmp_root / "h2_and_q2";
    CHECK(WritePakFile(dir_h2_q2 / "base" / "Htic2-0.pak", {
        { "maps/ssdocks.bsp", "IBSP" },
    }));
    CHECK(WritePakFile(dir_h2_q2 / "baseq2" / "pak0.pak", {
        { "default.cfg", "bind w +forward\n" },
        { "maps/base1.bsp", "IBSP" },
        { "maps/boss1.bsp", "IBSP" },
    }));
    CHECK(Com_ProbeGameProfileMarkers(dir_h2_q2.u8string().c_str()) ==
          (FNTECH2_MARKER_HERETIC2 | FNTECH2_MARKER_Q2));

    // 36. Daikatana via 72-byte data/pak1.pak + data/pak2.pak
    const stdfs::path dir_dk = tmp_root / "daikatana_pak";
    CHECK(WriteDkPakFile(dir_dk / "data" / "pak1.pak", {
        { "pics/dkchars.pcx", "PCX" },
        { "pics/colormap.bmp", "BMP" },
    }));
    CHECK(WriteDkPakFile(dir_dk / "data" / "pak2.pak", {
        { "maps/e1m1a.bsp", "IBSP" },
    }));
    CHECK(Com_ProbeGameProfileMarkers(dir_dk.u8string().c_str()) == FNTECH2_MARKER_DAIKATANA);
    std::string dk_str = dir_dk.u8string();
    det_in.base_path = dk_str.c_str();
    const fntech2_detection_result_t det_dk = Com_DetectGameProfile(&det_in);
    CHECK(det_dk.status == FNTECH2_DETECTION_OK);
    CHECK(det_dk.evidence == FNTECH2_EVIDENCE_BASE_PATH);
    CHECK(det_dk.profile != nullptr && det_dk.profile->id == FNTECH2_PROFILE_DAIKATANA);

    // 37. Mixed Daikatana (data/) + Quake II (baseq2/) -> AMBIGUOUS
    const stdfs::path dir_dk_q2 = tmp_root / "dk_and_q2";
    CHECK(WriteDkPakFile(dir_dk_q2 / "data" / "pak1.pak", {
        { "pics/dkchars.pcx", "PCX" },
    }));
    CHECK(WritePakFile(dir_dk_q2 / "baseq2" / "pak0.pak", {
        { "default.cfg", "bind w +forward\n" },
        { "maps/base1.bsp", "IBSP" },
        { "maps/boss1.bsp", "IBSP" },
    }));
    CHECK(Com_ProbeGameProfileMarkers(dir_dk_q2.u8string().c_str()) ==
          (FNTECH2_MARKER_DAIKATANA | FNTECH2_MARKER_Q2));

    // 38. UFO: Alien Invasion via base/0ufos.pk3
    const stdfs::path dir_ufo_pk3 = tmp_root / "ufoai_pk3";
    CHECK(WriteZipFile(dir_ufo_pk3 / "base" / "0ufos.pk3", {
        { "ufos/campaign.ufo", "campaign main {}\n" },
        { "ufos/weapons.ufo", "item assault {}\n" },
    }));
    CHECK(Com_ProbeGameProfileMarkers(dir_ufo_pk3.u8string().c_str()) == FNTECH2_MARKER_UFOAI);
    std::string ufo_str = dir_ufo_pk3.u8string();
    det_in.base_path = ufo_str.c_str();
    const fntech2_detection_result_t det_ufo = Com_DetectGameProfile(&det_in);
    CHECK(det_ufo.status == FNTECH2_DETECTION_OK);
    CHECK(det_ufo.evidence == FNTECH2_EVIDENCE_BASE_PATH);
    CHECK(det_ufo.profile != nullptr && det_ufo.profile->id == FNTECH2_PROFILE_UFOAI);

    // 39. UFO: Alien Invasion via loose base/ufos/campaign.ufo
    const stdfs::path dir_ufo_loose = tmp_root / "ufoai_loose";
    stdfs::create_directories(dir_ufo_loose / "base" / "ufos", ec);
    {
        std::ofstream cf(dir_ufo_loose / "base" / "ufos" / "campaign.ufo", std::ios::binary);
        cf << "campaign main {}\n";
    }
    CHECK(Com_ProbeGameProfileMarkers(dir_ufo_loose.u8string().c_str()) == FNTECH2_MARKER_UFOAI);

    // 40. Mixed UFO:AI (base/) + Q2 (baseq2/) -> AMBIGUOUS
    const stdfs::path dir_ufo_q2 = tmp_root / "ufoai_and_q2";
    CHECK(WriteZipFile(dir_ufo_q2 / "base" / "0ufos.pk3", {
        { "ufos/campaign.ufo", "campaign main {}\n" },
    }));
    CHECK(WritePakFile(dir_ufo_q2 / "baseq2" / "pak0.pak", {
        { "default.cfg", "bind w +forward\n" },
        { "maps/base1.bsp", "IBSP" },
        { "maps/boss1.bsp", "IBSP" },
    }));
    CHECK(Com_ProbeGameProfileMarkers(dir_ufo_q2.u8string().c_str()) ==
          (FNTECH2_MARKER_UFOAI | FNTECH2_MARKER_Q2));

    // 41. Mixed SiN (base/pak0.sin) + Heretic II (base/Htic2-0.pak) -> AMBIGUOUS
    const stdfs::path dir_sin_h2 = tmp_root / "sin_and_heretic2";
    CHECK(WriteSpakFile(dir_sin_h2 / "base" / "pak0.sin", {
        { "maps/silo.bsp", "RBSP" },
        { "models/10mm.def", "SDEF" },
    }));
    CHECK(WritePakFile(dir_sin_h2 / "base" / "Htic2-0.pak", {
        { "maps/ssdocks.bsp", "IBSP" },
        { "pics/misc/conchars.m32", "M32" },
    }));
    CHECK(Com_ProbeGameProfileMarkers(dir_sin_h2.u8string().c_str()) ==
          (FNTECH2_MARKER_SIN | FNTECH2_MARKER_HERETIC2));
    std::string sin_h2_str = dir_sin_h2.u8string();
    det_in.base_path = sin_h2_str.c_str();
    const fntech2_detection_result_t det_sin_h2 = Com_DetectGameProfile(&det_in);
    CHECK(det_sin_h2.status == FNTECH2_DETECTION_AMBIGUOUS);

    // 42. Soldier of Fortune via base/pak0.pak
    const stdfs::path dir_sof_pak = tmp_root / "sof_pak";
    CHECK(WritePakFile(dir_sof_pak / "base" / "pak0.pak", {
        { "maps/tsr1.bsp", "IBSP" },
        { "pics/console/logo_sof.m32", "M32" },
    }));
    CHECK(Com_ProbeGameProfileMarkers(dir_sof_pak.u8string().c_str()) == FNTECH2_MARKER_SOF);
    std::string sof_str = dir_sof_pak.u8string();
    det_in.base_path = sof_str.c_str();
    const fntech2_detection_result_t det_sof = Com_DetectGameProfile(&det_in);
    CHECK(det_sof.status == FNTECH2_DETECTION_OK);
    CHECK(det_sof.evidence == FNTECH2_EVIDENCE_BASE_PATH);
    CHECK(det_sof.profile != nullptr && det_sof.profile->id == FNTECH2_PROFILE_SOF);

    // 43. Mixed Soldier of Fortune (base/pak0.pak) + Heretic II (base/Htic2-0.pak) -> AMBIGUOUS
    const stdfs::path dir_sof_h2 = tmp_root / "sof_and_heretic2";
    CHECK(WritePakFile(dir_sof_h2 / "base" / "pak0.pak", {
        { "maps/tsr1.bsp", "IBSP" },
        { "pics/console/logo_sof.m32", "M32" },
    }));
    CHECK(WritePakFile(dir_sof_h2 / "base" / "Htic2-0.pak", {
        { "maps/ssdocks.bsp", "IBSP" },
        { "pics/misc/conchars.m32", "M32" },
    }));
    CHECK(Com_ProbeGameProfileMarkers(dir_sof_h2.u8string().c_str()) ==
          (FNTECH2_MARKER_SOF | FNTECH2_MARKER_HERETIC2));
    std::string sof_h2_str = dir_sof_h2.u8string();
    det_in.base_path = sof_h2_str.c_str();
    const fntech2_detection_result_t det_sof_h2 = Com_DetectGameProfile(&det_in);
    CHECK(det_sof_h2.status == FNTECH2_DETECTION_AMBIGUOUS);

    // 44. Retail Hexen II via data1/pak0.pak (strings.txt + progs.dat + maps/demo1.bsp)
    const stdfs::path dir_hx2_pak = tmp_root / "hx2_pak";
    CHECK(WritePakFile(dir_hx2_pak / "data1" / "pak0.pak", {
        { "strings.txt", "Test string\n" },
        { "progs.dat", "H2QC" },
        { "maps/demo1.bsp", "BSP" },
        { "gfx/palette.lmp", "PAL" },
    }));
    CHECK(Com_ProbeGameProfileMarkers(dir_hx2_pak.u8string().c_str()) == FNTECH2_MARKER_HEXEN2);
    std::string hx2_str = dir_hx2_pak.u8string();
    det_in.base_path = hx2_str.c_str();
    const fntech2_detection_result_t det_hx2 = Com_DetectGameProfile(&det_in);
    CHECK(det_hx2.status == FNTECH2_DETECTION_OK);
    CHECK(det_hx2.evidence == FNTECH2_EVIDENCE_BASE_PATH);
    CHECK(det_hx2.profile != nullptr && det_hx2.profile->id == FNTECH2_PROFILE_HEXEN2);

    // 45. Loose Hexen II data1/strings.txt + data1/progs.dat
    const stdfs::path dir_hx2_loose = tmp_root / "hx2_loose";
    stdfs::create_directories(dir_hx2_loose / "data1", ec);
    {
        std::ofstream s(dir_hx2_loose / "data1" / "strings.txt", std::ios::binary);
        s << "Hexen II\n";
        std::ofstream p(dir_hx2_loose / "data1" / "progs.dat", std::ios::binary);
        p << "H2QC";
    }
    CHECK(Com_ProbeGameProfileMarkers(dir_hx2_loose.u8string().c_str()) == FNTECH2_MARKER_HEXEN2);

    // 46. Mixed Hexen II data1/ + Quake 1 id1/ -> AMBIGUOUS
    const stdfs::path dir_hx2_q1 = tmp_root / "hx2_and_q1";
    CHECK(WritePakFile(dir_hx2_q1 / "data1" / "pak0.pak", {
        { "strings.txt", "Hexen II\n" },
        { "progs.dat", "H2QC" },
    }));
    CHECK(WritePakFile(dir_hx2_q1 / "id1" / "pak0.pak", {
        { "gfx.wad", "WAD2" },
        { "progs.dat", "QC" },
    }));
    CHECK(Com_ProbeGameProfileMarkers(dir_hx2_q1.u8string().c_str()) ==
          (FNTECH2_MARKER_HEXEN2 | FNTECH2_MARKER_Q1));
    std::string hx2_q1_str = dir_hx2_q1.u8string();
    det_in.base_path = hx2_q1_str.c_str();
    const fntech2_detection_result_t det_hx2_q1 = Com_DetectGameProfile(&det_in);
    CHECK(det_hx2_q1.status == FNTECH2_DETECTION_AMBIGUOUS);

    stdfs::remove_all(tmp_root, ec);
    return 0;
}

int test_resolution_and_immutability()
{
    const fntech2_game_profile_t *resolved = nullptr;
    char err[256] = {};

    CHECK(Com_ResolveGameProfileRequest("auto", 1, false, &resolved, err, sizeof(err)));
    CHECK(resolved != nullptr && resolved->id == FNTECH2_PROFILE_Q2RE);

    CHECK(Com_ResolveGameProfileRequest("auto", 0, true, &resolved, err, sizeof(err)));
    CHECK(resolved != nullptr && resolved->id == FNTECH2_PROFILE_Q2);

    CHECK(Com_ResolveGameProfileRequest("gravitybone", 1, true, &resolved, err, sizeof(err)));
    CHECK(resolved != nullptr && resolved->id == FNTECH2_PROFILE_GRAVITYBONE);

    CHECK(Com_ResolveGameProfileRequest("thirtyflightsofloving", 1, true, &resolved, err, sizeof(err)));
    CHECK(resolved != nullptr && resolved->id == FNTECH2_PROFILE_TFOL);

    CHECK(Com_ResolveGameProfileRequest("aqtion", 1, true, &resolved, err, sizeof(err)));
    CHECK(resolved != nullptr && resolved->id == FNTECH2_PROFILE_AQTION);

    CHECK(Com_ResolveGameProfileRequest("aq2", 0, false, &resolved, err, sizeof(err)));
    CHECK(resolved != nullptr && resolved->id == FNTECH2_PROFILE_AQTION);

    CHECK(Com_ResolveGameProfileRequest("dday", 1, true, &resolved, err, sizeof(err)));
    CHECK(resolved != nullptr && resolved->id == FNTECH2_PROFILE_DDAY);

    CHECK(Com_ResolveGameProfileRequest("dday-normandy", 0, false, &resolved, err, sizeof(err)));
    CHECK(resolved != nullptr && resolved->id == FNTECH2_PROFILE_DDAY);

    CHECK(Com_ResolveGameProfileRequest("paintball2", 1, true, &resolved, err, sizeof(err)));
    CHECK(resolved != nullptr && resolved->id == FNTECH2_PROFILE_PAINTBALL2);

    CHECK(Com_ResolveGameProfileRequest("pb2", 0, false, &resolved, err, sizeof(err)));
    CHECK(resolved != nullptr && resolved->id == FNTECH2_PROFILE_PAINTBALL2);

    CHECK(Com_ResolveGameProfileRequest("q1", 1, true, &resolved, err, sizeof(err)));
    CHECK(resolved != nullptr && resolved->id == FNTECH2_PROFILE_Q1);

    CHECK(Com_ResolveGameProfileRequest("quake", 0, false, &resolved, err, sizeof(err)));
    CHECK(resolved != nullptr && resolved->id == FNTECH2_PROFILE_Q1);

    CHECK(Com_ResolveGameProfileRequest("q1re", 1, true, &resolved, err, sizeof(err)));
    CHECK(resolved != nullptr && resolved->id == FNTECH2_PROFILE_Q1RE);

    CHECK(Com_ResolveGameProfileRequest("quake-rerelease", 0, false, &resolved, err, sizeof(err)));
    CHECK(resolved != nullptr && resolved->id == FNTECH2_PROFILE_Q1RE);

    CHECK(Com_ResolveGameProfileRequest("kingpin", 1, true, &resolved, err, sizeof(err)));
    CHECK(resolved != nullptr && resolved->id == FNTECH2_PROFILE_KINGPIN);

    CHECK(Com_ResolveGameProfileRequest("kp", 0, false, &resolved, err, sizeof(err)));
    CHECK(resolved != nullptr && resolved->id == FNTECH2_PROFILE_KINGPIN);

    CHECK(Com_ResolveGameProfileRequest("sin", 1, true, &resolved, err, sizeof(err)));
    CHECK(resolved != nullptr && resolved->id == FNTECH2_PROFILE_SIN);

    CHECK(Com_ResolveGameProfileRequest("singold", 0, false, &resolved, err, sizeof(err)));
    CHECK(resolved != nullptr && resolved->id == FNTECH2_PROFILE_SIN);

    CHECK(Com_ResolveGameProfileRequest("heretic2", 1, true, &resolved, err, sizeof(err)));
    CHECK(resolved != nullptr && resolved->id == FNTECH2_PROFILE_HERETIC2);

    CHECK(Com_ResolveGameProfileRequest("htic2", 0, false, &resolved, err, sizeof(err)));
    CHECK(resolved != nullptr && resolved->id == FNTECH2_PROFILE_HERETIC2);

    CHECK(Com_ResolveGameProfileRequest("hexen2", 1, true, &resolved, err, sizeof(err)));
    CHECK(resolved != nullptr && resolved->id == FNTECH2_PROFILE_HEXEN2);

    CHECK(Com_ResolveGameProfileRequest("hx2", 0, false, &resolved, err, sizeof(err)));
    CHECK(resolved != nullptr && resolved->id == FNTECH2_PROFILE_HEXEN2);

    CHECK(!Com_ResolveGameProfileRequest("h2", 0, false, &resolved, err, sizeof(err)));
    CHECK(resolved == nullptr);

    CHECK(Com_ResolveGameProfileRequest("sof", 1, true, &resolved, err, sizeof(err)));
    CHECK(resolved != nullptr && resolved->id == FNTECH2_PROFILE_SOF);

    CHECK(Com_ResolveGameProfileRequest("soldieroffortune", 0, false, &resolved, err, sizeof(err)));
    CHECK(resolved != nullptr && resolved->id == FNTECH2_PROFILE_SOF);

    CHECK(Com_ResolveGameProfileRequest("daikatana", 1, true, &resolved, err, sizeof(err)));
    CHECK(resolved != nullptr && resolved->id == FNTECH2_PROFILE_DAIKATANA);

    CHECK(Com_ResolveGameProfileRequest("dk", 0, false, &resolved, err, sizeof(err)));
    CHECK(resolved != nullptr && resolved->id == FNTECH2_PROFILE_DAIKATANA);

    CHECK(Com_ResolveGameProfileRequest("anachronox", 1, true, &resolved, err, sizeof(err)));
    CHECK(resolved != nullptr && resolved->id == FNTECH2_PROFILE_ANACHRONOX);

    CHECK(Com_ResolveGameProfileRequest("anox", 0, false, &resolved, err, sizeof(err)));
    CHECK(resolved != nullptr && resolved->id == FNTECH2_PROFILE_ANACHRONOX);

    CHECK(Com_ResolveGameProfileRequest("ufoai", 1, true, &resolved, err, sizeof(err)));
    CHECK(resolved != nullptr && resolved->id == FNTECH2_PROFILE_UFOAI);

    CHECK(Com_ResolveGameProfileRequest("ufo", 0, false, &resolved, err, sizeof(err)));
    CHECK(resolved != nullptr && resolved->id == FNTECH2_PROFILE_UFOAI);

    CHECK(!Com_ResolveGameProfileRequest("invalid-game", 1, false, &resolved, err, sizeof(err)));
    CHECK(resolved == nullptr);
    CHECK(std::strstr(err, "Unknown com_gameProfile") != nullptr);
    CHECK(std::strstr(err, "q1") != nullptr);
    CHECK(std::strstr(err, "q1re") != nullptr);
    CHECK(std::strstr(err, "gravitybone") != nullptr);
    CHECK(std::strstr(err, "tfol") != nullptr);
    CHECK(std::strstr(err, "aqtion") != nullptr);
    CHECK(std::strstr(err, "dday") != nullptr);
    CHECK(std::strstr(err, "paintball2") != nullptr);
    CHECK(std::strstr(err, "kingpin") != nullptr);
    CHECK(std::strstr(err, "sin") != nullptr);
    CHECK(std::strstr(err, "heretic2") != nullptr);
    CHECK(std::strstr(err, "daikatana") != nullptr);
    CHECK(std::strstr(err, "anachronox") != nullptr);
    CHECK(std::strstr(err, "ufoai") != nullptr);
    CHECK(std::strstr(err, "sof") != nullptr);
    CHECK(std::strstr(err, "hexen2") != nullptr);

    Com_ResetGameProfileForTests();
    CHECK(!Com_GameProfileIsActivated());
    CHECK(!Com_GameIsBlendo());

    CHECK(Com_ActivateGameProfileId(FNTECH2_PROFILE_GRAVITYBONE, err, sizeof(err)));
    CHECK(Com_GameProfileIsActivated());
    CHECK(Com_GameIsGravityBone());
    CHECK(Com_GameIsBlendo());
    CHECK(Com_GameIsKMQ2());
    CHECK(!Com_GameIsKMQ2Standard());
    CHECK(!Com_GameIsTFOL());
    CHECK(std::strcmp(Com_GameConfigFile(), "fntech2_gravitybone.cfg") == 0);

    // Idempotent reactivation
    CHECK(Com_ActivateGameProfileId(FNTECH2_PROFILE_GRAVITYBONE, err, sizeof(err)));
    // Switching profiles must fail
    CHECK(!Com_ActivateGameProfileId(FNTECH2_PROFILE_TFOL, err, sizeof(err)));
    CHECK(std::strstr(err, "immutable") != nullptr);
    CHECK(Com_ActiveGameProfileId() == FNTECH2_PROFILE_GRAVITYBONE);

    Com_ResetGameProfileForTests();
    CHECK(Com_ActivateGameProfileId(FNTECH2_PROFILE_KMQ2, err, sizeof(err)));
    CHECK(Com_GameIsKMQ2());
    CHECK(Com_GameIsKMQ2Standard());
    CHECK(!Com_GameIsBlendo());
    CHECK(!Com_GameIsGravityBone());
    CHECK(!Com_GameIsTFOL());
    CHECK(!Com_GameIsQ2());
    CHECK(std::strcmp(Com_GameConfigFile(), "fntech2_kmq2.cfg") == 0);
    CHECK(!Com_ActivateGameProfileId(FNTECH2_PROFILE_Q2, err, sizeof(err)));

    Com_ResetGameProfileForTests();
    CHECK(Com_ActivateGameProfileId(FNTECH2_PROFILE_AQTION, err, sizeof(err)));
    CHECK(Com_GameIsAQtion());
    CHECK(!Com_GameIsQ2());
    CHECK(!Com_GameIsBlendo());
    CHECK(std::strcmp(Com_GameConfigFile(), "fntech2_aqtion.cfg") == 0);
    Com_ResetGameProfileForTests();

    CHECK(Com_ActivateGameProfileId(FNTECH2_PROFILE_DDAY, err, sizeof(err)));
    CHECK(Com_GameIsDDay());
    CHECK(!Com_GameIsQ2());
    CHECK(!Com_GameIsAQtion());
    CHECK(!Com_GameIsBlendo());
    CHECK(std::strcmp(Com_GameConfigFile(), "fntech2_dday.cfg") == 0);
    Com_ResetGameProfileForTests();

    CHECK(Com_ActivateGameProfileId(FNTECH2_PROFILE_PAINTBALL2, err, sizeof(err)));
    CHECK(Com_GameIsPaintball2());
    CHECK(!Com_GameIsQ2());
    CHECK(!Com_GameIsDDay());
    CHECK(!Com_GameIsBlendo());
    CHECK(std::strcmp(Com_GameConfigFile(), "fntech2_paintball2.cfg") == 0);
    Com_ResetGameProfileForTests();

    CHECK(Com_ActivateGameProfileId(FNTECH2_PROFILE_Q1, err, sizeof(err)));
    CHECK(Com_GameIsQ1());
    CHECK(!Com_GameIsQ1RE());
    CHECK(!Com_GameIsQ2());
    CHECK(!Com_GameIsPaintball2());
    CHECK(std::strcmp(Com_GameConfigFile(), "fntech2_q1.cfg") == 0);
    Com_ResetGameProfileForTests();

    CHECK(Com_ActivateGameProfileId(FNTECH2_PROFILE_Q1RE, err, sizeof(err)));
    CHECK(Com_GameIsQ1());
    CHECK(Com_GameIsQ1RE());
    CHECK(Com_GameUsesQ1Runtime());
    CHECK(!Com_GameIsHexen2());
    CHECK(!Com_GameIsQ2RE());
    CHECK(std::strcmp(Com_GameConfigFile(), "fntech2_q1re.cfg") == 0);
    Com_ResetGameProfileForTests();

    CHECK(Com_ActivateGameProfileId(FNTECH2_PROFILE_KINGPIN, err, sizeof(err)));
    CHECK(Com_GameIsKingpin());
    CHECK(!Com_GameIsQ2());
    CHECK(!Com_GameIsQ1());
    CHECK(!Com_GameIsBlendo());
    CHECK(std::strcmp(Com_GameConfigFile(), "fntech2_kingpin.cfg") == 0);
    Com_ResetGameProfileForTests();

    CHECK(Com_ActivateGameProfileId(FNTECH2_PROFILE_SIN, err, sizeof(err)));
    CHECK(Com_GameIsSiN());
    CHECK(!Com_GameIsQ2());
    CHECK(!Com_GameIsQ1());
    CHECK(std::strcmp(Com_GameConfigFile(), "fntech2_sin.cfg") == 0);
    Com_ResetGameProfileForTests();

    CHECK(Com_ActivateGameProfileId(FNTECH2_PROFILE_HERETIC2, err, sizeof(err)));
    CHECK(Com_GameIsHeretic2());
    CHECK(!Com_GameIsQ2());
    CHECK(!Com_GameIsQ1());
    CHECK(std::strcmp(Com_GameConfigFile(), "fntech2_heretic2.cfg") == 0);
    Com_ResetGameProfileForTests();

    CHECK(Com_ActivateGameProfileId(FNTECH2_PROFILE_DAIKATANA, err, sizeof(err)));
    CHECK(Com_GameIsDaikatana());
    CHECK(!Com_GameIsQ2());
    CHECK(!Com_GameIsQ1());
    CHECK(std::strcmp(Com_GameConfigFile(), "fntech2_daikatana.cfg") == 0);
    Com_ResetGameProfileForTests();

    CHECK(Com_ActivateGameProfileId(FNTECH2_PROFILE_ANACHRONOX, err, sizeof(err)));
    CHECK(Com_GameIsAnachronox());
    CHECK(!Com_GameIsQ2());
    CHECK(!Com_GameIsQ2RE());
    CHECK(!Com_GameIsQ1());
    CHECK(std::strcmp(Com_GameConfigFile(), "fntech2_anachronox.cfg") == 0);
    CHECK(!Com_ActivateGameProfileId(FNTECH2_PROFILE_Q2, err, sizeof(err)));
    Com_ResetGameProfileForTests();

    CHECK(Com_ActivateGameProfileId(FNTECH2_PROFILE_UFOAI, err, sizeof(err)));
    CHECK(Com_GameIsUfoAI());
    CHECK(!Com_GameIsQ2());
    CHECK(!Com_GameIsQ2RE());
    CHECK(!Com_GameIsQ1());
    CHECK(std::strcmp(Com_GameConfigFile(), "fntech2_ufoai.cfg") == 0);
    CHECK(!Com_ActivateGameProfileId(FNTECH2_PROFILE_Q2, err, sizeof(err)));
    Com_ResetGameProfileForTests();

    CHECK(Com_ActivateGameProfileId(FNTECH2_PROFILE_SOF, err, sizeof(err)));
    CHECK(Com_GameIsSoF());
    CHECK(!Com_GameIsQ2());
    CHECK(!Com_GameIsQ2RE());
    CHECK(!Com_GameIsQ1());
    CHECK(std::strcmp(Com_GameConfigFile(), "fntech2_sof.cfg") == 0);
    CHECK(!Com_ActivateGameProfileId(FNTECH2_PROFILE_Q2, err, sizeof(err)));
    Com_ResetGameProfileForTests();

    CHECK(Com_ActivateGameProfileId(FNTECH2_PROFILE_HEXEN2, err, sizeof(err)));
    CHECK(Com_GameIsHexen2());
    CHECK(Com_GameUsesQ1Runtime());
    CHECK(!Com_GameIsQ1());
    CHECK(!Com_GameIsQ1RE());
    CHECK(!Com_GameIsQ2());
    CHECK(std::strcmp(Com_GameConfigFile(), "fntech2_hexen2.cfg") == 0);
    CHECK(Com_GameManagerFindProfile("hx2") != nullptr);
    CHECK(Com_GameManagerFindProfile("hexenii") != nullptr);
    CHECK(Com_GameManagerFindProfile("hexen-ii") != nullptr);
    CHECK(Com_GameManagerFindProfile("hexen2")->id == FNTECH2_PROFILE_HEXEN2);
    CHECK(Com_GameManagerFindProfile("hexen2")->preferred_protocol == 19);
    CHECK(Com_GameManagerFindProfile("hexen2")->module_abi == FNTECH2_MODULE_ABI_HEXENC);
    CHECK(Com_GameProfileAllowsProtocol(Com_GameManagerFindProfile("hexen2"), 18));
    CHECK(Com_GameProfileAllowsProtocol(Com_GameManagerFindProfile("hexen2"), 19));
    CHECK(!Com_GameProfileAllowsProtocol(Com_GameManagerFindProfile("hexen2"), 15));
    CHECK(!Com_GameProfileAllowsProtocol(Com_GameManagerFindProfile("hexen2"), 34));
    CHECK(!Com_ActivateGameProfileId(FNTECH2_PROFILE_Q2, err, sizeof(err)));
    Com_ResetGameProfileForTests();

    CHECK(Com_ActivateGameProfileId(FNTECH2_PROFILE_QW, err, sizeof(err)));
    CHECK(Com_GameIsQW());
    CHECK(Com_GameUsesQ1Runtime());
    CHECK(!Com_GameIsQ1());
    CHECK(!Com_GameIsQ1RE());
    CHECK(!Com_GameIsHexen2());
    CHECK(!Com_GameIsHexenWorld());
    CHECK(!Com_GameIsHexen2Family());
    CHECK(!Com_GameIsQ2());
    CHECK(std::strcmp(Com_GameConfigFile(), "fntech2_qw.cfg") == 0);
    CHECK(!Com_ActivateGameProfileId(FNTECH2_PROFILE_Q1, err, sizeof(err)));
    CHECK(!Com_ActivateGameProfileId(FNTECH2_PROFILE_Q2, err, sizeof(err)));
    Com_ResetGameProfileForTests();

    CHECK(Com_ActivateGameProfileId(FNTECH2_PROFILE_HEXENWORLD, err, sizeof(err)));
    CHECK(Com_GameIsHexenWorld());
    CHECK(Com_GameIsHexen2Family());
    CHECK(Com_GameUsesQ1Runtime());
    CHECK(!Com_GameIsHexen2());
    CHECK(!Com_GameIsQW());
    CHECK(!Com_GameIsQ1());
    CHECK(!Com_GameIsQ2());
    CHECK(std::strcmp(Com_GameConfigFile(), "fntech2_hw.cfg") == 0);
    CHECK(!Com_ActivateGameProfileId(FNTECH2_PROFILE_HEXEN2, err, sizeof(err)));
    CHECK(!Com_ActivateGameProfileId(FNTECH2_PROFILE_QW, err, sizeof(err)));
    Com_ResetGameProfileForTests();
    return 0;
}

int test_binary_arch_probing()
{
    const stdfs::path tmp_root = stdfs::temp_directory_path() / "fntech2_binarch_tests";
    std::error_code ec;
    stdfs::remove_all(tmp_root, ec);
    stdfs::create_directories(tmp_root, ec);

    auto write_pe = [&](const char *name, uint16_t machine) {
        std::vector<unsigned char> buf(0x88, 0);
        buf[0] = 'M'; buf[1] = 'Z';
        buf[60] = 0x80; // e_lfanew = 0x80
        buf[0x80] = 'P'; buf[0x81] = 'E'; buf[0x82] = 0; buf[0x83] = 0;
        buf[0x84] = static_cast<unsigned char>(machine & 0xFFu);
        buf[0x85] = static_cast<unsigned char>((machine >> 8) & 0xFFu);
        stdfs::path p = tmp_root / name;
        std::ofstream out(p, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char *>(buf.data()), static_cast<std::streamsize>(buf.size()));
        return p;
    };

    auto write_elf = [&](const char *name, unsigned char ei_data, uint16_t e_machine) {
        std::vector<unsigned char> buf(64, 0);
        buf[0] = 0x7Fu; buf[1] = 'E'; buf[2] = 'L'; buf[3] = 'F';
        buf[4] = (e_machine == 3u) ? 1u : 2u;
        buf[5] = ei_data;
        if (ei_data == 1u) {
            buf[18] = static_cast<unsigned char>(e_machine & 0xFFu);
            buf[19] = static_cast<unsigned char>((e_machine >> 8) & 0xFFu);
        } else {
            buf[18] = static_cast<unsigned char>((e_machine >> 8) & 0xFFu);
            buf[19] = static_cast<unsigned char>(e_machine & 0xFFu);
        }
        stdfs::path p = tmp_root / name;
        std::ofstream out(p, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char *>(buf.data()), static_cast<std::streamsize>(buf.size()));
        return p;
    };

    auto write_macho64 = [&](const char *name, uint32_t cputype) {
        std::vector<unsigned char> buf(32, 0);
        // MH_MAGIC_64 little-endian: CF FA ED FE
        buf[0] = 0xCFu; buf[1] = 0xFAu; buf[2] = 0xEDu; buf[3] = 0xFEu;
        buf[4] = static_cast<unsigned char>(cputype & 0xFFu);
        buf[5] = static_cast<unsigned char>((cputype >> 8) & 0xFFu);
        buf[6] = static_cast<unsigned char>((cputype >> 16) & 0xFFu);
        buf[7] = static_cast<unsigned char>((cputype >> 24) & 0xFFu);
        stdfs::path p = tmp_root / name;
        std::ofstream out(p, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char *>(buf.data()), static_cast<std::streamsize>(buf.size()));
        return p;
    };

    auto write_macho_fat = [&](const char *name, const std::vector<uint32_t> &cpus) {
        auto push_be32 = [](std::vector<unsigned char> &b, uint32_t v) {
            b.push_back(static_cast<unsigned char>((v >> 24) & 0xFFu));
            b.push_back(static_cast<unsigned char>((v >> 16) & 0xFFu));
            b.push_back(static_cast<unsigned char>((v >> 8) & 0xFFu));
            b.push_back(static_cast<unsigned char>(v & 0xFFu));
        };
        std::vector<unsigned char> buf;
        push_be32(buf, 0xCAFEBABEu);
        push_be32(buf, static_cast<uint32_t>(cpus.size()));
        uint32_t next_ofs = static_cast<uint32_t>(8u + cpus.size() * 20u);
        for (uint32_t cpu : cpus) {
            push_be32(buf, cpu);
            push_be32(buf, 0u);       // cpusubtype
            push_be32(buf, next_ofs); // offset
            push_be32(buf, 32u);      // size
            push_be32(buf, 12u);      // align
            next_ofs += 32u;
        }
        buf.resize(next_ofs, 0);
        stdfs::path p = tmp_root / name;
        std::ofstream out(p, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char *>(buf.data()), static_cast<std::streamsize>(buf.size()));
        return p;
    };

    const stdfs::path pe32 = write_pe("gamex86.dll", 0x014cu);
    const stdfs::path pe64 = write_pe("game_x64.dll", 0x8664u);
    const stdfs::path pe_arm = write_pe("game_arm64.dll", 0xAA64u);
    const stdfs::path elf32 = write_elf("gamei386.so", 1u, 3u);
    const stdfs::path elf64 = write_elf("gamex86_64.so", 1u, 62u);
    const stdfs::path elf_arm = write_elf("gameaarch64.so", 1u, 183u);
    const stdfs::path elf_be = write_elf("game_be.so", 2u, 62u);
    const stdfs::path macho_arm = write_macho64("gamearm64.dylib", 0x0100000Cu);
    const stdfs::path macho_x64 = write_macho64("gamex86_64.dylib", 0x01000007u);
    const stdfs::path macho_fat_arm = write_macho_fat("game_universal_arm.dylib", { 0x0100000Cu });
    const stdfs::path macho_fat_dual = write_macho_fat("game_universal_dual.dylib", { 0x0100000Cu, 0x01000007u });
    const stdfs::path java_class = tmp_root / "Fake.class";
    {
        // Java class file shares 0xCAFEBABE magic but bytes 4..7 are minor(0), major(61)
        const unsigned char cls[64] = { 0xCA, 0xFE, 0xBA, 0xBE, 0x00, 0x00, 0x00, 0x3D };
        std::ofstream out(java_class, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char *>(cls), sizeof(cls));
    }
    const stdfs::path junk = tmp_root / "junk.dll";
    {
        std::ofstream out(junk, std::ios::binary);
        out << "not a binary";
    }

    CHECK(Com_ProbeBinaryArchitecture(pe32.u8string().c_str()) == FNTECH2_ARCH_X86);
    CHECK(Com_ProbeBinaryArchitecture(pe64.u8string().c_str()) == FNTECH2_ARCH_X64);
    CHECK(Com_ProbeBinaryArchitecture(pe_arm.u8string().c_str()) == FNTECH2_ARCH_ARM64);
    CHECK(Com_ProbeBinaryArchitecture(elf32.u8string().c_str()) == FNTECH2_ARCH_X86);
    CHECK(Com_ProbeBinaryArchitecture(elf64.u8string().c_str()) == FNTECH2_ARCH_X64);
    CHECK(Com_ProbeBinaryArchitecture(elf_arm.u8string().c_str()) == FNTECH2_ARCH_ARM64);
    CHECK(Com_ProbeBinaryArchitecture(elf_be.u8string().c_str()) == FNTECH2_ARCH_X64);
    CHECK(Com_ProbeBinaryArchitecture(macho_arm.u8string().c_str()) == FNTECH2_ARCH_ARM64);
    CHECK(Com_ProbeBinaryArchitecture(macho_x64.u8string().c_str()) == FNTECH2_ARCH_X64);
    CHECK(Com_ProbeBinaryArchitecture(macho_fat_arm.u8string().c_str()) == FNTECH2_ARCH_ARM64);
    const fntech2_binary_arch_t dual_arch = Com_ProbeBinaryArchitecture(macho_fat_dual.u8string().c_str());
    CHECK(dual_arch == FNTECH2_ARCH_ARM64 || dual_arch == FNTECH2_ARCH_X64);
    CHECK(Com_ProbeBinaryArchitecture(java_class.u8string().c_str()) == FNTECH2_ARCH_UNKNOWN);
    CHECK(Com_ProbeBinaryArchitecture(junk.u8string().c_str()) == FNTECH2_ARCH_UNKNOWN);
    CHECK(Com_ProbeBinaryArchitecture(nullptr) == FNTECH2_ARCH_UNKNOWN);

    CHECK(Com_BinaryArchMatchesHost(FNTECH2_ARCH_X86, "x86"));
    CHECK(!Com_BinaryArchMatchesHost(FNTECH2_ARCH_X86, "x86_64"));
    CHECK(Com_BinaryArchMatchesHost(FNTECH2_ARCH_X64, "x86_64"));
    CHECK(!Com_BinaryArchMatchesHost(FNTECH2_ARCH_X64, "x86"));
    CHECK(Com_BinaryArchMatchesHost(FNTECH2_ARCH_ARM64, "aarch64"));
    CHECK(Com_BinaryArchMatchesHost(FNTECH2_ARCH_ARM64, "arm64"));

    stdfs::remove_all(tmp_root, ec);
    return 0;
}

} // namespace

int main()
{
    if (test_catalog_and_titles() != 0) return 1;
    if (test_module_and_archive_policies() != 0) return 1;
    if (test_marker_probing_and_detection() != 0) return 1;
    if (test_resolution_and_immutability() != 0) return 1;
    if (test_binary_arch_probing() != 0) return 1;

    std::printf("game_profile_tests: PASS (22 profiles, 20 titles, marker probe, PE/ELF arch & protocol policies verified)\n");
    return 0;
}
