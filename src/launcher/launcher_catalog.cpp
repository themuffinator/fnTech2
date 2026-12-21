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
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <system_error>
#include <unordered_map>
#include <unordered_set>

#if defined(FNTECH2_LAUNCHER_HAS_ZLIB)
#include <zlib.h>
#endif

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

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

bool EndsWithBspCI(const char *s, std::size_t len)
{
    if (len < 4) return false;
    auto lo = [](char c) -> char {
        return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
    };
    return s[len - 4] == '.' &&
           lo(s[len - 3]) == 'b' &&
           lo(s[len - 2]) == 's' &&
           lo(s[len - 1]) == 'p';
}

bool LooksLikeMapEntry(const char *s, std::size_t len)
{
    std::size_t off = 0;
    while (off < len && (s[off] == '/' || s[off] == '\\')) ++off;
    if (len - off <= 9) return false;
    auto lo = [](char c) -> char {
        return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
    };
    if (lo(s[off + 0]) != 'm' || lo(s[off + 1]) != 'a' ||
        lo(s[off + 2]) != 'p' || lo(s[off + 3]) != 's' ||
        (s[off + 4] != '/' && s[off + 4] != '\\')) {
        return false;
    }
    return EndsWithBspCI(s + off, len - off);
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
    if (stem.empty() || stem.size() > 128 ||
        stem[0] == '+' || stem[0] == '-' || stem[0] == '/' || stem[0] == '.' ||
        stem.find("..") != std::string::npos || stem.find("//") != std::string::npos ||
        stem.find("/*") != std::string::npos) {
        return;
    }
    for (unsigned char c : stem) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '/' || c == '-';
        if (!ok) return;
    }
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
        if (LooksLikeMapEntry(entryName, len)) RecordMapEntry(std::string(entryName, len), isQ1, seen);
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
            if (LooksLikeMapEntry(entryName, nameLen)) {
                RecordMapEntry(std::string(entryName, nameLen), isQ1, seen);
            }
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
            if (LooksLikeMapEntry(entryName, len)) RecordMapEntry(std::string(entryName, len), isQ1, seen);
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
            if (LooksLikeMapEntry(names.data() + nofs, len)) {
                RecordMapEntry(std::string(names.data() + nofs, len), isQ1, seen);
            }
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
    const bool isMapsDat = (stemLower == "maps");
    for (std::uint32_t i = 0; i < count; ++i) {
        const char *entryName = reinterpret_cast<const char *>(buf.data() + std::size_t(i) * 144u);
        std::size_t len = 0;
        while (len < 128 && entryName[len] != '\0') ++len;
        if (len == 0 || !EndsWithBspCI(entryName, len)) continue;
        if (!isMapsDat && !LooksLikeMapEntry(entryName, len)) continue;
        std::string raw(entryName, len);
        if (isMapsDat && !LooksLikeMapEntry(entryName, len)) {
            raw = "maps/" + raw;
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

bool ReadGogInfoUncached(const stdfs::path &folder, std::string &name, std::string &id)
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

bool ReadGogInfo(const stdfs::path &folder, std::string &name, std::string &id, GogInfoCache *cache = nullptr)
{
    if (folder.empty()) return false;
    if (cache) {
        const std::string key = fs::IdentityKey(folder);
        auto it = cache->find(key);
        if (it != cache->end()) {
            if (!it->second.found) return false;
            name = it->second.name;
            id = it->second.id;
            return true;
        }
        GogInfoCacheEntry entry;
        entry.found = ReadGogInfoUncached(folder, entry.name, entry.id);
        if (entry.found) {
            name = entry.name;
            id = entry.id;
        }
        const bool ok = entry.found;
        cache->emplace(key, std::move(entry));
        return ok;
    }
    return ReadGogInfoUncached(folder, name, id);
}

const std::unordered_set<std::string> &BaseDirectoryNameSet()
{
    static const std::unordered_set<std::string> set = [] {
        const auto &names = BaseDirectoryNames();
        return std::unordered_set<std::string>(names.begin(), names.end());
    }();
    return set;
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
    const auto &names = BaseDirectoryNameSet();
    try {
        std::error_code error;
        stdfs::directory_iterator it(folder, stdfs::directory_options::skip_permission_denied, error);
        const stdfs::directory_iterator end;
        for (unsigned seen = 0; !error && it != end && seen < 4096; it.increment(error), ++seen) {
            const std::string leaf = fs::Lower(fs::ToUtf8(it->path().filename()));
            if (names.find(leaf) == names.end()) continue;
            std::error_code typeError;
            if (it->is_directory(typeError) && !typeError) return true;
        }
    } catch (const std::exception &) {
    }
    return false;
}

std::vector<ProbedRoot> ProbeCanonicalFolder(const stdfs::path &canonicalFolder)
{
    std::vector<ProbedRoot> result;
    if (canonicalFolder.empty() || !fs::IsDirectory(canonicalFolder)) return result;

    /* Single directory pass over canonicalFolder simultaneously checks whether
     * canonicalFolder itself holds any base game directory and discovers nested
     * container subdirectories (rerelease, GameData, game, Content). */
    const auto &baseNames = BaseDirectoryNameSet();
    bool rootMightHoldGame = false;
    std::vector<stdfs::path> nestedRoots;
    try {
        std::error_code error;
        stdfs::directory_iterator it(canonicalFolder, stdfs::directory_options::skip_permission_denied, error);
        const stdfs::directory_iterator end;
        for (unsigned seen = 0; !error && it != end && seen < 4096; it.increment(error), ++seen) {
            const std::string leaf = fs::Lower(fs::ToUtf8(it->path().filename()));
            const bool isBase = !rootMightHoldGame && (baseNames.find(leaf) != baseNames.end());
            const bool isNested = (leaf == "rerelease" || leaf == "gamedata" || leaf == "game" || leaf == "content");
            if (!isBase && !isNested) continue;
            std::error_code typeError;
            if (!it->is_directory(typeError) || typeError) continue;
            if (isBase) rootMightHoldGame = true;
            if (isNested) {
                const stdfs::path child = it->path();
                nestedRoots.push_back(child);
                if (leaf == "content") {
                    const stdfs::path contentRe = fs::FindChild(child, "rerelease");
                    if (!contentRe.empty() && fs::IsDirectory(contentRe)) nestedRoots.push_back(contentRe);
                }
            }
        }
    } catch (const std::exception &) {
    }

    if (fs::EqualsNoCase(fs::ToUtf8(canonicalFolder.extension()), ".app")) {
        nestedRoots.push_back(canonicalFolder / "Contents" / "Resources");
        nestedRoots.push_back(canonicalFolder / "Contents" / "Resources" / "game");
    }

    std::vector<std::string> seen;
    seen.push_back(fs::IdentityKey(canonicalFolder));
    if (rootMightHoldGame) {
        const std::string utf8 = fs::ToUtf8(canonicalFolder);
        if (!utf8.empty()) {
            const unsigned markers = Com_ProbeGameProfileMarkers(utf8.c_str());
            if (markers & ~unsigned(FNTECH2_MARKER_UNRECOGNIZED_PAK)) result.push_back({ canonicalFolder, markers });
        }
    }

    for (const stdfs::path &candidate : nestedRoots) {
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

std::vector<ProbedRoot> ProbeFolder(const stdfs::path &folder)
{
    if (!fs::IsDirectory(folder)) return {};
    const stdfs::path canonical = fs::Canonical(folder);
    if (canonical.empty()) return {};
    return ProbeCanonicalFolder(canonical);
}

bool DirHasKmq2Indicator(const stdfs::path &dir)
{
    if (dir.empty() || !fs::IsDirectory(dir)) return false;
    static const std::unordered_set<std::string> kKmq2Files = {
        "kmq2gamex64.dll", "kmq2gamex86.dll", "kmq2gamex86_64.dll",
        "kmq2gamex64.so", "kmq2gamex86_64.so", "kmq2gamei386.so", "kmq2game.so",
        "kmq2gamearm64.dylib", "kmq2game.dylib",
        "kmquake2.pk3", "kmq2_pak00.pk3", "kmquake2_extras.pk3",
        "kmquake2_missionpack_support.pk3"
    };
    try {
        std::error_code error;
        stdfs::directory_iterator it(dir, stdfs::directory_options::skip_permission_denied, error);
        const stdfs::directory_iterator end;
        for (unsigned seen = 0; !error && it != end && seen < 4096; it.increment(error), ++seen) {
            const std::string leaf = fs::Lower(fs::ToUtf8(it->path().filename()));
            if (kKmq2Files.find(leaf) == kKmq2Files.end()) continue;
            std::error_code typeError;
            if (it->is_regular_file(typeError) && !typeError) return true;
        }
    } catch (const std::exception &) {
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
    static const std::unordered_set<std::string> kQwFiles = {
        "glqwcl.exe", "qwcl.exe", "qwsv.exe", "mvdsv.exe",
        "ezquake.exe", "ezquake-x64.exe", "fteqw.exe", "fteqw64.exe",
        "qwcl", "glqwcl", "qwsv", "mvdsv", "ezquake", "fteqw"
    };
    try {
        std::error_code error;
        stdfs::directory_iterator it(root, stdfs::directory_options::skip_permission_denied, error);
        const stdfs::directory_iterator end;
        for (unsigned seen = 0; !error && it != end && seen < 4096; it.increment(error), ++seen) {
            const std::string leaf = fs::Lower(fs::ToUtf8(it->path().filename()));
            if (leaf == "qw") {
                std::error_code typeError;
                if (it->is_directory(typeError) && !typeError) return true;
            } else if (kQwFiles.find(leaf) != kQwFiles.end()) {
                std::error_code typeError;
                if (it->is_regular_file(typeError) && !typeError) return true;
            }
        }
    } catch (const std::exception &) {
    }
    return false;
}

bool RootHasHwCompanionInstall(const stdfs::path &root)
{
    static const std::unordered_set<std::string> kHwFiles = {
        "glhwcl.exe", "hwcl.exe", "hwsv.exe", "hwcl", "glhwcl", "hwsv"
    };
    try {
        std::error_code error;
        stdfs::directory_iterator it(root, stdfs::directory_options::skip_permission_denied, error);
        const stdfs::directory_iterator end;
        for (unsigned seen = 0; !error && it != end && seen < 4096; it.increment(error), ++seen) {
            const std::string leaf = fs::Lower(fs::ToUtf8(it->path().filename()));
            if (leaf == "hw") {
                std::error_code typeError;
                if (it->is_directory(typeError) && !typeError) return true;
            } else if (kHwFiles.find(leaf) != kHwFiles.end()) {
                std::error_code typeError;
                if (it->is_regular_file(typeError) && !typeError) return true;
            }
        }
    } catch (const std::exception &) {
    }
    return false;
}

std::vector<Installation> InstallationsFromProbe(const ProbedRoot &probe, const Candidate &candidate,
    GogInfoCache *gogCache)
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
        RefineStore(installation, candidate.path, gogCache);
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

void RefineStore(Installation &installation, const stdfs::path &candidateFolder, GogInfoCache *gogCache)
{
    if (installation.store != Store::Local && installation.store != Store::Manual &&
        installation.store != Store::Retail && installation.store != Store::Portable) return;
    std::vector<stdfs::path> folders = { installation.root };
    if (!candidateFolder.empty()) folders.push_back(candidateFolder);
    if (installation.root.has_parent_path()) folders.push_back(installation.root.parent_path());
    for (const stdfs::path &folder : folders) {
        std::string name, id;
        if (ReadGogInfo(folder, name, id, gogCache)) {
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
                                  const fntech2_game_profile_t *profile, std::size_t limit,
                                  const stdfs::path &userHomeDir)
{
    std::vector<std::string> mods;
    std::set<std::string> seenLower;
    if (!profile || !profile->base_game || !profile->supports_mods || installation.missing) return mods;
    const std::string base = fs::Lower(profile->base_game);
    auto scanRoot = [&](const stdfs::path &rootDir) {
        if (rootDir.empty() || !fs::IsDirectory(rootDir)) return;
        for (const stdfs::path &folder : fs::Subdirectories(rootDir, 1024)) {
            if (mods.size() >= limit) break;
            const std::string name = fs::ToUtf8(folder.filename());
            const std::string lower = fs::Lower(name);
            if (name.empty() || name[0] == '.' || lower == base || lower == "rerelease" ||
                lower == "docs" || lower == "manual" || lower == "redist" || lower == "_commonredist" ||
                lower == "saves" || lower == "save" || lower == "screenshots" || lower == "scrnshot" ||
                lower == "demos" || lower == "configs" || lower == "logs" || lower == "cache" ||
                lower == "navdata" || lower == "drivers" || lower == "gamespy" || lower == "help" ||
                lower == "music" || lower == "sponsors" || lower == "user" ||
                lower == "dlls" || lower == "install" || lower == "plugins" || lower == "miles") continue;
            if (seenLower.count(lower)) continue;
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
            if (hasContent) {
                seenLower.insert(lower);
                mods.push_back(name);
            }
        }
    };
    scanRoot(installation.root);
    if (!userHomeDir.empty()) scanRoot(userHomeDir);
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
                                  const fntech2_game_profile_t *profile, const std::string &mod,
                                  std::size_t limit, const stdfs::path &userHomeDir)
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
        if (!userHomeDir.empty()) {
            ScanGameDirMaps(fs::FindChild(userHomeDir, mod.c_str()), isQ1, isDkPak, modMaps);
        }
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
    if (fs::EqualsNoCase(folder, "hw")) return "HexenWorld (hw)";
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
    ResolvedEngine *out, std::string *reason, const stdfs::path &companionModuleDir)
{
    if (out) *out = ResolvedEngine();
    if (reason) reason->clear();

    if (!profile || !Com_GameManagerCanActivate(profile)) {
        if (reason) *reason = "This game is not part of fnTech2's catalogue.";
        return false;
    }

    // If no engine binaries were discovered at all, fall back to host-build compatibility diagnostics.
    if (binaries.entries.empty()) {
        if (!companionModuleDir.empty() && fs::IsDirectory(companionModuleDir)) {
            if (out) {
                out->archTag = "Companion GPL";
            }
            return true;
        }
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

    // Pass 0: if the player explicitly selected a companion GPL module directory, match the engine binary for that arch.
    if (!companionModuleDir.empty() && fs::IsDirectory(companionModuleDir)) {
        for (const EngineBinary &entry : binaries.entries) {
            const stdfs::path &exe = dedicated ? entry.dedicated : entry.client;
            if (exe.empty() || entry.archName.empty()) continue;
            if (DirHasNativeModuleForArch(companionModuleDir, profile, entry.archName.c_str())) {
                if (out) {
                    out->executable = exe;
                    out->arch = entry.arch;
                    out->archTag = std::string(BinaryArchLabel(entry.arch)) + " GPL";
                }
                return true;
            }
        }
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
    const EngineBinaries &binaries, const std::string &mod, const stdfs::path &companionModuleDir)
{
    return ResolveEngineFor(binaries, profile, installation, mod, false, nullptr, nullptr, companionModuleDir);
}

std::string ProfileUnavailableReasonWithBinaries(const fntech2_game_profile_t *profile,
    const Installation *installation, const EngineBinaries &binaries, const std::string &mod,
    const stdfs::path &companionModuleDir)
{
    std::string reason;
    ResolveEngineFor(binaries, profile, installation, mod, false, nullptr, &reason, companionModuleDir);
    return reason;
}

namespace {

bool IsWindowsReservedSegment(const std::string &seg);

bool IsGameAssetSubdirName(const std::string &name)
{
    const std::string low = fs::Lower(name);
    static const char *const kAssetDirs[] = {
        "maps", "textures", "models", "sound", "sounds", "scripts", "env",
        "gfx", "pics", "players", "progs", "skins", "sprites", "demos",
        "shaders", "music", "video", "menu", "hud", "captions"
    };
    for (const char *d : kAssetDirs) {
        if (low == d) return true;
    }
    return false;
}

std::string SanitizeModFolderName(const std::string &raw)
{
    std::string out;
    out.reserve(raw.size());
    for (unsigned char c : raw) {
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-') {
            out.push_back(char(c));
        } else if (c >= 'A' && c <= 'Z') {
            out.push_back(char(c - 'A' + 'a'));
        } else if (c == ' ' || c == '.') {
            if (!out.empty() && out.back() != '_') out.push_back('_');
        }
    }
    while (!out.empty() && (out.back() == '_' || out.back() == '-')) out.pop_back();
    if (out.size() > 48) out.resize(48);
    while (!out.empty() && (out.back() == '_' || out.back() == '-')) out.pop_back();
    if (out.empty() || out == "." || out == ".." ||
        out == "baseq2" || out == "id1" || out == "rerelease" ||
        IsWindowsReservedSegment(out)) {
        return {};
    }
    return out;
}

bool IsWindowsReservedSegment(const std::string &seg)
{
    // Strip extension (e.g. "NUL.txt" is still reserved on Windows)
    std::size_t dot = seg.find('.');
    const std::string base = fs::Lower(dot == std::string::npos ? seg : seg.substr(0, dot));
    if (base == "con" || base == "prn" || base == "aux" || base == "nul") return true;
    if (base.size() == 4 &&
        (base.rfind("com", 0) == 0 || base.rfind("lpt", 0) == 0) &&
        base[3] >= '1' && base[3] <= '9') {
        return true;
    }
    return false;
}

bool IsSafeRelativeArchivePath(const std::string &entry, std::vector<std::string> &parts)
{
    parts.clear();
    if (entry.empty() || entry.size() > 512) return false;
    if (entry[0] == '/' || entry[0] == '\\') return false;
    if (entry.size() >= 2 && entry[1] == ':') return false;
    for (char c : entry) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (uc < 32 || uc == 127 || c == '<' || c == '>' || c == ':' ||
            c == '"' || c == '|' || c == '?' || c == '*') {
            return false;
        }
    }
    std::size_t start = 0;
    while (start < entry.size()) {
        std::size_t end = entry.find_first_of("/\\", start);
        if (end == std::string::npos) end = entry.size();
        const std::string seg = entry.substr(start, end - start);
        if (!seg.empty()) {
            if (seg == "." || seg == ".." || seg.back() == '.' || seg.back() == ' ' ||
                IsWindowsReservedSegment(seg)) {
                return false;
            }
            parts.push_back(seg);
        }
        start = end + 1;
    }
    return !parts.empty();
}

std::uint16_t ReadLe16(const std::uint8_t *p)
{
    return std::uint16_t(p[0]) | (std::uint16_t(p[1]) << 8);
}

std::uint32_t ReadLe32(const std::uint8_t *p)
{
    return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8) |
           (std::uint32_t(p[2]) << 16) | (std::uint32_t(p[3]) << 24);
}

struct ZipMember {
    std::vector<std::string> parts;
    std::uint16_t method = 0;
    std::uint32_t compSize = 0;
    std::uint32_t uncompSize = 0;
    std::uint32_t localOffset = 0;
    bool isDir = false;
};

bool ExtractSafeZipToModDir(const stdfs::path &zipPath, const stdfs::path &destRoot,
                            const std::string &defaultModName, std::string &outModFolder,
                            std::string *error)
{
    try {
        std::ifstream in(zipPath, std::ios::binary | std::ios::ate);
        if (!in) {
            if (error) *error = "Could not open archive.";
            return false;
        }
        const std::streamoff totalSizeOff = in.tellg();
        if (totalSizeOff < 22 || totalSizeOff > 512LL * 1024LL * 1024LL) {
            if (error) *error = "Archive is empty, damaged, or exceeds 512 MiB limit.";
            return false;
        }
        const std::uint64_t fileSize = static_cast<std::uint64_t>(totalSizeOff);

        // Read only the trailing window (up to 65557 bytes) to locate EOCD without buffering 512 MiB in RAM.
        const std::uint64_t tailSize = std::min<std::uint64_t>(fileSize, 65557u);
        const std::uint64_t tailStart = fileSize - tailSize;
        std::vector<std::uint8_t> tail(static_cast<std::size_t>(tailSize));
        in.seekg(static_cast<std::streamoff>(tailStart), std::ios::beg);
        if (!in.read(reinterpret_cast<char *>(tail.data()), static_cast<std::streamsize>(tailSize))) {
            if (error) *error = "Failed reading archive footer.";
            return false;
        }

        std::size_t eocd = std::string::npos;
        for (std::size_t pos = tail.size() - 22; ; --pos) {
            if (tail[pos] == 0x50 && tail[pos + 1] == 0x4b &&
                tail[pos + 2] == 0x05 && tail[pos + 3] == 0x06) {
                eocd = pos;
                break;
            }
            if (pos == 0) break;
        }
        if (eocd == std::string::npos) {
            if (error) *error = "Archive is not a valid ZIP file.";
            return false;
        }

        const std::uint16_t entryCount = ReadLe16(&tail[eocd + 10]);
        const std::uint32_t cdSize = ReadLe32(&tail[eocd + 12]);
        const std::uint32_t cdOffset = ReadLe32(&tail[eocd + 16]);
        constexpr std::uint32_t kMaxCdBytes = 64u * 1024u * 1024u;
        constexpr std::uint32_t kMaxMemberBytes = 256u * 1024u * 1024u;
        constexpr std::uint64_t kMaxTotalBytes = 1024ULL * 1024ULL * 1024ULL;
        if (entryCount == 0 || entryCount > 16384u ||
            cdSize > kMaxCdBytes ||
            std::uint64_t(cdOffset) > fileSize ||
            std::uint64_t(cdSize) > fileSize - std::uint64_t(cdOffset)) {
            if (error) *error = "Archive central directory is invalid or too large.";
            return false;
        }

        std::vector<std::uint8_t> cd(static_cast<std::size_t>(cdSize));
        in.seekg(static_cast<std::streamoff>(cdOffset), std::ios::beg);
        if (!in.read(reinterpret_cast<char *>(cd.data()), static_cast<std::streamsize>(cdSize))) {
            if (error) *error = "Failed reading archive central directory.";
            return false;
        }

        std::vector<ZipMember> members;
        members.reserve(entryCount);
        std::size_t cursor = 0;
        std::uint64_t totalUncomp = 0;
        std::set<std::string> topDirs;
        bool allUnderSingleTopDir = true;
        for (std::uint16_t i = 0; i < entryCount; ++i) {
            if (cd.size() - cursor < 46u) {
                if (error) *error = "Truncated ZIP central directory entry.";
                return false;
            }
            if (cd[cursor] != 0x50 || cd[cursor + 1] != 0x4b ||
                cd[cursor + 2] != 0x01 || cd[cursor + 3] != 0x02) {
                if (error) *error = "Corrupt ZIP central directory header.";
                return false;
            }
            const std::uint16_t method = ReadLe16(&cd[cursor + 10]);
            const std::uint32_t compSize = ReadLe32(&cd[cursor + 20]);
            const std::uint32_t uncompSize = ReadLe32(&cd[cursor + 24]);
            const std::uint16_t nameLen = ReadLe16(&cd[cursor + 28]);
            const std::uint16_t extraLen = ReadLe16(&cd[cursor + 30]);
            const std::uint16_t commentLen = ReadLe16(&cd[cursor + 32]);
            const std::uint32_t extAttr = ReadLe32(&cd[cursor + 38]);
            const std::uint32_t localOffset = ReadLe32(&cd[cursor + 42]);
            const std::size_t recordSize = 46u + std::size_t(nameLen) + std::size_t(extraLen) + std::size_t(commentLen);
            if (recordSize > cd.size() - cursor) {
                if (error) *error = "Truncated ZIP filename metadata.";
                return false;
            }
            if (((extAttr >> 16) & 0170000u) == 0120000u) {
                if (error) *error = "Refused archive containing symbolic links.";
                return false;
            }
            std::string rawName(reinterpret_cast<const char *>(&cd[cursor + 46]), nameLen);
            cursor += recordSize;

            const bool isDir = !rawName.empty() && (rawName.back() == '/' || rawName.back() == '\\');
            std::vector<std::string> parts;
            if (!IsSafeRelativeArchivePath(rawName, parts)) {
                if (error) *error = "Refused archive with unsafe path traversal entry: " + rawName;
                return false;
            }
            if (!isDir) {
                if (method != 0 && method != 8) {
                    if (error) *error = "Unsupported ZIP compression method in archive.";
                    return false;
                }
                if (method == 0 && compSize != uncompSize) {
                    if (error) *error = "Corrupt stored ZIP member (mismatched compressed/uncompressed sizes).";
                    return false;
                }
                if (compSize > kMaxMemberBytes || uncompSize > kMaxMemberBytes) {
                    if (error) *error = "Archive member exceeds 256 MiB safety cap.";
                    return false;
                }
                const std::uint64_t effectiveSize = (method == 0) ? compSize : uncompSize;
                if (effectiveSize > kMaxTotalBytes - totalUncomp) {
                    if (error) *error = "Archive extracted size exceeds 1 GiB safety cap.";
                    return false;
                }
                totalUncomp += effectiveSize;
            }
            if (parts.size() >= 2) topDirs.insert(parts[0]);
            else if (!isDir) allUnderSingleTopDir = false;
            else topDirs.insert(parts[0]);

            members.push_back({ std::move(parts), method, compSize, uncompSize, localOffset, isDir });
        }

        const bool stripRoot = allUnderSingleTopDir && topDirs.size() == 1 &&
                               !IsGameAssetSubdirName(*topDirs.begin());
        std::string modName = stripRoot ? SanitizeModFolderName(*topDirs.begin()) : defaultModName;
        if (modName.empty()) modName = defaultModName;
        if (modName.empty()) modName = "dropped_mod";

        static unsigned long long stageSeq = 0;
#ifdef _WIN32
        const unsigned long pid = static_cast<unsigned long>(GetCurrentProcessId());
#else
        const unsigned long pid = static_cast<unsigned long>(getpid());
#endif
        const stdfs::path modTarget = destRoot / fs::FromUtf8(modName);
        const stdfs::path stageDir = destRoot / fs::FromUtf8(
            ".staging_" + modName + "_" + std::to_string(pid) + "_" + std::to_string(++stageSeq));

        std::error_code ec;
        stdfs::create_directories(stageDir, ec);
        if (ec) {
            if (error) *error = "Could not create staging folder: " + fs::ToUtf8(stageDir);
            return false;
        }
        auto cleanupStage = [&]() {
            std::error_code rmEc;
            stdfs::remove_all(stageDir, rmEc);
        };

        std::vector<std::uint8_t> inBuf(65536u);
        std::vector<std::uint8_t> outBuf(65536u);
        std::size_t filesWritten = 0;

        for (const ZipMember &m : members) {
            const std::size_t startIdx = stripRoot ? 1u : 0u;
            if (startIdx >= m.parts.size()) continue;
            stdfs::path rel;
            for (std::size_t k = startIdx; k < m.parts.size(); ++k) rel /= fs::FromUtf8(m.parts[k]);
            const stdfs::path outPath = stageDir / rel;
            if (m.isDir) {
                stdfs::create_directories(outPath, ec);
                continue;
            }
            if (std::uint64_t(m.localOffset) > fileSize - 30u) {
                cleanupStage();
                if (error) *error = "Corrupt ZIP local file header.";
                return false;
            }
            std::uint8_t localHdr[30];
            in.seekg(static_cast<std::streamoff>(m.localOffset), std::ios::beg);
            if (!in.read(reinterpret_cast<char *>(localHdr), sizeof(localHdr)) ||
                localHdr[0] != 0x50 || localHdr[1] != 0x4b ||
                localHdr[2] != 0x03 || localHdr[3] != 0x04) {
                cleanupStage();
                if (error) *error = "Corrupt ZIP local file header.";
                return false;
            }
            const std::uint16_t lNameLen = ReadLe16(&localHdr[26]);
            const std::uint16_t lExtraLen = ReadLe16(&localHdr[28]);
            const std::uint64_t dataStart = std::uint64_t(m.localOffset) + 30ULL + std::uint64_t(lNameLen) + std::uint64_t(lExtraLen);
            if (dataStart > fileSize || std::uint64_t(m.compSize) > fileSize - dataStart) {
                cleanupStage();
                if (error) *error = "Truncated ZIP file payload.";
                return false;
            }

            stdfs::create_directories(outPath.parent_path(), ec);
            std::ofstream out(outPath, std::ios::binary | std::ios::trunc);
            if (!out) {
                cleanupStage();
                if (error) *error = "Could not write extracted mod file: " + fs::ToUtf8(outPath);
                return false;
            }

            in.seekg(static_cast<std::streamoff>(dataStart), std::ios::beg);
            if (m.method == 0) {
                std::uint32_t remaining = m.compSize;
                while (remaining > 0) {
                    const std::size_t chunk = std::min<std::size_t>(remaining, inBuf.size());
                    if (!in.read(reinterpret_cast<char *>(inBuf.data()), static_cast<std::streamsize>(chunk))) {
                        out.close();
                        cleanupStage();
                        if (error) *error = "Read error while extracting stored ZIP member.";
                        return false;
                    }
                    out.write(reinterpret_cast<const char *>(inBuf.data()), static_cast<std::streamsize>(chunk));
                    if (!out.good()) {
                        out.close();
                        cleanupStage();
                        if (error) *error = "Write error while extracting mod file.";
                        return false;
                    }
                    remaining -= static_cast<std::uint32_t>(chunk);
                }
            } else {
#if defined(FNTECH2_LAUNCHER_HAS_ZLIB)
                z_stream zs{};
                if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) {
                    out.close();
                    cleanupStage();
                    if (error) *error = "zlib inflate initialization failed.";
                    return false;
                }
                std::uint32_t compRem = m.compSize;
                std::uint64_t produced = 0;
                int zrc = Z_OK;
                bool ok = true;
                while (zrc != Z_STREAM_END) {
                    if (zs.avail_in == 0) {
                        if (compRem == 0) {
                            ok = false;
                            break;
                        }
                        const std::size_t chunk = std::min<std::size_t>(compRem, inBuf.size());
                        if (!in.read(reinterpret_cast<char *>(inBuf.data()), static_cast<std::streamsize>(chunk))) {
                            ok = false;
                            break;
                        }
                        zs.next_in = reinterpret_cast<Bytef *>(inBuf.data());
                        zs.avail_in = static_cast<uInt>(chunk);
                        compRem -= static_cast<std::uint32_t>(chunk);
                    }
                    zs.next_out = reinterpret_cast<Bytef *>(outBuf.data());
                    zs.avail_out = static_cast<uInt>(outBuf.size());
                    zrc = inflate(&zs, Z_NO_FLUSH);
                    if (zrc != Z_OK && zrc != Z_STREAM_END) {
                        ok = false;
                        break;
                    }
                    const std::size_t got = outBuf.size() - zs.avail_out;
                    if (got > 0) {
                        produced += got;
                        if (produced > m.uncompSize) {
                            ok = false;
                            break;
                        }
                        out.write(reinterpret_cast<const char *>(outBuf.data()), static_cast<std::streamsize>(got));
                        if (!out.good()) {
                            ok = false;
                            break;
                        }
                    }
                }
                inflateEnd(&zs);
                if (!ok || zrc != Z_STREAM_END || produced != m.uncompSize) {
                    out.close();
                    cleanupStage();
                    if (error) *error = "Corrupt deflated stream in ZIP archive.";
                    return false;
                }
#else
                out.close();
                cleanupStage();
                if (error) *error = "This launcher build lacks zlib support for deflated ZIP archives.";
                return false;
#endif
            }
            if (!out.good()) {
                out.close();
                cleanupStage();
                if (error) *error = "Write error while extracting mod file.";
                return false;
            }
            ++filesWritten;
        }

        if (filesWritten == 0) {
            cleanupStage();
            if (error) *error = "Archive contained no extractable files.";
            return false;
        }

        // Promote staging directory into final modTarget cleanly.
        if (!stdfs::exists(modTarget, ec)) {
            stdfs::rename(stageDir, modTarget, ec);
            if (ec) {
                cleanupStage();
                if (error) *error = "Could not finalize extracted mod folder: " + fs::ToUtf8(modTarget);
                return false;
            }
        } else {
            const stdfs::path backupDir = destRoot / fs::FromUtf8(
                ".backup_" + modName + "_" + std::to_string(pid) + "_" + std::to_string(stageSeq));
            std::error_code bakEc;
            stdfs::rename(modTarget, backupDir, bakEc);
            if (bakEc) {
                cleanupStage();
                if (error) *error = "Could not replace existing mod folder: " + fs::ToUtf8(modTarget);
                return false;
            }
            stdfs::rename(stageDir, modTarget, ec);
            if (ec) {
                std::error_code restoreEc;
                stdfs::rename(backupDir, modTarget, restoreEc);
                cleanupStage();
                if (error) *error = "Could not finalize extracted mod folder: " + fs::ToUtf8(modTarget);
                return false;
            }
            std::error_code rmBakEc;
            stdfs::remove_all(backupDir, rmBakEc);
        }

        outModFolder = modName;
        return true;
    } catch (const std::bad_alloc &) {
        if (error) *error = "Insufficient memory to extract archive.";
        return false;
    } catch (const std::exception &ex) {
        if (error) *error = std::string("Archive extraction error: ") + ex.what();
        return false;
    }
}

bool DirLooksLikeMod(const stdfs::path &dir)
{
    if (!fs::IsDirectory(dir)) return false;
    try {
        std::error_code ec;
        stdfs::directory_iterator it(dir, stdfs::directory_options::skip_permission_denied, ec);
        const stdfs::directory_iterator end;
        for (unsigned seen = 0; !ec && it != end && seen < 1024; it.increment(ec), ++seen) {
            const stdfs::path &p = it->path();
            const std::string leaf = fs::Lower(fs::ToUtf8(p.filename()));
            if (HasExtension(p, ".pak") || HasExtension(p, ".pk3") || HasExtension(p, ".pkz") ||
                HasExtension(p, ".dll") || HasExtension(p, ".so") || HasExtension(p, ".dylib") ||
                leaf == "progs.dat" || leaf == "qwprogs.dat" || leaf == "hwprogs.dat" ||
                leaf == "mapdb.json" || (leaf == "maps" && fs::IsDirectory(p))) {
                return true;
            }
        }
    } catch (const std::exception &) {
    }
    return false;
}

} // namespace

stdfs::path DefaultUserModsHomeDir(const stdfs::path &preferenceFolder, const fntech2_game_profile_t *profile)
{
    const char *key = (profile && profile->key) ? profile->key : "q2";
    if (!preferenceFolder.empty()) {
        return preferenceFolder / "profiles" / key;
    }
    return stdfs::path("profiles") / key;
}

stdfs::path IsolatedCompanionHomeDir(const stdfs::path &userHomeDir, const fntech2_game_profile_t *profile,
                                     const std::string &mod)
{
    const char *key = (profile && profile->key) ? profile->key : "q2";
    std::string slot = std::string("companion-") + key;
    const std::string cleanMod = SanitizeModFolderName(mod);
    if (!cleanMod.empty()) slot += "-" + cleanMod;
    return userHomeDir.empty() ? stdfs::path(slot) : (userHomeDir / slot);
}

bool IsDroppableModPayload(const stdfs::path &dropped)
{
    if (dropped.empty()) return false;
    if (fs::IsRegularFile(dropped)) {
        return HasExtension(dropped, ".zip") || HasExtension(dropped, ".pk3") || HasExtension(dropped, ".pkz");
    }
    if (fs::IsDirectory(dropped)) {
        if (MightHoldGame(dropped)) return false;
        return DirLooksLikeMod(dropped);
    }
    return false;
}

bool InstallDroppedMod(const stdfs::path &dropped, const fntech2_game_profile_t *profile,
                       const stdfs::path &userHomeDir, std::string *outModFolder,
                       std::string *statusOrError)
{
    if (dropped.empty() || !profile || userHomeDir.empty()) {
        if (statusOrError) *statusOrError = "Missing drop source, game profile, or isolated user folder.";
        return false;
    }
    if (!profile->supports_mods) {
        if (statusOrError) *statusOrError = std::string(profile->title ? profile->title : "This game") + " does not use external mod folders.";
        return false;
    }

    std::error_code ec;
    stdfs::create_directories(userHomeDir, ec);
    if (ec) {
        if (statusOrError) *statusOrError = "Could not create isolated user home folder.";
        return false;
    }

    if (fs::IsRegularFile(dropped)) {
        const std::string stem = SanitizeModFolderName(fs::ToUtf8(dropped.stem()));
        const std::string modName = stem.empty() ? "dropped_mod" : stem;
        if (HasExtension(dropped, ".pk3") || HasExtension(dropped, ".pkz")) {
            const stdfs::path destDir = userHomeDir / fs::FromUtf8(modName);
            stdfs::create_directories(destDir, ec);
            if (ec) {
                if (statusOrError) *statusOrError = "Could not create mod folder in user directory.";
                return false;
            }
            const stdfs::path destFile = destDir / dropped.filename();
            stdfs::copy_file(dropped, destFile, stdfs::copy_options::overwrite_existing, ec);
            if (ec) {
                if (statusOrError) *statusOrError = "Could not copy mod archive into user folder.";
                return false;
            }
            if (outModFolder) *outModFolder = modName;
            if (statusOrError) *statusOrError = "Installed mod '" + modName + "' into isolated user folder.";
            return true;
        }
        if (HasExtension(dropped, ".zip")) {
            std::string installedMod;
            std::string err;
            if (!ExtractSafeZipToModDir(dropped, userHomeDir, modName, installedMod, &err)) {
                if (statusOrError) *statusOrError = err;
                return false;
            }
            if (outModFolder) *outModFolder = installedMod;
            if (statusOrError) *statusOrError = "Extracted mod '" + installedMod + "' into isolated user folder.";
            return true;
        }
        if (statusOrError) *statusOrError = "Unsupported file type. Drop a .zip, .pk3, .pkz, or mod folder.";
        return false;
    }

    if (fs::IsDirectory(dropped)) {
        if (!DirLooksLikeMod(dropped)) {
            if (statusOrError) *statusOrError = "Dropped folder does not contain recognizable mod files (.pak, .pk3, maps/, progs.dat, or game library).";
            return false;
        }
        const std::string modName = SanitizeModFolderName(fs::ToUtf8(dropped.filename()));
        if (modName.empty()) {
            if (statusOrError) *statusOrError = "Dropped folder name cannot be used as a mod directory.";
            return false;
        }
        const stdfs::path destDir = userHomeDir / fs::FromUtf8(modName);
        const stdfs::path canonSrc = fs::Canonical(dropped);
        const stdfs::path canonHome = fs::Canonical(userHomeDir);
        const stdfs::path canonDest = canonHome.empty() ? destDir : (canonHome / fs::FromUtf8(modName));
        if (!canonSrc.empty()) {
            const std::string srcKey = fs::IdentityKey(canonSrc);
            const std::string dstKey = fs::IdentityKey(canonDest);
            auto isSameOrParent = [](const std::string &a, const std::string &b) {
                if (a.empty() || b.size() < a.size()) return false;
                if (b.compare(0, a.size(), a) != 0) return false;
                return b.size() == a.size() || b[a.size()] == '/' || b[a.size()] == '\\';
            };
            if (isSameOrParent(srcKey, dstKey) || isSameOrParent(dstKey, srcKey)) {
                if (statusOrError) *statusOrError = "Dropped mod folder overlaps the destination user mod directory.";
                return false;
            }
        }
        stdfs::create_directories(destDir, ec);
        if (ec) {
            if (statusOrError) *statusOrError = "Could not create isolated mod folder.";
            return false;
        }
        std::size_t copied = 0;
        try {
            stdfs::recursive_directory_iterator it(dropped, stdfs::directory_options::skip_permission_denied, ec);
            const stdfs::recursive_directory_iterator end;
            for (unsigned seen = 0; !ec && it != end && seen < 16384; it.increment(ec), ++seen) {
                std::error_code statusEc;
                const stdfs::file_status st = it->symlink_status(statusEc);
                if (statusEc || stdfs::is_symlink(st)) continue;
                const stdfs::path rel = stdfs::relative(it->path(), dropped, statusEc);
                if (statusEc || rel.empty()) continue;
                const stdfs::path target = destDir / rel;
                if (stdfs::is_directory(st)) {
                    stdfs::create_directories(target, statusEc);
                } else if (stdfs::is_regular_file(st)) {
                    stdfs::create_directories(target.parent_path(), statusEc);
                    stdfs::copy_file(it->path(), target, stdfs::copy_options::overwrite_existing, statusEc);
                    if (!statusEc) ++copied;
                }
            }
        } catch (const std::exception &) {
        }
        if (copied == 0) {
            if (statusOrError) *statusOrError = "No regular mod files could be copied from dropped folder.";
            return false;
        }
        if (outModFolder) *outModFolder = modName;
        if (statusOrError) *statusOrError = "Installed mod folder '" + modName + "' into isolated user folder.";
        return true;
    }

    if (statusOrError) *statusOrError = "Dropped path does not exist.";
    return false;
}

std::vector<CompanionGplModule> DiscoverCompanionGplModules(
    const fntech2_game_profile_t *profile,
    const std::vector<stdfs::path> &extraDirs,
    const stdfs::path &launcherDir)
{
    std::vector<CompanionGplModule> out;
    if (!profile) return out;
    if (profile->module_abi == FNTECH2_MODULE_ABI_QUAKEC ||
        profile->module_abi == FNTECH2_MODULE_ABI_QUAKEC_QW ||
        profile->module_abi == FNTECH2_MODULE_ABI_HEXENC ||
        profile->module_abi == FNTECH2_MODULE_ABI_HEXENC_HW ||
        profile->module_abi == FNTECH2_MODULE_ABI_DAIKATANA ||
        profile->module_abi == FNTECH2_MODULE_ABI_ANACHRONOX ||
        profile->module_abi == FNTECH2_MODULE_ABI_SOF) {
        return out;
    }

    std::vector<std::pair<stdfs::path, std::string>> roots;
    for (const stdfs::path &d : extraDirs) {
        if (!d.empty()) roots.push_back({ d, "User folder" });
    }
    if (const std::string envDir = fs::Environment("FNTECH2_GAMELIB_DIR"); !envDir.empty()) {
#ifdef _WIN32
        const char sep = ';';
#else
        const char sep = ':';
#endif
        std::size_t start = 0;
        while (start < envDir.size()) {
            std::size_t end = envDir.find(sep, start);
            if (end == std::string::npos) end = envDir.size();
            if (end > start) {
                roots.push_back({ fs::FromUtf8(envDir.substr(start, end - start)), "FNTECH2_GAMELIB_DIR" });
            }
            start = end + 1;
        }
    }
    if (!launcherDir.empty()) {
        roots.push_back({ launcherDir / "modules", "Launcher modules/" });
        if (profile->base_game) {
            roots.push_back({ launcherDir / "modules" / profile->base_game, "Launcher modules/" });
        }
#ifdef __APPLE__
        roots.push_back({ launcherDir.parent_path() / "Frameworks", "App Bundle Frameworks" });
        roots.push_back({ launcherDir.parent_path() / "PlugIns", "App Bundle PlugIns" });
        roots.push_back({ launcherDir.parent_path() / "Resources" / "modules", "App Bundle Resources" });
#endif
    }
#ifdef _WIN32
    if (const std::string localApp = fs::Environment("LOCALAPPDATA"); !localApp.empty()) {
        const stdfs::path base = fs::FromUtf8(localApp) / "fnTech2" / "modules";
        roots.push_back({ base, "User AppData modules" });
        if (profile->base_game) roots.push_back({ base / profile->base_game, "User AppData modules" });
    }
#else
    if (const std::string xdgData = fs::Environment("XDG_DATA_HOME"); !xdgData.empty()) {
        const stdfs::path base = fs::FromUtf8(xdgData) / "fntech2" / "modules";
        roots.push_back({ base, "XDG local modules" });
        if (profile->base_game) roots.push_back({ base / profile->base_game, "XDG local modules" });
    }
    if (const std::string home = fs::Environment("HOME"); !home.empty()) {
#ifdef __APPLE__
        const stdfs::path macBase = fs::FromUtf8(home) / "Library" / "Application Support" / "fnTech2" / "modules";
        roots.push_back({ macBase, "Application Support modules" });
        if (profile->base_game) roots.push_back({ macBase / profile->base_game, "Application Support modules" });
#endif
        const stdfs::path base = fs::FromUtf8(home) / ".local" / "share" / "fntech2" / "modules";
        roots.push_back({ base, "User local modules" });
        if (profile->base_game) roots.push_back({ base / profile->base_game, "User local modules" });
    }
#ifdef __APPLE__
    roots.push_back({ "/opt/homebrew/lib/fntech2", "Homebrew fnTech2" });
    roots.push_back({ "/usr/local/lib/fntech2", "System fnTech2" });
    if (profile->module_abi == FNTECH2_MODULE_ABI_CLASSIC_V3) {
        roots.push_back({ "/opt/homebrew/lib/yamagi-quake2", "Homebrew Yamagi GPL" });
        roots.push_back({ "/usr/local/lib/yamagi-quake2", "System Yamagi GPL" });
    }
#else
    roots.push_back({ "/app/lib/fntech2", "Flatpak fnTech2" });
    roots.push_back({ "/usr/local/lib/fntech2", "System fnTech2" });
    roots.push_back({ "/usr/lib/fntech2", "System fnTech2" });
    roots.push_back({ "/usr/lib64/fntech2", "System fnTech2" });
    roots.push_back({ "/usr/lib/x86_64-linux-gnu/fntech2", "System fnTech2" });
    roots.push_back({ "/usr/lib/aarch64-linux-gnu/fntech2", "System fnTech2" });
    if (profile->module_abi == FNTECH2_MODULE_ABI_CLASSIC_V3) {
        roots.push_back({ "/app/lib/yamagi-quake2", "Flatpak Yamagi GPL" });
        roots.push_back({ "/usr/lib/x86_64-linux-gnu/yamagi-quake2", "System Yamagi GPL" });
        roots.push_back({ "/usr/lib/aarch64-linux-gnu/yamagi-quake2", "System Yamagi GPL" });
        roots.push_back({ "/usr/lib/yamagi-quake2", "System Yamagi GPL" });
        roots.push_back({ "/usr/lib64/yamagi-quake2", "System Yamagi GPL" });
        roots.push_back({ "/usr/local/lib/yamagi-quake2", "System Yamagi GPL" });
    }
#endif
#endif

    std::set<std::string> seen;
    auto inspectDir = [&](const stdfs::path &dir, const std::string &source) {
        if (dir.empty() || !fs::IsDirectory(dir)) return;
        std::error_code ec;
        stdfs::directory_iterator it(dir, stdfs::directory_options::skip_permission_denied, ec);
        const stdfs::directory_iterator end;
        for (unsigned n = 0; !ec && it != end && n < 256; it.increment(ec), ++n) {
            std::error_code fileEc;
            if (!it->is_regular_file(fileEc) || fileEc) continue;
            const stdfs::path file = it->path();
            const std::string ext = fs::Lower(fs::ToUtf8(file.extension()));
            if (ext != kHostExtension) continue;
            const std::string leaf = fs::Lower(fs::ToUtf8(file.filename()));
            if (leaf.find("game") == std::string::npos) continue;
            const std::string utf8 = fs::ToUtf8(file);
            fntech2_binary_arch_t arch = Com_ProbeBinaryArchitecture(utf8.c_str());
            if (arch == FNTECH2_ARCH_UNKNOWN) continue;
            const std::string key = fs::IdentityKey(file);
            if (seen.count(key)) continue;
            seen.insert(key);
            CompanionGplModule mod;
            mod.libraryPath = file;
            mod.searchDir = dir;
            mod.arch = arch;
            mod.archTag = BinaryArchLabel(arch);
            mod.source = source;
            mod.label = fs::ToUtf8(file.filename()) + " (" + mod.archTag + " · " + source + ")";
            out.push_back(std::move(mod));
        }
    };

    for (const auto &[root, src] : roots) {
        inspectDir(root, src);
        if (profile->base_game) {
            inspectDir(root / profile->base_game, src);
        }
    }
    return out;
}

} // namespace fntech2::launcher
