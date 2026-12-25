#include "ResourceManager.h"
#include "RuntimePathScope.h"
#include "Mesh.h"
#include "Model.h"
#include "ModelRendererComponent.h"
#include "TerrainUtility.h"
#include "TerrainComponent.h"
#include "FoliageTypeAsset.h"
#include "Vertex.h"
#include "FoliageRenderData.h"
#include "TransformComponent.h"
#include "Texture.h"
#include "Material.h"
#include "MaterialInstance.h"
#include "Shader.h"
#include "ResourceBundleFileGuard.h"
#include "ResourceBundlePath.h"
#include "ResourceBundleReferenceArchive.h"
#include "ResourceHandleArchiveAdapter.h"
#include "ReflectionRegistry.h"
#include "Unicode.h"
#include <archive/BeveArchive.h>
#include <archive/JsonArchive.h>

#include <array>
#include <chrono>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <limits>

#if defined(_WIN32)
#include <Windows.h>
#include <winioctl.h>
#endif

using namespace Engine;

template<typename Archive>
static bool CheckBundleReferenceArchive()
{
    const ResourceBundleReference source{ 1, std::filesystem::path("../Textures/leaf.bamtex") };
    Archive writer;
    std::string bytes;
    if (!writer.WriteObject("Handle", source, archive_resource::WriteBundleReference) || !writer.Encode(bytes))
        return false;

    Archive reader;
    ResourceBundleReference restored{ 42, "keep" };
    if (!reader.Decode(bytes) ||
        !reader.ReadObject("Handle", restored, archive_resource::ReadBundleReference) ||
        restored.RootDepth != source.RootDepth || restored.RelativePath != source.RelativePath)
        return false;

    ResourceHandle<Mesh> handle;
    const auto unsupported = archive_resource::ReadHandle(reader, "Handle", handle);
    if (unsupported || unsupported.Code != archive::ArchiveErrorCode::InvalidOperation || handle.IsValid())
        return false;

    for (int test = 0; test < 8; ++test)
    {
        Archive invalidWriter;
        const auto written = invalidWriter.WriteObject("Handle", test,
            [](archive::IArchive& object, const int& which) -> archive::ArchiveResult
            {
                archive::ArchiveResult result;
                if (which != 6) result = object.Write("Null", which == 0);
                if (result && which == 1) result = object.Write("AssetPath", std::wstring(L"old.bamtex"));
                if (!result) return result;
                return object.WriteObject("BundleReference", which,
                    [](archive::IArchive& nested, const int& item) -> archive::ArchiveResult
                    {
                        auto value = nested.Write("Version", std::uint32_t(item == 2 ? 2 : 1));
                        if (value && item == 7) value = nested.Write("RootDepth", std::int32_t{ -1 });
                        else if (value && item != 3) value = nested.Write("RootDepth", std::uint32_t{ 1 });
                        if (value) value = nested.Write("RelativePath",
                            std::wstring(item == 4 ? L"/outside.bamtex" : item == 5 ? L"" : L"../leaf.bamtex"));
                        return value;
                    });
            });
        if (!written || !invalidWriter.Encode(bytes) || !reader.Decode(bytes))
            return false;
        restored = { 42, "keep" };
        if (reader.ReadObject("Handle", restored, archive_resource::ReadBundleReference) ||
            restored.RootDepth != 42 || restored.RelativePath != std::filesystem::path("keep"))
            return false;
        const auto rejected = archive_resource::ReadHandle(reader, "Handle", handle);
        if (rejected)
            return false;
    }

    Archive invalidPathWriter;
    const ResourceBundleReference invalidPath{ 0, std::filesystem::path("/outside.bamtex") };
    if (invalidPathWriter.WriteObject("Handle", invalidPath, archive_resource::WriteBundleReference))
        return false;
    return true;
}

static bool CheckBundleReferencePreloadRejection()
{
    archive::JsonArchive reader;
    const auto json = R"({"ResourceReferences":[{"AssetKey":"old","BundleReference":{"Version":1,"RootDepth":0,"RelativePath":"leaf.bamtex"}}]})";
    ResourceReferenceSet references{ { L"Keep", L"keep.bamtex" } };
    const auto original = references;
    if (!reader.Decode(json))
        return false;
    const auto result = archive_resource::ReadResourceReferences(reader, "ResourceReferences", references);
    return !result && result.Code == archive::ArchiveErrorCode::UnsupportedType && references == original;
}

static bool CheckResourceBundlePaths()
{
    namespace fs = std::filesystem;
    std::error_code error;
    const auto temp = fs::temp_directory_path(error);
    if (error)
        return false;

    const auto root = temp / "BamBundlePathCheck" / "tree";
    const auto document = root / "Materials" / "leaf.bammatinst";
    const auto target = root / "Textures" / "..name.png";
    const auto relative = MakeResourceBundlePath(root, document, target);
    if (!relative || *relative != fs::path("../Textures/..name.png"))
        return false;

    const auto resolved = ResolveResourceBundlePath(root, document, *relative);
    if (!resolved || !PlatformPath::IsSamePath(*resolved, target))
        return false;

    const auto movedRoot = temp / "BamBundlePathCheckMoved" / "tree";
    const auto moved = ResolveResourceBundlePath(movedRoot, movedRoot / "Materials" / "leaf.bammatinst", *relative);
    if (!moved || !PlatformPath::IsSamePath(*moved, movedRoot / "Textures" / "..name.png"))
        return false;

    const auto sameFolder = MakeResourceBundlePath(root, document, root / "Materials" / "other.bammatinst");
    if (!sameFolder || *sameFolder != fs::path("other.bammatinst"))
        return false;

    const auto depth = GetResourceBundleRootDepth(root, document);
    if (!depth || *depth != 1)
        return false;
    const auto foundRoot = ResolveResourceBundleRoot(temp / "BamBundlePathCheck", document, *depth);
    if (!foundRoot || !PlatformPath::IsSamePath(*foundRoot, root))
        return false;
    const auto movedFoundRoot = ResolveResourceBundleRoot(temp / "BamBundlePathCheckMoved",
        movedRoot / "Materials" / "leaf.bammatinst", *depth);
    if (!movedFoundRoot || !PlatformPath::IsSamePath(*movedFoundRoot, movedRoot))
        return false;
    const auto localRoot = ResolveResourceBundleRoot(root, document, 0);
    if (!localRoot || !PlatformPath::IsSamePath(*localRoot, root / "Materials"))
        return false;
    const auto pastAllowedRoot = ResolveResourceBundleRoot(root, document, 2);
    if (pastAllowedRoot || pastAllowedRoot.error() != ResourceBundlePathError::OutsideBundle)
        return false;
    const auto excessiveDepth = ResolveResourceBundleRoot(root, document, (std::numeric_limits<std::size_t>::max)());
    if (excessiveDepth || excessiveDepth.error() != ResourceBundlePathError::OutsideBundle)
        return false;

    const auto allowed = root.parent_path();
    const auto survivesMove = [&](const char* name, const std::vector<FilePathChange>& moves, bool expected)
    {
        const auto result = DoesResourceBundleReferenceSurviveMove(allowed, document, *depth, *relative, moves);
        if (!result)
        {
            std::fprintf(stderr, "[FAIL] Bundle move %s: path error=%d\n", name, static_cast<int>(result.error()));
            return false;
        }
        if (*result != expected)
        {
            std::fprintf(stderr, "[FAIL] Bundle move %s: expected=%d, actual=%d\n", name,
                static_cast<int>(expected), static_cast<int>(*result));
            return false;
        }
        return true;
    };
    const auto renamedRoot = allowed / "renamed-tree";
    // Renaming the document directory at the same depth preserves ../Textures/..name.png.
    if (!survivesMove("unchanged", {}, true) ||
        !survivesMove("bundle rename", { { root, renamedRoot } }, true) ||
        !survivesMove("document rename", { { document, document.parent_path() / "renamed.bammatinst" } }, true) ||
        !survivesMove("target rename", { { target, target.parent_path() / "renamed.png" } }, false) ||
        !survivesMove("document directory rename", { { root / "Materials", root / "OtherMaterials" } }, true) ||
        !survivesMove("document depth change", { { root / "Materials", root / "Nested" / "Materials" } }, false) ||
        !survivesMove("target directory rename", { { root / "Textures", root / "OtherTextures" } }, false) ||
        !survivesMove("outside allowed root", { { root, temp / "outside-tree" } }, false))
        return false;
    const auto invalidMoveReference = DoesResourceBundleReferenceSurviveMove(
        allowed, document, *depth, "../../outside.png", {});
    if (invalidMoveReference || invalidMoveReference.error() != ResourceBundlePathError::OutsideBundle)
        return false;

    const auto escaped = ResolveResourceBundlePath(root, document, "../../outside.png");
    if (escaped || escaped.error() != ResourceBundlePathError::OutsideBundle)
        return false;
    const auto sibling = MakeResourceBundlePath(root, document, temp / "BamBundlePathCheck" / "tree-other" / "x.png");
    if (sibling || sibling.error() != ResourceBundlePathError::OutsideBundle)
        return false;
    const auto outsideDocument = ResolveResourceBundlePath(root, temp / "outside.bammatinst", "texture.png");
    if (outsideDocument || outsideDocument.error() != ResourceBundlePathError::OutsideBundle)
        return false;
    const auto absolute = ResolveResourceBundlePath(root, document, target);
    if (absolute || absolute.error() != ResourceBundlePathError::NotRelative)
        return false;
    const auto uri = ResolveResourceBundlePath(root, document, "Project://Textures/leaf.png");
    if (uri || uri.error() != ResourceBundlePathError::InvalidPath)
        return false;
    const auto directory = ResolveResourceBundlePath(root, document, "../Textures/..");
    if (directory || directory.error() != ResourceBundlePathError::InvalidPath)
        return false;
    const auto stream = ResolveResourceBundlePath(root, document, "../Textures/leaf.png:stream");
    if (stream || stream.error() != ResourceBundlePathError::InvalidPath)
        return false;
#if defined(_WIN32)
    const auto driveRelative = ResolveResourceBundlePath(root, document, "C:leaf.png");
    if (driveRelative || driveRelative.error() != ResourceBundlePathError::NotRelative)
        return false;
    const auto unc = ResolveResourceBundlePath(root, document, R"(\\server\share\leaf.png)");
    if (unc || unc.error() != ResourceBundlePathError::NotRelative)
        return false;
    const auto caseVariant = MakeResourceBundlePath(root, root / "materials" / "leaf.bammatinst", target);
    if (!caseVariant || *caseVariant != *relative)
        return false;
    const auto unicodeRoot = root / L"\uB098\uBB34";
    const auto unicodeRelative = MakeResourceBundlePath(unicodeRoot, unicodeRoot / "leaf.bammatinst",
        unicodeRoot / L"\uC78E.png");
    if (!unicodeRelative || *unicodeRelative != fs::path(L"\uC78E.png"))
        return false;
#endif
    return true;
}

