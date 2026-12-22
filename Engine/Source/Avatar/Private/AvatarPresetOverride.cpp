#include "AvatarPresetOverride.h"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>

namespace Engine::Avatar
{
	namespace
	{
		f32 StepWeight(f32 current, f32 target, f32 fadeInSec, f32 fadeOutSec, f32 dt)
		{
			const f32 safeDt = (std::isfinite(dt) && dt > 0.0f) ? dt : 0.0f;
			if (target > current)
			{
				const f32 dur = std::max(fadeInSec, 1.0e-4f);
				return std::min(target, current + safeDt / dur);
			}
			if (target < current)
			{
				const f32 dur = std::max(fadeOutSec, 1.0e-4f);
				return std::max(target, current - safeDt / dur);
			}
			return current;
		}
	}

	void AvatarPresetOverrideLayer::RegisterExpressionPreset(AvatarExpressionPreset preset)
	{
		if (preset.name.empty())
			return;
		m_ExpressionPresets[preset.name] = std::move(preset);
	}

	void AvatarPresetOverrideLayer::RegisterPosePreset(AvatarPosePreset preset)
	{
		if (preset.name.empty())
			return;
		m_PosePresets[preset.name] = std::move(preset);
	}

	void AvatarPresetOverrideLayer::RegisterDefaultVrmExpressions()
	{
		{
			AvatarExpressionPreset joy{};
			joy.name = "Joy";
			joy.blendMode = ELipSyncBlendMode::Override;
			joy.blendshapes = { { "mouthSmileLeft", 1.0f }, { "mouthSmileRight", 1.0f }, { "cheekSquintLeft", 0.6f }, { "cheekSquintRight", 0.6f } };
			RegisterExpressionPreset(std::move(joy));
		}
		{
			AvatarExpressionPreset angry{};
			angry.name = "Angry";
			angry.blendMode = ELipSyncBlendMode::Override;
			angry.blendshapes = { { "browDownLeft", 1.0f }, { "browDownRight", 1.0f }, { "mouthFrownLeft", 0.7f }, { "mouthFrownRight", 0.7f } };
			RegisterExpressionPreset(std::move(angry));
		}
		{
			AvatarExpressionPreset sorrow{};
			sorrow.name = "Sorrow";
			sorrow.blendMode = ELipSyncBlendMode::Override;
			sorrow.blendshapes = { { "browInnerUp", 0.9f }, { "mouthFrownLeft", 0.9f }, { "mouthFrownRight", 0.9f } };
			RegisterExpressionPreset(std::move(sorrow));
		}
		{
			AvatarExpressionPreset fun{};
			fun.name = "Fun";
			fun.blendMode = ELipSyncBlendMode::Override;
			fun.blendshapes = { { "mouthSmileLeft", 0.8f }, { "mouthSmileRight", 0.8f }, { "jawOpen", 0.35f } };
			RegisterExpressionPreset(std::move(fun));
		}
		{
			AvatarExpressionPreset surprised{};
			surprised.name = "Surprised";
			surprised.blendMode = ELipSyncBlendMode::Override;
			surprised.blendshapes = { { "eyeWideLeft", 1.0f }, { "eyeWideRight", 1.0f }, { "browInnerUp", 0.8f }, { "jawOpen", 0.5f } };
			RegisterExpressionPreset(std::move(surprised));
		}
	}

	void AvatarPresetOverrideLayer::ClearPresets()
	{
		m_ExpressionPresets.clear();
		m_PosePresets.clear();
		ClearExpression();
		ClearPose();
	}

	bool AvatarPresetOverrideLayer::ActivateExpression(std::string_view name)
	{
		const std::string key(name);
		if (!m_ExpressionPresets.contains(key))
			return false;
		m_TargetExpression = key;
		if (m_ActiveExpression.empty() || m_ActiveExpression != key)
		{
			m_ActiveExpression = key;
		}
		return true;
	}

	void AvatarPresetOverrideLayer::ClearExpression()
	{
		m_TargetExpression.clear();
	}

	bool AvatarPresetOverrideLayer::ActivatePose(std::string_view name)
	{
		const std::string key(name);
		if (!m_PosePresets.contains(key))
			return false;
		m_TargetPose = key;
		if (m_ActivePose.empty() || m_ActivePose != key)
		{
			m_ActivePose = key;
		}
		return true;
	}

