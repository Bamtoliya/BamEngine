#include "ParticleFluidSimulationManager.h"

#include "ComponentEnable.h"
#include "FlagComponent.h"
#include "PipelineManager.h"
#include "PlatformPath.h"
#include "RHI.h"
#include "RHIBuffer.h"
#include "RHITexture.h"
#include "Renderer.h"
#include "ResourceManager.h"
#include "SamplerManager.h"
#include "SceneEnvironment.h"
#include "Shader.h"
#include "TerrainUtility.h"
#include "WaterQuery.h"
#include "WindComponent.h"
#include "WorldTransformComponent.h"

#include <glm/gtc/matrix_inverse.hpp>
#include <algorithm>
#include <cmath>

namespace Engine
{
    namespace
    {
        constexpr f32 PbfPi = 3.14159265358979323846f;
        constexpr f32 MaxPbfDt = 1.0f / 45.0f;

        // pbfSsfr.hlsli의 SsfrParams (224 bytes)
        struct SsfrParams
        {
            mat4 LocalToWorld{ 1.0f };
            mat4 View{ 1.0f };
            mat4 ViewProj{ 1.0f };

            uint32 ScreenWidth = 0u;
            uint32 ScreenHeight = 0u;
            uint32 MaxParticles = 0u;
            f32 ParticleRadius = 0.08f;

            f32 ProjY = 1.0f;
            f32 BlurDirX = 1.0f;
            f32 BlurDirY = 0.0f;
            uint32 PassIndex = 0u;
        };
        static_assert(sizeof(SsfrParams) == 224, "SsfrParams must match pbfSsfr.hlsli (224 bytes)");

        bool IsFiniteVec3(const vec3& v) noexcept
        {
            return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
        }

        mat3 ExtractOrthonormalBasis(const mat4& worldMatrix) noexcept
        {
            vec3 ax(worldMatrix[0]);
            vec3 ay(worldMatrix[1]);
            vec3 az(worldMatrix[2]);
            const f32 lx = glm::length(ax);
            const f32 ly = glm::length(ay);
            const f32 lz = glm::length(az);
            ax = (std::isfinite(lx) && lx > 1e-5f) ? (ax / lx) : vec3(1.0f, 0.0f, 0.0f);
            ay = (std::isfinite(ly) && ly > 1e-5f) ? (ay / ly) : vec3(0.0f, 1.0f, 0.0f);
            az = (std::isfinite(lz) && lz > 1e-5f) ? (az / lz) : vec3(0.0f, 0.0f, 1.0f);
            return mat3(ax, ay, az);
        }

        Shader* LoadPbfShader(const wchar_t* key, const wchar_t* file)
        {
            auto& resources = ResourceManager::Get();
            auto handle = resources.GetResourceHandle<Shader>(key);
            if (!handle.Get())
            {
                ShaderDesc desc{};
                desc.Key = key;
                desc.dxilPath = (PlatformPath::GetEngineResourceRoot() / "Shader" / "bin" / "dxil" / file).wstring();
                desc.Path = desc.dxilPath;
                desc.shaderType = EShaderType::Compute;
                handle = resources.LoadResource<Shader>(&desc);
            }
            Shader* shader = handle.Get();
            if (!shader || !shader->GetRHIShader())
            {
                ENGINE_LOG_ERROR("PBF compute shader is not available: {}", Unicode::WideToUtf8(file));
                return nullptr;
            }
            return shader;
        }

        RHIPipeline* CreatePbfComputePipeline(const wchar_t* key, const wchar_t* file)
        {
            Shader* shader = LoadPbfShader(key, file);
            if (!shader)
                return nullptr;
            RHIPipelineDesc desc{};
            desc.pipelineType = EPipelineType::Compute;
            desc.computeShader = shader->GetRHIShader();
            return PipelineManager::Get().GetOrCreatePipeline(desc);
        }
    }

