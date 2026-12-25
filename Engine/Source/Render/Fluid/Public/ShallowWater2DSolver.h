#pragma once

#include "Engine_API.h"
#include "RenderGraph.h"
#include "Types.h"

#include <array>
#include <cstdint>
#include <vector>

namespace Engine
{
    class RHI;
    class RHIPipeline;
    class RHITexture;

    inline constexpr uint32 SWE2D_MAX_IMPULSES = 16u;

    struct ShallowWater2DConfig
    {
        uint32 GridWidth = 64u;
        uint32 GridHeight = 64u;
        vec2 WorldOriginXZ{ -16.0f, -16.0f };
        vec2 WorldExtentXZ{ 32.0f, 32.0f };
        f32 RestWaterHeight = 0.0f;
        f32 BaseDepth = 1.5f;
        f32 WaveSpeed = 4.0f;             // m/s
        f32 Damping = 0.992f;             // Per-step wave energy damping
        f32 ObstacleReflectivity = 0.95f; // Neumann boundary reflectivity [0..1]
        f32 EdgeSpongeWidth = 4.0f;       // Absorbing border cells
        f32 MaxHeightClamp = 2.0f;        // Hard stability height clamp (m)
    };

    // Matches shallowWater2DCS.hlsl ShallowWater2DParams (320 bytes).
    struct ShallowWater2DParamsGPU
    {
        uint32 GridWidth = 64u;
        uint32 GridHeight = 64u;
        f32 DeltaTime = 1.0f / 60.0f;
        f32 WaveSpeed = 4.0f;

        f32 CellSizeX = 0.5f;
        f32 CellSizeZ = 0.5f;
        f32 Damping = 0.992f;
        f32 ObstacleReflectivity = 0.95f;

        vec2 WorldOriginXZ{ -16.0f, -16.0f };
        vec2 WorldExtentXZ{ 32.0f, 32.0f };

        uint32 ImpulseCount = 0u;
        f32 EdgeSpongeWidth = 4.0f;
        f32 MaxHeightClamp = 2.0f;
        f32 Pad0 = 0.0f;

        vec4 Impulses[SWE2D_MAX_IMPULSES]{};
    };
    static_assert(sizeof(ShallowWater2DParamsGPU) == 320, "ShallowWater2DParamsGPU must match shallowWater2DCS.hlsl (320 bytes)");

    struct ShallowWater2DSample
    {
        f32 SurfaceHeight = 0.0f;
        f32 HeightDelta = 0.0f;
        f32 Depth = 0.0f;
        vec2 VelocityXZ{ 0.0f };
        vec3 Normal{ 0.0f, 1.0f, 0.0f };
        bool BlockedByObstacle = false;
    };

    struct ShallowWater2DStats
    {
        f64 TotalEnergy = 0.0;
        f32 MaxAbsHeight = 0.0f;
        f32 MaxSpeed = 0.0f;
        uint32 ActiveObstacleCells = 0u;
        bool HasFiniteValues = true;
    };

    // U3: 2D Shallow Water Equations (SWE) interactive heightfield & velocity solver.
    // Handles dynamic wakes, ripples, splashes, and solid obstacle reflection on bounded water bodies,
    // supporting both CPU simulation (for headless validation & WaterQuery) and GPU Compute dispatch (shallowWater2DCS).
    class ENGINE_API ShallowWater2DSolver
    {
    public:
        ShallowWater2DSolver() = default;
        ~ShallowWater2DSolver();

        ShallowWater2DSolver(const ShallowWater2DSolver&) = delete;
        ShallowWater2DSolver& operator=(const ShallowWater2DSolver&) = delete;

        void Initialize(const ShallowWater2DConfig& config = {});
        void ClearState();
        void ClearObstacles();

        void SetObstacleCell(uint32 gx, uint32 gz, bool solid = true);
        void SetObstacleCircle(const vec2& worldXZ, f32 radius, bool solid = true);
        void SetObstacleBox(const vec2& minXZ, const vec2& maxXZ, bool solid = true);

