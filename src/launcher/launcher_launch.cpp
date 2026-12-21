/*
===========================================================================
Copyright (C) 2026 fnTech3 contributors
Copyright (C) 2026 fnTech2 contributors

Adapted from fnTech3 (https://github.com/themuffinator/fnTech3).
This file is part of fnTech2 and is distributed under the terms of the GNU
General Public License, version 2 or (at your option) any later version.
===========================================================================
*/
#include "launcher_launch.hpp"

#include "launcher_fs.hpp"

#include <cerrno>
#include <cstring>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <csignal>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/syscall.h>
#if defined(__has_include)
#if __has_include(<linux/close_range.h>)
#include <linux/close_range.h>
#endif
#endif
#ifndef CLOSE_RANGE_CLOEXEC
#define CLOSE_RANGE_CLOEXEC (1U << 2)
#endif
#endif
#endif
#ifndef FNTECH2_LAUNCHER_CLIENT_NAME
#define FNTECH2_LAUNCHER_CLIENT_NAME "fntech2"
#endif
#ifndef FNTECH2_LAUNCHER_SERVER_NAME
#define FNTECH2_LAUNCHER_SERVER_NAME "fntech2.ded"
#endif

namespace fntech2::launcher {

namespace stdfs = std::filesystem;

namespace {

bool Fail(std::string *error, const std::string &message)
{
    if (error) *error = message;
    return false;
}

bool NeedsQuotes(const std::string &argument)
{
    if (argument.empty()) return true;
    for (std::size_t i = 0; i < argument.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(argument[i]);
        if (c <= ' ' || c == ';' || (c == '+' && i != 0)) return true;
    }
    return false;
}

bool HasControl(const std::string &text)
{
    for (const char ch : text) {
        const unsigned char c = static_cast<unsigned char>(ch);
        if (c < 32 || c == 127) return true;
    }
    return false;
}

bool IsSafeMapName(const std::string &map)
{
    if (map.empty() || map.size() > 128) return false;
    if (map[0] == '+' || map[0] == '-' || map[0] == '/' || map[0] == '.') return false;
    if (map.find("..") != std::string::npos || map.find("//") != std::string::npos ||
        map.find("/*") != std::string::npos) {
        return false;
    }
    for (unsigned char c : map) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '/' || c == '-';
        if (!ok) return false;
    }
    return true;
}

bool IsEarlySetCommand(const std::string &token)
{
    return fs::EqualsNoCase(token, "+set") || fs::EqualsNoCase(token, "+seta") ||
           fs::EqualsNoCase(token, "+sets") || fs::EqualsNoCase(token, "+setu");
}

std::string ProtectComment(const std::string &token)
{
    if (token.find("//") == std::string::npos && token.find("/*") == std::string::npos) return token;
    return "\"" + token + "\"";
}

#ifdef _WIN32
std::wstring Widen(const std::string &utf8)
{
    if (utf8.empty()) return {};
    const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), int(utf8.size()), nullptr, 0);
    if (length <= 0) return {};
    std::wstring wide(std::size_t(length), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), int(utf8.size()), wide.data(), length);
    return wide;
}

std::string SystemMessage(DWORD code)
{
    wchar_t *buffer = nullptr;
    const DWORD length = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
        FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, code, 0, reinterpret_cast<wchar_t *>(&buffer), 0, nullptr);
    std::wstring message = length && buffer ? std::wstring(buffer, length) : std::wstring();
    if (buffer) LocalFree(buffer);
    while (!message.empty() && (message.back() == L'\n' || message.back() == L'\r' || message.back() == L'.')) {
        message.pop_back();
    }
    std::string text = fs::ToUtf8(stdfs::path(message));
    return text.empty() ? "system error " + std::to_string(code) : text;
}
#endif

} // namespace

