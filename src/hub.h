// Pad Hub core: owns the SDL game controllers and the shared session state,
// and serves it to games over a localhost TCP socket (one JSON object per line).
#pragma once
#include "sdl_dyn.h"
#include "json.h"
#include <string>
#include <vector>
#include <map>

#define PADHUB_DEFAULT_PORT 27935
#define PADHUB_PROTOCOL_VERSION 1

struct Pad
{
	SDL_JoystickID inst = -1;
	SDL_GameController *gc = nullptr;
	bool demo = false;           // fake pad for --demo / snapshots
	std::string id;              // "pad<instance>", stable while plugged in
	std::string key;             // settings key (serial, else guid+path)
	int type = PADTYPE_UNKNOWN;
	std::string name, path, serial, guid;
	int vendor = 0, product = 0;
	bool hasLed = false;
	bool ledSet = false;         // hub has a colour for it (user pick or a game's request)
	Uint8 led[ 3 ] = { 0, 0, 0 };
	int playerIndex = -1;        // SDL player index; for XInput pads this is the XInput slot (0-3)
	int power = -1;              // SDL_JoystickPowerLevel
	Uint32 lastPress = 0;        // ticks of the last button press, to flash the card
	Uint32 lastLedApply = 0;
};

struct LobbyEntry
{
	int client = 0;
	Json entry;                  // as sent: matcher fields + player/profile/team/...
};

struct HubClient
{
	uintptr_t sock = ~( uintptr_t )0;
	int id = 0;
	std::string app;
	std::string inbuf, outbuf;
	bool dead = false;
	bool pongDue = false;
};

class Hub
{
public:
	bool Init( char *err, int errLen );
	void Shutdown();

	// SDL events
	void OnDeviceAdded( int deviceIndex );
	void OnDeviceRemoved( SDL_JoystickID inst );
	void OnButton( SDL_JoystickID inst );
	void Tick( Uint32 now );     // sockets, battery, LED keep-alive, broadcasts

	void AddDemoPads();

	// UI actions
	void SetPadLed( Pad &pad, int r, int g, int b, bool remember );
	void ClearPadLed( Pad &pad );
	void Rumble( Pad &pad );

	// Queries used by the UI
	const Json *LobbyFor( const Pad &pad, const HubClient **who = nullptr ) const;
	bool IsMenuPad( const Pad &pad ) const;
	std::string MenuLabel() const;
	const Json &Scores() const { return m_scores; }
	std::string ScoresApp() const;
	std::vector<std::string> AppNames() const;
	int UnmatchedLobbyCount() const;

	std::vector<Pad> pads;
	int port = PADHUB_DEFAULT_PORT;
	bool listening = false;
	std::string listenError;

	static const char *TypeKey( int type );
	static const char *TypeName( int type );
	static const char *PowerName( int power );

	// settings file (pad-hub.ini next to the exe)
	std::string Setting( const std::string &k, const std::string &def = "" ) const;
	void SetSetting( const std::string &k, const std::string &v );

private:
	Pad *Resolve( const Json &m, bool allowPlayer );
	const Pad *Resolve( const Json &m, bool allowPlayer ) const { return const_cast<Hub *>( this )->Resolve( m, allowPlayer ); }
	void ApplyPlayerLeds();
	void Handle( HubClient &c, const std::string &line );
	void Send( HubClient &c, const Json &j );
	void Reply( HubClient &c, const char *type, const char *msg );
	Json PadJson( const Pad &p ) const;
	Json StateJson() const;
	void DropClient( HubClient &c );
	void LoadSettings();
	void SaveSettings();
	void Dirty() { m_dirty = true; }
	HubClient *ClientById( int id );
	const HubClient *ClientById( int id ) const { return const_cast<Hub *>( this )->ClientById( id ); }

	uintptr_t m_listen = ~( uintptr_t )0;
	std::vector<HubClient> m_clients;
	int m_nextClient = 1;
	std::vector<LobbyEntry> m_lobby;
	Json m_scores;
	int m_scoresClient = 0;
	Json m_menu;
	int m_menuClient = 0;
	std::map<std::string, std::pair<int, Json>> m_values;
	bool m_dirty = true;
	Uint32 m_lastPowerPoll = 0;
	std::map<std::string, std::string> m_settings;
	std::wstring m_settingsPath;
};
