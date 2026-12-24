#include "EditorActionRegistry.h"
#include "ShortcutManager.h"
#include "Application.h"
#include "ToolBar.h"
#include "PIEManager.h"
#include "SceneDocument.h"
#include "EntityClipboard.h"
#include "SelectionManager.h"
#include "SceneManager.h"
#include "HierarchyPanel.h"
#include "SceneViewportPanel.h"
#include "GraphPanel.h"
#include "HotReloadManager.h"
#include "ModuleBuildManager.h"
#include "ModuleHotReloadManager.h"
#include "ShaderHotReloadManager.h"
#include "ImGuiManager.h"
#include <SDL3/SDL_events.h>
#include "AnimatorGraphPanel.h"
#if BAM_WITH_TIMELINE_MODULE
#include "AnimationTimelinePanel.h"
#endif
#include "ParticleEditorPanel.h"
#include "VFXEditorPanel.h"
#include "UnifiedSettingsPanel.h"
#include "PrefabEditorPanel.h"
#include "SpriteEditor.h"
#if BAM_WITH_TERRAIN_MODULE
#include "TerrainLayerEditor.h"
#include "FoliageTypeEditor.h"
#endif
#include "PhysicsMaterialEditor.h"
#if BAM_WITH_AI_MODULE
#include "AIGraphEditor.h"
#endif
#include "PluginResourceEditor.h"
#include "ContentBrowserPanel.h"
#include "PreviewViewportWidget.h"
#include "UIViewportPanel.h"
#include "ModelEditor.h"
#include "MaterialEditor.h"
#if BAM_WITH_TILEMAP_MODULE
#include "TilePalettePanel.h"
#endif
#if BAM_WITH_TERRAIN_MODULE
#include "TerrainEditor.h"
#endif
#include "TerminalPanel.h"
#include "EditorCameraController.h"
#include "NotificationManager.h"
#include "ProjectSessionManager.h"
#include <fmt/core.h>
#include <tuple>

BEGIN(Editor)

// 속도 단축키 대상: 호버·포커스된 프리뷰 위젯이 우선이고, 없으면 포커스된 씬 뷰포트만 대상으로 한다.
static EditorCameraController* FindShortcutCameraController()
{
    if (auto* preview = PreviewViewportWidget::GetShortcutTarget()) return preview->GetCameraController();
    auto* vp = SceneViewportPanel::GetActiveSceneViewport();
    return (vp && vp->IsFocused()) ? vp->GetCameraController() : nullptr;
}

void EditorActionRegistry::RegisterDocumentHistory(std::string_view prefix, const char* categoryKey,
    EShortcutContext context, std::function<ResourceEditorInterface*()> findPanel, std::wstring_view panelScope)
{
    auto& shortcuts = ShortcutManager::Get();
    const auto registerAction = [&](const char* suffix, const char* key, Engine::EKeyCode chord,
        bool (ResourceEditorInterface::*canRun)() const, void (ResourceEditorInterface::*run)()) {
        shortcuts.RegisterAction({
            .Id = std::string(prefix) + suffix,
            .DisplayNameKey = key,
            .CategoryKey = categoryKey,
            .Context = context,
            .DefaultChord = ShortcutChord(chord, EModifierKey::Ctrl),
            .ExecuteHandler = [findPanel, run] {
                if (auto* panel = findPanel()) (panel->*run)();
            },
            .CanExecute = [findPanel, canRun] {
                const auto* panel = findPanel();
                return panel && panel->IsOpen() && (panel->*canRun)();
            },
            .PanelScope = std::wstring(panelScope)
        });
    };
    registerAction(".Undo", "EditorCommon.Undo", Engine::EKeyCode::Z,
        &ResourceEditorInterface::CanUndoDocument, &ResourceEditorInterface::UndoDocument);
    registerAction(".Redo", "EditorCommon.Redo", Engine::EKeyCode::Y,
        &ResourceEditorInterface::CanRedoDocument, &ResourceEditorInterface::RedoDocument);
}

void EditorActionRegistry::RegisterAll()
{
    auto& sm = ShortcutManager::Get();

    RegisterDocumentHistory("Animator", "AnimatorGraph.Title", EShortcutContext::AnimatorGraph, [] {
        return AnimatorGraphPanel::GetActivePanel();
    });
    RegisterDocumentHistory("Graph", "GraphPanel.Title", EShortcutContext::GraphEditor, [] {
        return GraphPanel::GetActiveGraphPanel();
    });
    RegisterDocumentHistory("ModelEditor", "ResourceEditor.ModelTitle", EShortcutContext::ModelEditor, [] {
        return dynamic_cast<ModelEditor*>(ImGuiManager::Get().GetImGuiPanel(L"Model Editor"));
    });
    RegisterDocumentHistory("MaterialEditor", "ResourceEditor.MaterialTitle", EShortcutContext::MaterialEditor, [] {
        return dynamic_cast<MaterialEditor*>(ImGuiManager::Get().GetImGuiPanel(L"Material Editor"));
    });
    RegisterDocumentHistory("SpriteEditor", "ResourceEditor.SpriteTitle", EShortcutContext::SpriteEditor, [] {
        return dynamic_cast<SpriteEditor*>(ImGuiManager::Get().GetImGuiPanel(L"Sprite Editor"));
    });
#if BAM_WITH_TERRAIN_MODULE
    RegisterDocumentHistory("TerrainLayerEditor", "ResourceEditor.TerrainLayerTitle", EShortcutContext::TerrainLayerEditor, [] {
        return dynamic_cast<TerrainLayerEditor*>(ImGuiManager::Get().GetImGuiPanel(L"Terrain Layer Editor"));
    });
    RegisterDocumentHistory("FoliageTypeEditor", "ResourceEditor.FoliageTypeTitle", EShortcutContext::FoliageTypeEditor, [] {
        return dynamic_cast<FoliageTypeEditor*>(ImGuiManager::Get().GetImGuiPanel(L"Foliage Type Editor"));
    });
#endif
    RegisterDocumentHistory("PhysicsMaterialEditor", "ResourceEditor.PhysicsMaterialTitle", EShortcutContext::PhysicsMaterialEditor, [] {
        return dynamic_cast<PhysicsMaterialEditor*>(ImGuiManager::Get().GetImGuiPanel(L"Physics Material Editor"));
    });
#if BAM_WITH_AI_MODULE
    RegisterDocumentHistory("AIGraph", "ResourceEditor.AIGraphTitle", EShortcutContext::AIGraphEditor, [] {
        return dynamic_cast<AIGraphEditor*>(ImGuiManager::Get().GetImGuiPanel(L"AI Graph Editor"));
    });
#endif
    RegisterDocumentHistory("Prefab", "ResourceEditor.PrefabTitle", EShortcutContext::PrefabEditor, [] {
        return dynamic_cast<PrefabEditorPanel*>(ImGuiManager::Get().GetImGuiPanel(L"Prefab Editor"));
    });

    // =========================================================================================
    // [Edit Actions] (Global Context)
    // =========================================================================================
    sm.RegisterAction({
        .Id = "Edit.Undo",
        .DisplayNameKey = "EditorCommon.Undo",
        .CategoryKey = "EditorMenu.Edit",
        .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::Z, EModifierKey::Ctrl),
        .ExecuteHandler = []() { Application::Get().GetEditHistory().Undo(); },
        .CanExecute = []() {
            auto& h = Application::Get().GetEditHistory();
            return h.ShortcutsAllowed() && h.CanUndo();
        },
        .AllowRepeat = true
    });

    sm.RegisterAction({
        .Id = "Edit.Redo",
        .DisplayNameKey = "EditorCommon.Redo",
        .CategoryKey = "EditorMenu.Edit",
        .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::Y, EModifierKey::Ctrl),
        .ExecuteHandler = []() { Application::Get().GetEditHistory().Redo(); },
        .CanExecute = []() {
            auto& h = Application::Get().GetEditHistory();
            return h.ShortcutsAllowed() && h.CanRedo();
        },
        .AllowRepeat = true
    });

    sm.RegisterAction({
        .Id = "Edit.Copy",
        .DisplayNameKey = "EditorCommon.Copy",
        .CategoryKey = "EditorMenu.Edit",
        .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::C, EModifierKey::Ctrl),
        .ExecuteHandler = []() {
            if (auto* scene = SceneManager::Get().GetCurrentScene())
                EntityClipboard::CopySelected(scene);
        },
        .CanExecute = []() {
            auto& h = Application::Get().GetEditHistory();
            if (!h.ShortcutsAllowed() || !PIEManager::Get().IsEditing()) return false;
            return !SelectionManager::Get().GetSelectedEntities().empty();
        }
    });

    sm.RegisterAction({
        .Id = "Edit.Paste",
        .DisplayNameKey = "EditorCommon.Paste",
        .CategoryKey = "EditorMenu.Edit",
        .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::V, EModifierKey::Ctrl),
        .ExecuteHandler = []() {
            if (auto* scene = SceneManager::Get().GetCurrentScene())
                EntityClipboard::Paste(scene);
        },
        .CanExecute = []() {
            auto& h = Application::Get().GetEditHistory();
            return h.ShortcutsAllowed() && PIEManager::Get().IsEditing() && EntityClipboard::HasData();
        }
    });

    sm.RegisterAction({
        .Id = "Edit.PasteAsChild",
        .DisplayNameKey = "EditorCommon.PasteAsChild",
        .CategoryKey = "EditorMenu.Edit",
        .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::V, EModifierKey::Ctrl | EModifierKey::Shift),
        .ExecuteHandler = []() {
            if (auto* scene = SceneManager::Get().GetCurrentScene())
            {
                const auto parent = SelectionManager::Get().GetPrimarySelectedEntity();
                EntityClipboard::Paste(scene, parent);
            }
        },
        .CanExecute = []() {
            auto& h = Application::Get().GetEditHistory();
            return h.ShortcutsAllowed() && PIEManager::Get().IsEditing() && EntityClipboard::HasData();
        }
    });

    sm.RegisterAction({
        .Id = "Edit.Duplicate",
        .DisplayNameKey = "Action.Edit.Duplicate",
        .CategoryKey = "EditorMenu.Edit",
        .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::D, EModifierKey::Ctrl),
        .ExecuteHandler = []() {
            if (auto* scene = SceneManager::Get().GetCurrentScene())
            {
                if (EntityClipboard::CopySelected(scene))
                    EntityClipboard::Paste(scene);
            }
        },
        .CanExecute = []() {
            auto& h = Application::Get().GetEditHistory();
            if (!h.ShortcutsAllowed() || !PIEManager::Get().IsEditing()) return false;
            return !SelectionManager::Get().GetSelectedEntities().empty();
        }
    });

    sm.RegisterAction({
        .Id = "Edit.Delete",
        .DisplayNameKey = "Action.Edit.Delete",
        .CategoryKey = "EditorMenu.Edit",
        .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::Delete),
        .ExecuteHandler = []() {
            if (auto* scene = SceneManager::Get().GetCurrentScene())
                HierarchyPanel::DeleteSelectedEntities(scene);
        },
        .CanExecute = []() {
            const auto* animatorPanel = AnimatorGraphPanel::GetActivePanel();
            if (animatorPanel && animatorPanel->IsOpen() && animatorPanel->IsFocused())
                return false;

#if BAM_WITH_TIMELINE_MODULE
            const auto* timelinePanel = AnimationTimelinePanel::GetActivePanel();
            if (timelinePanel && timelinePanel->IsOpen() && timelinePanel->IsFocused())
                return false;
#endif

            auto& history = Application::Get().GetEditHistory();
            auto& selection = SelectionManager::Get();
            return history.ShortcutsAllowed() && PIEManager::Get().IsEditing() &&
                !selection.IsPrimarySelectionLocked() && !selection.GetSelectedEntities().empty();
        }
    });

    sm.RegisterAction({
        .Id = "Edit.Deselect",
        .DisplayNameKey = "Action.Edit.Deselect",
        .CategoryKey = "EditorMenu.Edit",
        .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::Escape),
        .ExecuteHandler = []() { SelectionManager::Get().ClearSelection(); },
        .CanExecute = []() { return !SelectionManager::Get().GetSelectedEntities().empty(); }
    });

    // =========================================================================================
    // [File / Scene Actions] (Global Context)
    // =========================================================================================
    sm.RegisterAction({
        .Id = "Project.OpenHub",
        .DisplayNameKey = "Action.Project.OpenHub",
        .CategoryKey = "EditorMenu.File",
        .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::O, EModifierKey::Ctrl | EModifierKey::Shift),
        .ExecuteHandler = []() { ImGuiManager::Get().OpenProjectHub(); },
        .CanExecute = []() {
            return PIEManager::Get().IsEditing() &&
                (!ProjectSessionManager::IsCreated() || !ProjectSessionManager::Get().IsSwitching());
        }
    });

    sm.RegisterAction({
        .Id = "File.NewScene",
        .DisplayNameKey = "Action.File.NewScene",
        .CategoryKey = "Viewport.Scene",
        .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::N, EModifierKey::Ctrl),
        .ExecuteHandler = []() { ToolBar::NewScene(); },
        .CanExecute = []() { return PIEManager::Get().IsEditing(); }
    });

    sm.RegisterAction({
        .Id = "File.SaveScene",
        .DisplayNameKey = "Action.File.SaveScene",
        .CategoryKey = "Viewport.Scene",
        .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::S, EModifierKey::Ctrl),
        .ExecuteHandler = []() { ToolBar::SaveScene(); },
                       .CanExecute = []() {
            for (const auto* panel : ImGuiManager::Get().GetImGuiPanels())
            {
                if (!panel || !panel->IsOpen() || !panel->IsFocused())
                    continue;

                if (dynamic_cast<const PrefabEditorPanel*>(panel))
                    return false;

                if (dynamic_cast<const ResourceEditorInterface*>(panel))
                    return false;

                if (const auto* pluginEditor = dynamic_cast<const PluginResourceEditor*>(panel))
                {
                    if (pluginEditor->HasSaveAction())
                        return false;
                }
            }

            const auto* document = Application::Get().GetSceneDocument();
            return PIEManager::Get().IsEditing() && document && document->CanSave();
        }
    });

    sm.RegisterAction({
        .Id = "File.SaveSceneAs",
        .DisplayNameKey = "Action.File.SaveSceneAs",
        .CategoryKey = "Viewport.Scene",
        .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::S, EModifierKey::Ctrl | EModifierKey::Shift),
        .ExecuteHandler = []() { ToolBar::SaveScene(true); },
        .CanExecute = []() {
            const auto* document = Application::Get().GetSceneDocument();
            return PIEManager::Get().IsEditing() && document && document->CanSave();
        }
    });

    // Resource saves use the same handler and predicate from the panel UI and the shortcut.
    const auto registerResourceSave = [&sm](const char* id, EShortcutContext context, auto findPanel) {
        sm.RegisterAction({
            .Id = id,
            .DisplayNameKey = "EditorCommon.Save",
            .CategoryKey = "Shortcuts.CategoryEditor",
            .Context = context,
            .DefaultChord = ShortcutChord(Engine::EKeyCode::S, EModifierKey::Ctrl),
            .ExecuteHandler = [findPanel] {
                if (auto* panel = findPanel()) panel->SaveResource();
            },
            .CanExecute = [findPanel] {
                const auto* panel = findPanel();
                return panel && panel->CanSaveDocument();
            }
        });
    };
    registerResourceSave("ModelEditor.Save", EShortcutContext::ModelEditor, [] {
        return dynamic_cast<ModelEditor*>(ImGuiManager::Get().GetImGuiPanel(L"Model Editor"));
    });
    registerResourceSave("MaterialEditor.Save", EShortcutContext::MaterialEditor, [] {
        return dynamic_cast<MaterialEditor*>(ImGuiManager::Get().GetImGuiPanel(L"Material Editor"));
    });
