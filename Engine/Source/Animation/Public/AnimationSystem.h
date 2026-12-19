#pragma once

#include "System.h"

BEGIN(Engine)

class ENGINE_API AnimationSystem : public ISystem
{
private:
	AnimationSystem() = default;
	virtual ~AnimationSystem() = default;
	EResult Initialize(void* arg = nullptr) { return EResult::Success; }

public:
	static AnimationSystem* Create(void* arg = nullptr);
#if BAM_EDITOR
	static void PrepareSceneControllerResources(const Scene& scene);
#else
	static void PrepareSceneControllerResources(const Scene&) {}
#endif
	virtual void Free() override {}
	virtual void OnUpdate(entt::registry& registry, const std::vector<Scene*>& activeScenes, f32 dt) override;
	virtual ComponentAccessDesc GetAccessDesc() const override;
};

END
