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

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

namespace {

namespace stdfs = std::filesystem;

const fntech2_game_title_t g_titles[] = {
    { FNTECH2_TITLE_QUAKE2,           "quake2",      "Quake II" },
    { FNTECH2_TITLE_QUAKE2_RERELEASE, "q2re",        "Quake II Rerelease" },
    { FNTECH2_TITLE_GRAVITYBONE,      "gravitybone", "Gravity Bone" },
    { FNTECH2_TITLE_TFOL,             "tfol",        "Thirty Flights of Loving" },
    { FNTECH2_TITLE_AQTION,           "aqtion",      "AQtion" },
    { FNTECH2_TITLE_DDAY,             "dday",        "D-Day: Normandy" },
    { FNTECH2_TITLE_PAINTBALL2,       "paintball2",  "Digital Paint: Paintball 2" },
    { FNTECH2_TITLE_KINGPIN,          "kingpin",     "Kingpin: Life of Crime" },
    { FNTECH2_TITLE_QUAKE1,           "q1",          "Quake" },
    { FNTECH2_TITLE_QUAKE1_RERELEASE, "q1re",        "Quake Rerelease" },
    { FNTECH2_TITLE_SIN,              "sin",         "SiN" },
    { FNTECH2_TITLE_HERETIC2,         "heretic2",    "Heretic II" },
    { FNTECH2_TITLE_DAIKATANA,        "daikatana",   "Daikatana" },
    { FNTECH2_TITLE_ANACHRONOX,       "anachronox",  "Anachronox" },
    { FNTECH2_TITLE_UFOAI,            "ufoai",       "UFO: Alien Invasion" },
    { FNTECH2_TITLE_SOF,              "sof",         "Soldier of Fortune" },
    { FNTECH2_TITLE_HEXEN2,           "hexen2",      "Hexen II" },
    { FNTECH2_TITLE_KMQ2,             "kmq2",        "KMQuake2 / Lazarus" },
    { FNTECH2_TITLE_QUAKEWORLD,       "qw",          "QuakeWorld" },
    { FNTECH2_TITLE_HEXENWORLD,       "hw",          "HexenWorld" },
};

const fntech2_game_profile_t g_profiles[] = {
    {
        /* id                        */ FNTECH2_PROFILE_Q2,
        /* title_id                  */ FNTECH2_TITLE_QUAKE2,
        /* key                       */ "q2",
        /* aliases                   */ { "quake2", "q2-retail", nullptr, nullptr },
        /* title                     */ "Quake II",
        /* base_game                 */ "baseq2",
        /* config_file               */ "fntech2config.cfg",
        /* server_config_file        */ "fntech2config_server.cfg",
        /* steam_app_id              */ "2320",
        /* steam_install_dir         */ "Quake 2",
        /* steam_subdir              */ nullptr,
        /* discovery_mode            */ FNTECH2_DISCOVERY_CLASSIC,
        /* module_abi                */ FNTECH2_MODULE_ABI_CLASSIC_V3,
        /* install_marker            */ FNTECH2_MARKER_Q2,
        /* archive_flags             */ FNTECH2_ARCHIVE_PAK | FNTECH2_ARCHIVE_PKZ,
        /* allowed_protocol_families */ FNTECH2_PROTO_FAMILY_Q2_CLASSIC,
        /* preferred_protocol        */ 34,
        /* max_clients               */ 256,
        /* max_edicts                */ 1024,
        /* max_models                */ 256,
        /* max_sounds                */ 256,
        /* max_images                */ 256,
        /* max_stats                 */ 32,
        /* single_player_only        */ false,
        /* supports_mods             */ true,
        /* supports_dialogue_ducking */ false,
        /* retail_win_module         */ "gamex86.dll",
        /* retail_win_arch           */ "x86",
        /* protocols_summary         */ "34 (vanilla), 35 (R1Q2), 36 (Q2PRO), 26-34 (classic demos)",
        /* status_summary            */ "Playable (Win32 x86 retail 3.20 baseq2/xatrix/rogue/ctf, saves, demos 26-34, proto 34 interop); standalone 3.05-3.19 DLLs open",
    },
    {
        /* id                        */ FNTECH2_PROFILE_Q2_DEMO,
        /* title_id                  */ FNTECH2_TITLE_QUAKE2,
        /* key                       */ "q2-demo",
        /* aliases                   */ { "q2demo", "quake2-demo", nullptr, nullptr },
        /* title                     */ "Quake II Demo",
        /* base_game                 */ "baseq2",
        /* config_file               */ "fntech2config.cfg",
        /* server_config_file        */ "fntech2config_server.cfg",
        /* steam_app_id              */ nullptr,
        /* steam_install_dir         */ nullptr,
        /* steam_subdir              */ nullptr,
        /* discovery_mode            */ FNTECH2_DISCOVERY_EXPLICIT,
        /* module_abi                */ FNTECH2_MODULE_ABI_CLASSIC_V3,
        /* install_marker            */ FNTECH2_MARKER_Q2_DEMO,
        /* archive_flags             */ FNTECH2_ARCHIVE_PAK | FNTECH2_ARCHIVE_PKZ,
        /* allowed_protocol_families */ FNTECH2_PROTO_FAMILY_Q2_DEMO | FNTECH2_PROTO_FAMILY_Q2_CLASSIC,
        /* preferred_protocol        */ 34,
        /* max_clients               */ 256,
        /* max_edicts                */ 1024,
        /* max_models                */ 256,
        /* max_sounds                */ 256,
        /* max_images                */ 256,
        /* max_stats                 */ 32,
        /* single_player_only        */ false,
        /* supports_mods             */ false,
        /* supports_dialogue_ducking */ false,
        /* retail_win_module         */ "gamex86.dll",
        /* retail_win_arch           */ "x86",
        /* protocols_summary         */ "26-34 (official demo/shareware releases)",
        /* status_summary            */ "Playable on 3.20 demo subset (Win32 x86, proto 26-34 demos, root-dir DLL fallback); standalone 3.05-3.20 shareware installers open",
    },
    {
        /* id                        */ FNTECH2_PROFILE_Q2_TEST,
        /* title_id                  */ FNTECH2_TITLE_QUAKE2,
        /* key                       */ "q2-test",
        /* aliases                   */ { "q2test", "quake2-test", nullptr, nullptr },
        /* title                     */ "Quake II Test",
        /* base_game                 */ "baseq2",
        /* config_file               */ "fntech2config.cfg",
        /* server_config_file        */ "fntech2config_server.cfg",
        /* steam_app_id              */ nullptr,
        /* steam_install_dir         */ nullptr,
        /* steam_subdir              */ nullptr,
        /* discovery_mode            */ FNTECH2_DISCOVERY_EXPLICIT,
        /* module_abi                */ FNTECH2_MODULE_ABI_Q2TEST,
        /* install_marker            */ FNTECH2_MARKER_Q2_TEST,
        /* archive_flags             */ FNTECH2_ARCHIVE_PAK,
        /* allowed_protocol_families */ FNTECH2_PROTO_FAMILY_Q2_TEST | FNTECH2_PROTO_FAMILY_Q2_CLASSIC,
        /* preferred_protocol        */ 34,
        /* max_clients               */ 32,
        /* max_edicts                */ 1024,
        /* max_models                */ 256,
        /* max_sounds                */ 256,
        /* max_images                */ 256,
        /* max_stats                 */ 32,
        /* single_player_only        */ true,
        /* supports_mods             */ false,
        /* supports_dialogue_ducking */ false,
        /* retail_win_module         */ "gamex86.dll",
        /* retail_win_arch           */ "x86",
        /* protocols_summary         */ "25 (Oct 1997 q2test demos), 34 (local loopback SP)",
        /* status_summary            */ "Supported (Win32 x86 Oct 1997 retail q2test gamex86.dll, demo1..3, classic saves, proto 25 demos)",
    },
    {
        /* id                        */ FNTECH2_PROFILE_Q2RE,
        /* title_id                  */ FNTECH2_TITLE_QUAKE2_RERELEASE,
        /* key                       */ "q2re",
        /* aliases                   */ { "quake2re", "q2-rerelease", "rerelease", nullptr },
        /* title                     */ "Quake II Rerelease",
        /* base_game                 */ "baseq2",
        /* config_file               */ "fntech2config.cfg",
        /* server_config_file        */ "fntech2config_server.cfg",
        /* steam_app_id              */ "2320",
        /* steam_install_dir         */ "Quake 2",
        /* steam_subdir              */ "rerelease",
        /* discovery_mode            */ FNTECH2_DISCOVERY_RERELEASE,
        /* module_abi                */ FNTECH2_MODULE_ABI_RERELEASE,
        /* install_marker            */ FNTECH2_MARKER_Q2RE,
        /* archive_flags             */ FNTECH2_ARCHIVE_PAK | FNTECH2_ARCHIVE_PKZ | FNTECH2_ARCHIVE_KPF,
        /* allowed_protocol_families */ FNTECH2_PROTO_FAMILY_Q2RE,
        /* preferred_protocol        */ 1038,
        /* max_clients               */ 256,
        /* max_edicts                */ 8192,
        /* max_models                */ 8192,
        /* max_sounds                */ 2048,
        /* max_images                */ 512,
        /* max_stats                 */ 64,
        /* single_player_only        */ false,
        /* supports_mods             */ true,
        /* supports_dialogue_ducking */ false,
        /* retail_win_module         */ "game_x64.dll",
        /* retail_win_arch           */ "x64",
        /* protocols_summary         */ "1038 (Q2REPRO), 2023 (KEX), 2022 (KEX demos)",
        /* status_summary            */ "Playable (Win64 x64 retail game_x64.dll, Q2Game.kpf, all 5 campaigns, weapon wheel, SSV2 saves, KEX/Q2REPRO/MVD demos & MP)",
    },
    {
        /* id                        */ FNTECH2_PROFILE_GRAVITYBONE,
        /* title_id                  */ FNTECH2_TITLE_GRAVITYBONE,
        /* key                       */ "gravitybone",
        /* aliases                   */ { "gb", "gravity-bone", "gravity_bone", nullptr },
        /* title                     */ "Gravity Bone",
        /* base_game                 */ "baseq2",
        /* config_file               */ "fntech2_gravitybone.cfg",
        /* server_config_file        */ "fntech2_gravitybone_server.cfg",
        /* steam_app_id              */ "974090",
        /* steam_install_dir         */ "gravitybone",
        /* steam_subdir              */ nullptr,
        /* discovery_mode            */ FNTECH2_DISCOVERY_STEAM_APP,
        /* module_abi                */ FNTECH2_MODULE_ABI_KMQ2_GB,
        /* install_marker            */ FNTECH2_MARKER_GRAVITYBONE,
        /* archive_flags             */ FNTECH2_ARCHIVE_PAK | FNTECH2_ARCHIVE_PK3,
        /* allowed_protocol_families */ FNTECH2_PROTO_FAMILY_KMQ2_GB,
        /* preferred_protocol        */ 1038,
        /* max_clients               */ 256,
        /* max_edicts                */ 8192,
        /* max_models                */ 8192,
        /* max_sounds                */ 2048,
        /* max_images                */ 2048,
        /* max_stats                 */ 64,
        /* single_player_only        */ true,
        /* supports_mods             */ false,
        /* supports_dialogue_ducking */ false,
        /* retail_win_module         */ "kmq2gamex86.dll",
        /* retail_win_arch           */ "x86",
        /* protocols_summary         */ "KMQuake2 ABI (loopback 1038 / Blendo Gravity Bone SP)",
        /* status_summary            */ "Playable (Win32 x86 native retail kmq2gamex86.dll); full OpenGL & Vulkan support",
    },
    {
        /* id                        */ FNTECH2_PROFILE_TFOL,
        /* title_id                  */ FNTECH2_TITLE_TFOL,
        /* key                       */ "tfol",
        /* aliases                   */ { "thirtyflightsofloving", "thirty-flights-of-loving", "thirtyflights", nullptr },
        /* title                     */ "Thirty Flights of Loving",
        /* base_game                 */ "baseq2",
        /* config_file               */ "fntech2_tfol.cfg",
        /* server_config_file        */ "fntech2_tfol_server.cfg",
        /* steam_app_id              */ "214700",
        /* steam_install_dir         */ "Thirty Flights of Loving",
        /* steam_subdir              */ nullptr,
        /* discovery_mode            */ FNTECH2_DISCOVERY_STEAM_APP,
        /* module_abi                */ FNTECH2_MODULE_ABI_KMQ2_TFOL,
        /* install_marker            */ FNTECH2_MARKER_TFOL,
        /* archive_flags             */ FNTECH2_ARCHIVE_PAK | FNTECH2_ARCHIVE_PK3,
        /* allowed_protocol_families */ FNTECH2_PROTO_FAMILY_KMQ2_TFOL,
        /* preferred_protocol        */ 1038,
        /* max_clients               */ 256,
        /* max_edicts                */ 8192,
        /* max_models                */ 8192,
        /* max_sounds                */ 2048,
        /* max_images                */ 2048,
        /* max_stats                 */ 64,
        /* single_player_only        */ true,
        /* supports_mods             */ false,
        /* supports_dialogue_ducking */ false,
        /* retail_win_module         */ "kmq2gamex64.dll",
        /* retail_win_arch           */ "x86/x64",
        /* protocols_summary         */ "KMQuake2 ABI (loopback 1038 / Blendo TFoL + bundled GB SP)",
        /* status_summary            */ "Supported (Win32 kmq2gamex86.dll & Win64/Linux kmq2gamex64); awaiting retail TFoL asset verification",
    },
    {
        /* id                        */ FNTECH2_PROFILE_AQTION,
        /* title_id                  */ FNTECH2_TITLE_AQTION,
        /* key                       */ "aqtion",
        /* aliases                   */ { "aq2", "action", "actionquake2", nullptr },
        /* title                     */ "AQtion",
        /* base_game                 */ "action",
        /* config_file               */ "fntech2_aqtion.cfg",
        /* server_config_file        */ "fntech2_aqtion_server.cfg",
        /* steam_app_id              */ "1978800",
        /* steam_install_dir         */ "AQtion",
        /* steam_subdir              */ nullptr,
        /* discovery_mode            */ FNTECH2_DISCOVERY_STEAM_APP,
        /* module_abi                */ FNTECH2_MODULE_ABI_AQTION,
        /* install_marker            */ FNTECH2_MARKER_AQTION,
        /* archive_flags             */ FNTECH2_ARCHIVE_PAK | FNTECH2_ARCHIVE_PKZ,
        /* allowed_protocol_families */ FNTECH2_PROTO_FAMILY_AQTION | FNTECH2_PROTO_FAMILY_Q2_CLASSIC,
        /* preferred_protocol        */ 36,
        /* max_clients               */ 256,
        /* max_edicts                */ 1024,
        /* max_models                */ 256,
        /* max_sounds                */ 256,
        /* max_images                */ 256,
        /* max_stats                 */ 32,
        /* single_player_only        */ false,
        /* supports_mods             */ true,
        /* supports_dialogue_ducking */ false,
        /* retail_win_module         */ "gamex86_64.dll",
        /* retail_win_arch           */ "x64/x86",
        /* protocols_summary         */ "36 (Q2PRO), 35 (R1Q2), 34 (vanilla), 26-34 (classic demos)",
        /* status_summary            */ "Playable (Win64 gamex86_64.dll & Win32 gamex86.dll via AQ2-TNG ABI); Steam AQtion asset check open",
    },
    {
        /* id                        */ FNTECH2_PROFILE_DDAY,
        /* title_id                  */ FNTECH2_TITLE_DDAY,
        /* key                       */ "dday",
        /* aliases                   */ { "dday-normandy", "ddaynormandy", "normandy", nullptr },
        /* title                     */ "D-Day: Normandy",
        /* base_game                 */ "dday",
        /* config_file               */ "fntech2_dday.cfg",
        /* server_config_file        */ "fntech2_dday_server.cfg",
        /* steam_app_id              */ nullptr,
        /* steam_install_dir         */ nullptr,
        /* steam_subdir              */ nullptr,
        /* discovery_mode            */ FNTECH2_DISCOVERY_EXPLICIT,
        /* module_abi                */ FNTECH2_MODULE_ABI_DDAY,
        /* install_marker            */ FNTECH2_MARKER_DDAY,
        /* archive_flags             */ FNTECH2_ARCHIVE_PAK | FNTECH2_ARCHIVE_PKZ,
        /* allowed_protocol_families */ FNTECH2_PROTO_FAMILY_DDAY | FNTECH2_PROTO_FAMILY_Q2_CLASSIC,
        /* preferred_protocol        */ 36,
        /* max_clients               */ 256,
        /* max_edicts                */ 1024,
        /* max_models                */ 256,
        /* max_sounds                */ 256,
        /* max_images                */ 256,
        /* max_stats                 */ 32,
        /* single_player_only        */ false,
        /* supports_mods             */ true,
        /* supports_dialogue_ducking */ false,
        /* retail_win_module         */ "gamex86_64.dll",
        /* retail_win_arch           */ "x64/x86",
        /* protocols_summary         */ "36 (Q2PRO), 35 (R1Q2), 34 (vanilla), 26-34 (classic demos)",
        /* status_summary            */ "Playable (Win64 gamex86_64.dll & Win32 gamex86.dll via D-Day: Normandy ABI); full standalone asset pack check open",
    },
    {
        /* id                        */ FNTECH2_PROFILE_PAINTBALL2,
        /* title_id                  */ FNTECH2_TITLE_PAINTBALL2,
        /* key                       */ "paintball2",
        /* aliases                   */ { "pb2", "pball", "dpball", nullptr },
        /* title                     */ "Digital Paint: Paintball 2",
        /* base_game                 */ "pball",
        /* config_file               */ "fntech2_paintball2.cfg",
        /* server_config_file        */ "fntech2_paintball2_server.cfg",
        /* steam_app_id              */ nullptr,
        /* steam_install_dir         */ nullptr,
        /* steam_subdir              */ nullptr,
        /* discovery_mode            */ FNTECH2_DISCOVERY_EXPLICIT,
        /* module_abi                */ FNTECH2_MODULE_ABI_PAINTBALL2,
        /* install_marker            */ FNTECH2_MARKER_PAINTBALL2,
        /* archive_flags             */ FNTECH2_ARCHIVE_PAK | FNTECH2_ARCHIVE_PKZ,
        /* allowed_protocol_families */ FNTECH2_PROTO_FAMILY_PAINTBALL2 | FNTECH2_PROTO_FAMILY_Q2_CLASSIC,
        /* preferred_protocol        */ 34,
        /* max_clients               */ 256,
        /* max_edicts                */ 1024,
        /* max_models                */ 256,
        /* max_sounds                */ 256,
        /* max_images                */ 256,
        /* max_stats                 */ 32,
        /* single_player_only        */ false,
        /* supports_mods             */ true,
        /* supports_dialogue_ducking */ false,
        /* retail_win_module         */ "gamex86.dll",
        /* retail_win_arch           */ "x86",
        /* protocols_summary         */ "34 (Paintball 2 / vanilla Q2), 35 (R1Q2), 36 (Q2PRO), 26-34 (classic demos)",
        /* status_summary            */ "Playable (Win32 x86 official pball/gamex86.dll, SKM models, hr4 textures, Paintball 2 HUD, proto 34 interop)",
    },
    {
        /* id                        */ FNTECH2_PROFILE_KINGPIN,
        /* title_id                  */ FNTECH2_TITLE_KINGPIN,
        /* key                       */ "kingpin",
        /* aliases                   */ { "kp", "kpin", "kingpin-life-of-crime", nullptr },
        /* title                     */ "Kingpin: Life of Crime",
        /* base_game                 */ "main",
        /* config_file               */ "fntech2_kingpin.cfg",
        /* server_config_file        */ "fntech2_kingpin_server.cfg",
        /* steam_app_id              */ "38430",
        /* steam_install_dir         */ "Kingpin",
        /* steam_subdir              */ nullptr,
        /* discovery_mode            */ FNTECH2_DISCOVERY_STEAM_APP,
        /* module_abi                */ FNTECH2_MODULE_ABI_KINGPIN,
        /* install_marker            */ FNTECH2_MARKER_KINGPIN,
        /* archive_flags             */ FNTECH2_ARCHIVE_PAK | FNTECH2_ARCHIVE_PKZ,
        /* allowed_protocol_families */ FNTECH2_PROTO_FAMILY_KINGPIN,
        /* preferred_protocol        */ 31,
        /* max_clients               */ 256,
        /* max_edicts                */ 2048,
        /* max_models                */ 256,
        /* max_sounds                */ 384,
        /* max_images                */ 256,
        /* max_stats                 */ 32,
        /* single_player_only        */ false,
        /* supports_mods             */ true,
        /* supports_dialogue_ducking */ true,
        /* retail_win_module         */ "gamex86.dll",
        /* retail_win_arch           */ "x86",
        /* protocols_summary         */ "31 (Kingpin retail / kpded2), 32 (extended Kingpin), .dm2 demos",
        /* status_summary            */ "Playable (Win32 x86 retail main/gamex86.dll, MDX multi-part models, TGA textures, Kingpin HUD, proto 31/32, saves & demos)",
    },
    {
        /* id                        */ FNTECH2_PROFILE_Q1,
        /* title_id                  */ FNTECH2_TITLE_QUAKE1,
        /* key                       */ "q1",
        /* aliases                   */ { "quake", "quake1", "id1", nullptr },
        /* title                     */ "Quake",
        /* base_game                 */ "id1",
        /* config_file               */ "fntech2_q1.cfg",
        /* server_config_file        */ "fntech2_q1_server.cfg",
        /* steam_app_id              */ "2310",
        /* steam_install_dir         */ "Quake",
        /* steam_subdir              */ nullptr,
        /* discovery_mode            */ FNTECH2_DISCOVERY_STEAM_APP,
        /* module_abi                */ FNTECH2_MODULE_ABI_QUAKEC,
        /* install_marker            */ FNTECH2_MARKER_Q1,
        /* archive_flags             */ FNTECH2_ARCHIVE_PAK | FNTECH2_ARCHIVE_PK3,
        /* allowed_protocol_families */ FNTECH2_PROTO_FAMILY_Q1,
        /* preferred_protocol        */ 15,
        /* max_clients               */ 16,
        /* max_edicts                */ 8192,
        /* max_models                */ 2048,
        /* max_sounds                */ 2048,
        /* max_images                */ 256,
        /* max_stats                 */ 32,
        /* single_player_only        */ false,
        /* supports_mods             */ true,
        /* supports_dialogue_ducking */ false,
        /* retail_win_module         */ "progs.dat",
        /* retail_win_arch           */ "any",
        /* protocols_summary         */ "15 (NetQuake), 666 (FitzQuake), 999 (RMQ), .dem demos",
        /* status_summary            */ "Playable (QuakeC progs.dat VM on x64/x86, BSP29/BSP2, MDL, SPR, WAD2/LMP, NetQuake proto 15/666, retail .sav & .dem)",
    },
    {
        /* id                        */ FNTECH2_PROFILE_Q1RE,
        /* title_id                  */ FNTECH2_TITLE_QUAKE1_RERELEASE,
        /* key                       */ "q1re",
        /* aliases                   */ { "quake1re", "q1-rerelease", "quake-rerelease", nullptr },
        /* title                     */ "Quake Rerelease",
        /* base_game                 */ "id1",
        /* config_file               */ "fntech2_q1re.cfg",
        /* server_config_file        */ "fntech2_q1re_server.cfg",
        /* steam_app_id              */ "2310",
        /* steam_install_dir         */ "Quake",
        /* steam_subdir              */ "rerelease",
        /* discovery_mode            */ FNTECH2_DISCOVERY_STEAM_APP,
        /* module_abi                */ FNTECH2_MODULE_ABI_QUAKEC,
        /* install_marker            */ FNTECH2_MARKER_Q1RE,
        /* archive_flags             */ FNTECH2_ARCHIVE_PAK | FNTECH2_ARCHIVE_PK3 | FNTECH2_ARCHIVE_KPF,
        /* allowed_protocol_families */ FNTECH2_PROTO_FAMILY_Q1,
        /* preferred_protocol        */ 15,
        /* max_clients               */ 16,
        /* max_edicts                */ 8192,
        /* max_models                */ 2048,
        /* max_sounds                */ 2048,
        /* max_images                */ 256,
        /* max_stats                 */ 32,
        /* single_player_only        */ false,
        /* supports_mods             */ true,
        /* supports_dialogue_ducking */ false,
        /* retail_win_module         */ "progs.dat",
        /* retail_win_arch           */ "any",
        /* protocols_summary         */ "15 (NetQuake), 666 (FitzQuake), 999 (RMQ), .dem demos",
        /* status_summary            */ "Playable (Win64/Win32 QuakeC VM, QuakeEX.kpf, dopa & mg1, localization, NIN OGG music & MD5/glowmap overrides)",
    },
    {
        /* id                        */ FNTECH2_PROFILE_SIN,
        /* title_id                  */ FNTECH2_TITLE_SIN,
        /* key                       */ "sin",
        /* aliases                   */ { "sin1", "singold", "sin-gold", "sin_gold" },
        /* title                     */ "SiN",
        /* base_game                 */ "base",
        /* config_file               */ "fntech2_sin.cfg",
        /* server_config_file        */ "fntech2_sin_server.cfg",
        /* steam_app_id              */ "1313",
        /* steam_install_dir         */ "SiN 1",
        /* steam_subdir              */ nullptr,
        /* discovery_mode            */ FNTECH2_DISCOVERY_STEAM_APP,
        /* module_abi                */ FNTECH2_MODULE_ABI_SIN,
        /* install_marker            */ FNTECH2_MARKER_SIN,
        /* archive_flags             */ FNTECH2_ARCHIVE_SIN | FNTECH2_ARCHIVE_PAK | FNTECH2_ARCHIVE_PKZ,
        /* allowed_protocol_families */ FNTECH2_PROTO_FAMILY_SIN,
        /* preferred_protocol        */ 1038,
        /* max_clients               */ 256,
        /* max_edicts                */ 1024,
        /* max_models                */ 640,
        /* max_sounds                */ 512,
        /* max_images                */ 256,
        /* max_stats                 */ 32,
        /* single_player_only        */ false,
        /* supports_mods             */ true,
        /* supports_dialogue_ducking */ true,
        /* retail_win_module         */ "gamex86.dll",
        /* retail_win_arch           */ "x86",
        /* protocols_summary         */ "SiN ABI v13/v14 (loopback/UDP 1038; classic SiN / SiN Gold / Wages of Sin)",
        /* status_summary            */ "Playable (SPAK/SRPK .sin, RBSP v1, SWL, SBM/SAM/DEF, SPRT, MUS, SiN API v13/v14 proxy; retail gamex86.dll live check open)",
    },
    {
        /* id                        */ FNTECH2_PROFILE_HERETIC2,
        /* title_id                  */ FNTECH2_TITLE_HERETIC2,
        /* key                       */ "heretic2",
        /* aliases                   */ { "htic2", "heretic-ii", "heretic-2", "hereticii" },
        /* title                     */ "Heretic II",
        /* base_game                 */ "base",
        /* config_file               */ "fntech2_heretic2.cfg",
        /* server_config_file        */ "fntech2_heretic2_server.cfg",
        /* steam_app_id              */ nullptr,
        /* steam_install_dir         */ nullptr,
        /* steam_subdir              */ nullptr,
        /* discovery_mode            */ FNTECH2_DISCOVERY_EXPLICIT,
        /* module_abi                */ FNTECH2_MODULE_ABI_HERETIC2,
        /* install_marker            */ FNTECH2_MARKER_HERETIC2,
        /* archive_flags             */ FNTECH2_ARCHIVE_PAK | FNTECH2_ARCHIVE_PKZ,
        /* allowed_protocol_families */ FNTECH2_PROTO_FAMILY_HERETIC2,
        /* preferred_protocol        */ 51,
        /* max_clients               */ 32,
        /* max_edicts                */ 1024,
        /* max_models                */ 256,
        /* max_sounds                */ 768,
        /* max_images                */ 256,
        /* max_stats                 */ 64,
        /* single_player_only        */ false,
        /* supports_mods             */ true,
        /* supports_dialogue_ducking */ true,
        /* retail_win_module         */ "gamex86.dll",
        /* retail_win_arch           */ "x86",
        /* protocols_summary         */ "51 (Heretic II retail UDP 28910 & .dm2 demos)",
        /* status_summary            */ "Playable (Win32 x86 retail gamex86.dll/Player.dll/H2Common.dll, M8/M32/FM/SP2/FNT/BK/SMK, third-person camera, FX, HUD, proto 51)",
    },
    {
        /* id                        */ FNTECH2_PROFILE_DAIKATANA,
        /* title_id                  */ FNTECH2_TITLE_DAIKATANA,
        /* key                       */ "daikatana",
        /* aliases                   */ { "dk", "dk1", "john-romeros-daikatana", nullptr },
        /* title                     */ "Daikatana",
        /* base_game                 */ "data",
        /* config_file               */ "fntech2_daikatana.cfg",
        /* server_config_file        */ "fntech2_daikatana_server.cfg",
        /* steam_app_id              */ "242980",
        /* steam_install_dir         */ "Daikatana",
        /* steam_subdir              */ nullptr,
        /* discovery_mode            */ FNTECH2_DISCOVERY_STEAM_APP,
        /* module_abi                */ FNTECH2_MODULE_ABI_DAIKATANA,
        /* install_marker            */ FNTECH2_MARKER_DAIKATANA,
        /* archive_flags             */ FNTECH2_ARCHIVE_DKPAK | FNTECH2_ARCHIVE_PAK | FNTECH2_ARCHIVE_PKZ,
        /* allowed_protocol_families */ FNTECH2_PROTO_FAMILY_DAIKATANA,
        /* preferred_protocol        */ 36,
        /* max_clients               */ 64,
        /* max_edicts                */ 8192,
        /* max_models                */ 8192,
        /* max_sounds                */ 2048,
        /* max_images                */ 2048,
        /* max_stats                 */ 64,
        /* single_player_only        */ false,
        /* supports_mods             */ true,
        /* supports_dialogue_ducking */ true,
        /* retail_win_module         */ "builtin",
        /* retail_win_arch           */ "any",
        /* protocols_summary         */ "36 (fnTech2 Q2PRO extended v2 on UDP 27992 & .dm2 demos); closed-source retail Daikatana wire open",
        /* status_summary            */ "Playable (x64/x86 clean-room runtime, 72-byte DK PAK, IBSP v41, WAL v3, BMP, DKM v1/v2, OpenGL & Vulkan)",
    },
    {
        /* id                        */ FNTECH2_PROFILE_ANACHRONOX,
        /* title_id                  */ FNTECH2_TITLE_ANACHRONOX,
        /* key                       */ "anachronox",
        /* aliases                   */ { "anox", "anoxdata", nullptr, nullptr },
        /* title                     */ "Anachronox",
        /* base_game                 */ "anoxdata",
        /* config_file               */ "fntech2_anachronox.cfg",
        /* server_config_file        */ "fntech2_anachronox_server.cfg",
        /* steam_app_id              */ "242940",
        /* steam_install_dir         */ "Anachronox",
        /* steam_subdir              */ nullptr,
        /* discovery_mode            */ FNTECH2_DISCOVERY_STEAM_APP,
        /* module_abi                */ FNTECH2_MODULE_ABI_ANACHRONOX,
        /* install_marker            */ FNTECH2_MARKER_ANACHRONOX,
        /* archive_flags             */ FNTECH2_ARCHIVE_ADAT | FNTECH2_ARCHIVE_PAK | FNTECH2_ARCHIVE_PKZ,
        /* allowed_protocol_families */ FNTECH2_PROTO_FAMILY_ANACHRONOX,
        /* preferred_protocol        */ 36,
        /* max_clients               */ 16,
        /* max_edicts                */ 8192,
        /* max_models                */ 8192,
        /* max_sounds                */ 2048,
        /* max_images                */ 2048,
        /* max_stats                 */ 64,
        /* single_player_only        */ true,
        /* supports_mods             */ true,
        /* supports_dialogue_ducking */ true,
        /* retail_win_module         */ "builtin",
        /* retail_win_arch           */ "any",
        /* protocols_summary         */ "36 (Q2PRO extended loopback / clean-room built-in Anachronox runtime)",
        /* status_summary            */ "Playable (clean-room GPL built-in runtime on x64/x86, ADAT .dat archives, IBSP v38, MD2 v15, MDA1, ATD1, OpenGL & Vulkan)",
    },
    {
        /* id                        */ FNTECH2_PROFILE_UFOAI,
        /* title_id                  */ FNTECH2_TITLE_UFOAI,
        /* key                       */ "ufoai",
        /* aliases                   */ { "ufo", "ufo-ai", "ufoalieninvasion", nullptr },
        /* title                     */ "UFO: Alien Invasion",
        /* base_game                 */ "base",
        /* config_file               */ "fntech2_ufoai.cfg",
        /* server_config_file        */ "fntech2_ufoai_server.cfg",
        /* steam_app_id              */ nullptr,
        /* steam_install_dir         */ nullptr,
        /* steam_subdir              */ nullptr,
        /* discovery_mode            */ FNTECH2_DISCOVERY_EXPLICIT,
        /* module_abi                */ FNTECH2_MODULE_ABI_UFOAI,
        /* install_marker            */ FNTECH2_MARKER_UFOAI,
        /* archive_flags             */ FNTECH2_ARCHIVE_PK3,
        /* allowed_protocol_families */ FNTECH2_PROTO_FAMILY_UFOAI,
        /* preferred_protocol        */ 18,
        /* max_clients               */ 32,
        /* max_edicts                */ 1024,
        /* max_models                */ 256,
        /* max_sounds                */ 256,
        /* max_images                */ 256,
        /* max_stats                 */ 32,
        /* single_player_only        */ false,
        /* supports_mods             */ true,
        /* supports_dialogue_ducking */ false,
        /* retail_win_module         */ "game.dll",
        /* retail_win_arch           */ "x86",
        /* protocols_summary         */ "18 (UFO:AI 2.5 TCP stream protocol on port 27910)",
        /* status_summary            */ "Playable (UFO:AI 2.5 Campaign Geoscape, Skirmish, Battlescape, UI, XML saves, Win32 official game.dll / native game module, OpenGL & Vulkan)",
    },
    {
        /* id                        */ FNTECH2_PROFILE_SOF,
        /* title_id                  */ FNTECH2_TITLE_SOF,
        /* key                       */ "sof",
        /* aliases                   */ { "soldieroffortune", "sof1", "sof-platinum", "sof-gold" },
        /* title                     */ "Soldier of Fortune",
        /* base_game                 */ "base",
        /* config_file               */ "fntech2_sof.cfg",
        /* server_config_file        */ "fntech2_sof_server.cfg",
        /* steam_app_id              */ nullptr,
        /* steam_install_dir         */ nullptr,
        /* steam_subdir              */ nullptr,
        /* discovery_mode            */ FNTECH2_DISCOVERY_EXPLICIT,
        /* module_abi                */ FNTECH2_MODULE_ABI_SOF,
        /* install_marker            */ FNTECH2_MARKER_SOF,
        /* archive_flags             */ FNTECH2_ARCHIVE_PAK | FNTECH2_ARCHIVE_PKZ,
        /* allowed_protocol_families */ FNTECH2_PROTO_FAMILY_SOF,
        /* preferred_protocol        */ 36,
        /* max_clients               */ 32,
        /* max_edicts                */ 2048,
        /* max_models                */ 512,
        /* max_sounds                */ 512,
        /* max_images                */ 512,
        /* max_stats                 */ 64,
        /* single_player_only        */ false,
        /* supports_mods             */ true,
        /* supports_dialogue_ducking */ true,
        /* retail_win_module         */ "builtin",
        /* retail_win_arch           */ "any",
        /* protocols_summary         */ "36 (Q2PRO loopback/UDP 28910 & .dm2 demos; clean-room built-in runtime)",
        /* status_summary            */ "Playable (clean-room built-in runtime on x64/x86, IBSP v46, M32, GHOUL GHB, ADP audio, SoF HUD & skies across GL/VK)",
    },
    {
        /* id                        */ FNTECH2_PROFILE_HEXEN2,
        /* title_id                  */ FNTECH2_TITLE_HEXEN2,
        /* key                       */ "hexen2",
        /* aliases                   */ { "hx2", "hexen-2", "hexenii", "hexen-ii" },
        /* title                     */ "Hexen II",
        /* base_game                 */ "data1",
        /* config_file               */ "fntech2_hexen2.cfg",
        /* server_config_file        */ "fntech2_hexen2_server.cfg",
        /* steam_app_id              */ "9060",
        /* steam_install_dir         */ "Hexen 2",
        /* steam_subdir              */ nullptr,
        /* discovery_mode            */ FNTECH2_DISCOVERY_STEAM_APP,
        /* module_abi                */ FNTECH2_MODULE_ABI_HEXENC,
        /* install_marker            */ FNTECH2_MARKER_HEXEN2,
        /* archive_flags             */ FNTECH2_ARCHIVE_PAK | FNTECH2_ARCHIVE_PK3,
        /* allowed_protocol_families */ FNTECH2_PROTO_FAMILY_HEXEN2,
        /* preferred_protocol        */ 19,
        /* max_clients               */ 16,
        /* max_edicts                */ 8192,
        /* max_models                */ 2048,
        /* max_sounds                */ 2048,
        /* max_images                */ 256,
        /* max_stats                 */ 64,
        /* single_player_only        */ false,
        /* supports_mods             */ true,
        /* supports_dialogue_ducking */ false,
        /* retail_win_module         */ "progs.dat",
        /* retail_win_arch           */ "any",
        /* protocols_summary         */ "18 (Hexen II 1.11), 19 (Portal of Praevus 1.12), .dem demos",
        /* status_summary            */ "Fixture-verified (HexenC VM on x64/x86, 8-hull BSP29, IDPO/RAPO v50 MDL, SPR, Portal of Praevus, hubs, proto 18/19; retail data check open)",
    },
    {
        /* id                        */ FNTECH2_PROFILE_KMQ2,
        /* title_id                  */ FNTECH2_TITLE_KMQ2,
        /* key                       */ "kmq2",
        /* aliases                   */ { "kmquake2", "lazarus", "kmq2-lazarus", nullptr },
        /* title                     */ "KMQuake2 / Lazarus",
        /* base_game                 */ "baseq2",
        /* config_file               */ "fntech2_kmq2.cfg",
        /* server_config_file        */ "fntech2_kmq2_server.cfg",
        /* steam_app_id              */ nullptr,
        /* steam_install_dir         */ nullptr,
        /* steam_subdir              */ nullptr,
        /* discovery_mode            */ FNTECH2_DISCOVERY_EXPLICIT,
        /* module_abi                */ FNTECH2_MODULE_ABI_KMQ2,
        /* install_marker            */ FNTECH2_MARKER_KMQ2,
        /* archive_flags             */ FNTECH2_ARCHIVE_PAK | FNTECH2_ARCHIVE_PKZ | FNTECH2_ARCHIVE_PK3,
        /* allowed_protocol_families */ FNTECH2_PROTO_FAMILY_KMQ2,
        /* preferred_protocol        */ 1038,
        /* max_clients               */ 256,
        /* max_edicts                */ 8192,
        /* max_models                */ 8192,
        /* max_sounds                */ 8192,
        /* max_images                */ 2048,
        /* max_stats                 */ 256,
        /* single_player_only        */ false,
        /* supports_mods             */ true,
        /* supports_dialogue_ducking */ false,
        /* retail_win_module         */ "kmq2gamex64.dll",
        /* retail_win_arch           */ "x64/x86",
        /* protocols_summary         */ "1038 (fnTech2/Q2REPRO extended), 57 (KMQuake2 0.20u8)",
        /* status_summary            */ "Playable (Win64 kmq2gamex64.dll & Win32 kmq2gamex86.dll, Lazarus/KMQuake2 mods, .pk3, .savz, .arena, world/model .script shaders)",
    },
    {
        /* id                        */ FNTECH2_PROFILE_QW,
        /* title_id                  */ FNTECH2_TITLE_QUAKEWORLD,
        /* key                       */ "qw",
        /* aliases                   */ { "quakeworld", "qworld", "qwcl", "qwsv" },
        /* title                     */ "QuakeWorld",
        /* base_game                 */ "id1",
        /* config_file               */ "fntech2_qw.cfg",
        /* server_config_file        */ "fntech2_qw_server.cfg",
        /* steam_app_id              */ "2310",
        /* steam_install_dir         */ "Quake",
        /* steam_subdir              */ nullptr,
        /* discovery_mode            */ FNTECH2_DISCOVERY_EXPLICIT,
        /* module_abi                */ FNTECH2_MODULE_ABI_QUAKEC_QW,
        /* install_marker            */ FNTECH2_MARKER_QW,
        /* archive_flags             */ FNTECH2_ARCHIVE_PAK | FNTECH2_ARCHIVE_PK3,
        /* allowed_protocol_families */ FNTECH2_PROTO_FAMILY_QW,
        /* preferred_protocol        */ 28,
        /* max_clients               */ 32,
        /* max_edicts                */ 8192,
        /* max_models                */ 2048,
        /* max_sounds                */ 2048,
        /* max_images                */ 256,
        /* max_stats                 */ 256,
        /* single_player_only        */ false,
        /* supports_mods             */ true,
        /* supports_dialogue_ducking */ false,
        /* retail_win_module         */ "qwprogs.dat",
        /* retail_win_arch           */ "any",
        /* protocols_summary         */ "28 (QuakeWorld UDP 27500), 26-28 (.qwd / .mvd demos)",
        /* status_summary            */ "Playable (QuakeWorld Protocol 28 UDP/loopback, qwprogs.dat VM on x64/x86, client-side pmove prediction, .qwd/.mvd demos, OpenGL & Vulkan)",
    },
    {
        /* id                        */ FNTECH2_PROFILE_HEXENWORLD,
        /* title_id                  */ FNTECH2_TITLE_HEXENWORLD,
        /* key                       */ "hw",
        /* aliases                   */ { "hexenworld", "h2w", "hwcl", "hwsv" },
        /* title                     */ "HexenWorld",
        /* base_game                 */ "data1",
        /* config_file               */ "fntech2_hw.cfg",
        /* server_config_file        */ "fntech2_hw_server.cfg",
        /* steam_app_id              */ "9060",
        /* steam_install_dir         */ "Hexen 2",
        /* steam_subdir              */ nullptr,
        /* discovery_mode            */ FNTECH2_DISCOVERY_EXPLICIT,
        /* module_abi                */ FNTECH2_MODULE_ABI_HEXENC_HW,
        /* install_marker            */ FNTECH2_MARKER_HEXENWORLD,
        /* archive_flags             */ FNTECH2_ARCHIVE_PAK | FNTECH2_ARCHIVE_PK3,
        /* allowed_protocol_families */ FNTECH2_PROTO_FAMILY_HW,
        /* preferred_protocol        */ 25,
        /* max_clients               */ 32,
        /* max_edicts                */ 8192,
        /* max_models                */ 512,
        /* max_sounds                */ 256,
        /* max_images                */ 256,
        /* max_stats                 */ 64,
        /* single_player_only        */ false,
        /* supports_mods             */ true,
        /* supports_dialogue_ducking */ false,
        /* retail_win_module         */ "hwprogs.dat",
        /* retail_win_arch           */ "any",
        /* protocols_summary         */ "25/26 (HexenWorld Huffman UDP 26950 & Siege), 24 (legacy), .qwd demos",
        /* status_summary            */ "Fixture-verified (HexenWorld Protocol 25/26 Huffman UDP/loopback, hwprogs.dat HexenC VM on x64/x86, 6-hull pmove, Siege HUD, .qwd demos, GL/VK; retail data check open)",
    },
};

constexpr size_t g_title_count = sizeof(g_titles) / sizeof(g_titles[0]);
constexpr size_t g_profile_count = sizeof(g_profiles) / sizeof(g_profiles[0]);
const fntech2_game_profile_t *g_active_profile = nullptr;

int AsciiLower(int c)
{
    if (c >= 'A' && c <= 'Z') {
        return c + ('a' - 'A');
    }
    return c;
}

bool EqualsIgnoreCase(const char *a, const char *b)
{
    if (!a || !b) {
        return false;
    }
    while (*a && *b) {
        if (AsciiLower(static_cast<unsigned char>(*a)) !=
            AsciiLower(static_cast<unsigned char>(*b))) {
            return false;
        }
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

bool EndsWithIgnoreCase(const char *text, const char *suffix)
{
    if (!text || !suffix) {
        return false;
    }
    const size_t tlen = std::strlen(text);
    const size_t slen = std::strlen(suffix);
    if (slen > tlen) {
        return false;
    }
    return EqualsIgnoreCase(text + (tlen - slen), suffix);
}

std::string NormalizeLowerAscii(const std::string &in)
{
    std::string out;
    out.reserve(in.size());
    for (unsigned char ch : in) {
        if (ch == '\\') {
            out.push_back('/');
        } else {
            out.push_back(static_cast<char>(AsciiLower(ch)));
        }
    }
    return out;
}

void WriteError(char *err_buf, size_t err_size, const char *msg)
{
    if (!err_buf || err_size == 0) {
        return;
    }
    std::snprintf(err_buf, err_size, "%s", msg ? msg : "");
}

stdfs::path PathFromUtf8(const char *utf8)
{
    if (!utf8 || !utf8[0]) {
        return {};
    }
    return stdfs::u8path(utf8);
}

bool IsRegularFile(const stdfs::path &path)
{
    std::error_code ec;
    const bool ok = stdfs::is_regular_file(path, ec);
    return ok && !ec;
}

bool IsDirectory(const stdfs::path &path)
{
    std::error_code ec;
    const bool ok = stdfs::is_directory(path, ec);
    return ok && !ec;
}

stdfs::path ResolveCaseInsensitiveEntry(const stdfs::path &parent, const char *name, bool want_dir)
{
    if (!name || !name[0]) {
        return {};
    }
    const stdfs::path exact = parent / PathFromUtf8(name);
    if (want_dir ? IsDirectory(exact) : IsRegularFile(exact)) {
        return exact;
    }
#ifdef _WIN32
    // Standard Windows filesystems are case-insensitive; avoid scanning the entire
    // parent directory on every negative marker probe during launcher discovery.
    return {};
#else
    if (!IsDirectory(parent)) {
        return {};
    }
    std::error_code ec;
    stdfs::path matched;
    stdfs::directory_iterator it(parent, stdfs::directory_options::skip_permission_denied, ec);
    const stdfs::directory_iterator end;
    for (; !ec && it != end; it.increment(ec)) {
        const std::string entry_name = it->path().filename().u8string();
        if (!EqualsIgnoreCase(entry_name.c_str(), name)) {
            continue;
        }
        if (!(want_dir ? IsDirectory(it->path()) : IsRegularFile(it->path()))) {
            continue;
        }
        if (!matched.empty()) {
            return {};
        }
        matched = it->path();
    }
    return matched;
#endif
}

uint16_t LE16(const unsigned char *p)
{
    return static_cast<uint16_t>(p[0]) |
           static_cast<uint16_t>(static_cast<uint16_t>(p[1]) << 8);
}

uint32_t LE32(const unsigned char *p)
{
    return static_cast<uint32_t>(LE16(p)) |
           (static_cast<uint32_t>(LE16(p + 2)) << 16);
}

uint64_t LE64(const unsigned char *p)
{
    return static_cast<uint64_t>(LE32(p)) |
           (static_cast<uint64_t>(LE32(p + 4)) << 32);
}

struct ArchiveEntryInfo {
    std::string name; // lowercase forward-slash normalized
    uint32_t size = 0;
    uint32_t crc = 0;
};

/*
 * Bounded PACK (Quake II .pak) directory reader.
 * Layout: 12-byte header ("PACK", uint32 dirofs, uint32 dirlen) followed by
 * 64-byte entries (char name[56], uint32 filepos, uint32 filelen).
 */
bool ReadPakDirectory(const stdfs::path &path, std::vector<ArchiveEntryInfo> &out)
{
    out.clear();
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    const std::streamoff end = file.tellg();
    if (!file || end < 12 || end > static_cast<std::streamoff>(UINT32_MAX)) {
        return false;
    }
    const uint32_t file_size = static_cast<uint32_t>(end);
    unsigned char header[12];
    file.seekg(0);
    if (!file.read(reinterpret_cast<char *>(header), sizeof(header))) {
        return false;
    }
    if (header[0] != 'P' || header[1] != 'A' || header[2] != 'C' || header[3] != 'K') {
        return false;
    }
    const uint32_t dir_ofs = LE32(header + 4);
    const uint32_t dir_len = LE32(header + 8);
    if (dir_len == 0 || (dir_len % 64u) != 0 || dir_len > 8u * 1024u * 1024u) {
        return false;
    }
    if (static_cast<uint64_t>(dir_ofs) + dir_len > file_size) {
        return false;
    }
    const uint32_t count = dir_len / 64u;
    if (count == 0 || count > 65535u) {
        return false;
    }
    std::vector<unsigned char> dir(dir_len);
    file.seekg(static_cast<std::streamoff>(dir_ofs));
    if (!file.read(reinterpret_cast<char *>(dir.data()), static_cast<std::streamsize>(dir_len))) {
        return false;
    }
    out.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        const unsigned char *rec = dir.data() + static_cast<size_t>(i) * 64u;
        const uint32_t entry_ofs = LE32(rec + 56);
        const uint32_t entry_len = LE32(rec + 60);
        if (static_cast<uint64_t>(entry_ofs) + entry_len > file_size) {
            return false;
        }
        size_t nlen = 0;
        while (nlen < 56u && rec[nlen] != '\0') {
            ++nlen;
        }
        if (nlen == 0) {
            continue;
        }
        std::string raw(reinterpret_cast<const char *>(rec), nlen);
        out.push_back({ NormalizeLowerAscii(raw), entry_len, 0u });
    }
    return !out.empty();
}

/*
 * Bounded Daikatana PACK (.pak) directory reader.
 * Layout: 12-byte header ("PACK", uint32 dirofs, uint32 dirlen) followed by
 * 72-byte entries (char name[56], uint32 filepos, uint32 filelen,
 * uint32 compresslen, uint32 is_compressed).
 */
bool ReadDkPakDirectory(const stdfs::path &path, std::vector<ArchiveEntryInfo> &out)
{
    out.clear();
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    const std::streamoff end = file.tellg();
    if (!file || end < 12 || end > static_cast<std::streamoff>(UINT32_MAX)) {
        return false;
    }
    const uint32_t file_size = static_cast<uint32_t>(end);
    unsigned char header[12];
    file.seekg(0);
    if (!file.read(reinterpret_cast<char *>(header), sizeof(header))) {
        return false;
    }
    if (header[0] != 'P' || header[1] != 'A' || header[2] != 'C' || header[3] != 'K') {
        return false;
    }
    const uint32_t dir_ofs = LE32(header + 4);
    const uint32_t dir_len = LE32(header + 8);
    if (dir_len == 0 || (dir_len % 72u) != 0 || dir_len > 16u * 1024u * 1024u) {
        return false;
    }
    if (static_cast<uint64_t>(dir_ofs) + dir_len > file_size) {
        return false;
    }
    const uint32_t count = dir_len / 72u;
    if (count == 0 || count > 65535u) {
        return false;
    }
    std::vector<unsigned char> dir(dir_len);
    file.seekg(static_cast<std::streamoff>(dir_ofs));
    if (!file.read(reinterpret_cast<char *>(dir.data()), static_cast<std::streamsize>(dir_len))) {
        return false;
    }
    out.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        const unsigned char *rec = dir.data() + static_cast<size_t>(i) * 72u;
        const uint32_t entry_ofs = LE32(rec + 56);
        const uint32_t entry_len = LE32(rec + 60);
        const uint32_t comp_len = LE32(rec + 64);
        const uint32_t is_comp = LE32(rec + 68);
        if (is_comp > 1u) {
            return false;
        }
        const uint32_t stored_len = is_comp ? comp_len : entry_len;
        if (static_cast<uint64_t>(entry_ofs) + stored_len > file_size) {
            return false;
        }
        size_t nlen = 0;
        while (nlen < 56u && rec[nlen] != '\0') {
            ++nlen;
        }
        if (nlen == 0) {
            continue;
        }
        std::string raw(reinterpret_cast<const char *>(rec), nlen);
        out.push_back({ NormalizeLowerAscii(raw), entry_len, 0u });
    }
    return !out.empty();
}

/*
 * Bounded ZIP (.pk3 / .kpf) central-directory reader.
 * Layout: PKWARE APPNOTE 6.3.10 sections 4.3.12 and 4.3.16.
 * Mirrors fnTech3's startup archive identity reader without unpacking payloads.
 */
bool ReadZipDirectory(const stdfs::path &path, std::vector<ArchiveEntryInfo> &out)
{
    out.clear();
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    const std::streamoff end = file.tellg();
    if (!file || end < 22 || end > static_cast<std::streamoff>(UINT32_MAX)) {
        return false;
    }
    const uint32_t size = static_cast<uint32_t>(end);
    const uint32_t tail_size = size < 65557u ? size : 65557u;
    std::vector<unsigned char> tail(tail_size);
    file.seekg(static_cast<std::streamoff>(size - tail_size));
    if (!file.read(reinterpret_cast<char *>(tail.data()), static_cast<std::streamsize>(tail_size))) {
        return false;
    }
    size_t eocd = tail_size;
    for (size_t pos = tail_size - 22u; ; --pos) {
        if (LE32(&tail[pos]) == 0x06054b50u &&
            pos + 22u + LE16(&tail[pos + 20]) == tail_size) {
            eocd = pos;
            break;
        }
        if (pos == 0) {
            break;
        }
    }
    if (eocd == tail_size) {
        return false;
    }
    const unsigned char *e = &tail[eocd];
    const uint16_t count = LE16(e + 10);
    const uint32_t bytes = LE32(e + 12);
    const uint32_t offset = LE32(e + 16);
    if (LE16(e + 4) != 0 || LE16(e + 6) != 0 || LE16(e + 8) != count ||
        count == 0 || count == 65535u || bytes > 8u * 1024u * 1024u ||
        static_cast<uint64_t>(offset) + bytes != static_cast<uint64_t>(size - tail_size + eocd)) {
        return false;
    }
    std::vector<unsigned char> directory(bytes);
    file.seekg(static_cast<std::streamoff>(offset));
    if (!file.read(reinterpret_cast<char *>(directory.data()), static_cast<std::streamsize>(bytes))) {
        return false;
    }
    out.reserve(count);
    size_t pos = 0;
    for (uint16_t i = 0; i < count; ++i) {
        if (bytes - pos < 46u) {
            return false;
        }
        const unsigned char *h = directory.data() + pos;
        const uint16_t name_len = LE16(h + 28);
        const size_t record_size = 46u + name_len + LE16(h + 30) + LE16(h + 32);
        const uint16_t method = LE16(h + 10);
        if (LE32(h) != 0x02014b50u || record_size > bytes - pos ||
            name_len == 0 || LE16(h + 34) != 0 || (LE16(h + 8) & 1u) != 0 ||
            (method != 0 && method != 8) ||
            static_cast<uint64_t>(LE32(h + 42)) + 30u + LE32(h + 20) > offset) {
            return false;
        }
        std::string raw(reinterpret_cast<const char *>(h + 46), name_len);
        out.push_back({ NormalizeLowerAscii(raw), LE32(h + 24), LE32(h + 16) });
        pos += record_size;
    }
    return pos == bytes && !out.empty();
}

bool HasEntry(const std::vector<ArchiveEntryInfo> &entries, const char *name)
{
    for (const auto &e : entries) {
        if (e.name == name) {
            return true;
        }
    }
    return false;
}

bool HasAnyPrefix(const std::vector<ArchiveEntryInfo> &entries, const char *prefix)
{
    const size_t plen = std::strlen(prefix);
    for (const auto &e : entries) {
        if (e.name.size() >= plen && e.name.compare(0, plen, prefix) == 0) {
            return true;
        }
    }
    return false;
}

bool IsRecognizedQ2REKpf(const stdfs::path &kpf_path)
{
    std::vector<ArchiveEntryInfo> entries;
    if (!ReadZipDirectory(kpf_path, entries)) {
        return false;
    }
    return HasEntry(entries, "localization/loc_english.txt") ||
           HasEntry(entries, "progs/default.shader") ||
           HasEntry(entries, "gamecontrollerdb.txt");
}

bool IsRecognizedQ1REKpf(const stdfs::path &kpf_path)
{
    std::vector<ArchiveEntryInfo> entries;
    if (!ReadZipDirectory(kpf_path, entries)) {
        return false;
    }
    return HasEntry(entries, "localization/loc_english.txt") ||
           HasEntry(entries, "progs/default.shader") ||
           HasEntry(entries, "gamecontrollerdb.txt") ||
           HasAnyPrefix(entries, "localization/") ||
           HasAnyPrefix(entries, "shaders/") ||
           HasAnyPrefix(entries, "fonts/");
}

/*
 * Classify a Quake II family baseq2/pak0.pak archive.
 * Observed retail structures:
 *   - Q2 Retail (3.05..3.20): default.cfg + maps/base1.bsp + late-campaign
 *     maps (maps/boss1.bsp, maps/boss2.bsp, maps/biggun.bsp, maps/fact1.bsp).
 *   - Q2 Demo (3.05..3.20 shareware): default.cfg + maps/base1.bsp (without
 *     late-campaign maps boss1/boss2/biggun/fact1).
 *   - Q2 Test (Oct 1997): default.cfg + maps/demo1.bsp + maps/demo2.bsp +
 *     maps/demo3.bsp without maps/base1.bsp.
 *   - Q2RE: root carries Q2Game.kpf alongside baseq2/pak0.pak (with base1.bsp
 *     or base64.bsp).
 */
unsigned ClassifyQ2Pak0(const stdfs::path &pak0_path, bool has_valid_q2re_kpf)
{
    std::vector<ArchiveEntryInfo> entries;
    if (!ReadPakDirectory(pak0_path, entries)) {
        return FNTECH2_MARKER_UNRECOGNIZED_PAK;
    }

    const bool has_default_cfg = HasEntry(entries, "default.cfg");
    const bool has_base1 = HasEntry(entries, "maps/base1.bsp");
    const bool has_retail_late_map =
        HasEntry(entries, "maps/boss1.bsp") ||
        HasEntry(entries, "maps/boss2.bsp") ||
        HasEntry(entries, "maps/biggun.bsp") ||
        HasEntry(entries, "maps/fact1.bsp");
    const bool has_demo1 = HasEntry(entries, "maps/demo1.bsp");
    const bool has_demo2 = HasEntry(entries, "maps/demo2.bsp");
    const bool has_demo3 = HasEntry(entries, "maps/demo3.bsp");

    if (has_valid_q2re_kpf && has_default_cfg && has_base1) {
        return FNTECH2_MARKER_Q2RE;
    }
    if (has_default_cfg && has_base1 && has_retail_late_map) {
        return FNTECH2_MARKER_Q2;
    }
    if (has_default_cfg && has_demo1 && has_demo2 && has_demo3 && !has_base1) {
        return FNTECH2_MARKER_Q2_TEST;
    }
    if (has_default_cfg && has_base1 && !has_retail_late_map) {
        return FNTECH2_MARKER_Q2_DEMO;
    }
    return FNTECH2_MARKER_UNRECOGNIZED_PAK;
}

bool ZipEntriesHaveTfolExclusiveMarkers(const std::vector<ArchiveEntryInfo> &entries)
{
    if (HasEntry(entries, "music/barsong.ogg") ||
        HasEntry(entries, "models/objects/commentary/tris.md2") ||
        HasEntry(entries, "models/objects/bulletbox/tris.md2") ||
        HasEntry(entries, "models/objects/deck/tris.md2") ||
        HasEntry(entries, "gfx/particles/music1.tga") ||
        HasEntry(entries, "gfx/particles/heart.tga")) {
        return true;
    }
    if (HasAnyPrefix(entries, "gfx/loadscreen_gb.") ||
        HasAnyPrefix(entries, "pics/drunk.") ||
        HasAnyPrefix(entries, "pics/drunk_deck.")) {
        return true;
    }
    if (HasAnyPrefix(entries, "pics/title.") && HasAnyPrefix(entries, "pics/copyright.")) {
        return true;
    }
    return false;
}

/*
 * Classify Blendo Games KMQuake2 baseq2/pak0.pk3 (and any companion pak*.pk3
 * in baseq2/, such as TFoL's pak3_deck.pk3 or split paks).
 * Because TFoL bundles Gravity Bone's parlo1/hof1 maps inside its own release,
 * TFoL-exclusive markers take precedence so a TFoL install never collides with
 * standalone Gravity Bone.
 */
unsigned ClassifyBlendoPk3s(const stdfs::path &base_dir, const stdfs::path &pak0_pk3)
{
    std::vector<ArchiveEntryInfo> pak0_entries;
    if (!ReadZipDirectory(pak0_pk3, pak0_entries)) {
        return FNTECH2_MARKER_UNRECOGNIZED_PAK;
    }

    bool tfol_exclusive = ZipEntriesHaveTfolExclusiveMarkers(pak0_entries);
    if (!tfol_exclusive) {
        // Check companion pak*.pk3 archives in baseq2/ for TFoL markers (e.g. split paks / deck pak).
        std::error_code ec;
        stdfs::directory_iterator it(base_dir, stdfs::directory_options::skip_permission_denied, ec);
        const stdfs::directory_iterator end;
        for (unsigned seen = 0; !ec && it != end && seen < 128u; it.increment(ec), ++seen) {
            if (!IsRegularFile(it->path())) {
                continue;
            }
            const std::string leaf = it->path().filename().u8string();
            if (EqualsIgnoreCase(leaf.c_str(), "pak0.pk3") ||
                !EndsWithIgnoreCase(leaf.c_str(), ".pk3")) {
                continue;
            }
            std::vector<ArchiveEntryInfo> extra_entries;
            if (ReadZipDirectory(it->path(), extra_entries) &&
                ZipEntriesHaveTfolExclusiveMarkers(extra_entries)) {
                tfol_exclusive = true;
                break;
            }
        }
    }

    if (tfol_exclusive) {
        return FNTECH2_MARKER_TFOL;
    }

    const bool has_default_cfg = HasEntry(pak0_entries, "default.cfg");
    const bool has_parlo1 = HasEntry(pak0_entries, "maps/parlo1.bsp");
    const bool has_hof1 = HasEntry(pak0_entries, "maps/hof1.bsp");
    const bool has_gb_pics =
        HasAnyPrefix(pak0_entries, "pics/hint_title.") ||
        HasAnyPrefix(pak0_entries, "pics/viewfinder.") ||
        HasAnyPrefix(pak0_entries, "pics/contractcomplete.");

    if (has_default_cfg && has_parlo1 && has_hof1 && has_gb_pics) {
        return FNTECH2_MARKER_GRAVITYBONE;
    }

    return FNTECH2_MARKER_UNRECOGNIZED_PAK;
}

bool EntriesHaveAqtionMarkers(const std::vector<ArchiveEntryInfo> &entries)
{
    if (HasAnyPrefix(entries, "models/weapons/v_mp5/") ||
        HasAnyPrefix(entries, "models/weapons/v_mk23/") ||
        HasAnyPrefix(entries, "models/weapons/v_m4/") ||
        HasAnyPrefix(entries, "models/weapons/v_sniper/") ||
        HasAnyPrefix(entries, "models/weapons/v_handc/") ||
        HasAnyPrefix(entries, "models/weapons/v_dual/") ||
        HasAnyPrefix(entries, "models/weapons/v_knife/") ||
        HasAnyPrefix(entries, "models/items/kevlar/") ||
        HasAnyPrefix(entries, "models/items/laser/") ||
        HasAnyPrefix(entries, "models/items/silencer/") ||
        HasAnyPrefix(entries, "models/items/slippers/") ||
        HasAnyPrefix(entries, "pics/a_m_") ||
        HasAnyPrefix(entries, "pics/w_mp5") ||
        HasAnyPrefix(entries, "pics/w_mk23") ||
        HasAnyPrefix(entries, "pics/i_kevlar") ||
        HasAnyPrefix(entries, "pics/i_laser") ||
        HasAnyPrefix(entries, "pics/i_silencer") ||
        HasAnyPrefix(entries, "pics/i_slippers") ||
        HasAnyPrefix(entries, "pics/scope") ||
        HasAnyPrefix(entries, "sound/radio/") ||
        HasEntry(entries, "action.ini") ||
        HasEntry(entries, "config/action.ini") ||
        HasEntry(entries, "aqtion.cfg") ||
        HasEntry(entries, "action.cfg")) {
        return true;
    }
    return false;
}

/*
 * Classify a standalone AQtion / Action Quake 2 `action/` directory.
 * Checks loose AQtion/AQ2-TNG config/asset markers and `.pak`/`.pkz` archives.
 */
unsigned ClassifyAqtionDir(const stdfs::path &action_dir)
{
    if (action_dir.empty() || !IsDirectory(action_dir)) {
        return FNTECH2_MARKER_NONE;
    }

    // Loose standalone AQtion / AQ2-TNG markers
    if (!ResolveCaseInsensitiveEntry(action_dir, "action.ini", false).empty() ||
        !ResolveCaseInsensitiveEntry(action_dir, "aqtion.cfg", false).empty() ||
        !ResolveCaseInsensitiveEntry(action_dir, "action.cfg", false).empty() ||
        !ResolveCaseInsensitiveEntry(action_dir, "prules.ini", false).empty() ||
        !ResolveCaseInsensitiveEntry(action_dir, "aq2rtx.pkz", false).empty()) {
        return FNTECH2_MARKER_AQTION;
    }
    const stdfs::path cfg_dir = ResolveCaseInsensitiveEntry(action_dir, "config", true);
    if (!cfg_dir.empty() && !ResolveCaseInsensitiveEntry(cfg_dir, "action.ini", false).empty()) {
        return FNTECH2_MARKER_AQTION;
    }
    const stdfs::path players_dir = ResolveCaseInsensitiveEntry(action_dir, "players", true);
    if (!players_dir.empty() && !ResolveCaseInsensitiveEntry(players_dir, "actionmale", true).empty()) {
        return FNTECH2_MARKER_AQTION;
    }
    const stdfs::path models_dir = ResolveCaseInsensitiveEntry(action_dir, "models", true);
    if (!models_dir.empty()) {
        const stdfs::path weapons_dir = ResolveCaseInsensitiveEntry(models_dir, "weapons", true);
        if (!weapons_dir.empty() &&
            (!ResolveCaseInsensitiveEntry(weapons_dir, "v_mp5", true).empty() ||
             !ResolveCaseInsensitiveEntry(weapons_dir, "v_mk23", true).empty())) {
            return FNTECH2_MARKER_AQTION;
        }
    }

    // Inspect .pak and .pkz archives inside action/
    bool saw_archive = false;
    std::error_code ec;
    stdfs::directory_iterator it(action_dir, stdfs::directory_options::skip_permission_denied, ec);
    const stdfs::directory_iterator end;
    for (unsigned seen = 0; !ec && it != end && seen < 64u; it.increment(ec), ++seen) {
        if (!IsRegularFile(it->path())) {
            continue;
        }
        const std::string leaf = it->path().filename().u8string();
        std::vector<ArchiveEntryInfo> entries;
        if (EndsWithIgnoreCase(leaf.c_str(), ".pak")) {
            saw_archive = true;
            if (ReadPakDirectory(it->path(), entries) && EntriesHaveAqtionMarkers(entries)) {
                return FNTECH2_MARKER_AQTION;
            }
        } else if (EndsWithIgnoreCase(leaf.c_str(), ".pkz")) {
            saw_archive = true;
            if (ReadZipDirectory(it->path(), entries) && EntriesHaveAqtionMarkers(entries)) {
                return FNTECH2_MARKER_AQTION;
            }
        }
    }

    return saw_archive ? FNTECH2_MARKER_UNRECOGNIZED_PAK : FNTECH2_MARKER_NONE;
}

bool EntriesHaveQ1Markers(const std::vector<ArchiveEntryInfo> &entries)
{
    if (HasEntry(entries, "progs.dat") ||
        HasEntry(entries, "gfx.wad") ||
        HasEntry(entries, "gfx/palette.lmp") ||
        HasEntry(entries, "quake.rc") ||
        HasEntry(entries, "maps/start.bsp") ||
        HasEntry(entries, "maps/e1m1.bsp") ||
        HasEntry(entries, "demo1.dem") ||
        HasEntry(entries, "progs/player.mdl")) {
        return true;
    }
    return false;
}

unsigned ClassifyQ1Dir(const stdfs::path &id1_dir)
{
    if (id1_dir.empty() || !IsDirectory(id1_dir)) {
        return FNTECH2_MARKER_NONE;
    }

    // Loose Quake 1 retail files in id1/
    if (!ResolveCaseInsensitiveEntry(id1_dir, "progs.dat", false).empty() ||
        !ResolveCaseInsensitiveEntry(id1_dir, "gfx.wad", false).empty() ||
        !ResolveCaseInsensitiveEntry(id1_dir, "quake.rc", false).empty()) {
        return FNTECH2_MARKER_Q1;
    }

    const stdfs::path gfx_dir = ResolveCaseInsensitiveEntry(id1_dir, "gfx", true);
    if (!gfx_dir.empty() &&
        (!ResolveCaseInsensitiveEntry(gfx_dir, "palette.lmp", false).empty() ||
         !ResolveCaseInsensitiveEntry(gfx_dir, "colormap.lmp", false).empty())) {
        return FNTECH2_MARKER_Q1;
    }

    const stdfs::path maps_dir = ResolveCaseInsensitiveEntry(id1_dir, "maps", true);
    if (!maps_dir.empty() &&
        (!ResolveCaseInsensitiveEntry(maps_dir, "start.bsp", false).empty() ||
         !ResolveCaseInsensitiveEntry(maps_dir, "e1m1.bsp", false).empty())) {
        return FNTECH2_MARKER_Q1;
    }

    // Inspect .pak and .pk3 archives inside id1/
    bool saw_archive = false;
    std::error_code ec;
    stdfs::directory_iterator it(id1_dir, stdfs::directory_options::skip_permission_denied, ec);
    const stdfs::directory_iterator end;
    for (unsigned seen = 0; !ec && it != end && seen < 64u; it.increment(ec), ++seen) {
        if (!IsRegularFile(it->path())) {
            continue;
        }
        const std::string leaf = it->path().filename().u8string();
        std::vector<ArchiveEntryInfo> entries;
        if (EndsWithIgnoreCase(leaf.c_str(), ".pak")) {
            saw_archive = true;
            if (ReadPakDirectory(it->path(), entries) && EntriesHaveQ1Markers(entries)) {
                return FNTECH2_MARKER_Q1;
            }
        } else if (EndsWithIgnoreCase(leaf.c_str(), ".pk3")) {
            saw_archive = true;
            if (ReadZipDirectory(it->path(), entries) && EntriesHaveQ1Markers(entries)) {
                return FNTECH2_MARKER_Q1;
            }
        }
    }

    return saw_archive ? FNTECH2_MARKER_UNRECOGNIZED_PAK : FNTECH2_MARKER_NONE;
}

bool EntriesHaveHexen2Markers(const std::vector<ArchiveEntryInfo> &entries)
{
    if (HasEntry(entries, "strings.txt") ||
        HasEntry(entries, "puzzles.txt") ||
        HasEntry(entries, "gfx/tinttab.lmp") ||
        HasEntry(entries, "gfx/tinttab2.lmp") ||
        HasEntry(entries, "gfx/topbar1.lmp") ||
        HasEntry(entries, "maps/demo1.bsp") ||
        HasEntry(entries, "maps/village1.bsp") ||
        HasEntry(entries, "maps/keep1.bsp") ||
        HasEntry(entries, "maps/tibet1.bsp") ||
        HasEntry(entries, "models/paladin.mdl") ||
        HasEntry(entries, "models/crusader.mdl") ||
        HasEntry(entries, "models/necro.mdl") ||
        HasEntry(entries, "models/assassin.mdl") ||
        HasEntry(entries, "models/succubus.mdl")) {
        return true;
    }
    return false;
}

unsigned ClassifyHexen2Dir(const stdfs::path &data1_dir)
{
    if (data1_dir.empty() || !IsDirectory(data1_dir)) {
        return FNTECH2_MARKER_NONE;
    }

    // Loose Hexen II retail files in data1/
    if (!ResolveCaseInsensitiveEntry(data1_dir, "strings.txt", false).empty() ||
        !ResolveCaseInsensitiveEntry(data1_dir, "puzzles.txt", false).empty() ||
        !ResolveCaseInsensitiveEntry(data1_dir, "hexen.rc", false).empty()) {
        return FNTECH2_MARKER_HEXEN2;
    }

    const stdfs::path gfx_dir = ResolveCaseInsensitiveEntry(data1_dir, "gfx", true);
    if (!gfx_dir.empty() &&
        (!ResolveCaseInsensitiveEntry(gfx_dir, "tinttab.lmp", false).empty() ||
         !ResolveCaseInsensitiveEntry(gfx_dir, "topbar1.lmp", false).empty())) {
        return FNTECH2_MARKER_HEXEN2;
    }

    const stdfs::path maps_dir = ResolveCaseInsensitiveEntry(data1_dir, "maps", true);
    if (!maps_dir.empty() &&
        (!ResolveCaseInsensitiveEntry(maps_dir, "demo1.bsp", false).empty() ||
         !ResolveCaseInsensitiveEntry(maps_dir, "village1.bsp", false).empty() ||
         !ResolveCaseInsensitiveEntry(maps_dir, "keep1.bsp", false).empty())) {
        return FNTECH2_MARKER_HEXEN2;
    }

    // Inspect .pak and .pk3 archives inside data1/
    bool saw_archive = false;
    std::error_code ec;
    stdfs::directory_iterator it(data1_dir, stdfs::directory_options::skip_permission_denied, ec);
    const stdfs::directory_iterator end;
    for (unsigned seen = 0; !ec && it != end && seen < 64u; it.increment(ec), ++seen) {
        if (!IsRegularFile(it->path())) {
            continue;
        }
        const std::string leaf = it->path().filename().u8string();
        std::vector<ArchiveEntryInfo> entries;
        if (EndsWithIgnoreCase(leaf.c_str(), ".pak")) {
            saw_archive = true;
            if (ReadPakDirectory(it->path(), entries) && EntriesHaveHexen2Markers(entries)) {
                return FNTECH2_MARKER_HEXEN2;
            }
        } else if (EndsWithIgnoreCase(leaf.c_str(), ".pk3")) {
            saw_archive = true;
            if (ReadZipDirectory(it->path(), entries) && EntriesHaveHexen2Markers(entries)) {
                return FNTECH2_MARKER_HEXEN2;
            }
        }
    }

    return saw_archive ? FNTECH2_MARKER_UNRECOGNIZED_PAK : FNTECH2_MARKER_NONE;
}

bool EntriesHaveDDayMarkers(const std::vector<ArchiveEntryInfo> &entries)
{
    if (HasEntry(entries, "maps/dday1.bsp") ||
        HasEntry(entries, "maps/dday2.bsp") ||
        HasEntry(entries, "maps/inland1.bsp") ||
        HasEntry(entries, "maps/invade1.bsp") ||
        HasEntry(entries, "maps/soviet1.bsp") ||
        HasEntry(entries, "ents/dday1.ent") ||
        HasEntry(entries, "cfg/dday1.cfg") ||
        HasEntry(entries, "pics/a_m1.pcx") ||
        HasEntry(entries, "pics/a_m98k.pcx") ||
        HasEntry(entries, "pics/a_bar.pcx") ||
        HasEntry(entries, "pics/a_mp40.pcx") ||
        HasAnyPrefix(entries, "models/weapons/usa/") ||
        HasAnyPrefix(entries, "models/weapons/grm/") ||
        HasAnyPrefix(entries, "models/weapons/v_binoculars/") ||
        HasAnyPrefix(entries, "players/usa/") ||
        HasAnyPrefix(entries, "players/grm/")) {
        return true;
    }
    return false;
}

/*
 * Classify a standalone D-Day: Normandy `dday/` directory.
 * Checks loose D-Day config/map/faction asset markers and `.pak`/`.pkz` archives.
 */
unsigned ClassifyDDayDir(const stdfs::path &dday_dir)
{
    if (dday_dir.empty() || !IsDirectory(dday_dir)) {
        return FNTECH2_MARKER_NONE;
    }

    const stdfs::path maps_dir = ResolveCaseInsensitiveEntry(dday_dir, "maps", true);
    if (!maps_dir.empty() &&
        (!ResolveCaseInsensitiveEntry(maps_dir, "dday1.bsp", false).empty() ||
         !ResolveCaseInsensitiveEntry(maps_dir, "dday2.bsp", false).empty() ||
         !ResolveCaseInsensitiveEntry(maps_dir, "inland1.bsp", false).empty() ||
         !ResolveCaseInsensitiveEntry(maps_dir, "invade1.bsp", false).empty() ||
         !ResolveCaseInsensitiveEntry(maps_dir, "soviet1.bsp", false).empty())) {
        return FNTECH2_MARKER_DDAY;
    }

    const stdfs::path ents_dir = ResolveCaseInsensitiveEntry(dday_dir, "ents", true);
    if (!ents_dir.empty() &&
        (!ResolveCaseInsensitiveEntry(ents_dir, "dday1.ent", false).empty() ||
         !ResolveCaseInsensitiveEntry(ents_dir, "dday2.ent", false).empty())) {
        return FNTECH2_MARKER_DDAY;
    }

    const stdfs::path cfg_dir = ResolveCaseInsensitiveEntry(dday_dir, "cfg", true);
    if (!cfg_dir.empty() && !ResolveCaseInsensitiveEntry(cfg_dir, "dday1.cfg", false).empty()) {
        return FNTECH2_MARKER_DDAY;
    }

    const stdfs::path players_dir = ResolveCaseInsensitiveEntry(dday_dir, "players", true);
    if (!players_dir.empty() &&
        (!ResolveCaseInsensitiveEntry(players_dir, "usa", true).empty() ||
         !ResolveCaseInsensitiveEntry(players_dir, "grm", true).empty())) {
        return FNTECH2_MARKER_DDAY;
    }

    const stdfs::path models_dir = ResolveCaseInsensitiveEntry(dday_dir, "models", true);
    if (!models_dir.empty()) {
        const stdfs::path weapons_dir = ResolveCaseInsensitiveEntry(models_dir, "weapons", true);
        if (!weapons_dir.empty() &&
            (!ResolveCaseInsensitiveEntry(weapons_dir, "usa", true).empty() ||
             !ResolveCaseInsensitiveEntry(weapons_dir, "grm", true).empty() ||
             !ResolveCaseInsensitiveEntry(weapons_dir, "v_binoculars", true).empty())) {
            return FNTECH2_MARKER_DDAY;
        }
    }

    const stdfs::path pics_dir = ResolveCaseInsensitiveEntry(dday_dir, "pics", true);
    if (!pics_dir.empty() &&
        (!ResolveCaseInsensitiveEntry(pics_dir, "a_m1.pcx", false).empty() ||
         !ResolveCaseInsensitiveEntry(pics_dir, "a_m98k.pcx", false).empty() ||
         !ResolveCaseInsensitiveEntry(pics_dir, "a_bar.pcx", false).empty() ||
         !ResolveCaseInsensitiveEntry(pics_dir, "a_mp40.pcx", false).empty())) {
        return FNTECH2_MARKER_DDAY;
    }

    // Inspect .pak and .pkz archives inside dday/
    bool saw_archive = false;
    std::error_code ec;
    stdfs::directory_iterator it(dday_dir, stdfs::directory_options::skip_permission_denied, ec);
    const stdfs::directory_iterator end;
    for (unsigned seen = 0; !ec && it != end && seen < 64u; it.increment(ec), ++seen) {
        if (!IsRegularFile(it->path())) {
            continue;
        }
        const std::string leaf = it->path().filename().u8string();
        std::vector<ArchiveEntryInfo> entries;
        if (EndsWithIgnoreCase(leaf.c_str(), ".pak")) {
            saw_archive = true;
            if (ReadPakDirectory(it->path(), entries) && EntriesHaveDDayMarkers(entries)) {
                return FNTECH2_MARKER_DDAY;
            }
        } else if (EndsWithIgnoreCase(leaf.c_str(), ".pkz")) {
            saw_archive = true;
            if (ReadZipDirectory(it->path(), entries) && EntriesHaveDDayMarkers(entries)) {
                return FNTECH2_MARKER_DDAY;
            }
        }
    }

    return saw_archive ? FNTECH2_MARKER_UNRECOGNIZED_PAK : FNTECH2_MARKER_NONE;
}

bool EntriesHavePaintball2Markers(const std::vector<ArchiveEntryInfo> &entries)
{
    if (HasEntry(entries, "maps/pb2dm1.bsp") ||
        HasEntry(entries, "maps/arenaball.bsp") ||
        HasEntry(entries, "maps/midnight2.bsp") ||
        HasEntry(entries, "maps/hca_fort.bsp") ||
        HasEntry(entries, "maps/siegecastle.bsp") ||
        HasEntry(entries, "maps/pball_shreds1.bsp") ||
        HasEntry(entries, "pics/mask_r.tga") ||
        HasEntry(entries, "pics/mask_b.tga") ||
        HasEntry(entries, "pics/aliveb0.pcx") ||
        HasEntry(entries, "pics/co2bar1.pcx") ||
        HasEntry(entries, "pics/pbscores.tga") ||
        HasEntry(entries, "players/male/pb2r.skin") ||
        HasEntry(entries, "players/male/pb2b.skin") ||
        HasEntry(entries, "scripts/hr4.txt") ||
        HasEntry(entries, "configs/rotation.txt") ||
        HasAnyPrefix(entries, "models/weapons/v_pgp/") ||
        HasAnyPrefix(entries, "models/weapons/v_68carbine/") ||
        HasAnyPrefix(entries, "models/weapons/g_68carbine/")) {
        return true;
    }
    return false;
}

/*
 * Classify a standalone Digital Paint: Paintball 2 `pball/` directory.
 * Official Paintball 2 ships loose files under `pball/` (no `.pak` files),
 * so check distinctive loose maps/pics/players/weapons/scripts/configs as
 * well as `.pak`/`.pkz` archives if present.
 */
unsigned ClassifyPaintball2Dir(const stdfs::path &pball_dir)
{
    if (pball_dir.empty() || !IsDirectory(pball_dir)) {
        return FNTECH2_MARKER_NONE;
    }

    const stdfs::path maps_dir = ResolveCaseInsensitiveEntry(pball_dir, "maps", true);
    if (!maps_dir.empty() &&
        (!ResolveCaseInsensitiveEntry(maps_dir, "pb2dm1.bsp", false).empty() ||
         !ResolveCaseInsensitiveEntry(maps_dir, "arenaball.bsp", false).empty() ||
         !ResolveCaseInsensitiveEntry(maps_dir, "midnight2.bsp", false).empty() ||
         !ResolveCaseInsensitiveEntry(maps_dir, "hca_fort.bsp", false).empty() ||
         !ResolveCaseInsensitiveEntry(maps_dir, "siegecastle.bsp", false).empty() ||
         !ResolveCaseInsensitiveEntry(maps_dir, "pball_shreds1.bsp", false).empty())) {
        return FNTECH2_MARKER_PAINTBALL2;
    }

    const stdfs::path pics_dir = ResolveCaseInsensitiveEntry(pball_dir, "pics", true);
    if (!pics_dir.empty() &&
        (!ResolveCaseInsensitiveEntry(pics_dir, "mask_r.tga", false).empty() ||
         !ResolveCaseInsensitiveEntry(pics_dir, "mask_b.tga", false).empty() ||
         !ResolveCaseInsensitiveEntry(pics_dir, "aliveb0.pcx", false).empty() ||
         !ResolveCaseInsensitiveEntry(pics_dir, "co2bar1.pcx", false).empty() ||
         !ResolveCaseInsensitiveEntry(pics_dir, "pbscores.tga", false).empty())) {
        return FNTECH2_MARKER_PAINTBALL2;
    }

    const stdfs::path players_dir = ResolveCaseInsensitiveEntry(pball_dir, "players", true);
    if (!players_dir.empty()) {
        const stdfs::path male_dir = ResolveCaseInsensitiveEntry(players_dir, "male", true);
        if (!male_dir.empty() &&
            (!ResolveCaseInsensitiveEntry(male_dir, "pb2r.skin", false).empty() ||
             !ResolveCaseInsensitiveEntry(male_dir, "pb2b.skin", false).empty())) {
            return FNTECH2_MARKER_PAINTBALL2;
        }
    }

    const stdfs::path models_dir = ResolveCaseInsensitiveEntry(pball_dir, "models", true);
    if (!models_dir.empty()) {
        const stdfs::path weapons_dir = ResolveCaseInsensitiveEntry(models_dir, "weapons", true);
        if (!weapons_dir.empty() &&
            (!ResolveCaseInsensitiveEntry(weapons_dir, "v_pgp", true).empty() ||
             !ResolveCaseInsensitiveEntry(weapons_dir, "v_68carbine", true).empty() ||
             !ResolveCaseInsensitiveEntry(weapons_dir, "g_68carbine", true).empty())) {
            return FNTECH2_MARKER_PAINTBALL2;
        }
    }

    const stdfs::path scripts_dir = ResolveCaseInsensitiveEntry(pball_dir, "scripts", true);
    if (!scripts_dir.empty() &&
        (!ResolveCaseInsensitiveEntry(scripts_dir, "hr4.txt", false).empty() ||
         !ResolveCaseInsensitiveEntry(scripts_dir, "hud.txt", false).empty())) {
        return FNTECH2_MARKER_PAINTBALL2;
    }

    const stdfs::path configs_dir = ResolveCaseInsensitiveEntry(pball_dir, "configs", true);
    if (!configs_dir.empty() &&
        !ResolveCaseInsensitiveEntry(configs_dir, "default.cfg", false).empty() &&
        !ResolveCaseInsensitiveEntry(configs_dir, "rotation.txt", false).empty()) {
        return FNTECH2_MARKER_PAINTBALL2;
    }

    // Inspect .pak and .pkz archives inside pball/
    bool saw_archive = false;
    std::error_code ec;
    stdfs::directory_iterator it(pball_dir, stdfs::directory_options::skip_permission_denied, ec);
    const stdfs::directory_iterator end;
    for (unsigned seen = 0; !ec && it != end && seen < 64u; it.increment(ec), ++seen) {
        if (!IsRegularFile(it->path())) {
            continue;
        }
        const std::string leaf = it->path().filename().u8string();
        std::vector<ArchiveEntryInfo> entries;
        if (EndsWithIgnoreCase(leaf.c_str(), ".pak")) {
            saw_archive = true;
            if (ReadPakDirectory(it->path(), entries) && EntriesHavePaintball2Markers(entries)) {
                return FNTECH2_MARKER_PAINTBALL2;
            }
        } else if (EndsWithIgnoreCase(leaf.c_str(), ".pkz")) {
            saw_archive = true;
            if (ReadZipDirectory(it->path(), entries) && EntriesHavePaintball2Markers(entries)) {
                return FNTECH2_MARKER_PAINTBALL2;
            }
        }
    }

    return saw_archive ? FNTECH2_MARKER_UNRECOGNIZED_PAK : FNTECH2_MARKER_NONE;
}

bool EntriesHaveKingpinMarkers(const std::vector<ArchiveEntryInfo> &entries)
{
    if (HasEntry(entries, "maps/sr1.bsp") ||
        HasEntry(entries, "maps/sr2.bsp") ||
        HasEntry(entries, "maps/sr3.bsp") ||
        HasEntry(entries, "maps/bar_sr.bsp") ||
        HasEntry(entries, "maps/pawn_sr.bsp") ||
        HasEntry(entries, "maps/pv_h.bsp") ||
        HasEntry(entries, "maps/pv_b.bsp") ||
        HasEntry(entries, "maps/sy_h.bsp") ||
        HasEntry(entries, "maps/steeltown.bsp") ||
        HasEntry(entries, "maps/rc1.bsp") ||
        HasEntry(entries, "maps/kpdm1.bsp") ||
        HasEntry(entries, "maps/kpdm2.bsp") ||
        HasEntry(entries, "maps/kpdm3.bsp") ||
        HasEntry(entries, "maps/kpdm4.bsp") ||
        HasEntry(entries, "maps/kpdm5.bsp") ||
        HasEntry(entries, "pics/kingpin.tga") ||
        HasEntry(entries, "pics/hud_0.tga") ||
        HasEntry(entries, "pics/ghud_0.tga") ||
        HasEntry(entries, "pics/head_pos.tga") ||
        HasEntry(entries, "env/srft.tga") ||
        HasAnyPrefix(entries, "models/actors/thug/") ||
        HasAnyPrefix(entries, "models/actors/bitch/") ||
        HasAnyPrefix(entries, "models/actors/punk/") ||
        HasAnyPrefix(entries, "models/actors/runt/") ||
        HasAnyPrefix(entries, "models/actors/whore/") ||
        HasAnyPrefix(entries, "navdata/")) {
        return true;
    }
    return false;
}

bool EntriesHaveSoFMarkers(const std::vector<ArchiveEntryInfo> &entries)
{
    if (HasEntry(entries, "pics/console/logo_sof.m32") ||
        HasEntry(entries, "pics/interface2/frame_health.m32") ||
        HasEntry(entries, "pics/sky/ny.txt") ||
        HasEntry(entries, "pics/sky/tut.txt") ||
        HasEntry(entries, "maps/tut1.bsp") ||
        HasEntry(entries, "maps/tsr1.bsp") ||
        HasEntry(entries, "maps/trn1.bsp") ||
        HasEntry(entries, "maps/kos1.bsp") ||
        HasEntry(entries, "maps/sib1.bsp") ||
        HasEntry(entries, "maps/nyc1.bsp") ||
        HasEntry(entries, "maps/ger1.bsp") ||
        HasEntry(entries, "maps/dm/nycdm1.bsp") ||
        HasEntry(entries, "strip/arm1.sp") ||
        HasAnyPrefix(entries, "ghoul/weapon/inview/") ||
        HasAnyPrefix(entries, "ghoul/pmodels/") ||
        HasAnyPrefix(entries, "ghoul/enemy/meso/")) {
        return true;
    }
    return false;
}

bool EntriesHaveDaikatanaMarkers(const std::vector<ArchiveEntryInfo> &entries)
{
    if (HasEntry(entries, "maps/e1m1a.bsp") ||
        HasEntry(entries, "maps/e1m1b.bsp") ||
        HasEntry(entries, "maps/e1dm1.bsp") ||
        HasEntry(entries, "maps/e2m2a.bsp") ||
        HasEntry(entries, "maps/e3m2a.bsp") ||
        HasEntry(entries, "maps/e3dm2.bsp") ||
        HasEntry(entries, "maps/e4m1a.bsp") ||
        HasEntry(entries, "models/characters/hiro.dkm") ||
        HasEntry(entries, "models/characters/mikiko.dkm") ||
        HasEntry(entries, "models/characters/superfly.dkm") ||
        HasEntry(entries, "models/e1/w_daikatana.dkm") ||
        HasEntry(entries, "models/e1/w_ionblaster.dkm") ||
        HasEntry(entries, "models/e1/m_frog.dkm") ||
        HasEntry(entries, "pics/dkchars.pcx") ||
        HasEntry(entries, "pics/dkqcon.pcx") ||
        HasEntry(entries, "fonts/con_font.dkf") ||
        HasEntry(entries, "pics/statusbar/hiro.tga") ||
        HasEntry(entries, "env/32bit/e1m1bk.tga") ||
        HasAnyPrefix(entries, "models/characters/hiro.")) {
        return true;
    }
    return false;
}

/*
 * Bounded SiN .sin archive directory reader supporting both classic Ritual
 * SPAK ("SPAK", 128-byte entries with 120-byte paths) and SiN Reloaded SRPK
 * ("SRPK", 32-byte header, 16-byte 64-bit entries, packed string table).
 */
bool ReadSinArchiveDirectory(const stdfs::path &path, std::vector<ArchiveEntryInfo> &out)
{
    out.clear();
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    const std::streamoff end = file.tellg();
    if (!file || end < 12) {
        return false;
    }
    const uint64_t file_size = static_cast<uint64_t>(end);
    unsigned char hdr[32] = {};
    const size_t head_len = file_size < sizeof(hdr) ? static_cast<size_t>(file_size) : sizeof(hdr);
    file.seekg(0);
    if (!file.read(reinterpret_cast<char *>(hdr), static_cast<std::streamsize>(head_len))) {
        return false;
    }

    if (hdr[0] == 'S' && hdr[1] == 'P' && hdr[2] == 'A' && hdr[3] == 'K') {
        if (file_size > static_cast<uint64_t>(UINT32_MAX)) {
            return false;
        }
        const uint32_t dir_ofs = LE32(hdr + 4);
        const uint32_t dir_len = LE32(hdr + 8);
        if (dir_len == 0 || (dir_len % 128u) != 0 || dir_len > 16u * 1024u * 1024u) {
            return false;
        }
        if (static_cast<uint64_t>(dir_ofs) + dir_len > file_size) {
            return false;
        }
        const uint32_t count = dir_len / 128u;
        if (count == 0 || count > 65536u) {
            return false;
        }
        std::vector<unsigned char> dir(dir_len);
        file.seekg(static_cast<std::streamoff>(dir_ofs));
        if (!file.read(reinterpret_cast<char *>(dir.data()), static_cast<std::streamsize>(dir_len))) {
            return false;
        }
        out.reserve(count);
        for (uint32_t i = 0; i < count; ++i) {
            const unsigned char *rec = dir.data() + static_cast<size_t>(i) * 128u;
            const uint32_t entry_ofs = LE32(rec + 120);
            const uint32_t entry_len = LE32(rec + 124);
            if (static_cast<uint64_t>(entry_ofs) + entry_len > file_size) {
                return false;
            }
            size_t nlen = 0;
            while (nlen < 120u && rec[nlen] != '\0') {
                ++nlen;
            }
            if (nlen == 0) {
                continue;
            }
            std::string raw(reinterpret_cast<const char *>(rec), nlen);
            out.push_back({ NormalizeLowerAscii(raw), entry_len, 0u });
        }
        return !out.empty();
    }

    if (head_len >= 32 && hdr[0] == 'S' && hdr[1] == 'R' && hdr[2] == 'P' && hdr[3] == 'K') {
        const uint32_t version = LE32(hdr + 4);
        const uint64_t entries_ofs = LE64(hdr + 8);
        const uint64_t names_ofs = LE64(hdr + 16);
        const uint32_t entry_count = LE32(hdr + 24);
        const uint32_t names_size = LE32(hdr + 28);
        if (version != 0u || entry_count == 0u || entry_count > 65536u ||
            names_size == 0u || names_size > 16u * 1024u * 1024u) {
            return false;
        }
        const uint64_t entries_bytes = static_cast<uint64_t>(entry_count) * 16u;
        if (entries_ofs > file_size || entries_bytes > file_size - entries_ofs ||
            names_ofs > file_size || static_cast<uint64_t>(names_size) > file_size - names_ofs) {
            return false;
        }
        std::vector<unsigned char> names(names_size);
        file.seekg(static_cast<std::streamoff>(names_ofs));
        if (!file.read(reinterpret_cast<char *>(names.data()), static_cast<std::streamsize>(names_size))) {
            return false;
        }
        std::vector<unsigned char> table(static_cast<size_t>(entries_bytes));
        file.seekg(static_cast<std::streamoff>(entries_ofs));
        if (!file.read(reinterpret_cast<char *>(table.data()), static_cast<std::streamsize>(entries_bytes))) {
            return false;
        }
        out.reserve(entry_count);
        for (uint32_t i = 0; i < entry_count; ++i) {
            const unsigned char *rec = table.data() + static_cast<size_t>(i) * 16u;
            const uint64_t entry_ofs = LE64(rec + 0);
            const uint32_t entry_len = LE32(rec + 8);
            const uint32_t name_ofs = LE32(rec + 12);
            if (entry_ofs > file_size || static_cast<uint64_t>(entry_len) > file_size - entry_ofs ||
                name_ofs >= names_size) {
                return false;
            }
            size_t nlen = 0;
            while (name_ofs + nlen < names_size && names[name_ofs + nlen] != '\0') {
                ++nlen;
            }
            if (nlen == 0 || name_ofs + nlen >= names_size) {
                return false;
            }
            std::string raw(reinterpret_cast<const char *>(names.data() + name_ofs), nlen);
            out.push_back({ NormalizeLowerAscii(raw), entry_len, 0u });
        }
        return !out.empty();
    }

    return false;
}

bool EntriesHaveSiNMarkers(const std::vector<ArchiveEntryInfo> &entries)
{
    for (const auto &entry : entries) {
        const std::string &n = entry.name;
        if (EndsWithIgnoreCase(n.c_str(), ".swl") ||
            EndsWithIgnoreCase(n.c_str(), ".sbm") ||
            EndsWithIgnoreCase(n.c_str(), ".sam") ||
            EndsWithIgnoreCase(n.c_str(), ".hdh") ||
            EndsWithIgnoreCase(n.c_str(), ".mnu") ||
            (n.rfind("models/", 0) == 0 && EndsWithIgnoreCase(n.c_str(), ".def")) ||
            (n.rfind("music/", 0) == 0 && EndsWithIgnoreCase(n.c_str(), ".mus")) ||
            (n.rfind("maps/", 0) == 0 && EndsWithIgnoreCase(n.c_str(), ".bsp"))) {
            return true;
        }
    }
    return false;
}

bool EntriesHaveHeretic2Markers(const std::vector<ArchiveEntryInfo> &entries)
{
    for (const ArchiveEntryInfo &e : entries) {
        if (e.name == "maps/ssdocks.bsp" ||
            e.name == "maps/tutorial.bsp" ||
            e.name == "maps/sswarehouse.bsp" ||
            e.name == "maps/dmandoria.bsp" ||
            e.name == "models/player/elf/tris.fm" ||
            e.name == "pics/misc/font1.fnt" ||
            e.name == "book/back/b_conback8.bk" ||
            e.name == "gamemsg.txt" ||
            e.name == "levelmsg.txt") {
            return true;
        }
    }
    return false;
}

/*
 * Classify a Kingpin: Life of Crime `main/` directory.
 * Checks loose Kingpin maps/actors/navdata/pics markers and `.pak`/`.pkz`
 * archives (retail and official demo ship `main/pak0.pak` / `main/Pak0.pak`).
 */
unsigned ClassifyKingpinDir(const stdfs::path &main_dir)
{
    if (main_dir.empty() || !IsDirectory(main_dir)) {
        return FNTECH2_MARKER_NONE;
    }

    const stdfs::path maps_dir = ResolveCaseInsensitiveEntry(main_dir, "maps", true);
    if (!maps_dir.empty() &&
        (!ResolveCaseInsensitiveEntry(maps_dir, "sr1.bsp", false).empty() ||
         !ResolveCaseInsensitiveEntry(maps_dir, "sr2.bsp", false).empty() ||
         !ResolveCaseInsensitiveEntry(maps_dir, "bar_sr.bsp", false).empty() ||
         !ResolveCaseInsensitiveEntry(maps_dir, "pv_h.bsp", false).empty() ||
         !ResolveCaseInsensitiveEntry(maps_dir, "kpdm1.bsp", false).empty())) {
        return FNTECH2_MARKER_KINGPIN;
    }

    const stdfs::path navdata_dir = ResolveCaseInsensitiveEntry(main_dir, "navdata", true);
    if (!navdata_dir.empty() &&
        (!ResolveCaseInsensitiveEntry(navdata_dir, "sr1.nav", false).empty() ||
         !ResolveCaseInsensitiveEntry(navdata_dir, "pv_h.nav", false).empty() ||
         !ResolveCaseInsensitiveEntry(navdata_dir, "kpdm1.nav", false).empty())) {
        return FNTECH2_MARKER_KINGPIN;
    }

    const stdfs::path models_dir = ResolveCaseInsensitiveEntry(main_dir, "models", true);
    if (!models_dir.empty()) {
        const stdfs::path actors_dir = ResolveCaseInsensitiveEntry(models_dir, "actors", true);
        if (!actors_dir.empty() &&
            (!ResolveCaseInsensitiveEntry(actors_dir, "thug", true).empty() ||
             !ResolveCaseInsensitiveEntry(actors_dir, "bitch", true).empty() ||
             !ResolveCaseInsensitiveEntry(actors_dir, "punk", true).empty())) {
            return FNTECH2_MARKER_KINGPIN;
        }
    }

    const stdfs::path pics_dir = ResolveCaseInsensitiveEntry(main_dir, "pics", true);
    if (!pics_dir.empty() &&
        (!ResolveCaseInsensitiveEntry(pics_dir, "kingpin.tga", false).empty() ||
         !ResolveCaseInsensitiveEntry(pics_dir, "hud_0.tga", false).empty() ||
         !ResolveCaseInsensitiveEntry(pics_dir, "head_pos.tga", false).empty())) {
        return FNTECH2_MARKER_KINGPIN;
    }

    // Inspect .pak and .pkz archives inside main/
    bool saw_archive = false;
    std::error_code ec;
    stdfs::directory_iterator it(main_dir, stdfs::directory_options::skip_permission_denied, ec);
    const stdfs::directory_iterator end;
    for (unsigned seen = 0; !ec && it != end && seen < 64u; it.increment(ec), ++seen) {
        if (!IsRegularFile(it->path())) {
            continue;
        }
        const std::string leaf = it->path().filename().u8string();
        std::vector<ArchiveEntryInfo> entries;
        if (EndsWithIgnoreCase(leaf.c_str(), ".pak")) {
            saw_archive = true;
            if (ReadPakDirectory(it->path(), entries) && EntriesHaveKingpinMarkers(entries)) {
                return FNTECH2_MARKER_KINGPIN;
            }
        } else if (EndsWithIgnoreCase(leaf.c_str(), ".pkz")) {
            saw_archive = true;
            if (ReadZipDirectory(it->path(), entries) && EntriesHaveKingpinMarkers(entries)) {
                return FNTECH2_MARKER_KINGPIN;
            }
        }
    }

    return saw_archive ? FNTECH2_MARKER_UNRECOGNIZED_PAK : FNTECH2_MARKER_NONE;
}

/*
 * Classify an Ion Storm Daikatana `data/` directory.
 * Checks loose Daikatana VSC/config/map/deco markers and 72-byte DK `.pak`
 * archives (pak1.pak..pak6.pak, pak0.pak) as well as `.pkz` packs.
 */
unsigned ClassifyDaikatanaDir(const stdfs::path &data_dir)
{
    if (data_dir.empty() || !IsDirectory(data_dir)) {
        return FNTECH2_MARKER_NONE;
    }

    if (!ResolveCaseInsensitiveEntry(data_dir, "daikatana.cfg", false).empty() ||
        !ResolveCaseInsensitiveEntry(data_dir, "aidata.vsc", false).empty() ||
        !ResolveCaseInsensitiveEntry(data_dir, "weapons.vsc", false).empty() ||
        !ResolveCaseInsensitiveEntry(data_dir, "mapnames.vsc", false).empty() ||
        !ResolveCaseInsensitiveEntry(data_dir, "multiplayermaps.vsc", false).empty() ||
        !ResolveCaseInsensitiveEntry(data_dir, "monstersounds.vsc", false).empty()) {
        return FNTECH2_MARKER_DAIKATANA;
    }

    const stdfs::path maps_dir = ResolveCaseInsensitiveEntry(data_dir, "maps", true);
    if (!maps_dir.empty() &&
        (!ResolveCaseInsensitiveEntry(maps_dir, "e1m1a.bsp", false).empty() ||
         !ResolveCaseInsensitiveEntry(maps_dir, "e1dm1.bsp", false).empty() ||
         !ResolveCaseInsensitiveEntry(maps_dir, "e2m2a.bsp", false).empty() ||
         !ResolveCaseInsensitiveEntry(maps_dir, "e3m2a.bsp", false).empty() ||
         !ResolveCaseInsensitiveEntry(maps_dir, "e4m1a.bsp", false).empty())) {
        return FNTECH2_MARKER_DAIKATANA;
    }

    const stdfs::path models_dir = ResolveCaseInsensitiveEntry(data_dir, "models", true);
    if (!models_dir.empty()) {
        const stdfs::path e1_dir = ResolveCaseInsensitiveEntry(models_dir, "e1", true);
        if (!e1_dir.empty() &&
            !ResolveCaseInsensitiveEntry(e1_dir, "e1decoinfo.csv", false).empty()) {
            return FNTECH2_MARKER_DAIKATANA;
        }
    }

    bool saw_archive = false;
    std::error_code ec;
    stdfs::directory_iterator it(data_dir, stdfs::directory_options::skip_permission_denied, ec);
    const stdfs::directory_iterator end;
    for (unsigned seen = 0; !ec && it != end && seen < 64u; it.increment(ec), ++seen) {
        if (!IsRegularFile(it->path())) {
            continue;
        }
        const std::string leaf = it->path().filename().u8string();
        std::vector<ArchiveEntryInfo> entries;
        if (EndsWithIgnoreCase(leaf.c_str(), ".pak")) {
            saw_archive = true;
            if ((ReadDkPakDirectory(it->path(), entries) || ReadPakDirectory(it->path(), entries)) &&
                EntriesHaveDaikatanaMarkers(entries)) {
                return FNTECH2_MARKER_DAIKATANA;
            }
        } else if (EndsWithIgnoreCase(leaf.c_str(), ".pkz")) {
            saw_archive = true;
            if (ReadZipDirectory(it->path(), entries) && EntriesHaveDaikatanaMarkers(entries)) {
                return FNTECH2_MARKER_DAIKATANA;
            }
        }
    }

    return saw_archive ? FNTECH2_MARKER_UNRECOGNIZED_PAK : FNTECH2_MARKER_NONE;
}

unsigned ClassifyHeretic2Dir(const stdfs::path &root, const stdfs::path &base_dir)
{
    if (!IsDirectory(base_dir)) {
        return FNTECH2_MARKER_NONE;
    }

    bool saw_archive = false;

    for (const char *pak_name : { "Htic2-0.pak", "Htic2-1.pak" }) {
        const stdfs::path pak_path = ResolveCaseInsensitiveEntry(base_dir, pak_name, false);
        if (!pak_path.empty()) {
            saw_archive = true;
            std::vector<ArchiveEntryInfo> entries;
            if (ReadPakDirectory(pak_path, entries) && EntriesHaveHeretic2Markers(entries)) {
                return FNTECH2_MARKER_HERETIC2;
            }
        }
    }

    const stdfs::path h2common = ResolveCaseInsensitiveEntry(root, "H2Common.dll", false);
    const stdfs::path player_dll = ResolveCaseInsensitiveEntry(base_dir, "Player.dll", false);
    const stdfs::path fx_dll = ResolveCaseInsensitiveEntry(base_dir, "Client Effects.dll", false);
    if (!h2common.empty() && (!player_dll.empty() || !fx_dll.empty())) {
        return FNTECH2_MARKER_HERETIC2;
    }

    std::error_code ec;
    stdfs::directory_iterator it(base_dir, stdfs::directory_options::skip_permission_denied, ec);
    const stdfs::directory_iterator end;
    for (unsigned seen = 0; !ec && it != end && seen < 512; it.increment(ec), ++seen) {
        std::error_code f_ec;
        if (!it->is_regular_file(f_ec) || f_ec) {
            continue;
        }
        const std::string leaf = NormalizeLowerAscii(it->path().filename().u8string());
        std::vector<ArchiveEntryInfo> entries;
        if (EndsWithIgnoreCase(leaf.c_str(), ".pak")) {
            saw_archive = true;
            if (ReadPakDirectory(it->path(), entries) && EntriesHaveHeretic2Markers(entries)) {
                return FNTECH2_MARKER_HERETIC2;
            }
        } else if (EndsWithIgnoreCase(leaf.c_str(), ".pkz")) {
            saw_archive = true;
            if (ReadZipDirectory(it->path(), entries) && EntriesHaveHeretic2Markers(entries)) {
                return FNTECH2_MARKER_HERETIC2;
            }
        }
    }

    return saw_archive ? FNTECH2_MARKER_UNRECOGNIZED_PAK : FNTECH2_MARKER_NONE;
}

bool FileHasMagic(const stdfs::path &path, const char magic[4])
{
    std::ifstream file(path, std::ios::binary);
    char buf[4] = {};
    return file && file.read(buf, 4) && std::memcmp(buf, magic, 4) == 0;
}

unsigned ClassifySiNDir(const stdfs::path &base_dir)
{
    bool saw_sin_archive = false;
    std::error_code ec;
    stdfs::directory_iterator it(base_dir, stdfs::directory_options::skip_permission_denied, ec);
    const stdfs::directory_iterator end;
    for (unsigned seen = 0; !ec && it != end && seen < 64u; it.increment(ec), ++seen) {
        if (!IsRegularFile(it->path())) {
            continue;
        }
        const std::string leaf = it->path().filename().u8string();
        if (EndsWithIgnoreCase(leaf.c_str(), ".sin")) {
            saw_sin_archive = true;
            std::vector<ArchiveEntryInfo> entries;
            if (ReadSinArchiveDirectory(it->path(), entries) && EntriesHaveSiNMarkers(entries)) {
                return FNTECH2_MARKER_SIN;
            }
        }
    }

    // Check loose SiN RBSP v1 maps or SDEF models inside base/
    const stdfs::path maps_dir = ResolveCaseInsensitiveEntry(base_dir, "maps", true);
    if (!maps_dir.empty()) {
        std::error_code mec;
        stdfs::directory_iterator mit(maps_dir, stdfs::directory_options::skip_permission_denied, mec);
        for (unsigned seen = 0; !mec && mit != end && seen < 64u; mit.increment(mec), ++seen) {
            if (!IsRegularFile(mit->path())) {
                continue;
            }
            const std::string leaf = mit->path().filename().u8string();
            if (EndsWithIgnoreCase(leaf.c_str(), ".bsp") && FileHasMagic(mit->path(), "RBSP")) {
                return FNTECH2_MARKER_SIN;
            }
        }
    }

    const stdfs::path models_dir = ResolveCaseInsensitiveEntry(base_dir, "models", true);
    if (!models_dir.empty()) {
        std::error_code mec;
        stdfs::directory_iterator mit(models_dir, stdfs::directory_options::skip_permission_denied, mec);
        for (unsigned seen = 0; !mec && mit != end && seen < 64u; mit.increment(mec), ++seen) {
            if (!IsRegularFile(mit->path())) {
                continue;
            }
            const std::string leaf = mit->path().filename().u8string();
            if (EndsWithIgnoreCase(leaf.c_str(), ".def") && FileHasMagic(mit->path(), "SDEF")) {
                return FNTECH2_MARKER_SIN;
            }
        }
    }

    return saw_sin_archive ? FNTECH2_MARKER_UNRECOGNIZED_PAK : FNTECH2_MARKER_NONE;
}

bool ParseNumberedPak(const char *filename, const char *ext, unsigned long &out_num);

bool ParseHtic2Pak(const char *filename, unsigned long &out_num)
{
    if (!filename) {
        return false;
    }
    if (std::strlen(filename) <= 6 ||
        AsciiLower(static_cast<unsigned char>(filename[0])) != 'h' ||
        AsciiLower(static_cast<unsigned char>(filename[1])) != 't' ||
        AsciiLower(static_cast<unsigned char>(filename[2])) != 'i' ||
        AsciiLower(static_cast<unsigned char>(filename[3])) != 'c' ||
        filename[4] != '2' || filename[5] != '-') {
        return false;
    }
    const char *p = filename + 6;
    if (!std::isdigit(static_cast<unsigned char>(*p))) {
        return false;
    }
    char *endptr = nullptr;
    const unsigned long value = std::strtoul(p, &endptr, 10);
    if (!endptr || !EqualsIgnoreCase(endptr, ".pak")) {
        return false;
    }
    out_num = value;
    return true;
}

int Heretic2ArchiveGroup(const char *filename, unsigned long &out_num)
{
    out_num = 0;
    if (ParseHtic2Pak(filename, out_num)) {
        return 0; // Htic2-0.pak, Htic2-1.pak, ...
    }
    if (ParseNumberedPak(filename, ".pak", out_num)) {
        return 1; // pak0.pak, pak1.pak, ...
    }
    if (EndsWithIgnoreCase(filename, ".pak")) {
        return 2; // other *.pak
    }
    return 3; // *.pkz overrides
}

/*
 * Bounded ADAT (Anachronox .dat) directory reader.
 * Layout: 16-byte header ("ADAT", uint32 dirofs, uint32 dirlen, uint32 version == 9)
 * followed by 144-byte entries (char name[128], uint32 ofs, uint32 uncomp, uint32 comp, uint32 hash).
 */
bool ReadAdatDirectory(const stdfs::path &path, std::vector<ArchiveEntryInfo> &out)
{
    out.clear();
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    const std::streamoff end = file.tellg();
    if (!file || end < 16 || end > static_cast<std::streamoff>(UINT32_MAX)) {
        return false;
    }
    const uint32_t file_size = static_cast<uint32_t>(end);
    unsigned char header[16];
    file.seekg(0);
    if (!file.read(reinterpret_cast<char *>(header), sizeof(header))) {
        return false;
    }
    if (header[0] != 'A' || header[1] != 'D' || header[2] != 'A' || header[3] != 'T') {
        return false;
    }
    const uint32_t dir_ofs = LE32(header + 4);
    const uint32_t dir_len = LE32(header + 8);
    const uint32_t version = LE32(header + 12);
    if (version != 9u || dir_len == 0 || (dir_len % 144u) != 0 || dir_len > 32u * 1024u * 1024u) {
        return false;
    }
    if (static_cast<uint64_t>(dir_ofs) + dir_len > file_size) {
        return false;
    }
    const uint32_t count = dir_len / 144u;
    if (count == 0 || count > 65535u) {
        return false;
    }
    std::vector<unsigned char> dir(dir_len);
    file.seekg(static_cast<std::streamoff>(dir_ofs));
    if (!file.read(reinterpret_cast<char *>(dir.data()), static_cast<std::streamsize>(dir_len))) {
        return false;
    }
    out.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        const unsigned char *rec = dir.data() + static_cast<size_t>(i) * 144u;
        const uint32_t entry_ofs = LE32(rec + 128);
        const uint32_t uncomp_len = LE32(rec + 132);
        const uint32_t comp_len = LE32(rec + 136);
        const uint32_t stored_len = comp_len > 0u ? comp_len : uncomp_len;
        if (static_cast<uint64_t>(entry_ofs) + stored_len > file_size) {
            return false;
        }
        size_t nlen = 0;
        while (nlen < 128u && rec[nlen] != '\0') {
            ++nlen;
        }
        if (nlen == 0) {
            continue;
        }
        std::string raw(reinterpret_cast<const char *>(rec), nlen);
        out.push_back({ NormalizeLowerAscii(raw), uncomp_len, LE32(rec + 140) });
    }
    return !out.empty();
}

