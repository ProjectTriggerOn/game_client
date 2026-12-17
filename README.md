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
- **HTML/CSS/JS UI via Ultralight**: title menu, in-game HUD, and pause/settings overlays run as a single-page app composited over the 3D scene. Settings apply live to engine state (e.g. mouse sensitivity); SAVE (or KEEP after APPLY for display changes) writes them to a machine-written `user_settings.toml` that persists across runs. Debug builds hot-reload edits to `ui_src/` without restarting the game.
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
- **PowerShell**: PowerShell 7 (`pwsh`) for the fetch scripts; Windows PowerShell 5.1 also works (`powershell -File tools\...`)
- **7-Zip or Windows 11 / Server 2022**: `tools/fetch_ultralight.ps1` extracts the SDK archive with 7-Zip when available, otherwise with the built-in `tar.exe`
- **Python 3.10+ with Pillow**: the asset-pack tools and their tests
- **Ultralight SDK 1.4.0** (win-x64), fetched into `ThirdParty/ultralight/` by `tools\fetch_ultralight.ps1`; the four runtime DLLs (`Ultralight.dll`, `UltralightCore.dll`, `WebCore.dll`, `AppCore.dll`) live in `ThirdParty/ultralight/bin/` and the post-build step copies them next to the executable. Get the SDK with the script or from <https://ultralig.ht/>.

## Build

**From Visual Studio:**

Open `TriggerOn.sln`, select **Release | x64**, and build the solution.

**From command line:**

Run this from a Visual Studio Developer PowerShell (or the x64 Native Tools Command Prompt) so `msbuild` is on PATH:

```
msbuild TriggerOn.sln /p:Configuration=Release /p:Platform=x64
```

**Before the first build**, run the fetch script once from the repository root:

```
pwsh tools\fetch_ultralight.ps1
```

The script downloads the official 1.4.0 SDK, verifies its checksum, and installs it into `ThirdParty/ultralight/`. Using the SDK accepts the Ultralight Free License Agreement (`ThirdParty/ultralight/license/LICENSE.txt`). A checkout older than the script can use it from a newer one with `-Client <path>`, or copy the script into its own tree.

The post-build step:

- compiles the HLSL shaders to `.cso` (including the UI compositing shaders `ui_vs`/`ui_ps`) and copies them to `resource/shader/`,
- copies the Ultralight DLLs and `assimp-vc143-mt.dll` next to the executable (`$(TargetDir)`) so the build tree is runnable (the shipped zip puts them in `bin/` instead),
- on **Release**, mirrors `ui_src/` into `resource/ui/` (excluding the browser-only `dev.html` and `dev/` and the Debug-only flood load/stress test panel `flood.js`/`flood.css`) and `ThirdParty/ultralight/resources/` into `resource/ultralight/resources/` so both ship with the build. On **Debug** both are read in place from the source tree, which enables hot reload.

## Assets

The licensed models, textures and audio (Low Poly Shooter Pack and a few files from other sources) are not in this repository. Without them the game still builds and runs on the fallback stand-ins: missing models draw as boxes of their real size, the first-person arms and weapon are hidden, the sky is plain and there is no sound. The stand-ins live in `resource/fallback/`, made by `tools/gen_fallback_assets.py` and `tools/fallback_bounds.cpp`, and each missing file is logged once to `logs/<timestamp>/asset.log` when logging is enabled.

To play with the licensed assets, extract the cooked pack from the release zip (`TriggerOn-<tag>.zip`):

```
pwsh tools\fetch_assets.ps1
```

The script downloads the release zip of this repository from GitHub: with the default `-Tag latest` it reads the latest release, and if that returns 404 it falls back to the newest non-draft release (prereleases included) and prints the chosen tag. It extracts only `resource/game.pak` into `resource/game.pak` and checks that the pack has a manifest for the checkout's `assets.lock`. It also updates `x64\Release\resource\game.pak` and `x64\Debug\resource\game.pak` when those directories already exist, so an existing build picks it up without a rebuild. The release publishes no standalone `game.pak` asset. One released pack serves every client commit that has `Core/asset_files.cpp`.

