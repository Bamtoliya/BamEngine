#include "Scene.h"
#include "SceneManager.h"
#include "PrefabFile.h"
#include "ModelInstance.h"
#include "SceneTransitionManager.h"
#include "WorldComponents.h"
#include "GraphBindingComponent.h"
#include "PhysicsComponent.h"
#include "RenderComponents.h"
#include "PickingManager.h"
#include "SpriteRendererComponent.h"
#include "UIComponents.h"
#include "Resources.h"
#include "ResourceManager.h"
#include "TransformSystem.h"
#include "Unicode.h"
#include <archive/JsonArchive.h>
#include <archive/BeveArchive.h>
#include "ResourceHandleArchiveAdapter.h"
#include "AssetIdResolver.h"
#include "ResourceReference.h"
#include "Material.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <thread>
#include <map>
#include <cstring>
#include <fstream>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>
#include <iostream>
#include <limits>
#include <memory>
#include "Collision.h"
#include <cmath>
#include "SplineComponent.h"
#if BAM_WITH_SPLINE_MODULE
#include "SplineFollowerComponent.h"
#include "SplineMeshComponent.h"
#endif
#include "Vertex.h"
#include "PlatformPath.h"
#include "ActionTimelineComponent.h"
#include "ActionTimelineAsset.h"
#include "NativeScriptComponent.h"
#include "IDComponent.h"
#include "NameComponent.h"
#include "TerrainComponent.h"
#include "SpringArmComponent.h"
#include "CompositeVFXComponent.h"
#include "ParticleEffectComponent.h"
#include "SpriteAnimationComponent.h"
#include "FogComponent.h"
#include "VolumetricCloudComponent.h"
#include "SkyAtmosphereComponent.h"
#include "LightComponent.h"
#include "AttackChallengeComponent.h"
#include "EventBindingComponent.h"
#include "AnimatorComponent.h"
#include "PrefabInstanceComponent.h"

namespace
{
    using namespace Engine;

    constexpr uint64 RootId = 9007199254740993ULL;
    constexpr uint64 FirstChildId = 7;
    constexpr uint64 SecondChildId = 42;
    const std::string TransformJson = R"({"Type":"Engine::TransformComponent","Data":{)"
        R"("position":[0,0,0],"rotation":[0,0,0,1],"eulerRotation":[0,0,0],"scale":[1,1,1]}})";

    struct SceneDeleter
    {
        void operator()(Engine::Scene* scene) const { if (scene != nullptr) scene->Release(); }
    };
    using ScenePtr = std::unique_ptr<Engine::Scene, SceneDeleter>;

    struct RegistryScope
    {
        ~RegistryScope()
        {
            Engine::SceneManager::Destroy();
            Engine::ResourceManager::Destroy();
            Engine::ReflectionRegistry::Destroy();
        }
    };

    bool Fail(const char* message)
    {
        std::cerr << message << '\n';
        return false;
    }

    bool SameMatrix(const glm::mat4& left, const glm::mat4& right)
    {
        for (int i = 0; i < 4; ++i)
            if (glm::length(left[i] - right[i]) > 1.0e-4f) return false;
        return true;
    }

    bool TryGetFloatParameter(const Engine::MaterialInterface* material, const char* name, float& outValue)
    {
        if (material == nullptr)
            return false;

        const auto& parameters = material->GetParameters();
        const auto iter = parameters.find(name);
        if (iter == parameters.end() || iter->second.type != Engine::EMaterialParameterType::Float ||
            iter->second.data.size() < sizeof(float))
            return false;

        std::memcpy(&outValue, iter->second.data.data(), sizeof(float));
        return true;
    }

    bool CheckEntityComponentAccess()
    {
        ScenePtr scene(Engine::Scene::Create());
        if (!scene) return Fail("Entity API: scene creation failed");
        auto entity = scene->CreateEntity();
        const Engine::Entity copy = entity;
        const auto id = entity.GetComponent<Engine::IDComponent>().id;
        if (!copy.IsValid() || copy != entity || scene->FindEntityById(id) != entity)
            return Fail("Entity API: scene identity mismatch");

        auto& name = entity.AddComponent<Engine::NameComponent>(L"Player");
        if (name.name != L"Player" || &entity.GetComponent<Engine::NameComponent>() != &name ||
            scene->GetRegistry().try_get<Engine::NameComponent>(entity.GetEntityHandle()) != &name)
            return Fail("Entity API: component storage mismatch");

        if (!scene->DestroyEntity(entity) || copy.IsValid() || copy || scene->FindEntityById(id))
            return Fail("Entity API: destroyed entity still resolves");
        return true;
    }

    entt::entity AddSpatialEntity(Engine::Scene& scene, uint64 id, const wchar_t* name, glm::vec3 position)
    {
        auto entity = scene.CreateEntity();
        auto& world = scene.GetRegistry();
        const auto handle = entity.GetEntityHandle();
        world.get<Engine::IDComponent>(handle).id = id;
        world.emplace<Engine::NameComponent>(handle, name);
        world.emplace<Engine::TransformComponent>(handle).position = position;
        world.emplace<Engine::WorldTransformComponent>(handle);
        world.emplace<Engine::FlagComponent>(handle);
        world.emplace<Engine::HierarchyComponent>(handle);
        return handle;
    }

    ScenePtr MakeScene()
    {
        ScenePtr scene(Engine::Scene::Create());
        scene->SetName(L"저장 검사 씬");
        scene->SetActive(false);
        scene->SetPaused(true);
        const auto root = AddSpatialEntity(*scene, RootId, L"부모", { 5.0f, 2.0f, -3.0f });
        const auto first = AddSpatialEntity(*scene, FirstChildId, L"첫째", { 1.0f, 2.0f, 3.0f });
        const auto second = AddSpatialEntity(*scene, SecondChildId, L"둘째", { -2.0f, 0.0f, 1.0f });
        auto& world = scene->GetRegistry();
        world.get<Engine::HierarchyComponent>(root).children = { second, first };
        world.get<Engine::HierarchyComponent>(first).parent = root;
        world.get<Engine::HierarchyComponent>(second).parent = root;
        auto& transform = world.get<Engine::TransformComponent>(first);
        static_cast<void>(transform.SetEulerRotation({ 25.0f, 450.0f, -35.0f }));
        transform.scale = { -1.0f, 0.0f, 2.0f };
        struct EditorOnlyState { int Sentinel = 123; };
        world.ctx().emplace<EditorOnlyState>();
        Engine::TransformSystem::UpdateHierarchy(world);
        return scene;
    }

    bool CheckRestored(Engine::Scene& restored, const Engine::Scene& original)
    {
        auto root = restored.FindEntityById(RootId);
        auto first = restored.FindEntityById(FirstChildId);
        auto second = restored.FindEntityById(SecondChildId);
        const auto oldFirst = original.FindEntityById(FirstChildId);
        if (!root || !first || !second || !oldFirst ||
            restored.GetName() != original.GetName() || restored.IsActive() || restored.IsPaused() ||
            restored.FindEntityById(0) || first.GetScene() != &restored)
            return Fail("Scene identity, ownership, or metadata restoration failed.");
        auto& world = restored.GetRegistry();
        const auto rootHandle = root.GetEntityHandle();
        const auto firstHandle = first.GetEntityHandle();
        const auto secondHandle = second.GetEntityHandle();
        if (rootHandle == original.FindEntityById(RootId).GetEntityHandle())
            return Fail("Test did not exercise changed runtime handles.");
        if (world.get<Engine::NameComponent>(firstHandle).name != L"첫째" ||
            world.get<Engine::HierarchyComponent>(firstHandle).parent != rootHandle ||
            world.get<Engine::HierarchyComponent>(rootHandle).children !=
                std::vector<entt::entity>{ secondHandle, firstHandle })
            return Fail("Entity names, parent references, or sibling order changed.");
        const auto& transform = world.get<Engine::TransformComponent>(firstHandle);
        if (transform.eulerRotation != glm::vec3(25.0f, 450.0f, -35.0f) ||
            transform.scale != glm::vec3(-1.0f, 0.0f, 2.0f) ||
            !SameMatrix(world.get<Engine::WorldTransformComponent>(firstHandle).worldMatrix,
                original.GetRegistry().get<Engine::WorldTransformComponent>(oldFirst.GetEntityHandle()).worldMatrix))
            return Fail("Local transform or derived world matrix restoration failed.");
        const auto newHandle = restored.CreateEntity().GetEntityHandle();
        const auto newId = world.get<Engine::IDComponent>(newHandle).id;
        if (newId == 0 || newId == RootId || newId == FirstChildId || newId == SecondChildId ||
            restored.FindEntityById(newId).GetEntityHandle() != newHandle)
            return Fail("Post-load persistent ID allocation collided.");
        return true;
    }

    template<typename Archive>
    bool CheckFileRoundTrip(const wchar_t* path)
    {
        auto original = MakeScene();
        auto& sourceWorld = original->GetRegistry();
        const auto sourceRoot = original->FindEntityById(RootId).GetEntityHandle();
        const auto sourceChild = original->FindEntityById(FirstChildId).GetEntityHandle();

        auto& spline = sourceWorld.emplace<Engine::SplineComponent>(sourceRoot);
        spline.Closed = true;
        spline.Points[1].Position = glm::vec3(3.0f, 1.0f, 4.0f);
        spline.Points[1].RollDegrees = 450.0f;

        sourceWorld.emplace<Engine::StaticMeshRendererComponent>(sourceRoot);
#if BAM_WITH_SPLINE_MODULE
        auto& mesh = sourceWorld.emplace<Engine::SplineMeshComponent>(sourceRoot);
        mesh.DeformToPath = true;
        mesh.UVRepeatDistance = 2.5;
        mesh.GeneratedCount = 7;
        mesh.HasBuildError = true;

        auto& follower = sourceWorld.emplace<Engine::SplineFollowerComponent>(sourceChild);
        follower.Speed = -3.0f;
        follower.StartDistance = 1.25;
        follower.Loop = true;
        follower.AlignToMovement = true;
        follower.CurrentDistance = 4.0;
#endif
        Archive writer;
        if (!original->WriteArchive(writer) || !writer.SaveToFile(path))
            return Fail("Scene file write failed.");
        Archive reader;
        if (!reader.LoadFromFile(path)) return Fail("Scene file read failed.");
        Engine::Scene* output = nullptr;
        const auto result = Engine::Scene::CreateFromArchive(reader, output);
        ScenePtr restored(output);
        if (!result || restored == nullptr) return Fail("Scene candidate creation failed.");
        if (!CheckRestored(*restored, *original)) return false;
        auto& restoredWorld = restored->GetRegistry();
        const auto restoredRoot = restored->FindEntityById(RootId).GetEntityHandle();
        const auto restoredChild = restored->FindEntityById(FirstChildId).GetEntityHandle();

        const auto* restoredSpline = restoredWorld.try_get<Engine::SplineComponent>(restoredRoot);
        if (!restoredSpline || !restoredSpline->Closed || restoredSpline->Points != spline.Points)
            return Fail("Spline points, roll, or closed state changed after loading.");

#if BAM_WITH_SPLINE_MODULE
        const auto* restoredMesh = restoredWorld.try_get<Engine::SplineMeshComponent>(restoredRoot);
        if (!restoredMesh || !restoredMesh->DeformToPath || restoredMesh->UVRepeatDistance != 2.5 ||
            restoredMesh->GeneratedCount != 0 || restoredMesh->HasBuildError)
            return Fail("Spline mesh settings or transient state changed after loading.");

        const auto* restoredFollower = restoredWorld.try_get<Engine::SplineFollowerComponent>(restoredChild);
        if (!restoredFollower || !restoredFollower->AlignToMovement || !restoredFollower->Loop ||
            restoredFollower->Speed != -3.0f || restoredFollower->StartDistance != 1.25 ||
            restoredFollower->CurrentDistance != 0.0)
            return Fail("Spline follower settings or transient state changed after loading.");
#else
        (void)restoredChild;
#endif
        Engine::Scene* occupied = original.get();
        if (Engine::Scene::CreateFromArchive(reader, occupied).Code != archive::ArchiveErrorCode::InvalidOperation ||
            occupied != original.get())
            return Fail("Occupied output pointer was overwritten.");
        return true;
    }

    template<typename Archive>
    bool CheckModernComponentsRoundTrip(const wchar_t* path)
    {
        ScenePtr original(Engine::Scene::Create());
        original->SetName(L"ModernComponentsScene");
        auto& sourceWorld = original->GetRegistry();

        // 1. 엔티티 A: 타임라인, 복합 VFX, 파티클 이펙트
        const auto entityA = AddSpatialEntity(*original, 1001ULL, L"EntityVFXTimeline", { 1.0f, 2.0f, 3.0f });
        auto& timeline = sourceWorld.emplace<Engine::ActionTimelineComponent>(entityA);
        timeline.timelinePath = "Assets/Timelines/BossIntro.bamtimeline";
        timeline.playRate = 1.75f;
        timeline.isLooping = true;
        timeline.isPlaying = true;
        timeline.currentTime = 12.34f; // NOSERIALIZE 필드

        auto& vfx = sourceWorld.emplace<Engine::CompositeVFXComponent>(entityA);
        vfx.isPlaying = true;
        vfx.isLooping = true;
        vfx.playRate = 0.85f;
        vfx.currentTime = 5.67f; // NOSERIALIZE 필드

        auto& particle = sourceWorld.emplace<Engine::ParticleEffectComponent>(entityA);
        particle.playState = Engine::EParticlePlayState::Playing;
        particle.playRate = 1.25f;

        auto& challenge = sourceWorld.emplace<Engine::AttackChallengeComponent>(entityA);
        challenge.TargetEntity.PersistentId = 1002ULL;
        challenge.RequiredHits = 7;
        challenge.HitRadius = 4.25f;
        challenge.HitHeight = 3.5f;
        challenge.UseGraphAttackInput = true;

        // 2. 엔티티 B: 스프라이트 애니메이션, 지수 안개, 볼류메트릭 클라우드
        const auto entityB = AddSpatialEntity(*original, 1002ULL, L"EntityAtmosphereSprite", { -4.0f, 0.0f, 8.0f });
        auto& spriteAnim = sourceWorld.emplace<Engine::SpriteAnimationComponent>(entityB);
        spriteAnim.framesPerSecond = 24.0f;
        spriteAnim.playRate = 1.5f;
        spriteAnim.playMode = Engine::ESpriteAnimationPlayMode::Loop;
        spriteAnim.autoDeactivateOnFinish = true;
        spriteAnim.autoDestroyOnFinish = false;
        spriteAnim.isPlaying = true;
        spriteAnim.currentFrameIndex = 7; // NOSERIALIZE 필드
        spriteAnim.elapsedTime = 2.1f;    // NOSERIALIZE 필드

        auto& fog = sourceWorld.emplace<Engine::FogComponent>(entityB);
        fog.IsEnabled = true;
        fog.FogType = Engine::EFogType::ExponentialHeight;
        fog.FogColor = glm::vec3(0.45f, 0.55f, 0.65f);
        fog.FogDensity = 0.035f;
        fog.FogHeightFalloff = 0.22f;
        fog.FogHeight = 45.0f;
        fog.FogStartDistance = 12.0f;
        fog.FogEndDistance = 280.0f;
        fog.FogMaxOpacity = 0.92f;

        auto& cloud = sourceWorld.emplace<Engine::VolumetricCloudComponent>(entityB);
        cloud.IsEnabled = true;
        cloud.LayerBottomAltitude = 2200.0f;
        cloud.LayerHeight = 3400.0f;
        cloud.TracingMaxDistance = 42000.0f;
        cloud.CloudCoverage = 0.62f;
        cloud.CloudDensity = 1.35f;
        cloud.WeatherMapSize = 28000.0f;
        cloud.ShapeNoiseSize = 1800.0f;
        cloud.DetailNoiseSize = 180.0f;
        cloud.DetailErosionStrength = 0.35f;
        cloud.WeatherMapClearThreshold = 0.55f;
        cloud.VerticalShapeStrength = 0.65f;
        cloud.AmbientOcclusionStrength = 0.45f;
        cloud.SunTransmittanceMaxSteps = 8;
        cloud.ViewRaySampleMultiplier = 2;
        cloud.CloudRenderPassMode = 2;
        cloud.EnableCloudTemporalReconstruction = true;
        cloud.EnableCloudSunCache = true;
        cloud.MultipleScatteringSoftness = 0.65f;
        cloud.SunShadowConeAngle = 1.5f;
        cloud.CloudDebugView = 10;
        cloud.DebugViewStepMeters = 50.0f;
        cloud.DebugLightStepMeters = 25.0f;
        cloud.WindDirection = glm::vec3(0.7f, 0.0f, 0.7f);
        cloud.WindSpeed = 14.5f;
        cloud.CloudAlbedo = glm::vec3(0.92f, 0.92f, 0.96f);
        cloud.ExtinctionFactor = 0.88f;
        cloud.MorphSpeed = 0.065f;
        cloud.CastCloudShadows = true;
        cloud.CloudShadowStrength = 0.4f;
        cloud.CloudShadowScale = 1.5f;
        cloud.PowderExtinction = 0.58f;

        const auto& components = Engine::ReflectionRegistry::Get();
        const auto* timelineEntry = components.FindComponent(typeid(Engine::ActionTimelineComponent));
        const auto* fogEntry = components.FindComponent(typeid(Engine::FogComponent));
        if (!timelineEntry || !fogEntry || !timelineEntry->SetEnabled(sourceWorld, entityA, false) ||
            !fogEntry->SetEnabled(sourceWorld, entityB, false))
            return Fail("Could not disable the timeline or fog component.");

        // 3. 파일 저장 (JSON 또는 BEVE)
        Archive writer;
        if (!original->WriteArchive(writer) || !writer.SaveToFile(path))
            return Fail("Modern components scene file write failed.");

        // 4. 파일 로드
        Archive reader;
        if (!reader.LoadFromFile(path))
            return Fail("Modern components scene file read failed.");

        Engine::Scene* output = nullptr;
        const auto result = Engine::Scene::CreateFromArchive(reader, output);
        ScenePtr restored(output);
        if (!result || restored == nullptr)
            return Fail("Modern components scene restoration failed.");

        auto& restoredWorld = restored->GetRegistry();
        const auto restoredA = restored->FindEntityById(1001ULL).GetEntityHandle();
        const auto restoredB = restored->FindEntityById(1002ULL).GetEntityHandle();

        if (timelineEntry->IsEnabled(restoredWorld, restoredA) || fogEntry->IsEnabled(restoredWorld, restoredB) ||
            Engine::IsComponentEnabled<Engine::FogComponent>(restoredWorld, restoredB) ||
            !Engine::IsComponentEnabled<Engine::VolumetricCloudComponent>(restoredWorld, restoredB) ||
            !Engine::IsComponentEnabled<Engine::SpriteAnimationComponent>(restoredWorld, restoredB))
            return Fail("Component enabled state did not survive scene loading.");

        // 5. 엔티티 A 프로퍼티 및 런타임 필드 단언 검증
        const auto* resTimeline = restoredWorld.try_get<Engine::ActionTimelineComponent>(restoredA);
        if (!resTimeline || resTimeline->timelinePath != "Assets/Timelines/BossIntro.bamtimeline" ||
            resTimeline->playRate != 1.75f || !resTimeline->isLooping || !resTimeline->isPlaying ||
            resTimeline->currentTime != 0.0f) // NOSERIALIZE 필드는 기본값(0)으로 복원되어야 함
            return Fail("ActionTimelineComponent settings or transient state mismatch after loading.");

        const auto* resVFX = restoredWorld.try_get<Engine::CompositeVFXComponent>(restoredA);
        if (!resVFX || !resVFX->isPlaying || !resVFX->isLooping || resVFX->playRate != 0.85f ||
            resVFX->currentTime != 0.0f) // NOSERIALIZE 필드는 기본값(0)으로 복원되어야 함
            return Fail("CompositeVFXComponent settings or transient state mismatch after loading.");

        const auto* resParticle = restoredWorld.try_get<Engine::ParticleEffectComponent>(restoredA);
        if (!resParticle || resParticle->playState != Engine::EParticlePlayState::Playing ||
            resParticle->playRate != 1.25f)
            return Fail("ParticleEffectComponent settings mismatch after loading.");

        const auto* resChallenge = restoredWorld.try_get<Engine::AttackChallengeComponent>(restoredA);
        if (!resChallenge || resChallenge->TargetEntity.PersistentId != 1002ULL ||
            resChallenge->RequiredHits != 7 || std::abs(resChallenge->HitRadius - 4.25f) > 1.0e-4f ||
            std::abs(resChallenge->HitHeight - 3.5f) > 1.0e-4f || !resChallenge->UseGraphAttackInput)
            return Fail("AttackChallengeComponent settings mismatch after loading.");

        // 6. 엔티티 B 프로퍼티 및 런타임 필드 단언 검증
        const auto* resSprite = restoredWorld.try_get<Engine::SpriteAnimationComponent>(restoredB);
        if (!resSprite || resSprite->framesPerSecond != 24.0f || resSprite->playRate != 1.5f ||
            resSprite->playMode != Engine::ESpriteAnimationPlayMode::Loop || !resSprite->autoDeactivateOnFinish ||
            resSprite->autoDestroyOnFinish || !resSprite->isPlaying ||
            resSprite->currentFrameIndex != 0 || resSprite->elapsedTime != 0.0f) // NOSERIALIZE 필드는 기본값(0)
            return Fail("SpriteAnimationComponent settings or transient state mismatch after loading.");

        const auto* resFog = restoredWorld.try_get<Engine::FogComponent>(restoredB);
        if (!resFog || resFog->IsEnabled || resFog->FogType != Engine::EFogType::ExponentialHeight ||
            glm::distance(resFog->FogColor, glm::vec3(0.45f, 0.55f, 0.65f)) > 1.0e-4f ||
            std::abs(resFog->FogDensity - 0.035f) > 1.0e-4f || std::abs(resFog->FogHeightFalloff - 0.22f) > 1.0e-4f ||
            resFog->FogHeight != 45.0f || resFog->FogStartDistance != 12.0f || resFog->FogEndDistance != 280.0f ||
            std::abs(resFog->FogMaxOpacity - 0.92f) > 1.0e-4f)
            return Fail("FogComponent parameters mismatch after loading.");

        const auto* resCloud = restoredWorld.try_get<Engine::VolumetricCloudComponent>(restoredB);
        if (!resCloud || !resCloud->IsEnabled || resCloud->LayerBottomAltitude != 2200.0f ||
            resCloud->LayerHeight != 3400.0f || resCloud->TracingMaxDistance != 42000.0f ||
            std::abs(resCloud->CloudCoverage - 0.62f) > 1.0e-4f || std::abs(resCloud->CloudDensity - 1.35f) > 1.0e-4f ||
            std::abs(resCloud->WeatherMapSize - 28000.0f) > 1.0e-4f ||
            std::abs(resCloud->ShapeNoiseSize - 1800.0f) > 1.0e-4f ||
            std::abs(resCloud->DetailNoiseSize - 180.0f) > 1.0e-4f ||
            std::abs(resCloud->DetailErosionStrength - 0.35f) > 1.0e-4f ||
            std::abs(resCloud->WeatherMapClearThreshold - 0.55f) > 1.0e-4f ||
            std::abs(resCloud->VerticalShapeStrength - 0.65f) > 1.0e-4f ||
            std::abs(resCloud->AmbientOcclusionStrength - 0.45f) > 1.0e-4f ||
            resCloud->SunTransmittanceMaxSteps != 8 ||
            resCloud->ViewRaySampleMultiplier != 2 || resCloud->CloudRenderPassMode != 2 ||
            !resCloud->EnableCloudTemporalReconstruction || !resCloud->EnableCloudSunCache ||
            std::abs(resCloud->MultipleScatteringSoftness - 0.65f) > 1.0e-4f ||
            resCloud->SunShadowConeAngle != 1.5f || resCloud->CloudDebugView != 10 ||
            resCloud->DebugViewStepMeters != 50.0f || resCloud->DebugLightStepMeters != 25.0f ||
            std::abs(resCloud->WindSpeed - 14.5f) > 1.0e-4f ||
            !resCloud->CastCloudShadows || std::abs(resCloud->CloudShadowStrength - 0.4f) > 1.0e-4f ||
            std::abs(resCloud->CloudShadowScale - 1.5f) > 1.0e-4f ||
            glm::distance(resCloud->CloudAlbedo, glm::vec3(0.92f, 0.92f, 0.96f)) > 1.0e-4f)
            return Fail("VolumetricCloudComponent parameters mismatch after loading.");

        return true;
    }

    std::string EntityJson(uint64 id, std::string components = "", std::string hierarchy = "")
    {
        return "{\"Id\":" + std::to_string(id) + ",\"Components\":[" + components + "]" + hierarchy + "}";
    }

    std::string SceneJson(std::string entities, uint32 version = 1)
    {
        return "{\"Scene\":{\"Version\":" + std::to_string(version) +
            ",\"Name\":\"Loaded\",\"Active\":true,\"Entities\":[" + entities + "]}}";
    }

    bool CheckRejectedDocuments(const std::filesystem::path& directory)
    {
        const auto invalidPath = directory / "invalid-scene.json";
        const auto truncatedPath = directory / "truncated-scene.json";
        const auto missingPath = directory / "missing-scene.json";
        const std::string name = R"({"Type":"Engine::NameComponent","Data":{"name":"Entity"}})";
        const auto& transform = TransformJson;
        const std::string child = R"(,"Hierarchy":{"Parent":2,"Children":[]})";
        const std::string parent = R"(,"Hierarchy":{"Parent":0,"Children":[1]})";
        const std::string root = R"(,"Hierarchy":{"Parent":0,"Children":[]})";
        const std::vector<std::pair<std::string, archive::ArchiveErrorCode>> cases =
        {
            { SceneJson("", 2), archive::ArchiveErrorCode::InvalidValue },
            { SceneJson(R"({"Components":[]})"), archive::ArchiveErrorCode::MissingField },
            { SceneJson(EntityJson(0)), archive::ArchiveErrorCode::InvalidValue },
            { SceneJson(EntityJson(1) + "," + EntityJson(1)), archive::ArchiveErrorCode::InvalidValue },
            { SceneJson(EntityJson(1, R"({"Type":"","Data":{}})")),
                archive::ArchiveErrorCode::InvalidValue },
            { SceneJson(EntityJson(1, R"({"Type":"Engine::NameComponent","Data":{}})")),
                archive::ArchiveErrorCode::MissingField },
            { SceneJson(EntityJson(1, R"({"Type":"Engine::NameComponent","Data":{"name":3}})")),
                archive::ArchiveErrorCode::InvalidValue },
            { SceneJson(EntityJson(1, R"({"Type":"Engine::TransformComponent","Data":{)"
                R"("position":[0,0,0],"rotation":[0,0,0,0],"eulerRotation":[0,0,0],"scale":[1,1,1]}})")),
                archive::ArchiveErrorCode::InvalidValue },
            { SceneJson(EntityJson(1, name + "," + name)), archive::ArchiveErrorCode::InvalidValue },
            { SceneJson(EntityJson(1, R"({"Type":"Engine::IDComponent","Data":{"id":2}})")),
                archive::ArchiveErrorCode::InvalidValue },
            { SceneJson(EntityJson(1, R"({"Type":"Engine::WorldTransformComponent","Data":{}})")),
                archive::ArchiveErrorCode::InvalidValue },
            { SceneJson(EntityJson(1, R"({"Type":"Engine::HierarchyComponent","Data":{}})")),
                archive::ArchiveErrorCode::InvalidValue },
            { SceneJson(EntityJson(1, transform, child)), archive::ArchiveErrorCode::InvalidValue },
            { SceneJson(EntityJson(2, transform, parent)), archive::ArchiveErrorCode::InvalidValue },
            { SceneJson(EntityJson(1, transform, child) + "," + EntityJson(2, transform, root)),
                archive::ArchiveErrorCode::InvalidValue },
            { SceneJson(EntityJson(2, transform, parent) + "," + EntityJson(1, transform, root)),
                archive::ArchiveErrorCode::InvalidValue },
            { SceneJson(EntityJson(1, transform, child) + "," + EntityJson(2, transform)),
                archive::ArchiveErrorCode::InvalidValue },
            { SceneJson(EntityJson(1, transform, child) + "," + EntityJson(2, transform,
                R"(,"Hierarchy":{"Parent":0,"Children":[1,1]})")), archive::ArchiveErrorCode::InvalidValue },
            { SceneJson(EntityJson(1, transform, R"(,"Hierarchy":{"Parent":1,"Children":[1]})")),
                archive::ArchiveErrorCode::InvalidValue },
            { SceneJson(EntityJson(1, transform, R"(,"Hierarchy":{"Parent":2,"Children":[2]})") + "," +
                EntityJson(2, transform, R"(,"Hierarchy":{"Parent":1,"Children":[1]})")),
                archive::ArchiveErrorCode::InvalidValue },
            { SceneJson(EntityJson(1, name, child) + "," + EntityJson(2, transform, parent)),
                archive::ArchiveErrorCode::InvalidValue },
        };
        auto& manager = Engine::SceneManager::Get();
        Engine::Scene* current = manager.GetCurrentScene();
        const auto savedName = current->GetName();
        for (std::size_t i = 0; i < cases.size(); ++i)
        {
            archive::JsonArchive reader;
            if (!reader.Decode(cases[i].first)) return Fail("Malformed-input test JSON is invalid.");
            Engine::Scene* candidate = nullptr;
            const auto result = Engine::Scene::CreateFromArchive(reader, candidate);
            ScenePtr cleanup(candidate);
            if (result.Code != cases[i].second || candidate != nullptr || reader.GetObjectDepth() != 0)
            {
                std::cerr << "Unexpected rejection for case " << i << ": " << static_cast<int>(result.Code)
                    << ", " << result.Field << '\n';
                return false;
            }
            if (!reader.SaveToFile(invalidPath) ||
                manager.LoadScene(reader, invalidPath.wstring()) == Engine::EResult::Success ||
                manager.GetCurrentScene() != current || current->GetName() != savedName)
                return Fail("Failed scene load changed the active scene.");
        }
        std::ofstream truncated(truncatedPath, std::ios::binary);
        truncated << "{\"Scene\":";
        truncated.close();
        if (!truncated) return Fail("Could not write truncated scene fixture.");
        archive::JsonArchive reader;
        if (manager.LoadScene(reader, truncatedPath.wstring()) == Engine::EResult::Success ||
            manager.LoadScene(reader, missingPath.wstring()) == Engine::EResult::Success ||
            manager.GetCurrentScene() != current)
            return Fail("File parse/open failure replaced the current scene.");
        return true;
    }