/*
 * Classify an Anachronox `anoxdata/` directory.
 * Checks canonical ADAT `.dat` archives (`MAPS.dat`, `MODELS.dat`, `TEXTURES.dat`,
 * `GRAPHICS.dat`, `GAMEFLOW.dat`, `OBJECTS.dat`, `SOUND.dat`, etc.) and distinctive
 * loose configs/markers (`configs/anox.cfg`, `models/entity.dat`, `textures/textureinfo.dat`).
 */
unsigned ClassifyAnachronoxDir(const stdfs::path &anox_dir)
{
    if (anox_dir.empty() || !IsDirectory(anox_dir)) {
        return FNTECH2_MARKER_NONE;
    }

    bool saw_dat = false;
    bool valid_adat = false;
    bool has_anox_content = false;

    std::error_code ec;
    stdfs::directory_iterator it(anox_dir, stdfs::directory_options::skip_permission_denied, ec);
    const stdfs::directory_iterator end;
    for (unsigned seen = 0; !ec && it != end && seen < 128u; it.increment(ec), ++seen) {
        if (!IsRegularFile(it->path())) {
            continue;
        }
        const std::string leaf = it->path().filename().u8string();
        if (!EndsWithIgnoreCase(leaf.c_str(), ".dat")) {
            continue;
        }
        saw_dat = true;
        std::vector<ArchiveEntryInfo> entries;
        if (!ReadAdatDirectory(it->path(), entries)) {
            continue;
        }
        valid_adat = true;
        if (EqualsIgnoreCase(leaf.c_str(), "maps.dat") ||
            EqualsIgnoreCase(leaf.c_str(), "models.dat") ||
            EqualsIgnoreCase(leaf.c_str(), "textures.dat") ||
            EqualsIgnoreCase(leaf.c_str(), "graphics.dat") ||
            EqualsIgnoreCase(leaf.c_str(), "gameflow.dat") ||
            EqualsIgnoreCase(leaf.c_str(), "objects.dat") ||
            EqualsIgnoreCase(leaf.c_str(), "sound.dat") ||
            EqualsIgnoreCase(leaf.c_str(), "scripts.dat") ||
            EqualsIgnoreCase(leaf.c_str(), "battle.dat") ||
            EqualsIgnoreCase(leaf.c_str(), "particles.dat")) {
            has_anox_content = true;
            break;
        }
        for (const auto &e : entries) {
            if (EndsWithIgnoreCase(e.name.c_str(), ".bsp") ||
                EndsWithIgnoreCase(e.name.c_str(), ".mda") ||
                EndsWithIgnoreCase(e.name.c_str(), ".ape") ||
                EndsWithIgnoreCase(e.name.c_str(), ".gdb") ||
                e.name == "entity.dat" ||
                e.name == "textureinfo.dat") {
                has_anox_content = true;
                break;
            }
        }
        if (has_anox_content) {
            break;
        }
    }

    if (has_anox_content) {
        return FNTECH2_MARKER_ANACHRONOX;
    }

    const stdfs::path configs_dir = ResolveCaseInsensitiveEntry(anox_dir, "configs", true);
    if (!configs_dir.empty() && !ResolveCaseInsensitiveEntry(configs_dir, "anox.cfg", false).empty()) {
        return FNTECH2_MARKER_ANACHRONOX;
    }
    const stdfs::path models_dir = ResolveCaseInsensitiveEntry(anox_dir, "models", true);
    if (!models_dir.empty() && !ResolveCaseInsensitiveEntry(models_dir, "entity.dat", false).empty()) {
        return FNTECH2_MARKER_ANACHRONOX;
    }
    const stdfs::path textures_dir = ResolveCaseInsensitiveEntry(anox_dir, "textures", true);
    if (!textures_dir.empty() && !ResolveCaseInsensitiveEntry(textures_dir, "textureinfo.dat", false).empty()) {
        return FNTECH2_MARKER_ANACHRONOX;
    }

    if (valid_adat) {
        return FNTECH2_MARKER_ANACHRONOX;
    }

    return saw_dat ? FNTECH2_MARKER_UNRECOGNIZED_PAK : FNTECH2_MARKER_NONE;
}

