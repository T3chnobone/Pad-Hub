#define WIN32_LEAN_AND_MEAN
#define _WINSOCK_DEPRECATED_NO_WARNINGS
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <stdio.h>
#include <algorithm>
#include "hub.h"
#include "log.h"
#include "padpower.h"

#pragma comment( lib, "ws2_32.lib" )

static const SOCKET kBad = INVALID_SOCKET;

// ---------------------------------------------------------------------------
// Names
// ---------------------------------------------------------------------------
const char *Hub::TypeKey( int type )
{
	switch ( type )
	{
	case PADTYPE_XBOX360: return "xbox360";
	case PADTYPE_XBOXONE: return "xboxone";
	case PADTYPE_PS3: return "ps3";
	case PADTYPE_PS4: return "ps4";
	case PADTYPE_PS5: return "ps5";
	case PADTYPE_SWITCH_PRO: return "switch_pro";
	case PADTYPE_JOYCON_L: return "joycon_left";
	case PADTYPE_JOYCON_R: return "joycon_right";
	case PADTYPE_JOYCON_PAIR: return "joycon_pair";
	case PADTYPE_VIRTUAL: return "virtual";
	case PADTYPE_LUNA: return "luna";
	case PADTYPE_STADIA: return "stadia";
	case PADTYPE_SHIELD: return "shield";
	default: return "unknown";
	}
}

const char *Hub::TypeName( int type )
{
	switch ( type )
	{
	case PADTYPE_XBOX360: return "Xbox 360 controller";
	case PADTYPE_XBOXONE: return "Xbox One / Series controller";
	case PADTYPE_PS3: return "PS3 controller";
	case PADTYPE_PS4: return "PS4 controller";
	case PADTYPE_PS5: return "PS5 controller";
	case PADTYPE_SWITCH_PRO: return "Switch Pro controller";
	case PADTYPE_JOYCON_L: return "Joy-Con (L)";
	case PADTYPE_JOYCON_R: return "Joy-Con (R)";
	case PADTYPE_JOYCON_PAIR: return "Joy-Con pair";
	case PADTYPE_VIRTUAL: return "Virtual controller";
	case PADTYPE_LUNA: return "Luna controller";
	case PADTYPE_STADIA: return "Stadia controller";
	case PADTYPE_SHIELD: return "Shield controller";
	default: return "Controller";
	}
}

const char *Hub::PowerName( int power )
{
	switch ( power )
	{
	case 0: return "empty";
	case 1: return "low";
	case 2: return "medium";
	case 3: return "full";
	case 4: return "wired";
	default: return "unknown";
	}
}

// ---------------------------------------------------------------------------
// Settings
// ---------------------------------------------------------------------------
void Hub::LoadSettings()
{
	wchar_t path[ MAX_PATH ];
	GetModuleFileNameW( NULL, path, MAX_PATH );
	wchar_t *slash = wcsrchr( path, L'\\' );
	if ( slash ) slash[ 1 ] = 0;
	m_settingsPath = std::wstring( path ) + L"pad-hub.ini";

	FILE *f = _wfopen( m_settingsPath.c_str(), L"rb" );
	if ( !f ) return;
	char line[ 1024 ];
	while ( fgets( line, sizeof( line ), f ) )
	{
		std::string s( line );
		while ( !s.empty() && ( s.back() == '\n' || s.back() == '\r' ) ) s.pop_back();
		if ( s.empty() || s[ 0 ] == '#' || s[ 0 ] == ';' ) continue;
		size_t eq = s.find( '=' );
		if ( eq == std::string::npos ) continue;
		m_settings[ s.substr( 0, eq ) ] = s.substr( eq + 1 );
	}
	fclose( f );
}

void Hub::SaveSettings()
{
	FILE *f = _wfopen( m_settingsPath.c_str(), L"wb" );
	if ( !f ) return;
	fprintf( f, "# Pad Hub settings\n" );
	for ( auto &kv : m_settings )
		fprintf( f, "%s=%s\n", kv.first.c_str(), kv.second.c_str() );
	fclose( f );
}

std::string Hub::Setting( const std::string &k, const std::string &def ) const
{
	auto it = m_settings.find( k );
	return it == m_settings.end() ? def : it->second;
}

void Hub::SetSetting( const std::string &k, const std::string &v )
{
	if ( v.empty() ) m_settings.erase( k );
	else m_settings[ k ] = v;
	SaveSettings();
}

// ---------------------------------------------------------------------------
// Init
// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// People
// ---------------------------------------------------------------------------
void Hub::LoadPeople()
{
	m_peoplePath = m_settingsPath.substr( 0, m_settingsPath.find_last_of( L'\\' ) + 1 ) + L"people.json";
	FILE *f = _wfopen( m_peoplePath.c_str(), L"rb" );
	if ( !f ) return;
	std::string text;
	char buf[ 4096 ];
	size_t n;
	while ( ( n = fread( buf, 1, sizeof( buf ), f ) ) > 0 ) text.append( buf, n );
	fclose( f );
	bool ok = false;
	Json j = Json::parse( text, &ok );
	if ( !ok ) { Log( "people.json could not be read" ); return; }
	if ( const Json *list = j.get( "people" ) )
		for ( auto &pj : list->a )
		{
			Person p;
			p.name = pj.str( "name" );
			if ( const Json *pr = pj.get( "profiles" ) )
				for ( auto &kv : pr->o ) if ( kv.second.isStr() ) p.profiles[ kv.first ] = kv.second.s;
			if ( !p.name.empty() ) people.push_back( p );
		}
	if ( const Json *known = j.get( "known_profiles" ) )
		for ( auto &kv : known->o )
			for ( auto &nm : kv.second.a ) if ( nm.isStr() ) NoteProfile( kv.first, nm.s );
}

