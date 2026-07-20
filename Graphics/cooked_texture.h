#pragma once
// Loader for the TOTEX001 texture format written by tools/cook_texture.py.
//
// Layout (all integers little-endian):
//    0   8  ASCII magic "TOTEX001"
//    8   4  width in pixels (1..16384)
//   12   4  height in pixels (1..16384)
//   16   4  pixel data size in bytes (width * height * 4)
//   20   1  flags: bit 0 = sRGB colour space, bits 1..7 zero
//   21   3  reserved, zero
//   24   N  RGBA8 pixels, row-major, top row first, no padding
//
// The sRGB bit carries WICTextureLoader11's metadata decision, so cooked
// textures select R8G8B8A8_UNORM_SRGB or R8G8B8A8_UNORM like their source
// PNG/JPEG files did.

#include <d3d11_1.h>
#include "WICTextureLoader11.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace CookedTexture
{
inline constexpr unsigned char kMagic[8] = {'T', 'O', 'T', 'E', 'X', '0', '0', '1'};
inline constexpr size_t kHeaderSize = 24;
inline constexpr uint32_t kMaxDimension = 16384;
inline constexpr uint32_t kFlagSRGB = 0x01;

struct Image
{
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t pixelSize = 0;
    bool srgb = false;
    const unsigned char* pixels = nullptr;
};

inline uint32_t ReadU32(const unsigned char* data)
{
    return static_cast<uint32_t>(data[0]) |
           (static_cast<uint32_t>(data[1]) << 8) |
           (static_cast<uint32_t>(data[2]) << 16) |
           (static_cast<uint32_t>(data[3]) << 24);
}

inline bool IsCooked(const unsigned char* data, size_t size)
{
    return data && size >= sizeof(kMagic) && std::memcmp(data, kMagic, sizeof(kMagic)) == 0;
}

inline bool Parse(const unsigned char* data, size_t size, Image& out)
{
    out = Image{};
    if (!IsCooked(data, size) || size < kHeaderSize) return false;
    const uint32_t width = ReadU32(data + 8);
    const uint32_t height = ReadU32(data + 12);
    const uint32_t pixelSize = ReadU32(data + 16);
    const uint32_t flags = data[20];
    if (data[21] != 0 || data[22] != 0 || data[23] != 0) return false;
    if ((flags & ~kFlagSRGB) != 0) return false;
    if (width == 0 || height == 0 || width > kMaxDimension || height > kMaxDimension) return false;
    const uint64_t expected = static_cast<uint64_t>(width) * height * 4u;
    if (expected != pixelSize) return false;
    if (static_cast<uint64_t>(size) != static_cast<uint64_t>(kHeaderSize) + expected) return false;
    out.width = width;
    out.height = height;
    out.pixelSize = pixelSize;
    out.srgb = (flags & kFlagSRGB) != 0;
    out.pixels = data + kHeaderSize;
    return true;
}

inline HRESULT LoadTexture(ID3D11Device* device, ID3D11DeviceContext* context,
                           const unsigned char* data, size_t size,
                           DirectX::WIC_LOADER_FLAGS loadFlags,
                           ID3D11Resource** texture, ID3D11ShaderResourceView** view)
{
    if (texture) *texture = nullptr;
    if (view) *view = nullptr;
    if (!device || !data || (!texture && !view)) return E_INVALIDARG;

    Image image;
    if (!Parse(data, size, image)) return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);

    uint32_t maxDimension = D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION;
    switch (device->GetFeatureLevel())
    {
    case D3D_FEATURE_LEVEL_9_1:
    case D3D_FEATURE_LEVEL_9_2: maxDimension = 2048; break;
    case D3D_FEATURE_LEVEL_9_3: maxDimension = 4096; break;
    case D3D_FEATURE_LEVEL_10_0:
    case D3D_FEATURE_LEVEL_10_1: maxDimension = 8192; break;
    default: break;
    }
    if (image.width > maxDimension || image.height > maxDimension)
        return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);

    // Mirror the WIC loader: FORCE_SRGB and IGNORE_SRGB override the cooked
    // colour-space flag, and an unsupported format falls back to plain RGBA8.
    bool srgb = image.srgb;
    if (loadFlags & DirectX::WIC_LOADER_FORCE_SRGB) srgb = true;
    else if (loadFlags & DirectX::WIC_LOADER_IGNORE_SRGB) srgb = false;
    DXGI_FORMAT format = srgb ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB
                              : DXGI_FORMAT_R8G8B8A8_UNORM;
    UINT support = 0;
    if (FAILED(device->CheckFormatSupport(format, &support)) ||
        !(support & D3D11_FORMAT_SUPPORT_TEXTURE2D))
        format = DXGI_FORMAT_R8G8B8A8_UNORM;

    bool autogen = false;
    if (context && view)
    {
        UINT mipSupport = 0;
        if (SUCCEEDED(device->CheckFormatSupport(format, &mipSupport)) &&
            (mipSupport & D3D11_FORMAT_SUPPORT_MIP_AUTOGEN))
            autogen = true;
    }

    const UINT pitch = image.width * 4u;
    const UINT imageSize = image.pixelSize;

    D3D11_TEXTURE2D_DESC desc = {};
    desc.Width = image.width;
    desc.Height = image.height;
    desc.MipLevels = autogen ? 0u : 1u;
    desc.ArraySize = 1;
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = static_cast<UINT>(D3D11_BIND_SHADER_RESOURCE);
    if (autogen) desc.BindFlags |= static_cast<UINT>(D3D11_BIND_RENDER_TARGET);
    desc.MiscFlags = autogen ? static_cast<UINT>(D3D11_RESOURCE_MISC_GENERATE_MIPS) : 0u;

    D3D11_SUBRESOURCE_DATA init = {};
    init.pSysMem = image.pixels;
    init.SysMemPitch = pitch;
    init.SysMemSlicePitch = imageSize;

    ID3D11Texture2D* texture2d = nullptr;
    HRESULT hr = device->CreateTexture2D(&desc, autogen ? nullptr : &init, &texture2d);
    if (FAILED(hr)) return hr;
    if (!texture2d) return E_FAIL;

    if (view)
    {
        D3D11_SHADER_RESOURCE_VIEW_DESC viewDesc = {};
        viewDesc.Format = desc.Format;
        viewDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        viewDesc.Texture2D.MipLevels = autogen ? ~0u : 1u;
        hr = device->CreateShaderResourceView(texture2d, &viewDesc, view);
        if (FAILED(hr))
        {
            *view = nullptr;
            texture2d->Release();
            return hr;
        }
        if (autogen)
        {
            context->UpdateSubresource(texture2d, 0, nullptr, image.pixels, pitch, imageSize);
            context->GenerateMips(*view);
        }
    }

    if (texture) *texture = texture2d;
    else texture2d->Release();
    return S_OK;
}

inline HRESULT LoadTexture(ID3D11Device* device, ID3D11DeviceContext* context,
                           const unsigned char* data, size_t size,
                           ID3D11Resource** texture, ID3D11ShaderResourceView** view)
{
    return LoadTexture(device, context, data, size, DirectX::WIC_LOADER_DEFAULT, texture, view);
}
} // namespace CookedTexture
