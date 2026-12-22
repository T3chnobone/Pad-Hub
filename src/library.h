// Game library for the Full interface: games the user added (exe or shortcut), with
// name, developer, year, description and header art looked up on the Steam store.
// Saved in games.json next to the exe; art is cached in the library folder.
#pragma once
#include <string>
#include <vector>

struct LibGame
{
	std::string name;        // shown name (Steam's once matched)
	std::string path;        // exe, .lnk or .url to start
	int appid = 0;           // Steam app id, 0 if unknown
	std::string developer, year, about;
	std::string image;       // cached cover art (full path, UTF-8), "" if none
	bool cover = false;      // image is a portrait 600x900 cover (else a 460x215 store header)
	bool looked = false;     // Steam lookup finished (matched or not)
};

// A cover art candidate from one of the sources (Steam, SteamGridDB, OpenRetro)
struct CoverPick
{
	std::string source;      // "Steam", "SteamGridDB", "OpenRetro"
	std::string label;       // what it's for (the matched game's name)
	std::string thumb;       // downloaded preview (full path, UTF-8)
	std::string url;         // full-size image to download if picked
	bool portrait = true;    // box / library art (else a landscape header)
};

namespace Library
{
	void Load();
	void Save();
	std::vector<LibGame> &Games();
	// Adding a game: the user picks its name from NameOptions (folder, exe, file details), then
	// picks its Steam entry from a search on that name (or none). Nothing is matched automatically.
	std::vector<std::string> NameOptions( const std::wstring &path, int *steamAppId );
	void Search( const std::string &name );                 // Steam store search, in the background
	bool SearchResults( std::vector<std::pair<int, std::string>> &out );   // true once the search has finished
	void Add( const std::wstring &path, const std::string &name, int appid );   // appid 0: no Steam details
	void Update( int i, const std::string &name, int appid );   // re-scrape: new name / Steam entry
	void Remove( int i );
	void Launch( int i );
	// Cover art: look for candidates from every source for game i, searching for term
	void FindCovers( int i, const std::string &term );
	bool CoverResults( std::vector<CoverPick> &out, std::vector<std::string> &notes );   // true once all sources finished
	void UseCover( int i, const CoverPick &pick );         // downloads it in the background, then sets it
	void SetSteamGridDbKey( const std::string &key );      // from Settings (kept in pad-hub.ini, never in the repo)
	void TestCovers( const std::string &term );            // --test-covers: logs what each source finds
	bool Poll();
	bool HttpGetUrl( const std::wstring &url, std::string &out, const std::wstring &headers, unsigned long *status );   // GET over HTTPS                            // applies finished lookups; true if anything changed
	void Shutdown();
}
