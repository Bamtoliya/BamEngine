#include <imgui.h>
#include "Engine_Includes.h"
#include "EntityHierarchyView.h"
#include "Scene.h"
#include "WorldComponents.h"
#include "TransformSystem.h"
#include "LocalizationManager.h"
#include "InputManager.h"
#include "EntityClipboard.h"
#include "PrefabModeManager.h"
#include "SelectionManager.h"
#include "TerrainComponent.h"
#include "TerrainUtility.h"
#include "RenderComponents.h"
#include "AudioComponents.h"
#include "UIComponents.h"
#include "IconsFontAwesome7.h"
#include "ColliderComponent.h"
#include <archive/JsonArchive.h>
#include <iostream>
#include <memory>
#include <utility>

namespace Editor
{
    bool EntityClipboard::HasData() { return false; }

    PrefabModeManager::~PrefabModeManager() = default;
    EResult PrefabModeManager::Initialize(void*) { return EResult::Success; }
    void PrefabModeManager::Free() {}
    bool PrefabModeManager::EnterPrefabMode(const std::filesystem::path&) { return false; }
    IMPLEMENT_LAZY_SINGLETON(PrefabModeManager)
}

namespace
{
    using Result = Engine::EntityReparentResult;
    struct SceneRelease { void operator()(Engine::Scene* value) const { if (value) value->Release(); } };
    using ScenePtr = std::unique_ptr<Engine::Scene, SceneRelease>;
    bool Fail(const char* message) { std::cerr << message << '\n'; return false; }
    Engine::Entity Add(Engine::Scene& scene, glm::vec3 position = {}, const wchar_t* name = L"Entity")
    {
        auto entity = scene.CreateEntity();
        const auto handle = entity.GetEntityHandle();
        auto& world = scene.GetRegistry();
        world.emplace<Engine::NameComponent>(handle, name);
        world.emplace<Engine::TransformComponent>(handle).position = position;
        world.emplace<Engine::WorldTransformComponent>(handle);
        world.emplace<Engine::HierarchyComponent>(handle);
        return entity;
    }
    bool Near(const glm::mat4& a, const glm::mat4& b)
    {
        for (int c = 0; c < 4; ++c)
            for (int r = 0; r < 4; ++r)
                if (!std::isfinite(a[c][r]) || !std::isfinite(b[c][r]) ||
                    std::abs(a[c][r] - b[c][r]) > 0.001f) return false;
        return true;
    }
    bool CheckFoliageSelection()
    {
        ScenePtr scene(Engine::Scene::Create());
        scene->SetActive(true);
        auto entity = Add(*scene);
        auto& world = scene->GetRegistry();
        const auto handle = entity.GetEntityHandle();
        world.emplace<Engine::FlagComponent>(handle);
        auto& terrain = world.emplace<Engine::TerrainComponent>(handle);
        terrain.FoliageLayers.resize(1);
        terrain.FoliageInstances.resize(2);
        terrain.FoliageGeneration = 11u;
        terrain.IsFoliageDirty = false;
        terrain.FoliageConfigHash = Engine::TerrainUtility::ComputeFoliageConfigHash(terrain);

        Editor::SelectionManager selection;
        selection.SetSelectedEntity(entity);
        if (!selection.SelectFoliage(entity, 0u, 11u, false) || !selection.GetSelectedEntities().empty() ||
            !selection.SelectFoliage(entity, 1u, 11u, true) || !selection.SelectFoliage(entity, 0u, 11u, true) ||
            selection.GetSelectedFoliage().size() != 2u)
            return Fail("Foliage selection must replace entities and add distinct instances without toggling.");
        if (selection.SelectFoliage(entity, 2u, 11u, false) || selection.SelectFoliage(entity, 0u, 12u, false) ||
            selection.GetSelectedFoliage().size() != 2u)
            return Fail("Invalid or stale Foliage picks must not change the existing selection.");
        selection.SetPrimarySelectionLock(true);
        if (selection.SelectFoliage(entity, 0u, 11u, false) || selection.GetSelectedFoliage().size() != 2u)
            return Fail("Selection lock must block Foliage changes.");
        selection.SetPrimarySelectionLock(false);
        terrain.IsFoliageDirty = true;
        if (!selection.GetSelectedFoliage().empty())
            return Fail("Dirty Foliage must invalidate temporary selection.");
        terrain.IsFoliageDirty = false;
        if (!selection.SelectFoliage(entity, 0u, 11u, false)) return Fail("Foliage reselection failed.");
        ++terrain.FoliageGeneration;
        if (!selection.GetSelectedFoliage().empty())
            return Fail("Regenerated Foliage must invalidate the previous generation.");
        if (!selection.SelectFoliage(entity, 0u, 12u, false)) return Fail("New Foliage generation was not selectable.");
        terrain.FoliageLayers[0].Density += 1.0f;
        if (!selection.GetSelectedFoliage().empty())
            return Fail("Changed Foliage configuration must invalidate selection before regeneration.");
        terrain.FoliageConfigHash = Engine::TerrainUtility::ComputeFoliageConfigHash(terrain);
        if (!selection.SelectFoliage(entity, 0u, 12u, false)) return Fail("Valid Foliage configuration was not selectable.");
        selection.SetSelectedEntity(entity);
        if (!selection.GetSelectedFoliage().empty() || selection.GetPrimarySelectedEntity() != entity)
            return Fail("Entity selection must clear temporary Foliage selection.");
        if (!selection.SelectFoliage(entity, 0u, 12u, false)) return Fail("Foliage reselection failed.");
        world.get<Engine::FlagComponent>(handle).SetVisible(false);
        if (!selection.GetSelectedFoliage().empty())
            return Fail("Hiding terrain must invalidate its Foliage selection.");
        world.get<Engine::FlagComponent>(handle).SetVisible(true);
        if (!selection.SelectFoliage(entity, 0u, 12u, false)) return Fail("Visible Foliage reselection failed.");
        world.remove<Engine::TerrainComponent>(handle);
        if (!selection.GetSelectedFoliage().empty())
            return Fail("Removing terrain must invalidate its Foliage selection.");
        return true;
    }
    bool CheckNameCache()
    {
        auto& localization = Engine::LocalizationManager::Get();
        struct RestoreLanguage
        {
            Engine::LocalizationManager& Manager;
            ELocalizationLanguage Language;
            ~RestoreLanguage() { Manager.SetCurrentLanguage(Language); }
        } restore{ localization, localization.GetCurrentLanguage() };

        localization.AddText(ELocalizationLanguage::English, "Hierarchy.EntityFallback", "Entity {}");
        localization.AddText(ELocalizationLanguage::Korean, "Hierarchy.EntityFallback", "엔티티 {}");
        localization.SetCurrentLanguage(ELocalizationLanguage::English);

        ScenePtr scene(Engine::Scene::Create());
        auto entity = Add(*scene, {}, L"첫 이름");
        const auto handle = entity.GetEntityHandle();
        auto& world = scene->GetRegistry();

        if (Editor::GetEntityHierarchyName(*scene, handle) != "첫 이름")
            return Fail("Unicode hierarchy name was not converted.");

        world.get<Engine::NameComponent>(handle).name = L"Renamed";
        if (Editor::GetEntityHierarchyName(*scene, handle) != "Renamed")
            return Fail("Direct name editing did not invalidate the cache.");

        world.get<Engine::NameComponent>(handle).name.clear();
        const auto suffix = " " + std::to_string(world.get<Engine::IDComponent>(handle).id);
        if (Editor::GetEntityHierarchyName(*scene, handle) != "Entity" + suffix)
            return Fail("An empty name did not use the localized fallback.");

        world.remove<Engine::NameComponent>(handle);
        localization.SetCurrentLanguage(ELocalizationLanguage::Korean);
        if (Editor::GetEntityHierarchyName(*scene, handle) != "엔티티" + suffix)
            return Fail("Language switching left a stale fallback.");

        localization.AddText(ELocalizationLanguage::Korean, "Hierarchy.EntityFallback", "개체 {}");
        if (Editor::GetEntityHierarchyName(*scene, handle) != "개체" + suffix)
            return Fail("Updating translation data left a stale fallback.");

        ScenePtr other(Engine::Scene::Create());
        const auto otherHandle = Add(*other, {}, L"Other scene").GetEntityHandle();
        if (Editor::GetEntityHierarchyName(*other, otherHandle) != "Other scene" ||
            Editor::GetEntityHierarchyName(*scene, handle) != "개체" + suffix)
            return Fail("Hierarchy name caches leaked between scenes.");

        return true;
    }
    bool CheckMoves()
    {
        ScenePtr scene(Engine::Scene::Create());
        auto parent = Add(*scene, { 10.0f, 2.0f, 0.0f });
        auto other = Add(*scene, { -4.0f, 0.0f, 0.0f });
        auto child = Add(*scene, { 3.0f, 0.0f, 0.0f });
        auto grandchild = Add(*scene, { 5.0f, 0.0f, 0.0f });
        auto& world = scene->GetRegistry();
        const auto p = parent.GetEntityHandle(), c = child.GetEntityHandle(), g = grandchild.GetEntityHandle();
        if (scene->ReparentEntity(grandchild, child) != Result::Success) return Fail("Initial parenting failed.");
        Engine::TransformSystem::UpdateHierarchy(world);
        const auto original = world.get<Engine::WorldTransformComponent>(c).worldMatrix;
        const auto descendant = world.get<Engine::WorldTransformComponent>(g).worldMatrix;
        if (scene->ReparentEntity(child, parent) != Result::Success ||
            world.get<Engine::HierarchyComponent>(c).parent != p ||
            world.get<Engine::HierarchyComponent>(p).children != std::vector{ c } ||
            !Near(original, world.get<Engine::WorldTransformComponent>(c).worldMatrix) ||
            !Near(descendant, world.get<Engine::WorldTransformComponent>(g).worldMatrix))
            return Fail("Parenting changed world pose or lost reciprocal links.");
        if (scene->ReparentEntity(parent, grandchild) != Result::Cycle ||
            scene->ReparentEntity(child, child) != Result::Cycle ||
            world.get<Engine::HierarchyComponent>(p).parent != entt::null)
            return Fail("A self or descendant cycle was accepted.");
        if (scene->ReparentEntity(child, parent) != Result::Unchanged ||
            world.get<Engine::HierarchyComponent>(p).children.size() != 1)
            return Fail("Repeated parenting duplicated a child.");
        if (scene->ReparentEntity(child, other) != Result::Success ||
            !world.get<Engine::HierarchyComponent>(p).children.empty() ||
            !Near(original, world.get<Engine::WorldTransformComponent>(c).worldMatrix))
            return Fail("Moving between parents failed.");
        archive::JsonArchive writer;
        Engine::Scene* loaded = nullptr;
        if (!scene->WriteArchive(writer) || !Engine::Scene::CreateFromArchive(writer, loaded))
            return Fail("Edited hierarchy did not archive and restore.");
        ScenePtr restored(loaded);
        const auto childId = world.get<Engine::IDComponent>(c).id;
        const auto parentId = world.get<Engine::IDComponent>(other.GetEntityHandle()).id;
        const auto restoredChild = restored->FindEntityById(childId).GetEntityHandle();
        if (restored->GetRegistry().get<Engine::HierarchyComponent>(restoredChild).parent !=
            restored->FindEntityById(parentId).GetEntityHandle()) return Fail("Restored parent differs.");
        if (scene->ReparentEntity(child) != Result::Success ||
            world.get<Engine::HierarchyComponent>(c).parent != entt::null ||
            !Near(original, world.get<Engine::WorldTransformComponent>(c).worldMatrix))
            return Fail("Moving to root changed the world pose.");
        ScenePtr second(Engine::Scene::Create());
        auto foreign = Add(*second);
        if (scene->ReparentEntity(child, foreign) != Result::InvalidEntity)
            return Fail("Cross-scene parenting accepted an aliased handle.");
        world.get<Engine::TransformComponent>(p).scale = glm::vec3(0.0f);
        const auto local = world.get<Engine::TransformComponent>(c).GetLocalMatrix();
        if (scene->ReparentEntity(child, parent) != Result::InvalidTransform ||
            !Near(local, world.get<Engine::TransformComponent>(c).GetLocalMatrix()) ||
            world.get<Engine::HierarchyComponent>(c).parent != entt::null)
            return Fail("A singular parent changed the original.");
        world.get<Engine::TransformComponent>(p).scale = { 2.0f, 1.0f, 1.0f };
        if (!world.get<Engine::TransformComponent>(c).SetEulerRotation({ 0.0f, 0.0f, 45.0f })) return false;
        if (scene->ReparentEntity(child, parent) != Result::InvalidTransform)
            return Fail("An unrepresentable shear was silently approximated.");
        world.get<Engine::TransformComponent>(p).scale = { -2.0f, 2.0f, 2.0f };
        if (scene->ReparentEntity(child, parent) != Result::Success)
            return Fail("A representable mirrored parent was rejected.");
        return true;
    }
    bool CheckGroupMoves()
    {
        ScenePtr scene(Engine::Scene::Create());
        auto oldParent = Add(*scene, { 2.0f, 3.0f, 0.0f });
        auto target = Add(*scene, { -4.0f, 8.0f, 0.0f });
        auto first = Add(*scene, { 5.0f, 1.0f, 0.0f });
        auto second = Add(*scene, { -2.0f, 1.0f, 0.0f });
        auto nested = Add(*scene, { 3.0f, -2.0f, 0.0f });
        auto invalid = Add(*scene);
        if (scene->ReparentEntity(first, oldParent) != Result::Success ||
            scene->ReparentEntity(nested, first) != Result::Success)
            return Fail("Could not prepare the grouped hierarchy.");

        auto& world = scene->GetRegistry();
        const auto p = oldParent.GetEntityHandle(), t = target.GetEntityHandle();
        const auto a = first.GetEntityHandle(), b = second.GetEntityHandle(), c = nested.GetEntityHandle();
        const auto firstWorld = world.get<Engine::WorldTransformComponent>(a).worldMatrix;
        const auto secondWorld = world.get<Engine::WorldTransformComponent>(b).worldMatrix;
        const auto nestedWorld = world.get<Engine::WorldTransformComponent>(c).worldMatrix;
        const auto parentOf = [&](entt::entity entity) { return world.get<Engine::HierarchyComponent>(entity).parent; };
        const auto childrenOf = [&](entt::entity entity) -> const auto& { return world.get<Engine::HierarchyComponent>(entity).children; };
        world.remove<Engine::WorldTransformComponent>(invalid.GetEntityHandle());
        Engine::Entity invalidGroup[] = { first, invalid };
        Engine::Entity group[] = { first, nested, second, first };
        if (scene->ReparentEntities(invalidGroup, target) != Result::InvalidTransform ||
            scene->ReparentEntities(group, nested) != Result::Cycle ||
            parentOf(a) != p || !childrenOf(t).empty() || childrenOf(p) != std::vector{ a } ||
            !Near(firstWorld, world.get<Engine::WorldTransformComponent>(a).worldMatrix))
            return Fail("A rejected group partially changed the original hierarchy.");

        if (scene->ReparentEntities(group, target) != Result::Success ||
            parentOf(a) != t || parentOf(b) != t || parentOf(c) != a ||
            !childrenOf(p).empty() || childrenOf(t) != std::vector{ a, b } ||
            !Near(firstWorld, world.get<Engine::WorldTransformComponent>(a).worldMatrix) ||
            !Near(secondWorld, world.get<Engine::WorldTransformComponent>(b).worldMatrix) ||
            !Near(nestedWorld, world.get<Engine::WorldTransformComponent>(c).worldMatrix))
            return Fail("Group reparenting changed world poses or flattened selected descendants.");

        if (scene->ReparentEntities(group, target) != Result::Unchanged ||
            scene->ReparentEntities(group) != Result::Success ||
            parentOf(a) != entt::null || parentOf(b) != entt::null || parentOf(c) != a ||
            !childrenOf(t).empty())
            return Fail("Group root drop did not detach only the selected roots.");
        return true;
    }

