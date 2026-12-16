#ifndef FRAME_CAPTURE_H
#define FRAME_CAPTURE_H

#include <Windows.h>

#include "frame_capture_args.h"

// Deterministic frame capture ("--capture <path>", plus the F11 hotkey).
//
// While --capture is active, native keyboard and mouse input is ignored
// (WndProc drops input messages; Keyboard/Mouse/KeyLogger/MSLogger report
// neutral state), main.cpp skips UI::ProcessInput and InputProducer updates,
// and ui_bridge's getVersion() returns "capture", so input movement and
// timestamps cannot change the picture between runs. Window lifecycle and
// resize messages still work, the cursor stays unlocked and visible, and the
// mock simulation keeps running. At --capture-frame the back buffer is saved as
// a PNG with the D3D debug-layer messages in "<path>.d3d.txt"; failures go to
// stderr/OutputDebugString and the process exits non-zero instead of showing a
// MessageBox. The renderer is not touched.

// Probes the D3D debug-layer message queue. Call once after
// Direct3D_Initialize and before the first frame.
void FrameCapture_Initialize(HWND hWnd, const FrameCaptureOptions& options);

// True while --capture is active.
bool FrameCapture_IsActive();

// The options this process was started with (valid after Initialize).
const FrameCaptureOptions& FrameCapture_GetOptions();

// Call before Scene_Update. Performs the --resize-at resize on its frame, so
// cameras and UI already see the new size.
void FrameCapture_OnFrameStart(unsigned long frameIndex);

// Call immediately before Direct3D_Present(). Handles F11 and the
// --capture-frame deadline. Returns true when the main loop should quit.
bool FrameCapture_OnBeforePresent(unsigned long frameIndex);

// Save the back buffer to a PNG, creating missing parent directories. Returns
// false on any failure. The GetBuffer(0) reference is released before return,
// so it never blocks ResizeBuffers.
bool FrameCapture_SaveBackBufferPng(const wchar_t* path);

// True after a capture-time failure; main.cpp turns this into a non-zero exit.
bool FrameCapture_HasError();

// True only when this run reached --capture-frame and wrote both the PNG and
// the D3D log. An interrupted run returns false so stale files don't count.
bool FrameCapture_CaptureComplete();

#endif // FRAME_CAPTURE_H
