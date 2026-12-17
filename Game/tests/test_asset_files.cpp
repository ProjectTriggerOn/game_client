// Run via tools/test_asset_files.py in a temporary directory.
#include "asset_files.h"
#include "font_metrics.h"
#include <Windows.h>
#include <bcrypt.h>
#include <iomanip>
#include <cstdio>
#include <fstream>
#include <iostream>
#define CHECK(x) do { if (!(x)) { std::cerr << "line " << __LINE__ << ": " #x "\n"; return 1; } } while (0)
int main(int argc, char** argv)
{
    using namespace AssetFiles;
    Bytes data;
    if (argc == 3) {
        CHECK(Mount(argv[1], argv[2]));
        std::string path;
        while (std::getline(std::cin, path)) {
            if (!Exists(path)) {
                CHECK(!Read(path, data));
                std::cout << "-\n";
                continue;
            }
            CHECK(Read(path, data));
            unsigned char digest[32];
            CHECK(BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, data.data(),
                             static_cast<ULONG>(data.size()), digest, 32) == 0);
            for (auto byte : digest)
                std::cout << std::hex << std::setfill('0') << std::setw(2) << int(byte);
            std::cout << '\n';
        }
        return 0;
    }
    const std::string a(40, 'a'), b(40, 'b');
    CHECK(!Mounted());
    {
        std::ofstream bad("resource/fallback/malformed.fnt", std::ios::binary);
        bad << "char id=65 x=abc y=1\n";
    }
    {
        FontMetrics::Table glyphs;
        glyphs[L'Z'].xadvance = 99;
        CHECK(FontMetrics::Load("resource/fallback/malformed.fnt", glyphs) != nullptr);
        CHECK(glyphs.size() == 1 && glyphs.at(L'Z').xadvance == 99);
    }
    {
        std::ofstream bad("resource/fallback/malformed.fnt", std::ios::binary);
        bad << "char id=65 x=99999999999999999999 y=1\n";
    }
    {
        FontMetrics::Table glyphs;
        CHECK(FontMetrics::Load("resource/fallback/malformed.fnt", glyphs) != nullptr);
        CHECK(glyphs.empty());
    }
    {
        std::ofstream good("resource/fallback/good.fnt", std::ios::binary);
        good << "char id=65 x=1 y=2 width=3 height=4 xoffset=5 yoffset=6 xadvance=7\n";
    }
    {
        FontMetrics::Table glyphs;
        CHECK(FontMetrics::Load("resource/fallback/good.fnt", glyphs) == nullptr);
        CHECK(glyphs.size() == 1 && glyphs.at(L'A').srcX == 1 && glyphs.at(L'A').xadvance == 7);
    }
    CHECK(Read("resource/model/old.fbx", data) && data == Bytes{'x'});
    CHECK(Mount("large.pak", std::string(40, 'c')));
    for (int i = 0; i < 2; ++i) {
        CHECK(Read("resource/texture/large.png", data));
        CHECK(data.size() == 1048600 && data[24] == 0 && data.back() == 255);
        data.clear();
    }
    CHECK(Mount("v2.pak", a) && Mounted());
    CHECK(Read("resource/texture/demo.fnt", data));
    FontMetrics::Table glyphs;
    CHECK(FontMetrics::Decode(data, glyphs));
    CHECK(glyphs.size() == 1 && glyphs.at(L'A').xoffset == -1 && glyphs.at(L'A').xadvance == 7);
    data.pop_back();
    CHECK(!FontMetrics::Decode(data, glyphs));
    CHECK(!Mount("raw-as-cooked.pak", a));
    CHECK(!Mount("unknown.pak", a));
    CHECK(Mount("ok.pak", a) && Mounted());
    CHECK(Read(".\\RESOURCE\\model\\Old.FBX", data) && data == Bytes{'a'});
    CHECK(Exists("resource/model/SM_Crate_Large.fbx"));
    CHECK(!Exists("resource/model/stale.fbx"));
    CHECK(!Exists("resource/model/next.fbx"));
    CHECK(List("resource/model").size() == 2);
    CHECK(!Mount("ok.pak", std::string(40, 'd')));
    for (auto file : {"bad-index.pak", "bad-blob.pak", "short.pak", "bad-size.pak",
                      "traversal.pak", "duplicate.pak", "trailing.pak", "bad-id.pak"})
        CHECK(!Mount(file, a));
    CHECK(Read("resource/model/old.fbx", data) && data == Bytes{'a'});
    CHECK(Mount("ok.pak", b));
    CHECK(!Read("resource/model/old.fbx", data) && data.empty());
    CHECK(!Exists("resource/model/old.fbx"));
    CHECK(Read("resource/model/next.fbx", data) && data == Bytes{'b'});
    CHECK(Read("resource/texture/same.png", data) && data == Bytes{'b'});
    CHECK(Read("resource/fallback/x", data) && data == Bytes{'f'});
    CHECK(List("resource/model/").size() == 2);
    return 0;
}