bool SplitArguments(const std::string &text, std::vector<std::string> &tokens, std::string *error)
{
    tokens.clear();
    std::size_t pos = 0;
    while (pos < text.size()) {
        const unsigned char c = static_cast<unsigned char>(text[pos]);
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            ++pos;
            continue;
        }
        if (c < 32 || c == 127) return Fail(error, "The extra command line contains a control character.");
        std::string token;
        if (c == '"') {
            const std::size_t close = text.find('"', pos + 1);
            if (close == std::string::npos) {
                tokens.clear();
                return Fail(error, "The extra command line has a quote that is never closed.");
            }
            token = text.substr(pos + 1, close - pos - 1);
            if (HasControl(token)) {
                tokens.clear();
                return Fail(error, "The extra command line contains a control character.");
            }
            pos = close + 1;
        } else {
            while (pos < text.size()) {
                const unsigned char ch = static_cast<unsigned char>(text[pos]);
                if (ch <= ' ' || ch == '"') break;
                if (ch == 127) {
                    tokens.clear();
                    return Fail(error, "The extra command line contains a control character.");
                }
                token += char(ch);
                ++pos;
            }
        }
        tokens.push_back(std::move(token));
    }
    if (error) error->clear();
    return true;
}

bool BuildArguments(const LaunchRequest &request, std::vector<std::string> &arguments, std::string *error)
{
    arguments.clear();
    if (!request.profile || !request.profile->key) return Fail(error, "No game profile was chosen.");
    if (request.basePath.empty()) return Fail(error, "The installation has no folder.");
    if (HasControl(request.basePath) || request.basePath.find('"') != std::string::npos) {
        return Fail(error, "The installation's folder name contains a quote or a control character, "
            "which the engine's command line cannot carry. Move or rename the folder.");
    }
    std::string basePath = request.basePath;
    while (basePath.size() > 1 && (basePath.back() == '/' || basePath.back() == '\\') &&
           !(basePath.size() == 3 && basePath[1] == ':')) {
        basePath.pop_back();
    }
    arguments = { "+set", "com_gameProfile", request.profile->key, "+set", "basedir", basePath };
    if (!request.homePath.empty()) {
        if (HasControl(request.homePath) || request.homePath.find('"') != std::string::npos) {
            arguments.clear();
            return Fail(error, "The isolated user data folder contains a quote or control character.");
        }
        std::string homePath = request.homePath;
        while (homePath.size() > 1 && (homePath.back() == '/' || homePath.back() == '\\') &&
               !(homePath.size() == 3 && homePath[1] == ':')) {
            homePath.pop_back();
        }
        arguments.insert(arguments.end(), { "+set", "homedir", homePath });
    }
    if (!request.gameLibPath.empty()) {
        if (HasControl(request.gameLibPath) || request.gameLibPath.find('"') != std::string::npos) {
            arguments.clear();
            return Fail(error, "The companion GPL module folder contains a quote or control character.");
        }
        std::string libPath = request.gameLibPath;
        while (libPath.size() > 1 && (libPath.back() == '/' || libPath.back() == '\\') &&
               !(libPath.size() == 3 && libPath[1] == ':')) {
            libPath.pop_back();
        }
        arguments.insert(arguments.end(), { "+set", "sys_gamelibpath", libPath });
    }
    if (!request.mod.empty() && request.profile->supports_mods) {
        if (HasControl(request.mod) || request.mod.find_first_of("\"/\\:") != std::string::npos ||
            request.mod == "." || request.mod == "..") {
            arguments.clear();
            return Fail(error, "The mod folder's name is not one the engine accepts.");
        }
        arguments.insert(arguments.end(), { "+set", "game", request.mod });
    }
    if (request.skill >= 0) {
        if (request.skill > 3) {
            arguments.clear();
            return Fail(error, "The chosen skill level is out of range (expected 0 to 3).");
        }
        arguments.insert(arguments.end(), { "+set", "skill", std::to_string(request.skill) });
    }
    if (request.displayIndex < -1 || request.displayIndex > 15) {
        arguments.clear();
        return Fail(error, "The chosen monitor index is out of range (expected 0 to 15).");
    }
    if (request.displayIndex >= 0) {
        arguments.insert(arguments.end(), { "+set", "vid_display", std::to_string(request.displayIndex) });
    }
    if (request.displayMode < -1 || request.displayMode > 2) {
        arguments.clear();
        return Fail(error, "The chosen display mode is out of range (expected Windowed, Borderless, or Exclusive).");
    }
    if (request.displayMode >= 0) {
        arguments.insert(arguments.end(), { "+set", "vid_fullscreen", std::to_string(request.displayMode) });
    }
    if (request.noborder < -1 || request.noborder > 1) {
        arguments.clear();
        return Fail(error, "The chosen window frame option is out of range (expected 0 or 1).");
    }
    if (request.noborder >= 0 && request.displayMode <= 0) {
        arguments.insert(arguments.end(), { "+set", "r_noborder", std::to_string(request.noborder) });
    }
    if (!request.renderer.empty()) {
        if (!IsValidRendererOverride(request.renderer)) {
            arguments.clear();
            return Fail(error, "The chosen renderer override is not supported (expected OpenGL or Vulkan).");
        }
        arguments.insert(arguments.end(), { "+set", "r_renderer", request.renderer });
    }
    if (!request.resolution.empty()) {
        if (!IsValidDisplayResolution(request.resolution)) {
            arguments.clear();
            return Fail(error, "The chosen window resolution is invalid (expected WxH between 320x240 and 16384x16384).");
        }
        if (request.displayMode <= 0) {
            arguments.insert(arguments.end(), { "+set", "vid_geometry", request.resolution });
        }
    }
    if (request.centerWindow < -1 || request.centerWindow > 1) {
        arguments.clear();
        return Fail(error, "The chosen window centering option is out of range (expected 0 or 1).");
    }
    if (request.centerWindow >= 0 && request.displayMode <= 0) {
        arguments.insert(arguments.end(), { "+set", "r_centerWindow", std::to_string(request.centerWindow) });
    }
    if (request.hdr < -1 || request.hdr > 2) {
        arguments.clear();
        return Fail(error, "The chosen HDR display option is out of range (expected 0 to 2).");
    }
    if (request.hdr >= 0) {
        arguments.insert(arguments.end(), { "+set", "r_hdrDisplay", std::to_string(request.hdr) });
    }
    if (!request.map.empty()) {
        if (!IsSafeMapName(request.map)) {
            arguments.clear();
            return Fail(error, "The map name is not one the engine accepts.");
        }
        arguments.insert(arguments.end(), { "+map", request.map });
    }
    std::vector<std::string> extra;
    if (!SplitArguments(request.arguments, extra, error)) {
        arguments.clear();
        return false;
    }
    for (std::size_t i = 0; i < extra.size(); ++i) {
        // Com_AddEarlyCommands reads +set/+seta/+sets/+setu values verbatim from argv[],
        // so wrapping URL values in quotes would corrupt them on POSIX; only protect late commands.
        const bool isSetValue = (i >= 2 && IsEarlySetCommand(extra[i - 2]));
        arguments.push_back(isSetValue ? extra[i] : ProtectComment(extra[i]));
    }
    int commands = 0;
    for (const std::string &argument : arguments) {
        if (!argument.empty() && argument[0] == '+') ++commands;
    }
    if (commands > kMaxStartupCommands) {
        arguments.clear();
        return Fail(error, "The command line has more than 32 startup commands. Put the extra settings in a "
            "config file and run it with +exec instead.");
    }
    if (JoinCommandLine(arguments).size() > kMaxCommandLineBytes) {
        arguments.clear();
        return Fail(error, "The command line is longer than the engine accepts. Shorten the extra command "
            "line, or move the installation to a shorter folder path.");
    }
    if (error) error->clear();
    return true;
}