void Hub::SavePeople()
{
	m_peopleDirty = false;
	if ( m_peoplePath.empty() ) return;
	Json j = Json::object();
	Json list = Json::array();
	for ( auto &p : people )
	{
		Json pj = Json::object();
		pj.set( "name", p.name );
		Json pr = Json::object();
		for ( auto &kv : p.profiles ) pr.set( kv.first, kv.second );
		pj.set( "profiles", pr );
		list.push( pj );
	}
	j.set( "people", list );
	Json known = Json::object();
	for ( auto &kv : knownProfiles )
	{
		Json a = Json::array();
		for ( auto &nm : kv.second ) a.push( nm );
		known.set( kv.first, a );
	}
	j.set( "known_profiles", known );
	FILE *f = _wfopen( m_peoplePath.c_str(), L"wb" );
	if ( !f ) return;
	std::string s = j.dump();
	fwrite( s.data(), 1, s.size(), f );
	fclose( f );
	Dirty();
}

void Hub::NoteProfile( const std::string &app, const std::string &profile )
{
	if ( app.empty() || profile.empty() ) return;
	auto &v = knownProfiles[ app ];
	for ( auto &nm : v ) if ( _stricmp( nm.c_str(), profile.c_str() ) == 0 ) return;
	v.push_back( profile );
	m_peopleDirty = true;
	Dirty();
}

int Hub::PersonFor( const std::string &app, const std::string &profile ) const
{
	if ( profile.empty() ) return -1;
	for ( size_t i = 0; i < people.size(); ++i )
	{
		auto it = people[ i ].profiles.find( app );
		if ( it != people[ i ].profiles.end() && _stricmp( it->second.c_str(), profile.c_str() ) == 0 ) return ( int )i;
	}
	// not linked for this game: a person of the same name, or linked to the same name in another game
	for ( size_t i = 0; i < people.size(); ++i )
		if ( _stricmp( people[ i ].name.c_str(), profile.c_str() ) == 0 && !people[ i ].profiles.count( app ) ) return ( int )i;
	return -1;
}

void Hub::AddPerson( const std::string &name )
{
	Person p;
	p.name = name;
	people.push_back( p );
	SavePeople();
}

void Hub::RemovePerson( int i )
{
	if ( i < 0 || i >= ( int )people.size() ) return;
	people.erase( people.begin() + i );
	SavePeople();
}

void Hub::RenamePerson( int i, const std::string &name )
{
	if ( i < 0 || i >= ( int )people.size() || name.empty() ) return;
	people[ i ].name = name;
	SavePeople();
}

void Hub::LinkProfile( int person, const std::string &app, const std::string &profile )
{
	if ( person < 0 || person >= ( int )people.size() ) return;
	if ( profile.empty() ) people[ person ].profiles.erase( app );
	else
	{
		// one person per profile in a game
		for ( auto &p : people )
		{
			auto it = p.profiles.find( app );
			if ( it != p.profiles.end() && _stricmp( it->second.c_str(), profile.c_str() ) == 0 ) p.profiles.erase( it );
		}
		people[ person ].profiles[ app ] = profile;
	}
	SavePeople();
}

bool Hub::Init( char *err, int errLen )
{
	LoadSettings();
	LoadPeople();
	port = atoi( Setting( "port", "0" ).c_str() );
	if ( port <= 0 || port > 65535 ) port = PADHUB_DEFAULT_PORT;

	WSADATA wsa;
	if ( WSAStartup( MAKEWORD( 2, 2 ), &wsa ) != 0 )
	{
		_snprintf_s( err, errLen, _TRUNCATE, "Winsock failed to start." );
		return false;
	}

	SOCKET s = socket( AF_INET, SOCK_STREAM, IPPROTO_TCP );
	BOOL excl = TRUE;
	setsockopt( s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, ( const char * )&excl, sizeof( excl ) );
	sockaddr_in addr = {};
	addr.sin_family = AF_INET;
	addr.sin_port = htons( ( u_short )port );
	addr.sin_addr.s_addr = htonl( INADDR_LOOPBACK );
	if ( s == kBad || bind( s, ( sockaddr * )&addr, sizeof( addr ) ) != 0 || listen( s, 16 ) != 0 )
	{
		char buf[ 128 ];
		_snprintf_s( buf, sizeof( buf ), _TRUNCATE, "Port %d is in use, games can't connect (error %d).", port, WSAGetLastError() );
		listenError = buf;
		Log( "%s", buf );
		if ( s != kBad ) closesocket( s );
	}
	else
	{
		u_long nb = 1;
		ioctlsocket( s, FIONBIO, &nb );
		m_listen = s;
		listening = true;
		Log( "Listening on 127.0.0.1:%d", port );
	}
	return true;
}

void Hub::Shutdown()
{
	for ( auto &c : m_clients )
		closesocket( ( SOCKET )c.sock );
	m_clients.clear();
	if ( m_listen != ( uintptr_t )kBad ) closesocket( ( SOCKET )m_listen );
	m_listen = ( uintptr_t )kBad;
	for ( auto &p : pads )
		if ( p.gc ) SDL_GameControllerClose( p.gc );
	pads.clear();
	WSACleanup();
}

// ---------------------------------------------------------------------------
// Controllers
// ---------------------------------------------------------------------------
static bool ParseRgb( const std::string &s, Uint8 out[ 3 ] )
{
	int r, g, b;
	if ( sscanf( s.c_str(), "%d,%d,%d", &r, &g, &b ) != 3 ) return false;
	out[ 0 ] = ( Uint8 )std::clamp( r, 0, 255 );
	out[ 1 ] = ( Uint8 )std::clamp( g, 0, 255 );
	out[ 2 ] = ( Uint8 )std::clamp( b, 0, 255 );
	return true;
}

