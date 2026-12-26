#pragma once

#include "AmbientOcclusion.h"
#include "CameraBuffer.h"
#include "DecalProjection.h"
#include "RenderPassTypes.h"
#include "RenderTargetTypes.h"
#include "RHITextureTypes.h"
#include "RaytracedShadowSettings.h"
#include "SceneEnvironment.h"
#include "MotionHistory.h"
#include "ProbeGrid.h"
#include "ShaderReflection.h"
#include "ShadowLightAssignment.h"
#include "TemporalHistory.h"
#include "TemporalUpscaling.h"
#include "OceanFFTSolver.h"
#include "ParticleFluidSimulationManager.h"
#include "ReSTIRManager.h"
#include "RiverFlowFieldBaker.h"
#include "ShallowWater2DSolver.h"
#include "VirtualShadowMapManager.h"
#include "VisibilityBufferRenderer.h"
#include "VolumetricCloudComponent.h"
#include "WaterSplashSystem.h"
#include <atomic>
#include <memory>
#include <array>

BEGIN(Engine)

class RHIBuffer;
class RHI;
class RHISampler;
class RHITexture;
class RHIPipeline;
class RenderPass;
class Scene;
struct SkyAtmosphereData;
struct SceneEnvironment;

// 이번 프레임에 쓰는 프로브 GI 볼륨(ProbeGIVolumeComponent에서 범위를 자른 값)
struct ProbeGIVolumeData
{
	ProbeGrid::GridDesc Grid{};
	uint64 VolumeKey = 0u;
	uint32 RaysPerProbe = 128u;
	int32 ProbesPerFrame = 512;
	f32 Hysteresis = 0.97f;
	f32 Intensity = 1.0f;
	f32 BlendDistance = 1.0f;
	f32 NormalBias = 0.05f;
	f32 ViewBias = 0.15f;
};

// 이번 프레임에 갱신한 프로브 GI 텍스처. 조명 패스가 읽는다.
struct ProbeGIAtlases
{
	class RHITexture* Irradiance = nullptr;
	class RHITexture* Distance = nullptr;
	class RHITexture* ProbeData = nullptr; // rgb 벽 속에서 옮긴 거리, a 사용 여부
};

// 반사가 닿은 면의 밝기를 정하는 값
struct RaytracedReflectionInputs
{
	uint32 SunLight = INVALID_SHADOW_LIGHT;
	vec3 SkyZenith{ 0.0f };
	f32 IBLIntensity = 1.0f;
	bool HasIBLMaps = false;
	const ProbeGIVolumeData* ProbeGI = nullptr;
	ProbeGIAtlases ProbeAtlases{};
};

struct DeferredScenePassBindings
{
	RenderPassID DirectionalShadow;
	RenderPassID PointShadow;
	RenderPassID Geometry;
	RenderPassID Lighting;
	RenderPassID ForwardOpaque;
	RenderPassID ForwardTransparent;
	const std::array<std::wstring, 7>& LightingInputs;
	const std::wstring& PointShadowInput;
	bool AcceptSceneMeshes = true;
};

class ENGINE_API DeferredSceneRenderer
{
public:
	DeferredSceneRenderer() = default;
	~DeferredSceneRenderer();
	DeferredSceneRenderer(const DeferredSceneRenderer&) = delete;
	DeferredSceneRenderer& operator=(const DeferredSceneRenderer&) = delete;

	bool Initialize();
	void Free();
	// 씬 전환 시 포인터 재사용(ABA)과 무관하게 모든 시간 누적·모션·GI·환경 캐시를 강제 초기화한다.
	void ResetSceneTemporalState();
	static void ResetAllForSceneSwitch();
	void Submit(const CameraBuffer& camera, Scene* scene, const DeferredScenePassBindings& passes);