std::string JoinCommandLine(const std::vector<std::string> &arguments)
{
    std::string line;
    for (const std::string &argument : arguments) {
        if (!line.empty()) line += ' ';
        const bool hasQuote = argument.find('"') != std::string::npos;
        const bool quote = NeedsQuotes(argument) || hasQuote;
        if (!quote) {
            line += argument;
            continue;
        }
        line += '"';
        std::size_t backslashes = 0;
        for (const char ch : argument) {
            if (ch == '\\') {
                ++backslashes;
            } else if (ch == '"') {
                line.append(backslashes * 2 + 1, '\\');
                line += '"';
                backslashes = 0;
            } else {
                if (backslashes) {
                    line.append(backslashes, '\\');
                    backslashes = 0;
                }
                line += ch;
            }
        }
        if (backslashes) line.append(backslashes * 2, '\\');
        line += '"';
    }
    return line;
}

std::string DisplayCommand(const stdfs::path &engine, const std::vector<std::string> &arguments)
{
#ifdef _WIN32
    std::string command = "\"" + fs::ToUtf8(engine) + "\"";
    const std::string line = JoinCommandLine(arguments);
    if (!line.empty()) command += " " + line;
    return command;
#else
    auto shellQuote = [](const std::string &text) {
        bool plain = !text.empty();
        for (const char c : text) {
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                  std::strchr("+-_./:=@%,", c))) {
                plain = false;
                break;
            }
        }
        if (plain) return text;
        std::string quoted = "'";
        for (const char c : text) {
            if (c == '\'') quoted += "'\\''";
            else quoted += c;
        }
        return quoted + "'";
    };
    std::string command = shellQuote(fs::ToUtf8(engine));
    for (const std::string &argument : arguments) command += " " + shellQuote(argument);
    return command;
