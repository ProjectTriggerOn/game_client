#pragma once
#ifndef MOUSE_POLICY_H
#define MOUSE_POLICY_H

// Single owner of the hardware cursor state (mode, visibility, MSLogger UI
// flag). Nothing else may call Mouse_SetMode / Mouse_SetVisible /
// MSLogger_SetUIMode directly, except the WM_CLOSE handler, which runs a modal
// MessageBox while the frame loop is blocked.
//
// Everything else changes state (scene, GameState, debug-cam flag, UI modal
// level) and this derives the cursor from it once per frame. The setters are
// idempotent, so reapplying every frame is free and a direct mutation
// self-heals on the next frame.
//
//   scene != SCENE_GAME                    → free cursor (ABSOLUTE + visible)
//   scene == SCENE_GAME:
//     Game_WantsUICursor() (settings/debug) → free cursor
//     UI::IsModalActive()  (pause)          → free cursor
//     otherwise (gameplay)                  → RELATIVE + hidden
void MousePolicy_Apply();

#endif