    bool CheckInvalidAndDepth()
    {
        ScenePtr scene(Engine::Scene::Create());
        auto first = Add(*scene);
        auto second = Add(*scene);
        auto& world = scene->GetRegistry();
        auto& relation = world.get<Engine::HierarchyComponent>(first.GetEntityHandle());
        relation.parent = second.GetEntityHandle();
        if (scene->ReparentEntity(first) != Result::InvalidHierarchy)
            return Fail("Inconsistent links were silently repaired by a move.");
        relation.parent = entt::null;
        const auto firstHandle = first.GetEntityHandle(), secondHandle = second.GetEntityHandle();
        auto& secondRelation = world.get<Engine::HierarchyComponent>(secondHandle);

        relation.parent = secondHandle;
        relation.children = { secondHandle };
        secondRelation.parent = firstHandle;
        secondRelation.children = { firstHandle };

        if (scene->ReparentEntity(first) != Result::InvalidHierarchy)
            return Fail("A reciprocal hierarchy cycle was accepted.");

        relation.parent = entt::null;
        relation.children.clear();
        secondRelation.parent = entt::null;
        secondRelation.children.clear();
        auto parent = first;
        for (int i = 1; i < 256; ++i)
        {
            auto child = Add(*scene);
            world.get<Engine::HierarchyComponent>(child.GetEntityHandle()).parent = parent.GetEntityHandle();
            world.get<Engine::HierarchyComponent>(parent.GetEntityHandle()).children.push_back(
                child.GetEntityHandle());
            parent = child;
        }
        if (scene->ReparentEntity(second, parent) != Result::DepthLimit)
            return Fail("A move deeper than the scene archive limit was accepted.");
        return true;
    }
    bool CheckSiblingOrder()
    {
        using OrderResult = Engine::SiblingReorderResult;
        ScenePtr scene(Engine::Scene::Create());
        auto parent = Add(*scene);
        auto first = Add(*scene, { 2.0f, 3.0f, 4.0f });
        auto middle = Add(*scene);
        auto last = Add(*scene);
        auto descendant = Add(*scene);
        const auto p = parent.GetEntityHandle(), a = first.GetEntityHandle(), b = middle.GetEntityHandle();
        const auto c = last.GetEntityHandle(), d = descendant.GetEntityHandle();
        if (scene->ReparentEntity(first, parent) != Result::Success ||
            scene->ReparentEntity(middle, parent) != Result::Success ||
            scene->ReparentEntity(last, parent) != Result::Success ||
            scene->ReparentEntity(descendant, first) != Result::Success)
            return Fail("Could not prepare the sibling hierarchy.");

        auto& world = scene->GetRegistry();
        const auto& siblings = world.get<Engine::HierarchyComponent>(p).children;
        const auto originalWorld = world.get<Engine::WorldTransformComponent>(a).worldMatrix;
        const entt::entity selected[] = { c, a };
        if (scene->ReorderSiblings(selected, b, true) != OrderResult::Success ||
            siblings != std::vector{ b, a, c } || world.get<Engine::HierarchyComponent>(d).parent != a ||
            !Near(world.get<Engine::WorldTransformComponent>(a).worldMatrix, originalWorld))
            return Fail("Sibling reorder lost the original order, subtree or transform.");
        if (Editor::GetEntityHierarchyTree(*scene).Children.at(p) != siblings)
            return Fail("The hierarchy view did not show the new order.");
        if (scene->ReorderSiblings(selected, b, true) != OrderResult::Unchanged ||
            scene->ReorderSiblings(selected, a, false) != OrderResult::Unchanged)
            return Fail("A no-op reorder was reported as an edit.");

        const entt::entity mixed[] = { c, d };
        if (scene->ReorderSiblings(mixed, b, false) != OrderResult::Invalid ||
            scene->ReorderSiblings(selected, p, false) != OrderResult::Invalid ||
            siblings != std::vector{ b, a, c })
            return Fail("An invalid reorder modified the sibling order.");
        if (scene->ReorderSiblings(selected, b, false) != OrderResult::Success ||
            siblings != std::vector{ a, c, b })
            return Fail("Insertion before a sibling did not preserve the selected order.");
        return true;
    }
    bool CheckTreeInput()
    {
        ImGui::CreateContext();
        struct UiScope { ~UiScope() { ImGui::DestroyContext(); } } uiScope;
        auto& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        io.DisplaySize = ImVec2(800.0f, 600.0f);
        io.DeltaTime = 1.0f / 60.0f;
        unsigned char* pixels;
        int width, height;
        io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
        ScenePtr scene(Engine::Scene::Create());
        auto first = Add(*scene);
        auto second = Add(*scene);
        const auto a = first.GetEntityHandle(), b = second.GetEntityHandle();
        Editor::EntityHierarchyView view;
        float rowHeight = 0.0f, textHeight = 0.0f, renderedHeight = 0.0f, frameHeight = 0.0f;
        const auto frame = [&](Engine::Scene& drawn, entt::entity reveal = entt::null,
            std::span<const entt::entity> selected = {})
        {
            ImGui::NewFrame();
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
            ImGui::SetNextWindowSize(ImVec2(700.0f, 500.0f));
            ImGui::Begin("HierarchyInputCheck");
            ImGui::SetCursorScreenPos(ImVec2(20.0f, 40.0f));
            rowHeight = ImGui::GetTextLineHeightWithSpacing();
            textHeight = ImGui::GetTextLineHeight();
            frameHeight = ImGui::GetFrameHeight();
            const auto result = view.Draw(drawn, selected, reveal, false, {}, !selected.empty());
            renderedHeight = ImGui::GetCursorScreenPos().y - 40.0f;
            ImGui::End();
            ImGui::Render();
            return result;
        };
        frame(*scene);
        io.AddMousePosEvent(75.0f, 40.0f + textHeight * 0.5f);
        frame(*scene);
        io.AddMouseButtonEvent(0, true);
        if (frame(*scene).Clicked != a) return Fail("Tree click did not select the named row.");
        io.AddMousePosEvent(75.0f, 40.0f + rowHeight + textHeight * 0.5f);
        frame(*scene);
        frame(*scene);
        io.AddMouseButtonEvent(0, false);
        const auto dropped = frame(*scene);
        if (!dropped.Move || dropped.Move->Children != std::vector{ a } || dropped.Move->Anchor != a || dropped.Move->Target != b ||
            scene->ReparentEntity(first, second) != Result::Success)
            return Fail("Native ImGui entity drag/drop did not produce the correct move.");
        frame(*scene, a);
        const float expanded = renderedHeight;
        io.AddMousePosEvent(25.0f, 40.0f + textHeight * 0.5f);
        frame(*scene);
        io.AddMouseButtonEvent(0, true);
        const auto arrow = frame(*scene);
        io.AddMouseButtonEvent(0, false);
        frame(*scene);
        frame(*scene);
        if (arrow.Clicked != entt::null || renderedHeight >= expanded)
            return Fail("Arrow toggling selected an entity or failed to keep the branch collapsed.");
        frame(*scene, a);
        if (renderedHeight < expanded) return Fail("Revealing a selection did not expand its ancestors.");
        io.AddMousePosEvent(75.0f, 40.0f + rowHeight + textHeight * 0.5f);
        frame(*scene);
        io.AddMouseButtonEvent(0, true);
        frame(*scene);
        io.AddMousePosEvent(75.0f, 40.0f + 2.0f * rowHeight + textHeight * 0.5f);
        frame(*scene);
        frame(*scene);
        io.AddMouseButtonEvent(0, false);
        const auto rootDrop = frame(*scene);
        if (!rootDrop.Move || rootDrop.Move->Children != std::vector{ a } || rootDrop.Move->Target != entt::null ||
            scene->ReparentEntity(first) != Result::Success)
            return Fail("The root drop area failed to detach the dragged entity.");
        frame(*scene);
        view.ResetDrag();

        ScenePtr source(Engine::Scene::Create());
        const auto from = Add(*source).GetEntityHandle();
        Add(*source);
        ScenePtr destination(Engine::Scene::Create());
        Add(*destination);
        Add(*destination);
        frame(*source);
        io.AddMousePosEvent(75.0f, 40.0f + textHeight * 0.5f);
        frame(*source);
        io.AddMouseButtonEvent(0, true);
        frame(*source);
        io.AddMousePosEvent(75.0f, 40.0f + rowHeight + textHeight * 0.5f);
        frame(*source);
        frame(*source);
        auto* heldSource = source.release();
        if (heldSource->Release() != 1) return Fail("A drag did not retain its source scene.");
        frame(*destination);
        frame(*destination);
        io.AddMouseButtonEvent(0, false);
        const auto foreign = frame(*destination);
        if (!foreign.RejectedDrop || foreign.Move ||
            heldSource->GetRegistry().get<Engine::HierarchyComponent>(from).parent != entt::null)
            return Fail("A cross-scene drop was accepted or modified its source.");
        view.ResetDrag();

        ScenePtr group(Engine::Scene::Create());
        Add(*group);
        Add(*group);
        Add(*group);
        const auto roots = Editor::GetEntityHierarchyTree(*group).Roots;
        if (roots.size() != 3) return Fail("Could not prepare three drag rows.");
        const entt::entity selected[] = { roots[0], roots[1] };
        const entt::entity changedSelection[] = { roots[0] };
        const auto startGroupDrag = [&]()
        {
            frame(*group, entt::null, selected);
            io.AddMousePosEvent(75.0f, 40.0f + textHeight * 0.5f);
            frame(*group, entt::null, selected);
            io.AddMouseButtonEvent(0, true);
            frame(*group, entt::null, selected);
            io.AddMousePosEvent(75.0f, 40.0f + 2.0f * rowHeight + textHeight * 0.5f);
            frame(*group, entt::null, selected);
        };

        startGroupDrag();
        frame(*group, entt::null, changedSelection);
        io.AddMouseButtonEvent(0, false);
        const auto grouped = frame(*group, entt::null, changedSelection);
        if (!grouped.Move || grouped.Move->Children != std::vector{ roots[0], roots[1] } ||
            grouped.Move->Anchor != roots[0] || grouped.Move->Target != roots[2])
            return Fail("Selected entities were not frozen together at drag start.");

        frame(*group, entt::null, selected);
        view.ResetDrag();
        startGroupDrag();
        auto& changedId = group->GetRegistry().get<Engine::IDComponent>(roots[1]).id;
        const auto oldId = changedId;
        changedId ^= 1ull << 63;
        frame(*group, entt::null, selected);
        io.AddMouseButtonEvent(0, false);
        const auto staleMember = frame(*group, entt::null, selected);
        changedId = oldId;
        if (!staleMember.RejectedDrop || staleMember.Move)
            return Fail("A group with a stale member was accepted.");

        ScenePtr siblings(Engine::Scene::Create());
        auto parent = Add(*siblings);
        auto firstChild = Add(*siblings);
        auto secondChild = Add(*siblings);
        auto target = Add(*siblings);
        if (siblings->ReparentEntity(firstChild, parent) != Result::Success ||
            siblings->ReparentEntity(secondChild, parent) != Result::Success ||
            siblings->ReparentEntity(target, parent) != Result::Success)
            return Fail("Could not prepare the sibling drag rows.");
        const auto firstHandle = firstChild.GetEntityHandle();
        const auto targetHandle = target.GetEntityHandle();
        const std::vector siblingSelection{ firstHandle, secondChild.GetEntityHandle() };
        const auto dropOnTarget = [&](float rowFraction)
        {
            frame(*siblings, firstHandle, siblingSelection);
            io.AddMousePosEvent(90.0f, 40.0f + frameHeight * 1.5f);
            frame(*siblings, entt::null, siblingSelection);
            io.AddMouseButtonEvent(0, true);
            frame(*siblings, entt::null, siblingSelection);
            io.AddMousePosEvent(90.0f, 40.0f + frameHeight * (3.0f + rowFraction));
            frame(*siblings, entt::null, siblingSelection);
            frame(*siblings, entt::null, siblingSelection);
            io.AddMouseButtonEvent(0, false);
            return frame(*siblings, entt::null, siblingSelection);
        };
        using Position = Editor::EntityDropPosition;
        const std::pair<float, Position> dropZones[] = {
            { 0.1f, Position::Before }, { 0.5f, Position::Into }, { 0.9f, Position::After }
        };
        for (const auto& [fraction, position] : dropZones)
        {
            const auto action = dropOnTarget(fraction);
            if (action.RejectedDrop || !action.Move || action.Move->Position != position ||
                action.Move->Target != targetHandle || action.Move->Children != siblingSelection)
                return Fail("Sibling drag did not distinguish insertion edges and the parent drop.");
        }
        return true;
    }