#if BAM_WITH_TERRAIN_MODULE
    registerResourceSave("TerrainLayerEditor.Save", EShortcutContext::TerrainLayerEditor, [] {
        return dynamic_cast<TerrainLayerEditor*>(ImGuiManager::Get().GetImGuiPanel(L"Terrain Layer Editor"));
    });
    registerResourceSave("FoliageTypeEditor.Save", EShortcutContext::FoliageTypeEditor, [] {
        return dynamic_cast<FoliageTypeEditor*>(ImGuiManager::Get().GetImGuiPanel(L"Foliage Type Editor"));
    });
#endif
    registerResourceSave("PhysicsMaterialEditor.Save", EShortcutContext::PhysicsMaterialEditor, [] {
        return dynamic_cast<PhysicsMaterialEditor*>(ImGuiManager::Get().GetImGuiPanel(L"Physics Material Editor"));
    });
#if BAM_WITH_AI_MODULE
    registerResourceSave("AIGraph.Save", EShortcutContext::AIGraphEditor, [] {
        return dynamic_cast<AIGraphEditor*>(ImGuiManager::Get().GetImGuiPanel(L"AI Graph Editor"));
    });
#endif

    auto findMaterialEditor = []() -> MaterialEditor* {
        return dynamic_cast<MaterialEditor*>(ImGuiManager::Get().GetImGuiPanel(L"Material Editor"));
    };

    sm.RegisterAction({
        .Id = "MaterialEditor.CompileHotReload",
        .DisplayNameKey = "MaterialEditor.CompileHotReload",
        .CategoryKey = "ResourceEditor.MaterialTitle",
        .Context = EShortcutContext::MaterialEditor,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::F7),
        .ExecuteHandler = [findMaterialEditor]() {
            if (auto* panel = findMaterialEditor()) panel->LiveHotReloadShader();
        },
        .CanExecute = [findMaterialEditor]() {
            const auto* panel = findMaterialEditor();
            return panel && panel->IsOpen();
        }
    });

    sm.RegisterAction({
        .Id = "MaterialEditor.AddNode",
        .DisplayNameKey = "MaterialEditor.AddNode",
        .CategoryKey = "ResourceEditor.MaterialTitle",
        .Context = EShortcutContext::MaterialEditor,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::Space),
        .ExecuteHandler = [findMaterialEditor]() {
            if (auto* panel = findMaterialEditor()) panel->OpenAddNodeMenu();
        },
        .CanExecute = [findMaterialEditor]() {
            const auto* panel = findMaterialEditor();
            return panel && panel->IsOpen();
        }
    });

    registerResourceSave("SpriteEditor.Save", EShortcutContext::SpriteEditor, [] {
        return dynamic_cast<SpriteEditor*>(ImGuiManager::Get().GetImGuiPanel(L"Sprite Editor"));
    });

#if BAM_WITH_TIMELINE_MODULE
    sm.RegisterAction({
        .Id = "AnimationTimeline.Save",
        .DisplayNameKey = "EditorCommon.Save",
        .CategoryKey = "Shortcuts.CategoryTimeline",
        .Context = EShortcutContext::AnimationTimeline,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::S, EModifierKey::Ctrl),
        // 패널 이름(L"AnimationTimelinePanel")으로 찾지 않고 다른 Timeline.* 액션과 같이 활성 패널을 쓴다.
        .ExecuteHandler = []() {
            if (auto* panel = AnimationTimelinePanel::GetActivePanel(); panel && panel->IsOpen()) panel->SaveResource();
        },
        .CanExecute = []() {
            const auto* panel = AnimationTimelinePanel::GetActivePanel();
            return panel && panel->IsOpen();
        }
        });

    sm.RegisterAction({
        .Id = "AnimationTimeline.Undo",
        .DisplayNameKey = "EditorCommon.Undo",
        .CategoryKey = "Shortcuts.CategoryTimeline",
        .Context = EShortcutContext::AnimationTimeline,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::Z, EModifierKey::Ctrl),
        .ExecuteHandler = []() {
            if (auto* panel = AnimationTimelinePanel::GetActivePanel()) panel->Undo();
        },
        .CanExecute = []() {
            const auto* panel = AnimationTimelinePanel::GetActivePanel();
            return panel && panel->CanUndo();
        },
        .AllowRepeat = true
        });

    sm.RegisterAction({
        .Id = "AnimationTimeline.Redo",
        .DisplayNameKey = "EditorCommon.Redo",
        .CategoryKey = "Shortcuts.CategoryTimeline",
        .Context = EShortcutContext::AnimationTimeline,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::Y, EModifierKey::Ctrl),
        .ExecuteHandler = []() {
            if (auto* panel = AnimationTimelinePanel::GetActivePanel()) panel->Redo();
        },
        .CanExecute = []() {
            const auto* panel = AnimationTimelinePanel::GetActivePanel();
            return panel && panel->CanRedo();
        },
        .AllowRepeat = true
        });
#endif

