#pragma once

#include "System.h"
#include "TransformComponent.h"

BEGIN(Engine)
struct WorldTransformComponent;
class ENGINE_API TransformSystem : public ISystem
{
private:
	TransformSystem() {};
	virtual ~TransformSystem() = default;
	EResult Initialize(void* arg = nullptr);
public:
	static TransformSystem* Create(void* arg = nullptr);
	virtual void Free() override;
public:
	virtual void OnLateUpdate(entt::registry& globalRegistry, const std::vector<Scene*>& activeScenes, f32 dt) override;
	virtual ComponentAccessDesc GetAccessDesc() const override;
	static bool UpdateWorld(TransformComponent& transform, const glm::mat4& parentWorld, WorldTransformComponent& worldTransform);
	static bool UpdateRootWorld(TransformComponent& transform, WorldTransformComponent& worldTransform);
	// Commits synchronized components and world caches only after the complete graph succeeds.
	static bool UpdateHierarchy(entt::registry& registry);
	static bool TryGetWorldMatrix(const entt::registry& registry, entt::entity entity, glm::mat4& matrix);
	static bool TryComposeWorld(const TransformComponent& transform, const glm::mat4& parent, glm::mat4& matrix);
	static bool TryGetLocalMatrix(const glm::mat4& parent, ETransformAbsolute flags, const glm::mat4& desiredWorld, glm::dmat4& local);
	static bool TryAssignLocalMatrix(TransformComponent& candidate, const glm::dmat4& local);
	static bool TryCommitTransform(entt::registry& registry, entt::entity entity, TransformComponent candidate);
	static bool TrySetAbsolute(entt::registry& registry, entt::entity entity, ETransformAbsolute flags);

	// Dual-precision Large World Coordinates helpers.
	[[nodiscard]] static glm::dvec3 GetWorldPositionDouble(
		const entt::registry& registry,
		entt::entity entity,
		const glm::dvec3& origin = glm::dvec3(0.0));
	static bool SetWorldPositionDouble(
		entt::registry& registry,
		entt::entity entity,
		const glm::dvec3& worldPos,
		const glm::dvec3& origin = glm::dvec3(0.0));
	static bool ShiftWorldOrigin(Scene& scene, const glm::dvec3& newOrigin);
	static bool ShiftWorldOrigin(entt::registry& registry, const glm::dvec3& newOrigin);
};
END