#if defined(_WIN32)
static std::error_code CreateTestDirectoryJunction(const std::filesystem::path& junction,
    const std::filesystem::path& target)
{
    namespace fs = std::filesystem;
    const auto targetPath = fs::path(target).make_preferred();
    const auto rootName = targetPath.root_name().native();
    if (!targetPath.is_absolute() || rootName.size() != 2 || rootName[1] != L':')
        return std::make_error_code(std::errc::operation_not_supported);

    const std::wstring printName = targetPath.native();
    const std::wstring substituteName = L"\\??\\" + printName;
    const std::size_t substituteBytes = substituteName.size() * sizeof(wchar_t);
    const std::size_t printBytes = printName.size() * sizeof(wchar_t);
    const std::size_t pathBytes = substituteBytes + sizeof(wchar_t) + printBytes + sizeof(wchar_t);
    constexpr std::size_t maxReparseBufferSize = 16 * 1024;
    struct MountPointHeader
    {
        DWORD Tag;
        WORD DataLength;
        WORD Reserved;
        WORD SubstituteOffset;
        WORD SubstituteLength;
        WORD PrintOffset;
        WORD PrintLength;
    };
    static_assert(sizeof(MountPointHeader) == 16);
    if (sizeof(MountPointHeader) + pathBytes > maxReparseBufferSize)
        return std::make_error_code(std::errc::filename_too_long);

    std::error_code error;
    if (!fs::create_directory(junction, error))
        return error ? error : std::make_error_code(std::errc::file_exists);

    const MountPointHeader header{
        IO_REPARSE_TAG_MOUNT_POINT,
        static_cast<WORD>(sizeof(MountPointHeader) - 8 + pathBytes),
        0, 0, static_cast<WORD>(substituteBytes),
        static_cast<WORD>(substituteBytes + sizeof(wchar_t)), static_cast<WORD>(printBytes)
    };
    std::vector<std::byte> buffer(sizeof(header) + pathBytes);
    std::memcpy(buffer.data(), &header, sizeof(header));
    std::memcpy(buffer.data() + sizeof(header), substituteName.c_str(), substituteBytes + sizeof(wchar_t));
    std::memcpy(buffer.data() + sizeof(header) + header.PrintOffset, printName.c_str(), printBytes + sizeof(wchar_t));

    HANDLE handle = CreateFileW(junction.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return { static_cast<int>(GetLastError()), std::system_category() };
    DWORD returned = 0;
    const BOOL created = DeviceIoControl(handle, FSCTL_SET_REPARSE_POINT, buffer.data(),
        static_cast<DWORD>(buffer.size()), nullptr, 0, &returned, nullptr);
    const DWORD lastError = created ? ERROR_SUCCESS : GetLastError();
    CloseHandle(handle);
    return { static_cast<int>(lastError), std::system_category() };
}

static bool CheckResourceBundleFileGuard()
{
    namespace fs = std::filesystem;
    const auto fail = [](const char* stage, const std::error_code& error = {})
    {
        std::fprintf(stderr, "[FAIL] Resource bundle file guard: %s (system=%d, %s)\n",
            stage, error.value(), error.message().c_str());
        return false;
    };
    const auto failGuard = [](const char* stage, const std::expected<void, ResourceBundleFileError>& result)
    {
        if (result)
        {
            std::fprintf(stderr, "[FAIL] Resource bundle file guard: %s unexpectedly succeeded\n", stage);
        }
        else
        {
            const auto& error = result.error();
            const auto path = Unicode::WideToUtf8(error.Path.wstring());
            std::fprintf(stderr, "[FAIL] Resource bundle file guard: %s (code=%d, path=\"%s\", system=%d, %s)\n",
                stage, static_cast<int>(error.Code), path.c_str(), error.SystemError.value(),
                error.SystemError.message().c_str());
        }
        return false;
    };
    std::error_code error;
    AssetId id;
    if (!AssetId::Generate(id, error))
        return fail("generate temporary directory ID", error);
    const auto temp = fs::temp_directory_path(error);
    if (error)
        return fail("find temporary directory", error);
    const auto directory = temp / ("BamBundleGuard-" + id.ToString());
    if (!fs::create_directory(directory, error) || error)
        return fail("create temporary directory", error);

    const auto root = directory / "Bundle";
    const auto outside = directory / "Outside";
    const auto document = root / "model.bammodel";
    const auto target = root / "texture.bamtexture";
    const auto conflictPath = root / "conflict.bamtexture";
    const auto renamed = root / "renamed.bamtexture";
    const auto hardLink = root / "hardlink.bamtexture";
    const auto link = root / "Redirect";
    const auto outsideFile = outside / "texture.bamtexture";
    const auto outsideDocument = outside / "model.bammodel";
    struct FilesScope
    {
        std::vector<fs::path> Paths;
        ~FilesScope()
        {
            std::error_code ignored;
            for (const auto& path : Paths)
                fs::remove(path, ignored);
        }
    } files{ { link, hardLink, renamed, target, conflictPath, document, outsideFile, outsideDocument, root, outside, directory } };

    if (!fs::create_directory(root, error) || error || !fs::create_directory(outside, error) || error)
        return fail("create test directories", error);
    for (const auto& path : { document, target, conflictPath, outsideFile, outsideDocument })
    {
        std::ofstream file(path, std::ios::binary);
        if (!file || !(file << "test"))
            return fail("create test file");
    }

    {
        ResourceBundleFileGuard guard;
        const auto locked = guard.Lock(root, document, target);
        if (!locked)
            return failGuard("lock regular files", locked);
        const auto repeated = guard.Lock(root, document, target);
        if (repeated || repeated.error().Code != ResourceBundleFileErrorCode::AlreadyLocked)
            return failGuard("reject repeated lock", repeated);
        std::ofstream writer(target, std::ios::binary | std::ios::app);
        if (writer)
            return fail("write succeeded while locked");
        {
            std::ifstream reader(target, std::ios::binary);
            if (!reader)
                return fail("read failed while locked");
        }
        HANDLE parent = CreateFileW(root.c_str(), DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (parent != INVALID_HANDLE_VALUE)
        {
            CloseHandle(parent);
            return fail("directory delete access succeeded while locked");
        }
        const auto parentError = GetLastError();
        if (parentError != ERROR_SHARING_VIOLATION)
            return fail("directory delete access failed for unexpected reason",
                { static_cast<int>(parentError), std::system_category() });
        fs::rename(target, renamed, error);
        if (!error)
            return fail("rename succeeded while locked");
    }
    HANDLE parent = CreateFileW(root.c_str(), DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (parent == INVALID_HANDLE_VALUE)
        return fail("directory delete access after unlocking",
            { static_cast<int>(GetLastError()), std::system_category() });
    CloseHandle(parent);
    error.clear();
    fs::rename(target, renamed, error);
    if (error)
        return fail("rename after unlocking", error);
    fs::rename(renamed, target, error);
    if (error)
        return fail("restore file name", error);

    {
        const auto mountName = "BundleTest-" + id.ToString();
        if (!PlatformPath::RegisterContentMount({ mountName, directory, true, false }))
            return fail("register test mount");
        struct MountScope
        {
            std::string Name;
            ~MountScope() { PlatformPath::UnregisterContentMount(Name); }
        } mount{ mountName };

        if (!ResourceManager::Create())
            return fail("create resource manager");
        struct ManagerScope
        {
            ~ManagerScope() { ResourceManager::Destroy(); }
        } managerScope;

        auto& manager = ResourceManager::Get();
        auto* insideMesh = Mesh::CreateEmpty();
        insideMesh->SetPath(target.wstring());
        const auto inside = manager.AddResource<Mesh>(target.wstring(), insideMesh);
        auto* outsideMesh = Mesh::CreateEmpty();
        outsideMesh->SetPath(outsideFile.wstring());
        const auto copied = manager.AddResource<Mesh>(outsideFile.wstring(), outsideMesh);
        auto* aliasMesh = Mesh::CreateEmpty();
        aliasMesh->SetPath(outsideFile.wstring());
        const auto alias = manager.AddResource<Mesh>(conflictPath.wstring(), aliasMesh);
        if (!inside.IsValid() || !copied.IsValid() || !alias.IsValid() ||
            inside.GetRawHandle() == copied.GetRawHandle())
            return fail("register distinct test resources");

        const auto checkBundle = [&]<typename Archive>() -> bool
        {
            {
                ResourceArchiveContext writeContext{ document, {}, root };
                Archive bundleWriter;
                bundleWriter.SetWriteContext(&writeContext);
                if (!archive_resource::WriteHandle(bundleWriter, "Inside", inside) ||
                    !archive_resource::WriteHandle(bundleWriter, "Outside", copied))
                    return fail("write bundle and external handles");
                std::string encoded;
                Archive bundleReader;
                if (!bundleWriter.Encode(encoded) || !bundleReader.Decode(encoded))
                    return fail("encode and decode written handles");
                ResourceBundleReference written;
                if (!bundleReader.ReadObject("Inside", written, archive_resource::ReadBundleReference) ||
                    written.RootDepth != 0 || written.RelativePath != fs::path("texture.bamtexture"))
                    return fail("write internal bundle reference");
                auto readContext = MakeResourceReadContext(document);
                bundleReader.SetReadContext(&readContext);
                ResourceHandle<Mesh> restored;
                if (!archive_resource::ReadHandle(bundleReader, "Inside", restored) ||
                    restored.GetRawHandle() != inside.GetRawHandle())
                    return fail("read written bundle reference");
                const auto* provenance = restored.GetBundleProvenance();
                if (!provenance || !PlatformPath::IsSamePath(provenance->DocumentPath, document) ||
                    provenance->RootDepth != 0 || provenance->RelativePath != fs::path("texture.bamtexture") ||
                    inside.GetBundleProvenance())
                    return fail("keep bundle provenance per reference rather than per resource");

                ResourceArchiveContext preserveContext = MakeResourceReadContext(document);
                bool preservedBundle = false;
                preserveContext.BundleReferenceEncountered = &preservedBundle;
                preserveContext.PreserveBundleReferences = true;
                Archive preserveWriter;
                preserveWriter.SetWriteContext(&preserveContext);
                if (!archive_resource::WriteHandle(preserveWriter, "Bundle", restored) ||
                    !archive_resource::WriteHandle(preserveWriter, "Legacy", inside) || !preservedBundle)
                    return fail("write same resource with distinct reference kinds");
                Archive preserveReader;
                if (!preserveWriter.Encode(encoded) || !preserveReader.Decode(encoded) ||
                    !preserveReader.ReadObject("Bundle", written, archive_resource::ReadBundleReference) ||
                    written.RootDepth != provenance->RootDepth || written.RelativePath != provenance->RelativePath)
                    return fail("preserve original bundle reference");
                preserveReader.SetReadContext(&readContext);
                ResourceHandle<Mesh> roundTrip;
                if (!archive_resource::ReadHandle(preserveReader, "Bundle", roundTrip) ||
                    roundTrip.GetRawHandle() != restored.GetRawHandle() || !roundTrip.GetBundleProvenance())
                    return fail("read preserved bundle reference");
                bool legacyHasBundle = true;
                const auto legacyResult = preserveReader.ReadObject("Legacy", legacyHasBundle,
                    [](archive::IArchive& object, bool& exists) -> archive::ArchiveResult
                    {
                        return object.HasField("BundleReference", exists);
                    });
                if (!legacyResult || legacyHasBundle)
                    return fail("preserve legacy reference for the same resource");

                preserveContext.DocumentPath = outsideDocument;
                Archive otherDocumentWriter;
                otherDocumentWriter.SetWriteContext(&preserveContext);
                if (archive_resource::WriteHandle(otherDocumentWriter, "Handle", restored))
                    return fail("reject provenance from a different document");
                preserveContext.DocumentPath = document;
                preserveContext.BundleAllowedRoot = outside;
                Archive invalidBoundWriter;
                invalidBoundWriter.SetWriteContext(&preserveContext);
                if (archive_resource::WriteHandle(invalidBoundWriter, "Handle", restored))
                    return fail("reject provenance outside allowed root");
                preserveContext.BundleAllowedRoot = directory;
                preserveContext.BundleWriteRoot = root;
                Archive conflictingModeWriter;
                conflictingModeWriter.SetWriteContext(&preserveContext);
                if (archive_resource::WriteHandle(conflictingModeWriter, "Handle", restored))
                    return fail("reject conflicting bundle write modes");
                preserveContext.BundleWriteRoot.clear();
                ResourceHandle<Mesh> wrongTarget = copied;
                ResourceHandleArchiveAccess::SetBundleProvenance(wrongTarget,
                    std::make_shared<const ResourceBundleProvenance>(*provenance));
                Archive wrongTargetWriter;
                wrongTargetWriter.SetWriteContext(&preserveContext);
                if (archive_resource::WriteHandle(wrongTargetWriter, "Handle", wrongTarget))
                    return fail("reject provenance pointing to another resource");

                ResourceHandle<Mesh> copy(restored);
                ResourceHandle<Mesh> assigned;
                assigned = copy;
                ResourceHandle<Mesh> moved(std::move(assigned));
                if (!copy.GetBundleProvenance() || !moved.GetBundleProvenance() ||
                    assigned.GetBundleProvenance() || assigned.GetRawHandle().IsValid())
                    return fail("preserve bundle provenance through handle copy and move");
                ResourceHandle<Resource> base(restored);
                base = inside;
                if (base.GetBundleProvenance())
                    return fail("replace provenance when assigning the same raw handle from a legacy reference");
                base = restored;
                if (!base.GetBundleProvenance())
                    return fail("preserve provenance when assigning the same raw handle across types");
                base = std::move(copy);
                if (!base.IsValid() || !base.GetBundleProvenance() || copy.GetRawHandle().IsValid() ||
                    copy.GetBundleProvenance())
                    return fail("transfer same raw handle and provenance when moving across types");
                moved.Reset();
                if (moved.GetBundleProvenance() || moved.GetRawHandle().IsValid())
                    return fail("clear bundle provenance with the handle");

                ResourceHandle<Mesh> external;
                if (!archive_resource::ReadHandle(bundleReader, "Outside", external) ||
                    external.GetRawHandle() != copied.GetRawHandle() || external.GetBundleProvenance())
                    return fail("do not attach bundle provenance to a legacy reference");
                bool hasLegacy = false;
                bool hasBundle = true;
                auto result = bundleReader.ReadObject("Outside", hasLegacy,
                    [&](archive::IArchive& object, bool& hasPath) -> archive::ArchiveResult
                    {
                        auto checked = object.HasField("AssetPath", hasPath);
                        if (checked) checked = object.HasField("BundleReference", hasBundle);
                        return checked;
                    });
                if (!result || !hasLegacy || hasBundle)
                    return fail("keep external reference in legacy format");

                writeContext.DocumentPath = root / "Materials" / "model.bammodel";
                Archive nestedWriter;
                nestedWriter.SetWriteContext(&writeContext);
                Archive nestedReader;
                if (!archive_resource::WriteHandle(nestedWriter, "Handle", inside) ||
                    !nestedWriter.Encode(encoded) || !nestedReader.Decode(encoded) ||
                    !nestedReader.ReadObject("Handle", written, archive_resource::ReadBundleReference) ||
                    written.RootDepth != 1 || written.RelativePath != fs::path("../texture.bamtexture"))
                    return fail("write nested document bundle reference");

                writeContext.DocumentPath = outsideDocument;
                Archive invalidWriter;
                invalidWriter.SetWriteContext(&writeContext);
                if (archive_resource::WriteHandle(invalidWriter, "Handle", inside))
                    return fail("reject bundle write outside root");
            }
            {
                ResourceReferenceArchiveContext references;
                Archive legacyWriter;
                legacyWriter.SetWriteContext(&references);
                if (!archive_resource::WriteHandle(legacyWriter, "Handle", inside) ||
                    references.References.size() != 1)
                    return fail("preserve legacy reference collection");
                bool hasBundle = true;
                const auto result = legacyWriter.ReadObject("Handle", hasBundle,
                    [](archive::IArchive& object, bool& exists) -> archive::ArchiveResult
                    {
                        return object.HasField("BundleReference", exists);
                    });
                if (!result || hasBundle)
                    return fail("keep normal writes in legacy format");
            }

            Archive writer;
            const ResourceBundleReference reference{ 0, "texture.bamtexture" };
            std::string bytes;
            if (!writer.WriteObject("Handle", reference, archive_resource::WriteBundleReference) ||
                !writer.Encode(bytes))
                return fail("encode bundle handle");
            Archive reader;
            if (!reader.Decode(bytes))
                return fail("decode bundle handle");

            auto context = MakeResourceReadContext(document);
            if (!PlatformPath::IsSamePath(context.BundleAllowedRoot, directory))
                return fail("discover test mount boundary");
            reader.SetReadContext(&context);
            ResourceHandle<Mesh> restored;
            auto result = archive_resource::ReadHandle(reader, "Handle", restored);
            if (!result || restored.GetRawHandle() != inside.GetRawHandle())
                return fail("resolve original bundle handle");

            context = MakeResourceReadContext(outsideDocument);
            result = archive_resource::ReadHandle(reader, "Handle", restored);
            if (!result || restored.GetRawHandle() != copied.GetRawHandle())
                return fail("resolve copied bundle handle");

            ResourceHandle<Texture> wrongType;
            result = archive_resource::ReadHandle(reader, "Handle", wrongType);
            if (result || result.Code != archive::ArchiveErrorCode::InvalidValue || wrongType.IsValid())
                return fail("reject bundle target type mismatch");

            for (const ResourceBundleReference invalid : {
                ResourceBundleReference{ 0, "../Outside/texture.bamtexture" },
                ResourceBundleReference{ 100, "texture.bamtexture" },
                ResourceBundleReference{ 0, "conflict.bamtexture" } })
            {
                Archive invalidWriter;
                if (!invalidWriter.WriteObject("Handle", invalid, archive_resource::WriteBundleReference) ||
                    !invalidWriter.Encode(bytes) || !reader.Decode(bytes))
                    return fail("prepare escaping bundle reference");
                context = MakeResourceReadContext(document);
                restored = copied;
                result = archive_resource::ReadHandle(reader, "Handle", restored);
                if (result || restored.GetRawHandle() != copied.GetRawHandle())
                    return fail("reject escaping bundle reference");
            }

            Archive missingWriter;
            const ResourceBundleReference missing{ 0, "missing.bamtexture" };
            if (!missingWriter.WriteObject("Handle", missing, archive_resource::WriteBundleReference) ||
                !missingWriter.Encode(bytes) || !reader.Decode(bytes))
                return fail("prepare missing bundle target");
            context = MakeResourceReadContext(document);
            Archive validWriter;
            std::string validBytes;
            if (!validWriter.WriteObject("Handle", reference, archive_resource::WriteBundleReference) ||
                !validWriter.Encode(validBytes))
                return fail("prepare valid bundle target");
            Archive validReader;
            validReader.SetReadContext(&context);
            if (!validReader.Decode(validBytes) || !archive_resource::ReadHandle(validReader, "Handle", restored))
                return fail("restore handle before failed read");
            const auto* previousProvenance = restored.GetBundleProvenance();
            result = archive_resource::ReadHandle(reader, "Handle", restored);
            if (result || restored.GetRawHandle() != inside.GetRawHandle() ||
                !previousProvenance || restored.GetBundleProvenance() != previousProvenance)
                return fail("preserve handle when bundle target is missing");
            return true;
        };
        if (!checkBundle.template operator()<archive::JsonArchive>() ||
            !checkBundle.template operator()<archive::BeveArchive>())
            return false;
    }

    {
        ResourceBundleFileGuard guard;
        const auto escaped = guard.Lock(root, document, outsideFile);
        if (escaped || escaped.error().Code != ResourceBundleFileErrorCode::InvalidPath)
            return failGuard("reject outside target", escaped);
        const auto missing = guard.Lock(root, document, root / "missing.bamtexture");
        if (missing || missing.error().Code != ResourceBundleFileErrorCode::OpenFailed ||
            !missing.error().SystemError)
            return failGuard("report missing target", missing);
        const auto unnormalized = guard.Lock(root, document, root / "." / "texture.bamtexture");
        if (unnormalized || unnormalized.error().Code != ResourceBundleFileErrorCode::InvalidPath)
            return failGuard("reject unnormalized path", unnormalized);
        const auto ambiguousName = guard.Lock(root, document, root / "texture.bamtexture.");
        if (ambiguousName || ambiguousName.error().Code != ResourceBundleFileErrorCode::InvalidPath)
            return failGuard("reject ambiguous Windows path", ambiguousName);
    }

    error.clear();
    fs::create_hard_link(target, hardLink, error);
    if (!error)
    {
        ResourceBundleFileGuard guard;
        const auto linked = guard.Lock(root, document, target);
        if (linked || linked.error().Code != ResourceBundleFileErrorCode::HardLink)
            return failGuard("reject hard link", linked);
        if (!fs::remove(hardLink, error) || error)
            return fail("remove test hard link", error);
    }
    else
    {
        std::fprintf(stderr, "[SKIP] Resource bundle hard-link check: %s\n", error.message().c_str());
    }

    error.clear();
    fs::create_directory_symlink(outside, link, error);
    if (error)
    {
        std::fprintf(stderr, "[INFO] Directory symlink unavailable: %s; trying a junction\n", error.message().c_str());
        error = CreateTestDirectoryJunction(link, outside);
        if (error)
        {
            if (error == std::errc::operation_not_supported ||
                (error.category() == std::system_category() &&
                    (error.value() == ERROR_INVALID_FUNCTION || error.value() == ERROR_PRIVILEGE_NOT_HELD)))
            {
                std::fprintf(stderr, "[SKIP] Resource bundle directory-link check: %s\n", error.message().c_str());
                return true;
            }
            return fail("create directory junction", error);
        }
        std::fprintf(stderr, "[INFO] Directory junction created for reparse-point check\n");
    }

    if (!fs::is_regular_file(link / outsideFile.filename(), error) || error)
        return fail("verify directory link target", error);
    {
        ResourceBundleFileGuard guard;
        const auto linked = guard.Lock(root, document, link / outsideFile.filename());
        if (linked || linked.error().Code != ResourceBundleFileErrorCode::ReparsePoint)
            return failGuard("reject directory link", linked);
    }
    if (!fs::remove(link, error) || error)
    {
        return fail("remove test directory link", error);
    }
    return true;
}
#endif

#if defined(_WIN32)
template<typename Archive>
static bool CheckColdBundleCopy(const wchar_t* documentName, const wchar_t* meshName)
{
    namespace fs = std::filesystem;
    const auto fail = [](const char* stage)
    {
        std::fprintf(stderr, "[FAIL] Cold bundle copy: %s\n", stage);
        return false;
    };

    std::error_code error;
    AssetId id;
    if (!AssetId::Generate(id, error))
        return fail("generate temporary directory ID");
    const auto temp = fs::temp_directory_path(error);
    if (error)
        return fail("find temporary directory");
    const auto directory = temp / ("BamColdBundle-" + id.ToString());
    if (!fs::create_directory(directory, error) || error)
        return fail("create temporary directory");

    const auto original = directory / "Original";
    const auto copied = directory / "Copied";
    const auto originalDocument = original / "Materials" / documentName;
    const auto copiedDocument = copied / "Materials" / documentName;
    const auto originalMesh = original / "Meshes" / meshName;
    const auto copiedMesh = copied / "Meshes" / meshName;
    const auto modelName = fs::path(documentName).extension() == L".json" ? L"tree.bammodel.json" : L"tree.bammodel";
    const auto originalModel = original / "Materials" / modelName;
    const auto copiedModel = copied / "Materials" / modelName;
    const auto saveAsModel = copied / "Materials" / (std::wstring(L"save-as-") + modelName);
    struct FilesScope
    {
        std::vector<fs::path> Paths;
        ~FilesScope()
        {
            std::error_code ignored;
            for (const auto& path : Paths)
                fs::remove(path, ignored);
        }
    } files{ { saveAsModel, copiedDocument, copiedModel, copiedMesh, copied / "Materials", copied / "Meshes", copied,
        originalDocument, originalModel, originalMesh, original / "Materials", original / "Meshes", original, directory } };

    if (!fs::create_directories(originalDocument.parent_path(), error) || error ||
        !fs::create_directories(originalMesh.parent_path(), error) || error)
        return fail("create bundle directories");

    const auto mountName = "ColdBundle-" + id.ToString();
    // The fixture saves meshes and models within the bundle mount before reloading them.
    if (!PlatformPath::RegisterContentMount({ mountName, directory, false, false }))
        return fail("register test mount");
    struct MountScope
    {
        std::string Name;
        ~MountScope() { PlatformPath::UnregisterContentMount(Name); }
    } mount{ mountName };

    if (!ReflectionRegistry::Create())
        return fail("create reflection registry");
    struct ReflectionScope
    {
        ~ReflectionScope() { ReflectionRegistry::Destroy(); }
    } reflection;

    if (!ResourceManager::Create())
        return fail("create resource manager");
    struct ManagerScope
    {
        ~ManagerScope() { ResourceManager::Destroy(); }
    } managerScope;
    auto& manager = ResourceManager::Get();

    {
        Mesh* mesh = Mesh::CreateEmpty();
        if (!mesh)
            return fail("create fixture mesh");
        struct MeshScope
        {
            Mesh* Value;
            ~MeshScope() { Value->Free(); delete Value; }
        } meshScope{ mesh };
        vec3 positions[] = { vec3(2.0f, 0.0f, 0.0f), vec3(3.0f, 0.0f, 0.0f), vec3(2.0f, 1.0f, 0.0f) };
        uint32 indices[] = { 0, 1, 2 };
        if (mesh->SetStreamBuffer(EMeshStream::Position, positions, 3, sizeof(vec3)) != EResult::Success ||
            mesh->SetIndexBuffer(indices, 3, sizeof(uint32)) != EResult::Success)
            return fail("prepare fixture mesh");
        const auto saved = fs::path(meshName).extension() == L".json"
            ? manager.SaveToJsonFile(mesh, originalMesh.wstring())
            : manager.SaveToBeveFile(mesh, originalMesh.wstring());
        if (saved != EResult::Success)
            return fail("save fixture mesh");
        const auto resaved = fs::path(meshName).extension() == L".json"
            ? manager.SaveToJsonFile(mesh, originalMesh.wstring())
            : manager.SaveToBeveFile(mesh, originalMesh.wstring());
        if (resaved != EResult::Success)
            return fail("overwrite ordinary resource");
    }

    const ResourceBundleReference reference{ 1, fs::path("..") / "Meshes" / meshName };
    Archive writer;
    if (!writer.WriteObject("Handle", reference, archive_resource::WriteBundleReference) ||
        !writer.SaveToFile(originalDocument))
        return fail("save bundle document");
    fs::copy(original, copied, fs::copy_options::recursive, error);
    if (error)
        return fail("copy bundle directory");

    if (manager.IsValid(manager.FindHandleByFilePath(originalMesh.wstring())) ||
        manager.IsValid(manager.FindHandleByFilePath(copiedMesh.wstring())))
        return fail("fixture unexpectedly cached");

    const auto load = [&](const fs::path& document, ResourceHandle<Mesh>& handle) -> bool
    {
        Archive reader;
        if (!reader.LoadFromFile(document))
            return false;
        auto context = MakeResourceReadContext(document);
        if (!PlatformPath::IsSamePath(context.BundleAllowedRoot, directory))
            return false;
        reader.SetReadContext(&context);
        return static_cast<bool>(archive_resource::ReadHandle(reader, "Handle", handle));
    };

    ResourceHandle<Mesh> originalHandle;
    if (!load(originalDocument, originalHandle) || !originalHandle.IsValid() ||
        !PlatformPath::IsSamePath(PlatformPath::ResolveUri(originalHandle->GetPath()), originalMesh))
        return fail("cold load original mesh");

    ResourceHandle<Mesh> copiedHandle;
    if (!load(copiedDocument, copiedHandle) || !copiedHandle.IsValid() ||
        copiedHandle.GetRawHandle() == originalHandle.GetRawHandle() ||
        !PlatformPath::IsSamePath(PlatformPath::ResolveUri(copiedHandle->GetPath()), copiedMesh))
        return fail("cold load copied mesh while original is cached");
    if (originalHandle->GetVertexCount() != 3 || originalHandle->GetIndexCount() != 3 ||
        copiedHandle->GetVertexCount() != 3 || copiedHandle->GetIndexCount() != 3 ||
        originalHandle->GetRawStreamData(EMeshStream::Position) != copiedHandle->GetRawStreamData(EMeshStream::Position) ||
        originalHandle->GetRawIndexData() != copiedHandle->GetRawIndexData())
        return fail("compare loaded mesh contents");

    {
        ModelCreateDesc desc;
        desc.Key = originalModel.wstring();
        desc.Path = originalModel.wstring();
        desc.Meshes.push_back(originalHandle);
        ModelNode node;
        node.Name = L"Tree";
        node.MeshIndices.push_back(0);
        desc.Nodes.push_back(std::move(node));
        Model* model = Model::Create(&desc);
        if (!model)
            return fail("create fixture model");
        struct ModelScope
        {
            Model* Value;
            ~ModelScope() { Value->Free(); delete static_cast<Resource*>(Value); }
        } modelScope{ model };
        const auto saved = fs::path(modelName).extension() == L".json"
            ? manager.SaveToJsonFile(model, originalModel.wstring(), original)
            : manager.SaveToBeveFile(model, originalModel.wstring(), original);
        if (saved != EResult::Success)
            return fail("save model with bundle context");
        std::ifstream beforeFile(originalModel, std::ios::binary);
        const std::string before((std::istreambuf_iterator<char>(beforeFile)), std::istreambuf_iterator<char>());
        if (!beforeFile.is_open() || beforeFile.bad() || before.empty())
            return fail("read saved model");
        beforeFile.close();
        const auto rejected = fs::path(modelName).extension() == L".json"
            ? manager.SaveToJsonFile(model, originalModel.wstring(), original / "Meshes")
            : manager.SaveToBeveFile(model, originalModel.wstring(), original / "Meshes");
        std::ifstream afterFile(originalModel, std::ios::binary);
        const std::string after((std::istreambuf_iterator<char>(afterFile)), std::istreambuf_iterator<char>());
        if (rejected != EResult::InvalidArgument || !afterFile.is_open() || afterFile.bad() || before != after)
            return fail("invalid bundle root must preserve saved model");
        afterFile.close();
        const auto ordinarySave = fs::path(modelName).extension() == L".json"
            ? manager.SaveToJsonFile(model, originalModel.wstring())
            : manager.SaveToBeveFile(model, originalModel.wstring());
        const auto explicitSave = fs::path(modelName).extension() == L".json"
            ? manager.SaveToJsonFile(model, originalModel.wstring(), original)
            : manager.SaveToBeveFile(model, originalModel.wstring(), original);
        std::ifstream protectedFile(originalModel, std::ios::binary);
        const std::string protectedBytes((std::istreambuf_iterator<char>(protectedFile)), std::istreambuf_iterator<char>());
        if (ordinarySave != EResult::NotImplemented || explicitSave != EResult::NotImplemented ||
            !protectedFile.is_open() || protectedFile.bad() || protectedBytes != before)
            return fail("bundle resave must not change original model");
        protectedFile.close();
        Model* replacement = Model::CreateEmpty();
        if (!replacement)
            return fail("create replacement model");
        ModelScope replacementScope{ replacement };
        const auto overwrite = fs::path(modelName).extension() == L".json"
            ? manager.SaveToJsonFile(replacement, originalModel.wstring())
            : manager.SaveToBeveFile(replacement, originalModel.wstring());
        const auto overwriteOtherFormat = fs::path(modelName).extension() == L".json"
            ? manager.SaveToBeveFile(replacement, originalModel.wstring())
            : manager.SaveToJsonFile(replacement, originalModel.wstring());
        std::ifstream overwrittenFile(originalModel, std::ios::binary);
        const std::string overwrittenBytes((std::istreambuf_iterator<char>(overwrittenFile)), std::istreambuf_iterator<char>());
        if (overwrite != EResult::NotImplemented || overwriteOtherFormat != EResult::NotImplemented ||
            !overwrittenFile.is_open() ||
            overwrittenFile.bad() || overwrittenBytes != before)
            return fail("another resource must not overwrite a bundle document");
        overwrittenFile.close();

        {
            std::ofstream corrupt(saveAsModel, std::ios::binary);
            corrupt << "not an archive";
            if (!corrupt)
                return fail("create unreadable target fixture");
        }
        const auto unreadable = fs::path(modelName).extension() == L".json"
            ? manager.SaveToJsonFile(replacement, saveAsModel.wstring())
            : manager.SaveToBeveFile(replacement, saveAsModel.wstring());
        std::ifstream corruptFile(saveAsModel, std::ios::binary);
        const std::string corruptBytes((std::istreambuf_iterator<char>(corruptFile)), std::istreambuf_iterator<char>());
        if (unreadable != EResult::Fail || !corruptFile.is_open() ||
            corruptFile.bad() || corruptBytes != "not an archive")
            return fail("unreadable target must be preserved");
        corruptFile.close();
        if (!fs::remove(saveAsModel, error) || error)
            return fail("remove unreadable target fixture");
    }
    if (!fs::copy_file(originalModel, copiedModel, error) || error)
        return fail("copy saved model");
    originalHandle.Reset();
    copiedHandle.Reset();
    ResourceManager::Destroy();
    if (!ResourceManager::Create())
        return fail("recreate resource manager");
    auto& coldManager = ResourceManager::Get();
    if (coldManager.FindHandleByFilePath(originalMesh).IsValid() ||
        coldManager.FindHandleByFilePath(copiedMesh).IsValid())
        return fail("model fixture unexpectedly cached");
    const ResourceHandle<Model> originalModelHandle(coldManager.LoadFile(originalModel.wstring()));
    const ResourceHandle<Model> copiedModelHandle(coldManager.LoadFile(copiedModel.wstring()));
    if (!originalModelHandle.IsValid() || !copiedModelHandle.IsValid())
        return fail("cold load saved models");
    {
        Archive reader;
        auto context = MakeResourceReadContext(copiedModel);
        reader.SetReadContext(&context);
        Model* directModel = Model::CreateEmpty();
        if (!directModel)
            return fail("create direct-read model");
        struct DirectModelScope
        {
            Model* Value;
            ~DirectModelScope() { Value->Free(); delete static_cast<Resource*>(Value); }
        } directModelScope{ directModel };
        if (!reader.LoadFromFile(copiedModel) || !directModel->ReadArchive(reader) ||
            !directModel->HasBundleReferences() || context.BundleReferenceEncountered)
            return fail("direct archive read must track bundle references and restore context");
    }
    Archive directWriter;
    const auto directWrite = copiedModelHandle->WriteArchive(directWriter);
    if (directWrite || directWrite.Code != archive::ArchiveErrorCode::UnsupportedType)
        return fail("cold-loaded bundle model must reject direct archive write");
    const auto saveAs = fs::path(modelName).extension() == L".json"
        ? coldManager.SaveToJsonFile(copiedModelHandle.Get(), saveAsModel.wstring())
        : coldManager.SaveToBeveFile(copiedModelHandle.Get(), saveAsModel.wstring());
    if (saveAs != EResult::NotImplemented || fs::exists(saveAsModel))
        return fail("cold-loaded bundle model must reject save as");
    const auto originalMeshes = originalModelHandle->GetMeshes();
    const auto copiedMeshes = copiedModelHandle->GetMeshes();
    if (originalMeshes.size() != 1 || copiedMeshes.size() != 1 ||
        !originalMeshes[0].IsValid() || !copiedMeshes[0].IsValid() ||
        originalMeshes[0].GetRawHandle() == copiedMeshes[0].GetRawHandle() ||
        !originalMeshes[0].GetBundleProvenance() || !copiedMeshes[0].GetBundleProvenance() ||
        !PlatformPath::IsSamePath(originalMeshes[0].GetBundleProvenance()->DocumentPath, originalModel) ||
        !PlatformPath::IsSamePath(copiedMeshes[0].GetBundleProvenance()->DocumentPath, copiedModel) ||
        !PlatformPath::IsSamePath(PlatformPath::ResolveUri(originalMeshes[0]->GetPath()), originalMesh) ||
        !PlatformPath::IsSamePath(PlatformPath::ResolveUri(copiedMeshes[0]->GetPath()), copiedMesh))
        return fail("saved models must load their own meshes");
    std::vector<ModelRenderPart> copiedParts;
    if (copiedModelHandle->BuildRenderParts(copiedParts) != EResult::Success || copiedParts.size() != 1 ||
        copiedParts[0].MeshHandle.GetRawHandle() != copiedMeshes[0].GetRawHandle())
        return fail("copied model render parts must use the copied mesh");
    return true;
}
#endif

class ArchiveContextProbe final : public Resource
{
public:
    DECLARE_TYPE_ID()

    ArchiveContextProbe() : Resource(EResourceType::Unknown) {}
    static ArchiveContextProbe* CreateEmpty() { return new ArchiveContextProbe(); }
    // 원본 생성이 성공해야 아카이브 실패가 이 경로로 잘못 넘어가는 경우를 잡을 수 있다.
    static ArchiveContextProbe* Create(void*) { return new ArchiveContextProbe(); }
    void Free() override
    {
        if (RejectedValue && IsManagerOwned())
            ++GuardedRejectCount;
    }

    archive::ArchiveResult WriteArchive(archive::IArchive& ar) const override
    {
        const auto* context = ar.GetWriteContext<ResourceArchiveContext>();
        if (!context)
            return { archive::ArchiveErrorCode::InvalidOperation, "ResourceArchiveContext" };
        WrittenPath = context->DocumentPath;
        return ar.Write("Value", Value);
    }

    archive::ArchiveResult ReadArchive(const archive::IArchive& ar) override
    {
        const auto* context = ar.GetReadContext<ResourceArchiveContext>();
        if (!context)
            return { archive::ArchiveErrorCode::InvalidOperation, "ResourceArchiveContext" };
        ReadPath = context->DocumentPath;
        int value = 0;
        const auto result = ar.Read("Value", value);
        if (!result)
            return result;
        RejectedValue = value != 7;
        return RejectedValue ? archive::ArchiveResult{ archive::ArchiveErrorCode::InvalidValue, "Value" }
            : archive::ArchiveResult{};
    }

    inline static int GuardedRejectCount = 0;
    int Value = 7;
    bool RejectedValue = false;
    mutable std::filesystem::path WrittenPath;
    std::filesystem::path ReadPath;
};

// 폴더째 옮긴 모델의 경로 전용 메시 참조를 모델 폴더 기준으로 다시 찾는다.
static bool CheckMovedWithDocument()
{
    std::error_code error;
    AssetId id;
    if (!AssetId::Generate(id, error))
        return false;
    const auto root = std::filesystem::temp_directory_path(error) / ("BamMovedDocument-" + id.ToString());
    const auto modelDir = root / "New" / "grass";
    const auto mesh = modelDir / "Meshes" / "a.bammesh";
    struct DirectoryScope
    {
        std::filesystem::path Path;
        ~DirectoryScope() { std::error_code ignored; std::filesystem::remove_all(Path, ignored); }
    } scope{ root };
    if (error || !std::filesystem::create_directories(mesh.parent_path(), error) || error)
        return false;
    std::ofstream(mesh).put('x');

    using archive_resource::detail::FindMovedWithDocument;
    const auto document = modelDir / "grass.bammodel";
    const auto found = FindMovedWithDocument(document, L"Z:/Old/grass.gltf/grass/Meshes/a.bammesh");
    return found && PlatformPath::IsSamePath(*found, mesh) &&
        !FindMovedWithDocument(document, L"Z:/Old/grass/Meshes/missing.bammesh") &&
        !FindMovedWithDocument(document, L"Z:/Old/other/Meshes/a.bammesh") &&
        !FindMovedWithDocument({}, L"Z:/Old/grass/Meshes/a.bammesh");
}

static bool CheckResourceArchiveContext()
{
    if (!ResourceManager::Create())
        return false;
    struct ResourceScope
    {
        ~ResourceScope() { ResourceManager::Destroy(); }
    } scope;

    std::error_code error;
    AssetId id;
    if (!AssetId::Generate(id, error))
        return false;
    const auto directory = std::filesystem::temp_directory_path(error) / ("BamArchiveContext-" + id.ToString());
    if (error || !std::filesystem::create_directory(directory, error) || error)
        return false;
    const auto jsonPath = directory / "context.json";
    const auto bevePath = directory / "context.bamprobe";
    struct FilesScope
    {
        std::filesystem::path Json;
        std::filesystem::path Beve;
        std::filesystem::path Directory;
        ~FilesScope()
        {
            std::error_code ignored;
            std::filesystem::remove(Json, ignored);
            std::filesystem::remove(Beve, ignored);
            std::filesystem::remove(Directory, ignored);
        }
    } files{ jsonPath, bevePath, directory };

    auto& manager = ResourceManager::Get();
    ArchiveContextProbe source;
    // 파일은 정상적으로 읽히지만 생성된 객체가 필드 값을 거부하는 경로다.
    source.Value = 8;
    if (manager.SaveToJsonFile(&source, jsonPath.wstring()) != EResult::Success ||
        manager.SaveToBeveFile(&source, bevePath.wstring()) != EResult::Success)
        return false;
    for (const auto& path : { jsonPath, bevePath })
    {
        ResourceCreateDesc invalid;
        invalid.Key = (directory / "cache" / path.filename()).wstring();
        invalid.Path = path.wstring();
        const int before = ArchiveContextProbe::GuardedRejectCount;
        if (manager.LoadResource<ArchiveContextProbe>(&invalid).IsValid() ||
            manager.FindHandleByKey(invalid.Key).IsValid() || ArchiveContextProbe::GuardedRejectCount != before + 1)
            return false;
    }

    source.Value = 7;
    if (manager.SaveToJsonFile(&source, jsonPath.wstring()) != EResult::Success ||
        !PlatformPath::IsSamePath(source.WrittenPath, jsonPath) ||
        manager.SaveToBeveFile(&source, bevePath.wstring()) != EResult::Success ||
        !PlatformPath::IsSamePath(source.WrittenPath, bevePath))
        return false;

    ResourceCreateDesc sourceDesc;
    sourceDesc.Key = L"ArchiveContextProbe.Source";
    sourceDesc.Path = (directory / "probe.raw").wstring();
    const auto original = manager.LoadResource<ArchiveContextProbe>(&sourceDesc);
    if (!original.IsValid() || !original->ReadPath.empty())
        return false;

    for (const auto& path : { jsonPath, bevePath })
    {
        ResourceCreateDesc desc;
        desc.Key = (directory / "cache" / path.filename()).wstring();
        const auto missingPath = directory / (L"missing" + path.extension().wstring());
        desc.Path = missingPath.wstring();
        if (manager.LoadResource<ArchiveContextProbe>(&desc).IsValid() || manager.FindHandleByKey(desc.Key).IsValid())
            return false;

        desc.Path = path.wstring();
        const auto loaded = manager.LoadResource<ArchiveContextProbe>(&desc);
        if (!loaded.IsValid() || !PlatformPath::IsSamePath(loaded->ReadPath, path) ||
            loaded->GetKey() != NormalizePath(desc.Key) || loaded->GetPath() != desc.Path)
            return false;
        desc.Path = missingPath.wstring();
        if (manager.LoadResource<ArchiveContextProbe>(&desc).GetRawHandle() != loaded.GetRawHandle())
            return false;
        loaded->ReadPath.clear();
        if (loaded->Reload(path) != EResult::Success || !PlatformPath::IsSamePath(loaded->ReadPath, path))
            return false;
    }
    return true;
}

static bool CheckManagerRecreation()
{
    if (!ResourceManager::Create())
        return false;

    struct ResourceScope
    {
        ~ResourceScope()
        {
            ResourceManager::Destroy();
        }
    } scope;

    // 첫 번째 Manager에서 리소스 생성
    auto oldMesh = ResourceManager::Get().AddResource<Mesh>(
        L"Test.OldMesh", Mesh::CreateEmpty());

    if (!oldMesh.IsValid())
        return false;

    const Handle oldRaw = oldMesh.GetRawHandle();

    // 기존 Handle을 유지한 채 Manager 삭제
    ResourceManager::Destroy();

    // R02 검증
    if (oldMesh.IsValid() || oldMesh.Get() != nullptr)
        return false;

    // 두 번째 Manager 생성
    if (!ResourceManager::Create())
        return false;

    auto newMesh = ResourceManager::Get().AddResource<Mesh>(
        L"Test.NewMesh", Mesh::CreateEmpty());

    if (!newMesh.IsValid())
        return false;

    const Handle newRaw = newMesh.GetRawHandle();

    // 동일한 슬롯이 재사용되는 상황 확인
    if (oldRaw.GetIndex() != newRaw.GetIndex())
        return false;

    // Generation은 반드시 달라야 한다.
    if (oldRaw.GetGeneration() == newRaw.GetGeneration())
        return false;

    // 기존 핸들이 다시 유효해져서는 안 된다.
    if (oldMesh.IsValid() || oldMesh.Get() != nullptr)
        return false;

    // 이전 세대로 새 리소스의 키와 수거 정책을 변경할 수 없다.
    if (ResourceManager::Get().RenameResourceKey(oldRaw, L"Test.Stale") ||
        ResourceManager::Get().SetCacheEvictable(oldRaw, true))
    {
        return false;
    }

    // 이전 Raw Handle을 다시 변환하는 경우도 거부
    ResourceHandle<Mesh> stale(oldRaw);

    if (stale.IsValid())
        return false;

    // 이전 Handle의 해제가 신규 리소스에 영향을 주면 안 된다.
    oldMesh.Reset();

    if (!newMesh.IsValid())
        return false;

    return true;
}

struct ShutdownCheckResult
{
    int FreeCount = 0;
    int DestructorCount = 0;

    bool DependencyInvalidated = false;
    bool LookupInvalidated = false;
    bool TypeIndexCleared = false;
    bool RegistrationRejected = false;
};

class ShutdownProbeResource final : public Resource
{
public:
    DECLARE_TYPE_ID()

    ShutdownProbeResource(
        const ResourceHandle<Mesh>& dependency,
        ShutdownCheckResult& result)
        : Resource(EResourceType::Unknown),
        m_Dependency(dependency),
        m_Result(result)
    {
    }

    ~ShutdownProbeResource() override
    {
        ++m_Result.DestructorCount;
    }

    void Free() override
    {
        ++m_Result.FreeCount;

        auto& manager = ResourceManager::Get();

        m_Result.DependencyInvalidated =
            !m_Dependency.IsValid() &&
            m_Dependency.Get() == nullptr;

        m_Result.LookupInvalidated =
            !manager.GetResourceHandle<Mesh>(
                L"ShutdownTest.Mesh").IsValid();

        m_Result.TypeIndexCleared =
            manager.GetResourceHandles<Mesh>().empty();

        // 내부 ResourceHandle 해제 시 Manager에 재진입
        m_Dependency.Reset();

        // 종료 중 신규 등록은 거부되어야 한다.
        auto rejected = manager.AddResource<Mesh>(
            L"ShutdownTest.Rejected",
            Mesh::CreateEmpty());

        m_Result.RegistrationRejected = !rejected.IsValid();
    }

private:
    ResourceHandle<Mesh> m_Dependency;
    ShutdownCheckResult& m_Result;
};

static bool CheckManagerShutdown()
{
    if (!ResourceManager::Create())
        return false;

    ShutdownCheckResult result;

    auto& manager = ResourceManager::Get();

    auto mesh = manager.AddResource<Mesh>(
        L"ShutdownTest.Mesh",
        Mesh::CreateEmpty());

    auto probe = manager.AddResource<ShutdownProbeResource>(
        L"ShutdownTest.Probe",
        new ShutdownProbeResource(mesh, result));

    if (!mesh.IsValid() || !probe.IsValid())
    {
        ResourceManager::Destroy();
        return false;
    }

    // 직접 Free를 호출하여 종료 중 상태와
    // 중복 Free 호출까지 검증한다.
    manager.Free();

    const bool handlesInvalid =
        !mesh.IsValid() &&
        !probe.IsValid() &&
        mesh.Get() == nullptr &&
        probe.Get() == nullptr;

    // 중복 종료 처리
    manager.Free();

    const bool passed =
        handlesInvalid &&
        result.FreeCount == 1 &&
        result.DestructorCount == 1 &&
        result.DependencyInvalidated &&
        result.LookupInvalidated &&
        result.TypeIndexCleared &&
        result.RegistrationRejected;

    ResourceManager::Destroy();

    return passed;
}

static bool CheckManagerClearResources()
{
    if (!ResourceManager::Create())
        return false;

    struct ResourceScope
    {
        ~ResourceScope()
        {
            ResourceManager::Destroy();
        }
    } scope;

    auto& manager = ResourceManager::Get();

    auto oldMesh = manager.AddResource<Mesh>(
        L"ClearTest.Mesh", Mesh::CreateEmpty());

    if (!oldMesh.IsValid())
        return false;

    const Handle oldRaw = oldMesh.GetRawHandle();

    manager.ClearResources();

    if (oldMesh.IsValid() || oldMesh.Get() != nullptr)
        return false;

    if (manager.FindHandleByKey(L"ClearTest.Mesh").IsValid())
        return false;

    if (!manager.GetResourceHandles<Mesh>().empty())
        return false;

    // 동일한 키로 신규 리소스 등록
    auto newMesh = manager.AddResource<Mesh>(
        L"ClearTest.Mesh", Mesh::CreateEmpty());

    if (!newMesh.IsValid())
        return false;

    if (newMesh.GetRawHandle() == oldRaw)
        return false;

    if (oldMesh.IsValid())
        return false;

    oldMesh.Reset();

    if (!newMesh.IsValid())
        return false;

    // 반복 초기화 안전성
    manager.ClearResources();
    manager.ClearResources();

    return !newMesh.IsValid();
}

static bool CheckReferenceCounting()
{
    if (!ResourceManager::Create())
        return false;

    struct ResourceScope
    {
        ~ResourceScope()
        {
            ResourceManager::Destroy();
        }
    } scope;

    auto& manager = ResourceManager::Get();
    const auto baseline = manager.GetMetrics();

    // 1. 기본 참조를 가진 리소스 등록
    auto mesh = manager.AddResource<Mesh>(
        L"RefCountTest.Mesh", Mesh::CreateEmpty());

    if (!mesh.IsValid())
        return false;

    const Handle raw = mesh.GetRawHandle();

    // 2. 핸들 복사
    auto copied = mesh;

    if (!copied.IsValid())
        return false;

    if (manager.GetMetrics().ReferencedResources != baseline.ReferencedResources + 1)
        return false;

    copied.Reset();
    mesh.Reset();

    const auto idle = manager.GetMetrics();
    if (idle.ReferencedResources != baseline.ReferencedResources ||
        idle.ManagerOnlyResources != baseline.ManagerOnlyResources + 1)
    {
        return false;
    }

    // 모든 외부 핸들이 제거되어도
    // 매니저 기본 참조가 남아 있어야 한다.
    if (!manager.IsValid(raw))
        return false;

    // 3. 외부 참조가 없는 상태에서 잘못된 Release
    ResourceHandleAccess::Release(raw);
    ResourceHandleAccess::Release(raw);

    // 기본 참조가 잘못 제거되어서는 안 된다.
    if (!manager.IsValid(raw))
        return false;

    // 4. 리소스 재획득
    ResourceHandle<Mesh> acquired(raw);

    if (!acquired.IsValid())
        return false;

    // 5. 매니저 기본 참조 제거
    if (!manager.ReleaseManagerReference(raw))
        return false;

    const auto external = manager.GetMetrics();
    if (external.ReferencedResources != baseline.ReferencedResources + 1 ||
        external.ManagerOnlyResources != baseline.ManagerOnlyResources ||
        manager.SetCacheEvictable(raw, true))
    {
        return false;
    }

    // 외부 핸들이 남아 있으므로 유효해야 한다.
    if (!acquired.IsValid())
        return false;

    // 6. 매니저 기본 참조 중복 제거 방지
    if (manager.ReleaseManagerReference(raw))
        return false;

    if (!acquired.IsValid())
        return false;

    // 7. 기본 참조 없이 핸들 복사 및 이동
    auto another = acquired;
    auto moved = std::move(another);

    if (!moved.IsValid() || another.IsValid())
        return false;

    acquired.Reset();

    if (!moved.IsValid())
        return false;

    // 8. 마지막 외부 핸들 제거
    moved.Reset();

    if (manager.IsValid(raw))
        return false;

    if (manager.FindHandleByKey(L"RefCountTest.Mesh").IsValid())
        return false;

    // 9. 이미 삭제된 핸들에 대한 반복 해제
    ResourceHandleAccess::Release(raw);

    if (manager.ReleaseManagerReference(raw))
        return false;

    // 10. 이전 슬롯 재사용 확인
    auto replacement = manager.AddResource<Mesh>(
        L"RefCountTest.Replacement", Mesh::CreateEmpty());

    if (!replacement.IsValid())
        return false;

    // 이전 핸들 해제가 신규 객체에 영향을 주면 안 된다.
    ResourceHandleAccess::Release(raw);

    if (!replacement.IsValid())
        return false;

    const Handle replacementRaw = replacement.GetRawHandle();

    // 11. 외부 참조가 없는 캐시 리소스 즉시 제거
    replacement.Reset();

    if (!manager.IsValid(replacementRaw))
        return false;

    if (!manager.ReleaseManagerReference(replacementRaw))
        return false;

    return !manager.IsValid(replacementRaw);
}

static bool CheckInvalidHandleCopy()
{
    if (!ResourceManager::Create())
        return false;

    struct ResourceScope
    {
        ~ResourceScope()
        {
            ResourceManager::Destroy();
        }
    } scope;

    auto& manager = ResourceManager::Get();

    auto mesh = manager.AddResource<Mesh>(
        L"RefCountTest.InvalidCopy", Mesh::CreateEmpty());

    if (!mesh.IsValid())
        return false;

    if (manager.DestroyResource(mesh.GetRawHandle()) != EResult::Success)
        return false;

    // 원본은 삭제된 Raw Handle을 보유하고 있다.
    if (mesh.IsValid())
        return false;

    // 복사 시 AddRef 실패를 감지해야 한다.
    auto copied = mesh;

    if (copied.IsValid() || copied.GetRawHandle().IsValid())
        return false;

    ResourceHandle<Mesh> assigned;
    assigned = mesh;

    if (assigned.IsValid() || assigned.GetRawHandle().IsValid())
        return false;

    return true;
}

static bool CheckDuplicateRegistration()
{
    if (!ResourceManager::Create())
        return false;

    struct ResourceScope
    {
        ~ResourceScope() { ResourceManager::Destroy(); }
    } scope;

    auto& manager = ResourceManager::Get();

    auto original = manager.AddResource<Mesh>(
        L"Registration.Mesh", Mesh::CreateEmpty());

    if (!original.IsValid())
        return false;

    auto* pointer = original.Get();
    const Handle raw = original.GetRawHandle();

    // 동일 포인터, 동일 키
    auto same = manager.AddResource<Mesh>(
        L"Registration.Mesh", pointer);

    if (same.GetRawHandle() != raw || same.Get() != pointer)
        return false;

    // 동일 포인터, 다른 키
    auto alias = manager.AddResource<Mesh>(
        L"Registration.Alias", pointer);

    if (alias.IsValid() || !original.IsValid())
        return false;

    if (pointer->GetKey() != L"Registration.Mesh")
        return false;

    if (manager.FindHandleByKey(L"Registration.Alias").IsValid())
        return false;

    // 다른 포인터, 동일 타입, 동일 키
    auto duplicate = manager.AddResource<Mesh>(
        L"Registration.Mesh", Mesh::CreateEmpty());

    if (duplicate.GetRawHandle() != raw)
        return false;

    // 다른 타입, 동일 키
    auto conflict = manager.AddResource<Texture>(
        L"Registration.Mesh", Texture::CreateEmpty());

    if (conflict.IsValid() || !original.IsValid())
        return false;

    // PreparedResource에서도 동일 포인터가 유지되어야 한다.
    if (manager.RegisterPreparedResource(pointer) != raw)
        return false;

    // 포인터 인덱스 검증
    if (manager.FindHandleByResource(pointer) != raw)
        return false;

    if (manager.GetResourceHandles<Mesh>().size() != 1)
        return false;

    // 포인터 기반 삭제 이후 모든 인덱스 제거
    if (manager.DestroyResource(pointer) != EResult::Success)
        return false;

    return !original.IsValid() &&
        !manager.FindHandleByKey(L"Registration.Mesh").IsValid() &&
        manager.GetResourceHandles<Mesh>().empty();
}

static bool CheckResourceKeyRename()
{
    if (!ResourceManager::Create())
        return false;

    struct ResourceScope
    {
        ~ResourceScope() { ResourceManager::Destroy(); }
    } scope;

    auto& manager = ResourceManager::Get();

    auto mesh = manager.AddResource<Mesh>(
        L"Rename.Old", Mesh::CreateEmpty());

    auto other = manager.AddResource<Mesh>(
        L"Rename.Occupied", Mesh::CreateEmpty());

    if (!mesh.IsValid() || !other.IsValid())
        return false;

    const Handle raw = mesh.GetRawHandle();
    const auto* pointer = mesh.Get();
    const auto path = mesh->GetPath();

    // 직접 Key 변경은 거부
    if (mesh->SetKey(L"Rename.Direct"))
        return false;

    if (mesh->GetKey() != L"Rename.Old")
        return false;

    // 기존 키와의 충돌 방지
    if (manager.RenameResourceKey(raw, L"Rename.Occupied"))
        return false;

    if (manager.RenameResourceKey(raw, L""))
        return false;

    // 정상 Key 변경
    if (!manager.RenameResourceKey(raw, L"Rename.New"))
        return false;

    if (mesh.GetRawHandle() != raw ||
        mesh.Get() != pointer ||
        mesh->GetPath() != path)
    {
        return false;
    }

    if (mesh->GetKey() != L"Rename.New")
        return false;

    if (manager.FindHandleByKey(L"Rename.Old").IsValid())
        return false;

    if (manager.FindHandleByKey(L"Rename.New") != raw)
        return false;

    // 이전 키 재사용
    auto replacement = manager.AddResource<Mesh>(
        L"Rename.Old", Mesh::CreateEmpty());

    if (!replacement.IsValid() ||
        replacement.GetRawHandle() == raw)
    {
        return false;
    }

    // 이름이 변경된 리소스 삭제 후 인덱스 확인
    if (manager.DestroyResource(raw) != EResult::Success)
        return false;

    return !manager.FindHandleByKey(L"Rename.New").IsValid() &&
        replacement.IsValid();
}

static bool CheckShaderKeyFlags()
{
    if (!ResourceManager::Create())
        return false;

    struct ResourceScope
    {
        ~ResourceScope() { ResourceManager::Destroy(); }
    } scope;

    auto& manager = ResourceManager::Get();

    auto shader = manager.AddResource<Shader>(
        L"Test.GBufferPS", Shader::CreateEmpty());

    if (!shader.IsValid() || !shader->IsGBufferPS())
        return false;

    if (!manager.RenameResourceKey(
        shader.GetRawHandle(), L"Test.DefaultPS"))
    {
        return false;
    }

    if (shader->IsGBufferPS() || !shader->IsDefaultPS())
        return false;

    // 부모 타입으로 접근하더라도 직접 변경은 거부
    ResourceHandle<Resource> base = shader;

    if (base->SetKey(L"Test.Skinning"))
        return false;

    if (shader->IsSkinningShader())
        return false;

    if (!manager.RenameResourceKey(
        shader.GetRawHandle(), L"Test.Skinning"))
    {
        return false;
    }

    return shader->IsSkinningShader() &&
        shader->IsGBufferVS() &&
        !shader->IsDefaultPS();
}

static bool CheckResourceOwnership()
{
    if (!ResourceManager::Create())
        return false;

    struct ResourceScope
    {
        ~ResourceScope() { ResourceManager::Destroy(); }
    } scope;

    auto& manager = ResourceManager::Get();

    // 미등록 객체
    auto* temporary = Mesh::CreateEmpty();

    if (!temporary)
        return false;

    // 등록된 객체 전용 삭제 API로 제거하면 안 된다.
    if (manager.DestroyResource(temporary) == EResult::Success)
        return false;

    if (temporary->IsManagerOwned())
        return false;

    if (manager.DestroyUnregisteredResource(temporary) != EResult::Success)
        return false;

    // 등록된 객체
    auto registered = manager.AddResource<Mesh>(
        L"Ownership.Registered", Mesh::CreateEmpty());

    if (!registered.IsValid() || !registered->IsManagerOwned())
        return false;

    // 미등록 객체 삭제 API로 등록된 객체를 제거하면 안 된다.
    if (manager.DestroyUnregisteredResource(registered.Get()) == EResult::Success)
        return false;

    if (!registered.IsValid())
        return false;

    if (manager.DestroyResource(registered.GetRawHandle()) != EResult::Success)
        return false;

    return !registered.IsValid();
}

static bool CheckWorkerThreadRelease()
{
    if (!ResourceManager::Create())
        return false;

    struct ResourceScope
    {
        ~ResourceScope() { ResourceManager::Destroy(); }
    } scope;

    auto& manager = ResourceManager::Get();

    auto mesh = manager.AddResource<Mesh>(
        L"ThreadTest.Mesh", Mesh::CreateEmpty());

    if (!mesh.IsValid())
        return false;

    const Handle raw = mesh.GetRawHandle();

    if (!manager.ReleaseManagerReference(raw))
        return false;

    bool accessBlocked = false;
    bool referenceValid = false;
    bool destroyBlocked = false;

    std::thread worker(
        [owned = std::move(mesh), &manager, raw,
        &accessBlocked, &referenceValid, &destroyBlocked]() mutable
        {
            referenceValid = owned.IsValid();
            accessBlocked = owned.Get() == nullptr;

            destroyBlocked =
                manager.DestroyResource(raw) != EResult::Success;

            auto copied = owned;

            owned.Reset();
            copied.Reset();
        });

    worker.join();

    if (!referenceValid || !accessBlocked || !destroyBlocked)
        return false;

    // 마지막 참조 해제 직후 Handle은 무효여야 한다.
    if (manager.IsValid(raw))
        return false;

    if (manager.FindHandleByKey(L"ThreadTest.Mesh").IsValid())
        return false;

    // 실제 삭제는 Owner Thread에서 수행한다.
    if (manager.FlushDeferredDeletes() != 1)
        return false;

    // 중복 삭제 방지
    return manager.FlushDeferredDeletes() == 0;
}

static bool CheckDeferredDeletionSlotReuse()
{
    if (!ResourceManager::Create())
        return false;

    struct ResourceScope
    {
        ~ResourceScope() { ResourceManager::Destroy(); }
    } scope;

    auto& manager = ResourceManager::Get();

    auto oldMesh = manager.AddResource<Mesh>(
        L"Deferred.Mesh", Mesh::CreateEmpty());

    if (!oldMesh.IsValid())
        return false;

    const Handle oldRaw = oldMesh.GetRawHandle();

    if (!manager.ReleaseManagerReference(oldRaw))
        return false;

    std::thread worker([owned = std::move(oldMesh)]() mutable
        {
            owned.Reset();
        });

    worker.join();

    auto replacement = manager.AddResource<Mesh>(
        L"Deferred.Mesh", Mesh::CreateEmpty());

    if (!replacement.IsValid())
        return false;

    if (replacement.GetRawHandle() == oldRaw)
        return false;

    if (manager.FlushDeferredDeletes() != 1)
        return false;

    return replacement.IsValid() && !manager.IsValid(oldRaw);
}

class ResourceCleanupProbe final : public Resource
{
public:
    DECLARE_TYPE_ID()

    ResourceCleanupProbe() : Resource(EResourceType::Unknown) {}
    EResult UploadToGPU() override { return EResult::Fail; }
    void Free() override { if (OnFree) OnFree(*this); }

    std::function<void(ResourceCleanupProbe&)> OnFree;
};

static bool CheckResourceCleanupReentry()
{
    if (!ResourceManager::Create())
        return false;

    int freeCount = 0;
    bool guarded = false;
    ResourceHandle<ResourceCleanupProbe> retained;
    struct ResourceScope
    {
        ~ResourceScope() { ResourceManager::Destroy(); }
    } scope;

    auto& manager = ResourceManager::Get();
    auto* failed = new ResourceCleanupProbe();
    failed->SetKey(L"Cleanup.UploadFailure");
    failed->OnFree = [&](ResourceCleanupProbe& resource)
    {
        ++freeCount;
        // 보호가 없으면 삭제 중인 포인터를 실제로 등록하지 않는다.
        guarded = resource.IsManagerOwned() &&
            !manager.AddResource<ResourceCleanupProbe>(resource.GetKey(), &resource).IsValid();
    };
    if (manager.RegisterPreparedResource(failed).IsValid() || freeCount != 1 || !guarded ||
        manager.FindHandleByKey(L"Cleanup.UploadFailure").IsValid())
        return false;

    auto first = manager.AddResource<ResourceCleanupProbe>(L"Cleanup.First", new ResourceCleanupProbe());
    auto second = manager.AddResource<ResourceCleanupProbe>(L"Cleanup.Second", new ResourceCleanupProbe());
    if (!first || !second)
        return false;

    const Handle a = first.GetRawHandle();
    const Handle b = second.GetRawHandle();
    if (!manager.SetCacheEvictable(a, true) || !manager.SetCacheEvictable(b, true))
        return false;

    // 수거 순서와 무관하게 먼저 해제되는 객체가 다른 후보의 참조를 획득한다.
    first->OnFree = [b, &retained](ResourceCleanupProbe&) { retained = ResourceHandle<ResourceCleanupProbe>(b); };
    second->OnFree = [a, &retained](ResourceCleanupProbe&) { retained = ResourceHandle<ResourceCleanupProbe>(a); };
    first.Reset();
    second.Reset();
    const auto noDelay = std::chrono::milliseconds::zero();
    if (manager.CollectUnusedResources(2, noDelay) != 1 || !retained)
        return false;

    retained->OnFree = {};
    retained.Reset();
    return manager.CollectUnusedResources(2, noDelay) == 1 && !manager.IsValid(a) && !manager.IsValid(b);
}

static bool CheckResourceCacheCollection()
{
    if (!ResourceManager::Create())
        return false;

    struct ResourceScope
    {
        ~ResourceScope() { ResourceManager::Destroy(); }
    } scope;

    auto& manager = ResourceManager::Get();
    const auto baseline = manager.GetMetrics().CacheEvictableResources;

    auto pinned = manager.AddResource<Mesh>(
        L"Cache.Pinned", Mesh::CreateEmpty());

    auto unused = manager.AddResource<Mesh>(
        L"Cache.Unused", Mesh::CreateEmpty());

    auto referenced = manager.AddResource<Mesh>(
        L"Cache.Referenced", Mesh::CreateEmpty());

    if (!pinned.IsValid() || !unused.IsValid() || !referenced.IsValid())
        return false;

    const Handle pinnedRaw = pinned.GetRawHandle();
    const Handle unusedRaw = unused.GetRawHandle();
    const Handle referencedRaw = referenced.GetRawHandle();

    if (!manager.SetCacheEvictable(unusedRaw, true) ||
        !manager.SetCacheEvictable(referencedRaw, true))
    {
        return false;
    }

    pinned.Reset();
    unused.Reset();

    if (manager.GetMetrics().CacheEvictableResources != baseline + 1)
        return false;


    // 유휴 시간이 부족하면 제거하지 않는다.
    if (manager.CollectUnusedResources(
        64, std::chrono::hours(1)) != 0)
    {
        return false;
    }

    // 테스트에서는 실제 대기 없이 유휴 시간 제한을 제거한다.
    if (manager.CollectUnusedResources(
        64, std::chrono::milliseconds(0)) != 1)
    {
        return false;
    }

    if (manager.IsValid(unusedRaw))
        return false;

    if (!manager.IsValid(pinnedRaw) || !referenced.IsValid())
        return false;

    referenced->SetStreamSlot(1);
    referenced.Reset();

    if (manager.GetMetrics().CacheEvictableResources != baseline + 1)
        return false;


    if (manager.CollectUnusedResources(64, std::chrono::milliseconds(0)) != 0)
        return false;
    auto streaming = manager.GetResourceHandle<Mesh>(L"Cache.Referenced");
    if (!streaming || streaming.GetRawHandle() != referencedRaw)
        return false;
    streaming->SetStreamSlot(0);
    streaming.Reset();

    if (manager.CollectUnusedResources(
        64, std::chrono::milliseconds(0)) != 1)
    {
        return false;
    }

    return manager.GetMetrics().CacheEvictableResources == baseline &&
        !manager.IsValid(referencedRaw) &&
        manager.IsValid(pinnedRaw);
}

static bool CheckResourceDependencies()
{
    if (!ResourceManager::Create())
        return false;

    struct ResourceScope
    {
        ~ResourceScope() { ResourceManager::Destroy(); }
    } scope;

    auto& manager = ResourceManager::Get();

    auto texture = manager.AddResource<Texture>(
        L"Dependency.Texture", Texture::CreateEmpty());

    auto material = manager.AddResource<Material>(
        L"Dependency.Material", Material::CreateEmpty());

    if (!texture.IsValid() || !material.IsValid())
        return false;

    const Handle textureRaw = texture.GetRawHandle();
    const Handle materialRaw = material.GetRawHandle();

    material->SetTextureBinding("Albedo", 0, texture);

    const auto snapshot = manager.GetDependencySnapshot();

    const auto dependents = snapshot.FindDependents(textureRaw);

    if (std::find(dependents.begin(), dependents.end(), materialRaw) ==
        dependents.end())
    {
        return false;
    }

    if (snapshot.HasKnownCycle())
        return false;

    if (!manager.SetCacheEvictable(textureRaw, true) ||
        !manager.SetCacheEvictable(materialRaw, true))
    {
        return false;
    }

    texture.Reset();

    // Material 내부의 참조가 Texture 수명을 유지해야 한다.
    if (manager.CollectUnusedResources(
        64, std::chrono::milliseconds(0)) != 0)
    {
        return false;
    }

    if (!manager.IsValid(textureRaw))
        return false;

    material.Reset();

    // 첫 번째 정리에서 Material이 삭제된다.
    if (manager.CollectUnusedResources(
        64, std::chrono::milliseconds(0)) != 1)
    {
        return false;
    }

    if (manager.IsValid(materialRaw))
        return false;

    // 다음 정리에서 의존성이 해제된 Texture가 삭제된다.
    if (manager.CollectUnusedResources(
        64, std::chrono::milliseconds(0)) != 1)
    {
        return false;
    }

    return !manager.IsValid(textureRaw);
}

static bool CheckResourceDependencyCycles()
{
    const Handle a(0, 1);
    const Handle b(1, 1);
    const Handle c(2, 1);

    ResourceDependencySnapshot snapshot;

    snapshot.Nodes = {
        { a, L"A", true, { b } },
        { b, L"B", true, { c } },
        { c, L"C", true, {} }
    };

    if (snapshot.HasKnownCycle())
        return false;

    snapshot.Nodes[2].Dependencies.push_back(a);

    if (!snapshot.HasKnownCycle())
        return false;

    snapshot.Nodes[2].Dependencies.clear();

    if (snapshot.HasKnownCycle())
        return false;

    // 자기 자신을 참조하는 경우도 순환 참조다.
    snapshot.Nodes[2].Dependencies.push_back(c);

    return snapshot.HasKnownCycle();
}

static bool CheckFoliageModelParts()
{
    const auto fail = [](const char* stage, int line)
    {
        std::fprintf(stderr, "[FAIL] Foliage model parts: %s (ResourceHandleCheck.cpp:%d)\n", stage, line);
        return false;
    };

    if (!ResourceManager::Create())
        return fail("manager creation", __LINE__);
    struct ManagerScope
    {
        ~ManagerScope() { ResourceManager::Destroy(); }
    } scope;
    auto& manager = ResourceManager::Get();
    const auto makeMesh = [&](const wchar_t* key, vec3 min, vec3 max, bool skinned)
        {
            vec3 positions[] = { min, max };
            uint32 skin = 1u;
            MeshCreateDesc desc;
            desc.Key = key;
            desc.Path = key;
            desc.Streams[static_cast<uint32>(EMeshStream::Position)] = { positions, 2u, sizeof(vec3) };
            if (skinned)
                desc.Streams[static_cast<uint32>(EMeshStream::SkinData)] = { &skin, 1u, sizeof(skin) };
            return manager.AddResource<Mesh>(key, Mesh::Create(&desc));
        };
    const auto trunk = makeMesh(L"FoliageModel.Trunk", vec3(-1.f, 0.f, -1.f), vec3(1.f, 4.f, 1.f), false);
    const auto leaves = makeMesh(L"FoliageModel.Leaves", vec3(-1.f, 0.f, -1.f), vec3(1.f, 2.f, 1.f), false);
    const auto lod = makeMesh(L"FoliageModel.LOD", vec3(-2.f, -1.f, -3.f), vec3(2.f, 5.f, 3.f), false);
    const auto skinned = makeMesh(L"FoliageModel.Skin", vec3(-1.f), vec3(1.f), true);
    const auto material0 = manager.AddResource<Material>(L"FoliageModel.Material0", Material::CreateEmpty());
    const auto material1 = manager.AddResource<Material>(L"FoliageModel.Material1", Material::CreateEmpty());
    const auto materialOverride = manager.AddResource<Material>(L"FoliageModel.Override", Material::CreateEmpty());
    if (!trunk || !leaves || !lod || !skinned || !material0 || !material1 || !materialOverride)
        return fail("mesh and material fixtures", __LINE__);

    ModelCreateDesc desc;
    desc.Key = L"FoliageModel.Model";
    desc.Path = desc.Key;
    desc.Meshes = { trunk, leaves };
    desc.Materials = { material0, material1 };
    desc.MeshMaterialIndices = { 1u, 0u };
    desc.MeshLODs.resize(1);
    desc.MeshLODs[0].LOD1Mesh = lod;
    desc.PlacementEulerDegrees = vec3(0.f, 0.f, 90.f);
    ModelNode root;
    root.Name = L"Trunk";
    root.MeshIndices = { 0u };
    root.LocalTransform[3][0] = 3.f;
    ModelNode child;
    child.Name = L"Leaves";
    child.SourceNodeKey = L"Trunk/Leaves";
    child.ParentIndex = 0;
    child.MeshIndices = { 1u };
    child.MeshAttachmentKeys = { L"LeavesMesh" };
    child.LocalTransform[3][1] = 2.f;
    desc.Nodes = { root, child };
    const auto model = manager.AddResource<Model>(desc.Key, Model::Create(&desc));
    if (!model)
        return fail("model creation", __LINE__);

    std::vector<ModelRenderPart> parts;
    BoundingBox bounds;
    f32 radius = 0.f;
    bool hasWpo = false;
    if (TerrainUtility::PrepareFoliageModelParts(*model, {}, parts, bounds, radius, hasWpo) != EResult::Success ||
        parts.size() != 2u || hasWpo || parts[0].MaterialHandle.GetRawHandle() != material1.GetRawHandle() ||
        parts[1].MaterialHandle.GetRawHandle() != material0.GetRawHandle() || parts[0].LOD1Mesh.GetRawHandle() != lod.GetRawHandle())
        return fail("part materials and LOD1", __LINE__);
    TransformComponent placement;
    if (!placement.SetEulerRotation(desc.PlacementEulerDegrees) ||
        parts[0].ModelLocalTransform != placement.GetLocalMatrix() * root.LocalTransform ||
        parts[1].ModelLocalTransform != placement.GetLocalMatrix() * (root.LocalTransform * child.LocalTransform))
        return fail("placement transforms", __LINE__);
    const auto nearlyEqual = [](f32 a, f32 b) { return std::abs(a - b) < 0.0001f; };
    if (!nearlyEqual(bounds.min.x, -5.f) || !nearlyEqual(bounds.min.y, 1.f) || !nearlyEqual(bounds.min.z, -3.f) ||
        !nearlyEqual(bounds.max.x, 1.f) || !nearlyEqual(bounds.max.y, 5.f) || !nearlyEqual(bounds.max.z, 3.f) ||
        !nearlyEqual(radius, std::sqrt(59.f)))
        return fail("model bounds and radius", __LINE__);

    TerrainComponent hashTerrain;
    hashTerrain.FoliageLayers.resize(1);
    hashTerrain.FoliageLayers[0].ModelHandle = model;
    const auto modelHash = [&]() { return TerrainUtility::ComputeFoliageModelStateHash(hashTerrain, {}); };
    const uint64 originalHash = modelHash();
    material0->SetDomain(EMaterialDomain::Terrain);
    if (modelHash() == originalHash)
        return fail("material domain hash", __LINE__);
    material0->SetDomain(EMaterialDomain::Surface);
    material0->SetBlendMode(EBlendMode::Masked);
    if (modelHash() == originalHash)
        return fail("material blend hash", __LINE__);
    material0->SetBlendMode(EBlendMode::Opaque);
    material0->SetShaderGraphPath("test-graph");
    if (modelHash() == originalHash)
        return fail("material graph hash", __LINE__);
    material0->SetShaderGraphPath("");
    if (modelHash() != originalHash)
        return fail("restored material hash", __LINE__);
    if (model->SetMaterial(0u, material1) != EResult::Success || modelHash() == originalHash ||
        model->SetMaterial(0u, material0) != EResult::Success)
        return fail("model material replacement", __LINE__);
    const uint64 restoredHash = modelHash();
    const uint64 instanceHash = modelHash();
    hashTerrain.FoliageLayers[0].MaterialHandle.Reset();
    const uint64 placementHash = TerrainUtility::ComputeFoliageConfigHash(hashTerrain);
    const uint64 meshHash = modelHash();
    trunk->IncreaseVersion();
    if (modelHash() == meshHash || TerrainUtility::ComputeFoliageConfigHash(hashTerrain) != placementHash)
        return fail("mesh version and placement hash", __LINE__);

    const auto billboardMaterial = manager.AddResource<Material>(L"FoliageModel.Billboard", Material::CreateEmpty());
    if (!billboardMaterial)
        return fail("billboard material creation", __LINE__);
    billboardMaterial->SetBlendMode(EBlendMode::Masked);
    hashTerrain.FoliageLayers[0].BillboardMaterialHandle = billboardMaterial;
    const uint64 billboardPlacementHash = TerrainUtility::ComputeFoliageConfigHash(hashTerrain);
    const uint64 billboardDrawHash = modelHash();
    billboardMaterial->SetBlendMode(EBlendMode::Opaque);
    if (TerrainUtility::ComputeFoliageConfigHash(hashTerrain) != billboardPlacementHash || modelHash() == billboardDrawHash)
        return fail("billboard blend and placement hash", __LINE__);
    billboardMaterial->SetBlendMode(EBlendMode::Masked);
    if (TerrainUtility::ComputeFoliageModelStateHash(hashTerrain, trunk) ==
        TerrainUtility::ComputeFoliageModelStateHash(hashTerrain, lod))
        return fail("billboard mesh hash", __LINE__);
    TerrainFoliageLayer layer;
    layer.BillboardMaterialHandle = billboardMaterial;
    layer.CullDistance = 120.f;
    layer.FadeDistance = 10.f;
    layer.Lod1Distance = 40.f;
    layer.BillboardDistance = 80.f;
    layer.LodCrossFadeDistance = 8.f;
    mat4 mirroredWorld(1.f);
    mirroredWorld[0][0] = -1.f;
    std::vector<FoliagePartInstanceTarget> targets;
    f32 drawRadius = 0.f;
    if (TerrainUtility::BuildFoliageModelDrawSources(*model, layer, trunk, mirroredWorld, 3u, targets, drawRadius) != EResult::Success ||
        targets.size() != 3u || drawRadius < radius || targets[0].source->lodCount != 2u || targets[1].source->lodCount != 1u ||
        targets[0].source->meshOwners[1].GetRawHandle() != lod.GetRawHandle() ||
        targets[0].source->materialOwners[0].GetRawHandle() != material1.GetRawHandle() ||
        targets[1].source->materialOwners[0].GetRawHandle() != material0.GetRawHandle() ||
        targets[2].source->materialOwners[0].GetRawHandle() != billboardMaterial.GetRawHandle() ||
        !targets[0].source->individualPicking || !targets[1].source->individualPicking || !targets[2].source->individualPicking ||
        !targets[0].source->mirrored || targets[0].modelLocalTransform != parts[0].ModelLocalTransform)
        return fail("base draw sources", __LINE__);
    TerrainFoliageLayer typedLayer;
    typedLayer.UseFoliageType = true;
    typedLayer.TypeHandle = manager.AddResource<FoliageTypeAsset>(L"FoliageModel.Type", FoliageTypeAsset::CreateEmpty());
    FoliageTypeSettings typeSettings;
    typeSettings.ModelHandle = model;
    typeSettings.BillboardMaterialHandle = billboardMaterial;
    typeSettings.Lod1Distance = layer.Lod1Distance;
    typeSettings.BillboardDistance = layer.BillboardDistance;
    typeSettings.LodCrossFadeDistance = layer.LodCrossFadeDistance;
    typeSettings.CullDistance = layer.CullDistance;
    typeSettings.FadeDistance = layer.FadeDistance;
    std::vector<FoliagePartInstanceTarget> typedTargets;
    f32 typedRadius = 0.f;
    if (!typedLayer.TypeHandle || !typedLayer.TypeHandle->SetSettings(typeSettings) ||
        TerrainUtility::BuildFoliageModelDrawSources(*model, typedLayer, trunk, mirroredWorld, 3u,
            typedTargets, typedRadius) != EResult::Success || typedTargets.size() != targets.size() ||
        typedRadius != drawRadius)
        return fail("typed foliage draw sources", __LINE__);
    for (std::size_t i = 0; i < targets.size(); ++i)
    {
        const auto& expected = *targets[i].source;
        const auto& actual = *typedTargets[i].source;
        if (typedTargets[i].modelLocalTransform != targets[i].modelLocalTransform ||
            actual.lodCount != expected.lodCount || actual.meshes != expected.meshes ||
            actual.materials != expected.materials || actual.range != expected.range ||
            actual.transition != expected.transition)
            return fail("typed and inline draw equivalence", __LINE__);
    }
    TerrainFoliageVariant variant;
    variant.ModelRoot = L"Leaves";
    {
        vec3 positions[] = { {-12.f, 0.f, 0.f}, {12.f, 0.f, 0.f}, {0.f, 3.f, 0.f} };
        VertexMaterial vertices[3]{};
        vertices[0].texCoord = vec2(0.f, 0.73f);
        vertices[1].texCoord = vec2(1.f, 0.73f);
        vertices[2].texCoord = vec2(0.5f, 1.f);
        MeshCreateDesc cardDesc;
        cardDesc.Key = L"FoliageModel.Card";
        cardDesc.Path = cardDesc.Key;
        cardDesc.Streams[static_cast<uint32>(EMeshStream::Position)] = { positions, 3u, sizeof(vec3) };
        cardDesc.Streams[static_cast<uint32>(EMeshStream::Material)] = { vertices, 3u, sizeof(VertexMaterial) };
        const auto card = manager.AddResource<Mesh>(cardDesc.Key, Mesh::Create(&cardDesc));
        ModelCreateDesc grass = desc;
        grass.Key = L"FoliageModel.Authored";
        grass.Path = grass.Key;
        grass.Meshes = { trunk, card };
        grass.Materials = { material0, billboardMaterial };
        grass.MeshMaterialIndices = { 0u, 1u };
        grass.MeshLODs[0].LOD2Mesh = card;
        ModelNode cardNode = root;
        cardNode.Name = L"OriginalCard";
        cardNode.MeshIndices = { 1u };
        grass.Nodes = { root, cardNode };
        const auto asset = manager.AddResource<Model>(grass.Key, Model::Create(&grass));
        if (!card || !asset) return fail("authored LOD2 fixtures", __LINE__);
        TerrainFoliageVariant original;
        original.ModelRoot = root.Name;
        original.UseAuthoredLod2 = true;
        std::vector<FoliagePartInstanceTarget> draws;
        f32 cardRadius = 0.f;
        if (TerrainUtility::BuildFoliageModelDrawSources(*asset, layer, {}, mirroredWorld, 3u,
                draws, cardRadius, &original) != EResult::Success || draws.size() != 1u ||
            draws[0].modelLocalTransform != placement.GetLocalMatrix() || cardRadius < 12.f)
            return fail("authored LOD2 draws and radius", __LINE__);
        const auto& src = *draws[0].source;
        std::array<FoliageLodChoice, 2> selected{};
        if (!src.authoredLod2 || src.lodCount != 3u || src.meshOwners[2] != card ||
            src.materialOwners[2].GetRawHandle() != billboardMaterial.GetRawHandle() || src.mode[2] == -4.f ||
            SelectFoliageLods(src, 84.f, false, selected) != 2u || selected[0].lod != 1u || selected[1].lod != 2u ||
            !nearlyEqual(selected[0].fade, 0.5f) || !nearlyEqual(selected[1].fade, -0.5f) ||
            SelectFoliageLods(src, 90.f, false, selected) != 1u || selected[0].lod != 2u ||
            SelectFoliageLods(src, 90.f, true, selected, true) != 1u || selected[0].lod != 1u)
            return fail("authored LOD2 selection and fades", __LINE__);
        FoliageGpuInstance placementInstance{};
        placementInstance.instance.worldMatrix = mirroredWorld;
        placementInstance.instance.pickingData = vec4(1.f, 1.f, 0.f, 0.f);
        placementInstance.centerRadius = vec4(0.f, 0.f, 0.f, cardRadius);
        if (!AppendFoliagePartInstances(draws, placementInstance)) return fail("authored LOD2 instances", __LINE__);
        FoliageDrawBatch cardBatch{ draws[0].source, { 1u, 2u, 0u }, 9u, false, 10u, 3u };
        const vec3 farEye(90.f, 0.f, 0.f);
        std::vector<StaticDrawCommand> cardCommands;
        AppendFoliageCpuDraws(cardBatch, &farEye, false, cardCommands);
        if (cardCommands.size() != 1u || cardCommands[0].mesh != card.Get() ||
            cardCommands[0].material != billboardMaterial.Get() || cardCommands[0].pickingId != 11u ||
            cardCommands[0].worldMatrix != mirroredWorld * draws[0].modelLocalTransform)
            return fail("authored LOD2 CPU draw and picking", __LINE__);
        const auto saved = draws[0].source;
        const f32 previousRadius = cardRadius;
        grass.Key = L"FoliageModel.Ambiguous";
        grass.Path = grass.Key;
        grass.Nodes.push_back(cardNode);
        const auto ambiguous = manager.AddResource<Model>(grass.Key, Model::Create(&grass));
        if (!ambiguous || TerrainUtility::BuildFoliageModelDrawSources(*ambiguous, layer, {}, mirroredWorld,
                3u, draws, cardRadius, &original) != EResult::InvalidArgument ||
            draws.size() != 1u || draws[0].source != saved || cardRadius != previousRadius)
            return fail("ambiguous LOD2 rejection", __LINE__);
    }
    std::vector<FoliagePartInstanceTarget> variantTargets;
    f32 variantRadius = 0.f;
    if (TerrainUtility::BuildFoliageModelDrawSources(*model, layer, trunk, mirroredWorld, 3u,
            variantTargets, variantRadius, &variant) != EResult::Success ||
        variantTargets.size() != 1u || variantTargets[0].source->meshOwners[0] != leaves ||
        variantTargets[0].modelLocalTransform != placement.GetLocalMatrix())
        return fail("variant root moved to the origin", __LINE__);
    variant.ModelRoot = L"Missing";
    if (TerrainUtility::BuildFoliageModelDrawSources(*model, layer, trunk, mirroredWorld, 3u,
            variantTargets, variantRadius, &variant) != EResult::InvalidArgument ||
        variantTargets.size() != 1u || variantTargets[0].source->meshOwners[0] != leaves)
        return fail("missing variant rejection", __LINE__);
    variant.ModelRoot = child.SourceNodeKey;
    variant.BillboardMaterialHandle = billboardMaterial;
    if (TerrainUtility::BuildFoliageModelDrawSources(*model, layer, trunk, mirroredWorld, 3u,
            variantTargets, variantRadius, &variant) != EResult::Success ||
        variantTargets.size() != 2u ||
        variantTargets[1].source->materialOwners[0].GetRawHandle() != billboardMaterial.GetRawHandle() ||
        variantTargets[1].source->mode[0] != -4.f)
        return fail("variant by source key", __LINE__);

    std::array<FoliageLodChoice, 2> partChoice{}, billboardChoice{};
    if (SelectFoliageLods(*targets[0].source, 84.f, false, partChoice) != 1u ||
        SelectFoliageLods(*targets[2].source, 84.f, false, billboardChoice) != 1u ||
        !nearlyEqual(partChoice[0].fade, 0.5f) || !nearlyEqual(billboardChoice[0].fade, -0.5f) ||
        SelectFoliageLods(*targets[0].source, 90.f, true, partChoice) != 1u ||
        SelectFoliageLods(*targets[0].source, 90.f, true, partChoice, true) != 1u ||
        SelectFoliageLods(*targets[2].source, 90.f, true, billboardChoice, true) != 0u)
        return fail("billboard crossfade and depth", __LINE__);
    FoliageGpuInstance instance;
    instance.instance.worldMatrix = mirroredWorld;
    instance.instance.pickingData.x = 2.f;
    instance.centerRadius = vec4(0.f, 0.f, 0.f, drawRadius);
    if (!AppendFoliagePartInstances(targets, instance) ||
        targets[0].source->instances[0].instance.worldMatrix != mirroredWorld * parts[0].ModelLocalTransform ||
        targets[1].source->instances[0].centerRadius != targets[2].source->instances[0].centerRadius ||
        targets[0].source->motionIdBase == targets[1].source->motionIdBase ||
        targets[1].source->motionIdBase == targets[2].source->motionIdBase)
        return fail("part instances and motion IDs", __LINE__);
    // A2: 잔디 셰이딩 모델은 부품 메시 높이 정규화 값을 shape에 싣고 mode는 0(잔디 경로)으로 둔다.
    layer.UseGrassShading = true;
    layer.ClumpDryness = 5.f; // 범위 밖 저장 값은 1로 맞춰진다.
    layer.ClumpBrightnessVariation = 0.2f;
    std::vector<FoliagePartInstanceTarget> grassTargets;
    f32 grassRadius = 0.f;
    if (TerrainUtility::BuildFoliageModelDrawSources(*model, layer, trunk, mirroredWorld, 3u, grassTargets, grassRadius) != EResult::Success ||
        grassTargets.size() != 3u || grassTargets[0].source->lodCount != 2u)
        return fail("model grass draw sources", __LINE__);
    for (uint32 lod = 0; lod < 2u; ++lod)
    {
        const Mesh* mesh = grassTargets[0].source->meshes[lod];
        const vec4 shape = grassTargets[0].source->shape[lod];
        if (!mesh || !nearlyEqual(shape.x, mesh->GetMin().y) || !nearlyEqual(shape.y, 1.f / (mesh->GetMax().y - mesh->GetMin().y)) ||
            grassTargets[0].source->mode[lod] != 0.f || shape.z != 1.f || !nearlyEqual(shape.w, 0.2f))
            return fail("model grass height shape", __LINE__);
    }
    if (grassTargets[2].source->mode[0] != -4.f || targets[0].source->shape[0] != vec4(0.f))
        return fail("model grass leaves billboards and plain models alone", __LINE__);
    layer.UseGrassShading = false;
    layer.ClumpDryness = 0.35f;
    layer.ClumpBrightnessVariation = 0.13f;
    const f32 stillRadius = drawRadius;
    layer.EnableTreeWind = true;
    layer.UseSphericalCanopyNormals = true;
    if (TerrainUtility::BuildFoliageModelDrawSources(*model, layer, trunk, mirroredWorld, 3u, targets, drawRadius) != EResult::Success ||
        !std::isfinite(stillRadius) || stillRadius <= 0.f || drawRadius != stillRadius || targets.size() != 3u ||
        !targets[0].source->treeSpace || !targets[1].source->treeSpace ||
        targets[2].source->treeSpace || targets[0].source->mode[0] != -11.f ||
        targets[0].source->treeSpace->shape != targets[1].source->treeSpace->shape ||
        targets[1].source->treeSpace->partToModel != parts[1].ModelLocalTransform)
        return fail("tree wind and canopy", __LINE__);
    const mat3 normalCheck = glm::transpose(mat3(parts[1].ModelLocalTransform)) * mat3(targets[1].source->treeSpace->normalToModel);
    if (!nearlyEqual(normalCheck[0][0], normalCheck[1][1]) || !nearlyEqual(normalCheck[1][1], normalCheck[2][2]) ||
        !nearlyEqual(normalCheck[0][1], 0.f) || !nearlyEqual(normalCheck[1][2], 0.f))
        return fail("tree normal transform", __LINE__);
    FoliageGpuInstance treeInstance = instance;
    treeInstance.centerRadius = vec4(12.f, 4.f, -3.f, drawRadius + 8.f);
    if (!AppendFoliagePartInstances(targets, treeInstance))
        return fail("tree instances", __LINE__);
    std::vector<StaticDrawCommand> treeCommands;
    for (std::size_t part = 0; part < 2; ++part)
    {
        FoliageDrawBatch treeBatch;
        treeBatch.source = targets[part].source;
        AppendFoliageCpuDraws(treeBatch, nullptr, false, treeCommands);
    }
    if (treeCommands.size() != 2u || !treeCommands[0].worldBounds || !treeCommands[1].worldBounds ||
        treeCommands[0].foliageData != -11.f ||
        treeCommands[0].customData != vec4(12.f, 4.f, -3.f, 0.f) ||
        treeCommands[0].customData != treeCommands[1].customData)
        return fail("tree CPU commands", __LINE__);
    const auto savedSource = targets[0].source;
    const f32 savedDrawRadius = drawRadius;
    ModelCreateDesc singularDesc = desc;
    singularDesc.Key = L"FoliageModel.Singular";
    singularDesc.Path = singularDesc.Key;
    singularDesc.Nodes[1].LocalTransform[0][0] = 0.f;
    const auto singularModel = manager.AddResource<Model>(singularDesc.Key, Model::Create(&singularDesc));
    if (!singularModel || TerrainUtility::BuildFoliageModelDrawSources(*singularModel, layer, trunk, mirroredWorld, 3u, targets, drawRadius) != EResult::InvalidArgument ||
        targets[0].source != savedSource || drawRadius != savedDrawRadius)
        return fail("singular transform rejection", __LINE__);
    layer.EnableTreeWind = false;
    layer.UseSphericalCanopyNormals = false;
    layer.BillboardDistance = 115.f;
    if (TerrainUtility::BuildFoliageModelDrawSources(*model, layer, trunk, mirroredWorld, 3u, targets, drawRadius) != EResult::InvalidArgument ||
        targets[0].source != savedSource || drawRadius != savedDrawRadius)
        return fail("invalid billboard distance", __LINE__);
    layer.BillboardDistance = 80.f;
    ModelCreateDesc mirroredDesc = desc;
    mirroredDesc.Key = L"FoliageModel.Mirrored";
    mirroredDesc.Path = mirroredDesc.Key;
    mirroredDesc.Nodes[1].LocalTransform[0][0] = -2.f;
    mirroredDesc.Nodes[1].LocalTransform[1][1] = 3.f;
    mirroredDesc.Nodes[1].LocalTransform[2][2] = 0.5f;
    const auto mirroredModel = manager.AddResource<Model>(mirroredDesc.Key, Model::Create(&mirroredDesc));
    std::vector<FoliagePartInstanceTarget> mirroredTargets;
    f32 mirroredRadius = 0.f;
    layer.UseSphericalCanopyNormals = true;
    if (!mirroredModel ||
        TerrainUtility::BuildFoliageModelDrawSources(*mirroredModel, layer, trunk, mirroredWorld, 3u, mirroredTargets, mirroredRadius) != EResult::Success ||
        !mirroredTargets[0].source->mirrored || mirroredTargets[1].source->mirrored ||
        !mirroredTargets[1].source->treeSpace || mirroredTargets[1].source->mode[0] != -10.f)
        return fail("mirrored canopy", __LINE__);
    const mat3 mirroredNormalCheck = glm::transpose(mat3(mirroredTargets[1].modelLocalTransform)) *
        mat3(mirroredTargets[1].source->treeSpace->normalToModel);
    if (!nearlyEqual(mirroredNormalCheck[0][0], mirroredNormalCheck[1][1]) ||
        !nearlyEqual(mirroredNormalCheck[1][1], mirroredNormalCheck[2][2]) || !nearlyEqual(mirroredNormalCheck[0][1], 0.f))
        return fail("mirrored normals", __LINE__);
    layer.UseSphericalCanopyNormals = false;
    if (TerrainUtility::BuildFoliageModelDrawSources(*model, layer, trunk, mirroredWorld, FoliageMaxExactInstanceCount + 1u,
        targets, drawRadius) != EResult::Success || targets[0].source->motionInstanceCount != 0u ||
        targets[1].source->motionInstanceCount != 0u || targets[2].source->motionInstanceCount != 0u)
        return fail("motion index overflow", __LINE__);

    material0->SetShaderGraphPath("test-graph");
    if (TerrainUtility::PrepareFoliageModelParts(*model, {}, parts, bounds, radius, hasWpo) != EResult::Success || !hasWpo)
        return fail("shader graph WPO", __LINE__);
    if (TerrainUtility::BuildFoliageModelDrawSources(*model, layer, trunk, mirroredWorld, 3u, targets, drawRadius) != EResult::Success ||
        drawRadius != -1.f)
        return fail("WPO draw radius", __LINE__);
    instance.centerRadius.w = drawRadius;
    if (!AppendFoliagePartInstances(targets, instance))
        return fail("WPO instances", __LINE__);
    FoliageDrawBatch batch;
    batch.source = targets[0].source;
    batch.tile = { 1u, 2u, 0u };
    const std::weak_ptr<FoliageDrawSource> sourceLifetime = batch.source;
    std::vector<StaticDrawCommand> commands;
    const vec3 eye(84.f, 0.f, 0.f);
    AppendFoliageCpuDraws(batch, &eye, false, commands);
    if (commands.size() != 1u || commands[0].worldBounds ||
        commands[0].objectId.subId != batch.source->motionIdBase + 2u * FoliageMotionLodSlots + 1u)
        return fail("WPO CPU commands", __LINE__);
    std::vector<StaticDrawCommand> depthCommands;
    const vec3 depthEye(90.f, 0.f, 0.f);
    AppendFoliageCpuDraws(batch, &depthEye, true, depthCommands, false);
    if (depthCommands.size() != 1u)
        return fail("depth commands", __LINE__);
    depthCommands.clear();
    batch.source.reset();
    targets.clear();
    if (sourceLifetime.expired())
        return fail("draw source retained", __LINE__);
    commands.clear();
    if (!sourceLifetime.expired())
        return fail("draw source released", __LINE__);
    if (TerrainUtility::PrepareFoliageModelParts(*model, materialOverride, parts, bounds, radius, hasWpo) != EResult::Success ||
        hasWpo || parts[0].MaterialHandle.GetRawHandle() != materialOverride.GetRawHandle() ||
        parts[1].MaterialHandle.GetRawHandle() != materialOverride.GetRawHandle())
        return fail("material override", __LINE__);

    const BoundingBox savedBounds = bounds;
    const f32 savedRadius = radius;
    const auto unchanged = [&]()
        {
            return parts.size() == 2u && parts[0].MaterialHandle.GetRawHandle() == materialOverride.GetRawHandle() &&
                bounds.min == savedBounds.min && bounds.max == savedBounds.max && radius == savedRadius && !hasWpo;
        };
    desc.Key = L"FoliageModel.NoMapping";
    desc.Path = desc.Key;
    desc.MeshMaterialIndices.clear();
    const auto noMapping = manager.AddResource<Model>(desc.Key, Model::Create(&desc));
    if (!noMapping || TerrainUtility::PrepareFoliageModelParts(*noMapping, {}, parts, bounds, radius, hasWpo) != EResult::Fail || !unchanged() ||
        TerrainUtility::PrepareFoliageModelParts(*noMapping, materialOverride, parts, bounds, radius, hasWpo) != EResult::Success)
        return fail("missing material mapping", __LINE__);
    desc.Key = L"FoliageModel.Skinned";
    desc.Path = desc.Key;
    desc.Meshes[1] = skinned;
    const auto skinnedModel = manager.AddResource<Model>(desc.Key, Model::Create(&desc));
    if (!skinnedModel ||
        TerrainUtility::PrepareFoliageModelParts(*skinnedModel, materialOverride, parts, bounds, radius, hasWpo) != EResult::NotImplemented || !unchanged())
        return fail("skinned mesh rejection", __LINE__);
    desc.Key = L"FoliageModel.SkinnedLOD";
    desc.Path = desc.Key;
    desc.Meshes[1] = leaves;
    desc.MeshLODs[0].LOD1Mesh = skinned;
    const auto skinnedLodModel = manager.AddResource<Model>(desc.Key, Model::Create(&desc));
    if (!skinnedLodModel ||
        TerrainUtility::PrepareFoliageModelParts(*skinnedLodModel, materialOverride, parts, bounds, radius, hasWpo) != EResult::NotImplemented || !unchanged())
        return fail("skinned LOD rejection", __LINE__);
    desc.Key = L"FoliageModel.InvalidPlacement";
    desc.Path = desc.Key;
    desc.MeshLODs[0].LOD1Mesh = lod;
    desc.PlacementEulerDegrees.x = std::numeric_limits<f32>::quiet_NaN();
    const auto invalidPlacement = manager.AddResource<Model>(desc.Key, Model::Create(&desc));
    if (!invalidPlacement ||
        TerrainUtility::PrepareFoliageModelParts(*invalidPlacement, materialOverride, parts, bounds, radius, hasWpo) != EResult::InvalidArgument || !unchanged())
        return fail("invalid placement rejection", __LINE__);

    // MaterialInstance base material residency check
    const auto instanceMaterial =
        manager.AddResource<MaterialInstance>(
            L"FoliageModel.Instance",
            MaterialInstance::CreateEmpty());

    if (!instanceMaterial)
        return fail("material instance fixture", __LINE__);

    instanceMaterial->SetBaseMaterial(materialOverride);
    hashTerrain.FoliageLayers[0].MaterialHandle = instanceMaterial;

    const uint64 residentMaterialHash = modelHash();

    materialOverride->MarkPending();

    if (modelHash() == residentMaterialHash)
        return fail("pending base material hash", __LINE__);

    if (TerrainUtility::PrepareFoliageModelParts(
        *model, materialOverride,
        parts, bounds, radius, hasWpo) != EResult::Fail ||
        !unchanged())
        return fail("pending base material rejection", __LINE__);

    hashTerrain.FoliageLayers[0].MaterialHandle.Reset();

    // Mesh residency check
    const uint64 residentMeshHash = modelHash();

    leaves->MarkPending();

    if (modelHash() == residentMeshHash)
        return fail("pending mesh hash", __LINE__);

    if (TerrainUtility::PrepareFoliageModelParts(
        *model, {},
        parts, bounds, radius, hasWpo) != EResult::Fail ||
        !unchanged())
        return fail("pending mesh rejection", __LINE__);

    // Model residency check
    const uint64 residentModelHash = modelHash();

    model->MarkPending();

    if (modelHash() == residentModelHash)
        return fail("pending model hash", __LINE__);

    return true;
}

static bool CheckModelRenderParts()
{
    if (!ResourceManager::Create())
        return false;
    struct ManagerScope
    {
        ~ManagerScope() { ResourceManager::Destroy(); }
    } scope;
    auto& manager = ResourceManager::Get();
    const auto mesh0 = manager.AddResource<Mesh>(L"RenderParts.Mesh0", Mesh::CreateEmpty());
    const auto mesh1 = manager.AddResource<Mesh>(L"RenderParts.Mesh1", Mesh::CreateEmpty());
    const auto lod1 = manager.AddResource<Mesh>(L"RenderParts.LOD1", Mesh::CreateEmpty());
    const auto lod2 = manager.AddResource<Mesh>(L"RenderParts.LOD2", Mesh::CreateEmpty());
    const auto material0 = manager.AddResource<Material>(L"RenderParts.Material0", Material::CreateEmpty());
    const auto material1 = manager.AddResource<Material>(L"RenderParts.Material1", Material::CreateEmpty());
    const auto replacement = manager.AddResource<Material>(L"RenderParts.Replacement", Material::CreateEmpty());
    const auto skeleton = manager.AddResource<Skeleton>(L"RenderParts.Skeleton", Skeleton::CreateEmpty());
    if (!mesh0 || !mesh1 || !lod1 || !lod2 || !material0 || !material1 || !replacement || !skeleton)
        return false;

    ModelCreateDesc desc;
    desc.Key = L"RenderParts.Model";
    desc.Path = desc.Key;
    desc.Meshes = { mesh0, mesh1 };
    desc.Materials = { material0, material1 };
    desc.MeshMaterialIndices = { 1, 0 };
    desc.MeshLODs.resize(1);
    desc.MeshLODs[0].LOD1Mesh = lod1;
    desc.MeshLODs[0].LOD2Mesh = lod2;
    ModelNode root;
    root.MeshIndices = { 0, 1 };
    root.LocalTransform[0][0] = 2.f;
    root.LocalTransform[1][0] = 0.5f;
    root.LocalTransform[3][0] = 10.f;
    ModelNode child;
    child.ParentIndex = 0;
    child.MeshIndices = { 0 };
    child.LocalTransform[3][0] = 3.f;
    desc.Nodes = { root, child };
    const auto model = manager.AddResource<Model>(desc.Key, Model::Create(&desc));
    if (!model)
        return false;

    std::vector<ModelRenderPart> parts;
    if (model->BuildRenderParts(parts) != EResult::Success || parts.size() != 3 ||
        parts[0].NodeIndex != 0 || parts[0].MeshIndex != 0 || parts[1].MeshIndex != 1 ||
        parts[2].NodeIndex != 1 || parts[2].MeshIndex != 0 ||
        parts[0].MaterialHandle.GetRawHandle() != material1.GetRawHandle() ||
        parts[1].MaterialHandle.GetRawHandle() != material0.GetRawHandle() ||
        parts[0].LOD1Mesh.GetRawHandle() != lod1.GetRawHandle() ||
        parts[0].LOD2Mesh.GetRawHandle() != lod2.GetRawHandle() ||
        parts[1].LOD1Mesh || parts[1].LOD2Mesh ||
        parts[0].ModelLocalTransform[3][0] != 10.f || parts[2].ModelLocalTransform[3][0] != 16.f ||
        parts[2].ModelLocalTransform[1][0] != 0.5f)
        return false;
    // Compact model renderer must use the same parts without expanding ECS children.
    ModelRendererComponent renderer;
    renderer.modelHandle = model;
    renderer.fallbackMaterial = replacement;
    std::vector<ModelRenderPart> compactParts;
    if (renderer.BuildRenderParts(compactParts) != EResult::Success ||
        compactParts.size() != parts.size() ||
        compactParts[0].MaterialHandle.GetRawHandle() != parts[0].MaterialHandle.GetRawHandle() ||
        compactParts[2].ModelLocalTransform != parts[2].ModelLocalTransform)
        return false;

    // Slot override must affect every part using that slot, not the shared model or other renderer.
    ModelRendererComponent other;
    other.modelHandle = model;
    if (!renderer.SetMaterialOverride(1, replacement) ||
        renderer.BuildRenderParts(compactParts) != EResult::Success ||
        compactParts[0].MaterialHandle.GetRawHandle() != replacement.GetRawHandle() ||
        compactParts[2].MaterialHandle.GetRawHandle() != replacement.GetRawHandle() ||
        compactParts[1].MaterialHandle.GetRawHandle() != material0.GetRawHandle() ||
        other.ResolveMaterialSlot(1).GetRawHandle() != material1.GetRawHandle() ||
        model->GetMaterialHandles()[1].GetRawHandle() != material1.GetRawHandle() ||
        !renderer.SetMaterialOverride(1, {}) ||
        renderer.ResolveMaterialSlot(1).GetRawHandle() != material1.GetRawHandle())
        return false;

    if (!renderer.SetMaterialOverride(1, replacement) ||
        model->SetMaterial(0, material1) != EResult::Success ||
        renderer.GetMaterialOverride(0).IsValid() || renderer.GetMaterialOverride(1).IsValid() ||
        model->SetMaterial(1, material0) != EResult::Success ||
        renderer.GetMaterialOverride(0).GetRawHandle() != replacement.GetRawHandle() ||
        renderer.GetMaterialOverride(1).IsValid() ||
        !renderer.SetMaterialOverride(0, {}) ||
        model->SetMaterial(1, material1) != EResult::Success ||
        !renderer.SetMaterialOverride(1, replacement) ||
        renderer.GetMaterialOverride(0).IsValid() ||
        renderer.GetMaterialOverride(1).GetRawHandle() != replacement.GetRawHandle() ||
        !renderer.SetMaterialOverride(1, {}) ||
        model->SetMaterial(0, material0) != EResult::Success)
        return false;

    if (model->SetMaterial(1, replacement) != EResult::Success ||
        model->BuildRenderParts(parts) != EResult::Success ||
        parts[0].MaterialHandle.GetRawHandle() != replacement.GetRawHandle() ||
        parts[2].MaterialHandle.GetRawHandle() != replacement.GetRawHandle())
        return false;

    // Rigid animation on the root must propagate to its child without editing the model.
    AnimationCreateDesc clipDesc;
    clipDesc.Key = L"RenderParts.RigidClip";
    clipDesc.Path = clipDesc.Key;
    clipDesc.Duration = 2.0;
    clipDesc.TicksPerSecond = 1.0;
    AnimationTrack rootTrack;
    rootTrack.TargetBoneName = L"Root";
    VectorKeyframe a;
    a.Time = 0.0;
    a.Value = vec3(10.f, 0.f, 0.f);
    VectorKeyframe b = a;
    b.Time = 2.0;
    b.Value = vec3(14.f, 0.f, 0.f);
    rootTrack.PositionKeyframes = { a, b };
    clipDesc.Tracks = { rootTrack };
    const auto clip = manager.AddResource<Animation>(clipDesc.Key, Animation::Create(&clipDesc));
    ModelCreateDesc animatedDesc = desc;
    animatedDesc.Key = L"RenderParts.Animated";
    animatedDesc.Path = animatedDesc.Key;
    animatedDesc.Nodes[0].Name = L"Root";
    animatedDesc.Nodes[0].LocalTransform = glm::translate(mat4(1.f), vec3(10.f, 0.f, 0.f));
    animatedDesc.Nodes[1].Name = L"Child";
    animatedDesc.Nodes[0].SourceNodeKey = L"root";
    animatedDesc.Nodes[1].SourceNodeKey = L"root/child";
    animatedDesc.Nodes[0].MeshAttachmentKeys.clear();
    for (size_t i = 0; i < animatedDesc.Nodes[0].MeshIndices.size(); ++i)
        animatedDesc.Nodes[0].MeshAttachmentKeys.push_back(L"root/part" + std::to_wstring(i));
    animatedDesc.Nodes[1].MeshAttachmentKeys.clear();
    for (size_t i = 0; i < animatedDesc.Nodes[1].MeshIndices.size(); ++i)
        animatedDesc.Nodes[1].MeshAttachmentKeys.push_back(L"root/child/part" + std::to_wstring(i));
    animatedDesc.Animations = { clip };
    const auto animatedModel = manager.AddResource<Model>(animatedDesc.Key, Model::Create(&animatedDesc));
    ModelRendererComponent animated;
    animated.modelHandle = animatedModel;
    AnimatorComponent animator;
    animator.currentClip = clip;
    animator.currentTime = 1.f;
    animator.isLooping = false;
    if (!clip || !animatedModel || animated.BuildRenderParts(compactParts, &animator) != EResult::Success ||
        compactParts[0].ModelLocalTransform[3][0] != 12.f ||
        compactParts[2].ModelLocalTransform[3][0] != 15.f ||
        animatedModel->GetNodes()[0].LocalTransform[3][0] != 10.f)
        return false;

    // Blend local root tracks before composing the child; socket key uses the same pose.
    std::vector<mat4> blended;
    std::vector<ModelMotionSample> left{{clip, 0.f, 1.f, false}};
    std::vector<ModelMotionSample> right{{clip, 2.f, 1.f, false}};
    mat4 socket(1.f);
    if (!AnimationEvaluator::EvaluateBlendedModelNodeMatrices(animatedModel->GetNodes(), left, right, .5f, blended) ||
        std::abs(blended[0][3][0] - 12.f) > .001f || std::abs(blended[1][3][0] - 15.f) > .001f ||
        !animated.TryGetModelNodeTransform(L"root/child", &animator, socket) ||
        std::abs(socket[3][0] - 15.f) > .001f ||
        animated.TryGetModelNodeTransform(L"missing", &animator, socket)) return false;

    ModelCreateDesc noMapping = desc;
    noMapping.Key = L"RenderParts.NoMapping";
    noMapping.Path = noMapping.Key;
    noMapping.MeshMaterialIndices.clear();
    const auto legacy = manager.AddResource<Model>(noMapping.Key, Model::Create(&noMapping));
    std::vector<ModelRenderPart> legacyParts;
    if (!legacy || legacy->BuildRenderParts(legacyParts) != EResult::Success ||
        legacyParts.size() != 3 || legacyParts[0].MaterialHandle || legacyParts[1].MaterialHandle)
        return false;

    ModelCreateDesc authoredLods = desc;
    authoredLods.Key = L"RenderParts.AuthoredLODs";
    authoredLods.Path = authoredLods.Key;
    authoredLods.Meshes = { mesh0, mesh1, lod1, lod2 };
    authoredLods.MeshMaterialIndices = { 1, 0, 1, 0 };
    ModelNode lodNode;
    lodNode.Name = L"AuthoredLODNodes";
    lodNode.LocalTransform = root.LocalTransform;
    lodNode.MeshIndices = { 2, 3 };
    authoredLods.Nodes.push_back(lodNode);
    ModelNode lodReuse = child;
    lodReuse.Name = L"ReusedLODMesh";
    lodReuse.LocalTransform[3][0] = 7.f;
    lodReuse.MeshIndices = { 2 };
    authoredLods.Nodes.push_back(lodReuse);
    const auto authoredModel = manager.AddResource<Model>(authoredLods.Key, Model::Create(&authoredLods));
    std::vector<ModelRenderPart> authoredParts;
    if (!authoredModel || authoredModel->BuildRenderParts(authoredParts) != EResult::Success || authoredParts.size() != 4 ||
        authoredParts[0].MeshHandle != mesh0 || authoredParts[0].LOD1Mesh != lod1 || authoredParts[0].LOD2Mesh != lod2 ||
        authoredParts[0].LOD2MaterialHandle.GetRawHandle() != material0.GetRawHandle() ||
        authoredParts[1].MeshHandle != mesh1 || authoredParts[2].MeshHandle != mesh0 ||
        authoredParts[3].MeshHandle != lod1 || authoredParts[3].NodeIndex != 3 ||
        authoredParts[3].ModelLocalTransform != root.LocalTransform * lodReuse.LocalTransform)
        return false;
    mat4 rootAtOrigin = root.LocalTransform * lodReuse.LocalTransform;
    rootAtOrigin[3] = vec4(0.f, 0.f, 0.f, 1.f);
    if (authoredModel->BuildRenderParts(authoredParts, lodNode.Name) != EResult::InvalidArgument || authoredParts.size() != 4 ||
        authoredModel->BuildRenderParts(authoredParts, lodReuse.Name) != EResult::Success ||
        authoredParts.size() != 1 || authoredParts[0].NodeIndex != 3 || authoredParts[0].ModelLocalTransform != rootAtOrigin)
        return false;

    desc.Key = L"RenderParts.Skinned";
    desc.Path = desc.Key;
    desc.Skeleton = skeleton;
    const auto skinned = manager.AddResource<Model>(desc.Key, Model::Create(&desc));
    if (!skinned || skinned->BuildRenderParts(parts) != EResult::NotImplemented ||
        parts.size() != 3 || parts[0].MaterialHandle.GetRawHandle() != replacement.GetRawHandle())
        return false;
    desc.Key = L"RenderParts.Overflow";
    desc.Path = desc.Key;
    desc.Skeleton.Reset();
    desc.Nodes[1].LocalTransform[0][0] = (std::numeric_limits<float>::max)();
    const auto overflow = manager.AddResource<Model>(desc.Key, Model::Create(&desc));
    if (!overflow || overflow->BuildRenderParts(parts) != EResult::InvalidArgument ||
        parts.size() != 3 || parts[0].MaterialHandle.GetRawHandle() != replacement.GetRawHandle())
        return false;
    model->MarkPending();
    return model->BuildRenderParts(parts) == EResult::Fail && parts.size() == 3;
}

static bool CheckResourceFileKey(bool bindStartupRoot)
{
    namespace fs = std::filesystem;
    RuntimePathScope restorePaths;
    const auto fail = [bindStartupRoot](const char* stage)
    {
        std::fprintf(stderr, "[FAIL] Resource file key (%s): %s\n", bindStartupRoot ? "startup" : "cwd", stage);
        return false;
    };

    std::error_code error;
    const auto workingDirectory = fs::current_path(error);
    if (error)
        return fail("read working directory");
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto root = workingDirectory / ("resource-file-key-" + std::to_string(stamp));
    if (!fs::create_directory(root, error))
        return fail("create fixture directory");

    const auto projectA = root / "ProjectA";
    const auto projectB = root / "nested" / "ProjectB";
    const auto meshA = projectA / "outside-assets.bammesh.json";
    const auto meshB = projectB / meshA.filename();
    const auto binaryMesh = projectA / "outside-assets.BamMesh.BeVe";
    struct FixtureScope
    {
        const std::array<fs::path, 7> Paths;

        ~FixtureScope()
        {
            std::error_code ignored;
            for (const auto& path : Paths)
                fs::remove(path, ignored);
        }
    } fixture{ { meshA, meshB, binaryMesh, projectA, projectB, projectB.parent_path(), root } };
    if (!fs::create_directory(projectA, error) || !fs::create_directories(projectB, error))
        return fail("create projects distinct from the working directory");

    if (bindStartupRoot)
        RuntimePathScope::SetStartupRoot(projectA);
    const auto& base = bindStartupRoot ? projectA : workingDirectory;
    const auto keyA = meshA.lexically_relative(base).generic_wstring();
    const auto keyB = meshB.lexically_relative(base).generic_wstring();
    const auto binaryKey = binaryMesh.lexically_relative(base).generic_wstring();
    PlatformPath::SetProjectRoot(projectA);

    if (!ReflectionRegistry::Create())
        return fail("create reflection registry");
    struct ReflectionScope
    {
        ~ReflectionScope() { ReflectionRegistry::Destroy(); }
    } reflectionScope;

    if (!ResourceManager::Create())
        return fail("create resource manager");
    struct ManagerScope
    {
        ~ManagerScope() { ResourceManager::Destroy(); }
    } managerScope;

    auto& manager = ResourceManager::Get();
    vec3 positions[] = { vec3(0.f), vec3(1.f, 0.f, 0.f), vec3(0.f, 1.f, 0.f) };
    uint32 indices[] = { 0, 1, 2, 0, 2, 1 };
    const auto saveMesh = [&](const fs::path& path, const std::wstring& key, uint32 indexCount, bool binary = false)
    {
        MeshCreateDesc desc{};
        desc.Key = key;
        desc.Path = path.wstring();
        desc.Streams[static_cast<uint32>(EMeshStream::Position)] = { positions, 3, sizeof(vec3) };
        desc.IndexData = indices;
        desc.IndexCount = indexCount;
        desc.IndexStride = sizeof(indices[0]);
        auto* mesh = Mesh::Create(&desc);
        if (!mesh) return false;

        const auto saved = binary ? manager.SaveToBeveFile(mesh, path.wstring()) : manager.SaveToJsonFile(mesh, path.wstring());
        mesh->Free();
        delete mesh;
        return saved == EResult::Success;
    };
    if (!saveMesh(meshA, keyA, 3) || !saveMesh(meshB, keyB, 6))
        return fail("save both fixtures with the same filename");

    const auto loadMesh = [&](const fs::path& path, const std::wstring& key, uint32 expectedIndexCount)
        -> ResourceHandle<Mesh>
    {
        if (PlatformPath::IsVirtualUri(PlatformPath::ToVirtualUri(path)) || ResourceManager::ResolveFileKey(path) != key)
            return {};

        ResourceHandle<Mesh> handle(manager.LoadFile(path.wstring()));
        if (!handle.IsValid() || handle->GetIndexCount() != expectedIndexCount ||
            !PlatformPath::IsSamePath(PlatformPath::ResolveUri(handle->GetPath()), path) ||
            manager.FindHandleByKey(key) != handle.GetRawHandle() || manager.FindHandleByFilePath(path) != handle.GetRawHandle())
            return {};
        return handle;
    };

    const auto handleA = loadMesh(meshA, keyA, 3);
    if (!handleA)
        return fail("project A did not load using the expected key");

    if (!saveMesh(binaryMesh, binaryKey, 6, true))
        return fail("save mixed-case BEVE fixture");
    const auto binaryHandle = loadMesh(binaryMesh, binaryKey, 6);
    if (!binaryHandle || binaryHandle == handleA || loadMesh(binaryMesh, binaryKey, 6) != binaryHandle)
        return fail("mixed-case BEVE must use the mesh loader and retain its own cache entry");

    manager.UnloadProjectScopedResources();
    PlatformPath::SetProjectRoot(projectB);
    if (bindStartupRoot)
    {
        // A의 등록 키와 같은 이름으로 B를 먼저 열어 캐시 적중 전 경로 해석을 확인한다.
        if (!PlatformPath::IsSamePath(PlatformPath::ResolveUri(meshB.filename()), meshB))
            return fail("relative fixture did not resolve to project B");
        const auto firstB = manager.LoadFile(meshB.filename().wstring());
        if (!firstB.IsValid() || firstB == handleA.GetRawHandle() || manager.FindHandleByKey(keyB) != firstB)
            return fail("relative project B request matched project A cache key");
    }
    const auto handleB = loadMesh(meshB, keyB, 6);
    if (!handleA || !handleB || handleA == handleB)
        return fail("project B did not retain a separate handle from project A");

    manager.UnloadProjectScopedResources();
    PlatformPath::SetProjectRoot(projectA);
    if (!handleB || loadMesh(meshA, keyA, 3) != handleA)
        return fail("switching back to project A did not recover its original handle");
    return true;
}

bool CheckEmptyStagingFileSaveAllowed()
{
    if (!ReflectionRegistry::Create())
        return false;
    struct ReflectionScope
    {
        ~ReflectionScope() { ReflectionRegistry::Destroy(); }
    } reflection;

    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path tempDir = fs::temp_directory_path(ec) / L"BamEngine_EmptyTmpSaveCheck";
    if (ec) return false;
    fs::remove_all(tempDir, ec);
    fs::create_directories(tempDir, ec);
    if (ec) return false;

    const fs::path emptyTmp = tempDir / L"BAM_stage.tmp";
    {
        std::ofstream touch(emptyTmp, std::ios::binary | std::ios::trunc);
        if (!touch) { fs::remove_all(tempDir, ec); return false; }
    }

    const fs::path corruptFile = tempDir / L"corrupt.tmp";
    {
        std::ofstream corrupt(corruptFile, std::ios::binary | std::ios::trunc);
        corrupt << "not-a-valid-archive";
        if (!corrupt) { fs::remove_all(tempDir, ec); return false; }
    }

    vec3 positions[] = { {0, 0, 0}, {1, 0, 0}, {0, 1, 0} };
    uint32 indices[] = { 0, 1, 2 };
    MeshCreateDesc desc{};
    desc.Key = L"Test.EmptyTmpMesh";
    desc.Path = emptyTmp.wstring();
    desc.Streams[static_cast<uint32>(EMeshStream::Position)] = { positions, 3, sizeof(vec3) };
    desc.IndexData = indices;
    desc.IndexCount = 3;
    desc.IndexStride = sizeof(indices[0]);
    Mesh* mesh = Mesh::Create(&desc);
    if (!mesh) { fs::remove_all(tempDir, ec); return false; }

    auto& manager = ResourceManager::Get();
    const EResult emptyResult = manager.SaveToBinaryFile(mesh, emptyTmp.wstring());
    std::error_code sizeEc;
    const uintmax_t writtenSize = fs::file_size(emptyTmp, sizeEc);
    const EResult corruptResult = manager.SaveToBinaryFile(mesh, corruptFile.wstring());

    mesh->Free();
    delete mesh;
    std::error_code cleanupEc;
    fs::remove_all(tempDir, cleanupEc);

    if (emptyResult != EResult::Success || sizeEc || writtenSize == 0 || corruptResult == EResult::Success)
    {
        std::printf("[CheckEmptyStagingFileSaveAllowed] emptyResult=%d sizeEc=%d writtenSize=%llu corruptResult=%d\n",
            static_cast<int>(emptyResult), sizeEc.value(), static_cast<unsigned long long>(writtenSize), static_cast<int>(corruptResult));
        return false;
    }
    return true;
}

int main()
{
    if (!CheckFoliageModelParts())
        return 1;

    if (!CheckModelRenderParts())
    {
        std::fprintf(stderr, "[FAIL] Model render parts\n");
        return 1;
    }

    if (!CheckBundleReferenceArchive<archive::JsonArchive>() ||
        !CheckBundleReferenceArchive<archive::BeveArchive>() || !CheckBundleReferencePreloadRejection())
    {
        std::fprintf(stderr, "[FAIL] Resource bundle reference archive\n");
        return 1;
    }

    if (!CheckResourceBundlePaths())
    {
        std::fprintf(stderr, "[FAIL] Resource bundle lexical paths\n");
        return 1;
    }

#if defined(_WIN32)
    if (!CheckResourceBundleFileGuard())
    {
        std::fprintf(stderr, "[FAIL] Resource bundle file guard\n");
        return 1;
    }
    if (!CheckColdBundleCopy<archive::JsonArchive>(L"model.json", L"tree.bammesh.json") ||
        !CheckColdBundleCopy<archive::BeveArchive>(L"model.beve", L"tree.bammesh"))
    {
        std::fprintf(stderr, "[FAIL] Resource bundle cold copy\n");
        return 1;
    }
#endif

    if (!CheckMovedWithDocument())
    {
        std::fprintf(stderr, "[FAIL] Moved reference beside its document\n");
        return 1;
    }

    if (!CheckResourceArchiveContext())
    {
        std::fprintf(stderr, "[FAIL] Resource archive document context\n");
        return 1;
    }

    if (!CheckResourceFileKey(false) || !CheckResourceFileKey(true))
        return 1;

    if (!CheckManagerRecreation())
    {
        std::fprintf(stderr,
            "[FAIL] ResourceManager recreation safety\n");

        return 1;
    }

    if (!CheckManagerShutdown())
    {
        std::fprintf(stderr,
            "[FAIL] ResourceManager shutdown safety\n");

        return 1;
    }

    if (!CheckManagerClearResources())
    {
        std::fprintf(stderr, "[FAIL] ResourceManager clear safety\n");
        return 1;
    }

    if (!CheckReferenceCounting())
    {
        std::fprintf(stderr, "[FAIL] Resource reference counting\n");
        return 1;
    }

    if (!CheckInvalidHandleCopy())
    {
        std::fprintf(stderr, "[FAIL] Invalid handle copy\n");
        return 1;
    }

    if (!CheckDuplicateRegistration())
    {
        std::fprintf(stderr, "[FAIL] Duplicate registration\n");
        return 1;
    }

    if (!CheckResourceKeyRename())
    {
        std::fprintf(stderr, "[FAIL] Resource key rename\n");
        return 1;
    }

    if (!CheckShaderKeyFlags())
    {
        std::fprintf(stderr, "[FAIL] Shader key flags\n");
        return 1;
    }

    if (!CheckResourceOwnership())
    {
        std::fprintf(stderr, "[FAIL] Resource ownership\n");
        return 1;
    }

    if (!CheckWorkerThreadRelease())
    {
        std::fprintf(stderr, "[FAIL] Worker thread release\n");
        return 1;
    }

    if (!CheckDeferredDeletionSlotReuse())
    {
        std::fprintf(stderr, "[FAIL] Deferred deletion slot reuse\n");
        return 1;
    }

    if (!CheckResourceCleanupReentry())
    {
        std::fprintf(stderr, "[FAIL] Resource cleanup reentry\n");
        return 1;
    }

    if (!CheckResourceCacheCollection())
    {
        std::fprintf(stderr, "[FAIL] Resource cache collection\n");
        return 1;
    }

    if (!CheckResourceDependencies())
    {
        std::fprintf(stderr, "[FAIL] Resource dependencies\n");
        return 1;
    }

    if (!CheckResourceDependencyCycles())
    {
        std::fprintf(stderr, "[FAIL] Resource dependency cycles\n");
        return 1;
    }

    if (!ResourceManager::Create())
        return 1;

    struct ResourceScope
    {
        ~ResourceScope()
        {
            ResourceManager::Destroy();
        }
    } scope;

    auto& manager = ResourceManager::Get();

    int failures = 0;

    const auto expect = [&](bool condition, const char* message)
        {
            if (!condition)
            {
                std::fprintf(stderr, "[FAIL] %s\n", message);
                ++failures;
            }
        };

    // 1. 정상적인 타입 조회
    auto mesh = manager.AddResource<Mesh>(
        L"Test.Mesh", Mesh::CreateEmpty());

    expect(mesh.IsValid(), "Mesh registration failed");

    auto sameMesh = manager.GetResourceHandle<Mesh>(L"Test.Mesh");

    expect(sameMesh.IsValid(), "Correct type lookup failed");

    // 2. 잘못된 타입 조회
    auto wrongTexture =
        manager.GetResourceHandle<Texture>(L"Test.Mesh");

    expect(!wrongTexture.IsValid(), "Wrong type lookup accepted");
    expect(wrongTexture.Get() == nullptr, "Wrong type returned pointer");
    expect(!wrongTexture.GetRawHandle().IsValid(), "Wrong type retained raw handle");

    // 3. Raw Handle을 통한 잘못된 타입 생성
    ResourceHandle<Texture> wrongRaw(mesh.GetRawHandle());

    expect(!wrongRaw.IsValid(), "Wrong raw handle type accepted");

    // 4. 부모 클래스 타입 조회
    auto material = manager.AddResource<Material>(
        L"Test.Material", Material::CreateEmpty());

    auto materialBase =
        manager.GetResourceHandle<MaterialInterface>(L"Test.Material");

    expect(materialBase.IsValid(), "Material base lookup failed");

    // 5. 다른 파생 클래스에 대한 조회
    auto instance = manager.AddResource<MaterialInstance>(
        L"Test.Instance", MaterialInstance::CreateEmpty());

    auto instanceBase =
        manager.GetResourceHandle<MaterialInterface>(L"Test.Instance");

    expect(instanceBase.IsValid(), "MaterialInstance base lookup failed");

    auto wrongMaterial =
        manager.GetResourceHandle<Material>(L"Test.Instance");

    expect(!wrongMaterial.IsValid(), "Wrong derived type accepted");

    // 6. 기본 핸들 검사
    ResourceHandle<Mesh> empty;

    expect(!empty.IsValid(), "Empty handle accepted");
    expect(empty.Get() == nullptr, "Empty handle returned pointer");

    // 7. 삭제된 핸들 검사
    const Handle staleHandle = mesh.GetRawHandle();

    expect(manager.DestroyResource(staleHandle) == EResult::Success,
        "Resource destruction failed");

    ResourceHandle<Mesh> stale(staleHandle);

    expect(!stale.IsValid(), "Stale handle accepted");
    expect(!mesh.IsValid(), "Destroyed resource remained valid");

    // 8. 슬롯 재사용 이후 Generation 확인
    auto newMesh = manager.AddResource<Mesh>(
        L"Test.NewMesh", Mesh::CreateEmpty());

    expect(newMesh.IsValid(), "Replacement resource failed");
    expect(!stale.IsValid(), "Stale handle became valid again");

    expect(CheckEmptyStagingFileSaveAllowed(), "Empty .tmp staging file save or corrupt target rejection failed");

    std::printf("ResourceHandleCheck: %s\n",
        failures == 0 ? "PASS" : "FAIL");

    return failures == 0 ? 0 : 1;
}