#if BAM_WITH_TERRAIN_MODULE
    // ── [Terrain Brush Actions] ──
    // 레이어 선택(1~8)은 지형 브러시가 켜져 있고 페인트 도구일 때만, 반경 조절([ / ])은 브러시가 켜져 있을 때만 실행된다.
    static constexpr Engine::EKeyCode layerKeys[] = { Engine::EKeyCode::Num1, Engine::EKeyCode::Num2, Engine::EKeyCode::Num3, Engine::EKeyCode::Num4,
        Engine::EKeyCode::Num5, Engine::EKeyCode::Num6, Engine::EKeyCode::Num7, Engine::EKeyCode::Num8 };
    static constexpr const char* layerActionIds[] = { "Terrain.Layer.1", "Terrain.Layer.2", "Terrain.Layer.3", "Terrain.Layer.4",
        "Terrain.Layer.5", "Terrain.Layer.6", "Terrain.Layer.7", "Terrain.Layer.8" };
    static constexpr const char* layerNameKeys[] = { "Action.Terrain.Layer1", "Action.Terrain.Layer2", "Action.Terrain.Layer3", "Action.Terrain.Layer4",
        "Action.Terrain.Layer5", "Action.Terrain.Layer6", "Action.Terrain.Layer7", "Action.Terrain.Layer8" };
    for (uint32 layer = 0; layer < 8; ++layer)
    {
        sm.RegisterAction({
            .Id = layerActionIds[layer],
            .DisplayNameKey = layerNameKeys[layer],
            .CategoryKey = "Shortcuts.CategoryTerrain",
            .Context = EShortcutContext::Viewport,
            .DefaultChord = ShortcutChord(layerKeys[layer]),
            .ExecuteHandler = [layer]() { if (auto* editor = TerrainEditor::Get()) editor->SelectPaintLayer(layer); },
            .CanExecute = []() { const auto* editor = TerrainEditor::Get(); return editor && editor->CanUseLayerShortcuts(); }
            });
    }

    sm.RegisterAction({
        .Id = "Terrain.Brush.Smaller",
        .DisplayNameKey = "Action.Terrain.BrushSmaller",
        .CategoryKey = "Shortcuts.CategoryTerrain",
        .Context = EShortcutContext::Viewport,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::LeftBracket),
        .ExecuteHandler = []() { if (auto* editor = TerrainEditor::Get()) editor->AdjustBrushRadius(1.0f / 1.2f); },
        .CanExecute = []() { const auto* editor = TerrainEditor::Get(); return editor && editor->IsSculptingActive(); },
        .AllowRepeat = true
        });

    sm.RegisterAction({
        .Id = "Terrain.Brush.Larger",
        .DisplayNameKey = "Action.Terrain.BrushLarger",
        .CategoryKey = "Shortcuts.CategoryTerrain",
        .Context = EShortcutContext::Viewport,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::RightBracket),
        .ExecuteHandler = []() { if (auto* editor = TerrainEditor::Get()) editor->AdjustBrushRadius(1.2f); },
        .CanExecute = []() { const auto* editor = TerrainEditor::Get(); return editor && editor->IsSculptingActive(); },
        .AllowRepeat = true
        });

    sm.RegisterAction({
        .Id = "Terrain.Brush.Weaker",
        .DisplayNameKey = "Action.Terrain.BrushWeaker",
        .CategoryKey = "Shortcuts.CategoryTerrain",
        .Context = EShortcutContext::Viewport,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::LeftBracket, EModifierKey::Shift),
        .ExecuteHandler = []() { if (auto* editor = TerrainEditor::Get()) editor->AdjustBrushStrength(1.0f / 1.2f); },
        .CanExecute = []() { const auto* editor = TerrainEditor::Get(); return editor && editor->IsSculptingActive(); },
        .AllowRepeat = true
        });

    sm.RegisterAction({
        .Id = "Terrain.Brush.Stronger",
        .DisplayNameKey = "Action.Terrain.BrushStronger",
        .CategoryKey = "Shortcuts.CategoryTerrain",
        .Context = EShortcutContext::Viewport,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::RightBracket, EModifierKey::Shift),
        .ExecuteHandler = []() { if (auto* editor = TerrainEditor::Get()) editor->AdjustBrushStrength(1.2f); },
        .CanExecute = []() { const auto* editor = TerrainEditor::Get(); return editor && editor->IsSculptingActive(); },
        .AllowRepeat = true
        });

    sm.RegisterAction({
        .Id = "Terrain.Mirror.X",
        .DisplayNameKey = "Action.Terrain.MirrorX",
        .CategoryKey = "Shortcuts.CategoryTerrain",
        .Context = EShortcutContext::Viewport,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::M),
        .ExecuteHandler = []() { if (auto* editor = TerrainEditor::Get()) editor->ToggleMirrorX(); },
        .CanExecute = []() { const auto* editor = TerrainEditor::Get(); return editor && editor->IsSculptingActive(); }
        });

    sm.RegisterAction({
        .Id = "Terrain.Mirror.Z",
        .DisplayNameKey = "Action.Terrain.MirrorZ",
        .CategoryKey = "Shortcuts.CategoryTerrain",
        .Context = EShortcutContext::Viewport,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::M, EModifierKey::Shift),
        .ExecuteHandler = []() { if (auto* editor = TerrainEditor::Get()) editor->ToggleMirrorZ(); },
        .CanExecute = []() { const auto* editor = TerrainEditor::Get(); return editor && editor->IsSculptingActive(); }
        });

    // R6: 지형 편집기 모드 탭·도구 전환 단축키
    sm.RegisterAction({
        .Id = "Terrain.ToggleSculpt",
        .DisplayNameKey = "Action.Terrain.ToggleSculpt",
        .CategoryKey = "Shortcuts.CategoryTerrain",
        .Context = EShortcutContext::Viewport,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::T, EModifierKey::Shift),
        .ExecuteHandler = []() { if (auto* editor = TerrainEditor::Get()) editor->ToggleSculpting(); },
        .CanExecute = []() { const auto* editor = TerrainEditor::Get(); return editor && editor->HasTargetTerrain(); }
        });

    const auto registerTerrainTabAction = [&](const char* id, const char* nameKey, Engine::EKeyCode key, auto handler)
        {
            sm.RegisterAction({
                .Id = id,
                .DisplayNameKey = nameKey,
                .CategoryKey = "Shortcuts.CategoryTerrain",
                .Context = EShortcutContext::Viewport,
                .DefaultChord = ShortcutChord(key, EModifierKey::Shift),
                .ExecuteHandler = handler,
                .CanExecute = []() { const auto* editor = TerrainEditor::Get(); return editor && editor->HasTargetTerrain(); }
                });
        };
    registerTerrainTabAction("Terrain.Tool.Manage", "Action.Terrain.ToolManage", Engine::EKeyCode::Num1,
        []() { if (auto* editor = TerrainEditor::Get()) editor->SetActiveTab(ETerrainEditorTab::Manage); });
    registerTerrainTabAction("Terrain.Tool.Sculpt", "Action.Terrain.ToolSculpt", Engine::EKeyCode::Num2,
        []() { if (auto* editor = TerrainEditor::Get()) { editor->SetActiveTab(ETerrainEditorTab::Sculpt); editor->SetTool(ETerrainTool::Sculpt); } });
    registerTerrainTabAction("Terrain.Tool.Paint", "Action.Terrain.ToolPaint", Engine::EKeyCode::Num3,
        []() { if (auto* editor = TerrainEditor::Get()) { editor->SetActiveTab(ETerrainEditorTab::Paint); editor->SetTool(ETerrainTool::Paint); } });
    registerTerrainTabAction("Terrain.Tool.Generate", "Action.Terrain.ToolGenerate", Engine::EKeyCode::Num4,
        []() { if (auto* editor = TerrainEditor::Get()) editor->SetActiveTab(ETerrainEditorTab::Generate); });
    registerTerrainTabAction("Terrain.Tool.Spline", "Action.Terrain.ToolSpline", Engine::EKeyCode::Num5,
        []() { if (auto* editor = TerrainEditor::Get()) editor->SetActiveTab(ETerrainEditorTab::Spline); });
    registerTerrainTabAction("Terrain.Tool.Foliage", "Action.Terrain.ToolFoliage", Engine::EKeyCode::Num6,
        []() { if (auto* editor = TerrainEditor::Get()) editor->SetActiveTab(ETerrainEditorTab::Foliage); });

    sm.RegisterAction({
        .Id = "Terrain.Tool.Attribute",
        .DisplayNameKey = "Action.Terrain.ToolAttribute",
        .CategoryKey = "Shortcuts.CategoryTerrain",
        .Context = EShortcutContext::Viewport,
        .DefaultChord = ShortcutChord(),
        .ExecuteHandler = []() { if (auto* editor = TerrainEditor::Get()) { editor->SetActiveTab(ETerrainEditorTab::Paint); editor->SetTool(ETerrainTool::Attribute); } },
        .CanExecute = []() { const auto* editor = TerrainEditor::Get(); return editor && editor->HasTargetTerrain(); }
        });

    sm.RegisterAction({
        .Id = "Terrain.Tool.CopyPaste",
        .DisplayNameKey = "Action.Terrain.ToolCopyPaste",
        .CategoryKey = "Shortcuts.CategoryTerrain",
        .Context = EShortcutContext::Viewport,
        .DefaultChord = ShortcutChord(),
        .ExecuteHandler = []() { if (auto* editor = TerrainEditor::Get()) { editor->SetActiveTab(ETerrainEditorTab::Sculpt); editor->SetTool(ETerrainTool::CopyPaste); } },
        .CanExecute = []() { const auto* editor = TerrainEditor::Get(); return editor && editor->HasTargetTerrain(); }
        });
#endif

#if BAM_WITH_TILEMAP_MODULE
    // ── [Tile Palette Brush Actions] ──
    sm.RegisterAction({
        .Id = "TilePalette.Paint",
        .DisplayNameKey = "TilePalette.PaintTool",
        .CategoryKey = "Shortcuts.CategoryTilemap",
        .Context = EShortcutContext::Viewport,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::B),
        .ExecuteHandler = []() {
            auto* p = dynamic_cast<TilePalettePanel*>(ImGuiManager::Get().GetImGuiPanel(L"Tile Palette"));
            if (p) p->SetBrushMode(ETileBrushMode::Paint);
        },
        .CanExecute = []() {
            auto* p = dynamic_cast<TilePalettePanel*>(ImGuiManager::Get().GetImGuiPanel(L"Tile Palette"));
            return p && p->IsOpen();
        }
        });

    sm.RegisterAction({
        .Id = "TilePalette.Erase",
        .DisplayNameKey = "TilePalette.EraseTool",
        .CategoryKey = "Shortcuts.CategoryTilemap",
        .Context = EShortcutContext::Viewport,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::E),
        .ExecuteHandler = []() {
            auto* p = dynamic_cast<TilePalettePanel*>(ImGuiManager::Get().GetImGuiPanel(L"Tile Palette"));
            if (p) p->SetBrushMode(ETileBrushMode::Erase);
        },
        .CanExecute = []() {
            auto* p = dynamic_cast<TilePalettePanel*>(ImGuiManager::Get().GetImGuiPanel(L"Tile Palette"));
            return p && p->IsOpen();
        }
        });

    sm.RegisterAction({
        .Id = "TilePalette.BoxFill",
        .DisplayNameKey = "TilePalette.BoxTool",
        .CategoryKey = "Shortcuts.CategoryTilemap",
        .Context = EShortcutContext::Viewport,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::U),
        .ExecuteHandler = []() {
            auto* p = dynamic_cast<TilePalettePanel*>(ImGuiManager::Get().GetImGuiPanel(L"Tile Palette"));
            if (p) p->SetBrushMode(ETileBrushMode::BoxFill);
        },
        .CanExecute = []() {
            auto* p = dynamic_cast<TilePalettePanel*>(ImGuiManager::Get().GetImGuiPanel(L"Tile Palette"));
            return p && p->IsOpen();
        }
        });

    sm.RegisterAction({
        .Id = "TilePalette.Picker",
        .DisplayNameKey = "TilePalette.PickerTool",
        .CategoryKey = "Shortcuts.CategoryTilemap",
        .Context = EShortcutContext::Viewport,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::I),
        .ExecuteHandler = []() {
            auto* p = dynamic_cast<TilePalettePanel*>(ImGuiManager::Get().GetImGuiPanel(L"Tile Palette"));
            if (p) p->SetBrushMode(ETileBrushMode::Picker);
        },
        .CanExecute = []() {
            auto* p = dynamic_cast<TilePalettePanel*>(ImGuiManager::Get().GetImGuiPanel(L"Tile Palette"));
            return p && p->IsOpen();
        }
        });
