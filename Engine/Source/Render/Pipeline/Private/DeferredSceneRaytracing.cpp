#include "DeferredSceneRenderer.h"
#include "DeferredSceneInputs.h"
#include "TemporalAA.h"
#include "ComponentEnable.h"
#include "PipelineManager.h"
#include "RenderTarget.h"
#include "RHI.h"
#include "Shader.h"
#include "RHIBuffer.h"
#include "RHIPipeline.h"
#include "RHITexture.h"
#include "RenderTargetManager.h"
#include "Scene.h"
#include "FlagComponent.h"
#include "ProbeGIVolumeComponent.h"
#include "WorldTransformComponent.h"
#include "RaytracingSceneManager.h"
#include "TimeManager.h"
#include <array>
#include <cmath>
#include <initializer_list>
#include <string>
#include <unordered_set>

namespace
{
	// raytracedShadowMaskRTCS.hlsl의 RaytracedShadowParams (b1, space3)
	struct RaytracedShadowParams
	{
		f32 NormalBias = 0.006f;
		f32 DistanceBiasScale = 0.0005f;
		f32 RayMaxDistance = 10000.0f;
		uint32 FrameIndex = 0u;
		std::array<uint32, MAX_RAYTRACED_SHADOW_LIGHTS> Lights{};
		uint32 WritePenumbra = 0u;
		uint32 InstanceTable = Engine::RHI::INVALID_BINDLESS_INDEX;
		uint32 Pad[2]{};
	};
	static_assert(sizeof(RaytracedShadowParams) == 48);

	// raytracedShadow.hlsli의 RaytracedShadowDenoiseParams (b1, space3)
	struct RaytracedShadowDenoiseParams
	{
		mat4 PrevViewProjection{ 1.0f };
		vec3 PrevCameraPosition{ 0.0f };
		uint32 HistoryState = 0u; // 0 이력 없음, 1 카메라가 움직임, 2 카메라가 멈춤
		uint32 InputTexture = Engine::RHI::INVALID_BINDLESS_INDEX;
		uint32 PenumbraTexture = Engine::RHI::INVALID_BINDLESS_INDEX;
		uint32 HistoryTexture = Engine::RHI::INVALID_BINDLESS_INDEX;
		uint32 PenumbraHistoryTexture = Engine::RHI::INVALID_BINDLESS_INDEX;
		uint32 GeometryTexture = Engine::RHI::INVALID_BINDLESS_INDEX;
		// 측정 전 시작값. 카메라가 움직이면 이 값의 3/8까지만 이어 쓴다.
		f32 MaxHistory = 32.0f;
		f32 PixelSizeConstant = 0.0f;
		f32 PixelSizePerMeter = 0.001f;
		std::array<uint32, MAX_RAYTRACED_SHADOW_LIGHTS> Lights{};
		uint32 MotionTexture = Engine::RHI::INVALID_BINDLESS_INDEX;
		uint32 MotionPadding[3]{};
	};
	static_assert(sizeof(RaytracedShadowDenoiseParams) == 144);
	static_assert(offsetof(RaytracedShadowDenoiseParams, Lights) == 112);
	static_assert(offsetof(RaytracedShadowDenoiseParams, MotionTexture) == 128);

	constexpr const wchar_t* ShadowTemporalShaderKey = L"Resources/Shader/RaytracedShadowTemporalRTCS";
	constexpr const wchar_t* ShadowTemporalShaderFile = L"raytracedShadowTemporalRTCS.cso";
	constexpr const wchar_t* ShadowFilterShaderKey = L"Resources/Shader/RaytracedShadowFilterRTCS";
	constexpr const wchar_t* ShadowFilterShaderFile = L"raytracedShadowFilterRTCS.cso";

	constexpr const wchar_t* RaytracedShadowShaderKey = L"Resources/Shader/RaytracedShadowMaskRTCS";
	constexpr const wchar_t* RaytracedShadowShaderFile = L"raytracedShadowMaskRTCS.cso";
	constexpr Engine::uint32 RaytracedShadowTLASSlot = MAX_MATERIAL_TEXTURE_SLOTS + 13; // t13, space3

	// 이보다 매끈한 면은 거울 방향만 추적하고 누적하지 않는다.
	constexpr f32 ReflectionMirrorRoughness = 0.1f;
	constexpr f32 ReflectionRoughnessFadeEnd = 0.6f;

	// reflection.hlsli의 ReflectionDenoiseParams (b1, space3)
	struct ReflectionDenoiseParams
	{
		mat4 PrevViewProjection{ 1.0f };
		vec3 PrevCameraPosition{ 0.0f };
		uint32 HistoryState = 0u; // 0 이력 없음, 1 카메라가 움직임, 2 카메라가 멈춤
		uint32 InputTexture = Engine::RHI::INVALID_BINDLESS_INDEX;
		uint32 HitDistanceTexture = Engine::RHI::INVALID_BINDLESS_INDEX;
		uint32 HistoryTexture = Engine::RHI::INVALID_BINDLESS_INDEX;
		uint32 GeometryTexture = Engine::RHI::INVALID_BINDLESS_INDEX;
		f32 MirrorRoughness = ReflectionMirrorRoughness;
		f32 RoughnessFadeEnd = ReflectionRoughnessFadeEnd;
		f32 MaxHistory = 64.0f;
		uint32 FrameIndex = 0u;
		uint32 MotionTexture = Engine::RHI::INVALID_BINDLESS_INDEX; // 이번 프레임의 모션 벡터(TAA가 켜져 있을 때만)
		uint32 Padding[3]{};
	};
	static_assert(sizeof(ReflectionDenoiseParams) == 128);

	constexpr const wchar_t* ReflectionTemporalShaderKey = L"Resources/Shader/RaytracedReflectionTemporalRTCS";
	constexpr const wchar_t* ReflectionTemporalShaderFile = L"raytracedReflectionTemporalRTCS.cso";
	constexpr const wchar_t* ReflectionFilterShaderKey = L"Resources/Shader/RaytracedReflectionFilterRTCS";
	constexpr const wchar_t* ReflectionFilterShaderFile = L"raytracedReflectionFilterRTCS.cso";

	// raytracedReflectionRTCS.hlsl의 RaytracedReflectionParams (b1, space3)
	struct RaytracedReflectionParams
	{
		f32 NormalBias = 0.006f;
		f32 DistanceBiasScale = 0.0005f;
		f32 RayMaxDistance = 10000.0f;
		// 아주 거친 면은 표본 하나로 안정되지 않고 환경광과 차이도 작아 추적하지 않는다. 측정 전 시작값이다.
		f32 RoughnessFadeStart = 0.45f;
		f32 RoughnessFadeEnd = ReflectionRoughnessFadeEnd;
		uint32 InstanceTable = Engine::RHI::INVALID_BINDLESS_INDEX;
		uint32 SunLight = INVALID_SHADOW_LIGHT;
		f32 PixelSpread = 0.001f;
		vec3 SkyZenith{ 0.0f };
		f32 IBLIntensity = 1.0f;
		uint32 HasIBLMaps = 0u;
		uint32 MaxHitLights = 64u;
		uint32 FrameIndex = 0u;
		f32 MirrorRoughness = ReflectionMirrorRoughness;
		vec3 ProbeGridOrigin{ 0.0f };
		uint32 ProbeGIEnabled = 0u;
		vec3 ProbeGridSpacing{ 1.0f };
		f32 ProbeGIIntensity = 1.0f;
		std::array<uint32, 3> ProbeGridCounts{};
		f32 ProbeGIBlendDistance = 1.0f;
		f32 ProbeGINormalBias = 0.05f;
		f32 ProbeGIViewBias = 0.15f;
		uint32 ProbeIrradianceTexture = Engine::RHI::INVALID_BINDLESS_INDEX;
		uint32 ProbeDistanceTexture = Engine::RHI::INVALID_BINDLESS_INDEX;
		uint32 ProbeDataTexture = Engine::RHI::INVALID_BINDLESS_INDEX;
		uint32 ProbePad[3]{};
	};
	static_assert(sizeof(RaytracedReflectionParams) == 144);
	static_assert(offsetof(RaytracedReflectionParams, SkyZenith) == 32);

	constexpr const wchar_t* RaytracedReflectionShaderKey = L"Resources/Shader/RaytracedReflectionRTCS";
	constexpr const wchar_t* RaytracedReflectionShaderFile = L"raytracedReflectionRTCS.cso";
	constexpr const wchar_t* WaterRaytracedReflectionShaderKey = L"Resources/Shader/WaterRaytracedReflectionRTCS";
	constexpr const wchar_t* WaterRaytracedReflectionShaderFile = L"waterRaytracedReflectionRTCS.cso";

