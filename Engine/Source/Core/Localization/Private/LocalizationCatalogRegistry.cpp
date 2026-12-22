#include "LocalizationCatalogRegistry.h"

#include <algorithm>
#include <mutex>

BEGIN(Engine)

namespace
{
	struct LocalizationCatalogRecord
	{
		LocalizationCatalogHandle Handle = InvalidLocalizationCatalogHandle;
		LocalizationCatalogEntry Entry;
	};

	struct LocalizationCatalogStorage
	{
		std::mutex Mutex;
		LocalizationCatalogHandle NextHandle = 1;
		std::vector<LocalizationCatalogRecord> Records;
	};

	LocalizationCatalogStorage& GetLocalizationCatalogStorage()
	{
		static LocalizationCatalogStorage s_Storage;
		return s_Storage;
	}
}

LocalizationCatalogHandle LocalizationCatalogRegistry::RegisterCatalog(std::string moduleName, std::wstring pathOrUri, int32 priority)
{
	if (moduleName.empty() || pathOrUri.empty())
		return InvalidLocalizationCatalogHandle;

	auto& storage = GetLocalizationCatalogStorage();
	std::lock_guard<std::mutex> lock(storage.Mutex);

	const auto duplicate = std::find_if(storage.Records.begin(), storage.Records.end(),
		[&](const LocalizationCatalogRecord& rec) { return rec.Entry.PathOrUri == pathOrUri; });
	if (duplicate != storage.Records.end())
		return InvalidLocalizationCatalogHandle;

	const LocalizationCatalogHandle handle = storage.NextHandle++;
	storage.Records.push_back(LocalizationCatalogRecord{
		handle,
		LocalizationCatalogEntry{ std::move(moduleName), std::move(pathOrUri), priority }
	});
	return handle;
}

bool LocalizationCatalogRegistry::UnregisterCatalog(LocalizationCatalogHandle handle)
{
	if (handle == InvalidLocalizationCatalogHandle)
		return false;

	auto& storage = GetLocalizationCatalogStorage();
	std::lock_guard<std::mutex> lock(storage.Mutex);

	const auto it = std::find_if(storage.Records.begin(), storage.Records.end(),
		[handle](const LocalizationCatalogRecord& rec) { return rec.Handle == handle; });
	if (it == storage.Records.end())
		return false;

	storage.Records.erase(it);
	return true;
}

std::size_t LocalizationCatalogRegistry::UnregisterByModule(std::string_view moduleName)
{
	if (moduleName.empty())
		return 0;

	auto& storage = GetLocalizationCatalogStorage();
	std::lock_guard<std::mutex> lock(storage.Mutex);

	return std::erase_if(storage.Records,
		[moduleName](const LocalizationCatalogRecord& rec) { return rec.Entry.ModuleName == moduleName; });
}

std::vector<LocalizationCatalogEntry> LocalizationCatalogRegistry::GetRegisteredCatalogs()
{
	auto& storage = GetLocalizationCatalogStorage();
	std::vector<LocalizationCatalogRecord> snapshot;
	{
		std::lock_guard<std::mutex> lock(storage.Mutex);
		snapshot = storage.Records;
	}

	std::stable_sort(snapshot.begin(), snapshot.end(), [](const LocalizationCatalogRecord& a, const LocalizationCatalogRecord& b)
	{
		if (a.Entry.Priority != b.Entry.Priority)
			return a.Entry.Priority < b.Entry.Priority;
		return a.Handle < b.Handle;
	});

	std::vector<LocalizationCatalogEntry> result;
	result.reserve(snapshot.size());
	for (auto& rec : snapshot)
		result.push_back(std::move(rec.Entry));
	return result;
}

std::size_t LocalizationCatalogRegistry::GetRegisteredCount()
{
	auto& storage = GetLocalizationCatalogStorage();
	std::lock_guard<std::mutex> lock(storage.Mutex);
	return storage.Records.size();
}

bool LocalizationCatalogRegistry::IsRegistered(std::wstring_view pathOrUri)
{
	if (pathOrUri.empty())
		return false;

	auto& storage = GetLocalizationCatalogStorage();
	std::lock_guard<std::mutex> lock(storage.Mutex);
	return std::any_of(storage.Records.begin(), storage.Records.end(),
		[pathOrUri](const LocalizationCatalogRecord& rec) { return rec.Entry.PathOrUri == pathOrUri; });
}

ScopedLocalizationCatalogRegistrar::ScopedLocalizationCatalogRegistrar(std::string moduleName, std::wstring pathOrUri, int32 priority)
	: m_Handle(LocalizationCatalogRegistry::RegisterCatalog(std::move(moduleName), std::move(pathOrUri), priority))
{
}

ScopedLocalizationCatalogRegistrar::~ScopedLocalizationCatalogRegistrar()
{
	if (m_Handle != InvalidLocalizationCatalogHandle)
		LocalizationCatalogRegistry::UnregisterCatalog(m_Handle);
}

END
