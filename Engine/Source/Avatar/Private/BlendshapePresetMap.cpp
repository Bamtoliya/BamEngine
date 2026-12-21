#include "BlendshapePresetMap.h"

#include <algorithm>
#include <cctype>
#include <initializer_list>
#include <string_view>

namespace Engine::Avatar
{
	namespace
	{
		std::string NormalizeMorphKey(std::string_view raw)
		{
			std::string out;
			out.reserve(raw.size());
			for (char ch : raw)
			{
				const unsigned char u = static_cast<unsigned char>(ch);
				if (std::isalnum(u))
					out.push_back(static_cast<char>(std::tolower(u)));
			}
			return out;
		}
	}

	std::unordered_map<std::string, std::string> BlendshapePresetMap::BuildAutoAliases(std::span<const std::string> meshMorphNames)
	{
		std::unordered_map<std::string, std::string> normToActual;
		normToActual.reserve(meshMorphNames.size());
		for (const auto& name : meshMorphNames)
		{
			if (name.empty()) continue;
			const std::string norm = NormalizeMorphKey(name);
			if (!norm.empty() && !normToActual.contains(norm))
				normToActual[norm] = name;
		}

		std::unordered_map<std::string, std::string> aliases;
		if (normToActual.empty()) return aliases;

		auto findFirstMatch = [&](std::initializer_list<std::string_view> candidates) -> const std::string*
		{
			for (std::string_view c : candidates)
			{
				const std::string norm = NormalizeMorphKey(c);
				if (const auto it = normToActual.find(norm); it != normToActual.end())
					return &it->second;
			}
			return nullptr;
		};

		auto bindIfFound = [&](std::initializer_list<const char*> externalKeys, std::initializer_list<std::string_view> targetCandidates)
		{
			const std::string* target = findFirstMatch(targetCandidates);
			if (!target) return;
			for (const char* extKey : externalKeys)
			{
				if (!aliases.contains(extKey))
					aliases[extKey] = *target;
			}
		};

		// 눈 깜빡임 (좌/우 개별 우선, 없으면 공용 Close 폴백)
		bindIfFound({ "eyeBlinkLeft", "Blink_L", "blinkLeft" },
			{ "eyeBlinkLeft", "Fcl_EYE_Close_L", "blinkLeft", "Blink_L", "Fcl_EYE_Close", "blink" });
		bindIfFound({ "eyeBlinkRight", "Blink_R", "blinkRight" },
			{ "eyeBlinkRight", "Fcl_EYE_Close_R", "blinkRight", "Blink_R", "Fcl_EYE_Close", "blink" });
		bindIfFound({ "Blink", "blink" },
			{ "Fcl_EYE_Close", "blink", "Blink", "eyeBlinkLeft" });

		// 눈 크게 뜨기 / 놀람
		bindIfFound({ "eyeWideLeft", "eyeWideRight" },
			{ "eyeWideLeft", "Fcl_EYE_Surprised", "surprised" });

		// 입 5모음 (ARKit + VMC + VRM 1.0 + LipSync)
		bindIfFound({ "jawOpen", "aa", "A" },
			{ "jawOpen", "Fcl_MTH_A", "aa", "A", "vrc.v_aa" });
		bindIfFound({ "ih", "I" },
			{ "ih", "Fcl_MTH_I", "I", "vrc.v_ih" });
		bindIfFound({ "mouthPucker", "ou", "U" },
			{ "mouthPucker", "Fcl_MTH_U", "ou", "U", "vrc.v_ou" });
		bindIfFound({ "ee", "E" },
			{ "ee", "Fcl_MTH_E", "E", "vrc.v_e" });
		bindIfFound({ "mouthFunnel", "oh", "O" },
			{ "mouthFunnel", "Fcl_MTH_O", "oh", "O", "vrc.v_oh" });

		// 미소 / 기쁨
		bindIfFound({ "mouthSmileLeft", "mouthSmileRight", "Joy", "Fun", "happy" },
			{ "mouthSmileLeft", "Fcl_MTH_Fun", "Fcl_ALL_Joy", "Fcl_MTH_Joy", "happy", "Joy", "Fun" });
		bindIfFound({ "cheekSquintLeft" },
			{ "cheekSquintLeft", "Fcl_EYE_Joy_L", "Fcl_EYE_Joy", "happy" });
		bindIfFound({ "cheekSquintRight" },
			{ "cheekSquintRight", "Fcl_EYE_Joy_R", "Fcl_EYE_Joy", "happy" });

		// 눈썹 / 감정 (놀람·분노·슬픔)
		bindIfFound({ "browInnerUp", "browOuterUpLeft", "browOuterUpRight", "Surprised", "surprised" },
			{ "browInnerUp", "Fcl_BRW_Surprised", "Fcl_ALL_Surprised", "surprised", "Surprised" });
		bindIfFound({ "browDownLeft", "browDownRight", "Angry", "angry" },
			{ "browDownLeft", "Fcl_BRW_Angry", "Fcl_ALL_Angry", "angry", "Angry" });
		bindIfFound({ "mouthFrownLeft", "mouthFrownRight", "Sorrow", "sad" },
			{ "mouthFrownLeft", "Fcl_BRW_Sorrow", "Fcl_ALL_Sorrow", "Fcl_MTH_Sorrow", "sad", "Sorrow" });

		return aliases;
	}
}
