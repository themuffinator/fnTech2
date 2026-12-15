/*
===========================================================================
Copyright (C) 2026 fnTech3 contributors
Copyright (C) 2026 fnTech2 contributors

Adapted from fnTech3 (https://github.com/themuffinator/fnTech3).
This file is part of fnTech2 and is distributed under the terms of the GNU
General Public License, version 2 or (at your option) any later version.
===========================================================================
*/
#pragma once

#include "common/game_manager.h"
#include "common/game_profile.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace fntech2::launcher {

struct EngineBinary {
    std::filesystem::path client;
    std::filesystem::path dedicated;
    fntech2_binary_arch_t arch = FNTECH2_ARCH_UNKNOWN;
    std::string archName; // "x86_64", "x86", "i386", "arm64", etc.
};

struct EngineBinaries {
    std::vector<EngineBinary> entries;

    bool HasClient() const;
    bool HasDedicated() const;
    const EngineBinary *PrimaryClient() const;
    const EngineBinary *FindForArch(fntech2_binary_arch_t arch, bool dedicated = false) const;
};

struct LaunchRequest {
    std::filesystem::path engine;
    const fntech2_game_profile_t *profile = nullptr;
    std::string basePath;    // UTF-8 installation root (+set basedir)
    std::string homePath;    // optional isolated user homedir (+set homedir)
    std::string gameLibPath; // optional companion GPL game-module directory (+set sys_gamelibpath)
    std::string mod;         // game folder (+set game); empty for none
    std::string map;         // startup map (+map); empty for menu/default
    int skill = -1;          // -1 = default, 0..3 = easy..nightmare (+set skill)
    int displayMode = -1;    // -1 = default, 0 = windowed, 1 = borderless fullscreen, 2 = exclusive fullscreen (+set vid_fullscreen)
    int displayIndex = -1;   // -1 = default, 0..15 = target monitor (+set vid_display)
    int noborder = -1;       // -1 = default, 0 = standard frame, 1 = borderless window (+set r_noborder)
    std::string renderer;    // "" = default, "opengl" or "vulkan" (+set r_renderer)
    std::string resolution;  // "" = default, "WxH" windowed size (+set vid_geometry)
    int centerWindow = -1;   // -1 = default, 0 = remember position, 1 = centered (+set r_centerWindow)
    int hdr = -1;            // -1 = default, 0 = Off (SDR), 1 = Force HDR, 2 = Auto OS HDR (+set r_hdrDisplay)
    std::string arguments;   // the player's extra command line
};

bool SplitArguments(const std::string &text, std::vector<std::string> &tokens, std::string *error = nullptr);

inline constexpr int kMaxStartupCommands = 32;
inline constexpr std::size_t kMaxCommandLineBytes = 1023;

bool BuildArguments(const LaunchRequest &request, std::vector<std::string> &arguments,
    std::string *error = nullptr);
std::string JoinCommandLine(const std::vector<std::string> &arguments);
std::string DisplayCommand(const std::filesystem::path &engine, const std::vector<std::string> &arguments);
std::filesystem::path DefaultEnginePath(const std::filesystem::path &launcherDirectory, bool dedicated);
EngineBinaries DiscoverEngineBinaries(const std::filesystem::path &launcherDirectory,
    const std::filesystem::path &overrideEnginePath = {});
const char *BinaryArchLabel(fntech2_binary_arch_t arch);
const char *BinaryArchEngineName(fntech2_binary_arch_t arch);
const char *SkillDisplayName(int skill);
const char *DisplayModeName(int mode);
const char *DisplayBorderName(int noborder);
const char *DisplayRendererName(const std::string &renderer);
const char *DisplayCenterName(int centerWindow);
const char *DisplayHdrName(int hdr);
bool IsValidRendererOverride(const std::string &renderer);
bool IsValidDisplayResolution(const std::string &resolution);

class GameProcess {
public:
    GameProcess() = default;
    ~GameProcess();
    GameProcess(const GameProcess &) = delete;
    GameProcess &operator=(const GameProcess &) = delete;

    bool Start(const std::filesystem::path &engine, const std::vector<std::string> &arguments,
        std::string *error = nullptr);
    bool Running();
    bool Started() const { return started_; }
    int ExitCode() const { return exitCode_; }
    double Seconds() const;

private:
    void Close();

    bool started_ = false;
    bool finished_ = false;
    int exitCode_ = 0;
    double finishedSeconds_ = 0.0;
    std::chrono::steady_clock::time_point startedAt_{};
#ifdef _WIN32
    void *process_ = nullptr;
#else
    long pid_ = -1;
#endif
};

} // namespace fntech2::launcher
