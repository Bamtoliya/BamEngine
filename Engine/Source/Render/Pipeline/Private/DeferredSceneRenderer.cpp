#include "DeferredSceneRenderer.h"
#include "DeferredSceneInputs.h"
#include "AtmosphereTransmittance.h"
#include "CloudResources.h"
#include "ComponentEnable.h"

#include "DeferredProfileShaders.h"
#include "PipelineManager.h"
#include "FlagComponent.h"
#include "WorldTransformComponent.h"
#include "RaytracingSceneManager.h"
#include "RenderTarget.h"
#include "RHI.h"
#include "Shader.h"
#include "MaterialInterface.h"
#include "PlatformPath.h"
#include "RHIBuffer.h"
#include "RHIPipeline.h"
#include "RHITexture.h"
#include "RenderPassManager.h"
#include "RenderTargetManager.h"
#include "Renderer.h"
#include "ResourceManager.h"
#include "Scene.h"
#include "SceneEnvironment.h"
#include "SceneRainRenderer.h"
#include "SceneManager.h"
#include "SkyAtmosphereComponent.h"
#include "TemporalAA.h"
#include "TemporalUpscaling.h"
#include "UpscalerFactory.h"
#include "VolumetricCloudComponent.h"
#include "WindComponent.h"
#include <algorithm>
#include <cmath>
#include <glm/gtc/constants.hpp>
#include <span>

namespace
{
	constexpr uint32 SkyTransmittanceSlot = MAX_MATERIAL_TEXTURE_SLOTS + 12;
	constexpr uint32 SkyMultipleScatteringSlot = MAX_MATERIAL_TEXTURE_SLOTS + 13;
	constexpr uint32 CloudHistoryColorSlot = MAX_MATERIAL_TEXTURE_SLOTS + 20;
	constexpr uint32 CloudHistoryDistanceSlot = MAX_MATERIAL_TEXTURE_SLOTS + 21;
	constexpr uint32 CloudSunCacheSlot = MAX_MATERIAL_TEXTURE_SLOTS + 23;
	// Match cloudSunCache.hlsli.
	constexpr uint32 CloudSunCacheWidth = 256u;
	constexpr uint32 CloudSunCacheHeight = 64u;
	constexpr uint32 CloudSunCacheSlices = 96u;
	constexpr uint32 SkyViewWidth = 192;
	constexpr uint32 SkyViewHeight = 64;
	// Match the atlas and per-ray dispatch dimensions in aerialPerspective.hlsli.
	constexpr uint32 AerialWidth = 64;
	constexpr uint32 AerialHeight = 33;
	constexpr uint32 AerialSlices = 32;

	struct CloudSunCacheData
	{
		vec4 CenterAndEnabled{ 0.0f };
		vec4 RightAndWidth{ 0.0f };
		vec4 UpAndHeight{ 0.0f };
		vec4 DepthAndLength{ 0.0f };
	};
	static_assert(sizeof(CloudSunCacheData) == 64);

	CloudSunCacheData MakeCloudSunCacheData(const vec3& cameraPosition, const Engine::SkyAtmosphereData& sky)
	{
		constexpr f32 radius = 6360000.0f; // Match PLANET_RADIUS in atmosphereSkyRadiance.hlsli.
		constexpr f32 extent = 30000.0f; // Match CLOUD_DISTANCE_FADE_END in cloud.hlsli.
		const vec2 horizontal = glm::abs(vec2(cameraPosition.x, cameraPosition.z));
		const vec2 farthest = horizontal + extent;
		const vec2 closest = glm::max(horizontal - extent, vec2(0.0f));
		const f32 innerRadius = radius + sky.Cloud.LayerBottomAltitude;
		const f32 outerRadius = innerRadius + sky.Cloud.LayerHeight;
		const f32 lowerSquare = innerRadius * innerRadius - glm::dot(farthest, farthest);
		const f32 upperSquare = outerRadius * outerRadius - glm::dot(closest, closest);
		if (!(innerRadius > 0.0f && lowerSquare > 0.0f && upperSquare > lowerSquare) || !std::isfinite(upperSquare))
			return {};
		const f32 low = std::sqrt(lowerSquare) - radius;
		const f32 high = std::sqrt(upperSquare) - radius;
		const vec3 center(cameraPosition.x, (low + high) * 0.5f, cameraPosition.z);
		const vec3 halfExtent(extent, (high - low) * 0.5f, extent);
		const f32 sunLength = glm::length(sky.SunDirection);
		const vec3 sun = sunLength > 0.001f && std::isfinite(sunLength) ? sky.SunDirection / sunLength
			: glm::normalize(vec3(0.4f, 0.7f, -0.5f));
		const vec3 axis = std::abs(sun.y) < 0.95f ? vec3(0.0f, 1.0f, 0.0f) : vec3(1.0f, 0.0f, 0.0f);
		const vec3 right = glm::normalize(glm::cross(axis, sun));
		const vec3 up = glm::cross(sun, right);
		const vec3 depth = -sun;
		const auto span = [&](const vec3& direction, uint32 intervals)
		{
			// Leave two cells at each boundary for the fallback transition and center snapping.
			return 2.0f * glm::dot(glm::abs(direction), halfExtent) * (static_cast<f32>(intervals) / (intervals - 4u));
		};
		const f32 width = span(right, CloudSunCacheWidth);
		const f32 height = span(up, CloudSunCacheHeight);
		const f32 length = span(depth, CloudSunCacheSlices - 1u);
		const auto snap = [&](const vec3& direction, f32 size, uint32 intervals)
		{
			const f32 step = size / intervals;
			return std::round(glm::dot(center, direction) / step) * step;
		};
		const vec3 snappedCenter = right * snap(right, width, CloudSunCacheWidth) + up * snap(up, height, CloudSunCacheHeight) +
			depth * snap(depth, length, CloudSunCacheSlices - 1u);
		return { vec4(snappedCenter, 1.0f), vec4(right, width), vec4(up, height), vec4(depth, length) };
	}

	struct CloudTraceParams
	{
		mat4 PrevViewProjection{ 1.0f };
		vec3 PrevCameraPosition{ 0.0f };
		uint32 HistoryValid = 0;
		vec3 WindDelta{ 0.0f };
		f32 Padding = 0.0f;
		vec2 InverseViewportSize{ 0.0f };
		f32 TraceDivisor = 1.0f;
		uint32 WriteHistory = 0;
		CloudSunCacheData SunCache;
	};
	static_assert(sizeof(CloudTraceParams) == 176 && offsetof(CloudTraceParams, HistoryValid) == 76 &&
		offsetof(CloudTraceParams, WindDelta) == 80 && offsetof(CloudTraceParams, InverseViewportSize) == 96 &&
		offsetof(CloudTraceParams, WriteHistory) == 108 && offsetof(CloudTraceParams, SunCache) == 112);

