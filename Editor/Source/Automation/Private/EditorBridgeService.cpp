#include "EditorBridgeService.h"

#include "Application.h"
#include "EditorSettingsService.h"
#include "GameViewportPanel.h"
#include "HotReloadManager.h"
#include "ImGuiManager.h"
#include "ModuleHotReloadManager.h"
#include "PIEManager.h"
#include "PrefabModeManager.h"
#include "SceneDocument.h"
#include "SceneEditHistory.h"
#include "SceneViewportPanel.h"

#include "Entity.h"
#include "HierarchyComponent.h"
#include "IDComponent.h"
#include "Logger.h"
#include "NameComponent.h"
#include "PhysicsComponent.h"
#include "PlatformPath.h"
#include "PrefabFile.h"
#include "RectTransformComponent.h"
#include "ReflectionRegistry.h"
#include "RenderComponents.h"
#include "Scene.h"
#include "SceneManager.h"
#include "TerrainComponent.h"
#include "TransformComponent.h"
#include "TransformSystem.h"
#include "Unicode.h"
#include "WorldComponents.h"
#include "WorldTransformComponent.h"

#include <archive/JsonArchive.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <optional>
#include <set>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#if defined(_WIN32)
#include <process.h>
#endif

namespace Editor
{
    namespace
    {
        std::uint32_t GetCurrentProcessIdValue()
        {
#if defined(_WIN32)
            return static_cast<std::uint32_t>(::_getpid());
#else
            return 0;
#endif
        }

        std::string ToLowerAscii(std::string_view input)
        {
            std::string out(input);
            std::transform(out.begin(), out.end(), out.begin(), [](unsigned char ch)
            {
                return static_cast<char>(std::tolower(ch));
            });
            return out;
        }

        const char* PlayStateToString(EPlayState state)
        {
            switch (state)
            {
            case EPlayState::Edit: return "Edit";
            case EPlayState::Play: return "Play";
            case EPlayState::Pause: return "Pause";
            default: return "Unknown";
            }
        }

        const char* LogLevelToString(Engine::ELogLevel level)
        {
            switch (level)
            {
            case Engine::ELogLevel::Trace: return "Trace";
            case Engine::ELogLevel::Info: return "Info";
            case Engine::ELogLevel::Warn: return "Warn";
            case Engine::ELogLevel::Error: return "Error";
            case Engine::ELogLevel::Fatal: return "Fatal";
            default: return "Unknown";
            }
        }

        Engine::ELogLevel ParseLogLevel(std::string_view text)
        {
            const std::string lower = ToLowerAscii(text);
            if (lower == "trace") return Engine::ELogLevel::Trace;
            if (lower == "info") return Engine::ELogLevel::Info;
            if (lower == "warn" || lower == "warning") return Engine::ELogLevel::Warn;
            if (lower == "error") return Engine::ELogLevel::Error;
            if (lower == "fatal") return Engine::ELogLevel::Fatal;
            return Engine::ELogLevel::Trace;
        }

        std::string FormatTimestampIso8601(const std::chrono::system_clock::time_point& tp)
        {
            const auto seconds = std::chrono::time_point_cast<std::chrono::seconds>(tp);
            const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(tp - seconds).count();
            const std::time_t rawTime = std::chrono::system_clock::to_time_t(seconds);
            std::tm utcTm{};
#if defined(_WIN32)
            ::gmtime_s(&utcTm, &rawTime);
#else
            ::gmtime_r(&rawTime, &utcTm);
#endif
            std::ostringstream oss;
            oss << std::put_time(&utcTm, "%Y-%m-%dT%H:%M:%S")
                << '.' << std::setw(3) << std::setfill('0') << ms << 'Z';
            return oss.str();
        }

        const char* ArchiveErrorCodeToString(archive::ArchiveErrorCode code)
        {
            switch (code)
            {
            case archive::ArchiveErrorCode::None: return "NONE";
            case archive::ArchiveErrorCode::MissingField: return "MISSING_FIELD";
            case archive::ArchiveErrorCode::InvalidValue: return "INVALID_VALUE";
            case archive::ArchiveErrorCode::InvalidJson: return "INVALID_JSON";
            case archive::ArchiveErrorCode::SerializationFailed: return "SERIALIZATION_FAILED";
            case archive::ArchiveErrorCode::FileOpenFailed: return "FILE_OPEN_FAILED";
            case archive::ArchiveErrorCode::FileReadFailed: return "FILE_READ_FAILED";
            case archive::ArchiveErrorCode::FileWriteFailed: return "FILE_WRITE_FAILED";
            case archive::ArchiveErrorCode::InvalidOperation: return "INVALID_OPERATION";
            case archive::ArchiveErrorCode::IndexOutOfRange: return "INDEX_OUT_OF_RANGE";
            case archive::ArchiveErrorCode::UnsupportedType: return "UNSUPPORTED_TYPE";
            case archive::ArchiveErrorCode::InvalidDocument: return "INVALID_DOCUMENT";
            default: return "UNKNOWN_ARCHIVE_ERROR";
            }
        }

        const char* ReparentResultToCode(Engine::EntityReparentResult result)
        {
            switch (result)
            {
            case Engine::EntityReparentResult::Success: return "SUCCESS";
            case Engine::EntityReparentResult::Unchanged: return "UNCHANGED";
            case Engine::EntityReparentResult::InvalidEntity: return "INVALID_ENTITY";
            case Engine::EntityReparentResult::InvalidHierarchy: return "INVALID_HIERARCHY";
            case Engine::EntityReparentResult::Cycle: return "REPARENT_CYCLE";
            case Engine::EntityReparentResult::InvalidTransform: return "INVALID_TRANSFORM";
            case Engine::EntityReparentResult::DepthLimit: return "HIERARCHY_DEPTH_LIMIT";
            default: return "REPARENT_FAILED";
            }
        }

        bool IsSceneLoadingNow()
        {
            return ImGuiManager::IsCreated() && ImGuiManager::Get().IsSceneLoading();
        }

        bool IsHotReloadingNow()
        {
            return HotReloadManager::IsCreated() &&
                HotReloadManager::Get().GetModuleReloader().GetState() == EHotReloadState::Reloading;
        }

        std::optional<double> GetNumberValue(const BridgeJsonValue& value)
        {
            if (const auto* d = value.get_if<double>()) return *d;
            if (const auto* i = value.get_if<std::int64_t>()) return static_cast<double>(*i);
            if (const auto* u = value.get_if<std::uint64_t>()) return static_cast<double>(*u);
            return std::nullopt;
        }

        // [x, y, z] 유한 숫자 배열만 받는다. 키가 없으면 nullopt, 형식이 틀리면 outInvalid = true.
        std::optional<Engine::vec3> GetVec3(const BridgeJsonObject& params, std::string_view key, bool& outInvalid)
        {
            const BridgeJsonValue* value = BridgeJson::Find(params, key);
            if (!value) return std::nullopt;
            const auto* items = value->get_if<BridgeJsonArray>();
            Engine::vec3 out(0.0f);
            bool valid = items && items->size() == 3;
            for (std::size_t i = 0; valid && i < 3; ++i)
            {
                const auto number = GetNumberValue((*items)[i]);
                valid = number && std::isfinite(*number);
                if (valid) out[static_cast<int>(i)] = static_cast<float>(*number);
            }
            if (!valid)
            {
                outInvalid = true;
                return std::nullopt;
            }
            return out;
        }

        BridgeJsonValue Vec3ToJson(const Engine::vec3& value)
        {
            BridgeJsonArray items;
            for (int i = 0; i < 3; ++i)
            {
                BridgeJsonValue number;
                number.data = static_cast<double>(value[i]);
                items.push_back(std::move(number));
            }
            return BridgeJson::Array(std::move(items));
        }

        std::vector<std::pair<std::uint64_t, entt::entity>> CollectSortedEntities(const Engine::Scene& scene)
        {
            const auto& world = scene.GetRegistry();
            std::vector<std::pair<std::uint64_t, entt::entity>> entities;
            const auto view = world.view<const Engine::IDComponent>();
            for (const entt::entity handle : view)
            {
                entities.emplace_back(view.get<const Engine::IDComponent>(handle).id, handle);
            }
            std::sort(entities.begin(), entities.end(), [](const auto& lhs, const auto& rhs)
            {
                return lhs.first < rhs.first;
            });
            return entities;
        }

        void CollectPropertyNamesRecursive(const reflection::Registry& registry, const reflection::TypeInfo* typeInfo,
            std::unordered_set<const reflection::TypeInfo*>& visited, std::set<std::string>& outNames)
        {
            if (typeInfo == nullptr || !visited.insert(typeInfo).second) return;

            for (const auto& base : typeInfo->Bases)
            {
                const reflection::TypeInfo* baseInfo = registry.FindType(base.GetBaseCppType());
                if (baseInfo == nullptr && !base.TypeName.empty())
                {
                    baseInfo = registry.FindType(base.TypeName);
                }
                CollectPropertyNamesRecursive(registry, baseInfo, visited, outNames);
            }

            for (const auto& property : typeInfo->Properties)
            {
                outNames.insert(property.Name);
            }
        }

        std::set<std::string> GetAllowedPropertyNames(const Engine::ComponentReflectionEntry& entry)
        {
            std::set<std::string> names;
            if (entry.ReflectionType == nullptr) return names;

            std::unordered_set<const reflection::TypeInfo*> visited;
            CollectPropertyNamesRecursive(
                Engine::ReflectionRegistry::Get().GetRegistry(),
                entry.ReflectionType,
                visited,
                names
            );
            return names;
        }

