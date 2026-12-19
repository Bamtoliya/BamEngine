#include "LargeWorldCoordinates.h"

#include "HierarchyComponent.h"
#include "Scene.h"
#include "TransformComponent.h"
#include "TransformSystem.h"
#include "WorldTransformComponent.h"

#include <glm/gtc/matrix_transform.hpp>

#include <cmath>

namespace Engine
{
	namespace LargeWorldDetail
	{
		[[nodiscard]] inline bool IsFiniteDouble(const glm::dvec3& value) noexcept
		{
			return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
		}

		[[nodiscard]] inline bool IsNonZeroDouble(const glm::dvec3& value) noexcept
		{
			return value.x != 0.0 || value.y != 0.0 || value.z != 0.0;
		}

		[[nodiscard]] inline glm::dvec3 ResolveEffectiveOrigin(
			const entt::registry& registry,
			const glm::dvec3& explicitOrigin) noexcept
		{
			if (IsNonZeroDouble(explicitOrigin))
				return explicitOrigin;

			if (const auto* ctxOrigin = registry.ctx().find<LargeWorldOrigin>())
				return ctxOrigin->Origin;

			return glm::dvec3(0.0);
		}
	}

	glm::vec3 LargeWorldOrigin::ToLocalFloat(const glm::dvec3& worldPos) const noexcept
	{
		const glm::dvec3 delta = worldPos - Origin;
		return glm::vec3(
			static_cast<float>(delta.x),
			static_cast<float>(delta.y),
			static_cast<float>(delta.z));
	}

	glm::dvec3 LargeWorldOrigin::ToWorldDouble(const glm::vec3& localPos) const noexcept
	{
		return Origin + glm::dvec3(
			static_cast<double>(localPos.x),
			static_cast<double>(localPos.y),
			static_cast<double>(localPos.z));
	}

	void LargeWorldOrigin::RebaseToNewOrigin(const glm::dvec3& newOrigin, glm::vec3& inOutLocalPos) const noexcept
	{
		// Subtract origins first in double precision to minimize cancellation for small local offsets.
		const glm::dvec3 originDelta = Origin - newOrigin;
		const glm::dvec3 rebased = glm::dvec3(
			static_cast<double>(inOutLocalPos.x),
			static_cast<double>(inOutLocalPos.y),
			static_cast<double>(inOutLocalPos.z)) + originDelta;

		inOutLocalPos = glm::vec3(
			static_cast<float>(rebased.x),
			static_cast<float>(rebased.y),
			static_cast<float>(rebased.z));
	}

	glm::mat4 LargeWorldOrigin::ToCameraRelativeMatrix(
		const glm::dvec3& objectWorldPos,
		const glm::quat& rotation,
		const glm::vec3& scale,
		const glm::dvec3& cameraWorldPos) noexcept
	{
		const glm::dvec3 relPos = objectWorldPos - cameraWorldPos;
		const glm::dquat q = glm::dquat::wxyz(
			static_cast<double>(rotation.w),
			static_cast<double>(rotation.x),
			static_cast<double>(rotation.y),
			static_cast<double>(rotation.z));
		const double qLen = glm::length(q);
		const glm::dquat normQ = (std::isfinite(qLen) && qLen > 1.0e-12)
			? (q / qLen)
			: glm::dquat::wxyz(1.0, 0.0, 0.0, 0.0);

		glm::dmat4 mat = glm::mat4_cast(normQ) * glm::scale(glm::dmat4(1.0), glm::dvec3(scale));
		mat[3] = glm::dvec4(relPos, 1.0);
		return glm::mat4(mat);
	}

	glm::mat4 LargeWorldOrigin::ToCameraRelativeMatrix(
		const glm::dmat4& objectWorldMatrix,
		const glm::dvec3& cameraWorldPos) noexcept
	{
		glm::dmat4 rel = objectWorldMatrix;
		rel[3][0] -= cameraWorldPos.x;
		rel[3][1] -= cameraWorldPos.y;
		rel[3][2] -= cameraWorldPos.z;
		return glm::mat4(rel);
	}

	LargeWorldOrigin GetWorldOrigin(const entt::registry& registry) noexcept
	{
		if (const auto* ctxOrigin = registry.ctx().find<LargeWorldOrigin>())
			return *ctxOrigin;
		return LargeWorldOrigin{};
	}

	LargeWorldOrigin GetWorldOrigin(const Scene& scene) noexcept
	{
		return GetWorldOrigin(scene.GetRegistry());
	}

	void SetWorldOrigin(entt::registry& registry, const glm::dvec3& origin)
	{
		if (!LargeWorldDetail::IsFiniteDouble(origin))
			return;
		registry.ctx().insert_or_assign<LargeWorldOrigin>(LargeWorldOrigin{ origin });
	}

	void SetWorldOrigin(Scene& scene, const glm::dvec3& origin)
	{
		SetWorldOrigin(scene.GetRegistry(), origin);
	}

	glm::dvec3 GetWorldPositionDouble(
		const entt::registry& registry,
		entt::entity entity,
		const glm::dvec3& origin)
	{
		if (!registry.valid(entity))
			return glm::dvec3(0.0);

		if (const auto* lwp = registry.try_get<LargeWorldPositionComponent>(entity))
		{
			if (!lwp->SyncFromLocalTransform)
				return lwp->WorldPosition;
		}

		const glm::dvec3 effectiveOrigin = LargeWorldDetail::ResolveEffectiveOrigin(registry, origin);
		glm::dvec3 localWorldPos(0.0);

		glm::mat4 worldMat(1.0f);
		if (TransformSystem::TryGetWorldMatrix(registry, entity, worldMat))
		{
			localWorldPos = glm::dvec3(
				static_cast<double>(worldMat[3][0]),
				static_cast<double>(worldMat[3][1]),
				static_cast<double>(worldMat[3][2]));
		}
		else if (const auto* wt = registry.try_get<WorldTransformComponent>(entity))
		{
			localWorldPos = glm::dvec3(
				static_cast<double>(wt->worldMatrix[3][0]),
				static_cast<double>(wt->worldMatrix[3][1]),
				static_cast<double>(wt->worldMatrix[3][2]));
		}
		else if (const auto* tr = registry.try_get<TransformComponent>(entity))
		{
			localWorldPos = glm::dvec3(
				static_cast<double>(tr->position.x),
				static_cast<double>(tr->position.y),
				static_cast<double>(tr->position.z));
		}

		return effectiveOrigin + localWorldPos;
	}

