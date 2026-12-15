# Pad Hub

A small Windows app that sits in the tray, owns the game controllers through SDL2, and shares
controller, lobby, profile, score and menu information with any game or tool that connects to it.

- **Window:** shows every connected pad with its picture (Xbox 360, PS4, PS5; other pads use the
  closest picture, faded), its battery, and what the connected games say about it (player, profile, team,
  menu control).
- **PS4 / PS5:** pick a light bar colour from the swatches or the R/G/B sliders. The colour is
  remembered per pad (by serial) in `pad-hub.ini`. "Default" hands it back to SDL's player colour.
- **Xbox 360:** Windows lights the ring quadrant from the pad's XInput slot. The hub reads that slot
  and shows the same quadrant lit on the picture and on a larger ring badge. No driver swap is needed
  or done, so the hub can't change which quadrant is lit.
- **Rumble** buzzes a pad so you can tell which one it is. Pressing any button on a pad flashes its card.

## Running

`build\Release\pad-hub.exe` needs `SDL2.dll` (2.24 or newer) and the `assets` folder next to it;
the build copies both.

- Closing the window keeps the hub running in the tray. Click the tray icon to open it again, or
  right-click it for **Start with Windows**, **Keep light bar colours if a game resets them**, and **Quit**.
- Launching the exe again opens the running hub instead of starting a second one.
- `--background` starts hidden in the tray (this is what Start with Windows uses).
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
| `ping` | | hub replies `pong` after applying everything sent before it |

Extra fields in lobby entries (e.g. `character`, `color`) are kept and passed back to every app.
When a lobby entry gives a PS4/PS5/Switch pad a `player` number, the hub sets that pad's SDL player
index, which lights the matching player dots on a PS5 pad.

### Hub to app

- `{"type":"welcome","hub":"pad-hub","version":1,"client":N}`
- `{"type":"state", ...}`, sent to every app whenever anything changes:
  - `pads`: `[{pad, type, type_name, name, path, serial, guid, vendor, product, player_index, xinput, battery, has_led, led, lobby, menu}]`
    (`type` is `xbox360`, `xboxone`, `ps4`, `ps5`, `switch_pro`, ...; `lobby` is that pad's lobby entry or null)
  - `lobby`: every lobby entry, with the matched `pad` id (null if no pad matched) and `app`
  - `scores`, `menu`: as last sent, plus `app` (and the matched `pad` for menu)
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