	void AvatarPresetOverrideLayer::ClearPose()
	{
		m_TargetPose.clear();
	}

	void AvatarPresetOverrideLayer::Update(f32 dt)
	{
		if (!m_ActiveExpression.empty())
		{
			if (const auto it = m_ExpressionPresets.find(m_ActiveExpression); it != m_ExpressionPresets.end())
			{
				const f32 target = (m_TargetExpression == m_ActiveExpression) ? 1.0f : 0.0f;
				m_ExpressionWeight = StepWeight(m_ExpressionWeight, target, it->second.fadeInSeconds, it->second.fadeOutSeconds, dt);
				if (target == 0.0f && m_ExpressionWeight <= 1.0e-4f)
				{
					m_ExpressionWeight = 0.0f;
					m_ActiveExpression.clear();
				}
			}
			else
			{
				m_ExpressionWeight = 0.0f;
				m_ActiveExpression.clear();
			}
		}

		if (!m_ActivePose.empty())
		{
			if (const auto it = m_PosePresets.find(m_ActivePose); it != m_PosePresets.end())
			{
				const f32 target = (m_TargetPose == m_ActivePose) ? 1.0f : 0.0f;
				m_PoseWeight = StepWeight(m_PoseWeight, target, it->second.fadeInSeconds, it->second.fadeOutSeconds, dt);
				if (target == 0.0f && m_PoseWeight <= 1.0e-4f)
				{
					m_PoseWeight = 0.0f;
					m_ActivePose.clear();
				}
			}
			else
			{
				m_PoseWeight = 0.0f;
				m_ActivePose.clear();
			}
		}
	}

	void AvatarPresetOverrideLayer::ApplyToBlendshapes(std::unordered_map<std::string, f32>& inOutBlendshapes) const
	{
		if (m_ActiveExpression.empty() || m_ExpressionWeight <= 1.0e-4f)
			return;
		const auto it = m_ExpressionPresets.find(m_ActiveExpression);
		if (it == m_ExpressionPresets.end())
			return;

		const AvatarExpressionPreset& preset = it->second;
		const f32 w = std::clamp(m_ExpressionWeight, 0.0f, 1.0f);
		for (const auto& [name, targetVal] : preset.blendshapes)
		{
			const f32 clampedTarget = std::clamp(targetVal, 0.0f, 1.0f);
			const f32 existing = inOutBlendshapes.contains(name) ? inOutBlendshapes[name] : 0.0f;
			switch (preset.blendMode)
			{
			case ELipSyncBlendMode::Additive:
				inOutBlendshapes[name] = std::clamp(existing + clampedTarget * w, 0.0f, 1.0f);
				break;
			case ELipSyncBlendMode::Max:
				inOutBlendshapes[name] = std::clamp(std::max(existing, clampedTarget * w), 0.0f, 1.0f);
				break;
			case ELipSyncBlendMode::Override:
			default:
				inOutBlendshapes[name] = std::clamp(existing * (1.0f - w) + clampedTarget * w, 0.0f, 1.0f);
				break;
			}
		}
	}

	void AvatarPresetOverrideLayer::ApplyToLocalPose(const Skeleton& skeleton, std::vector<BoneLocalPose>& inOutLocalPose) const
	{
		if (m_ActivePose.empty() || m_PoseWeight <= 1.0e-4f)
			return;
		const auto it = m_PosePresets.find(m_ActivePose);
		if (it == m_PosePresets.end())
			return;

		const f32 w = std::clamp(m_PoseWeight, 0.0f, 1.0f);
		for (const auto& [boneName, targetRot] : it->second.boneRotations)
		{
			const int32 idx = skeleton.FindBoneIndex(boneName);
			if (idx < 0 || static_cast<std::size_t>(idx) >= inOutLocalPose.size())
				continue;
			const auto i = static_cast<std::size_t>(idx);
			inOutLocalPose[i].rotation = glm::normalize(glm::slerp(
				glm::normalize(inOutLocalPose[i].rotation),
				glm::normalize(targetRot),
				w));
		}
	}
}