	void SetRaytracedShadowOverrides(const RaytracedShadowOverrides& overrides) { m_RaytracedShadowOverrides = overrides; }
	// 마지막 Submit에서 조명·설정·장치 지원을 모두 반영해 레이트레이싱 그림자를 요청했는지
	bool IsRaytracedShadowActive() const { return m_RaytracedShadowActive; }
	// 반사는 조명 설정이 없으므로 기본이 꺼짐이고 프로젝트 → 그래픽 → 뷰포트 순서로 덮어쓴다.
	void SetRaytracedReflectionOverrides(const RaytracedShadowOverrides& overrides) { m_RaytracedReflectionOverrides = overrides; }
	bool IsRaytracedReflectionActive() const { return m_RaytracedReflectionActive; }
	// 시간 누적 안티앨리어싱도 기본이 꺼짐이고 같은 순서로 덮어쓴다.
	void SetTemporalAAEnabled(bool enabled) { m_TemporalAAEnabled = enabled; }
	bool IsTemporalAAActive() const { return m_TemporalAAActive; }
	void SetUpscalingDisplaySize(uint32 displayWidth, uint32 displayHeight)
	{
		m_UpscalingDisplayWidth = displayWidth;
		m_UpscalingDisplayHeight = displayHeight;
	}
	void SetUpscalingDisplayWidth(uint32 displayWidth) { m_UpscalingDisplayWidth = displayWidth; }
	void SetUpscalingSharpness(f32 sharpness) { m_UpscalingSharpness = sharpness; }
	void SetUpscalerBackend(EUpscalerBackend backend) { m_UpscalerBackend = backend; }
	[[nodiscard]] EUpscalerBackend GetUpscalerBackend() const { return m_UpscalerBackend; }
	[[nodiscard]] bool IsFSRActive() const { return m_FSRActive; }
	[[nodiscard]] bool HasUpscaledOutput() const { return m_UpscaledOutputActive; }
	[[nodiscard]] const std::wstring& GetFSROutputRTName() const { return m_FSROutputRTName; }
	// 프로브 GI도 기본이 꺼짐이고 같은 순서로 덮어쓴다. 켜져 있어도 활성 ProbeGIVolumeComponent가 없거나 장치가 반사를 지원하지 않으면 쓰지 않는다.
	// 프로브를 광선으로 갱신해 아틀라스(렌더 타깃 목록의 <위치 타깃>_ProbeGIIrradiance·_ProbeGIDistance)에 쓰고,
	// 조명 패스가 볼륨 안의 확산 환경광을 프로브 조도로 바꾼다.
	void SetProbeGIOverrides(const RaytracedShadowOverrides& overrides) { m_ProbeGIOverrides = overrides; }
	bool IsProbeGIActive() const { return m_ProbeGIActive; }
	// 켜면 프로브 GI를 쓰는 동안 간접 확산광만 출력한다(뷰포트 확인용, 저장하지 않음).
	void SetProbeGIDebugView(bool enabled) { m_ProbeGIDebugView = enabled; }
	bool IsProbeGIDebugView() const { return m_ProbeGIDebugView; }
	// 이번 프레임 깊이 타깃의 지터(NDC). 후처리 뒤에 깊이를 비교하는 오버레이가 같은 화면 위치의 깊이를 계산할 때 쓴다. TAA를 쓰지 않으면 0이다.
	vec2 GetTemporalJitterNDC() const { return m_TemporalJitterNDC; }
	// 앰비언트 오클루전도 기본이 꺼짐이고 같은 순서로 덮어쓴다. 레이트레이싱을 쓸 수 없으면 화면 공간으로 되돌린다.
	void SetAmbientOcclusionOverrides(const AmbientOcclusionOverrides& overrides) { m_AmbientOcclusionOverrides = overrides; }
	// 마지막으로 실행한 방식(Off, ScreenSpace, Raytraced)
	EAmbientOcclusionMode GetActiveAmbientOcclusion() const { return m_AmbientOcclusionActive; }
	// 디스토션 V2 오프셋 기록 패스 ID (아직 생성되지 않았으면 INVALID_PASS_ID)
	RenderPassID GetDistortionWritePassID() const { return m_DistortionWritePassID; }
	// 켜면 다음 Submit부터 가장 앞 반투명 표면의 시선 거리를 R32_FLOAT 타깃에 기록한다(피사계 심도가 읽는다). 정적 반투명 메시만 대상이다.
	void SetTranslucentDepthEnabled(bool enabled);
	// 마지막 Submit에서 기록했으면 타깃 이름, 아니면 빈 문자열
	const std::wstring& GetTranslucentDepthRTName() const;
	// 조명 패스가 렌더 스레드에서 매 프레임 채우는 물 조명 값. 대기 후처리(수중 시점)가 같은 프레임에 읽는다.
	const WaterViewBinding* GetWaterViewBinding() const { return &m_WaterView; }
	// 켜면 알파 반투명 메시(AlphaBlend·NonPremultiplied)를 정렬 없이 가중 평균으로 합성한다. 켜진 뷰에서 정적·스킨드 메시만 해당하고
	// 파티클·스프라이트·Additive는 기존 반투명 패스에 남는다. 다음 Submit부터 적용되며 DirectX12와 반투명 패스의 씬 색 복사가 있어야 한다.
	void SetOrderIndependentTransparency(bool enabled);
	// 마지막 Submit에서 실제로 쓰였는지
	bool IsOrderIndependentTransparencyActive() const;
	// 화면 공간 서브서피스 산란(SubsurfaceScatteringPlan.md). 기본은 켬이며 끄면 Subsurface 확산광이 번지지 않는다.
	// width는 번짐 폭(월드 길이, m)이고 0.0~0.1로 제한한다. 다음 Submit부터 적용된다.
	void SetSubsurfaceScattering(bool enabled, f32 width);
	// 마지막 Submit에서 실제로 쓰였는지(직교 카메라나 셰이더·대상 생성 실패면 거짓)
	bool IsSubsurfaceScatteringActive() const { return m_SubsurfaceActive; }
	// 마지막 조명 패스가 쓴 환경광 경로. 셰이더(lightingPS)의 선택 순서와 같다: IBL 맵(동적 IBL 포함) > Sky Light > 하늘색 반구.
	enum class EAmbientSource { Unknown, StaticIBL, DynamicIBL, SkyLight, SkyColor };
	EAmbientSource GetAmbientSource() const { return m_AmbientSource; }
	// 켜면(기본) 방향·스포트 섀도맵과 같은 크기의 투과율 섀도맵(RGBA16 UNORM)에 알파 반투명 캐스터를 기록하고 조명이 곱한다.
	// 끄거나 쓸 수 없으면 반투명 캐스터를 불투명 섀도맵에 디더링으로 쓴다. 포인트 라이트는 항상 디더링이다.
	void SetTranslucentShadowMapEnabled(bool enabled) { m_TranslucentShadowRequested = enabled; }
	bool IsTranslucentShadowMapActive() const { return m_TranslucentShadowActive; }

private:
	SkyAtmosphereData BuildSkyAtmosphereData(const SceneEnvironment& environment, const FoliageWindData& wind);
	// sceneCamera는 G-Buffer를 그린 카메라다. G-Buffer를 화면 좌표로 다시 찾는 계산은 이 카메라를 써야 맞는다.
	void SubmitLightingPass(const CameraBuffer& camera, const CameraBuffer& sceneCamera, Scene* scene, const SkyAtmosphereData& sky,
		const SceneEnvironment& environment, const DeferredScenePassBindings& passes, bool useRaytracedShadow, bool useRaytracedReflection,
		EAmbientOcclusionMode ambientOcclusion, const vec2& previousJitterNDC, bool useProbeGI, class RHITexture* transmittanceLut, RHITexture* multipleScatteringLut);

