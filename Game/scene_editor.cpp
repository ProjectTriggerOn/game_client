// In-engine level editor scene: load, render, edit and save an EditorMap.
// Includes editor_map.h -> map_io.h (std::fopen); silence C4996 under /sdl.
#define _CRT_SECURE_NO_WARNINGS

#include "scene_editor.h"
#include "editor_map.h"

#include "camera.h"
#include "editor_camera.h"
#include "editor_pick.h"
#include "editor_command.h"
#include "cube.h"
#include "mesh_field.h"
#include "texture.h"
#include "light.h"
#include "collision.h"
#include "sampler.h"
#include "sprite.h"
#include "direct3d.h"
#include "key_logger.h"
#include "ms_logger.h"

#include <DirectXMath.h>
#include <cmath>
#include <memory>
#include <Windows.h>

using namespace DirectX;

namespace {
    editor::EditorMap g_Map;
    int               g_CubeTexId = -1;
    const char* const kEditorSavePath = "resource/maps/_editor_save.map";

    int  g_LastMouseX = 0;
    int  g_LastMouseY = 0;
    int  g_LastWheel  = 0;
    bool g_MouseInit  = false;

    // AABB over everything drawable, for "frame all" (A). Falls back to a unit box.
    void MapWorldBounds(DirectX::XMFLOAT3& mn, DirectX::XMFLOAT3& mx)
    {
        bool any = false;
        mn = { 1e9f, 1e9f, 1e9f };
        mx = { -1e9f, -1e9f, -1e9f };
        auto acc = [&](float x, float y, float z) {
            mn.x = (x < mn.x) ? x : mn.x; mn.y = (y < mn.y) ? y : mn.y; mn.z = (z < mn.z) ? z : mn.z;
            mx.x = (x > mx.x) ? x : mx.x; mx.y = (y > mx.y) ? y : mx.y; mx.z = (z > mx.z) ? z : mx.z;
            any = true;
        };
        for (const auto& b : g_Map.boxes) {
            acc(b.pos.x - b.scale.x * 0.5f, b.pos.y - b.scale.y * 0.5f, b.pos.z - b.scale.z * 0.5f);
            acc(b.pos.x + b.scale.x * 0.5f, b.pos.y + b.scale.y * 0.5f, b.pos.z + b.scale.z * 0.5f);
        }
        for (const auto& c : g_Map.colliders) { acc(c.min.x, c.min.y, c.min.z); acc(c.max.x, c.max.y, c.max.z); }
        if (!any) { mn = { -5, 0, -5 }; mx = { 5, 4, 5 }; }
    }

    using SelKind = editor::ElemKind;
    struct Selection { bool has = false; SelKind kind = SelKind::Box; int index = -1; };
    Selection g_Sel;
    editor::CommandStack g_Cmds;

    // AABB of a selectable, for pick + highlight + gizmo pivot.
    bool SelectableAABB(SelKind kind, int i, AABB& out) {
        if (kind == SelKind::Box && i >= 0 && i < (int)g_Map.boxes.size()) {
            const auto& b = g_Map.boxes[i];
            out = { { b.pos.x - b.scale.x*0.5f, b.pos.y - b.scale.y*0.5f, b.pos.z - b.scale.z*0.5f },
                    { b.pos.x + b.scale.x*0.5f, b.pos.y + b.scale.y*0.5f, b.pos.z + b.scale.z*0.5f } };
            return true;
        }
        if (kind == SelKind::Collider && i >= 0 && i < (int)g_Map.colliders.size()) {
            const auto& c = g_Map.colliders[i];
            out = { { c.min.x, c.min.y, c.min.z }, { c.max.x, c.max.y, c.max.z } };
            return true;
        }
        return false;
    }

    DirectX::XMFLOAT3 AABBCenter(const AABB& a) {
        return { (a.min.x+a.max.x)*0.5f, (a.min.y+a.max.y)*0.5f, (a.min.z+a.max.z)*0.5f };
    }

    // Ray-pick the nearest selectable. Returns {has=false} on miss.
    Selection PickNearest(const Ray& r) {
        Selection best; float bestT = 1e30f;
        auto test = [&](SelKind kind, int count) {
            for (int i = 0; i < count; i++) {
                AABB a; if (!SelectableAABB(kind, i, a)) continue;
                float t; if (EditorPick_RayAABB(r, a, t) && t < bestT) { bestT = t; best = { true, kind, i }; }
            }
        };
        test(SelKind::Box, (int)g_Map.boxes.size());
        test(SelKind::Collider, (int)g_Map.colliders.size());
        return best;
    }
}

