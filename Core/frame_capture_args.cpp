#include "frame_capture_args.h"

#include <charconv>
#include <vector>

namespace
{
    bool IsSpace(char c)
    {
        return c == ' ' || c == '\t' || c == '\r' || c == '\n';
    }

    // Split on whitespace; double quotes group a token. An unterminated quote
    // is malformed.
    bool Tokenize(const char* cmdLine, std::vector<std::string>& tokens)
    {
        tokens.clear();
        if (!cmdLine) return true;

        const char* p = cmdLine;
        while (*p)
        {
            while (IsSpace(*p)) ++p;
            if (!*p) break;

            std::string token;
            if (*p == '"')
            {
                ++p;
                while (*p && *p != '"') token += *p++;
                if (*p != '"') return false;   // unterminated quote
                ++p;
            }
            else
            {
                while (*p && !IsSpace(*p)) token += *p++;
            }
            tokens.push_back(std::move(token));
        }
        return true;
    }

    // Strict non-negative decimal integer consuming the whole string.
    // from_chars rejects overflow instead of clamping to INT_MAX (which would
    // make a capture wait for a frame that can never be reached). "abc", "12x",
    // "", "+1" and "-1" all fail.
    bool ParseNonNegativeInt(const std::string& text, int& out)
    {
        if (text.empty()) return false;

        int value = 0;
        const char* begin = text.data();
        const char* end = begin + text.size();
        const std::from_chars_result result = std::from_chars(begin, end, value, 10);
        if (result.ec != std::errc() || result.ptr != end) return false;
        if (value < 0) return false;

        out = value;
        return true;
    }

    // "WxH" with both sides positive.
    bool ParseSize(const std::string& text, int& width, int& height)
    {
        const size_t x = text.find('x');
        if (x == std::string::npos) return false;

        int w = 0, h = 0;
        if (!ParseNonNegativeInt(text.substr(0, x), w)) return false;
        if (!ParseNonNegativeInt(text.substr(x + 1), h)) return false;
        if (w <= 0 || h <= 0) return false;

        width = w;
        height = h;
        return true;
    }

    bool IsKnownScene(const std::string& scene)
    {
        if (scene == "game" || scene == "title") return true;
#ifdef EDITOR_ENABLED
        // The editor scene exists in Debug builds only (see scene.cpp);
        // accepting it in Release would silently boot the game instead.
        if (scene == "editor") return true;
#endif
        return false;
    }

    // True when the token is a switch rather than a value. Used to report a
    // missing value instead of swallowing the next option as one.
    bool LooksLikeSwitch(const std::string& token)
    {
        return token.size() >= 2 && token[0] == '-' && token[1] == '-';
    }
}

FrameCaptureOptions FrameCapture_ParseArgs(const char* cmdLine)
{
    FrameCaptureOptions options;

    std::vector<std::string> tokens;
    if (!Tokenize(cmdLine, tokens))
    {
        // An unterminated quote is malformed, but tokens completed before it
        // are still valid: keep them so capture intent and a parsed path survive
        // into the error report (main.cpp needs both to avoid a MessageBox).
        options.ok = false;
    }

    bool sawCapture = false;
    bool sawCaptureFrame = false;

    for (size_t i = 0; i < tokens.size(); ++i)
    {
        const std::string& token = tokens[i];

        if (token == "--scene")
        {
            if (i + 1 >= tokens.size() || LooksLikeSwitch(tokens[i + 1]))
            {
                options.ok = false;
                continue;
            }
            const std::string value = tokens[++i];
            if (IsKnownScene(value)) options.scene = value;
            else                     options.ok = false;
        }
        else if (token == "--capture")
        {
            // Record intent before validating the value: a scripted run that
            // forgot the path must still fail loudly, not open a dialog.
            options.captureRequested = true;
            if (i + 1 >= tokens.size() || LooksLikeSwitch(tokens[i + 1]))
            {
                options.ok = false;
                continue;
            }
            const std::string value = tokens[++i];
            if (value.empty()) options.ok = false;
            else
            {
                options.capturePath = value;
                sawCapture = true;
            }
        }
        else if (token == "--capture-frame")
        {
            if (i + 1 >= tokens.size() || LooksLikeSwitch(tokens[i + 1]))
            {
                options.ok = false;
                continue;
            }
            int frame = 0;
            if (ParseNonNegativeInt(tokens[++i], frame))
            {
                options.captureFrame = frame;
                sawCaptureFrame = true;
            }
            else
            {
                options.ok = false;
            }
        }
        else if (token == "--resize-at")
        {
            if (i + 2 >= tokens.size() ||
                LooksLikeSwitch(tokens[i + 1]) || LooksLikeSwitch(tokens[i + 2]))
            {
                options.ok = false;
                continue;
            }
            int frame = 0, width = 0, height = 0;
            const std::string frameText = tokens[++i];
            const std::string sizeText  = tokens[++i];
            if (ParseNonNegativeInt(frameText, frame) && ParseSize(sizeText, width, height))
            {
                options.resizeFrame = frame;
                options.resizeW = width;
                options.resizeH = height;
            }
            else
            {
                options.ok = false;
            }
        }
        else if (token == "--tonemap")
        {
            if (i + 1 >= tokens.size() || LooksLikeSwitch(tokens[i + 1]))
            {
                options.ok = false;
                continue;
            }
            const std::string value = tokens[++i];
            if (value == "passthrough") options.tonemapPassthrough = true;
            else                        options.ok = false;
        }
        else if (token == "--capture-test-warning")
        {
            // Parsed in every build so the standalone test covers it; only
            // Debug builds inject the warning (Core/frame_capture.cpp).
            options.testWarning = true;
        }
        // Unknown switches are ignored; their values are just more unknown tokens.
    }

    // --capture alone captures after 5 s at 60 fps, long enough for the scene
    // and its UI to settle.
    if (options.ok && sawCapture && !sawCaptureFrame)
        options.captureFrame = 300;

    return options;
}

void FrameCapture_RgbaRowToBgra(const uint8_t* srcRgba, uint8_t* dstBgra, unsigned int width)
{
    for (unsigned int x = 0; x < width; ++x)
    {
        const uint8_t* src = srcRgba + x * 4;
        uint8_t*       dst = dstBgra + x * 4;
        dst[0] = src[2];   // B
        dst[1] = src[1];   // G
        dst[2] = src[0];   // R
        dst[3] = 255;      // opaque
    }
}
