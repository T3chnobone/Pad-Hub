#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <stdio.h>
#include <thread>
#include <mutex>
#include <algorithm>
#include <wctype.h>
#include "catalog.h"
#include "library.h"
#include "json.h"
#include "log.h"

static const wchar_t *kOwner = L"T3chnobone";

static std::mutex s_lock;
static std::vector<Catalog::Entry> s_entries;
static std::string s_note;
static bool s_done = false, s_busy = false;
static int s_installState = 0;
static std::string s_installNote, s_installName;
static std::wstring s_installExe;

static std::wstring Wide( const std::string &s )
{
	if ( s.empty() ) return L"";
	int n = MultiByteToWideChar( CP_UTF8, 0, s.c_str(), ( int )s.size(), nullptr, 0 );
	std::wstring w( n, 0 );
	MultiByteToWideChar( CP_UTF8, 0, s.c_str(), ( int )s.size(), &w[ 0 ], n );
	return w;
}

static std::wstring GamesDir()
{
	wchar_t p[ MAX_PATH ];
	GetModuleFileNameW( nullptr, p, MAX_PATH );
	std::wstring d = p;
	return d.substr( 0, d.find_last_of( L'\\' ) + 1 ) + L"games\\";
}

static std::wstring RepoFolder( const std::string &repo )
{
	std::string n = repo.substr( repo.find( '/' ) + 1 );
	return GamesDir() + Wide( n ) + L"\\";
}

static std::string Pretty( const std::string &repo )
{
	std::string n = repo.substr( repo.find( '/' ) + 1 ), o;
	for ( char c : n ) o += c == '-' || c == '_' ? ' ' : c;
	return o;
}

static const wchar_t *kJson = L"Accept: application/vnd.github+json\r\n";

void Catalog::Refresh()
{
	{
		std::lock_guard<std::mutex> l( s_lock );
		if ( s_busy ) return;
		s_busy = true;
		s_done = false;
		s_note.clear();
		s_entries.clear();
	}
	std::thread( [] {
		std::vector<Entry> list;
		std::string body, note;
		unsigned long status = 0;
		if ( !Library::HttpGetUrl( std::wstring( L"https://api.github.com/users/" ) + kOwner + L"/repos?per_page=100&sort=updated", body, kJson, &status ) )
			note = status == 403 ? "GitHub is limiting requests right now. Try again in a while." : "Couldn't reach GitHub. Check the internet connection.";
		else
		{
			bool ok = false;
			Json repos = Json::parse( body, &ok );
			for ( auto &r : repos.a )
			{
				if ( r.has( "archived" ) && r.get( "archived" )->b ) continue;
				std::string full = r.str( "full_name" );
				if ( full.empty() || _stricmp( r.str( "name" ).c_str(), "Pad-Hub" ) == 0 ) continue;
				Entry e;
				e.repo = full;
				e.name = Pretty( full );
				e.about = r.str( "description" );
				if ( const Json *topics = r.get( "topics" ) )
					for ( auto &t : topics->a ) if ( t.s == "pad-hub" || t.s == "padhub" || t.s == "pad-hub-game" ) e.compatible = true;
				// only repositories with a release that has a Windows zip can be installed
				std::string rel;
				if ( !Library::HttpGetUrl( L"https://api.github.com/repos/" + Wide( full ) + L"/releases/latest", rel, kJson, &status ) ) continue;
				Json rj = Json::parse( rel, &ok );
				if ( !ok ) continue;
				e.version = rj.str( "tag_name" );
				if ( const Json *assets = rj.get( "assets" ) )
					for ( auto &a : assets->a )
					{
						std::string n = a.str( "name" ), lower;
						for ( char c : n ) lower += ( char )tolower( ( unsigned char )c );
						if ( lower.size() < 5 || lower.substr( lower.size() - 4 ) != ".zip" ) continue;
						bool other = lower.find( "linux" ) != std::string::npos || lower.find( "mac" ) != std::string::npos || lower.find( "source" ) != std::string::npos;
						if ( other ) continue;
						if ( e.zipUrl.empty() || lower.find( "win" ) != std::string::npos ) e.zipUrl = a.str( "browser_download_url" );
					}
				if ( e.zipUrl.empty() ) continue;
				e.installed = GetFileAttributesW( RepoFolder( full ).c_str() ) != INVALID_FILE_ATTRIBUTES;
				list.push_back( e );
			}
			std::stable_sort( list.begin(), list.end(), []( const Entry &a, const Entry &b ) { return a.compatible > b.compatible; } );
			if ( list.empty() ) note = "None of the repositories has a Windows release (a .zip) to install yet.";
		}
		std::lock_guard<std::mutex> l( s_lock );
		s_entries = list;
		s_note = note;
		s_done = true;
		s_busy = false;
	} ).detach();
}

bool Catalog::Results( std::vector<Entry> &out, std::string &note )
{
	std::lock_guard<std::mutex> l( s_lock );
	out = s_entries;
	note = s_note;
	return s_done;
}

static bool Run( const std::wstring &cmd, DWORD waitMs )
{
	STARTUPINFOW si = { sizeof( si ) };
	PROCESS_INFORMATION pi = {};
	std::wstring c = cmd;
	if ( !CreateProcessW( nullptr, &c[ 0 ], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi ) ) return false;
	DWORD code = 1;
	WaitForSingleObject( pi.hProcess, waitMs );
	GetExitCodeProcess( pi.hProcess, &code );
	CloseHandle( pi.hThread );
	CloseHandle( pi.hProcess );
	return code == 0;
}

