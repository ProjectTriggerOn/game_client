// Standalone unit test for Core/frame_capture_args.h (not in the vcxproj).
// Build+run from the repo root:
//   cmd /c "tools\cl_test.cmd Game\tests\test_frame_capture_args.cpp ^
//           Core\frame_capture_args.cpp /Fe:_test_frame_capture_args.exe"
//   _test_frame_capture_args.exe
// Pure parsing and row conversion: no D3D device or window needed.
#include "../../Core/frame_capture_args.h"
#include <cstdint>
#include <cstdio>

static int g_fail = 0;
#define CHECK(cond, msg) do { if (!(cond)) { std::printf("FAIL: %s\n", msg); ++g_fail; } } while (0)

int main()
{
    // empty command line: no capture, no scene override
    auto a = FrameCapture_ParseArgs("");
    CHECK(a.ok && a.scene.empty() && a.capturePath.empty() && a.captureFrame == -1 && !a.tonemapPassthrough, "empty");

    // every switch at once
    auto b = FrameCapture_ParseArgs("--scene game --capture captures/x.png --capture-frame 120");
    CHECK(b.ok && b.scene == "game" && b.capturePath == "captures/x.png" && b.captureFrame == 120, "full");

    // quoted value keeps its spaces; --capture defaults to frame 300
    auto c = FrameCapture_ParseArgs("--capture \"captures/with space.png\"");
    CHECK(c.ok && c.capturePath == "captures/with space.png" && c.captureFrame == 300, "quoted path, default frame");

    // resize: frame + WxH
    auto d = FrameCapture_ParseArgs("--resize-at 150 1280x960");
    CHECK(d.ok && d.resizeFrame == 150 && d.resizeW == 1280 && d.resizeH == 960, "resize");

    // invalid values are rejected, not silently defaulted
    auto e = FrameCapture_ParseArgs("--capture-frame abc");
    CHECK(!e.ok, "bad frame number");

    auto f = FrameCapture_ParseArgs("--scene lobby");
    CHECK(!f.ok, "unknown scene");

    // tonemap selector
    auto g = FrameCapture_ParseArgs("--tonemap passthrough");
    CHECK(g.ok && g.tonemapPassthrough, "passthrough");

    auto h = FrameCapture_ParseArgs("--tonemap filmic");
    CHECK(!h.ok, "unknown tonemap mode");

    // capture intent survives a missing or unusable --capture value; main.cpp
    // uses it to take the stderr + non-zero exit path instead of a MessageBox.
    auto i = FrameCapture_ParseArgs("--capture --scene game");
    CHECK(!i.ok && i.captureRequested, "capture intent kept when --capture has no path");
    CHECK(i.scene == "game", "parsing continues after the bad --capture");

    auto j = FrameCapture_ParseArgs("--capture out.png --scene \"game");
    CHECK(!j.ok, "unterminated quote is rejected");
    CHECK(j.captureRequested && j.capturePath == "out.png",
          "tokens completed before the unterminated quote are preserved");

    // numeric overflow is rejected, not clamped (frame/width/height).
    auto k = FrameCapture_ParseArgs("--capture-frame 2147483648");
    CHECK(!k.ok, "frame number overflow is rejected");

    auto l = FrameCapture_ParseArgs("--resize-at 2147483648 1280x960");
    CHECK(!l.ok, "resize frame overflow is rejected");

    auto m = FrameCapture_ParseArgs("--resize-at 150 2147483648x960");
    CHECK(!m.ok, "resize width overflow is rejected");

    auto n = FrameCapture_ParseArgs("--resize-at 150 1280x2147483648");
    CHECK(!n.ok, "resize height overflow is rejected");

    auto maxFrame = FrameCapture_ParseArgs("--capture-frame 2147483647");
    CHECK(maxFrame.ok && maxFrame.captureFrame == 2147483647, "INT_MAX frame is accepted");

    // the D3D log self-test switch (injection is Debug-only).
    auto w = FrameCapture_ParseArgs("--capture-test-warning");
    CHECK(w.ok && w.testWarning, "capture-test-warning parses");

    // RGBA8 -> BGRA8 row conversion, forcing alpha opaque
    const uint8_t src[8] = { 10, 20, 30, 0,   200, 100, 50, 7 };
    uint8_t dst[8] = {};
    FrameCapture_RgbaRowToBgra(src, dst, 2);
    CHECK(dst[0] == 30 && dst[1] == 20 && dst[2] == 10 && dst[3] == 255 &&
          dst[4] == 50 && dst[5] == 100 && dst[6] == 200 && dst[7] == 255, "rgba -> bgra, opaque");

    std::printf(g_fail ? "\n%d FAILED\n" : "\nALL PASSED\n", g_fail);
    return g_fail ? 1 : 0;
}