bool EntriesHaveUfoAIMarkers(const std::vector<ArchiveEntryInfo> &entries)
{
    return HasEntry(entries, "ufos/campaign.ufo") ||
           HasEntry(entries, "ufos/weapons.ufo") ||
           HasEntry(entries, "ufos/ui/main.ufo") ||
           HasEntry(entries, "ufos/basemanagement.ufo") ||
           HasEntry(entries, "ufos/research.ufo") ||
           HasEntry(entries, "ufos/version.ufo");
}

/*
 * Classify a standalone UFO: Alien Invasion `base/` directory.
 * Official UFO:AI 2.5 distributes `0ufos.pk3` (and `0base.pk3`, `0maps.pk3`,
 * `0models.pk3`, etc.) or loose `base/ufos/<name>.ufo` scripts.
 */
unsigned ClassifyUfoAIDir(const stdfs::path &base_dir)
{
    if (base_dir.empty() || !IsDirectory(base_dir)) {
        return FNTECH2_MARKER_NONE;
    }

    const stdfs::path ufos_dir = ResolveCaseInsensitiveEntry(base_dir, "ufos", true);
    if (!ufos_dir.empty() &&
        (!ResolveCaseInsensitiveEntry(ufos_dir, "campaign.ufo", false).empty() ||
         !ResolveCaseInsensitiveEntry(ufos_dir, "weapons.ufo", false).empty() ||
         !ResolveCaseInsensitiveEntry(ufos_dir, "research.ufo", false).empty() ||
         !ResolveCaseInsensitiveEntry(ufos_dir, "version.ufo", false).empty())) {
        return FNTECH2_MARKER_UFOAI;
    }

    const stdfs::path pk3_ufos = ResolveCaseInsensitiveEntry(base_dir, "0ufos.pk3", false);
    if (!pk3_ufos.empty() && IsRegularFile(pk3_ufos)) {
        std::vector<ArchiveEntryInfo> entries;
        if (ReadZipDirectory(pk3_ufos, entries) && EntriesHaveUfoAIMarkers(entries)) {
            return FNTECH2_MARKER_UFOAI;
        }
    }

    std::error_code ec;
    stdfs::directory_iterator it(base_dir, stdfs::directory_options::skip_permission_denied, ec);
    const stdfs::directory_iterator end;
    for (unsigned seen = 0; !ec && it != end && seen < 64u; it.increment(ec), ++seen) {
        if (!IsRegularFile(it->path())) {
            continue;
        }
        const std::string leaf = it->path().filename().u8string();
        if (!EndsWithIgnoreCase(leaf.c_str(), ".pk3")) {
            continue;
        }
        std::vector<ArchiveEntryInfo> entries;
        if (ReadZipDirectory(it->path(), entries) && EntriesHaveUfoAIMarkers(entries)) {
            return FNTECH2_MARKER_UFOAI;
        }
    }

    return FNTECH2_MARKER_NONE;
}

