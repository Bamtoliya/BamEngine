#include "ResourceManager.h"
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <shared_mutex>
#include <utility>
#include <vector>

namespace Engine
{
#if BAM_EDITOR
std::vector<ResourceDebugInfo> ResourceManager::GetDebugSnapshot()
{
	std::vector<ResourceDebugInfo> result;

	std::shared_lock<std::shared_mutex> lock(m_PoolMutex);

	result.reserve(m_Resources.size());

	for (std::size_t index = 0; index < m_Resources.size(); ++index)
	{
		const ResourceSlot& slot = m_Resources[index];

		if (!slot.IsActive || !slot.Instance)
			continue;

		ResourceDebugInfo info;
		info.SlotIndex = static_cast<uint32>(index);
		info.Generation = slot.Generation;
		info.RefCount = slot.RefCount;

		// ResourceManager는 Resource의 friend로 선언되어 있다.
		info.Type = slot.Instance->m_ResourceType;
		info.Key = slot.Instance->GetKey();
		info.Path = slot.Instance->GetPath();

		info.HasManagerReference = slot.HasManagerReference;
		info.CacheEvictable = slot.CacheEvictable;

		const uint32 managerRefCount = slot.HasManagerReference ? 1u : 0u;

		info.ExternalRefCount = slot.RefCount >= managerRefCount
			? slot.RefCount - managerRefCount
			: 0u;

		if (info.ExternalRefCount == 0 && slot.HasManagerReference)
		{
			info.IdleSeconds = std::chrono::duration<f64>(
				std::chrono::steady_clock::now() - slot.IdleSince).count();
		}

		result.push_back(std::move(info));
	}

	return result;
}
#endif

#pragma region Metrics
ResourceMetrics ResourceManager::GetMetrics()
{
	ResourceMetrics metrics{};

	std::shared_lock lock(m_PoolMutex);

	metrics.DeferredDeleteCount =
		static_cast<uint64>(m_DeferredDeletes.size());

	metrics.TotalSlots =
		static_cast<uint64>(m_Resources.size());

	metrics.FreeSlots =
		static_cast<uint64>(m_FreeSlots.size());

	for (const auto& slot : m_Resources)
	{
		if (!slot.IsActive || !slot.Instance)
			continue;

		++metrics.ActiveResources;

		const uint32 managerRefCount = slot.HasManagerReference ? 1u : 0u;

		if (slot.RefCount > managerRefCount)
			++metrics.ReferencedResources;

		if (slot.HasManagerReference && slot.RefCount == 1)
		{
			++metrics.ManagerOnlyResources;

			if (slot.CacheEvictable)
				++metrics.CacheEvictableResources;
		}

		const auto typeIndex = static_cast<std::size_t>(
			slot.Instance->m_ResourceType);

		if (typeIndex < metrics.CountsByType.size())
		{
			++metrics.CountsByType[typeIndex];
		}
		else
		{
			++metrics.CountsByType[
				static_cast<std::size_t>(EResourceType::Unknown)];
		}
	}

	return metrics;
}
#pragma endregion

#pragma region Dependencies
ResourceDependencySnapshot ResourceManager::GetDependencySnapshot()
{
	ResourceDependencySnapshot snapshot;

	if (!IsOwnerThread())
		return snapshot;

	std::vector<Handle> handles;

	{
		std::shared_lock lock(m_PoolMutex);

		if (m_IsShuttingDown)
			return snapshot;

		handles.reserve(m_Resources.size());

		for (std::size_t i = 0; i < m_Resources.size(); ++i)
		{
			const auto& slot = m_Resources[i];

			if (!slot.IsActive || !slot.Instance)
				continue;

			handles.emplace_back(
				static_cast<uint32>(i), slot.Generation);
		}
	}

	snapshot.Nodes.reserve(handles.size());

	for (const Handle& handle : handles)
	{
		const Resource* resource = GetResource(handle);

		if (!resource)
			continue;

		ResourceDependencyNode node;

		node.Id = handle;
		node.Key = resource->GetKey();

		node.TrackingSupported =
			resource->CollectResourceDependencies(node.Dependencies);

		// 동일 Texture가 여러 슬롯에서 사용되는 경우에도
		// 하나의 의존성 관계로 표현한다.
		std::sort(node.Dependencies.begin(), node.Dependencies.end());

		node.Dependencies.erase(
			std::unique(node.Dependencies.begin(), node.Dependencies.end()),
			node.Dependencies.end());

		snapshot.Nodes.push_back(std::move(node));
	}

	return snapshot;
}
#pragma endregion
}
