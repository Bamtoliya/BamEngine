#include "SceneCommands.h"
#include "JsonHelpers.h"

#include "FlagComponent.h"
#include "HierarchyComponent.h"
#include "IDComponent.h"
#include "NameComponent.h"
#include "PlatformPath.h"
#include "PrefabFile.h"
#include "RectTransformComponent.h"
#include "ReflectionRegistry.h"
#include "ResourceReference.h"
#include "Scene.h"
#include "TransformComponent.h"
#include "Unicode.h"
#include "UnknownComponentsComponent.h"
#include "WorldTransformComponent.h"

#include <archive/JsonArchive.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace bamtool
{
    namespace
    {
        struct SceneDeleter
        {
            void operator()(Engine::Scene* scene) const
            {
                if (scene != nullptr) scene->Release();
            }
        };
        using ScenePtr = std::unique_ptr<Engine::Scene, SceneDeleter>;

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

        std::filesystem::path ResolveScenePath(const std::string& sceneArg)
        {
            const std::wstring wideArg = Engine::Unicode::Utf8ToWide(sceneArg);
            if (Engine::PlatformPath::IsVirtualUri(wideArg))
            {
                return Engine::PlatformPath::Normalize(Engine::PlatformPath::ResolveUri(wideArg));
            }
            const std::filesystem::path raw(wideArg);
            if (raw.is_absolute())
            {
                return Engine::PlatformPath::Normalize(raw);
            }
            return Engine::PlatformPath::Normalize(std::filesystem::current_path() / raw);
        }

        void PrintJsonStdout(const JsonValue& document, bool pretty)
        {
            std::cout << DumpJson(document, pretty) << '\n';
        }

        JsonObject MakeDiagnostic(std::string severity, std::string code, std::string message,
            std::string file = "", std::uint64_t entityId = 0, std::string component = "",
            std::string field = "", std::string uri = "")
        {
            JsonObject diag;
            diag["severity"] = MakeString(std::move(severity));
            diag["code"] = MakeString(std::move(code));
            diag["message"] = MakeString(std::move(message));
            if (!file.empty()) diag["file"] = MakeString(std::move(file));
            if (entityId != 0) diag["entityId"] = MakeUint(entityId);
            if (!component.empty()) diag["component"] = MakeString(std::move(component));
            if (!field.empty()) diag["field"] = MakeString(std::move(field));
            if (!uri.empty()) diag["uri"] = MakeString(std::move(uri));
            return diag;
        }

        struct LoadedSceneResult
        {
            ScenePtr Scene;
            archive::ArchiveResult LoadResult;
            std::filesystem::path ResolvedPath;
            bool FileExists = false;
            bool JsonDecoded = false;
            JsonArray MissingResourceDiagnostics;
        };

        LoadedSceneResult LoadSceneFromDisk(const std::string& sceneArg, bool allowLenientRecovery)
        {
            LoadedSceneResult out;
            out.ResolvedPath = ResolveScenePath(sceneArg);

            std::error_code ec;
            out.FileExists = std::filesystem::exists(out.ResolvedPath, ec) && !ec &&
                !std::filesystem::is_directory(out.ResolvedPath, ec);
            if (!out.FileExists)
            {
                out.LoadResult = { archive::ArchiveErrorCode::FileOpenFailed, "SceneFile" };
                return out;
            }

            archive::JsonArchive reader;
            out.LoadResult = reader.LoadFromFile(out.ResolvedPath);
            if (!out.LoadResult)
            {
                return out;
            }
            out.JsonDecoded = true;

            auto readContext = Engine::MakeResourceReadContext(out.ResolvedPath);
            reader.SetReadContext(&readContext);

            Engine::Scene* rawScene = nullptr;
#if BAM_EDITOR
            if (allowLenientRecovery)
            {
                Engine::MissingResourceRecoveryContext recovery;
                {
                    Engine::MissingResourceRecoveryScope scope(&recovery);
                    out.LoadResult = Engine::Scene::CreateFromArchive(reader, rawScene);
                }
                for (const auto& entry : recovery.Entries)
                {
                    const std::string uriUtf8 = Engine::Unicode::WideToUtf8(
                        !entry.AssetPath.empty() ? entry.AssetPath : entry.AssetKey);
                    JsonObject diag = MakeDiagnostic(
                        "error",
                        "RESOURCE_NOT_FOUND",
                        "Referenced resource could not be resolved.",
                        sceneArg,
                        entry.EntityPersistentId,
                        entry.ComponentType,
                        entry.PropertyName,
                        uriUtf8
                    );
                    if (!entry.ExpectedResourceType.empty())
                    {
                        diag["expectedResourceType"] = MakeString(entry.ExpectedResourceType);
                    }
                    out.MissingResourceDiagnostics.push_back(MakeObject(std::move(diag)));
                }
            }
            else
            {
                out.LoadResult = Engine::Scene::CreateFromArchive(reader, rawScene);
            }
#else
            (void)allowLenientRecovery;
            out.LoadResult = Engine::Scene::CreateFromArchive(reader, rawScene);
#endif
            reader.ClearReadContext();
            out.Scene.reset(rawScene);
            return out;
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
            entt::entity handle, JsonValue& outData, std::string& outError)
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

            JsonValue parsed;
            if (!ParseJson(jsonText, parsed) || !parsed.is_object())
            {
                outError = "Failed to parse serialized component JSON.";
                return false;
            }

            const auto& rootObj = parsed.get_object();
            const JsonValue* dataField = FindField(rootObj, "Data");
            if (dataField == nullptr)
            {
                outData = MakeObject();
                return true;
            }

            outData = *dataField;
            return true;
        }

        bool ApplyComponentJsonPatch(const Engine::ComponentReflectionEntry& entry, entt::registry& world,
            entt::entity handle, const JsonObject& patchObj, std::string& outCode, std::string& outMessage,
            JsonArray* outValidProperties = nullptr)
        {
            // 1. 존재하지 않는 프로퍼티 키를 사전에 차단(Fail-Loud)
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
                            outValidProperties->push_back(MakeString(validName));
                        }
                    }
                    return false;
                }
            }

            // 2. 기존 컴포넌트 상태를 JSON 객체로 직렬화
            JsonValue currentData;
            std::string serializeError;
            if (!SerializeComponentData(entry, world, handle, currentData, serializeError))
            {
                outCode = "SERIALIZATION_FAILED";
                outMessage = "Could not serialize current component state: " + serializeError;
                return false;
            }

            if (!currentData.is_object())
            {
                currentData = MakeObject();
            }

            // 3. 패치 키 머지
            JsonObject& mergedObj = currentData.get_object();
            for (const auto& [key, value] : patchObj)
            {
                mergedObj[key] = value;
            }

            JsonObject envelope;
            envelope["Data"] = std::move(currentData);
            const std::string mergedJson = DumpJson(MakeObject(std::move(envelope)), false);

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

        bool ReadTextFileOrStdin(const std::string& pathOrDash, std::string& outText, std::string& outError)
        {
            if (pathOrDash == "-")
            {
                std::ostringstream buffer;
                buffer << std::cin.rdbuf();
                outText = buffer.str();
                return true;
            }

            const std::filesystem::path filePath(Engine::Unicode::Utf8ToWide(pathOrDash));
            std::ifstream input(filePath, std::ios::binary);
            if (!input.is_open())
            {
                outError = "Cannot open ops file: " + pathOrDash;
                return false;
            }
            std::ostringstream buffer;
            buffer << input.rdbuf();
            outText = buffer.str();
            return true;
        }

        Engine::Entity ResolveTargetEntity(Engine::Scene& scene, const JsonObject& opObj,
            std::string_view idKey, std::string_view refKey,
            const std::unordered_map<std::string, std::uint64_t>& refMap,
            bool allowZero, std::uint64_t& outId, std::string& outCode, std::string& outMessage)
        {
            outId = 0;

            if (const auto refName = TryGetString(opObj, refKey))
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
            else if (const auto idValue = TryGetUint64(opObj, idKey))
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
    }

    int RunValidateScene(const ValidateSceneOptions& options)
    {
        const LoadedSceneResult loaded = LoadSceneFromDisk(options.SceneArg, !options.Strict);

        JsonArray diagnostics;
        for (const auto& entry : loaded.MissingResourceDiagnostics)
        {
            diagnostics.push_back(entry);
        }

        std::uint64_t entityCount = 0;
        if (loaded.Scene != nullptr)
        {
            entityCount = CollectSortedEntities(*loaded.Scene).size();

            // Scene::CreateFromArchive는 비활성 플러그인 컴포넌트를 UnknownComponentsComponent로 보존한다.
            // validate-scene에서는 미등록 컴포넌트 타입을 UNSUPPORTED_TYPE 진단으로 보고한다.
            const auto& world = loaded.Scene->GetRegistry();
            for (const auto entityHandle : world.view<Engine::UnknownComponentsComponent>())
            {
                const auto* idComp = world.try_get<Engine::IDComponent>(entityHandle);
                const std::uint64_t persistentId = idComp ? idComp->id : 0;
                const auto& unknown = world.get<Engine::UnknownComponentsComponent>(entityHandle);
                for (const auto& rec : unknown.Components)
                {
                    diagnostics.push_back(MakeObject(MakeDiagnostic(
                        "error",
                        "UNSUPPORTED_TYPE",
                        "Unknown or unregistered component type: " + rec.Type,
                        options.SceneArg,
                        persistentId,
                        rec.Type,
                        ""
                    )));
                }
            }
        }

        if (!loaded.LoadResult)
        {
            std::string message;
            if (!loaded.FileExists)
            {
                message = "Scene file does not exist: " + Engine::Unicode::WideToUtf8(loaded.ResolvedPath.wstring());
            }
            else if (!loaded.JsonDecoded)
            {
                message = "Scene JSON could not be parsed.";
            }
            else
            {
                message = "Scene archive load failed.";
            }

            diagnostics.push_back(MakeObject(MakeDiagnostic(
                "error",
                ArchiveErrorCodeToString(loaded.LoadResult.Code),
                std::move(message),
                options.SceneArg,
                0,
                "",
                loaded.LoadResult.Field
            )));
        }

        const bool ok = loaded.LoadResult && loaded.Scene != nullptr && diagnostics.empty();

        JsonObject summary;
        summary["entities"] = MakeUint(entityCount);
        summary["errors"] = MakeUint(diagnostics.size());
        summary["warnings"] = MakeUint(0);

        JsonObject root;
        root["ok"] = MakeBool(ok);
        root["command"] = MakeString("validate-scene");
        root["scenePath"] = MakeString(options.SceneArg);
        root["resolvedPath"] = MakeString(Engine::Unicode::WideToUtf8(loaded.ResolvedPath.wstring()));
        root["summary"] = MakeObject(std::move(summary));
        root["diagnostics"] = MakeArray(std::move(diagnostics));

        PrintJsonStdout(MakeObject(std::move(root)), options.PrettyJson);
        return ok ? 0 : 2;
    }

    int RunInspectScene(const InspectSceneOptions& options)
    {
        const LoadedSceneResult loaded = LoadSceneFromDisk(options.SceneArg, true);
        if (!loaded.LoadResult || loaded.Scene == nullptr)
        {
            JsonArray diagnostics;
            diagnostics.push_back(MakeObject(MakeDiagnostic(
                "error",
                ArchiveErrorCodeToString(loaded.LoadResult.Code),
                "Scene could not be loaded for inspection.",
                options.SceneArg,
                0,
                "",
                loaded.LoadResult.Field
            )));

            JsonObject root;
            root["ok"] = MakeBool(false);
            root["command"] = MakeString("inspect-scene");
            root["scenePath"] = MakeString(options.SceneArg);
            root["diagnostics"] = MakeArray(std::move(diagnostics));
            PrintJsonStdout(MakeObject(std::move(root)), options.PrettyJson);
            return 2;
        }

        const Engine::Scene& scene = *loaded.Scene;
        const auto& world = scene.GetRegistry();
        const auto& registry = Engine::ReflectionRegistry::Get();

        std::vector<const Engine::ComponentReflectionEntry*> sortedComponents;
        for (const auto& entry : registry.GetComponentEntries())
        {
            if (entry.ReflectionType != nullptr && entry.Has != nullptr)
            {
                sortedComponents.push_back(&entry);
            }
        }
        std::sort(sortedComponents.begin(), sortedComponents.end(), [](const auto* lhs, const auto* rhs)
        {
            return lhs->ReflectionType->QualifiedName < rhs->ReflectionType->QualifiedName;
        });

        const auto allEntities = CollectSortedEntities(scene);
        JsonArray entityArray;
        bool matchedFilter = !options.FilterEntityId.has_value();

        for (const auto& [persistentId, handle] : allEntities)
        {
            if (options.FilterEntityId.has_value() && persistentId != *options.FilterEntityId)
            {
                continue;
            }
            matchedFilter = true;

            JsonObject entityObj;
            entityObj["id"] = MakeUint(persistentId);

            if (const auto* nameComp = world.try_get<Engine::NameComponent>(handle))
            {
                entityObj["name"] = MakeString(Engine::Unicode::WideToUtf8(nameComp->name));
            }
            else
            {
                entityObj["name"] = MakeString("");
            }

            std::uint64_t parentId = 0;
            JsonArray childrenIds;
            if (const auto* hierarchy = world.try_get<Engine::HierarchyComponent>(handle))
            {
                if (hierarchy->parent != entt::null && world.valid(hierarchy->parent))
                {
                    if (const auto* parentIdComp = world.try_get<Engine::IDComponent>(hierarchy->parent))
                    {
                        parentId = parentIdComp->id;
                    }
                }
                for (const entt::entity childHandle : hierarchy->children)
                {
                    if (world.valid(childHandle))
                    {
                        if (const auto* childIdComp = world.try_get<Engine::IDComponent>(childHandle))
                        {
                            childrenIds.push_back(MakeUint(childIdComp->id));
                        }
                    }
                }
            }
            entityObj["parentId"] = MakeUint(parentId);
            entityObj["children"] = MakeArray(std::move(childrenIds));

            JsonArray componentsArray;
            for (const auto* entry : sortedComponents)
            {
                if (!entry->Has(world, handle)) continue;

                const std::string& typeName = entry->ReflectionType->QualifiedName;
                if (typeName == "Engine::IDComponent" || typeName == "Engine::HierarchyComponent")
                {
                    continue;
                }

                if (!options.IncludeComponents)
                {
                    componentsArray.push_back(MakeString(typeName));
                }
                else
                {
                    JsonObject compObj;
                    compObj["type"] = MakeString(typeName);
                    compObj["enabled"] = MakeBool(entry->IsEnabled(world, handle));

                    JsonValue compData;
                    std::string serializeError;
                    if (SerializeComponentData(*entry, world, handle, compData, serializeError))
                    {
                        compObj["data"] = std::move(compData);
                    }
                    else
                    {
                        compObj["error"] = MakeString(std::move(serializeError));
                    }
                    componentsArray.push_back(MakeObject(std::move(compObj)));
                }
            }
            entityObj["components"] = MakeArray(std::move(componentsArray));
            entityArray.push_back(MakeObject(std::move(entityObj)));
        }

        if (!matchedFilter)
        {
            JsonArray diagnostics;
            diagnostics.push_back(MakeObject(MakeDiagnostic(
                "error",
                "ENTITY_NOT_FOUND",
                "Requested entity ID was not found in the scene.",
                options.SceneArg,
                *options.FilterEntityId
            )));

            JsonObject root;
            root["ok"] = MakeBool(false);
            root["command"] = MakeString("inspect-scene");
            root["scenePath"] = MakeString(options.SceneArg);
            root["diagnostics"] = MakeArray(std::move(diagnostics));
            PrintJsonStdout(MakeObject(std::move(root)), options.PrettyJson);
            return 2;
        }

        JsonObject root;
        root["ok"] = MakeBool(true);
        root["command"] = MakeString("inspect-scene");
        root["scenePath"] = MakeString(options.SceneArg);
        root["sceneName"] = MakeString(Engine::Unicode::WideToUtf8(scene.GetName()));
        root["active"] = MakeBool(scene.IsActive());
        root["entityCount"] = MakeUint(allEntities.size());
        root["entities"] = MakeArray(std::move(entityArray));
        if (!loaded.MissingResourceDiagnostics.empty())
        {
            root["warnings"] = MakeArray(loaded.MissingResourceDiagnostics);
        }

        PrintJsonStdout(MakeObject(std::move(root)), options.PrettyJson);
        return 0;
    }

    int RunPatchScene(const PatchSceneOptions& options)
    {
        auto emitFailure = [&](std::string code, std::string message, int exitCode,
            std::optional<std::size_t> opIndex = std::nullopt, JsonArray validProps = {}) -> int
        {
            JsonObject diag = MakeDiagnostic("error", std::move(code), std::move(message), options.SceneArg);
            if (opIndex.has_value()) diag["opIndex"] = MakeUint(*opIndex);
            if (!validProps.empty()) diag["validProperties"] = MakeArray(std::move(validProps));

            JsonArray diagnostics;
            diagnostics.push_back(MakeObject(std::move(diag)));

            JsonObject root;
            root["ok"] = MakeBool(false);
            root["command"] = MakeString("patch-scene");
            root["scenePath"] = MakeString(options.SceneArg);
            root["dryRun"] = MakeBool(options.DryRun);
            root["written"] = MakeBool(false);
            root["diagnostics"] = MakeArray(std::move(diagnostics));
            PrintJsonStdout(MakeObject(std::move(root)), options.PrettyJson);
            return exitCode;
        };

        std::string opsText;
        std::string readOpsError;
        if (!ReadTextFileOrStdin(options.OpsArg, opsText, readOpsError))
        {
            return emitFailure("OPS_FILE_OPEN_FAILED", std::move(readOpsError), 1);
        }

        JsonValue opsRoot;
        if (!ParseJson(opsText, opsRoot))
        {
            return emitFailure("INVALID_OPS_JSON", "Could not parse ops JSON document.", 1);
        }

        const JsonArray* opsArray = nullptr;
        if (opsRoot.is_array())
        {
            opsArray = opsRoot.get_if<JsonArray>();
        }
        else if (opsRoot.is_object())
        {
            const JsonValue* nested = FindField(opsRoot.get_object(), "ops");
            if (nested != nullptr) opsArray = nested->get_if<JsonArray>();
        }

        if (opsArray == nullptr)
        {
            return emitFailure("INVALID_OPS_SCHEMA", "Ops JSON must be an array or an object with an 'ops' array.", 1);
        }

        const LoadedSceneResult loaded = LoadSceneFromDisk(options.SceneArg, false);
        if (!loaded.LoadResult || loaded.Scene == nullptr)
        {
            return emitFailure(
                ArchiveErrorCodeToString(loaded.LoadResult.Code),
                "Cannot load target scene for patching (field: " + loaded.LoadResult.Field + ").",
                2
            );
        }

        Engine::Scene& scene = *loaded.Scene;
        auto& world = scene.GetRegistry();
        const auto& registry = Engine::ReflectionRegistry::Get();

        std::unordered_map<std::string, std::uint64_t> refMap;
        JsonObject createdRefs;

        for (std::size_t i = 0; i < opsArray->size(); ++i)
        {
            const JsonValue& opVal = (*opsArray)[i];
            if (!opVal.is_object())
            {
                return emitFailure("INVALID_OP", "Each patch operation must be a JSON object.", 2, i);
            }
            const JsonObject& opObj = opVal.get_object();
            const auto opName = TryGetString(opObj, "op");
            if (!opName || opName->empty())
            {
                return emitFailure("MISSING_FIELD", "Patch operation is missing string field 'op'.", 2, i);
            }

            if (*opName == "create_entity")
            {
                Engine::Entity parent = Engine::Entity::Null();
                std::uint64_t parentId = 0;
                std::string errCode, errMsg;
                if (FindField(opObj, "parentId") != nullptr || FindField(opObj, "parentRef") != nullptr)
                {
                    parent = ResolveTargetEntity(scene, opObj, "parentId", "parentRef", refMap, true, parentId, errCode, errMsg);
                    if (!errCode.empty()) return emitFailure(std::move(errCode), std::move(errMsg), 2, i);
                }

                const Engine::Entity created = scene.CreateEntity();
                const entt::entity handle = created.GetEntityHandle();
                const std::uint64_t newId = world.get<Engine::IDComponent>(handle).id;

                if (const auto name = TryGetString(opObj, "name"))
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
                        return emitFailure(ReparentResultToCode(reparent),
                            "Failed to attach created entity to requested parent.", 2, i);
                    }
                }

                if (const auto ref = TryGetString(opObj, "ref"); ref && !ref->empty())
                {
                    refMap[*ref] = newId;
                    createdRefs[*ref] = MakeUint(newId);
                }
            }
            else if (*opName == "delete_entity")
            {
                std::uint64_t targetId = 0;
                std::string errCode, errMsg;
                const Engine::Entity target = ResolveTargetEntity(scene, opObj, "entityId", "entityRef", refMap, false, targetId, errCode, errMsg);
                if (!target) return emitFailure(std::move(errCode), std::move(errMsg), 2, i);

                if (!scene.DestroyEntity(target))
                {
                    return emitFailure("DELETE_ENTITY_FAILED", "Could not destroy entity " + std::to_string(targetId) + ".", 2, i);
                }
            }
            else if (*opName == "reparent_entity")
            {
                std::uint64_t targetId = 0;
                std::string errCode, errMsg;
                const Engine::Entity target = ResolveTargetEntity(scene, opObj, "entityId", "entityRef", refMap, false, targetId, errCode, errMsg);
                if (!target) return emitFailure(std::move(errCode), std::move(errMsg), 2, i);

                std::uint64_t newParentId = 0;
                const Engine::Entity newParent = ResolveTargetEntity(scene, opObj, "newParentId", "newParentRef", refMap, true, newParentId, errCode, errMsg);
                if (!errCode.empty()) return emitFailure(std::move(errCode), std::move(errMsg), 2, i);

                const auto reparent = scene.ReparentEntity(target, newParent);
                if (reparent != Engine::EntityReparentResult::Success &&
                    reparent != Engine::EntityReparentResult::Unchanged)
                {
                    return emitFailure(ReparentResultToCode(reparent),
                        "Reparenting entity " + std::to_string(targetId) + " failed.", 2, i);
                }
            }
            else if (*opName == "add_component")
            {
                std::uint64_t targetId = 0;
                std::string errCode, errMsg;
                const Engine::Entity target = ResolveTargetEntity(scene, opObj, "entityId", "entityRef", refMap, false, targetId, errCode, errMsg);
                if (!target) return emitFailure(std::move(errCode), std::move(errMsg), 2, i);

                const auto typeName = TryGetString(opObj, "type");
                if (!typeName || typeName->empty())
                {
                    return emitFailure("MISSING_FIELD", "add_component requires string field 'type'.", 2, i);
                }

                const auto* entry = registry.FindComponent(std::string_view(*typeName));
                if (entry == nullptr)
                {
                    return emitFailure("UNKNOWN_COMPONENT", "Component type '" + *typeName + "' is not registered.", 2, i);
                }

                const entt::entity handle = target.GetEntityHandle();
                if (entry->Has != nullptr && entry->Has(world, handle))
                {
                    return emitFailure("COMPONENT_ALREADY_EXISTS", "Entity already has component '" + *typeName + "'.", 2, i);
                }

                if (!entry->TryAdd(world, handle))
                {
                    return emitFailure("ADD_COMPONENT_FAILED", "Could not add component '" + *typeName + "'.", 2, i);
                }

                if (const JsonValue* dataVal = FindField(opObj, "data"))
                {
                    if (!dataVal->is_object())
                    {
                        return emitFailure("INVALID_VALUE", "add_component 'data' must be a JSON object.", 2, i);
                    }
                    JsonArray validProps;
                    if (!ApplyComponentJsonPatch(*entry, world, handle, dataVal->get_object(), errCode, errMsg, &validProps))
                    {
                        return emitFailure(std::move(errCode), std::move(errMsg), 2, i, std::move(validProps));
                    }
                }

                if (const auto enabled = TryGetBool(opObj, "enabled"))
                {
                    entry->SetEnabled(world, handle, *enabled);
                }
            }
            else if (*opName == "patch_component")
            {
                std::uint64_t targetId = 0;
                std::string errCode, errMsg;
                const Engine::Entity target = ResolveTargetEntity(scene, opObj, "entityId", "entityRef", refMap, false, targetId, errCode, errMsg);
                if (!target) return emitFailure(std::move(errCode), std::move(errMsg), 2, i);

                const auto typeName = TryGetString(opObj, "type");
                if (!typeName || typeName->empty())
                {
                    return emitFailure("MISSING_FIELD", "patch_component requires string field 'type'.", 2, i);
                }

                const auto* entry = registry.FindComponent(std::string_view(*typeName));
                if (entry == nullptr)
                {
                    return emitFailure("UNKNOWN_COMPONENT", "Component type '" + *typeName + "' is not registered.", 2, i);
                }

                const entt::entity handle = target.GetEntityHandle();
                if (entry->Has == nullptr || !entry->Has(world, handle))
                {
                    return emitFailure("COMPONENT_NOT_FOUND", "Entity does not have component '" + *typeName + "'.", 2, i);
                }

                const JsonValue* patchVal = FindField(opObj, "patch");
                const auto enabled = TryGetBool(opObj, "enabled");
                if (patchVal == nullptr && !enabled.has_value())
                {
                    return emitFailure("MISSING_FIELD", "patch_component requires 'patch' object or 'enabled' boolean.", 2, i);
                }

                if (patchVal != nullptr)
                {
                    if (!patchVal->is_object())
                    {
                        return emitFailure("INVALID_VALUE", "patch_component 'patch' must be a JSON object.", 2, i);
                    }
                    JsonArray validProps;
                    if (!ApplyComponentJsonPatch(*entry, world, handle, patchVal->get_object(), errCode, errMsg, &validProps))
                    {
                        return emitFailure(std::move(errCode), std::move(errMsg), 2, i, std::move(validProps));
                    }
                }

                if (enabled.has_value())
                {
                    entry->SetEnabled(world, handle, *enabled);
                }
            }
            else if (*opName == "remove_component")
            {
                std::uint64_t targetId = 0;
                std::string errCode, errMsg;
                const Engine::Entity target = ResolveTargetEntity(scene, opObj, "entityId", "entityRef", refMap, false, targetId, errCode, errMsg);
                if (!target) return emitFailure(std::move(errCode), std::move(errMsg), 2, i);

                const auto typeName = TryGetString(opObj, "type");
                if (!typeName || typeName->empty())
                {
                    return emitFailure("MISSING_FIELD", "remove_component requires string field 'type'.", 2, i);
                }

                if (*typeName == "Engine::IDComponent" || *typeName == "Engine::HierarchyComponent")
                {
                    return emitFailure("PROTECTED_COMPONENT", "Cannot remove protected core component '" + *typeName + "'.", 2, i);
                }

                const auto* entry = registry.FindComponent(std::string_view(*typeName));
                if (entry == nullptr)
                {
                    return emitFailure("UNKNOWN_COMPONENT", "Component type '" + *typeName + "' is not registered.", 2, i);
                }

                const entt::entity handle = target.GetEntityHandle();
                if (entry->Has == nullptr || !entry->Has(world, handle))
                {
                    return emitFailure("COMPONENT_NOT_FOUND", "Entity does not have component '" + *typeName + "'.", 2, i);
                }
                if (entry->Remove == nullptr)
                {
                    return emitFailure("REMOVE_COMPONENT_UNSUPPORTED", "Component '" + *typeName + "' cannot be removed.", 2, i);
                }

                entry->Remove(world, handle);
            }
            else if (*opName == "instantiate_prefab")
            {
                const auto uri = TryGetString(opObj, "uri");
                if (!uri || uri->empty())
                {
                    return emitFailure("MISSING_FIELD", "instantiate_prefab requires string field 'uri'.", 2, i);
                }

                Engine::Entity parent = Engine::Entity::Null();
                std::uint64_t parentId = 0;
                std::string errCode, errMsg;
                if (FindField(opObj, "parentId") != nullptr || FindField(opObj, "parentRef") != nullptr)
                {
                    parent = ResolveTargetEntity(scene, opObj, "parentId", "parentRef", refMap, true, parentId, errCode, errMsg);
                    if (!errCode.empty()) return emitFailure(std::move(errCode), std::move(errMsg), 2, i);
                }

                archive::JsonArchive prefabReader;
                Engine::Entity instantiatedRoot = Engine::Entity::Null();
                const std::wstring wideUri = Engine::Unicode::Utf8ToWide(*uri);
                const auto result = Engine::PrefabFile::Instantiate(scene, prefabReader, wideUri, instantiatedRoot, parent);
                if (result != Engine::EResult::Success || !instantiatedRoot)
                {
                    return emitFailure("PREFAB_INSTANTIATE_FAILED", "Failed to instantiate prefab '" + *uri + "'.", 2, i);
                }

                const std::uint64_t rootId = world.get<Engine::IDComponent>(instantiatedRoot.GetEntityHandle()).id;
                if (const auto ref = TryGetString(opObj, "ref"); ref && !ref->empty())
                {
                    refMap[*ref] = rootId;
                    createdRefs[*ref] = MakeUint(rootId);
                }
            }
            else
            {
                return emitFailure("UNKNOWN_OP", "Unsupported patch operation '" + *opName + "'.", 2, i);
            }
        }

        // 모든 연산 적용 후 WriteArchive 검증 수행
        archive::JsonArchive writer;
        const auto writeResult = scene.WriteArchive(writer);
        if (!writeResult)
        {
            return emitFailure(
                ArchiveErrorCodeToString(writeResult.Code),
                "Patched scene failed WriteArchive validation at field '" + writeResult.Field + "'.",
                2
            );
        }

        bool written = false;
        if (!options.DryRun)
        {
            const auto saveResult = writer.SaveToFile(loaded.ResolvedPath);
            if (!saveResult)
            {
                return emitFailure(
                    ArchiveErrorCodeToString(saveResult.Code),
                    "Failed to save patched scene file atomically.",
                    1
                );
            }
            written = true;
        }

        JsonObject root;
        root["ok"] = MakeBool(true);
        root["command"] = MakeString("patch-scene");
        root["scenePath"] = MakeString(options.SceneArg);
        root["resolvedPath"] = MakeString(Engine::Unicode::WideToUtf8(loaded.ResolvedPath.wstring()));
        root["appliedOps"] = MakeUint(opsArray->size());
        root["dryRun"] = MakeBool(options.DryRun);
        root["written"] = MakeBool(written);
        root["entityCount"] = MakeUint(CollectSortedEntities(scene).size());
        root["createdEntities"] = MakeObject(std::move(createdRefs));

        PrintJsonStdout(MakeObject(std::move(root)), options.PrettyJson);
        return 0;
    }
}
