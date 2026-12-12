#include "Scene.h"
#include "NameComponent.h"
#include "SceneEnvironment.h"
#include "ColliderComponent.h"
#include "Collider2DComponent.h"
#include "SceneEntityReference.h"
#include "EntityIdRemapContext.h"
#include <cstdint>
#include <unordered_map>
#include "TransformComponent.h"
#include "ReflectionRegistry.h"
#include <archive/JsonArchive.h>
#include <archive/BeveArchive.h>
#include "WorldComponents.h"
#include "RenderComponents.h"
#include "PhysicsComponent.h"

#include <iostream>
#include <memory>
#include <string>
#include <cmath>

#include "WorldTransformComponent.h"
#include "Adapters/GlmArchiveAdapter.h"

namespace
{
    struct SceneDeleter
    {
        void operator()(Engine::Scene* scene) const
        {
            if (scene != nullptr)
            {
                scene->Release();
            }
        }
    };

    int Fail(const char* message)
    {
        std::cerr << message << '\n';
        return 1;
    }

    bool SameMatrix(const glm::mat4& left, const glm::mat4& right)
    {
        constexpr float tolerance = 1.0e-4f;
        for (int column = 0; column < 4; ++column)
        {
            for (int row = 0; row < 4; ++row)
            {
                const float a = left[column][row], b = right[column][row];
                if (!std::isfinite(a) || !std::isfinite(b) || std::abs(a - b) > tolerance)
                    return false;
            }
        }
        return true;
    }

    bool SameOrientation(const glm::quat& left, const glm::quat& right)
    {
        const glm::vec3 axes[] =
        {
            glm::vec3(1.0f, 0.0f, 0.0f),
            glm::vec3(0.0f, 1.0f, 0.0f),
            glm::vec3(0.0f, 0.0f, 1.0f)
        };

        for (const auto& axis : axes)
        {
            if (glm::length(left * axis - right * axis) > 1.0e-4f)
            {
                return false;
            }
        }

        return true;
    }

    int CheckGroundWetness()
    {
        using namespace Engine;
        std::unique_ptr<Scene, SceneDeleter> scene{ Scene::Create() };
        if (!scene) return Fail("Ground wetness scene creation failed.");
        auto& world = scene->GetRegistry();
        const auto source = world.create();
        auto& weather = world.emplace<SceneWeatherComponent>(source);
        weather.Condition = ESceneWeather::Rain;
        weather.UseImpactWetness = true;
        weather.GroundWetnessWidth = 8.0f;
        weather.TransitionSeconds = 0.0f;
        world.emplace<WorldTransformComponent>(source).worldMatrix = mat4(1.0f);
        const auto advance = [&](float dt)
        {
            UpdateSceneWeather(world, dt);
            UpdateGroundWetness(*scene, dt);
        };
        advance(0.25f);
        const auto* grid = world.ctx().find<GroundWetnessGrid>();
        if (!grid || grid->Water[0].x != 0.0f)
            return Fail("Rain without an impact must leave the ground dry.");
        const vec3 point(-3.9375f, 0.0f, -3.9375f);
        AddRainWetnessImpact(world, point, vec3(0, 1, 0), 1.0f);
        const float initial = grid->Water[0].x;
        AddRainWetnessImpact(world, point, vec3(0, 1, 0), 1.0f);
        if (!(initial > 0.0f && grid->Water[0].x > initial && grid->Water.back().w == 0.0f))
            return Fail("Impacts must accumulate at their position and preserve distant dry cells.");
        const float wet = grid->Water[0].x;
        advance(0.1f);
        if (!(grid->Water[0].x < wet && grid->Water[0].z > 0.0f))
            return Fail("Water must diffuse from a hit toward neighboring dry cells.");
        const auto totalWater = [&]()
        {
            float total = 0.0f;
            for (const auto& water : grid->Water) total += water.x + water.y + water.z + water.w;
            return total;
        };
        const float beforeDrying = totalWater();
        weather.RainIntensity = 0.1f;
        advance(30.0f);
        if (std::abs(totalWater() - beforeDrying * 0.5f) > beforeDrying * 0.001f)
            return Fail("Lower rain intensity must preserve history with a 30-second drying half-life.");
        weather.Condition = ESceneWeather::Clear;
        advance(30.0f);
        if (std::abs(totalWater() - beforeDrying * 0.25f) > beforeDrying * 0.001f)
            return Fail("Drying must continue proportionally after rain stops.");
        weather.GroundWetnessWidth = 0.0f;
        advance(0.25f);
        return world.ctx().find<GroundWetnessGrid>() ? Fail("A disabled ground region must release its history.") : 0;
    }

