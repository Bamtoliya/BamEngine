#pragma once

#include "Engine_API.h"
#include "Macro.h"
#include "Types.h"
#include "SystemManager.h"

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <typeindex>
#include <utility>
#include <vector>

BEGIN(Engine)

using RuntimeSystemHandle = uint64;
inline constexpr RuntimeSystemHandle InvalidRuntimeSystemHandle = 0;

// RuntimeSystemManifest의 등록 단계(업데이트 순서 슬롯).
enum class ERuntimeSystemSlot : uint8
{
	PostTransform = 0,
	Rendering,
	Effects,
	Network,
	Navigation,
	World,
	PostAll
};

// 시스템이 활성화될 호스트 대상 비트마스크.
enum class ERuntimeSystemTarget : uint8
{
	None = 0,
	Editor = 1 << 0,
	Client = 1 << 1,
	Common = 1 << 2,
	All = Editor | Client | Common
};

struct RuntimeSystemRegistration
{
	std::string Name;
	std::string Owner;
	ERuntimeSystemSlot Slot = ERuntimeSystemSlot::PostAll;
	int32 Priority = 0;
	uint8 TargetMask = static_cast<uint8>(ERuntimeSystemTarget::All);
	std::type_index TypeIndex = std::type_index(typeid(void));
	std::function<bool(SystemManager&)> Factory;
};

// 코어(RuntimeSystemManifest)가 개별 도메인 시스템 헤더를 직접 포함하지 않도록
// 모듈/플러그인이 자신의 ECS System 생성 팩토리와 슬롯·우선순위를 등록하는 레지스트리.
class ENGINE_API RuntimeSystemRegistry
{
public:
	static RuntimeSystemHandle Register(RuntimeSystemRegistration registration);

	template<typename SystemType>
	static RuntimeSystemHandle RegisterSystem(
		std::string name,
		ERuntimeSystemSlot slot,
		int32 priority = 0,
		uint8 targetMask = static_cast<uint8>(ERuntimeSystemTarget::All))
	{
		RuntimeSystemRegistration reg;
		reg.Name = std::move(name);
		reg.Slot = slot;
		reg.Priority = priority;
		reg.TargetMask = targetMask;
		reg.TypeIndex = std::type_index(typeid(SystemType));
		reg.Factory = [](SystemManager& manager) -> bool
		{
			return manager.AddSystem<SystemType>() != nullptr;
		};
		return Register(std::move(reg));
	}

	static bool Unregister(RuntimeSystemHandle handle);
	static std::size_t UnregisterByOwner(std::string_view owner);
	[[nodiscard]] static std::vector<std::string> GetSystemNamesByOwner(std::string_view owner);
	static bool ApplySlot(SystemManager& manager, ERuntimeSystemSlot slot, ERuntimeSystemTarget target);
	static bool VisitSlot(
		ERuntimeSystemSlot slot,
		ERuntimeSystemTarget target,
		const std::function<bool(const RuntimeSystemRegistration&)>& visitor);
	static std::size_t GetRegisteredCount();
	static bool IsRegistered(std::string_view name);
};

// 정적 초기화 또는 플러그인 수명 주기에 맞춰 시스템을 자동 등록/해제하는 RAII 가드.
class ENGINE_API ScopedRuntimeSystemRegistrar final
{
public:
	explicit ScopedRuntimeSystemRegistrar(RuntimeSystemRegistration registration);
	~ScopedRuntimeSystemRegistrar();

	ScopedRuntimeSystemRegistrar(const ScopedRuntimeSystemRegistrar&) = delete;
	ScopedRuntimeSystemRegistrar& operator=(const ScopedRuntimeSystemRegistrar&) = delete;

	[[nodiscard]] RuntimeSystemHandle GetHandle() const noexcept { return m_Handle; }

private:
	RuntimeSystemHandle m_Handle = InvalidRuntimeSystemHandle;
};

END
