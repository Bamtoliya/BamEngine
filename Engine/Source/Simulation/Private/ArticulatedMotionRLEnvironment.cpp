#include "ArticulatedMotionRLEnvironment.h"

#include "Animation.h"
#include "AnimationEvaluator.h"
#include "ColliderComponent.h"
#include "PhysicsSystem.h"
#include "RigidBodyComponent.h"
#include "Scene.h"
#include "Skeleton.h"
#include "TransformComponent.h"
#include "TransformSystem.h"
#include "WorldTransformComponent.h"

#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
#include <sstream>

namespace Engine
{
	namespace
	{
		constexpr f32 kTwoPi = 6.28318530718f;

		f32 SanitizeFinite(f32 v)
		{
			return std::isfinite(v) ? v : 0.0f;
		}

		f32 ExtractZAngle(const quat& qIn)
		{
			quat q = glm::normalize(qIn);
			if (q.w < 0.0f) q = -q;
			return 2.0f * std::atan2(q.z, q.w);
		}
	}

	ArticulatedMotionRLEnvironment::ArticulatedMotionRLEnvironment(ArticulatedMotionRLConfig config)
		: m_Config(std::move(config))
	{
		m_LinkCount = std::clamp(m_Config.LinkCount, 2, 8);
		m_NumJoints = m_LinkCount - 1;
		if (m_Config.Mode == EArticulatedTaskMode::DynamicBalance)
			m_Config.RootIsStatic = false;
		m_RefAngles.assign(static_cast<std::size_t>(m_NumJoints), 0.0f);
		m_RefAngVels.assign(static_cast<std::size_t>(m_NumJoints), 0.0f);
		Initialize();
	}

	ArticulatedMotionRLEnvironment::~ArticulatedMotionRLEnvironment()
	{
		Close();
	}

	void ArticulatedMotionRLEnvironment::BuildReferenceAssets()
	{
		DestroyReferenceAssets();

		SkeletonCreateDesc skelDesc{};
		skelDesc.Key = L"ArticulatedMotionRL_Skeleton";
		skelDesc.Bones.resize(static_cast<std::size_t>(m_LinkCount));
		for (int32 i = 0; i < m_LinkCount; ++i)
		{
			skelDesc.Bones[static_cast<std::size_t>(i)].Name = L"Link_" + std::to_wstring(i);
			skelDesc.Bones[static_cast<std::size_t>(i)].ParentIndex = i - 1;
			const f32 dy = (i == 0) ? 0.0f : -m_Config.LinkLength;
			skelDesc.Bones[static_cast<std::size_t>(i)].LocalTransform = glm::translate(mat4(1.0f), vec3(0.0f, dy, 0.0f));
			const mat4 bindGlobal = glm::translate(mat4(1.0f), vec3(0.0f, -m_Config.LinkLength * static_cast<f32>(i), 0.0f));
			skelDesc.Bones[static_cast<std::size_t>(i)].OffsetMatrix = glm::inverse(bindGlobal);
		}
		m_Skeleton = Skeleton::Create(&skelDesc);

		// 주기적 다관절 스윙/보행 패턴을 실제 Engine::Animation 클립으로 생성해 AnimationEvaluator로 샘플링한다.
		const f32 duration = std::max(m_Config.ReferenceCycleDuration, 0.25f);
		constexpr int32 kKeyCount = 25;
		AnimationCreateDesc animDesc{};
		animDesc.Key = L"ArticulatedMotionRL_ReferenceClip";
		animDesc.Name = L"ReferenceCycle";
		animDesc.Duration = static_cast<f64>(duration);
		animDesc.TicksPerSecond = 1.0;
		animDesc.Tracks.resize(static_cast<std::size_t>(m_NumJoints));

		for (int32 j = 0; j < m_NumJoints; ++j)
		{
			auto& track = animDesc.Tracks[static_cast<std::size_t>(j)];
			track.TargetBoneName = L"Link_" + std::to_wstring(j + 1);
			track.RotationKeyframes.reserve(static_cast<std::size_t>(kKeyCount));
			const f32 phaseOffset = static_cast<f32>(j) * 1.0471975f; // 링크별 60도 위상차
			const f32 amp = (m_Config.Mode == EArticulatedTaskMode::DynamicBalance)
				? (m_Config.ReferenceAmplitude * 0.25f)
				: (m_Config.ReferenceAmplitude * (1.0f - 0.12f * static_cast<f32>(j)));

			for (int32 k = 0; k < kKeyCount; ++k)
			{
				const f32 u = static_cast<f32>(k) / static_cast<f32>(kKeyCount - 1);
				const f32 angle = std::clamp(amp * std::sin(kTwoPi * u + phaseOffset), m_Config.HingeMinLimit, m_Config.HingeMaxLimit);
				QuaternionKeyframe kf{};
				kf.Time = static_cast<f64>(u * duration);
				kf.Value = glm::angleAxis(angle, vec3(0.0f, 0.0f, 1.0f));
				track.RotationKeyframes.push_back(kf);
			}
		}
		m_ReferenceClip = Animation::Create(&animDesc);
	}

