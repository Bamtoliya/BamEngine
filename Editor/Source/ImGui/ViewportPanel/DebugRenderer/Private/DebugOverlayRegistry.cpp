#include "DebugOverlayRegistry.h"

#include <algorithm>
#include <mutex>
#include <vector>

BEGIN(Editor)

namespace
{
	struct DebugOverlayRecord
	{
		DebugOverlayHandle Handle = InvalidDebugOverlayHandle;
		DebugOverlayRegistration Registration;
	};

	struct DebugOverlayStorage
	{
		std::mutex Mutex;
		DebugOverlayHandle NextHandle = 1;
		std::vector<DebugOverlayRecord> Records;
	};

	DebugOverlayStorage& GetDebugOverlayStorage()
	{
		static DebugOverlayStorage s_Storage;
		return s_Storage;
	}
}

DebugOverlayHandle DebugOverlayRegistry::Register(DebugOverlayRegistration registration)
{
	if (registration.Name.empty() || !registration.Callback)
		return InvalidDebugOverlayHandle;

	auto& storage = GetDebugOverlayStorage();
	std::lock_guard<std::mutex> lock(storage.Mutex);

	const auto duplicate = std::find_if(storage.Records.begin(), storage.Records.end(),
		[&](const DebugOverlayRecord& rec) { return rec.Registration.Name == registration.Name; });
	if (duplicate != storage.Records.end())
		return InvalidDebugOverlayHandle;

	const DebugOverlayHandle handle = storage.NextHandle++;
	storage.Records.push_back(DebugOverlayRecord{ handle, std::move(registration) });
	return handle;
}

bool DebugOverlayRegistry::Unregister(DebugOverlayHandle handle)
{
	if (handle == InvalidDebugOverlayHandle)
		return false;

	auto& storage = GetDebugOverlayStorage();
	std::lock_guard<std::mutex> lock(storage.Mutex);

	const auto it = std::find_if(storage.Records.begin(), storage.Records.end(),
		[handle](const DebugOverlayRecord& rec) { return rec.Handle == handle; });
	if (it == storage.Records.end())
		return false;

	storage.Records.erase(it);
	return true;
}

void DebugOverlayRegistry::InvokeAll(const DebugOverlayContext& context)
{
	auto& storage = GetDebugOverlayStorage();
	std::vector<DebugOverlayRecord> snapshot;
	{
		std::lock_guard<std::mutex> lock(storage.Mutex);
		snapshot = storage.Records;
	}

	std::stable_sort(snapshot.begin(), snapshot.end(), [](const DebugOverlayRecord& a, const DebugOverlayRecord& b)
	{
		if (a.Registration.Priority != b.Registration.Priority)
			return a.Registration.Priority < b.Registration.Priority;
		return a.Handle < b.Handle;
	});

	for (const auto& rec : snapshot)
	{
		if (rec.Registration.Callback)
			rec.Registration.Callback(context);
	}
}

std::size_t DebugOverlayRegistry::GetRegisteredCount()
{
	auto& storage = GetDebugOverlayStorage();
	std::lock_guard<std::mutex> lock(storage.Mutex);
	return storage.Records.size();
}

bool DebugOverlayRegistry::IsRegistered(std::string_view name)
{
	if (name.empty())
		return false;

	auto& storage = GetDebugOverlayStorage();
	std::lock_guard<std::mutex> lock(storage.Mutex);
	return std::any_of(storage.Records.begin(), storage.Records.end(),
		[name](const DebugOverlayRecord& rec) { return rec.Registration.Name == name; });
}

ScopedDebugOverlayRegistrar::ScopedDebugOverlayRegistrar(DebugOverlayRegistration registration)
	: m_Handle(DebugOverlayRegistry::Register(std::move(registration)))
{
}

ScopedDebugOverlayRegistrar::~ScopedDebugOverlayRegistrar()
{
	if (m_Handle != InvalidDebugOverlayHandle)
		DebugOverlayRegistry::Unregister(m_Handle);
}

END
