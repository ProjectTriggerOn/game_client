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

#endif
