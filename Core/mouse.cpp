//--------------------------------------------------------------------------------------
// File: mouse.cpp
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
#include "mouse.h"

#include <windowsx.h>
#include <assert.h>

#include "frame_capture.h"


#define SAFE_CLOSEHANDLE(h) if(h){CloseHandle(h); h = NULL;}


static Mouse_State        gState = {};
static HWND               gWindow = NULL;
static Mouse_PositionMode gMode = MOUSE_POSITION_MODE_ABSOLUTE;
static HANDLE             gScrollWheelValue = NULL;
static HANDLE             gRelativeRead = NULL;
static HANDLE             gAbsoluteMode = NULL;
static HANDLE             gRelativeMode = NULL;
static int                gLastX = 0;
static int                gLastY = 0;
static int                gRelativeX = INT32_MAX;
static int                gRelativeY = INT32_MAX;
static bool               gInFocus = true;
static bool               gInitialized = false;
static bool               gNoMouse = false;


static void clipToWindow(void);

static bool isNoMouseRequested(void)
{
    char value[8] = {};
    DWORD len = GetEnvironmentVariableA("TRIGGERON_NO_MOUSE", value, (DWORD)sizeof(value));
    return len == 1 && value[0] == '1';
}


void Mouse_Initialize(HWND window)
{
    RtlZeroMemory(&gState, sizeof(gState));

    gNoMouse = isNoMouseRequested();
    assert(window != NULL || gNoMouse);

    if (!gNoMouse) {
        RAWINPUTDEVICE Rid;
        Rid.usUsagePage = 0x01 /* HID_USAGE_PAGE_GENERIC */;
        Rid.usUsage = 0x02     /* HID_USAGE_GENERIC_MOUSE */;
        Rid.dwFlags = RIDEV_INPUTSINK;
        Rid.hwndTarget = window;
        RegisterRawInputDevices(&Rid, 1, sizeof(RAWINPUTDEVICE));
    }

    gWindow = window;
    gMode = MOUSE_POSITION_MODE_ABSOLUTE;

    if (!gNoMouse) {
        if (!gScrollWheelValue) { gScrollWheelValue = CreateEventEx(nullptr, nullptr, CREATE_EVENT_MANUAL_RESET, EVENT_MODIFY_STATE | SYNCHRONIZE); }
        if (!gRelativeRead) { gRelativeRead = CreateEventEx(nullptr, nullptr, CREATE_EVENT_MANUAL_RESET, EVENT_MODIFY_STATE | SYNCHRONIZE); }
        if (!gAbsoluteMode) { gAbsoluteMode = CreateEventEx(nullptr, nullptr, 0, EVENT_MODIFY_STATE | SYNCHRONIZE); }
        if (!gRelativeMode) { gRelativeMode = CreateEventEx(nullptr, nullptr, 0, EVENT_MODIFY_STATE | SYNCHRONIZE); }
    }

    gLastX = 0;
    gLastY = 0;
    gRelativeX = INT32_MAX;
    gRelativeY = INT32_MAX;

    gInFocus = true;
    gInitialized = true;
}

void Mouse_Finalize(void)
{
    SAFE_CLOSEHANDLE(gScrollWheelValue)
    SAFE_CLOSEHANDLE(gRelativeRead)
    SAFE_CLOSEHANDLE(gAbsoluteMode)
    SAFE_CLOSEHANDLE(gRelativeMode)

    gWindow = NULL;
    gMode = MOUSE_POSITION_MODE_ABSOLUTE;
    gInFocus = false;
    gInitialized = false;
    gNoMouse = false;
}

void Mouse_GetState(Mouse_State* pState)
{
    // Capture mode ignores native input: every sample is neutral (absolute mode,
    // no buttons, deltas or wheel).
    if (FrameCapture_IsActive())
    {
        memset(pState, 0, sizeof(*pState));
        pState->positionMode = MOUSE_POSITION_MODE_ABSOLUTE;
        return;
    }

    memcpy(pState, &gState, sizeof(gState));
    pState->positionMode = gMode;

    if (!gInitialized || gNoMouse)
        return;

    DWORD Result = WaitForSingleObjectEx(gScrollWheelValue, 0, FALSE);
    if (Result == WAIT_FAILED) { return; }

    if (Result == WAIT_OBJECT_0) {

        pState->scrollWheelValue = 0;
    }

    if (pState->positionMode == MOUSE_POSITION_MODE_RELATIVE) {

        Result = WaitForSingleObjectEx(gRelativeRead, 0, FALSE);
        if (Result == WAIT_FAILED) { return; }

        if (Result == WAIT_OBJECT_0) {
            pState->x = 0;
            pState->y = 0;
        }
        else {
            SetEvent(gRelativeRead);
        }
    }
}

void Mouse_ResetScrollWheelValue(void)
{
    if (FrameCapture_IsActive()) return;
    if (!gInitialized || gNoMouse)
        return;

    if (gScrollWheelValue) {
        SetEvent(gScrollWheelValue);
    }
}

