#include "ui_manager.h"
#include "ui_d3d11_renderer.h"
#include "ui_filesystem.h"
#include "ui_input_queue.h"
#include "ui_bridge.h"
#include "ui_hot_reload.h"
#include "debug_log.h"   // DebugLog_LogsRoot: ultralight.log sits with the game logs

#include <Ultralight/Ultralight.h>
#include <Ultralight/platform/Platform.h>
#include <Ultralight/platform/Config.h>
#include <Ultralight/Renderer.h>
#include <Ultralight/View.h>
#include <Ultralight/Bitmap.h>
#include <Ultralight/platform/Surface.h>
#include <Ultralight/KeyEvent.h>
#include <Ultralight/MouseEvent.h>
#include <Ultralight/ScrollEvent.h>
#include <Ultralight/Listener.h>
#include <Ultralight/ConsoleMessage.h>
#include <AppCore/Platform.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string>
#include <memory>
#include <vector>
#include <array>
#include <filesystem>
#include <system_error>
#include <cstdio>

#ifdef EDITOR_ENABLED
// Editor sources are not built in Release; unguarded calls fail the link.
#include "editor_input.h"
#endif

namespace {

ultralight::RefPtr<ultralight::Renderer> g_renderer;
ultralight::RefPtr<ultralight::Session>  g_session;     // must outlive the View
ultralight::RefPtr<ultralight::View>     g_view;
UI::D3D11BitmapRenderer                  g_d3d_renderer;
std::unique_ptr<UI::UIFileSystem>        g_filesystem;  // must outlive the View; Ultralight keeps a raw pointer
int g_width = 0, g_height = 0;

float g_dpiScale = 1.0f;
// Mouse coordinates must be divided by this: Ultralight's MouseEvent x/y are
// page units, WndProc gives client pixels.
float g_deviceScale = 1.0f;
float DeviceScaleFor(int w) {
    float s = g_dpiScale;
    const float capByWidth = (w > 0) ? (float)w / 1280.0f : s;  // keep CSS width >= 1280
    if (s > capByWidth) s = capByWidth;
    if (s < 1.0f) s = 1.0f;
    return s;
}

// Interactive at boot: the title page takes input.
UI::InteractiveLevel g_interactiveLevel = UI::InteractiveLevel::Interactive;

// JS console output → VS Output window; the Logger only covers engine logs.
class UIViewListener : public ultralight::ViewListener {
public:
    void OnAddConsoleMessage(ultralight::View*,
                             const ultralight::ConsoleMessage& msg) override {
        std::string line = "[UI:console] ";
        line += msg.message().utf8().data();
        char loc[64];
        wsprintfA(loc, "  (line %u)\n", msg.line_number());
        line += loc;
        OutputDebugStringA(line.c_str());
    }
};
UIViewListener g_viewListener;

// Editor panel state, kept apart from PendingHud.
struct PendingEditor {
    bool        layoutDirty = false;
    int         topH = 0, rightW = 0;      // CLIENT px as pushed by the editor
    bool        selDirty = false;   std::string selJson;
    bool        statusDirty = false; std::string statusJson;
};
PendingEditor g_pendingEditor;

// The JSContext is reset on every navigation/reload, so rebind game.* each time
// the DOM is ready.
class UILoadListener : public ultralight::LoadListener {
public:
    void OnDOMReady(ultralight::View* caller, uint64_t /*frame_id*/,
                    bool is_main_frame, const ultralight::String& /*url*/) override {
        if (!is_main_frame) return;
        UI::Bridge::Register(caller);

#ifdef EDITOR_ENABLED
        // Reset from C++, not JS: a stale textFocus surviving the reload would
        // kill every editor hotkey if the page boot fails.
        EditorInput_Reset();
#endif

        // Fresh JSContext: re-send every C++-owned value the page renders.
        if (g_pendingEditor.topH || g_pendingEditor.rightW) g_pendingEditor.layoutDirty = true;
        if (!g_pendingEditor.selJson.empty())              g_pendingEditor.selDirty = true;
        if (!g_pendingEditor.statusJson.empty())           g_pendingEditor.statusDirty = true;
    }
};
UILoadListener g_loadListener;

// Page switch requested from inside a JS callback; applied at the start of the
// next Render to avoid re-entrant script evaluation.
std::string g_deferredPage;

// Push* only stores; the JS call is flushed inside Render. Calling JS via
// LockJSContext from outside Render leaves the global JS context dangling,
// silently failing and corrupting later JS calls.
struct PendingHud {
    bool healthDirty = false; int health = 0, healthMax = 0;
    bool ammoDirty   = false; int ammo = 0, ammoReserve = 0;
    bool scoresDirty = false; int red = 0, blue = 0;
    bool timerDirty  = false; float matchTime = 0.0f;
    bool phaseDirty  = false; int matchState = 0; float phaseSeconds = 0.0f;
    bool connDirty   = false; int connReason = 0;
    bool sbVisDirty  = false; bool sbVisible = false;
    bool sbDataDirty = false; std::string sbJson;
    bool resultDirty = false; std::string resultJson;
    bool revertDirty = false; int  revertSec  = 0;
    bool damageFlash = false;
};
PendingHud g_pendingHud;
// Queued, not dirty-flagged: every kill pushed in a frame is replayed.
// {killerId, victimId, killerTeam, victimTeam}.
std::vector<std::array<int, 4>> g_pendingKills;

std::string GetExeDirA() {
    char buf[MAX_PATH];
    GetModuleFileNameA(nullptr, buf, MAX_PATH);
    std::string s(buf);
    return s.substr(0, s.find_last_of("\\/")) + "\\";
}

// Debug:   exe is in game_client/x64/Debug/, ui_src is in game_client/ → two levels up
// Release: ui_src has been mirrored to resource/ui/ next to the exe
std::string GetUiRoot() {
#if defined(_DEBUG) || defined(DEBUG)
    return GetExeDirA() + "..\\..\\ui_src";
#else
    return GetExeDirA() + "resource\\ui";
#endif
}

// Ultralight engine data (cacert.pem, icudt67l.dat). Keep the trailing
// separator: Ultralight appends filenames to this prefix directly.
std::string GetUltralightResourcesRoot() {
#if defined(_DEBUG) || defined(DEBUG)
    return GetExeDirA() + "..\\..\\ThirdParty\\ultralight\\resources\\";
#else
    return GetExeDirA() + "resource\\ultralight\\resources\\";
#endif
}

}  // namespace

