#include "MaterialInterface.h"
#include "ShaderReflection.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <regex>
#include <string>
#include <unordered_map>
#include <vector>

// C++ EMaterialFeatureFlags와 shading_flags.hlsli의 같은 비트가 일치하는지 검사한다.
int main()
{
	using namespace Engine;

	std::ifstream file(BAM_SHADING_FLAGS_PATH);
	if (!file)
	{
		std::cout << "[FAIL] cannot open " << BAM_SHADING_FLAGS_PATH << std::endl;
		return 1;
	}

	std::unordered_map<std::string, uint32> hlsl;
	std::vector<uint32> hlslBC5Bits; // IsBC5MaterialTexture의 슬롯별 비트 표
	const std::regex pattern(R"(static const uint (FLAG_\w+)\s*=\s*1u\s*<<\s*(\d+)u)");
	const std::regex bc5Table(R"(static const uint bits\[8\]\s*=\s*\{([^}]*)\})");
	const std::regex shadingModel(R"(static const uint (SHADING_MODEL_\w+)\s*=\s*(\d+)u)");
	for (std::string line; std::getline(file, line);)
	{
		std::smatch match;
		if (std::regex_search(line, match, pattern))
			hlsl[match[1].str()] = 1u << std::stoul(match[2].str());
		else if (std::regex_search(line, match, shadingModel))
			hlsl[match[1].str()] = std::stoul(match[2].str());
		else if (std::regex_search(line, match, bc5Table))
		{
			const std::string list = match[1].str();
			const std::regex number(R"((\d+)u)");
			for (auto it = std::sregex_iterator(list.begin(), list.end(), number); it != std::sregex_iterator(); ++it)
				hlslBC5Bits.push_back(std::stoul((*it)[1].str()));
		}
	}

	using F = EMaterialFeatureFlags;
	const std::pair<const char*, F> expected[] = {
		{ "FLAG_HAS_DIFFUSE_MAP", F::HasDiffuse }, { "FLAG_HAS_NORMAL_MAP", F::HasNormal },
		{ "FLAG_HAS_PBR_MAP", F::HasPBR }, { "FLAG_HAS_EMISSIVE_MAP", F::HasEmissive },
		{ "FLAG_HAS_ROUGHNESS_MAP", F::HasRoughnessMap }, { "FLAG_HAS_METALLIC_MAP", F::HasMetallicMap },
		{ "FLAG_HAS_AO_MAP", F::HasAOMap }, { "FLAG_HAS_CAVITY_MAP", F::HasCavityMap },
		{ "FLAG_NORMAL_MAP_BC5", F::NormalMapBC5 }, { "FLAG_HAS_PARALLAX_HEIGHT", F::HasParallaxHeight },
		{ "FLAG_HAS_SAND_COLOR", F::HasSandColor }, { "FLAG_HAS_SAND_NORMAL", F::HasSandNormal },
		{ "FLAG_SAND_NORMAL_BC5", F::SandNormalBC5 }, { "FLAG_TEXTURE4_BC5", F::Texture4BC5 },
		{ "FLAG_TEXTURE5_BC5", F::Texture5BC5 }, { "FLAG_TEXTURE7_BC5", F::Texture7BC5 },
	};
	int failures = 0;
	for (const auto& [name, flag] : expected)
	{
		const auto it = hlsl.find(name);
		const bool ok = it != hlsl.end() && it->second == static_cast<uint32>(flag);
		std::cout << (ok ? "[PASS] " : "[FAIL] ") << name << std::endl;
		if (!ok) ++failures;
	}

	// 슬롯 표: 존재 비트는 열거형 순서와, BC5 비트는 HLSL IsBC5MaterialTexture 표와 같아야 한다.
	const F slotFlags[] = { F::HasDiffuse, F::HasNormal, F::HasPBR, F::HasEmissive, F::HasParallaxHeight, F::HasSandColor,
		F::HasSandNormal, F::HasRoughnessMap, F::HasMetallicMap, F::HasAOMap, F::HasCavityMap };
	for (uint32 slot = 0; slot < 11u; ++slot)
	{
		const bool ok = MaterialTextureFlag(slot) == static_cast<uint32>(slotFlags[slot]);
		if (!ok) { std::cout << "[FAIL] MaterialTextureFlag(" << slot << ")" << std::endl; ++failures; }
	}
	const bool tableSized = hlslBC5Bits.size() == 8u;
	std::cout << (tableSized ? "[PASS] " : "[FAIL] ") << "IsBC5MaterialTexture table" << std::endl;
	if (!tableSized) ++failures;
	for (uint32 slot = 0; tableSized && slot < 8u; ++slot)
	{
		const bool ok = MaterialTextureBC5Flag(slot) == (1u << hlslBC5Bits[slot]);
		if (!ok) { std::cout << "[FAIL] MaterialTextureBC5Flag(" << slot << ")" << std::endl; ++failures; }
	}
	// 셰이딩 모델 번호: C++ EShadingModel과 HLSL SHADING_MODEL_*이 같아야 한다(G-Buffer Normal.a 하위 4비트).
	const std::pair<const char*, EShadingModel> models[] = {
		{ "SHADING_MODEL_DEFAULT_LIT", EShadingModel::DefaultLit }, { "SHADING_MODEL_UNLIT", EShadingModel::Unlit },
		{ "SHADING_MODEL_TOON", EShadingModel::Toon }, { "SHADING_MODEL_SUBSURFACE", EShadingModel::Subsurface },
		{ "SHADING_MODEL_CLEAR_COAT", EShadingModel::ClearCoat }, { "SHADING_MODEL_CLOTH", EShadingModel::Cloth },
		{ "SHADING_MODEL_ANISOTROPIC", EShadingModel::Anisotropic }, { "SHADING_MODEL_PROJECT_FIRST", EShadingModel::Project8 },
	};
	for (const auto& [name, model] : models)
	{
		const auto it = hlsl.find(name);
		const bool ok = it != hlsl.end() && it->second == static_cast<uint32>(model);
		std::cout << (ok ? "[PASS] " : "[FAIL] ") << name << std::endl;
		if (!ok) ++failures;
	}

	if (MaterialTextureFlag(11) != 0u || MaterialTextureBC5Flag(8) != 0u)
	{
		std::cout << "[FAIL] out-of-range slot must give 0" << std::endl;
		++failures;
	}

	// 내장 파라미터 스키마: 셰이딩 모델·블렌드 모드별 필수 키·기본값·범위 및 별칭 조회 일치 검사
	const auto hasSpec = [](const std::vector<BuiltInMaterialParameterSpec>& specs, const char* key)
	{
		for (const auto& s : specs)
			if (std::string(s.name) == key) return true;
		return false;
	};
	const auto sssSpecs = GetBuiltInMaterialParameterSpecs(
		EMaterialDomain::Surface, ERenderPassType::Geometry, EShadingModel::Subsurface, EBlendMode::Masked);
	const bool sssOk = hasSpec(sssSpecs, "BaseColor") && hasSpec(sssSpecs, "Roughness") &&
		hasSpec(sssSpecs, "SubsurfaceColor") && hasSpec(sssSpecs, "SubsurfaceStrength") &&
		hasSpec(sssSpecs, "AlphaCutoff") && !hasSpec(sssSpecs, "ClearCoat");
	std::cout << (sssOk ? "[PASS] " : "[FAIL] ") << "BuiltInMaterialParameterSpecs(Subsurface+Masked)" << std::endl;
	if (!sssOk) ++failures;

	const auto unlitSpecs = GetBuiltInMaterialParameterSpecs(
		EMaterialDomain::Surface, ERenderPassType::Geometry, EShadingModel::Unlit, EBlendMode::Opaque);
	const bool unlitOk = hasSpec(unlitSpecs, "BaseColor") && hasSpec(unlitSpecs, "EmissiveColor") &&
		!hasSpec(unlitSpecs, "Roughness") && !hasSpec(unlitSpecs, "AlphaCutoff");
	std::cout << (unlitOk ? "[PASS] " : "[FAIL] ") << "BuiltInMaterialParameterSpecs(Unlit+Opaque)" << std::endl;
	if (!unlitOk) ++failures;

	const auto* sssColorSpec = FindBuiltInMaterialParameterSpec("subsurfacecolor");
	const auto* sssStrengthSpec = FindBuiltInMaterialParameterSpec("SubsurfaceStrength");
	const auto* anisoSpec = FindBuiltInMaterialParameterSpec("Anisotropy");
	const auto* aliasColorSpec = FindBuiltInMaterialParameterSpec("Color");
	const bool metaOk = sssColorSpec && sssColorSpec->isColor && sssColorSpec->defaultValue.x == 1.0f &&
		sssStrengthSpec && sssStrengthSpec->maxValue == 4.0f &&
		anisoSpec && anisoSpec->minValue == -1.0f && anisoSpec->maxValue == 1.0f &&
		aliasColorSpec && std::string(aliasColorSpec->name) == "BaseColor";
	std::cout << (metaOk ? "[PASS] " : "[FAIL] ") << "FindBuiltInMaterialParameterSpec metadata & aliases" << std::endl;
	if (!metaOk) ++failures;

	// 3단계 SPIR-V 리플렉션 검증: 커스텀 cbuffer(b0, space3) 오프셋 64+ 멤버 및 텍스처 슬롯(t*, space1) 자동 추출
	const auto spirvPath = std::filesystem::path(BAM_SHADING_FLAGS_PATH).parent_path().parent_path() / "bin" / "spirv" / "coastalDioramaBlendPS.spv";
	if (std::filesystem::exists(spirvPath))
	{
		const ShaderReflectionInfo refl = ReflectShaderFile(spirvPath.wstring());
		bool hasSandBlend = false;
		bool hasHeightMapSlot4 = false;
		bool hasSandColorSlot5 = false;
		for (const auto& res : refl.Resources)
		{
			if (res.Kind == EShaderResourceKind::UniformBuffer && res.Set == 3u && res.Binding == 0u)
			{
				for (const auto& m : res.Members)
				{
					if (m.Name == "SandBlend" && m.Offset >= sizeof(MaterialConstants) &&
						m.BaseType == EShaderMemberBaseType::Float && m.VectorSize == 1u)
						hasSandBlend = true;
				}
			}
			else if ((res.Kind == EShaderResourceKind::SeparateImage || res.Kind == EShaderResourceKind::SampledImage) && res.Set == 1u)
			{
				if (res.Binding == 4u && res.Name == "heightMap") hasHeightMapSlot4 = true;
				if (res.Binding == 5u && res.Name == "sandColorMap") hasSandColorSlot5 = true;
			}
		}
		const bool reflOk = hasSandBlend && hasHeightMapSlot4 && hasSandColorSlot5;
		std::cout << (reflOk ? "[PASS] " : "[FAIL] ") << "ReflectShaderFile(coastalDioramaBlendPS.spv)" << std::endl;
		if (!reflOk) ++failures;
	}

	return failures == 0 ? 0 : 1;
}