	// probeGI.hlsli의 ProbeGIUpdateParams (b1, space3)
	struct ProbeGIUpdateParams
	{
		vec3 GridOrigin{ 0.0f };
		uint32 RaysPerProbe = 128u;
		vec3 GridSpacing{ 1.0f };
		uint32 ProbeCount = 0u;
		std::array<uint32, 3> GridCounts{};
		uint32 UpdateCount = 0u;
		uint32 FirstProbe = 0u;
		uint32 FreshCount = 0u;
		uint32 InstanceTable = Engine::RHI::INVALID_BINDLESS_INDEX;
		uint32 ClearAll = 0u;
		// 광선 묶음 회전의 행(xyz)
		vec4 RayRotation0{ 1.0f, 0.0f, 0.0f, 0.0f };
		vec4 RayRotation1{ 0.0f, 1.0f, 0.0f, 0.0f };
		vec4 RayRotation2{ 0.0f, 0.0f, 1.0f, 0.0f };
		vec3 SkyZenith{ 0.0f };
		f32 IBLIntensity = 1.0f;
		uint32 HasIBLMaps = 0u;
		// 닿은 면에서 확인할 광원 수. 그림자를 드리우는 광원마다 그림자 광선을 쏘므로 반사보다 적게 둔다. 측정 전 시작값이다.
		uint32 MaxHitLights = 16u;
		f32 NormalBias = 0.02f;
		f32 RayMaxDistance = 10000.0f;
		f32 Hysteresis = 0.97f;
		f32 MaxProbeDistance = 1.0f;
		uint32 RayDataTexture = Engine::RHI::INVALID_BINDLESS_INDEX;
		// 거리는 방향이 아주 가까운 광선만 섞어 날카롭게 둔다(DDGI 기본값)
		f32 DistanceExponent = 50.0f;
		uint32 ProbeDataTexture = Engine::RHI::INVALID_BINDLESS_INDEX;
		// 다중 반사에 쓰는 지난 프레임 아틀라스. 없으면 닿은 면은 기존 환경광을 쓴다.
		uint32 IrradianceTexture = Engine::RHI::INVALID_BINDLESS_INDEX;
		uint32 DistanceTexture = Engine::RHI::INVALID_BINDLESS_INDEX;
		f32 BlendDistance = 1.0f;
		f32 SampleNormalBias = 0.0f;
		f32 SampleViewBias = 0.0f;
		// 이전 값의 이 배수보다 크게 바뀐 조도 텍셀은 이력 비율을 0.75 낮춘다. 측정 전 시작값이다.
		f32 ChangeThreshold = 0.5f;
		f32 Pad = 0.0f;
	};
	static_assert(sizeof(ProbeGIUpdateParams) == 192);
	static_assert(offsetof(ProbeGIUpdateParams, ProbeDataTexture) == 160);
	static_assert(offsetof(ProbeGIUpdateParams, GridCounts) == 32);
	static_assert(offsetof(ProbeGIUpdateParams, RayRotation0) == 64);
	static_assert(offsetof(ProbeGIUpdateParams, SkyZenith) == 112);
	static_assert(offsetof(ProbeGIUpdateParams, HasIBLMaps) == 128);
	static_assert(offsetof(ProbeGIUpdateParams, Hysteresis) == 144);

	constexpr const wchar_t* ProbeGITraceShaderKey = L"Resources/Shader/ProbeGITraceRTCS";
	constexpr const wchar_t* ProbeGITraceShaderFile = L"probeGITraceRTCS.cso";
	constexpr const wchar_t* ProbeGIIrradianceShaderKey = L"Resources/Shader/ProbeGIBlendIrradianceRTCS";
	constexpr const wchar_t* ProbeGIIrradianceShaderFile = L"probeGIBlendIrradianceRTCS.cso";
	constexpr const wchar_t* ProbeGIDistanceShaderKey = L"Resources/Shader/ProbeGIBlendDistanceRTCS";
	constexpr const wchar_t* ProbeGIDistanceShaderFile = L"probeGIBlendDistanceRTCS.cso";
	constexpr const wchar_t* ProbeGIRelocateShaderKey = L"Resources/Shader/ProbeGIRelocateRTCS";
	constexpr const wchar_t* ProbeGIRelocateShaderFile = L"probeGIRelocateRTCS.cso";

	// ambientOcclusion.hlsli의 AmbientOcclusionParams (b1, space3)
	struct AmbientOcclusionParams
	{
		mat4 PrevViewProjection{ 1.0f };
		vec3 CameraPosition{ 0.0f };
		f32 Radius = 0.5f;
		vec3 ScreenRight{ 1.0f, 0.0f, 0.0f };
		f32 PixelsPerMeter = 0.0f;
		vec3 ScreenUp{ 0.0f, 1.0f, 0.0f };
		f32 MaxRadiusPixels = 128.0f;
		vec3 PrevCameraPosition{ 0.0f };
		f32 Power = 1.0f;
		vec2 PrevJitterUV{ 0.0f };
		uint32 FrameIndex = 0u;
		uint32 HistoryValid = 0u;
		uint32 SliceCount = 2u;
		uint32 StepCount = 6u;
		uint32 RayCount = 2u;
		f32 MaxHistory = 16.0f;
		f32 NormalBias = 0.006f;
		f32 DistanceBiasScale = 0.0005f;
		uint32 InstanceTable = Engine::RHI::INVALID_BINDLESS_INDEX;
		uint32 HasMotionVector = 0u;
	};
	static_assert(sizeof(AmbientOcclusionParams) == 176);
	static_assert(offsetof(AmbientOcclusionParams, CameraPosition) == 64);
	static_assert(offsetof(AmbientOcclusionParams, PrevJitterUV) == 128);
	static_assert(offsetof(AmbientOcclusionParams, SliceCount) == 144);

	// 화면 공간은 접촉부 음영, 레이트레이싱은 조금 더 넓은 차폐를 본다. 모두 측정 전 시작값이다.
	constexpr f32 ScreenSpaceAORadius = 0.5f;
	constexpr f32 ScreenSpaceAOPower = 1.5f;
	constexpr f32 ScreenSpaceAOMaxHistory = 16.0f;
	constexpr f32 ScreenSpaceAOMaxRadiusFraction = 0.1f; // 화면 높이 대비 최대 반경
	constexpr f32 RaytracedAORadius = 1.0f;
	constexpr uint32 RaytracedAORayCount = 2u;
	constexpr f32 RaytracedAOMaxHistory = 32.0f;

	// P5-3: 씬 단위 Probe GI 아틀라스 공유 캐시 (최대 4개 볼륨 LRU 유지, 다중 뷰 동일 프레임 중복 추적 차단)
	constexpr size_t MaxSharedProbeGIVolumes = 4;
	struct SharedProbeGIVolumeSlot
	{
		bool Active = false;
		uint64 VolumeKey = 0u;
		uint64 LastUsedTick = 0u;
		f64 LastUpdatedTime = -1.0;
		RenderPassID LastUpdatedViewID = INVALID_PASS_ID;
		uint32 FastConvergeFrames = 0u;
		std::array<std::wstring, 4> TargetNames{};
		Engine::ProbeGrid::ProbeUpdateSchedule Schedule;
	};

	struct SceneProbeGICache
	{
		const Engine::Scene* ActiveScene = nullptr;
		uint64 TickCounter = 0u;
		std::array<SharedProbeGIVolumeSlot, MaxSharedProbeGIVolumes> Slots{};
		std::unordered_set<const Engine::DeferredSceneRenderer*> Users;

		static void ClearSlot(SharedProbeGIVolumeSlot& slot)
		{
			if (Engine::RenderTargetManager::IsCreated())
			{
				auto& rtMgr = Engine::RenderTargetManager::Get();
				for (auto& name : slot.TargetNames)
				{
					if (!name.empty())
						rtMgr.RemoveRenderTarget(name);
					name.clear();
				}
			}
			else
			{
				for (auto& name : slot.TargetNames)
					name.clear();
			}
			slot.Schedule.Reset();
			slot.Active = false;
			slot.VolumeKey = 0u;
			slot.LastUsedTick = 0u;
			slot.LastUpdatedTime = -1.0;
			slot.LastUpdatedViewID = INVALID_PASS_ID;
			slot.FastConvergeFrames = 0u;
		}

		void ClearAll()
		{
			for (auto& slot : Slots)
				ClearSlot(slot);
			ActiveScene = nullptr;
			TickCounter = 0u;
		}

