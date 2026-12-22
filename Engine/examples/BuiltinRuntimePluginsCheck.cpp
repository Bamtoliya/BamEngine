#include "RuntimePluginManager.h"
#include "RuntimePluginManifest.h"
#include "ReflectionRegistry.h"
#include "RuntimeSystemRegistry.h"
#include "LocalizationCatalogRegistry.h"

#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

namespace
{
    int Fail(const std::string& message)
    {
        std::cerr << "[BuiltinRuntimePluginsCheck] FAIL: " << message << std::endl;
        return 1;
    }
}

int main(int argc, char** argv)
{
    struct ReflectionScope
    {
        ~ReflectionScope()
        {
            Engine::RuntimePluginManager::Get().UnloadAllPlugins(nullptr);
            Engine::ReflectionRegistry::Destroy();
        }
    } reflectionScope;

    if (Engine::ReflectionRegistry::Create() == nullptr)
        return Fail("Failed to initialize ReflectionRegistry.");

    std::filesystem::path builtinPluginsRoot;
    if (argc >= 2 && argv[1] != nullptr && argv[1][0] != '\0')
        builtinPluginsRoot = argv[1];
    else
        builtinPluginsRoot = std::filesystem::current_path() / "BuiltinPlugins";

    std::error_code ec;
    if (!std::filesystem::is_directory(builtinPluginsRoot, ec))
        return Fail("BuiltinPlugins directory not found: " + builtinPluginsRoot.string());

    std::vector<Engine::RuntimePluginManifest> discovered;
    std::vector<std::string> warnings;
    Engine::RuntimePluginManager::DiscoverPlugins({ builtinPluginsRoot }, discovered, &warnings);

    std::vector<std::string> expectedIds;
#if BAM_WITH_AVATAR_MODULE
    expectedIds.push_back("com.bam.avatar");
#endif
#if BAM_WITH_GAMEPLAY_PACK
    expectedIds.push_back("com.bam.gameplay");
#endif

    if (expectedIds.empty())
    {
        std::cout << "[BuiltinRuntimePluginsCheck] PASS: no optional built-in plugins enabled in this build." << std::endl;
        return 0;
    }

    for (const auto& expectedId : expectedIds)
    {
        bool found = false;
        for (const auto& manifest : discovered)
        {
            if (manifest.Id == expectedId && manifest.HasRuntimeModules())
            {
                found = true;
                break;
            }
        }
        if (!found)
            return Fail("Expected built-in runtime plugin was not discovered: " + expectedId);
    }

    auto& manager = Engine::RuntimePluginManager::Get();
    const auto summary = manager.LoadEnabledPlugins({}, expectedIds, { builtinPluginsRoot });
    if (!summary.MissingPluginIds.empty() || !summary.FailedPluginErrors.empty())
        return Fail("Failed to load built-in runtime plugins.");
    if (summary.LoadedPluginIds.size() != expectedIds.size())
        return Fail("Loaded built-in plugin count mismatch.");

#if BAM_WITH_AVATAR_MODULE
    if (!manager.IsPluginLoaded("com.bam.avatar"))
        return Fail("com.bam.avatar is not marked loaded.");
    if (!Engine::RuntimeSystemRegistry::IsRegistered("BamAvatar::RuntimePluginHook"))
        return Fail("BamAvatar::RuntimePluginHook was not registered on load.");
    if (!Engine::LocalizationCatalogRegistry::IsRegistered(L"Plugin://BamAvatar/Localization/avatar.json"))
        return Fail("BamAvatar localization catalog was not registered on load.");
#endif

#if BAM_WITH_GAMEPLAY_PACK
    if (!manager.IsPluginLoaded("com.bam.gameplay"))
        return Fail("com.bam.gameplay is not marked loaded.");
    if (!Engine::RuntimeSystemRegistry::IsRegistered("BamGameplay::RuntimePluginHook"))
        return Fail("BamGameplay::RuntimePluginHook was not registered on load.");
    if (!Engine::LocalizationCatalogRegistry::IsRegistered(L"Plugin://BamGameplay/Localization/gameplay.json"))
        return Fail("BamGameplay localization catalog was not registered on load.");
#endif

    manager.UnloadAllPlugins(nullptr);
    if (manager.GetLoadedPluginCount() != 0)
        return Fail("UnloadAllPlugins did not unload all built-in plugins.");

#if BAM_WITH_AVATAR_MODULE
    if (Engine::RuntimeSystemRegistry::IsRegistered("BamAvatar::RuntimePluginHook"))
        return Fail("BamAvatar::RuntimePluginHook leaked after unload.");
    if (Engine::LocalizationCatalogRegistry::IsRegistered(L"Plugin://BamAvatar/Localization/avatar.json"))
        return Fail("BamAvatar localization catalog leaked after unload.");
#endif

#if BAM_WITH_GAMEPLAY_PACK
    if (Engine::RuntimeSystemRegistry::IsRegistered("BamGameplay::RuntimePluginHook"))
        return Fail("BamGameplay::RuntimePluginHook leaked after unload.");
    if (Engine::LocalizationCatalogRegistry::IsRegistered(L"Plugin://BamGameplay/Localization/gameplay.json"))
        return Fail("BamGameplay localization catalog leaked after unload.");
#endif

    std::cout << "[BuiltinRuntimePluginsCheck] PASS: discovered, loaded, verified, and cleanly unloaded "
              << expectedIds.size() << " built-in runtime plugin(s)." << std::endl;
    return 0;
}
