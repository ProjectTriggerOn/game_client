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