    int CheckHierarchyFlagRoot()
    {
        std::unique_ptr<Engine::Scene, SceneDeleter> scene{ Engine::Scene::Create() };
        if (!scene) return Fail("Hierarchy flag scene creation failed.");

        auto& world = scene->GetRegistry();
        const auto parent = scene->CreateEntity().GetEntityHandle();
        const auto child = scene->CreateEntity().GetEntityHandle();

        world.emplace<Engine::HierarchyComponent>(parent).children.push_back(child);
        world.emplace<Engine::HierarchyComponent>(child).parent = parent;
        world.emplace<Engine::FlagComponent>(parent).SetActive(false);
        world.emplace<Engine::FlagComponent>(child);

        scene->UpdateHierarchyFlags();
        const auto& flags = world.get<Engine::FlagComponent>(child);
        if (flags.IsActiveInHierarchy() || flags.IsVisibleInHierarchy())
            return Fail("An inactive parent did not suppress child flags.");

        world.remove<Engine::FlagComponent>(parent);
        scene->UpdateHierarchyFlags();

        const auto& refreshedFlags = world.get<Engine::FlagComponent>(child);
        if (!refreshedFlags.IsActiveInHierarchy() || !refreshedFlags.IsVisibleInHierarchy() ||
            refreshedFlags.flags != Engine::EEntityFlag::Default)
            return Fail("Removing parent flags left stale child flags.");

        return 0;
    }

    int CheckTransformRotation()
    {
        Engine::TransformComponent transform;
        const glm::vec3 entered(25.0f, 450.0f, -35.0f);

        if (!transform.SetEulerRotation(entered) || transform.eulerRotation != entered ||
            !SameOrientation(transform.rotation, glm::quat(glm::radians(entered))))
        {
            return Fail("Transform Euler input preservation failed.");
        }

        const glm::quat opposite = -transform.rotation;

        if (!transform.SetLocalRotation(opposite) || transform.eulerRotation != entered)
        {
            return Fail("Transform quaternion sign preservation failed.");
        }

        const glm::vec3 initialEuler(30.0f, 20.0f, 10.0f);
        const glm::vec3 axis(0.0f, 1.0f, 0.0f);
        const glm::quat delta = glm::angleAxis(glm::radians(40.0f), axis);

        if (!transform.SetEulerRotation(initialEuler))
        {
            return Fail("Transform rotation setup failed.");
        }

        const glm::quat initialRotation = transform.rotation;

        if (!transform.RotateLocal(axis, 40.0) ||
            !SameOrientation(transform.rotation, glm::normalize(initialRotation * delta)))
        {
            return Fail("Transform local rotation composition failed.");
        }

        if (!transform.SetEulerRotation(initialEuler) || !transform.RotateParentSpace(axis, 40.0) ||
            !SameOrientation(transform.rotation, glm::normalize(delta * initialRotation)))
        {
            return Fail("Transform parent-space rotation composition failed.");
        }

        if (!transform.SetEulerRotation(glm::vec3(0.0f)) || !transform.RotateParentSpace(axis, 720.0) ||
            glm::length(transform.eulerRotation - glm::vec3(0.0f, 720.0f, 0.0f)) > 0.01f ||
            !SameOrientation(transform.rotation, glm::quat::wxyz(1.0f, 0.0f, 0.0f, 0.0f)))
        {
            return Fail("Transform accumulated rotation failed.");
        }

        const glm::vec3 singularHint(30.0f, 90.0f, 20.0f);
        const glm::quat singularRotation = glm::quat(glm::radians(glm::vec3(31.0f, 90.0f, 20.0f)));

        if (!transform.SetEulerRotation(singularHint) || !transform.SetLocalRotation(singularRotation) ||
            glm::length(transform.eulerRotation - singularHint) > 2.0f ||
            !SameOrientation(transform.rotation, glm::quat(glm::radians(transform.eulerRotation))))
        {
            return Fail("Transform singular Euler hint continuity failed.");
        }

        if (!transform.SetEulerRotation(glm::vec3(0.0f, 45.0f, 0.0f)))
        {
            return Fail("Transform rejection setup failed.");
        }

        const glm::quat savedRotation = transform.rotation;
        const glm::vec3 savedEuler = transform.eulerRotation;

        if (transform.SetLocalRotation(glm::quat::wxyz(0.0f, 0.0f, 0.0f, 0.0f)) ||
            transform.RotateLocal(glm::vec3(0.0f), 10.0) ||
            transform.eulerRotation != savedEuler || !SameOrientation(transform.rotation, savedRotation))
        {
            return Fail("Transform invalid rotation rejection failed.");
        }

        transform.eulerRotation = glm::vec3(0.0f, 10.0f, 0.0f);
        transform.rotation = glm::quat(glm::radians(glm::vec3(0.0f, 90.0f, 0.0f)));

        if (transform.SynchronizeRotation() || transform.eulerRotation != savedEuler ||
            !SameOrientation(transform.rotation, savedRotation))
        {
            return Fail("Transform conflicting rotation recovery failed.");
        }

        std::cout << "Transform rotation API checks passed.\n";

        Engine::TransformComponent archiveSource;
        Engine::TransformComponent archiveRestored;
        const glm::vec3 archiveEuler(25.0f, 450.0f, -35.0f);

        if (!archiveSource.SetEulerRotation(archiveEuler) ||
            !archiveRestored.SetEulerRotation(glm::vec3(0.0f, 720.0f, 0.0f)) ||
            !archiveRestored.RestoreLocalRotation(archiveSource.rotation, archiveSource.eulerRotation) ||
            archiveRestored.eulerRotation != archiveEuler ||
            !SameOrientation(archiveRestored.rotation, archiveSource.rotation))
        {
            return Fail("Transform rotation restoration failed.");
        }

        const glm::vec3 editedEuler(10.0f, 30.0f, 20.0f);
        archiveRestored.eulerRotation = editedEuler;

        if (!archiveRestored.SynchronizeRotation() || archiveRestored.eulerRotation != editedEuler ||
            !SameOrientation(archiveRestored.rotation, glm::quat(glm::radians(editedEuler))))
        {
            return Fail("Transform editing after restoration failed.");
        }

        const auto beforeRestoreFailure = archiveRestored;

        if (archiveRestored.RestoreLocalRotation(glm::quat::wxyz(0.0f, 0.0f, 0.0f, 0.0f), archiveEuler) ||
            archiveRestored.rotation != beforeRestoreFailure.rotation ||
            archiveRestored.eulerRotation != beforeRestoreFailure.eulerRotation)
        {
            return Fail("Invalid restored rotation changed the transform.");
        }

        if (!archiveRestored.RestoreLocalRotation(archiveSource.rotation, glm::vec3(0.0f)) ||
            !SameOrientation(archiveRestored.rotation, archiveSource.rotation) ||
            !SameOrientation(archiveRestored.rotation, glm::quat(glm::radians(archiveRestored.eulerRotation))))
        {
            return Fail("Restored Euler hint correction failed.");
        }

        std::cout << "Transform rotation restore checks passed.\n";

        return 0;
    }
}

