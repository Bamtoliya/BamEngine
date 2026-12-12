#pragma once

#include "System.h"

BEGIN(Engine)

class ENGINE_API AudioSystem final : public ISystem
{
private:
	AudioSystem() = default;
	~AudioSystem() override = default;
	EResult Initialize(void* arg = nullptr);

public:
	static AudioSystem* Create(void* arg = nullptr);
	virtual void Free() override;

public:
	void OnLateUpdate(entt::registry& globalRegistry, const std::vector<Scene*>& activeScenes, f32 dt) override;

private:
	bool UpdateListener(entt::registry& registry);
	void UpdateSources(entt::registry& registry);

	vec3 m_LastListenerPosition{ 0.f };
	bool m_HadActiveListener = false;
};

END