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

}  // namespace Bridge
}  // namespace UI