void SceneEditor_Initialize()
{
    // Creates the view/projection constant buffers (b1/b2) that SceneEditor_Draw
    // binds. Game_Initialize does this for the game scene; the editor boot path
    // never runs it.
    Camera_Initialize();

    EditorCamera_Init({ 0.0f, 1.0f, 0.0f },  // pivot at map center
                      22.0f,                  // distance
                      0.0f,                   // yaw
                      0.6f);                  // pitch (look down ~34 deg)

    g_CubeTexId = Texture_LoadFromFile(L"resource/texture/stone_001.jpg");

    if (!editor::EditorMap_Load("resource/maps/default.map", g_Map))
        OutputDebugStringA("[EDITOR] WARNING: failed to load resource/maps/default.map\n");

    // g_Map/g_Cmds/g_Sel outlive a scene teardown, and a leftover command or
    // selection would hold indices into the old map.
    g_Cmds.Clear();
    g_Sel = Selection{};
}

void SceneEditor_Finalize()
{
    // Pairs with Camera_Initialize so the constant buffers and debug text don't leak.
    Camera_Finalize();
}

void SceneEditor_Update([[maybe_unused]] double elapsed_time)
{
    // The editor runs in absolute/UI mouse mode (MousePolicy_Apply), so cursor,
    // wheel and buttons live in MSLogger's UI slot and the MODE_GAME values are
    // frozen: use the *UI accessors throughout.
    int mx = MSLogger_GetXUI(), my = MSLogger_GetYUI();
    if (!g_MouseInit) { g_LastMouseX = mx; g_LastMouseY = my; g_LastWheel = MSLogger_GetScrollWheelValue(); g_MouseInit = true; }
    float dx = static_cast<float>(mx - g_LastMouseX);
    float dy = static_cast<float>(my - g_LastMouseY);
    g_LastMouseX = mx; g_LastMouseY = my;

    int wheel = MSLogger_GetScrollWheelValue();
    float wheelSteps = static_cast<float>(wheel - g_LastWheel) / 120.0f;   // WHEEL_DELTA = 120
    g_LastWheel = wheel;

    const bool alt = KeyLogger_IsPressed(KK_LEFTALT);

    // Arbitration: Alt+button => camera.
    if (alt) {
        if (MSLogger_IsPressed(MBT_LEFT))   EditorCamera_Tumble(dx, dy);
        if (MSLogger_IsPressed(MBT_MIDDLE)) EditorCamera_Track(dx, dy);
        if (MSLogger_IsPressed(MBT_RIGHT))  EditorCamera_Dolly(dx * 0.05f);
    }

    // Select: plain LMB (no Alt) ray-picks the nearest selectable; an empty
    // click clears the selection.
    if (!alt && MSLogger_IsTriggerUI(MBT_LEFT)) {
        Ray r = EditorPick_ScreenRay(mx, my, EditorCamera_GetView(), EditorCamera_GetProj());
        g_Sel = PickNearest(r);   // {has=false} on empty click => deselect
    }

    // Delete and undo/redo clear the selection so no stale index points at a
    // shifted or removed element.
    const bool ctrl = KeyLogger_IsPressed(KK_LEFTCONTROL);
    if (KeyLogger_IsTrigger(KK_DELETE) && g_Sel.has) {
        g_Cmds.Execute(std::make_unique<editor::DeleteCommand>(g_Map, g_Sel.kind, g_Sel.index));
        g_Sel.has = false;
    }
    if (ctrl && KeyLogger_IsTrigger(KK_Z)) { g_Cmds.Undo(); g_Sel.has = false; }
    if (ctrl && KeyLogger_IsTrigger(KK_Y)) { g_Cmds.Redo(); g_Sel.has = false; }

    if (wheelSteps != 0.0f) EditorCamera_Dolly(wheelSteps);   // wheel dollies (Maya), no Alt needed

    // Framing: F frames the selection (whole map if nothing is selected), A frames all.
    if (KeyLogger_IsTrigger(KK_F)) {
        AABB a;
        if (g_Sel.has && SelectableAABB(g_Sel.kind, g_Sel.index, a))
            EditorCamera_FrameBounds(a.min, a.max);
        else { DirectX::XMFLOAT3 mn, mx2; MapWorldBounds(mn, mx2); EditorCamera_FrameBounds(mn, mx2); }
    }
    if (KeyLogger_IsTrigger(KK_A)) { DirectX::XMFLOAT3 mn, mx2; MapWorldBounds(mn, mx2); EditorCamera_FrameBounds(mn, mx2); }

    if (KeyLogger_IsTrigger(KK_F9)) {
        bool ok = editor::EditorMap_Save(kEditorSavePath, g_Map);
        OutputDebugStringA(ok ? "[EDITOR] saved resource/maps/_editor_save.map\n"
                              : "[EDITOR] save FAILED (is resource/maps/ writable?)\n");
    }
    if (KeyLogger_IsTrigger(KK_F10)) {
        if (editor::EditorMap_Load(kEditorSavePath, g_Map)) {
            // g_Map was replaced wholesale: any buffered command holds indices
            // into the old (differently-sized) vectors, and g_Sel may point past
            // the new end. Both are stale now — undo/redo or Delete against them
            // would insert/erase/read out of bounds. Drop both.
            g_Cmds.Clear();
            g_Sel = Selection{};
            OutputDebugStringA("[EDITOR] reloaded resource/maps/_editor_save.map\n");
        } else {
            OutputDebugStringA("[EDITOR] reload FAILED (save with F9 first)\n");
        }
    }
}