Options: `-Client <path>` selects the checkout (default: the checkout that contains the script); `-Tag <tag>` selects a release tag instead of the default `latest`; `-Repository <owner/name>` overrides the GitHub repository (default `ProjectTriggerOn/game_client`); `-Source <pak>` copies a local pack file; `-Zip <zip>` extracts the pack from a local release zip. `-Source` and `-Zip` are mutually exclusive and skip the download. A checkout older than the script can use it from a newer one with `-Client <path>`, or copy the script into its own tree.

With access to the private `game_assets` repository, clone it next to this one and run, from the client checkout:

```
pwsh ..\game_assets\link.ps1
```

`assets.lock` names the `game_assets` commit each client commit was built against, so run the script again after switching commits. This places the loose original files in `resource\` for development and cooking. The script changes `.git/info/exclude` only to add or refresh its own tagged block (leaving the file untouched otherwise), preserves UTF-8 without BOM and the file's existing line endings, and does not delete files tracked by the client; it reports them instead. The release workflow builds the cooked pack from the same repository using a read-only deploy key stored as the `ASSETS_DEPLOY_KEY` secret.

Some licensed files must not be published in their original form. `tools/pak_override.txt` maps repo-relative asset paths to replacement files tracked in this repository, one `<asset path> = <replacement file>` per line (`#` comments allowed). `build_pak.py` reads it by default (`--override-file` overrides it) and stores each replacement, cooked like a real asset, under the asset path in every manifest that has it. `test_asset_files.py --verify` checks that the entry equals the cooked replacement and that the original blob is not in the pack. Currently the generated neutral-grid `resource/fallback/cube_tex.png` replaces `resource/texture/cube_tex.png`.

### Local asset packs

On Windows with Python 3.10+ and a local copy of the private repository, run the following from the client root before building.

~~~powershell
python tools/build_pak.py --assets ../game_assets --output resource/game.pak
~~~

Add `--since <client-commit>` to include the distinct asset versions used by that commit and its descendants across local refs. The tool reads committed files directly from Git. A pack without `--cook` contains compressed source assets; keep it private and use it for local testing only.

MSBuild embeds the revision from `assets.lock` in the executable. Rebuild after switching revisions. At startup the client selects that revision from the pack and checks its index and data hashes. A corrupt or incompatible pack stops startup. Remove the pack and rebuild to use loose files and placeholders. Existing clients without the pack reader still need loose files.

From an x64 Visual Studio developer prompt, run `python tools/test_build_pak.py` and `python tools/test_asset_files.py`. To check a real pack against the private repository, add `--verify resource/game.pak` and the same `--assets` and `--since` options to the second command.

For a cooked pack, use an x64 Visual Studio developer prompt with Pillow installed. Append the same history options as for the source pack if needed.

~~~powershell
python tools/build_pak.py --assets ../game_assets --output resource/game.pak --cook
python tools/test_asset_files.py --assets ../game_assets --verify resource/game.pak
~~~

The builder converts each unique source before packing. The client selects the same paths in either format. Cooked packs require a reader that supports TRIGPAK2. This is the format the release workflow builds and publishes, so it holds only runtime data: no original FBX, PNG or WAV files and no exporter metadata.

For unattended tests, set the environment variable `TRIGGERON_NO_MOUSE=1` on the test process before startup to disable mouse input and cursor capture. This setting does not hide the window or disable keyboard input.

## Configuration

Edit `config/config.toml` (the `config/` folder beside the executable). That file documents every key; the excerpt below only lists them. Settings changed in-game apply live to engine state as you change them, but they are written to `config/user_settings.toml` only when you press SAVE; for display mode, resolution and monitor changes, KEEP after APPLY also writes the file (including any other live settings changed since the last save). `user_settings.toml` is a machine-written overlay that takes precedence over `config.toml` and is not meant to be edited by hand.

