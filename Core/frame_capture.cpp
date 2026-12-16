#include "frame_capture.h"

#include "direct3d.h"
#include "debug_ostream.h"
#include "key_logger.h"

#include <d3d11sdklayers.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#pragma comment(lib, "windowscodecs.lib")

using Microsoft::WRL::ComPtr;

namespace
{
    HWND                g_hWnd = nullptr;
    FrameCaptureOptions g_options;
    bool                g_active = false;
    bool                g_hasInfoQueue = false;   // probed once in Initialize
    bool                g_error = false;
    bool                g_resizeFailed = false;   // --resize-at did not land
    bool                g_completed = false;      // PNG + D3D log both written this run

    void ReportError(const std::string& what)
    {
        // Only a capture RUN turns a failure into a non-zero process exit: an
        // F11 save failing during normal play is reported, not fatal.
        if (g_active) g_error = true;
        const std::string line = "[capture] " + what + "\n";
        OutputDebugStringA(line.c_str());
        std::fputs(line.c_str(), stderr);
        std::fflush(stderr);
    }

    // lpCmdLine is ANSI; convert once to the wide form the file APIs want.
    std::wstring Widen(const std::string& text)
    {
        if (text.empty()) return std::wstring();
        const int len = MultiByteToWideChar(CP_ACP, 0, text.c_str(), -1, nullptr, 0);
        if (len <= 0) return std::wstring();
        std::wstring wide(static_cast<size_t>(len), L'\0');
        MultiByteToWideChar(CP_ACP, 0, text.c_str(), -1, wide.data(), len);
        wide.resize(static_cast<size_t>(len - 1));   // drop the terminator
        return wide;
    }

    // Create the PNG's parent folder. Returns false only on a real filesystem
    // error; an already-existing directory is success.
    bool EnsureParentDirectory(const std::filesystem::path& path)
    {
        if (!path.has_parent_path()) return true;
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        return !ec;
    }

    const char* SeverityName(D3D11_MESSAGE_SEVERITY severity)
    {
        switch (severity)
        {
        case D3D11_MESSAGE_SEVERITY_CORRUPTION: return "CORRUPTION";
        case D3D11_MESSAGE_SEVERITY_ERROR:      return "ERROR";
        case D3D11_MESSAGE_SEVERITY_WARNING:    return "WARNING";
        default:                                return nullptr;   // INFO / MESSAGE
        }
    }

    // Write every WARNING/ERROR/CORRUPTION recorded since process start, one
    // per line: "<severity> <id> <description>". INFO and MESSAGE rows are
    // skipped. Anything that could hide messages (unopenable file, filter or
    // discard, failed read, write or close) fails the run via ReportError;
    // "infoqueue unavailable" (no debug layer) is the only non-error fallback.
    bool WriteD3DLog(const std::string& narrowPath)
    {
        const std::filesystem::path path(narrowPath);
        if (!EnsureParentDirectory(path))
        {
            ReportError("could not create the directory for " + narrowPath);
            return false;
        }

        FILE* file = nullptr;
        if (fopen_s(&file, narrowPath.c_str(), "wb") != 0 || !file)
        {
            ReportError("could not open " + narrowPath +
                        " for writing (is a previous log locked?)");
            return false;
        }

        bool ok = true;

        ID3D11Device* device = Direct3D_GetDevice();
        ID3D11InfoQueue* queue = nullptr;
        if (!g_hasInfoQueue || !device ||
            FAILED(device->QueryInterface(IID_PPV_ARGS(&queue))) || !queue)
        {
            if (std::fputs("infoqueue unavailable\n", file) < 0)
            {
                ReportError("could not write the infoqueue marker to " + narrowPath);
                ok = false;
            }
            if (std::fclose(file) != 0)
            {
                ReportError("could not close " + narrowPath);
                ok = false;
            }
            if (queue) queue->Release();
            return ok;
        }

        // Messages lost before enumeration would make a clean log lie.
        const UINT64 stored = queue->GetNumStoredMessages();
        const UINT64 retrievable = queue->GetNumStoredMessagesAllowedByRetrievalFilter();
        if (retrievable < stored)
        {
            ReportError("D3D message log incomplete: " + std::to_string(stored - retrievable) +
                        " message(s) hidden by the retrieval filter");
            ok = false;
        }
        const UINT64 discarded = queue->GetNumMessagesDiscardedByMessageCountLimit();
        if (discarded > 0)
        {
            ReportError("D3D message log incomplete: " + std::to_string(discarded) +
                        " message(s) discarded by the info queue limit");
            ok = false;
        }

        for (UINT64 i = 0; i < retrievable; ++i)
        {
            SIZE_T byteLength = 0;
            if (FAILED(queue->GetMessage(i, nullptr, &byteLength)) || byteLength == 0)
            {
                ReportError("could not measure D3D message " + std::to_string(i));
                ok = false;
                break;
            }

            std::vector<char> storage(byteLength);
            D3D11_MESSAGE* message = reinterpret_cast<D3D11_MESSAGE*>(storage.data());
            if (FAILED(queue->GetMessage(i, message, &byteLength)))
            {
                ReportError("could not read D3D message " + std::to_string(i));
                ok = false;
                break;
            }

            const char* severity = SeverityName(message->Severity);
            if (!severity) continue;

            std::string description;
            if (message->pDescription && message->DescriptionByteLength > 1)
            {
                description.assign(message->pDescription,
                                   message->DescriptionByteLength - 1);
                // One message per line: flatten any embedded line breaks.
                for (char& c : description)
                    if (c == '\r' || c == '\n') c = ' ';
            }
            if (std::fprintf(file, "%s %u %s\n", severity,
                             static_cast<unsigned>(message->ID), description.c_str()) < 0)
            {
                ReportError("could not write a D3D message to " + narrowPath);
                ok = false;
                break;
            }
        }

        queue->Release();

        if (std::fclose(file) != 0)
        {
            ReportError("could not close " + narrowPath);
            ok = false;
        }
        return ok;
    }

