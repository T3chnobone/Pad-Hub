# Pad Hub

A small Windows app that sits in the tray, owns the game controllers through SDL2, and shares
controller, lobby, profile, score and menu information with any game or tool that connects to it.

- **Window:** shows every connected pad with its picture (Xbox 360, PS4, PS5; other pads use the
  closest picture, faded), its battery, and what the connected games say about it (player, profile, team,
  menu control).
- **PS4 / PS5:** each card shows the light bar's colour on the picture and by name. Games set it
  through the hub (`led` command); until one does, the card shows SDL's default colour for the pad's
  player number. The colour can't be changed from the hub window.
- **Xbox 360:** Windows lights the ring quadrant from the pad's XInput slot. The hub reads XInput
  itself and matches each pad to its slot, then shows the same quadrant lit on the picture and on a
  larger ring badge. (SDL's player index is not the slot: SDL reads Xbox pads through Raw Input and
  numbers every pad, PS ones included, in the order they were found.) With one Xbox pad the match is
  instant; with several, press any button on a pad and its card picks up the right quadrant. No driver
  swap is needed or done, so the hub can't change which quadrant is lit.
- **Rumble** buzzes a pad so you can tell which one it is. Pressing any button on a pad flashes its card.
- **Interface** (Settings): **Minimal** shows small pad cards and nothing else; **Pads** shows full pad
  cards and the **Players** page; **Full** maximises the window, puts the pads in a strip along the
  anchored edge, and fills the rest with a **game library** (alphabetical). **+ Add game** (beside the
  heading) offers **Browse...** for an exe or shortcut on this PC, or **Compatible Pad Hub games via
  GitHub**: repositories on github.com/T3chnobone with a Windows release zip (ones tagged with the
  topic `pad-hub` are listed first as ready). Installing unpacks the latest release into `games\<repo>\`
  next to Pad Hub and adds its exe (a `padhub.json` in the zip, `{"exe": "bin/game.exe", "name": "..."}`,
  picks the exe; otherwise the biggest exe is used).
  Adding a game asks you to pick its name (folder, exe or file details, or type your own), then
  which **SteamGridDB** game it is (or search for something else, or none); that fills in its year
  and cover. Without a SteamGridDB key the second step is skipped. Steam isn't used. Right-click a
  game (or press B on it) for **Launch**, **Scrape** (pick the name and game again), **Change cover
  art**, **Launch options** (like Steam's: text is passed to the game, and `%command%` stands for the
  game, e.g. `start /high %command% -windowed`) and **Remove**.
- **Cover art** comes from **SteamGridDB** (community grids; needs your own free API key: copy it
  from steamgriddb.com, then **Paste key** in Settings; it's kept in `pad-hub.ini` on this PC only)
  and **OpenRetro** (box art from openretro.org, mostly Amiga and other retro systems), shown side
  by side to pick from. `pad-hub.exe --test-covers "name" [key]` logs what each source finds.
- **Joining:** whenever a pad connects (in any interface), its card asks who's playing: left / right
  picks anyone on the Players page, a new player, Guest, or **Turn this pad off** (switches the pad
  off: wireless Xbox pads power off, PS4 / PS5 pads on Bluetooth disconnect, wired pads go dark), and
  A / Cross accepts. Picking works while Pad Hub or the desktop is in front, never while a game has
  focus (so in-game presses can't pick by accident); Pad Hub never takes focus, and only shows itself
  from the tray when no full-screen game is up. A pad that reconnects (say it dropped mid-game) gets
  its last player back without picking. With Pad Hub focused, Start on a joined pad picks a different
  player and Back / Select leaves.
- **Pads in full screen** (button top right, or F11): the first player to join drives the library
  (d-pad or left stick moves, A launches, B opens a game's options). If they leave, turn their pad
  off or unplug it, the others are asked to press Start to take charge. Hints bottom right are drawn
  for the pad in charge (Xbox letters, PlayStation shapes). Typing uses an on-screen keyboard (A type,
  B delete, X space, Y done, shoulders move the text cursor; the arrow keys and Enter work too). While typing, the Left / Right / Home / End keys move the text cursor. Outside full screen menus are mouse
  only.
- **Players** page: players run across the top and games down the side, alphabetical. Click a
  name to rename it, x to remove. The players scroll sideways (mouse wheel over them, or the arrows
  at either end) and the games scroll down.
- **Settings** opens in its own window (the Settings tab, or the tray menu), sized to fit the screen, in two
  columns when wide. Changes wait for **Apply**; **Close** without applying discards them. **Check for updates**
  looks for a newer release on GitHub; if there is one, **Download and install** fetches it, swaps
  the files in (settings, games and covers stay) and restarts Pad Hub. Releases are built by
  `.github/workflows/release.yml` when a version tag like `v0.2.0` is pushed.
- **Display** (Settings, with 2 or 3 displays): pick the display Pad Hub goes on; a separate choice
  is kept for 2 and for 3 displays, and it moves when a display is plugged in or out.
- **Settings**: pin the window to any screen corner, the top, bottom, left or right edge, or leave
  it free. At the top or bottom the pads sit in one row; at a side, one column; in a corner, whichever
  fits bigger. If they still don't fit, the window is drawn smaller (down to 60%) and then scrolls.
  The same page has **Turn all pads off when Pad Hub quits** (on by default): wireless Xbox pads are
  powered off through XInput, PS4/PS5 pads on Bluetooth are disconnected (which switches them off), and
  wired pads have their light bars turned off.

## Running

`build\Release\pad-hub.exe` needs `SDL2.dll` (2.24 or newer) and the `assets` folder next to it;
the build copies both.

- Closing the window keeps the hub running in the tray. Click the tray icon to open it again, or
  right-click it for **Settings**, **Start with Windows**, **Keep light bar colours if a game resets them**, and **Quit**.
- Launching the exe again opens the running hub instead of starting a second one.
- `--background` starts hidden in the tray (this is what Start with Windows uses).
- `--quit` tells the running hub to quit (turning pads off), e.g. before replacing the exe.
- `--demo` adds four fake pads; `--snapshot file.png --demo` renders one frame to a PNG and exits.
- A log is written to `pad-hub.log` next to the exe.

## Building

Visual Studio 2022 and CMake. No SDL headers or libraries are needed; SDL2.dll is loaded at runtime.

```
cmake -S . -B build -G "Visual Studio 17 2022" -A Win32
cmake --build build --config Release
```

`-A Win32` matches the 32-bit SDL2.dll that the GoldenEye: Source mod ships (copied from
`PADHUB_SDL2_DLL`). For a 64-bit build, use `-A x64` and point `PADHUB_SDL2_DLL` at a 64-bit SDL2.dll.

## Players

The **Players** page links one person's profile names across games ("Anthony" is Bond in
GoldenEye and ANTHONY in Micro Machines). Click **+ Add person**, type a name, then use **< >**
in each game's column to pick that person's profile there. A game's column appears once it has
connected and sent its profile list. Saved in `people.json` next to the exe.

A game asks the hub for its own name for whoever holds a pad with `PadHubClient::ProfileFor(path)`:
the linked name if there is one, otherwise the other game's profile name.

## Protocol

TCP on `127.0.0.1:27935` (change with `port=` in `pad-hub.ini`). Each message is one JSON object on
one line, both ways. `tools/test_client.py` is a working example.

Whatever an app publishes (lobby, scores, menu, values) is removed when it disconnects.

### Finding a pad

Commands that refer to a pad accept any one of these fields, checked in this order:

| field    | meaning |
|----------|---------|
| `pad`    | the hub's id, e.g. `"pad3"` (from the hub's `state` message) |
| `path`   | SDL device path (`SDL_GameControllerPath`), the same in every process |
| `serial` | SDL serial (`SDL_GameControllerGetSerial`), e.g. a PS4/PS5 Bluetooth address |
| `xinput` | XInput slot 1-4 for Xbox pads |
| `guid`   | SDL joystick GUID string (first pad that matches) |
| `player` | a lobby player number (for `led`, `rumble`, `menu`) |

### App to hub

| `cmd` | fields | does |
|-------|--------|------|
| `hello` | `app` | names the app; hub replies `welcome` then `state` |
| `get` | | hub replies with `state` |
| `lobby` | `pads`: list of `{<pad match>, player, profile, team, ...}` | replaces this app's whole lobby |
| `join` | `<pad match>, player, profile, team, ...` | adds or updates one lobby entry (keyed by `player`) |
| `leave` | `player` or `<pad match>` | removes a lobby entry |
| `scores` | `teams`: `[{name, score, color?:[r,g,b]}]`, plus any other fields (mode, players...) | sets the scores shown in the header |
| `menu` | `player` or `<pad match>` (send no fields to clear) | who controls the menus |
| `led` | `<pad match>`, `rgb`: `[r,g,b]` or `null`, `remember`?: true | sets a PS4/PS5 light bar (`null` = default) |
| `rumble` | `<pad match>`, `low`, `high` (0-1), `ms` | rumbles a pad |
| `set` | `key`, `value` (`null` deletes) | shared key/value for anything else |
| `profiles` | `names`: list of this game's saved profile names | offered for linking on the People page |
| `ping` | | hub replies `pong` after applying everything sent before it |

Extra fields in lobby entries (e.g. `character`, `color`) are kept and passed back to every app.
When a lobby entry gives a PS4/PS5/Switch pad a `player` number, the hub sets that pad's SDL player
index, which lights the matching player dots on a PS5 pad.

### Hub to app

- `{"type":"welcome","hub":"pad-hub","version":1,"client":N}`
- `{"type":"state", ...}`, sent to every app whenever anything changes:
  - `pads`: `[{pad, type, type_name, name, path, serial, guid, vendor, product, player_index, xinput, battery, has_led, led, lobby, menu}]`
    (`type` is `xbox360`, `xboxone`, `ps4`, `ps5`, `switch_pro`, ...; `lobby` is that pad's lobby entry or null)
  - `lobby`: every lobby entry, with the matched `pad` id (null if no pad matched), `app`, and `person`
    (the People page name linked to that app's profile, or null)
  - `scores`, `menu`: as last sent, plus `app` (and the matched `pad` for menu)
  - `people`: `[{name, profiles: {app: profile}}]` from the People page
  - `values`: the shared key/values
  - `apps`: connected apps
- `{"type":"pong"}`, `{"type":"error","message":"..."}`

Example session:

```
> {"cmd":"hello","app":"GoldenEye Source"}
< {"type":"welcome","hub":"pad-hub","version":1,"client":1}
< {"type":"state","pads":[{"pad":"pad0","type":"ps5",...}],...}
> {"cmd":"lobby","pads":[{"path":"\\\\?\\HID#VID_054C&PID_0CE6...","player":1,"profile":"Bond","team":"MI6"}]}
> {"cmd":"scores","teams":[{"name":"MI6","score":12},{"name":"Janus","score":9}]}
> {"cmd":"menu","player":1}
> {"cmd":"led","player":1,"rgb":[0,80,255]}
```
