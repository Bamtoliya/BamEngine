#pragma once

#include "AnimationEvaluator.h"
#include "Engine_API.h"
#include "LipSyncAnalyzer.h"
#include "Skeleton.h"
#include "Types.h"

#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Engine::Avatar
{
	struct ENGINE_API AvatarExpressionPreset
	{
		std::string name;
		ELipSyncBlendMode blendMode = ELipSyncBlendMode::Override;
		f32 fadeInSeconds = 0.12f;
		f32 fadeOutSeconds = 0.18f;
		std::unordered_map<std::string, f32> blendshapes;
	};

	struct ENGINE_API AvatarPosePreset
	{
		std::string name;
		f32 fadeInSeconds = 0.15f;
		f32 fadeOutSeconds = 0.20f;
		std::unordered_map<std::string, quat> boneRotations;
	};

	// 실시간 추적(VMC/iFacialMocap/MediaPipe) 위에 단축키 표정·포즈 프리셋을 부드럽게 페이드 합성하는 레이어.
	class ENGINE_API AvatarPresetOverrideLayer
	{
	public:
		AvatarPresetOverrideLayer() = default;

		void RegisterExpressionPreset(AvatarExpressionPreset preset);
		void RegisterPosePreset(AvatarPosePreset preset);
		void RegisterDefaultVrmExpressions();
		void ClearPresets();

		bool ActivateExpression(std::string_view name);
		void ClearExpression();

		bool ActivatePose(std::string_view name);
		void ClearPose();

		void Update(f32 dt);

		void ApplyToBlendshapes(std::unordered_map<std::string, f32>& inOutBlendshapes) const;
		void ApplyToLocalPose(const Skeleton& skeleton, std::vector<BoneLocalPose>& inOutLocalPose) const;

		[[nodiscard]] const std::string& GetActiveExpressionName() const { return m_ActiveExpression; }
		[[nodiscard]] f32 GetExpressionWeight() const { return m_ExpressionWeight; }
		[[nodiscard]] const std::string& GetActivePoseName() const { return m_ActivePose; }
		[[nodiscard]] f32 GetPoseWeight() const { return m_PoseWeight; }

	private:
		std::unordered_map<std::string, AvatarExpressionPreset> m_ExpressionPresets;
		std::unordered_map<std::string, AvatarPosePreset> m_PosePresets;

		std::string m_ActiveExpression;
		std::string m_TargetExpression;
		f32 m_ExpressionWeight = 0.0f;

		std::string m_ActivePose;
		std::string m_TargetPose;
		f32 m_PoseWeight = 0.0f;
	};
}
