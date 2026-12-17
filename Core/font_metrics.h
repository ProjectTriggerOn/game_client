#pragma once
#include "asset_files.h"
#include <cstdint>
#include <cstring>
#include <exception>
#include <map>
#include <sstream>
#include <string>

namespace FontMetrics {
struct CharInfo
{
	int srcX, srcY;
	int srcW, srcH;
	int xoffset, yoffset;
	int xadvance;
};

using Table = std::map<wchar_t, CharInfo>;

template <class Glyph>
inline bool Decode(const AssetFiles::Bytes& bytes, std::map<wchar_t, Glyph>& out)
{
    if (bytes.size() < 12 || std::memcmp(bytes.data(), "TOFNT001", 8)) return false;
    uint32_t count;
    std::memcpy(&count, bytes.data() + 8, sizeof(count));
    if (count == 0 || count > 65535 || bytes.size() != 12 + count * 32) return false;
    std::map<wchar_t, Glyph> glyphs;
    for (uint32_t i = 0; i < count; ++i) {
        int32_t v[8];
        std::memcpy(v, bytes.data() + 12 + i * sizeof(v), sizeof(v));
        for (auto value : v) if (value < -65535 || value > 65535) return false;
        if (v[0] <= 0 || v[1] < 0 || v[2] < 0 || v[3] <= 0 || v[4] <= 0) return false;
        Glyph glyph{v[1], v[2], v[3], v[4], v[5], v[6], v[7]};
        if (!glyphs.emplace(static_cast<wchar_t>(v[0]), glyph).second) return false;
    }
    out.swap(glyphs);
    return true;
}

// Reads loose or packed bytes and accepts either a TOFNT001 table or BMFont
// text. Returns an error message for a malformed packed table, else null.
template <class Glyph>
inline const char* Load(const char* path, std::map<wchar_t, Glyph>& out)
{
    AssetFiles::Bytes bytes;
    if (!AssetFiles::Read(path, bytes)) return nullptr;
    if (bytes.size() >= 8 && std::memcmp(bytes.data(), "TOFNT001", 8) == 0)
        return Decode(bytes, out) ? nullptr : "invalid packed font";
    std::istringstream file{std::string(bytes.begin(), bytes.end())};
    std::map<wchar_t, Glyph> glyphs;
    std::string line;
    while (std::getline(file, line)) {
        if (line.rfind("char ", 0) != 0) continue;
        std::stringstream ss(line);
        std::string token;
        int charId = 0;
        Glyph info{};
        bool ok = true;
        while (ss >> token) {
            size_t pos = token.find('=');
            if (pos == std::string::npos) continue;
            std::string key = token.substr(0, pos);
            std::string text = token.substr(pos + 1);
            int value = 0;
            try {
                size_t used = 0;
                value = std::stoi(text, &used);
                if (used != text.size()) { ok = false; break; }
            } catch (const std::exception&) {
                ok = false;
                break;
            }
            if (key == "id") charId = value;
            else if (key == "x") info.srcX = value;
            else if (key == "y") info.srcY = value;
            else if (key == "width") info.srcW = value;
            else if (key == "height") info.srcH = value;
            else if (key == "xoffset") info.xoffset = value;
            else if (key == "yoffset") info.yoffset = value;
            else if (key == "xadvance") info.xadvance = value;
        }
        if (!ok) return "invalid font";
        if (charId != 0 && info.srcW > 0 && info.srcH > 0)
            glyphs[static_cast<wchar_t>(charId)] = info;
    }
    out.swap(glyphs);
    return nullptr;
}
}
