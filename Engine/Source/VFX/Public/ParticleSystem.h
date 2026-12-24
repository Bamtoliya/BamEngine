#pragma once

#include "System.h"
#include "CameraBuffer.h"
#include "ResourceHandle.h"
#include <string>

BEGIN(Engine)
class Scene;
class ParticleEffect;
class Mesh;
class MaterialInterface;

// 런타임 메시→파티클 변환 설정(노티파이가 채운다). 에디터 미리보기의 같은 이름 항목과 뜻이 같다.
struct MeshToParticlesSettings
{
	f32 holdTime = 0.0f; // 메시가 사라진 뒤 입자가 표면 모양으로 멈춰 있는 시간(초)
	f32 duration = 2.0f; // 그 뒤 노이즈 순서로 모두 풀리는 데 걸리는 시간(초)
	f32 colorBlendTime = 0.5f; // 풀린 입자가 표면 색에서 이미터 색으로 넘어가는 시간(초). 0이면 바로 이미터 색
	f32 autoSize = 1.5f; // 입자 크기 = √(표면적 ÷ 입자 수) × 이 값. 0이면 이미터 크기 그대로
};

class ENGINE_API ParticleSystem : public ISystem
{
private:
	ParticleSystem() = default;
	virtual ~ParticleSystem() = default;
	EResult Initialize(void* arg = nullptr);

public:
	static ParticleSystem* Create(void* arg = nullptr);
	virtual void Free() override;

public:
	virtual void OnUpdate(entt::registry& registry, const std::vector<Scene*>& activeScenes, f32 dt) override;
	virtual void OnSubmit(entt::registry& registry, const std::vector<Scene*>& activeScenes, f32 dt) override;
	virtual ComponentAccessDesc GetAccessDesc() const override;