        bool SerializeComponentData(const Engine::ComponentReflectionEntry& entry, const entt::registry& world,
            entt::entity handle, BridgeJsonValue& outData, std::string& outError)
        {
            archive::JsonArchive writer;
            const auto writeResult = Engine::ReflectionRegistry::Get().WriteComponent(
                writer, "Data", world, handle, entry.Type);
            if (!writeResult)
            {
                outError = std::string(ArchiveErrorCodeToString(writeResult.Code)) + " (" + writeResult.Field + ")";
                return false;
            }

            std::string jsonText;
            const auto encodeResult = writer.ToJson(jsonText);
            if (!encodeResult)
            {
                outError = ArchiveErrorCodeToString(encodeResult.Code);
                return false;
            }

            BridgeJsonValue parsed;
            if (!BridgeJson::Parse(jsonText, parsed) || !parsed.is_object())
            {
                outError = "Failed to parse serialized component JSON.";
                return false;
            }

            const BridgeJsonValue* dataField = BridgeJson::Find(parsed.get_object(), "Data");
            outData = dataField != nullptr ? *dataField : BridgeJson::Object();
            return true;
        }

        bool ApplyComponentJsonPatch(const Engine::ComponentReflectionEntry& entry, entt::registry& world,
            entt::entity handle, const BridgeJsonObject& patchObj, std::string& outCode, std::string& outMessage,
            BridgeJsonArray* outValidProperties = nullptr)
        {
            const std::set<std::string> allowedProps = GetAllowedPropertyNames(entry);
            for (const auto& [key, _] : patchObj)
            {
                if (!allowedProps.contains(key))
                {
                    outCode = "UNKNOWN_PROPERTY";
                    outMessage = "Property '" + key + "' does not exist on component '" +
                        (entry.ReflectionType ? entry.ReflectionType->QualifiedName : entry.Name) + "'.";
                    if (outValidProperties != nullptr)
                    {
                        for (const auto& validName : allowedProps)
                        {
                            outValidProperties->push_back(BridgeJson::String(validName));
                        }
                    }
                    return false;
                }
            }

            BridgeJsonValue currentData;
            std::string serializeError;
            if (!SerializeComponentData(entry, world, handle, currentData, serializeError))
            {
                outCode = "SERIALIZATION_FAILED";
                outMessage = "Could not serialize current component state: " + serializeError;
                return false;
            }

            if (!currentData.is_object())
            {
                currentData = BridgeJson::Object();
            }

            BridgeJsonObject& mergedObj = currentData.get_object();
            for (const auto& [key, value] : patchObj)
            {
                mergedObj[key] = value;
            }

            BridgeJsonObject envelope;
            envelope["Data"] = std::move(currentData);
            const std::string mergedJson = BridgeJson::Dump(BridgeJson::Object(std::move(envelope)), false);

            archive::JsonArchive reader;
            const auto parseResult = reader.Parse(mergedJson);
            if (!parseResult)
            {
                outCode = ArchiveErrorCodeToString(parseResult.Code);
                outMessage = "Failed to parse merged component patch JSON.";
                return false;
            }

            const auto readResult = Engine::ReflectionRegistry::Get().ReadComponent(
                reader, "Data", world, handle, entry.Type);
            if (!readResult)
            {
                outCode = ArchiveErrorCodeToString(readResult.Code);
                outMessage = "Failed to apply component patch at field '" + readResult.Field + "'.";
                return false;
            }

            return true;
        }

        void RefreshEditedEntityCaches(Engine::Scene& scene, entt::entity handle)
        {
            auto& world = scene.GetRegistry();
            if (!world.valid(handle)) return;
            if (auto* value = world.try_get<Engine::CameraComponent>(handle)) value->InvalidateCache();
            if (auto* value = world.try_get<Engine::LightComponent>(handle)) value->InvalidateCache();
            if (auto* value = world.try_get<Engine::ColliderComponent>(handle)) value->MarkDirty();
            if (auto* value = world.try_get<Engine::Collider2DComponent>(handle)) value->MarkDirty();
            if (auto* value = world.try_get<Engine::TerrainComponent>(handle))
            {
                value->MarkHeightDirty();
                value->MarkSplatDirty();
                value->MarkAttributeDirty();
                value->MarkWaterDirty();
            }
        }

        Engine::Entity* ResolveTargetEntity(Engine::Scene& scene, const BridgeJsonObject& opObj,
            std::string_view idKey, std::string_view refKey,
            const std::unordered_map<std::string, std::uint64_t>& refMap,
            bool allowZero, std::uint64_t& outId, std::string& outCode, std::string& outMessage)
        {
            outId = 0;

            if (const auto refName = BridgeJson::GetString(opObj, refKey))
            {
                const auto iter = refMap.find(*refName);
                if (iter == refMap.end())
                {
                    outCode = "UNKNOWN_ENTITY_REF";
                    outMessage = "Referenced entity ref '" + *refName + "' was not created by an earlier op.";
                    return nullptr;
                }
                outId = iter->second;
            }
            else if (const auto idValue = BridgeJson::GetUint64(opObj, idKey))
            {
                outId = *idValue;
            }
            else if (allowZero)
            {
                return nullptr;
            }
            else
            {
                outCode = "MISSING_FIELD";
                outMessage = "Operation requires '" + std::string(idKey) + "' or '" + std::string(refKey) + "'.";
                return nullptr;
            }

            if (outId == 0)
            {
                if (allowZero) return nullptr;
                outCode = "INVALID_ENTITY";
                outMessage = "Entity ID must be non-zero.";
                return nullptr;
            }

            Engine::Entity* entity = scene.FindEntityById(outId);
            if (entity == nullptr)
            {
                outCode = "ENTITY_NOT_FOUND";
                outMessage = "Entity with persistent ID " + std::to_string(outId) + " was not found.";
                return nullptr;
            }

            return entity;
        }

        struct MutationOpResult
        {
            bool Succeeded = false;
            std::string ErrorCode;
            std::string ErrorMessage;
            BridgeJsonObject ExtraData;
            std::uint64_t CreatedEntityId = 0;
        };