		SharedProbeGIVolumeSlot& AcquireSlot(const Engine::Scene* scene, uint64 volumeKey)
		{
			if (ActiveScene != scene)
			{
				ClearAll();
				ActiveScene = scene;
			}
			++TickCounter;
			for (auto& slot : Slots)
			{
				if (slot.Active && slot.VolumeKey == volumeKey)
				{
					slot.LastUsedTick = TickCounter;
					return slot;
				}
			}
			size_t victim = 0;
			for (size_t i = 0; i < Slots.size(); ++i)
			{
				if (!Slots[i].Active)
				{
					victim = i;
					break;
				}
				if (Slots[i].LastUsedTick < Slots[victim].LastUsedTick)
					victim = i;
			}
			ClearSlot(Slots[victim]);
			Slots[victim].Active = true;
			Slots[victim].VolumeKey = volumeKey;
			Slots[victim].LastUsedTick = TickCounter;
			return Slots[victim];
		}
	};

	SceneProbeGICache& GetSharedProbeGICache()
	{
		static SceneProbeGICache s_Cache;
		return s_Cache;
	}
}

void Engine::DeferredSceneRenderer::ReleaseSharedProbeGICache(const DeferredSceneRenderer* owner)
{
	auto& cache = GetSharedProbeGICache();
	if (owner)
		cache.Users.erase(owner);
	if (!owner || cache.Users.empty())
		cache.ClearAll();
}

bool Engine::DeferredSceneRenderer::FindProbeGIVolume(Engine::Scene* scene, const vec3& cameraPosition, ProbeGIVolumeData& volume)
{
	if (!scene)
		return false;
	auto& registry = scene->GetRegistry();
	bool found = false;
	f32 bestDistance = 0.0f;
	for (auto [entity, component, transform] : registry.view<Engine::ProbeGIVolumeComponent, Engine::WorldTransformComponent>().each())
	{
		if (!IsComponentEnabled(registry, entity, component))
			continue;
		if (const auto* flags = registry.try_get<Engine::FlagComponent>(entity); flags && !flags->IsActiveInHierarchy())
			continue;
		const ProbeGrid::GridDesc grid = ProbeGrid::MakeGrid(vec3(transform.worldMatrix[3]), component.Size,
			component.ProbeCountX, component.ProbeCountY, component.ProbeCountZ);
		// 볼륨은 뷰마다 하나만 쓴다. 카메라를 담은 볼륨을, 없으면 가장 가까운 볼륨을 고른다.
		const f32 distance = ProbeGrid::DistanceToVolume(grid, cameraPosition);
		if (found && distance >= bestDistance)
			continue;
		found = true;
		bestDistance = distance;
		volume.Grid = grid;
		volume.VolumeKey = static_cast<uint64>(entt::to_integral(entity));
		volume.RaysPerProbe = ProbeGrid::ClampRaysPerProbe(component.RaysPerProbe);
		volume.ProbesPerFrame = component.ProbesPerFrame;
		volume.Hysteresis = glm::clamp(component.Hysteresis, 0.0f, 0.99f);
		volume.Intensity = glm::max(component.Intensity, 0.0f);
		volume.BlendDistance = glm::max(component.BlendDistance, 0.0f);
		volume.NormalBias = glm::clamp(component.NormalBias, 0.0f, 1.0f);
		volume.ViewBias = glm::clamp(component.ViewBias, 0.0f, 1.0f);
	}
	return found;
}