	Engine::FoliageWindData CollectFoliageWind(Engine::Scene* scene, const Engine::WindComponent* wind)
	{
		Engine::FoliageWindData data{};
		if (!scene || !wind) return data;

		const auto& world = scene->GetRegistry();

		const auto bounded = [](f32 value, f32 maximum) { return std::isfinite(value) ? std::clamp(value, 0.0f, maximum) : 0.0f; };
		data.directionSpeedStrength = Engine::ReadSceneWindMotion(wind);
		data.gustTurbulenceCount = vec4(bounded(wind->GustFrequency, 8.0f), bounded(wind->GustStrength, 2.0f),
			bounded(wind->Turbulence, 1.0f), 0.0f);

		uint32 count = 0u;
		for (auto [entity, interactor, transform] : world.view<const Engine::FoliageInteractorComponent, const Engine::WorldTransformComponent>().each())
		{
			if (!Engine::IsComponentEnabled(world, entity, interactor)) continue;
			const vec3 center(transform.worldMatrix[3]);
			const f32 radius = bounded(interactor.Radius, 20.0f);
			if (radius <= 0.0f || !std::isfinite(center.x) || !std::isfinite(center.y) || !std::isfinite(center.z)) continue;

			data.interactors[count++] = vec4(center, radius);
			if (count == Engine::FoliageWindData::MaxInteractors) break;
		}
		data.gustTurbulenceCount.w = static_cast<f32>(count);
		return data;
	}

}

Engine::DeferredSceneRenderer::~DeferredSceneRenderer()
{
	Free();
}

void Engine::DeferredSceneRenderer::Free()
{
	if (m_ExternalUpscaler)
	{
		m_ExternalUpscaler->Shutdown();
		m_ExternalUpscaler.reset();
	}
	m_ExternalUpscalerWidth = m_ExternalUpscalerHeight = 0;
	if (!m_FSROutputRTName.empty() && Engine::RenderTargetManager::IsCreated())
		Engine::RenderTargetManager::Get().RemoveRenderTarget(m_FSROutputRTName);
	m_FSROutputRTName.clear();
	m_FSRActive = false;
	for (auto* lut : { &m_SkyViewLut, &m_AerialPerspectiveLut })
	{
		Safe_Release(lut->Texture);
		*lut = {};
	}
	for (auto*& buffer : m_LocalLightBuffer)
		Safe_Release(buffer);
	m_LightingPipeline = nullptr;
	for (RenderPassID* pass : { &m_SssBlurPassID, &m_SssCompositePassID, &m_TemporalPassID, &m_TranslucentMotionPassID, &m_MotionPassID, &m_DecalPassID, &m_ForwardDecalPassID, &m_TranslucentDepthPassID, &m_OitAccumPassID, &m_OitCompositePassID, &m_ShadowTransmittancePassID, &m_DistortionWritePassID, &m_DistortionCompositePassID })
	{
		if (*pass != INVALID_PASS_ID && Engine::RenderPassManager::IsCreated())
			Engine::RenderPassManager::Get().RemoveRenderPass(*pass);
		*pass = INVALID_PASS_ID;
	}
	const auto removeTarget = [](std::wstring& name)
		{
			if (!name.empty() && Engine::RenderTargetManager::IsCreated())
				Engine::RenderTargetManager::Get().RemoveRenderTarget(name);
			name.clear();
		};
	removeTarget(m_RaytracedShadowMaskName);
	removeTarget(m_CloudTraceTargetName);
	removeTarget(m_CloudSunCacheTargetName);
	for (auto& name : m_CloudTemporal.ColorTargets)
		removeTarget(name);
	for (auto& name : m_CloudTemporal.DistanceTargets)
		removeTarget(name);
	m_CloudTemporal.History.Reset();
	for (auto& name : m_ShadowTargetNames)
		removeTarget(name);
	m_ShadowHistory.Reset();
	removeTarget(m_DecalNormalCopyName);
	m_Decals.clear();
	removeTarget(m_DistortionOffsetTargetName);
	removeTarget(m_SssTempTargetName);
	m_SubsurfaceActive = false;
	m_AmbientSource = EAmbientSource::Unknown;
	removeTarget(m_TranslucentDepthTargetName);
	m_TranslucentDepthActive = false;
	removeTarget(m_OitTargetName);
	m_OitActive = false;
	removeTarget(m_TranslucentShadowTargetName);
	m_TranslucentShadowActive = false;
	for (auto& name : m_ReflectionTargetNames)
		removeTarget(name);
	m_ReflectionHistory.Reset();
	for (auto& name : m_TemporalTargetNames)
		removeTarget(name);
	m_TemporalHistory.Reset();
	m_MotionHistory.Reset();
	m_TemporalAAActive = false;
	m_FSRActive = false;
	m_TemporalJitterNDC = vec2(0.0f);
	for (auto& name : m_AmbientOcclusionTargetNames)
		removeTarget(name);
	m_AmbientOcclusionHistory.Reset();
	m_AmbientOcclusionActive = EAmbientOcclusionMode::Off;
	m_AmbientOcclusionHistoryPath = EAmbientOcclusionMode::Off;
	m_AmbientOcclusionPrevJitterNDC = vec2(0.0f);
	for (auto& name : m_ProbeGITargetNames)
		removeTarget(name);
	m_ProbeGISchedule.Reset();
	m_ProbeGIActive = false;
}

bool Engine::DeferredSceneRenderer::Initialize()
{
	m_LightingPipeline = nullptr;
	m_SkyIblCaptureShaderMissing = false;
	m_SkyViewShaderMissing = false;
	m_CloudTraceShaderMissing = false;
	m_CloudSunCacheShaderMissing = false;
	m_AerialPerspectiveShaderMissing = false;
	m_TransmittanceLutUnavailable = false;
	m_MultipleScatteringLutUnavailable = false;
	m_SkyIblFilterShaderMissing = false;
	return CreateLightingPipeline();
}

