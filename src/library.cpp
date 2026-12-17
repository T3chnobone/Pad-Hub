#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winhttp.h>
#include <shellapi.h>
#include <stdio.h>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <deque>
#include <algorithm>
#include "library.h"
#include "json.h"
#include "log.h"

#pragma comment( lib, "winhttp.lib" )
#pragma comment( lib, "version.lib" )

static std::vector<LibGame> s_games;
static std::wstring s_dir;           // exe folder

static std::wstring Wide( const std::string &s )
{
	if ( s.empty() ) return L"";
	int n = MultiByteToWideChar( CP_UTF8, 0, s.c_str(), ( int )s.size(), nullptr, 0 );
	std::wstring w( n, 0 );
	MultiByteToWideChar( CP_UTF8, 0, s.c_str(), ( int )s.size(), &w[ 0 ], n );
	return w;
}

static std::string Utf8( const std::wstring &w )
{
	if ( w.empty() ) return "";
	int n = WideCharToMultiByte( CP_UTF8, 0, w.c_str(), ( int )w.size(), nullptr, 0, nullptr, nullptr );
	std::string s( n, 0 );
	WideCharToMultiByte( CP_UTF8, 0, w.c_str(), ( int )w.size(), &s[ 0 ], n, nullptr, nullptr );
	return s;
}

static std::wstring ExeFolder()
{
	if ( s_dir.empty() )
	{
		wchar_t p[ MAX_PATH ];
		GetModuleFileNameW( NULL, p, MAX_PATH );
		s_dir = p;
		s_dir = s_dir.substr( 0, s_dir.find_last_of( L'\\' ) + 1 );
	}
	return s_dir;
}