#endif

    sm.RegisterAction({
        .Id = "File.LoadScene",
        .DisplayNameKey = "Action.File.LoadScene",
        .CategoryKey = "Viewport.Scene",
        .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::O, EModifierKey::Ctrl),
        .ExecuteHandler = []() { ToolBar::LoadScene(); },
        .CanExecute = []() { return PIEManager::Get().CanEdit(); }
    });

    sm.RegisterAction({
        .Id = "File.CloseScene",
        .DisplayNameKey = "Action.File.CloseScene",
        .CategoryKey = "Viewport.Scene",
        .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::W, EModifierKey::Ctrl | EModifierKey::Shift),
        .ExecuteHandler = []() { ImGuiManager::Get().RequestCloseScene(); },
        .CanExecute = []() { return PIEManager::Get().IsEditing(); }
    });

    sm.RegisterAction({
    .Id = "Window.CloseFocusedPanel",
    .DisplayNameKey = "Action.Window.CloseFocusedPanel",
    .CategoryKey = "EditorMenu.Window",
    .Context = EShortcutContext::Global,
    .DefaultChord = ShortcutChord(Engine::EKeyCode::W, EModifierKey::Ctrl),
    .ExecuteHandler = []() { ImGuiManager::Get().RequestCloseFocusedPanel(); },
    .CanExecute = []() {
        return PIEManager::Get().IsEditing() &&
            ImGuiManager::Get().GetFocusedClosablePanel() != nullptr;
    }
        });

    sm.RegisterAction({
        .Id = "File.ImportAsset",
        .DisplayNameKey = "Action.File.ImportAsset",
        .CategoryKey = "EditorMenu.File",
        .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::I, EModifierKey::Ctrl),
        .ExecuteHandler = []() { ToolBar::ImportAsset(); }
    });

    sm.RegisterAction({
        .Id = "File.Exit",
        .DisplayNameKey = "Action.File.Exit",
        .CategoryKey = "EditorMenu.File",
        .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::F4, EModifierKey::Alt),
        .ExecuteHandler = []() {
            SDL_Event quitEvent;
            quitEvent.type = SDL_EVENT_QUIT;
            SDL_PushEvent(&quitEvent);
        }
    });

    // =========================================================================================
    // [PIE & Build Actions] (Global Context)
    // =========================================================================================
    sm.RegisterAction({
        .Id = "PIE.Play",
        .DisplayNameKey = "Action.PIE.Play",
        .CategoryKey = "Shortcuts.CategoryPIE",
        .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::F5),
        .ExecuteHandler = []() { PIEManager::Get().StartPlay(); },
        .CanExecute = []() { return PIEManager::Get().IsEditing(); }
    });

    sm.RegisterAction({
        .Id = "PIE.PauseResume",
        .DisplayNameKey = "Action.PIE.PauseResume",
        .CategoryKey = "Shortcuts.CategoryPIE",
        .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::F6),
        .ExecuteHandler = []() {
            auto& pie = PIEManager::Get();
            if (pie.GetState() == EPlayState::Play) pie.Pause();
            else if (pie.GetState() == EPlayState::Pause) pie.Resume();
        },
        .CanExecute = []() { return PIEManager::Get().GetState() != EPlayState::Edit; }
    });

    sm.RegisterAction({
        .Id = "PIE.Stop",
        .DisplayNameKey = "Action.PIE.Stop",
        .CategoryKey = "Shortcuts.CategoryPIE",
        .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::F5, EModifierKey::Shift),
        .ExecuteHandler = []() { PIEManager::Get().Stop(); },
        .CanExecute = []() { return PIEManager::Get().GetState() != EPlayState::Edit; }
    });

    sm.RegisterAction({
        .Id = "Build.CompileModule",
        .DisplayNameKey = "Action.Build.CompileModule",
        .CategoryKey = "Shortcuts.CategoryBuild",
        .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::B, EModifierKey::Ctrl | EModifierKey::Shift),
        .ExecuteHandler = []() { HotReloadManager::Get().GetModuleBuilder().RequestBuild(); },
        .CanExecute = []() { return !HotReloadManager::Get().GetModuleBuilder().IsCompiling(); }
    });

    sm.RegisterAction({
        .Id = "Build.ReloadModule",
        .DisplayNameKey = "Action.Build.ReloadModule",
        .CategoryKey = "Shortcuts.CategoryBuild",
        .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::R, EModifierKey::Ctrl | EModifierKey::Shift),
        .ExecuteHandler = []() { HotReloadManager::Get().GetModuleReloader().RequestReload(); }
    });

    sm.RegisterAction({
        .Id = "Build.ReloadShaders",
        .DisplayNameKey = "Action.Build.ReloadShaders",
        .CategoryKey = "Shortcuts.CategoryBuild",
        .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::R, EModifierKey::Ctrl | EModifierKey::Alt),
        .ExecuteHandler = []() { HotReloadManager::Get().GetShaderReloader().RequestRecompileAll(); }
    });

    // =========================================================================================