	void ArticulatedMotionRLEnvironment::DestroyReferenceAssets()
	{
		if (m_ReferenceClip)
		{
			m_ReferenceClip->Free();
			delete static_cast<Resource*>(m_ReferenceClip);
			m_ReferenceClip = nullptr;
		}
		if (m_Skeleton)
		{
			m_Skeleton->Free();
			delete static_cast<Resource*>(m_Skeleton);
			m_Skeleton = nullptr;
		}
	}

	void ArticulatedMotionRLEnvironment::Initialize()
	{
		m_Rng.seed(std::random_device{}());

		if (!m_Scene)
		{
			SceneCreateDesc desc{};
			desc.name = L"ArticulatedMotionRLEnvironment";
			m_Scene = Scene::Create(&desc);
			if (m_Scene)
			{
				m_Scene->SetActive(true);
				m_Scene->SetPaused(false);
			}
		}

		if (!m_PhysicsSystem)
		{
			m_PhysicsSystem = PhysicsSystem::Create();
		}

		if (!m_Skeleton || !m_ReferenceClip)
		{
			BuildReferenceAssets();
		}

		m_Phase = 0.0f;
		m_ElapsedTime = 0.0f;
		m_EpisodeReward = 0.0f;
		m_LastMeanPoseError = 0.0f;
		m_StepCount = 0;
		SampleReferenceAtPhase(m_Phase, m_RefAngles, m_RefAngVels);
		RebuildSceneWorld();
	}

	void ArticulatedMotionRLEnvironment::Close()
	{
		if (m_Scene)
		{
			m_Rig.Destroy(*m_Scene);
			m_Scene->ClearEntities();
			m_Scene->Release();
			m_Scene = nullptr;
		}
		m_FloorEntity = entt::null;
		if (m_PhysicsSystem)
		{
			m_PhysicsSystem->Release();
			m_PhysicsSystem = nullptr;
		}
		DestroyReferenceAssets();
		m_StepCount = 0;
		m_ElapsedTime = 0.0f;
		m_EpisodeReward = 0.0f;
		m_LastMeanPoseError = 0.0f;
	}