    PbfSimParams BuildPbfSimParams(
        const ParticleFluidVolumeComponent& volume,
        const mat4& worldMatrix,
        const vec4& sceneWindMotion,
        f32 dt,
        f32 elapsedTime,
        uint32 spawnStart,
        uint32 spawnCount,
        uint32 frameSeed,
        bool reset) noexcept
    {
        PbfSimParams params{};
        const uint32 maxParticles = GetParticleFluidMaxCount(volume.ParticleBudget);
        params.MaxParticles = maxParticles;
        params.SpawnStartIndex = spawnStart % maxParticles;
        params.SpawnCount = std::min(spawnCount, maxParticles);
        params.DeltaTime = (std::isfinite(dt) && dt > 0.0f) ? std::clamp(dt, 0.0f, MaxPbfDt) : 0.0f;

        const vec3 safeBounds = IsFiniteVec3(volume.BoundsHalfExtents)
            ? glm::clamp(volume.BoundsHalfExtents, vec3(0.5f), vec3(100.0f))
            : vec3(8.0f, 10.0f, 8.0f);
        params.BoundsHalfExtents = safeBounds;

        const f32 radius = std::isfinite(volume.ParticleRadius) ? std::clamp(volume.ParticleRadius, 0.02f, 1.0f) : 0.08f;
        const f32 h = GetParticleFluidKernelRadius(radius);
        params.ParticleRadius = radius;
        params.KernelRadius = h;
        params.InvKernelRadius = 1.0f / h;

        params.EmitterOffset = IsFiniteVec3(volume.EmitterOffset) ? volume.EmitterOffset : vec3(0.0f, 8.0f, 0.0f);
        params.EmitterHalfExtents = IsFiniteVec3(volume.EmitterHalfExtents)
            ? glm::clamp(volume.EmitterHalfExtents, vec3(0.05f), vec3(50.0f))
            : vec3(2.5f, 0.4f, 0.6f);

        const f32 restDensity = std::isfinite(volume.RestDensity) ? std::clamp(volume.RestDensity, 100.0f, 5000.0f) : 1000.0f;
        params.RestDensity = restDensity;
        params.InitialVelocity = IsFiniteVec3(volume.InitialVelocity) ? volume.InitialVelocity : vec3(0.0f, -2.0f, 2.0f);
        params.Viscosity = std::isfinite(volume.Viscosity) ? std::clamp(volume.Viscosity, 0.0f, 1.0f) : 0.04f;
        params.SurfaceTension = std::isfinite(volume.SurfaceTension) ? std::clamp(volume.SurfaceTension, 0.0f, 0.1f) : 0.002f;

        const mat3 basis = ExtractOrthonormalBasis(worldMatrix);
        const mat3 invBasis = glm::transpose(basis);
        params.GravityLocal = invBasis * vec3(0.0f, -9.81f, 0.0f);

        vec3 localWind(0.0f);
        if (volume.UseSceneWind)
        {
            const f32 speed = std::isfinite(sceneWindMotion.z) ? std::max(sceneWindMotion.z, 0.0f) : 0.0f;
            const f32 strength = std::isfinite(sceneWindMotion.w) ? std::max(sceneWindMotion.w, 0.0f) : 0.0f;
            const vec3 worldWind(
                std::isfinite(sceneWindMotion.x) ? sceneWindMotion.x * speed * strength : 0.0f,
                0.0f,
                std::isfinite(sceneWindMotion.y) ? sceneWindMotion.y * speed * strength : 0.0f);
            localWind = invBasis * worldWind;
        }
        params.LocalWindAccel = localWind;

        params.ElapsedTime = std::isfinite(elapsedTime) ? elapsedTime : 0.0f;
        params.LiquidColor = IsFiniteVec3(volume.LiquidColor) ? glm::clamp(volume.LiquidColor, vec3(0.0f), vec3(1.0f)) : vec3(0.12f, 0.42f, 0.52f);
        params.EmitterShape = static_cast<uint32>(volume.EmitterShape);
        params.HashTableSize = PBF_HASH_TABLE_SIZE;

        uint32 flags = 0u;
        if (reset) flags |= PBF_FLAG_RESET;
        if (volume.EnableTerrainCollision) flags |= PBF_FLAG_TERRAIN_COLLISION;
        if (volume.EnableWhitewater) flags |= PBF_FLAG_WHITEWATER;
        if (volume.ContainInBox) flags |= PBF_FLAG_CONTAIN_IN_BOX;
        params.Flags = flags;
        params.FrameSeed = frameSeed;
        params.InteractorCount = 0u;

        // 3D SPH 표준 커널 계수 (Poly6 & Spiky Gradient)
        const f32 h3 = h * h * h;
        const f32 h6 = h3 * h3;
        const f32 h9 = h6 * h3;
        params.Poly6Coeff = 315.0f / (64.0f * PbfPi * h9);
        params.SpikyGradCoeff = -45.0f / (PbfPi * h6);
        params.ParticleMass = restDensity * (4.0f / 3.0f) * PbfPi * (radius * radius * radius) * 0.72f;

        params.TerrainFloorPlane = vec4(0.0f, 1.0f, 0.0f, -safeBounds.y);
        // PadParams.x: 0 = DebugSpheres(샤프 구), 1 = Smooth-Min 액체 표면
        params.PadParams.x = (volume.SurfaceMode == EParticleFluidSurfaceMode::DebugSpheres) ? 0.0f : 1.0f;
        return params;
    }

