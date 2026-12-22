#include <imgui.h>
#include "Engine_Includes.h"
#include "ReflectionInspectorSupport.h"
#include "MaterialInstance.h"
#include "Model.h"
#include "ReflectionPropertyDrawer.h"
#include "EditCondition.h"
#include "InputManager.h"
#include "ReflectionRegistry.h"
#include "WorldComponents.h"
#include "RenderComponents.h"
#include "PhysicsComponent.h"
#include <archive/JsonArchive.h>
#include <iostream>
#include <algorithm>
#include <array>
#include <limits>
#include <memory>
#include <utility>
#include <cstdint>
#include <vector>
#include "ResourcePicker.h"
#include "ResourceReference.h"
#include "AssetPathPicker.h"
#include "PlatformPath.h"
#include "RectTransformComponent.h"
#include "ParticleEffect.h"
#include "SpringArmComponent.h"
#include "SceneManager.h"
#include "TerrainComponent.h"

namespace Editor::Detail
{
    bool RecordThumbnailRequests = false;
    std::vector<std::filesystem::path> ThumbnailRequests;

    ResourceFieldThumbnail GetResourcePickerThumbnail(const std::filesystem::path& path)
    {
        if (RecordThumbnailRequests) ThumbnailRequests.push_back(path);
        return {};
    }

    ImTextureID GetResourcePickerTextureID(Engine::RHITexture*)
    {
        return ImTextureID{};
    }

    bool DrawResourceContextMenu(const std::filesystem::path&)
    {
        return false;
    }

    bool RequestOpenResourceEditor(const std::filesystem::path&)
    {
        return false;
    }
}

namespace
{
    struct Scope
    {
        ~Scope()
        {
            if (ImGui::GetCurrentContext()) ImGui::DestroyContext();
            Engine::SceneManager::Destroy();
            Engine::ReflectionRegistry::Destroy();
            Engine::ResourceManager::Destroy();
            Engine::LocalizationManager::Destroy();
            Engine::InputManager::Destroy();
        }
    };

    bool Fail(const char* message) { std::cerr << message << '\n'; return false; }

    bool CheckPayloads()
    {
        const std::wstring path = L"Resources/Texture/uv1.png";
        const int bytes = static_cast<int>((path.size() + 1) * sizeof(wchar_t));
        if (Editor::DecodeInspectorResourcePath(path.c_str(), bytes) != path ||
            Editor::DecodeInspectorResourcePath(nullptr, bytes) ||
            Editor::DecodeInspectorResourcePath(path.c_str(), bytes - 1) ||
            Editor::DecodeInspectorResourcePath(path.c_str(), bytes - sizeof(wchar_t)))
            return Fail("Malformed resource paths were accepted.");
        std::vector<char> unaligned(bytes + 1);
        std::memcpy(unaligned.data() + 1, path.c_str(), bytes);
        if (Editor::DecodeInspectorResourcePath(unaligned.data() + 1, bytes) != path)
            return Fail("Byte-buffer path decoding assumed wchar_t alignment.");
        return true;
    }

    bool CheckResourceTypes()
    {
        auto& manager = Engine::ResourceManager::Get();
        auto texture = manager.AddResource<Engine::Texture>(L"Resources/Texture/uv1.png",
            Engine::Texture::CreateEmpty());
        auto mesh = manager.AddResource<Engine::Mesh>(L"InspectorTestMesh", Engine::Mesh::CreateEmpty());
        auto material = manager.AddResource<Engine::Material>(L"InspectorTestMaterial",
            Engine::Material::CreateEmpty());
        auto instance = manager.AddResource<Engine::MaterialInstance>(L"InspectorTestInstance",
            Engine::MaterialInstance::CreateEmpty());
        Engine::ResourceHandle<Engine::Texture> selected;
        Engine::ResourceHandle<Engine::MaterialInterface> base;
        if (!Editor::TryAssignInspectorResource(selected, texture.GetRawHandle()) ||
            Editor::TryAssignInspectorResource(selected, mesh.GetRawHandle()) || selected != texture ||
            !Editor::TryAssignInspectorResource(base, material.GetRawHandle()) ||
            !Editor::TryAssignInspectorResource(base, instance.GetRawHandle()) ||
            Editor::TryAssignInspectorResource(base, texture.GetRawHandle()))
            return Fail("Resource assignment lost type safety or base-type compatibility.");

        const auto provenance = std::make_shared<const Engine::ResourceBundleProvenance>(
            Engine::ResourceBundleProvenance{ L"model.bammodel", 0, L"texture.png" });
        Engine::ResourceHandleArchiveAccess::SetBundleProvenance(selected, provenance);
        if (!Editor::TryAssignInspectorResource(selected, texture.GetRawHandle()) ||
            selected.GetBundleProvenance() != provenance.get() ||
            Editor::TryAssignInspectorResource(selected, mesh.GetRawHandle()) ||
            selected.GetBundleProvenance() != provenance.get())
            return Fail("Reselecting or rejecting a resource lost its bundle provenance.");

        const auto baseProvenance = std::make_shared<const Engine::ResourceBundleProvenance>(
            Engine::ResourceBundleProvenance{ L"model.bammodel", 0, L"material.bammat" });
        Engine::ResourceHandleArchiveAccess::SetBundleProvenance(base, baseProvenance);
        if (!Editor::TryAssignInspectorResource(base, instance.GetRawHandle()) ||
            base.GetBundleProvenance() != baseProvenance.get() ||
            !Editor::TryAssignInspectorResource(base, material.GetRawHandle()) ||
            base.GetRawHandle() != material.GetRawHandle() || base.GetBundleProvenance())
            return Fail("Resource reselection or replacement handled bundle provenance incorrectly.");

        const auto texturePath = Engine::PlatformPath::GetProjectAssetRoot() / L"InspectorProvenanceTexture.png";
        const auto spritePath = texturePath.parent_path() / L"InspectorProvenanceTexture.bamsprite.json";
        const auto spriteKey = Engine::NormalizePath(Engine::PlatformPath::ToProjectRelative(spritePath).wstring());
        if (Engine::PlatformPath::IsReadOnlyTarget(texturePath) &&
            Engine::PlatformPath::GetEngineResourceRoot() != Engine::PlatformPath::GetProjectAssetRoot())
            return Fail("Sprite provenance test path resolves to a read-only target.");
        auto spriteTexture = manager.AddResource<Engine::Texture>(L"InspectorProvenanceTexture", Engine::Texture::CreateEmpty());
        if (!spriteTexture) return Fail("Could not register the sprite provenance test texture.");
        spriteTexture->SetPath(texturePath.wstring());
        auto sprite = manager.AddResource<Engine::Sprite>(spriteKey, Engine::Sprite::CreateEmpty());
        if (!sprite || manager.GetResourceHandle<Engine::Sprite>(spriteKey) != sprite)
            return Fail("Could not register the existing sprite for provenance testing.");
        Engine::ResourceHandleArchiveAccess::SetBundleProvenance(sprite, provenance);
        if (!Editor::TryAssignInspectorResource(sprite, spriteTexture.GetRawHandle()) ||
            sprite.GetBundleProvenance() != provenance.get())
            return Fail("Resolving the same sprite from a texture lost its bundle provenance.");
        return true;
    }

