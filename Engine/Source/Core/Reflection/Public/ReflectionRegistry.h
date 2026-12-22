#pragma once

#include "Types.h"
#include "Base.h"
#include "ComponentEnable.h"
#include <reflection/Registry.h>
#include <reflection_archive/PropertyArchiveCodecs.h>
#include <entt/entity/registry.hpp>

#include <functional>
#include <span>
#include <string>
#include <typeindex>
#include <unordered_set>
#include <vector>

BEGIN(Engine)
struct DeferredComponentTransformUpdate {};

enum class ComponentVisitResult { Completed, Stopped, InvalidEntity, NotInitialized };
using ComponentVisitor = std::function<bool(const reflection::TypeInfo&, const reflection::ObjectView&)>;

struct ComponentReflectionEntry
{
    using AddFunc = bool (*)(entt::registry&, entt::entity);
    using WriteFunc = archive::ArchiveResult (*)(archive::IArchive&, std::string_view,
        const entt::registry&, entt::entity, const ComponentReflectionEntry&, const reflection::Registry&,
        const archive_reflection::PropertyCodecs*);
    using ReadFunc = archive::ArchiveResult (*)(const archive::IArchive&, std::string_view,
        entt::registry&, entt::entity, const ComponentReflectionEntry&, const reflection::Registry&,
        const archive_reflection::PropertyCodecs*);

    std::type_index Type{ typeid(void) };
    entt::id_type StorageId = 0;
    std::string_view StorageTypeName;
    std::string Name;
    std::string Category;
    std::string Owner;
    const reflection::TypeInfo* ReflectionType = nullptr;
    bool UserAddable = true;
    bool Disableable = true;
    bool (*Has)(const entt::registry&, entt::entity) = nullptr;
    AddFunc Add = nullptr;
    reflection::ObjectView (*Edit)(entt::registry&, entt::entity) = nullptr;
    reflection::ObjectView (*View)(const entt::registry&, entt::entity) = nullptr;
    reflection::ObjectView(*Default)() = nullptr;
    WriteFunc Write = nullptr;
    ReadFunc Read = nullptr;
    bool (*Copy)(const entt::registry&, entt::entity, entt::registry&, entt::entity) = nullptr;
    void (*Remove)(entt::registry&, entt::entity) = nullptr;
    void (*ClearFromWorld)(entt::registry&) = nullptr;
    void (*SetEnabledState)(entt::registry&, entt::entity, bool) = nullptr;

    [[nodiscard]] ENGINE_API const reflection::PropertyInfo* FindEnableProperty() const;
    [[nodiscard]] ENGINE_API bool CanDisable() const;
    [[nodiscard]] ENGINE_API bool IsEnabled(const entt::registry& world, entt::entity entity) const;
    ENGINE_API bool SetEnabled(entt::registry& world, entt::entity entity, bool enabled) const;

    ENGINE_API void EnsureDependencies(entt::registry& world, entt::entity entity) const;

    [[nodiscard]] bool TryAdd(entt::registry& world, entt::entity entity) const
    {
        if (!world.valid(entity) || !MatchesStorage(world) || Has == nullptr || Add == nullptr || Has(world, entity))
            return false;

        // 필수 의존 컴포넌트(RequireComponents)가 정의되어 있다면 먼저 안전하게 추가!
        EnsureDependencies(world, entity);

        return Add(world, entity) && world.valid(entity) && Has(world, entity);
    }

    [[nodiscard]] bool MatchesStorage(const entt::registry& world) const
    {
        const auto* storage = world.storage(StorageId);
        return storage == nullptr ||
            (storage->info().hash() == StorageId && storage->info().name() == StorageTypeName);
    }
};

