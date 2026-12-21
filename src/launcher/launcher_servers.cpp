/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2 and is distributed under the terms of the GNU
General Public License, version 2 or (at your option) any later version.
===========================================================================
*/
#include "launcher_servers.hpp"
#include "launcher_fs.hpp"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>
#include <sstream>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace fntech2::launcher {
namespace {

bool IStartsWith( const std::string &s, const char *prefix )
{
	const std::size_t n = std::strlen( prefix );
	if ( s.size() < n ) return false;
	for ( std::size_t i = 0; i < n; ++i ) {
		if ( std::tolower( static_cast<unsigned char>( s[i] ) ) !=
		     std::tolower( static_cast<unsigned char>( prefix[i] ) ) ) {
			return false;
		}
	}
	return true;
}

std::string InfoValue( const std::string &info, const char *key )
{
	const std::size_t klen = std::strlen( key );
	std::size_t pos = 0;
	while ( pos < info.size() ) {
		if ( info[pos] == '\\' ) ++pos;
		const std::size_t sep = info.find( '\\', pos );
		if ( sep == std::string::npos ) break;
		const std::size_t end = info.find( '\\', sep + 1 );
		const std::string k = info.substr( pos, sep - pos );
		const std::string v = ( end == std::string::npos )
			? info.substr( sep + 1 )
			: info.substr( sep + 1, end - ( sep + 1 ) );
		if ( k.size() == klen ) {
			bool eq = true;
			for ( std::size_t i = 0; i < klen; ++i ) {
				if ( std::tolower( static_cast<unsigned char>( k[i] ) ) !=
				     std::tolower( static_cast<unsigned char>( key[i] ) ) ) {
					eq = false;
					break;
				}
			}
			if ( eq ) return v;
		}
		if ( end == std::string::npos ) break;
		pos = end + 1;
	}
	return {};
}

} // namespace

bool SanitizeServerAddress( const std::string &input, std::string &outAddress )
{
	outAddress.clear();
	std::string s = input;
	while ( !s.empty() && std::isspace( static_cast<unsigned char>( s.front() ) ) ) s.erase( s.begin() );
	while ( !s.empty() && std::isspace( static_cast<unsigned char>( s.back() ) ) ) s.pop_back();
	if ( IStartsWith( s, "quake2://" ) ) {
		s.erase( 0, 9 );
	}
	std::string cleaned;
	for ( char ch : s ) {
		if ( ch == '/' || ch == '?' || ch == '#' ) break;
		const unsigned char uc = static_cast<unsigned char>( ch );
		const bool ok = std::isalnum( uc ) || ch == '.' || ch == '-' || ch == ':' || ch == '_' || ch == '[' || ch == ']';
		if ( !ok || cleaned.size() >= 120 ) return false;
		cleaned.push_back( ch );
	}
	if ( cleaned.empty() ) return false;
	outAddress = cleaned;
	return true;
}

