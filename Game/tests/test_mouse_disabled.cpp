// Standalone test for TRIGGERON_NO_MOUSE=1 in Core/mouse.cpp.
// Build+run from the repo root in a VS developer prompt:
//   cl /nologo /std:c++17 /EHsc /W4 /I . Game\tests\test_mouse_disabled.cpp /Fe:_test_mouse_disabled.exe && _test_mouse_disabled.exe
//
// Every Win32 entry point used by mouse.cpp is renamed to an isolated stub
// below, so the test never touches the real cursor, capture, RawInput or
// windows. The environment variable is fed through the stub before Initialize.
#define NDEBUG
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include "../../Core/mouse.h"
#include <cstdint>
#include <cstdio>
#include <cstring>

static int g_fail = 0;
#define CHECK(c, m) do { if (!(c)) { std::printf("FAIL: %s (line %d)\n", m, __LINE__); ++g_fail; } } while (0)

struct RectRec { bool hasRect; RECT rect; };

struct Calls
{
    int registerRawInput;
    int getRawInputData;
    int clipCursor;
    int setCapture;
    int releaseCapture;
    int showCursor;
    int getCursorInfo;
    int setCursorPos;
    int mapWindowPoints;
    int getClientRect;
    int trackMouseEvent;
    int getSystemMetrics;
    int createEventEx;
    int closeHandle;
    int waitSingle;
    int waitMulti;
    int setEvent;
    int resetEvent;
};

static Calls g_calls = {};
static const char* g_stubEnv = nullptr;
static RAWINPUTDEVICE g_lastRid = {};
static TRACKMOUSEEVENT g_lastTracked = {};
static RectRec g_lastClip = {};
static int g_lastCursorPosX = 0;
static int g_lastCursorPosY = 0;
static BOOL g_lastShowCursor = FALSE;
static bool g_cursorShown = true;
static int g_rawLastX = 0;
static int g_rawLastY = 0;
static USHORT g_rawFlags = 0;
static HWND g_lastCapture = nullptr;

struct StubEvent
{
    HANDLE handle;
    bool signaled;
    bool manualReset;
};

static StubEvent g_events[16];
static int g_eventCount = 0;
static int g_handleSeq = 0;

static StubEvent* FindEvent(HANDLE h)
{
    for (int i = 0; i < g_eventCount; ++i)
    {
        if (g_events[i].handle == h)
            return &g_events[i];
    }
    return nullptr;
}

static BOOL WINAPI StubRegisterRawInputDevices(PCRAWINPUTDEVICE devs, UINT count, UINT size)
{
    (void)size;
    ++g_calls.registerRawInput;
    if (devs && count > 0)
        g_lastRid = devs[0];
    return TRUE;
}

static UINT WINAPI StubGetRawInputData(HRAWINPUT h, UINT cmd, LPVOID data, PUINT size, UINT headerSize)
{
    (void)h;
    (void)headerSize;
    ++g_calls.getRawInputData;
    if (cmd != RID_INPUT || !data || !size || *size < sizeof(RAWINPUT))
        return (UINT)-1;
    RAWINPUT* raw = (RAWINPUT*)data;
    std::memset(raw, 0, sizeof(*raw));
    raw->header.dwType = RIM_TYPEMOUSE;
    raw->data.mouse.usFlags = g_rawFlags;
    raw->data.mouse.lLastX = g_rawLastX;
    raw->data.mouse.lLastY = g_rawLastY;
    *size = sizeof(RAWINPUT);
    return sizeof(RAWINPUT);
}

static BOOL WINAPI StubClipCursor(const RECT* rect)
{
    ++g_calls.clipCursor;
    g_lastClip.hasRect = (rect != nullptr);
    if (rect)
        g_lastClip.rect = *rect;
    return TRUE;
}

static HWND WINAPI StubSetCapture(HWND hwnd)
{
    ++g_calls.setCapture;
    g_lastCapture = hwnd;
    return hwnd;
}

static BOOL WINAPI StubReleaseCapture(void)
{
    ++g_calls.releaseCapture;
    g_lastCapture = nullptr;
    return TRUE;
}

static int WINAPI StubShowCursor(BOOL show)
{
    ++g_calls.showCursor;
    g_lastShowCursor = show;
    g_cursorShown = (show != FALSE);
    return g_cursorShown ? 1 : 0;
}