Mouse_PositionMode Mouse_GetMode(void)
{
    if (FrameCapture_IsActive()) return MOUSE_POSITION_MODE_ABSOLUTE;
    return gMode;
}

void Mouse_SetMode(Mouse_PositionMode mode)
{
    // Capture mode never enters relative/captured mode; the cursor stays free.
    if (FrameCapture_IsActive()) return;
    if (!gInitialized || gNoMouse)
        return;
    if (gMode == mode)
        return;

    if (gWindow == NULL)
        return;

    SetEvent((mode == MOUSE_POSITION_MODE_ABSOLUTE) ? gAbsoluteMode : gRelativeMode);

    TRACKMOUSEEVENT tme;
    tme.cbSize = sizeof(tme);
    tme.dwFlags = TME_HOVER;
    tme.hwndTrack = gWindow;
    tme.dwHoverTime = 1;
    TrackMouseEvent(&tme);
}

bool Mouse_IsConnected(void)
{
    if (!gInitialized || gNoMouse)
        return false;

    return GetSystemMetrics(SM_MOUSEPRESENT) != 0;
}

bool Mouse_IsVisible(void)
{
    if (!gInitialized || gNoMouse)
        return true;

    if (gMode == MOUSE_POSITION_MODE_RELATIVE) {
        return false;
    }

    CURSORINFO info = { sizeof(CURSORINFO), 0, nullptr, {} };
    GetCursorInfo(&info);

    return (info.flags & CURSOR_SHOWING) != 0;
}

void Mouse_SetVisible(bool visible)
{
    if (!gInitialized || gNoMouse)
        return;

    // Capture mode keeps the cursor visible (never hidden/locked).
    if (FrameCapture_IsActive()) visible = true;
    if (gMode == MOUSE_POSITION_MODE_RELATIVE) {
        return;
    }

    CURSORINFO info = { sizeof(CURSORINFO), 0, nullptr, {} };
    GetCursorInfo(&info);

    bool isVisible = (info.flags & CURSOR_SHOWING) != 0;

    if (isVisible != visible) {
        ShowCursor(visible);
    }
}

