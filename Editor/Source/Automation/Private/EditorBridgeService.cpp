#include "EditorBridgeService.h"
#include "EditorBridgeTelemetry.h"
#include "Functions.h"

#include "Application.h"
#include "AssetHotReloadManager.h"
#include "EditorCameraController.h"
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
#include "SelectionManager.h"
#include "ShaderHotReloadManager.h"

#include "ColliderComponent.h"
#include "Entity.h"
#include "HierarchyComponent.h"
#include "IDComponent.h"
#include "InputManager.h"
#include "Logger.h"
#include "Mesh.h"
#include "NameComponent.h"
#include "PhysicsComponent.h"
#include "PhysicsSystem.h"
#include "PlatformPath.h"
#include "PrefabFile.h"
#include "RectTransformComponent.h"
#include "ReflectionRegistry.h"
#include "RenderComponents.h"
#include "Renderer.h"
#include "RenderPassManager.h"
#include "PostProcessPipeline.h"
#include "RHI.h"
#include "Scene.h"
#include "SceneManager.h"
#include "LandscapeComponent.h"
#include "TerrainComponent.h"
#include "TerrainUtility.h"
#include "TimeManager.h"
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
            const std::string lower = Engine::ToLowerAscii(text);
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

        BridgeJsonValue MakeDouble(double value)
        {
            BridgeJsonValue number;
            number.data = value;
            return number;
        }

        std::optional<double> GetFiniteNumber(const BridgeJsonObject& params, std::string_view key, bool& outInvalid)
        {
            const BridgeJsonValue* value = BridgeJson::Find(params, key);
            if (!value) return std::nullopt;
            const auto number = GetNumberValue(*value);
            if (!number || !std::isfinite(*number))
            {
                outInvalid = true;
                return std::nullopt;
            }
            return *number;
        }

        const char* TerrainAttributeToString(Engine::ETerrainAttribute attribute)
        {
            switch (attribute)
            {
            case Engine::ETerrainAttribute::None: return "None";
            case Engine::ETerrainAttribute::Blocked: return "Blocked";
            case Engine::ETerrainAttribute::Water: return "Water";
            case Engine::ETerrainAttribute::Hole: return "Hole";
            default: return "Unknown";
            }
        }

        std::optional<Engine::ETerrainBrushMode> ParseTerrainBrushMode(std::string_view modeText)
        {
            const std::string lower = Engine::ToLowerAscii(modeText);
            if (lower == "raise") return Engine::ETerrainBrushMode::Raise;
            if (lower == "lower") return Engine::ETerrainBrushMode::Lower;
            if (lower == "smooth") return Engine::ETerrainBrushMode::Smooth;
            if (lower == "flatten") return Engine::ETerrainBrushMode::Flatten;
            if (lower == "noise") return Engine::ETerrainBrushMode::Noise;
            if (lower == "terrace") return Engine::ETerrainBrushMode::Terrace;
            if (lower == "erode") return Engine::ETerrainBrushMode::Erode;
            if (lower == "pinch") return Engine::ETerrainBrushMode::Pinch;
            if (lower == "clay") return Engine::ETerrainBrushMode::Clay;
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

        std::optional<Engine::vec2> GetVec2(const BridgeJsonObject& params, std::string_view key, bool& outInvalid)
        {
            const BridgeJsonValue* value = BridgeJson::Find(params, key);
            if (!value) return std::nullopt;
            const auto* items = value->get_if<BridgeJsonArray>();
            Engine::vec2 out(0.0f);
            bool valid = items && items->size() == 2;
            for (std::size_t i = 0; valid && i < 2; ++i)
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

        const char* ChannelViewToString(EViewportChannelView view)
        {
            switch (view)
            {
            case EViewportChannelView::R: return "r";
            case EViewportChannelView::G: return "g";
            case EViewportChannelView::B: return "b";
            case EViewportChannelView::A: return "a";
            case EViewportChannelView::RGB: return "rgb";
            case EViewportChannelView::RGBA: return "rgba";
            case EViewportChannelView::None: return "none";
            default: return "rgba";
            }
        }

        std::optional<EViewportChannelView> ParseChannelView(std::string_view text)
        {
            const std::string lower = Engine::ToLowerAscii(text);
            if (lower == "rgba") return EViewportChannelView::RGBA;
            if (lower == "rgb") return EViewportChannelView::RGB;
            if (lower == "r") return EViewportChannelView::R;
            if (lower == "g") return EViewportChannelView::G;
            if (lower == "b") return EViewportChannelView::B;
            if (lower == "a") return EViewportChannelView::A;
            return std::nullopt;
        }

        Engine::EMouseButton ParseMouseButton(std::string_view text)
        {
            const std::string lower = Engine::ToLowerAscii(text);
            if (lower == "left") return Engine::EMouseButton::Left;
            if (lower == "right") return Engine::EMouseButton::Right;
            if (lower == "middle") return Engine::EMouseButton::Middle;
            if (lower == "x1") return Engine::EMouseButton::X1;
            if (lower == "x2") return Engine::EMouseButton::X2;
            return Engine::EMouseButton::Count;
        }

        bool ComputeLocalColliderBounds(const Engine::ColliderComponent& collider, Engine::BoundingBox& outLocalBox)
        {
            const Engine::vec3 offset = collider.GetOffset();
            return std::visit([&](const auto& shape) -> bool
            {
                using ShapeT = std::decay_t<decltype(shape)>;
                if constexpr (std::is_same_v<ShapeT, Engine::BoxShape>)
                {
                    if (!shape.HasValidParameters()) return false;
                    const Engine::vec3 half = shape.Size * 0.5f;
                    outLocalBox = Engine::BoundingBox(offset - half, offset + half);
                    return outLocalBox.IsValid();
                }
                else if constexpr (std::is_same_v<ShapeT, Engine::SphereShape>)
                {
                    if (!shape.HasValidParameters()) return false;
                    const Engine::vec3 ext(shape.Radius);
                    outLocalBox = Engine::BoundingBox(offset - ext, offset + ext);
                    return outLocalBox.IsValid();
                }
                else if constexpr (std::is_same_v<ShapeT, Engine::CapsuleShape>)
                {
                    if (!shape.HasValidParameters()) return false;
                    const Engine::vec3 ext(shape.Radius, shape.Height * 0.5f, shape.Radius);
                    outLocalBox = Engine::BoundingBox(offset - ext, offset + ext);
                    return outLocalBox.IsValid();
                }
                else if constexpr (std::is_same_v<ShapeT, Engine::MeshShape>)
                {
                    const Engine::Mesh* mesh = shape.MeshHandle.Get();
                    if (!mesh) return false;
                    outLocalBox = Engine::BoundingBox(mesh->GetMin() + offset, mesh->GetMax() + offset);
                    return outLocalBox.IsValid();
                }
                return false;
            }, collider.GetShape());
        }

        void MergeBoundingBox(Engine::BoundingBox& acc, bool& hasAcc, const Engine::BoundingBox& box)
        {
            if (!box.IsValid()) return;
            if (!hasAcc)
            {
                acc = box;
                hasAcc = true;
                return;
            }
            acc.min = glm::min(acc.min, box.min);
            acc.max = glm::max(acc.max, box.max);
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

        Engine::Entity ResolveTargetEntity(Engine::Scene& scene, const BridgeJsonObject& opObj,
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
                    return Engine::Entity::Null();
                }
                outId = iter->second;
            }
            else if (const auto idValue = BridgeJson::GetUint64(opObj, idKey))
            {
                outId = *idValue;
            }
            else if (allowZero)
            {
                return Engine::Entity::Null();
            }
            else
            {
                outCode = "MISSING_FIELD";
                outMessage = "Operation requires '" + std::string(idKey) + "' or '" + std::string(refKey) + "'.";
                return Engine::Entity::Null();
            }

            if (outId == 0)
            {
                if (allowZero) return Engine::Entity::Null();
                outCode = "INVALID_ENTITY";
                outMessage = "Entity ID must be non-zero.";
                return Engine::Entity::Null();
            }

            const Engine::Entity entity = scene.FindEntityById(outId);
            if (!entity)
            {
                outCode = "ENTITY_NOT_FOUND";
                outMessage = "Entity with persistent ID " + std::to_string(outId) + " was not found.";
                return Engine::Entity::Null();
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
                Engine::Entity parent{};
                std::uint64_t parentId = 0;
                if (BridgeJson::Find(opObj, "parentId") != nullptr || BridgeJson::Find(opObj, "parentRef") != nullptr)
                {
                    parent = ResolveTargetEntity(scene, opObj, "parentId", "parentRef", refMap, true,
                        parentId, res.ErrorCode, res.ErrorMessage);
                    if (!res.ErrorCode.empty()) return res;
                }

                const Engine::Entity created = scene.CreateEntity();
                const entt::entity handle = created.GetEntityHandle();
                const std::uint64_t newId = world.get<Engine::IDComponent>(handle).id;

                if (const auto name = BridgeJson::GetString(opObj, "name"))
                {
                    created.AddComponent<Engine::NameComponent>(Engine::Unicode::Utf8ToWide(*name));
                }

                if (parent)
                {
                    const entt::entity parentHandle = parent.GetEntityHandle();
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
                const Engine::Entity target = ResolveTargetEntity(scene, opObj, "entityId", "entityRef", refMap, false,
                    targetId, res.ErrorCode, res.ErrorMessage);
                if (!target) return res;

                if (!scene.DestroyEntity(target))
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
                const Engine::Entity target = ResolveTargetEntity(scene, opObj, "entityId", "entityRef", refMap, false,
                    targetId, res.ErrorCode, res.ErrorMessage);
                if (!target) return res;

                std::uint64_t newParentId = 0;
                const Engine::Entity newParent = ResolveTargetEntity(scene, opObj, "newParentId", "newParentRef", refMap, true,
                    newParentId, res.ErrorCode, res.ErrorMessage);
                if (!res.ErrorCode.empty()) return res;

                const auto reparent = scene.ReparentEntity(target, newParent);
                if (reparent != Engine::EntityReparentResult::Success &&
                    reparent != Engine::EntityReparentResult::Unchanged)
                {
                    res.ErrorCode = ReparentResultToCode(reparent);
                    res.ErrorMessage = "Reparenting entity " + std::to_string(targetId) + " failed.";
                    return res;
                }
                touchedEntities.push_back(target.GetEntityHandle());
                res.Succeeded = true;
                return res;
            }

            if (opName == "add_component")
            {
                std::uint64_t targetId = 0;
                const Engine::Entity target = ResolveTargetEntity(scene, opObj, "entityId", "entityRef", refMap, false,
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

                const entt::entity handle = target.GetEntityHandle();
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
                const Engine::Entity target = ResolveTargetEntity(scene, opObj, "entityId", "entityRef", refMap, false,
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

                const entt::entity handle = target.GetEntityHandle();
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
                const Engine::Entity target = ResolveTargetEntity(scene, opObj, "entityId", "entityRef", refMap, false,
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

                const entt::entity handle = target.GetEntityHandle();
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

                Engine::Entity parent{};
                std::uint64_t parentId = 0;
                if (BridgeJson::Find(opObj, "parentId") != nullptr || BridgeJson::Find(opObj, "parentRef") != nullptr)
                {
                    parent = ResolveTargetEntity(scene, opObj, "parentId", "parentRef", refMap, true,
                        parentId, res.ErrorCode, res.ErrorMessage);
                    if (!res.ErrorCode.empty()) return res;
                }

                archive::JsonArchive prefabReader;
                Engine::Entity instantiatedRoot{};
                const std::wstring wideUri = Engine::Unicode::Utf8ToWide(*uri);
                const auto result = Engine::PrefabFile::Instantiate(scene, prefabReader, wideUri, instantiatedRoot, parent);
                if (result != Engine::EResult::Success || !instantiatedRoot)
                {
                    res.ErrorCode = "PREFAB_INSTANTIATE_FAILED";
                    res.ErrorMessage = "Failed to instantiate prefab '" + *uri + "'.";
                    return res;
                }

                const entt::entity rootHandle = instantiatedRoot.GetEntityHandle();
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

        bool ResolveAssetPathInsideAssets(std::string_view requestedPath, std::filesystem::path& outResolved)
        {
            std::string_view trimmed = Engine::TrimAscii(requestedPath);
            if (trimmed.empty()) return false;

            const std::string lower = Engine::ToLowerAscii(trimmed);
            constexpr std::string_view projectScheme = "project://";
            if (lower.starts_with(projectScheme))
            {
                trimmed.remove_prefix(projectScheme.size());
                while (!trimmed.empty() && (trimmed.front() == '/' || trimmed.front() == '\\'))
                    trimmed.remove_prefix(1);
            }
            else if (lower.starts_with("assets/") || lower.starts_with("assets\\"))
            {
                trimmed.remove_prefix(7);
                while (!trimmed.empty() && (trimmed.front() == '/' || trimmed.front() == '\\'))
                    trimmed.remove_prefix(1);
            }

            if (trimmed.empty()) return false;

            const std::filesystem::path assetRoot = Engine::PlatformPath::Normalize(Engine::PlatformPath::GetProjectAssetRoot());
            if (!ResolveProjectSafePath(assetRoot, trimmed, outResolved))
                return false;

            return Engine::PlatformPath::Normalize(outResolved) != assetRoot;
        }

        std::string ClassifyAssetKindFromFilename(std::string_view filenameUtf8)
        {
            const std::string lower = Engine::ToLowerAscii(filenameUtf8);
            if (lower.ends_with(".bammatinst.json") || lower.ends_with(".bammatinst")) return "material_instance";
            if (lower.ends_with(".bammat.json") || lower.ends_with(".bammat")) return "material";
            if (lower.ends_with(".bamshader.json") || lower.ends_with(".bamshader")) return "shader_asset";
            if (lower.ends_with(".bamsprite.json") || lower.ends_with(".bamsprite")) return "sprite";
            if (lower.ends_with(".bameffect.json") || lower.ends_with(".bameffect")) return "effect";
            if (lower.ends_with(".bamvfx.json") || lower.ends_with(".bamvfx")) return "vfx";
            if (lower.ends_with(".bamtimeline.json") || lower.ends_with(".bamtimeline") ||
                lower.ends_with(".actiontimeline.json") || lower.ends_with(".actiontimeline")) return "timeline";
            if (lower.ends_with(".bamgraph.json") || lower.ends_with(".bamgraph")) return "graph";
            if (lower.ends_with(".bamterrainlayer.json") || lower.ends_with(".bamterrainlayer")) return "terrain_layer";
            if (lower.ends_with(".bamfoliage.json") || lower.ends_with(".bamfoliage")) return "foliage_type";
            if (lower.ends_with(".bamphysmat.json") || lower.ends_with(".bamphysmat")) return "physics_material";
            if (lower.ends_with(".bamprefab.json") || lower.ends_with(".bamprefab")) return "prefab";
            if (lower.ends_with(".bamscene.json") || lower.ends_with(".bamscene")) return "scene";
            if (lower.ends_with(".bammesh.json") || lower.ends_with(".bammesh")) return "mesh";
            if (lower.ends_with(".hlsl") || lower.ends_with(".hlsli")) return "shader";
            if (lower.ends_with(".png") || lower.ends_with(".jpg") || lower.ends_with(".jpeg") ||
                lower.ends_with(".tga") || lower.ends_with(".bmp") || lower.ends_with(".dds") || lower.ends_with(".bamtex")) return "texture";
            if (lower.ends_with(".csv")) return "localization";
            if (lower.ends_with(".json")) return "json";
            return "unknown";
        }

        bool TriggerAssetReloadOrRecompile(const std::filesystem::path& targetPath, std::string& outKind,
            std::string& outErrorCode, std::string& outErrorMessage)
        {
            if (!HotReloadManager::IsCreated())
            {
                outErrorCode = "INVALID_STATE";
                outErrorMessage = "HotReloadManager is not initialized.";
                return false;
            }

            const std::string extLower = Engine::ToLowerAscii(Engine::Unicode::WideToUtf8(targetPath.extension().wstring()));
            if (extLower == ".hlsl" || extLower == ".hlsli")
            {
                HotReloadManager::Get().GetShaderReloader().RecompileFile(targetPath);
                outKind = "shader";
                return true;
            }

            std::string reloadError;
            if (!HotReloadManager::Get().GetAssetReloader().ReloadAsset(targetPath, outKind, reloadError))
            {
                outErrorCode = (outKind == "unsupported") ? "UNSUPPORTED_ASSET_TYPE" : "ASSET_RELOAD_FAILED";
                outErrorMessage = reloadError.empty() ? "Failed to hot-reload asset." : reloadError;
                return false;
            }

            return true;
        }

        bool ReadAndValidateJsonFile(const std::filesystem::path& filePath, bool& outValidJson)
        {
            outValidJson = false;
            std::ifstream input(filePath, std::ios::binary);
            if (!input.is_open()) return false;

            std::ostringstream buffer;
            buffer << input.rdbuf();

            BridgeJsonValue parsed;
            outValidJson = BridgeJson::Parse(buffer.str(), parsed);
            return true;
        }

        bool LogEntryEquals(const Engine::LogEntry& a, const Engine::LogEntry& b)
        {
            return a.Timestamp == b.Timestamp &&
                a.Level == b.Level &&
                a.Line == b.Line &&
                a.ThreadId == b.ThreadId &&
                a.Source == b.Source &&
                a.Category == b.Category &&
                a.Message == b.Message &&
                a.FileName == b.FileName;
        }

        std::size_t FindNewLogStartIndex(const std::vector<Engine::LogEntry>& before, const std::vector<Engine::LogEntry>& after)
        {
            const std::size_t maxOverlap = std::min(before.size(), after.size());
            for (std::size_t overlap = maxOverlap; overlap > 0; --overlap)
            {
                bool matches = true;
                const std::size_t beforeOffset = before.size() - overlap;
                for (std::size_t i = 0; i < overlap; ++i)
                {
                    if (!LogEntryEquals(before[beforeOffset + i], after[i]))
                    {
                        matches = false;
                        break;
                    }
                }
                if (matches) return overlap;
            }
            return 0;
        }
    }

    EditorBridgeService::EditorBridgeService()
        : m_Telemetry(std::make_unique<EditorBridgeTelemetry>())
    {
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
            if (m_Telemetry)
            m_Telemetry->Reset();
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
        if (m_Telemetry)
        {
            const float dt = Engine::TimeManager::IsCreated() ? Engine::TimeManager::Get().GetDeltaTime() : 0.0f;
            m_Telemetry->TickFrame(dt, IsSceneLoadingNow());
        }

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
        if (m_Telemetry)
            m_Telemetry->Reset();
        m_ActiveProjectRoot.clear();
        m_StartFailedForCurrentConfig = false;
    }

    BridgeRpcResponse EditorBridgeService::DispatchRpc(const std::string& method, const BridgeJsonObject& params)
    {
        if (method == "bridge.ping") return HandleBridgePing();
        if (method == "editor.get_state") return HandleEditorGetState();
        if (method == "editor.get_logs") return HandleEditorGetLogs(params);
        if (method == "editor.get_stats") return HandleEditorGetStats();
        if (method == "schema.get") return HandleSchemaGet(params);
        if (method == "assets.list") return HandleAssetsList(params);
        if (method == "assets.reload") return HandleAssetsReload(params);
        if (method == "assets.reimport") return HandleAssetsReimport(params);
        if (method == "assets.validate") return HandleAssetsValidate(params);
        if (method == "shader.check") return HandleShaderCheck(params);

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
        if (method == "prefab.create") return HandlePrefabCreate(params);
        if (method == "scene.duplicate_entity") return HandleSceneDuplicateEntity(params);
        if (method == "scene.raycast") return HandleSceneRaycast(params);
        if (method == "scene.get_bounds") return HandleSceneGetBounds(params);
        if (method == "editor.select_entities") return HandleEditorSelectEntities(params);
        if (method == "editor.undo_redo") return HandleEditorUndoRedo(params);

        if (method == "viewport.capture") return HandleViewportCapture(params);
        if (method == "viewport.get_camera") return HandleViewportGetCamera();
        if (method == "viewport.set_camera") return HandleViewportSetCamera(params);
        if (method == "viewport.get_debug_options") return HandleViewportGetDebugOptions();
        if (method == "viewport.set_debug_options") return HandleViewportSetDebugOptions(params);
        if (method == "viewport.get_render_settings") return HandleViewportGetRenderSettings();
        if (method == "viewport.set_render_settings") return HandleViewportSetRenderSettings(params);
        if (method == "viewport.get_post_process") return HandleViewportGetPostProcess();
        if (method == "viewport.set_post_process") return HandleViewportSetPostProcess(params);
        if (method == "pie.control") return HandlePieControl(params);
        if (method == "pie.inject_input") return HandlePieInjectInput(params);
        if (method == "pie.set_time_scale") return HandlePieSetTimeScale(params);

        if (method == "terrain.get_info") return HandleTerrainGetInfo(params);
        if (method == "terrain.sample_height") return HandleTerrainSampleHeight(params);
        if (method == "terrain.sculpt") return HandleTerrainSculpt(params);
        if (method == "terrain.paint_layer") return HandleTerrainPaintLayer(params);

        if (m_Telemetry)
        {
            if (method == "telemetry.start_perf_capture") return m_Telemetry->HandleStartPerfCapture(params);
            if (method == "telemetry.get_perf_capture") return m_Telemetry->HandleGetPerfCapture(params);
            if (method == "telemetry.get_runtime_info") return m_Telemetry->HandleGetRuntimeInfo();
            if (method == "telemetry.get_render_graph_stats") return m_Telemetry->HandleGetRenderGraphStats(params);
            if (method == "telemetry.exec_console") return m_Telemetry->HandleExecConsole(params);
        }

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
        if (m_Telemetry)
            result["lastSceneLoad"] = BridgeJson::Object(m_Telemetry->BuildLastSceneLoadJson());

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
            const std::string targetLower = Engine::ToLowerAscii(target);
            const auto& rootObj = schemaDoc.get_object();
            if (const BridgeJsonValue* typesVal = BridgeJson::Find(rootObj, "types"); typesVal && typesVal->is_array())
            {
                for (const auto& typeItem : typesVal->get_array())
                {
                    if (!typeItem.is_object()) continue;
                    const auto& typeObj = typeItem.get_object();
                    const auto qName = BridgeJson::GetString(typeObj, "qualifiedName");
                    const auto sName = BridgeJson::GetString(typeObj, "name");
                    if ((qName && Engine::ToLowerAscii(*qName) == targetLower) ||
                        (sName && Engine::ToLowerAscii(*sName) == targetLower))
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
            const std::string needle = Engine::ToLowerAscii(*query);
            BridgeJsonArray matches;
            const auto& rootObj = schemaDoc.get_object();
            if (const BridgeJsonValue* typesVal = BridgeJson::Find(rootObj, "types"); typesVal && typesVal->is_array())
            {
                for (const auto& typeItem : typesVal->get_array())
                {
                    if (!typeItem.is_object()) continue;
                    const auto& typeObj = typeItem.get_object();
                    const auto qName = BridgeJson::GetString(typeObj, "qualifiedName");
                    if (qName && Engine::ToLowerAscii(*qName).find(needle) != std::string::npos)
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
        const std::string extLower = extensionFilter ? Engine::ToLowerAscii(*extensionFilter) : "";
        const auto query = BridgeJson::GetString(params, "query");
        const std::string queryLower = query ? Engine::ToLowerAscii(*query) : "";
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
                const std::string relLower = Engine::ToLowerAscii(relUtf8);
                if (!relLower.ends_with(extLower)) continue;
            }
            if (!queryLower.empty())
            {
                if (Engine::ToLowerAscii(relUtf8).find(queryLower) == std::string::npos) continue;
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

    BridgeRpcResponse EditorBridgeService::HandleAssetsReload(const BridgeJsonObject& params)
    {
        const auto requestedPath = BridgeJson::GetString(params, "path");
        if (!requestedPath || requestedPath->empty())
            return BridgeRpcResponse::Fail("MISSING_FIELD", "assets.reload requires string field 'path'.");

        std::filesystem::path resolvedPath;
        if (!ResolveAssetPathInsideAssets(*requestedPath, resolvedPath))
            return BridgeRpcResponse::Fail("PATH_OUTSIDE_PROJECT", "Asset path must stay inside the project Assets directory.");

        std::error_code ec;
        if (!std::filesystem::is_regular_file(resolvedPath, ec) || ec)
            return BridgeRpcResponse::Fail("ASSET_NOT_FOUND", "Asset file does not exist: " + Engine::Unicode::WideToUtf8(resolvedPath.wstring()));

        std::string kind;
        std::string errorCode;
        std::string errorMessage;
        if (!TriggerAssetReloadOrRecompile(resolvedPath, kind, errorCode, errorMessage))
            return BridgeRpcResponse::Fail(errorCode, errorMessage);

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["path"] = BridgeJson::String(Engine::Unicode::WideToUtf8(resolvedPath.wstring()));
        result["kind"] = BridgeJson::String(kind);
        result["reloaded"] = BridgeJson::Bool(true);
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleAssetsReimport(const BridgeJsonObject& params)
    {
        const auto requestedPath = BridgeJson::GetString(params, "path");
        if (!requestedPath || requestedPath->empty())
            return BridgeRpcResponse::Fail("MISSING_FIELD", "assets.reimport requires string field 'path'.");

        std::filesystem::path resolvedPath;
        if (!ResolveAssetPathInsideAssets(*requestedPath, resolvedPath))
            return BridgeRpcResponse::Fail("PATH_OUTSIDE_PROJECT", "Asset path must stay inside the project Assets directory.");

        std::error_code ec;
        if (!std::filesystem::is_regular_file(resolvedPath, ec) || ec)
            return BridgeRpcResponse::Fail("ASSET_NOT_FOUND", "Asset file does not exist: " + Engine::Unicode::WideToUtf8(resolvedPath.wstring()));

        std::filesystem::path targetPath = resolvedPath;
        const std::string filenameUtf8 = Engine::Unicode::WideToUtf8(resolvedPath.filename().wstring());
        constexpr std::string_view importSuffix = ".bamimport.json";
        if (Engine::ToLowerAscii(filenameUtf8).ends_with(importSuffix))
        {
            const std::string companionName = filenameUtf8.substr(0, filenameUtf8.size() - importSuffix.size());
            if (companionName.empty())
                return BridgeRpcResponse::Fail("SOURCE_NOT_FOUND", "Could not derive companion source asset name from sidecar.");

            targetPath = resolvedPath.parent_path() / Engine::Unicode::Utf8ToWide(companionName);
            if (!std::filesystem::is_regular_file(targetPath, ec) || ec)
                return BridgeRpcResponse::Fail("SOURCE_NOT_FOUND", "Companion source asset does not exist: " + Engine::Unicode::WideToUtf8(targetPath.wstring()));
        }

        std::string kind;
        std::string errorCode;
        std::string errorMessage;
        if (!TriggerAssetReloadOrRecompile(targetPath, kind, errorCode, errorMessage))
            return BridgeRpcResponse::Fail(errorCode, errorMessage);

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["path"] = BridgeJson::String(Engine::Unicode::WideToUtf8(resolvedPath.wstring()));
        result["targetPath"] = BridgeJson::String(Engine::Unicode::WideToUtf8(targetPath.wstring()));
        result["kind"] = BridgeJson::String(kind);
        result["reimported"] = BridgeJson::Bool(true);
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleAssetsValidate(const BridgeJsonObject& params)
    {
        const auto requestedPath = BridgeJson::GetString(params, "path");
        if (!requestedPath || requestedPath->empty())
            return BridgeRpcResponse::Fail("MISSING_FIELD", "assets.validate requires string field 'path'.");

        std::filesystem::path resolvedPath;
        if (!ResolveAssetPathInsideAssets(*requestedPath, resolvedPath))
            return BridgeRpcResponse::Fail("PATH_OUTSIDE_PROJECT", "Asset path must stay inside the project Assets directory.");

        std::error_code ec;
        if (!std::filesystem::is_regular_file(resolvedPath, ec) || ec)
            return BridgeRpcResponse::Fail("ASSET_NOT_FOUND", "Asset file does not exist: " + Engine::Unicode::WideToUtf8(resolvedPath.wstring()));

        const std::uint64_t sizeBytes = std::filesystem::file_size(resolvedPath, ec);
        const std::string filenameUtf8 = Engine::Unicode::WideToUtf8(resolvedPath.filename().wstring());
        const std::string kind = ClassifyAssetKindFromFilename(filenameUtf8);

        BridgeJsonArray diagnostics;
        bool valid = true;

        if (Engine::ToLowerAscii(filenameUtf8).ends_with(".json"))
        {
            if (!ReadAndValidateJsonFile(resolvedPath, valid))
                return BridgeRpcResponse::Fail("ASSET_READ_FAILED", "Could not open asset file for validation.");

            if (!valid)
            {
                BridgeJsonObject diag;
                diag["severity"] = BridgeJson::String("error");
                diag["code"] = BridgeJson::String("INVALID_JSON");
                diag["message"] = BridgeJson::String("Asset file contains invalid JSON syntax.");
                diagnostics.push_back(BridgeJson::Object(std::move(diag)));
            }
        }

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["valid"] = BridgeJson::Bool(valid);
        result["path"] = BridgeJson::String(Engine::Unicode::WideToUtf8(resolvedPath.wstring()));
        result["kind"] = BridgeJson::String(kind);
        result["sizeBytes"] = BridgeJson::Uint(ec ? 0ULL : sizeBytes);
        result["diagnostics"] = BridgeJson::Array(std::move(diagnostics));
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleShaderCheck(const BridgeJsonObject& params)
    {
        const auto requestedPath = BridgeJson::GetString(params, "path");
        if (!requestedPath || requestedPath->empty())
            return BridgeRpcResponse::Fail("MISSING_FIELD", "shader.check requires string field 'path'.");

        std::filesystem::path resolvedPath;
        if (!ResolveAssetPathInsideAssets(*requestedPath, resolvedPath))
            return BridgeRpcResponse::Fail("PATH_OUTSIDE_PROJECT", "Shader path must stay inside the project Assets directory.");

        std::error_code ec;
        if (!std::filesystem::is_regular_file(resolvedPath, ec) || ec)
            return BridgeRpcResponse::Fail("ASSET_NOT_FOUND", "Shader file does not exist: " + Engine::Unicode::WideToUtf8(resolvedPath.wstring()));

        const std::string resolvedUtf8 = Engine::Unicode::WideToUtf8(resolvedPath.wstring());
        const std::string filenameLower = Engine::ToLowerAscii(Engine::Unicode::WideToUtf8(resolvedPath.filename().wstring()));
        const std::string extLower = Engine::ToLowerAscii(Engine::Unicode::WideToUtf8(resolvedPath.extension().wstring()));

        if (extLower == ".hlsl" || extLower == ".hlsli")
        {
            if (!HotReloadManager::IsCreated())
                return BridgeRpcResponse::Fail("INVALID_STATE", "HotReloadManager is not initialized.");

            constexpr std::size_t kLogSnapshotLimit = 1024;
            const auto beforeEntries = Engine::Logger::SnapshotRecentEntries(kLogSnapshotLimit, Engine::ELogLevel::Warn);
            HotReloadManager::Get().GetShaderReloader().RecompileFile(resolvedPath);
            const auto afterEntries = Engine::Logger::SnapshotRecentEntries(kLogSnapshotLimit, Engine::ELogLevel::Warn);

            const std::size_t startIdx = FindNewLogStartIndex(beforeEntries, afterEntries);
            BridgeJsonArray diagnostics;
            std::uint64_t errorCount = 0;
            std::uint64_t warningCount = 0;

            for (std::size_t i = startIdx; i < afterEntries.size(); ++i)
            {
                const auto& entry = afterEntries[i];
                if (entry.Level == Engine::ELogLevel::Warn)
                    ++warningCount;
                else if (entry.Level >= Engine::ELogLevel::Error)
                    ++errorCount;
                else
                    continue;

                BridgeJsonObject diag;
                diag["severity"] = BridgeJson::String(Engine::ToLowerAscii(LogLevelToString(entry.Level)));
                diag["message"] = BridgeJson::String(entry.Message);
                diag["category"] = BridgeJson::String(entry.Category);
                diagnostics.push_back(BridgeJson::Object(std::move(diag)));
            }

            BridgeJsonObject result;
            result["ok"] = BridgeJson::Bool(true);
            result["valid"] = BridgeJson::Bool(errorCount == 0);
            result["path"] = BridgeJson::String(resolvedUtf8);
            result["kind"] = BridgeJson::String("hlsl");
            result["errorCount"] = BridgeJson::Uint(errorCount);
            result["warningCount"] = BridgeJson::Uint(warningCount);
            result["diagnostics"] = BridgeJson::Array(std::move(diagnostics));
            return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
        }

        if (filenameLower.ends_with(".bamshader.json"))
        {
            bool validJson = false;
            if (!ReadAndValidateJsonFile(resolvedPath, validJson))
                return BridgeRpcResponse::Fail("ASSET_READ_FAILED", "Could not open shader asset file for validation.");

            BridgeJsonArray diagnostics;
            std::uint64_t errorCount = 0;
            if (!validJson)
            {
                errorCount = 1;
                BridgeJsonObject diag;
                diag["severity"] = BridgeJson::String("error");
                diag["message"] = BridgeJson::String("Shader asset file contains invalid JSON syntax.");
                diag["category"] = BridgeJson::String("Shader");
                diagnostics.push_back(BridgeJson::Object(std::move(diag)));
            }

            BridgeJsonObject result;
            result["ok"] = BridgeJson::Bool(true);
            result["valid"] = BridgeJson::Bool(errorCount == 0);
            result["path"] = BridgeJson::String(resolvedUtf8);
            result["kind"] = BridgeJson::String("bamshader");
            result["errorCount"] = BridgeJson::Uint(errorCount);
            result["warningCount"] = BridgeJson::Uint(0);
            result["diagnostics"] = BridgeJson::Array(std::move(diagnostics));
            return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
        }

        return BridgeRpcResponse::Fail("UNSUPPORTED_ASSET_TYPE", "shader.check only supports .hlsl, .hlsli, and .bamshader.json files.");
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
        const std::string nameFilterLower = nameFilter ? Engine::ToLowerAscii(*nameFilter) : "";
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
            if (!nameFilterLower.empty() && Engine::ToLowerAscii(name).find(nameFilterLower) == std::string::npos) continue;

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

        const Engine::Entity entity = scene->FindEntityById(*entityId);
        if (!entity)
            return BridgeRpcResponse::Fail("ENTITY_NOT_FOUND", "Entity " + std::to_string(*entityId) + " was not found.");

        const auto& world = scene->GetRegistry();
        const entt::entity handle = entity.GetEntityHandle();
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
        if (!Engine::ToLowerAscii(Engine::Unicode::WideToUtf8(scenePath.filename().wstring())).ends_with(".bamscene.json"))
            return BridgeRpcResponse::Fail("INVALID_VALUE", "Scene path must end with .bamscene.json.");
        std::error_code ec;
        if (!std::filesystem::is_regular_file(scenePath, ec))
            return BridgeRpcResponse::Fail("FILE_NOT_FOUND", "Scene file does not exist: " + Engine::Unicode::WideToUtf8(scenePath.wstring()));

        if (!ImGuiManager::Get().RequestOpenScene(scenePath))
            return BridgeRpcResponse::Fail("SCENE_OPEN_FAILED", "The Editor rejected the scene open request.");

        if (m_Telemetry)
            m_Telemetry->NotifySceneOpenRequested(scenePath);

        // 로딩은 비동기다. 호출자는 editor.get_state의 sceneLoading이 false가 될 때까지 기다린다.
        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["path"] = BridgeJson::String(Engine::Unicode::WideToUtf8(scenePath.wstring()));
        result["sceneLoading"] = BridgeJson::Bool(IsSceneLoadingNow());
        result["loadTrackingStarted"] = BridgeJson::Bool(m_Telemetry != nullptr);
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandlePrefabCreate(const BridgeJsonObject& params)
    {
        if (IsSceneLoadingNow())
            return BridgeRpcResponse::Fail("BUSY_SCENE_LOADING", "A scene is currently loading.");
        if (IsHotReloadingNow())
            return BridgeRpcResponse::Fail("BUSY_HOT_RELOAD", "GameModule hot reload is in progress.");
        if (PIEManager::IsCreated() && !PIEManager::Get().IsEditing())
            return BridgeRpcResponse::Fail("PIE_ACTIVE", "Cannot create prefab while Play In Editor is active.");
        if (!SceneManager::IsCreated())
            return BridgeRpcResponse::Fail("NO_ACTIVE_SCENE", "SceneManager is not initialized.");

        auto* scene = SceneManager::Get().GetCurrentScene();
        if (!scene)
            return BridgeRpcResponse::Fail("NO_ACTIVE_SCENE", "No active scene is open in the editor.");

        const auto entityId = BridgeJson::GetUint64(params, "entityId");
        if (!entityId || *entityId == 0)
            return BridgeRpcResponse::Fail("MISSING_FIELD", "prefab.create requires non-zero 'entityId'.");

        const auto requestedPath = BridgeJson::GetString(params, "path");
        if (!requestedPath || requestedPath->empty())
            return BridgeRpcResponse::Fail("MISSING_FIELD", "prefab.create requires string field 'path'.");

        std::filesystem::path resolvedPath;
        if (!ResolveAssetPathInsideAssets(*requestedPath, resolvedPath))
            return BridgeRpcResponse::Fail("PATH_OUTSIDE_PROJECT", "Prefab path must stay inside the project Assets directory.");

        if (!Engine::ToLowerAscii(Engine::Unicode::WideToUtf8(resolvedPath.filename().wstring())).ends_with(".bamprefab.json"))
            return BridgeRpcResponse::Fail("INVALID_VALUE", "Prefab path must end with .bamprefab.json.");

        const Engine::Entity entity = scene->FindEntityById(*entityId);
        if (!entity)
            return BridgeRpcResponse::Fail("ENTITY_NOT_FOUND", "Entity " + std::to_string(*entityId) + " was not found.");

        std::error_code dirEc;
        if (!resolvedPath.parent_path().empty())
            std::filesystem::create_directories(resolvedPath.parent_path(), dirEc);

        archive::JsonArchive ar;
        const Engine::EResult saveRes = Engine::PrefabFile::Save(*scene, ar, resolvedPath.wstring(), entity);
        if (saveRes != Engine::EResult::Success)
            return BridgeRpcResponse::Fail("PREFAB_SAVE_FAILED", "Engine::PrefabFile::Save failed for '" + Engine::Unicode::WideToUtf8(resolvedPath.wstring()) + "'.");

        const std::filesystem::path assetRoot = Engine::PlatformPath::Normalize(Engine::PlatformPath::GetProjectAssetRoot());
        std::error_code relEc;
        const std::filesystem::path rel = std::filesystem::relative(resolvedPath, assetRoot, relEc);
        const std::string uri = (!relEc && !rel.empty())
            ? ("Project://" + NormalizeSlashes(Engine::Unicode::WideToUtf8(rel.wstring())))
            : Engine::Unicode::WideToUtf8(Engine::PlatformPath::ToVirtualUri(resolvedPath));

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["entityId"] = BridgeJson::Uint(*entityId);
        result["path"] = BridgeJson::String(Engine::Unicode::WideToUtf8(resolvedPath.wstring()));
        result["uri"] = BridgeJson::String(uri);
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleSceneDuplicateEntity(const BridgeJsonObject& params)
    {
        Engine::Scene* scene = nullptr;
        SceneEditHistory* history = nullptr;
        if (auto gateError = CheckSceneEditGates(scene, history))
            return *gateError;

        const auto sourceEntityId = BridgeJson::GetUint64(params, "entityId");
        if (!sourceEntityId || *sourceEntityId == 0)
            return BridgeRpcResponse::Fail("MISSING_FIELD", "scene.duplicate_entity requires non-zero 'entityId'.");

        const Engine::Entity sourceEntity = scene->FindEntityById(*sourceEntityId);
        if (!sourceEntity)
            return BridgeRpcResponse::Fail("ENTITY_NOT_FOUND", "Entity " + std::to_string(*sourceEntityId) + " was not found.");

        std::optional<std::string> requestedName;
        if (BridgeJson::Find(params, "name") != nullptr)
        {
            const auto nameOpt = BridgeJson::GetString(params, "name");
            if (!nameOpt)
                return BridgeRpcResponse::Fail("INVALID_VALUE", "scene.duplicate_entity 'name' must be a string.");
            requestedName = *nameOpt;
        }

        Engine::Entity targetParent{};
        if (BridgeJson::Find(params, "parentId") != nullptr)
        {
            const auto parentIdOpt = BridgeJson::GetUint64(params, "parentId");
            if (!parentIdOpt)
                return BridgeRpcResponse::Fail("INVALID_VALUE", "scene.duplicate_entity 'parentId' must be an unsigned integer.");
            if (*parentIdOpt != 0)
            {
                targetParent = scene->FindEntityById(*parentIdOpt);
                if (!targetParent)
                    return BridgeRpcResponse::Fail("ENTITY_NOT_FOUND", "Parent entity " + std::to_string(*parentIdOpt) + " was not found.");
            }
        }
        else
        {
            const auto& world = scene->GetRegistry();
            if (const auto* hier = world.try_get<Engine::HierarchyComponent>(sourceEntity.GetEntityHandle()))
            {
                if (hier->parent != entt::null && world.valid(hier->parent))
                    targetParent = scene->FindEntity(hier->parent);
            }
        }

        archive::JsonArchive writer;
        const auto writeRes = scene->WritePrefabArchive(writer, sourceEntity);
        if (!writeRes)
            return BridgeRpcResponse::Fail("DUPLICATE_ENTITY_FAILED", std::string("WritePrefabArchive failed: ") + ArchiveErrorCodeToString(writeRes.Code));

        std::string serializedJson;
        const auto encodeRes = writer.ToJson(serializedJson);
        if (!encodeRes)
            return BridgeRpcResponse::Fail("DUPLICATE_ENTITY_FAILED", std::string("Failed to encode prefab archive JSON: ") + ArchiveErrorCodeToString(encodeRes.Code));

        archive::JsonArchive reader;
        const auto parseRes = reader.Parse(serializedJson);
        if (!parseRes)
            return BridgeRpcResponse::Fail("DUPLICATE_ENTITY_FAILED", std::string("Failed to parse prefab archive JSON: ") + ArchiveErrorCodeToString(parseRes.Code));

        std::uint64_t newPersistentId = 0;
        std::string errorCode;
        std::string errorMessage;
        {
            const std::string label = BridgeJson::GetString(params, "label").value_or("AI Bridge: duplicate_entity");
            SceneEditScope editScope(*history, *scene, label);

            Engine::Entity duplicated{};
            const auto instRes = scene->InstantiatePrefabArchive(reader, duplicated);
            if (!instRes || !duplicated)
            {
                errorCode = "DUPLICATE_ENTITY_FAILED";
                errorMessage = std::string("InstantiatePrefabArchive failed: ") + ArchiveErrorCodeToString(instRes.Code);
            }
            else
            {
                if (targetParent)
                {
                    const auto reparent = scene->ReparentEntity(duplicated, targetParent);
                    if (reparent != Engine::EntityReparentResult::Success &&
                        reparent != Engine::EntityReparentResult::Unchanged)
                    {
                        (void)scene->DestroyEntity(duplicated);
                        errorCode = ReparentResultToCode(reparent);
                        errorMessage = "Failed to reparent duplicated entity to requested parent.";
                    }
                }

                if (errorCode.empty())
                {
                    auto& world = scene->GetRegistry();
                    const entt::entity dupHandle = duplicated.GetEntityHandle();
                    if (requestedName.has_value())
                    {
                        world.emplace_or_replace<Engine::NameComponent>(dupHandle, Engine::Unicode::Utf8ToWide(*requestedName));
                    }
                    RefreshEditedEntityCaches(*scene, dupHandle);
                    Engine::TransformSystem::UpdateHierarchy(world);
                    scene->UpdateHierarchyFlags();
                    newPersistentId = world.get<Engine::IDComponent>(dupHandle).id;
                }
            }
        }

        if (!errorCode.empty())
            return BridgeRpcResponse::Fail(errorCode, errorMessage);

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["sourceEntityId"] = BridgeJson::Uint(*sourceEntityId);
        result["entityId"] = BridgeJson::Uint(newPersistentId);
        result["canUndo"] = BridgeJson::Bool(history->CanUndo());
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleEditorSelectEntities(const BridgeJsonObject& params)
    {
        if (IsSceneLoadingNow())
            return BridgeRpcResponse::Fail("BUSY_SCENE_LOADING", "A scene is currently loading.");
        if (!SceneManager::IsCreated())
            return BridgeRpcResponse::Fail("NO_ACTIVE_SCENE", "SceneManager is not initialized.");
        if (!SelectionManager::IsCreated())
            return BridgeRpcResponse::Fail("INVALID_STATE", "SelectionManager is not initialized.");

        auto* scene = SceneManager::Get().GetCurrentScene();
        if (!scene)
            return BridgeRpcResponse::Fail("NO_ACTIVE_SCENE", "No active scene is open in the editor.");

        const BridgeJsonValue* idsVal = BridgeJson::Find(params, "entityIds");
        if (idsVal == nullptr || !idsVal->is_array())
            return BridgeRpcResponse::Fail("MISSING_FIELD", "editor.select_entities requires array field 'entityIds'.");

        const auto& idsArray = idsVal->get_array();
        std::vector<std::uint64_t> requestedIds;
        requestedIds.reserve(idsArray.size());
        for (const auto& item : idsArray)
        {
            if (const auto* u = item.get_if<std::uint64_t>())
                requestedIds.push_back(*u);
            else if (const auto* i = item.get_if<std::int64_t>(); i && *i >= 0)
                requestedIds.push_back(static_cast<std::uint64_t>(*i));
            else
                return BridgeRpcResponse::Fail("INVALID_VALUE", "editor.select_entities 'entityIds' elements must be non-negative integers.");
        }

        auto& selection = SelectionManager::Get();
        selection.ClearSelection();

        BridgeJsonArray selectedIds;
        BridgeJsonArray missingIds;
        std::unordered_set<std::uint64_t> seenSelected;
        for (const std::uint64_t id : requestedIds)
        {
            if (id == 0)
            {
                missingIds.push_back(BridgeJson::Uint(id));
                continue;
            }
            const Engine::Entity entity = scene->FindEntityById(id);
            if (!entity)
            {
                missingIds.push_back(BridgeJson::Uint(id));
                continue;
            }
            selection.AddToSelection(entity);
            if (seenSelected.insert(id).second)
                selectedIds.push_back(BridgeJson::Uint(id));
        }

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["selectedIds"] = BridgeJson::Array(std::move(selectedIds));
        result["missingIds"] = BridgeJson::Array(std::move(missingIds));
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleEditorUndoRedo(const BridgeJsonObject& params)
    {
        if (IsSceneLoadingNow())
            return BridgeRpcResponse::Fail("BUSY_SCENE_LOADING", "A scene is currently loading.");
        if (IsHotReloadingNow())
            return BridgeRpcResponse::Fail("BUSY_HOT_RELOAD", "GameModule hot reload is in progress.");
        if (PIEManager::IsCreated() && !PIEManager::Get().IsEditing())
            return BridgeRpcResponse::Fail("PIE_ACTIVE", "Undo/Redo is blocked while Play In Editor is active.");

        const auto actionOpt = BridgeJson::GetString(params, "action");
        if (!actionOpt || actionOpt->empty())
            return BridgeRpcResponse::Fail("MISSING_FIELD", "editor.undo_redo requires string field 'action' ('undo' or 'redo').");

        const std::string action = Engine::ToLowerAscii(*actionOpt);
        if (action != "undo" && action != "redo")
            return BridgeRpcResponse::Fail("INVALID_VALUE", "editor.undo_redo 'action' must be 'undo' or 'redo'.");

        std::uint64_t steps = 1;
        if (const BridgeJsonValue* stepsVal = BridgeJson::Find(params, "steps"))
        {
            if (const auto reqSteps = BridgeJson::GetUint64(params, "steps"))
                steps = std::clamp<std::uint64_t>(*reqSteps, 1, 50);
            else if (const auto* signedSteps = stepsVal->get_if<std::int64_t>())
                steps = static_cast<std::uint64_t>(std::clamp<std::int64_t>(*signedSteps, 1, 50));
            else
                return BridgeRpcResponse::Fail("INVALID_VALUE", "editor.undo_redo 'steps' must be an integer.");
        }

        auto& history = Application::Get().GetEditHistory();
        if (!history.Enabled())
            return BridgeRpcResponse::Fail("INVALID_STATE", "Scene edit history is currently disabled.");

        std::uint64_t appliedSteps = 0;
        for (std::uint64_t i = 0; i < steps; ++i)
        {
            if (action == "undo")
            {
                if (!history.CanUndo()) break;
                if (!history.Undo())
                {
                    const std::string& err = history.Error();
                    return BridgeRpcResponse::Fail("UNDO_FAILED", err.empty() ? "SceneEditHistory::Undo failed." : err);
                }
            }
            else
            {
                if (!history.CanRedo()) break;
                if (!history.Redo())
                {
                    const std::string& err = history.Error();
                    return BridgeRpcResponse::Fail("REDO_FAILED", err.empty() ? "SceneEditHistory::Redo failed." : err);
                }
            }
            ++appliedSteps;
        }

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["action"] = BridgeJson::String(action);
        result["appliedSteps"] = BridgeJson::Uint(appliedSteps);
        result["canUndo"] = BridgeJson::Bool(history.CanUndo());
        result["canRedo"] = BridgeJson::Bool(history.CanRedo());
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleViewportGetCamera()
    {
        if (IsSceneLoadingNow())
            return BridgeRpcResponse::Fail("BUSY_SCENE_LOADING", "A scene is currently loading.");
        auto* viewport = SceneViewportPanel::GetActiveSceneViewport();
        if (!viewport)
            return BridgeRpcResponse::Fail("VIEWPORT_NOT_FOUND", "No active Scene Viewport.");

        auto* controller = viewport->GetCameraController();
        auto* transform = controller ? controller->GetTransformComponent() : nullptr;
        auto* camera = controller ? controller->GetCameraComponent() : nullptr;
        if (!controller || !transform || !camera)
            return BridgeRpcResponse::Fail("CAMERA_UNAVAILABLE", "Editor camera is not available.");

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["position"] = Vec3ToJson(transform->position);
        result["forward"] = Vec3ToJson(glm::normalize(transform->GetLocalForward()));
        result["rotation"] = Vec3ToJson(transform->eulerRotation);
        result["projection"] = BridgeJson::String(camera->CameraType == Engine::ECameraType::Orthographic ? "orthographic" : "perspective");
        result["fov"] = MakeDouble(camera->FOV);
        result["nearPlane"] = MakeDouble(camera->NearPlane);
        result["farPlane"] = MakeDouble(camera->FarPlane);
        result["speed"] = MakeDouble(controller->GetCameraSpeed());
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
        const std::optional<Engine::vec3> rotation = GetVec3(params, "rotation", invalid);
        if (invalid)
            return BridgeRpcResponse::Fail("INVALID_VALUE", "'target', 'position', 'offset' and 'rotation' must be [x, y, z] finite number arrays.");

        bool numInvalid = false;
        const auto fov = GetFiniteNumber(params, "fov", numInvalid);
        const auto speed = GetFiniteNumber(params, "speed", numInvalid);
        const auto nearPlane = GetFiniteNumber(params, "nearPlane", numInvalid);
        const auto farPlane = GetFiniteNumber(params, "farPlane", numInvalid);
        if (numInvalid)
            return BridgeRpcResponse::Fail("INVALID_VALUE", "'fov', 'speed', 'nearPlane' and 'farPlane' must be finite numbers.");

        if (fov && (*fov < 1.0 || *fov > 170.0))
            return BridgeRpcResponse::Fail("INVALID_VALUE", "'fov' must be within [1, 170].");
        if (speed && !(*speed > 0.0))
            return BridgeRpcResponse::Fail("INVALID_VALUE", "'speed' must be greater than 0.");

        std::optional<std::string> projection;
        if (BridgeJson::Find(params, "projection") != nullptr)
        {
            const auto projOpt = BridgeJson::GetString(params, "projection");
            if (!projOpt)
                return BridgeRpcResponse::Fail("INVALID_VALUE", "'projection' must be 'perspective' or 'orthographic'.");
            const std::string lower = Engine::ToLowerAscii(*projOpt);
            if (lower != "perspective" && lower != "orthographic")
                return BridgeRpcResponse::Fail("INVALID_VALUE", "'projection' must be 'perspective' or 'orthographic'.");
            projection = lower;
        }

        // entityId가 있으면 현재 씬(PIE 중이면 PIE 씬)의 월드 위치를 바라본다. 움직이는 물체를 따라가며 찍을 때 쓴다.
        if (const auto entityId = BridgeJson::GetUint64(params, "entityId"))
        {
            auto* scene = SceneManager::IsCreated() ? SceneManager::Get().GetCurrentScene() : nullptr;
            const Engine::Entity entity = scene ? scene->FindEntityById(*entityId) : Engine::Entity::Null();
            if (!entity)
                return BridgeRpcResponse::Fail("ENTITY_NOT_FOUND", "Entity " + std::to_string(*entityId) + " was not found.");
            const auto* world = scene->GetRegistry().try_get<Engine::WorldTransformComponent>(entity.GetEntityHandle());
            if (!world)
                return BridgeRpcResponse::Fail("INVALID_VALUE", "Entity has no WorldTransformComponent.");
            target = Engine::vec3(world->worldMatrix[3]);
        }

        if (!target && !position && !rotation && !projection && !fov && !speed && !nearPlane && !farPlane)
        {
            return BridgeRpcResponse::Fail("MISSING_FIELD",
                "viewport.set_camera requires at least one of 'target', 'entityId', 'position', 'rotation', 'projection', 'fov', 'speed', 'nearPlane', or 'farPlane'.");
        }

        auto* controller = viewport->GetCameraController();
        auto* transform = controller ? controller->GetTransformComponent() : nullptr;
        auto* camera = controller ? controller->GetCameraComponent() : nullptr;
        if (!controller || !transform || !camera)
            return BridgeRpcResponse::Fail("CAMERA_UNAVAILABLE", "Editor camera is not available.");

        if (projection)
            viewport->SetPerspective(*projection == "perspective");
        if (speed)
            controller->SetCameraSpeed(static_cast<Engine::f32>(*speed));
        if (fov)
        {
            camera->FOV = static_cast<Engine::f32>(*fov);
            camera->InvalidateCache();
        }
        if (nearPlane || farPlane)
        {
            const float nextNear = nearPlane ? static_cast<float>(*nearPlane) : camera->NearPlane;
            const float nextFar = farPlane ? static_cast<float>(*farPlane) : camera->FarPlane;
            if (!viewport->SetCameraClipPlanes(nextNear, nextFar))
                return BridgeRpcResponse::Fail("INVALID_VALUE", "Invalid camera clip planes (nearPlane/farPlane).");
        }

        if (target)
        {
            // position(절대) > offset(target 기준) > 기본값(target 뒤 위 45도, 10 m) 순서로 카메라 위치를 정한다.
            const Engine::vec3 cameraPosition = position ? *position : *target + (offset ? *offset : Engine::vec3(0.0f, 7.0f, 7.0f));
            if (!viewport->LookAtWorldPoint(cameraPosition, *target))
                return BridgeRpcResponse::Fail("INVALID_VALUE", "Camera position must differ from target and the editor camera must exist.");
        }
        else
        {
            if (position)
                (void)transform->SetLocalPosition(*position);
            if (rotation)
                controller->SetControlRotation(*rotation);
        }

        controller->RefreshMatrices();

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["position"] = Vec3ToJson(transform->position);
        result["forward"] = Vec3ToJson(glm::normalize(transform->GetLocalForward()));
        result["rotation"] = Vec3ToJson(transform->eulerRotation);
        if (target)
            result["target"] = Vec3ToJson(*target);
        result["projection"] = BridgeJson::String(camera->CameraType == Engine::ECameraType::Orthographic ? "orthographic" : "perspective");
        result["fov"] = MakeDouble(camera->FOV);
        result["nearPlane"] = MakeDouble(camera->NearPlane);
        result["farPlane"] = MakeDouble(camera->FarPlane);
        result["speed"] = MakeDouble(controller->GetCameraSpeed());
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleViewportGetDebugOptions()
    {
        if (IsSceneLoadingNow())
            return BridgeRpcResponse::Fail("BUSY_SCENE_LOADING", "A scene is currently loading.");
        auto* viewport = SceneViewportPanel::GetActiveSceneViewport();
        if (!viewport)
            return BridgeRpcResponse::Fail("VIEWPORT_NOT_FOUND", "No active Scene Viewport.");

        BridgeJsonArray availableRTs;
        for (const auto& rtName : viewport->GetAvailableRenderTargetNames())
        {
            availableRTs.push_back(BridgeJson::String(Engine::Unicode::WideToUtf8(rtName)));
        }

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["grid"] = BridgeJson::Bool(viewport->IsGridVisible());
        result["colliders"] = BridgeJson::Bool(viewport->IsDrawColliders());
        result["gameplayGizmos"] = BridgeJson::Bool(viewport->IsDrawGameplayGizmos());
        result["navGrid"] = BridgeJson::Bool(viewport->IsShowNavGridOverlay());
        result["navMesh"] = BridgeJson::Bool(viewport->IsShowNavMeshOverlay());
        result["realtime"] = BridgeJson::Bool(viewport->IsRealtime());
        result["showFinalComposed"] = BridgeJson::Bool(viewport->IsShowFinalComposed());
        result["selectedRenderTarget"] = BridgeJson::String(Engine::Unicode::WideToUtf8(viewport->GetSelectedRenderTargetName()));
        result["availableRenderTargets"] = BridgeJson::Array(std::move(availableRTs));
        result["channelView"] = BridgeJson::String(ChannelViewToString(viewport->GetChannelFilter().GetChannelView()));
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleViewportSetDebugOptions(const BridgeJsonObject& params)
    {
        if (IsSceneLoadingNow())
            return BridgeRpcResponse::Fail("BUSY_SCENE_LOADING", "A scene is currently loading.");
        auto* viewport = SceneViewportPanel::GetActiveSceneViewport();
        if (!viewport)
            return BridgeRpcResponse::Fail("VIEWPORT_NOT_FOUND", "No active Scene Viewport.");

        auto parseOptionalBool = [&](std::string_view key, std::optional<bool>& out) -> bool
        {
            if (BridgeJson::Find(params, key) == nullptr) return true;
            const auto val = BridgeJson::GetBool(params, key);
            if (!val) return false;
            out = *val;
            return true;
        };

        std::optional<bool> grid, colliders, gameplayGizmos, navGrid, navMesh, realtime, showFinalComposed;
        if (!parseOptionalBool("grid", grid) || !parseOptionalBool("colliders", colliders) ||
            !parseOptionalBool("gameplayGizmos", gameplayGizmos) || !parseOptionalBool("navGrid", navGrid) ||
            !parseOptionalBool("navMesh", navMesh) || !parseOptionalBool("realtime", realtime) ||
            !parseOptionalBool("showFinalComposed", showFinalComposed))
        {
            return BridgeRpcResponse::Fail("INVALID_VALUE", "Boolean debug option fields must be true or false.");
        }

        std::optional<std::string> previewRenderTarget;
        if (BridgeJson::Find(params, "previewRenderTarget") != nullptr)
        {
            const auto rtOpt = BridgeJson::GetString(params, "previewRenderTarget");
            if (!rtOpt)
                return BridgeRpcResponse::Fail("INVALID_VALUE", "'previewRenderTarget' must be a string.");
            previewRenderTarget = *rtOpt;
        }

        std::optional<EViewportChannelView> channelView;
        if (BridgeJson::Find(params, "channelView") != nullptr)
        {
            const auto chOpt = BridgeJson::GetString(params, "channelView");
            if (!chOpt)
                return BridgeRpcResponse::Fail("INVALID_VALUE", "'channelView' must be a string ('rgba', 'rgb', 'r', 'g', 'b', 'a').");
            channelView = ParseChannelView(*chOpt);
            if (!channelView)
                return BridgeRpcResponse::Fail("INVALID_VALUE", "Unsupported channelView '" + *chOpt + "'.");
        }

        // SetPreviewRenderTarget toggles m_Grid, so apply previewRenderTarget / showFinalComposed before grid.
        if (previewRenderTarget)
        {
            const std::wstring wideName = Engine::Unicode::Utf8ToWide(*previewRenderTarget);
            if (!viewport->SetPreviewRenderTarget(wideName))
                return BridgeRpcResponse::Fail("INVALID_VALUE", "Unknown render target '" + *previewRenderTarget + "'.");
        }
        if (showFinalComposed)
            viewport->SetShowFinalComposed(*showFinalComposed);

        if (grid)
            viewport->SetGridVisible(*grid);
        if (colliders)
            viewport->SetDrawColliders(*colliders);
        if (gameplayGizmos)
            viewport->SetDrawGameplayGizmos(*gameplayGizmos);
        if (navGrid)
            viewport->SetShowNavGridOverlay(*navGrid);
        if (navMesh)
            viewport->SetShowNavMeshOverlay(*navMesh);
        if (realtime)
            viewport->SetRealtime(*realtime);
        if (channelView)
            viewport->GetChannelFilter().SetChannelView(*channelView);

        return HandleViewportGetDebugOptions();
    }

    namespace
    {
        const char* RaytracedModeToString(Engine::ERaytracedShadowMode mode)
        {
            switch (mode)
            {
            case Engine::ERaytracedShadowMode::On: return "on";
            case Engine::ERaytracedShadowMode::Off: return "off";
            case Engine::ERaytracedShadowMode::Inherit:
            default: return "inherit";
            }
        }

        std::optional<Engine::ERaytracedShadowMode> ParseRaytracedMode(std::string_view text)
        {
            const std::string lower = Engine::ToLowerAscii(text);
            if (lower == "inherit") return Engine::ERaytracedShadowMode::Inherit;
            if (lower == "on") return Engine::ERaytracedShadowMode::On;
            if (lower == "off") return Engine::ERaytracedShadowMode::Off;
            return std::nullopt;
        }

        const char* AmbientOcclusionModeToString(Engine::EAmbientOcclusionMode mode)
        {
            switch (mode)
            {
            case Engine::EAmbientOcclusionMode::Off: return "off";
            case Engine::EAmbientOcclusionMode::ScreenSpace: return "screenSpace";
            case Engine::EAmbientOcclusionMode::Raytraced: return "raytraced";
            case Engine::EAmbientOcclusionMode::Inherit:
            default: return "inherit";
            }
        }

        std::optional<Engine::EAmbientOcclusionMode> ParseAmbientOcclusionMode(std::string_view text)
        {
            const std::string lower = Engine::ToLowerAscii(text);
            if (lower == "inherit") return Engine::EAmbientOcclusionMode::Inherit;
            if (lower == "off") return Engine::EAmbientOcclusionMode::Off;
            if (lower == "screenspace" || lower == "ssao" || lower == "gtao") return Engine::EAmbientOcclusionMode::ScreenSpace;
            if (lower == "raytraced" || lower == "rtao") return Engine::EAmbientOcclusionMode::Raytraced;
            return std::nullopt;
        }

        const char* AntiAliasingModeToString(Engine::EAntiAliasingMode mode)
        {
            switch (mode)
            {
            case Engine::EAntiAliasingMode::TAA: return "taa";
            case Engine::EAntiAliasingMode::Off: return "off";
            case Engine::EAntiAliasingMode::FXAA: return "fxaa";
            case Engine::EAntiAliasingMode::Inherit:
            default: return "inherit";
            }
        }

        std::optional<Engine::EAntiAliasingMode> ParseAntiAliasingMode(std::string_view text)
        {
            const std::string lower = Engine::ToLowerAscii(text);
            if (lower == "inherit") return Engine::EAntiAliasingMode::Inherit;
            if (lower == "taa") return Engine::EAntiAliasingMode::TAA;
            if (lower == "off") return Engine::EAntiAliasingMode::Off;
            if (lower == "fxaa") return Engine::EAntiAliasingMode::FXAA;
            return std::nullopt;
        }

        const char* UpscalerBackendToString(Engine::EUpscalerBackend backend)
        {
            switch (backend)
            {
            case Engine::EUpscalerBackend::Off: return "off";
            case Engine::EUpscalerBackend::FSR: return "fsr";
            case Engine::EUpscalerBackend::DLSS: return "dlss";
            case Engine::EUpscalerBackend::NativeTSR:
            default: return "nativeTSR";
            }
        }

        std::optional<Engine::EUpscalerBackend> ParseUpscalerBackend(std::string_view text)
        {
            const std::string lower = Engine::ToLowerAscii(text);
            if (lower == "off") return Engine::EUpscalerBackend::Off;
            if (lower == "nativetsr" || lower == "tsr") return Engine::EUpscalerBackend::NativeTSR;
            if (lower == "fsr") return Engine::EUpscalerBackend::FSR;
            if (lower == "dlss") return Engine::EUpscalerBackend::DLSS;
            return std::nullopt;
        }

        const char* UpscalingQualityToString(Engine::EUpscalingQuality quality)
        {
            switch (quality)
            {
            case Engine::EUpscalingQuality::Quality: return "quality";
            case Engine::EUpscalingQuality::Balanced: return "balanced";
            case Engine::EUpscalingQuality::Performance: return "performance";
            case Engine::EUpscalingQuality::UltraPerformance: return "ultraPerformance";
            case Engine::EUpscalingQuality::Custom: return "custom";
            case Engine::EUpscalingQuality::Native:
            default: return "native";
            }
        }

        std::optional<Engine::EUpscalingQuality> ParseUpscalingQuality(std::string_view text)
        {
            const std::string lower = Engine::ToLowerAscii(text);
            if (lower == "native") return Engine::EUpscalingQuality::Native;
            if (lower == "quality") return Engine::EUpscalingQuality::Quality;
            if (lower == "balanced") return Engine::EUpscalingQuality::Balanced;
            if (lower == "performance") return Engine::EUpscalingQuality::Performance;
            if (lower == "ultraperformance" || lower == "ultra_performance") return Engine::EUpscalingQuality::UltraPerformance;
            if (lower == "custom") return Engine::EUpscalingQuality::Custom;
            return std::nullopt;
        }
    }

    BridgeRpcResponse EditorBridgeService::HandleViewportGetRenderSettings()
    {
        if (IsSceneLoadingNow())
            return BridgeRpcResponse::Fail("BUSY_SCENE_LOADING", "A scene is currently loading.");
        auto* viewport = SceneViewportPanel::GetActiveSceneViewport();
        if (!viewport)
            return BridgeRpcResponse::Fail("VIEWPORT_NOT_FOUND", "No active Scene Viewport.");

        const auto& pipeline = viewport->GetDeferredPipeline();
        BridgeJsonArray passes;
        for (const auto& pass : viewport->GetPassOptions())
        {
            BridgeJsonObject entry;
            entry["name"] = BridgeJson::String(Engine::Unicode::WideToUtf8(pass.Name));
            entry["enabled"] = BridgeJson::Bool(pass.Enabled);
            passes.push_back(BridgeJson::Object(std::move(entry)));
        }

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["renderPasses"] = BridgeJson::Array(std::move(passes));
        result["raytracedShadow"] = BridgeJson::String(RaytracedModeToString(pipeline.GetRaytracedShadowMode()));
        result["raytracedShadowActive"] = BridgeJson::Bool(pipeline.IsRaytracedShadowActive());
        result["raytracedReflection"] = BridgeJson::String(RaytracedModeToString(pipeline.GetRaytracedReflectionMode()));
        result["raytracedReflectionActive"] = BridgeJson::Bool(pipeline.IsRaytracedReflectionActive());
        result["probeGI"] = BridgeJson::String(RaytracedModeToString(pipeline.GetProbeGIMode()));
        result["probeGIActive"] = BridgeJson::Bool(pipeline.IsProbeGIActive());
        result["probeGIDebugView"] = BridgeJson::Bool(pipeline.IsProbeGIDebugView());
        result["ambientOcclusion"] = BridgeJson::String(AmbientOcclusionModeToString(pipeline.GetAmbientOcclusionMode()));
        result["activeAmbientOcclusion"] = BridgeJson::String(AmbientOcclusionModeToString(pipeline.GetActiveAmbientOcclusion()));
        result["antiAliasing"] = BridgeJson::String(AntiAliasingModeToString(pipeline.GetAntiAliasingMode()));
        result["temporalAAActive"] = BridgeJson::Bool(pipeline.IsTemporalAAActive());
        result["upscalerBackend"] = BridgeJson::String(UpscalerBackendToString(pipeline.GetUpscalerBackend()));
        result["fsrActive"] = BridgeJson::Bool(pipeline.IsFSRActive());
        result["upscalingQuality"] = BridgeJson::String(UpscalingQualityToString(pipeline.GetUpscalingQuality()));
        result["upscalingSharpness"] = BridgeJsonValue{ static_cast<double>(pipeline.GetUpscalingSharpness()) };
        result["dynamicResolution"] = BridgeJson::Bool(pipeline.IsDynamicResolutionEnabled());
        result["dynamicResolutionTargetFps"] = BridgeJsonValue{ static_cast<double>(pipeline.GetDynamicResolutionTargetFPS()) };
        result["orderIndependentTransparency"] = BridgeJson::Bool(pipeline.IsOrderIndependentTransparency());
        result["orderIndependentTransparencyActive"] = BridgeJson::Bool(pipeline.IsOrderIndependentTransparencyActive());
        result["subsurfaceScattering"] = BridgeJson::Bool(pipeline.IsSubsurfaceScattering());
        result["subsurfaceWidth"] = BridgeJsonValue{ static_cast<double>(pipeline.GetSubsurfaceWidth()) };
        result["subsurfaceScatteringActive"] = BridgeJson::Bool(pipeline.IsSubsurfaceScatteringActive());
        result["renderWidth"] = BridgeJson::Uint(pipeline.GetWidth());
        result["renderHeight"] = BridgeJson::Uint(pipeline.GetHeight());
        result["displayWidth"] = BridgeJson::Uint(pipeline.GetDisplayWidth());
        result["displayHeight"] = BridgeJson::Uint(pipeline.GetDisplayHeight());
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleViewportSetRenderSettings(const BridgeJsonObject& params)
    {
        if (IsSceneLoadingNow())
            return BridgeRpcResponse::Fail("BUSY_SCENE_LOADING", "A scene is currently loading.");
        auto* viewport = SceneViewportPanel::GetActiveSceneViewport();
        if (!viewport)
            return BridgeRpcResponse::Fail("VIEWPORT_NOT_FOUND", "No active Scene Viewport.");

        auto& pipeline = viewport->GetDeferredPipeline();
        auto& passOptions = viewport->GetPassOptions();

        if (const auto* passesVal = BridgeJson::Find(params, "renderPasses"))
        {
            if (!passesVal->is_object())
                return BridgeRpcResponse::Fail("INVALID_VALUE", "'renderPasses' must be an object mapping pass names to booleans.");
            const auto& passesObj = passesVal->get_object();
            for (const auto& [name, val] : passesObj)
            {
                const bool* boolVal = val.get_if<bool>();
                if (!boolVal)
                    return BridgeRpcResponse::Fail("INVALID_VALUE", "Pass enabled value for '" + name + "' must be boolean.");
                const std::wstring wideName = Engine::Unicode::Utf8ToWide(name);
                bool found = false;
                for (auto& pass : passOptions)
                {
                    if (pass.Name == wideName)
                    {
                        pass.Enabled = *boolVal;
                        if (Engine::RenderPassManager::IsCreated())
                        {
                            if (auto* rp = Engine::RenderPassManager::Get().GetRenderPassByID(pass.PassID))
                                rp->SetEnabled(pass.Enabled);
                        }
                        found = true;
                        break;
                    }
                }
                if (!found)
                    return BridgeRpcResponse::Fail("INVALID_VALUE", "Unknown render pass '" + name + "'.");
            }
        }

        if (const auto s = BridgeJson::GetString(params, "raytracedShadow"))
        {
            const auto mode = ParseRaytracedMode(*s);
            if (!mode) return BridgeRpcResponse::Fail("INVALID_VALUE", "Invalid 'raytracedShadow' mode.");
            pipeline.SetRaytracedShadowMode(*mode);
        }
        if (const auto s = BridgeJson::GetString(params, "raytracedReflection"))
        {
            const auto mode = ParseRaytracedMode(*s);
            if (!mode) return BridgeRpcResponse::Fail("INVALID_VALUE", "Invalid 'raytracedReflection' mode.");
            pipeline.SetRaytracedReflectionMode(*mode);
        }
        if (const auto s = BridgeJson::GetString(params, "probeGI"))
        {
            const auto mode = ParseRaytracedMode(*s);
            if (!mode) return BridgeRpcResponse::Fail("INVALID_VALUE", "Invalid 'probeGI' mode.");
            pipeline.SetProbeGIMode(*mode);
        }
        if (const auto b = BridgeJson::GetBool(params, "probeGIDebugView"))
            pipeline.SetProbeGIDebugView(*b);

        if (const auto s = BridgeJson::GetString(params, "ambientOcclusion"))
        {
            const auto mode = ParseAmbientOcclusionMode(*s);
            if (!mode) return BridgeRpcResponse::Fail("INVALID_VALUE", "Invalid 'ambientOcclusion' mode.");
            pipeline.SetAmbientOcclusionMode(*mode);
        }
        if (const auto s = BridgeJson::GetString(params, "antiAliasing"))
        {
            const auto mode = ParseAntiAliasingMode(*s);
            if (!mode) return BridgeRpcResponse::Fail("INVALID_VALUE", "Invalid 'antiAliasing' mode.");
            pipeline.SetAntiAliasingMode(*mode);
        }
        if (const auto s = BridgeJson::GetString(params, "upscalerBackend"))
        {
            const auto backend = ParseUpscalerBackend(*s);
            if (!backend) return BridgeRpcResponse::Fail("INVALID_VALUE", "Invalid 'upscalerBackend'.");
            pipeline.SetUpscalerBackend(*backend);
        }
        if (const auto s = BridgeJson::GetString(params, "upscalingQuality"))
        {
            const auto quality = ParseUpscalingQuality(*s);
            if (!quality) return BridgeRpcResponse::Fail("INVALID_VALUE", "Invalid 'upscalingQuality'.");
            pipeline.SetUpscalingQuality(*quality);
        }

        bool numInvalid = false;
        if (const auto sharpness = GetFiniteNumber(params, "upscalingSharpness", numInvalid))
            pipeline.SetUpscalingSharpness(std::clamp(static_cast<float>(*sharpness), 0.0f, 1.0f));
        if (const auto targetFps = GetFiniteNumber(params, "dynamicResolutionTargetFps", numInvalid))
            pipeline.SetDynamicResolutionTargetFPS(std::clamp(static_cast<float>(*targetFps), 30.0f, 240.0f));
        const auto sssWidth = GetFiniteNumber(params, "subsurfaceWidth", numInvalid);
        if (numInvalid)
            return BridgeRpcResponse::Fail("INVALID_VALUE", "Numeric render settings must be finite numbers.");

        if (const auto b = BridgeJson::GetBool(params, "dynamicResolution"))
            pipeline.SetDynamicResolutionEnabled(*b);
        if (const auto b = BridgeJson::GetBool(params, "orderIndependentTransparency"))
            pipeline.SetOrderIndependentTransparency(*b);

        const auto sssEnabled = BridgeJson::GetBool(params, "subsurfaceScattering");
        if (sssEnabled || sssWidth)
        {
            pipeline.SetSubsurfaceScattering(
                sssEnabled.value_or(pipeline.IsSubsurfaceScattering()),
                sssWidth ? std::clamp(static_cast<float>(*sssWidth), 0.0f, 0.2f) : pipeline.GetSubsurfaceWidth());
        }

        return HandleViewportGetRenderSettings();
    }

    BridgeRpcResponse EditorBridgeService::HandleViewportGetPostProcess()
    {
        if (IsSceneLoadingNow())
            return BridgeRpcResponse::Fail("BUSY_SCENE_LOADING", "A scene is currently loading.");
        auto* viewport = SceneViewportPanel::GetActiveSceneViewport();
        if (!viewport)
            return BridgeRpcResponse::Fail("VIEWPORT_NOT_FOUND", "No active Scene Viewport.");

        auto* postChain = viewport->GetPostProcessChain();
        if (!postChain)
            return BridgeRpcResponse::Fail("INTERNAL_ERROR", "Post-process chain is unavailable.");

        std::string json;
        if (!postChain->GetPipeline().SaveToString(json))
            return BridgeRpcResponse::Fail("INTERNAL_ERROR", "Failed to serialize post-process pipeline.");

        BridgeJsonValue parsed;
        if (!BridgeJson::Parse(json, parsed) || !parsed.is_object())
            return BridgeRpcResponse::Fail("INTERNAL_ERROR", "Failed to parse serialized post-process JSON.");

        BridgeJsonObject result = parsed.get_object();
        result["ok"] = BridgeJson::Bool(true);
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleViewportSetPostProcess(const BridgeJsonObject& params)
    {
        if (IsSceneLoadingNow())
            return BridgeRpcResponse::Fail("BUSY_SCENE_LOADING", "A scene is currently loading.");
        auto* viewport = SceneViewportPanel::GetActiveSceneViewport();
        if (!viewport)
            return BridgeRpcResponse::Fail("VIEWPORT_NOT_FOUND", "No active Scene Viewport.");

        auto* postChain = viewport->GetPostProcessChain();
        if (!postChain)
            return BridgeRpcResponse::Fail("INTERNAL_ERROR", "Post-process chain is unavailable.");

        auto& pipeline = postChain->GetPipeline();
        std::string json;
        if (!pipeline.SaveToString(json))
            return BridgeRpcResponse::Fail("INTERNAL_ERROR", "Failed to serialize post-process pipeline.");

        BridgeJsonValue parsed;
        if (!BridgeJson::Parse(json, parsed) || !parsed.is_object())
            return BridgeRpcResponse::Fail("INTERNAL_ERROR", "Failed to parse serialized post-process JSON.");

        auto rootObj = parsed.get_object();
        auto* effectsVal = BridgeJson::Find(rootObj, "Effects");
        if (!effectsVal || !effectsVal->is_array())
            return BridgeRpcResponse::Fail("INTERNAL_ERROR", "Serialized post-process JSON has no 'Effects' array.");
        auto effectsArr = effectsVal->get_array();

        auto applyPatch = [&](const std::string& name, const std::optional<bool>& enabled, const BridgeJsonValue* paramPatch) -> BridgeRpcResponse
        {
            bool matched = false;
            std::string available;
            for (auto& item : effectsArr)
            {
                if (!item.is_object()) continue;
                auto obj = item.get_object();
                const auto curName = BridgeJson::GetString(obj, "Name");
                if (curName)
                {
                    if (!available.empty()) available += ", ";
                    available += *curName;
                }
                if (curName && *curName == name)
                {
                    if (enabled)
                        obj["Enabled"] = BridgeJson::Bool(*enabled);
                    if (paramPatch)
                    {
                        if (!paramPatch->is_object())
                            return BridgeRpcResponse::Fail("INVALID_VALUE", "'parameters' for '" + name + "' must be an object.");
                        BridgeJsonObject mergedParams;
                        if (const auto* existing = BridgeJson::Find(obj, "Parameters"); existing && existing->is_object())
                            mergedParams = existing->get_object();
                        for (const auto& [k, v] : paramPatch->get_object())
                            mergedParams[k] = v;
                        obj["Parameters"] = BridgeJson::Object(std::move(mergedParams));
                    }
                    item = BridgeJson::Object(std::move(obj));
                    matched = true;
                    break;
                }
            }
            if (!matched)
                return BridgeRpcResponse::Fail("INVALID_VALUE", "Unknown post-process effect '" + name + "'. Available: " + available);
            return BridgeRpcResponse::Ok(BridgeJson::Object({}));
        };

        if (const auto singleName = BridgeJson::GetString(params, "effectName"))
        {
            const auto err = applyPatch(*singleName, BridgeJson::GetBool(params, "enabled"), BridgeJson::Find(params, "parameters"));
            if (!err.Succeeded) return err;
        }
        else if (const auto* patchList = BridgeJson::Find(params, "effects"))
        {
            if (!patchList->is_array())
                return BridgeRpcResponse::Fail("INVALID_VALUE", "'effects' must be an array.");
            for (const auto& entry : patchList->get_array())
            {
                if (!entry.is_object())
                    return BridgeRpcResponse::Fail("INVALID_VALUE", "Each entry in 'effects' must be an object.");
                const auto& entryObj = entry.get_object();
                const auto name = BridgeJson::GetString(entryObj, "effectName").has_value()
                    ? BridgeJson::GetString(entryObj, "effectName")
                    : BridgeJson::GetString(entryObj, "Name");
                if (!name)
                    return BridgeRpcResponse::Fail("INVALID_VALUE", "Post-process entry missing 'effectName'.");
                const auto enabled = BridgeJson::GetBool(entryObj, "enabled").has_value()
                    ? BridgeJson::GetBool(entryObj, "enabled")
                    : BridgeJson::GetBool(entryObj, "Enabled");
                const auto* paramPatch = BridgeJson::Find(entryObj, "parameters")
                    ? BridgeJson::Find(entryObj, "parameters")
                    : BridgeJson::Find(entryObj, "Parameters");
                const auto err = applyPatch(*name, enabled, paramPatch);
                if (!err.Succeeded) return err;
            }
        }
        else
        {
            return BridgeRpcResponse::Fail("INVALID_VALUE", "Provide 'effectName' (with 'enabled'/'parameters') or 'effects' array.");
        }

        rootObj["Effects"] = BridgeJson::Array(std::move(effectsArr));
        const std::string updatedJson = BridgeJson::Dump(BridgeJson::Object(std::move(rootObj)), false);
        if (!pipeline.LoadFromString(updatedJson))
            return BridgeRpcResponse::Fail("INVALID_VALUE", "Failed to apply post-process settings.");

        return HandleViewportGetPostProcess();
    }

    BridgeRpcResponse EditorBridgeService::HandleEditorGetStats()
    {
        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);

        if (Engine::TimeManager::IsCreated())
        {
            const auto& tm = Engine::TimeManager::Get();
            result["fps"] = BridgeJson::Uint(tm.GetFPS());
            result["deltaTime"] = MakeDouble(tm.GetDeltaTime());
            result["totalTime"] = MakeDouble(tm.GetTotalTime());
            result["fixedStep"] = MakeDouble(tm.GetFixedStep());
            result["targetFps"] = BridgeJson::Uint(tm.GetTargetFPS());
            result["timeScale"] = MakeDouble(tm.GetTimeScale());
        }
        else
        {
            result["fps"] = BridgeJson::Uint(0);
            result["deltaTime"] = MakeDouble(0.0);
            result["totalTime"] = MakeDouble(0.0);
            result["fixedStep"] = MakeDouble(0.0);
            result["targetFps"] = BridgeJson::Uint(0);
            result["timeScale"] = MakeDouble(1.0);
        }

        result["playState"] = BridgeJson::String(PIEManager::IsCreated() ? PlayStateToString(PIEManager::Get().GetState()) : "Edit");

        std::uint64_t entityCount = 0;
        if (SceneManager::IsCreated())
        {
            if (auto* scene = SceneManager::Get().GetCurrentScene())
                entityCount = static_cast<std::uint64_t>(CollectSortedEntities(*scene).size());
        }
        result["entityCount"] = BridgeJson::Uint(entityCount);

        const Engine::RHI* rhi = Engine::Renderer::IsCreated() ? Engine::Renderer::Get().GetRHI() : nullptr;
        if (rhi != nullptr)
        {
            const Engine::RHIFrameMetrics& metrics = rhi->GetLastFrameMetrics();
            result["metricsAvailable"] = BridgeJson::Bool(metrics.Available);
            result["renderSucceeded"] = BridgeJson::Bool(metrics.RenderSucceeded);
            result["drawCalls"] = BridgeJson::Uint(metrics.DrawCalls);
            result["indexedDrawCalls"] = BridgeJson::Uint(metrics.IndexedDrawCalls);
            result["totalDrawCalls"] = BridgeJson::Uint(metrics.GetTotalDrawCalls());
            result["submittedVertices"] = BridgeJson::Uint(metrics.SubmittedVertices);
            result["submittedIndices"] = BridgeJson::Uint(metrics.SubmittedIndices);
            result["totalCpuTimeMs"] = MakeDouble(metrics.TotalCPUTimeMs);
            result["totalGpuTimeMs"] = MakeDouble(metrics.TotalGPUTimeMs);
            result["vramBudgetMB"] = BridgeJson::Uint(metrics.MemoryStats.DedicatedVRAMBudgetMB);
            result["vramUsageMB"] = BridgeJson::Uint(metrics.MemoryStats.DedicatedVRAMUsageMB);
            result["sharedSystemMemoryUsageMB"] = BridgeJson::Uint(metrics.MemoryStats.SharedSystemMemoryUsageMB);
            result["allocatedDescriptors"] = BridgeJson::Uint(metrics.MemoryStats.AllocatedDescriptors);
        }
        else
        {
            result["metricsAvailable"] = BridgeJson::Bool(false);
            result["renderSucceeded"] = BridgeJson::Bool(false);
            result["drawCalls"] = BridgeJson::Uint(0);
            result["indexedDrawCalls"] = BridgeJson::Uint(0);
            result["totalDrawCalls"] = BridgeJson::Uint(0);
            result["submittedVertices"] = BridgeJson::Uint(0);
            result["submittedIndices"] = BridgeJson::Uint(0);
            result["totalCpuTimeMs"] = MakeDouble(0.0);
            result["totalGpuTimeMs"] = MakeDouble(0.0);
            result["vramBudgetMB"] = BridgeJson::Uint(0);
            result["vramUsageMB"] = BridgeJson::Uint(0);
            result["sharedSystemMemoryUsageMB"] = BridgeJson::Uint(0);
            result["allocatedDescriptors"] = BridgeJson::Uint(0);
        }

        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleSceneRaycast(const BridgeJsonObject& params)
    {
        if (IsSceneLoadingNow())
            return BridgeRpcResponse::Fail("BUSY_SCENE_LOADING", "A scene is currently loading.");
        if (!SceneManager::IsCreated())
            return BridgeRpcResponse::Fail("NO_ACTIVE_SCENE", "SceneManager is not initialized.");

        auto* scene = SceneManager::Get().GetCurrentScene();
        if (!scene)
            return BridgeRpcResponse::Fail("NO_ACTIVE_SCENE", "No active scene is open.");

        bool vecInvalid = false;
        const auto origin = GetVec3(params, "origin", vecInvalid);
        const auto direction = GetVec3(params, "direction", vecInvalid);
        if (vecInvalid || !origin || !direction)
            return BridgeRpcResponse::Fail("INVALID_VALUE", "scene.raycast requires finite [x, y, z] 'origin' and 'direction'.");

        const float dirLenSq = glm::dot(*direction, *direction);
        if (!(dirLenSq > 1.0e-12f))
            return BridgeRpcResponse::Fail("INVALID_VALUE", "scene.raycast 'direction' must be non-zero.");

        bool numInvalid = false;
        const auto maxDistanceOpt = GetFiniteNumber(params, "maxDistance", numInvalid);
        if (numInvalid || (maxDistanceOpt && !(*maxDistanceOpt > 0.0)))
            return BridgeRpcResponse::Fail("INVALID_VALUE", "scene.raycast 'maxDistance' must be a positive finite number.");

        bool all = false;
        if (BridgeJson::Find(params, "all") != nullptr)
        {
            const auto allOpt = BridgeJson::GetBool(params, "all");
            if (!allOpt)
                return BridgeRpcResponse::Fail("INVALID_VALUE", "scene.raycast 'all' must be a boolean.");
            all = *allOpt;
        }

        const Engine::Ray ray(*origin, glm::normalize(*direction));
        const Engine::f32 maxDistance = static_cast<Engine::f32>(maxDistanceOpt.value_or(1000.0));

        std::vector<Engine::SceneRaycastHit> hits;
        if (all)
        {
            hits = Engine::PhysicsSystem::RaycastAll(*scene, ray, maxDistance);
        }
        else
        {
            Engine::SceneRaycastHit singleHit{};
            if (Engine::PhysicsSystem::Raycast(*scene, ray, singleHit, maxDistance))
                hits.push_back(singleHit);
        }

        const auto& world = scene->GetRegistry();
        BridgeJsonArray hitsJson;
        for (const auto& entry : hits)
        {
            std::uint64_t entityId = 0;
            std::string entityName;
            if (entry.Entity != entt::null && world.valid(entry.Entity))
            {
                if (const auto* idComp = world.try_get<Engine::IDComponent>(entry.Entity))
                    entityId = idComp->id;
                if (const auto* nameComp = world.try_get<Engine::NameComponent>(entry.Entity))
                    entityName = Engine::Unicode::WideToUtf8(nameComp->name);
            }

            BridgeJsonObject hitObj;
            hitObj["entityId"] = BridgeJson::Uint(entityId);
            hitObj["entityName"] = BridgeJson::String(entityName);
            hitObj["distance"] = MakeDouble(entry.Hit.distance);
            hitObj["point"] = Vec3ToJson(entry.Hit.point);
            hitObj["normal"] = Vec3ToJson(entry.Hit.normal);
            hitsJson.push_back(BridgeJson::Object(std::move(hitObj)));
        }

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["hit"] = BridgeJson::Bool(!hits.empty());
        result["count"] = BridgeJson::Uint(hits.size());
        result["hits"] = BridgeJson::Array(std::move(hitsJson));
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleSceneGetBounds(const BridgeJsonObject& params)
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
            return BridgeRpcResponse::Fail("INVALID_VALUE", "scene.get_bounds requires positive integer 'entityId'.");

        const Engine::Entity entity = scene->FindEntityById(*entityId);
        if (!entity)
            return BridgeRpcResponse::Fail("ENTITY_NOT_FOUND", "Entity " + std::to_string(*entityId) + " was not found.");

        const auto& world = scene->GetRegistry();
        const entt::entity handle = entity.GetEntityHandle();
        Engine::mat4 worldMatrix(1.0f);
        if (const auto* wt = world.try_get<Engine::WorldTransformComponent>(handle))
            worldMatrix = wt->worldMatrix;
        else
            (void)Engine::TransformSystem::TryGetWorldMatrix(world, handle, worldMatrix);

        const Engine::vec3 worldPosition(worldMatrix[3]);

        Engine::BoundingBox worldBounds;
        bool hasBounds = false;

        if (const auto* smr = world.try_get<Engine::StaticMeshRendererComponent>(handle))
        {
            if (const Engine::Mesh* mesh = smr->meshHandle.Get())
            {
                Engine::BoundingBox localBox(mesh->GetMin(), mesh->GetMax());
                Engine::BoundingBox transformed;
                if (localBox.TryTransformToAABB(worldMatrix, transformed))
                    MergeBoundingBox(worldBounds, hasBounds, transformed);
            }
        }

        if (const auto* skmr = world.try_get<Engine::SkinnedMeshRendererComponent>(handle))
        {
            const Engine::Mesh* mesh = skmr->meshHandle.Get();
            if (skmr->runtimeEquipment.isEquipped && skmr->runtimeEquipment.mesh.IsValid())
                mesh = skmr->runtimeEquipment.mesh.Get();
            if (mesh)
            {
                Engine::BoundingBox localBox(mesh->GetMin(), mesh->GetMax());
                Engine::BoundingBox transformed;
                if (localBox.TryTransformToAABB(worldMatrix, transformed))
                    MergeBoundingBox(worldBounds, hasBounds, transformed);
            }
        }

        if (const auto* collider = world.try_get<Engine::ColliderComponent>(handle))
        {
            Engine::BoundingBox localBox;
            Engine::BoundingBox transformed;
            if (ComputeLocalColliderBounds(*collider, localBox) && localBox.TryTransformToAABB(worldMatrix, transformed))
                MergeBoundingBox(worldBounds, hasBounds, transformed);
        }

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["entityId"] = BridgeJson::Uint(*entityId);
        result["hasBounds"] = BridgeJson::Bool(hasBounds);
        result["worldPosition"] = Vec3ToJson(worldPosition);
        if (hasBounds)
        {
            result["min"] = Vec3ToJson(worldBounds.min);
            result["max"] = Vec3ToJson(worldBounds.max);
            result["center"] = Vec3ToJson(worldBounds.Center());
            result["extents"] = Vec3ToJson(worldBounds.Extent());
        }
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleViewportCapture(const BridgeJsonObject& params)
    {
        if (!ImGuiManager::IsCreated())
            return BridgeRpcResponse::Fail("EDITOR_UI_UNAVAILABLE", "ImGuiManager is not initialized.");

        const std::string view = Engine::ToLowerAscii(BridgeJson::GetString(params, "view").value_or("scene"));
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

        const std::string action = Engine::ToLowerAscii(*actionOpt);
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

    BridgeRpcResponse EditorBridgeService::HandlePieInjectInput(const BridgeJsonObject& params)
    {
        if (!PIEManager::IsCreated())
            return BridgeRpcResponse::Fail("PIE_UNAVAILABLE", "PIEManager is not initialized.");
        if (IsSceneLoadingNow())
            return BridgeRpcResponse::Fail("BUSY_SCENE_LOADING", "Cannot inject PIE input while a scene is loading.");
        if (IsHotReloadingNow())
            return BridgeRpcResponse::Fail("BUSY_HOT_RELOAD", "Cannot inject PIE input while hot reload is in progress.");
        if (PIEManager::Get().IsEditing())
            return BridgeRpcResponse::Fail("INVALID_PIE_STATE", "pie.inject_input requires PIE to be active (Play or Pause).");
        if (!Engine::InputManager::IsCreated())
            return BridgeRpcResponse::Fail("INPUT_UNAVAILABLE", "InputManager is not initialized.");

        auto parseOptionalBool = [&](std::string_view key, std::optional<bool>& out) -> bool
        {
            if (BridgeJson::Find(params, key) == nullptr) return true;
            const auto val = BridgeJson::GetBool(params, key);
            if (!val) return false;
            out = *val;
            return true;
        };

        std::optional<bool> enabled, gameplayInput, clear;
        if (!parseOptionalBool("enabled", enabled) || !parseOptionalBool("gameplayInput", gameplayInput) ||
            !parseOptionalBool("clear", clear))
        {
            return BridgeRpcResponse::Fail("INVALID_VALUE", "'enabled', 'gameplayInput' and 'clear' must be booleans.");
        }

        bool vecInvalid = false;
        const auto mouseDelta = GetVec2(params, "mouseDelta", vecInvalid);
        const auto mouseScroll = GetVec2(params, "mouseScroll", vecInvalid);
        if (vecInvalid)
            return BridgeRpcResponse::Fail("INVALID_VALUE", "'mouseDelta' and 'mouseScroll' must be [x, y] finite number arrays.");

        std::vector<std::pair<Engine::EKeyCode, bool>> keyEvents;
        if (const BridgeJsonValue* keysVal = BridgeJson::Find(params, "keys"))
        {
            const auto* arr = keysVal->get_if<BridgeJsonArray>();
            if (!arr)
                return BridgeRpcResponse::Fail("INVALID_VALUE", "'keys' must be an array of { key, pressed } objects.");
            for (const auto& item : *arr)
            {
                if (!item.is_object())
                    return BridgeRpcResponse::Fail("INVALID_VALUE", "Each entry in 'keys' must be an object with 'key' and 'pressed'.");
                const auto& obj = item.get_object();
                const auto keyStr = BridgeJson::GetString(obj, "key");
                const auto pressed = BridgeJson::GetBool(obj, "pressed");
                if (!keyStr || keyStr->empty() || !pressed)
                    return BridgeRpcResponse::Fail("INVALID_VALUE", "Each entry in 'keys' requires string 'key' and boolean 'pressed'.");
                const Engine::EKeyCode code = Engine::StringToEngineKeyCode(*keyStr);
                if (code == Engine::EKeyCode::Unknown)
                    return BridgeRpcResponse::Fail("INVALID_VALUE", "Unknown key name '" + *keyStr + "'.");
                keyEvents.emplace_back(code, *pressed);
            }
        }

        std::vector<std::pair<Engine::EMouseButton, bool>> mouseEvents;
        if (const BridgeJsonValue* buttonsVal = BridgeJson::Find(params, "mouseButtons"))
        {
            const auto* arr = buttonsVal->get_if<BridgeJsonArray>();
            if (!arr)
                return BridgeRpcResponse::Fail("INVALID_VALUE", "'mouseButtons' must be an array of { button, pressed } objects.");
            for (const auto& item : *arr)
            {
                if (!item.is_object())
                    return BridgeRpcResponse::Fail("INVALID_VALUE", "Each entry in 'mouseButtons' must be an object with 'button' and 'pressed'.");
                const auto& obj = item.get_object();
                const auto btnStr = BridgeJson::GetString(obj, "button");
                const auto pressed = BridgeJson::GetBool(obj, "pressed");
                if (!btnStr || btnStr->empty() || !pressed)
                    return BridgeRpcResponse::Fail("INVALID_VALUE", "Each entry in 'mouseButtons' requires string 'button' and boolean 'pressed'.");
                const Engine::EMouseButton btn = ParseMouseButton(*btnStr);
                if (btn == Engine::EMouseButton::Count)
                    return BridgeRpcResponse::Fail("INVALID_VALUE", "Unknown mouse button '" + *btnStr + "'.");
                mouseEvents.emplace_back(btn, *pressed);
            }
        }

        auto& input = Engine::InputManager::Get();
        if (clear && *clear)
            input.ClearVirtualInput();
        if (enabled)
            input.SetVirtualInputEnabled(*enabled);
        if (gameplayInput)
            input.SetVirtualGameplayInput(*gameplayInput);

        for (const auto& [code, pressed] : keyEvents)
            input.SetVirtualKey(code, pressed);
        for (const auto& [btn, pressed] : mouseEvents)
            input.SetVirtualMouseButton(btn, pressed);
        if (mouseDelta)
            input.AddVirtualMouseDelta(*mouseDelta);
        if (mouseScroll)
            input.AddVirtualMouseScroll(*mouseScroll);

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["virtualInputEnabled"] = BridgeJson::Bool(input.IsVirtualInputEnabled());
        result["gameplayInputEnabled"] = BridgeJson::Bool(input.IsGameplayInputEnabled());
        result["keysApplied"] = BridgeJson::Uint(keyEvents.size());
        result["mouseButtonsApplied"] = BridgeJson::Uint(mouseEvents.size());
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandlePieSetTimeScale(const BridgeJsonObject& params)
    {
        if (!Engine::TimeManager::IsCreated())
            return BridgeRpcResponse::Fail("TIME_UNAVAILABLE", "TimeManager is not initialized.");

        bool invalid = false;
        const auto scaleOpt = GetFiniteNumber(params, "scale", invalid);
        if (invalid || !scaleOpt)
            return BridgeRpcResponse::Fail("INVALID_VALUE", "pie.set_time_scale requires finite number 'scale'.");

        auto& tm = Engine::TimeManager::Get();
        if (!tm.SetTimeScale(static_cast<Engine::f32>(*scaleOpt)))
            return BridgeRpcResponse::Fail("INVALID_VALUE", "Time scale must be a finite number within [0.0, 10.0].");

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["timeScale"] = MakeDouble(tm.GetTimeScale());
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleTerrainGetInfo(const BridgeJsonObject& params)
    {
        if (IsSceneLoadingNow())
            return BridgeRpcResponse::Fail("BUSY_SCENE_LOADING", "A scene is currently loading.");
        if (!SceneManager::IsCreated())
            return BridgeRpcResponse::Fail("NO_ACTIVE_SCENE", "SceneManager is not initialized.");

        auto* scene = SceneManager::Get().GetCurrentScene();
        if (!scene)
            return BridgeRpcResponse::Fail("NO_ACTIVE_SCENE", "No active scene is open.");

        std::optional<std::uint64_t> entityIdFilter;
        if (BridgeJson::Find(params, "entityId") != nullptr)
        {
            entityIdFilter = BridgeJson::GetUint64(params, "entityId");
            if (!entityIdFilter || *entityIdFilter == 0)
                return BridgeRpcResponse::Fail("INVALID_PARAMS", "terrain.get_info 'entityId' must be a positive integer.");
        }

        const auto& world = scene->GetRegistry();
        const auto allEntities = CollectSortedEntities(*scene);

        // Pre-count landscape child tiles for each LandscapeComponent entity.
        std::unordered_map<entt::entity, std::uint64_t> landscapeTileCounts;
        for (const auto& [persistentId, handle] : allEntities)
        {
            if (!world.all_of<Engine::TerrainComponent>(handle)) continue;
            const entt::entity owner = Engine::TerrainUtility::FindOwningLandscape(world, handle);
            if (owner != entt::null)
                ++landscapeTileCounts[owner];
        }

        BridgeJsonArray terrainsJson;
        BridgeJsonArray landscapesJson;
        for (const auto& [persistentId, handle] : allEntities)
        {
            if (entityIdFilter.has_value() && persistentId != *entityIdFilter) continue;

            std::string name;
            if (const auto* nameComp = world.try_get<Engine::NameComponent>(handle))
                name = Engine::Unicode::WideToUtf8(nameComp->name);

            if (const auto* terrain = world.try_get<Engine::TerrainComponent>(handle))
            {
                const entt::entity ownerLandscape = Engine::TerrainUtility::FindOwningLandscape(world, handle);

                BridgeJsonObject obj;
                obj["entityId"] = BridgeJson::Uint(persistentId);
                obj["name"] = BridgeJson::String(name);
                obj["width"] = MakeDouble(terrain->Width);
                obj["length"] = MakeDouble(terrain->Length);
                obj["maxHeight"] = MakeDouble(terrain->MaxHeight);
                obj["resolution"] = BridgeJson::Uint(terrain->Resolution);
                obj["chunkCountPerAxis"] = BridgeJson::Uint(terrain->ChunkCountPerAxis);
                obj["enableChunkLOD"] = BridgeJson::Bool(terrain->EnableChunkLOD);
                obj["tileX"] = BridgeJson::Int(terrain->TileX);
                obj["tileZ"] = BridgeJson::Int(terrain->TileZ);
                obj["isTilePinned"] = BridgeJson::Bool(terrain->IsTilePinned);
                obj["layerCount"] = BridgeJson::Uint(terrain->Layers.size());
                obj["foliageLayerCount"] = BridgeJson::Uint(terrain->FoliageLayers.size());
                obj["enableGpuFoliage"] = BridgeJson::Bool(terrain->EnableGpuFoliage);
                obj["hasHeightData"] = BridgeJson::Bool(!terrain->HeightData.empty());
                obj["hasSplatData"] = BridgeJson::Bool(!terrain->SplatData.empty());
                obj["isDataDirty"] = BridgeJson::Bool(terrain->IsDataDirty);
                obj["dataPath"] = BridgeJson::String(terrain->DataPath);
                obj["isLandscapeTile"] = BridgeJson::Bool(ownerLandscape != entt::null);
                if (ownerLandscape != entt::null && world.valid(ownerLandscape))
                {
                    if (const auto* lid = world.try_get<Engine::IDComponent>(ownerLandscape))
                        obj["landscapeEntityId"] = BridgeJson::Uint(lid->id);
                }
                if (const auto* wt = world.try_get<Engine::WorldTransformComponent>(handle))
                    obj["worldPosition"] = Vec3ToJson(Engine::vec3(wt->worldMatrix[3]));
                terrainsJson.push_back(BridgeJson::Object(std::move(obj)));
            }

            if (const auto* landscape = world.try_get<Engine::LandscapeComponent>(handle))
            {
                BridgeJsonObject obj;
                obj["entityId"] = BridgeJson::Uint(persistentId);
                obj["name"] = BridgeJson::String(name);
                obj["tileWidth"] = MakeDouble(landscape->TileWidth);
                obj["tileLength"] = MakeDouble(landscape->TileLength);
                obj["maxHeight"] = MakeDouble(landscape->MaxHeight);
                obj["tileResolution"] = BridgeJson::Uint(landscape->TileResolution);
                obj["chunkCountPerAxis"] = BridgeJson::Uint(landscape->ChunkCountPerAxis);
                obj["enableChunkLOD"] = BridgeJson::Bool(landscape->EnableChunkLOD);
                obj["layerCount"] = BridgeJson::Uint(landscape->Layers.size());
                obj["foliageLayerCount"] = BridgeJson::Uint(landscape->FoliageLayers.size());
                obj["enableGpuFoliage"] = BridgeJson::Bool(landscape->EnableGpuFoliage);
                const auto tileIt = landscapeTileCounts.find(handle);
                obj["tileCount"] = BridgeJson::Uint(tileIt != landscapeTileCounts.end() ? tileIt->second : 0ULL);
                landscapesJson.push_back(BridgeJson::Object(std::move(obj)));
            }
        }

        if (entityIdFilter.has_value() && terrainsJson.empty() && landscapesJson.empty())
        {
            if (!scene->FindEntityById(*entityIdFilter))
                return BridgeRpcResponse::Fail("ENTITY_NOT_FOUND", "Entity " + std::to_string(*entityIdFilter) + " was not found.");
            return BridgeRpcResponse::Fail("INVALID_COMPONENT",
                "Entity " + std::to_string(*entityIdFilter) + " does not have TerrainComponent or LandscapeComponent.");
        }

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["terrainCount"] = BridgeJson::Uint(terrainsJson.size());
        result["terrains"] = BridgeJson::Array(std::move(terrainsJson));
        result["landscapeCount"] = BridgeJson::Uint(landscapesJson.size());
        result["landscapes"] = BridgeJson::Array(std::move(landscapesJson));
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleTerrainSampleHeight(const BridgeJsonObject& params)
    {
        if (IsSceneLoadingNow())
            return BridgeRpcResponse::Fail("BUSY_SCENE_LOADING", "A scene is currently loading.");
        if (!SceneManager::IsCreated())
            return BridgeRpcResponse::Fail("NO_ACTIVE_SCENE", "SceneManager is not initialized.");

        auto* scene = SceneManager::Get().GetCurrentScene();
        if (!scene)
            return BridgeRpcResponse::Fail("NO_ACTIVE_SCENE", "No active scene is open.");

        bool invalid = false;
        const auto worldX = GetFiniteNumber(params, "worldX", invalid);
        const auto worldZ = GetFiniteNumber(params, "worldZ", invalid);
        if (invalid || !worldX || !worldZ)
            return BridgeRpcResponse::Fail("INVALID_PARAMS", "terrain.sample_height requires finite numbers 'worldX' and 'worldZ'.");

        const auto& world = scene->GetRegistry();
        Engine::TerrainSurfaceSample sample{};
        const bool hit = Engine::TerrainUtility::SampleSceneHeightWorld(
            world, static_cast<Engine::f32>(*worldX), static_cast<Engine::f32>(*worldZ), sample);

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["hit"] = BridgeJson::Bool(hit);
        result["worldX"] = MakeDouble(*worldX);
        result["worldZ"] = MakeDouble(*worldZ);
        if (hit)
        {
            std::uint64_t tileEntityId = 0;
            if (sample.TileEntity != entt::null && world.valid(sample.TileEntity))
            {
                if (const auto* idComp = world.try_get<Engine::IDComponent>(sample.TileEntity))
                    tileEntityId = idComp->id;
            }
            result["worldY"] = MakeDouble(sample.WorldY);
            result["normHeight"] = MakeDouble(sample.NormHeight);
            result["attribute"] = BridgeJson::String(TerrainAttributeToString(sample.Attribute));
            result["tileEntityId"] = BridgeJson::Uint(tileEntityId);
        }
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleTerrainSculpt(const BridgeJsonObject& params)
    {
        Engine::Scene* scene = nullptr;
        SceneEditHistory* history = nullptr;
        if (auto gateError = CheckSceneEditGates(scene, history))
            return *gateError;

        const auto entityId = BridgeJson::GetUint64(params, "entityId");
        if (!entityId || *entityId == 0)
            return BridgeRpcResponse::Fail("INVALID_PARAMS", "terrain.sculpt requires positive integer 'entityId'.");

        const auto modeOpt = BridgeJson::GetString(params, "mode");
        if (!modeOpt || modeOpt->empty())
            return BridgeRpcResponse::Fail("INVALID_PARAMS", "terrain.sculpt requires string 'mode'.");

        const auto brushMode = ParseTerrainBrushMode(*modeOpt);
        if (!brushMode)
            return BridgeRpcResponse::Fail("INVALID_PARAMS", "Unsupported terrain brush mode '" + *modeOpt + "'.");

        bool invalid = false;
        const auto worldPos = GetVec3(params, "worldPos", invalid);
        const auto radius = GetFiniteNumber(params, "radius", invalid);
        const auto strength = GetFiniteNumber(params, "strength", invalid);
        const auto falloff = GetFiniteNumber(params, "falloff", invalid);
        const auto targetHeight = GetFiniteNumber(params, "targetHeight", invalid);
        const auto dtOpt = GetFiniteNumber(params, "dt", invalid);
        if (invalid || !worldPos || !radius || !(*radius > 0.0) || (dtOpt && !(*dtOpt > 0.0)))
            return BridgeRpcResponse::Fail("INVALID_PARAMS", "terrain.sculpt requires valid 'worldPos' [x,y,z] and positive 'radius' (and positive optional 'dt').");

        const Engine::Entity entity = scene->FindEntityById(*entityId);
        if (!entity)
            return BridgeRpcResponse::Fail("ENTITY_NOT_FOUND", "Entity " + std::to_string(*entityId) + " was not found.");

        auto& world = scene->GetRegistry();
        const entt::entity handle = entity.GetEntityHandle();
        auto* terrain = world.try_get<Engine::TerrainComponent>(handle);
        if (!terrain)
            return BridgeRpcResponse::Fail("INVALID_COMPONENT", "Entity " + std::to_string(*entityId) + " does not have TerrainComponent.");

        Engine::TransformSystem::UpdateHierarchy(world);
        Engine::mat4 worldMatrix(1.0f);
        if (const auto* wt = world.try_get<Engine::WorldTransformComponent>(handle))
            worldMatrix = wt->worldMatrix;

        Engine::TerrainBrushParams brushParams{};
        brushParams.Mode = *brushMode;
        brushParams.Radius = static_cast<Engine::f32>(*radius);
        brushParams.Strength = static_cast<Engine::f32>(strength.value_or(5.0));
        brushParams.Falloff = static_cast<Engine::f32>(std::clamp(falloff.value_or(0.5), 0.0, 1.0));
        brushParams.TargetHeight = static_cast<Engine::f32>(targetHeight.value_or(0.0));
        const float dt = static_cast<float>(dtOpt.value_or(0.1));

        bool applied = false;
        Engine::uint32 seamsSynced = 0;
        {
            const std::string label = BridgeJson::GetString(params, "label").value_or("AI Bridge: terrain.sculpt");
            SceneEditScope editScope(*history, *scene, label);

            applied = Engine::TerrainUtility::ApplyBrush(*terrain, *worldPos, worldMatrix, brushParams, dt);
            if (applied)
            {
                if (!terrain->IsDirty) terrain->MarkHeightDirty();
                terrain->IsDataDirty = true;
                seamsSynced = Engine::TerrainUtility::SyncSceneTerrainSeams(world, handle);
            }
        }

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["entityId"] = BridgeJson::Uint(*entityId);
        result["mode"] = BridgeJson::String(Engine::ToLowerAscii(*modeOpt));
        result["applied"] = BridgeJson::Bool(applied);
        result["seamsSynced"] = BridgeJson::Uint(seamsSynced);
        result["canUndo"] = BridgeJson::Bool(history->CanUndo());
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleTerrainPaintLayer(const BridgeJsonObject& params)
    {
        Engine::Scene* scene = nullptr;
        SceneEditHistory* history = nullptr;
        if (auto gateError = CheckSceneEditGates(scene, history))
            return *gateError;

        const auto entityId = BridgeJson::GetUint64(params, "entityId");
        if (!entityId || *entityId == 0)
            return BridgeRpcResponse::Fail("INVALID_PARAMS", "terrain.paint_layer requires positive integer 'entityId'.");

        const auto layerIndexOpt = BridgeJson::GetUint64(params, "layerIndex");
        if (!layerIndexOpt || *layerIndexOpt >= Engine::TerrainComponent::MaxLayers)
            return BridgeRpcResponse::Fail("INVALID_PARAMS", "terrain.paint_layer requires 'layerIndex' in range [0, 7].");

        bool invalid = false;
        const auto worldPos = GetVec3(params, "worldPos", invalid);
        const auto radius = GetFiniteNumber(params, "radius", invalid);
        const auto intensityOpt = GetFiniteNumber(params, "intensity", invalid);
        const auto falloffOpt = GetFiniteNumber(params, "falloff", invalid);
        if (invalid || !worldPos || !radius || !(*radius > 0.0) || (intensityOpt && !(*intensityOpt > 0.0)))
            return BridgeRpcResponse::Fail("INVALID_PARAMS", "terrain.paint_layer requires valid 'worldPos' [x,y,z] and positive 'radius' (and positive optional 'intensity').");

        const Engine::Entity entity = scene->FindEntityById(*entityId);
        if (!entity)
            return BridgeRpcResponse::Fail("ENTITY_NOT_FOUND", "Entity " + std::to_string(*entityId) + " was not found.");

        auto& world = scene->GetRegistry();
        const entt::entity handle = entity.GetEntityHandle();
        auto* terrain = world.try_get<Engine::TerrainComponent>(handle);
        if (!terrain)
            return BridgeRpcResponse::Fail("INVALID_COMPONENT", "Entity " + std::to_string(*entityId) + " does not have TerrainComponent.");

        Engine::TransformSystem::UpdateHierarchy(world);
        Engine::mat4 worldMatrix(1.0f);
        if (const auto* wt = world.try_get<Engine::WorldTransformComponent>(handle))
            worldMatrix = wt->worldMatrix;

        const Engine::uint32 layerIndex = static_cast<Engine::uint32>(*layerIndexOpt);
        const Engine::f32 paintRadius = static_cast<Engine::f32>(*radius);
        const Engine::f32 intensity = static_cast<Engine::f32>(intensityOpt.value_or(1.0));
        const Engine::f32 falloff = static_cast<Engine::f32>(std::clamp(falloffOpt.value_or(0.5), 0.0, 1.0));

        bool applied = false;
        {
            const std::string label = BridgeJson::GetString(params, "label").value_or("AI Bridge: terrain.paint_layer");
            SceneEditScope editScope(*history, *scene, label);

            applied = Engine::TerrainUtility::ApplyPaint(*terrain, *worldPos, worldMatrix, layerIndex, paintRadius, intensity, falloff);
            if (applied)
            {
                if (!terrain->IsSplatDirty) terrain->MarkSplatDirty();
                terrain->IsDataDirty = true;
                (void)Engine::TerrainUtility::SyncSceneTerrainSeams(world, handle);
            }
        }

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["entityId"] = BridgeJson::Uint(*entityId);
        result["layerIndex"] = BridgeJson::Uint(layerIndex);
        result["applied"] = BridgeJson::Bool(applied);
        result["canUndo"] = BridgeJson::Bool(history->CanUndo());
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }
}