static BOOL WINAPI StubGetCursorInfo(PCURSORINFO info)
{
    ++g_calls.getCursorInfo;
    if (!info)
        return FALSE;
    info->flags = g_cursorShown ? CURSOR_SHOWING : 0;
    return TRUE;
}

static BOOL WINAPI StubSetCursorPos(int x, int y)
{
    ++g_calls.setCursorPos;
    g_lastCursorPosX = x;
    g_lastCursorPosY = y;
    return TRUE;
}

static int WINAPI StubMapWindowPoints(HWND from, HWND to, LPPOINT points, UINT count)
{
    (void)from;
    (void)to;
    (void)points;
    ++g_calls.mapWindowPoints;
    return (int)count;
}

static BOOL WINAPI StubGetClientRect(HWND hwnd, LPRECT rect)
{
    (void)hwnd;
    ++g_calls.getClientRect;
    if (!rect)
        return FALSE;
    rect->left = 0;
    rect->top = 0;
    rect->right = 800;
    rect->bottom = 600;
    return TRUE;
}

static BOOL WINAPI StubTrackMouseEvent(LPTRACKMOUSEEVENT tme)
{
    ++g_calls.trackMouseEvent;
    if (tme)
        g_lastTracked = *tme;
    return TRUE;
}

static int WINAPI StubGetSystemMetrics(int index)
{
    ++g_calls.getSystemMetrics;
    if (index == SM_MOUSEPRESENT)
        return 1;
    if (index == SM_CXVIRTUALSCREEN)
        return 1920;
    if (index == SM_CYVIRTUALSCREEN)
        return 1080;
    return 0;
}

static HANDLE WINAPI StubCreateEventEx(LPSECURITY_ATTRIBUTES, LPCVOID, DWORD flags, DWORD)
{
    ++g_calls.createEventEx;
    if (g_eventCount >= 16)
        return nullptr;
    HANDLE h = (HANDLE)(uintptr_t)(0x100 + (++g_handleSeq));
    g_events[g_eventCount++] = { h, false, (flags & CREATE_EVENT_MANUAL_RESET) != 0 };
    return h;
}

static BOOL WINAPI StubCloseHandle(HANDLE h)
{
    (void)h;
    ++g_calls.closeHandle;
    return TRUE;
}

static DWORD WINAPI StubWaitForSingleObjectEx(HANDLE h, DWORD ms, BOOL alertable)
{
    (void)ms;
    (void)alertable;
    ++g_calls.waitSingle;
    if (!h)
        return WAIT_FAILED;
    StubEvent* e = FindEvent(h);
    if (!e)
        return WAIT_FAILED;
    if (!e->signaled)
        return WAIT_TIMEOUT;
    if (!e->manualReset)
        e->signaled = false;
    return WAIT_OBJECT_0;
}

static DWORD WINAPI StubWaitForMultipleObjectsEx(DWORD count, const HANDLE* handles, BOOL waitAll, DWORD ms, BOOL alertable)
{
    (void)waitAll;
    (void)ms;
    (void)alertable;
    ++g_calls.waitMulti;
    if (!handles || count == 0)
        return WAIT_FAILED;
    for (DWORD i = 0; i < count; ++i)
    {
        if (!handles[i])
            return WAIT_FAILED;
        StubEvent* e = FindEvent(handles[i]);
        if (!e)
            return WAIT_FAILED;
        if (e->signaled)
        {
            if (!e->manualReset)
                e->signaled = false;
            return WAIT_OBJECT_0 + i;
        }
    }
    return WAIT_TIMEOUT;
}

static BOOL WINAPI StubSetEvent(HANDLE h)
{
    ++g_calls.setEvent;
    if (!h)
        return FALSE;
    StubEvent* e = FindEvent(h);
    if (!e)
        return FALSE;
    e->signaled = true;
    return TRUE;
}

static BOOL WINAPI StubResetEvent(HANDLE h)
{
    ++g_calls.resetEvent;
    if (!h)
        return FALSE;
    StubEvent* e = FindEvent(h);
    if (!e)
        return FALSE;
    e->signaled = false;
    return TRUE;
}

