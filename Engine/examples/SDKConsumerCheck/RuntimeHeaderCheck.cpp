#include "Runtime.h"

#include <type_traits>

static_assert(std::is_same_v<decltype(Engine::RUNTIMEDESC::RendererDesc), Engine::RendererDesc>);
static_assert(static_cast<Engine::uint8>(Engine::ESystemPhase::All) == 3);
