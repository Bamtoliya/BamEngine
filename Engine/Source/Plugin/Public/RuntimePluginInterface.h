#pragma once

#include "Macro.h"
#include "Types.h"

#include <filesystem>
#include <string>

#ifndef BAM_EDITOR
#define BAM_EDITOR 0
#endif

#ifndef BAM_SHIPPING
#define BAM_SHIPPING 0
#endif

#ifndef _ITERATOR_DEBUG_LEVEL
#define _ITERATOR_DEBUG_LEVEL 0
#endif

#define BAM_PLUGIN_STR_INNER(x) #x
#define BAM_PLUGIN_STR(x) BAM_PLUGIN_STR_INNER(x)

#if defined(_WIN32)
#define BAM_RUNTIME_PLUGIN_EXPORT __declspec(dllexport)
#else
#define BAM_RUNTIME_PLUGIN_EXPORT __attribute__((visibility("default")))
#endif

BEGIN(Engine)

inline constexpr uint32 RuntimePluginApiVersion = 1;

#if defined(_MSC_VER)
#if defined(_DEBUG)
inline constexpr const char* RuntimePluginSdkCompatibility =
    "bam-runtime-plugin-v1-win64-msvc-" BAM_PLUGIN_STR(_MSC_FULL_VER)
    "-debug-editor-" BAM_PLUGIN_STR(BAM_EDITOR)
    "-shipping-" BAM_PLUGIN_STR(BAM_SHIPPING)
    "-iterator-" BAM_PLUGIN_STR(_ITERATOR_DEBUG_LEVEL);
#else
inline constexpr const char* RuntimePluginSdkCompatibility =
    "bam-runtime-plugin-v1-win64-msvc-" BAM_PLUGIN_STR(_MSC_FULL_VER)
    "-release-editor-" BAM_PLUGIN_STR(BAM_EDITOR)
    "-shipping-" BAM_PLUGIN_STR(BAM_SHIPPING)
    "-iterator-" BAM_PLUGIN_STR(_ITERATOR_DEBUG_LEVEL);
#endif
#else
inline constexpr const char* RuntimePluginSdkCompatibility =
    "bam-runtime-plugin-v1-generic-editor-" BAM_PLUGIN_STR(BAM_EDITOR)
    "-shipping-" BAM_PLUGIN_STR(BAM_SHIPPING);
#endif

struct RuntimePluginContext
{
    std::string PluginId;
    std::filesystem::path PluginRoot;
    std::filesystem::path ContentRoot;
    std::filesystem::path ProjectRoot;
    bool IsEditorHost = (BAM_EDITOR != 0);
};

// 엔진 런타임 플러그인 DLL이 구현하는 표준 수명 주기 인터페이스.
class IRuntimePlugin
{
public:
    virtual ~IRuntimePlugin() = default;

    // 플러그인의 고유 ID(plugin.json의 id와 일치 권장).
    [[nodiscard]] virtual const char* GetPluginId() const = 0;

    // DLL 로드 및 ABI 검증 통과 후 호출. 컴포넌트/시스템/번역 카탈로그 등록을 수행한다.
    // false 반환 시 RuntimePluginManager가 등록을 롤백하고 DLL을 언로드한다.
    virtual bool OnLoad(const RuntimePluginContext& context) = 0;

    // DLL 언로드 직전 호출. 플러그인이 생성한 리소스·시스템·훅을 정리한다.
    virtual void OnUnload() = 0;
};

using GetRuntimePluginApiVersionFunc = uint32 (*)();
using GetRuntimePluginSdkCompatibilityFunc = const char* (*)();
using CreateRuntimePluginFunc = IRuntimePlugin* (*)();
using DestroyRuntimePluginFunc = void (*)(IRuntimePlugin*);

END

#define IMPLEMENT_RUNTIME_PLUGIN(PluginClass)                                                              \
    extern "C"                                                                                             \
    {                                                                                                      \
        BAM_RUNTIME_PLUGIN_EXPORT Engine::uint32 BamGetRuntimePluginApiVersion()                           \
        {                                                                                                  \
            return Engine::RuntimePluginApiVersion;                                                        \
        }                                                                                                  \
        BAM_RUNTIME_PLUGIN_EXPORT const char* BamGetRuntimePluginSdkCompatibility()                        \
        {                                                                                                  \
            return Engine::RuntimePluginSdkCompatibility;                                                  \
        }                                                                                                  \
        BAM_RUNTIME_PLUGIN_EXPORT Engine::IRuntimePlugin* BamCreateRuntimePlugin()                         \
        {                                                                                                  \
            return new PluginClass();                                                                      \
        }                                                                                                  \
        BAM_RUNTIME_PLUGIN_EXPORT void BamDestroyRuntimePlugin(Engine::IRuntimePlugin* plugin)             \
        {                                                                                                  \
            delete plugin;                                                                                 \
        }                                                                                                  \
    }
