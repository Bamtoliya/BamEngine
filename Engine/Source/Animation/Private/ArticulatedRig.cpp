#include "ArticulatedRig.h"

#include "ColliderComponent.h"
#include "Entity.h"
#include "RigidBodyComponent.h"
#include "Scene.h"
#include "TransformComponent.h"
#include "TransformSystem.h"
#include "WorldTransformComponent.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <cmath>

namespace Engine
{
	namespace
	{
		f32 ExtractTwistAngleAroundAxis(const quat& rotation, const vec3& axis)
		{
			const f32 axisLen = glm::length(axis);
			if (!std::isfinite(axisLen) || axisLen < 1.0e-5f)
				return 0.0f;
			const vec3 nAxis = axis / axisLen;
			quat q = glm::normalize(rotation);
			if (q.w < 0.0f) q = -q;
			const vec3 v(q.x, q.y, q.z);
			const f32 proj = glm::dot(v, nAxis);
			const quat twistRaw(q.w, nAxis.x * proj, nAxis.y * proj, nAxis.z * proj);
			const f32 twistLen = glm::length(twistRaw);
			if (!std::isfinite(twistLen) || twistLen < 1.0e-6f)
				return 0.0f;
			const quat twist = twistRaw / twistLen;
			const f32 sinHalf = glm::dot(vec3(twist.x, twist.y, twist.z), nAxis);
			return 2.0f * std::atan2(sinHalf, twist.w);
		}
	}

	bool ArticulatedRig::Build(Scene& scene, const std::vector<ArticulatedBoneDesc>& descs)
	{
		Destroy(scene);
		if (descs.empty()) return false;

		auto& registry = scene.GetRegistry();
		m_Bodies.reserve(descs.size());

		// 1. 각 링크의 ECS 강체·콜라이더 엔티티 생성
		for (std::size_t i = 0; i < descs.size(); ++i)
		{
			const auto& d = descs[i];
			if (d.parentBodyIndex >= static_cast<int32>(i))
			{
				Destroy(scene);
				return false;
			}

			const entt::entity entity = scene.CreateEntity().GetEntityHandle();
			auto& tr = registry.get_or_emplace<TransformComponent>(entity);
			auto& worldTr = registry.get_or_emplace<WorldTransformComponent>(entity);
			const bool posOk = tr.SetLocalPosition(d.initialWorldPosition);
			const bool rotOk = tr.SetLocalRotation(glm::normalize(d.initialWorldRotation));
			if (posOk && rotOk)
				(void)TransformSystem::UpdateRootWorld(tr, worldTr);

			auto& col = registry.emplace<ColliderComponent>(entity);
			BoxShape box{};
			box.Size = glm::max(d.halfExtents * 2.0f, vec3(0.02f));
			ColliderSettings colSettings{};
			colSettings.Friction = std::max(0.0f, d.friction);
			colSettings.Restitution = std::clamp(d.restitution, 0.0f, 1.0f);
			(void)col.SetShape(box);
			(void)col.SetSettings(colSettings);

			auto& rb = registry.emplace<RigidBodyComponent>(entity);
			const bool isStatic = (d.parentBodyIndex < 0 && d.rootIsStatic);
			rb.BodyType = isStatic ? ERigidBodyType::Static : ERigidBodyType::Dynamic;
			rb.Mass = std::max(d.mass, 0.05f);
			rb.LinearDamping = std::max(d.linearDamping, 0.0f);
			rb.AngularDamping = std::max(d.angularDamping, 0.0f);
			rb.GravityScale = 1.0f;
			rb.FreezeRotation = false;

			ArticulatedRigBodyState state{};
			state.entity = entity;
			state.boneIndex = d.boneIndex;
			state.parentBodyIndex = d.parentBodyIndex;
			state.jointType = d.jointType;
			state.jointAxis = glm::length(d.jointAxis) > 1.0e-5f ? glm::normalize(d.jointAxis) : vec3(0.0f, 0.0f, 1.0f);
			state.boneToBodyLocal = d.boneToBodyLocal;
			m_Bodies.push_back(state);
		}

		(void)TransformSystem::UpdateHierarchy(registry);

		// 2. 부모-자식 Jolt 관절 제약 생성 및 PD 모터 설정
		for (std::size_t i = 0; i < descs.size(); ++i)
		{
			const auto& d = descs[i];
			if (d.parentBodyIndex < 0) continue;

			const std::size_t parentIdx = static_cast<std::size_t>(d.parentBodyIndex);
			PhysicsConstraint3DDesc cDesc{};
			cDesc.type = d.jointType;
			cDesc.entityA = m_Bodies[parentIdx].entity;
			cDesc.entityB = m_Bodies[i].entity;
			cDesc.anchorA = d.jointAnchorParent;
			cDesc.anchorB = d.jointAnchorChild;
			cDesc.axis = d.jointAxis;
			cDesc.normalAxis = d.jointNormalAxis;
			cDesc.minLimit = d.hingeMinLimit;
			cDesc.maxLimit = d.hingeMaxLimit;
			cDesc.linearLimitMin = vec3(0.0f);
			cDesc.linearLimitMax = vec3(0.0f);
			cDesc.angularLimitMin = d.angularLimitMin;
			cDesc.angularLimitMax = d.angularLimitMax;
			cDesc.swingNormalHalfConeAngle = d.swingNormalHalfConeAngle;
			cDesc.swingPlaneHalfConeAngle = d.swingPlaneHalfConeAngle;
			cDesc.twistMinAngle = d.twistMinAngle;
			cDesc.twistMaxAngle = d.twistMaxAngle;
			cDesc.enableCollision = false;

			const uint64 handle = PhysicsSystem::CreateConstraint3D(scene, cDesc);
			if (handle == 0u)
			{
				Destroy(scene);
				return false;
			}
			m_Bodies[i].constraintHandle = handle;

			if (d.motor.mode != EPhysicsMotorMode::Off)
			{
				(void)PhysicsSystem::ConfigureJointMotor3D(scene, handle, d.motor);
			}
		}

		return true;
	}

