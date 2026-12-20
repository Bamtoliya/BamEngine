#include "PrefabOverrideDiff.h"
#include "PropertyDiffTransaction.h"
#include "SceneEditHistory.h"
#include "PlatformPath.h"
#include "PrefabInstanceComponent.h"
#include "ReflectionRegistry.h"
#include "Scene.h"
#include "WorldComponents.h"
#include <archive/JsonArchive.h>
#include <glaze/json.hpp>
#include <fstream>
#include <iterator>
#include <sstream>

namespace
{
    using JsonNode = archive::detail::ArchiveValue;

    bool IsExcludedOverrideProperty(std::string_view componentName, std::string_view propName)
    {
        if (componentName == "Engine::IDComponent" || componentName == "Engine::PrefabInstanceComponent" ||
            componentName == "Engine::HierarchyComponent" || componentName == "Engine::WorldTransformComponent")
            return true;
        if (componentName == "Engine::TransformComponent" &&
            (propName == "position" || propName == "eulerRotation" || propName == "rotation"))
            return true; // Root world placement varies per instance.
        return false;
    }

    std::string ReadTextFile(const std::filesystem::path& path)
    {
        std::ifstream file(path, std::ios::binary);
        if (!file.is_open()) return {};
        return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    }

    bool WriteTextFile(const std::filesystem::path& path, const std::string& content)
    {
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        if (!file.is_open()) return false;
        file.write(content.data(), static_cast<std::streamsize>(content.size()));
        return file.good();
    }

    uint64 ReadJsonUInt64(const JsonNode& node, uint64 fallback = 0)
    {
        if (const auto* u = std::get_if<std::uint64_t>(&node.data)) return *u;
        if (const auto* d = std::get_if<double>(&node.data)) return d && *d >= 0.0 ? static_cast<uint64>(*d) : fallback;
        return fallback;
    }

    std::string ReadJsonString(const JsonNode& node)
    {
        if (const auto* s = std::get_if<std::string>(&node.data)) return *s;
        return {};
    }

    const JsonNode* FindPrefabEntitiesArray(const JsonNode& root)
    {
        if (!root.is_object()) return nullptr;
        const auto& rootObj = root.get_object();
        if (const auto prefabIt = rootObj.find("Prefab");
            prefabIt != rootObj.end() && prefabIt->second.is_object())
        {
            const auto& prefabObj = prefabIt->second.get_object();
            if (const auto entitiesIt = prefabObj.find("Entities");
                entitiesIt != prefabObj.end() && entitiesIt->second.is_array())
                return &entitiesIt->second;
        }
        if (const auto entitiesIt = rootObj.find("Entities");
            entitiesIt != rootObj.end() && entitiesIt->second.is_array())
            return &entitiesIt->second;
        return nullptr;
    }

    JsonNode* FindPrefabEntitiesArray(JsonNode& root)
    {
        if (!root.is_object()) return nullptr;
        auto& rootObj = root.get_object();
        if (const auto prefabIt = rootObj.find("Prefab");
            prefabIt != rootObj.end() && prefabIt->second.is_object())
        {
            auto& prefabObj = prefabIt->second.get_object();
            if (const auto entitiesIt = prefabObj.find("Entities");
                entitiesIt != prefabObj.end() && entitiesIt->second.is_array())
                return &entitiesIt->second;
        }
        if (const auto entitiesIt = rootObj.find("Entities");
            entitiesIt != rootObj.end() && entitiesIt->second.is_array())
            return &entitiesIt->second;
        return nullptr;
    }

    uint64 ComputeLocalDfsIndex(const entt::registry& world, entt::entity root, entt::entity target)
    {
        uint64 nextId = 1;
        std::vector<entt::entity> stack{ root };
        while (!stack.empty())
        {
            const entt::entity current = stack.back();
            stack.pop_back();
            const uint64 currentId = nextId++;
            if (current == target) return currentId;
            if (const auto* link = world.try_get<Engine::HierarchyComponent>(current))
            {
                for (auto it = link->children.rbegin(); it != link->children.rend(); ++it)
                    stack.push_back(*it);
            }
        }
        return 0;
    }
}

