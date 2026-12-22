#include "AvatarTrackingTypes.h"

#include "AnimationEvaluator.h"
#include "HumanoidBoneMap.h"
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
		std::string MirrorSideName(std::string_view raw)
		{
			if (raw.starts_with("Left")) return "Right" + std::string(raw.substr(4u));
			if (raw.starts_with("Right")) return "Left" + std::string(raw.substr(5u));
			if (raw.starts_with("left")) return "right" + std::string(raw.substr(4u));
			if (raw.starts_with("right")) return "left" + std::string(raw.substr(5u));
			if (raw.ends_with("Left")) return std::string(raw.substr(0u, raw.size() - 4u)) + "Right";
			if (raw.ends_with("Right")) return std::string(raw.substr(0u, raw.size() - 5u)) + "Left";
			if (raw.ends_with("_L")) return std::string(raw.substr(0u, raw.size() - 2u)) + "_R";
			if (raw.ends_with("_R")) return std::string(raw.substr(0u, raw.size() - 2u)) + "_L";
			return std::string(raw);
		}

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

		quat ExtractOrthonormalRotation(const mat4& m)
		{
			vec3 c0(m[0]), c1(m[1]), c2(m[2]);
			const f32 s0 = glm::length(c0), s1 = glm::length(c1), s2 = glm::length(c2);
			if (!std::isfinite(s0 + s1 + s2) || s0 <= 1.0e-5f || s1 <= 1.0e-5f || s2 <= 1.0e-5f)
				return quat(1.0f, 0.0f, 0.0f, 0.0f);
			c0 /= s0;
			c1 /= s1;
			c2 /= s2;
			if (glm::dot(glm::cross(c0, c1), c2) < 0.0f)
				c2 = -c2;
			return glm::normalize(glm::quat_cast(mat3(c0, c1, c2)));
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
			const std::string sideKey = m_Config.mirrorLeftRight ? MirrorSideName(rawName) : rawName;
			const std::string resolved = ResolveBlendshapeName(sideKey);
			m_TargetBlendshapes[resolved] = std::clamp(rawVal, -2.0f, 2.0f);
		}

		for (const auto& [rawBone, rawPose] : frame.bonePoses)
		{
			if (rawBone.empty())
				continue;
			const std::string sideBone = m_Config.mirrorLeftRight ? MirrorSideName(rawBone) : rawBone;
			const std::string resolved = ResolveBoneName(sideBone);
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

		const f32 rawAlpha = std::clamp(m_Config.smoothingAlpha, 0.01f, 1.0f);
		const f32 baseAlpha = m_TrackingActive
			? ((rawAlpha >= 0.999f || dt <= 0.0f)
				? rawAlpha
				: std::clamp(1.0f - std::pow(1.0f - rawAlpha, dt * 60.0f), 0.005f, 1.0f))
			: std::clamp(1.0f - std::exp(-std::max(m_Config.neutralReturnSpeed, 0.1f) * dt), 0.0f, 1.0f);

		for (const auto& [name, targetVal] : m_TargetBlendshapes)
		{
			f32& cur = m_SmoothedBlendshapes[name];
			f32 blendAlpha = baseAlpha;
			if (m_TrackingActive && rawAlpha < 0.999f && dt > 0.0f)
			{
				// 큰 표정 변화(눈 깜빡임·입 개폐)에서는 속도 비례 반응성을 열어 지연을 줄인다.
				const f32 delta = std::abs(targetVal - cur);
				blendAlpha = std::clamp(baseAlpha + delta * std::min(dt * 18.0f, 0.45f), baseAlpha, 1.0f);
			}
			cur = cur + (targetVal - cur) * blendAlpha;
			if (!m_TrackingActive && std::abs(cur) < 1.0e-4f)
				cur = 0.0f;
		}

		for (const auto& [bone, targetPose] : m_TargetBones)
		{
			auto& cur = m_SmoothedBones[bone];
			if (targetPose.hasPosition)
			{
				cur.position = cur.hasPosition ? glm::mix(cur.position, targetPose.position, baseAlpha) : targetPose.position;
				cur.hasPosition = true;
			}
			if (targetPose.hasRotation)
			{
				if (cur.hasRotation)
				{
					f32 rotAlpha = baseAlpha;
					if (m_TrackingActive && rawAlpha < 0.999f && dt > 0.0f)
					{
						// 정지 상태 미세 떨림은 baseAlpha로 강하게 억제하고, 큰 각도 회전(> ~10도)은 빠르게 따라간다.
						const f32 cosHalf = std::clamp(std::abs(glm::dot(cur.rotation, targetPose.rotation)), 0.0f, 1.0f);
						const f32 angleRad = 2.0f * std::acos(cosHalf);
						const f32 boost = std::clamp((angleRad - 0.06f) * 1.35f, 0.0f, 1.0f);
						rotAlpha = std::clamp(baseAlpha + (1.0f - baseAlpha) * boost * std::min(dt * 24.0f, 0.65f), baseAlpha, 1.0f);
					}
					cur.rotation = glm::normalize(glm::slerp(cur.rotation, targetPose.rotation, rotAlpha));
				}
				else
				{
					cur.rotation = targetPose.rotation;
				}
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
		if (inOutLocalPose.size() != bones.size() || m_SmoothedBones.empty())
			return;

		// 바인드 월드 회전 추출 및 스켈레톤 전방(+Z vs VRM 1.0 -Z) 자동 판별
		std::vector<mat4> bindWorlds(bones.size(), mat4(1.0f));
		std::vector<quat> bindWorldRots(bones.size(), quat(1.0f, 0.0f, 0.0f, 0.0f));
		for (std::size_t i = 0; i < bones.size(); ++i)
		{
			const int32 p = bones[i].ParentIndex;
			bindWorlds[i] = (p >= 0 && static_cast<std::size_t>(p) < i)
				? (bindWorlds[static_cast<std::size_t>(p)] * bones[i].LocalTransform)
				: bones[i].LocalTransform;
			bindWorldRots[i] = ExtractOrthonormalRotation(bindWorlds[i]);
		}

		bool flipFacingZ = false;
		if (const auto itL = m_Config.boneAliases.find("LeftUpperArm"), itR = m_Config.boneAliases.find("RightUpperArm");
			itL != m_Config.boneAliases.end() && itR != m_Config.boneAliases.end())
		{
			const uint32 lIdx = skeleton.GetBoneIndex(Unicode::Utf8ToWide(itL->second));
			const uint32 rIdx = skeleton.GetBoneIndex(Unicode::Utf8ToWide(itR->second));
			if (lIdx < bindWorlds.size() && rIdx < bindWorlds.size())
				flipFacingZ = (bindWorlds[lIdx][3].x > bindWorlds[rIdx][3].x + 0.02f);
		}

		for (const auto& [boneName, pose] : m_SmoothedBones)
		{
			if (!pose.hasRotation) continue;
			const std::wstring wName = Unicode::Utf8ToWide(boneName);
			const uint32 idx = skeleton.GetBoneIndex(wName);
			if (idx < inOutLocalPose.size())
			{
				quat charRot = pose.rotation;
				if (flipFacingZ)
					charRot = quat(charRot.w, -charRot.x, charRot.y, -charRot.z);
				const quat& bw = bindWorldRots[idx];
				const quat localDelta = glm::normalize(glm::inverse(bw) * charRot * bw);
				inOutLocalPose[idx].Rotation = glm::normalize(inOutLocalPose[idx].Rotation * localDelta);
			}
		}
	}
}
