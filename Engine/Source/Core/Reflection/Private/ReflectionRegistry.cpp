#include "ReflectionRegistry.h"
#include "BamEngine.gen.h"
#include "WorldComponents.h"
#include "Resources.h"
#include "RenderComponents.h"
#include "LandscapeComponent.h"
#include "WaterBodyComponent.h"
#include "PhysicsComponent.h"
#include "TransformSystem.h"
#include "NavMeshLinkComponent.h"
#include "UIComponents.h"
#include "Adapters/GlmArchiveAdapter.h"
#include "ResourceHandleArchiveAdapter.h"
#include "SceneEntityReference.h"
#include "EntityIdRemapContext.h"
#include "GraphValueArchiveAdapter.h"
#include "BlendTree1D.h"

#include <reflection_archive/ReflectionArchiveAdapter.h>
#include <entt/core/type_info.hpp>
#include <entt/entity/component.hpp>
#include <sstream>
#include <type_traits>


namespace
{
    template<typename T>
    struct IsResourceHandle : std::false_type {};

    template<typename T>
    struct IsResourceHandle<Engine::ResourceHandle<T>> : std::true_type {};

    template<typename T>
    bool AddComponentValue(entt::registry& world, entt::entity entity)
    {
        world.emplace<T>(entity);
        return true;
    }

    template<typename T>
    bool AddSpatialComponent(entt::registry& world, entt::entity entity)
    {
        static_cast<void>(world.get_or_emplace<Engine::TransformComponent>(entity));
        static_cast<void>(world.get_or_emplace<Engine::WorldTransformComponent>(entity));
        static_cast<void>(world.get_or_emplace<Engine::FlagComponent>(entity));
        static_cast<void>(world.get_or_emplace<T>(entity));
        if (!world.ctx().contains<Engine::DeferredComponentTransformUpdate>())
            Engine::TransformSystem::UpdateHierarchy(world);
        return true;
    }

    template<typename T, typename World>
    reflection::ObjectView ComponentObject(World& world, entt::entity entity)
    {
        if constexpr (entt::component_traits<T>::page_size != 0)
        {
            const auto* storage = world.storage(entt::type_hash<T>::value());
            const auto& expected = entt::type_id<T>();
            if (world.valid(entity) && storage != nullptr && storage->contains(entity) &&
                storage->info().hash() == expected.hash() && storage->info().name() == expected.name())
            {
                if (auto* value = world.template try_get<T>(entity))
                    return reflection::ObjectView::From(*value);
            }
        }
        return {};
    }

    template<typename T>
    bool ValidateComponent(T& value)
    {
        if constexpr (std::is_same_v<T, Engine::TransformComponent>)
        {
            return value.HasValidAbsoluteFlags() && value.SetLocalPosition(value.position) && value.SetLocalScale(value.scale) &&
                value.RestoreLocalRotation(value.rotation, value.eulerRotation);
        }
        else if constexpr (std::is_same_v<T, Engine::ColliderComponent> || std::is_same_v<T, Engine::Collider2DComponent>)
        {
            return value.SetOffset(value.GetOffset()) && value.SetSettings(value.GetSettings()) &&
                value.SetShape(value.GetShape());
        }
        else if constexpr (requires { value.InvalidateCache(); })
        {
            value.InvalidateCache();
        }
        return true;
    }

    template<typename Variant>
    archive::ArchiveResult WriteShapeVariant(archive::IArchive& ar, std::string_view key, const Variant& value,
        const reflection::Registry& registry, const archive_reflection::PropertyCodecs& codecs)
    {
        return ar.WriteObject(key, value, [&](archive::IArchive& object, const Variant& current) -> archive::ArchiveResult
        {
            return std::visit([&](const auto& alt) -> archive::ArchiveResult
            {
                using Alt = std::decay_t<decltype(alt)>;
                if (!alt.HasValidParameters())
                    return { archive::ArchiveErrorCode::InvalidValue, std::string(key) };
                const auto* type = registry.FindType<Alt>();
                if (type == nullptr)
                    return { archive::ArchiveErrorCode::UnsupportedType, std::string(key) };
                auto res = object.Write("ShapeType", static_cast<uint8>(Alt::Type));
                if (res) res = archive_reflection::WriteObject(object, "ShapeData", *type,
                    reflection::ObjectView::From(alt), &registry, &codecs);
                return res;
            }, current);
        });
    }