	void ArticulatedMotionRLEnvironment::RebuildSceneWorld()
	{
		if (!m_Scene) return;

		m_Rig.Destroy(*m_Scene);
		m_Scene->ClearEntities();
		PhysicsSystem::ResetTriggerState3D(*m_Scene);
		m_FloorEntity = entt::null;

		auto& registry = m_Scene->GetRegistry();

		// 1. 정적 바닥(Y = 0 상면)
		{
			m_FloorEntity = m_Scene->CreateEntity().GetEntityHandle();
			auto& tr = registry.get_or_emplace<TransformComponent>(m_FloorEntity);
			auto& wtr = registry.get_or_emplace<WorldTransformComponent>(m_FloorEntity);
			if (tr.SetLocalPosition(vec3(0.0f, -0.5f, 0.0f)))
				(void)TransformSystem::UpdateRootWorld(tr, wtr);

			auto& col = registry.emplace<ColliderComponent>(m_FloorEntity);
			BoxShape floorBox{};
			floorBox.Size = vec3(24.0f, 1.0f, 24.0f);
			ColliderSettings cs{};
			cs.Friction = 0.85f;
			cs.Restitution = 0.0f;
			(void)col.SetShape(floorBox);
			(void)col.SetSettings(cs);

			auto& rb = registry.emplace<RigidBodyComponent>(m_FloorEntity);
			rb.BodyType = ERigidBodyType::Static;
		}

		// 2. 다관절 링크 체인 구성
		const f32 halfLen = std::max(m_Config.LinkLength * 0.5f, 0.05f);
		const f32 rootY = m_Config.RootIsStatic
			? (static_cast<f32>(m_LinkCount) * m_Config.LinkLength + 1.0f)
			: (static_cast<f32>(m_LinkCount) * m_Config.LinkLength - halfLen + 0.02f);

		std::vector<ArticulatedBoneDesc> descs(static_cast<std::size_t>(m_LinkCount));
		std::uniform_real_distribution<f32> noiseDist(-m_Config.ResetNoiseAngle, m_Config.ResetNoiseAngle);

		for (int32 i = 0; i < m_LinkCount; ++i)
		{
			auto& d = descs[static_cast<std::size_t>(i)];
			d.boneIndex = i;
			d.parentBodyIndex = i - 1;
			d.rootIsStatic = (i == 0) && m_Config.RootIsStatic;
			d.halfExtents = vec3(0.08f, halfLen, 0.08f);
			d.mass = std::max(m_Config.LinkMass, 0.1f);
			d.friction = 0.8f;
			d.linearDamping = 0.05f;
			d.angularDamping = 0.08f;

			d.jointType = EPhysicsConstraint3DType::Hinge;
			d.jointAnchorParent = vec3(0.0f, -halfLen, 0.0f);
			d.jointAnchorChild = vec3(0.0f, halfLen, 0.0f);
			d.jointAxis = vec3(0.0f, 0.0f, 1.0f);
			d.jointNormalAxis = vec3(1.0f, 0.0f, 0.0f);
			d.hingeMinLimit = m_Config.HingeMinLimit;
			d.hingeMaxLimit = m_Config.HingeMaxLimit;
			d.motor = { EPhysicsMotorMode::Position, m_Config.MotorFrequency, m_Config.MotorDamping, m_Config.MotorMaxTorque, 0.0f };
			d.initialWorldPosition = vec3(0.0f, rootY - m_Config.LinkLength * static_cast<f32>(i), 0.0f);
			d.initialWorldRotation = quat(1.0f, 0.0f, 0.0f, 0.0f);
		}

		(void)m_Rig.Build(*m_Scene, descs);

		// 초기 RSI 포즈 + 미세 섭동으로 모터 초기 목표 설정
		for (int32 j = 0; j < m_NumJoints; ++j)
		{
			const f32 noise = (m_Config.ResetNoiseAngle > 0.0f) ? noiseDist(m_Rng) : 0.0f;
			const f32 initAngle = std::clamp(m_RefAngles[static_cast<std::size_t>(j)] + noise, m_Config.HingeMinLimit, m_Config.HingeMaxLimit);
			(void)m_Rig.SetJointHingeTarget(*m_Scene, static_cast<std::size_t>(j + 1), initAngle);
		}

		// 초기 정착 1스텝 수행(충돌/제약 상태 초기화)
		std::vector<Scene*> scenes = { m_Scene };
		m_PhysicsSystem->OnFixedUpdate(m_Scene->GetRegistry(), scenes, m_Config.FixedDeltaTime);
	}

	void ArticulatedMotionRLEnvironment::SampleReferenceAtPhase(f32 phase, std::vector<f32>& outAngles, std::vector<f32>& outAngVels) const
	{
		outAngles.assign(static_cast<std::size_t>(m_NumJoints), 0.0f);
		outAngVels.assign(static_cast<std::size_t>(m_NumJoints), 0.0f);
		if (!m_Skeleton || !m_ReferenceClip) return;

		const f32 duration = std::max(static_cast<f32>(m_ReferenceClip->GetDuration()), 0.25f);
		const f32 wrappedPhase = phase - std::floor(phase);
		const f32 t = wrappedPhase * duration;
		constexpr f32 eps = 1.0f / 120.0f;
		const f32 tNext = std::fmod(t + eps, duration);

		std::vector<BoneLocalPose> poseNow;
		std::vector<BoneLocalPose> poseNext;
		AnimationEvaluator::EvaluateLocalPose(*m_ReferenceClip, *m_Skeleton, t, poseNow, true, 0.0f);
		AnimationEvaluator::EvaluateLocalPose(*m_ReferenceClip, *m_Skeleton, tNext, poseNext, true, 0.0f);

		for (int32 j = 0; j < m_NumJoints; ++j)
		{
			const std::size_t boneIdx = static_cast<std::size_t>(j + 1);
			if (boneIdx >= poseNow.size() || boneIdx >= poseNext.size()) continue;
			const f32 a0 = ExtractZAngle(poseNow[boneIdx].Rotation);
			const f32 a1 = ExtractZAngle(poseNext[boneIdx].Rotation);
			outAngles[static_cast<std::size_t>(j)] = a0;
			outAngVels[static_cast<std::size_t>(j)] = (a1 - a0) / eps;
		}
	}

