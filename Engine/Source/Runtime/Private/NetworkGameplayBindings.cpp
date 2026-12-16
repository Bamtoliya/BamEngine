#if !defined(__EMSCRIPTEN__)
#include "NetworkSystem.h"
#ifndef BAM_WITH_GAMEPLAY_PACK
#define BAM_WITH_GAMEPLAY_PACK 1
#endif
#if BAM_WITH_GAMEPLAY_PACK
#include "HealthComponent.h"
#endif
#include <cmath>
#include <memory>
#include <unordered_map>

BEGIN(Engine)

void NetworkSystem::RegisterBuiltinComponentReplicators()
{
#if BAM_WITH_GAMEPLAY_PACK
    struct HealthSnapshot
    {
        f32 maxHealth = 100.0f;
        f32 currentHealth = 100.0f;
        bool invulnerable = false;
        bool isDead = false;
    };
    auto healthCache = std::make_shared<std::unordered_map<Network::NetId, HealthSnapshot>>();

    Network::ComponentReplicationHandler healthHandler;
    healthHandler.typeName = "HealthComponent";
    healthHandler.typeHash = Network::HashComponentTypeName(healthHandler.typeName);
    healthHandler.writeDelta = [healthCache](entt::registry& reg, entt::entity entity, Network::NetId netId, Network::PacketWriter& writer) -> bool {
        const auto* hp = reg.try_get<HealthComponent>(entity);
        if (!hp) return false;

        const auto it = healthCache->find(netId);
        const bool first = (it == healthCache->end());
        std::uint8_t dirtyMask = 0;
        if (first || std::fabs(hp->maxHealth - it->second.maxHealth) > 1e-4f) dirtyMask |= 1u;
        if (first || std::fabs(hp->currentHealth - it->second.currentHealth) > 1e-4f) dirtyMask |= 2u;
        if (first || hp->invulnerable != it->second.invulnerable) dirtyMask |= 4u;
        if (first || hp->isDead != it->second.isDead) dirtyMask |= 8u;
        if (dirtyMask == 0) return false;

        writer.Write<std::uint8_t>(dirtyMask);
        if (dirtyMask & 1u) writer.Write<f32>(hp->maxHealth);
        if (dirtyMask & 2u) writer.Write<f32>(hp->currentHealth);
        if (dirtyMask & 4u) writer.Write<std::uint8_t>(hp->invulnerable ? 1 : 0);
        if (dirtyMask & 8u) writer.Write<std::uint8_t>(hp->isDead ? 1 : 0);

        (*healthCache)[netId] = { hp->maxHealth, hp->currentHealth, hp->invulnerable, hp->isDead };
        return true;
    };
    healthHandler.readDelta = [](entt::registry& reg, entt::entity entity, Network::PacketReader& reader) -> bool {
        std::uint8_t dirtyMask = 0;
        if (!reader.Read<std::uint8_t>(dirtyMask)) return false;

        auto& hp = reg.get_or_emplace<HealthComponent>(entity);
        if (dirtyMask & 1u) { if (!reader.Read<f32>(hp.maxHealth)) return false; }
        if (dirtyMask & 2u) { if (!reader.Read<f32>(hp.currentHealth)) return false; }
        if (dirtyMask & 4u) { std::uint8_t v = 0; if (!reader.Read<std::uint8_t>(v)) return false; hp.invulnerable = (v != 0); }
        if (dirtyMask & 8u) { std::uint8_t v = 0; if (!reader.Read<std::uint8_t>(v)) return false; hp.isDead = (v != 0); }
        return true;
    };
    healthHandler.clearCache = [healthCache](Network::NetId netId) { healthCache->erase(netId); };

    m_ComponentReplicator.RegisterHandler(std::move(healthHandler));
#endif
}

END
#endif