void Engine::DeferredSceneRenderer::Submit(const CameraBuffer& cameraBuffer, Scene* targetScene,
	const DeferredScenePassBindings& passes)
{
	using namespace Engine::DeferredSceneInputs;
	auto& rpm = Engine::RenderPassManager::Get();
	auto& renderer = Engine::Renderer::Get();

	Engine::Scene* sceneToQuery = targetScene;
	if (!sceneToQuery && Engine::SceneManager::IsCreated())
		sceneToQuery = Engine::SceneManager::Get().GetCurrentScene();
	const SceneEnvironment environment = sceneToQuery ? ResolveSceneEnvironment(sceneToQuery->GetRegistry()) : SceneEnvironment{};
	CameraBuffer viewCamera = cameraBuffer;
	viewCamera.foliageWind = passes.AcceptSceneMeshes ? CollectFoliageWind(sceneToQuery, environment.Wind) : FoliageWindData{};
	viewCamera.surfaceWetness = passes.AcceptSceneMeshes ? environment.SurfaceWetness : 0.0f;
	viewCamera.rainWetnessCount = 0;
	viewCamera.groundWetness.CenterAndWidth.w = 0.0f;
	if (passes.AcceptSceneMeshes && environment.Weather.UseImpactWetness && sceneToQuery)
	{
		if (const auto* grid = sceneToQuery->GetRegistry().ctx().find<GroundWetnessGrid>())
			viewCamera.groundWetness = *grid;
		if (const auto* wetness = ReadRainImpactWetness(sceneToQuery->GetRegistry()))
		{
			viewCamera.rainWetnessCount = wetness->Count;
			viewCamera.rainWetnessPatches = wetness->Patches;
		}
	}
	Engine::SkyAtmosphereData skyData = BuildSkyAtmosphereData(environment, viewCamera.foliageWind);
	RHITexture* transmittanceLut = nullptr;
	RHITexture* multipleScatteringLut = nullptr;
	if (environment.Sky && environment.Sky->EnableTransmittanceLut && !m_TransmittanceLutUnavailable &&
		renderer.GetRHIType() == ERHIType::DirectX12)
	{
		if (auto* rhi = renderer.GetRHI())
		{
			transmittanceLut = GetAtmosphereTransmittanceLut(*rhi);
			if (!transmittanceLut)
			{
				m_TransmittanceLutUnavailable = true;
				ENGINE_LOG_WARN("Atmosphere transmittance LUT unavailable; using the reference integration.");
			}
			else if (environment.Sky->EnableMultipleScatteringLut && !m_MultipleScatteringLutUnavailable)
			{
				multipleScatteringLut = GetAtmosphereMultipleScatteringLut(*rhi);
				if (!multipleScatteringLut)
				{
					m_MultipleScatteringLutUnavailable = true;
					ENGINE_LOG_WARN("Atmosphere multiple scattering LUT unavailable; using single scattering.");
				}
			}
		}
	}
	skyData.UseTransmittanceLut = transmittanceLut ? 1u : 0u;
	skyData.UseMultipleScatteringLut = multipleScatteringLut ? 1u : 0u;
	if (skyData.Cloud.EnableClouds != 0u)
		CloudResources::Prepare();

	// 0. 레이트레이싱 그림자 사용 여부. 켜지면 방향광 캐스케이드에서는 TLAS가 맡는 캐스터를 그리지 않는다.
	// 셰이더를 쓸 수 없으면 캐스터를 빼기 전에 섀도맵으로 되돌린다.
	auto* lightingPass = rpm.GetRenderPassByID(passes.Lighting);
	ShadowLightSet shadowLights;
	RaytracedShadowAssignment raytracedLights;
	if (sceneToQuery && lightingPass && lightingPass->IsEnabled() &&
		Engine::RaytracingSceneManager::IsCreated() && Engine::RaytracingSceneManager::Get().IsSupported())
	{
		shadowLights = CollectViewShadowLights(sceneToQuery, passes.AcceptSceneMeshes);
		raytracedLights = AssignRaytracedShadows(shadowLights, m_RaytracedShadowOverrides);
		if (!raytracedLights.Empty() && !GetRaytracedShadowPipeline())
			raytracedLights = {};
	}
	const bool useRaytracedShadow = !raytracedLights.Empty();
	m_RaytracedShadowActive = useRaytracedShadow;
	// 껐다 켜면 오래된 결과를 이어 쓰지 않는다.
	if (!useRaytracedShadow)
		m_ShadowHistory.Reset();

	// 0-1. 레이트레이싱 반사 사용 여부. 독립 프리뷰는 제외한다.
	const auto* rhi = renderer.GetRHI();
	const bool useRaytracedReflection = sceneToQuery && lightingPass && lightingPass->IsEnabled() && passes.AcceptSceneMeshes &&
		ResolveRaytracedShadow(false, m_RaytracedReflectionOverrides) && rhi && rhi->GetCapabilities().SupportsBindlessResources &&
		Engine::RaytracingSceneManager::IsCreated() && Engine::RaytracingSceneManager::Get().IsSupported() && GetRaytracedReflectionPipeline();
	m_RaytracedReflectionActive = useRaytracedReflection;
	// 껐다 켜면 오래된 결과를 이어 쓰지 않는다.
	if (!useRaytracedReflection)
		m_ReflectionHistory.Reset();

	// 0-2. 프로브 GI 사용 여부. 반사와 같은 광선 조회 조건에 활성 볼륨이 있어야 한다. 독립 프리뷰는 제외한다.
	// 갱신은 조명 명령 안에서 하며, 셰이더가 없거나 기록에 실패하면 그 프레임만 건너뛴다.
	const bool useProbeGI = sceneToQuery && lightingPass && lightingPass->IsEnabled() && passes.AcceptSceneMeshes &&
		ResolveRaytracedShadow(false, m_ProbeGIOverrides) && rhi && rhi->GetCapabilities().SupportsBindlessResources &&
		Engine::RaytracingSceneManager::IsCreated() && Engine::RaytracingSceneManager::Get().IsSupported() &&
		FindProbeGIVolume(sceneToQuery, cameraBuffer.cameraPosition, m_ProbeGIVolume);
	m_ProbeGIActive = useProbeGI;
	// 껐다 켜면 오래된 아틀라스를 이어 쓰지 않는다.
	if (!useProbeGI)
		m_ProbeGISchedule.Reset();

	// 1. ShadowPass & PointShadowPass 카메라 등록
	auto* shadowPass = rpm.GetRenderPassByID(passes.DirectionalShadow);
	if (shadowPass)
	{
		shadowPass->SetSkipsRaytracedShadowCasters(raytracedLights.Contains(shadowLights.CascadeLight));
		shadowPass->SetSkipsRaytracedSpotCasters(raytracedLights.Contains(shadowLights.SpotLight));
	}
	if (shadowPass && shadowPass->IsEnabled())
		renderer.RegisterShadowPassForView(shadowPass, viewCamera, passes.Geometry);
	SubmitTranslucentShadowMap(shadowPass, viewCamera, passes);

	auto* pointShadowPass = rpm.GetRenderPassByID(passes.PointShadow);
	if (pointShadowPass)
		pointShadowPass->SetSkipsRaytracedShadowCasters(raytracedLights.Contains(shadowLights.PointLight));
	if (pointShadowPass && pointShadowPass->IsEnabled())
		renderer.RegisterShadowPassForView(pointShadowPass, viewCamera, passes.Geometry);

	// 1-0. 디스토션 V2 패스를 TAA보다 먼저 등록해 ForwardTransparent → DistortionWrite → DistortionComposite → TAA 순서를 보장한다.
	if (auto* transparentPass = rpm.GetRenderPassByID(passes.ForwardTransparent);
		transparentPass && transparentPass->IsEnabled() && transparentPass->GetRenderTargetCount() > 0u && transparentPass->HasPrePassCopy())
	{
		const std::wstring colorName = transparentPass->GetRenderTargetName(0);
		const std::wstring copyName = transparentPass->GetPrePassCopyDest();
		// 반투명 데칼은 디스토션이 장면 색을 복사하기 전에 그려 함께 일그러지게 한다.
		// 순서 무관 투명 패스는 반투명 패스 바로 뒤, 데칼·디스토션·TAA보다 앞에 실행되도록 가장 먼저 등록한다.
		(void)EnsureOrderIndependentPasses(passes.ForwardTransparent, colorName);
		(void)EnsureForwardDecalPass(passes.ForwardTransparent, colorName);
		(void)EnsureTranslucentDepthPass(passes.ForwardTransparent, colorName);
		(void)EnsureDistortionPasses(passes.ForwardTransparent, colorName, colorName, copyName);
	}

	// 1-1. TAA를 쓰면 장면을 그리는 패스와 조명만 지터 카메라를 쓴다. 그림자·반사·기즈모는 원래 카메라를 쓴다.
	const CameraBuffer sceneCamera = PrepareTemporalAA(viewCamera, sceneToQuery, passes);

	// 2. GeometryPass 카메라 등록 (씬 메쉬들이 GBuffer에 렌더링됨)
	auto* geomPass = rpm.GetRenderPassByID(passes.Geometry);
	if (geomPass && geomPass->IsEnabled())
	{
		renderer.RegisterViewportCamera(sceneCamera, geomPass, passes.AcceptSceneMeshes, passes.Geometry);
		// 화면 깊이 파티클 충돌: 이 G-Buffer를 다음 프레임 GPU 입자 Compute가 읽는다. 장면 메시를 그리지 않는 미리보기 뷰는 제외한다.
		if (passes.AcceptSceneMeshes)
			renderer.SetParticleCollisionView(sceneToQuery, sceneCamera, passes.LightingInputs[0], passes.LightingInputs[1], passes.LightingInputs[4]);
	}

	// 2-1. 데칼: G-Buffer 뒤·조명 앞. G-Buffer 위치를 화면 좌표로 다시 찾으므로 G-Buffer를 그린 카메라를 쓴다.
	SubmitDecalPass(sceneCamera, sceneToQuery, passes);

	// 3. ForwardPass & ForwardTransparentPass 카메라 등록 (스카이 데이터 상수버퍼 slot 3 주입)
	auto* forwardPass = rpm.GetRenderPassByID(passes.ForwardOpaque);
	if (forwardPass && forwardPass->IsEnabled())
	{
		forwardPass->SetPassConstantStruct(3, skyData);
		forwardPass->SetPassSampledTexture(SkyTransmittanceSlot, transmittanceLut);
		forwardPass->SetPassSampledTexture(SkyMultipleScatteringSlot, multipleScatteringLut);
		forwardPass->SetPassSampledTexture(SkyViewSlot, nullptr);
		forwardPass->SetPassSampledTexture(CloudTraceSlot, nullptr);
		renderer.RegisterViewportCamera(sceneCamera, forwardPass, passes.AcceptSceneMeshes, passes.Geometry);
	}

	auto* forwardTransPass = rpm.GetRenderPassByID(passes.ForwardTransparent);
	if (forwardTransPass && forwardTransPass->IsEnabled())
	{
		forwardTransPass->SetPassTexture(MAX_MATERIAL_TEXTURE_SLOTS + 1, passes.LightingInputs[1]);
		forwardTransPass->SetPassTexture(MAX_MATERIAL_TEXTURE_SLOTS + 4, passes.LightingInputs[4]);
		renderer.RegisterViewportCamera(sceneCamera, forwardTransPass, passes.AcceptSceneMeshes, passes.Geometry);
		if (sceneToQuery && passes.AcceptSceneMeshes)
			SubmitSceneRain(*sceneToQuery, environment, sceneCamera, *forwardTransPass);
	}

	// 3-0. 디스토션 V2: 오프셋 버퍼 기록 패스 카메라 등록 및 조건부 합성 패스 제출 (제출 0건 시 완전 스킵)
	SubmitDistortionPasses(sceneCamera, passes);

	// 3-0-0. 순서 무관 투명: 알파 반투명 메시를 누적 패스로 돌리고 합성 패스를 켠다.
	SubmitOrderIndependentTransparency(sceneCamera, passes);
	const auto waterData = BuildWaterLighting(environment, skyData, sceneToQuery, BuildSceneFogData(environment), sceneCamera);
	for (const auto passID : { passes.ForwardTransparent, m_OitAccumPassID })
	{
		if (auto* pass = rpm.GetRenderPassByID(passID))
		{
			pass->SetPassSampledTexture(WaterReflectionSlot, nullptr);
			pass->SetPassSampledTexture(AerialPerspectiveSlot, nullptr);
			pass->SetPassSampledTexture(SkyViewSlot, nullptr);
			if (pass->IsEnabled())
				pass->SetPassConstantStruct(3, waterData);
		}
	}

	// 3-0-1. 반투명 메시 위의 데칼. 2-1에서 모은 데칼 목록을 그대로 쓴다.
	SubmitForwardDecalPass(sceneCamera, passes);

	// 3-0-2. 피사계 심도용 반투명 깊이. 반투명 패스가 끝난 뒤 같은 정렬 순서로 다시 그린다.
	SubmitTranslucentDepthPass(sceneCamera, passes);

	// 3-1. 앰비언트 오클루전 방식. 쓰기 텍스처가 필요한 Compute라 DirectX12만 지원하고, 독립 프리뷰와 직교 카메라는 제외한다.
	const EAmbientOcclusionMode requestedOcclusion = ResolveAmbientOcclusion(m_AmbientOcclusionOverrides);
	EAmbientOcclusionMode ambientOcclusion = EAmbientOcclusionMode::Off;
	if (requestedOcclusion != EAmbientOcclusionMode::Off && sceneToQuery && lightingPass && lightingPass->IsEnabled() && passes.AcceptSceneMeshes &&
		SupportsScreenSpaceAmbientOcclusion(cameraBuffer.projMatrix) && renderer.GetRHIType() == ERHIType::DirectX12)
	{
		const bool screenSpaceAvailable = GetRaytracingPipeline(ScreenSpaceAOShaderKey, ScreenSpaceAOShaderFile, m_ScreenSpaceAOShaderMissing) &&
			GetRaytracingPipeline(AmbientOcclusionTemporalShaderKey, AmbientOcclusionTemporalShaderFile, m_AmbientOcclusionTemporalShaderMissing);
		const bool raytracingAvailable = requestedOcclusion == EAmbientOcclusionMode::Raytraced &&
			Engine::RaytracingSceneManager::IsCreated() && Engine::RaytracingSceneManager::Get().IsSupported() &&
			GetRaytracingPipeline(RaytracedAOShaderKey, RaytracedAOShaderFile, m_RaytracedAOShaderMissing);
		ambientOcclusion = SelectAmbientOcclusionPath(requestedOcclusion, screenSpaceAvailable, raytracingAvailable);
	}
	// 실제로 쓴 방식은 조명 명령이 실행될 때 기록한다(TLAS가 없으면 화면 공간으로 바뀔 수 있다).
	if (ambientOcclusion == EAmbientOcclusionMode::Off)
	{
		m_AmbientOcclusionActive = EAmbientOcclusionMode::Off;
		m_AmbientOcclusionHistory.Reset();
	}
	// 이전 결과는 지난 프레임의 지터로 그린 G-Buffer 위치에 있다.
	const vec2 previousJitterNDC = m_AmbientOcclusionPrevJitterNDC;
	m_AmbientOcclusionPrevJitterNDC = m_TemporalJitterNDC;

	// 3-2. 서브서피스 산란 패스를 먼저 정한다. 켜져야만 조명 패스가 확산광을 분리한다(분리만 하고 합성이 없으면 확산광이 사라진다).
	m_SubsurfaceActive = SubmitSubsurfaceScattering(sceneCamera, passes);

	// 4. LightingPass 풀스크린 조명 커스텀 커맨드 제출
	if (lightingPass && lightingPass->IsEnabled())
	{
		// 레이트레이싱 그림자·반사·AO·프로브 GI를 쓰는 씬만 TLAS를 요청한다(빌드는 Renderer::Render 시작 시).
		// 프로브 GI는 반사처럼 닿은 면의 재질을 읽으므로 인스턴스 표도 준비한다.
		if (useRaytracedShadow || useRaytracedReflection || ambientOcclusion == EAmbientOcclusionMode::Raytraced || useProbeGI)
			RaytracingSceneManager::Get().RequestScene(sceneToQuery, passes.Geometry, useRaytracedReflection || useProbeGI, &cameraBuffer.cameraPosition);
		SubmitLightingPass(cameraBuffer, sceneCamera, sceneToQuery, skyData, environment, passes, useRaytracedShadow,
			useRaytracedReflection, ambientOcclusion,
			previousJitterNDC, useProbeGI, transmittanceLut, multipleScatteringLut);
	}
	else
	{
		m_CloudTemporal.History.Reset();
		m_WaterView = {}; // 조명 패스가 없으면 대기 패스는 고정 계수 수중 경로로 돌아간다.
	}
}