        MutationOpResult ApplySingleSceneOp(Engine::Scene& scene, const std::string& opName,
            const BridgeJsonObject& opObj, std::unordered_map<std::string, std::uint64_t>& refMap,
            BridgeJsonObject& createdRefs, std::vector<entt::entity>& touchedEntities)
        {
            MutationOpResult res;
            auto& world = scene.GetRegistry();
            const auto& registry = Engine::ReflectionRegistry::Get();

            if (opName == "create_entity")
            {
                Engine::Entity* parent = nullptr;
                std::uint64_t parentId = 0;
                if (BridgeJson::Find(opObj, "parentId") != nullptr || BridgeJson::Find(opObj, "parentRef") != nullptr)
                {
                    parent = ResolveTargetEntity(scene, opObj, "parentId", "parentRef", refMap, true,
                        parentId, res.ErrorCode, res.ErrorMessage);
                    if (!res.ErrorCode.empty()) return res;
                }

                Engine::Entity& created = scene.CreateEntity();
                const entt::entity handle = created.GetEntityHandle();
                const std::uint64_t newId = world.get<Engine::IDComponent>(handle).id;

                if (const auto name = BridgeJson::GetString(opObj, "name"))
                {
                    created.AddComponent<Engine::NameComponent>(Engine::Unicode::Utf8ToWide(*name));
                }

                if (parent != nullptr)
                {
                    const entt::entity parentHandle = parent->GetEntityHandle();
                    const bool parentIsUI = world.any_of<Engine::RectTransformComponent>(parentHandle);
                    if (parentIsUI)
                    {
                        if (!world.all_of<Engine::RectTransformComponent>(handle))
                            created.AddComponent<Engine::RectTransformComponent>();
                    }
                    else
                    {
                        if (!world.all_of<Engine::TransformComponent>(handle))
                            created.AddComponent<Engine::TransformComponent>();
                        if (!world.all_of<Engine::WorldTransformComponent>(handle))
                            created.AddComponent<Engine::WorldTransformComponent>();
                    }
                    const auto reparent = scene.ReparentEntity(created, parent);
                    if (reparent != Engine::EntityReparentResult::Success &&
                        reparent != Engine::EntityReparentResult::Unchanged)
                    {
                        res.ErrorCode = ReparentResultToCode(reparent);
                        res.ErrorMessage = "Failed to attach created entity to requested parent.";
                        return res;
                    }
                }
                else
                {
                    if (!world.all_of<Engine::TransformComponent>(handle))
                        created.AddComponent<Engine::TransformComponent>();
                    if (!world.all_of<Engine::WorldTransformComponent>(handle))
                        created.AddComponent<Engine::WorldTransformComponent>();
                }

                touchedEntities.push_back(handle);
                res.CreatedEntityId = newId;
                if (const auto ref = BridgeJson::GetString(opObj, "ref"); ref && !ref->empty())
                {
                    refMap[*ref] = newId;
                    createdRefs[*ref] = BridgeJson::Uint(newId);
                }
                res.Succeeded = true;
                return res;
            }

            if (opName == "delete_entity")
            {
                std::uint64_t targetId = 0;
                Engine::Entity* target = ResolveTargetEntity(scene, opObj, "entityId", "entityRef", refMap, false,
                    targetId, res.ErrorCode, res.ErrorMessage);
                if (!target) return res;

                if (!scene.DestroyEntity(*target))
                {
                    res.ErrorCode = "DELETE_ENTITY_FAILED";
                    res.ErrorMessage = "Could not destroy entity " + std::to_string(targetId) + ".";
                    return res;
                }
                res.Succeeded = true;
                return res;
            }

            if (opName == "reparent_entity")
            {
                std::uint64_t targetId = 0;
                Engine::Entity* target = ResolveTargetEntity(scene, opObj, "entityId", "entityRef", refMap, false,
                    targetId, res.ErrorCode, res.ErrorMessage);
                if (!target) return res;

                std::uint64_t newParentId = 0;
                Engine::Entity* newParent = ResolveTargetEntity(scene, opObj, "newParentId", "newParentRef", refMap, true,
                    newParentId, res.ErrorCode, res.ErrorMessage);
                if (!res.ErrorCode.empty()) return res;

                const auto reparent = scene.ReparentEntity(*target, newParent);
                if (reparent != Engine::EntityReparentResult::Success &&
                    reparent != Engine::EntityReparentResult::Unchanged)
                {
                    res.ErrorCode = ReparentResultToCode(reparent);
                    res.ErrorMessage = "Reparenting entity " + std::to_string(targetId) + " failed.";
                    return res;
                }
                touchedEntities.push_back(target->GetEntityHandle());
                res.Succeeded = true;
                return res;
            }

            if (opName == "add_component")
            {
                std::uint64_t targetId = 0;
                Engine::Entity* target = ResolveTargetEntity(scene, opObj, "entityId", "entityRef", refMap, false,
                    targetId, res.ErrorCode, res.ErrorMessage);
                if (!target) return res;

                const auto typeName = BridgeJson::GetString(opObj, "type");
                if (!typeName || typeName->empty())
                {
                    res.ErrorCode = "MISSING_FIELD";
                    res.ErrorMessage = "add_component requires string field 'type'.";
                    return res;
                }

                const auto* entry = registry.FindComponent(std::string_view(*typeName));
                if (entry == nullptr)
                {
                    res.ErrorCode = "UNKNOWN_COMPONENT";
                    res.ErrorMessage = "Component type '" + *typeName + "' is not registered.";
                    return res;
                }

                const entt::entity handle = target->GetEntityHandle();
                if (entry->Has != nullptr && entry->Has(world, handle))
                {
                    res.ErrorCode = "COMPONENT_ALREADY_EXISTS";
                    res.ErrorMessage = "Entity already has component '" + *typeName + "'.";
                    return res;
                }

                if (!entry->TryAdd(world, handle))
                {
                    res.ErrorCode = "ADD_COMPONENT_FAILED";
                    res.ErrorMessage = "Could not add component '" + *typeName + "'.";
                    return res;
                }

                if (const BridgeJsonValue* dataVal = BridgeJson::Find(opObj, "data"))
                {
                    if (!dataVal->is_object())
                    {
                        res.ErrorCode = "INVALID_VALUE";
                        res.ErrorMessage = "add_component 'data' must be a JSON object.";
                        return res;
                    }
                    BridgeJsonArray validProps;
                    if (!ApplyComponentJsonPatch(*entry, world, handle, dataVal->get_object(),
                            res.ErrorCode, res.ErrorMessage, &validProps))
                    {
                        if (!validProps.empty())
                            res.ExtraData["validProperties"] = BridgeJson::Array(std::move(validProps));
                        return res;
                    }
                }

                if (const auto enabled = BridgeJson::GetBool(opObj, "enabled"))
                {
                    entry->SetEnabled(world, handle, *enabled);
                }

                touchedEntities.push_back(handle);
                res.Succeeded = true;
                return res;
            }

            if (opName == "patch_component")
            {
                std::uint64_t targetId = 0;
                Engine::Entity* target = ResolveTargetEntity(scene, opObj, "entityId", "entityRef", refMap, false,
                    targetId, res.ErrorCode, res.ErrorMessage);
                if (!target) return res;

                const auto typeName = BridgeJson::GetString(opObj, "type");
                if (!typeName || typeName->empty())
                {
                    res.ErrorCode = "MISSING_FIELD";
                    res.ErrorMessage = "patch_component requires string field 'type'.";
                    return res;
                }

                const auto* entry = registry.FindComponent(std::string_view(*typeName));
                if (entry == nullptr)
                {
                    res.ErrorCode = "UNKNOWN_COMPONENT";
                    res.ErrorMessage = "Component type '" + *typeName + "' is not registered.";
                    return res;
                }

                const entt::entity handle = target->GetEntityHandle();
                if (entry->Has == nullptr || !entry->Has(world, handle))
                {
                    res.ErrorCode = "COMPONENT_NOT_FOUND";
                    res.ErrorMessage = "Entity does not have component '" + *typeName + "'.";
                    return res;
                }

                const BridgeJsonValue* patchVal = BridgeJson::Find(opObj, "patch");
                const auto enabled = BridgeJson::GetBool(opObj, "enabled");
                if (patchVal == nullptr && !enabled.has_value())
                {
                    res.ErrorCode = "MISSING_FIELD";
                    res.ErrorMessage = "patch_component requires 'patch' object or 'enabled' boolean.";
                    return res;
                }

                if (patchVal != nullptr)
                {
                    if (!patchVal->is_object())
                    {
                        res.ErrorCode = "INVALID_VALUE";
                        res.ErrorMessage = "patch_component 'patch' must be a JSON object.";
                        return res;
                    }
                    BridgeJsonArray validProps;
                    if (!ApplyComponentJsonPatch(*entry, world, handle, patchVal->get_object(),
                            res.ErrorCode, res.ErrorMessage, &validProps))
                    {
                        if (!validProps.empty())
                            res.ExtraData["validProperties"] = BridgeJson::Array(std::move(validProps));
                        return res;
                    }
                }

                if (enabled.has_value())
                {
                    entry->SetEnabled(world, handle, *enabled);
                }

                touchedEntities.push_back(handle);
                res.Succeeded = true;
                return res;
            }

            if (opName == "remove_component")
            {
                std::uint64_t targetId = 0;
                Engine::Entity* target = ResolveTargetEntity(scene, opObj, "entityId", "entityRef", refMap, false,
                    targetId, res.ErrorCode, res.ErrorMessage);
                if (!target) return res;

                const auto typeName = BridgeJson::GetString(opObj, "type");
                if (!typeName || typeName->empty())
                {
                    res.ErrorCode = "MISSING_FIELD";
                    res.ErrorMessage = "remove_component requires string field 'type'.";
                    return res;
                }

                if (*typeName == "Engine::IDComponent" || *typeName == "Engine::HierarchyComponent")
                {
                    res.ErrorCode = "PROTECTED_COMPONENT";
                    res.ErrorMessage = "Cannot remove protected core component '" + *typeName + "'.";
                    return res;
                }

                const auto* entry = registry.FindComponent(std::string_view(*typeName));
                if (entry == nullptr)
                {
                    res.ErrorCode = "UNKNOWN_COMPONENT";
                    res.ErrorMessage = "Component type '" + *typeName + "' is not registered.";
                    return res;
                }

                const entt::entity handle = target->GetEntityHandle();
                if (entry->Has == nullptr || !entry->Has(world, handle))
                {
                    res.ErrorCode = "COMPONENT_NOT_FOUND";
                    res.ErrorMessage = "Entity does not have component '" + *typeName + "'.";
                    return res;
                }
                if (entry->Remove == nullptr)
                {
                    res.ErrorCode = "REMOVE_COMPONENT_UNSUPPORTED";
                    res.ErrorMessage = "Component '" + *typeName + "' cannot be removed.";
                    return res;
                }

                entry->Remove(world, handle);
                touchedEntities.push_back(handle);
                res.Succeeded = true;
                return res;
            }

            if (opName == "instantiate_prefab")
            {
                const auto uri = BridgeJson::GetString(opObj, "uri");
                if (!uri || uri->empty())
                {
                    res.ErrorCode = "MISSING_FIELD";
                    res.ErrorMessage = "instantiate_prefab requires string field 'uri'.";
                    return res;
                }

                Engine::Entity* parent = nullptr;
                std::uint64_t parentId = 0;
                if (BridgeJson::Find(opObj, "parentId") != nullptr || BridgeJson::Find(opObj, "parentRef") != nullptr)
                {
                    parent = ResolveTargetEntity(scene, opObj, "parentId", "parentRef", refMap, true,
                        parentId, res.ErrorCode, res.ErrorMessage);
                    if (!res.ErrorCode.empty()) return res;
                }

                archive::JsonArchive prefabReader;
                Engine::Entity* instantiatedRoot = nullptr;
                const std::wstring wideUri = Engine::Unicode::Utf8ToWide(*uri);
                const auto result = Engine::PrefabFile::Instantiate(scene, prefabReader, wideUri, instantiatedRoot, parent);
                if (result != Engine::EResult::Success || instantiatedRoot == nullptr)
                {
                    res.ErrorCode = "PREFAB_INSTANTIATE_FAILED";
                    res.ErrorMessage = "Failed to instantiate prefab '" + *uri + "'.";
                    return res;
                }

                const entt::entity rootHandle = instantiatedRoot->GetEntityHandle();
                const std::uint64_t rootId = world.get<Engine::IDComponent>(rootHandle).id;
                touchedEntities.push_back(rootHandle);
                res.CreatedEntityId = rootId;
                if (const auto ref = BridgeJson::GetString(opObj, "ref"); ref && !ref->empty())
                {
                    refMap[*ref] = rootId;
                    createdRefs[*ref] = BridgeJson::Uint(rootId);
                }
                res.Succeeded = true;
                return res;
            }

            res.ErrorCode = "UNKNOWN_OP";
            res.ErrorMessage = "Unsupported scene operation '" + opName + "'.";
            return res;
        }

