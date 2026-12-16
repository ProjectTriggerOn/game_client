// In-engine level editor scene: load, render, edit and save an EditorMap.
#ifdef EDITOR_ENABLED
// Includes editor_map.h -> map_io.h (std::fopen); silence C4996 under /sdl.
#define _CRT_SECURE_NO_WARNINGS

#include "scene_editor.h"
#include "editor_map.h"

#include "camera.h"
#include "editor_camera.h"
#include "editor_pick.h"
#include "editor_command.h"
#include "editor_gizmo.h"
#include "editor_input.h"
#include "cube.h"
#include "mesh_field.h"
#include "model.h"
#include "model_catalog.h"
#include "texture.h"
#include "renderer.h"
#include "light.h"
#include "map.h"
#include "collision.h"
#include "sampler.h"
#include "sprite.h"
#include "direct3d.h"
#include "key_logger.h"
#include "ms_logger.h"
#include "ui_manager.h"

#include <DirectXMath.h>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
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

    int  g_CurCatalog = 0;   // which catalog model the FBX-place hotkey drops

    // Snap toggle owned by the toolbar (SceneEditor_SetSnap). Ctrl inverts it for
    // a drag: "hold Ctrl for free movement" when on, "hold Ctrl to snap" when off.
    bool g_SnapOn = true;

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
        if (kind == SelKind::Model && i >= 0 && i < (int)g_Map.models.size()) {
            const auto& m = g_Map.models[i];
            MODEL* mm = ModelCatalog_Get(m.asset.c_str());
            if (!mm) return false;                  // ModelGetAABB derefs model; guard nullptr
            out = ModelGetAABB(mm, m.pos);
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
        test(SelKind::Model, (int)g_Map.models.size());
        return best;
    }

    // Tool state (Q/W/E/R).
    enum class Tool { Select, Move, Rotate, Scale };
    Tool      g_Tool = Tool::Select;
    bool      g_Dragging = false;
    GizmoAxis g_HotAxis = GizmoAxis::None;
    // Drag snapshot for building the command on release:
    DirectX::XMFLOAT3 g_DragBeforeA {}, g_DragBeforeB {};   // Box/Model: A=pos or scale; Collider: A=min,B=max

    float SnapTo(float v, float step) { return step > 0.0f ? std::round(v / step) * step : v; }
    DirectX::XMFLOAT3 SelectionCenter() {
        AABB a; if (g_Sel.has && SelectableAABB(g_Sel.kind, g_Sel.index, a)) return AABBCenter(a);
        return { 0, 0, 0 };
    }
    DirectX::XMFLOAT3 SelectionMovePos() {   // the value MoveCommand tracks
        if (g_Sel.kind == SelKind::Box)      return g_Map.boxes[g_Sel.index].pos;
        if (g_Sel.kind == SelKind::Model)    return g_Map.models[g_Sel.index].pos;
        return g_Map.colliders[g_Sel.index].min;   // Collider tracked by min
    }
    // A mid-drag Delete/Undo/Redo can erase the dragged element and clear
    // g_Sel.has while g_Dragging is still true, so check before indexing g_Map.
    bool SelectionIndexValid() {
        if (!g_Sel.has || g_Sel.index < 0) return false;
        if (g_Sel.kind == SelKind::Box)   return g_Sel.index < (int)g_Map.boxes.size();
        if (g_Sel.kind == SelKind::Model) return g_Sel.index < (int)g_Map.models.size();
        return g_Sel.index < (int)g_Map.colliders.size();
    }

    void DoSave() {
        const bool ok = editor::EditorMap_Save(kEditorSavePath, g_Map);
        if (ok) {
            // Mirror the saved map into the runtime accessor so the game's next
            // Map_Get* call sees it. Done here, not at the F9 site, because the
            // toolbar's SAVE button (window.editor.save) takes the same path.
            Map_SetLoadedData(editor::EditorMap_ToMapData(g_Map));
        }
        OutputDebugStringA(ok ? "[EDITOR] saved resource/maps/_editor_save.map\n"
                              : "[EDITOR] save FAILED (is resource/maps/ writable?)\n");
    }

    void DoReload() {
        if (editor::EditorMap_Load(kEditorSavePath, g_Map)) {
            // g_Map was replaced wholesale: buffered commands hold indices into
            // the old vectors and g_Sel may point past the new end. Drop both.
            g_Cmds.Clear();
            g_Sel = Selection{};
            // Keep the runtime cache aligned, as in DoSave.
            Map_SetLoadedData(editor::EditorMap_ToMapData(g_Map));
            OutputDebugStringA("[EDITOR] reloaded resource/maps/_editor_save.map\n");
        } else {
            OutputDebugStringA("[EDITOR] reload FAILED (save with F9 first)\n");
        }
    }

    void DoDelete() {
        if (!g_Sel.has || !SelectionIndexValid()) return;
        g_Cmds.Execute(std::make_unique<editor::DeleteCommand>(g_Map, g_Sel.kind, g_Sel.index));
        g_Sel.has = false;
    }

    // Last-published payloads. Pushing only on change keeps the editor from
    // making a JS call every frame while nothing moves.
    std::string g_LastSelJson, g_LastStatusJson;

    const char* KindName(SelKind k) {
        return (k == SelKind::Box) ? "box" : (k == SelKind::Model) ? "model" : "collider";
    }

    const char* ToolName(Tool t) {
        return (t == Tool::Select) ? "select" : (t == Tool::Move) ? "move"
             : (t == Tool::Rotate) ? "rotate" : "scale";
    }

    // rotEuler is stored in radians; the inspector speaks degrees.
    float Deg(float rad) { return rad * (180.0f / XM_PI); }
    float Rad(float deg) { return deg * (XM_PI / 180.0f); }

    void PublishSelection() {
        char buf[512];
        if (!g_Sel.has || !SelectionIndexValid()) {
            snprintf(buf, sizeof(buf), "{\"has\":false}");
        } else if (g_Sel.kind == SelKind::Collider) {
            const auto& c = g_Map.colliders[g_Sel.index];
            snprintf(buf, sizeof(buf),
                "{\"has\":true,\"kind\":\"collider\",\"index\":%d,"
                "\"collider\":{\"isGround\":%s,\"min\":[%.4f,%.4f,%.4f],\"max\":[%.4f,%.4f,%.4f]}}",
                g_Sel.index, c.isGround ? "true" : "false",
                c.min.x, c.min.y, c.min.z, c.max.x, c.max.y, c.max.z);
        } else {
            const bool isBox = (g_Sel.kind == SelKind::Box);
            const XMFLOAT3 p = isBox ? g_Map.boxes[g_Sel.index].pos      : g_Map.models[g_Sel.index].pos;
            const XMFLOAT3 r = isBox ? g_Map.boxes[g_Sel.index].rotEuler : g_Map.models[g_Sel.index].rotEuler;
            const XMFLOAT3 s = isBox ? g_Map.boxes[g_Sel.index].scale    : g_Map.models[g_Sel.index].scale;
            snprintf(buf, sizeof(buf),
                "{\"has\":true,\"kind\":\"%s\",\"index\":%d,"
                "\"pos\":[%.4f,%.4f,%.4f],\"rot\":[%.2f,%.2f,%.2f],\"scale\":[%.4f,%.4f,%.4f],"
                "\"collider\":null}",
                KindName(g_Sel.kind), g_Sel.index,
                p.x, p.y, p.z, Deg(r.x), Deg(r.y), Deg(r.z), s.x, s.y, s.z);
        }
        if (g_LastSelJson != buf) { g_LastSelJson = buf; UI::PushEditorSelection(buf); }
    }

    void PublishStatus() {
        char buf[256];
        snprintf(buf, sizeof(buf),
            "{\"tool\":\"%s\",\"snap\":%s,\"boxes\":%d,\"models\":%d,\"colliders\":%d,"
            "\"canUndo\":%s,\"canRedo\":%s}",
            ToolName(g_Tool), g_SnapOn ? "true" : "false",
            (int)g_Map.boxes.size(), (int)g_Map.models.size(), (int)g_Map.colliders.size(),
            g_Cmds.CanUndo() ? "true" : "false", g_Cmds.CanRedo() ? "true" : "false");
        if (g_LastStatusJson != buf) { g_LastStatusJson = buf; UI::PushEditorStatus(buf); }
    }
}

