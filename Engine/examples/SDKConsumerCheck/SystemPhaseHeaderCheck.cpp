#include "SystemPhase.h"

static_assert(static_cast<Engine::uint8>(Engine::ESystemPhase::Gameplay) == 1);
static_assert(static_cast<Engine::uint8>(Engine::ESystemPhase::Presentation) == 2);
static_assert(static_cast<Engine::uint8>(Engine::ESystemPhase::All) == 3);
