#include "ReflectionRegistry.h"
#include "BamEngine.gen.h"
#include "WorldComponents.h"
#include "Resources.h"
#include "RenderComponents.h"
#include "LandscapeComponent.h"
#include "WaterBodyComponent.h"
#include "PhysicsComponent.h"
#include "Physics/Private/ColliderShapeCodecs.h"
#include "TransformSystem.h"
#if BAM_WITH_NAVIGATION_MODULE
#include "NavMeshLinkComponent.h"
#endif
#include "UIComponents.h"
#include "Adapters/GlmArchiveAdapter.h"
#include "ResourceHandleArchiveAdapter.h"
#include "World/Entity/Private/EntityReferenceCodecs.h"
#include "GraphValueArchiveAdapter.h"
#include "GraphBindingComponent.h"
#include "ActionTimelineComponent.h"
#include "AnimatorComponent.h"
#include "PrefabInstanceComponent.h"
#include "NativeScriptComponent.h"
#include "TerrainComponent.h"
#include "Unicode.h"
#include "BlendTree1D.h"

#include <reflection_archive/ReflectionArchiveAdapter.h>
#include <entt/core/type_info.hpp>
#include <entt/entity/component.hpp>
#include <algorithm>
#include <optional>
#include <type_traits>

namespace
{
    template<typename T>
    struct IsResourceHandle : std::false_type {};

    template<typename T>
    struct IsResourceHandle<Engine::ResourceHandle<T>> : std::true_type {};

    template<typename T>
    constexpr bool IsNonDisableableComponent() noexcept
    {
        return std::is_same_v<T, Engine::IDComponent> ||
            std::is_same_v<T, Engine::NameComponent> ||
            std::is_same_v<T, Engine::FlagComponent> ||
            std::is_same_v<T, Engine::HierarchyComponent> ||
            std::is_same_v<T, Engine::TransformComponent> ||
            std::is_same_v<T, Engine::WorldTransformComponent> ||
            std::is_same_v<T, Engine::PrefabInstanceComponent> ||
            std::is_same_v<T, Engine::ModelInstanceComponent> ||
            std::is_same_v<T, Engine::ModelSourceComponent> ||
            std::is_same_v<T, Engine::UIInteractionStateComponent>;
    }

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

    template<typename T>
    archive::ArchiveResult WriteComponentValue(archive::IArchive& ar, std::string_view key,
        const entt::registry& world, entt::entity entity, const Engine::ComponentReflectionEntry& entry,
        const reflection::Registry& registry, const archive_reflection::PropertyCodecs* codecs)
    {
        if constexpr (std::is_same_v<T, Engine::JointComponent> || std::is_same_v<T, Engine::Joint2DComponent>)
        {
            if (world.get<T>(entity).ConnectedEntity != entt::null)
                return { archive::ArchiveErrorCode::UnsupportedType, "ConnectedEntity" };
        }
        if constexpr (std::is_same_v<T, Engine::TransformComponent>)
        {
            auto candidate = world.get<Engine::TransformComponent>(entity);
            if (!candidate.HasValidAbsoluteFlags() ||
                !candidate.SetLocalPosition(candidate.position) || !candidate.SetLocalScale(candidate.scale) ||
                !candidate.SynchronizeRotation())
                return { archive::ArchiveErrorCode::InvalidValue, std::string(key) };
            glm::mat4 checkedWorld;
            if (!Engine::TransformSystem::TryGetWorldMatrix(world, entity, checkedWorld))
                return { archive::ArchiveErrorCode::InvalidValue, std::string(key) };
            return archive_reflection::WriteObject(ar, key, *entry.ReflectionType,
                reflection::ObjectView::From(std::as_const(candidate)), &registry, codecs);
        }
        const auto object = entry.View(world, entity);
        if (!object.IsValid())
            return { archive::ArchiveErrorCode::UnsupportedType, std::string(key) };
        return archive_reflection::WriteObject(ar, key, *entry.ReflectionType, object, &registry, codecs);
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

        entry.Disableable = !IsNonDisableableComponent<T>();
        entry.Edit = &ComponentObject<T, entt::registry>;
        entry.View = &ComponentObject<T, const entt::registry>;
        if constexpr (std::is_same_v<T, Engine::JointComponent> ||
            std::is_same_v<T, Engine::Joint2DComponent> ||
            std::is_same_v<T, Engine::TransformComponent>)
        {
            entry.Write = &WriteComponentValue<T>;
        }
        entry.Read = &ReadComponentValue<T>;
        return entry;
    }