	void ArticulatedRig::Destroy(Scene& scene)
	{
		for (auto& body : m_Bodies)
		{
			if (body.constraintHandle != 0u)
			{
				PhysicsSystem::DestroyConstraint3D(scene, body.constraintHandle);
				body.constraintHandle = 0u;
			}
		}
		auto& registry = scene.GetRegistry();
		for (auto& body : m_Bodies)
		{
			if (body.entity != entt::null && registry.valid(body.entity))
			{
				(void)scene.DestroyEntity(Entity(body.entity, &scene));
			}
			body.entity = entt::null;
		}
		m_Bodies.clear();
	}

	entt::entity ArticulatedRig::GetBodyEntity(std::size_t bodyIndex) const
	{
		return bodyIndex < m_Bodies.size() ? m_Bodies[bodyIndex].entity : entt::null;
	}

	uint64 ArticulatedRig::GetJointHandle(std::size_t bodyIndex) const
	{
		return bodyIndex < m_Bodies.size() ? m_Bodies[bodyIndex].constraintHandle : 0u;
	}

	bool ArticulatedRig::ConfigureJointMotor(Scene& scene, std::size_t bodyIndex, const PhysicsJointMotorSettings& settings) const
	{
		const uint64 handle = GetJointHandle(bodyIndex);
		return handle != 0u && PhysicsSystem::ConfigureJointMotor3D(scene, handle, settings);
	}

	bool ArticulatedRig::SetJointTarget(Scene& scene, std::size_t bodyIndex, const PhysicsJointMotorTarget& target) const
	{
		const uint64 handle = GetJointHandle(bodyIndex);
		return handle != 0u && PhysicsSystem::SetJointMotorTarget3D(scene, handle, target);
	}

	bool ArticulatedRig::SetJointHingeTarget(Scene& scene, std::size_t bodyIndex, f32 targetAngleRad, f32 targetAngVel) const
	{
		PhysicsJointMotorTarget target{};
		target.targetAngle = targetAngleRad;
		target.targetAngularVelocity = targetAngVel;
		return SetJointTarget(scene, bodyIndex, target);
	}