namespace Editor
{
    std::string PrefabOverrideDiffCache::NormalizeCompactJson(std::string_view json)
    {
        if (json.empty()) return {};
        JsonNode node;
        std::string copy(json);
        if (glz::read_json(node, copy)) return copy;
        std::string out;
        if (glz::write_json(node, out)) return copy;
        return out;
    }

    bool PrefabOverrideDiffCache::ResolvePrefabLocalId(const Engine::Scene& scene, entt::entity entity,
        entt::entity& outPrefabRoot, std::wstring& outPrefabAssetPath, uint64& outLocalId)
    {
        outPrefabRoot = entt::null;
        outPrefabAssetPath.clear();
        outLocalId = 0;

        const auto& world = scene.GetRegistry();
        if (!world.valid(entity)) return false;

        entt::entity cur = entity;
        while (cur != entt::null)
        {
            if (const auto* prefab = world.try_get<Engine::PrefabInstanceComponent>(cur))
            {
                outPrefabRoot = cur;
                outPrefabAssetPath = prefab->prefabAssetPath;
                outLocalId = ComputeLocalDfsIndex(world, cur, entity);
                return outLocalId != 0 && !outPrefabAssetPath.empty();
            }
            const auto* link = world.try_get<Engine::HierarchyComponent>(cur);
            cur = link ? link->parent : entt::null;
        }
        return false;
    }

    const PrefabOverrideDiffCache::CachedDocument* PrefabOverrideDiffCache::LoadOrGet(
        const std::filesystem::path& resolvedPath)
    {
        std::error_code ec;
        if (resolvedPath.empty() || !std::filesystem::exists(resolvedPath, ec))
            return nullptr;

        const auto mtime = std::filesystem::last_write_time(resolvedPath, ec);
        if (ec) return nullptr;

        const std::wstring key = resolvedPath.lexically_normal().wstring();
        if (auto it = m_Cache.find(key); it != m_Cache.end() && it->second.LastWriteTime == mtime)
            return &it->second;

        const std::string raw = ReadTextFile(resolvedPath);
        if (raw.empty()) return nullptr;

        JsonNode root;
        std::string rawCopy = raw;
        if (glz::read_json(root, rawCopy) || !root.is_object())
            return nullptr;

        CachedDocument doc;
        doc.LastWriteTime = mtime;
        doc.RawJson = raw;

        if (const JsonNode* entitiesNode = FindPrefabEntitiesArray(root))
        {
            for (const auto& entityNode : entitiesNode->get_array())
            {
                if (!entityNode.is_object()) continue;
                const auto& entityObj = entityNode.get_object();
                const auto idIt = entityObj.find("Id");
                const auto compsIt = entityObj.find("Components");
                if (idIt == entityObj.end() || compsIt == entityObj.end() || !compsIt->second.is_array())
                    continue;

                const uint64 entityId = ReadJsonUInt64(idIt->second, 0);
                if (entityId == 0) continue;

                auto& compMap = doc.Components[entityId];
                for (const auto& compNode : compsIt->second.get_array())
                {
                    if (!compNode.is_object()) continue;
                    const auto& compObj = compNode.get_object();
                    const auto typeIt = compObj.find("Type");
                    const auto dataIt = compObj.find("Data");
                    if (typeIt == compObj.end() || dataIt == compObj.end() || !dataIt->second.is_object())
                        continue;

                    const std::string typeName = ReadJsonString(typeIt->second);
                    if (typeName.empty()) continue;

                    auto& propMap = compMap[typeName];
                    for (const auto& [propName, propValue] : dataIt->second.get_object())
                    {
                        std::string propJson;
                        if (!glz::write_json(propValue, propJson))
                            propMap[propName] = std::move(propJson);
                    }
                }
            }
        }

        auto [inserted, ok] = m_Cache.insert_or_assign(key, std::move(doc));
        return &inserted->second;
    }

