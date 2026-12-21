#include "HumanoidBoneMap.h"
#include "Unicode.h"

#include <algorithm>
#include <cctype>

namespace Engine::Avatar
{
	namespace
	{
		std::string NormalizeBoneToken(std::string_view raw)
		{
			// 접두사("mixamorig:", "Bip01 ", "ValveBiped.", "J_Bip_C_" 등) 제거 후 영숫자 소문자만 유지
			if (const std::size_t colon = raw.rfind(':'); colon != std::string_view::npos)
				raw = raw.substr(colon + 1u);
			if (const std::size_t dot = raw.rfind('.'); dot != std::string_view::npos)
				raw = raw.substr(dot + 1u);

			std::string out;
			out.reserve(raw.size());
			for (char ch : raw)
			{
				const unsigned char u = static_cast<unsigned char>(ch);
				if (std::isalnum(u))
					out.push_back(static_cast<char>(std::tolower(u)));
			}

			// 흔한 벤더 접두사 제거
			static constexpr std::string_view kPrefixes[] = { "jbipc", "jbipl", "jbipr", "bip01", "bip001", "ccbase" };
			for (std::string_view prefix : kPrefixes)
			{
				if (out.size() > prefix.size() && out.starts_with(prefix))
				{
					// jbipl / jbipr는 좌우 정보를 보존하기 위해 prefix를 l/r로 치환
					if (prefix == "jbipl") out = "left" + out.substr(prefix.size());
					else if (prefix == "jbipr") out = "right" + out.substr(prefix.size());
					else out = out.substr(prefix.size());
					break;
				}
			}
			return out;
		}

		bool MatchToken(std::string_view norm, std::initializer_list<std::string_view> candidates)
		{
			for (std::string_view c : candidates)
				if (norm == c) return true;
			return false;
		}

		bool TryClassifyHumanoidRole(std::string_view norm, EHumanoidBone& outRole)
		{
			if (MatchToken(norm, { "hips", "pelvis", "rootbone", "hip" })) { outRole = EHumanoidBone::Hips; return true; }
			if (MatchToken(norm, { "spine", "spine01", "spine1" })) { outRole = EHumanoidBone::Spine; return true; }
			if (MatchToken(norm, { "chest", "spine02", "spine2" })) { outRole = EHumanoidBone::Chest; return true; }
			if (MatchToken(norm, { "upperchest", "spine03", "spine3" })) { outRole = EHumanoidBone::UpperChest; return true; }
			if (MatchToken(norm, { "neck", "neck01", "neck1" })) { outRole = EHumanoidBone::Neck; return true; }
			if (MatchToken(norm, { "head" })) { outRole = EHumanoidBone::Head; return true; }
			if (MatchToken(norm, { "lefteye", "eyel", "leye" })) { outRole = EHumanoidBone::LeftEye; return true; }
			if (MatchToken(norm, { "righteye", "eyer", "reye" })) { outRole = EHumanoidBone::RightEye; return true; }
			if (MatchToken(norm, { "jaw" })) { outRole = EHumanoidBone::Jaw; return true; }

			if (MatchToken(norm, { "leftshoulder", "shoulderl", "claviclel", "lclavicle" })) { outRole = EHumanoidBone::LeftShoulder; return true; }
			if (MatchToken(norm, { "leftupperarm", "leftarm", "upperarml", "luarm", "lupperarm" })) { outRole = EHumanoidBone::LeftUpperArm; return true; }
			if (MatchToken(norm, { "leftlowerarm", "leftforearm", "lowerarml", "forearml", "llowerarm" })) { outRole = EHumanoidBone::LeftLowerArm; return true; }
			if (MatchToken(norm, { "lefthand", "handl", "lhand" })) { outRole = EHumanoidBone::LeftHand; return true; }

			if (MatchToken(norm, { "rightshoulder", "shoulderr", "clavicler", "rclavicle" })) { outRole = EHumanoidBone::RightShoulder; return true; }
			if (MatchToken(norm, { "rightupperarm", "rightarm", "upperarmr", "ruarm", "rupperarm" })) { outRole = EHumanoidBone::RightUpperArm; return true; }
			if (MatchToken(norm, { "rightlowerarm", "rightforearm", "lowerarmr", "forearmr", "rlowerarm" })) { outRole = EHumanoidBone::RightLowerArm; return true; }
			if (MatchToken(norm, { "righthand", "handr", "rhand" })) { outRole = EHumanoidBone::RightHand; return true; }

			if (MatchToken(norm, { "leftupperleg", "leftupleg", "thighl", "lthigh", "lupperleg" })) { outRole = EHumanoidBone::LeftUpperLeg; return true; }
			if (MatchToken(norm, { "leftlowerleg", "leftleg", "calfl", "lcalf", "llowerleg" })) { outRole = EHumanoidBone::LeftLowerLeg; return true; }
			if (MatchToken(norm, { "leftfoot", "footl", "lfoot" })) { outRole = EHumanoidBone::LeftFoot; return true; }

			if (MatchToken(norm, { "rightupperleg", "rightupleg", "thighr", "rthigh", "rupperleg" })) { outRole = EHumanoidBone::RightUpperLeg; return true; }
			if (MatchToken(norm, { "rightlowerleg", "rightleg", "calfr", "rcalf", "rlowerleg" })) { outRole = EHumanoidBone::RightLowerLeg; return true; }
			if (MatchToken(norm, { "rightfoot", "footr", "rfoot" })) { outRole = EHumanoidBone::RightFoot; return true; }

			return false;
		}
	}

