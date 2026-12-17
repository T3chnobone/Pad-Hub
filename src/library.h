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

namespace Library
{
	void Load();
	void Save();
	std::vector<LibGame> &Games();
	void Add( const std::wstring &path );   // works out a name, then looks it up on Steam in the background
	void Remove( int i );
	void Launch( int i );
	bool Poll();                            // applies finished lookups; true if anything changed
	void Shutdown();
}
