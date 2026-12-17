#pragma once
// Scans, lazy-loads and caches FBX models by asset name, for the editor palette
// and for resolving .map model references.
#include "model.h"

// Asset names are "<dir>/<file>.fbx", the same string a .map stores in
// MapModelRef.asset.
void ModelCatalog_Init(const char* dir);

int         ModelCatalog_Count();
const char* ModelCatalog_Name(int i);            // "" if out of range

// nullptr for an empty name. An FBX that fails to load comes back as a
// placeholder box (ModelCreatePlaceholder).
MODEL* ModelCatalog_Get(const char* assetName);

void ModelCatalog_Finalize();