	// 레이트레이싱 그림자 마스크를 G-Buffer 크기로 계산한다. 성공하면 마스크 텍스처를 반환한다.
	// denoise가 참이면(크기가 있는 광원이 있음) 누적·필터까지 거친 결과를 반환한다. camera는 지터가 없는 카메라다.
	// 조명 파이프라인 대신 Compute 파이프라인을 바인딩하므로 호출 후 조명 파이프라인을 다시 바인딩해야 한다.
	class RHITexture* DispatchRaytracedShadowMask(class RHI& rhi, Scene* scene, RenderPassID viewID, const std::wstring& positionTargetName,
		const CameraBuffer& camera, const vec2& jitterNDC, const vec2& previousJitterNDC, const RaytracedShadowAssignment& lights, bool denoise);
	// 반사를 G-Buffer 크기로 추적하고 누적·필터한 결과를 반환한다. 조건과 주의는 그림자 마스크와 같으며, 광원·환경광 텍스처를 먼저 바인딩해야 한다.
	class RHITexture* DispatchRaytracedReflection(class RHI& rhi, Scene* scene, RenderPassID viewID, const std::wstring& positionTargetName,
		const CameraBuffer& camera, const vec2& jitterNDC, const vec2& previousJitterNDC, const struct RaytracedReflectionInputs& inputs);
	class RHITexture* DispatchWaterRaytracedReflection(class RHI& rhi, Scene* scene, RenderPassID viewID, const std::wstring& positionTargetName,
		const CameraBuffer& camera, const struct RaytracedReflectionInputs& inputs);
	class RHITexture* DispatchScreenSpaceReflection(class RHI& rhi, const std::wstring& positionTargetName,
		class RHITexture* prevSceneColor, class RHITexture* rtReflection, class RHITexture* hizTexture);
	// 앰비언트 오클루전을 G-Buffer 크기로 계산하고 누적한 결과를 반환한다. TLAS나 셰이더가 없으면 레이트레이싱 대신 화면 공간으로 계산한다.
	// 조건과 주의는 그림자 마스크와 같으며, G-Buffer와 광원 버퍼를 먼저 바인딩해야 한다. camera는 지터가 없는 카메라다.
	class RHITexture* DispatchAmbientOcclusion(class RHI& rhi, Scene* scene, RenderPassID viewID, const std::wstring& positionTargetName,
		const CameraBuffer& camera, const CameraBuffer& sceneCamera, EAmbientOcclusionMode mode, const vec2& previousJitterNDC);
	// 이번 프레임 차례의 프로브를 추적하고, 벽 속 프로브를 옮기거나 끄고, 조도·거리 아틀라스에 섞는다. 모두 기록하면 true와 텍스처를 돌려준다.
	// 조건과 주의는 반사와 같으며, 광원·환경광 텍스처를 먼저 바인딩해야 한다. env는 볼륨 밖 닿은 면과 하늘의 환경광이다.
	bool DispatchProbeGIUpdate(class RHI& rhi, Scene* scene, RenderPassID viewID, const std::wstring& positionTargetName,
		const ProbeGIVolumeData& volume, const RaytracedReflectionInputs& env, ProbeGIAtlases& atlases);
	static void ReleaseSharedProbeGICache(const DeferredSceneRenderer* owner);
	// 이 렌더러가 소유하는 타깃. ownedName에 이름을 기록하고 크기가 바뀌면 다시 만든다. 기본은 Compute 쓰기용이다.
	class RenderTarget* EnsureOwnedTarget(const std::wstring& name, ETextureFormat format, uint32 width, uint32 height, std::wstring& ownedName,
		ETextureUsage usage = ETextureUsage::Sampler | ETextureUsage::ComputeReadWrite, const vec4& clearColor = vec4(0.0f, 0.0f, 0.0f, 1.0f));
	// TAA를 쓸 수 있으면 타깃과 패스를 준비해 명령을 제출하고, 장면을 그릴 지터 카메라를 반환한다. 쓸 수 없으면 카메라를 그대로 반환한다.
	CameraBuffer PrepareTemporalAA(const CameraBuffer& camera, Scene* scene, const DeferredScenePassBindings& passes);
	// 이 뷰의 데칼을 모아 G-Buffer 뒤·조명 앞의 데칼 패스에 제출한다. 데칼이 없으면 패스를 꺼서 법선 복사도 하지 않는다.
	// sceneCamera는 G-Buffer를 그린 카메라다(TAA 지터 포함).
	void SubmitDecalPass(const CameraBuffer& sceneCamera, Scene* scene, const DeferredScenePassBindings& passes);
	// 반투명 메시는 G-Buffer에 없으므로 반투명 패스 뒤에 같은 메시를 다시 그려 데칼의 기본 색만 조명 없이 덧칠한다.
	// SubmitDecalPass가 켜진 프레임의 데칼 목록을 쓰므로 그 뒤에 불러야 한다. 반투명 패스 색 타깃에 쓰고 깊이는 읽기만 한다.
	bool EnsureForwardDecalPass(RenderPassID transparentPass, const std::wstring& prefix);
	void SubmitForwardDecalPass(const CameraBuffer& sceneCamera, const DeferredScenePassBindings& passes);
	// 반투명 패스 뒤에 정적 반투명 메시를 다시 그려 시선 거리만 기록한다. 요청이 없으면 패스를 끈다.
	bool EnsureTranslucentDepthPass(RenderPassID transparentPass, const std::wstring& prefix);
	void SubmitTranslucentDepthPass(const CameraBuffer& sceneCamera, const DeferredScenePassBindings& passes);
	// 순서 무관 투명: 반투명 패스 뒤에 누적 패스(알파 메시를 누적 블렌드로 그림)와 합성 패스(평균 색·덮는 정도로 장면에 섞음)를 둔다.
	// TAA 패스보다 먼저 등록해야 하므로 처음 Submit에 항상 만들고, 꺼진 동안은 두 패스를 끈다.
	bool EnsureOrderIndependentPasses(RenderPassID transparentPass, const std::wstring& prefix);
	// 화면 공간 서브서피스 산란: 조명 직후 _SssDiffuse를 가로·세로로 번지게 해 HdrColor에 더한다. 켜졌으면 true.
	bool SubmitSubsurfaceScattering(const CameraBuffer& sceneCamera, const DeferredScenePassBindings& passes);
	// 반투명 투과율 섀도맵: 방향 섀도 패스 뒤에 같은 아틀라스(캐스케이드·스포트)를 투과율로 한 번 더 그리는 섀도 패스를 둔다.
	void SubmitTranslucentShadowMap(RenderPass* shadowPass, const CameraBuffer& viewCamera, const DeferredScenePassBindings& passes);
	// Q6-B Virtual Shadow Maps: r.VSM.Enabled가 켜진 메인 뷰에서만 영속 물리 페이지 풀과 더티 페이지 래스터 패스를 제출한다.
	void SubmitVirtualShadowMapPass(RenderPass* shadowPass, const CameraBuffer& viewCamera, Scene* scene, const DeferredScenePassBindings& passes);
	// Q6-A Visibility Buffer: r.VisibilityBuffer.Enabled가 켜진 메인 뷰에서만 메시렛 GPU 컬링 + 간접 래스터 패스를 제출한다.
	void SubmitVisibilityBufferPass(const CameraBuffer& sceneCamera, const DeferredScenePassBindings& passes);
	void SubmitOrderIndependentTransparency(const CameraBuffer& sceneCamera, const DeferredScenePassBindings& passes);
	bool EnsureTemporalAAPasses(RenderPassID geometryPass, RenderPassID transparentPass, const std::wstring& prefix);
	// Pre-TAA 3D 입자 액체(SDF/SSFR/CoreSheet/Whitewater) 패스. TranslucentDepth 뒤, Distortion·TAA 앞에 실행된다.
	bool EnsureLiquidSurfacePass(RenderPassID transparentPass, const std::wstring& prefix);
	void SubmitLiquidSurfacePass(const CameraBuffer& sceneCamera, Scene* scene, const DeferredScenePassBindings& passes);
	// Feature (2): 통합 GPU 스플래시(8x8 Optical Flow 플립북) 패스. LiquidSurface 뒤, Distortion·TAA 앞에 실행된다(활성 워크 없으면 꺼짐).
	bool EnsureWaterSplashPass(RenderPassID transparentPass, const std::wstring& prefix);
	void SubmitWaterSplashPass(const CameraBuffer& sceneCamera, const SceneEnvironment& environment, const SkyAtmosphereData& skyData,
		const DeferredScenePassBindings& passes);
	bool EnsureDistortionPasses(RenderPassID transparentPass, const std::wstring& prefix, const std::wstring& colorName, const std::wstring& copyName);
	void SubmitDistortionPasses(const CameraBuffer& sceneCamera, const DeferredScenePassBindings& passes);
	class Shader* GetOwnedShader(const wchar_t* shaderKey, const wchar_t* shaderFile, EShaderType type, bool& shaderMissing);
	RHIPipeline* GetRaytracingPipeline(const wchar_t* shaderKey, const wchar_t* shaderFile, bool& shaderMissing);
	RHIPipeline* GetRaytracedShadowPipeline();
	RHIPipeline* GetRaytracedReflectionPipeline();