unsigned ClassifySoFDir(const stdfs::path &base_dir)
{
    if (base_dir.empty() || !IsDirectory(base_dir)) {
        return FNTECH2_MARKER_NONE;
    }

    // Loose Soldier of Fortune directory markers
    const stdfs::path ghoul_dir = ResolveCaseInsensitiveEntry(base_dir, "ghoul", true);
    if (!ghoul_dir.empty() &&
        (!ResolveCaseInsensitiveEntry(ghoul_dir, "pmodels", true).empty() ||
         !ResolveCaseInsensitiveEntry(ghoul_dir, "weapon", true).empty() ||
         !ResolveCaseInsensitiveEntry(ghoul_dir, "enemy", true).empty())) {
        return FNTECH2_MARKER_SOF;
    }

    const stdfs::path pics_dir = ResolveCaseInsensitiveEntry(base_dir, "pics", true);
    if (!pics_dir.empty()) {
        const stdfs::path console_dir = ResolveCaseInsensitiveEntry(pics_dir, "console", true);
        if (!console_dir.empty() &&
            !ResolveCaseInsensitiveEntry(console_dir, "logo_sof.m32", false).empty()) {
            return FNTECH2_MARKER_SOF;
        }
        const stdfs::path iface2_dir = ResolveCaseInsensitiveEntry(pics_dir, "interface2", true);
        if (!iface2_dir.empty() &&
            !ResolveCaseInsensitiveEntry(iface2_dir, "frame_health.m32", false).empty()) {
            return FNTECH2_MARKER_SOF;
        }
    }

    const stdfs::path maps_dir = ResolveCaseInsensitiveEntry(base_dir, "maps", true);
    if (!maps_dir.empty() &&
        (!ResolveCaseInsensitiveEntry(maps_dir, "tsr1.bsp", false).empty() ||
         !ResolveCaseInsensitiveEntry(maps_dir, "trn1.bsp", false).empty() ||
         !ResolveCaseInsensitiveEntry(maps_dir, "tut1.bsp", false).empty() ||
         !ResolveCaseInsensitiveEntry(maps_dir, "kos1.bsp", false).empty())) {
        return FNTECH2_MARKER_SOF;
    }

    // Inspect .pak and .pkz archives inside base/
    bool saw_archive = false;
    std::error_code ec;
    stdfs::directory_iterator it(base_dir, stdfs::directory_options::skip_permission_denied, ec);
    const stdfs::directory_iterator end;
    for (unsigned seen = 0; !ec && it != end && seen < 64u; it.increment(ec), ++seen) {
        if (!IsRegularFile(it->path())) {
            continue;
        }
        const std::string leaf = it->path().filename().u8string();
        std::vector<ArchiveEntryInfo> entries;
        if (EndsWithIgnoreCase(leaf.c_str(), ".pak")) {
            saw_archive = true;
            if (ReadPakDirectory(it->path(), entries) && EntriesHaveSoFMarkers(entries)) {
                return FNTECH2_MARKER_SOF;
            }
        } else if (EndsWithIgnoreCase(leaf.c_str(), ".pkz")) {
            saw_archive = true;
            if (ReadZipDirectory(it->path(), entries) && EntriesHaveSoFMarkers(entries)) {
                return FNTECH2_MARKER_SOF;
            }
        }
    }

    return saw_archive ? FNTECH2_MARKER_UNRECOGNIZED_PAK : FNTECH2_MARKER_NONE;
}