bool Engine::DeferredSceneRenderer::DispatchProbeGIUpdate(Engine::RHI& rhi, Engine::Scene* scene, RenderPassID viewID,
	const std::wstring& positionTargetName, const ProbeGIVolumeData& volume, const RaytracedReflectionInputs& env,
	ProbeGIAtlases& atlases)
{
	atlases = {};
	if (!scene || !Engine::RaytracingSceneManager::IsCreated())
		return false;
	auto& raytracing = Engine::RaytracingSceneManager::Get();
	Engine::RHIAccelerationStructure* topLevel = raytracing.GetTopLevelAS(scene, viewID);
	const Engine::uint32 instanceTable = raytracing.GetInstanceTableIndex(scene, viewID);
	if (!topLevel || instanceTable == Engine::RHI::INVALID_BINDLESS_INDEX)
		return false;

	Engine::RHIPipeline* tracePipeline = GetRaytracingPipeline(ProbeGITraceShaderKey, ProbeGITraceShaderFile, m_ProbeGITraceShaderMissing);
	Engine::RHIPipeline* relocatePipeline = GetRaytracingPipeline(ProbeGIRelocateShaderKey, ProbeGIRelocateShaderFile, m_ProbeGIRelocateShaderMissing);
	Engine::RHIPipeline* irradiancePipeline = GetRaytracingPipeline(ProbeGIIrradianceShaderKey, ProbeGIIrradianceShaderFile, m_ProbeGIIrradianceShaderMissing);
	Engine::RHIPipeline* distancePipeline = GetRaytracingPipeline(ProbeGIDistanceShaderKey, ProbeGIDistanceShaderFile, m_ProbeGIDistanceShaderMissing);
	if (!tracePipeline || !relocatePipeline || !irradiancePipeline || !distancePipeline)
		return false;

	const ProbeGrid::GridCounts& counts = volume.Grid.Counts;
	auto& sharedCache = GetSharedProbeGICache();
	sharedCache.Users.insert(this);
	SharedProbeGIVolumeSlot& slot = sharedCache.AcquireSlot(scene, volume.VolumeKey);

	const f64 currentTime = Engine::TimeManager::IsCreated() ? Engine::TimeManager::Get().GetTotalTime() : -1.0;
	const ProbeGrid::AtlasSize irradianceSize = ProbeGrid::GetAtlasSize(counts, ProbeGrid::IrradianceTexels);
	const ProbeGrid::AtlasSize distanceSize = ProbeGrid::GetAtlasSize(counts, ProbeGrid::DistanceTexels);
	const std::wstring sharedPrefix = L"__SceneProbeGI_" + std::to_wstring(volume.VolumeKey);

	// 같은 씬·같은 볼륨을 동일 프레임에 다른 뷰포트(예: Scene View → Game View)가 이미 갱신했다면 추적을 건너뛰고 아틀라스를 재사용한다.
	if (currentTime >= 0.0 && slot.LastUpdatedTime == currentTime && slot.LastUpdatedViewID != viewID)
	{
		auto& rtMgr = Engine::RenderTargetManager::Get();
		auto* irrRT = rtMgr.GetRenderTarget(slot.TargetNames[ProbeGIIrradiance]);
		auto* distRT = rtMgr.GetRenderTarget(slot.TargetNames[ProbeGIDistance]);
		auto* dataRT = rtMgr.GetRenderTarget(slot.TargetNames[ProbeGIProbeData]);
		if (irrRT && irrRT->GetTexture() && distRT && distRT->GetTexture() && dataRT && dataRT->GetTexture() &&
			irrRT->GetWidth() == irradianceSize.Width && irrRT->GetHeight() == irradianceSize.Height &&
			distRT->GetWidth() == distanceSize.Width && distRT->GetHeight() == distanceSize.Height)
		{
			atlases.Irradiance = irrRT->GetTexture();
			atlases.Distance = distRT->GetTexture();
			atlases.ProbeData = dataRT->GetTexture();
			return true;
		}
	}

	const auto frame = slot.Schedule.Begin(volume.Grid, scene, volume.ProbesPerFrame);
	if (frame.UpdateCount == 0u)
		return false;

	// 아틀라스와 프로브 상태는 격자 크기, 광선 결과는 (광선 수 × 이번 프레임 갱신 수) 크기다.
	// 아틀라스나 상태를 새로 만들거나 크기를 바꾸면 내용이 정해지지 않으므로 일정이 비우기부터 다시 시작한다.
	struct TargetInfo { const wchar_t* Suffix; Engine::uint32 Width; Engine::uint32 Height; };
	const TargetInfo targetInfos[ProbeGITargetCount] = {
		{ L"_ProbeGIRayData", volume.RaysPerProbe, frame.UpdateCount },
		{ L"_ProbeGIIrradiance", irradianceSize.Width, irradianceSize.Height },
		{ L"_ProbeGIDistance", distanceSize.Width, distanceSize.Height },
		{ L"_ProbeGIProbeData", counts.X * counts.Y, counts.Z },
	};
	std::array<Engine::RHITexture*, ProbeGITargetCount> textures{};
	for (int index = 0; index < ProbeGITargetCount; ++index)
	{
		const std::wstring name = sharedPrefix + targetInfos[index].Suffix;
		Engine::RenderTarget* existing = Engine::RenderTargetManager::Get().GetRenderTarget(name);
		if (index != ProbeGIRayData && (!existing || existing->GetWidth() != targetInfos[index].Width || existing->GetHeight() != targetInfos[index].Height))
			slot.Schedule.Reset();
		Engine::RenderTarget* target = EnsureOwnedTarget(name, Engine::ETextureFormat::R16G16B16A16_FLOAT,
			targetInfos[index].Width, targetInfos[index].Height, slot.TargetNames[index]);
		if (!target)
			return false;
		textures[index] = target->GetTexture();
	}
	// 위에서 타깃 크기 변화 등으로 일정을 초기화했을 수 있으므로 다시 받는다(Commit 전에는 같은 값이다).
	const auto scheduled = slot.Schedule.Begin(volume.Grid, scene, volume.ProbesPerFrame);
	const uint64 framesPerCycle = (counts.Total() + scheduled.UpdateCount - 1u) / std::max<uint32>(scheduled.UpdateCount, 1u);

	// BLAS가 대량 빌드되거나 스트리밍 대기 중일 때 전체 아틀라스를 ClearAll로 비우면 에디트 모드 이동/LOD 전환마다
	// 화면 전체가 검게 깜빡인다. 대신 기존 아틀라스를 유지한 채 일정 프레임 동안만 Hysteresis를 낮춰 부드럽게 재수렴시킨다.
	const auto& rtStats = raytracing.GetLastStats();
	if (rtStats.PendingCasterCount > 0u || rtStats.BottomLevelBuiltThisFrame >= 16u)
	{
		const uint32 targetFrames = static_cast<uint32>(std::min<uint64>(framesPerCycle * 2u, 256u));
		slot.FastConvergeFrames = std::max(slot.FastConvergeFrames, targetFrames);
	}

	ProbeGIUpdateParams params{};
	params.GridOrigin = volume.Grid.Origin;
	params.GridSpacing = volume.Grid.Spacing;
	params.GridCounts = { counts.X, counts.Y, counts.Z };
	params.ProbeCount = counts.Total();
	params.RaysPerProbe = volume.RaysPerProbe;
	params.UpdateCount = scheduled.UpdateCount;
	params.FirstProbe = scheduled.FirstProbe;
	params.FreshCount = scheduled.FreshCount;
	params.InstanceTable = instanceTable;
	const mat3 rotation = ProbeGrid::RandomRayRotation(scheduled.Index);
	params.RayRotation0 = vec4(rotation[0][0], rotation[1][0], rotation[2][0], 0.0f);
	params.RayRotation1 = vec4(rotation[0][1], rotation[1][1], rotation[2][1], 0.0f);
	params.RayRotation2 = vec4(rotation[0][2], rotation[1][2], rotation[2][2], 0.0f);
	params.SkyZenith = env.SkyZenith;
	params.IBLIntensity = env.IBLIntensity;
	params.HasIBLMaps = env.HasIBLMaps ? 1u : 0u;
	// 씬 진입·초기화 직후 첫 3바퀴 또는 BLAS 스트리밍 직후에는 Hysteresis를 낮춰 깜빡임 없이 빠르게 수렴시킨다.
	const bool inWarmup = scheduled.Index < framesPerCycle * 3u || slot.FastConvergeFrames > 0u;
	params.Hysteresis = inWarmup ? glm::min(volume.Hysteresis, 0.5f) : volume.Hysteresis;
	// DDGI처럼 대각선 간격의 1.5배까지만 거리를 기록한다. 그보다 먼 면은 가시성 검사에서 차이가 없다.
	params.MaxProbeDistance = glm::length(volume.Grid.Spacing) * 1.5f;
	params.BlendDistance = volume.BlendDistance;
	params.SampleNormalBias = volume.NormalBias;
	params.SampleViewBias = volume.ViewBias;

	const auto dispatch = [&](const wchar_t* name, Engine::RHIPipeline* pipeline, Engine::RHITexture* output, bool traces,
		Engine::uint32 groupsX, Engine::uint32 groupsY)
		{
			rhi.BeginPassMetrics(positionTargetName + name);
			bool succeeded = Engine::IsSuccess(rhi.BindPipeline(pipeline)) && Engine::IsSuccess(rhi.BindConstantBuffer(&params, sizeof(params), 3));
			if (succeeded && traces)
				succeeded = Engine::IsSuccess(rhi.BindAccelerationStructure(topLevel, RaytracedShadowTLASSlot));
			succeeded = succeeded && Engine::IsSuccess(rhi.BindComputeStorageTexture(output, 0)) &&
				Engine::IsSuccess(rhi.Dispatch(groupsX, groupsY, 1u));
			rhi.EndPassMetrics();
			return succeeded;
		};

	// 0. 새로 시작하면 모든 프로브 칸을 0으로, 프로브 상태를 격자 위치·켠 상태로 비운다(행·스레드 = 프로브 번호).
	if (scheduled.Clear)
	{
		params.ClearAll = 1u;
		if (!dispatch(L"_ProbeGIClear", irradiancePipeline, textures[ProbeGIIrradiance], false, params.ProbeCount, 1u) ||
			!dispatch(L"_ProbeGIClear", distancePipeline, textures[ProbeGIDistance], false, params.ProbeCount, 1u) ||
			!dispatch(L"_ProbeGIClear", relocatePipeline, textures[ProbeGIProbeData], false, (params.ProbeCount + 63u) / 64u, 1u))
			return false;
		params.ClearAll = 0u;
	}

	// 1. 추적. 광선 32개씩 한 그룹, 행마다 프로브 하나. 프로브 위치와 다중 반사에 지난 프레임의 상태·아틀라스를 번호로 읽는다.
	//    번호를 얻을 때 읽기 상태로 바뀌므로 위의 비우기 쓰기도 끝난 뒤 읽는다. 이번 프레임에 비웠으면 닿은 면은 기존 환경광을 쓴다.
	params.ProbeDataTexture = rhi.GetBindlessIndex(textures[ProbeGIProbeData]);
	params.IrradianceTexture = rhi.GetBindlessIndex(textures[ProbeGIIrradiance]);
	params.DistanceTexture = rhi.GetBindlessIndex(textures[ProbeGIDistance]);
	if (params.ProbeDataTexture == Engine::RHI::INVALID_BINDLESS_INDEX)
		return false;
	if (params.DistanceTexture == Engine::RHI::INVALID_BINDLESS_INDEX)
		params.IrradianceTexture = Engine::RHI::INVALID_BINDLESS_INDEX;
	if (!dispatch(L"_ProbeGITracePass", tracePipeline, textures[ProbeGIRayData], true, (params.RaysPerProbe + 31u) / 32u, params.UpdateCount))
		return false;

	// 2. 벽 속 프로브 옮기기·끄기, 3. 섞기. 광선 결과는 번호로 읽는다. 섞기는 프로브 칸 하나가 스레드 그룹 하나다.
	params.RayDataTexture = rhi.GetBindlessIndex(textures[ProbeGIRayData]);
	if (params.RayDataTexture == Engine::RHI::INVALID_BINDLESS_INDEX ||
		!dispatch(L"_ProbeGIRelocatePass", relocatePipeline, textures[ProbeGIProbeData], false, (params.UpdateCount + 63u) / 64u, 1u) ||
		!dispatch(L"_ProbeGIIrradiancePass", irradiancePipeline, textures[ProbeGIIrradiance], false, params.UpdateCount, 1u) ||
		!dispatch(L"_ProbeGIDistancePass", distancePipeline, textures[ProbeGIDistance], false, params.UpdateCount, 1u))
		return false;

	slot.Schedule.Commit();
	if (slot.FastConvergeFrames > 0u)
		--slot.FastConvergeFrames;
	slot.LastUpdatedTime = currentTime;
	slot.LastUpdatedViewID = viewID;
	atlases.Irradiance = textures[ProbeGIIrradiance];
	atlases.Distance = textures[ProbeGIDistance];
	atlases.ProbeData = textures[ProbeGIProbeData];
	return true;
}

Engine::RHIPipeline* Engine::DeferredSceneRenderer::GetRaytracedShadowPipeline()
{
	return GetRaytracingPipeline(RaytracedShadowShaderKey, RaytracedShadowShaderFile, m_RaytracedShadowShaderMissing);
}

