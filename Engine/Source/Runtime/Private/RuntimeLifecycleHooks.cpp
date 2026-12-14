#include "RuntimeLifecycleHooks.h"
#include <algorithm>
#include <utility>

BEGIN(Engine)

RuntimeHookHandle RuntimeLifecycleHooks::RegisterPreUpdate(RuntimePreUpdateHook hook)
{
	if (!hook)
		return InvalidRuntimeHookHandle;

	const RuntimeHookHandle handle = m_NextHandle++;
	m_PreUpdateHooks.push_back(PreUpdateEntry{ handle, std::move(hook) });
	return handle;
}

bool RuntimeLifecycleHooks::UnregisterPreUpdate(RuntimeHookHandle handle)
{
	if (handle == InvalidRuntimeHookHandle)
		return false;

	const auto it = std::find_if(m_PreUpdateHooks.begin(), m_PreUpdateHooks.end(),
		[handle](const PreUpdateEntry& entry) { return entry.Handle == handle; });
	if (it == m_PreUpdateHooks.end())
		return false;

	m_PreUpdateHooks.erase(it);
	return true;
}

RuntimeHookHandle RuntimeLifecycleHooks::RegisterShutdown(RuntimeShutdownHook hook)
{
	if (!hook)
		return InvalidRuntimeHookHandle;

	const RuntimeHookHandle handle = m_NextHandle++;
	m_ShutdownHooks.push_back(ShutdownEntry{ handle, std::move(hook) });
	return handle;
}

bool RuntimeLifecycleHooks::UnregisterShutdown(RuntimeHookHandle handle)
{
	if (handle == InvalidRuntimeHookHandle)
		return false;

	const auto it = std::find_if(m_ShutdownHooks.begin(), m_ShutdownHooks.end(),
		[handle](const ShutdownEntry& entry) { return entry.Handle == handle; });
	if (it == m_ShutdownHooks.end())
		return false;

	m_ShutdownHooks.erase(it);
	return true;
}

void RuntimeLifecycleHooks::RunPreUpdate(const std::vector<Scene*>& activeScenes, f32 rawDt, uint8 phaseMask, f32& inOutScaledDt) const
{
	// 실행 중 등록/해제가 발생해도 이터레이터 무효화를 방지하기 위해 스냅샷으로 순회한다.
	const auto snapshot = m_PreUpdateHooks;
	for (const auto& entry : snapshot)
	{
		if (entry.Callback)
			entry.Callback(activeScenes, rawDt, phaseMask, inOutScaledDt);
	}
}

void RuntimeLifecycleHooks::RunShutdown()
{
	auto pending = std::move(m_ShutdownHooks);
	m_ShutdownHooks.clear();
	for (auto it = pending.rbegin(); it != pending.rend(); ++it)
	{
		if (it->Callback)
			it->Callback();
	}
}

void RuntimeLifecycleHooks::Clear()
{
	m_PreUpdateHooks.clear();
	m_ShutdownHooks.clear();
}

END
