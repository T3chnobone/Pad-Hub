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
#include <time.h>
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
static bool HttpGet( const std::wstring &url, std::string &out, const std::wstring &headers = L"", DWORD *statusOut = nullptr )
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
	if ( statusOut ) *statusOut = 0;
	HINTERNET ses = WinHttpOpen( L"PadHub/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0 );
	if ( !ses ) ses = WinHttpOpen( L"PadHub/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0 );
	HINTERNET con = ses ? WinHttpConnect( ses, host, uc.nPort, 0 ) : nullptr;
	HINTERNET req = con ? WinHttpOpenRequest( con, L"GET", full.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
		uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0 ) : nullptr;
	if ( req && WinHttpSendRequest( req, headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(), headers.empty() ? 0 : ( DWORD )-1L, WINHTTP_NO_REQUEST_DATA, 0, 0, 0 ) && WinHttpReceiveResponse( req, nullptr ) )
	{
		DWORD status = 0, len = sizeof( status );
		WinHttpQueryHeaders( req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &len, WINHTTP_NO_HEADER_INDEX );
		if ( statusOut ) *statusOut = status;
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

// ---------------------------------------------------------------------------
// Lookups (background thread): SteamGridDB search for a name, then the picked game's
// details and cover; cover art candidates from SteamGridDB and OpenRetro.
// ---------------------------------------------------------------------------
enum JobKind { JOB_DETAILS, JOB_SEARCH, JOB_COVERS, JOB_USECOVER };
struct Job { std::string path, name; int sgdb = 0; JobKind kind = JOB_DETAILS; std::string url; bool portrait = true; int gen = 0; int appid = 0; };
struct Result { std::string path, name, developer, year, about, image; int sgdb = 0; bool cover = false; bool coverOnly = false; };

static std::mutex s_lock;
static std::condition_variable s_wake;
static std::deque<Job> s_jobs;
static std::vector<Result> s_done;
static std::thread s_worker;
static bool s_quit = false;
static std::string s_searchTerm;                         // latest search asked for
static std::vector<std::pair<int, std::string>> s_searchHits;
static bool s_searchDone = false;
static int s_coverGen = 0;                               // latest cover search asked for
static std::vector<CoverPick> s_picks;
static std::vector<std::string> s_coverNotes;
static bool s_coversDone = false;
static std::string s_sgdbKey;

static std::string StripHtml( const std::string &in )
{
	std::string o;
	bool tag = false;
	for ( char c : in ) { if ( c == '<' ) tag = true; else if ( c == '>' ) tag = false; else if ( !tag ) o += c; }
	const char *ents[][ 2 ] = { { "&amp;", "&" }, { "&quot;", "\"" }, { "&#39;", "'" }, { "&lt;", "<" }, { "&gt;", ">" }, { "&reg;", "\xC2\xAE" }, { "&trade;", "\xE2\x84\xA2" } };
	for ( auto &e : ents ) for ( size_t p; ( p = o.find( e[ 0 ] ) ) != std::string::npos; ) o.replace( p, strlen( e[ 0 ] ), e[ 1 ] );
	return o;
}

// SteamGridDB (needs the user's own free API key, from Settings)
static std::string SgdbKey()
{
	std::lock_guard<std::mutex> l( s_lock );
	return s_sgdbKey;
}

static bool SgdbGet( const std::wstring &path, Json &out, DWORD *status = nullptr )
{
	std::string key = SgdbKey(), body;
	DWORD st = 0;
	if ( status ) *status = 0;
	if ( key.empty() ) return false;
	bool got = HttpGet( L"https://www.steamgriddb.com/api/v2" + path, body, L"Authorization: Bearer " + Wide( key ) + L"\r\n", &st );
	if ( status ) *status = st;
	bool ok = false;
	if ( got ) out = Json::parse( body, &ok );
	return got && ok && out.get( "data" );
}

static std::string YearOf( const Json &game )
{
	double t = game.num( "release_date" );
	if ( t <= 0 ) return "";
	time_t tt = ( time_t )t;
	struct tm tmv;
	if ( gmtime_s( &tmv, &tt ) ) return "";
	return std::to_string( tmv.tm_year + 1900 );
}

static const wchar_t *kGridQuery = L"?dimensions=600x900,342x482,660x930&mimes=image/png,image/jpeg&nsfw=false&humor=false";

// Details for a game the user picked: its name, year and a cover (the top portrait grid)
static void Lookup( const Job &job, Result &r )
{
	r.path = job.path;
	int id = job.sgdb;
	Json j;
	if ( !id && job.appid && SgdbGet( L"/games/steam/" + std::to_wstring( job.appid ), j ) ) id = ( int )j.get( "data" )->num( "id" );
	if ( !id ) return;   // no entry picked (or no key)
	r.sgdb = id;
	if ( SgdbGet( L"/games/id/" + std::to_wstring( id ), j ) )
	{
		const Json *d = j.get( "data" );
		r.name = d->str( "name" );
		r.year = YearOf( *d );
	}
	if ( SgdbGet( L"/grids/game/" + std::to_wstring( id ) + kGridQuery, j ) )
	{
		const Json *d = j.get( "data" );
		std::string url = d->a.empty() ? "" : d->a[ 0 ].str( "url" ), img;
		if ( !url.empty() && HttpGet( Wide( url ), img ) )
		{
			std::wstring dir = ExeFolder() + L"library\\";
			CreateDirectoryW( dir.c_str(), nullptr );
			std::string ext = url.substr( url.find_last_of( '.' ) );
			if ( ext != ".png" && ext != ".jpg" && ext != ".jpeg" ) ext = ".jpg";
			std::wstring file = dir + L"sgdb_" + std::to_wstring( id ) + Wide( ext );
			FILE *f = _wfopen( file.c_str(), L"wb" );
			if ( f ) { fwrite( img.data(), 1, img.size(), f ); fclose( f ); r.image = Utf8( file ); r.cover = true; }
		}
	}
	Log( "SteamGridDB: \"%s\" is game %d (%s %s)", job.name.c_str(), id, r.name.c_str(), r.year.c_str() );
}

// Games on SteamGridDB matching a name: (id, "Name (year)")
static void SearchGames( const std::string &term, std::vector<std::pair<int, std::string>> &hits )
{
	Json j;
	if ( !SgdbGet( L"/search/autocomplete/" + UrlEncode( term ), j ) ) return;
	for ( auto &g : j.get( "data" )->a )
	{
		if ( hits.size() >= 8 ) break;
		std::string y = YearOf( g );
		hits.push_back( { ( int )g.num( "id" ), g.str( "name" ) + ( y.empty() ? "" : " (" + y + ")" ) } );
	}
}

// ---------------------------------------------------------------------------
// Cover art from several sources. Candidates are downloaded as small previews to
// library\pick_<gen>_<n>.<ext>; the one picked is downloaded full size.
//   SteamGridDB: portrait grids; needs the user's own free API key (Settings).
//   OpenRetro:   box art from openretro.org's game database (mostly Amiga and
//                other retro systems); its pages are HTML, so this reads them.
// ---------------------------------------------------------------------------
static std::string ExtOf( const std::string &url )
{
	std::string u = url.substr( 0, url.find( '?' ) );
	size_t dot = u.find_last_of( '.' ), slash = u.find_last_of( '/' );
	std::string e = dot != std::string::npos && dot > slash ? u.substr( dot ) : "";
	for ( auto &c : e ) c = ( char )tolower( ( unsigned char )c );
	return e == ".png" || e == ".jpg" || e == ".jpeg" || e == ".webp" ? e : ".jpg";
}

static bool SaveFile( const std::wstring &file, const std::string &data )
{
	FILE *f = _wfopen( file.c_str(), L"wb" );
	if ( !f ) return false;
	fwrite( data.data(), 1, data.size(), f );
	fclose( f );
	return true;
}

static void ClearPickFiles()
{
	std::wstring dir = ExeFolder() + L"library\\";
	WIN32_FIND_DATAW fd;
	HANDLE h = FindFirstFileW( ( dir + L"pick_*" ).c_str(), &fd );
	if ( h == INVALID_HANDLE_VALUE ) return;
	do DeleteFileW( ( dir + fd.cFileName ).c_str() ); while ( FindNextFileW( h, &fd ) );
	FindClose( h );
}

// Downloads a preview and adds the candidate (if this search is still the latest)
static bool AddPick( int gen, CoverPick p, const std::string &thumbUrl )
{
	{
		std::lock_guard<std::mutex> l( s_lock );
		if ( gen != s_coverGen || s_quit ) return false;
	}
	std::string data;
	if ( !HttpGet( Wide( thumbUrl ), data ) ) return false;
	static int counter = 0;
	std::wstring dir = ExeFolder() + L"library\\";
	CreateDirectoryW( dir.c_str(), nullptr );
	std::wstring file = dir + L"pick_" + std::to_wstring( gen ) + L"_" + std::to_wstring( ++counter ) + Wide( ExtOf( thumbUrl ) );
	if ( !SaveFile( file, data ) ) return false;
	p.thumb = Utf8( file );
	std::lock_guard<std::mutex> l( s_lock );
	if ( gen != s_coverGen ) return false;
	s_picks.push_back( p );
	return true;
}

static void CoverNote( int gen, const std::string &note )
{
	Log( "Covers: %s", note.c_str() );
	std::lock_guard<std::mutex> l( s_lock );
	if ( gen == s_coverGen ) s_coverNotes.push_back( note );
}

static void CoversFromSteamGridDb( int gen, int sgdb, int appid, const std::string &term )
{
	std::string key;
	{
		std::lock_guard<std::mutex> l( s_lock );
		key = s_sgdbKey;
	}
	if ( key.empty() ) { CoverNote( gen, "SteamGridDB: add your free API key in Settings to see its covers" ); return; }
	std::wstring auth = L"Authorization: Bearer " + Wide( key ) + L"\r\n";
	const std::wstring api = L"https://www.steamgriddb.com/api/v2";
	const std::wstring query = L"?dimensions=600x900,342x482,660x930&mimes=image/png,image/jpeg&nsfw=false&humor=false";
	std::string body, label = term;
	DWORD status = 0;
	bool ok = false;
	Json grids;
	// the game's own entry if known, then its Steam shortcut's id, else the best name match
	if ( sgdb && HttpGet( api + L"/grids/game/" + std::to_wstring( sgdb ) + query, body, auth, &status ) )
		grids = Json::parse( body, &ok );
	else if ( appid && HttpGet( api + L"/grids/steam/" + std::to_wstring( appid ) + query, body, auth, &status ) )
		grids = Json::parse( body, &ok );
	if ( status == 401 || status == 403 ) { CoverNote( gen, "SteamGridDB didn't accept the API key (check it in Settings)" ); return; }
	const Json *data = ok ? grids.get( "data" ) : nullptr;
	if ( !data || data->a.empty() )
	{
		ok = false;
		if ( !HttpGet( api + L"/search/autocomplete/" + UrlEncode( term ), body, auth, &status ) )
		{
			CoverNote( gen, status == 401 || status == 403 ? "SteamGridDB didn't accept the API key (check it in Settings)" : "SteamGridDB: couldn't search (HTTP " + std::to_string( status ) + ")" );
			return;
		}
		Json found = Json::parse( body, &ok );
		const Json *games = ok ? found.get( "data" ) : nullptr;
		if ( !games || games->a.empty() ) { CoverNote( gen, "SteamGridDB: nothing called \"" + term + "\"" ); return; }
		label = games->a[ 0 ].str( "name" );
		int id = ( int )games->a[ 0 ].num( "id" );
		ok = false;
		if ( HttpGet( api + L"/grids/game/" + std::to_wstring( id ) + query, body, auth, &status ) ) grids = Json::parse( body, &ok );
		data = ok ? grids.get( "data" ) : nullptr;
	}
	int added = 0;
	if ( data )
		for ( auto &g : data->a )
		{
			if ( added >= 8 ) break;
			std::string full = g.str( "url" ), thumb = g.str( "thumb" );
			if ( full.empty() ) continue;
			if ( AddPick( gen, { "SteamGridDB", label, "", full, true }, thumb.empty() ? full : thumb ) ) ++added;
		}
	if ( !added ) CoverNote( gen, "SteamGridDB: no covers for \"" + label + "\"" );
}

static std::string Between( const std::string &s, size_t &at, const std::string &a, const std::string &b )
{
	size_t p = s.find( a, at );
	if ( p == std::string::npos ) { at = std::string::npos; return ""; }
	p += a.size();
	size_t q = s.find( b, p );
	if ( q == std::string::npos ) { at = std::string::npos; return ""; }
	at = q + b.size();
	return s.substr( p, q - p );
}

static void CoversFromOpenRetro( int gen, const std::string &term )
{
	// the site's own search: lower case words joined with +
	std::wstring q;
	std::string word;
	auto flush = [ & ] { if ( !word.empty() ) { if ( !q.empty() ) q += L"+"; q += UrlEncode( word ); word.clear(); } };
	for ( char c : term )
	{
		if ( c == ' ' || c == '-' || c == ':' ) flush();
		else if ( c != '\'' ) word += ( char )tolower( ( unsigned char )c );
	}
	flush();
	const std::string base = "https://openretro.org";
	std::string page;
	if ( q.empty() || !HttpGet( Wide( base ) + L"/browse?q=" + q + L"&unpublished=1", page ) )
	{
		CoverNote( gen, "OpenRetro: couldn't search" );
		return;
	}
	// read every result first, then try the best matches: exact title, then titles
	// starting with the name, then the rest (the site lists them alphabetically)
	struct Hit { std::string href, title, platform; int rank; };
	std::vector<Hit> hits;
	auto squash = []( const std::string &n ) { std::string o; for ( char c : n ) if ( isalnum( ( unsigned char )c ) ) o += ( char )tolower( ( unsigned char )c ); return o; };
	std::string want = squash( term );
	size_t at = 0;
	while ( at != std::string::npos && hits.size() < 200 )
	{
		size_t blk = page.find( "<div style='margin-bottom: 4px;'>", at );
		if ( blk == std::string::npos ) break;
		at = blk + 10;
		std::string href = Between( page, at, "<a href=\"/", "\"" );
		if ( at == std::string::npos ) break;
		// the link wraps a picture; the title follows the block, then the platform in grey
		size_t next = page.find( "<div style='margin-bottom: 4px;'>", at );
		size_t t = at;
		std::string title = StripHtml( Between( page, t, "</div>", " <span" ) );
		std::string platform = t != std::string::npos && ( next == std::string::npos || t < next ) ? StripHtml( Between( page, t, "#aaaaaa'>", "</span>" ) ) : "";
		if ( next != std::string::npos && t != std::string::npos && t > next ) title.clear();
		for ( size_t p; ( p = platform.find( "&nbsp;" ) ) != std::string::npos; ) platform.replace( p, 6, " " );
		while ( !title.empty() && isspace( ( unsigned char )title.back() ) ) title.pop_back();
		while ( !title.empty() && isspace( ( unsigned char )title[ 0 ] ) ) title.erase( 0, 1 );
		std::string sq = squash( title );
		int rank = sq == want ? 0 : sq.compare( 0, want.size(), want ) == 0 ? 1 : 2;
		hits.push_back( { href, title, platform, rank } );
	}
	std::stable_sort( hits.begin(), hits.end(), []( const Hit &x, const Hit &y ) { return x.rank < y.rank; } );
	int added = 0, looked = 0;
	for ( auto &h : hits )
	{
		if ( looked >= 6 || added >= 4 ) break;
		++looked;
		std::string game;
		if ( !HttpGet( Wide( base + "/" + h.href + "/edit" ), game ) ) continue;
		size_t g = game.find( ">front_sha1</td>" );
		if ( g == std::string::npos ) continue;
		std::string img = Between( game, g, "<div><a href=\"", "\"" );
		if ( img.empty() ) continue;
		for ( size_t p; ( p = img.find( "&amp;" ) ) != std::string::npos; ) img.replace( p, 5, "&" );
		if ( img.compare( 0, 4, "http" ) ) img = base + ( img[ 0 ] == '/' ? "" : "/" ) + img;
		img += img.find( '?' ) == std::string::npos ? "?s=512" : "&s=512";
		std::string label = h.title.empty() ? term : h.title + ( h.platform.empty() ? "" : " (" + h.platform + ")" );
		if ( AddPick( gen, { "OpenRetro", label, "", img, true }, img ) ) ++added;
	}
	if ( !added ) CoverNote( gen, "OpenRetro: no box art for \"" + term + "\"" );
}

static void FindCoversJob( const Job &job )
{
	CoversFromSteamGridDb( job.gen, job.sgdb, job.appid, job.name );
	CoversFromOpenRetro( job.gen, job.name );
	std::lock_guard<std::mutex> l( s_lock );
	if ( job.gen == s_coverGen ) s_coversDone = true;
}

static void UseCoverJob( const Job &job, Result &r )
{
	r.path = job.path;
	r.coverOnly = true;
	std::string data;
	if ( !HttpGet( Wide( job.url ), data ) ) { Log( "Cover download failed: %s", job.url.c_str() ); return; }
	std::wstring dir = ExeFolder() + L"library\\";
	CreateDirectoryW( dir.c_str(), nullptr );
	unsigned h = 2166136261u;
	for ( unsigned char c : job.url ) h = ( h ^ c ) * 16777619u;
	wchar_t name[ 40 ];
	swprintf( name, 40, L"cover_%08x", h );
	std::wstring file = dir + name + Wide( ExtOf( job.url ) );
	if ( SaveFile( file, data ) ) { r.image = Utf8( file ); r.cover = job.portrait; }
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
		if ( job.kind == JOB_COVERS ) { FindCoversJob( job ); continue; }
		if ( job.kind == JOB_USECOVER )
		{
			Result r;
			UseCoverJob( job, r );
			std::lock_guard<std::mutex> l( s_lock );
			s_done.push_back( r );
			continue;
		}
		if ( job.kind == JOB_SEARCH )
		{
			std::vector<std::pair<int, std::string>> hits;
			SearchGames( job.name, hits );
			std::lock_guard<std::mutex> l( s_lock );
			if ( job.name == s_searchTerm ) { s_searchHits = hits; s_searchDone = true; }
			continue;
		}
		Result r;
		Lookup( job, r );
		std::lock_guard<std::mutex> l( s_lock );
		s_done.push_back( r );
	}
}

static void Queue( const Job &job )
{
	if ( !s_worker.joinable() ) s_worker = std::thread( WorkerMain );
	std::lock_guard<std::mutex> l( s_lock );
	if ( job.kind == JOB_SEARCH ) { s_searchTerm = job.name; s_searchDone = false; s_searchHits.clear(); s_jobs.push_front( job ); }
	else if ( job.kind == JOB_COVERS )
	{
		// drop older cover searches still waiting
		s_jobs.erase( std::remove_if( s_jobs.begin(), s_jobs.end(), []( const Job &j ) { return j.kind == JOB_COVERS; } ), s_jobs.end() );
		s_jobs.push_front( job );
	}
	else s_jobs.push_back( job );
	s_wake.notify_one();
}

bool Library::HttpGetUrl( const std::wstring &url, std::string &out, const std::wstring &headers, unsigned long *status )
{
	DWORD st = 0;
	bool ok = HttpGet( url, out, headers, &st );
	if ( status ) *status = st;
	return ok;
}

void Library::Search( const std::string &name ) { Queue( { "", name, 0, JOB_SEARCH } ); }

void Library::FindCovers( int i, const std::string &term )
{
	if ( i < 0 || i >= ( int )s_games.size() ) return;
	Job job;
	job.kind = JOB_COVERS;
	job.path = s_games[ i ].path;
	job.name = term;
	job.sgdb = s_games[ i ].sgdb;
	job.appid = s_games[ i ].appid;
	{
		std::lock_guard<std::mutex> l( s_lock );
		job.gen = ++s_coverGen;
		s_picks.clear();
		s_coverNotes.clear();
		s_coversDone = false;
	}
	ClearPickFiles();
	Queue( job );
}

bool Library::CoverResults( std::vector<CoverPick> &out, std::vector<std::string> &notes )
{
	std::lock_guard<std::mutex> l( s_lock );
	out = s_picks;
	notes = s_coverNotes;
	return s_coversDone;
}

void Library::UseCover( int i, const CoverPick &pick )
{
	if ( i < 0 || i >= ( int )s_games.size() ) return;
	Job job;
	job.kind = JOB_USECOVER;
	job.path = s_games[ i ].path;
	job.url = pick.url;
	job.portrait = pick.portrait;
	Queue( job );
}

void Library::SetSteamGridDbKey( const std::string &key )
{
	std::lock_guard<std::mutex> l( s_lock );
	s_sgdbKey = key;
}

void Library::TestCovers( const std::string &term )
{
	Job job;
	job.kind = JOB_COVERS;
	job.name = term;
	{
		std::lock_guard<std::mutex> l( s_lock );
		job.gen = ++s_coverGen;
	}
	FindCoversJob( job );
	std::lock_guard<std::mutex> l( s_lock );
	for ( auto &p : s_picks ) Log( "Cover: %s \"%s\" %s -> %s", p.source.c_str(), p.label.c_str(), p.url.c_str(), p.thumb.c_str() );
	Log( "Covers: %d found for \"%s\"", ( int )s_picks.size(), term.c_str() );
}

bool Library::SearchResults( std::vector<std::pair<int, std::string>> &out )
{
	std::lock_guard<std::mutex> l( s_lock );
	out = s_searchHits;
	return s_searchDone;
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

std::vector<std::string> Library::NameOptions( const std::wstring &path, int *steamAppId )
{
	std::vector<std::wstring> opts;
	size_t slash = path.find_last_of( L"\\/" ), dot = path.find_last_of( L'.' );
	std::wstring stem = path.substr( slash + 1, ( dot != std::wstring::npos && dot > slash ? dot : path.size() ) - slash - 1 );
	std::wstring ext = dot != std::wstring::npos && dot > slash ? path.substr( dot ) : L"";
	*steamAppId = 0;
	if ( !_wcsicmp( ext.c_str(), L".url" ) )
	{
		// Steam shortcut: URL=steam://rungameid/<appid>
		FILE *f = _wfopen( path.c_str(), L"rb" );
		if ( f )
		{
			char line[ 512 ];
			while ( fgets( line, sizeof( line ), f ) )
				if ( const char *p = strstr( line, "steam://rungameid/" ) ) *steamAppId = atoi( p + 18 );
			fclose( f );
		}
	}
	if ( !_wcsicmp( ext.c_str(), L".exe" ) )
	{
		opts.push_back( VersionString( path, L"ProductName" ) );
		opts.push_back( VersionString( path, L"FileDescription" ) );
	}
	// the game's folder, skipping folders like bin / Binaries / Win64
	std::wstring dir = slash != std::wstring::npos ? path.substr( 0, slash ) : L"";
	for ( int up = 0; up < 3 && !dir.empty(); ++up )
	{
		size_t s2 = dir.find_last_of( L"\\/" );
		std::wstring folder = dir.substr( s2 == std::wstring::npos ? 0 : s2 + 1 );
		static const wchar_t *skip[] = { L"bin", L"bin32", L"bin64", L"binaries", L"win32", L"win64", L"x64", L"x86", L"game", L"release" };
		bool generic = folder.size() <= 2 || folder.find( L':' ) != std::wstring::npos;
		for ( auto *k : skip ) if ( !_wcsicmp( folder.c_str(), k ) ) generic = true;
		if ( !generic ) { opts.push_back( folder ); break; }
		if ( s2 == std::wstring::npos ) break;
		dir = dir.substr( 0, s2 );
	}
	opts.push_back( stem );

	std::vector<std::string> out;
	for ( auto &o : opts )
	{
		std::string u = Utf8( o );
		while ( !u.empty() && u.back() == ' ' ) u.pop_back();
		if ( u.size() < 2 ) continue;
		bool dup = false;
		for ( auto &e : out ) if ( _stricmp( e.c_str(), u.c_str() ) == 0 ) dup = true;
		if ( !dup ) out.push_back( u );
	}
	return out;
}

static void SortGames();
void Library::Add( const std::wstring &path, const std::string &name, int sgdb, int steamAppId )
{
	LibGame g;
	g.path = Utf8( path );
	g.name = name;
	g.sgdb = sgdb;
	g.appid = steamAppId;
	g.looked = !sgdb && !steamAppId;
	s_games.push_back( g );
	SortGames();
	Save();
	if ( !g.looked ) { Job job; job.path = g.path; job.name = g.name; job.sgdb = sgdb; job.appid = steamAppId; Queue( job ); }
}

// ---------------------------------------------------------------------------
// Storage (kept in alphabetical order)
// ---------------------------------------------------------------------------
static void SortGames()
{
	std::stable_sort( s_games.begin(), s_games.end(), []( const LibGame &a, const LibGame &b ) { return _stricmp( a.name.c_str(), b.name.c_str() ) < 0; } );
}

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
			g.name = gj.str( "name" ); g.path = gj.str( "path" ); g.appid = ( int )gj.num( "appid" ); g.sgdb = ( int )gj.num( "sgdb" ); g.args = gj.str( "args" );
			g.developer = gj.str( "developer" ); g.year = gj.str( "year" ); g.about = gj.str( "about" ); g.image = gj.str( "image" );
			g.looked = gj.num( "looked" ) != 0;
			g.cover = gj.num( "cover" ) != 0;
			if ( g.path.empty() ) continue;
			s_games.push_back( g );
			if ( !g.looked && ( g.sgdb || g.appid ) ) { Job job; job.path = g.path; job.name = g.name; job.sgdb = g.sgdb; job.appid = g.appid; Queue( job ); }   // retry details that never arrived
		}
	SortGames();
}

void Library::Save()
{
	Json list = Json::array();
	for ( auto &g : s_games )
	{
		Json gj = Json::object();
		gj.set( "name", g.name ); gj.set( "path", g.path ); gj.set( "appid", g.appid ); gj.set( "sgdb", g.sgdb ); gj.set( "args", g.args );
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

void Library::Update( int i, const std::string &name, int sgdb )
{
	if ( i < 0 || i >= ( int )s_games.size() ) return;
	LibGame &g = s_games[ i ];
	g.name = name;
	g.sgdb = sgdb;
	g.developer.clear(); g.year.clear(); g.about.clear();
	g.looked = sgdb == 0;
	Job job;
	job.path = g.path; job.name = g.name; job.sgdb = sgdb;
	SortGames();
	Save();
	if ( sgdb ) Queue( job );   // the old cover stays until a new one arrives
}

void Library::SetArgs( int i, const std::string &args )
{
	if ( i < 0 || i >= ( int )s_games.size() ) return;
	s_games[ i ].args = args;
	Save();
}

void Library::Remove( int i )
{
	if ( i < 0 || i >= ( int )s_games.size() ) return;
	s_games.erase( s_games.begin() + i );
	Save();
}

// Launch options work like Steam's: plain options are passed to the game; with %command%
// the whole line runs and %command% becomes the game (e.g. "start /high %command% -windowed").
void Library::Launch( int i )
{
	if ( i < 0 || i >= ( int )s_games.size() ) return;
	const LibGame &g = s_games[ i ];
	std::wstring path = Wide( g.path ), args = Wide( g.args );
	std::wstring dir = path.substr( 0, path.find_last_of( L"\\/" ) );
	HINSTANCE r;
	size_t at = args.find( L"%command%" );
	if ( at != std::wstring::npos )
	{
		std::wstring line = args;
		line.replace( at, 9, L"\"" + path + L"\"" );
		r = ShellExecuteW( nullptr, L"open", L"cmd.exe", ( L"/c \"" + line + L"\"" ).c_str(), dir.c_str(), SW_HIDE );
	}
	else r = ShellExecuteW( nullptr, L"open", path.c_str(), args.empty() ? nullptr : args.c_str(), dir.c_str(), SW_SHOWNORMAL );
	Log( "Launch %s %s: %s", g.name.c_str(), g.args.c_str(), ( INT_PTR )r > 32 ? "ok" : "failed" );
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
			if ( r.coverOnly ) { if ( !r.image.empty() ) { g.image = r.image; g.cover = r.cover; } continue; }
			g.looked = true;
			if ( !r.sgdb ) continue;
			g.sgdb = r.sgdb;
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
