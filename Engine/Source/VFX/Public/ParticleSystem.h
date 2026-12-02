#pragma once

#include "System.h"
#include "CameraBuffer.h"
#include "ResourceHandle.h"
#include <string>

BEGIN(Engine)
class Scene;
class ParticleEffect;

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
	virtual void OnUpdate(entt::registry& registry, const vector<Scene*>& activeScenes, f32 dt) override;
	virtual void OnSubmit(entt::registry& registry, const vector<Scene*>& activeScenes, f32 dt) override;

	// 독립 씬(프리뷰 뷰포트 등)용 시뮬레이션 및 렌더링 제출 정적 함수
	static void SimulateSceneParticles(Scene* scene, f32 dt);
	static void SubmitSceneParticles(Scene* scene, const CameraBuffer& cameraBuffer, uint32 targetPassId);
	// 메시→파티클 변환: source의 정적 메시 표면에서 effect의 MeshSurface 이미터가 파티클을 내보내고, duration초 동안 source의
	// 디졸브(ApplyMeshToParticlesProgress)를 0에서 1로 진행한다. 변환 이펙트 엔티티를 돌려주며 실패하면 entt::null.
	// 같은 source의 이전 변환은 지우고 새로 시작한다. 디졸브를 읽는 머티리얼(Shader.InstanceCustomData)이 있어야 메시가 사라져 보인다.
	static entt::entity StartMeshToParticles(Scene* scene, entt::entity source, const ResourceHandle<ParticleEffect>& effect, f32 duration);
	// owner와 그 자손 중 정적 메시가 있는 첫 엔티티. name이 비어 있지 않으면 이름이 같은 엔티티만 찾는다. 없으면 entt::null.
	static entt::entity FindMeshSurfaceSource(entt::registry& world, entt::entity owner, const std::string& name);
	// effect의 MeshSurface 이미터가 source 메시 표면의 디졸브 경계에서 생성하도록 연결한다. 경계 노이즈는 source 머티리얼 텍스처 슬롯 1이다.
	// 노이즈를 읽지 못하면 false이고 표면 전체에서 생성한다. 진행도는 ApplyMeshToParticlesProgress로 정한다(StartMeshToParticles·에디터 미리보기 공용).
	static bool PrepareMeshToParticles(struct StaticMeshRendererComponent& source, struct ParticleEffectComponent& effect);
	// 진행도 0~1을 디졸브 경계 값으로 바꿔 effect의 경계 필터와 source의 customData.x(경계)·y(띠 폭)에 쓴다.
	static void ApplyMeshToParticlesProgress(struct StaticMeshRendererComponent& source, struct ParticleEffectComponent& effect, f32 progress);
	static void UpdateEffectComponent(Scene* scene, struct ParticleEffectComponent& effectComp, const struct WorldTransformComponent& transform, f32 dt);

private:
	static void UpdateMeshToParticles(Scene* scene, f32 dt);
	static void UpdateEmitter(Scene* scene, struct ParticleEmitterComponent& emitter, const struct WorldTransformComponent& transform, f32 dt);
	static void SpawnParticle(struct ParticleEmitterComponent& emitter, const struct WorldTransformComponent& transform);
	static void SpawnEffectParticle(const struct ParticleEmitterData& emitterData, struct ParticleEmitterInstance& inst, const struct WorldTransformComponent& transform, const vec3* overridePos = nullptr, const vec3* overrideDir = nullptr, const vec3* inheritedVel = nullptr, const struct MeshSurfaceSample* surfaceSample = nullptr);

	virtual uint8 GetExecutionPhases() const override { return static_cast<uint8>(ESystemPhase::Presentation); }
};
END