void Hub::OnDeviceAdded( int deviceIndex )
{
	SDL_GameController *gc = SDL_GameControllerOpen( deviceIndex );
	if ( !gc )
	{
		Log( "Could not open controller %d: %s", deviceIndex, SDL_GetError() );
		return;
	}
	SDL_Joystick *joy = SDL_GameControllerGetJoystick( gc );
	SDL_JoystickID inst = SDL_JoystickInstanceID( joy );
	for ( auto &p : pads )
		if ( p.inst == inst ) { SDL_GameControllerClose( gc ); return; } // already open

	Pad p;
	p.gc = gc;
	p.inst = inst;
	p.id = "pad" + std::to_string( inst );
	p.type = SDL_GameControllerGetType( gc );
	const char *name = SDL_GameControllerName( gc );
	p.name = name ? name : "";
	const char *serial = SDL_GameControllerGetSerial( gc );
	p.serial = serial ? serial : "";
	const char *path = SDL_GameControllerPath ? SDL_GameControllerPath( gc ) : nullptr;
	p.path = path ? path : "";
	char guid[ 64 ] = {};
	SDL_JoystickGetGUIDString( SDL_JoystickGetGUID( joy ), guid, sizeof( guid ) );
	p.guid = guid;
	p.vendor = SDL_GameControllerGetVendor( gc );
	p.product = SDL_GameControllerGetProduct( gc );
	p.hasLed = SDL_GameControllerHasLED( gc ) != 0;
	p.playerIndex = SDL_GameControllerGetPlayerIndex( gc );
	p.power = SDL_JoystickCurrentPowerLevel( joy );
	p.key = !p.serial.empty() ? "serial:" + p.serial : "guid:" + p.guid + "@" + p.path;
	if ( _strnicmp( p.path.c_str(), "XInput#", 7 ) == 0 ) p.xinputSlot = atoi( p.path.c_str() + 7 );   // SDL's XInput driver

	if ( p.hasLed && ParseRgb( Setting( "led." + p.key ), p.led ) )
	{
		p.ledSet = true;
		SDL_GameControllerSetLED( gc, p.led[ 0 ], p.led[ 1 ], p.led[ 2 ] );
		p.lastLedApply = SDL_GetTicks();
	}

	Log( "Connected %s: %s [%s] player index %d, led %d, path %s", p.id.c_str(), p.name.c_str(), TypeKey( p.type ),
		p.playerIndex, p.hasLed, p.path.c_str() );
	pads.push_back( p );
	m_lastSlotScan = 0;   // look for its XInput slot straight away
	ApplyPlayerLeds();
	Dirty();
}

void Hub::OnDeviceRemoved( SDL_JoystickID inst )
{
	for ( size_t i = 0; i < pads.size(); ++i )
	{
		if ( pads[ i ].inst != inst ) continue;
		Log( "Disconnected %s (%s)", pads[ i ].id.c_str(), pads[ i ].name.c_str() );
		if ( pads[ i ].gc ) SDL_GameControllerClose( pads[ i ].gc );
		pads.erase( pads.begin() + i );
		Dirty();
		return;
	}
}

void Hub::OnButton( SDL_JoystickID inst )
{
	for ( auto &p : pads )
		if ( p.inst == inst ) p.lastPress = SDL_GetTicks();
}

void Hub::AddDemoPads()
{
	struct { int type; int idx; const char *name; int r, g, b; bool led; } demo[] = {
		{ PADTYPE_XBOX360, 0, "Xbox 360 Controller", 0, 0, 0, false },
		{ PADTYPE_PS5, 1, "DualSense Wireless Controller", 40, 90, 255, true },
		{ PADTYPE_PS4, 2, "PS4 Controller", 255, 40, 40, true },
		{ PADTYPE_XBOXONE, 3, "Xbox One Controller", 0, 0, 0, false },
	};
	int n = 0;
	for ( auto &d : demo )
	{
		Pad p;
		p.demo = true;
		p.inst = 1000 + n;
		p.id = "demo" + std::to_string( n++ );
		p.key = p.id;
		p.type = d.type;
		p.name = d.name;
		p.playerIndex = d.idx;
		if ( d.type == PADTYPE_XBOX360 || d.type == PADTYPE_XBOXONE ) p.xinputSlot = d.idx;
		p.hasLed = d.led;
		p.ledSet = d.led;
		p.led[ 0 ] = ( Uint8 )d.r; p.led[ 1 ] = ( Uint8 )d.g; p.led[ 2 ] = ( Uint8 )d.b;
		p.power = d.type == PADTYPE_XBOX360 ? 4 : 2;
		pads.push_back( p );
	}
	// demo session so the header and cards have something to show
	LobbyEntry e;
	e.entry = Json::object();
	e.entry.set( "pad", "demo1" ); e.entry.set( "player", 1 ); e.entry.set( "profile", "Bond" ); e.entry.set( "team", "MI6" );
	m_lobby.push_back( e );
	e.entry = Json::object();
	e.entry.set( "pad", "demo0" ); e.entry.set( "player", 2 ); e.entry.set( "profile", "Natalya" ); e.entry.set( "team", "Janus" );
	m_lobby.push_back( e );
	m_scores = Json::object();
	Json teams = Json::array();
	Json t1 = Json::object(); t1.set( "name", "MI6" ); t1.set( "score", 12 ); teams.push( t1 );
	Json t2 = Json::object(); t2.set( "name", "Janus" ); t2.set( "score", 9 ); teams.push( t2 );
	m_scores.set( "teams", teams );
	m_menu = Json::object();
	m_menu.set( "player", 1 );

	knownProfiles[ "GoldenEye: Source" ] = { "Bond", "Natalya", "Trevelyan" };
	knownProfiles[ "Micro Machines V3" ] = { "ANTHONY", "NAT" };
	Person a; a.name = "Anthony"; a.profiles[ "GoldenEye: Source" ] = "Bond"; a.profiles[ "Micro Machines V3" ] = "ANTHONY";
	Person b; b.name = "Nat"; b.profiles[ "GoldenEye: Source" ] = "Natalya";
	people.push_back( a );
	people.push_back( b );
}

