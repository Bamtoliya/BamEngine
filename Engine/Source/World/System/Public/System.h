#pragma once

#include "Base.h"
#include "SystemPhase.h"
#include <entt/core/type_info.hpp>
#include <entt/entity/registry.hpp>
#include <typeinfo>
#include <vector>

BEGIN(Engine)
class Scene;

namespace Detail
{
	ENGINE_API void RegisterSystemTypeAlias(const std::type_info& typeInfo, entt::id_type typeHash);
	[[nodiscard]] ENGINE_API entt::id_type ResolveSystemTypeAlias(const std::type_info& typeInfo);
}

struct ENGINE_API ComponentAccessDesc
{
	std::vector<entt::id_type> ReadComponents;
	std::vector<entt::id_type> WriteComponents;
	std::vector<entt::id_type> RunAfter;
	std::vector<entt::id_type> RunBefore;
	bool MainThreadOnly = true;

	template<typename T>
	ComponentAccessDesc& Read()
	{
		ReadComponents.push_back(entt::type_hash<T>::value());
		return *this;
	}

	template<typename T>
	ComponentAccessDesc& Write()
	{
		WriteComponents.push_back(entt::type_hash<T>::value());
		return *this;
	}

	template<typename T>
	ComponentAccessDesc& After()
	{
		const entt::id_type typeHash = entt::type_hash<T>::value();
		Detail::RegisterSystemTypeAlias(typeid(T), typeHash);
		RunAfter.push_back(typeHash);
		return *this;
	}

	template<typename T>
	ComponentAccessDesc& Before()
	{
		const entt::id_type typeHash = entt::type_hash<T>::value();
		Detail::RegisterSystemTypeAlias(typeid(T), typeHash);
		RunBefore.push_back(typeHash);
		return *this;
	}

	ComponentAccessDesc& AllowParallel(bool parallel = true) noexcept
	{
		MainThreadOnly = !parallel;
		return *this;
	}
};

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

	// 시스템이 읽고 쓰는 컴포넌트와 명시적 실행 순서를 선언한다.
	virtual ComponentAccessDesc GetAccessDesc() const { return {}; }

	[[nodiscard]] entt::id_type GetSystemTypeId() const noexcept { return m_SystemTypeId; }
	void SetSystemTypeId(entt::id_type typeId) noexcept { m_SystemTypeId = typeId; }

private:
	bool m_IsActive = true;
	entt::id_type m_SystemTypeId = 0;
};
END
