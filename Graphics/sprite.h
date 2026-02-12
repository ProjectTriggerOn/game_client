#pragma once
#ifndef SPRITE_H
#define SPRITE_H
#include <d3d11.h>
#include <DirectXMath.h>

void Sprite_Initialize(ID3D11Device* pDevice, ID3D11DeviceContext* pContext);
void Sprite_Finalize(void);

void Sprite_Begin();

// Draw the full texture at its native size.
void Sprite_Draw(int texid,float sx, float sy,
	const DirectX::XMFLOAT4& color = {1.0f,1.0f,1.0f,1.0f} );


// Draw the full texture scaled to sw x sh.
void Sprite_Draw(int texid,float sx, float sy, float sw, float sh,
	const DirectX::XMFLOAT4& color = { 1.0f,1.0f,1.0f,1.0f });

// Draw a pixel sub-rectangle of the texture.
void Sprite_Draw(int texid, float sx, float sy, int pixx,int pixy,int pixw,int pixh,
	const DirectX::XMFLOAT4& color = { 1.0f,1.0f,1.0f,1.0f });

// Draw a pixel sub-rectangle scaled to sw x sh.
void Sprite_Draw(int texid, float sx, float sy, float sw, float sh,int pixx, int pixy, int pixw, int pixh,
	const DirectX::XMFLOAT4& color = { 1.0f,1.0f,1.0f,1.0f });
// Draw a pixel sub-rectangle scaled to sw x sh and rotated by angle radians.
void Sprite_Draw(int texid, float sx, float sy, float sw, float sh, int pixx, int pixy, int pixw, int pixh, float angle,
	const DirectX::XMFLOAT4& color = { 1.0f,1.0f,1.0f,1.0f });

#endif	