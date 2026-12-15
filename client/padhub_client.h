// Pad Hub client for games. Copy this folder (padhub_client.h/.cpp, json.h/.cpp)
// into a game and add the two .cpp files to its build. Windows and Linux.
//
// Nothing here blocks: call Poll() once a frame. If the hub isn't running the
// client quietly retries every couple of seconds, so the game works without it.
//
//   PadHubClient hub;
//   hub.Start( "Spaghettikart" );
//   ... every frame:
//   hub.Poll();
//   int player; std::string profile, team;
//   if ( hub.FindPlayer( SDL_GameControllerPath( pad ), &player, &profile, &team ) ) { ... }
//
// A game that owns the lobby (like GoldenEye) publishes instead:
//   hub.Join( SDL_GameControllerPath( pad ), 1, "Bond", "MI6" );
//   hub.Scores( { { "MI6", 12 }, { "Janus", 9 } } );
//   hub.Menu( 1 );
#pragma once
#include "json.h"
#include <string>
#include <vector>
#include <utility>
#include <stdint.h>

class PadHubClient
{
public:
	~PadHubClient() { Stop(); }

	void Start( const char *appName, int port = 27935 );
	void Stop();
	void Poll();                           // call once a frame
	bool Connected() const { return m_connected; }

	// ---- reading (what any app published) ----
	const Json &State() const { return m_state; }   // the hub's last "state" message (see README)
	bool StateChanged() { bool c = m_changed; m_changed = false; return c; }

	// Looks up the lobby entry for a pad by its SDL path (SDL_GameControllerPath),
	// falling back to serial. Returns false if that pad isn't in a lobby.
	bool FindPlayer( const char *sdlPath, int *player, std::string *profile = nullptr, std::string *team = nullptr, const char *serial = nullptr ) const;
	// Lobby entry for a player number, or nullptr. Fields: pad, player, profile, team, app, plus any extras.
	const Json *LobbyPlayer( int player ) const;
	int MenuPlayer() const;                 // player number that controls the menus, or -1
	std::vector<std::pair<std::string, int>> TeamScores() const;
	const Json *Value( const char *key ) const;
	// This game's profile name for whoever another game says is holding the pad: the name
	// linked on the hub's People page if there is one, else the other game's own profile name.
	// "" when no other game has the pad in its lobby.
	std::string ProfileFor( const char *sdlPath, const char *serial = nullptr ) const;
	// The person (People page name) another game says is holding the pad, or "".
	std::string PersonFor( const char *sdlPath, const char *serial = nullptr ) const;

	// ---- publishing (cleared by the hub when this app disconnects) ----
	void Join( const char *sdlPath, int player, const std::string &profile, const std::string &team = "" );
	void JoinEntry( const Json &entry );    // full control: any match field + player/profile/team/extras
	void Leave( int player );
	void ClearLobby();
	// Replaces this app's whole lobby; sends only when it differs from the last one
	void SetLobby( const std::vector<Json> &entries );
	// Scores with full control: any fields (teams, players, mode...); sends only on change
	void ScoresJson( const Json &scores );
	void Scores( const std::vector<std::pair<std::string, int>> &teams );
	void Menu( int player );                // -1 clears
	void Led( int player, int r, int g, int b );
	void Rumble( int player, float low, float high, int ms );
	void Set( const char *key, const Json &value );
	// This game's saved profile names, offered for linking on the hub's People page
	void Profiles( const std::vector<std::string> &names );

private:
	void Send( const Json &j );
	void Connect();
	void Close();

	std::string m_app;
	int m_port = 27935;
	bool m_started = false;
	bool m_connected = false;
	bool m_connecting = false;
	intptr_t m_sock = -1;
	unsigned long long m_nextTry = 0;
	std::string m_in, m_out;
	std::vector<Json> m_published;          // our lobby entries, re-sent after a reconnect
	Json m_lastScores, m_lastMenu, m_lastProfiles;
	const Json *OtherAppEntry( const char *sdlPath, const char *serial ) const;
	Json m_state;
	bool m_changed = false;
};