	bool ArticulatedRig::SetJointOrientationTarget(Scene& scene, std::size_t bodyIndex, const quat& targetOrientation, const vec3& targetAngVel) const
	{
		PhysicsJointMotorTarget target{};
		target.targetOrientation = targetOrientation;
		target.targetAngularVelocity3D = targetAngVel;
		return SetJointTarget(scene, bodyIndex, target);
	}

	bool ArticulatedRig::GetJointState(const Scene& scene, std::size_t bodyIndex, PhysicsJointState3D& outState) const
	{
		const uint64 handle = GetJointHandle(bodyIndex);
		return handle != 0u && PhysicsSystem::GetJointState3D(scene, handle, outState);
	}

	bool ArticulatedRig::HasBodyContact(const Scene& scene, std::size_t bodyIndex, vec3* outAverageNormal) const
	{
		const entt::entity entity = GetBodyEntity(bodyIndex);
		return entity != entt::null && PhysicsSystem::HasEntityContact3D(scene, entity, outAverageNormal);
	}

	void ArticulatedRig::DriveFromLocalPose(Scene& scene, const Skeleton& skeleton, const std::vector<BoneLocalPose>& localPose) const
	{
		const std::size_t boneCount = skeleton.GetBones().size();
		if (localPose.size() < boneCount) return;

		for (std::size_t i = 0; i < m_Bodies.size(); ++i)
		{
			const auto& body = m_Bodies[i];
			if (body.constraintHandle == 0u) continue;
			if (body.boneIndex < 0 || static_cast<std::size_t>(body.boneIndex) >= boneCount) continue;

			const quat& rot = localPose[static_cast<std::size_t>(body.boneIndex)].Rotation;
			if (body.jointType == EPhysicsConstraint3DType::Hinge)
			{
				const f32 angle = ExtractTwistAngleAroundAxis(rot, body.jointAxis);
				(void)SetJointHingeTarget(scene, i, angle);
			}
			else if (body.jointType == EPhysicsConstraint3DType::SixDOF || body.jointType == EPhysicsConstraint3DType::SwingTwist)
			{
				(void)SetJointOrientationTarget(scene, i, rot);
			}
		}
	}

	void ArticulatedRig::WriteSkinningMatrices(const Scene& scene, const Skeleton& skeleton, const mat4& animatorWorld, std::vector<mat4>& outBoneMatrices) const
	{
		const auto& bones = skeleton.GetBones();
		const std::size_t boneCount = bones.size();
		outBoneMatrices.assign(boneCount, mat4(1.0f));
		if (boneCount == 0u) return;

		const auto& registry = scene.GetRegistry();
		const mat4 invAnimatorWorld = glm::inverse(animatorWorld);

		std::vector<int32> boneToBody(boneCount, -1);
		for (std::size_t i = 0; i < m_Bodies.size(); ++i)
		{
			const int32 bi = m_Bodies[i].boneIndex;
			if (bi >= 0 && static_cast<std::size_t>(bi) < boneCount)
				boneToBody[static_cast<std::size_t>(bi)] = static_cast<int32>(i);
		}

		std::vector<mat4> globalTransforms(boneCount, mat4(1.0f));
		for (std::size_t i = 0; i < boneCount; ++i)
		{
			const int32 bodyIdx = boneToBody[i];
			if (bodyIdx >= 0)
			{
				const auto& body = m_Bodies[static_cast<std::size_t>(bodyIdx)];
				if (body.entity != entt::null && registry.valid(body.entity))
				{
					if (const auto* worldTr = registry.try_get<WorldTransformComponent>(body.entity))
					{
						globalTransforms[i] = invAnimatorWorld * worldTr->worldMatrix * body.boneToBodyLocal;
						outBoneMatrices[i] = globalTransforms[i] * bones[i].OffsetMatrix;
						continue;
					}
				}
			}

			const int32 parent = bones[i].ParentIndex;
			if (parent >= 0 && static_cast<std::size_t>(parent) < i)
				globalTransforms[i] = globalTransforms[static_cast<std::size_t>(parent)] * bones[i].LocalTransform;
			else
				globalTransforms[i] = bones[i].LocalTransform;

			outBoneMatrices[i] = globalTransforms[i] * bones[i].OffsetMatrix;
		}
	}
}
