#pragma once
#include "EditorBridgeService.h"
#include "EditorBridgeCommandRegistry.h"
#include "EditorBridgeTelemetry.h"
#include "EditorBridgeAssetImport.h"
#include "Functions.h"

#include "Application.h"
#include "AssetHotReloadManager.h"
#include "EditorCameraController.h"
#include "EditorPanelRegistry.h"
#include "EditorSettingsService.h"
#include "EntityFactory.h"
#include "GameViewportPanel.h"
#include "HotReloadManager.h"
#include "ImGuiManager.h"
#include "ModuleHotReloadManager.h"
#include "PIEManager.h"
#include "PrefabModeManager.h"
#include "PreviewViewportWidget.h"
#include "ProjectSessionManager.h"
#include "ResourceEditorInterface.h"
#include "SceneDocument.h"
#include "SceneEditHistory.h"
#include "SceneViewportPanel.h"
#include "SelectionManager.h"
#include "ShaderHotReloadManager.h"
#include "ShortcutManager.h"
#include "TextureReadbackPng.h"

#include "ColliderComponent.h"
#include "Entity.h"
#include "HierarchyComponent.h"
#include "IDComponent.h"
#include "InputManager.h"
#include "Logger.h"
#include "Graph.h"
#include "GraphFile.h"
#include "GraphRegistry.h"
#include "Material.h"
#include "MaterialInterface.h"
#include "Mesh.h"
#include "Model.h"
#include "NameComponent.h"
#include "PhysicsComponent.h"
#include "PhysicsSystem.h"
#include "PlatformPath.h"
#include "PrefabFile.h"
#include "RectTransformComponent.h"
#include "ReflectionRegistry.h"
#include "RenderComponents.h"
#include "Renderer.h"
#include "ResourceManager.h"
#include "RenderPassManager.h"
#include "RenderTarget.h"
#include "RenderTargetManager.h"
#include "PostProcessPipeline.h"
#include "RHI.h"
#include "Scene.h"
#include "SceneManager.h"
#include "ScreenEffectSystem.h"
#include "Shader.h"
#include "ShaderCompiler.h"
#include "ShaderGraphCompiler.h"
#include "Texture.h"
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


namespace Editor::EditorBridgeDetail
{
        struct MutationOpResult
        {
            bool Succeeded = false;
            std::string ErrorCode;
            std::string ErrorMessage;
            BridgeJsonObject ExtraData;
            std::uint64_t CreatedEntityId = 0;
        };

    std::uint32_t GetCurrentProcessIdValue();
    const char* PlayStateToString(EPlayState state);
    const char* LogLevelToString(Engine::ELogLevel level);
    Engine::ELogLevel ParseLogLevel(std::string_view text);
    std::string FormatTimestampIso8601(const std::chrono::system_clock::time_point& tp);
    const char* ArchiveErrorCodeToString(archive::ArchiveErrorCode code);
    const char* ReparentResultToCode(Engine::EntityReparentResult result);
    bool IsSceneLoadingNow();
    bool IsHotReloadingNow();
    std::optional<double> GetNumberValue(const BridgeJsonValue& value);
    BridgeJsonValue MakeDouble(double value);
    std::optional<double> GetFiniteNumber(const BridgeJsonObject& params, std::string_view key, bool& outInvalid);
    const char* TerrainAttributeToString(Engine::ETerrainAttribute attribute);
    std::optional<Engine::ETerrainBrushMode> ParseTerrainBrushMode(std::string_view modeText);
    std::optional<Engine::vec3> GetVec3(const BridgeJsonObject& params, std::string_view key, bool& outInvalid);
    BridgeJsonValue Vec3ToJson(const Engine::vec3& value);
    std::optional<Engine::vec2> GetVec2(const BridgeJsonObject& params, std::string_view key, bool& outInvalid);
    const char* ChannelViewToString(EViewportChannelView view);
    std::optional<EViewportChannelView> ParseChannelView(std::string_view text);
    Engine::EMouseButton ParseMouseButton(std::string_view text);
    bool ComputeLocalColliderBounds(const Engine::ColliderComponent& collider, Engine::BoundingBox& outLocalBox);
    void MergeBoundingBox(Engine::BoundingBox& acc, bool& hasAcc, const Engine::BoundingBox& box);
    std::vector<std::pair<std::uint64_t, entt::entity>> CollectSortedEntities(const Engine::Scene& scene);
    void CollectPropertyNamesRecursive(const reflection::Registry& registry, const reflection::TypeInfo* typeInfo, std::unordered_set<const reflection::TypeInfo*>& visited, std::set<std::string>& outNames);
    std::set<std::string> GetAllowedPropertyNames(const Engine::ComponentReflectionEntry& entry);
    bool SerializeComponentData(const Engine::ComponentReflectionEntry& entry, const entt::registry& world, entt::entity handle, BridgeJsonValue& outData, std::string& outError);
    bool ApplyComponentJsonPatch(const Engine::ComponentReflectionEntry& entry, entt::registry& world, entt::entity handle, const BridgeJsonObject& patchObj, std::string& outCode, std::string& outMessage, BridgeJsonArray* outValidProperties = nullptr);
    void RefreshEditedEntityCaches(Engine::Scene& scene, entt::entity handle);
    Engine::Entity ResolveTargetEntity(Engine::Scene& scene, const BridgeJsonObject& opObj, std::string_view idKey, std::string_view refKey, const std::unordered_map<std::string, std::uint64_t>& refMap, bool allowZero, std::uint64_t& outId, std::string& outCode, std::string& outMessage);
    MutationOpResult ApplySingleSceneOp(Engine::Scene& scene, const std::string& opName, const BridgeJsonObject& opObj, std::unordered_map<std::string, std::uint64_t>& refMap, BridgeJsonObject& createdRefs, std::vector<entt::entity>& touchedEntities);
    std::optional<BridgeRpcResponse> CheckSceneEditGates(Engine::Scene*& outScene, SceneEditHistory*& outHistory);
    std::string NormalizeSlashes(std::string text);
    bool ResolveAssetPathInsideAssets(std::string_view requestedPath, std::filesystem::path& outResolved);
    std::string ClassifyAssetKindFromFilename(std::string_view filenameUtf8);
    bool TriggerAssetReloadOrRecompile(const std::filesystem::path& targetPath, std::string& outKind, std::string& outErrorCode, std::string& outErrorMessage);
    bool ReadAndValidateJsonFile(const std::filesystem::path& filePath, bool& outValidJson);
    bool LogEntryEquals(const Engine::LogEntry& a, const Engine::LogEntry& b);
    std::size_t FindNewLogStartIndex(const std::vector<Engine::LogEntry>& before, const std::vector<Engine::LogEntry>& after);
}
namespace Editor { using namespace Editor::EditorBridgeDetail; }
