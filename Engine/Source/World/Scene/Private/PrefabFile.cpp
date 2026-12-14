#include "PrefabFile.h"
#include "Entity.h"
#include "Logger.h"
#include "PakArchive.h"
#include "PlatformPath.h"
#include "PrefabInstanceComponent.h"
#include "Scene.h"
#include "Unicode.h"
#include <archive/ArchiveInterface.h>

BEGIN(Engine)
namespace PrefabFile
{

EResult Save(Scene& scene, archive::IArchive& ar, const std::wstring& filePath, const Entity& rootEntity)
{
	if (filePath.empty())
		return EResult::InvalidArgument;
	if (PlatformPath::IsReadOnlyTarget(filePath))
		return EResult::AccessDenied;

	auto result = scene.WritePrefabArchive(ar, rootEntity);
	if (result)
		result = ar.SaveToFile(PlatformPath::ResolveUri(filePath));

	if (!result)
	{
		ENGINE_LOG_ERROR("Prefab save failed: code={}, field={}, path={}",
			static_cast<int32>(result.Code), result.Field, Engine::Unicode::WideToUtf8(filePath));
		return EResult::Fail;
	}

	return EResult::Success;
}

EResult Instantiate(Scene& scene, archive::IArchive& ar, const std::wstring& filePath, Entity*& outRootEntity, Entity* parent)
{
	if (filePath.empty() || outRootEntity != nullptr)
		return EResult::InvalidArgument;

	const auto physical = PlatformPath::ResolveUri(filePath);
	auto result = PakMountManager::Get().LoadArchiveWithFallback(ar, filePath);
	if (result)
		result = scene.InstantiatePrefabArchive(ar, outRootEntity, parent);

	if (!result)
	{
		ENGINE_LOG_ERROR("Prefab load failed: code={}, field={}, path={}",
			static_cast<int32>(result.Code), result.Field, Engine::Unicode::WideToUtf8(filePath));
		return EResult::Fail;
	}

	if (outRootEntity)
	{
		auto& comp = scene.GetRegistry().emplace_or_replace<PrefabInstanceComponent>(outRootEntity->GetEntityHandle());
		const auto uri = PlatformPath::ToVirtualUri(physical);
		comp.prefabAssetPath = PlatformPath::IsProjectUri(uri) ? uri : filePath;
	}

	return EResult::Success;
}

}
END