	struct AtmosphereViewLut
	{
		RHITexture* Texture = nullptr;
		const RHIPipeline* Pipeline = nullptr;
		vec3 Camera{ 0.0f };
		vec3 Sun{ 0.0f };
		uint32 UseMultipleScattering = 0;
		bool FailureLogged = false;
	};

	RHITexture* UpdateAtmosphereViewLut(AtmosphereViewLut& lut, bool aerial, RHI& rhi, RHIPipeline& pipeline, RHISampler& sampler,
		const vec3& cameraPosition, const SkyAtmosphereData& skyData, RHITexture* transmittanceLut, RHITexture* multipleScatteringLut);
	RHITexture* TraceCloudView(RHI& rhi, RHIPipeline& pipeline, RHISampler& sampler, const std::wstring& colorName,
		const CameraBuffer& camera, const mat4& projection, const Scene* scene, double frameTime, const SkyAtmosphereData& skyData,
		RHITexture& shape, RHITexture& weather, uint32 divisor, bool temporal, RHIPipeline* sunCachePipeline);

	// 거품 지속성 버퍼(R5c-1, 계획 3.18절). 카메라 주변 정지 좌표 공간의 마루 접힘 이력을 두 장 번갈아 쓴다.
	struct WaterFoamHistory
	{
		std::array<RHITexture*, 2> Textures{};
		uint32 WriteIndex = 0;
		bool Valid = false;
		vec2 Origin{ 0.0f }; // 표류 좌표(정지 XZ − Drift)의 버퍼 최소점, 텍셀 배수
		vec2 Drift{ 0.0f };  // 누적 바람 표류(m)
		double Time = 0.0;
	};
	// 이번 프레임 버퍼를 갱신하고 물 패스가 읽을 텍스처를 돌려준다. outParams는 WaterLightingData::FoamHistory 값이다.
	// waterLighting은 파도 표가 든 WaterLightingData(b1, space3로 묶는다)이고 wind는 OceanRipple.xy다.
	// wakeSources는 항적 원천(R5c-3) vec4 쌍 wakeSourceCount개다(DeferredSceneInputs::CollectWaterWakeSources).
	RHITexture* UpdateWaterFoamHistory(RHI& rhi, RHIPipeline& pipeline, const void* waterLighting, uint32 waterLightingSize,
		const vec2& wind, const vec3& cameraPosition, double frameTime, const vec4* wakeSources, uint32 wakeSourceCount, vec4& outParams,
		RHITexture* waterImpactMap = nullptr, const vec4& waterImpactBounds = vec4(0.0f));

