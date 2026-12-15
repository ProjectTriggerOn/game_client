// Standalone diagnostic tool (not in the vcxproj): for each FBX path given,
// prints every animation's index, name, duration in ticks, ticks-per-second and
// duration in seconds, e.g. to re-measure reload lengths for WeaponConfig.
//
// Build (from repo root, inside a vcvars64 PowerShell, not Git Bash):
//   cl /nologo /std:c++17 /EHsc /W4 /I ThirdParty\assimp\include ^
//      tools\fbx_anim_info.cpp /Fe:fbx_anim_info.exe ^
//      /link /LIBPATH:ThirdParty\assimp\lib assimp-vc143-mt.lib
//
// Run with assimp-vc143-mt.dll (repo root) next to the exe or on PATH:
//   .\fbx_anim_info.exe resource\model\red_arm003.fbx resource\model\blue_arm003.fbx
//
// Import flags are 0: only animation metadata is needed, no post-processing.
#include <assimp/cimport.h>
#include <assimp/scene.h>
#include <cstdio>

namespace
{
    void DumpFile(const char* path)
    {
        std::printf("=== %s ===\n", path);

        const aiScene* scene = aiImportFile(path, 0u);
        if (!scene)
        {
            std::printf("  ERROR: failed to import: %s\n", aiGetErrorString());
            return;
        }

        if (scene->mNumAnimations == 0)
        {
            std::printf("  (no animations found)\n");
            aiReleaseImport(scene);
            return;
        }

        for (unsigned int i = 0; i < scene->mNumAnimations; ++i)
        {
            const aiAnimation* anim = scene->mAnimations[i];
            const char* name = anim->mName.length > 0 ? anim->mName.C_Str() : "(unnamed)";

            std::printf("  [%u] name=\"%s\" duration_ticks=%.6f ticks_per_second=%.6f duration_seconds=",
                        i, name, anim->mDuration, anim->mTicksPerSecond);

            if (anim->mTicksPerSecond > 0.0)
            {
                double seconds = anim->mDuration / anim->mTicksPerSecond;
                std::printf("%.6f\n", seconds);
            }
            else
            {
                // Some exporters emit 0 ticks-per-second; report it rather than
                // guess a fallback rate that would silently be wrong.
                std::printf("N/A (ticks_per_second is zero/absent, cannot compute)\n");
            }
        }

        aiReleaseImport(scene);
    }
}

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        std::fprintf(stderr, "usage: %s <file.fbx> [more.fbx ...]\n", argv[0]);
        return 1;
    }

    for (int i = 1; i < argc; ++i)
    {
        DumpFile(argv[i]);
    }

    return 0;
}
