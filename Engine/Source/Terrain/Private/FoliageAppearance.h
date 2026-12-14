#pragma once

#include "TerrainComponent.h"

#include <algorithm>
#include <cmath>

BEGIN(Engine)

// Borrow only for the current submission. Keep the layer's placement rules and serialized handles untouched.
struct FoliageAppearance
{
	const decltype(FoliageTypeSettings::ModelHandle)& ModelHandle;
	const decltype(FoliageTypeSettings::ModelVariants)& ModelVariants;
	const decltype(FoliageTypeSettings::MeshHandle)& MeshHandle;
	const decltype(FoliageTypeSettings::CardPreset)& CardPreset;
	const decltype(FoliageTypeSettings::EnableTreeWind)& EnableTreeWind;
	const decltype(FoliageTypeSettings::Lod1MeshHandle)& Lod1MeshHandle;
	const decltype(FoliageTypeSettings::Lod1Distance)& Lod1Distance;
	const decltype(FoliageTypeSettings::BillboardMaterialHandle)& BillboardMaterialHandle;
	const decltype(FoliageTypeSettings::BillboardDistance)& BillboardDistance;
	const decltype(FoliageTypeSettings::LodCrossFadeDistance)& LodCrossFadeDistance;
	const decltype(FoliageTypeSettings::UseSphericalCanopyNormals)& UseSphericalCanopyNormals;
	const decltype(FoliageTypeSettings::UseGrassShading)& UseGrassShading;
	const decltype(FoliageTypeSettings::ClumpDryness)& ClumpDryness;
	const decltype(FoliageTypeSettings::ClumpBrightnessVariation)& ClumpBrightnessVariation;
	const decltype(FoliageTypeSettings::StartDistance)& StartDistance;
	const decltype(FoliageTypeSettings::MaterialHandle)& MaterialHandle;
	const decltype(FoliageTypeSettings::CullDistance)& CullDistance;
	const decltype(FoliageTypeSettings::FadeDistance)& FadeDistance;
	const decltype(FoliageTypeSettings::DensityFalloffDistance)& DensityFalloffDistance;
	const decltype(FoliageTypeSettings::CastShadows)& CastShadows;
	const decltype(FoliageTypeSettings::ShadowDistance)& ShadowDistance;

	template<typename T>
	explicit FoliageAppearance(const T& settings)
		: ModelHandle(settings.ModelHandle),
		  ModelVariants(settings.ModelVariants),
		  MeshHandle(settings.MeshHandle),
		  CardPreset(settings.CardPreset),
		  EnableTreeWind(settings.EnableTreeWind),
		  Lod1MeshHandle(settings.Lod1MeshHandle),
		  Lod1Distance(settings.Lod1Distance),
		  BillboardMaterialHandle(settings.BillboardMaterialHandle),
		  BillboardDistance(settings.BillboardDistance),
		  LodCrossFadeDistance(settings.LodCrossFadeDistance),
		  UseSphericalCanopyNormals(settings.UseSphericalCanopyNormals),
		  UseGrassShading(settings.UseGrassShading),
		  ClumpDryness(settings.ClumpDryness),
		  ClumpBrightnessVariation(settings.ClumpBrightnessVariation),
		  StartDistance(settings.StartDistance),
		  MaterialHandle(settings.MaterialHandle),
		  CullDistance(settings.CullDistance),
		  FadeDistance(settings.FadeDistance),
		  DensityFalloffDistance(settings.DensityFalloffDistance),
		  CastShadows(settings.CastShadows),
		  ShadowDistance(settings.ShadowDistance)
	{
	}
};

// 나무 모드(바람·수관 법선)가 켜지면 잔디 셰이딩보다 우선한다. 둘은 같은 인스턴스 데이터 슬롯을 쓴다.
inline bool IsFoliageModelGrass(const FoliageAppearance& layer)
{
	return layer.UseGrassShading && !layer.EnableTreeWind && !layer.UseSphericalCanopyNormals;
}

// 잔디 인스턴스 CustomData.zw로 셰이더에 넘기는 덤불 변화(마른 정도, 밝기 폭). 저장 값은 신뢰하지 않고 범위를 맞춘다.
inline glm::vec2 GetGrassClumpVariation(const FoliageAppearance& layer)
{
	const auto clampOr = [](f32 value, f32 high) { return std::isfinite(value) ? std::clamp(value, 0.0f, high) : 0.0f; };
	return glm::vec2(clampOr(layer.ClumpDryness, 1.0f), clampOr(layer.ClumpBrightnessVariation, 0.5f));
}

inline const FoliageTypeAsset* GetFoliageType(const TerrainFoliageLayer& rule)
{
	const auto* type = rule.UseFoliageType ? rule.TypeHandle.Get() : nullptr;
	return type && type->IsResident() ? type : nullptr;
}

inline FoliageAppearance GetFoliageAppearance(const TerrainFoliageLayer& rule)
{
	if (!rule.UseFoliageType) return FoliageAppearance(rule);
	const auto* type = GetFoliageType(rule);
	static const FoliageTypeSettings empty{};
	return FoliageAppearance(type ? type->GetSettings() : empty);
}

END