	RLObservation ArticulatedMotionRLEnvironment::BuildObservation(const std::vector<PhysicsJointState3D>& jointStates, bool hasEndContact) const
	{
		RLObservation obs;
		obs.Data.reserve(static_cast<std::size_t>(GetObservationDim()));

		vec3 rootPos(0.0f);
		quat rootRot(1.0f, 0.0f, 0.0f, 0.0f);
		vec3 rootLinVel(0.0f);
		vec3 rootAngVel(0.0f);

		if (m_Scene)
		{
			const entt::entity rootEntity = m_Rig.GetBodyEntity(0);
			const auto& reg = m_Scene->GetRegistry();
			if (rootEntity != entt::null && reg.valid(rootEntity))
			{
				if (const auto* tr = reg.try_get<TransformComponent>(rootEntity))
				{
					rootPos = tr->position;
					rootRot = glm::normalize(tr->rotation);
				}
				if (const auto* rb = reg.try_get<RigidBodyComponent>(rootEntity))
				{
					rootLinVel = rb->LinearVelocity;
					rootAngVel = rb->AngularVelocity;
				}
			}
		}

		const vec3 rootUp = rootRot * vec3(0.0f, 1.0f, 0.0f);
		const quat invRootRot = glm::inverse(rootRot);
		const vec3 localLinVel = invRootRot * rootLinVel;
		const vec3 localAngVel = invRootRot * rootAngVel;

		obs.Data.push_back(SanitizeFinite(rootPos.y));
		obs.Data.push_back(SanitizeFinite(rootUp.x));
		obs.Data.push_back(SanitizeFinite(rootUp.y));
		obs.Data.push_back(SanitizeFinite(rootUp.z));
		obs.Data.push_back(SanitizeFinite(localLinVel.x));
		obs.Data.push_back(SanitizeFinite(localLinVel.y));
		obs.Data.push_back(SanitizeFinite(localLinVel.z));
		obs.Data.push_back(SanitizeFinite(localAngVel.x));
		obs.Data.push_back(SanitizeFinite(localAngVel.y));
		obs.Data.push_back(SanitizeFinite(localAngVel.z));

		for (int32 j = 0; j < m_NumJoints; ++j)
		{
			const std::size_t idx = static_cast<std::size_t>(j);
			const f32 angle = (idx < jointStates.size() && jointStates[idx].valid) ? jointStates[idx].hingeAngle : 0.0f;
			const f32 angVel = (idx < jointStates.size() && jointStates[idx].valid) ? jointStates[idx].hingeAngularVelocity : 0.0f;
			const f32 refAngle = (idx < m_RefAngles.size()) ? m_RefAngles[idx] : 0.0f;
			obs.Data.push_back(SanitizeFinite(angle));
			obs.Data.push_back(SanitizeFinite(angVel));
			obs.Data.push_back(SanitizeFinite(refAngle));
			obs.Data.push_back(SanitizeFinite(refAngle - angle));
		}

		obs.Data.push_back(hasEndContact ? 1.0f : 0.0f);
		obs.Data.push_back(SanitizeFinite(std::sin(kTwoPi * m_Phase)));
		obs.Data.push_back(SanitizeFinite(std::cos(kTwoPi * m_Phase)));
		return obs;
	}

