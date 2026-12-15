#include "padhub_client.h"
#include <chrono>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment( lib, "ws2_32.lib" )
typedef SOCKET sock_t;
static const sock_t kNoSock = INVALID_SOCKET;
static int LastErr() { return WSAGetLastError(); }
static bool WouldBlock( int e ) { return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS || e == WSAEALREADY; }
static void CloseSock( sock_t s ) { closesocket( s ); }
static void SetNonBlocking( sock_t s ) { u_long nb = 1; ioctlsocket( s, FIONBIO, &nb ); }
#else
#include <sys/socket.h>
#include <sys/select.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
typedef int sock_t;
static const sock_t kNoSock = -1;
static int LastErr() { return errno; }
static bool WouldBlock( int e ) { return e == EWOULDBLOCK || e == EAGAIN || e == EINPROGRESS || e == EALREADY; }
static void CloseSock( sock_t s ) { close( s ); }
static void SetNonBlocking( sock_t s ) { fcntl( s, F_SETFL, fcntl( s, F_GETFL, 0 ) | O_NONBLOCK ); }
#endif

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

static unsigned long long NowMs()
{
	using namespace std::chrono;
	return ( unsigned long long )duration_cast<milliseconds>( steady_clock::now().time_since_epoch() ).count();
}

static Json Cmd( const char *cmd )
{
	Json j = Json::object();
	j.set( "cmd", cmd );
	return j;
}

void PadHubClient::Start( const char *appName, int port )
{
#ifdef _WIN32
	static bool wsa = false;
	if ( !wsa ) { WSADATA d; WSAStartup( MAKEWORD( 2, 2 ), &d ); wsa = true; }
#endif
	m_app = appName ? appName : "game";
	m_port = port;
	m_started = true;
	m_nextTry = 0;
}

void PadHubClient::Stop()
{
	Close();
	m_started = false;
}

void PadHubClient::Close()
{
	if ( m_sock != -1 ) CloseSock( ( sock_t )m_sock );
	m_sock = -1;
	m_connected = m_connecting = false;
	m_in.clear();
	m_out.clear();
	if ( !m_state.isNull() ) { m_state = Json(); m_changed = true; }
}

void PadHubClient::Connect()
{
	sock_t s = socket( AF_INET, SOCK_STREAM, IPPROTO_TCP );
	if ( s == kNoSock ) return;
	SetNonBlocking( s );
	int one = 1;
	setsockopt( s, IPPROTO_TCP, TCP_NODELAY, ( const char * )&one, sizeof( one ) );
	sockaddr_in a;
	memset( &a, 0, sizeof( a ) );
	a.sin_family = AF_INET;
	a.sin_port = htons( ( unsigned short )m_port );
	a.sin_addr.s_addr = htonl( INADDR_LOOPBACK );
	int r = connect( s, ( sockaddr * )&a, sizeof( a ) );
	if ( r != 0 && !WouldBlock( LastErr() ) ) { CloseSock( s ); return; }
	m_sock = ( intptr_t )s;
	m_connecting = true;
}

void PadHubClient::Poll()
{
	if ( !m_started ) return;
	unsigned long long now = NowMs();

	if ( m_sock == -1 )
	{
		if ( now < m_nextTry ) return;
		m_nextTry = now + 2000;
		Connect();
		if ( m_sock == -1 ) return;
	}

	if ( m_connecting )
	{
		fd_set w, e;
		FD_ZERO( &w ); FD_ZERO( &e );
		FD_SET( ( sock_t )m_sock, &w );
		FD_SET( ( sock_t )m_sock, &e );
		timeval tv = { 0, 0 };
		int r = select( ( int )m_sock + 1, nullptr, &w, &e, &tv );
		if ( r == 0 ) { if ( now >= m_nextTry ) Close(); return; } // still connecting; give up after 2 s
		int err = 0;
		socklen_t len = sizeof( err );
		getsockopt( ( sock_t )m_sock, SOL_SOCKET, SO_ERROR, ( char * )&err, &len );
		if ( r < 0 || err != 0 || FD_ISSET( ( sock_t )m_sock, &e ) ) { Close(); return; }
		m_connecting = false;
		m_connected = true;
		Json hello = Cmd( "hello" );
		hello.set( "app", m_app );
		Send( hello );
		// re-publish what this game had set before a reconnect
		Json lobby = Cmd( "lobby" );
		Json list = Json::array();
		for ( auto &e2 : m_published ) list.push( e2 );
		lobby.set( "pads", list );
		Send( lobby );
		if ( !m_lastScores.isNull() ) Send( m_lastScores );
		if ( !m_lastProfiles.isNull() ) Send( m_lastProfiles );
		if ( !m_lastMenu.isNull() ) Send( m_lastMenu );
	}

	// read
	char buf[ 8192 ];
	for ( ;; )
	{
		int n = ( int )recv( ( sock_t )m_sock, buf, sizeof( buf ), 0 );
		if ( n > 0 ) { m_in.append( buf, n ); continue; }
		if ( n == 0 || !WouldBlock( LastErr() ) ) { Close(); return; }
		break;
	}
	size_t nl;
	while ( ( nl = m_in.find( '\n' ) ) != std::string::npos )
	{
		std::string line = m_in.substr( 0, nl );
		m_in.erase( 0, nl + 1 );
		bool ok = false;
		Json msg = Json::parse( line, &ok );
		if ( ok && msg.str( "type" ) == "state" ) { m_state = msg; m_changed = true; }
	}

	// write
	while ( !m_out.empty() )
	{
		int n = ( int )send( ( sock_t )m_sock, m_out.data(), ( int )m_out.size(), MSG_NOSIGNAL );
		if ( n > 0 ) { m_out.erase( 0, n ); continue; }
		if ( !WouldBlock( LastErr() ) ) Close();
		break;
	}
}

