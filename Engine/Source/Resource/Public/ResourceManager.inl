#pragma once

template<typename T, typename... Args>
ResourceHandle<T> ResourceManager::LoadResource(Args&&... args)
{
	static_assert(std::is_base_of_v<Resource, T>, "T must be derived from Resource");

	if (!IsOwnerThread() || IsShuttingDown())
		return {};

	using FirstArg = std::decay_t<std::tuple_element_t<0, std::tuple<Args...>>>;

	wstring pathStr;
	wstring keyStr;

	auto fail = [&](const char* stage) -> ResourceHandle<T>
		{
			ENGINE_LOG_ERROR("Resource load failed: stage={}, key=\"{}\", path=\"{}\"",
				stage, Engine::Unicode::WideToUtf8(keyStr), Engine::Unicode::WideToUtf8(pathStr));
			return {};
		};

	auto first = std::get<0>(std::forward_as_tuple(args...));

	if constexpr (std::is_pointer_v<FirstArg> &&
		std::is_base_of_v<ResourceCreateDesc, std::remove_pointer_t<FirstArg>>)
	{
		if (!first) return fail("null descriptor");

		pathStr = !first->Path.empty() ? first->Path : first->Key;
		keyStr = NormalizePath(first->Key.empty() ? pathStr : first->Key);
	}
	else if constexpr (std::is_convertible_v<FirstArg, std::wstring_view>)
	{
		pathStr = wstring(wstring_view(first));
		keyStr = NormalizePath(pathStr);
	}

	if (keyStr.empty())
		return fail("empty resource key");

	Handle handle = FindHandle(keyStr);

	if (handle.IsValid())
	{
		ResourceHandle<T> cached(handle);

		if (!cached.IsValid())
			return fail("cached resource type or acquisition failure");

		return cached;
	}

	const auto archiveHandle = TryLoadArchive(keyStr, pathStr, []() -> Resource* { return T::CreateEmpty(); });
	if (archiveHandle.has_value())
		return ResourceHandle<T>(*archiveHandle);

	T* resource = T::Create(std::forward<Args>(args)...);
	if (!resource)
		return fail("source resource creation");

	handle = AddResourceInternal(keyStr, resource);

	return ResourceHandle<T>(handle);
}

template<typename T>
ResourceHandle<T> ResourceManager::AddResource(const wstring_view& key, T* resource)
{
	static_assert(std::is_base_of_v<Resource, T>,
		"T must be derived from Resource");

	if (!resource)
		return {};

	return ResourceHandle<T>(
		AddResourceInternal(NormalizePath(wstring(key)), resource, true));
}

template<typename T>
ResourceHandle<T> ResourceManager::GetResourceHandle(const wstring& key)
{
	return ResourceHandle<T>(FindHandleByKey(key));
}

template<typename T>
std::vector<Handle> ResourceManager::GetResourceHandles()
{
	return GetResourceHandles(entt::type_hash<T>::value());
}