unsigned ClassifyBaseDirCombined(const stdfs::path &root, const stdfs::path &base_dir)
{
    if (base_dir.empty() || !IsDirectory(base_dir)) {
        return FNTECH2_MARKER_NONE;
    }

    unsigned known = FNTECH2_MARKER_NONE;
    bool saw_archive = false;

    // 1. Fast named/loose marker checks for all four base/-using titles before scanning archives.
    for (const char *pak_name : { "Htic2-0.pak", "Htic2-1.pak" }) {
        const stdfs::path pak_path = ResolveCaseInsensitiveEntry(base_dir, pak_name, false);
        if (!pak_path.empty()) {
            saw_archive = true;
            std::vector<ArchiveEntryInfo> entries;
            if (ReadPakDirectory(pak_path, entries) && EntriesHaveHeretic2Markers(entries)) {
                known |= FNTECH2_MARKER_HERETIC2;
                break;
            }
        }
    }
    if (!(known & FNTECH2_MARKER_HERETIC2)) {
        const stdfs::path h2common = ResolveCaseInsensitiveEntry(root, "H2Common.dll", false);
        const stdfs::path player_dll = ResolveCaseInsensitiveEntry(base_dir, "Player.dll", false);
        const stdfs::path fx_dll = ResolveCaseInsensitiveEntry(base_dir, "Client Effects.dll", false);
        if (!h2common.empty() && (!player_dll.empty() || !fx_dll.empty())) {
            known |= FNTECH2_MARKER_HERETIC2;
        }
    }

    // Loose SoF markers
    const stdfs::path ghoul_dir = ResolveCaseInsensitiveEntry(base_dir, "ghoul", true);
    if (!ghoul_dir.empty() &&
        (!ResolveCaseInsensitiveEntry(ghoul_dir, "pmodels", true).empty() ||
         !ResolveCaseInsensitiveEntry(ghoul_dir, "weapon", true).empty() ||
         !ResolveCaseInsensitiveEntry(ghoul_dir, "enemy", true).empty())) {
        known |= FNTECH2_MARKER_SOF;
    }
    if (!(known & FNTECH2_MARKER_SOF)) {
        const stdfs::path pics_dir = ResolveCaseInsensitiveEntry(base_dir, "pics", true);
        if (!pics_dir.empty()) {
            const stdfs::path console_dir = ResolveCaseInsensitiveEntry(pics_dir, "console", true);
            const stdfs::path iface2_dir = ResolveCaseInsensitiveEntry(pics_dir, "interface2", true);
            if ((!console_dir.empty() && !ResolveCaseInsensitiveEntry(console_dir, "logo_sof.m32", false).empty()) ||
                (!iface2_dir.empty() && !ResolveCaseInsensitiveEntry(iface2_dir, "frame_health.m32", false).empty())) {
                known |= FNTECH2_MARKER_SOF;
            }
        }
    }

    // Loose maps/ checks (shared by SoF and SiN)
    const stdfs::path maps_dir = ResolveCaseInsensitiveEntry(base_dir, "maps", true);
    if (!maps_dir.empty()) {
        if (!(known & FNTECH2_MARKER_SOF) &&
            (!ResolveCaseInsensitiveEntry(maps_dir, "tsr1.bsp", false).empty() ||
             !ResolveCaseInsensitiveEntry(maps_dir, "trn1.bsp", false).empty() ||
             !ResolveCaseInsensitiveEntry(maps_dir, "tut1.bsp", false).empty() ||
             !ResolveCaseInsensitiveEntry(maps_dir, "kos1.bsp", false).empty())) {
            known |= FNTECH2_MARKER_SOF;
        }
        if (!(known & FNTECH2_MARKER_SIN)) {
            std::error_code mec;
            stdfs::directory_iterator mit(maps_dir, stdfs::directory_options::skip_permission_denied, mec);
            const stdfs::directory_iterator mend;
            for (unsigned seen = 0; !mec && mit != mend && seen < 64u; mit.increment(mec), ++seen) {
                if (!IsRegularFile(mit->path())) continue;
                const std::string leaf = mit->path().filename().u8string();
                if (EndsWithIgnoreCase(leaf.c_str(), ".bsp") && FileHasMagic(mit->path(), "RBSP")) {
                    known |= FNTECH2_MARKER_SIN;
                    break;
                }
            }
        }
    }

    if (!(known & FNTECH2_MARKER_SIN)) {
        const stdfs::path models_dir = ResolveCaseInsensitiveEntry(base_dir, "models", true);
        if (!models_dir.empty()) {
            std::error_code mec;
            stdfs::directory_iterator mit(models_dir, stdfs::directory_options::skip_permission_denied, mec);
            const stdfs::directory_iterator mend;
            for (unsigned seen = 0; !mec && mit != mend && seen < 64u; mit.increment(mec), ++seen) {
                if (!IsRegularFile(mit->path())) continue;
                const std::string leaf = mit->path().filename().u8string();
                if (EndsWithIgnoreCase(leaf.c_str(), ".def") && FileHasMagic(mit->path(), "SDEF")) {
                    known |= FNTECH2_MARKER_SIN;
                    break;
                }
            }
        }
    }

    // Loose UFO:AI markers
    if (!ResolveCaseInsensitiveEntry(base_dir, "0ufos.pk3", false).empty() ||
        !ResolveCaseInsensitiveEntry(base_dir, "0base.pk3", false).empty()) {
        known |= FNTECH2_MARKER_UFOAI;
    } else {
        const stdfs::path ufos_dir = ResolveCaseInsensitiveEntry(base_dir, "ufos", true);
        if (!ufos_dir.empty() &&
            (!ResolveCaseInsensitiveEntry(ufos_dir, "weapons.ufo", false).empty() ||
             !ResolveCaseInsensitiveEntry(ufos_dir, "research.ufo", false).empty() ||
             !ResolveCaseInsensitiveEntry(ufos_dir, "campaign.ufo", false).empty())) {
            known |= FNTECH2_MARKER_UFOAI;
        }
    }

    // 2. Single-pass archive scan over base/ so each .pak/.pkz/.sin/.pk3 is parsed at most once.
    const bool need_sin = !(known & FNTECH2_MARKER_SIN);
    const bool need_h2 = !(known & FNTECH2_MARKER_HERETIC2);
    const bool need_ufo = !(known & FNTECH2_MARKER_UFOAI);
    const bool need_sof = !(known & FNTECH2_MARKER_SOF);
    if (need_sin || need_h2 || need_ufo || need_sof) {
        std::error_code ec;
        stdfs::directory_iterator it(base_dir, stdfs::directory_options::skip_permission_denied, ec);
        const stdfs::directory_iterator end;
        for (unsigned seen = 0; !ec && it != end && seen < 512u; it.increment(ec), ++seen) {
            std::error_code f_ec;
            if (!it->is_regular_file(f_ec) || f_ec) {
                continue;
            }
            const std::string leaf = it->path().filename().u8string();
            if (EndsWithIgnoreCase(leaf.c_str(), ".sin")) {
                saw_archive = true;
                if (!(known & FNTECH2_MARKER_SIN)) {
                    std::vector<ArchiveEntryInfo> entries;
                    if (ReadSinArchiveDirectory(it->path(), entries) && EntriesHaveSiNMarkers(entries)) {
                        known |= FNTECH2_MARKER_SIN;
                    }
                }
            } else if (EndsWithIgnoreCase(leaf.c_str(), ".pk3")) {
                if (!(known & FNTECH2_MARKER_UFOAI)) {
                    std::vector<ArchiveEntryInfo> entries;
                    if (ReadZipDirectory(it->path(), entries) && EntriesHaveUfoAIMarkers(entries)) {
                        known |= FNTECH2_MARKER_UFOAI;
                    }
                }
            } else if (EndsWithIgnoreCase(leaf.c_str(), ".pak")) {
                saw_archive = true;
                if (!(known & FNTECH2_MARKER_HERETIC2) || !(known & FNTECH2_MARKER_SOF)) {
                    std::vector<ArchiveEntryInfo> entries;
                    if (ReadPakDirectory(it->path(), entries)) {
                        if (!(known & FNTECH2_MARKER_HERETIC2) && EntriesHaveHeretic2Markers(entries)) {
                            known |= FNTECH2_MARKER_HERETIC2;
                        }
                        if (!(known & FNTECH2_MARKER_SOF) && EntriesHaveSoFMarkers(entries)) {
                            known |= FNTECH2_MARKER_SOF;
                        }
                    }
                }
            } else if (EndsWithIgnoreCase(leaf.c_str(), ".pkz")) {
                saw_archive = true;
                if (!(known & FNTECH2_MARKER_HERETIC2) || !(known & FNTECH2_MARKER_SOF)) {
                    std::vector<ArchiveEntryInfo> entries;
                    if (ReadZipDirectory(it->path(), entries)) {
                        if (!(known & FNTECH2_MARKER_HERETIC2) && EntriesHaveHeretic2Markers(entries)) {
                            known |= FNTECH2_MARKER_HERETIC2;
                        }
                        if (!(known & FNTECH2_MARKER_SOF) && EntriesHaveSoFMarkers(entries)) {
                            known |= FNTECH2_MARKER_SOF;
                        }
                    }
                }
            }
        }
    }

    if (known != FNTECH2_MARKER_NONE) {
        return known;
    }
    return saw_archive ? FNTECH2_MARKER_UNRECOGNIZED_PAK : FNTECH2_MARKER_NONE;
}