void SceneEditor_Initialize()
{
    // A textFocus flag left true by a previous session or a hot reload would
    // silently disable every editor hotkey.
    EditorInput_Reset();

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

    ModelCatalog_Init("resource/model");
    g_CurCatalog = 0;

    // g_Map/g_Cmds/g_Sel outlive a scene teardown, and a leftover command or
    // selection would hold indices into the old map.
    g_Cmds.Clear();
    g_Sel = Selection{};

    UI::PushEditorLayout(EditorInput_Layout().topH, EditorInput_Layout().rightW);
    g_LastSelJson.clear();
    g_LastStatusJson.clear();   // force a fresh publish on the first Update
}

void SceneEditor_Finalize()
{
    // Pairs with Camera_Initialize so the constant buffers and debug text don't leak.
    Camera_Finalize();
    ModelCatalog_Finalize();
}

void SceneEditor_Update([[maybe_unused]] double elapsed_time)
{
    // Decide who owns the mouse this frame before anything reads it.
    EditorInput_BeginFrame();

    // The editor runs in absolute/UI mouse mode (MousePolicy_Apply), so cursor,
    // wheel and buttons live in MSLogger's UI slot and the MODE_GAME values are
    // frozen: use the *UI accessors throughout.
    int mx = MSLogger_GetXUI(), my = MSLogger_GetYUI();
    if (!g_MouseInit) { g_LastMouseX = mx; g_LastMouseY = my; g_LastWheel = MSLogger_GetScrollWheelValueUI(); g_MouseInit = true; }
    float dx = static_cast<float>(mx - g_LastMouseX);
    float dy = static_cast<float>(my - g_LastMouseY);
    g_LastMouseX = mx; g_LastMouseY = my;

    int wheel = MSLogger_GetScrollWheelValueUI();
    float wheelSteps = static_cast<float>(wheel - g_LastWheel) / 120.0f;   // WHEEL_DELTA = 120
    g_LastWheel = wheel;

    const bool alt = KeyLogger_IsPressed(KK_LEFTALT);

    // Alt+button drives the camera.
    if (alt && EditorInput_ViewportOwnsMouse()) {
        if (MSLogger_IsPressedUI(MBT_LEFT))   EditorCamera_Tumble(dx, dy);
        if (MSLogger_IsPressedUI(MBT_MIDDLE)) EditorCamera_Track(dx, dy);
        if (MSLogger_IsPressedUI(MBT_RIGHT))  EditorCamera_Dolly(dx * 0.05f);
    }

    // Q select / W move / E rotate / R scale. Ignored mid-drag: g_Map is already
    // live-modified and the release records a command for the current g_Tool, so
    // switching would leave that change impossible to undo.
    if (!g_Dragging && EditorInput_ViewportOwnsKeys()) {
        if (KeyLogger_IsTrigger(KK_Q)) g_Tool = Tool::Select;
        if (KeyLogger_IsTrigger(KK_W)) g_Tool = Tool::Move;
        if (KeyLogger_IsTrigger(KK_E)) g_Tool = Tool::Rotate;
        if (KeyLogger_IsTrigger(KK_R)) g_Tool = Tool::Scale;
    }

    // B = drop a 1x1x1 box brush at the cursor's ground hit (grid-snapped).
    if (EditorInput_ViewportOwnsKeys() && KeyLogger_IsTrigger(KK_B)) {
        Ray r = EditorPick_ScreenRay(mx, my, EditorCamera_GetView(), EditorCamera_GetProj());
        XMFLOAT3 hit;
        if (!EditorPick_RayGroundY(r, 0.0f, hit)) hit = SelectionCenter();
        editor::PlacedBox box;
        box.pos   = { SnapTo(hit.x, 0.5f), 0.5f, SnapTo(hit.z, 0.5f) };
        box.scale = { 1, 1, 1 };
        auto cmd = std::make_unique<editor::AddBoxCommand>(g_Map, box);
        int idx = cmd->AddedIndex();   // -1 until Do(); read after Execute instead
        g_Cmds.Execute(std::move(cmd));
        g_Sel = { true, SelKind::Box, (int)g_Map.boxes.size() - 1 };
        g_Tool = Tool::Move;
        (void)idx;
    }
    // N = drop the current catalog FBX at the cursor; auto-seed its collider.
    if (EditorInput_ViewportOwnsKeys() && KeyLogger_IsTrigger(KK_N) && ModelCatalog_Count() > 0) {
        Ray r = EditorPick_ScreenRay(mx, my, EditorCamera_GetView(), EditorCamera_GetProj());
        XMFLOAT3 hit;
        if (!EditorPick_RayGroundY(r, 0.0f, hit)) hit = SelectionCenter();
        const char* asset = ModelCatalog_Name(g_CurCatalog % ModelCatalog_Count());
        editor::PlacedModel pm;
        pm.asset = asset;
        pm.pos   = { SnapTo(hit.x, 0.5f), 0.0f, SnapTo(hit.z, 0.5f) };
        editor::EditorCollider col;
        MODEL* mm = ModelCatalog_Get(asset);
        if (mm) { AABB a = ModelGetAABB(mm, pm.pos); col.min = a.min; col.max = a.max; }
        else    { col.min = { pm.pos.x-0.5f, pm.pos.y, pm.pos.z-0.5f }; col.max = { pm.pos.x+0.5f, pm.pos.y+1.0f, pm.pos.z+0.5f }; }
        col.isGround = false; col.ownerModel = (int)g_Map.models.size();
        g_Cmds.Execute(std::make_unique<editor::AddModelCommand>(g_Map, pm, col));
        g_Sel = { true, SelKind::Model, (int)g_Map.models.size() - 1 };
        g_Tool = Tool::Move;
    }
    // [ / ] cycle which catalog model N drops.
    if (EditorInput_ViewportOwnsKeys() && KeyLogger_IsTrigger(KK_OEMOPENBRACKETS))  g_CurCatalog = (g_CurCatalog + ModelCatalog_Count() - 1) % (ModelCatalog_Count() > 0 ? ModelCatalog_Count() : 1);
    if (EditorInput_ViewportOwnsKeys() && KeyLogger_IsTrigger(KK_OEMCLOSEBRACKETS)) g_CurCatalog = (g_CurCatalog + 1) % (ModelCatalog_Count() > 0 ? ModelCatalog_Count() : 1);

    // No Alt: gizmo or pick. A drag live-applies so the user sees it and the
    // release pushes ONE command with before/after; otherwise a click ray-picks.
    // `g_Dragging ||` is load-bearing: ownership unlatches on release, so releasing
    // over the inspector would skip the release branch and leave the editor stuck
    // dragging. A drag can only have started in the viewport.
    if (!alt && (g_Dragging || EditorInput_ViewportOwnsMouse())) {
        Ray ray = EditorPick_ScreenRay(mx, my, EditorCamera_GetView(), EditorCamera_GetProj());
        // XOR: Ctrl inverts the toolbar toggle rather than hard-coding "Ctrl = free".
        const bool ctrlSnap = (g_SnapOn != KeyLogger_IsPressed(KK_LEFTCONTROL));

        if (g_Dragging) {
            if (!SelectionIndexValid()) {
                // Selection invalidated mid-drag (Delete/Undo/Redo): abandon the
                // drag without a command. The change so far belongs to the command
                // that invalidated it.
                g_Dragging = false; g_HotAxis = GizmoAxis::None;
            } else if (MSLogger_IsPressedUI(MBT_LEFT)) {
                if (g_Tool == Tool::Move) {
                    XMFLOAT3 off = EditorGizmo_DragTranslate(ray);
                    XMFLOAT3 np = { g_DragBeforeA.x + off.x, g_DragBeforeA.y + off.y, g_DragBeforeA.z + off.z };
                    if (ctrlSnap) { np.x = SnapTo(np.x, 0.5f); np.y = SnapTo(np.y, 0.5f); np.z = SnapTo(np.z, 0.5f); }
                    // live-apply so the user sees it; command captures before/after on release
                    if (g_Sel.kind == SelKind::Box)        g_Map.boxes[g_Sel.index].pos = np;
                    else if (g_Sel.kind == SelKind::Model)  g_Map.models[g_Sel.index].pos = np;
                    else { auto& c = g_Map.colliders[g_Sel.index];
                           XMFLOAT3 d = { np.x-c.min.x, np.y-c.min.y, np.z-c.min.z };
                           c.min = np; c.max = { c.max.x+d.x, c.max.y+d.y, c.max.z+d.z }; }
                }
                else if (g_Tool == Tool::Scale) {
                    XMFLOAT3 f = EditorGizmo_DragScale(ray);
                    if (g_Sel.kind == SelKind::Box)
                        g_Map.boxes[g_Sel.index].scale = { g_DragBeforeA.x*f.x, g_DragBeforeA.y*f.y, g_DragBeforeA.z*f.z };
                    else if (g_Sel.kind == SelKind::Model)
                        g_Map.models[g_Sel.index].scale = { g_DragBeforeA.x*f.x, g_DragBeforeA.y*f.y, g_DragBeforeA.z*f.z };
                    else { // Collider: scale extents about center
                        XMFLOAT3 ctr = { (g_DragBeforeA.x+g_DragBeforeB.x)*0.5f, (g_DragBeforeA.y+g_DragBeforeB.y)*0.5f, (g_DragBeforeA.z+g_DragBeforeB.z)*0.5f };
                        XMFLOAT3 half = { (g_DragBeforeB.x-g_DragBeforeA.x)*0.5f*f.x, (g_DragBeforeB.y-g_DragBeforeA.y)*0.5f*f.y, (g_DragBeforeB.z-g_DragBeforeA.z)*0.5f*f.z };
                        g_Map.colliders[g_Sel.index].min = { ctr.x-half.x, ctr.y-half.y, ctr.z-half.z };
                        g_Map.colliders[g_Sel.index].max = { ctr.x+half.x, ctr.y+half.y, ctr.z+half.z };
                    }
                }
                else if (g_Tool == Tool::Rotate) {
                    float ang = EditorGizmo_DragRotate(ray, SelectionCenter());
                    const bool snap = (g_SnapOn != KeyLogger_IsPressed(KK_LEFTCONTROL));
                    if (snap) ang = SnapTo(ang, XM_PI/12.0f);   // 15 degrees
                    XMFLOAT3 e = g_DragBeforeA;
                    if (g_HotAxis==GizmoAxis::X) e.x += ang; else if (g_HotAxis==GizmoAxis::Y) e.y += ang; else e.z += ang;
                    if (g_Sel.kind == SelKind::Box)   g_Map.boxes[g_Sel.index].rotEuler = e;
                    else if (g_Sel.kind == SelKind::Model) g_Map.models[g_Sel.index].rotEuler = e;
                }
            } else {
                // Release: record an undoable command from before/after.
                if (g_Tool == Tool::Move) {
                    XMFLOAT3 after = SelectionMovePos();
                    g_Cmds.Execute(std::make_unique<editor::MoveCommand>(g_Map, g_Sel.kind, g_Sel.index, g_DragBeforeA, after));
                }
                else if (g_Tool == Tool::Scale) {
                    if (g_Sel.kind == SelKind::Collider)
                        g_Cmds.Execute(std::make_unique<editor::ScaleCommand>(g_Map, g_Sel.kind, g_Sel.index, g_DragBeforeA, g_DragBeforeB, g_Map.colliders[g_Sel.index].min, g_Map.colliders[g_Sel.index].max));
                    else {
                        XMFLOAT3 after = (g_Sel.kind==SelKind::Box) ? g_Map.boxes[g_Sel.index].scale : g_Map.models[g_Sel.index].scale;
                        g_Cmds.Execute(std::make_unique<editor::ScaleCommand>(g_Map, g_Sel.kind, g_Sel.index, g_DragBeforeA, XMFLOAT3{0,0,0}, after, XMFLOAT3{0,0,0}));
                    }
                }
                else if (g_Tool == Tool::Rotate) {
                    XMFLOAT3 after = (g_Sel.kind==SelKind::Box) ? g_Map.boxes[g_Sel.index].rotEuler : g_Map.models[g_Sel.index].rotEuler;
                    g_Cmds.Execute(std::make_unique<editor::RotateCommand>(g_Map, g_Sel.index, g_Sel.kind, g_DragBeforeA, after));
                }
                g_Dragging = false;
                g_HotAxis = GizmoAxis::None;
            }
        } else if (MSLogger_IsTriggerUI(MBT_LEFT)) {
            GizmoAxis axis = GizmoAxis::None;
            if (g_Sel.has && g_Tool == Tool::Move)
                axis = EditorGizmo_PickAxis(SelectionCenter(), EditorCamera_GetEye(), mx, my, EditorCamera_GetView(), EditorCamera_GetProj());
            else if (g_Sel.has && g_Tool == Tool::Scale)
                axis = EditorGizmo_PickAxis(SelectionCenter(), EditorCamera_GetEye(), mx, my, EditorCamera_GetView(), EditorCamera_GetProj());
            else if (g_Sel.has && g_Tool == Tool::Rotate)
                axis = EditorGizmo_PickRing(SelectionCenter(), EditorCamera_GetEye(), mx, my, EditorCamera_GetView(), EditorCamera_GetProj());

            if (axis != GizmoAxis::None) {
                g_Dragging = true; g_HotAxis = axis;
                if (g_Tool == Tool::Move) {
                    g_DragBeforeA = SelectionMovePos();
                    EditorGizmo_BeginDrag(axis, SelectionCenter(), ray, EditorCamera_GetEye());
                } else if (g_Tool == Tool::Scale) {
                    if (g_Sel.kind == SelKind::Collider) { g_DragBeforeA = g_Map.colliders[g_Sel.index].min; g_DragBeforeB = g_Map.colliders[g_Sel.index].max; }
                    else if (g_Sel.kind == SelKind::Box)  g_DragBeforeA = g_Map.boxes[g_Sel.index].scale;
                    else                                  g_DragBeforeA = g_Map.models[g_Sel.index].scale;
                    EditorGizmo_BeginDrag(axis, SelectionCenter(), ray, EditorCamera_GetEye());
                } else { // Rotate
                    if (g_Sel.kind == SelKind::Box)   g_DragBeforeA = g_Map.boxes[g_Sel.index].rotEuler;
                    else if (g_Sel.kind == SelKind::Model) g_DragBeforeA = g_Map.models[g_Sel.index].rotEuler;
                    else { g_HotAxis = GizmoAxis::None; g_Dragging = false; /* colliders don't rotate */ }
                    if (g_Dragging) EditorGizmo_BeginRingDrag(axis, SelectionCenter(), ray);
                }
            } else {
                g_Sel = PickNearest(ray);   // click selects / deselects
            }
        }
    }

    // Delete and undo/redo clear the selection so no stale index points at a
    // shifted or removed element.
    const bool ctrl = KeyLogger_IsPressed(KK_LEFTCONTROL);
    const bool keys = EditorInput_ViewportOwnsKeys();
    if (keys && KeyLogger_IsTrigger(KK_DELETE) && g_Sel.has) DoDelete();
    if (keys && ctrl && KeyLogger_IsTrigger(KK_Z)) { g_Cmds.Undo(); g_Sel.has = false; }
    if (keys && ctrl && KeyLogger_IsTrigger(KK_Y)) { g_Cmds.Redo(); g_Sel.has = false; }

    if (wheelSteps != 0.0f && EditorInput_ViewportOwnsWheel()) EditorCamera_Dolly(wheelSteps);   // wheel dollies (Maya), no Alt needed

    // Framing: F frames the selection (whole map if nothing is selected), A frames all.
    if (keys && KeyLogger_IsTrigger(KK_F)) {
        AABB a;
        if (g_Sel.has && SelectableAABB(g_Sel.kind, g_Sel.index, a))
            EditorCamera_FrameBounds(a.min, a.max);
        else { DirectX::XMFLOAT3 mn, mx2; MapWorldBounds(mn, mx2); EditorCamera_FrameBounds(mn, mx2); }
    }
    if (keys && KeyLogger_IsTrigger(KK_A)) { DirectX::XMFLOAT3 mn, mx2; MapWorldBounds(mn, mx2); EditorCamera_FrameBounds(mn, mx2); }

    if (keys && KeyLogger_IsTrigger(KK_F9))  DoSave();
    if (keys && KeyLogger_IsTrigger(KK_F10)) DoReload();

    PublishSelection();
    PublishStatus();
}

