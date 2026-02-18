#pragma once
// Immediate-mode 2D widgets on Sprite_Draw + Font_Draw, with frame.png as the
// panel/button background. Draw calls go after Sprite_Begin() each frame.
#include <DirectXMath.h>

void Widget_Initialize();
void Widget_Finalize();

// Background frame with optional centered text. Position and size are in
// pixels from the top-left; text may be nullptr; bgColor tints frame.png;
// textScale 1.0 is the native 32px.
void Widget_DrawPanel(
    float x, float y, float w, float h,
    const wchar_t*               text      = nullptr,
    const DirectX::XMFLOAT4&    bgColor   = { 0.10f, 0.10f, 0.15f, 0.75f },
    const DirectX::XMFLOAT4&    textColor = { 1.0f,  1.0f,  1.0f,  1.0f  },
    float                        textScale = 1.0f);

// True on the frame the left button is released over it.
bool Widget_DrawButton(
    float x, float y, float w, float h,
    const wchar_t* label,
    float          textScale = 1.0f);

// Horizontal slider; returns the possibly updated value, which the caller
// stores. `label` is drawn centered over it. Clicking anywhere on the widget
// starts a drag; releasing ends it.
float Widget_DrawSlider(
    float x, float y, float w, float h,
    float value, float minVal, float maxVal,
    const wchar_t* label = nullptr);