fntech2_detection_result_t MakeDetectionResult(fntech2_detection_status_t status,
                                               fntech2_detection_evidence_t evidence,
                                               const fntech2_game_profile_t *profile,
                                               unsigned matched_markers)
{
    fntech2_detection_result_t res;
    res.status = status;
    res.evidence = evidence;
    res.profile = profile;
    res.matched_markers = matched_markers;
    return res;
}

fntech2_detection_result_t DetectFromMarkerMask(unsigned markers,
                                                fntech2_detection_evidence_t evidence)
{
    if (markers == FNTECH2_MARKER_NONE) {
        return MakeDetectionResult(FNTECH2_DETECTION_NOT_FOUND, FNTECH2_EVIDENCE_NONE, nullptr, 0u);
    }

    const unsigned recognized = markers & ~static_cast<unsigned>(FNTECH2_MARKER_UNRECOGNIZED_PAK);
    if (recognized == 0u) {
        return MakeDetectionResult(FNTECH2_DETECTION_UNRECOGNIZED_PAK, evidence, nullptr, markers);
    }

    const fntech2_game_profile_t *matched = nullptr;
    unsigned count = 0;
    for (size_t i = 0; i < g_profile_count; ++i) {
        if ((recognized & g_profiles[i].install_marker) != 0u) {
            matched = &g_profiles[i];
            ++count;
        }
    }

    if (count == 1u && (markers & FNTECH2_MARKER_UNRECOGNIZED_PAK) == 0u) {
        return MakeDetectionResult(FNTECH2_DETECTION_OK, evidence, matched, markers);
    }

    return MakeDetectionResult(FNTECH2_DETECTION_AMBIGUOUS, evidence, nullptr, markers);
}

bool ParseNumberedPak(const char *filename, const char *ext, unsigned long &out_num)
{
    if (!filename || !ext) {
        return false;
    }
    if (AsciiLower(static_cast<unsigned char>(filename[0])) != 'p' ||
        AsciiLower(static_cast<unsigned char>(filename[1])) != 'a' ||
        AsciiLower(static_cast<unsigned char>(filename[2])) != 'k') {
        return false;
    }
    const char *p = filename + 3;
    if (!std::isdigit(static_cast<unsigned char>(*p))) {
        return false;
    }
    char *endptr = nullptr;
    const unsigned long value = std::strtoul(p, &endptr, 10);
    if (!endptr || !EqualsIgnoreCase(endptr, ext)) {
        return false;
    }
    out_num = value;
    return true;
}

int CompareStringsIgnoreCase(const char *a, const char *b)
{
    while (*a && *b) {
        const int ca = AsciiLower(static_cast<unsigned char>(*a));
        const int cb = AsciiLower(static_cast<unsigned char>(*b));
        if (ca != cb) {
            return ca < cb ? -1 : 1;
        }
        ++a;
        ++b;
    }
    if (*a == *b) {
        return 0;
    }
    return *a ? 1 : -1;
}

int Kmq2ArchiveGroup(const char *filename, unsigned long &out_num)
{
    out_num = 0;
    if (ParseNumberedPak(filename, ".pak", out_num)) {
        return 0; // pak0..99.pak (lowest priority)
    }
    if (ParseNumberedPak(filename, ".pk3", out_num)) {
        return 1; // pak0..99.pk3
    }
    if (EndsWithIgnoreCase(filename, ".pak")) {
        return 2; // non-numbered *.pak
    }
    if (EndsWithIgnoreCase(filename, ".pkz")) {
        return 3; // *.pkz
    }
    return 4; // non-numbered *.pk3 (highest priority, e.g. kmquake2.pk3 / pak3_deck.pk3)
}

int SinArchiveGroup(const char *filename, unsigned long &out_num)
{
    out_num = 0;
    if (ParseNumberedPak(filename, ".sin", out_num)) {
        return 0; // pak0..99.sin (lowest priority)
    }
    if (EndsWithIgnoreCase(filename, ".sin")) {
        return 1; // named *.sin
    }
    if (ParseNumberedPak(filename, ".pak", out_num)) {
        return 2; // pak0..99.pak
    }
    if (EndsWithIgnoreCase(filename, ".pak")) {
        return 3; // named *.pak
    }
    return 4; // *.pkz overrides (highest priority)
}

int DefaultArchiveGroup(const char *filename, unsigned long &out_num)
{
    out_num = 0;
    if (ParseNumberedPak(filename, ".pak", out_num)) {
        return 0; // pak0..99.pak (lowest priority)
    }
    if (EndsWithIgnoreCase(filename, ".pak")) {
        return 1; // named *.pak
    }
    if (ParseNumberedPak(filename, ".pkz", out_num)) {
        return 2; // pak0..99.pkz
    }
    if (EndsWithIgnoreCase(filename, ".pkz")) {
        return 3; // named *.pkz
    }
    if (ParseNumberedPak(filename, ".pk3", out_num)) {
        return 4; // pak0..99.pk3
    }
    return 5; // other archives (e.g. named *.pk3 / *.kpf)
}

bool CopyName(const std::string &src, char *dst, size_t capacity)
{
    if (!dst || capacity == 0 || src.size() >= capacity) {
        return false;
    }
    std::memcpy(dst, src.c_str(), src.size() + 1);
    return true;
}

} // namespace

