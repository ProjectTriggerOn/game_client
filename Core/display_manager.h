#pragma once
// Window display state: mode, resolution, monitor, and the DXGI enumeration
// behind the settings page. The JS bridge only stages requests; Update() does
// the window and swap-chain work, because touching the window inside a JS
// callback pumps messages and re-enters WndProc mid-script.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string>

namespace Display {

enum class Mode { Windowed, Borderless, Exclusive };

// Call after Direct3D and UI are up. The persisted mode is applied without a
// revert countdown.
void Initialize(HWND hWnd);

// Must run before Direct3D_Finalize.
void Finalize();

// Once per frame, before Direct3D_Clear so a resize lands before the draw.
void Update(double dt);

// Cached monitors, modes and current settings as JSON. Safe from a JS callback:
// it never touches the swap chain.
std::string GetInfoJson();

// Called from JS callbacks; these only stage the request.
void RequestApply(Mode m, int width, int height, int monitorIdx);
void RequestConfirm();
void RequestRevert();

// The one resize path for swap chain, UI and mouse clip. Ignores zero and
// unchanged sizes.
void OnWindowResize(int w, int h);

// Publish the swap chain's actual size to the HDR renderer and the UI. Called
// after OnWindowResize succeeds and after the main loop reacquires a lost view.
void PublishBackBufferSize();
// Exclusive-fullscreen alt-tab; handled on the next Update.
void OnActivateApp(bool active);

bool IsInitialized();

}  // namespace Display
