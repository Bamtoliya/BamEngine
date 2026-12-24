#include "EditorBridgeServiceInternal.h"

namespace Editor::EditorBridgeDetail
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
            BridgeJsonArray* outValidProperties)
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

            if (opName == "instantiate_model")
            {
                const auto uri = BridgeJson::GetString(opObj, "uri");
                if (!uri || uri->empty())
                {
                    res.ErrorCode = "MISSING_FIELD";
                    res.ErrorMessage = "instantiate_model requires string field 'uri'.";
                    return res;
                }

                bool expandHierarchy = true; // preserve the existing bridge contract
                if (BridgeJson::Find(opObj, "placement") != nullptr)
                {
                    const auto placement = BridgeJson::GetString(opObj, "placement");
                    if (!placement || (*placement != "compact" && *placement != "expanded"))
                    {
                        res.ErrorCode = "INVALID_VALUE";
                        res.ErrorMessage = "instantiate_model 'placement' must be 'compact' or 'expanded'.";
                        return res;
                    }
                    expandHierarchy = *placement == "expanded";
                }

                Engine::Entity parent{};
                std::uint64_t parentId = 0;
                if (BridgeJson::Find(opObj, "parentId") != nullptr || BridgeJson::Find(opObj, "parentRef") != nullptr)
                {
                    parent = ResolveTargetEntity(scene, opObj, "parentId", "parentRef", refMap, true,
                        parentId, res.ErrorCode, res.ErrorMessage);
                    if (!res.ErrorCode.empty()) return res;
                }

                const std::wstring wideUri = Engine::Unicode::Utf8ToWide(*uri);
                Engine::ResourceHandle<Engine::Model> modelHandle(Engine::ResourceManager::Get().LoadFile(wideUri));
                if (!modelHandle.IsValid())
                {
                    res.ErrorCode = "MODEL_LOAD_FAILED";
                    res.ErrorMessage = "Failed to load .bammodel resource '" + *uri + "'.";
                    return res;
                }

                Engine::Entity instantiatedRoot = EntityFactory::InstantiateModelEntity(&scene, modelHandle, expandHierarchy);
                if (!instantiatedRoot)
                {
                    res.ErrorCode = "MODEL_INSTANTIATE_FAILED";
                    res.ErrorMessage = "Failed to instantiate model '" + *uri + "'.";
                    return res;
                }

                const entt::entity rootHandle = instantiatedRoot.GetEntityHandle();
                if (parent && parent.GetEntityHandle() != entt::null)
                {
                    const auto reparent = scene.ReparentEntity(instantiatedRoot, parent);
                    if (reparent != Engine::EntityReparentResult::Success && reparent != Engine::EntityReparentResult::Unchanged)
                    {
                        res.ErrorCode = ReparentResultToCode(reparent);
                        res.ErrorMessage = "Failed to reparent instantiated model.";
                        return res;
                    }
                }

                if (const auto customName = BridgeJson::GetString(opObj, "name"); customName && !customName->empty())
                {
                    if (auto* nameComp = world.try_get<Engine::NameComponent>(rootHandle))
                        nameComp->name = Engine::Unicode::Utf8ToWide(*customName);
                }

                if (auto* tf = world.try_get<Engine::TransformComponent>(rootHandle))
                {
                    bool invalidNum = false;
                    if (const auto pos = GetVec3(opObj, "position", invalidNum))
                        tf->position = *pos;
                    else if (invalidNum)
                    {
                        res.ErrorCode = "INVALID_VALUE";
                        res.ErrorMessage = "instantiate_model 'position' must be a 3-element number array.";
                        return res;
                    }

                    invalidNum = false;
                    if (const auto rot = GetVec3(opObj, "eulerRotation", invalidNum))
                    {
                        if (!tf->SetEulerRotation(*rot))
                        {
                            res.ErrorCode = "INVALID_VALUE";
                            res.ErrorMessage = "instantiate_model 'eulerRotation' contains invalid rotation values.";
                            return res;
                        }
                    }
                    else if (invalidNum)
                    {
                        res.ErrorCode = "INVALID_VALUE";
                        res.ErrorMessage = "instantiate_model 'eulerRotation' must be a 3-element number array.";
                        return res;
                    }

                    invalidNum = false;
                    if (const auto scl = GetVec3(opObj, "scale", invalidNum))
                        tf->scale = *scl;
                    else if (invalidNum)
                    {
                        res.ErrorCode = "INVALID_VALUE";
                        res.ErrorMessage = "instantiate_model 'scale' must be a 3-element number array.";
                        return res;
                    }
                }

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
            return EditorBridgeViewModel::NormalizeSlashes(text);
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
            return EditorBridgeViewModel::ClassifyAssetKindFromFilename(filenameUtf8);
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
