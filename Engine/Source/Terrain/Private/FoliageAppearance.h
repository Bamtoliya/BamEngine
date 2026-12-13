#pragma once

#include "TerrainComponent.h"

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
		  MaterialHandle(settings.MaterialHandle),
		  CullDistance(settings.CullDistance),
		  FadeDistance(settings.FadeDistance),
		  DensityFalloffDistance(settings.DensityFalloffDistance),
		  CastShadows(settings.CastShadows),
		  ShadowDistance(settings.ShadowDistance)
	{
	}
};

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
