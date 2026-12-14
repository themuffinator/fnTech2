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
#include "launcher_launch.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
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
#elif defined(__aarch64__) || defined(__arm64__)
const char *const kHostArchitecture = "arm64";
#else
const char *const kHostArchitecture = "unknown";
#endif
#else
const char *const kHostExtension = ".so";
#if defined(__i386__)
const char *const kHostArchitecture = "i386";
#elif defined(__x86_64__) || defined(__amd64__)
const char *const kHostArchitecture = "x86_64";
#elif defined(__aarch64__) || defined(__arm64__)
const char *const kHostArchitecture = "arm64";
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

const char *PlatformSubdirForArch(const char *arch)
{
#if defined(_WIN32)
    if (arch && (fs::EqualsNoCase(arch, "x86_64") || fs::EqualsNoCase(arch, "x64"))) return "win64";
    if (arch && (fs::EqualsNoCase(arch, "x86") || fs::EqualsNoCase(arch, "i386"))) return "win32";
    return nullptr;
#elif defined(__APPLE__)
    (void)arch;
    return "macos";
#else
    (void)arch;
    return "linux";
#endif
}

bool DirHasNativeModuleForArch(const stdfs::path &dir, const fntech2_game_profile_t *profile, const char *arch)
{
    if (dir.empty() || !fs::IsDirectory(dir) || !profile || !arch || !arch[0]) return false;

    std::vector<stdfs::path> dirs = { dir };
    if (profile->module_abi == FNTECH2_MODULE_ABI_AQTION ||
        profile->module_abi == FNTECH2_MODULE_ABI_DDAY) {
        if (const char *plat = PlatformSubdirForArch(arch)) {
            const stdfs::path platDir = fs::FindChild(dir, plat);
            if (!platDir.empty() && fs::IsDirectory(platDir)) dirs.push_back(platDir);
        }
    }

    char filename[64];
    for (const stdfs::path &candDir : dirs) {
        for (unsigned i = 0;
             Com_GameManagerNativeModuleFilename(profile, arch, kHostExtension, i, filename, sizeof(filename));
             ++i) {
            const stdfs::path found = fs::FindChild(candDir, filename);
            if (found.empty() || !fs::IsRegularFile(found)) continue;
            const std::string utf8 = fs::ToUtf8(found);
            const fntech2_binary_arch_t probed = utf8.empty() ? FNTECH2_ARCH_UNKNOWN
                                                              : Com_ProbeBinaryArchitecture(utf8.c_str());
            if (probed == FNTECH2_ARCH_UNKNOWN || Com_BinaryArchMatchesHost(probed, arch)) return true;
        }
    }
    return false;
}

bool InstallationHasNativeModuleForArch(const Installation &installation, const fntech2_game_profile_t *profile,
    const char *arch, const std::string &mod = {})
{
    if (!profile || !profile->base_game || installation.missing || !arch || !arch[0]) return false;
    if (!mod.empty() && profile->supports_mods) {
        const stdfs::path modDir = fs::FindChild(installation.root, mod.c_str());
        if (DirHasNativeModuleForArch(modDir, profile, arch)) return true;
    }
    const stdfs::path baseDir = fs::FindChild(installation.root, profile->base_game);
    if (DirHasNativeModuleForArch(baseDir, profile, arch)) return true;
    if (profile->id == FNTECH2_PROFILE_Q2 || profile->id == FNTECH2_PROFILE_Q2_DEMO ||
        profile->id == FNTECH2_PROFILE_Q2_TEST || profile->id == FNTECH2_PROFILE_SIN) {
        if (DirHasNativeModuleForArch(installation.root, profile, arch)) return true;
    }
    return false;
}

bool InstallationHasHostNativeModule(const Installation &installation, const fntech2_game_profile_t *profile)
{
    return InstallationHasNativeModuleForArch(installation, profile, kHostArchitecture);
}

std::uint16_t ReadLE16(const unsigned char *p)
{
    return std::uint16_t(p[0]) | (std::uint16_t(p[1]) << 8);
}

std::uint32_t ReadLE32(const unsigned char *p)
{
    return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8) |
           (std::uint32_t(p[2]) << 16) | (std::uint32_t(p[3]) << 24);
}

std::uint64_t ReadLE64(const unsigned char *p)
{
    return std::uint64_t(ReadLE32(p)) | (std::uint64_t(ReadLE32(p + 4)) << 32);
}

void RecordMapEntry(const std::string &rawPath, bool isQ1, std::map<std::string, std::string> &seen)
{
    std::string normalized = rawPath;
    for (char &ch : normalized) {
        if (ch == '\\') ch = '/';
    }
    while (!normalized.empty() && normalized.front() == '/') normalized.erase(normalized.begin());
    const std::string lower = fs::Lower(normalized);
    if (lower.rfind("maps/", 0) != 0) return;
    if (lower.size() <= 9 || lower.compare(lower.size() - 4, 4, ".bsp") != 0) return;
    const std::string stem = normalized.substr(5, normalized.size() - 9);
    const std::string stemLower = fs::Lower(stem);
    if (stem.empty() || stem.find("..") != std::string::npos) return;
    // Skip Quake 1 standalone item bmodels (maps/b_bh10.bsp, maps/b_shell0.bsp, etc.).
    if (isQ1 && stemLower.rfind("b_", 0) == 0) return;
    if (seen.find(stemLower) == seen.end()) seen.emplace(stemLower, stem);
}

