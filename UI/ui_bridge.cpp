#include "ui_bridge.h"
#include "ui_manager.h"
#include "ui_policy.h"
#include "config.h"
#include "scene.h"
#include "game.h"

#include <Ultralight/View.h>
#include <AppCore/JSHelpers.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string>

namespace {

using namespace ultralight;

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

    game["log"] = (JSCallback)[](const JSObject&, const JSArgs& args) {
        if (args.empty()) return;
        DebugLog("[UI:js] ", JSValueToStdString(args[0]));
    };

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

void PushScores(int red, int blue) {
    CallJsFn2("onScoresChanged", (double)red, (double)blue);
}

void PushMatchTimer(float secondsRemaining) {
    CallJsFn1("onMatchTimerChanged", (double)secondsRemaining);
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

}  // namespace Bridge
}  // namespace UI