void SceneEditor_Draw()
{
    Sampler_SetFilterAnisotropic();
    Light_SetAmbient({ 0.5f, 0.5f, 0.5f });

    XMFLOAT4X4 v4 = EditorCamera_GetView();
    XMFLOAT4X4 p4 = EditorCamera_GetProj();
    XMMATRIX view = XMLoadFloat4x4(&v4);
    XMMATRIX proj = XMLoadFloat4x4(&p4);
    Camera_SetMatrixToShader(view, proj);

    XMFLOAT4 dir;
    XMStoreFloat4(&dir, XMVector3Normalize(XMVectorSet(0.0f, -1.0f, 0.0f, 0.0f)));
    Light_SetDirectionalWorld(dir, { 1.0f, 1.0f, 1.0f, 1.0f });
    Light_SetSpecularWorld(EditorCamera_GetEye(), 4.0f, { 0.3f, 0.3f, 0.3f, 1.0f });

    // Ground plane (same Y offset as the game scene).
    MeshField_Draw(XMMatrixTranslation(0.0f, -1.0f, 0.0f));

    // Box brushes: scaled cubes (mirrors Map_Draw's transform).
    Cube_SetUVMode(CUBE_UV_PER_FACE);
    for (const auto& b : g_Map.boxes)
    {
        XMMATRIX w = XMMatrixScaling(b.scale.x, b.scale.y, b.scale.z)
                   * XMMatrixTranslation(b.pos.x, b.pos.y, b.pos.z);
        Cube_Draw(g_CubeTexId, w);
    }

    // Colliders + spawns as debug geometry. Depth off so they read through the
    // box brushes. Collision_DebugDraw overwrites CB0, so restore the 2D ortho
    // projection with Sprite_Begin afterward (mirrors game.cpp).
    Direct3D_SetDepthEnable(false);
    Collision_DebugSetViewProj(view * proj);

    for (const auto& c : g_Map.colliders)
    {
        AABB a{ { c.min.x, c.min.y, c.min.z }, { c.max.x, c.max.y, c.max.z } };
        XMFLOAT4 col = c.isGround ? XMFLOAT4{ 0.0f, 0.5f, 1.0f, 1.0f }    // blue ground
                                  : XMFLOAT4{ 1.0f, 0.5f, 0.0f, 1.0f };   // orange walls
        Collision_DebugDraw(a, col);
    }

    for (const auto& s : g_Map.spawns)
    {
        XMFLOAT4 col = (s.team == mapio::TEAM_RED) ? XMFLOAT4{ 1.0f, 0.2f, 0.2f, 1.0f }
                                                   : XMFLOAT4{ 0.2f, 0.4f, 1.0f, 1.0f };
        XMFLOAT3 base = s.pos;
        XMFLOAT3 top  = { base.x, base.y + 2.0f, base.z };
        Collision_DebugDrawLine(base, top, col);                          // vertical post
        XMFLOAT3 head = { base.x + std::sin(s.yaw) * 1.5f, base.y + 0.1f,
                          base.z + std::cos(s.yaw) * 1.5f };
        Collision_DebugDrawLine(base, head, col);                         // facing arrow (+Z at yaw 0)
    }

    // Selection highlight (depth still off so it reads through the box brushes).
    if (g_Sel.has) {
        AABB a;
        if (SelectableAABB(g_Sel.kind, g_Sel.index, a))
            Collision_DebugDraw(a, { 1.0f, 1.0f, 0.0f, 1.0f });   // selection = yellow
    }

    Direct3D_SetDepthEnable(true);
    Sprite_Begin();
}
