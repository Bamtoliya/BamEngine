#include "PropertyDiffTransaction.h"
#include "Scene.h"
#include "WorldComponents.h"
#include "RenderComponents.h"
#include "TerrainComponent.h"
#include "PhysicsComponent.h"
#include "TransformSystem.h"
#include "ReflectionEditState.h"
#include "ReflectionRegistry.h"
#include <archive/JsonArchive.h>
#include <glaze/json.hpp>
#include <reflection_archive/ReflectionArchiveAdapter.h>
#include <algorithm>
#include <utility>

namespace
{
    using JsonNode = archive::detail::ArchiveValue;

    bool SplitFirstSegment(std::string_view path, std::string_view& outHead, std::string_view& outTail)
    {
        if (path.empty()) return false;
        const std::size_t dot = path.find('.');
        if (dot == std::string_view::npos)
        {
            outHead = path;
            outTail = {};
            return true;
        }
        outHead = path.substr(0, dot);
        outTail = path.substr(dot + 1);
        return !outHead.empty();
    }

    const reflection::PropertyInfo* FindPropertyInHierarchy(const reflection::TypeInfo& type,
        const reflection::Registry& registry, std::string_view name)
    {
        if (const auto* prop = type.FindProperty(std::string(name)))
            return prop;
        for (const auto& base : type.Bases)
        {
            const auto* baseType = registry.FindType(base.GetBaseCppType());
            if (!baseType && !base.TypeName.empty())
                baseType = registry.FindType(base.TypeName);
            if (baseType)
            {
                if (const auto* prop = FindPropertyInHierarchy(*baseType, registry, name))
                    return prop;
            }
        }
        return nullptr;
    }

    void UpdateTransformSubtree(entt::registry& world, entt::entity entity, const Engine::mat4& parentWorld, int depth = 0)
    {
        if (depth > 256 || !world.valid(entity)) return;
        auto* transform = world.try_get<Engine::TransformComponent>(entity);
        auto* worldTransform = world.try_get<Engine::WorldTransformComponent>(entity);
        if (!transform || !worldTransform) return;
        if (!Engine::TransformSystem::UpdateWorld(*transform, parentWorld, *worldTransform)) return;

        if (auto* lwp = world.try_get<Engine::LargeWorldPositionComponent>(entity);
            lwp && lwp->SyncFromLocalTransform)
        {
            const Engine::LargeWorldOrigin activeOrigin = Engine::GetWorldOrigin(world);
            lwp->WorldPosition = activeOrigin.ToWorldDouble(glm::vec3(worldTransform->worldMatrix[3]));
        }

        if (const auto* hierarchy = world.try_get<Engine::HierarchyComponent>(entity))
        {
            const Engine::mat4 currentWorld = worldTransform->worldMatrix;
            for (entt::entity child : hierarchy->children)
                UpdateTransformSubtree(world, child, currentWorld, depth + 1);
        }
    }

    void InvalidateComponentCaches(entt::registry& world, entt::entity entity, entt::id_type componentTypeId)
    {
        const auto& registry = Engine::ReflectionRegistry::Get();
        const auto* entry = registry.FindComponent(componentTypeId);
        if (!entry) return;

        if (entry->Type == std::type_index(typeid(Engine::TransformComponent)))
        {
            Engine::mat4 parentWorld(1.0f);
            if (const auto* hierarchy = world.try_get<Engine::HierarchyComponent>(entity);
                hierarchy && hierarchy->parent != entt::null)
            {
                if (!Engine::TransformSystem::TryGetWorldMatrix(world, hierarchy->parent, parentWorld))
                {
                    Engine::TransformSystem::UpdateHierarchy(world);
                    return;
                }
            }
            UpdateTransformSubtree(world, entity, parentWorld);
        }
        else if (entry->Type == std::type_index(typeid(Engine::CameraComponent)))
        {
            if (auto* value = world.try_get<Engine::CameraComponent>(entity)) value->InvalidateCache();
        }
        else if (entry->Type == std::type_index(typeid(Engine::LightComponent)))
        {
            if (auto* value = world.try_get<Engine::LightComponent>(entity)) value->InvalidateCache();
        }
        else if (entry->Type == std::type_index(typeid(Engine::ColliderComponent)))
        {
            if (auto* value = world.try_get<Engine::ColliderComponent>(entity)) value->MarkDirty();
        }
        else if (entry->Type == std::type_index(typeid(Engine::Collider2DComponent)))
        {
            if (auto* value = world.try_get<Engine::Collider2DComponent>(entity)) value->MarkDirty();
        }
        else if (entry->Type == std::type_index(typeid(Engine::TerrainComponent)))
        {
            if (auto* value = world.try_get<Engine::TerrainComponent>(entity))
            {
                value->MarkHeightDirty();
                value->MarkSplatDirty();
                value->MarkAttributeDirty();
                value->MarkWaterDirty();
            }
        }
    }

