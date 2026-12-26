#include "ParticleFluidSimulationManager.h"
#include "UnifiedWaterPipeline.h"

#include "ColliderComponent.h"
#include "ConsoleRegistry.h"
#include "ComponentEnable.h"
#include "FlagComponent.h"
#include "MathUtil.h"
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
#include "RenderDomainHooks.h"
#include "WindComponent.h"
#include "WorldTransformComponent.h"

#include <glm/gtc/matrix_inverse.hpp>
#include <algorithm>
#include <bit>
#include <cmath>
#include <filesystem>
#include <type_traits>

namespace Engine
{
    namespace
    {
        constexpr f32 PbfPi = 3.14159265358979323846f;
        constexpr f32 MaxPbfDt = 1.0f / 45.0f;

        PbfBoundarySample SamplePbfBoundary(const RenderTerrainWaterHooks& hooks, const entt::registry& registry, const vec2& xz)
        {
            PbfBoundarySample sample{};
            sample.HasTerrain = hooks.SampleTerrainHeightWorld &&
                hooks.SampleTerrainHeightWorld(registry, xz.x, xz.y, sample.TerrainY) && std::isfinite(sample.TerrainY);
            RenderWaterSample water{};
            sample.HasWater = hooks.SampleWaterAt &&
                hooks.SampleWaterAt(registry, xz.x, xz.y, 0.0f, water) && water.HasWater && std::isfinite(water.WaterHeight);
            sample.WaterY = water.WaterHeight;
            return sample;
        }

        // pbfSsfr.hlsli의 SsfrParams (240 bytes)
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

            uint32 AnisotropyBufferIndex = RHI::INVALID_BINDLESS_INDEX;
            f32 AnisotropyStrength = 0.0f;
            f32 AnisotropyMinScale = 0.35f;
            f32 AnisotropyMaxScale = 2.2f;
        };
        static_assert(sizeof(SsfrParams) == 240, "SsfrParams must match pbfSsfr.hlsli (240 bytes)");
        static_assert(offsetof(SsfrParams, AnisotropyBufferIndex) == 224);

        uint64 HashCombine64(uint64 seed, uint64 value) noexcept
        {
            return seed ^ (value + 0x9E3779B97F4A7C15ull + (seed << 6u) + (seed >> 2u));
        }

        uint64 HashFloatBits(uint64 seed, f32 v) noexcept
        {
            return HashCombine64(seed, static_cast<uint64>(std::bit_cast<uint32>(v)));
        }

        uint64 ComputeHeroSdf128StateHash(const PbfSimParams& params, const vec3& terrainOrigin, bool hasBakedTerrain) noexcept
        {
            uint64 h = 0xCBF29CE484222325ull;
            h = HashFloatBits(h, params.BoundsHalfExtents.x);
            h = HashFloatBits(h, params.BoundsHalfExtents.y);
            h = HashFloatBits(h, params.BoundsHalfExtents.z);
            h = HashFloatBits(h, params.TerrainFloorPlane.w);
            h = HashFloatBits(h, params.EmitterOffset.y);
            const uint32 relevantFlags = params.Flags &
                (PBF_FLAG_TERRAIN_COLLISION | PBF_FLAG_HAS_TERRAIN_HEIGHTMAP | PBF_FLAG_COLLIDER_COLLISION | PBF_FLAG_CONTAIN_IN_BOX);
            h = HashCombine64(h, static_cast<uint64>(relevantFlags));
            h = HashCombine64(h, hasBakedTerrain ? 1ull : 0ull);
            h = HashFloatBits(h, terrainOrigin.x);
            h = HashFloatBits(h, terrainOrigin.y);
            h = HashFloatBits(h, terrainOrigin.z);
            const uint32 obsCount = (std::min)(params.ObstacleCount, PBF_MAX_OBSTACLES);
            h = HashCombine64(h, static_cast<uint64>(obsCount));
            for (uint32 i = 0u; i < obsCount; ++i)
            {
                const auto& o = params.Obstacles[i];
                h = HashFloatBits(h, o.LocalToObsRow0.x);
                h = HashFloatBits(h, o.LocalToObsRow0.y);
                h = HashFloatBits(h, o.LocalToObsRow0.z);
                h = HashFloatBits(h, o.LocalToObsRow0.w);
                h = HashFloatBits(h, o.LocalToObsRow1.x);
                h = HashFloatBits(h, o.LocalToObsRow1.y);
                h = HashFloatBits(h, o.LocalToObsRow1.z);
                h = HashFloatBits(h, o.LocalToObsRow1.w);
                h = HashFloatBits(h, o.LocalToObsRow2.x);
                h = HashFloatBits(h, o.LocalToObsRow2.y);
                h = HashFloatBits(h, o.LocalToObsRow2.z);
                h = HashFloatBits(h, o.LocalToObsRow2.w);
                h = HashFloatBits(h, o.ExtentsAndType.x);
                h = HashFloatBits(h, o.ExtentsAndType.y);
                h = HashFloatBits(h, o.ExtentsAndType.z);
                h = HashFloatBits(h, o.ExtentsAndType.w);
            }
            return h;
        }

        struct WhitewaterSimParams
        {
            mat4 LocalToWorld{ 1.0f };
            vec4 WindAndDeltaTime{ 0.0f };
            vec4 SpeedTimeWaterReset{ 0.0f };
            uint32 MaxParticles = PBF_WHITEWATER_MAX_PARTICLES;
            uint32 SpawnStart = 0u;
            uint32 SpawnCount = 0u;
            uint32 FrameSeed = 0u;
            uint32 FluidMaxParticles = 0u;
            uint32 Pad[3]{ 0u, 0u, 0u };
        };
        static_assert(sizeof(WhitewaterSimParams) == 128, "WhitewaterSimParams must match pbfWhitewaterSimCS.hlsl (128 bytes)");

        struct WaterImpactSplatParams
        {
            mat4 LocalToWorld{ 1.0f };
            vec4 OriginAndInvSpan{ 0.0f };
            uint32 Resolution = PBF_WATER_IMPACT_DIM;
            uint32 MaxParticles = 0u;
            uint32 PassMode = 0u;
            uint32 Pad = 0u;
        };
        static_assert(sizeof(WaterImpactSplatParams) == 96, "WaterImpactSplatParams must match pbfWaterImpactCS.hlsl (96 bytes)");

        Shader* LoadTypedPbfShader(const wchar_t* key, const wchar_t* file, EShaderType type)
        {
            auto& resources = ResourceManager::Get();
            auto handle = resources.GetResourceHandle<Shader>(key);
            if (!handle.Get())
            {
                const ERHIType rhiType = Renderer::IsCreated() ? Renderer::Get().GetRHIType() : DefaultHostRHIType();
                ShaderDesc desc{};
                desc.Key = key;
                PopulateShaderDescBinaryPaths(desc, PlatformPath::GetEngineResourceRoot() / "Shader" / "bin", file, rhiType);
                desc.shaderType = type;
                handle = resources.LoadResource<Shader>(&desc);
            }
            Shader* shader = handle.Get();
            if (!shader || !shader->GetRHIShader())
            {
                ENGINE_LOG_ERROR("PBF shader is not available: {}", Unicode::WideToUtf8(file));
                return nullptr;
            }
            return shader;
        }

        RHIPipeline* CreateAlphaBlendGraphicsPipeline(const wchar_t* vsKey, const wchar_t* vsFile, const wchar_t* psKey, const wchar_t* psFile)
        {
            Shader* vs = LoadTypedPbfShader(vsKey, vsFile, EShaderType::Vertex);
            Shader* ps = LoadTypedPbfShader(psKey, psFile, EShaderType::Fragment);
            if (!vs || !ps)
                return nullptr;
            RHIPipelineDesc desc{};
            desc.pipelineType = EPipelineType::Graphics;
            desc.vertexShader = vs->GetRHIShader();
            desc.pixelShader = ps->GetRHIShader();
            desc.colorAttachmentCount = 1u;
            desc.colorAttachmentFormats[0] = ETextureFormat::R16G16B16A16_FLOAT;
            desc.depthStencilAttachmentFormat = ETextureFormat::UNKNOWN;
            desc.depthStencilState.depthTestEnable = false;
            desc.depthStencilState.depthWriteEnable = false;
            desc.topology = ETopology::TriangleList;
            desc.cullMode = ECullMode::None;
            desc.blendState = BlendState(EBlendMode::AlphaBlend);
            return PipelineManager::Get().GetOrCreatePipeline(desc);
        }

        Shader* LoadPbfShader(const wchar_t* key, const wchar_t* file)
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

        const vec3 safeBounds = IsFinite(volume.BoundsHalfExtents)
            ? glm::clamp(volume.BoundsHalfExtents, vec3(0.5f), vec3(100.0f))
            : vec3(8.0f, 10.0f, 8.0f);
        params.BoundsHalfExtents = safeBounds;

        const f32 radius = std::isfinite(volume.ParticleRadius) ? std::clamp(volume.ParticleRadius, 0.02f, 1.0f) : 0.08f;
        const f32 h = GetParticleFluidKernelRadius(radius);
        params.ParticleRadius = radius;
        params.KernelRadius = h;
        params.InvKernelRadius = 1.0f / h;

        params.EmitterOffset = IsFinite(volume.EmitterOffset) ? volume.EmitterOffset : vec3(0.0f, 8.0f, 0.0f);
        params.EmitterHalfExtents = IsFinite(volume.EmitterHalfExtents)
            ? glm::clamp(volume.EmitterHalfExtents, vec3(0.05f), vec3(50.0f))
            : vec3(2.5f, 0.4f, 0.6f);

        const f32 restDensity = std::isfinite(volume.RestDensity) ? std::clamp(volume.RestDensity, 100.0f, 5000.0f) : 1000.0f;
        params.RestDensity = restDensity;
        params.InitialVelocity = IsFinite(volume.InitialVelocity) ? volume.InitialVelocity : vec3(0.0f, -2.0f, 2.0f);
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
        params.LiquidColor = IsFinite(volume.LiquidColor) ? glm::clamp(volume.LiquidColor, vec3(0.0f), vec3(1.0f)) : vec3(0.12f, 0.42f, 0.52f);
        params.EmitterShape = static_cast<uint32>(volume.EmitterShape);
        params.HashTableSize = PBF_HASH_TABLE_SIZE;

