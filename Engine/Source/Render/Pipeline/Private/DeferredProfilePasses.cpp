#include "DeferredProfilePasses.h"

#include "Functions.h"
#include "Logger.h"
#include "RHI.h"
#include "RenderPassManager.h"
#include "RenderPipelineGraphAdapter.h"
#include "RenderTargetManager.h"
#include "RenderTargetTypes.h"
#include "Renderer.h"
#include <algorithm>
#include <atomic>
#include <map>
#include <set>

namespace
{
    constexpr Engine::uint32 SceneColorMipLevels = 4; // sceneColorMipsCS가 한 번에 쓰는 밉 수
    constexpr Engine::uint32 SceneColorMipsSlot = MAX_MATERIAL_TEXTURE_SLOTS + 18; // 반투명 PS의 t18, space3

    // 밉 4단을 만들 수 있게 한 변을 최소 8로 둔다(장면이 아주 작으면 피라미드가 장면보다 클 수 있다).
    Engine::uint32 SceneColorMipsExtent(Engine::uint32 sceneExtent) { return std::max(sceneExtent / 2u, 8u); }
}

namespace Engine
{
    namespace
    {
        std::vector<DeferredProfilePasses*> g_ActiveDeferredProfiles;
        std::atomic<bool> g_RenderGraphExecutionEnabled{ true };
        std::atomic<std::uint32_t> g_LastFrameSubmittedBarriers{ 0 };
        std::uint32_t g_CurrentFrameSubmittedBarriers = 0;

        using DeferredOutputTargets = std::map<std::string, std::vector<std::wstring>, std::less<>>;

        std::vector<std::wstring> BuildLogicalTextureTargets(const RGDebugSnapshot& graph,
            const DeferredOutputTargets& outputs)
        {
            // 그래프 인덱스를 유지하고, GBuffer처럼 여러 타깃을 묶은 출력은 첫 이름을 배리어에 사용한다.
            std::vector<std::wstring> targets(graph.Textures.size());
            for (std::size_t i = 0; i < graph.Textures.size(); ++i)
            {
                const auto output = outputs.find(graph.Textures[i].Name);
                if (output != outputs.end() && !output->second.empty())
                    targets[i] = output->second.front();
            }
            return targets;
        }

        RHI::ERHIResourceState ToRHIResourceState(ERGResourceState state) noexcept
        {
            switch (state)
            {
            case ERGResourceState::Common:           return RHI::ERHIResourceState::Common;
            case ERGResourceState::RenderTarget:     return RHI::ERHIResourceState::RenderTarget;
            case ERGResourceState::DepthWrite:       return RHI::ERHIResourceState::DepthWrite;
            case ERGResourceState::DepthRead:        return RHI::ERHIResourceState::DepthRead;
            case ERGResourceState::ShaderResource:   return RHI::ERHIResourceState::ShaderResource;
            case ERGResourceState::UnorderedAccess:  return RHI::ERHIResourceState::UnorderedAccess;
            case ERGResourceState::CopySource:       return RHI::ERHIResourceState::CopySource;
            case ERGResourceState::CopyDest:         return RHI::ERHIResourceState::CopyDest;
            case ERGResourceState::IndirectArgument: return RHI::ERHIResourceState::IndirectArgument;
            case ERGResourceState::Present:          return RHI::ERHIResourceState::Present;
            default:                                 return RHI::ERHIResourceState::Common;
            }
        }
    }

    const RGDebugSnapshot* DeferredProfilePasses::GetLatestCompiledGraphSnapshot() noexcept
    {
        return !g_ActiveDeferredProfiles.empty() ? &g_ActiveDeferredProfiles.back()->GetCompiledGraphSnapshot() : nullptr;
    }

    std::vector<std::string> DeferredProfilePasses::GetActiveViewNames()
    {
        std::vector<std::string> names;
        names.reserve(g_ActiveDeferredProfiles.size());
        for (const auto* inst : g_ActiveDeferredProfiles)
            names.push_back(inst->GetViewName());
        return names;
    }

