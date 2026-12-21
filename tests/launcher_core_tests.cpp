/*
===========================================================================
Copyright (C) 2026 fnTech3 contributors
Copyright (C) 2026 fnTech2 contributors

Adapted from fnTech3 (https://github.com/themuffinator/fnTech3).
This file is part of fnTech2 and is distributed under the terms of the GNU
General Public License, version 2 or (at your option) any later version.
===========================================================================
*/
#include "launcher_catalog.hpp"
#include "launcher_discovery.hpp"
#include "launcher_fs.hpp"
#include "launcher_json.hpp"
#include "launcher_launch.hpp"
#include "launcher_settings.hpp"
#include "launcher_vdf.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#define CHECK(expression) do { if (!(expression)) { \
    std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expression); std::exit(1); \
} } while (0)

namespace stdfs = std::filesystem;
using namespace fntech2::launcher;

namespace {

void Put16(std::string &out, unsigned value)
{
    out += char(value & 0xffu);
    out += char((value >> 8) & 0xffu);
}

void Put32(std::string &out, std::uint32_t value)
{
    Put16(out, value & 0xffffu);
    Put16(out, value >> 16);
}

void WriteText(const stdfs::path &path, const std::string &text)
{
    stdfs::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary);
    file << text;
}

void WriteAdat(const stdfs::path &path, const std::vector<std::pair<std::string, std::string>> &entries)
{
    std::string data = "ADAT";
    Put32(data, 0);
    Put32(data, 0);
    Put32(data, 9);
    struct Rec { std::string name; std::uint32_t ofs; std::uint32_t len; };
    std::vector<Rec> recs;
    for (const auto &kv : entries) {
        const std::uint32_t ofs = std::uint32_t(data.size());
        data += kv.second;
        recs.push_back({ kv.first, ofs, std::uint32_t(kv.second.size()) });
    }
    const std::uint32_t dirOfs = std::uint32_t(data.size());
    const std::uint32_t dirLen = std::uint32_t(recs.size() * 144u);
    for (const Rec &r : recs) {
        char block[144] = {};
        std::memcpy(block, r.name.data(), std::min<std::size_t>(r.name.size(), 127u));
        block[128] = char(r.ofs & 0xffu);
        block[129] = char((r.ofs >> 8) & 0xffu);
        block[130] = char((r.ofs >> 16) & 0xffu);
        block[131] = char((r.ofs >> 24) & 0xffu);
        block[132] = char(r.len & 0xffu);
        block[133] = char((r.len >> 8) & 0xffu);
        block[134] = char((r.len >> 16) & 0xffu);
        block[135] = char((r.len >> 24) & 0xffu);
        data.append(block, 144);
    }
    data[4]  = char(dirOfs & 0xffu);
    data[5]  = char((dirOfs >> 8) & 0xffu);
    data[6]  = char((dirOfs >> 16) & 0xffu);
    data[7]  = char((dirOfs >> 24) & 0xffu);
    data[8]  = char(dirLen & 0xffu);
    data[9]  = char((dirLen >> 8) & 0xffu);
    data[10] = char((dirLen >> 16) & 0xffu);
    data[11] = char((dirLen >> 24) & 0xffu);
    stdfs::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary);
    file.write(data.data(), std::streamsize(data.size()));
}

void WritePak(const stdfs::path &path, const std::vector<std::pair<std::string, std::string>> &entries)
{
    std::string data = "PACK";
    Put32(data, 0);
    Put32(data, 0);
    struct Rec { std::string name; std::uint32_t ofs; std::uint32_t len; };
    std::vector<Rec> recs;
    for (const auto &kv : entries) {
        const std::uint32_t ofs = std::uint32_t(data.size());
        data += kv.second;
        recs.push_back({ kv.first, ofs, std::uint32_t(kv.second.size()) });
    }
    const std::uint32_t dirOfs = std::uint32_t(data.size());
    const std::uint32_t dirLen = std::uint32_t(recs.size() * 64u);
    for (const Rec &r : recs) {
        char block[64] = {};
        std::memcpy(block, r.name.data(), std::min<std::size_t>(r.name.size(), 55u));
        block[56] = char(r.ofs & 0xffu);
        block[57] = char((r.ofs >> 8) & 0xffu);
        block[58] = char((r.ofs >> 16) & 0xffu);
        block[59] = char((r.ofs >> 24) & 0xffu);
        block[60] = char(r.len & 0xffu);
        block[61] = char((r.len >> 8) & 0xffu);
        block[62] = char((r.len >> 16) & 0xffu);
        block[63] = char((r.len >> 24) & 0xffu);
        data.append(block, 64);
    }
    data[4] = char(dirOfs & 0xffu);
    data[5] = char((dirOfs >> 8) & 0xffu);
    data[6] = char((dirOfs >> 16) & 0xffu);
    data[7] = char((dirOfs >> 24) & 0xffu);
    data[8] = char(dirLen & 0xffu);
    data[9] = char((dirLen >> 8) & 0xffu);
    data[10] = char((dirLen >> 16) & 0xffu);
    data[11] = char((dirLen >> 24) & 0xffu);
    stdfs::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary);
    file.write(data.data(), std::streamsize(data.size()));
}

void WriteZip(const stdfs::path &path, const std::vector<std::pair<std::string, std::string>> &entries)
{
    std::string local, directory;
    for (const auto &kv : entries) {
        const std::uint32_t offset = std::uint32_t(local.size());
        const unsigned nameLen = unsigned(kv.first.size());
        const std::uint32_t sz = std::uint32_t(kv.second.size());
        Put32(local, 0x04034b50u);
        Put16(local, 20); Put16(local, 0); Put16(local, 0); Put16(local, 0); Put16(local, 0);
        Put32(local, 0); Put32(local, sz); Put32(local, sz);
        Put16(local, nameLen); Put16(local, 0);
        local += kv.first;
        local += kv.second;

        Put32(directory, 0x02014b50u);
        Put16(directory, 20); Put16(directory, 20); Put16(directory, 0); Put16(directory, 0);
        Put16(directory, 0); Put16(directory, 0);
        Put32(directory, 0); Put32(directory, sz); Put32(directory, sz);
        Put16(directory, nameLen); Put16(directory, 0); Put16(directory, 0); Put16(directory, 0);
        Put16(directory, 0); Put32(directory, 0); Put32(directory, offset);
        directory += kv.first;
    }
    std::string eocd;
    Put32(eocd, 0x06054b50u);
    Put16(eocd, 0); Put16(eocd, 0);
    Put16(eocd, unsigned(entries.size())); Put16(eocd, unsigned(entries.size()));
    Put32(eocd, std::uint32_t(directory.size())); Put32(eocd, std::uint32_t(local.size()));
    Put16(eocd, 0);
    stdfs::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary);
    file << local << directory << eocd;
}

#ifdef _WIN32
void WritePeBinary(const stdfs::path &path, std::uint16_t machine)
{
    std::string pe(0x100, '\0');
    pe[0] = 'M'; pe[1] = 'Z';
    pe[0x3c] = char(0x80);
    pe[0x80] = 'P'; pe[0x81] = 'E'; pe[0x82] = 0; pe[0x83] = 0;
    pe[0x84] = char(machine & 0xffu);
    pe[0x85] = char((machine >> 8) & 0xffu);
    stdfs::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary);
    file.write(pe.data(), std::streamsize(pe.size()));
}
#endif

void MakeQuake2Demo(const stdfs::path &root)
{
    WritePak(root / "baseq2" / "pak0.pak", {
        { "default.cfg", "bind w +forward\n" },
        { "maps/base1.bsp", "BSP" },
        { "maps/base2.bsp", "BSP" },
        { "maps/base3.bsp", "BSP" },
        { "demos/demo1.dm2", "DM2" },
    });
}

void MakeQuake1(const stdfs::path &root)
{
    WritePak(root / "id1" / "pak0.pak", {
        { "gfx.wad", "WAD2" },
        { "gfx/palette.lmp", "PAL" },
        { "progs.dat", "QC" },
        { "maps/start.bsp", "BSP" },
    });
}

void MakeQuake2(const stdfs::path &root)
{
    WritePak(root / "baseq2" / "pak0.pak", {
        { "default.cfg", "bind w +forward\n" },
        { "maps/base1.bsp", "IBSP" },
        { "maps/boss1.bsp", "IBSP" },
    });
}

void MakeQuake2RE(const stdfs::path &root)
{
    MakeQuake2(root);
    WriteZip(root / "Q2Game.kpf", {
        { "localization/loc_english.txt", "en" },
        { "progs/default.shader", "shader" },
    });
}

void MakeQuake2Test(const stdfs::path &root)
{
    WritePak(root / "baseq2" / "pak0.pak", {
        { "default.cfg", "bind w +forward\n" },
        { "maps/demo1.bsp", "IBSP" },
        { "maps/demo2.bsp", "IBSP" },
        { "maps/demo3.bsp", "IBSP" },
    });
}