    bool ExtractFieldJson(const archive::JsonArchive& doc, std::string_view key, std::string& outJson)
    {
        std::string fullJson;
        if (!doc.ToJson(fullJson)) return false;

        JsonNode root;
        if (glz::read_json(root, fullJson) || !root.is_object()) return false;
        const auto& obj = root.get_object();
        const auto found = obj.find(std::string(key));
        if (found == obj.end()) return false;

        return !glz::write_json(found->second, outJson);
    }

    bool WrapFieldJson(std::string_view key, std::string_view valueJson, std::string& outObjectJson)
    {
        JsonNode valueNode;
        std::string valueCopy(valueJson);
        if (glz::read_json(valueNode, valueCopy)) return false;

        JsonNode root;
        root.data = JsonNode::object_t{};
        root.get_object()[std::string(key)] = std::move(valueNode);
        return !glz::write_json(root, outObjectJson);
    }

    bool ExtractNestedValue(const JsonNode& node, std::string_view path, const JsonNode*& outNode)
    {
        std::string_view head, tail;
        if (!SplitFirstSegment(path, head, tail)) return false;
        if (!node.is_object()) return false;
        const auto& obj = node.get_object();
        const auto found = obj.find(std::string(head));
        if (found == obj.end()) return false;
        if (tail.empty())
        {
            outNode = &found->second;
            return true;
        }
        return ExtractNestedValue(found->second, tail, outNode);
    }

    bool PatchNestedValue(JsonNode& node, std::string_view path, JsonNode newValue)
    {
        std::string_view head, tail;
        if (!SplitFirstSegment(path, head, tail)) return false;
        if (!node.is_object()) return false;
        auto& obj = node.get_object();
        if (tail.empty())
        {
            obj[std::string(head)] = std::move(newValue);
            return true;
        }
        const auto found = obj.find(std::string(head));
        if (found == obj.end()) return false;
        return PatchNestedValue(found->second, tail, std::move(newValue));
    }
}

namespace Editor
{
    PropertyDiffCommand::PropertyDiffCommand(Engine::Scene& scene, uint64 entityId, entt::id_type componentTypeId,
        std::string propertyPath, std::string beforeJson, std::string afterJson, std::string label)
        : EditorCommand(std::move(label)), m_Scene(&scene), m_EntityId(entityId),
          m_ComponentTypeId(componentTypeId), m_PropertyPath(std::move(propertyPath)),
          m_BeforeJson(std::move(beforeJson)), m_AfterJson(std::move(afterJson))
    {
        m_Scene->AddRef();
    }

    PropertyDiffCommand::~PropertyDiffCommand()
    {
        if (m_Scene)
        {
            m_Scene->Release();
            m_Scene = nullptr;
        }
    }

    PropertyDiffCommand::PropertyDiffCommand(const PropertyDiffCommand& other)
        : EditorCommand(other.Label()), m_Scene(other.m_Scene), m_EntityId(other.m_EntityId),
          m_ComponentTypeId(other.m_ComponentTypeId), m_PropertyPath(other.m_PropertyPath),
          m_BeforeJson(other.m_BeforeJson), m_AfterJson(other.m_AfterJson)
    {
        if (m_Scene) m_Scene->AddRef();
    }