static DWORD WINAPI StubGetEnvironmentVariableA(LPCSTR name, LPSTR buffer, DWORD size)
{
    if (name && std::strcmp(name, "TRIGGERON_NO_MOUSE") != 0)
        return 0;
    if (!g_stubEnv)
    {
        if (buffer && size > 0)
            buffer[0] = '\0';
        return 0;
    }
    DWORD len = (DWORD)std::strlen(g_stubEnv);
    if (buffer && size > 0)
    {
        DWORD copy = (len < size - 1) ? len : size - 1;
        std::memcpy(buffer, g_stubEnv, copy);
        buffer[copy] = '\0';
    }
    return len;
}

// Redirect every Win32 call made by mouse.cpp to the stubs above.
#undef RegisterRawInputDevices
#undef GetRawInputData
#undef ClipCursor
#undef SetCapture
#undef ReleaseCapture
#undef ShowCursor
#undef GetCursorInfo
#undef SetCursorPos
#undef MapWindowPoints
#undef GetClientRect
#undef TrackMouseEvent
#undef GetSystemMetrics
#undef CreateEventEx
#undef CloseHandle
#undef WaitForSingleObjectEx
#undef WaitForMultipleObjectsEx
#undef SetEvent
#undef ResetEvent
#undef GetEnvironmentVariableA
#define RegisterRawInputDevices StubRegisterRawInputDevices
#define GetRawInputData StubGetRawInputData
#define ClipCursor StubClipCursor
#define SetCapture StubSetCapture
#define ReleaseCapture StubReleaseCapture
#define ShowCursor StubShowCursor
#define GetCursorInfo StubGetCursorInfo
#define SetCursorPos StubSetCursorPos
#define MapWindowPoints StubMapWindowPoints
#define GetClientRect StubGetClientRect
#define TrackMouseEvent StubTrackMouseEvent
#define GetSystemMetrics StubGetSystemMetrics
#define CreateEventEx StubCreateEventEx
#define CloseHandle StubCloseHandle
#define WaitForSingleObjectEx StubWaitForSingleObjectEx
#define WaitForMultipleObjectsEx StubWaitForMultipleObjectsEx
#define SetEvent StubSetEvent
#define ResetEvent StubResetEvent
#define GetEnvironmentVariableA StubGetEnvironmentVariableA

#include "../../Core/mouse.cpp"

// Capture mode is inactive in this test; mouse.cpp calls this to bypass input.
bool FrameCapture_IsActive() { return false; }

static const HWND FAKE_HWND = (HWND)(uintptr_t)0x1234;

static void ResetStubs(void)
{
    std::memset(&g_calls, 0, sizeof(g_calls));
    std::memset(&g_lastRid, 0, sizeof(g_lastRid));
    std::memset(&g_lastTracked, 0, sizeof(g_lastTracked));
    std::memset(&g_lastClip, 0, sizeof(g_lastClip));
    std::memset(g_events, 0, sizeof(g_events));
    g_eventCount = 0;
    g_handleSeq = 0;
    g_lastCursorPosX = 0;
    g_lastCursorPosY = 0;
    g_lastShowCursor = FALSE;
    g_cursorShown = true;
    g_rawLastX = 0;
    g_rawLastY = 0;
    g_rawFlags = 0;
    g_lastCapture = nullptr;
    g_stubEnv = nullptr;
}

static void ResetAll(const char* envValue)
{
    Mouse_Finalize();
    ResetStubs();
    g_stubEnv = envValue;
}

static void ZeroCalls(void)
{
    std::memset(&g_calls, 0, sizeof(g_calls));
}

static Mouse_State SampleState(void)
{
    Mouse_State s = {};
    Mouse_GetState(&s);
    return s;
}

static int OsCallTotal(void)
{
    return g_calls.registerRawInput + g_calls.getRawInputData +
        g_calls.clipCursor + g_calls.setCapture + g_calls.releaseCapture +
        g_calls.showCursor + g_calls.getCursorInfo + g_calls.setCursorPos +
        g_calls.mapWindowPoints + g_calls.getClientRect + g_calls.trackMouseEvent +
        g_calls.getSystemMetrics + g_calls.createEventEx + g_calls.closeHandle +
        g_calls.waitSingle + g_calls.waitMulti + g_calls.setEvent + g_calls.resetEvent;
}