Engine::RHIPipeline* Engine::DeferredSceneRenderer::GetRaytracedReflectionPipeline()
{
	return GetRaytracingPipeline(RaytracedReflectionShaderKey, RaytracedReflectionShaderFile, m_RaytracedReflectionShaderMissing);
}

Engine::RHIPipeline* Engine::DeferredSceneRenderer::GetRaytracingPipeline(const wchar_t* shaderKey, const wchar_t* shaderFile, bool& shaderMissing)
{
	Engine::Shader* shader = GetOwnedShader(shaderKey, shaderFile, EShaderType::Compute, shaderMissing);
	if (!shader)
		return nullptr;

	// 셰이더 핫 리로드로 RHI 셰이더가 바뀌어도 맞는 파이프라인을 쓰도록 매번 캐시에서 조회한다.
	RHIPipelineDesc desc{};
	desc.pipelineType = Engine::EPipelineType::Compute;
	desc.computeShader = shader->GetRHIShader();
	return Engine::PipelineManager::Get().GetOrCreatePipeline(desc);
}

Engine::RHITexture* Engine::DeferredSceneRenderer::DispatchRaytracedReflection(Engine::RHI& rhi, Engine::Scene* scene, RenderPassID viewID,
	const std::wstring& positionTargetName, const CameraBuffer& camera, const vec2& jitterNDC, const vec2& previousJitterNDC,
	const RaytracedReflectionInputs& inputs)
{
	if (!scene || !Engine::RaytracingSceneManager::IsCreated())
		return nullptr;

	auto& raytracing = Engine::RaytracingSceneManager::Get();
	Engine::RHIAccelerationStructure* topLevel = raytracing.GetTopLevelAS(scene, viewID);
	Engine::RenderTarget* position = Engine::RenderTargetManager::Get().GetRenderTarget(positionTargetName);
	if (!topLevel || !position || !position->GetTexture())
		return nullptr;

	RaytracedReflectionParams params{};
	params.InstanceTable = raytracing.GetInstanceTableIndex(scene, viewID);
	if (params.InstanceTable == Engine::RHI::INVALID_BINDLESS_INDEX)
		return nullptr;

	const Engine::uint32 width = position->GetWidth();
	const Engine::uint32 height = position->GetHeight();
	struct TargetInfo { const wchar_t* Suffix; Engine::ETextureFormat Format; };
	static constexpr TargetInfo targetInfos[ReflectionTargetCount] = {
		{ L"_ReflectionTrace", Engine::ETextureFormat::R16G16B16A16_FLOAT },        // 비율을 곱한 색, 합성 비율
		{ L"_ReflectionDistance", Engine::ETextureFormat::R16_FLOAT },
		{ L"_ReflectionAccumulated0", Engine::ETextureFormat::R16G16B16A16_FLOAT },
		{ L"_ReflectionAccumulated1", Engine::ETextureFormat::R16G16B16A16_FLOAT },
		{ L"_ReflectionGeometry0", Engine::ETextureFormat::R16G16B16A16_FLOAT },     // 카메라 거리, 법선, 누적 횟수
		{ L"_ReflectionGeometry1", Engine::ETextureFormat::R16G16B16A16_FLOAT },
		{ L"_RaytracedReflection", Engine::ETextureFormat::R16G16B16A16_FLOAT },
	};
	std::array<Engine::RHITexture*, ReflectionTargetCount> textures{};
	for (int index = 0; index < ReflectionTargetCount; ++index)
	{
		Engine::RenderTarget* target = EnsureOwnedTarget(positionTargetName + targetInfos[index].Suffix, targetInfos[index].Format,
			width, height, m_ReflectionTargetNames[index]);
		if (!target)
			return nullptr;
		textures[index] = target->GetTexture();
	}

	Engine::RHIPipeline* tracePipeline = GetRaytracedReflectionPipeline();
	Engine::RHIPipeline* temporalPipeline = GetRaytracingPipeline(ReflectionTemporalShaderKey, ReflectionTemporalShaderFile, m_ReflectionTemporalShaderMissing);
	Engine::RHIPipeline* filterPipeline = GetRaytracingPipeline(ReflectionFilterShaderKey, ReflectionFilterShaderFile, m_ReflectionFilterShaderMissing);
	if (!tracePipeline || !temporalPipeline || !filterPipeline)
		return nullptr;

	const auto frame = m_ReflectionHistory.Begin(camera, scene, width, height);
	const auto dispatch = [&](const wchar_t* name, Engine::RHIPipeline* pipeline, const auto& constants, std::initializer_list<Engine::RHITexture*> outputs, bool traces)
		{
			rhi.BeginPassMetrics(positionTargetName + name);
			bool succeeded = Engine::IsSuccess(rhi.BindPipeline(pipeline)) && Engine::IsSuccess(rhi.BindConstantBuffer(&constants, sizeof(constants), 3));
			if (succeeded && traces)
				succeeded = Engine::IsSuccess(rhi.BindAccelerationStructure(topLevel, RaytracedShadowTLASSlot));
			Engine::uint32 slot = 0;
			for (auto* output : outputs)
				succeeded = succeeded && Engine::IsSuccess(rhi.BindComputeStorageTexture(output, slot++));
			succeeded = succeeded && Engine::IsSuccess(rhi.Dispatch((width + 7u) / 8u, (height + 7u) / 8u, 1u));
			rhi.EndPassMetrics();
			return succeeded;
		};

	// 1. 추적
	params.SunLight = inputs.SunLight;
	params.SkyZenith = inputs.SkyZenith;
	params.IBLIntensity = inputs.IBLIntensity;
	params.HasIBLMaps = inputs.HasIBLMaps ? 1u : 0u;
	params.PixelSpread = 2.0f / (glm::max(std::abs(camera.projMatrix[1][1]), 0.1f) * static_cast<Engine::f32>(glm::max(height, 1u)));
	params.FrameIndex = frame.FrameIndex;
	if (inputs.ProbeGI && inputs.ProbeAtlases.Irradiance && inputs.ProbeAtlases.Distance && inputs.ProbeAtlases.ProbeData)
	{
		const Engine::uint32 irrIdx = rhi.GetBindlessIndex(inputs.ProbeAtlases.Irradiance);
		const Engine::uint32 distIdx = rhi.GetBindlessIndex(inputs.ProbeAtlases.Distance);
		const Engine::uint32 dataIdx = rhi.GetBindlessIndex(inputs.ProbeAtlases.ProbeData);
		if (irrIdx != Engine::RHI::INVALID_BINDLESS_INDEX &&
			distIdx != Engine::RHI::INVALID_BINDLESS_INDEX &&
			dataIdx != Engine::RHI::INVALID_BINDLESS_INDEX)
		{
			const ProbeGrid::GridDesc& grid = inputs.ProbeGI->Grid;
			params.ProbeGridOrigin = grid.Origin;
			params.ProbeGIEnabled = 1u;
			params.ProbeGridSpacing = grid.Spacing;
			params.ProbeGIIntensity = inputs.ProbeGI->Intensity;
			params.ProbeGridCounts = { grid.Counts.X, grid.Counts.Y, grid.Counts.Z };
			params.ProbeGIBlendDistance = inputs.ProbeGI->BlendDistance;
			params.ProbeGINormalBias = inputs.ProbeGI->NormalBias;
			params.ProbeGIViewBias = inputs.ProbeGI->ViewBias;
			params.ProbeIrradianceTexture = irrIdx;
			params.ProbeDistanceTexture = distIdx;
			params.ProbeDataTexture = dataIdx;
		}
	}
	if (!dispatch(L"_ReflectionTracePass", tracePipeline, params, { textures[ReflectionTrace], textures[ReflectionDistance] }, true))
		return nullptr;

	// 2. 시간 누적. 앞 패스가 쓴 텍스처의 번호를 얻을 때 읽기 상태로 바뀐다.
	Engine::RHITexture* accumulated = textures[ReflectionAccumulated0 + frame.WriteIndex];
	Engine::RHITexture* geometry = textures[ReflectionGeometry0 + frame.WriteIndex];
	ReflectionDenoiseParams denoise{};
	denoise.PrevViewProjection = ApplyTemporalJitter(frame.PrevViewProjection, frame.CameraMoved ? previousJitterNDC : jitterNDC);
	denoise.PrevCameraPosition = frame.PrevCameraPosition;
	denoise.HistoryState = !frame.Valid ? 0u : (frame.CameraMoved ? 1u : 2u);
	denoise.FrameIndex = frame.FrameIndex;
	denoise.InputTexture = rhi.GetBindlessIndex(textures[ReflectionTrace]);
	denoise.HitDistanceTexture = rhi.GetBindlessIndex(textures[ReflectionDistance]);
	denoise.HistoryTexture = rhi.GetBindlessIndex(textures[ReflectionAccumulated0 + frame.ReadIndex]);
	denoise.GeometryTexture = rhi.GetBindlessIndex(textures[ReflectionGeometry0 + frame.ReadIndex]);
	// TAA가 켜져 있으면 모션 벡터 패스가 조명 앞에서 이번 프레임의 이동량을 이미 그렸다. 얻지 못하면 카메라 이동만 반영한다.
	if (m_TemporalAAActive && !m_TemporalTargetNames[TemporalMotion].empty())
	{
		const Engine::RenderTarget* motion = Engine::RenderTargetManager::Get().GetRenderTarget(m_TemporalTargetNames[TemporalMotion]);
		if (motion && motion->GetTexture())
			denoise.MotionTexture = rhi.GetBindlessIndex(motion->GetTexture());
	}
	for (const Engine::uint32 index : { denoise.InputTexture, denoise.HitDistanceTexture, denoise.HistoryTexture, denoise.GeometryTexture })
	{
		if (index == Engine::RHI::INVALID_BINDLESS_INDEX)
			return nullptr;
	}
	if (!dispatch(L"_ReflectionTemporalPass", temporalPipeline, denoise, { accumulated, geometry }, false))
		return nullptr;

	// 3. 공간 필터. 결과를 누적에 되먹이지 않아 시간이 지나도 더 번지지 않는다.
	denoise.InputTexture = rhi.GetBindlessIndex(accumulated);
	denoise.GeometryTexture = rhi.GetBindlessIndex(geometry);
	if (denoise.InputTexture == Engine::RHI::INVALID_BINDLESS_INDEX || denoise.GeometryTexture == Engine::RHI::INVALID_BINDLESS_INDEX ||
		!dispatch(L"_ReflectionFilterPass", filterPipeline, denoise, { textures[ReflectionFiltered] }, false))
		return nullptr;

	m_ReflectionHistory.Commit();
	return textures[ReflectionFiltered];
}