    PropertyDiffCommand& PropertyDiffCommand::operator=(const PropertyDiffCommand& other)
    {
        if (this == &other) return *this;
        if (other.m_Scene) other.m_Scene->AddRef();
        if (m_Scene) m_Scene->Release();
        m_Scene = other.m_Scene;
        m_EntityId = other.m_EntityId;
        m_ComponentTypeId = other.m_ComponentTypeId;
        m_PropertyPath = other.m_PropertyPath;
        m_BeforeJson = other.m_BeforeJson;
        m_AfterJson = other.m_AfterJson;
        return *this;
    }

    PropertyDiffCommand::PropertyDiffCommand(PropertyDiffCommand&& other) noexcept
        : EditorCommand(other.Label()), m_Scene(std::exchange(other.m_Scene, nullptr)),
          m_EntityId(other.m_EntityId), m_ComponentTypeId(other.m_ComponentTypeId),
          m_PropertyPath(std::move(other.m_PropertyPath)),
          m_BeforeJson(std::move(other.m_BeforeJson)), m_AfterJson(std::move(other.m_AfterJson))
    {
    }

    PropertyDiffCommand& PropertyDiffCommand::operator=(PropertyDiffCommand&& other) noexcept
    {
        if (this == &other) return *this;
        if (m_Scene) m_Scene->Release();
        m_Scene = std::exchange(other.m_Scene, nullptr);
        m_EntityId = other.m_EntityId;
        m_ComponentTypeId = other.m_ComponentTypeId;
        m_PropertyPath = std::move(other.m_PropertyPath);
        m_BeforeJson = std::move(other.m_BeforeJson);
        m_AfterJson = std::move(other.m_AfterJson);
        return *this;
    }

    bool PropertyDiffCommand::Execute()
    {
        return m_Scene != nullptr &&
            ApplyPropertyJson(*m_Scene, m_EntityId, m_ComponentTypeId, m_PropertyPath, m_AfterJson);
    }

    bool PropertyDiffCommand::Undo()
    {
        return m_Scene != nullptr &&
            ApplyPropertyJson(*m_Scene, m_EntityId, m_ComponentTypeId, m_PropertyPath, m_BeforeJson);
    }

    bool PropertyDiffCommand::CanMergeWith(Engine::Scene* scene, uint64 entityId, entt::id_type componentTypeId,
        std::string_view propertyPath, std::string_view label) const
    {
        return m_Scene == scene && m_EntityId == entityId && m_ComponentTypeId == componentTypeId &&
            m_PropertyPath == propertyPath && Label() == label;
    }

    void PropertyDiffCommand::MergeAfter(std::string afterJson)
    {
        m_AfterJson = std::move(afterJson);
    }

    void PropertyDiffCommand::RebindScene(Engine::Scene* nextScene)
    {
        if (m_Scene == nextScene) return;
        if (nextScene) nextScene->AddRef();
        if (m_Scene) m_Scene->Release();
        m_Scene = nextScene;
    }

    std::size_t PropertyDiffCommand::EstimateMemoryBytes() const
    {
        return sizeof(*this) + m_PropertyPath.capacity() + m_BeforeJson.capacity() + m_AfterJson.capacity() + Label().capacity();
    }