```toml
[network]
mode        = "mock"      # "mock" | "local" | "remote"
map         = "yard"      # resource/maps/<name>; must match the server's --map
server_port = 7777
local_host  = "127.0.0.1"
remote_host = "127.0.0.1"

[client]
# Legacy window size; [display].width/height take precedence when > 0.
window_width  = 1920
window_height = 1080

[input]
# Mouse look. Applies live.
sensitivity = 0.002    # radians per mouse count
invert_y    = true     # invert vertical mouse look

[display]
# mode/width/height/monitor_index apply through the settings page APPLY button
# and revert automatically after 15s if not confirmed (a black-screen mode
# restores itself). KEEP confirms and persists them. vsync/max_fps apply live.
mode          = "windowed"   # "windowed" | "borderless" | "exclusive"
width         = 1920         # 0 = native/auto
height        = 1080
aspect_ratio  = "all"        # UI filter only: "all" | "16:9" | "16:10" | "21:9" | "4:3"
monitor_index = 0            # DXGI output index (0 = primary)
vsync         = true
max_fps       = 0            # frame cap; 0 = uncapped

[graphics]
exposure_bias = 0.0          # EV; 0 = calibrated default, +1 doubles exposure

[weapon]
reticle_scale = 2.5          # red-dot size multiplier on the authored quad (live)

[log]
enabled = false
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

`graphics.exposure_bias` is an exposure offset in EV applied before ACES tone
mapping in the tone-map pass. The code accepts any float value (it is not
clamped) and defaults to `0.0`, where the calibrated base exposure of 3.2
matches the pre-HDR build. Each +1 EV doubles the exposure and -1 EV halves it
(`exposure = 3.2 * 2^bias`); positive values brighten, negative values darken.
It is read at startup from `config.toml` / `user_settings.toml`, has no setting
in the settings UI, and is ignored under `--tonemap passthrough`.

Camera FOV is fixed and has no configuration key. The first-person camera uses
a 45° vertical FOV (`XM_PIDIV4` radians), applied to the projection matrix in
`Game/player_cam_fps.cpp`; `display.fov` is disabled because the first-person
viewmodel has no FOV compensation. The debug orbit camera
(`Game/player_cam_tps.cpp`) uses 1.0 radian vertical and the level editor camera
(`Game/editor_camera.cpp`) uses 60° vertical. Horizontal FOV follows the window
aspect ratio.

### Network Modes

| Mode | Description | Server required |
|------|-------------|-----------------|
| `mock` | In-process mock server; the game is fully playable offline | No |
| `local` | ENet UDP to `local_host` | Yes (local) |
| `remote` | ENet UDP to `remote_host` | Yes (remote) |

In `local` / `remote` the ENet host comes up at launch but **does not connect**.
The client joins the server's match room only on PLAY from the title or NEXT
MATCH from the result screen, and leaving the game gives the slot back. The
server counts joined players, not connected peers, so a client sitting on the
title menu neither occupies a slot nor counts toward a match's minimum players.
Joining is a short handshake (connect, verify the map's collision checksum
against the server's `MAP_INFO`, `JOIN_REQUEST`, wait for the server's first
snapshot). The loading screen stays up until the handshake settles, so when the
join succeeds the first frame of gameplay has an authoritative world to draw. If
the handshake doesn't complete within 5 s it is abandoned: the client is left
disconnected and the loading screen lifts into the game scene with no server
session. Return to the title from the pause menu and press PLAY to try again.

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
| `Enter` | Title: activate the focused menu item, or PLAY when none is focused |
| `Esc` | Paused: resume · Settings: back (from the title menu or the pause menu) |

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
input, and save the back buffer as a PNG. Renderer changes are compared
against baseline images using this mode:

```
x64\Debug\TriggerOn.exe --scene title --capture captures/title.png
```

| Argument | Meaning |
|----------|---------|
| `--scene game\|title\|editor` | Boot this scene instead of `[debug].start_scene`. `editor` is Debug-only. |
| `--capture <path>` | Capture mode: at `--capture-frame`, save the back buffer to `<path>` plus the D3D debug-layer WARNING/ERROR/CORRUPTION messages to `<path>.d3d.txt`, then exit. |
| `--capture-frame <N>` | Frame to capture (default 300, about 5 s at 60 fps). |
| `--resize-at <N> <W>x<H>` | On frame N, resize the client area to W×H through the normal `WM_SIZE` path (used to check non-16:9 sizes). The run fails if the window or swap chain does not end up at that size. |
| `--tonemap passthrough` | Bypass exposure, ACES tone mapping and sRGB encoding; write the saturated linear scene values straight to the back buffer (pipeline verification). |
| `--capture-test-warning` | Debug builds only: queue a known WARNING so the `.d3d.txt` log path can be self-tested. |

Capture mode ignores native keyboard and mouse input and suppresses UI and
player input, so keys, mouse buttons, wheel, relative deltas and mouse movement
cannot change the scene or add a hover state between runs, and the title page's
version stamp is fixed to `capture`. Window lifecycle and resize messages still
work, the mock simulation keeps running, and the cursor is never locked or
hidden. Quoted paths work and missing parent folders are created automatically.
A malformed command line is fatal: if it included `--capture` it reports to
stderr and exits 1 without a dialog; otherwise it shows an error MessageBox and
exits 1. In capture mode a failed PNG write, an incomplete D3D log
(unopenable/locked file, messages hidden by the retrieval filter or discarded
by the queue limit, read/write/close errors), a failed `--resize-at`, or a run
interrupted before both files were written reports to stderr and exits non-zero
without a MessageBox. Outside capture mode, **F11** saves
`captures/f11_<yyyymmdd_hhmmss>.png` (with a `_1`, `_2`, ... suffix if that name
already exists); an F11 save failure is reported to stderr and debug output but
does not stop the game.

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
Regions are 0 to 1 fractions of the image.

## Runtime Files

Unzipped artifact layout:

```
TriggerOn.exe
LICENSE                    # MIT licence for this project's code
THIRD_PARTY_NOTICES.md     # Third-party licence texts and notices
licenses/
└── ultralight/            # Ultralight licence files: LICENSE.txt, EULA.txt, NOTICES.md, NOTICES.txt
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
├── fallback/              # Stand-ins for missing licensed art (see Assets)
├── game.pak               # Cooked licensed models, textures and audio (see Assets)
├── maps/                  # Map data (default.map, yard.map)
├── model/                 # Public models tracked by this repository
├── shader/                # Compiled shaders (.cso, generated by build)
├── texture/               # Public textures tracked by this repository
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
├── flood.js               # Debug-only flood load/stress test panel (creates its own DOM)
├── flood.css
├── dev/
│   ├── README.md          # Browser-based UI development workflow
│   ├── README_CN.md
│   ├── README_JP.md
│   └── mock_bridge.js     # Mock window.game.* API, loaded only by dev.html
├── fonts/                 # Saira, Share Tech Mono
└── pages/
    ├── title.{html,css,js}
    ├── settings.{html,css,js}
    ├── editor.{html,css,js}   # Level editor overlay (Debug builds)
    └── game/
        ├── hud.{html,css,js}
        ├── pause.{html,css,js}
        └── result.{html,css,js}   # End-of-match screen
