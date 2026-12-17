#pragma once
#ifndef TEXTURE_H
#define TEXTURE_H
#include <d3d11.h>


void Texture_Initialize(ID3D11Device* pDevice, ID3D11DeviceContext* pContext);
void Texture_Finalize(void);


// Returns the slot id, or -1 when no slot is free.
// A file that fails to load is logged once and replaced by fallbackFilename,
// or by a shared checker texture when that is null or also fails.
int Texture_LoadFromFile(const wchar_t* filename, const wchar_t* fallbackFilename = nullptr);

void Texture_AllRelease();

void Texture_Set(int texid, int slot = 0);

unsigned int Texture_GetWidth(int texid);
unsigned int Texture_GetHeight(int texid);

void Texture_Release(int texid);


#endif