namespace detail
{
    template<typename T>
    inline bool DefaultAddComponent(entt::registry& world, entt::entity entity)
    {
        if (!world.valid(entity) || world.all_of<T>(entity)) return false;
        if constexpr (std::is_default_constructible_v<T>) {
            world.emplace<T>(entity);
            return true;
        }
        return false;
    }
    template<typename T>
    inline Engine::ComponentReflectionEntry BuildComponentEntry(
        const reflection::Registry& registry,
        std::string name, std::string category,
        Engine::ComponentReflectionEntry::AddFunc add = nullptr,
        bool userAddable = true)
    {
        Engine::ComponentReflectionEntry entry;
        entry.Type = std::type_index(typeid(T));
        entry.StorageId = entt::type_hash<T>::value();
        entry.StorageTypeName = entt::type_id<T>().name();
        entry.Name = std::move(name);
        entry.Category = std::move(category);
        entry.ReflectionType = registry.FindType<T>();
        entry.UserAddable = userAddable;
        entry.Has = [](const entt::registry& world, entt::entity entity) {
            const auto* storage = world.storage(entt::type_hash<T>::value());
            const auto& type = entt::type_id<T>();
            return world.valid(entity) && storage != nullptr && storage->info().hash() == type.hash() &&
                storage->info().name() == type.name() && storage->contains(entity);
            };
        entry.Add = add != nullptr ? add : &DefaultAddComponent<T>;
        entry.Edit = [](entt::registry& world, entt::entity entity) -> reflection::ObjectView {
            if constexpr (entt::component_traits<T>::page_size != 0) {
                auto* comp = world.try_get<T>(entity);
                return comp ? reflection::ObjectView::From(*comp) : reflection::ObjectView{};
            }
            return {};
            };
        entry.View = [](const entt::registry& world, entt::entity entity) -> reflection::ObjectView {
            if constexpr (entt::component_traits<T>::page_size != 0) {
                const auto* comp = world.try_get<T>(entity);
                return comp ? reflection::ObjectView::From(*comp) : reflection::ObjectView{};
            }
            return {};
            };
        if constexpr (std::is_default_constructible_v<T>) {
            entry.Default = []() -> reflection::ObjectView {
                static const T s_Default{};
                return reflection::ObjectView::From(s_Default);
                };
        }
        entry.SetEnabledState = &SetComponentEnabled<T>;
        entry.Copy = [](const entt::registry& source, entt::entity from, entt::registry& target, entt::entity to) {
            if constexpr (std::is_copy_constructible_v<T> && std::is_copy_assignable_v<T>) {
                if (!source.valid(from) || !target.valid(to) || !source.all_of<T>(from)) return false;
                if constexpr (entt::component_traits<T>::page_size == 0) target.emplace_or_replace<T>(to);
                else target.emplace_or_replace<T>(to, source.get<T>(from));
                SetComponentEnabled<T>(target, to, IsComponentEnabled(source, from, entt::type_hash<T>::value()));
                return true;
            }
            return false;
            };
        entry.Remove = [](entt::registry& world, entt::entity entity) { world.remove<T>(entity); };
        entry.ClearFromWorld = [](entt::registry& world)
        {
            world.clear<T>();
            (void)world.reset(entt::type_hash<T>::value());
        };
        return entry;
    }
}

struct ComponentAssetPathBinding
{
    using CollectFunc = void (*)(const entt::registry& world, entt::entity prefabRoot,
        const std::function<void(entt::entity, const std::wstring&)>& emit);
    using ReadPathFunc = bool (*)(const entt::registry& world, entt::entity entity, std::wstring& outPath);
    using WritePathFunc = bool (*)(entt::registry& world, entt::entity entity, std::wstring&& resolvedUri);

    std::string_view Component;
    std::string_view Property;
    CollectFunc Collect = nullptr;
    ReadPathFunc ReadPath = nullptr;
    WritePathFunc WritePath = nullptr;
    std::string Owner;
};

class ENGINE_API ReflectionRegistry final : public Base
{
    DECLARE_SINGLETON(ReflectionRegistry)

private:
    ReflectionRegistry() = default;
    ~ReflectionRegistry() override = default;
    EResult Initialize(void* arg = nullptr);

public:
    void Free() override;

