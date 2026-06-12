#include "scene_ui_test.h"

#include "key_logger.h"
#include "mouse.h"
#include "ui_manager.h"

void UITest_Initialize()
{
    // UI test environment: free + visible cursor, UI consumes all input
    Mouse_SetMode(MOUSE_POSITION_MODE_ABSOLUTE);
    Mouse_SetVisible(true);
    UI::SetInteractiveLevel(UI::InteractiveLevel::Interactive);

    // Note: the View's DOM is most likely not ready yet (LoadURL is async),
    // so do NOT call UI::ShowPage here — router.js shows the title page itself
    // once it finishes initializing. The proper "C++ waits for DOM ready, then
    // pushes state" flow needs the OnDOMReady callback.
}

void UITest_Finalize()
{
}

void UITest_Update(double elapsed_time)
{
    (void)elapsed_time;

    // Page-switch shortcuts (temporary, until game.setState drives pages)
    if (KeyLogger_IsTrigger(KK_F1)) UI::ShowPage("hud");
    if (KeyLogger_IsTrigger(KK_F2)) UI::ShowPage("title");
}

void UITest_Draw()
{
    // UI::Render runs from the main.cpp frame loop; the backdrop is just
    // Direct3D_Clear's color.
}