// [Viewport Actions] (Global Context - 활성 기즈모 호스트로 중앙 라우팅)
// =========================================================================================
    sm.RegisterAction({
        .Id = "Viewport.GizmoSelect",
        .DisplayNameKey = "Action.Viewport.GizmoSelect",
        .CategoryKey = "Shortcuts.CategoryViewport",
        .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::Num1, EModifierKey::Ctrl),
        .ExecuteHandler = []() {
            if (auto* host = GizmoHelper::GetActiveHost())
                host->SetGizmoOperation(static_cast<ImGuizmo::OPERATION>(0));
        },
        .CanExecute = []() { return GizmoHelper::GetActiveHost() != nullptr; }
        });

    sm.RegisterAction({
        .Id = "Viewport.GizmoTranslate",
        .DisplayNameKey = "Action.Viewport.GizmoTranslate",
        .CategoryKey = "Shortcuts.CategoryViewport",
        .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::Num2, EModifierKey::Ctrl),
        .ExecuteHandler = []() {
            if (auto* host = GizmoHelper::GetActiveHost())
                host->SetGizmoOperation(ImGuizmo::TRANSLATE);
        },
        .CanExecute = []() { return GizmoHelper::GetActiveHost() != nullptr; }
        });

    sm.RegisterAction({
        .Id = "Viewport.GizmoRotate",
        .DisplayNameKey = "Action.Viewport.GizmoRotate",
        .CategoryKey = "Shortcuts.CategoryViewport",
        .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::Num3, EModifierKey::Ctrl),
        .ExecuteHandler = []() {
            if (auto* host = GizmoHelper::GetActiveHost())
                host->SetGizmoOperation(ImGuizmo::ROTATE);
        },
        .CanExecute = []() { return GizmoHelper::GetActiveHost() != nullptr; }
        });

    sm.RegisterAction({
        .Id = "Viewport.GizmoScale",
        .DisplayNameKey = "Action.Viewport.GizmoScale",
        .CategoryKey = "Shortcuts.CategoryViewport",
        .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::Num4, EModifierKey::Ctrl),
        .ExecuteHandler = []() {
            if (auto* host = GizmoHelper::GetActiveHost())
                host->SetGizmoOperation(ImGuizmo::SCALE);
        },
        .CanExecute = []() { return GizmoHelper::GetActiveHost() != nullptr; }
        });

    sm.RegisterAction({
        .Id = "Viewport.ToggleCoord",
        .DisplayNameKey = "Action.Viewport.ToggleCoord",
        .CategoryKey = "Shortcuts.CategoryViewport",
        .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::X),
        .ExecuteHandler = []() {
            if (auto* host = GizmoHelper::GetActiveHost())
                host->ToggleGizmoMode();
        },
        .CanExecute = []() { return GizmoHelper::GetActiveHost() != nullptr; }
        });

    sm.RegisterAction({
        .Id = "Viewport.TogglePivot",
        .DisplayNameKey = "Action.Viewport.TogglePivot",
        .CategoryKey = "Shortcuts.CategoryViewport",
        .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::Z),
        .ExecuteHandler = []() {
            if (auto* host = GizmoHelper::GetActiveHost())
                host->ToggleGizmoPivot();
        },
        .CanExecute = []() { return GizmoHelper::GetActiveHost() != nullptr; }
        });

    sm.RegisterAction({
        .Id = "Viewport.ToggleSnap",
        .DisplayNameKey = "Action.Viewport.ToggleSnap",
        .CategoryKey = "Shortcuts.CategoryViewport",
        .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::S, EModifierKey::Shift),
        .ExecuteHandler = []() {
            if (auto* host = GizmoHelper::GetActiveHost())
                host->ToggleGizmoSnap();
        },
        .CanExecute = []() { return GizmoHelper::GetActiveHost() != nullptr; }
        });

    sm.RegisterAction({
        .Id = "Viewport.ToggleVertexSnap",
        .DisplayNameKey = "Action.Viewport.ToggleVertexSnap",
        .CategoryKey = "Shortcuts.CategoryViewport",
        .Context = EShortcutContext::Viewport,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::V),
        .ExecuteHandler = []() {
            if (auto* vp = SceneViewportPanel::GetActiveSceneViewport())
                vp->ToggleVertexSnap();
        },
        .CanExecute = []() { return SceneViewportPanel::GetActiveSceneViewport() != nullptr; }
        });

    sm.RegisterAction({
        .Id = "Viewport.ToggleSurfaceSnap",
        .DisplayNameKey = "Action.Viewport.ToggleSurfaceSnap",
        .CategoryKey = "Shortcuts.CategoryViewport",
        .Context = EShortcutContext::Viewport,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::V, EModifierKey::Shift),
        .ExecuteHandler = []() {
            if (auto* vp = SceneViewportPanel::GetActiveSceneViewport())
                vp->ToggleSurfaceSnap();
        },
        .CanExecute = []() { return SceneViewportPanel::GetActiveSceneViewport() != nullptr; }
        });

    sm.RegisterAction({
        .Id = "Viewport.ToggleCameraPiP",
        .DisplayNameKey = "Action.Viewport.ToggleCameraPiP",
        .CategoryKey = "Shortcuts.CategoryViewport",
        .Context = EShortcutContext::Viewport,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::P, EModifierKey::Shift),
        .ExecuteHandler = []() {
            if (auto* vp = SceneViewportPanel::GetActiveSceneViewport())
                vp->ToggleCameraPiP();
        },
        .CanExecute = []() { return SceneViewportPanel::GetActiveSceneViewport() != nullptr; }
        });

    sm.RegisterAction({
        .Id = "Viewport.CycleLayout",
        .DisplayNameKey = "Action.Viewport.CycleLayout",
        .CategoryKey = "Shortcuts.CategoryViewport",
        .Context = EShortcutContext::Viewport,
        .DefaultChord = ShortcutChord(),
        .ExecuteHandler = []() {
            if (auto* vp = SceneViewportPanel::GetActiveSceneViewport())
                vp->CycleLayoutMode();
        },
        .CanExecute = []() { return SceneViewportPanel::GetActiveSceneViewport() != nullptr; }
        });

    sm.RegisterAction({
        .Id = "Viewport.Screenshot",
        .DisplayNameKey = "Action.Viewport.Screenshot",
        .CategoryKey = "Shortcuts.CategoryViewport",
        .Context = EShortcutContext::Viewport,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::F11),
        .ExecuteHandler = []() { if (auto* viewport = BaseViewportPanel::GetActiveViewport()) viewport->RequestScreenshot(); },
        .CanExecute = []() { const auto* viewport = BaseViewportPanel::GetActiveViewport(); return viewport && viewport->IsOpen(); }
        });

    sm.RegisterAction({
    .Id = "Viewport.Focus",
    .DisplayNameKey = "Action.Viewport.Focus",
    .CategoryKey = "Shortcuts.CategoryViewport",
    .Context = EShortcutContext::Global,
    .DefaultChord = ShortcutChord(Engine::EKeyCode::F),
    .ExecuteHandler = []() {
        if (auto* preview = PreviewViewportWidget::GetShortcutTarget())
        {
            preview->RefocusTarget();
            return;
        }

        auto* ui = dynamic_cast<UIViewportPanel*>(ImGuiManager::Get().GetImGuiPanel(L"UI View"));
        if (ui && ui->IsOpen() && ui->IsFocused())
        {
            ui->FocusCanvas();
            return;
        }

        auto* viewport = SceneViewportPanel::GetActiveSceneViewport();
        if (!viewport)
            viewport = dynamic_cast<SceneViewportPanel*>(ImGuiManager::Get().GetImGuiPanel(L"Scene View"));

        if (viewport)
            viewport->FocusSelectedEntity();
    },
    .CanExecute = []() {
        if (const auto* preview = PreviewViewportWidget::GetShortcutTarget())
            return preview->CanFocusTarget();

        const auto* graph = GraphPanel::GetActiveGraphPanel();
        if (graph && graph->CanUseCanvas() && graph->IsFocused())
            return true;

        const auto* ui = dynamic_cast<UIViewportPanel*>(ImGuiManager::Get().GetImGuiPanel(L"UI View"));
        if (ui && ui->IsOpen() && ui->IsFocused())
            return ui->CanFocusCanvas();

        auto& history = Application::Get().GetEditHistory();
        return history.ShortcutsAllowed() && !SelectionManager::Get().GetSelectedEntities().empty();
    },
    .AllowInModalPreview = true
        });

    sm.RegisterAction({
        .Id = "Hierarchy.Rename",
        .DisplayNameKey = "EditorCommon.Rename",
        .CategoryKey = "Hierarchy.Title",
        .Context = EShortcutContext::Global, // 계층 및 뷰포트 어디서든 선택된 엔티티 F2 이름 변경 지원
        .DefaultChord = ShortcutChord(Engine::EKeyCode::F2),
        .ExecuteHandler = []() {
            if (auto* hierarchy = dynamic_cast<HierarchyPanel*>(ImGuiManager::Get().GetImGuiPanel(L"Hierarchy Panel")))
                hierarchy->TriggerSelectedEntityRename();
        },
        .CanExecute = []() {
                const auto* browser = ContentBrowserPanel::GetActive();
                if (browser && browser->IsOpen() && browser->IsFocused())
                    return false;

                auto& sel = SelectionManager::Get();
                return PIEManager::Get().IsEditing() && !sel.IsPrimarySelectionLocked() && !sel.GetSelectedEntities().empty();
            }
        });

    sm.RegisterAction({
        .Id = "Viewport.ToggleLock",
        .DisplayNameKey = "Action.Viewport.ToggleLock",
        .CategoryKey = "Shortcuts.CategoryViewport",
        .Context = EShortcutContext::Viewport,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::L, EModifierKey::Shift),
        .ExecuteHandler = []() { SelectionManager::Get().TogglePrimarySelectionLock(); }
    });

    sm.RegisterAction({
        .Id = "Viewport.ToggleGrid",
        .DisplayNameKey = "Action.Viewport.ToggleGrid",
        .CategoryKey = "Shortcuts.CategoryViewport",
        .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::G),
        .ExecuteHandler = []() {
            if (auto* preview = PreviewViewportWidget::GetShortcutTarget())
            {
                preview->ToggleGrid();
                return;
            }
            if (auto* vp = SceneViewportPanel::GetActiveSceneViewport())
                vp->ToggleGrid();
        },
        .AllowInModalPreview = true
    });

    sm.RegisterAction({
    .Id = "Viewport.CameraSpeedIncrease",
    .DisplayNameKey = "Action.Viewport.CameraSpeedIncrease",
    .CategoryKey = "Shortcuts.CategoryViewport",
    .Context = EShortcutContext::Global,
    .DefaultChord = ShortcutChord(Engine::EKeyCode::Equals),
    .ExecuteHandler = []() {
        auto* controller = FindShortcutCameraController();
        controller->IncreaseCameraSpeed();
        NotificationManager::Get().AddNotification(LOCAL("Viewport.CameraMenu"), LOCAL_FMT("Viewport.CameraSpeedValue", controller->GetCameraSpeed()));
    },
    .CanExecute = []() { return FindShortcutCameraController() != nullptr; },
    .AllowInModalPreview = true
        });

    sm.RegisterAction({
        .Id = "Viewport.CameraSpeedDecrease",
        .DisplayNameKey = "Action.Viewport.CameraSpeedDecrease",
        .CategoryKey = "Shortcuts.CategoryViewport",
        .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::Minus),
        .ExecuteHandler = []() {
            auto* controller = FindShortcutCameraController();
            controller->DecreaseCameraSpeed();
            NotificationManager::Get().AddNotification(LOCAL("Viewport.CameraMenu"), LOCAL_FMT("Viewport.CameraSpeedValue", controller->GetCameraSpeed()));
        },
        .CanExecute = []() { return FindShortcutCameraController() != nullptr; },
        .AllowInModalPreview = true
        });

    // =========================================================================================
    // [Graph Editor Actions] (GraphEditor Context)
    // =========================================================================================
    sm.RegisterAction({
        .Id = "Graph.AddNode",
        .DisplayNameKey = "GraphPanel.AddNode",
        .CategoryKey = "Shortcuts.CategoryGraph",
        .Context = EShortcutContext::GraphEditor,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::Space),
        .ExecuteHandler = []() {
            if (auto* panel = GraphPanel::GetActiveGraphPanel()) panel->OpenAddNodeMenu();
        },
        .CanExecute = []() {
            const auto* panel = GraphPanel::GetActiveGraphPanel();
            return panel && panel->CanUseCanvas() && panel->IsFocused();
        }
    });
    sm.RegisterAction({
        .Id = "Graph.Validate",
        .DisplayNameKey = "GraphPanel.Validate",
        .CategoryKey = "Shortcuts.CategoryGraph",
        .Context = EShortcutContext::GraphEditor,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::F7),
        .ExecuteHandler = []() {
            if (auto* panel = GraphPanel::GetActiveGraphPanel()) panel->ValidateGraph();
        },
        .CanExecute = []() {
            const auto* panel = GraphPanel::GetActiveGraphPanel();
            return panel && panel->CanUseCanvas() && panel->IsFocused();
        }
    });
    // ── [노드 그래프 공용 액션] (NodeGraph 문맥: GraphEditor·MaterialEditor·AnimatorGraph의 상위 문맥)
    // 한 번 등록하면 세 편집기에 같은 단축키가 적용된다. 편집기별 지역 액션이 같은 키를 쓰면 지역 액션이 우선한다.
    const auto registerCanvasAction = [&](EditorAction action,
        GraphCommon::EGraphCanvasCommand command, std::function<void(GraphCommon::GraphCanvasCommands&)> run)
        {
            action.CategoryKey = "Shortcuts.CategoryGraph";
            action.Context = EShortcutContext::NodeGraph;
            action.ExecuteHandler = [run]() {
                if (auto* canvas = GraphCommon::GraphCanvasCommands::GetActive()) run(*canvas);
            };
            action.CanExecute = [command]() {
                const auto* canvas = GraphCommon::GraphCanvasCommands::GetActive();
                return canvas && canvas->CanRunCanvasCommand(command);
            };
            sm.RegisterAction(action);
        };
    using GraphCommon::EGraphCanvasCommand;
    for (const auto& [id, key, keyCode, direction] : {
        std::tuple{ "Graph.AlignTop", "Action.Graph.AlignTop", Engine::EKeyCode::W, 'W' },
        std::tuple{ "Graph.AlignBottom", "Action.Graph.AlignBottom", Engine::EKeyCode::S, 'S' },
        std::tuple{ "Graph.AlignLeft", "Action.Graph.AlignLeft", Engine::EKeyCode::A, 'A' },
        std::tuple{ "Graph.AlignRight", "Action.Graph.AlignRight", Engine::EKeyCode::D, 'D' },
        std::tuple{ "Graph.DistributeHoriz", "Action.Graph.DistributeHoriz", Engine::EKeyCode::H, 'H' },
        std::tuple{ "Graph.DistributeVert", "Action.Graph.DistributeVert", Engine::EKeyCode::V, 'V' } })
    {
        const char dir = direction;
        registerCanvasAction({ .Id = id, .DisplayNameKey = key, .DefaultChord = ShortcutChord(keyCode, EModifierKey::Shift) },
            EGraphCanvasCommand::Align, [dir](auto& canvas) { canvas.AlignNodes(dir); });
    }
    registerCanvasAction({ .Id = "Graph.Duplicate", .DisplayNameKey = "Action.Graph.Duplicate",
        .DefaultChord = ShortcutChord(Engine::EKeyCode::D, EModifierKey::Ctrl) },
        EGraphCanvasCommand::Duplicate, [](auto& canvas) { canvas.DuplicateSelectedNodes(); });
    registerCanvasAction({ .Id = "Graph.CreateComment", .DisplayNameKey = "Action.Graph.CreateComment",
        .DefaultChord = ShortcutChord(Engine::EKeyCode::C) },
        EGraphCanvasCommand::CreateComment, [](auto& canvas) { canvas.CreateCommentBox(); });
    registerCanvasAction({ .Id = "Graph.Delete", .DisplayNameKey = "Action.Graph.Delete",
        .DefaultChord = ShortcutChord(Engine::EKeyCode::Delete) },
        EGraphCanvasCommand::Delete, [](auto& canvas) { canvas.DeleteSelectedElements(); });
    // 편집기 안의 프리뷰 뷰포트가 대상이면 전역 Viewport.Focus와 같이 프리뷰 카메라를 맞춘다.
    registerCanvasAction({ .Id = "Graph.ResetView", .DisplayNameKey = "GraphPanel.ResetView",
        .DefaultChord = ShortcutChord(Engine::EKeyCode::F) },
        EGraphCanvasCommand::ResetView, [](auto& canvas) {
            if (auto* preview = PreviewViewportWidget::GetShortcutTarget()) preview->RefocusTarget();
            else canvas.ResetCanvasView();
        });
    registerCanvasAction({ .Id = "Graph.FindNode", .DisplayNameKey = "Action.Graph.FindNode",
        .DefaultChord = ShortcutChord(Engine::EKeyCode::F, EModifierKey::Ctrl) },
        EGraphCanvasCommand::FindNode, [](auto& canvas) { canvas.OpenFindNode(); });

    sm.RegisterAction({
        .Id = "Graph.ToggleBreakpoint",
        .DisplayNameKey = "Action.Graph.ToggleBreakpoint",
        .CategoryKey = "Shortcuts.CategoryGraph",
        .Context = EShortcutContext::GraphEditor,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::F9),
        .ExecuteHandler = []() {
            if (auto* gp = GraphPanel::GetActiveGraphPanel()) gp->ToggleBreakpointOnSelected();
        }
    });

    // [Animator Graph Actions] (포커스 시 우선 실행)
    sm.RegisterAction({
        .Id = "Animator.Save",
        .DisplayNameKey = "EditorCommon.Save",
        .CategoryKey = "Shortcuts.CategoryGraph",
        .Context = EShortcutContext::AnimatorGraph,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::S, EModifierKey::Ctrl),
        .ExecuteHandler = []() {
            if (auto* panel = AnimatorGraphPanel::GetActivePanel())
                panel->SaveDocument(false);
        },
        .CanExecute = [] {
            const auto* panel = AnimatorGraphPanel::GetActivePanel();
            return panel && panel->CanSaveDocument();
        }
        });

    sm.RegisterAction({
        .Id = "Graph.Save",
        .DisplayNameKey = "EditorCommon.Save",
        .CategoryKey = "Shortcuts.CategoryGraph",
        .Context = EShortcutContext::GraphEditor,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::S, EModifierKey::Ctrl),
        .ExecuteHandler = []() {
            if (auto* gp = GraphPanel::GetActiveGraphPanel())
                gp->SaveDocument(false);
        },
        .CanExecute = [] {
            const auto* panel = GraphPanel::GetActiveGraphPanel();
            return panel && panel->IsOpen();
        }
        });

    sm.RegisterAction({
    .Id = "Animator.New",
    .DisplayNameKey = "EditorCommon.New",
    .CategoryKey = "Shortcuts.CategoryGraph",
    .Context = EShortcutContext::AnimatorGraph,
    .DefaultChord = ShortcutChord(Engine::EKeyCode::N, EModifierKey::Ctrl),
    .ExecuteHandler = []() {
        if (auto* panel = AnimatorGraphPanel::GetActivePanel())
            panel->RequestNew();
    }
        });

    sm.RegisterAction({
        .Id = "Animator.Open",
        .DisplayNameKey = "EditorCommon.Open",
        .CategoryKey = "Shortcuts.CategoryGraph",
        .Context = EShortcutContext::AnimatorGraph,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::O, EModifierKey::Ctrl),
        .ExecuteHandler = []() {
            if (auto* panel = AnimatorGraphPanel::GetActivePanel())
                panel->RequestOpen();
        }
        });

    sm.RegisterAction({
    .Id = "Viewport.ToggleRealtime",
    .DisplayNameKey = "Action.Viewport.ToggleRealtime",
    .CategoryKey = "Shortcuts.CategoryViewport",
    .Context = EShortcutContext::Viewport,
    .DefaultChord = ShortcutChord(Engine::EKeyCode::R, EModifierKey::Ctrl),
    .ExecuteHandler = []() {
        if (auto* vp = SceneViewportPanel::GetActiveSceneViewport())
            vp->ToggleRealtime();
    }
        });

    sm.RegisterAction({
            .Id = "Graph.Run",
            .DisplayNameKey = "Action.Graph.Run",
            .CategoryKey = "Shortcuts.CategoryGraph",
            .Context = EShortcutContext::GraphEditor,
            .DefaultChord = ShortcutChord(Engine::EKeyCode::F5, EModifierKey::Ctrl),
            .ExecuteHandler = []() {
                if (auto* panel = GraphPanel::GetActiveGraphPanel())
                    panel->RunExecution();
            },
            .CanExecute = []() {
                const auto* panel = GraphPanel::GetActiveGraphPanel();
                return panel && panel->CanRunExecution();
            }
        });

    sm.RegisterAction({
    .Id = "Graph.Pause",
    .DisplayNameKey = "Action.Graph.Pause",
    .CategoryKey = "Shortcuts.CategoryGraph",
    .Context = EShortcutContext::GraphEditor,
    .DefaultChord = ShortcutChord(Engine::EKeyCode::F6, EModifierKey::Ctrl),
    .ExecuteHandler = []() {
        if (auto* panel = GraphPanel::GetActiveGraphPanel())
            panel->PauseExecution();
    },
    .CanExecute = []() {
        const auto* panel = GraphPanel::GetActiveGraphPanel();
        return panel && panel->CanPauseExecution();
    }
        });

    sm.RegisterAction({
    .Id = "Graph.Step",
    .DisplayNameKey = "Action.Graph.Step",
    .CategoryKey = "Shortcuts.CategoryGraph",
    .Context = EShortcutContext::GraphEditor,
    .DefaultChord = ShortcutChord(Engine::EKeyCode::F10),
    .ExecuteHandler = []() {
        if (auto* panel = GraphPanel::GetActiveGraphPanel())
            panel->StepExecution();
    },
    .CanExecute = []() {
        const auto* panel = GraphPanel::GetActiveGraphPanel();
        return panel && panel->CanStepExecution();
    }
        });

    sm.RegisterAction({
    .Id = "Graph.Stop",
    .DisplayNameKey = "Action.Graph.Stop",
    .CategoryKey = "Shortcuts.CategoryGraph",
    .Context = EShortcutContext::GraphEditor,
    .DefaultChord = ShortcutChord(Engine::EKeyCode::F5, EModifierKey::Ctrl | EModifierKey::Shift),
    .ExecuteHandler = []() {
        if (auto* panel = GraphPanel::GetActiveGraphPanel())
            panel->StopExecution();
    },
    .CanExecute = []() {
        const auto* panel = GraphPanel::GetActiveGraphPanel();
        return panel && panel->CanStopExecution();
    }
        });