```

On **Debug** builds the UI is read straight from `ui_src/`, and a file watcher hot-reloads edits without restarting: a `.css` change re-applies styles in place, and an `.html`/`.js` change reloads the page and returns to the one matching the current game state. **Release** builds load the copy mirrored into `resource/ui/`, which leaves out the browser-only `dev.html`/`dev/` files and the Debug-only `flood.js`/`flood.css`. The UI can also be developed entirely in a browser through `dev.html`, which stands in for the C++ bridge; see `ui_src/dev/README.md`.

## Tests

`Game/tests/` holds standalone test programs for the engine-independent logic.
They are **not** part of `TriggerOn.vcxproj`; each defines its own `main` and
compiles directly with `cl` from a VS developer prompt (or through
`tools\cl_test.cmd`, which locates Visual Studio, enters the x64 developer
environment and forwards its arguments to `cl`). The tests are:

| Test | Covers |
|------|--------|
| `test_audio_catalog.cpp` | audio catalog tables and ids |
| `test_audio_events.cpp` | snapshot-diff audio event derivation |
| `test_color_math.cpp` | sRGB / ACES constants shared by C++ and HLSL |
| `test_crosshair_gap.cpp` | dynamic crosshair inner gap |
| `test_decal.cpp` | decal ring buffer and transforms |
| `test_editor_input.cpp` | editor input routing and dock hit tests |
| `test_editor_map.cpp` | editor map round-trip |
| `test_editor_pick.cpp` | editor ray picking |
| `test_frame_capture_args.cpp` | frame-capture argument parser and row conversion |
| `test_map_io.cpp` | `.map` I/O round-trip |
| `test_mouse_disabled.cpp` | `TRIGGERON_NO_MOUSE` handling |
| `test_particle.cpp` | particle simulation and directional emission |
| `test_raycast.cpp` | ray-AABB intersection |
| `test_recoil_math.cpp` | recoil prediction math |
| `test_recoil_view_sync.cpp` | rendered-view / recoil-pool sync contract |
| `test_yard_map.cpp` | invariants of the generated `resource/maps/yard.map` |
| `test_asset_files.cpp` | asset-pack reader (built and run by `tools/test_asset_files.py`) |
| `test_session_join.cpp` | connect/join handshake against a real `game_server` (below) |

For example, from the repository root:

```
cmd /c "tools\cl_test.cmd Game\tests\test_color_math.cpp /Fe:_test_color_math.exe"
_test_color_math.exe
```

The exact command line (extra sources, `/I` paths and defines) for each test is
in the comment at the top of its file. `test_audio_catalog` expects every WAV file that `config/audio_catalog.toml` names to exist in `resource/audio/`, so it fails on a checkout without the licensed assets (see [Assets](#assets)). `test_map_io.cpp` and
`test_recoil_math.cpp` need no engine sources; `test_particle.cpp` and
`test_decal.cpp` use their `*_TEST_BUILD` define to stay D3D-free;
`test_mouse_disabled.cpp` stubs the Win32 entry points.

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

The asset-pipeline Python tests are `tools/test_build_pak.py`,
`tools/test_asset_files.py`, `tools/test_cook_audio.py` and
`tools/test_cook_texture.py`. Run them from an x64 Visual Studio developer
prompt with Python 3.10+ and Pillow (the tests that compile a small C++ harness
also need `cl`). The standalone C++ harnesses `tools/test_cook_model.cpp` and
`tools/test_model_parity.cpp` (the latter is built and run by
`tools/test_asset_files.py`) have their command lines at the top of each file.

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
tools/          Fetch scripts, asset-pack and cooking tools, texture/map/FBX generators and probes, converters, and tests
ThirdParty/     ENet, ASSIMP, miniaudio, toml++, Ultralight
```

