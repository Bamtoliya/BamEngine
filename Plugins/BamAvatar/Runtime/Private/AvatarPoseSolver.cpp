#include "AvatarPoseSolver.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>

namespace Engine::Avatar
{
	namespace
	{
		constexpr f32 kEps = 1.0e-5f;

		bool IsFiniteVec3(const vec3& v)
		{
			return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
		}

		bool IsFiniteQuat(const quat& q)
		{
			return std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z) && std::isfinite(q.w);
		}

		vec3 SafeNormalize(const vec3& v, const vec3& fallback)
		{
			const f32 len2 = glm::dot(v, v);
			if (!std::isfinite(len2) || len2 <= kEps * kEps)
				return fallback;
			return v / std::sqrt(len2);
		}

		quat FromToQuat(const vec3& fromDir, const vec3& toDir)
		{
			const vec3 f = SafeNormalize(fromDir, vec3(0.0f, 1.0f, 0.0f));
			const vec3 t = SafeNormalize(toDir, f);
			const f32 d = glm::clamp(glm::dot(f, t), -1.0f, 1.0f);
			if (d > 1.0f - kEps)
				return quat(1.0f, 0.0f, 0.0f, 0.0f);
			if (d < -1.0f + kEps)
			{
				vec3 ortho = glm::cross(vec3(1.0f, 0.0f, 0.0f), f);
				if (glm::dot(ortho, ortho) <= kEps)
					ortho = glm::cross(vec3(0.0f, 1.0f, 0.0f), f);
				ortho = SafeNormalize(ortho, vec3(0.0f, 0.0f, 1.0f));
				return glm::angleAxis(glm::pi<f32>(), ortho);
			}
			const vec3 axis = glm::cross(f, t);
			return glm::normalize(quat(1.0f + d, axis.x, axis.y, axis.z));
		}

		quat ExtractUnitRotation(const mat4& m)
		{
			vec3 c0(m[0]), c1(m[1]), c2(m[2]);
			const f32 s0 = glm::length(c0);
			const f32 s1 = glm::length(c1);
			const f32 s2 = glm::length(c2);
			if (!std::isfinite(s0 + s1 + s2) || s0 <= kEps || s1 <= kEps || s2 <= kEps)
				return quat(1.0f, 0.0f, 0.0f, 0.0f);
			c0 /= s0;
			c1 /= s1;
			c2 /= s2;
			if (glm::dot(glm::cross(c0, c1), c2) < 0.0f)
				c2 = -c2;
			return glm::normalize(glm::quat_cast(mat3(c0, c1, c2)));
		}

		void ComputeBoneWorlds(
			const Skeleton& skeleton,
			const mat4& rootWorld,
			const std::vector<BoneLocalPose>& pose,
			std::vector<mat4>& outWorlds)
		{
			const auto& bones = skeleton.GetBones();
			const std::size_t count = bones.size();
			outWorlds.assign(count, rootWorld);
			for (std::size_t i = 0u; i < count; ++i)
			{
				const BoneLocalPose& local = (i < pose.size()) ? pose[i] : BoneLocalPose{};
				const mat4 T = glm::translate(mat4(1.0f), local.Position);
				const mat4 R = glm::mat4_cast(glm::normalize(local.Rotation));
				const mat4 S = glm::scale(mat4(1.0f), local.Scale);
				const mat4 localMat = T * R * S;
				const int32 parent = bones[i].ParentIndex;
				outWorlds[i] = (parent >= 0 && static_cast<std::size_t>(parent) < i)
					? (outWorlds[static_cast<std::size_t>(parent)] * localMat)
					: (rootWorld * localMat);
			}
		}

		bool ProjectOutOfSphere(vec3& pos, f32 radius, const vec3& center, f32 sphereRadius)
		{
			const f32 minDist = std::max(0.0f, radius + sphereRadius);
			const vec3 delta = pos - center;
			const f32 dist2 = glm::dot(delta, delta);
			if (dist2 >= minDist * minDist)
				return false;
			if (dist2 <= kEps * kEps)
			{
				pos = center + vec3(0.0f, 0.0f, minDist);
				return true;
			}
			const f32 dist = std::sqrt(dist2);
			pos = center + (delta / dist) * minDist;
			return true;
		}