Engine::SkyAtmosphereData Engine::DeferredSceneRenderer::BuildSkyAtmosphereData(const SceneEnvironment& environment, const FoliageWindData& wind)
{
	Engine::SkyAtmosphereData skyData{};
	skyData.Cloud.EnableClouds = 0u;
	if (environment.Sky)
	{
		const auto& sky = *environment.Sky;
		skyData.SunDirection = environment.Celestial.SunDirection;
		skyData.ZenithColor = sky.ZenithColor;
		skyData.HorizonColor = sky.HorizonColor;
		skyData.GroundColor = sky.GroundColor;
		skyData.HorizonBlend = sky.HorizonBlend;
		skyData.SkyIntensity = sky.SkyIntensity;
		skyData.SunSize = sky.SunSize;
		skyData.SkyRadianceScale = sky.SkyRadianceScale;
		skyData.SunColor = environment.Celestial.SunColor;
		skyData.SunIntensity = environment.Celestial.SunIntensity * environment.Weather.SunTransmission();
		const auto& moon = environment.Celestial;
		skyData.MoonColor = moon.MoonColor;
		skyData.MoonIntensity = moon.MoonIntensity * moon.MoonVisibility;
		skyData.MoonDirection = moon.MoonDirection;
		skyData.MoonTangent = moon.MoonTangent;
		skyData.MoonPhaseLight = moon.MoonPhaseLight;
		const auto bounded = [](f32 value, f32 minimum, f32 maximum, f32 fallback)
		{
			return std::isfinite(value) ? std::clamp(value, minimum, maximum) : fallback;
		};
		skyData.MoonAngularRadius = bounded(sky.MoonAngularRadius, 0.05f, 10.0f, skyData.MoonAngularRadius);
		skyData.MoonDiscIntensity = bounded(sky.MoonDiscIntensity, 0.0f, 20.0f, skyData.MoonDiscIntensity);
		skyData.MoonHaloRadius = bounded(sky.MoonHaloRadius, 0.1f, 30.0f, skyData.MoonHaloRadius);
		skyData.MoonHaloIntensity = bounded(sky.MoonHaloIntensity, 0.0f, 2.0f, skyData.MoonHaloIntensity);
	}

	if (environment.Clouds)
	{
		const auto& cloud = *environment.Clouds;
		skyData.Cloud.EnableClouds = 1u;
		skyData.Cloud.LayerBottomAltitude = cloud.LayerBottomAltitude;
		skyData.Cloud.LayerHeight = cloud.LayerHeight;
		skyData.Cloud.TracingMaxDistance = cloud.TracingMaxDistance;
		skyData.Cloud.ViewRaySampleMultiplier = std::clamp(cloud.ViewRaySampleMultiplier, int32{ 1 }, int32{ 2 });
		skyData.Cloud.CloudCoverage = cloud.CloudCoverage;
		skyData.Cloud.CloudDensity = cloud.CloudDensity;
		if (environment.Weather.Overcast > 0.0f)
		{
			skyData.Cloud.CloudCoverage = glm::mix(cloud.CloudCoverage, std::max(cloud.CloudCoverage, 0.9f), environment.Weather.Overcast);
			skyData.Cloud.CloudDensity *= 1.0f + 0.2f * environment.Weather.Overcast;
		}
		skyData.Cloud.WeatherScale = 1.0f / std::max(cloud.WeatherMapSize, 100.0f);
		skyData.Cloud.WeatherMapClearThreshold = std::isfinite(cloud.WeatherMapClearThreshold)
			? std::clamp(cloud.WeatherMapClearThreshold, 0.0f, 1.0f) : 0.0f;
		skyData.Cloud.ShapeScale = 1.0f / std::max(cloud.ShapeNoiseSize, 50.0f);
		skyData.Cloud.DetailScale = 1.0f / std::max(cloud.DetailNoiseSize, 10.0f);
		skyData.Cloud.DetailErosionStrength = std::isfinite(cloud.DetailErosionStrength)
			? std::clamp(cloud.DetailErosionStrength, 0.0f, 1.0f) : 1.0f;
		skyData.Cloud.VerticalShapeStrength = std::isfinite(cloud.VerticalShapeStrength)
			? std::clamp(cloud.VerticalShapeStrength, 0.0f, 1.0f) : 0.0f;
		skyData.Cloud.AmbientOcclusionStrength = std::isfinite(cloud.AmbientOcclusionStrength)
			? std::clamp(cloud.AmbientOcclusionStrength, 0.0f, 1.0f) : 0.0f;
		skyData.Cloud.SunTransmittanceMaxSteps = std::clamp(cloud.SunTransmittanceMaxSteps, int32{ 4 }, int32{ 8 });
		skyData.Cloud.SunShadowConeAngle = std::isfinite(cloud.SunShadowConeAngle)
			? std::clamp(cloud.SunShadowConeAngle, 0.0f, 3.0f) : 0.0f;
		skyData.Cloud.CloudDebugView = std::clamp(cloud.CloudDebugView, int32{ 0 }, int32{ 10 });
		skyData.Cloud.DebugViewStepMeters = std::isfinite(cloud.DebugViewStepMeters)
			? std::clamp(cloud.DebugViewStepMeters, 25.0f, 1000.0f) : 100.0f;
		skyData.Cloud.DebugLightStepMeters = std::isfinite(cloud.DebugLightStepMeters)
			? std::clamp(cloud.DebugLightStepMeters, 25.0f, 1000.0f) : 100.0f;
		skyData.Cloud.MultipleScatteringSoftness = std::isfinite(cloud.MultipleScatteringSoftness)
			? std::clamp(cloud.MultipleScatteringSoftness, 0.0f, 1.0f) : 0.0f;
		skyData.Cloud.WindDirection = cloud.WindDirection;
		skyData.Cloud.WindSpeed = cloud.WindSpeed;
		const vec2 direction(wind.directionSpeedStrength);
		if (cloud.UseSceneWind && glm::dot(direction, direction) > 0.0f)
		{
			skyData.Cloud.WindDirection = vec3(direction.x, 0.0f, direction.y);
			skyData.Cloud.WindSpeed = wind.directionSpeedStrength.z;
		}
		skyData.Cloud.MorphSpeed = cloud.MorphSpeed;
		skyData.Cloud.CloudAlbedo = cloud.CloudAlbedo;
		skyData.Cloud.ExtinctionFactor = cloud.ExtinctionFactor;
		skyData.Cloud.PowderExtinction = cloud.PowderExtinction;
	}

	return skyData;
}