    void SaveF11Screenshot()
    {
        SYSTEMTIME now{};
        GetLocalTime(&now);

        wchar_t base[64] = {};
        swprintf_s(base, L"captures\\f11_%04u%02u%02u_%02u%02u%02u",
                   now.wYear, now.wMonth, now.wDay,
                   now.wHour, now.wMinute, now.wSecond);

        // Two presses within the same second must not overwrite each other:
        // the first keeps the timestamp name, later ones take _1, _2, ...
        std::wstring name = std::wstring(base) + L".png";
        std::error_code ec;
        for (unsigned int suffix = 1; std::filesystem::exists(name, ec); ++suffix)
            name = std::wstring(base) + L"_" + std::to_wstring(suffix) + L".png";

        if (!FrameCapture_SaveBackBufferPng(name.c_str()))
            ReportError("F11 screenshot could not be saved");
    }

    // Confirm the client area and swap chain adopted the --resize-at target.
    // SetWindowPos can fail, or the window manager can clamp the window silently.
    bool VerifyResizeDimensions(const char* when)
    {
        RECT client{};
        if (!GetClientRect(g_hWnd, &client))
        {
            ReportError(std::string("--resize-at: GetClientRect failed (") + when + ")");
            return false;
        }

        const int clientW = client.right - client.left;
        const int clientH = client.bottom - client.top;
        const unsigned int bufferW = Direct3D_GetBackBufferWidth();
        const unsigned int bufferH = Direct3D_GetBackBufferHeight();

        if (clientW != g_options.resizeW || clientH != g_options.resizeH)
        {
            ReportError("--resize-at: client is " + std::to_string(clientW) + "x" +
                        std::to_string(clientH) + ", requested " +
                        std::to_string(g_options.resizeW) + "x" +
                        std::to_string(g_options.resizeH) + " (" + when + ")");
            return false;
        }
        if (static_cast<int>(bufferW) != g_options.resizeW ||
            static_cast<int>(bufferH) != g_options.resizeH)
        {
            ReportError("--resize-at: back buffer is " + std::to_string(bufferW) + "x" +
                        std::to_string(bufferH) + ", requested " +
                        std::to_string(g_options.resizeW) + "x" +
                        std::to_string(g_options.resizeH) + " (" + when + ")");
            return false;
        }
        return true;
    }

