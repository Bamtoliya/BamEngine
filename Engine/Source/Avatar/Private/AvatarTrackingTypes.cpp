#include "AvatarTrackingTypes.h"

#include "AnimationEvaluator.h"
#include "SkinnedMeshRendererComponent.h"
#include "Skeleton.h"
#include "Unicode.h"

#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <cmath>

namespace Engine
{
	namespace
	{
		quat ConvertRotationToEngine(const quat& qIn, ETrackingCoordinateSystem coordSystem, bool mirrorX)
		{
			const f32 len2 = qIn.x * qIn.x + qIn.y * qIn.y + qIn.z * qIn.z + qIn.w * qIn.w;
			if (!std::isfinite(len2) || len2 <= 1.0e-8f)
				return quat(1.0f, 0.0f, 0.0f, 0.0f);
			quat q = glm::normalize(qIn);
			if (coordSystem == ETrackingCoordinateSystem::RightHandedYUp)
			{
				// RH Y-Up (+Z forward) -> LH Y-Up (+Z forward): Z축 반전 보정
				q = quat(q.w, -q.x, -q.y, q.z);
			}
			if (mirrorX)
			{
				q = quat(q.w, q.x, -q.y, -q.z);
			}
			return glm::normalize(q);
		}

		vec3 ConvertPositionToEngine(const vec3& pIn, ETrackingCoordinateSystem coordSystem, bool mirrorX)
		{
			if (!std::isfinite(pIn.x) || !std::isfinite(pIn.y) || !std::isfinite(pIn.z))
				return vec3(0.0f);
			vec3 p = pIn;
			if (coordSystem == ETrackingCoordinateSystem::RightHandedYUp)
				p.z = -p.z;
			if (mirrorX)
				p.x = -p.x;
			return p;
		}
	}

	AvatarTrackingApplier::AvatarTrackingApplier(AvatarTrackingMappingConfig config)
		: m_Config(std::move(config))
	{
	}

	std::string AvatarTrackingApplier::ResolveBlendshapeName(std::string_view rawName) const
	{
		if (const auto it = m_Config.blendshapeAliases.find(std::string(rawName)); it != m_Config.blendshapeAliases.end())
			return it->second;
		return std::string(rawName);
	}

	std::string AvatarTrackingApplier::ResolveBoneName(std::string_view rawName) const
	{
		if (const auto it = m_Config.boneAliases.find(std::string(rawName)); it != m_Config.boneAliases.end())
			return it->second;
		return std::string(rawName);
	}

	bool AvatarTrackingApplier::IngestFrame(const AvatarTrackingFrame& frame, f64 nowSeconds)
	{
		if (!frame.valid || !std::isfinite(frame.confidence) || frame.confidence <= 0.0f)
			return false;

		// 역순/오래된 타임스탬프 샘플 폐기 (단, timestampMicros == 0인 비타임스탬프 소스는 허용)
		if (m_HasReceivedAnyFrame && frame.timestampMicros > 0u && frame.timestampMicros < m_LastTimestampMicros)
			return false;

		if (frame.timestampMicros > 0u)
			m_LastTimestampMicros = frame.timestampMicros;
		m_HasReceivedAnyFrame = true;
		m_LastReceiveSeconds = nowSeconds;
		m_TrackingActive = true;

		for (const auto& [rawName, rawVal] : frame.blendshapes)
		{
			if (rawName.empty() || !std::isfinite(rawVal))
				continue;
			const std::string resolved = ResolveBlendshapeName(rawName);
			m_TargetBlendshapes[resolved] = std::clamp(rawVal, -2.0f, 2.0f);
		}

		for (const auto& [rawBone, rawPose] : frame.bonePoses)
		{
			if (rawBone.empty())
				continue;
			const std::string resolved = ResolveBoneName(rawBone);
			TrackedBonePose converted{};
			converted.hasPosition = rawPose.hasPosition;
			converted.hasRotation = rawPose.hasRotation;
			if (rawPose.hasPosition)
				converted.position = ConvertPositionToEngine(rawPose.position, frame.coordSystem, m_Config.mirrorLeftRight);
			if (rawPose.hasRotation)
				converted.rotation = ConvertRotationToEngine(rawPose.rotation, frame.coordSystem, m_Config.mirrorLeftRight);
			m_TargetBones[resolved] = converted;
		}

		return true;
	}

	void AvatarTrackingApplier::Update(f32 dt, f64 nowSeconds)
	{
		if (!std::isfinite(dt) || dt < 0.0f) dt = 0.0f;

		if (m_TrackingActive && m_Config.timeoutSeconds > 0.0f && (nowSeconds - m_LastReceiveSeconds) > m_Config.timeoutSeconds)
		{
			m_TrackingActive = false;
			for (auto& [name, val] : m_TargetBlendshapes)
				val = 0.0f;
			for (auto& [bone, pose] : m_TargetBones)
			{
				pose.position = vec3(0.0f);
				pose.rotation = quat(1.0f, 0.0f, 0.0f, 0.0f);
			}
		}

		const f32 alpha = m_TrackingActive
			? std::clamp(m_Config.smoothingAlpha, 0.01f, 1.0f)
			: std::clamp(1.0f - std::exp(-std::max(m_Config.neutralReturnSpeed, 0.1f) * dt), 0.0f, 1.0f);

		for (const auto& [name, targetVal] : m_TargetBlendshapes)
		{
			f32& cur = m_SmoothedBlendshapes[name];
			cur = cur + (targetVal - cur) * alpha;
			if (!m_TrackingActive && std::abs(cur) < 1.0e-4f)
				cur = 0.0f;
		}

		for (const auto& [bone, targetPose] : m_TargetBones)
		{
			auto& cur = m_SmoothedBones[bone];
			if (targetPose.hasPosition)
			{
				cur.position = cur.hasPosition ? glm::mix(cur.position, targetPose.position, alpha) : targetPose.position;
				cur.hasPosition = true;
			}
			if (targetPose.hasRotation)
			{
				cur.rotation = cur.hasRotation
					? glm::normalize(glm::slerp(cur.rotation, targetPose.rotation, alpha))
					: targetPose.rotation;
				cur.hasRotation = true;
			}
		}
	}

	void AvatarTrackingApplier::ResetToNeutral()
	{
		m_TrackingActive = false;
		m_HasReceivedAnyFrame = false;
		m_LastTimestampMicros = 0u;
		m_LastReceiveSeconds = 0.0;
		m_TargetBlendshapes.clear();
		m_SmoothedBlendshapes.clear();
		m_TargetBones.clear();
		m_SmoothedBones.clear();
	}

	void AvatarTrackingApplier::ApplyToSkinnedMesh(SkinnedMeshRendererComponent& skinnedMesh) const
	{
		for (const auto& [name, weight] : m_SmoothedBlendshapes)
		{
			skinnedMesh.SetMorphWeight(name, weight);
		}
	}

	void AvatarTrackingApplier::ApplyToLocalPose(const Skeleton& skeleton, std::vector<BoneLocalPose>& inOutLocalPose) const
	{
		const auto& bones = skeleton.GetBones();
		if (inOutLocalPose.size() != bones.size())
			return;

		for (const auto& [boneName, pose] : m_SmoothedBones)
		{
			if (!pose.hasRotation) continue;
			const std::wstring wName = Unicode::Utf8ToWide(boneName);
			const uint32 idx = skeleton.GetBoneIndex(wName);
			if (idx < inOutLocalPose.size())
			{
				inOutLocalPose[idx].Rotation = glm::normalize(inOutLocalPose[idx].Rotation * pose.rotation);
			}
		}
	}
}