    bool CheckRepresentativeIcons()
    {
        ScenePtr scene(Engine::Scene::Create());
        auto& world = scene->GetRegistry();
        const auto icon = [&](entt::entity entity, bool children = false)
        { return Editor::GetEntityHierarchyIcon(*scene, entity, children); };
        const auto model = Add(*scene).GetEntityHandle();
        const auto mesh = Add(*scene).GetEntityHandle();
        const auto linked = Add(*scene).GetEntityHandle();
        const auto audio = Add(*scene).GetEntityHandle();
        const auto ui = Add(*scene).GetEntityHandle();
        const auto empty = Add(*scene).GetEntityHandle();
        world.emplace<Engine::ModelRendererComponent>(model);
        world.emplace<Engine::StaticMeshRendererComponent>(mesh);
        world.emplace<Engine::ColliderComponent>(mesh);
        world.emplace<Engine::ModelInstanceComponent>(linked);
        world.emplace<Engine::AudioSourceComponent>(audio);
        world.emplace<Engine::RectTransformComponent>(ui);
        world.emplace<Engine::UIButtonComponent>(ui);
        if (icon(model) != ICON_FA_CUBES_STACKED || icon(linked, true) != ICON_FA_CUBES_STACKED ||
            icon(mesh) != ICON_FA_CUBE || icon(audio) != ICON_FA_VOLUME_HIGH ||
            icon(ui) != ICON_FA_SQUARE_CHECK || icon(empty) != ICON_FA_CIRCLE ||
            icon(empty, true) != ICON_FA_FOLDER)
            return Fail("Representative hierarchy icon or role priority is incorrect.");
        world.emplace<Engine::PrefabInstanceComponent>(model);
        return icon(model) == ICON_FA_CUBES || Fail("Prefab root icon should retain priority.");
    }

