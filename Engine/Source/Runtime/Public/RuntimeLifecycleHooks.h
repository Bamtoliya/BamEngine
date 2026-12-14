#pragma once

#include "Engine_API.h"
#include "Macro.h"
#include "Types.h"
#include <functional>
#include <vector>

BEGIN(Engine)

class Scene;

using RuntimeHookHandle = uint64;
inline constexpr RuntimeHookHandle InvalidRuntimeHookHandle = 0;

using RuntimePreUpdateHook = std::function<void(const std::vector<Scene*>& activeScenes, f32 rawDt, uint8 phaseMask, f32& inOutScaledDt)>;
using RuntimeShutdownHook = std::function<void()>;

// Runtime의 프레임 사전 갱신 및 종료 정리 훅 레지스트리.
// 도메인 기능(전투 시간, 날씨/젖음, 세션 정리 등)을 Runtime 핵심 오케스트레이션에서 분리한다.
class ENGINE_API RuntimeLifecycleHooks
{
public:
	RuntimeHookHandle RegisterPreUpdate(RuntimePreUpdateHook hook);
	bool UnregisterPreUpdate(RuntimeHookHandle handle);

	RuntimeHookHandle RegisterShutdown(RuntimeShutdownHook hook);
	bool UnregisterShutdown(RuntimeHookHandle handle);

	void RunPreUpdate(const std::vector<Scene*>& activeScenes, f32 rawDt, uint8 phaseMask, f32& inOutScaledDt) const;
	// 종료 훅은 등록의 역순(LIFO)으로 실행한 뒤 목록을 비운다.
	void RunShutdown();
	void Clear();

	[[nodiscard]] std::size_t GetPreUpdateHookCount() const noexcept { return m_PreUpdateHooks.size(); }
	[[nodiscard]] std::size_t GetShutdownHookCount() const noexcept { return m_ShutdownHooks.size(); }

private:
	struct PreUpdateEntry
	{
		RuntimeHookHandle Handle = InvalidRuntimeHookHandle;
		RuntimePreUpdateHook Callback;
	};

	struct ShutdownEntry
	{
		RuntimeHookHandle Handle = InvalidRuntimeHookHandle;
		RuntimeShutdownHook Callback;
	};

	RuntimeHookHandle m_NextHandle = 1;
	std::vector<PreUpdateEntry> m_PreUpdateHooks;
	std::vector<ShutdownEntry> m_ShutdownHooks;
};

END