void Hub::SetPadLed( Pad &pad, int r, int g, int b, bool remember )
{
	if ( !pad.hasLed ) return;
	pad.led[ 0 ] = ( Uint8 )std::clamp( r, 0, 255 );
	pad.led[ 1 ] = ( Uint8 )std::clamp( g, 0, 255 );
	pad.led[ 2 ] = ( Uint8 )std::clamp( b, 0, 255 );
	pad.ledSet = true;
	if ( pad.gc ) SDL_GameControllerSetLED( pad.gc, pad.led[ 0 ], pad.led[ 1 ], pad.led[ 2 ] );
	pad.lastLedApply = SDL_GetTicks();
	if ( remember && !pad.demo )
	{
		char buf[ 32 ];
		_snprintf_s( buf, sizeof( buf ), _TRUNCATE, "%d,%d,%d", pad.led[ 0 ], pad.led[ 1 ], pad.led[ 2 ] );
		SetSetting( "led." + pad.key, buf );
	}
	Dirty();
}

void Hub::ClearPadLed( Pad &pad )
{
	pad.ledSet = false;
	if ( !pad.demo ) SetSetting( "led." + pad.key, "" );
	// hand the colour back to SDL's default for the player slot
	if ( pad.gc )
	{
		int idx = SDL_GameControllerGetPlayerIndex( pad.gc );
		SDL_GameControllerSetPlayerIndex( pad.gc, idx < 0 ? 0 : idx );
	}
	Dirty();
}

void Hub::Rumble( Pad &pad )
{
	pad.lastPress = SDL_GetTicks();
	if ( pad.gc ) SDL_GameControllerRumble( pad.gc, 0x8000, 0xC000, 350 );
}

// Matches a pad by any of: pad (hub id), path, serial, guid, xinput (slot 1-4),
// and, when allowPlayer, player (lobby player number).
Pad *Hub::Resolve( const Json &m, bool allowPlayer )
{
	if ( !m.isObj() ) return nullptr;
	std::string id = m.str( "pad" );
	if ( !id.empty() )
		for ( auto &p : pads ) if ( p.id == id ) return &p;
	std::string path = m.str( "path" );
	if ( !path.empty() )
		for ( auto &p : pads ) if ( !p.path.empty() && _stricmp( p.path.c_str(), path.c_str() ) == 0 ) return &p;
	std::string serial = m.str( "serial" );
	if ( !serial.empty() )
		for ( auto &p : pads ) if ( !p.serial.empty() && _stricmp( p.serial.c_str(), serial.c_str() ) == 0 ) return &p;
	int xinput = ( int )m.num( "xinput", 0 );
	if ( xinput >= 1 && xinput <= 4 )
		for ( auto &p : pads )
			if ( p.xinputSlot == xinput - 1 ) return &p;
	std::string guid = m.str( "guid" );
	if ( !guid.empty() )
		for ( auto &p : pads ) if ( _stricmp( p.guid.c_str(), guid.c_str() ) == 0 ) return &p;
	if ( allowPlayer && m.has( "player" ) )
	{
		int player = ( int )m.num( "player" );
		for ( auto &e : m_lobby )
			if ( ( int )e.entry.num( "player", -1 ) == player )
				if ( Pad *p = Resolve( e.entry, false ) ) return p;
	}
	return nullptr;
}

const Json *Hub::LobbyFor( const Pad &pad, const HubClient **who ) const
{
	for ( auto &e : m_lobby )
		if ( Resolve( e.entry, false ) == &pad )
		{
			if ( who ) *who = ClientById( e.client );
			return &e.entry;
		}
	return nullptr;
}

int Hub::UnmatchedLobbyCount() const
{
	int n = 0;
	for ( auto &e : m_lobby )
		if ( !Resolve( e.entry, false ) ) ++n;
	return n;
}

bool Hub::IsMenuPad( const Pad &pad ) const
{
	return m_menu.isObj() && Resolve( m_menu, true ) == &pad;
}

std::string Hub::MenuLabel() const
{
	if ( !m_menu.isObj() ) return "";
	if ( m_menu.has( "player" ) ) return "Player " + m_menu.str( "player" );
	const Pad *p = Resolve( m_menu, false );
	if ( p ) return std::string( TypeName( p->type ) );
	return "unknown pad";
}

std::string Hub::ScoresApp() const
{
	const HubClient *c = ClientById( m_scoresClient );
	return c ? c->app : "";
}

std::vector<std::string> Hub::AppNames() const
{
	std::vector<std::string> v;
	for ( auto &c : m_clients )
		if ( !c.dead ) v.push_back( c.app.empty() ? "app " + std::to_string( c.id ) : c.app );
	return v;
}

HubClient *Hub::ClientById( int id )
{
	for ( auto &c : m_clients )
		if ( c.id == id ) return &c;
	return nullptr;
}