void MakeGravityBone(const stdfs::path &root)
{
    WriteZip(root / "baseq2" / "pak0.pk3", {
        { "default.cfg", "alias newgame \"map parlo1\"\n" },
        { "maps/parlo1.bsp", "IBSP" },
        { "maps/hof1.bsp", "IBSP" },
        { "pics/hint_title.tga", "TGA" },
        { "pics/viewfinder.tga", "TGA" },
    });
}

void MakeTfol(const stdfs::path &root)
{
    WriteZip(root / "baseq2" / "pak0.pk3", {
        { "default.cfg", "alias gravitybonegame \"map parlo1\"\n" },
        { "maps/parlo1.bsp", "IBSP" },
        { "maps/hof1.bsp", "IBSP" },
        { "pics/hint_title.tga", "TGA" },
        { "music/barsong.ogg", "OggS" },
        { "pics/title.tga", "TGA" },
        { "pics/copyright.tga", "TGA" },
    });
}

void MakeAqtion(const stdfs::path &root)
{
    WritePak(root / "action" / "pak0.pak", {
        { "action.ini", "[team1]\n" },
        { "models/weapons/v_mp5/tris.md2", "IDP2" },
    });
}

void MakeDDay(const stdfs::path &root)
{
    WritePak(root / "dday" / "pak0.pak", {
        { "maps/dday1.bsp", "IBSP" },
        { "pics/a_m1.pcx", "PCX" },
    });
}

void MakePaintball2(const stdfs::path &root)
{
    WriteText(root / "baseq2" / "gamespy.txt", "gamespy\n");
    WriteText(root / "pball" / "maps" / "pb2dm1.bsp", "IBSP");
    WriteText(root / "pball" / "pics" / "mask_r.tga", "TGA");
}

void MakeQuake1RE(const stdfs::path &root)
{
    WritePak(root / "id1" / "pak0.pak", {
        { "gfx.wad", "WAD2" },
        { "progs.dat", "QC" },
        { "maps/start.bsp", "BSP" },
    });
    WriteZip(root / "QuakeEX.kpf", {
        { "localization/loc_english.txt", "$qc_hello = \"Hello\"\n" },
        { "progs/default.shader", "shader" },
    });
}

void MakeKingpin(const stdfs::path &root)
{
    WritePak(root / "main" / "Pak0.pak", {
        { "maps/sr1.bsp", "IBSP" },
        { "pics/hud_0.tga", "TGA" },
        { "models/actors/thug/head.mdx", "IDPX" },
    });
}

void WriteSpak(const stdfs::path &path, const std::vector<std::pair<std::string, std::string>> &entries)
{
    std::string data = "SPAK";
    Put32(data, 0);
    Put32(data, 0);
    struct Rec { std::string name; std::uint32_t ofs; std::uint32_t len; };
    std::vector<Rec> recs;
    for (const auto &kv : entries) {
        const std::uint32_t ofs = std::uint32_t(data.size());
        data += kv.second;
        recs.push_back({ kv.first, ofs, std::uint32_t(kv.second.size()) });
    }
    const std::uint32_t dirOfs = std::uint32_t(data.size());
    const std::uint32_t dirLen = std::uint32_t(recs.size() * 128u);
    for (const Rec &r : recs) {
        char block[128] = {};
        std::memcpy(block, r.name.data(), std::min<std::size_t>(r.name.size(), 119u));
        block[120] = char(r.ofs & 0xffu);
        block[121] = char((r.ofs >> 8) & 0xffu);
        block[122] = char((r.ofs >> 16) & 0xffu);
        block[123] = char((r.ofs >> 24) & 0xffu);
        block[124] = char(r.len & 0xffu);
        block[125] = char((r.len >> 8) & 0xffu);
        block[126] = char((r.len >> 16) & 0xffu);
        block[127] = char((r.len >> 24) & 0xffu);
        data.append(block, 128);
    }
    data[4] = char(dirOfs & 0xffu);
    data[5] = char((dirOfs >> 8) & 0xffu);
    data[6] = char((dirOfs >> 16) & 0xffu);
    data[7] = char((dirOfs >> 24) & 0xffu);
    data[8] = char(dirLen & 0xffu);
    data[9] = char((dirLen >> 8) & 0xffu);
    data[10] = char((dirLen >> 16) & 0xffu);
    data[11] = char((dirLen >> 24) & 0xffu);
    stdfs::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary);
    file.write(data.data(), std::streamsize(data.size()));
}

void MakeSiN(const stdfs::path &root)
{
    WriteSpak(root / "base" / "pak0.sin", {
        { "maps/silo.bsp", "RBSP" },
        { "models/10mm.def", "SDEF" },
    });
    WriteSpak(root / "2015" / "pak0.sin", {
        { "maps/wages1.bsp", "RBSP" },
    });
}

void MakeHeretic2(const stdfs::path &root)
{
    WritePak(root / "base" / "Htic2-0.pak", {
        { "maps/ssdocks.bsp", "IBSP" },
        { "maps/dmandoria.bsp", "IBSP" },
        { "pics/misc/conchars.m32", "M32" },
    });
}

const Installation *FindGroup(const std::vector<Installation> &list, const char *group)
{
    for (const Installation &installation : list) {
        if (installation.group == group) return &installation;
    }
    return nullptr;
}

void TestJsonAndVdf()
{
    json::Value value;
    std::string error;
    CHECK(json::Parse("{\"a\": [1, 2.5, true, null], \"b\": \"hi\"}", value, &error));
    CHECK(value.IsObject() && value.Find("a")->Items().size() == 4);
    CHECK(!json::Parse("{ bad", value, &error) && !error.empty());

    vdf::Node root;
    CHECK(vdf::Parse("\"libraryfolders\"\n{\n \"0\" { \"path\" \"E:\\\\SteamLibrary\" \"apps\" { \"974090\" \"1\" } }\n}\n", root));
    const vdf::Node *folders = root.Find("libraryfolders");
    CHECK(folders && folders->block && folders->children.size() == 1);
    CHECK(folders->children[0].Get("path") == "E:\\SteamLibrary");

    // UTF-8 BOM prefix in Steam libraryfolders.vdf must parse cleanly.
    vdf::Node bomRoot;
    CHECK(vdf::Parse("\xEF\xBB\xBF\"libraryfolders\"\n{\n \"0\" { \"path\" \"D:\\\\Games\" }\n}\n", bomRoot));
    const vdf::Node *bomFolders = bomRoot.Find("libraryfolders");
    CHECK(bomFolders && bomFolders->block && bomFolders->children.size() == 1);
    CHECK(bomFolders->children[0].Get("path") == "D:\\Games");
}

