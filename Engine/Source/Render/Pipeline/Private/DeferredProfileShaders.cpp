#include "DeferredProfileShaders.h"
#include "PakArchive.h"
#include "PlatformPath.h"
#include "Renderer.h"
#include "ResourceManager.h"
#include <algorithm>
#include <atomic>

namespace
{
	std::atomic<Engine::uint32> s_LightingPixelShaderGeneration{ 0 };
}

void Engine::InvalidateLightingPixelShader()
{
	s_LightingPixelShaderGeneration.fetch_add(1, std::memory_order_relaxed);
}

Engine::uint32 Engine::GetLightingPixelShaderGeneration()
{
	return s_LightingPixelShaderGeneration.load(std::memory_order_relaxed);
}

std::vector<Engine::DeferredProfileShader> Engine::GetDeferredProfileShaders(const RenderPipelineProfile& profile)
{
	using Stage = EShaderType;
	std::vector<DeferredProfileShader> shaders = {
		{ L"FullscreenQuadVS", L"fullscreenQuadVS.cso", Stage::Vertex },
		{ L"LightingPS", L"lightingPS.cso", Stage::Fragment },
		{ L"Resources/Shader/tiledLightCullingCS", L"tiledLightCullingCS.cso", Stage::Compute },
		{ L"Resources/Shader/gpuDrivenArgsInitCS", L"gpuDrivenArgsInitCS.cso", Stage::Compute, true },
		{ L"Resources/Shader/gpuDrivenFrustumCullCS", L"gpuDrivenFrustumCullCS.cso", Stage::Compute, true },
		{ L"Resources/Shader/foliageCullCS", L"foliageCullCS.cso", Stage::Compute, true },
		{ L"Resources/Shader/hizBuildCS", L"hizBuildCS.cso", Stage::Compute, true },
		{ L"Resources/Shader/foliageTrailCS", L"foliageTrailCS.cso", Stage::Compute, true },
		{ L"Resources/Shader/worldStampCS", L"worldStampCS.cso", Stage::Compute, true },
		{ L"Resources/Shader/resolveCameraMotionCS", L"resolveCameraMotionCS.cso", Stage::Compute, true },
		{ L"Resources/Shader/generateReactiveMaskCS", L"generateReactiveMaskCS.cso", Stage::Compute, true },
		{ L"Resources/Shader/ScreenSpaceReflectionCS", L"screenSpaceReflectionCS.cso", Stage::Compute, true },
		{ L"Resources/Shader/RaytracedShadowMaskRTCS", L"raytracedShadowMaskRTCS.cso", Stage::Compute, true },
		{ L"Resources/Shader/WaterRaytracedReflectionRTCS", L"waterRaytracedReflectionRTCS.cso", Stage::Compute, true },
		{ L"Resources/Shader/OceanSpectrumCS", L"oceanSpectrumCS.cso", Stage::Compute, true },
		{ L"Resources/Shader/OceanFftCS", L"oceanFftCS.cso", Stage::Compute, true },
		{ L"Resources/Shader/ShallowWater2DCS", L"shallowWater2DCS.cso", Stage::Compute, true },
		{ L"Resources/Shader/waterSplashSimCS", L"waterSplashSimCS.cso", Stage::Compute, true },
		{ L"Resources/Shader/waterSplashVS", L"waterSplashVS.cso", Stage::Vertex, true },
		{ L"Resources/Shader/waterSplashPS", L"waterSplashPS.cso", Stage::Fragment, true },
		{ L"Resources/Shader/restirDiTemporalCS", L"restirDiTemporalCS.cso", Stage::Compute, true },
		{ L"Resources/Shader/restirDiSpatialCS", L"restirDiSpatialCS.cso", Stage::Compute, true },
		{ L"Resources/Shader/restirGiResampleCS", L"restirGiResampleCS.cso", Stage::Compute, true },
		{ L"Resources/Shader/restirCompositeCS", L"restirCompositeCS.cso", Stage::Compute, true },
		{ L"Resources/Shader/vsmClearPageVS", L"vsmClearPageVS.cso", Stage::Vertex, true },
		{ L"Resources/Shader/vsmClearRequestsCS", L"vsmClearRequestsCS.cso", Stage::Compute, true },
		{ L"Resources/Shader/vsmMarkPagesCS", L"vsmMarkPagesCS.cso", Stage::Compute, true },
		{ L"Resources/Shader/vsmResolveShadowCS", L"vsmResolveShadowCS.cso", Stage::Compute, true },
		{ L"Resources/Shader/visibilityBufferArgsInitCS", L"visibilityBufferArgsInitCS.cso", Stage::Compute, true },
		{ L"Resources/Shader/meshletCullCS", L"meshletCullCS.cso", Stage::Compute, true },
		{ L"Resources/Shader/visibilityBufferVS", L"visibilityBufferVS.cso", Stage::Vertex, true },
		{ L"Resources/Shader/visibilityBufferPS", L"visibilityBufferPS.cso", Stage::Fragment, true },
		{ L"Resources/Shader/visibilityBufferResolveCS", L"visibilityBufferResolveCS.cso", Stage::Compute, true },
		{ L"Resources/Shader/GBufferVS", L"gbufferVS.cso", Stage::Vertex },
		{ L"Resources/Shader/GBufferPS", L"gbufferPS.cso", Stage::Fragment },
		{ L"Resources/Shader/ImpostorOctahedralPS", L"impostorOctahedralPS.cso", Stage::Fragment },
		{ L"Resources/Shader/GBufferSkinningVS", L"gbufferSkinningVS.cso", Stage::Vertex },
		{ L"Resources/Shader/ShadowDepthVS", L"shadowDepthVS.cso", Stage::Vertex },
		{ L"Resources/Shader/ShadowDepthPS", L"shadowDepthPS.cso", Stage::Fragment },
		{ L"Resources/Shader/ShadowDepthSkinningVS", L"shadowDepthSkinningVS.cso", Stage::Vertex },
		{ L"Resources/Shader/ShadowDepthMaskedVS", L"shadowDepthMaskedVS.cso", Stage::Vertex },
		{ L"Resources/Shader/ShadowDepthMaskedPS", L"shadowDepthMaskedPS.cso", Stage::Fragment },
		{ L"Resources/Shader/ShadowDepthMaskedSkinningVS", L"shadowDepthMaskedSkinningVS.cso", Stage::Vertex },
		{ L"Resources/Shader/ShadowTransmittancePS", L"shadowTransmittancePS.cso", Stage::Fragment },
		{ L"Resources/Shader/GBufferSpriteVS", L"gbufferSpriteVS.cso", Stage::Vertex },
		{ L"Resources/Shader/GBufferSpritePS", L"gbufferSpritePS.cso", Stage::Fragment },
		{ L"Resources/Shader/GBufferSpriteLitPS", L"gbufferSpriteLitPS.cso", Stage::Fragment },
		{ L"Resources/Shader/ForwardSpritePS", L"forwardSpritePS.cso", Stage::Fragment },
		{ L"Resources/Shader/UIVS", L"uiVS.cso", Stage::Vertex },
		{ L"Resources/Shader/UIPS", L"uiPS.cso", Stage::Fragment },
		{ L"ClientPresentPS", L"clientPresentPS.cso", Stage::Fragment }
	};
	if (std::ranges::any_of(profile.Passes, [](const auto& pass) { return pass.Type == "ScenePostProcess"; }))
	{
		shaders.insert(shaders.end(), {
			{ L"PostProcess_ToneMappingPS", L"postprocess_tonemappingPS.cso", Stage::Fragment },
			{ L"PostProcess_FXAAPS", L"postprocess_fxaaPS.cso", Stage::Fragment },
			{ L"PostProcess_ColorAdjustmentsPS", L"colorAdjustmentsPS.cso", Stage::Fragment },
			{ L"PostProcess_VignettePS", L"vignettePS.cso", Stage::Fragment },
			{ L"PostProcess_ChromaticAberrationPS", L"chromaticAberrationPS.cso", Stage::Fragment },
			{ L"PostProcess_FilmGrainPS", L"filmGrainPS.cso", Stage::Fragment },
			{ L"PostProcess_LensDistortionPS", L"lensDistortionPS.cso", Stage::Fragment },
			{ L"PostProcess_SharpenPS", L"sharpenPS.cso", Stage::Fragment },
			{ L"PostProcess_ScreenEffectPS", L"screenEffectPS.cso", Stage::Fragment, true },
			{ L"PostProcess_BloomPrefilterPS", L"bloomPrefilterPS.cso", Stage::Fragment },
			{ L"PostProcess_BloomDownsamplePS", L"bloomDownsamplePS.cso", Stage::Fragment },
			{ L"PostProcess_BloomUpsamplePS", L"bloomUpsamplePS.cso", Stage::Fragment },
			{ L"PostProcess_BloomCompositePS", L"bloomCompositePS.cso", Stage::Fragment },
			{ L"PostProcess_AtmospherePS", L"postProcessAtmospherePS.cso", Stage::Fragment, true },
			{ L"PostProcess_UnderwaterGodRaysCS", L"underwaterGodRaysCS.cso", Stage::Compute, true },
			// 3D GPU 유체 연기 시뮬레이션 Compute 셰이더 (Texture3D UAV는 DirectX12 전용)
			{ L"Resources/Shader/fluidInjectCS", L"fluidInjectCS.cso", Stage::Compute, true },
			{ L"Resources/Shader/fluidAdvectCS", L"fluidAdvectCS.cso", Stage::Compute, true },
			{ L"Resources/Shader/fluidDivergenceCS", L"fluidDivergenceCS.cso", Stage::Compute, true },
			{ L"Resources/Shader/fluidPressureJacobiCS", L"fluidPressureJacobiCS.cso", Stage::Compute, true },
			{ L"Resources/Shader/fluidProjectCS", L"fluidProjectCS.cso", Stage::Compute, true },
			// GPU 입자 유체(PBF) 시뮬레이션 Compute 셰이더 (D3D12 전용)
			{ L"Resources/Shader/pbfPredictCS", L"pbfPredictCS.cso", Stage::Compute, true },
			{ L"Resources/Shader/pbfHashClearCS", L"pbfHashClearCS.cso", Stage::Compute, true },
			{ L"Resources/Shader/pbfHashBuildCS", L"pbfHashBuildCS.cso", Stage::Compute, true },
			{ L"Resources/Shader/pbfDensityLambdaCS", L"pbfDensityLambdaCS.cso", Stage::Compute, true },
			{ L"Resources/Shader/pbfSolveDeltaPosCS", L"pbfSolveDeltaPosCS.cso", Stage::Compute, true },
			{ L"Resources/Shader/pbfFinalizeVelocityCS", L"pbfFinalizeVelocityCS.cso", Stage::Compute, true },
			{ L"Resources/Shader/pbfWaterImpactCS", L"pbfWaterImpactCS.cso", Stage::Compute, true },
			{ L"Resources/Shader/pbfSplatSdfCS", L"pbfSplatSdfCS.cso", Stage::Compute, true },
			{ L"Resources/Shader/pbfSsfrClearCS", L"pbfSsfrClearCS.cso", Stage::Compute, true },
			{ L"Resources/Shader/pbfSsfrSplatCS", L"pbfSsfrSplatCS.cso", Stage::Compute, true },
			{ L"Resources/Shader/pbfSsfrSmoothCS", L"pbfSsfrSmoothCS.cso", Stage::Compute, true },
			{ L"Resources/Shader/pbfAnisotropyCS", L"pbfAnisotropyCS.cso", Stage::Compute, true },
			{ L"Resources/Shader/flipApicP2GCS", L"flipApicP2GCS.cso", Stage::Compute, true },
			{ L"Resources/Shader/flipApicPressureCS", L"flipApicPressureCS.cso", Stage::Compute, true },
			{ L"Resources/Shader/flipApicG2PCS", L"flipApicG2PCS.cso", Stage::Compute, true },
			{ L"Resources/Shader/heroFluidSdf128CS", L"heroFluidSdf128CS.cso", Stage::Compute, true },
			{ L"Resources/Shader/LiquidSurfaceCompositePS", L"liquidSurfaceCompositePS.cso", Stage::Fragment, true },
			// 자동 노출은 Compute UAV를 쓰므로 DirectX12에서만 동작한다.
			{ L"PostProcess_AutoExposureHistogramCS", L"autoExposureHistogramCS.cso", Stage::Compute, true },
			{ L"PostProcess_AutoExposureAdaptCS", L"autoExposureAdaptCS.cso", Stage::Compute, true },
			{ L"PostProcess_AutoExposurePS", L"autoExposurePS.cso", Stage::Fragment, true },
			{ L"PostProcess_DofPrefilterPS", L"dofPrefilterPS.cso", Stage::Fragment },
			{ L"PostProcess_DofNearTilePS", L"dofNearTilePS.cso", Stage::Fragment },
			{ L"PostProcess_DofNearDilatePS", L"dofNearDilatePS.cso", Stage::Fragment },
			{ L"PostProcess_DofBlurPS", L"dofBlurPS.cso", Stage::Fragment },
			{ L"PostProcess_DofCompositePS", L"dofCompositePS.cso", Stage::Fragment }
		});
	}
	return shaders;
}