void PadHubClient::Send( const Json &j )
{
	if ( !m_connected ) return; // remembered state is re-sent on connect
	m_out += j.dump();
	m_out += '\n';
}

// ---- reading ----
const Json *PadHubClient::LobbyPlayer( int player ) const
{
	const Json *lobby = m_state.get( "lobby" );
	if ( !lobby ) return nullptr;
	for ( auto &e : lobby->a )
		if ( ( int )e.num( "player", -1 ) == player ) return &e;
	return nullptr;
}

bool PadHubClient::FindPlayer( const char *sdlPath, int *player, std::string *profile, std::string *team, const char *serial ) const
{
	const Json *pads = m_state.get( "pads" );
	if ( !pads ) return false;
	for ( auto &p : pads->a )
	{
		bool match = ( sdlPath && *sdlPath && p.str( "path" ) == sdlPath ) || ( serial && *serial && p.str( "serial" ) == serial );
		if ( !match ) continue;
		const Json *l = p.get( "lobby" );
		if ( !l || !l->isObj() ) return false;
		if ( player ) *player = ( int )l->num( "player", -1 );
		if ( profile ) *profile = l->str( "profile" );
		if ( team ) *team = l->str( "team" );
		return true;
	}
	return false;
}

const Json *PadHubClient::OtherAppEntry( const char *sdlPath, const char *serial ) const
{
	const Json *lobby = m_state.get( "lobby" );
	const Json *pads = m_state.get( "pads" );
	if ( !lobby ) return nullptr;
	std::string padId;
	if ( pads )
		for ( auto &p : pads->a )
			if ( ( sdlPath && *sdlPath && p.str( "path" ) == sdlPath ) || ( serial && *serial && p.str( "serial" ) == serial ) )
				padId = p.str( "pad" );
	// A running game's entry first, then a closed game's kept last lobby.
	for ( int pass = 0; pass < 2; ++pass )
		for ( auto &e : lobby->a )
		{
			bool kept = e.get( "kept" ) && e.get( "kept" )->t == Json::Bool && e.get( "kept" )->b;
			if ( kept != ( pass == 1 ) || ( !kept && e.str( "app" ) == m_app ) ) continue;
			bool match = ( sdlPath && *sdlPath && e.str( "path" ) == sdlPath ) || ( serial && *serial && e.str( "serial" ) == serial ) || ( !padId.empty() && e.str( "pad" ) == padId );
			if ( match ) return &e;
		}
	return nullptr;
}

std::string PadHubClient::PersonFor( const char *sdlPath, const char *serial ) const
{
	const Json *e = OtherAppEntry( sdlPath, serial );
	return e ? e->str( "person" ) : std::string();
}

std::string PadHubClient::ProfileFor( const char *sdlPath, const char *serial ) const
{
	const Json *e = OtherAppEntry( sdlPath, serial );
	if ( !e ) return std::string();
	std::string person = e->str( "person" );
	if ( !person.empty() )
		if ( const Json *people = m_state.get( "people" ) )
			for ( auto &p : people->a )
				if ( p.str( "name" ) == person )
					if ( const Json *pr = p.get( "profiles" ) )
						if ( pr->has( m_app.c_str() ) ) return pr->str( m_app.c_str() );
	return e->str( "profile" );
}

