#pragma once

#include "Base.h"
#include "Delegate.h"
#include "RendererDesc.h"
#include "Structs.h"
#include "RHI.h"
#include "RenderTypes.h"
#include "Vertex.h"
#include "RenderTarget.h"
#include "FrustumCuller.h"
#include "RenderCommands.h"
#include "RenderSceneSnapshot.h"
#include "RenderThread.h"
#include "CameraBuffer.h"
#include "Light.h"
#include "ShadowLightAssignment.h"
#include "SkyAtmosphereComponent.h"
#include "GpuDrivenGeometry.h"
#include <entt/entity/entity.hpp>
#include <atomic>
#include <functional>
#include <map>
#include <mutex>
#include <span>
#include <unordered_map>
#include <vector>

struct RHIPipelineDesc;

BEGIN(Engine)
// 반투명 중 알파로 그림자를 드리우는 재질. 섀도맵에 알파만큼 디더링으로 그리며 Additive·Distortion 등은 그림자가 없다.
inline bool IsDitheredShadowBlendMode(EBlendMode mode)
{
	return mode == EBlendMode::AlphaBlend || mode == EBlendMode::NonPremultiplied;
}

struct ProducedShadowOutput
{
	LightShadowData Data{};
	uint32 CascadeLight = INVALID_SHADOW_LIGHT;
	uint32 SpotLight = INVALID_SHADOW_LIGHT;
	uint32 PointLight = INVALID_SHADOW_LIGHT;
};

struct ViewportCameraInfo
{
	CameraBuffer cameraBuffer;
	bool hasCamera = false;
	class RenderPass* renderPass = { nullptr };
	class Scene* uiScene = nullptr;
	entt::entity uiCanvas = entt::null;
	bool filterUICanvas = false;
	bool acceptsSceneSubmissions = true;
	// LOD와 방향광 캐스케이드를 정하는 뷰(Geometry 패스 ID)와 그 카메라. 같은 뷰의 그림자·포워드 패스가 같은 값을 쓰게 한다.
	RenderPassID viewID = INVALID_PASS_ID;
	CameraBuffer lodCamera = {};
	bool hasLODCamera = false;
	// UI 패스가 어느 뷰의 카메라로 월드 앵커를 투영할지(UIWorldAnchorComponent). UI 패스에는 자체 카메라가 없다.
	CameraBuffer uiViewCamera = {};
	bool hasUIViewCamera = false;
	// true면 EVFXAttachSpace::Camera 이펙트를 이 뷰포트 카메라에 부착한다(에디터 자유 카메라 씬 뷰에서는 false).
	bool allowCameraAttachedVFX = true;
};

class MotionHistory;

// 뷰 하나의 움직인 물체를 모션 벡터 타깃에 그리는 데 필요한 값
struct MotionVectorInfo
{
	RenderPassID geometryPass = INVALID_PASS_ID;
	RenderPassID transparentPass = INVALID_PASS_ID; // 반투명 물체의 이력도 함께 기록한다. 없으면 반투명은 카메라 이동만 반영한다.
	// true면 transparentPass에 제출된 움직인 정적·스킨드 메시를 반투명 패스의 깊이로 가려내며 그린다(이력은 기록하지 않는다).
	bool translucentPhase = false;
	mat4 jitteredViewProjection{ 1.0f }; // G-Buffer를 그린 행렬
	mat4 viewProjection{ 1.0f };         // 지터를 뺀 이번 프레임
	mat4 previousViewProjection{ 1.0f }; // 지터를 뺀 이전 프레임
	class Shader* staticVertexShader = nullptr;
	class Shader* skinnedVertexShader = nullptr;
	class Shader* terrainVertexShader = nullptr; // 없으면 움직인 지형은 카메라 이동만 반영한다.
	class Shader* foliageVertexShader = nullptr;
	class Shader* pixelShader = nullptr;
	class RHITexture* position = nullptr; // G-Buffer 위치
	CameraBuffer camera{};
	f32 previousTime = 0.0f;
	bool draw = false; // false면 다음 프레임을 위해 변환만 기록한다.
};

