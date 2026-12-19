#pragma once

#include "Editor_Includes.h"
#include "CommandHistory.h"
#include <entt/entity/entity.hpp>
#include <cstddef>
#include <string>
#include <string_view>

namespace Engine { class Scene; }

namespace Editor
{
    // Stores only a single reflected property delta instead of cloning the full scene or entity.
    class PropertyDiffCommand final : public EditorCommand
    {
    public:
        PropertyDiffCommand(Engine::Scene& scene, uint64 entityId, entt::id_type componentTypeId,
            std::string propertyPath, std::string beforeJson, std::string afterJson, std::string label);
        ~PropertyDiffCommand() override;

        PropertyDiffCommand(const PropertyDiffCommand& other);
        PropertyDiffCommand& operator=(const PropertyDiffCommand& other);
        PropertyDiffCommand(PropertyDiffCommand&& other) noexcept;
        PropertyDiffCommand& operator=(PropertyDiffCommand&& other) noexcept;

        bool Execute() override;
        bool Undo() override;

        bool CanMergeWith(Engine::Scene* scene, uint64 entityId, entt::id_type componentTypeId,
            std::string_view propertyPath, std::string_view label) const;
        void MergeAfter(std::string afterJson);
        void RebindScene(Engine::Scene* nextScene);

        Engine::Scene* Scene() const { return m_Scene; }
        uint64 EntityId() const { return m_EntityId; }
        entt::id_type ComponentTypeId() const { return m_ComponentTypeId; }
        const std::string& PropertyPath() const { return m_PropertyPath; }
        const std::string& BeforeJson() const { return m_BeforeJson; }
        const std::string& AfterJson() const { return m_AfterJson; }
        std::size_t EstimateMemoryBytes() const;

        static bool CapturePropertyJson(const Engine::Scene& scene, entt::entity entity,
            entt::id_type componentTypeId, std::string_view propertyPath, std::string& outJson);
        static bool ApplyPropertyJson(Engine::Scene& scene, uint64 entityId,
            entt::id_type componentTypeId, std::string_view propertyPath, std::string_view valueJson);

    private:
        Engine::Scene* m_Scene = nullptr;
        uint64 m_EntityId = 0;
        entt::id_type m_ComponentTypeId = 0;
        std::string m_PropertyPath;
        std::string m_BeforeJson;
        std::string m_AfterJson;
    };
}
