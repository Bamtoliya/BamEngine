#include "FluidSimulationManager.h"

#include "ComponentEnable.h"
#include "FlagComponent.h"
#include "PipelineManager.h"
#include "PlatformPath.h"
#include "RHI.h"
#include "RHITexture.h"
#include "Renderer.h"
#include "ResourceManager.h"
#include "SamplerManager.h"
#include "SceneEnvironment.h"
#include "Shader.h"
#include "WindComponent.h"
#include "WorldTransformComponent.h"

#include <glm/gtc/matrix_inverse.hpp>
#include <algorithm>
#include <cmath>

namespace Engine
{
    namespace
    {
        constexpr f32 MaxSimulationDt = 1.0f / 30.0f;

        bool IsFiniteVec3(const vec3& v) noexcept
        {
            return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
        }

        // 월드 행렬에서 회전/축 기저만 정규화해 추출 (스케일 영향을 배제하고 순수 회전 역변환에 사용)
        mat3 ExtractOrthonormalBasis(const mat4& worldMatrix) noexcept
        {
            vec3 axisX(worldMatrix[0]);
            vec3 axisY(worldMatrix[1]);
            vec3 axisZ(worldMatrix[2]);
            const f32 lenX = glm::length(axisX);
            const f32 lenY = glm::length(axisY);
            const f32 lenZ = glm::length(axisZ);
            axisX = (std::isfinite(lenX) && lenX > 1e-5f) ? (axisX / lenX) : vec3(1.0f, 0.0f, 0.0f);
            axisY = (std::isfinite(lenY) && lenY > 1e-5f) ? (axisY / lenY) : vec3(0.0f, 1.0f, 0.0f);
            axisZ = (std::isfinite(lenZ) && lenZ > 1e-5f) ? (axisZ / lenZ) : vec3(0.0f, 0.0f, 1.0f);
            return mat3(axisX, axisY, axisZ);
        }

        Shader* LoadFluidComputeShader(const wchar_t* key, const wchar_t* file)
        {
            auto& resources = ResourceManager::Get();
            auto handle = resources.GetResourceHandle<Shader>(key);
            if (!handle.Get())
            {
                const ERHIType rhiType = Renderer::IsCreated() ? Renderer::Get().GetRHIType() : DefaultHostRHIType();
                ShaderDesc desc{};
                desc.Key = key;
                PopulateShaderDescBinaryPaths(desc, PlatformPath::GetEngineResourceRoot() / "Shader" / "bin", file, rhiType);
                desc.shaderType = EShaderType::Compute;
                handle = resources.LoadResource<Shader>(&desc);
            }
            Shader* shader = handle.Get();
            if (!shader || !shader->GetRHIShader())
            {
                ENGINE_LOG_ERROR("Fluid compute shader is not available: {}", Unicode::WideToUtf8(file));
                return nullptr;
            }
            return shader;
        }

        RHIPipeline* CreateFluidComputePipeline(const wchar_t* key, const wchar_t* file)
        {
            Shader* shader = LoadFluidComputeShader(key, file);
            if (!shader)
                return nullptr;
            RHIPipelineDesc desc{};
            desc.pipelineType = EPipelineType::Compute;
            desc.computeShader = shader->GetRHIShader();
            return PipelineManager::Get().GetOrCreatePipeline(desc);
        }

        RHITexture* CreateFluidTexture3D(RHI* rhi, uint32 dim, ETextureFormat format)
        {
            RHITextureDesc desc{};
            desc.width = dim;
            desc.height = dim;
            desc.depth = dim;
            desc.mipLevels = 1u;
            desc.arraySize = 1u;
            desc.sampleCount = ETextureSampleCount::TextureSampleCount1;
            desc.dimension = ETextureDimension::Texture3D;
            desc.format = format;
            desc.usage = ETextureUsage::Sampler | ETextureUsage::ComputeReadWrite;
            return rhi->CreateTexture(desc);
        }

