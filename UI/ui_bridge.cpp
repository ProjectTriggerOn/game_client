#include "ui_bridge.h"
#include "ui_manager.h"
#include "ui_policy.h"
#include "config.h"
#include "scene.h"
#include "game.h"
#include "impact_fx.h"
#include "display_manager.h"
#include "audio.h"
#include "i_network.h"   // INetwork::BeginRematch for game.nextMatch

#include <Ultralight/View.h>
#include <AppCore/JSHelpers.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string>

#if defined(_DEBUG)
#include "enet_client_network.h"   // flood debug control (Debug builds only)
#include <cstdio>                  // snprintf for the stats JSON
// Null on the mock network, so every use is null-guarded.
extern ENetClientNetwork* g_pFloodNet;
#endif

#ifdef EDITOR_ENABLED
// Editor sources are not built in Release; unguarded calls fail the link.
#include "scene_editor.h"
#include "editor_input.h"
#endif

// File scope, not in the anonymous namespace: an `extern` there would name a
// different, never-defined variable.
extern INetwork* g_pNetwork;

namespace {

using namespace ultralight;

// Curtain gate for game.nextMatch (see SceneTransition_Reload). A plain function
// pointer polling global state, which is the contract scene.h documents. True
// when the rematch handshake has settled - connected, refused or timed out - so
// a dead server lifts the curtain on a disconnected client instead of pinning it
// up until the transition's safety cap.
bool RematchSettled() {
    return !g_pNetwork || g_pNetwork->IsRematchSettled();
}

ultralight::View* g_bridgeView = nullptr;

// Call window.<fnName>(a, b) if defined. Looked up fresh each call so no stale
// JSFunction survives a navigation.
void CallJsFn2(const char* fnName, double a, double b) {
    if (!g_bridgeView) return;
    auto ctx = g_bridgeView->LockJSContext();
    SetJSContext(*ctx);
    JSObject global = JSGlobalObject();
    if (!global.HasProperty(fnName)) return;

    // Keep `auto`: operator[] returns a lazily-resolved JSPropertyValue, and
    // slicing it into a plain JSValue yields an empty value ("not a function").
    auto prop = global[fnName];
    if (!prop.IsFunction()) return;

    JSFunction fn = prop.ToFunction();
    if (!fn.IsValid()) return;

    JSArgs args;
    args.push_back(JSValue(a));
    args.push_back(JSValue(b));
    fn(args);
}

// Same keep-`auto` rule as CallJsFn2.
void CallJsFn1(const char* fnName, double a) {
    if (!g_bridgeView) return;
    auto ctx = g_bridgeView->LockJSContext();
    SetJSContext(*ctx);
    JSObject global = JSGlobalObject();
    if (!global.HasProperty(fnName)) return;
    auto prop = global[fnName];
    if (!prop.IsFunction()) return;
    JSFunction fn = prop.ToFunction();
    if (!fn.IsValid()) return;
    JSArgs args;
    args.push_back(JSValue(a));
    fn(args);
}

void CallJsFn4(const char* fnName, double a, double b, double c, double d) {
    if (!g_bridgeView) return;
    auto ctx = g_bridgeView->LockJSContext();
    SetJSContext(*ctx);
    JSObject global = JSGlobalObject();
    if (!global.HasProperty(fnName)) return;
    auto prop = global[fnName];
    if (!prop.IsFunction()) return;
    JSFunction fn = prop.ToFunction();
    if (!fn.IsValid()) return;
    JSArgs args;
    args.push_back(JSValue(a));
    args.push_back(JSValue(b));
    args.push_back(JSValue(c));
    args.push_back(JSValue(d));
    fn(args);
}

void CallJsFnStr(const char* fnName, const char* s) {
    if (!g_bridgeView || !s) return;
    auto ctx = g_bridgeView->LockJSContext();
    SetJSContext(*ctx);
    JSObject global = JSGlobalObject();
    if (!global.HasProperty(fnName)) return;
    auto prop = global[fnName];
    if (!prop.IsFunction()) return;
    JSFunction fn = prop.ToFunction();
    if (!fn.IsValid()) return;
    JSArgs args;
    args.push_back(JSValue(String(s)));
    fn(args);
}

std::string JSValueToStdString(const JSValue& v) {
    String s = ((JSValue&)v).ToString();
    return std::string(s.utf8().data());
}

// The JSHelpers accessors are non-const; casting args[i] directly would trip
// C4238 (rvalue used as lvalue), so callers go through these helpers.
int JSValueToInt(const JSValue& v) {
    return (int)((JSValue&)v).ToNumber();
}

#ifdef EDITOR_ENABLED
// Guarded because only the editor bindings use them; Release would warn C4505.
bool JSValueToBool(const JSValue& v) {
    return ((JSValue&)v).ToBoolean();
}

float JSValueToFloat(const JSValue& v) {
    return (float)((JSValue&)v).ToNumber();
}
#endif // EDITOR_ENABLED

// Numbers go in as floats; Config::Set preserves integer-ness of existing keys.
ConfigValue JSValueToConfigValue(const JSValue& v) {
    JSValue& mv = (JSValue&)v;   // JSHelpers accessors are non-const
    if (mv.IsBoolean()) return ConfigValue(mv.ToBoolean());
    if (mv.IsNumber())  return ConfigValue(mv.ToNumber());
    if (mv.IsString())  return ConfigValue(JSValueToStdString(v));
    return {};
}

void DebugLog(const char* prefix, const std::string& text) {
    std::string line = prefix;
    line += text;
    line += "\n";
    OutputDebugStringA(line.c_str());
}

}  // namespace

