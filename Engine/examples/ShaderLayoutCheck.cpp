#include "CameraBuffer.h"
#include "FluidSimulationManager.h"
#include "MaterialInterface.h"
#include "ParticleFluidSimulationManager.h"
#include "PlatformPath.h"
#include "RenderCommands.h"
#include "ShaderCompiler.h"
#include "ShaderReflection.h"
#include "SkyAtmosphereComponent.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <set>
#include <string>
#include <tuple>
#include <vector>

using namespace Engine;

namespace
{
    int g_Failures = 0;

    void Fail(const std::string& message)
    {
        std::fprintf(stderr, "ShaderLayoutCheck failed: %s\n", message.c_str());
        ++g_Failures;
    }

    void Expect(bool condition, const std::string& message)
    {
        if (!condition)
            Fail(message);
    }

    std::filesystem::path FindEngineShaderRoot()
    {
        std::error_code ec;
        const std::filesystem::path uriRoot = PlatformPath::ResolveUri(L"Engine://Shader");
        if (!uriRoot.empty() && std::filesystem::is_directory(uriRoot / "hlsl", ec))
            return uriRoot;

        std::filesystem::path cur = std::filesystem::current_path(ec);
        for (int depth = 0; depth < 6 && !cur.empty(); ++depth)
        {
            const std::filesystem::path cand = cur / "Engine" / "Resources" / "Shader";
            if (std::filesystem::is_directory(cand / "hlsl", ec))
                return cand;
            cur = cur.parent_path();
        }
        return {};
    }

    int SlotClassOf(const ShaderResourceBindingInfo& res)
    {
        switch (res.Kind)
        {
        case EShaderResourceKind::UniformBuffer: return 0;
        case EShaderResourceKind::SeparateImage:
        case EShaderResourceKind::SampledImage: return 1;
        case EShaderResourceKind::SeparateSampler: return 2;
        case EShaderResourceKind::StorageImage: return 3;
        case EShaderResourceKind::StorageBuffer: return res.bWritable ? 4 : 5;
        default: return 6;
        }
    }

    const ShaderResourceBindingInfo* FindResource(
        const ShaderReflectionInfo& info,
        EShaderResourceKind kind,
        std::uint32_t set,
        std::uint32_t binding)
    {
        for (const auto& res : info.Resources)
        {
            if (res.Kind == kind && res.Set == set && res.Binding == binding)
                return &res;
        }
        return nullptr;
    }

    const ShaderUniformMemberInfo* FindMember(
        const ShaderResourceBindingInfo& ubo,
        const std::string& expectedName)
    {
        for (const auto& m : ubo.Members)
        {
            if (m.Name == expectedName || m.Name == (expectedName + "_0"))
                return &m;
        }
        return nullptr;
    }

    struct ExpectedMemberOffset
    {
        const char* Name;
        std::uint32_t Offset;
    };

    void CheckUboContract(
        const std::filesystem::path& spirvDir,
        const char* shaderStem,
        std::uint32_t set,
        std::uint32_t binding,
        std::uint32_t expectedSize,
        bool exactSize,
        const std::vector<ExpectedMemberOffset>& members)
    {
        const std::filesystem::path spvPath = spirvDir / (std::string(shaderStem) + ".spv");
        const ShaderReflectionInfo info = ReflectShaderFile(spvPath.wstring());
        const auto* ubo = FindResource(info, EShaderResourceKind::UniformBuffer, set, binding);
        if (!ubo)
        {
            Fail(std::string(shaderStem) + ": missing UniformBuffer at (set=" +
                std::to_string(set) + ", binding=" + std::to_string(binding) + ")");
            return;
        }

        const bool sizeOk = exactSize ? (ubo->StructSize == expectedSize) : (ubo->StructSize >= expectedSize);
        if (!sizeOk)
        {
            Fail(std::string(shaderStem) + " UBO(set=" + std::to_string(set) + ",b=" + std::to_string(binding) +
                "): StructSize=" + std::to_string(ubo->StructSize) +
                (exactSize ? " != expected " : " < expected ") + std::to_string(expectedSize));
        }

        for (const auto& exp : members)
        {
            const auto* member = FindMember(*ubo, exp.Name);
            if (!member)
            {
                Fail(std::string(shaderStem) + " UBO(set=" + std::to_string(set) + ",b=" + std::to_string(binding) +
                    "): missing member '" + exp.Name + "'");
                continue;
            }
            if (member->Offset != exp.Offset)
            {
                Fail(std::string(shaderStem) + " UBO member '" + exp.Name +
                    "': offset=" + std::to_string(member->Offset) + " != expected " + std::to_string(exp.Offset));
            }
        }
    }

