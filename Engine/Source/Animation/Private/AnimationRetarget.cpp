#include "AnimationRetarget.h"
#include <glm/gtx/quaternion.hpp>
#include <algorithm>
#include <cwctype>

BEGIN(Engine)

namespace
{
	wstring RetargetLower(wstring name)
	{
		std::ranges::transform(name, name.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
		return name;
	}

	wstring RetargetNormalize(const wstring& name, const std::vector<wstring>& prefixes)
	{
		wstring lowered = RetargetLower(name);
		for (const auto& prefix : prefixes)
		{
			const wstring p = RetargetLower(prefix);
			if (!p.empty() && lowered.size() > p.size() && lowered.starts_with(p))
				return lowered.substr(p.size());
		}
		return lowered;
	}
}

RetargetResult AnimationRetarget::Build(const Animation& source, const Skeleton& sourceSkeleton, const Skeleton& targetSkeleton, const RetargetOptions& options)
{
	RetargetResult result;
	result.desc.Name = source.GetName();
	result.desc.Duration = source.GetDuration();
	result.desc.TicksPerSecond = source.GetTicksPerSecond();

	std::unordered_map<wstring, const AnimationTrack*> trackByName;
	for (const auto& track : source.GetTracks())
		trackByName[RetargetNormalize(track.TargetBoneName, options.stripPrefixes)] = &track;

	std::unordered_map<wstring, const Bone*> sourceBoneByName;
	for (const auto& bone : sourceSkeleton.GetBones())
		sourceBoneByName[RetargetNormalize(bone.Name, options.stripPrefixes)] = &bone;

	std::unordered_map<wstring, wstring> explicitMap;
	for (const auto& [targetName, sourceName] : options.explicitMap)
		explicitMap[RetargetNormalize(targetName, options.stripPrefixes)] = RetargetNormalize(sourceName, options.stripPrefixes);

	for (const auto& targetBone : targetSkeleton.GetBones())
	{
		wstring key = RetargetNormalize(targetBone.Name, options.stripPrefixes);
		if (const auto mapped = explicitMap.find(key); mapped != explicitMap.end()) key = mapped->second;

		const auto trackIt = trackByName.find(key);
		const auto boneIt = sourceBoneByName.find(key);
		if (trackIt == trackByName.end() || boneIt == sourceBoneByName.end())
		{
			result.unmatchedBones.push_back(targetBone.Name);
			continue;
		}

		const AnimationTrack& in = *trackIt->second;
		const Bone& sourceBone = *boneIt->second;
		const vec3 sourcePos = vec3(sourceBone.LocalTransform[3]);
		const quat sourceInvRot = glm::inverse(glm::toQuat(sourceBone.LocalTransform));
		const vec3 targetPos = vec3(targetBone.LocalTransform[3]);
		const quat targetRot = glm::toQuat(targetBone.LocalTransform);

		AnimationTrack out;
		out.TargetBoneName = targetBone.Name;

		// 회전: 원본 바인드 대비 로컬 변화량을 대상 바인드에 적용한다. shortcut: 두 본의 로컬 축 방향이 같다고 가정, 축이 다른 리그는 체인/축 보정 단계에서 처리.
		for (const auto& k : in.RotationKeyframes)
		{
			QuaternionKeyframe frame = k;
			frame.Value = glm::normalize(targetRot * (sourceInvRot * k.Value));
			out.RotationKeyframes.push_back(frame);
		}

		// 위치: 본 길이 비율로 스케일한 바인드 대비 이동량을 쓴다(체형이 다르면 이동량도 비례해야 미끄러짐/관통이 줄어든다). 원본 바인드 길이가 0이면 비율 1.
		if (options.translation == ERetargetTranslation::ScaleByBoneLength)
		{
			const f32 sourceLength = glm::length(sourcePos);
			const f32 ratio = sourceLength > 1e-5f ? glm::length(targetPos) / sourceLength : 1.0f;
			for (const auto& k : in.PositionKeyframes)
			{
				VectorKeyframe frame = k;
				frame.Value = targetPos + (k.Value - sourcePos) * ratio;
				out.PositionKeyframes.push_back(frame);
			}
		}

		// shortcut: 스케일 키는 옮기지 않고 대상 바인드 스케일을 유지한다. 본 스케일 애니메이션이 필요해지면 바인드 대비 비율로 추가.
		result.desc.Tracks.push_back(std::move(out));
	}
	return result;
}

END