// Lobby player numbers drive the PS5 player dots (and PS4/Switch defaults).
// Xbox 360 rings are set by Windows from the XInput slot and can't be changed.
void Hub::ApplyPlayerLeds()
{
	for ( auto &p : pads )
	{
		if ( !p.gc ) continue;
		if ( p.type != PADTYPE_PS4 && p.type != PADTYPE_PS5 && p.type != PADTYPE_SWITCH_PRO && p.type != PADTYPE_JOYCON_PAIR ) continue;
		const Json *e = LobbyFor( p );
		if ( !e || !e->has( "player" ) ) continue;
		int want = ( int )e->num( "player" ) - 1;
		if ( want < 0 || want > 7 ) continue;
		if ( SDL_GameControllerGetPlayerIndex( p.gc ) != want )
		{
			SDL_GameControllerSetPlayerIndex( p.gc, want );
			p.playerIndex = want;
			if ( p.ledSet ) SDL_GameControllerSetLED( p.gc, p.led[ 0 ], p.led[ 1 ], p.led[ 2 ] );
		}
	}
}

// ---------------------------------------------------------------------------
// Protocol
// ---------------------------------------------------------------------------
Json Hub::PadJson( const Pad &p ) const
{
	Json j = Json::object();
	j.set( "pad", p.id );
	j.set( "type", TypeKey( p.type ) );
	j.set( "type_name", TypeName( p.type ) );
	j.set( "name", p.name );
	j.set( "path", p.path );
	j.set( "serial", p.serial );
	j.set( "guid", p.guid );
	j.set( "vendor", p.vendor );
	j.set( "product", p.product );
	j.set( "player_index", p.playerIndex );
	j.set( "xinput", p.xinputSlot >= 0 ? Json( p.xinputSlot + 1 ) : Json() );
	j.set( "battery", PowerName( p.power ) );
	j.set( "has_led", p.hasLed );
	if ( p.hasLed && p.ledSet )
	{
		Json rgb = Json::array();
		rgb.push( ( int )p.led[ 0 ] ); rgb.push( ( int )p.led[ 1 ] ); rgb.push( ( int )p.led[ 2 ] );
		j.set( "led", rgb );
	}
	else j.set( "led", Json() );
	const HubClient *who = nullptr;
	const Json *e = LobbyFor( p, &who );
	if ( e )
	{
		Json l = *e;
		l.set( "app", who ? who->app : "" );
		int person = who ? PersonFor( who->app, e->str( "profile" ) ) : -1;
		l.set( "person", person >= 0 ? Json( people[ person ].name ) : Json() );
		j.set( "lobby", l );
	}
	else j.set( "lobby", Json() );
	j.set( "menu", IsMenuPad( p ) );
	return j;
}

Json Hub::StateJson() const
{
	Json s = Json::object();
	s.set( "type", "state" );
	Json pj = Json::array();
	for ( auto &p : pads ) pj.push( PadJson( p ) );
	s.set( "pads", pj );

	Json lobby = Json::array();
	for ( auto &e : m_lobby )
	{
		Json l = e.entry;
		const Pad *p = Resolve( e.entry, false );
		l.set( "pad", p ? Json( p->id ) : Json() );
		const HubClient *c = ClientById( e.client );
		l.set( "app", c ? c->app : "" );
		int person = c ? PersonFor( c->app, e.entry.str( "profile" ) ) : -1;
		l.set( "person", person >= 0 ? Json( people[ person ].name ) : Json() );
		lobby.push( l );
	}
	s.set( "lobby", lobby );

	Json scores = m_scores.isObj() ? m_scores : Json();
	if ( scores.isObj() ) scores.set( "app", ScoresApp() );
	s.set( "scores", scores );

	Json menu = m_menu.isObj() ? m_menu : Json();
	if ( menu.isObj() )
	{
		const Pad *p = Resolve( m_menu, true );
		menu.set( "pad", p ? Json( p->id ) : Json() );
		const HubClient *c = ClientById( m_menuClient );
		menu.set( "app", c ? c->app : "" );
	}
	s.set( "menu", menu );

	Json pl = Json::array();
	for ( auto &p : people )
	{
		Json pj = Json::object();
		pj.set( "name", p.name );
		Json pr = Json::object();
		for ( auto &kv : p.profiles ) pr.set( kv.first, kv.second );
		pj.set( "profiles", pr );
		pl.push( pj );
	}
	s.set( "people", pl );

	Json values = Json::object();
	for ( auto &kv : m_values ) values.set( kv.first, kv.second.second );
	s.set( "values", values );

	Json apps = Json::array();
	for ( auto &c : m_clients )
	{
		if ( c.dead ) continue;
		Json a = Json::object();
		a.set( "client", c.id );
		a.set( "app", c.app );
		apps.push( a );
	}
	s.set( "apps", apps );
	return s;
}

void Hub::Send( HubClient &c, const Json &j )
{
	if ( c.dead ) return;
	c.outbuf += j.dump();
	c.outbuf += '\n';
	if ( c.outbuf.size() > 4 * 1024 * 1024 )
	{
		Log( "Client %d (%s) isn't reading, dropping it", c.id, c.app.c_str() );
		c.dead = true;
	}
}

void Hub::Reply( HubClient &c, const char *type, const char *msg )
{
	Json j = Json::object();
	j.set( "type", type );
	j.set( "message", msg );
	Send( c, j );
}

