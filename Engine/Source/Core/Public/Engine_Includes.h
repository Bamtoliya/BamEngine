#pragma once

#if defined(_WIN32) && !defined(__EMSCRIPTEN__)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <shobjidl.h>
#include <shellapi.h> 
#endif

#pragma warning(push)
#pragma warning(disable: 4251) 

#pragma region C++ Headers
#include <iostream>
#include <algorithm>
#include <functional>

#include <string>
#include <string_view>
#include <span>
#include <array>
#include <vector>
#include <stack>
#include <queue>
#include <deque>
#include <map>
#include <unordered_map>
#include <set>
#include <unordered_set>

#include <filesystem>
#include <typeindex>
#include <fstream>
#include <sstream>
#include <any>

#include <future>
#include <thread>
#include <atomic>
#include <variant>
#include <mutex>
#include <shared_mutex>

#include <cstddef>
#include <type_traits>
#include <memory>

#include <random>
#include <chrono>
#include <cstdint>
#include <source_location>
#include <stdexcept>
#include <utility>

#include <cctype>
#include <cmath>
#include <iomanip>
#include <iterator>
#include <limits>
#include <locale>
#include <optional>

#include <cstring>
#include <cfloat>

#include <cstdlib>
#include <cwctype>
#include <exception>
#include <ctime>
#include <new>

#include <system_error>
#include <charconv>

#include <tuple>

#pragma endregion

#pragma region ThirdParty Library
// 2. Third Party Library (변경 빈도가 가장 낮음)
// fmt
#include <fmt/core.h>
#include <fmt/color.h>

// SDL3
#include <SDL3/SDL.h>

// GLM
#ifndef GLM_FORCE_DEPTH_ZERO_TO_ONE
#define GLM_FORCE_DEPTH_ZERO_TO_ONE
#endif

#ifndef GLM_FORCE_LEFT_HANDED
#define GLM_FORCE_LEFT_HANDED
#endif

#ifndef GLM_ENABLE_EXPERIMENTAL
#define GLM_ENABLE_EXPERIMENTAL
#endif
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtx/matrix_decompose.hpp>
#include <glm/gtx/quaternion.hpp>
using namespace glm;

#if defined(BAM_ENGINE_INTERNAL_RHI_HEADERS)
// Vulkan
#if !defined(__EMSCRIPTEN__)
#include <vulkan/vulkan.h>
#endif

// DirectX 12
#if defined(_WIN32) && !defined(__EMSCRIPTEN__)
#include <directx/d3d12.h>
#include <dxgi1_6.h>
#include <wrl.h>
using Microsoft::WRL::ComPtr;
#include <directx/d3dx12.h>
#endif
#endif

// Glaze
#include <glaze/glaze.hpp>

//EnTT
#include <entt/entt.hpp>

#pragma endregion

#pragma region BamEngineHeader
#include "Engine_API.h"
#include "Types.h"
#include "Result.h"
#include "Macro.h"
#include "Unicode.h"
#include "Functions.h"
#include "Delegate.h"
#include "EnumBit.h"
#include "Handle.h"
#include "Logger.h"
#include "PlatformPath.h"
#pragma endregion
using namespace Engine;

// Legacy unqualified names used by Engine and Editor implementations. Keep std::byte out of global lookup.
namespace filesystem = std::filesystem;
using std::array, std::atomic, std::deque, std::error_code, std::function, std::map, std::numeric_limits;
using std::pair, std::set, std::shared_lock, std::span, std::unique_lock, std::unordered_map, std::variant, std::vector;

#if defined(_DEBUG) && defined(_WIN32) && !defined(__EMSCRIPTEN__)
#define _CRTDBG_MAP_ALLOC
#include <stdlib.h>
#include <crtdbg.h>

#ifndef DBG_NEW 
#define DBG_NEW new ( _NORMAL_BLOCK , __FILE__ , __LINE__ ) 
#endif

#endif