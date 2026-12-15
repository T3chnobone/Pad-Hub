# Adding Pad Hub to a game

1. Copy this `client` folder into the game's source (four files: `padhub_client.h/.cpp`, `json.h/.cpp`).
2. Add `padhub_client.cpp` and `json.cpp` to the game's build. In CMake:

   ```cmake
   target_sources(YourGame PRIVATE client/padhub_client.cpp client/json.cpp)
   ```

   On Windows it links `ws2_32` by itself. On Linux nothing extra is needed.
3. Add the lines below. The game still works if the hub isn't running: the client just
   keeps trying every 2 seconds in the background, and nothing waits on it.

## Every game

```cpp
#include "client/padhub_client.h"

static PadHubClient g_padHub;

// once at startup
g_padHub.Start( "Spaghettikart" );        // the name shown in the hub window

// once per frame (main loop)
g_padHub.Poll();
```

## Reading what another game published (profiles, player numbers, menu, scores)

Use this in a game that follows GoldenEye's lobby, such as Spaghettikart or Micro Machines.

```cpp
// For each SDL controller the game has open:
int player;
std::string profile, team;
if ( g_padHub.FindPlayer( SDL_GameControllerPath( controller ), &player, &profile, &team ) )
{
    // put this pad in slot `player` (1 = player 1), and name it `profile`
}

int menuPlayer = g_padHub.MenuPlayer();   // -1 if nobody has said
for ( auto &t : g_padHub.TeamScores() )   // t.first = team name, t.second = score
    ;

if ( g_padHub.StateChanged() )            // true once after anything changes
    ;                                     // e.g. rebuild the player list
```

`SDL_GameControllerPath` needs SDL 2.24 or newer. With SDL 3, use `SDL_GetGamepadPath`.

## Publishing (the game that owns the lobby, e.g. GoldenEye)

```cpp
// when a pad joins the lobby or changes profile/team
g_padHub.Join( SDL_GameControllerPath( controller ), 1, "Bond", "MI6" );

// when a player leaves
g_padHub.Leave( 1 );

// or simplest: send the whole lobby every so often (only sent when it changes)
std::vector<Json> lobby;  // one Json::object() per player: path, player, profile, team
g_padHub.SetLobby( lobby );

// when scores change (only sends if they actually changed, so calling it every frame is fine)
g_padHub.Scores( { { "MI6", 12 }, { "Janus", 9 } } );

// whoever controls the menus
g_padHub.Menu( 1 );

// optional extras
g_padHub.Led( 1, 0, 80, 255 );            // PS4/PS5 light bar for player 1
g_padHub.Rumble( 2, 0.5f, 0.5f, 300 );    // buzz player 2
g_padHub.Set( "map", Json( "ge_archives" ) );  // any shared value; read back with Value("map")
```

The client remembers what it published and sends it again if the hub restarts. When the game
quits, the hub drops everything that game published.