static void TestDisabledSuppressesAllOsMouseWork(void)
{
    ResetAll("1");
    Mouse_Initialize(FAKE_HWND);
    CHECK(OsCallTotal() == 0, "disabled: Initialize and Finalize-free setup make no OS calls");
    CHECK(Mouse_GetMode() == MOUSE_POSITION_MODE_ABSOLUTE, "disabled: starts absolute");
    ZeroCalls();

    Mouse_SetMode(MOUSE_POSITION_MODE_RELATIVE);
    CHECK(Mouse_GetMode() == MOUSE_POSITION_MODE_ABSOLUTE, "disabled: relative mode is refused");
    CHECK(g_calls.trackMouseEvent == 0 && g_calls.setEvent == 0, "disabled: SetMode is inert");

    Mouse_SetVisible(false);
    CHECK(Mouse_IsVisible(), "disabled: cursor stays visible");
    CHECK(!Mouse_IsConnected(), "disabled: reports no managed mouse");
    Mouse_RefreshClipRect();
    Mouse_ProcessMessage(WM_ACTIVATEAPP, TRUE, 0);
    Mouse_ProcessMessage(WM_ACTIVATEAPP, FALSE, 0);
    Mouse_ProcessMessage(WM_ACTIVATEAPP, TRUE, 0);

    Mouse_ProcessMessage(WM_MOUSEMOVE, 0, MAKELPARAM(11, 22));
    Mouse_ProcessMessage(WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(11, 22));
    CHECK(SampleState().leftButton, "disabled: left button state still tracked");
    Mouse_ProcessMessage(WM_LBUTTONUP, 0, MAKELPARAM(11, 22));
    Mouse_ProcessMessage(WM_RBUTTONDOWN, MK_RBUTTON, MAKELPARAM(11, 22));
    CHECK(SampleState().rightButton, "disabled: right button state still tracked");
    Mouse_ProcessMessage(WM_RBUTTONUP, 0, MAKELPARAM(11, 22));
    Mouse_ProcessMessage(WM_MBUTTONDOWN, MK_MBUTTON, MAKELPARAM(11, 22));
    CHECK(SampleState().middleButton, "disabled: middle button state still tracked");
    Mouse_ProcessMessage(WM_MBUTTONUP, 0, MAKELPARAM(11, 22));
    Mouse_ProcessMessage(WM_XBUTTONDOWN, MAKEWPARAM(0, XBUTTON1), MAKELPARAM(11, 22));
    CHECK(SampleState().xButton1, "disabled: X1 button state still tracked");
    Mouse_ProcessMessage(WM_XBUTTONUP, MAKEWPARAM(0, XBUTTON1), MAKELPARAM(11, 22));

    g_rawLastX = 5;
    g_rawLastY = 6;
    Mouse_ProcessMessage(WM_INPUT, 0, (LPARAM)(uintptr_t)0x77);
    CHECK(g_calls.getRawInputData == 0, "disabled: WM_INPUT does not read raw input");
    Mouse_State s = SampleState();
    CHECK(s.positionMode == MOUSE_POSITION_MODE_ABSOLUTE, "disabled: state stays absolute");
    CHECK(s.x == 11 && s.y == 22, "disabled: absolute position still tracked");

    Mouse_ProcessMessage(WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), 0);
    Mouse_ResetScrollWheelValue();
    Mouse_ProcessMessage(WM_MOUSEMOVE, 0, MAKELPARAM(33, 44));
    s = SampleState();
    CHECK(s.scrollWheelValue == WHEEL_DELTA && s.x == 33 && s.y == 44,
          "disabled: wheel/move state tracked without reset events");

    CHECK(OsCallTotal() == 0, "disabled: no Win32 mouse work during session");
}

