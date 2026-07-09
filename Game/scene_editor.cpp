// In-engine level editor scene: load, render, edit and save an EditorMap.
// Includes editor_map.h -> map_io.h (std::fopen); silence C4996 under /sdl.
#define _CRT_SECURE_NO_WARNINGS

#include "scene_editor.h"

void SceneEditor_Initialize()
{
}

void SceneEditor_Finalize()
{
}

void SceneEditor_Update([[maybe_unused]] double elapsed_time)
{
}

void SceneEditor_Draw()
{
    // Until then the backdrop is Direct3D_Clear's color (like the ui_test scene).
}