    template<typename Alt, typename Variant>
    bool TryReadShapeAlternative(archive::IArchive& object, uint8 shapeType, Variant& candidate,
        const reflection::Registry& registry, const archive_reflection::PropertyCodecs& codecs, archive::ArchiveResult& result)
    {
        if (shapeType != static_cast<uint8>(Alt::Type))
            return false;
        const auto* type = registry.FindType<Alt>();
        if (type == nullptr)
        {
            result = { archive::ArchiveErrorCode::UnsupportedType, "ShapeData" };
            return true;
        }
        Alt alt{};
        result = archive_reflection::ReadObject(object, "ShapeData", *type, alt, &registry, &codecs);
        if (result && !alt.HasValidParameters())
            result = { archive::ArchiveErrorCode::InvalidValue, "ShapeData" };
        if (result)
            candidate = std::move(alt);
        return true;
    }

    template<typename Variant, typename... Alts>
    archive::ArchiveResult ReadShapeVariant(const archive::IArchive& ar, std::string_view key, Variant& value,
        const reflection::Registry& registry, const archive_reflection::PropertyCodecs& codecs)
    {
        Variant candidate = value;
        const auto result = ar.ReadObject(key, candidate, [&](archive::IArchive& object, Variant& target) -> archive::ArchiveResult
        {
            uint8 shapeType = 0;
            auto res = object.Read("ShapeType", shapeType);
            if (!res) return res;
            if ((TryReadShapeAlternative<Alts>(object, shapeType, target, registry, codecs, res) || ...))
                return res;
            return { archive::ArchiveErrorCode::InvalidValue, "ShapeType" };
        });
        if (result) value = std::move(candidate);
        return result;
    }

    template<typename T>
    archive::ArchiveResult ReadComponentValue(const archive::IArchive& ar, std::string_view key,
        entt::registry& world, entt::entity entity, const Engine::ComponentReflectionEntry& entry,
        const reflection::Registry& registry, const archive_reflection::PropertyCodecs* codecs)
    {
        if constexpr (entt::component_traits<T>::page_size != 0 &&
            std::copy_constructible<T> && std::assignable_from<T&, T>)
        {
            const auto* previous = world.try_get<T>(entity);
            const bool hadWorld = world.all_of<Engine::WorldTransformComponent>(entity);
            const bool hadFlags = world.all_of<Engine::FlagComponent>(entity);
            T candidate = previous != nullptr ? *previous : T{};
            auto result = archive_reflection::ReadObject(ar, key, *entry.ReflectionType, candidate, &registry, codecs);
            if (!result)
                return result;
            if constexpr (std::is_same_v<T, Engine::JointComponent> || std::is_same_v<T, Engine::Joint2DComponent>)
            {
                if (candidate.ConnectedEntity != entt::null)
                    return { archive::ArchiveErrorCode::UnsupportedType, "ConnectedEntity" };
            }
            if (!ValidateComponent(candidate))
                return { archive::ArchiveErrorCode::InvalidValue, std::string(key) };

            if (previous == nullptr && !entry.TryAdd(world, entity))
                return { archive::ArchiveErrorCode::InvalidOperation, std::string(key) };

            const std::optional<T> backup = previous ? std::optional<T>(*previous) : std::nullopt;
            auto& target = world.get<T>(entity);
            if constexpr (std::is_copy_assignable_v<T>)
                target = std::as_const(candidate);
            else
                target = std::move(candidate);

            if constexpr (std::is_same_v<T, Engine::TransformComponent>)
            {
                if (!world.ctx().contains<Engine::DeferredComponentTransformUpdate>() && !Engine::TransformSystem::UpdateHierarchy(world))
                {
                    if (backup) target = *backup;
                    else
                    {
                        world.remove<T>(entity);
                        if (!hadWorld) world.remove<Engine::WorldTransformComponent>(entity);
                        if (!hadFlags) world.remove<Engine::FlagComponent>(entity);
                    }
                    return { archive::ArchiveErrorCode::InvalidValue, std::string(key) };
                }
            }
            return {};
        }
        return { archive::ArchiveErrorCode::UnsupportedType, std::string(key) };
    }

    template<typename T>
    Engine::ComponentReflectionEntry MakeComponentEntry(const reflection::Registry& registry,
        std::string name, std::string category, Engine::ComponentReflectionEntry::AddFunc add = nullptr,
        bool userAddable = true)
    {
        auto entry = Engine::detail::BuildComponentEntry<T>(registry, std::move(name), std::move(category),
            add != nullptr ? add : &AddComponentValue<T>, userAddable);

        entry.Edit = &ComponentObject<T, entt::registry>;
        entry.View = &ComponentObject<T, const entt::registry>;
        entry.Read = &ReadComponentValue<T>;
        return entry;
    }

