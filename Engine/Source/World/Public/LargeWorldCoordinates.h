#pragma once

#include "ComponentAnnotations.h"
#include "Engine_API.h"
#include "Types.h"

#include <entt/entity/entity.hpp>
#include <entt/entity/registry.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

namespace Engine
{
	class Scene;

	// Dual-Precision Large World Coordinates (LWC) floating-origin descriptor.
	// Keeps local TransformComponent::position in float32 near the active origin while
	// preserving double-precision absolute world positions and camera-relative GPU transforms.
	struct ENGINE_API LargeWorldOrigin
	{
		glm::dvec3 Origin{ 0.0, 0.0, 0.0 };

		[[nodiscard]] bool IsZero() const noexcept
		{
			return Origin.x == 0.0 && Origin.y == 0.0 && Origin.z == 0.0;
		}

		[[nodiscard]] glm::vec3 ToLocalFloat(const glm::dvec3& worldPos) const noexcept;
		[[nodiscard]] glm::dvec3 ToWorldDouble(const glm::vec3& localPos) const noexcept;
		void RebaseToNewOrigin(const glm::dvec3& newOrigin, glm::vec3& inOutLocalPos) const noexcept;

		[[nodiscard]] static glm::mat4 ToCameraRelativeMatrix(
			const glm::dvec3& objectWorldPos,
			const glm::quat& rotation,
			const glm::vec3& scale,
			const glm::dvec3& cameraWorldPos) noexcept;

		[[nodiscard]] static glm::mat4 ToCameraRelativeMatrix(
			const glm::dmat4& objectWorldMatrix,
			const glm::dvec3& cameraWorldPos) noexcept;
	};

	// Optional double-precision absolute world position component for large worlds (50km+).
	// Coexists with float32 TransformComponent::position for 100% backward source compatibility.
	STRUCT(COMPONENT, DISPLAY_NAME("STRUCT_LARGE_WORLD_POSITION"), CATEGORY("CATEGORY_CORE"))
	struct ENGINE_API LargeWorldPositionComponent
	{
		REFLECT_BODY()

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_WORLD_POSITION"), CATEGORY("CATEGORY_TRANSFORM"))
		glm::dvec3 WorldPosition{ 0.0, 0.0, 0.0 };

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_SYNC_FROM_LOCAL_TRANSFORM"), CATEGORY("CATEGORY_TRANSFORM"))
		bool SyncFromLocalTransform = false;
	};

	// Registry / Scene floating-origin context accessors.
	[[nodiscard]] ENGINE_API LargeWorldOrigin GetWorldOrigin(const entt::registry& registry) noexcept;
	[[nodiscard]] ENGINE_API LargeWorldOrigin GetWorldOrigin(const Scene& scene) noexcept;
	ENGINE_API void SetWorldOrigin(entt::registry& registry, const glm::dvec3& origin);
	ENGINE_API void SetWorldOrigin(Scene& scene, const glm::dvec3& origin);

	// Double-precision world-position helpers and deterministic world origin rebasing.
	[[nodiscard]] ENGINE_API glm::dvec3 GetWorldPositionDouble(
		const entt::registry& registry,
		entt::entity entity,
		const glm::dvec3& origin = glm::dvec3(0.0));

	ENGINE_API bool SetWorldPositionDouble(
		entt::registry& registry,
		entt::entity entity,
		const glm::dvec3& worldPos,
		const glm::dvec3& origin = glm::dvec3(0.0));

	ENGINE_API bool ShiftWorldOrigin(entt::registry& registry, const glm::dvec3& newOrigin);
	ENGINE_API bool ShiftWorldOrigin(Scene& scene, const glm::dvec3& newOrigin);
}