namespace
{
    int CheckEntityRemapScopes(const Engine::ReflectionRegistry& registry)
    {
        using Engine::EntityIdRemapContext;
        using Engine::EntityIdRemapScope;

        const auto* previous = EntityIdRemapContext::GetActiveContext();
        const auto source = static_cast<entt::entity>(7);
        const std::unordered_map<entt::entity, std::uint64_t> outerIds{ { source, 0x100000007ULL } };
        const std::unordered_map<entt::entity, std::uint64_t> innerIds{ { source, 42 } };
        EntityIdRemapContext outer{};
        outer.EntityToPersistentId = &outerIds;
        EntityIdRemapContext inner{};
        inner.EntityToPersistentId = &innerIds;

        const auto writesId = [&](std::uint64_t expected, EntityIdRemapContext* explicitContext = nullptr)
        {
            archive::JsonArchive writer;
            if (explicitContext) writer.SetWriteContext(explicitContext);
            const auto result = registry.GetPropertyCodecs().WriteValue(writer, "Target", reflection::ValueView::From(source));
            std::uint64_t id = 0;
            return result && *result && writer.Read("Target", id) && id == expected;
        };

        {
            EntityIdRemapScope outerScope(&outer);
            if (!writesId(outerIds.at(source))) return Fail("Engine codec did not see the caller's 64-bit entity ID.");
            {
                EntityIdRemapScope innerScope(&inner);
                if (!writesId(42) || !writesId(outerIds.at(source), &outer))
                    return Fail("Nested scope or explicit archive context precedence failed.");
            }
            if (!writesId(outerIds.at(source))) return Fail("Nested scope did not restore the outer entity mapping.");
        }
        if (EntityIdRemapContext::GetActiveContext() != previous)
            return Fail("Entity remap scope leaked its context.");
        return 0;
    }