LauncherServerInfo QueryQuake2Server( const std::string &address, int timeoutMs )
{
	LauncherServerInfo info;
	info.address = address;
	info.queried = true;

	std::string clean;
	if ( !SanitizeServerAddress( address, clean ) ) return info;
	info.address = clean;

	timeoutMs = std::clamp( timeoutMs, 50, 10000 );

	std::string host = clean;
	std::string port = "27910";
	if ( !clean.empty() && clean.front() == '[' ) {
		const std::size_t rb = clean.find( ']' );
		if ( rb != std::string::npos && rb > 1 ) {
			host = clean.substr( 1, rb - 1 );
			if ( rb + 1 < clean.size() && clean[rb + 1] == ':' ) {
				const std::string p = clean.substr( rb + 2 );
				if ( !p.empty() ) port = p;
			}
		}
	} else {
		const std::size_t colon = clean.rfind( ':' );
		if ( colon != std::string::npos && clean.find( ':' ) == colon ) {
			host = clean.substr( 0, colon );
			port = clean.substr( colon + 1 );
			if ( port.empty() ) port = "27910";
		}
	}

#ifdef _WIN32
	static std::once_flag wsaOnce;
	static bool wsaReady = false;
	std::call_once( wsaOnce, []() {
		WSADATA wsa;
		wsaReady = ( WSAStartup( MAKEWORD( 2, 2 ), &wsa ) == 0 );
	} );
	if ( !wsaReady ) return info;
#endif

	struct addrinfo hints {};
	hints.ai_family = AF_UNSPEC;
	hints.ai_socktype = SOCK_DGRAM;
	hints.ai_protocol = IPPROTO_UDP;
	struct addrinfo *res = nullptr;
	if ( getaddrinfo( host.c_str(), port.c_str(), &hints, &res ) != 0 || !res ) {
		return info;
	}

	static const char kStatusReq[] = "\xff\xff\xff\xffstatus\n";
	const int totalBudgetMs = std::max( 100, timeoutMs );
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds( totalBudgetMs );

	for ( struct addrinfo *ai = res; ai != nullptr && !info.online; ai = ai->ai_next ) {
		const auto now = std::chrono::steady_clock::now();
		const auto remMs = std::chrono::duration_cast<std::chrono::milliseconds>( deadline - now ).count();
		if ( remMs <= 0 ) break;
		const int stepTimeoutMs = static_cast<int>( std::min<long long>( remMs, ai->ai_next ? std::max<long long>( 150, remMs / 2 ) : remMs ) );

#ifdef _WIN32
		SOCKET sock = socket( ai->ai_family, ai->ai_socktype, ai->ai_protocol );
		if ( sock == INVALID_SOCKET ) {
			continue;
		}
#else
		int sock = socket( ai->ai_family, ai->ai_socktype, ai->ai_protocol );
		if ( sock < 0 ) {
			continue;
		}
#endif

		const auto t0 = std::chrono::steady_clock::now();
		const auto sent = sendto( sock, kStatusReq, static_cast<int>( sizeof( kStatusReq ) - 1 ), 0,
			ai->ai_addr, static_cast<int>( ai->ai_addrlen ) );

		char buf[4096];
		bool readable = false;
		if ( sent > 0 ) {
#ifdef _WIN32
			fd_set rfds;
			FD_ZERO( &rfds );
			FD_SET( sock, &rfds );
			struct timeval tv {};
			tv.tv_sec = stepTimeoutMs / 1000;
			tv.tv_usec = ( stepTimeoutMs % 1000 ) * 1000;
			readable = ( select( 0, &rfds, nullptr, nullptr, &tv ) > 0 && FD_ISSET( sock, &rfds ) );
#else
			struct pollfd pfd {};
			pfd.fd = sock;
			pfd.events = POLLIN;
			readable = ( poll( &pfd, 1, stepTimeoutMs ) > 0 && ( pfd.revents & POLLIN ) != 0 );
#endif
		}
		if ( readable ) {
			const int n = recvfrom( sock, buf, static_cast<int>( sizeof( buf ) - 1 ), 0, nullptr, nullptr );
			const auto t1 = std::chrono::steady_clock::now();
			if ( n > 10 && std::memcmp( buf, "\xff\xff\xff\xffprint\n", 10 ) == 0 ) {
				buf[n] = '\0';
				const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>( t1 - t0 ).count();
				info.pingMs = std::max( 1, static_cast<int>( std::min<long long>( ms, 999 ) ) );
				info.online = true;

				std::istringstream ss( buf + 10 );
				std::string infostr;
				if ( std::getline( ss, infostr ) ) {
					if ( !infostr.empty() && infostr.back() == '\r' ) infostr.pop_back();
					info.hostname = InfoValue( infostr, "hostname" );
					info.mod = InfoValue( infostr, "game" );
					info.map = InfoValue( infostr, "mapname" );
					info.ruleset = InfoValue( infostr, "crule" );
					info.antilag = ( std::atoi( InfoValue( infostr, "antilag" ).c_str() ) > 0 );
					const std::string maxc = InfoValue( infostr, "maxclients" );
					if ( !maxc.empty() ) info.maxPlayers = std::atoi( maxc.c_str() );
					if ( info.hostname.empty() ) info.hostname = info.address;
					if ( info.mod.empty() ) info.mod = "baseq2";
					if ( info.map.empty() ) info.map = "???";
				}
				std::string pline;
				while ( std::getline( ss, pline ) ) {
					if ( !pline.empty() && pline.back() == '\r' ) pline.pop_back();
					if ( pline.empty() ) continue;
					const std::size_t q1 = pline.find( '"' );
					const std::size_t q2 = ( q1 != std::string::npos ) ? pline.find( '"', q1 + 1 ) : std::string::npos;
					if ( q1 != std::string::npos && q2 != std::string::npos && q2 > q1 + 1 ) {
						info.players.push_back( pline.substr( q1 + 1, q2 - q1 - 1 ) );
					} else {
						info.players.push_back( pline );
					}
				}
				info.numPlayers = static_cast<int>( info.players.size() );
			}
		}

#ifdef _WIN32
		closesocket( sock );
#else
		close( sock );
#endif
	}

	freeaddrinfo( res );
	return info;
}