static void ExerciseAllApis(void)
{
    Mouse_SetMode(MOUSE_POSITION_MODE_RELATIVE);
    Mouse_SetMode(MOUSE_POSITION_MODE_ABSOLUTE);
    CHECK(Mouse_GetMode() == MOUSE_POSITION_MODE_ABSOLUTE, "inert: mode stays absolute");
    Mouse_SetVisible(false);
    Mouse_SetVisible(true);
    CHECK(Mouse_IsVisible(), "inert: cursor reported visible");
    CHECK(!Mouse_IsConnected(), "inert: mouse reported disconnected");
    Mouse_RefreshClipRect();
    Mouse_ResetScrollWheelValue();
    Mouse_ProcessMessage(WM_ACTIVATEAPP, TRUE, 0);
    Mouse_ProcessMessage(WM_ACTIVATEAPP, FALSE, 0);
    Mouse_ProcessMessage(WM_INPUT, 0, 1);
    Mouse_ProcessMessage(WM_MOUSEMOVE, 0, MAKELPARAM(1, 2));
    Mouse_ProcessMessage(WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(1, 2));
    Mouse_ProcessMessage(WM_LBUTTONUP, 0, MAKELPARAM(1, 2));
    Mouse_ProcessMessage(WM_RBUTTONDOWN, MK_RBUTTON, MAKELPARAM(1, 2));
    Mouse_ProcessMessage(WM_RBUTTONUP, 0, MAKELPARAM(1, 2));
    Mouse_ProcessMessage(WM_MBUTTONDOWN, MK_MBUTTON, MAKELPARAM(1, 2));
    Mouse_ProcessMessage(WM_MBUTTONUP, 0, MAKELPARAM(1, 2));
    Mouse_ProcessMessage(WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), 0);
    Mouse_ProcessMessage(WM_XBUTTONDOWN, MAKEWPARAM(0, XBUTTON1), 0);
    Mouse_ProcessMessage(WM_XBUTTONUP, MAKEWPARAM(0, XBUTTON1), 0);
    Mouse_ProcessMessage(WM_MOUSEHOVER, 0, MAKELPARAM(1, 2));
    Mouse_State s = SampleState();
    CHECK(s.positionMode == MOUSE_POSITION_MODE_ABSOLUTE, "inert: sampled mode absolute");
}

static void TestDisabledSafeBeforeInitAndAfterShutdown(void)
{
    ResetAll("1");
    g_rawLastX = 3;
    g_rawLastY = 4;
    ExerciseAllApis();
    CHECK(OsCallTotal() == 0, "before Mouse_Initialize: no OS calls");

    Mouse_Initialize(FAKE_HWND);
    Mouse_Finalize();
    ZeroCalls();
    ExerciseAllApis();
    CHECK(OsCallTotal() == 0, "after Mouse_Finalize: no OS calls");

    // Finalize twice (and before Initialize) is safe.
    Mouse_Finalize();
    Mouse_Finalize();
}

