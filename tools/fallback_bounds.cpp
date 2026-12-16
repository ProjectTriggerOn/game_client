// Writes resource/fallback/model_bounds.txt: the local-space bounds of every
// FBX the maps and the code load, plus the animation clips of the skinned
// ones. A clone without the licensed models draws boxes of these sizes and
// keeps the first-person state machine on the real clip timing
// (Graphics/asset_fallback.cpp reads the table).
//
// The numbers reproduce the engine's loaders rather than raw FBX data:
//   map props   ModelLoad(path, 1, false, bake=true)  as ModelCatalog_Get loads them
//   weapons     ModelLoad(path, 1)                     as RemotePlayer loads them
//   characters  ModelAni_Load, skinned by Animator at t=0 of the idle clip, then
//               ModelAni_Draw's isBlender X rotation, i.e. the frame the
//               caller's world matrix receives
//
// Needs the licensed models in resource/model (game_assets/link.ps1). Build and
// run from the client repo root, inside a VS developer prompt:
//   cl /nologo /std:c++17 /EHsc /W4 /D_CRT_SECURE_NO_WARNINGS /I Game
//      /I ThirdParty\assimp\include tools\fallback_bounds.cpp /Fe:fallback_bounds.exe
//      /link /LIBPATH:ThirdParty\assimp\lib assimp-vc143-mt.lib
//   fallback_bounds.exe > resource\fallback\model_bounds.txt
#include "assimp/cimport.h"
#include "assimp/scene.h"
#include "assimp/postprocess.h"

#include "map_io.h"

#include <DirectXMath.h>

#include <algorithm>
#include <cfloat>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace DirectX;