class ENGINE_API Renderer final : public Base
{
	NO_COPY(Renderer)
private:
	friend class Runtime;
	static Renderer* CreateInstance(void* arg = nullptr);
	static void BindActiveInstance(Renderer* instance) noexcept;
	static void UnbindActiveInstance(Renderer* instance) noexcept;
public:
	static Renderer* Create(void* arg = nullptr);
	static Renderer& Get();
	static int32_t Destroy();
	static bool IsCreated() noexcept;
private:
	using DESC = RendererDesc;
	using RenderDelegate = MulticastDelegate<f32>;
	using CustomRenderCommand = std::function<EResult(f32, RenderPass*)>;
#pragma region Constructor&Destructor
private:
	Renderer() {}
	virtual ~Renderer() = default;
	EResult Initialize(void* arg = nullptr);
public:
	virtual void Free() override;
#pragma endregion

#pragma region Render
private:
	struct ViewportJob
	{
		CameraBuffer cameraBuffer = {};
		bool hasCamera = false;
		// 자체 카메라가 없는 그림자 패스가 덮을 뷰의 카메라
		CameraBuffer viewCamera = {};
		bool hasViewCamera = false;
	};

	EResult BeginFrame();
	EResult EndFrame();
	EResult Render(f32 dt);
	void BuildViewportJobs();
	EResult ClearDisabledPass(RenderPass* pass);
	bool ShouldExecutePass(const RenderPass& pass, bool hasJobs) const;
	void SortPassCommands(const RenderPass& pass);
	EResult RenderPassJobs(f32 dt, RenderPass* pass, const std::vector<ViewportJob>& jobs);
	EResult RenderShadowJob(f32 dt, RenderPass* pass, RenderPassID pid, const ViewportJob& job,
		uint32 rtWidth, uint32 rtHeight);
	EResult RenderColorJob(f32 dt, RenderPass* pass, ERenderPassType passType, const ViewportJob& job,
		uint32 rtWidth, uint32 rtHeight);

private: //Entity Render
	EResult RenderMeshes(const std::vector<StaticDrawCommand>& commands, RenderPass* renderPass, const Frustum* frustum = nullptr);
	// Geometry 패스 전용: GPU 프러스텀 컬링 + 간접 드로우로 그린다. GPU로 못 그리는 명령과 컬링 실패 시에는 RenderMeshes(CPU 기준 경로)로 그린다.
	EResult RenderFoliageBatches(const std::vector<FoliageDrawBatch>& batches, RenderPass* pass, const CameraBuffer& camera);
	EResult DrawGpuDrivenBatches(const GpuDrivenCullResult& cull, RenderPass* renderPass);
	EResult RenderMeshesGpuDriven(const std::vector<StaticDrawCommand>& commands, RenderPass* renderPass, const Frustum& frustum);
	EResult RenderSkinnedMeshes(f32 dt, std::vector<SkinnedDrawCommand>& commands, ERenderSortType sortType, RenderPass* renderPass);
	EResult RenderSprite(f32 dt, std::vector<SpriteDrawCommand>& commands, ERenderSortType sortType, RenderPass* renderPass);
	EResult RenderDynamicGeometry(const std::vector<DynamicGeometryDrawCommand>& commands, RenderPass* renderPass);
	EResult RenderGpuParticles(const std::vector<GpuParticleDrawCommand>& commands, RenderPass* renderPass, const Frustum* frustum = nullptr);
	// 이번 프레임에 제출된 GPU 입자 생성 Compute를 패스보다 먼저 실행한다(버퍼마다 한 번).
	void DispatchGpuParticleUpdates();
	EResult RenderUIImages(const std::vector<UIImageDrawCommand>& commands, RenderPass* renderPass, uint32 width, uint32 height);
	void ClearFrameQueues();
	void ClearStagingQueues();
	void LoadSnapshotIntoRenderQueues(const RenderSceneSnapshot& snapshot);
	void MoveStagingToRenderQueues();
	f32 GetActiveFrameTime() const;
public:
	// 뷰의 Geometry 패스에 제출된 물체를 기록하고, 직전 프레임에서 움직인 물체만 renderPass에 그린다. 패스의 커스텀 명령 안에서 호출한다.
	EResult RenderMotionVectors(const MotionVectorInfo& info, MotionHistory& history, RenderPass* renderPass);
	// sourceShadowPassID에 제출된 그림자 캐스터를 targetShadowPass에 지정한 광원 타일 카메라로 그린다(VSM 더티 페이지 래스터용).
	EResult RenderShadowCastersFromPass(f32 dt, RenderPassID sourceShadowPassID, RenderPass* targetShadowPass,
		const CameraBuffer& lightCamera, bool includeFoliage = true, bool directionalPancaking = false);
#pragma endregion

#pragma region Render Thread & Snapshot Pipelining
public:
	// Game Thread <-> Render Thread 1프레임 파이프라이닝 토글 (기본 false: 단일 스레드 동기 폴백).
	void SetRenderThreadEnabled(bool enabled);
	bool IsRenderThreadEnabled() const noexcept { return m_RenderThreadEnabled.load(std::memory_order_acquire); }
	bool IsOnRenderThread() const noexcept { return m_RenderThread.IsOnRenderThread(); }
	void FlushRenderThread();
	EResult WaitForRenderThreadFrame(uint64 sequenceId = 0u);
	EResult GetLastAsyncFrameResult() const noexcept { return m_RenderThread.GetLastFrameResult(); }
	const DoubleBufferedRenderSnapshot& GetSnapshotBuffers() const noexcept { return m_SnapshotBuffers; }
private:
	DoubleBufferedRenderSnapshot& GetSnapshotBuffers() noexcept { return m_SnapshotBuffers; }
public:
	const RenderThread& GetRenderThread() const noexcept { return m_RenderThread; }
	uint64 GetSubmittedSnapshotFrame() const noexcept { return m_SubmittedSnapshotFrame.load(std::memory_order_acquire); }
	uint64 GetRenderedSnapshotFrame() const noexcept { return m_RenderedSnapshotFrame.load(std::memory_order_acquire); }