    bool CheckTree()
    {
        ScenePtr scene(Engine::Scene::Create());
        auto parent = Add(*scene);
        auto first = Add(*scene);
        auto second = Add(*scene);
        auto& world = scene->GetRegistry();
        const auto p = parent.GetEntityHandle(), a = first.GetEntityHandle(), b = second.GetEntityHandle();

        world.remove<Engine::NameComponent>(a);
        world.get<Engine::HierarchyComponent>(p).children = { b, a };
        world.get<Engine::HierarchyComponent>(a).parent = p;
        world.get<Engine::HierarchyComponent>(b).parent = p;
        const auto raw = world.create();
        world.emplace<Engine::NameComponent>(raw, L"Unwrapped");

        auto tree = Editor::GetEntityHierarchyTree(*scene);
        tree = Editor::GetEntityHierarchyTree(*scene);
        if (tree.Roots != std::vector{ p } || tree.Children.at(p) != std::vector{ b, a } ||
            tree.Parents.contains(raw) || !tree.Parents.contains(a))
            return Fail("Tree lost child order, nameless entities, or scene ownership.");

        // 순서 변경 검사는 정상 계층에서 수행합니다.
        world.get<Engine::HierarchyComponent>(p).children = { a, b };
        tree = Editor::GetEntityHierarchyTree(*scene);
        if (tree.Children.at(p) != std::vector{ a, b })
            return Fail("Cached tree ignored child order changes.");

        // 순환 계층을 만든 뒤 표시용 트리를 확정합니다.
        world.get<Engine::HierarchyComponent>(p).parent = b;
        world.get<Engine::HierarchyComponent>(b).children = { p };
        tree = Editor::GetEntityHierarchyTree(*scene);

        std::unordered_set<entt::entity> visited;
        const auto visit = [&](auto&& self, entt::entity entity) -> bool
            {
                if (!visited.insert(entity).second) return false;
                for (const auto child : tree.Children.at(entity))
                    if (!self(self, child)) return false;
                return true;
            };

        for (const auto root : tree.Roots)
            if (!visit(visit, root)) return Fail("View contains a cycle.");

        if (visited.size() != 3 || tree.Invalid.empty() || world.get<Engine::HierarchyComponent>(p).parent != b)
            return Fail("Invalid relations hid entities or mutated the source.");

        return true;
    }
}

int main()
{
    if (!Engine::LocalizationManager::Create() || !Engine::ReflectionRegistry::Create() ||
        !Engine::InputManager::Create()) return 1;
    const bool passed = CheckMoves() && CheckGroupMoves() && CheckInvalidAndDepth() && CheckSiblingOrder() && CheckTree() &&
        CheckNameCache() && CheckTreeInput() && CheckFoliageSelection() && CheckRepresentativeIcons();
    Engine::ReflectionRegistry::Destroy();
    Engine::LocalizationManager::Destroy();
    Engine::InputManager::Destroy();
    return passed ? 0 : 1;
}