    void CheckAllCompiledShaders(const std::filesystem::path& shaderRoot)
    {
        const std::filesystem::path hlslDir = shaderRoot / "hlsl";
        const std::filesystem::path dxilDir = shaderRoot / "bin" / "dxil";
        const std::filesystem::path spirvDir = shaderRoot / "bin" / "spirv";

        std::error_code ec;
        std::size_t checkedCount = 0;

        for (const auto& entry : std::filesystem::directory_iterator(hlslDir, ec))
        {
            if (!entry.is_regular_file(ec))
                continue;
            const std::string ext = entry.path().extension().string();
            if (ext != ".hlsl" && ext != ".slang")
                continue;

            const std::string stem = entry.path().stem().string();
            const EShaderType expectedStage = ShaderCompiler::DeduceShaderTypeFromPath(entry.path());
            if (expectedStage == EShaderType::Unknown)
                continue;

            ++checkedCount;
            const std::filesystem::path csoPath = dxilDir / (stem + ".cso");
            const std::filesystem::path spvPath = spirvDir / (stem + ".spv");

            Expect(std::filesystem::is_regular_file(csoPath, ec) && std::filesystem::file_size(csoPath, ec) > 0,
                stem + ": missing or empty DXIL binary " + csoPath.string());
            if (!std::filesystem::is_regular_file(spvPath, ec) || std::filesystem::file_size(spvPath, ec) == 0)
            {
                Fail(stem + ": missing or empty SPIR-V binary " + spvPath.string());
                continue;
            }

            const ShaderReflectionInfo info = ReflectShaderFile(spvPath.wstring());
            Expect(info.DefaultShaderType == expectedStage,
                stem + ": reflected shader stage mismatch");
            Expect(info.DefaultEntryPoint == "main",
                stem + ": unexpected entry point '" + info.DefaultEntryPoint + "'");

            std::set<std::tuple<std::uint32_t, int, std::uint32_t>> seenSlots;
            for (const auto& res : info.Resources)
            {
                Expect(res.Set <= 5u,
                    stem + ": resource '" + res.Name + "' uses unsupported set=" + std::to_string(res.Set));
                const auto slotKey = std::make_tuple(res.Set, SlotClassOf(res), res.Binding);
                if (!seenSlots.insert(slotKey).second)
                {
                    Fail(stem + ": duplicate binding at (set=" + std::to_string(res.Set) +
                        ", binding=" + std::to_string(res.Binding) + ") for '" + res.Name + "'");
                }
            }
        }

        Expect(checkedCount >= 140u, "expected at least 140 engine shaders, checked=" + std::to_string(checkedCount));
    }