    [[nodiscard]] const reflection::Registry& GetRegistry() const noexcept { return m_Registry; }
    [[nodiscard]] reflection::Registry& GetMutableRegistry() noexcept { return m_Registry; }
    [[nodiscard]] const archive_reflection::PropertyCodecs& GetPropertyCodecs() const noexcept { return m_Codecs; }
    [[nodiscard]] bool IsResourceHandleType(std::type_index type) const noexcept
    {
        return m_ResourceHandleTypes.contains(type);
    }
    [[nodiscard]] const reflection::RegistrationResult& GetRegistrationResult() const noexcept
    {
        return m_RegistrationResult;
    }
    [[nodiscard]] std::span<const ComponentReflectionEntry> GetComponentEntries() const { return m_Components; }
    [[nodiscard]] std::span<const ComponentAssetPathBinding> GetAssetPathBindings() const { return m_AssetPathBindings; }
    [[nodiscard]] const ComponentAssetPathBinding* FindAssetPathBinding(std::string_view component, std::string_view property) const;
    [[nodiscard]] const ComponentReflectionEntry* FindComponent(std::type_index type) const;
    [[nodiscard]] const ComponentReflectionEntry* FindComponent(entt::id_type storageId) const;
    [[nodiscard]] const ComponentReflectionEntry* FindComponent(std::string_view qualifiedName) const;

    [[nodiscard]] reflection::ObjectView GetComponentObject(entt::registry& world, entt::id_type storageId, entt::entity entity) const;
    [[nodiscard]] reflection::ObjectView GetComponentObject(const entt::registry& world, entt::id_type storageId, entt::entity entity) const;
    [[nodiscard]] ComponentVisitResult ForEachComponent(entt::registry& world, entt::entity entity, const ComponentVisitor& visitor) const;
    [[nodiscard]] ComponentVisitResult ForEachComponent(const entt::registry& world, entt::entity entity, const ComponentVisitor& visitor) const;

    [[nodiscard]] reflection::ObjectView GetDefaultComponentObject(entt::id_type storageId) const;
    [[nodiscard]] reflection::ObjectView GetDefaultComponentObject(const reflection::TypeInfo& type) const;

    [[nodiscard]] archive::ArchiveResult WriteComponent(archive::IArchive& ar, std::string_view key, const entt::registry& world, entt::entity entity, std::type_index type, const archive_reflection::PropertyCodecs* codecs = nullptr) const;
    [[nodiscard]] archive::ArchiveResult ReadComponent(const archive::IArchive& ar, std::string_view key, entt::registry& world, entt::entity entity, std::type_index type, const archive_reflection::PropertyCodecs* codecs = nullptr) const;
    [[nodiscard]] archive::ArchiveResult WriteComponents(archive::IArchive& ar, std::string_view key, const entt::registry& world, entt::entity entity, const archive_reflection::PropertyCodecs* codecs = nullptr) const;

    template<typename T>
    [[nodiscard]] archive::ArchiveResult WriteComponent(archive::IArchive& ar, std::string_view key, const entt::registry& world, entt::entity entity, const archive_reflection::PropertyCodecs* codecs = nullptr) const
    {
        return WriteComponent(ar, key, world, entity, std::type_index(typeid(T)), codecs);
    }

    template<typename T>
    [[nodiscard]] archive::ArchiveResult ReadComponent(const archive::IArchive& ar, std::string_view key, entt::registry& world, entt::entity entity, const archive_reflection::PropertyCodecs* codecs = nullptr) const
    {
        return ReadComponent(ar, key, world, entity, std::type_index(typeid(T)), codecs);
    }

public:
    // ── 동적 컴포넌트 단일 등록 ──
    template<typename T>
    bool RegisterComponent(std::string displayName = "", std::string category = "Custom",
        ComponentReflectionEntry::AddFunc customAdd = nullptr, bool userAddable = true)
    {
        const auto type = std::type_index(typeid(T));
        if (FindComponent(type) != nullptr) return false;
        const auto* info = m_Registry.FindType<T>();
        if (displayName.empty()) {
            if (info != nullptr) {
                const auto* val = info->Metadata.Find("DisplayName");
                const auto* str = val ? std::get_if<std::string>(val) : nullptr;
                displayName = (str && !str->empty()) ? *str : info->QualifiedName;
            }
            else {
                displayName = typeid(T).name();
            }
        }
        if (category == "Custom" && info != nullptr) {
            const auto* val = info->Metadata.Find("Category");
            const auto* str = val ? std::get_if<std::string>(val) : nullptr;
            if (str && !str->empty()) category = *str;
        }
        auto entry = detail::BuildComponentEntry<T>(m_Registry, std::move(displayName), std::move(category), customAdd, userAddable);
        return RegisterComponentEntry(std::move(entry));
    }