void Hub::Handle( HubClient &c, const std::string &line )
{
	bool ok = false;
	Json m = Json::parse( line, &ok );
	if ( !ok || !m.isObj() ) { Reply( c, "error", "expected one JSON object per line" ); return; }
	std::string cmd = m.str( "cmd" );

	if ( cmd == "hello" )
	{
		c.app = m.str( "app", "app" );
		Log( "Client %d is %s", c.id, c.app.c_str() );
		Json w = Json::object();
		w.set( "type", "welcome" );
		w.set( "hub", "pad-hub" );
		w.set( "version", PADHUB_PROTOCOL_VERSION );
		w.set( "client", c.id );
		Send( c, w );
		Send( c, StateJson() );
		Dirty();
	}
	else if ( cmd == "profiles" ) // the app's saved profile names, offered on the People page
	{
		if ( const Json *names = m.get( "names" ) )
		{
			for ( auto &nm : names->a ) if ( nm.isStr() ) NoteProfile( c.app, nm.s );
		}
	}
	else if ( cmd == "get" )
	{
		Send( c, StateJson() );
	}
	else if ( cmd == "lobby" ) // replace this app's whole lobby
	{
		m_lobby.erase( std::remove_if( m_lobby.begin(), m_lobby.end(), [ & ]( const LobbyEntry &e ) { return e.client == c.id; } ), m_lobby.end() );
		if ( const Json *list = m.get( "pads" ) )
			for ( auto &e : list->a )
				if ( e.isObj() ) { LobbyEntry le; le.client = c.id; le.entry = e; m_lobby.push_back( le ); NoteProfile( c.app, e.str( "profile" ) ); }
		ApplyPlayerLeds();
		Dirty();
	}
	else if ( cmd == "join" ) // add or update one lobby entry, keyed by player number
	{
		Json e = m;
		e.o.erase( std::remove_if( e.o.begin(), e.o.end(), []( const std::pair<std::string, Json> &kv ) { return kv.first == "cmd"; } ), e.o.end() );
		int player = ( int )m.num( "player", -1 );
		bool replaced = false;
		for ( auto &le : m_lobby )
			if ( le.client == c.id && player >= 0 && ( int )le.entry.num( "player", -2 ) == player ) { le.entry = e; replaced = true; }
		if ( !replaced ) { LobbyEntry le; le.client = c.id; le.entry = e; m_lobby.push_back( le ); }
		NoteProfile( c.app, e.str( "profile" ) );
		ApplyPlayerLeds();
		Dirty();
	}
	else if ( cmd == "leave" )
	{
		int player = ( int )m.num( "player", -1 );
		Pad *p = Resolve( m, false );
		m_lobby.erase( std::remove_if( m_lobby.begin(), m_lobby.end(), [ & ]( const LobbyEntry &e ) {
			if ( e.client != c.id ) return false;
			if ( player >= 0 ) return ( int )e.entry.num( "player", -2 ) == player;
			return p && Resolve( e.entry, false ) == p;
		} ), m_lobby.end() );
		Dirty();
	}
	else if ( cmd == "scores" )
	{
		m_scores = m;
		m_scores.o.erase( std::remove_if( m_scores.o.begin(), m_scores.o.end(), []( const std::pair<std::string, Json> &kv ) { return kv.first == "cmd"; } ), m_scores.o.end() );
		m_scoresClient = c.id;
		Dirty();
	}
	else if ( cmd == "menu" )
	{
		Json menu = m;
		menu.o.erase( std::remove_if( menu.o.begin(), menu.o.end(), []( const std::pair<std::string, Json> &kv ) { return kv.first == "cmd"; } ), menu.o.end() );
		m_menu = menu.o.empty() ? Json() : menu;
		m_menuClient = c.id;
		Dirty();
	}
	else if ( cmd == "led" )
	{
		Pad *p = Resolve( m, true );
		const Json *rgb = m.get( "rgb" );
		if ( !p ) { Reply( c, "error", "led: no pad matched" ); return; }
		if ( !p->hasLed ) { Reply( c, "error", "led: that pad has no light bar" ); return; }
		if ( rgb && rgb->isArr() && rgb->a.size() >= 3 )
			SetPadLed( *p, ( int )rgb->a[ 0 ].n, ( int )rgb->a[ 1 ].n, ( int )rgb->a[ 2 ].n, m.num( "remember", 0 ) != 0 );
		else if ( rgb && rgb->isNull() )
			ClearPadLed( *p );
		else Reply( c, "error", "led: rgb must be [r,g,b] or null" );
	}
	else if ( cmd == "rumble" )
	{
		Pad *p = Resolve( m, true );
		if ( p && p->gc )
		{
			int ms = std::clamp( ( int )m.num( "ms", 250 ), 1, 5000 );
			SDL_GameControllerRumble( p->gc, ( Uint16 )std::clamp( ( int )( m.num( "low", 0.5 ) * 65535 ), 0, 65535 ),
				( Uint16 )std::clamp( ( int )( m.num( "high", 0.5 ) * 65535 ), 0, 65535 ), ( Uint32 )ms );
		}
	}
	else if ( cmd == "set" )
	{
		std::string key = m.str( "key" );
		if ( key.empty() ) { Reply( c, "error", "set: key is required" ); return; }
		const Json *v = m.get( "value" );
		if ( !v || v->isNull() ) m_values.erase( key );
		else m_values[ key ] = std::make_pair( c.id, *v );
		Dirty();
	}
	else if ( cmd == "ping" )
	{
		c.pongDue = true; // answered after this tick's state broadcast, so a pong means "everything I sent is applied"
	}
	else
	{
		Reply( c, "error", ( "unknown cmd '" + cmd + "'" ).c_str() );
	}
}

void Hub::DropClient( HubClient &c )
{
	Log( "Client %d (%s) left", c.id, c.app.c_str() );
	closesocket( ( SOCKET )c.sock );
	int id = c.id;
	// Everything an app published goes away with it.
	m_lobby.erase( std::remove_if( m_lobby.begin(), m_lobby.end(), [ & ]( const LobbyEntry &e ) { return e.client == id; } ), m_lobby.end() );
	if ( m_scoresClient == id ) { m_scores = Json(); m_scoresClient = 0; }
	if ( m_menuClient == id ) { m_menu = Json(); m_menuClient = 0; }
	for ( auto it = m_values.begin(); it != m_values.end(); )
		it = it->second.first == id ? m_values.erase( it ) : std::next( it );
	Dirty();
}

