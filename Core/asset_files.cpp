#include "asset_files.h"

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include <bcrypt.h>
#include <compressapi.h>
#include <array>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <string_view>
#include <utility>

#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "cabinet.lib")

namespace AssetFiles {
namespace {
namespace fs = std::filesystem;
constexpr uint32_t MiB = 1024 * 1024;
// Shared by packed and loose assets; the largest cooked model is about 134 MiB.
constexpr uint32_t kMaxAssetBytes = 192 * MiB;
using Digest = std::array<unsigned char, 32>;

struct File {
    std::string name;
    uint32_t blob;
};

struct Payload {
    Bytes data;
    uint32_t inflatedSize = 0;
};

struct View {
    std::map<std::string, File> files;
    std::vector<Payload> blobs;
};
View current;
bool mounted = false;

std::string Fold(std::string s)
{
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return s;
}

std::string Key(const fs::path& path)
{
    auto p = path;
    if (p.is_absolute()) {
        std::error_code ec;
        auto base = fs::current_path(ec);
        if (!ec) p = p.lexically_relative(base);
    }
    return Fold(p.lexically_normal().generic_u8string());
}

bool Managed(const std::string& path)
{
    return path.rfind("resource/model/", 0) == 0 ||
           path.rfind("resource/audio/", 0) == 0 ||
           path.rfind("resource/texture/", 0) == 0;
}

// Only the public art can coexist with a mounted snapshot. A previous
// checkout may have left extra private files on disk.
bool AllowLoose(const std::string& key)
{
    if (!mounted || !Managed(key)) return true;
    static const std::set<std::string> publicFiles = {
        "resource/model/sm_container_blue.fbx", "resource/model/sm_container_green.fbx",
        "resource/model/sm_container_red.fbx", "resource/model/sm_container_rust.fbx",
        "resource/model/sm_crate_large.fbx", "resource/model/sm_crate_small.fbx",
        "resource/texture/black.png", "resource/texture/grid.png",
        "resource/texture/ground_concrete.png", "resource/texture/white.png"
    };
    return publicFiles.count(key) != 0;
}

bool ValidPath(const std::string& name)
{
    if (!Managed(Fold(name)) || name.back() == '/' ||
        name.find_first_of("\\:<>\"|?*") != std::string::npos) return false;
    for (unsigned char c : name) if (c < 32 || c > 126) return false;
    for (size_t pos = 0; pos < name.size();) {
        const auto end = name.find('/', pos);
        const auto part = name.substr(pos, end - pos);
        if (part.empty() || part.back() == '.' || part.back() == ' ') return false;
        if (end == std::string::npos) break;
        pos = end + 1;
    }
    return true;
}

bool Check(const Bytes& data, const Digest& expected)
{
    Digest hash{};
    return BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0,
                      const_cast<PUCHAR>(data.data()), static_cast<ULONG>(data.size()),
                      hash.data(), static_cast<ULONG>(hash.size())) == 0 && hash == expected;
}

// All integer fields are little-endian, native on the client's Windows x64 target.
struct Index {
    std::string_view rest;

    bool Take(void* dst, size_t n) {
        if (n > rest.size()) return false;
        std::memcpy(dst, rest.data(), n);
        rest.remove_prefix(n);
        return true;
    }
    template<class T> bool Get(T& field) { return Take(&field, sizeof(field)); }
};

struct Block {
    Digest hash;
    uint32_t stored, raw;
    std::string_view kind;
};

std::string_view CookedKind(const std::string& key)
{
    auto dot = key.rfind('.');
    if (dot == std::string::npos) return {};
    const auto ext = key.substr(dot);
    if (ext == ".fbx") return "TOMODEL1";
    if (ext == ".png" || ext == ".jpg" || ext == ".jpeg") return "TOTEX001";
    if (ext == ".wav") return "TOAUD001";
    if (ext == ".fnt") return "TOFNT001";
    return {};
}

bool Parse(const Bytes& bytes, bool cooked, const std::string& wanted, std::vector<Block>& blocks, View& view)
{
    Index index{std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size())};
    uint32_t count = 0;
    if (!index.Get(count) || count > 65536) return false;
    blocks.resize(count);
    uint64_t total = 0;
    for (auto& block : blocks) {
        if (!index.Get(block.hash) || !index.Get(block.stored) || !index.Get(block.raw) ||
            !block.stored || block.stored > block.raw || block.raw > kMaxAssetBytes) return false;
        total += block.raw;
        if (total > 512 * MiB) return false;
    }
    if (!index.Get(count) || count > 1024) return false;
    std::set<std::string> versions;
    for (uint32_t i = 0; i < count; ++i) {
        std::string lock(40, '\0');
        uint32_t files = 0;
        if (!index.Take(lock.data(), lock.size()) ||
            lock.find_first_not_of("0123456789abcdef") != std::string::npos ||
            !versions.insert(lock).second || !index.Get(files) || files > 65536) return false;
        std::set<std::string> seen;
        for (uint32_t j = 0; j < files; ++j) {
            uint16_t length = 0;
            if (!index.Get(length) || !length || length > 512) return false;
            File file{std::string(length, '\0'), 0};
            if (!index.Take(file.name.data(), length) || !ValidPath(file.name) ||
                !index.Get(file.blob) || file.blob >= blocks.size()) return false;
            auto key = Fold(file.name);
            if (!seen.insert(key).second) return false;
            if (cooked) {
                auto& kind = blocks[file.blob].kind;
                const auto expected = CookedKind(key);
                if (expected.empty() || (!kind.empty() && kind != expected)) return false;
                kind = expected;
            }
            if (lock == wanted) view.files.emplace(std::move(key), std::move(file));
        }
    }
    return index.rest.empty() && versions.count(wanted);
}