	// 물체 항적 높이장(B1, 계획 3.19절). 카메라 주변 월드 XZ의 iWave 상태를 두 장 번갈아 쓰며 고정 시간 간격으로 진행한다.
	struct WaterWake
	{
		struct DraftState
		{
			uint64 Id = 0;
			f32 Value = 0.0f;
		};
		std::array<RHITexture*, 2> Textures{};
		uint32 WriteIndex = 0;      // 다음에 쓸 텍스처, 최신 상태는 WriteIndex ^ 1
		bool Valid = false;
		vec2 Origin{ 0.0f };        // 버퍼 최소 월드 XZ, 텍셀 배수
		double Time = 0.0;          // 최신 상태의 시뮬레이션 시각
		double LastSourceTime = 0.0; // 원천이 마지막으로 있던 프레임 시각(원천이 없어도 남은 파가 잦아들 때까지 돌린다)
		std::array<DraftState, 16> Drafts{}; // 원천 엔티티별 완화된 흘수(급낙하 충격파 방지)
		uint32 DraftCount = 0;
	};
	// 이번 프레임 단계(0~4회)를 진행하고 물 패스가 읽을 최신 상태를 돌려준다. outParams는 WaterLightingData::WakeHeight 값이다.
	// wakeSources는 CollectWaterWakeSources의 vec4 세 개 묶음이다(흘수는 둘째 vec4의 z). wakeSourceIds는 원천 엔티티 ID다.
	RHITexture* UpdateWaterWake(RHI& rhi, RHIPipeline& pipeline, const vec3& cameraPosition, double frameTime, const vec4* wakeSources,
		uint32 wakeSourceCount, vec4& outParams, const uint64* wakeSourceIds = nullptr,
		RHITexture* waterImpactMap = nullptr, const vec4& waterImpactBounds = vec4(0.0f),
		RHITexture* shoreSdfTex = nullptr, const vec4& shoreSdfDomain = vec4(0.0f),
		RHITexture* riverFlowTex = nullptr, const vec4& riverFlowDomain = vec4(0.0f), f32 riverFlowStrength = 1.0f);

	// 2D 해안선 SDF(R=signedDist m, GB=벽→물 법선 XZ, A=수심 m). 지형·수변 바위 경계에서 잔물결 반사·유동 우회·iWave 반사를 공유한다.
	struct WaterShoreSdf
	{
		static constexpr uint32 Resolution = 256u;
		static constexpr f32 CellSize = 0.5f;
		static constexpr f32 Span = static_cast<f32>(Resolution) * CellSize; // 128.0m
		RHITexture* Texture = nullptr;
		vec2 OriginXZ{ 0.0f };
		f32 WaterY = 0.0f;
		const Scene* ScenePtr = nullptr;
		bool Valid = false;
	};
	bool EnsureWaterShoreSdf(RHI& rhi, const Scene* scene, const vec3& cameraPosition, f32 standingWaterY);

	// 식생 Hi-Z 오클루전 버퍼(8x8 Max-Depth, R32_FLOAT). 이전 프레임 GBuffer 위치에서 구워 다음 프레임 foliageCullCS가 읽는다.
	struct FoliageHiZ
	{
		RHITexture* Texture = nullptr;
		uint32 Width = 0;
		uint32 Height = 0;
		RenderPassID ViewID = INVALID_PASS_ID;
	};
	RHITexture* UpdateFoliageHiZ(RHI& rhi, RHIPipeline& pipeline, RHITexture* positionTexture, const mat4& viewProj, RenderPassID viewID);

	// 식생 지속 자국 맵(Phase 3-B, 256x256, 0.25m/texel = 64m x 64m, R16G16B16A16_FLOAT).
	// 카메라 주변 월드 XZ 핑퐁 버퍼에 인터랙터가 지나간 눕힘 방향·강도를 기록하고 수 초간 감쇠한다.
	struct FoliageTrail
	{
		static constexpr uint32 Resolution = 256u;
		static constexpr f32 TexelSize = 0.25f;
		static constexpr f32 WorldSpan = static_cast<f32>(Resolution) * TexelSize; // 64.0m
		std::array<RHITexture*, 2> Textures{};
		uint32 WriteIndex = 0u;
		bool Valid = false;
		vec2 Origin{ 0.0f };
		double Time = 0.0;
		double LastActiveTime = -100.0;
		RenderPassID ViewID = INVALID_PASS_ID;
	};
	RHITexture* UpdateFoliageTrail(RHI& rhi, RHIPipeline& pipeline, const vec3& cameraPosition, double frameTime,
		const FoliageWindData& windData, RenderPassID viewID);

	// Phase E4: 범용 월드 스탬프 맵(512x512, 0.125m/texel = 64m x 64m, R16G16_FLOAT).
	// 발자국·바퀴 자국·크레이터 등의 눌림 깊이(R)와 외곽 융기(G)를 핑퐁 Compute 버퍼에 누적한다.
	struct WorldStamp
	{
		static constexpr uint32 Resolution = 512u;
		static constexpr f32 TexelSize = 0.125f;
		static constexpr f32 WorldSpan = static_cast<f32>(Resolution) * TexelSize; // 64.0m
		static constexpr uint32 MaxStamps = 32u;
		std::array<RHITexture*, 2> Textures{};
		uint32 WriteIndex = 0u;
		bool Valid = false;
		vec2 Origin{ 0.0f };
		double Time = 0.0;
		double LastActiveTime = -100.0;
		uint32 LatestBindlessIndex = 0xFFFFFFFFu;
	};
	RHITexture* UpdateWorldStampMap(RHI& rhi, RHIPipeline& pipeline, const vec3& cameraPosition, double frameTime,
		const FoliageWindData& windData, f32 weatherAccumulation);

	// Phase W3: 탑다운 날씨 차폐 깊이 맵(64m x 64m, 512x512 D32_FLOAT, 정적 메시 지붕·다리·처마 차폐).
	void SubmitWeatherOcclusionPass(const CameraBuffer& viewCamera, const DeferredScenePassBindings& passes,
		const Scene* scene, bool needOcclusion, CameraBuffer& outCamera);