    std::string MetadataText(const reflection::TypeInfo& type, std::string_view key, std::string fallback)
    {
        const auto* value = type.Metadata.Find(key);
        const auto* text = value != nullptr ? std::get_if<std::string>(value) : nullptr;
        return text != nullptr && !text->empty() ? *text : std::move(fallback);
    }

    template<typename World>
    Engine::ComponentVisitResult VisitComponents(const Engine::ReflectionRegistry& registry, World& world,
        entt::entity entity, const Engine::ComponentVisitor& visitor)
    {
        if (!world.valid(entity))
            return Engine::ComponentVisitResult::InvalidEntity;
        if (registry.GetComponentEntries().empty())
            return Engine::ComponentVisitResult::NotInitialized;
        if (!visitor)
            return Engine::ComponentVisitResult::Stopped;
        for (const auto& entry : registry.GetComponentEntries())
        {
            if (entry.ReflectionType == nullptr || !entry.Has(world, entity))
                continue;
            const auto object = registry.GetComponentObject(world, entry.StorageId, entity);
            if (object.IsValid() && !visitor(*entry.ReflectionType, object))
                return Engine::ComponentVisitResult::Stopped;
        }
        return Engine::ComponentVisitResult::Completed;
    }
}

BEGIN(Engine)

IMPLEMENT_SINGLETON(ReflectionRegistry)

EResult ReflectionRegistry::Initialize(void*)
{
    const bool registeredHandles = reflection_generated::ForEach_BamEngine_PropertyType(
        [this]<typename Owner, typename Value>(std::string_view)
        {
            if constexpr (IsResourceHandle<Value>::value)
                m_ResourceHandleTypes.emplace(typeid(Value));
            return archive_resource::DiscoveredHandleRegistration<Owner>::Register(m_Codecs) &&
                archive_resource::DiscoveredHandleRegistration<Value>::Register(m_Codecs);
        });

    if (!RegisterGeneratedTypes(m_Registry, m_RegistrationResult) || !RegisterComponentOperations() ||
        !registeredHandles ||
        !archive_graph::RegisterValueCodec(m_Codecs) ||
        !m_Codecs.Register<glm::vec2>(archive_glm::WriteVec2, archive_glm::ReadVec2) ||
        !m_Codecs.Register<glm::vec3>(archive_glm::WriteVec3, archive_glm::ReadVec3) ||
        !m_Codecs.Register<glm::vec4>(archive_glm::WriteVec4, archive_glm::ReadVec4) ||
        !m_Codecs.Register<glm::quat>(archive_glm::WriteQuat, archive_glm::ReadQuat) ||
        !m_Codecs.Register<glm::mat4>(archive_glm::WriteMat4, archive_glm::ReadMat4) ||
        !m_Codecs.Register<SceneEntityReference>(
            [](archive::IArchive& ar, std::string_view key, const SceneEntityReference& value)
            {
                const auto* context = ar.GetWriteContext<ResourceReferenceArchiveContext>();
                if (!context || !context->WritingPrefab) return ar.Write(key, value.PersistentId);
                // A prefab or clipboard copy has a different persistent-ID scope: keep references inside the subtree as local IDs.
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
            }) ||
        !m_Codecs.Register<entt::entity>(
            [](archive::IArchive& ar, std::string_view key, const entt::entity& value) -> archive::ArchiveResult
            {
                const auto* remapCtx = ar.GetWriteContext<EntityIdRemapContext>();
                if (!remapCtx)
                    remapCtx = EntityIdRemapContext::GetActiveContext();

                if (remapCtx != nullptr && remapCtx->EntityToPersistentId != nullptr)
                {
                    if (value == entt::null)
                        return ar.Write(key, std::uint64_t{ 0 });

                    const auto it = remapCtx->EntityToPersistentId->find(value);
                    if (it != remapCtx->EntityToPersistentId->end())
                        return ar.Write(key, it->second);

                    // Out-of-subtree or invalid reference cleanly serialized as 0 (null)
                    return ar.Write(key, std::uint64_t{ 0 });
                }

                return ar.Write(key, static_cast<std::uint32_t>(value));
            },
            [](const archive::IArchive& ar, std::string_view key, entt::entity& value) -> archive::ArchiveResult
            {
                const auto* remapCtx = ar.GetWriteContext<EntityIdRemapContext>();
                if (!remapCtx)
                    remapCtx = EntityIdRemapContext::GetActiveContext();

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
            }) ||
        !m_Codecs.Register<ColliderShape>(
            [this](archive::IArchive& ar, std::string_view key, const ColliderShape& value)
            {
                return WriteShapeVariant(ar, key, value, m_Registry, m_Codecs);
            },
            [this](const archive::IArchive& ar, std::string_view key, ColliderShape& value)
            {
                return ReadShapeVariant<ColliderShape, BoxShape, SphereShape, CapsuleShape, MeshShape>(
                    ar, key, value, m_Registry, m_Codecs);
            }) ||
        !m_Codecs.Register<Collider2DShape>(
            [this](archive::IArchive& ar, std::string_view key, const Collider2DShape& value)
            {
                return WriteShapeVariant(ar, key, value, m_Registry, m_Codecs);
            },
            [this](const archive::IArchive& ar, std::string_view key, Collider2DShape& value)
            {
                return ReadShapeVariant<Collider2DShape, Box2DShape, Circle2DShape, Capsule2DShape>(
                    ar, key, value, m_Registry, m_Codecs);
            }))
    {
        BAM_LOG(Fatal, "Engine", "Reflection", "Engine reflection initialization failed: {}, owner: {}, member: {}",
            reflection::ToString(m_RegistrationResult.Error), m_RegistrationResult.Owner, m_RegistrationResult.Member);
        Free();
        return EResult::Fail;
    }
    return EResult::Success;
}

