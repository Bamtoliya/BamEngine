#include "EditorPanelRegistry.h"

#include <algorithm>
#include <mutex>

BEGIN(Editor)

namespace
{
	struct EditorPanelRecord
	{
		EditorPanelHandle Handle = InvalidEditorPanelHandle;
		EditorPanelRegistration Registration;
	};

	struct EditorPanelStorage
	{
		std::mutex Mutex;
		EditorPanelHandle NextHandle = 1;
		std::vector<EditorPanelRecord> Records;
	};

	EditorPanelStorage& GetEditorPanelStorage()
	{
		static EditorPanelStorage s_Storage;
		return s_Storage;
	}
}

EditorPanelHandle EditorPanelRegistry::Register(EditorPanelRegistration registration)
{
	if (registration.Id.empty() || !registration.Factory)
		return InvalidEditorPanelHandle;

	auto& storage = GetEditorPanelStorage();
	std::lock_guard<std::mutex> lock(storage.Mutex);

	const auto duplicate = std::find_if(storage.Records.begin(), storage.Records.end(),
		[&](const EditorPanelRecord& rec) { return rec.Registration.Id == registration.Id; });
	if (duplicate != storage.Records.end())
		return InvalidEditorPanelHandle;

	const EditorPanelHandle handle = storage.NextHandle++;
	storage.Records.push_back(EditorPanelRecord{ handle, std::move(registration) });
	return handle;
}

bool EditorPanelRegistry::Unregister(EditorPanelHandle handle)
{
	if (handle == InvalidEditorPanelHandle)
		return false;

	auto& storage = GetEditorPanelStorage();
	std::lock_guard<std::mutex> lock(storage.Mutex);

	const auto it = std::find_if(storage.Records.begin(), storage.Records.end(),
		[handle](const EditorPanelRecord& rec) { return rec.Handle == handle; });
	if (it == storage.Records.end())
		return false;

	storage.Records.erase(it);
	return true;
}

std::vector<EditorPanelRegistration> EditorPanelRegistry::GetSnapshot()
{
	auto& storage = GetEditorPanelStorage();
	std::vector<EditorPanelRecord> snapshot;
	{
		std::lock_guard<std::mutex> lock(storage.Mutex);
		snapshot = storage.Records;
	}

	std::stable_sort(snapshot.begin(), snapshot.end(), [](const EditorPanelRecord& a, const EditorPanelRecord& b)
	{
		if (a.Registration.Priority != b.Registration.Priority)
			return a.Registration.Priority < b.Registration.Priority;
		return a.Handle < b.Handle;
	});

	std::vector<EditorPanelRegistration> result;
	result.reserve(snapshot.size());
	for (auto& rec : snapshot)
		result.push_back(std::move(rec.Registration));
	return result;
}

std::vector<std::wstring> EditorPanelRegistry::GetPanelIdsByOwner(std::string_view ownerPluginId)
{
	std::vector<std::wstring> ids;
	if (ownerPluginId.empty())
		return ids;

	auto& storage = GetEditorPanelStorage();
	std::lock_guard<std::mutex> lock(storage.Mutex);
	for (const auto& rec : storage.Records)
	{
		if (rec.Registration.OwnerPluginId == ownerPluginId && !rec.Registration.Id.empty())
			ids.push_back(rec.Registration.Id);
	}
	return ids;
}

std::string EditorPanelRegistry::FindPanelOwner(std::wstring_view panelId)
{
	if (panelId.empty())
		return {};

	auto& storage = GetEditorPanelStorage();
	std::lock_guard<std::mutex> lock(storage.Mutex);
	for (const auto& rec : storage.Records)
	{
		if (rec.Registration.Id == panelId)
			return rec.Registration.OwnerPluginId;
	}
	return {};
}

std::size_t EditorPanelRegistry::GetRegisteredCount()
{
	auto& storage = GetEditorPanelStorage();
	std::lock_guard<std::mutex> lock(storage.Mutex);
	return storage.Records.size();
}

bool EditorPanelRegistry::IsRegistered(std::wstring_view id)
{
	if (id.empty())
		return false;

	auto& storage = GetEditorPanelStorage();
	std::lock_guard<std::mutex> lock(storage.Mutex);
	return std::any_of(storage.Records.begin(), storage.Records.end(),
		[id](const EditorPanelRecord& rec) { return rec.Registration.Id == id; });
}

ScopedEditorPanelRegistrar::ScopedEditorPanelRegistrar(EditorPanelRegistration registration)
	: m_Handle(EditorPanelRegistry::Register(std::move(registration)))
{
}

ScopedEditorPanelRegistrar::~ScopedEditorPanelRegistrar()
{
	if (m_Handle != InvalidEditorPanelHandle)
		EditorPanelRegistry::Unregister(m_Handle);
}

END
