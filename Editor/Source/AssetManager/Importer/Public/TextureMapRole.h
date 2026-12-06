#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace Editor
{
	// 파일 이름 접미사로 판정한 텍스처 맵의 역할. 임포트 포맷 선택과 분리 맵 머티리얼 생성이 함께 쓴다.
	enum class ETextureMapRole : uint8_t
	{
		Unknown,
		BaseColor,
		Normal,
		Roughness,
		Metallic,
		AmbientOcclusion,
		Cavity,
		Height,
		PackedPbr,  // ORM 등 여러 데이터 채널을 묶은 맵
		Emissive,
		Ignored,    // Gloss·Specular·Bump: 메탈릭·러프니스 재질에서는 쓰지 않는 단일 채널 데이터
	};

	// 확장자를 뺀 이름을 '_', '-', ' ', '.'로 나눠 끝 토큰부터 판정한다. 해상도(4k)·노멀 규약(gl, dx) 토큰은 건너뛴다.
	// 토큰 단위 비교라 "_Nature"는 노멀로 판정하지 않는다.
	ETextureMapRole ClassifyTextureMapRole(const std::filesystem::path& sourcePath);

	// 감마 보정 없이 값 그대로 읽어야 하는 데이터 맵인지 여부
	bool IsLinearDataRole(ETextureMapRole role);

	// 역할이 들어갈 표준 Lit 재질 슬롯(gbufferPS t0~t10)과 바인딩 이름. 슬롯이 없는 역할은 InvalidMaterialSlot.
	constexpr uint32_t InvalidMaterialSlot = 0xFFFFFFFFu;
	uint32_t GetMaterialSlotForRole(ETextureMapRole role);
	const char* GetMaterialBindingName(uint32_t slot);

	// 같은 폴더·같은 접두어(역할 접미사 앞부분)의 맵 묶음 하나 = 머티리얼 인스턴스 하나
	struct TextureMapGroup
	{
		std::filesystem::path Directory;
		std::string Prefix;                                            // UTF-8, 원래 대소문자. 비어 있으면 폴더 이름을 쓴다
		std::vector<std::pair<uint32_t, std::filesystem::path>> Slots; // 슬롯 오름차순
		std::vector<std::filesystem::path> Skipped;                    // Gloss·Specular·Bump 등 슬롯 없는 역할
		std::vector<std::filesystem::path> Conflicts;                  // 이미 찬 슬롯에 또 온 파일(먼저 온 파일이 이긴다)
		bool HasSlot(uint32_t slot) const;
	};

	struct TextureMapGrouping
	{
		std::vector<TextureMapGroup> Groups;               // 슬롯이 하나 이상인 묶음만
		std::vector<std::filesystem::path> Unrecognized;   // 역할을 판정하지 못했거나 슬롯이 없는 묶음의 파일
	};

	// 머티리얼 자동 생성이 받는 파일: 임포트할 원본 이미지(png·jpg·jpeg·tga·bmp) 또는 이미 임포트된 .bamtex
	bool IsTextureMapFile(const std::filesystem::path& path);

	// 경로 순으로 정렬해 묶으므로 같은 입력은 항상 같은 결과를 낸다.
	// 같은 폴더에 같은 이름의 원본 이미지와 .bamtex가 함께 있으면 원본을 남긴다(임포트 단계가 기존 .bamtex를 재사용한다).
	TextureMapGrouping GroupTextureMaps(std::vector<std::filesystem::path> sources);
}