void SceneEditor_Draw()
{
    // World geometry renders into the HDR target with depth; the collision/
    // spawn/gizmo overlays below are 2D on the back buffer.
    Renderer_BeginScene();

    Sampler_SetFilterAnisotropic();
    // Same ambient source as the game scene: the map env when authored, else
    // the historical default.
    if (Map_HasEnvironment()) {
        Light_SetAmbient(Map_GetAmbient());
    } else {
        Light_SetAmbient({ 0.5f, 0.5f, 0.5f });
    }

    XMFLOAT4X4 v4 = EditorCamera_GetView();
    XMFLOAT4X4 p4 = EditorCamera_GetProj();
    XMMATRIX view = XMLoadFloat4x4(&v4);
    XMMATRIX proj = XMLoadFloat4x4(&p4);
    Camera_SetMatrixToShader(view, proj);

    XMFLOAT3 sunDir  = { 0.0f, -1.0f, 0.0f };
    XMFLOAT3 sunColor = { 1.0f, 1.0f, 1.0f };
    XMFLOAT3 authored;
    if (Map_GetDirectionalLight(&authored, &sunColor)) {
        sunDir = authored;
    }
    XMFLOAT4 dir;
    XMStoreFloat4(&dir, XMVector3Normalize(XMLoadFloat3(&sunDir)));
    Light_SetDirectionalWorld(dir, { sunColor.x, sunColor.y, sunColor.z, 1.0f });
    Light_SetSpecularWorld(EditorCamera_GetEye(), 4.0f, { 0.3f, 0.3f, 0.3f, 1.0f });

    // Fog from the map env (same source as the game scene).
    if (Map_HasEnvironment()) {
        Light_SetFog(true, Map_GetFogColor(), Map_GetFogStart(), Map_GetFogEnd());
    } else {
        Light_SetFog(false, { 0.0f, 0.0f, 0.0f }, 0.0f, 0.0f);
    }

    // Keep the point-light cbuffer populated with the lights closest to the
    // editor camera as it orbits / pans through the scene.
    Map_UpdatePointLightsNearCamera(EditorCamera_GetEye());

    // Single upload point for all lighting cbuffers (see light.cpp).
    Light_Flush();

    // Ground plane (same Y offset as the game scene).
    MeshField_Draw(XMMatrixTranslation(0.0f, -1.0f, 0.0f));

    // Box brushes: scaled cubes (mirrors Map_Draw's transform).
    Cube_SetUVMode(CUBE_UV_PER_FACE);
    for (const auto& b : g_Map.boxes)
    {
        XMMATRIX w = XMMatrixScaling(b.scale.x, b.scale.y, b.scale.z)
                   * XMMatrixRotationRollPitchYaw(b.rotEuler.x, b.rotEuler.y, b.rotEuler.z)
                   * XMMatrixTranslation(b.pos.x, b.pos.y, b.pos.z);
        Cube_Draw(g_CubeTexId, w);
    }

    // Placed FBX props (skip any that failed to load / resolve).
    for (const auto& m : g_Map.models) {
        MODEL* model = ModelCatalog_Get(m.asset.c_str());
        if (!model) continue;
        XMMATRIX w = XMMatrixScaling(m.scale.x, m.scale.y, m.scale.z)
                   * XMMatrixRotationRollPitchYaw(m.rotEuler.x, m.rotEuler.y, m.rotEuler.z)
                   * XMMatrixTranslation(m.pos.x, m.pos.y, m.pos.z);
        ModelDraw(model, w);
    }

    // Tone-map the 3D world into the back buffer before the depth-off overlays.
    Renderer_EndScene();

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

    // Manipulator for the active tool (drawn with the same depth-off debug lines).
    if (g_Sel.has && g_Tool != Tool::Select) {
        XMFLOAT3 gc = SelectionCenter();
        XMFLOAT3 eye = EditorCamera_GetEye();
        GizmoAxis hot = g_Dragging ? g_HotAxis : GizmoAxis::None;
        if (g_Tool == Tool::Move)   EditorGizmo_DrawTranslate(gc, eye, hot, view * proj);
        if (g_Tool == Tool::Scale)  EditorGizmo_DrawScale(gc, eye, hot, view * proj);
        if (g_Tool == Tool::Rotate) EditorGizmo_DrawRotate(gc, eye, hot, view * proj);
    }

    Direct3D_SetDepthEnable(true);
    Sprite_Begin();
}

