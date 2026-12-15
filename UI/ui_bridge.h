#pragma once

namespace ultralight { class View; }

namespace UI {
namespace Bridge {

// Bind the `game.*` API into the View's JS context and remember the view for
// the push helpers. Must be called from OnDOMReady: the JSContext resets on
// every navigation.
void Register(ultralight::View* view);

// Forget the cached view (call on Finalize). Push helpers become no-ops.
void Unbind();

// C++ → JS push. Each fetches window.on*Changed fresh and calls it;
// no-op if the handler isn't defined (e.g. HUD page not loaded).
void PushHealth(int current, int maxHp);
void PushAmmo(int current, int reserve);
// Damage vignette pulse → window.GameHUD.onDamage() (fire-and-forget; the CSS
// transition owns the fade-out). No-op until the HUD defines the handler.
void PushDamageFlash();

void PushScores(int red, int blue);
void PushMatchTimer(float secondsRemaining);
// Pre-match phase banner → window.onMatchPhaseChanged(matchState, seconds).
// matchState is a MatchState:: value; seconds is that phase's clock (the
// COUNTDOWN's 3..0, and otherwise just the match timer).
void PushMatchPhase(int matchState, float seconds);
// Connection-error banner -> window.onConnectionError(reason), a
// DisconnectReason:: value (0 hides it).
void PushConnectionError(int reason);
void PushKillFeed(int killerId, int victimId, int killerTeam, int victimTeam);
void PushScoreboard(const char* json);
void PushScoreboardVisible(bool visible);
void PushMatchResult(const char* json);

// Display-settings revert countdown → window.onDisplayRevertTick(secondsLeft).
void PushDisplayRevertTick(int secondsLeft);

// Editor pushes; each takes a JSON string the page JSON.parses.
void PushEditorLayout(const char* json);
void PushEditorSelection(const char* json);
void PushEditorStatus(const char* json);

}  // namespace Bridge
}  // namespace UI
