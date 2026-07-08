#pragma once
// Map system: loads the .map, draws it, and registers its colliders for
// physics.

#include <DirectXMath.h>

class CollisionWorld;

void Map_Initialize();
void Map_Finalize();
void Map_Draw();

// Register all map colliders into a CollisionWorld.
void Map_RegisterColliders(CollisionWorld& world);

// Load a .map file into the module's in-memory map. If never called,
// Map_Initialize / Map_RegisterColliders lazily load "resource/maps/default.map".
// Returns false on error.
bool Map_LoadFromFile(const char* path);

// FNV-1a checksum over the loaded map's collision section (for the connect
// handshake). Forces a lazy load if needed.
uint32_t Map_GetCollisionChecksum();
