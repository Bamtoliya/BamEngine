#pragma once

#include "Handle.h"
#include <memory>
#include <type_traits>
#include <utility>

BEGIN(Engine)
class Resource;
struct ResourceBundleProvenance;
struct ResourceHandleArchiveAccess;

namespace ResourceHandleAccess
{
	using TypeValidator = bool(*)(const Resource*) noexcept;

	ENGINE_API bool TryAddRef(const Handle& handle, TypeValidator validator);

	ENGINE_API bool AddRef(const Handle& handle);

	ENGINE_API void Release(const Handle& handle);
	ENGINE_API bool IsValid(const Handle& handle);
	ENGINE_API Resource* Resolve(const Handle& handle);
}

template<typename T>
class ResourceHandle
{
	template<typename U>
	friend class ResourceHandle;
	friend struct ResourceHandleArchiveAccess;

public:
	ResourceHandle() = default;
	explicit ResourceHandle(Handle handle);

	ResourceHandle(const ResourceHandle& other);
	ResourceHandle(ResourceHandle&& other) noexcept;
	template <typename U, typename std::enable_if_t<std::is_convertible_v<U*, T*>, int> = 0>
	ResourceHandle(const ResourceHandle<U>& other);
	template <typename U, typename std::enable_if_t<std::is_convertible_v<U*, T*>, int> = 0>
	ResourceHandle(ResourceHandle<U>&& other) noexcept;
	~ResourceHandle();

	ResourceHandle& operator=(const ResourceHandle& other);
	ResourceHandle& operator=(ResourceHandle&& other) noexcept;
	template <typename U>
	ResourceHandle& operator=(const ResourceHandle<U>& other);
	template <typename U>
	ResourceHandle& operator=(ResourceHandle<U>&& other) noexcept;
	

public:
	bool operator==(const ResourceHandle& other) const { return m_Handle == other.m_Handle; }
	bool operator!=(const ResourceHandle& other) const { return m_Handle != other.m_Handle; }

	bool IsValid() const;
	operator bool() const { return IsValid(); }

	T* Get() const
	{
		static_assert(std::is_base_of_v<Resource, T>, "T must be derived from Resource");
		return static_cast<T*>(GetUntyped());
	}

	T* operator->() const { return Get(); }
	T& operator*() const { return *Get(); }

	Handle GetRawHandle() const { return m_Handle; }
	const ResourceBundleProvenance* GetBundleProvenance() const noexcept { return m_BundleProvenance.get(); }

	void Reset();

private:
	Resource* GetUntyped() const;

	void InternalAddRef();
	void InternalRelease();

private:
	Handle m_Handle;
	std::shared_ptr<const ResourceBundleProvenance> m_BundleProvenance;
};

struct ResourceHandleArchiveAccess
{
	template<typename T>
	static void SetBundleProvenance(ResourceHandle<T>& handle, std::shared_ptr<const ResourceBundleProvenance> provenance) noexcept
	{
		handle.m_BundleProvenance = std::move(provenance);
	}
};
END

#include "ResourceHandle.inl"