    int CheckUnifiedRegistry(const Engine::ReflectionRegistry& registry)
    {
        const auto& codecs = registry.GetPropertyCodecs();
        if (!codecs.HasCodec(typeid(Engine::SceneEntityReference)) || !codecs.HasCodec(typeid(entt::entity)))
            return Fail("Scene reference codecs were not registered.");
        if (!codecs.HasCodec(typeid(Engine::ColliderShape)) || !codecs.HasCodec(typeid(Engine::Collider2DShape)))
            return Fail("Collider shape codecs were not registered.");

        const auto* camera = registry.FindComponent(std::type_index(typeid(Engine::CameraComponent)));
        const auto* rigidBody = registry.FindComponent(std::type_index(typeid(Engine::RigidBodyComponent)));
        const auto* identity = registry.FindComponent(std::type_index(typeid(Engine::IDComponent)));
        const auto* worldTransform = registry.FindComponent(std::type_index(typeid(Engine::WorldTransformComponent)));
        if (camera == nullptr || camera->ReflectionType == nullptr || rigidBody == nullptr ||
            identity == nullptr || identity->UserAddable || worldTransform == nullptr || worldTransform->UserAddable)
            return Fail("Unified component registration lost a built-in operation or policy.");

        for (const auto& entry : registry.GetComponentEntries())
        {
            if (entry.ReflectionType != registry.GetRegistry().FindType(entry.Type))
                return Fail("Component reflection points outside the owning registry.");
        }

        entt::registry first;
        entt::registry second;
        const auto entity = first.create();
        const auto other = second.create();
        if (!camera->TryAdd(first, entity) || camera->TryAdd(first, entity) || camera->TryAdd(first, entt::null) ||
            !first.all_of<Engine::CameraComponent, Engine::TransformComponent,
                Engine::WorldTransformComponent, Engine::FlagComponent>(entity) || camera->Has(second, other))
            return Fail("Unified component addition lost dependencies, guards or world isolation.");

        const auto* wind = registry.FindComponent(std::type_index(typeid(Engine::WindComponent)));
        const auto* interactor = registry.FindComponent(std::type_index(typeid(Engine::FoliageInteractorComponent)));
        const auto foliageEntity = first.create();
        if (!wind || !interactor || !wind->TryAdd(first, foliageEntity) || !interactor->TryAdd(first, foliageEntity) ||
            !first.all_of<Engine::WindComponent, Engine::FoliageInteractorComponent, Engine::WorldTransformComponent>(foliageEntity))
            return Fail("Foliage components must be editor-addable with a world transform.");

        first.get<Engine::WindComponent>(foliageEntity).Strength = 0.75f;
        first.get<Engine::FoliageInteractorComponent>(foliageEntity).Radius = 2.5f;
        archive::JsonArchive foliageWriter;
        if (!registry.WriteComponent<Engine::WindComponent>(foliageWriter, "Wind", first, foliageEntity) ||
            !registry.WriteComponent<Engine::FoliageInteractorComponent>(foliageWriter, "Interactor", first, foliageEntity) ||
            !registry.ReadComponent<Engine::WindComponent>(foliageWriter, "Wind", second, other) ||
            !registry.ReadComponent<Engine::FoliageInteractorComponent>(foliageWriter, "Interactor", second, other) ||
            second.get<Engine::WindComponent>(other).Strength != 0.75f ||
            second.get<Engine::FoliageInteractorComponent>(other).Radius != 2.5f)
            return Fail("Foliage component archive did not preserve wind strength and interaction radius.");

        const auto* wetness = registry.FindComponent(std::type_index(typeid(Engine::SurfaceWetnessComponent)));
        const auto environmentEntity = first.create();
        if (!wetness || !wetness->TryAdd(first, environmentEntity) || first.all_of<Engine::WorldTransformComponent>(environmentEntity))
            return Fail("Surface wetness must be addable without spatial data.");
        first.get<Engine::SurfaceWetnessComponent>(environmentEntity).Wetness = 0.5f;
        archive::JsonArchive wetnessArchive;
        if (!registry.WriteComponent<Engine::SurfaceWetnessComponent>(wetnessArchive, "Wetness", first, environmentEntity) ||
            !registry.ReadComponent<Engine::SurfaceWetnessComponent>(wetnessArchive, "Wetness", second, other) ||
            second.get<Engine::SurfaceWetnessComponent>(other).Wetness != 0.5f)
            return Fail("Surface wetness must survive the component archive round trip.");

        const auto* weather = registry.FindComponent(std::type_index(typeid(Engine::SceneWeatherComponent)));
        if (!weather || !weather->TryAdd(first, environmentEntity))
            return Fail("Scene weather must be editor-addable.");
        auto& sceneWeather = first.get<Engine::SceneWeatherComponent>(environmentEntity);
        sceneWeather.Condition = Engine::ESceneWeather::Rain;
        sceneWeather.TransitionSeconds = 3.0f;
        sceneWeather.RenderRain = true;
        sceneWeather.RainIntensity = 16.0f;
        sceneWeather.UseImpactWetness = true;
        sceneWeather.GroundWetnessWidth = 8.0f;
        archive::JsonArchive weatherArchive;
        if (!registry.WriteComponent<Engine::SceneWeatherComponent>(weatherArchive, "Weather", first, environmentEntity) ||
            !registry.ReadComponent<Engine::SceneWeatherComponent>(weatherArchive, "Weather", second, other))
            return Fail("Scene weather must support the component archive.");
        const auto& restoredWeather = second.get<Engine::SceneWeatherComponent>(other);
        if (restoredWeather.Condition != Engine::ESceneWeather::Rain || restoredWeather.TransitionSeconds != 3.0f ||
            !restoredWeather.RenderRain || restoredWeather.RainIntensity != 16.0f || !restoredWeather.UseImpactWetness ||
            restoredWeather.GroundWetnessWidth != 8.0f)
            return Fail("The authored weather target and transition time must survive loading.");

        const auto* rainVolume = registry.FindComponent(std::type_index(typeid(Engine::RainVolumeComponent)));
        if (!rainVolume || !rainVolume->TryAdd(first, environmentEntity) || !first.all_of<Engine::WorldTransformComponent>(environmentEntity))
            return Fail("Rain volumes must be editor-addable with a world transform.");

        const auto* wetReceiver = registry.FindComponent(std::type_index(typeid(Engine::SurfaceWetnessReceiverComponent)));
        if (!wetReceiver || !wetReceiver->TryAdd(first, environmentEntity)) return Fail("Wetness receivers must be editor-addable.");
        auto& receiver = first.get<Engine::SurfaceWetnessReceiverComponent>(environmentEntity);
        receiver.Response = Engine::EWetSurfaceResponse::CoatedLeather;
        receiver.Exposure = 0.5f;
        receiver.SurfaceWater = 0.7f;
        archive::JsonArchive receiverArchive;
        if (!registry.WriteComponent<Engine::SurfaceWetnessReceiverComponent>(receiverArchive, "Receiver", first, environmentEntity) ||
            !registry.ReadComponent<Engine::SurfaceWetnessReceiverComponent>(receiverArchive, "Receiver", second, other))
            return Fail("Wetness receivers must support the component archive.");
        const auto& restoredReceiver = second.get<Engine::SurfaceWetnessReceiverComponent>(other);
        if (restoredReceiver.Response != Engine::EWetSurfaceResponse::CoatedLeather ||
            restoredReceiver.Exposure != 0.5f || restoredReceiver.SurfaceWater != 0.0f)
            return Fail("Only authored wetness receiver settings may survive loading.");

        const auto view = registry.GetComponentObject(std::as_const(first), camera->StorageId, entity);
        if (!view.Is<Engine::CameraComponent>() || !view.IsReadOnly() ||
            !registry.GetComponentObject(first, camera->StorageId, entity).Is<Engine::CameraComponent>())
            return Fail("Unified component object access failed.");

        const auto bodyEntity = first.create();
        if (!rigidBody->TryAdd(first, bodyEntity))
            return Fail("Rigid body addition failed.");
        struct UnregisteredStorage { int Value = 0; };
        first.emplace<UnregisteredStorage>(bodyEntity);
        archive::JsonArchive bodyWriter;
        std::string before;
        std::string after;
        if (!bodyWriter.Write("Keep", 17) || !bodyWriter.ToJson(before))
            return Fail("Unregistered storage test setup failed.");
        const auto bodyResult = registry.WriteComponents(bodyWriter, "Components", first, bodyEntity);
        if (bodyResult.Code != archive::ArchiveErrorCode::UnsupportedType ||
            !bodyWriter.ToJson(after) || after != before)
            return Fail("Unsupported component serialization silently succeeded or changed the document.");

        const auto* transform = registry.FindComponent(std::type_index(typeid(Engine::TransformComponent)));
        if (transform == nullptr)
            return Fail("Transform operation binding is missing.");
        entt::registry aliased;
        const auto aliasEntity = aliased.create();
        aliased.storage<Engine::NameComponent>(transform->StorageId).emplace(aliasEntity);
        if (transform->TryAdd(aliased, aliasEntity) ||
            registry.GetComponentObject(aliased, transform->StorageId, aliasEntity).IsValid())
            return Fail("A mismatched EnTT storage was treated as Transform.");

        archive::JsonArchive missing;
        const auto aliasWrite = registry.WriteComponent<Engine::TransformComponent>(
            missing, "Transform", aliased, aliasEntity);
        if (aliasWrite.Code != archive::ArchiveErrorCode::InvalidOperation)
            return Fail("Mismatched storage writing was not rejected before typed access.");
        const auto aliasResult = registry.ReadComponent<Engine::TransformComponent>(
            missing, "Transform", aliased, aliasEntity);
        if (aliasResult.Code != archive::ArchiveErrorCode::InvalidOperation)
            return Fail("Mismatched storage was not rejected before typed access.");

        const auto stopped = registry.ForEachComponent(first, entity,
            [](const reflection::TypeInfo&, const reflection::ObjectView&) { return false; });
        if (stopped != Engine::ComponentVisitResult::Stopped)
            return Fail("Component visitor stop was ignored.");
        return 0;
    }

