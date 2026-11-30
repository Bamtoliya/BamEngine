#pragma once

#include "System.h"
#include "ActionTimelineAsset.h"

BEGIN(Engine)

struct AnimatorComponent;

// 레이어 노티파이를 Animator에 적용한다. 같은 이름 레이어가 없으면 만들고, 노티파이에 지정된 클립·마스크·반복 여부를 반영한 뒤 처음부터 재생한다.
// clip이 비어 있고 레이어에도 클립이 없으면 재생하지 않고 false를 돌려준다. 런타임 타임라인과 에디터 미리보기가 같이 쓴다.
ENGINE_API bool StartAnimatorLayerNotify(AnimatorComponent& animator, const AnimNotifyData& notify, const ResourceHandle<Animation>& clip);

class ENGINE_API ActionTimelineSystem : public ISystem
{
private:
	ActionTimelineSystem() = default;
	virtual ~ActionTimelineSystem() = default;
	EResult Initialize(void* arg = nullptr) { return EResult::Success; }

public:
	static ActionTimelineSystem* Create(void* arg = nullptr);
	static void PrepareSceneResources(const Scene& scene);
	virtual void Free() override {}
	virtual void OnUpdate(entt::registry& registry, const vector<Scene*>& activeScenes, f32 dt) override;
	virtual uint8 GetExecutionPhases() const override { return static_cast<uint8>(ESystemPhase::Gameplay); }
};

END