    bool CheckColliderValidation()
    {
        Engine::ColliderComponent original;
        original.ClearDirty();
        auto candidate = original;
        const auto& registry = Engine::ReflectionRegistry::Get().GetRegistry();
        const auto* type = registry.FindType<Engine::ColliderComponent>();
        const auto* shape = type ? type->FindProperty("m_Shape") : nullptr;
        Engine::ColliderShape invalid = Engine::SphereShape{ -1.0f };
        if (!shape || shape->TryWriteValue(reflection::ObjectView::From(candidate),
            reflection::ValueView::From(invalid)) != reflection::PropertyAccessError::None)
            return Fail("Collider shape reflection is unavailable.");
        if (Editor::TryCommitInspectorCollider(original, candidate) || original.IsDirty() ||
            original.GetShapeType() != Engine::EColliderShapeType::Box)
            return Fail("Rejected collider edits changed the original.");
        candidate = original;
        if (!candidate.SetOffset({ 2.0f, 0.0f, 0.0f }) ||
            !Editor::TryCommitInspectorCollider(original, candidate) || !original.IsDirty())
            return Fail("Validated collider edits were not committed or marked dirty.");
        return true;
    }

    bool CheckJointArchiveBoundary()
    {
        auto& registry = Engine::ReflectionRegistry::Get();
        entt::registry world;
        const auto entity = world.create();
        world.emplace<Engine::JointComponent>(entity).ConnectedEntity = world.create();
        archive::JsonArchive writer;
        std::string before, after;
        if (!writer.Write("Keep", 7) || !writer.ToJson(before)) return false;
        const auto result = registry.WriteComponent<Engine::JointComponent>(writer, "Joint", world, entity);
        if (result.Code != archive::ArchiveErrorCode::UnsupportedType ||
            !writer.ToJson(after) || before != after)
            return Fail("Unresolved Joint references were silently omitted or corrupted the document.");
        return true;
    }

    bool CheckAssetPathPickerThumbnail()
    {
        const auto frame = [](const std::string& current)
        {
            std::string selected = "unchanged";
            Editor::AssetPathPickerOptions options;
            options.Id = "ThumbnailCheck";
            ImGui::NewFrame();
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
            ImGui::SetNextWindowSize(ImVec2(600.0f, 500.0f));
            ImGui::Begin("AssetPathPickerThumbnailCheck");
            const bool changed = Editor::DrawInspectorAssetPathPicker(current, selected, {}, true, options);
            ImGui::End();
            ImGui::Render();
            return !changed && selected == "unchanged";
        };

        const std::string current = "Project://Textures/Preview.png";
        Editor::Detail::RecordThumbnailRequests = true;
        Editor::Detail::ThumbnailRequests.clear();
        const bool selectedUnchanged = frame(current);
        const auto expected = Engine::PlatformPath::ResolveUri(Engine::Utf8ToPath(current));
        const bool requested = Editor::Detail::ThumbnailRequests.size() == 1 &&
            Editor::Detail::ThumbnailRequests.front() == expected;
        Editor::Detail::ThumbnailRequests.clear();
        const bool emptyUnchanged = frame("");
        const bool emptySkipped = Editor::Detail::ThumbnailRequests.empty();
        Editor::Detail::RecordThumbnailRequests = false;
        if (!selectedUnchanged || !requested || !emptyUnchanged || !emptySkipped)
            return Fail("Asset path picker did not request the selected thumbnail or preserve the empty state.");
        return true;
    }