    template<typename T>
    bool RegisterComponentForOwner(std::string_view owner, std::string displayName = "", std::string category = "Custom",
        ComponentReflectionEntry::AddFunc customAdd = nullptr, bool userAddable = true)
    {
        const std::string previousOwner = m_ActiveRegistrationOwner;
        const reflection::ModuleId previousModule = m_Registry.GetActiveModule();
        SetActiveRegistrationOwner(std::string(owner));
        const bool ok = RegisterComponent<T>(std::move(displayName), std::move(category), customAdd, userAddable);
        m_ActiveRegistrationOwner = previousOwner;
        m_Registry.SetActiveModule(previousModule);
        return ok;
    }

    // ── 동적 컴포넌트 단일 등록 해제 ──
    template<typename T>
    void UnregisterComponent()
    {
        UnregisterComponentByType(std::type_index(typeid(T)));
    }

    // ── 플러그인·모듈 소유자 기반 동적 등록/안전 해제 ──
    static reflection::ModuleId ComputeOwnerModuleId(std::string_view owner) noexcept;
    void SetActiveRegistrationOwner(std::string owner);
    void ClearActiveRegistrationOwner();
    [[nodiscard]] const std::string& GetActiveRegistrationOwner() const noexcept { return m_ActiveRegistrationOwner; }
    std::size_t UnregisterComponentsByOwner(std::string_view owner, entt::registry* activeWorld = nullptr);
    [[nodiscard]] std::vector<std::string> GetComponentNamesByOwner(std::string_view owner) const;
    [[nodiscard]] std::string FindComponentOwner(std::string_view storageTypeName, std::string_view displayNameKey = {}) const;

    struct ScopedRegistrationOwner final
    {
        ReflectionRegistry& Registry;
        std::string PreviousOwner;
        reflection::ModuleId PreviousModuleId = reflection::DefaultModuleId;

        ScopedRegistrationOwner(ReflectionRegistry& registry, std::string owner)
            : Registry(registry)
            , PreviousOwner(registry.GetActiveRegistrationOwner())
            , PreviousModuleId(registry.GetMutableRegistry().GetActiveModule())
        {
            Registry.SetActiveRegistrationOwner(std::move(owner));
        }

        ~ScopedRegistrationOwner()
        {
            Registry.SetActiveRegistrationOwner(std::move(PreviousOwner));
            Registry.GetMutableRegistry().SetActiveModule(PreviousModuleId);
        }

        ScopedRegistrationOwner(const ScopedRegistrationOwner&) = delete;
        ScopedRegistrationOwner& operator=(const ScopedRegistrationOwner&) = delete;
    };

    // ── 정적·내장 모듈 리플렉션 초기화 훅 ──
    using ModuleReflectionInitializer = bool(*)(ReflectionRegistry&, reflection::RegistrationResult&);
    static void RegisterModuleInitializer(std::string moduleName, ModuleReflectionInitializer initializer);

private:
    bool RegisterComponentEntry(ComponentReflectionEntry&& entry);
    void UnregisterComponentByType(std::type_index type);
    static bool RegisterGeneratedTypes(reflection::Registry& registry, reflection::RegistrationResult& failure);
    bool PopulateEngineReflection();
    bool RegisterComponentOperations();
    bool InvokeModuleInitializers();

    reflection::Registry m_Registry;
    reflection::RegistrationResult m_RegistrationResult;
    std::vector<ComponentReflectionEntry> m_Components;
    std::vector<ComponentAssetPathBinding> m_AssetPathBindings;
    archive_reflection::PropertyCodecs m_Codecs;
    std::unordered_set<std::type_index> m_ResourceHandleTypes;
    std::string m_ActiveRegistrationOwner;
};

END


#define REGISTER_MODULE_COMPONENTS(ModuleName) \
    (void)reflection_generated::ForEach_##ModuleName##_Type([&]<typename T>() { \
        return Engine::ReflectionRegistry::Get().RegisterComponent<T>(); \
    })

#define UNREGISTER_MODULE_COMPONENTS(ModuleName) \
    (void)reflection_generated::ForEach_##ModuleName##_Type([&]<typename T>() { \
        Engine::ReflectionRegistry::Get().UnregisterComponent<T>(); \
        return true; \
    })