    void CaptureDeadline()
    {
        // Re-check geometry at the capture instant too: the window manager could
        // have constrained it again since --resize-at.
        if (g_options.resizeFrame >= 0 && !g_resizeFailed)
            VerifyResizeDimensions("at capture time");

        const std::wstring widePath = Widen(g_options.capturePath);
        const bool pngWritten = FrameCapture_SaveBackBufferPng(widePath.c_str());
        if (!pngWritten)
            ReportError("could not save " + g_options.capturePath);

        // The debug-layer log is evidence, not optional: any open/read/write/
        // close failure fails the run, so a locked previous log cannot pass as
        // a clean result.
        const bool logWritten = WriteD3DLog(g_options.capturePath + ".d3d.txt");

        // A run only counts as finished when both artefacts were written this
        // run; an interrupted run must not pass on stale files.
        if (pngWritten && logWritten)
            g_completed = true;
    }
}

void FrameCapture_Initialize(HWND hWnd, const FrameCaptureOptions& options)
{
    g_hWnd = hWnd;
    g_options = options;
    g_active = !options.capturePath.empty();
    g_error = false;
    g_resizeFailed = false;
    g_completed = false;

    // The message queue exists only when the D3D11 debug layer is active (Debug
    // builds pass D3D11_CREATE_DEVICE_DEBUG in direct3d.cpp); probe it once.
    ID3D11Device* device = Direct3D_GetDevice();
    ID3D11InfoQueue* queue = nullptr;
    g_hasInfoQueue = device != nullptr &&
                     SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&queue)));

#if defined(_DEBUG) || defined(DEBUG)
    // Debug-only self-test: queue a known WARNING so a capture proves the log
    // records the queue rather than an empty file. Release ignores the switch.
    if (g_active && options.testWarning && queue)
    {
        if (FAILED(queue->AddApplicationMessage(D3D11_MESSAGE_SEVERITY_WARNING,
                                                "frame-capture self-test warning")))
            ReportError("could not inject the capture self-test warning");
    }
#endif

    if (queue) queue->Release();

    if (g_active)
        hal::dout << "[capture] active -> " << g_options.capturePath
                  << " at frame " << g_options.captureFrame << std::endl;
}

bool FrameCapture_IsActive()
{
    return g_active;
}

const FrameCaptureOptions& FrameCapture_GetOptions()
{
    return g_options;
}

bool FrameCapture_HasError()
{
    return g_error;
}

bool FrameCapture_CaptureComplete()
{
    return g_completed;
}

void FrameCapture_OnFrameStart(unsigned long frameIndex)
{
    if (!g_active || g_options.resizeFrame < 0) return;
    if (static_cast<long>(frameIndex) != static_cast<long>(g_options.resizeFrame)) return;
    if (!g_hWnd || g_options.resizeW <= 0 || g_options.resizeH <= 0) return;

    // Resize the client area through the real WM_SIZE path so the swap chain
    // and UI rebuild as on a user resize. AdjustWindowRectExForDpi accounts for
    // the frame and current DPI so scaled monitors don't clamp the client.
    const DWORD style   = static_cast<DWORD>(GetWindowLongPtrW(g_hWnd, GWL_STYLE));
    const DWORD exStyle = static_cast<DWORD>(GetWindowLongPtrW(g_hWnd, GWL_EXSTYLE));
    UINT dpi = GetDpiForWindow(g_hWnd);
    if (dpi == 0) dpi = 96;

    RECT rect{ 0, 0, g_options.resizeW, g_options.resizeH };
    if (!AdjustWindowRectExForDpi(&rect, style, FALSE, exStyle, dpi))
    {
        g_resizeFailed = true;
        ReportError("--resize-at: AdjustWindowRectExForDpi failed");
        return;
    }

    if (!SetWindowPos(g_hWnd, nullptr, 0, 0,
                      rect.right - rect.left, rect.bottom - rect.top,
                      SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE))
    {
        g_resizeFailed = true;
        ReportError("--resize-at: SetWindowPos failed");
        return;
    }

    // WM_SIZE is synchronous inside SetWindowPos, so the swap chain and UI are
    // already rebuilt. Verify, since a clamped window would capture at the old
    // dimensions.
    if (!VerifyResizeDimensions("after SetWindowPos"))
    {
        g_resizeFailed = true;
        return;
    }

    hal::dout << "[capture] resized client to " << g_options.resizeW << "x"
              << g_options.resizeH << std::endl;
}

bool FrameCapture_OnBeforePresent(unsigned long frameIndex)
{
    // F11 is a debug screenshot hotkey in every run, not only capture mode.
    if (KeyLogger_IsTrigger(KK_F11))
        SaveF11Screenshot();

    if (!g_active) return false;

    if (g_options.captureFrame >= 0 &&
        static_cast<long>(frameIndex) == static_cast<long>(g_options.captureFrame))
    {
        CaptureDeadline();
        return true;
    }
    return false;
}