	bool SetWorldPositionDouble(
		entt::registry& registry,
		entt::entity entity,
		const glm::dvec3& worldPos,
		const glm::dvec3& origin)
	{
		if (!registry.valid(entity) || !LargeWorldDetail::IsFiniteDouble(worldPos))
			return false;

		const glm::dvec3 effectiveOrigin = LargeWorldDetail::ResolveEffectiveOrigin(registry, origin);
		const LargeWorldOrigin activeOrigin{ effectiveOrigin };

		auto& lwp = registry.get_or_emplace<LargeWorldPositionComponent>(entity);
		lwp.WorldPosition = worldPos;
		lwp.SyncFromLocalTransform = false;

		if (auto* tr = registry.try_get<TransformComponent>(entity))
		{
			const auto* hier = registry.try_get<HierarchyComponent>(entity);
			const bool hasParent = (hier != nullptr && hier->parent != entt::null);
			const bool posIsAbsolute =
				(static_cast<uint8>(tr->absolute) & static_cast<uint8>(ETransformAbsolute::Position)) != 0u;

			glm::vec3 targetLocalPos = activeOrigin.ToLocalFloat(worldPos);
			if (hasParent && !posIsAbsolute)
			{
				glm::mat4 parentWorld(1.0f);
				if (TransformSystem::TryGetWorldMatrix(registry, hier->parent, parentWorld))
				{
					const glm::dmat4 parentDouble(parentWorld);
					if (std::abs(glm::determinant(parentDouble)) > 1.0e-12)
					{
						const glm::dvec4 relWorld(worldPos - effectiveOrigin, 1.0);
						const glm::dvec4 parentLocal = glm::inverse(parentDouble) * relWorld;
						targetLocalPos = glm::vec3(
							static_cast<float>(parentLocal.x),
							static_cast<float>(parentLocal.y),
							static_cast<float>(parentLocal.z));
					}
				}
			}

			if (!tr->SetLocalPosition(targetLocalPos))
				return false;

			if (auto* wt = registry.try_get<WorldTransformComponent>(entity))
			{
				if (!hasParent)
				{
					static_cast<void>(TransformSystem::UpdateRootWorld(*tr, *wt));
				}
				else
				{
					glm::mat4 parentWorld(1.0f);
					if (TransformSystem::TryGetWorldMatrix(registry, hier->parent, parentWorld))
						static_cast<void>(TransformSystem::UpdateWorld(*tr, parentWorld, *wt));
				}
			}
		}

		return true;
	}

	bool ShiftWorldOrigin(entt::registry& registry, const glm::dvec3& newOrigin)
	{
		if (!LargeWorldDetail::IsFiniteDouble(newOrigin))
			return false;

		const LargeWorldOrigin oldOrigin = GetWorldOrigin(registry);
		if (oldOrigin.Origin == newOrigin)
			return true;

		const LargeWorldOrigin targetOrigin{ newOrigin };

		for (auto [entity, tr] : registry.view<TransformComponent>().each())
		{
			const auto* hier = registry.try_get<HierarchyComponent>(entity);
			const bool hasParent = (hier != nullptr && hier->parent != entt::null);
			const bool posIsAbsolute =
				(static_cast<uint8>(tr.absolute) & static_cast<uint8>(ETransformAbsolute::Position)) != 0u;

			if (!hasParent || posIsAbsolute)
			{
				if (auto* lwp = registry.try_get<LargeWorldPositionComponent>(entity))
				{
					if (lwp->SyncFromLocalTransform)
						lwp->WorldPosition = oldOrigin.ToWorldDouble(tr.position);

					const glm::vec3 rebased = targetOrigin.ToLocalFloat(lwp->WorldPosition);
					static_cast<void>(tr.SetLocalPosition(rebased));
				}
				else
				{
					glm::vec3 rebased = tr.position;
					oldOrigin.RebaseToNewOrigin(newOrigin, rebased);
					static_cast<void>(tr.SetLocalPosition(rebased));
				}
			}
		}

		SetWorldOrigin(registry, newOrigin);

		const bool hierarchyOk = TransformSystem::UpdateHierarchy(registry);

		// Refresh any SyncFromLocalTransform child components after hierarchy world matrices are updated.
		for (auto [entity, lwp] : registry.view<LargeWorldPositionComponent>().each())
		{
			if (!lwp.SyncFromLocalTransform)
				continue;

			if (const auto* wt = registry.try_get<WorldTransformComponent>(entity))
			{
				lwp.WorldPosition = targetOrigin.ToWorldDouble(glm::vec3(wt->worldMatrix[3]));
			}
			else if (const auto* tr = registry.try_get<TransformComponent>(entity))
			{
				lwp.WorldPosition = targetOrigin.ToWorldDouble(tr->position);
			}
		}

		return hierarchyOk;
	}

	bool ShiftWorldOrigin(Scene& scene, const glm::dvec3& newOrigin)
	{
		return ShiftWorldOrigin(scene.GetRegistry(), newOrigin);
	}
}