void ScanPakMaps(const stdfs::path &pakPath, bool isQ1, bool isDkPak, std::map<std::string, std::string> &seen)
{
    std::ifstream file(pakPath, std::ios::binary);
    if (!file) return;
    unsigned char header[12];
    if (!file.read(reinterpret_cast<char *>(header), sizeof(header))) return;
    if (std::memcmp(header, "PACK", 4) != 0) return;
    const std::uint32_t dirOfs = ReadLE32(header + 4);
    const std::uint32_t dirLen = ReadLE32(header + 8);
    if (dirLen == 0 || dirLen > 64u * 1024u * 72u) return;

    file.seekg(0, std::ios::end);
    const std::streamoff totalSize = file.tellg();
    if (totalSize < 0 || std::uint64_t(dirOfs) + std::uint64_t(dirLen) > std::uint64_t(totalSize)) return;

    std::uint32_t stride = 64u;
    if (isDkPak && (dirLen % 72u) == 0) {
        stride = 72u;
    } else if ((dirLen % 64u) != 0) {
        if ((dirLen % 72u) == 0) {
            stride = 72u;
        } else {
            return;
        }
    }

    file.seekg(std::streamoff(dirOfs), std::ios::beg);
    const std::uint32_t count = std::min<std::uint32_t>(dirLen / stride, 32768u);
    std::vector<unsigned char> buf(std::size_t(count) * stride);
    if (!file.read(reinterpret_cast<char *>(buf.data()), std::streamsize(buf.size()))) return;

    for (std::uint32_t i = 0; i < count; ++i) {
        const char *entryName = reinterpret_cast<const char *>(buf.data() + std::size_t(i) * stride);
        std::size_t len = 0;
        while (len < 56 && entryName[len] != '\0') ++len;
        if (len > 0) RecordMapEntry(std::string(entryName, len), isQ1, seen);
    }
}

void ScanZipMaps(const stdfs::path &zipPath, bool isQ1, std::map<std::string, std::string> &seen)
{
    std::ifstream file(zipPath, std::ios::binary);
    if (!file) return;
    file.seekg(0, std::ios::end);
    const std::streamoff totalSize = file.tellg();
    if (totalSize < 22) return;

    const std::size_t tailSize = std::size_t(std::min<std::streamoff>(totalSize, 65557));
    std::vector<unsigned char> tail(tailSize);
    file.seekg(totalSize - std::streamoff(tailSize), std::ios::beg);
    if (!file.read(reinterpret_cast<char *>(tail.data()), std::streamsize(tailSize))) return;

    std::size_t eocd = tailSize;
    for (std::size_t pos = tailSize - 22; ; --pos) {
        if (tail[pos] == 0x50 && tail[pos + 1] == 0x4b && tail[pos + 2] == 0x05 && tail[pos + 3] == 0x06) {
            eocd = pos;
            break;
        }
        if (pos == 0) break;
    }
    if (eocd == tailSize) return;

    const std::uint16_t entries = ReadLE16(tail.data() + eocd + 10);
    const std::uint32_t cdSize = ReadLE32(tail.data() + eocd + 12);
    const std::uint32_t cdOffset = ReadLE32(tail.data() + eocd + 16);
    if (cdSize == 0 || cdSize > 32u * 1024u * 1024u) return;
    if (std::uint64_t(cdOffset) + std::uint64_t(cdSize) > std::uint64_t(totalSize)) return;

    std::vector<unsigned char> cd(cdSize);
    file.seekg(std::streamoff(cdOffset), std::ios::beg);
    if (!file.read(reinterpret_cast<char *>(cd.data()), std::streamsize(cdSize))) return;

    std::size_t pos = 0;
    for (std::uint32_t i = 0; i < entries && pos + 46 <= cd.size(); ++i) {
        if (cd[pos] != 0x50 || cd[pos + 1] != 0x4b || cd[pos + 2] != 0x01 || cd[pos + 3] != 0x02) break;
        const std::uint16_t nameLen = ReadLE16(cd.data() + pos + 28);
        const std::uint16_t extraLen = ReadLE16(cd.data() + pos + 30);
        const std::uint16_t commentLen = ReadLE16(cd.data() + pos + 32);
        const std::size_t next = pos + 46 + nameLen + extraLen + commentLen;
        if (next > cd.size()) break;
        if (nameLen > 0) {
            const char *entryName = reinterpret_cast<const char *>(cd.data() + pos + 46);
            RecordMapEntry(std::string(entryName, nameLen), isQ1, seen);
        }
        pos = next;
    }
}