void TestCatalogAndProbing(const stdfs::path &scratch)
{
    CHECK(Com_GameManagerProfileCount() == 22);
    CHECK(ModDisplayName("lazarus") == "Lazarus (lazarus)");
    CHECK(ModDisplayName("fortress", Com_GameManagerFindProfile("qw")) == "TeamFortress (fortress)");
    CHECK(ModDisplayName("ktx", Com_GameManagerFindProfile("qw")) == "KTX (ktx)");
    CHECK(ModDisplayName("siege", Com_GameManagerFindProfile("hw")) == "HexenWorld: Siege (siege)");
    CHECK(ModDisplayName("arena") == "Rocket Arena 2 (arena)");
    CHECK(ModDisplayName("2015", Com_GameManagerFindProfile("sin")) == "Wages of Sin (2015)");
    CHECK(ModDisplayName("ctf", Com_GameManagerFindProfile("sin")) == "SiN Capture the Flag (ctf)");
    CHECK(ModDisplayName("hipnotic") == "Scourge of Armagon (hipnotic)");
    CHECK(ModDisplayName("xatrix") == "The Reckoning (xatrix)");
    CHECK(ModDisplayName("rogue") == "Ground Zero (rogue)");
    CHECK(ModDisplayName("rogue", Com_GameManagerFindProfile("q1")) == "Dissolution of Eternity (rogue)");
    CHECK(ModDisplayName("rogue", Com_GameManagerFindProfile("q2")) == "Ground Zero (rogue)");
    CHECK(ModDisplayName("ctf") == "Threewave CTF (ctf)");
    CHECK(ModDisplayName("zaero") == "Zaero (zaero)");
    CHECK(ModDisplayName("oblivion") == "Oblivion (oblivion)");
    CHECK(ModDisplayName("action") == "Action Quake 2 (action)");
    CHECK(ModDisplayName("dday") == "D-Day: Normandy (dday)");
    CHECK(ModDisplayName("pball") == "Digital Paint: Paintball 2 (pball)");
    CHECK(ModDisplayName("custom") == "custom");

    // Steam Quake 2 layout: classic Q2 at root + Q2RE in rerelease/ child
    const stdfs::path q2Steam = scratch / "Quake 2";
    MakeQuake2(q2Steam);
    MakeQuake2RE(q2Steam / "rerelease");
    WritePak(q2Steam / "xatrix" / "pak0.pak", {
        { "maps/xswamp.bsp", "BSP" },
        { "maps/xsewer1.bsp", "BSP" },
    });
    WriteZip(q2Steam / "xatrix" / "extra.pkz", {
        { "maps/xcustom.bsp", "BSP" },
    });
    WriteText(q2Steam / "xatrix" / "maps" / "xloose.bsp", "BSP");
    WriteText(q2Steam / "rogue" / "pak0.pak", "PACK");

    const stdfs::path q2DemoDir = scratch / "Quake2Demo";
    MakeQuake2Demo(q2DemoDir);
    const auto q2DemoProbes = ProbeFolder(q2DemoDir);
    CHECK(q2DemoProbes.size() == 1 && q2DemoProbes[0].markers == FNTECH2_MARKER_Q2_DEMO);

    const auto q2Probes = ProbeFolder(q2Steam);
    CHECK(q2Probes.size() == 2);

    // Classic Q2 install with companion KMQuake2 DLL/pk3 surfaces BOTH q2 and kmq2 cards.
    const stdfs::path q2Kmq2Dir = scratch / "Quake2WithKmq2";
    MakeQuake2(q2Kmq2Dir);
    WriteText(q2Kmq2Dir / "baseq2" / "kmq2gamex64.dll", "MZ");
    const auto kmq2CompanionProbes = ProbeFolder(q2Kmq2Dir);
    CHECK(kmq2CompanionProbes.size() == 1 && (kmq2CompanionProbes[0].markers & FNTECH2_MARKER_Q2));
    Candidate kmq2Cand;
    kmq2Cand.path = q2Kmq2Dir;
    kmq2Cand.store = Store::Local;
    const auto kmq2Installs = InstallationsFromProbe(kmq2CompanionProbes[0], kmq2Cand);
    CHECK(kmq2Installs.size() == 2);
    bool saw_q2_card = false;
    bool saw_kmq2_card = false;
    for (const auto &inst : kmq2Installs) {
        if (!inst.modes.empty() && inst.modes[0] && inst.modes[0]->id == FNTECH2_PROFILE_Q2) saw_q2_card = true;
        if (!inst.modes.empty() && inst.modes[0] && inst.modes[0]->id == FNTECH2_PROFILE_KMQ2) saw_kmq2_card = true;
    }
    CHECK(saw_q2_card && saw_kmq2_card);

    const stdfs::path gbDir = scratch / "gravitybone";
    MakeGravityBone(gbDir);
    const auto gbProbes = ProbeFolder(gbDir);
    CHECK(gbProbes.size() == 1 && gbProbes[0].markers == FNTECH2_MARKER_GRAVITYBONE);

    const stdfs::path tfolDir = scratch / "Thirty Flights of Loving";
    MakeTfol(tfolDir);
    const auto tfolProbes = ProbeFolder(tfolDir);
    CHECK(tfolProbes.size() == 1 && tfolProbes[0].markers == FNTECH2_MARKER_TFOL);

    const stdfs::path q2testDir = scratch / "Q2TEST";
    MakeQuake2Test(q2testDir);

    const stdfs::path aqtionDir = scratch / "AQtion";
    MakeAqtion(aqtionDir);
    const auto aqProbes = ProbeFolder(aqtionDir);
    CHECK(aqProbes.size() == 1 && aqProbes[0].markers == FNTECH2_MARKER_AQTION);

    const stdfs::path ddayDir = scratch / "DDayNormandy";
    MakeDDay(ddayDir);
    const auto ddayProbes = ProbeFolder(ddayDir);
    CHECK(ddayProbes.size() == 1 && ddayProbes[0].markers == FNTECH2_MARKER_DDAY);

    const stdfs::path q1Dir = scratch / "Quake";
    MakeQuake1(q1Dir);
    MakeQuake1RE(q1Dir / "rerelease");
    WriteText(q1Dir / "hipnotic" / "pak0.pak", "PACK");
    const auto q1Probes = ProbeFolder(q1Dir);
    CHECK(q1Probes.size() == 2);

    // Classic Quake install with companion qw/ directory or glqwcl.exe surfaces BOTH q1 and qw cards.
    const stdfs::path q1QwDir = scratch / "QuakeWithQW";
    MakeQuake1(q1QwDir);
    WriteText(q1QwDir / "qw" / "qwprogs.dat", "QWQC");
    const auto q1QwProbes = ProbeFolder(q1QwDir);
    CHECK(q1QwProbes.size() == 1 && (q1QwProbes[0].markers & FNTECH2_MARKER_Q1));
    Candidate q1QwCand;
    q1QwCand.path = q1QwDir;
    q1QwCand.store = Store::Local;
    const auto q1QwInstalls = InstallationsFromProbe(q1QwProbes[0], q1QwCand);
    CHECK(q1QwInstalls.size() == 2);
    bool saw_q1_card = false;
    bool saw_qw_card = false;
    for (const auto &inst : q1QwInstalls) {
        if (!inst.modes.empty() && inst.modes[0] && inst.modes[0]->id == FNTECH2_PROFILE_Q1) saw_q1_card = true;
        if (!inst.modes.empty() && inst.modes[0] && inst.modes[0]->id == FNTECH2_PROFILE_QW) saw_qw_card = true;
    }
    CHECK(saw_q1_card && saw_qw_card);

    // Classic Hexen II install with companion hw/ directory surfaces BOTH hexen2 and hw cards.
    const stdfs::path h2HwDir = scratch / "Hexen2WithHW";
    WritePak(h2HwDir / "data1" / "pak0.pak", {
        { "strings.txt", "Hexen II" },
        { "progs.dat", "H2QC" },
        { "maps/demo1.bsp", "BSP" },
    });
    WriteText(h2HwDir / "hw" / "hwprogs.dat", "HWQC");
    const auto h2HwProbes = ProbeFolder(h2HwDir);
    CHECK(h2HwProbes.size() == 1 && (h2HwProbes[0].markers & FNTECH2_MARKER_HEXEN2));
    Candidate h2HwCand;
    h2HwCand.path = h2HwDir;
    h2HwCand.store = Store::Local;
    const auto h2HwInstalls = InstallationsFromProbe(h2HwProbes[0], h2HwCand);
    CHECK(h2HwInstalls.size() == 2);
    bool saw_h2_card = false;
    bool saw_hw_card = false;
    for (const auto &inst : h2HwInstalls) {
        if (!inst.modes.empty() && inst.modes[0] && inst.modes[0]->id == FNTECH2_PROFILE_HEXEN2) saw_h2_card = true;
        if (!inst.modes.empty() && inst.modes[0] && inst.modes[0]->id == FNTECH2_PROFILE_HEXENWORLD) saw_hw_card = true;
    }
    CHECK(saw_h2_card && saw_hw_card);

    const stdfs::path pb2Dir = scratch / "Paintball2";
    MakePaintball2(pb2Dir);
    const auto pb2Probes = ProbeFolder(pb2Dir);
    CHECK(pb2Probes.size() == 1 && pb2Probes[0].markers == FNTECH2_MARKER_PAINTBALL2);

    const stdfs::path kpDir = scratch / "Kingpin";
    MakeKingpin(kpDir);
    const auto kpProbes = ProbeFolder(kpDir);
    CHECK(kpProbes.size() == 1 && kpProbes[0].markers == FNTECH2_MARKER_KINGPIN);

    const stdfs::path sinDir = scratch / "SiN 1";
    MakeSiN(sinDir);
    const auto sinProbes = ProbeFolder(sinDir);
    CHECK(sinProbes.size() == 1 && sinProbes[0].markers == FNTECH2_MARKER_SIN);

    const stdfs::path h2Dir = scratch / "Heretic II";
    MakeHeretic2(h2Dir);
    const auto h2Probes = ProbeFolder(h2Dir);
    CHECK(h2Probes.size() == 1 && h2Probes[0].markers == FNTECH2_MARKER_HERETIC2);

    const stdfs::path dkDir = scratch / "Daikatana";
    {
        std::vector<unsigned char> data = { 'P', 'A', 'C', 'K', 0,0,0,0, 0,0,0,0 };
        const std::pair<std::string, std::string> ents[2] = {
            { "pics/dkchars.pcx", "PCX" },
            { "maps/e1m1a.bsp", "IBSP" },
        };
        uint32_t ofs[2], len[2];
        for (int i = 0; i < 2; ++i) {
            ofs[i] = static_cast<uint32_t>(data.size());
            len[i] = static_cast<uint32_t>(ents[i].second.size());
            data.insert(data.end(), ents[i].second.begin(), ents[i].second.end());
        }
        const uint32_t dir_ofs = static_cast<uint32_t>(data.size());
        const uint32_t dir_len = 2u * 72u;
        for (int i = 0; i < 2; ++i) {
            unsigned char rec[72] = {};
            std::memcpy(rec, ents[i].first.data(), ents[i].first.size());
            rec[56] = static_cast<unsigned char>(ofs[i] & 0xFFu);
            rec[57] = static_cast<unsigned char>((ofs[i] >> 8) & 0xFFu);
            rec[60] = static_cast<unsigned char>(len[i] & 0xFFu);
            rec[64] = rec[60];
            data.insert(data.end(), rec, rec + 72);
        }
        data[4] = static_cast<unsigned char>(dir_ofs & 0xFFu);
        data[5] = static_cast<unsigned char>((dir_ofs >> 8) & 0xFFu);
        data[8] = static_cast<unsigned char>(dir_len & 0xFFu);
        data[9] = static_cast<unsigned char>((dir_len >> 8) & 0xFFu);
        std::error_code ec;
        stdfs::create_directories(dkDir / "data", ec);
        std::ofstream pak(dkDir / "data" / "pak1.pak", std::ios::binary | std::ios::trunc);
        pak.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
        WriteText(dkDir / "dlls" / "physics.dll", "MZ");
    }
    const auto dkProbes = ProbeFolder(dkDir);
    CHECK(dkProbes.size() == 1 && dkProbes[0].markers == FNTECH2_MARKER_DAIKATANA);

    const stdfs::path anoxDir = scratch / "Anachronox";
    WriteAdat(anoxDir / "ANOXDATA" / "MAPS.dat", {
        { "demo_whitendon.bsp", "IBSP" },
        { "demo_levant.bsp", "IBSP" },
    });
    const auto anoxProbes = ProbeFolder(anoxDir);
    CHECK(anoxProbes.size() == 1 && anoxProbes[0].markers == FNTECH2_MARKER_ANACHRONOX);

    const stdfs::path ufoDir = scratch / "UFOAI-2.5";
    WriteZip(ufoDir / "base" / "0ufos.pk3", {
        { "ufos/campaign.ufo", "campaign main {}\n" },
        { "ufos/weapons.ufo", "item assault {}\n" },
    });
    const auto ufoProbes = ProbeFolder(ufoDir);
    CHECK(ufoProbes.size() == 1 && ufoProbes[0].markers == FNTECH2_MARKER_UFOAI);

    DiscoveryOptions opts;
    opts.scanStores = false;
    opts.scanCommonFolders = false;
    opts.searchFolders = { scratch };
    const DiscoveryResult res = Discover(opts);
    CHECK(!res.cancelled);
    CHECK(FindGroup(res.installations, "q1") != nullptr);
    CHECK(FindGroup(res.installations, "q1re") != nullptr);
    CHECK(FindGroup(res.installations, "q2") != nullptr);
    CHECK(FindGroup(res.installations, "q2-demo") != nullptr);
    CHECK(FindGroup(res.installations, "q2re") != nullptr);
    CHECK(FindGroup(res.installations, "q2-test") != nullptr);
    CHECK(FindGroup(res.installations, "gravitybone") != nullptr);
    CHECK(FindGroup(res.installations, "tfol") != nullptr);
    CHECK(FindGroup(res.installations, "aqtion") != nullptr);
    CHECK(FindGroup(res.installations, "dday") != nullptr);
    CHECK(FindGroup(res.installations, "paintball2") != nullptr);
    CHECK(FindGroup(res.installations, "kingpin") != nullptr);
    CHECK(FindGroup(res.installations, "sin") != nullptr);
    CHECK(FindGroup(res.installations, "heretic2") != nullptr);
    CHECK(FindGroup(res.installations, "daikatana") != nullptr);
    CHECK(FindGroup(res.installations, "anachronox") != nullptr);
    CHECK(FindGroup(res.installations, "ufoai") != nullptr);

    const Installation *sinInst = FindGroup(res.installations, "sin");
    const auto sinMods = FindMods(*sinInst, Com_GameManagerFindProfile("sin"));
    CHECK(sinMods.size() == 1 && sinMods[0] == "2015");
    const auto sinMaps = FindMaps(*sinInst, Com_GameManagerFindProfile("sin"), "");
    CHECK(std::find(sinMaps.begin(), sinMaps.end(), "silo") != sinMaps.end());

    const Installation *dkInst = FindGroup(res.installations, "daikatana");
    CHECK(dkInst != nullptr);
    const auto dkMods = FindMods(*dkInst, Com_GameManagerFindProfile("daikatana"));
    CHECK(std::find(dkMods.begin(), dkMods.end(), "dlls") == dkMods.end());
    const auto dkMaps = FindMaps(*dkInst, Com_GameManagerFindProfile("daikatana"), "");
    CHECK(std::find(dkMaps.begin(), dkMaps.end(), "e1m1a") != dkMaps.end());

    const Installation *anoxInst = FindGroup(res.installations, "anachronox");
    CHECK(anoxInst != nullptr);
    const auto anoxMaps = FindMaps(*anoxInst, Com_GameManagerFindProfile("anachronox"), "");
    CHECK(std::find(anoxMaps.begin(), anoxMaps.end(), "demo_whitendon") != anoxMaps.end());
    CHECK(std::find(anoxMaps.begin(), anoxMaps.end(), "demo_levant") != anoxMaps.end());

    const Installation *q1Inst = FindGroup(res.installations, "q1");
    const auto q1Mods = FindMods(*q1Inst, Com_GameManagerFindProfile("q1"));
    CHECK(q1Mods.size() == 1 && q1Mods[0] == "hipnotic");

    const Installation *q2Inst = FindGroup(res.installations, "q2");
    const Installation *q2reInst = FindGroup(res.installations, "q2re");
    CHECK(q2Inst != nullptr);
    CHECK(q2reInst != nullptr);
    const auto mods = FindMods(*q2Inst, Com_GameManagerFindProfile("q2"));
    CHECK(mods.size() == 2);
    CHECK(std::find(mods.begin(), mods.end(), "xatrix") != mods.end());
    CHECK(std::find(mods.begin(), mods.end(), "rogue") != mods.end());

    // Map discovery across loose BSP + .pak + .pkz (mod maps sorted ahead of base maps).
    const auto xatrixMaps = FindMaps(*q2Inst, Com_GameManagerFindProfile("q2"), "xatrix");
    CHECK(std::find(xatrixMaps.begin(), xatrixMaps.end(), "xswamp") != xatrixMaps.end());
    CHECK(std::find(xatrixMaps.begin(), xatrixMaps.end(), "xcustom") != xatrixMaps.end());
    CHECK(std::find(xatrixMaps.begin(), xatrixMaps.end(), "xloose") != xatrixMaps.end());
    CHECK(std::find(xatrixMaps.begin(), xatrixMaps.end(), "base1") != xatrixMaps.end());

    // Dual-architecture unified Windows bundle dispatch (win64 + win32 under one launcher dir).
#ifdef _WIN32
    const stdfs::path unifiedDir = scratch / "unified-launcher";
    WritePeBinary(unifiedDir / "win64" / "fntech2.exe", 0x8664u);
    WritePeBinary(unifiedDir / "win64" / "fntech2.ded.exe", 0x8664u);
    WritePeBinary(unifiedDir / "win32" / "fntech2.exe", 0x014cu);
    WritePeBinary(unifiedDir / "win32" / "fntech2.ded.exe", 0x014cu);

    const EngineBinaries unifiedBins = DiscoverEngineBinaries(unifiedDir);
    CHECK(unifiedBins.HasClient() && unifiedBins.HasDedicated());
    CHECK(unifiedBins.FindForArch(FNTECH2_ARCH_X64) != nullptr);
    CHECK(unifiedBins.FindForArch(FNTECH2_ARCH_X86) != nullptr);

    ResolvedEngine resolved;
    std::string reason;
    // q2re auto-dispatches win64
    CHECK(ResolveEngineFor(unifiedBins, Com_GameManagerFindProfile("q2re"), q2reInst, "", false, &resolved, &reason));
    CHECK(resolved.arch == FNTECH2_ARCH_X64 && resolved.archTag == "x64");
    CHECK(fs::ToUtf8(resolved.executable).find("win64") != std::string::npos);
    // classic q2 auto-dispatches win32
    CHECK(ResolveEngineFor(unifiedBins, Com_GameManagerFindProfile("q2"), q2Inst, "xatrix", false, &resolved, &reason));
    CHECK(resolved.arch == FNTECH2_ARCH_X86 && resolved.archTag == "x86");
    CHECK(fs::ToUtf8(resolved.executable).find("win32") != std::string::npos);
    // q1 (QuakeC VM) works on either and tags as QuakeC
    CHECK(ResolveEngineFor(unifiedBins, Com_GameManagerFindProfile("q1"), q1Inst, "", false, &resolved, &reason));
    CHECK(resolved.archTag == "QuakeC");
    // heretic2, kingpin, sin, and ufoai auto-dispatch win32
    const Installation *h2Inst = FindGroup(res.installations, "heretic2");
    CHECK(h2Inst != nullptr);
    CHECK(ResolveEngineFor(unifiedBins, Com_GameManagerFindProfile("heretic2"), h2Inst, "", false, &resolved, &reason));
    CHECK(resolved.arch == FNTECH2_ARCH_X86 && resolved.archTag == "x86");
    CHECK(fs::ToUtf8(resolved.executable).find("win32") != std::string::npos);

    const Installation *kpInst = FindGroup(res.installations, "kingpin");
    CHECK(kpInst != nullptr);
    CHECK(ResolveEngineFor(unifiedBins, Com_GameManagerFindProfile("kingpin"), kpInst, "", false, &resolved, &reason));
    CHECK(resolved.arch == FNTECH2_ARCH_X86 && resolved.archTag == "x86");
    CHECK(fs::ToUtf8(resolved.executable).find("win32") != std::string::npos);

    CHECK(sinInst != nullptr);
    CHECK(ResolveEngineFor(unifiedBins, Com_GameManagerFindProfile("sin"), sinInst, "", false, &resolved, &reason));
    CHECK(resolved.arch == FNTECH2_ARCH_X86 && resolved.archTag == "x86");
    CHECK(fs::ToUtf8(resolved.executable).find("win32") != std::string::npos);

    const Installation *ufoInst = FindGroup(res.installations, "ufoai");
    CHECK(ufoInst != nullptr);
    CHECK(ResolveEngineFor(unifiedBins, Com_GameManagerFindProfile("ufoai"), ufoInst, "", false, &resolved, &reason));
    CHECK(resolved.arch == FNTECH2_ARCH_X86 && resolved.archTag == "x86");
    CHECK(fs::ToUtf8(resolved.executable).find("win32") != std::string::npos);

    // daikatana (built-in clean-room runtime) works on either and tags as Native
    CHECK(ResolveEngineFor(unifiedBins, Com_GameManagerFindProfile("daikatana"), dkInst, "", false, &resolved, &reason));
    CHECK(resolved.archTag == "Native");

    // anachronox (built-in GPL runtime) works on either and tags as Built-in
    CHECK(ResolveEngineFor(unifiedBins, Com_GameManagerFindProfile("anachronox"), anoxInst, "", false, &resolved, &reason));
    CHECK(resolved.archTag == "Built-in");

    // sof (Built-in clean-room runtime) works on either x64 or x86 and tags as Built-in
    const stdfs::path sofRoot = scratch / "sof-root";
    WritePak(sofRoot / "base" / "pak0.pak", {
        { "maps/tsr1.bsp", "IBSP" },
        { "maps/dm/nycdm1.bsp", "IBSP" },
        { "pics/interface2/frame_health.m32", "M32" },
        { "ghoul/weapon/inview/pistol1/pistol1.ghb", "GHB" },
    });
    const std::vector<ProbedRoot> sofProbes = ProbeFolder(sofRoot);
    CHECK(sofProbes.size() == 1 && (sofProbes[0].markers & FNTECH2_MARKER_SOF) != 0u);
    CHECK(ResolveEngineFor(unifiedBins, Com_GameManagerFindProfile("sof"), nullptr, "", false, &resolved, &reason));
    CHECK(resolved.archTag == "Built-in");

    // Single-arch launcher honestly rejects opposite-arch retail profiles.
    const stdfs::path x64OnlyDir = scratch / "x64-only-launcher";
    WritePeBinary(x64OnlyDir / "fntech2.exe", 0x8664u);
    const EngineBinaries x64OnlyBins = DiscoverEngineBinaries(x64OnlyDir);
    CHECK(ResolveEngineFor(x64OnlyBins, Com_GameManagerFindProfile("q2re"), q2reInst, "", false, &resolved, &reason));
    CHECK(!ResolveEngineFor(x64OnlyBins, Com_GameManagerFindProfile("q2"), q2Inst, "", false, &resolved, &reason));
    CHECK(!ResolveEngineFor(x64OnlyBins, Com_GameManagerFindProfile("heretic2"), h2Inst, "", false, &resolved, &reason));
    CHECK(!ResolveEngineFor(x64OnlyBins, Com_GameManagerFindProfile("kingpin"), kpInst, "", false, &resolved, &reason));
    CHECK(!ResolveEngineFor(x64OnlyBins, Com_GameManagerFindProfile("sin"), sinInst, "", false, &resolved, &reason));
    CHECK(!ResolveEngineFor(x64OnlyBins, Com_GameManagerFindProfile("ufoai"), ufoInst, "", false, &resolved, &reason));
    CHECK(!reason.empty());

    // Hexen II (HexenC bytecode) is architecture-neutral and launches on 64-bit engines directly.
    Installation hx2Inst;
    hx2Inst.title = FNTECH2_TITLE_HEXEN2;
    hx2Inst.group = "hexen2";
    hx2Inst.root = scratch / "hexen2_fake";
    hx2Inst.rootUtf8 = hx2Inst.root.u8string();
    CHECK(ResolveEngineFor(x64OnlyBins, Com_GameManagerFindProfile("hexen2"), &hx2Inst, "", false, &resolved, &reason));
    CHECK(resolved.archTag == "HexenC");
    CHECK(ModDisplayName("portals").find("Portal of Praevus") != std::string::npos);

    // QuakeWorld (qwprogs.dat QuakeC bytecode) is architecture-neutral and launches on 64-bit engines directly.
    Installation qwInst;
    qwInst.title = FNTECH2_TITLE_QUAKEWORLD;
    qwInst.group = "qw";
    qwInst.root = scratch / "qw_fake";
    qwInst.rootUtf8 = qwInst.root.u8string();
    CHECK(ResolveEngineFor(x64OnlyBins, Com_GameManagerFindProfile("qw"), &qwInst, "", false, &resolved, &reason));
    CHECK(resolved.archTag == "QuakeC");

    // HexenWorld (hwprogs.dat HexenC bytecode) is architecture-neutral and launches on 64-bit engines directly.
    Installation hwInst;
    hwInst.title = FNTECH2_TITLE_HEXENWORLD;
    hwInst.group = "hw";
    hwInst.root = scratch / "hw_fake";
    hwInst.rootUtf8 = hwInst.root.u8string();
    CHECK(ResolveEngineFor(x64OnlyBins, Com_GameManagerFindProfile("hw"), &hwInst, "", false, &resolved, &reason));
    CHECK(resolved.archTag == "HexenC");
#endif
}