#endif
}

stdfs::path DefaultEnginePath(const stdfs::path &launcherDirectory, bool dedicated)
{
    std::string name = dedicated ? FNTECH2_LAUNCHER_SERVER_NAME : FNTECH2_LAUNCHER_CLIENT_NAME;
#ifdef _WIN32
    name += ".exe";
#endif
    return launcherDirectory / fs::FromUtf8(name);
}

const char *BinaryArchLabel(fntech2_binary_arch_t arch)
{
    switch (arch) {
    case FNTECH2_ARCH_X64: return "x64";
    case FNTECH2_ARCH_X86: return "x86";
    case FNTECH2_ARCH_ARM64: return "arm64";
    default: return "native";
    }
}

const char *BinaryArchEngineName(fntech2_binary_arch_t arch)
{
    switch (arch) {
    case FNTECH2_ARCH_X64: return "x86_64";
    case FNTECH2_ARCH_X86:
#ifdef _WIN32
        return "x86";
#else
        return "i386";
#endif
    case FNTECH2_ARCH_ARM64: return "arm64";
    default: return "";
    }
}

const char *SkillDisplayName(int skill)
{
    switch (skill) {
    case 0: return "Easy";
    case 1: return "Medium";
    case 2: return "Hard";
    case 3: return "Nightmare";
    default: return "Default";
    }
}

const char *DisplayModeName(int mode)
{
    switch (mode) {
    case 0: return "Windowed";
    case 1: return "Borderless Fullscreen";
    case 2: return "Exclusive Fullscreen";
    default: return "Engine default";
    }
}

const char *DisplayBorderName(int noborder)
{
    switch (noborder) {
    case 0: return "Standard frame";
    case 1: return "Borderless window";
    default: return "Engine default";
    }
}

const char *DisplayRendererName(const std::string &renderer)
{
    if (renderer == "opengl") return "OpenGL";
    if (renderer == "vulkan") return "Vulkan";
    return "Engine default";
}

const char *DisplayCenterName(int centerWindow)
{
    switch (centerWindow) {
    case 0: return "Remember position";
    case 1: return "Center on screen";
    default: return "Engine default";
    }
}

