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
	int playerIndex = -1;        // SDL player index (SDL's own numbering, not the XInput slot)
	int xinputSlot = -1;         // XInput slot 0-3 Windows gave the pad (lights the 360 ring), -1 until known
	int slotCandidate = -1, slotVotes = 0;   // a different slot the pad's buttons keep matching
	int power = -1;              // SDL_JoystickPowerLevel
	Uint32 lastPress = 0;        // ticks of the last button press, to flash the card
	Uint32 lastLedApply = 0;
};

// Someone who plays: their profile name in each game, so games with different
// profile names can tell it's the same person. Saved in people.json next to the exe.
struct Person
{
	std::string name;
	std::map<std::string, std::string> profiles;   // app name -> that app's profile name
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
	void TurnPadsOff();          // on quit: lights off, wireless pads powered off where Windows allows
	void TurnPadOff( Pad &pad ); // the same for one pad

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

	// People (profile links across games)
	std::vector<Person> people;
	std::map<std::string, std::vector<std::string>> knownProfiles;   // app -> profile names it has
	int PersonFor( const std::string &app, const std::string &profile ) const;   // index or -1
	void AddPerson( const std::string &name );
	void RemovePerson( int i );
	void RenamePerson( int i, const std::string &name );
	void LinkProfile( int person, const std::string &app, const std::string &profile );   // "" unlinks
	void SavePeople();
	void NoteProfile( const std::string &app, const std::string &profile );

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
	void UpdateXInputSlots( Uint32 now );
	void Handle( HubClient &c, const std::string &line );
	void Send( HubClient &c, const Json &j );
	void Reply( HubClient &c, const char *type, const char *msg );
	Json PadJson( const Pad &p ) const;
	Json StateJson() const;
	void DropClient( HubClient &c );
	void LoadSettings();
	void LoadPeople();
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
	Uint32 m_lastSlotScan = 0;
	bool m_slotConnected[ 4 ] = {};
	std::map<std::string, std::string> m_settings;
	std::wstring m_settingsPath;
	std::wstring m_peoplePath;
	bool m_peopleDirty = false;
};
