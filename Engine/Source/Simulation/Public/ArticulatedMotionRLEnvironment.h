#pragma once

#include "ArticulatedRig.h"
#include "Engine_API.h"
#include "RLEnvironment.h"
#include "Types.h"

#include <entt/entity/entity.hpp>
#include <cstdint>
#include <optional>
#include <random>
#include <string>
#include <vector>

namespace Engine
{
	class Animation;
	class PhysicsSystem;
	class Scene;
	class Skeleton;

	enum class EArticulatedTaskMode : uint8
	{
		MotionTracking = 0, // DeepMimic형 기준 Animation 클립 추종
		DynamicBalance      // 바닥 접촉 + 넘어짐 종료가 있는 동적 다관절 균형
	};

	struct ENGINE_API ArticulatedMotionRLConfig
	{
		std::string Name = "ArticulatedTrack-v0";
		EArticulatedTaskMode Mode = EArticulatedTaskMode::MotionTracking;

		f32 FixedDeltaTime = 1.0f / 60.0f;
		int32 SubStepsPerAction = 2;
		int32 MaxSteps = 240;

		int32 LinkCount = 3; // 전체 링크 수(2..8). 구동 관절 수 = LinkCount - 1
		f32 LinkLength = 0.5f;
		f32 LinkMass = 1.5f;
		bool RootIsStatic = true; // MotionTracking 기본 true, DynamicBalance는 자동 false

		f32 HingeMinLimit = -1.4f;
		f32 HingeMaxLimit = 1.4f;
		f32 ActionAngleScale = 1.2f;
		bool UseResidualControl = false;

		f32 MotorFrequency = 10.0f;
		f32 MotorDamping = 1.0f;
		f32 MotorMaxTorque = 160.0f;

		// DeepMimic 기준 모션 주기 및 RSI(Reference State Initialization) 설정
		f32 ReferenceCycleDuration = 2.0f;
		f32 ReferenceAmplitude = 0.65f;
		bool RandomizeStartPhase = true;
		f32 ResetNoiseAngle = 0.05f;

		// 보상 가중치 및 조기 종료 임계값
		f32 PoseRewardWeight = 0.65f;
		f32 VelRewardWeight = 0.20f;
		f32 UprightRewardWeight = 0.15f;
		f32 TorquePenaltyWeight = 0.02f;
		f32 PoseRewardSharpness = 4.0f;
		f32 VelRewardSharpness = 0.25f;
		f32 FallHeightThreshold = 0.22f;
		f32 FallPenalty = -2.0f;
	};

	// ArticulatedRig(Jolt PD 모터) + Skeleton/Animation 기준 모션 샘플링 기반 DeepMimic형 RL 환경.
	class ENGINE_API ArticulatedMotionRLEnvironment final : public IRLEnvironment
	{
	public:
		explicit ArticulatedMotionRLEnvironment(ArticulatedMotionRLConfig config = {});
		virtual ~ArticulatedMotionRLEnvironment() override;

		ArticulatedMotionRLEnvironment(const ArticulatedMotionRLEnvironment&) = delete;
		ArticulatedMotionRLEnvironment& operator=(const ArticulatedMotionRLEnvironment&) = delete;

		virtual void Initialize() override;
		virtual RLObservation Reset(std::optional<uint64_t> seed = std::nullopt) override;
		virtual RLStepResult Step(const RLAction& action) override;
		virtual RLSpace GetObservationSpace() const override;
		virtual RLSpace GetActionSpace() const override;
		virtual void Close() override;

		virtual const std::string& GetName() const override { return m_Config.Name; }

		[[nodiscard]] const ArticulatedMotionRLConfig& GetConfig() const { return m_Config; }
		[[nodiscard]] int32 GetNumJoints() const { return m_NumJoints; }
		[[nodiscard]] int64_t GetObservationDim() const { return 10 + static_cast<int64_t>(m_NumJoints) * 4 + 3; }
		[[nodiscard]] f32 GetPhase() const { return m_Phase; }
		[[nodiscard]] f32 GetLastMeanPoseError() const { return m_LastMeanPoseError; }
		[[nodiscard]] f32 GetEpisodeReward() const { return m_EpisodeReward; }
		[[nodiscard]] const std::vector<f32>& GetReferenceAngles() const { return m_RefAngles; }
		[[nodiscard]] const ArticulatedRig& GetRig() const { return m_Rig; }
		[[nodiscard]] Scene* GetScene() const { return m_Scene; }

	private:
		void BuildReferenceAssets();
		void DestroyReferenceAssets();
		void RebuildSceneWorld();
		void SampleReferenceAtPhase(f32 phase, std::vector<f32>& outAngles, std::vector<f32>& outAngVels) const;
		RLObservation BuildObservation(const std::vector<PhysicsJointState3D>& jointStates, bool hasEndContact) const;

	private:
		ArticulatedMotionRLConfig m_Config;
		int32 m_LinkCount = 3;
		int32 m_NumJoints = 2;

		Scene* m_Scene = nullptr;
		PhysicsSystem* m_PhysicsSystem = nullptr;
		Skeleton* m_Skeleton = nullptr;
		Animation* m_ReferenceClip = nullptr;
		ArticulatedRig m_Rig;
		entt::entity m_FloorEntity = entt::null;

		std::vector<f32> m_RefAngles;
		std::vector<f32> m_RefAngVels;
		f32 m_Phase = 0.0f;
		f32 m_ElapsedTime = 0.0f;
		f32 m_EpisodeReward = 0.0f;
		f32 m_LastMeanPoseError = 0.0f;
		int32 m_StepCount = 0;
		std::mt19937_64 m_Rng;
	};
}
