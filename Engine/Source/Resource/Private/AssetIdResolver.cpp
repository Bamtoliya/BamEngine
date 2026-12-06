#include "AssetIdResolver.h"

#include <atomic>

namespace Engine
{
    namespace
    {
        std::atomic<IAssetIdResolver*> g_Resolver{ nullptr };
    }

    void SetAssetIdResolver(IAssetIdResolver* resolver) noexcept
    {
        g_Resolver.store(resolver, std::memory_order_release);
    }

    IAssetIdResolver* GetAssetIdResolver() noexcept
    {
        return g_Resolver.load(std::memory_order_acquire);
    }
}
