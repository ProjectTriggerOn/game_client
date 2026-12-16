#include "display_manager.h"
#include "direct3d.h"
#include "renderer.h"
#include "ui_manager.h"
#include "config.h"
#include "debug_ostream.h"
#include "mouse.h"

#include <d3d11.h>
#include <dxgi.h>
#include <string>
#include <vector>
#include <algorithm>
#include <cmath>
#include <utility>
#pragma comment(lib, "dxgi.lib")

namespace {

// w/h are the resolved size. reqW/reqH are what the user asked for (0 = Auto)
// and are persisted as-is so Auto survives a restart.
struct DisplayState {
    Display::Mode mode = Display::Mode::Windowed;
    int w = 1280, h = 720;
    int monitor = 0;
    int reqW = 0, reqH = 0;
};

HWND g_hWnd = nullptr;
bool g_initialized = false;

DisplayState g_current;
DisplayState g_lastGood;   // revert target

// Staged by the bridge, applied in Update.
bool g_pendingApply = false;
DisplayState g_pendingState;
bool g_pendingConfirm = false;
bool g_pendingRevert  = false;

// Persisted mode, applied on the first Update (after ShowWindow).
bool g_startupPending = false;
DisplayState g_startupState;

bool   g_countingDown = false;
double g_revertRemaining = 0.0;
int    g_lastPushedSec = -1;
const double REVERT_SECONDS = 15.0;

// Alt-tab is deferred to Update to avoid re-entering WndProc mid-message.
bool g_restoreExclusive = false;
bool g_pendingActivate = false;
bool g_activateState = false;

struct MonInfo {
    std::string deviceName;                    // e.g. \\.\DISPLAY1
    RECT rcMonitor{};                          // physical px
    RECT rcWork{};                             // for centering a window
    bool primary = false;
    int  nativeW = 0, nativeH = 0, nativeHz = 0;
    std::vector<std::pair<int, int>> modes;    // deduped (w,h), descending
};

IDXGIFactory* g_factory = nullptr;
IDXGIAdapter* g_adapter = nullptr;
std::vector<IDXGIOutput*> g_outputs;
std::vector<MonInfo> g_monitors;

const char* ModeToString(Display::Mode m) {
    switch (m) {
    case Display::Mode::Borderless: return "borderless";
    case Display::Mode::Exclusive:  return "exclusive";
    default:                        return "windowed";
    }
}

Display::Mode ParseMode(const std::string& s) {
    if (s == "borderless") return Display::Mode::Borderless;
    if (s == "exclusive")  return Display::Mode::Exclusive;
    return Display::Mode::Windowed;
}

std::string JsonEscape(const std::string& in) {
    std::string o;
    o.reserve(in.size() + 4);
    for (char c : in) {
        if (c == '\\' || c == '"') o += '\\';
        o += c;
    }
    return o;
}

void EnumerateMonitors() {
    ID3D11Device* dev = Direct3D_GetDevice();
    if (!dev) return;

    IDXGIDevice* dxgiDev = nullptr;
    if (FAILED(dev->QueryInterface(IID_PPV_ARGS(&dxgiDev))) || !dxgiDev) return;
    if (FAILED(dxgiDev->GetAdapter(&g_adapter)) || !g_adapter) { dxgiDev->Release(); return; }
    dxgiDev->Release();
    g_adapter->GetParent(IID_PPV_ARGS(&g_factory));

    for (UINT i = 0; ; ++i) {
        IDXGIOutput* out = nullptr;
        if (g_adapter->EnumOutputs(i, &out) == DXGI_ERROR_NOT_FOUND) break;
        if (!out) break;
        g_outputs.push_back(out);

        DXGI_OUTPUT_DESC od{};
        out->GetDesc(&od);

        MonInfo mi{};
        char name[128] = {};
        WideCharToMultiByte(CP_UTF8, 0, od.DeviceName, -1, name, sizeof(name), nullptr, nullptr);
        mi.deviceName = name;

        mi.rcMonitor = od.DesktopCoordinates;
        mi.rcWork    = od.DesktopCoordinates;
        MONITORINFO monInfo{};
        monInfo.cbSize = sizeof(monInfo);
        if (GetMonitorInfo(od.Monitor, &monInfo)) {
            mi.rcMonitor = monInfo.rcMonitor;
            mi.rcWork    = monInfo.rcWork;
            mi.primary   = (monInfo.dwFlags & MONITORINFOF_PRIMARY) != 0;
        }
        mi.nativeW = mi.rcMonitor.right - mi.rcMonitor.left;
        mi.nativeH = mi.rcMonitor.bottom - mi.rcMonitor.top;

        DEVMODEW dm{};
        dm.dmSize = sizeof(dm);
        if (EnumDisplaySettingsW(od.DeviceName, ENUM_CURRENT_SETTINGS, &dm))
            mi.nativeHz = (int)dm.dmDisplayFrequency;

        UINT num = 0;
        const UINT enumFlags = DXGI_ENUM_MODES_INTERLACED | DXGI_ENUM_MODES_SCALING;
        out->GetDisplayModeList(DXGI_FORMAT_R8G8B8A8_UNORM, enumFlags, &num, nullptr);
        if (num > 0) {
            std::vector<DXGI_MODE_DESC> list(num);
            out->GetDisplayModeList(DXGI_FORMAT_R8G8B8A8_UNORM, enumFlags, &num, list.data());
            for (const auto& md : list) {
                const int w = (int)md.Width, h = (int)md.Height;
                bool found = false;
                for (const auto& p : mi.modes)
                    if (p.first == w && p.second == h) { found = true; break; }
                if (!found) mi.modes.emplace_back(w, h);
            }
            std::sort(mi.modes.begin(), mi.modes.end(),
                [](const std::pair<int,int>& a, const std::pair<int,int>& b) {
                    if (a.first != b.first) return a.first > b.first;
                    return a.second > b.second;
                });
        }
        g_monitors.push_back(std::move(mi));
    }
}

// Auto (reqW <= 0) means the monitor's native size, except windowed, which uses
// [client] window size because a desktop-sized window would push its title bar
// off screen. Borderless is always native.
void ResolveSize(DisplayState& s) {
    if (s.monitor < 0 || s.monitor >= (int)g_monitors.size()) s.monitor = 0;
    int nativeW = 1280, nativeH = 720;
    if (!g_monitors.empty()) {
        nativeW = g_monitors[s.monitor].nativeW;
        nativeH = g_monitors[s.monitor].nativeH;
    }

    if (s.mode == Display::Mode::Borderless) {
        s.w = nativeW; s.h = nativeH;
    } else if (s.reqW > 0 && s.reqH > 0) {
        s.w = s.reqW;  s.h = s.reqH;
    } else if (s.mode == Display::Mode::Exclusive) {
        s.w = nativeW; s.h = nativeH;
    } else {
        auto& cfg = Config::GetInstance();
        s.w = cfg.GetInt("client", "window_width",  1920);
        s.h = cfg.GetInt("client", "window_height", 1080);
    }
}

RECT MonitorRect(int idx) {
    if (idx >= 0 && idx < (int)g_monitors.size()) return g_monitors[idx].rcMonitor;
    return RECT{ 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
}
RECT WorkRect(int idx) {
    if (idx >= 0 && idx < (int)g_monitors.size()) return g_monitors[idx].rcWork;
    return RECT{ 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
}

void ApplyWindowed(const DisplayState& s) {
    if (Direct3D_IsFullscreen()) Direct3D_SetFullscreenState(false, nullptr);

    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    SetWindowLongPtrW(g_hWnd, GWL_STYLE, (LONG_PTR)style);

    RECT r{ 0, 0, s.w, s.h };
    AdjustWindowRect(&r, style, FALSE);
    const int ww = r.right - r.left, wh = r.bottom - r.top;

    const RECT work = WorkRect(s.monitor);
    const int mw = work.right - work.left, mh = work.bottom - work.top;
    const int x = work.left + std::max((mw - ww) / 2, 0);
    const int y = work.top  + std::max((mh - wh) / 2, 0);

    SetWindowPos(g_hWnd, HWND_NOTOPMOST, x, y, ww, wh, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    Display::OnWindowResize(s.w, s.h);
}

void ApplyBorderless(const DisplayState& s) {
    if (Direct3D_IsFullscreen()) Direct3D_SetFullscreenState(false, nullptr);

    const RECT mon = MonitorRect(s.monitor);
    SetWindowLongPtrW(g_hWnd, GWL_STYLE, (LONG_PTR)(WS_POPUP | WS_VISIBLE));
    SetWindowPos(g_hWnd, HWND_TOP, mon.left, mon.top,
                 mon.right - mon.left, mon.bottom - mon.top, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    Display::OnWindowResize(mon.right - mon.left, mon.bottom - mon.top);
}

// True only if exclusive fullscreen really engaged. SetFullscreenState can fail
// (another app holds exclusive, RDP, an unsupported mode).
bool ApplyExclusive(const DisplayState& s) {
    IDXGIOutput* out = (s.monitor >= 0 && s.monitor < (int)g_outputs.size())
                     ? g_outputs[s.monitor] : nullptr;

    DXGI_MODE_DESC want{};
    want.Width  = (UINT)s.w;
    want.Height = (UINT)s.h;
    want.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    want.RefreshRate.Numerator = 0;
    want.RefreshRate.Denominator = 0;   // let DXGI pick

    DXGI_MODE_DESC got = want;
    Direct3D_FindClosestMode(out, &want, &got);

    Direct3D_ResizeTarget(&got);
    const bool entered = Direct3D_SetFullscreenState(true, out);

    if (entered) {
        // Microsoft's DXGI guidance: ResizeTarget again with the refresh rate
        // zeroed after entering fullscreen.
        DXGI_MODE_DESC got2 = got;
        got2.RefreshRate.Numerator = 0;
        got2.RefreshRate.Denominator = 0;
        Direct3D_ResizeTarget(&got2);
    }

    Display::OnWindowResize((int)got.Width, (int)got.Height);
    // Check the real DXGI state, not just the call's result.
    return entered && Direct3D_IsFullscreen();
}

// Returns the state actually applied: a failed exclusive switch falls back to
// windowed, so g_current never claims a mode DXGI is not in.
DisplayState ApplyDisplayState(const DisplayState& s) {
    DisplayState eff = s;
    switch (s.mode) {
    case Display::Mode::Windowed:   ApplyWindowed(s);   break;
    case Display::Mode::Borderless: ApplyBorderless(s); break;
    case Display::Mode::Exclusive:
        if (!ApplyExclusive(s)) {
            eff.mode = Display::Mode::Windowed;
            ResolveSize(eff);
            ApplyWindowed(eff);
        }
        break;
    }
    g_restoreExclusive = (eff.mode == Display::Mode::Exclusive);
    return eff;
}

void PersistCurrent() {
    auto& cfg = Config::GetInstance();
    cfg.Set("display.mode", ConfigValue(std::string(ModeToString(g_current.mode))));
    // Borderless persists 0 (Auto) so it follows the desktop resolution.
    const int pw = (g_current.mode == Display::Mode::Borderless) ? 0 : g_current.reqW;
    const int ph = (g_current.mode == Display::Mode::Borderless) ? 0 : g_current.reqH;
    cfg.Set("display.width",  ConfigValue((int64_t)pw));
    cfg.Set("display.height", ConfigValue((int64_t)ph));
    cfg.Set("display.monitor_index", ConfigValue((int64_t)g_current.monitor));
    // Writes the whole user layer, like the SAVE button, so other live-applied
    // but unsaved keys are saved too. Intentional: there is no per-key staging.
    cfg.SaveToFile();
}

}  // namespace

namespace Display {

void Initialize(HWND hWnd) {
    g_hWnd = hWnd;
    EnumerateMonitors();

    // game_window.cpp created the window windowed at the config size.
    g_current.mode    = Mode::Windowed;
    g_current.w       = (int)Direct3D_GetBackBufferWidth();
    g_current.h       = (int)Direct3D_GetBackBufferHeight();
    g_current.reqW    = g_current.w;
    g_current.reqH    = g_current.h;
    g_current.monitor = 0;
    g_lastGood = g_current;
    g_initialized = true;

    // A different persisted target is applied on the first Update.
    auto& cfg = Config::GetInstance();
    DisplayState target;
    target.mode    = ParseMode(cfg.Get("display.mode").AsString());
    target.reqW    = (int)cfg.Get("display.width").AsInt();
    target.reqH    = (int)cfg.Get("display.height").AsInt();
    target.monitor = (int)cfg.Get("display.monitor_index").AsInt();
    ResolveSize(target);

    if (target.mode != g_current.mode || target.w != g_current.w ||
        target.h != g_current.h || target.monitor != g_current.monitor) {
        g_startupState = target;
        g_startupPending = true;
    } else {
        // Adopt the persisted request anyway so an Auto (0) setting shows as
        // Auto on the settings page.
        g_current = target;
        g_lastGood = target;
    }
}

void Finalize() {
    if (Direct3D_IsFullscreen()) Direct3D_SetFullscreenState(false, nullptr);
    for (auto* o : g_outputs) if (o) o->Release();
    g_outputs.clear();
    g_monitors.clear();
    if (g_adapter) { g_adapter->Release(); g_adapter = nullptr; }
    if (g_factory) { g_factory->Release(); g_factory = nullptr; }
    g_initialized = false;
}

void Update(double dt) {
    if (!g_initialized) return;

    if (g_startupPending) {
        g_startupPending = false;
        g_lastGood = g_current;
        g_current = ApplyDisplayState(g_startupState);
    }

    // Applied live; reverts unless confirmed within REVERT_SECONDS.
    if (g_pendingApply) {
        g_pendingApply = false;
        g_lastGood = g_current;
        DisplayState st = g_pendingState;
        ResolveSize(st);
        g_current = ApplyDisplayState(st);
        g_countingDown = true;
        g_revertRemaining = REVERT_SECONDS;
        g_lastPushedSec = -1;
    }

    if (g_pendingConfirm) {
        g_pendingConfirm = false;
        g_countingDown = false;
        PersistCurrent();
        UI::PushDisplayRevertTick(0);   // hide the dialog
    }

    if (g_pendingRevert) {
        g_pendingRevert = false;
        g_countingDown = false;
        g_current = ApplyDisplayState(g_lastGood);
        UI::PushDisplayRevertTick(0);
    }

    if (g_pendingActivate) {
        g_pendingActivate = false;
        if (g_current.mode == Mode::Exclusive) {
            if (!g_activateState) {
                if (Direct3D_IsFullscreen()) Direct3D_SetFullscreenState(false, nullptr);
            } else if (g_restoreExclusive && !Direct3D_IsFullscreen()) {
                // If exclusive is no longer available this falls back to windowed
                // and clears g_restoreExclusive, so it doesn't retry every alt-tab.
                g_current = ApplyDisplayState(g_current);
            }
        }
    }

    if (g_countingDown) {
        g_revertRemaining -= dt;
        int sec = (int)std::ceil(g_revertRemaining);
        if (sec < 0) sec = 0;
        if (sec != g_lastPushedSec) {
            UI::PushDisplayRevertTick(sec);
            g_lastPushedSec = sec;
        }
        if (g_revertRemaining <= 0.0) {
            g_countingDown = false;
            g_current = ApplyDisplayState(g_lastGood);
            UI::PushDisplayRevertTick(0);
        }
    }
}

std::string GetInfoJson() {
    auto& cfg = Config::GetInstance();
    std::string aspect = cfg.Get("display.aspect_ratio").AsString();
    if (aspect.empty()) aspect = "all";

    std::string s = "{";
    s += "\"current\":{";
    s += "\"mode\":\"";    s += ModeToString(g_current.mode);            s += "\",";
    s += "\"width\":";     s += std::to_string(g_current.reqW);          s += ",";
    s += "\"height\":";    s += std::to_string(g_current.reqH);          s += ",";
    s += "\"monitor\":";   s += std::to_string(g_current.monitor);       s += ",";
    s += "\"vsync\":";     s += (cfg.Get("display.vsync").AsBool() ? "true" : "false"); s += ",";
    s += "\"fov\":";       s += std::to_string((int)cfg.Get("display.fov").AsFloat());  s += ",";
    s += "\"maxFps\":";    s += std::to_string((int)cfg.Get("display.max_fps").AsInt()); s += ",";
    s += "\"aspect\":\"";  s += JsonEscape(aspect);                      s += "\"";
    s += "},";

    s += "\"monitors\":[";
    for (size_t i = 0; i < g_monitors.size(); ++i) {
        const MonInfo& m = g_monitors[i];
        if (i) s += ",";
        s += "{";
        s += "\"index\":";   s += std::to_string((int)i);                s += ",";
        s += "\"name\":\"";  s += JsonEscape(m.deviceName);              s += "\",";
        s += "\"primary\":"; s += (m.primary ? "true" : "false");        s += ",";
        s += "\"desktop\":{\"width\":"; s += std::to_string(m.nativeW);
        s += ",\"height\":";            s += std::to_string(m.nativeH);
        s += ",\"refresh\":";           s += std::to_string(m.nativeHz); s += "},";
        s += "\"modes\":[";
        for (size_t j = 0; j < m.modes.size(); ++j) {
            if (j) s += ",";
            s += "{\"width\":";  s += std::to_string(m.modes[j].first);
            s += ",\"height\":"; s += std::to_string(m.modes[j].second); s += "}";
        }
        s += "]}";
    }
    s += "]}";
    return s;
}

void RequestApply(Mode m, int width, int height, int monitorIdx) {
    g_pendingState.mode    = m;
    g_pendingState.reqW    = width;
    g_pendingState.reqH    = height;
    g_pendingState.monitor = monitorIdx;
    g_pendingApply = true;
}

void RequestConfirm() { g_pendingConfirm = true; }
void RequestRevert()  { g_pendingRevert  = true; }

void OnWindowResize(int w, int h) {
    if (!g_initialized || w <= 0 || h <= 0) return;
    if (w == (int)Direct3D_GetBackBufferWidth() && h == (int)Direct3D_GetBackBufferHeight())
        return;   // idempotent: collapse duplicate WM_SIZE / imperative calls
    // Only publish when the swap chain actually resized. OldUsable keeps the old
    // size; on NoView the main loop reacquires a view and publishes then.
    if (Direct3D_Resize((unsigned)w, (unsigned)h) != Direct3DResizeResult::Ok)
        return;
    PublishBackBufferSize();
}

void PublishBackBufferSize() {
    const unsigned int w = Direct3D_GetBackBufferWidth();
    const unsigned int h = Direct3D_GetBackBufferHeight();
    if (w == 0 || h == 0) return;
    // A Renderer_Resize failure keeps the old HDR targets; the tone map samples
    // by UV, so the picture stretches instead of going black.
    if (!Renderer_Resize(w, h))
        hal::dout << "Renderer_Resize failed; keeping the previous HDR targets" << std::endl;
    UI::Resize((int)w, (int)h);
    Mouse_RefreshClipRect();
}

void OnActivateApp(bool active) {
    if (!g_initialized) return;
    g_pendingActivate = true;
    g_activateState = active;
}

bool IsInitialized() { return g_initialized; }

}  // namespace Display
