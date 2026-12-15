#pragma once
// Map system: loads the .map, draws it, and registers its colliders for
// physics.

#include <DirectXMath.h>
#include <cstdint>
#include <vector>

#include "sim_collision.h"

namespace mapio { struct MapData; }

void Map_Initialize();
void Map_Finalize();
void Map_Draw();

// The loaded map's colliders for the shared sim (prediction, the mock server,
// impact effects). Rebuilt on every load and on Map_SetLoadedData; forces the
// lazy default-map load.
const std::vector<sim::Collider>& Map_GetColliders();

// The loaded map itself, for the in-process mock server.
const mapio::MapData& Map_GetLoadedData();

// Load a .map file into the module's in-memory map. If never called,
// Map_Initialize / Map_RegisterColliders lazily load "resource/maps/default.map".
// Returns false on error.
bool Map_LoadFromFile(const char* path);

// FNV-1a checksum over the loaded map's collision section (for the connect
// handshake). Forces a lazy load if needed.
uint32_t Map_GetCollisionChecksum();

// SkyAsset may be empty (callers fall back to a default). Call after
// Map_Initialize so the lazy default-map load has run.
DirectX::XMFLOAT3 Map_GetAmbient();
const char*       Map_GetSkyAsset();

// Fog has no "enabled" flag in the file format: it is on iff fogEnd > fogStart
// (0/0 means none authored).
DirectX::XMFLOAT3 Map_GetFogColor();
float             Map_GetFogStart();
float             Map_GetFogEnd();

// First authored LIGHT_DIRECTIONAL only (extra ones are ignored). Returns false
// with the outputs untouched if none is authored; caller uses its default.
bool Map_GetDirectionalLight(DirectX::XMFLOAT3* outDir,
                             DirectX::XMFLOAT3* outColor);

// Upload the LIGHT_MAX_POINT_LIGHTS point lights nearest `cameraPos`. Call once
// per frame after Camera_SetMatrixToShader; skips the upload if the set is unchanged.
void Map_UpdatePointLightsNearCamera(const DirectX::XMFLOAT3& cameraPos);

// Editor hook: replace the loaded map in memory (accessors see it immediately).
// Does NOT touch the .map file on disk.
void Map_SetLoadedData(const mapio::MapData& d);

// Authored spawn points per team (0 = RED, 1 = BLUE; mapio::TEAM_* and
// PlayerTeam::* agree, map.cpp static_asserts it). Map_GetSpawn returns false
// for an out-of-range index. Used by the client-side MockServer; the real
// server reads the .map itself.
int  Map_GetSpawnCount(uint8_t team);
bool Map_GetSpawn(uint8_t team, int index,
                  DirectX::XMFLOAT3* outPos, float* outYaw);

// True if the loaded map authored a non-empty environment block; the in-code
// lighting fallbacks only serve maps without one.
bool Map_HasEnvironment();
