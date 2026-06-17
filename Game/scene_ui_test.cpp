#include "scene_ui_test.h"

#include "key_logger.h"
#include "ui_manager.h"

void UITest_Initialize()
{
    // UIPolicy_Apply and MousePolicy_Apply set the input level and cursor. The
    // DOM may not be ready yet (LoadURL is async); router.js shows the title page
    // itself once it loads.
}

void UITest_Finalize()
{
}

void UITest_Update(double elapsed_time)
{
    (void)elapsed_time;

    // Page preview. UIPolicy_Apply only forces a page on entry for non-game
    // scenes, so these switches stick, including for in-game pages. F5-F8 rather
    // than F1-F4 because F1 is the in-game debug-collision toggle.
    if (KeyLogger_IsTrigger(KK_F5)) UI::ShowPage("title");
    if (KeyLogger_IsTrigger(KK_F6)) UI::ShowPage("hud");
    if (KeyLogger_IsTrigger(KK_F7)) UI::ShowPage("pause");
    if (KeyLogger_IsTrigger(KK_F8)) UI::ShowPage("settings");
}

void UITest_Draw()
{
    // UI::Render runs from the main.cpp frame loop; the backdrop is just
    // Direct3D_Clear's color.
}
