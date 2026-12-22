#include "RuntimeSystemRegistry.h"

#include <algorithm>
#include <mutex>
#include <vector>

BEGIN(Engine)

namespace
{
	struct RuntimeSystemEntry
	{
		RuntimeSystemHandle Handle = InvalidRuntimeSystemHandle;
		RuntimeSystemRegistration Registration;
	};

	struct RuntimeSystemRegistryStorage
	{
		std::mutex Mutex;
		RuntimeSystemHandle NextHandle = 1;
		std::vector<RuntimeSystemEntry> Entries;
	};

	RuntimeSystemRegistryStorage& GetStorage()
	{
		static RuntimeSystemRegistryStorage s_Storage;
		return s_Storage;
	}

	std::vector<RuntimeSystemRegistration> CollectSlotSnapshot(ERuntimeSystemSlot slot, ERuntimeSystemTarget target)
	{
		const uint8 targetBit = static_cast<uint8>(target);
		auto& storage = GetStorage();
		std::vector<RuntimeSystemEntry> matched;
		{
			std::lock_guard<std::mutex> lock(storage.Mutex);
			matched.reserve(storage.Entries.size());
			for (const auto& entry : storage.Entries)
			{
				if (entry.Registration.Slot != slot)
					continue;
				if (targetBit != 0 && (entry.Registration.TargetMask & targetBit) == 0)
					continue;
				matched.push_back(entry);
			}
		}

		std::stable_sort(matched.begin(), matched.end(), [](const RuntimeSystemEntry& a, const RuntimeSystemEntry& b)
		{
			if (a.Registration.Priority != b.Registration.Priority)
				return a.Registration.Priority < b.Registration.Priority;
			return a.Handle < b.Handle;
		});

		std::vector<RuntimeSystemRegistration> result;
		result.reserve(matched.size());
		for (auto& entry : matched)
			result.push_back(std::move(entry.Registration));
		return result;
	}
}

RuntimeSystemHandle RuntimeSystemRegistry::Register(RuntimeSystemRegistration registration)
{
	if (registration.Name.empty() || !registration.Factory)
		return InvalidRuntimeSystemHandle;

	auto& storage = GetStorage();
	std::lock_guard<std::mutex> lock(storage.Mutex);

	const auto duplicate = std::find_if(storage.Entries.begin(), storage.Entries.end(),
		[&](const RuntimeSystemEntry& entry) { return entry.Registration.Name == registration.Name; });
	if (duplicate != storage.Entries.end())
		return InvalidRuntimeSystemHandle;

	const RuntimeSystemHandle handle = storage.NextHandle++;
	storage.Entries.push_back(RuntimeSystemEntry{ handle, std::move(registration) });
	return handle;
}

bool RuntimeSystemRegistry::Unregister(RuntimeSystemHandle handle)
{
	if (handle == InvalidRuntimeSystemHandle)
		return false;

	auto& storage = GetStorage();
	std::lock_guard<std::mutex> lock(storage.Mutex);

	const auto it = std::find_if(storage.Entries.begin(), storage.Entries.end(),
		[handle](const RuntimeSystemEntry& entry) { return entry.Handle == handle; });
	if (it == storage.Entries.end())
		return false;

	storage.Entries.erase(it);
	return true;
}

std::size_t RuntimeSystemRegistry::UnregisterByOwner(std::string_view owner)
{
	if (owner.empty())
		return 0;

	auto& storage = GetStorage();
	std::lock_guard<std::mutex> lock(storage.Mutex);

	return std::erase_if(storage.Entries,
		[owner](const RuntimeSystemEntry& entry) { return entry.Registration.Owner == owner; });
}

std::vector<std::string> RuntimeSystemRegistry::GetSystemNamesByOwner(std::string_view owner)
{
	std::vector<std::string> names;
	if (owner.empty())
		return names;

	auto& storage = GetStorage();
	std::lock_guard<std::mutex> lock(storage.Mutex);
	for (const auto& entry : storage.Entries)
	{
		if (entry.Registration.Owner == owner && !entry.Registration.Name.empty())
			names.push_back(entry.Registration.Name);
	}
	return names;
}

bool RuntimeSystemRegistry::ApplySlot(SystemManager& manager, ERuntimeSystemSlot slot, ERuntimeSystemTarget target)
{
	const auto snapshot = CollectSlotSnapshot(slot, target);
	for (const auto& registration : snapshot)
	{
		if (!registration.Factory || !registration.Factory(manager))
			return false;
	}
	return true;
}

bool RuntimeSystemRegistry::VisitSlot(
	ERuntimeSystemSlot slot,
	ERuntimeSystemTarget target,
	const std::function<bool(const RuntimeSystemRegistration&)>& visitor)
{
	if (!visitor)
		return true;

	const auto snapshot = CollectSlotSnapshot(slot, target);
	for (const auto& registration : snapshot)
	{
		if (!visitor(registration))
			return false;
	}
	return true;
}

std::size_t RuntimeSystemRegistry::GetRegisteredCount()
{
	auto& storage = GetStorage();
	std::lock_guard<std::mutex> lock(storage.Mutex);
	return storage.Entries.size();
}

bool RuntimeSystemRegistry::IsRegistered(std::string_view name)
{
	if (name.empty())
		return false;

	auto& storage = GetStorage();
	std::lock_guard<std::mutex> lock(storage.Mutex);
	return std::any_of(storage.Entries.begin(), storage.Entries.end(),
		[name](const RuntimeSystemEntry& entry) { return entry.Registration.Name == name; });
}

ScopedRuntimeSystemRegistrar::ScopedRuntimeSystemRegistrar(RuntimeSystemRegistration registration)
	: m_Handle(RuntimeSystemRegistry::Register(std::move(registration)))
{
}

ScopedRuntimeSystemRegistrar::~ScopedRuntimeSystemRegistrar()
{
	if (m_Handle != InvalidRuntimeSystemHandle)
		RuntimeSystemRegistry::Unregister(m_Handle);
}

END