    template<typename Archive>
    int CheckTransformArchive(const Engine::ReflectionRegistry& registry)
    {
        entt::registry sourceWorld;
        const auto sourceEntity = sourceWorld.create();
        auto& source = sourceWorld.emplace<Engine::TransformComponent>(sourceEntity);
        if (!source.SetLocalPosition(glm::vec3(3.0f, -2.0f, 7.0f)) ||
            !source.SetLocalScale(glm::vec3(-1.0f, 0.0f, 2.0f)) ||
            !source.SetEulerRotation(glm::vec3(25.0f, 450.0f, -35.0f)))
            return Fail("Transform archive setup failed.");

        Archive writer;
        Archive reader;
        std::string document;
        if (!registry.WriteComponent<Engine::TransformComponent>(writer, "Transform", sourceWorld, sourceEntity) ||
            !writer.Encode(document) || !reader.Decode(document))
            return Fail("Transform writing with engine-owned GLM codecs failed.");

        entt::registry restoredWorld;
        const auto restoredEntity = restoredWorld.create();
        if (!registry.ReadComponent<Engine::TransformComponent>(reader, "Transform", restoredWorld, restoredEntity) ||
            !restoredWorld.all_of<Engine::TransformComponent, Engine::WorldTransformComponent,
                Engine::FlagComponent>(restoredEntity))
            return Fail("Transform restoration did not create its required components.");

        auto& restored = restoredWorld.get<Engine::TransformComponent>(restoredEntity);
        if (restored.position != source.position || restored.scale != source.scale ||
            restored.eulerRotation != source.eulerRotation || !SameOrientation(restored.rotation, source.rotation) ||
            !restored.SynchronizeRotation() || restored.eulerRotation != source.eulerRotation)
            return Fail("Transform restoration lost values or rotation cache consistency.");

        archive::JsonArchive invalid;
        if (!invalid.Parse(R"({"Transform":{"position":[1,2,3],"rotation":[0,0,0,0],)"
            R"("eulerRotation":[0,90,0],"scale":[1,1,1]}})"))
            return Fail("Invalid quaternion test setup failed.");
        const auto previous = restored;
        const auto previousMatrix = restoredWorld.get<Engine::WorldTransformComponent>(restoredEntity).worldMatrix;
        const auto rejected = registry.ReadComponent<Engine::TransformComponent>(
            invalid, "Transform", restoredWorld, restoredEntity);
        if (rejected.Code != archive::ArchiveErrorCode::InvalidValue ||
            restored.position != previous.position || restored.scale != previous.scale ||
            restored.rotation != previous.rotation || restored.eulerRotation != previous.eulerRotation ||
            restoredWorld.get<Engine::WorldTransformComponent>(restoredEntity).worldMatrix != previousMatrix)
            return Fail("Invalid Transform changed the existing component or world matrix.");

        const auto emptyEntity = restoredWorld.create();
        const auto emptyRejected = registry.ReadComponent<Engine::TransformComponent>(
            invalid, "Transform", restoredWorld, emptyEntity);
        if (emptyRejected.Code != archive::ArchiveErrorCode::InvalidValue ||
            restoredWorld.any_of<Engine::TransformComponent, Engine::WorldTransformComponent,
                Engine::FlagComponent>(emptyEntity))
            return Fail("Invalid Transform created component dependencies.");

        if (!SameMatrix(restoredWorld.get<Engine::WorldTransformComponent>(restoredEntity).worldMatrix,
            source.GetLocalMatrix()))
            return Fail("Single Transform restoration did not update the world matrix immediately.");

        return 0;
    }
}