    bool CheckTransitionOwnership(const std::filesystem::path& request)
    {
        using Engine::EResult;
        using Engine::SceneTransitionManager;
        auto& manager = Engine::SceneManager::Get();
        auto* transition = SceneTransitionManager::Create();
        auto* current = manager.GetCurrentScene();
        auto completed = std::make_shared<int>(0);
        if (!transition || transition->TransitionToScene(request, 0.0f, 0.0f, nullptr,
            [completed]() { ++*completed; }) != EResult::Success)
            return Fail("Could not start scene transition.");

        transition->Update(0.0f);
        if (!manager.IsAsyncLoadingScene())
            return Fail("Transition did not start its own load.");

        // 같은 파일의 새 요청도 이전 전환의 진행률, 완료 콜백, 취소 대상이 아니다.
        manager.CancelAsyncLoadScene();
        if (manager.BeginAsyncLoadScene(request.wstring()) != EResult::Success)
            return Fail("Could not replace cancelled transition load.");
        const bool reportedIdle = transition->GetProgress() == 0.0f;
        transition->Update(0.0f);
        if (!reportedIdle || transition->IsTransitioning() || *completed ||
            !manager.IsAsyncLoadingScene() || manager.GetCurrentScene() != current)
            return Fail("Old transition consumed the replacement load.");

        manager.CancelAsyncLoadScene();
        if (transition->TransitionToScene(request, 0.0f, 0.0f) != EResult::Success)
            return Fail("Transition retry failed.");
        transition->Update(0.0f);
        if (!manager.IsAsyncLoadingScene())
            return Fail("Transition retry did not start.");
        SceneTransitionManager::Destroy();
        if (manager.IsAsyncLoadingScene() || manager.GetCurrentScene() != current)
            return Fail("Transition teardown left its own load active.");

        transition = SceneTransitionManager::Create();
        if (!transition || transition->TransitionToScene(request, 0.0f, 0.0f, nullptr,
            [completed]() { ++*completed; }) != EResult::Success)
            return Fail("Transition restart failed.");
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (transition->IsTransitioning() && std::chrono::steady_clock::now() < deadline)
        {
            transition->Update(0.0f);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        transition->Update(0.0f);
        const bool finished = !transition->IsTransitioning() && *completed == 1 && !manager.IsAsyncLoadingScene();
        SceneTransitionManager::Destroy();
        return finished || Fail("Restarted transition did not complete exactly once.");
    }

    bool CheckSceneFileLookup(const std::filesystem::path& directory, Engine::Scene& original)
    {
        using Engine::EResult;
        using State = Engine::EAsyncSceneLoadState;
        auto& manager = Engine::SceneManager::Get();
        const auto request = directory / "managed-scene.json";
        archive::JsonArchive reader;
        if (manager.LoadScene(reader, request.wstring()) != EResult::Success ||
            !manager.GetCurrentScene() || !CheckRestored(*manager.GetCurrentScene(), original))
            return Fail("Synchronous load missed the .bamscene.json fallback.");

        auto* current = manager.GetCurrentScene();
        if (manager.LoadSceneAdditive(request, "Lookup") != EResult::Success)
            return Fail("Additive load missed the .bamscene.json fallback.");
        auto* additive = manager.GetAdditiveScene("Lookup");
        if (!additive || additive == current || !additive->FindEntityById(RootId) ||
            manager.UnloadAdditiveScene("Lookup") != EResult::Success || manager.GetCurrentScene() != current)
            return Fail("Additive load or unload changed the primary scene.");

        if (!CheckTransitionOwnership(request))
            return false;
        current = manager.GetCurrentScene();
        if (!current || !CheckRestored(*current, original))
            return Fail("Transition opened the wrong scene.");
        if (manager.BeginAsyncLoadScene(request.wstring()) != EResult::Success)
            return Fail("Async load missed the .bamscene.json fallback.");
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (manager.GetAsyncLoadState() == State::Reading && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        if (manager.GetAsyncLoadState() != State::Ready || manager.GetCurrentScene() != current)
        {
            manager.CancelAsyncLoadScene();
            return Fail("Async read did not reach Ready with the original scene intact.");
        }
        if (manager.StepAsyncLoadScene() != State::Completed || manager.StepAsyncLoadScene() != State::Idle ||
            !manager.GetCurrentScene() || !CheckRestored(*manager.GetCurrentScene(), original))
            return Fail("Async scene did not open exactly once.");

        // 요청한 파일이 있으면 파싱 실패 시에도 다른 파일로 대체하지 않는다.
        current = manager.GetCurrentScene();
        std::ofstream broken(request, std::ios::binary);
        broken << "{";
        broken.close();
        if (!broken || manager.LoadScene(reader, request.wstring()) == EResult::Success ||
            manager.GetCurrentScene() != current)
            return Fail("A malformed exact match was replaced by the compatibility file.");
        return true;
    }

    bool CheckManagerAndWriteFailure()
    {
        auto original = MakeScene();
        auto& manager = Engine::SceneManager::Get();
        if (manager.OpenScene(original.get()) != Engine::EResult::Success)
            return Fail("Initial scene activation failed.");
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto directory = std::filesystem::current_path() / ("scene-lookup-" + std::to_string(stamp));
        std::error_code error;
        if (!std::filesystem::create_directory(directory, error))
            return Fail("Could not create scene fixture directory.");
        struct FileScope
        {
            std::filesystem::path Directory;
            ~FileScope()
            {
                std::error_code ignored;
                for (const auto* file : { "managed-scene.bamscene.json", "managed-scene.json",
                    "invalid-scene.json", "truncated-scene.json" })
                    std::filesystem::remove(Directory / file, ignored);
                std::filesystem::remove(Directory, ignored);
            }
        } files{ directory };
        const auto scenePath = directory / "managed-scene.bamscene.json";
        archive::JsonArchive writer;
        if (manager.SaveScene(writer, scenePath.wstring()) != Engine::EResult::Success)
            return Fail("SceneManager save failed.");
        std::string before;
        if (!writer.Encode(before) || before.find("WorldTransformComponent") != std::string::npos)
            return Fail("Derived components were serialized.");
        auto& world = original->GetRegistry();
        const auto root = original->FindEntityById(RootId).GetEntityHandle();
        struct UnregisteredStorage { int Value = 0; };
        world.emplace<UnregisteredStorage>(root);
        if (original->WriteArchive(writer).Code != archive::ArchiveErrorCode::UnsupportedType ||
            manager.SaveScene(writer, scenePath.wstring()) == Engine::EResult::Success)
            return Fail("Unregistered component storage was silently skipped.");
        archive::JsonArchive disk;
        std::string after, onDisk;
        if (!writer.Encode(after) || after != before || !disk.LoadFromFile(scenePath) ||
            !disk.Encode(onDisk) || onDisk != before)
            return Fail("Rejected serialization changed the document or existing file.");
        world.remove<UnregisteredStorage>(root);
        const auto savedChildren = world.get<Engine::HierarchyComponent>(root).children;
        world.get<Engine::HierarchyComponent>(root).children = { entt::null };
        if (original->WriteArchive(writer).Code != archive::ArchiveErrorCode::InvalidValue ||
            !writer.Encode(after) || after != before)
            return Fail("Invalid hierarchy was written or changed the existing document.");
        world.get<Engine::HierarchyComponent>(root).children = savedChildren;
        archive::JsonArchive reader;
        if (manager.LoadScene(reader, scenePath.wstring()) != Engine::EResult::Success ||
            manager.GetCurrentScene() == original.get() || !CheckRestored(*manager.GetCurrentScene(), *original))
            return Fail("SceneManager did not replace the scene after successful restoration.");
        if (!CheckSceneFileLookup(directory, *original) || !CheckRejectedDocuments(directory)) return false;
        // Check a payload failure inside the outer Scene object, after earlier fields have been written.
        const auto first = original->FindEntityById(FirstChildId).GetEntityHandle();
        world.get<Engine::TransformComponent>(first).position.x = std::numeric_limits<float>::infinity();
        if (original->WriteArchive(writer).Code != archive::ArchiveErrorCode::InvalidValue ||
            !writer.Encode(after) || before != after)
            return Fail("Partial scene serialization was committed after an invalid transform.");
        return true;
    }

    // Sky Atmosphere에 저장된 이전 구름 설정은 Volumetric Cloud로 옮겨야 한다.
    bool CheckLegacySkyCloudMigration()
    {
        const auto load = [](Engine::Scene& source, const char* enableClouds) -> ScenePtr
            {
                archive::JsonArchive writer;
                std::string json;
                if (!source.WriteArchive(writer) || !writer.Encode(json)) return nullptr;

                const std::string key = "\"AutoSyncDirectionalLight\"";
                const std::string legacy = std::string("\"EnableClouds\":") + enableClouds +
                    ",\"CloudCoverage\":0.25,\"CloudDensity\":0.5,\"CloudSpeed\":0.125,\"CloudAltitude\":3000,";
                if (json.find("EnableClouds") != std::string::npos) return nullptr;
                for (std::size_t at = json.find(key); at != std::string::npos; at = json.find(key, at + legacy.size() + key.size()))
                    json.insert(at, legacy);

                archive::JsonArchive reader;
                Engine::Scene* output = nullptr;
                if (!reader.Decode(json) || !Engine::Scene::CreateFromArchive(reader, output)) return nullptr;
                return ScenePtr(output);
            };
        const auto cloudCount = [](Engine::Scene& scene) { return scene.GetRegistry().storage<Engine::VolumetricCloudComponent>().size(); };

        ScenePtr source(Engine::Scene::Create());
        auto& world = source->GetRegistry();
        const auto first = AddSpatialEntity(*source, 2001ULL, L"Sky", { 0.0f, 0.0f, 0.0f });
        world.emplace<Engine::SkyAtmosphereComponent>(first);

        auto restored = load(*source, "true");
        if (!restored || cloudCount(*restored) != 1) return Fail("Legacy sky clouds were not migrated.");
        const auto* cloud = restored->GetRegistry().try_get<Engine::VolumetricCloudComponent>(
            restored->FindEntityById(2001ULL).GetEntityHandle());
        if (!cloud || !cloud->IsEnabled || cloud->CastCloudShadows || cloud->CloudCoverage != 0.25f || cloud->CloudDensity != 0.5f ||
            cloud->WindSpeed != 12.5f || cloud->LayerBottomAltitude != 3000.0f || cloud->DetailErosionStrength != 1.0f ||
            cloud->WeatherMapClearThreshold != 0.0f || cloud->VerticalShapeStrength != 0.0f || cloud->AmbientOcclusionStrength != 0.0f ||
            cloud->SunTransmittanceMaxSteps != 4 || cloud->ViewRaySampleMultiplier != 1 || cloud->MultipleScatteringSoftness != 0.0f ||
            cloud->SunShadowConeAngle != 0.0f || cloud->CloudDebugView != 0 || cloud->CloudRenderPassMode != 0 ||
            cloud->EnableCloudTemporalReconstruction || cloud->EnableCloudSunCache ||
            cloud->DebugViewStepMeters != 100.0f || cloud->DebugLightStepMeters != 100.0f)
            return Fail("Migrated cloud settings changed.");

        // 다시 저장하면 이전 필드가 남지 않고 그대로 복원된다.
        archive::JsonArchive rewritten;
        std::string rewrittenJson;
        if (!restored->WriteArchive(rewritten) || !rewritten.Encode(rewrittenJson) ||
            rewrittenJson.find("EnableClouds") != std::string::npos)
            return Fail("Migrated scene still stores legacy cloud fields.");

        restored = load(*source, "false");
        if (!restored || cloudCount(*restored) != 0) return Fail("Disabled legacy clouds were migrated.");

        // 이전 렌더러는 비활성 Sky Atmosphere의 구름을 그리지 않았다.
        world.get<Engine::SkyAtmosphereComponent>(first).IsEnabled = false;
        restored = load(*source, "true");
        if (!restored || cloudCount(*restored) != 0) return Fail("Clouds of a disabled sky were migrated.");
        world.get<Engine::SkyAtmosphereComponent>(first).IsEnabled = true;

        // 이전 렌더러는 활성 Volumetric Cloud를 우선했다.
        const auto second = AddSpatialEntity(*source, 2002ULL, L"Cloud", { 0.0f, 0.0f, 0.0f });
        world.emplace<Engine::VolumetricCloudComponent>(second).CloudCoverage = 0.75f;
        restored = load(*source, "true");
        if (!restored || cloudCount(*restored) != 1 || restored->GetRegistry().get<Engine::VolumetricCloudComponent>(
            restored->FindEntityById(2002ULL).GetEntityHandle()).CloudCoverage != 0.75f)
            return Fail("An active volumetric cloud was not preferred over legacy clouds.");
        return true;
    }

    bool CheckSkyIblArchive()
    {
        ScenePtr source(Engine::Scene::Create());
        const auto entity = AddSpatialEntity(*source, 2010ULL, L"Sky IBL", { 0.0f, 0.0f, 0.0f });
        auto& sky = source->GetRegistry().emplace<Engine::SkyAtmosphereComponent>(entity);
        sky.EnableTransmittanceLut = false;
        sky.EnableMultipleScatteringLut = false;
        sky.EnableSkyViewLut = false;
        sky.EnableSkyViewLutWithClouds = true;
        sky.EnableAerialPerspective = true;
        sky.EnableDynamicSkyIBL = true;
        sky.DynamicIBLUpdateThresholdDeg = 2.5f;
        sky.MoonOrbitOffsetHours = 9.0f;
        sky.MoonOrbitTilt = 10.0f;
        sky.MoonPhase = 0.25f;
        sky.MoonAngularRadius = 1.5f;
        sky.MoonDiscIntensity = 2.0f;
        sky.MoonHaloRadius = 12.0f;
        sky.MoonHaloIntensity = 0.125f;
        source->GetRegistry().emplace<Engine::LightComponent>(entity).AtmosphereRole = Engine::EAtmosphereLightRole::Moon;

        archive::JsonArchive writer;
        std::string json;
        if (!source->WriteArchive(writer) || !writer.Encode(json))
            return Fail("Sky IBL scene serialization failed.");

        const auto load = [](const std::string& text) -> ScenePtr
            {
                archive::JsonArchive reader;
                Engine::Scene* output = nullptr;
                if (!reader.Decode(text) || !Engine::Scene::CreateFromArchive(reader, output)) return nullptr;
                return ScenePtr(output);
            };
        const auto readSky = [](ScenePtr& scene) -> const Engine::SkyAtmosphereComponent*
            {
                const auto entity = scene ? scene->FindEntityById(2010ULL) : Engine::Entity::Null();
                return entity ? scene->GetRegistry().try_get<Engine::SkyAtmosphereComponent>(entity.GetEntityHandle()) : nullptr;
            };

        const auto readLight = [](ScenePtr& scene) -> const Engine::LightComponent*
            {
                const auto entity = scene ? scene->FindEntityById(2010ULL) : Engine::Entity::Null();
                return entity ? scene->GetRegistry().try_get<Engine::LightComponent>(entity.GetEntityHandle()) : nullptr;
            };

        auto restored = load(json);
        const auto* restoredSky = readSky(restored);
        const auto* restoredLight = readLight(restored);
        if (!restoredLight || restoredLight->AtmosphereRole != Engine::EAtmosphereLightRole::Moon)
            return Fail("The atmosphere light role was not restored.");
        if (!restoredSky || restoredSky->EnableTransmittanceLut || restoredSky->EnableMultipleScatteringLut ||
            restoredSky->EnableSkyViewLut || !restoredSky->EnableSkyViewLutWithClouds ||
            !restoredSky->EnableAerialPerspective || !restoredSky->EnableDynamicSkyIBL ||
            restoredSky->DynamicIBLUpdateThresholdDeg != 2.5f)
            return Fail("Sky IBL controls were not restored.");

        if (restoredSky->MoonOrbitOffsetHours != 9.0f || restoredSky->MoonOrbitTilt != 10.0f ||
            restoredSky->MoonPhase != 0.25f || restoredSky->MoonAngularRadius != 1.5f ||
            restoredSky->MoonDiscIntensity != 2.0f || restoredSky->MoonHaloRadius != 12.0f || restoredSky->MoonHaloIntensity != 0.125f)
            return Fail("The moon controls were not restored.");

        for (const auto* key : { "\"EnableDynamicSkyIBL\"", "\"DynamicIBLUpdateThresholdDeg\"", "\"AtmosphereRole\"",
            "\"EnableTransmittanceLut\"", "\"EnableMultipleScatteringLut\"", "\"EnableSkyViewLut\"", "\"EnableAerialPerspective\"",
            "\"EnableSkyViewLutWithClouds\"",
            "\"MoonOrbitOffsetHours\"", "\"MoonOrbitTilt\"", "\"MoonPhase\"", "\"MoonAngularRadius\"",
            "\"MoonDiscIntensity\"", "\"MoonHaloRadius\"", "\"MoonHaloIntensity\"" })
        {
            const auto start = json.find(key);
            const auto end = start != std::string::npos ? json.find_first_of(",}", start) : std::string::npos;
            if (end == std::string::npos) return Fail("Sky IBL JSON member missing.");
            if (json[end] == ',') json.erase(start, end - start + 1);
            else
            {
                const auto comma = json.rfind(',', start);
                if (comma == std::string::npos) return Fail("Sky IBL JSON member has no separator.");
                json.erase(comma, end - comma);
            }
        }
        restored = load(json);
        restoredSky = readSky(restored);
        restoredLight = readLight(restored);
        if (!restoredLight || restoredLight->AtmosphereRole != Engine::EAtmosphereLightRole::Automatic)
            return Fail("Legacy directional lights must default to automatic atmosphere selection.");
        if (!restoredSky || !restoredSky->EnableTransmittanceLut || !restoredSky->EnableMultipleScatteringLut ||
            !restoredSky->EnableSkyViewLut || restoredSky->EnableSkyViewLutWithClouds ||
            restoredSky->EnableAerialPerspective || restoredSky->EnableDynamicSkyIBL ||
            restoredSky->DynamicIBLUpdateThresholdDeg != 1.0f)
            return Fail("Legacy sky must default to atmosphere LUTs on and dynamic IBL off.");
        if (restoredSky->MoonOrbitOffsetHours != 12.0f || restoredSky->MoonOrbitTilt != 0.0f || restoredSky->MoonPhase != 0.5f ||
            restoredSky->MoonAngularRadius != 0.75f || restoredSky->MoonDiscIntensity != 1.25f ||
            restoredSky->MoonHaloRadius != 9.0f || restoredSky->MoonHaloIntensity != 0.05f)
            return Fail("Legacy sky must default to the original full moon appearance.");
        return true;
    }

    bool CheckEmptyScene()
    {
        ScenePtr scene(Engine::Scene::Create());
        archive::BeveArchive archive;
        Engine::Scene* output = nullptr;
        if (!scene->WriteArchive(archive) || !Engine::Scene::CreateFromArchive(archive, output))
            return Fail("Empty scene round-trip failed.");
        ScenePtr restored(output);
        return restored != nullptr && !restored->FindEntityById(1);
    }

    bool CheckHierarchyDepthAndIds()
    {
        for (uint64 depth : { 256ULL, 257ULL })
        {
            std::string entities;
            for (uint64 id = 1; id <= depth; ++id)
            {
                const auto parent = id == depth ? 0 : id + 1;
                const auto children = id == 1 ? "" : std::to_string(id - 1);
                const auto hierarchy = ",\"Hierarchy\":{\"Parent\":" + std::to_string(parent) +
                    ",\"Children\":[" + children + "]}";
                if (!entities.empty()) entities += ",";
                entities += EntityJson(id, TransformJson, hierarchy);
            }
            archive::JsonArchive reader;
            if (!reader.Decode(SceneJson(entities))) return Fail("Hierarchy depth test JSON is invalid.");
            Engine::Scene* output = nullptr;
            const auto result = Engine::Scene::CreateFromArchive(reader, output);
            ScenePtr restored(output);
            if ((depth == 256 && (!result || output == nullptr)) ||
                (depth == 257 && (result.Code != archive::ArchiveErrorCode::InvalidValue || output != nullptr)))
                return Fail("Hierarchy depth boundary validation failed.");
        }
        archive::JsonArchive reader;
        if (!reader.Decode(SceneJson(EntityJson(1) + "," + EntityJson(2) + "," + EntityJson(4)))) return false;
        Engine::Scene* output = nullptr;
        if (!Engine::Scene::CreateFromArchive(reader, output)) return false;
        ScenePtr restored(output);
        const auto handle = restored->CreateEntity().GetEntityHandle();
        if (restored->GetRegistry().get<Engine::IDComponent>(handle).id != 5)
            return Fail("Persistent ID allocation did not skip an occupied value.");
        archive::JsonArchive writer;
        if (!restored->WriteArchive(writer)) return false;
        std::string before, after;
        if (!writer.Encode(before)) return false;
        restored->GetRegistry().get<Engine::IDComponent>(handle).id = 1;
        if (restored->WriteArchive(writer).Code != archive::ArchiveErrorCode::InvalidValue ||
            !writer.Encode(after) || before != after)
            return Fail("Duplicate persistent IDs were saved.");
        restored->GetRegistry().get<Engine::IDComponent>(handle).id = 0;
        if (restored->WriteArchive(writer).Code != archive::ArchiveErrorCode::InvalidValue)
            return Fail("Zero persistent ID was saved.");
        ScenePtr collisionScene(Engine::Scene::Create());
        if (!collisionScene) return Fail("Failed to create ID collision test scene.");

        for (uint64 i = 0; i < 4; ++i)
        {
            auto created = collisionScene->CreateEntity();
            collisionScene->GetRegistry().get<Engine::IDComponent>(created.GetEntityHandle()).id = i + 5;
        }

        const auto nextHandle = collisionScene->CreateEntity().GetEntityHandle();
        if (collisionScene->GetRegistry().get<Engine::IDComponent>(nextHandle).id != 9)
            return Fail("Persistent ID allocation did not skip consecutive occupied values.");

        struct AllocationCase { std::string Entities; uint64 NextId; };
        const AllocationCase allocationCases[] = {
            { EntityJson(1) + "," + EntityJson(2), 3 },
            { EntityJson(2) + "," + EntityJson(1), 4 },
            { EntityJson(5) + "," + EntityJson(6) + "," + EntityJson(7) + "," + EntityJson(8), 9 },
            { EntityJson((std::numeric_limits<uint64>::max)()), 2 }
        };

        for (const auto& allocation : allocationCases)
        {
            archive::JsonArchive allocationReader;
            if (!allocationReader.Decode(SceneJson(allocation.Entities)))
                return Fail("Invalid ID allocation test JSON.");

            Engine::Scene* loaded = nullptr;
            if (!Engine::Scene::CreateFromArchive(allocationReader, loaded))
                return Fail("ID allocation test scene load failed.");

            ScenePtr allocationScene(loaded);
            const auto createdHandle = allocationScene->CreateEntity().GetEntityHandle();
            if (allocationScene->GetRegistry().get<Engine::IDComponent>(createdHandle).id != allocation.NextId)
                return Fail("Scene loading changed the next persistent ID.");
        }
        return true;
    }

    bool CheckStoredResourceReferences(const archive::IArchive& ar, std::string_view root, const Engine::ResourceReferenceSet& expected)
    {
        Engine::ResourceReferenceSet actual;
        bool unused = false;

        const auto result = ar.ReadObject(root, unused,
            [&](archive::IArchive& object, bool&) -> archive::ArchiveResult
            {
                return object.ReadObjectArray("ResourceReferences",
                    [&](archive::IArchive& entry, std::size_t) -> archive::ArchiveResult
                    {
                        Engine::ResourceReference reference;
                        auto read = entry.Read("AssetKey", reference.AssetKey);
                        if (read) read = entry.Read("AssetPath", reference.AssetPath);
                        if (!read) return read;

                        if (!actual.insert(std::move(reference)).second)
                            return { archive::ArchiveErrorCode::InvalidValue, "ResourceReferences" };

                        return {};
                    });
            });

        if (!result || actual != expected)
            return Fail("Stored resource reference list did not match.");

        return true;
    }

    bool CheckResourceReferenceIds()
    {
        const char* uuid = "123e4567-e89b-42d3-a456-426614174000";
        Engine::AssetId id;
        if (!Engine::AssetId::TryParse(uuid, id))
            return Fail("Test asset ID did not parse.");

        archive::JsonArchive reader;
        Engine::ResourceReferenceSet references;
        const std::string json = std::string(R"({"ResourceReferences":[{"AssetKey":"A","AssetPath":"p.json","AssetId":")") + uuid + R"("}]})";
        if (!reader.Decode(json) ||
            !archive_resource::ReadResourceReferences(reader, "ResourceReferences", references) ||
            references.size() != 1 || references.begin()->Id != id)
            return Fail("Resource reference AssetId was not read.");

        archive::JsonArchive writer;
        std::string encoded;
        archive::JsonArchive again;
        Engine::ResourceReferenceSet roundTrip;
        if (!archive_resource::WriteResourceReferences(writer, "ResourceReferences", references) ||
            !writer.Encode(encoded) || encoded.find("AssetId") == std::string::npos ||
            !again.Decode(encoded) ||
            !archive_resource::ReadResourceReferences(again, "ResourceReferences", roundTrip) || roundTrip != references)
            return Fail("Resource reference AssetId did not round trip.");

        if (!reader.Decode(R"({"ResourceReferences":[{"AssetKey":"A","AssetId":"not-an-id"}]})"))
            return Fail("Invalid-ID fixture was not valid JSON.");
        references.clear();
        const auto bad = archive_resource::ReadResourceReferences(reader, "ResourceReferences", references);
        if (bad || bad.Code != archive::ArchiveErrorCode::InvalidValue)
            return Fail("Invalid AssetId text was accepted.");

        return true;
    }

    class DirectPathTestResolver final : public Engine::IAssetIdResolver
    {
    public:
        std::wstring HintPath;
        Engine::AssetId HintId;
        Engine::AssetId TargetId;
        std::wstring TargetUri;
        Engine::AssetIdLookup LookupResult = Engine::AssetIdLookup::Found;

        Engine::AssetIdLookup FindPath(const Engine::AssetId& id, std::wstring& outUri) override
        {
            if (id != TargetId)
                return Engine::AssetIdLookup::NotFound;
            if (LookupResult != Engine::AssetIdLookup::Found)
                return LookupResult;
            outUri = TargetUri;
            return LookupResult;
        }

        bool FindId(const std::wstring& uriOrPath, Engine::AssetId& outId) override
        {
            if (uriOrPath != HintPath)
                return false;
            outId = HintId;
            return true;
        }
    };

    class TimelineAssetPathTestResolver final : public Engine::IAssetIdResolver
    {
    public:
        struct Mapping
        {
            std::wstring HintPath;
            Engine::AssetId Id;
            std::wstring CurrentUri;
        };

        std::vector<Mapping> Mappings;
        Engine::AssetId ReplacementId;
        Engine::AssetIdLookup LookupResult = Engine::AssetIdLookup::Found;
        bool StaleHints = false;

        Engine::AssetIdLookup FindPath(const Engine::AssetId& id, std::wstring& outUri) override
        {
            if (LookupResult != Engine::AssetIdLookup::Found)
                return LookupResult;
            const auto mapping = std::find_if(Mappings.begin(), Mappings.end(),
                [&id](const Mapping& value) { return value.Id == id; });
            if (mapping == Mappings.end())
                return Engine::AssetIdLookup::NotFound;
            outUri = mapping->CurrentUri;
            return Engine::AssetIdLookup::Found;
        }

        bool FindId(const std::wstring& uriOrPath, Engine::AssetId& outId) override
        {
            const auto mapping = std::find_if(Mappings.begin(), Mappings.end(),
                [&uriOrPath](const Mapping& value) { return value.HintPath == uriOrPath; });
            if (mapping == Mappings.end())
                return false;
            outId = StaleHints ? ReplacementId : mapping->Id;
            return true;
        }
    };

    bool CheckMeshHandlePrefersMatchingAssetId()
    {
        const std::wstring oldUri = L"Project://asset-id-old.bammesh.json";
        const std::wstring movedUri = L"Project://asset-id-moved.bammesh.json";
        constexpr const char* movedId = "a23e4567-e89b-42d3-a456-426614174000";
        DirectPathTestResolver resolver;
        if (!Engine::AssetId::TryParse(movedId, resolver.TargetId))
            return Fail("Moved mesh test ID did not parse.");
        resolver.TargetUri = movedUri;
        resolver.HintPath = movedUri;
        resolver.HintId = resolver.TargetId;

        namespace fs = std::filesystem;
        std::error_code error;
        const auto workingDirectory = fs::current_path(error);
        if (error) return Fail("Could not resolve the mesh AssetId test directory.");
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto root = workingDirectory / ("mesh-asset-id-check-" + std::to_string(stamp));
        if (!fs::create_directory(root, error)) return Fail("Could not create the mesh AssetId test directory.");

        const auto oldFile = root / "asset-id-old.bammesh.json";
        const auto movedFile = root / "asset-id-moved.bammesh.json";
        struct FixtureScope
        {
            const fs::path& Root;
            const fs::path& OldFile;
            const fs::path& MovedFile;
            fs::path PreviousAssetRoot = Engine::PlatformPath::GetProjectAssetRoot();
            Engine::IAssetIdResolver* PreviousResolver = Engine::GetAssetIdResolver();

            ~FixtureScope()
            {
                Engine::SetAssetIdResolver(PreviousResolver);
                Engine::PlatformPath::SetProjectAssetRoot(PreviousAssetRoot);
                std::error_code ignored;
                fs::remove(OldFile, ignored);
                fs::remove(MovedFile, ignored);
                fs::remove(Root, ignored);
            }
        } fixture{ root, oldFile, movedFile };
        Engine::PlatformPath::SetProjectAssetRoot(root);
        Engine::SetAssetIdResolver(&resolver);

        Engine::VertexPosition positions[] = {
            { { 0.0f, 0.0f, 0.0f } }, { { 1.0f, 0.0f, 0.0f } }, { { 0.0f, 1.0f, 0.0f } }, { { 1.0f, 1.0f, 0.0f } }
        };
        uint32 indices[] = { 0, 1, 2, 1, 3, 2 };
        const auto writeMesh = [&](const std::wstring& uri, const fs::path& path, uint32 vertices, uint32 indexCount)
        {
            Engine::MeshCreateDesc desc{};
            desc.Key = uri;
            desc.Path = path.wstring();
            desc.Streams[static_cast<uint32>(Engine::EMeshStream::Position)] = { positions, vertices, sizeof(positions[0]) };
            desc.IndexData = indices;
            desc.IndexCount = indexCount;
            desc.IndexStride = sizeof(indices[0]);
            auto* mesh = Engine::Mesh::Create(&desc);
            if (!mesh) return false;

            archive::JsonArchive writer;
            const bool saved = mesh->WriteArchive(writer) && writer.SaveToFile(path);
            mesh->Free();
            delete mesh;
            return saved;
        };
        if (!writeMesh(oldUri, oldFile, 4, 6) || !writeMesh(movedUri, movedFile, 3, 3))
            return Fail("Could not write the moved and replacement mesh fixtures.");

        const std::string reference =
            R"({"Mesh":{"Null":false,"AssetKey":"Project://asset-id-old.bammesh.json",)"
            R"("AssetPath":"Project://asset-id-moved.bammesh.json","AssetId":")" + std::string(movedId) + R"("}})";
        archive::JsonArchive reader;
        if (!reader.Decode(reference)) return Fail("Could not decode the mixed key and AssetId fixture.");

        auto& manager = Engine::ResourceManager::Get();
        const auto removeCachedMeshes = [&]()
        {
            for (const auto* uri : { &oldUri, &movedUri })
            {
                const auto handle = manager.FindHandleByFilePath(*uri);
                if (handle.IsValid() && Engine::IsFailure(manager.DestroyResource(handle))) return false;
            }
            return true;
        };
        const auto restoresMovedMesh = [&]()
        {
            Engine::ResourceHandle<Engine::Mesh> mesh;
            return archive_resource::ReadHandle(reader, "Mesh", mesh) && mesh.IsValid() && mesh->GetIndexCount() == 3;
        };

        if (manager.FindHandleByFilePath(oldUri).IsValid() || manager.FindHandleByFilePath(movedUri).IsValid())
            return Fail("Mesh AssetId test did not start with a cold cache.");
        const bool coldCachePassed = restoresMovedMesh();
        if (!removeCachedMeshes()) return Fail("Could not clear the mesh cache after the cold-cache check.");

        const auto replacement = manager.LoadFile(oldUri);
        if (!replacement.IsValid() || manager.FindHandleByKey(oldUri) != replacement)
            return Fail("Could not prime the stale key with the replacement mesh.");
        const bool warmCachePassed = restoresMovedMesh();
        if (!removeCachedMeshes()) return Fail("Could not clear the mesh cache after the warm-cache check.");

        if (!coldCachePassed) Fail("Cold cache: mesh handle did not resolve to the matching AssetId.");
        if (!warmCachePassed) Fail("Warm cache: mesh handle did not resolve to the matching AssetId.");
        return coldCachePassed && warmCachePassed;
    }

    bool CheckDirectGraphPathIdRemap()
    {
        Engine::AssetId graphId;
        Engine::AssetId replacementId;
        if (!Engine::AssetId::TryParse("123e4567-e89b-42d3-a456-426614174000", graphId) ||
            !Engine::AssetId::TryParse("987e6543-e89b-42d3-a456-426614174000", replacementId))
            return Fail("Direct path test IDs did not parse.");

        const std::wstring oldPath = L"Project://Graphs/Old.bamgraph.json";
        const std::wstring newPath = L"Project://Graphs/Renamed.bamgraph.json";
        DirectPathTestResolver resolver;
        resolver.HintPath = oldPath;
        resolver.HintId = graphId;
        resolver.TargetId = graphId;
        resolver.TargetUri = newPath;
        struct ResolverScope
        {
            Engine::IAssetIdResolver* Previous = Engine::GetAssetIdResolver();
            explicit ResolverScope(Engine::IAssetIdResolver* resolver) { Engine::SetAssetIdResolver(resolver); }
            ~ResolverScope() { Engine::SetAssetIdResolver(Previous); }
        } resolverScope(&resolver);

        ScenePtr source = MakeScene();
        const auto entity = source->FindEntityById(FirstChildId).GetEntityHandle();
        source->GetRegistry().emplace<Engine::GraphBindingComponent>(entity).graphFile = oldPath;

        archive::JsonArchive writer;
        std::string json;
        if (!source->WriteArchive(writer) || !writer.Encode(json) ||
            json.find("AssetPathReferences") == std::string::npos ||
            json.find("Engine.GraphBindingComponent") == std::string::npos ||
            json.find(graphId.ToString()) == std::string::npos)
            return Fail("Graph direct-path ID mapping was not written.");
        archive::JsonArchive preloadCheck;
        Engine::ResourceReferenceSet preloadedReferences;
        bool unused = false;
        if (!preloadCheck.Decode(json) ||
            !preloadCheck.ReadObject("Scene", unused, [&](archive::IArchive& object, bool&)
                {
                    return archive_resource::ReadResourceReferences(object, "ResourceReferences", preloadedReferences);
                }) || !preloadedReferences.empty())
            return Fail("Direct graph paths were incorrectly added to resource preload references.");

        resolver.HintId = replacementId;
        archive::JsonArchive reader;
        Scene* loadedRaw = nullptr;
        if (!reader.Decode(json) || !Engine::Scene::CreateFromArchive(reader, loadedRaw))
            return Fail("Scene with graph direct-path ID mapping did not load.");
        ScenePtr loaded(loadedRaw);
        const auto loadedEntity = loaded->FindEntityById(FirstChildId);
        if (!loadedEntity ||
            loaded->GetRegistry().get<Engine::GraphBindingComponent>(loadedEntity.GetEntityHandle()).graphFile != newPath)
            return Fail("Graph direct path did not resolve by ID after its hint became stale.");

        resolver.HintId = graphId;
        archive::BeveArchive beveWriter;
        std::string beve;
        if (!source->WriteArchive(beveWriter) || !beveWriter.Encode(beve))
            return Fail("BEVE graph direct-path ID mapping was not written.");
        resolver.HintId = replacementId;
        archive::BeveArchive beveReader;
        Scene* beveLoadedRaw = nullptr;
        if (!beveReader.Decode(beve) || !Engine::Scene::CreateFromArchive(beveReader, beveLoadedRaw))
            return Fail("BEVE scene with graph direct-path ID mapping did not load.");
        ScenePtr beveLoaded(beveLoadedRaw);
        const auto beveEntity = beveLoaded->FindEntityById(FirstChildId);
        if (!beveEntity ||
            beveLoaded->GetRegistry().get<Engine::GraphBindingComponent>(beveEntity.GetEntityHandle()).graphFile != newPath)
            return Fail("BEVE graph direct path did not resolve by ID after its hint became stale.");

        resolver.HintId = graphId;
        archive::JsonArchive prefabWriter;
        std::string prefabJson;
        const auto prefabRoot = source->FindEntityById(RootId);
        if (!prefabRoot || !source->WritePrefabArchive(prefabWriter, prefabRoot) ||
            !prefabWriter.Encode(prefabJson))
            return Fail("Prefab graph direct-path ID mapping was not written.");

        resolver.HintId = replacementId;
        archive::JsonArchive prefabReader;
        ScenePtr prefabTarget(Engine::Scene::Create());
        if (!prefabTarget)
            return Fail("Could not create the prefab graph-reference target.");
        Engine::Entity instantiatedRoot{};
        if (!prefabReader.Decode(prefabJson) ||
            !prefabTarget->InstantiatePrefabArchive(prefabReader, instantiatedRoot) || !instantiatedRoot)
            return Fail("Prefab with graph direct-path ID mapping did not instantiate.");
        bool remappedPrefabGraphPath = false;
        for (const auto [prefabEntity, binding] :
            prefabTarget->GetRegistry().view<const Engine::GraphBindingComponent>().each())
        {
            static_cast<void>(prefabEntity);
            remappedPrefabGraphPath = remappedPrefabGraphPath || binding.graphFile == newPath;
        }
        if (!remappedPrefabGraphPath)
            return Fail("Prefab graph direct path did not resolve by ID after its hint became stale.");

        for (const auto lookup : { Engine::AssetIdLookup::NotFound, Engine::AssetIdLookup::Ambiguous })
        {
            resolver.LookupResult = lookup;
            archive::JsonArchive unresolvedReader;
            Scene* unresolvedRaw = nullptr;
            if (!unresolvedReader.Decode(json))
                return Fail("Graph direct-path unresolved fixture was not valid JSON.");
            const auto unresolved = Engine::Scene::CreateFromArchive(unresolvedReader, unresolvedRaw);
            if (unresolved || unresolved.Code != archive::ArchiveErrorCode::InvalidValue || unresolvedRaw != nullptr)
                return Fail("Missing or ambiguous graph ID fell back to the stale path.");
        }

        Engine::SetAssetIdResolver(nullptr);
        archive::JsonArchive legacyReader;
        Scene* legacyRaw = nullptr;
        if (!legacyReader.Decode(json) || !Engine::Scene::CreateFromArchive(legacyReader, legacyRaw))
            return Fail("Graph direct-path mapping did not tolerate an unavailable resolver.");
        ScenePtr legacyScene(legacyRaw);
        const auto legacyEntity = legacyScene->FindEntityById(FirstChildId);
        if (!legacyEntity ||
            legacyScene->GetRegistry().get<Engine::GraphBindingComponent>(legacyEntity.GetEntityHandle()).graphFile != oldPath)
            return Fail("Unavailable resolver did not preserve the stored graph path.");
        Engine::SetAssetIdResolver(&resolver);

        return true;
    }

    bool CheckMaterialShaderGraphPathIdRemap()
    {
        Engine::AssetId graphId;
        Engine::AssetId replacementId;
        if (!Engine::AssetId::TryParse("123e4567-e89b-42d3-a456-426614174000", graphId) ||
            !Engine::AssetId::TryParse("987e6543-e89b-42d3-a456-426614174000", replacementId))
            return Fail("Material graph-path test IDs did not parse.");

        const std::wstring oldPath = L"Project://Graphs/Old.bamgraph.json";
        const std::wstring newPath = L"Project://Graphs/Renamed.bamgraph.json";
        DirectPathTestResolver resolver;
        resolver.HintPath = oldPath;
        resolver.HintId = graphId;
        resolver.TargetId = graphId;
        resolver.TargetUri = oldPath;
        struct ResolverScope
        {
            Engine::IAssetIdResolver* Previous = Engine::GetAssetIdResolver();
            explicit ResolverScope(Engine::IAssetIdResolver* value) { Engine::SetAssetIdResolver(value); }
            ~ResolverScope() { Engine::SetAssetIdResolver(Previous); }
        } resolverScope(&resolver);

        const auto releaseResource = [](Engine::Resource* resource)
        {
            if (resource)
            {
                resource->Free();
                delete resource;
            }
        };
        std::unique_ptr<Engine::Resource, decltype(releaseResource)> source(Engine::Material::CreateEmpty(),
            releaseResource);
        auto* sourceMaterial = static_cast<Engine::Material*>(source.get());
        sourceMaterial->SetShaderGraphPath(Engine::Unicode::WideToUtf8(oldPath));
        archive::JsonArchive writer;
        std::string json;
        if (!sourceMaterial->WriteArchive(writer) || !writer.Encode(json) ||
            json.find("AssetPathReferences") == std::string::npos ||
            json.find(graphId.ToString()) == std::string::npos)
            return Fail("Material shader-graph ID mapping was not written.");

        resolver.HintId = replacementId;
        resolver.TargetUri = newPath;
        std::unique_ptr<Engine::Resource, decltype(releaseResource)> loaded(Engine::Material::CreateEmpty(),
            releaseResource);
        archive::JsonArchive reader;
        if (!reader.Decode(json) || !loaded->ReadArchive(reader) ||
            static_cast<Engine::Material*>(loaded.get())->GetShaderGraphPath() !=
                Engine::Unicode::WideToUtf8(newPath))
            return Fail("Material shader-graph path did not resolve from its ID.");

        resolver.LookupResult = Engine::AssetIdLookup::NotReady;
        std::unique_ptr<Engine::Resource, decltype(releaseResource)> notReady(Engine::Material::CreateEmpty(),
            releaseResource);
        archive::JsonArchive notReadyReader;
        if (!notReadyReader.Decode(json) || !notReady->ReadArchive(notReadyReader) ||
            static_cast<Engine::Material*>(notReady.get())->GetShaderGraphPath() !=
                Engine::Unicode::WideToUtf8(oldPath))
            return Fail("Unavailable material ID index did not preserve the path hint.");

        std::string changedHintJson;
        const auto newPathUtf8 = Engine::Unicode::WideToUtf8(newPath);
        archive::JsonArchive changedHintArchive;
        if (!changedHintArchive.Decode(json) ||
            !changedHintArchive.Write("m_ShaderGraphPath", newPathUtf8) ||
            !changedHintArchive.Encode(changedHintJson))
            return Fail("Material path-hint fixture could not be updated.");
        std::unique_ptr<Engine::Resource, decltype(releaseResource)> notReadyChangedPath(
            Engine::Material::CreateEmpty(), releaseResource);
        archive::JsonArchive changedPathReader;
        if (!changedPathReader.Decode(changedHintJson) || !notReadyChangedPath->ReadArchive(changedPathReader) ||
            static_cast<Engine::Material*>(notReadyChangedPath.get())->GetShaderGraphPath() != newPathUtf8)
            return Fail("Not-ready material ID index did not preserve an updated path hint.");
        archive::JsonArchive changedPathWriter;
        std::string changedPathJson;
        if (!notReadyChangedPath->WriteArchive(changedPathWriter) || !changedPathWriter.Encode(changedPathJson) ||
            changedPathJson.find(newPathUtf8) == std::string::npos ||
            changedPathJson.find(graphId.ToString()) == std::string::npos)
            return Fail("Not-ready material ID index did not preserve the updated path identity.");

        std::unique_ptr<Engine::Resource, decltype(releaseResource)> editedPath(Engine::Material::CreateEmpty(),
            releaseResource);
        archive::JsonArchive editedPathReader;
        if (!editedPathReader.Decode(json) || !editedPath->ReadArchive(editedPathReader))
            return Fail("Material path-edit fixture could not be loaded.");
        static_cast<Engine::Material*>(editedPath.get())->SetShaderGraphPath(newPathUtf8);
        archive::JsonArchive editedPathWriter;
        if (editedPath->WriteArchive(editedPathWriter))
            return Fail("Material path edit silently kept the old ID while its index was unavailable.");

        std::unique_ptr<Engine::Resource, decltype(releaseResource)> rejected(Engine::Material::CreateEmpty(),
            releaseResource);
        auto* rejectedMaterial = static_cast<Engine::Material*>(rejected.get());
        rejectedMaterial->SetShaderGraphPath("Project://Graphs/Unchanged.bamgraph.json");
        for (const auto lookup : { Engine::AssetIdLookup::NotFound, Engine::AssetIdLookup::Ambiguous })
        {
            resolver.LookupResult = lookup;
            archive::JsonArchive unresolvedReader;
            if (!unresolvedReader.Decode(json) || rejected->ReadArchive(unresolvedReader) ||
                rejectedMaterial->GetShaderGraphPath() != "Project://Graphs/Unchanged.bamgraph.json")
                return Fail("Missing or ambiguous material graph ID was accepted or mutated the existing resource.");
        }

        resolver.LookupResult = Engine::AssetIdLookup::Found;
        const auto idOffset = json.find(graphId.ToString());
        auto malformedJson = json;
        malformedJson.replace(idOffset, graphId.ToString().size(), "not-an-id");
        archive::JsonArchive malformedReader;
        if (!malformedReader.Decode(malformedJson) || rejected->ReadArchive(malformedReader) ||
            rejectedMaterial->GetShaderGraphPath() != "Project://Graphs/Unchanged.bamgraph.json")
            return Fail("Malformed material graph ID was accepted or mutated the existing resource.");

        Engine::SetAssetIdResolver(nullptr);
        archive::JsonArchive legacyWriter;
        std::string legacyJson;
        if (!sourceMaterial->WriteArchive(legacyWriter) || !legacyWriter.Encode(legacyJson) ||
            legacyJson.find("AssetPathReferences") != std::string::npos)
            return Fail("Legacy material path-only archive unexpectedly wrote ID metadata.");
        Engine::SetAssetIdResolver(&resolver);

        std::unique_ptr<Engine::Resource, decltype(releaseResource)> legacy(Engine::Material::CreateEmpty(),
            releaseResource);
        archive::JsonArchive legacyReader;
        if (!legacyReader.Decode(legacyJson) || !legacy->ReadArchive(legacyReader) ||
            static_cast<Engine::Material*>(legacy.get())->GetShaderGraphPath() !=
                Engine::Unicode::WideToUtf8(oldPath))
            return Fail("Path-only legacy material did not retain its graph path.");
        return true;
    }

    bool CheckAnimatorControllerPathIdRemap()
    {
        Engine::AssetId controllerId;
        Engine::AssetId replacementId;
        if (!Engine::AssetId::TryParse("223e4567-e89b-42d3-a456-426614174000", controllerId) ||
            !Engine::AssetId::TryParse("887e6543-e89b-42d3-a456-426614174000", replacementId))
            return Fail("Animator direct-path test IDs did not parse.");

        const std::wstring oldPath = L"Project://Animations/Old.animator";
        const std::wstring newPath = L"Project://Animations/Renamed.animator";
        DirectPathTestResolver resolver;
        resolver.HintPath = oldPath;
        resolver.HintId = controllerId;
        resolver.TargetId = controllerId;
        resolver.TargetUri = newPath;
        struct ResolverScope
        {
            Engine::IAssetIdResolver* Previous = Engine::GetAssetIdResolver();
            explicit ResolverScope(Engine::IAssetIdResolver* resolver) { Engine::SetAssetIdResolver(resolver); }
            ~ResolverScope() { Engine::SetAssetIdResolver(Previous); }
        } resolverScope(&resolver);

        ScenePtr source = MakeScene();
        const auto entity = source->FindEntityById(FirstChildId).GetEntityHandle();
        source->GetRegistry().emplace<Engine::AnimatorComponent>(entity).controllerPath =
            "Project://Animations/Old.animator";

        archive::JsonArchive writer;
        std::string json;
        if (!source->WriteArchive(writer) || !writer.Encode(json) ||
            json.find("Engine.AnimatorComponent") == std::string::npos ||
            json.find("AssetPathReferences") == std::string::npos ||
            json.find(controllerId.ToString()) == std::string::npos)
            return Fail("Animator controller path ID mapping was not written.");

        resolver.HintId = replacementId;
        archive::JsonArchive reader;
        Scene* loadedRaw = nullptr;
        if (!reader.Decode(json) || !Engine::Scene::CreateFromArchive(reader, loadedRaw))
            return Fail("Scene with animator controller path ID mapping did not load.");
        ScenePtr loaded(loadedRaw);
        const auto loadedEntity = loaded->FindEntityById(FirstChildId);
        if (!loadedEntity ||
            loaded->GetRegistry().get<Engine::AnimatorComponent>(loadedEntity.GetEntityHandle()).controllerPath !=
                "Project://Animations/Renamed.animator")
            return Fail("Animator controller path did not resolve by ID after its hint became stale.");

        for (const auto lookup : { Engine::AssetIdLookup::NotFound, Engine::AssetIdLookup::Ambiguous })
        {
            resolver.LookupResult = lookup;
            archive::JsonArchive unresolvedReader;
            Scene* unresolvedRaw = nullptr;
            if (!unresolvedReader.Decode(json))
                return Fail("Animator unresolved fixture was not valid JSON.");
            const auto unresolved = Engine::Scene::CreateFromArchive(unresolvedReader, unresolvedRaw);
            if (unresolved || unresolved.Code != archive::ArchiveErrorCode::InvalidValue || unresolvedRaw != nullptr)
                return Fail("Missing or ambiguous animator ID fell back to the stale path.");
        }

        return true;
    }

    bool CheckActionTimelinePathIdRemap()
    {
        Engine::AssetId timelineId;
        Engine::AssetId replacementId;
        if (!Engine::AssetId::TryParse("323e4567-e89b-42d3-a456-426614174000", timelineId) ||
            !Engine::AssetId::TryParse("778e6543-e89b-42d3-a456-426614174000", replacementId))
            return Fail("Action timeline direct-path test IDs did not parse.");

        const std::wstring oldPath = L"Project://Timelines/Old.bamtimeline";
        const std::wstring newPath = L"Project://Timelines/Renamed.bamtimeline";
        DirectPathTestResolver resolver;
        resolver.HintPath = oldPath;
        resolver.HintId = timelineId;
        resolver.TargetId = timelineId;
        resolver.TargetUri = newPath;
        struct ResolverScope
        {
            Engine::IAssetIdResolver* Previous = Engine::GetAssetIdResolver();
            explicit ResolverScope(Engine::IAssetIdResolver* resolver) { Engine::SetAssetIdResolver(resolver); }
            ~ResolverScope() { Engine::SetAssetIdResolver(Previous); }
        } resolverScope(&resolver);

        ScenePtr source = MakeScene();
        const auto entity = source->FindEntityById(FirstChildId).GetEntityHandle();
        source->GetRegistry().emplace<Engine::ActionTimelineComponent>(entity).timelinePath =
            "Project://Timelines/Old.bamtimeline";

        archive::JsonArchive writer;
        std::string json;
        if (!source->WriteArchive(writer) || !writer.Encode(json) ||
            json.find("Engine.ActionTimelineComponent") == std::string::npos ||
            json.find("AssetPathReferences") == std::string::npos ||
            json.find(timelineId.ToString()) == std::string::npos)
            return Fail("Action timeline path ID mapping was not written.");

        resolver.HintId = replacementId;
        archive::JsonArchive reader;
        Scene* loadedRaw = nullptr;
        if (!reader.Decode(json) || !Engine::Scene::CreateFromArchive(reader, loadedRaw))
            return Fail("Scene with action timeline path ID mapping did not load.");
        ScenePtr loaded(loadedRaw);
        const auto loadedEntity = loaded->FindEntityById(FirstChildId);
        if (!loadedEntity ||
            loaded->GetRegistry().get<Engine::ActionTimelineComponent>(loadedEntity.GetEntityHandle()).timelinePath !=
                "Project://Timelines/Renamed.bamtimeline")
            return Fail("Action timeline path did not resolve by ID after its hint became stale.");

        resolver.HintId = timelineId;
        archive::BeveArchive beveWriter;
        std::string beve;
        if (!source->WriteArchive(beveWriter) || !beveWriter.Encode(beve))
            return Fail("BEVE action timeline path ID mapping was not written.");
        resolver.HintId = replacementId;
        archive::BeveArchive beveReader;
        Scene* beveLoadedRaw = nullptr;
        if (!beveReader.Decode(beve) || !Engine::Scene::CreateFromArchive(beveReader, beveLoadedRaw))
            return Fail("BEVE scene with action timeline path ID mapping did not load.");
        ScenePtr beveLoaded(beveLoadedRaw);
        const auto beveEntity = beveLoaded->FindEntityById(FirstChildId);
        if (!beveEntity ||
            beveLoaded->GetRegistry().get<Engine::ActionTimelineComponent>(beveEntity.GetEntityHandle()).timelinePath !=
                "Project://Timelines/Renamed.bamtimeline")
            return Fail("BEVE action timeline path did not resolve by ID after its hint became stale.");

        resolver.HintId = timelineId;
        archive::JsonArchive prefabWriter;
        std::string prefabJson;
        const auto prefabRoot = source->FindEntityById(RootId);
        if (!prefabRoot || !source->WritePrefabArchive(prefabWriter, prefabRoot) ||
            !prefabWriter.Encode(prefabJson))
            return Fail("Prefab action timeline path ID mapping was not written.");

        resolver.HintId = replacementId;
        archive::JsonArchive prefabReader;
        ScenePtr prefabTarget(Engine::Scene::Create());
        if (!prefabTarget)
            return Fail("Could not create the prefab action-timeline target.");
        Engine::Entity instantiatedRoot{};
        if (!prefabReader.Decode(prefabJson) ||
            !prefabTarget->InstantiatePrefabArchive(prefabReader, instantiatedRoot) || !instantiatedRoot)
            return Fail("Prefab with action timeline path ID mapping did not instantiate.");
        bool remappedTimelinePath = false;
        for (const auto [timelineEntity, timeline] :
            prefabTarget->GetRegistry().view<const Engine::ActionTimelineComponent>().each())
        {
            static_cast<void>(timelineEntity);
            remappedTimelinePath = remappedTimelinePath ||
                timeline.timelinePath == "Project://Timelines/Renamed.bamtimeline";
        }
        if (!remappedTimelinePath)
            return Fail("Prefab action timeline path did not resolve by ID after its hint became stale.");

        for (const auto lookup : { Engine::AssetIdLookup::NotFound, Engine::AssetIdLookup::Ambiguous })
        {
            resolver.LookupResult = lookup;
            archive::JsonArchive unresolvedReader;
            Scene* unresolvedRaw = nullptr;
            if (!unresolvedReader.Decode(json))
                return Fail("Action timeline unresolved fixture was not valid JSON.");
            const auto unresolved = Engine::Scene::CreateFromArchive(unresolvedReader, unresolvedRaw);
            if (unresolved || unresolved.Code != archive::ArchiveErrorCode::InvalidValue || unresolvedRaw != nullptr)
                return Fail("Missing or ambiguous action timeline ID fell back to the stale path.");
        }

        return true;
    }

    bool CheckPrefabInstancePathIdRemap()
    {
        Engine::AssetId prefabId;
        Engine::AssetId replacementId;
        if (!Engine::AssetId::TryParse("423e4567-e89b-42d3-a456-426614174000", prefabId) ||
            !Engine::AssetId::TryParse("667e6543-e89b-42d3-a456-426614174000", replacementId))
            return Fail("Prefab-instance direct-path test IDs did not parse.");

        const std::wstring oldPath = L"Project://Prefabs/Old.bamprefab";
        const std::wstring newPath = L"Project://Prefabs/Renamed.bamprefab";
        DirectPathTestResolver resolver;
        resolver.HintPath = oldPath;
        resolver.HintId = prefabId;
        resolver.TargetId = prefabId;
        resolver.TargetUri = newPath;
        struct ResolverScope
        {
            Engine::IAssetIdResolver* Previous = Engine::GetAssetIdResolver();
            explicit ResolverScope(Engine::IAssetIdResolver* resolver) { Engine::SetAssetIdResolver(resolver); }
            ~ResolverScope() { Engine::SetAssetIdResolver(Previous); }
        } resolverScope(&resolver);

        ScenePtr source = MakeScene();
        const auto sourceRoot = source->FindEntityById(RootId);
        const auto sourceChild = source->FindEntityById(FirstChildId);
        if (!sourceRoot || !sourceChild)
            return Fail("Prefab-instance fixture entities were not created.");
        auto& rootPrefabInstance = source->GetRegistry().emplace<Engine::PrefabInstanceComponent>(sourceRoot.GetEntityHandle());
        rootPrefabInstance.prefabAssetPath = oldPath;
        auto& nestedPrefabInstance = source->GetRegistry().emplace<Engine::PrefabInstanceComponent>(sourceChild.GetEntityHandle());
        nestedPrefabInstance.prefabAssetPath = oldPath;

        archive::JsonArchive writer;
        std::string json;
        if (!source->WriteArchive(writer) || !writer.Encode(json) ||
            json.find("Engine.PrefabInstanceComponent") == std::string::npos ||
            json.find("AssetPathReferences") == std::string::npos ||
            json.find(prefabId.ToString()) == std::string::npos)
            return Fail("Prefab-instance path ID mappings were not written to the scene.");

        resolver.HintId = replacementId;
        archive::JsonArchive reader;
        Scene* loadedRaw = nullptr;
        if (!reader.Decode(json) || !Engine::Scene::CreateFromArchive(reader, loadedRaw))
            return Fail("Scene with prefab-instance path ID mappings did not load.");
        ScenePtr loaded(loadedRaw);
        const auto loadedRoot = loaded->FindEntityById(RootId);
        const auto loadedChild = loaded->FindEntityById(FirstChildId);
        const auto* loadedRootPrefab = !loadedRoot ? nullptr :
            loaded->GetRegistry().try_get<Engine::PrefabInstanceComponent>(loadedRoot.GetEntityHandle());
        const auto* loadedChildPrefab = !loadedChild ? nullptr :
            loaded->GetRegistry().try_get<Engine::PrefabInstanceComponent>(loadedChild.GetEntityHandle());
        if (loadedRootPrefab == nullptr || loadedChildPrefab == nullptr ||
            loadedRootPrefab->prefabAssetPath != newPath || loadedChildPrefab->prefabAssetPath != newPath)
            return Fail("Scene prefab-instance paths did not resolve by ID after their hints became stale.");

        resolver.HintId = prefabId;
        archive::JsonArchive prefabWriter;
        std::string prefabJson;
        if (!source->WritePrefabArchive(prefabWriter, sourceRoot) || !prefabWriter.Encode(prefabJson))
            return Fail("Nested prefab-instance path ID mapping was not written.");

        resolver.HintId = replacementId;
        archive::JsonArchive prefabReader;
        ScenePtr prefabTarget(Engine::Scene::Create());
        if (!prefabTarget)
            return Fail("Could not create the nested-prefab target.");
        Engine::Entity instantiatedRoot{};
        if (!prefabReader.Decode(prefabJson) ||
            !prefabTarget->InstantiatePrefabArchive(prefabReader, instantiatedRoot) || !instantiatedRoot)
            return Fail("Prefab with a nested prefab-instance path mapping did not instantiate.");
        bool remappedNestedPath = false;
        std::size_t nestedInstanceCount = 0;
        for (const auto [prefabEntity, prefabInstance] :
            prefabTarget->GetRegistry().view<const Engine::PrefabInstanceComponent>().each())
        {
            static_cast<void>(prefabEntity);
            ++nestedInstanceCount;
            remappedNestedPath = remappedNestedPath || prefabInstance.prefabAssetPath == newPath;
        }
        if (nestedInstanceCount != 1 || !remappedNestedPath)
            return Fail("Prefab root metadata was serialized or its nested prefab path was not remapped.");

        for (const auto lookup : { Engine::AssetIdLookup::NotFound, Engine::AssetIdLookup::Ambiguous })
        {
            resolver.LookupResult = lookup;
            archive::JsonArchive unresolvedReader;
            Scene* unresolvedRaw = nullptr;
            if (!unresolvedReader.Decode(json))
                return Fail("Prefab-instance unresolved fixture was not valid JSON.");
            const auto unresolved = Engine::Scene::CreateFromArchive(unresolvedReader, unresolvedRaw);
            if (unresolved || unresolved.Code != archive::ArchiveErrorCode::InvalidValue || unresolvedRaw != nullptr)
                return Fail("Missing or ambiguous prefab ID fell back to the stale path.");
        }

        return true;
    }

    bool CheckActionTimelineAssetPathIdRemap()
    {
        const std::array<const char*, 6> idTexts = {
            "523e4567-e89b-42d3-a456-426614174000",
            "623e4567-e89b-42d3-a456-426614174000",
            "723e4567-e89b-42d3-a456-426614174000",
            "823e4567-e89b-42d3-a456-426614174000",
            "923e4567-e89b-42d3-a456-426614174000",
            "a23e4567-e89b-42d3-a456-426614174000"
        };
        std::array<Engine::AssetId, 6> ids;
        for (std::size_t index = 0; index < ids.size(); ++index)
            if (!Engine::AssetId::TryParse(idTexts[index], ids[index]))
                return Fail("Action timeline asset path test IDs did not parse.");

        const std::array<std::wstring, 5> oldPaths = {
            L"Project://Models/Old.bammodel.json",
            L"Project://Audio/Old.wav",
            L"Project://VFX/Old.bamvfx",
            L"Project://Particles/Old.bamparticle",
            L"Project://Effects/Old.bameffect"
        };
        const std::array<std::wstring, 5> currentUris = {
            L"Project://Models/Renamed.bammodel.json",
            L"Project://Audio/Renamed.wav",
            L"Project://VFX/Renamed.bamvfx",
            L"Project://Particles/Renamed.bamparticle",
            L"Project://Effects/Renamed.bameffect"
        };

        TimelineAssetPathTestResolver resolver;
        resolver.ReplacementId = ids.back();
        for (std::size_t index = 0; index < oldPaths.size(); ++index)
            resolver.Mappings.push_back({ oldPaths[index], ids[index], currentUris[index] });
        struct ResolverScope
        {
            Engine::IAssetIdResolver* Previous = Engine::GetAssetIdResolver();
            explicit ResolverScope(Engine::IAssetIdResolver* resolver) { Engine::SetAssetIdResolver(resolver); }
            ~ResolverScope() { Engine::SetAssetIdResolver(Previous); }
        } resolverScope(&resolver);

        Engine::ActionTimelineCreateDesc desc;
        desc.ModelPath = Engine::Unicode::WideToUtf8(oldPaths[0]);
        Engine::TimelineNotifyTrack track;
        Engine::AnimNotifyData notify;
        notify.SoundPath = Engine::Unicode::WideToUtf8(oldPaths[1]);
        notify.VFXPath = Engine::Unicode::WideToUtf8(oldPaths[2]);
        notify.ParticleEffectPath = Engine::Unicode::WideToUtf8(oldPaths[3]);
        notify.MeshParticleEffectPath = Engine::Unicode::WideToUtf8(oldPaths[4]);
        track.Notifies.push_back(notify);
        desc.NotifyTracks.push_back(track);

        const auto destroyTimeline = [](Engine::ActionTimelineAsset* asset)
        {
            if (asset)
            {
                asset->Free();
                delete static_cast<Engine::Resource*>(asset);
            }
        };
        std::unique_ptr<Engine::ActionTimelineAsset, decltype(destroyTimeline)> source(
            Engine::ActionTimelineAsset::Create(&desc), destroyTimeline);
        if (!source)
            return Fail("Could not create the action timeline path mapping fixture.");

        archive::JsonArchive writer;
        std::string json;
        if (!source->WriteArchive(writer) || !writer.Encode(json) ||
            json.find("m_ModelPath") == std::string::npos ||
            json.find("m_NotifyTracks[0].Notifies[0].SoundPath") == std::string::npos ||
            json.find("m_NotifyTracks[0].Notifies[0].VFXPath") == std::string::npos ||
            json.find("m_NotifyTracks[0].Notifies[0].ParticleEffectPath") == std::string::npos ||
            json.find("m_NotifyTracks[0].Notifies[0].MeshParticleEffectPath") == std::string::npos)
            return Fail("Action timeline asset path ID mappings were not written for every path field.");
        for (std::size_t index = 0; index < oldPaths.size(); ++index)
            if (json.find(ids[index].ToString()) == std::string::npos)
                return Fail("Action timeline asset path mapping omitted an asset ID.");

        resolver.StaleHints = true;
        std::unique_ptr<Engine::ActionTimelineAsset, decltype(destroyTimeline)> target(
            Engine::ActionTimelineAsset::CreateEmpty(), destroyTimeline);
        archive::JsonArchive reader;
        if (!reader.Decode(json) || !target->ReadArchive(reader))
            return Fail("Action timeline asset with stale path hints did not load by ID.");

        if (target->GetNotifyTracks().empty() || target->GetNotifyTracks().front().Notifies.empty())
            return Fail("Action timeline asset path fixture did not restore its notify track.");
        const auto& loadedNotify = target->GetNotifyTracks().front().Notifies.front();
        if (target->GetModelPath() != Engine::Unicode::WideToUtf8(currentUris[0]) ||
            loadedNotify.SoundPath != Engine::Unicode::WideToUtf8(currentUris[1]) ||
            loadedNotify.VFXPath != Engine::Unicode::WideToUtf8(currentUris[2]) ||
            loadedNotify.ParticleEffectPath != Engine::Unicode::WideToUtf8(currentUris[3]) ||
            loadedNotify.MeshParticleEffectPath != Engine::Unicode::WideToUtf8(currentUris[4]))
            return Fail("Action timeline asset internal paths did not resolve to their current URIs.");

        for (const auto lookup : { Engine::AssetIdLookup::NotFound, Engine::AssetIdLookup::Ambiguous })
        {
            resolver.LookupResult = lookup;
            archive::JsonArchive unresolvedReader;
            if (!unresolvedReader.Decode(json))
                return Fail("Action timeline unresolved fixture was not valid JSON.");
            const auto unresolved = target->ReadArchive(unresolvedReader);
            if (unresolved || unresolved.Code != archive::ArchiveErrorCode::InvalidValue ||
                target->GetModelPath() != Engine::Unicode::WideToUtf8(currentUris[0]) ||
                target->GetNotifyTracks().front().Notifies.front().MeshParticleEffectPath !=
                    Engine::Unicode::WideToUtf8(currentUris[4]))
                return Fail("Unresolved timeline asset ID either succeeded or changed the existing object.");
        }

        resolver.LookupResult = Engine::AssetIdLookup::NotReady;
        std::unique_ptr<Engine::ActionTimelineAsset, decltype(destroyTimeline)> fallback(
            Engine::ActionTimelineAsset::CreateEmpty(), destroyTimeline);
        archive::JsonArchive fallbackReader;
        if (!fallbackReader.Decode(json) || !fallback->ReadArchive(fallbackReader) ||
            fallback->GetModelPath() != Engine::Unicode::WideToUtf8(oldPaths[0]))
            return Fail("Timeline asset did not preserve its path hint while the resolver was not ready.");
        return true;
    }

    bool CheckNativeScriptAndTerrainPathIdRemap()
    {
        Engine::AssetId scriptId;
        Engine::AssetId terrainId;
        Engine::AssetId replacementId;
        if (!Engine::AssetId::TryParse("b23e4567-e89b-42d3-a456-426614174000", scriptId) ||
            !Engine::AssetId::TryParse("c23e4567-e89b-42d3-a456-426614174000", terrainId) ||
            !Engine::AssetId::TryParse("d23e4567-e89b-42d3-a456-426614174000", replacementId))
            return Fail("Native-script and terrain path test IDs did not parse.");

        const std::wstring oldScriptPath = L"Project://Scripts/Old.lua";
        const std::wstring oldTerrainPath = L"Project://Terrain/Old.bamterrain";
        const std::wstring currentScriptUri = L"Project://Scripts/Renamed.lua";
        const std::wstring currentTerrainUri = L"Project://Terrain/Renamed.bamterrain";
        TimelineAssetPathTestResolver resolver;
        resolver.ReplacementId = replacementId;
        resolver.Mappings = {
            { oldScriptPath, scriptId, currentScriptUri },
            { oldTerrainPath, terrainId, currentTerrainUri }
        };
        struct ResolverScope
        {
            Engine::IAssetIdResolver* Previous = Engine::GetAssetIdResolver();
            explicit ResolverScope(Engine::IAssetIdResolver* resolver) { Engine::SetAssetIdResolver(resolver); }
            ~ResolverScope() { Engine::SetAssetIdResolver(Previous); }
        } resolverScope(&resolver);

        ScenePtr source = MakeScene();
        const auto sourceEntity = source->FindEntityById(FirstChildId);
        if (!sourceEntity)
            return Fail("Native-script and terrain fixture entity was not created.");
        const auto handle = sourceEntity.GetEntityHandle();
        auto& script = source->GetRegistry().emplace<Engine::NativeScriptComponent>(handle);
        script.luaScriptFile = Engine::Unicode::WideToUtf8(oldScriptPath);
        source->GetRegistry().emplace<Engine::TerrainComponent>(handle).DataPath =
            Engine::Unicode::WideToUtf8(oldTerrainPath);

        const auto verifyPaths = [&](const Engine::Scene& loaded)
        {
            const auto entity = loaded.FindEntityById(FirstChildId);
            if (!entity) return false;
            const auto* loadedScript = loaded.GetRegistry().try_get<Engine::NativeScriptComponent>(entity.GetEntityHandle());
            const auto* loadedTerrain = loaded.GetRegistry().try_get<Engine::TerrainComponent>(entity.GetEntityHandle());
            return loadedScript != nullptr && loadedTerrain != nullptr &&
                loadedScript->luaScriptFile == Engine::Unicode::WideToUtf8(currentScriptUri) &&
                loadedTerrain->DataPath == Engine::Unicode::WideToUtf8(currentTerrainUri);
        };

        archive::JsonArchive jsonWriter;
        std::string json;
        if (!source->WriteArchive(jsonWriter) || !jsonWriter.Encode(json) ||
            json.find("luaScriptFile") == std::string::npos || json.find("DataPath") == std::string::npos ||
            json.find(scriptId.ToString()) == std::string::npos || json.find(terrainId.ToString()) == std::string::npos)
            return Fail("Native-script and terrain path ID mappings were not written.");

        resolver.StaleHints = true;
        archive::JsonArchive jsonReader;
        Scene* jsonLoadedRaw = nullptr;
        if (!jsonReader.Decode(json) || !Engine::Scene::CreateFromArchive(jsonReader, jsonLoadedRaw))
            return Fail("Scene with native-script and terrain path IDs did not load.");
        ScenePtr jsonLoaded(jsonLoadedRaw);
        if (!verifyPaths(*jsonLoaded))
            return Fail("Native-script or terrain path did not resolve from its stale hint.");

        resolver.StaleHints = false;
        archive::BeveArchive beveWriter;
        std::string beve;
        if (!source->WriteArchive(beveWriter) || !beveWriter.Encode(beve))
            return Fail("BEVE native-script and terrain path mappings were not written.");
        resolver.StaleHints = true;
        archive::BeveArchive beveReader;
        Scene* beveLoadedRaw = nullptr;
        if (!beveReader.Decode(beve) || !Engine::Scene::CreateFromArchive(beveReader, beveLoadedRaw))
            return Fail("BEVE scene with native-script and terrain path IDs did not load.");
        ScenePtr beveLoaded(beveLoadedRaw);
        if (!verifyPaths(*beveLoaded))
            return Fail("BEVE native-script or terrain path did not resolve from its stale hint.");

        resolver.StaleHints = false;
        archive::JsonArchive prefabWriter;
        std::string prefabJson;
        const auto prefabRoot = source->FindEntityById(RootId);
        if (!prefabRoot || !source->WritePrefabArchive(prefabWriter, prefabRoot) ||
            !prefabWriter.Encode(prefabJson) ||
            prefabJson.find(scriptId.ToString()) == std::string::npos ||
            prefabJson.find(terrainId.ToString()) == std::string::npos)
            return Fail("Prefab native-script and terrain path mappings were not written.");

        resolver.StaleHints = true;
        archive::JsonArchive prefabReader;
        ScenePtr prefabTarget(Engine::Scene::Create());
        if (!prefabTarget)
            return Fail("Could not create the native-script and terrain prefab target.");
        Engine::Entity instantiatedRoot{};
        if (!prefabReader.Decode(prefabJson) ||
            !prefabTarget->InstantiatePrefabArchive(prefabReader, instantiatedRoot) || !instantiatedRoot)
            return Fail("Prefab with native-script and terrain path IDs did not instantiate.");
        bool remappedScriptPath = false;
        for (const auto [entity, loadedScript] :
            prefabTarget->GetRegistry().view<const Engine::NativeScriptComponent>().each())
        {
            static_cast<void>(entity);
            remappedScriptPath = remappedScriptPath ||
                loadedScript.luaScriptFile == Engine::Unicode::WideToUtf8(currentScriptUri);
        }
        bool remappedTerrainPath = false;
        for (const auto [entity, loadedTerrain] :
            prefabTarget->GetRegistry().view<const Engine::TerrainComponent>().each())
        {
            static_cast<void>(entity);
            remappedTerrainPath = remappedTerrainPath ||
                loadedTerrain.DataPath == Engine::Unicode::WideToUtf8(currentTerrainUri);
        }
        if (!remappedScriptPath || !remappedTerrainPath)
            return Fail("Prefab native-script or terrain path did not resolve from its stale hint.");
        return true;
    }

    bool CheckResourceReferenceReading()
    {
        archive::JsonArchive reader;
        Engine::ResourceReferenceSet references;

        const char* valid =
            R"({"ResourceReferences":[{"AssetKey":"CubeMesh"},)"
            R"({"AssetPath":"Models/Test.bammesh.json"}]})";

        const Engine::ResourceReferenceSet expected = {
            { L"CubeMesh", L"" },
            { L"", L"Models/Test.bammesh.json" }
        };

        if (!reader.Decode(valid) ||
            !archive_resource::ReadResourceReferences(reader, "ResourceReferences", references) ||
            references != expected)
        {
            return Fail("Valid resource reference reading failed.");
        }

        for (const char* json : { "{}", R"({"ResourceReferences":[]})" })
        {
            references = expected;

            if (!reader.Decode(json) ||
                !archive_resource::ReadResourceReferences(reader, "ResourceReferences", references) ||
                !references.empty())
            {
                return Fail("Missing or empty resource references did not use an empty default.");
            }
        }

        const std::vector<std::string> invalidDocuments = {
            R"({"ResourceReferences":{}})",
            R"({"ResourceReferences":[{"AssetKey":7}]})",
            R"({"ResourceReferences":[{}]})",
            R"({"ResourceReferences":[{"AssetKey":"CubeMesh"},)"
            R"({"AssetKey":"CubeMesh","AssetPath":""}]})"
        };

        const Engine::ResourceReferenceSet preserved = { { L"Keep", L"keep.json" } };

        for (const auto& json : invalidDocuments)
        {
            if (!reader.Decode(json))
                return Fail("Invalid-reference fixture was not valid JSON.");

            references = preserved;
            const auto result = archive_resource::ReadResourceReferences(reader, "ResourceReferences", references);

            if (result || result.Code != archive::ArchiveErrorCode::InvalidValue || references != preserved)
                return Fail("Invalid resource references were accepted or changed the previous output.");
        }

        return CheckResourceReferenceIds();
    }

    bool CheckRejectedResourceReferenceDocuments()
    {
        for (const std::string root : { "Scene", "Prefab" })
        {
            const std::string json = "{\"" + root + "\":" +
                R"({"Version":1,"Name":"References","Active":true,"RootId":1,)"
                R"("Entities":[{"Id":1,"Components":[]}],)"
                R"("ResourceReferences":[{"AssetKey":"","AssetPath":""}]}})";

            archive::JsonArchive reader;
            if (!reader.Decode(json))
                return Fail("Invalid-reference document fixture could not be decoded.");

            archive::ArchiveResult result;

            if (root == "Scene")
            {
                Engine::Scene* loaded = nullptr;
                result = Engine::Scene::CreateFromArchive(reader, loaded);
                ScenePtr owned(loaded);

                if (loaded)
                    return Fail("Invalid reference metadata unexpectedly created a scene.");
            }
            else
            {
                ScenePtr target(Engine::Scene::Create());
                if (!target)
                    return Fail("Could not create the prefab validation target.");

                Engine::Entity loaded{};
                result = target->InstantiatePrefabArchive(reader, loaded);

                if (loaded)
                    return Fail("Invalid reference metadata unexpectedly instantiated a prefab.");
            }

            if (result || result.Code != archive::ArchiveErrorCode::InvalidValue ||
                !result.Field.starts_with("ResourceReferences"))
            {
                return Fail("Document loading did not reject invalid resource reference metadata.");
            }
        }

        return true;
    }

    bool CheckResourcesAndHandlesRoundTrip()
    {
        auto& rm = Engine::ResourceManager::Get();

        Engine::VertexPosition positions[3] = {
            { { 0.0f, 0.0f, 0.0f } }, { { 1.0f, 0.0f, 0.0f } }, { { 0.0f, 1.0f, 0.0f } }
        };
        uint32 indices[3] = { 0, 1, 2 };
        MeshCreateDesc meshDesc{};
        meshDesc.Key = L"test-mesh.bammesh.json";
        meshDesc.Path = L"test-mesh.bammesh.json";
        meshDesc.Streams[(uint32)Engine::EMeshStream::Position] = { positions, 3, sizeof(Engine::VertexPosition) };
        meshDesc.IndexData = indices;
        meshDesc.IndexCount = 3;
        meshDesc.IndexStride = sizeof(uint32);
        meshDesc.BoundingBoxMin = { -1.0f, -2.0f, -3.0f };
        meshDesc.BoundingBoxMax = { 4.0f, 5.0f, 6.0f };
        auto meshHandle = rm.AddResource<Engine::Mesh>(meshDesc.Key, Engine::Mesh::Create(&meshDesc));
        if (!meshHandle.IsValid() || Engine::IsFailure(rm.SaveToJsonFile(meshHandle.Get(), L"test-mesh.bammesh.json")))
            return Fail("Mesh creation or JSON archive save failed.");

        ShaderDesc vsDesc{};
        vsDesc.Key = L"test-vs.bamshader.json";
        vsDesc.Path = L"test-vs.bamshader.json";
        vsDesc.shaderType = EShaderType::Vertex;
        vsDesc.entryPoint = "VSMain";
        vsDesc.spirvPath = L"Shaders/TestVS.spv";
        vsDesc.numUniformBuffers = 2;
        auto vsHandle = rm.AddResource<Engine::Shader>(vsDesc.Key, Engine::Shader::Create(&vsDesc));
        if (!vsHandle.IsValid() || Engine::IsFailure(rm.SaveToJsonFile(vsHandle.Get(), L"test-vs.bamshader.json")))
            return Fail("Shader creation or JSON archive save failed.");

        Engine::MaterialDesc matDesc{};
        matDesc.Key = L"test-mat.bammat.json";
        matDesc.Path = L"test-mat.bammat.json";
        matDesc.VertexShaderHandle = vsHandle;
        matDesc.CullMode = Engine::ECullMode::None;
        auto matHandle = rm.AddResource<Engine::Material>(matDesc.Key, Engine::Material::Create(&matDesc));
        if (!matHandle.IsValid()) return Fail("Material creation failed.");
        matHandle->SetFloat("Roughness", 0.75f);
        Engine::MaterialBufferLayout layout;
        layout.Entries.push_back({ "GraphIntensity", Engine::EMaterialParameterType::Float, 48, 4 });
        layout.TotalBufferSize = 64;
        matHandle->SetBufferLayout(layout);
        matHandle->SetFloat("GraphIntensity", 0.5f);
        if (rm.SaveToJsonFile(matHandle.Get(), L"test-mat.bammat.json") != Engine::EResult::Success)
            return Fail("Material JSON archive save failed.");

        MaterialInstanceDesc miDesc{};
        miDesc.Key = L"test-mi.bammatinst.json";
        miDesc.Path = L"test-mi.bammatinst.json";
        miDesc.BaseMaterialHandle = matHandle;
        auto miHandle = rm.AddResource<Engine::MaterialInstance>(miDesc.Key, Engine::MaterialInstance::Create(&miDesc));
        if (!miHandle.IsValid()) return Fail("MaterialInstance creation failed.");
        miHandle->SetFloat("Roughness", 0.25f);
        miHandle->SetFloat("GraphIntensity", 0.25f);
        if (Engine::IsFailure(rm.SaveToJsonFile(miHandle.Get(), L"test-mi.bammatinst.json")))
            return Fail("MaterialInstance JSON archive save failed.");

        // Masked 알파 기준값: 블렌드 모드와 기준값의 인스턴스 상속·오버라이드
        {
            const auto encodedCutoff = [](const Engine::MaterialInterface& material)
            {
                Engine::MaterialConstants constants;
                material.BuildMaterialConstants(constants);
                return constants.materialFlags >> Engine::MATERIAL_ALPHA_CUTOFF_SHIFT;
            };

            Engine::MaterialDesc maskedDesc{};
            maskedDesc.Key = L"test-masked-mat.bammat.json";
            maskedDesc.Path = L"test-masked-mat.bammat.json";
            auto maskedHandle = rm.AddResource<Engine::Material>(maskedDesc.Key, Engine::Material::Create(&maskedDesc));
            MaterialInstanceDesc maskedInstanceDesc{};
            maskedInstanceDesc.Key = L"test-masked-mi.bammatinst.json";
            maskedInstanceDesc.Path = L"test-masked-mi.bammatinst.json";
            maskedInstanceDesc.BaseMaterialHandle = maskedHandle;
            auto maskedInstance = rm.AddResource<Engine::MaterialInstance>(maskedInstanceDesc.Key, Engine::MaterialInstance::Create(&maskedInstanceDesc));
            if (!maskedHandle.IsValid() || !maskedInstance.IsValid()) return Fail("Masked material creation failed.");

            if (encodedCutoff(*maskedHandle.Get()) != 0u || encodedCutoff(*maskedInstance.Get()) != 0u)
                return Fail("Opaque materials must not encode an alpha cutoff.");
            maskedHandle->SetBlendMode(Engine::EBlendMode::Masked);
            if (encodedCutoff(*maskedHandle.Get()) != 128u || encodedCutoff(*maskedInstance.Get()) != 128u)
                return Fail("Masked materials must default to a 0.5 alpha cutoff.");
            maskedHandle->SetAlphaCutoff(0.2f);
            if (encodedCutoff(*maskedHandle.Get()) != 51u || encodedCutoff(*maskedInstance.Get()) != 51u)
                return Fail("Instances must inherit the base alpha cutoff.");
            maskedInstance->SetAlphaCutoff(0.8f);
            if (encodedCutoff(*maskedHandle.Get()) != 51u || encodedCutoff(*maskedInstance.Get()) != 204u)
                return Fail("Instances must override the base alpha cutoff.");
            maskedInstance->SetBlendMode(Engine::EBlendMode::Opaque);
            if (encodedCutoff(*maskedInstance.Get()) != 0u)
                return Fail("An opaque instance override must clear the inherited alpha cutoff.");
            if (Engine::PackMaterialAlphaCutoff(0xFFFFFFFFu, false, 0.5f) != 0x00FFFFFFu ||
                Engine::PackMaterialAlphaCutoff(1u, true, 0.0f) != 0x01000001u ||
                Engine::PackMaterialAlphaCutoff(1u, true, 2.0f) != 0xFF000001u)
                return Fail("Alpha cutoff packing must preserve the feature flags and clamp its range.");
        }

        SkeletonCreateDesc skelDesc{};
        skelDesc.Key = L"test-skel.bamskel.json";
        skelDesc.Path = L"test-skel.bamskel.json";
        Bone rootBone{};
        rootBone.Name = L"RootBone";
        rootBone.ParentIndex = -1;
        skelDesc.Bones.push_back(rootBone);
        auto skelHandle = rm.AddResource<Engine::Skeleton>(skelDesc.Key, Engine::Skeleton::Create(&skelDesc));
        if (!skelHandle.IsValid() || Engine::IsFailure(rm.SaveToJsonFile(skelHandle.Get(), L"test-skel.bamskel.json")))
            return Fail("Skeleton creation or JSON archive save failed.");

        AnimationCreateDesc animDesc{};
        animDesc.Key = L"test-anim.bamanim.json";
        animDesc.Path = L"test-anim.bamanim.json";
        animDesc.Duration = 2.5f;
        animDesc.TicksPerSecond = 30.0f;
        AnimationTrack track{};
        track.TargetBoneName = L"RootBone";
        track.PositionKeyframes.push_back({ 0.5, { 1.0f, 2.0f, 3.0f } });
        animDesc.Tracks.push_back(track);
        auto animHandle = rm.AddResource<Engine::Animation>(animDesc.Key, Engine::Animation::Create(&animDesc));
        if (!animHandle.IsValid() || Engine::IsFailure(rm.SaveToJsonFile(animHandle.Get(), L"test-anim.bamanim.json")))
            return Fail("Animation creation or JSON archive save failed.");

        ModelCreateDesc modelDesc{};
        modelDesc.Key = L"test-model.bammodel.json";
        modelDesc.Path = L"test-model.bammodel.json";
        modelDesc.Meshes = { meshHandle };
        modelDesc.Materials = { matHandle };
        modelDesc.Skeleton = skelHandle;
        modelDesc.Animations = { animHandle };
        Engine::ModelNode node;
        node.Name = L"Body";
        node.SourceNodeKey = L"4:Body";
        node.MeshIndices = { 0 };
        node.MeshAttachmentKeys = { L"BodyMesh" };
        modelDesc.Nodes.push_back(std::move(node));
        modelDesc.MeshMaterialIndices = { 0 };
        auto modelHandle = rm.AddResource<Engine::Model>(modelDesc.Key, Engine::Model::Create(&modelDesc));
        if (!modelHandle.IsValid() || Engine::IsFailure(rm.SaveToJsonFile(modelHandle.Get(), L"test-model.bammodel.json")))
            return Fail("Model creation or JSON archive save failed.");

        ScenePtr scene(Engine::Scene::Create());
        const auto entity = AddSpatialEntity(*scene, 100, L"MeshActor", { 3.0f, 4.0f, 5.0f });
        auto& world = scene->GetRegistry();
        auto& staticRenderer = world.emplace<Engine::StaticMeshRendererComponent>(entity);
        staticRenderer.meshHandle = meshHandle;
        staticRenderer.materialHandle = Engine::ResourceHandle<Engine::MaterialInterface>(miHandle);

        auto& skinnedRenderer = world.emplace<Engine::SkinnedMeshRendererComponent>(entity);
        skinnedRenderer.meshHandle = meshHandle;
        skinnedRenderer.materialHandle = Engine::ResourceHandle<Engine::MaterialInterface>(matHandle);
        skinnedRenderer.skeletonHandle = skelHandle;

        auto& collider = world.emplace<Engine::ColliderComponent>(entity);
        Engine::MeshShape meshShape{};
        meshShape.MeshHandle = meshHandle;
        if (!collider.SetShape(meshShape)) return Fail("Failed to set ColliderComponent MeshShape.");

        Engine::Circle2DShape circle{};
        circle.Radius = 2.75f;
        if (!world.emplace<Engine::Collider2DComponent>(entity).SetShape(circle))
            return Fail("Failed to set Collider2DComponent Circle2DShape.");

        Engine::ResourceReferenceSet sceneReferences;
        archive::JsonArchive sceneWriter;
        sceneWriter.SetWriteContext(&sceneReferences);

        if (!scene->WriteArchive(sceneWriter) || !sceneWriter.SaveToFile(L"resource-scene.json"))
            return Fail("Scene with ResourceHandle components failed to save.");

        const Engine::ResourceReferenceSet expectedReferences = {
            { meshHandle->GetKey(), meshHandle->GetPath() },
            { miHandle->GetKey(), miHandle->GetPath() },
            { matHandle->GetKey(), matHandle->GetPath() },
            { skelHandle->GetKey(), skelHandle->GetPath() }
        };

        if (sceneReferences != expectedReferences)
            return Fail("Scene resource references were missing or duplicated.");

        Engine::ResourceReferenceSet prefabReferences;
        archive::JsonArchive prefabWriter;
        prefabWriter.SetWriteContext(&prefabReferences);

        auto prefabRoot = scene->FindEntityById(100);

        if (!prefabRoot || !scene->WritePrefabArchive(prefabWriter, prefabRoot) ||
            prefabReferences != expectedReferences)
        {
            return Fail("Prefab resource references did not match the serialized subtree.");
        }

        if (!CheckStoredResourceReferences(sceneWriter, "Scene", expectedReferences) ||
            !CheckStoredResourceReferences(prefabWriter, "Prefab", expectedReferences))
        {
            return false;
        }

        {
            const auto projectAssets = Engine::PlatformPath::GetProjectAssetRoot();
            const auto testAssets = std::filesystem::current_path() / "portable-assets";
            Engine::PlatformPath::SetProjectAssetRoot(testAssets);
            const auto originalPath = meshHandle->GetPath();
            meshHandle->SetPath((testAssets / "Models" / "portable.bammesh").wstring());
            Engine::ResourceReferenceSet references;
            archive::JsonArchive writer;
            writer.SetWriteContext(&references);
            const auto written = archive_resource::WriteHandle(writer, "Mesh", meshHandle);
            meshHandle->SetPath(originalPath);
            Engine::PlatformPath::SetProjectAssetRoot(projectAssets);

            const Engine::ResourceReferenceSet expected = {
                { meshHandle->GetKey(), L"Project://Models/portable.bammesh" }
            };
            std::string json;
            if (!written || references != expected || !writer.Encode(json) ||
                json.find("Project://Models/portable.bammesh") == std::string::npos)
            {
                return Fail("Mounted absolute resource path was not serialized as a portable reference.");
            }
        }

        archive::BeveArchive binaryWriter;

        if (!scene->WriteArchive(binaryWriter) || !scene->WritePrefabArchive(binaryWriter, prefabRoot))
            return Fail("BEVE resource reference writing failed.");

        std::string binary;
        archive::BeveArchive binaryReader;

        if (!binaryWriter.Encode(binary) || !binaryReader.Decode(binary) ||
            !CheckStoredResourceReferences(binaryReader, "Scene", expectedReferences) ||
            !CheckStoredResourceReferences(binaryReader, "Prefab", expectedReferences))
        {
            return Fail("BEVE resource reference round-trip failed.");
        }

        {
            Engine::ResourceReferenceSet accumulated = expectedReferences;
            accumulated.insert({ L"OutsideThisScene", L"" });

            archive::JsonArchive writer;
            writer.SetWriteContext(&accumulated);

            if (!scene->WriteArchive(writer) ||
                !CheckStoredResourceReferences(writer, "Scene", expectedReferences) ||
                writer.GetWriteContext<Engine::ResourceReferenceSet>() != &accumulated ||
                accumulated.size() != expectedReferences.size() + 1)
            {
                return Fail("Document writing replaced or leaked the caller's resource reference context.");
            }
        }

        {
            Engine::ResourceReferenceSet captured;
            const Engine::ResourceReferenceSet meshOnly = {
                { meshHandle->GetKey(), meshHandle->GetPath() }
            };

            archive::BeveArchive writer;
            writer.SetWriteContext(&captured);

            const std::map<int, Engine::ResourceHandle<Engine::Mesh>> meshes{ { 0, meshHandle } };

            const auto mapResult = writer.WriteObjectMap("Map", meshes,
                [](archive::IArchive& object, const Engine::ResourceHandle<Engine::Mesh>& mesh)
                {
                    return archive_resource::WriteHandle(object, "Ref", mesh);
                });

            if (!mapResult || captured != meshOnly)
                return Fail("Object-map writing did not propagate the write context.");

            captured.clear();

            const auto objectArrayResult = writer.WriteObjectArray("Objects", 1,
                [&](archive::IArchive& object, std::size_t)
                {
                    return archive_resource::WriteHandle(object, "Ref", meshHandle);
                });

            if (!objectArrayResult || captured != meshOnly)
                return Fail("Object-array writing did not propagate the write context.");

            captured.clear();

            const auto arrayResult = writer.WriteArrayElements("Array", 1,
                [&](archive::IArchive& object, std::string_view key, std::size_t)
                {
                    return archive_resource::WriteHandle(object, key, meshHandle);
                });

            if (!arrayResult || captured != meshOnly)
                return Fail("Array-element writing did not propagate the write context.");
        }

        // Clear all resources from ResourceManager and reload the scene from scratch so ReadHandle resolves from disk.
        meshHandle.Reset();
        vsHandle.Reset();
        matHandle.Reset();
        miHandle.Reset();
        skelHandle.Reset();
        animHandle.Reset();
        modelHandle.Reset();
        staticRenderer = {};
        skinnedRenderer = {};
        collider = {};
        rm.ClearResources();

        {
            const std::wstring meshKey = L"test-mesh.bammesh.json";
            const std::wstring missingKey = L"000-preload-missing.bammesh.json";

            const Engine::ResourceReferenceSet references = {
                { missingKey, missingKey },
                { meshKey, meshKey }
            };
            const Engine::ResourceReferenceSet expectedUnresolved = { { missingKey, missingKey } };

            if (rm.IsValid(rm.FindHandleByKey(meshKey)))
                return Fail("Resource preload fixture was not cold.");

            const auto unresolved = archive_resource::PreloadResourceReferences(references);
            auto prepared = rm.FindHandleByKey(meshKey);
            const auto* preparedMesh = dynamic_cast<const Engine::Mesh*>(rm.GetResource(prepared));

            if (unresolved != expectedUnresolved || !preparedMesh || preparedMesh->GetVertexCount() != 3)
                return Fail("Preloading did not continue after an unresolved reference.");

            if (!archive_resource::PreloadResourceReferences({ { meshKey, meshKey } }).empty() ||
                rm.FindHandleByKey(meshKey) != prepared)
            {
                return Fail("Preloading did not reuse the registered resource.");
            }

            if (Engine::IsFailure(rm.DestroyResource(prepared)))
                return Fail("Failed to clean up the direct preload check.");

            const std::string referenceJson =
                R"("ResourceReferences":[{"AssetKey":"000-preload-missing.bammesh.json"},)"
                R"({"AssetKey":"test-mesh.bammesh.json"}])";

            for (const std::string root : { "Scene", "Prefab" })
            {
                const std::string json = "{\"" + root + "\":" +
                    R"({"Version":1,"Name":"Preload","Active":true,"RootId":1,)" + referenceJson +
                    R"(,"Entities":[{"Id":1,"Components":[)" + TransformJson + R"(]}]}})";

                archive::JsonArchive reader;
                if (!reader.Decode(json))
                    return Fail("Resource preload document fixture could not be decoded.");

                ScenePtr document;

                if (root == "Scene")
                {
                    Engine::Scene* loaded = nullptr;
                    const auto result = Engine::Scene::CreateFromArchive(reader, loaded);
                    document.reset(loaded);

                    if (!result || !document)
                        return Fail("An unused unresolved preload reference rejected the scene.");
                }
                else
                {
                    document.reset(Engine::Scene::Create());
                    if (!document)
                        return Fail("Could not create the prefab preload target.");

                    Engine::Entity loaded{};
                    if (!document->InstantiatePrefabArchive(reader, loaded) || !loaded)
                        return Fail("An unused unresolved preload reference rejected the prefab.");
                }

                prepared = rm.FindHandleByKey(meshKey);
                if (!rm.IsValid(prepared))
                    return Fail("Document loading did not preload its resource reference list.");

                if (Engine::IsFailure(rm.DestroyResource(prepared)))
                    return Fail("Failed to clean up the document preload check.");
            }

            const std::string requiredJson =
                R"({"Scene":{"Version":1,"Name":"Required","Active":true,)"
                R"("ResourceReferences":[{"AssetKey":"000-preload-missing.bammesh.json"}],)"
                R"("Entities":[{"Id":1,"Components":[)"
                R"({"Type":"Engine::StaticMeshRendererComponent","Data":{)"
                R"("meshHandle":{"Null":false,"AssetKey":"000-preload-missing.bammesh.json","AssetPath":""},)"
                R"("materialHandle":{"Null":true},"castShadow":true}}]}]}})";

            archive::JsonArchive requiredReader;
            if (!requiredReader.Decode(requiredJson))
                return Fail("Required-resource fixture could not be decoded.");

            Engine::Scene* rejected = nullptr;
            const auto result = Engine::Scene::CreateFromArchive(requiredReader, rejected);
            ScenePtr unexpected(rejected);

            if (result || rejected || !result.Field.starts_with("Entities"))
                return Fail("An unresolved component reference did not reject the scene.");
        }

        Engine::Handle loadedKeyOnlyMesh;

        {
            archive::JsonArchive reader;
            const char* json = R"({"Ref":{"Null":false,"AssetKey":"test-mesh.bammesh.json","AssetPath":""}})";

            if (!reader.Decode(json))
                return Fail("Failed to decode the key-only resource reference.");

            Engine::ResourceHandle<Engine::Mesh> restoredMesh;

            if (!archive_resource::ReadHandle(reader, "Ref", restoredMesh) || !restoredMesh.IsValid() ||
                restoredMesh->GetVertexCount() != 3 || restoredMesh->GetIndexCount() != 3)
            {
                return Fail("Failed to load an uncached resource using its exact AssetKey path.");
            }

            loadedKeyOnlyMesh = restoredMesh.GetRawHandle();
        }

        if (Engine::IsFailure(rm.DestroyResource(loadedKeyOnlyMesh)))
            return Fail("Failed to clean up the key-only resource check.");

        Engine::Handle basenameMeshHandle;
        Engine::Handle pathMeshHandle;

        {
            MeshCreateDesc basenameDesc = meshDesc;
            basenameDesc.Key = L"test-mesh";
            basenameDesc.Path = L"test-mesh";

            auto basenameMesh = rm.AddResource<Engine::Mesh>(basenameDesc.Key, Engine::Mesh::Create(&basenameDesc));
            if (!basenameMesh.IsValid())
                return Fail("Failed to create the basename collision fixture.");

            archive::JsonArchive reader;
            const char* json =
                R"({"Ref":{"Null":false,"AssetKey":"Models/test-mesh.bammesh","AssetPath":"test-mesh.bammesh.json"}})";

            if (!reader.Decode(json))
                return Fail("Failed to decode the path-qualified resource reference.");

            Engine::ResourceHandle<Engine::Mesh> restoredMesh;

            if (!archive_resource::ReadHandle(reader, "Ref", restoredMesh) || !restoredMesh.IsValid() ||
                restoredMesh.GetRawHandle() == basenameMesh.GetRawHandle() ||
                restoredMesh->GetVertexCount() != 3 || restoredMesh->GetIndexCount() != 3)
            {
                return Fail("A path-qualified resource reference resolved to an unrelated basename resource.");
            }

            basenameMeshHandle = basenameMesh.GetRawHandle();
            pathMeshHandle = restoredMesh.GetRawHandle();
        }

        if (Engine::IsFailure(rm.DestroyResource(pathMeshHandle)) ||
            Engine::IsFailure(rm.DestroyResource(basenameMeshHandle)))
        {
            return Fail("Failed to clean up the basename collision check.");
        }

        ModelCreateDesc reloadedModelDesc{};
        reloadedModelDesc.Key = L"test-model.bammodel.json";
        reloadedModelDesc.Path = L"test-model.bammodel.json";
        auto reloadedModel = rm.LoadResource<Engine::Model>(&reloadedModelDesc);
        const auto reloadedMeshes = reloadedModel.IsValid() ? reloadedModel->GetMeshes() : std::vector<ResourceHandle<Engine::Mesh>>{};
        const auto reloadedMaterials = reloadedModel.IsValid() ? reloadedModel->GetMaterials() : std::vector<ResourceHandle<Engine::MaterialInterface>>{};
        const auto reloadedAnimations = reloadedModel.IsValid() ? reloadedModel->GetAnimations() : std::vector<ResourceHandle<Engine::Animation>>{};
        const auto reloadedSkeleton = reloadedModel.IsValid() ? reloadedModel->GetSkeleton() : ResourceHandle<Engine::Skeleton>{};
        float reloadedRoughness = 0.0f;
        if (!reloadedModel.IsValid() || reloadedMeshes.size() != 1 ||
            reloadedMaterials.size() != 1 || reloadedAnimations.size() != 1 ||
            !reloadedSkeleton.IsValid() || reloadedSkeleton->GetBoneIndex(L"RootBone") != 0 ||
            !reloadedMeshes[0].IsValid() || reloadedMeshes[0]->GetVertexCount() != 3 ||
            reloadedMeshes[0]->GetIndexCount() != 3 ||
            !reloadedMaterials[0].IsValid() ||
            !TryGetFloatParameter(reloadedMaterials[0].Get(), "Roughness", reloadedRoughness) ||
            reloadedRoughness != 0.75f)
            return Fail("Reloaded Model or its dependent Mesh/Material/Skeleton/Animation resources did not match.");

        archive::JsonArchive sceneReader;
        if (!sceneReader.LoadFromFile(L"resource-scene.json"))
            return Fail("Failed to read resource-scene.json.");
        Engine::Scene* restoredRaw = nullptr;
        if (!Engine::Scene::CreateFromArchive(sceneReader, restoredRaw) || restoredRaw == nullptr)
            return Fail("Failed to restore scene with ResourceHandle components.");
        ScenePtr restored(restoredRaw);
        auto restoredActor = restored->FindEntityById(100);
        if (!restoredActor) return Fail("Restored actor not found.");
        const auto restoredHandle = restoredActor.GetEntityHandle();
        auto& restoredWorld = restored->GetRegistry();
        const auto& restoredStatic = restoredWorld.get<Engine::StaticMeshRendererComponent>(restoredHandle);
        const auto& restoredSkinned = restoredWorld.get<Engine::SkinnedMeshRendererComponent>(restoredHandle);
        const auto& restoredCollider = restoredWorld.get<Engine::ColliderComponent>(restoredHandle);
        const auto* restoredShape = std::get_if<Engine::MeshShape>(&restoredCollider.GetShape());
        const auto* restored2D = restoredWorld.try_get<Engine::Collider2DComponent>(restoredHandle);
        const auto* restoredCircle = restored2D ? std::get_if<Engine::Circle2DShape>(&restored2D->GetShape()) : nullptr;
        if (!restoredCircle || restoredCircle->Radius != circle.Radius)
            return Fail("Restored 2D collider lost the circle type or radius.");

        float restoredRoughness = 0.0f;
        if (!restoredStatic.meshHandle.IsValid() || !restoredStatic.materialHandle.IsValid() ||
            restoredStatic.meshHandle->GetVertexCount() != 3 ||
            !TryGetFloatParameter(restoredStatic.materialHandle.Get(), "Roughness", restoredRoughness) ||
            restoredRoughness != 0.25f || !restoredSkinned.skeletonHandle.IsValid() ||
            restoredSkinned.skeletonHandle->GetBoneIndex(L"RootBone") != 0 ||
            restoredShape == nullptr || !restoredShape->MeshHandle.IsValid())
            return Fail("Restored scene ResourceHandle components did not preserve referenced assets.");

        ScenePtr linked(Engine::Scene::Create());
        const auto originalMaterial = reloadedMaterials[0];
        const auto* intensity = originalMaterial->GetBufferLayout().Find("GraphIntensity");
        if (!intensity || intensity->Offset != 48 || originalMaterial->GetBufferLayout().TotalBufferSize != 64)
            return Fail("Material graph buffer layout was lost after reloading.");
        std::vector<uint8> graphBlob;
        restoredStatic.materialHandle->BuildConstantBufferBlob(graphBlob);
        if (graphBlob.size() != 64) return Fail("Instance did not inherit the graph buffer layout.");
        float graphIntensity = 0.0f;
        std::memcpy(&graphIntensity, graphBlob.data() + intensity->Offset, sizeof(graphIntensity));
        if (graphIntensity != 0.25f || originalMaterial->GetParameter<float>("GraphIntensity") != 0.5f)
            return Fail("Instance did not preserve its graph parameter override separately from the base.");
        const auto newMaterial = restoredStatic.materialHandle;

        Engine::Entity rootA{};
        Engine::Entity rootB{};
        if (!linked || linked->InstantiateLinkedModel(reloadedModel, originalMaterial, rootA) != Engine::EResult::Success ||
            linked->InstantiateLinkedModel(reloadedModel, originalMaterial, rootB) != Engine::EResult::Success ||
            !rootA || !rootB)
            return Fail("Linked model placement failed.");

        const auto findBodyMesh = [](const Engine::Entity& root) -> entt::entity
            {
                const auto& world = root.GetScene()->GetRegistry();
                // 스켈레탈 모델은 노드 엔티티 없이 메시를 루트의 직속 자식으로 배치한다.
                // 갱신(RefreshLinkedModelParts) 뒤에도 노드가 다시 생기지 않아야 하므로 자식 수를 1개로 고정해 검사한다.
                const auto* rootLink = world.try_get<Engine::HierarchyComponent>(root.GetEntityHandle());
                if (!rootLink || rootLink->children.size() != 1 || !world.valid(rootLink->children[0]))
                    return entt::null;

                const auto mesh = rootLink->children[0];
                const auto* source = world.try_get<Engine::ModelSourceComponent>(mesh);
                return source && source->isMeshAttachment && source->sourceNodeKey == L"4:Body" &&
                    source->meshAttachmentKey == L"BodyMesh" && world.all_of<Engine::SkinnedMeshRendererComponent>(mesh)
                    ? mesh : entt::null;
            };

        const auto partA = findBodyMesh(rootA);
        const auto partB = findBodyMesh(rootB);
        if (partA == entt::null || partB == entt::null || partA == partB)
            return Fail("Linked model part identities were not created.");

        auto& linkedWorld = linked->GetRegistry();
        linkedWorld.get<Engine::ModelSourceComponent>(partB).useModelMaterial = false;
        if (newMaterial == originalMaterial || reloadedModel->SetMaterial(0, newMaterial) != Engine::EResult::Success)
            return Fail("Could not change the source model material for the test.");

        bool changedA = false;
        bool changedB = false;
        if (linked->RefreshLinkedModelParts(rootA, changedA) != Engine::EResult::Success || !changedA ||
            linked->RefreshLinkedModelParts(rootB, changedB) != Engine::EResult::Success || changedB ||
            linkedWorld.get<Engine::SkinnedMeshRendererComponent>(partA).materialHandle != newMaterial ||
            linkedWorld.get<Engine::SkinnedMeshRendererComponent>(partB).materialHandle != originalMaterial)
            return Fail("Model refresh did not preserve the per-instance material override.");

        const auto rootBId = linkedWorld.get<Engine::IDComponent>(rootB.GetEntityHandle()).id;
        archive::JsonArchive linkedArchive;
        Engine::Scene* reopenedRaw = nullptr;
        if (!linked->WriteArchive(linkedArchive) || !Engine::Scene::CreateFromArchive(linkedArchive, reopenedRaw) || !reopenedRaw)
            return Fail("Linked model scene round trip failed.");

        ScenePtr reopened(reopenedRaw);
        auto reopenedRoot = reopened->FindEntityById(rootBId);
        const auto reopenedPart = reopenedRoot ? findBodyMesh(reopenedRoot) : entt::null;
        if (reopenedPart == entt::null)
            return Fail("Linked model part identity did not survive the scene round trip.");

        auto& reopenedWorld = reopened->GetRegistry();
        auto partEntity = reopened->FindEntity(reopenedPart);
        bool restoredMaterial = false;
        if (!partEntity || reopenedWorld.get<Engine::ModelSourceComponent>(reopenedPart).useModelMaterial ||
            reopenedWorld.get<Engine::SkinnedMeshRendererComponent>(reopenedPart).materialHandle != originalMaterial ||
            reopened->RestoreLinkedModelPartMaterial(partEntity, restoredMaterial) != Engine::EResult::Success ||
            !restoredMaterial || !reopenedWorld.get<Engine::ModelSourceComponent>(reopenedPart).useModelMaterial ||
            reopenedWorld.get<Engine::SkinnedMeshRendererComponent>(reopenedPart).materialHandle != newMaterial)
            return Fail("The restored part could not return to the source model material.");

        if (reloadedModel->SetMaterial(0, originalMaterial) != Engine::EResult::Success)
            return Fail("Could not restore the test model material.");

        return true;
    }

    bool CheckShaderBinaryPaths()
    {
        auto& manager = Engine::ResourceManager::Get();
        const std::wstring assetPath = L"shader-path-round-trip.bamshader.json";

        ShaderDesc desc{};
        desc.Key = L"shader-path-round-trip";
        desc.Path = L"Shaders/GraphMaterialPS.cso";
        desc.spirvPath = L"Shaders/GraphMaterialPS.spv";
        desc.shaderType = EShaderType::Fragment;

        const auto releaseResource = [](Engine::Resource* resource)
            {
                if (resource)
                {
                    resource->Free();
                    delete resource;
                }
            };

        const std::wstring expectedWgslPath = L"Shaders/GraphMaterialPS.wgsl";

        auto* shader = Engine::Shader::Create(&desc);
        std::unique_ptr<Engine::Resource, decltype(releaseResource)> source(shader, releaseResource);
        if (!shader || shader->GetDxilPath() != desc.Path || shader->GetSpirvPath() != desc.spirvPath ||
            shader->GetWgslPath() != expectedWgslPath)
            return Fail("Shader binary path initialization failed.");

        if (Engine::IsFailure(manager.SaveToJsonFile(source.get(), assetPath)))
            return Fail("Initial shader archive save failed.");

        ShaderDesc loadDesc{};
        loadDesc.Key = assetPath;
        loadDesc.Path = assetPath;

        for (int attempt = 0; attempt < 3; ++attempt)
        {
            auto loaded = manager.LoadResource<Engine::Shader>(&loadDesc);
            if (!loaded.IsValid())
                return Fail("Shader archive load failed.");

            if (loaded->GetPath() != assetPath || loaded->GetDxilPath() != desc.Path ||
                loaded->GetSpirvPath() != desc.spirvPath || loaded->GetWgslPath() != expectedWgslPath)
                return Fail("Shader asset and binary paths were not preserved.");

            if (Engine::IsFailure(manager.SaveToJsonFile(loaded.Get(), assetPath)))
                return Fail("Shader archive resave failed.");

            const auto handle = loaded.GetRawHandle();
            loaded.Reset();

            if (Engine::IsFailure(manager.DestroyResource(handle)))
                return Fail("Shader test resource cleanup failed.");
        }

        return true;
    }

    bool CheckShaderBinaryPathIdRemap()
    {
        Engine::AssetId dxilId;
        Engine::AssetId spirvId;
        Engine::AssetId wgslId;
        Engine::AssetId replacementId;
        if (!Engine::AssetId::TryParse("423e4567-e89b-42d3-a456-426614174000", dxilId) ||
            !Engine::AssetId::TryParse("523e4567-e89b-42d3-a456-426614174000", spirvId) ||
            !Engine::AssetId::TryParse("623e4567-e89b-42d3-a456-426614174000", wgslId) ||
            !Engine::AssetId::TryParse("723e4567-e89b-42d3-a456-426614174000", replacementId))
            return Fail("Shader binary-path test IDs did not parse.");

        const auto temporaryRoot = std::filesystem::temp_directory_path();
        const std::wstring oldDxilPath = (temporaryRoot / L"shader-id-old.cso").wstring();
        const std::wstring oldSpirvPath = (temporaryRoot / L"shader-id-old.spv").wstring();
        const std::wstring oldWgslPath = (temporaryRoot / L"shader-id-old.wgsl").wstring();
        const std::wstring newDxilPath = (temporaryRoot / L"shader-id-renamed.cso").wstring();
        const std::wstring newSpirvPath = (temporaryRoot / L"shader-id-renamed.spv").wstring();
        const std::wstring newWgslPath = (temporaryRoot / L"shader-id-renamed.wgsl").wstring();

        TimelineAssetPathTestResolver resolver;
        resolver.ReplacementId = replacementId;
        resolver.Mappings = {
            { oldDxilPath, dxilId, newDxilPath },
            { oldSpirvPath, spirvId, newSpirvPath },
            { oldWgslPath, wgslId, newWgslPath }
        };
        struct ResolverScope
        {
            Engine::IAssetIdResolver* Previous = Engine::GetAssetIdResolver();
            explicit ResolverScope(Engine::IAssetIdResolver* value) { Engine::SetAssetIdResolver(value); }
            ~ResolverScope() { Engine::SetAssetIdResolver(Previous); }
        } resolverScope(&resolver);

        const auto releaseResource = [](Engine::Resource* resource)
        {
            if (resource)
            {
                resource->Free();
                delete resource;
            }
        };
        ShaderDesc desc{};
        desc.Key = L"shader-id-remap";
        desc.Path = L"shader-id-remap.bamshader.json";
        desc.shaderType = EShaderType::Fragment;
        desc.dxilPath = oldDxilPath;
        desc.spirvPath = oldSpirvPath;
        desc.wgslPath = oldWgslPath;
        std::unique_ptr<Engine::Resource, decltype(releaseResource)> source(Engine::Shader::Create(&desc),
            releaseResource);
        if (!source)
            return Fail("Shader binary-path ID test resource setup failed.");

        archive::JsonArchive writer;
        std::string json;
        if (!source->WriteArchive(writer) || !writer.Encode(json) ||
            json.find(dxilId.ToString()) == std::string::npos ||
            json.find(spirvId.ToString()) == std::string::npos ||
            json.find(wgslId.ToString()) == std::string::npos)
            return Fail("Shader binary-path IDs were not written.");

        resolver.StaleHints = true;
        std::unique_ptr<Engine::Resource, decltype(releaseResource)> loaded(Engine::Shader::CreateEmpty(),
            releaseResource);
        archive::JsonArchive reader;
        if (!reader.Decode(json) || !loaded->ReadArchive(reader))
            return Fail("Shader binary-path ID archive could not be loaded.");
        const auto* remapped = static_cast<const Engine::Shader*>(loaded.get());
        if (remapped->GetDxilPath() != Engine::PlatformPath::ResolveUri(newDxilPath).wstring() ||
            remapped->GetSpirvPath() != Engine::PlatformPath::ResolveUri(newSpirvPath).wstring() ||
            remapped->GetWgslPath() != Engine::PlatformPath::ResolveUri(newWgslPath).wstring())
            return Fail("Shader binary paths did not resolve from their asset IDs.");

        resolver.LookupResult = Engine::AssetIdLookup::NotReady;
        std::unique_ptr<Engine::Resource, decltype(releaseResource)> notReady(Engine::Shader::CreateEmpty(),
            releaseResource);
        archive::JsonArchive notReadyReader;
        if (!notReadyReader.Decode(json) || !notReady->ReadArchive(notReadyReader))
            return Fail("Shader binary-path archive failed while the asset index was not ready.");
        const auto* preserved = static_cast<const Engine::Shader*>(notReady.get());
        if (preserved->GetDxilPath() != oldDxilPath || preserved->GetSpirvPath() != oldSpirvPath ||
            preserved->GetWgslPath() != oldWgslPath)
            return Fail("Shader binary-path hints were not preserved while the asset index was not ready.");
        archive::JsonArchive notReadyWriter;
        std::string notReadyJson;
        if (!notReady->WriteArchive(notReadyWriter) || !notReadyWriter.Encode(notReadyJson) ||
            notReadyJson.find(dxilId.ToString()) == std::string::npos ||
            notReadyJson.find(spirvId.ToString()) == std::string::npos ||
            notReadyJson.find(wgslId.ToString()) == std::string::npos)
            return Fail("Shader binary-path IDs were not preserved while the asset index was not ready.");

        resolver.LookupResult = Engine::AssetIdLookup::Found;
        archive::JsonArchive readyWriter;
        std::string readyJson;
        if (!notReady->WriteArchive(readyWriter) || !readyWriter.Encode(readyJson) ||
            readyJson.find(dxilId.ToString()) == std::string::npos ||
            readyJson.find(spirvId.ToString()) == std::string::npos ||
            readyJson.find(wgslId.ToString()) == std::string::npos)
            return Fail("Shader binary-path IDs were replaced by assets occupying stale paths.");

        for (const auto lookup : { Engine::AssetIdLookup::NotFound, Engine::AssetIdLookup::Ambiguous })
        {
            resolver.LookupResult = lookup;
            std::unique_ptr<Engine::Resource, decltype(releaseResource)> rejected(Engine::Shader::CreateEmpty(),
                releaseResource);
            archive::JsonArchive rejectedReader;
            if (!rejectedReader.Decode(json) || rejected->ReadArchive(rejectedReader))
                return Fail("Unresolved Shader binary-path IDs fell back to stale paths.");
        }

        Engine::SetAssetIdResolver(nullptr);
        archive::JsonArchive legacyWriter;
        std::string legacyJson;
        if (!source->WriteArchive(legacyWriter) || !legacyWriter.Encode(legacyJson) ||
            legacyJson.find("AssetPathReferences") != std::string::npos)
            return Fail("Legacy Shader binary paths unexpectedly wrote ID metadata.");
        Engine::SetAssetIdResolver(&resolver);
        std::unique_ptr<Engine::Resource, decltype(releaseResource)> legacy(Engine::Shader::CreateEmpty(),
            releaseResource);
        archive::JsonArchive legacyReader;
        if (!legacyReader.Decode(legacyJson) || !legacy->ReadArchive(legacyReader) ||
            static_cast<const Engine::Shader*>(legacy.get())->GetDxilPath() != oldDxilPath ||
            static_cast<const Engine::Shader*>(legacy.get())->GetSpirvPath() != oldSpirvPath ||
            static_cast<const Engine::Shader*>(legacy.get())->GetWgslPath() != oldWgslPath)
            return Fail("Path-only legacy Shader archive was not preserved.");
        return true;
    }

    bool CheckMeshArchiveValidation()
    {
        Engine::VertexPosition positions[3] = {
            { { 0.0f, 0.0f, 0.0f } }, { { 1.0f, 0.0f, 0.0f } }, { { 0.0f, 1.0f, 0.0f } }
        };
        Engine::uint32 indices[3] = { 0, 1, 2 };
        constexpr auto positionSlot = static_cast<Engine::uint32>(Engine::EMeshStream::Position);
        constexpr auto streamCount = static_cast<std::size_t>(Engine::EMeshStream::Max);

        Engine::MeshCreateDesc desc{};
        desc.Streams[positionSlot] = { positions, 3, sizeof(Engine::VertexPosition) };
        desc.IndexData = indices;
        desc.IndexCount = 3;
        desc.IndexStride = sizeof(Engine::uint32);

        auto* source = Engine::Mesh::Create(&desc);
        if (!source) return Fail("Mesh archive validation setup failed.");

        const auto rejects = [&](bool invalidIndex) -> bool
            {
                archive::JsonArchive ar;
                std::string before, after;
                const auto geometryVersion = source->GetGeometryVersion();
                if (!source->WriteArchive(ar) || !ar.Encode(before)) return false;

                if (invalidIndex)
                {
                    if (!ar.Write("m_IndexCount", Engine::uint32{ 4 }) ||
                        !ar.Write("m_IndexStride", Engine::uint32{ 3 })) return false;
                }
                else
                {
                    std::array<Engine::uint32, streamCount> counts{};
                    std::array<Engine::uint32, streamCount> strides{};
                    counts[positionSlot] = static_cast<Engine::uint32>(sizeof(positions) / sizeof(float));
                    strides[positionSlot] = sizeof(float);
                    if (!ar.WriteArray("m_StreamCounts", counts) ||
                        !ar.WriteArray("m_StreamStrides", strides)) return false;
                }

                const auto result = source->ReadArchive(ar);
                archive::JsonArchive preserved;
                return result.Code == archive::ArchiveErrorCode::InvalidValue &&
                    result.Field == "Resource.OnPostLoad" &&
                    source->GetGeometryVersion() == geometryVersion &&
                    source->WriteArchive(preserved) && preserved.Encode(after) && before == after;
            };

        bool ok = rejects(true) && rejects(false);

        const glm::mat4 identity(1.0f);
        const Engine::Ray oldRay({ 0.25f, 0.25f, -5.0f }, { 0.0f, 0.0f, 1.0f });
        const Engine::Ray newRay({ 10.25f, 0.25f, -5.0f }, { 0.0f, 0.0f, 1.0f });
        Engine::HitResult hit{};

        // 재로드 전에 기존 위치의 BVH를 만든다.
        ok = ok && Engine::Collision::Raycast(oldRay, *source, identity, hit, 20.0f) &&
            std::abs(hit.distance - 5.0f) < 0.001f;

        for (auto& vertex : positions) vertex.position += glm::vec3(10.0f, 0.0f, 2.0f);

        auto* replacement = Engine::Mesh::Create(&desc);
        if (!replacement)
        {
            source->Free();
            delete source;
            return Fail("Replacement mesh creation failed.");
        }

        archive::JsonArchive incoming;
        const auto written = replacement->WriteArchive(incoming);
        replacement->Free();
        delete replacement;

        const auto previousVersion = source->GetGeometryVersion();
        ok = ok && written && source->ReadArchive(incoming) &&
            source->GetGeometryVersion() == previousVersion + 1 &&
            glm::length(source->GetMin() - glm::vec3(10.0f, 0.0f, 2.0f)) < 0.001f &&
            glm::length(source->GetMax() - glm::vec3(11.0f, 1.0f, 2.0f)) < 0.001f;

        ok = ok && !Engine::Collision::Raycast(oldRay, *source, identity, hit, 20.0f) &&
            Engine::Collision::Raycast(newRay, *source, identity, hit, 20.0f) &&
            std::abs(hit.distance - 7.0f) < 0.001f;

        // 성공한 재로드 이후에도 잘못된 입력으로 현재 상태가 손상되지 않아야 한다.
        ok = ok && rejects(true) && rejects(false);

        source->Free();
        delete source;
        return ok || Fail("Mesh archive rollback, commit, or BVH refresh failed.");
    }

    bool CheckResourceRuntimeVersion()
    {
        Engine::MeshCreateDesc desc{};
        auto* mesh = Engine::Mesh::Create(&desc);
        if (!mesh) return Fail("Runtime version test setup failed.");

        mesh->IncreaseVersion();
        mesh->IncreaseVersion();

        archive::JsonArchive ar;
        bool hasVersion = true;
        bool ok = mesh->WriteArchive(ar) &&
            ar.HasField("m_Version", hasVersion) && !hasVersion;

        const wchar_t* path = L"runtime-version.bammesh.json";

        // 이전 형식의 파일에 남아 있는 실행 버전을 재현한다.
        ok = ok && ar.Write("m_Version", Engine::uint32{ 0 }) && ar.SaveToFile(path);

        Engine::uint32 expectedVersion = mesh->GetVersion();
        for (int i = 0; ok && i < 2; ++i)
        {
            ++expectedVersion;
            ok = mesh->Reload(path) == Engine::EResult::Success &&
                mesh->GetVersion() == expectedVersion;
        }

        // 실패한 리로드에서는 두 버전 모두 유지되어야 한다.
        ok = ok && ar.Write("m_IndexCount", Engine::uint32{ 1 }) &&
            ar.Write("m_IndexStride", Engine::uint32{ 3 }) && ar.SaveToFile(path);

        const auto previousVersion = mesh->GetVersion();
        const auto previousGeometryVersion = mesh->GetGeometryVersion();
        ok = ok && mesh->Reload(path) != Engine::EResult::Success &&
            mesh->GetVersion() == previousVersion &&
            mesh->GetGeometryVersion() == previousGeometryVersion;

        mesh->Free();
        delete mesh;
        return ok || Fail("Resource runtime version serialization or reload handling failed.");
    }

    // 하위 트리 교체(Revert All) 전 확인: 트리 밖 컴포넌트가 트리 안 엔티티를 가리키는 참조만 센다.
    bool CheckExternalEntityReferenceCount()
    {
        ScenePtr scene(Engine::Scene::Create());
        ScenePtr other(Engine::Scene::Create());
        if (!scene || !other)
            return Fail("Scene creation failed for the external reference check.");

        const auto rootHandle = AddSpatialEntity(*scene, 10ULL, L"Root", {});
        const auto childHandle = AddSpatialEntity(*scene, 11ULL, L"Child", {});
        const auto outsideHandle = AddSpatialEntity(*scene, 12ULL, L"Outside", {});
        auto root = scene->FindEntity(rootHandle);
        auto child = scene->FindEntity(childHandle);
        auto outside = scene->FindEntity(outsideHandle);
        if (!root || !child || !outside || scene->ReparentEntity(child, root) != Engine::EntityReparentResult::Success)
            return Fail("Could not build the subtree for the external reference check.");

        auto& world = scene->GetRegistry();
        world.emplace<Engine::SpringArmComponent>(rootHandle).TargetEntity = childHandle;
        if (scene->CountExternalEntityReferences(root) != std::optional<std::size_t>(0))
            return Fail("A reference inside the subtree was counted as external.");

        auto& outsideArm = world.emplace<Engine::SpringArmComponent>(outsideHandle);
        outsideArm.TargetEntity = childHandle;
        if (scene->CountExternalEntityReferences(root) != std::optional<std::size_t>(1))
            return Fail("A reference from outside the subtree was not counted.");
        if (scene->CountExternalEntityReferences(child) != std::optional<std::size_t>(2))
            return Fail("Parent and outside references to a child subtree were not both counted.");

        outsideArm.TargetEntity = entt::null;
        const auto foreignHandle = AddSpatialEntity(*other, 20ULL, L"Foreign", {});
        auto foreign = other->FindEntity(foreignHandle);
        if (!foreign || scene->CountExternalEntityReferences(root) != std::optional<std::size_t>(0) ||
            scene->CountExternalEntityReferences(foreign).has_value())
            return Fail("Cleared references or entities from another scene were handled incorrectly.");
        if (scene->DestroyEntity(foreign) || other->FindEntity(foreignHandle) != foreign)
            return Fail("A foreign entity must not be removed through another scene.");

        const Engine::Entity rootCopy = root;
        const Engine::Entity childCopy = child;
        outsideArm.TargetEntity = childHandle;
        auto& childLink = world.get<Engine::HierarchyComponent>(childHandle);
        childLink.parent = entt::null;
        if (scene->CountExternalEntityReferences(root).has_value() || scene->DestroyEntity(root))
            return Fail("A mismatched child link must block both reference counting and removal.");
        if (!rootCopy.IsValid() || rootCopy != root || !childCopy.IsValid() || childCopy != child ||
            outsideArm.TargetEntity != childHandle)
            return Fail("Rejected removal changed the subtree or an outside reference.");

        childLink.parent = rootHandle;
        if (!scene->DestroyEntity(root) || rootCopy.IsValid() || rootCopy || childCopy.IsValid() || childCopy)
            return Fail("Removing the repaired subtree must expire both entity references.");
        if (!world.valid(outsideHandle) || world.get<Engine::SpringArmComponent>(outsideHandle).TargetEntity != entt::null)
            return Fail("Subtree removal must preserve the outside entity and clear its target.");
        return true;
    }

    // 중첩(vector<EventBinding> 안) SceneEntityReference: 프리팹 내부 참조는 인스턴스마다 새 id로, 서브트리 밖 참조는 0으로, 삭제 시 비워진다.
    bool CheckNestedSceneEntityReferences()
    {
        ScenePtr authoring(Engine::Scene::Create());
        ScenePtr live(Engine::Scene::Create());
        if (!authoring || !live) return Fail("Scene creation failed for the nested reference check.");

        const auto rootHandle = AddSpatialEntity(*authoring, 1ULL, L"PanelRoot", {});
        const auto childHandle = AddSpatialEntity(*authoring, 2ULL, L"PanelButton", {});
        AddSpatialEntity(*authoring, 99ULL, L"Outside", {});
        auto root = authoring->FindEntity(rootHandle);
        auto child = authoring->FindEntity(childHandle);
        if (!root || !child || authoring->ReparentEntity(child, root) != Engine::EntityReparentResult::Success)
            return Fail("Could not build the prefab subtree for the nested reference check.");

        auto& bindings = authoring->GetRegistry().emplace<Engine::EventBindingComponent>(rootHandle).bindings;
        bindings.resize(2);
        bindings[0].targetEntity.PersistentId = 2ULL;  // 서브트리 안
        bindings[1].targetEntity.PersistentId = 99ULL; // 서브트리 밖

        archive::JsonArchive prefab;
        if (!authoring->WritePrefabArchive(prefab, root)) return Fail("Nested reference prefab write failed.");

        AddSpatialEntity(*live, 2ULL, L"IdCollision", {}); // 프리팹 로컬 id와 같은 id가 이미 있어도 새 id를 가리켜야 한다
        uint64 previousTarget = 0;
        for (int instance = 0; instance < 2; ++instance)
        {
            Engine::Entity instanceRoot{};
            if (!live->InstantiatePrefabArchive(prefab, instanceRoot, Engine::Entity::Null()) || !instanceRoot)
                return Fail("Nested reference prefab instantiation failed.");
            auto& world = live->GetRegistry();
            const auto instanceChild = world.get<Engine::HierarchyComponent>(instanceRoot.GetEntityHandle()).children.at(0);
            const auto childId = world.get<Engine::IDComponent>(instanceChild).id;
            const auto rootId = world.get<Engine::IDComponent>(instanceRoot.GetEntityHandle()).id;
            if (rootId == 0 || childId == 0 || rootId == 2 || childId == 2 || rootId == childId)
                return Fail("Prefab allocation must skip occupied IDs and assign distinct nonzero IDs.");
            const auto& instanceBindings = world.get<Engine::EventBindingComponent>(instanceRoot.GetEntityHandle()).bindings;
            if (instanceBindings.size() != 2 || instanceBindings[0].targetEntity.PersistentId != childId)
                return Fail("A nested reference inside the prefab was not remapped to the instance's child.");
            if (instanceBindings[1].targetEntity.PersistentId != 0)
                return Fail("A nested reference outside the prefab subtree was not cleared.");
            if (childId == previousTarget)
                return Fail("Two prefab instances share the same nested reference target.");
            previousTarget = childId;

            if (instance == 1)
            {
                auto childEntity = live->FindEntity(instanceChild);
                if (!childEntity || live->CountExternalEntityReferences(childEntity) != std::optional<std::size_t>(1))
                    return Fail("A nested reference was not counted as an external reference.");
                if (!live->DestroyEntity(childEntity))
                    return Fail("Destroying a nested reference target failed.");
                if (world.get<Engine::EventBindingComponent>(instanceRoot.GetEntityHandle()).bindings[0].targetEntity.PersistentId != 0)
                    return Fail("Destroying the target did not clear the nested reference.");
            }
        }
        return true;
    }

    bool CheckDisabledPickingSource()
    {
        ScenePtr scene(Engine::Scene::Create());
        if (!scene || Engine::SceneManager::Get().OpenScene(scene.get()) != Engine::EResult::Success ||
            !Engine::PickingManager::Create())
            return Fail("Could not initialize the picking check.");
        struct PickingScope { ~PickingScope() { Engine::PickingManager::Destroy(); } } scope;
        scene->SetActive(true);
        const auto handle = AddSpatialEntity(*scene, RootId, L"Picking", {});
        auto& world = scene->GetRegistry();
        world.emplace<Engine::StaticMeshRendererComponent>(handle);
        world.emplace<Engine::SpriteRendererComponent>(handle);
        world.emplace<Engine::TerrainComponent>(handle);
        auto& picking = Engine::PickingManager::Get();
        picking.BeginFrame();
        const auto meshId = picking.RegisterPickingEntity<Engine::StaticMeshRendererComponent>(scene.get(), handle);
        const auto firstFoliageId = picking.RegisterPickingSubobjects(scene.get(), handle,
            entt::type_hash<Engine::TerrainComponent>::value(), 3u, 42u);
        const auto spriteId = picking.RegisterPickingEntity<Engine::SpriteRendererComponent>(scene.get(), handle);
        if (picking.RegisterPickingSubobjects(scene.get(), handle, entt::type_hash<Engine::TerrainComponent>::value(),
            0x01000000u, 42u) != 0u)
            return Fail("Picking accepted a range outside the 24-bit capacity.");
        picking.EndFrame(true);
        if (meshId == 0u || firstFoliageId != meshId + 1u || spriteId != firstFoliageId + 3u ||
            !picking.ResolvePickingEntity(meshId) || !picking.ResolvePickingEntity(spriteId))
            return Fail("Picking sources on the same entity did not resolve individually.");
        const auto first = picking.ResolvePickingSubobject(firstFoliageId);
        const auto last = picking.ResolvePickingSubobject(firstFoliageId + 2u);
        if (!first || !last || first->entity != last->entity || first->index != 0u || last->index != 2u ||
            first->revision != 42u || last->revision != 42u ||
            first->source != entt::type_hash<Engine::TerrainComponent>::value() || picking.ResolvePickingSubobject(meshId) ||
            picking.ResolvePickingSubobject(spriteId) || picking.ResolvePickingEntity(firstFoliageId) != first->entity)
            return Fail("Picking subobject ranges did not preserve their indices and revision.");

        const auto* mesh = Engine::ReflectionRegistry::Get().FindComponent(typeid(Engine::StaticMeshRendererComponent));
        if (!mesh || !mesh->SetEnabled(world, handle, false) ||
            Engine::IsComponentEnabled(world, handle, world.get<Engine::StaticMeshRendererComponent>(handle)) ||
            picking.ResolvePickingEntity(meshId) || !picking.ResolvePickingEntity(spriteId))
            return Fail("A previous frame still resolved the disabled mesh or lost the enabled sprite.");
        world.remove<Engine::TerrainComponent>(handle);
        if (picking.ResolvePickingSubobject(firstFoliageId))
            return Fail("A previous frame still resolved a removed subobject source.");
        picking.BeginFrame();
        picking.EndFrame(false);
        if (picking.ResolvePickingEntity(spriteId))
            return Fail("A failed frame retained completed picking targets.");
        picking.BeginFrame();
        const auto fullRange = picking.RegisterPickingSubobjects(scene.get(), handle,
            entt::type_hash<Engine::SpriteRendererComponent>::value(), 0x00ffffffu, 7u);
        if (fullRange != 1u || picking.RegisterPickingEntity<Engine::SpriteRendererComponent>(scene.get(), handle) != 0u)
            return Fail("Picking did not enforce the last 24-bit ID boundary.");
        picking.EndFrame(true);
        const auto finalId = picking.ResolvePickingSubobject(0x00ffffffu);
        if (!finalId || finalId->index != 0x00fffffeu || finalId->revision != 7u ||
            picking.ResolvePickingSubobject(0x01000000u))
            return Fail("Picking did not resolve the last 24-bit subobject ID.");
        return true;
    }

    bool CheckPrefabRoundTrip()
    {
        auto scene = MakeScene();
        auto& manager = Engine::SceneManager::Get();
        if (manager.OpenScene(scene.get()) != Engine::EResult::Success)
            return Fail("Failed to open scene for prefab check.");

        Engine::Entity rootEntity = scene->FindEntityById(RootId);
        if (!rootEntity)
            return Fail("Root entity not found for prefab check.");
        const auto rootHandle = rootEntity.GetEntityHandle();

        auto& world = scene->GetRegistry();
        const auto* cameraEntry = Engine::ReflectionRegistry::Get().FindComponent(typeid(Engine::CameraComponent));
        world.emplace<Engine::CameraComponent>(rootHandle).FOV = 73.0f;
        if (!cameraEntry || !cameraEntry->SetEnabled(world, rootHandle, false))
            return Fail("Could not disable the prefab camera.");

        auto& prefabChallenge = world.emplace<Engine::AttackChallengeComponent>(rootHandle);
        prefabChallenge.TargetEntity.PersistentId = SecondChildId;
        prefabChallenge.RequiredHits = 5;
        prefabChallenge.HitRadius = 3.25f;
        prefabChallenge.HitHeight = 2.75f;
        prefabChallenge.UseGraphAttackInput = true;

        struct ActorPrefabCleanup
        {
            ~ActorPrefabCleanup()
            {
                std::error_code cleanupEc;
                std::filesystem::remove(L"actor.bamprefab.json", cleanupEc);
            }
        } actorPrefabCleanup;

        archive::JsonArchive prefabWriter;
        if (manager.SavePrefab(prefabWriter, L"actor.bamprefab.json", rootEntity) != Engine::EResult::Success)
            return Fail("SavePrefab failed.");

        archive::JsonArchive prefabReader;
        Engine::Entity instantiatedRootEntity{};
        if (manager.InstantiatePrefab(
                prefabReader, L"actor.bamprefab.json", instantiatedRootEntity, rootEntity) != Engine::EResult::Success ||
            !instantiatedRootEntity || instantiatedRootEntity.GetEntityHandle() == rootHandle)
            return Fail("InstantiatePrefab failed.");

        const auto instantiatedRoot = instantiatedRootEntity.GetEntityHandle();
        const auto* camera = world.try_get<Engine::CameraComponent>(instantiatedRoot);
        if (!camera || camera->FOV != 73.0f || cameraEntry->IsEnabled(world, instantiatedRoot))
            return Fail("Instantiated prefab lost the camera settings or enabled state.");
        const auto* instantiatedChallenge = world.try_get<Engine::AttackChallengeComponent>(instantiatedRoot);
        if (!instantiatedChallenge ||
            instantiatedChallenge->RequiredHits != 5 ||
            std::abs(instantiatedChallenge->HitRadius - 3.25f) > 1.0e-4f ||
            std::abs(instantiatedChallenge->HitHeight - 2.75f) > 1.0e-4f ||
            !instantiatedChallenge->UseGraphAttackInput)
            return Fail("Instantiated prefab lost AttackChallengeComponent settings.");
        world.remove<Engine::CameraComponent>(instantiatedRoot);
        world.emplace<Engine::CameraComponent>(instantiatedRoot);
        if (!cameraEntry->IsEnabled(world, instantiatedRoot) || cameraEntry->IsEnabled(world, rootHandle))
            return Fail("Re-added component inherited the removed component's disabled state.");
        const auto newRootId = world.get<Engine::IDComponent>(instantiatedRoot).id;
        if (newRootId == 0 || newRootId == RootId || newRootId == FirstChildId || newRootId == SecondChildId)
            return Fail("Instantiated prefab root ID collided with existing scene IDs.");
        const auto& rootHierarchy = world.get<Engine::HierarchyComponent>(instantiatedRoot);
        if (rootHierarchy.parent != rootHandle || rootHierarchy.children.size() != 2)
            return Fail("Instantiated prefab hierarchy parent or children count mismatch.");
        const auto child0 = rootHierarchy.children[0];
        const auto child1 = rootHierarchy.children[1];
        if (world.get<Engine::NameComponent>(child0).name != L"둘째" ||
            world.get<Engine::NameComponent>(child1).name != L"첫째" ||
            world.get<Engine::HierarchyComponent>(child0).parent != instantiatedRoot ||
            world.get<Engine::HierarchyComponent>(child1).parent != instantiatedRoot)
            return Fail("Instantiated prefab children names or parent links mismatch.");
        const auto* targetId = world.try_get<Engine::IDComponent>(child0);
        if (!targetId || targetId->id == 0 || targetId->id == SecondChildId ||
            instantiatedChallenge->TargetEntity.PersistentId != targetId->id)
            return Fail("Instantiated AttackChallengeComponent did not target the new second child.");

        // Verify rollback when prefab contains an invalid component
        const std::size_t countBefore = world.storage<Engine::IDComponent>().size();
        archive::JsonArchive unsupported;
        if (!unsupported.Decode(R"({"Prefab":{"Version":2,"RootId":1,"Entities":[]}})"))
            return Fail("Failed to decode unsupported prefab version fixture.");
        Engine::Entity rejectedRoot{};
        const auto rejected = scene->InstantiatePrefabArchive(unsupported, rejectedRoot);
        if (rejected.Code != archive::ArchiveErrorCode::InvalidValue || rejected.Field != "Version" ||
            rejectedRoot || unsupported.GetObjectDepth() != 0 || world.storage<Engine::IDComponent>().size() != countBefore)
            return Fail("Unsupported prefab version changed the destination scene or error field.");

        archive::JsonArchive badPrefab;
        if (!badPrefab.Decode(R"({"Prefab":{"Version":1,"RootId":1,"Entities":[)"
            R"({"Id":1,"Components":[{"Type":"Engine::NameComponent","Data":{"name":3}}]}]}})"))
            return Fail("Failed to decode malformed prefab test JSON.");
        Engine::Entity failedRoot{};
        if (scene->InstantiatePrefabArchive(badPrefab, failedRoot).Code != archive::ArchiveErrorCode::InvalidValue ||
            !failedRoot.IsNull() || world.storage<Engine::IDComponent>().size() != countBefore)
            return Fail("Failed prefab instantiation did not roll back created entities.");

        auto rollbackParent = scene->CreateEntity();
        const auto rollbackParentHandle = rollbackParent.GetEntityHandle();
        const auto rollbackCount = world.storage<Engine::IDComponent>().size();

        const std::string reorderedJson =
            R"({"Prefab":{"Version":1,"RootId":1,"Entities":[)"
            R"({"Id":2,"Hierarchy":{"Parent":1,"Children":[]},"Components":[)" + TransformJson +
            R"(]},{"Id":1,"Hierarchy":{"Parent":0,"Children":[2]},"Components":[)" + TransformJson + R"(]}]}})";

        archive::JsonArchive rollbackReader;
        if (!rollbackReader.Decode(reorderedJson))
            return Fail("Failed to decode reordered prefab.");

        Engine::Entity rollbackRoot{};
        const auto rollbackResult = scene->InstantiatePrefabArchive(rollbackReader, rollbackRoot, rollbackParent);

        if (rollbackResult.Code != archive::ArchiveErrorCode::InvalidValue ||
            rollbackResult.Field != "Prefab.Parent" || !rollbackRoot.IsNull() ||
            world.storage<Engine::IDComponent>().size() != rollbackCount ||
            !scene->FindEntity(rollbackParentHandle))
            return Fail("Reordered prefab rollback failed.");

        // Verify direct PrefabFile::Save / Instantiate on an independent scene without going through SceneManager
        Engine::Scene* standaloneScene = Engine::Scene::Create();
        if (!standaloneScene)
            return Fail("Failed to create standalone scene for PrefabFile check.");
        struct StandaloneSceneGuard { Engine::Scene* s; ~StandaloneSceneGuard() { Engine::Safe_Release(s); } } standaloneGuard{ standaloneScene };

        struct DirectPrefabCleanup
        {
            ~DirectPrefabCleanup()
            {
                std::error_code cleanupEc;
                std::filesystem::remove("actor_direct.bamprefab.json", cleanupEc);
            }
        } directPrefabCleanup;

        archive::JsonArchive directWriter;
        if (Engine::PrefabFile::Save(*scene, directWriter, L"", rootEntity) != Engine::EResult::InvalidArgument)
            return Fail("PrefabFile::Save must reject empty file paths.");
        if (Engine::PrefabFile::Save(*scene, directWriter, L"actor_direct.bamprefab.json", rootEntity) != Engine::EResult::Success)
            return Fail("PrefabFile::Save failed.");

        archive::JsonArchive directReader;
        Engine::Entity nonNullRoot = rootEntity;
        if (Engine::PrefabFile::Instantiate(*standaloneScene, directReader, L"actor_direct.bamprefab.json", nonNullRoot) != Engine::EResult::InvalidArgument)
            return Fail("PrefabFile::Instantiate must reject non-null outRootEntity.");

        Engine::Entity directRoot{};
        if (Engine::PrefabFile::Instantiate(*standaloneScene, directReader, L"actor_direct.bamprefab.json", directRoot) != Engine::EResult::Success ||
            !directRoot)
            return Fail("PrefabFile::Instantiate failed on standalone scene.");

        const auto* directPrefabComp = standaloneScene->GetRegistry().try_get<Engine::PrefabInstanceComponent>(directRoot.GetEntityHandle());
        if (!directPrefabComp || directPrefabComp->prefabAssetPath.empty())
            return Fail("PrefabFile::Instantiate did not attach PrefabInstanceComponent.");

        // Verify ModelInstance::InstantiateLinked rejects invalid handle safely
        Engine::Entity invalidModelRoot{};
        if (Engine::ModelInstance::InstantiateLinked(*standaloneScene, {}, {}, invalidModelRoot) != Engine::EResult::InvalidArgument ||
            !invalidModelRoot.IsNull())
            return Fail("ModelInstance::InstantiateLinked must reject an invalid model handle.");

        return true;
    }

    bool CheckLinkedModelPartMeshOverrideAndReimportRoundTrip()
    {
        auto& rm = Engine::ResourceManager::Get();

        const std::wstring cleanupFiles[] = {
            L"part-test-skel.bamskel.json", L"part-head.bammesh.json", L"part-body.bammesh.json",
            L"part-armor.bammesh.json", L"part-incompatible.bammesh.json", L"part-head.bammat.json",
            L"part-body.bammat.json", L"part-armor.bammat.json", L"part-character.bammodel.json"
        };
        const auto cleanup = [&cleanupFiles]()
        {
            for (const auto& path : cleanupFiles)
            {
                std::error_code ec;
                std::filesystem::remove(path, ec);
                std::filesystem::remove(Engine::PlatformPath::ResolveProjectRelative(path), ec);
            }
        };
        cleanup();

        // 1. 스켈레톤 준비 및 리그 시그니처 계산
        SkeletonCreateDesc skelDesc{};
        skelDesc.Key = L"part-test-skel.bamskel.json";
        skelDesc.Path = L"part-test-skel.bamskel.json";
        Bone rootBone{};
        rootBone.Name = L"RootBone";
        rootBone.ParentIndex = -1;
        skelDesc.Bones.push_back(rootBone);
        const uint64 skinSignature = Engine::Skeleton::ComputeSkinBindingSignature(skelDesc.Bones);
        auto skelHandle = rm.AddResource<Engine::Skeleton>(skelDesc.Key, Engine::Skeleton::Create(&skelDesc));
        if (!skelHandle.IsValid() || Engine::IsFailure(rm.SaveToJsonFile(skelHandle.Get(), skelDesc.Path)))
        {
            cleanup();
            return Fail("Failed to create skeleton for linked part test.");
        }

        // 2. 메시 생성 헬퍼
        Engine::VertexPosition positions[3] = {
            { { 0.0f, 0.0f, 0.0f } }, { { 1.0f, 0.0f, 0.0f } }, { { 0.0f, 1.0f, 0.0f } }
        };
        Engine::VertexSkinData skinData[3] = {
            { { 0, 0, 0, 0 }, { 1.0f, 0.0f, 0.0f, 0.0f } },
            { { 0, 0, 0, 0 }, { 1.0f, 0.0f, 0.0f, 0.0f } },
            { { 0, 0, 0, 0 }, { 1.0f, 0.0f, 0.0f, 0.0f } }
        };
        uint32 indices[3] = { 0, 1, 2 };

        const auto createSkinMesh = [&](const std::wstring& key, uint64 signature, bool withSkinData)
            -> Engine::ResourceHandle<Engine::Mesh>
        {
            MeshCreateDesc desc{};
            desc.Key = key;
            desc.Path = key;
            desc.Streams[(uint32)Engine::EMeshStream::Position] = { positions, 3, sizeof(Engine::VertexPosition) };
            if (withSkinData)
                desc.Streams[(uint32)Engine::EMeshStream::SkinData] = { skinData, 3, sizeof(Engine::VertexSkinData) };
            desc.IndexData = indices;
            desc.IndexCount = 3;
            desc.IndexStride = sizeof(uint32);
            desc.SkinBindingSignature = signature;
            auto handle = rm.AddResource<Engine::Mesh>(desc.Key, Engine::Mesh::Create(&desc));
            if (handle.IsValid())
                rm.SaveToJsonFile(handle.Get(), key);
            return handle;
        };

        const auto headMesh = createSkinMesh(L"part-head.bammesh.json", skinSignature, true);
        const auto bodyMesh = createSkinMesh(L"part-body.bammesh.json", skinSignature, true);
        const auto armorMesh = createSkinMesh(L"part-armor.bammesh.json", skinSignature, true);
        const auto incompatibleMesh = createSkinMesh(L"part-incompatible.bammesh.json", skinSignature + 999, true);

        if (!headMesh.IsValid() || !bodyMesh.IsValid() || !armorMesh.IsValid() || !incompatibleMesh.IsValid())
        {
            cleanup();
            return Fail("Failed to create meshes for linked part test.");
        }

        // 3. 머티리얼 준비
        Engine::MaterialDesc matDesc{};
        matDesc.CullMode = Engine::ECullMode::None;

        const auto createMat = [&](const std::wstring& key, float roughness)
            -> Engine::ResourceHandle<Engine::Material>
        {
            matDesc.Key = key;
            matDesc.Path = key;
            auto handle = rm.AddResource<Engine::Material>(matDesc.Key, Engine::Material::Create(&matDesc));
            if (handle.IsValid())
            {
                handle->SetFloat("Roughness", roughness);
                rm.SaveToJsonFile(handle.Get(), key);
            }
            return handle;
        };

        const auto headMat = createMat(L"part-head.bammat.json", 0.5f);
        const auto bodyMat = createMat(L"part-body.bammat.json", 0.8f);
        const auto armorMat = createMat(L"part-armor.bammat.json", 0.1f);
        if (!headMat.IsValid() || !bodyMat.IsValid() || !armorMat.IsValid())
        {
            cleanup();
            return Fail("Failed to create materials for linked part test.");
        }

        // 4. 멀티 파트 모델 생성 (Node 0: Head, Node 1: Body)
        ModelCreateDesc modelDesc{};
        modelDesc.Key = L"part-character.bammodel.json";
        modelDesc.Path = L"part-character.bammodel.json";
        modelDesc.Skeleton = skelHandle;
        modelDesc.Meshes = { headMesh, bodyMesh };
        modelDesc.Materials = { headMat, bodyMat };
        modelDesc.MeshMaterialIndices = { 0, 1 };

        Engine::ModelNode headNode;
        headNode.Name = L"Head";
        headNode.SourceNodeKey = L"1:Head";
        headNode.MeshIndices = { 0 };
        headNode.MeshAttachmentKeys = { L"HeadMesh" };

        Engine::ModelNode bodyNode;
        bodyNode.Name = L"Body";
        bodyNode.SourceNodeKey = L"2:Body";
        bodyNode.MeshIndices = { 1 };
        bodyNode.MeshAttachmentKeys = { L"BodyMesh" };

        modelDesc.Nodes = { headNode, bodyNode };

        auto charModel = rm.AddResource<Engine::Model>(modelDesc.Key, Engine::Model::Create(&modelDesc));
        if (!charModel.IsValid() || Engine::IsFailure(rm.SaveToJsonFile(charModel.Get(), modelDesc.Path)))
        {
            cleanup();
            return Fail("Failed to create multi-part character model.");
        }

        // 5. 씬에 인스턴스화
        ScenePtr scene(Engine::Scene::Create());
        Engine::Entity charRoot{};
        if (!scene || scene->InstantiateLinkedModel(charModel, headMat, charRoot) != Engine::EResult::Success || !charRoot)
        {
            cleanup();
            return Fail("Failed to instantiate linked multi-part model.");
        }

        const auto findPart = [](const Engine::Entity& root, const std::wstring& nodeKey, const std::wstring& partKey)
            -> entt::entity
        {
            const auto& reg = root.GetScene()->GetRegistry();
            const auto rootEntity = root.GetEntityHandle();
            const auto* link = reg.try_get<Engine::HierarchyComponent>(rootEntity);
            if (!link) return entt::null;

            // 스켈레탈 모델의 파트 메시는 루트의 직속 자식이다(중간 노드 엔티티 없음).
            for (auto meshEntity : link->children)
            {
                if (!reg.valid(meshEntity)) continue;
                const auto* src = reg.try_get<Engine::ModelSourceComponent>(meshEntity);
                if (src && src->isMeshAttachment && src->sourceNodeKey == nodeKey && src->meshAttachmentKey == partKey)
                    return meshEntity;
            }
            return entt::null;
        };

        const auto headPart = findPart(charRoot, L"1:Head", L"HeadMesh");
        const auto bodyPart = findPart(charRoot, L"2:Body", L"BodyMesh");
        if (headPart == entt::null || bodyPart == entt::null)
        {
            cleanup();
            return Fail("Failed to find head or body parts in instantiated model.");
        }

        auto& world = scene->GetRegistry();
        auto bodyEntity = scene->FindEntity(bodyPart);
        if (!bodyEntity)
        {
            cleanup();
            return Fail("Body entity not found in scene.");
        }

        // 6. 스켈레톤 비호환 메시 교체 시도 -> 반드시 거부(EResult::InvalidArgument)되어야 함!
        if (scene->ReplaceLinkedSkinnedPartMesh(bodyEntity, incompatibleMesh) != Engine::EResult::InvalidArgument)
        {
            cleanup();
            return Fail("ReplaceLinkedSkinnedPartMesh did not reject incompatible skeleton mesh.");
        }

        if (world.get<Engine::SkinnedMeshRendererComponent>(bodyPart).meshHandle != bodyMesh)
        {
            cleanup();
            return Fail("Incompatible mesh replacement modified the existing mesh.");
        }

        // 7. 호환되는 갑옷 메시 및 머티리얼로 교체
        if (scene->ReplaceLinkedSkinnedPartMesh(bodyEntity, armorMesh) != Engine::EResult::Success)
        {
            cleanup();
            return Fail("Failed to replace linked skinned part with compatible armor mesh.");
        }

        auto& bodyRenderer = world.get<Engine::SkinnedMeshRendererComponent>(bodyPart);
        auto& bodySource = world.get<Engine::ModelSourceComponent>(bodyPart);
        if (bodyRenderer.meshHandle != armorMesh || bodySource.useModelMesh)
        {
            cleanup();
            return Fail("Body part mesh or useModelMesh flag was not properly updated.");
        }

        bodyRenderer.materialHandle = armorMat;
        bodySource.useModelMaterial = false;

        const auto rootId = world.get<Engine::IDComponent>(charRoot.GetEntityHandle()).id;

        // Compact instances share the same source asset but keep independent
        // sparse material overrides and model-wide LOD settings across archives.
        const auto makeCompact = [&](const wchar_t* name)
        {
            auto entity = scene->CreateEntity();
            const auto handle = entity.GetEntityHandle();
            world.emplace<Engine::HierarchyComponent>(handle);
            world.emplace<Engine::NameComponent>(handle, name);
            world.emplace<Engine::FlagComponent>(handle, Engine::EEntityFlag::Default);
            world.emplace<Engine::TransformComponent>(handle);
            world.emplace<Engine::WorldTransformComponent>(handle);
            auto& renderer = world.emplace<Engine::ModelRendererComponent>(handle);
            renderer.modelHandle = charModel;
            renderer.fallbackMaterial = headMat;
            return entity;
        };
        const auto compactA = makeCompact(L"CompactOverride");
        const auto compactB = makeCompact(L"CompactInherited");
        const auto compactAId = world.get<Engine::IDComponent>(compactA.GetEntityHandle()).id;
        const auto compactBId = world.get<Engine::IDComponent>(compactB.GetEntityHandle()).id;
        auto& compactRenderer = world.get<Engine::ModelRendererComponent>(compactA.GetEntityHandle());
        compactRenderer.autoLOD = false;
        compactRenderer.lod1ScreenCoverage = 0.35f;
        compactRenderer.lod2ScreenCoverage = 0.12f;
        compactRenderer.lodHysteresisMargin = 0.04f;
        compactRenderer.modelViewLODs.Set(123u, 2);
        if (!compactRenderer.SetMaterialOverride(1u, armorMat))
        {
            cleanup();
            return Fail("Could not author compact per-model material override.");
        }

        // 8. 씬 직렬화 및 역직렬화 (라운드트립 검증)
        archive::JsonArchive sceneArchive;
        if (!scene->WriteArchive(sceneArchive))
        {
            cleanup();
            return Fail("Failed to write scene archive with mesh override.");
        }

        Engine::Scene* loadedRaw = nullptr;
        if (!Engine::Scene::CreateFromArchive(sceneArchive, loadedRaw) || !loadedRaw)
        {
            cleanup();
            return Fail("Failed to load scene from archive with mesh override.");
        }

        ScenePtr loaded(loadedRaw);
        auto loadedRoot = loaded->FindEntityById(rootId);
        if (!loadedRoot)
        {
            cleanup();
            return Fail("Loaded root entity not found.");
        }

        const auto loadedHead = findPart(loadedRoot, L"1:Head", L"HeadMesh");
        const auto loadedBody = findPart(loadedRoot, L"2:Body", L"BodyMesh");
        if (loadedHead == entt::null || loadedBody == entt::null)
        {
            cleanup();
            return Fail("Loaded scene lost part identities.");
        }

        auto& loadedWorld = loaded->GetRegistry();
        const auto loadedCompactA = loaded->FindEntityById(compactAId);
        const auto loadedCompactB = loaded->FindEntityById(compactBId);
        if (!loadedCompactA || !loadedCompactB)
        {
            cleanup();
            return Fail("Compact model roots were lost across scene archive round trip.");
        }
        const auto ca = loadedCompactA.GetEntityHandle(), cb = loadedCompactB.GetEntityHandle();
        auto* loadedCompactRenderer = loadedWorld.try_get<Engine::ModelRendererComponent>(ca);
        auto* inheritedCompactRenderer = loadedWorld.try_get<Engine::ModelRendererComponent>(cb);
        if (!loadedCompactRenderer || !inheritedCompactRenderer ||
            loadedCompactRenderer->modelHandle != charModel || inheritedCompactRenderer->modelHandle != charModel ||
            !loadedWorld.get<Engine::HierarchyComponent>(ca).children.empty() ||
            !loadedWorld.get<Engine::HierarchyComponent>(cb).children.empty() ||
            loadedCompactRenderer->autoLOD || !inheritedCompactRenderer->autoLOD ||
            std::abs(loadedCompactRenderer->lod1ScreenCoverage - 0.35f) > 0.0001f ||
            std::abs(loadedCompactRenderer->lod2ScreenCoverage - 0.12f) > 0.0001f ||
            std::abs(loadedCompactRenderer->lodHysteresisMargin - 0.04f) > 0.0001f ||
            loadedCompactRenderer->modelViewLODs.Get(123u) != 0 ||
            loadedCompactRenderer->ResolveMaterialSlot(1u) != armorMat ||
            inheritedCompactRenderer->ResolveMaterialSlot(1u) != bodyMat)
        {
            cleanup();
            return Fail("Compact hierarchy, LOD properties or material override failed archive round trip.");
        }
        const auto& loadedHeadRenderer = loadedWorld.get<Engine::SkinnedMeshRendererComponent>(loadedHead);
        const auto& loadedHeadSource = loadedWorld.get<Engine::ModelSourceComponent>(loadedHead);
        const auto& loadedBodyRenderer = loadedWorld.get<Engine::SkinnedMeshRendererComponent>(loadedBody);
        const auto& loadedBodySource = loadedWorld.get<Engine::ModelSourceComponent>(loadedBody);

        if (loadedHeadRenderer.meshHandle != headMesh || !loadedHeadSource.useModelMesh ||
            loadedHeadRenderer.materialHandle != headMat || !loadedHeadSource.useModelMaterial)
        {
            cleanup();
            return Fail("Unchanged head part was corrupted across round trip.");
        }

        if (loadedBodyRenderer.meshHandle != armorMesh || loadedBodySource.useModelMesh ||
            loadedBodyRenderer.materialHandle != armorMat || loadedBodySource.useModelMaterial)
        {
            cleanup();
            return Fail("Body part mesh/material overrides were not preserved across round trip.");
        }

        // 9. 원본 모델의 노드/메시 순서를 바꿔 재임포트 시뮬레이션
        ModelCreateDesc reorderedDesc = modelDesc;
        reorderedDesc.Meshes = { bodyMesh, headMesh };
        reorderedDesc.Materials = { bodyMat, headMat };
        reorderedDesc.MeshMaterialIndices = { 0, 1 };

        Engine::ModelNode reorderedHeadNode = headNode;
        reorderedHeadNode.MeshIndices = { 1 };

        Engine::ModelNode reorderedBodyNode = bodyNode;
        reorderedBodyNode.MeshIndices = { 0 };

        reorderedDesc.Key = L"part-character-reordered-temp.bammodel.json";
        reorderedDesc.Path = modelDesc.Path;
        reorderedDesc.Nodes = { reorderedBodyNode, reorderedHeadNode };

        auto tempHandle = rm.AddResource<Engine::Model>(reorderedDesc.Key, Engine::Model::Create(&reorderedDesc));
        if (!tempHandle.IsValid() || Engine::IsFailure(rm.SaveToJsonFile(tempHandle.Get(), modelDesc.Path)))
        {
            if (tempHandle.IsValid()) static_cast<void>(rm.DestroyResource(tempHandle.GetRawHandle()));
            cleanup();
            return Fail("Failed to write reordered model JSON.");
        }
        static_cast<void>(rm.DestroyResource(tempHandle.GetRawHandle()));

        const auto modelResolvedPath = Engine::PlatformPath::ResolveProjectRelative(modelDesc.Path);
        if (Engine::IsFailure(charModel->Reload(modelResolvedPath)))
        {
            cleanup();
            return Fail("Failed to reload reordered character model.");
        }

        bool refreshedChanged = false;
        if (loaded->RefreshLinkedModelParts(loadedRoot, refreshedChanged) != Engine::EResult::Success)
        {
            cleanup();
            return Fail("RefreshLinkedModelParts failed after model reorder.");
        }

        if (loadedWorld.get<Engine::SkinnedMeshRendererComponent>(loadedBody).meshHandle != armorMesh ||
            loadedWorld.get<Engine::ModelSourceComponent>(loadedBody).useModelMesh ||
            loadedWorld.get<Engine::SkinnedMeshRendererComponent>(loadedBody).materialHandle != armorMat ||
            loadedWorld.get<Engine::ModelSourceComponent>(loadedBody).useModelMaterial)
        {
            cleanup();
            return Fail("Body overrides did not survive model node/mesh reordering.");
        }

        if (loadedWorld.get<Engine::SkinnedMeshRendererComponent>(loadedHead).meshHandle != headMesh ||
            !loadedWorld.get<Engine::ModelSourceComponent>(loadedHead).useModelMesh ||
            loadedWorld.get<Engine::SkinnedMeshRendererComponent>(loadedHead).materialHandle != headMat ||
            !loadedWorld.get<Engine::ModelSourceComponent>(loadedHead).useModelMaterial)
        {
            cleanup();
            return Fail("Head identity was corrupted after model node/mesh reordering.");
        }

        // The same shared asset was reloaded with a different slot order.
        // Compact overrides follow the original material identity, not the old index.
        if (loadedCompactRenderer->ResolveMaterialSlot(0u) != armorMat ||
            loadedCompactRenderer->ResolveMaterialSlot(1u) != headMat ||
            inheritedCompactRenderer->ResolveMaterialSlot(0u) != bodyMat ||
            !loadedCompactRenderer->SetMaterialOverride(0u, {}) ||
            loadedCompactRenderer->ResolveMaterialSlot(0u) != bodyMat)
        {
            cleanup();
            return Fail("Compact override was not preserved or reset after source material reordering.");
        }

        // 10. 모델 원본 메시 및 머티리얼로 복원
        auto loadedBodyEntity = loaded->FindEntity(loadedBody);
        if (!loadedBodyEntity)
        {
            cleanup();
            return Fail("Loaded body entity not found for restore.");
        }

        bool restoredMesh = false;
        if (loaded->RestoreLinkedModelPartMesh(loadedBodyEntity, restoredMesh) != Engine::EResult::Success ||
            !restoredMesh || !loadedWorld.get<Engine::ModelSourceComponent>(loadedBody).useModelMesh ||
            loadedWorld.get<Engine::SkinnedMeshRendererComponent>(loadedBody).meshHandle != bodyMesh)
        {
            cleanup();
            return Fail("Failed to restore body part to reordered source model mesh.");
        }

        bool restoredMat = false;
        if (loaded->RestoreLinkedModelPartMaterial(loadedBodyEntity, restoredMat) != Engine::EResult::Success ||
            !restoredMat || !loadedWorld.get<Engine::ModelSourceComponent>(loadedBody).useModelMaterial ||
            loadedWorld.get<Engine::SkinnedMeshRendererComponent>(loadedBody).materialHandle != bodyMat)
        {
            cleanup();
            return Fail("Failed to restore body part to reordered source model material.");
        }

        cleanup();
        return true;
    }

    bool CheckSkinnedMeshRuntimeEquipmentAndTemporaryEffects()
    {
        auto& rm = Engine::ResourceManager::Get();

        const std::wstring cleanupFiles[] = {
            L"runtime-effect-skel.bamskel.json", L"runtime-iron.bammesh.json",
            L"runtime-leather.bammesh.json", L"runtime-incompatible.bammesh.json",
            L"runtime-shared.bammat.json", L"runtime-special.bammat.json"
        };
        const auto cleanup = [&cleanupFiles]()
        {
            for (const auto& path : cleanupFiles)
            {
                std::error_code ec;
                std::filesystem::remove(path, ec);
                std::filesystem::remove(Engine::PlatformPath::ResolveProjectRelative(path), ec);
            }
        };
        cleanup();

        // 1. 스켈레톤 준비
        SkeletonCreateDesc skelDesc{};
        skelDesc.Key = L"runtime-effect-skel.bamskel.json";
        skelDesc.Path = L"runtime-effect-skel.bamskel.json";
        Bone rootBone{};
        rootBone.Name = L"RootBone";
        rootBone.ParentIndex = -1;
        skelDesc.Bones.push_back(rootBone);
        const uint64 skinSignature = Engine::Skeleton::ComputeSkinBindingSignature(skelDesc.Bones);
        auto skelHandle = rm.AddResource<Engine::Skeleton>(skelDesc.Key, Engine::Skeleton::Create(&skelDesc));
        if (!skelHandle.IsValid())
        {
            cleanup();
            return Fail("Failed to create skeleton for runtime effect test.");
        }

        // 2. 메시 생성
        Engine::VertexPosition positions[3] = {
            { { 0.0f, 0.0f, 0.0f } }, { { 1.0f, 0.0f, 0.0f } }, { { 0.0f, 1.0f, 0.0f } }
        };
        Engine::VertexSkinData skinData[3] = {
            { { 0, 0, 0, 0 }, { 1.0f, 0.0f, 0.0f, 0.0f } },
            { { 0, 0, 0, 0 }, { 1.0f, 0.0f, 0.0f, 0.0f } },
            { { 0, 0, 0, 0 }, { 1.0f, 0.0f, 0.0f, 0.0f } }
        };
        uint32 indices[3] = { 0, 1, 2 };

        const auto createMesh = [&](const std::wstring& key, uint64 signature, bool withSkin)
            -> Engine::ResourceHandle<Engine::Mesh>
        {
            MeshCreateDesc desc{};
            desc.Key = key;
            desc.Path = key;
            desc.Streams[(uint32)Engine::EMeshStream::Position] = { positions, 3, sizeof(Engine::VertexPosition) };
            if (withSkin)
                desc.Streams[(uint32)Engine::EMeshStream::SkinData] = { skinData, 3, sizeof(Engine::VertexSkinData) };
            desc.IndexData = indices;
            desc.IndexCount = 3;
            desc.IndexStride = sizeof(uint32);
            desc.SkinBindingSignature = signature;
            auto handle = rm.AddResource<Engine::Mesh>(desc.Key, Engine::Mesh::Create(&desc));
            if (handle.IsValid())
                rm.SaveToJsonFile(handle.Get(), key);
            return handle;
        };

        const auto ironMesh = createMesh(L"runtime-iron.bammesh.json", skinSignature, true);
        const auto leatherMesh = createMesh(L"runtime-leather.bammesh.json", skinSignature, true);
        const auto incompatibleMesh = createMesh(L"runtime-incompatible.bammesh.json", skinSignature + 888, true);
        if (!ironMesh.IsValid() || !leatherMesh.IsValid() || !incompatibleMesh.IsValid())
        {
            cleanup();
            return Fail("Failed to create meshes for runtime effect test.");
        }

        // 3. 머티리얼 생성 (공유 머티리얼 및 전용 머티리얼)
        Engine::MaterialDesc matDesc{};
        matDesc.CullMode = Engine::ECullMode::None;
        const auto createMat = [&](const std::wstring& key, float roughness)
            -> Engine::ResourceHandle<Engine::Material>
        {
            matDesc.Key = key;
            matDesc.Path = key;
            auto handle = rm.AddResource<Engine::Material>(matDesc.Key, Engine::Material::Create(&matDesc));
            if (handle.IsValid())
            {
                handle->SetFloat("Roughness", roughness);
                rm.SaveToJsonFile(handle.Get(), key);
            }
            return handle;
        };

        const auto sharedMat = createMat(L"runtime-shared.bammat.json", 0.5f);
        const auto specialMat = createMat(L"runtime-special.bammat.json", 0.8f);
        if (!sharedMat.IsValid() || !specialMat.IsValid())
        {
            cleanup();
            return Fail("Failed to create materials for runtime effect test.");
        }

        // 4. 씬에 같은 머티리얼을 공유하는 두 캐릭터 엔티티 생성
        ScenePtr scene(Engine::Scene::Create());
        auto& world = scene->GetRegistry();

        const auto entityA = AddSpatialEntity(*scene, 201, L"CharacterA", { 0.0f, 0.0f, 0.0f });
        auto& compA = world.emplace<Engine::SkinnedMeshRendererComponent>(entityA);
        compA.meshHandle = ironMesh;
        compA.materialHandle = sharedMat;
        compA.skeletonHandle = skelHandle;

        const auto entityB = AddSpatialEntity(*scene, 202, L"CharacterB", { 2.0f, 0.0f, 0.0f });
        auto& compB = world.emplace<Engine::SkinnedMeshRendererComponent>(entityB);
        compB.meshHandle = ironMesh;
        compB.materialHandle = sharedMat;
        compB.skeletonHandle = skelHandle;

        // 5. 초기 상태 검증: 둘 다 기본 철갑옷과 공유 머티리얼, 발광값 0
        Engine::Mesh* meshA = nullptr;
        Engine::MaterialInterface* matA = nullptr;
        Engine::MaterialConstants constA{};
        compA.ResolveRenderState(meshA, matA, constA);

        Engine::Mesh* meshB = nullptr;
        Engine::MaterialInterface* matB = nullptr;
        Engine::MaterialConstants constB{};
        compB.ResolveRenderState(meshB, matB, constB);

        if (meshA != ironMesh.Get() || matA != sharedMat.Get() || constA.emissiveColor != glm::vec3(0.0f) ||
            meshB != ironMesh.Get() || matB != sharedMat.Get() || constB.emissiveColor != glm::vec3(0.0f))
        {
            cleanup();
            return Fail("Initial state of shared material characters was incorrect.");
        }

        // 6. 캐릭터 A에만 피격 발광 적용 (Red 발광, duration 1.0초, requestId 101)
        Engine::SkinnedMaterialParameterOverride hitEffect{};
        hitEffect.emissiveColor = glm::vec3(2.0f, 0.0f, 0.0f);
        compA.ApplyParameterOverride(hitEffect, 1.0f, 101);

        compA.ResolveRenderState(meshA, matA, constA);
        compB.ResolveRenderState(meshB, matB, constB);

        // A만 발광하고 B는 영향을 받지 않아야 함! (독립성 검증)
        if (constA.emissiveColor != glm::vec3(2.0f, 0.0f, 0.0f) || constB.emissiveColor != glm::vec3(0.0f))
        {
            cleanup();
            return Fail("Hit effect contaminated shared material instance across characters.");
        }

        // 7. 발광 도중 캐릭터 A의 런타임 갑옷 교체
        // 7-a. 스켈레톤 비호환 메시 장착 시도 -> 거부 확인
        if (compA.EquipRuntimeMesh(incompatibleMesh) != Engine::EResult::InvalidArgument ||
            compA.runtimeEquipment.isEquipped)
        {
            cleanup();
            return Fail("EquipRuntimeMesh accepted incompatible skeleton mesh.");
        }

        // 7-b. 호환 가죽갑옷으로 장착 교체
        if (compA.EquipRuntimeMesh(leatherMesh, specialMat) != Engine::EResult::Success ||
            !compA.runtimeEquipment.isEquipped)
        {
            cleanup();
            return Fail("EquipRuntimeMesh failed to equip compatible armor mesh.");
        }

        compA.ResolveRenderState(meshA, matA, constA);
        // 가죽갑옷과 전용 머티리얼로 교체되었으나, 피격 발광 효과는 그대로 유지되어야 함!
        if (meshA != leatherMesh.Get() || matA != specialMat.Get() ||
            constA.emissiveColor != glm::vec3(2.0f, 0.0f, 0.0f))
        {
            cleanup();
            return Fail("Armor replacement during hit effect did not preserve ongoing effect.");
        }

        // 8. 연속 피격 및 만료 타이머/요청 ID 갱신 검증
        compA.UpdateTemporaryEffects(0.5f);
        if (!compA.temporaryEffect.isActive || compA.temporaryEffect.remainingTime > 0.6f)
        {
            cleanup();
            return Fail("UpdateTemporaryEffects did not progress remaining time.");
        }

        // 새 피격 도착으로 만료 시각 1.0초 리셋 및 ID 102 갱신
        compA.ApplyParameterOverride(hitEffect, 1.0f, 102);
        if (compA.temporaryEffect.requestId != 102 || compA.temporaryEffect.remainingTime != 1.0f)
        {
            cleanup();
            return Fail("Consecutive hit effect did not renew expiration timer or requestId.");
        }

        // 이전 요청 ID(101)로 해제 시도 -> ID 불일치로 해제되지 않아야 함!
        compA.ClearTemporaryEffect(101);
        if (!compA.temporaryEffect.isActive)
        {
            cleanup();
            return Fail("Obsolete requestId prematurely cleared the renewed temporary effect.");
        }

        // 9. 피격 효과 만료 -> 발광은 꺼지고 새 갑옷(가죽갑옷)은 그대로 유지!
        compA.UpdateTemporaryEffects(1.5f);
        if (compA.temporaryEffect.isActive)
        {
            cleanup();
            return Fail("Temporary effect did not expire after duration elapsed.");
        }

        compA.ResolveRenderState(meshA, matA, constA);
        compB.ResolveRenderState(meshB, matB, constB);

        if (meshA != leatherMesh.Get() || matA != specialMat.Get() ||
            constA.emissiveColor != glm::vec3(0.0f))
        {
            cleanup();
            return Fail("New armor was not preserved after hit effect ended.");
        }

        if (meshB != ironMesh.Get() || matB != sharedMat.Get() || constB.emissiveColor != glm::vec3(0.0f))
        {
            cleanup();
            return Fail("Character B state was corrupted by Character A lifecycle.");
        }

        // 10. 씬 직렬화/역직렬화 후 수명 분리 검증 (런타임 장비는 씬에 저장되지 않아야 함)
        archive::JsonArchive runtimeArchive;
        if (!scene->WriteArchive(runtimeArchive))
        {
            cleanup();
            return Fail("Failed to write scene archive with runtime equipment.");
        }

        Engine::Scene* reloadedRaw = nullptr;
        if (!Engine::Scene::CreateFromArchive(runtimeArchive, reloadedRaw) || !reloadedRaw)
        {
            cleanup();
            return Fail("Failed to reload scene with runtime equipment.");
        }

        ScenePtr reloaded(reloadedRaw);
        auto reloadedActorA = reloaded->FindEntityById(201);
        if (!reloadedActorA)
        {
            cleanup();
            return Fail("Reloaded actor A not found.");
        }

        const auto& reloadedCompA = reloaded->GetRegistry().get<Engine::SkinnedMeshRendererComponent>(
            reloadedActorA.GetEntityHandle());
        if (reloadedCompA.meshHandle != ironMesh || reloadedCompA.materialHandle != sharedMat ||
            reloadedCompA.runtimeEquipment.isEquipped || reloadedCompA.temporaryEffect.isActive)
        {
            cleanup();
            return Fail("Runtime equipment or temporary effect leaked into saved scene.");
        }

        cleanup();
        return true;
    }

    bool CheckEntityReferenceSerializationAndPrefabIndependence()
    {
        // 1. Scene round-trip remaps reflected entt::entity fields to the restored entity handles.
        {
            ScenePtr scene(Engine::Scene::Create());
            if (!scene)
                return Fail("Failed to create scene for entity reference round-trip test.");

            const auto rootHandle = AddSpatialEntity(*scene, 100ULL, L"CameraRig", {});
            const auto childHandle = AddSpatialEntity(*scene, 101ULL, L"FollowTarget", {});
            auto root = scene->FindEntity(rootHandle);
            auto child = scene->FindEntity(childHandle);
            if (!root || !child || scene->ReparentEntity(child, root) != Engine::EntityReparentResult::Success)
                return Fail("Failed to set up hierarchy for entity reference round-trip test.");

            auto& world = scene->GetRegistry();
            auto& arm = world.emplace<Engine::SpringArmComponent>(rootHandle);
            arm.TargetEntity = childHandle;
            arm.TargetArmLength = 5.0f;

            archive::JsonArchive sceneArchive;
            if (!scene->WriteArchive(sceneArchive))
                return Fail("Failed to write scene archive with SpringArmComponent::TargetEntity.");

            Engine::Scene* reloadedRaw = nullptr;
            if (!Engine::Scene::CreateFromArchive(sceneArchive, reloadedRaw) || !reloadedRaw)
                return Fail("Failed to reload scene with SpringArmComponent::TargetEntity.");

            ScenePtr reloadedScene(reloadedRaw);
            auto reloadedRoot = reloadedScene->FindEntityById(100ULL);
            auto reloadedChild = reloadedScene->FindEntityById(101ULL);
            if (!reloadedRoot || !reloadedChild)
                return Fail("Reloaded entities not found by persistent ID.");

            const auto& reloadedArm = reloadedScene->GetRegistry().get<Engine::SpringArmComponent>(reloadedRoot.GetEntityHandle());
            if (reloadedArm.TargetEntity != reloadedChild.GetEntityHandle())
                return Fail("Scene round-trip did not remap SpringArmComponent::TargetEntity to the restored entity handle.");

            if (reloadedArm.TargetEntity == childHandle && childHandle != reloadedChild.GetEntityHandle())
                return Fail("Scene round-trip leaked old runtime entity handle instead of remapping.");
        }

        // 2. Instantiating the same prefab twice produces two independent internal entt::entity references
        // pointing to each instance's own child entity (not colliding with the first instance!).
        {
            ScenePtr authoringScene(Engine::Scene::Create());
            if (!authoringScene)
                return Fail("Failed to create authoring scene for prefab independence test.");

            const auto prefabRootHandle = AddSpatialEntity(*authoringScene, 1ULL, L"PrefabRoot", {});
            const auto prefabChildHandle = AddSpatialEntity(*authoringScene, 2ULL, L"PrefabFollowTarget", {});
            const auto outsideHandle = AddSpatialEntity(*authoringScene, 99ULL, L"OutsideEntity", {});
            auto pRoot = authoringScene->FindEntity(prefabRootHandle);
            auto pChild = authoringScene->FindEntity(prefabChildHandle);
            if (!pRoot || !pChild || authoringScene->ReparentEntity(pChild, pRoot) != Engine::EntityReparentResult::Success)
                return Fail("Failed to set up hierarchy for prefab authoring.");

            auto& authWorld = authoringScene->GetRegistry();
            auto& pArm = authWorld.emplace<Engine::SpringArmComponent>(prefabRootHandle);
            pArm.TargetEntity = prefabChildHandle;
            pArm.TargetArmLength = 4.0f;

            // Outside entity arm referencing the child (to verify out-of-subtree becomes null)
            auto& outsideArm = authWorld.emplace<Engine::SpringArmComponent>(outsideHandle);
            outsideArm.TargetEntity = prefabChildHandle;

            archive::JsonArchive prefabArchive;
            if (!authoringScene->WritePrefabArchive(prefabArchive, pRoot))
                return Fail("Failed to write prefab archive with internal entity reference.");

            ScenePtr liveScene(Engine::Scene::Create());
            if (!liveScene)
                return Fail("Failed to create live scene for prefab instantiation test.");

            // Create some unrelated entities first so entity handle IDs are non-zero / shifted
            AddSpatialEntity(*liveScene, 10ULL, L"Dummy1", {});
            AddSpatialEntity(*liveScene, 20ULL, L"Dummy2", {});

            // Instance 1
            Engine::Entity inst1Root{};
            if (!liveScene->InstantiatePrefabArchive(prefabArchive, inst1Root, Engine::Entity::Null()) || !inst1Root)
                return Fail("Failed to instantiate prefab instance 1.");

            const auto inst1RootHandle = inst1Root.GetEntityHandle();
            const auto& inst1Hierarchy = liveScene->GetRegistry().get<Engine::HierarchyComponent>(inst1RootHandle);
            if (inst1Hierarchy.children.empty())
                return Fail("Prefab instance 1 has no children.");
            const auto inst1ChildHandle = inst1Hierarchy.children[0];

            const auto& inst1Arm = liveScene->GetRegistry().get<Engine::SpringArmComponent>(inst1RootHandle);
            if (inst1Arm.TargetEntity != inst1ChildHandle)
                return Fail("Prefab instance 1 SpringArmComponent::TargetEntity was not remapped to instance 1's child.");

            // Instance 2
            Engine::Entity inst2Root{};
            if (!liveScene->InstantiatePrefabArchive(prefabArchive, inst2Root, Engine::Entity::Null()) || !inst2Root)
                return Fail("Failed to instantiate prefab instance 2.");

            const auto inst2RootHandle = inst2Root.GetEntityHandle();
            const auto& inst2Hierarchy = liveScene->GetRegistry().get<Engine::HierarchyComponent>(inst2RootHandle);
            if (inst2Hierarchy.children.empty())
                return Fail("Prefab instance 2 has no children.");
            const auto inst2ChildHandle = inst2Hierarchy.children[0];

            const auto& inst2Arm = liveScene->GetRegistry().get<Engine::SpringArmComponent>(inst2RootHandle);
            if (inst2Arm.TargetEntity != inst2ChildHandle)
                return Fail("Prefab instance 2 SpringArmComponent::TargetEntity was not remapped to instance 2's child.");

            // CRITICAL CHECK: The two instances must point to their OWN children, not each other's!
            if (inst1Arm.TargetEntity == inst2Arm.TargetEntity)
                return Fail("Prefab instance 1 and 2 collided! Both point to the same entity reference.");

            if (inst1Arm.TargetEntity != inst1ChildHandle || inst2Arm.TargetEntity != inst2ChildHandle)
                return Fail("Prefab instances do not independently reference their own children.");

            if (inst1Arm.TargetEntity == prefabChildHandle || inst2Arm.TargetEntity == prefabChildHandle)
                return Fail("Prefab instances leaked authoring/staging entity handles.");
        }

        return true;
    }

    bool CheckMissingResourceStrictAndLenientRecovery()
    {
        constexpr uint64 brokenEntityId = 7777ULL;
        const std::wstring missingUri = L"Project://Assets/Missing/GhostMesh.bammesh.json";
        const std::string brokenSceneJson = SceneJson(
            EntityJson(brokenEntityId,
                R"({"Type":"Engine::StaticMeshRendererComponent","Data":{)"
                R"("meshHandle":{"Null":false,"AssetKey":"Project://Assets/Missing/GhostMesh.bammesh.json",)"
                R"("AssetPath":"Project://Assets/Missing/GhostMesh.bammesh.json"},)"
                R"("materialHandle":{"Null":true},"castShadow":true,"receiveDecals":true}},)"
                R"({"Type":"Engine::NameComponent","Data":{"name":"BrokenMeshEntity"}})"));

        // 1. Default strict mode must reject missing resource references with InvalidValue.
        {
            archive::JsonArchive strictReader;
            if (!strictReader.Decode(brokenSceneJson))
                return Fail("Missing-resource strict test JSON could not be decoded.");
            Engine::Scene* strictOutput = nullptr;
            const auto strictResult = Engine::Scene::CreateFromArchive(strictReader, strictOutput);
            ScenePtr strictCleanup(strictOutput);
            if (strictResult || strictResult.Code != archive::ArchiveErrorCode::InvalidValue || strictOutput != nullptr)
                return Fail("Strict mode unexpectedly loaded a scene with a missing resource reference.");
        }

        // 2. Lenient recovery mode must tolerate the missing resource as an empty handle and collect entry metadata.
        {
            archive::JsonArchive lenientReader;
            if (!lenientReader.Decode(brokenSceneJson))
                return Fail("Missing-resource lenient test JSON could not be decoded.");

            Engine::MissingResourceRecoveryContext recovery;
            Engine::Scene* lenientOutput = nullptr;
            archive::ArchiveResult lenientResult;
            {
                Engine::MissingResourceRecoveryScope scope(&recovery);
                lenientResult = Engine::Scene::CreateFromArchive(lenientReader, lenientOutput);
            }
            ScenePtr restored(lenientOutput);
            if (!lenientResult || restored == nullptr)
                return Fail("Lenient recovery mode failed to load a scene with a missing resource reference.");

            auto restoredEntity = restored->FindEntityById(brokenEntityId);
            if (!restoredEntity)
                return Fail("Lenient recovery mode lost the entity with a missing resource.");

            const auto* meshComp = restored->GetRegistry().try_get<Engine::StaticMeshRendererComponent>(
                restoredEntity.GetEntityHandle());
            if (meshComp == nullptr || meshComp->meshHandle.IsValid())
                return Fail("Lenient recovery mode did not clear the missing mesh handle to empty.");

            if (recovery.Entries.size() != 1)
                return Fail("Lenient recovery mode did not collect the expected missing resource entry count.");

            const auto& entry = recovery.Entries[0];
            if (entry.EntityPersistentId != brokenEntityId ||
                entry.EntityName != L"BrokenMeshEntity" ||
                entry.ComponentType != "Engine::StaticMeshRendererComponent" ||
                entry.PropertyName != "meshHandle" ||
                entry.ExpectedResourceType != "Engine::Mesh" ||
                entry.AssetKey != missingUri ||
                entry.AssetPath != missingUri)
                return Fail("Collected MissingResourceEntry metadata did not match expected values.");
        }

        // 3. After scope exit, strict mode must be active again.
        if (Engine::MissingResourceRecoveryContext::GetActiveContext() != nullptr)
            return Fail("MissingResourceRecoveryScope did not restore the previous context.");
        {
            archive::JsonArchive strictAgainReader;
            if (!strictAgainReader.Decode(brokenSceneJson))
                return Fail("Post-scope strict test JSON could not be decoded.");
            Engine::Scene* strictAgainOutput = nullptr;
            const auto strictAgainResult = Engine::Scene::CreateFromArchive(strictAgainReader, strictAgainOutput);
            ScenePtr strictAgainCleanup(strictAgainOutput);
            if (strictAgainResult || strictAgainResult.Code != archive::ArchiveErrorCode::InvalidValue || strictAgainOutput != nullptr)
                return Fail("Strict mode was not restored after MissingResourceRecoveryScope exited.");
        }

        return true;
    }

    bool CheckManifestAssetIdResolver()
    {
        Engine::AssetId graphId, missingId;
        if (!Engine::AssetId::TryParse("e23e4567-e89b-42d3-a456-426614174000", graphId) ||
            !Engine::AssetId::TryParse("f23e4567-e89b-42d3-a456-426614174000", missingId))
            return Fail("Manifest resolver test IDs did not parse.");

        const std::wstring oldPath = L"Project://Assets/Graphs/Old.bamgraph.json";
        const std::wstring newPath = L"Project://Assets/Graphs/Moved.bamgraph.json";

        Engine::ManifestAssetIdResolver manifest;
        std::wstring outUri;
        if (manifest.FindPath(graphId, outUri) != Engine::AssetIdLookup::NotReady)
            return Fail("Unloaded ManifestAssetIdResolver did not report NotReady.");

        const std::vector<Engine::ManifestAssetIdEntry> initialEntries{
            { graphId.ToString(), Engine::Unicode::WideToUtf8(oldPath) }
        };
        std::string initialJson;
        if (!Engine::ManifestAssetIdResolver::EncodeJson(initialEntries, initialJson) ||
            !manifest.LoadFromJson(initialJson) || !manifest.IsLoaded() || manifest.EntryCount() != 1)
            return Fail("ManifestAssetIdResolver failed to encode or load initial entries.");

        struct ResolverScope
        {
            Engine::IAssetIdResolver* Previous = Engine::GetAssetIdResolver();
            explicit ResolverScope(Engine::IAssetIdResolver* r) { Engine::SetAssetIdResolver(r); }
            ~ResolverScope() { Engine::SetAssetIdResolver(Previous); }
        } resolverScope(&manifest);

        ScenePtr source = MakeScene();
        const auto entity = source->FindEntityById(FirstChildId).GetEntityHandle();
        source->GetRegistry().emplace<Engine::GraphBindingComponent>(entity).graphFile = oldPath;
        archive::JsonArchive writer;
        std::string sceneJson;
        if (!source->WriteArchive(writer) || !writer.Encode(sceneJson))
            return Fail("Could not serialize scene for ManifestAssetIdResolver test.");

        // Simulate Client package where the asset moved to newPath without rewriting the scene.
        const std::vector<Engine::ManifestAssetIdEntry> movedEntries{
            { graphId.ToString(), Engine::Unicode::WideToUtf8(newPath) }
        };
        std::string movedJson;
        if (!Engine::ManifestAssetIdResolver::EncodeJson(movedEntries, movedJson) ||
            !manifest.LoadFromJson(movedJson))
            return Fail("ManifestAssetIdResolver failed to reload moved manifest.");

        archive::JsonArchive reader;
        Scene* loadedRaw = nullptr;
        if (!reader.Decode(sceneJson) || !Engine::Scene::CreateFromArchive(reader, loadedRaw))
            return Fail("Scene failed to load using ManifestAssetIdResolver.");
        ScenePtr loaded(loadedRaw);
        const auto loadedEntity = loaded->FindEntityById(FirstChildId);
        if (!loadedEntity ||
            loaded->GetRegistry().get<Engine::GraphBindingComponent>(loadedEntity.GetEntityHandle()).graphFile != newPath)
            return Fail("ManifestAssetIdResolver did not resolve stale hint to moved URI.");

        if (manifest.FindPath(missingId, outUri) != Engine::AssetIdLookup::NotFound)
            return Fail("ManifestAssetIdResolver did not report NotFound for unknown ID.");

        const std::vector<Engine::ManifestAssetIdEntry> duplicateEntries{
            { graphId.ToString(), Engine::Unicode::WideToUtf8(oldPath) },
            { graphId.ToString(), Engine::Unicode::WideToUtf8(newPath) }
        };
        std::string duplicateJson;
        if (!Engine::ManifestAssetIdResolver::EncodeJson(duplicateEntries, duplicateJson) ||
            !manifest.LoadFromJson(duplicateJson) ||
            manifest.FindPath(graphId, outUri) != Engine::AssetIdLookup::Ambiguous)
            return Fail("ManifestAssetIdResolver did not flag duplicate asset ID as Ambiguous.");

        archive::JsonArchive rejectedReader;
        Scene* rejectedRaw = nullptr;
        if (!rejectedReader.Decode(sceneJson) || Engine::Scene::CreateFromArchive(rejectedReader, rejectedRaw) ||
            rejectedRaw != nullptr)
            return Fail("Scene load succeeded despite Ambiguous ID in ManifestAssetIdResolver.");

        return true;
    }
}

int main()
{
    RegistryScope scope;

    if (Engine::ReflectionRegistry::Create() == nullptr ||
        Engine::ResourceManager::Create() == nullptr ||
        Engine::SceneManager::Create() == nullptr)
    {
        Fail("Registry, resource manager, or scene manager initialization failed.");
        return 1;
    }

    const auto run = [](const char* name, auto&& check) -> bool
        {
            std::cerr << "[RUN] " << name << std::endl;

            const bool result = check();

            std::cerr << (result ? "[PASS] " : "[FAIL] ")
                << name << std::endl;

            return result;
        };

    if (!run("JsonRoundTrip", [] {
        return CheckFileRoundTrip<archive::JsonArchive>(L"round-trip.json");
        })) return 1;

    if (!run("BeveRoundTrip", [] {
        return CheckFileRoundTrip<archive::BeveArchive>(L"round-trip.beve");
        })) return 1;

    if (!run("ModernJsonRoundTrip", [] {
        return CheckModernComponentsRoundTrip<archive::JsonArchive>(L"round-trip-modern.json");
        })) return 1;

    if (!run("ModernBeveRoundTrip", [] {
        return CheckModernComponentsRoundTrip<archive::BeveArchive>(L"round-trip-modern.beve");
        })) return 1;

    if (!run("CheckManagerAndWriteFailure", CheckManagerAndWriteFailure)) return 1;
    if (!run("CheckLegacySkyCloudMigration", CheckLegacySkyCloudMigration)) return 1;
    if (!run("CheckSkyIblArchive", CheckSkyIblArchive)) return 1;
    if (!run("CheckEmptyScene", CheckEmptyScene)) return 1;
    if (!run("CheckEntityComponentAccess", CheckEntityComponentAccess)) return 1;
    if (!run("CheckHierarchyDepthAndIds", CheckHierarchyDepthAndIds)) return 1;
    if (!run("CheckResourceRuntimeVersion", CheckResourceRuntimeVersion)) return 1;
    if (!run("CheckShaderBinaryPaths", CheckShaderBinaryPaths)) return 1;
    if (!run("CheckShaderBinaryPathIdRemap", CheckShaderBinaryPathIdRemap)) return 1;
    if (!run("CheckMeshArchiveValidation", CheckMeshArchiveValidation)) return 1;
    if (!run("CheckDirectGraphPathIdRemap", CheckDirectGraphPathIdRemap)) return 1;
    if (!run("CheckMaterialShaderGraphPathIdRemap", CheckMaterialShaderGraphPathIdRemap)) return 1;
    if (!run("CheckAnimatorControllerPathIdRemap", CheckAnimatorControllerPathIdRemap)) return 1;
    if (!run("CheckActionTimelinePathIdRemap", CheckActionTimelinePathIdRemap)) return 1;
    if (!run("CheckPrefabInstancePathIdRemap", CheckPrefabInstancePathIdRemap)) return 1;
    if (!run("CheckActionTimelineAssetPathIdRemap", CheckActionTimelineAssetPathIdRemap)) return 1;
    if (!run("CheckNativeScriptAndTerrainPathIdRemap", CheckNativeScriptAndTerrainPathIdRemap)) return 1;
    if (!run("CheckResourceReferenceReading", CheckResourceReferenceReading)) return 1;
    if (!run("CheckRejectedResourceReferenceDocuments", CheckRejectedResourceReferenceDocuments)) return 1;
    if (!run("CheckResourcesAndHandlesRoundTrip", CheckResourcesAndHandlesRoundTrip)) return 1;
    if (!run("CheckMeshHandlePrefersMatchingAssetId", CheckMeshHandlePrefersMatchingAssetId)) return 1;
    if (!run("CheckLinkedModelPartMeshOverrideAndReimportRoundTrip", CheckLinkedModelPartMeshOverrideAndReimportRoundTrip)) return 1;
    if (!run("CheckSkinnedMeshRuntimeEquipmentAndTemporaryEffects", CheckSkinnedMeshRuntimeEquipmentAndTemporaryEffects)) return 1;
    if (!run("CheckPrefabRoundTrip", CheckPrefabRoundTrip)) return 1;
    if (!run("CheckEntityReferenceSerializationAndPrefabIndependence", CheckEntityReferenceSerializationAndPrefabIndependence)) return 1;
    if (!run("CheckExternalEntityReferenceCount", CheckExternalEntityReferenceCount)) return 1;
    if (!run("CheckNestedSceneEntityReferences", CheckNestedSceneEntityReferences)) return 1;
    if (!run("CheckDisabledPickingSource", CheckDisabledPickingSource)) return 1;
    if (!run("CheckMissingResourceStrictAndLenientRecovery", CheckMissingResourceStrictAndLenientRecovery)) return 1;
    if (!run("CheckManifestAssetIdResolver", CheckManifestAssetIdResolver)) return 1;

    if (!run("TransitionSessionShutdown", [] {
        auto* transition = Engine::SceneTransitionManager::Create();
        if (!transition || transition->TransitionToScene("pending.bamscene.json") != Engine::EResult::Success)
            return Fail("Could not schedule a transition before shutdown.");
        Engine::SceneManager::Destroy();
        return !Engine::SceneTransitionManager::IsCreated() || Fail("Transition survived scene manager shutdown.");
    })) return 1;

    std::cout << "All SceneArchiveCheck tests passed." << std::endl;

    return 0;
}
