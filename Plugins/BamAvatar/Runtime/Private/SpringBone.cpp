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

		// 스케일이 포함된 월드 행렬에서도 안전하게 정규직교 회전 쿼터니언과 평균 스케일을 추출한다.
		void ExtractOrthonormalRotAndScale(const mat4& m, quat& outRot, f32& outScale)
		{
			vec3 c0(m[0]);
			vec3 c1(m[1]);
			vec3 c2(m[2]);
			const f32 s0 = glm::length(c0);
			const f32 s1 = glm::length(c1);
			const f32 s2 = glm::length(c2);
			outScale = (s0 + s1 + s2) / 3.0f;
			if (!std::isfinite(outScale) || outScale <= 1.0e-5f)
			{
				outRot = quat(1.0f, 0.0f, 0.0f, 0.0f);
				outScale = 1.0f;
				return;
			}
			c0 = (s0 > 1.0e-5f) ? (c0 / s0) : vec3(1.0f, 0.0f, 0.0f);
			c1 = (s1 > 1.0e-5f) ? (c1 / s1) : vec3(0.0f, 1.0f, 0.0f);
			c2 = (s2 > 1.0e-5f) ? (c2 / s2) : vec3(0.0f, 0.0f, 1.0f);
			if (glm::dot(glm::cross(c0, c1), c2) < 0.0f)
				c2 = -c2;
			outRot = glm::normalize(glm::quat_cast(mat3(c0, c1, c2)));
		}
	}

	void SpringBoneSolver::Clear()
	{
		m_Joints.clear();
		m_Colliders.clear();
	}

	void SpringBoneSolver::SetParameterScales(f32 stiffnessScale, f32 dragScale, f32 gravityScale)
	{
		m_StiffnessScale = std::isfinite(stiffnessScale) ? std::clamp(stiffnessScale, 0.0f, 10.0f) : 1.0f;
		m_DragScale = std::isfinite(dragScale) ? std::clamp(dragScale, 0.0f, 4.0f) : 1.0f;
		m_GravityScale = std::isfinite(gravityScale) ? std::clamp(gravityScale, 0.0f, 10.0f) : 1.0f;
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
			else if (glm::dot(localTail, localTail) <= 1.0e-8f)
			{
				// 말단 본에 tailLocalOffset이 미지정이면 부모->자신 로컬 오프셋 방향을 자연스럽게 연장한다.
				const vec3 fromParent = vec3(bones[static_cast<std::size_t>(j.boneIndex)].LocalTransform[3]);
				const f32 pLen = glm::length(fromParent);
				if (std::isfinite(pLen) && pLen > 1.0e-3f)
					localTail = SafeNormalize(fromParent, vec3(0.0f, -1.0f, 0.0f)) * std::clamp(pLen, 0.03f, 0.2f);
			}
			const f32 len = glm::length(localTail);
			rj.boneLength = (std::isfinite(len) && len > 1.0e-4f) ? len : 0.15f;
			rj.boneAxisLocal = SafeNormalize(localTail, vec3(0.0f, -1.0f, 0.0f));
			m_Joints.push_back(rj);
		}

		// 부모 보조 본이 자식 보조 본보다 항상 먼저 평가되도록 본 인덱스 오름차순으로 정렬한다.
		std::stable_sort(m_Joints.begin(), m_Joints.end(), [](const RuntimeJoint& a, const RuntimeJoint& b)
		{
			return a.desc.boneIndex < b.desc.boneIndex;
		});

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

	void SpringBoneSolver::ResolveCollisions(vec3& tailPos, f32 hitRadius, uint64 colliderMask, const std::vector<mat4>& boneWorlds, const mat4& rootWorld) const
	{
		for (std::size_t ci = 0; ci < m_Colliders.size(); ++ci)
		{
			if (ci < 64u && ((colliderMask & (1ull << ci)) == 0ull))
				continue;

			const auto& col = m_Colliders[ci];
			const mat4& frame = (col.attachBoneIndex >= 0 && static_cast<std::size_t>(col.attachBoneIndex) < boneWorlds.size())
				? boneWorlds[static_cast<std::size_t>(col.attachBoneIndex)]
				: rootWorld;
			quat unusedRot{};
			f32 frameScale = 1.0f;
			ExtractOrthonormalRotAndScale(frame, unusedRot, frameScale);
			const f32 minDist = std::max(col.radius, 0.0f) * frameScale + hitRadius;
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

		// 서브스텝이 2회 이상일 때 직전 서브스텝의 처진 회전이 기준(rest) 회전으로 드리프트하지 않도록 원래 로컬 회전을 보존한다.
		std::vector<quat> restLocalRots(m_Joints.size(), quat(1.0f, 0.0f, 0.0f, 0.0f));
		for (std::size_t idx = 0; idx < m_Joints.size(); ++idx)
		{
			const std::size_t bi = static_cast<std::size_t>(m_Joints[idx].desc.boneIndex);
			if (bi < inOutLocalPose.size())
				restLocalRots[idx] = glm::normalize(inOutLocalPose[bi].Rotation);
		}

		std::vector<mat4> boneWorlds;
		for (int32 s = 0; s < subSteps; ++s)
		{
			ComputeBoneWorlds(skeleton, worldMatrix, inOutLocalPose, boneWorlds);

			for (std::size_t idx = 0; idx < m_Joints.size(); ++idx)
			{
				auto& j = m_Joints[idx];
				const std::size_t bi = static_cast<std::size_t>(j.desc.boneIndex);
				if (bi >= boneWorlds.size()) continue;

				const int32 parentIdx = bones[bi].ParentIndex;
				const mat4 parentWorld = (parentIdx >= 0 && static_cast<std::size_t>(parentIdx) < boneWorlds.size())
					? boneWorlds[static_cast<std::size_t>(parentIdx)]
					: worldMatrix;

				const mat4& curWorld = boneWorlds[bi];
				const vec3 headWorld = vec3(curWorld[3]);
				quat parentWorldRot{};
				f32 parentScale = 1.0f;
				ExtractOrthonormalRotAndScale(parentWorld, parentWorldRot, parentScale);
				const f32 localScaleAvg = (inOutLocalPose[bi].Scale.x + inOutLocalPose[bi].Scale.y + inOutLocalPose[bi].Scale.z) / 3.0f;
				const f32 worldScale = std::max(parentScale * (std::isfinite(localScaleAvg) && localScaleAvg > 1.0e-4f ? localScaleAvg : 1.0f), 1.0e-4f);
				const f32 effectiveLen = j.boneLength * worldScale;
				const f32 effectiveHitRadius = j.desc.hitRadius * worldScale;

				const quat restLocalRot = restLocalRots[idx];
				const quat restWorldRot = glm::normalize(parentWorldRot * restLocalRot);
				const vec3 restDirWorld = restWorldRot * j.boneAxisLocal;
				const vec3 restTailWorld = headWorld + restDirWorld * effectiveLen;

				if (!j.initialized || glm::length(j.currentTailWorld - headWorld) > effectiveLen * 8.0f)
				{
					j.currentTailWorld = restTailWorld;
					j.prevTailWorld = restTailWorld;
					j.initialized = true;
				}

				const f32 effDrag = std::clamp(j.desc.dragForce * m_DragScale, 0.0f, 0.99f);
				const f32 effStiffness = std::clamp(j.desc.stiffness * m_StiffnessScale, 0.0f, 20.0f);
				const f32 effGravity = std::clamp(j.desc.gravityPower * m_GravityScale, 0.0f, 20.0f);

				// 서브스텝 주기(1/120s 등)에 무관하게 일관된 감쇠를 적용해 정지 상태 잔떨림을 억제한다.
				const f32 damping = std::pow(1.0f - effDrag, subDt * 60.0f);
				const vec3 inertia = (j.currentTailWorld - j.prevTailWorld) * damping;
				const vec3 stiffnessForce = restDirWorld * (effStiffness * subDt * worldScale);
				const vec3 gravityForce = SafeNormalize(j.desc.gravityDir, vec3(0.0f, -1.0f, 0.0f)) * (effGravity * subDt * worldScale);

				vec3 nextTail = j.currentTailWorld + inertia + stiffnessForce + gravityForce;
				vec3 preCollisionTail = nextTail;
				for (int32 projIter = 0; projIter < 3; ++projIter)
				{
					nextTail = headWorld + SafeNormalize(nextTail - headWorld, restDirWorld) * effectiveLen;
					preCollisionTail = nextTail;
					ResolveCollisions(nextTail, effectiveHitRadius, j.desc.colliderMask, boneWorlds, worldMatrix);
				}
				nextTail = headWorld + SafeNormalize(nextTail - headWorld, restDirWorld) * effectiveLen;

				if (!std::isfinite(nextTail.x) || !std::isfinite(nextTail.y) || !std::isfinite(nextTail.z))
					continue;

				const bool collided = glm::dot(nextTail - preCollisionTail, nextTail - preCollisionTail) > (1.0e-8f * worldScale * worldScale);
				const vec3 deltaMove = nextTail - j.currentTailWorld;
				const f32 settleEps = 1.0e-4f * worldScale;
				if (glm::dot(deltaMove, deltaMove) < (settleEps * settleEps))
				{
					nextTail = j.currentTailWorld;
					j.prevTailWorld = nextTail;
				}
				else if (collided)
				{
					// 충돌체 밀어내기 변위가 다음 프레임 관성으로 되먹임되며 떨리는 현상을 방지한다.
					j.prevTailWorld = nextTail - deltaMove * 0.25f;
				}
				else
				{
					j.prevTailWorld = j.currentTailWorld;
				}
				j.currentTailWorld = nextTail;

				// 본 축을 계산된 꼬리 방향으로 정렬해 로컬 회전에 반영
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
