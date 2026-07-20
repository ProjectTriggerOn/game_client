#pragma once
#include <filesystem>
#include <string>
#include <vector>

namespace AssetFiles {
using Bytes = std::vector<unsigned char>;

// Mount once before starting loader threads. A failed mount leaves the prior view intact.
bool Mount(const std::filesystem::path& pak, const std::string& version);
bool Mounted();
bool Read(const std::filesystem::path& path, Bytes& out);
bool Exists(const std::filesystem::path& path);
std::vector<std::string> List(const std::filesystem::path& directory);
}
