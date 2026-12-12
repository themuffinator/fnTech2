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

#include "launcher_fs.hpp"
#include "launcher_json.hpp"

#include <algorithm>
#include <cstring>
#include <map>
#include <system_error>

namespace fntech2::launcher {

namespace stdfs = std::filesystem;

namespace {

struct StoreInfo {
    Store store;
    const char *name;
    const char *key;
    int rank;
};

const StoreInfo kStores[] = {
    { Store::Local,        "Local folder",    "local",         30 },
    { Store::Manual,       "Added manually",  "manual",        40 },
    { Store::Portable,     "Portable",        "portable",      50 },
    { Store::Retail,       "Retail",          "retail",        60 },
    { Store::Steam,        "Steam",           "steam",         100 },
    { Store::SteamFlatpak, "Steam (Flatpak)", "steam-flatpak", 99 },
    { Store::SteamSnap,    "Steam (Snap)",    "steam-snap",    98 },
    { Store::Gog,          "GOG",             "gog",           90 },
    { Store::Xbox,         "Xbox",            "xbox",          88 },
    { Store::Heroic,       "Heroic",          "heroic",        85 },
    { Store::Lutris,       "Lutris",          "lutris",        80 },
};
static_assert(sizeof(kStores) / sizeof(kStores[0]) == std::size_t(Store::Count),
              "Each store needs one row");

const StoreInfo &Info(Store store)
{
    for (const StoreInfo &info : kStores) {
        if (info.store == store) return info;
    }
    return kStores[0];
}

#if defined(_WIN32)
const char *const kHostExtension = ".dll";
#if defined(_M_IX86) || defined(__i386__)
const char *const kHostArchitecture = "x86";
#elif defined(_M_AMD64) || defined(__x86_64__)
const char *const kHostArchitecture = "x86_64";
#elif defined(_M_ARM64) || defined(__aarch64__)
const char *const kHostArchitecture = "arm64";
#else
const char *const kHostArchitecture = "unknown";
#endif
#elif defined(__APPLE__)
const char *const kHostExtension = ".dylib";
#if defined(__x86_64__)
const char *const kHostArchitecture = "x86_64";
#elif defined(__aarch64__)
const char *const kHostArchitecture = "aarch64";
#else
const char *const kHostArchitecture = "unknown";
#endif
#else
const char *const kHostExtension = ".so";
#if defined(__i386__)
const char *const kHostArchitecture = "i386";
#elif defined(__x86_64__) || defined(__amd64__)
const char *const kHostArchitecture = "x86_64";
#elif defined(__aarch64__)
const char *const kHostArchitecture = "aarch64";
#elif defined(__arm__)
const char *const kHostArchitecture = "arm";
#else
const char *const kHostArchitecture = "unknown";
#endif
#endif

bool HasExtension(const stdfs::path &path, const char *extension)
{
    return fs::EqualsNoCase(fs::ToUtf8(path.extension()), extension);
}

bool InstallationHasHostNativeModule(const Installation &installation, const fntech2_game_profile_t *profile)
{
    if (!profile || !profile->base_game || installation.missing) return false;
    const stdfs::path baseDir = fs::FindChild(installation.root, profile->base_game);
    if (baseDir.empty() || !fs::IsDirectory(baseDir)) return false;

    std::vector<stdfs::path> dirs = { baseDir };
    if (profile->module_abi == FNTECH2_MODULE_ABI_AQTION ||
        profile->module_abi == FNTECH2_MODULE_ABI_DDAY) {
#if defined(_WIN32)
#if defined(_M_AMD64) || defined(__x86_64__)
        const stdfs::path platDir = fs::FindChild(baseDir, "win64");
#elif defined(_M_IX86) || defined(__i386__)
        const stdfs::path platDir = fs::FindChild(baseDir, "win32");
#else
        const stdfs::path platDir;
#endif
#elif defined(__APPLE__)
        const stdfs::path platDir = fs::FindChild(baseDir, "macos");
#else
        const stdfs::path platDir = fs::FindChild(baseDir, "linux");
#endif
        if (!platDir.empty() && fs::IsDirectory(platDir)) dirs.push_back(platDir);
    }

    char filename[64];
    for (const stdfs::path &dir : dirs) {
        for (unsigned i = 0;
             Com_GameManagerNativeModuleFilename(profile, kHostArchitecture, kHostExtension, i, filename, sizeof(filename));
             ++i) {
            const stdfs::path found = fs::FindChild(dir, filename);
            if (!found.empty() && fs::IsRegularFile(found)) return true;
        }
    }
    return false;
}

bool ReadGogInfo(const stdfs::path &folder, std::string &name, std::string &id)
{
    try {
        std::error_code error;
        stdfs::directory_iterator it(folder, stdfs::directory_options::skip_permission_denied, error);
        const stdfs::directory_iterator end;
        for (unsigned seen = 0; !error && it != end && seen < 4096; it.increment(error), ++seen) {
            const std::string leaf = fs::Lower(fs::ToUtf8(it->path().filename()));
            if (leaf.rfind("goggame-", 0) != 0 || leaf.size() < 13 ||
                leaf.compare(leaf.size() - 5, 5, ".info") != 0) continue;
            std::string text;
            json::Value document;
            if (!fs::ReadFile(it->path(), text, 256 * 1024) || !json::Parse(text, document) ||
                !document.IsObject()) continue;
            if (const json::Value *value = document.Find("name")) name = value->AsString();
            if (const json::Value *value = document.Find("gameId")) id = value->AsString();
            return true;
        }
    } catch (const std::exception &) {
    }
    return false;
}

} // namespace

const char *StoreName(Store store) { return Info(store).name; }
const char *StoreKey(Store store) { return Info(store).key; }
int StoreRank(Store store) { return Info(store).rank; }

bool StoreFromKey(const std::string &key, Store &store)
{
    for (const StoreInfo &info : kStores) {
        if (key == info.key) {
            store = info.store;
            return true;
        }
    }
    return false;
}

std::string GroupKey(const fntech2_game_profile_t *profile)
{
    if (!profile) return {};
    return profile->key;
}

std::vector<const fntech2_game_profile_t *> GroupProfiles(const std::string &group)
{
    std::vector<const fntech2_game_profile_t *> profiles;
    for (unsigned i = 0; i < Com_GameManagerProfileCount(); ++i) {
        const fntech2_game_profile_t *profile = Com_GameManagerProfileAt(i);
        if (profile && GroupKey(profile) == group) profiles.push_back(profile);
    }
    return profiles;
}

std::string GroupName(const std::string &group)
{
    const auto profiles = GroupProfiles(group);
    if (profiles.empty()) return group;
    return profiles.front()->title ? profiles.front()->title : group;
}

std::string ModeLabel(const fntech2_game_profile_t *profile)
{
    if (!profile || GroupProfiles(GroupKey(profile)).size() < 2) return {};
    return profile->title ? profile->title : profile->key;
}

int GroupOrder(const std::string &group)
{
    for (unsigned i = 0; i < Com_GameManagerProfileCount(); ++i) {
        const fntech2_game_profile_t *profile = Com_GameManagerProfileAt(i);
        if (profile && GroupKey(profile) == group) return int(i);
    }
    return 1 << 20;
}

const std::vector<std::string> &BaseDirectoryNames()
{
    static const std::vector<std::string> names = [] {
        std::vector<std::string> result;
        for (unsigned i = 0; i < Com_GameManagerProfileCount(); ++i) {
            const fntech2_game_profile_t *profile = Com_GameManagerProfileAt(i);
            if (!profile || !profile->base_game) continue;
            const std::string name = fs::Lower(profile->base_game);
            if (std::find(result.begin(), result.end(), name) == result.end()) result.push_back(name);
        }
        return result;
    }();
    return names;
}

bool MightHoldGame(const stdfs::path &folder)
{
    if (folder.empty()) return false;
    const auto &names = BaseDirectoryNames();
    try {
        std::error_code error;
        stdfs::directory_iterator it(folder, stdfs::directory_options::skip_permission_denied, error);
        const stdfs::directory_iterator end;
        for (unsigned seen = 0; !error && it != end && seen < 4096; it.increment(error), ++seen) {
            const std::string leaf = fs::Lower(fs::ToUtf8(it->path().filename()));
            if (std::find(names.begin(), names.end(), leaf) == names.end()) continue;
            std::error_code typeError;
            if (it->is_directory(typeError) && !typeError) return true;
        }
    } catch (const std::exception &) {
    }
    return false;
}

std::vector<ProbedRoot> ProbeFolder(const stdfs::path &folder)
{
    std::vector<ProbedRoot> result;
    if (!fs::IsDirectory(folder)) return result;
    std::vector<stdfs::path> roots = { folder };
    // Steam's Quake 2 keeps classic Q2 at root and Quake II Rerelease under rerelease/.
    for (const char *nested : { "rerelease", "GameData", "game" }) {
        const stdfs::path child = fs::FindChild(folder, nested);
        if (!child.empty() && fs::IsDirectory(child)) roots.push_back(child);
    }
    if (fs::EqualsNoCase(fs::ToUtf8(folder.extension()), ".app")) {
        roots.push_back(folder / "Contents" / "Resources");
        roots.push_back(folder / "Contents" / "Resources" / "game");
    }
    std::vector<std::string> seen;
    for (const stdfs::path &candidate : roots) {
        const stdfs::path root = fs::Canonical(candidate);
        if (root.empty() || !fs::IsDirectory(root)) continue;
        const std::string key = fs::IdentityKey(root);
        if (std::find(seen.begin(), seen.end(), key) != seen.end()) continue;
        seen.push_back(key);
        if (!MightHoldGame(root)) continue;
        const std::string utf8 = fs::ToUtf8(root);
        if (utf8.empty()) continue;
        const unsigned markers = Com_ProbeGameProfileMarkers(utf8.c_str());
        if (markers & ~unsigned(FNTECH2_MARKER_UNRECOGNIZED_PAK)) result.push_back({ root, markers });
    }
    return result;
}

std::vector<Installation> InstallationsFromProbe(const ProbedRoot &probe, const Candidate &candidate)
{
    std::vector<Installation> result;
    const std::string rootUtf8 = fs::ToUtf8(probe.root);
    const std::string identity = fs::IdentityKey(probe.root);
    for (unsigned i = 0; i < Com_GameManagerProfileCount(); ++i) {
        const fntech2_game_profile_t *profile = Com_GameManagerProfileAt(i);
        if (!profile || !(probe.markers & profile->install_marker)) continue;
        const std::string group = GroupKey(profile);
        auto existing = std::find_if(result.begin(), result.end(),
            [&group](const Installation &installation) { return installation.group == group; });
        if (existing != result.end()) {
            existing->modes.push_back(profile);
            continue;
        }
        Installation installation;
        installation.id = identity + "|" + group;
        installation.root = probe.root;
        installation.rootUtf8 = rootUtf8;
        installation.group = group;
        installation.title = profile->title_id;
        installation.modes.push_back(profile);
        installation.markers = probe.markers;
        installation.store = candidate.store;
        installation.detail = candidate.detail;
        installation.storeTitle = candidate.storeTitle;
        installation.storeId = candidate.storeId;
        installation.manual = candidate.store == Store::Manual;
        installation.portable = candidate.store == Store::Portable;
        RefineStore(installation, candidate.path);
        result.push_back(std::move(installation));
    }
    return result;
}

Installation UnverifiedInstallation(const stdfs::path &folder, const std::string &group, bool missing)
{
    Installation installation;
    stdfs::path root = missing ? stdfs::path() : fs::Canonical(folder);
    if (root.empty()) root = folder.lexically_normal();
    installation.root = root;
    installation.rootUtf8 = fs::ToUtf8(root);
    installation.group = group;
    installation.id = fs::IdentityKey(root) + "|" + group;
    installation.modes = GroupProfiles(group);
    if (!installation.modes.empty()) installation.title = installation.modes.front()->title_id;
    installation.store = Store::Manual;
    installation.verified = false;
    installation.manual = true;
    installation.missing = missing;
    return installation;
}

void RefineStore(Installation &installation, const stdfs::path &candidateFolder)
{
    if (installation.store != Store::Local && installation.store != Store::Manual &&
        installation.store != Store::Retail && installation.store != Store::Portable) return;
    std::vector<stdfs::path> folders = { installation.root };
    if (!candidateFolder.empty()) folders.push_back(candidateFolder);
    if (installation.root.has_parent_path()) folders.push_back(installation.root.parent_path());
    for (const stdfs::path &folder : folders) {
        std::string name, id;
        if (ReadGogInfo(folder, name, id)) {
            installation.store = Store::Gog;
            if (!name.empty()) installation.storeTitle = name;
            if (!id.empty()) installation.storeId = id;
            if (installation.detail.empty()) installation.detail = "GOG installation";
            return;
        }
    }
}

void MergeInstallations(std::vector<Installation> &installations)
{
    std::map<std::string, std::size_t> index;
    std::vector<Installation> merged;
    merged.reserve(installations.size());
    for (Installation &installation : installations) {
        const auto found = index.find(installation.id);
        if (found == index.end()) {
            index.emplace(installation.id, merged.size());
            merged.push_back(std::move(installation));
            continue;
        }
        Installation &kept = merged[found->second];
        const bool keptVerified = kept.verified;
        if (StoreRank(installation.store) > StoreRank(kept.store)) {
            kept.store = installation.store;
            kept.detail = installation.detail;
            if (!installation.storeTitle.empty()) kept.storeTitle = installation.storeTitle;
            if (!installation.storeId.empty()) kept.storeId = installation.storeId;
        } else {
            if (kept.storeTitle.empty()) kept.storeTitle = installation.storeTitle;
            if (kept.storeId.empty()) kept.storeId = installation.storeId;
            if (kept.detail.empty()) kept.detail = installation.detail;
        }
        if (installation.verified && !keptVerified) {
            kept.modes = installation.modes;
            kept.root = installation.root;
            kept.rootUtf8 = installation.rootUtf8;
        }
        kept.verified = keptVerified || installation.verified;
        kept.manual = kept.manual || installation.manual;
        kept.portable = kept.portable || installation.portable;
        kept.missing = kept.missing && installation.missing;
        kept.markers |= installation.markers;
    }
    std::stable_sort(merged.begin(), merged.end(), [](const Installation &a, const Installation &b) {
        const int orderA = GroupOrder(a.group), orderB = GroupOrder(b.group);
        if (orderA != orderB) return orderA < orderB;
        return fs::Lower(a.rootUtf8) < fs::Lower(b.rootUtf8);
    });
    installations = std::move(merged);
}

std::vector<stdfs::path> ManualProbeOrder(const stdfs::path &picked)
{
    std::vector<stdfs::path> order;
    if (picked.empty()) return order;
    stdfs::path folder = picked;
    if (fs::IsRegularFile(folder)) folder = folder.parent_path();
    order.push_back(folder);
    const std::string leaf = fs::Lower(fs::ToUtf8(folder.filename()));
    const auto &names = BaseDirectoryNames();
    const bool baseDirectory = std::find(names.begin(), names.end(), leaf) != names.end();
    if ((baseDirectory || leaf == "gamedata" || leaf == "game") &&
        folder.has_parent_path() && folder.parent_path() != folder) {
        order.push_back(folder.parent_path());
    }
    return order;
}

std::vector<std::string> FindMods(const Installation &installation,
                                  const fntech2_game_profile_t *profile, std::size_t limit)
{
    std::vector<std::string> mods;
    if (!profile || !profile->base_game || !profile->supports_mods || installation.missing) return mods;
    const std::string base = fs::Lower(profile->base_game);
    for (const stdfs::path &folder : fs::Subdirectories(installation.root, 1024)) {
        const std::string name = fs::ToUtf8(folder.filename());
        const std::string lower = fs::Lower(name);
        if (name.empty() || name[0] == '.' || lower == base || lower == "rerelease" ||
            lower == "docs" || lower == "manual" || lower == "redist" || lower == "_commonredist") continue;
        bool hasContent = false;
        try {
            std::error_code error;
            stdfs::directory_iterator it(folder, stdfs::directory_options::skip_permission_denied, error);
            const stdfs::directory_iterator end;
            for (unsigned seen = 0; !error && it != end && seen < 4096 && !hasContent; it.increment(error), ++seen) {
                const stdfs::path &p = it->path();
                if (HasExtension(p, ".pak") || HasExtension(p, ".pkz") || HasExtension(p, ".pk3") ||
                    HasExtension(p, ".zip") || HasExtension(p, ".dll") || HasExtension(p, ".so") ||
                    HasExtension(p, ".dylib") || fs::EqualsNoCase(fs::ToUtf8(p.filename()), "progs.dat")) {
                    hasContent = true;
                }
            }
        } catch (const std::exception &) {
        }
        if (hasContent) mods.push_back(name);
        if (mods.size() >= limit) break;
    }
    return mods;
}

std::string ModDisplayName(const std::string &folder)
{
    if (fs::EqualsNoCase(folder, "xatrix")) return "The Reckoning (xatrix)";
    if (fs::EqualsNoCase(folder, "rogue")) return "Ground Zero (rogue)";
    if (fs::EqualsNoCase(folder, "ctf")) return "Threewave CTF (ctf)";
    if (fs::EqualsNoCase(folder, "zaero")) return "Zaero (zaero)";
    if (fs::EqualsNoCase(folder, "action")) return "Action Quake 2 (action)";
    if (fs::EqualsNoCase(folder, "dday")) return "D-Day: Normandy (dday)";
    if (fs::EqualsNoCase(folder, "pball")) return "Digital Paint: Paintball 2 (pball)";
    if (fs::EqualsNoCase(folder, "hipnotic")) return "Scourge of Armagon (hipnotic)";
    if (fs::EqualsNoCase(folder, "ad")) return "Arcane Dimensions (ad)";
    if (fs::EqualsNoCase(folder, "alkaline")) return "Alkaline (alkaline)";
    if (fs::EqualsNoCase(folder, "copper")) return "Copper (copper)";
    if (fs::EqualsNoCase(folder, "dwell")) return "Dwell (dwell)";
    if (fs::EqualsNoCase(folder, "quoth")) return "Quoth (quoth)";
    if (fs::EqualsNoCase(folder, "honey")) return "Honey (honey)";
    if (fs::EqualsNoCase(folder, "dopa")) return "Dimension of the Past (dopa)";
    if (fs::EqualsNoCase(folder, "mg1")) return "Dimension of the Machine (mg1)";
    if (fs::EqualsNoCase(folder, "mg3")) return "Dimension of the Machine Extras (mg3)";
    if (fs::EqualsNoCase(folder, "slayers")) return "Slayers Testaments (slayers)";
    return folder;
}

bool ProfileStartsInThisBuild(const fntech2_game_profile_t *profile, const Installation *installation)
{
    return ProfileUnavailableReason(profile, installation).empty();
}

std::string ProfileUnavailableReason(const fntech2_game_profile_t *profile, const Installation *installation)
{
    if (!profile || !Com_GameManagerCanActivate(profile)) {
        return "This game is not part of fnTech2's catalogue.";
    }

    if (Com_GameManagerSupportsRetailNativeModule(profile, kHostArchitecture, kHostExtension)) {
        return {};
    }

    // If the user supplied a host-matching native game module inside this
    // installation (for example a 64-bit build of a mod or game DLL), permit launch.
    if (installation && InstallationHasHostNativeModule(*installation, profile)) {
        return {};
    }

    if (profile->module_abi == FNTECH2_MODULE_ABI_RERELEASE) {
        return "Quake II Rerelease ships 64-bit Windows game code (game_x64.dll), which requires the 64-bit Windows build of fnTech2.";
    }
    if (profile->module_abi == FNTECH2_MODULE_ABI_KMQ2_TFOL) {
        return "Thirty Flights of Loving ships x86/x64 game modules (kmq2gamex86.dll / kmq2gamex64), which do not match this host architecture.";
    }
    if (profile->module_abi == FNTECH2_MODULE_ABI_AQTION) {
        return "AQtion ships x64/x86 Action Quake 2 game modules (gamex86_64 / gamex86), which do not match this host architecture.";
    }
    if (profile->module_abi == FNTECH2_MODULE_ABI_DDAY) {
        return "D-Day: Normandy ships x64/x86 game modules (gamex86_64 / gamex86), which do not match this host architecture.";
    }
    return std::string("Retail ") + (profile->title ? profile->title : profile->key) +
           " ships 32-bit Windows game code (" + (profile->retail_win_module ? profile->retail_win_module : "gamex86.dll") +
           "), which requires the 32-bit (x86) Windows build of fnTech2.";
}

} // namespace fntech2::launcher
