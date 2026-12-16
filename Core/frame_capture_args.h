#ifndef FRAME_CAPTURE_ARGS_H
#define FRAME_CAPTURE_ARGS_H

#include <cstdint>
#include <string>

// Command-line options for deterministic frame capture. Parsed by main.cpp
// before Config loads, so a run selects its scene from the command line.
// Free of D3D/window dependencies so the parser and pixel conversion stay
// unit-testable (Game/tests/test_frame_capture_args.cpp).
struct FrameCaptureOptions
{
    std::string scene;              // --scene game|title|editor; empty = config default
    std::string capturePath;        // --capture <path>; empty = capture mode off
    int captureFrame = -1;          // --capture-frame <N>; 300 when --capture is given alone
    int resizeFrame = -1;           // --resize-at <N> <W>x<H>; -1 = resize never happens
    int resizeW = 0;                // client width after the resize
    int resizeH = 0;                // client height after the resize
    bool tonemapPassthrough = false; // --tonemap passthrough: bypass exposure/ACES/sRGB encode (Shaders/tonemap_ps.hlsl)
    bool testWarning = false;       // --capture-test-warning (Debug only: queue a known warning)
    bool captureRequested = false;  // --capture appeared, even if its value was missing/invalid
    bool ok = true;                 // false = invalid command line
};

// Parse WinMain's lpCmdLine (without the program name). Double quotes group
// values with spaces; unknown switches and their values are ignored. Any
// malformed value for a known switch sets ok=false.
FrameCaptureOptions FrameCapture_ParseArgs(const char* cmdLine);

// Convert one row of RGBA8 swap-chain pixels (R8G8B8A8_UNORM) to the BGRA8
// layout WIC encodes: swap R and B and force alpha opaque (the swap chain has
// no meaningful alpha). Both pointers address width * 4 bytes, non-overlapping.
void FrameCapture_RgbaRowToBgra(const uint8_t* srcRgba, uint8_t* dstBgra, unsigned int width);

#endif // FRAME_CAPTURE_ARGS_H