	RLObservation ArticulatedMotionRLEnvironment::Reset(std::optional<uint64_t> seed)
	{
		if (!m_Scene || !m_PhysicsSystem || !m_Skeleton || !m_ReferenceClip)
			Initialize();

		if (seed.has_value())
			m_Rng.seed(seed.value());

		m_StepCount = 0;
		m_ElapsedTime = 0.0f;
		m_EpisodeReward = 0.0f;
		m_LastMeanPoseError = 0.0f;

		if (m_Config.RandomizeStartPhase)
		{
			std::uniform_real_distribution<f32> phaseDist(0.0f, 1.0f);
			m_Phase = phaseDist(m_Rng);
		}
		else
		{
			m_Phase = 0.0f;
		}

		SampleReferenceAtPhase(m_Phase, m_RefAngles, m_RefAngVels);
		RebuildSceneWorld();

		std::vector<PhysicsJointState3D> jointStates(static_cast<std::size_t>(m_NumJoints));
		for (int32 j = 0; j < m_NumJoints; ++j)
			(void)m_Rig.GetJointState(*m_Scene, static_cast<std::size_t>(j + 1), jointStates[static_cast<std::size_t>(j)]);

		const bool endContact = m_Rig.HasBodyContact(*m_Scene, static_cast<std::size_t>(m_LinkCount - 1));
		return BuildObservation(jointStates, endContact);
	}