	HumanoidBoneMap::HumanoidBoneMap()
	{
		Clear();
	}

	void HumanoidBoneMap::Clear()
	{
		m_BoneIndices.fill(kInvalidBoneIndex);
	}

	void HumanoidBoneMap::SetBone(EHumanoidBone role, uint32 boneIndex)
	{
		const std::size_t idx = static_cast<std::size_t>(role);
		if (idx < m_BoneIndices.size())
			m_BoneIndices[idx] = boneIndex;
	}

	uint32 HumanoidBoneMap::GetBoneIndex(EHumanoidBone role) const
	{
		const std::size_t idx = static_cast<std::size_t>(role);
		return idx < m_BoneIndices.size() ? m_BoneIndices[idx] : kInvalidBoneIndex;
	}

	bool HumanoidBoneMap::HasRequiredCoreBones() const
	{
		return HasBone(EHumanoidBone::Hips) && HasBone(EHumanoidBone::Spine) && HasBone(EHumanoidBone::Head);
	}

	uint32 HumanoidBoneMap::GetMappedCount() const
	{
		uint32 count = 0u;
		for (uint32 idx : m_BoneIndices)
			if (idx != kInvalidBoneIndex) ++count;
		return count;
	}

	uint32 HumanoidBoneMap::AutoMapFromSkeleton(const Skeleton& skeleton)
	{
		Clear();
		const auto& bones = skeleton.GetBones();
		for (uint32 i = 0u; i < static_cast<uint32>(bones.size()); ++i)
		{
			const std::string utf8 = Unicode::WideToUtf8(bones[i].Name);
			const std::string norm = NormalizeBoneToken(utf8);
			EHumanoidBone role = EHumanoidBone::Hips;
			if (TryClassifyHumanoidRole(norm, role) && !HasBone(role))
			{
				SetBone(role, i);
			}
		}
		return GetMappedCount();
	}

	std::unordered_map<std::string, std::string> HumanoidBoneMap::BuildTrackingBoneAliases(const Skeleton& skeleton) const
	{
		std::unordered_map<std::string, std::string> aliases;
		const auto& bones = skeleton.GetBones();
		for (std::size_t r = 0u; r < m_BoneIndices.size(); ++r)
		{
			const uint32 boneIdx = m_BoneIndices[r];
			if (boneIdx >= bones.size()) continue;
			const std::string_view stdName = GetStandardBoneName(static_cast<EHumanoidBone>(r));
			if (stdName.empty()) continue;
			aliases[std::string(stdName)] = Unicode::WideToUtf8(bones[boneIdx].Name);
		}
		return aliases;
	}

	std::string_view HumanoidBoneMap::GetStandardBoneName(EHumanoidBone role)
	{
		switch (role)
		{
		case EHumanoidBone::Hips: return "Hips";
		case EHumanoidBone::Spine: return "Spine";
		case EHumanoidBone::Chest: return "Chest";
		case EHumanoidBone::UpperChest: return "UpperChest";
		case EHumanoidBone::Neck: return "Neck";
		case EHumanoidBone::Head: return "Head";
		case EHumanoidBone::LeftEye: return "LeftEye";
		case EHumanoidBone::RightEye: return "RightEye";
		case EHumanoidBone::Jaw: return "Jaw";
		case EHumanoidBone::LeftShoulder: return "LeftShoulder";
		case EHumanoidBone::LeftUpperArm: return "LeftUpperArm";
		case EHumanoidBone::LeftLowerArm: return "LeftLowerArm";
		case EHumanoidBone::LeftHand: return "LeftHand";
		case EHumanoidBone::RightShoulder: return "RightShoulder";
		case EHumanoidBone::RightUpperArm: return "RightUpperArm";
		case EHumanoidBone::RightLowerArm: return "RightLowerArm";
		case EHumanoidBone::RightHand: return "RightHand";
		case EHumanoidBone::LeftUpperLeg: return "LeftUpperLeg";
		case EHumanoidBone::LeftLowerLeg: return "LeftLowerLeg";
		case EHumanoidBone::LeftFoot: return "LeftFoot";
		case EHumanoidBone::RightUpperLeg: return "RightUpperLeg";
		case EHumanoidBone::RightLowerLeg: return "RightLowerLeg";
		case EHumanoidBone::RightFoot: return "RightFoot";
		default: return {};
		}
	}
}