static void TestNormalBehaviorUnchanged(void)
{
    ResetAll(nullptr);
    Mouse_Initialize(FAKE_HWND);
    CHECK(g_calls.registerRawInput == 1, "normal: Initialize registers raw input");
    CHECK(g_lastRid.usUsagePage == 0x01 && g_lastRid.usUsage == 0x02 &&
          g_lastRid.dwFlags == RIDEV_INPUTSINK && g_lastRid.hwndTarget == FAKE_HWND,
          "normal: raw input registration fields");

    CHECK(g_cursorShown, "normal: cursor starts visible");
    Mouse_SetVisible(false);
    CHECK(g_calls.getCursorInfo == 1 && g_calls.showCursor == 1 && g_lastShowCursor == FALSE,
          "normal: SetVisible(false) hides cursor");
    Mouse_SetVisible(false);
    CHECK(g_calls.showCursor == 1, "normal: hiding twice is a no-op");
    Mouse_SetVisible(true);
    CHECK(g_calls.showCursor == 2 && g_lastShowCursor == TRUE && g_cursorShown,
          "normal: SetVisible(true) shows cursor");

    Mouse_ProcessMessage(WM_MOUSEMOVE, 0, MAKELPARAM(100, 200));
    Mouse_State s = SampleState();
    CHECK(s.positionMode == MOUSE_POSITION_MODE_ABSOLUTE && s.x == 100 && s.y == 200,
          "normal: absolute position tracked");

    Mouse_SetMode(MOUSE_POSITION_MODE_RELATIVE);
    CHECK(g_calls.trackMouseEvent == 1, "normal: SetMode tracks hover");
    CHECK(g_lastTracked.dwFlags == TME_HOVER && g_lastTracked.hwndTrack == FAKE_HWND &&
          g_lastTracked.dwHoverTime == 1, "normal: hover tracking fields");

    Mouse_ProcessMessage(WM_MOUSEMOVE, 0, MAKELPARAM(150, 250));
    CHECK(Mouse_GetMode() == MOUSE_POSITION_MODE_RELATIVE, "normal: switches to relative on next message");
    CHECK(g_calls.clipCursor == 1 && g_lastClip.hasRect &&
          g_lastClip.rect.left == 0 && g_lastClip.rect.top == 0 &&
          g_lastClip.rect.right == 800 && g_lastClip.rect.bottom == 600,
          "normal: relative mode clips to client rect");
    CHECK(g_calls.showCursor == 3 && g_lastShowCursor == FALSE, "normal: relative mode hides cursor");
    CHECK(g_calls.getClientRect == 1 && g_calls.mapWindowPoints == 2,
          "normal: relative clip maps client rect");

    g_rawLastX = 7;
    g_rawLastY = -3;
    Mouse_ProcessMessage(WM_INPUT, 0, (LPARAM)(uintptr_t)0x55);
    CHECK(g_calls.getRawInputData == 1, "normal: WM_INPUT reads raw input");
    s = SampleState();
    CHECK(s.positionMode == MOUSE_POSITION_MODE_RELATIVE && s.x == 7 && s.y == -3,
          "normal: first sample keeps raw delta");
    s = SampleState();
    CHECK(s.x == 0 && s.y == 0, "normal: second sample consumes raw delta");

    const int clipBefore = g_calls.clipCursor;
    const int showBefore = g_calls.showCursor;
    Mouse_ProcessMessage(WM_ACTIVATEAPP, TRUE, 0);
    CHECK(g_calls.clipCursor == clipBefore + 1 && g_calls.showCursor == showBefore + 1 &&
          g_lastShowCursor == FALSE, "normal: focus recaptures relative cursor");

    Mouse_ProcessMessage(WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(150, 250));
    CHECK(g_calls.setCapture == 1 && g_lastCapture == FAKE_HWND, "normal: button down captures");
    Mouse_ProcessMessage(WM_LBUTTONUP, 0, MAKELPARAM(150, 250));
    CHECK(g_calls.releaseCapture == 1, "normal: button up releases capture");

    Mouse_SetMode(MOUSE_POSITION_MODE_ABSOLUTE);
    CHECK(g_calls.trackMouseEvent == 2, "normal: absolute SetMode tracks hover");
    Mouse_ProcessMessage(WM_MOUSEMOVE, 0, MAKELPARAM(400, 300));
    CHECK(Mouse_GetMode() == MOUSE_POSITION_MODE_ABSOLUTE, "normal: switches back to absolute");
    CHECK(g_calls.clipCursor == clipBefore + 2 && !g_lastClip.hasRect, "normal: absolute unclips cursor");
    CHECK(g_calls.showCursor == showBefore + 2 && g_lastShowCursor == TRUE, "normal: absolute shows cursor");
    CHECK(g_calls.setCursorPos == 1 && g_lastCursorPosX == 100 && g_lastCursorPosY == 200,
          "normal: absolute repositions to last absolute point");
    s = SampleState();
    CHECK(s.positionMode == MOUSE_POSITION_MODE_ABSOLUTE && s.x == 400 && s.y == 300,
          "normal: absolute position updates after switch");
}

static void TestEnvironmentValueParsing(void)
{
    const char* normal[] = { nullptr, "0", "true", "10", " 1" };
    for (const char* v : normal)
    {
        ResetAll(v);
        Mouse_Initialize(FAKE_HWND);
        if (g_calls.registerRawInput != 1)
        {
            std::printf("  env value '%s' treated as disabled\n", v ? v : "(unset)");
            CHECK(false, "only TRIGGERON_NO_MOUSE=1 enables no-mouse mode");
        }
    }
    ResetAll("1");
    Mouse_Initialize(FAKE_HWND);
    CHECK(g_calls.registerRawInput == 0, "TRIGGERON_NO_MOUSE=1 disables registration");
}

int main(void)
{
    TestDisabledSuppressesAllOsMouseWork();
    TestDisabledSafeBeforeInitAndAfterShutdown();
    TestNormalBehaviorUnchanged();
    TestEnvironmentValueParsing();
    Mouse_Finalize();
    if (g_fail == 0)
    {
        std::printf("test_mouse_disabled: ALL PASS\n");
        return 0;
    }
    std::printf("test_mouse_disabled: %d FAILURE(S)\n", g_fail);
    return 1;
}