void TestLaunchAndSettings(const stdfs::path &scratch)
{
    LaunchRequest req;
    req.profile = Com_GameManagerFindProfile("gravitybone");
    req.basePath = "E:\\SteamLibrary\\steamapps\\common\\gravitybone\\";
    req.arguments = "+set vid_fullscreen 0";
    std::vector<std::string> args;
    std::string error;
    CHECK(BuildArguments(req, args, &error));
    CHECK(JoinCommandLine(args) ==
          "+set com_gameProfile gravitybone +set basedir E:\\SteamLibrary\\steamapps\\common\\gravitybone +set vid_fullscreen 0");

    req.profile = Com_GameManagerFindProfile("q2");
    req.basePath = "C:\\Program Files (x86)\\Steam\\steamapps\\common\\Quake 2";
    req.mod = "xatrix";
    req.map = "xswamp";
    req.skill = 2;
    req.arguments.clear();
    CHECK(BuildArguments(req, args, &error));
    CHECK(JoinCommandLine(args) ==
          "+set com_gameProfile q2 +set basedir \"C:\\Program Files (x86)\\Steam\\steamapps\\common\\Quake 2\" +set game xatrix +set skill 2 +map xswamp");

    // Reject traversal, command injection ('+'), invalid map names, and out-of-range skill levels.
    req.map = "../evil";
    CHECK(!BuildArguments(req, args, &error) && !error.empty());
    req.map = "base1+quit";
    CHECK(!BuildArguments(req, args, &error) && !error.empty());
    req.map = "xswamp";
    req.skill = 9;
    CHECK(!BuildArguments(req, args, &error) && !error.empty());

    // Windows CRT argument quoting doubles trailing backslashes before closing quote.
    CHECK(JoinCommandLine({ "C:\\My Games\\" }) == "\"C:\\My Games\\\\\"");

    // Per-game display overrides: target monitor, display mode, borderless windowed, renderer, resolution, centering, HDR (CORE-06/07/08).
    req.skill = 2;
    req.displayIndex = 1;
    req.displayMode = 0;
    req.noborder = 1;
    req.renderer = "vulkan";
    req.resolution = "1920x1080";
    req.centerWindow = 1;
    req.hdr = 2;
    CHECK(BuildArguments(req, args, &error));
    CHECK(JoinCommandLine(args) ==
          "+set com_gameProfile q2 +set basedir \"C:\\Program Files (x86)\\Steam\\steamapps\\common\\Quake 2\" +set game xatrix +set skill 2 +set vid_display 1 +set vid_fullscreen 0 +set r_noborder 1 +set r_renderer vulkan +set vid_geometry 1920x1080 +set r_centerWindow 1 +set r_hdrDisplay 2 +map xswamp");

    // Borderless fullscreen keeps r_renderer and r_hdrDisplay while omitting windowed-only flags (r_noborder, vid_geometry, r_centerWindow).
    req.displayMode = 1;
    CHECK(BuildArguments(req, args, &error));
    CHECK(JoinCommandLine(args) ==
          "+set com_gameProfile q2 +set basedir \"C:\\Program Files (x86)\\Steam\\steamapps\\common\\Quake 2\" +set game xatrix +set skill 2 +set vid_display 1 +set vid_fullscreen 1 +set r_renderer vulkan +set r_hdrDisplay 2 +map xswamp");

    // Reject out-of-range or malformed display overrides.
    req.displayMode = 5;
    CHECK(!BuildArguments(req, args, &error) && !error.empty());
    req.displayMode = 0;
    req.displayIndex = 99;
    CHECK(!BuildArguments(req, args, &error) && !error.empty());
    req.displayIndex = 0;
    req.noborder = 3;
    CHECK(!BuildArguments(req, args, &error) && !error.empty());
    req.noborder = -1;
    req.renderer = "direct3d12";
    CHECK(!BuildArguments(req, args, &error) && !error.empty());
    req.renderer = "opengl";
    req.resolution = "1920x1080+0+0";
    CHECK(!BuildArguments(req, args, &error) && !error.empty());
    req.resolution = "100x100";
    CHECK(!BuildArguments(req, args, &error) && !error.empty());
    req.resolution = "2560x1440";
    req.centerWindow = 2;
    CHECK(!BuildArguments(req, args, &error) && !error.empty());
    req.centerWindow = 0;
    req.hdr = 3;
    CHECK(!BuildArguments(req, args, &error) && !error.empty());
    req.hdr = -2;
    CHECK(!BuildArguments(req, args, &error) && !error.empty());
    req.hdr = 0;
    CHECK(BuildArguments(req, args, &error));
    CHECK(std::string(DisplayHdrName(-1)) == "Engine default");
    CHECK(std::string(DisplayHdrName(0)) == "Off (SDR)");
    CHECK(std::string(DisplayHdrName(1)) == "Force HDR");
    CHECK(std::string(DisplayHdrName(2)) == "Auto (OS HDR)");
    CHECK(IsValidRendererOverride("opengl") && IsValidRendererOverride("vulkan") && !IsValidRendererOverride("software"));
    CHECK(IsValidDisplayResolution("1920x1080") && !IsValidDisplayResolution("bad"));

    Settings s;
    s.theme = Theme::Dark;
    s.afterLaunch = AfterLaunch::Minimize;
    s.searchFolders = { "E:\\Games" };
    s.installations["q2|q2"].mod = "xatrix";
    s.installations["q2|q2"].map = "xswamp";
    s.installations["q2|q2"].skill = 2;
    s.installations["q2|q2"].displayMode = 0;
    s.installations["q2|q2"].displayIndex = 1;
    s.installations["q2|q2"].noborder = 1;
    s.installations["q2|q2"].renderer = "vulkan";
    s.installations["q2|q2"].resolution = "1920x1080";
    s.installations["q2|q2"].centerWindow = 1;
    s.installations["q2|q2"].hdr = 2;
    SaveCurrentModPreset(s.installations["q2|q2"]);
    SwitchModPreset(s.installations["q2|q2"], "rogue");
    s.installations["q2|q2"].displayMode = 1;
    s.installations["q2|q2"].displayIndex = 0;
    s.installations["q2|q2"].renderer = "opengl";
    s.installations["q2|q2"].resolution.clear();
    s.installations["q2|q2"].centerWindow = 0;
    s.installations["q2|q2"].hdr = 0;
    SaveCurrentModPreset(s.installations["q2|q2"]);
    SwitchModPreset(s.installations["q2|q2"], "xatrix");
    CHECK(s.installations["q2|q2"].displayMode == 0 && s.installations["q2|q2"].displayIndex == 1 && s.installations["q2|q2"].noborder == 1);
    CHECK(s.installations["q2|q2"].renderer == "vulkan" && s.installations["q2|q2"].resolution == "1920x1080" && s.installations["q2|q2"].centerWindow == 1 && s.installations["q2|q2"].hdr == 2);
    const stdfs::path cfg = scratch / "launcher.json";
    CHECK(SaveSettings(cfg, s, &error));
    Settings loaded;
    CHECK(LoadSettings(cfg, loaded, &error) && error.empty());
    CHECK(loaded.theme == Theme::Dark && loaded.afterLaunch == AfterLaunch::Minimize);
    CHECK(loaded.searchFolders.size() == 1 && loaded.searchFolders[0] == "E:\\Games");
    CHECK(loaded.installations["q2|q2"].mod == "xatrix");
    CHECK(loaded.installations["q2|q2"].map == "xswamp");
    CHECK(loaded.installations["q2|q2"].skill == 2);
    CHECK(loaded.installations["q2|q2"].displayMode == 0);
    CHECK(loaded.installations["q2|q2"].displayIndex == 1);
    CHECK(loaded.installations["q2|q2"].noborder == 1);
    CHECK(loaded.installations["q2|q2"].renderer == "vulkan");
    CHECK(loaded.installations["q2|q2"].resolution == "1920x1080");
    CHECK(loaded.installations["q2|q2"].centerWindow == 1);
    CHECK(loaded.installations["q2|q2"].hdr == 2);
    SwitchModPreset(loaded.installations["q2|q2"], "rogue");
    CHECK(loaded.installations["q2|q2"].displayMode == 1 && loaded.installations["q2|q2"].displayIndex == 0);
    CHECK(loaded.installations["q2|q2"].renderer == "opengl" && loaded.installations["q2|q2"].resolution.empty() && loaded.installations["q2|q2"].centerWindow == 0 && loaded.installations["q2|q2"].hdr == 0);

    WriteText(cfg, "{ broken");
    CHECK(!LoadSettings(cfg, loaded, &error) && !error.empty());
    stdfs::path backup = cfg;
    backup += ".bad";
    CHECK(fs::IsRegularFile(backup));
}