    const RGDebugSnapshot* DeferredProfilePasses::GetCompiledGraphSnapshotForView(std::string_view viewName) noexcept
    {
        for (const auto* inst : g_ActiveDeferredProfiles)
        {
            if (inst->GetViewName() == viewName)
                return &inst->GetCompiledGraphSnapshot();
        }
        return GetLatestCompiledGraphSnapshot();
    }

    const std::vector<std::wstring>* DeferredProfilePasses::GetLogicalTextureTargetsForView(std::string_view viewName) noexcept
    {
        for (const auto* inst : g_ActiveDeferredProfiles)
        {
            if (inst->GetViewName() == viewName)
                return &inst->m_LogicalTextureTargets;
        }
        return !g_ActiveDeferredProfiles.empty() ? &g_ActiveDeferredProfiles.back()->m_LogicalTextureTargets : nullptr;
    }

    std::size_t DeferredProfilePasses::GetGpuTransientCachedCountForView(std::string_view viewName) noexcept
    {
        for (const auto* inst : g_ActiveDeferredProfiles)
        {
            if (inst->GetViewName() == viewName)
                return inst->m_GpuTransientPool.GetCachedTextureCount();
        }
        return GetLatestGpuTransientCachedCount();
    }

    bool DeferredProfilePasses::HasTransientAllocationFailure(std::string_view viewName) noexcept
    {
        for (const auto* inst : g_ActiveDeferredProfiles)
        {
            if ((viewName.empty() || inst->GetViewName() == viewName) && inst->m_TransientAllocationFailed)
                return true;
        }
        return false;
    }

    void DeferredProfilePasses::SetRenderGraphExecutionEnabled(bool enabled) noexcept
    {
        g_RenderGraphExecutionEnabled.store(enabled, std::memory_order_relaxed);
    }

    bool DeferredProfilePasses::IsRenderGraphExecutionEnabled() noexcept
    {
        return g_RenderGraphExecutionEnabled.load(std::memory_order_relaxed);
    }

    std::size_t DeferredProfilePasses::GetLatestGpuTransientCachedCount() noexcept
    {
        std::size_t total = 0;
        for (const auto* inst : g_ActiveDeferredProfiles)
            total += inst->m_GpuTransientPool.GetCachedTextureCount();
        return total;
    }

    std::uint32_t DeferredProfilePasses::GetLastFrameSubmittedBarrierCount() noexcept
    {
        return g_LastFrameSubmittedBarriers.load(std::memory_order_relaxed);
    }

    void DeferredProfilePasses::BeginRenderGraphFrame(std::uint64_t frameIndex)
    {
        g_LastFrameSubmittedBarriers.store(IsRenderGraphExecutionEnabled() ? g_CurrentFrameSubmittedBarriers : 0,
            std::memory_order_relaxed);
        g_CurrentFrameSubmittedBarriers = 0;
        for (auto* inst : g_ActiveDeferredProfiles)
            inst->SyncTransientPool(frameIndex);
    }

    void DeferredProfilePasses::ExecuteLatestPassPreBarriers(RenderPassID passID)
    {
        if (!IsRenderGraphExecutionEnabled())
            return;

        for (auto* inst : g_ActiveDeferredProfiles)
        {
            const auto it = inst->m_PassIdToGraphId.find(passID);
            if (it != inst->m_PassIdToGraphId.end())
            {
                g_CurrentFrameSubmittedBarriers += inst->ExecutePassPreBarriers(it->second);
                return;
            }
        }
    }