bool Inflate(Bytes& src, Bytes& dst)
{
    DECOMPRESSOR_HANDLE handle{};
    if (!CreateDecompressor(COMPRESS_ALGORITHM_MSZIP, nullptr, &handle)) return false;
    SIZE_T size = 0;
    const BOOL ok = Decompress(handle, src.data(), src.size(), dst.data(), dst.size(), &size);
    CloseDecompressor(handle);
    return ok && size == dst.size();
}
} // namespace

bool Mount(const fs::path& pak, const std::string& version)
{
    std::ifstream in(pak, std::ios::binary);
    char magic[8];
    uint32_t size = 0;
    Digest digest;
    if (!in.read(magic, sizeof(magic))) return false;
    const bool cooked = std::string_view(magic, 8) == "TRIGPAK2";
    if ((!cooked && std::string_view(magic, 8) != "TRIGPAK1") ||
        !in.read(reinterpret_cast<char*>(&size), sizeof(size)) || size < 8 || size > 8 * MiB ||
        !in.read(reinterpret_cast<char*>(digest.data()), digest.size())) return false;
    Bytes index(size);
    if (!in.read(reinterpret_cast<char*>(index.data()), size) || !Check(index, digest)) return false;
    View next;
    std::vector<Block> blocks;
    if (!Parse(index, cooked, version, blocks, next)) return false;

    // Verify before publishing the view. Keep only blobs used by the selected lock.
    std::set<uint32_t> selected;
    for (const auto& pair : next.files) selected.insert(pair.second.blob);
    next.blobs.resize(blocks.size());
    for (uint32_t i = 0; i < blocks.size(); ++i) {
        const auto& block = blocks[i];
        Bytes buffer(block.stored);
        if (!in.read(reinterpret_cast<char*>(buffer.data()), block.stored)) return false;
        Bytes compressed;
        if (block.stored != block.raw) {
            compressed.swap(buffer);
            buffer.resize(block.raw);
            if (!Inflate(compressed, buffer)) return false;
        }
        if (!Check(buffer, block.hash)) return false;
        if (cooked && (block.kind.empty() || buffer.size() <= block.kind.size() ||
            std::memcmp(buffer.data(), block.kind.data(), block.kind.size()) != 0)) return false;
        if (!selected.count(i)) continue;
        // Large decoded images can exceed 100 MiB. Only expand them while
        // loading a mesh or uploading a texture. Keep frequently played PCM ready.
        if (cooked && !compressed.empty() && block.raw >= MiB && block.kind != "TOAUD001")
            next.blobs[i] = {std::move(compressed), block.raw};
        else
            next.blobs[i].data = std::move(buffer);
    }
    if (in.peek() != EOF || in.bad()) return false;
    current = std::move(next);
    mounted = true;
    return true;
}

bool Mounted() { return mounted; }

bool Read(const fs::path& path, Bytes& out)
{
    out.clear();
    const auto key = Key(path);
    const auto it = current.files.find(key);
    if (it != current.files.end()) {
        auto& blob = current.blobs[it->second.blob];
        if (blob.inflatedSize) {
            out.resize(blob.inflatedSize);
            if (Inflate(blob.data, out)) return true;
            out.clear();
            return false;
        }
        out = blob.data;
        return true;
    }
    if (!AllowLoose(key)) return false;
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    const auto size = in.tellg();
    if (size <= 0 || size > kMaxAssetBytes || !in.seekg(0)) return false;
    out.resize(static_cast<size_t>(size));
    if (in.read(reinterpret_cast<char*>(out.data()), size)) return true;
    out.clear();
    return false;
}

bool Exists(const fs::path& path)
{
    const auto key = Key(path);
    std::error_code ec;
    return current.files.count(key) || (AllowLoose(key) && fs::is_regular_file(path, ec));
}

std::vector<std::string> List(const fs::path& directory)
{
    std::map<std::string, std::string> names;
    std::error_code ec;
    for (fs::directory_iterator it(directory, ec), end; !ec && it != end; it.increment(ec)) {
        const auto& path = it->path();
        if (AllowLoose(Key(path)) && it->is_regular_file(ec))
            names.emplace(Key(path), path.filename().u8string());
    }
    auto prefix = Key(directory);
    if (!prefix.empty() && prefix.back() != '/') prefix += '/';
    for (const auto& [key, file] : current.files) {
        if (key.rfind(prefix, 0) == 0 && key.find('/', prefix.size()) == std::string::npos)
            names[key] = file.name.substr(prefix.size());
    }
    std::vector<std::string> result;
    for (const auto& pair : names) result.push_back(pair.second);
    return result;
}
} // namespace AssetFiles
