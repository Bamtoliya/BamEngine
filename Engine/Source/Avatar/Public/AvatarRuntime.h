#pragma once

#include "AnimationEvaluator.h"
#include "AvatarPoseSolver.h"
#include "AvatarPresetOverride.h"
#include "AvatarTrackingTypes.h"
#include "Engine_API.h"
#include "HumanoidBoneMap.h"
#include "LipSyncAnalyzer.h"
#include "Skeleton.h"
#include "SpringBone.h"
#include "Types.h"
#include "VmcTrackingReceiver.h"

#include <span>
#include <string_view>
#include <vector>

namespace Engine
{
	struct SkinnedMeshRendererComponent;
}

namespace Engine::Avatar
{
	struct ENGINE_API AvatarRuntimeConfig
	{
		bool enableVmcReceiver = false;
		VmcReceiverConfig vmcConfig{};
		AvatarTrackingMappingConfig trackingMapping{};
		LipSyncConfig lipSyncConfig{};
		ELipSyncBlendMode lipSyncBlendMode = ELipSyncBlendMode::Max;
		bool autoMapHumanoidBones = true;
		bool enableBodyCollisionAvoidance = true;
	};

	// 3D 아바타 통합 런타임: VMC 수신(B2) + 휴머노이드 매핑 + 립싱크 + SpringBone(B3) + MorphTarget(B1)을
	// 단일 프레임 경계 업데이트로 조합한다. 다중 인스턴스 간 상태를 공유하지 않는다.
	class ENGINE_API AvatarRuntime
	{
	public:
		AvatarRuntime() = default;
		~AvatarRuntime() { Shutdown(); }

		AvatarRuntime(const AvatarRuntime&) = delete;
		AvatarRuntime& operator=(const AvatarRuntime&) = delete;

		bool Initialize(
			const Skeleton& skeleton,
			const AvatarRuntimeConfig& config,
			const std::vector<SpringBoneJointDesc>& springJoints = {},
			const std::vector<SpringBoneCollider>& springColliders = {},
			const mat4& initialWorld = mat4(1.0f),
			const std::vector<BoneLocalPose>& initialPose = {});

		void Shutdown();

		bool IngestTrackingFrame(const AvatarTrackingFrame& frame, f64 nowSeconds);
		LipSyncResult ProcessAudioPcm(std::span<const f32> interleavedSamples, uint32 sampleRate, uint32 channels, f32 dt);

		// 평가 순서(16절 A/C/D): VMC 폴링 -> 추적 스무딩/중립복귀 -> 본 포즈 적용 -> SpringBone -> 표정+립싱크 합성 -> SkinnedMesh
		void UpdateAndApply(
			f32 dt,
			f64 nowSeconds,
			const Skeleton& skeleton,
			const mat4& worldMatrix,
			std::vector<BoneLocalPose>& inOutLocalPose,
			SkinnedMeshRendererComponent* outSkinnedMesh);

		[[nodiscard]] const HumanoidBoneMap& GetHumanoidBoneMap() const { return m_HumanoidMap; }
		[[nodiscard]] const VmcTrackingReceiver& GetVmcReceiver() const { return m_VmcReceiver; }
		[[nodiscard]] const AvatarTrackingApplier& GetTrackingApplier() const { return m_TrackingApplier; }
		[[nodiscard]] const LipSyncAnalyzer& GetLipSyncAnalyzer() const { return m_LipSync; }
		[[nodiscard]] const SpringBoneSolver& GetSpringBoneSolver() const { return m_SpringBone; }
		[[nodiscard]] const AvatarPoseSolver& GetPoseSolver() const { return m_PoseSolver; }
		void UpdateTrackingSettings(f32 smoothingAlpha, f32 timeoutSeconds, f32 neutralReturnSpeed, bool mirrorLeftRight);
		void UpdateLipSyncSettings(const LipSyncConfig& config, ELipSyncBlendMode blendMode);
		void SetSpringBoneScales(f32 stiffnessScale, f32 dragScale, f32 gravityScale);
		void SetBodyCollisionAvoidanceEnabled(bool enabled);
		void SetActiveExpressionPreset(std::string_view name);
		void SetActivePosePreset(std::string_view name);
		void ResetSpringBones(const Skeleton& skeleton, const mat4& worldMatrix, const std::vector<BoneLocalPose>& pose);
		[[nodiscard]] const AvatarPresetOverrideLayer& GetPresetOverrideLayer() const { return m_PresetOverride; }
		[[nodiscard]] std::unordered_map<std::string, f32> BuildMergedBlendshapes() const;

	private:
		AvatarRuntimeConfig m_Config{};
		HumanoidBoneMap m_HumanoidMap;
		VmcTrackingReceiver m_VmcReceiver;
		AvatarTrackingApplier m_TrackingApplier;
		LipSyncAnalyzer m_LipSync;
		SpringBoneSolver m_SpringBone;
		AvatarPoseSolver m_PoseSolver;
		AvatarPresetOverrideLayer m_PresetOverride;
		std::string m_RequestedExpressionPreset;
		std::string m_RequestedPosePreset;
		std::vector<SpringBoneCollider> m_BodyColliders;
		ArmIKChainDesc m_LeftArmChain{};
		ArmIKChainDesc m_RightArmChain{};
		bool m_Initialized = false;
	};
}