    std::vector<entt::entity> SelectActiveParticleFluidEntities(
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

        auto view = registry.view<const ParticleFluidVolumeComponent, const WorldTransformComponent>();
        for (auto [entity, volume, transform] : view.each())
        {
            if (!IsComponentEnabled(registry, entity, volume))
                continue;
            if (!IsFiniteVec3(volume.BoundsHalfExtents) ||
                volume.BoundsHalfExtents.x <= 0.0f || volume.BoundsHalfExtents.y <= 0.0f || volume.BoundsHalfExtents.z <= 0.0f)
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

    uint32 PopulatePbfLocalInteractors(
        PbfSimParams& params,
        const mat4& worldToLocal,
        const std::vector<PbfWorldInteractor>& worldInteractors) noexcept
    {
        params.InteractorCount = 0u;
        if (worldInteractors.empty())
            return 0u;

        const f32 sx = glm::length(vec3(worldToLocal[0]));
        const f32 sy = glm::length(vec3(worldToLocal[1]));
        const f32 sz = glm::length(vec3(worldToLocal[2]));
        const f32 invScale = (sx + sy + sz) * (1.0f / 3.0f);
        const f32 radiusScale = (std::isfinite(invScale) && invScale > 1e-4f) ? invScale : 1.0f;

        uint32 count = 0u;
        for (const auto& src : worldInteractors)
        {
            if (count >= PBF_MAX_INTERACTORS)
                break;
            if (!IsFiniteVec3(src.WorldPosition) || !std::isfinite(src.Radius) || src.Radius <= 0.0f ||
                !std::isfinite(src.Strength) || src.Strength <= 0.0f)
                continue;

            const vec3 localPos = vec3(worldToLocal * vec4(src.WorldPosition, 1.0f));
            const f32 localRadius = std::clamp(src.Radius * radiusScale, 0.05f, 50.0f);
            const vec3 margin = params.BoundsHalfExtents + vec3(localRadius * 1.5f);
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

    ParticleFluidSimulationManager::~ParticleFluidSimulationManager()
    {
        Shutdown();
    }

    void ParticleFluidSimulationManager::Shutdown()
    {
        for (auto& slot : m_Slots)
            ReleaseSlotBuffers(slot);
        ReleaseSsfrTextures();
        m_ActiveViews.clear();
        m_PrevInteractorPositions.clear();
        m_PredictPipeline = nullptr;
        m_HashClearPipeline = nullptr;
        m_HashBuildPipeline = nullptr;
        m_DensityLambdaPipeline = nullptr;
        m_SolveDeltaPosPipeline = nullptr;
        m_FinalizeVelocityPipeline = nullptr;
        m_SplatSdfPipeline = nullptr;
        m_SsfrClearPipeline = nullptr;
        m_SsfrSplatPipeline = nullptr;
        m_SsfrSmoothPipeline = nullptr;
        m_LinearClampSampler = nullptr;
        m_HasActiveSsfrVolumes = false;
        m_PipelinesUnavailable = false;
    }

    uint32 ParticleFluidSimulationManager::GetAllocatedSlotCount() const noexcept
    {
        uint32 count = 0u;
        for (const auto& slot : m_Slots)
        {
            if (slot.IsAllocated())
                ++count;
        }
        return count;
    }

    void ParticleFluidSimulationManager::SetSolverIterations(uint32 iterations) noexcept
    {
        m_SolverIterations = std::clamp(iterations, 1u, MaxSolverIterations);
    }

    bool ParticleFluidSimulationManager::EnsurePipelines()
    {
        if (m_PipelinesUnavailable)
            return false;
        if (m_PredictPipeline && m_HashClearPipeline && m_HashBuildPipeline &&
            m_DensityLambdaPipeline && m_SolveDeltaPosPipeline && m_FinalizeVelocityPipeline &&
            m_SplatSdfPipeline && m_SsfrClearPipeline && m_SsfrSplatPipeline && m_SsfrSmoothPipeline &&
            m_LinearClampSampler)
            return true;

        if (!Renderer::IsCreated() || Renderer::Get().GetRHIType() != ERHIType::DirectX12)
        {
            ENGINE_LOG_WARN("GPU particle fluid (PBF) simulation requires DirectX12 compute storage buffers; skipping.");
            m_PipelinesUnavailable = true;
            return false;
        }

        if (!m_PredictPipeline)
            m_PredictPipeline = CreatePbfComputePipeline(L"Resources/Shader/pbfPredictCS", L"pbfPredictCS.cso");
        if (!m_HashClearPipeline)
            m_HashClearPipeline = CreatePbfComputePipeline(L"Resources/Shader/pbfHashClearCS", L"pbfHashClearCS.cso");
        if (!m_HashBuildPipeline)
            m_HashBuildPipeline = CreatePbfComputePipeline(L"Resources/Shader/pbfHashBuildCS", L"pbfHashBuildCS.cso");
        if (!m_DensityLambdaPipeline)
            m_DensityLambdaPipeline = CreatePbfComputePipeline(L"Resources/Shader/pbfDensityLambdaCS", L"pbfDensityLambdaCS.cso");
        if (!m_SolveDeltaPosPipeline)
            m_SolveDeltaPosPipeline = CreatePbfComputePipeline(L"Resources/Shader/pbfSolveDeltaPosCS", L"pbfSolveDeltaPosCS.cso");
        if (!m_FinalizeVelocityPipeline)
            m_FinalizeVelocityPipeline = CreatePbfComputePipeline(L"Resources/Shader/pbfFinalizeVelocityCS", L"pbfFinalizeVelocityCS.cso");
        if (!m_SplatSdfPipeline)
            m_SplatSdfPipeline = CreatePbfComputePipeline(L"Resources/Shader/pbfSplatSdfCS", L"pbfSplatSdfCS.cso");
        if (!m_SsfrClearPipeline)
            m_SsfrClearPipeline = CreatePbfComputePipeline(L"Resources/Shader/pbfSsfrClearCS", L"pbfSsfrClearCS.cso");
        if (!m_SsfrSplatPipeline)
            m_SsfrSplatPipeline = CreatePbfComputePipeline(L"Resources/Shader/pbfSsfrSplatCS", L"pbfSsfrSplatCS.cso");
        if (!m_SsfrSmoothPipeline)
            m_SsfrSmoothPipeline = CreatePbfComputePipeline(L"Resources/Shader/pbfSsfrSmoothCS", L"pbfSsfrSmoothCS.cso");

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

        if (!m_PredictPipeline || !m_HashClearPipeline || !m_HashBuildPipeline ||
            !m_DensityLambdaPipeline || !m_SolveDeltaPosPipeline || !m_FinalizeVelocityPipeline ||
            !m_SplatSdfPipeline || !m_SsfrClearPipeline || !m_SsfrSplatPipeline || !m_SsfrSmoothPipeline ||
            !m_LinearClampSampler)
        {
            m_PipelinesUnavailable = true;
            return false;
        }
        return true;
    }

    bool ParticleFluidSimulationManager::EnsureSlotBuffers(RHI* rhi, VolumeSlot& slot, EParticleFluidBudget budget)
    {
        const uint32 maxParticles = GetParticleFluidMaxCount(budget);
        if (slot.IsAllocated() && slot.MaxParticles == maxParticles && slot.Budget == budget)
            return true;

        ReleaseSlotBuffers(slot);

        const uint32 particleBufBytes = maxParticles * static_cast<uint32>(sizeof(GpuFluidParticleState));
        const uint32 hashBufBytes = (PBF_HASH_TABLE_SIZE + maxParticles) * static_cast<uint32>(sizeof(uint32));
        slot.ParticleBuffer = rhi->CreateBuffer(nullptr, particleBufBytes, sizeof(GpuFluidParticleState), ERHIBufferType::Storage);
        slot.HashGridBuffer = rhi->CreateBuffer(nullptr, hashBufBytes, sizeof(uint32), ERHIBufferType::Storage);

        RHITextureDesc sdfDesc{};
        sdfDesc.width = PBF_SDF_GRID_DIMENSION;
        sdfDesc.height = PBF_SDF_GRID_DIMENSION;
        sdfDesc.depth = PBF_SDF_GRID_DIMENSION;
        sdfDesc.mipLevels = 1u;
        sdfDesc.arraySize = 1u;
        sdfDesc.sampleCount = ETextureSampleCount::TextureSampleCount1;
        sdfDesc.dimension = ETextureDimension::Texture3D;
        sdfDesc.format = ETextureFormat::R16G16_FLOAT;
        sdfDesc.usage = ETextureUsage::Sampler | ETextureUsage::ComputeReadWrite;
        slot.SdfVolume = rhi->CreateTexture(sdfDesc);

        if (!slot.IsAllocated())
        {
            ENGINE_LOG_ERROR("Failed to allocate PBF particle fluid buffers ({} particles).", maxParticles);
            ReleaseSlotBuffers(slot);
            return false;
        }

        slot.Budget = budget;
        slot.MaxParticles = maxParticles;
        slot.SpawnCursor = 0u;
        slot.SpawnAccumulator = 0.0f;
        slot.NeedsReset = true;
        return true;
    }

    void ParticleFluidSimulationManager::EnsureSlotTerrainHeightmap(
        RHI* rhi, const entt::registry& registry, VolumeSlot& slot,
        const mat4& worldMatrix, const mat4& worldToLocal, const vec3& halfExtents)
    {
        const vec3 origin(worldMatrix[3]);
        const bool moved = !slot.TerrainHeightTex ||
            glm::length(origin - slot.BakedTerrainOrigin) > 0.25f ||
            glm::length(halfExtents - slot.BakedTerrainExtents) > 0.1f;
        if (!moved)
            return;

        if (!slot.TerrainHeightTex)
        {
            RHITextureDesc hDesc{};
            hDesc.width = PBF_TERRAIN_HEIGHTMAP_DIM;
            hDesc.height = PBF_TERRAIN_HEIGHTMAP_DIM;
            hDesc.depth = 1u;
            hDesc.mipLevels = 1u;
            hDesc.arraySize = 1u;
            hDesc.dimension = ETextureDimension::Texture2D;
            hDesc.format = ETextureFormat::R32_FLOAT;
            hDesc.usage = ETextureUsage::Sampler;
            slot.TerrainHeightTex = rhi->CreateTexture(hDesc);
        }
        if (!slot.TerrainHeightTex)
            return;

        std::vector<f32> heights(static_cast<size_t>(PBF_TERRAIN_HEIGHTMAP_DIM) * PBF_TERRAIN_HEIGHTMAP_DIM, -halfExtents.y);
        bool anyTerrain = false;
        for (uint32 z = 0u; z < PBF_TERRAIN_HEIGHTMAP_DIM; ++z)
        {
            const f32 v = (static_cast<f32>(z) + 0.5f) / static_cast<f32>(PBF_TERRAIN_HEIGHTMAP_DIM);
            const f32 lz = (v * 2.0f - 1.0f) * halfExtents.z;
            for (uint32 x = 0u; x < PBF_TERRAIN_HEIGHTMAP_DIM; ++x)
            {
                const f32 u = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(PBF_TERRAIN_HEIGHTMAP_DIM);
                const f32 lx = (u * 2.0f - 1.0f) * halfExtents.x;
                const vec3 worldPt = vec3(worldMatrix * vec4(lx, 0.0f, lz, 1.0f));
                f32 surfaceWorldY = -1e9f;
                bool hasHit = false;
                TerrainSurfaceSample sample{};
                if (TerrainUtility::SampleSceneHeightWorld(registry, worldPt.x, worldPt.z, sample))
                {
                    surfaceWorldY = (std::max)(surfaceWorldY, sample.WorldY);
                    hasHit = true;
                }
                WaterQueryResult waterSample{};
                if (WaterQuery::SampleAt(registry, worldPt.x, worldPt.z, 0.0f, waterSample) && waterSample.HasWater)
                {
                    surfaceWorldY = (std::max)(surfaceWorldY, waterSample.WaterHeight);
                    hasHit = true;
                }
                if (hasHit)
                {
                    const vec3 localHit = vec3(worldToLocal * vec4(worldPt.x, surfaceWorldY, worldPt.z, 1.0f));
                    heights[static_cast<size_t>(z) * PBF_TERRAIN_HEIGHTMAP_DIM + x] = localHit.y;
                    anyTerrain = true;
                }
            }
        }

        RHITextureDesc uploadDesc{};
        uploadDesc.width = PBF_TERRAIN_HEIGHTMAP_DIM;
        uploadDesc.height = PBF_TERRAIN_HEIGHTMAP_DIM;
        uploadDesc.depth = 1u;
        uploadDesc.mipLevels = 1u;
        uploadDesc.arraySize = 1u;
        uploadDesc.dimension = ETextureDimension::Texture2D;
        uploadDesc.format = ETextureFormat::R32_FLOAT;
        uploadDesc.usage = ETextureUsage::Sampler;
        uploadDesc.data = heights.data();
        uploadDesc.dataSize = static_cast<uint32>(heights.size() * sizeof(f32));
        if (IsSuccess(rhi->UploadTextureData(slot.TerrainHeightTex, uploadDesc)))
        {
            slot.BakedTerrainOrigin = origin;
            slot.BakedTerrainExtents = halfExtents;
            slot.HasBakedTerrain = anyTerrain;
        }
    }

    bool ParticleFluidSimulationManager::EnsureSsfrTextures(RHI* rhi, uint32 width, uint32 height)
    {
        // Half-Res(최소 160x90)로 SSFR 깊이/두께/스무딩 수행: 60fps 고성능 + 매끄러운 입자 융합
        const uint32 targetW = (std::max)(width / 2u, 160u);
        const uint32 targetH = (std::max)(height / 2u, 90u);
        if (m_SsfrDepthU32 && m_SsfrThicknessU32 && m_SsfrFoamU32 &&
            m_SsfrDepthSmoothA && m_SsfrDepthSmoothB &&
            m_SsfrWidth == targetW && m_SsfrHeight == targetH)
            return true;

        ReleaseSsfrTextures();

        auto createTex2D = [&](ETextureFormat fmt) -> RHITexture*
        {
            RHITextureDesc d{};
            d.width = targetW;
            d.height = targetH;
            d.depth = 1u;
            d.mipLevels = 1u;
            d.arraySize = 1u;
            d.dimension = ETextureDimension::Texture2D;
            d.format = fmt;
            d.usage = ETextureUsage::Sampler | ETextureUsage::ComputeReadWrite;
            return rhi->CreateTexture(d);
        };

        m_SsfrDepthU32 = createTex2D(ETextureFormat::R32_UINT);
        m_SsfrThicknessU32 = createTex2D(ETextureFormat::R32_UINT);
        m_SsfrFoamU32 = createTex2D(ETextureFormat::R32_UINT);
        m_SsfrDepthSmoothA = createTex2D(ETextureFormat::R32_FLOAT);
        m_SsfrDepthSmoothB = createTex2D(ETextureFormat::R32_FLOAT);

        if (!m_SsfrDepthU32 || !m_SsfrThicknessU32 || !m_SsfrFoamU32 || !m_SsfrDepthSmoothA || !m_SsfrDepthSmoothB)
        {
            ReleaseSsfrTextures();
            return false;
        }
        m_SsfrWidth = targetW;
        m_SsfrHeight = targetH;
        return true;
    }

    void ParticleFluidSimulationManager::ReleaseSsfrTextures()
    {
        Safe_Release(m_SsfrDepthU32);
        Safe_Release(m_SsfrThicknessU32);
        Safe_Release(m_SsfrFoamU32);
        Safe_Release(m_SsfrDepthSmoothA);
        Safe_Release(m_SsfrDepthSmoothB);
        m_SsfrWidth = 0u;
        m_SsfrHeight = 0u;
    }

    void ParticleFluidSimulationManager::ReleaseSlotBuffers(VolumeSlot& slot)
    {
        Safe_Release(slot.ParticleBuffer);
        Safe_Release(slot.HashGridBuffer);
        Safe_Release(slot.SdfVolume);
        Safe_Release(slot.TerrainHeightTex);
        slot.HasBakedTerrain = false;
        slot.Owner = entt::null;
        slot.MaxParticles = 0u;
        slot.SpawnCursor = 0u;
        slot.SpawnAccumulator = 0.0f;
        slot.NeedsReset = true;
    }

    ParticleFluidSimulationManager::VolumeSlot* ParticleFluidSimulationManager::AcquireSlot(
        RHI* rhi, entt::entity entity, EParticleFluidBudget budget)
    {
        for (auto& slot : m_Slots)
        {
            if (slot.Owner == entity)
            {
                if (!EnsureSlotBuffers(rhi, slot, budget))
                    return nullptr;
                slot.Owner = entity;
                slot.LastUsedFrame = m_FrameCounter;
                return &slot;
            }
        }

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

        if (!target || !EnsureSlotBuffers(rhi, *target, budget))
            return nullptr;
        target->Owner = entity;
        target->NeedsReset = true;
        target->LastUsedFrame = m_FrameCounter;
        return target;
    }

    bool ParticleFluidSimulationManager::DispatchPbfSimulation(RHI* rhi, VolumeSlot& slot, const PbfSimParams& params, bool splat3DSdf)
    {
        const uint32 particleGroups = GetParticleFluidDispatchGroups(slot.MaxParticles);
        const uint32 hashGroups = GetParticleFluidDispatchGroups(PBF_HASH_TABLE_SIZE);

        // Pass 1: Predict (초기화 / 순환 스폰 / 중력·바람·인터랙터 적분)
        bool ok =
            IsSuccess(rhi->BindPipeline(m_PredictPipeline)) &&
            IsSuccess(rhi->BindConstantBuffer(&params, sizeof(params), 2)) &&
            IsSuccess(rhi->BindComputeStorageBuffer(slot.ParticleBuffer, 0u)) &&
            IsSuccess(rhi->Dispatch(particleGroups, 1u, 1u)) &&
            IsSuccess(rhi->ResourceBarrierUAV(slot.ParticleBuffer));
        if (!ok)
            return false;

        if ((params.Flags & PBF_FLAG_RESET) != 0u)
        {
            slot.NeedsReset = false;
            return true;
        }

        // Pass 2: Hash Clear
        ok =
            IsSuccess(rhi->BindPipeline(m_HashClearPipeline)) &&
            IsSuccess(rhi->BindConstantBuffer(&params, sizeof(params), 2)) &&
            IsSuccess(rhi->BindComputeStorageBuffer(slot.HashGridBuffer, 1u)) &&
            IsSuccess(rhi->Dispatch(hashGroups, 1u, 1u)) &&
            IsSuccess(rhi->ResourceBarrierUAV(slot.HashGridBuffer));
        if (!ok)
            return false;

        // Pass 3: Hash Build (Atomic Linked List)
        ok =
            IsSuccess(rhi->BindPipeline(m_HashBuildPipeline)) &&
            IsSuccess(rhi->BindConstantBuffer(&params, sizeof(params), 2)) &&
            IsSuccess(rhi->BindComputeStorageBuffer(slot.ParticleBuffer, 0u)) &&
            IsSuccess(rhi->BindComputeStorageBuffer(slot.HashGridBuffer, 1u)) &&
            IsSuccess(rhi->Dispatch(particleGroups, 1u, 1u)) &&
            IsSuccess(rhi->ResourceBarrierUAV(slot.HashGridBuffer));
        if (!ok)
            return false;

        // Pass 4 & 5: PBF Density/Lambda -> Solve DeltaPos (3~4회 반복, 지형 높이맵 바인딩)
        const bool bindTerrain = (params.Flags & PBF_FLAG_HAS_TERRAIN_HEIGHTMAP) != 0u && slot.TerrainHeightTex != nullptr;
        for (uint32 iter = 0u; iter < m_SolverIterations; ++iter)
        {
            ok =
                IsSuccess(rhi->BindPipeline(m_DensityLambdaPipeline)) &&
                IsSuccess(rhi->BindConstantBuffer(&params, sizeof(params), 2)) &&
                IsSuccess(rhi->BindComputeStorageBuffer(slot.ParticleBuffer, 0u)) &&
                IsSuccess(rhi->BindComputeStorageBuffer(slot.HashGridBuffer, 1u)) &&
                IsSuccess(rhi->Dispatch(particleGroups, 1u, 1u)) &&
                IsSuccess(rhi->ResourceBarrierUAV(slot.ParticleBuffer));
            if (!ok)
                return false;

            if (bindTerrain)
            {
                rhi->BindSampler(m_LinearClampSampler);
                rhi->BindTexture(slot.TerrainHeightTex, MAX_MATERIAL_TEXTURE_SLOTS);
            }
            ok =
                IsSuccess(rhi->BindPipeline(m_SolveDeltaPosPipeline)) &&
                IsSuccess(rhi->BindConstantBuffer(&params, sizeof(params), 2)) &&
                IsSuccess(rhi->BindComputeStorageBuffer(slot.ParticleBuffer, 0u)) &&
                IsSuccess(rhi->BindComputeStorageBuffer(slot.HashGridBuffer, 1u)) &&
                IsSuccess(rhi->Dispatch(particleGroups, 1u, 1u)) &&
                IsSuccess(rhi->ResourceBarrierUAV(slot.ParticleBuffer));
            if (bindTerrain)
                rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS);
            if (!ok)
                return false;
        }

        // Pass 6: Finalize Velocity + XSPH Viscosity + Whitewater Energy
        ok =
            IsSuccess(rhi->BindPipeline(m_FinalizeVelocityPipeline)) &&
            IsSuccess(rhi->BindConstantBuffer(&params, sizeof(params), 2)) &&
            IsSuccess(rhi->BindComputeStorageBuffer(slot.ParticleBuffer, 0u)) &&
            IsSuccess(rhi->BindComputeStorageBuffer(slot.HashGridBuffer, 1u)) &&
            IsSuccess(rhi->Dispatch(particleGroups, 1u, 1u)) &&
            IsSuccess(rhi->ResourceBarrierUAV(slot.ParticleBuffer));
        if (!ok)
            return false;

        if (!splat3DSdf)
            return true;

        // Pass 7 (Phase L3): Particle -> 3D Smooth-Min SDF + Foam Volume (64^3 R16G16F)
        constexpr uint32 sdfGroups = (PBF_SDF_GRID_DIMENSION + 7u) / 8u;
        ok =
            IsSuccess(rhi->BindPipeline(m_SplatSdfPipeline)) &&
            IsSuccess(rhi->BindConstantBuffer(&params, sizeof(params), 2)) &&
            IsSuccess(rhi->BindComputeStorageBuffer(slot.ParticleBuffer, 0u)) &&
            IsSuccess(rhi->BindComputeStorageBuffer(slot.HashGridBuffer, 1u)) &&
            IsSuccess(rhi->BindComputeStorageTexture(slot.SdfVolume, 0u)) &&
            IsSuccess(rhi->Dispatch(sdfGroups, sdfGroups, sdfGroups)) &&
            IsSuccess(rhi->ResourceBarrierUAV(slot.SdfVolume));
        rhi->BindComputeStorageTexture(nullptr, 0u);
        return ok;
    }

    bool ParticleFluidSimulationManager::RenderScreenSpaceFluid(
        RHI* rhi, const mat4& view, const mat4& viewProj, f32 projY, uint32 screenWidth, uint32 screenHeight)
    {
        m_HasActiveSsfrVolumes = false;
        if (!rhi || !EnsurePipelines() || screenWidth == 0u || screenHeight == 0u)
            return false;

        uint32 ssfrCount = 0u;
        f32 maxRadius = 0.08f;
        for (const auto& v : m_ActiveViews)
        {
            if (v.SurfaceMode == EParticleFluidSurfaceMode::ScreenSpaceFluid && v.ParticleBuffer)
            {
                if (ssfrCount == 0u)
                    m_SsfrLiquidColor = v.LiquidColor;
                maxRadius = (std::max)(maxRadius, v.ParticleRadius);
                ++ssfrCount;
            }
        }
        if (ssfrCount == 0u)
        {
            if (m_SsfrDepthU32)
                ReleaseSsfrTextures();
            return false;
        }

        if (!EnsureSsfrTextures(rhi, screenWidth, screenHeight))
            return false;

        const uint32 gx = (m_SsfrWidth + 7u) / 8u;
        const uint32 gy = (m_SsfrHeight + 7u) / 8u;

        SsfrParams params{};
        params.View = view;
        params.ViewProj = viewProj;
        params.ScreenWidth = m_SsfrWidth;
        params.ScreenHeight = m_SsfrHeight;
        params.ParticleRadius = maxRadius;
        params.ProjY = projY;

        // 1. Clear Depth/Thickness/Foam
        bool ok =
            IsSuccess(rhi->BindPipeline(m_SsfrClearPipeline)) &&
            IsSuccess(rhi->BindConstantBuffer(&params, sizeof(params), 2)) &&
            IsSuccess(rhi->BindComputeStorageTexture(m_SsfrDepthU32, 0u)) &&
            IsSuccess(rhi->BindComputeStorageTexture(m_SsfrThicknessU32, 1u)) &&
            IsSuccess(rhi->BindComputeStorageTexture(m_SsfrFoamU32, 2u)) &&
            IsSuccess(rhi->Dispatch(gx, gy, 1u)) &&
            IsSuccess(rhi->ResourceBarrierUAV(m_SsfrDepthU32)) &&
            IsSuccess(rhi->ResourceBarrierUAV(m_SsfrThicknessU32)) &&
            IsSuccess(rhi->ResourceBarrierUAV(m_SsfrFoamU32));
        rhi->BindComputeStorageTexture(nullptr, 0u);
        rhi->BindComputeStorageTexture(nullptr, 1u);
        rhi->BindComputeStorageTexture(nullptr, 2u);
        if (!ok)
            return false;

        // 2. Splat each ScreenSpaceFluid volume
        for (const auto& v : m_ActiveViews)
        {
            if (v.SurfaceMode != EParticleFluidSurfaceMode::ScreenSpaceFluid || !v.ParticleBuffer)
                continue;
            SsfrParams splatParams = params;
            splatParams.LocalToWorld = v.LocalToWorld;
            splatParams.MaxParticles = v.MaxParticles;
            splatParams.ParticleRadius = v.ParticleRadius;
            const uint32 pGroups = GetParticleFluidDispatchGroups(v.MaxParticles);

            ok =
                IsSuccess(rhi->BindPipeline(m_SsfrSplatPipeline)) &&
                IsSuccess(rhi->BindConstantBuffer(&splatParams, sizeof(splatParams), 3)) &&
                IsSuccess(rhi->BindComputeStorageBuffer(v.ParticleBuffer, 0u)) &&
                IsSuccess(rhi->BindComputeStorageTexture(m_SsfrDepthU32, 0u)) &&
                IsSuccess(rhi->BindComputeStorageTexture(m_SsfrThicknessU32, 1u)) &&
                IsSuccess(rhi->BindComputeStorageTexture(m_SsfrFoamU32, 2u)) &&
                IsSuccess(rhi->Dispatch(pGroups, 1u, 1u)) &&
                IsSuccess(rhi->ResourceBarrierUAV(m_SsfrDepthU32)) &&
                IsSuccess(rhi->ResourceBarrierUAV(m_SsfrThicknessU32)) &&
                IsSuccess(rhi->ResourceBarrierUAV(m_SsfrFoamU32));
            rhi->BindComputeStorageTexture(nullptr, 0u);
            rhi->BindComputeStorageTexture(nullptr, 1u);
            rhi->BindComputeStorageTexture(nullptr, 2u);
            if (!ok)
                return false;
        }

        // 3~6. Narrow-Range Bilateral Filter 2회 반복 (입자 원형 경계 제거 + 매끄러운 연속 수면 융합)
        // Pass 1: DepthU32 -> SmoothA (Horizontal)
        params.BlurDirX = 1.0f;
        params.BlurDirY = 0.0f;
        params.PassIndex = 0u;
        ok =
            IsSuccess(rhi->BindPipeline(m_SsfrSmoothPipeline)) &&
            IsSuccess(rhi->BindConstantBuffer(&params, sizeof(params), 2)) &&
            IsSuccess(rhi->BindTexture(m_SsfrDepthU32, MAX_MATERIAL_TEXTURE_SLOTS)) &&
            IsSuccess(rhi->BindComputeStorageTexture(m_SsfrDepthSmoothA, 0u)) &&
            IsSuccess(rhi->Dispatch(gx, gy, 1u)) &&
            IsSuccess(rhi->ResourceBarrierUAV(m_SsfrDepthSmoothA));
        rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS);
        rhi->BindComputeStorageTexture(nullptr, 0u);
        if (!ok)
            return false;

        // Pass 2: SmoothA -> SmoothB (Vertical)
        params.BlurDirX = 0.0f;
        params.BlurDirY = 1.0f;
        params.PassIndex = 1u;
        ok =
            IsSuccess(rhi->BindPipeline(m_SsfrSmoothPipeline)) &&
            IsSuccess(rhi->BindConstantBuffer(&params, sizeof(params), 2)) &&
            IsSuccess(rhi->BindTexture(m_SsfrDepthSmoothA, MAX_MATERIAL_TEXTURE_SLOTS + 1u)) &&
            IsSuccess(rhi->BindComputeStorageTexture(m_SsfrDepthSmoothB, 0u)) &&
            IsSuccess(rhi->Dispatch(gx, gy, 1u)) &&
            IsSuccess(rhi->ResourceBarrierUAV(m_SsfrDepthSmoothB));
        rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS + 1u);
        rhi->BindComputeStorageTexture(nullptr, 0u);
        if (!ok)
            return false;

        // Pass 3: SmoothB -> SmoothA (Horizontal 2nd)
        params.BlurDirX = 1.0f;
        params.BlurDirY = 0.0f;
        params.PassIndex = 1u;
        ok =
            IsSuccess(rhi->BindPipeline(m_SsfrSmoothPipeline)) &&
            IsSuccess(rhi->BindConstantBuffer(&params, sizeof(params), 2)) &&
            IsSuccess(rhi->BindTexture(m_SsfrDepthSmoothB, MAX_MATERIAL_TEXTURE_SLOTS + 1u)) &&
            IsSuccess(rhi->BindComputeStorageTexture(m_SsfrDepthSmoothA, 0u)) &&
            IsSuccess(rhi->Dispatch(gx, gy, 1u)) &&
            IsSuccess(rhi->ResourceBarrierUAV(m_SsfrDepthSmoothA));
        rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS + 1u);
        rhi->BindComputeStorageTexture(nullptr, 0u);
        if (!ok)
            return false;

        // Pass 4: SmoothA -> SmoothB (Vertical 2nd)
        params.BlurDirX = 0.0f;
        params.BlurDirY = 1.0f;
        params.PassIndex = 1u;
        ok =
            IsSuccess(rhi->BindPipeline(m_SsfrSmoothPipeline)) &&
            IsSuccess(rhi->BindConstantBuffer(&params, sizeof(params), 2)) &&
            IsSuccess(rhi->BindTexture(m_SsfrDepthSmoothA, MAX_MATERIAL_TEXTURE_SLOTS + 1u)) &&
            IsSuccess(rhi->BindComputeStorageTexture(m_SsfrDepthSmoothB, 0u)) &&
            IsSuccess(rhi->Dispatch(gx, gy, 1u)) &&
            IsSuccess(rhi->ResourceBarrierUAV(m_SsfrDepthSmoothB));
        rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS + 1u);
        rhi->BindComputeStorageTexture(nullptr, 0u);