    std::string MetadataText(const reflection::TypeInfo& type, std::string_view key, std::string fallback)
    {
        const auto* value = type.Metadata.Find(key);
        const auto* text = value != nullptr ? std::get_if<std::string>(value) : nullptr;
        return text != nullptr && !text->empty() ? *text : std::move(fallback);
    }
}

BEGIN(Engine)

bool ReflectionRegistry::PopulateEngineReflection()
{
    const bool registeredHandles = reflection_generated::ForEach_BamEngine_PropertyType(
        [this]<typename Owner, typename Value>(std::string_view)
        {
            if constexpr (IsResourceHandle<Value>::value)
                m_ResourceHandleTypes.emplace(typeid(Value));
            return archive_resource::DiscoveredHandleRegistration<Owner>::Register(m_Codecs) &&
                archive_resource::DiscoveredHandleRegistration<Value>::Register(m_Codecs);
        });

    const bool coreOk = RegisterGeneratedTypes(m_Registry, m_RegistrationResult) &&
        RegisterComponentOperations() &&
        registeredHandles &&
        archive_graph::RegisterValueCodec(m_Codecs) &&
        m_Codecs.Register<glm::vec2>(archive_glm::WriteVec2, archive_glm::ReadVec2) &&
        m_Codecs.Register<glm::vec3>(archive_glm::WriteVec3, archive_glm::ReadVec3) &&
        m_Codecs.Register<glm::dvec3>(archive_glm::WriteDVec3, archive_glm::ReadDVec3) &&
        m_Codecs.Register<glm::vec4>(archive_glm::WriteVec4, archive_glm::ReadVec4) &&
        m_Codecs.Register<glm::quat>(archive_glm::WriteQuat, archive_glm::ReadQuat) &&
        m_Codecs.Register<glm::mat4>(archive_glm::WriteMat4, archive_glm::ReadMat4) &&
        RegisterEntityReferenceCodecs(m_Codecs) &&
        RegisterColliderShapeCodecs(m_Registry, m_Codecs);
    return coreOk && InvokeModuleInitializers();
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
    append.template operator()<LargeWorldPositionComponent>("STRUCT_LARGE_WORLD_POSITION", "CATEGORY_CORE",
        &AddSpatialComponent<LargeWorldPositionComponent>);
#if BAM_WITH_NAVIGATION_MODULE
    append.template operator()<NavMeshLinkComponent>("STRUCT_NAV_MESH_LINK", "CATEGORY_NAVIGATION",
        &AddSpatialComponent<NavMeshLinkComponent>);
#endif
    append.template operator()<CameraComponent>("STRUCT_CAMERA", "CATEGORY_RENDER",
        &AddSpatialComponent<CameraComponent>);
    append.template operator()<PixelPerfectCameraComponent>("STRUCT_PIXEL_PERFECT_CAMERA", "CATEGORY_RENDER",
        &AddSpatialComponent<PixelPerfectCameraComponent>);
    append.template operator()<SpringArmComponent>("STRUCT_SPRING_ARM", "CATEGORY_CAMERA",
        &AddSpatialComponent<SpringArmComponent>);
    append.template operator()<LightComponent>("STRUCT_LIGHT", "CATEGORY_RENDER", &AddSpatialComponent<LightComponent>);
    append.template operator()<StaticMeshRendererComponent>("STRUCT_STATIC_MESH_RENDERER", "CATEGORY_RENDER",
        &AddSpatialComponent<StaticMeshRendererComponent>);
    append.template operator()<ModelRendererComponent>("STRUCT_MODEL_RENDERER", "CATEGORY_RENDER",
        &AddSpatialComponent<ModelRendererComponent>);
    append.template operator()<LODGroupComponent>("STRUCT_LOD_GROUP", "CATEGORY_RENDER",
        &AddSpatialComponent<LODGroupComponent>);
    append.template operator()<SpriteRendererComponent>("STRUCT_SPRITE_RENDERER", "CATEGORY_RENDER",
        &AddSpatialComponent<SpriteRendererComponent>);
#if BAM_WITH_TILEMAP_MODULE
    append.template operator()<TilemapComponent>("STRUCT_TILEMAP", "CATEGORY_RENDER",
        &AddSpatialComponent<TilemapComponent>);
#endif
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
    append.template operator()<FluidSmokeVolumeComponent>("STRUCT_FLUID_SMOKE_VOLUME", "CATEGORY_RENDER",
        &AddSpatialComponent<FluidSmokeVolumeComponent>);
    append.template operator()<ParticleFluidVolumeComponent>("STRUCT_PARTICLE_FLUID_VOLUME", "CATEGORY_RENDER",
        &AddSpatialComponent<ParticleFluidVolumeComponent>);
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
    const auto resolveBuiltinOwner = [](std::string_view storageTypeName, std::string_view displayNameKey) -> std::string
    {
        const auto matches = [&](std::string_view token, std::string_view key)
        {
            return (!storageTypeName.empty() && storageTypeName.find(token) != std::string_view::npos) ||
                (!displayNameKey.empty() && displayNameKey == key);
        };
        if (matches("HealthComponent", "STRUCT_HEALTH") ||
            matches("HitboxComponent", "STRUCT_HITBOX") ||
            matches("AttackChallengeComponent", "STRUCT_ATTACK_CHALLENGE") ||
            matches("InteractableComponent", "STRUCT_INTERACTABLE"))
            return "com.bam.gameplay";
        if (matches("TilemapComponent", "STRUCT_TILEMAP"))
            return "com.bam.tilemap";
        if (matches("ActionTimelineComponent", "STRUCT_ACTION_TIMELINE"))
            return "com.bam.timeline";
        if (matches("AIControllerComponent", "STRUCT_AI_CONTROLLER") ||
            matches("AIPerceptionComponent", "STRUCT_AI_PERCEPTION"))
            return "com.bam.ai";
        if (matches("NavAgentComponent", "STRUCT_NAV_AGENT") ||
            matches("NavMeshLinkComponent", "STRUCT_NAV_MESH_LINK"))
            return "com.bam.navigation";
        if (matches("NetworkIdentityComponent", "STRUCT_NETWORK_IDENTITY") ||
            matches("NetworkTransformComponent", "STRUCT_NETWORK_TRANSFORM"))
            return "com.bam.network";
        if (matches("SplineFollowerComponent", "STRUCT_SPLINE_FOLLOWER"))
            return "com.bam.spline";
        if (matches("TerrainComponent", "STRUCT_TERRAIN") ||
            matches("LandscapeComponent", "STRUCT_LANDSCAPE"))
            return "com.bam.terrain";
        return {};
    };

    for (auto& entry : entries)
    {
        if (entry.ReflectionType != nullptr)
        {
            entry.Name = MetadataText(*entry.ReflectionType, "DisplayName", entry.Name);
            entry.Category = MetadataText(*entry.ReflectionType, "Category", entry.Category);
        }
        if (entry.Owner.empty())
            entry.Owner = resolveBuiltinOwner(entry.StorageTypeName, entry.Name);
    }
    m_Components = std::move(entries);
    m_AssetPathBindings = {
        {
            "Engine.GraphBindingComponent", "graphFile",
            [](const entt::registry& world, entt::entity, const std::function<void(entt::entity, const std::wstring&)>& emit) {
                for (const auto [entity, binding] : world.view<const GraphBindingComponent>().each())
                    emit(entity, binding.graphFile);
            },
            [](const entt::registry& world, entt::entity entity, std::wstring& outPath) {
                const auto* binding = world.try_get<const GraphBindingComponent>(entity);
                if (!binding) return false;
                outPath = binding->graphFile;
                return true;
            },
            [](entt::registry& world, entt::entity entity, std::wstring&& resolvedUri) {
                auto* binding = world.try_get<GraphBindingComponent>(entity);
                if (!binding) return false;
                binding->graphFile = std::move(resolvedUri);
                return true;
            }
        },
        {
            "Engine.AnimatorComponent", "controllerPath",
            [](const entt::registry& world, entt::entity, const std::function<void(entt::entity, const std::wstring&)>& emit) {
                for (const auto [entity, animator] : world.view<const AnimatorComponent>().each())
                    emit(entity, Unicode::Utf8ToWide(animator.controllerPath));
            },
            [](const entt::registry& world, entt::entity entity, std::wstring& outPath) {
                const auto* animator = world.try_get<const AnimatorComponent>(entity);
                if (!animator) return false;
                outPath = Unicode::Utf8ToWide(animator->controllerPath);
                return true;
            },
            [](entt::registry& world, entt::entity entity, std::wstring&& resolvedUri) {
                auto* animator = world.try_get<AnimatorComponent>(entity);
                if (!animator) return false;
                animator->controllerPath = Unicode::WideToUtf8(resolvedUri);
                return true;
            }
        },
        {
            "Engine.ActionTimelineComponent", "timelinePath",
            [](const entt::registry& world, entt::entity, const std::function<void(entt::entity, const std::wstring&)>& emit) {
                for (const auto [entity, timeline] : world.view<const ActionTimelineComponent>().each())
                    emit(entity, Unicode::Utf8ToWide(timeline.timelinePath));
            },
            [](const entt::registry& world, entt::entity entity, std::wstring& outPath) {
                const auto* timeline = world.try_get<const ActionTimelineComponent>(entity);
                if (!timeline) return false;
                outPath = Unicode::Utf8ToWide(timeline->timelinePath);
                return true;
            },
            [](entt::registry& world, entt::entity entity, std::wstring&& resolvedUri) {
                auto* timeline = world.try_get<ActionTimelineComponent>(entity);
                if (!timeline) return false;
                timeline->timelinePath = Unicode::WideToUtf8(resolvedUri);
                return true;
            }
        },
        {
            "Engine.PrefabInstanceComponent", "prefabAssetPath",
            [](const entt::registry& world, entt::entity prefabRoot, const std::function<void(entt::entity, const std::wstring&)>& emit) {
                // A prefab archive omits its root component, so it must also omit that path mapping.
                for (const auto [entity, prefabInstance] : world.view<const PrefabInstanceComponent>().each())
                    if (entity != prefabRoot)
                        emit(entity, prefabInstance.prefabAssetPath);
            },
            [](const entt::registry& world, entt::entity entity, std::wstring& outPath) {
                const auto* prefabInstance = world.try_get<const PrefabInstanceComponent>(entity);
                if (!prefabInstance) return false;
                outPath = prefabInstance->prefabAssetPath;
                return true;
            },
            [](entt::registry& world, entt::entity entity, std::wstring&& resolvedUri) {
                auto* prefabInstance = world.try_get<PrefabInstanceComponent>(entity);
                if (!prefabInstance) return false;
                prefabInstance->prefabAssetPath = std::move(resolvedUri);
                return true;
            }
        },
        {
            "Engine.NativeScriptComponent", "luaScriptFile",
            [](const entt::registry& world, entt::entity, const std::function<void(entt::entity, const std::wstring&)>& emit) {
                for (const auto [entity, script] : world.view<const NativeScriptComponent>().each())
                    if (script.csharpScriptFile.empty())
                        emit(entity, Unicode::Utf8ToWide(script.luaScriptFile));
            },
            [](const entt::registry& world, entt::entity entity, std::wstring& outPath) {
                const auto* script = world.try_get<const NativeScriptComponent>(entity);
                if (!script || !script->csharpScriptFile.empty()) return false;
                outPath = Unicode::Utf8ToWide(script->luaScriptFile);
                return true;
            },
            [](entt::registry& world, entt::entity entity, std::wstring&& resolvedUri) {
                auto* script = world.try_get<NativeScriptComponent>(entity);
                if (!script) return false;
                script->luaScriptFile = Unicode::WideToUtf8(resolvedUri);
                return true;
            }
        },
        {
            "Engine.TerrainComponent", "DataPath",
            [](const entt::registry& world, entt::entity, const std::function<void(entt::entity, const std::wstring&)>& emit) {
                for (const auto [entity, terrain] : world.view<const TerrainComponent>().each())
                    emit(entity, Unicode::Utf8ToWide(terrain.DataPath));
            },
            [](const entt::registry& world, entt::entity entity, std::wstring& outPath) {
                const auto* terrain = world.try_get<const TerrainComponent>(entity);
                if (!terrain) return false;
                outPath = Unicode::Utf8ToWide(terrain->DataPath);
                return true;
            },
            [](entt::registry& world, entt::entity entity, std::wstring&& resolvedUri) {
                auto* terrain = world.try_get<TerrainComponent>(entity);
                if (!terrain) return false;
                terrain->DataPath = Unicode::WideToUtf8(resolvedUri);
                return true;
            }
        }
    };
    return true;
}

END