    void CheckBindingAnchors(const std::filesystem::path& spirvDir)
    {
        {
            const auto info = ReflectShaderFile((spirvDir / "gbufferVS.spv").wstring());
            Expect(FindResource(info, EShaderResourceKind::UniformBuffer, 0u, 0u) != nullptr,
                "gbufferVS: missing CommonData at (0, b0)");
            Expect(FindResource(info, EShaderResourceKind::StorageBuffer, 2u, 0u) != nullptr,
                "gbufferVS: missing g_Instances at (2, t0)");
        }
        {
            const auto info = ReflectShaderFile((spirvDir / "gbufferPS.spv").wstring());
            Expect(FindResource(info, EShaderResourceKind::UniformBuffer, 3u, 0u) != nullptr,
                "gbufferPS: missing MaterialConstants at (3, b0)");
            Expect(FindResource(info, EShaderResourceKind::SeparateImage, 1u, 0u) != nullptr,
                "gbufferPS: missing diffuseMap at (1, t0)");
            Expect(FindResource(info, EShaderResourceKind::SeparateImage, 1u, 1u) != nullptr,
                "gbufferPS: missing normalMap at (1, t1)");
            Expect(FindResource(info, EShaderResourceKind::SeparateImage, 1u, 2u) != nullptr,
                "gbufferPS: missing pbrMap at (1, t2)");
        }
        {
            const auto info = ReflectShaderFile((spirvDir / "pbfHashBuildCS.spv").wstring());
            Expect(FindResource(info, EShaderResourceKind::UniformBuffer, 3u, 0u) != nullptr,
                "pbfHashBuildCS: missing PbfSimParams at (3, b0)");
            Expect(FindResource(info, EShaderResourceKind::StorageBuffer, 3u, 0u) != nullptr,
                "pbfHashBuildCS: missing gParticles at (3, u0)");
            Expect(FindResource(info, EShaderResourceKind::StorageBuffer, 3u, 1u) != nullptr,
                "pbfHashBuildCS: missing gHashGrid at (3, u1)");
        }
        {
            const auto info = ReflectShaderFile((spirvDir / "raytracedShadowMaskRTCS.spv").wstring());
            Expect(FindResource(info, EShaderResourceKind::UniformBuffer, 0u, 0u) != nullptr,
                "raytracedShadowMaskRTCS: missing CommonData at (0, b0)");
            Expect(FindResource(info, EShaderResourceKind::UniformBuffer, 3u, 1u) != nullptr,
                "raytracedShadowMaskRTCS: missing RaytracedShadowParams at (3, b1)");
            Expect(FindResource(info, EShaderResourceKind::StorageImage, 3u, 2u) != nullptr,
                "raytracedShadowMaskRTCS: missing output mask UAV at (3, u2)");
        }
        {
            const auto info = ReflectShaderFile((spirvDir / "waterRaytracedReflectionRTCS.spv").wstring());
            Expect(FindResource(info, EShaderResourceKind::UniformBuffer, 0u, 0u) != nullptr,
                "waterRaytracedReflectionRTCS: missing CommonData at (0, b0)");
            Expect(FindResource(info, EShaderResourceKind::UniformBuffer, 3u, 1u) != nullptr,
                "waterRaytracedReflectionRTCS: missing RaytracedReflectionParams at (3, b1)");
            Expect(FindResource(info, EShaderResourceKind::StorageImage, 3u, 2u) != nullptr,
                "waterRaytracedReflectionRTCS: missing output reflection UAV at (3, u2)");
        }
        {
            const auto info = ReflectShaderFile((spirvDir / "visibilityBufferVS.spv").wstring());
            Expect(FindResource(info, EShaderResourceKind::UniformBuffer, 0u, 0u) != nullptr,
                "visibilityBufferVS: missing CommonData at (0, b0)");
            Expect(FindResource(info, EShaderResourceKind::UniformBuffer, 3u, 0u) != nullptr,
                "visibilityBufferVS: missing VisSceneBufferLayout at (3, b0)");
            Expect(FindResource(info, EShaderResourceKind::StorageBuffer, 2u, 0u) != nullptr,
                "visibilityBufferVS: missing gVisibleMeshlets at (2, t0)");
        }
    }
}