    std::uint32_t DeferredProfilePasses::ExecutePassPreBarriers(std::string_view passId) const
    {
        if (!IsRenderGraphExecutionEnabled() || !Renderer::IsCreated() || !RenderTargetManager::IsCreated())
            return 0;

        RHI* rhi = Renderer::Get().GetRHI();
        if (!rhi)
            return 0;

        const auto& snap = m_RenderGraph.GetDebugSnapshot();
        const auto& targets = RenderTargetManager::Get();
        std::vector<RHI::RHIResourceBarrier> batch;

        for (const auto& pass : snap.Passes)
        {
            if (pass.Culled || pass.Name != passId)
                continue;

            batch.reserve(pass.PreBarriers.size());
            for (const auto& b : pass.PreBarriers)
            {
                if (!b.IsTexture || b.ResourceIndex >= m_LogicalTextureTargets.size())
                    continue;
                const auto& targetName = m_LogicalTextureTargets[b.ResourceIndex];
                if (targetName.empty())
                    continue;
                auto* rt = targets.GetRenderTarget(targetName);
                if (!rt || !rt->GetTexture())
                    continue;

                RHI::RHIResourceBarrier rhiBarrier{};
                rhiBarrier.texture = rt->GetTexture();
                rhiBarrier.targetState = ToRHIResourceState(b.After);
                rhiBarrier.isUAV = b.IsUAV;
                batch.push_back(rhiBarrier);
            }
            break;
        }

        if (batch.empty() || rhi->ResourceBarriers(batch.data(), static_cast<uint32>(batch.size())) != EResult::Success)
            return 0;
        return static_cast<std::uint32_t>(batch.size());
    }

    void DeferredProfilePasses::SyncTransientPool(std::uint64_t frameIndex)
    {
        // 실제 패스와 배리어는 이름 기반 RenderTarget을 사용하므로, 실연동 전까지 중복 GPU 텍스처 할당을 중단한다.
        m_TransientAllocationFailed = false;
        if (m_GpuTransientPool.GetCachedTextureCount() > 0)
            m_GpuTransientPool.ReleaseAll();
        (void)frameIndex;
    }

    RenderPipelineProfileResult DeferredProfilePasses::CompileRenderGraph(uint32 width, uint32 height)
    {
        m_TransientPlan = {};
        m_TransientAllocationFailed = false;
        const auto build = BuildRenderGraphFromProfile(m_Profile, width, height, m_RenderGraph);
        if (!build)
        {
            m_RenderGraph.Reset();
            return { {}, "RenderGraph", build.ErrorMessage };
        }
        if (const auto compiled = m_RenderGraph.Compile(); !compiled)
            return { {}, "RenderGraph", compiled.ErrorMessage };
        m_TransientPlan = BuildTransientAllocationPlan(m_RenderGraph.GetDebugSnapshot());
        return {};
    }

    DeferredProfilePasses::~DeferredProfilePasses()
    {
        Free();
    }

    RenderPipelineProfileResult ValidateDeferredProfile(const RenderPipelineProfile& profile)
    {
        if (auto result = ValidateRenderPipelineProfile(profile); !result)
            return result;

        std::set<std::string_view> types;
        for (std::size_t index = 0; index < profile.Passes.size(); ++index)
        {
            const auto& pass = profile.Passes[index];
            const auto field = "Passes[" + std::to_string(index) + "]";
            if (!types.insert(pass.Type).second)
                return { {}, field + ".Type", "This deferred renderer supports one pass per type." };
            if (pass.Type == "DirectionalShadow" && pass.Resolution != 4096u)
                return { {}, field + ".Settings.Resolution", "The current directional shadow atlas requires 4096 texels." };
            if (pass.Type == "ScenePostProcess" && (index + 1 != profile.Passes.size() || profile.Output != pass.Id + ".Color"))
                return { {}, field, "ScenePostProcess must produce the final color in this renderer." };
        }
        if (!types.contains("DeferredLighting"))
            return { {}, "Passes", "DeferredLighting is required by this renderer." };
        return {};
    }