	// 독립 씬(프리뷰 뷰포트 등)용 시뮬레이션 및 렌더링 제출 정적 함수
	static void SimulateSceneParticles(Scene* scene, f32 dt);
	static void SubmitSceneParticles(Scene* scene, const CameraBuffer& cameraBuffer, uint32 targetPassId, bool allowCameraAttached = true);
	// 지난 호출 이후 누적된 파티클 CPU 비용(모든 씬·미리보기 포함)을 돌려주고 0으로 되돌린다. 메트릭 패널이 매 프레임 부른다.
	// particles는 시뮬레이션 직후 살아 있는 입자 수의 합이라, 한 프레임에 여러 번 시뮬레이션하면(미리보기 되감기) 그만큼 커진다.
	// gpuParticles는 GPU 버퍼에 올라간 입자 수(이미 수명이 끝난 입자 포함)다.
	// culledEffects: 시뮬레이션 거리 밖이라 멈춘 이미터·이펙트 수, budgetLimited: 전역 CPU 입자 예산 때문에 새 방출을 멈췄다
	struct FrameStats { f64 simulateMs = 0.0; f64 submitMs = 0.0; uint64 particles = 0; uint64 gpuParticles = 0; uint64 culledEffects = 0; bool budgetLimited = false; };
	static FrameStats ConsumeFrameStats();
	// 메시→파티클 변환(즉시 교체): source의 메시 렌더러(정적·스킨드)를 끄고, 그 표면 모양으로 effect의 MeshSurface 이미터 입자를 전부 만들어
	// settings.holdTime초 멈춰 둔 뒤 settings.duration초에 걸쳐 노이즈 순서로 날린다. 스킨드는 시작 순간 애니메이터 포즈의 스냅샷이다.
	// 변환 이펙트 엔티티를 돌려주며 실패하면 entt::null. 같은 source의 이전 변환은 지우고 새로 시작한다. 숨긴 렌더러는 다시 켜지 않는다.
	// 프로젝트 예산(ProjectSettings::MeshToParticles*). 변환마다 MeshSurface 이미터의 입자 수를 maxParticles로 자르고,
	// 진행 중인 변환이 maxConcurrent개면 새 변환을 시작하지 않는다(메시는 그대로 보인다). 0이면 제한 없음.
	static void SetMeshToParticlesBudget(uint32 maxParticles, uint32 maxConcurrent);
	static uint32 GetMeshToParticlesMaxParticles();
	// 규모 예산(ProjectSettings::ParticleMaxCpuParticles·ParticleSimulationDistance). 0이면 제한 없음.
	// maxCpuParticles: 씬 전체 CPU 입자가 이 수 이상이면 새 연속 방출·이벤트 생성을 멈춘다(GPU 입자, 메시→파티클 표면 입자는 제외).
	// simulationDistance: 모든 카메라에서 이보다 먼 무한 반복 이펙트·단일 이미터·반복 복합 VFX는 갱신을 멈춘다.
	static void SetScaleBudget(uint32 maxCpuParticles, f32 simulationDistance);
	static bool IsBeyondSimulationDistance(const vec3& worldPosition);
	static entt::entity StartMeshToParticles(Scene* scene, entt::entity source, const ResourceHandle<ParticleEffect>& effect, const MeshToParticlesSettings& settings);
	// owner와 그 자손 중 정적 또는 스킨드 메시가 있는 첫 엔티티. name이 비어 있지 않으면 이름이 같은 엔티티만 찾는다. 없으면 entt::null.
	static entt::entity FindMeshSurfaceSource(entt::registry& world, entt::entity owner, const std::string& name);
	// effect의 MeshSurface 이미터가 mesh 표면의 경계에서 생성하도록 연결한다(정적·스킨드). 경계 노이즈는 material 텍스처 슬롯 1,
	// 입자 색은 material의 baseColor다. 노이즈를 읽지 못하면 false이고 UV 해시를 순서로 쓴다. 스킨드 포즈는 surfaceEdge.skinPose에 따로 넣는다.
	// 진행도는 ApplyMeshToParticlesProgress로 정한다(StartMeshToParticles·에디터 미리보기 공용).
	static bool PrepareMeshToParticles(const ResourceHandle<Mesh>& mesh, const MaterialInterface* material, struct ParticleEffectComponent& effect);
	// 진행도 0~1을 경계 값으로 바꿔 effect의 경계 필터에 쓰고, sourceCustomData가 있으면 x(경계)·y(띠 폭)에 쓴다(디졸브 머티리얼용).
	// surfaceEdge.started는 progress > 0으로 둔다. 교체 시점을 따로 정하려면 호출 뒤 덮어쓴다.
	static void ApplyMeshToParticlesProgress(struct ParticleEffectComponent& effect, f32 progress, vec4* sourceCustomData = nullptr);
	// 메시 조각화: source를 정점 공유 없는 삼각형 조각 메시로 복사해 등록한다. 위치·법선·UV는 그대로라 움직이기 전에는 원본과 같다.
	// 삼각형마다 UV1 = (출발 순서 = 중심 UV의 노이즈, 바깥 방향 = 면 법선의 수평 방위각[라디안]). 셰이더가 이 값으로 조각을 옮긴다.
	// 노이즈가 없으면 출발 순서는 난수. 같은 원본·같은 노이즈면 이미 만든 메시를 돌려준다. 상주하지 않았거나 원본 스트림이 없으면 빈 핸들.
	// 조각화 머티리얼 그래프가 출발 순서에 곱하는 값. 입자 경계(ParticleSurfaceEdgeFilter::orderScale)도 같은 값을 써야 조각과 함께 나온다.
	static constexpr f32 MeshFragmentOrderScale = 0.6f;
	static ResourceHandle<Mesh> CreateFragmentMesh(const Mesh& source, const struct ParticleSurfaceEdgeFilter& edge);
	static void UpdateEffectComponent(Scene* scene, struct ParticleEffectComponent& effectComp, const struct WorldTransformComponent& transform, f32 dt);
	// sendCollisionEvents를 켠 이미터의 이번 갱신 충돌을 entity의 EventBindingComponent에 Particle.Collision으로 보낸다(이미터마다 maxCollisionEventsPerFrame개까지).
	// 바인딩이 엔티티를 지우거나 컴포넌트를 바꿀 수 있으므로 보낼 이벤트를 먼저 복사하고, 엔티티 순회 밖에서 부른다. entity가 지워지면 멈추고 false를 돌려준다.
	static bool DispatchCollisionEvents(Scene& scene, entt::entity entity, const class ParticleEffect& effect, const std::vector<struct ParticleEmitterInstance>& instances);

private:
	static void UpdateMeshToParticles(Scene* scene, f32 dt);
	static void UpdateEmitter(Scene* scene, struct ParticleEmitterComponent& emitter, const struct WorldTransformComponent& transform, f32 dt);
	static void SpawnParticle(struct ParticleEmitterComponent& emitter, const struct WorldTransformComponent& transform);
	static void SpawnEffectParticle(const struct ParticleEmitterData& emitterData, struct ParticleEmitterInstance& inst, const struct WorldTransformComponent& transform, const vec3* overridePos = nullptr, const vec3* overrideDir = nullptr, const vec3* inheritedVel = nullptr, const struct MeshSurfaceSample* surfaceSample = nullptr);

	virtual uint8 GetExecutionPhases() const override { return static_cast<uint8>(ESystemPhase::Presentation); }
};
END