void ScanSinMaps(const stdfs::path &sinPath, bool isQ1, std::map<std::string, std::string> &seen)
{
    std::ifstream file(sinPath, std::ios::binary | std::ios::ate);
    const std::streamoff totalSize = file.tellg();
    if (!file || totalSize < 12) return;

    unsigned char header[32] = {};
    const std::size_t headLen = std::size_t(std::min<std::streamoff>(totalSize, 32));
    file.seekg(0, std::ios::beg);
    if (!file.read(reinterpret_cast<char *>(header), std::streamsize(headLen))) return;

    if (std::memcmp(header, "SPAK", 4) == 0) {
        const std::uint32_t dirOfs = ReadLE32(header + 4);
        const std::uint32_t dirLen = ReadLE32(header + 8);
        if (dirLen == 0 || (dirLen % 128u) != 0 || dirLen > 64u * 1024u * 128u) return;
        if (std::uint64_t(dirOfs) + std::uint64_t(dirLen) > std::uint64_t(totalSize)) return;
        file.seekg(std::streamoff(dirOfs), std::ios::beg);
        const std::uint32_t count = std::min<std::uint32_t>(dirLen / 128u, 32768u);
        std::vector<unsigned char> buf(static_cast<std::size_t>(count) * 128u);
        if (!file.read(reinterpret_cast<char *>(buf.data()), std::streamsize(buf.size()))) return;
        for (std::uint32_t i = 0; i < count; ++i) {
            const char *entryName = reinterpret_cast<const char *>(buf.data() + std::size_t(i) * 128u);
            std::size_t len = 0;
            while (len < 120 && entryName[len] != '\0') ++len;
            if (len > 0) RecordMapEntry(std::string(entryName, len), isQ1, seen);
        }
    } else if (headLen >= 32 && std::memcmp(header, "SRPK", 4) == 0) {
        const std::uint32_t version = ReadLE32(header + 4);
        const std::uint64_t entriesOfs = ReadLE64(header + 8);
        const std::uint64_t namesOfs = ReadLE64(header + 16);
        const std::uint32_t count = ReadLE32(header + 24);
        const std::uint32_t namesLen = ReadLE32(header + 28);
        if (version != 0 || count == 0 || count > 65536u || namesLen == 0 || namesLen > 16u * 1024u * 1024u) return;
        const std::uint64_t tableBytes = std::uint64_t(count) * 16u;
        if (entriesOfs > std::uint64_t(totalSize) || tableBytes > std::uint64_t(totalSize) - entriesOfs) return;
        if (namesOfs > std::uint64_t(totalSize) || std::uint64_t(namesLen) > std::uint64_t(totalSize) - namesOfs) return;
        std::vector<char> names(namesLen);
        file.seekg(std::streamoff(namesOfs), std::ios::beg);
        if (!file.read(names.data(), std::streamsize(namesLen))) return;
        std::vector<unsigned char> table(static_cast<std::size_t>(tableBytes));
        file.seekg(std::streamoff(entriesOfs), std::ios::beg);
        if (!file.read(reinterpret_cast<char *>(table.data()), std::streamsize(tableBytes))) return;
        for (std::uint32_t i = 0; i < count; ++i) {
            const std::uint32_t nofs = ReadLE32(table.data() + std::size_t(i) * 16u + 12);
            if (nofs >= namesLen) continue;
            std::size_t len = 0;
            while (nofs + len < namesLen && names[nofs + len] != '\0') ++len;
            if (len > 0) RecordMapEntry(std::string(names.data() + nofs, len), isQ1, seen);
        }
    }
}

void ScanAdatMaps(const stdfs::path &datPath, std::map<std::string, std::string> &seen)
{
    std::ifstream file(datPath, std::ios::binary);
    if (!file) return;
    unsigned char header[16];
    if (!file.read(reinterpret_cast<char *>(header), sizeof(header))) return;
    if (std::memcmp(header, "ADAT", 4) != 0) return;
    const std::uint32_t dirOfs = ReadLE32(header + 4);
    const std::uint32_t dirLen = ReadLE32(header + 8);
    const std::uint32_t ver = ReadLE32(header + 12);
    if (ver != 9u || dirLen == 0 || (dirLen % 144u) != 0 || dirLen > 32u * 1024u * 1024u) return;

    file.seekg(0, std::ios::end);
    const std::streamoff totalSize = file.tellg();
    if (totalSize < 0 || std::uint64_t(dirOfs) + std::uint64_t(dirLen) > std::uint64_t(totalSize)) return;

    file.seekg(std::streamoff(dirOfs), std::ios::beg);
    const std::uint32_t count = std::min<std::uint32_t>(dirLen / 144u, 32768u);
    std::vector<unsigned char> buf(std::size_t(count) * 144u);
    if (!file.read(reinterpret_cast<char *>(buf.data()), std::streamsize(buf.size()))) return;

    const std::string stemLower = fs::Lower(fs::ToUtf8(datPath.stem()));
    for (std::uint32_t i = 0; i < count; ++i) {
        const char *entryName = reinterpret_cast<const char *>(buf.data() + std::size_t(i) * 144u);
        std::size_t len = 0;
        while (len < 128 && entryName[len] != '\0') ++len;
        if (len == 0) continue;
        std::string raw(entryName, len);
        if (stemLower == "maps") {
            std::string lower = fs::Lower(raw);
            if (lower.rfind("maps/", 0) != 0 && lower.rfind("maps\\", 0) != 0) {
                raw = "maps/" + raw;
            }
        }
        RecordMapEntry(raw, false, seen);
    }
}

