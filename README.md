<p align="center">
  English | <a href="./README_JP.md">日本語</a>
</p>

# TriggerOn Client

Windows game client for TriggerOn, a multiplayer FPS built with Direct3D 11 and Win32. The in-game UI (menus, HUD, settings) is written in HTML/CSS/JS and rendered through [Ultralight](https://ultralig.ht/).

The authoritative server is [game_server](https://github.com/ProjectTriggerOn/game_server). The two share the wire protocol, so they are released together.

## Features

- **Direct3D 11** rendering with HLSL shaders (lit, unlit, skeletal animation)
- **Server-authoritative netcode** with client-side prediction, rollback reconciliation, and snapshot interpolation/extrapolation for remote players
- **Up to 10 players** (5v5 team-based) with team-colored models rendered from server state
- **Three network modes**: mock (offline), local (LAN), remote (internet)
- **Skeletal animation** via ASSIMP with snapshot-based cross-fade and additive-layer blending
- **HTML/CSS/JS UI via Ultralight**: title menu, in-game HUD, and pause/settings overlays run as a single-page app composited over the 3D scene. Settings apply live to engine state (e.g. mouse sensitivity) and persist across runs in a machine-written `user_settings.toml`. Debug builds hot-reload edits to `ui_src/` without restarting the game.
- **3D audio** via a miniaudio backend behind a backend-agnostic facade: four mix buses (SFX/UI/Music/Ambient), per-sound voice pools with priority stealing, and a TOML sound catalog. Gameplay sounds (shots, reloads, jumps, landings, damage, deaths, kill confirms, a per-player footstep metronome) are derived client-side by diffing consecutive server snapshots, so they need no protocol messages of their own. The local player's own weapon/ADS audio comes from the prediction path instead, so it isn't delayed by a round trip. Bus volumes are live settings.
- **Recoil and weapon feel**: visual punch, real kick, and bloom are predicted locally from `fireCounter` (no RNG) and reconciled against the server, which runs the same mirrored `recoil_math.h`. The crosshair tracks the real spread cone and fades out while ADS. There are also hitmarkers and an under-fire damage vignette.
- **Impact FX**: surface-aligned bullet-hole decals (fixed ring buffer) and spark particle bursts, driven by a local raycast against the collision world.
- **Red-dot reticle** drawn on the first- and third-person weapon sights, size tunable live via `weapon.reticle_scale`.
- **Match flow in the HUD**: team score, kill feed, scoreboard, and an end-of-match result screen, all derived from the snapshot.
- **Shared `.map` format**: the client loads the map named by `[network].map` from `resource/maps/` (`yard` in the shipped config) and, on connect, checks the server's `MAP_INFO` collision checksum against the map it loaded.

## Requirements

- **OS**: Windows 10 or later
- **IDE**: Visual Studio 2022 (platform toolset v143)
- **C++ Standard**: C++17
- **Ultralight SDK 1.4.0** (win-x64), vendored under `ThirdParty/ultralight/` (`include/`, `lib/`, `resources/`). The four runtime DLLs (`Ultralight.dll`, `UltralightCore.dll`, `WebCore.dll`, `AppCore.dll`) must be in `ThirdParty/ultralight/bin/`; the post-build step copies them next to the executable. Get the SDK from <https://ultralig.ht/>.

## Build

**From Visual Studio:**

Open `TriggerOn.sln`, select **Release | x64**, and build the solution.

**From command line:**

```
msbuild TriggerOn.sln /p:Configuration=Release /p:Platform=x64
```

The post-build step:

- compiles the HLSL shaders to `.cso` (including the UI compositing shaders `ui_vs`/`ui_ps`) and copies them to `resource/shader/`,
- copies the Ultralight DLLs and `assimp-vc143-mt.dll` next to the executable (`$(TargetDir)`) so the build tree is runnable (the shipped zip puts them in `bin/` instead),
- on **Release**, mirrors `ui_src/` into `resource/ui/` and `ThirdParty/ultralight/resources/` into `resource/ultralight/resources/` so both ship with the build. On **Debug** both are read in place from the source tree, which enables hot reload.

## Configuration

Edit `config/config.toml` (the `config/` folder beside the executable). That file documents every key; the excerpt below only lists them. Settings changed in-game are written to `config/user_settings.toml`, a machine-written overlay that takes precedence over `config.toml` and is not meant to be edited by hand.

```toml
[network]
mode        = "mock"      # "mock" | "local" | "remote"
map         = "yard"  # resource/maps/<name>; must match the server's --map
server_port = 7777
local_host  = "127.0.0.1"
remote_host = "127.0.0.1"

[client]
# Legacy window size; [display].width/height take precedence when > 0.
window_width  = 1920
window_height = 1080

[display]
# mode/width/height/monitor_index apply through the settings page APPLY button
# and revert automatically after 15s if not confirmed (a black-screen mode
# restores itself). vsync/fov/max_fps apply live.
mode          = "windowed"   # "windowed" | "borderless" | "exclusive"
width         = 1920         # 0 = native/auto
height        = 1080
aspect_ratio  = "all"        # UI filter only: "all" | "16:9" | "16:10" | "21:9" | "4:3"
monitor_index = 0            # DXGI output index (0 = primary)
vsync         = true
fov           = 90.0         # FPS camera vertical FOV, in degrees
max_fps       = 0            # frame cap; 0 = uncapped

[weapon]
reticle_scale = 2.5          # red-dot size multiplier on the authored quad (live)

[log]
enabled = true
root    = "logs"

[debug]
# Boot scene: "game" | "title" | "ui_test" | "editor"
#   title   : Ultralight title menu (PLAY / SETTINGS / QUIT)
#   game    : drop straight into gameplay
#   ui_test : UI development sandbox: no gameplay, no 3D, all input goes to the UI
#   editor  : level editor (Debug builds only)
start_scene           = "title"
error_threshold       = 0.5     # skip CORR rows with err <= this
log_every_correction  = false
log_jump_events       = true
log_softmode_state    = true
softmode_sample_ticks = 16

[audio]
# All five are live settings (no APPLY button).
master  = 0.8
sfx     = 1.0
ui      = 0.8
music   = 0.6
ambient = 0.5
```

### Network Modes

| Mode | Description | Server required |
|------|-------------|-----------------|
| `mock` | In-process mock server; the game is fully playable offline | No |
| `local` | ENet UDP to `127.0.0.1` | Yes (local) |
| `remote` | ENet UDP to `remote_host` | Yes (remote) |

In `local` / `remote` the ENet host comes up at launch but **does not connect**.
The client joins the server's match room only on PLAY from the title or NEXT
MATCH from the result screen, and leaving the game gives the slot back. The
server counts joined players, not connected peers, so a client sitting on the
title menu neither occupies a slot nor counts toward a match's minimum players.
Joining is a short handshake (connect, verify the map's collision checksum
against the server's `MAP_INFO`, `JOIN_REQUEST`, wait for the server's first
snapshot). The loading screen stays up until it completes, so the first frame of
gameplay has an authoritative world to draw. If the join doesn't complete within
5 s it times out and leaves the client disconnected instead of hanging; pressing
PLAY again retries.

#### `mock`: the offline server

`MockServer` is a second implementation of the authoritative server that runs
inside the client process, behind the same `INetwork` interface as the ENet
path: same 32 Hz accumulator tick, same `InputCmd` in and `Snapshot` out, same
`recoil_math.h`. `MockNetwork` is the transport: two mutex-guarded queues where
the ENet client has a socket. Code above the interface can't tell which one it
is talking to, so prediction, reconciliation, interpolation, the HUD, the kill
feed and the snapshot-diff audio all run for real with no server and no network.

It simulates:

- the local player server-side: movement, collision against the loaded map,
  gravity and jump, hitscan fire with RPM gating, reload, ammo, death and a 2 s
  respawn;
- nine bots (`MAX_PLAYERS - 1`), split RED/BLUE. They pace, can be shot,
  burst-fire (0.5 s on, 1.5 s off, at 600 RPM), auto-reload when the magazine
  empties, and die and respawn;
- lag compensation for shots at them, using a 64-tick (2 s) position ring per
  bot, rewound to the client's `viewTick` plus its sub-tick fraction, and never
  interpolating across a respawn teleport;
- scoring: K/D, team score, the kill-feed ring, and the score/time limits that
  end the match and set the winning team;
- spawns read from the loaded map when it has enough of them, falling back to
  the compiled-in layout otherwise.

Differences from a real server:

| | `mock` | a real server |
|---|---|---|
| Match flow | starts in `PLAYING` | `WAITING` → `COUNTDOWN` → `PLAYING` → `ENDED` |
| Joining | no handshake; PLAY drops straight into a live round | connect → map check → `JOIN_REQUEST` → first snapshot |
| Minimum players | none | `MatchConfig::MIN_PLAYERS` |
| Network | in-process queues: no latency, loss, reordering or rate limiting | UDP |
| Map check | not needed (one process, one map) | `MAP_INFO` collision checksum |
| Bot aim | bots fire straight along their spawn facing; the RED/BLUE layout produces the crossfire | real opponents aim |
| Local player | always RED, always id 0 | assigned by the server |

So `mock` exercises the client's simulation and presentation completely and its
networking not at all. Correction under latency only shows up in `local` /
`remote`.

## Controls

### Gameplay

| Input | Action |
|-------|--------|
| `W` `A` `S` `D` | Move |
| Mouse | Look |
| `Space` | Jump |
| `Left Shift` (hold) | Sprint |
| Left mouse (hold) | Fire (full-auto) |
| Right mouse (hold) | Aim down sights |
| `R` | Reload |
| `E` | Inspect weapon |
| `Tab` (hold) | Scoreboard |
| `Esc` | Pause menu |
| `F1` | Netcode overlay (see below) |

### Menus

| Input | Action |
|-------|--------|
| Left mouse | Confirm |
| `Esc` | Paused: resume · Settings: back |

### Level editor (`[debug].start_scene = "editor"`, Debug builds only)

| Input | Action |
|-------|--------|
| `Left Alt` + mouse drag | Orbit (left) · pan (middle) · dolly (right) |
| Mouse wheel | Dolly (no `Alt` needed) |
| `Q` `W` `E` `R` | Select · Move · Rotate · Scale tool |
| `B` | Drop a 1×1×1 box brush at the cursor's ground hit, grid-snapped |
| `N` | Drop the current catalog model at the cursor and seed its collider |
| `[` `]` | Previous / next model in the catalog |
| `Left Ctrl` (hold) | Invert grid snapping |
| `F` | Frame the selection |
| `A` | Frame the whole map |
| `Delete` | Delete the selection |
| `Ctrl` + `Z` / `Y` | Undo / redo |
| `F9` / `F10` | Save / reload the `.map` |

### UI sandbox (`[debug].start_scene = "ui_test"`)

`F5` title · `F6` HUD · `F7` pause · `F8` settings.

### The F1 netcode overlay

**F1** during gameplay toggles a diagnostic overlay, in shipped builds as well as
Debug ones. It draws collision wireframes (local capsule green, remote capsules
red, world AABBs blue for ground and orange for walls, the shot ray yellow) over
a text readout of:

- **Network**: connected, RTT, packet loss, inputs sent, the undrained snapshot
  queue, snapshot rate against the expected 32/s, and the gap between
  consecutive server ticks;
- **LagComp**: the tick the client is viewing and how far behind now that is,
  in ticks and milliseconds. This is how far back the server rewinds hitboxes
  for this client's shots;
- **Server**: the authoritative tick, time and position, to compare against the
  predicted one;
- **Correction**: the reconciliation mode (`OK` / `SOFT` / `RESIM` / `SNAP`) and
  the current position error in metres;
- **Input**: the movement axes and button bitfield last sent upstream;
- **Player**: team, health, player and weapon state, and the local fire counter
  beside the server's (a desynced shot prediction shows up here first);
- **Audio**: backend state, live voice count, events derived from the last
  snapshot diff, and the listener pose feeding the spatialiser;
- **Remotes**: a line per remote player with team, interpolation mode
  (`INTERP` / `EXTRAP` / `WAIT` / `SNAP` / `NODATA`, plus `STUCK` when it has
  stalled), buffered snapshot count, lerp factor and interpolation delay.

### Deterministic frame capture

Debug and Release builds can boot a fixed scene, render it without any human
input, and save the back buffer as a PNG — the mechanism renderer changes are
compared against the baseline images:

```
x64\Debug\TriggerOn.exe --scene title --capture captures/title.png
```

| Argument | Meaning |
|----------|---------|
| `--scene game\|title\|editor` | Boot this scene instead of `[debug].start_scene`. `editor` is Debug-only. |
| `--capture <path>` | Capture mode: at `--capture-frame`, save the back buffer to `<path>` plus the D3D debug-layer WARNING/ERROR/CORRUPTION messages to `<path>.d3d.txt`, then exit. |
| `--capture-frame <N>` | Frame to capture (default 300 — about 5 s at 60 fps). |
| `--resize-at <N> <W>x<H>` | On frame N, resize the client area to W×H through the normal `WM_SIZE` path (used to check non-16:9 sizes). The run fails if the window or swap chain does not end up at that size. |
| `--tonemap passthrough` | Bypass exposure, ACES tone mapping and sRGB encoding; write the saturated linear scene values straight to the back buffer (pipeline verification). |
| `--capture-test-warning` | Debug builds only: queue a known WARNING so the `.d3d.txt` log path can be self-tested. |

Capture mode ignores native keyboard and mouse input and suppresses UI and
player input, so keys, mouse buttons, wheel, relative deltas and mouse movement
cannot change the scene or add a hover state between runs, and the title page's
version stamp is fixed to `capture`. Window lifecycle and resize messages still
work, the mock simulation keeps running, and the cursor is never locked or
hidden. Quoted paths work. A bad argument, a failed PNG write, an incomplete
D3D log (unopenable/locked file, discarded messages, read/write errors) or a
run interrupted before both files were written reports to stderr and exits
non-zero instead of showing a MessageBox; missing folders are created
automatically. **F11** at any time saves `captures/f11_<yyyymmdd_hhmmss>.png`
(with a `_1`, `_2`, ... suffix if that name already exists).

Compare captures with the bundled Python tool (Pillow + NumPy):

```
python tools/compare_captures.py compare old.png new.png --expect-identical
python tools/compare_captures.py compare old.png new.png --region 0.1 0.15 0.9 0.75 \
    --expect-luma-ratio 0.95 1.05 --expect-channel-ratio 0.9 1.1
python tools/compare_captures.py spread game_1.png game_2.png game_3.png \
    --region 0.1 0.15 0.9 0.75
```

`compare` prints in-region luma p10/p50/p90 and per-channel means (with B/A
ratios) plus the largest single-channel difference; every `--expect-*`
condition must hold or it exits 1. `spread` prints the same-scene run-to-run
p50 spread, which is the noise floor any gameplay threshold has to clear.
Regions are 0–1 fractions of the image.

## Runtime Files

Unzipped artifact layout:

```
TriggerOn.exe
bin/                       # All DLLs (see below)
├── Ultralight.dll  UltralightCore.dll  WebCore.dll  AppCore.dll
├── assimp-vc143-mt.dll    # Model/animation loading
└── msvcp140*.dll  vcruntime140*.dll   # VC++ redistributable
config/
├── config.toml            # Shipped defaults (hand-edited)
├── audio_catalog.toml     # Sound table: files, buses, mix/spatialisation parameters
└── user_settings.toml     # Machine-written overlay (created at runtime)
logs/                      # Created at runtime
├── ultralight.log
└── <timestamp>/*.log
resource/
├── audio/                 # Mono 16-bit 44.1kHz WAVs (weapons, character, ui, ambient)
├── maps/                  # Map data (default.map, yard.map)
├── model/                 # 3D models and animations (.fbx)
├── shader/                # Compiled shaders (.cso, generated by build)
├── texture/               # Textures (.png, .jpg)
├── ui/                    # HTML/CSS/JS UI, mirrored from ui_src/ (Release builds)
└── ultralight/resources/  # Ultralight engine resources: cacert.pem, icudt67l.dat
```

Windows resolves an exe's implicit imports before `WinMain`, and only from the exe's own directory. To load the DLLs from `bin/`, the directly imported ones are delay-loaded and the exe adds `bin\` to its DLL search path at startup.

## In-Game UI (`ui_src/`)

The in-game UI in `ui_src/` is a plain HTML/CSS/JS single-page app with no build tooling and no framework. A single Ultralight `View` is composited over the 3D scene; `router.js` shows one page at a time, chosen from C++ by the current game state.

```
ui_src/
├── index.html             # SPA shell (Ultralight entry point)
├── dev.html               # Browser entry point: mock bridge + dev overlay
├── shared.css
├── router.js              # show/hide page switching + lifecycle hooks
├── dev/
│   ├── README.md          # Browser-based UI development workflow
│   └── mock_bridge.js     # Mock window.game.* API, loaded only by dev.html
├── fonts/                 # Saira, Share Tech Mono
└── pages/
    ├── title.{html,css,js}
    ├── settings.{html,css,js}
    └── game/
        ├── hud.{html,css,js}
        ├── pause.{html,css,js}
        └── result.{html,css,js}   # End-of-match screen
```

On **Debug** builds the UI is read straight from `ui_src/`, and a file watcher hot-reloads edits without restarting: a `.css` change re-applies styles in place, and an `.html`/`.js` change reloads the page and returns to the one matching the current game state. **Release** builds load the copy mirrored into `resource/ui/`. The UI can also be developed entirely in a browser through `dev.html`, which stands in for the C++ bridge; see `ui_src/dev/README.md`.

## Tests

`Game/tests/` holds standalone test programs for the engine-independent logic: map I/O, decals, particles, raycasting, recoil math, the rendered-view/recoil-pool sync contract, the dynamic crosshair gap, the audio catalog / snapshot-diff event derivation, and the connect/join session handshake. They are **not** part of `TriggerOn.vcxproj`. Each defines its own `main` and compiles directly with `cl` from a VS developer prompt, e.g.

```
cl /nologo /std:c++17 /EHsc /W4 /DPARTICLE_TEST_BUILD /I . /I Graphics Game\tests\test_particle.cpp Graphics\particle.cpp /Fe:_test_particle.exe
_test_particle.exe
```

The exact command line for each test is in the comment at the top of its file.

`test_session_join` is not engine-independent: it drives the real
`ENetClientNetwork` against a running `game_server` and checks the half of the
protocol the server's own suite cannot. Launching the process joins nothing,
`BeginJoinSession` completes only once the server has answered with a snapshot,
the undrained snapshot backlog stays bounded, and leaving gives the slot back.
Start a server first and point the test at it:

```
game_server --port=7905 --map=yard.map
_test_session_join.exe --host <server> --port 7905
```

## Project Structure

```
Audio/          miniaudio backend, sound catalog, snapshot-diff event derivation
Core/           Window, Direct3D init, input, config, timing
Game/           Game loop, player logic, collision, state machine, scenes, map, impact FX, UI/mouse policies
Game/tests/     Standalone unit tests (see Tests)
Graphics/       Shaders, models (ASSIMP), sprites, textures, camera, lighting, particles, decals, reticle
Network/        INetwork interface, ENet client, mock server, remote players, shared recoil math
UI/             Ultralight integration: manager, D3D11 compositor, JS bridge, input queue, filesystem, hot reload
Shaders/        HLSL source files (3D + UI compositing)
ui_src/         HTML/CSS/JS UI single-page app (see In-Game UI)
tools/          Offline helpers: .map converter, FBX animation dump, audio conversion script
ThirdParty/     ENet, ASSIMP, miniaudio, toml++, Ultralight
```

## Credits

Third-party assets and libraries used in this project:

- **Low Poly Shooter Pack** (Unity Asset Store): character/weapon models and the audio set under `resource/audio/`
- **Saira** / **Share Tech Mono** (Google Fonts, SIL OFL 1.1): UI typefaces under `ui_src/fonts/`
- **miniaudio**: audio playback backend (public domain / MIT-0)
- **ENet**: reliable UDP networking
- **Assimp**: model import
- **toml++**: configuration parsing
- **Ultralight**: HTML/CSS UI rendering
- **DirectXTK `WICTextureLoader11`** (Microsoft, MIT): WIC image loading into D3D11 textures (`Graphics/`)