const reflection::PropertyInfo* ComponentReflectionEntry::FindEnableProperty() const
{
    if (!ReflectionType) return nullptr;
    for (const auto& property : ReflectionType->Properties)
    {
        const auto* marker = property.Metadata.Find("ComponentEnable");
        const auto* enabled = marker ? std::get_if<bool>(marker) : nullptr;
        if (enabled && *enabled && property.IsValueType<bool>() && property.CanWrite())
            return &property;
    }
    return nullptr;
}

bool ComponentReflectionEntry::CanDisable() const
{
    return Type != typeid(IDComponent) && Type != typeid(NameComponent) &&
        Type != typeid(FlagComponent) && Type != typeid(HierarchyComponent) &&
        Type != typeid(TransformComponent) && Type != typeid(WorldTransformComponent) &&
        Type != typeid(PrefabInstanceComponent) && Type != typeid(ModelInstanceComponent) &&
        Type != typeid(ModelSourceComponent) && Type != typeid(UIInteractionStateComponent);
}

bool ComponentReflectionEntry::IsEnabled(const entt::registry& world, entt::entity entity) const
{
    if (const auto* property = FindEnableProperty())
    {
        const auto value = property->TryReadValue(View(world, entity));
        if (const auto* current = value.Value.Get<bool>()) return *current;
    }
    return IsComponentEnabled(world, entity, StorageId);
}

bool ComponentReflectionEntry::SetEnabled(entt::registry& world, entt::entity entity, bool enabled) const
{
    if (!CanDisable() || !Has || !Has(world, entity) || !SetEnabledState) return false;
    if (const auto* property = FindEnableProperty())
    {
        return property->TryWriteValue(Edit(world, entity), reflection::ValueView::From(enabled)) ==
            reflection::PropertyAccessError::None;
    }
    SetEnabledState(world, entity, enabled);
    return true;
}