    bool CheckDragDrop(const reflection::Registry& registry)
    {
        struct Owner
        {
            Engine::ResourceHandle<Engine::Texture> Texture;
            Engine::ResourceHandle<Engine::Mesh> Mesh;
        };
        Owner owner;
        auto texture = reflection::MakeProperty<&Owner::Texture>("Texture", "ResourceHandle<Texture>");
        auto mesh = reflection::MakeProperty<&Owner::Mesh>("Mesh", "ResourceHandle<Mesh>");
        static_cast<void>(texture.Metadata.Add("Editable", true));
        static_cast<void>(mesh.Metadata.Add("Editable", true));
        const std::wstring path = L"Resources/Texture/uv1.png";
        auto& io = ImGui::GetIO();
        const auto frame = [&](const reflection::PropertyInfo& property, bool source, bool readOnly)
        {
            ImGui::NewFrame();
            if (source && ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceExtern))
            {
                ImGui::SetDragDropPayload("CONTENT_BROWSER_ITEM", path.c_str(),
                    (path.size() + 1) * sizeof(wchar_t));
                ImGui::EndDragDropSource();
            }
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
            ImGui::SetNextWindowSize(ImVec2(600.0f, 500.0f));
            ImGui::Begin("DragDropCheck");
            ImGui::SetCursorScreenPos(ImVec2(20.0f, 40.0f));
            const auto object = readOnly ? reflection::ObjectView::From(std::as_const(owner)) :
                reflection::ObjectView::From(owner);
            const bool changed = Editor::ReflectionPropertyDrawer::DrawValue(property, object, &registry);
            ImGui::End();
            ImGui::Render();
            return changed;
        };
        const auto drop = [&](const reflection::PropertyInfo& property, bool readOnly)
        {
            frame(property, false, readOnly);
            io.AddMousePosEvent(70.0f, 48.0f);
            io.AddMouseButtonEvent(0, true);
            frame(property, true, readOnly);
            frame(property, true, readOnly);
            io.AddMouseButtonEvent(0, false);
            return frame(property, true, readOnly);
        };
        if (!drop(texture, false) || !owner.Texture.IsValid())
            return Fail("Resource drag/drop did not assign a compatible loaded resource.");
        const auto selected = owner.Texture;
        if (drop(mesh, false) || owner.Mesh.IsValid() || owner.Texture != selected)
            return Fail("A resource drop accepted the wrong resource type.");
        owner.Texture.Reset();
        if (drop(texture, true) || owner.Texture.IsValid())
            return Fail("A resource drop modified a read-only object.");
        return true;
    }

    bool CheckFoliageModelPicker(const reflection::Registry& registry)
    {
        const auto* type = registry.FindType<Engine::TerrainFoliageLayer>();
        const auto* modelProperty = type ? type->FindProperty("ModelHandle") : nullptr;
        if (!modelProperty || Editor::InspectorMetadataText(modelProperty->Metadata, "DisplayName") != "PROP_TERRAIN_FOLIAGE_MODEL")
            return Fail("Foliage model property or its label is missing.");

        auto& manager = Engine::ResourceManager::Get();
        const std::wstring path = L"InspectorFoliageModel.bammodel";
        const auto model = manager.AddResource<Engine::Model>(path, Engine::Model::CreateEmpty());
        if (!model.IsValid()) return Fail("Could not register the test foliage model.");
        Engine::TerrainFoliageLayer layer;
        const auto shown = [&](const char* name)
        {
            const auto* property = type->FindProperty(name);
            if (!property) return false;
            const auto result = Editor::EvaluateEditCondition(*property, *type, reflection::ObjectView::From(layer), &registry);
            return result.Error.empty() && result.Met;
        };
        if (!shown("MeshHandle") || !shown("CardPreset") || !shown("Lod1MeshHandle"))
            return Fail("Default foliage mesh controls are hidden.");

        auto& io = ImGui::GetIO();
        const auto frame = [&](bool source, bool readOnly, const std::wstring& payloadPath)
        {
            ImGui::NewFrame();
            if (source && ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceExtern))
            {
                ImGui::SetDragDropPayload("CONTENT_BROWSER_ITEM", payloadPath.c_str(), (payloadPath.size() + 1) * sizeof(wchar_t));
                ImGui::EndDragDropSource();
            }
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
            ImGui::SetNextWindowSize(ImVec2(600.0f, 500.0f));
            ImGui::Begin("FoliageModelPickerCheck");
            ImGui::SetCursorScreenPos(ImVec2(20.0f, 40.0f));
            const auto object = readOnly ? reflection::ObjectView::From(std::as_const(layer)) :
                reflection::ObjectView::From(layer);
            const bool changed = Editor::ReflectionPropertyDrawer::DrawValue(*modelProperty, object, &registry);
            ImGui::End();
            ImGui::Render();
            return changed;
        };
        const auto drop = [&](bool readOnly, const std::wstring& payloadPath)
        {
            frame(false, readOnly, payloadPath);
            io.AddMousePosEvent(70.0f, 48.0f);
            io.AddMouseButtonEvent(0, true);
            frame(true, readOnly, payloadPath);
            frame(true, readOnly, payloadPath);
            io.AddMouseButtonEvent(0, false);
            return frame(true, readOnly, payloadPath);
        };
        if (drop(true, path) || layer.ModelHandle.IsValid())
            return Fail("A model drop modified a read-only foliage layer.");
        if (!drop(false, path) || layer.ModelHandle != model)
            return Fail("The foliage model property did not accept a compatible model drop.");
        if (drop(false, L"Resources/Texture/uv1.png") || layer.ModelHandle != model)
            return Fail("A non-model resource changed the foliage model selection.");
        layer.CardPreset = Engine::ETerrainFoliageCardPreset::CrossQuad;
        if (shown("MeshHandle") || shown("CardPreset") || shown("Lod1MeshHandle") ||
            !shown("EnableTreeWind") || !shown("UseSphericalCanopyNormals") || !shown("BillboardMaterialHandle"))
            return Fail("Foliage model property visibility does not match model precedence.");
        layer.ModelHandle.Reset();
        if (!shown("MeshHandle") || !shown("CardPreset") || shown("EnableTreeWind") ||
            shown("UseSphericalCanopyNormals") || shown("BillboardMaterialHandle"))
            return Fail("Clearing the foliage model did not restore card property visibility.");
        return true;
    }

    bool CheckInteractions(const reflection::Registry& registry)
    {
        Engine::LightComponent light;
        Engine::NameComponent name;
        const auto* lightType = registry.FindType<Engine::LightComponent>();
        const auto* nameType = registry.FindType<Engine::NameComponent>();
        Engine::RectTransformComponent rect;
        const auto* rectType = registry.FindType<Engine::RectTransformComponent>();
        Editor::ReflectionObjectEditSettings anchorOnly;
        anchorOnly.HiddenProperties = { "sizeDelta", "pivot", "scale", "rotation" };
        const auto* enabled = lightType ? lightType->FindProperty("IsEnabled") : nullptr;
        if (!enabled || !nameType || !rectType) return false;
        auto& io = ImGui::GetIO();
        ImVec2 clickPoint;
        float expandedHeight = 0.0f;
        const auto frame = [&](bool categories, bool readOnly)
        {
            ImGui::NewFrame();
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
            ImGui::SetNextWindowSize(ImVec2(600.0f, 500.0f));
            ImGui::Begin("InteractionCheck");
            ImGui::SetCursorScreenPos(ImVec2(20.0f, 40.0f));
            bool changed = false;
            if (categories)
            {
                clickPoint = ImVec2(35.0f, 48.0f);
                Editor::ReflectionPropertyDrawer::DrawPropertyTable(*rectType, reflection::ObjectView::From(rect), &registry, &anchorOnly);
                expandedHeight = ImGui::GetCursorScreenPos().y - 40.0f;
            }
            else
            {
                const auto object = readOnly ? reflection::ObjectView::From(std::as_const(light)) :
                    reflection::ObjectView::From(light);
                changed = Editor::ReflectionPropertyDrawer::DrawValue(*enabled, object, &registry);
                const auto min = ImGui::GetItemRectMin();
                const auto max = ImGui::GetItemRectMax();
                clickPoint = ImVec2((min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f);
            }
            ImGui::End();
            ImGui::Render();
            return changed;
        };
        const auto click = [&](bool categories, bool readOnly)
        {
            io.AddMousePosEvent(clickPoint.x, clickPoint.y);
            frame(categories, readOnly);
            io.AddMouseButtonEvent(0, true);
            frame(categories, readOnly);
            io.AddMouseButtonEvent(0, false);
            return frame(categories, readOnly);
        };
        frame(false, false);
        if (!click(false, false) || light.IsEnabled)
            return Fail("Checkbox input did not reach the reflected component.");
        frame(false, true);
        if (click(false, true) || light.IsEnabled)
            return Fail("A read-only component accepted widget input.");
        frame(true, false);
        const float opened = expandedHeight;
        click(true, false);
        if (expandedHeight >= opened) return Fail("Property category did not collapse.");
        auto& localization = Engine::LocalizationManager::Get();
        static_cast<void>(localization.SetCurrentLanguage(ELocalizationLanguage::English));
        frame(true, false);
        if (expandedHeight >= opened) return Fail("Language change reset the category state.");
        click(true, false);
        if (expandedHeight <= ImGui::GetFrameHeight()) return Fail("Property category did not expand.");
        const auto* hierarchyType = registry.FindType<Engine::HierarchyComponent>();
        if (!hierarchyType || Editor::ReflectionPropertyDrawer::IsVisible(*hierarchyType) ||
            !Editor::ReflectionPropertyDrawer::IsVisible(*nameType))
            return Fail("Type visibility metadata was not respected.");
        Engine::HierarchyComponent hierarchy;
        ImGui::NewFrame();
        ImGui::Begin("HiddenComponentCheck");
        const auto before = ImGui::GetCursorScreenPos();
        const auto object = reflection::ObjectView::From(hierarchy);
        bool changed = Editor::ReflectionPropertyDrawer::DrawObject(*hierarchyType, object, &registry);
        changed |= Editor::ReflectionPropertyDrawer::DrawPropertyTable(*hierarchyType, object, &registry);
        const auto after = ImGui::GetCursorScreenPos();
        ImGui::End();
        ImGui::Render();
        if (changed || before.x != after.x || before.y != after.y)
            return Fail("A hidden component still consumed Inspector space.");
        entt::registry world;
        const auto entity = world.create();
        world.emplace<Engine::HierarchyComponent>(entity);
        bool visitedHierarchy = false;
        const auto result = Engine::ReflectionRegistry::Get().ForEachComponent(world, entity,
            [&](const reflection::TypeInfo&, const reflection::ObjectView& value)
            {
                visitedHierarchy |= value.Is<Engine::HierarchyComponent>();
                return true;
            });
        if (result != Engine::ComponentVisitResult::Completed || !visitedHierarchy)
            return Fail("Inspector visibility incorrectly removed the component from engine traversal.");
        return true;
    }

    bool CheckCommonBoolDrawers(const reflection::Registry& registry)
    {
        struct Owner
        {
            bool Enabled = false;
            bool Gate = true;
            int Keep = 0;
        };

        Owner first{ false, true, 11 }, second{ true, true, 22 };
        auto type = reflection::TypeInfo::For<Owner>("CommonBoolOwner");
        auto enabled = reflection::MakeProperty<&Owner::Enabled>("Enabled", "bool");
        static_cast<void>(enabled.Metadata.Add("Editable", true));
        static_cast<void>(enabled.Metadata.Add("DisplayName", std::string("PROP_ENABLED")));
        static_cast<void>(enabled.Metadata.Add("EditCondition", std::string("Gate")));
        type.Properties.push_back(std::move(enabled));

        auto gate = reflection::MakeProperty<&Owner::Gate>("Gate", "bool");
        static_cast<void>(gate.Metadata.Add("Visible", false));
        type.Properties.push_back(std::move(gate));

        Editor::ReflectionObjectEditSettings secondSettings;
        auto& io = ImGui::GetIO();
        const auto frame = [&](bool readOnly)
            {
                const std::array objects{
                    reflection::ObjectView::From(first),
                    readOnly ? reflection::ObjectView::From(std::as_const(second)) :
                        reflection::ObjectView::From(second)
                };
                const std::array<const Editor::ReflectionObjectEditSettings*, 2> settings{ nullptr, &secondSettings };

                ImGui::NewFrame();
                ImGui::SetNextWindowPos(ImVec2(0, 0));
                ImGui::SetNextWindowSize(ImVec2(600, 500));
                ImGui::Begin("CommonBoolCheck");
                ImGui::SetCursorScreenPos(ImVec2(20, 40));
                const bool changed = Editor::ReflectionPropertyDrawer::DrawCommonBoolProperties(
                    type, objects, &registry, settings);
                ImGui::Dummy(ImVec2(0.0f, 0.0f));
                ImGui::End();
                ImGui::Render();
                return changed;
            };
        const auto click = [&](bool readOnly)
            {
                io.AddMousePosEvent(28, 48);
                frame(readOnly);
                io.AddMouseButtonEvent(0, true);
                frame(readOnly);
                io.AddMouseButtonEvent(0, false);
                return frame(readOnly);
            };

        if (frame(false) || first.Enabled || !second.Enabled)
            return Fail("Drawing common bools changed data without input.");
        if (!click(false) || !first.Enabled || !second.Enabled || first.Keep != 11 || second.Keep != 22)
            return Fail("Mixed bool editing failed or changed another member.");
        if (!click(false) || first.Enabled || second.Enabled)
            return Fail("Common bool editing did not disable every target.");
        if (click(true) || first.Enabled || second.Enabled)
            return Fail("A const target did not block the common edit.");

        secondSettings.ReadOnlyProperties.insert("Enabled");
        if (click(false) || first.Enabled || second.Enabled)
            return Fail("A property lock did not block the common edit.");
        secondSettings.ReadOnlyProperties.clear();

        first.Gate = false;
        if (click(false) || first.Enabled || second.Enabled)
            return Fail("A target failing EditCondition accepted the common edit.");
        first.Gate = true;

        static_cast<void>(type.Properties.front().Metadata.Add("ReadOnly", true));
        if (click(false) || first.Enabled || second.Enabled)
            return Fail("ReadOnly metadata did not block the common edit.");
        return true;
    }

    bool CheckCommonValueWrites()
    {
        struct Owner
        {
            bool Enabled = false;
            float Mass = 0.0f;
            int Keep = 0;
        };

        Owner first{ false, 1.0f, 11 }, second{ true, 2.0f, 22 };
        const std::array objects{
            reflection::ObjectView::From(first), reflection::ObjectView::From(second)
        };
        const auto mass = reflection::MakeProperty<&Owner::Mass>("Mass", "float");
        const auto enabled = reflection::MakeProperty<&Owner::Enabled>("Enabled", "bool");

        auto result = Editor::TryWriteCommonInspectorValue(mass, objects, 3.5f);
        if (result.Failed || !result.Changed || first.Mass != 3.5f || second.Mass != 3.5f ||
            first.Enabled || !second.Enabled || first.Keep != 11 || second.Keep != 22)
            return Fail("Common float writing failed or changed another member.");

        result = Editor::TryWriteCommonInspectorValue(mass, objects, 3.5f);
        if (result.Failed || result.Changed)
            return Fail("Writing an unchanged common value reported a change.");

        result = Editor::TryWriteCommonInspectorValue(enabled, objects, true);
        if (result.Failed || !result.Changed || !first.Enabled || !second.Enabled)
            return Fail("Common bool writing failed.");

        const std::array readOnlyObjects{
            reflection::ObjectView::From(first),
            reflection::ObjectView::From(std::as_const(second))
        };
        result = Editor::TryWriteCommonInspectorValue(mass, readOnlyObjects, 6.0f);
        if (!result.Failed || result.Changed || first.Mass != 3.5f || second.Mass != 3.5f)
            return Fail("A const target allowed a partial common write.");

        struct OtherOwner
        {
            float Mass = 7.0f;
        };

        OtherOwner other;
        const std::array mismatchedObjects{
            reflection::ObjectView::From(first), reflection::ObjectView::From(other)
        };
        result = Editor::TryWriteCommonInspectorValue(mass, mismatchedObjects, 6.0f);
        if (!result.Failed || result.Changed || first.Mass != 3.5f || other.Mass != 7.0f)
            return Fail("An owner type mismatch allowed a partial common write.");

        result = Editor::TryWriteCommonInspectorValue(mass, objects, true);
        if (!result.Failed || result.Changed || first.Mass != 3.5f || second.Mass != 3.5f)
            return Fail("A mismatched value type was accepted.");

        const std::array invalidValues{
            std::numeric_limits<float>::quiet_NaN(),
            std::numeric_limits<float>::infinity(),
            -std::numeric_limits<float>::infinity()
        };
        for (const float candidate : invalidValues)
        {
            result = Editor::TryWriteCommonInspectorValue(mass, objects, candidate);
            if (!result.Failed || result.Changed || first.Mass != 3.5f || second.Mass != 3.5f)
                return Fail("A non-finite common float value was accepted.");
        }

        result = Editor::TryWriteCommonInspectorValue(mass, std::span<const reflection::ObjectView>{}, 6.0f);
        if (!result.Failed || result.Changed)
            return Fail("An empty common write was accepted.");

        return true;
    }

    bool CheckCommonFloatDrawers(const reflection::Registry& registry)
    {
        struct Owner
        {
            float Amount = 0.0f;
            bool Gate = true;
            int Keep = 0;
        };

        Owner first{ 1.0f, true, 11 }, second{ 2.0f, true, 22 };
        auto type = reflection::TypeInfo::For<Owner>("CommonFloatOwner");
        auto amount = reflection::MakeProperty<&Owner::Amount>("Amount", "float");
        static_cast<void>(amount.Metadata.Add("Editable", true));
        static_cast<void>(amount.Metadata.Add("RangeMin", 0.0));
        static_cast<void>(amount.Metadata.Add("RangeMax", 10.0));
        static_cast<void>(amount.Metadata.Add("EditCondition", std::string("Gate")));
        type.Properties.push_back(std::move(amount));

        auto gate = reflection::MakeProperty<&Owner::Gate>("Gate", "bool");
        static_cast<void>(gate.Metadata.Add("Visible", false));
        type.Properties.push_back(std::move(gate));

        Editor::ReflectionObjectEditSettings secondSettings;
        auto& io = ImGui::GetIO();
        bool premature = false;

        const auto frame = [&](bool readOnly)
            {
                const std::array objects{
                    reflection::ObjectView::From(first),
                    readOnly ? reflection::ObjectView::From(std::as_const(second)) :
                        reflection::ObjectView::From(second)
                };
                const std::array<const Editor::ReflectionObjectEditSettings*, 2> settings{ nullptr, &secondSettings };

                ImGui::NewFrame();
                ImGui::SetNextWindowPos(ImVec2(0, 0));
                ImGui::SetNextWindowSize(ImVec2(600, 500));
                ImGui::Begin("CommonFloatCheck");
                ImGui::SetCursorScreenPos(ImVec2(20, 40));
                const bool changed = Editor::ReflectionPropertyDrawer::DrawCommonFloatProperties(
                    type, objects, &registry, settings);
                ImGui::Dummy(ImVec2(0, 0));
                ImGui::End();
                ImGui::Render();
                return changed;
            };

        const auto submit = [&](const char* text, bool readOnly = false)
            {
                const float previousFirst = first.Amount;
                const float previousSecond = second.Amount;

                io.AddMousePosEvent(28, 48);
                premature |= frame(readOnly);
                io.AddMouseButtonEvent(0, true);
                premature |= frame(readOnly);
                io.AddMouseButtonEvent(0, false);
                premature |= frame(readOnly);

                io.AddInputCharactersUTF8(text);
                premature |= frame(readOnly);
                premature |= first.Amount != previousFirst || second.Amount != previousSecond;

                io.AddKeyEvent(ImGuiKey_Enter, true);
                const bool changed = frame(readOnly);
                io.AddKeyEvent(ImGuiKey_Enter, false);
                premature |= frame(readOnly);
                return changed;
            };

        if (frame(false) || first.Amount != 1.0f || second.Amount != 2.0f)
            return Fail("Drawing common floats changed data without input.");
        if (!submit("3.5") || first.Amount != 3.5f || second.Amount != 3.5f ||
            first.Keep != 11 || second.Keep != 22)
            return Fail("Common float input failed or changed another member.");
        if (!submit("99") || first.Amount != 10.0f || second.Amount != 10.0f)
            return Fail("The common float maximum was not enforced.");
        if (!submit("-5") || first.Amount != 0.0f || second.Amount != 0.0f)
            return Fail("The common float minimum was not enforced.");
        if (submit("1e99") || submit("1e") || first.Amount != 0.0f || second.Amount != 0.0f)
            return Fail("Invalid common float input was accepted.");
        if (submit("6", true) || first.Amount != 0.0f || second.Amount != 0.0f)
            return Fail("A const target accepted common float input.");

        secondSettings.ReadOnlyProperties.insert("Amount");
        if (submit("6") || first.Amount != 0.0f || second.Amount != 0.0f)
            return Fail("A property lock accepted common float input.");
        secondSettings.ReadOnlyProperties.clear();

        secondSettings.Vectors["Amount"].Locked = true;
        if (submit("6") || first.Amount != 0.0f || second.Amount != 0.0f)
            return Fail("An edit lock accepted common float input.");
        secondSettings.Vectors.clear();

        first.Gate = false;
        if (submit("6") || first.Amount != 0.0f || second.Amount != 0.0f)
            return Fail("A failed EditCondition accepted common float input.");

        if (premature) return Fail("Common float input changed data before Enter or without a new request.");
        return true;
    }

    bool CheckCommonEnumWrites()
    {
        enum class Mode : std::int8_t
        {
            Idle = -1,
            Running = 2
        };

        struct Owner
        {
            Mode Value = Mode::Idle;
            int Keep = 0;
        };

        auto enumeration = reflection::EnumInfo::For<Mode>("CommonEnumMode");
        enumeration.Entries.push_back({ "Idle", reflection::EnumValue{ std::int64_t{ -1 } } });
        enumeration.Entries.push_back({ "Running", reflection::EnumValue{ std::int64_t{ 2 } } });

        const auto property = reflection::MakeProperty<&Owner::Value>("Value", "Mode");
        Owner first{ Mode::Idle, 11 }, second{ Mode::Running, 22 };
        const std::array objects{
            reflection::ObjectView::From(first), reflection::ObjectView::From(second)
        };

        const reflection::EnumValue running{ std::uint64_t{ 2 } };
        auto result = Editor::TryWriteCommonInspectorEnumValue(property, enumeration, objects, running);
        if (result.Failed || !result.Changed || first.Value != Mode::Running || second.Value != Mode::Running ||
            first.Keep != 11 || second.Keep != 22)
            return Fail("Common enum writing failed or changed another member.");

        result = Editor::TryWriteCommonInspectorEnumValue(property, enumeration, objects, running);
        if (result.Failed || result.Changed)
            return Fail("Equivalent signed and unsigned enum values reported a change.");

        const reflection::EnumValue idle{ std::int64_t{ -1 } };
        result = Editor::TryWriteCommonInspectorEnumValue(property, enumeration, objects, idle);
        if (result.Failed || !result.Changed || first.Value != Mode::Idle || second.Value != Mode::Idle)
            return Fail("A negative common enum value was not preserved.");

        const reflection::EnumValue unknown{ std::int64_t{ 3 } };
        result = Editor::TryWriteCommonInspectorEnumValue(property, enumeration, objects, unknown);
        if (!result.Failed || result.Changed || first.Value != Mode::Idle || second.Value != Mode::Idle)
            return Fail("An unregistered enum value was accepted.");

        const std::array readOnlyObjects{
            reflection::ObjectView::From(first),
            reflection::ObjectView::From(std::as_const(second))
        };
        result = Editor::TryWriteCommonInspectorEnumValue(property, enumeration, readOnlyObjects, running);
        if (!result.Failed || result.Changed || first.Value != Mode::Idle || second.Value != Mode::Idle)
            return Fail("A const target allowed a partial enum write.");

        struct OtherOwner
        {
            Mode Value = Mode::Idle;
        };

        OtherOwner other;
        const std::array mismatchedObjects{
            reflection::ObjectView::From(first), reflection::ObjectView::From(other)
        };
        result = Editor::TryWriteCommonInspectorEnumValue(property, enumeration, mismatchedObjects, running);
        if (!result.Failed || result.Changed || first.Value != Mode::Idle || other.Value != Mode::Idle)
            return Fail("An owner type mismatch allowed a partial enum write.");

        // 잘못 등록된 값도 실제 enum 저장 범위를 넘어 쓰지 못해야 합니다.
        const reflection::EnumValue outOfRange{ std::int64_t{ 256 } };
        enumeration.Entries.push_back({ "OutOfRange", outOfRange });
        result = Editor::TryWriteCommonInspectorEnumValue(property, enumeration, objects, outOfRange);
        if (!result.Failed || result.Changed || first.Value != Mode::Idle || second.Value != Mode::Idle)
            return Fail("An enum value outside its underlying range was accepted.");

        enum class WideMode : std::uint64_t
        {
            Low = 0,
            High = (std::numeric_limits<std::uint64_t>::max)()
        };

        struct WideOwner
        {
            WideMode Value = WideMode::Low;
        };

        auto wideEnum = reflection::EnumInfo::For<WideMode>("CommonWideEnum");
        const reflection::EnumValue high{ static_cast<std::uint64_t>(WideMode::High) };
        wideEnum.Entries.push_back({ "Low", reflection::EnumValue{ std::uint64_t{ 0 } } });
        wideEnum.Entries.push_back({ "High", high });

        const auto wideProperty = reflection::MakeProperty<&WideOwner::Value>("Value", "WideMode");
        WideOwner wideFirst, wideSecond{ WideMode::High };
        const std::array wideObjects{
            reflection::ObjectView::From(wideFirst), reflection::ObjectView::From(wideSecond)
        };

        result = Editor::TryWriteCommonInspectorEnumValue(wideProperty, wideEnum, wideObjects, high);
        if (result.Failed || !result.Changed ||
            wideFirst.Value != WideMode::High || wideSecond.Value != WideMode::High)
            return Fail("A large unsigned enum value was corrupted.");

        return true;
    }

    bool CheckEditConditionSyntax()
    {
        const auto& registry = Engine::ReflectionRegistry::Get().GetRegistry();
        const auto* type = registry.FindType<Engine::LightComponent>();
        const auto* emitterType = registry.FindType<Engine::ParticleEmitterComponent>();
        if (!type || !emitterType) return Fail("EDITCONDITION test types are missing.");

        Engine::LightComponent light;
        light.LightType = ELightType::Spot;
        light.Flags = ELightFlags::AffectDiffuse;
        const auto run = [&](std::string_view text)
            {
                return Editor::EditConditionParser(text, *type, reflection::ObjectView::From(light), &registry).Run();
            };

        const std::pair<const char*, bool> cases[] =
        {
            { "IsEnabled", true }, { "!IsEnabled", false }, { "!!IsEnabled", true }, { "IsEnabled == false", false },
            { "LightType == Spot", true }, { "LightType==ELightType::Spot", true }, { "LightType != Spot", false },
            { "LightType == Point || LightType == Spot", true }, { "LightType == Point && IsEnabled", false },
            // '&&'가 '||'보다 먼저 묶인다.
            { "IsEnabled || IsEnabled && !IsEnabled", true }, { "(IsEnabled || IsEnabled) && !IsEnabled", false },
            { "Flags & AffectDiffuse", true }, { "Flags & CastShadows", false }, { "!(Flags & CastShadows)", true },
            { "Flags & AffectDiffuse && LightType == Spot", true }, { "IsEnabled && Flags & CastShadows", false },
            { "Intensity == 1.0", true }, { "Intensity != 1", false }
        };
        for (const auto& [text, expected] : cases)
        {
            const auto result = run(text);
            if (!result.Error.empty() || result.Met != expected)
            {
                std::cerr << "EDITCONDITION(" << text << "): " << result.Error << '\n';
                return Fail("EDITCONDITION evaluation failed.");
            }
        }

        // 해석할 수 없는 조건은 속성을 숨기지 않고 오류를 알린다.
        for (const auto* text : { "Missing", "\"IsEnabled\"", "LightType == Nope", "Flags & Nope", "LightType", "IsEnabled &&",
            "(IsEnabled", "IsEnabled)", "IsEnabled IsEnabled", "Intensity == Spot", "IsEnabled == maybe", "Flags &" })
        {
            const auto result = run(text);
            if (result.Error.empty() || !result.Met)
            {
                std::cerr << "EDITCONDITION(" << text << ")\n";
                return Fail("An invalid EDITCONDITION was accepted or hid its property.");
            }
        }

        Engine::ParticleEmitterComponent emitter;
        const auto hasBurst = [&]()
            {
                return Editor::EditConditionParser("burstCount != 0", *emitterType,
                    reflection::ObjectView::From(emitter), &registry).Run();
            };
        if (hasBurst().Met || !hasBurst().Error.empty()) return Fail("An integer EDITCONDITION did not read zero.");
        emitter.burstCount = 3;
        if (!hasBurst().Met) return Fail("An integer EDITCONDITION did not read a nonzero value.");
        return true;
    }

    bool CheckLightPropertyVisibility()
    {
        const auto& registry = Engine::ReflectionRegistry::Get().GetRegistry();
        const auto* type = registry.FindType<Engine::LightComponent>();
        Engine::LightComponent light;
        const auto shown = [&](const char* name)
            {
                const auto* property = type ? type->FindProperty(name) : nullptr;
                if (!property) return false;
                const auto result = Editor::EvaluateEditCondition(*property, *type, reflection::ObjectView::From(light), &registry);
                return result.Error.empty() && result.Met;
            };

        for (const auto lightType : { ELightType::Point, ELightType::Directional, ELightType::Spot, ELightType::Sky })
        {
            for (const bool castShadows : { false, true })
            {
                light.LightType = lightType;
                light.Flags = castShadows ? ELightFlags::AffectDiffuse | ELightFlags::CastShadows : ELightFlags::AffectDiffuse;
                const bool sky = lightType == ELightType::Sky;
                const bool directional = lightType == ELightType::Directional;
                const bool local = lightType == ELightType::Point || lightType == ELightType::Spot;

                if (shown("GroundColor") != sky || shown("IndirectIntensity") != sky)
                    return Fail("Sky light properties are visible on another light type.");
                if (shown("Range") != local || shown("AttenuationMode") != local || shown("AttenuationCoefficients") != local)
                    return Fail("Attenuation visibility does not match the light type.");
                if (shown("ShadowStrength") != (castShadows && !sky) ||
                    shown("ShadowMaxDistance") != (castShadows && directional) ||
                    shown("RaytracedShadow") != (castShadows && !sky) ||
                    shown("SourceAngle") != (castShadows && directional) ||
                    shown("SourceRadius") != (castShadows && local) ||
                    shown("ShadowBias") != (castShadows && (directional || lightType == ELightType::Spot)))
                    return Fail("Shadow visibility does not match the light type and CastShadows.");
            }
        }

        light.LightType = ELightType::Point;
        light.AttenuationMode = EAttenuationMode::InverseSquare;
        if (shown("AttenuationCoefficients")) return Fail("Unused attenuation coefficients are visible.");
        return true;
    }

    bool CheckRegisteredEditConditions()
    {
        const auto& registry = Engine::ReflectionRegistry::Get();
        const auto check = [&](const reflection::TypeInfo& type, const reflection::ObjectView& object)
            {
                for (const auto& property : type.Properties)
                {
                    const auto result = Editor::EvaluateEditCondition(property, type, object, &registry.GetRegistry());
                    if (result.Error.empty()) continue;
                    std::cerr << type.QualifiedName << '.' << property.Name << ": " << result.Error << '\n';
                    return false;
                }
                return true;
            };

        for (const auto& entry : registry.GetComponentEntries())
        {
            if (!entry.ReflectionType || std::ranges::none_of(entry.ReflectionType->Properties,
                [](const auto& property) { return property.Metadata.Find("EditCondition") != nullptr; })) continue;

            const auto object = entry.Default ? entry.Default() : reflection::ObjectView{};
            if (!object.IsValid()) return Fail("A component with EDITCONDITION has no default object.");
            if (!check(*entry.ReflectionType, object)) return Fail("A component has an invalid EDITCONDITION.");
        }

        Engine::ParticleEmitterData emitter;
        const auto* emitterType = registry.GetRegistry().FindType<Engine::ParticleEmitterData>();
        if (!emitterType || !check(*emitterType, reflection::ObjectView::From(emitter)))
            return Fail("ParticleEmitterData has an invalid EDITCONDITION.");

        const auto* friction = emitterType->FindProperty("friction");
        const auto* subUVCycles = emitterType->FindProperty("subUVCycles");
        if (!friction || !subUVCycles) return Fail("Particle visibility properties are missing.");
        const auto isShown = [&](const reflection::PropertyInfo& property)
            {
                return Editor::EvaluateEditCondition(property, *emitterType,
                    reflection::ObjectView::From(emitter), &registry.GetRegistry()).Met;
            };
        emitter.collisionMode = Engine::EParticleCollisionMode::FloorPlane;
        for (const auto response : { Engine::EParticleCollisionResponse::Bounce, Engine::EParticleCollisionResponse::Slide,
            Engine::EParticleCollisionResponse::Stop, Engine::EParticleCollisionResponse::DieOnContact })
        {
            emitter.collisionResponse = response;
            const bool usesFriction = response == Engine::EParticleCollisionResponse::Bounce ||
                response == Engine::EParticleCollisionResponse::Slide;
            if (isShown(*friction) != usesFriction) return Fail("Particle friction visibility does not match collision response.");
        }
        emitter.collisionMode = Engine::EParticleCollisionMode::None;
        emitter.collisionResponse = Engine::EParticleCollisionResponse::Bounce;
        if (isShown(*friction)) return Fail("Particle friction is visible with collisions disabled.");

        if (isShown(*subUVCycles)) return Fail("SubUV cycles are visible for a single-frame sheet.");
        emitter.subUVColumns = 2;
        if (!isShown(*subUVCycles)) return Fail("SubUV cycles are hidden for a multi-column sheet.");
        emitter.subUVColumns = 1;
        emitter.subUVRows = 2;
        if (!isShown(*subUVCycles)) return Fail("SubUV cycles are hidden for a multi-row sheet.");
        return true;
    }

    bool CheckDrawers()
    {
        const auto& registry = Engine::ReflectionRegistry::Get().GetRegistry();
        const auto* rigid = registry.FindType<Engine::RigidBodyComponent>();
        const auto* collider = registry.FindType<Engine::Collider2DComponent>();
        const auto* joint = registry.FindType<Engine::Joint2DComponent>();
        if (!rigid || rigid->Properties.empty() || !collider || !joint ||
            !registry.FindEnum<Engine::ERigidBodyType>())
            return Fail("Physics component properties or enums are missing.");
        const auto* binding = Engine::ReflectionRegistry::Get().FindComponent(
            std::type_index(typeid(Engine::CameraComponent)));
        if (!binding || binding->Name != "STRUCT_CAMERA" || binding->Category != "CATEGORY_RENDER")
            return Fail("AddComponent bindings do not use generated localization keys.");
        auto& localization = Engine::LocalizationManager::Get();
        const auto engEngine = Engine::PlatformPath::ResolveUri(L"Engine://Data/Localization/English.json").wstring();
        const auto korEngine = Engine::PlatformPath::ResolveUri(L"Engine://Data/Localization/Korean.json").wstring();
        const auto engEditor = Engine::PlatformPath::ResolveUri(L"Editor://Data/Localization/English.json").wstring();
        const auto korEditor = Engine::PlatformPath::ResolveUri(L"Editor://Data/Localization/Korean.json").wstring();
        const auto terrainEditorCsv = Engine::PlatformPath::ResolveUri(L"Plugins://BamTerrain/Editor/Resources/Data/Localization/Editor.TerrainEditor.csv").wstring();
        if (localization.RegisterLocalizationData(engEngine) != EResult::Success ||
            localization.RegisterLocalizationData(korEngine) != EResult::Success ||
            localization.RegisterLocalizationData(engEditor) != EResult::Success ||
            localization.RegisterLocalizationData(korEditor) != EResult::Success ||
            localization.RegisterLocalizationData(terrainEditorCsv) != EResult::Success ||
            localization.LoadData() != EResult::Success)
            return Fail("Generated localization catalogs could not be loaded.");
        for (const auto language : { ELocalizationLanguage::English, ELocalizationLanguage::Korean })
        {
            static_cast<void>(localization.SetCurrentLanguage(language));
            for (const auto* key : { "CATEGORY_CORE", "CATEGORY_RENDER", "CATEGORY_PHYSICS_2D",
                "CATEGORY_PHYSICS_3D", "STRUCT_CAMERA", "STRUCT_COLLIDER", "EditorCommon.General", "ResourcePicker.None",
                "ResourcePicker.Clear", "ResourcePicker.Rejected", "Inspector.InvalidValue", "Inspector.AddValue",
                "CATEGORY_CAMERA_PROJECTION", "STRUCT_ANIMATION_IK", "Engine::ECameraType.Perspective",
                "PROP_CLOUD_TRACING_MAX_DISTANCE", "PROP_TARGET_ARM_LENGTH", "PROP_TERRAIN_FOLIAGE_MODEL",
                "TerrainEditor.FoliageModelHint" })
            {
                const auto text = localization.GetText(std::string(key));
                if (text.empty() || text == key) return Fail("An Inspector label is missing from generated catalogs.");
            }
        }
        const auto* springArmType = registry.FindType<Engine::SpringArmComponent>();
        const auto* armLength = springArmType ? springArmType->FindProperty("TargetArmLength") : nullptr;
        const auto* targetOffset = springArmType ? springArmType->FindProperty("TargetOffset") : nullptr;
        if (!armLength || !targetOffset) return Fail("Spring arm label test properties are missing.");

        auto* context = ImGui::CreateContext();
        auto& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        io.DisplaySize = ImVec2(1600.0f, 1200.0f);
        io.DeltaTime = 1.0f / 60.0f;
        unsigned char* pixels;
        int width, height;
        io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
        Engine::LightComponent light;
        Engine::SpriteRendererComponent sprite;
        Engine::ColliderComponent shape3D;
        Engine::Collider2DComponent shape2D;
        Engine::NameComponent name;
        Engine::TagComponent tags;
        Engine::RigidBodyComponent rigidBody;
        Engine::SpringArmComponent springArm;
        Editor::ReflectionObjectEditSettings settings;
        for (const auto language : { ELocalizationLanguage::English, ELocalizationLanguage::Korean })
        {
            static_cast<void>(localization.SetCurrentLanguage(language));
            if (Editor::LocalizeInspectorText("CATEGORY_RENDER") !=
                (language == ELocalizationLanguage::English ? "Rendering" : "렌더링"))
                return Fail("Inspector localization did not react to a language change.");
            int drawIndex = 0;
            const auto draw = [&](auto& value)
            {
                ImGui::NewFrame();
                ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
                ImGui::SetNextWindowSize(ImVec2(1550.0f, 1150.0f));
                ImGui::Begin("InspectorCheck");
                ImGui::PushID(drawIndex++);
                const auto* type = registry.FindType<std::remove_cvref_t<decltype(value)>>();
                const bool changed = type && Editor::ReflectionPropertyDrawer::DrawObject(
                    *type, reflection::ObjectView::From(value), &registry, &settings);
                ImGui::PopID();
                ImGui::End();
                ImGui::Render();
                return changed;
            };
            if (draw(light) || draw(sprite) || draw(shape3D) || draw(shape2D) || draw(name) ||
                draw(tags) || draw(rigidBody) || draw(std::as_const(sprite)) || draw(springArm))
                return Fail("Drawing controls without input changed component data.");

            const auto expectedLabel = localization.GetText("PROP_TARGET_ARM_LENGTH") + " (m)";
            if (Editor::InspectorPropertyLabel(*armLength) != expectedLabel ||
                Editor::InspectorPropertyLabel(*targetOffset) != localization.GetText("PROP_TARGET_OFFSET"))
                return Fail("Inspector property units were not formatted correctly.");
        }
        if (!CheckAssetPathPickerThumbnail() || !CheckInteractions(registry) || !CheckDragDrop(registry) ||
            !CheckFoliageModelPicker(registry) ||
            !CheckCommonBoolDrawers(registry) || !CheckCommonFloatDrawers(registry))
            return false;
        ImGui::DestroyContext(context);
        return true;
    }
}

int main()
{
    Scope scope;
    Engine::PlatformPath::RegisterVirtualScheme({ L"Editor", Engine::PlatformPath::GetEngineRoot() / L"Editor/Resources", true, true });
    Engine::PlatformPath::RegisterVirtualScheme({ L"Plugins", Engine::PlatformPath::GetEngineRoot() / L"Plugins", true, true });
    if (!Engine::LocalizationManager::Create() || !Engine::ResourceManager::Create() ||
        !Engine::ReflectionRegistry::Create() || !Engine::InputManager::Create() || !Engine::SceneManager::Create())
    {
        Fail("Could not initialize ReflectionInspectorCheck services.");
        return 1;
    }
    if (!CheckPayloads() || !CheckResourceTypes() || !CheckColliderValidation() ||
        !CheckJointArchiveBoundary() || !CheckCommonValueWrites() || !CheckCommonEnumWrites() ||
        !CheckEditConditionSyntax() || !CheckLightPropertyVisibility() || !CheckRegisteredEditConditions() ||
        !CheckDrawers()) return 1;
    std::cout << "Inspector resource, reflection, validation, and draw checks passed.\n";
    return 0;
}
