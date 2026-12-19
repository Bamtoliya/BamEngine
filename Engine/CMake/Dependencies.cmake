# --- CMake/Dependencies.cmake ---

find_package(fmt CONFIG REQUIRED)
find_package(SDL3 CONFIG REQUIRED)
find_package(glm CONFIG REQUIRED)
find_package(EnTT CONFIG REQUIRED)
find_package(stb REQUIRED)
find_package(lz4 CONFIG REQUIRED)

if(NOT EMSCRIPTEN)
    find_package(spirv_cross_core CONFIG REQUIRED)
    find_package(spirv_cross_glsl CONFIG REQUIRED)
    find_package(spirv_cross_hlsl CONFIG REQUIRED)
    find_package(spirv_cross_msl CONFIG REQUIRED)
    find_package(spirv_cross_cpp CONFIG REQUIRED)
    find_package(spirv_cross_reflect CONFIG REQUIRED)
    find_package(spirv_cross_c CONFIG REQUIRED)
    find_package(Lua REQUIRED)
    find_package(Vulkan REQUIRED)
    find_package(enkiTS CONFIG REQUIRED)
    find_package(Jolt CONFIG REQUIRED)
    find_package(box2d CONFIG REQUIRED)
endif()

if(WIN32)
    find_package(directx-headers CONFIG REQUIRED)
endif()

find_path(CPPCODEC_INCLUDE_DIRS "cppcodec/base64_rfc4648.hpp" REQUIRED)
