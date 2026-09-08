#pragma once
#ifndef SCENE_H
#define SCENE_H
#include <cstdint>

void Scene_Initialize();
void Scene_Finalize();

void Scene_Update(double elapsed_time);
void Scene_Draw();
void Scene_Refresh();


enum scene : std::uint8_t
{
	SCENE_TITLE,
	SCENE_GAME,
	SCENE_RESULT,
	SCENE_UI_TEST,   // isolated UI dev scene: no gameplay, no 3D, Ultralight UI only
	SCENE_EDITOR,    // in-engine level editor: free-fly camera, renders an EditorMap
	SCENE_MAX
};

void Scene_Change(scene scene);

// Re-enter the CURRENT scene: Scene_Refresh runs Finalize+Initialize on it at
// end of frame, exactly as it would for a real swap. Scene_Change cannot express
// this - it compares current against next and a same-scene request is a no-op.
// Used by the result screen's NEXT MATCH, which rebuilds the game scene in place.
void Scene_Reload();

scene Scene_GetCurrent();

// Call before Scene_Initialize (after main.cpp reads config) to set the boot
// scene. Calls after that are ignored.
void Scene_SetBootScene(scene scene);

void Restart_Game();

// Masked scene transition for user-facing switches (PLAY, return-to-title):
// fade the loading curtain in, swap to `target` while fully black so the init
// hitch is hidden, hold a minimum time, fade out. No-op while one is running.
// `ready`, if given, is polled during the hold; the curtain lifts once it is
// true and the minimum hold has elapsed (a safety cap forces the reveal).
// nullptr means a time-based hold, which is right while scene init is
// synchronous; pass a predicate for a scene that loads asynchronously.
void SceneTransition_To(scene target, bool (*ready)() = nullptr);

// Same transition, re-entering the current scene (see Scene_Reload). The
// caller has usually started something asynchronous (a rematch handshake), so
// pass a `ready` that waits for it to settle.
void SceneTransition_Reload(bool (*ready)() = nullptr);

// Advance the transition state machine; call once per frame from the main loop.
void SceneTransition_Update(double elapsed_time);

// True while a masked transition is in progress (curtain up). Gameplay input is
// neutralized during this window (see input_producer.cpp).
bool SceneTransition_IsActive();



#endif