Engine::RHITexture* Engine::DeferredSceneRenderer::TraceCloudView(RHI& rhi, RHIPipeline& pipeline, RHISampler& sampler,
	const std::wstring& colorName, const CameraBuffer& camera, const mat4& projection, const Scene* scene,
	double frameTime, const SkyAtmosphereData& skyData, RHITexture& shape, RHITexture& weather, uint32 divisor,
	bool temporal, RHIPipeline* sunCachePipeline)
{
	auto& state = m_CloudTemporal;
	const auto* viewport = RenderTargetManager::Get().GetRenderTarget(colorName);
	if (!viewport || viewport->GetWidth() == 0 || viewport->GetHeight() == 0)
	{
		state.History.Reset();
		return nullptr;
	}
	const uint32 viewportWidth = viewport->GetWidth();
	const uint32 viewportHeight = viewport->GetHeight();
	const uint32 width = (viewportWidth + divisor - 1u) / divisor;
	const uint32 height = (viewportHeight + divisor - 1u) / divisor;
	const auto usage = ETextureUsage::Sampler | ETextureUsage::ComputeReadWrite;
	const std::wstring traceName = colorName + L"_CloudTrace";
	const auto makeTarget = [&](const std::wstring& name, ETextureFormat format, std::wstring& ownedName) -> RHITexture*
	{
		auto* target = EnsureOwnedTarget(name, format, width, height, ownedName, usage, vec4(0.0f));
		return target ? target->GetTexture() : nullptr;
	};

	CloudTraceParams params{};
	params.InverseViewportSize = vec2(1.0f / viewportWidth, 1.0f / viewportHeight);
	params.TraceDivisor = static_cast<f32>(divisor);
	RHITexture* sunCache = nullptr;
	if (sunCachePipeline)
	{
		const auto cacheData = MakeCloudSunCacheData(camera.cameraPosition, skyData);
		if (cacheData.CenterAndEnabled.w != 0.0f)
		{
			const std::wstring cacheName = colorName + L"_CloudSunCache";
			auto* target = EnsureOwnedTarget(cacheName, ETextureFormat::R32_FLOAT, CloudSunCacheWidth,
				CloudSunCacheHeight * CloudSunCacheSlices, m_CloudSunCacheTargetName, usage, vec4(0.0f));
			if (target)
			{
				rhi.BeginPassMetrics(cacheName);
				const bool baked = IsSuccess(rhi.BindPipeline(sunCachePipeline)) && IsSuccess(rhi.BindSampler(&sampler)) &&
					IsSuccess(rhi.BindTexture(&shape, 0)) && IsSuccess(rhi.BindTexture(&weather, 1)) &&
					IsSuccess(rhi.BindConstantBuffer(&camera, sizeof(camera), 0)) &&
					IsSuccess(rhi.BindConstantBuffer(&cacheData, sizeof(cacheData), 2)) &&
					IsSuccess(rhi.BindConstantBuffer(&skyData, sizeof(skyData), 3)) &&
					IsSuccess(rhi.BindComputeStorageTexture(target->GetTexture(), 0)) &&
					IsSuccess(rhi.Dispatch(CloudSunCacheWidth / 8u, CloudSunCacheHeight / 8u, 1u));
				(void)rhi.BindComputeStorageTexture(nullptr, 0);
				(void)rhi.BindTexture(nullptr, 0);
				(void)rhi.BindTexture(nullptr, 1);
				rhi.EndPassMetrics();
				if (baked)
				{
					sunCache = target->GetTexture();
					params.SunCache = cacheData;
				}
			}
		}
	}
	RHITexture* output = nullptr;
	RHITexture* outputDistance = nullptr;
	RHITexture* previousColor = nullptr;
	RHITexture* previousDistance = nullptr;
	auto cloudKey = skyData.Cloud;
	cloudKey.DebugViewStepMeters = 100.0f;
	cloudKey.DebugLightStepMeters = 100.0f;
	const vec3 forward(camera.invViewMatrix[2]);
	const vec4 sunDirectionAndIntensity(skyData.SunDirection, skyData.SunIntensity);
	const vec4 moonDirectionAndIntensity(skyData.MoonDirection, skyData.MoonIntensity);
	const vec4 sunColorAndSkyIntensity(skyData.SunColor, skyData.SkyIntensity);
	if (temporal)
	{
		const double elapsed = frameTime - state.Time;
		if (state.ColorTargets[0] != traceName + L"History0" || state.Cloud != cloudKey || state.Projection != projection ||
			state.SunCacheActive != (sunCache != nullptr) ||
			elapsed < 0.0 || elapsed > 0.25 || glm::distance(state.Forward, forward) > 0.35f ||
			glm::distance(state.SunDirectionAndIntensity, sunDirectionAndIntensity) > 0.025f ||
			glm::distance(state.MoonDirectionAndIntensity, moonDirectionAndIntensity) > 0.025f ||
			glm::distance(state.SunColorAndSkyIntensity, sunColorAndSkyIntensity) > 0.05f ||
			glm::distance(state.MoonColor, skyData.MoonColor) > 0.05f)
			state.History.Reset();

		std::array<RHITexture*, 2> colors{};
		std::array<RHITexture*, 2> distances{};
		for (uint32 i = 0; i < 2; ++i)
		{
			const std::wstring suffix = std::to_wstring(i);
			colors[i] = makeTarget(traceName + L"History" + suffix, ETextureFormat::R16G16B16A16_FLOAT, state.ColorTargets[i]);
			distances[i] = makeTarget(traceName + L"Distance" + suffix, ETextureFormat::R32_FLOAT, state.DistanceTargets[i]);
		}
		if (colors[0] && colors[1] && distances[0] && distances[1])
		{
			// Store the jittered projection actually used to trace the cloud texture.
			const auto frame = state.History.Begin(camera, scene, viewportWidth, viewportHeight);
			output = colors[frame.WriteIndex];
			outputDistance = distances[frame.WriteIndex];
			params.WriteHistory = 1u;
			if (frame.Valid)
			{
				previousColor = colors[frame.ReadIndex];
				previousDistance = distances[frame.ReadIndex];
				params.HistoryValid = 1u;
				params.PrevViewProjection = frame.PrevViewProjection;
				params.PrevCameraPosition = frame.PrevCameraPosition;
				const float dt = camera.time - static_cast<f32>(state.Time);
				params.WindDelta = skyData.Cloud.WindDirection *
					(dt * skyData.Cloud.WindSpeed / std::max(glm::length(skyData.Cloud.WindDirection), 0.0001f));
			}
		}
	}
	if (!output)
	{
		state.History.Reset();
		output = makeTarget(traceName, ETextureFormat::R16G16B16A16_FLOAT, m_CloudTraceTargetName);
	}
	if (!output) return nullptr;

	rhi.BeginPassMetrics(traceName);
	const bool traced = IsSuccess(rhi.BindPipeline(&pipeline)) && IsSuccess(rhi.BindSampler(&sampler)) &&
		IsSuccess(rhi.BindTexture(&shape, 0)) && IsSuccess(rhi.BindTexture(&weather, 1)) &&
		IsSuccess(rhi.BindTexture(previousColor, CloudHistoryColorSlot)) && IsSuccess(rhi.BindTexture(previousDistance, CloudHistoryDistanceSlot)) &&
		IsSuccess(rhi.BindTexture(sunCache, CloudSunCacheSlot)) &&
		IsSuccess(rhi.BindConstantBuffer(&camera, sizeof(camera), 0)) && IsSuccess(rhi.BindConstantBuffer(&params, sizeof(params), 2)) &&
		IsSuccess(rhi.BindConstantBuffer(&skyData, sizeof(skyData), 3)) &&
		IsSuccess(rhi.BindComputeStorageTexture(output, 0)) && IsSuccess(rhi.BindComputeStorageTexture(outputDistance, 1)) &&
		IsSuccess(rhi.Dispatch((width + 7u) / 8u, (height + 7u) / 8u, 1u));
	(void)rhi.BindComputeStorageTexture(nullptr, 0);
	(void)rhi.BindComputeStorageTexture(nullptr, 1);
	(void)rhi.BindTexture(nullptr, CloudHistoryColorSlot);
	(void)rhi.BindTexture(nullptr, CloudHistoryDistanceSlot);
	(void)rhi.BindTexture(nullptr, CloudSunCacheSlot);
	(void)rhi.BindTexture(nullptr, 0);
	(void)rhi.BindTexture(nullptr, 1);
	rhi.EndPassMetrics();
	if (traced && params.WriteHistory != 0u)
	{
		state.Cloud = cloudKey;
		state.Projection = projection;
		state.Forward = forward;
		state.SunDirectionAndIntensity = sunDirectionAndIntensity;
		state.MoonDirectionAndIntensity = moonDirectionAndIntensity;
		state.SunColorAndSkyIntensity = sunColorAndSkyIntensity;
		state.MoonColor = skyData.MoonColor;
		state.Time = frameTime;
		state.SunCacheActive = sunCache != nullptr;
		state.History.Commit();
	}
	return traced ? output : nullptr;
}

