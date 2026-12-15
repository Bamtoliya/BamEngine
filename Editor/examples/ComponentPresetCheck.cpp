#include "ComponentPresetService.h"
#include "RenderComponents.h"
#include "Scene.h"
#include "SceneEditHistory.h"
#include "WorldComponents.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
    struct SceneDeleter { void operator()(Engine::Scene* scene) const { if (scene) scene->Release(); } };
    using ScenePtr = std::unique_ptr<Engine::Scene, SceneDeleter>;

    void Check(bool condition, const char* message)
    {
        if (!condition)
            throw std::runtime_error(message);
    }

    bool Near(float a, float b, float eps = 0.001f)
    {
        return std::isfinite(a) && std::isfinite(b) && std::abs(a - b) <= eps;
    }

    struct ScopedTempDir
    {
        std::filesystem::path Path;
        ScopedTempDir()
        {
            Path = std::filesystem::temp_directory_path() / L"BamEngine_ComponentPresetCheck";
            std::error_code ec;
            std::filesystem::remove_all(Path, ec);
            std::filesystem::create_directories(Path, ec);
        }
        ~ScopedTempDir()
        {
            std::error_code ec;
            std::filesystem::remove_all(Path, ec);
        }
    };

    void TestExclusionAndValidation()
    {
        const auto& reg = Engine::ReflectionRegistry::Get();

        const auto* idEntry = reg.FindComponent("Engine::IDComponent");
        const auto* nameEntry = reg.FindComponent("Engine::NameComponent");
        const auto* transformEntry = reg.FindComponent("Engine::TransformComponent");
        const auto* hierarchyEntry = reg.FindComponent("Engine::HierarchyComponent");
        const auto* lightEntry = reg.FindComponent("Engine::LightComponent");
        const auto* cameraEntry = reg.FindComponent("Engine::CameraComponent");

        Check(idEntry != nullptr && !Editor::ComponentPresetService::IsComponentPresettable(*idEntry),
            "IDComponent must be excluded from presets");
        Check(nameEntry != nullptr && !Editor::ComponentPresetService::IsComponentPresettable(*nameEntry),
            "NameComponent must be excluded from presets");
        Check(transformEntry != nullptr && !Editor::ComponentPresetService::IsComponentPresettable(*transformEntry),
            "TransformComponent must be excluded from presets");
        Check(hierarchyEntry != nullptr && !Editor::ComponentPresetService::IsComponentPresettable(*hierarchyEntry),
            "HierarchyComponent must be excluded from presets");
        Check(lightEntry != nullptr && Editor::ComponentPresetService::IsComponentPresettable(*lightEntry),
            "LightComponent should be presettable");
        Check(cameraEntry != nullptr && Editor::ComponentPresetService::IsComponentPresettable(*cameraEntry),
            "CameraComponent should be presettable");

        // VISIBLE(false) property (LightingLayerMask) must be excluded.
        const auto props = Editor::ComponentPresetService::ListPresettableProperties(*lightEntry);
        Check(std::ranges::find(props, "Intensity") != props.end(), "Intensity should be presettable");
        Check(std::ranges::find(props, "LightingLayerMask") == props.end(),
            "Hidden property LightingLayerMask must be excluded from presets");

        // EnsurePresetExtension handles Korean paths and normalizes extension.
        const std::filesystem::path normalized = Editor::ComponentPresetService::EnsurePresetExtension(
            std::filesystem::path(L"C:/Temp/조명프리셋"));
        Check(normalized.filename().wstring() == L"조명프리셋.bampreset.json",
            "EnsurePresetExtension should append .bampreset.json safely on Korean paths");
        const std::filesystem::path alreadyNormalized = Editor::ComponentPresetService::EnsurePresetExtension(normalized);
        Check(alreadyNormalized == normalized, "EnsurePresetExtension should be idempotent");
    }

    void TestCaptureSaveLoadDiffApplyAndUndo(const std::filesystem::path& tempDir)
    {
        const auto& reg = Engine::ReflectionRegistry::Get();
        const auto* lightEntry = reg.FindComponent("Engine::LightComponent");
        const auto* cameraEntry = reg.FindComponent("Engine::CameraComponent");
        Check(lightEntry != nullptr && cameraEntry != nullptr, "Required component entries missing");

        ScenePtr scene(Engine::Scene::Create());
        Check(bool(scene), "Failed to create scene");

        auto& sourceEntity = scene->CreateEntity();
        auto& targetEntity = scene->CreateEntity();
        auto& world = scene->GetRegistry();
        const entt::entity srcHandle = sourceEntity.GetEntityHandle();
        const entt::entity dstHandle = targetEntity.GetEntityHandle();

        auto& srcLight = world.emplace<Engine::LightComponent>(srcHandle);
        srcLight.LightType = Engine::ELightType::Spot;
        srcLight.Color = Engine::vec3(1.0f, 0.5f, 0.25f);
        srcLight.Intensity = 4.5f;
        srcLight.Range = 32.0f;
        srcLight.SpotInnerAngle = 12.0f;
        srcLight.SpotOuterAngle = 42.0f;
        srcLight.LightingLayerMask = 0x000000FFu;

        auto& dstLight = world.emplace<Engine::LightComponent>(dstHandle);
        dstLight.LightType = Engine::ELightType::Point;
        dstLight.Color = Engine::vec3(0.1f, 0.2f, 0.3f);
        dstLight.Intensity = 1.0f;
        dstLight.Range = 10.0f;
        dstLight.LightingLayerMask = 0x0000AA00u;

        world.emplace<Engine::CameraComponent>(dstHandle);

        // 1. Capture & File Save/Load Round-Trip (34-V01)
        Editor::ComponentPresetAsset captured;
        Check(bool(Editor::ComponentPresetService::CaptureFromComponent(world, srcHandle, *lightEntry, captured)),
            "CaptureFromComponent failed");
        Check(captured.TargetType == "Engine::LightComponent", "Captured TargetType mismatch");
        Check(std::ranges::find(captured.IncludedProperties, "LightingLayerMask") == captured.IncludedProperties.end(),
            "Captured preset must not include hidden LightingLayerMask");

        const std::filesystem::path presetPath = tempDir / L"WarmSpotLight.bampreset.json";
        Check(bool(Editor::ComponentPresetService::SavePresetFile(presetPath, captured)), "SavePresetFile failed");

        Editor::ComponentPresetAsset loaded;
        Check(bool(Editor::ComponentPresetService::LoadPresetFile(presetPath, loaded)), "LoadPresetFile failed");
        Check(loaded.SchemaVersion == Editor::ComponentPresetAsset::CurrentSchemaVersion, "Loaded SchemaVersion mismatch");
        Check(loaded.TargetType == captured.TargetType, "Loaded TargetType mismatch");

        // 2. Type Mismatch Rejection (34-V01)
        std::vector<Editor::ComponentPresetPropertyDiff> badDiffs;
        const auto mismatchDiff = Editor::ComponentPresetService::BuildDiffPreview(
            world, dstHandle, *cameraEntry, loaded, badDiffs);
        Check(mismatchDiff.Code == Editor::EComponentPresetError::TypeMismatch,
            "BuildDiffPreview must reject mismatched TargetType");
        const auto mismatchApply = Editor::ComponentPresetService::ApplyToComponent(
            world, dstHandle, *cameraEntry, loaded);
        Check(mismatchApply.Code == Editor::EComponentPresetError::TypeMismatch,
            "ApplyToComponent must reject mismatched TargetType");

        // 3. Diff Preview Accuracy (34-V02)
        std::vector<Editor::ComponentPresetPropertyDiff> diffs;
        Check(bool(Editor::ComponentPresetService::BuildDiffPreview(world, dstHandle, *lightEntry, loaded, diffs)),
            "BuildDiffPreview failed");
        const auto findDiff = [&](std::string_view name) -> const Editor::ComponentPresetPropertyDiff*
        {
            for (const auto& d : diffs)
                if (d.PropertyName == name) return &d;
            return nullptr;
        };
        const auto* intensityDiff = findDiff("Intensity");
        const auto* rangeDiff = findDiff("Range");
        Check(intensityDiff != nullptr && intensityDiff->Changed, "Intensity diff must be marked Changed");
        Check(rangeDiff != nullptr && rangeDiff->Changed, "Range diff must be marked Changed");
        Check(findDiff("LightingLayerMask") == nullptr, "Hidden LightingLayerMask must not appear in Diff");

        // 4. Selective Apply (Exclude Mask) + Single SceneEditHistory Undo/Redo (34-V02)
        Editor::SceneEditHistory history;
        history.Synchronize(scene.get(), true);
        const std::array targets{ dstHandle };
        auto before = Editor::SceneEditSnapshot::Capture(*scene, targets);
        Check(bool(before), "Failed to capture SceneEditSnapshot before preset apply");

        const std::array<std::string, 2> selectedProps{ "Intensity", "Color" };
        Check(bool(Editor::ComponentPresetService::ApplyToComponent(world, dstHandle, *lightEntry, loaded, selectedProps)),
            "Selective ApplyToComponent failed");

        auto after = Editor::SceneEditSnapshot::Capture(*scene, targets);
        Check(bool(after), "Failed to capture SceneEditSnapshot after preset apply");
        history.Record(std::move(before), std::move(after), "History.Command.ApplyPreset", false);

        Check(Near(dstLight.Intensity, 4.5f), "Selected Intensity must be applied");
        Check(Near(dstLight.Color.x, 1.0f) && Near(dstLight.Color.y, 0.5f) && Near(dstLight.Color.z, 0.25f),
            "Selected Color must be applied");
        Check(Near(dstLight.Range, 10.0f), "Unselected Range must remain untouched");
        Check(dstLight.LightType == Engine::ELightType::Point, "Unselected LightType must remain untouched");
        Check(dstLight.LightingLayerMask == 0x0000AA00u, "Hidden LightingLayerMask must remain untouched");

        // Single Undo must revert all applied properties at once!
        Check(history.Undo(), "SceneEditHistory Undo failed");
        Check(Near(dstLight.Intensity, 1.0f), "Undo must restore original Intensity");
        Check(Near(dstLight.Color.x, 0.1f) && Near(dstLight.Color.y, 0.2f) && Near(dstLight.Color.z, 0.3f),
            "Undo must restore original Color");

        // Redo must re-apply!
        Check(history.Redo(), "SceneEditHistory Redo failed");
        Check(Near(dstLight.Intensity, 4.5f), "Redo must re-apply Intensity");

        // 5. Non-propagating Value Copy (34-V03): modifying preset file later must not mutate applied entity.
        srcLight.Intensity = 99.0f;
        Editor::ComponentPresetAsset updatedPreset;
        Check(bool(Editor::ComponentPresetService::CaptureFromComponent(world, srcHandle, *lightEntry, updatedPreset)),
            "Re-capture failed");
        Check(bool(Editor::ComponentPresetService::SavePresetFile(presetPath, updatedPreset)),
            "Overwrite preset file failed");
        Check(Near(dstLight.Intensity, 4.5f),
            "Editing saved preset file must not propagate to already-applied entity");
    }

    void TestCorruptAndUnsupportedPresets(const std::filesystem::path& tempDir)
    {
        Editor::ComponentPresetAsset preset;

        // Missing file
        const auto missingRes = Editor::ComponentPresetService::LoadPresetFile(tempDir / L"DoesNotExist.bampreset.json", preset);
        Check(missingRes.Code == Editor::EComponentPresetError::IoFailed, "Missing file must return IoFailed");

        // Corrupt JSON
        const std::filesystem::path corruptPath = tempDir / L"Corrupt.bampreset.json";
        {
            std::ofstream out(corruptPath, std::ios::binary);
            out << "{ invalid json ";
        }
        const auto corruptRes = Editor::ComponentPresetService::LoadPresetFile(corruptPath, preset);
        Check(corruptRes.Code == Editor::EComponentPresetError::InvalidDocument, "Corrupt JSON must return InvalidDocument");

        // Unsupported SchemaVersion
        const std::filesystem::path futurePath = tempDir / L"FutureSchema.bampreset.json";
        {
            std::ofstream out(futurePath, std::ios::binary);
            out << R"({"SchemaVersion":99,"TargetType":"Engine::LightComponent","Values":{"Intensity":2.0}})";
        }
        const auto futureRes = Editor::ComponentPresetService::LoadPresetFile(futurePath, preset);
        Check(futureRes.Code == Editor::EComponentPresetError::InvalidSchemaVersion,
            "Unsupported SchemaVersion must return InvalidSchemaVersion");
    }
}

int main()
{
    try
    {
        Check(Engine::ReflectionRegistry::Create() != nullptr, "ReflectionRegistry init failed");
        ScopedTempDir tempDir;
        TestExclusionAndValidation();
        TestCaptureSaveLoadDiffApplyAndUndo(tempDir.Path);
        TestCorruptAndUnsupportedPresets(tempDir.Path);
        Engine::ReflectionRegistry::Destroy();
        std::cout << "[ComponentPresetCheck] All FP-34 preset tests passed.\n";
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << "[ComponentPresetCheck] FAILED: " << error.what() << '\n';
        Engine::ReflectionRegistry::Destroy();
        return 1;
    }
}