    bool PropertyDiffCommand::CapturePropertyJson(const Engine::Scene& scene, entt::entity entity,
        entt::id_type componentTypeId, std::string_view propertyPath, std::string& outJson)
    {
        if (!Engine::ReflectionRegistry::IsCreated()) return false;
        const auto& world = scene.GetRegistry();
        if (!world.valid(entity)) return false;

        const auto& reflectionRegistry = Engine::ReflectionRegistry::Get();
        const auto* entry = reflectionRegistry.FindComponent(componentTypeId);
        if (!entry || !entry->ReflectionType || !entry->Has || !entry->View || !entry->Has(world, entity))
            return false;

        std::string_view rootPropName, nestedPath;
        if (!SplitFirstSegment(propertyPath, rootPropName, nestedPath))
            return false;

        const auto& registry = reflectionRegistry.GetRegistry();
        const auto* property = FindPropertyInHierarchy(*entry->ReflectionType, registry, rootPropName);
        if (!property) return false;

        const auto object = entry->View(world, entity);
        if (!object.IsValid()) return false;

        archive::JsonArchive ar;
        const auto& codecs = reflectionRegistry.GetPropertyCodecs();
        if (!archive_reflection::detail::WriteProperty(ar, *property, object, &registry, &codecs))
            return false;

        std::string rootPropJson;
        if (!ExtractFieldJson(ar, property->Name, rootPropJson))
            return false;

        if (nestedPath.empty())
        {
            outJson = std::move(rootPropJson);
            return true;
        }

        JsonNode rootNode;
        if (glz::read_json(rootNode, rootPropJson)) return false;
        const JsonNode* target = nullptr;
        if (!ExtractNestedValue(rootNode, nestedPath, target) || !target) return false;
        return !glz::write_json(*target, outJson);
    }

    bool PropertyDiffCommand::ApplyPropertyJson(Engine::Scene& scene, uint64 entityId,
        entt::id_type componentTypeId, std::string_view propertyPath, std::string_view valueJson)
    {
        if (!Engine::ReflectionRegistry::IsCreated() || entityId == 0) return false;
        const auto entityWrapper = scene.FindEntityById(entityId);
        if (!entityWrapper) return false;
        const entt::entity entity = entityWrapper.GetEntityHandle();

        auto& world = scene.GetRegistry();
        const auto& reflectionRegistry = Engine::ReflectionRegistry::Get();
        const auto* entry = reflectionRegistry.FindComponent(componentTypeId);
        if (!entry || !entry->ReflectionType || !entry->Has || !entry->Edit || !entry->Has(world, entity))
            return false;

        std::string_view rootPropName, nestedPath;
        if (!SplitFirstSegment(propertyPath, rootPropName, nestedPath))
            return false;

        const auto& registry = reflectionRegistry.GetRegistry();
        const auto* property = FindPropertyInHierarchy(*entry->ReflectionType, registry, rootPropName);
        if (!property || !property->CanWrite()) return false;

        std::string rootValueJson;
        if (nestedPath.empty())
        {
            rootValueJson.assign(valueJson);
        }
        else
        {
            if (!CapturePropertyJson(scene, entity, componentTypeId, rootPropName, rootValueJson))
                return false;
            JsonNode rootNode;
            if (glz::read_json(rootNode, rootValueJson)) return false;
            JsonNode patchNode;
            std::string patchCopy(valueJson);
            if (glz::read_json(patchNode, patchCopy)) return false;
            if (!PatchNestedValue(rootNode, nestedPath, std::move(patchNode))) return false;
            rootValueJson.clear();
            if (glz::write_json(rootNode, rootValueJson)) return false;
        }

        std::string wrappedJson;
        if (!WrapFieldJson(property->Name, rootValueJson, wrappedJson))
            return false;

        archive::JsonArchive ar;
        if (!ar.Parse(wrappedJson)) return false;

        auto object = entry->Edit(world, entity);
        if (!object.IsValid()) return false;

        const auto& codecs = reflectionRegistry.GetPropertyCodecs();
        if (!archive_reflection::detail::ReadProperty(ar, *property, object, &registry, &codecs))
            return false;

        if (auto* state = world.ctx().find<ReflectionSceneEditState>())
        {
            if (auto found = state->Entities.find(entity); found != state->Entities.end())
            {
                if (auto compIt = found->second.Components.find(entry->ReflectionType->QualifiedName);
                    compIt != found->second.Components.end())
                {
                    compIt->second.TextBuffers.clear();
                }
            }
        }

        InvalidateComponentCaches(world, entity, componentTypeId);
        return true;
    }
}
