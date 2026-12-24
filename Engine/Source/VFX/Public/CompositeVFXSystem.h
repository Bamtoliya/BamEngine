#pragma once

#include "System.h"
#include "CameraBuffer.h"
#include "Light.h"
#include <span>

BEGIN(Engine)

class Scene;
struct CompositeVFXComponent;
struct DecalDrawData;
class ENGINE_API CompositeVFXSystem : public ISystem
{
private:
	CompositeVFXSystem() = default;
	virtual ~CompositeVFXSystem() = default;
	EResult Initialize(void* arg = nullptr);

public:
	static CompositeVFXSystem* Create(void* arg = nullptr);
	virtual void Free() override;

public:
	virtual void OnUpdate(entt::registry& registry, const std::vector<Scene*>& activeScenes, f32 dt) override;
	virtual void OnSubmit(entt::registry& registry, const std::vector<Scene*>& activeScenes, f32 dt) override;

	// 독립 씬(이펙트 에디터 프리뷰 뷰포트 등)용 시뮬레이션 및 렌더링 제출 함수
	static void SimulateSceneVFX(Scene* scene, f32 dt);
	static void SubmitSceneVFX(Scene* scene, const CameraBuffer& cameraBuffer, uint32 targetPassId, bool allowCameraAttached = true);
	static void RefreshFlashLight(CompositeVFXComponent& vfxComp);
	static uint32 CollectFlashLights(const Scene& scene, std::span<GPULight> output);
	// 재생 중인 데칼 트랙을 투영 데칼로 output 뒤에 붙인다. 정렬 순서는 0이며 같은 순서의 DecalComponent 뒤에 그린다.
	static void CollectDecals(const Scene& scene, std::vector<DecalDrawData>& output);

private:
	static void UpdateVFXEntity(Scene* scene, entt::entity entity, struct CompositeVFXComponent& vfxComp, const struct WorldTransformComponent& transform, f32 dt);

	virtual uint8 GetExecutionPhases() const override { return static_cast<uint8>(ESystemPhase::All); }
};

END