		bool ProjectOutOfCapsule(vec3& pos, f32 radius, const vec3& a, const vec3& b, f32 capsuleRadius)
		{
			const vec3 ab = b - a;
			const f32 abLen2 = glm::dot(ab, ab);
			f32 t = 0.0f;
			if (abLen2 > kEps * kEps)
				t = glm::clamp(glm::dot(pos - a, ab) / abLen2, 0.0f, 1.0f);
			const vec3 closest = a + ab * t;
			return ProjectOutOfSphere(pos, radius, closest, capsuleRadius);
		}

		bool IsValidChain(const Skeleton& skeleton, const ArmIKChainDesc& chain, const std::vector<BoneLocalPose>& pose)
		{
			const std::size_t count = skeleton.GetBones().size();
			if (count == 0u || pose.size() < count)
				return false;
			if (chain.upperArmIndex < 0 || chain.lowerArmIndex < 0 || chain.handIndex < 0)
				return false;
			const auto u = static_cast<std::size_t>(chain.upperArmIndex);
			const auto l = static_cast<std::size_t>(chain.lowerArmIndex);
			const auto h = static_cast<std::size_t>(chain.handIndex);
			if (u >= count || l >= count || h >= count)
				return false;
			if (u == l || l == h || u == h)
				return false;
			return true;
		}

		quat ApplyWorldSwingDelta(
			const mat4& parentWorld,
			const mat4& currentBoneWorld,
			const quat& currentLocalRot,
			const vec3& currentDirWorld,
			const vec3& desiredDirWorld,
			f32 blendWeight)
		{
			const quat deltaWorld = FromToQuat(currentDirWorld, desiredDirWorld);
			const quat blendedDelta = glm::slerp(quat(1.0f, 0.0f, 0.0f, 0.0f), deltaWorld, glm::clamp(blendWeight, 0.0f, 1.0f));
			const quat currentWorldRot = ExtractUnitRotation(currentBoneWorld);
			const quat targetWorldRot = glm::normalize(blendedDelta * currentWorldRot);
			const quat parentWorldRot = ExtractUnitRotation(parentWorld);
			(void)currentLocalRot;
			return glm::normalize(glm::conjugate(parentWorldRot) * targetWorldRot);
		}

