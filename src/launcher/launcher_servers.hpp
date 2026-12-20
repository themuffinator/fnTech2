/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2 and is distributed under the terms of the GNU
General Public License, version 2 or (at your option) any later version.
===========================================================================
*/
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace fntech2::launcher {

struct LauncherServerInfo {
	std::string address;
	std::string hostname;
	std::string mod;
	std::string map;
	std::string ruleset;
	int numPlayers = 0;
	int maxPlayers = 0;
	int pingMs = -1;
	bool queried = false;
	bool online = false;
	bool antilag = false;
	std::vector<std::string> players;
};

// Strictly parses "quake2://host[:port]" or "host[:port]".
// Rejects shell/command-injection characters (semicolon, quotes, whitespace, newlines).
bool SanitizeServerAddress( const std::string &input, std::string &outAddress );

// Queries a Quake II UDP server using "\xff\xff\xff\xffstatus\n" with a short timeout.
LauncherServerInfo QueryQuake2Server( const std::string &address, int timeoutMs = 450 );

// Registers the OS-level quake2:// URI scheme for the current user (no elevation required).
bool RegisterQuake2UriHandler( const std::filesystem::path &launcherExe, std::string &statusMessage );

} // namespace fntech2::launcher
