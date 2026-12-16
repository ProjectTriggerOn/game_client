#include "asset_fallback.h"

#include "debug_log.h"

#include <Windows.h>
#include <fstream>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

using namespace DirectX;

namespace
{
	const char* kBoundsTable = "resource/fallback/model_bounds.txt";

	struct ModelEntry
	{
		bool hasBounds = false;
		XMFLOAT3 min{};
		XMFLOAT3 max{};
		std::vector<AssetFallbackClip> clips;
	};

	std::unordered_set<std::string> g_Reported;
	std::unordered_map<std::string, ModelEntry> g_Models;
	bool g_TableLoaded = false;

	// Map files store '/' paths; normalise so a '\' spelling finds the same entry.
	std::string Key(const char* asset)
	{
		std::string key = asset ? asset : "";
		for (char& c : key) if (c == '\\') c = '/';
		return key;
	}

	void LoadTable()
	{
		if (g_TableLoaded) return;
		g_TableLoaded = true;

		std::ifstream file(kBoundsTable);
		if (!file) {
			AssetFallback_ReportMissing(kBoundsTable, "missing models draw as unit boxes");
			return;
		}

		std::string line;
		while (std::getline(file, line)) {
			if (line.empty() || line[0] == '#') continue;
			std::istringstream ss(line);
			std::string kind, asset;
			ss >> kind >> asset;
			ModelEntry& e = g_Models[Key(asset.c_str())];
			if (kind == "box") {
				ss >> e.min.x >> e.min.y >> e.min.z >> e.max.x >> e.max.y >> e.max.z;
				e.hasBounds = !ss.fail();
			}
			else if (kind == "clip") {
				size_t index = 0;
				AssetFallbackClip clip{};
				if (!(ss >> index >> clip.duration >> clip.ticksPerSecond)) continue;
				// The name runs to the end of the line.
				std::getline(ss >> std::ws, clip.name);
				if (e.clips.size() <= index) e.clips.resize(index + 1);
				e.clips[index] = clip;
			}
		}
	}
}

void AssetFallback_ReportMissing(const char* path, const char* detail)
{
	if (!path || !g_Reported.insert(path).second) return;
	const std::string msg = std::string(path) + " missing: " + (detail ? detail : "");
	OutputDebugStringA(("[ASSET] " + msg + "\n").c_str());
	DebugLog_Printf("asset", "%s", msg.c_str());
}

void AssetFallback_ReportMissing(const wchar_t* path, const char* detail)
{
	if (!path) return;
	const int len = WideCharToMultiByte(CP_UTF8, 0, path, -1, nullptr, 0, nullptr, nullptr);
	if (len <= 0) return;
	std::string utf8(static_cast<size_t>(len), '\0');
	WideCharToMultiByte(CP_UTF8, 0, path, -1, utf8.data(), len, nullptr, nullptr);
	utf8.resize(static_cast<size_t>(len) - 1);
	AssetFallback_ReportMissing(utf8.c_str(), detail);
}

bool AssetFallback_GetModelBounds(const char* asset, XMFLOAT3* outMin, XMFLOAT3* outMax)
{
	LoadTable();
	auto it = g_Models.find(Key(asset));
	if (it == g_Models.end() || !it->second.hasBounds) return false;
	if (outMin) *outMin = it->second.min;
	if (outMax) *outMax = it->second.max;
	return true;
}

const std::vector<AssetFallbackClip>& AssetFallback_GetClips(const char* asset)
{
	static const std::vector<AssetFallbackClip> kNone;
	LoadTable();
	auto it = g_Models.find(Key(asset));
	return it != g_Models.end() ? it->second.clips : kNone;
}
