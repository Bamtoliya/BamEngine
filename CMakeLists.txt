cmake_minimum_required(VERSION 3.21)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS ON)

option(CMAKE_UNITY_BUILD "Enable Unity Build" ON)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

if(POLICY CMP0141)
  cmake_policy(SET CMP0141 NEW)
  set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT
      "$<IF:$<AND:$<C_COMPILER_ID:MSVC>,$<CXX_COMPILER_ID:MSVC>>,$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>,$<$<CONFIG:Debug,RelWithDebInfo>:ProgramDatabase>>")
endif()

project(BamEngine)

# vcpkg manifest 설치 경로 자동 감지 및 CMAKE_PREFIX_PATH 폴백 보강
if(EXISTS "${CMAKE_BINARY_DIR}/vcpkg_installed/x64-windows")
    list(APPEND CMAKE_PREFIX_PATH "${CMAKE_BINARY_DIR}/vcpkg_installed/x64-windows")
endif()

include(CTest)
option(BAMENGINE_BUILD_REFLECTION_CHECK "Build engine and editor reflection integration checks" OFF)
option(BAMENGINE_SHIPPING "Build shipping configuration with editor/debug checks stripped" OFF)
option(BAM_ENABLE_QT_EDITOR "Enable experimental Qt6 editor" OFF)
if(EMSCRIPTEN OR BAMENGINE_SHIPPING)
    set(_bamengine_with_editor_default OFF)
else()
    set(_bamengine_with_editor_default ON)
endif()
option(BAMENGINE_WITH_EDITOR "Build with editor support and editor-only engine APIs" ${_bamengine_with_editor_default})

if(EMSCRIPTEN AND BAMENGINE_WITH_EDITOR)
    message(FATAL_ERROR "BAMENGINE_WITH_EDITOR is not supported by the Emscripten build.")
endif()
if(EMSCRIPTEN AND BAMENGINE_BUILD_REFLECTION_CHECK)
    message(FATAL_ERROR "BAMENGINE_BUILD_REFLECTION_CHECK is not supported by the Emscripten build.")
endif()
if(BAMENGINE_SHIPPING AND BAMENGINE_WITH_EDITOR)
    message(FATAL_ERROR "BAMENGINE_SHIPPING requires BAMENGINE_WITH_EDITOR=OFF.")
endif()
if(BAMENGINE_SHIPPING AND BAMENGINE_BUILD_REFLECTION_CHECK)
    message(FATAL_ERROR "BAMENGINE_BUILD_REFLECTION_CHECK is not supported when BAMENGINE_SHIPPING=ON.")
endif()

if(BAMENGINE_SHIPPING)
    add_compile_definitions(BAM_SHIPPING=1)
else()
    add_compile_definitions(BAM_SHIPPING=0)
endif()

set_property(GLOBAL PROPERTY USE_FOLDERS ON)

add_subdirectory(Projects/Reflection)
add_subdirectory(Projects/Archive)

if(BAMENGINE_BUILD_REFLECTION_CHECK)
    set(REFLECTION_ARCHIVE_BUILD_TESTS ON)
endif()
if(NOT TARGET ReflectionArchive::Adapter)
    add_subdirectory(Projects/ReflectionArchive)
endif()

if(EMSCRIPTEN)
    if(REFLECTION_BUILD_GENERATOR)
        message(FATAL_ERROR "Build ReflectionGenerator with a host toolchain and set REFLECTION_BUILD_GENERATOR=OFF for Emscripten.")
    endif()
    if(NOT REFLECTION_GENERATOR_EXECUTABLE OR NOT EXISTS "${REFLECTION_GENERATOR_EXECUTABLE}")
        message(FATAL_ERROR "Set REFLECTION_GENERATOR_EXECUTABLE to an existing host-native reflection generator.")
    endif()
    if(NOT REFLECTION_CLANG_RESOURCE_DIR OR NOT EXISTS "${REFLECTION_CLANG_RESOURCE_DIR}/include/stddef.h")
        message(FATAL_ERROR "Set REFLECTION_CLANG_RESOURCE_DIR to the host Clang resource directory.")
    endif()
endif()

add_subdirectory(Engine)

if(NOT EMSCRIPTEN)
    add_subdirectory(Tools/Converters/ModelConverter)
    add_subdirectory(Tools/Converters/TextureConverter)
    add_subdirectory(Tools/AssetWorker)
    add_subdirectory(Tools/BamTool)

    if(BAMENGINE_WITH_EDITOR)
        add_subdirectory(Editor)
    endif()
    add_subdirectory(Projects/Plugins/GameplayScore)
    add_subdirectory(Projects/GameModule)
    add_subdirectory(Client)
endif()
