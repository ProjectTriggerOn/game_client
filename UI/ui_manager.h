#pragma once

struct ID3D11Device;
struct ID3D11DeviceContext;

namespace UI {

// How the UI layer absorbs input. Derived each frame by UIPolicy_Apply
// (ui_policy.h); do not set it anywhere else.
enum class InteractiveLevel {
    Display,      // draw only, no input (HUD during PLAY)
    Interactive,  // consumes input normally (full-screen pages like TITLE)
    Modal,        // consumes input AND requires gameplay input freeze (PAUSE/SETTINGS)
};

void Initialize(ID3D11Device* dev, ID3D11DeviceContext* ctx, int backBufW, int backBufH);
void Finalize();
void Render();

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

// Page switch helper: calls Router.show('<name>'). UIPolicy_Apply drives this
// for state-derived pages; the ui_test sandbox uses it directly for preview.
void ShowPage(const char* name);

// ShowPage deferred to the start of the next UI::Render, so it is safe to call
// from inside a JS callback (no re-entrant script evaluation).
void ShowPageDeferred(const char* name);

}  // namespace UI
