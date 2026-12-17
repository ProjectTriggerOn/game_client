<p align="center">
  English | <a href="./README_JP.md">日本語</a> | <a href="./README_CN.md">中文</a>
</p>

# Browser UI Development

`ui_src/` is a plain single-page app with no build step and no framework, so the
whole in-game UI can be developed in a browser without building the game or
running a server. `dev.html` is the browser entry point. It loads a stand-in for
the C++ bridge before anything else, so pages that call `game.*` behave as they
do in the game.

## The three files that differ

| File | Role | Loaded by |
|------|------|-----------|
| `index.html` | production entry point | Ultralight, inside the game |
| `dev.html` | browser entry point; adds the mock bridge and dev overlay | a browser |
| `dev/mock_bridge.js` | stands in for `window.game.*`; also draws the overlay and binds its shortcuts | `dev.html` only |

Everything else is shared: `router.js`, `shared.css`, `flood.js`, and every page
under `pages/`.

## Running it

**VS Code Live Server (recommended)**

1. Install the *Live Server* extension (Ritwick Dey).
2. Right-click `ui_src/dev.html` and choose **Open with Live Server**.
3. The browser opens `http://127.0.0.1:5500/.../dev.html` and reloads on every
   `.html` / `.css` / `.js` edit.

**Or any static server**

```bash
cd game_client/ui_src
python -m http.server 8000
# http://127.0.0.1:8000/dev.html
```

### Do not open `dev.html` from the file system

Under `file://`, `fetch('pages/…')` is blocked by CORS, so every page load in
`router.js` fails and the screen stays blank. Serve it over HTTP.

## Keep `dev.html`'s page divs in sync with `index.html`

At startup `router.js` fetches the markup for each page in its `PAGES` map and
assigns it into `#page-<name>`. If a name in `PAGES` has no matching div,
`el(name).innerHTML` throws on `null`, the `Promise.all` rejects, `init()`'s
`catch` swallows it, and `Router.show()` never runs. Every page keeps its
`hidden` class and the harness comes up **blank**, with only
`[Router] init failed: TypeError` in the console. **When you add a page, add its
div to both files.**

## What the mock covers

`dev/mock_bridge.js` implements these `game.*` functions:

- **Navigation**: `setState`, `startLocalGame`, `returnToTitle`, `nextMatch`,
  `quit`, `getBootPage`
- **Config**: `getConfig`, `setConfig`, `saveConfig`, persisted to
  `localStorage` so it survives a reload
- **Display settings**: `getDisplayInfo` (with a fake monitor list),
  `applyDisplaySettings`, `confirmDisplaySettings`, `revertDisplaySettings`,
  including the 15-second auto-revert countdown
- **Misc**: `getPlayerList`, `getVersion`, `log`

## What it does not cover

| Not mocked | What you see in the browser |
|------------|-----------------------------|
| `resume`, `openSettings`, `backToPause` | the pause menu's RESUME and SETTINGS buttons do nothing. Page JS calls them as `window.game?.resume?.()`, so there is no error |
| `uiClick` | no UI click sound (there is no audio engine here) |
| `setFloodDebug`, `getFloodStats` | the flood panel is static markup to style; `flood.js` checks that each bridge call exists before using it |

Calls from C++ into JS are not mocked either. In the game, C++ calls
`window.onHealthChanged`, `onAmmoChanged`, `onScoresChanged`, `onKillFeed`,
`onMatchTimerChanged`, `onMatchPhaseChanged`, `onScoreboardVisible`,
`onScoreboardData` and `onMatchResult` as the match runs. None of them fire here
except `onDisplayRevertTick`, which the mock drives from its revert countdown, so
the HUD and the result screen show their static markup. To check a state, call
them from the console:

```js
onHealthChanged(35)
onMatchPhaseChanged(1, 4.2)      // COUNTDOWN with 4.2s left
```

## Dev overlay

The top-right corner shows the current page name and a button per page. `F1`
shows the HUD and `F2` the title. These keys belong to the overlay and exist only
here (in the game, F1 toggles the collision debug view).

## Where the browser differs from the game

| | Browser | Game |
|---|---|---|
| Fonts | whatever the system has | FreeType + the TTFs under `ui_src/fonts/` |
| Text rendering | the browser's engine | WebKit + FreeType |
| JS engine | V8 / SpiderMonkey | JavaScriptCore (Ultralight's own) |
| DPI | handled by the browser | physical pixels; the device scale is set by `UI::Initialize` |
| `console.log` | DevTools | forwarded by `UIViewListener::OnAddConsoleMessage` in `ui_manager.cpp` to `OutputDebugString` with a `[UI:console]` prefix, so it shows in the VS Output window; the engine's own log is `logs/ultralight.log` |

Rendering will not match exactly. The browser is good for layout, colour,
spacing and animation timing, which is most of the work, and none of that needs
a game build to check. Do the final check in the game.

## Do not build on these

- **WebGL**: Ultralight does not provide it.
- **`requestAnimationFrame`**: the game calls `Renderer::RefreshDisplay()` once
  per frame from `UI::Render`; a browser schedules it independently.
- **`visualViewport`**: behaves differently; avoid depending on it.
- **Real network I/O**: `fetch` and WebSocket have no backend in the game.

Confirm anything beyond plain DOM and CSS in the game before a page depends on
it.