// ---------------------------------------------------------------------------
// XInput slots
// ---------------------------------------------------------------------------
// Windows lights an Xbox 360 pad's ring from its XInput slot. SDL usually reads
// Xbox pads through Raw Input, which has no slot, so SDL's player index is just
// its own count of pads (PS pads included) and often differs from the ring.
// The hub reads XInput itself and matches each SDL pad to its slot: straight
// away when only one pad and one slot are unmatched, otherwise by comparing the
// buttons held on the SDL pad with the buttons held in each XInput slot.
static bool UsesXInput( const Pad &p )
{
	return !p.demo && p.gc && ( p.type == PADTYPE_XBOX360 || p.type == PADTYPE_XBOXONE || _strnicmp( p.path.c_str(), "XInput#", 7 ) == 0 );
}

static unsigned short SdlButtonsAsXInput( SDL_GameController *gc )
{
	static const struct { int sdl; unsigned short xi; } map[] = {
		{ 0, XI_A }, { 1, XI_B }, { 2, XI_X }, { 3, XI_Y }, { 4, XI_BACK }, { 6, XI_START }, { 7, XI_LTHUMB }, { 8, XI_RTHUMB },
		{ 9, XI_LSHOULDER }, { 10, XI_RSHOULDER }, { 11, XI_DPAD_UP }, { 12, XI_DPAD_DOWN }, { 13, XI_DPAD_LEFT }, { 14, XI_DPAD_RIGHT },
	};
	unsigned short m = 0;
	for ( auto &b : map )
		if ( SDL_GameControllerGetButton( gc, b.sdl ) ) m |= b.xi;
	return m;
}

void Hub::UpdateXInputSlots( Uint32 now )
{
	bool scan = m_lastSlotScan == 0 || now - m_lastSlotScan > 1000;
	bool anyXInput = false, anyHeld = false;
	unsigned short held[ 64 ] = {};
	for ( size_t i = 0; i < pads.size() && i < 64; ++i )
	{
		if ( !UsesXInput( pads[ i ] ) ) continue;
		anyXInput = true;
		held[ i ] = SdlButtonsAsXInput( pads[ i ].gc );
		if ( held[ i ] || pads[ i ].xinputSlot < 0 ) anyHeld = true;
	}
	if ( !anyXInput || ( !scan && !anyHeld ) ) return;

	// Reading an empty slot is slow, so empty slots are only checked once a second.
	unsigned short btn[ 4 ] = {};
	bool conn[ 4 ] = {};
	for ( int s = 0; s < 4; ++s )
		if ( scan || m_slotConnected[ s ] ) conn[ s ] = XI_GetButtons( s, &btn[ s ] );
	if ( scan )
	{
		m_lastSlotScan = now ? now : 1;
		for ( int s = 0; s < 4; ++s ) m_slotConnected[ s ] = conn[ s ];
		for ( auto &p : pads )
			if ( p.xinputSlot >= 0 && p.xinputSlot < 4 && !conn[ p.xinputSlot ] && UsesXInput( p ) && _strnicmp( p.path.c_str(), "XInput#", 7 ) != 0 )
			{
				p.xinputSlot = -1;
				Dirty();
			}
	}

	bool claimed[ 4 ] = {};
	int unmatched = 0;
	Pad *lone = nullptr;
	for ( auto &p : pads )
	{
		if ( p.xinputSlot >= 0 && p.xinputSlot < 4 ) claimed[ p.xinputSlot ] = true;
		else if ( UsesXInput( p ) ) { ++unmatched; lone = &p; }
	}
	int freeSlots = 0, freeSlot = -1;
	for ( int s = 0; s < 4; ++s )
		if ( conn[ s ] && !claimed[ s ] ) { ++freeSlots; freeSlot = s; }
	if ( unmatched == 1 && freeSlots == 1 && scan )
	{
		lone->xinputSlot = freeSlot;
		claimed[ freeSlot ] = true;
		Log( "%s is in XInput slot %d (only one left)", lone->id.c_str(), freeSlot + 1 );
		Dirty();
	}

	for ( size_t i = 0; i < pads.size() && i < 64; ++i )
	{
		Pad &p = pads[ i ];
		if ( !UsesXInput( p ) || !held[ i ] || _strnicmp( p.path.c_str(), "XInput#", 7 ) == 0 ) continue;
		if ( p.xinputSlot >= 0 && conn[ p.xinputSlot ] && btn[ p.xinputSlot ] == held[ i ] ) { p.slotVotes = 0; continue; }
		int match = -1, matches = 0;
		for ( int s = 0; s < 4; ++s )
			if ( conn[ s ] && btn[ s ] == held[ i ] && s != p.xinputSlot ) { match = s; ++matches; }
		if ( matches != 1 ) continue;
		if ( p.xinputSlot >= 0 )
		{
			// Already matched but the buttons say otherwise: only move it once that holds for a few reads.
			if ( p.slotCandidate == match ) ++p.slotVotes; else { p.slotCandidate = match; p.slotVotes = 1; }
			if ( p.slotVotes < 5 ) continue;
		}
		else if ( claimed[ match ] ) continue;
		for ( auto &o : pads )
			if ( &o != &p && o.xinputSlot == match ) o.xinputSlot = -1;   // the other pad gets matched again
		Log( "%s is in XInput slot %d (matched by buttons)", p.id.c_str(), match + 1 );
		p.xinputSlot = match;
		p.slotVotes = 0;
		claimed[ match ] = true;
		Dirty();
	}
}

