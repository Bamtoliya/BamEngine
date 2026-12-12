#include "Engine_Includes.h"
#include "ClientGameRuntime.h"
#include "ReflectionRegistry.h"
#include "RuntimeSettingsManager.h"

#include <filesystem>
#include <initializer_list>
#include <iostream>

namespace
{
    bool Check(bool passed, const char* message)
    {
        if (!passed)
            std::cerr << message << '\n';
        return passed;
    }
}

int main()
{
    namespace fs = std::filesystem;
    using Engine::EResult;
    using Engine::ReflectionRegistry;
    using Engine::RuntimeSettingsManager;

    const auto projectA = fs::absolute("ClientStartupCheck-MissingProject-A");
    const auto projectB = fs::absolute("ClientStartupCheck-MissingProject-B");
    if (!Check(!fs::exists(projectA) && !fs::exists(projectB), "The test project paths must be absent."))
        return 1;

    {
        Client::ClientGameRuntime client;
        client.Free();
        client.Free();
        if (!Check(!ReflectionRegistry::IsCreated() && !RuntimeSettingsManager::IsCreated(),
                "Free before LoadProject must leave startup services absent."))
            return 1;

        for (const auto& project : { projectA, projectB })
        {
            if (!Check(client.LoadProject(project) == EResult::Success, "LoadProject must accept a missing config."))
                return 1;
            if (!Check(ReflectionRegistry::IsCreated() && RuntimeSettingsManager::IsCreated(),
                    "LoadProject must prepare both startup services."))
                return 1;
            if (!Check(client.GetRuntimeSettingsPath() == project / "Config" / "RuntimeSettings.json",
                    "LoadProject must bind the requested project."))
                return 1;

            client.Free();
            client.Free();
            if (!Check(!ReflectionRegistry::IsCreated() && !RuntimeSettingsManager::IsCreated(),
                    "Repeated early Free must release services created by the client."))
                return 1;
        }
    }

    auto* reflection = ReflectionRegistry::Create();
    auto* settings = RuntimeSettingsManager::Create();
    if (!Check(reflection && settings, "Could not prepare externally owned startup services."))
        return 1;

    {
        Client::ClientGameRuntime client;
        client.Free();
        client.Free();
        if (!Check(ReflectionRegistry::IsCreated() && RuntimeSettingsManager::IsCreated(),
                "Free before LoadProject must preserve externally owned startup services."))
            return 1;

        if (!Check(client.LoadProject(projectA) == EResult::Success, "Could not load with existing startup services."))
            return 1;
        client.Free();
        client.Free();
        if (!Check(ReflectionRegistry::IsCreated() && RuntimeSettingsManager::IsCreated(),
                "Free must preserve externally owned startup services."))
            return 1;
    }

    if (!Check(ReflectionRegistry::IsCreated() && RuntimeSettingsManager::IsCreated() &&
            &ReflectionRegistry::Get() == reflection && &RuntimeSettingsManager::Get() == settings,
            "Client destruction must preserve the original startup services."))
        return 1;

    RuntimeSettingsManager::Destroy();
    ReflectionRegistry::Destroy();
    return 0;
}
