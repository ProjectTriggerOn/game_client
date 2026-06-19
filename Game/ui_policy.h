#pragma once
#ifndef UI_POLICY_H
#define UI_POLICY_H

// Single owner of the UI InteractiveLevel and active page, the same pattern as
// MousePolicy_Apply: nothing else may call UI::SetInteractiveLevel or push a
// state-driven page. SCENE_GAME is state-driven: page and level are a pure
// function of GameState, re-derived every frame and forced on each transition,
// so menus only change GameState. Other scenes are navigation-driven: the entry
// page and a fixed level are set once on scene entry, then JS owns sub-page
// navigation (Router.navigate/back).
// Call once per frame after Scene_Update, next to MousePolicy_Apply.
void UIPolicy_Apply();

// The page that should be active now: the GameState page for a state-driven
// scene, otherwise the scene's entry page. Backs game.getBootPage so a reload
// comes up on the right page. Returns a string literal.
const char* UIPolicy_DerivePage();

#endif
