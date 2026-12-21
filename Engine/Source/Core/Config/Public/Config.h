#pragma once

#include <reflection/Annotations.h>
#include <cstdint>
#include <string>
#include <vector>

namespace Engine
{
    STRUCT()
        struct ProjectSettings
    {
        static constexpr std::uint32_t CurrentSchemaVersion = 1;
        static constexpr const char* DefaultStartupManifestPath = "Engine://Config/Startup/StartupManifest.json";

        PROPERTY()
        std::uint32_t SchemaVersion = CurrentSchemaVersion;

        PROPERTY(META("Optional", true))
        std::string ProjectName = "Untitled";

        PROPERTY(META("Optional", true))
        std::string WindowTitle;

        PROPERTY(META("Optional", true))
        std::string AssetDirectory = "Assets";

        PROPERTY(META("Optional", true))
        std::string EngineResourceDirectory = "Engine/Resources";

        PROPERTY(META("Optional", true))
        std::string StartupManifestPath = DefaultStartupManifestPath;

        PROPERTY(META("Optional", true))
        std::vector<std::string> RuntimeAssets;

        PROPERTY(META("Optional", true))
        std::string StartupScenePath = "Scenes/RaytracingScene.bamscene.json";

        PROPERTY(META("Optional", true))
        std::string RequiredGameplayActionsScene;

        PROPERTY(META("Optional", true))
        std::vector<std::string> RequiredGameplayActions;

        PROPERTY(META("Optional", true))
        std::string RenderPipelineProfilePath;

        // 레이트레이싱 그림자: 0 조명 설정 따름, 1 켜기, 2 끄기 (Engine::ERaytracedShadowMode)
        PROPERTY(META("Optional", true))
        std::int32_t RaytracedShadowMode = 0;

        // 레이트레이싱 반사: 0·2 끄기, 1 켜기 (Engine::ERaytracedShadowMode)
        PROPERTY(META("Optional", true))
        std::int32_t RaytracedReflectionMode = 0;

        // 기존 저장 키. 안티앨리어싱: 0 기본(끄기), 1 TAA, 2 끄기, 3 FXAA.
        PROPERTY(META("Optional", true))
        std::int32_t TemporalAAMode = 0;

        // 앰비언트 오클루전: 0·1 끄기, 2 화면 공간, 3 레이트레이싱(쓸 수 없으면 화면 공간) (Engine::EAmbientOcclusionMode)
        PROPERTY(META("Optional", true))
        std::int32_t AmbientOcclusionMode = 0;
        // 프로브 GI: 0·2 끄기, 1 켜기 (Engine::ERaytracedShadowMode)
        PROPERTY(META("Optional", true))
        std::int32_t ProbeGIMode = 0;

        // PhysicsFixedHz == 0 preserves the legacy host loop and solver settings.
        PROPERTY(META("Optional", true))
        std::int32_t PhysicsFixedHz = 0;
        PROPERTY(META("Optional", true))
        std::int32_t PhysicsMaxSubSteps = 8;
        PROPERTY(META("Optional", true))
        std::int32_t JoltCollisionSteps = 1;
        PROPERTY(META("Optional", true))
        std::int32_t JoltVelocityIterations = 10;
        PROPERTY(META("Optional", true))
        std::int32_t JoltPositionIterations = 2;

        // 스트리밍하는 메시와 텍스처의 GPU 메모리 한도(MB)
        PROPERTY(META("Optional", true))
        std::int32_t ResourceStreamingBudgetMB = 512;

        PROPERTY(META("Optional", true))
        std::string ShaderSourceDirectory = "Engine/Resources/Shader/hlsl";

        // 메시→파티클 변환 예산: 변환 하나(캐릭터 한 명)의 표면 입자 상한과 동시에 진행할 수 있는 변환 수. 0이면 제한 없음
        PROPERTY(META("Optional", true))
        std::int32_t MeshToParticlesMaxParticles = 20000;
        PROPERTY(META("Optional", true))
        std::int32_t MeshToParticlesMaxConcurrent = 8;

        // 파티클 규모 예산: 씬 전체 CPU 입자 상한(넘으면 새 방출을 멈춘다)과 시뮬레이션 거리(m, 모든 카메라에서 이보다 먼 반복 이펙트는 멈춘다). 0이면 제한 없음
        PROPERTY(META("Optional", true))
        std::int32_t ParticleMaxCpuParticles = 50000;
        PROPERTY(META("Optional", true))
        std::int32_t ParticleSimulationDistance = 0;
    };
}