        m_HasActiveSsfrVolumes = ok;
        return ok;
    }

    void ParticleFluidSimulationManager::PrepareTerrainHeightmaps(
        RHI* rhi, const entt::registry& registry, const vec3& cameraPosition)
    {
        if (!rhi)
            return;

        const auto selectedEntities = SelectActiveParticleFluidEntities(registry, cameraPosition, PBF_MAX_ACTIVE_VOLUMES);
        for (entt::entity entity : selectedEntities)
        {
            const auto* volume = registry.try_get<ParticleFluidVolumeComponent>(entity);
            const auto* transform = registry.try_get<WorldTransformComponent>(entity);
            if (!volume || !transform || !volume->EnableTerrainCollision)
                continue;

            VolumeSlot* slot = AcquireSlot(rhi, entity, volume->ParticleBudget);
            if (!slot)
                continue;

            const vec3 safeBounds = IsFiniteVec3(volume->BoundsHalfExtents)
                ? glm::clamp(volume->BoundsHalfExtents, vec3(0.5f), vec3(100.0f))
                : vec3(8.0f, 10.0f, 8.0f);
            EnsureSlotTerrainHeightmap(rhi, registry, *slot, transform->worldMatrix, glm::inverse(transform->worldMatrix), safeBounds);
        }
    }

    void ParticleFluidSimulationManager::SimulateFrame(
        RHI* rhi, const entt::registry& registry, const vec3& cameraPosition, f32 dt, f32 elapsedTime)
    {
        m_ActiveViews.clear();
        ++m_FrameCounter;

        const auto selectedEntities = SelectActiveParticleFluidEntities(registry, cameraPosition, PBF_MAX_ACTIVE_VOLUMES);
        if (selectedEntities.empty())
        {
            for (auto& slot : m_Slots)
            {
                if (slot.IsAllocated())
                    ReleaseSlotBuffers(slot);
            }
            m_PrevInteractorPositions.clear();
            return;
        }

        if (!rhi || !EnsurePipelines())
            return;

        for (auto& slot : m_Slots)
        {
            if (slot.Owner == entt::null)
                continue;
            if (std::find(selectedEntities.begin(), selectedEntities.end(), slot.Owner) == selectedEntities.end())
                ReleaseSlotBuffers(slot);
        }

        const vec4 sceneWindMotion = ReadSceneWindMotion(FindSceneWind(registry));

        std::vector<PbfWorldInteractor> worldInteractors;
        std::unordered_map<entt::entity, vec3> nextInteractorPositions;
        const f32 safeDt = (std::isfinite(dt) && dt > 1e-4f) ? std::clamp(dt, 1e-4f, MaxPbfDt) : 0.0f;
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

        rhi->BeginPassMetrics(L"ParticleFluidPBF");
        for (entt::entity entity : selectedEntities)
        {
            const auto* volume = registry.try_get<ParticleFluidVolumeComponent>(entity);
            const auto* transform = registry.try_get<WorldTransformComponent>(entity);
            if (!volume || !transform)
                continue;

            VolumeSlot* slot = AcquireSlot(rhi, entity, volume->ParticleBudget);
            if (!slot)
                continue;

            uint32 spawnCount = 0u;
            if (!slot->NeedsReset && safeDt > 0.0f && std::isfinite(volume->EmissionRate) && volume->EmissionRate > 0.0f)
            {
                slot->SpawnAccumulator += std::clamp(volume->EmissionRate, 0.0f, 20000.0f) * safeDt;
                spawnCount = static_cast<uint32>(slot->SpawnAccumulator);
                slot->SpawnAccumulator -= static_cast<f32>(spawnCount);
            }

            const mat4 worldToLocal = glm::inverse(transform->worldMatrix);
            PbfSimParams params = BuildPbfSimParams(
                *volume, transform->worldMatrix, sceneWindMotion, dt, elapsedTime,
                slot->SpawnCursor, spawnCount, static_cast<uint32>(m_FrameCounter), slot->NeedsReset);

            if (volume->EnableTerrainCollision && slot->HasBakedTerrain && slot->TerrainHeightTex)
                params.Flags |= PBF_FLAG_HAS_TERRAIN_HEIGHTMAP;

            if (volume->EnableInteractors && !worldInteractors.empty())
                PopulatePbfLocalInteractors(params, worldToLocal, worldInteractors);

            const bool needs3DSdf = (volume->SurfaceMode != EParticleFluidSurfaceMode::ScreenSpaceFluid);
            if (params.DeltaTime > 0.0f || slot->NeedsReset)
            {
                if (DispatchPbfSimulation(rhi, *slot, params, needs3DSdf) && spawnCount > 0u)
                    slot->SpawnCursor = (slot->SpawnCursor + spawnCount) % slot->MaxParticles;
            }

            ActiveParticleFluidView view{};
            view.Entity = entity;
            view.ParticleBuffer = slot->ParticleBuffer;
            view.HashGridBuffer = slot->HashGridBuffer;
            view.SdfVolumeSRV = slot->SdfVolume;
            view.MaxParticles = slot->MaxParticles;
            view.LocalToWorld = transform->worldMatrix;
            view.WorldToLocal = worldToLocal;
            view.BoundsHalfExtents = params.BoundsHalfExtents;
            view.ParticleRadius = params.ParticleRadius;
            view.LiquidColor = params.LiquidColor;
            view.SurfaceMode = volume->SurfaceMode;
            m_ActiveViews.push_back(view);
        }
        rhi->EndPassMetrics();
    }
}
