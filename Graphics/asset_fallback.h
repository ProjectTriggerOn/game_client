#pragma once
// Stand-ins for licensed art a public clone does not have. The files live in
// resource/fallback/ (tools/gen_fallback_assets.py, tools/fallback_bounds.cpp).
// Only art degrades this way; a missing shader, config or UI file still fails.

#include <DirectXMath.h>
#include <string>
#include <vector>

// Logs "[ASSET] <path> missing: <detail>" the first time a path is reported, so
// assets loaded per player or per scene entry do not repeat it.
void AssetFallback_ReportMissing(const char* path, const char* detail);
void AssetFallback_ReportMissing(const wchar_t* path, const char* detail);

// Local-space bounds of an FBX from resource/fallback/model_bounds.txt, in the
// frame its loader and draw call produce. False if the table has no entry.
bool AssetFallback_GetModelBounds(const char* asset, DirectX::XMFLOAT3* outMin, DirectX::XMFLOAT3* outMax);

struct AssetFallbackClip
{
	std::string name;
	double      duration;        // ticks
	double      ticksPerSecond;
};

// The animation clips of a skinned FBX, in file order; empty if unknown.
const std::vector<AssetFallbackClip>& AssetFallback_GetClips(const char* asset);
