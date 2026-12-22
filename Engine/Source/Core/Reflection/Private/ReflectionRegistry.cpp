#include "ReflectionRegistry.h"
#include "Logger.h"

#include <reflection_archive/ReflectionArchiveAdapter.h>
#include <sstream>

namespace
{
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
    if (!PopulateEngineReflection())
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
    return Disableable;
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

void ReflectionRegistry::Free()
{
    m_Components.clear();
    m_AssetPathBindings.clear();
    m_Codecs = archive_reflection::PropertyCodecs{};
    m_ResourceHandleTypes.clear();
    m_Registry = reflection::Registry{};
}

const ComponentAssetPathBinding* ReflectionRegistry::FindAssetPathBinding(std::string_view component, std::string_view property) const
{
    for (const auto& binding : m_AssetPathBindings)
        if (binding.Component == component && binding.Property == property)
            return &binding;
    return nullptr;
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
    const auto* activeCodecs = codecs != nullptr ? codecs : &m_Codecs;
    if (entry->Write != nullptr)
        return entry->Write(ar, key, world, entity, *entry, m_Registry, activeCodecs);
    const auto object = entry->View(world, entity);
    if (!object.IsValid())
        return { archive::ArchiveErrorCode::UnsupportedType, std::string(key) };
    return archive_reflection::WriteObject(ar, key, *entry->ReflectionType, object, &m_Registry, activeCodecs);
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

reflection::ModuleId ReflectionRegistry::ComputeOwnerModuleId(std::string_view owner) noexcept
{
    if (owner.empty())
        return reflection::DefaultModuleId;

    // FNV-1a 32-bit hash (never returns DefaultModuleId == 0 for non-empty owner)
    uint32 hash = 2166136261u;
    for (unsigned char ch : owner)
    {
        hash ^= static_cast<uint32>(ch);
        hash *= 16777619u;
    }
    return hash == reflection::DefaultModuleId ? 1u : hash;
}

void ReflectionRegistry::SetActiveRegistrationOwner(std::string owner)
{
    m_ActiveRegistrationOwner = std::move(owner);
    m_Registry.SetActiveModule(ComputeOwnerModuleId(m_ActiveRegistrationOwner));
}

void ReflectionRegistry::ClearActiveRegistrationOwner()
{
    m_ActiveRegistrationOwner.clear();
    m_Registry.SetActiveModule(reflection::DefaultModuleId);
}

bool ReflectionRegistry::RegisterComponentEntry(ComponentReflectionEntry&& entry)
{
    if (FindComponent(entry.Type) != nullptr)
        return false;
    entry.Owner = m_ActiveRegistrationOwner;
    m_Components.push_back(std::move(entry));
    return true;
}

void ReflectionRegistry::UnregisterComponentByType(std::type_index type)
{
    std::erase_if(m_Components, [type](const ComponentReflectionEntry& entry) {
        return entry.Type == type;
    });
}

std::size_t ReflectionRegistry::UnregisterComponentsByOwner(std::string_view owner, entt::registry* activeWorld)
{
    if (owner.empty())
        return 0;

    // DLL 언로드 전 활성 월드에서 해당 소유자 컴포넌트 인스턴스와 EnTT 스토리지 풀을 먼저 안전하게 제거한다.
    if (activeWorld != nullptr)
    {
        for (const auto& entry : m_Components)
        {
            if (entry.Owner == owner)
            {
                if (entry.ClearFromWorld != nullptr)
                    entry.ClearFromWorld(*activeWorld);
                if (entry.StorageId != 0)
                    (void)activeWorld->reset(entry.StorageId);
            }
        }
    }

    const std::size_t removedComponents = std::erase_if(m_Components,
        [owner](const ComponentReflectionEntry& entry) { return entry.Owner == owner; });

    std::erase_if(m_AssetPathBindings,
        [owner](const ComponentAssetPathBinding& binding) { return binding.Owner == owner; });

    // 하위 reflection::Registry에 등록된 타입/열거형/자유 함수 메타데이터도 함께 해제한다.
    (void)m_Registry.UnregisterModule(ComputeOwnerModuleId(owner));
    return removedComponents;
}

std::vector<std::string> ReflectionRegistry::GetComponentNamesByOwner(std::string_view owner) const
{
    std::vector<std::string> names;
    if (owner.empty())
        return names;

    for (const auto& entry : m_Components)
    {
        if (entry.Owner != owner)
            continue;
        if (entry.ReflectionType != nullptr && !entry.ReflectionType->QualifiedName.empty())
            names.push_back(entry.ReflectionType->QualifiedName);
        else
            names.push_back(entry.Name);
    }
    return names;
}

std::string ReflectionRegistry::FindComponentOwner(std::string_view storageTypeName, std::string_view displayNameKey) const
{
    if (storageTypeName.empty() && displayNameKey.empty())
        return {};

    for (const auto& entry : m_Components)
    {
        if (entry.Owner.empty())
            continue;

        const std::string suffix = storageTypeName.empty() ? std::string{} : ("::" + std::string(storageTypeName));
        const bool matchesStorage = !storageTypeName.empty() && (
            entry.StorageTypeName == storageTypeName ||
            entry.StorageTypeName.ends_with(suffix) ||
            (entry.ReflectionType != nullptr && (
                entry.ReflectionType->QualifiedName == storageTypeName ||
                entry.ReflectionType->QualifiedName.ends_with(suffix))));
        const bool matchesDisplay = !displayNameKey.empty() && entry.Name == displayNameKey;

        if (matchesStorage || matchesDisplay)
            return entry.Owner;
    }
    return {};
}

namespace
{
    struct ModuleReflectionInitializerEntry
    {
        std::string ModuleName;
        ReflectionRegistry::ModuleReflectionInitializer Initializer = nullptr;
    };

    std::vector<ModuleReflectionInitializerEntry>& GetModuleInitializers()
    {
        static std::vector<ModuleReflectionInitializerEntry> s_Initializers;
        return s_Initializers;
    }
}

void ReflectionRegistry::RegisterModuleInitializer(std::string moduleName, ModuleReflectionInitializer initializer)
{
    if (initializer == nullptr)
        return;
    auto& list = GetModuleInitializers();
    for (auto& existing : list)
    {
        if (existing.ModuleName == moduleName)
        {
            existing.Initializer = initializer;
            return;
        }
    }
    list.push_back({ std::move(moduleName), initializer });
}

bool ReflectionRegistry::InvokeModuleInitializers()
{
    for (const auto& entry : GetModuleInitializers())
    {
        if (entry.Initializer == nullptr)
            continue;
        if (!entry.Initializer(*this, m_RegistrationResult))
            return false;
    }
    return true;
}

END