int main()
{
    if (CheckTransformRotation() != 0)
    {
        return 1;
    }

    using VisitResult = Engine::ComponentVisitResult;
    using AccessError = reflection::PropertyAccessError;

    struct ReflectionLifetime
    {
        ~ReflectionLifetime() { Engine::ReflectionRegistry::Destroy(); }
    } lifetime;
    const auto* engineRegistry = Engine::ReflectionRegistry::Create();
    const auto* registry = engineRegistry != nullptr ? &engineRegistry->GetRegistry() : nullptr;

    if (registry == nullptr || registry->FindType<Engine::NameComponent>() == nullptr ||
        registry->FindType<Engine::TransformComponent>() == nullptr)
    {
        return Fail("Engine core reflection lookup failed.");
    }

    if (CheckGroundWetness() != 0 || CheckHierarchyFlagRoot() != 0 ||
        CheckUnifiedRegistry(*engineRegistry) != 0 ||
        CheckEntityRemapScopes(*engineRegistry) != 0 ||
        CheckTransformArchive<archive::JsonArchive>(*engineRegistry) != 0 ||
        CheckTransformArchive<archive::BeveArchive>(*engineRegistry) != 0)
        return 1;

    std::unique_ptr<Engine::Scene, SceneDeleter> scene{ Engine::Scene::Create() };
    std::unique_ptr<Engine::Scene, SceneDeleter> otherScene{ Engine::Scene::Create() };

    if (!scene || !otherScene)
    {
        return Fail("Scene creation failed.");
    }

    auto& entity = scene->CreateEntity();
    auto& foreignEntity = otherScene->CreateEntity();
    scene->AddComponent<Engine::NameComponent>(entity);
    scene->AddComponent<Engine::TransformComponent>(entity);

    const std::wstring expectedName = L"Reflected entity";
    std::size_t visited = 0;
    bool valid = true;

    const auto edited = scene->ForEachReflectedComponent(entity,
        [&](const reflection::TypeInfo& type, const reflection::ObjectView& object)
        {
            ++visited;
            valid = valid && !object.IsReadOnly();

            if (object.Is<Engine::NameComponent>())
            {
                const auto* property = type.FindProperty("name");
                valid = valid && property != nullptr &&
                    property->TryWriteValue(object, reflection::ValueView::From(expectedName)) == AccessError::None;
            }
            else if (object.Is<Engine::TransformComponent>())
            {
                const auto* property = type.FindProperty("eulerRotation");
                const glm::vec3 expectedEuler(0.0f, 450.0f, 0.0f);

                valid = valid && property != nullptr &&
                    property->TryWriteValue(object, reflection::ValueView::From(expectedEuler)) == AccessError::None;

                auto& transform = scene->GetComponent<Engine::TransformComponent>(entity);

                valid = valid && transform.SynchronizeRotation() &&
                    transform.eulerRotation == expectedEuler &&
                    SameOrientation(transform.rotation, glm::quat(glm::radians(expectedEuler)));
            }

            return valid;
        });

    if (edited != VisitResult::Completed || !valid || visited != 3 ||
        !scene->HasComponent<Engine::IDComponent>(entity) ||
        scene->GetComponent<Engine::IDComponent>(entity).id == 0 ||
        scene->GetComponent<Engine::NameComponent>(entity).name != expectedName)
    {
        return Fail("Scene reflected editing failed.");
    }

    const Engine::Scene& constScene = *scene;
    visited = 0;
    valid = true;

    const auto readOnly = constScene.ForEachReflectedComponent(entity,
        [&](const reflection::TypeInfo& type, const reflection::ObjectView& object)
        {
            ++visited;
            valid = valid && object.IsReadOnly();

            if (object.Is<Engine::NameComponent>())
            {
                const auto* property = type.FindProperty("name");
                valid = valid && property != nullptr &&
                    property->TryWriteValue(object, reflection::ValueView::From(expectedName)) ==
                    AccessError::ReadOnlyObject;
            }

            return valid;
        });

    if (readOnly != VisitResult::Completed || !valid || visited != 3)
    {
        return Fail("Scene const reflection access failed.");
    }

    visited = 0;

    const auto foreign = scene->ForEachReflectedComponent(foreignEntity,
        [&](const reflection::TypeInfo&, const reflection::ObjectView&)
        {
            ++visited;
            return true;
        });

    if (foreign != VisitResult::InvalidEntity || visited != 0)
    {
        return Fail("Scene foreign entity guard failed.");
    }

    otherScene->AddComponent<Engine::NameComponent>(foreignEntity);

    archive::JsonArchive writer;
    std::string document;

    const auto writeResult = engineRegistry->WriteComponent<Engine::NameComponent>(
        writer, "Name", constScene.GetRegistry(), entity.GetEntityHandle());

    if (!writeResult || !writer.ToJson(document))
    {
        return Fail("Scene NameComponent writing failed.");
    }

    archive::JsonArchive reader;

    if (!reader.Parse(document))
    {
        return Fail("Scene NameComponent document parsing failed.");
    }

    auto readResult = engineRegistry->ReadComponent<Engine::NameComponent>(
        reader, "Name", otherScene->GetRegistry(), foreignEntity.GetEntityHandle());

    auto& restoredName = otherScene->GetComponent<Engine::NameComponent>(foreignEntity);

    if (!readResult || restoredName.name != expectedName)
    {
        return Fail("Scene NameComponent round-trip failed.");
    }

    const std::wstring beforeName = restoredName.name;
    archive::JsonArchive invalidReader;

    if (!invalidReader.Parse(R"({"Name":{"name":42}})"))
    {
        return Fail("Scene invalid-name document parsing failed.");
    }

    readResult = engineRegistry->ReadComponent<Engine::NameComponent>(
        invalidReader, "Name", otherScene->GetRegistry(), foreignEntity.GetEntityHandle());

    if (readResult.Code != archive::ArchiveErrorCode::InvalidValue ||
        readResult.Field != "name" || restoredName.name != beforeName)
    {
        return Fail("Scene NameComponent invalid-field rollback failed.");
    }

    archive::JsonArchive missingReader;

    if (!missingReader.Parse(R"({"Name":{}})"))
    {
        return Fail("Scene missing-name document parsing failed.");
    }

    readResult = engineRegistry->ReadComponent<Engine::NameComponent>(
        missingReader, "Name", otherScene->GetRegistry(), foreignEntity.GetEntityHandle());

    if (readResult.Code != archive::ArchiveErrorCode::MissingField ||
        readResult.Field != "name" || restoredName.name != beforeName)
    {
        return Fail("Scene NameComponent missing-field rollback failed.");
    }

    auto& emptyEntity = otherScene->CreateEntity();

    readResult = engineRegistry->ReadComponent<Engine::NameComponent>(
        invalidReader, "Name", otherScene->GetRegistry(), emptyEntity.GetEntityHandle());

    if (readResult.Code != archive::ArchiveErrorCode::InvalidValue ||
        otherScene->HasComponent<Engine::NameComponent>(emptyEntity))
    {
        return Fail("Invalid data created a component.");
    }

    readResult = engineRegistry->ReadComponent<Engine::NameComponent>(
        missingReader, "Name", otherScene->GetRegistry(), emptyEntity.GetEntityHandle());

    if (readResult.Code != archive::ArchiveErrorCode::MissingField ||
        otherScene->HasComponent<Engine::NameComponent>(emptyEntity))
    {
        return Fail("Missing data created a component.");
    }

    archive_reflection::PropertyCodecs rejectingCodecs;
    if (!rejectingCodecs.Register<std::wstring>(
        [](archive::IArchive& ar, std::string_view key, const std::wstring& value) { return ar.Write(key, value); },
        [](const archive::IArchive&, std::string_view key, std::wstring& value) -> archive::ArchiveResult
        {
            value = L"Rejected";
            return { archive::ArchiveErrorCode::InvalidValue, std::string(key) };
        }))
        return Fail("Rejecting codec registration failed.");

    readResult = engineRegistry->ReadComponent<Engine::NameComponent>(
        reader, "Name", otherScene->GetRegistry(), emptyEntity.GetEntityHandle(), &rejectingCodecs);

    if (readResult.Code != archive::ArchiveErrorCode::InvalidValue ||
        otherScene->HasComponent<Engine::NameComponent>(emptyEntity))
    {
        return Fail("A failed codec created a component.");
    }

    readResult = engineRegistry->ReadComponent<Engine::NameComponent>(
        reader, "Name", otherScene->GetRegistry(), emptyEntity.GetEntityHandle());

    if (!readResult || !otherScene->HasComponent<Engine::NameComponent>(emptyEntity))
    {
        return Fail("Component creation during restoration failed.");
    }

    if (otherScene->GetComponent<Engine::NameComponent>(emptyEntity).name != expectedName)
    {
        return Fail("Created component contains incorrect data.");
    }

    std::cout << "Scene NameComponent creation checks passed.\n";

    readResult = engineRegistry->ReadComponent<Engine::NameComponent>(
        reader, "Name", otherScene->GetRegistry(), entt::null);

    if (readResult.Code != archive::ArchiveErrorCode::InvalidOperation)
    {
        return Fail("Scene invalid-entity archive guard failed.");
    }

    std::cout << "Scene NameComponent archive checks passed.\n";

    std::cout << "Engine core reflection integration checks passed.\n";
    std::cout << "Scene component reflection checks passed.\n";
    std::cout << "Scene foreign entity guard checks passed.\n";
    std::cout << "Scene reflected rotation editing checks passed.\n";

    scene->AddComponent<Engine::WorldTransformComponent>(entity);

    archive_reflection::PropertyCodecs codecs;

    if (!codecs.Register<glm::vec3>(archive_glm::WriteVec3, archive_glm::ReadVec3) ||
        !codecs.Register<glm::quat>(archive_glm::WriteQuat, archive_glm::ReadQuat))
    {
        return Fail("GLM archive codec registration failed.");
    }

    archive::JsonArchive entityWriter;
    std::string entityDocument;

    if (!engineRegistry->WriteComponents(
        entityWriter, "Components", constScene.GetRegistry(), entity.GetEntityHandle(), &codecs) ||
        !entityWriter.ToJson(entityDocument))
    {
        return Fail("Entity component writing failed.");
    }

    archive::JsonArchive entityReader;

    std::cout << entityDocument << '\n';

    if (!entityReader.Parse(entityDocument) || !entityReader.BeginReadObject("Components"))
    {
        return Fail("Entity component document parsing failed.");
    }

    const auto* nameType = registry->FindType<Engine::NameComponent>();
    const auto* transformType = registry->FindType<Engine::TransformComponent>();
    const auto* worldType = registry->FindType<Engine::WorldTransformComponent>();

    if (nameType == nullptr || transformType == nullptr || worldType == nullptr)
    {
        return Fail("Entity component type lookup failed.");
    }

    bool hasName = false;
    bool hasTransform = false;
    bool hasWorld = false;

    if (!entityReader.HasField(nameType->QualifiedName, hasName) ||
        !entityReader.HasField(transformType->QualifiedName, hasTransform) ||
        !entityReader.HasField(worldType->QualifiedName, hasWorld) ||
        !entityReader.EndObject() || !hasName || !hasTransform || hasWorld)
    {
        return Fail("Entity component serialization policy failed.");
    }

    const archive_reflection::PropertyCodecs emptyCodecs;
    const auto failedWrite = engineRegistry->WriteComponents(
        entityWriter, "Components", constScene.GetRegistry(), entity.GetEntityHandle(), &emptyCodecs);
    std::string afterFailure;

    if (failedWrite.Code != archive::ArchiveErrorCode::UnsupportedType ||
        !entityWriter.ToJson(afterFailure) || afterFailure != entityDocument)
    {
        return Fail("Entity component failed-write rollback failed.");
    }

    const auto invalidWrite = engineRegistry->WriteComponents(
        entityWriter, "Components", constScene.GetRegistry(), entt::null, &codecs);

    if (invalidWrite.Code != archive::ArchiveErrorCode::InvalidOperation ||
        !entityWriter.ToJson(afterFailure) || afterFailure != entityDocument)
    {
        return Fail("Entity component invalid-entity guard failed.");
    }

    std::cout << "Entity component archive checks passed.\n";

    return 0;
}