Engine::RHITexture* Engine::DeferredSceneRenderer::UpdateAtmosphereViewLut(AtmosphereViewLut& lut, bool aerial,
	RHI& rhi, RHIPipeline& pipeline, RHISampler& sampler, const vec3& cameraPosition,
	const SkyAtmosphereData& skyData, RHITexture* transmittanceLut, RHITexture* multipleScatteringLut)
{
	// Match the atmosphere's supported camera range and planet center in HLSL.
	const float radius = glm::length(cameraPosition + vec3(0.0f, 6360000.0f, 0.0f));
	if (!(radius >= 6360000.0f && radius < 6420000.0f))
		return nullptr;

	if (lut.Pipeline == &pipeline && lut.Camera == cameraPosition && lut.Sun == skyData.SunDirection &&
		lut.UseMultipleScattering == skyData.UseMultipleScatteringLut)
		return lut.Texture;

	const uint32 width = aerial ? AerialWidth : SkyViewWidth;
	const uint32 height = aerial ? AerialHeight : SkyViewHeight;
	const wchar_t* passName = aerial ? L"AerialPerspectiveLut" : L"SkyViewLut";
	if (!lut.Texture)
	{
		RHITextureDesc desc{};
		desc.width = aerial ? width * 2 : width;
		desc.height = aerial ? height * AerialSlices : height;
		desc.format = ETextureFormat::R16G16B16A16_FLOAT;
		desc.dimension = ETextureDimension::Texture2D;
		desc.usage = ETextureUsage::Sampler | ETextureUsage::ComputeReadWrite;
		lut.Texture = rhi.CreateTexture(desc);
	}

	lut.Pipeline = nullptr;
	if (lut.Texture)
	{
		const vec4 params(cameraPosition, 0.0f);
		rhi.BeginPassMetrics(passName);
		const bool generated = IsSuccess(rhi.BindPipeline(&pipeline)) &&
			IsSuccess(rhi.BindSampler(&sampler)) &&
			IsSuccess(rhi.BindTexture(transmittanceLut, SkyTransmittanceSlot)) &&
			IsSuccess(rhi.BindTexture(multipleScatteringLut, SkyMultipleScatteringSlot)) &&
			IsSuccess(rhi.BindConstantBuffer(&params, sizeof(params), 2)) &&
			IsSuccess(rhi.BindConstantBuffer(&skyData, sizeof(skyData), 3)) &&
			IsSuccess(rhi.BindComputeStorageTexture(lut.Texture, 0)) &&
			IsSuccess(rhi.Dispatch((width + 7) / 8, (height + 7) / 8, 1));
		(void)rhi.BindTexture(nullptr, SkyTransmittanceSlot);
		(void)rhi.BindTexture(nullptr, SkyMultipleScatteringSlot);
		(void)rhi.BindComputeStorageTexture(nullptr, 0);
		rhi.EndPassMetrics();
		if (generated)
		{
			lut.Pipeline = &pipeline;
			lut.Camera = cameraPosition;
			lut.Sun = skyData.SunDirection;
			lut.UseMultipleScattering = skyData.UseMultipleScatteringLut;
			return lut.Texture;
		}
	}
	if (!lut.FailureLogged)
	{
		ENGINE_LOG_WARN("Atmosphere view LUT unavailable: {}", Engine::Unicode::WideToUtf8(passName));
		lut.FailureLogged = true;
	}
	return nullptr;
}