namespace {

struct Box {
    XMFLOAT3 mn{ FLT_MAX, FLT_MAX, FLT_MAX };
    XMFLOAT3 mx{ -FLT_MAX, -FLT_MAX, -FLT_MAX };
    void Add(const XMFLOAT3& p) {
        mn.x = std::min(mn.x, p.x); mn.y = std::min(mn.y, p.y); mn.z = std::min(mn.z, p.z);
        mx.x = std::max(mx.x, p.x); mx.y = std::max(mx.y, p.y); mx.z = std::max(mx.z, p.z);
    }
};

void PrintBox(const char* asset, Box b) {
    // ModelLoad's rule for a model without vertices.
    if (b.mn.x > b.mx.x) b.mn = b.mx = XMFLOAT3(0.0f, 0.0f, 0.0f);
    std::printf("box %s %.4f %.4f %.4f %.4f %.4f %.4f\n", asset,
                b.mn.x, b.mn.y, b.mn.z, b.mx.x, b.mx.y, b.mx.z);
}

// ---- Static models: Graphics/model.cpp ModelLoad ---------------------------

void CollectMeshTransforms(const aiNode* node, const aiMatrix4x4& parent,
                           std::vector<aiMatrix4x4>& out) {
    const aiMatrix4x4 world = parent * node->mTransformation;
    for (unsigned i = 0; i < node->mNumMeshes; i++)
        if (node->mMeshes[i] < out.size()) out[node->mMeshes[i]] = world;
    for (unsigned c = 0; c < node->mNumChildren; c++)
        CollectMeshTransforms(node->mChildren[c], world, out);
}

bool StaticBox(const char* path, float scale, bool isBlender, bool bake, Box& box) {
    const aiScene* scene = aiImportFile(path, static_cast<unsigned>(
        aiProcessPreset_TargetRealtime_MaxQuality | aiProcess_ConvertToLeftHanded |
        aiProcess_GenBoundingBoxes));
    if (!scene) return false;

    std::vector<aiMatrix4x4> meshTransform(scene->mNumMeshes);
    if (bake) CollectMeshTransforms(scene->mRootNode, aiMatrix4x4(), meshTransform);

    for (unsigned m = 0; m < scene->mNumMeshes; m++) {
        const aiMesh* mesh = scene->mMeshes[m];
        for (unsigned v = 0; v < mesh->mNumVertices; v++) {
            const aiVector3D s = meshTransform[m] * mesh->mVertices[v];
            const XMFLOAT3 p = isBlender ? XMFLOAT3(s.x, -s.z, s.y) : XMFLOAT3(s.x, s.y, s.z);
            box.Add(XMFLOAT3(p.x * scale, p.y * scale, p.z * scale));
        }
    }
    aiReleaseImport(scene);
    return true;
}

// ---- Skinned models: Graphics/model_ani.cpp + Graphics/animator.cpp --------

XMMATRIX ToXM(const aiMatrix4x4& m) {
    return XMMATRIX(m.a1, m.b1, m.c1, m.d1,
                    m.a2, m.b2, m.c2, m.d2,
                    m.a3, m.b3, m.c3, m.d3,
                    m.a4, m.b4, m.c4, m.d4);
}

struct BoneDef {
    XMFLOAT4X4 offset;
    XMFLOAT4X4 local;
    int parent = -1;
    std::vector<int> children;
};

struct Skinned {
    std::vector<BoneDef> bones;
    std::map<std::string, int> mapping;
};

void Traverse(Skinned& s, const aiNode* node, int parent) {
    int index = -1;
    auto it = s.mapping.find(node->mName.C_Str());
    if (it != s.mapping.end()) {
        index = it->second;
        s.bones[index].parent = parent;
        XMStoreFloat4x4(&s.bones[index].local, ToXM(node->mTransformation));
        if (parent != -1) s.bones[parent].children.push_back(index);
    }
    for (unsigned c = 0; c < node->mNumChildren; c++)
        Traverse(s, node->mChildren[c], index != -1 ? index : parent);
}

// Animator::FindKeyIndex and the key interpolation in GetBoneSRT.
template <typename Key>
int FindKeyIndex(double time, const Key* keys, unsigned count) {
    for (unsigned i = 0; i + 1 < count; i++)
        if (time < keys[i + 1].mTime) return (int)i;
    return 0;
}

template <typename Key>
float KeyFactor(double time, const Key* keys, unsigned count, double duration, int& idx, int& next) {
    idx = FindKeyIndex(time, keys, count);
    next = (int)((idx + 1) % count);
    double dt = keys[next].mTime - keys[idx].mTime;
    if (dt < 0) dt += duration;
    float factor = (float)((time - keys[idx].mTime) / dt);
    if (dt == 0) factor = 0;
    return factor;
}

void BoneSRT(const Skinned& s, int bone, const aiAnimation* anim, double time,
             XMVECTOR& outS, XMVECTOR& outR, XMVECTOR& outT) {
    XMVECTOR sc, r, t;
    if (!XMMatrixDecompose(&sc, &r, &t, XMLoadFloat4x4(&s.bones[bone].local))) {
        sc = XMVectorSet(1, 1, 1, 1);
        r = XMQuaternionIdentity();
        t = XMVectorSet(0, 0, 0, 1);
    }
    const aiNodeAnim* ch = nullptr;
    for (unsigned c = 0; c < anim->mNumChannels && !ch; c++) {
        auto it = s.mapping.find(anim->mChannels[c]->mNodeName.C_Str());
        if (it != s.mapping.end() && it->second == bone) ch = anim->mChannels[c];
    }
    if (ch) {
        int i, n;
        if (ch->mNumPositionKeys) {
            const float f = KeyFactor(time, ch->mPositionKeys, ch->mNumPositionKeys, anim->mDuration, i, n);
            const aiVector3D& a = ch->mPositionKeys[i].mValue;
            const aiVector3D& b = ch->mPositionKeys[n].mValue;
            t = XMVectorLerp(XMVectorSet(a.x, a.y, a.z, 0), XMVectorSet(b.x, b.y, b.z, 0), f);
        }
        if (ch->mNumRotationKeys) {
            const float f = KeyFactor(time, ch->mRotationKeys, ch->mNumRotationKeys, anim->mDuration, i, n);
            const aiQuaternion& a = ch->mRotationKeys[i].mValue;
            const aiQuaternion& b = ch->mRotationKeys[n].mValue;
            r = XMQuaternionSlerp(XMVectorSet(a.x, a.y, a.z, a.w), XMVectorSet(b.x, b.y, b.z, b.w), f);
        }
        if (ch->mNumScalingKeys) {
            const float f = KeyFactor(time, ch->mScalingKeys, ch->mNumScalingKeys, anim->mDuration, i, n);
            const aiVector3D& a = ch->mScalingKeys[i].mValue;
            const aiVector3D& b = ch->mScalingKeys[n].mValue;
            sc = XMVectorLerp(XMVectorSet(a.x, a.y, a.z, 0), XMVectorSet(b.x, b.y, b.z, 0), f);
        }
    }
    outS = sc; outR = r; outT = t;
}

void Pose(const Skinned& s, int bone, XMMATRIX parent, const aiAnimation* anim,
          std::vector<XMFLOAT4X4>& finalM) {
    XMVECTOR sc, r, t;
    BoneSRT(s, bone, anim, 0.0, sc, r, t);
    const XMMATRIX global = XMMatrixScalingFromVector(sc) * XMMatrixRotationQuaternion(r) *
                            XMMatrixTranslationFromVector(t) * parent;
    XMStoreFloat4x4(&finalM[bone], XMLoadFloat4x4(&s.bones[bone].offset) * global);
    for (int c : s.bones[bone].children) Pose(s, c, global, anim, finalM);
}

bool SkinnedBox(const char* path, int poseClip, Box& box, std::vector<std::string>& clips) {
    Skinned s;
    const aiScene* scene = aiImportFile(path, aiProcess_Triangulate | aiProcess_GenSmoothNormals |
                                 aiProcess_FlipUVs | aiProcess_JoinIdenticalVertices |
                                 aiProcess_LimitBoneWeights | aiProcess_ConvertToLeftHanded);
    if (!scene) return false;

    struct Influence { float w[4] = {}; unsigned b[4] = {}; };
    std::vector<std::vector<Influence>> influences(scene->mNumMeshes);
    for (unsigned m = 0; m < scene->mNumMeshes; m++) {
        const aiMesh* mesh = scene->mMeshes[m];
        std::vector<Influence>& inf = influences[m];
        inf.resize(mesh->mNumVertices);
        for (unsigned b = 0; b < mesh->mNumBones; b++) {
            const aiBone* bone = mesh->mBones[b];
            int index;
            auto it = s.mapping.find(bone->mName.C_Str());
            if (it == s.mapping.end()) {
                index = (int)s.bones.size();
                BoneDef def;
                XMStoreFloat4x4(&def.offset, ToXM(bone->mOffsetMatrix));
                XMStoreFloat4x4(&def.local, XMMatrixIdentity());
                s.bones.push_back(def);
                s.mapping[bone->mName.C_Str()] = index;
            } else {
                index = it->second;
            }
            for (unsigned w = 0; w < bone->mNumWeights; w++) {
                Influence& v = inf[bone->mWeights[w].mVertexId];
                for (int k = 0; k < 4; k++) {
                    if (v.w[k] == 0.0f) { v.w[k] = bone->mWeights[w].mWeight; v.b[k] = (unsigned)index; break; }
                }
            }
        }
        for (Influence& v : inf) {
            const float total = v.w[0] + v.w[1] + v.w[2] + v.w[3];
            if (total > 0.0f) for (float& w : v.w) w /= total;
            else { v.w[0] = 1.0f; v.b[0] = 0; }
        }
    }
    Traverse(s, scene->mRootNode, -1);

    std::vector<XMFLOAT4X4> finalM(s.bones.size());
    for (auto& f : finalM) XMStoreFloat4x4(&f, XMMatrixIdentity());
    if (poseClip >= 0 && (unsigned)poseClip < scene->mNumAnimations) {
        for (int b = 0; b < (int)s.bones.size(); b++)
            if (s.bones[b].parent == -1) Pose(s, b, XMMatrixIdentity(), scene->mAnimations[poseClip], finalM);
    }

    // ModelAni_Draw(..., isBlender = true) puts this rotation in front of the world matrix.
    const XMMATRIX blender = XMMatrixRotationX(XMConvertToRadians(90.0f));
    for (unsigned m = 0; m < scene->mNumMeshes; m++) {
        const aiMesh* mesh = scene->mMeshes[m];
        for (unsigned v = 0; v < mesh->mNumVertices; v++) {
            const Influence& in = influences[m][v];
            XMMATRIX skin = XMMatrixSet(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
            for (int k = 0; k < 4; k++) {
                const XMMATRIX bm = in.b[k] < finalM.size() ? XMLoadFloat4x4(&finalM[in.b[k]]) : XMMatrixIdentity();
                skin.r[0] += bm.r[0] * in.w[k]; skin.r[1] += bm.r[1] * in.w[k];
                skin.r[2] += bm.r[2] * in.w[k]; skin.r[3] += bm.r[3] * in.w[k];
            }
            const aiVector3D& p = mesh->mVertices[v];
            XMFLOAT3 out;
            XMStoreFloat3(&out, XMVector3TransformCoord(XMVectorSet(p.x, p.y, p.z, 1.0f), skin * blender));
            box.Add(out);
        }
    }

    for (unsigned a = 0; a < scene->mNumAnimations; a++) {
        const aiAnimation* anim = scene->mAnimations[a];
        // ModelAni_Load's default for a clip without a rate.
        const double tps = anim->mTicksPerSecond != 0 ? anim->mTicksPerSecond : 25.0;
        char line[512];
        std::snprintf(line, sizeof(line), "clip %s %u %.6f %.6f %s", path, a, anim->mDuration, tps, anim->mName.C_Str());
        clips.push_back(line);
    }
    aiReleaseImport(scene);
    return true;
}

struct Skin { const char* path; int idleClip; };

// Idle clip indices: Game/player_state_machine.cpp (arms) and
// Network/remote_player_state_machine.h ANI_IDLE (third-person characters).
const Skin kSkinned[] = {
    { "resource/model/red_arm003.fbx",        6 },
    { "resource/model/blue_arm003.fbx",       6 },
    { "resource/model/lpsp_tpc_red_004.fbx",  3 },
    { "resource/model/lpsp_tpc_blue_003.fbx", 3 },
};

// Network/remote_player.cpp, which draws them on the character's weapon bone.
const char* const kWeapons[] = {
    "resource/model/ak_002.fbx",
    "resource/model/m4_003.fbx",
};

} // namespace

int main() {
    std::set<std::string> props;
    std::vector<std::filesystem::path> maps;
    for (const auto& e : std::filesystem::directory_iterator("resource/maps"))
        if (e.path().extension() == ".map" && e.path().filename().string().rfind("_editor_", 0) != 0)
            maps.push_back(e.path());
    std::sort(maps.begin(), maps.end());
    for (const auto& path : maps) {
        mapio::MapData data;
        if (!mapio::Read(path.string().c_str(), data)) {
            std::fprintf(stderr, "cannot read %s\n", path.string().c_str());
            return 1;
        }
        for (const auto& m : data.models)
            if (std::strncmp(m.asset, "__box__", sizeof("__box__")) != 0) props.insert(m.asset);
    }

    std::printf("# Stand-in data for FBX models a clone may not have (Graphics/asset_fallback.cpp).\n");
    std::printf("# Generated by tools/fallback_bounds.cpp from the licensed models; do not edit.\n");
    std::printf("#\n");
    std::printf("# box  <asset> <minX> <minY> <minZ> <maxX> <maxY> <maxZ>\n");
    std::printf("#      local-space bounds, in the frame the asset's loader and draw call produce\n");
    std::printf("# clip <asset> <index> <durationTicks> <ticksPerSecond> <name>\n");

    int failed = 0;
    for (const std::string& p : props) {
        Box b;
        if (!StaticBox(p.c_str(), 1.0f, false, true, b)) { std::fprintf(stderr, "cannot load %s\n", p.c_str()); failed++; continue; }
        PrintBox(p.c_str(), b);
    }
    for (const char* p : kWeapons) {
        Box b;
        if (!StaticBox(p, 1.0f, false, false, b)) { std::fprintf(stderr, "cannot load %s\n", p); failed++; continue; }
        PrintBox(p, b);
    }
    for (const Skin& s : kSkinned) {
        Box b;
        std::vector<std::string> clips;
        if (!SkinnedBox(s.path, s.idleClip, b, clips)) { std::fprintf(stderr, "cannot load %s\n", s.path); failed++; continue; }
        PrintBox(s.path, b);
        for (const std::string& c : clips) std::printf("%s\n", c.c_str());
    }
    return failed ? 1 : 0;
}
