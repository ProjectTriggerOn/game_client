#pragma once
#include <cstdint>

// WndProc (producer) → UI::ProcessInput (consumer). Both ends are on the main
// thread today, but the queue is SPSC-safe anyway.

enum class UIInputType : uint8_t {
    KeyDown,    // WM_KEYDOWN / WM_SYSKEYDOWN
    KeyUp,      // WM_KEYUP / WM_SYSKEYUP
    Char,       // WM_CHAR
    MouseMove,
    MouseDown,
    MouseUp,
    Scroll,     // WM_MOUSEWHEEL / WM_MOUSEHWHEEL (coordinates already client-area)
};

struct UIInputEvent {
    UIInputType type;
    bool        is_system_key;      // true for WM_SYSKEY* (Ultralight KeyEvent needs it)
    bool        mouse_is_relative;  // mouse mode at enqueue time; consumer drops RELATIVE MouseMoves
    uint8_t     mouse_button;       // maps to ultralight::MouseEvent::Button (1=L 2=M 3=R)

    // Raw Win32 params, so KeyEvent's Win32 constructor does the VK→GK mapping.
    uintptr_t   wparam;
    intptr_t    lparam;

    int16_t     mouse_x;
    int16_t     mouse_y;
    int16_t     scroll_delta_x;     // pixels
    int16_t     scroll_delta_y;     // pixels
};

namespace UIInput {

// Called by WndProc. When full (256 events), drops the event and bumps a counter.
void Enqueue(const UIInputEvent& ev);

// Called by UI::ProcessInput. Returns false when empty.
bool Dequeue(UIInputEvent& out);

void Clear();

}  // namespace UIInput