Engine::Shader* Engine::DeferredSceneRenderer::GetOwnedShader(const wchar_t* shaderKey, const wchar_t* shaderFile, EShaderType type, bool& shaderMissing)
{
	if (shaderMissing)
		return nullptr;

	// DirectX12 전용 셰이더라 시작 매니페스트·프로필 공용 로드에 기대지 않고 처음 사용할 때 DXIL을 직접 등록한다.
	auto& resources = Engine::ResourceManager::Get();
	auto handle = resources.GetResourceHandle<Engine::Shader>(shaderKey);
	if (!handle.Get())
	{
		const auto binRoot = PlatformPath::GetEngineResourceRoot() / "Shader" / "bin";
		const std::wstring stem = std::filesystem::path(shaderFile).stem().wstring();
		const ERHIType rhiType = Renderer::IsCreated() ? Renderer::Get().GetRHIType() : ERHIType::DirectX12;
		ShaderDesc desc{};
		desc.Key = shaderKey;
		desc.dxilPath = (binRoot / "dxil" / shaderFile).wstring();
		desc.spirvPath = (binRoot / "spirv" / (stem + L".spv")).wstring();
		desc.wgslPath = (binRoot / "wgsl" / (stem + L".wgsl")).wstring();
		desc.Path = (rhiType == ERHIType::DirectX12) ? desc.dxilPath :
			(rhiType == ERHIType::WebGPU ? desc.wgslPath : desc.spirvPath);
		desc.shaderType = type;
		handle = resources.LoadResource<Engine::Shader>(&desc);
	}

	Engine::Shader* shader = handle.Get();
	if (!shader || !shader->GetRHIShader())
	{
		ENGINE_LOG_ERROR("Shader is not available: {}", Engine::Unicode::WideToUtf8(shaderFile));
		shaderMissing = true;
		return nullptr;
	}
	return shader;
}