void ScanGameDirMaps(const stdfs::path &gameDir, bool isQ1, bool isDkPak, std::map<std::string, std::string> &seen)
{
    if (gameDir.empty() || !fs::IsDirectory(gameDir)) return;

    const stdfs::path mapsDir = fs::FindChild(gameDir, "maps");
    if (!mapsDir.empty() && fs::IsDirectory(mapsDir)) {
        try {
            std::error_code ec;
            stdfs::directory_iterator it(mapsDir, stdfs::directory_options::skip_permission_denied, ec);
            const stdfs::directory_iterator end;
            for (unsigned count = 0; !ec && it != end && count < 4096; it.increment(ec), ++count) {
                if (HasExtension(it->path(), ".bsp")) {
                    RecordMapEntry("maps/" + fs::ToUtf8(it->path().filename()), isQ1, seen);
                }
            }
        } catch (const std::exception &) {
        }
    }

    try {
        std::error_code ec;
        stdfs::directory_iterator it(gameDir, stdfs::directory_options::skip_permission_denied, ec);
        const stdfs::directory_iterator end;
        for (unsigned count = 0; !ec && it != end && count < 1024; it.increment(ec), ++count) {
            const stdfs::path &p = it->path();
            if (HasExtension(p, ".pak")) {
                ScanPakMaps(p, isQ1, isDkPak, seen);
            } else if (HasExtension(p, ".sin")) {
                ScanSinMaps(p, isQ1, seen);
            } else if (HasExtension(p, ".pkz") || HasExtension(p, ".pk3") || HasExtension(p, ".kpf")) {
                ScanZipMaps(p, isQ1, seen);
            } else if (HasExtension(p, ".dat")) {
                ScanAdatMaps(p, seen);
            }
        }
    } catch (const std::exception &) {
    }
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
        if (std::find(result.begin(), result.end(), "qw") == result.end()) result.push_back("qw");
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

bool DirHasKmq2Indicator(const stdfs::path &dir)
{
    if (dir.empty() || !fs::IsDirectory(dir)) return false;
    static const char *const kKmq2Files[] = {
        "kmq2gamex64.dll", "kmq2gamex86.dll", "kmq2gamex86_64.dll",
        "kmq2gamex64.so", "kmq2gamex86_64.so", "kmq2gamei386.so", "kmq2game.so",
        "kmq2gamearm64.dylib", "kmq2game.dylib",
        "kmquake2.pk3", "kmq2_pak00.pk3", "kmquake2_extras.pk3",
        "kmquake2_missionpack_support.pk3"
    };
    for (const char *name : kKmq2Files) {
        const stdfs::path found = fs::FindChild(dir, name);
        if (!found.empty() && fs::IsRegularFile(found)) return true;
    }
    return false;
}

bool RootHasKmq2CompanionInstall(const stdfs::path &root)
{
    const stdfs::path baseq2 = fs::FindChild(root, "baseq2");
    if (DirHasKmq2Indicator(baseq2)) return true;
    for (const stdfs::path &sub : fs::Subdirectories(root, 128)) {
        const std::string leaf = fs::Lower(fs::ToUtf8(sub.filename()));
        if (leaf == "baseq2" || leaf == "rerelease" || leaf.empty() || leaf[0] == '.') continue;
        if (DirHasKmq2Indicator(sub)) return true;
    }
    return false;
}

bool RootHasQwCompanionInstall(const stdfs::path &root)
{
    const stdfs::path qwDir = fs::FindChild(root, "qw");
    if (!qwDir.empty() && fs::IsDirectory(qwDir)) return true;
    static const char *const kQwFiles[] = {
        "glqwcl.exe", "qwcl.exe", "qwsv.exe", "mvdsv.exe",
        "ezquake.exe", "ezquake-x64.exe", "fteqw.exe", "fteqw64.exe",
        "qwcl", "glqwcl", "qwsv", "mvdsv", "ezquake", "fteqw"
    };
    for (const char *name : kQwFiles) {
        const stdfs::path found = fs::FindChild(root, name);
        if (!found.empty() && fs::IsRegularFile(found)) return true;
    }
    return false;
}

bool RootHasHwCompanionInstall(const stdfs::path &root)
{
    const stdfs::path hwDir = fs::FindChild(root, "hw");
    if (!hwDir.empty() && fs::IsDirectory(hwDir)) return true;
    static const char *const kHwFiles[] = {
        "glhwcl.exe", "hwcl.exe", "hwsv.exe", "hwcl", "glhwcl", "hwsv"
    };
    for (const char *name : kHwFiles) {
        const stdfs::path found = fs::FindChild(root, name);
        if (!found.empty() && fs::IsRegularFile(found)) return true;
    }
    return false;
}

std::vector<Installation> InstallationsFromProbe(const ProbedRoot &probe, const Candidate &candidate)
{
    std::vector<Installation> result;
    const std::string rootUtf8 = fs::ToUtf8(probe.root);
    const std::string identity = fs::IdentityKey(probe.root);
    unsigned effectiveMarkers = probe.markers;
    if ((effectiveMarkers & FNTECH2_MARKER_Q2) &&
        !(effectiveMarkers & FNTECH2_MARKER_KMQ2) &&
        RootHasKmq2CompanionInstall(probe.root)) {
        effectiveMarkers |= FNTECH2_MARKER_KMQ2;
    }
    if ((effectiveMarkers & (FNTECH2_MARKER_Q1 | FNTECH2_MARKER_Q1RE)) &&
        !(effectiveMarkers & FNTECH2_MARKER_QW) &&
        RootHasQwCompanionInstall(probe.root)) {
        effectiveMarkers |= FNTECH2_MARKER_QW;
    }
    if ((effectiveMarkers & FNTECH2_MARKER_HEXEN2) &&
        !(effectiveMarkers & FNTECH2_MARKER_HEXENWORLD) &&
        RootHasHwCompanionInstall(probe.root)) {
        effectiveMarkers |= FNTECH2_MARKER_HEXENWORLD;
    }
    for (unsigned i = 0; i < Com_GameManagerProfileCount(); ++i) {
        const fntech2_game_profile_t *profile = Com_GameManagerProfileAt(i);
        if (!profile || !(effectiveMarkers & profile->install_marker)) continue;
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
        installation.markers = effectiveMarkers;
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
    const bool knownExpansionSubdir =
        leaf == "xatrix" || leaf == "rogue" || leaf == "ctf" ||
        leaf == "zaero" || leaf == "zaereo" || leaf == "oblivion" ||
        leaf == "juggernaut" || leaf == "jugfull" || leaf == "jugg" ||
        leaf == "jug" || leaf == "canopy" || leaf == "hipnotic" ||
        leaf == "2015" || leaf == "dopa" || leaf == "mg1";
    if ((baseDirectory || knownExpansionSubdir || leaf == "gamedata" || leaf == "game") &&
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
            lower == "docs" || lower == "manual" || lower == "redist" || lower == "_commonredist" ||
            lower == "saves" || lower == "save" || lower == "screenshots" || lower == "scrnshot" ||
            lower == "demos" || lower == "configs" || lower == "logs" || lower == "cache" ||
            lower == "navdata" || lower == "drivers" || lower == "gamespy" || lower == "help" ||
            lower == "music" || lower == "sponsors" || lower == "user" ||
            lower == "dlls" || lower == "install" || lower == "plugins" || lower == "miles") continue;
        // Avoid treating another profile's standalone base directory as a mod under non-baseq2 installs.
        if (base != "baseq2" && lower == "baseq2") continue;
        if (base != "id1" && lower == "id1") continue;
        if (base != "main" && lower == "main") continue;
        if (base != "base" && lower == "base") continue;
        if (base != "anoxdata" && lower == "anoxdata") continue;
        if (base != "data" && lower == "data") continue;
        if (base != "data1" && lower == "data1") continue;
        if (profile->id == FNTECH2_PROFILE_QW && lower == "qw") continue;
        if (profile->id == FNTECH2_PROFILE_HEXENWORLD && lower == "hw") continue;
        bool hasContent = false;
        try {
            std::error_code error;
            stdfs::directory_iterator it(folder, stdfs::directory_options::skip_permission_denied, error);
            const stdfs::directory_iterator end;
            for (unsigned seen = 0; !error && it != end && seen < 4096 && !hasContent; it.increment(error), ++seen) {
                const stdfs::path &p = it->path();
                const std::string leaf = fs::Lower(fs::ToUtf8(p.filename()));
                if (HasExtension(p, ".pak") || HasExtension(p, ".pkz") || HasExtension(p, ".pk3") ||
                    HasExtension(p, ".sin") || HasExtension(p, ".kpf") || HasExtension(p, ".zip") || HasExtension(p, ".dat") ||
                    HasExtension(p, ".dll") || HasExtension(p, ".so") || HasExtension(p, ".dylib") ||
                    leaf == "progs.dat" || leaf == "qwprogs.dat" || leaf == "hwprogs.dat" || leaf == "mapdb.json" || (leaf == "maps" && fs::IsDirectory(p))) {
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

namespace {

int ZaeroCampaignRank(const std::string &lower)
{
    static const char *const kOrder[] = {
        "zbase1", "zbase2",
        "zdef1", "zdef2", "zdef3", "zdef4",
        "zwaste1", "zwaste2", "zwaste3",
        "ztomb1", "ztomb2", "ztomb3", "ztomb4",
        "zboss",
        "zdm1", "zdm2", "zdm3", "zdm4", "zdm5", "zdm6"
    };
    for (std::size_t i = 0; i < sizeof(kOrder) / sizeof(kOrder[0]); ++i) {
        if (lower == kOrder[i]) return int(i);
    }
    return 10000;
}

bool ParseUnsignedSuffix(const std::string &s, std::size_t pos, int &out)
{
    if (pos >= s.size()) return false;
    int val = 0;
    for (std::size_t i = pos; i < s.size(); ++i) {
        if (s[i] < '0' || s[i] > '9') return false;
        val = val * 10 + (s[i] - '0');
        if (val > 10000) return false;
    }
    out = val;
    return true;
}

int JuggernautCampaignRank(const std::string &lower)
{
    if (lower == "base1") return 0;
    int num = 0;
    if (lower.rfind("jug", 0) == 0 && ParseUnsignedSuffix(lower, 3, num) && num > 0) return num;
    if (lower.rfind("jdm", 0) == 0 && ParseUnsignedSuffix(lower, 3, num)) return 500 + num;
    if (lower.rfind("jugdm", 0) == 0 && ParseUnsignedSuffix(lower, 5, num)) return 500 + num;
    return 10000;
}

} // namespace

std::vector<std::string> FindMaps(const Installation &installation,
                                  const fntech2_game_profile_t *profile, const std::string &mod, std::size_t limit)
{
    std::vector<std::string> maps;
    if (!profile || !profile->base_game || installation.missing || limit == 0) return maps;
    const bool isQ1 = profile->id == FNTECH2_PROFILE_Q1 ||
                      profile->id == FNTECH2_PROFILE_Q1RE ||
                      profile->id == FNTECH2_PROFILE_QW ||
                      profile->id == FNTECH2_PROFILE_HEXEN2 ||
                      profile->id == FNTECH2_PROFILE_HEXENWORLD;
    const bool isDkPak = (profile->archive_flags & FNTECH2_ARCHIVE_DKPAK) != 0u;

    std::map<std::string, std::string> modMaps;
    if (!mod.empty() && profile->supports_mods) {
        ScanGameDirMaps(fs::FindChild(installation.root, mod.c_str()), isQ1, isDkPak, modMaps);
    }

    std::map<std::string, std::string> baseMaps;
    if (profile->id == FNTECH2_PROFILE_HEXENWORLD) {
        ScanGameDirMaps(fs::FindChild(installation.root, "hw"), isQ1, isDkPak, baseMaps);
        ScanGameDirMaps(fs::FindChild(installation.root, "portals"), isQ1, isDkPak, baseMaps);
    } else if (profile->id == FNTECH2_PROFILE_QW) {
        ScanGameDirMaps(fs::FindChild(installation.root, "qw"), isQ1, isDkPak, baseMaps);
    }
    ScanGameDirMaps(fs::FindChild(installation.root, profile->base_game), isQ1, isDkPak, baseMaps);

    std::vector<std::pair<std::string, std::string>> orderedModMaps(modMaps.begin(), modMaps.end());
    const std::string modLower = fs::Lower(mod);
    const bool isZaero = modLower == "zaero" || modLower == "zaereo";
    const bool isJuggernaut =
        modLower == "juggernaut" || modLower == "jugfull" ||
        modLower == "jugg" || modLower == "jug" || modLower == "canopy" ||
        modMaps.find("jug2") != modMaps.end() ||
        modMaps.find("jug1") != modMaps.end();
    if (isZaero) {
        std::stable_sort(orderedModMaps.begin(), orderedModMaps.end(),
            [](const auto &a, const auto &b) {
                const int ra = ZaeroCampaignRank(a.first), rb = ZaeroCampaignRank(b.first);
                return ra != rb ? ra < rb : a.first < b.first;
            });
    } else if (isJuggernaut) {
        std::stable_sort(orderedModMaps.begin(), orderedModMaps.end(),
            [](const auto &a, const auto &b) {
                const int ra = JuggernautCampaignRank(a.first), rb = JuggernautCampaignRank(b.first);
                return ra != rb ? ra < rb : a.first < b.first;
            });
    }

    // Mod maps first, then base maps (deduplicated case-insensitively).
    for (const auto &[key, name] : orderedModMaps) {
        if (maps.size() >= limit) break;
        maps.push_back(name);
    }
    for (const auto &[key, name] : baseMaps) {
        if (maps.size() >= limit) break;
        if (modMaps.find(key) == modMaps.end()) maps.push_back(name);
    }
    return maps;
}

std::string ModDisplayName(const std::string &folder, const fntech2_game_profile_t *profile)
{
    if (fs::EqualsNoCase(folder, "xatrix")) return "The Reckoning (xatrix)";
    if (fs::EqualsNoCase(folder, "rogue")) {
        if (profile && (profile->id == FNTECH2_PROFILE_Q1 ||
                        profile->id == FNTECH2_PROFILE_Q1RE ||
                        profile->id == FNTECH2_PROFILE_QW))
            return "Dissolution of Eternity (rogue)";
        return "Ground Zero (rogue)";
    }
    if (fs::EqualsNoCase(folder, "ctf")) {
        if (profile && profile->id == FNTECH2_PROFILE_SIN) return "SiN Capture the Flag (ctf)";
        return "Threewave CTF (ctf)";
    }
    if (fs::EqualsNoCase(folder, "2015")) return "Wages of Sin (2015)";
    if (fs::EqualsNoCase(folder, "zaero")) return "Zaero (zaero)";
    if (fs::EqualsNoCase(folder, "zaereo")) return "ZaeREo (zaereo)";
    if (fs::EqualsNoCase(folder, "juggernaut")) return "Juggernaut: The New Story (juggernaut)";
    if (fs::EqualsNoCase(folder, "jugfull")) return "Juggernaut: The New Story (jugfull)";
    if (fs::EqualsNoCase(folder, "jugg")) return "Juggernaut: The New Story (jugg)";
    if (fs::EqualsNoCase(folder, "jug")) return "Juggernaut: The New Story (jug)";
    if (fs::EqualsNoCase(folder, "canopy")) return "Juggernaut: The New Story (canopy)";
    if (fs::EqualsNoCase(folder, "oblivion")) return "Oblivion (oblivion)";
    if (fs::EqualsNoCase(folder, "arena")) return "Rocket Arena 2 (arena)";
    if (fs::EqualsNoCase(folder, "lithium")) return "Lithium II (lithium)";
    if (fs::EqualsNoCase(folder, "opentdm")) return "OpenTDM (opentdm)";
    if (fs::EqualsNoCase(folder, "tourney")) return "OSP Tourney (tourney)";
    if (fs::EqualsNoCase(folder, "lazarus")) return "Lazarus (lazarus)";
    if (fs::EqualsNoCase(folder, "missionpack")) return "KMQuake2 Missionpack (missionpack)";
    if (fs::EqualsNoCase(folder, "awaken2")) return "Awakening 2 (awaken2)";
    if (fs::EqualsNoCase(folder, "citadel")) return "The Citadel (citadel)";
    if (fs::EqualsNoCase(folder, "3zb2")) return "3rd Zigock Bot 2 (3zb2)";
    if (fs::EqualsNoCase(folder, "weapons")) return "WOD Xtreme (weapons)";
    if (fs::EqualsNoCase(folder, "gen")) return "Generations (gen)";
    if (fs::EqualsNoCase(folder, "q2-25")) return "Quake II 25th Anniversary (q2-25)";
    if (fs::EqualsNoCase(folder, "freezetag")) return "Freeze Tag (freezetag)";
    if (fs::EqualsNoCase(folder, "3tctf")) return "Three Team CTF (3tctf)";
    if (fs::EqualsNoCase(folder, "action")) return "Action Quake 2 (action)";
    if (fs::EqualsNoCase(folder, "dday")) return "D-Day: Normandy (dday)";
    if (fs::EqualsNoCase(folder, "pball")) return "Digital Paint: Paintball 2 (pball)";
    if (fs::EqualsNoCase(folder, "hipnotic")) return "Scourge of Armagon (hipnotic)";
    if (fs::EqualsNoCase(folder, "dopa")) return "Dimension of the Past (dopa)";
    if (fs::EqualsNoCase(folder, "mg1")) return "Dimension of the Machine (mg1)";
    if (fs::EqualsNoCase(folder, "ad")) return "Arcane Dimensions (ad)";
    if (fs::EqualsNoCase(folder, "copper")) return "Copper (copper)";
    if (fs::EqualsNoCase(folder, "alkaline")) return "Alkaline (alkaline)";
    if (fs::EqualsNoCase(folder, "portals")) return "Portal of Praevus (portals)";
    if (fs::EqualsNoCase(folder, "siege")) return "HexenWorld: Siege (siege)";
    if (fs::EqualsNoCase(folder, "hwctf")) return "HexenWorld CTF (hwctf)";
    if (fs::EqualsNoCase(folder, "dwell")) return "Dwell (dwell)";
    if (fs::EqualsNoCase(folder, "quoth")) return "Quoth (quoth)";
    if (fs::EqualsNoCase(folder, "honey")) return "Honey (honey)";
    if (fs::EqualsNoCase(folder, "mg3")) return "Dimension of the Machine Extras (mg3)";
    if (fs::EqualsNoCase(folder, "slayers")) return "Slayers Testaments (slayers)";
    if (fs::EqualsNoCase(folder, "fortress")) return "TeamFortress (fortress)";
    if (fs::EqualsNoCase(folder, "ktx")) return "KTX (ktx)";
    if (fs::EqualsNoCase(folder, "ktpro")) return "KTPro (ktpro)";
    if (fs::EqualsNoCase(folder, "portals")) return "Portal of Praevus (portals)";
    if (fs::EqualsNoCase(folder, "hw")) return "HexenWorld (hw)";
    if (fs::EqualsNoCase(folder, "siege")) return "HexenWorld: Siege (siege)";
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
    if (profile->module_abi == FNTECH2_MODULE_ABI_KMQ2) {
        return "KMQuake2 / Lazarus requires a host-matching kmq2game module (kmq2gamex64.dll / kmq2gamex86.dll / kmq2game*.so / .dylib).";
    }
    if (profile->module_abi == FNTECH2_MODULE_ABI_AQTION) {
        return "AQtion ships x64/x86 Action Quake 2 game modules (gamex86_64 / gamex86), which do not match this host architecture.";
    }
    if (profile->module_abi == FNTECH2_MODULE_ABI_DDAY) {
        return "D-Day: Normandy ships x64/x86 game modules (gamex86_64 / gamex86), which do not match this host architecture.";
    }
    if (profile->module_abi == FNTECH2_MODULE_ABI_UFOAI) {
        return "Official Windows UFO: Alien Invasion 2.5 ships 32-bit base/game.dll (requiring the 32-bit Windows build of fnTech2, or a matching 64-bit base/game.dll).";
    }
    return std::string("Retail ") + (profile->title ? profile->title : profile->key) +
           " ships 32-bit Windows game code (" + (profile->retail_win_module ? profile->retail_win_module : "gamex86.dll") +
           "), which requires the 32-bit (x86) Windows build of fnTech2.";
}

bool ResolveEngineFor(const EngineBinaries &binaries, const fntech2_game_profile_t *profile,
    const Installation *installation, const std::string &mod, bool dedicated,
    ResolvedEngine *out, std::string *reason)
{
    if (out) *out = ResolvedEngine();
    if (reason) reason->clear();

    if (!profile || !Com_GameManagerCanActivate(profile)) {
        if (reason) *reason = "This game is not part of fnTech2's catalogue.";
        return false;
    }

    // If no engine binaries were discovered at all, fall back to host-build compatibility diagnostics.
    if (binaries.entries.empty()) {
        const std::string hostReason = ProfileUnavailableReason(profile, installation);
        if (!hostReason.empty()) {
            if (reason) *reason = hostReason;
            return false;
        }
        if (out) {
            out->archTag = (profile->module_abi == FNTECH2_MODULE_ABI_QUAKEC ||
                            profile->module_abi == FNTECH2_MODULE_ABI_QUAKEC_QW) ? "QuakeC"
                         : (profile->module_abi == FNTECH2_MODULE_ABI_HEXENC ||
                            profile->module_abi == FNTECH2_MODULE_ABI_HEXENC_HW) ? "HexenC"
                         : (profile->module_abi == FNTECH2_MODULE_ABI_DAIKATANA) ? "Native"
                         : (profile->module_abi == FNTECH2_MODULE_ABI_ANACHRONOX ||
                            profile->module_abi == FNTECH2_MODULE_ABI_SOF) ? "Built-in"
                         : BinaryArchLabel(
#if defined(_M_AMD64) || defined(__x86_64__) || defined(__amd64__)
                FNTECH2_ARCH_X64
#elif defined(_M_IX86) || defined(__i386__)
                FNTECH2_ARCH_X86
#elif defined(_M_ARM64) || defined(__aarch64__)
                FNTECH2_ARCH_ARM64
#else
                FNTECH2_ARCH_UNKNOWN
#endif
            );
        }
        return true;
    }

    // QuakeC / HexenC VM and built-in runtime profiles are architecture-neutral: use the primary discovered binary.
    if (profile->module_abi == FNTECH2_MODULE_ABI_QUAKEC ||
        profile->module_abi == FNTECH2_MODULE_ABI_QUAKEC_QW ||
        profile->module_abi == FNTECH2_MODULE_ABI_HEXENC ||
        profile->module_abi == FNTECH2_MODULE_ABI_HEXENC_HW ||
        profile->module_abi == FNTECH2_MODULE_ABI_DAIKATANA ||
        profile->module_abi == FNTECH2_MODULE_ABI_ANACHRONOX ||
        profile->module_abi == FNTECH2_MODULE_ABI_SOF) {
        for (const EngineBinary &entry : binaries.entries) {
            const stdfs::path &exe = dedicated ? entry.dedicated : entry.client;
            if (exe.empty()) continue;
            if (out) {
                out->executable = exe;
                out->arch = entry.arch;
                out->archTag = (profile->module_abi == FNTECH2_MODULE_ABI_QUAKEC ||
                                profile->module_abi == FNTECH2_MODULE_ABI_QUAKEC_QW) ? "QuakeC"
                             : (profile->module_abi == FNTECH2_MODULE_ABI_HEXENC ||
                                profile->module_abi == FNTECH2_MODULE_ABI_HEXENC_HW) ? "HexenC"
                             : (profile->module_abi == FNTECH2_MODULE_ABI_DAIKATANA) ? "Native"
                             : "Built-in";
            }
            return true;
        }
        if (reason) *reason = dedicated ? "No fnTech2 dedicated server binary was found." : "No fnTech2 engine binary was found.";
        return false;
    }

    // Pass 1: if a mod is active and ships a native module matching one of our discovered engines, prefer that exact engine.
    if (installation && !mod.empty() && profile->supports_mods) {
        const stdfs::path modDir = fs::FindChild(installation->root, mod.c_str());
        for (const EngineBinary &entry : binaries.entries) {
            const stdfs::path &exe = dedicated ? entry.dedicated : entry.client;
            if (exe.empty() || entry.archName.empty()) continue;
            if (DirHasNativeModuleForArch(modDir, profile, entry.archName.c_str())) {
                if (out) {
                    out->executable = exe;
                    out->arch = entry.arch;
                    out->archTag = BinaryArchLabel(entry.arch);
                }
                return true;
            }
        }
    }

    // Pass 2: match any discovered engine binary whose architecture natively supports this profile or a present module.
    for (const EngineBinary &entry : binaries.entries) {
        const stdfs::path &exe = dedicated ? entry.dedicated : entry.client;
        if (exe.empty() || entry.archName.empty()) continue;
        if (Com_GameManagerSupportsRetailNativeModule(profile, entry.archName.c_str(), kHostExtension) ||
            (installation && InstallationHasNativeModuleForArch(*installation, profile, entry.archName.c_str(), mod))) {
            if (out) {
                out->executable = exe;
                out->arch = entry.arch;
                out->archTag = BinaryArchLabel(entry.arch);
            }
            return true;
        }
    }

    if (reason) {
        *reason = ProfileUnavailableReason(profile, installation);
        if (reason->empty()) {
            *reason = dedicated
                ? "No matching fnTech2 dedicated server binary is installed for this game's architecture."
                : "No matching fnTech2 engine binary is installed for this game's architecture.";
        }
    }
    return false;
}

bool ProfileStartsWithBinaries(const fntech2_game_profile_t *profile, const Installation *installation,
    const EngineBinaries &binaries, const std::string &mod)
{
    return ResolveEngineFor(binaries, profile, installation, mod, false, nullptr, nullptr);
}

std::string ProfileUnavailableReasonWithBinaries(const fntech2_game_profile_t *profile,
    const Installation *installation, const EngineBinaries &binaries, const std::string &mod)
{
    std::string reason;
    ResolveEngineFor(binaries, profile, installation, mod, false, nullptr, &reason);
    return reason;
}

} // namespace fntech2::launcher