bool ReflectionRegistry::RegisterComponentOperations()
{
    std::vector<ComponentReflectionEntry> entries;
    const auto append = [&]<typename T>(std::string name, std::string category,
        ComponentReflectionEntry::AddFunc add = nullptr)
    {
        entries.push_back(MakeComponentEntry<T>(m_Registry, std::move(name), std::move(category), add));
    };

    append.template operator()<NameComponent>("STRUCT_NAME", "CATEGORY_CORE");
    append.template operator()<TagComponent>("STRUCT_TAG", "CATEGORY_CORE");
    append.template operator()<FlagComponent>("STRUCT_FLAG", "CATEGORY_CORE");
    append.template operator()<TransformComponent>("STRUCT_TRANSFORM", "CATEGORY_CORE",
        &AddSpatialComponent<TransformComponent>);
    append.template operator()<NavMeshLinkComponent>("STRUCT_NAV_MESH_LINK", "CATEGORY_NAVIGATION",
        &AddSpatialComponent<NavMeshLinkComponent>);
    append.template operator()<CameraComponent>("STRUCT_CAMERA", "CATEGORY_RENDER",
        &AddSpatialComponent<CameraComponent>);
    append.template operator()<PixelPerfectCameraComponent>("STRUCT_PIXEL_PERFECT_CAMERA", "CATEGORY_RENDER",
        &AddSpatialComponent<PixelPerfectCameraComponent>);
    append.template operator()<SpringArmComponent>("STRUCT_SPRING_ARM", "CATEGORY_CAMERA",
        &AddSpatialComponent<SpringArmComponent>);
    append.template operator()<LightComponent>("STRUCT_LIGHT", "CATEGORY_RENDER", &AddSpatialComponent<LightComponent>);
    append.template operator()<StaticMeshRendererComponent>("STRUCT_STATIC_MESH_RENDERER", "CATEGORY_RENDER",
        &AddSpatialComponent<StaticMeshRendererComponent>);
    append.template operator()<LODGroupComponent>("STRUCT_LOD_GROUP", "CATEGORY_RENDER",
        &AddSpatialComponent<LODGroupComponent>);
    append.template operator()<SpriteRendererComponent>("STRUCT_SPRITE_RENDERER", "CATEGORY_RENDER",
        &AddSpatialComponent<SpriteRendererComponent>);
    append.template operator()<TilemapComponent>("STRUCT_TILEMAP", "CATEGORY_RENDER",
        &AddSpatialComponent<TilemapComponent>);
    append.template operator()<SkinnedMeshRendererComponent>("STRUCT_SKINNED_MESH_RENDERER", "CATEGORY_RENDER",
        &AddSpatialComponent<SkinnedMeshRendererComponent>);
    append.template operator()<AnimatorComponent>("STRUCT_ANIMATOR", "CATEGORY_RENDER",
        &AddSpatialComponent<AnimatorComponent>);
    append.template operator()<RigidBodyComponent>("STRUCT_RIGID_BODY_3D", "CATEGORY_PHYSICS_3D",
        &AddSpatialComponent<RigidBodyComponent>);
    append.template operator()<ColliderComponent>("STRUCT_COLLIDER", "CATEGORY_PHYSICS_3D",
        &AddSpatialComponent<ColliderComponent>);
    append.template operator()<CharacterControllerComponent>("STRUCT_CHARACTER_CONTROLLER", "CATEGORY_PHYSICS_3D",
        &AddSpatialComponent<CharacterControllerComponent>);
    append.template operator()<JointComponent>("STRUCT_JOINT_3D", "CATEGORY_PHYSICS_3D",
        &AddSpatialComponent<JointComponent>);
    append.template operator()<RigidBody2DComponent>("STRUCT_RIGID_BODY_2D", "CATEGORY_PHYSICS_2D",
        &AddSpatialComponent<RigidBody2DComponent>);
    append.template operator()<Collider2DComponent>("STRUCT_COLLIDER_2D", "CATEGORY_PHYSICS_2D",
        &AddSpatialComponent<Collider2DComponent>);
    append.template operator()<Joint2DComponent>("STRUCT_JOINT_2D", "CATEGORY_PHYSICS_2D",
        &AddSpatialComponent<Joint2DComponent>);
    append.template operator()<SkyAtmosphereComponent>("STRUCT_SKY_ATMOSPHERE", "CATEGORY_RENDER",
        &AddSpatialComponent<SkyAtmosphereComponent>);
    append.template operator()<WindComponent>("STRUCT_SCENE_WIND", "CATEGORY_RENDER",
        &AddSpatialComponent<WindComponent>);
    append.template operator()<SurfaceWetnessComponent>("STRUCT_SURFACE_WETNESS", "CATEGORY_RENDER");
    append.template operator()<SurfaceWetnessReceiverComponent>("STRUCT_SURFACE_WETNESS_RECEIVER", "CATEGORY_RENDER");
    append.template operator()<SceneWeatherComponent>("STRUCT_SCENE_WEATHER", "CATEGORY_RENDER",
        &AddSpatialComponent<SceneWeatherComponent>);
    append.template operator()<RainVolumeComponent>("STRUCT_RAIN_VOLUME", "CATEGORY_RENDER",
        &AddSpatialComponent<RainVolumeComponent>);
    append.template operator()<FoliageInteractorComponent>("STRUCT_FOLIAGE_INTERACTOR", "CATEGORY_RENDER",
        &AddSpatialComponent<FoliageInteractorComponent>);
    append.template operator()<TerrainComponent>("STRUCT_TERRAIN", "CATEGORY_RENDER",
        &AddSpatialComponent<TerrainComponent>);
    // 랜드스케이프 Transform이 타일 격자의 원점이므로 Transform을 함께 붙인다.
    append.template operator()<LandscapeComponent>("STRUCT_LANDSCAPE", "CATEGORY_RENDER",
        &AddSpatialComponent<LandscapeComponent>);
    append.template operator()<PostProcessComponent>("STRUCT_POST_PROCESS", "CATEGORY_RENDER",
        &AddSpatialComponent<PostProcessComponent>);
    append.template operator()<LocalFogVolumeComponent>("STRUCT_LOCAL_FOG_VOLUME", "CATEGORY_RENDER",
        &AddSpatialComponent<LocalFogVolumeComponent>);
    append.template operator()<UnderwaterVolumeComponent>("STRUCT_UNDERWATER_VOLUME", "CATEGORY_RENDER",
        &AddSpatialComponent<UnderwaterVolumeComponent>);
    append.template operator()<WaterBodyComponent>("STRUCT_WATER_BODY", "CATEGORY_RENDER",
        &AddSpatialComponent<WaterBodyComponent>);
    // 볼륨 중심은 엔티티의 월드 위치다.
    append.template operator()<ProbeGIVolumeComponent>("STRUCT_PROBE_GI_VOLUME", "CATEGORY_RENDER",
        &AddSpatialComponent<ProbeGIVolumeComponent>);
    append.template operator()<TriggerCallbackComponent>("STRUCT_TRIGGER_CALLBACK", "CATEGORY_PHYSICS",
        &AddSpatialComponent<TriggerCallbackComponent>);
    append.template operator()<NativeScriptComponent>("STRUCT_NATIVE_SCRIPT", "CATEGORY_CORE",
        &AddSpatialComponent<NativeScriptComponent>);

    const bool generated = reflection_generated::ForEach_BamEngine_Type([&]<typename T>()
    {
        const auto type = std::type_index(typeid(T));
        if (std::ranges::any_of(entries, [&](const auto& entry) { return entry.Type == type; }))
            return true;
        if constexpr (std::is_default_constructible_v<T>)
        {
            const auto* info = m_Registry.FindType<T>();
            if (info == nullptr)
                return false;
            constexpr bool addable = !std::is_same_v<T, IDComponent> && !std::is_same_v<T, WorldTransformComponent> &&
                !std::is_same_v<T, UIInteractionStateComponent> && !std::is_same_v<T, ModelInstanceComponent> &&
                !std::is_same_v<T, ModelSourceComponent>;
            entries.push_back(MakeComponentEntry<T>(m_Registry, MetadataText(*info, "DisplayName", info->QualifiedName),
                MetadataText(*info, "Category", "CATEGORY_CORE"), nullptr, addable));
            return true;
        }
        return false;
    });

    if (!generated)
        return false;
    for (std::size_t i = 0; i < entries.size(); ++i)
    {
        for (std::size_t j = 0; j < i; ++j)
        {
            if (entries[i].Type == entries[j].Type || entries[i].StorageId == entries[j].StorageId)
                return false;
        }
    }
    // Built-in creation policies and generated entries share the same display metadata.
    for (auto& entry : entries)
    {
        if (entry.ReflectionType != nullptr)
        {
            entry.Name = MetadataText(*entry.ReflectionType, "DisplayName", entry.Name);
            entry.Category = MetadataText(*entry.ReflectionType, "Category", entry.Category);
        }
    }
    m_Components = std::move(entries);
    return true;
}