const char *DisplayHdrName(int hdr)
{
    switch (hdr) {
    case 0: return "Off (SDR)";
    case 1: return "Force HDR";
    case 2: return "Auto (OS HDR)";
    default: return "Engine default";
    }
}

bool IsValidRendererOverride(const std::string &renderer)
{
    return renderer == "opengl" || renderer == "vulkan";
}

bool IsValidDisplayResolution(const std::string &resolution)
{
    if (resolution.size() < 7 || resolution.size() > 11) return false;
    const std::size_t sep = resolution.find('x');
    if (sep == std::string::npos || sep == 0 || sep + 1 >= resolution.size()) return false;
    if (resolution.find('x', sep + 1) != std::string::npos) return false;
    int w = 0, h = 0;
    for (std::size_t i = 0; i < sep; ++i) {
        const char c = resolution[i];
        if (c < '0' || c > '9') return false;
        w = w * 10 + (c - '0');
        if (w > 16384) return false;
    }
    for (std::size_t i = sep + 1; i < resolution.size(); ++i) {
        const char c = resolution[i];
        if (c < '0' || c > '9') return false;
        h = h * 10 + (c - '0');
        if (h > 16384) return false;
    }
    return w >= 320 && w <= 16384 && h >= 240 && h <= 16384;
}

bool EngineBinaries::HasClient() const
{
    for (const EngineBinary &entry : entries) {
        if (!entry.client.empty()) return true;
    }
    return false;
}

bool EngineBinaries::HasDedicated() const
{
    for (const EngineBinary &entry : entries) {
        if (!entry.dedicated.empty()) return true;
    }
    return false;
}

const EngineBinary *EngineBinaries::PrimaryClient() const
{
    for (const EngineBinary &entry : entries) {
        if (!entry.client.empty()) return &entry;
    }
    return nullptr;
}

const EngineBinary *EngineBinaries::FindForArch(fntech2_binary_arch_t arch, bool dedicated) const
{
    for (const EngineBinary &entry : entries) {
        if (entry.arch != arch) continue;
        if (dedicated ? !entry.dedicated.empty() : !entry.client.empty()) return &entry;
    }
    return nullptr;
}

namespace {

fntech2_binary_arch_t HostCompiledArch()
{
#if defined(_M_AMD64) || defined(__x86_64__) || defined(__amd64__)
    return FNTECH2_ARCH_X64;
#elif defined(_M_IX86) || defined(__i386__)
    return FNTECH2_ARCH_X86;
#elif defined(_M_ARM64) || defined(__aarch64__)
    return FNTECH2_ARCH_ARM64;
#else
    return FNTECH2_ARCH_UNKNOWN;
#endif
}

fntech2_binary_arch_t ProbeOrHintArch(const stdfs::path &binaryPath, fntech2_binary_arch_t hint)
{
    const std::string utf8 = fs::ToUtf8(binaryPath);
    if (!utf8.empty()) {
        const fntech2_binary_arch_t probed = Com_ProbeBinaryArchitecture(utf8.c_str());
        if (probed != FNTECH2_ARCH_UNKNOWN) return probed;
    }
    return hint != FNTECH2_ARCH_UNKNOWN ? hint : HostCompiledArch();
}

void RegisterCandidatePair(EngineBinaries &out, const stdfs::path &clientPath, const stdfs::path &dedicatedPath,
    fntech2_binary_arch_t hintArch)
{
    const bool hasClient = !clientPath.empty() && fs::IsRegularFile(clientPath);
    const bool hasDed = !dedicatedPath.empty() && fs::IsRegularFile(dedicatedPath);
    if (!hasClient && !hasDed) return;

    const fntech2_binary_arch_t arch = hasClient
        ? ProbeOrHintArch(clientPath, hintArch)
        : ProbeOrHintArch(dedicatedPath, hintArch);

    for (EngineBinary &existing : out.entries) {
        if (existing.arch == arch) {
            if (existing.client.empty() && hasClient) existing.client = clientPath;
            if (existing.dedicated.empty() && hasDed) existing.dedicated = dedicatedPath;
            return;
        }
    }

    EngineBinary entry;
    if (hasClient) entry.client = clientPath;
    if (hasDed) entry.dedicated = dedicatedPath;
    entry.arch = arch;
    entry.archName = BinaryArchEngineName(arch);
    out.entries.push_back(std::move(entry));
}

} // namespace