        uint32 flags = 0u;
        if (reset) flags |= PBF_FLAG_RESET;
        if (volume.EnableTerrainCollision) flags |= PBF_FLAG_TERRAIN_COLLISION;
        if (volume.EnableWhitewater) flags |= PBF_FLAG_WHITEWATER;
        if (volume.ContainInBox) flags |= PBF_FLAG_CONTAIN_IN_BOX;
        if (volume.EnableColliderCollision) flags |= PBF_FLAG_COLLIDER_COLLISION;
        if (volume.CohesiveBlobMode) flags |= PBF_FLAG_COHESIVE_BLOB;
        params.Flags = flags;
        params.BlobAnchorStiffness = (volume.CohesiveBlobMode && std::isfinite(volume.BlobAnchorStiffness))
            ? std::clamp(volume.BlobAnchorStiffness, 0.0f, 120.0f) : 0.0f;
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
        // DebugSdfMode: 0 = DebugSpheres(샤프 구), 1 = Smooth-Min 액체 표면
        params.DebugSdfMode = (volume.SurfaceMode == EParticleFluidSurfaceMode::DebugSpheres) ? 0.0f : 1.0f;
        params.ObstacleCount = 0u;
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
            if (!IsFinite(volume.BoundsHalfExtents) ||
                volume.BoundsHalfExtents.x <= 0.0f || volume.BoundsHalfExtents.y <= 0.0f || volume.BoundsHalfExtents.z <= 0.0f)
                continue;

            const auto* flags = registry.try_get<FlagComponent>(entity);
            if (flags && (!flags->IsActiveInHierarchy() || HasFlag(flags->effectiveFlags, EEntityFlag::Dead)))
                continue;

            const vec3 center(transform.worldMatrix[3]);
            if (!IsFinite(center))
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
            if (!IsFinite(src.WorldPosition) || !std::isfinite(src.Radius) || src.Radius <= 0.0f ||
                !std::isfinite(src.Strength) || src.Strength <= 0.0f)
                continue;

            const vec3 localPos = vec3(worldToLocal * vec4(src.WorldPosition, 1.0f));
            const f32 localRadius = std::clamp(src.Radius * radiusScale, 0.05f, 50.0f);
            const vec3 margin = params.BoundsHalfExtents + vec3(localRadius * 1.5f);
            if (std::abs(localPos.x) > margin.x || std::abs(localPos.y) > margin.y || std::abs(localPos.z) > margin.z)
                continue;

            const vec3 safeVel = IsFinite(src.WorldVelocity) ? src.WorldVelocity : vec3(0.0f);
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

    std::vector<PbfWorldObstacle> CollectPbfWorldObstacles(
        const entt::registry& registry,
        const std::unordered_map<entt::entity, vec3>& prevPositions,
        std::unordered_map<entt::entity, vec3>& nextPositions,
        f32 dt)
    {
        std::vector<PbfWorldObstacle> result;
        nextPositions.clear();

        for (auto [entity, collider, transform] : registry.view<const ColliderComponent, const WorldTransformComponent>().each())
        {
            const auto& settings = collider.GetSettings();
            if (!settings.Enabled || settings.IsTrigger || !IsComponentEnabled(registry, entity, collider))
                continue;

            const auto* flags = registry.try_get<FlagComponent>(entity);
            if (flags && (!flags->IsActiveInHierarchy() || HasFlag(flags->effectiveFlags, EEntityFlag::Dead)))
                continue;

            const mat4& world = transform.worldMatrix;
            const vec3 col0(world[0]);
            const vec3 col1(world[1]);
            const vec3 col2(world[2]);
            const f32 sx = glm::length(col0);
            const f32 sy = glm::length(col1);
            const f32 sz = glm::length(col2);
            if (!std::isfinite(sx) || !std::isfinite(sy) || !std::isfinite(sz) || sx <= 1e-4f || sy <= 1e-4f || sz <= 1e-4f)
                continue;

            const vec3 offset = IsFinite(collider.GetOffset()) ? collider.GetOffset() : vec3(0.0f);
            const vec3 worldCenter = vec3(world * vec4(offset, 1.0f));
            if (!IsFinite(worldCenter))
                continue;

            vec3 axisX = col0 / sx;
            vec3 axisY = col1 / sy;
            vec3 axisZ = glm::cross(axisX, axisY);
            if (glm::length(axisZ) <= 1e-4f)
                continue;
            axisZ = glm::normalize(axisZ);
            axisY = glm::normalize(glm::cross(axisZ, axisX));

            PbfWorldObstacle obs{};
            obs.Owner = entity;
            obs.WorldCenter = worldCenter;
            obs.WorldAxisX = axisX;
            obs.WorldAxisY = axisY;
            obs.WorldAxisZ = axisZ;
            obs.Friction = std::isfinite(settings.Friction) ? std::clamp(settings.Friction, 0.0f, 1.0f) : 0.25f;

            bool supported = false;
            std::visit([&](const auto& shape)
            {
                using T = std::decay_t<decltype(shape)>;
                if constexpr (std::is_same_v<T, BoxShape>)
                {
                    if (!shape.HasValidParameters())
                        return;
                    obs.ShapeType = PBF_OBSTACLE_BOX;
                    obs.WorldExtents = vec3(
                        (std::max)(shape.Size.x * 0.5f * sx, 0.02f),
                        (std::max)(shape.Size.y * 0.5f * sy, 0.02f),
                        (std::max)(shape.Size.z * 0.5f * sz, 0.02f));
                    supported = true;
                }
                else if constexpr (std::is_same_v<T, SphereShape>)
                {
                    if (!shape.HasValidParameters())
                        return;
                    const f32 r = (std::max)(shape.Radius * (std::max)({ sx, sy, sz }), 0.02f);
                    obs.ShapeType = PBF_OBSTACLE_SPHERE;
                    obs.WorldExtents = vec3(r, r, r);
                    supported = true;
                }
                else if constexpr (std::is_same_v<T, CapsuleShape>)
                {
                    if (!shape.HasValidParameters())
                        return;
                    const f32 r = (std::max)(shape.Radius * (std::max)(sx, sz), 0.02f);
                    const f32 halfCyl = (std::max)(shape.Height * 0.5f - shape.Radius, 0.0f) * sy;
                    obs.ShapeType = PBF_OBSTACLE_CAPSULE;
                    obs.WorldExtents = vec3(r, halfCyl, r);
                    supported = true;
                }
            }, collider.GetShape());

            if (!supported)
                continue;

            vec3 velocity(0.0f);
            if (dt > 1e-4f)
            {
                if (const auto it = prevPositions.find(entity); it != prevPositions.end())
                    velocity = (worldCenter - it->second) / dt;
            }
            nextPositions.emplace(entity, worldCenter);
            obs.WorldVelocity = velocity;
            result.push_back(obs);
        }

        return result;
    }

    uint32 PopulatePbfLocalObstacles(
        PbfSimParams& params,
        entt::entity fluidEntity,
        const mat4& worldToLocal,
        const std::vector<PbfWorldObstacle>& worldObstacles,
        entt::entity ignoreEntity) noexcept
    {
        params.ObstacleCount = 0u;
        if (worldObstacles.empty())
            return 0u;

        const mat3 linearW2L(worldToLocal);
        const f32 sx = glm::length(vec3(worldToLocal[0]));
        const f32 sy = glm::length(vec3(worldToLocal[1]));
        const f32 sz = glm::length(vec3(worldToLocal[2]));
        const f32 invScaleAvg = (sx + sy + sz) * (1.0f / 3.0f);
        const f32 uniformScale = (std::isfinite(invScaleAvg) && invScaleAvg > 1e-4f) ? invScaleAvg : 1.0f;

        struct Candidate
        {
            PbfObstacleData Data;
            f32 DistSq;
            entt::entity Owner;
        };
        std::vector<Candidate> candidates;
        candidates.reserve(worldObstacles.size());

        for (const auto& src : worldObstacles)
        {
            if (src.Owner != entt::null && (src.Owner == fluidEntity || src.Owner == ignoreEntity))
                continue;
            if (!IsFinite(src.WorldCenter) || !IsFinite(src.WorldExtents))
                continue;

            const vec3 localCenter = vec3(worldToLocal * vec4(src.WorldCenter, 1.0f));
            if (!IsFinite(localCenter))
                continue;

            vec3 axisX = linearW2L * src.WorldAxisX;
            vec3 axisY = linearW2L * src.WorldAxisY;
            vec3 axisZ = linearW2L * src.WorldAxisZ;
            const f32 lx = glm::length(axisX);
            const f32 ly = glm::length(axisY);
            const f32 lz = glm::length(axisZ);
            if (lx <= 1e-4f || ly <= 1e-4f || lz <= 1e-4f)
                continue;

            axisX /= lx;
            axisY /= ly;
            axisZ = glm::cross(axisX, axisY);
            if (glm::length(axisZ) <= 1e-4f)
                continue;
            axisZ = glm::normalize(axisZ);
            axisY = glm::normalize(glm::cross(axisZ, axisX));

            vec3 localExtents(0.5f);
            f32 boundRadius = 0.5f;
            if (src.ShapeType == PBF_OBSTACLE_SPHERE)
            {
                const f32 r = std::clamp(src.WorldExtents.x * uniformScale, 0.02f, 80.0f);
                localExtents = vec3(r, r, r);
                boundRadius = r;
            }
            else if (src.ShapeType == PBF_OBSTACLE_CAPSULE)
            {
                const f32 r = std::clamp(src.WorldExtents.x * uniformScale, 0.02f, 80.0f);
                const f32 halfCyl = std::clamp(src.WorldExtents.y * ly, 0.0f, 80.0f);
                localExtents = vec3(r, halfCyl, r);
                boundRadius = r + halfCyl;
            }
            else
            {
                localExtents = vec3(
                    std::clamp(src.WorldExtents.x * lx, 0.02f, 80.0f),
                    std::clamp(src.WorldExtents.y * ly, 0.02f, 80.0f),
                    std::clamp(src.WorldExtents.z * lz, 0.02f, 80.0f));
                boundRadius = glm::length(localExtents);
            }

            const vec3 margin = params.BoundsHalfExtents + vec3(boundRadius + params.ParticleRadius * 2.0f);
            if (std::abs(localCenter.x) > margin.x || std::abs(localCenter.y) > margin.y || std::abs(localCenter.z) > margin.z)
                continue;

            const vec3 safeVel = IsFinite(src.WorldVelocity) ? src.WorldVelocity : vec3(0.0f);
            vec3 localVel = linearW2L * safeVel;
            const f32 speed = glm::length(localVel);
            if (speed > 30.0f)
                localVel *= (30.0f / speed);

            PbfObstacleData dst{};
            dst.LocalToObsRow0 = vec4(axisX, -glm::dot(axisX, localCenter));
            dst.LocalToObsRow1 = vec4(axisY, -glm::dot(axisY, localCenter));
            dst.LocalToObsRow2 = vec4(axisZ, -glm::dot(axisZ, localCenter));
            dst.ExtentsAndType = vec4(localExtents, static_cast<f32>(src.ShapeType));
            dst.VelocityAndFriction = vec4(localVel, std::clamp(src.Friction, 0.0f, 1.0f));
            candidates.push_back({ dst, glm::dot(localCenter, localCenter), src.Owner });
        }

        // GPU 충돌 순서와 물보라 시드가 레지스트리 순회 순서에 의존하지 않도록 한다.
        const auto count = static_cast<uint32>(std::min<size_t>(candidates.size(), PBF_MAX_OBSTACLES));
        std::partial_sort(candidates.begin(), candidates.begin() + count, candidates.end(),
            [](const Candidate& a, const Candidate& b)
            {
                if (a.DistSq != b.DistSq)
                    return a.DistSq < b.DistSq;
                return entt::to_integral(a.Owner) < entt::to_integral(b.Owner);
            });
        for (uint32 i = 0u; i < count; ++i)
        {
            params.Obstacles[i] = candidates[i].Data;
            params.ObstacleOwners[i] = entt::to_integral(candidates[i].Owner);
        }
        params.ObstacleCount = count;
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
        Safe_Release(m_WaterImpactU32);
        m_WaterImpactBounds = vec4(0.0f);
        m_HasWaterImpact = false;
        m_ActiveViews.clear();
        m_PrevInteractorPositions.clear();
        m_PrevObstaclePositions.clear();
        m_PredictPipeline = nullptr;
        m_HashClearPipeline = nullptr;
        m_HashBuildPipeline = nullptr;
        m_DensityLambdaPipeline = nullptr;
        m_SolveDeltaPosPipeline = nullptr;
        m_FinalizeVelocityPipeline = nullptr;
        m_WaterImpactPipeline = nullptr;
        m_SplatSdfPipeline = nullptr;
        m_SsfrClearPipeline = nullptr;
        m_SsfrSplatPipeline = nullptr;
        m_SsfrSmoothPipeline = nullptr;
        m_WhitewaterSimPipeline = nullptr;
        m_WhitewaterDrawPipeline = nullptr;
        m_CoreSheetDrawPipeline = nullptr;
        m_AnisotropyPipeline = nullptr;
        m_HeroSdf128Pipeline = nullptr;
        m_LinearClampSampler = nullptr;
        m_SplashFlipbook = {};
        m_MistFlipbook = {};
        m_FlipbooksChecked = false;
        m_HasActiveSsfrVolumes = false;
        m_PipelinesUnavailable = false;
        m_AnisotropyPipelineUnavailable = false;
        m_HeroSdf128PipelineUnavailable = false;
        m_HasGlobalOnlyHeroAniso.store(false, std::memory_order_release);
        m_HasGlobalOnlyHeroFlip.store(false, std::memory_order_release);
        m_HasGlobalOnlyHeroSdf128.store(false, std::memory_order_release);
    }