        void InjectRipple(const vec2& worldXZ, f32 radius, f32 heightDelta);
        void InjectWake(const vec2& worldXZ, f32 radius, const vec2& velocityXZ, f32 strength = 0.35f);
        void InjectSplashImpulse(const vec2& worldXZ, f32 radius, f32 impactSpeed, f32 strength = 0.25f);

        void StepCPU(f32 dt);

        [[nodiscard]] bool SampleAt(f32 worldX, f32 worldZ, ShallowWater2DSample& outSample) const;
        [[nodiscard]] ShallowWater2DStats ComputeStats() const;
        [[nodiscard]] f64 ComputeTotalEnergy() const;
        [[nodiscard]] bool HasFiniteState() const noexcept;

        // Registers U3 Compute pass (ShallowWater2D_Step) in RenderGraph 2.0.
        void RegisterRenderGraphPass(
            RenderGraph& graph,
            RGTextureHandle& outHeightVelocityMap,
            RenderGraph::ExecuteCallback stepExecute = {}) const;

        // Creates GPU resources and uploads obstacle mask outside an active render pass (Submit stage).
        bool PrepareGpuResources(RHI* rhi);
        // Dispatches shallowWater2DCS on GPU when an RHI is active.
        bool DispatchGPU(RHI* rhi, f32 dt);
        void Shutdown();

        [[nodiscard]] bool IsInitialized() const noexcept
        {
            return m_Config.GridWidth >= 8u && m_Config.GridHeight >= 8u &&
                m_HeightCurr.size() == static_cast<std::size_t>(m_Config.GridWidth) * m_Config.GridHeight;
        }
        [[nodiscard]] bool IsGpuReady() const noexcept
        {
            return IsInitialized() && !m_ObstacleDirty &&
                m_GpuWidth == m_Config.GridWidth && m_GpuHeight == m_Config.GridHeight &&
                m_StepPipeline != nullptr && m_StateTex[0] != nullptr && m_StateTex[1] != nullptr &&
                m_ObstacleTex != nullptr && m_SurfaceTex != nullptr;
        }
        [[nodiscard]] const ShallowWater2DConfig& GetConfig() const noexcept { return m_Config; }
        [[nodiscard]] uint32 GetGridWidth() const noexcept { return m_Config.GridWidth; }
        [[nodiscard]] uint32 GetGridHeight() const noexcept { return m_Config.GridHeight; }
        [[nodiscard]] f32 GetCellSizeX() const noexcept { return m_CellSizeX; }
        [[nodiscard]] f32 GetCellSizeZ() const noexcept { return m_CellSizeZ; }
        [[nodiscard]] RHITexture* GetSurfaceTexture() const noexcept { return m_SurfaceTex; }

    private:
        bool WorldToGrid(f32 worldX, f32 worldZ, f32& outGx, f32& outGz) const noexcept;
        bool EnsureGpuResources(RHI* rhi);

        ShallowWater2DConfig m_Config{};
        f32 m_CellSizeX = 0.5f;
        f32 m_CellSizeZ = 0.5f;

        std::vector<f32> m_HeightCurr;
        std::vector<f32> m_HeightPrev;
        std::vector<f32> m_HeightNext;
        std::vector<vec2> m_VelocityXZ;
        std::vector<uint8> m_ObstacleMask;
        std::vector<vec4> m_PendingImpulses;

        // GPU Compute resources
        std::array<RHITexture*, 2> m_StateTex{};
        RHITexture* m_ObstacleTex = nullptr;
        RHITexture* m_SurfaceTex = nullptr;
        RHIPipeline* m_StepPipeline = nullptr;
        uint32 m_WriteIndex = 0u;
        uint32 m_GpuWidth = 0u;
        uint32 m_GpuHeight = 0u;
        bool m_ObstacleDirty = true;
    };
}