    bool PrefabOverrideDiffCache::CollectEntityOverrides(const Engine::Scene& scene, entt::entity instanceEntity,
        const std::wstring& prefabAssetPath, std::vector<PrefabPropertyOverride>& outOverrides,
        uint64 localPrefabEntityId)
    {
        outOverrides.clear();
        if (!Engine::ReflectionRegistry::IsCreated() || prefabAssetPath.empty() || localPrefabEntityId == 0)
            return false;

        const auto resolved = Engine::PlatformPath::ResolveUri(prefabAssetPath);
        const CachedDocument* doc = LoadOrGet(resolved);
        if (!doc) return false;

        const auto entIt = doc->Components.find(localPrefabEntityId);
        if (entIt == doc->Components.end()) return false;

        const auto& world = scene.GetRegistry();
        if (!world.valid(instanceEntity)) return false;

        const auto& reflectionRegistry = Engine::ReflectionRegistry::Get();
        for (const auto& [compName, baselineProps] : entIt->second)
        {
            const auto* entry = reflectionRegistry.FindComponent(compName);
            if (!entry || !entry->ReflectionType || !entry->Has || !entry->Has(world, instanceEntity))
                continue;

            for (const auto& [propName, baselineJson] : baselineProps)
            {
                if (IsExcludedOverrideProperty(compName, propName))
                    continue;

                std::string liveJson;
                if (!PropertyDiffCommand::CapturePropertyJson(scene, instanceEntity, entry->StorageId, propName, liveJson))
                    continue;

                if (NormalizeCompactJson(liveJson) != NormalizeCompactJson(baselineJson))
                {
                    outOverrides.push_back({
                        entry->StorageId,
                        compName,
                        propName,
                        baselineJson,
                        std::move(liveJson)
                    });
                }
            }
        }
        return true;
    }

    bool PrefabOverrideDiffCache::IsPropertyOverridden(const Engine::Scene& scene, entt::entity instanceEntity,
        const std::wstring& prefabAssetPath, entt::id_type componentTypeId,
        std::string_view propertyPath, std::string* outBaselineJson, uint64 localPrefabEntityId)
    {
        if (!Engine::ReflectionRegistry::IsCreated() || prefabAssetPath.empty() || localPrefabEntityId == 0)
            return false;

        const auto resolved = Engine::PlatformPath::ResolveUri(prefabAssetPath);
        const CachedDocument* doc = LoadOrGet(resolved);
        if (!doc) return false;

        const auto* entry = Engine::ReflectionRegistry::Get().FindComponent(componentTypeId);
        if (!entry || !entry->ReflectionType) return false;

        const std::string& compName = entry->ReflectionType->QualifiedName;
        if (IsExcludedOverrideProperty(compName, propertyPath))
            return false;

        const auto entIt = doc->Components.find(localPrefabEntityId);
        if (entIt == doc->Components.end()) return false;
        const auto compIt = entIt->second.find(compName);
        if (compIt == entIt->second.end()) return false;
        const auto propIt = compIt->second.find(std::string(propertyPath));
        if (propIt == compIt->second.end()) return false;

        std::string liveJson;
        if (!PropertyDiffCommand::CapturePropertyJson(scene, instanceEntity, componentTypeId, propertyPath, liveJson))
            return false;

        const bool overridden = NormalizeCompactJson(liveJson) != NormalizeCompactJson(propIt->second);
        if (overridden && outBaselineJson)
            *outBaselineJson = propIt->second;
        return overridden;
    }

    bool PrefabOverrideDiffCache::RevertProperty(Engine::Scene& scene, entt::entity instanceEntity,
        const std::wstring& prefabAssetPath, entt::id_type componentTypeId,
        const std::string& propertyPath, SceneEditHistory* history, uint64 localPrefabEntityId)
    {
        std::string baselineJson;
        if (!IsPropertyOverridden(scene, instanceEntity, prefabAssetPath, componentTypeId, propertyPath, &baselineJson, localPrefabEntityId))
            return false;

        const auto* idComp = scene.GetRegistry().try_get<Engine::IDComponent>(instanceEntity);
        if (!idComp || idComp->id == 0) return false;

        std::string beforeJson;
        if (history && history->Enabled())
            PropertyDiffCommand::CapturePropertyJson(scene, instanceEntity, componentTypeId, propertyPath, beforeJson);

        if (!PropertyDiffCommand::ApplyPropertyJson(scene, idComp->id, componentTypeId, propertyPath, baselineJson))
            return false;

        if (history && history->Enabled() && !beforeJson.empty())
        {
            history->RecordPropertyDiff(scene, idComp->id, componentTypeId, propertyPath,
                std::move(beforeJson), std::move(baselineJson), "Prefab.RevertProperty", false);
        }
        return true;
    }