    RHITexture* ParticleFluidSimulationManager::GetWhitewaterSplashFlipbookSRV() const noexcept
    {
        const Texture* tex = m_SplashFlipbook.Get();
        return tex ? tex->GetRHITexture() : nullptr;
    }

    RHITexture* ParticleFluidSimulationManager::GetWhitewaterMistFlipbookSRV() const noexcept
    {
        const Texture* tex = m_MistFlipbook.Get();
        return tex ? tex->GetRHITexture() : nullptr;
    }

    void ParticleFluidSimulationManager::EnsureWhitewaterFlipbooks()
    {
        if (m_FlipbooksChecked || !ResourceManager::IsCreated())
            return;
        m_FlipbooksChecked = true;

        auto loadIfPresent = [](const wchar_t* key, const char* fileName) -> ResourceHandle<Texture>
        {
            const auto diskPath = PlatformPath::GetEngineResourceRoot() / "Texture" / "Water" / fileName;
            if (!std::filesystem::exists(diskPath))
                return {};
            auto& resources = ResourceManager::Get();
            auto handle = resources.GetResourceHandle<Texture>(key);
            if (!handle.Get())
            {
                TextureCreateDesc desc{};
                desc.Key = key;
                desc.Path = diskPath.wstring();
                desc.generateMips = false;
                desc.sRGB = false;
                handle = resources.LoadResource<Texture>(&desc);
            }
            if (Texture* tex = handle.Get())
                static_cast<void>(tex->EnsureResident());
            return handle;
        };

        m_SplashFlipbook = loadIfPresent(L"Engine://Texture/Water/WaterSplashFlipbook.png", "WaterSplashFlipbook.png");
        m_MistFlipbook = loadIfPresent(L"Engine://Texture/Water/WaterMistFlipbook.png", "WaterMistFlipbook.png");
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

    bool ParticleFluidSimulationManager::ResolveGlobalAnisotropicSsfr() const noexcept
    {
        return m_HeroAnisotropicSsfrEnabled.load(std::memory_order_relaxed) ||
            ConsoleRegistry::Get().GetBool("r.Fluid.HeroAnisotropicSsfr", false);
    }

    bool ParticleFluidSimulationManager::ResolveGlobalLocalFlipApic() const noexcept
    {
        return m_HeroLocalFlipApicEnabled.load(std::memory_order_relaxed) ||
            ConsoleRegistry::Get().GetBool("r.Fluid.HeroLocalFlipApic", false);
    }

    bool ParticleFluidSimulationManager::ResolveGlobalHighResSdf128() const noexcept
    {
        return m_HeroHighResSdf128Enabled.load(std::memory_order_relaxed) ||
            ConsoleRegistry::Get().GetBool("r.Fluid.HeroHighResSdf128", false);
    }

    f32 ParticleFluidSimulationManager::ResolveHeroFlipRatio(f32 componentRatio) const noexcept
    {
        const f32 fallback = std::isfinite(componentRatio)
            ? std::clamp(componentRatio, 0.0f, 1.0f)
            : m_HeroFlipRatio.load(std::memory_order_relaxed);
        const auto& console = ConsoleRegistry::Get();
        if (console.HasVariable("r.Fluid.HeroFlipRatio"))
        {
            const f32 cvarVal = console.GetFloat("r.Fluid.HeroFlipRatio", fallback);
            if (std::isfinite(cvarVal))
                return std::clamp(cvarVal, 0.0f, 1.0f);
        }
        return std::clamp(fallback, 0.0f, 1.0f);
    }

    void ParticleFluidSimulationManager::SetHeroAnisotropicSsfrEnabled(bool enabled)
    {
        const bool prev = m_HeroAnisotropicSsfrEnabled.exchange(enabled, std::memory_order_relaxed);
        if (!enabled && !ConsoleRegistry::Get().GetBool("r.Fluid.HeroAnisotropicSsfr", false))
        {
            if (prev || m_HasGlobalOnlyHeroAniso.load(std::memory_order_acquire))
            {
                if (Renderer::IsCreated() && Renderer::Get().IsRenderThreadEnabled())
                    Renderer::Get().FlushRenderThread();
                for (auto& slot : m_Slots)
                {
                    if (!slot.ComponentWantsAniso && slot.AnisotropyBuffer != nullptr)
                        ReleaseSlotAnisotropyBuffer(slot);
                }
                m_HasGlobalOnlyHeroAniso.store(false, std::memory_order_release);
            }
        }
    }

    void ParticleFluidSimulationManager::SetHeroLocalFlipApicEnabled(bool enabled)
    {
        const bool prev = m_HeroLocalFlipApicEnabled.exchange(enabled, std::memory_order_relaxed);
        if (!enabled && !ConsoleRegistry::Get().GetBool("r.Fluid.HeroLocalFlipApic", false))
        {
            if (prev || m_HasGlobalOnlyHeroFlip.load(std::memory_order_acquire))
            {
                if (Renderer::IsCreated() && Renderer::Get().IsRenderThreadEnabled())
                    Renderer::Get().FlushRenderThread();
                for (auto& slot : m_Slots)
                {
                    if (!slot.ComponentWantsFlip && slot.FlipSolver != nullptr)
                        ReleaseSlotFlipSolver(slot);
                }
                m_HasGlobalOnlyHeroFlip.store(false, std::memory_order_release);
            }
        }
    }

    void ParticleFluidSimulationManager::SetHeroHighResSdf128Enabled(bool enabled)
    {
        const bool prev = m_HeroHighResSdf128Enabled.exchange(enabled, std::memory_order_relaxed);
        if (!enabled && !ConsoleRegistry::Get().GetBool("r.Fluid.HeroHighResSdf128", false))
        {
            if (prev || m_HasGlobalOnlyHeroSdf128.load(std::memory_order_acquire))
            {
                if (Renderer::IsCreated() && Renderer::Get().IsRenderThreadEnabled())
                    Renderer::Get().FlushRenderThread();
                for (auto& slot : m_Slots)
                {
                    if (!slot.ComponentWantsSdf128 && slot.HighResCollisionSdf128 != nullptr)
                        ReleaseSlotHighResSdf128(slot);
                }
                m_HasGlobalOnlyHeroSdf128.store(false, std::memory_order_release);
            }
        }
    }

    void ParticleFluidSimulationManager::SetHeroFlipRatio(f32 ratio) noexcept
    {
        const f32 clamped = std::isfinite(ratio) ? std::clamp(ratio, 0.0f, 1.0f) : 0.95f;
        m_HeroFlipRatio.store(clamped, std::memory_order_relaxed);
    }

    uint32 ParticleFluidSimulationManager::GetAllocatedHeroAnisotropyCount() const noexcept
    {
        uint32 count = 0u;
        for (const auto& slot : m_Slots)
        {
            if (slot.AnisotropyBuffer != nullptr)
                ++count;
        }
        return count;
    }

    uint32 ParticleFluidSimulationManager::GetAllocatedHeroFlipSolverCount() const noexcept
    {
        uint32 count = 0u;
        for (const auto& slot : m_Slots)
        {
            if (slot.FlipSolver && slot.FlipSolver->IsAllocated())
                ++count;
        }
        return count;
    }

    uint32 ParticleFluidSimulationManager::GetAllocatedHeroSdf128Count() const noexcept
    {
        uint32 count = 0u;
        for (const auto& slot : m_Slots)
        {
            if (slot.HighResCollisionSdf128 != nullptr)
                ++count;
        }
        return count;
    }

    uint64 ParticleFluidSimulationManager::GetAllocatedHeroVramBytes() const noexcept
    {
        uint64 bytes = 0ull;
        for (const auto& slot : m_Slots)
        {
            if (slot.AnisotropyBuffer != nullptr)
                bytes += static_cast<uint64>(slot.MaxParticles) * sizeof(GpuParticleAnisotropy);
            if (slot.FlipSolver)
                bytes += slot.FlipSolver->GetAllocatedVramBytes();
            if (slot.HighResCollisionSdf128 != nullptr)
            {
                const uint64 d = static_cast<uint64>(PBF_HERO_SDF_GRID_DIMENSION);
                bytes += d * d * d * 2ull;
            }
        }
        return bytes;
    }

    bool ParticleFluidSimulationManager::EnsureAnisotropyPipeline()
    {
        if (m_AnisotropyPipeline)
            return true;
        if (m_AnisotropyPipelineUnavailable)
            return false;
        m_AnisotropyPipeline = CreatePbfComputePipeline(L"Resources/Shader/pbfAnisotropyCS", L"pbfAnisotropyCS.cso");
        if (!m_AnisotropyPipeline)
        {
            m_AnisotropyPipelineUnavailable = true;
            return false;
        }
        return true;
    }

    bool ParticleFluidSimulationManager::EnsureHeroSdf128Pipeline()
    {
        if (m_HeroSdf128Pipeline)
            return true;
        if (m_HeroSdf128PipelineUnavailable)
            return false;
        m_HeroSdf128Pipeline = CreatePbfComputePipeline(L"Resources/Shader/heroFluidSdf128CS", L"heroFluidSdf128CS.cso");
        if (!m_HeroSdf128Pipeline)
        {
            m_HeroSdf128PipelineUnavailable = true;
            return false;
        }
        return true;
    }

    bool ParticleFluidSimulationManager::EnsureSlotAnisotropyBuffer(RHI* rhi, VolumeSlot& slot)
    {
        if (!rhi || slot.MaxParticles == 0u)
            return false;
        if (slot.AnisotropyBuffer)
            return true;
        const uint32 bytes = slot.MaxParticles * static_cast<uint32>(sizeof(GpuParticleAnisotropy));
        slot.AnisotropyBuffer = rhi->CreateBuffer(nullptr, bytes, sizeof(GpuParticleAnisotropy), ERHIBufferType::Storage);
        return slot.AnisotropyBuffer != nullptr;
    }

    void ParticleFluidSimulationManager::ReleaseSlotAnisotropyBuffer(VolumeSlot& slot)
    {
        Safe_Release(slot.AnisotropyBuffer);
    }

    bool ParticleFluidSimulationManager::EnsureSlotHighResSdf128(RHI* rhi, VolumeSlot& slot)
    {
        if (!rhi)
            return false;
        if (slot.HighResCollisionSdf128)
            return true;
        RHITextureDesc desc{};
        desc.width = PBF_HERO_SDF_GRID_DIMENSION;
        desc.height = PBF_HERO_SDF_GRID_DIMENSION;
        desc.depth = PBF_HERO_SDF_GRID_DIMENSION;
        desc.mipLevels = 1u;
        desc.arraySize = 1u;
        desc.sampleCount = ETextureSampleCount::TextureSampleCount1;
        desc.dimension = ETextureDimension::Texture3D;
        desc.format = ETextureFormat::R16_FLOAT;
        desc.usage = ETextureUsage::Sampler | ETextureUsage::ComputeReadWrite;
        slot.HighResCollisionSdf128 = rhi->CreateTexture(desc);
        slot.HighResSdf128Dirty = true;
        slot.HighResSdf128Hash = 0ull;
        return slot.HighResCollisionSdf128 != nullptr;
    }

    void ParticleFluidSimulationManager::ReleaseSlotHighResSdf128(VolumeSlot& slot)
    {
        Safe_Release(slot.HighResCollisionSdf128);
        slot.HighResSdf128Dirty = true;
        slot.HighResSdf128Hash = 0ull;
    }

    void ParticleFluidSimulationManager::ReleaseSlotFlipSolver(VolumeSlot& slot)
    {
        if (slot.FlipSolver)
        {
            slot.FlipSolver->Shutdown();
            slot.FlipSolver.reset();
        }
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

        const auto* rhi = Renderer::IsCreated() ? Renderer::Get().GetRHI() : nullptr;
        if (!rhi || !rhi->GetCapabilities().SupportsCompute || !rhi->GetCapabilities().SupportsStorageTextures)
        {
            ENGINE_LOG_WARN("GPU particle fluid (PBF) simulation requires Compute + StorageTexture capability; skipping.");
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
        if (!m_WaterImpactPipeline)
            m_WaterImpactPipeline = CreatePbfComputePipeline(L"Resources/Shader/pbfWaterImpactCS", L"pbfWaterImpactCS.cso");
        if (!m_SplatSdfPipeline)
            m_SplatSdfPipeline = CreatePbfComputePipeline(L"Resources/Shader/pbfSplatSdfCS", L"pbfSplatSdfCS.cso");
        if (!m_SsfrClearPipeline)
            m_SsfrClearPipeline = CreatePbfComputePipeline(L"Resources/Shader/pbfSsfrClearCS", L"pbfSsfrClearCS.cso");
        if (!m_SsfrSplatPipeline)
            m_SsfrSplatPipeline = CreatePbfComputePipeline(L"Resources/Shader/pbfSsfrSplatCS", L"pbfSsfrSplatCS.cso");
        if (!m_SsfrSmoothPipeline)
            m_SsfrSmoothPipeline = CreatePbfComputePipeline(L"Resources/Shader/pbfSsfrSmoothCS", L"pbfSsfrSmoothCS.cso");
        if (!m_WhitewaterSimPipeline)
            m_WhitewaterSimPipeline = CreatePbfComputePipeline(L"Resources/Shader/pbfWhitewaterSimCS", L"pbfWhitewaterSimCS.cso");
        if (!m_WhitewaterDrawPipeline)
            m_WhitewaterDrawPipeline = CreateAlphaBlendGraphicsPipeline(
                L"Resources/Shader/pbfWhitewaterVS", L"pbfWhitewaterVS.cso",
                L"Resources/Shader/pbfWhitewaterPS", L"pbfWhitewaterPS.cso");
        if (!m_CoreSheetDrawPipeline)
            m_CoreSheetDrawPipeline = CreateAlphaBlendGraphicsPipeline(
                L"Resources/Shader/pbfCoreSheetVS", L"pbfCoreSheetVS.cso",
                L"Resources/Shader/pbfCoreSheetPS", L"pbfCoreSheetPS.cso");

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
        const uint32 hashBufBytes = PbfContactOffset(maxParticles) + PBF_CONTACT_BYTES;
        const uint32 whitewaterBufBytes = PBF_WHITEWATER_MAX_PARTICLES * static_cast<uint32>(sizeof(GpuWhitewaterParticle));
        slot.ParticleBuffer = rhi->CreateBuffer(nullptr, particleBufBytes, sizeof(GpuFluidParticleState), ERHIBufferType::Storage);
        slot.HashGridBuffer = rhi->CreateBuffer(nullptr, hashBufBytes, sizeof(uint32), ERHIBufferType::Storage);
        slot.WhitewaterBuffer = rhi->CreateBuffer(nullptr, whitewaterBufBytes, sizeof(GpuWhitewaterParticle), ERHIBufferType::Storage);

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
        const mat4& worldMatrix, const mat4& worldToLocal, const vec3& halfExtents, const vec3& emitWorld)
    {
        const vec3 origin(worldMatrix[3]);
        const vec3 axisX(worldMatrix[0]);
        const vec3 axisZ(worldMatrix[2]);
        const bool moved = !slot.TerrainHeightTex ||
            glm::length(origin - slot.BakedTerrainOrigin) > 0.25f ||
            glm::length(halfExtents - slot.BakedTerrainExtents) > 0.1f ||
            glm::length(axisX - slot.BakedTerrainAxisX) > 0.02f ||
            glm::length(axisZ - slot.BakedTerrainAxisZ) > 0.02f;
        // 정지한 볼륨도 로딩 중 늦게 준비된 지형·수면을 감지한다.
        const auto& terrainWaterHooks = RenderDomainHooks::GetTerrainWaterHooks();
        constexpr uint64 checkInterval = 30u;
        if (!moved && slot.NextBoundaryCheck != 0u)
        {
            if (m_FrameCounter < slot.NextBoundaryCheck)
                return;
            slot.NextBoundaryCheck = m_FrameCounter + checkInterval;
            bool changed = false;
            for (size_t i = 0; i < slot.BoundaryXZ.size(); ++i)
            {
                const auto current = SamplePbfBoundary(terrainWaterHooks, registry, slot.BoundaryXZ[i]);
                if (current.DiffersFrom(slot.BakedBoundary[i]))
                {
                    changed = true;
                    ENGINE_LOG_INFO("PBF boundary changed at ({}, {}), terrain {} -> {}, water {} -> {}",
                        slot.BoundaryXZ[i].x, slot.BoundaryXZ[i].y, slot.BakedBoundary[i].TerrainY, current.TerrainY,
                        slot.BakedBoundary[i].WaterY, current.WaterY);
                    break;
                }
            }
            if (!changed)
                return;
        }

        if (!slot.TerrainHeightTex)
        {
            RHITextureDesc hDesc{};
            hDesc.width = PBF_TERRAIN_HEIGHTMAP_DIM;
            hDesc.height = PBF_TERRAIN_HEIGHTMAP_DIM;
            hDesc.depth = 1u;
            hDesc.mipLevels = 1u;
            hDesc.arraySize = 1u;
            hDesc.dimension = ETextureDimension::Texture2D;
            // R = 로컬 지형 높이(TerrainY), G = 로컬 호수/바다 수면 높이(WaterY, 물 없음 = -1e5f)
            hDesc.format = ETextureFormat::R32G32_FLOAT;
            hDesc.usage = ETextureUsage::Sampler;
            slot.TerrainHeightTex = rhi->CreateTexture(hDesc);
        }
        if (!slot.TerrainHeightTex)
            return;

        std::vector<vec2> heights(static_cast<size_t>(PBF_TERRAIN_HEIGHTMAP_DIM) * PBF_TERRAIN_HEIGHTMAP_DIM, vec2(-halfExtents.y, -1.0e5f));
        // 같은 위치의 높이만 비교한다. 바람이나 방출 속도 변화로 전체 맵을 다시 굽지 않는다.
        const vec2 end(origin.x, origin.z);
        const vec2 start = IsFinite(emitWorld) ? vec2(emitWorld.x, emitWorld.z) : end;
        slot.BoundaryXZ = { start, (start + end) * 0.5f, end };
        for (size_t i = 0; i < slot.BoundaryXZ.size(); ++i)
            slot.BakedBoundary[i] = SamplePbfBoundary(terrainWaterHooks, registry, slot.BoundaryXZ[i]);
        slot.NextBoundaryCheck = m_FrameCounter + checkInterval;
        slot.HasBakedPlunge = false;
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
                vec2 cellHeight(-halfExtents.y, -1.0e5f);
                const auto sample = SamplePbfBoundary(terrainWaterHooks, registry, vec2(worldPt.x, worldPt.z));
                if (sample.HasTerrain)
                    cellHeight.x = (worldToLocal * vec4(worldPt.x, sample.TerrainY, worldPt.z, 1.0f)).y;
                if (sample.HasWater)
                    cellHeight.y = (worldToLocal * vec4(worldPt.x, sample.WaterY, worldPt.z, 1.0f)).y;
                anyTerrain |= sample.HasTerrain || sample.HasWater;
                heights[static_cast<size_t>(z) * PBF_TERRAIN_HEIGHTMAP_DIM + x] = cellHeight;
            }
        }

        RHITextureDesc uploadDesc{};
        uploadDesc.width = PBF_TERRAIN_HEIGHTMAP_DIM;
        uploadDesc.height = PBF_TERRAIN_HEIGHTMAP_DIM;
        uploadDesc.depth = 1u;
        uploadDesc.mipLevels = 1u;
        uploadDesc.arraySize = 1u;
        uploadDesc.dimension = ETextureDimension::Texture2D;
        uploadDesc.format = ETextureFormat::R32G32_FLOAT;
        uploadDesc.usage = ETextureUsage::Sampler;
        uploadDesc.data = heights.data();
        uploadDesc.dataSize = static_cast<uint32>(heights.size() * sizeof(vec2));
        // 실패 시 매 프레임 64x64 지형/수면 쿼리 무한 재시도 폭주를 방지하기 위해 원점/범위를 먼저 기록
        slot.BakedTerrainOrigin = origin;
        slot.BakedTerrainExtents = halfExtents;
        slot.BakedTerrainAxisX = axisX;
        slot.BakedTerrainAxisZ = axisZ;
        if (IsSuccess(rhi->UploadTextureData(slot.TerrainHeightTex, uploadDesc)))
        {
            slot.HasBakedTerrain = anyTerrain;
            slot.HighResSdf128Dirty = true;
        }
        else
        {
            slot.HasBakedTerrain = false;
            ENGINE_LOG_WARN("ParticleFluidSimulationManager: failed to upload 2-channel terrain/water heightmap.");
        }
    }

