#pragma once

#include "Base.h"
#include "AssetId.h"

#include <cstdint>
#include <filesystem>
#include <set>
#include <string>
#include <vector>

namespace Engine
{
    struct ResourceBundleProvenance
    {
        std::filesystem::path DocumentPath;
        std::uint32_t RootDepth = 0;
        std::filesystem::path RelativePath;
    };

    struct ResourceArchiveContext
    {
        std::filesystem::path DocumentPath;
        // Upper bound supplied by the caller; a stored depth does not authenticate the bundle root.
        std::filesystem::path BundleAllowedRoot;
        // Explicit opt-in for writing; empty keeps the existing reference format.
        std::filesystem::path BundleWriteRoot;
        // Optional per-operation flag shared by nested archives.
        bool* BundleReferenceEncountered = nullptr;
        // Explicit in-memory serialization mode; this does not authorize file replacement.
        bool PreserveBundleReferences = false;
    };

    // Infers project, engine, or registered content-mount bounds; other paths remain unsupported.
    ENGINE_API ResourceArchiveContext MakeResourceReadContext(const std::filesystem::path& documentPath);

    struct ResourceReference
    {
        std::wstring AssetKey;
        std::wstring AssetPath;
        // 유효하면 AssetKey·AssetPath는 힌트다. 비어 있으면 ID 이전의 경로 전용 참조다.
        AssetId Id;

        bool operator==(const ResourceReference&) const = default;

        bool operator<(const ResourceReference& other) const
        {
            if (AssetKey != other.AssetKey) return AssetKey < other.AssetKey;
            if (AssetPath != other.AssetPath) return AssetPath < other.AssetPath;
            return Id < other.Id;
        }
    };

    using ResourceReferenceSet = std::set<ResourceReference>;

    struct ResourceReferenceArchiveContext
    {
        ResourceReferenceSet References;
        bool WritingPrefab = false;
    };

#if BAM_EDITOR
    struct MissingResourceEntry
    {
        uint64_t EntityPersistentId = 0;
        std::wstring EntityName;
        std::string ComponentType;
        std::string ComponentDisplayName;
        std::string PropertyName;
        std::string ExpectedResourceType;
        std::wstring AssetKey;
        std::wstring AssetPath;
    };

    struct MissingResourceRecoveryContext
    {
        std::vector<MissingResourceEntry> Entries;

        uint64_t CurrentEntityPersistentId = 0;
        std::wstring CurrentEntityName;
        std::string CurrentComponentType;
        std::string CurrentComponentDisplayName;

        ENGINE_API static void SetActiveContext(MissingResourceRecoveryContext* context) noexcept;
        ENGINE_API static MissingResourceRecoveryContext* GetActiveContext() noexcept;
    };

    struct MissingResourceRecoveryScope
    {
        explicit MissingResourceRecoveryScope(MissingResourceRecoveryContext* context) noexcept
            : m_Previous(MissingResourceRecoveryContext::GetActiveContext())
        {
            MissingResourceRecoveryContext::SetActiveContext(context);
        }

        ~MissingResourceRecoveryScope()
        {
            MissingResourceRecoveryContext::SetActiveContext(m_Previous);
        }

        MissingResourceRecoveryScope(const MissingResourceRecoveryScope&) = delete;
        MissingResourceRecoveryScope& operator=(const MissingResourceRecoveryScope&) = delete;

    private:
        MissingResourceRecoveryContext* m_Previous = nullptr;
    };
#endif
}
