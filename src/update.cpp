#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <stdio.h>
#include <thread>
#include <mutex>
#include <vector>
#include "update.h"
#include "version.h"
#include "library.h"
#include "json.h"
#include "log.h"

// Releases are published by .github/workflows/release.yml as pad-hub-win32.zip
// (pad-hub.exe, SDL2.dll, assets\).
static const wchar_t *kLatest = L"https://api.github.com/repos/T3chnobone/Pad-Hub/releases/latest";

static std::mutex s_lock;
static Update::State s_state = Update::IDLE;
static std::string s_latest, s_message, s_zipUrl;
static std::wstring s_staged;          // folder holding the unpacked new version

static void Set( Update::State st, const std::string &msg )
{
	std::lock_guard<std::mutex> l( s_lock );
	s_state = st;
	s_message = msg;
	if ( st == Update::FAILED ) Log( "Update: %s", msg.c_str() );
}

static std::wstring Wide( const std::string &s )
{
	if ( s.empty() ) return L"";
	int n = MultiByteToWideChar( CP_UTF8, 0, s.c_str(), ( int )s.size(), nullptr, 0 );
	std::wstring w( n, 0 );
	MultiByteToWideChar( CP_UTF8, 0, s.c_str(), ( int )s.size(), &w[ 0 ], n );
	return w;
}

// "v1.2.10" -> {1,2,10}
static std::vector<int> Parts( const std::string &v )
{
	std::vector<int> p;
	int cur = -1;
	for ( char c : v )
	{
		if ( c >= '0' && c <= '9' ) cur = ( cur < 0 ? 0 : cur * 10 ) + ( c - '0' );
		else if ( c == '.' ) { p.push_back( std::max( cur, 0 ) ); cur = -1; }
		else if ( c == '-' || c == '+' ) break;
	}
	if ( cur >= 0 ) p.push_back( cur );
	return p;
}

static bool Newer( const std::string &a, const std::string &b )   // a newer than b
{
	std::vector<int> x = Parts( a ), y = Parts( b );
	for ( size_t i = 0; i < std::max( x.size(), y.size() ); ++i )
	{
		int u = i < x.size() ? x[ i ] : 0, v = i < y.size() ? y[ i ] : 0;
		if ( u != v ) return u > v;
	}
	return false;
}

const char *Update::Version() { return PADHUB_VERSION; }

Update::State Update::GetState() { std::lock_guard<std::mutex> l( s_lock ); return s_state; }
std::string Update::Latest() { std::lock_guard<std::mutex> l( s_lock ); return s_latest; }
std::string Update::Message() { std::lock_guard<std::mutex> l( s_lock ); return s_message; }

void Update::Check()
{
	State st = GetState();
	if ( st == CHECKING || st == DOWNLOADING || st == READY ) return;
	Set( CHECKING, "" );
	std::thread( [] {
		std::string body;
		unsigned long status = 0;
		if ( !Library::HttpGetUrl( kLatest, body, L"Accept: application/vnd.github+json\r\n", &status ) )
		{
			if ( status == 404 ) Set( UP_TO_DATE, "No releases have been published yet." );
			else Set( FAILED, status ? "GitHub answered HTTP " + std::to_string( status ) + "." : "Couldn't reach GitHub. Check the internet connection." );
			return;
		}
		bool ok = false;
		Json j = Json::parse( body, &ok );
		std::string tag = ok ? j.str( "tag_name" ) : "";
		if ( tag.empty() ) { Set( FAILED, "GitHub's answer didn't name a release." ); return; }
		std::string zip;
		if ( const Json *assets = j.get( "assets" ) )
			for ( auto &a : assets->a )
			{
				std::string n = a.str( "name" ), u = a.str( "browser_download_url" );
				if ( n.size() > 4 && n.substr( n.size() - 4 ) == ".zip" && ( zip.empty() || n.find( "win32" ) != std::string::npos ) ) zip = u;
			}
		std::string ver = tag[ 0 ] == 'v' || tag[ 0 ] == 'V' ? tag.substr( 1 ) : tag;
		{
			std::lock_guard<std::mutex> l( s_lock );
			s_latest = ver;
			s_zipUrl = zip;
		}
		if ( !Newer( ver, PADHUB_VERSION ) ) Set( UP_TO_DATE, "" );
		else if ( zip.empty() ) Set( FAILED, "Version " + ver + " has no download for Windows yet." );
		else Set( AVAILABLE, "" );
	} ).detach();
}

static bool Run( const std::wstring &cmd, DWORD waitMs )
{
	STARTUPINFOW si = { sizeof( si ) };
	PROCESS_INFORMATION pi = {};
	std::wstring c = cmd;
	if ( !CreateProcessW( nullptr, &c[ 0 ], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi ) ) return false;
	DWORD code = 1;
	if ( waitMs ) { WaitForSingleObject( pi.hProcess, waitMs ); GetExitCodeProcess( pi.hProcess, &code ); }
	CloseHandle( pi.hThread );
	CloseHandle( pi.hProcess );
	return !waitMs || code == 0;
}

