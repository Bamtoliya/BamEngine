#include "TextureMapRole.h"

#include <iostream>
#include <string_view>

namespace
{
	int g_Failures = 0;

	void Expect(const char* fileName, Editor::ETextureMapRole expected)
	{
		const auto actual = Editor::ClassifyTextureMapRole(fileName);
		const bool ok = actual == expected;
		std::cout << (ok ? "[PASS] " : "[FAIL] ") << fileName << " -> " << static_cast<int>(actual) << std::endl;
		if (!ok) ++g_Failures;
	}
}

// 접미사 → 텍스처 역할 판정 검사: 순수 문자열 처리만 한다.
int main()
{
	using Role = Editor::ETextureMapRole;
	// Quixel 9종
	Expect("Rock_4K_Albedo.png", Role::BaseColor);
	Expect("Rock_4K_Normal.png", Role::Normal);
	Expect("Rock_4K_Roughness.jpg", Role::Roughness);
	Expect("Rock_4K_AO.png", Role::AmbientOcclusion);
	Expect("Rock_4K_Cavity.png", Role::Cavity);
	Expect("Rock_4K_Displacement.exr", Role::Height);
	Expect("Rock_4K_Gloss.png", Role::Ignored);
	Expect("Rock_4K_Specular.png", Role::Ignored);
	Expect("Rock_4K_Bump.png", Role::Ignored);
	// 다른 명명 규칙: 해상도·노멀 규약 토큰 건너뛰기, 대소문자 무시
	Expect("brick_wall_diff_4k.png", Role::BaseColor);
	Expect("brick_wall_nor_gl_4k.png", Role::Normal);
	Expect("brick_wall_rough_2k.png", Role::Roughness);
	Expect("brick-wall-METALNESS.png", Role::Metallic);
	Expect("brick_wall_disp_4k.png", Role::Height);
	Expect("Crate_ORM.png", Role::PackedPbr);
	Expect("Lamp_Emissive.png", Role::Emissive);
	Expect("Rock_N.png", Role::Normal);
	// 오판정 방지: 토큰 단위 비교, 첫 토큰은 에셋 이름
	Expect("Rock_Nature.png", Role::Unknown);
	Expect("Nature_Albedo.png", Role::BaseColor);
	Expect("Normal.png", Role::Normal);
	Expect("Rock_Albedo_01.png", Role::BaseColor);
	Expect("Color_01.png", Role::Unknown);
	Expect("Landscape.png", Role::Unknown);
	Expect("Grass_Translucency.png", Role::Unknown);

	if (!Editor::IsLinearDataRole(Role::Roughness) || !Editor::IsLinearDataRole(Role::PackedPbr) ||
		Editor::IsLinearDataRole(Role::BaseColor) || Editor::IsLinearDataRole(Role::Normal))
	{
		std::cout << "[FAIL] IsLinearDataRole" << std::endl;
		++g_Failures;
	}
	// 묶기: 폴더·접두어(대소문자 무시)별, 무시·충돌·인식 실패 분리
	const auto grouping = Editor::GroupTextureMaps({
		"Q/Rock_4K_Albedo.png", "Q/Rock_4K_Normal.png", "Q/rock_4k_Roughness.png", "Q/Rock_4K_Displacement.png",
		"Q/Rock_4K_Gloss.png", "Q/Rock_4K_Specular.png", "Q/Rock_4K_AO.png", "Q/Rock_4K_Occlusion.png",
		"P/brick_wall_diff_4k.png", "P/brick_wall_nor_gl_4k.png", "P/brick_wall_rough_4k.png",
		"Q/Moss_Gloss.png", "Q/Landscape.png", "Q/Rock_4K_Albedo.png" });
	const auto findGroup = [&](const char* prefix) -> const Editor::TextureMapGroup*
	{
		for (const auto& group : grouping.Groups)
			if (group.Prefix == prefix) return &group;
		return nullptr;
	};
	const auto* rock = findGroup("Rock_4K");
	const auto* brick = findGroup("brick_wall");
	const bool groupsOk = grouping.Groups.size() == 2 && rock && brick &&
		rock->Slots.size() == 5 && rock->HasSlot(0) && rock->HasSlot(1) && rock->HasSlot(4) && rock->HasSlot(7) && rock->HasSlot(9) &&
		rock->Skipped.size() == 2 && rock->Conflicts.size() == 1 &&
		brick->Slots.size() == 3 && brick->HasSlot(0) && brick->HasSlot(1) && brick->HasSlot(7) &&
		grouping.Unrecognized.size() == 2; // Landscape(인식 실패), Moss_Gloss(슬롯 없는 묶음)
	std::cout << (groupsOk ? "[PASS] " : "[FAIL] ") << "GroupTextureMaps" << std::endl;
	if (!groupsOk) ++g_Failures;
	if (Editor::GetMaterialSlotForRole(Role::Cavity) != 10 || Editor::GetMaterialSlotForRole(Role::Ignored) != Editor::InvalidMaterialSlot ||
		std::string_view(Editor::GetMaterialBindingName(0)) != "Diffuse")
	{
		std::cout << "[FAIL] slot table" << std::endl;
		++g_Failures;
	}
	// .bamtex만 있는 폴더(원본 삭제 후)도 묶고, 같은 이름의 원본 이미지가 있으면 원본을 남긴다. .dds는 받지 않는다.
	const auto bamtexGrouping = Editor::GroupTextureMaps({
		"A/Asphalt_2K_BaseColor.bamtex", "A/Asphalt_2K_Normal.bamtex", "A/Asphalt_2K_Roughness.png", "A/Asphalt_2K_Roughness.bamtex" });
	const auto& asphalt = bamtexGrouping.Groups;
	const bool bamtexOk = asphalt.size() == 1 && asphalt[0].Slots.size() == 3 && asphalt[0].Conflicts.empty() &&
		asphalt[0].Slots[2].second.extension() == ".png" && asphalt[0].Slots[0].second.extension() == ".bamtex" &&
		Editor::IsTextureMapFile("A/X_Normal.BAMTEX") && Editor::IsTextureMapFile("A/X_Normal.Png") && !Editor::IsTextureMapFile("A/X_Normal.dds");
	std::cout << (bamtexOk ? "[PASS] " : "[FAIL] ") << "bamtex input" << std::endl;
	if (!bamtexOk) ++g_Failures;
	return g_Failures == 0 ? 0 : 1;
}