int main()
{
    const std::filesystem::path shaderRoot = FindEngineShaderRoot();
    if (shaderRoot.empty())
    {
        Fail("Could not locate Engine/Resources/Shader directory");
        return 1;
    }

    const std::filesystem::path spirvDir = shaderRoot / "bin" / "spirv";

    // 1. 전수 Slang 산출물 존재 + 리플렉션 스테이지/엔트리/바인딩 충돌 검사
    CheckAllCompiledShaders(shaderRoot);

    // 2. 핵심 C++ 상수 버퍼 구조체 sizeof/offsetof <-> Slang SPIR-V 리플렉션 대조
    CheckUboContract(spirvDir, "lightingPS", 0u, 0u, static_cast<std::uint32_t>(sizeof(CameraBuffer)), true, {
        { "View", static_cast<std::uint32_t>(offsetof(CameraBuffer, viewMatrix)) },
        { "CameraPos", static_cast<std::uint32_t>(offsetof(CameraBuffer, cameraPosition)) },
        { "Time", static_cast<std::uint32_t>(offsetof(CameraBuffer, time)) },
        { "FoliageWind", static_cast<std::uint32_t>(offsetof(CameraBuffer, foliageWind)) },
        { "SurfaceWetness", static_cast<std::uint32_t>(offsetof(CameraBuffer, surfaceWetness)) },
        { "RainWetnessPatches", static_cast<std::uint32_t>(offsetof(CameraBuffer, rainWetnessPatches)) },
        { "GroundWetnessTextureIndex", static_cast<std::uint32_t>(offsetof(CameraBuffer, groundWetnessTextureIndex)) },
        { "WeatherParams", static_cast<std::uint32_t>(offsetof(CameraBuffer, weatherParams)) },
        { "WeatherOcclusionBounds", static_cast<std::uint32_t>(offsetof(CameraBuffer, weatherOcclusionBounds)) },
        { "GlobalMaterialParams", static_cast<std::uint32_t>(offsetof(CameraBuffer, globalMaterialParams)) },
        { "WorldStampBounds", static_cast<std::uint32_t>(offsetof(CameraBuffer, worldStampBounds)) },
    });

    CheckUboContract(spirvDir, "gbufferPS", 3u, 0u, static_cast<std::uint32_t>(sizeof(MaterialConstants)), true, {
        { "materialFlags", static_cast<std::uint32_t>(offsetof(MaterialConstants, materialFlags)) },
        { "roughness", static_cast<std::uint32_t>(offsetof(MaterialConstants, roughness)) },
        { "metallic", static_cast<std::uint32_t>(offsetof(MaterialConstants, metallic)) },
        { "cavity", static_cast<std::uint32_t>(offsetof(MaterialConstants, cavity)) },
        { "baseColor", static_cast<std::uint32_t>(offsetof(MaterialConstants, baseColor)) },
        { "emissiveColor", static_cast<std::uint32_t>(offsetof(MaterialConstants, emissiveColor)) },
        { "ao", static_cast<std::uint32_t>(offsetof(MaterialConstants, ao)) },
        { "shadingParams", static_cast<std::uint32_t>(offsetof(MaterialConstants, shadingParams)) },
        { "specularLevel", static_cast<std::uint32_t>(offsetof(MaterialConstants, specularLevel)) },
    });

    CheckUboContract(spirvDir, "atmosphereSkyPS", 3u, 1u, static_cast<std::uint32_t>(sizeof(SkyAtmosphereData)), true, {
        { "ZenithColor", static_cast<std::uint32_t>(offsetof(SkyAtmosphereData, ZenithColor)) },
        { "MoonColor", static_cast<std::uint32_t>(offsetof(SkyAtmosphereData, MoonColor)) },
        { "UseTransmittanceLut", static_cast<std::uint32_t>(offsetof(SkyAtmosphereData, UseTransmittanceLut)) },
        { "UseSkyViewLut", static_cast<std::uint32_t>(offsetof(SkyAtmosphereData, UseSkyViewLut)) },
        { "CloudTargetDivisor", static_cast<std::uint32_t>(offsetof(SkyAtmosphereData, CloudTargetDivisor)) },
        { "Cloud", static_cast<std::uint32_t>(offsetof(SkyAtmosphereData, Cloud)) },
        { "MoonDirection", static_cast<std::uint32_t>(offsetof(SkyAtmosphereData, MoonDirection)) },
        { "MoonHaloIntensity", static_cast<std::uint32_t>(offsetof(SkyAtmosphereData, MoonHaloIntensity)) },
    });

    CheckUboContract(spirvDir, "fluidInjectCS", 3u, 0u, static_cast<std::uint32_t>(sizeof(FluidSimParams)), true, {
        { "DeltaTime", static_cast<std::uint32_t>(offsetof(FluidSimParams, DeltaTime)) },
        { "BoundsHalfExtents", static_cast<std::uint32_t>(offsetof(FluidSimParams, BoundsHalfExtents)) },
        { "SourceRadius", static_cast<std::uint32_t>(offsetof(FluidSimParams, SourceRadius)) },
        { "Buoyancy", static_cast<std::uint32_t>(offsetof(FluidSimParams, Buoyancy)) },
        { "InvGridSize", static_cast<std::uint32_t>(offsetof(FluidSimParams, InvGridSize)) },
        { "InteractorCount", static_cast<std::uint32_t>(offsetof(FluidSimParams, InteractorCount)) },
        { "Interactors", static_cast<std::uint32_t>(offsetof(FluidSimParams, Interactors)) },
    });

    CheckUboContract(spirvDir, "pbfHashBuildCS", 3u, 0u, static_cast<std::uint32_t>(sizeof(PbfSimParams)), true, {
        { "MaxParticles", static_cast<std::uint32_t>(offsetof(PbfSimParams, MaxParticles)) },
        { "BoundsHalfExtents", static_cast<std::uint32_t>(offsetof(PbfSimParams, BoundsHalfExtents)) },
        { "HashTableSize", static_cast<std::uint32_t>(offsetof(PbfSimParams, HashTableSize)) },
        { "InvKernelRadius", static_cast<std::uint32_t>(offsetof(PbfSimParams, InvKernelRadius)) },
        { "TerrainFloorPlane", static_cast<std::uint32_t>(offsetof(PbfSimParams, TerrainFloorPlane)) },
        { "ObstacleCount", static_cast<std::uint32_t>(offsetof(PbfSimParams, ObstacleCount)) },
        { "Interactors", static_cast<std::uint32_t>(offsetof(PbfSimParams, Interactors)) },
        { "Obstacles", static_cast<std::uint32_t>(offsetof(PbfSimParams, Obstacles)) },
        { "ContactCapacity", static_cast<std::uint32_t>(offsetof(PbfSimParams, ContactCapacity)) },
        { "ContactLocalToWorld", static_cast<std::uint32_t>(offsetof(PbfSimParams, ContactLocalToWorld)) },
        { "ContactNormalToWorld", static_cast<std::uint32_t>(offsetof(PbfSimParams, ContactNormalToWorld)) },
        { "ObstacleOwners", static_cast<std::uint32_t>(offsetof(PbfSimParams, ObstacleOwners)) },
    });

    CheckUboContract(spirvDir, "gpuParticleSpawnCS", 3u, 0u, static_cast<std::uint32_t>(sizeof(GpuParticleSpawnConstants)), false, {
        { "World", static_cast<std::uint32_t>(offsetof(GpuParticleSpawnConstants, world)) },
        { "InvWorld", static_cast<std::uint32_t>(offsetof(GpuParticleSpawnConstants, invWorld)) },
        { "Counts", static_cast<std::uint32_t>(offsetof(GpuParticleSpawnConstants, counts)) },
        { "Control", static_cast<std::uint32_t>(offsetof(GpuParticleSpawnConstants, control)) },
        { "CollisionViewProj", static_cast<std::uint32_t>(offsetof(GpuParticleSpawnConstants, collisionViewProj)) },
        { "CollisionCamera", static_cast<std::uint32_t>(offsetof(GpuParticleSpawnConstants, collisionCamera)) },
        { "Bones", static_cast<std::uint32_t>(sizeof(GpuParticleSpawnConstants)) },
    });

    CheckUboContract(spirvDir, "lightingPS", 3u, 1u, 720u, true, {
        { "Shadow", 0u },
        { "Cloud", 336u },
        { "CloudShadowLight", 464u },
        { "HasIBLMaps", 480u },
        { "RaytracedShadowLights", 512u },
        { "UseRaytracedReflections", 540u },
        { "UseAmbientOcclusion", 544u },
        { "CloudShadowStrength", 552u },
        { "ProbeGI", 560u },
        { "Aerial", 624u },
        { "ReSTIRIndirectTex", 656u },
        { "ReSTIRDIBlendAndDebug", 668u },
        { "VSMShadowMaskTex", 672u },
        { "VSMFlagsAndDebug", 676u },
        { "VisBufOverlayTex", 680u },
        { "VisBufFlagsAndDebug", 684u },
        { "ShoreSdfDomain", 688u },
        { "ShoreSdfTex", 704u },
        { "WetnessFilmStrength", 708u },
        { "WetnessStreakSpeed", 712u },
    });

    CheckUboContract(spirvDir, "meshletCullCS", 3u, 0u, 272u, true, {
        { "ViewProj", 0u },
        { "PrevViewProj", 64u },
        { "FrustumPlanes", 128u },
        { "CameraPosAndBias", 224u },
        { "HiZInfo", 240u },
        { "Control", 256u },
    });

    CheckUboContract(spirvDir, "visibilityBufferResolveCS", 3u, 0u, 160u, true, {
        { "ViewProj", 0u },
        { "InvViewProj", 64u },
        { "ScreenInfo", 128u },
        { "ClearColor", 144u },
    });

    for (const char* visShader : { "meshletCullCS", "visibilityBufferResolveCS" })
    {
        CheckUboContract(spirvDir, visShader, 3u, 1u, 32u, true, {
            { "MeshletsByteOffset", 0u },
            { "MeshletVertsByteOffset", 4u },
            { "MeshletTrisByteOffset", 8u },
            { "VerticesByteOffset", 12u },
            { "GeomBufferBindlessIndex", 16u },
            { "InstancesBufferBindlessIndex", 20u },
            { "DebugViewMode", 24u },
        });
    }

    CheckUboContract(spirvDir, "visibilityBufferVS", 3u, 0u, 32u, true, {
        { "MeshletsByteOffset", 0u },
        { "MeshletVertsByteOffset", 4u },
        { "MeshletTrisByteOffset", 8u },
        { "VerticesByteOffset", 12u },
        { "GeomBufferBindlessIndex", 16u },
        { "InstancesBufferBindlessIndex", 20u },
        { "DebugViewMode", 24u },
    });

    for (const char* vsmShader : { "vsmClearRequestsCS", "vsmMarkPagesCS", "vsmResolveShadowCS" })
    {
        CheckUboContract(spirvDir, vsmShader, 3u, 0u, 176u, true, {
            { "InvViewProj", 0u },
            { "CameraPosAndNear", 64u },
            { "ScreenSizeAndInv", 80u },
            { "PhysicalAtlasParams", 96u },
            { "ClipmapBaseAndPcf", 112u },
            { "DirectionalLightDir", 128u },
            { "Counts", 144u },
            { "AtlasGridAndFrame", 160u },
        });
    }

    for (const char* restirShader : { "restirDiTemporalCS", "restirDiSpatialCS", "restirGiResampleCS" })
    {
        CheckUboContract(spirvDir, restirShader, 3u, 0u, 256u, true, {
            { "InvViewProj", 0u },
            { "PrevViewProj", 64u },
            { "CameraPosAndNear", 128u },
            { "Resolution", 160u },
            { "EnableDI", 200u },
            { "ProbeGridOriginAndBlend", 224u },
        });
    }

    CheckUboContract(spirvDir, "liquidSurfaceCompositePS", 3u, 0u, 512u, true, {
        { "ShadowMatrices", 32u },
        { "ShadowSplitsAndBias", 224u },
        { "ParticleFluidCount", 240u },
        { "LiquidVolumes", 256u },
        { "SsfrLiquidColor", 448u },
        { "LiquidAbsorption", 464u },
        { "SsfrAppearance", 496u },
    });

    CheckUboContract(spirvDir, "waterRaytracedReflectionRTCS", 3u, 1u, 144u, true, {
        { "SkyZenith", 32u },
        { "HasIBLMaps", 48u },
        { "ProbeGridOrigin", 64u },
        { "ProbeIrradianceTexture", 120u },
        { "ProbeDataTexture", 128u },
    });

    CheckUboContract(spirvDir, "waterSurfacePS", 3u, 1u, 1184u, true, {
        { "OceanWaveCount", 176u },
        { "HasWaterRaytracedReflection", 184u },
        { "FoamHistory", 752u },
        { "WakeHeight", 768u },
        { "PointLightCount", 784u },
        { "OceanFftDispTex", 1056u },
        { "ShallowWaterDomain", 1072u },
        { "ShallowWaterSurfaceTex", 1088u },
        { "ShoreSdfDomain", 1104u },
        { "ShoreSdfTex", 1120u },
        { "RiverFlowDomain", 1136u },
        { "RiverFlowTex", 1152u },
        { "RiverFlowStrength", 1156u },
        { "SplashAtlasTex", 1160u },
        { "SplashFlowMapTex", 1164u },
        { "WetnessFilmStrength", 1168u },
        { "WetnessStreakSpeed", 1172u },
        { "WetnessPorosityDarken", 1176u },
    });

    CheckUboContract(spirvDir, "waterWakeCS", 3u, 0u, 1072u, true, {
        { "Origin", 0u },
        { "Kernel", 48u },
        { "ImpactBounds", 1024u },
        { "ShoreSdfBounds", 1040u },
        { "RiverFlowBounds", 1056u },
    });

    CheckUboContract(spirvDir, "waterSplashSimCS", 3u, 0u, 1600u, true, {
        { "WindAndDeltaTime", 0u },
        { "TimeGravityDragReset", 16u },
        { "MaxParticles", 32u },
        { "EmitterCount", 44u },
        { "Emitters", 64u },
    });

    CheckUboContract(spirvDir, "waterSplashPS", 3u, 0u, 96u, true, {
        { "AbsorptionAndBackscatter", 0u },
        { "FogColorAndWaterFlag", 32u },
        { "SunDirAndIntensity", 48u },
        { "FlipbookParams", 80u },
    });

    CheckUboContract(spirvDir, "waterSplashPS", 3u, 1u, 1184u, true, {
        { "ShoreSdfTex", 1120u },
        { "RiverFlowTex", 1152u },
        { "SplashAtlasTex", 1160u },
        { "WetnessFilmStrength", 1168u },
    });

    CheckUboContract(spirvDir, "postProcessAtmospherePS", 3u, 0u, 1232u, true, {
        { "LocalFogCount", 304u },
        { "UnderwaterEnabled", 308u },
        { "WaterMinimumAndImmersion", 704u },
        { "FluidVolumeCount", 816u },
        { "FluidVolumes", 832u },
        { "UnderwaterFeatureFlags", 1216u },
        { "UnderwaterGodRaysIntensity", 1220u },
        { "UnderwaterGodRaysMaxRange", 1224u },
    });

    CheckUboContract(spirvDir, "underwaterGodRaysCS", 3u, 0u, 416u, true, {
        { "PrevViewProjection", 0u },
        { "ShadowMatrices", 64u },
        { "ShadowSplitsAndBias", 256u },
        { "SunDirectionAndIntensity", 272u },
        { "WaterAbsorptionAndRestY", 304u },
        { "IntensityAndFlags", 368u },
        { "FullWidth", 384u },
        { "HistoryValid", 400u },
    });

    CheckUboContract(spirvDir, "pbfSsfrSplatCS", 3u, 1u, 240u, true, {
        { "SsfrLocalToWorld", 0u },
        { "SsfrScreenWidth", 192u },
        { "SsfrAnisotropyBufferIndex", 224u },
        { "SsfrAnisotropyStrength", 228u },
    });

    CheckUboContract(spirvDir, "pbfAnisotropyCS", 3u, 1u, 32u, true, {
        { "AnisoHashGridBindlessIndex", 0u },
        { "AnisoSmoothingLambda", 4u },
        { "AnisoMaxScale", 16u },
        { "AnisoMinNeighbors", 20u },
    });

    for (const char* flipShader : { "flipApicP2GCS", "flipApicPressureCS", "flipApicG2PCS" })
    {
        CheckUboContract(spirvDir, flipShader, 3u, 0u, 128u, true, {
            { "BoundsHalfExtents", 0u },
            { "GridDimX", 32u },
            { "PassMode", 64u },
            { "CellSize", 96u },
            { "TerrainFloorPlane", 112u },
        });
    }

    CheckUboContract(spirvDir, "heroFluidSdf128CS", 3u, 0u, static_cast<std::uint32_t>(sizeof(PbfSimParams)), true, {
        { "MaxParticles", static_cast<std::uint32_t>(offsetof(PbfSimParams, MaxParticles)) },
        { "ObstacleCount", static_cast<std::uint32_t>(offsetof(PbfSimParams, ObstacleCount)) },
        { "Obstacles", static_cast<std::uint32_t>(offsetof(PbfSimParams, Obstacles)) },
    });

    CheckUboContract(spirvDir, "oceanSpectrumCS", 3u, 0u, 32u, true, {
        { "GridResolution", 0u },
        { "PatchSizeMeters", 4u },
        { "Choppiness", 16u },
        { "DepthMeters", 24u },
    });

    CheckUboContract(spirvDir, "oceanFftCS", 3u, 0u, 32u, true, {
        { "GridResolution", 0u },
        { "StageIndex", 4u },
        { "PassMode", 8u },
        { "InvGridArea", 24u },
    });

    CheckUboContract(spirvDir, "shallowWater2DCS", 3u, 0u, 320u, true, {
        { "GridWidth", 0u },
        { "CellSizeX", 16u },
        { "WorldOriginXZ", 32u },
        { "ImpulseCount", 48u },
        { "Impulses", 64u },
    });

    // 3. 핵심 패스 리소스 바인딩 앵커 검사
    CheckBindingAnchors(spirvDir);

    if (g_Failures > 0)
    {
        std::fprintf(stderr, "ShaderLayoutCheck finished with %d failure(s).\n", g_Failures);
        return 1;
    }

    std::printf("ShaderLayoutCheck passed.\n");
    return 0;
}