        std::optional<BridgeRpcResponse> CheckSceneEditGates(Engine::Scene*& outScene, SceneEditHistory*& outHistory)
        {
            outScene = nullptr;
            outHistory = nullptr;

            if (IsSceneLoadingNow())
                return BridgeRpcResponse::Fail("BUSY_SCENE_LOADING", "A scene is currently loading.");
            if (IsHotReloadingNow())
                return BridgeRpcResponse::Fail("BUSY_HOT_RELOAD", "GameModule hot reload is in progress.");
            if (PIEManager::IsCreated() && !PIEManager::Get().IsEditing())
                return BridgeRpcResponse::Fail("PIE_ACTIVE", "Scene edits are blocked while Play In Editor is active.");
            if (!SceneManager::IsCreated())
                return BridgeRpcResponse::Fail("NO_ACTIVE_SCENE", "SceneManager is not initialized.");

            outScene = SceneManager::Get().GetCurrentScene();
            if (outScene == nullptr)
                return BridgeRpcResponse::Fail("NO_ACTIVE_SCENE", "No active scene is open in the editor.");

            outHistory = &Application::Get().GetEditHistory();
            if (!outHistory->CanFinalizeEditsFor(outScene))
                return BridgeRpcResponse::Fail("HISTORY_BUSY", "Scene edit history is busy or disabled.");

            return std::nullopt;
        }

        std::string NormalizeSlashes(std::string text)
        {
            std::replace(text.begin(), text.end(), '\\', '/');
            return text;
        }
    }

    EditorBridgeService::~EditorBridgeService()
    {
        Stop();
    }

    void EditorBridgeService::SyncEnabledState(bool desiredEnabled, const std::filesystem::path& projectRoot)
    {
        const std::filesystem::path normalizedRoot = projectRoot.empty()
            ? std::filesystem::path{}
            : Engine::PlatformPath::Normalize(projectRoot);

        if (!desiredEnabled || normalizedRoot.empty())
        {
            if (m_Server.IsRunning())
            {
                const std::uint16_t port = m_Server.GetPort();
                m_Server.Stop();
                BAM_LOG(Info, "Editor", "AIBridge", "Stopped AI Agent Bridge on 127.0.0.1:{}", port);
            }
            m_ActiveProjectRoot.clear();
            m_StartFailedForCurrentConfig = false;
            return;
        }

        if (m_Server.IsRunning() && m_ActiveProjectRoot == normalizedRoot)
        {
            return;
        }

        if (m_ActiveProjectRoot != normalizedRoot)
        {
            m_StartFailedForCurrentConfig = false;
        }

        if (m_StartFailedForCurrentConfig)
        {
            return;
        }

        if (m_Server.IsRunning())
        {
            m_Server.Stop();
        }

        std::string startError;
        if (m_Server.Start(normalizedRoot, &startError))
        {
            m_ActiveProjectRoot = normalizedRoot;
            m_StartFailedForCurrentConfig = false;
            BAM_LOG(Info, "Editor", "AIBridge", "AI Agent Bridge listening on 127.0.0.1:{} (discovery: {})",
                m_Server.GetPort(), Engine::Unicode::WideToUtf8(m_Server.GetDiscoveryFilePath().wstring()));
        }
        else
        {
            m_ActiveProjectRoot = normalizedRoot;
            m_StartFailedForCurrentConfig = true;
            BAM_LOG(Warn, "Editor", "AIBridge", "Failed to start AI Agent Bridge: {}", startError);
        }
    }

    void EditorBridgeService::UpdateMainThread(std::size_t maxPerFrame)
    {
        if (!m_Server.IsRunning())
            return;

        m_Server.ProcessMainThreadQueue(
            [this](const std::string& method, const BridgeJsonObject& params)
            {
                return DispatchRpc(method, params);
            },
            maxPerFrame
        );
    }

    void EditorBridgeService::Stop()
    {
        if (m_Server.IsRunning())
        {
            const std::uint16_t port = m_Server.GetPort();
            m_Server.Stop();
            BAM_LOG(Info, "Editor", "AIBridge", "Stopped AI Agent Bridge on 127.0.0.1:{}", port);
        }
        m_ActiveProjectRoot.clear();
        m_StartFailedForCurrentConfig = false;
    }

    BridgeRpcResponse EditorBridgeService::DispatchRpc(const std::string& method, const BridgeJsonObject& params)
    {
        if (method == "bridge.ping") return HandleBridgePing();
        if (method == "editor.get_state") return HandleEditorGetState();
        if (method == "editor.get_logs") return HandleEditorGetLogs(params);
        if (method == "schema.get") return HandleSchemaGet(params);
        if (method == "assets.list") return HandleAssetsList(params);

        if (method == "scene.get_hierarchy") return HandleSceneGetHierarchy(params);
        if (method == "scene.inspect_entity") return HandleSceneInspectEntity(params);
        if (method == "scene.validate") return HandleSceneValidate();
        if (method == "scene.create_entity") return HandleSceneMutationSingle("create_entity", params);
        if (method == "scene.delete_entity") return HandleSceneMutationSingle("delete_entity", params);
        if (method == "scene.reparent_entity") return HandleSceneMutationSingle("reparent_entity", params);
        if (method == "scene.add_component") return HandleSceneMutationSingle("add_component", params);
        if (method == "scene.patch_component") return HandleSceneMutationSingle("patch_component", params);
        if (method == "scene.remove_component") return HandleSceneMutationSingle("remove_component", params);
        if (method == "scene.instantiate_prefab") return HandleSceneMutationSingle("instantiate_prefab", params);
        if (method == "scene.batch") return HandleSceneBatch(params);
        if (method == "scene.save") return HandleSceneSave(params);
        if (method == "scene.open") return HandleSceneOpen(params);

        if (method == "viewport.capture") return HandleViewportCapture(params);
        if (method == "viewport.set_camera") return HandleViewportSetCamera(params);
        if (method == "pie.control") return HandlePieControl(params);

        return BridgeRpcResponse::Fail("METHOD_NOT_FOUND", "Unknown RPC method: " + method, -32601);
    }

