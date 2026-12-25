#pragma once

#if !defined(BAM_ENGINE_INTERNAL_RHI_HEADERS)
#error "RHIs.h is an internal Engine header; external code must depend on RHI.h only."
#elif !defined(__EMSCRIPTEN__)
#include "SDLGPURHI.h"
#include "VulkanRHI.h"
#include "MetalRHI.h"
#if defined(_WIN32)
#include "DirectX12RHI.h"
#endif
#endif