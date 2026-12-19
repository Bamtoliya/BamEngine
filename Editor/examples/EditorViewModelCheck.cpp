#include "ContentBrowserViewModel.h"
#include "InspectorViewModel.h"
#include "PropertyWidgetRegistry.h"
#include "MaterialEditorViewModel.h"
#include "AnimationTimelineViewModel.h"
#include "EditorBridgeViewModel.h"
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
    void Check(bool condition, const char* message)
    {
        if (!condition) throw std::runtime_error(message);
    }

    void RunContentBrowserSuite()
    {
        Editor::ContentBrowserViewModel vm;
        vm.SetItems({
            { "Textures", "", "Assets/Textures", true, 0, 100 },
            { "Hero.png", ".png", "Assets/Hero.png", false, 4096, 200 },
            { "Enemy.fbx", ".FBX", "Assets/Enemy.fbx", false, 8192, 150 },
            { ".hidden", "", "Assets/.hidden", false, 12, 50 },
            { "Brick.png", ".png", "Assets/Brick.png", false, 2048, 300 },
        });

        // Navigation history
        vm.NavigateTo("Assets");
        vm.NavigateTo("Assets/Textures");
        Check(vm.CanGoBack() && !vm.CanGoForward(), "CB nav back/forward initial");
        Check(vm.GoBack() && vm.GetCurrentFolder() == "Assets", "CB GoBack");
        Check(vm.GoForward() && vm.GetCurrentFolder() == "Assets/Textures", "CB GoForward");
        Check(vm.GoUp() && vm.GetCurrentFolder() == "Assets", "CB GoUp");
        const auto crumbs = vm.GetBreadcrumbs();
        Check(crumbs.size() == 1 && crumbs[0] == "Assets", "CB breadcrumbs");

        // Filtering & sorting
        auto visible = vm.GetVisibleItems();
        Check(visible.size() == 4, "CB hidden filtered out");
        Check(visible[0].IsDirectory && visible[0].Name == "Textures", "CB folders first");

        vm.SetExtensionFilter(".png");
        visible = vm.GetVisibleItems();
        Check(visible.size() == 3, "CB extension filter (.png + folder)");

        vm.SetSearchQuery("hero");
        visible = vm.GetVisibleItems();
        Check(visible.size() == 1 && visible[0].Name == "Hero.png", "CB search filter");

        vm.SetSearchQuery("");
        vm.SetExtensionFilter("");
        vm.SetSortMode(Editor::EContentSortMode::SizeDesc);
        visible = vm.GetVisibleItems();
        Check(visible[1].Name == "Enemy.fbx", "CB sort SizeDesc");

        // Selection
        vm.Select("Assets/Hero.png");
        vm.ToggleSelection("Assets/Brick.png");
        Check(vm.GetSelectionCount() == 2, "CB multi-selection");
        vm.ClearSelection();
        Check(vm.GetSelectionCount() == 0, "CB clear selection");

        // Action validation
        Check(!vm.ValidateNewName("bad/name").Allowed, "CB invalid slash");
        Check(!vm.ValidateNewName("trailing.").Allowed, "CB trailing dot");
        Check(vm.ValidateNewName("Valid_Asset").Allowed, "CB valid name");
        Check(!vm.ValidateMoveTo({ "Assets/Textures" }, "Assets/Textures/Sub").Allowed, "CB self-move blocked");
        Check(vm.ValidateMoveTo({ "Assets/Hero.png" }, "Assets/Textures").Allowed, "CB valid move");
    }

    void RunInspectorSuite()
    {
        Editor::InspectorViewModel vm;
        vm.SetLocked(true, 42);
        Check(vm.IsLocked() && vm.GetLockedEntityId() == 42, "Inspector lock state");
        vm.SetLocked(false);
        Check(!vm.IsLocked() && vm.GetLockedEntityId() == 0, "Inspector unlock state");

        vm.SetComponents({
            { "Engine::TransformComponent", "Transform", "Core", true, true },
            { "Engine::LightComponent", "Light", "Rendering", true, true },
            { "Engine::CameraComponent", "Camera", "Rendering", true, false },
        });
        Check(vm.MoveComponentUp("Engine::CameraComponent"), "Inspector move up");
        Check(vm.GetVisibleComponents()[1].QualifiedName == "Engine::CameraComponent", "Inspector order updated");
        Check(vm.MoveComponentDown("Engine::TransformComponent"), "Inspector move down");
        Check(vm.GetVisibleComponents()[1].QualifiedName == "Engine::TransformComponent", "Inspector order down updated");

        vm.SetComponentFilter("render");
        Check(vm.GetVisibleComponents().size() == 2, "Inspector category filter");

        // Multi-edit common value resolution
        const std::vector<float> sameVals{ 2.5f, 2.5f, 2.5f };
        const auto sameRes = Editor::InspectorViewModel::ResolveCommonValue<float>(sameVals);
        Check(sameRes.Valid && !sameRes.IsMixed && sameRes.Value == 2.5f, "Inspector common value same");

        const std::vector<float> mixedVals{ 1.0f, 3.0f };
        const auto mixedRes = Editor::InspectorViewModel::ResolveCommonValue<float>(mixedVals);
        Check(mixedRes.Valid && mixedRes.IsMixed, "Inspector common value mixed");

        const std::vector<std::vector<std::string>> perEntity{
            { "Transform", "Light", "Audio" },
            { "Transform", "Light", "Physics" },
        };
        const auto commonComps = Editor::InspectorViewModel::ResolveCommonComponentNames(perEntity);
        Check(commonComps.size() == 2 && commonComps[0] == "Transform" && commonComps[1] == "Light", "Inspector common components");

        // Overrides
        vm.MarkPropertyOverridden("Transform.scale");
        Check(vm.IsPropertyOverridden("Transform.scale") && vm.GetOverriddenCount() == 1, "Inspector override tracking");
        vm.ClearOverriddenProperties();
        Check(vm.GetOverriddenCount() == 0, "Inspector override clear");

        // PropertyWidgetRegistry
        int drawerCalls = 0;
        auto& reg = vm.GetWidgetRegistry();
        reg.RegisterByTypeName("CustomColor", [&](const Editor::PropertyWidgetContext& ctx)
        {
            ++drawerCalls;
            return ctx.PropertyName == "tint";
        });
        Check(reg.HasTypeName("CustomColor"), "Registry HasTypeName");
        Check(reg.DrawByTypeName({ "CustomColor", "tint", false, false, false, nullptr, nullptr }) && drawerCalls == 1,
            "Registry DrawByTypeName");
    }

    void RunMaterialEditorSuite()
    {
        Editor::MaterialEditorViewModel vm;
        const auto n1 = vm.AddNode("TextureSample", "Albedo", 10.0f, 20.0f);
        const auto n2 = vm.AddNode("MaterialOutput", "Output", 300.0f, 20.0f);
        Check(n1 != 0 && n2 != 0 && vm.GetNodes().size() == 2, "Material add nodes");
        Check(vm.IsDirty() && vm.NeedsCompile(), "Material dirty on edit");

        const auto link = vm.Connect(n1, "RGB", n2, "BaseColor");
        Check(link != 0 && vm.GetLinks().size() == 1, "Material connect");
        Check(vm.Connect(n1, "RGB", n1, "BaseColor") == 0, "Material reject self-link");

        vm.SetParameter("Roughness", "float", "0.35", true);
        Check(vm.FindParameter("Roughness") != nullptr, "Material set parameter");

        vm.MarkClean();
        vm.MarkCompiled();
        Check(!vm.IsDirty() && !vm.NeedsCompile(), "Material clean/compiled");

        Check(vm.Undo() && vm.FindParameter("Roughness") == nullptr, "Material undo parameter");
        Check(vm.Redo() && vm.FindParameter("Roughness") != nullptr, "Material redo parameter");

        Check(vm.RemoveNode(n1) && vm.GetLinks().empty(), "Material remove node cascades links");
        Check(vm.Undo() && vm.GetNodes().size() == 2 && vm.GetLinks().size() == 1, "Material undo node removal");
    }

    void RunTimelineSuite()
    {
        Editor::AnimationTimelineViewModel vm;
        vm.SetDuration(4.0f);
        vm.SetFrameRate(30.0f);
        vm.SetSnapEnabled(true);
        vm.SetLooping(true);

        const auto track = vm.AddTrack("VFX");
        const auto kf1 = vm.AddKeyframe(track, 0.501f, "Burst1");
        const auto kf2 = vm.AddKeyframe(track, 1.0f, "Burst2");
        Check(kf1 != 0 && kf2 != 0, "Timeline add keyframes");

        const auto* found = vm.FindKeyframe(kf1);
        Check(found && std::fabs(found->Time - vm.SnapTime(0.501f)) < 1e-4f, "Timeline snap");

        vm.SelectRange(0.4f, 1.1f);
        Check(vm.GetSelectedCount() == 2, "Timeline SelectRange");
        Check(vm.MoveSelectedKeyframes(0.5f) == 2, "Timeline MoveSelected");
        Check(vm.Undo() && std::fabs(vm.FindKeyframe(kf2)->Time - 1.0f) < 1e-4f, "Timeline Undo move");
        Check(vm.Redo() && std::fabs(vm.FindKeyframe(kf2)->Time - 1.5f) < 1e-4f, "Timeline Redo move");

        vm.Play();
        vm.Advance(2.0f);
        Check(std::fabs(vm.GetCurrentTime() - 2.0f) < 1e-4f, "Timeline Advance");
        vm.Advance(2.5f);
        Check(std::fabs(vm.GetCurrentTime() - 0.5f) < 1e-4f, "Timeline Loop wrap");
        vm.Stop();
        Check(!vm.IsPlaying() && vm.GetCurrentTime() == 0.0f, "Timeline Stop");

        Check(vm.DeleteSelectedKeyframes() == 2, "Timeline DeleteSelected");
        Check(vm.Undo() && vm.FindKeyframe(kf1) != nullptr, "Timeline Undo delete");
    }

    void RunEditorBridgeSuite()
    {
        Editor::EditorBridgeViewModel vm;
        vm.RegisterHandler("scene.ping", [](std::string_view args) -> Editor::BridgeDispatchResult
        {
            return { true, "{\"pong\":true,\"args\":" + (args.empty() ? std::string("{}") : std::string(args)) + "}", {}, {} };
        });

        Check(vm.HasHandler("scene.ping"), "Bridge HasHandler");
        const auto ok = vm.Dispatch("scene.ping", "{\"x\":1}");
        Check(ok.Success && ok.PayloadJson.find("pong") != std::string::npos, "Bridge dispatch ok");

        const auto badJson = vm.Dispatch("scene.ping", "not-json");
        Check(!badJson.Success && badJson.ErrorCode == "INVALID_ARGS", "Bridge invalid json rejected");

        const auto unknown = vm.Dispatch("missing.cmd");
        Check(!unknown.Success && unknown.ErrorCode == "UNKNOWN_COMMAND", "Bridge unknown command rejected");
        Check(vm.GetTotalDispatched() == 3 && vm.GetTotalFailed() == 2, "Bridge stats");

        Check(Editor::EditorBridgeViewModel::NormalizeSlashes("a\\b\\c") == "a/b/c", "Bridge NormalizeSlashes");
        Check(Editor::EditorBridgeViewModel::ClassifyAssetKindFromFilename("Hero.bamprefab.json") == "Prefab", "Bridge classify prefab");
        Check(Editor::EditorBridgeViewModel::ClassifyAssetKindFromFilename("Wood.bammat.json") == "Material", "Bridge classify material");
    }
}

int main(int argc, char* argv[])
{
    try
    {
        const std::string suite = (argc >= 2 && argv[1]) ? argv[1] : "all";
        if (suite == "all" || suite == "content_browser") RunContentBrowserSuite();
        if (suite == "all" || suite == "inspector") RunInspectorSuite();
        if (suite == "all" || suite == "material_editor") RunMaterialEditorSuite();
        if (suite == "all" || suite == "animation_timeline") RunTimelineSuite();
        if (suite == "all" || suite == "editor_bridge") RunEditorBridgeSuite();
        std::cout << "EditorViewModelCheck (" << suite << ") PASSED\n";
        return 0;
    }
    catch (const std::exception& ex)
    {
        std::cerr << "EditorViewModelCheck FAILED: " << ex.what() << "\n";
        return 1;
    }
}
