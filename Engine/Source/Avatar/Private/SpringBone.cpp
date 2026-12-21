#include "SpringBone.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <cmath>

namespace Engine::Avatar
{
	namespace
	{
		vec3 SafeNormalize(const vec3& v, const vec3& fallback)
		{
			const f32 lenSq = glm::dot(v, v);
			if (!std::isfinite(lenSq) || lenSq <= 1.0e-10f) return fallback;
			return v / std::sqrt(lenSq);
		}

		quat ShortestArcRotation(const vec3& fromDir, const vec3& toDir)
		{
			const vec3 u = SafeNormalize(fromDir, vec3(0.0f, -1.0f, 0.0f));
			const vec3 v = SafeNormalize(toDir, u);
			const f32 d = glm::clamp(glm::dot(u, v), -1.0f, 1.0f);
			if (d > 0.99999f) return quat(1.0f, 0.0f, 0.0f, 0.0f);
			if (d < -0.99999f)
			{
				const vec3 ortho = (std::abs(u.x) < 0.8f) ? vec3(1.0f, 0.0f, 0.0f) : vec3(0.0f, 1.0f, 0.0f);
				return glm::angleAxis(3.14159265f, SafeNormalize(glm::cross(u, ortho), vec3(0.0f, 0.0f, 1.0f)));
			}
			const vec3 axis = glm::cross(u, v);
			return glm::normalize(quat(1.0f + d, axis.x, axis.y, axis.z));
		}

		vec3 ClosestPointOnSegment(const vec3& p, const vec3& a, const vec3& b)
		{
			const vec3 ab = b - a;
			const f32 lenSq = glm::dot(ab, ab);
			if (lenSq <= 1.0e-10f) return a;
			const f32 t = std::clamp(glm::dot(p - a, ab) / lenSq, 0.0f, 1.0f);
			return a + ab * t;
		}
	}

	void SpringBoneSolver::ComputeBoneWorlds(const Skeleton& skeleton, const mat4& worldMatrix, const std::vector<BoneLocalPose>& pose, std::vector<mat4>& outWorld) const
	{
		const auto& bones = skeleton.GetBones();
		const std::size_t n = bones.size();
		outWorld.resize(n, worldMatrix);
		for (std::size_t i = 0; i < n; ++i)
		{
			mat4 local = bones[i].LocalTransform;
			if (i < pose.size())
			{
				local = glm::translate(mat4(1.0f), pose[i].Position) *
					glm::mat4_cast(glm::normalize(pose[i].Rotation)) *
					glm::scale(mat4(1.0f), pose[i].Scale);
			}
			const int32 parent = bones[i].ParentIndex;
			if (parent >= 0 && static_cast<std::size_t>(parent) < i)
				outWorld[i] = outWorld[static_cast<std::size_t>(parent)] * local;
			else
				outWorld[i] = worldMatrix * local;
		}
	}

	void SpringBoneSolver::Initialize(
		const Skeleton& skeleton,
		const std::vector<SpringBoneJointDesc>& joints,
		const std::vector<SpringBoneCollider>& colliders,
		const mat4& worldMatrix,
		const std::vector<BoneLocalPose>& initialPose)
	{
		m_Joints.clear();
		m_Colliders = colliders;

		const auto& bones = skeleton.GetBones();
		m_Joints.reserve(joints.size());
		for (const auto& j : joints)
		{
			if (j.boneIndex < 0 || static_cast<std::size_t>(j.boneIndex) >= bones.size())
				continue;

			RuntimeJoint rj{};
			rj.desc = j;
			rj.desc.stiffness = std::clamp(j.stiffness, 0.0f, 10.0f);
			rj.desc.dragForce = std::clamp(j.dragForce, 0.0f, 1.0f);
			rj.desc.gravityPower = std::clamp(j.gravityPower, 0.0f, 10.0f);
			rj.desc.hitRadius = std::max(j.hitRadius, 0.0f);

			vec3 localTail = j.tailLocalOffset;
			if (j.childBoneIndex >= 0 && static_cast<std::size_t>(j.childBoneIndex) < bones.size())
			{
				if (static_cast<std::size_t>(j.childBoneIndex) < initialPose.size())
					localTail = initialPose[static_cast<std::size_t>(j.childBoneIndex)].Position;
				else
					localTail = vec3(bones[static_cast<std::size_t>(j.childBoneIndex)].LocalTransform[3]);
			}
			const f32 len = glm::length(localTail);
			rj.boneLength = (std::isfinite(len) && len > 1.0e-4f) ? len : 0.15f;
			rj.boneAxisLocal = SafeNormalize(localTail, vec3(0.0f, -1.0f, 0.0f));
			m_Joints.push_back(rj);
		}

		Reset(skeleton, worldMatrix, initialPose);
	}

	void SpringBoneSolver::Reset(const Skeleton& skeleton, const mat4& worldMatrix, const std::vector<BoneLocalPose>& pose)
	{
		std::vector<mat4> boneWorlds;
		ComputeBoneWorlds(skeleton, worldMatrix, pose, boneWorlds);

		for (auto& j : m_Joints)
		{
			const std::size_t bi = static_cast<std::size_t>(j.desc.boneIndex);
			if (bi >= boneWorlds.size()) continue;
			const vec3 headPos = vec3(boneWorlds[bi][3]);
			const vec3 tailPos = vec3(boneWorlds[bi] * vec4(j.boneAxisLocal * j.boneLength, 1.0f));
			j.currentTailWorld = tailPos;
			j.prevTailWorld = tailPos;
			j.initialized = std::isfinite(headPos.x) && std::isfinite(tailPos.x);
		}
	}