    glm::uvec2 ResolveParticleFluidSsfrExtent(uint32 width, uint32 height, f32 scale) noexcept
    {
        if (width == 0u || height == 0u)
            return glm::uvec2(0u);
        const double pixels = static_cast<double>(width) * height;
        const double budgetScale = std::sqrt((1920.0 * 1080.0) / pixels);
        const double requested = std::isfinite(scale) ? std::clamp(scale, 0.5f, 1.0f) : 0.75f;
        const double effective = (std::min)(requested, budgetScale);
        return glm::uvec2(
            (std::max)(1u, static_cast<uint32>(std::floor(width * effective))),
            (std::max)(1u, static_cast<uint32>(std::floor(height * effective))));
    }

    bool ParticleFluidSimulationManager::EnsureSsfrTextures(RHI* rhi, uint32 width, uint32 height)
    {
        // Half-Res(최소 160x90)로 SSFR 깊이/두께/스무딩 수행: 60fps 고성능 + 매끄러운 입자 융합
        const auto target = ResolveParticleFluidSsfrExtent(width, height,
            ConsoleRegistry::Get().GetFloat("r.Water.SsfrScale", 0.75f));
        const uint32 targetW = target.x;
        const uint32 targetH = target.y;
        if (m_SsfrDepthU32 && m_SsfrThicknessU32 && m_SsfrFoamU32 &&
            m_SsfrDepthSmoothA && m_SsfrDepthSmoothB && m_SsfrAttrSmoothA && m_SsfrAttrSmoothB &&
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
        m_SsfrAttrSmoothA = createTex2D(ETextureFormat::R16G16_FLOAT);
        m_SsfrAttrSmoothB = createTex2D(ETextureFormat::R16G16_FLOAT);

        if (!m_SsfrDepthU32 || !m_SsfrThicknessU32 || !m_SsfrFoamU32 ||
            !m_SsfrDepthSmoothA || !m_SsfrDepthSmoothB || !m_SsfrAttrSmoothA || !m_SsfrAttrSmoothB)
        {
            ReleaseSsfrTextures();
            return false;
        }
        m_SsfrWidth = targetW;
        m_SsfrHeight = targetH;
        ENGINE_LOG_INFO("ParticleFluidSSFR: render {}x{}, surface {}x{}", width, height, targetW, targetH);
        return true;
    }

    void ParticleFluidSimulationManager::ReleaseSsfrTextures()
    {
        Safe_Release(m_SsfrDepthU32);
        Safe_Release(m_SsfrThicknessU32);
        Safe_Release(m_SsfrFoamU32);
        Safe_Release(m_SsfrDepthSmoothA);
        Safe_Release(m_SsfrDepthSmoothB);
        Safe_Release(m_SsfrAttrSmoothA);
        Safe_Release(m_SsfrAttrSmoothB);
        m_SsfrWidth = 0u;
        m_SsfrHeight = 0u;
    }

    bool ParticleFluidSimulationManager::EnsureWaterImpactTexture(RHI* rhi)
    {
        if (m_WaterImpactU32)
            return true;
        if (!rhi)
            return false;
        RHITextureDesc desc{};
        desc.width = PBF_WATER_IMPACT_DIM;
        desc.height = PBF_WATER_IMPACT_DIM;
        desc.format = ETextureFormat::R32_UINT;
        desc.dimension = ETextureDimension::Texture2D;
        desc.usage = ETextureUsage::Sampler | ETextureUsage::ComputeReadWrite;
        m_WaterImpactU32 = rhi->CreateTexture(desc);
        return m_WaterImpactU32 != nullptr;
    }

    void ParticleFluidSimulationManager::DispatchWaterImpactMap(RHI* rhi)
    {
        m_HasWaterImpact = false;
        if (!rhi || !m_WaterImpactPipeline || m_ActiveViews.empty())
            return;
        if (!EnsureWaterImpactTexture(rhi))
            return;

        vec2 minXZ(1.0e9f, 1.0e9f);
        vec2 maxXZ(-1.0e9f, -1.0e9f);
        RHIBuffer* firstParticleBuf = nullptr;
        for (const auto& v : m_ActiveViews)
        {
            if (!v.ParticleBuffer || v.MaxParticles == 0u)
                continue;
            if (!firstParticleBuf)
                firstParticleBuf = v.ParticleBuffer;
            const vec3 center(v.LocalToWorld[3]);
            const vec3 ax = vec3(v.LocalToWorld[0]) * v.BoundsHalfExtents.x;
            const vec3 ay = vec3(v.LocalToWorld[1]) * v.BoundsHalfExtents.y;
            const vec3 az = vec3(v.LocalToWorld[2]) * v.BoundsHalfExtents.z;
            const f32 reachX = std::abs(ax.x) + std::abs(ay.x) + std::abs(az.x) + 2.5f;
            const f32 reachZ = std::abs(ax.z) + std::abs(ay.z) + std::abs(az.z) + 2.5f;
            minXZ.x = (std::min)(minXZ.x, center.x - reachX);
            minXZ.y = (std::min)(minXZ.y, center.z - reachZ);
            maxXZ.x = (std::max)(maxXZ.x, center.x + reachX);
            maxXZ.y = (std::max)(maxXZ.y, center.z + reachZ);
        }
        if (!firstParticleBuf)
            return;

        const f32 span = (std::max)((std::max)(maxXZ.x - minXZ.x, maxXZ.y - minXZ.y), 8.0f);
        const vec2 centerXZ = 0.5f * (minXZ + maxXZ);
        const vec2 originXZ = centerXZ - vec2(span * 0.5f);
        const f32 invSpan = 1.0f / span;

        WaterImpactSplatParams params{};
        params.OriginAndInvSpan = vec4(originXZ, invSpan, 0.0f);
        params.Resolution = PBF_WATER_IMPACT_DIM;
        params.PassMode = 0u;

        const uint32 clearGroups = (PBF_WATER_IMPACT_DIM * PBF_WATER_IMPACT_DIM + 255u) / 256u;
        bool ok =
            IsSuccess(rhi->BindPipeline(m_WaterImpactPipeline)) &&
            IsSuccess(rhi->BindConstantBuffer(&params, sizeof(params), 2)) &&
            IsSuccess(rhi->BindComputeStorageBuffer(firstParticleBuf, 0u)) &&
            IsSuccess(rhi->BindComputeStorageTexture(m_WaterImpactU32, 0u)) &&
            IsSuccess(rhi->Dispatch(clearGroups, 1u, 1u)) &&
            IsSuccess(rhi->ResourceBarrierUAV(m_WaterImpactU32));

        for (const auto& v : m_ActiveViews)
        {
            if (!ok)
                break;
            if (!v.ParticleBuffer || v.MaxParticles == 0u)
                continue;
            params.LocalToWorld = v.LocalToWorld;
            params.MaxParticles = v.MaxParticles;
            params.PassMode = 1u;
            const uint32 pGroups = GetParticleFluidDispatchGroups(v.MaxParticles);
            ok =
                IsSuccess(rhi->BindConstantBuffer(&params, sizeof(params), 2)) &&
                IsSuccess(rhi->BindComputeStorageBuffer(v.ParticleBuffer, 0u)) &&
                IsSuccess(rhi->BindComputeStorageTexture(m_WaterImpactU32, 0u)) &&
                IsSuccess(rhi->Dispatch(pGroups, 1u, 1u)) &&
                IsSuccess(rhi->ResourceBarrierUAV(m_WaterImpactU32));
        }

        (void)rhi->BindComputeStorageTexture(nullptr, 0u);
        if (ok)
        {
            m_WaterImpactBounds = vec4(originXZ, invSpan, invSpan);
            m_HasWaterImpact = true;
        }
    }

    void ParticleFluidSimulationManager::ReleaseSlotBuffers(VolumeSlot& slot)
    {
        Safe_Release(slot.ParticleBuffer);
        Safe_Release(slot.HashGridBuffer);
        Safe_Release(slot.WhitewaterBuffer);
        Safe_Release(slot.SdfVolume);
        Safe_Release(slot.TerrainHeightTex);
        ReleaseSlotAnisotropyBuffer(slot);
        ReleaseSlotHighResSdf128(slot);
        ReleaseSlotFlipSolver(slot);
        slot.ComponentWantsAniso = false;
        slot.ComponentWantsFlip = false;
        slot.ComponentWantsSdf128 = false;
        slot.HasBakedTerrain = false;
        slot.NextBoundaryCheck = 0u;
        slot.HasPlungeWater = false;
        slot.HasBakedPlunge = false;
        slot.Owner = entt::null;
        slot.MaxParticles = 0u;
        slot.SpawnCursor = 0u;
        slot.SpawnAccumulator = 0.0f;
        slot.WhitewaterCursor = 0u;
        slot.WhitewaterSpawnAccum = 0.0f;
        slot.NeedsReset = true;
        slot.WhitewaterNeedsReset = true;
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
        target->NextBoundaryCheck = 0u;
        target->HasBakedTerrain = false;
        target->HasBakedPlunge = false;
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

        // Pass 6: Finalize Velocity + XSPH Viscosity + 호수 수면 흡수(Absorption) & Splash + Whitewater Energy
        if (bindTerrain)
        {
            rhi->BindSampler(m_LinearClampSampler);
            rhi->BindTexture(slot.TerrainHeightTex, MAX_MATERIAL_TEXTURE_SLOTS);
        }
        ok =
            IsSuccess(rhi->BindPipeline(m_FinalizeVelocityPipeline)) &&
            IsSuccess(rhi->BindConstantBuffer(&params, sizeof(params), 2)) &&
            IsSuccess(rhi->BindComputeStorageBuffer(slot.ParticleBuffer, 0u)) &&
            IsSuccess(rhi->BindComputeStorageBuffer(slot.HashGridBuffer, 1u)) &&
            IsSuccess(rhi->Dispatch(particleGroups, 1u, 1u)) &&
            IsSuccess(rhi->ResourceBarrierUAV(slot.ParticleBuffer)) &&
            (params.ContactCapacity == 0u || IsSuccess(rhi->ResourceBarrierUAV(slot.HashGridBuffer)));
        if (bindTerrain)
            rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS);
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

    bool ParticleFluidSimulationManager::DispatchHighResCollisionSdf128(
        RHI* rhi, VolumeSlot& slot, const PbfSimParams& params)
    {
        if (!rhi || !EnsureHeroSdf128Pipeline() || !EnsureSlotHighResSdf128(rhi, slot))
            return false;

        const uint64 stateHash = ComputeHeroSdf128StateHash(params, slot.BakedTerrainOrigin, slot.HasBakedTerrain);
        if (!slot.HighResSdf128Dirty && slot.HighResSdf128Hash == stateHash)
            return true;

        const bool bindTerrain = (params.Flags & PBF_FLAG_HAS_TERRAIN_HEIGHTMAP) != 0u && slot.TerrainHeightTex != nullptr;
        if (bindTerrain)
        {
            rhi->BindSampler(m_LinearClampSampler);
            rhi->BindTexture(slot.TerrainHeightTex, MAX_MATERIAL_TEXTURE_SLOTS);
        }

        constexpr uint32 groups = (PBF_HERO_SDF_GRID_DIMENSION + 7u) / 8u;
        const bool ok =
            IsSuccess(rhi->BindPipeline(m_HeroSdf128Pipeline)) &&
            IsSuccess(rhi->BindConstantBuffer(&params, sizeof(params), 2)) &&
            IsSuccess(rhi->BindComputeStorageTexture(slot.HighResCollisionSdf128, 0u)) &&
            IsSuccess(rhi->Dispatch(groups, groups, groups)) &&
            IsSuccess(rhi->ResourceBarrierUAV(slot.HighResCollisionSdf128));

        rhi->BindComputeStorageTexture(nullptr, 0u);
        if (bindTerrain)
            rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS);

        if (ok)
        {
            slot.HighResSdf128Hash = stateHash;
            slot.HighResSdf128Dirty = false;
        }
        return ok;
    }