    bool PrefabOverrideDiffCache::ApplyPropertyToPrefab(const Engine::Scene& scene, entt::entity instanceEntity,
        const std::wstring& prefabAssetPath, entt::id_type componentTypeId,
        const std::string& propertyPath, uint64 localPrefabEntityId)
    {
        if (!Engine::ReflectionRegistry::IsCreated() || prefabAssetPath.empty() || localPrefabEntityId == 0)
            return false;

        const auto resolved = Engine::PlatformPath::ResolveUri(prefabAssetPath);
        if (resolved.empty() || Engine::PlatformPath::IsReadOnlyTarget(prefabAssetPath))
            return false;

        const auto* entry = Engine::ReflectionRegistry::Get().FindComponent(componentTypeId);
        if (!entry || !entry->ReflectionType) return false;

        std::string liveJson;
        if (!PropertyDiffCommand::CapturePropertyJson(scene, instanceEntity, componentTypeId, propertyPath, liveJson))
            return false;

        const std::string raw = ReadTextFile(resolved);
        if (raw.empty()) return false;

        JsonNode root;
        std::string rawCopy = raw;
        if (glz::read_json(root, rawCopy) || !root.is_object())
            return false;

        JsonNode liveValue;
        if (glz::read_json(liveValue, liveJson))
            return false;

        bool updated = false;
        if (JsonNode* entitiesNode = FindPrefabEntitiesArray(root))
        {
            for (auto& entityNode : entitiesNode->get_array())
            {
                if (!entityNode.is_object()) continue;
                auto& entityObj = entityNode.get_object();
                const auto idIt = entityObj.find("Id");
                const auto compsIt = entityObj.find("Components");
                if (idIt == entityObj.end() || compsIt == entityObj.end() || !compsIt->second.is_array())
                    continue;
                if (ReadJsonUInt64(idIt->second, 0) != localPrefabEntityId) continue;

                for (auto& compNode : compsIt->second.get_array())
                {
                    if (!compNode.is_object()) continue;
                    auto& compObj = compNode.get_object();
                    const auto typeIt = compObj.find("Type");
                    auto dataIt = compObj.find("Data");
                    if (typeIt == compObj.end() || dataIt == compObj.end() || !dataIt->second.is_object())
                        continue;
                    if (ReadJsonString(typeIt->second) != entry->ReflectionType->QualifiedName) continue;

                    dataIt->second.get_object()[propertyPath] = std::move(liveValue);
                    updated = true;
                    break;
                }
                break;
            }
        }

        if (!updated) return false;

        std::string serialized;
        if (glz::write_json(root, serialized)) return false;

        archive::JsonArchive formatter;
        std::string pretty;
        if (formatter.Parse(serialized) && formatter.ToJson(pretty))
            serialized = std::move(pretty);

        if (!WriteTextFile(resolved, serialized)) return false;
        Invalidate(prefabAssetPath);
        return true;
    }

    void PrefabOverrideDiffCache::Invalidate(const std::wstring& prefabAssetPath)
    {
        if (prefabAssetPath.empty()) return;
        const auto resolved = Engine::PlatformPath::ResolveUri(prefabAssetPath);
        m_Cache.erase(resolved.lexically_normal().wstring());
    }

    void PrefabOverrideDiffCache::Clear()
    {
        m_Cache.clear();
    }

    PrefabOverrideDiffCache& GetPrefabOverrideDiffCache()
    {
        static PrefabOverrideDiffCache s_Instance;
        return s_Instance;
    }
}
