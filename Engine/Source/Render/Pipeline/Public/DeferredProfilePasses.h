#pragma once

#include "RGGpuTransientPool.h"
#include "RenderGraph.h"
#include "RenderPassTypes.h"
#include "RenderPipelineProfile.h"
#include <array>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace Engine
{
    [[nodiscard]] ENGINE_API RenderPipelineProfileResult ValidateDeferredProfile(const RenderPipelineProfile& profile);

    // Owns the render passes and attachments of one deferred profile instance.
    class ENGINE_API DeferredProfilePasses
    {
    public:
        DeferredProfilePasses() = default;
        ~DeferredProfilePasses();
        DeferredProfilePasses(const DeferredProfilePasses&) = delete;
        DeferredProfilePasses& operator=(const DeferredProfilePasses&) = delete;

        [[nodiscard]] RenderPipelineProfileResult Initialize(const RenderPipelineProfile& profile,
            const std::wstring& prefix, uint32 width, uint32 height);
        void Free();
        EResult Resize(uint32 width, uint32 height);

        [[nodiscard]] RenderPassID GetPass(std::string_view type) const;
        [[nodiscard]] const std::vector<std::wstring>& GetTargets() const { return m_Targets; }
        [[nodiscard]] const std::wstring& GetColorTarget() const { return m_ColorTarget; }
        [[nodiscard]] const std::wstring& GetSceneColorCopyTarget() const { return m_SceneColorCopyTarget; }
        [[nodiscard]] const std::wstring& GetSceneDepthCopyTarget() const { return m_SceneDepthCopyTarget; }
        [[nodiscard]] const std::wstring& GetPickingTarget() const { return m_PickingTarget; }
        [[nodiscard]] const std::wstring& GetSssDiffuseTarget() const { return m_SssDiffuseTarget; }
        // 흐린 굴절용 장면 색 밉 피라미드(장면의 1/2 크기, 밉 4단). DX12·Compute가 없으면 비어 있다.
        [[nodiscard]] const std::wstring& GetSceneColorMipsTarget() const { return m_SceneColorMipsTarget; }
        [[nodiscard]] const std::array<std::wstring, 7>& GetLightingInputs() const { return m_LightingInputs; }
        [[nodiscard]] const std::wstring& GetPointShadowInput() const { return m_PointShadowInput; }
        [[nodiscard]] bool UsesScenePostProcess() const { return m_UsesScenePostProcess; }
        [[nodiscard]] uint32 GetInternalWidth() const { return m_Profile.InternalWidth; }
        [[nodiscard]] uint32 GetInternalHeight() const { return m_Profile.InternalHeight; }
        [[nodiscard]] bool HasInternalResolution() const { return m_Profile.HasInternalResolution(); }
        [[nodiscard]] std::pair<uint32, uint32> ResolveSceneSize(uint32 width, uint32 height) const
        {
            return m_Profile.ResolveSceneSize(width, height);
        }
        [[nodiscard]] const RGDebugSnapshot& GetCompiledGraphSnapshot() const noexcept { return m_RenderGraph.GetDebugSnapshot(); }
        [[nodiscard]] const std::string& GetViewName() const noexcept { return m_ViewName; }
        [[nodiscard]] static const RGDebugSnapshot* GetLatestCompiledGraphSnapshot() noexcept;
        [[nodiscard]] static std::vector<std::string> GetActiveViewNames();
        [[nodiscard]] static const RGDebugSnapshot* GetCompiledGraphSnapshotForView(std::string_view viewName) noexcept;
        [[nodiscard]] static const std::vector<std::wstring>* GetLogicalTextureTargetsForView(std::string_view viewName) noexcept;
        [[nodiscard]] static std::size_t GetGpuTransientCachedCountForView(std::string_view viewName) noexcept;
        [[nodiscard]] static bool HasTransientAllocationFailure(std::string_view viewName) noexcept;

        // A/B toggle: enabled by default; can be toggled off in RenderGraphViewerPanel for A/B comparison.
        static void SetRenderGraphExecutionEnabled(bool enabled) noexcept;
        [[nodiscard]] static bool IsRenderGraphExecutionEnabled() noexcept;
        [[nodiscard]] static std::size_t GetLatestGpuTransientCachedCount() noexcept;
        [[nodiscard]] static std::uint32_t GetLastFrameSubmittedBarrierCount() noexcept;

        static void BeginRenderGraphFrame(std::uint64_t frameIndex);
        static void ExecuteLatestPassPreBarriers(RenderPassID passID);

        std::uint32_t ExecutePassPreBarriers(std::string_view passId) const;
        void SyncTransientPool(std::uint64_t frameIndex);

    private:
        [[nodiscard]] RenderPipelineProfileResult CompileRenderGraph(uint32 width, uint32 height);

        std::string m_ViewName;
        RenderPipelineProfile m_Profile;
        RenderGraph m_RenderGraph;
        RGTransientAllocationPlan m_TransientPlan;
        RGGpuTransientPool m_GpuTransientPool;
        std::vector<std::wstring> m_LogicalTextureTargets;
        std::unordered_map<RenderPassID, std::string> m_PassIdToGraphId;
        std::vector<std::wstring> m_Targets;
        std::vector<std::pair<std::string, RenderPassID>> m_Passes;
        // G-Buffer RT0~3(디퓨즈·법선·PBR·발광) + 깊이(D32F, 슬롯 4) + 셰이딩 데이터(슬롯 5) + 방향광 그림자(back)
        std::array<std::wstring, 7> m_LightingInputs;
        std::wstring m_PointShadowInput;
        std::wstring m_DepthTarget;
        std::wstring m_PickingTarget;
        std::wstring m_ColorTarget;
        std::wstring m_SceneColorCopyTarget;
        std::wstring m_SceneDepthCopyTarget;
        std::wstring m_SssDiffuseTarget; // 조명 패스의 두 번째 대상(Subsurface 확산광)
        std::wstring m_SceneColorMipsTarget;
        bool m_UsesScenePostProcess = false;
        bool m_TransientAllocationFailed = false;
    };
}
