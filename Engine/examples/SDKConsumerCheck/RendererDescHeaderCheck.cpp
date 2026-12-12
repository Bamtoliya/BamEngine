#include "RendererDesc.h"

static_assert(Engine::RendererDesc{}.rhiType == Engine::ERHIType::Unknown);
static_assert(Engine::RendererDesc{}.rhiDesc == nullptr);