	RLStepResult ArticulatedMotionRLEnvironment::Step(const RLAction& action)
	{
		if (!m_Scene || !m_PhysicsSystem || !m_Rig.IsBuilt())
			Initialize();

		// 1. 행동 해석 -> Jolt PD 모터 목표 각도 적용
		for (int32 j = 0; j < m_NumJoints; ++j)
		{
			const std::size_t idx = static_cast<std::size_t>(j);
			f32 a = 0.0f;
			if (action.Type == ERLActionType::Continuous && idx < action.ContinuousActions.size() &&
				std::isfinite(action.ContinuousActions[idx]))
			{
				a = std::clamp(action.ContinuousActions[idx], -1.0f, 1.0f);
			}

			const f32 baseAngle = m_Config.UseResidualControl ? m_RefAngles[idx] : 0.0f;
			const f32 targetAngle = std::clamp(baseAngle + a * m_Config.ActionAngleScale, m_Config.HingeMinLimit, m_Config.HingeMaxLimit);
			(void)m_Rig.SetJointHingeTarget(*m_Scene, idx + 1u, targetAngle);
		}

		// 2. 고정 스텝 물리 진행 및 기준 모션 위상 전진
		const int32 subSteps = std::max(m_Config.SubStepsPerAction, 1);
		std::vector<Scene*> scenes = { m_Scene };
		for (int32 s = 0; s < subSteps; ++s)
		{
			m_PhysicsSystem->OnFixedUpdate(m_Scene->GetRegistry(), scenes, m_Config.FixedDeltaTime);
		}

		const f32 stepDt = m_Config.FixedDeltaTime * static_cast<f32>(subSteps);
		m_ElapsedTime += stepDt;
		const f32 cycleDuration = std::max(m_Config.ReferenceCycleDuration, 0.25f);
		m_Phase = std::fmod(m_Phase + stepDt / cycleDuration, 1.0f);
		++m_StepCount;

		SampleReferenceAtPhase(m_Phase, m_RefAngles, m_RefAngVels);

		// 3. 관절 상태·접촉·루트 자세 수집 및 DeepMimic 보상 계산
		std::vector<PhysicsJointState3D> jointStates(static_cast<std::size_t>(m_NumJoints));
		f32 poseErrSqSum = 0.0f;
		f32 poseAbsErrSum = 0.0f;
		f32 velErrSqSum = 0.0f;
		f32 torqueNormSqSum = 0.0f;
		bool allFinite = true;
		const f32 torqueScale = std::max(m_Config.MotorMaxTorque * m_Config.FixedDeltaTime, 1.0f);

		for (int32 j = 0; j < m_NumJoints; ++j)
		{
			const std::size_t idx = static_cast<std::size_t>(j);
			if (m_Rig.GetJointState(*m_Scene, idx + 1u, jointStates[idx]) && jointStates[idx].valid)
			{
				const f32 ang = jointStates[idx].hingeAngle;
				const f32 vel = jointStates[idx].hingeAngularVelocity;
				const f32 torque = jointStates[idx].motorTorqueImpulse.z;
				if (!std::isfinite(ang) || !std::isfinite(vel) || !std::isfinite(torque))
				{
					allFinite = false;
				}
				else
				{
					const f32 pErr = ang - m_RefAngles[idx];
					const f32 vErr = vel - m_RefAngVels[idx];
					const f32 tNorm = torque / torqueScale;
					poseErrSqSum += pErr * pErr;
					poseAbsErrSum += std::abs(pErr);
					velErrSqSum += vErr * vErr;
					torqueNormSqSum += tNorm * tNorm;
				}
			}
		}

		const f32 invJoints = 1.0f / static_cast<f32>(std::max(m_NumJoints, 1));
		const f32 meanPoseErrSq = poseErrSqSum * invJoints;
		const f32 meanVelErrSq = velErrSqSum * invJoints;
		const f32 meanTorqueSq = std::clamp(torqueNormSqSum * invJoints, 0.0f, 10.0f);
		m_LastMeanPoseError = poseAbsErrSum * invJoints;

		f32 rootY = 1.0f;
		f32 upright = 1.0f;
		if (const entt::entity rootEntity = m_Rig.GetBodyEntity(0); rootEntity != entt::null && m_Scene->GetRegistry().valid(rootEntity))
		{
			if (const auto* tr = m_Scene->GetRegistry().try_get<TransformComponent>(rootEntity))
			{
				rootY = tr->position.y;
				const vec3 up = glm::normalize(tr->rotation) * vec3(0.0f, 1.0f, 0.0f);
				upright = std::clamp(up.y, 0.0f, 1.0f);
				if (!std::isfinite(rootY) || !std::isfinite(upright)) allFinite = false;
			}
		}

		const f32 rPose = std::exp(-m_Config.PoseRewardSharpness * meanPoseErrSq);
		const f32 rVel = std::exp(-m_Config.VelRewardSharpness * meanVelErrSq);
		f32 reward = m_Config.PoseRewardWeight * rPose +
			m_Config.VelRewardWeight * rVel +
			m_Config.UprightRewardWeight * upright -
			m_Config.TorquePenaltyWeight * meanTorqueSq;

		bool terminated = false;
		bool truncated = false;
		const char* reason = "running";

		if (!allFinite)
		{
			terminated = true;
			reward = m_Config.FallPenalty;
			reason = "non_finite";
		}
		else if (!m_Config.RootIsStatic && rootY < m_Config.FallHeightThreshold)
		{
			terminated = true;
			reward += m_Config.FallPenalty;
			reason = "fallen";
		}
		else if (m_StepCount >= m_Config.MaxSteps)
		{
			truncated = true;
			reason = "time_limit";
		}

		m_EpisodeReward += SanitizeFinite(reward);
		const bool endContact = m_Rig.HasBodyContact(*m_Scene, static_cast<std::size_t>(m_LinkCount - 1));

		RLStepResult result{};
		result.Observation = BuildObservation(jointStates, endContact);
		result.Reward = SanitizeFinite(reward);
		result.Terminated = terminated;
		result.Truncated = truncated;

		std::ostringstream info;
		info << "{\"steps\":" << m_StepCount
			<< ",\"phase\":" << SanitizeFinite(m_Phase)
			<< ",\"pose_error\":" << SanitizeFinite(m_LastMeanPoseError)
			<< ",\"episode_reward\":" << SanitizeFinite(m_EpisodeReward)
			<< ",\"end_contact\":" << (endContact ? "true" : "false")
			<< ",\"reason\":\"" << reason << "\"}";
		result.InfoJson = info.str();
		return result;
	}

	RLSpace ArticulatedMotionRLEnvironment::GetObservationSpace() const
	{
		RLSpace space;
		space.Type = ERLActionType::Continuous;
		const int64_t dim = GetObservationDim();
		space.Box.Shape = { dim };
		const f32 inf = std::numeric_limits<f32>::infinity();
		space.Box.Low.assign(static_cast<std::size_t>(dim), -inf);
		space.Box.High.assign(static_cast<std::size_t>(dim), inf);
		return space;
	}

	RLSpace ArticulatedMotionRLEnvironment::GetActionSpace() const
	{
		RLSpace space;
		space.Type = ERLActionType::Continuous;
		space.Box.Shape = { static_cast<int64_t>(m_NumJoints) };
		space.Box.Low.assign(static_cast<std::size_t>(m_NumJoints), -1.0f);
		space.Box.High.assign(static_cast<std::size_t>(m_NumJoints), 1.0f);
		return space;
	}
}