	// Game Thread: 스테이징 큐 및 활성 씬에서 불변 RenderSceneSnapshot을 추출하고 스테이징 큐를 비운다.
	void CaptureFrameSnapshot(RenderSceneSnapshot& dst, uint64 frameIndex, f32 dt, f64 totalTime, std::span<class Scene* const> scenes);
	// Render Thread(또는 동기 폴백 스레드): 불변 스냅샷으로부터 프레임 렌더 패스를 실행한다.
	EResult RenderSnapshot(const RenderSceneSnapshot& snapshot);
	uint64 EnqueueRenderThreadFrame(const RenderSceneSnapshot* snapshot, RenderThread::FrameTask task, RenderThread::CompletionCallback onComplete = {});
#pragma endregion

#pragma region Queue Management
public:
	void SubmitCustomCommand(const CustomRenderCommand& command, RenderPassID passID);
	void ClearRenderQueue(RenderPassID passID);
	void ForgetRenderPass(RenderPassID passID);
	void ClearAllRenderQueues();
public: //Entity Submit
	void SubmitFoliage(const FoliageDrawBatch& batch, RenderPassID passID);
	void SetFoliageOcclusionHiZ(RenderPassID viewID, class RHITexture* hizTexture, const mat4& prevViewProj);
	void ClearFoliageOcclusionHiZ(RenderPassID viewID);
	void SetFoliageTrailMap(RenderPassID viewID, class RHITexture* trailTexture);
	void ClearFoliageTrailMap(RenderPassID viewID);
	void SubmitStatic(const StaticDrawCommand& command, RenderPassID passID);
	void SubmitSkinned(const SkinnedDrawCommand& command, RenderPassID passID);
	void SubmitSprite(const SpriteDrawCommand& command, RenderPassID passID);
	// GPU 입자: 생성 Compute는 프레임마다 버퍼당 한 번(같은 버퍼를 다시 제출하면 덮어쓰고 reset은 합친다), 그리기는 패스마다 제출한다.
	// 그림자 패스에는 그리지 않는다. DX12에서만 동작하므로 제출 쪽이 SupportsGpuParticles로 거른다.
	void SubmitGpuParticleUpdate(GpuParticleUpdateCommand command);
	void SubmitGpuParticles(GpuParticleDrawCommand command, RenderPassID passID);
	bool SupportsGpuParticles() const;
	// 화면 깊이 파티클 충돌의 원본. 장면마다 처음 등록한 뷰포트의 G-Buffer(디퓨즈·법선·위치 이름)와 그것을 그린 카메라를 다음 프레임 Compute가 읽는다
	// (Compute가 모든 패스보다 먼저 돌아 이번 프레임 G-Buffer는 아직 없다).
	void SetParticleCollisionView(const class Scene* scene, const CameraBuffer& camera, const wstring& diffuse, const wstring& normal, const wstring& position);
	void SubmitDynamicGeometry(DynamicGeometryDrawCommand command, RenderPassID passID);
	void SubmitUIImage(const UIImageDrawCommand& command, RenderPassID passID);
	bool HasDrawCommands(RenderPassID passID) const;
	// 이번 프레임 passID에 제출된 정적 메시. 패스의 커스텀 명령 안에서만 유효하다(프레임 끝에 비운다).
	const std::vector<StaticDrawCommand>& GetStaticDrawCommands(RenderPassID passID) const;
    const std::vector<SkinnedDrawCommand>& GetSkinnedDrawCommands(RenderPassID passID) const;

#pragma endregion

#pragma region Viewport Camera Management
public:
	// viewID를 생략하면 Geometry 패스는 자기 ID를 뷰로 쓰고, 다른 패스는 자기 카메라로 이력 없이 LOD를 고른다.
	void RegisterViewportCamera(const CameraBuffer& cameraBuffer, RenderPass* renderPass, bool acceptsSceneSubmissions = true,
		RenderPassID viewID = INVALID_PASS_ID);
	// 자체 카메라가 없는 그림자 패스를 뷰의 카메라와 함께 등록한다. 카메라는 LOD 선택과 방향광 캐스케이드에 쓴다.
	// acceptsSceneSubmissions=false: 독립 프리뷰 뷰. 활성 씬(인접 씬)의 그림자 캐스터를 받지 않는다.
	void RegisterShadowPassForView(RenderPass* renderPass, const CameraBuffer& viewCamera, RenderPassID viewID, bool acceptsSceneSubmissions = true);
	void RegisterViewportCamera(RenderPass* renderPass);
	// UI 패스를 등록하되 viewCamera를 월드 앵커 투영용으로 함께 넘긴다. 이 카메라로는 씬을 제출하지 않는다.
	void RegisterUIPass(RenderPass* uiPass, const CameraBuffer& viewCamera);
	void RegisterUICanvas(class Scene* scene, entt::entity canvas, RenderPass* renderPass);
	void UnregisterViewportCamera(RenderPassID passID);
	void SetViewportCameraAttachedVFXEnabled(RenderPassID viewID, bool enabled);
	const std::vector<ViewportCameraInfo>& GetActiveViewportCameras() const { return m_ViewportCameras; }
	std::vector<ViewportCameraInfo> CollectGeometryViewportCameras() const;
	std::vector<ViewportCameraInfo> CollectSpriteViewportCameras() const;
#pragma endregion

#pragma region Binding
private:
	EResult PreparePassPipelineDesc(RenderPass* renderPass, RHIPipelineDesc& desc);
	// mirrored면 월드 행렬이 감긴 방향을 뒤집으므로 재질의 앞면 방향을 반대로 쓴다.
	EResult BindMeshPipeline(Mesh* mesh, MaterialInterface* material, ERenderPassType passType, RHIPipelineDesc& desc, class RHIPipeline** inOutLastPipeline = nullptr, bool mirrored = false, bool isTerrainGrid = true);
	EResult PrepareMeshPipelineDesc(Mesh* mesh, MaterialInterface* material, ERenderPassType passType, RHIPipelineDesc& desc, bool mirrored = false, bool isTerrainGrid = true);
public:
	EResult BindMeshPipeline(class Mesh*, class MaterialInterface*, class RenderPass*);
	EResult ValidateMeshMaterial(Mesh* mesh, MaterialInterface* material, RenderPass* renderPass);
#pragma endregion

#pragma region GPU Driven
public:
	// Geometry 패스의 정적 메시만 GPU 컬링 + 간접 드로우로 그린다(기본 꺼짐). 그림자·모션 벡터·피킹·TLAS는 항상 CPU 목록을 쓴다.
	// DirectX12이고 RHI 능력(Compute, 간접 드로우)이 있을 때만 효과가 있으며, 아니면 CPU 경로로 그린다.
	void SetGpuDrivenGeometryEnabled(bool enabled) { m_GpuDrivenGeometryEnabled = enabled; }
	bool IsGpuDrivenGeometryEnabled() const { return m_GpuDrivenGeometryEnabled; }
	const GpuDrivenStats& GetGpuDrivenStats() const { return m_GpuDrivenGeometry.GetStats(); }
	// 지난 프레임 스프라이트(파티클 포함) 그리기의 CPU 기록 시간, 인스턴스 수, 그리기 호출 수. GPU 시간은 패스 메트릭을 본다.
	// gpuInstances·gpuDraws는 GPU 입자 경로(정점 셰이더 시뮬레이션)의 인스턴스·그리기 수다.
	struct SpriteFrameStats { f64 cpuMs = 0.0; uint32 instances = 0; uint32 draws = 0; uint32 gpuInstances = 0; uint32 gpuDraws = 0; };
	SpriteFrameStats GetLastSpriteStats() const
	{
		std::lock_guard<std::mutex> lock(m_StatsMutex);
		return m_LastSpriteStats;
	}
	// 끄면 CPU 가시 수 계산·읽기 복사·비교를 건너뛴다(기본 켜짐). 저장하지 않는 측정용 설정이다.
	void SetGpuDrivenCompareEnabled(bool enabled) { m_GpuDrivenGeometry.SetCompareEnabled(enabled); }
	bool IsGpuDrivenCompareEnabled() const { return m_GpuDrivenGeometry.IsCompareEnabled(); }
#pragma endregion

#pragma region Global Material Params
public:
	static constexpr uint32 MaxGlobalMaterialParams = CameraBuffer::MaxGlobalMaterialParams;
	void SetGlobalMaterialParam(uint32 slot, const vec4& value);
	vec4 GetGlobalMaterialParam(uint32 slot) const;
	void ResetGlobalMaterialParams();
	const std::array<vec4, MaxGlobalMaterialParams>& GetGlobalMaterialParams() const { return m_GlobalMaterialParams; }
private:
	std::array<vec4, MaxGlobalMaterialParams> m_GlobalMaterialParams{};
#pragma endregion

#pragma region World Stamp Map
public:
	struct WorldStampInput
	{
		vec3 position{ 0.0f };
		f32 radius = 0.5f;
		f32 depth = 1.0f;
		f32 rim = 0.5f;
	};
	static constexpr uint32 MaxWorldStampsPerFrame = 32u;
	void AddWorldStamp(const vec3& position, f32 radius, f32 depth = 1.0f, f32 rim = 0.5f);
	void SetWorldStampRefillRate(f32 ratePerSecond);
	f32 GetWorldStampRefillRate() const { return m_WorldStampRefillRate; }
	const std::vector<WorldStampInput>& GetWorldStamps() const { return m_WorldStamps; }
private:
	std::vector<WorldStampInput> m_WorldStamps;
	f32 m_WorldStampRefillRate = 0.0f;
#pragma endregion

#pragma region Getter
public:
	class RHI* GetRHI() const { return m_RHI; }
	// Only shadow passes successfully rendered in the current frame may be sampled.
	bool HasProducedShadowPass(RenderPassID passID) const;
	const ProducedShadowOutput* GetProducedShadowOutput(RenderPassID passID) const;
	const ProducedShadowOutput* GetProducedDirectionalShadowDepth(const std::wstring& depthName) const;
    bool StartFlickerTrace(uint32 frames, float x, float y, uint32 captureLevel = 0);
    std::string FlickerTraceStatus() const;
    std::string DumpFlickerTrace();
    void TraceLightingInput(const RenderPass* pass, uint32 owner, const LightShadowData& shadow, RHITexture* atlas);
    void TraceLightingPreDraw(const RenderPass* pass);
    void TraceLightingDraw(const RenderPass* pass, uint32 expectedMode, uint32 debugOffset, uint32 lightingSize);
	RenderDelegate& GetRenderPassDelegate(RenderPassID passID)
	{
		return m_RenderPassDelegates[passID];
	}
	RenderDelegate& GetPreRenderDelegate() { return m_PreRenderDelegate; }
	ERHIType GetRHIType() const { return m_RHIType; }
#pragma endregion

#pragma region Default Shaders
public:
	// 정적 메시 섀도 패스의 엔진 기본 셰이더. 재질의 그림자 셰이더가 기본값인지 판정할 때 사용한다.
	class Shader* GetDefaultShadowDepthVertexShader();
	class Shader* GetDefaultShadowDepthPixelShader();
	// 반투명 투과율 섀도맵용 픽셀 셰이더(shadowTransmittancePS)를 쓸 수 있는지
	bool HasShadowTransmittanceShader();
	class Shader* GetDefaultShadowDepthSkinningVertexShader();
	// 섀도 패스에서 알파로 구멍을 낼 수 있는 재질인지. 알파 식을 아는 엔진 기본 GBufferPS를 쓰는 Masked 재질과
	// 셰이더 그래프가 아닌 AlphaBlend·NonPremultiplied 재질(디더링)을 지원한다. MeshRenderSystem이 반투명 캐스터 제출 여부를 정할 때도 쓴다.
	bool UsesMaskedShadow(Mesh* mesh, MaterialInterface* material);
private:
	void EnsureDefaultShaders();
	class Shader* ResolveVertexShader(Mesh* mesh, MaterialInterface* material, ERenderPassType passType);
	// 씬 색 복사본을 읽어 굴절하는 엔진 기본 머티리얼인지(glass/water/wave/ocean 픽셀 셰이더). 다층 굴절이 이 머티리얼 앞에서 복사본을 다시 만든다.
	bool RefractsSceneColor(MaterialInterface* material, ERenderPassType passType);
	// 패스를 끊고 색 복사본을 다시 만든 뒤 같은 패스를 Load로 다시 연다. 카메라·패스 상수·패스 텍스처·뷰포트는 m_PassStateRebind가 다시 묶는다.
	EResult RecopySceneColor(RenderPass* pass);
	// 패스 밖에서 호출한다. 패스의 색 복사본으로 흐린 굴절용 밉 피라미드(GetPrePassCopyMips)를 만든다. 없거나 Compute가 없으면 아무것도 하지 않는다.
	void BuildSceneColorMips(RenderPass* pass);
#pragma endregion


#pragma region Variable
private:
	class RHI* m_RHI = { nullptr };
	ERHIType m_RHIType = ERHIType::Unknown;
	GpuDrivenGeometry m_GpuDrivenGeometry;
	SpriteFrameStats m_SpriteStats;
	SpriteFrameStats m_LastSpriteStats;
	mutable std::mutex m_StatsMutex;
	bool m_GpuDrivenGeometryEnabled = false;
	RenderDelegate m_PreRenderDelegate;
	std::map<RenderPassID, RenderDelegate> m_RenderPassDelegates;
	// Render Thread 실행 큐 (RenderSnapshot / Render 동안 Render Thread만 접근)
	std::map<RenderPassID, std::vector<CustomRenderCommand>> m_CustomRenderQueues;
	// Game Thread 스테이징 큐 (Submit* / RegisterViewportCamera가 기록, CaptureFrameSnapshot에서 스냅샷으로 이관)
	std::map<RenderPassID, std::vector<CustomRenderCommand>> m_StagingCustomRenderQueues;
	std::map<RenderPassID, std::vector<StaticDrawCommand>> m_StagingStaticDrawCommands;
	std::map<RenderPassID, std::vector<FoliageDrawBatch>> m_StagingFoliageDrawCommands;
	std::map<RenderPassID, std::vector<SkinnedDrawCommand>> m_StagingSkinnedDrawCommands;
	std::map<RenderPassID, std::vector<SpriteDrawCommand>> m_StagingSpriteDrawCommands;
	std::map<RenderPassID, std::vector<GpuParticleDrawCommand>> m_StagingGpuParticleDrawCommands;
	std::vector<GpuParticleUpdateCommand> m_StagingGpuParticleUpdates;
	std::map<RenderPassID, std::vector<DynamicGeometryDrawCommand>> m_StagingDynamicGeometryDrawCommands;
	std::map<RenderPassID, std::vector<UIImageDrawCommand>> m_StagingUIImageDrawCommands;
	// Game Thread <-> Render Thread 1프레임 파이프라이닝 상태
	DoubleBufferedRenderSnapshot m_SnapshotBuffers;
	RenderThread m_RenderThread;
	std::atomic<bool> m_RenderThreadEnabled{ false };
	std::atomic<uint64> m_SubmittedSnapshotFrame{ 0u };
	std::atomic<uint64> m_RenderedSnapshotFrame{ 0u };
	bool m_HasActiveSnapshot = false;
	const RenderSceneSnapshot* m_ActiveSnapshotPtr = nullptr;
	f64 m_ActiveSnapshotTotalTime = 0.0;
private: // 순서 무관 투명·다층 굴절
	// 순서 무관 투명 패스를 그리는 동안 true. 메시 파이프라인이 머티리얼 블렌드 대신 누적 블렌드를 쓴다.
	bool m_OrderIndependentDraw = false;
	// 반투명 투과율 섀도 패스를 그리는 동안 true. 메시 파이프라인이 투과율 곱셈·최소 깊이 블렌드와 투과율 픽셀 셰이더를 쓴다.
	bool m_ShadowTransmittanceDraw = false;
	// 방향광 직교 CSM 캐스케이드를 그리는 동안 true. 상류 캐스터 Near 평면 클리핑을 끄기 위해 DepthClipEnable=false를 적용한다.
	bool m_DirectionalShadowPancaking = false;
	// 다층 굴절용. 반투명 패스를 끊고 다시 열 때 패스 상태를 다시 묶는다. 해당 패스를 그리는 동안만 설정된다.
	std::function<EResult()> m_PassStateRebind;
private: //ECS Based Render Queue
	std::map<RenderPassID, std::vector<StaticDrawCommand>> m_StaticDrawCommands;
	std::map<RenderPassID, std::vector<FoliageDrawBatch>> m_FoliageDrawCommands;
	std::map<RenderPassID, std::vector<SkinnedDrawCommand>> m_SkinnedDrawCommands;
	std::map<RenderPassID, std::vector<SpriteDrawCommand>> m_SpriteDrawCommands;
	std::map<RenderPassID, std::vector<GpuParticleDrawCommand>> m_GpuParticleDrawCommands;
	std::vector<GpuParticleUpdateCommand> m_GpuParticleUpdates;
	ResourceHandle<class Shader> m_GpuParticleVS;
	class RHIPipeline* m_GpuParticleSpawnPipeline = { nullptr };
	class RHIBuffer* m_GpuParticleEmptySurface = { nullptr }; // 표면 표가 없는 이미터용(Compute의 t6 자리를 채운다)
	bool m_GpuParticlesFailed = false; // 셰이더·파이프라인을 만들지 못하면 GPU 입자를 그리지 않는다
	struct ParticleCollisionView
	{
		const class Scene* scene = nullptr;
		wstring diffuse, normal, position;
		mat4 viewProj{ 1.0f };
		vec3 cameraPosition{ 0.0f };
	};
	std::vector<ParticleCollisionView> m_ParticleCollisionViews;        // 지난 프레임에 그린 G-Buffer(이번 Compute가 읽는다)
	std::vector<ParticleCollisionView> m_PendingParticleCollisionViews; // 이번 프레임에 그릴 G-Buffer(다음 Compute가 읽는다)
	std::vector<ParticleCollisionView> m_StagingPendingParticleCollisionViews;
	std::map<RenderPassID, std::vector<DynamicGeometryDrawCommand>> m_DynamicGeometryDrawCommands;
	std::map<RenderPassID, std::vector<UIImageDrawCommand>> m_UIImageDrawCommands;
private:
	class RenderPassManager* m_RenderPassManager = { nullptr };
private:
	struct FoliageHiZState
	{
		class RHITexture* texture = nullptr;
		mat4 prevViewProj{ 1.0f };
	};
	std::unordered_map<RenderPassID, FoliageHiZState> m_FoliageHiZ;
	std::unordered_map<RenderPassID, class RHITexture*> m_FoliageTrail;
	std::vector<ViewportCameraInfo> m_ViewportCameras;
	std::vector<ViewportCameraInfo> m_RenderViewportCameras;
	std::unordered_map<RenderPassID, std::vector<ViewportJob>> m_ViewportJobsPerPass;
	std::vector<RenderPassID> m_ProducedShadowPasses;
	std::unordered_map<RenderPassID, ProducedShadowOutput> m_ProducedShadowOutputs;
	std::vector<mat4> m_MotionPassScratchBones;
private:
	ResourceHandle<Shader> m_DefaultGBufferVS;
	ResourceHandle<Shader> m_DefaultGBufferSkinningVS;
	ResourceHandle<Shader> m_DefaultGBufferPS;
	ResourceHandle<Shader> m_DefaultVS;
	ResourceHandle<Shader> m_DefaultShadowDepthVS;
	ResourceHandle<Shader> m_DefaultShadowDepthSkinningVS;
	ResourceHandle<Shader> m_DefaultShadowDepthPS;
	ResourceHandle<Shader> m_MaskedShadowDepthVS;
	ResourceHandle<Shader> m_MaskedShadowDepthSkinningVS;
	ResourceHandle<Shader> m_MaskedShadowDepthPS;
	ResourceHandle<Shader> m_ShadowTransmittancePS;
	ResourceHandle<Shader> m_SceneColorMipsCS;
	class RHIPipeline* m_SceneColorMipsPipeline = { nullptr };
	bool m_SceneColorMipsFailed = { false };
#pragma endregion

#pragma region Terrain ColorBake
private:
	// Geometry 패스 안, 메시를 그리기 전에 부른다. 키가 바뀐 지형을 굽고 읽기 복사를 기록한다. 하나라도 기록했으면 true(패스 상태를 다시 묶어야 한다).
	bool BakeTerrainColors(const std::vector<StaticDrawCommand>& commands);
	// BeginFrame에서 부른다. 같은 프레임 슬롯이 돌아온 굽기 결과를 CPU로 옮긴다.
	void CompleteTerrainColorBakes();
	struct PendingTerrainColorBake
	{
		std::weak_ptr<TerrainColorBake> bake;
		uint64 key = 0;
		uint64 frame = 0;
		uint32 frameSlot = 0;
	};
	std::vector<PendingTerrainColorBake> m_PendingTerrainColorBakes;
	uint64 m_TerrainBakeFrame = 0;
	uint32 m_TerrainBakesThisFrame = 0;
	ResourceHandle<Shader> m_TerrainColorBakeCS;
	class RHIPipeline* m_TerrainColorBakePipeline = { nullptr };
	bool m_TerrainColorBakeFailed = { false };
#pragma endregion
private:
    struct FlickerTraceRow
    {
        uint64 frame = 0;
        uint32 slot = 0;
        uint32 owner = INVALID_SHADOW_LIGHT, producerOwner = INVALID_SHADOW_LIGHT;
        uint64 producerAtlas = 0, consumerAtlas = 0;
        uint64 producerMatrices = 0, consumerMatrices = 0;
        uint32 candidates[3]{}, batches[3]{}, instances[3]{}, skipped[3]{};
        uint32 roiX = 0, roiY = 0, format = 0, finitePixels = 0;
        double luma = 0.0, meanR = 0.0, meanG = 0.0, meanB = 0.0, meanA = 0.0;
        uint32 taggedPixels = 0, unequalRGPixels = 0, expectedDebugMode = 0, cpuDebugMode = UINT32_MAX;
        uint64 cbvAddress = 0, pipelineId = 0;
        uint64 boundColor = 0, boundScatter = 0, copiedColor = 0, copiedScatter = 0;
        double scatterMeanA = 0.0;
        uint32 scatterFormat = 0, scatterFinitePixels = 0, scatterTaggedPixels = 0;
        uint32 gpuCBVMismatchPixels = 0, cameraWitnessMissingPixels = 0;
        uint32 gpuObservedLightingWord = UINT32_MAX;
        bool scatterCopied = false;
        uint64 boundAtlas = 0, tableAtlas = 0;
        uint32 tableIndex = UINT32_MAX, boundAtlasState = 0;
        bool lightingSeen = false, copied = false;
        bool drawCopied = false, drawScatterCopied = false;
        uint32 lightingDrawCount = 0, drawFormat = 0, drawScatterFormat = 0;
        uint32 drawRoiX = 0, drawRoiY = 0;
        uint64 drawColor = 0, drawScatter = 0;
        uint32 drawFinitePixels = 0, drawScatterFinitePixels = 0;
        uint32 drawTaggedPixels = 0, drawScatterTaggedPixels = 0;
        uint32 drawEndComparedPixels = 0, drawEndDifferentPixels = 0;
        uint32 drawEndScatterComparedPixels = 0, drawEndScatterDifferentPixels = 0;
        double drawMeanR = 0.0, drawMeanG = 0.0, drawMeanB = 0.0, drawMeanA = 0.0;
        uint32 inputCopyMask = 0, bufferCopyMask = 0;
        uint32 inputFormat[4]{}, inputFinite[4]{}, inputUnlitPixels = 0;
        uint64 inputNative[4]{}, inputHash[4]{}, cpuBufferHash[3]{}, gpuBufferHash[3]{};
        uint32 inputBufferSize[3]{}, gpuDebugWord = UINT32_MAX, gpuCameraMagic = 0, gpuCameraWord = UINT32_MAX, gpuLightCount = UINT32_MAX;
        uint32 debugByteOffset = 0;
        double inputMean[4][4]{};
        bool preDrawCopied = false;
        uint32 preDrawFormat = 0, preDrawRoiX = 0, preDrawRoiY = 0;
        uint32 preDrawFinitePixels = 0, preDrawEqualsPostDrawPixels = 0;
        uint64 preDrawColor = 0;
        double preDrawMeanR = 0.0, preDrawMeanG = 0.0, preDrawMeanB = 0.0, preDrawMeanA = 0.0;
    };
    struct FlickerTraceSlot
    {
        RHIBuffer* buffer = nullptr;
        FlickerTraceRow row{};
        bool pending = false;
        bool submitted = false;
    };
    FlickerTraceSlot m_FlickerTraceSlots[MAX_SWAPCHAIN_BUFFERS]{};
    FlickerTraceRow m_FlickerTraceRow{};
    std::vector<FlickerTraceRow> m_FlickerTraceRows;
    uint32 m_FlickerTraceFrames = 0, m_FlickerTraceCaptured = 0;
    float m_FlickerTraceX = 0.55f, m_FlickerTraceY = 0.77f;
    int32 m_FlickerTraceCascade = -1;
    bool m_FlickerTraceActive = false;
    uint32 m_FlickerTraceCaptureLevel = 0;
    void BeginFlickerTraceFrame();
    void CaptureFlickerTraceRoi(const RenderPass* pass);
    void EndFlickerTraceFrame(bool submitted);
    void FreeFlickerTrace();
    void TraceShadowProducer(const RenderPass* pass, const ProducedShadowOutput& output, RHITexture* atlas);
    void TraceShadowBatch(uint32 instances, bool skipped) noexcept;

};
END