    RenderPipelineProfileResult DeferredProfilePasses::Initialize(const RenderPipelineProfile& profile,
        const std::wstring& prefix, uint32 width, uint32 height)
    {
        if (!m_Passes.empty() || !m_Targets.empty())
            return { {}, {}, "The deferred profile instance is already initialized." };
        if (auto result = ValidateDeferredProfile(profile); !result)
            return result;
        if (!Renderer::IsCreated() || !Renderer::Get().GetRHI() || !RenderTargetManager::IsCreated() ||
            !RenderPassManager::IsCreated() || width == 0 || height == 0)
            return { {}, {}, "An active RHI, render managers and a valid viewport size are required." };

        m_ViewName = PathToUtf8(std::filesystem::path(prefix));
        if (m_ViewName.empty())
            m_ViewName = "DefaultView";
        m_Profile = profile;
        const auto [sceneWidth, sceneHeight] = ResolveSceneSize(width, height);

        if (auto result = CompileRenderGraph(sceneWidth, sceneHeight); !result)
            return result;
        if (std::find(g_ActiveDeferredProfiles.begin(), g_ActiveDeferredProfiles.end(), this) == g_ActiveDeferredProfiles.end())
            g_ActiveDeferredProfiles.push_back(this);

        auto& targets = RenderTargetManager::Get();
        auto& passes = RenderPassManager::Get();
        DeferredOutputTargets outputs;
        const auto createTarget = [&](const std::wstring& name, ETextureFormat format, uint32 resolution = 0,
            bool cube = false, vec4 clearColor = vec4(0.f))
        {
            if (targets.GetRenderTarget(name))
                return false;

            RenderTargetDesc desc{};
            desc.name = name;
            desc.fixedSize = resolution != 0;
            desc.textureDesc.width = resolution ? resolution : sceneWidth;
            desc.textureDesc.height = resolution ? resolution : sceneHeight;
            desc.textureDesc.format = format;
            desc.textureDesc.dimension = cube ? ETextureDimension::TextureCube : ETextureDimension::Texture2D;
            desc.textureDesc.arraySize = cube ? 6 : 1;
            const bool depth = format == ETextureFormat::D32_FLOAT || format == ETextureFormat::D24_UNORM_S8_UINT;
            desc.textureDesc.usage = ETextureUsage::Sampler |
                (depth ? ETextureUsage::DepthStencilTarget : ETextureUsage::RenderTarget);
            desc.textureDesc.clearColor = clearColor;

            auto* target = targets.CreateRenderTarget(&desc);
            if (!target)
                return false;
            m_Targets.push_back(name);
            return target->GetTexture() && target->GetTexture()->GetNativeHandle();
        };

        const auto fail = [this](std::size_t index, std::string message) -> RenderPipelineProfileResult
        {
            Free();
            return { {}, "Passes[" + std::to_string(index) + "]", std::move(message) };
        };

        for (std::size_t index = 0; index < profile.Passes.size(); ++index)
        {
            const auto& pass = profile.Passes[index];
            const auto name = prefix + L"_" + Utf8ToPath(pass.Id).wstring();
            const auto& type = pass.Type;
            const auto input = [&](const char* slot) -> const std::vector<std::wstring>&
            {
                return outputs.at(pass.Inputs.at(slot));
            };
            const auto output = [&](const char* slot, const std::vector<std::wstring>& names)
            {
                outputs.emplace(pass.Id + "." + slot, names);
            };
            if (type == "ScenePostProcess")
            {
                m_UsesScenePostProcess = true;
                output("Color", input("Color"));
                continue;
            }

            RenderPassDesc desc{};
            desc.name = name;
            const auto& rgSnapshot = m_RenderGraph.GetDebugSnapshot();
            const std::int32_t rgExecIdx = (index < rgSnapshot.Passes.size() && rgSnapshot.Passes[index].ExecutionIndex >= 0)
                ? rgSnapshot.Passes[index].ExecutionIndex
                : static_cast<std::int32_t>(index);
            desc.priority = 100u + static_cast<uint32>(rgExecIdx); // Ordered by RenderGraph topological sort.
            desc.loadOperation = ERenderPassLoadOperation::RPLO_Clear;
            desc.stencilLoadOperation = ERenderPassLoadOperation::RPLO_Clear;
            desc.sortType = ERenderSortType::FrontToBack;
            desc.acceptedBlendModes = EBlendMode::Opaque | EBlendMode::Masked;
            bool transparent = false;

            if (type == "DirectionalShadow" || type == "PointShadow")
            {
                desc.passType = ERenderPassType::Shadow;
                desc.depthStencilName = name + L"_Depth";
                if (!createTarget(desc.depthStencilName, ETextureFormat::D32_FLOAT, *pass.Resolution, type == "PointShadow"))
                    return fail(index, "Could not create shadow depth target.");
                output("Depth", { desc.depthStencilName });
            }
            else if (type == "GBuffer")
            {
                desc.passType = ERenderPassType::Geometry;
                const std::pair<const wchar_t*, ETextureFormat> attachments[] = {
                    { L"_Diffuse", ETextureFormat::R8G8B8A8_UNORM },
                    { L"_Normal", ETextureFormat::R16G16B16A16_FLOAT },
                    { L"_PBR", ETextureFormat::R8G8B8A8_UNORM },
                    { L"_Emission", ETextureFormat::R11G11B10_UFLOAT },
                    { L"_Picking", ETextureFormat::R32_FLOAT },
                    // a: Specular Level, rgb: 셰이딩 모델별 값. 16F는 이방성(G12)의 부호 있는 세기와 접선 회전각 정밀도 때문이다.
                    { L"_ShadingData", ETextureFormat::R16G16B16A16_FLOAT }
                };
                for (const auto& [suffix, format] : attachments)
                {
                    const auto targetName = name + suffix;
                    if (!createTarget(targetName, format))
                        return fail(index, "Could not create a G-Buffer color target.");
                    desc.renderTargetNames.push_back(targetName);
                }
                m_PickingTarget = desc.renderTargetNames[4];
                desc.depthStencilName = name + L"_Depth";
                if (!createTarget(desc.depthStencilName, ETextureFormat::D32_FLOAT))
                    return fail(index, "Could not create the G-Buffer depth target.");
                m_DepthTarget = desc.depthStencilName;
                output("GBuffer", desc.renderTargetNames);
                output("Depth", { desc.depthStencilName });
            }
            else if (type == "DeferredLighting")
            {
                desc.passType = ERenderPassType::Lighting;
                desc.sortType = ERenderSortType::None;
                desc.acceptedBlendModes = EBlendMode::None;
                const auto color = name + L"_HdrColor";
                if (!createTarget(color, ETextureFormat::R16G16B16A16_FLOAT, 0, false, vec4(0.f, 0.f, 0.f, 1.f)))
                    return fail(index, "Could not create the HDR color target.");
                // 두 번째 대상: Subsurface 확산광(lightingPS SV_TARGET1). 장면 색이 아니라서 다음 패스로 넘기는 출력에는 넣지 않는다.
                const auto scatter = name + L"_SssDiffuse";
                if (!createTarget(scatter, ETextureFormat::R16G16B16A16_FLOAT, 0, false, vec4(0.f)))
                    return fail(index, "Could not create the subsurface diffuse target.");
                m_SssDiffuseTarget = scatter;
                desc.renderTargetNames = { color, scatter };
                const auto& gbuffer = input("GBuffer");
                std::copy(gbuffer.begin(), gbuffer.end(), m_LightingInputs.begin());
                m_LightingInputs[4] = m_DepthTarget;
                m_LightingInputs.back() = input("DirectionalShadow").front();
                m_PointShadowInput = input("PointShadow").front();
                output("HdrColor", { color });
            }
            else
            {
                transparent = (type == "ForwardTransparent");
                desc.passType = transparent ? ERenderPassType::ForwardTransparent : ERenderPassType::Forward;
                desc.sortType = transparent ? ERenderSortType::BackToFront : ERenderSortType::FrontToBack;
                desc.acceptedBlendModes = transparent
                    ? EBlendMode::AlphaBlend | EBlendMode::Additive | EBlendMode::PureAdditive | EBlendMode::NonPremultiplied | EBlendMode::Decal
                    : EBlendMode::Forward;
                desc.loadOperation = desc.stencilLoadOperation = ERenderPassLoadOperation::RPLO_Load;
                desc.renderTargetNames = input("Color");
                desc.depthStencilName = input("Depth").front();
                if (transparent)
                {
                    m_SceneColorCopyTarget = name + L"_SceneColorCopy";
                    if (!createTarget(m_SceneColorCopyTarget, ETextureFormat::R16G16B16A16_FLOAT, 0, false, vec4(0.f, 0.f, 0.f, 1.f)))
                        return fail(index, "Could not create the SceneColorCopy target.");
                    desc.prePassCopySrcRT = desc.renderTargetNames.front();
                    desc.prePassCopyDstRT = m_SceneColorCopyTarget;
                    m_SceneDepthCopyTarget = name + L"_SceneDepthCopy";
                    if (!createTarget(m_SceneDepthCopyTarget, ETextureFormat::D32_FLOAT))
                        return fail(index, "Could not create the SceneDepthCopy target.");
                    desc.prePassDepthCopySrcRT = desc.depthStencilName;
                    desc.prePassDepthCopyDstRT = m_SceneDepthCopyTarget;

                    // 흐린 굴절(G9): Compute로 줄이는 피라미드. 만들 수 없으면 반투명 PS가 원본만 쓴다.
                    const auto& rendererRef = Renderer::Get();
                    const auto* rhi = rendererRef.GetRHI();
                    if (rhi && rhi->GetCapabilities().SupportsCompute && rhi->GetCapabilities().SupportsStorageTextures)
                    {
                        RenderTargetDesc mipsDesc{};
                        mipsDesc.name = name + L"_SceneColorMips";
                        mipsDesc.textureDesc.width = SceneColorMipsExtent(sceneWidth);
                        mipsDesc.textureDesc.height = SceneColorMipsExtent(sceneHeight);
                        mipsDesc.textureDesc.mipLevels = SceneColorMipLevels;
                        mipsDesc.textureDesc.format = ETextureFormat::R16G16B16A16_FLOAT;
                        mipsDesc.textureDesc.dimension = ETextureDimension::Texture2D;
                        mipsDesc.textureDesc.usage = ETextureUsage::Sampler | ETextureUsage::ComputeReadWrite;
                        if (!targets.GetRenderTarget(mipsDesc.name) && targets.CreateRenderTarget(&mipsDesc))
                        {
                            m_Targets.push_back(mipsDesc.name);
                            m_SceneColorMipsTarget = mipsDesc.name;
                            desc.prePassCopyMipsRT = m_SceneColorMipsTarget;
                        }
                    }
                }
                output("Color", desc.renderTargetNames);
                output("Depth", { desc.depthStencilName });
            }

            const auto id = passes.RegisterRenderPass(std::move(desc));
            if (id == INVALID_PASS_ID)
                return fail(index, "Could not register the render pass.");
            if (transparent && !m_SceneColorCopyTarget.empty())
            {
                if (auto* rp = passes.GetRenderPassByID(id))
                {
                    rp->SetPassTexture(MAX_MATERIAL_TEXTURE_SLOTS + 0, m_SceneColorCopyTarget);
                    if (!m_SceneColorMipsTarget.empty())
                        rp->SetPassTexture(SceneColorMipsSlot, m_SceneColorMipsTarget);
                    if (!m_SceneDepthCopyTarget.empty())
                        rp->SetPassTexture(MAX_MATERIAL_TEXTURE_SLOTS + 4, m_SceneDepthCopyTarget);
                    else if (m_LightingInputs.size() > 4 && !m_LightingInputs[4].empty())
                        rp->SetPassTexture(MAX_MATERIAL_TEXTURE_SLOTS + 4, m_LightingInputs[4]);
                }
            }
            m_Passes.emplace_back(type, id);
            m_PassIdToGraphId[id] = pass.Id;
        }

        m_LogicalTextureTargets = BuildLogicalTextureTargets(m_RenderGraph.GetDebugSnapshot(), outputs);
        m_ColorTarget = outputs.at(profile.Output).front();
        return {};
    }