void TestZaeroAndJuggernaut(const stdfs::path &scratch)
{
    const fntech2_game_profile_t *q2 = Com_GameManagerFindProfile("q2");
    CHECK(q2 != nullptr);

    // Display names for Zaero, ZaeREo, and all common Juggernaut installation folders.
    CHECK(ModDisplayName("zaero", q2) == "Zaero (zaero)");
    CHECK(ModDisplayName("zaereo", q2) == "ZaeREo (zaereo)");
    CHECK(ModDisplayName("juggernaut", q2) == "Juggernaut: The New Story (juggernaut)");
    CHECK(ModDisplayName("jugfull", q2) == "Juggernaut: The New Story (jugfull)");
    CHECK(ModDisplayName("jugg", q2) == "Juggernaut: The New Story (jugg)");
    CHECK(ModDisplayName("jug", q2) == "Juggernaut: The New Story (jug)");
    CHECK(ModDisplayName("canopy", q2) == "Juggernaut: The New Story (canopy)");

    // Build a classic Q2 install containing Zaero + Juggernaut (jugfull) + KMQuake2-only zaero_kmq2.
    const stdfs::path q2Root = scratch / "q2-expansions";
    MakeQuake2(q2Root);
    WritePak(q2Root / "zaero" / "pak0.pak", {
        { "maps/zboss.bsp", "x" },
        { "maps/zdef1.bsp", "x" },
        { "maps/zbase2.bsp", "x" },
        { "maps/zbase1.bsp", "x" },
        { "maps/ztomb1.bsp", "x" },
    });
    WritePak(q2Root / "zaero" / "pak2.pak", {
        { "maps/zdm6.bsp", "x" },
        { "maps/zdm1.bsp", "x" },
    });
    WritePak(q2Root / "jugfull" / "pak0.pak", {
        { "maps/jug13.bsp", "x" },
        { "maps/jug19.bsp", "x" },
        { "maps/base1.bsp", "x" },
        { "maps/jug21.bsp", "x" },
        { "maps/jug9.bsp", "x" },
        { "maps/jug2.bsp", "x" },
        { "maps/jdm5.bsp", "x" },
        { "maps/jdm1.bsp", "x" },
    });
    WritePak(q2Root / "zaero_kmq2" / "pak0.pak", {
        { "maps/zbase1.bsp", "x" },
    });

    // Adding Zaero & Juggernaut must keep profile detection unambiguous as classic q2.
    const auto probes = ProbeFolder(q2Root);
    CHECK(probes.size() == 1);
    const auto installs = InstallationsFromProbe(probes.front(), Candidate{ q2Root, Store::Local, {}, {}, {} });
    CHECK(installs.size() == 1 && installs.front().group == "q2");
    const Installation &inst = installs.front();

    // Picking expansion subfolders manually climbs out to the parent Q2 install root.
    const auto zaeroProbe = ManualProbeOrder(q2Root / "zaero");
    CHECK(zaeroProbe.size() == 2 && zaeroProbe[1] == q2Root);
    const auto jugProbe = ManualProbeOrder(q2Root / "jugfull");
    CHECK(jugProbe.size() == 2 && jugProbe[1] == q2Root);

    // Mod discovery finds zaero and jugfull cleanly.
    const auto mods = FindMods(inst, q2);
    CHECK(std::find(mods.begin(), mods.end(), "zaero") != mods.end());
    CHECK(std::find(mods.begin(), mods.end(), "jugfull") != mods.end());

    // Campaign map sorting for Zaero (zbase1..zboss, zdm1..zdm6, then base maps).
    const auto zaeroMaps = FindMaps(inst, q2, "zaero");
    CHECK(zaeroMaps.size() >= 7);
    CHECK(zaeroMaps[0] == "zbase1");
    CHECK(zaeroMaps[1] == "zbase2");
    CHECK(zaeroMaps[2] == "zdef1");
    CHECK(zaeroMaps[3] == "ztomb1");
    CHECK(zaeroMaps[4] == "zboss");
    CHECK(zaeroMaps[5] == "zdm1");
    CHECK(zaeroMaps[6] == "zdm6");

    // Campaign map sorting for Juggernaut (base1, jug2, jug9, jug13, jug19, jug21, jdm1, jdm5, then base maps).
    const auto jugMaps = FindMaps(inst, q2, "jugfull");
    CHECK(jugMaps.size() >= 8);
    CHECK(jugMaps[0] == "base1");
    CHECK(jugMaps[1] == "jug2");
    CHECK(jugMaps[2] == "jug9");
    CHECK(jugMaps[3] == "jug13");
    CHECK(jugMaps[4] == "jug19");
    CHECK(jugMaps[5] == "jug21");
    CHECK(jugMaps[6] == "jdm1");
    CHECK(jugMaps[7] == "jdm5");

#ifdef _WIN32
    // Verify multi-arch engine dispatch across retail Zaero (x86), x64 Zaero,
    // data-only Juggernaut (inherits baseq2), and KMQuake2 ABI rejection.
    WritePeBinary(q2Root / "baseq2" / "gamex86.dll", 0x014cu);
    WritePeBinary(q2Root / "zaero" / "gamex86.dll", 0x014cu);
    WritePeBinary(q2Root / "zaero_kmq2" / "kmq2gamex64.dll", 0x8664u);

    const stdfs::path dualDir = scratch / "exp-dual-launcher";
    WritePeBinary(dualDir / "win64" / "fntech2.exe", 0x8664u);
    WritePeBinary(dualDir / "win32" / "fntech2.exe", 0x014cu);
    const EngineBinaries dualBins = DiscoverEngineBinaries(dualDir);

    ResolvedEngine resolved;
    std::string reason;
    // Retail Zaero (x86 DLL) -> win32
    CHECK(ResolveEngineFor(dualBins, q2, &inst, "zaero", false, &resolved, &reason));
    CHECK(resolved.arch == FNTECH2_ARCH_X86);
    // Data-only Juggernaut inherits baseq2/gamex86.dll -> win32
    CHECK(ResolveEngineFor(dualBins, q2, &inst, "jugfull", false, &resolved, &reason));
    CHECK(resolved.arch == FNTECH2_ARCH_X86);

    // x64-only launcher MUST NOT treat zaero_kmq2/kmq2gamex64.dll as a valid classic q2 x64 module.
    const stdfs::path x64Dir = scratch / "exp-x64-only";
    WritePeBinary(x64Dir / "fntech2.exe", 0x8664u);
    const EngineBinaries x64Bins = DiscoverEngineBinaries(x64Dir);
    CHECK(!ResolveEngineFor(x64Bins, q2, &inst, "zaero_kmq2", false, &resolved, &reason));
    CHECK(!reason.empty());

    // Once a genuine classic 64-bit gamex86_64.dll is present in zaero/, win64 is preferred for zaero.
    WritePeBinary(q2Root / "zaero" / "gamex86_64.dll", 0x8664u);
    CHECK(ResolveEngineFor(x64Bins, q2, &inst, "zaero", false, &resolved, &reason));
    CHECK(resolved.arch == FNTECH2_ARCH_X64);
#endif
}

