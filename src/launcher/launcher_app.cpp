/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

Adapted from fnTech3 (https://github.com/themuffinator/fnTech3).
This file is part of fnTech2 and is distributed under the terms of the GNU
General Public License, version 2 or (at your option) any later version.
===========================================================================
*/
#include "launcher_app.hpp"

#include "launcher_fs.hpp"
#include "launcher_imgui_sdl.hpp"

#include "launcher_icons.hpp"
#include "fntech2_version.h"

#include "imgui_internal.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>

namespace fntech2::launcher {

namespace stdfs = std::filesystem;
using gui::Icon;
using ButtonKind = gui::Ui::ButtonKind;
using gui::Mix;
using gui::WithAlpha;

namespace {

constexpr float kSidePadding = 24.0f;
constexpr float kHeaderHeight = 90.0f;
constexpr float kToolbarHeight = 58.0f;
constexpr float kFooterHeight = 38.0f;
constexpr float kRowHeight = 80.0f;
constexpr float kSelectedRowExtra = 42.0f;
constexpr float kRowGap = 10.0f;

enum PickKind { kPickGame = 0, kPickEngine = 1, kPickSearch = 2 };

// Dialog answers can arrive on any thread and after the window is gone, so
// they wait here rather than in the App.
std::mutex pickMutex;
std::vector<std::pair<int, std::string>> pickQueue;
std::atomic<Uint32> pickWakeEvent{ 0 };

void SDLCALL PickCallback( void *userdata, const char *const *files, int )
{
	const int kind = int( reinterpret_cast<std::intptr_t>( userdata ) );
	if ( files && files[0] ) {
		std::lock_guard<std::mutex> lock( pickMutex );
		pickQueue.emplace_back( kind, files[0] );
	}
	if ( const Uint32 wake = pickWakeEvent.load() ) {
		SDL_Event event;
		SDL_zero( event );
		event.type = wake;
		SDL_PushEvent( &event );
	}
}

std::int64_t Now()
{
	return std::int64_t( std::time( nullptr ) );
}

std::vector<std::string> EnumerateLauncherDisplays()
{
	std::vector<std::string> out;
	int count = 0;
	SDL_DisplayID *ids = SDL_GetDisplays( &count );
	if ( !ids || count <= 0 ) {
		if ( ids ) SDL_free( ids );
		return out;
	}
	const SDL_DisplayID primary = SDL_GetPrimaryDisplay();
	std::vector<SDL_DisplayID> ordered;
	ordered.reserve( std::size_t( count ) );
	for ( int i = 0; i < count; ++i ) {
		if ( ids[i] == primary ) ordered.push_back( ids[i] );
	}
	for ( int i = 0; i < count; ++i ) {
		if ( ids[i] != primary ) ordered.push_back( ids[i] );
	}
	SDL_free( ids );

	const int limit = std::min( int( ordered.size() ), 16 );
	for ( int i = 0; i < limit; ++i ) {
		const SDL_DisplayID id = ordered[std::size_t( i )];
		SDL_Rect bounds = {};
		SDL_GetDisplayBounds( id, &bounds );
		const SDL_DisplayMode *mode = SDL_GetCurrentDisplayMode( id );
		const int w = ( mode && mode->w > 0 ) ? mode->w : bounds.w;
		const int h = ( mode && mode->h > 0 ) ? mode->h : bounds.h;
		const int hz = ( mode && mode->refresh_rate > 0.0f ) ? int( std::lround( mode->refresh_rate ) ) : 0;
		const char *rawName = SDL_GetDisplayName( id );
		const std::string name = ( rawName && rawName[0] ) ? std::string( rawName ) : ( "Display " + std::to_string( i + 1 ) );
		const float contentScale = SDL_GetDisplayContentScale( id );
		const int scalePct = ( contentScale > 0.0f ) ? int( std::lround( contentScale * 100.0f ) ) : 100;
		bool hdrEnabled = false;
#ifdef SDL_PROP_DISPLAY_HDR_ENABLED_BOOLEAN
		if ( const SDL_PropertiesID props = SDL_GetDisplayProperties( id ) ) {
			hdrEnabled = SDL_GetBooleanProperty( props, SDL_PROP_DISPLAY_HDR_ENABLED_BOOLEAN, false );
		}
#endif
		std::string label;
		char buf[160];
		if ( w > 0 && h > 0 && hz > 0 ) {
			std::snprintf( buf, sizeof( buf ), "%d: %s (%dx%d@%dHz)",
				i + 1, name.c_str(), w, h, hz );
		} else if ( w > 0 && h > 0 ) {
			std::snprintf( buf, sizeof( buf ), "%d: %s (%dx%d)",
				i + 1, name.c_str(), w, h );
		} else {
			std::snprintf( buf, sizeof( buf ), "%d: %s",
				i + 1, name.c_str() );
		}
		label = buf;
		if ( scalePct != 100 ) {
			label += " @" + std::to_string( scalePct ) + "%";
		}
		if ( hdrEnabled ) {
			label += " [HDR]";
		}
		if ( id == primary ) {
			label += " *";
		}
		out.emplace_back( std::move( label ) );
	}
	return out;
}

std::string FileUrl( const stdfs::path &folder )
{
	std::string path = fs::ToUtf8( folder );
	std::replace( path.begin(), path.end(), '\\', '/' );
	std::string url;
	if ( path.rfind( "//", 0 ) == 0 ) url = "file:";
	else url = path.empty() || path[0] != '/' ? "file:///" : "file://";
	static const char hex[] = "0123456789ABCDEF";
	for ( const char ch : path ) {
		const unsigned char c = static_cast<unsigned char>( ch );
		if ( ( c >= 'A' && c <= 'Z' ) || ( c >= 'a' && c <= 'z' ) || ( c >= '0' && c <= '9' )
			|| std::strchr( "-._~/:", c ) ) {
			url += char( c );
		} else {
			url += '%';
			url += hex[c >> 4];
			url += hex[c & 15];
		}
	}
	return url;
}

std::string Upper( std::string text )
{
	for ( char &c : text ) {
		if ( c >= 'a' && c <= 'z' ) c = char( c - 'a' + 'A' );
	}
	return text;
}

std::string Plural( std::size_t count, const char *one, const char *many )
{
	return std::to_string( count ) + " " + ( count == 1 ? one : many );
}

std::string PlayedWhen( std::int64_t then )
{
	if ( then <= 0 ) return "Not played from the launcher yet";
	const std::int64_t seconds = std::max<std::int64_t>( 0, Now() - then );
	if ( seconds < 90 ) return "Played just now";
	if ( seconds < 3600 ) return "Played " + Plural( std::size_t( seconds / 60 ), "minute", "minutes" ) + " ago";
	if ( seconds < 86400 ) return "Played " + Plural( std::size_t( seconds / 3600 ), "hour", "hours" ) + " ago";
	if ( seconds < 86400 * 45 ) return "Played " + Plural( std::size_t( seconds / 86400 ), "day", "days" ) + " ago";
	return "Played " + Plural( std::size_t( seconds / ( 86400 * 30 ) ), "month", "months" ) + " ago";
}

ImU32 StoreColor( const gui::Palette &palette, Store store )
{
	const bool dark = palette.dark;
	switch ( store ) {
	case Store::Steam:
	case Store::SteamFlatpak:
	case Store::SteamSnap: return dark ? IM_COL32( 110, 168, 255, 255 ) : IM_COL32( 29, 95, 201, 255 );
	case Store::Gog: return dark ? IM_COL32( 192, 146, 255, 255 ) : IM_COL32( 124, 58, 237, 255 );
	case Store::Heroic: return dark ? IM_COL32( 94, 214, 200, 255 ) : IM_COL32( 13, 148, 136, 255 );
	case Store::Lutris: return dark ? IM_COL32( 255, 170, 90, 255 ) : IM_COL32( 194, 98, 10, 255 );
	case Store::Xbox: return dark ? IM_COL32( 96, 214, 118, 255 ) : IM_COL32( 16, 124, 16, 255 );
	case Store::Retail: return dark ? IM_COL32( 236, 190, 100, 255 ) : IM_COL32( 161, 98, 7, 255 );
	case Store::Portable: return dark ? IM_COL32( 110, 220, 150, 255 ) : IM_COL32( 21, 128, 61, 255 );
	case Store::Manual: return dark ? IM_COL32( 160, 178, 206, 255 ) : IM_COL32( 71, 85, 105, 255 );
	default: return palette.textSecondary;
	}
}

const std::vector<std::string> &AllGroups()
{
	static const std::vector<std::string> cached = []() {
		std::vector<std::string> groups;
		for ( unsigned i = 0; i < Com_GameManagerProfileCount(); ++i ) {
			const std::string group = GroupKey( Com_GameManagerProfileAt( i ) );
			if ( std::find( groups.begin(), groups.end(), group ) == groups.end() ) groups.push_back( group );
		}
		std::stable_sort( groups.begin(), groups.end(), []( const std::string &a, const std::string &b ) {
			return GroupOrder( a ) < GroupOrder( b );
		} );
		return groups;
	}();
	return cached;
}

std::vector<std::string> Words( const std::string &text, const gui::Ui &ui, const gui::Typeface &face, float width )
{
	std::vector<std::string> lines;
	std::string line, word;
	auto flushWord = [&]() {
		if ( word.empty() ) return;
		const std::string candidate = line.empty() ? word : line + " " + word;
		if ( !line.empty() && ui.Measure( face, candidate ).x > width ) {
			lines.push_back( line );
			line = word;
		} else {
			line = candidate;
		}
		word.clear();
	};
	for ( const char c : text ) {
		if ( c == ' ' ) flushWord();
		else word += c;
	}
	flushWord();
	if ( !line.empty() ) lines.push_back( line );
	return lines;
}

// Wraps text that may hold long paths: at a space or a path separator where
// it can, and between characters where a single word is wider than the line.
std::vector<std::string> WrapAnywhere( const std::string &text, const gui::Ui &ui, const gui::Typeface &face, float width )
{
	std::vector<std::string> lines;
	std::string line;
	line.reserve( std::min<std::size_t>( text.size(), 128 ) );
	for ( std::size_t i = 0; i < text.size(); ) {
		std::size_t next = i + 1;
		while ( next < text.size() && ( static_cast<unsigned char>( text[next] ) & 0xc0 ) == 0x80 ) ++next;
		const std::size_t prevLen = line.size();
		line.append( text, i, next - i );
		if ( prevLen > 0 && ui.Measure( face, line ).x > width ) {
			line.resize( prevLen );
			const std::size_t cut = line.find_last_of( " \\/" );
			if ( cut != std::string::npos && cut > 0 && cut + 1 < line.size() ) {
				lines.emplace_back( line, 0, cut + 1 );
				line.erase( 0, cut + 1 );
			} else {
				lines.push_back( line );
				line.clear();
			}
			line.append( text, i, next - i );
		}
		i = next;
	}
	if ( !line.empty() ) lines.push_back( std::move( line ) );
	return lines;
}

} // namespace

App::App( SDL_Window *window, SDL_Renderer *renderer, AppOptions options, Settings settings )
	: window_( window ), renderer_( renderer ), options_( std::move( options ) ), settings_( std::move( settings ) )
{
	wakeEvent_ = SDL_RegisterEvents( 1 );
	if ( wakeEvent_ == static_cast<Uint32>( -1 ) ) wakeEvent_ = 0;
	pickWakeEvent = wakeEvent_;
	installations_ = settings_.cache;
	ResolveEngine();
}

App::~App()
{
	scanCancel_ = true;
	serverPingCancel_ = true;
	if ( scanThread_.joinable() ) scanThread_.join();
	if ( serverPingThread_.joinable() ) serverPingThread_.join();
	pickWakeEvent = 0;
	for ( auto &[key, set] : icons_ ) {
		if ( set.frame64 ) SDL_DestroyTexture( set.frame64 );
		if ( set.frame128 ) SDL_DestroyTexture( set.frame128 );
	}
	if ( appIcon_ ) SDL_DestroyTexture( appIcon_ );
}

void App::Initialize( gui::Fonts *fonts )
{
	fonts_ = fonts;
	ui_.fonts = fonts;
	{
		const IconImage icon = RenderAppIcon( 128 );
		appIcon_ = gui::CreateImageTexture( renderer_, icon.rgba.data(), icon.width, icon.height );
	}
	ResolveTheme();
	pendingAutoConnect_ = !options_.connectAddress.empty();
	if ( options_.synchronousScan ) {
		DiscoveryResult result = Discover( MakeDiscoveryOptions(), nullptr, &progress_ );
		lastScanSeconds_ = result.seconds;
		ApplyInstallations( std::move( result.installations ) );
		scannedOnce_ = true;
	} else {
		StartScan();
	}
}

// ---------------------------------------------------------------------------
// Work
// ---------------------------------------------------------------------------

DiscoveryOptions App::MakeDiscoveryOptions() const
{
	DiscoveryOptions discovery;
	discovery.scanStores = options_.scanStores;
	discovery.scanCommonFolders = options_.scanCommonFolders;
	for ( const std::string &folder : settings_.searchFolders ) discovery.searchFolders.push_back( fs::FromUtf8( folder ) );
	for ( const stdfs::path &folder : options_.extraSearchFolders ) discovery.searchFolders.push_back( folder );
	for ( const ManualEntry &entry : settings_.manual ) discovery.manual.push_back( { fs::FromUtf8( entry.path ), entry.group } );
	discovery.launcherDirectory = options_.launcherDirectory;
	return discovery;
}

void App::StartScan()
{
	if ( scanRunning_ ) return;
	if ( scanThread_.joinable() ) scanThread_.join();
	scanCancel_ = false;
	scanRunning_ = true;
	progress_.candidates = 0;
	progress_.probed = 0;
	progress_.found = 0;
	const DiscoveryOptions discovery = MakeDiscoveryOptions();
	const Uint32 wake = wakeEvent_;
	scanThread_ = std::thread( [this, discovery, wake]() {
		DiscoveryResult result = Discover( discovery, &scanCancel_, &progress_ );
		{
			std::lock_guard<std::mutex> lock( scanMutex_ );
			scanResult_ = std::move( result );
		}
		scanRunning_ = false;
		if ( wake != 0 && wake != static_cast<Uint32>( -1 ) ) {
			SDL_Event event;
			SDL_zero( event );
			event.type = wake;
			SDL_PushEvent( &event );
		}
	} );
}

void App::PollScan()
{
	std::optional<DiscoveryResult> result;
	{
		std::lock_guard<std::mutex> lock( scanMutex_ );
		result.swap( scanResult_ );
	}
	if ( !result ) return;
	if ( scanThread_.joinable() ) scanThread_.join();
	if ( result->cancelled ) return;
	lastScanSeconds_ = result->seconds;
	scannedOnce_ = true;
	ApplyInstallations( std::move( result->installations ) );
}

void App::ApplyInstallations( std::vector<Installation> installations )
{
	installations_ = std::move( installations );
	if ( !options_.readOnlySettings ) {
		// Rewrite the settings file only when the scan found something new.
		auto signature = []( const std::vector<Installation> &list ) {
			std::string text;
			for ( const Installation &installation : list ) {
				text += installation.id + '|' + StoreKey( installation.store ) + '|' + installation.detail + '|'
					+ installation.storeTitle + '|' + std::to_string( installation.modes.size() )
					+ ( installation.verified ? "v" : "" ) + ( installation.manual ? "m" : "" )
					+ ( installation.missing ? "x" : "" ) + ( installation.portable ? "p" : "" ) + '\n';
			}
			return text;
		};
		if ( signature( settings_.cache ) != signature( installations_ ) ) {
			settings_.cache = installations_;
			MarkDirty();
		}
	}
	fontsChecked_ = false;
	modsCache_.clear();
	mapsCache_.clear();
	InvalidateResolveCache();
	if ( !FindInstallation( selectedId_ ) ) {
		selectedId_.clear();
		const View view = BuildView();
		if ( !view.order.empty() ) selectedId_ = view.order.front()->id;
	}
}

void App::PollRunning()
{
	for ( auto it = running_.begin(); it != running_.end(); ) {
		if ( it->process->Running() ) {
			++it;
			continue;
		}
		const int code = it->process->ExitCode();
		if ( code != 0 && it->process->Seconds() < 20.0 ) {
			Notify( it->name + " closed right after starting (exit code " + std::to_string( code )
				+ "). fnTech2 shows why in its own window or its console log.", 2 );
		}
		it = running_.erase( it );
	}
	if ( minimizedForGame_ && running_.empty() ) {
		minimizedForGame_ = false;
		SDL_RestoreWindow( window_ );
		SDL_RaiseWindow( window_ );
	}
}

void App::PollFolderPicks()
{
	std::vector<std::pair<int, std::string>> picks;
	{
		std::lock_guard<std::mutex> lock( pickMutex );
		picks.swap( pickQueue );
	}
	for ( const auto &[kind, path] : picks ) {
		if ( kind == kPickGame ) {
			AddFolder( path );
		} else if ( kind == kPickEngine ) {
			settings_.enginePath = path;
			ResolveEngine();
			MarkDirty();
			if ( !engineFound_ ) Notify( "That file could not be found.", 2 );
		} else if ( kind == kPickSearch ) {
			if ( std::find( settings_.searchFolders.begin(), settings_.searchFolders.end(), path ) == settings_.searchFolders.end() ) {
				settings_.searchFolders.push_back( path );
				MarkDirty();
				StartScan();
			}
		}
	}
}

std::filesystem::path App::UserModsHomeDir( const fntech2_game_profile_t *profile ) const
{
	return DefaultUserModsHomeDir( options_.settingsFile.parent_path(), profile );
}

std::vector<std::filesystem::path> App::CompanionSearchDirs() const
{
	std::vector<std::filesystem::path> dirs;
	for ( const std::string &d : settings_.companionModuleDirs ) {
		if ( !d.empty() ) dirs.push_back( fs::FromUtf8( d ) );
	}
	return dirs;
}

void App::HandleDroppedPath( const std::string &path )
{
	if ( path.empty() ) return;
	const stdfs::path dropped = fs::FromUtf8( path );
	if ( IsDroppableModPayload( dropped ) ) {
		const Installation *target = FindInstallation( selectedId_ );
		if ( !target && !installations_.empty() ) target = &installations_.front();
		const fntech2_game_profile_t *mode = target ? SelectedMode( *target ) : nullptr;
		if ( !target || !mode || !mode->supports_mods ) {
			Notify( "Select a mod-capable game installation first, then drop the mod archive or folder.", 2 );
			return;
		}
		std::string installedMod, msg;
		const stdfs::path userHome = UserModsHomeDir( mode );
		if ( InstallDroppedMod( dropped, mode, userHome, &installedMod, &msg ) ) {
			modsCache_.clear();
			mapsCache_.clear();
			InvalidateResolveCache();
			InstallationPrefs &p = Prefs( target->id );
			SwitchModPreset( p, installedMod );
			SaveCurrentModPreset( p );
			MarkDirty();
			Notify( msg, 1 );
		} else {
			Notify( msg.empty() ? "Could not install dropped mod." : msg, 2 );
		}
		return;
	}
	AddFolder( path );
}

void App::AddFolder( const std::string &path )
{
	if ( path.empty() ) return;
	std::vector<Installation> found = ProbeManualFolder( fs::FromUtf8( path ) );
	if ( found.empty() ) {
		add_ = AddState();
		add_.path = path;
		openAdd_ = true;
		return;
	}
	std::string names;
	bool added = false;
	for ( const Installation &installation : found ) {
		const std::string key = fs::IdentityKey( installation.root );
		bool known = false;
		for ( const ManualEntry &entry : settings_.manual ) {
			const stdfs::path root = fs::Canonical( fs::FromUtf8( entry.path ) );
			if ( !root.empty() && fs::IdentityKey( root ) == key && ( entry.group.empty() || entry.group == installation.group ) ) {
				known = true;
			}
		}
		const bool listed = FindInstallation( installation.id ) != nullptr;
		if ( !known ) {
			settings_.manual.push_back( { installation.rootUtf8, installation.group, Now() } );
			added = true;
		}
		if ( InstallationPrefs *prefs = settings_.installations.count( installation.id )
				? &settings_.installations[installation.id] : nullptr ) {
			prefs->hidden = false;
		}
		if ( !names.empty() ) names += ", ";
		names += GroupName( installation.group );
		if ( !listed ) added = true;
	}
	std::vector<Installation> merged = installations_;
	for ( Installation &installation : found ) merged.push_back( installation );
	MergeInstallations( merged );
	installations_ = std::move( merged );
	if ( !options_.readOnlySettings ) settings_.cache = installations_;
	fontsChecked_ = false;
	selectedId_ = found.front().id;
	ensureVisible_ = selectedId_;
	MarkDirty();
	Notify( added ? "Added " + names + "." : names + " is already in your list.", added ? 1 : 0 );
}

void App::AddUnverified( const std::string &path, const std::string &group )
{
	settings_.manual.push_back( { path, group, Now() } );
	const stdfs::path folder = fs::FromUtf8( path );
	Installation installation = UnverifiedInstallation( folder, group, !fs::IsDirectory( folder ) );
	const std::string id = installation.id;
	installations_.push_back( std::move( installation ) );
	MergeInstallations( installations_ );
	if ( !options_.readOnlySettings ) settings_.cache = installations_;
	fontsChecked_ = false;
	selectedId_ = id;
	ensureVisible_ = id;
	MarkDirty();
	Notify( "Added " + GroupName( group ) + ". fnTech2 could not confirm its data, so it may not start.", 0 );
}

void App::RemoveManual( const Installation &installation )
{
	const std::string key = fs::IdentityKey( installation.root );
	const std::string name = DisplayName( installation );
	const std::string id = installation.id;
	const bool detectedElsewhere = installation.store != Store::Manual;
	auto &manual = settings_.manual;
	manual.erase( std::remove_if( manual.begin(), manual.end(), [&]( const ManualEntry &entry ) {
		stdfs::path root = fs::Canonical( fs::FromUtf8( entry.path ) );
		if ( root.empty() ) root = fs::FromUtf8( entry.path ).lexically_normal();
		return fs::IdentityKey( root ) == key && ( entry.group.empty() || entry.group == installation.group );
	} ), manual.end() );
	if ( detectedElsewhere ) {
		for ( Installation &item : installations_ ) {
			if ( item.id == id ) item.manual = false;
		}
		Notify( name + " is no longer remembered as added by you; fnTech2 still finds it by itself.", 0 );
	} else {
		installations_.erase( std::remove_if( installations_.begin(), installations_.end(),
			[&id]( const Installation &item ) { return item.id == id; } ), installations_.end() );
		settings_.installations.erase( id );
		Notify( "Removed " + name + " from the list. Its files were not touched.", 0 );
	}
	if ( !options_.readOnlySettings ) settings_.cache = installations_;
	MarkDirty();
}

bool App::BuildLaunch( const Installation &installation, const fntech2_game_profile_t *profile, bool dedicated,
	stdfs::path &engine, std::vector<std::string> &arguments, std::string &error ) const
{
	ResolvedEngine resolved;
	std::string resolveReason;
	stdfs::path resolvedCompanionDir;
	const InstallationPrefs *prefs = FindPrefs( installation.id );
	const std::string mod = ( prefs && profile && profile->supports_mods ) ? prefs->mod : std::string();
	const bool resolvedOk = ResolveFor( installation, profile, dedicated, &resolved, &resolveReason, &resolvedCompanionDir );
	if ( resolvedOk && !resolved.executable.empty() ) {
		engine = resolved.executable;
	} else {
		engine = dedicated ? dedicatedPath_ : enginePath_;
	}
	LaunchRequest request;
	request.engine = engine;
	request.profile = profile;
	request.basePath = installation.rootUtf8;
	const stdfs::path userHome = UserModsHomeDir( profile );
	const bool explicitCompanion = prefs && prefs->useCompanionModule && !prefs->companionModuleDir.empty();
	const stdfs::path effectiveCompanion = explicitCompanion
		? fs::FromUtf8( prefs->companionModuleDir )
		: resolvedCompanionDir;
	if ( prefs ) {
		request.mod = mod;
		request.map = prefs->map;
		request.skill = prefs->skill;
		if ( !dedicated ) {
			request.displayMode = prefs->displayMode;
			request.displayIndex = prefs->displayIndex;
			request.noborder = prefs->noborder;
			request.renderer = prefs->renderer;
			request.resolution = prefs->resolution;
			request.centerWindow = prefs->centerWindow;
			request.hdr = prefs->hdr;
		}
		request.arguments = prefs->arguments;
	}
	if ( !effectiveCompanion.empty() ) {
		request.gameLibPath = fs::ToUtf8( effectiveCompanion );
		// Isolate companion GPL module saves from retail module saves automatically.
		request.homePath = fs::ToUtf8( IsolatedCompanionHomeDir( userHome, profile, mod ) );
	} else if ( !mod.empty() && !userHome.empty() &&
	            fs::IsDirectory( userHome / fs::FromUtf8( mod ) ) &&
	            fs::FindChild( installation.root, mod.c_str() ).empty() ) {
		// Mod installed via drag-and-drop into isolated user homedir: pass homedir explicitly.
		request.homePath = fs::ToUtf8( userHome );
	}
	return BuildArguments( request, arguments, &error );
}

void App::Launch( const Installation &installation, const fntech2_game_profile_t *profile, bool dedicated )
{
	if ( !profile ) return;
	const std::string name = DisplayName( installation );
	if ( installation.missing ) {
		Notify( name + "'s folder is no longer there. Reconnect its drive, or remove it from the list.", 2 );
		return;
	}
	if ( dedicated && profile->single_player_only ) {
		Notify( name + " is single-player only and does not support a dedicated server.", 2 );
		return;
	}
	ResolvedEngine resolved;
	std::string reason;
	if ( !ResolveFor( installation, profile, dedicated, &resolved, &reason ) ) {
		Notify( !reason.empty() ? reason : "No compatible fnTech2 engine binary is available for this game.", 2 );
		return;
	}
	if ( resolved.executable.empty() || !fs::IsRegularFile( resolved.executable ) ) {
		Notify( std::string( "fnTech2's " ) + ( dedicated ? "dedicated server" : "engine" )
			+ " was not found next to the launcher. Choose it in Settings.", 2 );
		return;
	}
	stdfs::path engine;
	std::vector<std::string> arguments;
	std::string error;
	if ( !BuildLaunch( installation, profile, dedicated, engine, arguments, error ) ) {
		Notify( error, 2 );
		return;
	}
	auto process = std::make_unique<GameProcess>();
	if ( !process->Start( engine, arguments, &error ) ) {
		Notify( error, 2 );
		return;
	}
	InstallationPrefs &prefs = Prefs( installation.id );
	prefs.lastPlayed = Now();
	++prefs.playCount;
	if ( !dedicated && installation.modes.size() > 1 ) prefs.mode = profile->key;
	MarkDirty();
	running_.push_back( { std::move( process ), installation.id, name, dedicated } );
	const std::string mode = installation.modes.size() > 1 ? " (" + ModeLabel( profile ) + ")" : "";
	Notify( dedicated ? "Started a " + name + " dedicated server." : "Starting " + name + mode + "\xe2\x80\xa6", 1 );
	if ( dedicated ) return;
	if ( settings_.afterLaunch == AfterLaunch::Minimize ) {
		minimizedForGame_ = true;
		SDL_MinimizeWindow( window_ );
	} else if ( settings_.afterLaunch == AfterLaunch::Close ) {
		quit_ = true;
	}
}

void App::ResolveEngine()
{
	InvalidateResolveCache();
	const stdfs::path overridePath = settings_.enginePath.empty() ? stdfs::path() : fs::FromUtf8( settings_.enginePath );
	binaries_ = DiscoverEngineBinaries( options_.launcherDirectory, overridePath );
	if ( const EngineBinary *primary = binaries_.PrimaryClient() ) {
		enginePath_ = primary->client;
		dedicatedPath_ = !primary->dedicated.empty()
			? primary->dedicated
			: DefaultEnginePath( primary->client.parent_path(), true );
	} else if ( !overridePath.empty() ) {
		enginePath_ = overridePath;
		dedicatedPath_ = DefaultEnginePath( enginePath_.parent_path(), true );
	} else {
		enginePath_ = DefaultEnginePath( options_.launcherDirectory, false );
		dedicatedPath_ = DefaultEnginePath( options_.launcherDirectory, true );
	}
	engineFound_ = binaries_.HasClient();
	dedicatedFound_ = binaries_.HasDedicated();
	InvalidateResolveCache();
}

void App::ShowFolderPicker()
{
	SDL_ShowOpenFolderDialog( PickCallback, reinterpret_cast<void *>( std::intptr_t( kPickGame ) ), window_, nullptr, false );
}

void App::ShowEnginePicker()
{
#ifdef _WIN32
	static const SDL_DialogFileFilter filters[] = { { "fnTech2 engine", "exe" } };
	SDL_ShowOpenFileDialog( PickCallback, reinterpret_cast<void *>( std::intptr_t( kPickEngine ) ), window_,
		filters, 1, nullptr, false );
#else
	SDL_ShowOpenFileDialog( PickCallback, reinterpret_cast<void *>( std::intptr_t( kPickEngine ) ), window_,
		nullptr, 0, nullptr, false );
#endif
}

void App::ShowSearchFolderPicker()
{
	SDL_ShowOpenFolderDialog( PickCallback, reinterpret_cast<void *>( std::intptr_t( kPickSearch ) ), window_, nullptr, false );
}

void App::OpenFolder( const stdfs::path &folder )
{
	if ( !SDL_OpenURL( FileUrl( folder ).c_str() ) ) Notify( "The folder could not be opened.", 2 );
}

void App::Notify( const std::string &text, int kind )
{
	Toast toast;
	toast.text = text;
	toast.kind = kind;
	toast.life = kind == 2 ? 8.0f : 4.5f;
	toasts_.push_back( toast );
	if ( toasts_.size() > 4 ) toasts_.erase( toasts_.begin() );
}

void App::MarkDirty()
{
	InvalidateResolveCache();
	if ( options_.readOnlySettings ) return;
	if ( !dirty_ ) dirtySince_ = SDL_GetTicks();
	dirty_ = true;
}

void App::Persist( bool force )
{
	if ( options_.readOnlySettings || options_.settingsFile.empty() ) return;
	if ( !dirty_ && !force ) return;
	if ( !force && SDL_GetTicks() - dirtySince_ < 700 ) return;
	std::string error;
	if ( !launcher::SaveSettings( options_.settingsFile, settings_, &error ) ) {
		Notify( "Settings could not be saved: " + error, 2 );
	}
	dirty_ = false;
}

// ---------------------------------------------------------------------------
// Model helpers
// ---------------------------------------------------------------------------

InstallationPrefs &App::Prefs( const std::string &id )
{
	return settings_.installations[id];
}

const InstallationPrefs *App::FindPrefs( const std::string &id ) const
{
	const auto found = settings_.installations.find( id );
	return found == settings_.installations.end() ? nullptr : &found->second;
}

std::string App::DisplayName( const Installation &installation ) const
{
	const InstallationPrefs *prefs = FindPrefs( installation.id );
	return prefs && !prefs->name.empty() ? prefs->name : GroupName( installation.group );
}

void App::InvalidateResolveCache() const
{
	companionModulesCache_.clear();
	resolveCache_.clear();
	++viewGen_;
}

const std::vector<CompanionGplModule> &App::CachedCompanionModules( const fntech2_game_profile_t *profile ) const
{
	static const std::vector<CompanionGplModule> empty;
	if ( !profile || !profile->key ) return empty;
	const std::string pkey = profile->key;
	auto it = companionModulesCache_.find( pkey );
	if ( it == companionModulesCache_.end() ) {
		it = companionModulesCache_.emplace(
			pkey, DiscoverCompanionGplModules( profile, CompanionSearchDirs(), options_.launcherDirectory ) ).first;
	}
	return it->second;
}

std::filesystem::path App::AutoCompanionDir( const fntech2_game_profile_t *profile, bool dedicated ) const
{
	for ( const CompanionGplModule &cm : CachedCompanionModules( profile ) ) {
		if ( cm.searchDir.empty() ) continue;
		ResolvedEngine probe;
		if ( ResolveEngineFor( binaries_, profile, nullptr, {}, dedicated, &probe, nullptr, cm.searchDir ) ) {
			return cm.searchDir;
		}
	}
	return {};
}

bool App::ResolveFor( const Installation &installation, const fntech2_game_profile_t *profile, bool dedicated,
	ResolvedEngine *out, std::string *reason, std::filesystem::path *resolvedCompanionDir ) const
{
	const InstallationPrefs *prefs = FindPrefs( installation.id );
	const std::string mod = ( prefs && profile && profile->supports_mods ) ? prefs->mod : std::string();
	const bool explicitCompanion = prefs && prefs->useCompanionModule && !prefs->companionModuleDir.empty();
	const std::string companionKey = explicitCompanion ? prefs->companionModuleDir : std::string();
	const std::string cacheKey = installation.id + "|" + ( profile && profile->key ? profile->key : "" ) + "|" +
		mod + "|" + ( dedicated ? "1" : "0" ) + "|" + companionKey;

	auto it = resolveCache_.find( cacheKey );
	if ( it == resolveCache_.end() ) {
		ResolveCacheEntry entry;
		const stdfs::path companionDir = explicitCompanion ? fs::FromUtf8( companionKey ) : stdfs::path();
		entry.ok = ResolveEngineFor( binaries_, profile, &installation, mod, dedicated,
			&entry.engine, &entry.reason, companionDir );
		if ( entry.ok ) {
			entry.companionDir = companionDir;
		} else if ( !explicitCompanion ) {
			const stdfs::path autoDir = AutoCompanionDir( profile, dedicated );
			if ( !autoDir.empty() ) {
				ResolvedEngine autoEngine;
				std::string autoReason;
				if ( ResolveEngineFor( binaries_, profile, &installation, mod, dedicated,
					&autoEngine, &autoReason, autoDir ) ) {
					entry.ok = true;
					entry.engine = std::move( autoEngine );
					entry.reason.clear();
					entry.companionDir = autoDir;
				}
			}
		}
		it = resolveCache_.emplace( cacheKey, std::move( entry ) ).first;
	}

	if ( out ) *out = it->second.engine;
	if ( reason ) *reason = it->second.reason;
	if ( resolvedCompanionDir ) *resolvedCompanionDir = it->second.companionDir;
	return it->second.ok;
}

const std::vector<std::string> &App::CachedMods( const Installation &installation, const fntech2_game_profile_t *profile )
{
	static const std::vector<std::string> empty;
	if ( !profile || !profile->supports_mods || installation.missing ) return empty;
	const std::string key = installation.id + "|" + profile->key;
	auto it = modsCache_.find( key );
	if ( it == modsCache_.end() ) {
		it = modsCache_.emplace( key, FindMods( installation, profile, 64, UserModsHomeDir( profile ) ) ).first;
	}
	return it->second;
}

const std::vector<std::string> &App::CachedMaps( const Installation &installation, const fntech2_game_profile_t *profile,
	const std::string &mod )
{
	static const std::vector<std::string> empty;
	if ( !profile || installation.missing ) return empty;
	const std::string key = installation.id + "|" + profile->key + "|" + mod;
	auto it = mapsCache_.find( key );
	if ( it == mapsCache_.end() ) {
		it = mapsCache_.emplace( key, FindMaps( installation, profile, mod, 512, UserModsHomeDir( profile ) ) ).first;
	}
	return it->second;
}

float App::RowHeightFor( const Installation &installation, bool unavailable ) const
{
	const bool expanded = ( selectedId_ == installation.id ) && !unavailable && !installation.missing && Playable( installation );
	return ui_.S( expanded ? ( kRowHeight + kSelectedRowExtra ) : kRowHeight );
}

const fntech2_game_profile_t *App::SelectedMode( const Installation &installation ) const
{
	const InstallationPrefs *prefs = FindPrefs( installation.id );
	const fntech2_game_profile_t *stored = nullptr;
	if ( prefs && !prefs->mode.empty() ) {
		for ( const fntech2_game_profile_t *profile : installation.modes ) {
			if ( prefs->mode == profile->key ) stored = profile;
		}
	}
	if ( stored && ResolveFor( installation, stored, false ) ) return stored;
	for ( const fntech2_game_profile_t *profile : installation.modes ) {
		if ( ResolveFor( installation, profile, false ) ) return profile;
	}
	if ( stored ) return stored;
	return installation.modes.empty() ? nullptr : installation.modes.front();
}

bool App::Playable( const Installation &installation ) const
{
	if ( installation.missing ) return false;
	for ( const fntech2_game_profile_t *profile : installation.modes ) {
		if ( ResolveFor( installation, profile, false ) ) return true;
	}
	return false;
}

bool App::IsRunning( const std::string &id ) const
{
	for ( const RunningGame &game : running_ ) {
		if ( game.id == id && !game.dedicated ) return true;
	}
	return false;
}

const Installation *App::FindInstallation( const std::string &id ) const
{
	if ( id.empty() ) return nullptr;
	for ( const Installation &installation : installations_ ) {
		if ( installation.id == id ) return &installation;
	}
	return nullptr;
}

bool App::Matches( const Installation &installation, const std::string &query ) const
{
	if ( query.empty() ) return true;
	std::string haystack = DisplayName( installation ) + " " + GroupName( installation.group ) + " "
		+ StoreName( installation.store ) + " " + installation.rootUtf8 + " " + installation.storeTitle + " "
		;
	for ( const fntech2_game_profile_t *profile : installation.modes ) haystack += " " + ModeLabel( profile ) + " " + profile->key;
	if ( const InstallationPrefs *prefs = FindPrefs( installation.id ) ) haystack += " " + prefs->mod;
	haystack = fs::Lower( haystack );
	std::size_t start = 0;
	const std::string lowered = fs::Lower( query );
	while ( start < lowered.size() ) {
		std::size_t end = lowered.find( ' ', start );
		if ( end == std::string::npos ) end = lowered.size();
		const std::string word = lowered.substr( start, end - start );
		if ( !word.empty() && haystack.find( word ) == std::string::npos ) return false;
		start = end + 1;
	}
	return true;
}

App::View App::BuildView() const
{
	if ( cachedViewGen_ == viewGen_ &&
	     cachedViewSearch_ == search_ &&
	     cachedViewSort_ == settings_.sort &&
	     cachedViewShowUnavailable_ == settings_.showUnavailable &&
	     cachedViewUnavailableCollapsed_ == settings_.unavailableCollapsed &&
	     cachedViewShowHidden_ == settings_.showHidden ) {
		return cachedView_;
	}

	View view;
	struct SortRow {
		const Installation *inst = nullptr;
		std::int64_t lastPlayed = 0;
		const char *storeName = "";
		std::string lowerName;
		std::string lowerRoot;
	};
	std::vector<SortRow> all;
	all.reserve( installations_.size() );
	for ( const Installation &installation : installations_ ) {
		if ( !Matches( installation, search_ ) ) continue;
		const InstallationPrefs *prefs = FindPrefs( installation.id );
		SortRow row;
		row.inst = &installation;
		row.lastPlayed = prefs ? prefs->lastPlayed : std::int64_t( 0 );
		row.storeName = StoreName( installation.store );
		row.lowerName = fs::Lower( DisplayName( installation ) );
		row.lowerRoot = fs::Lower( installation.rootUtf8 );
		all.push_back( std::move( row ) );
	}
	std::stable_sort( all.begin(), all.end(), [&]( const SortRow &a, const SortRow &b ) {
		if ( settings_.sort == SortOrder::RecentlyPlayed ) {
			if ( a.lastPlayed != b.lastPlayed ) return a.lastPlayed > b.lastPlayed;
		} else if ( settings_.sort == SortOrder::Location ) {
			const int cmp = std::strcmp( a.storeName, b.storeName );
			if ( cmp != 0 ) return cmp < 0;
		}
		if ( a.lowerName != b.lowerName ) return a.lowerName < b.lowerName;
		if ( a.inst->store != b.inst->store ) return StoreRank( a.inst->store ) > StoreRank( b.inst->store );
		return a.lowerRoot < b.lowerRoot;
	} );
	for ( const SortRow &row : all ) {
		const Installation *installation = row.inst;
		const InstallationPrefs *prefs = FindPrefs( installation->id );
		if ( prefs && prefs->hidden ) {
			if ( settings_.showHidden ) view.hidden.push_back( installation );
		} else if ( Playable( *installation ) || installation->missing ) {
			view.ready.push_back( installation );
		} else if ( settings_.showUnavailable ) {
			view.unavailable.push_back( installation );
		}
	}
	view.order = view.ready;
	if ( !settings_.unavailableCollapsed ) {
		view.order.insert( view.order.end(), view.unavailable.begin(), view.unavailable.end() );
	}
	view.order.insert( view.order.end(), view.hidden.begin(), view.hidden.end() );
	cachedView_ = view;
	cachedViewGen_ = viewGen_;
	cachedViewSearch_ = search_;
	cachedViewSort_ = settings_.sort;
	cachedViewShowUnavailable_ = settings_.showUnavailable;
	cachedViewUnavailableCollapsed_ = settings_.unavailableCollapsed;
	cachedViewShowHidden_ = settings_.showHidden;
	return view;
}

SDL_Texture *App::IconTexture( const fntech2_game_profile_t *profile, float pixels )
{
	if ( !profile ) return nullptr;
	IconSet &set = icons_[profile->key];
	if ( pixels <= 64.0f ) {
		if ( !set.loaded64 ) {
			set.loaded64 = true;
			const IconImage img64 = RenderProfileIcon( profile, 64 );
			set.frame64 = gui::CreateImageTexture( renderer_, img64.rgba.data(), img64.width, img64.height );
		}
		if ( set.frame64 ) return set.frame64;
	}
	if ( !set.loaded128 ) {
		set.loaded128 = true;
		const IconImage img128 = RenderProfileIcon( profile, 128 );
		set.frame128 = gui::CreateImageTexture( renderer_, img128.rgba.data(), img128.width, img128.height );
	}
	return set.frame128 ? set.frame128 : set.frame64;
}

// ---------------------------------------------------------------------------
// Frame
// ---------------------------------------------------------------------------

void App::ResolveTheme()
{
	const Theme theme = options_.theme ? *options_.theme : settings_.theme;
	const bool dark = theme == Theme::Dark || ( theme == Theme::System && SDL_GetSystemTheme() != SDL_SYSTEM_THEME_LIGHT );
	if ( dark != darkTheme_ ) styleDirty_ = true;
	darkTheme_ = dark;
}

void App::HandleEvent( const SDL_Event &event )
{
	switch ( event.type ) {
	case SDL_EVENT_QUIT:
		quit_ = true;
		break;
	case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
		if ( event.window.windowID == SDL_GetWindowID( window_ ) ) quit_ = true;
		break;
	case SDL_EVENT_DROP_BEGIN:
	case SDL_EVENT_DROP_POSITION:
		dropActive_ = true;
		break;
	case SDL_EVENT_DROP_FILE:
		dropActive_ = false;
		if ( event.drop.data ) HandleDroppedPath( event.drop.data );
		break;
	case SDL_EVENT_DROP_COMPLETE:
		dropActive_ = false;
		break;
	case SDL_EVENT_MOUSE_MOTION:
		// No motion arrives during a drag, so a drag that left the window
		// without a drop on a platform that does not report it ends here.
		dropActive_ = false;
		break;
	case SDL_EVENT_SYSTEM_THEME_CHANGED:
		ResolveTheme();
		break;
	case SDL_EVENT_DISPLAY_ADDED:
	case SDL_EVENT_DISPLAY_REMOVED:
	case SDL_EVENT_DISPLAY_MOVED:
	case SDL_EVENT_DISPLAY_DESKTOP_MODE_CHANGED:
	case SDL_EVENT_DISPLAY_CURRENT_MODE_CHANGED:
	case SDL_EVENT_DISPLAY_CONTENT_SCALE_CHANGED:
		if ( !edit_.id.empty() ) {
			edit_.displayLabels = EnumerateLauncherDisplays();
		}
		break;
	default:
		break;
	}
}

bool App::Busy() const
{
	return scanRunning_ || serverPingRunning_ || ui_.animating || !toasts_.empty() || dropActive_;
}

int App::IdleWaitMilliseconds() const
{
	if ( dirty_ ) return 250;
	return running_.empty() ? 1000 : 400;
}

void App::BeforeFrame()
{
	PollScan();
	PollLauncherServers();
	PollFolderPicks();
	PollRunning();
	float scale = options_.scale;
	if ( scale <= 0.0f ) {
		const float density = SDL_GetWindowPixelDensity( window_ );
		scale = SDL_GetWindowDisplayScale( window_ ) / ( density > 0.0f ? density : 1.0f );
	}
	scale = std::clamp( scale > 0.0f ? scale : 1.0f, 0.75f, 4.0f );
	if ( std::fabs( scale - scale_ ) > 0.01f ) {
		scale_ = scale;
		styleDirty_ = true;
	}
	ResolveTheme();
	if ( styleDirty_ ) {
		ui_.palette = darkTheme_ ? gui::DarkPalette() : gui::LightPalette();
		ui_.scale = scale_;
		gui::ApplyStyle( ui_.palette, scale_ );
		styleDirty_ = false;
	}
	if ( !fontsChecked_ && fonts_ ) {
		std::string text = search_;
		for ( const Installation &installation : installations_ ) text += installation.rootUtf8 + DisplayName( installation );
		for ( const std::string &folder : settings_.searchFolders ) text += folder;
		gui::EnsureFallbackFor( *fonts_, text );
		fontsChecked_ = true;
	}
	Persist( false );
}

void App::Frame()
{
	ImGuiIO &io = ImGui::GetIO();
	ui_.deltaTime = io.DeltaTime;
	time_ += io.DeltaTime;
	ui_.time = time_;
	ui_.animating = false;
	for ( Toast &toast : toasts_ ) toast.age += io.DeltaTime;
	toasts_.erase( std::remove_if( toasts_.begin(), toasts_.end(),
		[]( const Toast &toast ) { return toast.age >= toast.life; } ), toasts_.end() );

	if ( !previewApplied_ && scannedOnce_ ) {
		previewApplied_ = true;
		if ( !options_.selectGroup.empty() ) {
			for ( const Installation *installation : BuildView().order ) {
				if ( installation->group == options_.selectGroup ) {
					selectedId_ = installation->id;
					ensureVisible_ = selectedId_;
					jumpScroll_ = true;
					break;
				}
			}
		}
		const std::string &preview = options_.preview;
		if ( preview == "menu" && !selectedId_.empty() ) {
			menuId_ = selectedId_;
			previewMenu_ = true;
		} else if ( preview == "settings" ) {
			openSettings_ = true;
		} else if ( preview == "servers" ) {
			openServers_ = true;
			RefreshLauncherServers();
		} else if ( preview == "edit" && FindInstallation( selectedId_ ) ) {
			const Installation &installation = *FindInstallation( selectedId_ );
			edit_ = EditState();
			edit_.id = installation.id;
			edit_.mods = CachedMods( installation, SelectedMode( installation ) );
			openEdit_ = true;
		} else if ( preview == "add" ) {
			add_ = AddState();
			add_.path = fs::ToUtf8( options_.launcherDirectory );
			openAdd_ = true;
		} else if ( preview == "toast" ) {
			Notify( "Starting Quake II Rerelease\xe2\x80\xa6", 1 );
			Notify( "Added Quake II.", 1 );
		} else if ( preview == "drop" ) {
			dropActive_ = true;
		} else if ( preview.rfind( "search:", 0 ) == 0 ) {
			std::snprintf( search_, sizeof( search_ ), "%s", preview.c_str() + 7 );
		}
	}

	if ( pendingAutoConnect_ && scannedOnce_ ) {
		pendingAutoConnect_ = false;
		ConnectToServerAddress( options_.connectAddress );
	}
	if ( previewMenu_ && rowMenuAnchors_.count( menuId_ ) ) {
		previewMenu_ = false;
		const ImVec4 anchor = rowMenuAnchors_[menuId_];
		menuAnchor_ = ImVec2( anchor.x, anchor.y );
		menuFlipY_ = anchor.w;
		menuPivot_ = ImVec2( 1.0f, 0.0f );
		openMenu_ = true;
	}
	const ImVec2 size = io.DisplaySize;
	ImGui::SetNextWindowPos( ImVec2( 0.0f, 0.0f ) );
	ImGui::SetNextWindowSize( size );
	ImGui::PushStyleVar( ImGuiStyleVar_WindowPadding, ImVec2( 0.0f, 0.0f ) );
	ImGui::PushStyleVar( ImGuiStyleVar_WindowBorderSize, 0.0f );
	ImGui::PushStyleVar( ImGuiStyleVar_WindowRounding, 0.0f );
	ImGui::Begin( "##launcher", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove
		| ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollWithMouse
		| ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoNavFocus );
	ImGui::PopStyleVar( 3 );
	ImDrawList *draw = ImGui::GetWindowDrawList();
	DrawBackground( draw, size );
	DrawHeader( size.x );
	DrawToolbar( size.x );
	const View view = BuildView();
	const float listTop = ui_.S( kHeaderHeight + kToolbarHeight );
	const float footerTop = size.y - ui_.S( kFooterHeight );
	DrawList( ImVec2( 0.0f, listTop ), ImVec2( size.x, std::max( footerTop - listTop, 1.0f ) ), view );
	DrawFooter( size.x, footerTop );
	HandleKeyboard( view );
	DrawRowMenu();
	DrawSortMenu();
	ImGui::End();
	DrawEditDialog();
	DrawSettingsDialog();
	DrawServersDialog();
	DrawAddDialog();
	DrawToasts( size );
	DrawDropOverlay( size );
}

void App::Shutdown()
{
	scanCancel_ = true;
	serverPingCancel_ = true;
	if ( scanThread_.joinable() ) scanThread_.join();
	if ( serverPingThread_.joinable() ) serverPingThread_.join();
	PollScan();
	if ( !options_.readOnlySettings ) {
		const SDL_WindowFlags flags = SDL_GetWindowFlags( window_ );
		settings_.window.maximized = ( flags & SDL_WINDOW_MAXIMIZED ) != 0;
		if ( !( flags & ( SDL_WINDOW_MAXIMIZED | SDL_WINDOW_MINIMIZED | SDL_WINDOW_FULLSCREEN ) ) ) {
			SDL_GetWindowPosition( window_, &settings_.window.x, &settings_.window.y );
			SDL_GetWindowSize( window_, &settings_.window.width, &settings_.window.height );
		}
		dirty_ = true;
		Persist( true );
	}
}

// ---------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------

void App::DrawBackground( ImDrawList *draw, ImVec2 size )
{
	const gui::Palette &palette = ui_.palette;
	draw->AddRectFilled( ImVec2( 0.0f, 0.0f ), size, palette.background );
	// A warm light behind the mark and a cool one across the far corner.
	ui_.Glow( draw, ImVec2( ui_.S( 70.0f ), ui_.S( 30.0f ) ), ui_.S( 460.0f ), palette.glow );
	ui_.Glow( draw, ImVec2( size.x + ui_.S( 60.0f ), size.y + ui_.S( 80.0f ) ), ui_.S( 560.0f ), palette.glowCool );
}

void App::DrawHeader( float width )
{
	ImDrawList *draw = ImGui::GetWindowDrawList();
	const gui::Palette &palette = ui_.palette;
	const float pad = ui_.S( kSidePadding );
	const float mark = ui_.S( 46.0f );
	const ImVec2 markMin( pad, ui_.S( 22.0f ) );
	if ( appIcon_ ) {
		draw->AddImage( gui::TextureId( appIcon_ ), markMin, ImVec2( markMin.x + mark, markMin.y + mark ) );
	}
	const float textX = markMin.x + mark + ui_.S( 14.0f );
	const gui::Typeface title = ui_.Bold( 21.0f );
	ui_.Text( draw, title, ImVec2( textX, ui_.S( 22.0f ) ), palette.text, "fnTech2" );
	const float titleWidth = ui_.Measure( title, "fnTech2" ).x;
	ui_.Text( draw, ui_.Regular( 21.0f ), ImVec2( textX + titleWidth + ui_.S( 7.0f ), ui_.S( 22.0f ) ),
		palette.textSecondary, "Launcher" );

	std::size_t ready = 0;
	for ( const Installation &installation : installations_ ) {
		const InstallationPrefs *prefs = FindPrefs( installation.id );
		if ( Playable( installation ) && !( prefs && prefs->hidden ) ) ++ready;
	}
	std::string status;
	float statusX = textX;
	if ( scanRunning_ ) {
		ui_.Spinner( draw, ImVec2( textX + ui_.S( 6.0f ), ui_.S( 59.5f ) ), ui_.S( 5.5f ), palette.accent, ui_.S( 1.8f ) );
		ui_.animating = true;
		statusX += ui_.S( 18.0f );
		status = "Looking for games\xe2\x80\xa6";
		if ( progress_.candidates.load() ) {
			status += "  " + std::to_string( progress_.probed.load() ) + " of " + std::to_string( progress_.candidates.load() )
				+ " places checked";
		}
	} else if ( installations_.empty() ) {
		status = scannedOnce_ ? "No games found yet" : "Getting ready\xe2\x80\xa6";
	} else {
		status = Plural( ready, "game", "games" ) + " ready to play";
		const std::size_t others = installations_.size() - ready;
		if ( others ) status += "  \xc2\xb7  " + std::to_string( others ) + " more found";
	}
	ui_.Text( draw, ui_.Regular( 13.5f ), ImVec2( statusX, ui_.S( 51.0f ) ), palette.textSecondary, status );

	// Actions, right to left.
	const bool compact = width < ui_.S( 760.0f );
	const float height = ui_.S( 38.0f );
	const float y = ui_.S( 26.0f );
	float right = width - pad;
	right -= height;
	ImGui::SetCursorScreenPos( ImVec2( right, y ) );
	if ( ui_.IconButton( "##settings", Icon::Settings, height, "Settings  (Ctrl+,)" ) ) openSettings_ = true;
	const std::string addLabel = compact ? "" : "Add game";
	const float addWidth = compact ? height : ui_.ButtonWidth( addLabel, height, true );
	right -= ui_.S( 10.0f ) + addWidth;
	ImGui::SetCursorScreenPos( ImVec2( right, y ) );
	bool hovered = false;
	if ( ui_.Button( "##add", addLabel, ButtonKind::Secondary, height, addWidth, true, Icon::Plus, true, &hovered ) ) {
		ShowFolderPicker();
	}
	if ( hovered && ImGui::IsItemHovered( ImGuiHoveredFlags_ForTooltip ) ) {
		ui_.Tooltip( "Add a game from a folder fnTech2 did not search. You can also drop the folder on this window.  (Ctrl+O)" );
	}
	const std::string srvLabel = compact ? "" : "Servers";
	const float srvWidth = compact ? height : ui_.ButtonWidth( srvLabel, height, true );
	right -= ui_.S( 6.0f ) + srvWidth;
	ImGui::SetCursorScreenPos( ImVec2( right, y ) );
	if ( ui_.Button( "##servers", srvLabel, ButtonKind::Secondary, height, srvWidth, true, Icon::Server, true, &hovered ) ) {
		openServers_ = true;
		RefreshLauncherServers();
	}
	if ( hovered && ImGui::IsItemHovered( ImGuiHoveredFlags_ForTooltip ) ) {
		ui_.Tooltip( "Multiplayer server browser, live UDP ping & quake2:// links" );
	}
	const std::string scanLabel = compact ? "" : scanRunning_ ? "Scanning" : "Rescan";
	const float scanWidth = compact ? height : ui_.ButtonWidth( "Scanning", height, true );
	right -= ui_.S( 6.0f ) + scanWidth;
	ImGui::SetCursorScreenPos( ImVec2( right, y ) );
	// The refresh arrow turns into a spinner while the scan runs.
	ui_.spinNextIcon = scanRunning_;
	if ( ui_.Button( "##rescan", scanLabel, ButtonKind::Ghost, height, scanWidth, !scanRunning_, Icon::Refresh, true,
			&hovered ) ) {
		StartScan();
	}
	if ( !scanRunning_ && hovered && ImGui::IsItemHovered( ImGuiHoveredFlags_ForTooltip ) ) {
		ui_.Tooltip( "Look for games again  (F5)" );
	}
}

void App::DrawToolbar( float width )
{
	ImDrawList *draw = ImGui::GetWindowDrawList();
	const gui::Palette &palette = ui_.palette;
	const float pad = ui_.S( kSidePadding );
	const float y = ui_.S( kHeaderHeight );
	const float height = ui_.S( 42.0f );
	const char *sortNames[] = { "Name", "Recently played", "Location" };
	const std::string sortLabel = sortNames[int( settings_.sort )];
	const float sortWidth = ui_.ButtonWidth( sortLabel, height, true );
	const float searchWidth = std::max( width - pad * 2.0f - sortWidth - ui_.S( 10.0f ), ui_.S( 120.0f ) );

	ImGui::PushFont( fonts_->regular, 14.5f );
	const float fontSize = ImGui::GetFontSize();
	ImGui::PushStyleVar( ImGuiStyleVar_FrameRounding, ui_.S( 11.0f ) );
	ImGui::PushStyleVar( ImGuiStyleVar_FramePadding, ImVec2( ui_.S( 42.0f ), ( height - fontSize ) * 0.5f ) );
	ImGui::PushStyleVar( ImGuiStyleVar_FrameBorderSize, ui_.S( 1.0f ) );
	ImGui::PushStyleColor( ImGuiCol_FrameBg, ImGui::ColorConvertU32ToFloat4( palette.field ) );
	ImGui::PushStyleColor( ImGuiCol_FrameBgHovered, ImGui::ColorConvertU32ToFloat4( palette.fieldHover ) );
	ImGui::PushStyleColor( ImGuiCol_FrameBgActive, ImGui::ColorConvertU32ToFloat4( palette.field ) );
	ImGui::PushStyleColor( ImGuiCol_Border, ImGui::ColorConvertU32ToFloat4( palette.fieldBorder ) );
	ImGui::PushStyleColor( ImGuiCol_TextDisabled, ImGui::ColorConvertU32ToFloat4( palette.textFaint ) );
	ImGui::SetCursorScreenPos( ImVec2( pad, y ) );
	if ( focusSearch_ ) {
		ImGui::SetKeyboardFocusHere();
		focusSearch_ = false;
	}
	ImGui::SetNextItemWidth( searchWidth );
	ImGui::SetNextItemAllowOverlap();
	ImGui::InputTextWithHint( "##search", "Search games, stores and folders", search_, sizeof( search_ ) );
	const bool active = ImGui::IsItemActive();
	const ImVec2 fieldMin = ImGui::GetItemRectMin(), fieldMax = ImGui::GetItemRectMax();
	if ( ImGui::IsItemEdited() ) fontsChecked_ = false;
	ImGui::PopStyleColor( 5 );
	ImGui::PopStyleVar( 3 );
	ImGui::PopFont();
	if ( active ) {
		draw->AddRect( ImVec2( fieldMin.x - ui_.S( 1.0f ), fieldMin.y - ui_.S( 1.0f ) ),
			ImVec2( fieldMax.x + ui_.S( 1.0f ), fieldMax.y + ui_.S( 1.0f ) ), WithAlpha( palette.accent, 0.35f ),
			ui_.S( 12.0f ), ui_.S( 3.0f ) );
		draw->AddRect( fieldMin, fieldMax, palette.fieldFocus, ui_.S( 11.0f ), ui_.S( 1.2f ) );
	}
	gui::DrawIcon( draw, Icon::Search, ImVec2( fieldMin.x + ui_.S( 22.0f ), ( fieldMin.y + fieldMax.y ) * 0.5f ), ui_.S( 18.0f ),
		active ? palette.accent : palette.textFaint, ui_.S( 1.7f ) );
	if ( search_[0] ) {
		const float button = ui_.S( 28.0f );
		ImGui::SetCursorScreenPos( ImVec2( fieldMax.x - button - ui_.S( 8.0f ), ( fieldMin.y + fieldMax.y - button ) * 0.5f ) );
		if ( ui_.IconButton( "##clear", Icon::Close, button, "Clear the search  (Esc)" ) ) search_[0] = '\0';
	} else if ( !active ) {
		const std::string hint = "Ctrl+F";
		const gui::Typeface face = ui_.Medium( 11.5f );
		const float hintWidth = ui_.Measure( face, hint ).x + ui_.S( 14.0f );
		const ImVec2 hintMin( fieldMax.x - hintWidth - ui_.S( 10.0f ), ( fieldMin.y + fieldMax.y ) * 0.5f - ui_.S( 11.0f ) );
		const ImVec2 hintMax( hintMin.x + hintWidth, hintMin.y + ui_.S( 22.0f ) );
		draw->AddRect( hintMin, hintMax, palette.fieldBorder, ui_.S( 6.0f ), ui_.S( 1.0f ) );
		ui_.Text( draw, face, ImVec2( hintMin.x + ui_.S( 7.0f ), hintMin.y + ( ui_.S( 22.0f ) - ui_.Measure( face, hint ).y ) * 0.5f ),
			palette.textFaint, hint );
	}
	ImGui::SetCursorScreenPos( ImVec2( pad + searchWidth + ui_.S( 10.0f ), y ) );
	bool hovered = false;
	if ( ui_.Button( "##sort", sortLabel, ButtonKind::Secondary, height, sortWidth, true, Icon::Sort, true, &hovered ) ) {
		ImGui::OpenPopup( "##sort-menu" );
	}
	if ( hovered && ImGui::IsItemHovered( ImGuiHoveredFlags_ForTooltip ) ) ui_.Tooltip( "Sort and filter the list" );
}

float App::DrawSection( ImDrawList *draw, float x, float y, float width, const std::string &label, std::size_t count,
	bool collapsible, bool *collapsed )
{
	const gui::Palette &palette = ui_.palette;
	const float height = ui_.S( 30.0f );
	bool hovered = false;
	if ( collapsible && collapsed ) {
		ImGui::SetCursorScreenPos( ImVec2( x, y ) );
		ImGui::PushID( label.c_str() );
		if ( ImGui::InvisibleButton( "##section", ImVec2( width, height ) ) ) {
			*collapsed = !*collapsed;
			MarkDirty();
		}
		hovered = ImGui::IsItemHovered();
		ImGui::PopID();
		if ( hovered ) ImGui::SetMouseCursor( ImGuiMouseCursor_Hand );
	}
	const ImU32 color = hovered ? palette.textSecondary : palette.textFaint;
	float textX = x + ui_.S( 4.0f );
	if ( collapsible && collapsed ) {
		gui::DrawIcon( draw, *collapsed ? Icon::ChevronRight : Icon::ChevronDown,
			ImVec2( textX + ui_.S( 6.0f ), y + height * 0.5f ), ui_.S( 12.0f ), color, ui_.S( 1.6f ) );
		textX += ui_.S( 18.0f );
	}
	const gui::Typeface face = ui_.Medium( 11.5f );
	const std::string text = Upper( label ) + "   " + std::to_string( count );
	const ImVec2 textSize = ui_.Measure( face, text );
	ui_.Text( draw, face, ImVec2( textX, y + ( height - textSize.y ) * 0.5f ), color, text );
	const float lineX = textX + textSize.x + ui_.S( 12.0f );
	if ( lineX < x + width ) {
		draw->AddLine( ImVec2( lineX, y + height * 0.5f ), ImVec2( x + width, y + height * 0.5f ), palette.separator, ui_.S( 1.0f ) );
	}
	return y + height;
}

void App::DrawList( ImVec2 origin, ImVec2 size, const View &view )
{
	ImGuiIO &io = ImGui::GetIO();
	ImGui::SetCursorScreenPos( origin );
	ImGui::PushStyleVar( ImGuiStyleVar_WindowPadding, ImVec2( 0.0f, 0.0f ) );
	ImGui::PushStyleVar( ImGuiStyleVar_ScrollbarSize, ui_.S( 9.0f ) );
	ImGui::BeginChild( "##list", size, ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBackground );
	ImDrawList *draw = ImGui::GetWindowDrawList();
	const float pad = ui_.S( kSidePadding );
	const float rowHeight = ui_.S( kRowHeight );
	const float gap = ui_.S( kRowGap );
	const ImVec2 windowPos = ImGui::GetWindowPos();
	const float scrollY = ImGui::GetScrollY();
	const float viewHeight = ImGui::GetWindowHeight();
	const float scrollbar = ImGui::GetScrollMaxY() > 0.0f ? ui_.S( 6.0f ) : 0.0f;
	const float left = windowPos.x + pad;
	const float width = ImGui::GetWindowWidth() - pad * 2.0f - scrollbar;
	float y = ui_.S( 6.0f );
	auto screenY = [&]( float contentY ) { return windowPos.y + contentY - scrollY; };
	auto visible = [&]( float contentY, float height ) {
		return contentY + height >= scrollY - rowHeight && contentY <= scrollY + viewHeight + rowHeight;
	};

	if ( installations_.empty() ) {
		if ( scanRunning_ || !scannedOnce_ ) DrawSkeleton( draw, ImVec2( left, screenY( y ) ), width );
		else DrawEmpty( windowPos, ImVec2( ImGui::GetWindowWidth(), viewHeight ) );
	} else if ( view.ready.empty() && view.unavailable.empty() && view.hidden.empty() ) {
		DrawEmpty( windowPos, ImVec2( ImGui::GetWindowWidth(), viewHeight ) );
	} else {
		rowPositions_.clear();
		rowMenuAnchors_.clear();
		auto rows = [&]( const std::vector<const Installation *> &list, bool unavailable ) {
			for ( const Installation *installation : list ) {
				const float h = RowHeightFor( *installation, unavailable );
				rowPositions_[installation->id] = y;
				if ( visible( y, h ) ) {
					DrawRow( *installation, ImVec2( left, screenY( y ) ), ImVec2( left + width, screenY( y ) + h ),
						unavailable );
				}
				y += h + gap;
			}
		};
		const bool sections = !view.unavailable.empty() || !view.hidden.empty();
		if ( !view.ready.empty() ) {
			if ( sections ) y = DrawSection( draw, left, screenY( y ), width, "Ready to play", view.ready.size(), false, nullptr )
				- windowPos.y + scrollY;
			rows( view.ready, false );
		}
		if ( !view.unavailable.empty() ) {
			if ( !view.ready.empty() ) y += ui_.S( 8.0f );
			y = DrawSection( draw, left, screenY( y ), width, "Not playable in this build", view.unavailable.size(), true,
				&settings_.unavailableCollapsed ) - windowPos.y + scrollY;
			if ( !settings_.unavailableCollapsed ) rows( view.unavailable, true );
		}
		if ( !view.hidden.empty() ) {
			y += ui_.S( 8.0f );
			y = DrawSection( draw, left, screenY( y ), width, "Hidden", view.hidden.size(), false, nullptr )
				- windowPos.y + scrollY;
			rows( view.hidden, true );
		}
		y += ui_.S( 14.0f );
	}
	ImGui::SetCursorPos( ImVec2( 0.0f, y ) );
	ImGui::Dummy( ImVec2( 1.0f, 1.0f ) );

	// Smooth scrolling: the wheel moves a target the view eases toward.
	const float maxScroll = ImGui::GetScrollMaxY();
	if ( std::fabs( scrollY - listScroll_ ) > 1.0f ) {
		// Something else moved the view, such as the scroll bar.
		listScroll_ = scrollY;
		scrollTarget_ = scrollY;
	}
	if ( ImGui::IsWindowHovered( ImGuiHoveredFlags_ChildWindows ) && io.MouseWheel != 0.0f
		&& !ImGui::IsPopupOpen( nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel ) ) {
		scrollTarget_ -= io.MouseWheel * ( rowHeight + gap ) * 1.15f;
	}
	// The first frame of new content does not know its scroll range yet.
	const bool layoutKnown = maxScroll > 0.0f || y <= viewHeight;
	if ( !ensureVisible_.empty() && layoutKnown ) {
		const auto found = rowPositions_.find( ensureVisible_ );
		if ( found != rowPositions_.end() ) {
			float targetHeight = rowHeight;
			for ( const Installation &inst : installations_ ) {
				if ( inst.id == ensureVisible_ ) {
					targetHeight = RowHeightFor( inst, !Playable( inst ) );
					break;
				}
			}
			if ( found->second < scrollTarget_ + ui_.S( 6.0f ) ) scrollTarget_ = found->second - ui_.S( 12.0f );
			else if ( found->second + targetHeight > scrollTarget_ + viewHeight - ui_.S( 6.0f ) ) {
				scrollTarget_ = found->second + targetHeight - viewHeight + ui_.S( 14.0f );
			}
		}
		ensureVisible_.clear();
	}
	scrollTarget_ = std::clamp( scrollTarget_, 0.0f, std::max( maxScroll, 0.0f ) );
	if ( jumpScroll_ && layoutKnown ) {
		listScroll_ = scrollTarget_;
		jumpScroll_ = false;
	}
	if ( ui_.Approach( listScroll_, scrollTarget_, 18.0f ) ) ui_.animating = true;
	ImGui::SetScrollY( listScroll_ );
	ImGui::EndChild();
	ImGui::PopStyleVar( 2 );
}

void App::DrawRow( const Installation &installation, ImVec2 min, ImVec2 max, bool unavailable )
{
	ImDrawList *draw = ImGui::GetWindowDrawList();
	const gui::Palette &palette = ui_.palette;
	ImGuiIO &io = ImGui::GetIO();
	ImGui::PushID( installation.id.c_str() );
	const ImVec2 size( max.x - min.x, max.y - min.y );
	ImGui::SetCursorScreenPos( min );
	ImGui::SetNextItemAllowOverlap();
	ImGui::InvisibleButton( "##row", size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight );
	const bool rowHovered = ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenOverlappedByItem );
	const bool rowItself = ImGui::IsItemHovered();
	if ( ImGui::IsItemClicked( ImGuiMouseButton_Left ) || ImGui::IsItemClicked( ImGuiMouseButton_Right ) ) {
		selectedId_ = installation.id;
	}
	if ( ImGui::IsItemClicked( ImGuiMouseButton_Right ) ) {
		menuId_ = installation.id;
		menuAnchor_ = io.MousePos;
		menuFlipY_ = io.MousePos.y;
		menuPivot_ = ImVec2( 0.0f, 0.0f );
		openMenu_ = true;
	}
	const fntech2_game_profile_t *mode = SelectedMode( installation );
	const bool playable = Playable( installation );
	const bool running = IsRunning( installation.id );
	if ( rowItself && ImGui::IsMouseDoubleClicked( ImGuiMouseButton_Left ) && playable && !running ) {
		Launch( installation, mode, false );
	}
	const bool selected = selectedId_ == installation.id;
	const float hover = ui_.Animate( ImGui::GetID( "hover" ), rowHovered ? 1.0f : 0.0f, 14.0f, nullptr );
	const float chosen = ui_.Animate( ImGui::GetID( "selected" ), selected ? 1.0f : 0.0f, 14.0f, nullptr );
	const float lift = ui_.S( 1.0f ) * hover;
	const ImVec2 a( min.x, min.y - lift ), b( max.x, max.y - lift );
	const float radius = ui_.S( 14.0f );

	if ( !palette.dark ) ui_.Shadow( draw, a, b, radius, ui_.S( 6.0f + 6.0f * hover ), WithAlpha( palette.shadow, 0.7f + 0.3f * hover ) );
	else if ( hover > 0.0f ) ui_.Shadow( draw, a, b, radius, ui_.S( 12.0f ), WithAlpha( palette.shadow, 0.55f * hover ) );
	if ( chosen > 0.0f ) ui_.Shadow( draw, a, b, radius, ui_.S( 9.0f ), WithAlpha( palette.accent, ( palette.dark ? 0.22f : 0.16f ) * chosen ) );
	ImU32 fill = Mix( palette.card, palette.cardHover, hover );
	fill = Mix( fill, palette.cardSelected, chosen );
	draw->AddRectFilled( a, b, fill, radius );
	ImU32 border = Mix( palette.cardBorder, palette.cardBorderHover, hover );
	border = Mix( border, WithAlpha( palette.accent, 0.85f ), chosen );
	draw->AddRect( a, b, border, radius, ui_.S( 1.0f ) + ui_.S( 0.5f ) * chosen );
	const float dim = unavailable ? 0.5f : 1.0f;
	const bool expanded = selected && !unavailable && !installation.missing && playable && ( size.y > ui_.S( kRowHeight + 10.0f ) );
	const float topHeight = ui_.S( kRowHeight );

	// Game icon.
	const float iconSize = ui_.S( 54.0f );
	const ImVec2 iconMin( a.x + ui_.S( 13.0f ), a.y + ( topHeight - iconSize ) * 0.5f );
	const ImVec2 iconMax( iconMin.x + iconSize, iconMin.y + iconSize );
	draw->AddRectFilled( ImVec2( iconMin.x - ui_.S( 1.0f ), iconMin.y - ui_.S( 1.0f ) ),
		ImVec2( iconMax.x + ui_.S( 1.0f ), iconMax.y + ui_.S( 1.0f ) ), palette.iconPlate, ui_.S( 13.0f ) );
	if ( SDL_Texture *texture = IconTexture( mode, iconSize * io.DisplayFramebufferScale.x ) ) {
		draw->AddImageRounded( gui::TextureId( texture ), iconMin, iconMax, ImVec2( 0.0f, 0.0f ), ImVec2( 1.0f, 1.0f ),
			WithAlpha( IM_COL32( 255, 255, 255, 255 ), unavailable ? 0.42f : 1.0f ), ui_.S( 12.0f ) );
	}
	if ( running ) {
		const ImVec2 badge( iconMax.x - ui_.S( 3.0f ), iconMin.y + ui_.S( 3.0f ) );
		draw->AddCircleFilled( badge, ui_.S( 7.0f ), fill, 20 );
		const float pulse = 0.5f + 0.5f * std::sin( time_ * 3.0f );
		draw->AddCircleFilled( badge, ui_.S( 4.5f ) + ui_.S( 1.0f ) * pulse, palette.success, 20 );
		ui_.animating = true;
	}

	// Controls on the right, laid out right to left.
	const InstallationPrefs *prefs = FindPrefs( installation.id );
	ResolvedEngine resolvedEngine;
	std::string unavailableReason;
	const bool modeResolved = ResolveFor( installation, mode, false, &resolvedEngine, &unavailableReason );
	float right = b.x - ui_.S( 14.0f );
	const float moreSize = ui_.S( 34.0f );
	const ImVec2 moreMin( right - moreSize, a.y + ( topHeight - moreSize ) * 0.5f );
	right = moreMin.x - ui_.S( 8.0f );

	const bool isHidden = prefs && prefs->hidden;
	std::string playLabel;
	ButtonKind playKind = ButtonKind::Primary;
	bool playEnabled = true, playIcon = true;
	std::string playTip;
	if ( installation.missing ) {
		playLabel = "Missing";
		playKind = ButtonKind::Subtle;
		playEnabled = false;
		playIcon = false;
		playTip = "This folder is no longer there. Reconnect its drive, or remove it from the list.";
	} else if ( isHidden && !running ) {
		playLabel = playable ? "Hidden" : ( ( mode && mode->retail_win_arch ) ? std::string( "Needs " ) + mode->retail_win_arch : "Hidden" );
		playKind = ButtonKind::Subtle;
		playEnabled = playable;
		playIcon = playable;
		playTip = playable ? "This game is hidden. Click to play or use the menu to show it in the list again." : unavailableReason;
	} else if ( unavailable && !playable ) {
		playLabel = ( mode && mode->retail_win_arch ) ? std::string( "Needs " ) + mode->retail_win_arch : "Unavailable";
		playKind = ButtonKind::Subtle;
		playEnabled = false;
		playIcon = false;
		playTip = unavailableReason;
	} else if ( running ) {
		playLabel = "Running";
		playKind = ButtonKind::Subtle;
		playIcon = false;
		playTip = "Already running. Use the menu to start another copy.";
	} else {
		playLabel = "Play";
	}
	const float playHeight = ui_.S( 38.0f );
	const float playWidth = std::max( ui_.S( 106.0f ), ui_.ButtonWidth( playLabel, playHeight, playIcon ) );
	const ImVec2 playMin( right - playWidth, a.y + ( topHeight - playHeight ) * 0.5f );
	right = playMin.x - ui_.S( 14.0f );

	const float textLeft = iconMax.x + ui_.S( 16.0f );
	std::vector<std::string> modeLabels;
	std::vector<bool> modeEnabled;
	std::vector<std::string> modeTips;
	int modeIndex = 0;
	bool showModes = installation.modes.size() > 1 && !installation.missing && playable;
	const float modeHeight = ui_.S( 32.0f );
	float modeWidth = 0.0f;
	if ( showModes ) {
		for ( std::size_t i = 0; i < installation.modes.size(); ++i ) {
			const fntech2_game_profile_t *profile = installation.modes[i];
			modeLabels.push_back( ModeLabel( profile ) );
			std::string reason;
			const bool ok = ResolveFor( installation, profile, false, nullptr, &reason );
			modeEnabled.push_back( ok );
			modeTips.push_back( reason );
			if ( profile == mode ) modeIndex = int( i );
		}
		modeWidth = ui_.SegmentedWidth( modeLabels, modeHeight );
		// Too narrow for the switch: the mode moves into the row's tags and the menu.
		if ( right - modeWidth - textLeft < ui_.S( 230.0f ) ) showModes = false;
	}
	const float textRight = showModes ? right - modeWidth - ui_.S( 16.0f ) : right;
	const float textWidth = std::max( textRight - textLeft, ui_.S( 40.0f ) );

	// Title and tags.
	struct Tag {
		std::string text;
		ImU32 color;
		bool dot;
	};
	std::vector<Tag> tags;
	tags.push_back( { StoreName( installation.store ), StoreColor( palette, installation.store ), false } );
	if ( running ) tags.push_back( { "Running", palette.success, true } );
	if ( installation.missing ) tags.push_back( { "Folder not found", palette.danger, false } );
	if ( !installation.verified && !installation.missing ) tags.push_back( { "Unverified", palette.warning, false } );
	if ( mode && mode->status_summary && std::strncmp( mode->status_summary, "Experimental", 12 ) == 0 && modeResolved ) tags.push_back( { "Experimental", palette.warning, false } );
	if ( mode ) {
		if ( modeResolved && !resolvedEngine.archTag.empty() ) {
			tags.push_back( { resolvedEngine.archTag, palette.textSecondary, false } );
		} else if ( mode->retail_win_arch ) {
			tags.push_back( { mode->retail_win_arch, palette.textSecondary, false } );
		}
	}
	if ( installation.modes.size() > 1 && !showModes && mode ) tags.push_back( { ModeLabel( mode ), palette.textSecondary, false } );
	if ( prefs && mode && mode->supports_mods && !prefs->mod.empty() ) tags.push_back( { "Mod: " + ModDisplayName( prefs->mod, mode ), palette.textSecondary, false } );
	if ( prefs && !prefs->map.empty() ) tags.push_back( { "Map: " + prefs->map, palette.textSecondary, false } );
	if ( prefs && prefs->skill >= 0 && prefs->skill <= 3 ) tags.push_back( { SkillDisplayName( prefs->skill ), palette.textSecondary, false } );
	if ( prefs && !prefs->renderer.empty() ) {
		tags.push_back( { DisplayRendererName( prefs->renderer ), palette.accent, false } );
	}
	if ( prefs && prefs->displayMode >= 0 && prefs->displayMode <= 2 ) {
		static const char *const kShortMode[] = { "Windowed", "Borderless", "Exclusive" };
		tags.push_back( { kShortMode[prefs->displayMode], palette.textSecondary, false } );
	}
	if ( prefs && prefs->displayIndex >= 0 ) {
		tags.push_back( { "Display " + std::to_string( prefs->displayIndex + 1 ), palette.textSecondary, false } );
	}
	if ( prefs && prefs->hdr >= 0 && prefs->hdr <= 2 ) {
		static const char *const kShortHdr[] = { "SDR", "HDR", "HDR Auto" };
		tags.push_back( { kShortHdr[prefs->hdr], prefs->hdr >= 1 ? palette.accent : palette.textSecondary, false } );
	}
	const float tagHeight = ui_.S( 21.0f );
	const float tagGap = ui_.S( 6.0f );
	auto tagsWidth = [&]() {
		float total = 0.0f;
		for ( const Tag &tag : tags ) total += ui_.PillWidth( tag.text, tagHeight, tag.dot ) + tagGap;
		return total;
	};
	while ( tags.size() > 1 && textWidth - tagsWidth() - ui_.S( 10.0f ) < ui_.S( 150.0f ) ) tags.pop_back();
	const gui::Typeface titleFace = ui_.Medium( 16.5f );
	const std::string fullTitle = DisplayName( installation );
	const std::string title = ui_.FitEnd( titleFace, fullTitle, std::max( textWidth - tagsWidth() - ui_.S( 10.0f ), ui_.S( 60.0f ) ) );
	const ImVec2 titleSize = ui_.Measure( titleFace, title );
	const float titleY = a.y + ui_.S( 16.0f );
	ui_.Text( draw, titleFace, ImVec2( textLeft, titleY ), WithAlpha( palette.text, dim ), title );
	float tagX = textLeft + titleSize.x + ui_.S( 10.0f );
	const float tagY = titleY + ( titleSize.y - tagHeight ) * 0.5f + ui_.S( 0.5f );
	for ( const Tag &tag : tags ) {
		const ImU32 color = WithAlpha( tag.color, unavailable ? 0.7f : 1.0f );
		tagX += ui_.Pill( draw, ImVec2( tagX, tagY ), tag.text, color, WithAlpha( tag.color, palette.dark ? 0.13f : 0.09f ),
			WithAlpha( tag.color, palette.dark ? 0.20f : 0.22f ), tagHeight, tag.dot ) + tagGap;
	}

	// The faint path underneath.
	const gui::Typeface pathFace = ui_.Regular( 13.0f );
	const std::string path = ui_.FitPath( pathFace, installation.rootUtf8, textWidth );
	const float pathY = a.y + ui_.S( 46.0f );
	const ImVec2 pathSize = ui_.Measure( pathFace, path );
	ui_.Text( draw, pathFace, ImVec2( textLeft, pathY ), WithAlpha( palette.textFaint, unavailable ? 0.8f : 1.0f ), path );
	const ImVec2 mouse = io.MousePos;
	if ( rowItself && mouse.x >= textLeft && mouse.x <= textLeft + std::max( pathSize.x, titleSize.x )
		&& mouse.y >= titleY && mouse.y <= pathY + pathSize.y && ImGui::IsItemHovered( ImGuiHoveredFlags_ForTooltip ) ) {
		std::string tip = fullTitle != GroupName( installation.group ) ? GroupName( installation.group ) + "\n" : "";
		tip += installation.rootUtf8;
		if ( !installation.detail.empty() ) tip += "\n" + installation.detail;
		if ( !installation.storeTitle.empty() && installation.storeTitle != fullTitle ) tip += " (\"" + installation.storeTitle + "\")";
		tip += "\n" + PlayedWhen( prefs ? prefs->lastPlayed : 0 );
		ui_.Tooltip( tip, 520.0f );
	}

	// Mode switch, play button and menu: submitted after the row so they win the mouse.
	if ( showModes ) {
		ImGui::SetCursorScreenPos( ImVec2( right - modeWidth, a.y + ( topHeight - modeHeight ) * 0.5f ) );
		if ( ui_.Segmented( "##modes", modeLabels, modeIndex, modeHeight, &modeEnabled, &modeTips ) ) {
			Prefs( installation.id ).mode = installation.modes[std::size_t( modeIndex )]->key;
			selectedId_ = installation.id;
			MarkDirty();
		}
	}
	ImGui::SetCursorScreenPos( playMin );
	bool playHovered = false;
	if ( ui_.Button( "##play", playLabel, playKind, playHeight, playWidth, playEnabled && !running, Icon::Play, playIcon,
			&playHovered ) ) {
		selectedId_ = installation.id;
		Launch( installation, mode, false );
	}
	if ( playHovered && !playTip.empty() && ImGui::IsItemHovered( ImGuiHoveredFlags_ForTooltip ) ) ui_.Tooltip( playTip );
	ImGui::SetCursorScreenPos( moreMin );
	const ImVec2 menuCorner( moreMin.x + moreSize, moreMin.y + moreSize + ui_.S( 6.0f ) );
	rowMenuAnchors_[installation.id] = ImVec4( menuCorner.x, menuCorner.y, moreMin.x, moreMin.y - ui_.S( 6.0f ) );
	if ( ui_.IconButton( "##more", Icon::More, moreSize, "More" ) ) {
		selectedId_ = installation.id;
		menuId_ = installation.id;
		menuAnchor_ = menuCorner;
		menuFlipY_ = moreMin.y - ui_.S( 6.0f );
		menuPivot_ = ImVec2( 1.0f, 0.0f );
		openMenu_ = true;
	}

	// Quick launch strip on the selected playable card: inline Mod, Map, and Skill pickers.
	if ( expanded && mode ) {
		const float stripTop = a.y + topHeight;
		draw->AddLine( ImVec2( a.x + ui_.S( 14.0f ), stripTop ), ImVec2( b.x - ui_.S( 14.0f ), stripTop ),
			palette.separator, ui_.S( 1.0f ) );

		const auto &mods = CachedMods( installation, mode );
		const bool showModPicker = mode->supports_mods && !mods.empty();
		const std::string activeMod = ( prefs && mode->supports_mods ) ? prefs->mod : std::string();
		const std::string activeMap = prefs ? prefs->map : std::string();
		const int activeSkill = prefs ? prefs->skill : -1;
		const std::string mapsKey = installation.id + "|" + mode->key + "|" + activeMod;
		const std::vector<std::string> *cachedMaps = nullptr;
		if ( options_.synchronousScan ) {
			cachedMaps = &CachedMaps( installation, mode, activeMod );
		} else {
			auto mapIt = mapsCache_.find( mapsKey );
			if ( mapIt != mapsCache_.end() ) cachedMaps = &mapIt->second;
		}

		ImGui::PushFont( fonts_->regular, 13.0f );
		ImGui::PushStyleVar( ImGuiStyleVar_FramePadding, ui_.S( 8.0f, 4.0f ) );
		const float comboH = ImGui::GetFrameHeight();
		const float stripY = stripTop + ( ui_.S( kSelectedRowExtra ) - comboH ) * 0.5f;
		const float stripGap = ui_.S( 10.0f );
		const float avail = std::max( ( b.x - ui_.S( 14.0f ) ) - textLeft, ui_.S( 160.0f ) );
		const float skillW = std::min( ui_.S( 138.0f ), avail * 0.28f );
		float remain = std::max( avail - skillW - stripGap, ui_.S( 100.0f ) );
		float modW = 0.0f;
		float mapW = remain;
		if ( showModPicker ) {
			modW = std::min( ui_.S( 220.0f ), remain * 0.48f );
			mapW = std::max( remain - modW - stripGap, ui_.S( 90.0f ) );
		}

		float cx = textLeft;
		if ( showModPicker ) {
			const std::string modPreview = activeMod.empty()
				? "Mod: Base game"
				: "Mod: " + ModDisplayName( activeMod, mode );
			ImGui::SetCursorScreenPos( ImVec2( cx, stripY ) );
			if ( BeginComboField( "##card-mod", ui_.FitEnd( ui_.Regular( 13.0f ), modPreview, modW - ui_.S( 28.0f ) ), modW ) ) {
				if ( ImGui::Selectable( "Base game (default)", activeMod.empty() ) ) {
					InstallationPrefs &p = Prefs( installation.id );
					SwitchModPreset( p, std::string() );
					MarkDirty();
				}
				for ( const std::string &m : mods ) {
					const std::string label = ModDisplayName( m, mode );
					if ( ImGui::Selectable( label.c_str(), activeMod == m ) ) {
						InstallationPrefs &p = Prefs( installation.id );
						SwitchModPreset( p, m );
						MarkDirty();
					}
				}
				ImGui::EndCombo();
			}
			cx += modW + stripGap;
		}

		{
			const std::string mapPreview = activeMap.empty()
				? ( ( cachedMaps && cachedMaps->empty() ) ? "Map: Menu" : "Map: Default (menu)" )
				: "Map: " + activeMap;
			ImGui::SetCursorScreenPos( ImVec2( cx, stripY ) );
			if ( BeginComboField( "##card-map", ui_.FitEnd( ui_.Regular( 13.0f ), mapPreview, mapW - ui_.S( 28.0f ) ), mapW ) ) {
				const auto &maps = CachedMaps( installation, mode, activeMod );
				if ( ImGui::Selectable( "Default (start at menu)", activeMap.empty() ) ) {
					InstallationPrefs &p = Prefs( installation.id );
					p.map.clear();
					SaveCurrentModPreset( p );
					MarkDirty();
				}
				for ( const std::string &mp : maps ) {
					if ( ImGui::Selectable( mp.c_str(), activeMap == mp ) ) {
						InstallationPrefs &p = Prefs( installation.id );
						p.map = mp;
						SaveCurrentModPreset( p );
						MarkDirty();
					}
				}
				ImGui::EndCombo();
			}
			cx += mapW + stripGap;
		}

		{
			const std::string skillPreview = std::string( "Skill: " ) + SkillDisplayName( activeSkill );
			ImGui::SetCursorScreenPos( ImVec2( cx, stripY ) );
			if ( BeginComboField( "##card-skill", ui_.FitEnd( ui_.Regular( 13.0f ), skillPreview, skillW - ui_.S( 28.0f ) ), skillW ) ) {
				for ( int s = -1; s <= 3; ++s ) {
					const char *label = ( s < 0 ) ? "Default" : SkillDisplayName( s );
					if ( ImGui::Selectable( label, activeSkill == s ) ) {
						InstallationPrefs &p = Prefs( installation.id );
						p.skill = s;
						SaveCurrentModPreset( p );
						MarkDirty();
					}
				}
				ImGui::EndCombo();
			}
		}

		ImGui::PopStyleVar();
		ImGui::PopFont();
	}
	ImGui::PopID();
}

void App::DrawSkeleton( ImDrawList *draw, ImVec2 min, float width )
{
	const gui::Palette &palette = ui_.palette;
	const float rowHeight = ui_.S( kRowHeight ), gap = ui_.S( kRowGap );
	for ( int i = 0; i < 4; ++i ) {
		const ImVec2 a( min.x, min.y + float( i ) * ( rowHeight + gap ) );
		const ImVec2 b( a.x + width, a.y + rowHeight );
		draw->AddRectFilled( a, b, palette.card, ui_.S( 14.0f ) );
		draw->AddRect( a, b, palette.cardBorder, ui_.S( 14.0f ), ui_.S( 1.0f ) );
		const float pulse = 0.5f + 0.5f * std::sin( time_ * 3.2f - float( i ) * 0.7f );
		const ImU32 shade = Mix( palette.skeleton, palette.skeletonShine, pulse );
		const ImVec2 icon( a.x + ui_.S( 13.0f ), a.y + ( rowHeight - ui_.S( 54.0f ) ) * 0.5f );
		draw->AddRectFilled( icon, ImVec2( icon.x + ui_.S( 54.0f ), icon.y + ui_.S( 54.0f ) ), shade, ui_.S( 12.0f ) );
		const float textLeft = icon.x + ui_.S( 70.0f );
		draw->AddRectFilled( ImVec2( textLeft, a.y + ui_.S( 20.0f ) ),
			ImVec2( textLeft + width * ( 0.26f + 0.05f * float( i % 2 ) ), a.y + ui_.S( 33.0f ) ), shade, ui_.S( 6.0f ) );
		draw->AddRectFilled( ImVec2( textLeft, a.y + ui_.S( 46.0f ) ),
			ImVec2( textLeft + width * ( 0.42f - 0.06f * float( i % 3 ) ), a.y + ui_.S( 57.0f ) ),
			Mix( shade, palette.card, 0.35f ), ui_.S( 6.0f ) );
		draw->AddRectFilled( ImVec2( b.x - ui_.S( 162.0f ), a.y + ( rowHeight - ui_.S( 38.0f ) ) * 0.5f ),
			ImVec2( b.x - ui_.S( 56.0f ), a.y + ( rowHeight + ui_.S( 38.0f ) ) * 0.5f ), shade, ui_.S( 19.0f ) );
	}
	ui_.animating = true;
}

void App::DrawEmpty( ImVec2 origin, ImVec2 size )
{
	ImDrawList *draw = ImGui::GetWindowDrawList();
	const gui::Palette &palette = ui_.palette;
	const bool searching = search_[0] != '\0' && !installations_.empty();
	const float column = std::min( size.x - ui_.S( 48.0f ), ui_.S( 460.0f ) );
	const float centerX = origin.x + size.x * 0.5f;
	float y = origin.y + std::max( size.y * 0.5f - ui_.S( 150.0f ), ui_.S( 24.0f ) );
	const float mark = ui_.S( 76.0f );
	if ( searching ) {
		const ImVec2 center( centerX, y + mark * 0.5f );
		draw->AddCircleFilled( center, mark * 0.5f, palette.iconPlate, 48 );
		gui::DrawIcon( draw, Icon::Search, center, mark * 0.46f, palette.textFaint, ui_.S( 2.2f ) );
	} else {
		ui_.Glow( draw, ImVec2( centerX, y + mark * 0.5f ), mark * 1.6f, WithAlpha( palette.accent, 0.5f ) );
		if ( appIcon_ ) {
			draw->AddImage( gui::TextureId( appIcon_ ), ImVec2( centerX - mark * 0.5f, y ), ImVec2( centerX + mark * 0.5f, y + mark ) );
		}
	}
	y += mark + ui_.S( 22.0f );
	const std::string heading = searching ? "No games match \xe2\x80\x9c" + std::string( search_ ) + "\xe2\x80\x9d" : "No games found yet";
	const gui::Typeface headingFace = ui_.Bold( 20.0f );
	const std::string fittedHeading = ui_.FitEnd( headingFace, heading, column );
	const ImVec2 headingSize = ui_.Measure( headingFace, fittedHeading );
	ui_.Text( draw, headingFace, ImVec2( centerX - headingSize.x * 0.5f, y ), palette.text, fittedHeading );
	y += headingSize.y + ui_.S( 10.0f );
	const std::string body = searching
		? "Try another word: a game's name, a store such as Steam or GOG, or part of its folder."
		: "fnTech2 looked in Steam, GOG, the usual game folders and the installers' registrations. "
		  "If your game is somewhere else, add its folder, or drop the folder on this window.";
	const gui::Typeface bodyFace = ui_.Regular( 14.0f );
	for ( const std::string &line : Words( body, ui_, bodyFace, column ) ) {
		const ImVec2 lineSize = ui_.Measure( bodyFace, line );
		ui_.Text( draw, bodyFace, ImVec2( centerX - lineSize.x * 0.5f, y ), palette.textSecondary, line );
		y += lineSize.y + ui_.S( 4.0f );
	}
	y += ui_.S( 18.0f );
	const float height = ui_.S( 40.0f );
	if ( searching ) {
		const float width = ui_.ButtonWidth( "Clear the search", height, true );
		ImGui::SetCursorScreenPos( ImVec2( centerX - width * 0.5f, y ) );
		if ( ui_.Button( "##empty-clear", "Clear the search", ButtonKind::Secondary, height, width, true, Icon::Close, true ) ) {
			search_[0] = '\0';
		}
		return;
	}
	const float addWidth = ui_.ButtonWidth( "Add a game folder", height, true );
	const float scanWidth = ui_.ButtonWidth( "Search again", height, true );
	float x = centerX - ( addWidth + scanWidth + ui_.S( 10.0f ) ) * 0.5f;
	ImGui::SetCursorScreenPos( ImVec2( x, y ) );
	if ( ui_.Button( "##empty-add", "Add a game folder", ButtonKind::Primary, height, addWidth, true, Icon::Folder, true ) ) {
		ShowFolderPicker();
	}
	x += addWidth + ui_.S( 10.0f );
	ImGui::SetCursorScreenPos( ImVec2( x, y ) );
	if ( ui_.Button( "##empty-scan", "Search again", ButtonKind::Secondary, height, scanWidth, !scanRunning_, Icon::Refresh, true ) ) {
		StartScan();
	}
}

void App::DrawFooter( float width, float y )
{
	ImDrawList *draw = ImGui::GetWindowDrawList();
	const gui::Palette &palette = ui_.palette;
	const float pad = ui_.S( kSidePadding );
	const float height = ui_.S( kFooterHeight );
	draw->AddLine( ImVec2( 0.0f, y ), ImVec2( width, y ), palette.separator, ui_.S( 1.0f ) );
	const gui::Typeface face = ui_.Regular( 12.5f );
	const float textY = y + ( height - ui_.Measure( face, "Ag" ).y ) * 0.5f;
	const float iconY = y + height * 0.5f;
	std::string engine;
	ImU32 engineColor = palette.textFaint;
	if ( engineFound_ ) {
		gui::DrawIcon( draw, Icon::Check, ImVec2( pad + ui_.S( 6.0f ), iconY ), ui_.S( 13.0f ), palette.success, ui_.S( 1.7f ) );
		std::string archList;
		for ( const EngineBinary &entry : binaries_.entries ) {
			if ( entry.client.empty() ) continue;
			if ( !archList.empty() ) archList += " + ";
			archList += BinaryArchLabel( entry.arch );
		}
		if ( binaries_.entries.size() > 1 && !archList.empty() ) {
			engine = std::string( "fnTech2 " FNTECH2_VERSION_STRING "  \xc2\xb7  " ) + archList + " auto-dispatch";
		} else {
			engine = std::string( "fnTech2 " FNTECH2_VERSION_STRING "  \xc2\xb7  " ) + fs::ToUtf8( enginePath_.filename() )
				+ ( !archList.empty() ? " (" + archList + ")" : "" );
		}
	} else {
		gui::DrawIcon( draw, Icon::Warning, ImVec2( pad + ui_.S( 6.0f ), iconY ), ui_.S( 14.0f ), palette.warning, ui_.S( 1.6f ) );
		engine = "fnTech2's engine was not found next to the launcher. Choose it in Settings.";
		engineColor = palette.warning;
	}
	const float engineX = pad + ui_.S( 18.0f );
	const std::string engineText = ui_.FitEnd( face, engine, width * 0.55f );
	ui_.Text( draw, face, ImVec2( engineX, textY ), engineColor, engineText );
	if ( !engineFound_ ) {
		ImGui::SetCursorScreenPos( ImVec2( engineX, y ) );
		if ( ImGui::InvisibleButton( "##engine-warning", ImVec2( ui_.Measure( face, engineText ).x, height ) ) ) openSettings_ = true;
		if ( ImGui::IsItemHovered() ) ImGui::SetMouseCursor( ImGuiMouseCursor_Hand );
	}

	std::string summary;
	if ( scanRunning_ ) {
		summary = "Checking " + std::to_string( progress_.probed.load() ) + " of " + std::to_string( progress_.candidates.load() )
			+ " places\xe2\x80\xa6";
	} else if ( scannedOnce_ ) {
		char seconds[32];
		std::snprintf( seconds, sizeof( seconds ), "%.1f", lastScanSeconds_ );
		summary = "Scanned " + std::to_string( progress_.probed.load() ) + " places in " + seconds + " s";
	}
	std::size_t hidden = 0;
	for ( const Installation &installation : installations_ ) {
		const InstallationPrefs *prefs = FindPrefs( installation.id );
		if ( prefs && prefs->hidden ) ++hidden;
	}
	float right = width - pad;
	if ( hidden ) {
		const std::string link = settings_.showHidden ? "Hide hidden games" : "Show " + Plural( hidden, "hidden game", "hidden games" );
		const gui::Typeface linkFace = ui_.Medium( 12.5f );
		const float linkWidth = ui_.Measure( linkFace, link ).x;
		right -= linkWidth;
		ImGui::SetCursorScreenPos( ImVec2( right, y ) );
		if ( ImGui::InvisibleButton( "##hidden-link", ImVec2( linkWidth, height ) ) ) {
			settings_.showHidden = !settings_.showHidden;
			MarkDirty();
		}
		const bool hovered = ImGui::IsItemHovered();
		if ( hovered ) ImGui::SetMouseCursor( ImGuiMouseCursor_Hand );
		ui_.Text( draw, linkFace, ImVec2( right, textY ), hovered ? palette.accentHover : palette.accent, link );
		right -= ui_.S( 18.0f );
	}
	if ( !summary.empty() ) {
		const float summaryWidth = ui_.Measure( face, summary ).x;
		if ( right - summaryWidth > engineX + ui_.Measure( face, engineText ).x + ui_.S( 24.0f ) ) {
			ui_.Text( draw, face, ImVec2( right - summaryWidth, textY ), palette.textFaint, summary );
		}
	}
}

bool App::MenuItem( const char *id, Icon icon, const std::string &label, bool enabled, bool danger )
{
	ImDrawList *draw = ImGui::GetWindowDrawList();
	const gui::Palette &palette = ui_.palette;
	const float height = ui_.S( 34.0f );
	const float width = std::max( ImGui::GetContentRegionAvail().x, ui_.S( 260.0f ) );
	const ImVec2 min = ImGui::GetCursorScreenPos();
	const bool clicked = ImGui::InvisibleButton( id, ImVec2( width, height ) ) && enabled;
	const bool hovered = ImGui::IsItemHovered() && enabled;
	if ( hovered ) {
		draw->AddRectFilled( min, ImVec2( min.x + width, min.y + height ),
			danger ? WithAlpha( palette.danger, 0.12f ) : palette.ghostActive, ui_.S( 8.0f ) );
		ImGui::SetMouseCursor( ImGuiMouseCursor_Hand );
	}
	const ImU32 color = !enabled ? palette.textDisabled : danger ? palette.danger : hovered ? palette.text : palette.textSecondary;
	gui::DrawIcon( draw, icon, ImVec2( min.x + ui_.S( 18.0f ), min.y + height * 0.5f ), ui_.S( 16.0f ), color, ui_.S( 1.6f ) );
	const gui::Typeface face = ui_.Regular( 14.0f );
	ui_.Text( draw, face, ImVec2( min.x + ui_.S( 38.0f ), min.y + ( height - ui_.Measure( face, label ).y ) * 0.5f ),
		!enabled ? palette.textDisabled : danger ? palette.danger : palette.text, label );
	if ( clicked ) ImGui::CloseCurrentPopup();
	return clicked;
}

void App::DrawRowMenu()
{
	if ( openMenu_ ) {
		ImGui::OpenPopup( "##row-menu" );
		ImGui::SetNextWindowPos( menuAnchor_, ImGuiCond_Always, menuPivot_ );
		openMenu_ = false;
	}
	ImGui::PushStyleVar( ImGuiStyleVar_WindowPadding, ui_.S( 6.0f, 6.0f ) );
	ImGui::PushStyleVar( ImGuiStyleVar_ItemSpacing, ui_.S( 0.0f, 1.0f ) );
	ImGui::PushStyleVar( ImGuiStyleVar_PopupRounding, ui_.S( 12.0f ) );
	if ( ImGui::BeginPopup( "##row-menu" ) ) {
		// Near the window's bottom edge the menu opens upward instead.
		const ImVec2 position = ImGui::GetWindowPos(), extent = ImGui::GetWindowSize();
		const ImVec2 display = ImGui::GetIO().DisplaySize;
		if ( position.y + extent.y > display.y - ui_.S( 8.0f ) && menuFlipY_ > 0.0f ) {
			ImGui::SetWindowPos( ImVec2( position.x, std::max( ui_.S( 8.0f ), menuFlipY_ - extent.y ) ) );
		}
		const Installation *found = FindInstallation( menuId_ );
		if ( !found ) {
			ImGui::CloseCurrentPopup();
		} else {
			const Installation installation = *found;
			ImDrawList *draw = ImGui::GetWindowDrawList();
			const gui::Typeface face = ui_.Medium( 12.5f );
			const ImVec2 at = ImGui::GetCursorScreenPos();
			const std::string heading = ui_.FitEnd( face, DisplayName( installation ), ui_.S( 240.0f ) );
			ui_.Text( draw, face, ImVec2( at.x + ui_.S( 12.0f ), at.y + ui_.S( 6.0f ) ), ui_.palette.textFaint, Upper( heading ) );
			ImGui::Dummy( ImVec2( ui_.S( 260.0f ), ui_.S( 28.0f ) ) );
			const bool canPlay = !installation.missing;
			for ( std::size_t i = 0; i < installation.modes.size(); ++i ) {
				const fntech2_game_profile_t *profile = installation.modes[i];
				const std::string label = installation.modes.size() > 1 ? "Play " + ModeLabel( profile ) : "Play";
				ImGui::PushID( int( i ) );
				if ( MenuItem( "##play", Icon::Play, label, canPlay && ResolveFor( installation, profile, false ) ) ) {
					Launch( installation, profile, false );
				}
				ImGui::PopID();
			}
#ifdef _WIN32
			// Windows gives the dedicated server a console window of its own;
			// elsewhere it would run unseen, with nowhere to type commands.
			if ( dedicatedFound_ ) {
				const fntech2_game_profile_t *mode = SelectedMode( installation );
				if ( mode && !mode->single_player_only ) {
					if ( MenuItem( "##server", Icon::Server, "Start a dedicated server",
							canPlay && ResolveFor( installation, mode, true ) ) ) {
						Launch( installation, mode, true );
					}
				}
			}
#endif
			ImGui::Separator();
			if ( MenuItem( "##open", Icon::Folder, "Open the game's folder", canPlay ) ) OpenFolder( installation.root );
			if ( MenuItem( "##copy-path", Icon::Copy, "Copy the folder's path" ) ) {
				SDL_SetClipboardText( installation.rootUtf8.c_str() );
				Notify( "Copied the folder's path.", 0 );
			}
			if ( MenuItem( "##copy-command", Icon::Command, "Copy the launch command", canPlay ) ) {
				stdfs::path engine;
				std::vector<std::string> arguments;
				std::string error;
				if ( BuildLaunch( installation, SelectedMode( installation ), false, engine, arguments, error ) ) {
					SDL_SetClipboardText( DisplayCommand( engine, arguments ).c_str() );
					Notify( "Copied a command that starts this game without the launcher.", 0 );
				} else {
					Notify( error, 2 );
				}
			}
			ImGui::Separator();
			if ( MenuItem( "##edit", Icon::Edit, "Name, mod and options\xe2\x80\xa6" ) ) {
				edit_ = EditState();
					edit_.id = installation.id;
				openEdit_ = true;
			}
			const InstallationPrefs *prefs = FindPrefs( installation.id );
			if ( prefs && prefs->hidden ) {
				if ( MenuItem( "##show", Icon::Show, "Show in the list" ) ) {
					Prefs( installation.id ).hidden = false;
					MarkDirty();
				}
			} else if ( MenuItem( "##hide", Icon::Hide, "Hide from the list" ) ) {
				Prefs( installation.id ).hidden = true;
				MarkDirty();
				Notify( DisplayName( installation ) + " is hidden. Show it again from the bottom of the window.", 0 );
			}
			if ( installation.manual ) {
				if ( MenuItem( "##remove", Icon::Trash, "Remove from the list", true, true ) ) RemoveManual( installation );
			}
		}
		ImGui::EndPopup();
	}
	ImGui::PopStyleVar( 3 );
}

void App::DrawSortMenu()
{
	ImGui::PushStyleVar( ImGuiStyleVar_WindowPadding, ui_.S( 6.0f, 6.0f ) );
	ImGui::PushStyleVar( ImGuiStyleVar_ItemSpacing, ui_.S( 0.0f, 1.0f ) );
	ImGui::PushStyleVar( ImGuiStyleVar_PopupRounding, ui_.S( 12.0f ) );
	if ( ImGui::BeginPopup( "##sort-menu" ) ) {
		ImDrawList *draw = ImGui::GetWindowDrawList();
		const ImVec2 at = ImGui::GetCursorScreenPos();
		ui_.Text( draw, ui_.Medium( 12.5f ), ImVec2( at.x + ui_.S( 12.0f ), at.y + ui_.S( 6.0f ) ), ui_.palette.textFaint, "SORT BY" );
		ImGui::Dummy( ImVec2( ui_.S( 260.0f ), ui_.S( 28.0f ) ) );
		const char *labels[] = { "Name", "Recently played", "Location" };
		for ( int i = 0; i < 3; ++i ) {
			ImGui::PushID( i );
			const bool current = int( settings_.sort ) == i;
			if ( MenuItem( "##order", current ? Icon::Check : Icon::Sort, labels[i] ) ) {
				settings_.sort = SortOrder( i );
				MarkDirty();
			}
			ImGui::PopID();
		}
		ImGui::Separator();
		if ( MenuItem( "##unavailable", settings_.showUnavailable ? Icon::Check : Icon::Hide,
				"Show games this build can't start" ) ) {
			settings_.showUnavailable = !settings_.showUnavailable;
			MarkDirty();
		}
		if ( MenuItem( "##hidden", settings_.showHidden ? Icon::Check : Icon::Hide, "Show hidden games" ) ) {
			settings_.showHidden = !settings_.showHidden;
			MarkDirty();
		}
		ImGui::EndPopup();
	}
	ImGui::PopStyleVar( 3 );
}

bool App::BeginComboField( const char *id, const std::string &preview, float width )
{
	// ImGui's arrow box replaced by a chevron inside the field.
	ImDrawList *draw = ImGui::GetWindowDrawList();
	const ImVec2 min = ImGui::GetCursorScreenPos();
	const float height = ImGui::GetFrameHeight();
	ImGui::SetNextItemWidth( width );
	const bool open = ImGui::BeginCombo( id, preview.c_str(), ImGuiComboFlags_NoArrowButton | ImGuiComboFlags_HeightLarge );
	gui::DrawIcon( draw, open ? Icon::ChevronRight : Icon::ChevronDown,
		ImVec2( min.x + width - ui_.S( 20.0f ), min.y + height * 0.5f ), ui_.S( 14.0f ), ui_.palette.textSecondary, ui_.S( 1.6f ) );
	return open;
}

void App::DrawEditDialog()
{
	const Installation *found = FindInstallation( edit_.id );
	if ( openEdit_ ) {
		openEdit_ = false;
		if ( found ) {
			const InstallationPrefs *prefs = FindPrefs( found->id );
			std::snprintf( edit_.name, sizeof( edit_.name ), "%s", prefs ? prefs->name.c_str() : "" );
			std::snprintf( edit_.arguments, sizeof( edit_.arguments ), "%s", prefs ? prefs->arguments.c_str() : "" );
			edit_.mod = prefs ? prefs->mod : "";
			edit_.map = prefs ? prefs->map : "";
			edit_.skill = prefs ? prefs->skill : -1;
			edit_.displayMode = prefs ? prefs->displayMode : -1;
			edit_.displayIndex = prefs ? prefs->displayIndex : -1;
			edit_.noborder = prefs ? prefs->noborder : -1;
			edit_.renderer = prefs ? prefs->renderer : "";
			edit_.resolution = prefs ? prefs->resolution : "";
			edit_.centerWindow = prefs ? prefs->centerWindow : -1;
			edit_.hdr = prefs ? prefs->hdr : -1;
			edit_.displayLabels = EnumerateLauncherDisplays();
			edit_.useCompanionModule = prefs ? prefs->useCompanionModule : false;
			edit_.companionModuleDir = prefs ? prefs->companionModuleDir : "";
			const fntech2_game_profile_t *mode = SelectedMode( *found );
			edit_.mode = 0;
			for ( std::size_t i = 0; i < found->modes.size(); ++i ) {
				if ( found->modes[i] == mode ) edit_.mode = int( i );
			}
			edit_.mods = CachedMods( *found, mode );
			edit_.maps = CachedMaps( *found, mode, edit_.mod );
			edit_.companionModules = CachedCompanionModules( mode );
			edit_.mapsForMod = edit_.mod;
			edit_.loadedForProfile = mode;
			edit_.previewResolveKey.clear();
			ImGui::OpenPopup( "##edit" );
		}
	}
	const gui::Palette &palette = ui_.palette;
	const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
	ImGui::SetNextWindowPos( center, ImGuiCond_Always, ImVec2( 0.5f, 0.5f ) );
	ImGui::SetNextWindowSize( ImVec2( std::min( ui_.S( 580.0f ), ImGui::GetIO().DisplaySize.x - ui_.S( 32.0f ) ), 0.0f ) );
	if ( !ImGui::BeginPopupModal( "##edit", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize
			| ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings ) ) {
		return;
	}
	if ( !found ) {
		ImGui::CloseCurrentPopup();
		ImGui::EndPopup();
		return;
	}
	const Installation installation = *found;
	ImDrawList *draw = ImGui::GetWindowDrawList();
	const float width = ImGui::GetContentRegionAvail().x;
	// Heading: icon, name and where it lives.
	{
		const ImVec2 at = ImGui::GetCursorScreenPos();
		const float iconSize = ui_.S( 44.0f );
		const fntech2_game_profile_t *mode = installation.modes.empty() ? nullptr
			: installation.modes[std::size_t( std::clamp( edit_.mode, 0, int( installation.modes.size() ) - 1 ) )];
		if ( SDL_Texture *texture = IconTexture( mode, iconSize * ImGui::GetIO().DisplayFramebufferScale.x ) ) {
			draw->AddImageRounded( gui::TextureId( texture ), at, ImVec2( at.x + iconSize, at.y + iconSize ),
				ImVec2( 0.0f, 0.0f ), ImVec2( 1.0f, 1.0f ), IM_COL32( 255, 255, 255, 255 ), ui_.S( 10.0f ) );
		}
		const float textX = at.x + iconSize + ui_.S( 14.0f );
		ui_.Text( draw, ui_.Bold( 18.0f ), ImVec2( textX, at.y + ui_.S( 1.0f ) ), palette.text,
			ui_.FitEnd( ui_.Bold( 18.0f ), GroupName( installation.group ), width - iconSize - ui_.S( 14.0f ) ) );
		const std::string where = std::string( StoreName( installation.store ) ) + "  \xc2\xb7  " + installation.rootUtf8;
		ui_.Text( draw, ui_.Regular( 13.0f ), ImVec2( textX, at.y + ui_.S( 26.0f ) ), palette.textFaint,
			ui_.FitPath( ui_.Regular( 13.0f ), where, width - iconSize - ui_.S( 14.0f ) ) );
		ImGui::Dummy( ImVec2( width, iconSize + ui_.S( 12.0f ) ) );
	}
	auto label = [&]( const char *text ) {
		ImGui::Dummy( ImVec2( 0.0f, ui_.S( 4.0f ) ) );
		const ImVec2 at = ImGui::GetCursorScreenPos();
		ui_.Text( draw, ui_.Medium( 13.0f ), at, palette.textSecondary, text );
		ImGui::Dummy( ImVec2( 0.0f, ui_.Measure( ui_.Medium( 13.0f ), text ).y + ui_.S( 2.0f ) ) );
	};
	ImGui::PushFont( fonts_->regular, 14.0f );
	label( "Name in the list" );
	ImGui::SetNextItemWidth( width );
	ImGui::InputTextWithHint( "##name", GroupName( installation.group ).c_str(), edit_.name, sizeof( edit_.name ) );
	const fntech2_game_profile_t *editProfile = installation.modes.empty() ? nullptr
		: installation.modes[std::size_t( std::clamp( edit_.mode, 0, int( installation.modes.size() ) - 1 ) )];
	if ( installation.modes.size() > 1 ) {
		label( "Game mode" );
		std::vector<std::string> labels;
		std::vector<bool> enabled;
		std::vector<std::string> tips;
		for ( const fntech2_game_profile_t *profile : installation.modes ) {
			labels.push_back( ModeLabel( profile ) );
			std::string reason;
			const bool ok = ResolveFor( installation, profile, false, nullptr, &reason );
			tips.push_back( reason );
			enabled.push_back( ok );
		}
		ui_.Segmented( "##edit-mode", labels, edit_.mode, ui_.S( 34.0f ), &enabled, &tips );
		editProfile = installation.modes[std::size_t( std::clamp( edit_.mode, 0, int( installation.modes.size() ) - 1 ) )];
	}
	if ( edit_.loadedForProfile != editProfile ) {
		edit_.loadedForProfile = editProfile;
		edit_.mods = CachedMods( installation, editProfile );
		if ( !edit_.mod.empty() &&
		     std::find( edit_.mods.begin(), edit_.mods.end(), edit_.mod ) == edit_.mods.end() ) {
			edit_.mod.clear();
		}
		edit_.maps = CachedMaps( installation, editProfile, edit_.mod );
		edit_.mapsForMod = edit_.mod;
		edit_.companionModules = CachedCompanionModules( editProfile );
		edit_.previewResolveKey.clear();
	}
	if ( editProfile && editProfile->supports_mods ) {
		label( "Mod" );
		const std::string current = edit_.mod.empty() ? "None: play the game itself" : ModDisplayName( edit_.mod, editProfile );
		if ( BeginComboField( "##mod", current, width ) ) {
			if ( ImGui::Selectable( "None: play the game itself", edit_.mod.empty() ) ) edit_.mod.clear();
			for ( const std::string &mod : edit_.mods ) {
				const std::string text = ModDisplayName( mod, editProfile );
				if ( ImGui::Selectable( text.c_str(), edit_.mod == mod ) ) edit_.mod = mod;
			}
			ImGui::EndCombo();
		}
		if ( edit_.mods.empty() ) {
			ImGui::PushStyleColor( ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4( palette.textFaint ) );
			ImGui::TextUnformatted( "No mod folders were found beside this game's data." );
			ImGui::PopStyleColor();
		}
	} else {
		edit_.mod.clear();
	}
	if ( edit_.mapsForMod != edit_.mod ) {
		const InstallationPrefs *savedPrefs = FindPrefs( installation.id );
		if ( savedPrefs && edit_.mod == savedPrefs->mod ) {
			edit_.map = savedPrefs->map;
			edit_.skill = savedPrefs->skill;
			edit_.displayMode = savedPrefs->displayMode;
			edit_.displayIndex = savedPrefs->displayIndex;
			edit_.noborder = savedPrefs->noborder;
			edit_.renderer = savedPrefs->renderer;
			edit_.resolution = savedPrefs->resolution;
			edit_.centerWindow = savedPrefs->centerWindow;
			edit_.hdr = savedPrefs->hdr;
			std::snprintf( edit_.arguments, sizeof( edit_.arguments ), "%s", savedPrefs->arguments.c_str() );
			edit_.useCompanionModule = savedPrefs->useCompanionModule;
			edit_.companionModuleDir = savedPrefs->companionModuleDir;
		} else if ( savedPrefs ) {
			const auto it = savedPrefs->modPresets.find( edit_.mod );
			if ( it != savedPrefs->modPresets.end() ) {
				edit_.map = it->second.map;
				edit_.skill = it->second.skill;
				edit_.displayMode = it->second.displayMode;
				edit_.displayIndex = it->second.displayIndex;
				edit_.noborder = it->second.noborder;
				edit_.renderer = it->second.renderer;
				edit_.resolution = it->second.resolution;
				edit_.centerWindow = it->second.centerWindow;
				edit_.hdr = it->second.hdr;
				std::snprintf( edit_.arguments, sizeof( edit_.arguments ), "%s", it->second.arguments.c_str() );
				edit_.useCompanionModule = it->second.useCompanionModule;
				edit_.companionModuleDir = it->second.companionModuleDir;
			} else {
				edit_.map.clear();
				edit_.skill = -1;
				edit_.arguments[0] = '\0';
				edit_.useCompanionModule = false;
				edit_.companionModuleDir.clear();
			}
		} else {
			edit_.map.clear();
			edit_.skill = -1;
			edit_.arguments[0] = '\0';
			edit_.useCompanionModule = false;
			edit_.companionModuleDir.clear();
		}
		edit_.maps = CachedMaps( installation, editProfile, edit_.mod );
		edit_.mapsForMod = edit_.mod;
		edit_.previewResolveKey.clear();
	}
	if ( editProfile &&
	     editProfile->module_abi != FNTECH2_MODULE_ABI_QUAKEC &&
	     editProfile->module_abi != FNTECH2_MODULE_ABI_QUAKEC_QW &&
	     editProfile->module_abi != FNTECH2_MODULE_ABI_HEXENC &&
	     editProfile->module_abi != FNTECH2_MODULE_ABI_HEXENC_HW &&
	     editProfile->module_abi != FNTECH2_MODULE_ABI_DAIKATANA &&
	     editProfile->module_abi != FNTECH2_MODULE_ABI_ANACHRONOX &&
	     editProfile->module_abi != FNTECH2_MODULE_ABI_SOF ) {
		label( "Game module (engine-only Companion GPL Manager)" );
		std::string modSelLabel = "Retail module in game folder (default)";
		if ( edit_.useCompanionModule && !edit_.companionModuleDir.empty() ) {
			modSelLabel = "Companion GPL: " + edit_.companionModuleDir;
			for ( const CompanionGplModule &cm : edit_.companionModules ) {
				if ( fs::ToUtf8( cm.searchDir ) == edit_.companionModuleDir ) {
					modSelLabel = "Companion GPL: " + cm.label;
					break;
				}
			}
		}
		if ( BeginComboField( "##edit-companion", ui_.FitEnd( ui_.Regular( 13.0f ), modSelLabel, width - ui_.S( 28.0f ) ), width ) ) {
			if ( ImGui::Selectable( "Retail module in game folder (default)", !edit_.useCompanionModule ) ) {
				edit_.useCompanionModule = false;
				edit_.companionModuleDir.clear();
			}
			for ( const CompanionGplModule &cm : edit_.companionModules ) {
				const std::string dirUtf8 = fs::ToUtf8( cm.searchDir );
				const bool selected = edit_.useCompanionModule && edit_.companionModuleDir == dirUtf8;
				if ( ImGui::Selectable( ( "Companion GPL: " + cm.label ).c_str(), selected ) ) {
					edit_.useCompanionModule = true;
					edit_.companionModuleDir = dirUtf8;
				}
			}
			ImGui::EndCombo();
		}
		if ( edit_.companionModules.empty() ) {
			ImGui::PushStyleColor( ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4( palette.textFaint ) );
			ImGui::TextWrapped( "fnTech2 ships engine-only. Place user-supplied or Yamagi GPL modules in FNTECH2_GAMELIB_DIR or ~/.local/share/fntech2/modules/ to run 64-bit companion modules with isolated save slots." );
			ImGui::PopStyleColor();
		}
	}
	{
		const float halfGap = ui_.S( 10.0f );
		const float mapWidth = width * 0.65f - halfGap * 0.5f;
		const float skillWidth = width - mapWidth - halfGap;
		label( "Startup map and skill" );
		const ImVec2 rowPos = ImGui::GetCursorScreenPos();
		const std::string mapCurrent = edit_.map.empty() ? "Default (start at menu)" : edit_.map;
		if ( BeginComboField( "##edit-map", mapCurrent, mapWidth ) ) {
			if ( ImGui::Selectable( "Default (start at menu)", edit_.map.empty() ) ) edit_.map.clear();
			for ( const std::string &mp : edit_.maps ) {
				if ( ImGui::Selectable( mp.c_str(), edit_.map == mp ) ) edit_.map = mp;
			}
			ImGui::EndCombo();
		}
		ImGui::SetCursorScreenPos( ImVec2( rowPos.x + mapWidth + halfGap, rowPos.y ) );
		if ( BeginComboField( "##edit-skill", SkillDisplayName( edit_.skill ), skillWidth ) ) {
			for ( int s = -1; s <= 3; ++s ) {
				if ( ImGui::Selectable( SkillDisplayName( s ), edit_.skill == s ) ) edit_.skill = s;
			}
			ImGui::EndCombo();
		}
	}
	{
		const float gap = ui_.S( 10.0f );
		const float modeWidth = width * 0.34f - gap * 0.67f;
		const float monWidth = width * 0.36f - gap * 0.67f;
		const float borderWidth = width - modeWidth - monWidth - gap * 2.0f;
		const bool hasDisplayOverrides = ( edit_.displayMode >= 0 || edit_.displayIndex >= 0 ||
			edit_.noborder >= 0 || !edit_.renderer.empty() || !edit_.resolution.empty() ||
			edit_.centerWindow >= 0 || edit_.hdr >= 0 );
		ImGui::Dummy( ImVec2( 0.0f, ui_.S( 4.0f ) ) );
		const ImVec2 headingAt = ImGui::GetCursorScreenPos();
		const gui::Typeface headingFace = ui_.Medium( 13.0f );
		const char *headingText = "Display mode, monitor, and window frame";
		const float headingH = ui_.Measure( headingFace, headingText ).y;
		const float resetH = ui_.S( 24.0f );
		const float rowHeadH = hasDisplayOverrides ? std::max( headingH, resetH ) : headingH;
		ui_.Text( draw, headingFace, ImVec2( headingAt.x, headingAt.y + ( rowHeadH - headingH ) * 0.5f ),
			palette.textSecondary, headingText );
		if ( hasDisplayOverrides ) {
			const float resetW = ui_.ButtonWidth( "Reset display overrides", resetH, true );
			ImGui::SetCursorScreenPos( ImVec2( headingAt.x + width - resetW,
				headingAt.y + ( rowHeadH - resetH ) * 0.5f ) );
			if ( ui_.Button( "##reset-display-overrides", "Reset display overrides", ButtonKind::Subtle,
					resetH, resetW, true, Icon::Refresh, true ) ) {
				edit_.displayMode = -1;
				edit_.displayIndex = -1;
				edit_.noborder = -1;
				edit_.renderer.clear();
				edit_.resolution.clear();
				edit_.centerWindow = -1;
				edit_.hdr = -1;
			}
		}
		ImGui::SetCursorScreenPos( ImVec2( headingAt.x, headingAt.y + rowHeadH + ui_.S( 4.0f ) ) );
		const ImVec2 rowPos = ImGui::GetCursorScreenPos();
		if ( BeginComboField( "##edit-display-mode",
				ui_.FitEnd( ui_.Regular( 13.0f ), DisplayModeName( edit_.displayMode ), modeWidth - ui_.S( 28.0f ) ),
				modeWidth ) ) {
			for ( int m = -1; m <= 2; ++m ) {
				if ( ImGui::Selectable( DisplayModeName( m ), edit_.displayMode == m ) ) edit_.displayMode = m;
			}
			ImGui::EndCombo();
		}
		ImGui::SetCursorScreenPos( ImVec2( rowPos.x + modeWidth + gap, rowPos.y ) );
		std::string monPreview = "Engine default";
		if ( edit_.displayIndex >= 0 ) {
			if ( std::size_t( edit_.displayIndex ) < edit_.displayLabels.size() ) {
				monPreview = edit_.displayLabels[std::size_t( edit_.displayIndex )];
			} else {
				monPreview = "Display " + std::to_string( edit_.displayIndex + 1 );
			}
		}
		if ( BeginComboField( "##edit-display-index",
				ui_.FitEnd( ui_.Regular( 13.0f ), monPreview, monWidth - ui_.S( 28.0f ) ),
				monWidth ) ) {
			if ( ImGui::Selectable( "Engine default", edit_.displayIndex < 0 ) ) edit_.displayIndex = -1;
			for ( std::size_t di = 0; di < edit_.displayLabels.size(); ++di ) {
				if ( ImGui::Selectable( edit_.displayLabels[di].c_str(), edit_.displayIndex == int( di ) ) ) {
					edit_.displayIndex = int( di );
				}
			}
			if ( edit_.displayIndex >= int( edit_.displayLabels.size() ) ) {
				const std::string saved = "Display " + std::to_string( edit_.displayIndex + 1 ) + " (disconnected)";
				if ( ImGui::Selectable( saved.c_str(), true ) ) {}
			}
			ImGui::EndCombo();
		}
		ImGui::SetCursorScreenPos( ImVec2( rowPos.x + modeWidth + monWidth + gap * 2.0f, rowPos.y ) );
		const bool fullscreenSelected = ( edit_.displayMode > 0 );
		ImGui::BeginDisabled( fullscreenSelected );
		const std::string borderPreview = fullscreenSelected ? "Fullscreen" : DisplayBorderName( edit_.noborder );
		if ( BeginComboField( "##edit-noborder",
				ui_.FitEnd( ui_.Regular( 13.0f ), borderPreview, borderWidth - ui_.S( 28.0f ) ),
				borderWidth ) ) {
			for ( int nb = -1; nb <= 1; ++nb ) {
				if ( ImGui::Selectable( DisplayBorderName( nb ), edit_.noborder == nb ) ) edit_.noborder = nb;
			}
			ImGui::EndCombo();
		}
		ImGui::EndDisabled();
	}
	{
		const float gap = ui_.S( 10.0f );
		const float usable = width - gap * 3.0f;
		const float rendWidth = usable * 0.23f;
		const float resWidth = usable * 0.24f;
		const float centerWidth = usable * 0.27f;
		const float hdrWidth = usable - rendWidth - resWidth - centerWidth;
		const bool fullscreenSelected = ( edit_.displayMode > 0 );
		label( "Renderer, window size, centering, and HDR" );
		const ImVec2 rowPos = ImGui::GetCursorScreenPos();
		if ( BeginComboField( "##edit-renderer",
				ui_.FitEnd( ui_.Regular( 13.0f ), DisplayRendererName( edit_.renderer ), rendWidth - ui_.S( 28.0f ) ),
				rendWidth ) ) {
			if ( ImGui::Selectable( "Engine default", edit_.renderer.empty() ) ) edit_.renderer.clear();
			if ( ImGui::Selectable( "OpenGL", edit_.renderer == "opengl" ) ) edit_.renderer = "opengl";
			if ( ImGui::Selectable( "Vulkan", edit_.renderer == "vulkan" ) ) edit_.renderer = "vulkan";
			ImGui::EndCombo();
		}
		ImGui::SetCursorScreenPos( ImVec2( rowPos.x + rendWidth + gap, rowPos.y ) );
		ImGui::BeginDisabled( fullscreenSelected );
		const std::string resPreview = fullscreenSelected
			? "Fullscreen"
			: ( edit_.resolution.empty() ? "Engine default" : edit_.resolution );
		if ( BeginComboField( "##edit-resolution",
				ui_.FitEnd( ui_.Regular( 13.0f ), resPreview, resWidth - ui_.S( 28.0f ) ),
				resWidth ) ) {
			static const char *const kResolutions[] = {
				"1280x720", "1366x768", "1600x900", "1920x1080", "2560x1440", "3440x1440", "3840x2160"
			};
			if ( ImGui::Selectable( "Engine default", edit_.resolution.empty() ) ) edit_.resolution.clear();
			bool listed = edit_.resolution.empty();
			for ( const char *res : kResolutions ) {
				const bool selected = ( edit_.resolution == res );
				if ( selected ) listed = true;
				if ( ImGui::Selectable( res, selected ) ) edit_.resolution = res;
			}
			if ( !listed ) {
				if ( ImGui::Selectable( edit_.resolution.c_str(), true ) ) {}
			}
			ImGui::EndCombo();
		}
		ImGui::SetCursorScreenPos( ImVec2( rowPos.x + rendWidth + resWidth + gap * 2.0f, rowPos.y ) );
		const std::string centerPreview = fullscreenSelected ? "Fullscreen" : DisplayCenterName( edit_.centerWindow );
		if ( BeginComboField( "##edit-center",
				ui_.FitEnd( ui_.Regular( 13.0f ), centerPreview, centerWidth - ui_.S( 28.0f ) ),
				centerWidth ) ) {
			for ( int cw = -1; cw <= 1; ++cw ) {
				if ( ImGui::Selectable( DisplayCenterName( cw ), edit_.centerWindow == cw ) ) edit_.centerWindow = cw;
			}
			ImGui::EndCombo();
		}
		ImGui::EndDisabled();
		ImGui::SetCursorScreenPos( ImVec2( rowPos.x + rendWidth + resWidth + centerWidth + gap * 3.0f, rowPos.y ) );
		if ( BeginComboField( "##edit-hdr",
				ui_.FitEnd( ui_.Regular( 13.0f ), DisplayHdrName( edit_.hdr ), hdrWidth - ui_.S( 28.0f ) ),
				hdrWidth ) ) {
			for ( int h = -1; h <= 2; ++h ) {
				if ( ImGui::Selectable( DisplayHdrName( h ), edit_.hdr == h ) ) edit_.hdr = h;
			}
			ImGui::EndCombo();
		}
	}
	label( "Extra command line" );
	ImGui::SetNextItemWidth( width );
	ImGui::InputTextWithHint( "##arguments", "For example: +set vid_fullscreen 0 +connect example.com", edit_.arguments,
		sizeof( edit_.arguments ) );

	// What will run, checked the way the launch itself checks it.
	// Cache the disk-touching engine & homedir probes across frames so the edit
	// modal does zero filesystem I/O while idle or while typing command arguments.
	const std::string resolveKey = std::string( editProfile && editProfile->key ? editProfile->key : "" ) + "|"
		+ edit_.mod + "|" + ( edit_.useCompanionModule ? "1" : "0" ) + "|" + edit_.companionModuleDir;
	if ( edit_.previewResolveKey != resolveKey ) {
		edit_.previewResolveKey = resolveKey;
		ResolvedEngine previewResolved;
		const stdfs::path previewCompanion = ( edit_.useCompanionModule && !edit_.companionModuleDir.empty() )
			? fs::FromUtf8( edit_.companionModuleDir ) : stdfs::path();
		ResolveEngineFor( binaries_, editProfile, &installation, edit_.mod, false, &previewResolved, nullptr, previewCompanion );
		edit_.previewEngine = !previewResolved.executable.empty() ? previewResolved.executable : enginePath_;
		edit_.previewHomePath.clear();
		const stdfs::path previewUserHome = UserModsHomeDir( editProfile );
		if ( edit_.useCompanionModule && !edit_.companionModuleDir.empty() ) {
			edit_.previewHomePath = fs::ToUtf8( IsolatedCompanionHomeDir( previewUserHome, editProfile, edit_.mod ) );
		} else if ( !edit_.mod.empty() && !previewUserHome.empty() &&
		            fs::IsDirectory( previewUserHome / fs::FromUtf8( edit_.mod ) ) &&
		            fs::FindChild( installation.root, edit_.mod.c_str() ).empty() ) {
			edit_.previewHomePath = fs::ToUtf8( previewUserHome );
		}
	}
	const stdfs::path &previewEngine = edit_.previewEngine;
	LaunchRequest request;
	request.engine = previewEngine;
	request.profile = editProfile;
	request.basePath = installation.rootUtf8;
	request.mod = edit_.mod;
	request.map = edit_.map;
	request.skill = edit_.skill;
	request.displayMode = edit_.displayMode;
	request.displayIndex = edit_.displayIndex;
	request.noborder = edit_.noborder;
	request.renderer = edit_.renderer;
	request.resolution = edit_.resolution;
	request.centerWindow = edit_.centerWindow;
	request.hdr = edit_.hdr;
	request.arguments = edit_.arguments;
	if ( edit_.useCompanionModule && !edit_.companionModuleDir.empty() ) {
		request.gameLibPath = edit_.companionModuleDir;
	}
	request.homePath = edit_.previewHomePath;
	std::vector<std::string> arguments;
	std::string error;
	const bool valid = BuildArguments( request, arguments, &error );
	label( "Launch command" );
	{
		const std::string command = valid ? DisplayCommand( previewEngine, arguments ) : error;
		const gui::Typeface face = ui_.Regular( 12.5f );
		const float boxWidth = width;
		const float innerWidth = boxWidth - ui_.S( 52.0f );
		if ( edit_.cachedCmdText != command ||
			std::fabs( edit_.cachedCmdWidth - innerWidth ) > 0.5f ||
			std::fabs( edit_.cachedCmdScale - scale_ ) > 1e-4f ) {
			edit_.cachedCmdLines = WrapAnywhere( command, ui_, face, innerWidth );
			edit_.cachedCmdText = command;
			edit_.cachedCmdWidth = innerWidth;
			edit_.cachedCmdScale = scale_;
		}
		const std::vector<std::string> &lines = edit_.cachedCmdLines;
		const float lineHeight = ui_.Measure( face, "Ag" ).y + ui_.S( 2.0f );
		const ImVec2 at = ImGui::GetCursorScreenPos();
		const float boxHeight = std::max( float( lines.size() ) * lineHeight + ui_.S( 20.0f ), ui_.S( 44.0f ) );
		draw->AddRectFilled( at, ImVec2( at.x + boxWidth, at.y + boxHeight ), palette.field, ui_.S( 9.0f ) );
		draw->AddRect( at, ImVec2( at.x + boxWidth, at.y + boxHeight ), valid ? palette.fieldBorder : WithAlpha( palette.danger, 0.6f ),
			ui_.S( 9.0f ), ui_.S( 1.0f ) );
		float y = at.y + ui_.S( 10.0f );
		for ( const std::string &text : lines ) {
			ui_.Text( draw, face, ImVec2( at.x + ui_.S( 12.0f ), y ), valid ? palette.textSecondary : palette.danger, text );
			y += lineHeight;
		}
		if ( valid ) {
			ImGui::SetCursorScreenPos( ImVec2( at.x + boxWidth - ui_.S( 38.0f ), at.y + ui_.S( 6.0f ) ) );
			if ( ui_.IconButton( "##copy-command", Icon::Copy, ui_.S( 32.0f ), "Copy the command" ) ) {
				SDL_SetClipboardText( command.c_str() );
				Notify( "Copied the launch command.", 0 );
			}
		}
		ImGui::SetCursorScreenPos( ImVec2( at.x, at.y + boxHeight ) );
		ImGui::Dummy( ImVec2( boxWidth, ui_.S( 2.0f ) ) );
	}
	if ( !installation.verified ) {
		ImGui::Dummy( ImVec2( 0.0f, ui_.S( 4.0f ) ) );
		const ImVec2 at = ImGui::GetCursorScreenPos();
		gui::DrawIcon( draw, Icon::Warning, ImVec2( at.x + ui_.S( 8.0f ), at.y + ui_.S( 9.0f ) ), ui_.S( 15.0f ), palette.warning, ui_.S( 1.5f ) );
		ui_.Text( draw, ui_.Regular( 13.0f ), ImVec2( at.x + ui_.S( 24.0f ), at.y ), palette.warning,
			"fnTech2 could not confirm this folder holds the game's retail data." );
		ImGui::Dummy( ImVec2( 0.0f, ui_.S( 20.0f ) ) );
	}
	ImGui::PopFont();

	// Buttons.
	ImGui::Dummy( ImVec2( 0.0f, ui_.S( 10.0f ) ) );
	const float height = ui_.S( 38.0f );
	const ImVec2 row = ImGui::GetCursorScreenPos();
	if ( installation.manual ) {
		const float removeWidth = ui_.ButtonWidth( "Remove", height, true );
		if ( ui_.Button( "##edit-remove", "Remove", ButtonKind::Danger, height, removeWidth, true, Icon::Trash, true ) ) {
			RemoveManual( installation );
			ImGui::CloseCurrentPopup();
		}
	}
	const float saveWidth = std::max( ui_.ButtonWidth( "Save", height, false ), ui_.S( 96.0f ) );
	const float cancelWidth = std::max( ui_.ButtonWidth( "Cancel", height, false ), ui_.S( 96.0f ) );
	ImGui::SetCursorScreenPos( ImVec2( row.x + width - saveWidth - cancelWidth - ui_.S( 10.0f ), row.y ) );
	if ( ui_.Button( "##edit-cancel", "Cancel", ButtonKind::Secondary, height, cancelWidth )
		|| ImGui::IsKeyPressed( ImGuiKey_Escape ) ) {
		ImGui::CloseCurrentPopup();
	}
	ImGui::SetCursorScreenPos( ImVec2( row.x + width - saveWidth, row.y ) );
	if ( ui_.Button( "##edit-save", "Save", ButtonKind::Primary, height, saveWidth, valid ) ) {
		InstallationPrefs &prefs = Prefs( installation.id );
		prefs.name = edit_.name;
		while ( !prefs.name.empty() && prefs.name.back() == ' ' ) prefs.name.pop_back();
		if ( prefs.name == GroupName( installation.group ) ) prefs.name.clear();
		if ( prefs.mod != edit_.mod ) {
			SwitchModPreset( prefs, edit_.mod );
		}
		prefs.map = edit_.map;
		prefs.skill = edit_.skill;
		prefs.displayMode = edit_.displayMode;
		prefs.displayIndex = edit_.displayIndex;
		prefs.noborder = edit_.noborder;
		prefs.renderer = edit_.renderer;
		prefs.resolution = edit_.resolution;
		prefs.centerWindow = edit_.centerWindow;
		prefs.hdr = edit_.hdr;
		prefs.arguments = edit_.arguments;
		prefs.useCompanionModule = edit_.useCompanionModule;
		prefs.companionModuleDir = edit_.companionModuleDir;
		SaveCurrentModPreset( prefs );
		if ( installation.modes.size() > 1 && request.profile ) prefs.mode = request.profile->key;
		MarkDirty();
		fontsChecked_ = false;
		InvalidateResolveCache();
		ImGui::CloseCurrentPopup();
	}
	ImGui::EndPopup();
}

void App::RefreshLauncherServers()
{
	if ( serverPingRunning_ ) return;
	if ( serverPingThread_.joinable() ) {
		serverPingCancel_ = true;
		serverPingThread_.join();
	}
	serverPingCancel_ = false;
	std::vector<std::string> targets = settings_.favoriteServers;
	if ( targets.empty() ) {
		targets.push_back( "127.0.0.1:27910" );
	}
	if ( options_.synchronousScan ) {
		std::vector<LauncherServerInfo> out;
		out.reserve( targets.size() );
		for ( const std::string &addr : targets ) {
			out.push_back( QueryQuake2Server( addr, 350 ) );
		}
		serverInfos_ = std::move( out );
		return;
	}
	serverPingRunning_ = true;
	const Uint32 wake = wakeEvent_;
	serverPingThread_ = std::thread( [this, targets = std::move( targets ), wake]() {
		std::vector<LauncherServerInfo> out;
		out.reserve( targets.size() );
		for ( const std::string &addr : targets ) {
			if ( serverPingCancel_.load( std::memory_order_relaxed ) ) {
				break;
			}
			out.push_back( QueryQuake2Server( addr, 450 ) );
		}
		if ( !serverPingCancel_.load( std::memory_order_relaxed ) ) {
			std::lock_guard<std::mutex> lock( serverPingMutex_ );
			serverPingResult_ = std::move( out );
		}
		serverPingRunning_ = false;
		if ( wake && !serverPingCancel_.load( std::memory_order_relaxed ) ) {
			SDL_Event ev {};
			ev.type = wake;
			SDL_PushEvent( &ev );
		}
	} );
}

void App::PollLauncherServers()
{
	std::optional<std::vector<LauncherServerInfo>> done;
	{
		std::lock_guard<std::mutex> lock( serverPingMutex_ );
		if ( serverPingResult_.has_value() ) {
			done = std::move( serverPingResult_ );
			serverPingResult_.reset();
		}
	}
	if ( done.has_value() ) {
		serverInfos_ = std::move( *done );
	}
}

void App::ConnectToServerAddress( const std::string &address )
{
	std::string clean;
	if ( !SanitizeServerAddress( address, clean ) ) {
		Notify( "Invalid server address: " + address, 2 );
		return;
	}
	// Prefer a playable classic q2 installation; fall back to q2re if only rerelease is installed.
	const Installation *chosen = nullptr;
	const fntech2_game_profile_t *chosenProfile = nullptr;
	for ( const Installation &inst : installations_ ) {
		if ( inst.missing || !Playable( inst ) ) continue;
		const fntech2_game_profile_t *prof = SelectedMode( inst );
		if ( !prof || !prof->key ) continue;
		if ( std::strcmp( prof->key, "q2" ) == 0 ) {
			chosen = &inst;
			chosenProfile = prof;
			break;
		}
		if ( !chosen && std::strcmp( prof->key, "q2re" ) == 0 ) {
			chosen = &inst;
			chosenProfile = prof;
		}
	}
	if ( !chosen || !chosenProfile ) {
		Notify( "No playable Quake II installation found to connect to " + clean, 2 );
		return;
	}
	stdfs::path engine;
	std::vector<std::string> arguments;
	std::string error;
	if ( !BuildLaunch( *chosen, chosenProfile, false, engine, arguments, error ) ) {
		Notify( error, 2 );
		return;
	}
	arguments.push_back( "+connect" );
	arguments.push_back( clean );
	auto process = std::make_unique<GameProcess>();
	if ( !process->Start( engine, arguments, &error ) ) {
		Notify( error, 2 );
		return;
	}
	running_.push_back( { std::move( process ), chosen->id, DisplayName( *chosen ), false } );
	Notify( "Connecting to " + clean + " (" + DisplayName( *chosen ) + ")\xe2\x80\xa6", 1 );
}

void App::DrawServersDialog()
{
	if ( openServers_ ) {
		openServers_ = false;
		ImGui::OpenPopup( "##servers_modal" );
	}
	const gui::Palette &palette = ui_.palette;
	const ImVec2 disp = ImGui::GetIO().DisplaySize;
	const float dlgW = std::min( ui_.S( 720.0f ), disp.x - ui_.S( 32.0f ) );
	ImGui::SetNextWindowPos( ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2( 0.5f, 0.5f ) );
	ImGui::SetNextWindowSize( ImVec2( dlgW, 0.0f ) );
	ImGui::SetNextWindowSizeConstraints( ImVec2( 0.0f, 0.0f ), ImVec2( FLT_MAX, disp.y - ui_.S( 40.0f ) ) );
	ImGui::PushStyleVar( ImGuiStyleVar_WindowPadding, ui_.S( 24.0f, 22.0f ) );
	ImGui::PushStyleVar( ImGuiStyleVar_WindowRounding, ui_.S( 16.0f ) );
	ImGui::PushStyleColor( ImGuiCol_PopupBg, palette.popup );
	ImGui::PushStyleColor( ImGuiCol_Border, palette.popupBorder );
	const bool open = ImGui::BeginPopupModal( "##servers_modal", nullptr,
		ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove );
	ImGui::PopStyleColor( 2 );
	ImGui::PopStyleVar( 2 );
	if ( !open ) return;

	ImDrawList *draw = ImGui::GetWindowDrawList();
	const float width = ImGui::GetContentRegionAvail().x;
	const float btnH = ui_.S( 34.0f );

	// Header row
	{
		const ImVec2 top = ImGui::GetCursorScreenPos();
		ui_.Text( draw, ui_.Bold( 18.0f ), top, palette.text, "Multiplayer Servers" );
		ui_.Text( draw, ui_.Regular( 12.5f ), ImVec2( top.x, top.y + ui_.S( 24.0f ) ), palette.textSecondary,
			"Live Quake II UDP status browser, favorites, direct connect & quake2:// links" );
		ImGui::SetCursorScreenPos( ImVec2( top.x + width - ui_.S( 32.0f ), top.y ) );
		if ( ui_.IconButton( "##srv-close", Icon::Close, ui_.S( 32.0f ), "Close" )
			|| ImGui::IsKeyPressed( ImGuiKey_Escape ) ) {
			ImGui::CloseCurrentPopup();
		}
		ImGui::SetCursorScreenPos( ImVec2( top.x, top.y + ui_.S( 50.0f ) ) );
	}

	// Direct connect & favorite bar
	{
		const float joinW = ui_.ButtonWidth( "Join", btnH, false );
		const float favW = ui_.ButtonWidth( "Add Fav", btnH, false );
		const float pingW = ui_.ButtonWidth( serverPingRunning_ ? "Pinging" : "Ping All", btnH, true );
		const float inputW = std::max( ui_.S( 180.0f ), width - joinW - favW - pingW - ui_.S( 24.0f ) );
		const gui::Typeface inputFace = ui_.Regular( 13.5f );
		ImGui::PushFont( inputFace.font, inputFace.size );
		ImGui::SetNextItemWidth( inputW );
		ImGui::InputTextWithHint( "##srv-addr", "host:port or quake2://host:port", serverInput_, sizeof( serverInput_ ) );
		ImGui::PopFont();
		ImGui::SameLine( 0.0f, ui_.S( 8.0f ) );
		if ( ui_.Button( "##srv-join-direct", "Join", ButtonKind::Primary, btnH, joinW ) ) {
			ConnectToServerAddress( serverInput_ );
		}
		ImGui::SameLine( 0.0f, ui_.S( 8.0f ) );
		if ( ui_.Button( "##srv-add-fav", "Add Fav", ButtonKind::Secondary, btnH, favW ) ) {
			std::string clean;
			if ( SanitizeServerAddress( serverInput_, clean ) ) {
				if ( std::find( settings_.favoriteServers.begin(), settings_.favoriteServers.end(), clean ) == settings_.favoriteServers.end() ) {
					settings_.favoriteServers.push_back( clean );
					MarkDirty();
				}
				RefreshLauncherServers();
			} else {
				Notify( "Invalid server address.", 2 );
			}
		}
		ImGui::SameLine( 0.0f, ui_.S( 8.0f ) );
		ui_.spinNextIcon = serverPingRunning_;
		if ( ui_.Button( "##srv-ping-all", serverPingRunning_ ? "Pinging" : "Ping All",
				ButtonKind::Ghost, btnH, pingW, !serverPingRunning_, Icon::Refresh, true ) ) {
			RefreshLauncherServers();
		}
	}

	ImGui::Dummy( ImVec2( 0.0f, ui_.S( 10.0f ) ) );

	// Server list box
	{
		const float rowH = ui_.S( 46.0f );
		const float listH = std::min( ui_.S( 260.0f ), std::max( rowH * 2.2f, rowH * float( std::max<std::size_t>( serverInfos_.size(), 1 ) ) + ui_.S( 8.0f ) ) );
		ImGui::BeginChild( "##srv-list", ImVec2( width, listH ), false );
		ImDrawList *cdraw = ImGui::GetWindowDrawList();
		if ( serverInfos_.empty() ) {
			const ImVec2 p = ImGui::GetCursorScreenPos();
			ui_.Text( cdraw, ui_.Regular( 13.0f ), ImVec2( p.x + ui_.S( 8.0f ), p.y + ui_.S( 12.0f ) ),
				palette.textSecondary,
				serverPingRunning_ ? "Querying configured servers\xe2\x80\xa6"
				                   : "Add a favorite server above or click Ping All to query localhost:27910." );
		} else {
			for ( std::size_t i = 0; i < serverInfos_.size(); ++i ) {
				const LauncherServerInfo &sv = serverInfos_[i];
				ImGui::PushID( static_cast<int>( i ) );
				const ImVec2 p = ImGui::GetCursorScreenPos();
				const float cw = ImGui::GetContentRegionAvail().x;
				cdraw->AddRectFilled( p, ImVec2( p.x + cw, p.y + rowH - ui_.S( 4.0f ) ), palette.card, ui_.S( 8.0f ) );
				cdraw->AddRect( p, ImVec2( p.x + cw, p.y + rowH - ui_.S( 4.0f ) ), palette.cardBorder, ui_.S( 8.0f ) );
				const ImU32 dotCol = sv.online ? palette.success : palette.textDisabled;
				cdraw->AddCircleFilled( ImVec2( p.x + ui_.S( 14.0f ), p.y + ui_.S( 21.0f ) ), ui_.S( 4.5f ), dotCol );

				std::string title = sv.online ? sv.hostname : sv.address;
				if ( sv.antilag ) title = "[AL] " + title;
				if ( !sv.ruleset.empty() ) title = "[" + sv.ruleset + "] " + title;
				std::string meta = sv.online
					? ( sv.mod + "  \xc2\xb7  " + sv.map + "  \xc2\xb7  " + std::to_string( sv.numPlayers ) + "/" + std::to_string( sv.maxPlayers ) + " players  \xc2\xb7  " + std::to_string( sv.pingMs ) + " ms" )
					: ( sv.queried ? "No UDP status reply (offline or unreachable)" : "Waiting to ping\xe2\x80\xa6" );

				const float actionsW = ui_.S( 132.0f );
				ui_.Text( cdraw, ui_.Medium( 13.5f ), ImVec2( p.x + ui_.S( 28.0f ), p.y + ui_.S( 6.0f ) ),
					palette.text, ui_.FitEnd( ui_.Medium( 13.5f ), title, cw - actionsW - ui_.S( 36.0f ) ) );
				ui_.Text( cdraw, ui_.Regular( 11.5f ), ImVec2( p.x + ui_.S( 28.0f ), p.y + ui_.S( 24.0f ) ),
					palette.textSecondary, ui_.FitEnd( ui_.Regular( 11.5f ), meta, cw - actionsW - ui_.S( 36.0f ) ) );

				const float jBtnW = ui_.S( 64.0f );
				const float rBtnW = ui_.S( 32.0f );
				ImGui::SetCursorScreenPos( ImVec2( p.x + cw - jBtnW - rBtnW - ui_.S( 14.0f ), p.y + ui_.S( 6.0f ) ) );
				if ( ui_.Button( "##join", "Join", ButtonKind::Primary, ui_.S( 30.0f ), jBtnW ) ) {
					ConnectToServerAddress( sv.address );
				}
				ImGui::SetCursorScreenPos( ImVec2( p.x + cw - rBtnW - ui_.S( 8.0f ), p.y + ui_.S( 6.0f ) ) );
				if ( ui_.IconButton( "##rem", Icon::Trash, ui_.S( 30.0f ), "Remove favorite" ) ) {
					auto &favs = settings_.favoriteServers;
					favs.erase( std::remove( favs.begin(), favs.end(), sv.address ), favs.end() );
					MarkDirty();
					serverInfos_.erase( serverInfos_.begin() + static_cast<std::ptrdiff_t>( i ) );
					ImGui::PopID();
					break;
				}
				ImGui::SetCursorScreenPos( ImVec2( p.x, p.y + rowH ) );
				ImGui::Dummy( ImVec2( 0.0f, 0.0f ) );
				ImGui::PopID();
			}
		}
		ImGui::EndChild();
	}

	ImGui::Dummy( ImVec2( 0.0f, ui_.S( 10.0f ) ) );

	// Footer row: quake2:// protocol registration & Close
	{
		const std::string uriLabel = "Register quake2:// Protocol";
		const float uriW = ui_.ButtonWidth( uriLabel, btnH, false );
		if ( ui_.Button( "##srv-reg-uri", uriLabel, ButtonKind::Secondary, btnH, uriW ) ) {
			std::string msg;
			const stdfs::path selfExe = options_.launcherDirectory /
#ifdef _WIN32
				"fntech2-launcher.exe";
#else
				"fntech2-launcher";
#endif
			const bool ok = RegisterQuake2UriHandler( selfExe, msg );
			Notify( msg, ok ? 1 : 2 );
		}
		ImGui::SameLine();
		const float closeW = std::max( ui_.ButtonWidth( "Close", btnH, false ), ui_.S( 88.0f ) );
		ImGui::SetCursorPosX( ImGui::GetCursorPosX() + std::max( 0.0f, ImGui::GetContentRegionAvail().x - closeW ) );
		if ( ui_.Button( "##srv-close-btn", "Close", ButtonKind::Secondary, btnH, closeW ) ) {
			ImGui::CloseCurrentPopup();
		}
	}

	ImGui::EndPopup();
}

void App::DrawSettingsDialog()
{
	if ( openSettings_ ) {
		openSettings_ = false;
		ImGui::OpenPopup( "##settings" );
	}
	const gui::Palette &palette = ui_.palette;
	ImGui::SetNextWindowPos( ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2( 0.5f, 0.5f ) );
	ImGui::SetNextWindowSize( ImVec2( std::min( ui_.S( 600.0f ), ImGui::GetIO().DisplaySize.x - ui_.S( 32.0f ) ), 0.0f ) );
	ImGui::SetNextWindowSizeConstraints( ImVec2( 0.0f, 0.0f ), ImVec2( FLT_MAX, ImGui::GetIO().DisplaySize.y - ui_.S( 40.0f ) ) );
	if ( !ImGui::BeginPopupModal( "##settings", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize
			| ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings ) ) {
		return;
	}
	ImDrawList *draw = ImGui::GetWindowDrawList();
	const float width = ImGui::GetContentRegionAvail().x;
	{
		const ImVec2 at = ImGui::GetCursorScreenPos();
		ui_.Text( draw, ui_.Bold( 19.0f ), at, palette.text, "Settings" );
		ImGui::Dummy( ImVec2( width, ui_.S( 30.0f ) ) );
	}
	auto heading = [&]( const char *text ) {
		ImGui::Dummy( ImVec2( 0.0f, ui_.S( 4.0f ) ) );
		const ImVec2 at = ImGui::GetCursorScreenPos();
		ui_.Text( draw, ui_.Medium( 11.5f ), at, palette.textFaint, Upper( text ) );
		const float textWidth = ui_.Measure( ui_.Medium( 11.5f ), Upper( text ) ).x;
		draw->AddLine( ImVec2( at.x + textWidth + ui_.S( 10.0f ), at.y + ui_.S( 8.0f ) ), ImVec2( at.x + width, at.y + ui_.S( 8.0f ) ),
			palette.separator, ui_.S( 1.0f ) );
		ImGui::Dummy( ImVec2( 0.0f, ui_.S( 16.0f ) ) );
	};
	auto caption = [&]( const std::string &text, float indent = 0.0f ) {
		const ImVec2 at = ImGui::GetCursorScreenPos();
		const gui::Typeface face = ui_.Regular( 13.5f );
		float y = at.y;
		for ( const std::string &line : Words( text, ui_, face, width - indent ) ) {
			ui_.Text( draw, face, ImVec2( at.x + indent, y ), palette.textSecondary, line );
			y += ui_.Measure( face, line ).y + ui_.S( 2.0f );
		}
		ImGui::Dummy( ImVec2( width, y - at.y + ui_.S( 6.0f ) ) );
	};

	heading( "Appearance" );
	int theme = int( settings_.theme );
	if ( ui_.Segmented( "##theme", { "Match the system", "Dark", "Light" }, theme, ui_.S( 34.0f ) ) ) {
		settings_.theme = Theme( theme );
		ResolveTheme();
		MarkDirty();
	}

	heading( "When a game starts" );
	int after = int( settings_.afterLaunch );
	if ( ui_.Segmented( "##after", { "Keep the launcher open", "Minimize it", "Close it" }, after, ui_.S( 34.0f ) ) ) {
		settings_.afterLaunch = AfterLaunch( after );
		MarkDirty();
	}

	heading( "Game list" );
	auto toggleRow = [&]( const char *id, const char *text, bool &value ) {
		const ImVec2 at = ImGui::GetCursorScreenPos();
		const gui::Typeface face = ui_.Regular( 14.0f );
		ui_.Text( draw, face, ImVec2( at.x, at.y + ( ui_.S( 22.0f ) - ui_.Measure( face, text ).y ) * 0.5f ), palette.text, text );
		ImGui::SetCursorScreenPos( ImVec2( at.x + width - ui_.S( 38.0f ), at.y ) );
		if ( ui_.Toggle( id, value ) ) MarkDirty();
		ImGui::SetCursorScreenPos( ImVec2( at.x, at.y + ui_.S( 32.0f ) ) );
	};
	toggleRow( "##show-unavailable", "Show games this build can't start yet", settings_.showUnavailable );
	toggleRow( "##show-hidden", "Show games you have hidden", settings_.showHidden );

	heading( "Also search these folders" );
	caption( "fnTech2 always looks in Steam, GOG, Xbox, Heroic and Lutris and in the usual game folders. Add a folder "
		"that holds several games, such as D:\\Games, to have it searched too." );
	std::size_t removeIndex = settings_.searchFolders.size();
	for ( std::size_t i = 0; i < settings_.searchFolders.size(); ++i ) {
		ImGui::PushID( int( i ) );
		const ImVec2 at = ImGui::GetCursorScreenPos();
		const float rowHeight = ui_.S( 36.0f );
		draw->AddRectFilled( at, ImVec2( at.x + width, at.y + rowHeight ), palette.field, ui_.S( 8.0f ) );
		gui::DrawIcon( draw, Icon::Folder, ImVec2( at.x + ui_.S( 18.0f ), at.y + rowHeight * 0.5f ), ui_.S( 16.0f ),
			palette.textSecondary, ui_.S( 1.5f ) );
		const gui::Typeface face = ui_.Regular( 13.5f );
		const std::string text = ui_.FitPath( face, settings_.searchFolders[i], width - ui_.S( 84.0f ) );
		ui_.Text( draw, face, ImVec2( at.x + ui_.S( 36.0f ), at.y + ( rowHeight - ui_.Measure( face, text ).y ) * 0.5f ),
			palette.text, text );
		ImGui::SetCursorScreenPos( ImVec2( at.x + width - ui_.S( 34.0f ), at.y + ui_.S( 3.0f ) ) );
		if ( ui_.IconButton( "##remove-folder", Icon::Close, ui_.S( 30.0f ), "Stop searching this folder" ) ) removeIndex = i;
		ImGui::SetCursorScreenPos( ImVec2( at.x, at.y + rowHeight + ui_.S( 6.0f ) ) );
		ImGui::PopID();
	}
	if ( removeIndex < settings_.searchFolders.size() ) {
		settings_.searchFolders.erase( settings_.searchFolders.begin() + std::ptrdiff_t( removeIndex ) );
		MarkDirty();
		StartScan();
	}
	{
		const float height = ui_.S( 36.0f );
		if ( ui_.Button( "##add-search", "Add a folder to search", ButtonKind::Secondary, height, 0.0f, true, Icon::Plus, true ) ) {
			ShowSearchFolderPicker();
		}
	}

	heading( "Engine" );
	if ( !binaries_.entries.empty() ) {
		for ( const EngineBinary &entry : binaries_.entries ) {
			if ( entry.client.empty() ) continue;
			const ImVec2 at = ImGui::GetCursorScreenPos();
			const float rowHeight = ui_.S( 38.0f );
			draw->AddRectFilled( at, ImVec2( at.x + width, at.y + rowHeight ), palette.field, ui_.S( 8.0f ) );
			gui::DrawIcon( draw, Icon::Check, ImVec2( at.x + ui_.S( 18.0f ), at.y + rowHeight * 0.5f ),
				ui_.S( 15.0f ), palette.success, ui_.S( 1.7f ) );
			const gui::Typeface face = ui_.Regular( 13.5f );
			const std::string label = std::string( "[" ) + BinaryArchLabel( entry.arch ) + "] " + fs::ToUtf8( entry.client );
			const std::string text = ui_.FitPath( face, label, width - ui_.S( 52.0f ) );
			ui_.Text( draw, face, ImVec2( at.x + ui_.S( 36.0f ), at.y + ( rowHeight - ui_.Measure( face, text ).y ) * 0.5f ),
				palette.text, text );
			ImGui::Dummy( ImVec2( width, rowHeight + ui_.S( 6.0f ) ) );
		}
	} else {
		const ImVec2 at = ImGui::GetCursorScreenPos();
		const float rowHeight = ui_.S( 40.0f );
		draw->AddRectFilled( at, ImVec2( at.x + width, at.y + rowHeight ), palette.field, ui_.S( 8.0f ) );
		gui::DrawIcon( draw, Icon::Warning, ImVec2( at.x + ui_.S( 18.0f ), at.y + rowHeight * 0.5f ),
			ui_.S( 15.0f ), palette.warning, ui_.S( 1.7f ) );
		const gui::Typeface face = ui_.Regular( 13.5f );
		const std::string text = ui_.FitPath( face, fs::ToUtf8( enginePath_ ), width - ui_.S( 52.0f ) );
		ui_.Text( draw, face, ImVec2( at.x + ui_.S( 36.0f ), at.y + ( rowHeight - ui_.Measure( face, text ).y ) * 0.5f ),
			palette.warning, text );
		ImGui::Dummy( ImVec2( width, rowHeight + ui_.S( 6.0f ) ) );
	}
	caption( settings_.enginePath.empty()
		? "The launcher auto-discovers companion x64 and x86 fnTech2 builds beside it (or in win64/ and win32/ folders) and dispatches the right architecture for each game automatically."
		: "You chose a primary engine override. Companion architecture builds beside the launcher still remain available for auto-dispatch." );
	{
		const float height = ui_.S( 36.0f );
		if ( ui_.Button( "##choose-engine", "Choose\xe2\x80\xa6", ButtonKind::Secondary, height, 0.0f, true, Icon::Folder, true ) ) {
			ShowEnginePicker();
		}
		if ( !settings_.enginePath.empty() ) {
			ImGui::SameLine( 0.0f, ui_.S( 8.0f ) );
			if ( ui_.Button( "##default-engine", "Use the one beside the launcher", ButtonKind::Ghost, height ) ) {
				settings_.enginePath.clear();
				ResolveEngine();
				MarkDirty();
			}
		}
	}

	// About and close.
	ImGui::Dummy( ImVec2( 0.0f, ui_.S( 10.0f ) ) );
	const ImVec2 at = ImGui::GetCursorScreenPos();
	const float height = ui_.S( 38.0f );
	const float doneWidth = std::max( ui_.ButtonWidth( "Done", height, false ), ui_.S( 104.0f ) );
	const gui::Typeface face = ui_.Regular( 12.5f );
	const std::string where = "fnTech2 " FNTECH2_VERSION_STRING "  \xc2\xb7  settings in " + fs::ToUtf8( options_.settingsFile );
	const std::string fitted = ui_.FitPath( face, where, width - doneWidth - ui_.S( 12.0f ) );
	ui_.Text( draw, face, ImVec2( at.x, at.y + ( height - ui_.Measure( face, fitted ).y ) * 0.5f ), palette.textFaint, fitted );
	ImGui::SetCursorScreenPos( at );
	ImGui::InvisibleButton( "##settings-file", ImVec2( std::max( ui_.Measure( face, fitted ).x, 1.0f ), height ) );
	if ( ImGui::IsItemHovered( ImGuiHoveredFlags_ForTooltip ) ) {
		ui_.Tooltip( "Settings file: " + fs::ToUtf8( options_.settingsFile ) + "\nInterface font: "
			+ ( fonts_ ? fonts_->description : std::string() ), 520.0f );
	}
	ImGui::SetCursorScreenPos( ImVec2( at.x + width - doneWidth, at.y ) );
	if ( ui_.Button( "##settings-done", "Done", ButtonKind::Primary, height, doneWidth ) || ImGui::IsKeyPressed( ImGuiKey_Escape ) ) {
		ImGui::CloseCurrentPopup();
	}
	ImGui::EndPopup();
}

void App::DrawAddDialog()
{
	if ( openAdd_ ) {
		openAdd_ = false;
		ImGui::OpenPopup( "##add" );
	}
	const gui::Palette &palette = ui_.palette;
	ImGui::SetNextWindowPos( ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2( 0.5f, 0.5f ) );
	ImGui::SetNextWindowSize( ImVec2( std::min( ui_.S( 540.0f ), ImGui::GetIO().DisplaySize.x - ui_.S( 32.0f ) ), 0.0f ) );
	if ( !ImGui::BeginPopupModal( "##add", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize
			| ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings ) ) {
		return;
	}
	ImDrawList *draw = ImGui::GetWindowDrawList();
	const float width = ImGui::GetContentRegionAvail().x;
	{
		const ImVec2 at = ImGui::GetCursorScreenPos();
		const float badge = ui_.S( 40.0f );
		draw->AddCircleFilled( ImVec2( at.x + badge * 0.5f, at.y + badge * 0.5f ), badge * 0.5f, WithAlpha( palette.warning, 0.14f ), 32 );
		gui::DrawIcon( draw, Icon::Warning, ImVec2( at.x + badge * 0.5f, at.y + badge * 0.5f ), badge * 0.5f, palette.warning, ui_.S( 1.8f ) );
		const float textX = at.x + badge + ui_.S( 14.0f );
		ui_.Text( draw, ui_.Bold( 17.5f ), ImVec2( textX, at.y + ui_.S( 1.0f ) ), palette.text,
			ui_.FitEnd( ui_.Bold( 17.5f ), "fnTech2 didn't find a game it knows here", width - badge - ui_.S( 14.0f ) ) );
		ui_.Text( draw, ui_.Regular( 13.0f ), ImVec2( textX, at.y + ui_.S( 25.0f ) ), palette.textFaint,
			ui_.FitPath( ui_.Regular( 13.0f ), add_.path, width - badge - ui_.S( 14.0f ) ) );
		ImGui::Dummy( ImVec2( width, badge + ui_.S( 12.0f ) ) );
	}
	{
		const ImVec2 at = ImGui::GetCursorScreenPos();
		const gui::Typeface face = ui_.Regular( 14.0f );
		float y = at.y;
		const std::string body = "Choose the game's own folder: the one that holds its data folder, such as baseq2 for "
			"Quake II, id1 for Quake, action for AQtion, dday for D-Day: Normandy, or pball for Paintball 2. If you are "
			"sure this is the game, you can add it anyway; it may not start.";
		for ( const std::string &line : Words( body, ui_, face, width ) ) {
			ui_.Text( draw, face, ImVec2( at.x, y ), palette.textSecondary, line );
			y += ui_.Measure( face, line ).y + ui_.S( 3.0f );
		}
		ImGui::Dummy( ImVec2( width, y - at.y + ui_.S( 8.0f ) ) );
	}
	const std::vector<std::string> &groups = AllGroups();
	add_.group = std::clamp( add_.group, 0, int( groups.size() ) - 1 );
	ImGui::PushFont( fonts_->regular, 14.0f );
	{
		const ImVec2 at = ImGui::GetCursorScreenPos();
		ui_.Text( draw, ui_.Medium( 13.0f ), at, palette.textSecondary, "Add it as" );
		ImGui::Dummy( ImVec2( 0.0f, ui_.S( 20.0f ) ) );
	}
	if ( BeginComboField( "##add-group", GroupName( groups[std::size_t( add_.group )] ), width ) ) {
		for ( std::size_t i = 0; i < groups.size(); ++i ) {
			if ( ImGui::Selectable( GroupName( groups[i] ).c_str(), int( i ) == add_.group ) ) add_.group = int( i );
		}
		ImGui::EndCombo();
	}
	ImGui::PopFont();
	ImGui::Dummy( ImVec2( 0.0f, ui_.S( 14.0f ) ) );
	const float height = ui_.S( 38.0f );
	const ImVec2 row = ImGui::GetCursorScreenPos();
	const float chooseWidth = ui_.ButtonWidth( "Choose another folder", height, true );
	if ( ui_.Button( "##add-choose", "Choose another folder", ButtonKind::Ghost, height, chooseWidth, true, Icon::Folder, true ) ) {
		ImGui::CloseCurrentPopup();
		ShowFolderPicker();
	}
	const float addWidth = ui_.ButtonWidth( "Add anyway", height, false );
	const float cancelWidth = std::max( ui_.ButtonWidth( "Cancel", height, false ), ui_.S( 96.0f ) );
	ImGui::SetCursorScreenPos( ImVec2( row.x + width - addWidth - cancelWidth - ui_.S( 10.0f ), row.y ) );
	if ( ui_.Button( "##add-cancel", "Cancel", ButtonKind::Secondary, height, cancelWidth ) || ImGui::IsKeyPressed( ImGuiKey_Escape ) ) {
		ImGui::CloseCurrentPopup();
	}
	ImGui::SetCursorScreenPos( ImVec2( row.x + width - addWidth, row.y ) );
	if ( ui_.Button( "##add-anyway", "Add anyway", ButtonKind::Primary, height, addWidth ) ) {
		AddUnverified( add_.path, groups[std::size_t( add_.group )] );
		ImGui::CloseCurrentPopup();
	}
	ImGui::EndPopup();
}

void App::DrawToasts( ImVec2 size )
{
	if ( toasts_.empty() ) return;
	const gui::Palette &palette = ui_.palette;
	const gui::Typeface face = ui_.Regular( 14.0f );
	const float width = std::min( ui_.S( 380.0f ), size.x - ui_.S( 48.0f ) );
	const float textWidth = width - ui_.S( 62.0f );
	const float lineHeight = ui_.Measure( face, "Ag" ).y + ui_.S( 2.0f );
	struct Layout {
		std::vector<std::string> lines;
		float height;
	};
	std::vector<Layout> layouts;
	float total = 0.0f;
	for ( const Toast &toast : toasts_ ) {
		Layout layout;
		layout.lines = Words( toast.text, ui_, face, textWidth );
		layout.height = float( layout.lines.size() ) * lineHeight + ui_.S( 26.0f );
		total += layout.height + ui_.S( 10.0f );
		layouts.push_back( layout );
	}
	total -= ui_.S( 10.0f );
	const ImVec2 origin( size.x - width - ui_.S( 24.0f ), size.y - ui_.S( kFooterHeight ) - ui_.S( 16.0f ) - total );
	// An invisible window over the stack takes its clicks, so a click that
	// dismisses a notification never reaches a Play button underneath.
	ImGui::SetNextWindowPos( origin );
	ImGui::SetNextWindowSize( ImVec2( width, total ) );
	ImGui::PushStyleVar( ImGuiStyleVar_WindowPadding, ImVec2( 0.0f, 0.0f ) );
	ImGui::PushStyleVar( ImGuiStyleVar_WindowBorderSize, 0.0f );
	ImGui::Begin( "##toasts", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground
		| ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav
		| ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse );
	ImGui::PopStyleVar( 2 );
	const bool hovered = ImGui::IsWindowHovered();
	ImGui::End();
	ImDrawList *draw = ImGui::GetForegroundDrawList();
	const ImVec2 mouse = ImGui::GetIO().MousePos;
	float y = origin.y;
	for ( std::size_t i = 0; i < toasts_.size(); ++i ) {
		Toast &toast = toasts_[i];
		const Layout &layout = layouts[i];
		const float appear = std::min( toast.age / 0.22f, 1.0f );
		const float vanish = std::min( ( toast.life - toast.age ) / 0.4f, 1.0f );
		const float alpha = std::clamp( std::min( appear, vanish ), 0.0f, 1.0f );
		const float ease = 1.0f - ( 1.0f - appear ) * ( 1.0f - appear );
		const float slide = ( 1.0f - ease ) * ui_.S( 16.0f );
		const ImVec2 min( origin.x + slide, y ), max( origin.x + width + slide, y + layout.height );
		const bool over = hovered && mouse.x >= min.x && mouse.x <= max.x && mouse.y >= min.y && mouse.y <= max.y;
		if ( over ) {
			// Hovering holds a notification; a click dismisses it.
			toast.age = std::min( toast.age, toast.life - 1.0f );
			if ( ImGui::IsMouseClicked( ImGuiMouseButton_Left ) ) toast.age = toast.life - 0.4f;
		}
		ui_.Shadow( draw, min, max, ui_.S( 12.0f ), ui_.S( 14.0f ), WithAlpha( palette.shadow, alpha ) );
		draw->AddRectFilled( min, max, WithAlpha( palette.popup, alpha ), ui_.S( 12.0f ) );
		draw->AddRect( min, max, WithAlpha( over ? palette.cardBorderHover : palette.popupBorder, alpha ), ui_.S( 12.0f ), ui_.S( 1.0f ) );
		const ImU32 tint = toast.kind == 2 ? palette.danger : toast.kind == 1 ? palette.success : palette.info;
		const ImVec2 iconCenter( min.x + ui_.S( 27.0f ), min.y + ui_.S( 13.0f ) + lineHeight * 0.5f );
		draw->AddCircleFilled( iconCenter, ui_.S( 13.0f ), WithAlpha( tint, 0.16f * alpha ), 24 );
		gui::DrawIcon( draw, toast.kind == 2 ? Icon::Warning : toast.kind == 1 ? Icon::Check : Icon::Info, iconCenter,
			ui_.S( 14.0f ), WithAlpha( tint, alpha ), ui_.S( 1.7f ) );
		float lineY = min.y + ui_.S( 13.0f );
		for ( const std::string &line : layout.lines ) {
			ui_.Text( draw, face, ImVec2( min.x + ui_.S( 50.0f ), lineY ), WithAlpha( palette.text, alpha ), line );
			lineY += lineHeight;
		}
		y += layout.height + ui_.S( 10.0f );
	}
	ui_.animating = true;
}

void App::DrawDropOverlay( ImVec2 size )
{
	if ( !dropActive_ ) return;
	const gui::Palette &palette = ui_.palette;
	ImDrawList *draw = ImGui::GetForegroundDrawList();
	draw->AddRectFilled( ImVec2( 0.0f, 0.0f ), size, WithAlpha( palette.background | IM_COL32_A_MASK, 0.86f ) );
	const float inset = ui_.S( 22.0f );
	const ImVec2 min( inset, inset ), max( size.x - inset, size.y - inset );
	draw->AddRectFilled( min, max, WithAlpha( palette.accent, 0.06f ), ui_.S( 18.0f ) );
	// A dashed outline.
	const float dash = ui_.S( 12.0f ), space = ui_.S( 8.0f );
	const float offset = std::fmod( time_ * ui_.S( 24.0f ), dash + space );
	auto dashed = [&]( ImVec2 from, ImVec2 to ) {
		const float length = std::hypot( to.x - from.x, to.y - from.y );
		if ( length <= 1e-3f ) return;
		const ImVec2 direction( ( to.x - from.x ) / length, ( to.y - from.y ) / length );
		for ( float t = -offset; t < length; t += dash + space ) {
			const float start = std::max( t, 0.0f ), end = std::min( t + dash, length );
			if ( end <= start ) continue;
			draw->AddLine( ImVec2( from.x + direction.x * start, from.y + direction.y * start ),
				ImVec2( from.x + direction.x * end, from.y + direction.y * end ), palette.accent, ui_.S( 2.0f ) );
		}
	};
	const float r = ui_.S( 18.0f );
	dashed( ImVec2( min.x + r, min.y ), ImVec2( max.x - r, min.y ) );
	dashed( ImVec2( max.x, min.y + r ), ImVec2( max.x, max.y - r ) );
	dashed( ImVec2( max.x - r, max.y ), ImVec2( min.x + r, max.y ) );
	dashed( ImVec2( min.x, max.y - r ), ImVec2( min.x, min.y + r ) );
	const float quarter = 3.14159265f * 0.5f;
	const ImVec2 corners[] = { ImVec2( min.x + r, min.y + r ), ImVec2( max.x - r, min.y + r ), ImVec2( max.x - r, max.y - r ),
		ImVec2( min.x + r, max.y - r ) };
	for ( int i = 0; i < 4; ++i ) {
		draw->PathArcTo( corners[i], r, quarter * float( i + 2 ), quarter * float( i + 3 ), 10 );
		draw->PathStroke( palette.accent, ui_.S( 2.0f ) );
	}
	const ImVec2 center( size.x * 0.5f, size.y * 0.5f - ui_.S( 20.0f ) );
	draw->AddCircleFilled( center, ui_.S( 44.0f ), WithAlpha( palette.accent, 0.14f ), 48 );
	gui::DrawIcon( draw, Icon::Folder, center, ui_.S( 44.0f ), palette.accent, ui_.S( 2.4f ) );
	const gui::Typeface face = ui_.Bold( 19.0f );
	const std::string text = "Drop a game folder to add it";
	const ImVec2 textSize = ui_.Measure( face, text );
	ui_.Text( draw, face, ImVec2( center.x - textSize.x * 0.5f, center.y + ui_.S( 60.0f ) ), palette.text, text );
	ui_.animating = true;
}

void App::HandleKeyboard( const View &view )
{
	if ( ImGui::IsPopupOpen( nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel ) ) return;
	ImGuiIO &io = ImGui::GetIO();
	if ( ImGui::IsKeyChordPressed( ImGuiMod_Ctrl | ImGuiKey_F ) ) focusSearch_ = true;
	if ( !io.WantTextInput && ImGui::IsKeyPressed( ImGuiKey_Slash, false ) ) focusSearch_ = true;
	if ( ImGui::IsKeyPressed( ImGuiKey_F5, false ) || ImGui::IsKeyChordPressed( ImGuiMod_Ctrl | ImGuiKey_R ) ) StartScan();
	if ( ImGui::IsKeyChordPressed( ImGuiMod_Ctrl | ImGuiKey_O ) ) ShowFolderPicker();
	if ( ImGui::IsKeyChordPressed( ImGuiMod_Ctrl | ImGuiKey_Comma ) ) openSettings_ = true;
	if ( ImGui::IsKeyPressed( ImGuiKey_Escape, false ) && search_[0] ) search_[0] = '\0';
	if ( view.order.empty() ) return;
	int index = -1;
	for ( std::size_t i = 0; i < view.order.size(); ++i ) {
		if ( view.order[i]->id == selectedId_ ) index = int( i );
	}
	if ( index < 0 ) {
		// The search hid the selection: Enter and the arrows start from the
		// first game still shown, never from one the player cannot see.
		selectedId_ = view.order.front()->id;
		index = 0;
	}
	const int last = int( view.order.size() ) - 1;
	int next = index;
	if ( ImGui::IsKeyPressed( ImGuiKey_DownArrow, true ) ) next = index < 0 ? 0 : std::min( index + 1, last );
	if ( ImGui::IsKeyPressed( ImGuiKey_UpArrow, true ) ) next = index < 0 ? 0 : std::max( index - 1, 0 );
	if ( ImGui::IsKeyPressed( ImGuiKey_PageDown, true ) ) next = std::min( std::max( index, 0 ) + 5, last );
	if ( ImGui::IsKeyPressed( ImGuiKey_PageUp, true ) ) next = std::max( index - 5, 0 );
	if ( !io.WantTextInput && ImGui::IsKeyPressed( ImGuiKey_Home, false ) ) next = 0;
	if ( !io.WantTextInput && ImGui::IsKeyPressed( ImGuiKey_End, false ) ) next = last;
	if ( next != index && next >= 0 ) {
		selectedId_ = view.order[std::size_t( next )]->id;
		ensureVisible_ = selectedId_;
	}
	const Installation *selected = FindInstallation( selectedId_ );
	if ( !selected ) return;
	if ( ImGui::IsKeyPressed( ImGuiKey_Enter, false ) || ImGui::IsKeyPressed( ImGuiKey_KeypadEnter, false ) ) {
		if ( Playable( *selected ) && !IsRunning( selected->id ) ) Launch( *selected, SelectedMode( *selected ), false );
	}
	if ( ImGui::IsKeyPressed( ImGuiKey_Menu, false ) || ImGui::IsKeyChordPressed( ImGuiMod_Shift | ImGuiKey_F10 ) ) {
		menuId_ = selectedId_;
		const auto anchor = rowMenuAnchors_.find( selectedId_ );
		if ( anchor != rowMenuAnchors_.end() ) {
			menuAnchor_ = ImVec2( anchor->second.x, anchor->second.y );
			menuFlipY_ = anchor->second.w;
			menuPivot_ = ImVec2( 1.0f, 0.0f );
		} else {
			menuAnchor_ = ImGui::GetMainViewport()->GetCenter();
			menuFlipY_ = -1.0f;
			menuPivot_ = ImVec2( 0.5f, 0.5f );
		}
		openMenu_ = true;
	}
}

void App::EnsureVisible( const std::string &id )
{
	ensureVisible_ = id;
}

} // namespace fntech2::launcher
