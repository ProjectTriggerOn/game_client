#pragma once
#ifndef SCENE_EDITOR_H
#define SCENE_EDITOR_H

// In-engine level editor scene (config.toml [debug] start_scene = "editor",
// usually set in the gitignored user_settings.toml). No gameplay or networking
// runs here; the main loop gates both to SCENE_GAME.

void SceneEditor_Initialize();
void SceneEditor_Finalize();
void SceneEditor_Update(double elapsed_time);
void SceneEditor_Draw();

// Bridge entry points (UI/ui_bridge.cpp, EDITOR_ENABLED only). Called from
// inside a JS callback, so they only mutate editor state: no D3D work, no page
// navigation, no window poking.

void SceneEditor_SetTool(int tool);      // 0 Select, 1 Move, 2 Rotate, 3 Scale
void SceneEditor_SetSnap(bool on);
void SceneEditor_Undo();
void SceneEditor_Redo();
void SceneEditor_DeleteSelection();
void SceneEditor_Save();
void SceneEditor_Reload();

// Re-push selection and status next Update even if unchanged. OnDOMReady's
// re-arm can fire before router.js has injected the editor panel markup, and
// that push is lost; both publishers dedupe on content, so nothing resends it.
// Call once the panel exists (editor.js PageEditor.onEnter).
void SceneEditor_RequestRepublish();

// field: "pos" | "rot" (DEGREES) | "scale" | "cmin" | "cmax".
// Commits ONE undoable command through the same stack the gizmo uses.
void SceneEditor_SetTransform(const char* field, float x, float y, float z);
void SceneEditor_SetColliderGround(bool isGround);

#endif