void WriteBytes(const stdfs::path &path, const char *data, std::size_t len)
{
    WriteText(path, std::string(data, len));
}

void WriteStoredZip(const stdfs::path &zipPath, const std::vector<std::pair<std::string, std::string>> &files)
{
    std::error_code ec;
    stdfs::create_directories(zipPath.parent_path(), ec);
    std::vector<std::uint8_t> out;
    auto push16 = [&](std::uint16_t v) { out.push_back(v & 0xffu); out.push_back((v >> 8) & 0xffu); };
    auto push32 = [&](std::uint32_t v) {
        out.push_back(v & 0xffu); out.push_back((v >> 8) & 0xffu);
        out.push_back((v >> 16) & 0xffu); out.push_back((v >> 24) & 0xffu);
    };
    struct Rec { std::string name; std::uint32_t size; std::uint32_t off; };
    std::vector<Rec> recs;
    for (const auto &[name, body] : files) {
        std::uint32_t off = static_cast<std::uint32_t>(out.size());
        push32(0x04034b50u); push16(20); push16(0); push16(0); push16(0); push16(0);
        push32(0); push32(static_cast<std::uint32_t>(body.size())); push32(static_cast<std::uint32_t>(body.size()));
        push16(static_cast<std::uint16_t>(name.size())); push16(0);
        out.insert(out.end(), name.begin(), name.end());
        out.insert(out.end(), body.begin(), body.end());
        recs.push_back({ name, static_cast<std::uint32_t>(body.size()), off });
    }
    std::uint32_t cdOff = static_cast<std::uint32_t>(out.size());
    for (const Rec &r : recs) {
        push32(0x02014b50u); push16(20); push16(20); push16(0); push16(0); push16(0); push16(0);
        push32(0); push32(r.size); push32(r.size);
        push16(static_cast<std::uint16_t>(r.name.size())); push16(0); push16(0);
        push16(0); push16(0); push32(0); push32(r.off);
        out.insert(out.end(), r.name.begin(), r.name.end());
    }
    std::uint32_t cdSize = static_cast<std::uint32_t>(out.size()) - cdOff;
    push32(0x06054b50u); push16(0); push16(0);
    push16(static_cast<std::uint16_t>(recs.size())); push16(static_cast<std::uint16_t>(recs.size()));
    push32(cdSize); push32(cdOff); push16(0);
    std::ofstream f(zipPath, std::ios::binary | std::ios::trunc);
    CHECK(f.good());
    f.write(reinterpret_cast<const char *>(out.data()), std::streamsize(out.size()));
    CHECK(f.good());
}