    BridgeRpcResponse EditorBridgeService::HandleBridgePing()
    {
        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["protocolVersion"] = BridgeJson::Uint(1);
        result["pid"] = BridgeJson::Uint(GetCurrentProcessIdValue());
        result["port"] = BridgeJson::Uint(m_Server.GetPort());
        result["projectRoot"] = BridgeJson::String(Engine::Unicode::WideToUtf8(m_ActiveProjectRoot.wstring()));
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleEditorGetState()
    {
        BridgeJsonObject result;
        result["projectRoot"] = BridgeJson::String(Engine::Unicode::WideToUtf8(m_ActiveProjectRoot.wstring()));
        result["projectName"] = BridgeJson::String(Engine::Unicode::WideToUtf8(m_ActiveProjectRoot.filename().wstring()));
        result["bridgePort"] = BridgeJson::Uint(m_Server.GetPort());
        result["sceneLoading"] = BridgeJson::Bool(IsSceneLoadingNow());
        result["hotReloading"] = BridgeJson::Bool(IsHotReloadingNow());
        result["inPrefabMode"] = BridgeJson::Bool(PrefabModeManager::IsCreated() && PrefabModeManager::Get().IsInPrefabMode());
        result["playState"] = BridgeJson::String(PIEManager::IsCreated() ? PlayStateToString(PIEManager::Get().GetState()) : "Edit");

        auto& app = Application::Get();
        const auto& history = app.GetEditHistory();
        result["canUndo"] = BridgeJson::Bool(history.CanUndo());
        result["canRedo"] = BridgeJson::Bool(history.CanRedo());
        result["dirty"] = BridgeJson::Bool(history.HasUnsavedChanges());

        if (auto* doc = app.GetSceneDocument())
        {
            result["scenePath"] = BridgeJson::String(Engine::Unicode::WideToUtf8(doc->GetPath().wstring()));
        }
        else
        {
            result["scenePath"] = BridgeJson::String("");
        }

        if (SceneManager::IsCreated())
        {
            if (auto* scene = SceneManager::Get().GetCurrentScene())
            {
                result["sceneName"] = BridgeJson::String(Engine::Unicode::WideToUtf8(scene->GetName()));
                result["entityCount"] = BridgeJson::Uint(CollectSortedEntities(*scene).size());
            }
            else
            {
                result["sceneName"] = BridgeJson::String("");
                result["entityCount"] = BridgeJson::Uint(0);
            }
        }
        else
        {
            result["sceneName"] = BridgeJson::String("");
            result["entityCount"] = BridgeJson::Uint(0);
        }

        if (ImGuiManager::IsCreated())
        {
            result["unresolvedMissingResources"] = BridgeJson::Uint(ImGuiManager::Get().GetUnresolvedMissingResourceCount());
        }

        if (const auto* viewport = SceneViewportPanel::GetActiveSceneViewport())
        {
            if (const auto position = viewport->GetEditorCameraPosition()) result["cameraPosition"] = Vec3ToJson(*position);
            if (const auto forward = viewport->GetEditorCameraForward()) result["cameraForward"] = Vec3ToJson(*forward);
        }

        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleEditorGetLogs(const BridgeJsonObject& params)
    {
        std::size_t limit = 100;
        if (const auto requested = BridgeJson::GetUint64(params, "limit"))
        {
            limit = static_cast<std::size_t>(std::clamp<std::uint64_t>(*requested, 1, 500));
        }

        Engine::ELogLevel minLevel = Engine::ELogLevel::Trace;
        if (const auto levelStr = BridgeJson::GetString(params, "minLevel"))
        {
            minLevel = ParseLogLevel(*levelStr);
        }

        const auto entries = Engine::Logger::SnapshotRecentEntries(limit, minLevel);
        BridgeJsonArray array;
        array.reserve(entries.size());
        for (const auto& entry : entries)
        {
            BridgeJsonObject obj;
            obj["timestamp"] = BridgeJson::String(FormatTimestampIso8601(entry.Timestamp));
            obj["level"] = BridgeJson::String(LogLevelToString(entry.Level));
            obj["source"] = BridgeJson::String(entry.Source);
            obj["category"] = BridgeJson::String(entry.Category);
            obj["message"] = BridgeJson::String(entry.Message);
            if (!entry.FileName.empty())
                obj["file"] = BridgeJson::String(entry.FileName);
            if (entry.Line != 0)
                obj["line"] = BridgeJson::Uint(entry.Line);
            array.push_back(BridgeJson::Object(std::move(obj)));
        }

        BridgeJsonObject result;
        result["count"] = BridgeJson::Uint(array.size());
        result["entries"] = BridgeJson::Array(std::move(array));
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleSchemaGet(const BridgeJsonObject& params)
    {
        std::filesystem::path schemaPath = m_ActiveProjectRoot / L"Config" / L"engine-schema.json";
        std::error_code ec;
        if (!std::filesystem::exists(schemaPath, ec) || ec)
        {
            const std::filesystem::path engineSchema = Engine::PlatformPath::GetEngineRoot() / L"Config" / L"engine-schema.json";
            if (std::filesystem::exists(engineSchema, ec) && !ec)
            {
                schemaPath = engineSchema;
            }
            else
            {
                return BridgeRpcResponse::Fail("SCHEMA_NOT_FOUND",
                    "engine-schema.json was not found in project or engine Config directory.");
            }
        }

        std::ifstream input(schemaPath, std::ios::binary);
        if (!input.is_open())
        {
            return BridgeRpcResponse::Fail("SCHEMA_READ_FAILED", "Could not open engine-schema.json.");
        }
        std::ostringstream buffer;
        buffer << input.rdbuf();

        BridgeJsonValue schemaDoc;
        if (!BridgeJson::Parse(buffer.str(), schemaDoc) || !schemaDoc.is_object())
        {
            return BridgeRpcResponse::Fail("SCHEMA_PARSE_FAILED", "engine-schema.json is not a valid JSON object.");
        }

        const auto filterType = BridgeJson::GetString(params, "type");
        const auto filterComponent = BridgeJson::GetString(params, "component");
        const auto query = BridgeJson::GetString(params, "query");

        if (filterType || filterComponent)
        {
            const std::string target = filterComponent ? *filterComponent : *filterType;
            const std::string targetLower = ToLowerAscii(target);
            const auto& rootObj = schemaDoc.get_object();
            if (const BridgeJsonValue* typesVal = BridgeJson::Find(rootObj, "types"); typesVal && typesVal->is_array())
            {
                for (const auto& typeItem : typesVal->get_array())
                {
                    if (!typeItem.is_object()) continue;
                    const auto& typeObj = typeItem.get_object();
                    const auto qName = BridgeJson::GetString(typeObj, "qualifiedName");
                    const auto sName = BridgeJson::GetString(typeObj, "name");
                    if ((qName && ToLowerAscii(*qName) == targetLower) ||
                        (sName && ToLowerAscii(*sName) == targetLower))
                    {
                        BridgeJsonObject out;
                        out["schemaPath"] = BridgeJson::String(Engine::Unicode::WideToUtf8(schemaPath.wstring()));
                        out["type"] = typeItem;
                        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(out)));
                    }
                }
            }
            return BridgeRpcResponse::Fail("TYPE_NOT_FOUND", "Type '" + target + "' was not found in engine-schema.json.");
        }

        if (query && !query->empty())
        {
            const std::string needle = ToLowerAscii(*query);
            BridgeJsonArray matches;
            const auto& rootObj = schemaDoc.get_object();
            if (const BridgeJsonValue* typesVal = BridgeJson::Find(rootObj, "types"); typesVal && typesVal->is_array())
            {
                for (const auto& typeItem : typesVal->get_array())
                {
                    if (!typeItem.is_object()) continue;
                    const auto& typeObj = typeItem.get_object();
                    const auto qName = BridgeJson::GetString(typeObj, "qualifiedName");
                    if (qName && ToLowerAscii(*qName).find(needle) != std::string::npos)
                    {
                        matches.push_back(typeItem);
                    }
                }
            }
            BridgeJsonObject out;
            out["schemaPath"] = BridgeJson::String(Engine::Unicode::WideToUtf8(schemaPath.wstring()));
            out["count"] = BridgeJson::Uint(matches.size());
            out["matches"] = BridgeJson::Array(std::move(matches));
            return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(out)));
        }

        // 필터가 없으면 컨텍스트 폭증을 막기 위해 요약(컴포넌트 이름 목록 + 개수) 반환
        BridgeJsonArray componentNames;
        const auto& rootObj = schemaDoc.get_object();
        std::size_t totalTypes = 0;
        std::size_t totalEnums = 0;
        if (const BridgeJsonValue* typesVal = BridgeJson::Find(rootObj, "types"); typesVal && typesVal->is_array())
        {
            totalTypes = typesVal->get_array().size();
            for (const auto& typeItem : typesVal->get_array())
            {
                if (!typeItem.is_object()) continue;
                const auto& typeObj = typeItem.get_object();
                if (BridgeJson::GetBool(typeObj, "isComponent").value_or(false))
                {
                    if (const auto qName = BridgeJson::GetString(typeObj, "qualifiedName"))
                        componentNames.push_back(BridgeJson::String(*qName));
                }
            }
        }
        if (const BridgeJsonValue* enumsVal = BridgeJson::Find(rootObj, "enums"); enumsVal && enumsVal->is_array())
        {
            totalEnums = enumsVal->get_array().size();
        }

