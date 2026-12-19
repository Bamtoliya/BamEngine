#include "EditorBridgeServiceInternal.h"

namespace Editor
{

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
}
