#include "HeroFluidFlipSolver.h"

#include "Functions.h"
#include "MathUtil.h"
#include "PipelineManager.h"
#include "PlatformPath.h"
#include "RHI.h"
#include "RHIBuffer.h"
#include "RHIPipeline.h"
#include "RHISampler.h"
#include "RHITexture.h"
#include "Renderer.h"
#include "ResourceManager.h"
#include "Shader.h"

#include <algorithm>
#include <cmath>

namespace Engine
{
    namespace HeroFluidFlipInternal
    {
        constexpr f32 MaxFlipDt = 1.0f / 45.0f;

        Shader* LoadFlipComputeShader(const wchar_t* key, const wchar_t* file)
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
                ENGINE_LOG_WARN("HeroFluidFlipSolver compute shader unavailable: {}", Unicode::WideToUtf8(file));
                return nullptr;
            }
            return shader;
        }

        RHIPipeline* CreateFlipComputePipeline(const wchar_t* key, const wchar_t* file)
        {
            Shader* shader = LoadFlipComputeShader(key, file);
            if (!shader)
                return nullptr;
            RHIPipelineDesc desc{};
            desc.pipelineType = EPipelineType::Compute;
            desc.computeShader = shader->GetRHIShader();
            return PipelineManager::Get().GetOrCreatePipeline(desc);
        }
    }

    FlipApicParamsGPU BuildFlipApicParams(
        const HeroFluidFlipConfig& config,
        const HeroFluidFlipStepInput& input) noexcept
    {
        FlipApicParamsGPU params{};
        const uint32 dim = std::clamp(config.GridDim, 16u, 64u);
        const vec3 safeBounds = IsFinite(input.BoundsHalfExtents)
            ? glm::clamp(input.BoundsHalfExtents, vec3(0.5f), vec3(100.0f))
            : vec3(8.0f, 10.0f, 8.0f);

        params.BoundsHalfExtents = safeBounds;
        params.DeltaTime = (std::isfinite(input.DeltaTime) && input.DeltaTime > 0.0f)
            ? std::clamp(input.DeltaTime, 0.0f, HeroFluidFlipInternal::MaxFlipDt) : 0.0f;
        params.GravityLocal = IsFinite(input.GravityLocal) ? input.GravityLocal : vec3(0.0f, -9.81f, 0.0f);
        params.FlipRatio = std::isfinite(config.FlipRatio) ? std::clamp(config.FlipRatio, 0.0f, 1.0f) : 0.95f;

        params.GridDimX = dim;
        params.GridDimY = dim;
        params.GridDimZ = dim;
        params.MaxParticles = input.MaxParticles;

        const vec3 domainSize = safeBounds * 2.0f;
        const vec3 cellSize = domainSize / static_cast<f32>(dim);
        params.CellSize = cellSize;
        params.InvCellSizeX = 1.0f / (std::max)(cellSize.x, 1e-4f);
        params.InvCellSizeY = 1.0f / (std::max)(cellSize.y, 1e-4f);
        params.InvCellSizeZ = 1.0f / (std::max)(cellSize.z, 1e-4f);
        params.ParticleRadius = std::isfinite(input.ParticleRadius) ? std::clamp(input.ParticleRadius, 0.02f, 1.0f) : 0.08f;

        uint32 flags = 0u;
        if (input.ResetHistory)
            flags |= FLIP_APIC_FLAG_RESET;
        if (input.CollisionSdf128SRV != nullptr)
            flags |= FLIP_APIC_FLAG_HAS_SDF128;
        if (input.ContainInBox)
            flags |= FLIP_APIC_FLAG_CONTAIN_IN_BOX;
        if (input.TerrainHeightSRV != nullptr)
            flags |= FLIP_APIC_FLAG_HAS_TERRAIN_HEIGHT;
        params.Flags = flags;
        params.PassMode = 0u;
        params.PressureIterIndex = 0u;
        params.AffineBufferBindless = RHI::INVALID_BINDLESS_INDEX;

        params.LocalWindAccel = IsFinite(input.LocalWindAccel) ? input.LocalWindAccel : vec3(0.0f);
        params.SorOmega = std::isfinite(config.SorOmega) ? std::clamp(config.SorOmega, 1.0f, 1.65f) : 1.55f;
        params.MaxVelocity = 35.0f;
        params.TerrainFloorPlane = IsFinite(input.TerrainFloorPlane)
            ? input.TerrainFloorPlane : vec4(0.0f, 1.0f, 0.0f, -safeBounds.y);
        return params;
    }

    HeroFluidFlipSolver::~HeroFluidFlipSolver()
    {
        Shutdown();
    }

    void HeroFluidFlipSolver::Shutdown()
    {
        ReleaseResources();
        m_P2GPipeline = nullptr;
        m_PressurePipeline = nullptr;
        m_G2PPipeline = nullptr;
        m_PipelinesUnavailable = false;
    }

    bool HeroFluidFlipSolver::IsAllocated() const noexcept
    {
        return m_GridAccumBuffer != nullptr &&
            m_AffineBuffers[0] != nullptr && m_AffineBuffers[1] != nullptr &&
            m_VelocityTexA != nullptr && m_VelocityTexPrev != nullptr &&
            m_PressureTexA != nullptr && m_PressureTexB != nullptr;
    }

    uint64 HeroFluidFlipSolver::GetAllocatedVramBytes() const noexcept
    {
        if (!IsAllocated())
            return 0ull;
        const uint64 dim = static_cast<uint64>(m_AllocatedGridDim);
        const uint64 cells = dim * dim * dim;
        const uint64 accumBytes = cells * 16ull;
        const uint64 velTexBytes = cells * 8ull * 2ull;
        const uint64 pressureTexBytes = cells * 4ull * 2ull;
        const uint64 affineBytes = static_cast<uint64>(m_AllocatedMaxParticles) * sizeof(GpuFlipParticleAffine) * 2ull;
        return accumBytes + velTexBytes + pressureTexBytes + affineBytes;
    }

    bool HeroFluidFlipSolver::EnsurePipelines()
    {
        if (m_PipelinesUnavailable)
            return false;
        if (m_P2GPipeline && m_PressurePipeline && m_G2PPipeline)
            return true;

        const auto* rhi = Renderer::IsCreated() ? Renderer::Get().GetRHI() : nullptr;
        if (!rhi || !rhi->GetCapabilities().SupportsCompute || !rhi->GetCapabilities().SupportsStorageTextures)
        {
            m_PipelinesUnavailable = true;
            return false;
        }

        if (!m_P2GPipeline)
            m_P2GPipeline = HeroFluidFlipInternal::CreateFlipComputePipeline(
                L"Resources/Shader/flipApicP2GCS", L"flipApicP2GCS.cso");
        if (!m_PressurePipeline)
            m_PressurePipeline = HeroFluidFlipInternal::CreateFlipComputePipeline(
                L"Resources/Shader/flipApicPressureCS", L"flipApicPressureCS.cso");
        if (!m_G2PPipeline)
            m_G2PPipeline = HeroFluidFlipInternal::CreateFlipComputePipeline(
                L"Resources/Shader/flipApicG2PCS", L"flipApicG2PCS.cso");

        if (!m_P2GPipeline || !m_PressurePipeline || !m_G2PPipeline)
        {
            m_PipelinesUnavailable = true;
            return false;
        }
        return true;
    }

    bool HeroFluidFlipSolver::EnsureResources(RHI* rhi, uint32 gridDim, uint32 maxParticles)
    {
        if (!rhi || gridDim < 16u || maxParticles == 0u)
            return false;
        if (IsAllocated() && m_AllocatedGridDim == gridDim && m_AllocatedMaxParticles == maxParticles)
            return true;

        ReleaseResources();

        const uint32 cellCount = gridDim * gridDim * gridDim;
        const uint32 accumBytes = cellCount * 16u; // 4 x uint32 fixed-point (sumUx, sumUy, sumUz, sumW)
        const uint32 affineBytes = maxParticles * static_cast<uint32>(sizeof(GpuFlipParticleAffine));

        m_GridAccumBuffer = rhi->CreateBuffer(nullptr, accumBytes, sizeof(uint32), ERHIBufferType::Storage);
        m_AffineBuffers[0] = rhi->CreateBuffer(nullptr, affineBytes, sizeof(GpuFlipParticleAffine), ERHIBufferType::Storage);
        m_AffineBuffers[1] = rhi->CreateBuffer(nullptr, affineBytes, sizeof(GpuFlipParticleAffine), ERHIBufferType::Storage);

        auto createTex3D = [&](ETextureFormat fmt) -> RHITexture*
        {
            RHITextureDesc desc{};
            desc.width = gridDim;
            desc.height = gridDim;
            desc.depth = gridDim;
            desc.mipLevels = 1u;
            desc.arraySize = 1u;
            desc.sampleCount = ETextureSampleCount::TextureSampleCount1;
            desc.dimension = ETextureDimension::Texture3D;
            desc.format = fmt;
            desc.usage = ETextureUsage::Sampler | ETextureUsage::ComputeReadWrite;
            return rhi->CreateTexture(desc);
        };

        m_VelocityTexA = createTex3D(ETextureFormat::R16G16B16A16_FLOAT);
        m_VelocityTexPrev = createTex3D(ETextureFormat::R16G16B16A16_FLOAT);
        m_PressureTexA = createTex3D(ETextureFormat::R16G16_FLOAT);
        m_PressureTexB = createTex3D(ETextureFormat::R16G16_FLOAT);

        if (!IsAllocated())
        {
            ENGINE_LOG_ERROR("HeroFluidFlipSolver: failed to allocate {}^3 MAC grid ({} particles).", gridDim, maxParticles);
            ReleaseResources();
            return false;
        }

        m_AllocatedGridDim = gridDim;
        m_AllocatedMaxParticles = maxParticles;
        m_ReadAffineIndex = 0u;
        m_HasValidAffineHistory = false;
        return true;
    }

    void HeroFluidFlipSolver::ReleaseResources()
    {
        Safe_Release(m_GridAccumBuffer);
        Safe_Release(m_AffineBuffers[0]);
        Safe_Release(m_AffineBuffers[1]);
        Safe_Release(m_VelocityTexA);
        Safe_Release(m_VelocityTexPrev);
        Safe_Release(m_PressureTexA);
        Safe_Release(m_PressureTexB);
        m_AllocatedGridDim = 0u;
        m_AllocatedMaxParticles = 0u;
        m_ReadAffineIndex = 0u;
        m_HasValidAffineHistory = false;
    }

    bool HeroFluidFlipSolver::DispatchStep(
        RHI* rhi,
        RHIBuffer* particleBuffer,
        const HeroFluidFlipConfig& config,
        const HeroFluidFlipStepInput& input)
    {
        if (!rhi || !particleBuffer || input.MaxParticles == 0u || input.DeltaTime <= 0.0f)
            return false;

        const uint32 gridDim = std::clamp(config.GridDim, 16u, 64u);
        if (!EnsurePipelines() || !EnsureResources(rhi, gridDim, input.MaxParticles))
            return false;

        if (input.ResetHistory)
            m_HasValidAffineHistory = false;

        FlipApicParamsGPU params = BuildFlipApicParams(config, input);
        const uint32 writeAffineIndex = 1u - m_ReadAffineIndex;
        if (m_HasValidAffineHistory)
        {
            // m_AffineBuffers[m_ReadAffineIndex] was written on a previous frame (decayed to COMMON);
            // read it via space5 Bindless while G2P writes the new frame's C_p to m_AffineBuffers[writeAffineIndex].
            const uint32 bindlessIdx = rhi->GetBindlessIndex(m_AffineBuffers[m_ReadAffineIndex]);
            if (bindlessIdx != RHI::INVALID_BINDLESS_INDEX)
            {
                params.AffineBufferBindless = bindlessIdx;
                params.Flags |= FLIP_APIC_FLAG_HAS_AFFINE_HISTORY;
            }
        }

        const uint32 cellCount = gridDim * gridDim * gridDim;
        const uint32 cellGroups1D = (cellCount + PBF_WORKGROUP_SIZE - 1u) / PBF_WORKGROUP_SIZE;
        const uint32 particleGroups = GetParticleFluidDispatchGroups(input.MaxParticles);
        const uint32 gridGroups3D = (gridDim + 7u) / 8u;

        // Pass 1a: P2G Clear Grid Accumulators (bind dummy 3D UAVs at u2/u3 to keep DX12 dimension parity clean)
        params.PassMode = 0u;
        bool ok =
            IsSuccess(rhi->BindPipeline(m_P2GPipeline)) &&
            IsSuccess(rhi->BindConstantBuffer(&params, sizeof(params), 2)) &&
            IsSuccess(rhi->BindTexture(m_PressureTexA, MAX_MATERIAL_TEXTURE_SLOTS)) &&
            IsSuccess(rhi->BindComputeStorageBuffer(particleBuffer, 0u)) &&
            IsSuccess(rhi->BindComputeStorageBuffer(m_GridAccumBuffer, 1u)) &&
            IsSuccess(rhi->BindComputeStorageTexture(m_VelocityTexA, 0u)) &&
            IsSuccess(rhi->BindComputeStorageTexture(m_VelocityTexPrev, 1u)) &&
            IsSuccess(rhi->Dispatch(cellGroups1D, 1u, 1u)) &&
            IsSuccess(rhi->ResourceBarrierUAV(m_GridAccumBuffer));
        rhi->BindComputeStorageTexture(nullptr, 0u);
        rhi->BindComputeStorageTexture(nullptr, 1u);
        if (!ok)
        {
            rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS);
            return false;
        }

        // Pass 1b: P2G APIC Quadratic B-Spline Momentum Scatter
        params.PassMode = 1u;
        ok =
            IsSuccess(rhi->BindConstantBuffer(&params, sizeof(params), 2)) &&
            IsSuccess(rhi->BindComputeStorageBuffer(particleBuffer, 0u)) &&
            IsSuccess(rhi->BindComputeStorageBuffer(m_GridAccumBuffer, 1u)) &&
            IsSuccess(rhi->BindComputeStorageTexture(m_VelocityTexA, 0u)) &&
            IsSuccess(rhi->BindComputeStorageTexture(m_VelocityTexPrev, 1u)) &&
            IsSuccess(rhi->Dispatch(particleGroups, 1u, 1u)) &&
            IsSuccess(rhi->ResourceBarrierUAV(m_GridAccumBuffer));
        rhi->BindComputeStorageTexture(nullptr, 0u);
        rhi->BindComputeStorageTexture(nullptr, 1u);
        if (!ok)
        {
            rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS);
            return false;
        }

        // Pass 1c: P2G Normalize + Solid Cell Classification (optional 128^3 SDF + Terrain Heightmap)
        params.PassMode = 2u;
        if (input.LinearClampSampler)
            rhi->BindSampler(input.LinearClampSampler);
        rhi->BindTexture(input.CollisionSdf128SRV ? input.CollisionSdf128SRV : m_PressureTexA, MAX_MATERIAL_TEXTURE_SLOTS);
        if (input.TerrainHeightSRV)
            rhi->BindTexture(input.TerrainHeightSRV, MAX_MATERIAL_TEXTURE_SLOTS + 1u);

        ok =
            IsSuccess(rhi->BindConstantBuffer(&params, sizeof(params), 2)) &&
            IsSuccess(rhi->BindComputeStorageBuffer(particleBuffer, 0u)) &&
            IsSuccess(rhi->BindComputeStorageBuffer(m_GridAccumBuffer, 1u)) &&
            IsSuccess(rhi->BindComputeStorageTexture(m_VelocityTexA, 0u)) &&
            IsSuccess(rhi->BindComputeStorageTexture(m_VelocityTexPrev, 1u)) &&
            IsSuccess(rhi->Dispatch(cellGroups1D, 1u, 1u)) &&
            IsSuccess(rhi->ResourceBarrierUAV(m_VelocityTexA)) &&
            IsSuccess(rhi->ResourceBarrierUAV(m_VelocityTexPrev));

        rhi->BindComputeStorageTexture(nullptr, 0u);
        rhi->BindComputeStorageTexture(nullptr, 1u);
        rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS);
        if (input.TerrainHeightSRV)
            rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS + 1u);
        if (!ok)
            return false;

        // Pass 2a: Compute MAC Divergence & Zero Pressure (m_VelocityTexPrev -> m_PressureTexA)
        params.PassMode = 0u;
        ok =
            IsSuccess(rhi->BindPipeline(m_PressurePipeline)) &&
            IsSuccess(rhi->BindConstantBuffer(&params, sizeof(params), 2)) &&
            IsSuccess(rhi->BindTexture(m_VelocityTexPrev, MAX_MATERIAL_TEXTURE_SLOTS)) &&
            IsSuccess(rhi->BindTexture(m_PressureTexB, MAX_MATERIAL_TEXTURE_SLOTS + 1u)) &&
            IsSuccess(rhi->BindComputeStorageTexture(m_PressureTexA, 0u)) &&
            IsSuccess(rhi->BindComputeStorageTexture(m_VelocityTexA, 1u)) &&
            IsSuccess(rhi->Dispatch(gridGroups3D, gridGroups3D, gridGroups3D)) &&
            IsSuccess(rhi->ResourceBarrierUAV(m_PressureTexA));
        rhi->BindComputeStorageTexture(nullptr, 0u);
        rhi->BindComputeStorageTexture(nullptr, 1u);
        rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS + 1u);
        if (!ok)
        {
            rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS);
            return false;
        }

        // Pass 2b: Red-Black SOR Divergence-Free Pressure Projection Iterations (ping-pong PressureA <-> PressureB)
        const uint32 pressureIters = std::clamp(config.PressureIterations, 4u, 32u);
        RHITexture* pressureRead = m_PressureTexA;
        RHITexture* pressureWrite = m_PressureTexB;
        params.PassMode = 1u;
        for (uint32 iter = 0u; iter < pressureIters; ++iter)
        {
            params.PressureIterIndex = iter;
            ok =
                IsSuccess(rhi->BindConstantBuffer(&params, sizeof(params), 2)) &&
                IsSuccess(rhi->BindTexture(m_VelocityTexPrev, MAX_MATERIAL_TEXTURE_SLOTS)) &&
                IsSuccess(rhi->BindTexture(pressureRead, MAX_MATERIAL_TEXTURE_SLOTS + 1u)) &&
                IsSuccess(rhi->BindComputeStorageTexture(pressureWrite, 0u)) &&
                IsSuccess(rhi->BindComputeStorageTexture(m_VelocityTexA, 1u)) &&
                IsSuccess(rhi->Dispatch(gridGroups3D, gridGroups3D, gridGroups3D)) &&
                IsSuccess(rhi->ResourceBarrierUAV(pressureWrite));
            rhi->BindComputeStorageTexture(nullptr, 0u);
            rhi->BindComputeStorageTexture(nullptr, 1u);
            rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS + 1u);
            if (!ok)
            {
                rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS);
                return false;
            }
            std::swap(pressureRead, pressureWrite);
        }

        // Pass 2c: Pressure Gradient Projection -> Divergence-Free Velocity (m_VelocityTexPrev + pressureRead -> m_VelocityTexA)
        params.PassMode = 2u;
        ok =
            IsSuccess(rhi->BindConstantBuffer(&params, sizeof(params), 2)) &&
            IsSuccess(rhi->BindTexture(m_VelocityTexPrev, MAX_MATERIAL_TEXTURE_SLOTS)) &&
            IsSuccess(rhi->BindTexture(pressureRead, MAX_MATERIAL_TEXTURE_SLOTS + 1u)) &&
            IsSuccess(rhi->BindComputeStorageTexture(pressureWrite, 0u)) &&
            IsSuccess(rhi->BindComputeStorageTexture(m_VelocityTexA, 1u)) &&
            IsSuccess(rhi->Dispatch(gridGroups3D, gridGroups3D, gridGroups3D)) &&
            IsSuccess(rhi->ResourceBarrierUAV(m_VelocityTexA));
        rhi->BindComputeStorageTexture(nullptr, 0u);
        rhi->BindComputeStorageTexture(nullptr, 1u);
        rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS);
        rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS + 1u);
        if (!ok)
            return false;

        // Pass 3: G2P FLIP/PIC Velocity Blend + APIC Affine Matrix Update + Optional 128^3 SDF Push-Out
        if (input.LinearClampSampler)
            rhi->BindSampler(input.LinearClampSampler);
        ok =
            IsSuccess(rhi->BindPipeline(m_G2PPipeline)) &&
            IsSuccess(rhi->BindConstantBuffer(&params, sizeof(params), 2)) &&
            IsSuccess(rhi->BindTexture(m_VelocityTexA, MAX_MATERIAL_TEXTURE_SLOTS)) &&
            IsSuccess(rhi->BindTexture(m_VelocityTexPrev, MAX_MATERIAL_TEXTURE_SLOTS + 1u)) &&
            IsSuccess(rhi->BindTexture(input.CollisionSdf128SRV ? input.CollisionSdf128SRV : m_PressureTexA, MAX_MATERIAL_TEXTURE_SLOTS + 2u)) &&
            IsSuccess(rhi->BindComputeStorageBuffer(particleBuffer, 0u)) &&
            IsSuccess(rhi->BindComputeStorageBuffer(m_AffineBuffers[writeAffineIndex], 1u)) &&
            IsSuccess(rhi->Dispatch(particleGroups, 1u, 1u)) &&
            IsSuccess(rhi->ResourceBarrierUAV(particleBuffer)) &&
            IsSuccess(rhi->ResourceBarrierUAV(m_AffineBuffers[writeAffineIndex]));

        rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS);
        rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS + 1u);
        rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS + 2u);

        if (ok)
        {
            m_ReadAffineIndex = writeAffineIndex;
            m_HasValidAffineHistory = true;
        }
        return ok;
    }
}
