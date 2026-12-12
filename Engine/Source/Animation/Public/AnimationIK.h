#pragma once

#include "ComponentAnnotations.h"
#include "Skeleton.h"
#include "AnimationEvaluator.h"
#include "Scene.h"
#include "PhysicsSystem.h"
#include "Unicode.h"
#include <entt/entity/entity.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/gtx/norm.hpp>
#include <glm/gtx/quaternion.hpp>
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace Engine
{
	using BonePose = BoneLocalPose;
	struct TwoBoneIKSolution
	{
		vec3 newMidPos = vec3(0.0f);
		vec3 newEndPos = vec3(0.0f);
		quat rootRotationOffset = glm::identity<quat>();
		quat midRotationOffset = glm::identity<quat>();
		bool solved = false;
	};

	struct LookAtIKSolution
	{
		quat rotationOffset = glm::identity<quat>();
		bool solved = false;
	};

	namespace AnimationIKInternal
	{
		inline quat RotationBetweenVectors(const vec3& from, const vec3& to)
		{
			const float lenFrom = glm::length(from);
			const float lenTo = glm::length(to);
			if (lenFrom < 1e-6f || lenTo < 1e-6f)
				return glm::identity<quat>();

			const vec3 u = from / lenFrom;
			const vec3 v = to / lenTo;

			const float dotVal = glm::clamp(glm::dot(u, v), -1.0f, 1.0f);
			if (dotVal > 0.999999f)
				return glm::identity<quat>();

			if (dotVal < -0.999999f)
			{
				vec3 ortho = std::abs(u.x) < 0.8f ? vec3(1.0f, 0.0f, 0.0f) : vec3(0.0f, 1.0f, 0.0f);
				vec3 axis = glm::normalize(glm::cross(u, ortho));
				return glm::angleAxis(glm::pi<float>(), axis);
			}

			const float angle = std::acos(dotVal);
			const vec3 axis = glm::normalize(glm::cross(u, v));
			return glm::angleAxis(angle, axis);
		}
	}

	inline TwoBoneIKSolution SolveTwoBoneIK(
		const vec3& rootPos,
		const vec3& midPos,
		const vec3& endPos,
		const vec3& targetPos,
		const vec3& poleVector,
		f32 weight = 1.0f,
		f32 softDistanceRatio = 0.95f)
	{
		TwoBoneIKSolution solution;
		const vec3 vRootMid = midPos - rootPos;
		const vec3 vMidEnd = endPos - midPos;
		const float len1 = glm::length(vRootMid);
		const float len2 = glm::length(vMidEnd);

		if (len1 < 1e-4f || len2 < 1e-4f)
			return solution;

		const float maxDist = len1 + len2;
		const float minDist = std::abs(len1 - len2);

		const vec3 vRootTarget = targetPos - rootPos;
		const float dist = glm::length(vRootTarget);
		const vec3 dir = (dist > 1e-4f) ? (vRootTarget / dist) : glm::normalize(vRootMid);

		// Soft distance clamping near max extension
		const float ratio = std::clamp(softDistanceRatio, 0.5f, 0.999f);
		const float softDist = maxDist * ratio;
		float clampedDist = dist;
		if (dist > softDist)
		{
			const float da = maxDist - softDist;
			clampedDist = softDist + da * (1.0f - std::exp(-(dist - softDist) / da));
		}
		clampedDist = glm::clamp(clampedDist, minDist + 1e-4f, maxDist - 1e-4f);
		const vec3 effectiveTarget = rootPos + dir * clampedDist;

		// Law of cosines for triangle angles
		const float cosAlpha = glm::clamp((len1 * len1 + clampedDist * clampedDist - len2 * len2) / (2.0f * len1 * clampedDist), -1.0f, 1.0f);
		const float cosBeta = glm::clamp((len1 * len1 + len2 * len2 - clampedDist * clampedDist) / (2.0f * len1 * len2), -1.0f, 1.0f);
		const float angleAlpha = std::acos(cosAlpha);

		// Determine bend plane using pole vector
		const vec3 poleDir = poleVector - rootPos;
		vec3 planeNormal = glm::cross(dir, poleDir);
		if (glm::length2(planeNormal) < 1e-6f)
		{
			planeNormal = glm::cross(dir, midPos - rootPos);
			if (glm::length2(planeNormal) < 1e-6f)
			{
				planeNormal = (std::abs(dir.y) < 0.9f) ? glm::cross(dir, vec3(0.0f, 1.0f, 0.0f)) : glm::cross(dir, vec3(1.0f, 0.0f, 0.0f));
			}
		}
		planeNormal = glm::normalize(planeNormal);
		const vec3 bendDir = glm::normalize(glm::cross(planeNormal, dir));

		// Solved positions preserving exact bone lengths
		const vec3 solvedMid = rootPos + dir * (len1 * std::cos(angleAlpha)) + bendDir * (len1 * std::sin(angleAlpha));
		const vec3 solvedEnd = effectiveTarget;

		// Rotation offsets
		const vec3 vRootSolvedMid = solvedMid - rootPos;
		const quat rotRoot = AnimationIKInternal::RotationBetweenVectors(vRootMid, vRootSolvedMid);
		const vec3 rotatedMidEnd = rotRoot * vMidEnd;
		const vec3 vSolvedMidEnd = solvedEnd - solvedMid;
		const quat rotMid = AnimationIKInternal::RotationBetweenVectors(rotatedMidEnd, vSolvedMidEnd);

		const float blendWeight = std::clamp(weight, 0.0f, 1.0f);
		solution.rootRotationOffset = glm::slerp(glm::identity<quat>(), rotRoot, blendWeight);
		solution.midRotationOffset = glm::slerp(glm::identity<quat>(), rotMid, blendWeight);

		solution.newMidPos = rootPos + solution.rootRotationOffset * vRootMid;
		solution.newEndPos = solution.newMidPos + (solution.rootRotationOffset * solution.midRotationOffset) * vMidEnd;
		solution.solved = true;
		return solution;
	}

	inline LookAtIKSolution SolveLookAtIK(
		const vec3& bonePos,
		const quat& boneRot,
		const vec3& targetPos,
		const vec3& localForward = vec3(0.0f, 0.0f, 1.0f),
		const vec3& localUp = vec3(0.0f, 1.0f, 0.0f),
		float maxYaw = 1.22173f, // ~70 deg
		float maxPitch = 0.872665f, // ~50 deg
		float weight = 1.0f)
	{
		LookAtIKSolution solution;
		const vec3 toTarget = targetPos - bonePos;
		const float dist = glm::length(toTarget);
		if (dist < 1e-4f)
		{
			solution.solved = true;
			return solution;
		}

		const vec3 worldTargetDir = toTarget / dist;
		const vec3 localTargetDir = glm::inverse(boneRot) * worldTargetDir;

		const vec3 fwd = glm::normalize(localForward);
		vec3 up = glm::normalize(localUp);
		const vec3 right = glm::normalize(glm::cross(up, fwd));
		up = glm::cross(fwd, right);

		const float yaw = std::atan2(glm::dot(localTargetDir, right), glm::dot(localTargetDir, fwd));
		const float pitch = std::asin(glm::clamp(glm::dot(localTargetDir, up), -1.0f, 1.0f));

		const float clampedYaw = glm::clamp(yaw, -std::abs(maxYaw), std::abs(maxYaw));
		const float clampedPitch = glm::clamp(pitch, -std::abs(maxPitch), std::abs(maxPitch));

		const quat qYaw = glm::angleAxis(clampedYaw, up);
		const quat qPitch = glm::angleAxis(-clampedPitch, right);
		const vec3 clampedLocalDir = qYaw * qPitch * fwd;
		const vec3 clampedWorldDir = boneRot * clampedLocalDir;

		const vec3 currentWorldFwd = boneRot * fwd;
		const quat rotOffset = AnimationIKInternal::RotationBetweenVectors(currentWorldFwd, clampedWorldDir);

		const float blendWeight = std::clamp(weight, 0.0f, 1.0f);
		solution.rotationOffset = glm::slerp(glm::identity<quat>(), rotOffset, blendWeight);
		solution.solved = true;
		return solution;
	}

	STRUCT()
	struct TwoBoneIKChain
	{
		REFLECT_BODY()

		PROPERTY(EDITABLE, ALLOW_MISSING, META("BoneName", true), DISPLAY_NAME("PROP_IK_ROOT_BONE"))
		std::string rootBoneName;

		PROPERTY(EDITABLE, ALLOW_MISSING, META("BoneName", true), DISPLAY_NAME("PROP_IK_MID_BONE"))
		std::string midBoneName;

		PROPERTY(EDITABLE, ALLOW_MISSING, META("BoneName", true), DISPLAY_NAME("PROP_IK_END_BONE"))
		std::string endBoneName;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TARGET_POSITION"))
		vec3 targetPosition = vec3(0.0f);

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_IK_POLE_VECTOR"))
		vec3 poleVector = vec3(0.0f, 0.0f, 1.0f);

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_IK_WEIGHT"))
		float weight = 1.0f;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_IK_TARGET_WORLD_SPACE"))
		bool targetInWorldSpace = true;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_ENABLED"))
		bool enabled = true;

		// 발 지면 IK 런타임 상태: 보간된 높이 보정량과 IK 블렌드(레이캐스트 실패 시 0으로 복귀).
		PROPERTY(READONLY, NOSERIALIZE, CATEGORY("CATEGORY_RUNTIME_STATE"), DISPLAY_NAME("PROP_IK_GROUND_OFFSET"))
		float footGroundOffsetY = 0.0f;

		PROPERTY(READONLY, NOSERIALIZE, CATEGORY("CATEGORY_RUNTIME_STATE"), DISPLAY_NAME("PROP_IK_GROUND_BLEND"))
		float footGroundBlend = 1.0f;
	};

	STRUCT()
	struct LookAtIKTarget
	{
		REFLECT_BODY()

		PROPERTY(EDITABLE, ALLOW_MISSING, META("BoneName", true), DISPLAY_NAME("PROP_BONE"))
		std::string boneName;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TARGET_POSITION"))
		vec3 targetPosition = vec3(0.0f);

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_IK_FORWARD_AXIS"))
		vec3 forwardAxis = vec3(0.0f, 0.0f, 1.0f);

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_IK_UP_AXIS"))
		vec3 upAxis = vec3(0.0f, 1.0f, 0.0f);

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_IK_MAX_YAW"))
		float maxYawAngle = 1.22173f;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_IK_MAX_PITCH"))
		float maxPitchAngle = 0.872665f;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_IK_WEIGHT"))
		float weight = 1.0f;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_IK_TARGET_WORLD_SPACE"))
		bool targetInWorldSpace = true;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_ENABLED"))
		bool enabled = true;
	};

	STRUCT(COMPONENT, CATEGORY("CATEGORY_RENDER"), DISPLAY_NAME("STRUCT_ANIMATION_IK"))
	struct AnimationIKComponent
	{
		REFLECT_BODY()

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_ENABLED"))
		bool enabled = true;

		static constexpr auto ComponentEnableMember = &AnimationIKComponent::enabled;

		PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_IK_CHAINS"), DISPLAY_NAME("PROP_IK_TWO_BONE_CHAINS"))
		std::vector<TwoBoneIKChain> twoBoneChains;

		PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_IK_CHAINS"), DISPLAY_NAME("PROP_IK_LOOK_AT_TARGETS"))
		std::vector<LookAtIKTarget> lookAtTargets;

		PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_FOOT_GROUND_IK"), DISPLAY_NAME("PROP_IK_ENABLE_FOOT_GROUND"))
		bool enableFootGroundIK = false;

		PROPERTY(EDITABLE, ALLOW_MISSING, EDITCONDITION(enableFootGroundIK), CATEGORY("CATEGORY_FOOT_GROUND_IK"),
		    DISPLAY_NAME("PROP_IK_LEFT_FOOT_CHAIN_INDEX"))
		int32 leftFootChainIndex = 0;

		PROPERTY(EDITABLE, ALLOW_MISSING, EDITCONDITION(enableFootGroundIK), CATEGORY("CATEGORY_FOOT_GROUND_IK"),
		    DISPLAY_NAME("PROP_IK_RIGHT_FOOT_CHAIN_INDEX"))
		int32 rightFootChainIndex = 1;

		PROPERTY(EDITABLE, ALLOW_MISSING, EDITCONDITION(enableFootGroundIK), META("BoneName", true),
		    CATEGORY("CATEGORY_FOOT_GROUND_IK"), DISPLAY_NAME("PROP_IK_PELVIS_BONE"))
		std::string pelvisBoneName;

		PROPERTY(EDITABLE, ALLOW_MISSING, EDITCONDITION(enableFootGroundIK), CATEGORY("CATEGORY_FOOT_GROUND_IK"),
		    DISPLAY_NAME("PROP_IK_FOOT_HEIGHT_OFFSET"))
		f32 footHeightOffset = 0.05f;

		PROPERTY(EDITABLE, ALLOW_MISSING, EDITCONDITION(enableFootGroundIK), CATEGORY("CATEGORY_FOOT_GROUND_IK"),
		    DISPLAY_NAME("PROP_IK_RAYCAST_UP_OFFSET"))
		f32 raycastUpOffset = 0.5f;

		PROPERTY(EDITABLE, ALLOW_MISSING, EDITCONDITION(enableFootGroundIK), CATEGORY("CATEGORY_FOOT_GROUND_IK"),
		    DISPLAY_NAME("PROP_IK_RAYCAST_DOWN_DISTANCE"))
		f32 raycastDownDistance = 1.2f;

		PROPERTY(EDITABLE, ALLOW_MISSING, EDITCONDITION(enableFootGroundIK), CATEGORY("CATEGORY_FOOT_GROUND_IK"),
		    DISPLAY_NAME("PROP_IK_MAX_PELVIS_OFFSET"))
		f32 maxPelvisOffset = 0.4f;

		PROPERTY(EDITABLE, ALLOW_MISSING, EDITCONDITION(enableFootGroundIK), CATEGORY("CATEGORY_FOOT_GROUND_IK"),
		    DISPLAY_NAME("PROP_IK_PELVIS_SMOOTH_SPEED"))
		f32 pelvisSmoothSpeed = 10.0f;

		PROPERTY(EDITABLE, ALLOW_MISSING, EDITCONDITION(enableFootGroundIK), CATEGORY("CATEGORY_FOOT_GROUND_IK"),
		    DISPLAY_NAME("PROP_IK_GROUND_LAYER_MASK"))
		uint32 groundLayerMask = 0xFFFFFFFF;

		// 0이면 발이 얼마나 떠 있든 지면에 완전히 맞춘다. >0이면 발이 지면 위로 이 높이 이상 떠 있을 때 보정을 끈다(걷기 중 공중 발 보호).
		PROPERTY(EDITABLE, ALLOW_MISSING, EDITCONDITION(enableFootGroundIK), CATEGORY("CATEGORY_FOOT_GROUND_IK"),
		    DISPLAY_NAME("PROP_IK_FOOT_LIFT_BLEND_HEIGHT"))
		f32 footLiftBlendHeight = 0.0f;

		PROPERTY(READONLY, NOSERIALIZE, CATEGORY("CATEGORY_RUNTIME_STATE"), DISPLAY_NAME("PROP_IK_CURRENT_PELVIS_OFFSET"))
		f32 currentPelvisOffset = 0.0f;
	};

	// 발 IK의 순수 수학부(레이캐스트·씬 의존 없음). FootIKCheck.cpp에서 수치 검사한다.
	namespace FootGroundIK
	{
		// speed<=0 또는 dt<=0이면 즉시 목표값으로 이동한다.
		inline f32 SmoothToward(f32 current, f32 target, f32 speed, f32 dt)
		{
			if (dt <= 0.0f || speed <= 0.0f)
				return target;
			return glm::mix(current, target, std::clamp(dt * speed, 0.0f, 1.0f));
		}

		// 지면 위 목표 높이와 현재 발 높이의 차이. footAboveBlend>0이면 발이 지면에서 그만큼 떠 있을 때 보정을 0까지 줄인다(공중 발 고정 방지).
		inline f32 FootDelta(f32 groundY, f32 footHeightOffset, f32 footY, f32 footAboveBlend)
		{
			const f32 desiredY = groundY + footHeightOffset;
			const f32 delta = desiredY - footY;
			if (footAboveBlend <= 0.0f)
				return delta;
			const f32 above = std::max(footY - desiredY, 0.0f);
			return delta * (1.0f - std::clamp(above / footAboveBlend, 0.0f, 1.0f));
		}

		// 가장 낮게 내려가야 하는 발 기준 골반 하강량(0 이하). count가 0이면 0.
		inline f32 PelvisDrop(const f32* deltas, size_t count, f32 maxPelvisOffset)
		{
			f32 lowest = 0.0f;
			for (size_t i = 0; i < count; ++i)
				lowest = std::min(lowest, deltas[i]);
			return std::max(lowest, -std::abs(maxPelvisOffset));
		}
	}

	namespace AnimationIKInternal
	{
		// globalPose는 호출 전에 FK로 채워져 있어야 한다. 반환값은 갱신된 골반 오프셋(ikComp.currentPelvisOffset).
		inline void UpdateFootChains(const Scene& scene, entt::entity entity, const Skeleton& skeleton, const std::vector<mat4>& globalPose, AnimationIKComponent& ikComp, const mat4& entityWorldMatrix, f32 dt)
		{
			const auto& bones = skeleton.GetBones();
			f32 deltas[2] = {};
			size_t deltaCount = 0;

			const int32 footIndices[2] = { ikComp.leftFootChainIndex, ikComp.rightFootChainIndex };
			for (int32 chainIdx : footIndices)
			{
				if (chainIdx < 0 || static_cast<size_t>(chainIdx) >= ikComp.twoBoneChains.size())
					continue;

				auto& chain = ikComp.twoBoneChains[chainIdx];
				if (!chain.enabled)
					continue;

				const std::wstring wEnd{ Unicode::Utf8ToWide(chain.endBoneName) };
				const uint32 endBoneIdx = skeleton.GetBoneIndex(wEnd);
				if (endBoneIdx >= bones.size())
					continue;

				const vec3 footWorldPos = vec3(entityWorldMatrix * globalPose[endBoneIdx][3]);

				const Ray ray(footWorldPos + vec3(0.0f, ikComp.raycastUpOffset, 0.0f), vec3(0.0f, -1.0f, 0.0f));
				RaycastQuery query{};
				query.maxDistance = ikComp.raycastUpOffset + ikComp.raycastDownDistance;
				query.layerMask = ikComp.groundLayerMask;
				query.includeTrigger = false;
				query.ignoreEntity = entity;

				SceneRaycastHit hit{};
				const bool gotHit = PhysicsSystem::Raycast(scene, ray, hit, query) && hit.Hit.hasHit;
				if (gotHit)
				{
					const f32 delta = FootGroundIK::FootDelta(hit.Hit.point.y, ikComp.footHeightOffset, footWorldPos.y, ikComp.footLiftBlendHeight);
					chain.footGroundOffsetY = FootGroundIK::SmoothToward(chain.footGroundOffsetY, delta, ikComp.pelvisSmoothSpeed, dt);
					deltas[deltaCount++] = delta;
				}
				// 실패 시 오프셋은 유지하고 블렌드만 0으로 낮춰 원래 포즈로 복귀한다.
				chain.footGroundBlend = FootGroundIK::SmoothToward(chain.footGroundBlend, gotHit ? 1.0f : 0.0f, ikComp.pelvisSmoothSpeed, dt);

				chain.targetPosition = footWorldPos + vec3(0.0f, chain.footGroundOffsetY, 0.0f);
				chain.targetInWorldSpace = true;
			}

			const f32 targetPelvisOffset = FootGroundIK::PelvisDrop(deltas, deltaCount, ikComp.maxPelvisOffset);
			ikComp.currentPelvisOffset = FootGroundIK::SmoothToward(ikComp.currentPelvisOffset, targetPelvisOffset, ikComp.pelvisSmoothSpeed, dt);
		}

		inline uint32 FindPelvisIndex(const Skeleton& skeleton, const AnimationIKComponent& ikComp, size_t poseSize)
		{
			uint32 pelvisIdx = UINT32_MAX;
			if (!ikComp.pelvisBoneName.empty())
				pelvisIdx = skeleton.GetBoneIndex(std::wstring{ Unicode::Utf8ToWide(ikComp.pelvisBoneName) });
			return pelvisIdx < poseSize ? pelvisIdx : 0;
		}
	}

	inline void UpdateFootGroundIK(
		const Scene& scene,
		entt::entity entity,
		const Skeleton& skeleton,
		std::vector<BoneLocalPose>& localPose,
		std::vector<mat4>& globalPose,
		AnimationIKComponent& ikComp,
		const mat4& entityWorldMatrix,
		f32 dt)
	{
		const auto& bones = skeleton.GetBones();
		if (bones.empty() || localPose.size() != bones.size())
			return;

		if (globalPose.size() != bones.size())
			globalPose.resize(bones.size());

		// Forward kinematics: build model-space global pose from local poses
		for (size_t i = 0; i < bones.size(); ++i)
		{
			const mat4 localM = glm::translate(mat4(1.0f), localPose[i].Position) *
				glm::toMat4(localPose[i].Rotation) * glm::scale(mat4(1.0f), localPose[i].Scale);
			const int32 parent = bones[i].ParentIndex;
			if (parent >= 0 && static_cast<size_t>(parent) < i)
				globalPose[i] = globalPose[parent] * localM;
			else
				globalPose[i] = localM;
		}

		AnimationIKInternal::UpdateFootChains(scene, entity, skeleton, globalPose, ikComp, entityWorldMatrix, dt);
		localPose[AnimationIKInternal::FindPelvisIndex(skeleton, ikComp, localPose.size())].Position.y += ikComp.currentPelvisOffset;
	}

	inline void UpdateFootGroundIK(
		const Scene& scene,
		entt::entity entity,
		const Skeleton& skeleton,
		std::vector<mat4>& localPose,
		std::vector<mat4>& globalPose,
		AnimationIKComponent& ikComp,
		const mat4& entityWorldMatrix,
		f32 dt)
	{
		const auto& bones = skeleton.GetBones();
		if (bones.empty() || localPose.size() != bones.size())
			return;

		if (globalPose.size() != bones.size())
			globalPose.resize(bones.size());

		for (size_t i = 0; i < bones.size(); ++i)
		{
			const int32 parent = bones[i].ParentIndex;
			if (parent >= 0 && static_cast<size_t>(parent) < i)
				globalPose[i] = globalPose[parent] * localPose[i];
			else
				globalPose[i] = localPose[i];
		}

		AnimationIKInternal::UpdateFootChains(scene, entity, skeleton, globalPose, ikComp, entityWorldMatrix, dt);
		localPose[AnimationIKInternal::FindPelvisIndex(skeleton, ikComp, localPose.size())][3].y += ikComp.currentPelvisOffset;
	}

	inline void ApplyAnimationIK(
		const Skeleton& skeleton,
		std::vector<mat4>& localPose,
		std::vector<mat4>& globalPose,
		const AnimationIKComponent& ikComp,
		const mat4& entityWorldMatrix)
	{
		const auto& bones = skeleton.GetBones();
		if (bones.empty() || !ikComp.enabled)
			return;

		if (localPose.size() != bones.size())
			return;

		if (globalPose.size() != bones.size())
			globalPose.resize(bones.size());

		// Forward kinematics: build model-space global pose from local matrices
		for (size_t i = 0; i < bones.size(); ++i)
		{
			const int32 parent = bones[i].ParentIndex;
			if (parent >= 0 && static_cast<size_t>(parent) < i)
				globalPose[i] = globalPose[parent] * localPose[i];
			else
				globalPose[i] = localPose[i];
		}

		const mat4 invEntityWorld = glm::inverse(entityWorldMatrix);

		// 1. Solve Two-Bone IK chains
		for (size_t chainIdx = 0; chainIdx < ikComp.twoBoneChains.size(); ++chainIdx)
		{
			const auto& chain = ikComp.twoBoneChains[chainIdx];
			const bool isFootChain = ikComp.enableFootGroundIK && (static_cast<int32>(chainIdx) == ikComp.leftFootChainIndex || static_cast<int32>(chainIdx) == ikComp.rightFootChainIndex);
			const f32 chainWeight = chain.weight * (isFootChain ? chain.footGroundBlend : 1.0f);
			if (!chain.enabled || chainWeight <= 1e-4f) continue;

			const std::wstring wRoot{ Unicode::Utf8ToWide(chain.rootBoneName) };
			const std::wstring wMid{ Unicode::Utf8ToWide(chain.midBoneName) };
			const std::wstring wEnd{ Unicode::Utf8ToWide(chain.endBoneName) };

			const uint32 rootIdx = skeleton.GetBoneIndex(wRoot);
			const uint32 midIdx = skeleton.GetBoneIndex(wMid);
			const uint32 endIdx = skeleton.GetBoneIndex(wEnd);

			if (rootIdx >= bones.size() || midIdx >= bones.size() || endIdx >= bones.size())
				continue;

			const vec3 rootPos = vec3(globalPose[rootIdx][3]);
			const vec3 midPos = vec3(globalPose[midIdx][3]);
			const vec3 endPos = vec3(globalPose[endIdx][3]);

			vec3 targetPos = chain.targetPosition;
			vec3 polePos = chain.poleVector;
			if (chain.targetInWorldSpace)
			{
				targetPos = vec3(invEntityWorld * vec4(chain.targetPosition, 1.0f));
				polePos = vec3(invEntityWorld * vec4(chain.poleVector, 1.0f));
			}

			const auto sol = SolveTwoBoneIK(rootPos, midPos, endPos, targetPos, polePos, chainWeight);
			if (!sol.solved) continue;

			// Apply root rotation offset
			const mat4 rootRotM = glm::toMat4(sol.rootRotationOffset);
			globalPose[rootIdx] = rootRotM * globalPose[rootIdx];

			const int32 rootParent = bones[rootIdx].ParentIndex;
			if (rootParent >= 0 && static_cast<size_t>(rootParent) < rootIdx)
				localPose[rootIdx] = glm::inverse(globalPose[rootParent]) * globalPose[rootIdx];
			else
				localPose[rootIdx] = globalPose[rootIdx];

			// Update mid global from updated root
			globalPose[midIdx] = globalPose[rootIdx] * localPose[midIdx];

			// Apply mid rotation offset
			const mat4 midRotM = glm::toMat4(sol.midRotationOffset);
			globalPose[midIdx] = midRotM * globalPose[midIdx];
			localPose[midIdx] = glm::inverse(globalPose[rootIdx]) * globalPose[midIdx];

			// Update subsequent descendant hierarchy
			for (size_t i = midIdx + 1; i < bones.size(); ++i)
			{
				const int32 p = bones[i].ParentIndex;
				if (p >= 0 && static_cast<size_t>(p) < i)
					globalPose[i] = globalPose[p] * localPose[i];
			}
		}

		// 2. Solve Look-At IK targets
		for (const auto& lookAt : ikComp.lookAtTargets)
		{
			if (!lookAt.enabled || lookAt.weight <= 0.0f) continue;

			const std::wstring wBone{ Unicode::Utf8ToWide(lookAt.boneName) };
			const uint32 boneIdx = skeleton.GetBoneIndex(wBone);
			if (boneIdx >= bones.size()) continue;

			const vec3 bonePos = vec3(globalPose[boneIdx][3]);
			const quat boneRot = glm::quat_cast(globalPose[boneIdx]);

			vec3 targetPos = lookAt.targetPosition;
			if (lookAt.targetInWorldSpace)
			{
				targetPos = vec3(invEntityWorld * vec4(lookAt.targetPosition, 1.0f));
			}

			const auto sol = SolveLookAtIK(bonePos, boneRot, targetPos, lookAt.forwardAxis, lookAt.upAxis,
				lookAt.maxYawAngle, lookAt.maxPitchAngle, lookAt.weight);
			if (!sol.solved) continue;

			const mat4 rotM = glm::toMat4(sol.rotationOffset);
			globalPose[boneIdx] = rotM * globalPose[boneIdx];

			const int32 p = bones[boneIdx].ParentIndex;
			if (p >= 0 && static_cast<size_t>(p) < boneIdx)
				localPose[boneIdx] = glm::inverse(globalPose[p]) * globalPose[boneIdx];
			else
				localPose[boneIdx] = globalPose[boneIdx];

			for (size_t i = boneIdx + 1; i < bones.size(); ++i)
			{
				const int32 parent = bones[i].ParentIndex;
				if (parent >= 0 && static_cast<size_t>(parent) < i)
					globalPose[i] = globalPose[parent] * localPose[i];
			}
		}
	}

	inline void ApplyAnimationIK(
		const Skeleton& skeleton,
		std::vector<BoneLocalPose>& localPose,
		std::vector<mat4>& skinningMatrices,
		const AnimationIKComponent& ikComp,
		const mat4& entityWorldMatrix)
	{
		const auto& bones = skeleton.GetBones();
		if (bones.empty() || localPose.size() != bones.size() || !ikComp.enabled)
			return;

		std::vector<mat4> localMats(bones.size());
		for (size_t i = 0; i < bones.size(); ++i)
		{
			localMats[i] = glm::translate(mat4(1.0f), localPose[i].Position) *
				glm::toMat4(localPose[i].Rotation) * glm::scale(mat4(1.0f), localPose[i].Scale);
		}
		std::vector<mat4> globalMats(bones.size());

		ApplyAnimationIK(skeleton, localMats, globalMats, ikComp, entityWorldMatrix);

		for (size_t i = 0; i < bones.size(); ++i)
		{
			localPose[i].Rotation = glm::quat_cast(localMats[i]);
		}
		AnimationEvaluator::BuildSkinningMatrices(skeleton, localPose, skinningMatrices);
	}
}