	RHITexture* m_GroundWetnessTexture = nullptr;

	struct CloudTemporalState
	{
		TemporalHistory History;
		std::array<std::wstring, 2> ColorTargets;
		std::array<std::wstring, 2> DistanceTargets;
		VolumetricCloudData Cloud{};
		mat4 Projection{ 1.0f };
		vec3 Forward{ 0.0f };
		vec4 SunDirectionAndIntensity{ 0.0f };
		vec4 MoonDirectionAndIntensity{ 0.0f };
		vec4 SunColorAndSkyIntensity{ 0.0f };
		vec3 MoonColor{ 0.0f };
		double Time = 0.0;
		bool SunCacheActive = false;
	};

	RHIPipeline* m_LightingPipeline = nullptr;
	uint32 m_LightingShaderGeneration = 0; // GetLightingPixelShaderGeneration 값으로 만든 파이프라인인지
	bool CreateLightingPipeline();
	AtmosphereViewLut m_SkyViewLut;
	WaterViewBinding m_WaterView;
	std::wstring m_CloudTraceTargetName;
	std::wstring m_CloudSunCacheTargetName;
	CloudTemporalState m_CloudTemporal;
	bool m_CloudTraceShaderMissing = false;
	bool m_CloudSunCacheShaderMissing = false;
	AtmosphereViewLut m_AerialPerspectiveLut;
	WaterFoamHistory m_WaterFoam;
	bool m_WaterFoamShaderMissing = false;
	WaterWake m_WaterWake;
	bool m_WaterWakeShaderMissing = false;
	WaterShoreSdf m_WaterShoreSdf;
	// Feature (4): 베이크된 2D RG16F 강 유속장 (활성 강이 없으면 0 VRAM / 0 작업)
	RiverFlowFieldBaker m_RiverFlowField;
	// Feature (2): 통합 GPU 스플래시 & 8x8 옵티컬 플로우 플립북 시스템 (비활성·유휴 시 0 VRAM / 0 디스패치)
	WaterSplashSystem m_WaterSplashSystem;
	RenderPassID m_WaterSplashPassID = INVALID_PASS_ID;
	double m_WaterSplashLastTime = 0.0;
	bool m_WaterSplashActive = false;
	std::atomic<bool> m_WaterSplashLastHadWork{ false };
	// U3-1: GPU FFT 오션 스펙트럼·변위/법선 솔버 (Bindless space4로 수면 VS/PS에 전달)
	OceanFFTSolver m_OceanFftSolver;
	vec2 m_OceanFftWindDir{ 0.8f, 0.6f };
	f32 m_OceanFftWindSpeed = -1.0f;
	f32 m_OceanFftChoppiness = -1.0f;
	f32 m_OceanFftPatchSize = -1.0f;
	uint32 m_OceanFftResolution = 0u;
	// U3-3: 로컬 2D 천수 방정식(SWE) 인터랙티브 높이장 솔버 (Bindless space4로 수면 VS/PS에 전달)
	ShallowWater2DSolver m_ShallowWaterSolver;
	vec2 m_SweCachedOrigin{ 0.0f };
	vec2 m_SweCachedExtent{ 0.0f };
	uint32 m_SweCachedGridSize = 0u;
	double m_SweLastTime = 0.0;
	bool m_SkyViewShaderMissing = false;
	bool m_AerialPerspectiveShaderMissing = false;
	bool m_SkyIblCaptureShaderMissing = false;
	bool m_TransmittanceLutUnavailable = false;
	bool m_MultipleScatteringLutUnavailable = false;
	bool m_SkyIblFilterShaderMissing = false;
	RHIBuffer* m_LocalLightBuffer[MAX_SWAPCHAIN_BUFFERS] = {};
	// 이 뷰포트의 조명 버퍼에 들어갈 그림자 광원
	ShadowLightSet CollectViewShadowLights(Scene* scene, bool usesGlobalLights) const;
	// 계층에서 활성인 엔티티의 활성 ProbeGIVolumeComponent 중 카메라를 담은 것(여럿이면 먼저 찾은 것),
	// 없으면 카메라에서 가장 가까운 것으로 격자와 갱신 값을 만든다. 볼륨이 없으면 false다.
	static bool FindProbeGIVolume(Scene* scene, const vec3& cameraPosition, ProbeGIVolumeData& volume);

	RaytracedShadowOverrides m_RaytracedShadowOverrides;
	bool m_RaytracedShadowActive = false;
	std::wstring m_RaytracedShadowMaskName;
	bool m_RaytracedShadowShaderMissing = false;
	bool m_RaytracedShadowFailureLogged = false;
	// 크기가 있는 광원의 추적 결과, 반그림자 반지름, 누적 결과·반지름·표면(각각 두 장을 번갈아 쓴다). 최종 결과는 m_RaytracedShadowMaskName이다.
	enum EShadowTarget { ShadowTrace, ShadowPenumbra, ShadowAccumulated0, ShadowAccumulated1, ShadowPenumbraHistory0, ShadowPenumbraHistory1,
		ShadowGeometry0, ShadowGeometry1, ShadowTargetCount };
	std::array<std::wstring, ShadowTargetCount> m_ShadowTargetNames;
	TemporalHistory m_ShadowHistory;
	// 채널과 광원의 연결이 바뀌면 이전 결과가 다른 광원의 것이므로 버린다.
	RaytracedShadowAssignment m_ShadowHistoryLights;
	bool m_ShadowTemporalShaderMissing = false;
	bool m_ShadowFilterShaderMissing = false;

