#pragma once

#include "Base.h"
#include "SystemPhase.h"
#include <entt/entity/registry.hpp>
#include <vector>

BEGIN(Engine)
class Scene;

class ENGINE_API ISystem : public Base
{
public:
	virtual ~ISystem() = default;

	virtual void OnAwake() {}
	virtual void OnInitialize() {}

	virtual void OnUpdate(entt::registry& registry, const std::vector<Scene*>& activeScenes, f32 dt) {}
	virtual void OnFixedUpdate(entt::registry& registry, const std::vector<Scene*>& activeScenes, f32 dt) {}
	virtual void OnPostFixedUpdate(entt::registry& registry, const std::vector<Scene*>& activeScenes, f32 dt) {}
	virtual void OnLateUpdate(entt::registry& registry, const std::vector<Scene*>& activeScenes, f32 dt) {}

	virtual void OnSubmit(entt::registry& registry, const std::vector<Scene*>& activeScenes, f32 dt) {}

	virtual void OnDestroy() {}
	virtual void OnFree() {}

	bool IsActive() const { return m_IsActive; }
	void SetActive(bool active) { m_IsActive = active; }
	void ToggleActive() { m_IsActive = !m_IsActive; }

	//이 시스템이 실행되는 페이즈 (기본값: Gameplay)
	virtual uint8 GetExecutionPhases() const { return static_cast<uint8>(ESystemPhase::Gameplay); }

private:
	bool m_IsActive = true;
};
END
