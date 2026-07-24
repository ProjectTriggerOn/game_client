#pragma once
#include "asset_files.h"
#include "WICTextureLoader11.h"
#include "cooked_texture.h"

inline HRESULT LoadAssetTexture(ID3D11Device* device, ID3D11DeviceContext* context,
                                const std::filesystem::path& path,
                                ID3D11Resource** texture, ID3D11ShaderResourceView** view)
{
    if (texture) *texture = nullptr;
    if (view) *view = nullptr;
    AssetFiles::Bytes bytes;
    if (!AssetFiles::Read(path, bytes)) return E_FAIL;
    if (CookedTexture::IsCooked(bytes.data(), bytes.size()))
        return CookedTexture::LoadTexture(device, context, bytes.data(), bytes.size(), texture, view);
    return DirectX::CreateWICTextureFromMemory(device, context, bytes.data(), bytes.size(), texture, view);
}