	RaytracedShadowOverrides m_RaytracedReflectionOverrides;
	bool m_RaytracedReflectionActive = false;
	// 추적 결과, 닿은 거리, 누적 결과와 표면(각각 두 장을 번갈아 쓴다), 필터 결과
	enum EReflectionTarget { ReflectionTrace, ReflectionDistance, ReflectionAccumulated0, ReflectionAccumulated1, ReflectionGeometry0, ReflectionGeometry1, ReflectionFiltered, ReflectionTargetCount };
	std::array<std::wstring, ReflectionTargetCount> m_ReflectionTargetNames;
	std::wstring m_WaterReflectionTargetName;
	TemporalHistory m_ReflectionHistory;
	bool m_RaytracedReflectionShaderMissing = false;
	bool m_WaterRaytracedReflectionShaderMissing = false;
	bool m_ReflectionTemporalShaderMissing = false;
	bool m_ReflectionFilterShaderMissing = false;
	bool m_RaytracedReflectionFailureLogged = false;

	// Q6-C: ReSTIR DI/GI GPU 시공간 리저버 리샘플링 (r.ReSTIR.Enabled 시 지연 할당)
	ReSTIRManager m_ReSTIRManager;
	mat4 m_ReSTIRPrevViewProj{ 1.0f };
	mat4 m_ReSTIRPrevInvViewProj{ 1.0f };
	vec3 m_ReSTIRPrevCameraPos{ 0.0f };
	bool m_ReSTIRPrevValid = false;

	// Q6-B: Virtual Shadow Maps (r.VSM.Enabled 시 지연 할당, 비활성 시 0 VRAM / 0 ms)
	VirtualShadowMapManager m_VSMManager;
	RenderPassID m_VsmShadowPassID = INVALID_PASS_ID;
	std::wstring m_VsmPoolTargetName;
	VSMGpuFrameInputs m_VsmFrameInputs{};
	bool m_VsmFrameActive = false;

	// Q6-A: Meshlet + GPU-Driven Culling + Visibility Buffer (r.VisibilityBuffer.Enabled 시 지연 할당, 비활성 시 0 VRAM / 0 ms)
	VisibilityBufferRenderer m_VisibilityBufferRenderer;
	RenderPassID m_VisBufPassID = INVALID_PASS_ID;
	std::wstring m_VisBufTargetName;
	std::wstring m_VisBufDepthName;
	VisibilityBufferGpuFrameInputs m_VisBufFrameInputs{};
	VisSceneBufferLayout m_VisBufLastLayout{};
	uint32 m_VisBufLastInstanceCount = 0u;
	uint32 m_VisBufLastMaterialCount = 0u;
	mat4 m_VisBufPrevViewProj{ 1.0f };
	bool m_VisBufPrevValid = false;
	bool m_VisBufFrameActive = false;
	bool m_VisBufRasterProduced = false;

	RaytracedShadowOverrides m_ProbeGIOverrides;
	bool m_ProbeGIActive = false;
	bool m_ProbeGIDebugView = false;
	// 마지막 Submit에서 고른 볼륨. 활성이 아니면 의미가 없다.
	ProbeGIVolumeData m_ProbeGIVolume{};
	ProbeGrid::ProbeUpdateSchedule m_ProbeGISchedule;
	// 광선 결과(열 = 광선, 행 = 갱신 순서), 조도 아틀라스, 거리 아틀라스, 프로브 상태(이동량·사용 여부)
	enum EProbeGITarget { ProbeGIRayData, ProbeGIIrradiance, ProbeGIDistance, ProbeGIProbeData, ProbeGITargetCount };
	std::array<std::wstring, ProbeGITargetCount> m_ProbeGITargetNames;
	bool m_ProbeGITraceShaderMissing = false;
	bool m_ProbeGIRelocateShaderMissing = false;
	bool m_ProbeGIIrradianceShaderMissing = false;
	bool m_ProbeGIDistanceShaderMissing = false;
	bool m_ProbeGIFailureLogged = false;

	bool m_TemporalAAEnabled = false;
	bool m_TemporalAAActive = false;
	bool m_FSRActive = false;
	bool m_UpscaledOutputActive = false;
	uint32 m_UpscalingDisplayWidth = 0;
	uint32 m_UpscalingDisplayHeight = 0;
	f32 m_UpscalingSharpness = 0.0f;
	EUpscalerBackend m_UpscalerBackend = EUpscalerBackend::NativeTSR;
	std::unique_ptr<IUpscaler> m_ExternalUpscaler;
	uint32 m_ExternalUpscalerWidth = 0;
	uint32 m_ExternalUpscalerHeight = 0;
	std::wstring m_FSROutputRTName;
	vec2 m_TemporalJitterNDC{ 0.0f };
	// 움직인 물체의 이동량, 이전 결과(두 장을 번갈아 쓴다), 반투명/파티클 Reactive Mask
	enum ETemporalTarget { TemporalMotion, TemporalColor0, TemporalColor1, TemporalReactive, TemporalTargetCount };
	std::array<std::wstring, TemporalTargetCount> m_TemporalTargetNames;
	TemporalHistory m_TemporalHistory;
	MotionHistory m_MotionHistory;
	RenderPassID m_MotionPassID = INVALID_PASS_ID;
	RenderPassID m_TranslucentMotionPassID = INVALID_PASS_ID; // 반투명 패스 뒤, TAA 앞. 움직인 반투명 메시의 모션 벡터를 덧그린다.
	RenderPassID m_TemporalPassID = INVALID_PASS_ID;
	bool m_TemporalShaderMissing = false;
	bool m_MotionTerrainShaderMissing = false;
	bool m_MotionFoliageShaderMissing = false;
	f32 m_PreviousMotionTime = 0.0f;
	bool m_ResolveCameraMotionShaderMissing = false;
	bool m_GenerateReactiveMaskShaderMissing = false;
	bool m_TemporalFailureLogged = false;