#if BAM_WITH_TIMELINE_MODULE
    // =========================================================================================
    // [Animation Timeline Actions] (타임라인 패널 활성 시 동작)
    // =========================================================================================
    sm.RegisterAction({
        .Id = "Timeline.PlayPause",
        .DisplayNameKey = "Action.Timeline.PlayPause",
        .CategoryKey = "Shortcuts.CategoryTimeline",
        .Context = EShortcutContext::AnimationTimeline,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::Space),
        .ExecuteHandler = []() {
            if (auto* panel = AnimationTimelinePanel::GetActivePanel()) panel->TogglePlayPause();
        }
        });
    sm.RegisterAction({
        .Id = "Timeline.PrevFrame",
        .DisplayNameKey = "Action.Timeline.PrevFrame",
        .CategoryKey = "Shortcuts.CategoryTimeline",
        .Context = EShortcutContext::AnimationTimeline,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::Left),
        .ExecuteHandler = []() {
            if (auto* panel = AnimationTimelinePanel::GetActivePanel()) panel->StepFrame(-1);
        },
        .AllowRepeat = true
        });
    sm.RegisterAction({
        .Id = "Timeline.NextFrame",
        .DisplayNameKey = "Action.Timeline.NextFrame",
        .CategoryKey = "Shortcuts.CategoryTimeline",
        .Context = EShortcutContext::AnimationTimeline,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::Right),
        .ExecuteHandler = []() {
            if (auto* panel = AnimationTimelinePanel::GetActivePanel()) panel->StepFrame(1);
        },
        .AllowRepeat = true
        });
    sm.RegisterAction({
        .Id = "Timeline.FirstFrame",
        .DisplayNameKey = "Action.Timeline.FirstFrame",
        .CategoryKey = "Shortcuts.CategoryTimeline",
        .Context = EShortcutContext::AnimationTimeline,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::Home),
        .ExecuteHandler = []() {
            if (auto* panel = AnimationTimelinePanel::GetActivePanel()) panel->GoToFirstFrame();
        }
        });
    sm.RegisterAction({
        .Id = "Timeline.LastFrame",
        .DisplayNameKey = "Action.Timeline.LastFrame",
        .CategoryKey = "Shortcuts.CategoryTimeline",
        .Context = EShortcutContext::AnimationTimeline,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::End),
        .ExecuteHandler = []() {
            if (auto* panel = AnimationTimelinePanel::GetActivePanel()) panel->GoToLastFrame();
        }
        });
    sm.RegisterAction({
        .Id = "Timeline.ToggleLoop",
        .DisplayNameKey = "Action.Timeline.ToggleLoop",
        .CategoryKey = "Shortcuts.CategoryTimeline",
        .Context = EShortcutContext::AnimationTimeline,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::L, EModifierKey::Ctrl),
        .ExecuteHandler = []() {
            if (auto* panel = AnimationTimelinePanel::GetActivePanel()) panel->ToggleLoop();
        }
        });
    sm.RegisterAction({
        .Id = "Timeline.PrevMarker",
        .DisplayNameKey = "Action.Timeline.PrevMarker",
        .CategoryKey = "Shortcuts.CategoryTimeline",
        .Context = EShortcutContext::AnimationTimeline,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::Left, EModifierKey::Ctrl),
        .ExecuteHandler = []() {
            if (auto* panel = AnimationTimelinePanel::GetActivePanel()) panel->JumpToMarker(-1);
        },
        .AllowRepeat = true
        });
    sm.RegisterAction({
        .Id = "Timeline.NextMarker",
        .DisplayNameKey = "Action.Timeline.NextMarker",
        .CategoryKey = "Shortcuts.CategoryTimeline",
        .Context = EShortcutContext::AnimationTimeline,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::Right, EModifierKey::Ctrl),
        .ExecuteHandler = []() {
            if (auto* panel = AnimationTimelinePanel::GetActivePanel()) panel->JumpToMarker(1);
        },
        .AllowRepeat = true
        });
    sm.RegisterAction({
        .Id = "Timeline.GoToSelection",
        .DisplayNameKey = "Action.Timeline.GoToSelection",
        .CategoryKey = "Shortcuts.CategoryTimeline",
        .Context = EShortcutContext::AnimationTimeline,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::G),
        .ExecuteHandler = []() {
            if (auto* panel = AnimationTimelinePanel::GetActivePanel()) panel->GoToSelection();
        },
        .CanExecute = []() {
            const auto* panel = AnimationTimelinePanel::GetActivePanel();
            return panel && panel->IsOpen() && panel->CanGoToSelection();
        }
        });
    sm.RegisterAction({
        .Id = "Timeline.ToggleSnap",
        .DisplayNameKey = "Action.Timeline.ToggleSnap",
        .CategoryKey = "Shortcuts.CategoryTimeline",
        .Context = EShortcutContext::AnimationTimeline,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::N),
        .ExecuteHandler = []() { EditorUI::TimelineSnapEnabled() = !EditorUI::TimelineSnapEnabled(); },
        .CanExecute = []() {
            const auto* panel = AnimationTimelinePanel::GetActivePanel();
            return panel && panel->IsOpen();
        }
        });
    sm.RegisterAction({
    .Id = "Timeline.ZoomReset",
    .DisplayNameKey = "Action.Timeline.ZoomReset",
    .CategoryKey = "Shortcuts.CategoryTimeline",
    .Context = EShortcutContext::AnimationTimeline,
    .DefaultChord = ShortcutChord(Engine::EKeyCode::F),
    .ExecuteHandler = []() {
        if (auto* panel = AnimationTimelinePanel::GetActivePanel())
            panel->ResetZoom();
    },
    .CanExecute = []() {
        const auto* panel = AnimationTimelinePanel::GetActivePanel();
        return panel && panel->IsOpen();
    }
        });
    sm.RegisterAction({
    .Id = "Timeline.DeleteSelected",
    .DisplayNameKey = "Action.Timeline.DeleteSelected",
    .CategoryKey = "Shortcuts.CategoryTimeline",
    .Context = EShortcutContext::AnimationTimeline,
    .DefaultChord = ShortcutChord(Engine::EKeyCode::Delete),
    .ExecuteHandler = []() {
        if (auto* panel = AnimationTimelinePanel::GetActivePanel())
            panel->DeleteSelected();
    },
    .CanExecute = []() {
        const auto* panel = AnimationTimelinePanel::GetActivePanel();
        return panel && panel->CanDeleteSelected();
    }
        });
    sm.RegisterAction({
        .Id = "Timeline.ToggleCurveView",
        .DisplayNameKey = "Action.Timeline.ToggleCurveView",
        .CategoryKey = "Shortcuts.CategoryTimeline",
        .Context = EShortcutContext::AnimationTimeline,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::C),
        .ExecuteHandler = []() {
            if (auto* panel = AnimationTimelinePanel::GetActivePanel()) panel->ToggleInlineCurveView();
        },
        .CanExecute = []() {
            const auto* panel = AnimationTimelinePanel::GetActivePanel();
            return panel && panel->IsOpen();
        }
        });
    sm.RegisterAction({
        .Id = "Timeline.AddTimingPin",
        .DisplayNameKey = "Action.Timeline.AddTimingPin",
        .CategoryKey = "Shortcuts.CategoryTimeline",
        .Context = EShortcutContext::AnimationTimeline,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::P),
        .ExecuteHandler = []() {
            if (auto* panel = AnimationTimelinePanel::GetActivePanel()) panel->AddTimingPinOrKeyAtPlayhead();
        },
        .CanExecute = []() {
            const auto* panel = AnimationTimelinePanel::GetActivePanel();
            return panel && panel->IsOpen();
        }
        });
    sm.RegisterAction({
        .Id = "Timeline.BakeTimingToCurve",
        .DisplayNameKey = "Action.Timeline.BakeTimingToCurve",
        .CategoryKey = "Shortcuts.CategoryTimeline",
        .Context = EShortcutContext::AnimationTimeline,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::B, EModifierKey::Ctrl),
        .ExecuteHandler = []() {
            if (auto* panel = AnimationTimelinePanel::GetActivePanel()) panel->BakeClipTimingToCurve();
        },
        .CanExecute = []() {
            const auto* panel = AnimationTimelinePanel::GetActivePanel();
            return panel && panel->IsOpen();
        }
        });
    sm.RegisterAction({
        .Id = "Timeline.CycleTangentMode",
        .DisplayNameKey = "Action.Timeline.CycleTangentMode",
        .CategoryKey = "Shortcuts.CategoryTimeline",
        .Context = EShortcutContext::AnimationTimeline,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::T),
        .ExecuteHandler = []() {
            if (auto* panel = AnimationTimelinePanel::GetActivePanel()) panel->CycleSelectedKeyTangentMode();
        },
        .CanExecute = []() {
            const auto* panel = AnimationTimelinePanel::GetActivePanel();
            return panel && panel->CanCycleSelectedKeyTangentMode();
        }
        });
