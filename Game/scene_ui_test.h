#pragma once
#ifndef SCENE_UI_TEST_H
#define SCENE_UI_TEST_H

// UI development sandbox (config.toml [debug] start_scene = "ui_test"): no
// gameplay and no 3D, the cursor is free and all input goes to Ultralight.
// F5-F8 switch pages.

void UITest_Initialize();
void UITest_Finalize();
void UITest_Update(double elapsed_time);
void UITest_Draw();

#endif