// Bridge entry points, reached from inside a JS callback (UI::Render). They
// only touch editor state.

void SceneEditor_SetTool(int tool)
{
    if (g_Dragging) return;                       // same rule as the Q/W/E/R hotkeys
    switch (tool) {
    case 1:  g_Tool = Tool::Move;   break;
    case 2:  g_Tool = Tool::Rotate; break;
    case 3:  g_Tool = Tool::Scale;  break;
    default: g_Tool = Tool::Select; break;
    }
}

void SceneEditor_SetSnap(bool on) { g_SnapOn = on; }

void SceneEditor_Undo() { if (g_Dragging) return; g_Cmds.Undo(); g_Sel.has = false; }
void SceneEditor_Redo() { if (g_Dragging) return; g_Cmds.Redo(); g_Sel.has = false; }
void SceneEditor_DeleteSelection() { if (g_Dragging) return; DoDelete(); }
void SceneEditor_Save()   { DoSave(); }
void SceneEditor_Reload() { if (g_Dragging) return; DoReload(); }

void SceneEditor_SetTransform(const char* field, float x, float y, float z)
{
    if (!field || g_Dragging) return;             // never accept a typed edit mid-drag
    if (!g_Sel.has || !SelectionIndexValid()) return;
    // A non-numeric JS value arrives as NaN (JSValueToFloat's ToNumber). Stored in
    // g_Map it would print as "nan" in every later PublishSelection, breaking the
    // page's JSON.parse for good.
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return;

    const std::string f = field;
    const XMFLOAT3 v { x, y, z };

    if (f == "pos") {
        // MoveCommand tracks the min corner for colliders; SelectionMovePos()
        // already returns the right value per kind.
        g_Cmds.Execute(std::make_unique<editor::MoveCommand>(
            g_Map, g_Sel.kind, g_Sel.index, SelectionMovePos(), v));
    }
    else if (f == "rot") {
        if (g_Sel.kind == SelKind::Collider) return;      // AABBs do not rotate
        const XMFLOAT3 before = (g_Sel.kind == SelKind::Box)
            ? g_Map.boxes[g_Sel.index].rotEuler : g_Map.models[g_Sel.index].rotEuler;
        const XMFLOAT3 after { Rad(x), Rad(y), Rad(z) };  // page sends degrees
        g_Cmds.Execute(std::make_unique<editor::RotateCommand>(
            g_Map, g_Sel.index, g_Sel.kind, before, after));
    }
    else if (f == "scale") {
        if (g_Sel.kind == SelKind::Collider) return;      // colliders scale via cmin/cmax
        const XMFLOAT3 before = (g_Sel.kind == SelKind::Box)
            ? g_Map.boxes[g_Sel.index].scale : g_Map.models[g_Sel.index].scale;
        g_Cmds.Execute(std::make_unique<editor::ScaleCommand>(
            g_Map, g_Sel.kind, g_Sel.index, before, XMFLOAT3{0,0,0}, v, XMFLOAT3{0,0,0}));
    }
    else if (f == "cmin" || f == "cmax") {
        if (g_Sel.kind != SelKind::Collider) return;
        const auto& c = g_Map.colliders[g_Sel.index];
        const XMFLOAT3 beforeMin = c.min, beforeMax = c.max;
        const XMFLOAT3 afterMin = (f == "cmin") ? v : beforeMin;
        const XMFLOAT3 afterMax = (f == "cmax") ? v : beforeMax;
        g_Cmds.Execute(std::make_unique<editor::ScaleCommand>(
            g_Map, g_Sel.kind, g_Sel.index, beforeMin, beforeMax, afterMin, afterMax));
    }
}

void SceneEditor_SetColliderGround(bool isGround)
{
    if (g_Dragging) return;
    if (!g_Sel.has || !SelectionIndexValid()) return;
    if (g_Sel.kind != SelKind::Collider) return;
    // Not undoable: there is no command type for a bool field yet.
    g_Map.colliders[g_Sel.index].isGround = isGround;
}

void SceneEditor_RequestRepublish()
{
    // Makes the next PublishSelection/PublishStatus push even if the JSON is unchanged.
    g_LastSelJson.clear();
    g_LastStatusJson.clear();
}

#endif // EDITOR_ENABLED
