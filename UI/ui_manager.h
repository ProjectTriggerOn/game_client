#pragma once

struct ID3D11Device;
struct ID3D11DeviceContext;

namespace UI {

// How the UI layer absorbs input. One global value;
// OnGameStateChanged should drive this.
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

void SetInteractiveLevel(InteractiveLevel level);
InteractiveLevel GetInteractiveLevel();
bool IsModalActive();   // == Modal. Game_Update uses this to freeze gameplay input

// Verification helper: calls EvaluateScript("Router.show('<name>')").
// Temporary until the JS Bridge exists.
void ShowPage(const char* name);

// ShowPage deferred to the start of the next UI::Render, so it is safe to call
// from inside a JS callback (no re-entrant script evaluation).
void ShowPageDeferred(const char* name);

}  // namespace UI
