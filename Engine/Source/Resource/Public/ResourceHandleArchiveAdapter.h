#pragma once

#include "ResourceManager.h"
#include <archive/ArchiveInterface.h>
#include <reflection_archive/PropertyArchiveCodecs.h>
#include "ResourceReference.h"
#include "ResourceBundleFileGuard.h"
#include "ResourceBundleReferenceArchive.h"
#include "AssetIdResolver.h"
#include "PakArchive.h"
#include "PlatformPath.h"
#include "Unicode.h"

#include <array>
#include <filesystem>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace archive_resource
{
    namespace detail
    {
        inline constexpr std::array<std::wstring_view, 10> kCandidateResourceExtensions = {
            L".bammat.json", L".bammat",
            L".bammatinst.json", L".bammatinst",
            L".bamsprite.json", L".bamsprite",
            L".bammesh.json", L".bammesh",
            L".json", L".beve"
        };

        inline bool HasBamExtension(const std::filesystem::path& path)
        {
            return path.extension().wstring().rfind(L".bam", 0) == 0;
        }

#if BAM_EDITOR
        template<typename T>
        inline std::string ExtractResourceTypeName()
        {
            std::string name = typeid(T).name();
            if (name.rfind("class ", 0) == 0) name.erase(0, 6);
            else if (name.rfind("struct ", 0) == 0) name.erase(0, 7);
            return name;
        }
#endif

        inline Engine::Handle TryFindLoadedByKeyOrPath(Engine::ResourceManager& manager,
            const std::wstring& candidate, bool allowFilePathLookup)
        {
            auto found = manager.FindHandleByKey(candidate);
            if (!manager.IsValid(found) && allowFilePathLookup)
                found = manager.FindHandleByFilePath(candidate);
            return found;
        }

        inline Engine::Handle TryLoadWithCandidateExtensions(Engine::ResourceManager& manager,
            const std::wstring& baseUri)
        {
            for (const std::wstring_view ext : kCandidateResourceExtensions)
            {
                const std::wstring candidateUri = baseUri + std::wstring(ext);
                if (Engine::PakMountManager::Get().ExistsOrOnDisk(candidateUri))
                {
                    const auto handle = manager.LoadFile(candidateUri);
                    if (manager.IsValid(handle))
                        return handle;
                }
            }
            return {};
        }

        inline Engine::Handle TryResolveLegacyResourcesPath(Engine::ResourceManager& manager,
            const std::wstring& rawPath)
        {
            if (rawPath.empty()) return {};

            std::wstring replaced = rawPath;
            const auto replaceSegment = [&](std::wstring_view from, std::wstring_view to) -> bool
            {
                const size_t pos = replaced.find(from);
                if (pos == std::wstring::npos) return false;
                replaced.replace(pos, from.size(), to);
                return true;
            };

            bool modified = replaceSegment(L"/Resources/", L"/Assets/") || replaceSegment(L"\\Resources\\", L"\\Assets\\");
            if (!modified && replaced.rfind(L"Resources/", 0) == 0)
            {
                replaced.replace(0, 10, L"Assets/");
                modified = true;
            }
            if (!modified) return {};

            const auto candidatePath = Engine::PlatformPath::ResolveUri(replaced);
            if (!Engine::PakMountManager::Get().ExistsOrOnDisk(candidatePath)) return {};

            const auto virtualUri = Engine::PlatformPath::ToVirtualUri(candidatePath);
            const auto loaded = manager.LoadFile(virtualUri);
            return manager.IsValid(loaded) ? loaded : Engine::Handle{};
        }

        // 폴더째 옮겨진 문서의 경로 전용 참조를 다시 찾는다. 문서의 가까운 상위 폴더 3단계 중 저장된 경로에도 있는
        // 폴더 이름을 기준점으로 삼아, 그 아래의 상대 경로가 실제로 있으면 돌려준다(예: 모델 폴더/Meshes/x.bammesh).
        inline std::optional<std::filesystem::path> FindMovedWithDocument(const std::filesystem::path& documentPath,
            const std::wstring& storedPath)
        {
            if (documentPath.empty() || storedPath.empty())
                return std::nullopt;
            const std::filesystem::path stored = Engine::PlatformPath::ResolveUri(storedPath);
            const std::vector<std::filesystem::path> parts(stored.begin(), stored.end());
            auto folder = documentPath.parent_path();
            for (int depth = 0; depth < 3 && folder.has_relative_path() && parts.size() >= 2; ++depth, folder = folder.parent_path())
            {
                // 파일 이름을 뺀 저장 경로를 파일 쪽부터 훑어 가장 가까운 같은 이름 폴더를 쓴다.
                for (std::size_t i = parts.size() - 1; i-- > 0;)
                {
                    if (!Engine::PlatformPath::IsSamePath(parts[i], folder.filename()))
                        continue;
                    auto candidate = folder;
                    for (std::size_t j = i + 1; j < parts.size(); ++j)
                        candidate /= parts[j];
                    if (Engine::PlatformPath::IsSamePath(candidate, stored) || !Engine::PakMountManager::Get().ExistsOrOnDisk(candidate))
                        break;
                    return candidate;
                }
            }
            return std::nullopt;
        }
    }

    inline Engine::Handle ResolveResourceHandle(Engine::ResourceManager& manager,
        const std::wstring& assetKey, const std::wstring& assetPath)
    {
        // 1. 정확한 키 또는 파일 경로로 이미 로드된 리소스 탐색
        if (auto handle = detail::TryFindLoadedByKeyOrPath(manager, assetKey, true); manager.IsValid(handle))
            return handle;
        if (!assetPath.empty())
        {
            if (auto handle = detail::TryFindLoadedByKeyOrPath(manager, assetPath, true); manager.IsValid(handle))
                return handle;
        }

        // 키가 가리키는 파일이 그대로 있으면 확장자를 바꾼 후보의 파일 경로 탐색은 건너뛴다(키 탐색은 유지).
        // 처음 로드하는 리소스마다 후보 수만큼 전체 리소스를 훑는 비용을 막는다.
        bool hasExactFile = false;
        if (Engine::PlatformPath::IsVirtualUri(assetKey))
        {
            hasExactFile = Engine::PakMountManager::Get().ExistsOrOnDisk(assetKey);
        }

        for (const std::wstring_view ext : detail::kCandidateResourceExtensions)
        {
            const std::wstring candidate = assetKey + std::wstring(ext);
            if (auto handle = detail::TryFindLoadedByKeyOrPath(manager, candidate, !hasExactFile); manager.IsValid(handle))
                return handle;
        }

        const std::filesystem::path keyPath(assetKey);
        if (detail::HasBamExtension(keyPath))
        {
            std::filesystem::path stripped = keyPath;
            stripped.replace_extension();
            for (const auto& candidate : { stripped.wstring(), assetKey + L".json", assetKey + L".beve" })
            {
                if (auto handle = detail::TryFindLoadedByKeyOrPath(manager, candidate, !hasExactFile); manager.IsValid(handle))
                    return handle;
            }
        }

        // 2. 가상 URI 키는 현재 프로젝트 기준으로 풀리므로 저장 당시의 AssetPath보다 먼저 로드한다.
        // 절대 AssetPath는 다른 체크아웃이나 옮기기 전 위치의 파일을 가리킬 수 있다.
        if (hasExactFile)
        {
            if (auto handle = manager.LoadFile(assetKey); manager.IsValid(handle))
                return handle;
        }

        // 3. assetPath / assetKey 기준 팩·디스크 파일 탐색 및 자동 로드
        if (!assetPath.empty())
        {
            const auto fsPath = Engine::PlatformPath::ResolveUri(assetPath);
            if (detail::HasBamExtension(fsPath))
            {
                if (Engine::PakMountManager::Get().ExistsOrOnDisk(assetPath + L".json"))
                    return manager.LoadFile(assetPath + L".json");
                if (Engine::PakMountManager::Get().ExistsOrOnDisk(assetPath + L".beve"))
                    return manager.LoadFile(assetPath + L".beve");
            }
            if (Engine::PakMountManager::Get().ExistsOrOnDisk(assetPath))
            {
                if (auto handle = manager.LoadFile(assetPath); manager.IsValid(handle))
                    return handle;
            }
            if (auto handle = detail::TryLoadWithCandidateExtensions(manager, assetPath); manager.IsValid(handle))
                return handle;
        }

        if (!assetKey.empty())
        {
            if (Engine::PakMountManager::Get().ExistsOrOnDisk(assetKey))
            {
                if (auto handle = manager.LoadFile(assetKey); manager.IsValid(handle))
                    return handle;
            }
            if (auto handle = detail::TryLoadWithCandidateExtensions(manager, assetKey); manager.IsValid(handle))
                return handle;
        }

        // 4. 레거시 Resources/ -> Assets/ 경로 폴백 (과거 절대/상대 경로로 저장된 .bammodel/.bammesh 복구)
        if (auto fallback = detail::TryResolveLegacyResourcesPath(manager, assetPath); manager.IsValid(fallback))
            return fallback;
        if (auto fallback = detail::TryResolveLegacyResourcesPath(manager, assetKey); manager.IsValid(fallback))
            return fallback;

        return {};
    }

    // 저장된 ID가 있으면 경로는 힌트로만 쓴다. ID가 확인되지 않으면 다른 에셋으로 대체 로드하지 않는다.
    inline Engine::Handle ResolveResourceReference(Engine::ResourceManager& manager,
        const Engine::ResourceReference& reference)
    {
        if (reference.Id.IsValid())
        {
            if (auto* resolver = Engine::GetAssetIdResolver())
            {
                Engine::AssetId hintId;
                const std::wstring* hint = nullptr;
                if (!reference.AssetPath.empty() && resolver->FindId(reference.AssetPath, hintId))
                    hint = &reference.AssetPath;
                else if (!reference.AssetKey.empty() && resolver->FindId(reference.AssetKey, hintId))
                    hint = &reference.AssetKey;
                if (hint && hintId == reference.Id)
                    return ResolveResourceHandle(manager, *hint, *hint);

                std::wstring uri;
                const auto lookup = resolver->FindPath(reference.Id, uri);
                if (lookup == Engine::AssetIdLookup::Found)
                    return ResolveResourceHandle(manager, uri, uri);
                if (lookup != Engine::AssetIdLookup::NotReady)
                {
                    ENGINE_LOG_WARN("Asset ID unresolved ({}): id={} key=\"{}\" path=\"{}\"",
                        lookup == Engine::AssetIdLookup::Ambiguous ? "ambiguous" : "not found", reference.Id.ToString(),
                        Engine::Unicode::WideToUtf8(reference.AssetKey), Engine::Unicode::WideToUtf8(reference.AssetPath));
                    return {};
                }
            }
        }
        return ResolveResourceHandle(manager, reference.AssetKey, reference.AssetPath);
    }

    inline Engine::AssetId FindReferenceId(const Engine::ResourceReference& reference)
    {
        Engine::AssetId id;
        if (auto* resolver = Engine::GetAssetIdResolver())
        {
            if (!reference.AssetPath.empty() && resolver->FindId(reference.AssetPath, id))
                return id;
            if (!reference.AssetKey.empty() && resolver->FindId(reference.AssetKey, id))
                return id;
        }
        return {};
    }

    inline archive::ArchiveResult WriteReferenceId(archive::IArchive& object, const Engine::AssetId& id)
    {
        if (!id.IsValid())
            return {};
        return object.Write("AssetId", id.ToString());
    }

    inline archive::ArchiveResult ReadReferenceId(const archive::IArchive& object, Engine::AssetId& id)
    {
        bool hasField = false;
        auto result = object.HasField("AssetId", hasField);
        if (!result || !hasField)
            return result;
        std::string text;
        result = object.Read("AssetId", text);
        if (!result)
            return result;
        if (!Engine::AssetId::TryParse(text, id))
            return { archive::ArchiveErrorCode::InvalidValue, "AssetId" };
        return {};
    }

    inline archive::ArchiveResult WriteResourceReferences(archive::IArchive& ar, std::string_view key,
        const Engine::ResourceReferenceSet& references)
    {
        auto current = references.begin();

        return ar.WriteObjectArray(key, references.size(),
            [&](archive::IArchive& object, std::size_t) -> archive::ArchiveResult
            {
                auto result = object.Write("AssetKey", current->AssetKey);
                if (result) result = object.Write("AssetPath", current->AssetPath);
                if (result) result = WriteReferenceId(object, current->Id);
                if (result) ++current;
                return result;
            });
    }

    inline archive::ArchiveResult ReadResourceReferences(const archive::IArchive& ar, std::string_view key,
        Engine::ResourceReferenceSet& references)
    {
        bool exists = false;
        auto result = ar.HasField(key, exists);
        if (!result) return result;

        Engine::ResourceReferenceSet candidate;

        if (exists)
        {
            result = ar.ReadObjectArray(key,
                [&](archive::IArchive& object, std::size_t) -> archive::ArchiveResult
                {
                    Engine::ResourceReference reference;
                    bool hasField = false;

                    auto read = object.HasField("BundleReference", hasField);
                    if (!read) return read;
                    if (hasField) return { archive::ArchiveErrorCode::UnsupportedType, "BundleReference" };

                    read = object.HasField("AssetKey", hasField);
                    if (read && hasField) read = object.Read("AssetKey", reference.AssetKey);
                    if (read) read = object.HasField("AssetPath", hasField);
                    if (read && hasField) read = object.Read("AssetPath", reference.AssetPath);
                    if (read) read = ReadReferenceId(object, reference.Id);
                    if (!read) return read;

                    if (reference.AssetKey.empty() && reference.AssetPath.empty())
                        return { archive::ArchiveErrorCode::InvalidValue, {} };

                    if (!candidate.insert(std::move(reference)).second)
                        return { archive::ArchiveErrorCode::InvalidValue, {} };

                    return {};
                });
        }

        if (result)
            references.swap(candidate);

        return result;
    }

    [[nodiscard]] inline Engine::ResourceReferenceSet PreloadResourceReferences(
        const Engine::ResourceReferenceSet& references)
    {
        if (references.empty() || !Engine::ResourceManager::IsCreated())
            return references;

        auto& manager = Engine::ResourceManager::Get();
        Engine::ResourceReferenceSet unresolved;

        for (const auto& reference : references)
        {
            if (reference.AssetKey.empty() && reference.AssetPath.empty())
            {
                unresolved.insert(reference);
                continue;
            }

            try
            {
                const auto handle = ResolveResourceReference(manager, reference);
                if (manager.IsValid(handle))
                    continue;
            }
            catch (const std::filesystem::filesystem_error& error)
            {
                ENGINE_LOG_WARN("Resource preload path error: {}", error.what());
            }

            unresolved.insert(reference);
        }

        return unresolved;
    }

    inline archive::ArchiveResult ResolveBundleReferenceLocation(const Engine::ResourceArchiveContext& supplied,
        const Engine::ResourceBundleReference& reference, std::filesystem::path& bundleRoot, std::filesystem::path& target);

    // Handles are process-local; persist asset identity and resolve it through the engine resource manager.
    template<typename T>
    archive::ArchiveResult WriteHandle(archive::IArchive& ar, std::string_view key,
        const Engine::ResourceHandle<T>& value)
    {
        const bool empty = !value.GetRawHandle().IsValid();
        const Engine::Resource* resource = nullptr;
        if (!empty)
        {
            if (!Engine::ResourceManager::IsCreated())
                return { archive::ArchiveErrorCode::InvalidOperation, std::string(key) };
            resource = Engine::ResourceManager::Get().GetResource(value.GetRawHandle());
            if (!resource || !dynamic_cast<const T*>(resource) ||
                (resource->GetKey().empty() && resource->GetPath().empty()))
                return { archive::ArchiveErrorCode::InvalidValue, std::string(key) };
        }
        std::optional<Engine::ResourceBundleReference> bundleReference;
        const auto* context = ar.GetWriteContext<Engine::ResourceArchiveContext>();
        if (context && context->PreserveBundleReferences && !context->BundleWriteRoot.empty())
            return { archive::ArchiveErrorCode::InvalidOperation, "BundleReference.WriteMode" };
        if (resource)
        {
            const auto* provenance = value.GetBundleProvenance();
            if (context && context->PreserveBundleReferences && provenance)
            {
                if (context->DocumentPath.empty() || provenance->DocumentPath.empty() ||
                    !Engine::PlatformPath::IsSamePath(context->DocumentPath, provenance->DocumentPath))
                    return { archive::ArchiveErrorCode::InvalidOperation, "BundleReference.DocumentPath" };

                const Engine::ResourceBundleReference original{ provenance->RootDepth, provenance->RelativePath };
                std::filesystem::path root;
                std::filesystem::path target;
                const auto resolved = ResolveBundleReferenceLocation(*context, original, root, target);
                if (!resolved) return resolved;
                if (resource->GetPath().empty() ||
                    !Engine::PlatformPath::IsSamePath(Engine::PlatformPath::ResolveUri(resource->GetPath()), target))
                    return { archive::ArchiveErrorCode::InvalidValue, "BundleReference.Target" };
                bundleReference = original;
            }
            else if (context && !context->BundleWriteRoot.empty())
            {
                const auto depth = Engine::GetResourceBundleRootDepth(context->BundleWriteRoot, context->DocumentPath);
                if (!depth || *depth > (std::numeric_limits<std::uint32_t>::max)())
                    return { archive::ArchiveErrorCode::InvalidValue, "BundleReference.RootDepth" };
                if (!resource->GetPath().empty())
                {
                    const auto path = Engine::PlatformPath::ResolveUri(resource->GetPath());
                    const auto relative = Engine::MakeResourceBundlePath(context->BundleWriteRoot, context->DocumentPath, path);
                    if (relative)
                        bundleReference = Engine::ResourceBundleReference{ static_cast<std::uint32_t>(*depth), *relative };
                    else if (relative.error() != Engine::ResourceBundlePathError::OutsideBundle)
                        return { archive::ArchiveErrorCode::InvalidValue, "BundleReference.RelativePath" };
                }
            }
        }
        Engine::ResourceReference reference;
        if (resource && !bundleReference)
        {
            reference.AssetKey = resource->GetKey();
            reference.AssetPath = resource->GetPath();
            const std::filesystem::path path(reference.AssetPath);
            if (!Engine::PlatformPath::IsVirtualUri(reference.AssetPath) && path.is_absolute())
            {
                const auto uri = Engine::PlatformPath::ToVirtualUri(path);
                if (Engine::PlatformPath::IsEngineUri(uri) || Engine::PlatformPath::IsProjectUri(uri))
                    reference.AssetPath = uri;
            }
            reference.Id = FindReferenceId(reference);
        }
        const auto result = ar.WriteObject(key, empty, [&](archive::IArchive& object, bool isNull) -> archive::ArchiveResult
            {
                if (bundleReference)
                    return WriteBundleReference(object, *bundleReference);
                auto written = object.Write("Null", isNull);
                if (written && !isNull) written = object.Write("AssetKey", reference.AssetKey);
                if (written && !isNull) written = object.Write("AssetPath", reference.AssetPath);
                if (written && !isNull) written = WriteReferenceId(object, reference.Id);
                return written;
            });

        if (result && bundleReference)
        {
            if (const auto* context = ar.GetWriteContext<Engine::ResourceArchiveContext>();
                context && context->BundleReferenceEncountered)
                *context->BundleReferenceEncountered = true;
        }
        if (result && resource)
        {
            if (auto* context = ar.GetWriteContext<Engine::ResourceReferenceArchiveContext>())
                context->References.insert(std::move(reference));
            else if (auto* references = ar.GetWriteContext<Engine::ResourceReferenceSet>())
                references->insert(std::move(reference));
        }

        return result;
    }

    inline archive::ArchiveResult ResolveBundleReferenceLocation(const Engine::ResourceArchiveContext& supplied,
        const Engine::ResourceBundleReference& reference, std::filesystem::path& bundleRoot, std::filesystem::path& target)
    {
        const auto context = supplied.BundleAllowedRoot.empty()
            ? Engine::MakeResourceReadContext(supplied.DocumentPath) : supplied;
        if (context.BundleAllowedRoot.empty())
            return { archive::ArchiveErrorCode::InvalidOperation, "BundleReference.Context" };

        const auto root = Engine::ResolveResourceBundleRoot(
            context.BundleAllowedRoot, context.DocumentPath, reference.RootDepth);
        if (!root)
            return { archive::ArchiveErrorCode::InvalidValue, "BundleReference.RootDepth" };
        const auto path = Engine::ResolveResourceBundlePath(*root, context.DocumentPath, reference.RelativePath);
        if (!path)
            return { archive::ArchiveErrorCode::InvalidValue, "BundleReference.RelativePath" };

        const auto virtualPath = Engine::PlatformPath::ToVirtualUri(*path);
        if (Engine::PlatformPath::IsVirtualUri(virtualPath) &&
            !Engine::PlatformPath::IsSamePath(Engine::PlatformPath::ResolveUri(virtualPath), *path))
            return { archive::ArchiveErrorCode::InvalidValue, "BundleReference.VirtualPath" };

        auto& paks = Engine::PakMountManager::Get();
        if (paks.GetMountedPakCount() > 0)
        {
            const auto documentUri = Engine::PakMountManager::ToPakUri(context.DocumentPath);
            const auto targetUri = Engine::PakMountManager::ToPakUri(*path);
            if ((!documentUri.empty() && paks.HasEntry(documentUri)) ||
                (!targetUri.empty() && paks.HasEntry(targetUri)))
                return { archive::ArchiveErrorCode::UnsupportedType, "BundleReference.Pak" };
        }
        bundleRoot = *root;
        target = *path;
        return {};
    }

    template<typename T>
    archive::ArchiveResult ReadHandle(const archive::IArchive& ar, std::string_view key, Engine::ResourceHandle<T>& value)
    {
        bool empty = true;
        Engine::ResourceHandle<T> candidate;
        const auto result = ar.ReadObject(key, empty,
            [&](archive::IArchive& object, bool& isNull) -> archive::ArchiveResult
            {
                bool hasBundleReference = false;
                auto read = object.HasField("BundleReference", hasBundleReference);
                if (!read) return read;
                if (hasBundleReference)
                {
                    Engine::ResourceBundleReference reference;
                    read = ReadBundleReference(object, reference);
                    if (!read) return read;
                    const auto* suppliedContext = object.GetReadContext<Engine::ResourceArchiveContext>();
                    if (!suppliedContext)
                        return { archive::ArchiveErrorCode::InvalidOperation, "BundleReference.Context" };
                    const auto context = suppliedContext->BundleAllowedRoot.empty()
                        ? Engine::MakeResourceReadContext(suppliedContext->DocumentPath) : *suppliedContext;
                    std::filesystem::path root;
                    std::filesystem::path path;
                    read = ResolveBundleReferenceLocation(context, reference, root, path);
                    if (!read) return read;

                    Engine::ResourceBundleFileGuard guard;
                    const auto locked = guard.Lock(root, context.DocumentPath, path);
                    if (!locked)
                    {
                        const auto& error = locked.error();
                        ENGINE_LOG_ERROR("Bundle resource path rejected: code={}, path=\"{}\", system={}",
                            static_cast<int>(error.Code), Engine::Unicode::WideToUtf8(error.Path.wstring()),
                            error.SystemError.message());
                        return { archive::ArchiveErrorCode::InvalidValue, "BundleReference.File" };
                    }
                    if (!Engine::ResourceManager::IsCreated())
                        return { archive::ArchiveErrorCode::InvalidOperation, "ResourceManager" };

                    auto& manager = Engine::ResourceManager::Get();
                    const auto handle = manager.LoadFile(path.wstring());
                    const auto* resource = manager.IsValid(handle) ? manager.GetResource(handle) : nullptr;
                    if (!resource || !dynamic_cast<const T*>(resource) || resource->GetPath().empty() ||
                        !Engine::PlatformPath::IsSamePath(Engine::PlatformPath::ResolveUri(resource->GetPath()), path))
                        return { archive::ArchiveErrorCode::InvalidValue, "BundleReference.Target" };
                    candidate = Engine::ResourceHandle<T>(handle);
                    if (!candidate.IsValid())
                        return { archive::ArchiveErrorCode::InvalidOperation, "BundleReference.Handle" };
                    Engine::ResourceHandleArchiveAccess::SetBundleProvenance(candidate,
                        std::make_shared<const Engine::ResourceBundleProvenance>(
                            Engine::ResourceBundleProvenance{ context.DocumentPath, reference.RootDepth, reference.RelativePath }));
                    if (suppliedContext->BundleReferenceEncountered)
                        *suppliedContext->BundleReferenceEncountered = true;
                    isNull = false;
                    return {};
                }

                bool hasNull = false;
                read = object.HasField("Null", hasNull);
                if (!read) return read;
                if (hasNull)
                {
                    read = object.Read("Null", isNull);
                    if (!read || isNull) return read;
                }

                std::wstring assetKey, assetPath;
                bool hasField = false;
                read = object.HasField("AssetKey", hasField);
                if (read && hasField) read = object.Read("AssetKey", assetKey);
                if (read) read = object.HasField("AssetPath", hasField);
                if (read && hasField) read = object.Read("AssetPath", assetPath);
                Engine::AssetId assetId;
                if (read) read = ReadReferenceId(object, assetId);
                if (!read) return read;

                if (assetKey.empty() && !assetPath.empty()) assetKey = assetPath;
                if (assetPath.empty() && !assetKey.empty()) assetPath = assetKey;

                if (!hasNull && assetKey.empty() && assetPath.empty())
                {
                    isNull = true;
                    return {};
                }

                if (!Engine::ResourceManager::IsCreated())
                    return { archive::ArchiveErrorCode::InvalidOperation, "ResourceManager" };

                auto& manager = Engine::ResourceManager::Get();
                auto handle = ResolveResourceReference(manager, Engine::ResourceReference{ assetKey, assetPath, assetId });
                // ID가 있는 참조는 ID로만 찾는다. 경로 전용 참조만 문서와 함께 옮겨진 위치를 다시 찾는다.
                const auto* readContext = object.GetReadContext<Engine::ResourceArchiveContext>();
                if (!manager.IsValid(handle) && !assetId.IsValid() && readContext)
                {
                    if (const auto moved = detail::FindMovedWithDocument(readContext->DocumentPath, assetPath))
                    {
                        const auto uri = Engine::PlatformPath::ToVirtualUri(*moved);
                        handle = ResolveResourceHandle(manager, uri, uri);
                        if (manager.IsValid(handle))
                            ENGINE_LOG_WARN("Moved reference resolved beside its document; save the document to keep it: \"{}\" -> \"{}\"",
                                Engine::Unicode::WideToUtf8(assetPath), Engine::Unicode::WideToUtf8(uri));
                    }
                }
                if (!manager.IsValid(handle) || !dynamic_cast<T*>(manager.GetResource(handle)))
                {
#if BAM_EDITOR
                    if (auto* recovery = Engine::MissingResourceRecoveryContext::GetActiveContext())
                    {
                        Engine::MissingResourceEntry entry;
                        entry.EntityPersistentId = recovery->CurrentEntityPersistentId;
                        entry.EntityName = recovery->CurrentEntityName;
                        entry.ComponentType = recovery->CurrentComponentType;
                        entry.ComponentDisplayName = recovery->CurrentComponentDisplayName;
                        entry.PropertyName = std::string(key);
                        entry.ExpectedResourceType = detail::ExtractResourceTypeName<T>();
                        entry.AssetKey = assetKey;
                        entry.AssetPath = assetPath;
                        recovery->Entries.push_back(std::move(entry));

                        ENGINE_LOG_WARN("Missing resource loaded as empty handle: entity={} component={} property={} type={} key=\"{}\" path=\"{}\"",
                            recovery->CurrentEntityPersistentId, recovery->CurrentComponentType, key,
                            detail::ExtractResourceTypeName<T>(), Engine::Unicode::WideToUtf8(assetKey), Engine::Unicode::WideToUtf8(assetPath));

                        candidate.Reset();
                        isNull = true;
                        return {};
                    }
#elif defined(__EMSCRIPTEN__)
                    ENGINE_LOG_WARN("Wasm: unresolved resource loaded as empty handle: property={} key=\"{}\" path=\"{}\"",
                        key, Engine::Unicode::WideToUtf8(assetKey), Engine::Unicode::WideToUtf8(assetPath));
                    candidate.Reset();
                    isNull = true;
                    return {};
#endif
                    return { archive::ArchiveErrorCode::InvalidValue, "ResourceReference" };
                }

                candidate = Engine::ResourceHandle<T>(handle);
                return {};
            });
        if (result) value = std::move(candidate);
        return result;
    }

    template<typename T>
    bool EnsureHandleCodec(archive_reflection::PropertyCodecs& codecs)
    {
        using ResourceType = std::remove_cv_t<T>;
        if constexpr (std::is_base_of_v<Engine::Resource, ResourceType> &&
            !std::is_same_v<Engine::Resource, ResourceType>)
        {
            const std::type_index handleType(typeid(Engine::ResourceHandle<ResourceType>));
            if (codecs.HasCodec(handleType))
                return true;
            return codecs.Register<Engine::ResourceHandle<ResourceType>>(
                WriteHandle<ResourceType>, ReadHandle<ResourceType>);
        }
        return true;
    }

    template<typename T>
    struct DiscoveredHandleRegistration
    {
        static bool Register(archive_reflection::PropertyCodecs& codecs) { return EnsureHandleCodec<T>(codecs); }
    };

    template<typename T>
    struct DiscoveredHandleRegistration<Engine::ResourceHandle<T>>
    {
        static bool Register(archive_reflection::PropertyCodecs& codecs) { return EnsureHandleCodec<T>(codecs); }
    };

    template<typename Element, typename Allocator>
    struct DiscoveredHandleRegistration<std::vector<Element, Allocator>>
    {
        static bool Register(archive_reflection::PropertyCodecs& codecs)
        {
            return DiscoveredHandleRegistration<Element>::Register(codecs);
        }
    };

    template<typename Element, std::size_t N>
    struct DiscoveredHandleRegistration<std::array<Element, N>>
    {
        static bool Register(archive_reflection::PropertyCodecs& codecs)
        {
            return DiscoveredHandleRegistration<Element>::Register(codecs);
        }
    };

    template<typename Key, typename Mapped, typename Compare, typename Allocator>
    struct DiscoveredHandleRegistration<std::map<Key, Mapped, Compare, Allocator>>
    {
        static bool Register(archive_reflection::PropertyCodecs& codecs)
        {
            return DiscoveredHandleRegistration<Mapped>::Register(codecs);
        }
    };

    template<typename Key, typename Mapped, typename Hash, typename Equal, typename Allocator>
    struct DiscoveredHandleRegistration<std::unordered_map<Key, Mapped, Hash, Equal, Allocator>>
    {
        static bool Register(archive_reflection::PropertyCodecs& codecs)
        {
            return DiscoveredHandleRegistration<Mapped>::Register(codecs);
        }
    };
}