namespace UI {

void Initialize(ID3D11Device* dev, ID3D11DeviceContext* ctx, int w, int h, float dpiScale) {
    g_width  = w;
    g_height = h;
    g_dpiScale = (dpiScale > 0.0f) ? dpiScale : 1.0f;

    // resource_path_prefix must be exe-relative, or a wrong CWD crashes.
    const std::string resPath = GetUltralightResourcesRoot();
    ultralight::Config config;
    config.resource_path_prefix = resPath.c_str();
    ultralight::Platform::instance().set_config(config);

    g_filesystem = std::make_unique<UI::UIFileSystem>(GetUiRoot());
    ultralight::Platform::instance().set_file_system(g_filesystem.get());

    // Required: fonts won't render without it.
    ultralight::Platform::instance().set_font_loader(
        ultralight::GetPlatformFontLoader()
    );

    // Create the log dir first: GetDefaultLogger silently no-ops if the parent
    // is missing (DebugLog doesn't create it when [log].enabled=false).
    const std::filesystem::path ulLog =
        std::filesystem::path(DebugLog_LogsRoot()) / "ultralight.log";
    std::error_code logEc;
    std::filesystem::create_directories(ulLog.parent_path(), logEc);
    ultralight::Platform::instance().set_logger(
        ultralight::GetDefaultLogger(ulLog.string().c_str())
    );

    g_renderer = ultralight::Renderer::Create();
    if (!g_renderer) {
        OutputDebugStringA("[UI] Renderer::Create failed\n");
        return;
    }

    // In-memory session: the default one is persistent and creates a "default\"
    // folder next to the exe; our pages store nothing.
    g_session = g_renderer->CreateSession(/*is_persistent=*/false, "triggeron");

    ultralight::ViewConfig vc;
    vc.is_accelerated = false;        // CPU / BitmapSurface path
    vc.is_transparent = true;         // unpainted HTML regions reveal the 3D scene underneath
    g_deviceScale = DeviceScaleFor(w);
    vc.initial_device_scale = (double)g_deviceScale;  // DPI zoom, clamped by width
    g_view = g_renderer->CreateView((uint32_t)w, (uint32_t)h, vc, g_session);
    if (!g_view) {
        OutputDebugStringA("[UI] CreateView failed\n");
        return;
    }

    g_view->set_view_listener(&g_viewListener);   // console.log → VS Output window
    g_view->set_load_listener(&g_loadListener);   // OnDOMReady → bind game.* (Bridge)

    g_view->LoadURL("file:///index.html");

    if (!g_d3d_renderer.Initialize(dev, ctx, w, h)) {
        OutputDebugStringA("[UI] D3D11BitmapRenderer::Initialize failed\n");
    }

    // Watch the same dir the FileSystem reads.
#if defined(_DEBUG) || defined(DEBUG)
    HotReload::Start(GetUiRoot().c_str());
#endif
}

void Resize(int w, int h) {
    if (w <= 0 || h <= 0) return;
    if (w == g_width && h == g_height) return;
    if (g_view) {
        g_view->Resize((uint32_t)w, (uint32_t)h);
        g_deviceScale = DeviceScaleFor(w);
        g_view->set_device_scale((double)g_deviceScale);
        // The device scale just changed, so the CSS-px dock sizes did too.
        if (g_pendingEditor.topH || g_pendingEditor.rightW) g_pendingEditor.layoutDirty = true;
    }
    g_d3d_renderer.Resize(w, h);
    g_width  = w;
    g_height = h;
}

void Render() {
    if (!g_renderer || !g_view) return;

    // Before any other JS interaction this frame.
#if defined(_DEBUG) || defined(DEBUG)
    HotReload::Poll();
#endif

    if (!g_deferredPage.empty()) {
        std::string page;
        page.swap(g_deferredPage);
        ShowPage(page.c_str());
    }

    if (g_pendingHud.healthDirty) {
        UI::Bridge::PushHealth(g_pendingHud.health, g_pendingHud.healthMax);
        g_pendingHud.healthDirty = false;
    }
    if (g_pendingHud.ammoDirty) {
        UI::Bridge::PushAmmo(g_pendingHud.ammo, g_pendingHud.ammoReserve);
        g_pendingHud.ammoDirty = false;
    }
    if (g_pendingHud.scoresDirty) {
        UI::Bridge::PushScores(g_pendingHud.red, g_pendingHud.blue);
        g_pendingHud.scoresDirty = false;
    }
    if (g_pendingHud.timerDirty) {
        UI::Bridge::PushMatchTimer(g_pendingHud.matchTime);
        g_pendingHud.timerDirty = false;
    }
    if (g_pendingHud.phaseDirty) {
        UI::Bridge::PushMatchPhase(g_pendingHud.matchState, g_pendingHud.phaseSeconds);
        g_pendingHud.phaseDirty = false;
    }
    if (g_pendingHud.connDirty) {
        UI::Bridge::PushConnectionError(g_pendingHud.connReason);
        g_pendingHud.connDirty = false;
    }
    if (g_pendingHud.sbVisDirty) {
        UI::Bridge::PushScoreboardVisible(g_pendingHud.sbVisible);
        g_pendingHud.sbVisDirty = false;
    }
    if (g_pendingHud.sbDataDirty) {
        UI::Bridge::PushScoreboard(g_pendingHud.sbJson.c_str());
        g_pendingHud.sbDataDirty = false;
    }
    if (g_pendingHud.resultDirty) {
        UI::Bridge::PushMatchResult(g_pendingHud.resultJson.c_str());
        g_pendingHud.resultDirty = false;
    }
    if (g_pendingHud.revertDirty) {
        UI::Bridge::PushDisplayRevertTick(g_pendingHud.revertSec);
        g_pendingHud.revertDirty = false;
    }
    if (g_pendingHud.damageFlash) {
        g_pendingHud.damageFlash = false;
        UI::Bridge::PushDamageFlash();
    }
    for (const auto& k : g_pendingKills) {
        UI::Bridge::PushKillFeed(k[0], k[1], k[2], k[3]);
    }
    g_pendingKills.clear();

    if (g_pendingEditor.layoutDirty) {
        const float s = (g_deviceScale > 0.0f) ? g_deviceScale : 1.0f;
        char buf[128];
        snprintf(buf, sizeof(buf), "{\"topH\":%.2f,\"rightW\":%.2f}",
                 (double)(g_pendingEditor.topH / s), (double)(g_pendingEditor.rightW / s));
        UI::Bridge::PushEditorLayout(buf);
        g_pendingEditor.layoutDirty = false;
    }
    if (g_pendingEditor.selDirty) {
        UI::Bridge::PushEditorSelection(g_pendingEditor.selJson.c_str());
        g_pendingEditor.selDirty = false;
    }
    if (g_pendingEditor.statusDirty) {
        UI::Bridge::PushEditorStatus(g_pendingEditor.statusJson.c_str());
        g_pendingEditor.statusDirty = false;
    }

    g_renderer->Update();

    // Required: drives CSS transitions, rAF and repaint scheduling; without it
    // repaints lag one input event behind.
    g_renderer->RefreshDisplay(0);

    g_renderer->Render();

    auto* surface = static_cast<ultralight::BitmapSurface*>(g_view->surface());
    if (!surface) return;

    if (!surface->dirty_bounds().IsEmpty()) {
        void* pixels = surface->LockPixels();
        if (pixels) {
            g_d3d_renderer.UpdateFromBitmap(
                pixels,
                (int)surface->width(),
                (int)surface->height(),
                (int)surface->row_bytes()
            );
        }
        surface->UnlockPixels();
        surface->ClearDirtyBounds();
    }

    g_d3d_renderer.Draw();
}

void Finalize() {
#if defined(_DEBUG) || defined(DEBUG)
    HotReload::Stop();     // join the watcher thread before we tear down the view
#endif
    UI::Bridge::Unbind();
    g_d3d_renderer.Finalize();
    g_view     = nullptr;
    g_session  = nullptr;  // after the View that borrows it
    g_renderer = nullptr;
    g_filesystem.reset();
}

void PushHealth(int current, int maxHp) {
    g_pendingHud.health = current; g_pendingHud.healthMax = maxHp;
    g_pendingHud.healthDirty = true;
}
void PushAmmo(int current, int reserve) {
    g_pendingHud.ammo = current; g_pendingHud.ammoReserve = reserve;
    g_pendingHud.ammoDirty = true;
}
void PushDamageFlash() {
    g_pendingHud.damageFlash = true;
}
void PushScores(int red, int blue) {
    g_pendingHud.red = red; g_pendingHud.blue = blue;
    g_pendingHud.scoresDirty = true;
}
void PushMatchTimer(float secondsRemaining) {
    g_pendingHud.matchTime = secondsRemaining;
    g_pendingHud.timerDirty = true;
}
void PushMatchPhase(int matchState, float seconds) {
    g_pendingHud.matchState = matchState;
    g_pendingHud.phaseSeconds = seconds;
    g_pendingHud.phaseDirty = true;
}
void PushConnectionError(int reason) {
    g_pendingHud.connReason = reason;
    g_pendingHud.connDirty = true;
}
void PushKillFeed(int killerId, int victimId, int killerTeam, int victimTeam) {
    g_pendingKills.push_back({ killerId, victimId, killerTeam, victimTeam });
}
void PushScoreboard(const char* json) {
    if (json) { g_pendingHud.sbJson = json; g_pendingHud.sbDataDirty = true; }
}
void PushScoreboardVisible(bool visible) {
    g_pendingHud.sbVisible = visible; g_pendingHud.sbVisDirty = true;
}
void PushMatchResult(const char* json) {
    if (json) { g_pendingHud.resultJson = json; g_pendingHud.resultDirty = true; }
}
void PushDisplayRevertTick(int secondsLeft) {
    g_pendingHud.revertSec = secondsLeft; g_pendingHud.revertDirty = true;
}

void PushEditorLayout(int topHClientPx, int rightWClientPx) {
    g_pendingEditor.topH   = topHClientPx;
    g_pendingEditor.rightW = rightWClientPx;
    g_pendingEditor.layoutDirty = true;
}

void PushEditorSelection(const char* json) {
    if (!json) return;
    g_pendingEditor.selJson  = json;
    g_pendingEditor.selDirty = true;
}

void PushEditorStatus(const char* json) {
    if (!json) return;
    g_pendingEditor.statusJson  = json;
    g_pendingEditor.statusDirty = true;
}

void ProcessInput() {
    UIInputEvent ev;

    // Drain every frame, even in Display mode, or events pile up.
    while (UIInput::Dequeue(ev)) {
        if (!g_view) continue;

        // Relative-mode mouse coordinates are meaningless; drop them.
        if (ev.mouse_is_relative &&
            (ev.type == UIInputType::MouseMove ||
             ev.type == UIInputType::MouseDown ||
             ev.type == UIInputType::MouseUp   ||
             ev.type == UIInputType::Scroll)) {
            continue;
        }

        if (g_interactiveLevel == UI::InteractiveLevel::Display) continue;

        switch (ev.type) {
        case UIInputType::KeyDown: {
            // The Win32 constructor does NOT fill key_identifier; without it DOM
            // e.key is "Unidentified".
            ultralight::KeyEvent ke(ultralight::KeyEvent::kType_RawKeyDown,
                                    ev.wparam, ev.lparam, ev.is_system_key);
            ultralight::GetKeyIdentifierFromVirtualKeyCode(ke.virtual_key_code,
                                                           ke.key_identifier);
            g_view->FireKeyEvent(ke);
            break;
        }
        case UIInputType::KeyUp: {
            ultralight::KeyEvent ke(ultralight::KeyEvent::kType_KeyUp,
                                    ev.wparam, ev.lparam, ev.is_system_key);
            ultralight::GetKeyIdentifierFromVirtualKeyCode(ke.virtual_key_code,
                                                           ke.key_identifier);
            g_view->FireKeyEvent(ke);
            break;
        }
        case UIInputType::Char: {
            ultralight::KeyEvent ke(ultralight::KeyEvent::kType_Char,
                                    ev.wparam, ev.lparam, false);
            g_view->FireKeyEvent(ke);
            break;
        }
        case UIInputType::MouseMove:
        case UIInputType::MouseDown:
        case UIInputType::MouseUp: {
            ultralight::MouseEvent me;
            me.type = (ev.type == UIInputType::MouseMove) ? ultralight::MouseEvent::kType_MouseMoved
                    : (ev.type == UIInputType::MouseDown) ? ultralight::MouseEvent::kType_MouseDown
                                                          : ultralight::MouseEvent::kType_MouseUp;
            const float inv = (g_deviceScale > 0.0f) ? (1.0f / g_deviceScale) : 1.0f;
            me.x      = (int)(ev.mouse_x * inv);
            me.y      = (int)(ev.mouse_y * inv);
            me.button = (ultralight::MouseEvent::Button)ev.mouse_button;
            g_view->FireMouseEvent(me);
            break;
        }
        case UIInputType::Scroll: {
            ultralight::ScrollEvent se;
            se.type    = ultralight::ScrollEvent::kType_ScrollByPixel;
            se.delta_x = ev.scroll_delta_x;
            se.delta_y = ev.scroll_delta_y;
            g_view->FireScrollEvent(se);
            break;
        }
        }
    }
}

void SetInteractiveLevel(InteractiveLevel level) {
    g_interactiveLevel = level;
}

InteractiveLevel GetInteractiveLevel() {
    return g_interactiveLevel;
}

bool IsModalActive() {
    return g_interactiveLevel == InteractiveLevel::Modal;
}

void ShowPageDeferred(const char* name) {
    if (name) g_deferredPage = name;
}

void SetCurtain(bool visible) {
    if (!g_view) return;
    // Main loop only, so a direct EvaluateScript can't re-enter script.
    g_view->EvaluateScript(ultralight::String(visible ? "Curtain.show()" : "Curtain.hide()"));
}

#if defined(_DEBUG)
void SetFloodPanelVisible(bool visible) {
    if (!g_view) return;
    // Same main-loop-only contract as SetCurtain (direct EvaluateScript).
    g_view->EvaluateScript(ultralight::String(
        visible ? "FloodPanel.show()" : "FloodPanel.hide()"));
}
#endif

void ShowPage(const char* name) {
    if (!g_view || !name) return;
    // Minimal escaping to guard against stray quotes.
    std::string js = "Router.show('";
    for (const char* p = name; *p; ++p) {
        if (*p == '\'' || *p == '\\') js += '\\';
        js += *p;
    }
    js += "')";
    g_view->EvaluateScript(ultralight::String(js.c_str()));
}

void ReloadView() {
    if (!g_view) return;
    g_view->Reload();
}

void ReloadStyles(const char* relPath) {
    if (!g_view || !relPath) return;
    std::string js = "window.reloadCSS && window.reloadCSS('";
    for (const char* p = relPath; *p; ++p) {
        if (*p == '\'' || *p == '\\') js += '\\';
        js += *p;
    }
    js += "')";
    g_view->EvaluateScript(ultralight::String(js.c_str()));
}

}  // namespace UI
