#pragma once

#include "Editor_Includes.h"
#include "CameraBuffer.h"

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>

namespace Engine
{
	class Scene;
}

BEGIN(Editor)

class DebugRenderer;

using DebugOverlayHandle = uint64;
inline constexpr DebugOverlayHandle InvalidDebugOverlayHandle = 0;

struct DebugOverlayContext
{
	DebugRenderer& Renderer;
	const ::CameraBuffer& Camera;
	Engine::Scene* ActiveScene = nullptr;
	bool DrawColliders = false;
	bool DrawGameplayGizmos = false;
	bool ShowNavGridOverlay = false;
	bool ShowNavMeshOverlay = false;
};

using DebugOverlayCallback = std::function<void(const DebugOverlayContext&)>;

struct DebugOverlayRegistration
{
	std::string Name;
	int32 Priority = 0;
	DebugOverlayCallback Callback;
};

// 코어 DebugRenderer가 개별 도메인 컴포넌트 헤더를 직접 포함하지 않도록
// 모듈·플러그인이 구/캡슐/라인 기즈모 드로우 콜백을 등록하는 레지스트리.
class DebugOverlayRegistry
{
public:
	static DebugOverlayHandle Register(DebugOverlayRegistration registration);
	static bool Unregister(DebugOverlayHandle handle);
	static void InvokeAll(const DebugOverlayContext& context);
	static std::size_t GetRegisteredCount();
	static bool IsRegistered(std::string_view name);
};

class ScopedDebugOverlayRegistrar final
{
public:
	explicit ScopedDebugOverlayRegistrar(DebugOverlayRegistration registration);
	~ScopedDebugOverlayRegistrar();

	ScopedDebugOverlayRegistrar(const ScopedDebugOverlayRegistrar&) = delete;
	ScopedDebugOverlayRegistrar& operator=(const ScopedDebugOverlayRegistrar&) = delete;

	[[nodiscard]] DebugOverlayHandle GetHandle() const noexcept { return m_Handle; }

private:
	DebugOverlayHandle m_Handle = InvalidDebugOverlayHandle;
};

END