## Credits

Third-party assets and libraries used in this project:

- **Low Poly Shooter Pack** (Unity Asset Store): character/weapon models, environment props and the audio set (kept out of this repository, see Assets). The pak also holds a sky model and two textures supplied as course material, and one texture is replaced by a generated stand-in.
- **Saira** / **Share Tech Mono** (Google Fonts, SIL OFL 1.1): UI typefaces under `ui_src/fonts/`
- **miniaudio**: audio playback backend (public domain / MIT-0)
- **ENet**: reliable UDP networking
- **Assimp**: model import
- **toml++**: configuration parsing
- **Ultralight**: HTML/CSS UI rendering
- **DirectXTK** (Microsoft, MIT): `WICTextureLoader11` image loading into D3D11 textures (`Graphics/`) and the keyboard/mouse modules adapted in `Core/`
- **DirectXMath** (Microsoft, MIT): header-only SIMD math from the Windows SDK, compiled into the executable

Third-party licence texts are in `THIRD_PARTY_NOTICES.md`; the Ultralight licence files (`LICENSE.txt`, `EULA.txt`, `NOTICES.md`, and `NOTICES.txt`, a copy of `NOTICES.md` provided for Ultralight licence section 4.4) ship in `licenses/ultralight/` of each release.

## License

This project's own code is licensed under the MIT License; see `LICENSE`. Third-party components and the licensed assets in the release pack keep their own licences; see `THIRD_PARTY_NOTICES.md`.