void ReflectionRegistry::Free()
{
    m_Components.clear();
    m_Codecs = archive_reflection::PropertyCodecs{};
    m_ResourceHandleTypes.clear();
    m_Registry = reflection::Registry{};
}

const ComponentReflectionEntry* ReflectionRegistry::FindComponent(std::type_index type) const
{
    for (const auto& entry : m_Components)
        if (entry.Type == type)
            return &entry;
    return nullptr;
}

const ComponentReflectionEntry* ReflectionRegistry::FindComponent(entt::id_type storageId) const
{
    for (const auto& entry : m_Components)
        if (entry.StorageId == storageId)
            return &entry;
    return nullptr;
}

const ComponentReflectionEntry* ReflectionRegistry::FindComponent(std::string_view qualifiedName) const
{
    for (const auto& entry : m_Components)
        if (entry.ReflectionType != nullptr && entry.ReflectionType->QualifiedName == qualifiedName)
            return &entry;
    return nullptr;
}

void ComponentReflectionEntry::EnsureDependencies(entt::registry& world, entt::entity entity) const
{
    if (!ReflectionType) return;
    const auto* meta = ReflectionType->Metadata.Find("RequireComponents");
    if (!meta) return;
    const auto* reqStr = std::get_if<std::string>(meta);
    if (!reqStr || reqStr->empty()) return;

    if (!Engine::ReflectionRegistry::IsCreated()) return;
    auto& reg = Engine::ReflectionRegistry::Get();

    std::stringstream ss(*reqStr);
    std::string item;
    while (std::getline(ss, item, ','))
    {
        const auto start = item.find_first_not_of(" \t");
        const auto end = item.find_last_not_of(" \t");
        if (start == std::string::npos) continue;
        const std::string reqName = item.substr(start, end - start + 1);

        // 등록된 컴포넌트 목록에서 이름 매칭 (클래스명 단독 또는 네임스페이스 포함 매칭)
        for (const auto& other : reg.GetComponentEntries())
        {
            const bool match = (other.StorageTypeName == reqName || other.StorageTypeName.ends_with("::" + reqName) ||
                (other.ReflectionType && (other.ReflectionType->QualifiedName == reqName ||
                    other.ReflectionType->QualifiedName.ends_with("::" + reqName))));

            if (match)
            {
                if (!other.Has(world, entity))
                {
                    static_cast<void>(other.TryAdd(world, entity)); // 재귀적으로 연쇄 의존성까지 안전하게 추가됨
                }
                break;
            }
        }
    }
}