int PadHubClient::MenuPlayer() const
{
	const Json *m = m_state.get( "menu" );
	return m && m->has( "player" ) ? ( int )m->num( "player" ) : -1;
}

std::vector<std::pair<std::string, int>> PadHubClient::TeamScores() const
{
	std::vector<std::pair<std::string, int>> v;
	const Json *s = m_state.get( "scores" );
	const Json *teams = s ? s->get( "teams" ) : nullptr;
	if ( teams )
		for ( auto &t : teams->a ) v.emplace_back( t.str( "name" ), ( int )t.num( "score" ) );
	return v;
}

const Json *PadHubClient::Value( const char *key ) const
{
	const Json *v = m_state.get( "values" );
	return v ? v->get( key ) : nullptr;
}

// ---- publishing ----
void PadHubClient::JoinEntry( const Json &entry )
{
	int player = ( int )entry.num( "player", -1 );
	bool replaced = false;
	for ( auto &e : m_published )
		if ( player >= 0 && ( int )e.num( "player", -2 ) == player ) { e = entry; replaced = true; }
	if ( !replaced ) m_published.push_back( entry );
	Json j = entry;
	j.set( "cmd", "join" );
	Send( j );
}

void PadHubClient::Join( const char *sdlPath, int player, const std::string &profile, const std::string &team )
{
	Json e = Json::object();
	if ( sdlPath && *sdlPath ) e.set( "path", sdlPath );
	e.set( "player", player );
	e.set( "profile", profile );
	if ( !team.empty() ) e.set( "team", team );
	JoinEntry( e );
}

void PadHubClient::Leave( int player )
{
	for ( size_t i = 0; i < m_published.size(); )
		if ( ( int )m_published[ i ].num( "player", -2 ) == player ) m_published.erase( m_published.begin() + i );
		else ++i;
	Json j = Cmd( "leave" );
	j.set( "player", player );
	Send( j );
}

void PadHubClient::ClearLobby()
{
	m_published.clear();
	Json j = Cmd( "lobby" );
	j.set( "pads", Json::array() );
	Send( j );
}

void PadHubClient::SetLobby( const std::vector<Json> &entries )
{
	if ( entries.size() == m_published.size() )
	{
		bool same = true;
		for ( size_t i = 0; i < entries.size() && same; ++i ) same = entries[ i ] == m_published[ i ];
		if ( same ) return;
	}
	m_published = entries;
	Json j = Cmd( "lobby" );
	Json list = Json::array();
	for ( auto &e : entries ) list.push( e );
	j.set( "pads", list );
	Send( j );
}

void PadHubClient::ScoresJson( const Json &scores )
{
	Json j = scores;
	j.set( "cmd", "scores" );
	if ( j == m_lastScores ) return;
	m_lastScores = j;
	Send( j );
}

void PadHubClient::Scores( const std::vector<std::pair<std::string, int>> &teams )
{
	Json j = Cmd( "scores" );
	Json list = Json::array();
	for ( auto &t : teams )
	{
		Json o = Json::object();
		o.set( "name", t.first );
		o.set( "score", t.second );
		list.push( o );
	}
	j.set( "teams", list );
	if ( j == m_lastScores ) return; // nothing changed
	m_lastScores = j;
	Send( j );
}

void PadHubClient::Menu( int player )
{
	Json j = Cmd( "menu" );
	if ( player >= 0 ) j.set( "player", player );
	if ( j == m_lastMenu ) return;
	m_lastMenu = j;
	Send( j );
}

void PadHubClient::Led( int player, int r, int g, int b )
{
	Json j = Cmd( "led" );
	j.set( "player", player );
	Json rgb = Json::array();
	rgb.push( r ); rgb.push( g ); rgb.push( b );
	j.set( "rgb", rgb );
	Send( j );
}

void PadHubClient::Rumble( int player, float low, float high, int ms )
{
	Json j = Cmd( "rumble" );
	j.set( "player", player );
	j.set( "low", ( double )low );
	j.set( "high", ( double )high );
	j.set( "ms", ms );
	Send( j );
}

void PadHubClient::Profiles( const std::vector<std::string> &names )
{
	Json j = Cmd( "profiles" );
	Json list = Json::array();
	for ( auto &n : names ) list.push( n );
	j.set( "names", list );
	if ( j == m_lastProfiles ) return;
	m_lastProfiles = j;
	Send( j );
}

void PadHubClient::Set( const char *key, const Json &value )
{
	Json j = Cmd( "set" );
	j.set( "key", key );
	j.set( "value", value );
	Send( j );
}