	void SpringBoneSolver::ResolveCollisions(vec3& tailPos, f32 hitRadius, const std::vector<mat4>& boneWorlds, const mat4& rootWorld) const
	{
		for (const auto& col : m_Colliders)
		{
			const mat4& frame = (col.attachBoneIndex >= 0 && static_cast<std::size_t>(col.attachBoneIndex) < boneWorlds.size())
				? boneWorlds[static_cast<std::size_t>(col.attachBoneIndex)]
				: rootWorld;
			const f32 minDist = std::max(col.radius, 0.0f) + hitRadius;
			if (minDist <= 1.0e-5f) continue;

			vec3 closest(0.0f);
			if (col.shape == ESpringBoneColliderShape::Sphere)
			{
				closest = vec3(frame * vec4(col.localOffset, 1.0f));
			}
			else
			{
				const vec3 head = vec3(frame * vec4(col.localOffset, 1.0f));
				const vec3 tail = vec3(frame * vec4(col.localTail, 1.0f));
				closest = ClosestPointOnSegment(tailPos, head, tail);
			}

			const vec3 diff = tailPos - closest;
			const f32 dist = glm::length(diff);
			if (dist < minDist)
			{
				const vec3 normal = SafeNormalize(diff, vec3(0.0f, 1.0f, 0.0f));
				tailPos = closest + normal * minDist;
			}
		}
	}

	void SpringBoneSolver::Step(f32 dt, const Skeleton& skeleton, const mat4& worldMatrix, std::vector<BoneLocalPose>& inOutLocalPose)
	{
		if (m_Joints.empty() || !std::isfinite(dt) || dt <= 0.0f) return;
		const auto& bones = skeleton.GetBones();
		if (inOutLocalPose.size() != bones.size()) return;

		const f32 clampedDt = std::min(dt, 1.0f / 20.0f);
		const int32 subSteps = std::clamp(static_cast<int32>(std::ceil(clampedDt / m_FixedSubstep)), 1, 8);
		const f32 subDt = clampedDt / static_cast<f32>(subSteps);

		std::vector<mat4> boneWorlds;
		for (int32 s = 0; s < subSteps; ++s)
		{
			ComputeBoneWorlds(skeleton, worldMatrix, inOutLocalPose, boneWorlds);

			for (auto& j : m_Joints)
			{
				const std::size_t bi = static_cast<std::size_t>(j.desc.boneIndex);
				if (bi >= boneWorlds.size()) continue;

				const int32 parentIdx = bones[bi].ParentIndex;
				const mat4 parentWorld = (parentIdx >= 0 && static_cast<std::size_t>(parentIdx) < boneWorlds.size())
					? boneWorlds[static_cast<std::size_t>(parentIdx)]
					: worldMatrix;

				const mat4& curWorld = boneWorlds[bi];
				const vec3 headWorld = vec3(curWorld[3]);
				const quat parentWorldRot = glm::normalize(glm::quat_cast(mat3(parentWorld)));
				const quat restLocalRot = glm::normalize(inOutLocalPose[bi].Rotation);
				const quat restWorldRot = glm::normalize(parentWorldRot * restLocalRot);

				if (!j.initialized)
				{
					j.currentTailWorld = headWorld + (restWorldRot * j.boneAxisLocal) * j.boneLength;
					j.prevTailWorld = j.currentTailWorld;
					j.initialized = true;
				}

				const vec3 inertia = (j.currentTailWorld - j.prevTailWorld) * (1.0f - j.desc.dragForce);
				const vec3 stiffnessForce = (restWorldRot * j.boneAxisLocal) * (j.desc.stiffness * subDt);
				const vec3 gravityForce = SafeNormalize(j.desc.gravityDir, vec3(0.0f, -1.0f, 0.0f)) * (j.desc.gravityPower * subDt);

				vec3 nextTail = j.currentTailWorld + inertia + stiffnessForce + gravityForce;
				for (int32 projIter = 0; projIter < 3; ++projIter)
				{
					nextTail = headWorld + SafeNormalize(nextTail - headWorld, restWorldRot * j.boneAxisLocal) * j.boneLength;
					ResolveCollisions(nextTail, j.desc.hitRadius, boneWorlds, worldMatrix);
				}
				nextTail = headWorld + SafeNormalize(nextTail - headWorld, restWorldRot * j.boneAxisLocal) * j.boneLength;

				if (!std::isfinite(nextTail.x) || !std::isfinite(nextTail.y) || !std::isfinite(nextTail.z))
					continue;

				j.prevTailWorld = j.currentTailWorld;
				j.currentTailWorld = nextTail;

				// 본 축을 계산된 꼬리 방향으로 정렬해 로컬 회전에 반영
				const vec3 restDirWorld = restWorldRot * j.boneAxisLocal;
				const vec3 actualDirWorld = SafeNormalize(nextTail - headWorld, restDirWorld);
				const quat worldDelta = ShortestArcRotation(restDirWorld, actualDirWorld);
				const quat newWorldRot = glm::normalize(worldDelta * restWorldRot);
				inOutLocalPose[bi].Rotation = glm::normalize(glm::inverse(parentWorldRot) * newWorldRot);

				// 연쇄 자식 본이 갱신된 부모 월드 변환을 즉시 참조하도록 갱신
				const mat4 updatedLocal = glm::translate(mat4(1.0f), inOutLocalPose[bi].Position) *
					glm::mat4_cast(inOutLocalPose[bi].Rotation) *
					glm::scale(mat4(1.0f), inOutLocalPose[bi].Scale);
				boneWorlds[bi] = parentWorld * updatedLocal;
			}
		}
	}

	vec3 SpringBoneSolver::GetJointTailWorldPosition(std::size_t jointIdx) const
	{
		return jointIdx < m_Joints.size() ? m_Joints[jointIdx].currentTailWorld : vec3(0.0f);
	}
}
