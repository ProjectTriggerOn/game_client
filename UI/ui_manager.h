#pragma once

struct ID3D11Device;
struct ID3D11DeviceContext;

namespace UI {

// How the UI layer absorbs input. Derived each frame by UIPolicy_Apply
// (ui_policy.h). Do not set it anywhere else.
enum class InteractiveLevel {
    Display,      // draw only, no input (HUD during PLAY)
    Interactive,  // consumes input normally (full-screen pages like TITLE)
    Modal,        // consumes input AND requires gameplay input freeze (PAUSE/SETTINGS)
};

// dpiScale is dpi/96. The UI device scale is clamp(dpiScale, 1.0, width/1280),
// recomputed on Resize, so the CSS viewport never drops below ~1280 (the pages
// are authored for ~1920).
void Initialize(ID3D11Device* dev, ID3D11DeviceContext* ctx, int backBufW, int backBufH,
                float dpiScale = 1.0f);
void Finalize();
void Render();

// Main thread only, outside any JS callback.
void Resize(int w, int h);

// Once per frame, after KeyLogger/MSLogger update: drains UI_InputQueue into the
// View according to the current InteractiveLevel.
void ProcessInput();

void SetInteractiveLevel(InteractiveLevel level);  // owner: UIPolicy_Apply only
InteractiveLevel GetInteractiveLevel();
bool IsModalActive();   // == Modal. Read by MousePolicy_Apply to free the cursor.

// HUD pushes are stored when called and flushed at the top of UI::Render, the
// one safe JS-call point per frame. Kill-feed events are queued, not
// dirty-flagged, so several kills in one frame all surface.
void PushHealth(int current, int maxHp);
void PushAmmo(int current, int reserve);

// Rising-edge pulse that starts the damage vignette; CSS owns the fade-out.
void PushDamageFlash();

void PushScores(int red, int blue);
void PushMatchTimer(float secondsRemaining);
void PushMatchPhase(int matchState, float seconds);
// Why the server refused or dropped us (a DisconnectReason:: value; 0 clears
// the banner): version mismatch, server full, server shut down.
void PushConnectionError(int reason);
void PushKillFeed(int killerId, int victimId, int killerTeam, int victimTeam);
void PushScoreboard(const char* json);
void PushScoreboardVisible(bool visible);
void PushMatchResult(const char* json);

// Display-settings revert countdown: secondsLeft > 0 shows/updates the "keep
// these settings?" dialog; 0 hides it.
void PushDisplayRevertTick(int secondsLeft);

// PushEditorLayout takes CLIENT pixels; ui_manager converts to CSS px with the
// live device scale (the page must never divide itself) and re-pushes on
// Resize and hot reload.
void PushEditorLayout(int topHClientPx, int rightWClientPx);
void PushEditorSelection(const char* json);
void PushEditorStatus(const char* json);

// Page switch helper: calls Router.show('<name>'). UIPolicy_Apply drives this
// for state-derived pages; the ui_test sandbox uses it directly for preview.
void ShowPage(const char* name);

// ShowPage deferred to the start of the next UI::Render, so it is safe to call
// from inside a JS callback (no re-entrant script evaluation).
void ShowPageDeferred(const char* name);

// Toggle the #curtain loading overlay. MUST be called from the main loop, never
// from a JS callback (it evaluates script synchronously).
void SetCurtain(bool visible);

#if defined(_DEBUG)
// Main loop only, never from a JS callback.
void SetFloodPanelVisible(bool visible);
#endif

// Hot reload, called by UI::HotReload::Poll on the main thread. These live here
// so the hot-reload module stays free of Ultralight headers.

// Full reload; router.js re-boots onto game.getBootPage(), not always 'title'.
void ReloadView();

// Stylesheet-only refresh. `relPath` is forward-slashed, relative to ui_src
// (e.g. "pages/game/hud.css").
void ReloadStyles(const char* relPath);

}  // namespace UI