// The game's exe: padhub.json's "exe" if the build has one, else the biggest exe
static void FindExe( const std::wstring &dir, int depth, std::wstring &best, ULONGLONG &bestSize )
{
	WIN32_FIND_DATAW fd;
	HANDLE h = FindFirstFileW( ( dir + L"*" ).c_str(), &fd );
	if ( h == INVALID_HANDLE_VALUE ) return;
	do
	{
		std::wstring n = fd.cFileName;
		if ( n == L"." || n == L".." ) continue;
		if ( fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ) { if ( depth < 3 ) FindExe( dir + n + L"\\", depth + 1, best, bestSize ); continue; }
		if ( n.size() < 5 || _wcsicmp( n.c_str() + n.size() - 4, L".exe" ) ) continue;
		std::wstring lower = n;
		for ( auto &c : lower ) c = towlower( c );
		if ( lower.find( L"unins" ) != std::wstring::npos || lower.find( L"setup" ) != std::wstring::npos || lower.find( L"crash" ) != std::wstring::npos || lower.find( L"redist" ) != std::wstring::npos ) continue;
		ULONGLONG size = ( ( ULONGLONG )fd.nFileSizeHigh << 32 ) | fd.nFileSizeLow;
		if ( size > bestSize ) { bestSize = size; best = dir + n; }
	} while ( FindNextFileW( h, &fd ) );
	FindClose( h );
}

void Catalog::Install( int i )
{
	Entry e;
	{
		std::lock_guard<std::mutex> l( s_lock );
		if ( i < 0 || i >= ( int )s_entries.size() || s_installState == 1 ) return;
		e = s_entries[ i ];
		s_installState = 1;
		s_installNote = "Downloading " + e.name + " " + e.version + "...";
		s_installName = e.name;
	}
	std::thread( [ e ] {
		auto fail = [ & ]( const std::string &why ) {
			Log( "Install %s: %s", e.repo.c_str(), why.c_str() );
			std::lock_guard<std::mutex> l( s_lock );
			s_installState = 3;
			s_installNote = why;
		};
		std::string data;
		if ( !Library::HttpGetUrl( Wide( e.zipUrl ), data, L"", nullptr ) || data.size() < 100 ) { fail( "The download didn't finish." ); return; }
		std::wstring dir = RepoFolder( e.repo );
		CreateDirectoryW( GamesDir().c_str(), nullptr );
		CreateDirectoryW( dir.c_str(), nullptr );
		std::wstring zip = GamesDir() + L"download.zip";
		FILE *f = _wfopen( zip.c_str(), L"wb" );
		if ( !f ) { fail( "Couldn't save the download." ); return; }
		fwrite( data.data(), 1, data.size(), f );
		fclose( f );
		wchar_t sys[ MAX_PATH ];
		GetSystemDirectoryW( sys, MAX_PATH );
		bool ok = Run( L"\"" + std::wstring( sys ) + L"\\tar.exe\" -xf \"" + zip + L"\" -C \"" + dir + L"\"", 300000 );
		DeleteFileW( zip.c_str() );
		if ( !ok ) { fail( "Couldn't unpack the download." ); return; }
		std::wstring exe;
		// padhub.json: {"exe": "bin/game.exe", "name": "..."}
		std::string name = e.name;
		FILE *mf = _wfopen( ( dir + L"padhub.json" ).c_str(), L"rb" );
		if ( mf )
		{
			std::string text;
			char buf[ 2048 ];
			size_t n;
			while ( ( n = fread( buf, 1, sizeof( buf ), mf ) ) > 0 ) text.append( buf, n );
			fclose( mf );
			bool jok = false;
			Json m = Json::parse( text, &jok );
			if ( jok && !m.str( "exe" ).empty() )
			{
				std::wstring p = dir + Wide( m.str( "exe" ) );
				for ( auto &c : p ) if ( c == L'/' ) c = L'\\';
				if ( GetFileAttributesW( p.c_str() ) != INVALID_FILE_ATTRIBUTES ) exe = p;
			}
			if ( jok && !m.str( "name" ).empty() ) name = m.str( "name" );
		}
		ULONGLONG size = 0;
		if ( exe.empty() ) FindExe( dir, 0, exe, size );
		if ( exe.empty() ) { fail( "The download has no exe in it." ); return; }
		Log( "Installed %s %s", e.repo.c_str(), e.version.c_str() );
		std::lock_guard<std::mutex> l( s_lock );
		s_installState = 2;
		s_installExe = exe;
		s_installName = name;
		s_installNote = "";
		for ( auto &x : s_entries ) if ( x.repo == e.repo ) x.installed = true;
	} ).detach();
}

int Catalog::InstallState( std::string &note, std::wstring &exe, std::string &name )
{
	std::lock_guard<std::mutex> l( s_lock );
	note = s_installNote;
	exe = s_installExe;
	name = s_installName;
	return s_installState;
}

void Catalog::ClearInstall()
{
	std::lock_guard<std::mutex> l( s_lock );
	if ( s_installState != 1 ) { s_installState = 0; s_installNote.clear(); s_installExe.clear(); }
}