bool RegisterQuake2UriHandler( const std::filesystem::path &launcherExe, std::string &statusMessage )
{
	if ( launcherExe.empty() ) {
		statusMessage = "Launcher executable path could not be determined.";
		return false;
	}
#ifdef _WIN32
	const std::wstring exeW = launcherExe.wstring();
	const std::wstring cmdW = L"\"" + exeW + L"\" \"%1\"";

	HKEY hKey = nullptr;
	if ( RegCreateKeyExW( HKEY_CURRENT_USER, L"Software\\Classes\\quake2", 0, nullptr, 0,
			KEY_SET_VALUE, nullptr, &hKey, nullptr ) != ERROR_SUCCESS ) {
		statusMessage = "Failed to open HKCU\\Software\\Classes\\quake2.";
		return false;
	}
	const wchar_t desc[] = L"URL:Quake II Server Protocol (fnTech2)";
	RegSetValueExW( hKey, nullptr, 0, REG_SZ, reinterpret_cast<const BYTE *>( desc ),
		static_cast<DWORD>( sizeof( desc ) ) );
	const wchar_t empty[] = L"";
	RegSetValueExW( hKey, L"URL Protocol", 0, REG_SZ, reinterpret_cast<const BYTE *>( empty ),
		static_cast<DWORD>( sizeof( empty ) ) );
	RegCloseKey( hKey );

	HKEY hCmd = nullptr;
	if ( RegCreateKeyExW( HKEY_CURRENT_USER, L"Software\\Classes\\quake2\\shell\\open\\command", 0, nullptr, 0,
			KEY_SET_VALUE, nullptr, &hCmd, nullptr ) != ERROR_SUCCESS ) {
		statusMessage = "Failed to write quake2:// command key.";
		return false;
	}
	RegSetValueExW( hCmd, nullptr, 0, REG_SZ, reinterpret_cast<const BYTE *>( cmdW.c_str() ),
		static_cast<DWORD>( ( cmdW.size() + 1 ) * sizeof( wchar_t ) ) );
	RegCloseKey( hCmd );

	statusMessage = "Registered quake2:// protocol handler for this user.";
	return true;
#else
	const char *home = std::getenv( "HOME" );
	if ( !home || !home[0] ) {
		statusMessage = "HOME environment variable is not set.";
		return false;
	}
	std::filesystem::path appDir = std::filesystem::path( home ) / ".local" / "share" / "applications";
	std::error_code ec;
	std::filesystem::create_directories( appDir, ec );
	std::filesystem::path desktop = appDir / "fntech2-quake2-uri.desktop";
	std::ofstream out( desktop );
	if ( !out ) {
		statusMessage = "Could not write desktop entry: " + fs::ToUtf8( desktop );
		return false;
	}
	out << "[Desktop Entry]\n"
		<< "Name=fnTech2 Quake II Link Handler\n"
		<< "Exec=\"" << fs::ToUtf8( launcherExe ) << "\" %u\n"
		<< "Type=Application\n"
		<< "Terminal=false\n"
		<< "NoDisplay=true\n"
		<< "MimeType=x-scheme-handler/quake2;\n";
	out.close();
	statusMessage = "Wrote " + fs::ToUtf8( desktop ) + " (run xdg-mime default fntech2-quake2-uri.desktop x-scheme-handler/quake2).";
	return true;
#endif
}

} // namespace fntech2::launcher