        void UnbindComputeSlots(RHI* rhi)
        {
            rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS);
            rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS + 1u);
            rhi->BindComputeStorageTexture(nullptr, 0u);
            rhi->BindComputeStorageTexture(nullptr, 1u);
        }
    }

    FluidSimParams BuildFluidSimParams(
        const FluidSmokeVolumeComponent& volume,
        const mat4& worldMatrix,
        const vec4& sceneWindMotion,
        f32 dt,
        f32 elapsedTime,
        bool reset) noexcept
    {
        FluidSimParams params{};
        const uint32 dim = GetFluidGridDimension(volume.GridPreset);
        params.GridSizeX = dim;
        params.GridSizeY = dim;
        params.GridSizeZ = dim;
        params.DeltaTime = (std::isfinite(dt) && dt > 0.0f) ? std::clamp(dt, 0.0f, MaxSimulationDt) : 0.0f;

        const vec3 safeHalfExtents = IsFiniteVec3(volume.BoundsHalfExtents)
            ? glm::clamp(volume.BoundsHalfExtents, vec3(0.25f), vec3(100.0f))
            : vec3(4.0f);
        params.BoundsHalfExtents = safeHalfExtents;
        params.InjectionRate = std::isfinite(volume.InjectionRate) ? std::clamp(volume.InjectionRate, 0.0f, 20.0f) : 0.0f;

        params.SourceOffset = IsFiniteVec3(volume.SourceOffset) ? volume.SourceOffset : vec3(0.0f, -2.5f, 0.0f);
        params.SourceRadius = std::isfinite(volume.SourceRadius) ? std::clamp(volume.SourceRadius, 0.05f, 50.0f) : 1.0f;

        // 씬 바람 (+windDir.x, 0, +windDir.y) * speed * strength * WindInfluence -> 볼륨 로컬 좌표계
        vec3 localWindAccel(0.0f);
        if (volume.UseSceneWind)
        {
            const f32 influence = std::isfinite(volume.WindInfluence) ? std::clamp(volume.WindInfluence, 0.0f, 4.0f) : 1.0f;
            const f32 speed = std::isfinite(sceneWindMotion.z) ? std::max(sceneWindMotion.z, 0.0f) : 0.0f;
            const f32 strength = std::isfinite(sceneWindMotion.w) ? std::max(sceneWindMotion.w, 0.0f) : 0.0f;
            const vec3 worldWind(
                std::isfinite(sceneWindMotion.x) ? sceneWindMotion.x * speed * strength * influence : 0.0f,
                0.0f,
                std::isfinite(sceneWindMotion.y) ? sceneWindMotion.y * speed * strength * influence : 0.0f);
            const mat3 basis = ExtractOrthonormalBasis(worldMatrix);
            localWindAccel = glm::transpose(basis) * worldWind;
        }
        params.LocalWindAccel = localWindAccel;
        params.Buoyancy = std::isfinite(volume.Buoyancy) ? std::clamp(volume.Buoyancy, -10.0f, 20.0f) : 1.8f;

        params.Vorticity = std::isfinite(volume.Vorticity) ? std::clamp(volume.Vorticity, 0.0f, 10.0f) : 2.5f;
        params.Dissipation = std::isfinite(volume.Dissipation) ? std::clamp(volume.Dissipation, 0.5f, 1.0f) : 0.985f;
        params.ElapsedTime = std::isfinite(elapsedTime) ? elapsedTime : 0.0f;
        params.ResetFlag = reset ? 1u : 0u;

        const f32 invDim = 1.0f / static_cast<f32>(dim);
        params.InvGridSize = vec3(invDim, invDim, invDim);
        params.CellSize = ((safeHalfExtents.x + safeHalfExtents.y + safeHalfExtents.z) * (2.0f / 3.0f)) * invDim;

        params.InteractorCount = 0u;
        params.UseBFECC = 1u;
        return params;
    }

    uint32 PopulateLocalFluidInteractors(
        FluidSimParams& params,
        const mat4& worldToLocal,
        const std::vector<FluidWorldInteractor>& worldInteractors) noexcept
    {
        params.InteractorCount = 0u;
        if (worldInteractors.empty())
            return 0u;

        // 역행렬 축 길이 평균으로 반경 스케일 근사
        const f32 sx = glm::length(vec3(worldToLocal[0]));
        const f32 sy = glm::length(vec3(worldToLocal[1]));
        const f32 sz = glm::length(vec3(worldToLocal[2]));
        const f32 invScale = (sx + sy + sz) * (1.0f / 3.0f);
        const f32 radiusScale = (std::isfinite(invScale) && invScale > 1e-4f) ? invScale : 1.0f;

        uint32 count = 0u;
        for (const auto& src : worldInteractors)
        {
            if (count >= MAX_FLUID_INTERACTORS)
                break;
            if (!IsFiniteVec3(src.WorldPosition) || !std::isfinite(src.Radius) || src.Radius <= 0.0f ||
                !std::isfinite(src.Strength) || src.Strength <= 0.0f)
                continue;

            const vec3 localPos = vec3(worldToLocal * vec4(src.WorldPosition, 1.0f));
            const f32 localRadius = std::clamp(src.Radius * radiusScale, 0.05f, 50.0f);
            const vec3 margin = params.BoundsHalfExtents + vec3(localRadius * 1.65f);
            if (std::abs(localPos.x) > margin.x || std::abs(localPos.y) > margin.y || std::abs(localPos.z) > margin.z)
                continue;

            const vec3 safeVel = IsFiniteVec3(src.WorldVelocity) ? src.WorldVelocity : vec3(0.0f);
            vec3 localVel = mat3(worldToLocal) * safeVel;
            const f32 speed = glm::length(localVel);
            if (speed > 30.0f)
                localVel *= (30.0f / speed);

            auto& dst = params.Interactors[count++];
            dst.LocalPositionAndRadius = vec4(localPos, localRadius);
            dst.LocalVelocityAndStrength = vec4(localVel, std::clamp(src.Strength, 0.0f, 1.0f));
        }

        params.InteractorCount = count;
        return count;
    }

    std::vector<entt::entity> SelectActiveFluidVolumeEntities(
        const entt::registry& registry,
        const vec3& cameraPosition,
        uint32 maxCount)
    {
        struct Candidate
        {
            entt::entity Entity;
            f32 DistanceSq;
        };

        std::vector<Candidate> candidates;
        if (maxCount == 0u)
            return {};

        auto view = registry.view<const FluidSmokeVolumeComponent, const WorldTransformComponent>();
        for (auto [entity, volume, transform] : view.each())
        {
            if (!IsComponentEnabled(registry, entity, volume))
                continue;
            if (!IsFiniteVec3(volume.BoundsHalfExtents) ||
                volume.BoundsHalfExtents.x <= 0.0f || volume.BoundsHalfExtents.y <= 0.0f || volume.BoundsHalfExtents.z <= 0.0f)
                continue;
            if (!std::isfinite(volume.DensityScale) || volume.DensityScale <= 0.0f)
                continue;

            const auto* flags = registry.try_get<FlagComponent>(entity);
            if (flags && (!flags->IsActiveInHierarchy() || HasFlag(flags->effectiveFlags, EEntityFlag::Dead)))
                continue;

            const vec3 center(transform.worldMatrix[3]);
            if (!IsFiniteVec3(center))
                continue;

            const vec3 diff = center - cameraPosition;
            const f32 distSq = glm::dot(diff, diff);
            candidates.push_back({ entity, std::isfinite(distSq) ? distSq : 1e30f });
        }

        std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b)
        {
            if (a.DistanceSq != b.DistanceSq)
                return a.DistanceSq < b.DistanceSq;
            return entt::to_integral(a.Entity) < entt::to_integral(b.Entity);
        });

        const size_t count = std::min<size_t>(candidates.size(), static_cast<size_t>(maxCount));
        std::vector<entt::entity> result;
        result.reserve(count);
        for (size_t i = 0; i < count; ++i)
            result.push_back(candidates[i].Entity);
        return result;
    }

    FluidSimulationManager::~FluidSimulationManager()
    {
        Shutdown();
    }

    void FluidSimulationManager::Shutdown()
    {
        for (auto& slot : m_Slots)
            ReleaseSlotTextures(slot);
        m_ActiveViews.clear();
        m_PrevInteractorPositions.clear();
        m_InjectPipeline = nullptr;
        m_AdvectPipeline = nullptr;
        m_DivergencePipeline = nullptr;
        m_PressureJacobiPipeline = nullptr;
        m_ProjectPipeline = nullptr;
        m_LinearClampSampler = nullptr;
        m_PipelinesUnavailable = false;
    }

    uint32 FluidSimulationManager::GetAllocatedSlotCount() const noexcept
    {
        uint32 count = 0u;
        for (const auto& slot : m_Slots)
        {
            if (slot.IsAllocated())
                ++count;
        }
        return count;
    }

    void FluidSimulationManager::SetJacobiIterations(uint32 iterations) noexcept
    {
        m_JacobiIterations = std::clamp(iterations, 4u, MaxJacobiIterations);
    }

    bool FluidSimulationManager::EnsurePipelines()
    {
        if (m_PipelinesUnavailable)
            return false;
        if (m_InjectPipeline && m_AdvectPipeline && m_DivergencePipeline &&
            m_PressureJacobiPipeline && m_ProjectPipeline && m_LinearClampSampler)
            return true;

        const auto* rhi = Renderer::IsCreated() ? Renderer::Get().GetRHI() : nullptr;
        if (!rhi || !rhi->GetCapabilities().SupportsCompute || !rhi->GetCapabilities().SupportsStorageTextures)
        {
            ENGINE_LOG_WARN("3D GPU fluid simulation requires Compute + StorageTexture capability; skipping simulation.");
            m_PipelinesUnavailable = true;
            return false;
        }

        if (!m_InjectPipeline)
            m_InjectPipeline = CreateFluidComputePipeline(L"Resources/Shader/fluidInjectCS", L"fluidInjectCS.cso");
        if (!m_AdvectPipeline)
            m_AdvectPipeline = CreateFluidComputePipeline(L"Resources/Shader/fluidAdvectCS", L"fluidAdvectCS.cso");
        if (!m_DivergencePipeline)
            m_DivergencePipeline = CreateFluidComputePipeline(L"Resources/Shader/fluidDivergenceCS", L"fluidDivergenceCS.cso");
        if (!m_PressureJacobiPipeline)
            m_PressureJacobiPipeline = CreateFluidComputePipeline(L"Resources/Shader/fluidPressureJacobiCS", L"fluidPressureJacobiCS.cso");
        if (!m_ProjectPipeline)
            m_ProjectPipeline = CreateFluidComputePipeline(L"Resources/Shader/fluidProjectCS", L"fluidProjectCS.cso");

        if (!m_LinearClampSampler)
        {
            SamplerDesc clampDesc{};
            clampDesc.MinFilter = ESamplerFilter::Linear;
            clampDesc.MagFilter = ESamplerFilter::Linear;
            clampDesc.MipFilter = ESamplerFilter::Linear;
            clampDesc.AddressU = ESamplerAddressMode::Clamp;
            clampDesc.AddressV = ESamplerAddressMode::Clamp;
            clampDesc.AddressW = ESamplerAddressMode::Clamp;
            m_LinearClampSampler = SamplerManager::Get().GetOrCreateSampler(clampDesc);
        }

        if (!m_InjectPipeline || !m_AdvectPipeline || !m_DivergencePipeline ||
            !m_PressureJacobiPipeline || !m_ProjectPipeline || !m_LinearClampSampler)
        {
            m_PipelinesUnavailable = true;
            return false;
        }
        return true;
    }

    bool FluidSimulationManager::EnsureSlotTextures(RHI* rhi, VolumeSlot& slot, EFluidGridResolution preset)
    {
        const uint32 dim = GetFluidGridDimension(preset);
        if (slot.IsAllocated() && slot.GridDim == dim && slot.Preset == preset)
            return true;

        ReleaseSlotTextures(slot);

        slot.Velocity[0] = CreateFluidTexture3D(rhi, dim, ETextureFormat::R16G16B16A16_FLOAT);
        slot.Velocity[1] = CreateFluidTexture3D(rhi, dim, ETextureFormat::R16G16B16A16_FLOAT);
        slot.DensityTemp[0] = CreateFluidTexture3D(rhi, dim, ETextureFormat::R16G16_FLOAT);
        slot.DensityTemp[1] = CreateFluidTexture3D(rhi, dim, ETextureFormat::R16G16_FLOAT);
        slot.Divergence = CreateFluidTexture3D(rhi, dim, ETextureFormat::R16_FLOAT);
        slot.Pressure[0] = CreateFluidTexture3D(rhi, dim, ETextureFormat::R16_FLOAT);
        slot.Pressure[1] = CreateFluidTexture3D(rhi, dim, ETextureFormat::R16_FLOAT);

        if (!slot.IsAllocated())
        {
            ENGINE_LOG_ERROR("Failed to allocate 3D fluid textures ({}^3).", dim);
            ReleaseSlotTextures(slot);
            return false;
        }

        slot.Preset = preset;
        slot.GridDim = dim;
        slot.VelocityIndex = 0u;
        slot.DensityIndex = 0u;
        slot.PressureIndex = 0u;
        slot.NeedsReset = true;
        return true;
    }

    void FluidSimulationManager::ReleaseSlotTextures(VolumeSlot& slot)
    {
        Safe_Release(slot.Velocity[0]);
        Safe_Release(slot.Velocity[1]);
        Safe_Release(slot.DensityTemp[0]);
        Safe_Release(slot.DensityTemp[1]);
        Safe_Release(slot.Divergence);
        Safe_Release(slot.Pressure[0]);
        Safe_Release(slot.Pressure[1]);
        slot.Owner = entt::null;
        slot.GridDim = 0u;
        slot.VelocityIndex = 0u;
        slot.DensityIndex = 0u;
        slot.PressureIndex = 0u;
        slot.NeedsReset = true;
    }

    FluidSimulationManager::VolumeSlot* FluidSimulationManager::AcquireSlot(
        RHI* rhi, entt::entity entity, EFluidGridResolution preset)
    {
        // 1. 이미 이 엔티티에 할당된 슬롯 재사용
        for (auto& slot : m_Slots)
        {
            if (slot.Owner == entity)
            {
                if (!EnsureSlotTextures(rhi, slot, preset))
                    return nullptr;
                slot.Owner = entity;
                slot.LastUsedFrame = m_FrameCounter;
                return &slot;
            }
        }

        // 2. 빈 슬롯 또는 가장 오래 전에 사용된(LRU) 슬롯 재할당
        VolumeSlot* target = nullptr;
        for (auto& slot : m_Slots)
        {
            if (slot.Owner == entt::null)
            {
                target = &slot;
                break;
            }
            if (!target || slot.LastUsedFrame < target->LastUsedFrame)
                target = &slot;
        }

        if (!target)
            return nullptr;

        if (!EnsureSlotTextures(rhi, *target, preset))
            return nullptr;
        target->Owner = entity;
        target->NeedsReset = true;
        target->LastUsedFrame = m_FrameCounter;
        return target;
    }

    bool FluidSimulationManager::DispatchVolumeSimulation(RHI* rhi, VolumeSlot& slot, const FluidSimParams& params)
    {
        const uint32 groups = GetFluidDispatchGroupCount(slot.GridDim);

        auto swapIdx = [](uint32& idx) { idx = 1u - idx; };

        // Pass 1: Inject (외력 · 분출원 · 부력 · 바람 · Vorticity Confinement)
        {
            const uint32 velIn = slot.VelocityIndex;
            const uint32 velOut = 1u - velIn;
            const uint32 denIn = slot.DensityIndex;
            const uint32 denOut = 1u - denIn;

            const bool ok =
                IsSuccess(rhi->BindPipeline(m_InjectPipeline)) &&
                IsSuccess(rhi->BindConstantBuffer(&params, sizeof(params), 2)) &&
                IsSuccess(rhi->BindTexture(slot.Velocity[velIn], MAX_MATERIAL_TEXTURE_SLOTS)) &&
                IsSuccess(rhi->BindTexture(slot.DensityTemp[denIn], MAX_MATERIAL_TEXTURE_SLOTS + 1u)) &&
                IsSuccess(rhi->BindComputeStorageTexture(slot.Velocity[velOut], 0u)) &&
                IsSuccess(rhi->BindComputeStorageTexture(slot.DensityTemp[denOut], 1u)) &&
                IsSuccess(rhi->Dispatch(groups, groups, groups)) &&
                IsSuccess(rhi->ResourceBarrierUAV(slot.Velocity[velOut])) &&
                IsSuccess(rhi->ResourceBarrierUAV(slot.DensityTemp[denOut]));
            UnbindComputeSlots(rhi);
            if (!ok)
                return false;

            swapIdx(slot.VelocityIndex);
            swapIdx(slot.DensityIndex);
        }

        // Pass 2: Advect (Semi-Lagrangian 이류 + Dissipation)
        {
            const uint32 velIn = slot.VelocityIndex;
            const uint32 velOut = 1u - velIn;
            const uint32 denIn = slot.DensityIndex;
            const uint32 denOut = 1u - denIn;

            const bool ok =
                IsSuccess(rhi->BindPipeline(m_AdvectPipeline)) &&
                IsSuccess(rhi->BindConstantBuffer(&params, sizeof(params), 2)) &&
                IsSuccess(rhi->BindSampler(m_LinearClampSampler)) &&
                IsSuccess(rhi->BindTexture(slot.Velocity[velIn], MAX_MATERIAL_TEXTURE_SLOTS)) &&
                IsSuccess(rhi->BindTexture(slot.DensityTemp[denIn], MAX_MATERIAL_TEXTURE_SLOTS + 1u)) &&
                IsSuccess(rhi->BindComputeStorageTexture(slot.Velocity[velOut], 0u)) &&
                IsSuccess(rhi->BindComputeStorageTexture(slot.DensityTemp[denOut], 1u)) &&
                IsSuccess(rhi->Dispatch(groups, groups, groups)) &&
                IsSuccess(rhi->ResourceBarrierUAV(slot.Velocity[velOut])) &&
                IsSuccess(rhi->ResourceBarrierUAV(slot.DensityTemp[denOut]));
            UnbindComputeSlots(rhi);
            if (!ok)
                return false;

            swapIdx(slot.VelocityIndex);
            swapIdx(slot.DensityIndex);
        }

        // Pass 3: Divergence (발산 계산, 바닥 Solid + 5면 Open 경계)
        {
            const bool ok =
                IsSuccess(rhi->BindPipeline(m_DivergencePipeline)) &&
                IsSuccess(rhi->BindConstantBuffer(&params, sizeof(params), 2)) &&
                IsSuccess(rhi->BindTexture(slot.Velocity[slot.VelocityIndex], MAX_MATERIAL_TEXTURE_SLOTS)) &&
                IsSuccess(rhi->BindComputeStorageTexture(slot.Divergence, 0u)) &&
                IsSuccess(rhi->Dispatch(groups, groups, groups)) &&
                IsSuccess(rhi->ResourceBarrierUAV(slot.Divergence));
            UnbindComputeSlots(rhi);
            if (!ok)
                return false;
        }

        // Pass 4: Pressure Jacobi 반복 (초기화 필요 시 첫 패스에서 0 클리어 후 반복)
        {
            FluidSimParams jacobiParams = params;
            if (params.ResetFlag != 0u)
            {
                const uint32 pOut = slot.PressureIndex;
                const bool cleared =
                    IsSuccess(rhi->BindPipeline(m_PressureJacobiPipeline)) &&
                    IsSuccess(rhi->BindConstantBuffer(&jacobiParams, sizeof(jacobiParams), 2)) &&
                    IsSuccess(rhi->BindTexture(slot.Pressure[1u - pOut], MAX_MATERIAL_TEXTURE_SLOTS)) &&
                    IsSuccess(rhi->BindTexture(slot.Divergence, MAX_MATERIAL_TEXTURE_SLOTS + 1u)) &&
                    IsSuccess(rhi->BindComputeStorageTexture(slot.Pressure[pOut], 0u)) &&
                    IsSuccess(rhi->Dispatch(groups, groups, groups)) &&
                    IsSuccess(rhi->ResourceBarrierUAV(slot.Pressure[pOut]));
                UnbindComputeSlots(rhi);
                if (!cleared)
                    return false;
            }

            jacobiParams.ResetFlag = 0u;
            for (uint32 iter = 0u; iter < m_JacobiIterations; ++iter)
            {
                const uint32 pIn = slot.PressureIndex;
                const uint32 pOut = 1u - pIn;

                const bool ok =
                    IsSuccess(rhi->BindPipeline(m_PressureJacobiPipeline)) &&
                    IsSuccess(rhi->BindConstantBuffer(&jacobiParams, sizeof(jacobiParams), 2)) &&
                    IsSuccess(rhi->BindTexture(slot.Pressure[pIn], MAX_MATERIAL_TEXTURE_SLOTS)) &&
                    IsSuccess(rhi->BindTexture(slot.Divergence, MAX_MATERIAL_TEXTURE_SLOTS + 1u)) &&
                    IsSuccess(rhi->BindComputeStorageTexture(slot.Pressure[pOut], 0u)) &&
                    IsSuccess(rhi->Dispatch(groups, groups, groups)) &&
                    IsSuccess(rhi->ResourceBarrierUAV(slot.Pressure[pOut]));
                UnbindComputeSlots(rhi);
                if (!ok)
                    return false;

                swapIdx(slot.PressureIndex);
            }
        }

        // Pass 5: Project (압력 그래디언트 감산으로 비압축성 속도장 완성)
        {
            const uint32 velIn = slot.VelocityIndex;
            const uint32 velOut = 1u - velIn;

            const bool ok =
                IsSuccess(rhi->BindPipeline(m_ProjectPipeline)) &&
                IsSuccess(rhi->BindConstantBuffer(&params, sizeof(params), 2)) &&
                IsSuccess(rhi->BindTexture(slot.Velocity[velIn], MAX_MATERIAL_TEXTURE_SLOTS)) &&
                IsSuccess(rhi->BindTexture(slot.Pressure[slot.PressureIndex], MAX_MATERIAL_TEXTURE_SLOTS + 1u)) &&
                IsSuccess(rhi->BindComputeStorageTexture(slot.Velocity[velOut], 0u)) &&
                IsSuccess(rhi->Dispatch(groups, groups, groups)) &&
                IsSuccess(rhi->ResourceBarrierUAV(slot.Velocity[velOut]));
            UnbindComputeSlots(rhi);
            if (!ok)
                return false;

            swapIdx(slot.VelocityIndex);
        }

        slot.NeedsReset = false;
        return true;
    }

    void FluidSimulationManager::SimulateFrame(
        RHI* rhi, const entt::registry& registry, const vec3& cameraPosition, f32 dt, f32 elapsedTime)
    {
        m_ActiveViews.clear();
        ++m_FrameCounter;

        const auto selectedEntities = SelectActiveFluidVolumeEntities(registry, cameraPosition, MAX_ACTIVE_FLUID_VOLUMES);
        if (selectedEntities.empty())
        {
            // 씬에 활성 볼륨이 없으면 할당된 슬롯을 회수해 VRAM 비용 0 유지
            for (auto& slot : m_Slots)
            {
                if (slot.IsAllocated())
                    ReleaseSlotTextures(slot);
            }
            return;
        }

        if (!rhi || !EnsurePipelines())
            return;

        // 선택 목록에서 빠진 비활성/삭제 엔티티 슬롯 정리
        for (auto& slot : m_Slots)
        {
            if (slot.Owner == entt::null)
                continue;
            const bool stillSelected = std::find(selectedEntities.begin(), selectedEntities.end(), slot.Owner) != selectedEntities.end();
            if (!stillSelected)
                ReleaseSlotTextures(slot);
        }

        const vec4 sceneWindMotion = ReadSceneWindMotion(FindSceneWind(registry));

        // FoliageInteractorComponent 수집 및 프레임 간 이동 속도 산출
        std::vector<FluidWorldInteractor> worldInteractors;
        std::unordered_map<entt::entity, vec3> nextInteractorPositions;
        const f32 safeDt = (std::isfinite(dt) && dt > 1e-4f) ? std::clamp(dt, 1e-4f, MaxSimulationDt) : 0.0f;
        for (auto [entity, interactor, transform] : registry.view<const FoliageInteractorComponent, const WorldTransformComponent>().each())
        {
            if (!IsComponentEnabled(registry, entity, interactor) ||
                !std::isfinite(interactor.Radius) || interactor.Radius <= 0.0f ||
                !std::isfinite(interactor.Strength) || interactor.Strength <= 0.0f)
                continue;
            const auto* flags = registry.try_get<FlagComponent>(entity);
            if (flags && (!flags->IsActiveInHierarchy() || HasFlag(flags->effectiveFlags, EEntityFlag::Dead)))
                continue;

            const vec3 worldPos(transform.worldMatrix[3]);
            if (!IsFiniteVec3(worldPos))
                continue;

            vec3 velocity(0.0f);
            if (safeDt > 0.0f)
            {
                if (const auto it = m_PrevInteractorPositions.find(entity); it != m_PrevInteractorPositions.end())
                    velocity = (worldPos - it->second) / safeDt;
            }
            nextInteractorPositions.emplace(entity, worldPos);
            worldInteractors.push_back({ worldPos, interactor.Radius, velocity, interactor.Strength });
        }
        m_PrevInteractorPositions = std::move(nextInteractorPositions);

        rhi->BeginPassMetrics(L"FluidSmokeSimulation");
        for (entt::entity entity : selectedEntities)
        {
            const auto* volume = registry.try_get<FluidSmokeVolumeComponent>(entity);
            const auto* transform = registry.try_get<WorldTransformComponent>(entity);
            if (!volume || !transform)
                continue;

            VolumeSlot* slot = AcquireSlot(rhi, entity, volume->GridPreset);
            if (!slot)
                continue;

            const mat4 worldToLocal = glm::inverse(transform->worldMatrix);
            FluidSimParams params = BuildFluidSimParams(
                *volume, transform->worldMatrix, sceneWindMotion, dt, elapsedTime, slot->NeedsReset);
            if (volume->EnableInteractors && !worldInteractors.empty())
                PopulateLocalFluidInteractors(params, worldToLocal, worldInteractors);

            if (params.DeltaTime > 0.0f || slot->NeedsReset)
                DispatchVolumeSimulation(rhi, *slot, params);

            ActiveFluidVolumeView view{};
            view.Entity = entity;
            view.DensityTempSRV = slot->DensityTemp[slot->DensityIndex];
            view.LocalToWorld = transform->worldMatrix;
            view.WorldToLocal = worldToLocal;
            view.BoundsHalfExtents = params.BoundsHalfExtents;
            view.DensityScale = std::clamp(volume->DensityScale, 0.0f, 10.0f);
            view.FogColor = glm::clamp(volume->FogColor, vec3(0.0f), vec3(1.0f));
            view.GridDimension = slot->GridDim;
            m_ActiveViews.push_back(view);
        }
        rhi->EndPassMetrics();
    }
}
