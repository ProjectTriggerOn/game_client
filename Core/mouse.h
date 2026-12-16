//--------------------------------------------------------------------------------------
// File: mouse.h
//
// Mouse module
//
//--------------------------------------------------------------------------------------
// 2020/02/11
//    Adapted from DirectXTK and reshaped into a C-style API
//
// Licensed under the MIT License.
//
// http://go.microsoft.com/fwlink/?LinkId=248929
// http://go.microsoft.com/fwlink/?LinkID=615561
//--------------------------------------------------------------------------------------
#ifndef MOUSE_H
#define MOUSE_H
#pragma once


#include <windows.h>
#include <memory>


typedef enum Mouse_PositionMode_tag
{
    MOUSE_POSITION_MODE_ABSOLUTE,
    MOUSE_POSITION_MODE_RELATIVE, // x/y are deltas
} Mouse_PositionMode;


typedef struct MouseState_tag
{
    bool leftButton;
    bool middleButton;
    bool rightButton;
    bool xButton1;
    bool xButton2;
    int x;
    int y;
    int scrollWheelValue;
    Mouse_PositionMode positionMode;
} Mouse_State;


// Setting TRIGGERON_NO_MOUSE=1 (read once by Mouse_Initialize) disables all
// OS-side mouse interaction for test runs: confinement, capture, show/hide,
// repositioning, RawInput registration/tracking, relative mode and focus
// recapture. API calls stay safe before initialization and after shutdown.
void Mouse_Initialize(HWND window);

void Mouse_Finalize(void);

void Mouse_GetState(Mouse_State* pState);

void Mouse_ResetScrollWheelValue(void);

// Absolute by default. The switch happens on the next mouse message.
void Mouse_SetMode(Mouse_PositionMode mode);

Mouse_PositionMode Mouse_GetMode(void);

bool Mouse_IsConnected(void);

bool Mouse_IsVisible(void);

void Mouse_SetVisible(bool visible);

void Mouse_ProcessMessage(UINT message, WPARAM wParam, LPARAM lParam);

// Re-clips the cursor to the client area. Only acts in relative mode with focus.
void Mouse_RefreshClipRect(void);


// Usage
//
// Once the target window exists, call the initialize function with its handle
//
// Mouse_Initialize(hwnd);
//
// Call the mouse hook from the window procedure
//
// LResult CALLBACK WndProc(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam)
// {
//     switch (message)
//     {
//     case WM_ACTIVATEAPP:
//     case WM_INPUT:
//     case WM_MOUSEMOVE:
//     case WM_LBUTTONDOWN:
//     case WM_LBUTTONUP:
//     case WM_RBUTTONDOWN:
//     case WM_RBUTTONUP:
//     case WM_MBUTTONDOWN:
//     case WM_MBUTTONUP:
//     case WM_MOUSEWHEEL:
//     case WM_XBUTTONDOWN:
//     case WM_XBUTTONUP:
//     case WM_MOUSEHOVER:
//         Mouse_ProcessMessage(message, wParam, lParam);
//         break;
//
//     }
// }
//

#endif
