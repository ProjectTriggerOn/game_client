#pragma once
#include <d3d11.h>

namespace UI {

// Copies Ultralight's BGRA pixels into a D3D11 dynamic texture and draws it as a
// full-screen triangle with premultiplied alpha. Draw() saves and restores every
// pipeline state it touches.
class D3D11BitmapRenderer {
public:
    bool Initialize(ID3D11Device* dev, ID3D11DeviceContext* ctx, int w, int h);
    void Finalize();

    // Recreates only the texture + SRV; the other states are size-independent.
    bool Resize(int w, int h);

    // Rows beyond the texture size are clipped.
    void UpdateFromBitmap(const void* bgra, int w, int h, int row_bytes);

    void Draw();

private:
    ID3D11Device*             m_device   = nullptr;
    ID3D11DeviceContext*      m_context  = nullptr;
    ID3D11Texture2D*          m_texture  = nullptr;
    ID3D11ShaderResourceView* m_srv      = nullptr;
    ID3D11VertexShader*       m_vs       = nullptr;
    ID3D11PixelShader*        m_ps       = nullptr;
    ID3D11SamplerState*       m_sampler  = nullptr;
    ID3D11BlendState*         m_blend    = nullptr;
    ID3D11DepthStencilState*  m_depth    = nullptr;
    ID3D11RasterizerState*    m_raster   = nullptr;
    int m_width  = 0;
    int m_height = 0;
};

}  // namespace UI
