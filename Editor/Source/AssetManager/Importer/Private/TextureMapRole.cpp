#include "TextureMapRole.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <string>
#include <string_view>
#include <vector>

namespace Editor
{
	namespace
	{
		struct RoleSuffix
		{
			std::string_view Token;
			ETextureMapRole Role;
		};

		// 소문자 토큰 → 역할. Quixel·Substance·Poly Haven 등에서 흔한 이름을 담는다.
		constexpr std::array kRoleSuffixes = {
			RoleSuffix{ "basecolor", ETextureMapRole::BaseColor }, RoleSuffix{ "albedo", ETextureMapRole::BaseColor },
			RoleSuffix{ "diffuse", ETextureMapRole::BaseColor }, RoleSuffix{ "diff", ETextureMapRole::BaseColor },
			RoleSuffix{ "color", ETextureMapRole::BaseColor }, RoleSuffix{ "col", ETextureMapRole::BaseColor },
			RoleSuffix{ "normal", ETextureMapRole::Normal }, RoleSuffix{ "norm", ETextureMapRole::Normal },
			RoleSuffix{ "nor", ETextureMapRole::Normal }, RoleSuffix{ "nrm", ETextureMapRole::Normal },
			RoleSuffix{ "n", ETextureMapRole::Normal },
			RoleSuffix{ "roughness", ETextureMapRole::Roughness }, RoleSuffix{ "rough", ETextureMapRole::Roughness },
			RoleSuffix{ "metallic", ETextureMapRole::Metallic }, RoleSuffix{ "metalness", ETextureMapRole::Metallic },
			RoleSuffix{ "metal", ETextureMapRole::Metallic },
			RoleSuffix{ "ao", ETextureMapRole::AmbientOcclusion }, RoleSuffix{ "ambientocclusion", ETextureMapRole::AmbientOcclusion },
			RoleSuffix{ "occlusion", ETextureMapRole::AmbientOcclusion },
			RoleSuffix{ "cavity", ETextureMapRole::Cavity },
			RoleSuffix{ "displacement", ETextureMapRole::Height }, RoleSuffix{ "disp", ETextureMapRole::Height },
			RoleSuffix{ "height", ETextureMapRole::Height },
			RoleSuffix{ "orm", ETextureMapRole::PackedPbr }, RoleSuffix{ "arm", ETextureMapRole::PackedPbr },
			RoleSuffix{ "pbr", ETextureMapRole::PackedPbr },
			RoleSuffix{ "emissive", ETextureMapRole::Emissive }, RoleSuffix{ "emission", ETextureMapRole::Emissive },
			RoleSuffix{ "gloss", ETextureMapRole::Ignored }, RoleSuffix{ "glossiness", ETextureMapRole::Ignored },
			RoleSuffix{ "specular", ETextureMapRole::Ignored }, RoleSuffix{ "spec", ETextureMapRole::Ignored },
			RoleSuffix{ "bump", ETextureMapRole::Ignored },
		};

		// "4k", "2048" 같은 해상도 토큰과 노멀 규약 토큰은 역할 판정에서 건너뛴다.
		bool IsSkippedToken(std::string_view token)
		{
			if (token == "gl" || token == "dx" || token == "opengl" || token == "directx")
				return true;
			const std::string_view digits = !token.empty() && token.back() == 'k' ? token.substr(0, token.size() - 1) : token;
			return !digits.empty() && std::all_of(digits.begin(), digits.end(), [](char c) { return c >= '0' && c <= '9'; });
		}
	}

	namespace
	{
		// 역할과, 역할 토큰 앞부분(구분자 제외)을 접두어로 돌려준다. 판정하지 못하면 접두어는 이름 전체다.
		ETextureMapRole Classify(const std::filesystem::path& sourcePath, std::string* outPrefix)
		{
			// UTF-8로 다뤄 한글 등 비ASCII 이름도 접두어를 그대로 보존한다(소문자 변환은 ASCII만 바뀜).
			const std::u8string stemU8 = sourcePath.stem().u8string();
			const std::string original(stemU8.begin(), stemU8.end());
			std::string stem = original;
			std::transform(stem.begin(), stem.end(), stem.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			if (outPrefix)
				*outPrefix = original;

			std::vector<std::pair<size_t, std::string_view>> tokens; // (시작 위치, 토큰)
			const std::string_view view(stem);
			size_t start = 0;
			for (size_t i = 0; i <= view.size(); ++i)
			{
				if (i < view.size() && view[i] != '_' && view[i] != '-' && view[i] != ' ' && view[i] != '.')
					continue;
				if (i > start)
					tokens.emplace_back(start, view.substr(start, i - start));
				start = i + 1;
			}

			// 첫 토큰은 에셋 이름이므로 판정하지 않는다("Normal.png"처럼 토큰이 하나뿐이면 그 토큰을 쓴다).
			const size_t first = tokens.size() > 1 ? 1 : 0;
			for (size_t i = tokens.size(); i > first; --i)
			{
				const auto [position, token] = tokens[i - 1];
				if (IsSkippedToken(token))
					continue;
				for (const auto& entry : kRoleSuffixes)
				{
					if (entry.Token != token)
						continue;
					if (outPrefix)
					{
						size_t end = position;
						while (end > 0 && (original[end - 1] == '_' || original[end - 1] == '-' || original[end - 1] == ' ' || original[end - 1] == '.'))
							--end;
						*outPrefix = original.substr(0, end);
					}
					return entry.Role;
				}
				return ETextureMapRole::Unknown;
			}
			return ETextureMapRole::Unknown;
		}

		std::string ToLower(std::string text)
		{
			std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return text;
		}
	}

