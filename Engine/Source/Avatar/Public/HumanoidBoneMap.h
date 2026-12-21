#pragma once

#include "Engine_API.h"
#include "Skeleton.h"
#include "Types.h"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>

namespace Engine::Avatar
{
	// VRM 1.0 / Unity Humanoid 표준 본 역할 목록.
	enum class EHumanoidBone : uint8
	{
		Hips = 0,
		Spine,
		Chest,
		UpperChest,
		Neck,
		Head,
		LeftEye,
		RightEye,
		Jaw,
		LeftShoulder,
		LeftUpperArm,
		LeftLowerArm,
		LeftHand,
		RightShoulder,
		RightUpperArm,
		RightLowerArm,
		RightHand,
		LeftUpperLeg,
		LeftLowerLeg,
		LeftFoot,
		RightUpperLeg,
		RightLowerLeg,
		RightFoot,
		Count
	};

	// 임의 스켈레톤(Mixamo / VRM / Unity / UE 명명)과 휴머노이드 표준 본 역할 간의 매핑.
	class ENGINE_API HumanoidBoneMap
	{
	public:
		static constexpr uint32 kInvalidBoneIndex = UINT32_MAX;

		HumanoidBoneMap();

		void Clear();
		void SetBone(EHumanoidBone role, uint32 boneIndex);
		[[nodiscard]] uint32 GetBoneIndex(EHumanoidBone role) const;
		[[nodiscard]] bool HasBone(EHumanoidBone role) const { return GetBoneIndex(role) != kInvalidBoneIndex; }

		// 최소 아바타 구동 요건(Hips, Spine, Head) 충족 여부
		[[nodiscard]] bool HasRequiredCoreBones() const;
		[[nodiscard]] uint32 GetMappedCount() const;

		// 스켈레톤 본 이름에서 접두사(mixamorig: 등) 및 대소문자/구분자를 정규화해 자동 매핑한다.
		uint32 AutoMapFromSkeleton(const Skeleton& skeleton);

		// VMC/표준 휴머노이드 이름("Head", "Neck", ...) -> 대상 스켈레톤 실제 본 이름 별칭 표 생성.
		[[nodiscard]] std::unordered_map<std::string, std::string> BuildTrackingBoneAliases(const Skeleton& skeleton) const;

		[[nodiscard]] static std::string_view GetStandardBoneName(EHumanoidBone role);

	private:
		std::array<uint32, static_cast<std::size_t>(EHumanoidBone::Count)> m_BoneIndices;
	};
}