        BridgeJsonObject out;
        out["schemaPath"] = BridgeJson::String(Engine::Unicode::WideToUtf8(schemaPath.wstring()));
        out["typeCount"] = BridgeJson::Uint(totalTypes);
        out["enumCount"] = BridgeJson::Uint(totalEnums);
        out["componentCount"] = BridgeJson::Uint(componentNames.size());
        out["components"] = BridgeJson::Array(std::move(componentNames));
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(out)));
    }

    BridgeRpcResponse EditorBridgeService::HandleAssetsList(const BridgeJsonObject& params)
    {
        const std::filesystem::path assetRoot = Engine::PlatformPath::Normalize(Engine::PlatformPath::GetProjectAssetRoot());
        std::filesystem::path scanRoot = assetRoot;

        if (const auto subdir = BridgeJson::GetString(params, "subdir"); subdir && !subdir->empty())
        {
            if (!ResolveProjectSafePath(assetRoot, *subdir, scanRoot))
            {
                return BridgeRpcResponse::Fail("PATH_OUTSIDE_PROJECT", "Requested subdir escapes the project Assets directory.");
            }
        }

        const auto extensionFilter = BridgeJson::GetString(params, "extension");
        const std::string extLower = extensionFilter ? ToLowerAscii(*extensionFilter) : "";
        const auto query = BridgeJson::GetString(params, "query");
        const std::string queryLower = query ? ToLowerAscii(*query) : "";
        std::size_t limit = 200;
        if (const auto reqLimit = BridgeJson::GetUint64(params, "limit"))
        {
            limit = static_cast<std::size_t>(std::clamp<std::uint64_t>(*reqLimit, 1, 1000));
        }

        std::error_code ec;
        if (!std::filesystem::exists(scanRoot, ec) || ec)
        {
            return BridgeRpcResponse::Fail("DIRECTORY_NOT_FOUND", "Requested assets directory does not exist.");
        }

        struct AssetItem
        {
            std::string Uri;
            std::string RelativePath;
            std::uint64_t SizeBytes = 0;
        };
        std::vector<AssetItem> items;
        bool truncated = false;

        for (auto it = std::filesystem::recursive_directory_iterator(scanRoot, std::filesystem::directory_options::skip_permission_denied, ec);
             !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec))
        {
            if (!it->is_regular_file(ec) || ec) continue;
            const std::filesystem::path rel = std::filesystem::relative(it->path(), assetRoot, ec);
            if (ec) continue;

            const std::string relUtf8 = NormalizeSlashes(Engine::Unicode::WideToUtf8(rel.wstring()));
            if (!extLower.empty())
            {
                const std::string relLower = ToLowerAscii(relUtf8);
                if (!relLower.ends_with(extLower)) continue;
            }
            if (!queryLower.empty())
            {
                if (ToLowerAscii(relUtf8).find(queryLower) == std::string::npos) continue;
            }

            if (items.size() >= limit)
            {
                truncated = true;
                break;
            }

            const auto size = it->file_size(ec);
            items.push_back({ "Project://" + relUtf8, relUtf8, ec ? 0ULL : static_cast<std::uint64_t>(size) });
        }

        std::sort(items.begin(), items.end(), [](const AssetItem& a, const AssetItem& b)
        {
            return a.RelativePath < b.RelativePath;
        });

        BridgeJsonArray arr;
        arr.reserve(items.size());
        for (auto& item : items)
        {
            BridgeJsonObject obj;
            obj["uri"] = BridgeJson::String(std::move(item.Uri));
            obj["relativePath"] = BridgeJson::String(std::move(item.RelativePath));
            obj["sizeBytes"] = BridgeJson::Uint(item.SizeBytes);
            arr.push_back(BridgeJson::Object(std::move(obj)));
        }

        BridgeJsonObject result;
        result["count"] = BridgeJson::Uint(arr.size());
        result["truncated"] = BridgeJson::Bool(truncated);
        result["assets"] = BridgeJson::Array(std::move(arr));
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleSceneGetHierarchy(const BridgeJsonObject& params)
    {
        if (IsSceneLoadingNow())
            return BridgeRpcResponse::Fail("BUSY_SCENE_LOADING", "A scene is currently loading.");
        if (!SceneManager::IsCreated())
            return BridgeRpcResponse::Fail("NO_ACTIVE_SCENE", "SceneManager is not initialized.");

        auto* scene = SceneManager::Get().GetCurrentScene();
        if (!scene)
            return BridgeRpcResponse::Fail("NO_ACTIVE_SCENE", "No active scene is open.");

        const auto& world = scene->GetRegistry();
        const auto& registry = Engine::ReflectionRegistry::Get();

        const auto nameFilter = BridgeJson::GetString(params, "nameContains");
        const std::string nameFilterLower = nameFilter ? ToLowerAscii(*nameFilter) : "";
        const auto parentFilter = BridgeJson::GetUint64(params, "parentId");

        std::vector<const Engine::ComponentReflectionEntry*> sortedComponents;
        for (const auto& entry : registry.GetComponentEntries())
        {
            if (entry.ReflectionType != nullptr && entry.Has != nullptr)
                sortedComponents.push_back(&entry);
        }
        std::sort(sortedComponents.begin(), sortedComponents.end(), [](const auto* a, const auto* b)
        {
            return a->ReflectionType->QualifiedName < b->ReflectionType->QualifiedName;
        });

        const auto allEntities = CollectSortedEntities(*scene);
        BridgeJsonArray entitiesJson;

        for (const auto& [persistentId, handle] : allEntities)
        {
            std::string name;
            if (const auto* nameComp = world.try_get<Engine::NameComponent>(handle))
                name = Engine::Unicode::WideToUtf8(nameComp->name);

            std::uint64_t parentId = 0;
            BridgeJsonArray childrenIds;
            if (const auto* hierarchy = world.try_get<Engine::HierarchyComponent>(handle))
            {
                if (hierarchy->parent != entt::null && world.valid(hierarchy->parent))
                {
                    if (const auto* pid = world.try_get<Engine::IDComponent>(hierarchy->parent))
                        parentId = pid->id;
                }
                for (const entt::entity child : hierarchy->children)
                {
                    if (world.valid(child))
                    {
                        if (const auto* cid = world.try_get<Engine::IDComponent>(child))
                            childrenIds.push_back(BridgeJson::Uint(cid->id));
                    }
                }
            }

            if (parentFilter.has_value() && parentId != *parentFilter) continue;
            if (!nameFilterLower.empty() && ToLowerAscii(name).find(nameFilterLower) == std::string::npos) continue;

            BridgeJsonArray compNames;
            for (const auto* entry : sortedComponents)
            {
                if (!entry->Has(world, handle)) continue;
                const std::string& typeName = entry->ReflectionType->QualifiedName;
                if (typeName == "Engine::IDComponent" || typeName == "Engine::HierarchyComponent") continue;
                compNames.push_back(BridgeJson::String(typeName));
            }

            BridgeJsonObject entityObj;
            entityObj["id"] = BridgeJson::Uint(persistentId);
            entityObj["name"] = BridgeJson::String(std::move(name));
            entityObj["parentId"] = BridgeJson::Uint(parentId);
            entityObj["children"] = BridgeJson::Array(std::move(childrenIds));
            entityObj["components"] = BridgeJson::Array(std::move(compNames));
            entitiesJson.push_back(BridgeJson::Object(std::move(entityObj)));
        }

        BridgeJsonObject result;
        result["sceneName"] = BridgeJson::String(Engine::Unicode::WideToUtf8(scene->GetName()));
        if (auto* doc = Application::Get().GetSceneDocument())
            result["scenePath"] = BridgeJson::String(Engine::Unicode::WideToUtf8(doc->GetPath().wstring()));
        result["entityCount"] = BridgeJson::Uint(allEntities.size());
        result["returnedCount"] = BridgeJson::Uint(entitiesJson.size());
        result["entities"] = BridgeJson::Array(std::move(entitiesJson));
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleSceneInspectEntity(const BridgeJsonObject& params)
    {
        if (IsSceneLoadingNow())
            return BridgeRpcResponse::Fail("BUSY_SCENE_LOADING", "A scene is currently loading.");
        if (!SceneManager::IsCreated())
            return BridgeRpcResponse::Fail("NO_ACTIVE_SCENE", "SceneManager is not initialized.");

        auto* scene = SceneManager::Get().GetCurrentScene();
        if (!scene)
            return BridgeRpcResponse::Fail("NO_ACTIVE_SCENE", "No active scene is open.");

        const auto entityId = BridgeJson::GetUint64(params, "entityId");
        if (!entityId || *entityId == 0)
            return BridgeRpcResponse::Fail("MISSING_FIELD", "scene.inspect_entity requires non-zero 'entityId'.");

        Engine::Entity* entity = scene->FindEntityById(*entityId);
        if (!entity)
            return BridgeRpcResponse::Fail("ENTITY_NOT_FOUND", "Entity " + std::to_string(*entityId) + " was not found.");

        const auto& world = scene->GetRegistry();
        const entt::entity handle = entity->GetEntityHandle();
        const auto& registry = Engine::ReflectionRegistry::Get();

        std::vector<const Engine::ComponentReflectionEntry*> sortedComponents;
        for (const auto& entry : registry.GetComponentEntries())
        {
            if (entry.ReflectionType != nullptr && entry.Has != nullptr)
                sortedComponents.push_back(&entry);
        }
        std::sort(sortedComponents.begin(), sortedComponents.end(), [](const auto* a, const auto* b)
        {
            return a->ReflectionType->QualifiedName < b->ReflectionType->QualifiedName;
        });

        BridgeJsonObject entityObj;
        entityObj["id"] = BridgeJson::Uint(*entityId);
        if (const auto* nameComp = world.try_get<Engine::NameComponent>(handle))
            entityObj["name"] = BridgeJson::String(Engine::Unicode::WideToUtf8(nameComp->name));
        else
            entityObj["name"] = BridgeJson::String("");

        std::uint64_t parentId = 0;
        BridgeJsonArray childrenIds;
        if (const auto* hierarchy = world.try_get<Engine::HierarchyComponent>(handle))
        {
            if (hierarchy->parent != entt::null && world.valid(hierarchy->parent))
            {
                if (const auto* pid = world.try_get<Engine::IDComponent>(hierarchy->parent))
                    parentId = pid->id;
            }
            for (const entt::entity child : hierarchy->children)
            {
                if (world.valid(child))
                {
                    if (const auto* cid = world.try_get<Engine::IDComponent>(child))
                        childrenIds.push_back(BridgeJson::Uint(cid->id));
                }
            }
        }
        entityObj["parentId"] = BridgeJson::Uint(parentId);
        entityObj["children"] = BridgeJson::Array(std::move(childrenIds));

        BridgeJsonArray components;
        for (const auto* entry : sortedComponents)
        {
            if (!entry->Has(world, handle)) continue;
            const std::string& typeName = entry->ReflectionType->QualifiedName;
            if (typeName == "Engine::IDComponent" || typeName == "Engine::HierarchyComponent") continue;

            BridgeJsonObject compObj;
            compObj["type"] = BridgeJson::String(typeName);
            compObj["enabled"] = BridgeJson::Bool(entry->IsEnabled(world, handle));

            BridgeJsonValue data;
            std::string err;
            if (SerializeComponentData(*entry, world, handle, data, err))
                compObj["data"] = std::move(data);
            else
                compObj["error"] = BridgeJson::String(std::move(err));
            components.push_back(BridgeJson::Object(std::move(compObj)));
        }
        entityObj["components"] = BridgeJson::Array(std::move(components));
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(entityObj)));
    }

    BridgeRpcResponse EditorBridgeService::HandleSceneValidate()
    {
        if (IsSceneLoadingNow())
            return BridgeRpcResponse::Fail("BUSY_SCENE_LOADING", "A scene is currently loading.");
        if (!SceneManager::IsCreated())
            return BridgeRpcResponse::Fail("NO_ACTIVE_SCENE", "SceneManager is not initialized.");

        auto* scene = SceneManager::Get().GetCurrentScene();
        if (!scene)
            return BridgeRpcResponse::Fail("NO_ACTIVE_SCENE", "No active scene is open.");

        BridgeJsonArray diagnostics;
        archive::JsonArchive writer;
        const auto writeResult = scene->WriteArchive(writer);
        if (!writeResult)
        {
            BridgeJsonObject diag;
            diag["severity"] = BridgeJson::String("error");
            diag["code"] = BridgeJson::String(ArchiveErrorCodeToString(writeResult.Code));
            diag["field"] = BridgeJson::String(writeResult.Field);
            diag["message"] = BridgeJson::String("Active scene failed WriteArchive validation.");
            diagnostics.push_back(BridgeJson::Object(std::move(diag)));
        }

        const std::size_t missingCount = ImGuiManager::IsCreated()
            ? ImGuiManager::Get().GetUnresolvedMissingResourceCount()
            : 0;
        if (missingCount > 0)
        {
            BridgeJsonObject diag;
            diag["severity"] = BridgeJson::String("error");
            diag["code"] = BridgeJson::String("UNRESOLVED_MISSING_RESOURCES");
            diag["message"] = BridgeJson::String("Active scene has " + std::to_string(missingCount) + " unresolved missing resource reference(s).");
            diagnostics.push_back(BridgeJson::Object(std::move(diag)));
        }

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(diagnostics.empty());
        result["sceneName"] = BridgeJson::String(Engine::Unicode::WideToUtf8(scene->GetName()));
        result["entityCount"] = BridgeJson::Uint(CollectSortedEntities(*scene).size());
        result["unresolvedMissingResources"] = BridgeJson::Uint(missingCount);
        result["diagnostics"] = BridgeJson::Array(std::move(diagnostics));
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleSceneMutationSingle(const std::string& opName, const BridgeJsonObject& params)
    {
        Engine::Scene* scene = nullptr;
        SceneEditHistory* history = nullptr;
        if (auto gateError = CheckSceneEditGates(scene, history))
            return *gateError;

        SceneEditSnapshot before = SceneEditSnapshot::Capture(*scene);
        if (!before)
            return BridgeRpcResponse::Fail("SNAPSHOT_CAPTURE_FAILED", "Could not capture Undo snapshot before scene edit.");

        std::unordered_map<std::string, std::uint64_t> refMap;
        BridgeJsonObject createdRefs;
        std::vector<entt::entity> touchedEntities;

        const MutationOpResult opRes = ApplySingleSceneOp(*scene, opName, params, refMap, createdRefs, touchedEntities);
        if (!opRes.Succeeded)
        {
            before.Restore();
            return BridgeRpcResponse::Fail(opRes.ErrorCode, opRes.ErrorMessage, -32000, opRes.ExtraData);
        }

        for (const entt::entity handle : touchedEntities)
        {
            RefreshEditedEntityCaches(*scene, handle);
        }
        Engine::TransformSystem::UpdateHierarchy(scene->GetRegistry());
        scene->UpdateHierarchyFlags();

        SceneEditSnapshot after = SceneEditSnapshot::Capture(*scene);
        if (!after)
        {
            before.Restore();
            return BridgeRpcResponse::Fail("SNAPSHOT_CAPTURE_FAILED", "Could not capture Undo snapshot after scene edit; rolled back.");
        }

        const std::string label = BridgeJson::GetString(params, "label").value_or("AI Bridge: " + opName);
        history->Record(std::move(before), std::move(after), label);

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["op"] = BridgeJson::String(opName);
        if (opRes.CreatedEntityId != 0)
            result["entityId"] = BridgeJson::Uint(opRes.CreatedEntityId);
        result["entityCount"] = BridgeJson::Uint(CollectSortedEntities(*scene).size());
        result["canUndo"] = BridgeJson::Bool(history->CanUndo());
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleSceneBatch(const BridgeJsonObject& params)
    {
        Engine::Scene* scene = nullptr;
        SceneEditHistory* history = nullptr;
        if (auto gateError = CheckSceneEditGates(scene, history))
            return *gateError;

        const BridgeJsonValue* opsVal = BridgeJson::Find(params, "ops");
        if (opsVal == nullptr || !opsVal->is_array())
            return BridgeRpcResponse::Fail("MISSING_FIELD", "scene.batch requires array field 'ops'.");

        const auto& opsArray = opsVal->get_array();
        if (opsArray.empty())
            return BridgeRpcResponse::Fail("INVALID_VALUE", "scene.batch 'ops' array must not be empty.");

        SceneEditSnapshot before = SceneEditSnapshot::Capture(*scene);
        if (!before)
            return BridgeRpcResponse::Fail("SNAPSHOT_CAPTURE_FAILED", "Could not capture Undo snapshot before batch edit.");

        std::unordered_map<std::string, std::uint64_t> refMap;
        BridgeJsonObject createdRefs;
        std::vector<entt::entity> touchedEntities;

        for (std::size_t i = 0; i < opsArray.size(); ++i)
        {
            if (!opsArray[i].is_object())
            {
                before.Restore();
                BridgeJsonObject extra;
                extra["opIndex"] = BridgeJson::Uint(i);
                return BridgeRpcResponse::Fail("INVALID_OP", "Each batch op must be a JSON object.", -32000, std::move(extra));
            }

            const auto& opObj = opsArray[i].get_object();
            const auto opName = BridgeJson::GetString(opObj, "op");
            if (!opName || opName->empty())
            {
                before.Restore();
                BridgeJsonObject extra;
                extra["opIndex"] = BridgeJson::Uint(i);
                return BridgeRpcResponse::Fail("MISSING_FIELD", "Batch op is missing string field 'op'.", -32000, std::move(extra));
            }

            MutationOpResult opRes = ApplySingleSceneOp(*scene, *opName, opObj, refMap, createdRefs, touchedEntities);
            if (!opRes.Succeeded)
            {
                before.Restore();
                opRes.ExtraData["opIndex"] = BridgeJson::Uint(i);
                return BridgeRpcResponse::Fail(opRes.ErrorCode, opRes.ErrorMessage, -32000, std::move(opRes.ExtraData));
            }
        }

        for (const entt::entity handle : touchedEntities)
        {
            RefreshEditedEntityCaches(*scene, handle);
        }
        Engine::TransformSystem::UpdateHierarchy(scene->GetRegistry());
        scene->UpdateHierarchyFlags();

        SceneEditSnapshot after = SceneEditSnapshot::Capture(*scene);
        if (!after)
        {
            before.Restore();
            return BridgeRpcResponse::Fail("SNAPSHOT_CAPTURE_FAILED", "Could not capture Undo snapshot after batch edit; rolled back.");
        }

        const std::string label = BridgeJson::GetString(params, "label").value_or("AI Bridge: batch");
        history->Record(std::move(before), std::move(after), label);

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["appliedOps"] = BridgeJson::Uint(opsArray.size());
        result["entityCount"] = BridgeJson::Uint(CollectSortedEntities(*scene).size());
        result["createdEntities"] = BridgeJson::Object(std::move(createdRefs));
        result["canUndo"] = BridgeJson::Bool(history->CanUndo());
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleSceneSave(const BridgeJsonObject& params)
    {
        if (IsSceneLoadingNow())
            return BridgeRpcResponse::Fail("BUSY_SCENE_LOADING", "A scene is currently loading.");
        if (IsHotReloadingNow())
            return BridgeRpcResponse::Fail("BUSY_HOT_RELOAD", "GameModule hot reload is in progress.");
        if (PIEManager::IsCreated() && !PIEManager::Get().IsEditing())
            return BridgeRpcResponse::Fail("PIE_ACTIVE", "Cannot save scene while Play In Editor is active.");

        auto* doc = Application::Get().GetSceneDocument();
        if (!doc)
            return BridgeRpcResponse::Fail("NO_ACTIVE_SCENE", "No active scene document.");
        if (!doc->CanSave())
            return BridgeRpcResponse::Fail("CANNOT_SAVE", "Active scene document is currently not saveable.");

        std::filesystem::path targetPath;
        if (const auto requestedPath = BridgeJson::GetString(params, "path"); requestedPath && !requestedPath->empty())
        {
            if (!ResolveProjectSafePath(m_ActiveProjectRoot, *requestedPath, targetPath))
                return BridgeRpcResponse::Fail("PATH_OUTSIDE_PROJECT", "Save path must stay inside the active project root.");
        }
        else
        {
            targetPath = doc->GetPath();
            if (targetPath.empty())
                return BridgeRpcResponse::Fail("MISSING_FIELD", "Active scene has no path yet; provide 'path' inside the project.");
        }

        const Engine::EResult saveRes = doc->SaveTo(targetPath);
        if (saveRes != Engine::EResult::Success)
            return BridgeRpcResponse::Fail("SCENE_SAVE_FAILED", "SceneDocument::SaveTo failed.");

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["path"] = BridgeJson::String(Engine::Unicode::WideToUtf8(targetPath.wstring()));
        result["dirty"] = BridgeJson::Bool(doc->HasUnsavedChanges());
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleSceneOpen(const BridgeJsonObject& params)
    {
        if (!ImGuiManager::IsCreated())
            return BridgeRpcResponse::Fail("EDITOR_UI_UNAVAILABLE", "ImGuiManager is not initialized.");
        if (IsSceneLoadingNow())
            return BridgeRpcResponse::Fail("BUSY_SCENE_LOADING", "A scene is currently loading.");
        if (IsHotReloadingNow())
            return BridgeRpcResponse::Fail("BUSY_HOT_RELOAD", "GameModule hot reload is in progress.");
        if (PIEManager::IsCreated() && !PIEManager::Get().IsEditing())
            return BridgeRpcResponse::Fail("PIE_ACTIVE", "Cannot open a scene while Play In Editor is active.");
        // 변경이 남아 있으면 에디터가 저장 확인 모달을 띄워 요청이 사람 입력을 기다리게 되므로 먼저 거절한다.
        if (const auto* doc = Application::Get().GetSceneDocument(); doc && doc->HasUnsavedChanges())
            return BridgeRpcResponse::Fail("SCENE_DIRTY", "Active scene has unsaved changes; save_scene first or discard them in the Editor.");

        const auto requestedPath = BridgeJson::GetString(params, "path");
        if (!requestedPath || requestedPath->empty())
            return BridgeRpcResponse::Fail("MISSING_FIELD", "scene.open requires string field 'path'.");

        // Project:// URI는 assets.list와 같이 프로젝트 Assets 폴더 기준, 그 밖의 상대 경로는 프로젝트 루트 기준이다.
        constexpr std::string_view projectScheme = "Project://";
        const bool isProjectUri = requestedPath->starts_with(projectScheme);
        const std::filesystem::path root = isProjectUri
            ? Engine::PlatformPath::Normalize(Engine::PlatformPath::GetProjectAssetRoot()) : m_ActiveProjectRoot;
        const std::string_view relative = isProjectUri ? std::string_view(*requestedPath).substr(projectScheme.size()) : std::string_view(*requestedPath);

        std::filesystem::path scenePath;
        if (!ResolveProjectSafePath(root, relative, scenePath))
            return BridgeRpcResponse::Fail("PATH_OUTSIDE_PROJECT", "Scene path must stay inside the active project.");
        if (!ToLowerAscii(Engine::Unicode::WideToUtf8(scenePath.filename().wstring())).ends_with(".bamscene.json"))
            return BridgeRpcResponse::Fail("INVALID_VALUE", "Scene path must end with .bamscene.json.");
        std::error_code ec;
        if (!std::filesystem::is_regular_file(scenePath, ec))
            return BridgeRpcResponse::Fail("FILE_NOT_FOUND", "Scene file does not exist: " + Engine::Unicode::WideToUtf8(scenePath.wstring()));

        if (!ImGuiManager::Get().RequestOpenScene(scenePath))
            return BridgeRpcResponse::Fail("SCENE_OPEN_FAILED", "The Editor rejected the scene open request.");

        // 로딩은 비동기다. 호출자는 editor.get_state의 sceneLoading이 false가 될 때까지 기다린다.
        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["path"] = BridgeJson::String(Engine::Unicode::WideToUtf8(scenePath.wstring()));
        result["sceneLoading"] = BridgeJson::Bool(IsSceneLoadingNow());
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleViewportSetCamera(const BridgeJsonObject& params)
    {
        if (IsSceneLoadingNow())
            return BridgeRpcResponse::Fail("BUSY_SCENE_LOADING", "A scene is currently loading.");
        auto* viewport = SceneViewportPanel::GetActiveSceneViewport();
        if (!viewport)
            return BridgeRpcResponse::Fail("VIEWPORT_NOT_FOUND", "No active Scene Viewport.");

        bool invalid = false;
        std::optional<Engine::vec3> target = GetVec3(params, "target", invalid);
        const std::optional<Engine::vec3> position = GetVec3(params, "position", invalid);
        const std::optional<Engine::vec3> offset = GetVec3(params, "offset", invalid);
        if (invalid)
            return BridgeRpcResponse::Fail("INVALID_VALUE", "'target', 'position' and 'offset' must be [x, y, z] finite number arrays.");

        // entityId가 있으면 현재 씬(PIE 중이면 PIE 씬)의 월드 위치를 바라본다. 움직이는 물체를 따라가며 찍을 때 쓴다.
        if (const auto entityId = BridgeJson::GetUint64(params, "entityId"))
        {
            auto* scene = SceneManager::IsCreated() ? SceneManager::Get().GetCurrentScene() : nullptr;
            Engine::Entity* entity = scene ? scene->FindEntityById(*entityId) : nullptr;
            if (!entity)
                return BridgeRpcResponse::Fail("ENTITY_NOT_FOUND", "Entity " + std::to_string(*entityId) + " was not found.");
            const auto* world = scene->GetRegistry().try_get<Engine::WorldTransformComponent>(entity->GetEntityHandle());
            if (!world)
                return BridgeRpcResponse::Fail("INVALID_VALUE", "Entity has no WorldTransformComponent.");
            target = Engine::vec3(world->worldMatrix[3]);
        }
        if (!target)
            return BridgeRpcResponse::Fail("MISSING_FIELD", "viewport.set_camera requires 'target' [x, y, z] or 'entityId'.");

        // position(절대) > offset(target 기준) > 기본값(target 뒤 위 45도, 10 m) 순서로 카메라 위치를 정한다.
        const Engine::vec3 cameraPosition = position ? *position : *target + (offset ? *offset : Engine::vec3(0.0f, 7.0f, 7.0f));
        if (!viewport->LookAtWorldPoint(cameraPosition, *target))
            return BridgeRpcResponse::Fail("INVALID_VALUE", "Camera position must differ from target and the editor camera must exist.");

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["position"] = Vec3ToJson(cameraPosition);
        result["target"] = Vec3ToJson(*target);
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleViewportCapture(const BridgeJsonObject& params)
    {
        if (!ImGuiManager::IsCreated())
            return BridgeRpcResponse::Fail("EDITOR_UI_UNAVAILABLE", "ImGuiManager is not initialized.");

        const std::string view = ToLowerAscii(BridgeJson::GetString(params, "view").value_or("scene"));
        BaseViewportPanel* viewport = nullptr;
        if (view == "scene")
        {
            viewport = SceneViewportPanel::GetActiveSceneViewport();
            if (!viewport)
                viewport = dynamic_cast<BaseViewportPanel*>(ImGuiManager::Get().GetImGuiPanel(L"Scene Viewport"));
        }
        else if (view == "game")
        {
            viewport = dynamic_cast<BaseViewportPanel*>(ImGuiManager::Get().GetImGuiPanel(L"Game View"));
        }
        else
        {
            return BridgeRpcResponse::Fail("INVALID_VALUE", "viewport.capture 'view' must be 'scene' or 'game'.");
        }

        if (!viewport)
            return BridgeRpcResponse::Fail("VIEWPORT_NOT_FOUND", "Requested viewport panel '" + view + "' is not available.");

        std::filesystem::path outputPath;
        if (const auto requestedPath = BridgeJson::GetString(params, "path"); requestedPath && !requestedPath->empty())
        {
            if (!ResolveProjectSafePath(m_ActiveProjectRoot, *requestedPath, outputPath))
                return BridgeRpcResponse::Fail("PATH_OUTSIDE_PROJECT", "Screenshot output path must stay inside the active project root.");
        }
        else
        {
            const std::wstring filename = view == "game" ? L"bridge_game.png" : L"bridge_scene.png";
            outputPath = m_ActiveProjectRoot / L"Saved" / L"Screenshots" / filename;
        }

        const Engine::TexturePngCaptureResult capture = viewport->CaptureToPath(outputPath, true);
        if (!capture.Succeeded())
        {
            return BridgeRpcResponse::Fail("CAPTURE_FAILED",
                capture.Error.empty() ? "Viewport PNG capture failed." : capture.Error);
        }

        std::error_code ec;
        const std::uint64_t fileBytes = std::filesystem::file_size(outputPath, ec);

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["view"] = BridgeJson::String(view);
        result["path"] = BridgeJson::String(Engine::Unicode::WideToUtf8(outputPath.wstring()));
        result["width"] = BridgeJson::Uint(capture.Width);
        result["height"] = BridgeJson::Uint(capture.Height);
        result["bytes"] = BridgeJson::Uint(ec ? 0ULL : fileBytes);
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandlePieControl(const BridgeJsonObject& params)
    {
        if (!PIEManager::IsCreated())
            return BridgeRpcResponse::Fail("PIE_UNAVAILABLE", "PIEManager is not initialized.");
        if (IsSceneLoadingNow())
            return BridgeRpcResponse::Fail("BUSY_SCENE_LOADING", "Cannot control PIE while a scene is loading.");
        if (IsHotReloadingNow())
            return BridgeRpcResponse::Fail("BUSY_HOT_RELOAD", "Cannot control PIE while hot reload is in progress.");

        const auto actionOpt = BridgeJson::GetString(params, "action");
        if (!actionOpt || actionOpt->empty())
            return BridgeRpcResponse::Fail("MISSING_FIELD", "pie.control requires string field 'action' (play|stop|pause|resume|step).");

        const std::string action = ToLowerAscii(*actionOpt);
        auto& pie = PIEManager::Get();

        if (action == "play")
        {
            if (pie.IsEditing())
                pie.StartPlay();
            else if (pie.IsPaused())
                pie.Resume();
        }
        else if (action == "stop")
        {
            if (!pie.IsEditing())
                pie.Stop();
        }
        else if (action == "pause")
        {
            if (!pie.IsPlaying())
                return BridgeRpcResponse::Fail("INVALID_PIE_STATE", "Cannot pause unless PIE is currently playing.");
            pie.Pause();
        }
        else if (action == "resume")
        {
            if (!pie.IsPaused())
                return BridgeRpcResponse::Fail("INVALID_PIE_STATE", "Cannot resume unless PIE is currently paused.");
            pie.Resume();
        }
        else if (action == "step")
        {
            if (!pie.IsPaused())
                return BridgeRpcResponse::Fail("INVALID_PIE_STATE", "Single-step requires PIE to be paused.");
            pie.RequestSingleStep();
        }
        else
        {
            return BridgeRpcResponse::Fail("INVALID_VALUE", "Unsupported PIE action '" + *actionOpt + "'.");
        }

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["action"] = BridgeJson::String(action);
        result["playState"] = BridgeJson::String(PlayStateToString(pie.GetState()));
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }
}