	ETextureMapRole ClassifyTextureMapRole(const std::filesystem::path& sourcePath)
	{
		return Classify(sourcePath, nullptr);
	}

	uint32_t GetMaterialSlotForRole(ETextureMapRole role)
	{
		switch (role)
		{
		case ETextureMapRole::BaseColor: return 0;
		case ETextureMapRole::Normal: return 1;
		case ETextureMapRole::PackedPbr: return 2;
		case ETextureMapRole::Emissive: return 3;
		case ETextureMapRole::Height: return 4;
		case ETextureMapRole::Roughness: return 7;
		case ETextureMapRole::Metallic: return 8;
		case ETextureMapRole::AmbientOcclusion: return 9;
		case ETextureMapRole::Cavity: return 10;
		default: return InvalidMaterialSlot;
		}
	}

	const char* GetMaterialBindingName(uint32_t slot)
	{
		// 슬롯 0은 엔진 기본 재질의 바인딩 이름("Diffuse")과 맞춰 인스턴스가 이름으로도 덮게 한다.
		constexpr const char* names[] = { "Diffuse", "Normal", "PBR", "Emissive", "Height", "SandColor", "SandNormal",
			"Roughness", "Metallic", "AO", "Cavity" };
		return slot < std::size(names) ? names[slot] : "";
	}

	bool TextureMapGroup::HasSlot(uint32_t slot) const
	{
		return std::any_of(Slots.begin(), Slots.end(), [slot](const auto& entry) { return entry.first == slot; });
	}

	bool IsTextureMapFile(const std::filesystem::path& path)
	{
		const std::u8string raw = path.extension().u8string();
		const std::string extension = ToLower(std::string(raw.begin(), raw.end()));
		return extension == ".png" || extension == ".jpg" || extension == ".jpeg" || extension == ".tga" || extension == ".bmp" ||
			extension == ".bamtex";
	}

	TextureMapGrouping GroupTextureMaps(std::vector<std::filesystem::path> sources)
	{
		std::sort(sources.begin(), sources.end());
		sources.erase(std::unique(sources.begin(), sources.end()), sources.end());
		const auto isBamtex = [](const std::filesystem::path& path) { return ToLower(path.extension().string()) == ".bamtex"; };
		std::vector<std::filesystem::path> imageStems; // 원본 이미지의 폴더/이름(확장자 제외)
		for (const auto& path : sources)
			if (!isBamtex(path))
				imageStems.push_back(std::filesystem::path(path).replace_extension());
		std::erase_if(sources, [&](const std::filesystem::path& path)
		{
			return isBamtex(path) &&
				std::find(imageStems.begin(), imageStems.end(), std::filesystem::path(path).replace_extension()) != imageStems.end();
		});

		TextureMapGrouping result;
		std::vector<std::string> keys; // Groups와 같은 순서의 비교 키(폴더 + 소문자 접두어)
		for (const auto& source : sources)
		{
			std::string prefix;
			const ETextureMapRole role = Classify(source, &prefix);
			if (role == ETextureMapRole::Unknown)
			{
				result.Unrecognized.push_back(source);
				continue;
			}

			const std::u8string directory = source.parent_path().generic_u8string();
			const std::string key = std::string(directory.begin(), directory.end()) + '|' + ToLower(prefix);
			auto found = std::find(keys.begin(), keys.end(), key);
			if (found == keys.end())
			{
				keys.push_back(key);
				result.Groups.push_back({ source.parent_path(), prefix });
				found = keys.end() - 1;
			}
			TextureMapGroup& group = result.Groups[static_cast<size_t>(found - keys.begin())];

			const uint32_t slot = GetMaterialSlotForRole(role);
			if (slot == InvalidMaterialSlot)
				group.Skipped.push_back(source);
			else if (group.HasSlot(slot))
				group.Conflicts.push_back(source);
			else
				group.Slots.emplace_back(slot, source);
		}

		// 슬롯이 하나도 없는 묶음(예: Gloss만 있음)은 인스턴스를 만들 수 없으므로 인식 실패로 돌린다.
		for (size_t i = result.Groups.size(); i-- > 0;)
		{
			auto& group = result.Groups[i];
			std::sort(group.Slots.begin(), group.Slots.end());
			if (!group.Slots.empty())
				continue;
			result.Unrecognized.insert(result.Unrecognized.end(), group.Skipped.begin(), group.Skipped.end());
			result.Groups.erase(result.Groups.begin() + static_cast<std::ptrdiff_t>(i));
		}
		return result;
	}

	bool IsLinearDataRole(ETextureMapRole role)
	{
		switch (role)
		{
		case ETextureMapRole::Roughness:
		case ETextureMapRole::Metallic:
		case ETextureMapRole::AmbientOcclusion:
		case ETextureMapRole::Cavity:
		case ETextureMapRole::Height:
		case ETextureMapRole::PackedPbr:
		case ETextureMapRole::Ignored:
			return true;
		default:
			return false;
		}
	}
}