    void DeferredProfilePasses::Free()
    {
        if (RenderPassManager::IsCreated())
        {
            auto& passes = RenderPassManager::Get();
            for (auto pass = m_Passes.rbegin(); pass != m_Passes.rend(); ++pass)
                passes.RemoveRenderPass(pass->second);
        }
        if (RenderTargetManager::IsCreated())
        {
            auto& targets = RenderTargetManager::Get();
            for (auto target = m_Targets.rbegin(); target != m_Targets.rend(); ++target)
                targets.RemoveRenderTarget(*target);
        }

        g_ActiveDeferredProfiles.erase(
            std::remove(g_ActiveDeferredProfiles.begin(), g_ActiveDeferredProfiles.end(), this),
            g_ActiveDeferredProfiles.end());
        m_GpuTransientPool.ReleaseAll();
        m_LogicalTextureTargets.clear();
        m_PassIdToGraphId.clear();
        m_RenderGraph.Reset();
        m_TransientPlan = {};
        m_TransientAllocationFailed = false;
        m_Profile = {};
        m_ViewName.clear();
        m_Passes.clear();
        m_Targets.clear();
        m_SceneColorCopyTarget.clear();
        m_SceneDepthCopyTarget.clear();
        m_DepthTarget.clear();
        m_PickingTarget.clear();
        m_SssDiffuseTarget.clear();
        m_SceneColorMipsTarget.clear();
        m_LightingInputs = {};
        m_PointShadowInput.clear();
        m_ColorTarget.clear();
        m_UsesScenePostProcess = false;
    }

