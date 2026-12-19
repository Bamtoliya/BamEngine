#pragma once

#include "Editor_Includes.h"
#include <entt/entity/entity.hpp>
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Engine { class Scene; }

namespace Editor
{
    class SceneEditHistory;

    struct PrefabPropertyOverride
    {
        entt::id_type ComponentTypeId = 0;
        std::string ComponentName;
        std::string PropertyPath;
        std::string BaselineJson;
        std::string LiveJson;
    };

    // Compares live prefab instance properties against the source .bamprefab.json file,
    // caching the parsed baseline document keyed by (resolved path, last_write_time).
    class PrefabOverrideDiffCache final
    {
    public:
        bool CollectEntityOverrides(const Engine::Scene& scene, entt::entity instanceEntity,
            const std::wstring& prefabAssetPath, std::vector<PrefabPropertyOverride>& outOverrides,
            uint64 localPrefabEntityId = 1);

        bool IsPropertyOverridden(const Engine::Scene& scene, entt::entity instanceEntity,
            const std::wstring& prefabAssetPath, entt::id_type componentTypeId,
            std::string_view propertyPath, std::string* outBaselineJson = nullptr,
            uint64 localPrefabEntityId = 1);

        bool RevertProperty(Engine::Scene& scene, entt::entity instanceEntity,
            const std::wstring& prefabAssetPath, entt::id_type componentTypeId,
            const std::string& propertyPath, SceneEditHistory* history = nullptr,
            uint64 localPrefabEntityId = 1);

        bool ApplyPropertyToPrefab(const Engine::Scene& scene, entt::entity instanceEntity,
            const std::wstring& prefabAssetPath, entt::id_type componentTypeId,
            const std::string& propertyPath, uint64 localPrefabEntityId = 1);

        void Invalidate(const std::wstring& prefabAssetPath);
        void Clear();

        static bool ResolvePrefabLocalId(const Engine::Scene& scene, entt::entity entity,
            entt::entity& outPrefabRoot, std::wstring& outPrefabAssetPath, uint64& outLocalId);

        static std::string NormalizeCompactJson(std::string_view json);

    private:
        struct CachedDocument
        {
            std::filesystem::file_time_type LastWriteTime{};
            std::string RawJson;
            // localEntityId -> componentQualifiedName -> propertyName -> compactJson
            std::unordered_map<uint64,
                std::unordered_map<std::string,
                    std::unordered_map<std::string, std::string>>> Components;
        };

        const CachedDocument* LoadOrGet(const std::filesystem::path& resolvedPath);

        std::unordered_map<std::wstring, CachedDocument> m_Cache;
    };

    PrefabOverrideDiffCache& GetPrefabOverrideDiffCache();
}
