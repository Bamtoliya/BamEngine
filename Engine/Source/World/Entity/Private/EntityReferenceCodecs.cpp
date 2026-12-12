#include "EntityReferenceCodecs.h"
#include "EntityIdRemapContext.h"
#include "ResourceReference.h"
#include "SceneEntityReference.h"
#include <archive/ArchiveInterface.h>
#include <reflection_archive/PropertyArchiveCodecs.h>
#include <cstdint>
#include <string_view>

namespace Engine
{
    namespace
    {
        thread_local const EntityIdRemapContext* activeRemap = nullptr;

        const EntityIdRemapContext* ResolveEntityRemap(const archive::IArchive& ar)
        {
            if (const auto* context = ar.GetWriteContext<EntityIdRemapContext>())
                return context;
            return activeRemap;
        }
    }

    void EntityIdRemapContext::SetActiveContext(const EntityIdRemapContext* context) noexcept
    {
        activeRemap = context;
    }

    const EntityIdRemapContext* EntityIdRemapContext::GetActiveContext() noexcept
    {
        return activeRemap;
    }

    bool RegisterEntityReferenceCodecs(archive_reflection::PropertyCodecs& codecs)
    {
        return codecs.Register<SceneEntityReference>(
            [](archive::IArchive& ar, std::string_view key, const SceneEntityReference& value)
            {
                const auto* context = ar.GetWriteContext<ResourceReferenceArchiveContext>();
                if (!context || !context->WritingPrefab) return ar.Write(key, value.PersistentId);
                // 프리팹과 클립보드에는 서브트리 안의 참조만 로컬 ID로 저장한다.
                const auto* remap = EntityIdRemapContext::GetActiveContext();
                std::uint64_t localId = 0;
                if (remap && remap->PersistentIdToLocalId)
                {
                    const auto it = remap->PersistentIdToLocalId->find(value.PersistentId);
                    if (it != remap->PersistentIdToLocalId->end()) localId = it->second;
                }
                return ar.Write(key, localId);
            },
            [](const archive::IArchive& ar, std::string_view key, SceneEntityReference& value)
            {
                return ar.Read(key, value.PersistentId);
            }) &&
            codecs.Register<entt::entity>(
                [](archive::IArchive& ar, std::string_view key, const entt::entity& value) -> archive::ArchiveResult
                {
                    const auto* remapCtx = ResolveEntityRemap(ar);

                    if (remapCtx != nullptr && remapCtx->EntityToPersistentId != nullptr)
                    {
                        if (value == entt::null)
                            return ar.Write(key, std::uint64_t{ 0 });

                        const auto it = remapCtx->EntityToPersistentId->find(value);
                        if (it != remapCtx->EntityToPersistentId->end())
                            return ar.Write(key, it->second);

                        // 서브트리 밖의 참조는 저장하지 않는다.
                        return ar.Write(key, std::uint64_t{ 0 });
                    }

                    return ar.Write(key, static_cast<std::uint32_t>(value));
                },
                [](const archive::IArchive& ar, std::string_view key, entt::entity& value) -> archive::ArchiveResult
                {
                    const auto* remapCtx = ResolveEntityRemap(ar);

                    if (remapCtx != nullptr && remapCtx->PersistentIdToEntity != nullptr)
                    {
                        std::uint64_t id = 0;
                        auto result = ar.Read(key, id);
                        if (!result)
                        {
                            std::uint32_t legacyId = 0;
                            result = ar.Read(key, legacyId);
                            if (!result) return result;
                            id = static_cast<std::uint64_t>(legacyId);
                        }

                        if (id == 0 || id == static_cast<std::uint64_t>(static_cast<std::uint32_t>(entt::null)))
                        {
                            value = entt::null;
                            return {};
                        }

                        const auto it = remapCtx->PersistentIdToEntity->find(id);
                        if (it != remapCtx->PersistentIdToEntity->end())
                        {
                            value = it->second;
                        }
                        else
                        {
                            value = entt::null;
                        }
                        return {};
                    }

                    std::uint32_t id = static_cast<std::uint32_t>(entt::null);
                    const auto result = ar.Read(key, id);
                    if (result)
                    {
                        value = static_cast<entt::entity>(id);
                    }
                    return result;
                });
    }
}