Engine::RHITexture* Engine::DeferredSceneRenderer::DispatchWaterRaytracedReflection(Engine::RHI& rhi, Engine::Scene* scene, RenderPassID viewID,
	const std::wstring& positionTargetName, const CameraBuffer& camera, const RaytracedReflectionInputs& inputs)
{
	if (!scene || !Engine::RaytracingSceneManager::IsCreated())
		return nullptr;

	auto& raytracing = Engine::RaytracingSceneManager::Get();
	Engine::RHIAccelerationStructure* topLevel = raytracing.GetTopLevelAS(scene, viewID);
	Engine::RenderTarget* position = Engine::RenderTargetManager::Get().GetRenderTarget(positionTargetName);
	if (!topLevel || !position || !position->GetTexture())
		return nullptr;

	const Engine::uint32 instanceTable = raytracing.GetInstanceTableIndex(scene, viewID);
	if (instanceTable == Engine::RHI::INVALID_BINDLESS_INDEX)
		return nullptr;

	Engine::RHIPipeline* waterTracePipeline = GetRaytracingPipeline(
		WaterRaytracedReflectionShaderKey, WaterRaytracedReflectionShaderFile, m_WaterRaytracedReflectionShaderMissing);
	if (!waterTracePipeline)
		return nullptr;

	const Engine::uint32 rtWidth = (std::max)(1u, position->GetWidth() / 2u);
	const Engine::uint32 rtHeight = (std::max)(1u, position->GetHeight() / 2u);
	Engine::RenderTarget* target = EnsureOwnedTarget(positionTargetName + L"_WaterRaytracedReflection",
		Engine::ETextureFormat::R16G16B16A16_FLOAT, rtWidth, rtHeight, m_WaterReflectionTargetName);
	if (!target || !target->GetTexture())
		return nullptr;

	RaytracedReflectionParams params{};
	params.InstanceTable = instanceTable;
	params.SunLight = inputs.SunLight;
	params.SkyZenith = inputs.SkyZenith;
	params.IBLIntensity = inputs.IBLIntensity;
	params.HasIBLMaps = inputs.HasIBLMaps ? 1u : 0u;
	params.PixelSpread = 2.0f / (glm::max(std::abs(camera.projMatrix[1][1]), 0.1f) * static_cast<Engine::f32>(rtHeight));
	params.FrameIndex = 0u;
	if (inputs.ProbeGI && inputs.ProbeAtlases.Irradiance && inputs.ProbeAtlases.Distance && inputs.ProbeAtlases.ProbeData)
	{
		const Engine::uint32 irrIdx = rhi.GetBindlessIndex(inputs.ProbeAtlases.Irradiance);
		const Engine::uint32 distIdx = rhi.GetBindlessIndex(inputs.ProbeAtlases.Distance);
		const Engine::uint32 dataIdx = rhi.GetBindlessIndex(inputs.ProbeAtlases.ProbeData);
		if (irrIdx != Engine::RHI::INVALID_BINDLESS_INDEX &&
			distIdx != Engine::RHI::INVALID_BINDLESS_INDEX &&
			dataIdx != Engine::RHI::INVALID_BINDLESS_INDEX)
		{
			const ProbeGrid::GridDesc& grid = inputs.ProbeGI->Grid;
			params.ProbeGridOrigin = grid.Origin;
			params.ProbeGIEnabled = 1u;
			params.ProbeGridSpacing = grid.Spacing;
			params.ProbeGIIntensity = inputs.ProbeGI->Intensity;
			params.ProbeGridCounts = { grid.Counts.X, grid.Counts.Y, grid.Counts.Z };
			params.ProbeGIBlendDistance = inputs.ProbeGI->BlendDistance;
			params.ProbeGINormalBias = inputs.ProbeGI->NormalBias;
			params.ProbeGIViewBias = inputs.ProbeGI->ViewBias;
			params.ProbeIrradianceTexture = irrIdx;
			params.ProbeDistanceTexture = distIdx;
			params.ProbeDataTexture = dataIdx;
		}
	}

	rhi.BeginPassMetrics(positionTargetName + L"_WaterRaytracedReflection");
	const bool succeeded =
		Engine::IsSuccess(rhi.BindPipeline(waterTracePipeline)) &&
		Engine::IsSuccess(rhi.BindConstantBuffer(&params, sizeof(params), 3)) &&
		Engine::IsSuccess(rhi.BindAccelerationStructure(topLevel, RaytracedShadowTLASSlot)) &&
		Engine::IsSuccess(rhi.BindComputeStorageTexture(target->GetTexture(), 0)) &&
		Engine::IsSuccess(rhi.Dispatch((rtWidth + 7u) / 8u, (rtHeight + 7u) / 8u, 1u)) &&
		Engine::IsSuccess(rhi.ResourceBarrierUAV(target->GetTexture()));
	rhi.BindComputeStorageTexture(nullptr, 0);
	rhi.EndPassMetrics();
	return succeeded ? target->GetTexture() : nullptr;
}

