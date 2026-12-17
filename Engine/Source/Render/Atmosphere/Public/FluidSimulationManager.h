#pragma once

#include "Engine_API.h"
#include "FluidSmokeVolumeComponent.h"

#include <entt/entity/registry.hpp>
#include <array>
#include <unordered_map>
#include <vector>

namespace Engine
{
    class RHI;
    class RHIPipeline;
    class RHISampler;
    class RHITexture;

    inline constexpr uint32 MAX_FLUID_INTERACTORS = 8u;

    struct FluidInteractorData
    {
        vec4 LocalPositionAndRadius{ 0.0f };   // xyz: 볼륨 로컬 위치, w: 로컬 반경
        vec4 LocalVelocityAndStrength{ 0.0f }; // xyz: 볼륨 로컬 속도(m/s), w: 강도
    };
    static_assert(sizeof(FluidInteractorData) == 32, "FluidInteractorData must be 32 bytes");

    struct FluidWorldInteractor
    {
        vec3 WorldPosition{ 0.0f };
        f32 Radius = 1.5f;
        vec3 WorldVelocity{ 0.0f };
        f32 Strength = 1.0f;
    };

    // fluidSimulation.hlsli의 FluidSimParams (b0, space3, RHI CBV slot 2)와 1:1 일치 (368 bytes)
    struct FluidSimParams
    {
        uint32 GridSizeX = 48u;
        uint32 GridSizeY = 48u;
        uint32 GridSizeZ = 48u;
        f32 DeltaTime = 0.0f;

        vec3 BoundsHalfExtents{ 4.0f, 4.0f, 4.0f };
        f32 InjectionRate = 1.5f;

        vec3 SourceOffset{ 0.0f, -2.5f, 0.0f };
        f32 SourceRadius = 1.0f;

        vec3 LocalWindAccel{ 0.0f, 0.0f, 0.0f };
        f32 Buoyancy = 1.8f;

        f32 Vorticity = 2.5f;
        f32 Dissipation = 0.985f;
        f32 ElapsedTime = 0.0f;
        uint32 ResetFlag = 0u;

        vec3 InvGridSize{ 1.0f / 48.0f, 1.0f / 48.0f, 1.0f / 48.0f };
        f32 CellSize = 8.0f / 48.0f;

        uint32 InteractorCount = 0u;
        uint32 UseBFECC = 1u;
        uint32 Pad0 = 0u;
        uint32 Pad1 = 0u;

        FluidInteractorData Interactors[MAX_FLUID_INTERACTORS]{};
    };
    static_assert(sizeof(FluidSimParams) == 368, "FluidSimParams must match fluidSimulation.hlsli (368 bytes)");

    // Phase F3 AtmosphereEffect 레이마칭에 전달되는 활성 볼륨 읽기 전용 뷰
    struct ActiveFluidVolumeView
    {
        entt::entity Entity = entt::null;
        RHITexture* DensityTempSRV = nullptr;
        mat4 LocalToWorld{ 1.0f };
        mat4 WorldToLocal{ 1.0f };
        vec3 BoundsHalfExtents{ 4.0f, 4.0f, 4.0f };
        f32 DensityScale = 1.2f;
        vec3 FogColor{ 0.75f, 0.78f, 0.82f };
        uint32 GridDimension = 48u;
    };

    // 순수 헬퍼 (단위 테스트 및 시뮬레이션 공통)
    ENGINE_API FluidSimParams BuildFluidSimParams(
        const FluidSmokeVolumeComponent& volume,
        const mat4& worldMatrix,
        const vec4& sceneWindMotion,
        f32 dt,
        f32 elapsedTime,
        bool reset) noexcept;

    ENGINE_API std::vector<entt::entity> SelectActiveFluidVolumeEntities(
        const entt::registry& registry,
        const vec3& cameraPosition,
        uint32 maxCount = MAX_ACTIVE_FLUID_VOLUMES);

    ENGINE_API uint32 PopulateLocalFluidInteractors(
        FluidSimParams& params,
        const mat4& worldToLocal,
        const std::vector<FluidWorldInteractor>& worldInteractors) noexcept;

    class ENGINE_API FluidSimulationManager
    {
    public:
        static constexpr uint32 DefaultJacobiIterations = 14u;
        static constexpr uint32 MaxJacobiIterations = 20u;

        FluidSimulationManager() = default;
        ~FluidSimulationManager();

        FluidSimulationManager(const FluidSimulationManager&) = delete;
        FluidSimulationManager& operator=(const FluidSimulationManager&) = delete;

        // 씬에 활성 FluidSmokeVolumeComponent가 없으면 지연 할당/디스패치를 전혀 수행하지 않는다(비용 0).
        void SimulateFrame(RHI* rhi, const entt::registry& registry, const vec3& cameraPosition, f32 dt, f32 elapsedTime);
        void Shutdown();

        const std::vector<ActiveFluidVolumeView>& GetActiveVolumes() const noexcept { return m_ActiveViews; }
        uint32 GetAllocatedSlotCount() const noexcept;
        void SetJacobiIterations(uint32 iterations) noexcept;
        uint32 GetJacobiIterations() const noexcept { return m_JacobiIterations; }

    private:
        struct VolumeSlot
        {
            entt::entity Owner = entt::null;
            EFluidGridResolution Preset = EFluidGridResolution::Medium;
            uint32 GridDim = 0u;
            std::array<RHITexture*, 2> Velocity{ nullptr, nullptr };
            std::array<RHITexture*, 2> DensityTemp{ nullptr, nullptr };
            RHITexture* Divergence = nullptr;
            std::array<RHITexture*, 2> Pressure{ nullptr, nullptr };
            uint32 VelocityIndex = 0u;
            uint32 DensityIndex = 0u;
            uint32 PressureIndex = 0u;
            bool NeedsReset = true;
            uint64 LastUsedFrame = 0u;

            bool IsAllocated() const noexcept
            {
                return Velocity[0] && Velocity[1] && DensityTemp[0] && DensityTemp[1] &&
                    Divergence && Pressure[0] && Pressure[1];
            }
        };

        bool EnsurePipelines();
        bool EnsureSlotTextures(RHI* rhi, VolumeSlot& slot, EFluidGridResolution preset);
        void ReleaseSlotTextures(VolumeSlot& slot);
        VolumeSlot* AcquireSlot(RHI* rhi, entt::entity entity, EFluidGridResolution preset);
        bool DispatchVolumeSimulation(RHI* rhi, VolumeSlot& slot, const FluidSimParams& params);

    private:
        std::array<VolumeSlot, MAX_ACTIVE_FLUID_VOLUMES> m_Slots{};
        std::vector<ActiveFluidVolumeView> m_ActiveViews{};
        std::unordered_map<entt::entity, vec3> m_PrevInteractorPositions{};

        RHIPipeline* m_InjectPipeline = nullptr;
        RHIPipeline* m_AdvectPipeline = nullptr;
        RHIPipeline* m_DivergencePipeline = nullptr;
        RHIPipeline* m_PressureJacobiPipeline = nullptr;
        RHIPipeline* m_ProjectPipeline = nullptr;
        RHISampler* m_LinearClampSampler = nullptr;

        bool m_PipelinesUnavailable = false;
        uint32 m_JacobiIterations = DefaultJacobiIterations;
        uint64 m_FrameCounter = 0u;
    };
}