reflection::ObjectView ReflectionRegistry::GetComponentObject(entt::registry& world,
    entt::id_type storageId, entt::entity entity) const
{
    const auto* entry = FindComponent(storageId);
    return entry != nullptr ? entry->Edit(world, entity) : reflection::ObjectView{};
}

reflection::ObjectView ReflectionRegistry::GetComponentObject(const entt::registry& world,
    entt::id_type storageId, entt::entity entity) const
{
    const auto* entry = FindComponent(storageId);
    return entry != nullptr ? entry->View(world, entity) : reflection::ObjectView{};
}

reflection::ObjectView ReflectionRegistry::GetDefaultComponentObject(entt::id_type storageId) const
{
    const auto* entry = FindComponent(storageId);
    return (entry != nullptr && entry->Default != nullptr) ? entry->Default() : reflection::ObjectView{};
}
reflection::ObjectView ReflectionRegistry::GetDefaultComponentObject(const reflection::TypeInfo& type) const
{
    const auto* entry = FindComponent(type.GetCppType());
    return (entry != nullptr && entry->Default != nullptr) ? entry->Default() : reflection::ObjectView{};
}
ComponentVisitResult ReflectionRegistry::ForEachComponent(entt::registry& world,
    entt::entity entity, const ComponentVisitor& visitor) const
{
    return VisitComponents(*this, world, entity, visitor);
}

ComponentVisitResult ReflectionRegistry::ForEachComponent(const entt::registry& world,
    entt::entity entity, const ComponentVisitor& visitor) const
{
    return VisitComponents(*this, world, entity, visitor);
}

