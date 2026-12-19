#pragma once

#include "Engine_API.h"
#include "Macro.h"
#include <entt/entity/entity.hpp>
#include <cstdint>
#include <functional>
#include <type_traits>

BEGIN(Engine)

class Scene;

struct SceneHandle
{
	std::uint32_t index = 0;
	std::uint32_t generation = 0;

	constexpr bool IsNull() const noexcept { return index == 0 || generation == 0; }
	constexpr bool operator==(const SceneHandle&) const noexcept = default;
};

namespace SceneHandleRegistry
{
	ENGINE_API SceneHandle RegisterScene(Scene* scene) noexcept;
	ENGINE_API void UnregisterScene(SceneHandle handle) noexcept;
	ENGINE_API Scene* ResolveScene(SceneHandle handle) noexcept;
}

class ENGINE_API Entity
{
public:
	constexpr Entity() noexcept = default;
	constexpr Entity(entt::entity handle, SceneHandle sceneHandle) noexcept
		: m_EntityHandle(handle), m_SceneHandle(sceneHandle) {}
	Entity(entt::entity handle, Scene* scene) noexcept;

	constexpr Entity(const Entity&) noexcept = default;
	constexpr Entity& operator=(const Entity&) noexcept = default;
	constexpr Entity(Entity&&) noexcept = default;
	constexpr Entity& operator=(Entity&&) noexcept = default;
	~Entity() = default;

	[[nodiscard]] static constexpr Entity Null() noexcept { return Entity{}; }

	[[nodiscard]] bool IsValid() const noexcept;
	[[nodiscard]] explicit operator bool() const noexcept { return IsValid(); }
	[[nodiscard]] constexpr bool IsNull() const noexcept { return m_EntityHandle == entt::null || m_SceneHandle.IsNull(); }

	[[nodiscard]] constexpr entt::entity GetEntityHandle() const noexcept { return m_EntityHandle; }
	[[nodiscard]] constexpr SceneHandle GetSceneHandle() const noexcept { return m_SceneHandle; }
	[[nodiscard]] Scene* GetScene() const noexcept;

	constexpr bool operator==(const Entity& other) const noexcept = default;

	// Include Scene.h for these templates. Add requires an absent component, Get an existing one.
	template<typename T, typename... Args>
	T& AddComponent(Args&&... args) const;
	template<typename T>
	T& GetComponent() const;
	template<typename T>
	T* TryGetComponent() const;
	template<typename T>
	bool HasComponent() const;
	template<typename T>
	void RemoveComponent() const;

private:
	entt::entity m_EntityHandle = entt::null;
	SceneHandle m_SceneHandle{};
};

using EntityHandle = Entity;

static_assert(sizeof(EntityHandle) <= 16, "EntityHandle must be <= 16 bytes.");
static_assert(std::is_trivially_copyable_v<EntityHandle>, "EntityHandle must be trivially copyable.");

END

namespace std
{
	template<>
	struct hash<Engine::Entity>
	{
		size_t operator()(const Engine::Entity& entity) const noexcept
		{
			const uint64_t a = static_cast<uint64_t>(entt::to_integral(entity.GetEntityHandle()));
			const auto scene = entity.GetSceneHandle();
			const uint64_t b = (static_cast<uint64_t>(scene.index) << 32) | static_cast<uint64_t>(scene.generation);
			return hash<uint64_t>{}(a ^ (b + 0x9e3779b97f4a7c15ULL + (a << 6) + (a >> 2)));
		}
	};
}
