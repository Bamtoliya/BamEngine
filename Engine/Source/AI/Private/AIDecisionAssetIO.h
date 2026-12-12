#pragma once

#include "AIStateMachineAsset.h"
#include "Functions.h"
#include "Logger.h"
#include "PakArchive.h"
#include "PlatformPath.h"
#include "ReflectionRegistry.h"
#include "Unicode.h"
#include <archive/JsonArchive.h>
#include <reflection_archive/ReflectionArchiveAdapter.h>
#include <format>

// FSM·BT 에셋(.bamaifsm.json·.bamaibt.json)이 함께 쓰는 저장·로드와 Blackboard 키 생성. AI 모듈 내부 전용.
namespace Engine::AIDecisionAssetIO
{
	inline std::filesystem::path ResolveAssetPath(const std::string& filePath)
	{
		const auto path = Utf8ToPath(filePath);
		if (!PlatformPath::IsVirtualUri(path.wstring()))
		{
			const auto projectRelative = PlatformPath::ResolveProjectRelative(path);
			if (PakMountManager::Get().ExistsOrOnDisk(projectRelative))
				return projectRelative;
		}
		return PlatformPath::ResolveUri(path);
	}

	inline AIBlackboardValue MakeInitialValue(const AIBlackboardKeyDesc& desc)
	{
		switch (desc.type)
		{
		case EAIBlackboardType::Bool: return desc.boolValue;
		case EAIBlackboardType::Int: return desc.intValue;
		case EAIBlackboardType::Float: return desc.floatValue;
		case EAIBlackboardType::Vec3: return desc.vec3Value;
		case EAIBlackboardType::Entity: break;
		}
		return static_cast<entt::entity>(entt::null);
	}

	inline bool AddBlackboardKeys(const std::vector<AIBlackboardKeyDesc>& keys, AIBlackboard& blackboard, std::string& error)
	{
		for (const AIBlackboardKeyDesc& key : keys)
		{
			if (!blackboard.AddKey(key.name, MakeInitialValue(key)))
			{
				error = std::format("blackboard key '{}' is empty or duplicated", key.name);
				return false;
			}
		}
		return true;
	}

	template<class TAsset>
	bool Save(const TAsset& asset, const char* archiveKey, const std::string& filePath)
	{
		const auto& refl = ReflectionRegistry::Get();
		const auto* type = refl.GetRegistry().FindType<TAsset>();
		if (!type)
		{
			BAM_LOG(Error, "Engine", "AI", "Reflection type not found for AI decision asset '{}'.", archiveKey);
			return false;
		}
		const auto path = Utf8ToPath(filePath);
		const auto resolvedPath = PlatformPath::IsVirtualUri(filePath) ? PlatformPath::ResolveUri(path) : PlatformPath::ResolveProjectRelative(path);
		archive::JsonArchive ar;
		const auto writeRes = archive_reflection::WriteObject(ar, archiveKey, *type, reflection::ObjectView::From(asset), &refl.GetRegistry(), &refl.GetPropertyCodecs());
		if (!writeRes)
		{
			BAM_LOG(Error, "Engine", "AI", "AI decision asset write failed: code={}, field={}", static_cast<int>(writeRes.Code), writeRes.Field);
			return false;
		}
		const auto saveRes = ar.SaveToFile(resolvedPath);
		if (!saveRes)
		{
			BAM_LOG(Error, "Engine", "AI", "AI decision asset save failed: code={}, field={}, path={}", static_cast<int>(saveRes.Code), saveRes.Field, Unicode::WideToUtf8(resolvedPath.wstring()));
			return false;
		}
		return true;
	}

	// 실패하면 asset을 바꾸지 않는다(임시 객체에 읽은 뒤 옮긴다).
	template<class TAsset>
	bool Load(TAsset& asset, const char* archiveKey, const std::string& filePath)
	{
		const auto resolvedPath = ResolveAssetPath(filePath);
		archive::JsonArchive ar;
		const auto loadRes = PakMountManager::Get().LoadArchiveWithFallback(ar, resolvedPath);
		if (!loadRes)
		{
			BAM_LOG(Error, "Engine", "AI", "AI decision asset load failed: code={}, field={}, reference='{}', resolved='{}'",
				static_cast<int>(loadRes.Code), loadRes.Field, filePath, Unicode::WideToUtf8(resolvedPath.wstring()));
			return false;
		}
		const auto& refl = ReflectionRegistry::Get();
		const auto* type = refl.GetRegistry().FindType<TAsset>();
		if (!type)
		{
			BAM_LOG(Error, "Engine", "AI", "Reflection type not found for AI decision asset '{}'.", archiveKey);
			return false;
		}
		TAsset temp;
		const auto readRes = archive_reflection::ReadObject(ar, archiveKey, *type, temp, &refl.GetRegistry(), &refl.GetPropertyCodecs());
		if (!readRes)
		{
			BAM_LOG(Error, "Engine", "AI", "AI decision asset read failed: code={}, field={}, reference='{}'", static_cast<int>(readRes.Code), readRes.Field, filePath);
			return false;
		}
		asset = std::move(temp);
		return true;
	}
}