#endif

    const auto registerEffectTimeline = [&sm](EShortcutContext context, auto findPanel)
        {
            using enum EditorUI::TimelineAction;
            const auto add = [&](const char* fullId, EditorUI::TimelineAction action, const char* key, ShortcutChord chord,
                bool repeat = false)
                {
                    sm.RegisterAction({
                        .Id = fullId,
                        .DisplayNameKey = key,
                        .CategoryKey = "Shortcuts.CategoryTimeline",
                        .Context = context,
                        .DefaultChord = chord,
                        .ExecuteHandler = [findPanel, action] {
                            if (auto* panel = findPanel()) panel->ExecuteTimelineAction(action);
                        },
                        .CanExecute = [findPanel, action] {
                            const auto* panel = findPanel();
                            return panel && panel->CanExecuteTimelineAction(action);
                        },
                        .AllowRepeat = repeat
                        });
                };
            using Engine::EKeyCode;
            if (context == EShortcutContext::ParticleTimeline)
            {
                add("ParticleTimeline.PlayPause", PlayPause, "Action.Timeline.PlayPause", ShortcutChord(EKeyCode::Space));
                add("ParticleTimeline.PrevFrame", Previous, "Action.Timeline.PrevFrame", ShortcutChord(EKeyCode::Left), true);
                add("ParticleTimeline.NextFrame", Next, "Action.Timeline.NextFrame", ShortcutChord(EKeyCode::Right), true);
                add("ParticleTimeline.FirstFrame", First, "Action.Timeline.FirstFrame", ShortcutChord(EKeyCode::Home));
                add("ParticleTimeline.LastFrame", Last, "Action.Timeline.LastFrame", ShortcutChord(EKeyCode::End));
                add("ParticleTimeline.ToggleLoop", Loop, "Action.Timeline.ToggleLoop", ShortcutChord(EKeyCode::L, EModifierKey::Ctrl));
                add("ParticleTimeline.ZoomReset", Fit, "Action.Timeline.ZoomReset", ShortcutChord(EKeyCode::F));
                add("ParticleTimeline.PrevMarker", PrevMarker, "Action.Timeline.PrevMarker", ShortcutChord(EKeyCode::Left, EModifierKey::Ctrl), true);
                add("ParticleTimeline.NextMarker", NextMarker, "Action.Timeline.NextMarker", ShortcutChord(EKeyCode::Right, EModifierKey::Ctrl), true);
                add("ParticleTimeline.GoToSelection", GoToSelection, "Action.Timeline.GoToSelection", ShortcutChord(EKeyCode::G));
                add("ParticleTimeline.ToggleSnap", ToggleSnap, "Action.Timeline.ToggleSnap", ShortcutChord(EKeyCode::N));
                add("ParticleTimeline.DeleteSelected", Delete, "Action.Timeline.DeleteSelected", ShortcutChord(EKeyCode::Delete));
                add("ParticleTimeline.Undo", Undo, "EditorCommon.Undo", ShortcutChord(EKeyCode::Z, EModifierKey::Ctrl));
                add("ParticleTimeline.Redo", Redo, "EditorCommon.Redo", ShortcutChord(EKeyCode::Y, EModifierKey::Ctrl));
                add("ParticleTimeline.Save", Save, "EditorCommon.Save", ShortcutChord(EKeyCode::S, EModifierKey::Ctrl));
            }
            else if (context == EShortcutContext::CompositeTimeline)
            {
                add("CompositeTimeline.PlayPause", PlayPause, "Action.Timeline.PlayPause", ShortcutChord(EKeyCode::Space));
                add("CompositeTimeline.PrevFrame", Previous, "Action.Timeline.PrevFrame", ShortcutChord(EKeyCode::Left), true);
                add("CompositeTimeline.NextFrame", Next, "Action.Timeline.NextFrame", ShortcutChord(EKeyCode::Right), true);
                add("CompositeTimeline.StepPrev", Previous, "Action.Timeline.StepPrev", ShortcutChord(EKeyCode::LeftBracket), true);
                add("CompositeTimeline.StepNext", Next, "Action.Timeline.StepNext", ShortcutChord(EKeyCode::RightBracket), true);
                add("CompositeTimeline.FirstFrame", First, "Action.Timeline.FirstFrame", ShortcutChord(EKeyCode::Home));
                add("CompositeTimeline.LastFrame", Last, "Action.Timeline.LastFrame", ShortcutChord(EKeyCode::End));
                add("CompositeTimeline.ToggleLoop", Loop, "Action.Timeline.ToggleLoop", ShortcutChord(EKeyCode::L, EModifierKey::Ctrl));
                add("CompositeTimeline.ZoomReset", Fit, "Action.Timeline.ZoomReset", ShortcutChord(EKeyCode::F));
                add("CompositeTimeline.PrevMarker", PrevMarker, "Action.Timeline.PrevMarker", ShortcutChord(EKeyCode::Left, EModifierKey::Ctrl), true);
                add("CompositeTimeline.NextMarker", NextMarker, "Action.Timeline.NextMarker", ShortcutChord(EKeyCode::Right, EModifierKey::Ctrl), true);
                add("CompositeTimeline.GoToSelection", GoToSelection, "Action.Timeline.GoToSelection", ShortcutChord(EKeyCode::G));
                add("CompositeTimeline.ToggleSnap", ToggleSnap, "Action.Timeline.ToggleSnap", ShortcutChord(EKeyCode::N));
                add("CompositeTimeline.DeleteSelected", Delete, "Action.Timeline.DeleteSelected", ShortcutChord(EKeyCode::Delete));
                add("CompositeTimeline.Undo", Undo, "EditorCommon.Undo", ShortcutChord(EKeyCode::Z, EModifierKey::Ctrl));
                add("CompositeTimeline.Redo", Redo, "EditorCommon.Redo", ShortcutChord(EKeyCode::Y, EModifierKey::Ctrl));
                add("CompositeTimeline.Save", Save, "EditorCommon.Save", ShortcutChord(EKeyCode::S, EModifierKey::Ctrl));
            }
        };
    registerEffectTimeline(EShortcutContext::ParticleTimeline, [] {
        return dynamic_cast<ParticleEditorPanel*>(ImGuiManager::Get().GetImGuiPanel(L"Particle Editor"));
        });
    registerEffectTimeline(EShortcutContext::CompositeTimeline, [] {
        return dynamic_cast<VFXEditorPanel*>(ImGuiManager::Get().GetImGuiPanel(L"Composite VFX Editor"));
        });
    sm.RegisterAction({
        .Id = "ParticleTimeline.RenameEmitter",
        .DisplayNameKey = "EditorCommon.Rename",
        .CategoryKey = "Shortcuts.CategoryTimeline",
        .Context = EShortcutContext::ParticleTimeline,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::F2),
        .ExecuteHandler = []() {
            if (auto* panel = dynamic_cast<ParticleEditorPanel*>(ImGuiManager::Get().GetImGuiPanel(L"Particle Editor")))
                panel->BeginRenameSelectedEmitter();
        },
        .CanExecute = []() {
            const auto* panel = dynamic_cast<ParticleEditorPanel*>(ImGuiManager::Get().GetImGuiPanel(L"Particle Editor"));
            return panel && panel->CanRenameSelectedEmitter();
        }
        });

    // ── [Edit / Editor Actions] ──
    sm.RegisterAction({
        .Id = "Editor.CommandPalette",
        .DisplayNameKey = "Action.Editor.CommandPalette",
        .CategoryKey = "EditorMenu.Edit",
        .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::P, EModifierKey::Ctrl | EModifierKey::Shift),
        .ExecuteHandler = []() { ImGuiManager::Get().OpenCommandPalette(); },
        .CanExecute = []() { return ImGuiManager::IsCreated() && !ImGuiManager::Get().IsCommandPaletteOpen(); }
    });

    sm.RegisterAction({
        .Id = "Editor.RingMenu",
        .DisplayNameKey = "Action.Editor.RingMenu",
        .CategoryKey = "EditorMenu.View",
        .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::Tab),
        .ExecuteHandler = []() { ImGuiManager::Get().OpenRingMenu(); },
        .CanExecute = []() { return ImGuiManager::IsCreated() && ImGuiManager::Get().CanOpenRingMenu(); }
    });

    // ── [View / Layout Presets] ──
    sm.RegisterAction({
        .Id = "Layout.Preset.Default",
        .DisplayNameKey = "Action.Layout.Preset.Default",
        .CategoryKey = "EditorMenu.View",
        .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(),
        .ExecuteHandler = []() { ImGuiManager::Get().RequestLayoutPreset(EEditorLayoutPreset::Default, true); },
        .CanExecute = []() { return ImGuiManager::IsCreated(); }
    });
    sm.RegisterAction({
        .Id = "Layout.Preset.TwoD",
        .DisplayNameKey = "Action.Layout.Preset.TwoD",
        .CategoryKey = "EditorMenu.View",
        .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(),
        .ExecuteHandler = []() { ImGuiManager::Get().RequestLayoutPreset(EEditorLayoutPreset::TwoD, true); },
        .CanExecute = []() { return ImGuiManager::IsCreated(); }
    });
    sm.RegisterAction({
        .Id = "Layout.Preset.WideViewport",
        .DisplayNameKey = "Action.Layout.Preset.WideViewport",
        .CategoryKey = "EditorMenu.View",
        .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(),
        .ExecuteHandler = []() { ImGuiManager::Get().RequestLayoutPreset(EEditorLayoutPreset::WideViewport, true); },
        .CanExecute = []() { return ImGuiManager::IsCreated(); }
    });
    sm.RegisterAction({
        .Id = "Layout.Preset.ScriptingGraph",
        .DisplayNameKey = "Action.Layout.Preset.ScriptingGraph",
        .CategoryKey = "EditorMenu.View",
        .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(),
        .ExecuteHandler = []() { ImGuiManager::Get().RequestLayoutPreset(EEditorLayoutPreset::ScriptingGraph, true); },
        .CanExecute = []() { return ImGuiManager::IsCreated(); }
    });

    sm.RegisterAction({
        .Id = "Editor.OpenSettings",
        .DisplayNameKey = "Action.Editor.OpenSettings",
        .CategoryKey = "EditorMenu.File",
        .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::Comma, EModifierKey::Ctrl),
        .ExecuteHandler = []() {
            if (auto* panel = dynamic_cast<UnifiedSettingsPanel*>(ImGuiManager::Get().GetImGuiPanel(L"UnifiedSettings")))
                panel->OpenWithCategory(EUnifiedSettingsCategory::General);
        }
        });
    // ── [Animator Graph Actions] ──
    sm.RegisterAction({
        .Id = "Animator.SaveAs",
        .DisplayNameKey = "Action.Animator.SaveAs",
        .CategoryKey = "Shortcuts.CategoryGraph",
        .Context = EShortcutContext::AnimatorGraph,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::S, EModifierKey::Ctrl | EModifierKey::Shift),
        .ExecuteHandler = []() {
            if (auto* panel = AnimatorGraphPanel::GetActivePanel())
                panel->SaveDocument(true);
        }
        });
    // ── [Visual Script Graph Actions] ──
    sm.RegisterAction({
        .Id = "Graph.Open",
        .DisplayNameKey = "Action.Graph.Open",
        .CategoryKey = "Shortcuts.CategoryGraph",
        .Context = EShortcutContext::GraphEditor,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::O, EModifierKey::Ctrl),
        .ExecuteHandler = []() {
            if (auto* gp = GraphPanel::GetActiveGraphPanel())
                gp->RequestOpenDocument();
        }
        });
    sm.RegisterAction({
        .Id = "Graph.SaveAs",
        .DisplayNameKey = "Action.Graph.SaveAs",
        .CategoryKey = "Shortcuts.CategoryGraph",
        .Context = EShortcutContext::GraphEditor,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::S, EModifierKey::Ctrl | EModifierKey::Shift),
        .ExecuteHandler = []() {
            if (auto* gp = GraphPanel::GetActiveGraphPanel())
                gp->SaveDocument(true);
        }
        });

    // ── [Prefab Editor Actions] ──
    sm.RegisterAction({
            .Id = "Prefab.Save",
            .DisplayNameKey = "PrefabEditor.Save",
            .CategoryKey = "ResourceEditor.PrefabTitle",
            .Context = EShortcutContext::PrefabEditor,
            .DefaultChord = ShortcutChord(Engine::EKeyCode::S, EModifierKey::Ctrl),
            .ExecuteHandler = []() {
                auto* panel = dynamic_cast<PrefabEditorPanel*>(ImGuiManager::Get().GetImGuiPanel(L"Prefab Editor"));
                if (panel) panel->SaveDocument();
            },
            .CanExecute = []() {
                const auto* panel = dynamic_cast<PrefabEditorPanel*>(ImGuiManager::Get().GetImGuiPanel(L"Prefab Editor"));
                return panel && panel->CanSaveDocument();
            }
        });

    const auto getContentBrowser = []()
        {
            return ContentBrowserPanel::GetActive();
        };

    const auto registerFileAction = [&](EditorAction action, void (ContentBrowserPanel::*run)(),
        bool (ContentBrowserPanel::*canRun)() const)
    {
        action.CategoryKey = "ContentBrowser.Title";
        action.Context = EShortcutContext::ContentBrowser;
        action.ExecuteHandler = [getContentBrowser, run]() {
            if (auto* browser = getContentBrowser()) (browser->*run)();
        };
        action.CanExecute = [getContentBrowser, canRun]() {
            const auto* browser = getContentBrowser();
            return browser && (browser->*canRun)();
        };
        sm.RegisterAction(action);
    };

    registerFileAction({ .Id = "ContentBrowser.DeleteFiles", .DisplayNameKey = "EditorCommon.Delete",
        .DefaultChord = ShortcutChord(Engine::EKeyCode::Delete) },
        &ContentBrowserPanel::DeleteSelectedFiles, &ContentBrowserPanel::CanDeleteSelectedFiles);

    registerFileAction({ .Id = "ContentBrowser.UndoFiles", .DisplayNameKey = "EditorCommon.Undo",
        .DefaultChord = ShortcutChord(Engine::EKeyCode::Z, EModifierKey::Ctrl) },
        &ContentBrowserPanel::UndoFileEdit, &ContentBrowserPanel::CanUndoFileEdit);

    registerFileAction({ .Id = "ContentBrowser.RedoFiles", .DisplayNameKey = "EditorCommon.Redo",
        .DefaultChord = ShortcutChord(Engine::EKeyCode::Y, EModifierKey::Ctrl) },
        &ContentBrowserPanel::RedoFileEdit, &ContentBrowserPanel::CanRedoFileEdit);

    sm.RegisterAction({
    .Id = "ContentBrowser.CopyFiles",
    .DisplayNameKey = "EditorCommon.Copy",
    .CategoryKey = "ContentBrowser.Title",
    .Context = EShortcutContext::ContentBrowser,
    .DefaultChord = ShortcutChord(Engine::EKeyCode::C, EModifierKey::Ctrl),
    .ExecuteHandler = [getContentBrowser]() {
        if (auto* panel = getContentBrowser())
            panel->StoreSelectedFiles(false);
    },
    .CanExecute = [getContentBrowser]() {
        const auto* panel = getContentBrowser();
        return panel && panel->CanStoreSelectedFiles(false);
    }
        });

    sm.RegisterAction({
        .Id = "ContentBrowser.CutFiles",
        .DisplayNameKey = "EditorCommon.Cut",
        .CategoryKey = "ContentBrowser.Title",
        .Context = EShortcutContext::ContentBrowser,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::X, EModifierKey::Ctrl),
        .ExecuteHandler = [getContentBrowser]() {
            if (auto* panel = getContentBrowser())
                panel->StoreSelectedFiles(true);
        },
        .CanExecute = [getContentBrowser]() {
            const auto* panel = getContentBrowser();
            return panel && panel->CanStoreSelectedFiles(true);
        }
        });

    sm.RegisterAction({
        .Id = "ContentBrowser.PasteFiles",
        .DisplayNameKey = "EditorCommon.Paste",
        .CategoryKey = "ContentBrowser.Title",
        .Context = EShortcutContext::ContentBrowser,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::V, EModifierKey::Ctrl),
        .ExecuteHandler = [getContentBrowser]() {
            if (auto* panel = getContentBrowser())
                panel->PasteFiles(panel->GetCurrentDirectory());
        },
        .CanExecute = [getContentBrowser]() {
            const auto* panel = getContentBrowser();
            return panel && panel->CanPasteFiles(panel->GetCurrentDirectory());
        }
        });

    sm.RegisterAction({
    .Id = "Edit.Rename",
    .DisplayNameKey = "EditorCommon.Rename",
    .CategoryKey = "ContentBrowser.Title",
    .Context = EShortcutContext::ContentBrowser,
    .DefaultChord = ShortcutChord(Engine::EKeyCode::F2),
    .ExecuteHandler = []() {
        auto* panel = ContentBrowserPanel::GetActive();
        if (panel) panel->RenameTarget();
    },
    .CanExecute = []() {
        const auto* panel = ContentBrowserPanel::GetActive();
        return panel && panel->CanRenameTarget();
    }
        });

    // =========================================================================================
    // [Embedded Terminal Actions]
    // =========================================================================================
    auto getTerminalPanel = []() -> TerminalPanel* {
        return ImGuiManager::IsCreated()
            ? dynamic_cast<TerminalPanel*>(ImGuiManager::Get().GetImGuiPanel(L"Terminal"))
            : nullptr;
    };

    sm.RegisterAction({
        .Id = "Terminal.TogglePanel",
        .DisplayNameKey = "Action.Terminal.TogglePanel",
        .CategoryKey = "Terminal.Title",
        .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::GraveAccent, EModifierKey::Ctrl),
        .ExecuteHandler = [getTerminalPanel]() {
            if (auto* panel = getTerminalPanel())
            {
                if (panel->IsOpen() && panel->IsFocused())
                    panel->Close();
                else
                    panel->Focus();
            }
        },
        .CanExecute = [getTerminalPanel]() { return getTerminalPanel() != nullptr; },
        .AllowInTerminal = true
    });

    sm.RegisterAction({
        .Id = "Terminal.NewTab",
        .DisplayNameKey = "Action.Terminal.NewTab",
        .CategoryKey = "Terminal.Title",
        .Context = EShortcutContext::Terminal,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::T, EModifierKey::Ctrl | EModifierKey::Shift),
        .ExecuteHandler = [getTerminalPanel]() {
            if (auto* panel = getTerminalPanel())
            {
                panel->OpenNewTab();
                panel->Focus();
            }
        },
        .CanExecute = [getTerminalPanel]() {
            const auto* panel = getTerminalPanel();
            return panel && panel->IsOpen();
        }
    });

    sm.RegisterAction({
        .Id = "Terminal.Clear",
        .DisplayNameKey = "Action.Terminal.Clear",
        .CategoryKey = "Terminal.Title",
        .Context = EShortcutContext::Terminal,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::L, EModifierKey::Ctrl | EModifierKey::Shift),
        .ExecuteHandler = [getTerminalPanel]() {
            if (auto* panel = getTerminalPanel())
                panel->ClearActiveTab();
        },
        .CanExecute = [getTerminalPanel]() {
            const auto* panel = getTerminalPanel();
            return panel && panel->IsOpen();
        }
    });

    // =========================================================================================
    // [Developer Console Overlay Action]
    // =========================================================================================
    sm.RegisterAction({
        .Id = "Console.ToggleOverlay",
        .DisplayNameKey = "Action.Console.ToggleOverlay",
        .CategoryKey = "Console.Title",
        .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::GraveAccent),
        .ExecuteHandler = []() {
            if (ImGuiManager::IsCreated())
                ImGuiManager::Get().ToggleConsoleOverlay();
        },
        .CanExecute = []() { return ImGuiManager::IsCreated(); }
    });
}

END