Engine::RenderTarget* Engine::DeferredSceneRenderer::EnsureOwnedTarget(const std::wstring& name, ETextureFormat format,
	Engine::uint32 width, Engine::uint32 height, std::wstring& ownedName, ETextureUsage usage, const vec4& clearColor)
{
	auto& targets = Engine::RenderTargetManager::Get();
	if (!ownedName.empty() && ownedName != name)
		targets.RemoveRenderTarget(ownedName);
	ownedName = name;

	Engine::RenderTarget* target = targets.GetRenderTarget(name);
	if (!target)
	{
		// 렌더 타깃 목록·진단 뷰어에서 볼 수 있도록 RenderTargetManager에 등록한다.
		Engine::RenderTargetDesc desc{};
		desc.name = name;
		desc.textureDesc.width = width;
		desc.textureDesc.height = height;
		desc.textureDesc.format = format;
		desc.textureDesc.dimension = Engine::ETextureDimension::Texture2D;
		desc.textureDesc.usage = usage;
		desc.textureDesc.clearColor = clearColor;
		target = targets.CreateRenderTarget(&desc);
	}
	else if (target->GetWidth() != width || target->GetHeight() != height)
	{
		if (Engine::IsFailure(target->Resize(width, height)))
			return nullptr;
	}
	return target && target->GetTexture() ? target : nullptr;
}