extern "C" {

size_t Com_GameProfileCount(void)
{
    return g_profile_count;
}

const fntech2_game_profile_t *Com_GameProfileByIndex(size_t index)
{
    return index < g_profile_count ? &g_profiles[index] : nullptr;
}

const fntech2_game_profile_t *Com_GameProfileById(fntech2_profile_id_t id)
{
    for (size_t i = 0; i < g_profile_count; ++i) {
        if (g_profiles[i].id == id) {
            return &g_profiles[i];
        }
    }
    return nullptr;
}

const fntech2_game_profile_t *Com_FindGameProfile(const char *name)
{
    if (!name || !name[0]) {
        return nullptr;
    }
    for (size_t i = 0; i < g_profile_count; ++i) {
        const fntech2_game_profile_t *p = &g_profiles[i];
        if (EqualsIgnoreCase(name, p->key)) {
            return p;
        }
        for (size_t a = 0; a < FNTECH2_MAX_PROFILE_ALIASES && p->aliases[a]; ++a) {
            if (EqualsIgnoreCase(name, p->aliases[a])) {
                return p;
            }
        }
    }
    return nullptr;
}

unsigned Com_GameManagerTitleCount(void)
{
    return static_cast<unsigned>(g_title_count);
}

const fntech2_game_title_t *Com_GameManagerTitleAt(unsigned index)
{
    return index < g_title_count ? &g_titles[index] : nullptr;
}

const fntech2_game_title_t *Com_GameManagerTitleById(fntech2_title_id_t id)
{
    for (size_t i = 0; i < g_title_count; ++i) {
        if (g_titles[i].id == id) {
            return &g_titles[i];
        }
    }
    return nullptr;
}

unsigned Com_GameManagerProfileCount(void)
{
    return static_cast<unsigned>(g_profile_count);
}

const fntech2_game_profile_t *Com_GameManagerProfileAt(unsigned index)
{
    return index < g_profile_count ? &g_profiles[index] : nullptr;
}

const fntech2_game_profile_t *Com_GameManagerFindProfile(const char *key)
{
    return Com_FindGameProfile(key);
}

unsigned Com_GameManagerTitleProfileCount(fntech2_title_id_t title)
{
    unsigned count = 0;
    for (size_t i = 0; i < g_profile_count; ++i) {
        if (g_profiles[i].title_id == title) {
            ++count;
        }
    }
    return count;
}

const fntech2_game_profile_t *Com_GameManagerTitleProfileAt(fntech2_title_id_t title, unsigned index)
{
    for (size_t i = 0; i < g_profile_count; ++i) {
        if (g_profiles[i].title_id == title) {
            if (index == 0) {
                return &g_profiles[i];
            }
            --index;
        }
    }
    return nullptr;
}

bool Com_GameManagerCanActivate(const fntech2_game_profile_t *profile)
{
    return profile && Com_GameProfileById(profile->id) == profile;
}

const char *Com_GameManagerConfigFile(const fntech2_game_profile_t *profile, bool dedicated)
{
    if (!profile) {
        return "fntech2config.cfg";
    }
    if (dedicated && profile->server_config_file && profile->server_config_file[0]) {
        return profile->server_config_file;
    }
    return (profile->config_file && profile->config_file[0]) ? profile->config_file : "fntech2config.cfg";
}

const char *Com_GameConfigFile(void)
{
    return Com_GameManagerConfigFile(g_active_profile, false);
}

bool Com_GameManagerAllowsPak(const fntech2_game_profile_t *profile, const char *filename)
{
    if (!profile || !filename || !filename[0] || std::strpbrk(filename, "/\\:")) {
        return false;
    }
    if (EndsWithIgnoreCase(filename, ".pak")) {
        return (profile->archive_flags & (FNTECH2_ARCHIVE_PAK | FNTECH2_ARCHIVE_DKPAK)) != 0u;
    }
    if (EndsWithIgnoreCase(filename, ".pkz")) {
        return (profile->archive_flags & FNTECH2_ARCHIVE_PKZ) != 0u;
    }
    if (EndsWithIgnoreCase(filename, ".pk3")) {
        return (profile->archive_flags & FNTECH2_ARCHIVE_PK3) != 0u;
    }
    if (EndsWithIgnoreCase(filename, ".kpf")) {
        return (profile->archive_flags & FNTECH2_ARCHIVE_KPF) != 0u;
    }
    if (EndsWithIgnoreCase(filename, ".sin")) {
        return (profile->archive_flags & FNTECH2_ARCHIVE_SIN) != 0u;
    }
    if (EndsWithIgnoreCase(filename, ".dat")) {
        return (profile->archive_flags & FNTECH2_ARCHIVE_ADAT) != 0u;
    }
    return false;
}

int Com_GameManagerComparePaks(const fntech2_game_profile_t *profile,
                               const char *left, const char *right)
{
    if (!left || !right) {
        return left ? 1 : (right ? -1 : 0);
    }

    if (profile && profile->module_abi == FNTECH2_MODULE_ABI_HERETIC2) {
        unsigned long lnum = 0, rnum = 0;
        const int lgrp = Heretic2ArchiveGroup(left, lnum);
        const int rgrp = Heretic2ArchiveGroup(right, rnum);
        if (lgrp != rgrp) {
            return lgrp < rgrp ? -1 : 1;
        }
        if ((lgrp == 0 || lgrp == 1) && lnum != rnum) {
            return lnum < rnum ? -1 : 1;
        }
        return CompareStringsIgnoreCase(left, right);
    }

    if (profile && (profile->module_abi == FNTECH2_MODULE_ABI_KMQ2_GB ||
                    profile->module_abi == FNTECH2_MODULE_ABI_KMQ2_TFOL ||
                    profile->module_abi == FNTECH2_MODULE_ABI_KMQ2)) {
        unsigned long lnum = 0, rnum = 0;
        const int lgrp = Kmq2ArchiveGroup(left, lnum);
        const int rgrp = Kmq2ArchiveGroup(right, rnum);
        if (lgrp != rgrp) {
            return lgrp < rgrp ? -1 : 1;
        }
        if ((lgrp == 0 || lgrp == 1) && lnum != rnum) {
            return lnum < rnum ? -1 : 1;
        }
        return CompareStringsIgnoreCase(left, right);
    }

    if (profile && profile->module_abi == FNTECH2_MODULE_ABI_SIN) {
        unsigned long lnum = 0, rnum = 0;
        const int lgrp = SinArchiveGroup(left, lnum);
        const int rgrp = SinArchiveGroup(right, rnum);
        if (lgrp != rgrp) {
            return lgrp < rgrp ? -1 : 1;
        }
        if ((lgrp == 0 || lgrp == 2) && lnum != rnum) {
            return lnum < rnum ? -1 : 1;
        }
        return CompareStringsIgnoreCase(left, right);
    }

    unsigned long lnum = 0, rnum = 0;
    const int lgrp = DefaultArchiveGroup(left, lnum);
    const int rgrp = DefaultArchiveGroup(right, rnum);
    if (lgrp != rgrp) {
        return lgrp < rgrp ? -1 : 1;
    }
    if ((lgrp == 0 || lgrp == 2 || lgrp == 4) && lnum != rnum) {
        return lnum < rnum ? -1 : 1;
    }
    return CompareStringsIgnoreCase(left, right);
}

bool Com_GameManagerInstallationMatches(const fntech2_game_profile_t *profile, unsigned markers)
{
    if (!profile || (markers & profile->install_marker) == 0u) {
        return false;
    }
    return (markers & ~profile->install_marker) == 0u;
}

bool Com_GameManagerNativeModuleFilename(const fntech2_game_profile_t *profile,
                                         const char *architecture,
                                         const char *extension,
                                         unsigned candidate,
                                         char *destination,
                                         size_t capacity)
{
    if (!profile || Com_GameProfileById(profile->id) != profile ||
        !architecture || !architecture[0] || !extension || !destination || capacity == 0) {
        return false;
    }

    const bool is_dll = std::strcmp(extension, ".dll") == 0;
    const bool is_so = std::strcmp(extension, ".so") == 0;
    const bool is_dylib = std::strcmp(extension, ".dylib") == 0;
    if (!is_dll && !is_so && !is_dylib) {
        return false;
    }

    const bool is_x86 = EqualsIgnoreCase(architecture, "x86") || EqualsIgnoreCase(architecture, "i386");
    const bool is_x64 = EqualsIgnoreCase(architecture, "x86_64") || EqualsIgnoreCase(architecture, "x64") ||
                        EqualsIgnoreCase(architecture, "amd64");
    const bool is_arm64 = EqualsIgnoreCase(architecture, "arm64") || EqualsIgnoreCase(architecture, "aarch64");

    switch (profile->module_abi) {
    case FNTECH2_MODULE_ABI_RERELEASE: {
        if (is_dll) {
            if (is_x64) {
                if (candidate == 0) return CopyName("game_x64.dll", destination, capacity);
                if (candidate == 1) return CopyName("game_x86_64.dll", destination, capacity);
                return false;
            }
            if (is_x86) {
                if (candidate == 0) return CopyName("game_x86.dll", destination, capacity);
                return false;
            }
            if (is_arm64) {
                if (candidate == 0) return CopyName("game_arm64.dll", destination, capacity);
                if (candidate == 1) return CopyName("game_aarch64.dll", destination, capacity);
                return false;
            }
            if (candidate == 0) {
                return CopyName(std::string("game_") + architecture + extension, destination, capacity);
            }
            return false;
        }
        if (is_x64) {
            if (candidate == 0) return CopyName(std::string("game_") + architecture + extension, destination, capacity);
            if (candidate == 1) return CopyName(std::string("game_x64") + extension, destination, capacity);
            if (candidate == 2) return CopyName(std::string("gamex86_64") + extension, destination, capacity);
            if (candidate == 3) return CopyName(std::string("game") + extension, destination, capacity);
            return false;
        }
        if (is_arm64) {
            if (candidate == 0) return CopyName(std::string("game_arm64") + extension, destination, capacity);
            if (candidate == 1) return CopyName(std::string("game_aarch64") + extension, destination, capacity);
            if (candidate == 2) return CopyName(std::string("gamearm64") + extension, destination, capacity);
            if (candidate == 3) return CopyName(std::string("gameaarch64") + extension, destination, capacity);
            if (candidate == 4) return CopyName(std::string("game") + extension, destination, capacity);
            return false;
        }
        if (candidate == 0) {
            return CopyName(std::string("game_") + architecture + extension, destination, capacity);
        }
        if (candidate == 1) {
            return CopyName(std::string("game") + extension, destination, capacity);
        }
        return false;
    }

    case FNTECH2_MODULE_ABI_KMQ2_GB:
    case FNTECH2_MODULE_ABI_KMQ2_TFOL:
    case FNTECH2_MODULE_ABI_KMQ2: {
        if (is_dll) {
            if (is_x86) {
                if (candidate == 0) return CopyName("kmq2gamex86.dll", destination, capacity);
                return false;
            }
            if (is_x64) {
                if (candidate == 0) return CopyName("kmq2gamex64.dll", destination, capacity);
                if (candidate == 1) return CopyName("kmq2gamex86_64.dll", destination, capacity);
                return false;
            }
            if (candidate == 0) {
                return CopyName(std::string("kmq2game") + architecture + extension, destination, capacity);
            }
            return false;
        }
        if (is_x64) {
            if (candidate == 0) return CopyName(std::string("kmq2gamex64") + extension, destination, capacity);
            if (candidate == 1) return CopyName(std::string("kmq2gamex86_64") + extension, destination, capacity);
            if (candidate == 2) return CopyName(std::string("kmq2game") + extension, destination, capacity);
            return false;
        }
        if (is_arm64) {
            if (candidate == 0) return CopyName(std::string("kmq2gamearm64") + extension, destination, capacity);
            if (candidate == 1) return CopyName(std::string("kmq2gameaarch64") + extension, destination, capacity);
            if (candidate == 2) return CopyName(std::string("kmq2game") + extension, destination, capacity);
            return false;
        }
        if (is_x86) {
            if (candidate == 0) return CopyName(std::string("kmq2gamei386") + extension, destination, capacity);
            if (candidate == 1) return CopyName(std::string("kmq2gamex86") + extension, destination, capacity);
            if (candidate == 2) return CopyName(std::string("kmq2game") + extension, destination, capacity);
            return false;
        }
        if (candidate == 0) {
            return CopyName(std::string("kmq2game") + architecture + extension, destination, capacity);
        }
        return false;
    }

    case FNTECH2_MODULE_ABI_DDAY: {
        if (is_dll) {
            if (is_x86) {
                if (candidate == 0) return CopyName("gamex86.dll", destination, capacity);
                if (candidate == 1) return CopyName("gamex86.real.dll", destination, capacity);
                return false;
            }
            if (is_x64) {
                if (candidate == 0) return CopyName("gamex86_64.dll", destination, capacity);
                if (candidate == 1) return CopyName("gamex64.dll", destination, capacity);
                if (candidate == 2) return CopyName("gamex86_64.real.dll", destination, capacity);
                if (candidate == 3) return CopyName("gamex64.real.dll", destination, capacity);
                return false;
            }
            if (candidate == 0) {
                return CopyName(std::string("game") + architecture + extension, destination, capacity);
            }
            if (candidate == 1) {
                return CopyName(std::string("game") + architecture + ".real" + extension, destination, capacity);
            }
            return false;
        }
        if (is_x64) {
            if (candidate == 0) return CopyName(std::string("gamex86_64") + extension, destination, capacity);
            if (candidate == 1) return CopyName(std::string("gamex86_64.real") + extension, destination, capacity);
            if (candidate == 2) return CopyName(std::string("gamex64") + extension, destination, capacity);
            if (candidate == 3) return CopyName(std::string("game") + extension, destination, capacity);
            return false;
        }
        if (is_arm64) {
            if (candidate == 0) return CopyName(std::string("gamearm64") + extension, destination, capacity);
            if (candidate == 1) return CopyName(std::string("gameaarch64") + extension, destination, capacity);
            if (candidate == 2) return CopyName(std::string("gamearm64.real") + extension, destination, capacity);
            if (candidate == 3) return CopyName(std::string("gameaarch64.real") + extension, destination, capacity);
            if (candidate == 4) return CopyName(std::string("game") + extension, destination, capacity);
            return false;
        }
        if (is_x86) {
            if (candidate == 0) return CopyName(std::string("gamei386") + extension, destination, capacity);
            if (candidate == 1) return CopyName(std::string("gamei386.real") + extension, destination, capacity);
            if (candidate == 2) return CopyName(std::string("gamex86") + extension, destination, capacity);
            if (candidate == 3) return CopyName(std::string("game") + extension, destination, capacity);
            return false;
        }
        if (candidate == 0) {
            return CopyName(std::string("game") + architecture + extension, destination, capacity);
        }
        if (candidate == 1) {
            return CopyName(std::string("game") + architecture + ".real" + extension, destination, capacity);
        }
        if (candidate == 2) {
            return CopyName(std::string("game") + extension, destination, capacity);
        }
        return false;
    }

    case FNTECH2_MODULE_ABI_QUAKEC:
    case FNTECH2_MODULE_ABI_QUAKEC_QW:
    case FNTECH2_MODULE_ABI_HEXENC:
    case FNTECH2_MODULE_ABI_HEXENC_HW:
    case FNTECH2_MODULE_ABI_DAIKATANA:
    case FNTECH2_MODULE_ABI_ANACHRONOX:
    case FNTECH2_MODULE_ABI_SOF:
        // Architecture-independent VM / built-in GPL runtime: no native game DLL required.
        return false;

    case FNTECH2_MODULE_ABI_UFOAI: {
        if (is_dll) {
            if (is_x64) {
                if (candidate == 0) return CopyName("game_x64.dll", destination, capacity);
                if (candidate == 1) return CopyName("gamex86_64.dll", destination, capacity);
                if (candidate == 2) return CopyName("game.dll", destination, capacity);
                return false;
            }
            if (is_arm64) {
                if (candidate == 0) return CopyName("game_arm64.dll", destination, capacity);
                if (candidate == 1) return CopyName("game.dll", destination, capacity);
                return false;
            }
            if (candidate == 0) return CopyName("game.dll", destination, capacity);
            return false;
        }
        if (candidate == 0) {
            return CopyName(std::string("game") + extension, destination, capacity);
        }
        if (candidate == 1) {
            return CopyName(std::string("game_") + architecture + extension, destination, capacity);
        }
        return false;
    }

    case FNTECH2_MODULE_ABI_CLASSIC_V3:
    case FNTECH2_MODULE_ABI_Q2TEST:
    case FNTECH2_MODULE_ABI_AQTION:
    case FNTECH2_MODULE_ABI_PAINTBALL2:
    case FNTECH2_MODULE_ABI_KINGPIN:
    case FNTECH2_MODULE_ABI_SIN:
    case FNTECH2_MODULE_ABI_HERETIC2:
    default: {
        if (is_dll) {
            if (is_x86) {
                if (candidate == 0) return CopyName("gamex86.dll", destination, capacity);
                return false;
            }
            if (is_x64) {
                if (candidate == 0) return CopyName("gamex86_64.dll", destination, capacity);
                if (candidate == 1) return CopyName("gamex64.dll", destination, capacity);
                return false;
            }
            if (is_arm64) {
                if (candidate == 0) return CopyName("gamearm64.dll", destination, capacity);
                if (candidate == 1) return CopyName("gameaarch64.dll", destination, capacity);
                return false;
            }
            if (candidate == 0) {
                return CopyName(std::string("game") + architecture + extension, destination, capacity);
            }
            return false;
        }
        if (is_x64) {
            if (candidate == 0) return CopyName(std::string("game") + architecture + extension, destination, capacity);
            if (candidate == 1) return CopyName(std::string("gamex64") + extension, destination, capacity);
            if (candidate == 2) return CopyName(std::string("game_x86_64") + extension, destination, capacity);
            if (candidate == 3) return CopyName(std::string("game") + extension, destination, capacity);
            return false;
        }
        if (is_arm64) {
            if (candidate == 0) return CopyName(std::string("gamearm64") + extension, destination, capacity);
            if (candidate == 1) return CopyName(std::string("gameaarch64") + extension, destination, capacity);
            if (candidate == 2) return CopyName(std::string("game_arm64") + extension, destination, capacity);
            if (candidate == 3) return CopyName(std::string("game_aarch64") + extension, destination, capacity);
            if (candidate == 4) return CopyName(std::string("game") + extension, destination, capacity);
            return false;
        }
        if (is_x86) {
            if (candidate == 0) return CopyName(std::string("game") + architecture + extension, destination, capacity);
            if (candidate == 1) {
                const char *alt = EqualsIgnoreCase(architecture, "i386") ? "gamex86" : "gamei386";
                return CopyName(std::string(alt) + extension, destination, capacity);
            }
            if (candidate == 2) return CopyName(std::string("game") + extension, destination, capacity);
            return false;
        }
        if (candidate == 0) {
            return CopyName(std::string("game") + architecture + extension, destination, capacity);
        }
        if (candidate == 1) {
            return CopyName(std::string("game") + extension, destination, capacity);
        }
        return false;
    }
    }
}

bool Com_GameManagerSupportsRetailNativeModule(const fntech2_game_profile_t *profile,
                                               const char *architecture,
                                               const char *extension)
{
    if (!profile || !architecture || !extension) {
        return false;
    }
    const bool is_dll = std::strcmp(extension, ".dll") == 0;
    const bool is_so = std::strcmp(extension, ".so") == 0;
    const bool is_dylib = std::strcmp(extension, ".dylib") == 0;
    const bool is_x86 = EqualsIgnoreCase(architecture, "x86") || EqualsIgnoreCase(architecture, "i386");
    const bool is_x64 = EqualsIgnoreCase(architecture, "x86_64") || EqualsIgnoreCase(architecture, "x64") ||
                        EqualsIgnoreCase(architecture, "amd64");
    const bool is_arm64 = EqualsIgnoreCase(architecture, "arm64") || EqualsIgnoreCase(architecture, "aarch64");

    switch (profile->module_abi) {
    case FNTECH2_MODULE_ABI_RERELEASE:
        return is_dll && is_x64;
    case FNTECH2_MODULE_ABI_CLASSIC_V3:
    case FNTECH2_MODULE_ABI_Q2TEST:
    case FNTECH2_MODULE_ABI_KMQ2_GB:
    case FNTECH2_MODULE_ABI_PAINTBALL2:
    case FNTECH2_MODULE_ABI_KINGPIN:
    case FNTECH2_MODULE_ABI_SIN:
    case FNTECH2_MODULE_ABI_HERETIC2:
        return is_dll && is_x86;
    case FNTECH2_MODULE_ABI_KMQ2_TFOL:
        return (is_dll && (is_x86 || is_x64)) || ((is_so || is_dylib) && is_x64);
    case FNTECH2_MODULE_ABI_KMQ2:
        return (is_dll && (is_x64 || is_x86)) ||
               ((is_so || is_dylib) && (is_x64 || is_arm64 || is_x86));
    case FNTECH2_MODULE_ABI_AQTION:
    case FNTECH2_MODULE_ABI_DDAY:
        return (is_dll && (is_x64 || is_x86)) ||
               ((is_so || is_dylib) && (is_x64 || is_arm64 || is_x86));
    case FNTECH2_MODULE_ABI_QUAKEC:
    case FNTECH2_MODULE_ABI_QUAKEC_QW:
    case FNTECH2_MODULE_ABI_HEXENC:
    case FNTECH2_MODULE_ABI_HEXENC_HW:
    case FNTECH2_MODULE_ABI_DAIKATANA:
    case FNTECH2_MODULE_ABI_ANACHRONOX:
    case FNTECH2_MODULE_ABI_SOF:
        return is_dll || is_so || is_dylib;
    case FNTECH2_MODULE_ABI_UFOAI:
        return (is_dll && is_x86) || ((is_so || is_dylib) && (is_x64 || is_arm64 || is_x86));
    default:
        return false;
    }
}

void Com_GameManagerFormatMarkerProfiles(unsigned markers, char *destination, size_t capacity)
{
    if (!destination || capacity == 0) {
        return;
    }
    std::string out;
    for (size_t i = 0; i < g_profile_count; ++i) {
        if ((markers & g_profiles[i].install_marker) != 0u) {
            if (!out.empty()) {
                out += ", ";
            }
            out += g_profiles[i].key;
        }
    }
    if ((markers & FNTECH2_MARKER_UNRECOGNIZED_PAK) != 0u) {
        if (!out.empty()) {
            out += ", ";
        }
        out += "unrecognized-pak";
    }
    std::snprintf(destination, capacity, "%s", out.c_str());
}

fntech2_detection_result_t Com_DetectGameProfileMarkers(const fntech2_marker_inputs_t *inputs)
{
    if (!inputs) {
        return MakeDetectionResult(FNTECH2_DETECTION_NOT_FOUND, FNTECH2_EVIDENCE_NONE, nullptr, 0u);
    }

    const char *req = inputs->requested_profile;
    if (req && req[0] && !EqualsIgnoreCase(req, "auto")) {
        const fntech2_game_profile_t *found = Com_FindGameProfile(req);
        if (found) {
            return MakeDetectionResult(FNTECH2_DETECTION_OK, FNTECH2_EVIDENCE_EXPLICIT,
                                       found, found->install_marker);
        }
        return MakeDetectionResult(FNTECH2_DETECTION_UNKNOWN_REQUEST,
                                   FNTECH2_EVIDENCE_EXPLICIT, nullptr, 0u);
    }

    fntech2_detection_result_t res = DetectFromMarkerMask(inputs->base_path_markers, FNTECH2_EVIDENCE_BASE_PATH);
    if (res.status != FNTECH2_DETECTION_NOT_FOUND) {
        return res;
    }

    res = DetectFromMarkerMask(inputs->app_path_markers, FNTECH2_EVIDENCE_APP_PATH);
    if (res.status != FNTECH2_DETECTION_NOT_FOUND) {
        return res;
    }

    res = DetectFromMarkerMask(inputs->store_path_markers, FNTECH2_EVIDENCE_STORE_PATH);
    if (res.status != FNTECH2_DETECTION_NOT_FOUND) {
        return res;
    }

    return MakeDetectionResult(FNTECH2_DETECTION_NOT_FOUND, FNTECH2_EVIDENCE_NONE, nullptr, 0u);
}

unsigned Com_ProbeGameProfileMarkers(const char *root_path)
{
    unsigned markers = FNTECH2_MARKER_NONE;
    if (!root_path || !root_path[0]) {
        return markers;
    }

    try {
        const stdfs::path root = PathFromUtf8(root_path);
        if (!IsDirectory(root)) {
            return markers;
        }

        const stdfs::path baseq2 = ResolveCaseInsensitiveEntry(root, "baseq2", true);
        if (!baseq2.empty()) {
            const stdfs::path kpf_path = ResolveCaseInsensitiveEntry(root, "Q2Game.kpf", false);
            const bool has_valid_kpf = !kpf_path.empty() && IsRecognizedQ2REKpf(kpf_path);
            if (!kpf_path.empty() && !has_valid_kpf) {
                markers |= FNTECH2_MARKER_UNRECOGNIZED_PAK;
            }

            const stdfs::path pak0_pak = ResolveCaseInsensitiveEntry(baseq2, "pak0.pak", false);
            if (!pak0_pak.empty()) {
                markers |= ClassifyQ2Pak0(pak0_pak, has_valid_kpf);
            }

            const stdfs::path pak0_pk3 = ResolveCaseInsensitiveEntry(baseq2, "pak0.pk3", false);
            if (!pak0_pk3.empty()) {
                markers |= ClassifyBlendoPk3s(baseq2, pak0_pk3);
            }

            // A standalone KMQuake2 / Lazarus directory without classic pak0.pak or
            // Blendo pak0.pk3 resolves unambiguously to kmq2. Dual classic Q2 + KMQ2
            // installs keep FNTECH2_MARKER_Q2 so classic auto-detection stays intact
            // while explicit '+set com_gameProfile kmq2' and fntech2-launcher surface both.
            if (pak0_pak.empty() && pak0_pk3.empty()) {
                const bool has_kmq2_mod =
                    !ResolveCaseInsensitiveEntry(baseq2, "kmq2gamex64.dll", false).empty() ||
                    !ResolveCaseInsensitiveEntry(baseq2, "kmq2gamex86.dll", false).empty() ||
                    !ResolveCaseInsensitiveEntry(baseq2, "kmq2gamex64.so", false).empty() ||
                    !ResolveCaseInsensitiveEntry(baseq2, "kmq2gamex86_64.so", false).empty() ||
                    !ResolveCaseInsensitiveEntry(baseq2, "kmq2gamex86.so", false).empty() ||
                    !ResolveCaseInsensitiveEntry(baseq2, "kmq2gamearm64.so", false).empty() ||
                    !ResolveCaseInsensitiveEntry(baseq2, "kmq2game.so", false).empty() ||
                    !ResolveCaseInsensitiveEntry(baseq2, "kmq2gamex64.dylib", false).empty() ||
                    !ResolveCaseInsensitiveEntry(baseq2, "kmq2gamearm64.dylib", false).empty() ||
                    !ResolveCaseInsensitiveEntry(baseq2, "kmq2game.dylib", false).empty() ||
                    !ResolveCaseInsensitiveEntry(baseq2, "kmquake2.pk3", false).empty();
                if (has_kmq2_mod) {
                    markers |= FNTECH2_MARKER_KMQ2;
                }
            }
        }

        // Quake 1 / Quake Rerelease uses id1/, which never collides with Quake II mods;
        // probe unconditionally so mixed id1/ + baseq2/ roots report AMBIGUOUS.
        const stdfs::path id1_dir = ResolveCaseInsensitiveEntry(root, "id1", true);
        if (!id1_dir.empty()) {
            const stdfs::path q1re_kpf = ResolveCaseInsensitiveEntry(root, "QuakeEX.kpf", false);
            const bool has_valid_q1re_kpf = !q1re_kpf.empty() && IsRecognizedQ1REKpf(q1re_kpf);
            if (!q1re_kpf.empty() && !has_valid_q1re_kpf) {
                markers |= FNTECH2_MARKER_UNRECOGNIZED_PAK;
            }
            const unsigned q1_marker = ClassifyQ1Dir(id1_dir);
            if (q1_marker == FNTECH2_MARKER_Q1 && has_valid_q1re_kpf) {
                markers |= FNTECH2_MARKER_Q1RE;
            } else {
                markers |= q1_marker;
            }
        } else {
            // Standalone qw/ tree without id1/ (e.g., dedicated QW asset/test root)
            // resolves unambiguously to qw while preserving q1 auto-detection on standard
            // Quake installs that carry both id1/ and qw/.
            const stdfs::path qw_dir = ResolveCaseInsensitiveEntry(root, "qw", true);
            if (!qw_dir.empty()) {
                const bool has_qw_marker =
                    !ResolveCaseInsensitiveEntry(qw_dir, "qwprogs.dat", false).empty() ||
                    !ResolveCaseInsensitiveEntry(qw_dir, "pak0.pak", false).empty() ||
                    !ResolveCaseInsensitiveEntry(qw_dir, "pak0.pk3", false).empty() ||
                    !ResolveCaseInsensitiveEntry(qw_dir, "skins", true).empty();
                if (has_qw_marker) {
                    markers |= FNTECH2_MARKER_QW;
                }
            }
        }

        // Kingpin: Life of Crime uses main/, which never collides with Quake II/Quake 1;
        // probe unconditionally so mixed main/ + baseq2/ roots report AMBIGUOUS.
        const stdfs::path main_dir = ResolveCaseInsensitiveEntry(root, "main", true);
        if (!main_dir.empty()) {
            markers |= ClassifyKingpinDir(main_dir);
        }

        // SiN, Heretic II, UFO: Alien Invasion, and Soldier of Fortune all use base/.
        // Classify in one combined pass so .pak/.pkz archives are parsed at most once.
        const stdfs::path base_dir = ResolveCaseInsensitiveEntry(root, "base", true);
        if (!base_dir.empty()) {
            markers |= ClassifyBaseDirCombined(root, base_dir);
        }

        // Daikatana uses data/, which never collides with Quake I/II mods;
        // probe unconditionally so mixed data/ + baseq2/ roots report AMBIGUOUS.
        const stdfs::path data_dir = ResolveCaseInsensitiveEntry(root, "data", true);
        if (!data_dir.empty()) {
            markers |= ClassifyDaikatanaDir(data_dir);
        }

        // Anachronox uses anoxdata/, which never collides with Quake or Quake II mods;
        // probe unconditionally so mixed roots report AMBIGUOUS.
        const stdfs::path anox_dir = ResolveCaseInsensitiveEntry(root, "anoxdata", true);
        if (!anox_dir.empty()) {
            markers |= ClassifyAnachronoxDir(anox_dir);
        }

        // Hexen II uses data1/ (and portals/ for Portal of Praevus), which never
        // collides with Quake 1 (id1/) or Quake II (baseq2/); probe unconditionally
        // so mixed roots report AMBIGUOUS.
        const stdfs::path data1_dir = ResolveCaseInsensitiveEntry(root, "data1", true);
        if (!data1_dir.empty()) {
            markers |= ClassifyHexen2Dir(data1_dir);
        } else {
            // Standalone hw/ tree without data1/ resolves unambiguously to hw while
            // preserving hexen2 auto-detection on standard Hexen II installs that carry
            // both data1/ and hw/.
            const stdfs::path hw_dir = ResolveCaseInsensitiveEntry(root, "hw", true);
            if (!hw_dir.empty()) {
                const bool has_hw_marker =
                    !ResolveCaseInsensitiveEntry(hw_dir, "hwprogs.dat", false).empty() ||
                    !ResolveCaseInsensitiveEntry(hw_dir, "pak4.pak", false).empty() ||
                    !ResolveCaseInsensitiveEntry(hw_dir, "pak0.pak", false).empty() ||
                    !ResolveCaseInsensitiveEntry(hw_dir, "pak0.pk3", false).empty() ||
                    !ResolveCaseInsensitiveEntry(hw_dir, "strings.txt", false).empty();
                if (has_hw_marker) {
                    markers |= FNTECH2_MARKER_HEXENWORLD;
                }
            }
        }

        // Only probe standalone non-baseq2 titles when baseq2/ did not yield a
        // recognized installation so classic Quake II installs containing an
        // AQ2, D-Day, or Paintball 2 mod subfolder stay q2.
        if (markers == FNTECH2_MARKER_NONE) {
            const stdfs::path action_dir = ResolveCaseInsensitiveEntry(root, "action", true);
            if (!action_dir.empty()) {
                markers |= ClassifyAqtionDir(action_dir);
            }
            const stdfs::path dday_dir = ResolveCaseInsensitiveEntry(root, "dday", true);
            if (!dday_dir.empty()) {
                markers |= ClassifyDDayDir(dday_dir);
            }
            const stdfs::path pball_dir = ResolveCaseInsensitiveEntry(root, "pball", true);
            if (!pball_dir.empty()) {
                markers |= ClassifyPaintball2Dir(pball_dir);
            }
        }
    } catch (const std::exception &) {
        return markers;
    }

    return markers;
}

fntech2_detection_result_t Com_DetectGameProfile(const fntech2_detection_inputs_t *inputs)
{
    fntech2_marker_inputs_t mi = {};
    if (!inputs) {
        return MakeDetectionResult(FNTECH2_DETECTION_NOT_FOUND, FNTECH2_EVIDENCE_NONE, nullptr, 0u);
    }

    mi.requested_profile = inputs->requested_profile;
    if (inputs->requested_profile && inputs->requested_profile[0] &&
        !EqualsIgnoreCase(inputs->requested_profile, "auto")) {
        return Com_DetectGameProfileMarkers(&mi);
    }

    if (inputs->base_path && inputs->base_path[0]) {
        mi.base_path_markers = Com_ProbeGameProfileMarkers(inputs->base_path);
        if (mi.base_path_markers != FNTECH2_MARKER_NONE) {
            return Com_DetectGameProfileMarkers(&mi);
        }
    }

    if (inputs->app_path && inputs->app_path[0]) {
        mi.app_path_markers = Com_ProbeGameProfileMarkers(inputs->app_path);
        if (mi.app_path_markers != FNTECH2_MARKER_NONE) {
            return Com_DetectGameProfileMarkers(&mi);
        }
    }

    for (size_t i = 0; i < g_profile_count; ++i) {
        const fntech2_profile_id_t pid = g_profiles[i].id;
        const char *path = inputs->store_paths[pid];
        if (!path || !path[0]) {
            continue;
        }
        bool duplicate = false;
        for (size_t j = 0; j < i; ++j) {
            const char *earlier = inputs->store_paths[g_profiles[j].id];
            if (earlier && EqualsIgnoreCase(earlier, path)) {
                duplicate = true;
                break;
            }
        }
        if (!duplicate) {
            mi.store_path_markers |= Com_ProbeGameProfileMarkers(path);
        }
    }

    return Com_DetectGameProfileMarkers(&mi);
}

bool Com_ResolveGameProfileRequest(const char *requested,
                                   int legacy_rerelease_mode,
                                   bool legacy_rerelease_explicit,
                                   const fntech2_game_profile_t **out_profile,
                                   char *err_buf,
                                   size_t err_size)
{
    if (!out_profile) {
        WriteError(err_buf, err_size, "Internal error: out_profile is NULL");
        return false;
    }

    *out_profile = nullptr;

    if (!requested || !requested[0] || EqualsIgnoreCase(requested, "auto")) {
        if (legacy_rerelease_explicit && legacy_rerelease_mode == FNTECH2_DISCOVERY_CLASSIC) {
            *out_profile = Com_GameProfileById(FNTECH2_PROFILE_Q2);
        } else {
            *out_profile = Com_GameProfileById(FNTECH2_PROFILE_Q2RE);
        }
        return *out_profile != nullptr;
    }

    const fntech2_game_profile_t *found = Com_FindGameProfile(requested);
    if (!found) {
        if (err_buf && err_size > 0) {
            std::snprintf(err_buf, err_size,
                          "Unknown com_gameProfile '%s'. Valid profiles: q1, q1re, qw, hexen2, hw, q2, q2-demo, q2-test, q2re, kmq2, gravitybone, tfol, aqtion, dday, paintball2, kingpin, sin, heretic2, daikatana, anachronox, ufoai, sof (or auto).",
                          requested);
        }
        return false;
    }

    *out_profile = found;
    return true;
}

bool Com_ActivateGameProfileId(fntech2_profile_id_t id,
                               char *err_buf,
                               size_t err_size)
{
    const fntech2_game_profile_t *profile = Com_GameProfileById(id);
    if (!profile) {
        WriteError(err_buf, err_size, "Cannot activate unknown game profile id.");
        return false;
    }

    if (g_active_profile) {
        if (g_active_profile->id == id) {
            return true;
        }
        if (err_buf && err_size > 0) {
            std::snprintf(err_buf, err_size,
                          "Cannot switch active game profile from '%s' to '%s': profile selection is immutable for the process lifetime.",
                          g_active_profile->key, profile->key);
        }
        return false;
    }

    g_active_profile = profile;
    return true;
}

bool Com_GameProfileIsActivated(void)
{
    return g_active_profile != nullptr;
}

const fntech2_game_profile_t *Com_ActiveGameProfile(void)
{
    return g_active_profile;
}

fntech2_profile_id_t Com_ActiveGameProfileId(void)
{
    return g_active_profile ? g_active_profile->id : FNTECH2_PROFILE_INVALID;
}

bool Com_GameIsQ2(void)
{
    return g_active_profile && g_active_profile->id == FNTECH2_PROFILE_Q2;
}

bool Com_GameIsQ2Demo(void)
{
    return g_active_profile && g_active_profile->id == FNTECH2_PROFILE_Q2_DEMO;
}

bool Com_GameIsQ2Test(void)
{
    return g_active_profile && g_active_profile->id == FNTECH2_PROFILE_Q2_TEST;
}

bool Com_GameIsQ2RE(void)
{
    return g_active_profile && g_active_profile->id == FNTECH2_PROFILE_Q2RE;
}

bool Com_GameIsGravityBone(void)
{
    return g_active_profile && g_active_profile->id == FNTECH2_PROFILE_GRAVITYBONE;
}

bool Com_GameIsTFOL(void)
{
    return g_active_profile && g_active_profile->id == FNTECH2_PROFILE_TFOL;
}

bool Com_GameIsBlendo(void)
{
    return g_active_profile &&
           (g_active_profile->id == FNTECH2_PROFILE_GRAVITYBONE ||
            g_active_profile->id == FNTECH2_PROFILE_TFOL);
}

bool Com_GameIsKMQ2(void)
{
    return g_active_profile &&
           (g_active_profile->module_abi == FNTECH2_MODULE_ABI_KMQ2 ||
            g_active_profile->module_abi == FNTECH2_MODULE_ABI_KMQ2_GB ||
            g_active_profile->module_abi == FNTECH2_MODULE_ABI_KMQ2_TFOL);
}

bool Com_GameIsKMQ2Standard(void)
{
    return g_active_profile && g_active_profile->id == FNTECH2_PROFILE_KMQ2;
}

bool Com_GameIsAQtion(void)
{
    return g_active_profile && g_active_profile->id == FNTECH2_PROFILE_AQTION;
}

bool Com_GameIsDDay(void)
{
    return g_active_profile && g_active_profile->id == FNTECH2_PROFILE_DDAY;
}

bool Com_GameIsPaintball2(void)
{
    return g_active_profile && g_active_profile->id == FNTECH2_PROFILE_PAINTBALL2;
}

bool Com_GameIsKingpin(void)
{
    return g_active_profile && g_active_profile->id == FNTECH2_PROFILE_KINGPIN;
}

bool Com_GameIsQ1(void)
{
    return g_active_profile &&
           (g_active_profile->id == FNTECH2_PROFILE_Q1 ||
            g_active_profile->id == FNTECH2_PROFILE_Q1RE);
}

bool Com_GameIsQ1RE(void)
{
    return g_active_profile && g_active_profile->id == FNTECH2_PROFILE_Q1RE;
}

bool Com_GameIsQW(void)
{
    return g_active_profile && g_active_profile->id == FNTECH2_PROFILE_QW;
}

bool Com_GameIsSiN(void)
{
    return g_active_profile && g_active_profile->id == FNTECH2_PROFILE_SIN;
}

bool Com_GameIsHeretic2(void)
{
    return g_active_profile && g_active_profile->id == FNTECH2_PROFILE_HERETIC2;
}

bool Com_GameIsDaikatana(void)
{
    return g_active_profile && g_active_profile->id == FNTECH2_PROFILE_DAIKATANA;
}

bool Com_GameIsAnachronox(void)
{
    return g_active_profile && g_active_profile->id == FNTECH2_PROFILE_ANACHRONOX;
}

bool Com_GameIsUfoAI(void)
{
    return g_active_profile && g_active_profile->id == FNTECH2_PROFILE_UFOAI;
}

bool Com_GameIsSoF(void)
{
    return g_active_profile && g_active_profile->id == FNTECH2_PROFILE_SOF;
}

bool Com_GameIsHexen2(void)
{
    return g_active_profile && g_active_profile->id == FNTECH2_PROFILE_HEXEN2;
}

bool Com_GameIsHexenWorld(void)
{
    return g_active_profile && g_active_profile->id == FNTECH2_PROFILE_HEXENWORLD;
}

bool Com_GameIsHexen2Family(void)
{
    return Com_GameIsHexen2() || Com_GameIsHexenWorld();
}

bool Com_GameUsesQ1Runtime(void)
{
    return Com_GameIsQ1() || Com_GameIsQW() || Com_GameIsHexen2Family();
}

bool Com_GameSupportsDialogueDucking(void)
{
    return g_active_profile && g_active_profile->supports_dialogue_ducking;
}

unsigned Com_ProtocolFamilyForVersion(int protocol)
{
    unsigned families = 0u;
    switch (protocol) {
    case 15:
    case 666:
    case 999:
        families |= FNTECH2_PROTO_FAMILY_Q1;
        break;
    case 18:
        families |= FNTECH2_PROTO_FAMILY_UFOAI | FNTECH2_PROTO_FAMILY_HEXEN2;
        break;
    case 19:
        families |= FNTECH2_PROTO_FAMILY_HEXEN2;
        break;
    case 24:
        families |= FNTECH2_PROTO_FAMILY_HW;
        break;
    case 25:
        families |= FNTECH2_PROTO_FAMILY_Q2_TEST | FNTECH2_PROTO_FAMILY_HW;
        break;
    case 26:
        families |= FNTECH2_PROTO_FAMILY_Q2_CLASSIC | FNTECH2_PROTO_FAMILY_Q2_DEMO |
                    FNTECH2_PROTO_FAMILY_Q2_TEST | FNTECH2_PROTO_FAMILY_AQTION |
                    FNTECH2_PROTO_FAMILY_DDAY | FNTECH2_PROTO_FAMILY_PAINTBALL2 |
                    FNTECH2_PROTO_FAMILY_QW | FNTECH2_PROTO_FAMILY_HW;
        break;
    case 27:
    case 28:
        families |= FNTECH2_PROTO_FAMILY_Q2_CLASSIC | FNTECH2_PROTO_FAMILY_Q2_DEMO |
                    FNTECH2_PROTO_FAMILY_AQTION | FNTECH2_PROTO_FAMILY_DDAY |
                    FNTECH2_PROTO_FAMILY_PAINTBALL2 | FNTECH2_PROTO_FAMILY_QW;
        break;
    case 29:
    case 30:
    case 33:
    case 34:
        families |= FNTECH2_PROTO_FAMILY_Q2_CLASSIC | FNTECH2_PROTO_FAMILY_Q2_DEMO |
                    FNTECH2_PROTO_FAMILY_AQTION | FNTECH2_PROTO_FAMILY_DDAY |
                    FNTECH2_PROTO_FAMILY_PAINTBALL2;
        break;
    case 31:
    case 32:
        families |= FNTECH2_PROTO_FAMILY_Q2_CLASSIC | FNTECH2_PROTO_FAMILY_Q2_DEMO |
                    FNTECH2_PROTO_FAMILY_AQTION | FNTECH2_PROTO_FAMILY_DDAY |
                    FNTECH2_PROTO_FAMILY_PAINTBALL2 | FNTECH2_PROTO_FAMILY_KINGPIN;
        break;
    case 35:
        families |= FNTECH2_PROTO_FAMILY_Q2_CLASSIC | FNTECH2_PROTO_FAMILY_KMQ2_GB |
                    FNTECH2_PROTO_FAMILY_AQTION | FNTECH2_PROTO_FAMILY_DDAY |
                    FNTECH2_PROTO_FAMILY_PAINTBALL2;
        break;
    case 36:
    case 37:
    case 3434:
    case 3435:
        families |= FNTECH2_PROTO_FAMILY_Q2_CLASSIC | FNTECH2_PROTO_FAMILY_AQTION |
                    FNTECH2_PROTO_FAMILY_DDAY | FNTECH2_PROTO_FAMILY_PAINTBALL2 |
                    FNTECH2_PROTO_FAMILY_HERETIC2 | FNTECH2_PROTO_FAMILY_DAIKATANA |
                    FNTECH2_PROTO_FAMILY_ANACHRONOX | FNTECH2_PROTO_FAMILY_SOF;
        break;
    case 51:
        families |= FNTECH2_PROTO_FAMILY_HERETIC2;
        break;
    case 3436:
        families |= FNTECH2_PROTO_FAMILY_Q2_CLASSIC | FNTECH2_PROTO_FAMILY_AQTION |
                    FNTECH2_PROTO_FAMILY_DDAY | FNTECH2_PROTO_FAMILY_PAINTBALL2 |
                    FNTECH2_PROTO_FAMILY_SIN | FNTECH2_PROTO_FAMILY_HERETIC2 |
                    FNTECH2_PROTO_FAMILY_DAIKATANA | FNTECH2_PROTO_FAMILY_ANACHRONOX |
                    FNTECH2_PROTO_FAMILY_SOF;
        break;
    case 41:
        families |= FNTECH2_PROTO_FAMILY_SIN;
        break;
    case 57:
        families |= FNTECH2_PROTO_FAMILY_KMQ2_TFOL | FNTECH2_PROTO_FAMILY_KMQ2;
        break;
    case 1038:
        families |= FNTECH2_PROTO_FAMILY_Q2RE | FNTECH2_PROTO_FAMILY_KMQ2_GB |
                    FNTECH2_PROTO_FAMILY_KMQ2_TFOL | FNTECH2_PROTO_FAMILY_KMQ2 |
                    FNTECH2_PROTO_FAMILY_SIN | FNTECH2_PROTO_FAMILY_HERETIC2 |
                    FNTECH2_PROTO_FAMILY_DAIKATANA;
        break;
    case 2022:
    case 2023:
        families |= FNTECH2_PROTO_FAMILY_Q2RE;
        break;
    default:
        break;
    }
    return families;
}

bool Com_GameProfileAllowsProtocol(const fntech2_game_profile_t *profile, int protocol)
{
    if (!profile) {
        return false;
    }
    return (profile->allowed_protocol_families & Com_ProtocolFamilyForVersion(protocol)) != 0u;
}

fntech2_binary_arch_t Com_ProbeBinaryArchitecture(const char *path)
{
    if (!path || !path[0]) {
        return FNTECH2_ARCH_UNKNOWN;
    }

    try {
        const stdfs::path fpath = PathFromUtf8(path);
        std::ifstream file(fpath, std::ios::binary | std::ios::ate);
        const std::streamoff end = file.tellg();
        if (!file || end < 20) {
            return FNTECH2_ARCH_UNKNOWN;
        }
        const uint64_t file_size = static_cast<uint64_t>(end);
        unsigned char head[64] = {};
        const size_t read_len = file_size < sizeof(head) ? static_cast<size_t>(file_size) : sizeof(head);
        file.seekg(0);
        if (!file.read(reinterpret_cast<char *>(head), static_cast<std::streamsize>(read_len))) {
            return FNTECH2_ARCH_UNKNOWN;
        }

        // PE/COFF (Windows DLL / EXE): "MZ" + e_lfanew -> "PE\0\0" + uint16 Machine
        if (read_len >= 64 && head[0] == 'M' && head[1] == 'Z') {
            const uint32_t pe_ofs = LE32(head + 60);
            if (static_cast<uint64_t>(pe_ofs) + 6u <= file_size) {
                unsigned char pe_hdr[6] = {};
                file.seekg(static_cast<std::streamoff>(pe_ofs));
                if (file.read(reinterpret_cast<char *>(pe_hdr), sizeof(pe_hdr)) &&
                    pe_hdr[0] == 'P' && pe_hdr[1] == 'E' && pe_hdr[2] == 0 && pe_hdr[3] == 0) {
                    const uint16_t machine = LE16(pe_hdr + 4);
                    if (machine == 0x014cu) return FNTECH2_ARCH_X86;
                    if (machine == 0x8664u) return FNTECH2_ARCH_X64;
                    if (machine == 0xAA64u) return FNTECH2_ARCH_ARM64;
                    return FNTECH2_ARCH_OTHER;
                }
            }
            return FNTECH2_ARCH_UNKNOWN;
        }

        // ELF (Linux / BSD shared object): 0x7F "ELF" + EI_DATA + uint16 e_machine at offset 18
        if (read_len >= 20 &&
            head[0] == 0x7Fu && head[1] == 'E' && head[2] == 'L' && head[3] == 'F') {
            const unsigned char ei_data = head[5];
            uint16_t e_machine = 0;
            if (ei_data == 1u) { // little-endian
                e_machine = LE16(head + 18);
            } else if (ei_data == 2u) { // big-endian
                e_machine = static_cast<uint16_t>((static_cast<uint16_t>(head[18]) << 8) | head[19]);
            } else {
                return FNTECH2_ARCH_UNKNOWN;
            }
            if (e_machine == 3u)   return FNTECH2_ARCH_X86;   // EM_386
            if (e_machine == 62u)  return FNTECH2_ARCH_X64;   // EM_X86_64
            if (e_machine == 183u) return FNTECH2_ARCH_ARM64; // EM_AARCH64
            return FNTECH2_ARCH_OTHER;
        }

        // Mach-O (macOS thin 32/64-bit and Universal fat binaries)
        auto be32 = [](const unsigned char *p) -> uint32_t {
            return (static_cast<uint32_t>(p[0]) << 24) |
                   (static_cast<uint32_t>(p[1]) << 16) |
                   (static_cast<uint32_t>(p[2]) << 8) |
                   static_cast<uint32_t>(p[3]);
        };
        auto be64 = [&](const unsigned char *p) -> uint64_t {
            return (static_cast<uint64_t>(be32(p)) << 32) | static_cast<uint64_t>(be32(p + 4));
        };
        auto mach_cpu_to_arch = [](uint32_t cputype) -> fntech2_binary_arch_t {
            if (cputype == 0x0100000Cu) return FNTECH2_ARCH_ARM64; // CPU_TYPE_ARM64
            if (cputype == 0x01000007u) return FNTECH2_ARCH_X64;   // CPU_TYPE_X86_64
            if (cputype == 0x00000007u) return FNTECH2_ARCH_X86;   // CPU_TYPE_X86
            return FNTECH2_ARCH_OTHER;
        };

        const uint32_t magic_le = LE32(head);
        const uint32_t magic_be = be32(head);

        // Thin Mach-O 32-bit (28-byte header) or 64-bit (32-byte header)
        if ((magic_le == 0xFEEDFACEu && file_size >= 28u) ||
            (magic_le == 0xFEEDFACFu && file_size >= 32u)) {
            return mach_cpu_to_arch(LE32(head + 4));
        }
        if ((magic_be == 0xFEEDFACEu && file_size >= 28u) ||
            (magic_be == 0xFEEDFACFu && file_size >= 32u)) {
            return mach_cpu_to_arch(be32(head + 4));
        }

        // Universal Fat Mach-O (32-bit FAT_MAGIC 0xCAFEBABE or 64-bit FAT_MAGIC_64 0xCAFEBABF).
        // Validate slice count and slice bounds carefully so Java .class files (also 0xCAFEBABE)
        // are rejected cleanly.
        if (magic_be == 0xCAFEBABEu || magic_be == 0xCAFEBABFu) {
            const bool fat64 = (magic_be == 0xCAFEBABFu);
            const uint32_t nfat = be32(head + 4);
            const uint64_t stride = fat64 ? 32u : 20u;
            const uint64_t table_end = 8u + static_cast<uint64_t>(nfat) * stride;
            if (nfat >= 1u && nfat <= 16u && table_end <= file_size) {
                std::vector<unsigned char> table(static_cast<size_t>(nfat * stride));
                file.seekg(8);
                if (file.read(reinterpret_cast<char *>(table.data()),
                              static_cast<std::streamsize>(table.size()))) {
                    bool valid_fat = true;
                    bool has_arm64 = false;
                    bool has_x64 = false;
                    bool has_x86 = false;
                    bool has_other = false;
                    for (uint32_t i = 0; i < nfat; ++i) {
                        const unsigned char *rec = table.data() + static_cast<size_t>(i * stride);
                        const uint32_t cputype = be32(rec);
                        const uint64_t slice_ofs = fat64 ? be64(rec + 8) : static_cast<uint64_t>(be32(rec + 8));
                        const uint64_t slice_sz = fat64 ? be64(rec + 16) : static_cast<uint64_t>(be32(rec + 12));
                        if (slice_ofs < table_end || slice_sz < 28u ||
                            slice_ofs > file_size || slice_sz > file_size - slice_ofs) {
                            valid_fat = false;
                            break;
                        }
                        const fntech2_binary_arch_t a = mach_cpu_to_arch(cputype);
                        if (a == FNTECH2_ARCH_ARM64) has_arm64 = true;
                        else if (a == FNTECH2_ARCH_X64) has_x64 = true;
                        else if (a == FNTECH2_ARCH_X86) has_x86 = true;
                        else has_other = true;
                    }
                    if (valid_fat) {
#if defined(__aarch64__) || defined(_M_ARM64)
                        if (has_arm64) return FNTECH2_ARCH_ARM64;
#elif defined(__x86_64__) || defined(_M_AMD64)
                        if (has_x64) return FNTECH2_ARCH_X64;
#elif defined(__i386__) || defined(_M_IX86)
                        if (has_x86) return FNTECH2_ARCH_X86;
#endif
                        if (has_arm64) return FNTECH2_ARCH_ARM64;
                        if (has_x64) return FNTECH2_ARCH_X64;
                        if (has_x86) return FNTECH2_ARCH_X86;
                        if (has_other) return FNTECH2_ARCH_OTHER;
                    }
                }
            }
        }
    } catch (const std::exception &) {
        return FNTECH2_ARCH_UNKNOWN;
    }

    return FNTECH2_ARCH_UNKNOWN;
}

const char *Com_BinaryArchName(fntech2_binary_arch_t arch)
{
    switch (arch) {
    case FNTECH2_ARCH_X86:   return "x86 (32-bit)";
    case FNTECH2_ARCH_X64:   return "x86_64 (64-bit)";
    case FNTECH2_ARCH_ARM64: return "arm64 (64-bit)";
    case FNTECH2_ARCH_OTHER: return "unsupported architecture";
    default:                 return "unknown";
    }
}

bool Com_BinaryArchMatchesHost(fntech2_binary_arch_t arch, const char *host_architecture)
{
    if (!host_architecture || !host_architecture[0]) {
        return false;
    }
    if (EqualsIgnoreCase(host_architecture, "x86") || EqualsIgnoreCase(host_architecture, "i386")) {
        return arch == FNTECH2_ARCH_X86;
    }
    if (EqualsIgnoreCase(host_architecture, "x86_64") || EqualsIgnoreCase(host_architecture, "x64") ||
        EqualsIgnoreCase(host_architecture, "amd64")) {
        return arch == FNTECH2_ARCH_X64;
    }
    if (EqualsIgnoreCase(host_architecture, "arm64") || EqualsIgnoreCase(host_architecture, "aarch64")) {
        return arch == FNTECH2_ARCH_ARM64;
    }
    return false;
}

const char *Com_GameDetectionStatusName(fntech2_detection_status_t status)
{
    switch (status) {
    case FNTECH2_DETECTION_OK:               return "ok";
    case FNTECH2_DETECTION_NOT_FOUND:        return "not_found";
    case FNTECH2_DETECTION_AMBIGUOUS:        return "ambiguous";
    case FNTECH2_DETECTION_UNKNOWN_REQUEST:  return "unknown_request";
    case FNTECH2_DETECTION_UNRECOGNIZED_PAK: return "unrecognized_pak";
    default:                                 return "invalid";
    }
}

const char *Com_GameDetectionEvidenceName(fntech2_detection_evidence_t evidence)
{
    switch (evidence) {
    case FNTECH2_EVIDENCE_NONE:       return "none";
    case FNTECH2_EVIDENCE_EXPLICIT:   return "explicit";
    case FNTECH2_EVIDENCE_BASE_PATH:  return "base_path";
    case FNTECH2_EVIDENCE_APP_PATH:   return "app_path";
    case FNTECH2_EVIDENCE_STORE_PATH: return "store_path";
    default:                          return "invalid";
    }
}

#ifdef FNTECH2_GAME_PROFILE_TEST_ONLY
void Com_ResetGameProfileForTests(void)
{
    g_active_profile = nullptr;
}
#endif

} // extern "C"