archive::ArchiveResult ReflectionRegistry::WriteComponent(archive::IArchive& ar, std::string_view key,
    const entt::registry& world, entt::entity entity, std::type_index type,
    const archive_reflection::PropertyCodecs* codecs) const
{
    if (!world.valid(entity))
        return { archive::ArchiveErrorCode::InvalidOperation, std::string(key) };
    const auto* entry = FindComponent(type);
    if (entry == nullptr || entry->ReflectionType == nullptr)
        return { archive::ArchiveErrorCode::UnsupportedType, std::string(key) };
    if (!entry->MatchesStorage(world))
        return { archive::ArchiveErrorCode::InvalidOperation, std::string(key) };
    if (!entry->Has(world, entity))
        return { archive::ArchiveErrorCode::MissingField, std::string(key) };
    bool enabled = true;
    auto result = archive_reflection::IsSerializationEnabled(entry->ReflectionType->Metadata, key, enabled);
    if (!result || !enabled)
        return result;
    if ((type == std::type_index(typeid(JointComponent)) &&
        world.get<JointComponent>(entity).ConnectedEntity != entt::null) ||
        (type == std::type_index(typeid(Joint2DComponent)) &&
            world.get<Joint2DComponent>(entity).ConnectedEntity != entt::null))
    {
        return { archive::ArchiveErrorCode::UnsupportedType, "ConnectedEntity" };
    }
    codecs = codecs != nullptr ? codecs : &m_Codecs;
    if (type == std::type_index(typeid(TransformComponent)))
    {
        auto candidate = world.get<TransformComponent>(entity);
        if (!candidate.HasValidAbsoluteFlags() ||
            !candidate.SetLocalPosition(candidate.position) || !candidate.SetLocalScale(candidate.scale) ||
            !candidate.SynchronizeRotation())
            return { archive::ArchiveErrorCode::InvalidValue, std::string(key) };
        glm::mat4 checkedWorld;
        if (!TransformSystem::TryGetWorldMatrix(world, entity, checkedWorld))
            return { archive::ArchiveErrorCode::InvalidValue, std::string(key) };
        return archive_reflection::WriteObject(ar, key, *entry->ReflectionType,
            reflection::ObjectView::From(std::as_const(candidate)), &m_Registry, codecs);
    }
    const auto object = entry->View(world, entity);
    if (!object.IsValid())
        return { archive::ArchiveErrorCode::UnsupportedType, std::string(key) };
    return archive_reflection::WriteObject(ar, key, *entry->ReflectionType, object, &m_Registry, codecs);
}

archive::ArchiveResult ReflectionRegistry::ReadComponent(const archive::IArchive& ar, std::string_view key,
    entt::registry& world, entt::entity entity, std::type_index type,
    const archive_reflection::PropertyCodecs* codecs) const
{
    if (!world.valid(entity))
        return { archive::ArchiveErrorCode::InvalidOperation, std::string(key) };
    const auto* entry = FindComponent(type);
    if (entry == nullptr || entry->ReflectionType == nullptr)
        return { archive::ArchiveErrorCode::UnsupportedType, std::string(key) };
    if (!entry->MatchesStorage(world))
        return { archive::ArchiveErrorCode::InvalidOperation, std::string(key) };
    bool enabled = true;
    const auto result = archive_reflection::IsSerializationEnabled(entry->ReflectionType->Metadata, key, enabled);
    if (!result || !enabled)
        return result;
    const auto* activeCodecs = codecs != nullptr ? codecs : &m_Codecs;
    if (entry->Read != nullptr)
        return entry->Read(ar, key, world, entity, *entry, m_Registry, activeCodecs);

    // 동적 게임 모듈 컴포넌트(RegisterComponent/BuildComponentEntry)용 범용 역직렬화 폴백
    if (!entry->Has(world, entity) && !entry->TryAdd(world, entity))
        return { archive::ArchiveErrorCode::InvalidOperation, std::string(key) };
    auto object = entry->Edit(world, entity);
    if (!object.IsValid())
        return { archive::ArchiveErrorCode::UnsupportedType, std::string(key) };
    return ar.ReadObject(key, object,
        [entry, this, activeCodecs](archive::IArchive& temporary, reflection::ObjectView& target)
        {
            return archive_reflection::detail::ReadProperties(temporary, *entry->ReflectionType, target, &m_Registry, activeCodecs);
        });
}

archive::ArchiveResult ReflectionRegistry::WriteComponents(archive::IArchive& ar, std::string_view key,
    const entt::registry& world, entt::entity entity, const archive_reflection::PropertyCodecs* codecs) const
{
    if (!world.valid(entity))
        return { archive::ArchiveErrorCode::InvalidOperation, std::string(key) };
    return ar.WriteObject(key, entity, [&](archive::IArchive& object, const auto&) -> archive::ArchiveResult
    {
        for (auto&& [storageId, storage] : world.storage())
        {
            if (!storage.contains(entity))
                continue;
            const auto* entry = FindComponent(storageId);
            if (entry == nullptr || entry->ReflectionType == nullptr)
                return { archive::ArchiveErrorCode::UnsupportedType, std::to_string(storageId) };
            auto result = WriteComponent(
                object, entry->ReflectionType->QualifiedName, world, entity, entry->Type, codecs);
            if (!result)
                return result;
        }
        return {};
    });
}

END
