#include "AssetPickerRegistry.h"

#include <algorithm>
#include <mutex>
#include <vector>

namespace Editor
{
	namespace
	{
		struct AssetPickerRecord
		{
			AssetPickerHandle Handle = InvalidAssetPickerHandle;
			std::string Kind;
			AssetPathPickerDesc Desc;
		};

		struct AssetPickerStorage
		{
			std::mutex Mutex;
			AssetPickerHandle NextHandle = 1;
			std::vector<AssetPickerRecord> Records;
		};

		AssetPickerStorage& GetAssetPickerStorage()
		{
			static AssetPickerStorage s_Storage;
			return s_Storage;
		}

		// Phase P2에서 BamSimulation 모듈로 이관되기 전까지 기본 등록되는 RL/RigOpt 피커.
		const ScopedAssetPickerRegistrar s_RLPolicyPickerRegistrar(
			"RLPolicy",
			AssetPathPickerDesc{
				{ ICON_FA_BRAIN, ImVec4(0.40f, 0.92f, 1.00f, 1.0f), "RL POLICY" },
				[](const std::filesystem::path& path)
				{
					return HasAnyLowerAssetSuffix(path, { ".bampolicy.json", ".bampolicy", ".rlpolicy.json", ".onnx", "_policy.json" });
				}
			});

		const ScopedAssetPickerRegistrar s_RigOptPickerRegistrar(
			"RigOpt",
			AssetPathPickerDesc{
				{ ICON_FA_BONE, ImVec4(1.00f, 0.76f, 0.36f, 1.0f), "RIG OPT" },
				[](const std::filesystem::path& path)
				{
					return HasAnyLowerAssetSuffix(path, { ".bamrigopt.json", ".bamrigopt", ".rigopt.json" });
				}
			});
	}

	bool HasAnyLowerAssetSuffix(const std::filesystem::path& path, std::initializer_list<std::string_view> suffixes)
	{
		const std::string lowerName = Engine::ToLowerStr(Engine::PathToUtf8(path.filename()));
		for (std::string_view suffix : suffixes)
		{
			if (lowerName.ends_with(suffix))
				return true;
		}
		return false;
	}

	AssetPickerHandle AssetPickerRegistry::Register(std::string kind, AssetPathPickerDesc desc)
	{
		if (kind.empty())
			return InvalidAssetPickerHandle;

		auto& storage = GetAssetPickerStorage();
		std::lock_guard<std::mutex> lock(storage.Mutex);

		const auto existing = std::find_if(storage.Records.begin(), storage.Records.end(),
			[&](const AssetPickerRecord& rec) { return rec.Kind == kind; });
		if (existing != storage.Records.end())
			return InvalidAssetPickerHandle;

		const AssetPickerHandle handle = storage.NextHandle++;
		storage.Records.push_back(AssetPickerRecord{ handle, std::move(kind), desc });
		return handle;
	}

	bool AssetPickerRegistry::Unregister(AssetPickerHandle handle)
	{
		if (handle == InvalidAssetPickerHandle)
			return false;

		auto& storage = GetAssetPickerStorage();
		std::lock_guard<std::mutex> lock(storage.Mutex);

		const auto it = std::find_if(storage.Records.begin(), storage.Records.end(),
			[handle](const AssetPickerRecord& rec) { return rec.Handle == handle; });
		if (it == storage.Records.end())
			return false;

		storage.Records.erase(it);
		return true;
	}

	bool AssetPickerRegistry::UnregisterByKind(std::string_view kind)
	{
		if (kind.empty())
			return false;

		auto& storage = GetAssetPickerStorage();
		std::lock_guard<std::mutex> lock(storage.Mutex);

		const auto it = std::find_if(storage.Records.begin(), storage.Records.end(),
			[kind](const AssetPickerRecord& rec) { return rec.Kind == kind; });
		if (it == storage.Records.end())
			return false;

		storage.Records.erase(it);
		return true;
	}

	std::optional<AssetPathPickerDesc> AssetPickerRegistry::Find(std::string_view kind)
	{
		if (kind.empty())
			return std::nullopt;

		auto& storage = GetAssetPickerStorage();
		std::lock_guard<std::mutex> lock(storage.Mutex);

		const auto it = std::find_if(storage.Records.begin(), storage.Records.end(),
			[kind](const AssetPickerRecord& rec) { return rec.Kind == kind; });
		if (it == storage.Records.end())
			return std::nullopt;

		return it->Desc;
	}

	std::size_t AssetPickerRegistry::GetRegisteredCount()
	{
		auto& storage = GetAssetPickerStorage();
		std::lock_guard<std::mutex> lock(storage.Mutex);
		return storage.Records.size();
	}

	ScopedAssetPickerRegistrar::ScopedAssetPickerRegistrar(std::string kind, AssetPathPickerDesc desc)
		: m_Handle(AssetPickerRegistry::Register(std::move(kind), desc))
	{
	}

	ScopedAssetPickerRegistrar::~ScopedAssetPickerRegistrar()
	{
		if (m_Handle != InvalidAssetPickerHandle)
			AssetPickerRegistry::Unregister(m_Handle);
	}
}