// ---------------------------------------------------------------------------
// HTTP (WinHTTP)
// ---------------------------------------------------------------------------
static bool HttpGet( const std::wstring &url, std::string &out )
{
	URL_COMPONENTS uc = {};
	uc.dwStructSize = sizeof( uc );
	wchar_t host[ 256 ] = {}, path[ 2048 ] = {};
	uc.lpszHostName = host; uc.dwHostNameLength = 256;
	uc.lpszUrlPath = path; uc.dwUrlPathLength = 1024;
	wchar_t extra[ 1024 ] = {};
	uc.lpszExtraInfo = extra; uc.dwExtraInfoLength = 1024;
	if ( !WinHttpCrackUrl( url.c_str(), 0, 0, &uc ) ) return false;
	std::wstring full = std::wstring( path ) + extra;
	bool ok = false;
	HINTERNET ses = WinHttpOpen( L"PadHub/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0 );
	if ( !ses ) ses = WinHttpOpen( L"PadHub/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0 );
	HINTERNET con = ses ? WinHttpConnect( ses, host, uc.nPort, 0 ) : nullptr;
	HINTERNET req = con ? WinHttpOpenRequest( con, L"GET", full.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
		uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0 ) : nullptr;
	if ( req && WinHttpSendRequest( req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0 ) && WinHttpReceiveResponse( req, nullptr ) )
	{
		DWORD status = 0, len = sizeof( status );
		WinHttpQueryHeaders( req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &len, WINHTTP_NO_HEADER_INDEX );
		if ( status == 200 )
		{
			out.clear();
			for ( ;; )
			{
				DWORD avail = 0;
				if ( !WinHttpQueryDataAvailable( req, &avail ) || !avail ) break;
				size_t at = out.size();
				out.resize( at + avail );
				DWORD got = 0;
				if ( !WinHttpReadData( req, &out[ at ], avail, &got ) ) { out.resize( at ); break; }
				out.resize( at + got );
			}
			ok = !out.empty();
		}
	}
	if ( req ) WinHttpCloseHandle( req );
	if ( con ) WinHttpCloseHandle( con );
	if ( ses ) WinHttpCloseHandle( ses );
	return ok;
}

static std::wstring UrlEncode( const std::string &s )
{
	std::wstring o;
	for ( unsigned char c : s )
	{
		if ( isalnum( c ) || c == '-' || c == '_' || c == '.' || c == '~' ) o += ( wchar_t )c;
		else { wchar_t b[ 4 ]; swprintf( b, 4, L"%%%02X", c ); o += b; }
	}
	return o;
}

// lower-case letters and digits only, for loose name matching
static std::string Squash( const std::string &s )
{
	std::string o;
	for ( unsigned char c : s ) if ( isalnum( c ) ) o += ( char )tolower( c );
	return o;
}

// ---------------------------------------------------------------------------
// Steam lookup (background thread): store search for a name, then app details.
// Uses the Steam store's public JSON endpoints.
// ---------------------------------------------------------------------------
struct Job { std::string path, name; int appid; };
struct Result { std::string path, name, developer, year, about, image; int appid = 0; bool cover = false; };

static std::mutex s_lock;
static std::condition_variable s_wake;
static std::deque<Job> s_jobs;
static std::vector<Result> s_done;
static std::thread s_worker;
static bool s_quit = false;

static std::string StripHtml( const std::string &in )
{
	std::string o;
	bool tag = false;
	for ( char c : in ) { if ( c == '<' ) tag = true; else if ( c == '>' ) tag = false; else if ( !tag ) o += c; }
	const char *ents[][ 2 ] = { { "&amp;", "&" }, { "&quot;", "\"" }, { "&#39;", "'" }, { "&lt;", "<" }, { "&gt;", ">" }, { "&reg;", "\xC2\xAE" }, { "&trade;", "\xE2\x84\xA2" } };
	for ( auto &e : ents ) for ( size_t p; ( p = o.find( e[ 0 ] ) ) != std::string::npos; ) o.replace( p, strlen( e[ 0 ] ), e[ 1 ] );
	return o;
}

static void Lookup( const Job &job, Result &r )
{
	r.path = job.path;
	int appid = job.appid;
	std::string body;
	bool ok = false;
	if ( !appid )
	{
		std::wstring url = L"https://store.steampowered.com/api/storesearch/?l=english&cc=GB&term=" + UrlEncode( job.name );
		if ( HttpGet( url, body ) )
		{
			Json j = Json::parse( body, &ok );
			std::string want = Squash( job.name );
			if ( const Json *items = ok ? j.get( "items" ) : nullptr )
				for ( auto &it : items->a )
				{
					std::string got = Squash( it.str( "name" ) );
					if ( !want.empty() && !got.empty() && ( got.find( want ) != std::string::npos || want.find( got ) != std::string::npos ) )
					{
						appid = ( int )it.num( "id" );
						break;
					}
				}
		}
	}
	if ( !appid ) { Log( "Steam: no match for \"%s\"", job.name.c_str() ); return; }
	r.appid = appid;
	std::wstring id = std::to_wstring( appid );
	if ( HttpGet( L"https://store.steampowered.com/api/appdetails?l=english&appids=" + id, body ) )
	{
		Json j = Json::parse( body, &ok );
		const Json *app = ok ? j.get( std::to_string( appid ).c_str() ) : nullptr;
		const Json *data = app ? app->get( "data" ) : nullptr;
		if ( data )
		{
			r.name = StripHtml( data->str( "name" ) );
			if ( const Json *devs = data->get( "developers" ) ) if ( !devs->a.empty() ) r.developer = devs->a[ 0 ].s;
			if ( const Json *rel = data->get( "release_date" ) )
			{
				std::string d = rel->str( "date" );
				if ( d.size() >= 4 ) r.year = d.substr( d.size() - 4 );
			}
			r.about = StripHtml( data->str( "short_description" ) );
			// Cover art: the portrait library capsule (600x900) Steam shows in its own library,
			// else the store's landscape header image.
			std::wstring dir = ExeFolder() + L"library\\";
			CreateDirectoryW( dir.c_str(), nullptr );
			const wchar_t *covers[] = {
				L"https://shared.akamai.steamstatic.com/store_item_assets/steam/apps/%d/library_600x900.jpg",
				L"https://cdn.akamai.steamstatic.com/steam/apps/%d/library_600x900.jpg",
			};
			std::string jpg;
			for ( const wchar_t *c : covers )
			{
				wchar_t url[ 256 ];
				swprintf( url, 256, c, appid );
				if ( HttpGet( url, jpg ) ) { r.cover = true; break; }
			}
			std::string img = data->str( "header_image" );
			if ( !r.cover && ( img.empty() || !HttpGet( Wide( img ), jpg ) ) ) jpg.clear();
			if ( !jpg.empty() )
			{
				std::wstring file = dir + L"steam_" + id + ( r.cover ? L"_cover.jpg" : L"_header.jpg" );
				FILE *f = _wfopen( file.c_str(), L"wb" );
				if ( f ) { fwrite( jpg.data(), 1, jpg.size(), f ); fclose( f ); r.image = Utf8( file ); }
			}
		}
	}
	Log( "Steam: \"%s\" is app %d (%s)", job.name.c_str(), appid, r.name.c_str() );
}

static void WorkerMain()
{
	for ( ;; )
	{
		Job job;
		{
			std::unique_lock<std::mutex> l( s_lock );
			s_wake.wait( l, [] { return s_quit || !s_jobs.empty(); } );
			if ( s_quit ) return;
			job = s_jobs.front();
			s_jobs.pop_front();
		}
		Result r;
		Lookup( job, r );
		std::lock_guard<std::mutex> l( s_lock );
		s_done.push_back( r );
	}
}

static void Queue( const LibGame &g )
{
	if ( !s_worker.joinable() ) s_worker = std::thread( WorkerMain );
	std::lock_guard<std::mutex> l( s_lock );
	s_jobs.push_back( { g.path, g.name, g.appid } );
	s_wake.notify_one();
}

// ---------------------------------------------------------------------------
// Names for new games
// ---------------------------------------------------------------------------
static std::wstring VersionString( const std::wstring &exe, const wchar_t *field )
{
	DWORD dummy = 0, size = GetFileVersionInfoSizeW( exe.c_str(), &dummy );
	if ( !size ) return L"";
	std::vector<BYTE> buf( size );
	if ( !GetFileVersionInfoW( exe.c_str(), 0, size, buf.data() ) ) return L"";
	struct { WORD lang, cp; } *tr = nullptr;
	UINT len = 0;
	if ( !VerQueryValueW( buf.data(), L"\\VarFileInfo\\Translation", ( void ** )&tr, &len ) || len < 4 ) return L"";
	wchar_t key[ 64 ];
	swprintf( key, 64, L"\\StringFileInfo\\%04x%04x\\%s", tr->lang, tr->cp, field );
	wchar_t *val = nullptr;
	if ( !VerQueryValueW( buf.data(), key, ( void ** )&val, &len ) || !val || !len ) return L"";
	return val;
}

void Library::Add( const std::wstring &path )
{
	LibGame g;
	g.path = Utf8( path );
	size_t slash = path.find_last_of( L"\\/" ), dot = path.find_last_of( L'.' );
	std::wstring stem = path.substr( slash + 1, ( dot != std::wstring::npos && dot > slash ? dot : path.size() ) - slash - 1 );
	std::wstring ext = dot != std::wstring::npos ? path.substr( dot ) : L"";
	std::wstring name = stem;
	if ( !_wcsicmp( ext.c_str(), L".url" ) )
	{
		// Steam shortcut: URL=steam://rungameid/<appid>
		FILE *f = _wfopen( path.c_str(), L"rb" );
		if ( f )
		{
			char line[ 512 ];
			while ( fgets( line, sizeof( line ), f ) )
				if ( const char *p = strstr( line, "steam://rungameid/" ) ) g.appid = atoi( p + 18 );
			fclose( f );
		}
	}
	else if ( !_wcsicmp( ext.c_str(), L".exe" ) )
	{
		std::wstring product = VersionString( path, L"ProductName" ), desc = VersionString( path, L"FileDescription" );
		if ( !desc.empty() && desc.size() > 3 ) name = desc;
		else if ( !product.empty() && product.size() > 3 ) name = product;
	}
	g.name = Utf8( name );
	s_games.push_back( g );
	Save();
	Queue( g );
}

// ---------------------------------------------------------------------------
// Storage
// ---------------------------------------------------------------------------
std::vector<LibGame> &Library::Games() { return s_games; }

void Library::Load()
{
	s_games.clear();
	FILE *f = _wfopen( ( ExeFolder() + L"games.json" ).c_str(), L"rb" );
	if ( !f ) return;
	std::string text;
	char buf[ 4096 ];
	size_t n;
	while ( ( n = fread( buf, 1, sizeof( buf ), f ) ) > 0 ) text.append( buf, n );
	fclose( f );
	bool ok = false;
	Json j = Json::parse( text, &ok );
	if ( const Json *list = ok ? j.get( "games" ) : nullptr )
		for ( auto &gj : list->a )
		{
			LibGame g;
			g.name = gj.str( "name" ); g.path = gj.str( "path" ); g.appid = ( int )gj.num( "appid" );
			g.developer = gj.str( "developer" ); g.year = gj.str( "year" ); g.about = gj.str( "about" ); g.image = gj.str( "image" );
			g.looked = gj.num( "looked" ) != 0;
			g.cover = gj.num( "cover" ) != 0;
			if ( g.path.empty() ) continue;
			s_games.push_back( g );
			if ( !g.looked ) Queue( g );   // retry lookups that never finished
		}
}

void Library::Save()
{
	Json list = Json::array();
	for ( auto &g : s_games )
	{
		Json gj = Json::object();
		gj.set( "name", g.name ); gj.set( "path", g.path ); gj.set( "appid", g.appid );
		gj.set( "developer", g.developer ); gj.set( "year", g.year ); gj.set( "about", g.about ); gj.set( "image", g.image );
		gj.set( "looked", g.looked ? 1 : 0 );
		gj.set( "cover", g.cover ? 1 : 0 );
		list.push( gj );
	}
	Json j = Json::object();
	j.set( "games", list );
	FILE *f = _wfopen( ( ExeFolder() + L"games.json" ).c_str(), L"wb" );
	if ( !f ) return;
	std::string s = j.dump();
	fwrite( s.data(), 1, s.size(), f );
	fclose( f );
}

void Library::Remove( int i )
{
	if ( i < 0 || i >= ( int )s_games.size() ) return;
	s_games.erase( s_games.begin() + i );
	Save();
}

void Library::Launch( int i )
{
	if ( i < 0 || i >= ( int )s_games.size() ) return;
	std::wstring path = Wide( s_games[ i ].path );
	std::wstring dir = path.substr( 0, path.find_last_of( L"\\/" ) );
	HINSTANCE r = ShellExecuteW( nullptr, L"open", path.c_str(), nullptr, dir.c_str(), SW_SHOWNORMAL );
	Log( "Launch %s: %s", s_games[ i ].name.c_str(), ( INT_PTR )r > 32 ? "ok" : "failed" );
}

bool Library::Poll()
{
	std::vector<Result> done;
	{
		std::lock_guard<std::mutex> l( s_lock );
		done.swap( s_done );
	}
	if ( done.empty() ) return false;
	for ( auto &r : done )
		for ( auto &g : s_games )
		{
			if ( g.path != r.path ) continue;
			g.looked = true;
			if ( !r.appid ) continue;
			g.appid = r.appid;
			if ( !r.name.empty() ) g.name = r.name;
			g.developer = r.developer; g.year = r.year; g.about = r.about;
			if ( !r.image.empty() ) { g.image = r.image; g.cover = r.cover; }
		}
	Save();
	return true;
}

void Library::Shutdown()
{
	{
		std::lock_guard<std::mutex> l( s_lock );
		s_quit = true;
		s_jobs.clear();
	}
	s_wake.notify_all();
	if ( s_worker.joinable() ) s_worker.detach();   // don't wait on a slow download at quit
}
