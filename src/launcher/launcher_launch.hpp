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

#include "common/game_profile.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace fntech2::launcher {

struct LaunchRequest {
    std::filesystem::path engine;
    const fntech2_game_profile_t *profile = nullptr;
    std::string basePath;  // UTF-8 installation root (+set basedir)
    std::string mod;       // game folder (+set game); empty for none
    std::string arguments; // the player's extra command line
};

bool SplitArguments(const std::string &text, std::vector<std::string> &tokens, std::string *error = nullptr);

inline constexpr int kMaxStartupCommands = 32;
inline constexpr std::size_t kMaxCommandLineBytes = 1023;

bool BuildArguments(const LaunchRequest &request, std::vector<std::string> &arguments,
    std::string *error = nullptr);
std::string JoinCommandLine(const std::vector<std::string> &arguments);
std::string DisplayCommand(const std::filesystem::path &engine, const std::vector<std::string> &arguments);
std::filesystem::path DefaultEnginePath(const std::filesystem::path &launcherDirectory, bool dedicated);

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
    std::chrono::steady_clock::time_point startedAt_{};
#ifdef _WIN32
    void *process_ = nullptr;
#else
    long pid_ = -1;
#endif
};

} // namespace fntech2::launcher