// Lights off, then power off: XInput for wireless Xbox pads, dropping the Bluetooth link
// for PS4 / PS5 pads (which switches them off). Wired pads just go dark.
static void PadLightsOff( Pad &p )
{
	if ( !p.gc || !p.hasLed ) return;
	if ( p.type == PADTYPE_PS5 ) SDL_GameControllerSetPlayerIndex( p.gc, -1 );   // player dots off
	SDL_GameControllerSetLED( p.gc, 0, 0, 0 );
	p.ledSet = false;   // don't let the light keep-alive turn it back on
}

static void PadPowerOff( Pad &p )
{
	if ( !p.gc ) return;
	if ( p.xinputSlot >= 0 )
		Log( "%s: XInput power off slot %d %s", p.id.c_str(), p.xinputSlot + 1, XI_PowerOff( p.xinputSlot ) ? "sent" : "not available" );
	// Only does anything for a pad connected over Bluetooth; a wired pad just keeps its lights off.
	if ( ( p.type == PADTYPE_PS4 || p.type == PADTYPE_PS5 ) && !p.serial.empty() && BT_Disconnect( p.serial ) )
		Log( "%s: Bluetooth link dropped, pad switches off", p.id.c_str() );
}

void Hub::TurnPadOff( Pad &p )
{
	PadLightsOff( p );
	if ( p.hasLed ) Sleep( 200 );   // SDL sends light changes from its own thread; let them go out
	PadPowerOff( p );
}

void Hub::TurnPadsOff()
{
	bool lights = false;
	for ( auto &p : pads ) { lights |= p.gc && p.hasLed; PadLightsOff( p ); }
	if ( lights ) Sleep( 300 );
	for ( auto &p : pads ) PadPowerOff( p );
}

void Hub::Tick( Uint32 now )
{
	// accept
	if ( m_listen != ( uintptr_t )kBad )
	{
		for ( ;; )
		{
			SOCKET s = accept( ( SOCKET )m_listen, nullptr, nullptr );
			if ( s == kBad ) break;
			u_long nb = 1;
			ioctlsocket( s, FIONBIO, &nb );
			BOOL nodelay = TRUE;
			setsockopt( s, IPPROTO_TCP, TCP_NODELAY, ( const char * )&nodelay, sizeof( nodelay ) );
			HubClient c;
			c.sock = ( uintptr_t )s;
			c.id = m_nextClient++;
			m_clients.push_back( c );
			Log( "Client %d connected", c.id );
			Dirty();
		}
	}

	// read
	for ( size_t ci = 0; ci < m_clients.size(); ++ci )
	{
		char buf[ 8192 ];
		for ( ;; )
		{
			HubClient &c = m_clients[ ci ];
			if ( c.dead ) break;
			int n = recv( ( SOCKET )c.sock, buf, sizeof( buf ), 0 );
			if ( n > 0 )
			{
				c.inbuf.append( buf, n );
				size_t nl;
				while ( ( nl = m_clients[ ci ].inbuf.find( '\n' ) ) != std::string::npos )
				{
					std::string line = m_clients[ ci ].inbuf.substr( 0, nl );
					m_clients[ ci ].inbuf.erase( 0, nl + 1 );
					if ( !line.empty() && line.back() == '\r' ) line.pop_back();
					if ( !line.empty() ) Handle( m_clients[ ci ], line );
				}
				if ( m_clients[ ci ].inbuf.size() > 1024 * 1024 ) m_clients[ ci ].dead = true;
				continue;
			}
			if ( n == 0 || WSAGetLastError() != WSAEWOULDBLOCK ) c.dead = true;
			break;
		}
	}

	// battery levels change slowly; poll them every few seconds
	if ( now - m_lastPowerPoll > 3000 )
	{
		m_lastPowerPoll = now;
		for ( auto &p : pads )
		{
			if ( !p.gc ) continue;
			int pw = SDL_JoystickCurrentPowerLevel( SDL_GameControllerGetJoystick( p.gc ) );
			int idx = SDL_GameControllerGetPlayerIndex( p.gc );
			if ( pw != p.power || idx != p.playerIndex ) { p.power = pw; p.playerIndex = idx; Dirty(); }
			// Re-send the chosen colour now and then, in case a game reset the light bar.
			if ( p.hasLed && p.ledSet && Setting( "keep_led", "1" ) == "1" && now - p.lastLedApply > 3000 )
			{
				SDL_GameControllerSetLED( p.gc, p.led[ 0 ], p.led[ 1 ], p.led[ 2 ] );
				p.lastLedApply = now;
			}
		}
	}

	UpdateXInputSlots( now );

	// drop dead clients
	for ( size_t i = 0; i < m_clients.size(); )
	{
		if ( m_clients[ i ].dead ) { DropClient( m_clients[ i ] ); m_clients.erase( m_clients.begin() + i ); }
		else ++i;
	}

	if ( m_peopleDirty ) SavePeople();

	// broadcast state changes
	if ( m_dirty )
	{
		m_dirty = false;
		Json st = StateJson();
		for ( auto &c : m_clients ) Send( c, st );
	}
	for ( auto &c : m_clients )
	{
		if ( !c.pongDue ) continue;
		c.pongDue = false;
		Json j = Json::object();
		j.set( "type", "pong" );
		Send( c, j );
	}

	// write
	for ( auto &c : m_clients )
	{
		while ( !c.dead && !c.outbuf.empty() )
		{
			int n = send( ( SOCKET )c.sock, c.outbuf.data(), ( int )std::min<size_t>( c.outbuf.size(), 64 * 1024 ), 0 );
			if ( n > 0 ) { c.outbuf.erase( 0, n ); continue; }
			if ( WSAGetLastError() != WSAEWOULDBLOCK ) c.dead = true;
			break;
		}
	}
}