void Update::Install()
{
	if ( GetState() != AVAILABLE ) return;
	Set( DOWNLOADING, "" );
	std::thread( [] {
		std::string url;
		{
			std::lock_guard<std::mutex> l( s_lock );
			url = s_zipUrl;
		}
		std::string data;
		if ( !Library::HttpGetUrl( Wide( url ), data, L"", nullptr ) || data.size() < 1000 ) { Set( FAILED, "The download didn't finish." ); return; }
		wchar_t tmp[ MAX_PATH ];
		GetTempPathW( MAX_PATH, tmp );
		std::wstring dir = std::wstring( tmp ) + L"PadHubUpdate\\";
		Run( L"cmd.exe /c rmdir /s /q \"" + dir + L"\"", 15000 );
		CreateDirectoryW( dir.c_str(), nullptr );
		std::wstring zip = dir + L"update.zip", out = dir + L"new\\";
		FILE *f = _wfopen( zip.c_str(), L"wb" );
		if ( !f ) { Set( FAILED, "Couldn't save the download." ); return; }
		fwrite( data.data(), 1, data.size(), f );
		fclose( f );
		CreateDirectoryW( out.c_str(), nullptr );
		// Windows 10 and 11 come with tar, which unpacks zip files
		wchar_t sys[ MAX_PATH ];
		GetSystemDirectoryW( sys, MAX_PATH );
		if ( !Run( L"\"" + std::wstring( sys ) + L"\\tar.exe\" -xf \"" + zip + L"\" -C \"" + out + L"\"", 60000 ) ) { Set( FAILED, "Couldn't unpack the download." ); return; }
		// the exe may sit in a folder inside the zip
		std::wstring root = out;
		if ( GetFileAttributesW( ( root + L"pad-hub.exe" ).c_str() ) == INVALID_FILE_ATTRIBUTES )
		{
			WIN32_FIND_DATAW fd;
			HANDLE h = FindFirstFileW( ( out + L"*" ).c_str(), &fd );
			if ( h != INVALID_HANDLE_VALUE )
			{
				do
					if ( ( fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ) && fd.cFileName[ 0 ] != L'.' &&
						GetFileAttributesW( ( out + fd.cFileName + L"\\pad-hub.exe" ).c_str() ) != INVALID_FILE_ATTRIBUTES )
						root = out + fd.cFileName + L"\\";
				while ( FindNextFileW( h, &fd ) );
				FindClose( h );
			}
		}
		if ( GetFileAttributesW( ( root + L"pad-hub.exe" ).c_str() ) == INVALID_FILE_ATTRIBUTES ) { Set( FAILED, "The download has no pad-hub.exe in it." ); return; }
		{
			std::lock_guard<std::mutex> l( s_lock );
			s_staged = root;
		}
		Set( READY, "" );
	} ).detach();
}

// Writes a small script that waits for this Pad Hub to quit, copies the new files over
// it (settings, games and covers aren't in the download, so they stay), and starts it.
bool Update::Restart()
{
	std::wstring staged;
	{
		std::lock_guard<std::mutex> l( s_lock );
		staged = s_staged;
	}
	if ( staged.empty() ) return false;
	wchar_t exe[ MAX_PATH ];
	GetModuleFileNameW( nullptr, exe, MAX_PATH );
	std::wstring self = exe, dir = self.substr( 0, self.find_last_of( L'\\' ) );
	std::wstring script = staged + L"..\\install.cmd";
	if ( staged.size() > 4 && staged.substr( staged.size() - 4 ) == L"new\\" ) script = staged.substr( 0, staged.size() - 4 ) + L"install.cmd";
	DWORD pid = GetCurrentProcessId();
	wchar_t line[ 2048 ];
	std::wstring text = L"@echo off\r\n";
	swprintf( line, 2048, L":wait\r\ntasklist /FI \"PID eq %lu\" /NH | find \"%lu\" >nul && (timeout /t 1 /nobreak >nul & goto wait)\r\n", pid, pid );
	text += line;
	swprintf( line, 2048, L"robocopy \"%ls\" \"%ls\" /E /R:5 /W:1 /NFL /NDL /NJH /NJS >nul\r\n", staged.substr( 0, staged.size() - 1 ).c_str(), dir.c_str() );
	text += line;
	swprintf( line, 2048, L"start \"\" \"%ls\"\r\n", self.c_str() );
	text += line;
	// batch files are read in the console's code page
	int n = WideCharToMultiByte( CP_OEMCP, 0, text.c_str(), ( int )text.size(), nullptr, 0, nullptr, nullptr );
	std::string bytes( n, 0 );
	WideCharToMultiByte( CP_OEMCP, 0, text.c_str(), ( int )text.size(), &bytes[ 0 ], n, nullptr, nullptr );
	FILE *f = _wfopen( script.c_str(), L"wb" );
	if ( !f ) return false;
	fwrite( bytes.data(), 1, bytes.size(), f );
	fclose( f );
	Log( "Update: installing %s from %ls", s_latest.c_str(), staged.c_str() );
	return Run( L"cmd.exe /c \"" + script + L"\"", 0 );
}
