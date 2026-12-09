#pragma once
#include "Resource.h"
#include "ResourceHandle.h"

BEGIN(Engine)

template<typename T>
inline ResourceHandle<T>::ResourceHandle(Handle handle)
{
	static_assert(std::is_base_of_v<Resource, T>,
		"T must be derived from Resource");

	if (!handle.IsValid())
		return;

	const auto validator = [](const Resource* resource) noexcept
		{
			return dynamic_cast<const T*>(resource) != nullptr;
		};

	if (ResourceHandleAccess::TryAddRef(handle, validator))
		m_Handle = handle;
}

template<typename T>
inline ResourceHandle<T>::ResourceHandle(const ResourceHandle& other)
	: m_Handle(other.m_Handle), m_BundleProvenance(other.m_BundleProvenance)
{
	InternalAddRef();
}

template<typename T>
inline ResourceHandle<T>::ResourceHandle(ResourceHandle&& other) noexcept
	: m_Handle(other.m_Handle), m_BundleProvenance(std::move(other.m_BundleProvenance))
{
	other.m_Handle = Handle();
}

template<typename T>
template <typename U, typename std::enable_if_t<std::is_convertible_v<U*, T*>, int>>
inline ResourceHandle<T>::ResourceHandle(const ResourceHandle<U>& other)
	: m_Handle(other.m_Handle), m_BundleProvenance(other.m_BundleProvenance)
{
	InternalAddRef();
}

template<typename T>
template <typename U, typename std::enable_if_t<std::is_convertible_v<U*, T*>, int>>
inline ResourceHandle<T>::ResourceHandle(ResourceHandle<U>&& other) noexcept
	: m_Handle(other.m_Handle), m_BundleProvenance(std::move(other.m_BundleProvenance))
{
	other.m_Handle = Handle();
}

template<typename T>
inline ResourceHandle<T>::~ResourceHandle()
{
	InternalRelease();
}

template<typename T>
inline ResourceHandle<T>& ResourceHandle<T>::operator=(const ResourceHandle& other)
{
	if (this == &other)
		return *this;

	InternalRelease();
	m_Handle = other.m_Handle;
	m_BundleProvenance = other.m_BundleProvenance;
	InternalAddRef();
	return *this;
}

template<typename T>
inline ResourceHandle<T>& ResourceHandle<T>::operator=(ResourceHandle&& other) noexcept
{
	if (this == &other)
		return *this;

	InternalRelease();
	m_Handle = other.m_Handle;
	m_BundleProvenance = std::move(other.m_BundleProvenance);
	other.m_Handle = Handle();
	return *this;
}

template<typename T>
template <typename U>
inline ResourceHandle<T>& ResourceHandle<T>::operator=(const ResourceHandle<U>& other)
{
	static_assert(std::is_convertible_v<U*, T*>, "U must be derived from T");
	if (m_Handle == other.m_Handle)
	{
		m_BundleProvenance = other.m_BundleProvenance;
		return *this;
	}
	InternalRelease();
	m_Handle = other.m_Handle;
	m_BundleProvenance = other.m_BundleProvenance;
	InternalAddRef();
	return *this;
}

template<typename T>
template <typename U>
inline ResourceHandle<T>& ResourceHandle<T>::operator=(ResourceHandle<U>&& other) noexcept
{
	static_assert(std::is_convertible_v<U*, T*>, "U must be derived from T");
	InternalRelease();
	m_Handle = other.m_Handle;
	m_BundleProvenance = std::move(other.m_BundleProvenance);
	other.m_Handle = Handle();
	return *this;
}

template<typename T>
inline void ResourceHandle<T>::Reset()
{
	InternalRelease();
}

template<typename T>
inline void ResourceHandle<T>::InternalAddRef()
{
	if (!m_Handle.IsValid())
		return;

	if (!ResourceHandleAccess::AddRef(m_Handle))
	{
		m_Handle = Handle();
		m_BundleProvenance.reset();
	}
}

template<typename T>
inline void ResourceHandle<T>::InternalRelease()
{
	m_BundleProvenance.reset();
	if (m_Handle.IsValid())
	{
		ResourceHandleAccess::Release(m_Handle);
		m_Handle = Handle();
	}
}

template<typename T>
inline bool ResourceHandle<T>::IsValid() const
{
	return m_Handle.IsValid()
		&& ResourceHandleAccess::IsValid(m_Handle);
}

template<typename T>
inline Resource* ResourceHandle<T>::GetUntyped() const
{
	if (!m_Handle.IsValid())
		return nullptr;

	return ResourceHandleAccess::Resolve(m_Handle);
}
END