	AmbientOcclusionOverrides m_AmbientOcclusionOverrides;
	EAmbientOcclusionMode m_AmbientOcclusionActive = EAmbientOcclusionMode::Off;
	// 이력을 쌓은 방식. 바뀌면 노이즈 성질이 달라 이력을 버린다.
	EAmbientOcclusionMode m_AmbientOcclusionHistoryPath = EAmbientOcclusionMode::Off;
	// 이전 프레임 G-Buffer의 TAA 지터(NDC)
	vec2 m_AmbientOcclusionPrevJitterNDC{ 0.0f };
	// 이번 프레임 값, 누적 결과(두 장을 번갈아 쓴다)
	enum EAmbientOcclusionTarget { AmbientOcclusionRaw, AmbientOcclusionHistory0, AmbientOcclusionHistory1, AmbientOcclusionTargetCount };
	std::array<std::wstring, AmbientOcclusionTargetCount> m_AmbientOcclusionTargetNames;
	TemporalHistory m_AmbientOcclusionHistory;
	bool m_ScreenSpaceAOShaderMissing = false;
	bool m_RaytracedAOShaderMissing = false;
	bool m_AmbientOcclusionTemporalShaderMissing = false;
	bool m_AmbientOcclusionFailureLogged = false;
	RenderPassID m_DecalPassID = INVALID_PASS_ID;
	// 데칼이 법선을 바꾸기 전의 G-Buffer 법선. 셰이딩 플래그와 표면 방향을 여기서 읽는다.
	std::wstring m_DecalNormalCopyName;
	std::vector<DecalDrawData> m_Decals;
	bool m_DecalShaderMissing = false;
	bool m_DecalFailureLogged = false;
	bool m_DecalLimitLogged = false;
	RenderPassID m_ForwardDecalPassID = INVALID_PASS_ID;
	bool m_ForwardDecalShaderMissing = false;
	bool m_ForwardDecalFailureLogged = false;
	bool m_ForwardDecalLimitLogged = false;
	RenderPassID m_TranslucentDepthPassID = INVALID_PASS_ID;
	std::wstring m_TranslucentDepthTargetName;
	std::wstring m_EmptyName;
	bool m_TranslucentDepthRequested = false;
	bool m_TranslucentDepthActive = false;
	bool m_TranslucentDepthShaderMissing = false;
	bool m_TranslucentDepthFailureLogged = false;
	bool m_TranslucentDepthLimitLogged = false;
	RenderPassID m_OitAccumPassID = INVALID_PASS_ID;
	RenderPassID m_OitCompositePassID = INVALID_PASS_ID;
	std::wstring m_OitTargetName;
	bool m_OitRequested = false;
	bool m_OitActive = false;
	bool m_OitShaderMissing = false;
	bool m_OitFailureLogged = false;
	RenderPassID m_ShadowTransmittancePassID = INVALID_PASS_ID;
	std::wstring m_TranslucentShadowTargetName;
	bool m_TranslucentShadowRequested = true;
	bool m_TranslucentShadowActive = false;
	bool m_TranslucentShadowFailureLogged = false;

	// 디스토션 V2: 오프셋 버퍼(R16G16_FLOAT) 기록 패스 및 HDR 씬 컬러 합성 패스
	RenderPassID m_DistortionWritePassID = INVALID_PASS_ID;
	RenderPassID m_DistortionCompositePassID = INVALID_PASS_ID;
	std::wstring m_DistortionOffsetTargetName;
	bool m_DistortionShaderMissing = false;
	bool m_DistortionFailureLogged = false;

	// Pre-TAA 3D 입자 액체 패스(U1-1): 활성 ParticleFluidVolumeComponent가 있을 때만 타깃·패스를 켠다.
	ParticleFluidSimulationManager m_ParticleFluidManager;
	RenderPassID m_LiquidSurfacePassID = INVALID_PASS_ID;
	std::wstring m_LiquidSceneCopyTargetName;
	bool m_ParticleFluidActive = false;
	bool m_LiquidCompositeShaderMissing = false;
	bool m_LiquidFailureLogged = false;

	// 화면 공간 서브서피스 산란(SubsurfaceScatteringPlan.md): 가로 블러 → 세로 블러 + HdrColor 합성
	RenderPassID m_SssBlurPassID = INVALID_PASS_ID;
	RenderPassID m_SssCompositePassID = INVALID_PASS_ID;
	std::wstring m_SssTempTargetName;
	bool m_SubsurfaceActive = false; // 이번 프레임 조명 패스가 확산광을 분리하는지
	EAmbientSource m_AmbientSource = EAmbientSource::Unknown;
	bool m_SubsurfaceRequested = true;
	f32 m_SubsurfaceWidth = 0.02f;
	bool m_SssShaderMissing = false;
	bool m_SssFailureLogged = false;
	FoliageHiZ m_FoliageHiZ;
	bool m_HiZShaderMissing = false;
	FoliageTrail m_FoliageTrail;
	bool m_FoliageTrailShaderMissing = false;
	WorldStamp m_WorldStamp;
	bool m_WorldStampShaderMissing = false;
	std::wstring m_SsrTargetName;
	bool m_SsrShaderMissing = false;
	mat4 m_SsrPrevViewProj{ 1.0f };
	uint64 m_SsrCopyRevision = 0;
	bool m_SsrPrevViewProjValid = false;
	RenderPassID m_WeatherOcclusionPassID = INVALID_PASS_ID;
	std::wstring m_WeatherOcclusionDepthName;
	RHIPipeline* m_WeatherOcclusionPipeline = nullptr;
	bool m_WeatherOcclusionDepthValid = false;
	vec4 m_WeatherOcclusionLastBounds{ 0.0f };
	vec2 m_WeatherMapDrift{ 0.0f };
	double m_WeatherMapDriftLastTime = 0.0;
	bool m_WeatherMapDriftInitialized = false;
	const Scene* m_LastGlobalParamScene = nullptr;
    bool m_LightingAltDxcRequested = false;
    bool m_LightingWitnessRequested = false;
};

END
