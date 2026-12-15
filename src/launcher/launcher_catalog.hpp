/*
===========================================================================
Copyright (C) 2026 fnTech3 contributors
Copyright (C) 2026 fnTech2 contributors

Adapted from fnTech3 (https://github.com/themuffinator/fnTech3).
This file is part of fnTech2 and is distributed under the terms of the GNU
General Public License, version 2 or (at your option) any later version.
===========================================================================
*/
// What the launcher lists: game installations recognized by the engine's own
// startup probe (Com_ProbeGameProfileMarkers), so a row appears only where
// fntech2 itself would find the game's data.
#pragma once

#include "common/game_manager.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace fntech2::launcher {

enum class Store : std::uint8_t {
    Local,        // found in a usual games folder, with no store evidence
    Manual,       // the player added the folder
    Portable,     // fnTech2 itself sits inside the game's folder
    Retail,       // registered by a disc or installer (Windows registry)
    Steam,
    SteamFlatpak,
    SteamSnap,
    Gog,
    Xbox,         // Microsoft Store / Xbox App (Quake II Rerelease)
    Heroic,
    Lutris,
    Count
};

const char *StoreName(Store store);
const char *StoreKey(Store store);
bool StoreFromKey(const std::string &key, Store &store);
int StoreRank(Store store);

struct Candidate {
    std::filesystem::path path;
    Store store = Store::Local;
    std::string detail;
    std::string storeTitle;
    std::string storeId;
};

struct Installation {
    std::string id;
    std::filesystem::path root; // canonical; the engine's basedir
    std::string rootUtf8;
    std::string group;          // GroupKey of its profiles
    fntech2_title_id_t title = FNTECH2_TITLE_QUAKE2;
    std::vector<const fntech2_game_profile_t *> modes;
    unsigned markers = 0;
    Store store = Store::Local;
    std::string detail;
    std::string storeTitle;
    std::string storeId;
    bool verified = true;
    bool manual = false;
    bool missing = false;
    bool portable = false;
};

std::string GroupKey(const fntech2_game_profile_t *profile);
std::vector<const fntech2_game_profile_t *> GroupProfiles(const std::string &group);
std::string GroupName(const std::string &group);
std::string ModeLabel(const fntech2_game_profile_t *profile);
int GroupOrder(const std::string &group);

const std::vector<std::string> &BaseDirectoryNames();
bool MightHoldGame(const std::filesystem::path &folder);

struct ProbedRoot {
    std::filesystem::path root;
    unsigned markers = 0;
};

struct GogInfoCacheEntry {
    bool found = false;
    std::string name;
    std::string id;
};
using GogInfoCache = std::unordered_map<std::string, GogInfoCacheEntry>;

std::vector<ProbedRoot> ProbeFolder(const std::filesystem::path &folder);
std::vector<ProbedRoot> ProbeCanonicalFolder(const std::filesystem::path &canonicalFolder);
std::vector<Installation> InstallationsFromProbe(const ProbedRoot &probe, const Candidate &candidate,
    GogInfoCache *gogCache = nullptr);
Installation UnverifiedInstallation(const std::filesystem::path &folder, const std::string &group, bool missing);
void RefineStore(Installation &installation, const std::filesystem::path &candidateFolder,
    GogInfoCache *gogCache = nullptr);
void MergeInstallations(std::vector<Installation> &installations);
std::vector<std::filesystem::path> ManualProbeOrder(const std::filesystem::path &picked);

struct EngineBinaries;

struct ResolvedEngine {
    std::filesystem::path executable;
    fntech2_binary_arch_t arch = FNTECH2_ARCH_UNKNOWN;
    std::string archTag; // "x64", "x86", "arm64", "QuakeC", etc.
};

std::vector<std::string> FindMods(const Installation &installation,
    const fntech2_game_profile_t *profile, std::size_t limit = 64,
    const std::filesystem::path &userHomeDir = {});
std::vector<std::string> FindMaps(const Installation &installation,
    const fntech2_game_profile_t *profile, const std::string &mod = {}, std::size_t limit = 512,
    const std::filesystem::path &userHomeDir = {});
std::string ModDisplayName(const std::string &folder, const fntech2_game_profile_t *profile = nullptr);

// Guided engine-only Companion GPL Game-Module Manager (never bundles/redistributes modules).
struct CompanionGplModule {
    std::filesystem::path libraryPath;
    std::filesystem::path searchDir; // directory passed to +set sys_gamelibpath
    std::string label;
    std::string source;              // "User folder", "FNTECH2_GAMELIB_DIR", "Yamagi / System", etc.
    fntech2_binary_arch_t arch = FNTECH2_ARCH_UNKNOWN;
    std::string archTag;
};

std::vector<CompanionGplModule> DiscoverCompanionGplModules(
    const fntech2_game_profile_t *profile,
    const std::vector<std::filesystem::path> &extraDirs = {},
    const std::filesystem::path &launcherDir = {});

// Isolated user homedir helpers (never write into read-only retail installations).
std::filesystem::path DefaultUserModsHomeDir(const std::filesystem::path &preferenceFolder,
    const fntech2_game_profile_t *profile);
std::filesystem::path IsolatedCompanionHomeDir(const std::filesystem::path &userHomeDir,
    const fntech2_game_profile_t *profile, const std::string &mod = {});

// Safe drag-and-drop mod installer (.zip / .pk3 / .pkz / mod folder -> isolated user homedir).
bool IsDroppableModPayload(const std::filesystem::path &dropped);
bool InstallDroppedMod(const std::filesystem::path &dropped,
    const fntech2_game_profile_t *profile,
    const std::filesystem::path &userHomeDir,
    std::string *outModFolder = nullptr,
    std::string *statusOrError = nullptr);

// Whether this build of fnTech2 can run the profile directly (or with a
// compatible native module present in the installation folder).
bool ProfileStartsInThisBuild(const fntech2_game_profile_t *profile, const Installation *installation = nullptr);
std::string ProfileUnavailableReason(const fntech2_game_profile_t *profile, const Installation *installation = nullptr);

// Multi-architecture engine dispatch: resolves the matching companion binary
// (e.g. win64 vs win32) for a profile + installation + optional mod + optional companion GPL module dir.
bool ResolveEngineFor(const EngineBinaries &binaries, const fntech2_game_profile_t *profile,
    const Installation *installation, const std::string &mod, bool dedicated,
    ResolvedEngine *out = nullptr, std::string *reason = nullptr,
    const std::filesystem::path &companionModuleDir = {});
bool ProfileStartsWithBinaries(const fntech2_game_profile_t *profile, const Installation *installation,
    const EngineBinaries &binaries, const std::string &mod = {},
    const std::filesystem::path &companionModuleDir = {});
std::string ProfileUnavailableReasonWithBinaries(const fntech2_game_profile_t *profile,
    const Installation *installation, const EngineBinaries &binaries, const std::string &mod = {},
    const std::filesystem::path &companionModuleDir = {});

} // namespace fntech2::launcher