EngineBinaries DiscoverEngineBinaries(const stdfs::path &launcherDirectory, const stdfs::path &overrideEnginePath)
{
    EngineBinaries result;
    const std::string ext =
#ifdef _WIN32
        ".exe";
#else
        "";
#endif

    // 1. Explicit user override (always highest priority for its architecture).
    if (!overrideEnginePath.empty()) {
        const stdfs::path dedPath = DefaultEnginePath(overrideEnginePath.parent_path(), true);
        RegisterCandidatePair(result, overrideEnginePath, dedPath, FNTECH2_ARCH_UNKNOWN);
    }

    if (!launcherDirectory.empty()) {
        // 2. Standard companion executable beside the launcher.
        RegisterCandidatePair(result,
            DefaultEnginePath(launcherDirectory, false),
            DefaultEnginePath(launcherDirectory, true),
            FNTECH2_ARCH_UNKNOWN);

        // 3. Architecture-suffixed executables beside the launcher.
        struct SuffixCandidate {
            const char *suffix;
            fntech2_binary_arch_t arch;
        };
        static const SuffixCandidate kSuffixes[] = {
            { "-x64",   FNTECH2_ARCH_X64 },
            { "-x86_64", FNTECH2_ARCH_X64 },
            { "-x86",   FNTECH2_ARCH_X86 },
            { "-win64", FNTECH2_ARCH_X64 },
            { "-win32", FNTECH2_ARCH_X86 },
            { "-arm64", FNTECH2_ARCH_ARM64 },
        };
        for (const SuffixCandidate &cand : kSuffixes) {
            RegisterCandidatePair(result,
                launcherDirectory / fs::FromUtf8(std::string(FNTECH2_LAUNCHER_CLIENT_NAME) + cand.suffix + ext),
                launcherDirectory / fs::FromUtf8(std::string(FNTECH2_LAUNCHER_SERVER_NAME) + cand.suffix + ext),
                cand.arch);
        }

        // 4. Unified multi-arch bundle subdirectories (win64/win32, bin/win64, etc.).
        struct DirCandidate {
            const char *subpath;
            fntech2_binary_arch_t arch;
        };
        static const DirCandidate kDirs[] = {
            { "win64",     FNTECH2_ARCH_X64 },
            { "win32",     FNTECH2_ARCH_X86 },
            { "x64",       FNTECH2_ARCH_X64 },
            { "x86",       FNTECH2_ARCH_X86 },
            { "arm64",     FNTECH2_ARCH_ARM64 },
            { "bin/win64", FNTECH2_ARCH_X64 },
            { "bin/win32", FNTECH2_ARCH_X86 },
            { "bin/x64",   FNTECH2_ARCH_X64 },
            { "bin/x86",   FNTECH2_ARCH_X86 },
        };
        for (const DirCandidate &cand : kDirs) {
            const stdfs::path dir = launcherDirectory / fs::FromUtf8(cand.subpath);
            if (!fs::IsDirectory(dir)) continue;
            RegisterCandidatePair(result,
                DefaultEnginePath(dir, false),
                DefaultEnginePath(dir, true),
                cand.arch);
        }
    }

    // Prefer host-compiled architecture first when multiple architectures exist.
    const fntech2_binary_arch_t host = HostCompiledArch();
    for (std::size_t i = 1; i < result.entries.size(); ++i) {
        if (result.entries[i].arch == host && result.entries[0].arch != host) {
            std::swap(result.entries[0], result.entries[i]);
            break;
        }
    }

    return result;
}