void TestDragDropModsPresetsAndCompanionModules(const stdfs::path &scratch)
{
    const fntech2_game_profile_t *q2 = Com_FindGameProfile("q2");
    CHECK(q2 != nullptr);

    const stdfs::path retailRoot = scratch / "uxln08-retail-q2";
    const stdfs::path userHome = scratch / "uxln08-user-home";
    std::error_code ec;
    stdfs::create_directories(retailRoot / "baseq2", ec);
    WriteBytes(retailRoot / "baseq2" / "pak0.pak", "PACK\x0c\x00\x00\x00\x00\x00\x00\x00", 12);

    // 1. Safe drag-and-drop .pk3 installs strictly into userHome (never touches retailRoot)
    const stdfs::path dropPk3 = scratch / "drops" / "my_cool_mod.pk3";
    WriteBytes(dropPk3, "PK\x05\x06\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00", 22);
    CHECK(IsDroppableModPayload(dropPk3));
    std::string installedMod, status;
    CHECK(InstallDroppedMod(dropPk3, q2, userHome, &installedMod, &status));
    CHECK(installedMod == "my_cool_mod");
    CHECK(stdfs::is_regular_file(userHome / "my_cool_mod" / "my_cool_mod.pk3"));
    CHECK(!stdfs::exists(retailRoot / "my_cool_mod"));

    // 2. Safe drag-and-drop .zip with single root directory strips root cleanly
    const stdfs::path goodZip = scratch / "drops" / "zipmod_pkg.zip";
    WriteStoredZip(goodZip, {
        { "arena_mod/maps/arena1.bsp", "IBSP" },
        { "arena_mod/readme.txt", "hello mod" },
    });
    CHECK(IsDroppableModPayload(goodZip));
    CHECK(InstallDroppedMod(goodZip, q2, userHome, &installedMod, &status));
    CHECK(installedMod == "arena_mod");
    CHECK(stdfs::is_regular_file(userHome / "arena_mod" / "maps" / "arena1.bsp"));

    // 2b. Round 8: Single top-level game-asset folder ("maps/") must NOT be stripped
    const stdfs::path mapPackZip = scratch / "drops" / "cool_map_pack.zip";
    WriteStoredZip(mapPackZip, {
        { "maps/dm_cool.bsp", "IBSP" },
    });
    CHECK(InstallDroppedMod(mapPackZip, q2, userHome, &installedMod, &status));
    CHECK(installedMod == "cool_map_pack");
    CHECK(stdfs::is_regular_file(userHome / "cool_map_pack" / "maps" / "dm_cool.bsp"));

    // 2c. Round 8: Archive whose sanitized name collapses to a Windows reserved
    // device name ("c!o!n" -> "con") must fall back to "dropped_mod".
    const stdfs::path reservedZip = scratch / "drops" / "c!o!n.zip";
    WriteStoredZip(reservedZip, {
        { "maps/r8_res.bsp", "IBSP" },
    });
    CHECK(InstallDroppedMod(reservedZip, q2, userHome, &installedMod, &status));
    CHECK(installedMod == "dropped_mod");
    CHECK(stdfs::is_regular_file(userHome / "dropped_mod" / "maps" / "r8_res.bsp"));

    // 3. Path traversal ZIP MUST be rejected before creating anything on disk
    const stdfs::path evilZip = scratch / "drops" / "evil.zip";
    WriteStoredZip(evilZip, {
        { "../escape.txt", "nope" },
    });
    CHECK(!InstallDroppedMod(evilZip, q2, userHome, &installedMod, &status));
    CHECK(!stdfs::exists(userHome / "escape.txt"));
    CHECK(!stdfs::exists(scratch / "escape.txt"));

    // 4. Dropped mod directory installs into userHome; retail root is NOT treated as a droppable mod
    CHECK(!IsDroppableModPayload(retailRoot));
    const stdfs::path dropFolder = scratch / "drops" / "custom_coop";
    stdfs::create_directories(dropFolder / "maps", ec);
    WriteBytes(dropFolder / "maps" / "coop1.bsp", "IBSP", 4);
    CHECK(IsDroppableModPayload(dropFolder));
    CHECK(InstallDroppedMod(dropFolder, q2, userHome, &installedMod, &status));
    CHECK(installedMod == "custom_coop");
    CHECK(stdfs::is_regular_file(userHome / "custom_coop" / "maps" / "coop1.bsp"));

    // FindMods & FindMaps discover the isolated userHome mods without modifying retailRoot
    Installation inst;
    inst.root = retailRoot;
    inst.rootUtf8 = retailRoot.string();
    const auto mods = FindMods(inst, q2, 64, userHome);
    CHECK(std::find(mods.begin(), mods.end(), "my_cool_mod") != mods.end());
    CHECK(std::find(mods.begin(), mods.end(), "arena_mod") != mods.end());
    CHECK(std::find(mods.begin(), mods.end(), "custom_coop") != mods.end());
    const auto maps = FindMaps(inst, q2, "arena_mod", 64, userHome);
    CHECK(std::find(maps.begin(), maps.end(), "arena1") != maps.end());

    // 5. Per-mod launch presets persist across mod switches and JSON round-trip
    Settings s;
    InstallationPrefs &p = s.installations["q2-test"];
    p.mod = "";
    p.map = "base1";
    p.skill = 2;
    p.arguments = "+set vid_fullscreen 0";
    SwitchModPreset(p, "arena_mod");
    CHECK(p.mod == "arena_mod" && p.map.empty() && p.skill == -1);
    p.map = "arena1";
    p.skill = 3;
    p.arguments = "+set deathmatch 1";
    p.useCompanionModule = true;
    p.companionModuleDir = "/opt/user-gpl-mods";
    SaveCurrentModPreset(p);
    SwitchModPreset(p, "");
    CHECK(p.map == "base1" && p.skill == 2 && p.arguments == "+set vid_fullscreen 0");
    SwitchModPreset(p, "arena_mod");
    CHECK(p.map == "arena1" && p.skill == 3 && p.useCompanionModule && p.companionModuleDir == "/opt/user-gpl-mods");

    const std::string jsonText = SerializeSettings(s);
    Settings parsed;
    std::string parseErr;
    CHECK(ParseSettings(jsonText, parsed, &parseErr));
    const auto &pp = parsed.installations.at("q2-test");
    CHECK(pp.useCompanionModule && pp.companionModuleDir == "/opt/user-gpl-mods");
    CHECK(pp.modPresets.count("") == 1 && pp.modPresets.at("").map == "base1");
    CHECK(pp.modPresets.count("arena_mod") == 1 && pp.modPresets.at("arena_mod").map == "arena1");

    // 6. Guided Engine-Only Companion GPL Game-Module discovery & isolated save slot launch args
    const stdfs::path compDir = scratch / "user-companion-gpl";
    stdfs::create_directories(compDir, ec);
#ifdef _WIN32
    WritePeBinary(compDir / "gamex86_64.dll", 0x8664u);
    const stdfs::path x64OnlyLauncher = scratch / "uxln08-x64-launcher";
    WritePeBinary(x64OnlyLauncher / "fntech2.exe", 0x8664u);
    const EngineBinaries x64Only = DiscoverEngineBinaries(x64OnlyLauncher);
#else
    {
        // Minimal valid 64-bit x86_64 ELF header
        unsigned char elf[64] = {};
        elf[0] = 0x7f; elf[1] = 'E'; elf[2] = 'L'; elf[3] = 'F';
        elf[4] = 2; elf[5] = 1; elf[6] = 1;
        elf[18] = 62; elf[19] = 0; // EM_X86_64
        WriteBytes(compDir / "gamex86_64.so", reinterpret_cast<const char *>(elf), sizeof(elf));
        const stdfs::path x64OnlyLauncher = scratch / "uxln08-x64-launcher";
        WriteBytes(x64OnlyLauncher / "fntech2", reinterpret_cast<const char *>(elf), sizeof(elf));
    }
    const EngineBinaries x64Only = DiscoverEngineBinaries(scratch / "uxln08-x64-launcher");
#endif
    const auto foundMods = DiscoverCompanionGplModules(q2, { compDir });
    CHECK(!foundMods.empty());
    CHECK(foundMods.front().arch == FNTECH2_ARCH_X64);

    // Multi-entry FNTECH2_GAMELIB_DIR splitting and strict classic-only Yamagi isolation
    const stdfs::path compDirA = scratch / "plat02-env-a";
    const stdfs::path compDirB = scratch / "plat02-env-b";
    stdfs::create_directories(compDirA / "baseq2", ec);
    stdfs::create_directories(compDirB / "baseq2", ec);
#ifdef _WIN32
    WritePeBinary(compDirA / "baseq2" / "gamex86_64.dll", 0x8664u);
    WritePeBinary(compDirB / "baseq2" / "game_x64.dll", 0x8664u);
    const std::string envList = compDirA.string() + ";" + compDirB.string();
    _putenv_s("FNTECH2_GAMELIB_DIR", envList.c_str());
#else
    {
        unsigned char elf[64] = {};
        elf[0] = 0x7f; elf[1] = 'E'; elf[2] = 'L'; elf[3] = 'F';
        elf[4] = 2; elf[5] = 1; elf[6] = 1;
        elf[18] = 62; elf[19] = 0; // EM_X86_64
        WriteBytes(compDirA / "baseq2" / "gamex86_64.so", reinterpret_cast<const char *>(elf), sizeof(elf));
        WriteBytes(compDirB / "baseq2" / "game_x86_64.so", reinterpret_cast<const char *>(elf), sizeof(elf));
    }
    const std::string envList = compDirA.string() + ":" + compDirB.string();
    setenv("FNTECH2_GAMELIB_DIR", envList.c_str(), 1);
#endif
    const fntech2_game_profile_t *q2re = Com_FindGameProfile("q2re");
    CHECK(q2re != nullptr);
    const auto envModsQ2RE = DiscoverCompanionGplModules(q2re, {});
    bool sawDirA = false;
    bool sawDirB = false;
    bool sawYamagiOnQ2RE = false;
    for (const CompanionGplModule &m : envModsQ2RE) {
        if (m.libraryPath.parent_path() == compDirA / "baseq2") sawDirA = true;
        if (m.libraryPath.parent_path() == compDirB / "baseq2") sawDirB = true;
        if (m.source.find("Yamagi") != std::string::npos) sawYamagiOnQ2RE = true;
    }
    CHECK(sawDirA && sawDirB);
    CHECK(!sawYamagiOnQ2RE);
#ifdef _WIN32
    _putenv_s("FNTECH2_GAMELIB_DIR", "");
#else
    unsetenv("FNTECH2_GAMELIB_DIR");
#endif

    ResolvedEngine compResolved;
    std::string compReason;
    CHECK(ResolveEngineFor(x64Only, q2, &inst, "", false, &compResolved, &compReason, compDir));
    CHECK(compResolved.arch == FNTECH2_ARCH_X64);

    LaunchRequest req;
    req.profile = q2;
    req.basePath = retailRoot.string();
    req.gameLibPath = compDir.string();
    req.homePath = IsolatedCompanionHomeDir(userHome, q2, "arena_mod").string();
    req.mod = "arena_mod";
    std::vector<std::string> args;
    std::string argErr;
    CHECK(BuildArguments(req, args, &argErr));
    const std::string joined = JoinCommandLine(args);
    CHECK(joined.find("+set sys_gamelibpath") != std::string::npos);
    CHECK(joined.find("+set homedir") != std::string::npos);
    CHECK(joined.find("companion-q2-arena_mod") != std::string::npos);
}

} // namespace

int main()
{
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const stdfs::path scratch = stdfs::temp_directory_path() / ("fntech2-launcher-tests-" + std::to_string(stamp));
    std::error_code ec;
    stdfs::create_directories(scratch, ec);

    TestJsonAndVdf();
    TestCatalogAndProbing(scratch);
    TestLaunchAndSettings(scratch);
    TestZaeroAndJuggernaut(scratch);
    TestDragDropModsPresetsAndCompanionModules(scratch);

    stdfs::remove_all(scratch, ec);
    std::printf("launcher_core_tests: PASS (JSON, VDF, discovery, Q1/Q1RE/Q2/Q2RE/Q2Test/GB/TFoL/AQtion/DDay/Paintball2/Zaero/Juggernaut/Kingpin/SiN/Heretic2/Daikatana/Anachronox/UFOAI probing, drag-drop mods, per-mod presets, companion GPL modules, args, settings)\n");
    return 0;
}
