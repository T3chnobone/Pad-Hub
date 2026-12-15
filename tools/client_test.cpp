// Checks the drop-in client against a running hub: publishes, then reads it back.
#include "../client/padhub_client.h"
#include <stdio.h>
#include <thread>
#include <chrono>

int main()
{
	PadHubClient hub;
	hub.Start( "Client test" );
	for ( int i = 0; i < 300 && !hub.Connected(); ++i ) { hub.Poll(); std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) ); }
	if ( !hub.Connected() ) { printf( "could not connect to the hub\n" ); return 1; }
	hub.Join( "test-path", 3, "Trevelyan", "Janus" );
	hub.Scores( { { "MI6", 4 }, { "Janus", 7 } } );
	hub.Menu( 3 );
	for ( int i = 0; i < 50; ++i ) { hub.Poll(); std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) ); }
	const Json *p3 = hub.LobbyPlayer( 3 );
	printf( "connected=%d menu=%d player3=%s\n", hub.Connected(), hub.MenuPlayer(), p3 ? p3->dump().c_str() : "none" );
	for ( auto &t : hub.TeamScores() ) printf( "  %s %d\n", t.first.c_str(), t.second );
	return p3 && hub.MenuPlayer() == 3 ? 0 : 2;
}
