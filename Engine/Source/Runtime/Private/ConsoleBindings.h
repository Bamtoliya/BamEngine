#pragma once

namespace Engine
{
    class RuntimeLifecycleHooks;

    void RegisterRuntimeConsoleBindings(const void* owner, RuntimeLifecycleHooks& hooks);
    void UnregisterRuntimeConsoleBindings(const void* owner);
}
