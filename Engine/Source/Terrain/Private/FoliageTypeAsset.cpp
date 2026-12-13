#include "FoliageTypeAsset.h"
#include "Functions.h"
#include "PlatformPath.h"
#include "ResourceReference.h"
#include <archive/JsonArchive.h>
#include <cmath>
#include <string_view>
#include <system_error>
#include <unordered_set>

BEGIN(Engine)

namespace
{
	bool IsValidFoliageTypeSettings(const FoliageTypeSettings& settings)
	{
		if (settings.CardPreset > ETerrainFoliageCardPreset::BentCluster)
			return false;

		for (const f32 distance : { settings.Lod1Distance, settings.BillboardDistance, settings.LodCrossFadeDistance,
			settings.CullDistance, settings.FadeDistance, settings.ShadowDistance, settings.DensityFalloffDistance })
		{
			if (!std::isfinite(distance) || distance < 0.0f)
				return false;
		}
		std::unordered_set<std::wstring_view> roots;
		for (const auto& variant : settings.ModelVariants)
		{
			if (variant.ModelRoot.empty() || !roots.insert(variant.ModelRoot).second)
				return false;
		}
		return true;
	}
}

EResult FoliageTypeAsset::Initialize(void* arg)
{
	if (IsFailure(Resource::Initialize(arg))) return EResult::Fail;
	CAST_DESC;
	if (!desc->Path.empty() && !LoadFromFile(std::filesystem::path(desc->Path)))
		return EResult::Fail;
	return EResult::Success;
}

FoliageTypeAsset* FoliageTypeAsset::Create(void* arg)
{
	auto* asset = new FoliageTypeAsset();
	if (IsFailure(asset->Initialize(arg)))
	{
		delete asset;
		return nullptr;
	}
	return asset;
}

bool FoliageTypeAsset::IsFoliageTypeFile(const std::filesystem::path& path)
{
	const auto name = ToLowerStr(Engine::Unicode::WideToUtf8(path.filename().wstring()));
	return name.ends_with(".bamfoliage.json") || name.ends_with(".bamfoliage");
}

bool FoliageTypeAsset::SetSettings(const FoliageTypeSettings& settings)
{
	if (!IsValidFoliageTypeSettings(settings)) return false;
	m_Settings = settings;
	IncreaseVersion();
	return true;
}

bool FoliageTypeAsset::SaveToFile(const std::filesystem::path& path) const
{
	if (path.empty() || PlatformPath::IsReadOnlyTarget(path) || !IsValidFoliageTypeSettings(m_Settings))
		return false;

	archive::JsonArchive ar;
	if (!WriteArchive(ar)) return false;
	const auto fullPath = PlatformPath::ResolveUri(path);
	std::error_code ec;
	if (fullPath.has_parent_path()) std::filesystem::create_directories(fullPath.parent_path(), ec);
	return !ec && static_cast<bool>(ar.SaveToFile(fullPath));
}

bool FoliageTypeAsset::LoadFromFile(const std::filesystem::path& path)
{
	if (path.empty()) return false;
	const auto fullPath = PlatformPath::ResolveUri(path);
	archive::JsonArchive ar;
	if (!ar.LoadFromFile(fullPath)) return false;
	auto context = MakeResourceReadContext(fullPath);
	ar.SetReadContext(&context);
	if (!ReadArchive(ar)) return false;
	IncreaseVersion();
	return true;
}

archive::ArchiveResult FoliageTypeAsset::ReadArchive(const archive::IArchive& ar)
{
	bool hasSettings = false;
	auto result = ar.HasField("m_Settings", hasSettings);
	if (!result) return result;
	if (!hasSettings) return { archive::ArchiveErrorCode::InvalidDocument, "m_Settings" };

	// 핫 리로드 중 일부 필드만 읽고 실패해도 현재 설정과 등록된 키·경로는 유지한다.
	FoliageTypeAsset candidate;
#if BAM_EDITOR
	// A missing nested model must fail the type load. Let the scene recover the outer TypeHandle.
	MissingResourceRecoveryScope strictReferences(nullptr);
#endif
	result = candidate.Resource::ReadArchive(ar);
	if (!result) return result;
	if (!IsValidFoliageTypeSettings(candidate.m_Settings))
		return { archive::ArchiveErrorCode::InvalidValue, "m_Settings" };
	m_Settings = std::move(candidate.m_Settings);
	if (candidate.HasBundleReferences()) MarkBundleReferences();
	return {};
}

END