void Mouse_ProcessMessage(UINT message, WPARAM wParam, LPARAM lParam)
{
    if (!gInitialized)
        return;

    // Capture mode ignores native mouse input: no buttons, wheel, deltas or
    // capture, clipping or cursor changes.
    if (FrameCapture_IsActive()) return;

    if (!gNoMouse) {
        HANDLE evts[3] = {
            gScrollWheelValue,
            gAbsoluteMode,
            gRelativeMode
        };

        switch (WaitForMultipleObjectsEx(_countof(evts), evts, FALSE, 0, FALSE))
        {
        case WAIT_OBJECT_0:
            gState.scrollWheelValue = 0;
            ResetEvent(evts[0]);
            break;

        case (WAIT_OBJECT_0 + 1):
        {
            gMode = MOUSE_POSITION_MODE_ABSOLUTE;
            ClipCursor(nullptr);

            POINT point;
            point.x = gLastX;
            point.y = gLastY;

            // Show the cursor before moving it, so Remote Desktop keeps working
            ShowCursor(TRUE);

            if (MapWindowPoints(gWindow, nullptr, &point, 1)) {
                SetCursorPos(point.x, point.y);
            }

            gState.x = gLastX;
            gState.y = gLastY;
        }
        break;

        case (WAIT_OBJECT_0 + 2):
        {
            ResetEvent(gRelativeRead);

            gMode = MOUSE_POSITION_MODE_RELATIVE;
            gState.x = gState.y = 0;
            gRelativeX = INT32_MAX;
            gRelativeY = INT32_MAX;

            ShowCursor(FALSE);

            clipToWindow();
        }
        break;

        case WAIT_FAILED:
            return;
        }
    }

    if (!gNoMouse) {
        HANDLE evts[3] = {
            gScrollWheelValue,
            gAbsoluteMode,
            gRelativeMode
        };

        switch (WaitForMultipleObjectsEx(_countof(evts), evts, FALSE, 0, FALSE))
        {
        case WAIT_OBJECT_0:
            gState.scrollWheelValue = 0;
            ResetEvent(evts[0]);
            break;

        case (WAIT_OBJECT_0 + 1):
        {
            gMode = MOUSE_POSITION_MODE_ABSOLUTE;
            ClipCursor(nullptr);

            POINT point;
            point.x = gLastX;
            point.y = gLastY;

            // Show the cursor before moving it, so Remote Desktop keeps working
            ShowCursor(TRUE);

            if (MapWindowPoints(gWindow, nullptr, &point, 1)) {
                SetCursorPos(point.x, point.y);
            }

            gState.x = gLastX;
            gState.y = gLastY;
        }
        break;

        case (WAIT_OBJECT_0 + 2):
        {
            ResetEvent(gRelativeRead);

            gMode = MOUSE_POSITION_MODE_RELATIVE;
            gState.x = gState.y = 0;
            gRelativeX = INT32_MAX;
            gRelativeY = INT32_MAX;

            ShowCursor(FALSE);

            clipToWindow();
        }
        break;

        case WAIT_FAILED:
            return;
        }
    }

    switch (message)
    {
    case WM_ACTIVATEAPP:
        if (wParam) {

            gInFocus = true;

            if (!gNoMouse && gMode == MOUSE_POSITION_MODE_RELATIVE) {

                gState.x = gState.y = 0;
                ShowCursor(FALSE);
                clipToWindow();
            }
        }
        else {
            int scrollWheel = gState.scrollWheelValue;
            memset(&gState, 0, sizeof(gState));
            gState.scrollWheelValue = scrollWheel;
            gInFocus = false;
        }
        return;

    case WM_INPUT:
        if (gNoMouse)
            return;

        if (gInFocus && gMode == MOUSE_POSITION_MODE_RELATIVE) {

            RAWINPUT raw;
            UINT rawSize = sizeof(raw);

            GetRawInputData((HRAWINPUT)lParam, RID_INPUT, &raw, &rawSize, sizeof(RAWINPUTHEADER));

            if (raw.header.dwType == RIM_TYPEMOUSE) {

                if (!(raw.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE)) {

                    gState.x = raw.data.mouse.lLastX;
                    gState.y = raw.data.mouse.lLastY;

                    ResetEvent(gRelativeRead);
                }
                else if (raw.data.mouse.usFlags & MOUSE_VIRTUAL_DESKTOP) {

                    // Covers Remote Desktop and multi-monitor setups
                    const int width = GetSystemMetrics(SM_CXVIRTUALSCREEN);
                    const int height = GetSystemMetrics(SM_CYVIRTUALSCREEN);

                    int x = (int)((raw.data.mouse.lLastX / 65535.0f) * width);
                    int y = (int)((raw.data.mouse.lLastY / 65535.0f) * height);

                    if (gRelativeX == INT32_MAX) {
                        gState.x = gState.y = 0;
                    }
                    else {
                        gState.x = x - gRelativeX;
                        gState.y = y - gRelativeY;
                    }

                    gRelativeX = x;
                    gRelativeY = y;

                    ResetEvent(gRelativeRead);
                }
            }
        }
        return;


    case WM_MOUSEMOVE:
        break;

    case WM_LBUTTONDOWN:
        gState.leftButton = true;
        if (!gNoMouse) {
            SetCapture(gWindow);
        }
        break;

    case WM_LBUTTONUP:
        gState.leftButton = false;
        if (!gNoMouse) {
            ReleaseCapture();
        }
        break;

    case WM_RBUTTONDOWN:
        gState.rightButton = true;
        if (!gNoMouse) {
            SetCapture(gWindow);
        }
        break;

    case WM_RBUTTONUP:
        gState.rightButton = false;
        if (!gNoMouse) {
            ReleaseCapture();
        }
        break;

    case WM_MBUTTONDOWN:
        gState.middleButton = true;
        if (!gNoMouse) {
            SetCapture(gWindow);
        }
        break;

    case WM_MBUTTONUP:
        gState.middleButton = false;
        if (!gNoMouse) {
            ReleaseCapture();
        }
        break;

    case WM_MOUSEWHEEL:
        gState.scrollWheelValue += GET_WHEEL_DELTA_WPARAM(wParam);
        return;

    case WM_XBUTTONDOWN:
        switch (GET_XBUTTON_WPARAM(wParam))
        {
        case XBUTTON1:
            gState.xButton1 = true;
            break;

        case XBUTTON2:
            gState.xButton2 = true;
            break;
        }
        break;

    case WM_XBUTTONUP:
        switch (GET_XBUTTON_WPARAM(wParam))
        {
        case XBUTTON1:
            gState.xButton1 = false;
            break;

        case XBUTTON2:
            gState.xButton2 = false;
            break;
        }
        break;

    case WM_MOUSEHOVER:
        break;

    default:
        // Not a mouse message: nothing to do
        return;
    }

    if (gMode == MOUSE_POSITION_MODE_ABSOLUTE) {

        // Every mouse message carries the new cursor position
        int xPos = GET_X_LPARAM(lParam);
        int yPos = GET_Y_LPARAM(lParam);

        gState.x = gLastX = xPos;
        gState.y = gLastY = yPos;
    }
}

void clipToWindow(void)
{
    if (!gInitialized || gNoMouse || gWindow == NULL)
        return;

    RECT rect;
    GetClientRect(gWindow, &rect);

    POINT ul;
    ul.x = rect.left;
    ul.y = rect.top;

    POINT lr;
    lr.x = rect.right;
    lr.y = rect.bottom;

    MapWindowPoints(gWindow, NULL, &ul, 1);
    MapWindowPoints(gWindow, NULL, &lr, 1);

    rect.left = ul.x;
    rect.top = ul.y;

    rect.right = lr.x;
    rect.bottom = lr.y;

    ClipCursor(&rect);
}

void Mouse_RefreshClipRect(void)
{
    if (FrameCapture_IsActive()) return;
    if (!gInitialized || gNoMouse || gMode != MOUSE_POSITION_MODE_RELATIVE || !gInFocus || gWindow == NULL)
        return;

    clipToWindow();
}