GameProcess::~GameProcess()
{
    Close();
}

double GameProcess::Seconds() const
{
    if (!started_) return 0.0;
    if (finished_) return finishedSeconds_;
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - startedAt_).count();
}

void GameProcess::Close()
{
#ifdef _WIN32
    if (process_) {
        CloseHandle(static_cast<HANDLE>(process_));
        process_ = nullptr;
    }
#endif
}

#ifdef _WIN32

bool GameProcess::Start(const stdfs::path &engine, const std::vector<std::string> &arguments, std::string *error)
{
    if (started_) return Fail(error, "This process was already started.");
    if (!fs::IsRegularFile(engine)) {
        return Fail(error, "The engine was not found at " + fs::ToUtf8(engine) + ".");
    }
    const std::wstring image = engine.wstring();
    std::wstring command = L"\"" + image + L"\"";
    const std::string line = JoinCommandLine(arguments);
    if (!line.empty()) {
        const std::wstring wide = Widen(line);
        if (wide.empty()) return Fail(error, "The command line is not valid UTF-8.");
        command += L" " + wide;
    }
    std::vector<wchar_t> buffer(command.begin(), command.end());
    buffer.push_back(L'\0');
    const std::wstring directory = engine.parent_path().wstring();
    STARTUPINFOW startup = {};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION info = {};
    if (!CreateProcessW(image.c_str(), buffer.data(), nullptr, nullptr, FALSE, 0, nullptr,
            directory.empty() ? nullptr : directory.c_str(), &startup, &info)) {
        return Fail(error, "Windows could not start the engine: " + SystemMessage(GetLastError()) + ".");
    }
    CloseHandle(info.hThread);
    process_ = info.hProcess;
    started_ = true;
    finished_ = false;
    startedAt_ = std::chrono::steady_clock::now();
    if (error) error->clear();
    return true;
}

bool GameProcess::Running()
{
    if (!started_ || finished_) return false;
    if (WaitForSingleObject(static_cast<HANDLE>(process_), 0) == WAIT_TIMEOUT) return true;
    DWORD code = 0;
    if (GetExitCodeProcess(static_cast<HANDLE>(process_), &code)) exitCode_ = int(code);
    finishedSeconds_ = std::chrono::duration<double>(std::chrono::steady_clock::now() - startedAt_).count();
    finished_ = true;
    Close();
    return false;
}

#else