namespace UI {
namespace Bridge {

void Register(ultralight::View* view) {
    if (!view) return;
    g_bridgeView = view;

    auto ctx = view->LockJSContext();
    SetJSContext(*ctx);

    JSValue gameVal = JSEval("window.game = window.game || {}; window.game");
    JSObject game = gameVal.ToObject();

    // Menu verbs change GameState only; UIPolicy_Apply derives the page and
    // input level from it. Never touch the Router or InteractiveLevel here.

    game["resume"] = (JSCallback)[](const JSObject&, const JSArgs&) {
        DebugLog("[UI:bridge] game.resume", "");
        Game_SetState(PLAY);
    };

    game["openSettings"] = (JSCallback)[](const JSObject&, const JSArgs&) {
        DebugLog("[UI:bridge] game.openSettings", "");
        Game_SetState(SETTING);
    };

    game["backToPause"] = (JSCallback)[](const JSObject&, const JSArgs&) {
        DebugLog("[UI:bridge] game.backToPause", "");
        Game_SetState(PAUSE);
    };

    // Page preview for the ui_test sandbox. Does not touch GameState; in
    // SCENE_GAME the policy would override it next frame anyway.
    game["setState"] = (JSCallback)[](const JSObject&, const JSArgs& args) {
        if (args.empty()) return;
        const std::string name = JSValueToStdString(args[0]);
        DebugLog("[UI:bridge] game.setState (sandbox preview) ", name);
        UI::ShowPageDeferred(name.c_str());
    };

    game["quit"] = (JSCallback)[](const JSObject&, const JSArgs&) {
        DebugLog("[UI:bridge] game.quit", "");
        PostQuitMessage(0);
    };

    game["startLocalGame"] = (JSCallback)[](const JSObject&, const JSArgs&) {
        DebugLog("[UI:bridge] game.startLocalGame", "");
        // Masked transition: the loading curtain covers the screen, the swap to
        // SCENE_GAME (and its heavy Game_Initialize) happens while black, then the
        // game is revealed. Game_Initialize sets GameState=PLAY and re-arms the
        // mock session; UIPolicy_Apply derives the HUD page + level.
        SceneTransition_To(SCENE_GAME);
    };

    game["nextMatch"] = (JSCallback)[](const JSObject&, const JSArgs&) {
        DebugLog("[UI:bridge] game.nextMatch", "");
        // Leave the finished match and join a fresh one on the same server.
        // The handshake is asynchronous (see INetwork::BeginRematch), so the
        // curtain-up hold is gated on it rather than on a fixed time: the
        // player never sees a half-connected world, and the frame loop keeps
        // pumping the window and audio throughout.
        //
        // Kicked off HERE rather than at the swap because the world is already
        // frozen on the result screen - dropping the peer during the cover fade
        // changes nothing on screen. Scene_Reload's Game_Finalize +
        // Game_Initialize then rebuilds every client-side match tracker
        // (scoreboard, kill-feed dedup, audio state) behind the black frame.
        if (g_pNetwork) g_pNetwork->BeginRematch();
        SceneTransition_Reload(&RematchSettled);
    };

    game["returnToTitle"] = (JSCallback)[](const JSObject&, const JSArgs&) {
        DebugLog("[UI:bridge] game.returnToTitle", "");
        // TODO(lobby): network teardown when leaving a live game.
        SceneTransition_To(SCENE_TITLE);
    };

    game["getConfig"] = (JSCallbackWithRetval)[](const JSObject&, const JSArgs& args) -> JSValue {
        if (args.empty()) return JSValue(JSValueNullTag{});
        const std::string key = JSValueToStdString(args[0]);
        const ConfigValue v = Config::GetInstance().Get(key);
        switch (v.type) {
        case ConfigValue::Type::Bool:   return JSValue(v.b);
        case ConfigValue::Type::Int:    return JSValue((double)v.i);
        case ConfigValue::Type::Float:  return JSValue(v.f);
        case ConfigValue::Type::String: return JSValue(v.s.c_str());
        default:                        return JSValue(JSValueNullTag{});
        }
    };

    game["setConfig"] = (JSCallback)[](const JSObject&, const JSArgs& args) {
        if (args.size() < 2) return;
        const std::string key = JSValueToStdString(args[0]);
        const ConfigValue val = JSValueToConfigValue(args[1]);
        if (val.IsNone()) return;
        Config::GetInstance().Set(key, val);   // fires subscribers (realtime keys apply now)
    };

    game["saveConfig"] = (JSCallback)[](const JSObject&, const JSArgs&) {
        const bool ok = Config::GetInstance().SaveToFile();
        DebugLog("[UI:bridge] game.saveConfig ", ok ? "ok" : "FAILED");
    };

    // Display apply/confirm/revert only STAGE a request; Display::Update applies
    // it on the main loop (touching the window inside a JS callback would pump
    // messages and re-enter WndProc).

    game["getDisplayInfo"] = (JSCallbackWithRetval)[](const JSObject&, const JSArgs&) -> JSValue {
        const std::string json = Display::GetInfoJson();
        return JSValue(json.c_str());
    };

    game["applyDisplaySettings"] = (JSCallback)[](const JSObject&, const JSArgs& args) {
        if (args.size() < 4) return;
        const std::string m = JSValueToStdString(args[0]);
        Display::Mode mode = (m == "borderless") ? Display::Mode::Borderless
                           : (m == "exclusive")  ? Display::Mode::Exclusive
                                                 : Display::Mode::Windowed;
        const int w   = JSValueToInt(args[1]);
        const int h   = JSValueToInt(args[2]);
        const int mon = JSValueToInt(args[3]);
        DebugLog("[UI:bridge] game.applyDisplaySettings ", m);
        Display::RequestApply(mode, w, h, mon);
    };

    game["confirmDisplaySettings"] = (JSCallback)[](const JSObject&, const JSArgs&) {
        DebugLog("[UI:bridge] game.confirmDisplaySettings", "");
        Display::RequestConfirm();
    };

    game["revertDisplaySettings"] = (JSCallback)[](const JSObject&, const JSArgs&) {
        DebugLog("[UI:bridge] game.revertDisplaySettings", "");
        Display::RequestRevert();
    };

    game["getPlayerList"] = (JSCallbackWithRetval)[](const JSObject&, const JSArgs&) -> JSValue {
        // TODO(lobby): fill from server snapshot
        return JSEval("[]");
    };

    game["getVersion"] = (JSCallbackWithRetval)[](const JSObject&, const JSArgs&) -> JSValue {
        return JSValue(__DATE__ " " __TIME__);
    };

    // router.js boots (including after a hot reload) onto the page for the
    // current state; UIPolicy's trackers survive a reload and would not re-push.
    game["getBootPage"] = (JSCallbackWithRetval)[](const JSObject&, const JSArgs&) -> JSValue {
        return JSValue(UIPolicy_DerivePage());
    };

    // Called from router.js's delegated button listener, so JS-only navigations
    // click too.
    game["uiClick"] = (JSCallback)[](const JSObject&, const JSArgs&) {
        Audio_PlayOneShot(SoundId::UiClick);
    };

    game["log"] = (JSCallback)[](const JSObject&, const JSArgs& args) {
        if (args.empty()) return;
        DebugLog("[UI:js] ", JSValueToStdString(args[0]));
    };

#if defined(_DEBUG)
    // Flood debug: a stress tool, must stay out of Release.
    // game.setFloodDebug(on:bool, ratePerSec:int, mode:int)  mode 0=valid 1=junk 2=oversized
    game["setFloodDebug"] = (JSCallback)[](const JSObject&, const JSArgs& args) {
        if (!g_pFloodNet || args.size() < 3) return;
        const bool on   = JSValueToInt(args[0]) != 0;
        const int  rate = JSValueToInt(args[1]);
        const int  mode = JSValueToInt(args[2]);
        g_pFloodNet->SetFloodDebug(on, rate, mode);
    };
    // game.getFloodStats() -> JSON the panel polls: {active, sendRate, snapMs, fxDecals, fxParticles}
    game["getFloodStats"] = (JSCallbackWithRetval)[](const JSObject&, const JSArgs&) -> JSValue {
        if (!g_pFloodNet) return JSValue("{\"active\":false,\"sendRate\":0,\"snapMs\":0}");
        char buf[128];
        int fxDecals = 0, fxParticles = 0;
        ImpactFx_DebugInfo(fxDecals, fxParticles);
        snprintf(buf, sizeof(buf), "{\"active\":%s,\"sendRate\":%.0f,\"snapMs\":%.1f,\"fxDecals\":%d,\"fxParticles\":%d}",
                 g_pFloodNet->IsFloodActive() ? "true" : "false",
                 g_pFloodNet->GetFloodSendRate(),
                 g_pFloodNet->GetFloodSnapIntervalMs(),
                 fxDecals, fxParticles);
        return JSValue(buf);
    };
#endif

#ifdef EDITOR_ENABLED
    // window.editor.* (level editor panels)
    JSValue edVal = JSEval("window.editor = window.editor || {}; window.editor");
    JSObject ed = edVal.ToObject();

    // setTextFocus gates EVERY editor hotkey, so typing into a field doesn't
    // also trigger tools or undo the map.
    ed["setTextFocus"] = (JSCallback)[](const JSObject&, const JSArgs& args) {
        if (args.empty()) return;
        EditorInput_SetTextFocus(JSValueToBool(args[0]));
    };
    ed["setPointerCapture"] = (JSCallback)[](const JSObject&, const JSArgs& args) {
        if (args.empty()) return;
        EditorInput_SetPointerCapture(JSValueToBool(args[0]));
    };

    // Called once the editor markup exists: router.js injects it after
    // OnDOMReady, so earlier pushes landed in an empty page and are deduped.
    ed["refresh"] = (JSCallback)[](const JSObject&, const JSArgs&) { SceneEditor_RequestRepublish(); };

    ed["setTool"] = (JSCallback)[](const JSObject&, const JSArgs& args) {
        if (args.empty()) return;
        const std::string t = JSValueToStdString(args[0]);
        SceneEditor_SetTool(t == "move" ? 1 : t == "rotate" ? 2 : t == "scale" ? 3 : 0);
    };
    ed["setSnap"] = (JSCallback)[](const JSObject&, const JSArgs& args) {
        if (args.empty()) return;
        SceneEditor_SetSnap(JSValueToBool(args[0]));
    };
    ed["undo"]            = (JSCallback)[](const JSObject&, const JSArgs&) { SceneEditor_Undo(); };
    ed["redo"]            = (JSCallback)[](const JSObject&, const JSArgs&) { SceneEditor_Redo(); };
    ed["deleteSelection"] = (JSCallback)[](const JSObject&, const JSArgs&) { SceneEditor_DeleteSelection(); };
    ed["save"]            = (JSCallback)[](const JSObject&, const JSArgs&) { SceneEditor_Save(); };
    ed["reload"]          = (JSCallback)[](const JSObject&, const JSArgs&) { SceneEditor_Reload(); };

    // Inspector commit. field: "pos" | "rot" (DEGREES) | "scale" | "cmin" | "cmax".
    ed["setTransform"] = (JSCallback)[](const JSObject&, const JSArgs& args) {
        if (args.size() < 4) return;
        const std::string field = JSValueToStdString(args[0]);
        SceneEditor_SetTransform(field.c_str(),
                                 JSValueToFloat(args[1]),
                                 JSValueToFloat(args[2]),
                                 JSValueToFloat(args[3]));
    };
    ed["setColliderGround"] = (JSCallback)[](const JSObject&, const JSArgs& args) {
        if (args.empty()) return;
        SceneEditor_SetColliderGround(JSValueToBool(args[0]));
    };

    DebugLog("[UI:bridge] editor.* registered", "");
#endif // EDITOR_ENABLED

    DebugLog("[UI:bridge] game.* registered", "");
}

void Unbind() {
    g_bridgeView = nullptr;
}

void PushHealth(int current, int maxHp) {
    CallJsFn2("onHealthChanged", (double)current, (double)maxHp);
}

void PushAmmo(int current, int reserve) {
    CallJsFn2("onAmmoChanged", (double)current, (double)reserve);
}

void PushDamageFlash() {
    if (!g_bridgeView) return;
    // Only called from UI::Render's flush, so EvaluateScript is safe here.
    g_bridgeView->EvaluateScript("window.GameHUD && GameHUD.onDamage && GameHUD.onDamage();");
}

void PushScores(int red, int blue) {
    CallJsFn2("onScoresChanged", (double)red, (double)blue);
}

void PushMatchTimer(float secondsRemaining) {
    CallJsFn1("onMatchTimerChanged", (double)secondsRemaining);
}

void PushMatchPhase(int matchState, float seconds) {
    CallJsFn2("onMatchPhaseChanged", (double)matchState, (double)seconds);
}

void PushKillFeed(int killerId, int victimId, int killerTeam, int victimTeam) {
    CallJsFn4("onKillFeed", (double)killerId, (double)victimId,
              (double)killerTeam, (double)victimTeam);
}

void PushScoreboard(const char* json) {
    CallJsFnStr("onScoreboardData", json);
}

void PushScoreboardVisible(bool visible) {
    CallJsFn1("onScoreboardVisible", visible ? 1.0 : 0.0);
}

void PushMatchResult(const char* json) {
    CallJsFnStr("onMatchResult", json);
}

void PushDisplayRevertTick(int secondsLeft) {
    CallJsFn1("onDisplayRevertTick", (double)secondsLeft);
}

void PushEditorLayout(const char* json) {
    CallJsFnStr("onEditorLayout", json);
}

void PushEditorSelection(const char* json) {
    CallJsFnStr("onEditorSelection", json);
}

void PushEditorStatus(const char* json) {
    CallJsFnStr("onEditorStatus", json);
}

}  // namespace Bridge
}  // namespace UI
