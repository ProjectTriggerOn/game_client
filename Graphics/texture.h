#pragma once
#ifndef TEXTURE_H
#define TEXTURE_H
#include <d3d11.h>


void Texture_Initialize(ID3D11Device* pDevice, ID3D11DeviceContext* pContext);
void Texture_Finalize(void);

// How the loader interprets the file's stored values. Srgb creates a *_SRGB
// view so sampling decodes to linear (WIC_LOADER_FORCE_SRGB); Linear uses the
// stored numbers as-is for 2D/UI art and data textures
// (WIC_LOADER_IGNORE_SRGB). PNG metadata is ignored either way. The cache key
// is filename + colour space, so the same file may be loaded once per space.
enum class TextureColorSpace { Srgb, Linear };

//戻り値：管理番号。読み込めなかった場合は-1
int Texture_LoadFromFile(const wchar_t* filename,
                         TextureColorSpace colorSpace = TextureColorSpace::Linear);

void Texture_AllRelease();

void Texture_Set(int texid, int slot = 0);

unsigned int Texture_GetWidth(int texid);
unsigned int Texture_GetHeight(int texid);

void Texture_Release(int texid);


#endif
