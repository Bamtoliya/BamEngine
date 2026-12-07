#include "AssetIdResolver.h"
#include "Functions.h"
#include "PlatformPath.h"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <atomic>
#include <fstream>
#include <mutex>
#include <sstream>

namespace Engine
{
    struct AssetIdManifestDocument
    {
        std::uint32_t Version = 1;
        std::vector<ManifestAssetIdEntry> Entries;
    };

    namespace
    {
        std::atomic<IAssetIdResolver*> g_Resolver{ nullptr };
        std::mutex g_IdentityHooksMutex;
        AssetIdentityRuntimeHooks g_IdentityHooks{};

        std::string NormalizeManifestUriKey(std::wstring_view uriOrPath)
        {
            if (uriOrPath.empty())
                return {};
            const auto virtualUri = PlatformPath::IsVirtualUri(uriOrPath) ?
                std::wstring(uriOrPath) :
                PlatformPath::ToVirtualUri(std::filesystem::path(uriOrPath));
            std::string utf8 = Unicode::WideToUtf8(virtualUri);
            std::ranges::replace(utf8, '\\', '/');
            return ToLowerStr(utf8);
        }
    }

    void ManifestAssetIdResolver::Clear() noexcept
    {
        m_IdToUri.clear();
        m_DuplicateIds.clear();
        m_NormalizedUriToId.clear();
        m_Loaded = false;
    }

    bool ManifestAssetIdResolver::EncodeJson(std::span<const ManifestAssetIdEntry> entries, std::string& outJson)
    {
        AssetIdManifestDocument doc;
        doc.Version = 1;
        doc.Entries.assign(entries.begin(), entries.end());
        return !glz::write<glz::opts{ .prettify = true }>(doc, outJson);
    }

    bool ManifestAssetIdResolver::LoadFromJson(std::string_view jsonText)
    {
        Clear();
        AssetIdManifestDocument doc;
        if (glz::read_json(doc, jsonText) || doc.Version != 1)
            return false;

        for (const auto& entry : doc.Entries)
        {
            AssetId parsedId;
            if (!AssetId::TryParse(entry.AssetId, parsedId) || entry.Uri.empty())
            {
                Clear();
                return false;
            }
            const auto canonicalId = parsedId.ToString();
            const auto wideUri = Unicode::Utf8ToWide(entry.Uri);
            const auto normalizedKey = NormalizeManifestUriKey(wideUri);
            if (normalizedKey.empty())
            {
                Clear();
                return false;
            }

            if (const auto existing = m_IdToUri.find(canonicalId); existing != m_IdToUri.end())
            {
                if (NormalizeManifestUriKey(existing->second) != normalizedKey)
                    m_DuplicateIds.insert(canonicalId);
            }
            else
            {
                m_IdToUri.emplace(canonicalId, wideUri);
            }
            m_NormalizedUriToId.try_emplace(normalizedKey, parsedId);
        }

        m_Loaded = true;
        return true;
    }

    bool ManifestAssetIdResolver::LoadFromFile(const std::filesystem::path& filePath)
    {
        std::ifstream stream(filePath, std::ios::binary);
        if (!stream.is_open())
            return false;
        std::ostringstream buffer;
        buffer << stream.rdbuf();
        return LoadFromJson(buffer.str());
    }

    AssetIdLookup ManifestAssetIdResolver::FindPath(const AssetId& id, std::wstring& outUri)
    {
        if (!m_Loaded)
            return AssetIdLookup::NotReady;
        if (!id.IsValid())
            return AssetIdLookup::NotFound;

        const auto key = id.ToString();
        if (m_DuplicateIds.contains(key))
            return AssetIdLookup::Ambiguous;
        const auto found = m_IdToUri.find(key);
        if (found == m_IdToUri.end())
            return AssetIdLookup::NotFound;
        outUri = found->second;
        return AssetIdLookup::Found;
    }

    bool ManifestAssetIdResolver::FindId(const std::wstring& uriOrPath, AssetId& outId)
    {
        return LookupId(uriOrPath, outId) == AssetIdLookup::Found;
    }

    AssetIdLookup ManifestAssetIdResolver::LookupId(const std::wstring& uriOrPath, AssetId& outId)
    {
        if (!m_Loaded)
            return AssetIdLookup::NotReady;
        const auto key = NormalizeManifestUriKey(uriOrPath);
        if (key.empty())
            return AssetIdLookup::NotFound;
        const auto found = m_NormalizedUriToId.find(key);
        if (found == m_NormalizedUriToId.end())
            return AssetIdLookup::NotFound;
        if (m_DuplicateIds.contains(found->second.ToString()))
            return AssetIdLookup::Ambiguous;
        outId = found->second;
        return AssetIdLookup::Found;
    }

    void SetAssetIdResolver(IAssetIdResolver* resolver) noexcept
    {
        g_Resolver.store(resolver, std::memory_order_release);
    }

    IAssetIdResolver* GetAssetIdResolver() noexcept
    {
        return g_Resolver.load(std::memory_order_acquire);
    }

    void SetAssetIdentityRuntimeHooks(const AssetIdentityRuntimeHooks* hooks) noexcept
    {
        std::lock_guard lock(g_IdentityHooksMutex);
        g_IdentityHooks = hooks ? *hooks : AssetIdentityRuntimeHooks{};
    }

    AssetIdentityRuntimeHooks GetAssetIdentityRuntimeHooks() noexcept
    {
        std::lock_guard lock(g_IdentityHooksMutex);
        return g_IdentityHooks;
    }
}