bool GameProcess::Start(const stdfs::path &engine, const std::vector<std::string> &arguments, std::string *error)
{
    if (started_) return Fail(error, "This process was already started.");
    const std::string image = engine.native();
    if (!fs::IsRegularFile(engine) || access(image.c_str(), X_OK) != 0) {
        return Fail(error, "The engine was not found, or is not executable, at " + image + ".");
    }
    const std::string directory = engine.parent_path().native();
    std::vector<std::string> storage;
    storage.reserve(arguments.size() + 1);
    storage.push_back(image);
    storage.insert(storage.end(), arguments.begin(), arguments.end());
    std::vector<char *> argv;
    for (std::string &argument : storage) argv.push_back(argument.data());
    argv.push_back(nullptr);
    long limit = sysconf(_SC_OPEN_MAX);
    if (limit < 0 || limit > 65536) limit = 65536;
    const int descriptorLimit = int(limit);

    int report[2];
    if (pipe(report) != 0) return Fail(error, std::string("Cannot start the engine: ") + std::strerror(errno) + ".");
    fcntl(report[0], F_SETFD, FD_CLOEXEC);
    fcntl(report[1], F_SETFD, FD_CLOEXEC);

    const pid_t pid = fork();
    if (pid < 0) {
        const int code = errno;
        close(report[0]);
        close(report[1]);
        return Fail(error, std::string("Cannot start the engine: ") + std::strerror(code) + ".");
    }
    if (pid == 0) {
        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, nullptr);
        struct sigaction standard;
        std::memset(&standard, 0, sizeof(standard));
        standard.sa_handler = SIG_DFL;
        const int signals[] = { SIGPIPE, SIGINT, SIGTERM, SIGHUP, SIGCHLD };
        for (const int number : signals) sigaction(number, &standard, nullptr);
        setsid();
        int code = 0;
        if (!directory.empty() && chdir(directory.c_str()) != 0) {
            code = errno;
        } else {
            bool closedViaProc = false;
#if defined(__linux__)
#if defined(SYS_close_range)
            if (syscall(SYS_close_range, 3U, ~0U, CLOSE_RANGE_CLOEXEC) == 0) {
                closedViaProc = true;
            }
#endif
#if defined(SYS_getdents64)
            if (!closedViaProc) {
                const int dirFd = open("/proc/self/fd", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
                if (dirFd >= 0) {
                    struct LinuxDirent64 {
                        unsigned long long d_ino;
                        long long d_off;
                        unsigned short d_reclen;
                        unsigned char d_type;
                        char d_name[1];
                    };
                    alignas(LinuxDirent64) char dentBuf[4096];
                    for (;;) {
                        const long nread = syscall(SYS_getdents64, dirFd, dentBuf, sizeof(dentBuf));
                        if (nread <= 0) break;
                        for (long pos = 0; pos < nread;) {
                            const auto *de = reinterpret_cast<const LinuxDirent64 *>(dentBuf + pos);
                            if (de->d_reclen == 0) break;
                            if (de->d_name[0] >= '0' && de->d_name[0] <= '9') {
                                int fd = 0;
                                for (const char *p = de->d_name; *p >= '0' && *p <= '9'; ++p) {
                                    fd = fd * 10 + (*p - '0');
                                }
                                if (fd >= 3 && fd != report[1] && fd != dirFd) {
                                    fcntl(fd, F_SETFD, FD_CLOEXEC);
                                }
                            }
                            pos += de->d_reclen;
                        }
                    }
                    close(dirFd);
                    closedViaProc = true;
                }
            }
#endif
#endif
            if (!closedViaProc) {
                for (int descriptor = 3; descriptor < descriptorLimit; ++descriptor) {
                    if (descriptor != report[1]) fcntl(descriptor, F_SETFD, FD_CLOEXEC);
                }
            }
            execv(image.c_str(), argv.data());
            code = errno;
        }
        const ssize_t written = write(report[1], &code, sizeof(code));
        (void)written;
        _exit(127);
    }
    close(report[1]);
    int childError = 0;
    ssize_t received;
    do {
        received = read(report[0], &childError, sizeof(childError));
    } while (received < 0 && errno == EINTR);
    close(report[0]);
    if (received == ssize_t(sizeof(childError))) {
        int status = 0;
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
        return Fail(error, std::string("Cannot start the engine: ") + std::strerror(childError) + ".");
    }
    pid_ = long(pid);
    started_ = true;
    finished_ = false;
    finishedSeconds_ = 0.0;
    startedAt_ = std::chrono::steady_clock::now();
    if (error) error->clear();
    return true;
}

bool GameProcess::Running()
{
    if (!started_ || finished_) return false;
    int status = 0;
    pid_t result;
    do {
        result = waitpid(pid_t(pid_), &status, WNOHANG);
    } while (result < 0 && errno == EINTR);
    if (result == 0) return true;
    if (result == pid_t(pid_)) {
        exitCode_ = WIFEXITED(status) ? WEXITSTATUS(status) : WIFSIGNALED(status) ? 128 + WTERMSIG(status) : 0;
    }
    finishedSeconds_ = std::chrono::duration<double>(std::chrono::steady_clock::now() - startedAt_).count();
    finished_ = true;
    return false;
}

#endif

} // namespace fntech2::launcher
