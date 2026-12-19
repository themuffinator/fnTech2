/*
===========================================================================
Copyright (C) 2026 fnTech3 contributors
Copyright (C) 2026 fnTech2 contributors

Adapted from fnTech3 (https://github.com/themuffinator/fnTech3).
This file is part of fnTech2 and is distributed under the terms of the GNU
General Public License, version 2 or (at your option) any later version.
===========================================================================
*/
#include "launcher_settings.hpp"

#include "launcher_fs.hpp"
#include "launcher_json.hpp"
#include "launcher_launch.hpp"

#include <cmath>
#include <system_error>

namespace fntech2::launcher {

namespace stdfs = std::filesystem;

namespace {

constexpr std::size_t kMaxString = 32 * 1024;
constexpr std::size_t kMaxManual = 512;
constexpr std::size_t kMaxSearchFolders = 64;
constexpr std::size_t kMaxInstallations = 2048;
constexpr std::size_t kMaxCache = 1024;

const char *ThemeKey( Theme theme )
{
	switch ( theme ) {
	case Theme::Dark: return "dark";
	case Theme::Light: return "light";
	default: return "system";
	}
}

const char *AfterLaunchKey( AfterLaunch after )
{
	switch ( after ) {
	case AfterLaunch::Minimize: return "minimize";
	case AfterLaunch::Close: return "close";
	default: return "keep-open";
	}
}

const char *SortKey( SortOrder sort )
{
	switch ( sort ) {
	case SortOrder::RecentlyPlayed: return "recent";
	case SortOrder::Location: return "location";
	default: return "name";
	}
}

bool ReadString( const json::Value &object, const char *key, std::string &out )
{
	const json::Value *value = object.Find( key );
	if ( !value || !value->IsString() || value->AsString().size() > kMaxString ) return false;
	out = value->AsString();
	return true;
}

void ReadBool( const json::Value &object, const char *key, bool &out )
{
	const json::Value *value = object.Find( key );
	if ( value && value->IsBool() ) out = value->AsBool();
}

void ReadInt( const json::Value &object, const char *key, int &out )
{
	const json::Value *value = object.Find( key );
	if ( !value || !value->IsNumber() ) return;
	const double number = value->AsNumber();
	if ( number >= double( INT_MIN ) && number <= double( INT_MAX ) ) out = int( std::floor( number ) );
}

void ReadInt64( const json::Value &object, const char *key, std::int64_t &out )
{
	const json::Value *value = object.Find( key );
	if ( !value || !value->IsNumber() ) return;
	const double number = value->AsNumber();
	if ( number >= 0.0 && number < 9.0e15 ) out = std::int64_t( number );
}

json::Value Strings( const std::vector<std::string> &values )
{
	json::Value array = json::Value::Array();
	for ( const std::string &value : values ) array.Push( json::Value::String( value ) );
	return array;
}

json::Value CacheEntry( const Installation &installation )
{
	json::Value entry = json::Value::Object();
	entry.Set( "root", json::Value::String( installation.rootUtf8 ) );
	entry.Set( "group", json::Value::String( installation.group ) );
	std::vector<std::string> modes;
	for ( const fntech2_game_profile_t *profile : installation.modes ) modes.push_back( profile->key );
	entry.Set( "modes", Strings( modes ) );
	entry.Set( "markers", json::Value::Number( double( installation.markers ) ) );
	entry.Set( "store", json::Value::String( StoreKey( installation.store ) ) );
	entry.Set( "detail", json::Value::String( installation.detail ) );
	entry.Set( "storeTitle", json::Value::String( installation.storeTitle ) );
	entry.Set( "storeId", json::Value::String( installation.storeId ) );
	entry.Set( "verified", json::Value::Boolean( installation.verified ) );
	entry.Set( "manual", json::Value::Boolean( installation.manual ) );
	entry.Set( "missing", json::Value::Boolean( installation.missing ) );
	entry.Set( "portable", json::Value::Boolean( installation.portable ) );
	return entry;
}

bool ReadCacheEntry( const json::Value &entry, Installation &installation )
{
	if ( !entry.IsObject() ) return false;
	std::string root, group, store;
	if ( !ReadString( entry, "root", root ) || root.empty() || !ReadString( entry, "group", group ) ) return false;
	const auto profiles = GroupProfiles( group );
	if ( profiles.empty() ) return false;
	installation = Installation();
	installation.root = fs::FromUtf8( root );
	if ( installation.root.empty() ) return false;
	installation.rootUtf8 = root;
	installation.group = group;
	installation.id = fs::IdentityKey( installation.root ) + "|" + group;
	installation.title = profiles.front()->title_id;
	if ( const json::Value *modes = entry.Find( "modes" ) ) {
		for ( const fntech2_game_profile_t *profile : profiles ) {
			for ( const json::Value &mode : modes->Items() ) {
				if ( mode.AsString() == profile->key ) {
					installation.modes.push_back( profile );
					break;
				}
			}
		}
	}
	if ( installation.modes.empty() ) return false;
	int markers = 0;
	ReadInt( entry, "markers", markers );
	installation.markers = unsigned( markers );
	if ( ReadString( entry, "store", store ) ) StoreFromKey( store, installation.store );
	ReadString( entry, "detail", installation.detail );
	ReadString( entry, "storeTitle", installation.storeTitle );
	ReadString( entry, "storeId", installation.storeId );
	ReadBool( entry, "verified", installation.verified );
	ReadBool( entry, "manual", installation.manual );
	ReadBool( entry, "missing", installation.missing );
	ReadBool( entry, "portable", installation.portable );
	return true;
}

} // namespace

stdfs::path SettingsFile( const stdfs::path &preferenceFolder, const stdfs::path &launcherDirectory )
{
	if ( !launcherDirectory.empty() ) {
		const stdfs::path portable = launcherDirectory / "fntech2-launcher.json";
		if ( fs::IsRegularFile( portable ) ) return portable;
	}
	if ( preferenceFolder.empty() ) return launcherDirectory.empty() ? stdfs::path()
		: launcherDirectory / "fntech2-launcher.json";
	return preferenceFolder / "launcher.json";
}

std::string SerializeSettings( const Settings &settings )
{
	json::Value root = json::Value::Object();
	root.Set( "version", json::Value::Number( kSettingsVersion ) );
	root.Set( "theme", json::Value::String( ThemeKey( settings.theme ) ) );
	root.Set( "afterLaunch", json::Value::String( AfterLaunchKey( settings.afterLaunch ) ) );
	root.Set( "sort", json::Value::String( SortKey( settings.sort ) ) );
	root.Set( "showUnavailable", json::Value::Boolean( settings.showUnavailable ) );
	root.Set( "unavailableCollapsed", json::Value::Boolean( settings.unavailableCollapsed ) );
	root.Set( "showHidden", json::Value::Boolean( settings.showHidden ) );
	root.Set( "engine", json::Value::String( settings.enginePath ) );
	root.Set( "searchFolders", Strings( settings.searchFolders ) );
	if ( !settings.companionModuleDirs.empty() ) {
		root.Set( "companionModuleDirs", Strings( settings.companionModuleDirs ) );
	}
	if ( !settings.favoriteServers.empty() ) {
		root.Set( "favoriteServers", Strings( settings.favoriteServers ) );
	}

	json::Value manual = json::Value::Array();
	for ( const ManualEntry &entry : settings.manual ) {
		json::Value item = json::Value::Object();
		item.Set( "path", json::Value::String( entry.path ) );
		item.Set( "group", json::Value::String( entry.group ) );
		item.Set( "added", json::Value::Number( double( entry.added ) ) );
		manual.Push( std::move( item ) );
	}
	root.Set( "manual", std::move( manual ) );

	json::Value installations = json::Value::Object();
	for ( const auto &[id, prefs] : settings.installations ) {
		json::Value item = json::Value::Object();
		if ( !prefs.name.empty() ) item.Set( "name", json::Value::String( prefs.name ) );
		if ( !prefs.mode.empty() ) item.Set( "mode", json::Value::String( prefs.mode ) );
		if ( !prefs.mod.empty() ) item.Set( "mod", json::Value::String( prefs.mod ) );
		if ( !prefs.map.empty() ) item.Set( "map", json::Value::String( prefs.map ) );
		if ( prefs.skill >= 0 && prefs.skill <= 3 ) item.Set( "skill", json::Value::Number( double( prefs.skill ) ) );
		if ( prefs.displayMode >= 0 && prefs.displayMode <= 2 ) item.Set( "displayMode", json::Value::Number( double( prefs.displayMode ) ) );
		if ( prefs.displayIndex >= 0 && prefs.displayIndex <= 15 ) item.Set( "displayIndex", json::Value::Number( double( prefs.displayIndex ) ) );
		if ( prefs.noborder >= 0 && prefs.noborder <= 1 ) item.Set( "noborder", json::Value::Number( double( prefs.noborder ) ) );
		if ( IsValidRendererOverride( prefs.renderer ) ) item.Set( "renderer", json::Value::String( prefs.renderer ) );
		if ( IsValidDisplayResolution( prefs.resolution ) ) item.Set( "resolution", json::Value::String( prefs.resolution ) );
		if ( prefs.centerWindow >= 0 && prefs.centerWindow <= 1 ) item.Set( "centerWindow", json::Value::Number( double( prefs.centerWindow ) ) );
		if ( prefs.hdr >= 0 && prefs.hdr <= 2 ) item.Set( "hdr", json::Value::Number( double( prefs.hdr ) ) );
		if ( !prefs.arguments.empty() ) item.Set( "arguments", json::Value::String( prefs.arguments ) );
		if ( prefs.useCompanionModule ) item.Set( "useCompanionModule", json::Value::Boolean( true ) );
		if ( !prefs.companionModuleDir.empty() ) item.Set( "companionModuleDir", json::Value::String( prefs.companionModuleDir ) );
		if ( !prefs.modPresets.empty() ) {
			json::Value mpObj = json::Value::Object();
			for ( const auto &[mkey, preset] : prefs.modPresets ) {
				json::Value pItem = json::Value::Object();
				if ( !preset.map.empty() ) pItem.Set( "map", json::Value::String( preset.map ) );
				if ( preset.skill >= 0 && preset.skill <= 3 ) pItem.Set( "skill", json::Value::Number( double( preset.skill ) ) );
				if ( preset.displayMode >= 0 && preset.displayMode <= 2 ) pItem.Set( "displayMode", json::Value::Number( double( preset.displayMode ) ) );
				if ( preset.displayIndex >= 0 && preset.displayIndex <= 15 ) pItem.Set( "displayIndex", json::Value::Number( double( preset.displayIndex ) ) );
				if ( preset.noborder >= 0 && preset.noborder <= 1 ) pItem.Set( "noborder", json::Value::Number( double( preset.noborder ) ) );
				if ( IsValidRendererOverride( preset.renderer ) ) pItem.Set( "renderer", json::Value::String( preset.renderer ) );
				if ( IsValidDisplayResolution( preset.resolution ) ) pItem.Set( "resolution", json::Value::String( preset.resolution ) );
				if ( preset.centerWindow >= 0 && preset.centerWindow <= 1 ) pItem.Set( "centerWindow", json::Value::Number( double( preset.centerWindow ) ) );
				if ( preset.hdr >= 0 && preset.hdr <= 2 ) pItem.Set( "hdr", json::Value::Number( double( preset.hdr ) ) );
				if ( !preset.arguments.empty() ) pItem.Set( "arguments", json::Value::String( preset.arguments ) );
				if ( preset.useCompanionModule ) pItem.Set( "useCompanionModule", json::Value::Boolean( true ) );
				if ( !preset.companionModuleDir.empty() ) pItem.Set( "companionModuleDir", json::Value::String( preset.companionModuleDir ) );
				if ( !pItem.Members().empty() ) mpObj.Set( mkey.empty() ? "_base" : mkey, std::move( pItem ) );
			}
			if ( !mpObj.Members().empty() ) item.Set( "modPresets", std::move( mpObj ) );
		}
		if ( prefs.hidden ) item.Set( "hidden", json::Value::Boolean( true ) );
		if ( prefs.lastPlayed ) item.Set( "lastPlayed", json::Value::Number( double( prefs.lastPlayed ) ) );
		if ( prefs.playCount ) item.Set( "playCount", json::Value::Number( double( prefs.playCount ) ) );
		if ( item.Members().empty() ) continue;
		installations.Set( id, std::move( item ) );
	}
	root.Set( "installations", std::move( installations ) );

	json::Value window = json::Value::Object();
	if ( settings.window.x != INT_MIN && settings.window.y != INT_MIN ) {
		window.Set( "x", json::Value::Number( settings.window.x ) );
		window.Set( "y", json::Value::Number( settings.window.y ) );
	}
	if ( settings.window.width > 0 && settings.window.height > 0 ) {
		window.Set( "width", json::Value::Number( settings.window.width ) );
		window.Set( "height", json::Value::Number( settings.window.height ) );
	}
	window.Set( "maximized", json::Value::Boolean( settings.window.maximized ) );
	root.Set( "window", std::move( window ) );

	json::Value cache = json::Value::Array();
	for ( const Installation &installation : settings.cache ) cache.Push( CacheEntry( installation ) );
	root.Set( "cache", std::move( cache ) );
	return json::Serialize( root );
}

bool ParseSettings( const std::string &text, Settings &settings, std::string *error )
{
	settings = Settings();
	json::Value root;
	std::string parseError;
	if ( !json::Parse( text, root, &parseError ) ) {
		if ( error ) *error = "the settings file is not valid JSON (" + parseError + ")";
		return false;
	}
	if ( !root.IsObject() ) {
		if ( error ) *error = "the settings file does not hold a JSON object";
		return false;
	}
	int version = 0;
	ReadInt( root, "version", version );
	if ( version > kSettingsVersion ) {
		// A newer launcher wrote it; read what this one understands.
		if ( error ) *error = "the settings file was written by a newer launcher";
	}
	std::string choice;
	if ( ReadString( root, "theme", choice ) ) {
		settings.theme = choice == "dark" ? Theme::Dark : choice == "light" ? Theme::Light : Theme::System;
	}
	if ( ReadString( root, "afterLaunch", choice ) ) {
		settings.afterLaunch = choice == "minimize" ? AfterLaunch::Minimize
			: choice == "close" ? AfterLaunch::Close : AfterLaunch::KeepOpen;
	}
	if ( ReadString( root, "sort", choice ) ) {
		settings.sort = choice == "recent" ? SortOrder::RecentlyPlayed
			: choice == "location" ? SortOrder::Location : SortOrder::Name;
	}
	ReadBool( root, "showUnavailable", settings.showUnavailable );
	ReadBool( root, "unavailableCollapsed", settings.unavailableCollapsed );
	ReadBool( root, "showHidden", settings.showHidden );
	ReadString( root, "engine", settings.enginePath );

	if ( const json::Value *folders = root.Find( "searchFolders" ) ) {
		for ( const json::Value &folder : folders->Items() ) {
			if ( settings.searchFolders.size() >= kMaxSearchFolders ) break;
			if ( folder.IsString() && !folder.AsString().empty() && folder.AsString().size() <= kMaxString ) {
				settings.searchFolders.push_back( folder.AsString() );
			}
		}
	}
	if ( const json::Value *cdirs = root.Find( "companionModuleDirs" ) ) {
		for ( const json::Value &dir : cdirs->Items() ) {
			if ( settings.companionModuleDirs.size() >= kMaxSearchFolders ) break;
			if ( dir.IsString() && !dir.AsString().empty() && dir.AsString().size() <= kMaxString ) {
				settings.companionModuleDirs.push_back( dir.AsString() );
			}
		}
	}
	if ( const json::Value *favs = root.Find( "favoriteServers" ) ) {
		for ( const json::Value &addr : favs->Items() ) {
			if ( settings.favoriteServers.size() >= 64 ) break;
			if ( addr.IsString() && !addr.AsString().empty() && addr.AsString().size() <= 128 ) {
				settings.favoriteServers.push_back( addr.AsString() );
			}
		}
	}
	if ( const json::Value *manual = root.Find( "manual" ) ) {
		for ( const json::Value &item : manual->Items() ) {
			if ( settings.manual.size() >= kMaxManual ) break;
			ManualEntry entry;
			if ( !item.IsObject() || !ReadString( item, "path", entry.path ) || entry.path.empty() ) continue;
			ReadString( item, "group", entry.group );
			if ( !entry.group.empty() && GroupProfiles( entry.group ).empty() ) entry.group.clear();
			ReadInt64( item, "added", entry.added );
			settings.manual.push_back( std::move( entry ) );
		}
	}
	if ( const json::Value *installations = root.Find( "installations" ) ) {
		for ( const auto &[id, item] : installations->Members() ) {
			if ( settings.installations.size() >= kMaxInstallations ) break;
			if ( id.empty() || id.size() > kMaxString || !item.IsObject() ) continue;
			InstallationPrefs prefs;
			ReadString( item, "name", prefs.name );
			ReadString( item, "mode", prefs.mode );
			ReadString( item, "mod", prefs.mod );
			ReadString( item, "map", prefs.map );
			int skill = -1;
			ReadInt( item, "skill", skill );
			prefs.skill = ( skill >= 0 && skill <= 3 ) ? skill : -1;
			int displayMode = -1;
			ReadInt( item, "displayMode", displayMode );
			prefs.displayMode = ( displayMode >= 0 && displayMode <= 2 ) ? displayMode : -1;
			int displayIndex = -1;
			ReadInt( item, "displayIndex", displayIndex );
			prefs.displayIndex = ( displayIndex >= 0 && displayIndex <= 15 ) ? displayIndex : -1;
			int noborder = -1;
			ReadInt( item, "noborder", noborder );
			prefs.noborder = ( noborder >= 0 && noborder <= 1 ) ? noborder : -1;
			ReadString( item, "renderer", prefs.renderer );
			if ( !IsValidRendererOverride( prefs.renderer ) ) prefs.renderer.clear();
			ReadString( item, "resolution", prefs.resolution );
			if ( !IsValidDisplayResolution( prefs.resolution ) ) prefs.resolution.clear();
			int centerWindow = -1;
			ReadInt( item, "centerWindow", centerWindow );
			prefs.centerWindow = ( centerWindow >= 0 && centerWindow <= 1 ) ? centerWindow : -1;
			int hdr = -1;
			ReadInt( item, "hdr", hdr );
			prefs.hdr = ( hdr >= 0 && hdr <= 2 ) ? hdr : -1;
			ReadString( item, "arguments", prefs.arguments );
			ReadBool( item, "useCompanionModule", prefs.useCompanionModule );
			ReadString( item, "companionModuleDir", prefs.companionModuleDir );
			if ( const json::Value *mpObj = item.Find( "modPresets" ) ) {
				if ( mpObj->IsObject() ) {
					for ( const auto &[mkey, pVal] : mpObj->Members() ) {
						if ( prefs.modPresets.size() >= 64 ) break;
						if ( !pVal.IsObject() ) continue;
						ModLaunchPreset preset;
						ReadString( pVal, "map", preset.map );
						int pskill = -1;
						ReadInt( pVal, "skill", pskill );
						preset.skill = ( pskill >= 0 && pskill <= 3 ) ? pskill : -1;
						int pdisplayMode = -1;
						ReadInt( pVal, "displayMode", pdisplayMode );
						preset.displayMode = ( pdisplayMode >= 0 && pdisplayMode <= 2 ) ? pdisplayMode : -1;
						int pdisplayIndex = -1;
						ReadInt( pVal, "displayIndex", pdisplayIndex );
						preset.displayIndex = ( pdisplayIndex >= 0 && pdisplayIndex <= 15 ) ? pdisplayIndex : -1;
						int pnoborder = -1;
						ReadInt( pVal, "noborder", pnoborder );
						preset.noborder = ( pnoborder >= 0 && pnoborder <= 1 ) ? pnoborder : -1;
						ReadString( pVal, "renderer", preset.renderer );
						if ( !IsValidRendererOverride( preset.renderer ) ) preset.renderer.clear();
						ReadString( pVal, "resolution", preset.resolution );
						if ( !IsValidDisplayResolution( preset.resolution ) ) preset.resolution.clear();
						int pcenterWindow = -1;
						ReadInt( pVal, "centerWindow", pcenterWindow );
						preset.centerWindow = ( pcenterWindow >= 0 && pcenterWindow <= 1 ) ? pcenterWindow : -1;
						int phdr = -1;
						ReadInt( pVal, "hdr", phdr );
						preset.hdr = ( phdr >= 0 && phdr <= 2 ) ? phdr : -1;
						ReadString( pVal, "arguments", preset.arguments );
						ReadBool( pVal, "useCompanionModule", preset.useCompanionModule );
						ReadString( pVal, "companionModuleDir", preset.companionModuleDir );
						prefs.modPresets[mkey == "_base" ? std::string() : mkey] = std::move( preset );
					}
				}
			}
			ReadBool( item, "hidden", prefs.hidden );
			ReadInt64( item, "lastPlayed", prefs.lastPlayed );
			std::int64_t count = 0;
			ReadInt64( item, "playCount", count );
			prefs.playCount = count > 0 && count < 1000000000 ? unsigned( count ) : 0u;
			settings.installations[id] = std::move( prefs );
		}
	}
	if ( const json::Value *window = root.Find( "window" ) ) {
		if ( window->IsObject() ) {
			ReadInt( *window, "x", settings.window.x );
			ReadInt( *window, "y", settings.window.y );
			ReadInt( *window, "width", settings.window.width );
			ReadInt( *window, "height", settings.window.height );
			ReadBool( *window, "maximized", settings.window.maximized );
			if ( settings.window.width < 0 || settings.window.width > 32768
				|| settings.window.height < 0 || settings.window.height > 32768 ) {
				settings.window.width = settings.window.height = 0;
			}
		}
	}
	if ( const json::Value *cache = root.Find( "cache" ) ) {
		for ( const json::Value &entry : cache->Items() ) {
			if ( settings.cache.size() >= kMaxCache ) break;
			Installation installation;
			if ( ReadCacheEntry( entry, installation ) ) settings.cache.push_back( std::move( installation ) );
		}
		MergeInstallations( settings.cache );
	}
	return true;
}

bool LoadSettings( const stdfs::path &file, Settings &settings, std::string *error )
{
	settings = Settings();
	if ( error ) error->clear();
	if ( file.empty() || !fs::IsRegularFile( file ) ) return true;
	std::string text;
	if ( !fs::ReadFile( file, text, kMaxSettingsBytes ) ) {
		if ( error ) *error = "the settings file could not be read or is too large";
		return false;
	}
	// An empty file is how a player asks for a portable settings file.
	if ( text.find_first_not_of( " \t\r\n" ) == std::string::npos ) return true;
	std::string parseError;
	if ( ParseSettings( text, settings, &parseError ) ) {
		if ( error ) *error = parseError;
		return true;
	}
	// Keep the damaged file for the player to inspect; the next save starts afresh.
	std::error_code code;
	stdfs::path backup = file;
	backup += ".bad";
	stdfs::copy_file( file, backup, stdfs::copy_options::overwrite_existing, code );
	if ( error ) *error = parseError;
	settings = Settings();
	return false;
}

bool SaveSettings( const stdfs::path &file, const Settings &settings, std::string *error )
{
	return fs::WriteFileAtomic( file, SerializeSettings( settings ), error );
}

void SaveCurrentModPreset( InstallationPrefs &prefs )
{
	ModLaunchPreset preset;
	preset.map = prefs.map;
	preset.skill = prefs.skill;
	preset.displayMode = prefs.displayMode;
	preset.displayIndex = prefs.displayIndex;
	preset.noborder = prefs.noborder;
	preset.renderer = prefs.renderer;
	preset.resolution = prefs.resolution;
	preset.centerWindow = prefs.centerWindow;
	preset.hdr = prefs.hdr;
	preset.arguments = prefs.arguments;
	preset.useCompanionModule = prefs.useCompanionModule;
	preset.companionModuleDir = prefs.companionModuleDir;
	prefs.modPresets[prefs.mod] = std::move( preset );
}

void SwitchModPreset( InstallationPrefs &prefs, const std::string &newMod )
{
	if ( prefs.mod == newMod ) return;
	SaveCurrentModPreset( prefs );
	prefs.mod = newMod;
	const auto it = prefs.modPresets.find( newMod );
	if ( it != prefs.modPresets.end() ) {
		prefs.map = it->second.map;
		prefs.skill = it->second.skill;
		prefs.displayMode = it->second.displayMode;
		prefs.displayIndex = it->second.displayIndex;
		prefs.noborder = it->second.noborder;
		prefs.renderer = it->second.renderer;
		prefs.resolution = it->second.resolution;
		prefs.centerWindow = it->second.centerWindow;
		prefs.hdr = it->second.hdr;
		prefs.arguments = it->second.arguments;
		prefs.useCompanionModule = it->second.useCompanionModule;
		prefs.companionModuleDir = it->second.companionModuleDir;
	} else {
		prefs.map.clear();
		prefs.skill = -1;
		prefs.arguments.clear();
		prefs.useCompanionModule = false;
		prefs.companionModuleDir.clear();
	}
}

} // namespace fntech2::launcher
