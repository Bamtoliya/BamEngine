#include "Renderer.h"

// Include Windows RPC declarations after the public header to catch byte name collisions.
#if defined(_WIN32)
#include <dxgi1_6.h>
#endif

#include <type_traits>
#include <utility>

static_assert(std::is_same_v<decltype(Engine::ViewportCameraInfo::uiCanvas), entt::entity>);
static_assert(std::is_same_v<decltype(std::declval<const Engine::Renderer&>().GetRHI()), Engine::RHI*>);