Engine::ResourceHandle<Engine::Shader> Engine::GetLightingPixelShader()
{
	auto& resources = ResourceManager::Get();
	// 키는 셰이더 핫 리로드가 프로젝트 셰이더에 쓰는 가상 경로와 같다. 에디터는 시작할 때 Project://Shader/hlsl을 컴파일해 둔다.
	const std::wstring projectKey = L"Project://Shader/hlsl/projectLightingPS.hlsl";
	auto project = resources.GetResourceHandle<Shader>(projectKey);
	if (!project.Get())
	{
		const ERHIType rhiType = Renderer::IsCreated() ? Renderer::Get().GetRHIType() : DefaultHostRHIType();
		const std::filesystem::path binRoot = L"Project://Shader/bin";
		ShaderDesc desc{};
		desc.Key = projectKey;
		desc.shaderType = EShaderType::Fragment;
		desc.dxilPath = PlatformPath::ResolveUri((binRoot / L"dxil" / L"projectLightingPS.cso").wstring()).wstring();
		desc.spirvPath = PlatformPath::ResolveUri((binRoot / L"spirv" / L"projectLightingPS.spv").wstring()).wstring();
		desc.wgslPath = PlatformPath::ResolveUri((binRoot / L"wgsl" / L"projectLightingPS.wgsl").wstring()).wstring();
		desc.Path = SelectShaderBinaryPath(rhiType, desc.dxilPath, desc.spirvPath, desc.wgslPath);
		if (!desc.Path.empty() && PakMountManager::Get().ExistsOrOnDisk(desc.Path))
			project = resources.LoadResource<Shader>(&desc);
	}
	if (project.Get() && project->GetRHIShader())
		return project;
	return resources.GetResourceHandle<Shader>(L"LightingPS");
}