bool FrameCapture_SaveBackBufferPng(const wchar_t* path)
{
    if (!path || !*path) return false;

    ID3D11Device* device = Direct3D_GetDevice();
    ID3D11DeviceContext* context = Direct3D_GetDeviceContext();
    IDXGISwapChain* swapChain = Direct3D_GetSwapChain();
    if (!device || !context || !swapChain) return false;

    const std::filesystem::path filePath(path);
    if (!EnsureParentDirectory(filePath)) return false;

    HRESULT hr = S_OK;

    // Everything below lives in this function's scope. The back-buffer
    // reference in particular MUST be gone before the function returns: a
    // held GetBuffer(0) reference makes a later ResizeBuffers fail (FLIP model).
    ComPtr<ID3D11Texture2D> backBuffer;
    hr = swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuffer));
    if (FAILED(hr) || !backBuffer) return false;

    D3D11_TEXTURE2D_DESC desc{};
    backBuffer->GetDesc(&desc);

    D3D11_TEXTURE2D_DESC stagingDesc = desc;
    stagingDesc.Usage          = D3D11_USAGE_STAGING;
    stagingDesc.BindFlags      = 0;
    stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    stagingDesc.MiscFlags      = 0;

    ComPtr<ID3D11Texture2D> staging;
    hr = device->CreateTexture2D(&stagingDesc, nullptr, &staging);
    if (FAILED(hr) || !staging) return false;

    context->CopyResource(staging.Get(), backBuffer.Get());

    D3D11_MAPPED_SUBRESOURCE mapped{};
    hr = context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped);
    if (FAILED(hr)) return false;

    const unsigned int width  = desc.Width;
    const unsigned int height = desc.Height;
    const size_t dstStride = static_cast<size_t>(width) * 4;
    std::vector<uint8_t> pixels(dstStride * height);
    for (unsigned int y = 0; y < height; ++y)
    {
        const uint8_t* src = static_cast<const uint8_t*>(mapped.pData) +
                             static_cast<size_t>(y) * mapped.RowPitch;
        FrameCapture_RgbaRowToBgra(src, pixels.data() + static_cast<size_t>(y) * dstStride,
                                   width);
    }
    context->Unmap(staging.Get(), 0);

    // WIC PNG encode; the requested BGRA format must be honoured exactly.
    ComPtr<IWICImagingFactory> factory;
    hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                          IID_PPV_ARGS(&factory));
    if (FAILED(hr) || !factory) return false;

    ComPtr<IWICStream> stream;
    hr = factory->CreateStream(&stream);
    if (FAILED(hr) || !stream) return false;
    hr = stream->InitializeFromFilename(path, GENERIC_WRITE);
    if (FAILED(hr)) return false;

    ComPtr<IWICBitmapEncoder> encoder;
    hr = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
    if (FAILED(hr) || !encoder) return false;
    hr = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache);
    if (FAILED(hr)) return false;

    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> properties;
    hr = encoder->CreateNewFrame(&frame, &properties);
    if (FAILED(hr) || !frame) return false;
    hr = frame->Initialize(properties.Get());
    if (FAILED(hr)) return false;
    hr = frame->SetSize(width, height);
    if (FAILED(hr)) return false;

    WICPixelFormatGUID pixelFormat = GUID_WICPixelFormat32bppBGRA;
    hr = frame->SetPixelFormat(&pixelFormat);
    if (FAILED(hr) || !IsEqualGUID(pixelFormat, GUID_WICPixelFormat32bppBGRA))
    {
        // The encoder is allowed to substitute a format; anything but BGRA
        // would write channel-swapped pixels, so refuse the file instead.
        OutputDebugStringA("[capture] WIC refused GUID_WICPixelFormat32bppBGRA\n");
        return false;
    }

    hr = frame->WritePixels(height, static_cast<UINT>(dstStride),
                            static_cast<UINT>(pixels.size()), pixels.data());
    if (FAILED(hr)) return false;
    hr = frame->Commit();
    if (FAILED(hr)) return false;
    hr = encoder->Commit();
    if (FAILED(hr)) return false;

    return true;
}