Engine::RHITexture* Engine::DeferredSceneRenderer::DispatchAmbientOcclusion(Engine::RHI& rhi, Engine::Scene* scene, RenderPassID viewID,
	const std::wstring& positionTargetName, const CameraBuffer& camera, const CameraBuffer& sceneCamera, EAmbientOcclusionMode mode,
	const vec2& previousJitterNDC)
{
	using namespace Engine::DeferredSceneInputs;
	Engine::RenderTarget* position = Engine::RenderTargetManager::Get().GetRenderTarget(positionTargetName);
	if (!scene || !position || !position->GetTexture())
		return nullptr;

	// TLAS 빌드에 실패했거나 셰이더가 없으면 이번 프레임은 화면 공간으로 계산한다.
	Engine::RHIAccelerationStructure* topLevel = nullptr;
	Engine::RHIPipeline* raytracedPipeline = nullptr;
	if (mode == EAmbientOcclusionMode::Raytraced)
	{
		topLevel = Engine::RaytracingSceneManager::IsCreated() ? Engine::RaytracingSceneManager::Get().GetTopLevelAS(scene, viewID) : nullptr;
		raytracedPipeline = topLevel ? GetRaytracingPipeline(RaytracedAOShaderKey, RaytracedAOShaderFile, m_RaytracedAOShaderMissing) : nullptr;
		if (!raytracedPipeline)
			mode = EAmbientOcclusionMode::ScreenSpace;
	}
	const bool raytraced = mode == EAmbientOcclusionMode::Raytraced;
	Engine::RHIPipeline* occlusionPipeline = raytraced ? raytracedPipeline :
		GetRaytracingPipeline(ScreenSpaceAOShaderKey, ScreenSpaceAOShaderFile, m_ScreenSpaceAOShaderMissing);
	Engine::RHIPipeline* temporalPipeline = GetRaytracingPipeline(AmbientOcclusionTemporalShaderKey, AmbientOcclusionTemporalShaderFile, m_AmbientOcclusionTemporalShaderMissing);
	if (!occlusionPipeline || !temporalPipeline)
		return nullptr;

	const Engine::uint32 width = position->GetWidth();
	const Engine::uint32 height = position->GetHeight();
	struct TargetInfo { const wchar_t* Suffix; Engine::ETextureFormat Format; };
	static constexpr TargetInfo targetInfos[AmbientOcclusionTargetCount] = {
		{ L"_AmbientOcclusionRaw", Engine::ETextureFormat::R32_FLOAT },               // 이번 프레임 가시성
		{ L"_AmbientOcclusion0", Engine::ETextureFormat::R16G16B16A16_FLOAT },        // 가시성, 카메라 거리, 누적 횟수
		{ L"_AmbientOcclusion1", Engine::ETextureFormat::R16G16B16A16_FLOAT },
	};
	std::array<Engine::RHITexture*, AmbientOcclusionTargetCount> textures{};
	for (int index = 0; index < AmbientOcclusionTargetCount; ++index)
	{
		Engine::RenderTarget* target = EnsureOwnedTarget(positionTargetName + targetInfos[index].Suffix, targetInfos[index].Format,
			width, height, m_AmbientOcclusionTargetNames[index]);
		if (!target)
			return nullptr;
		textures[index] = target->GetTexture();
	}

	// 방식이 바뀌면 노이즈 성질이 달라 이전 결과를 이어 쓰지 않는다.
	if (m_AmbientOcclusionHistoryPath != mode)
		m_AmbientOcclusionHistory.Reset();
	m_AmbientOcclusionHistoryPath = mode;
	m_AmbientOcclusionActive = mode;
	const auto frame = m_AmbientOcclusionHistory.Begin(camera, scene, width, height);

	// 화면 방향과 반경은 G-Buffer를 그린 카메라 기준이다(지터는 방향과 크기를 바꾸지 않는다).
	const ScreenAxes axes = GetScreenAxes(sceneCamera.viewMatrix, sceneCamera.projMatrix);
	AmbientOcclusionParams params{};
	// 정지 카메라에서 지터 차이(PrevJitter - CurrJitter)로 이력이 매 프레임 쌍선형 희석되지 않도록 현재 지터 투영을 그대로 쓴다.
	params.PrevViewProjection = frame.CameraMoved ? frame.PrevViewProjection : sceneCamera.viewProjMatrix;
	params.CameraPosition = sceneCamera.cameraPosition;
	params.Radius = raytraced ? RaytracedAORadius : ScreenSpaceAORadius;
	params.ScreenRight = axes.Right;
	params.PixelsPerMeter = PixelsPerMeterAtUnitDistance(sceneCamera.projMatrix, height);
	params.ScreenUp = axes.Up;
	params.MaxRadiusPixels = glm::max(ScreenSpaceAOMaxRadiusFraction * static_cast<f32>(height), 8.0f);
	params.PrevCameraPosition = frame.PrevCameraPosition;
	params.Power = raytraced ? 1.0f : ScreenSpaceAOPower;
	params.PrevJitterUV = frame.CameraMoved ? NDCOffsetToUV(previousJitterNDC) : vec2(0.0f);
	params.FrameIndex = frame.FrameIndex;
	params.HistoryValid = frame.Valid ? 1u : 0u;
	params.RayCount = RaytracedAORayCount;
	params.MaxHistory = raytraced ? RaytracedAOMaxHistory : ScreenSpaceAOMaxHistory;
	if (raytraced && rhi.GetCapabilities().SupportsBindlessResources)
		params.InstanceTable = Engine::RaytracingSceneManager::Get().GetInstanceTableIndex(scene, viewID);
	Engine::RHITexture* motionTexture = nullptr;
	if (m_TemporalAAActive && !m_TemporalTargetNames[TemporalMotion].empty())
	{
		if (const Engine::RenderTarget* motion = Engine::RenderTargetManager::Get().GetRenderTarget(m_TemporalTargetNames[TemporalMotion]))
			motionTexture = motion->GetTexture();
	}

	// 1. 이번 프레임 값
	rhi.BeginPassMetrics(positionTargetName + (raytraced ? L"_RaytracedAOPass" : L"_ScreenSpaceAOPass"));
	bool succeeded = Engine::IsSuccess(rhi.BindPipeline(occlusionPipeline)) && Engine::IsSuccess(rhi.BindConstantBuffer(&params, sizeof(params), 3));
	if (succeeded && raytraced)
		succeeded = Engine::IsSuccess(rhi.BindAccelerationStructure(topLevel, RaytracedShadowTLASSlot));
	succeeded = succeeded && Engine::IsSuccess(rhi.BindComputeStorageTexture(textures[AmbientOcclusionRaw], 0)) &&
		Engine::IsSuccess(rhi.Dispatch((width + 7u) / 8u, (height + 7u) / 8u, 1u));
	rhi.EndPassMetrics();
	if (!succeeded)
		return nullptr;

	// 2. 공간 필터와 시간 누적. 입력은 t14·t15(모션이 있으면 t19)로 읽고 다음 Compute 전에 비운다.
	Engine::RHITexture* history = textures[AmbientOcclusionHistory0 + frame.ReadIndex];
	Engine::RHITexture* accumulated = textures[AmbientOcclusionHistory0 + frame.WriteIndex];
	if (motionTexture && Engine::IsSuccess(rhi.BindTexture(motionTexture, AmbientOcclusionMotionSlot)))
		params.HasMotionVector = 1u;
	rhi.BeginPassMetrics(positionTargetName + L"_AmbientOcclusionTemporalPass");
	succeeded = Engine::IsSuccess(rhi.BindPipeline(temporalPipeline)) && Engine::IsSuccess(rhi.BindConstantBuffer(&params, sizeof(params), 3)) &&
		Engine::IsSuccess(rhi.BindTexture(textures[AmbientOcclusionRaw], AmbientOcclusionRawSlot)) &&
		Engine::IsSuccess(rhi.BindTexture(history, AmbientOcclusionHistorySlot)) &&
		Engine::IsSuccess(rhi.BindComputeStorageTexture(accumulated, 0)) &&
		Engine::IsSuccess(rhi.Dispatch((width + 7u) / 8u, (height + 7u) / 8u, 1u));
	rhi.EndPassMetrics();
	(void)rhi.BindTexture(nullptr, AmbientOcclusionRawSlot);
	(void)rhi.BindTexture(nullptr, AmbientOcclusionHistorySlot);
	if (params.HasMotionVector != 0u)
		(void)rhi.BindTexture(nullptr, AmbientOcclusionMotionSlot);
	if (!succeeded)
		return nullptr;

	m_AmbientOcclusionHistory.Commit();
	return accumulated;
}