    EResult DeferredProfilePasses::Resize(uint32 width, uint32 height)
    {
        if (width == 0 || height == 0 || m_Targets.empty())
            return EResult::InvalidArgument;

        const auto [targetWidth, targetHeight] = ResolveSceneSize(width, height);

        auto& targets = RenderTargetManager::Get();
        bool succeeded = true;
        for (const auto& name : m_Targets)
        {
            if (name == m_LightingInputs.back() || name == m_PointShadowInput)
                continue;
            auto* target = targets.GetRenderTarget(name);
            const bool mips = name == m_SceneColorMipsTarget;
            const uint32 resizeWidth = mips ? SceneColorMipsExtent(targetWidth) : targetWidth;
            const uint32 resizeHeight = mips ? SceneColorMipsExtent(targetHeight) : targetHeight;
            if (!target || target->Resize(resizeWidth, resizeHeight) != EResult::Success)
                succeeded = false;
        }
        if (succeeded && !m_Profile.Passes.empty())
        {
            if (const auto result = CompileRenderGraph(targetWidth, targetHeight); !result)
            {
                ENGINE_LOG_ERROR("Render graph resize failed: view={}, error={}", m_ViewName, result.Message);
                return EResult::Fail;
            }
        }
        return succeeded ? EResult::Success : EResult::Fail;
    }

    RenderPassID DeferredProfilePasses::GetPass(std::string_view type) const
    {
        for (const auto& [name, id] : m_Passes)
        {
            if (name == type)
                return id;
        }
        return INVALID_PASS_ID;
    }
}