    bool ParticleFluidSimulationManager::DispatchAnisotropyPass(
        RHI* rhi, VolumeSlot& slot, const PbfSimParams& params)
    {
        if (!rhi || !slot.ParticleBuffer || !slot.HashGridBuffer || slot.MaxParticles == 0u)
            return false;
        if (!EnsureAnisotropyPipeline() || !EnsureSlotAnisotropyBuffer(rhi, slot))
            return false;

        // HashGridBuffer는 DispatchPbfSimulation 이후 이번 프레임에 더 이상 UAV로 쓰이지 않으므로
        // space5 Bindless SRV로 전환해 읽기 전용 조회한다. ParticleBuffer는 UAV(u0) 상태를 유지한다.
        if (IsFailure(rhi->TransitionStorageBufferToShaderRead(slot.HashGridBuffer)))
            return false;
        const uint32 hashBindlessIdx = rhi->GetBindlessIndex(slot.HashGridBuffer);
        if (hashBindlessIdx == RHI::INVALID_BINDLESS_INDEX)
            return false;

        PbfAnisotropyParamsGPU anisoParams{};
        anisoParams.HashGridBindlessIndex = hashBindlessIdx;
        anisoParams.SmoothingLambda = 0.55f;
        anisoParams.MaxStretchRatio = 4.0f;
        anisoParams.MinScale = 0.35f;
        anisoParams.MaxScale = 2.2f;
        anisoParams.MinNeighbors = 6u;

        const uint32 particleGroups = GetParticleFluidDispatchGroups(slot.MaxParticles);
        const bool ok =
            IsSuccess(rhi->BindPipeline(m_AnisotropyPipeline)) &&
            IsSuccess(rhi->BindConstantBuffer(&params, sizeof(params), 2)) &&
            IsSuccess(rhi->BindConstantBuffer(&anisoParams, sizeof(anisoParams), 3)) &&
            IsSuccess(rhi->BindComputeStorageBuffer(slot.ParticleBuffer, 0u)) &&
            IsSuccess(rhi->BindComputeStorageBuffer(slot.AnisotropyBuffer, 1u)) &&
            IsSuccess(rhi->Dispatch(particleGroups, 1u, 1u)) &&
            IsSuccess(rhi->TransitionStorageBufferToShaderRead(slot.AnisotropyBuffer));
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
                {
                    m_SsfrLiquidColor = v.LiquidColor;
                    m_SsfrAerationStrength = v.EffectiveAeration;
                }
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

        rhi->BeginPassMetrics(L"ParticleFluidSSFR");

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
        {
            rhi->EndPassMetrics();
            return false;
        }

        // 2. Splat each ScreenSpaceFluid volume
        for (const auto& v : m_ActiveViews)
        {
            if (v.SurfaceMode != EParticleFluidSurfaceMode::ScreenSpaceFluid || !v.ParticleBuffer)
                continue;
            SsfrParams splatParams = params;
            splatParams.LocalToWorld = v.LocalToWorld;
            splatParams.MaxParticles = v.MaxParticles;
            splatParams.ParticleRadius = v.ParticleRadius;
            // Splat shares the constant-buffer layout; its first blur slot is the pixel scale.
            splatParams.BlurDirX = 2.0f * static_cast<f32>(m_SsfrHeight) / static_cast<f32>(screenHeight);
            // Splat-only aliases: fade on falling core sheets, not ordinary fluid volumes.
            // The core sheet supplies continuous water at the emitter while SSFR develops downstream.
            if (v.EnableCoreSheet && std::isfinite(v.CoreEmitWorld.y) && std::isfinite(v.CoreWaterY)
                && v.CoreEmitWorld.y - v.CoreWaterY > 1.0f)
            {
                splatParams.BlurDirY = std::clamp(v.CoreHalfWidth * 0.8f, 0.5f, 2.0f);
                splatParams.PassIndex = std::bit_cast<uint32>(v.CoreEmitWorld.y);
            }
            // U4-1 Opt-In Anisotropic SSFR: 0xFFFFFFFFu keeps the default spherical splat path untouched
            if (v.AnisotropicSsfrActive && v.AnisotropyBuffer != nullptr)
            {
                const uint32 anisoIdx = rhi->GetBindlessIndex(v.AnisotropyBuffer);
                splatParams.AnisotropyBufferIndex = anisoIdx;
                splatParams.AnisotropyStrength = (anisoIdx != RHI::INVALID_BINDLESS_INDEX) ? 1.0f : 0.0f;
                splatParams.AnisotropyMinScale = 0.35f;
                splatParams.AnisotropyMaxScale = 2.2f;
            }
            else
            {
                splatParams.AnisotropyBufferIndex = RHI::INVALID_BINDLESS_INDEX;
                splatParams.AnisotropyStrength = 0.0f;
            }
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
            {
                rhi->EndPassMetrics();
                return false;
            }
        }

        // 3~6. Narrow-Range Bilateral Filter 2회 반복 (깊이 + 두께·거품(R16G16F) 동시 스무딩, 추가 패스 0회)
        auto runSmoothPass = [&](f32 dirX, f32 dirY, uint32 passIdx,
            RHITexture* depthIn, RHITexture* attrIn, RHITexture* depthOut, RHITexture* attrOut) -> bool
        {
            params.BlurDirX = dirX;
            params.BlurDirY = dirY;
            params.PassIndex = passIdx;
            bool bound =
                IsSuccess(rhi->BindPipeline(m_SsfrSmoothPipeline)) &&
                IsSuccess(rhi->BindConstantBuffer(&params, sizeof(params), 2)) &&
                IsSuccess(rhi->BindComputeStorageTexture(depthOut, 0u)) &&
                IsSuccess(rhi->BindComputeStorageTexture(attrOut, 1u));
            if (passIdx == 0u)
            {
                bound = bound &&
                    IsSuccess(rhi->BindTexture(m_SsfrDepthU32, MAX_MATERIAL_TEXTURE_SLOTS)) &&
                    IsSuccess(rhi->BindTexture(m_SsfrThicknessU32, MAX_MATERIAL_TEXTURE_SLOTS + 2u)) &&
                    IsSuccess(rhi->BindTexture(m_SsfrFoamU32, MAX_MATERIAL_TEXTURE_SLOTS + 3u));
            }
            else
            {
                bound = bound &&
                    IsSuccess(rhi->BindTexture(depthIn, MAX_MATERIAL_TEXTURE_SLOTS + 1u)) &&
                    IsSuccess(rhi->BindTexture(attrIn, MAX_MATERIAL_TEXTURE_SLOTS + 4u));
            }
            const bool dispatched = bound &&
                IsSuccess(rhi->Dispatch(gx, gy, 1u)) &&
                IsSuccess(rhi->ResourceBarrierUAV(depthOut)) &&
                IsSuccess(rhi->ResourceBarrierUAV(attrOut));
            if (passIdx == 0u)
            {
                rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS);
                rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS + 2u);
                rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS + 3u);
            }
            else
            {
                rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS + 1u);
                rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS + 4u);
            }
            rhi->BindComputeStorageTexture(nullptr, 0u);
            rhi->BindComputeStorageTexture(nullptr, 1u);
            return dispatched;
        };

        ok = runSmoothPass(1.0f, 0.0f, 0u, m_SsfrDepthU32, nullptr, m_SsfrDepthSmoothA, m_SsfrAttrSmoothA) &&
             runSmoothPass(0.0f, 1.0f, 1u, m_SsfrDepthSmoothA, m_SsfrAttrSmoothA, m_SsfrDepthSmoothB, m_SsfrAttrSmoothB) &&
             runSmoothPass(1.0f, 0.0f, 1u, m_SsfrDepthSmoothB, m_SsfrAttrSmoothB, m_SsfrDepthSmoothA, m_SsfrAttrSmoothA) &&
             runSmoothPass(0.0f, 1.0f, 1u, m_SsfrDepthSmoothA, m_SsfrAttrSmoothA, m_SsfrDepthSmoothB, m_SsfrAttrSmoothB);

        rhi->EndPassMetrics();
        m_HasActiveSsfrVolumes = ok;
        return ok;
    }

    void ParticleFluidSimulationManager::PrepareTerrainHeightmaps(
        RHI* rhi, const entt::registry& registry, const vec3& cameraPosition)
    {
        if (!rhi)
            return;

        // Phase Q5: RenderPass 진입 전 Submit 단계에서 빌트인 Whitewater 4x4 플립북 2종 사전 레지던시 보장
        EnsureWhitewaterFlipbooks();

        const auto selectedEntities = SelectActiveParticleFluidEntities(registry, cameraPosition, PBF_MAX_ACTIVE_VOLUMES);
        const vec4 sceneWind = ReadSceneWindMotion(FindSceneWind(registry));
        const f32 windSpeed = std::isfinite(sceneWind.z) ? (std::max)(sceneWind.z, 0.0f) : 0.0f;
        const f32 windStrength = std::isfinite(sceneWind.w) ? (std::max)(sceneWind.w, 0.0f) : 0.0f;
        const vec3 sceneWorldWind(
            std::isfinite(sceneWind.x) ? sceneWind.x * windSpeed * windStrength : 0.0f,
            0.0f,
            std::isfinite(sceneWind.y) ? sceneWind.y * windSpeed * windStrength : 0.0f);

        for (entt::entity entity : selectedEntities)
        {
            const auto* volume = registry.try_get<ParticleFluidVolumeComponent>(entity);
            const auto* transform = registry.try_get<WorldTransformComponent>(entity);
            if (!volume || !transform)
                continue;

            VolumeSlot* slot = AcquireSlot(rhi, entity, volume->ParticleBudget);
            if (!slot)
                continue;

            const vec3 safeBounds = IsFinite(volume->BoundsHalfExtents)
                ? glm::clamp(volume->BoundsHalfExtents, vec3(0.5f), vec3(100.0f))
                : vec3(8.0f, 10.0f, 8.0f);
            const vec3 emitWorld = vec3(transform->worldMatrix * vec4(volume->EmitterOffset, 1.0f));
            if (volume->EnableTerrainCollision)
                EnsureSlotTerrainHeightmap(rhi, registry, *slot, transform->worldMatrix,
                    glm::inverse(transform->worldMatrix), safeBounds, emitWorld);

            // Phase Q3/Q6: 볼륨의 호수 착수 지점 및 낙하 시간 캐싱 (중력 + 씬 바람 포물선 일치)
            const vec3 velWorld = mat3(transform->worldMatrix) * volume->InitialVelocity;
            const vec3 windAccel = volume->UseSceneWind ? sceneWorldWind : vec3(0.0f);
            const bool plungeDirty = !slot->HasBakedPlunge ||
                slot->PlungeTerrainCollision != volume->EnableTerrainCollision ||
                glm::length(emitWorld - slot->PlungeEmitCache) > 0.1f ||
                glm::length(velWorld - slot->PlungeVelCache) > 0.1f ||
                glm::length(windAccel - slot->PlungeWindCache) > 0.1f;
            if (plungeDirty)
            {
                const vec3 accel = vec3(0.0f, -9.81f, 0.0f) + windAccel;
                const auto impact = PredictWaterfallImpact(registry, RenderDomainHooks::GetTerrainWaterHooks(),
                    emitWorld, velWorld, accel, volume->EnableTerrainCollision);
                const bool hitWater = impact.HitWater;
                const vec3 impactWorld = impact.World;
                const f32 impactSpeed = impact.ImpactSpeed;
                f32 fallTime = impact.FallTime;
                if (!hitWater && !impact.HitTerrain)
                {
                    // 호수가 없을 때는 볼륨 바닥까지의 낙하 시간 추정
                    const f32 dropH = (std::max)(volume->EmitterOffset.y + safeBounds.y, 1.0f);
                    const f32 v0Down = (std::max)(-velWorld.y, 0.0f);
                    fallTime = std::clamp((-v0Down + std::sqrt(v0Down * v0Down + 2.0f * 9.81f * dropH)) / 9.81f, 0.25f, 3.5f);
                }
                const f32 scaleXZ = (std::max)(glm::length(vec3(transform->worldMatrix[0])), glm::length(vec3(transform->worldMatrix[2])));
                const f32 emitRad = (std::max)(volume->EmitterHalfExtents.x, volume->EmitterHalfExtents.z) * (std::max)(scaleXZ, 0.1f);
                slot->PlungeEmitCache = emitWorld;
                slot->PlungeVelCache = velWorld;
                slot->PlungeWindCache = windAccel;
                slot->PlungeWorld = impactWorld;
                slot->PlungeRadius = std::clamp(emitRad * 1.45f + 0.42f, 0.65f, 2.6f);
                slot->PlungeSpeed = (std::max)(impactSpeed, 4.0f);
                slot->PlungeFallTime = fallTime;
                slot->HasPlungeWater = hitWater;
                slot->HasBakedPlunge = true;
                slot->PlungeTerrainCollision = volume->EnableTerrainCollision;
            }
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
            m_HasWaterImpact = false;
            m_HasGlobalOnlyHeroAniso.store(false, std::memory_order_release);
            m_HasGlobalOnlyHeroFlip.store(false, std::memory_order_release);
            m_HasGlobalOnlyHeroSdf128.store(false, std::memory_order_release);
            m_PrevInteractorPositions.clear();
            m_PrevObstaclePositions.clear();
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
            if (!IsFinite(worldPos))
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

        std::unordered_map<entt::entity, vec3> nextObstaclePositions;
        const std::vector<PbfWorldObstacle> worldObstacles =
            CollectPbfWorldObstacles(registry, m_PrevObstaclePositions, nextObstaclePositions, safeDt);
        m_PrevObstaclePositions = std::move(nextObstaclePositions);

        const bool globalAniso = ResolveGlobalAnisotropicSsfr();
        const bool globalFlip = ResolveGlobalLocalFlipApic();
        const bool globalSdf128 = ResolveGlobalHighResSdf128();
        bool anyGlobalOnlyAniso = false;
        bool anyGlobalOnlyFlip = false;
        bool anyGlobalOnlySdf128 = false;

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

            slot->ComponentWantsAniso = volume->bEnableAnisotropicSsfr;
            slot->ComponentWantsFlip = volume->bEnableLocalFlipApic;
            slot->ComponentWantsSdf128 = volume->bEnableHighResSdf128;

            const bool wantSdf128 = volume->bEnableHighResSdf128 || globalSdf128;
            const bool wantFlip = volume->bEnableLocalFlipApic || globalFlip;
            const bool wantAniso = (volume->SurfaceMode == EParticleFluidSurfaceMode::ScreenSpaceFluid)
                && (volume->bEnableAnisotropicSsfr || globalAniso);

            // Zero-Cost OFF Contract: runtime OFF toggle immediately releases optional Hero GPU resources
            if (!wantSdf128 && slot->HighResCollisionSdf128 != nullptr)
                ReleaseSlotHighResSdf128(*slot);
            if (!wantFlip && slot->FlipSolver != nullptr)
                ReleaseSlotFlipSolver(*slot);
            if (!wantAniso && slot->AnisotropyBuffer != nullptr)
                ReleaseSlotAnisotropyBuffer(*slot);

            uint32 spawnCount = 0u;
            const bool wasReset = slot->NeedsReset;
            if (!slot->NeedsReset && safeDt > 0.0f)
            {
                if (volume->CohesiveBlobMode)
                {
                    if (slot->SpawnCursor == 0u)
                        spawnCount = std::clamp(volume->CohesiveBlobParticleCount, 64u, slot->MaxParticles);
                }
                else if (std::isfinite(volume->EmissionRate) && volume->EmissionRate > 0.0f)
                {
                    slot->SpawnAccumulator += std::clamp(volume->EmissionRate, 0.0f, 20000.0f) * safeDt;
                    spawnCount = static_cast<uint32>(slot->SpawnAccumulator);
                    slot->SpawnAccumulator -= static_cast<f32>(spawnCount);
                }
            }

            const mat4 worldToLocal = glm::inverse(transform->worldMatrix);
            PbfSimParams params = BuildPbfSimParams(
                *volume, transform->worldMatrix, sceneWindMotion, dt, elapsedTime,
                slot->SpawnCursor, spawnCount, static_cast<uint32>(m_FrameCounter), slot->NeedsReset);

            if (volume->EnableTerrainCollision && slot->HasBakedTerrain && slot->TerrainHeightTex)
                params.Flags |= PBF_FLAG_HAS_TERRAIN_HEIGHTMAP;

            if (volume->EnableInteractors && !worldInteractors.empty())
                PopulatePbfLocalInteractors(params, worldToLocal, worldInteractors);

            if (volume->EnableColliderCollision && !worldObstacles.empty())
                PopulatePbfLocalObstacles(params, entity, worldToLocal, worldObstacles, volume->IgnoreObstacleEntity);

            // U4-3 Opt-In High-Res 128^3 Local Collision SDF (0 VRAM / 0 dispatches when OFF)
            bool sdf128Ready = false;
            if (wantSdf128)
                sdf128Ready = DispatchHighResCollisionSdf128(rhi, *slot, params);

            const bool needs3DSdf = (volume->SurfaceMode != EParticleFluidSurfaceMode::ScreenSpaceFluid);
            bool contactsReady = false;
            bool pbfDispatched = false;
            if (params.DeltaTime > 0.0f || slot->NeedsReset)
            {
                if (!slot->NeedsReset && (params.ObstacleCount > 0u || (params.Flags & PBF_FLAG_HAS_TERRAIN_HEIGHTMAP)))
                {
                    params.ContactCapacity = PBF_CONTACT_CAPACITY;
                    params.ContactLocalToWorld = transform->worldMatrix;
                    params.ContactNormalToWorld = glm::transpose(worldToLocal);
                }
                pbfDispatched = DispatchPbfSimulation(rhi, *slot, params, needs3DSdf);
                contactsReady = pbfDispatched && params.ContactCapacity > 0u;
                if (pbfDispatched && spawnCount > 0u)
                    slot->SpawnCursor = (slot->SpawnCursor + spawnCount) % slot->MaxParticles;
            }

            // U4-2 Opt-In Local 3D MAC APIC/FLIP Hybrid Solver (0 VRAM / 0 dispatches when OFF)
            bool flipActive = false;
            if (wantFlip && pbfDispatched && !wasReset && params.DeltaTime > 0.0f)
            {
                if (!slot->FlipSolver)
                    slot->FlipSolver = std::make_unique<HeroFluidFlipSolver>();

                HeroFluidFlipConfig flipCfg{};
                flipCfg.GridDim = PBF_HERO_FLIP_DEFAULT_GRID_DIM;
                flipCfg.PressureIterations = 16u;
                flipCfg.FlipRatio = ResolveHeroFlipRatio(volume->HeroFlipRatio);
                flipCfg.SorOmega = 1.55f;

                HeroFluidFlipStepInput flipInput{};
                flipInput.BoundsHalfExtents = params.BoundsHalfExtents;
                flipInput.GravityLocal = params.GravityLocal;
                flipInput.LocalWindAccel = params.LocalWindAccel;
                flipInput.TerrainFloorPlane = params.TerrainFloorPlane;
                flipInput.DeltaTime = params.DeltaTime;
                flipInput.ParticleRadius = params.ParticleRadius;
                flipInput.MaxParticles = slot->MaxParticles;
                flipInput.ContainInBox = volume->ContainInBox;
                flipInput.ResetHistory = wasReset;
                flipInput.CollisionSdf128SRV = sdf128Ready ? slot->HighResCollisionSdf128 : nullptr;
                flipInput.TerrainHeightSRV = ((params.Flags & PBF_FLAG_HAS_TERRAIN_HEIGHTMAP) != 0u) ? slot->TerrainHeightTex : nullptr;
                flipInput.LinearClampSampler = m_LinearClampSampler;

                flipActive = slot->FlipSolver->DispatchStep(rhi, slot->ParticleBuffer, flipCfg, flipInput);
            }

            // U4-1 Opt-In Anisotropic SSFR Covariance & 3x3 Jacobi Eigendecomposition (0 VRAM / 0 dispatches when OFF)
            bool anisotropyReady = false;
            if (wantAniso && pbfDispatched && !wasReset)
            {
                anisotropyReady = DispatchAnisotropyPass(rhi, *slot, params);
            }

            if (!slot->ComponentWantsAniso && slot->AnisotropyBuffer != nullptr)
                anyGlobalOnlyAniso = true;
            if (!slot->ComponentWantsFlip && slot->FlipSolver != nullptr)
                anyGlobalOnlyFlip = true;
            if (!slot->ComponentWantsSdf128 && slot->HighResCollisionSdf128 != nullptr)
                anyGlobalOnlySdf128 = true;

            // Phase Q3: 착수부 GPU Whitewater(Splash + Mist) 2차 입자 시뮬레이션
            // 실제 PBF 입자(slot->ParticleBuffer, u1) 중 수면 접촉 마커가 찍힌 실시간 좌표에서 직접 스폰
            bool whitewaterReady = false;
            if (volume->EnableWhitewater && slot->WhitewaterBuffer && slot->ParticleBuffer && m_WhitewaterSimPipeline)
            {
                uint32 wwSpawnCount = 0u;
                if (!slot->WhitewaterNeedsReset && safeDt > 0.0f && volume->EmissionRate > 0.0f)
                {
                    // 프로브 히트 확률을 고려해 스폰 시도율을 넉넉히 부여 (실제 접촉 입자가 없으면 스폰 0건)
                    const f32 wwRate = std::clamp(volume->EmissionRate * 0.85f, 240.0f, 2600.0f);
                    slot->WhitewaterSpawnAccum += wwRate * safeDt;
                    wwSpawnCount = static_cast<uint32>(slot->WhitewaterSpawnAccum);
                    slot->WhitewaterSpawnAccum -= static_cast<f32>(wwSpawnCount);
                }

                WhitewaterSimParams wwParams{};
                wwParams.LocalToWorld = transform->worldMatrix;
                const vec3 windDir(sceneWindMotion.x, 0.0f, sceneWindMotion.y);
                const f32 windSpeed = sceneWindMotion.z * sceneWindMotion.w;
                wwParams.WindAndDeltaTime = vec4(windDir * windSpeed, safeDt);
                const f32 waterY = slot->HasPlungeWater ? slot->PlungeWorld.y : (transform->worldMatrix[3].y - params.BoundsHalfExtents.y);
                wwParams.SpeedTimeWaterReset = vec4(slot->PlungeSpeed, elapsedTime, waterY, slot->WhitewaterNeedsReset ? 1.0f : 0.0f);
                wwParams.MaxParticles = PBF_WHITEWATER_MAX_PARTICLES;
                wwParams.SpawnStart = slot->WhitewaterCursor;
                wwParams.SpawnCount = wwSpawnCount;
                wwParams.FrameSeed = static_cast<uint32>(m_FrameCounter);
                wwParams.FluidMaxParticles = slot->MaxParticles;

                const uint32 wwGroups = (PBF_WHITEWATER_MAX_PARTICLES + 255u) / 256u;
                const bool wwOk =
                    IsSuccess(rhi->BindPipeline(m_WhitewaterSimPipeline)) &&
                    IsSuccess(rhi->BindConstantBuffer(&wwParams, sizeof(wwParams), 2)) &&
                    IsSuccess(rhi->BindComputeStorageBuffer(slot->WhitewaterBuffer, 0u)) &&
                    IsSuccess(rhi->BindComputeStorageBuffer(slot->ParticleBuffer, 1u)) &&
                    IsSuccess(rhi->Dispatch(wwGroups, 1u, 1u)) &&
                    IsSuccess(rhi->TransitionStorageBufferToShaderRead(slot->WhitewaterBuffer));
                if (wwOk)
                {
                    if (slot->WhitewaterNeedsReset)
                        slot->WhitewaterNeedsReset = false;
                    else if (wwSpawnCount > 0u)
                        slot->WhitewaterCursor = (slot->WhitewaterCursor + wwSpawnCount) % PBF_WHITEWATER_MAX_PARTICLES;
                    whitewaterReady = true;
                }
            }

            ActiveParticleFluidView view{};
            view.Entity = entity;
            view.ParticleBuffer = slot->ParticleBuffer;
            view.HashGridBuffer = slot->HashGridBuffer;
            view.ContactOffsetBytes = contactsReady ? PbfContactOffset(slot->MaxParticles) : 0u;
            view.WhitewaterBuffer = whitewaterReady ? slot->WhitewaterBuffer : nullptr;
            view.SdfVolumeSRV = slot->SdfVolume;
            view.AnisotropyBuffer = anisotropyReady ? slot->AnisotropyBuffer : nullptr;
            view.HighResCollisionSdfSRV = sdf128Ready ? slot->HighResCollisionSdf128 : nullptr;
            view.AnisotropicSsfrActive = anisotropyReady;
            view.LocalFlipApicActive = flipActive;
            view.HighResSdf128Active = sdf128Ready;
            view.MaxParticles = slot->MaxParticles;
            view.WhitewaterCount = whitewaterReady ? PBF_WHITEWATER_MAX_PARTICLES : 0u;
            view.LocalToWorld = transform->worldMatrix;
            view.WorldToLocal = worldToLocal;
            view.BoundsHalfExtents = params.BoundsHalfExtents;
            view.ParticleRadius = params.ParticleRadius;
            view.LiquidColor = params.LiquidColor;
            view.SurfaceMode = volume->SurfaceMode;
            view.AppearanceProfile = volume->AppearanceProfile;
            view.EffectiveAeration = ResolveParticleFluidAerationStrength(volume->AppearanceProfile, volume->AerationStrength);
            // Phase Q6: 하이브리드 폭포 코어 수막 리본 파라미터 채우기
            view.EnableCoreSheet = volume->EnableCoreSheet;
            view.CoreSheetOpacity = std::clamp(volume->CoreSheetOpacity, 0.0f, 1.0f);
            view.CoreSheetScrollSpeed = std::clamp(volume->CoreSheetScrollSpeed, 0.2f, 12.0f);
            view.CoreEmitWorld = vec3(transform->worldMatrix * vec4(params.EmitterOffset, 1.0f));
            const vec3 axisXVec(transform->worldMatrix[0]);
            const f32 scaleX = glm::length(axisXVec);
            const f32 scaleZ = glm::length(vec3(transform->worldMatrix[2]));
            view.CoreAxisX = (scaleX > 1e-4f) ? (axisXVec / scaleX) : vec3(1.0f, 0.0f, 0.0f);
            view.CoreHalfWidth = params.EmitterHalfExtents.x * (std::max)(scaleX, 0.1f);
            view.CoreThickness = (std::max)(params.EmitterHalfExtents.z * (std::max)(scaleZ, 0.1f) * 0.65f, 0.15f);
            view.CoreVelWorld = mat3(transform->worldMatrix) * params.InitialVelocity;
            const vec3 windDirW(sceneWindMotion.x, 0.0f, sceneWindMotion.y);
            const f32 windSpd = std::isfinite(sceneWindMotion.z) ? (std::max)(sceneWindMotion.z, 0.0f) : 0.0f;
            const f32 windStr = std::isfinite(sceneWindMotion.w) ? (std::max)(sceneWindMotion.w, 0.0f) : 0.0f;
            const vec3 windAccelW = volume->UseSceneWind ? (windDirW * (windSpd * windStr)) : vec3(0.0f);
            view.CoreAccelWorld = vec3(0.0f, -9.81f, 0.0f) + windAccelW;
            view.CoreFallTime = slot->PlungeFallTime;
            view.CoreWaterY = slot->HasPlungeWater ? slot->PlungeWorld.y : (transform->worldMatrix[3].y - params.BoundsHalfExtents.y);
            m_ActiveViews.push_back(view);
        }
        DispatchWaterImpactMap(rhi);
        m_HasGlobalOnlyHeroAniso.store(anyGlobalOnlyAniso, std::memory_order_release);
        m_HasGlobalOnlyHeroFlip.store(anyGlobalOnlyFlip, std::memory_order_release);
        m_HasGlobalOnlyHeroSdf128.store(anyGlobalOnlySdf128, std::memory_order_release);
        rhi->EndPassMetrics();
    }

    uint32 ParticleFluidSimulationManager::CouplePlungeSplashes(
        const entt::registry& registry,
        f32 time,
        ShallowWater2DSolver* shallowWaterSolver,
        WaterFoamHistoryState* foamHistory,
        std::vector<WaterSplashEvent>* outEvents) const
    {
        const auto& hooks = RenderDomainHooks::GetTerrainWaterHooks();
        uint32 totalEmitted = 0u;

        for (const auto& slot : m_Slots)
        {
            if (slot.Owner == entt::null || !slot.HasBakedPlunge || !slot.HasPlungeWater)
                continue;

            RenderWaterSample waterSample{};
            if (!hooks.SampleWaterAt || !hooks.SampleWaterAt(registry, slot.PlungeWorld.x, slot.PlungeWorld.z, time, waterSample)
                || !waterSample.HasWater || waterSample.Depth <= 0.0f)
                continue;

            ParticleSplashContact contact{};
            contact.WorldPosition = vec3(slot.PlungeWorld.x, waterSample.WaterHeight, slot.PlungeWorld.z);
            contact.WorldVelocity = vec3(0.0f, -(std::max)(slot.PlungeSpeed, 0.5f), 0.0f);
            contact.ParticleRadius = std::clamp(slot.PlungeRadius * 0.25f, 0.08f, 0.65f);
            contact.MassScale = std::clamp(slot.PlungeRadius, 0.5f, 2.5f);

            const std::array<ParticleSplashContact, 1> batch{ contact };
            totalEmitted += CoupleParticleSplashToWater(batch, waterSample, shallowWaterSolver, foamHistory, outEvents);
        }
        return totalEmitted;
    }
}
