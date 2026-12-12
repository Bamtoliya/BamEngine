#pragma once

#include "System.h"

BEGIN(Engine)

class ENGINE_API LightSystem final : public ISystem
{
private:
	LightSystem() = default;
	~LightSystem() override = default;
	EResult Initialize(void* arg = nullptr);
public:
	static LightSystem* Create(void* arg = nullptr);
	virtual void Free();

public:
	void OnUpdate(entt::registry& globalRegistry, const std::vector<Scene*>& activeScenes, f32 dt) override;
	void OnLateUpdate(entt::registry& globalRegistry, const std::vector<Scene*>& activeScenes, f32 dt) override;
	static void UpdateLights(entt::registry& registry);
};

END