Engine::RHITexture* Engine::DeferredSceneRenderer::DispatchRaytracedShadowMask(Engine::RHI& rhi, Engine::Scene* scene,
	RenderPassID viewID, const std::wstring& positionTargetName, const CameraBuffer& camera, const vec2& jitterNDC,
	const vec2& previousJitterNDC, const RaytracedShadowAssignment& lights, bool denoise)
{
	if (!scene || !Engine::RaytracingSceneManager::IsCreated())
		return nullptr;

	Engine::RHIAccelerationStructure* topLevel = Engine::RaytracingSceneManager::Get().GetTopLevelAS(scene, viewID);
	Engine::RenderTarget* position = Engine::RenderTargetManager::Get().GetRenderTarget(positionTargetName);
	if (!topLevel || !position || !position->GetTexture())
		return nullptr;

	const Engine::uint32 width = position->GetWidth();
	const Engine::uint32 height = position->GetHeight();
	Engine::RenderTarget* mask = EnsureOwnedTarget(positionTargetName + L"_RaytracedShadowMask",
		Engine::ETextureFormat::R8G8B8A8_UNORM, width, height, m_RaytracedShadowMaskName); // 광원 최대 4개의 가시성을 채널마다 담는다.
	Engine::RHIPipeline* pipeline = GetRaytracedShadowPipeline();
	if (!mask || !pipeline)
		return nullptr;

	const auto dispatch = [&](const wchar_t* name, Engine::RHIPipeline* computePipeline, const void* constants, Engine::uint32 constantSize,
		std::initializer_list<Engine::RHITexture*> outputs, bool traces)
		{
			rhi.BeginPassMetrics(positionTargetName + name);
			bool succeeded = Engine::IsSuccess(rhi.BindPipeline(computePipeline)) && Engine::IsSuccess(rhi.BindConstantBuffer(constants, constantSize, 3));
			if (succeeded && traces)
				succeeded = Engine::IsSuccess(rhi.BindAccelerationStructure(topLevel, RaytracedShadowTLASSlot));
			Engine::uint32 slot = 0;
			for (auto* output : outputs)
				succeeded = succeeded && Engine::IsSuccess(rhi.BindComputeStorageTexture(output, slot++));
			succeeded = succeeded && Engine::IsSuccess(rhi.Dispatch((width + 7u) / 8u, (height + 7u) / 8u, 1u));
			rhi.EndPassMetrics();
			return succeeded;
		};

	// 누적에 쓸 타깃과 셰이더. 하나라도 없으면 한 표본의 결과를 그대로 쓴다.
	struct TargetInfo { const wchar_t* Suffix; Engine::ETextureFormat Format; };
	static constexpr TargetInfo targetInfos[ShadowTargetCount] = {
		{ L"_RaytracedShadowTrace", Engine::ETextureFormat::R8G8B8A8_UNORM },
		{ L"_RaytracedShadowPenumbra", Engine::ETextureFormat::R16G16B16A16_FLOAT },          // 채널별 반그림자 반지름(m)
		{ L"_RaytracedShadowAccumulated0", Engine::ETextureFormat::R16G16B16A16_FLOAT },
		{ L"_RaytracedShadowAccumulated1", Engine::ETextureFormat::R16G16B16A16_FLOAT },
		{ L"_RaytracedShadowPenumbraHistory0", Engine::ETextureFormat::R16G16B16A16_FLOAT },
		{ L"_RaytracedShadowPenumbraHistory1", Engine::ETextureFormat::R16G16B16A16_FLOAT },
		{ L"_RaytracedShadowGeometry0", Engine::ETextureFormat::R16G16B16A16_FLOAT },          // 카메라 거리, 법선, 누적 횟수
		{ L"_RaytracedShadowGeometry1", Engine::ETextureFormat::R16G16B16A16_FLOAT },
	};
	std::array<Engine::RHITexture*, ShadowTargetCount> textures{};
	Engine::RHIPipeline* temporalPipeline = nullptr;
	Engine::RHIPipeline* filterPipeline = nullptr;
	if (denoise)
	{
		temporalPipeline = GetRaytracingPipeline(ShadowTemporalShaderKey, ShadowTemporalShaderFile, m_ShadowTemporalShaderMissing);
		filterPipeline = GetRaytracingPipeline(ShadowFilterShaderKey, ShadowFilterShaderFile, m_ShadowFilterShaderMissing);
		denoise = temporalPipeline && filterPipeline;
		for (int index = 0; denoise && index < ShadowTargetCount; ++index)
		{
			Engine::RenderTarget* target = EnsureOwnedTarget(positionTargetName + targetInfos[index].Suffix, targetInfos[index].Format,
				width, height, m_ShadowTargetNames[index]);
			textures[index] = target ? target->GetTexture() : nullptr;
			denoise = textures[index] != nullptr;
		}
	}

	RaytracedShadowParams params{};
	params.Lights = lights.Lights;
	if (rhi.GetCapabilities().SupportsBindlessResources)
		params.InstanceTable = Engine::RaytracingSceneManager::Get().GetInstanceTableIndex(scene, viewID);
	if (!denoise)
	{
		m_ShadowHistory.Reset();
		return dispatch(L"_RaytracedShadowTracePass", pipeline, &params, sizeof(params), { mask->GetTexture() }, true) ? mask->GetTexture() : nullptr;
	}

	if (lights.Lights != m_ShadowHistoryLights.Lights)
	{
		m_ShadowHistory.Reset();
		m_ShadowHistoryLights = lights;
	}
	const auto frame = m_ShadowHistory.Begin(camera, scene, width, height);

	// 1. 추적. 광원 원판의 표본을 프레임마다 바꾼다.
	params.FrameIndex = frame.FrameIndex;
	params.WritePenumbra = 1u;
	if (!dispatch(L"_RaytracedShadowTracePass", pipeline, &params, sizeof(params), { textures[ShadowTrace], textures[ShadowPenumbra] }, true))
		return nullptr;

	// 2. 시간 누적. 앞 패스가 쓴 텍스처의 번호를 얻을 때 읽기 상태로 바뀐다.
	RaytracedShadowDenoiseParams denoiseParams{};
	denoiseParams.PrevViewProjection = ApplyTemporalJitter(frame.PrevViewProjection, frame.CameraMoved ? previousJitterNDC : jitterNDC);
	denoiseParams.PrevCameraPosition = frame.PrevCameraPosition;
	denoiseParams.HistoryState = !frame.Valid ? 0u : (frame.CameraMoved ? 1u : 2u);
	denoiseParams.Lights = lights.Lights;
	// 픽셀 하나의 월드 크기. 원근 투영은 카메라 거리에 비례하고 직교 투영은 일정하다.
	const Engine::f32 pixelSpread = 2.0f / (glm::max(std::abs(camera.projMatrix[1][1]), 1e-4f) * static_cast<Engine::f32>(glm::max(height, 1u)));
	const bool orthographic = std::abs(camera.projMatrix[3][3] - 1.0f) < 1e-4f;
	denoiseParams.PixelSizeConstant = orthographic ? pixelSpread : 0.0f;
	denoiseParams.PixelSizePerMeter = orthographic ? 0.0f : pixelSpread;
	denoiseParams.InputTexture = rhi.GetBindlessIndex(textures[ShadowTrace]);
	denoiseParams.PenumbraTexture = rhi.GetBindlessIndex(textures[ShadowPenumbra]);
	denoiseParams.HistoryTexture = rhi.GetBindlessIndex(textures[ShadowAccumulated0 + frame.ReadIndex]);
	denoiseParams.PenumbraHistoryTexture = rhi.GetBindlessIndex(textures[ShadowPenumbraHistory0 + frame.ReadIndex]);
	denoiseParams.GeometryTexture = rhi.GetBindlessIndex(textures[ShadowGeometry0 + frame.ReadIndex]);
	if (m_TemporalAAActive && !m_TemporalTargetNames[TemporalMotion].empty())
	{
		const Engine::RenderTarget* motion = Engine::RenderTargetManager::Get().GetRenderTarget(m_TemporalTargetNames[TemporalMotion]);
		if (motion && motion->GetTexture())
			denoiseParams.MotionTexture = rhi.GetBindlessIndex(motion->GetTexture());
	}
	for (const Engine::uint32 index : { denoiseParams.InputTexture, denoiseParams.PenumbraTexture, denoiseParams.HistoryTexture,
		denoiseParams.PenumbraHistoryTexture, denoiseParams.GeometryTexture })
	{
		if (index == Engine::RHI::INVALID_BINDLESS_INDEX)
			return nullptr;
	}
	Engine::RHITexture* accumulated = textures[ShadowAccumulated0 + frame.WriteIndex];
	Engine::RHITexture* penumbra = textures[ShadowPenumbraHistory0 + frame.WriteIndex];
	Engine::RHITexture* geometry = textures[ShadowGeometry0 + frame.WriteIndex];
	if (!dispatch(L"_RaytracedShadowTemporalPass", temporalPipeline, &denoiseParams, sizeof(denoiseParams), { accumulated, penumbra, geometry }, false))
		return nullptr;

	// 3. 공간 필터. 결과를 누적에 되먹이지 않아 시간이 지나도 더 번지지 않는다.
	denoiseParams.InputTexture = rhi.GetBindlessIndex(accumulated);
	denoiseParams.PenumbraTexture = rhi.GetBindlessIndex(penumbra);
	denoiseParams.GeometryTexture = rhi.GetBindlessIndex(geometry);
	if (denoiseParams.InputTexture == Engine::RHI::INVALID_BINDLESS_INDEX || denoiseParams.PenumbraTexture == Engine::RHI::INVALID_BINDLESS_INDEX ||
		denoiseParams.GeometryTexture == Engine::RHI::INVALID_BINDLESS_INDEX ||
		!dispatch(L"_RaytracedShadowFilterPass", filterPipeline, &denoiseParams, sizeof(denoiseParams), { mask->GetTexture() }, false))
		return nullptr;

	m_ShadowHistory.Commit();
	return mask->GetTexture();
}