		vec3 ClampSwingDir(const vec3& dir, const vec3& refDir, f32 maxAngleRad)
		{
			const vec3 d = SafeNormalize(dir, refDir);
			const vec3 r = SafeNormalize(refDir, d);
			const f32 dotVal = glm::clamp(glm::dot(r, d), -1.0f, 1.0f);
			const f32 angle = std::acos(dotVal);
			if (angle <= maxAngleRad || maxAngleRad <= kEps)
				return d;
			const f32 t = maxAngleRad / std::max(angle, kEps);
			const quat q = glm::slerp(quat(1.0f, 0.0f, 0.0f, 0.0f), FromToQuat(r, d), t);
			return SafeNormalize(q * r, r);
		}
	}

	bool AvatarPoseSolver::ResolvePointOutOfColliders(
		vec3& inOutWorldPos,
		f32 radius,
		const std::vector<SpringBoneCollider>& colliders,
		const std::vector<mat4>& boneWorlds,
		const mat4& rootWorld,
		uint32 iterations)
	{
		if (!IsFiniteVec3(inOutWorldPos) || colliders.empty() || iterations == 0u)
			return false;

		bool anyPushed = false;
		const f32 safeRadius = std::max(0.0f, radius);
		for (uint32 iter = 0u; iter < iterations; ++iter)
		{
			bool pushedThisIter = false;
			for (const SpringBoneCollider& col : colliders)
			{
				const mat4& attachWorld = (col.attachBoneIndex >= 0 && static_cast<std::size_t>(col.attachBoneIndex) < boneWorlds.size())
					? boneWorlds[static_cast<std::size_t>(col.attachBoneIndex)]
					: rootWorld;
				const f32 sx = glm::length(vec3(attachWorld[0]));
				const f32 sy = glm::length(vec3(attachWorld[1]));
				const f32 sz = glm::length(vec3(attachWorld[2]));
				const f32 worldScale = std::max({ sx, sy, sz, kEps });
				const f32 colRadius = std::max(0.0f, col.radius) * worldScale;

				const vec3 headWorld = vec3(attachWorld * vec4(col.localOffset, 1.0f));
				if (col.shape == ESpringBoneColliderShape::Capsule)
				{
					const vec3 tailWorld = vec3(attachWorld * vec4(col.localTail, 1.0f));
					if (ProjectOutOfCapsule(inOutWorldPos, safeRadius, headWorld, tailWorld, colRadius))
					{
						pushedThisIter = true;
						anyPushed = true;
					}
				}
				else
				{
					if (ProjectOutOfSphere(inOutWorldPos, safeRadius, headWorld, colRadius))
					{
						pushedThisIter = true;
						anyPushed = true;
					}
				}
			}
			if (!pushedThisIter)
				break;
		}
		return anyPushed;
	}

	bool AvatarPoseSolver::SolveArmIK(
		const Skeleton& skeleton,
		const mat4& rootWorldMatrix,
		const ArmIKChainDesc& chain,
		const ArmIKTarget& target,
		const std::vector<SpringBoneCollider>& bodyColliders,
		std::vector<BoneLocalPose>& inOutLocalPose) const
	{
		if (!m_Config.enabled || !target.hasPosition || !IsFiniteVec3(target.handWorldPos))
			return false;
		if (!IsValidChain(skeleton, chain, inOutLocalPose))
			return false;

		const f32 blendWeight = glm::clamp(chain.weight * target.weight, 0.0f, 1.0f);
		if (blendWeight <= kEps)
			return false;

		const auto uIdx = static_cast<std::size_t>(chain.upperArmIndex);
		const auto lIdx = static_cast<std::size_t>(chain.lowerArmIndex);
		const auto hIdx = static_cast<std::size_t>(chain.handIndex);

		std::vector<mat4> boneWorlds;
		ComputeBoneWorlds(skeleton, rootWorldMatrix, inOutLocalPose, boneWorlds);

		const vec3 shoulderPos = vec3(boneWorlds[uIdx][3]);
		const vec3 elbowPos = vec3(boneWorlds[lIdx][3]);
		const vec3 handPos = vec3(boneWorlds[hIdx][3]);

		const vec3 curUpperVec = elbowPos - shoulderPos;
		const vec3 curLowerVec = handPos - elbowPos;
		const f32 lenUpper = glm::length(curUpperVec);
		const f32 lenLower = glm::length(curLowerVec);
		if (!std::isfinite(lenUpper + lenLower) || lenUpper <= kEps || lenLower <= kEps)
			return false;

		// 1) 손 목표 위치를 몸통 캡슐/구 바깥으로 투영한다.
		vec3 targetPos = target.handWorldPos;
		if (!bodyColliders.empty())
		{
			ResolvePointOutOfColliders(
				targetPos,
				chain.handRadius,
				bodyColliders,
				boneWorlds,
				rootWorldMatrix,
				m_Config.collisionIterations);
		}

		// 2) 어깨-목표 거리 클램프 (최소 접힘 ~ 최대 펴짐, 팔꿈치 각도 한계 반영).
		const f32 minBend = glm::clamp(chain.minElbowBendRad, 0.0f, glm::pi<f32>() - 0.05f);
		const f32 maxBend = glm::clamp(chain.maxElbowBendRad, minBend, glm::pi<f32>() - 0.05f);
		const f32 innerMinDist = std::sqrt(std::max(
			kEps * kEps,
			lenUpper * lenUpper + lenLower * lenLower - 2.0f * lenUpper * lenLower * std::cos(glm::pi<f32>() - maxBend)));
		const f32 innerMaxDist = std::sqrt(std::max(
			kEps * kEps,
			lenUpper * lenUpper + lenLower * lenLower - 2.0f * lenUpper * lenLower * std::cos(glm::pi<f32>() - minBend)));

		const f32 minDist = std::max(std::abs(lenUpper - lenLower) + kEps, innerMinDist);
		const f32 maxDist = std::min(lenUpper + lenLower - kEps, innerMaxDist);

		vec3 toTarget = targetPos - shoulderPos;
		const f32 rawDist = glm::length(toTarget);
		const vec3 curUpperDir = curUpperVec / lenUpper;
		const vec3 rawTargetDir = SafeNormalize(toTarget, curUpperDir);

		// 어깨 스윙 한계 적용 (현재 상완 기준).
		const vec3 targetDir = ClampSwingDir(rawTargetDir, curUpperDir, chain.maxShoulderSwingRad);
		const f32 dist = glm::clamp(rawDist, minDist, std::max(minDist, maxDist));

		// 3) 해석적 2-Bone IK (코사인 법칙)로 팔꿈치 목표 위치 산출.
		const f32 cosAngleAtShoulder = glm::clamp(
			(lenUpper * lenUpper + dist * dist - lenLower * lenLower) / (2.0f * lenUpper * dist),
			-1.0f, 1.0f);
		const f32 sinAngleAtShoulder = std::sqrt(std::max(0.0f, 1.0f - cosAngleAtShoulder * cosAngleAtShoulder));

		vec3 poleHintWorld = target.hasPole
			? (target.poleWorldPos - shoulderPos)
			: vec3(rootWorldMatrix * vec4(chain.poleHintLocal, 0.0f));
		// 목표 축과 평행 성분을 제거한 직교 폴 축 구성.
		vec3 bendDir = poleHintWorld - targetDir * glm::dot(poleHintWorld, targetDir);
		if (glm::dot(bendDir, bendDir) <= kEps * kEps)
		{
			bendDir = curUpperDir - targetDir * glm::dot(curUpperDir, targetDir);
		}
		bendDir = SafeNormalize(bendDir, SafeNormalize(glm::cross(targetDir, vec3(0.0f, 1.0f, 0.0f)), vec3(0.0f, -1.0f, 0.0f)));

		vec3 desiredElbowPos = shoulderPos + targetDir * (lenUpper * cosAngleAtShoulder) + bendDir * (lenUpper * sinAngleAtShoulder);
		if (!bodyColliders.empty())
		{
			ResolvePointOutOfColliders(
				desiredElbowPos,
				chain.elbowRadius,
				bodyColliders,
				boneWorlds,
				rootWorldMatrix,
				m_Config.collisionIterations);
		}

		const vec3 desiredUpperDir = SafeNormalize(desiredElbowPos - shoulderPos, curUpperDir);
		const vec3 clampedTargetPos = shoulderPos + targetDir * dist;
		const vec3 desiredLowerDir = SafeNormalize(clampedTargetPos - desiredElbowPos, desiredUpperDir);

		// 4) UpperArm -> LowerArm 순으로 월드 회전 델타를 부모 로컬 회전에 기록.
		const auto& bones = skeleton.GetBones();
		const int32 upperParent = bones[uIdx].ParentIndex;
		const mat4 upperParentWorld = (upperParent >= 0 && static_cast<std::size_t>(upperParent) < boneWorlds.size())
			? boneWorlds[static_cast<std::size_t>(upperParent)]
			: rootWorldMatrix;

		inOutLocalPose[uIdx].Rotation = ApplyWorldSwingDelta(
			upperParentWorld,
			boneWorlds[uIdx],
			inOutLocalPose[uIdx].Rotation,
			curUpperDir,
			desiredUpperDir,
			blendWeight);

		ComputeBoneWorlds(skeleton, rootWorldMatrix, inOutLocalPose, boneWorlds);

		const vec3 updatedElbowPos = vec3(boneWorlds[lIdx][3]);
		const vec3 updatedHandPos = vec3(boneWorlds[hIdx][3]);
		const vec3 updatedLowerDir = SafeNormalize(updatedHandPos - updatedElbowPos, curLowerVec / lenLower);

		const int32 lowerParent = bones[lIdx].ParentIndex;
		const mat4 lowerParentWorld = (lowerParent >= 0 && static_cast<std::size_t>(lowerParent) < boneWorlds.size())
			? boneWorlds[static_cast<std::size_t>(lowerParent)]
			: rootWorldMatrix;

		inOutLocalPose[lIdx].Rotation = ApplyWorldSwingDelta(
			lowerParentWorld,
			boneWorlds[lIdx],
			inOutLocalPose[lIdx].Rotation,
			updatedLowerDir,
			desiredLowerDir,
			blendWeight);

		// 5) 선택적 손목 월드 회전 보존.
		if (m_Config.preserveHandRotation && target.hasRotation && IsFiniteQuat(target.handWorldRot))
		{
			ComputeBoneWorlds(skeleton, rootWorldMatrix, inOutLocalPose, boneWorlds);
			const int32 handParent = bones[hIdx].ParentIndex;
			const mat4 handParentWorld = (handParent >= 0 && static_cast<std::size_t>(handParent) < boneWorlds.size())
				? boneWorlds[static_cast<std::size_t>(handParent)]
				: rootWorldMatrix;
			const quat parentWorldRot = ExtractUnitRotation(handParentWorld);
			const quat desiredLocalHandRot = glm::normalize(glm::conjugate(parentWorldRot) * glm::normalize(target.handWorldRot));
			inOutLocalPose[hIdx].Rotation = glm::normalize(glm::slerp(inOutLocalPose[hIdx].Rotation, desiredLocalHandRot, blendWeight));
		}

		return true;
	}

	bool AvatarPoseSolver::ApplyBodyCollisionAvoidance(
		const Skeleton& skeleton,
		const mat4& rootWorldMatrix,
		const ArmIKChainDesc& chain,
		const std::vector<SpringBoneCollider>& bodyColliders,
		std::vector<BoneLocalPose>& inOutLocalPose) const
	{
		if (!m_Config.enabled || bodyColliders.empty() || !IsValidChain(skeleton, chain, inOutLocalPose))
			return false;

		const auto uIdx = static_cast<std::size_t>(chain.upperArmIndex);
		const auto lIdx = static_cast<std::size_t>(chain.lowerArmIndex);
		const auto hIdx = static_cast<std::size_t>(chain.handIndex);

		std::vector<mat4> boneWorlds;
		ComputeBoneWorlds(skeleton, rootWorldMatrix, inOutLocalPose, boneWorlds);

		vec3 shoulderPos = vec3(boneWorlds[uIdx][3]);
		vec3 elbowPos = vec3(boneWorlds[lIdx][3]);
		vec3 handPos = vec3(boneWorlds[hIdx][3]);

		const vec3 origUpperDir = SafeNormalize(elbowPos - shoulderPos, vec3(1.0f, 0.0f, 0.0f));
		const bool elbowPushed = ResolvePointOutOfColliders(
			elbowPos,
			chain.elbowRadius,
			bodyColliders,
			boneWorlds,
			rootWorldMatrix,
			m_Config.collisionIterations);

		const auto& bones = skeleton.GetBones();
		if (elbowPushed)
		{
			const vec3 desiredUpperDir = SafeNormalize(elbowPos - shoulderPos, origUpperDir);
			const int32 upperParent = bones[uIdx].ParentIndex;
			const mat4 upperParentWorld = (upperParent >= 0 && static_cast<std::size_t>(upperParent) < boneWorlds.size())
				? boneWorlds[static_cast<std::size_t>(upperParent)]
				: rootWorldMatrix;
			inOutLocalPose[uIdx].Rotation = ApplyWorldSwingDelta(
				upperParentWorld,
				boneWorlds[uIdx],
				inOutLocalPose[uIdx].Rotation,
				origUpperDir,
				desiredUpperDir,
				glm::clamp(chain.weight, 0.0f, 1.0f));
			ComputeBoneWorlds(skeleton, rootWorldMatrix, inOutLocalPose, boneWorlds);
			elbowPos = vec3(boneWorlds[lIdx][3]);
			handPos = vec3(boneWorlds[hIdx][3]);
		}

		const vec3 origLowerDir = SafeNormalize(handPos - elbowPos, origUpperDir);
		const bool handPushed = ResolvePointOutOfColliders(
			handPos,
			chain.handRadius,
			bodyColliders,
			boneWorlds,
			rootWorldMatrix,
			m_Config.collisionIterations);

		if (handPushed)
		{
			const vec3 desiredLowerDir = SafeNormalize(handPos - elbowPos, origLowerDir);
			const int32 lowerParent = bones[lIdx].ParentIndex;
			const mat4 lowerParentWorld = (lowerParent >= 0 && static_cast<std::size_t>(lowerParent) < boneWorlds.size())
				? boneWorlds[static_cast<std::size_t>(lowerParent)]
				: rootWorldMatrix;
			inOutLocalPose[lIdx].Rotation = ApplyWorldSwingDelta(
				lowerParentWorld,
				boneWorlds[lIdx],
				inOutLocalPose[lIdx].Rotation,
				origLowerDir,
				desiredLowerDir,
				glm::clamp(chain.weight, 0.0f, 1.0f));
		}

		return elbowPushed || handPushed;
	}
}
