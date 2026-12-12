#include "AssetReferenceValidator.h"
#include "AssetReferenceTimings.h"
#include "ContentBrowserRename.h"
#include "PlatformPath.h"
#include "Engine_Includes.h"
#include "ResourceManager.h"
#include "PakArchive.h"
#include "ResourceHandleArchiveAdapter.h"
#include "AssetPathRelocation.h"
#include "AssetIdResolver.h"
#include "ResourceBinaryHeader.h"
#include "ActionTimelineAsset.h"
#include "Material.h"
#include "Shader.h"
#include "ReflectionRegistry.h"
#include "GraphFile.h"
#include "GraphSystem.h"
#include "GraphBindingComponent.h"
#include "PrefabInstanceComponent.h"
#include "SpriteRendererComponent.h"
#include "Sprite.h"
#include "UIImageComponent.h"
#include "SceneManager.h"
#include "Entity.h"
#include <archive/JsonArchive.h>
#include <archive/BeveArchive.h>
#include <glaze/beve.hpp>
#include <glaze/glaze.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <string_view>
#include <utility>
#include <Windows.h>

namespace
{
    namespace fs = std::filesystem;

    struct Fixture
    {
        fs::path Root;

        ~Fixture()
        {
            std::error_code error;
            if (!Root.empty())
                fs::remove_all(Root, error);
        }
    };

    class FixtureAssetIdResolver final : public Engine::IAssetIdResolver
    {
    public:
        void SetPath(const Engine::AssetId& id, Engine::AssetIdLookup result, std::wstring uri = {})
        {
            m_IdResults[id.ToString()] = { result, std::move(uri) };
        }

        void MapUri(std::wstring uri, const Engine::AssetId& id)
        {
            m_UriIds[std::move(uri)] = id;
        }

        void UnmapUri(const std::wstring& uri)
        {
            m_UriIds.erase(uri);
        }

        void SetIdLookupOverride(std::wstring uri, Engine::AssetIdLookup result)
        {
            m_UriLookupOverrides[std::move(uri)] = result;
        }

        void ClearIdLookupOverride(const std::wstring& uri)
        {
            m_UriLookupOverrides.erase(uri);
        }

        Engine::AssetIdLookup FindPath(const Engine::AssetId& id, std::wstring& outUri) override
        {
            const auto result = m_IdResults.find(id.ToString());
            if (result == m_IdResults.end())
                return Engine::AssetIdLookup::NotFound;
            if (result->second.first == Engine::AssetIdLookup::Found)
                outUri = result->second.second;
            return result->second.first;
        }

        bool FindId(const std::wstring& uriOrPath, Engine::AssetId& outId) override
        {
            const auto result = m_UriIds.find(uriOrPath);
            if (result == m_UriIds.end())
                return false;
            outId = result->second;
            return true;
        }

        Engine::AssetIdLookup LookupId(const std::wstring& uriOrPath, Engine::AssetId& outId) override
        {
            if (const auto overrideIt = m_UriLookupOverrides.find(uriOrPath);
                overrideIt != m_UriLookupOverrides.end())
                return overrideIt->second;
            return FindId(uriOrPath, outId) ? Engine::AssetIdLookup::Found : Engine::AssetIdLookup::NotFound;
        }

    private:
        std::map<std::string, std::pair<Engine::AssetIdLookup, std::wstring>> m_IdResults;
        std::map<std::wstring, Engine::AssetId> m_UriIds;
        std::map<std::wstring, Engine::AssetIdLookup> m_UriLookupOverrides;
    };

    // 문자열 리터럴과 std::string을 모두 받도록 string_view를 사용한다
    bool WriteFixture(const fs::path& path, std::string_view text)
    {
        std::ofstream file(path, std::ios::binary);
        file << text;
        file.close();
        return !!file;
    }

    std::string ReadFixture(const fs::path& path)
    {
        std::ifstream file(path, std::ios::binary);
        return { std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
    }

    bool ExpectValidBuildScene(const fs::path& scene)
    {
        const auto issues = Editor::AssetReferenceValidator::ValidateBuildScene(scene);
        for (const auto& issue : issues)
            std::cerr << "Reference issue: type=" << static_cast<int>(issue.IssueType)
                << ", source=" << Engine::Unicode::WideToUtf8(issue.SourceFile.wstring())
                << ", target=" << issue.TargetReference << '\n';
        return issues.empty();
    }

    bool CheckBundleBuildDependencies(const fs::path& assets)
    {
        using Editor::AssetReferenceValidator;
        const auto directory = assets / "BundleDependencyCheck";
        const auto original = directory / "Original";
        const auto copied = directory / "Copied";
        Fixture fixture{ directory };
        std::error_code error;
        fs::create_directories(original / "Materials", error);
        if (error) return false;
        fs::create_directories(original / "Textures", error);
        if (error) return false;
        const auto modelText =
            R"({"Material":{"Null":false,"BundleReference":{"Version":1,"RootDepth":0,"RelativePath":"Materials/Leaf.bammatinst.json"}}})";
        const auto materialText =
            R"({"Texture":{"Null":false,"BundleReference":{"Version":1,"RootDepth":1,"RelativePath":"../Textures/Leaf.png"}}})";
        if (!WriteFixture(original / "Tree.bammodel.json", modelText) ||
            !WriteFixture(original / "Materials" / "Leaf.bammatinst.json", materialText) ||
            !WriteFixture(original / "Textures" / "Leaf.png", "fixture"))
            return false;

        archive::BeveArchive binary;
        const Engine::ResourceBundleReference reference{ 0, "Materials/Leaf.bammatinst.json" };
        if (!binary.WriteObject("Material", reference, archive_resource::WriteBundleReference) ||
            !binary.SaveToFile(original / "Tree.bammodel"))
            return false;
        using Probe = Editor::EBundleDocumentProbe;
        std::string binaryBytes;
        if (AssetReferenceValidator::ProbeBundleDocument(original / "Tree.bammodel.json") != Probe::HasBundleReference ||
            AssetReferenceValidator::ProbeBundleDocument(original / "Tree.bammodel") != Probe::HasBundleReference ||
            AssetReferenceValidator::ProbeBundleDocument(original / "Textures" / "Leaf.png") != Probe::NotApplicable ||
            !binary.Encode(binaryBytes) ||
            AssetReferenceValidator::ProbeBundleDocumentContents(original / "Tree.bammodel", binaryBytes) !=
                Probe::HasBundleReference)
            return false;
        archive::BeveArchive ordinaryBinary;
        const auto plainBinary = directory / "Plain.bammodel";
        const auto invalidBinary = directory / "Invalid.bammodel";
        if (!ordinaryBinary.Write("Value", 7) || !ordinaryBinary.SaveToFile(plainBinary) ||
            !WriteFixture(invalidBinary, "not beve") ||
            AssetReferenceValidator::ProbeBundleDocument(plainBinary) != Probe::NoBundleReference ||
            AssetReferenceValidator::ProbeBundleDocument(invalidBinary) != Probe::Unreadable ||
            !fs::remove(plainBinary, error) || error || !fs::remove(invalidBinary, error) || error)
            return false;
        const auto arrayJson = directory / "Array.json";
        const auto invalidJson = directory / "Invalid.json";
        if (!WriteFixture(arrayJson, R"([{"nested":{"BundleReference":{"Version":1}}}])") ||
            !WriteFixture(invalidJson, "{broken") ||
            AssetReferenceValidator::ProbeBundleDocument(arrayJson) != Probe::HasBundleReference ||
            AssetReferenceValidator::ProbeBundleDocument(invalidJson) != Probe::Unreadable)
            return false;
        if (!WriteFixture(arrayJson, R"([{"message":"ordinary"}])") ||
            AssetReferenceValidator::ProbeBundleDocument(arrayJson) != Probe::NoBundleReference)
            return false;
        const auto pakPath = directory / "Probe.bampak";
        Engine::PakWriter pakWriter;
        if (pakWriter.AddFile("Project://Array.json", arrayJson) != Engine::EResult::Success ||
            !WriteFixture(arrayJson, R"([{"nested":{"BundleReference":{"Version":1}}}])") ||
            pakWriter.WriteToFile(pakPath) != Engine::EResult::Success)
            return false;
        Engine::PakReader pakReader;
        std::vector<std::uint8_t> pakBytes;
        if (pakReader.Mount(pakPath) != Engine::EResult::Success ||
            pakReader.ReadEntry("Project://Array.json", pakBytes) != Engine::EResult::Success || pakBytes.empty())
            return false;
        const std::string_view packedText(reinterpret_cast<const char*>(pakBytes.data()), pakBytes.size());
        if (AssetReferenceValidator::ProbeBundleDocumentContents(arrayJson, packedText) != Probe::HasBundleReference)
            return false;
        const auto pakProbe = AssetReferenceValidator::ProbeBundlePak(pakReader);
        if (pakProbe.Result != Probe::HasBundleReference || pakProbe.Uri != "Project://Array.json")
            return false;
        pakReader.Unmount();
        pakWriter.Clear();
        if (!WriteFixture(arrayJson, R"([{"message":"ordinary"}])") ||
            pakWriter.AddFile("Project://Array.json", arrayJson) != Engine::EResult::Success ||
            pakWriter.AddFile("Project://Ignored.png", invalidJson) != Engine::EResult::Success ||
            pakWriter.WriteToFile(pakPath) != Engine::EResult::Success ||
            pakReader.Mount(pakPath) != Engine::EResult::Success ||
            AssetReferenceValidator::ProbeBundlePak(pakReader).Result != Probe::NoBundleReference)
            return false;
        pakReader.Unmount();
        pakWriter.Clear();
        if (pakWriter.AddFile("Project://Broken.json", invalidJson) != Engine::EResult::Success ||
            pakWriter.WriteToFile(pakPath) != Engine::EResult::Success ||
            pakReader.Mount(pakPath) != Engine::EResult::Success)
            return false;
        const auto invalidPak = AssetReferenceValidator::ProbeBundlePak(pakReader);
        if (invalidPak.Result != Probe::Unreadable || invalidPak.Uri != "Project://Broken.json")
            return false;
        pakReader.Unmount();
        pakWriter.Clear();
        if (pakWriter.AddFile("Project://Tree.bammodel", original / "Tree.bammodel") != Engine::EResult::Success ||
            pakWriter.WriteToFile(pakPath) != Engine::EResult::Success ||
            pakReader.Mount(pakPath) != Engine::EResult::Success)
            return false;
        const auto binaryPak = AssetReferenceValidator::ProbeBundlePak(pakReader);
        if (binaryPak.Result != Probe::HasBundleReference || binaryPak.Uri != "Project://Tree.bammodel")
            return false;
        pakReader.Unmount();
        if (!fs::remove(pakPath, error) || error || !fs::remove(arrayJson, error) || error ||
            !fs::remove(invalidJson, error) || error)
            return false;
        fs::copy(original, copied, fs::copy_options::recursive, error);
        if (error) return false;

        for (const auto& bundle : { original, copied })
        {
            for (const auto* name : { L"Tree.bammodel.json", L"Tree.bammodel" })
            {
                std::vector<fs::path> dependencies;
                bool hasBundle = false;
                if (!AssetReferenceValidator::ValidateBuildAsset(bundle / name, &dependencies, &hasBundle).empty() ||
                    !hasBundle || dependencies.size() != 2 ||
                    std::ranges::find(dependencies, fs::canonical(bundle / "Materials" / "Leaf.bammatinst.json")) == dependencies.end() ||
                    std::ranges::find(dependencies, fs::canonical(bundle / "Textures" / "Leaf.png")) == dependencies.end())
                    return false;
            }
        }
        const auto wholeMove = AssetReferenceValidator::AnalyzeBundleMove({ { original, directory / "Moved" } });
        if (!wholeMove.IsComplete || !wholeMove.References.empty())
            return false;
        const auto material = original / "Materials" / "Leaf.bammatinst.json";
        const auto materialMove = AssetReferenceValidator::AnalyzeBundleMove(
            { { material, material.parent_path() / "Renamed.bammatinst.json" } });
        if (!materialMove.IsComplete || materialMove.References.size() != 2 ||
            std::ranges::any_of(materialMove.References,
                [&](const auto& link) { return !Engine::PlatformPath::IsSamePath(link.Target, material); }))
            return false;
        const auto texture = original / "Textures" / "Leaf.png";
        const auto textureMove = AssetReferenceValidator::AnalyzeBundleMove(
            { { texture, texture.parent_path() / "Renamed.png" } });
        if (!textureMove.IsComplete || textureMove.References.size() != 1 ||
            !Engine::PlatformPath::IsSamePath(textureMove.References.front().Source, material) ||
            !Engine::PlatformPath::IsSamePath(textureMove.References.front().Target, texture))
            return false;
        {
            constexpr auto mountName = "BundleMoveOuterScope";
            if (!Engine::PlatformPath::RegisterContentMount({ mountName, assets.parent_path(), true, false }))
                return false;
            struct MountScope
            {
                ~MountScope() { Engine::PlatformPath::UnregisterContentMount("BundleMoveOuterScope"); }
            } mountScope;
            if (AssetReferenceValidator::AnalyzeBundleMove({ { original, directory / "Moved" } }).IsComplete)
                return false;
        }
        const auto moved = directory / "Moved";
        fs::rename(original, moved, error);
        if (error) return false;
        const auto undoMove = AssetReferenceValidator::AnalyzeBundleMove({ { moved, original } });
        if (!undoMove.IsComplete || !undoMove.References.empty())
            return false;
        const auto newDocument = directory / "Added.bammodel.json";
        if (!WriteFixture(newDocument,
            R"({"Texture":{"Null":false,"BundleReference":{"Version":1,"RootDepth":0,"RelativePath":"Moved/Textures/Leaf.png"}}})"))
            return false;
        const auto blockedUndo = AssetReferenceValidator::AnalyzeBundleMove({ { moved, original } });
        if (!blockedUndo.IsComplete || blockedUndo.References.size() != 1 ||
            !Engine::PlatformPath::IsSamePath(blockedUndo.References.front().Source, newDocument))
            return false;
        if (!fs::remove(newDocument, error) || error) return false;
        fs::rename(moved, original, error);
        if (error) return false;
        if (!fs::remove(copied / "Textures" / "Leaf.png", error) || error ||
            AssetReferenceValidator::ValidateBuildAsset(copied / "Tree.bammodel.json").empty())
            return false;
        if (AssetReferenceValidator::ProbeBundleDocument(copied / "Materials" / "Leaf.bammatinst.json") !=
            Probe::HasBundleReference)
            return false;
        if (AssetReferenceValidator::AnalyzeBundleMove({ { original, directory / "Moved" } }).IsComplete)
            return false;
        const auto empty = directory / "Empty";
        if (!fs::create_directory(empty, error) || error) return false;
        const auto emptyMove = AssetReferenceValidator::AnalyzeBundleMove({ { empty, directory / "RenamedEmpty" } });
        if (!emptyMove.IsComplete || !emptyMove.References.empty()) return false;
        if (!WriteFixture(original / "Tree.bammodel.json",
            R"({"Material":{"Null":false,"BundleReference":{"Version":1,"RootDepth":0,"RelativePath":"../outside.bammatinst.json"}}})") ||
            AssetReferenceValidator::ValidateBuildAsset(original / "Tree.bammodel.json").empty())
            return false;
        return true;
    }

    bool CheckReferenceTimings()
    {
        using enum Editor::AssetReferenceTimingKind;
        Editor::AssetReferenceTimings timings;
        Editor::AssetReferenceScanTiming scan;
        scan.Documents = 12;
        scan.ReadParseMs = 0.5;
        timings.Record(Automatic, 7, 1.0, &scan);
        timings.Record(MovePreparation, 8, 3.0);
        timings.Record(MoveRecheck, 8, 2.0);
        if (timings.LastFrame != 8 || timings.LastFrameMs != 5.0 || timings.PeakFrameMs != 5.0)
            return false;

        timings.Record(MovePreparation, 9, 1.0);
        const auto& preparation = timings.ByKind[static_cast<std::size_t>(MovePreparation)];
        if (preparation.Samples != 2 || preparation.LastMs != 1.0 || preparation.AverageMs() != 2.0 ||
            preparation.PeakMs != 3.0 || timings.LastFrameMs != 1.0 || timings.PeakFrameMs != 5.0)
            return false;

        timings.RecordBackground(MovePreparation, 15.0);
        if (preparation.Samples != 3 || preparation.LastMs != 15.0 || timings.LastFrame != 9 ||
            timings.LastFrameMs != 1.0 || timings.PeakFrameMs != 5.0)
            return false;

        timings.RecordBackground(DeleteImpact, 20.0);
        const auto& deletion = timings.ByKind[static_cast<std::size_t>(DeleteImpact)];
        if (deletion.Samples != 1 || deletion.LastMs != 20.0 || timings.LastFrame != 9 ||
            timings.LastFrameMs != 1.0 || timings.PeakFrameMs != 5.0)
            return false;

        const auto& latest = timings.LastScan;
        if (latest.Kind != Automatic || latest.Frame != 7 || latest.Documents != 12 || latest.ReadParseMs != 0.5)
            return false;

        timings = {};
        return timings.LastFrame == -1 && timings.PeakFrameMs == 0.0 && preparation.Samples == 0 &&
            deletion.Samples == 0 && latest.Frame == -1;
    }

    bool CheckReferenceRepair(const fs::path& assets)
    {
        using Editor::AssetReferenceValidator;
        const auto directory = assets / "ReferenceRepair";
        if (!fs::create_directory(directory))
            return false;
        const auto material = directory / "Material.bammat.json";
        const auto mesh = directory / "Mesh.bammesh.json";
        const auto first = directory / "A.bamscene.json";
        const auto second = directory / "B.bamscene.json";
        constexpr auto original = "\xEF\xBB\xBF" R"json({
            "Id":18446744073709551614,
            "Memo":"Assets/ReferenceRepair/Material",
            "First":{"AssetPath":"Assets/ReferenceRepair/Material","AssetKey":"Assets/ReferenceRepair/Material"},
            "Second":{"AssetPath":"Assets\\ReferenceRepair\\Mesh","AssetKey":"OriginalAlias"},
            "NullHandle":{"Null":true,"AssetPath":"Assets/ReferenceRepair/Material"},
            "Binding":{"Type":"Engine::GraphBindingComponent","Data":{"graphFile":"Assets/ReferenceRepair/Material"}}
        })json";
        constexpr auto other = R"json({"AssetPath":"Assets/ReferenceRepair/Material"})json";
        if (!WriteFixture(material, "{}") || !WriteFixture(mesh, "{}") ||
            !WriteFixture(first, original) || !WriteFixture(second, other))
            return false;

        auto issues = AssetReferenceValidator::ValidateFile(first);
        const auto otherIssues = AssetReferenceValidator::ValidateFile(second);
        issues.insert(issues.end(), otherIssues.begin(), otherIssues.end());
        if (std::ranges::count_if(issues, [](const auto& issue) { return issue.CanAutoFix; }) != 3)
            return false;

        // The second document can be read during preparation, but the writer cannot lock it.
        const HANDLE locked = CreateFileW(second.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL, nullptr);
        if (locked == INVALID_HANDLE_VALUE)
            return false;
        const auto lockedCount = AssetReferenceValidator::FixAllSafeIssues(issues);
        CloseHandle(locked);
        if (lockedCount != 0 || ReadFixture(first) != original || ReadFixture(second) != other)
            return false;

        if (AssetReferenceValidator::FixAllSafeIssues(issues) != 3)
            return false;
        const auto repaired = ReadFixture(first);
        if (!repaired.starts_with("\xEF\xBB\xBF") ||
            repaired.find(R"("Id":18446744073709551614)") == std::string::npos ||
            repaired.find(R"("Memo":"Assets/ReferenceRepair/Material")") == std::string::npos ||
            repaired.find(R"("graphFile":"Assets/ReferenceRepair/Material")") == std::string::npos ||
            repaired.find(R"("NullHandle":{"AssetPath":"Assets/ReferenceRepair/Material","Null":true})") == std::string::npos ||
            repaired.find(R"("First":{"AssetKey":"Project://ReferenceRepair/Material.bammat.json",)"
                R"("AssetPath":"Project://ReferenceRepair/Material.bammat.json"})") == std::string::npos ||
            repaired.find(R"("AssetKey":"OriginalAlias","AssetPath":"Project://ReferenceRepair/Mesh.bammesh.json")") == std::string::npos ||
            ReadFixture(second).find("Project://ReferenceRepair/Material.bammat.json") == std::string::npos)
            return false;

        // The old issue must never replace a matching string that is no longer a reference field.
        constexpr auto stale = R"json({"Memo":"Assets/ReferenceRepair/Material"})json";
        if (otherIssues.size() != 1 || !WriteFixture(second, stale) ||
            AssetReferenceValidator::FixIssue(otherIssues.front()) || ReadFixture(second) != stale)
            return false;

        if (!WriteFixture(directory / "Material.json", "{}") || !WriteFixture(second, other))
            return false;
        const auto ambiguous = AssetReferenceValidator::ValidateFile(second);
        if (ambiguous.size() != 1 || ambiguous.front().CanAutoFix ||
            AssetReferenceValidator::FixIssue(otherIssues.front()) || ReadFixture(second) != other)
            return false;

        if (!fs::remove(directory / "Material.json") || !AssetReferenceValidator::FixIssue(otherIssues.front()) ||
            ReadFixture(second).find("Project://ReferenceRepair/Material.bammat.json") == std::string::npos)
            return false;

        const auto outside = assets.parent_path() / "OutsideReferenceRepair.json";
        std::filesystem::path suggestion;
        return WriteFixture(outside, "{}") &&
            !AssetReferenceValidator::TryResolveFallbackPath(Engine::Unicode::WideToUtf8(outside.wstring()), suggestion);
    }

    bool CheckAssetIdReferenceResolution(const fs::path& assets)
    {
        using Issue = Editor::EAssetReferenceIssueType;
        using Lookup = Engine::AssetIdLookup;
        using Validator = Editor::AssetReferenceValidator;

        Fixture fixture{ assets / "AssetIdReferenceResolution" };
        const auto directory = fixture.Root;
        if (!fs::create_directory(directory))
            return false;

        const auto currentAsset = directory / "Current.png";
        const auto staleAsset = directory / "Old.png";
        const auto scene = directory / "IdScene.bamscene.json";
        const auto legacyScene = directory / "LegacyScene.bamscene.json";
        if (!WriteFixture(currentAsset, "current") || !WriteFixture(staleAsset, "stale"))
            return false;

        Engine::AssetId primaryId;
        Engine::AssetId otherId;
        Engine::AssetId missingId;
        if (!Engine::AssetId::TryParse("00000000-0000-0000-0000-000000000001", primaryId) ||
            !Engine::AssetId::TryParse("00000000-0000-0000-0000-000000000002", otherId) ||
            !Engine::AssetId::TryParse("00000000-0000-0000-0000-000000000003", missingId))
            return false;

        const auto currentUri = Engine::Unicode::WideToUtf8(Engine::PlatformPath::ToVirtualUri(currentAsset));
        const auto staleUri = Engine::Unicode::WideToUtf8(Engine::PlatformPath::ToVirtualUri(staleAsset));
        FixtureAssetIdResolver resolver;
        resolver.SetPath(primaryId, Lookup::Found, Engine::Utf8ToPath(currentUri).wstring());
        resolver.SetPath(otherId, Lookup::Found, Engine::Utf8ToPath(staleUri).wstring());
        resolver.MapUri(Engine::Utf8ToPath(currentUri).wstring(), primaryId);
        resolver.MapUri(Engine::Utf8ToPath(staleUri).wstring(), otherId);
        auto* const previousResolver = Engine::GetAssetIdResolver();
        Engine::SetAssetIdResolver(&resolver);
        struct ResolverScope
        {
            Engine::IAssetIdResolver* Previous;
            ~ResolverScope() { Engine::SetAssetIdResolver(Previous); }
        } resolverScope{ previousResolver };

        const auto writeIdScene = [&](std::string_view serializedId)
        {
            const auto text = std::string("{\"Scene\":{\"Entities\":[{\"Components\":[{\"Type\":\"Engine::TerrainComponent\",") +
                "\"Data\":{\"DataPath\":\"" + staleUri + "\"}}]}]},\"TerrainHandle\":{\"AssetKey\":\"" + staleUri +
                "\",\"AssetPath\":\"" + staleUri + "\",\"AssetId\":\"" + std::string(serializedId) +
                "\",\"Null\":false},\"AssetPathReferences\":[{\"EntityId\":\"entity\",\"Component\":\"Engine::TerrainComponent\","
                "\"Property\":\"DataPath\",\"AssetPath\":\"" + staleUri + "\",\"AssetId\":\"" +
                std::string(serializedId) + "\"}]}";
            return WriteFixture(scene, text);
        };
        const auto checkIssue = [&](std::string_view serializedId, Lookup result, Issue expected)
        {
            resolver.SetPath(missingId, result);
            if (!writeIdScene(serializedId))
                return false;
            std::vector<fs::path> dependencies;
            const auto issues = Validator::ValidateBuildScene(scene, &dependencies);
            return issues.size() == 2 &&
                std::ranges::all_of(issues, [expected](const auto& issue) { return issue.IssueType == expected; }) &&
                dependencies.empty();
        };

        resolver.SetPath(primaryId, Lookup::Found, Engine::Utf8ToPath(currentUri).wstring());
        if (!writeIdScene(primaryId.ToString()))
            return false;
        std::vector<fs::path> dependencies;
        if (!Validator::ValidateBuildScene(scene, &dependencies).empty() || dependencies.size() != 1 ||
            dependencies.front() != fs::canonical(currentAsset))
            return false;
        const auto scan = Validator::ScanProject();
        const auto relativeScene = Engine::PlatformPath::ToProjectRelative(scene);
        if (std::ranges::none_of(scan.References, [&](const auto& reference)
            { return reference.Source == fs::canonical(scene) && reference.Target == fs::canonical(currentAsset); }) ||
            std::ranges::any_of(scan.Issues, [&](const auto& issue) { return issue.SourceFile == relativeScene; }))
            return false;

        if (!checkIssue(missingId.ToString(), Lookup::NotFound, Issue::AssetIdNotFound) ||
            !checkIssue(missingId.ToString(), Lookup::Ambiguous, Issue::DuplicateAssetId) ||
            !checkIssue(missingId.ToString(), Lookup::NotReady, Issue::AssetIdIndexNotReady))
            return false;

        if (!writeIdScene("not-an-asset-id"))
            return false;
        const auto malformedIssues = Validator::ValidateBuildScene(scene);
        if (malformedIssues.size() != 2 ||
            !std::ranges::all_of(malformedIssues, [](const auto& issue)
                { return issue.IssueType == Issue::InvalidAssetId; }))
            return false;

        const auto legacyUri = Engine::Unicode::WideToUtf8(Engine::PlatformPath::ToVirtualUri(currentAsset));
        if (!WriteFixture(legacyScene, "{\"Scene\":{\"Texture\":{\"AssetPath\":\"" + legacyUri + "\"}}}") ||
            !Validator::ValidateBuildScene(legacyScene, &dependencies).empty() || dependencies.size() != 1 ||
            dependencies.front() != fs::canonical(currentAsset))
            return false;
        return true;
    }

    bool CheckLegacyReferenceMigrationPreview(const fs::path& assets)
    {
        using Kind = Editor::EAssetReferenceMigrationKind;
        using Status = Editor::EAssetReferenceMigrationStatus;
        using Lookup = Engine::AssetIdLookup;
        using Validator = Editor::AssetReferenceValidator;

        Fixture fixture{ assets / "LegacyReferenceMigrationPreview" };
        const auto directory = fixture.Root;
        if (!fs::create_directory(directory))
            return false;

        const auto currentAsset = directory / "Current.png";
        const auto noIdAsset = directory / "NoId.png";
        const auto ambiguousAsset = directory / "Ambiguous.png";
        const auto notReadyAsset = directory / "NotReady.png";
        const auto scene = directory / "LegacyScene.bamscene.json";
        const auto noIdDocument = directory / "NoId.json";
        const auto missingDocument = directory / "Missing.json";
        const auto mixedDocument = directory / "Mixed.bamscene.json";
        const auto prefabDocument = directory / "Mixed.bamprefab.json";
        const auto duplicateDocument = directory / "Duplicate.bamscene.json";
        const auto orphanDocument = directory / "Orphan.bamscene.json";
        const auto mismatchDocument = directory / "Mismatch.bamscene.json";
        const auto invalidMappingDocument = directory / "InvalidMapping.bamscene.json";
        const auto timelineDocument = directory / "Mixed.actiontimeline";
        const auto timelineBeveDocument = directory / "MixedTimeline.beve";
        const auto shaderDocument = directory / "MixedShader.json";
        const auto replayDocument = directory / "ReplayedShader.json";
        const auto freshDocument = directory / "FreshShader.json";
        const auto freshTimeline = directory / "FreshTimeline.json";
        const auto freshMaterial = directory / "FreshMaterial.json";
        const auto unresolvedDocument = directory / "UnresolvedShader.json";
        const auto duplicateJson = directory / "DuplicateKey.json";
        const auto nestedDuplicateJson = directory / "NestedDuplicateKey.json";
        const auto emptyTimelineMappings = directory / "EmptyTimelineMappings.json";
        const auto deepJson = directory / "DeepJson.json";
        const auto staleMappingDocument = directory / "StaleMappingShader.json";
        const auto wrongTimelineType = directory / "WrongType.actiontimeline";
        const auto binaryTimeline = directory / "Binary.actiontimeline";
        const auto upperTimeline = directory / "Upper.ACTIONTIMELINE";
        const auto materialDocument = directory / "MappedMaterial.json";
        const auto badTimelineDocument = directory / "BadTimeline.actiontimeline";
        const auto malformedTimelineDocument = directory / "MalformedTimeline.actiontimeline";
        const auto duplicateResourceDocument = directory / "DuplicateShader.json";
        const auto mismatchResourceDocument = directory / "MismatchShader.json";
        const auto invalidResourceDocument = directory / "InvalidShader.json";
        const auto unsupportedDocument = directory / "Unsupported.json";
        if (!WriteFixture(currentAsset, "current") || !WriteFixture(noIdAsset, "no-id") ||
            !WriteFixture(ambiguousAsset, "ambiguous") || !WriteFixture(notReadyAsset, "not-ready"))
            return false;

        Engine::AssetId currentId;
        Engine::AssetId ambiguousId;
        Engine::AssetId notReadyId;
        if (!Engine::AssetId::TryParse("00000000-0000-0000-0000-000000000011", currentId) ||
            !Engine::AssetId::TryParse("00000000-0000-0000-0000-000000000012", ambiguousId) ||
            !Engine::AssetId::TryParse("00000000-0000-0000-0000-000000000013", notReadyId))
            return false;

        const auto uriFor = [](const fs::path& path)
        {
            return Engine::Unicode::WideToUtf8(Engine::PlatformPath::ToVirtualUri(path));
        };
        const auto currentUri = uriFor(currentAsset);
        const auto noIdUri = uriFor(noIdAsset);
        const auto ambiguousUri = uriFor(ambiguousAsset);
        const auto notReadyUri = uriFor(notReadyAsset);
        const auto missingUri = uriFor(directory / "Missing.png");
        const auto sceneText = "{\"Scene\":{\"Entities\":[{\"Components\":[{\"Type\":\"Engine::TerrainComponent\","
            "\"Data\":{\"DataPath\":\"" + currentUri + "\"}}]}]},\"ResourceReferences\":[{\"AssetPath\":\"" +
            currentUri + "\",\"Null\":false}]}";
        const auto mixedText = "{\"Scene\":{\"Entities\":["
            "{\"Id\":1,\"Components\":[{\"Type\":\"Engine::TerrainComponent\",\"Data\":{\"DataPath\":\"" +
            currentUri + "\"}}]},{\"Id\":2,\"Components\":[{\"Type\":\"Engine::TerrainComponent\","
            "\"Data\":{\"DataPath\":\"" + currentUri + "\"}}]}],\"AssetPathReferences\":[{\"EntityId\":1,"
            "\"Component\":\"Engine.TerrainComponent\",\"Property\":\"DataPath\",\"AssetPath\":\"" + currentUri +
            "\",\"AssetId\":\"" + currentId.ToString() + "\"}]},\"Handles\":[{\"AssetPath\":\"" + currentUri +
            "\",\"AssetId\":\"" + currentId.ToString() + "\"},{\"AssetPath\":\"" + currentUri +
            "\"},{\"AssetPath\":\"" + currentUri + "\",\"AssetId\":\"invalid\"}]}";
        const auto mapping = [&](int entityId, const std::string& path)
        {
            return "{\"EntityId\":" + std::to_string(entityId) +
                ",\"Component\":\"Engine.TerrainComponent\",\"Property\":\"DataPath\",\"AssetPath\":\"" + path +
                "\",\"AssetId\":\"" + currentId.ToString() + "\"}";
        };
        const auto sceneWithMappings = [&](std::string_view root, const std::string& mappings)
        {
            return "{\"" + std::string(root) + "\":{\"Entities\":[{\"Id\":1,\"Components\":["
                "{\"Type\":\"Engine::TerrainComponent\",\"Data\":{\"DataPath\":\"" + currentUri +
                "\"}}]},{\"Id\":2,\"Components\":[{\"Type\":\"Engine::TerrainComponent\","
                "\"Data\":{\"DataPath\":\"" + currentUri + "\"}}]}],\"AssetPathReferences\":[" + mappings + "]}}";
        };
        const auto fieldMapping = [&](std::string_view field, const std::string& path)
        {
            return "{\"FieldPath\":\"" + std::string(field) + "\",\"AssetPath\":\"" + path +
                "\",\"AssetId\":\"" + currentId.ToString() + "\"}";
        };
        const auto resourceHeader = [](Engine::EResourceType type)
        {
            return "{\"AssetHeader\":{\"ResourceType\":" + std::to_string(static_cast<unsigned int>(type)) + "},";
        };
        const auto timelineFields = "\"m_ModelPath\":\"" + currentUri +
            "\",\"m_NotifyTracks\":[{\"Notifies\":[{\"SoundPath\":\"" + currentUri +
            "\"},{\"SoundPath\":\"" + currentUri + "\"}]}],";
        const auto timelineText = resourceHeader(Engine::EResourceType::ActionTimeline) + timelineFields +
            "\"AssetPathReferences\":[" + fieldMapping("m_NotifyTracks[0].Notifies[0].SoundPath", currentUri) + "]}";
        const auto shaderFields = "\"m_DxilPath\":\"" + currentUri + "\",\"m_SpirvPath\":\"" + currentUri + "\",";
        const auto shaderText = std::string("\xEF\xBB\xBF") + resourceHeader(Engine::EResourceType::Shader) +
            "\"Keep\":18446744073709551615," + shaderFields +
            "\"AssetPathReferences\":[" + fieldMapping("m_DxilPath", currentUri) + "]}";
        const auto freshText = resourceHeader(Engine::EResourceType::Shader) +
            "\"m_DxilPath\":\"" + currentUri + "\",\r\n\"Unknown\":{\"Text\":\"brace } and \\\"quote\\\"\","
            "\"Number\":-0.125e+12} \r\n}";
        const auto materialText = resourceHeader(Engine::EResourceType::Material) +
            "\"m_ShaderGraphPath\":\"" + currentUri + "\",\"AssetPathReferences\":[" +
            fieldMapping("m_ShaderGraphPath", currentUri) + "]}";
        glz::generic_u64 timelineValue;
        std::string timelineBeve;
        if (glz::read_json(timelineValue, timelineText) || glz::write_beve(timelineValue, timelineBeve))
            return false;
        if (!WriteFixture(scene, sceneText) ||
            !WriteFixture(noIdDocument, "{\"ResourceReferences\":[{\"AssetPath\":\"" + noIdUri +
                "\",\"Null\":false},{\"AssetPath\":\"" + ambiguousUri +
                "\",\"Null\":false},{\"AssetPath\":\"" + notReadyUri + "\",\"Null\":false}]}") ||
            !WriteFixture(missingDocument, "{\"Resource\":{\"AssetPath\":\"" + missingUri + "\"}}") ||
            !WriteFixture(mixedDocument, mixedText) ||
            !WriteFixture(prefabDocument, sceneWithMappings("Prefab", mapping(1, currentUri))) ||
            !WriteFixture(duplicateDocument, sceneWithMappings("Scene", mapping(1, currentUri) + "," + mapping(1, currentUri))) ||
            !WriteFixture(orphanDocument, sceneWithMappings("Scene", mapping(3, currentUri))) ||
            !WriteFixture(mismatchDocument, sceneWithMappings("Scene", mapping(1, noIdUri))) ||
            !WriteFixture(invalidMappingDocument, sceneWithMappings("Scene", "{\"EntityId\":1}")) ||
            !WriteFixture(timelineDocument, timelineText) || !WriteFixture(timelineBeveDocument, timelineBeve) ||
            !WriteFixture(shaderDocument, shaderText) ||
            !WriteFixture(materialDocument, materialText) ||
            !WriteFixture(badTimelineDocument, resourceHeader(Engine::EResourceType::ActionTimeline) + timelineFields +
                "\"AssetPathReferences\":[" + fieldMapping("m_NotifyTracks[0].Notifies[9].SoundPath", currentUri) + "]}") ||
            !WriteFixture(malformedTimelineDocument, resourceHeader(Engine::EResourceType::ActionTimeline) +
                "\"m_ModelPath\":\"" + currentUri + "\",\"m_NotifyTracks\":[{\"Notifies\":null}],"
                "\"AssetPathReferences\":[" + fieldMapping("m_ModelPath", currentUri) + "]}") ||
            !WriteFixture(duplicateResourceDocument, resourceHeader(Engine::EResourceType::Shader) + shaderFields +
                "\"AssetPathReferences\":[" + fieldMapping("m_DxilPath", currentUri) + "," +
                fieldMapping("m_DxilPath", currentUri) + "]}") ||
            !WriteFixture(mismatchResourceDocument, resourceHeader(Engine::EResourceType::Shader) + shaderFields +
                "\"AssetPathReferences\":[" + fieldMapping("m_DxilPath", noIdUri) + "]}") ||
            !WriteFixture(invalidResourceDocument, resourceHeader(Engine::EResourceType::Shader) + shaderFields +
                "\"AssetPathReferences\":[{\"FieldPath\":\"m_DxilPath\",\"AssetPath\":\"" + currentUri +
                "\",\"AssetId\":\"invalid\"}]}") ||
            !WriteFixture(freshDocument, freshText) ||
            !WriteFixture(freshTimeline, resourceHeader(Engine::EResourceType::ActionTimeline) + timelineFields +
                "\"Other\":1}") ||
            !WriteFixture(freshMaterial, resourceHeader(Engine::EResourceType::Material) +
                "\"m_ShaderGraphPath\":\"" + currentUri + "\"}") ||
            !WriteFixture(unresolvedDocument, resourceHeader(Engine::EResourceType::Shader) +
                "\"m_DxilPath\":\"" + currentUri + "\",\"m_SpirvPath\":\"" + noIdUri + "\"}") ||
            !WriteFixture(unsupportedDocument, resourceHeader(Engine::EResourceType::Unknown) +
                "\"AssetPathReferences\":[" + fieldMapping("Unknown", currentUri) + "]}"))
            return false;

        FixtureAssetIdResolver resolver;
        resolver.MapUri(Engine::Utf8ToPath(currentUri).wstring(), currentId);
        resolver.SetPath(currentId, Lookup::Found, Engine::Utf8ToPath(currentUri).wstring());
        resolver.MapUri(Engine::Utf8ToPath(ambiguousUri).wstring(), ambiguousId);
        resolver.SetPath(ambiguousId, Lookup::Ambiguous);
        resolver.MapUri(Engine::Utf8ToPath(notReadyUri).wstring(), notReadyId);
        resolver.SetPath(notReadyId, Lookup::NotReady);
        auto* const previousResolver = Engine::GetAssetIdResolver();
        Engine::SetAssetIdResolver(&resolver);
        struct ResolverScope
        {
            Engine::IAssetIdResolver* Previous;
            ~ResolverScope() { Engine::SetAssetIdResolver(Previous); }
        } resolverScope{ previousResolver };

        const auto originalScene = ReadFixture(scene);
        const auto originalMixed = ReadFixture(mixedDocument);
        const auto originalTimeline = ReadFixture(timelineDocument);
        const auto preview = Validator::PreviewLegacyReferenceMigration();
        const auto relativeScene = Engine::PlatformPath::ToProjectRelative(scene);
        const auto relativeMixed = Engine::PlatformPath::ToProjectRelative(mixedDocument);
        const auto hasItem = [&](const fs::path& source, const std::string& reference, Kind kind, Status status)
        {
            return std::ranges::any_of(preview.Items, [&](const auto& item)
            {
                return item.SourceFile == source && item.TargetReference == reference &&
                    item.Kind == kind && item.Status == status;
            });
        };
        const auto countMixed = [&](Kind kind, Status status)
        {
            return std::ranges::count_if(preview.Items, [&](const auto& item)
            {
                return item.SourceFile == relativeMixed && item.TargetReference == currentUri &&
                    item.Kind == kind && item.Status == status;
            });
        };
        const auto unverifiedDocument = [&](const fs::path& path)
        {
            const auto relative = Engine::PlatformPath::ToProjectRelative(path);
            return std::ranges::any_of(preview.Items, [&](const auto& item)
            {
                return item.SourceFile == relative && item.PropertyName == "AssetPathReferences" &&
                    item.Status == Status::UnverifiedDirectBinding;
            }) && std::ranges::none_of(preview.Items, [&](const auto& item)
            {
                return item.SourceFile == relative && item.Kind == Kind::DirectPath && item.Status == Status::Ready;
            });
        };
        const auto hasField = [&](const fs::path& path, std::string_view field)
        {
            const auto relative = Engine::PlatformPath::ToProjectRelative(path);
            return std::ranges::any_of(preview.Items, [&](const auto& item)
            {
                return item.SourceFile == relative && item.PropertyName == field &&
                    item.Kind == Kind::DirectPath && item.Status == Status::Ready;
            });
        };
        const auto noDirectItems = [&](const fs::path& path)
        {
            const auto relative = Engine::PlatformPath::ToProjectRelative(path);
            return std::ranges::none_of(preview.Items, [&](const auto& item)
            {
                return item.SourceFile == relative && item.Kind == Kind::DirectPath;
            });
        };
        using PlanResult = Editor::EResourcePathMigrationPlanResult;
        Editor::ResourcePathMigrationPlan proposal;
        const auto sceneReplay = directory / "Replayed.bamscene.json";
        const auto freshScene = directory / "Fresh.bamscene.json";
        const auto unresolvedScene = directory / "Unresolved.bamscene.json";
        const auto wrongSceneType = directory / "WrongSceneType.bamscene.json";
        const auto emptySceneMappings = directory / "EmptyMappings.bamscene.json";
        const auto invalidSceneField = directory / "InvalidField.bamscene.json";
        const auto duplicateSceneKey = directory / "DuplicateKey.bamscene.json";
        const auto sceneBody = [&](const std::string& path)
        {
            return "\"Entities\":[{\"Id\":42,\"Components\":[{\"Type\":\"Engine::TerrainComponent\","
                "\"Data\":{\"DataPath\":\"" + path + "\"}}]}]";
        };
        const auto freshSceneText = std::string("\xEF\xBB\xBF") + "{\"Scene\":{" + sceneBody(currentUri) +
            ",\"Keep\":18446744073709551615 \r\n},\"Unchanged\":{\"n\":-0.125e+12}}";
        if (!WriteFixture(freshScene, freshSceneText) ||
            !WriteFixture(unresolvedScene, "{\"Scene\":{" + sceneBody(missingUri) + "}}") ||
            !WriteFixture(wrongSceneType, sceneWithMappings("Prefab", mapping(1, currentUri))) ||
            !WriteFixture(invalidSceneField, "{\"Scene\":{\"Entities\":[{\"Id\":42,\"Components\":["
                "{\"Type\":\"Engine::TerrainComponent\",\"Data\":{\"DataPath\":42}}]}]}}") ||
            !WriteFixture(duplicateSceneKey, "{\"Scene\":{" + sceneBody(currentUri) +
                ",\"Ent\\u0069ties\":[]}}") ||
            !WriteFixture(emptySceneMappings, "{\"Scene\":{" + sceneBody(currentUri) +
                ",\"AssetPathReferences\":[ \r\n ]}}") ||
            Validator::PlanScenePathMigration(mixedDocument, proposal) != PlanResult::Planned ||
            proposal.References.size() != 1 ||
            proposal.References.front().PropertyName != "Entity[2].Engine.TerrainComponent.DataPath" ||
            proposal.References.front().AssetId != currentId.ToString() ||
            proposal.Edit.BeforeText != mixedText || ReadFixture(mixedDocument) != mixedText)
        {
            std::cerr << "Scene path migration proposal failed.\n";
            return false;
        }
        const auto sceneInsert = mixedText.find("]},\"Handles\"");
        const auto sceneAdded = proposal.Edit.AfterText.size() - mixedText.size();
        if (sceneInsert == std::string::npos || proposal.Edit.AfterText.size() <= mixedText.size() ||
            proposal.Edit.AfterText.substr(0, sceneInsert) != mixedText.substr(0, sceneInsert) ||
            proposal.Edit.AfterText.substr(sceneInsert + sceneAdded) != mixedText.substr(sceneInsert) ||
            !WriteFixture(sceneReplay, proposal.Edit.AfterText) ||
            Validator::PlanScenePathMigration(sceneReplay, proposal) != PlanResult::NoChanges ||
            Validator::PlanScenePathMigration(prefabDocument, proposal) != PlanResult::Planned ||
            proposal.References.size() != 1 ||
            proposal.References.front().PropertyName != "Entity[2].Engine.TerrainComponent.DataPath")
        {
            std::cerr << "Scene or prefab migration replay failed.\n";
            return false;
        }
        if (Validator::PlanScenePathMigration(freshScene, proposal) != PlanResult::Planned ||
            proposal.References.size() != 1 || proposal.Edit.BeforeText != freshSceneText ||
            ReadFixture(freshScene) != freshSceneText)
            return false;
        const auto freshSceneInsert = freshSceneText.find("},\"Unchanged\"");
        const auto freshSceneAdded = proposal.Edit.AfterText.size() - freshSceneText.size();
        if (freshSceneInsert == std::string::npos || proposal.Edit.AfterText.size() <= freshSceneText.size() ||
            proposal.Edit.AfterText.substr(0, freshSceneInsert) != freshSceneText.substr(0, freshSceneInsert) ||
            proposal.Edit.AfterText.substr(freshSceneInsert + freshSceneAdded) != freshSceneText.substr(freshSceneInsert) ||
            Validator::PlanScenePathMigration(emptySceneMappings, proposal) != PlanResult::Planned ||
            proposal.Edit.AfterText.find("[ \r\n {") == std::string::npos ||
            Validator::PlanScenePathMigration(unresolvedScene, proposal) != PlanResult::UnresolvedReferences ||
            proposal.References.size() != 1 || proposal.References.front().Status != Status::MissingTarget ||
            !proposal.Edit.AfterText.empty() ||
            Validator::PlanScenePathMigration(duplicateDocument, proposal) != PlanResult::InvalidMappings ||
            Validator::PlanScenePathMigration(orphanDocument, proposal) != PlanResult::InvalidMappings ||
            Validator::PlanScenePathMigration(mismatchDocument, proposal) != PlanResult::InvalidMappings ||
            Validator::PlanScenePathMigration(invalidMappingDocument, proposal) != PlanResult::InvalidMappings ||
            Validator::PlanScenePathMigration(invalidSceneField, proposal) != PlanResult::InvalidMappings ||
            Validator::PlanScenePathMigration(duplicateSceneKey, proposal) != PlanResult::AmbiguousJson ||
            Validator::PlanScenePathMigration(wrongSceneType, proposal) != PlanResult::UnsupportedDocument)
        {
            std::cerr << "Scene path migration safety checks failed.\n";
            return false;
        }
        resolver.SetPath(currentId, Lookup::Ambiguous);
        const auto sceneAmbiguous = Validator::PlanScenePathMigration(mixedDocument, proposal);
        resolver.SetPath(currentId, Lookup::Found, Engine::Utf8ToPath(currentUri).wstring());
        if (sceneAmbiguous != PlanResult::UnresolvedReferences || proposal.ExistingReferenceIssues.size() != 1 ||
            proposal.ExistingReferenceIssues.front().Status != Status::DuplicateAssetId ||
            !proposal.Edit.BeforeText.empty() || !proposal.Edit.AfterText.empty())
        {
            std::cerr << "Existing scene ID failure was not reported.\n";
            return false;
        }
        if (Validator::PlanResourcePathMigration(shaderDocument, proposal) != PlanResult::Planned ||
            proposal.References.size() != 1 || proposal.References.front().PropertyName != "m_SpirvPath" ||
            proposal.References.front().AssetId != currentId.ToString() || proposal.Edit.BeforeText != shaderText ||
            !proposal.Edit.AfterText.starts_with("\xEF\xBB\xBF") || ReadFixture(shaderDocument) != shaderText)
        {
            std::cerr << "Resource path migration proposal failed.\n";
            return false;
        }
        const auto insertPosition = shaderText.rfind("]}");
        const auto insertedLength = proposal.Edit.AfterText.size() - shaderText.size();
        if (insertPosition == std::string::npos || proposal.Edit.AfterText.size() <= shaderText.size() ||
            proposal.Edit.AfterText.substr(0, insertPosition) != shaderText.substr(0, insertPosition) ||
            proposal.Edit.AfterText.substr(insertPosition + insertedLength) != shaderText.substr(insertPosition))
        {
            std::cerr << "Existing mapping proposal changed original bytes.\n";
            return false;
        }
        glz::generic_u64 proposedDocument;
        const std::string_view proposedText(proposal.Edit.AfterText.data() + 3, proposal.Edit.AfterText.size() - 3);
        if (glz::read_json(proposedDocument, proposedText) || !proposedDocument.is_object())
            return false;
        const auto& proposedFields = proposedDocument.get_object();
        const auto keep = proposedFields.find("Keep");
        const auto mappings = proposedFields.find("AssetPathReferences");
        if (keep == proposedFields.end() || !keep->second.get_if<std::uint64_t>() ||
            *keep->second.get_if<std::uint64_t>() != UINT64_MAX || mappings == proposedFields.end())
            return false;
        const auto* entriesPtr = mappings->second.get_if<glz::generic_u64::array_t>();
        if (!entriesPtr || entriesPtr->size() != 2 || !WriteFixture(replayDocument, proposal.Edit.AfterText))
            return false;
        const auto& entries = *entriesPtr;
        if (!entries[0].is_object() || !entries[1].is_object() ||
            entries[0].get_object().at("FieldPath").get_string() != "m_DxilPath" ||
            entries[1].get_object().at("FieldPath").get_string() != "m_SpirvPath" ||
            entries[1].get_object().at("AssetPath").get_string() != currentUri ||
            entries[1].get_object().at("AssetId").get_string() != currentId.ToString())
            return false;
        Editor::ResourcePathMigrationPlan replay;
        if (!WriteFixture(duplicateJson, resourceHeader(Engine::EResourceType::Shader) +
                "\"m_DxilPath\":\"" + currentUri + "\",\"m_\\u0044xilPath\":\"" + currentUri + "\"}") ||
            !WriteFixture(nestedDuplicateJson, resourceHeader(Engine::EResourceType::Shader) +
                "\"m_DxilPath\":\"" + currentUri + "\",\"Unknown\":{\"a\":1,\"\\u0061\":2}}") ||
            !WriteFixture(emptyTimelineMappings, resourceHeader(Engine::EResourceType::ActionTimeline) +
                "\"m_ModelPath\":\"" + currentUri + "\",\"AssetPathReferences\":[ \r\n ]}") ||
            !WriteFixture(wrongTimelineType, shaderText) || !WriteFixture(binaryTimeline, timelineBeve) ||
            !WriteFixture(upperTimeline, timelineText) ||
            !WriteFixture(deepJson, resourceHeader(Engine::EResourceType::Shader) +
                "\"m_DxilPath\":\"" + currentUri + "\",\"Unknown\":" +
                std::string(129, '[') + "0" + std::string(129, ']') + "}") ||
            Validator::PlanResourcePathMigration(duplicateJson, replay) != PlanResult::AmbiguousJson ||
            Validator::PlanResourcePathMigration(nestedDuplicateJson, replay) != PlanResult::AmbiguousJson ||
            Validator::PlanResourcePathMigration(deepJson, replay) != PlanResult::AmbiguousJson ||
            !replay.Edit.BeforeText.empty() || !replay.Edit.AfterText.empty())
        {
            std::cerr << "Ambiguous or deeply nested JSON was not rejected.\n";
            return false;
        }
        if (Validator::PlanResourcePathMigration(replayDocument, replay) != PlanResult::NoChanges ||
            Validator::PlanResourcePathMigration(materialDocument, replay) != PlanResult::NoChanges ||
            Validator::PlanResourcePathMigration(unresolvedDocument, replay) != PlanResult::UnresolvedReferences ||
            replay.References.size() != 2 || !replay.Edit.BeforeText.empty() || !replay.Edit.AfterText.empty() ||
            Validator::PlanResourcePathMigration(duplicateResourceDocument, replay) != PlanResult::InvalidMappings ||
            Validator::PlanResourcePathMigration(mismatchResourceDocument, replay) != PlanResult::InvalidMappings ||
            Validator::PlanResourcePathMigration(invalidResourceDocument, replay) != PlanResult::InvalidMappings ||
            Validator::PlanResourcePathMigration(badTimelineDocument, replay) != PlanResult::InvalidMappings ||
            Validator::PlanResourcePathMigration(malformedTimelineDocument, replay) != PlanResult::InvalidMappings ||
            Validator::PlanResourcePathMigration(wrongTimelineType, replay) != PlanResult::UnsupportedDocument ||
            Validator::PlanResourcePathMigration(binaryTimeline, replay) != PlanResult::UnreadableDocument ||
            Validator::PlanResourcePathMigration(timelineBeveDocument, replay) != PlanResult::UnsupportedDocument)
        {
            std::cerr << "Resource path migration safety checks failed.\n";
            return false;
        }
        if (Validator::PlanResourcePathMigration(timelineDocument, replay) != PlanResult::Planned ||
            replay.References.size() != 2 || !replay.ExistingReferenceIssues.empty() ||
            !std::ranges::any_of(replay.References, [](const auto& item) { return item.PropertyName == "m_ModelPath"; }) ||
            !std::ranges::any_of(replay.References, [](const auto& item)
                { return item.PropertyName == "m_NotifyTracks[0].Notifies[1].SoundPath"; }) ||
            replay.Edit.BeforeText != timelineText || ReadFixture(timelineDocument) != timelineText)
        {
            std::cerr << "Action timeline migration proposal failed.\n";
            return false;
        }
        const auto timelineInsert = timelineText.rfind("]}");
        const auto timelineAdded = replay.Edit.AfterText.size() - timelineText.size();
        if (timelineInsert == std::string::npos || replay.Edit.AfterText.size() <= timelineText.size() ||
            replay.Edit.AfterText.substr(0, timelineInsert) != timelineText.substr(0, timelineInsert) ||
            replay.Edit.AfterText.substr(timelineInsert + timelineAdded) != timelineText.substr(timelineInsert) ||
            Validator::PlanResourcePathMigration(upperTimeline, replay) != PlanResult::Planned ||
            replay.References.size() != 2)
        {
            std::cerr << "Action timeline proposal did not preserve source bytes or uppercase extension.\n";
            return false;
        }
        if (Validator::PlanResourcePathMigration(freshTimeline, replay) != PlanResult::Planned ||
            replay.References.size() != 3 ||
            Validator::PlanResourcePathMigration(freshMaterial, replay) != PlanResult::Planned ||
            replay.References.size() != 1 || replay.References.front().PropertyName != "m_ShaderGraphPath")
            return false;
        if (Validator::PlanResourcePathMigration(emptyTimelineMappings, replay) != PlanResult::Planned ||
            replay.References.size() != 1 || replay.Edit.AfterText.find("[ \r\n {") == std::string::npos)
        {
            std::cerr << "Empty timeline mapping proposal failed.\n";
            return false;
        }
        if (Validator::PlanResourcePathMigration(freshDocument, replay) != PlanResult::Planned ||
            replay.References.size() != 1 || replay.References.front().PropertyName != "m_DxilPath" ||
            ReadFixture(freshDocument) != replay.Edit.BeforeText)
            return false;
        const auto rootEnd = freshText.rfind('}');
        const auto rootInserted = replay.Edit.AfterText.size() - freshText.size();
        if (rootEnd == std::string::npos || replay.Edit.AfterText.size() <= freshText.size() ||
            replay.Edit.AfterText.substr(0, rootEnd) != freshText.substr(0, rootEnd) ||
            replay.Edit.AfterText.substr(rootEnd + rootInserted) != freshText.substr(rootEnd))
        {
            std::cerr << "New mapping proposal changed original bytes.\n";
            return false;
        }
        const auto snapshot = replay.Edit;
        if (!Validator::ValidateMoveReferences({ snapshot }, true) || !WriteFixture(freshDocument, "{}") ||
            Validator::ValidateMoveReferences({ snapshot }, true))
            return false;
        resolver.SetPath(currentId, Lookup::Ambiguous);
        const auto ambiguousPlan = Validator::PlanResourcePathMigration(shaderDocument, replay);
        resolver.SetPath(currentId, Lookup::Found, Engine::Utf8ToPath(currentUri).wstring());
        if (ambiguousPlan != PlanResult::UnresolvedReferences || replay.References.size() != 1 ||
            replay.References.front().Status != Status::DuplicateAssetId || !replay.Edit.AfterText.empty() ||
            ReadFixture(shaderDocument) != shaderText)
            return false;
        const auto checkExistingIssue = [&](const fs::path& path, Status status, std::string_view property)
        {
            Editor::ResourcePathMigrationPlan result;
            const auto before = ReadFixture(path);
            return Validator::PlanResourcePathMigration(path, result) == PlanResult::UnresolvedReferences &&
                result.ExistingReferenceIssues.size() == 1 &&
                result.ExistingReferenceIssues.front().Status == status &&
                result.ExistingReferenceIssues.front().PropertyName == property &&
                result.ExistingReferenceIssues.front().AssetId == currentId.ToString() &&
                result.Edit.BeforeText.empty() && result.Edit.AfterText.empty() && ReadFixture(path) == before;
        };
        for (const auto& [lookup, status] : {
            std::pair{ Lookup::NotFound, Status::AssetIdNotFound },
            std::pair{ Lookup::Ambiguous, Status::DuplicateAssetId },
            std::pair{ Lookup::NotReady, Status::AssetIdIndexNotReady } })
        {
            resolver.SetPath(currentId, lookup);
            if (!checkExistingIssue(shaderDocument, status, "m_DxilPath") ||
                !checkExistingIssue(materialDocument, status, "m_ShaderGraphPath"))
            {
                std::cerr << "Existing ID lookup failure was not reported.\n";
                return false;
            }
        }
        Engine::SetAssetIdResolver(nullptr);
        const bool noResolverRejected = checkExistingIssue(shaderDocument, Status::AssetIdIndexNotReady, "m_DxilPath");
        Engine::SetAssetIdResolver(&resolver);
        if (!noResolverRejected) return false;
        const auto currentWide = Engine::Utf8ToPath(currentUri).wstring();
        resolver.SetPath(currentId, Lookup::Found, currentWide);
        resolver.UnmapUri(currentWide);
        if (!checkExistingIssue(shaderDocument, Status::MissingAssetId, "m_DxilPath")) return false;
        resolver.MapUri(currentWide, ambiguousId);
        resolver.SetPath(ambiguousId, Lookup::Found, currentWide);
        if (!checkExistingIssue(shaderDocument, Status::IdentityPathMismatch, "m_DxilPath")) return false;
        resolver.MapUri(currentWide, currentId);
        resolver.SetPath(currentId, Lookup::Found, Engine::Utf8ToPath(missingUri).wstring());
        if (!checkExistingIssue(materialDocument, Status::AssetIdNotFound, "m_ShaderGraphPath")) return false;
        resolver.SetPath(currentId, Lookup::Found, L"Engine://builtin.png");
        if (!checkExistingIssue(shaderDocument, Status::OutsideProjectRoot, "m_DxilPath")) return false;
        resolver.SetPath(currentId, Lookup::Found, currentWide);
        resolver.MapUri(Engine::Utf8ToPath(noIdUri).wstring(), ambiguousId);
        if (!WriteFixture(staleMappingDocument, resourceHeader(Engine::EResourceType::Shader) +
                "\"m_DxilPath\":\"" + noIdUri + "\",\"m_SpirvPath\":\"" + currentUri +
                "\",\"AssetPathReferences\":[" + fieldMapping("m_DxilPath", noIdUri) + "]}") ||
            Validator::PlanResourcePathMigration(staleMappingDocument, replay) != PlanResult::Planned ||
            replay.References.size() != 1 || replay.References.front().PropertyName != "m_SpirvPath" ||
            !replay.ExistingReferenceIssues.empty() ||
            !WriteFixture(staleMappingDocument, resourceHeader(Engine::EResourceType::Shader) +
                "\"m_DxilPath\":\"" + missingUri + "\",\"m_SpirvPath\":\"" + currentUri +
                "\",\"AssetPathReferences\":[" + fieldMapping("m_DxilPath", missingUri) + "]}") ||
            Validator::PlanResourcePathMigration(staleMappingDocument, replay) != PlanResult::Planned ||
            replay.References.size() != 1 || !replay.ExistingReferenceIssues.empty())
        {
            std::cerr << "Stale existing ID hint blocked a valid proposal.\n";
            return false;
        }
        return preview.IsComplete &&
            hasItem(relativeScene, currentUri, Kind::DirectPath, Status::Ready) &&
            hasItem(relativeScene, currentUri, Kind::Handle, Status::Ready) &&
            hasItem(Engine::PlatformPath::ToProjectRelative(noIdDocument), noIdUri, Kind::Handle,
                Status::MissingAssetId) &&
            hasItem(Engine::PlatformPath::ToProjectRelative(missingDocument), missingUri, Kind::Handle,
                Status::MissingTarget) &&
            hasItem(Engine::PlatformPath::ToProjectRelative(noIdDocument), ambiguousUri, Kind::Handle,
                Status::DuplicateAssetId) &&
            hasItem(Engine::PlatformPath::ToProjectRelative(noIdDocument), notReadyUri, Kind::Handle,
                Status::AssetIdIndexNotReady) &&
            countMixed(Kind::Handle, Status::Ready) == 1 &&
            countMixed(Kind::Handle, Status::InvalidSerializedAssetId) == 1 &&
            countMixed(Kind::DirectPath, Status::Ready) == 1 &&
            std::ranges::any_of(preview.Items, [&](const auto& item)
            {
                return item.SourceFile == relativeMixed && item.Kind == Kind::DirectPath &&
                    item.Status == Status::Ready && item.PropertyName == "Entity[2].Engine.TerrainComponent.DataPath";
            }) &&
            hasItem(Engine::PlatformPath::ToProjectRelative(prefabDocument), currentUri, Kind::DirectPath, Status::Ready) &&
            unverifiedDocument(duplicateDocument) && unverifiedDocument(orphanDocument) &&
            unverifiedDocument(mismatchDocument) && unverifiedDocument(invalidMappingDocument) &&
            hasField(timelineDocument, "m_ModelPath") &&
            hasField(timelineDocument, "m_NotifyTracks[0].Notifies[1].SoundPath") &&
            !hasField(timelineDocument, "m_NotifyTracks[0].Notifies[0].SoundPath") &&
            hasField(timelineBeveDocument, "m_ModelPath") &&
            hasField(timelineBeveDocument, "m_NotifyTracks[0].Notifies[1].SoundPath") &&
            !hasField(timelineBeveDocument, "m_NotifyTracks[0].Notifies[0].SoundPath") &&
            hasField(shaderDocument, "m_SpirvPath") && !hasField(shaderDocument, "m_DxilPath") &&
            noDirectItems(materialDocument) && unverifiedDocument(badTimelineDocument) &&
            unverifiedDocument(malformedTimelineDocument) && unverifiedDocument(duplicateResourceDocument) &&
            unverifiedDocument(mismatchResourceDocument) && unverifiedDocument(invalidResourceDocument) &&
            unverifiedDocument(unsupportedDocument) &&
            ReadFixture(scene) == originalScene && ReadFixture(mixedDocument) == originalMixed &&
            ReadFixture(timelineDocument) == originalTimeline && ReadFixture(timelineBeveDocument) == timelineBeve;
    }

    bool CheckResourceMigrationLoaderRoundTrip(const fs::path& assets)
    {
        using Validator = Editor::AssetReferenceValidator;
        using PlanResult = Editor::EResourcePathMigrationPlanResult;
        using Lookup = Engine::AssetIdLookup;
        Fixture fixture{ assets / "MigrationLoaderRoundTrip" };
        if (!fs::create_directory(fixture.Root)) return false;
        const auto fail = [](const char* message)
        {
            std::cerr << "Migration loader round trip: " << message << '\n';
            return false;
        };
        const std::array<fs::path, 4> oldFiles = {
            fixture.Root / "old.bammodel.json", fixture.Root / "old.wav",
            fixture.Root / "old.bamgraph.json", fixture.Root / "old.cso"
        };
        const std::array<fs::path, 4> newFiles = {
            fixture.Root / "new.bammodel.json", fixture.Root / "new.wav",
            fixture.Root / "new.bamgraph.json", fixture.Root / "new.cso"
        };
        const std::array<const char*, 4> idTexts = {
            "00000000-0000-0000-0000-000000000101", "00000000-0000-0000-0000-000000000102",
            "00000000-0000-0000-0000-000000000103", "00000000-0000-0000-0000-000000000104"
        };
        std::array<Engine::AssetId, 4> ids;
        std::array<std::wstring, 4> oldUris, newUris;
        FixtureAssetIdResolver resolver;
        Engine::AssetId replacementId;
        if (!Engine::AssetId::TryParse("00000000-0000-0000-0000-000000000105", replacementId))
            return fail("replacement ID");
        for (size_t index = 0; index < ids.size(); ++index)
        {
            if (!Engine::AssetId::TryParse(idTexts[index], ids[index]) ||
                !WriteFixture(oldFiles[index], "{}") || !WriteFixture(newFiles[index], "{}"))
                return fail("target fixtures");
            oldUris[index] = Engine::PlatformPath::ToVirtualUri(oldFiles[index]);
            newUris[index] = Engine::PlatformPath::ToVirtualUri(newFiles[index]);
            resolver.MapUri(oldUris[index], ids[index]);
            resolver.MapUri(newUris[index], ids[index]);
            resolver.SetPath(ids[index], Lookup::Found, oldUris[index]);
        }
        struct ResolverScope
        {
            Engine::IAssetIdResolver* Previous = Engine::GetAssetIdResolver();
            ~ResolverScope() { Engine::SetAssetIdResolver(Previous); }
        } resolverScope;
        Engine::SetAssetIdResolver(nullptr);
        const auto release = [](Engine::Resource* resource)
        {
            if (resource) { resource->Free(); delete resource; }
        };
        using ResourcePtr = std::unique_ptr<Engine::Resource, decltype(release)>;

        Engine::ActionTimelineCreateDesc timelineDesc;
        timelineDesc.ModelPath = Engine::Unicode::WideToUtf8(oldUris[0]);
        timelineDesc.Duration = 3.25f;
        Engine::TimelineNotifyTrack track;
        track.TrackName = "Migration track";
        Engine::AnimNotifyData notify;
        notify.Name = "Migration notify";
        notify.TriggerTime = 0.75f;
        notify.SoundPath = Engine::Unicode::WideToUtf8(oldUris[1]);
        notify.VFXPath = notify.SoundPath;
        notify.ParticleEffectPath = notify.SoundPath;
        notify.MeshParticleEffectPath = notify.SoundPath;
        track.Notifies.push_back(notify);
        timelineDesc.NotifyTracks.push_back(track);
        ResourcePtr timeline(Engine::ActionTimelineAsset::Create(&timelineDesc), release);
        ResourcePtr material(Engine::Material::CreateEmpty(), release);
        ShaderDesc shaderDesc{};
        shaderDesc.Key = L"migration-loader-test";
        shaderDesc.Path = L"migration-loader-test.bamshader.json";
        shaderDesc.shaderType = EShaderType::Fragment;
        shaderDesc.dxilPath = oldUris[3];
        shaderDesc.spirvPath = oldUris[3];
        shaderDesc.wgslPath = oldUris[3];
        ResourcePtr shader(Engine::Shader::Create(&shaderDesc), release);
        if (!timeline || !material || !shader) return fail("resource creation");
        static_cast<Engine::Material*>(material.get())->SetShaderGraphPath(Engine::Unicode::WideToUtf8(oldUris[2]));

        const std::array<fs::path, 3> documents = {
            fixture.Root / "timeline.actiontimeline", fixture.Root / "material.bammat.json",
            fixture.Root / "shader.bamshader.json"
        };
        const std::array<Engine::Resource*, 3> resources = { timeline.get(), material.get(), shader.get() };
        for (size_t index = 0; index < resources.size(); ++index)
        {
            archive::JsonArchive writer;
            std::string text;
            if (!resources[index]->WriteArchive(writer) || !writer.Encode(text) ||
                text.find("AssetPathReferences") != std::string::npos || !WriteFixture(documents[index], text))
                return fail("legacy archive creation");
        }
        Engine::SetAssetIdResolver(&resolver);
        std::array<Editor::ResourcePathMigrationPlan, 3> proposals;
        const std::array<size_t, 3> expectedReferences = { 5, 1, 3 };
        for (size_t index = 0; index < documents.size(); ++index)
        {
            if (Validator::PlanResourcePathMigration(documents[index], proposals[index]) != PlanResult::Planned ||
                proposals[index].References.size() != expectedReferences[index] ||
                ReadFixture(documents[index]) != proposals[index].Edit.BeforeText)
                return fail("proposal generation");
        }
        ResourcePtr legacyTimeline(Engine::ActionTimelineAsset::CreateEmpty(), release);
        ResourcePtr legacyMaterial(Engine::Material::CreateEmpty(), release);
        ResourcePtr legacyShader(Engine::Shader::CreateEmpty(), release);
        const std::array<Engine::Resource*, 3> legacy = {
            legacyTimeline.get(), legacyMaterial.get(), legacyShader.get()
        };
        for (size_t index = 0; index < legacy.size(); ++index)
        {
            archive::JsonArchive reader;
            if (!reader.Decode(proposals[index].Edit.BeforeText) || !legacy[index]->ReadArchive(reader))
                return fail("legacy archive read");
        }
        const auto* originalTimeline = static_cast<Engine::ActionTimelineAsset*>(legacyTimeline.get());
        if (originalTimeline->GetModelPath() != Engine::Unicode::WideToUtf8(oldUris[0]) ||
            originalTimeline->GetNotifyTracks().size() != 1 ||
            originalTimeline->GetNotifyTracks()[0].Notifies.size() != 1 ||
            originalTimeline->GetNotifyTracks()[0].Notifies[0].SoundPath != Engine::Unicode::WideToUtf8(oldUris[1]) ||
            static_cast<Engine::Material*>(legacyMaterial.get())->GetShaderGraphPath() !=
                Engine::Unicode::WideToUtf8(oldUris[2]) ||
            static_cast<Engine::Shader*>(legacyShader.get())->GetDxilPath() != oldUris[3])
            return fail("legacy fields");
        for (size_t index = 0; index < ids.size(); ++index)
        {
            resolver.MapUri(oldUris[index], replacementId);
            resolver.SetPath(ids[index], Lookup::Found, newUris[index]);
        }

        ResourcePtr loadedTimeline(Engine::ActionTimelineAsset::CreateEmpty(), release);
        ResourcePtr loadedMaterial(Engine::Material::CreateEmpty(), release);
        ResourcePtr loadedShader(Engine::Shader::CreateEmpty(), release);
        const std::array<Engine::Resource*, 3> loaded = {
            loadedTimeline.get(), loadedMaterial.get(), loadedShader.get()
        };
        for (size_t index = 0; index < loaded.size(); ++index)
        {
            archive::JsonArchive reader;
            if (!reader.Decode(proposals[index].Edit.AfterText) || !loaded[index]->ReadArchive(reader))
                return fail("proposed archive read");
        }
        const auto* restoredTimeline = static_cast<Engine::ActionTimelineAsset*>(loadedTimeline.get());
        if (restoredTimeline->GetModelPath() != Engine::Unicode::WideToUtf8(newUris[0]) ||
            restoredTimeline->GetDuration() != 3.25f || restoredTimeline->GetNotifyTracks().size() != 1 ||
            restoredTimeline->GetNotifyTracks()[0].TrackName != "Migration track" ||
            restoredTimeline->GetNotifyTracks()[0].Notifies.size() != 1)
            return fail("timeline fields");
        const auto& restoredNotify = restoredTimeline->GetNotifyTracks()[0].Notifies[0];
        const auto newSound = Engine::Unicode::WideToUtf8(newUris[1]);
        if (restoredNotify.Name != "Migration notify" || restoredNotify.TriggerTime != 0.75f ||
            restoredNotify.SoundPath != newSound || restoredNotify.VFXPath != newSound ||
            restoredNotify.ParticleEffectPath != newSound || restoredNotify.MeshParticleEffectPath != newSound)
            return fail("timeline notify fields");
        const auto proposedTimeline = fixture.Root / "proposed.actiontimeline";
        ResourcePtr fileTimeline(Engine::ActionTimelineAsset::CreateEmpty(), release);
        auto* fileTimelineAsset = static_cast<Engine::ActionTimelineAsset*>(fileTimeline.get());
        if (!WriteFixture(proposedTimeline, proposals[0].Edit.AfterText) ||
            !fileTimelineAsset->LoadFromFile(Engine::Unicode::WideToUtf8(proposedTimeline.wstring())) ||
            fileTimelineAsset->GetModelPath() != Engine::Unicode::WideToUtf8(newUris[0]) ||
            fileTimelineAsset->GetNotifyTracks().size() != 1 ||
            fileTimelineAsset->GetNotifyTracks()[0].Notifies.size() != 1 ||
            fileTimelineAsset->GetNotifyTracks()[0].Notifies[0].SoundPath != newSound)
            return fail("timeline file load");
        Editor::ResourcePathMigrationPlan repeatedTimeline;
        if (Validator::PlanResourcePathMigration(proposedTimeline, repeatedTimeline) != PlanResult::NoChanges)
            return fail("timeline proposal replay");
        if (static_cast<Engine::Material*>(loadedMaterial.get())->GetShaderGraphPath() !=
            Engine::Unicode::WideToUtf8(newUris[2]))
            return fail("material graph path");
        const auto* restoredShader = static_cast<Engine::Shader*>(loadedShader.get());
        const auto newShaderPath = Engine::PlatformPath::ResolveUri(newUris[3]).wstring();
        if (restoredShader->GetDxilPath() != newShaderPath || restoredShader->GetSpirvPath() != newShaderPath ||
            restoredShader->GetWgslPath() != newShaderPath)
            return fail("shader binary paths");

        resolver.SetPath(ids[2], Lookup::Ambiguous);
        archive::JsonArchive rejected;
        if (!rejected.Decode(proposals[1].Edit.AfterText) || loadedMaterial->ReadArchive(rejected) ||
            static_cast<Engine::Material*>(loadedMaterial.get())->GetShaderGraphPath() !=
                Engine::Unicode::WideToUtf8(newUris[2]))
            return fail("ambiguous material ID");
        resolver.SetPath(ids[0], Lookup::NotFound);
        archive::JsonArchive rejectedTimeline;
        if (!rejectedTimeline.Decode(proposals[0].Edit.AfterText) || loadedTimeline->ReadArchive(rejectedTimeline) ||
            restoredTimeline->GetModelPath() != Engine::Unicode::WideToUtf8(newUris[0]))
            return fail("missing timeline ID");
        resolver.SetPath(ids[3], Lookup::Ambiguous);
        archive::JsonArchive rejectedShader;
        if (!rejectedShader.Decode(proposals[2].Edit.AfterText) || loadedShader->ReadArchive(rejectedShader) ||
            restoredShader->GetDxilPath() != newShaderPath)
            return fail("ambiguous shader ID");
        for (size_t index = 0; index < documents.size(); ++index)
            if (ReadFixture(documents[index]) != proposals[index].Edit.BeforeText)
                return fail("source document changed");
        return true;
    }

    bool CheckSceneMigrationLoaderRoundTrip(const fs::path& assets)
    {
        using Validator = Editor::AssetReferenceValidator;
        using PlanResult = Editor::EResourcePathMigrationPlanResult;
        using Lookup = Engine::AssetIdLookup;
        Fixture fixture{ assets / "SceneMigrationLoaderRoundTrip" };
        if (!fs::create_directory(fixture.Root)) return false;
        const auto oldFile = fixture.Root / "old.bamgraph.json";
        const auto newFile = fixture.Root / "new.bamgraph.json";
        if (!WriteFixture(oldFile, "{}") || !WriteFixture(newFile, "{}")) return false;
        const auto oldUri = Engine::PlatformPath::ToVirtualUri(oldFile);
        const auto newUri = Engine::PlatformPath::ToVirtualUri(newFile);
        Engine::AssetId id, replacement;
        if (!Engine::AssetId::TryParse("00000000-0000-0000-0000-000000000201", id) ||
            !Engine::AssetId::TryParse("00000000-0000-0000-0000-000000000202", replacement))
            return false;
        FixtureAssetIdResolver resolver;
        resolver.MapUri(oldUri, id);
        resolver.MapUri(newUri, id);
        resolver.SetPath(id, Lookup::Found, oldUri);
        struct ResolverScope
        {
            Engine::IAssetIdResolver* Previous = Engine::GetAssetIdResolver();
            ~ResolverScope() { Engine::SetAssetIdResolver(Previous); }
        } resolverScope;
        Engine::SetAssetIdResolver(nullptr);
        const auto release = [](Engine::Scene* scene) { if (scene) scene->Release(); };
        using ScenePtr = std::unique_ptr<Engine::Scene, decltype(release)>;
        ScenePtr source(Engine::Scene::Create(), release);
        if (!source) return false;
        auto& root = source->CreateEntity();
        source->GetRegistry().emplace<Engine::GraphBindingComponent>(root.GetEntityHandle()).graphFile = oldUri;

        archive::JsonArchive sceneWriter, prefabWriter;
        std::string sceneText, prefabText;
        if (!source->WriteArchive(sceneWriter) || !sceneWriter.Encode(sceneText) ||
            !source->WritePrefabArchive(prefabWriter, root) || !prefabWriter.Encode(prefabText) ||
            sceneText.find("AssetPathReferences") != std::string::npos ||
            prefabText.find("AssetPathReferences") != std::string::npos)
            return false;
        const auto sceneFile = fixture.Root / "source.bamscene.json";
        const auto prefabFile = fixture.Root / "source.bamprefab.json";
        if (!WriteFixture(sceneFile, sceneText) || !WriteFixture(prefabFile, prefabText)) return false;
        Engine::SetAssetIdResolver(&resolver);
        Editor::ResourcePathMigrationPlan scenePlan, prefabPlan;
        if (Validator::PlanScenePathMigration(sceneFile, scenePlan) != PlanResult::Planned ||
            Validator::PlanScenePathMigration(prefabFile, prefabPlan) != PlanResult::Planned ||
            scenePlan.References.size() != 1 || prefabPlan.References.size() != 1)
            return false;
        resolver.MapUri(oldUri, replacement);
        resolver.SetPath(id, Lookup::Found, newUri);
        archive::JsonArchive sceneReader, prefabReader;
        Engine::Scene* loadedRaw = nullptr;
        if (!sceneReader.Decode(scenePlan.Edit.AfterText) ||
            !Engine::Scene::CreateFromArchive(sceneReader, loadedRaw))
            return false;
        ScenePtr loaded(loadedRaw, release);
        const auto hasNewPath = [&](Engine::Scene& scene)
        {
            for (const auto [entity, binding] : scene.GetRegistry().view<const Engine::GraphBindingComponent>().each())
            {
                static_cast<void>(entity);
                if (binding.graphFile == newUri) return true;
            }
            return false;
        };
        ScenePtr prefabTarget(Engine::Scene::Create(), release);
        Engine::Entity* instantiated = nullptr;
        if (!prefabTarget || !prefabReader.Decode(prefabPlan.Edit.AfterText) ||
            !prefabTarget->InstantiatePrefabArchive(prefabReader, instantiated) || !instantiated ||
            !hasNewPath(*loaded) || !hasNewPath(*prefabTarget))
            return false;
        resolver.SetPath(id, Lookup::Ambiguous);
        archive::JsonArchive rejected;
        Engine::Scene* rejectedRaw = nullptr;
        if (!rejected.Decode(scenePlan.Edit.AfterText) || Engine::Scene::CreateFromArchive(rejected, rejectedRaw) ||
            rejectedRaw != nullptr || ReadFixture(sceneFile) != sceneText || ReadFixture(prefabFile) != prefabText)
            return false;
        return true;
    }

    bool CheckSceneResourceReferencesMigration(const fs::path& assets)
    {
        using Validator = Editor::AssetReferenceValidator;
        using Result = Editor::EResourcePathMigrationPlanResult;
        using Status = Editor::EAssetReferenceMigrationStatus;
        using Lookup = Engine::AssetIdLookup;
        Fixture fixture{ assets / "SceneResourceReferencesMigration" };
        if (!fs::create_directory(fixture.Root)) return false;
        const auto firstFile = fixture.Root / "first.bammesh.json";
        const auto secondFile = fixture.Root / "second.bammesh.json";
        if (!WriteFixture(firstFile, "{}") || !WriteFixture(secondFile, "{}")) return false;
        const auto firstUri = Engine::PlatformPath::ToVirtualUri(firstFile);
        const auto secondUri = Engine::PlatformPath::ToVirtualUri(secondFile);
        const auto first = Engine::Unicode::WideToUtf8(firstUri);
        const auto second = Engine::Unicode::WideToUtf8(secondUri);
        Engine::AssetId firstId, secondId;
        if (!Engine::AssetId::TryParse("00000000-0000-0000-0000-000000000301", firstId) ||
            !Engine::AssetId::TryParse("00000000-0000-0000-0000-000000000302", secondId))
            return false;
        FixtureAssetIdResolver resolver;
        resolver.MapUri(firstUri, firstId);
        resolver.MapUri(secondUri, secondId);
        resolver.SetPath(firstId, Lookup::Found, firstUri);
        resolver.SetPath(secondId, Lookup::Found, secondUri);
        struct ResolverScope
        {
            Engine::IAssetIdResolver* Previous = Engine::GetAssetIdResolver();
            ~ResolverScope() { Engine::SetAssetIdResolver(Previous); }
        } scope;
        Engine::SetAssetIdResolver(&resolver);
        const auto item = [](const std::string& path, const std::string& id = std::string{})
        {
            return "{\"AssetKey\":\"" + path + "\",\"AssetPath\":\"" + path + "\"" +
                (id.empty() ? "" : ",\"AssetId\":\"" + id + "\"") + "}";
        };
        const auto source = fixture.Root / "source.bamscene.json";
        const auto replay = fixture.Root / "replay.bamscene.json";
        const auto prefab = fixture.Root / "source.bamprefab.json";
        const auto problematic = fixture.Root / "problem.bamscene.json";
        const auto text = "{\"Scene\":{\"ResourceReferences\":[" + item(first) + "," +
            item(second, secondId.ToString()) + "],\"Other\":{\"AssetPath\":\"" + first +
            "\"}},\"Keep\":18446744073709551615}";
        const auto prefabText = "{\"Prefab\":{\"ResourceReferences\":[" + item(first) + "," + item(second) + "]}}";
        if (!WriteFixture(source, text) || !WriteFixture(prefab, prefabText)) return false;
        Editor::ResourcePathMigrationPlan plan;
        if (Validator::PlanSceneResourceReferencesMigration(source, plan) != Result::Planned ||
            plan.References.size() != 1 || plan.References.front().AssetId != firstId.ToString() ||
            plan.References.front().PropertyName != "Scene.ResourceReferences[0]" ||
            plan.Edit.BeforeText != text || ReadFixture(source) != text)
            return false;
        const auto insertion = text.find("},");
        const auto added = plan.Edit.AfterText.size() - text.size();
        if (insertion == std::string::npos || plan.Edit.AfterText.size() <= text.size() ||
            plan.Edit.AfterText.substr(0, insertion) != text.substr(0, insertion) ||
            plan.Edit.AfterText.substr(insertion + added) != text.substr(insertion))
            return false;
        archive::JsonArchive reader;
        Engine::ResourceReferenceSet loaded;
        bool unused = false;
        if (!reader.Decode(plan.Edit.AfterText) ||
            !reader.ReadObject("Scene", unused, [&](archive::IArchive& object, bool&)
                { return archive_resource::ReadResourceReferences(object, "ResourceReferences", loaded); }) ||
            loaded.size() != 2 || !loaded.contains(Engine::ResourceReference{ firstUri, firstUri, firstId }) ||
            !loaded.contains(Engine::ResourceReference{ secondUri, secondUri, secondId }) ||
            !WriteFixture(replay, plan.Edit.AfterText) ||
            Validator::PlanSceneResourceReferencesMigration(replay, plan) != Result::NoChanges ||
            Validator::PlanSceneResourceReferencesMigration(prefab, plan) != Result::Planned ||
            plan.References.size() != 2)
            return false;
        const auto missingUri = Engine::Unicode::WideToUtf8(
            Engine::PlatformPath::ToVirtualUri(fixture.Root / "missing.bammesh.json"));
        if (!WriteFixture(problematic, "{\"Scene\":{\"ResourceReferences\":[" + item(first) + "," +
                item(first, firstId.ToString()) + "]}}") ||
            Validator::PlanSceneResourceReferencesMigration(problematic, plan) != Result::InvalidMappings ||
            !WriteFixture(problematic, "{\"Scene\":{\"ResourceReferences\":[" + item(first) + "," + item(first) + "]}}") ||
            Validator::PlanSceneResourceReferencesMigration(problematic, plan) != Result::InvalidMappings ||
            !WriteFixture(problematic, "{\"Scene\":{\"ResourceReferences\":[{\"AssetKey\":\"" + first +
                "\",\"AssetPath\":\"" + second + "\"}]}}") ||
            Validator::PlanSceneResourceReferencesMigration(problematic, plan) != Result::UnresolvedReferences ||
            plan.References.size() != 1 || plan.References.front().Status != Status::UnverifiedHandleBinding ||
            !plan.Edit.AfterText.empty() ||
            !WriteFixture(problematic, "{\"Scene\":{\"ResourceReferences\":[" + item(first, "bad-id") + "]}}") ||
            Validator::PlanSceneResourceReferencesMigration(problematic, plan) != Result::UnresolvedReferences ||
            plan.ExistingReferenceIssues.size() != 1 ||
            plan.ExistingReferenceIssues.front().Status != Status::InvalidSerializedAssetId ||
            !plan.Edit.AfterText.empty() ||
            !WriteFixture(problematic, "{\"Scene\":{\"ResourceReferences\":[" + item(first) + "," +
                item(missingUri) + "]}}") ||
            Validator::PlanSceneResourceReferencesMigration(problematic, plan) != Result::UnresolvedReferences ||
            plan.References.size() != 2 || !plan.Edit.BeforeText.empty() || !plan.Edit.AfterText.empty() ||
            !WriteFixture(problematic, "{\"Scene\":{\"ResourceReferences\":[{\"AssetPath\":\"" + first +
                "\"},{\"AssetKey\":\"" + second + "\"}]}}") ||
            Validator::PlanSceneResourceReferencesMigration(problematic, plan) != Result::Planned ||
            plan.References.size() != 2 ||
            !WriteFixture(problematic, "{\"Scene\":{\"ResourceReferences\":[{\"AssetPath\":\"" + first +
                "\",\"Asset\\u0050ath\":\"" + first + "\"}]}}") ||
            Validator::PlanSceneResourceReferencesMigration(problematic, plan) != Result::AmbiguousJson ||
            !WriteFixture(problematic, "{\"Scene\":{\"ResourceReferences\":[false]}}") ||
            Validator::PlanSceneResourceReferencesMigration(problematic, plan) != Result::InvalidMappings)
            return false;
        resolver.SetPath(secondId, Lookup::Ambiguous);
        if (Validator::PlanSceneResourceReferencesMigration(source, plan) != Result::UnresolvedReferences ||
            plan.ExistingReferenceIssues.size() != 1 ||
            plan.ExistingReferenceIssues.front().Status != Status::DuplicateAssetId ||
            !plan.Edit.AfterText.empty() || ReadFixture(source) != text)
            return false;
        return true;
    }

    bool CheckSpriteRendererHandleMigration(const fs::path& assets)
    {
        using Validator = Editor::AssetReferenceValidator;
        using Result = Editor::EResourcePathMigrationPlanResult;
        using Status = Editor::EAssetReferenceMigrationStatus;
        using Lookup = Engine::AssetIdLookup;
        Fixture fixture{ assets / "SpriteRendererHandleMigration" };
        if (!fs::create_directory(fixture.Root)) return false;
        const auto oldFile = fixture.Root / "old.bamsprite.json";
        const auto newFile = fixture.Root / "new.bamsprite.json";
        if (!WriteFixture(oldFile, "{}") || !WriteFixture(newFile, "{}")) return false;
        const auto oldUri = Engine::PlatformPath::ToVirtualUri(oldFile);
        const auto newUri = Engine::PlatformPath::ToVirtualUri(newFile);
        const auto oldText = Engine::Unicode::WideToUtf8(oldUri);
        const auto newText = Engine::Unicode::WideToUtf8(newUri);
        Engine::AssetId id, replacement;
        if (!Engine::AssetId::TryParse("00000000-0000-0000-0000-000000000401", id) ||
            !Engine::AssetId::TryParse("00000000-0000-0000-0000-000000000402", replacement))
            return false;
        FixtureAssetIdResolver resolver;
        resolver.MapUri(oldUri, id);
        resolver.MapUri(newUri, id);
        resolver.SetPath(id, Lookup::Found, oldUri);
        struct ResolverScope
        {
            Engine::IAssetIdResolver* Previous = Engine::GetAssetIdResolver();
            ~ResolverScope() { Engine::SetAssetIdResolver(Previous); }
        } scope;
        Engine::SetAssetIdResolver(nullptr);
        auto& manager = Engine::ResourceManager::Get();
        auto oldSprite = manager.AddResource<Engine::Sprite>(oldUri, Engine::Sprite::CreateEmpty());
        auto newSprite = manager.AddResource<Engine::Sprite>(newUri, Engine::Sprite::CreateEmpty());
        if (!oldSprite.IsValid() || !newSprite.IsValid()) return false;
        const auto release = [](Engine::Scene* scene) { if (scene) scene->Release(); };
        using ScenePtr = std::unique_ptr<Engine::Scene, decltype(release)>;
        ScenePtr source(Engine::Scene::Create(), release);
        if (!source) return false;
        auto& root = source->CreateEntity();
        source->GetRegistry().emplace<Engine::SpriteRendererComponent>(root.GetEntityHandle()).spriteHandle = oldSprite;
        source->GetRegistry().emplace<Engine::UIImageComponent>(root.GetEntityHandle()).spriteHandle = oldSprite;
        archive::JsonArchive sceneWriter, prefabWriter;
        std::string sceneText, prefabText;
        if (!source->WriteArchive(sceneWriter) || !sceneWriter.Encode(sceneText) ||
            !source->WritePrefabArchive(prefabWriter, root) || !prefabWriter.Encode(prefabText) ||
            sceneText.find("\"AssetId\"") != std::string::npos || prefabText.find("\"AssetId\"") != std::string::npos)
            return false;
        const auto sceneFile = fixture.Root / "scene.bamscene.json";
        const auto prefabFile = fixture.Root / "prefab.bamprefab.json";
        const auto replayFile = fixture.Root / "replay.bamscene.json";
        const auto badFile = fixture.Root / "bad.bamscene.json";
        if (!WriteFixture(sceneFile, sceneText) || !WriteFixture(prefabFile, prefabText)) return false;
        Engine::SetAssetIdResolver(&resolver);
        const auto& reflection = Engine::ReflectionRegistry::Get();
        if (!reflection.IsResourceHandleType(typeid(decltype(Engine::UIImageComponent::spriteHandle))) ||
            reflection.IsResourceHandleType(typeid(bool)) ||
            reflection.IsResourceHandleType(typeid(std::vector<Engine::ResourceHandle<Engine::Sprite>>)))
            return false;
        Editor::ResourcePathMigrationPlan scenePlan, prefabPlan, directScenePlan, directPrefabPlan, replay;
        if (Validator::PlanSpriteRendererHandleMigration(sceneFile, scenePlan) != Result::Planned ||
            Validator::PlanSpriteRendererHandleMigration(prefabFile, prefabPlan) != Result::Planned ||
            Validator::PlanSceneDirectHandleMigration(sceneFile, directScenePlan) != Result::Planned ||
            Validator::PlanSceneDirectHandleMigration(prefabFile, directPrefabPlan) != Result::Planned ||
            scenePlan.References.size() != 1 || prefabPlan.References.size() != 1 ||
            directScenePlan.References.size() != 2 || directPrefabPlan.References.size() != 2 ||
            !std::ranges::any_of(directScenePlan.References, [](const auto& reference)
                { return reference.PropertyName.ends_with(".Engine::UIImageComponent.spriteHandle"); }) ||
            scenePlan.References.front().AssetId != id.ToString() ||
            ReadFixture(sceneFile) != sceneText || !WriteFixture(replayFile, scenePlan.Edit.AfterText) ||
            Validator::PlanSpriteRendererHandleMigration(replayFile, replay) != Result::NoChanges)
            return false;
        resolver.MapUri(oldUri, replacement);
        resolver.SetPath(id, Lookup::Found, newUri);
        archive::JsonArchive sceneReader, prefabReader;
        Engine::Scene* loadedRaw = nullptr;
        if (!sceneReader.Decode(scenePlan.Edit.AfterText) || !Engine::Scene::CreateFromArchive(sceneReader, loadedRaw))
            return false;
        ScenePtr loaded(loadedRaw, release);
        const auto hasNewSprite = [&](Engine::Scene& scene)
        {
            for (const auto [entity, renderer] : scene.GetRegistry().view<const Engine::SpriteRendererComponent>().each())
            {
                static_cast<void>(entity);
                if (renderer.spriteHandle.Get() == newSprite.Get()) return true;
            }
            return false;
        };
        ScenePtr prefabTarget(Engine::Scene::Create(), release);
        Engine::Entity* instantiated = nullptr;
        if (!prefabTarget || !prefabReader.Decode(prefabPlan.Edit.AfterText) ||
            !prefabTarget->InstantiatePrefabArchive(prefabReader, instantiated) || !instantiated ||
            !hasNewSprite(*loaded) || !hasNewSprite(*prefabTarget))
            return false;
        archive::JsonArchive directSceneReader, directPrefabReader;
        Engine::Scene* directRaw = nullptr;
        if (!directSceneReader.Decode(directScenePlan.Edit.AfterText) ||
            !Engine::Scene::CreateFromArchive(directSceneReader, directRaw))
            return false;
        ScenePtr directScene(directRaw, release);
        ScenePtr directPrefab(Engine::Scene::Create(), release);
        Engine::Entity* directRoot = nullptr;
        const auto hasNewImage = [&](Engine::Scene& scene)
        {
            for (const auto [entity, image] : scene.GetRegistry().view<const Engine::UIImageComponent>().each())
            {
                static_cast<void>(entity);
                if (image.spriteHandle.Get() == newSprite.Get()) return true;
            }
            return false;
        };
        if (!directPrefab || !directPrefabReader.Decode(directPrefabPlan.Edit.AfterText) ||
            !directPrefab->InstantiatePrefabArchive(directPrefabReader, directRoot) || !directRoot ||
            !hasNewSprite(*directScene) || !hasNewImage(*directScene) ||
            !hasNewSprite(*directPrefab) || !hasNewImage(*directPrefab))
            return false;
        if (!WriteFixture(replayFile, directScenePlan.Edit.AfterText) ||
            Validator::PlanSceneDirectHandleMigration(replayFile, replay) != Result::NoChanges ||
            ReadFixture(sceneFile) != sceneText || ReadFixture(prefabFile) != prefabText)
            return false;
        const auto bad = [&](const std::string& value)
        {
            return "{\"Scene\":{\"Entities\":[{\"Id\":42,\"Components\":["
                "{\"Type\":\"Engine::SpriteRendererComponent\",\"Data\":{\"spriteHandle\":" + value +
                ",\"meshHandle\":{\"Null\":true},\"Unrelated\":{\"AssetPath\":\"" + oldText + "\"}}}]}]}}";
        };
        resolver.MapUri(oldUri, id);
        resolver.SetPath(id, Lookup::Found, oldUri);
        if (!WriteFixture(badFile, bad("{\"Null\":false,\"AssetKey\":\"" + oldText +
                "\",\"AssetPath\":\"" + newText + "\"}")) ||
            Validator::PlanSpriteRendererHandleMigration(badFile, replay) != Result::UnresolvedReferences ||
            replay.References.size() != 1 || replay.References.front().Status != Status::UnverifiedHandleBinding ||
            !replay.Edit.AfterText.empty() ||
            !WriteFixture(badFile, bad("{\"Null\":false,\"AssetPath\":\"" + oldText + "\",\"AssetId\":\"bad\"}")) ||
            Validator::PlanSpriteRendererHandleMigration(badFile, replay) != Result::UnresolvedReferences ||
            replay.ExistingReferenceIssues.size() != 1 ||
            replay.ExistingReferenceIssues.front().Status != Status::InvalidSerializedAssetId ||
            !WriteFixture(badFile, bad("{\"Null\":true}")) ||
            Validator::PlanSpriteRendererHandleMigration(badFile, replay) != Result::NoChanges ||
            !WriteFixture(badFile, bad("{\"AssetId\":\"bad\"}")) ||
            Validator::PlanSpriteRendererHandleMigration(badFile, replay) != Result::InvalidMappings ||
            !WriteFixture(badFile, bad("{\"Null\":false,\"AssetPath\":\"" + oldText + "\"}")) ||
            Validator::PlanSpriteRendererHandleMigration(badFile, replay) != Result::Planned ||
            replay.References.size() != 1 || replay.Edit.AfterText.find(
                "\"Unrelated\":{\"AssetPath\":\"" + oldText + "\"}") == std::string::npos)
            return false;
        const auto repeated = "{\"Scene\":{\"Entities\":[{\"Id\":42,\"Components\":["
            "{\"Type\":\"Engine::SpriteRendererComponent\",\"Data\":{\"spriteHandle\":{\"AssetPath\":\"" + oldText +
            "\"}}}]},{\"Id\":43,\"Components\":[{\"Type\":\"Engine::SpriteRendererComponent\","
            "\"Data\":{\"spriteHandle\":{\"AssetPath\":\"" + oldText + "\"}}}]}]}}";
        if (!WriteFixture(badFile, repeated) ||
            Validator::PlanSpriteRendererHandleMigration(badFile, replay) != Result::Planned ||
            replay.References.size() != 2 || ReadFixture(badFile) != repeated ||
            !WriteFixture(replayFile, replay.Edit.AfterText) ||
            Validator::PlanSpriteRendererHandleMigration(replayFile, replay) != Result::NoChanges)
            return false;
        if (!WriteFixture(replayFile, scenePlan.Edit.AfterText)) return false;
        resolver.SetPath(id, Lookup::Ambiguous);
        if (Validator::PlanSpriteRendererHandleMigration(replayFile, replay) != Result::UnresolvedReferences ||
            replay.ExistingReferenceIssues.size() != 1 ||
            replay.ExistingReferenceIssues.front().Status != Status::DuplicateAssetId ||
            !replay.Edit.AfterText.empty())
            return false;
        return true;
    }

    bool CheckUnifiedSceneMigration(const fs::path& assets)
    {
        using Validator = Editor::AssetReferenceValidator;
        using Result = Editor::EResourcePathMigrationPlanResult;
        using Lookup = Engine::AssetIdLookup;
        Fixture fixture{ assets / "UnifiedSceneMigration" };
        if (!fs::create_directory(fixture.Root)) return false;

        const auto oldGraph = fixture.Root / "old.bamgraph.json";
        const auto newGraph = fixture.Root / "new.bamgraph.json";
        const auto oldSpriteFile = fixture.Root / "old.bamsprite.json";
        const auto newSpriteFile = fixture.Root / "new.bamsprite.json";
        const auto graphText = R"({"Graph":{"Nodes":[],"Links":[],"Variables":[]}})";
        if (!WriteFixture(oldGraph, graphText) || !WriteFixture(newGraph, graphText) ||
            !WriteFixture(oldSpriteFile, "{}") || !WriteFixture(newSpriteFile, "{}"))
            return false;

        const auto oldGraphUri = Engine::PlatformPath::ToVirtualUri(oldGraph);
        const auto newGraphUri = Engine::PlatformPath::ToVirtualUri(newGraph);
        const auto oldSpriteUri = Engine::PlatformPath::ToVirtualUri(oldSpriteFile);
        const auto newSpriteUri = Engine::PlatformPath::ToVirtualUri(newSpriteFile);
        Engine::AssetId graphId, spriteId, replacement;
        if (!Engine::AssetId::TryParse("00000000-0000-0000-0000-000000000501", graphId) ||
            !Engine::AssetId::TryParse("00000000-0000-0000-0000-000000000502", spriteId) ||
            !Engine::AssetId::TryParse("00000000-0000-0000-0000-000000000503", replacement))
            return false;

        FixtureAssetIdResolver resolver;
        resolver.MapUri(oldGraphUri, graphId);
        resolver.MapUri(newGraphUri, graphId);
        resolver.SetPath(graphId, Lookup::Found, oldGraphUri);
        resolver.MapUri(oldSpriteUri, spriteId);
        resolver.MapUri(newSpriteUri, spriteId);
        resolver.SetPath(spriteId, Lookup::Found, oldSpriteUri);
        struct ResolverScope
        {
            Engine::IAssetIdResolver* Previous = Engine::GetAssetIdResolver();
            ~ResolverScope() { Engine::SetAssetIdResolver(Previous); }
        } scope;
        Engine::SetAssetIdResolver(nullptr);

        auto& manager = Engine::ResourceManager::Get();
        auto oldSprite = manager.AddResource<Engine::Sprite>(oldSpriteUri, Engine::Sprite::CreateEmpty());
        auto newSprite = manager.AddResource<Engine::Sprite>(newSpriteUri, Engine::Sprite::CreateEmpty());
        if (!oldSprite.IsValid() || !newSprite.IsValid()) return false;

        const auto release = [](Engine::Scene* scene) { if (scene) scene->Release(); };
        using ScenePtr = std::unique_ptr<Engine::Scene, decltype(release)>;
        ScenePtr source(Engine::Scene::Create(), release);
        if (!source) return false;
        auto& root = source->CreateEntity();
        source->GetRegistry().emplace<Engine::GraphBindingComponent>(root.GetEntityHandle()).graphFile = oldGraphUri;
        source->GetRegistry().emplace<Engine::SpriteRendererComponent>(root.GetEntityHandle()).spriteHandle = oldSprite;

        archive::JsonArchive sceneWriter, prefabWriter;
        std::string sceneText, prefabText;
        if (!source->WriteArchive(sceneWriter) || !sceneWriter.Encode(sceneText) ||
            !source->WritePrefabArchive(prefabWriter, root) || !prefabWriter.Encode(prefabText))
            return false;

        const auto sceneFile = fixture.Root / "scene.bamscene.json";
        const auto prefabFile = fixture.Root / "prefab.bamprefab.json";
        const auto replayFile = fixture.Root / "replay.bamscene.json";
        if (!WriteFixture(sceneFile, sceneText) || !WriteFixture(prefabFile, prefabText)) return false;

        Engine::SetAssetIdResolver(&resolver);
        Editor::ResourcePathMigrationPlan scenePlan, prefabPlan, replayPlan;
        if (Validator::PlanSceneMigration(sceneFile, scenePlan) != Result::Planned ||
            Validator::PlanSceneMigration(prefabFile, prefabPlan) != Result::Planned ||
            scenePlan.References.size() < 3 || prefabPlan.References.size() < 3 ||
            ReadFixture(sceneFile) != sceneText || ReadFixture(prefabFile) != prefabText ||
            !WriteFixture(replayFile, scenePlan.Edit.AfterText) ||
            Validator::PlanSceneMigration(replayFile, replayPlan) != Result::NoChanges)
            return false;

        resolver.MapUri(oldGraphUri, replacement);
        resolver.SetPath(graphId, Lookup::Found, newGraphUri);
        resolver.MapUri(oldSpriteUri, replacement);
        resolver.SetPath(spriteId, Lookup::Found, newSpriteUri);

        archive::JsonArchive sceneReader, prefabReader;
        Engine::Scene* loadedRaw = nullptr;
        if (!sceneReader.Decode(scenePlan.Edit.AfterText) || !Engine::Scene::CreateFromArchive(sceneReader, loadedRaw))
            return false;
        ScenePtr loaded(loadedRaw, release);
        ScenePtr prefabTarget(Engine::Scene::Create(), release);
        Engine::Entity* instantiated = nullptr;
        if (!prefabTarget || !prefabReader.Decode(prefabPlan.Edit.AfterText) ||
            !prefabTarget->InstantiatePrefabArchive(prefabReader, instantiated) || !instantiated)
            return false;

        const auto verifyScene = [&](Engine::Scene& scene)
        {
            bool graphOk = false, spriteOk = false;
            for (const auto [entity, binding] : scene.GetRegistry().view<const Engine::GraphBindingComponent>().each())
            {
                static_cast<void>(entity);
                graphOk = binding.graphFile == newGraphUri;
            }
            for (const auto [entity, renderer] : scene.GetRegistry().view<const Engine::SpriteRendererComponent>().each())
            {
                static_cast<void>(entity);
                spriteOk = renderer.spriteHandle.Get() == newSprite.Get();
            }
            return graphOk && spriteOk;
        };
        if (!verifyScene(*loaded) || !verifyScene(*prefabTarget)) return false;

        // Collect unresolved issues across steps without emitting a partial edit.
        resolver.UnmapUri(oldGraphUri);
        resolver.UnmapUri(oldSpriteUri);
        Editor::ResourcePathMigrationPlan unresolvedPlan;
        if (Validator::PlanSceneMigration(sceneFile, unresolvedPlan) != Result::UnresolvedReferences ||
            unresolvedPlan.References.size() < 3 || !unresolvedPlan.Edit.AfterText.empty())
            return false;
        return true;
    }

    bool CheckProjectReferenceMigrationApply(const fs::path& assets)
    {
        using Validator = Editor::AssetReferenceValidator;
        using ApplyResult = Editor::EAssetReferenceMigrationApplyResult;
        using Lookup = Engine::AssetIdLookup;
        Fixture fixture{ assets / "ProjectMigrationApply" };
        if (!fs::create_directory(fixture.Root)) return false;

        const auto graphFile = fixture.Root / "logic.bamgraph.json";
        const auto matFile = fixture.Root / "mat.bammat.json";
        const auto sceneFile = fixture.Root / "scene.bamscene.json";
        const auto brokenScene = fixture.Root / "broken.bamscene.json";
        const auto graphText = R"({"Graph":{"Nodes":[],"Links":[],"Variables":[]}})";
        if (!WriteFixture(graphFile, graphText)) return false;

        const auto graphUri = Engine::PlatformPath::ToVirtualUri(graphFile);
        const auto graphTextUtf8 = Engine::Unicode::WideToUtf8(graphUri);
        Engine::AssetId graphId;
        if (!Engine::AssetId::TryParse("00000000-0000-0000-0000-000000000601", graphId))
            return false;

        FixtureAssetIdResolver resolver;
        resolver.MapUri(graphUri, graphId);
        resolver.SetPath(graphId, Lookup::Found, graphUri);
        struct ResolverScope
        {
            Engine::IAssetIdResolver* Previous = Engine::GetAssetIdResolver();
            ~ResolverScope() { Engine::SetAssetIdResolver(Previous); }
        } scope;
        Engine::SetAssetIdResolver(nullptr);

        const auto releaseRes = [](Engine::Resource* resource) { if (resource) { resource->Free(); delete resource; } };
        using ResourcePtr = std::unique_ptr<Engine::Resource, decltype(releaseRes)>;
        ResourcePtr matRes(Engine::Material::CreateEmpty(), releaseRes);
        if (!matRes) return false;
        static_cast<Engine::Material*>(matRes.get())->SetShaderGraphPath(graphTextUtf8);
        archive::JsonArchive matWriter;
        std::string matBefore;
        if (!matRes->WriteArchive(matWriter) || !matWriter.Encode(matBefore))
            return false;

        const auto releaseScene = [](Engine::Scene* scene) { if (scene) scene->Release(); };
        using ScenePtr = std::unique_ptr<Engine::Scene, decltype(releaseScene)>;
        ScenePtr sceneObj(Engine::Scene::Create(), releaseScene);
        ScenePtr brokenObj(Engine::Scene::Create(), releaseScene);
        if (!sceneObj || !brokenObj) return false;
        auto& e1 = sceneObj->CreateEntity();
        sceneObj->GetRegistry().emplace<Engine::GraphBindingComponent>(e1.GetEntityHandle()).graphFile = graphUri;
        auto& e2 = brokenObj->CreateEntity();
        brokenObj->GetRegistry().emplace<Engine::GraphBindingComponent>(e2.GetEntityHandle()).graphFile =
            L"Project://Assets/Missing/DoesNotExist.bamgraph.json";
        archive::JsonArchive sceneWriter, brokenWriter;
        std::string sceneBefore, brokenBefore;
        if (!sceneObj->WriteArchive(sceneWriter) || !sceneWriter.Encode(sceneBefore) ||
            !brokenObj->WriteArchive(brokenWriter) || !brokenWriter.Encode(brokenBefore))
            return false;
        if (!WriteFixture(matFile, matBefore) || !WriteFixture(sceneFile, sceneBefore) ||
            !WriteFixture(brokenScene, brokenBefore))
            return false;
        Engine::SetAssetIdResolver(&resolver);

        const auto fail = [](const char* msg)
        {
            std::cerr << "CheckProjectReferenceMigrationApply: " << msg << '\n';
            return false;
        };
        const auto projectPlan = Validator::PlanProjectReferenceMigration();
        if (projectPlan.IsComplete || projectPlan.Edits.size() < 2 || projectPlan.UnresolvedReferences.empty())
        {
            std::cerr << "CheckProjectReferenceMigrationApply: plan isComplete=" << projectPlan.IsComplete
                << " edits=" << projectPlan.Edits.size()
                << " unresolved=" << projectPlan.UnresolvedReferences.size()
                << " blocked=" << projectPlan.BlockedDocuments.size() << '\n';
            return false;
        }

        const auto matchesFixtureEdit = [&](const Editor::AssetReferenceEdit& edit)
        {
            return Engine::PlatformPath::IsSamePath(edit.BeforePath, matFile) ||
                Engine::PlatformPath::IsSamePath(edit.BeforePath, sceneFile);
        };
        Editor::ProjectReferenceMigrationPlan fixturePlan;
        for (size_t i = 0; i < projectPlan.Edits.size(); ++i)
        {
            if (matchesFixtureEdit(projectPlan.Edits[i]))
                fixturePlan.Edits.push_back(projectPlan.Edits[i]);
        }
        fixturePlan.PlannedReferences = projectPlan.PlannedReferences;
        if (fixturePlan.Edits.size() != 2) return fail("fixturePlan.Edits.size() != 2");

        const std::array<fs::path, 1> dirty{ sceneFile };
        const auto blocked = Validator::ApplyProjectReferenceMigration(fixturePlan, dirty);
        if (blocked.Result != ApplyResult::BlockedByDirtyDocuments || blocked.DirtyDocuments.size() != 1 ||
            ReadFixture(matFile) != matBefore || ReadFixture(sceneFile) != sceneBefore)
            return fail("dirty block failed");

        const auto applied = Validator::ApplyProjectReferenceMigration(fixturePlan);
        if (applied.Result != ApplyResult::Success || applied.AppliedDocuments != 2 ||
            applied.BackupDirectory.empty() || !fs::exists(applied.BackupDirectory / "paths.txt") ||
            ReadFixture(matFile) == matBefore || ReadFixture(sceneFile) == sceneBefore ||
            ReadFixture(brokenScene) != brokenBefore)
        {
            std::cerr << "CheckProjectReferenceMigrationApply: apply result="
                << static_cast<int>(applied.Result) << " docs=" << applied.AppliedDocuments << '\n';
            return false;
        }

        const auto afterPlan = Validator::PlanProjectReferenceMigration();
        for (const auto& edit : afterPlan.Edits)
        {
            if (matchesFixtureEdit(edit))
                return fail("afterPlan still has edit");
        }

        // External modification after planning must fail cleanly without rewriting other files.
        if (!WriteFixture(matFile, matBefore) || !WriteFixture(sceneFile, sceneBefore)) return false;
        auto stalePlan = Validator::PlanProjectReferenceMigration();
        Editor::ProjectReferenceMigrationPlan conflictPlan;
        for (const auto& edit : stalePlan.Edits)
        {
            if (matchesFixtureEdit(edit))
                conflictPlan.Edits.push_back(edit);
        }
        if (conflictPlan.Edits.size() != 2) return fail("conflictPlan.Edits.size() != 2");
        const std::string externallyEdited = matBefore + " ";
        if (!WriteFixture(matFile, externallyEdited)) return false;
        const auto conflict = Validator::ApplyProjectReferenceMigration(conflictPlan);
        if (conflict.Result != ApplyResult::WriteFailed ||
            ReadFixture(matFile) != externallyEdited || ReadFixture(sceneFile) != sceneBefore)
            return fail("conflict check failed");

        return true;
    }

    bool CheckMigrationLookupNotReadyAndIdIssuance(const fs::path& assets)
    {
        using Validator = Editor::AssetReferenceValidator;
        using Result = Editor::EResourcePathMigrationPlanResult;
        using Status = Editor::EAssetReferenceMigrationStatus;
        Fixture fixture{ assets / "MigrationLookupAndIssuance" };
        if (!fs::create_directory(fixture.Root)) return false;

        const auto validGraph = fixture.Root / "valid.bamgraph.json";
        const auto corruptGraph = fixture.Root / "corrupt.bamgraph.json";
        const auto matValid = fixture.Root / "mat_valid.bammat.json";
        const auto matCorrupt = fixture.Root / "mat_corrupt.bammat.json";
        const auto graphText = R"({"Graph":{"Nodes":[],"Links":[],"Variables":[]}})";
        if (!WriteFixture(validGraph, graphText) || !WriteFixture(corruptGraph, graphText))
            return false;

        const auto validMeta = validGraph.wstring() + L".bamassetid";
        const auto corruptMeta = fs::path(corruptGraph.wstring() + L".bamassetid");
        if (!WriteFixture(corruptMeta, "corrupt-metadata"))
            return false;

        const auto validUri = Engine::PlatformPath::ToVirtualUri(validGraph);
        const auto corruptUri = Engine::PlatformPath::ToVirtualUri(corruptGraph);
        const auto releaseRes = [](Engine::Resource* resource) { if (resource) { resource->Free(); delete resource; } };
        using ResourcePtr = std::unique_ptr<Engine::Resource, decltype(releaseRes)>;
        ResourcePtr matValidRes(Engine::Material::CreateEmpty(), releaseRes);
        ResourcePtr matCorruptRes(Engine::Material::CreateEmpty(), releaseRes);
        if (!matValidRes || !matCorruptRes) return false;
        static_cast<Engine::Material*>(matValidRes.get())->SetShaderGraphPath(Engine::Unicode::WideToUtf8(validUri));
        static_cast<Engine::Material*>(matCorruptRes.get())->SetShaderGraphPath(Engine::Unicode::WideToUtf8(corruptUri));
        archive::JsonArchive validWriter, corruptWriter;
        std::string matValidText, matCorruptText;
        if (!matValidRes->WriteArchive(validWriter) || !validWriter.Encode(matValidText) ||
            !matCorruptRes->WriteArchive(corruptWriter) || !corruptWriter.Encode(matCorruptText))
            return false;
        if (!WriteFixture(matValid, matValidText) || !WriteFixture(matCorrupt, matCorruptText))
            return false;

        FixtureAssetIdResolver resolver;
        struct ResolverScope
        {
            Engine::IAssetIdResolver* Previous = Engine::GetAssetIdResolver();
            ~ResolverScope() { Engine::SetAssetIdResolver(Previous); }
        } scope;
        Engine::SetAssetIdResolver(&resolver);

        resolver.SetIdLookupOverride(validUri, Engine::AssetIdLookup::NotReady);
        Editor::ResourcePathMigrationPlan notReadyPlan;
        if (Validator::PlanResourcePathMigration(matValid, notReadyPlan) != Result::UnresolvedReferences ||
            notReadyPlan.References.size() != 1 ||
            notReadyPlan.References.front().Status != Status::AssetIdIndexNotReady)
            return false;

        resolver.ClearIdLookupOverride(validUri);
        Editor::ResourcePathMigrationPlan missingPlanValid, missingPlanCorrupt;
        if (Validator::PlanResourcePathMigration(matValid, missingPlanValid) != Result::UnresolvedReferences ||
            missingPlanValid.References.size() != 1 ||
            missingPlanValid.References.front().Status != Status::MissingAssetId ||
            Validator::PlanResourcePathMigration(matCorrupt, missingPlanCorrupt) != Result::UnresolvedReferences ||
            missingPlanCorrupt.References.size() != 1 ||
            missingPlanCorrupt.References.front().Status != Status::MissingAssetId)
            return false;

        std::vector<Editor::AssetReferenceMigrationItem> items;
        items.push_back(missingPlanValid.References.front());
        items.push_back(missingPlanCorrupt.References.front());
        const Editor::AssetIdentityRuntimeHooks hooks{
            nullptr, nullptr, nullptr, nullptr,
            [](const fs::path&, const fs::path& target, bool& outCreated)
            {
                const auto meta = fs::path(target.wstring() + L".bamassetid");
                if (fs::exists(meta))
                {
                    outCreated = false;
                    return ReadFixture(meta).rfind("BamAssetId 1\n", 0) == 0;
                }
                outCreated = true;
                return WriteFixture(meta, "BamAssetId 1\n00000000-0000-0000-0000-000000000702\n");
            }
        };
        struct HookScope
        {
            ~HookScope() { Validator::SetIdentityRuntimeHooks(nullptr); }
        } hookScope;
        Validator::SetIdentityRuntimeHooks(&hooks);
        const auto issued = Validator::IssueMissingAssetIdsForMigration(items);
        if (issued.Issued != 1 || issued.Failed != 1 ||
            !fs::exists(fs::path(validMeta)) || ReadFixture(corruptMeta) != "corrupt-metadata")
            return false;

        return true;
    }

    bool CheckIdentityMoveScanGate(const fs::path& assets)
    {
        using Validator = Editor::AssetReferenceValidator;
        using ApplyResult = Editor::EAssetReferenceMigrationApplyResult;
        Fixture fixture{ assets / "IdentityMoveScanGate" };
        if (!fs::create_directory(fixture.Root)) return false;
        const auto isolatedAssets = fixture.Root / "Assets";
        if (!fs::create_directory(isolatedAssets)) return false;

        struct ProjectRootScope
        {
            fs::path PreviousRoot = Engine::PlatformPath::GetProjectRoot();
            fs::path PreviousAssets = Engine::PlatformPath::GetProjectAssetRoot();
            ~ProjectRootScope()
            {
                Engine::PlatformPath::SetProjectRoot(PreviousRoot);
                Engine::PlatformPath::SetProjectAssetRoot(PreviousAssets);
            }
        } rootScope;
        Engine::PlatformPath::SetProjectRoot(fixture.Root);
        Engine::PlatformPath::SetProjectAssetRoot(isolatedAssets);

        const auto graphFile = isolatedAssets / "graph.bamgraph.json";
        const auto missingIdFile = isolatedAssets / "noid.bamgraph.json";
        const auto sceneFile = isolatedAssets / "scene.bamscene.json";
        const auto movedGraph = isolatedAssets / "graph_moved.bamgraph.json";
        const auto emptyDir = isolatedAssets / "EmptyFolder";
        const auto movedEmptyDir = isolatedAssets / "EmptyFolderMoved";
        const auto graphText = R"({"Graph":{"Nodes":[],"Links":[],"Variables":[]}})";
        if (!WriteFixture(graphFile, graphText) || !WriteFixture(missingIdFile, graphText) ||
            !fs::create_directory(emptyDir))
            return false;

        const auto graphUri = Engine::PlatformPath::ToVirtualUri(graphFile);
        const auto releaseScene = [](Engine::Scene* scene) { if (scene) scene->Release(); };
        using ScenePtr = std::unique_ptr<Engine::Scene, decltype(releaseScene)>;
        ScenePtr sceneObj(Engine::Scene::Create(), releaseScene);
        if (!sceneObj) return false;
        auto& entity = sceneObj->CreateEntity();
        sceneObj->GetRegistry().emplace<Engine::GraphBindingComponent>(entity.GetEntityHandle()).graphFile = graphUri;
        archive::JsonArchive sceneWriter;
        std::string sceneBefore;
        if (!sceneObj->WriteArchive(sceneWriter) || !sceneWriter.Encode(sceneBefore))
            return false;
        if (!WriteFixture(sceneFile, sceneBefore)) return false;

        FixtureAssetIdResolver resolver;
        struct ResolverScope
        {
            Engine::IAssetIdResolver* Previous = Engine::GetAssetIdResolver();
            ~ResolverScope() { Engine::SetAssetIdResolver(Previous); }
        } resolverScope;
        Engine::SetAssetIdResolver(&resolver);

        static struct IdentityHookState
        {
            fs::path Root;
            bool IndexClean = true;
            bool Verified = false;
            FixtureAssetIdResolver* Resolver = nullptr;
            fs::path IssuedFile;
        } hookState;
        hookState = { isolatedAssets, true, false, &resolver, graphFile };

        const Editor::AssetIdentityRuntimeHooks hooks{
            [](const fs::path& root) { return hookState.IndexClean && Engine::PlatformPath::IsSamePath(hookState.Root, root); },
            [](const fs::path&)
            {
                Engine::AssetId id;
                if (Engine::AssetId::TryParse("00000000-0000-0000-0000-000000000701", id))
                {
                    const auto uri = Engine::PlatformPath::ToVirtualUri(hookState.IssuedFile);
                    hookState.Resolver->MapUri(uri, id);
                    hookState.Resolver->SetPath(id, Engine::AssetIdLookup::Found, uri);
                    return true;
                }
                return false;
            },
            [](const fs::path& root) { return hookState.Verified && Engine::PlatformPath::IsSamePath(hookState.Root, root); },
            [](const fs::path& root, bool verified)
            {
                if (Engine::PlatformPath::IsSamePath(hookState.Root, root))
                    hookState.Verified = verified;
            },
            [](const fs::path&, const fs::path& target, bool& outCreated)
            {
                const auto meta = fs::path(target.wstring() + L".bamassetid");
                if (fs::exists(meta))
                {
                    outCreated = false;
                    return true;
                }
                outCreated = true;
                return WriteFixture(meta, "BamAssetId 1\n00000000-0000-0000-0000-000000000701\n");
            }
        };
        struct HookScope
        {
            ~HookScope() { Validator::SetIdentityRuntimeHooks(nullptr); }
        } hookScope;
        Validator::SetIdentityRuntimeHooks(&hooks);

        // Not issued yet: scan cannot be skipped for file without .bamassetid, while empty dir can.
        const std::vector<Editor::AssetPathMove> graphMove{ { graphFile, movedGraph } };
        if (Validator::CanSkipMoveReferenceScan(graphMove) ||
            !Validator::CanSkipMoveReferenceScan({ { emptyDir, movedEmptyDir } }))
            return false;

        // Issue missing IDs for referenced target; ID-backed file unlocks zero-scan move even before full migration.
        const auto initialPlan = Validator::PlanProjectReferenceMigration();
        if (initialPlan.IsComplete || hookState.Verified ||
            Validator::CanSkipMoveReferenceScan(graphMove))
            return false;

        const auto issued = Validator::IssueMissingAssetIdsForMigration(initialPlan.UnresolvedReferences);
        if (issued.Issued != 1 || !Validator::CanSkipMoveReferenceScan(graphMove))
            return false;

        // Apply scene migration and verify missing-ID file still remains blocked from zero-scan move.
        const auto readyPlan = Validator::PlanProjectReferenceMigration();
        if (!readyPlan.IsComplete || readyPlan.Edits.size() != 1) return false;
        if (Validator::ApplyProjectReferenceMigration(readyPlan).Result != ApplyResult::Success) return false;

        const auto cleanPlan = Validator::PlanProjectReferenceMigration();
        if (!cleanPlan.IsComplete || !cleanPlan.Edits.empty() ||
            !hookState.Verified ||
            !Validator::CanSkipMoveReferenceScan(graphMove) ||
            !Validator::CanSkipMoveReferenceScan({ { emptyDir, movedEmptyDir } }) ||
            Validator::CanSkipMoveReferenceScan({ { missingIdFile, isolatedAssets / "noid_moved.bamgraph.json" } }))
            return false;

        // Index issue immediately re-locks full reference scan.
        hookState.IndexClean = false;
        if (Validator::CanSkipMoveReferenceScan(graphMove)) return false;

        return true;
    }

    class RelocationProbe final : public Engine::Resource
    {
    public:
        RelocationProbe() : Resource(Engine::EResourceType::Unknown) {}
        void Free() override {}
        bool PrepareFilePathRelocation(const std::vector<Engine::FilePathChange>&,
            std::vector<Engine::Utf8FilePathUpdate>&) override { return AllowRelocation; }
        bool AllowRelocation = true;
    };

    bool CheckPrefabGraphRelocation(const fs::path& assets, const fs::path& recovery)
    {
        using Path = Engine::PlatformPath;
        using Validator = Editor::AssetReferenceValidator;
        if (!Engine::SceneManager::Create()) return false;
        struct SceneManagerScope { ~SceneManagerScope() { Engine::SceneManager::Destroy(); } } sceneManagerScope;
        auto& scenes = Engine::SceneManager::Get();
        if (scenes.NewScene() != Engine::EResult::Success) return false;
        auto* scene = scenes.GetCurrentScene();
        auto& registry = scene->GetRegistry();

        const auto folder = assets / L"MovePrefabGraph";
        const auto target = assets / L"프리팹 그래프";
        const auto graphFile = folder / L"Behavior.bamgraph.json";
        const auto prefabFile = folder / L"Actor.bamprefab.json";
        const auto sceneFile = assets / L"PrefabGraph.bamscene.json";
        const std::wstring legacyGraph = L"Resources/MovePrefabGraph/Behavior.json";
        fs::create_directory(folder);
        fs::create_directory(recovery);

        Engine::GraphRegistry nodes;
        Engine::Graph graph;
        const auto& reflection = Engine::ReflectionRegistry::Get();
        if (!nodes.RegisterBuiltins().Succeeded() || !graph.AddNode(nodes, "Event.Start").Succeeded() ||
            !Engine::SaveGraphJson(graphFile, graph, nodes, reflection.GetRegistry(), reflection.GetPropertyCodecs()).Succeeded())
            return false;
        auto& root = scene->CreateEntity();
        registry.emplace<Engine::GraphBindingComponent>(root.GetEntityHandle()).graphFile = legacyGraph;
        archive::JsonArchive prefabWriter;
        if (scenes.SavePrefab(prefabWriter, prefabFile.wstring(), root) != Engine::EResult::Success) return false;
        archive::JsonArchive prefabReader;
        Engine::Entity* instance = nullptr;
        if (scenes.InstantiatePrefab(prefabReader, Path::ToVirtualUri(prefabFile), instance) != Engine::EResult::Success ||
            !instance) return false;
        archive::JsonArchive sceneWriter;
        if (!scene->WriteArchive(sceneWriter) || !sceneWriter.SaveToFile(sceneFile)) return false;

        const auto release = [](Engine::GraphSystem* system) { if (system) system->Release(); };
        std::unique_ptr<Engine::GraphSystem, decltype(release)> graphSystem(Engine::GraphSystem::Create(), release);
        if (!graphSystem) return false;
        const auto* cached = graphSystem->GetOrLoadGraph(legacyGraph);
        if (!cached || cached != graphSystem->GetOrLoadGraph(Path::ToVirtualUri(graphFile))) return false;
        auto& runtime = registry.emplace<Engine::GraphRuntimeState>(root.GetEntityHandle());
        runtime.loadedPath = legacyGraph;
        runtime.sourcePath = Engine::GraphSystem::ResolveGraphPath(legacyGraph).wstring();
        runtime.hasStarted = true;

        const std::vector<Editor::AssetPathMove> moves{ { folder, target } };
        Editor::AssetReferenceImpact impact;
        std::vector<Editor::AssetReferenceEdit> edits;
        const auto originalScene = ReadFixture(sceneFile);
        const auto originalPrefab = ReadFixture(prefabFile);
        if (!ExpectValidBuildScene(sceneFile) || !Validator::PrepareMoveReferences(moves, edits, &impact) ||
            !impact.IsComplete || impact.References.size() != 3 || edits.size() != 2) return false;

        const auto replay = [&](bool forward)
        {
            const auto& before = forward ? folder : target;
            const auto& after = forward ? target : folder;
            Editor::AssetPathRelocation relocation({ { before, after } }, { sceneFile, before / prefabFile.filename() });
            if (!relocation.PrepareScenePaths(registry) || !Validator::ValidateMoveReferences(edits, forward)) return false;
            fs::rename(before, after);
            if (Validator::ApplyMoveReferences(edits, forward, recovery) != Editor::EAssetReferenceWriteResult::Success) return false;
            relocation.Apply();
            graphSystem->InvalidateGraphCache([&](const fs::path& path) { return relocation.Affects(path); });
            return true;
        };
        const auto movedGraph = target / graphFile.filename();
        const auto movedPrefab = target / prefabFile.filename();
        if (!replay(true) || !ExpectValidBuildScene(sceneFile) || graphSystem->GetOrLoadGraph(legacyGraph) ||
            !graphSystem->GetOrLoadGraph(Path::ToVirtualUri(movedGraph)) || !runtime.hasStarted ||
            runtime.loadedPath != Path::ToVirtualUri(movedGraph) || !Path::IsSamePath(runtime.sourcePath, movedGraph) ||
            registry.get<Engine::PrefabInstanceComponent>(instance->GetEntityHandle()).prefabAssetPath !=
                Path::ToVirtualUri(movedPrefab)) return false;

        archive::JsonArchive reopened;
        Engine::Entity* reloaded = nullptr;
        if (scenes.InstantiatePrefab(reopened, Path::ToVirtualUri(movedPrefab), reloaded) != Engine::EResult::Success ||
            !reloaded || registry.get<Engine::GraphBindingComponent>(reloaded->GetEntityHandle()).graphFile !=
                Path::ToVirtualUri(movedGraph)) return false;
        return replay(false) && ReadFixture(sceneFile) == originalScene && ReadFixture(prefabFile) == originalPrefab &&
            runtime.loadedPath == Path::ToVirtualUri(graphFile) && runtime.hasStarted &&
            replay(true) && runtime.loadedPath == Path::ToVirtualUri(movedGraph);
    }

    // 파일에서 다시 읽은 노티파이 트랙과 메모리의 트랙이 다를 때, 다른 필드만 출력한다.
    void ReportNotifyDifferences(const std::vector<Engine::TimelineNotifyTrack>& file,
        const std::vector<Engine::TimelineNotifyTrack>& memory)
    {
        std::cerr << "    tracks file=" << file.size() << " memory=" << memory.size() << '\n';
        const auto print = [](const char* field, const auto& lhs, const auto& rhs)
        {
            if (lhs == rhs) return;
            std::cerr << "    " << field << ": file=";
            if constexpr (requires { lhs.x; })
            {
                for (int i = 0; i < static_cast<int>(std::remove_cvref_t<decltype(lhs)>::length()); ++i)
                    std::cerr << (i ? "," : "") << lhs[i];
                std::cerr << " memory=";
                for (int i = 0; i < static_cast<int>(std::remove_cvref_t<decltype(rhs)>::length()); ++i)
                    std::cerr << (i ? "," : "") << rhs[i];
            }
            else if constexpr (std::is_enum_v<std::remove_cvref_t<decltype(lhs)>>)
                std::cerr << static_cast<int>(lhs) << " memory=" << static_cast<int>(rhs);
            else
                std::cerr << lhs << " memory=" << rhs;
            std::cerr << '\n';
        };
        for (size_t t = 0; t < (std::min)(file.size(), memory.size()); ++t)
        {
            const auto& a = file[t];
            const auto& b = memory[t];
            print("TrackName", a.TrackName, b.TrackName);
            print("Kind", a.Kind, b.Kind);
            print("IsMuted", a.IsMuted, b.IsMuted);
            std::cerr << "    track " << t << " notifies file=" << a.Notifies.size() << " memory=" << b.Notifies.size() << '\n';
            for (size_t n = 0; n < (std::min)(a.Notifies.size(), b.Notifies.size()); ++n)
            {
                const auto& x = a.Notifies[n];
                const auto& y = b.Notifies[n];
                print("Name", x.Name, y.Name);
                print("TriggerTime", x.TriggerTime, y.TriggerTime);
                print("Duration", x.Duration, y.Duration);
                print("Type", x.Type, y.Type);
                print("SocketBoneName", x.SocketBoneName, y.SocketBoneName);
                print("OffsetPosition", x.OffsetPosition, y.OffsetPosition);
                print("OffsetRotation", x.OffsetRotation, y.OffsetRotation);
                print("ParticleEffectPath", x.ParticleEffectPath, y.ParticleEffectPath);
                print("ParticleColor", x.ParticleColor, y.ParticleColor);
                print("ParticleSize", x.ParticleSize, y.ParticleSize);
                print("ParticleSpeed", x.ParticleSpeed, y.ParticleSpeed);
                print("ParticleLifetime", x.ParticleLifetime, y.ParticleLifetime);
                print("BurstCount", x.BurstCount, y.BurstCount);
                print("SoundPath", x.SoundPath, y.SoundPath);
                print("SoundVolume", x.SoundVolume, y.SoundVolume);
                print("EventTag", x.EventTag, y.EventTag);
                print("VFXPath", x.VFXPath, y.VFXPath);
                print("VFXScale", x.VFXScale, y.VFXScale);
                print("AttachToSocket", x.AttachToSocket, y.AttachToSocket);
                print("VFXPlayRate", x.VFXPlayRate, y.VFXPlayRate);
                print("AutoDestroy", x.AutoDestroy, y.AutoDestroy);
            }
        }
    }

    bool CheckTimelineRelocation(const fs::path& assets, const fs::path& recovery)
    {
        using Validator = Editor::AssetReferenceValidator;
        using Path = Engine::PlatformPath;
        auto& manager = Engine::ResourceManager::Get();
        const auto scenario = assets / L"TimelineScene.bamscene.json";
        const auto folder = assets / L"TimelineDependencies";
        const auto target = assets / L"타임라인 이동";
        const auto timeline = folder / L"Attack.actiontimeline.json";
        const auto model = folder / L"Actor.bammodel";
        const auto sound = folder / L"Hit.wav";
        const auto vfx = folder / L"Impact.bamvfx";
        const auto particle = folder / L"Impact.bameffect";
        fs::create_directory(folder);
        fs::create_directory(recovery);
        const auto uri = [](const fs::path& path) { return Engine::Unicode::WideToUtf8(Path::ToVirtualUri(path)); };
        // 실패 단계를 남겨 실행 결과만으로 원인을 구분한다.
        const auto fail = [](const char* step) { std::cerr << "  timeline relocation: " << step << '\n'; return false; };

        if (!WriteFixture(scenario, R"({"Scene":{"Components":[
            {"Type":"Engine::ActionTimelineComponent","Data":{"timelinePath":"Resources/TimelineDependencies/Attack.actiontimeline.json"}},
            {"Type":"Custom::Component","Data":{"timelinePath":"Project://TimelineDependencies/Attack.actiontimeline.json"}}
            ]}})") || !WriteFixture(model, "{}") || !WriteFixture(sound, "") || !WriteFixture(vfx, "{}") ||
            !WriteFixture(particle, "{}")) return fail("fixture write");

        std::unique_ptr<Engine::Resource> fixture(Engine::ActionTimelineAsset::CreateEmpty());
        auto& source = static_cast<Engine::ActionTimelineAsset&>(*fixture);
        source.SetModelPath(uri(model));
        auto& notify = source.GetNotifyTracks().emplace_back().Notifies.emplace_back();
        notify.SoundPath = uri(sound);
        notify.VFXPath = uri(vfx);
        notify.ParticleEffectPath = uri(particle);
        notify.EventTag = uri(sound);
        if (!source.SaveToFile(uri(timeline))) return fail("timeline save");

        auto handle = Engine::ResourceHandle<Engine::ActionTimelineAsset>(manager.LoadFile(uri(timeline)));
        auto* loaded = handle.Get();
        if (!loaded) return fail("timeline load through ResourceManager");
        const auto originalTimeline = ReadFixture(timeline);
        const auto originalScene = ReadFixture(scenario);
        const std::vector<Editor::AssetPathMove> changes{ { folder, target } };
        std::vector<Editor::AssetReferenceEdit> edits;
        const auto impact = Validator::AnalyzeMove({ folder });
        if (!impact.IsComplete || impact.References.size() != 5)
        {
            std::cerr << "  timeline relocation: complete=" << impact.IsComplete << " references=" << impact.References.size() << " (expected 5)\n";
            return false;
        }
        if (!ExpectValidBuildScene(scenario)) return fail("scene build validation before move");
        if (!Validator::PrepareMoveReferences(changes, edits) || edits.size() != 2)
        {
            std::cerr << "  timeline relocation: prepared edits=" << edits.size() << " (expected 2)\n";
            return false;
        }

        const auto checkPaths = [&](const fs::path& directory)
        {
            const auto& movedNotify = loaded->GetNotifyTracks().front().Notifies.front();
            return handle.Get() == loaded && loaded->GetModelPath() == uri(directory / model.filename()) &&
                movedNotify.SoundPath == uri(directory / sound.filename()) && movedNotify.VFXPath == uri(directory / vfx.filename()) &&
                movedNotify.ParticleEffectPath == uri(directory / particle.filename()) && movedNotify.EventTag == uri(sound);
        };
        bool attempted = false;
        if (manager.RelocateFileResources(changes, [&]() { attempted = true; return false; }) || !attempted)
            return fail("failed file move must be rejected after the move callback runs");
        if (!checkPaths(folder)) return fail("paths changed after a rejected move");
        if (ReadFixture(timeline) != originalTimeline) return fail("timeline file changed after a rejected move");

        const auto replay = [&](bool forward)
        {
            const auto& before = forward ? folder : target;
            const auto& after = forward ? target : folder;
            return manager.RelocateFileResources({ { before, after } }, [&]()
            {
                fs::rename(before, after);
                if (Validator::ApplyMoveReferences(edits, forward, recovery) == Editor::EAssetReferenceWriteResult::Success)
                    return true;
                fs::rename(after, before);
                return false;
            });
        };
        const auto movedTimeline = target / timeline.filename();
        if (!replay(true)) return fail("first forward move");
        if (!ExpectValidBuildScene(scenario)) return fail("scene build validation after move");
        if (!checkPaths(target)) return fail("in-memory timeline paths after move");
        if (manager.FindHandleByFilePath(movedTimeline) != handle.GetRawHandle()) return fail("handle lookup by moved path");
        if (!source.LoadFromFile(uri(movedTimeline))) return fail("reload moved timeline file");
        if (source.GetModelPath() != loaded->GetModelPath()) return fail("moved file model path differs from memory");
        if (source.GetNotifyTracks() != loaded->GetNotifyTracks())
        {
            ReportNotifyDifferences(source.GetNotifyTracks(), loaded->GetNotifyTracks());
            return fail("moved file notify tracks differ from memory");
        }
        const auto movedScene = ReadFixture(scenario);
        const auto movedContents = ReadFixture(movedTimeline);
        if (movedScene.find(uri(timeline)) == std::string::npos) return fail("scene no longer contains the original timeline URI");
        if (movedScene.find(uri(movedTimeline)) == std::string::npos) return fail("scene does not contain the moved timeline URI");

        if (!replay(false)) return fail("move back");
        if (!checkPaths(folder)) return fail("in-memory timeline paths after moving back");
        if (ReadFixture(scenario) != originalScene) return fail("scene text after moving back");
        if (ReadFixture(timeline) != originalTimeline) return fail("timeline text after moving back");
        if (!replay(true)) return fail("second forward move");
        if (!checkPaths(target)) return fail("in-memory timeline paths after second move");
        if (ReadFixture(scenario) != movedScene) return fail("scene text after second move");
        if (ReadFixture(movedTimeline) != movedContents) return fail("timeline text after second move");
        return true;
    }
}

int RunAssetReferenceChecks()
{
    if (!CheckReferenceTimings()) return 57;
    using Editor::AssetReferenceValidator;
    if (!AssetReferenceValidator::IsReferenceDocumentPath(L"씬.BAMSCENE.JSON") ||
        !AssetReferenceValidator::IsReferenceDocumentPath(L"Controller.ANIMATOR") ||
        !AssetReferenceValidator::IsReferenceDocumentPath(L"Controller.bamanimator") ||
        !AssetReferenceValidator::IsReferenceDocumentPath(L"Timeline.ACTIONTIMELINE") ||
        AssetReferenceValidator::IsReferenceDocumentPath(L"Material.bammat.json.tmp") ||
        AssetReferenceValidator::IsReferenceDocumentPath(L"Texture.png"))
        return 55;

    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto root = fs::temp_directory_path() / ("BamAssetReferenceCheck-" + std::to_string(stamp));
    if (!fs::create_directory(root))
        return 1;
    const Fixture fixture{ root };

    const auto assets = root / "Assets";
    const auto materials = assets / "Materials";
    const auto engine = root / "EngineResources";
    const auto legacy = root / "Resources";
    fs::create_directory(assets);
    fs::create_directory(materials);
    fs::create_directory(engine);
    fs::create_directory(legacy);
    Engine::PlatformPath::SetProjectRoot(root);
    Engine::PlatformPath::SetProjectAssetRoot(assets);
    Engine::PlatformPath::SetEngineResourceRoot(engine);
    Engine::PlatformPath::RegisterVirtualScheme({ L"Editor", root / "EditorResources", true, true });

    if (!CheckBundleBuildDependencies(assets))
        return 75;

    const auto scene = assets / "Sample.bamscene.json";
    const auto material = materials / "Brick.bammat.json";
    const auto texture = materials / L"벽.png";
    const auto invalid = assets / "Invalid.bamprefab.json";
    const auto lua = assets / "PackagedProbe.lua";
    const auto luaScene = assets / "PackagedProbe.bamscene.json";
    if (!WriteFixture(lua, "function OnCreate() end") ||
        !WriteFixture(luaScene, R"({"Scene":{"Entities":[{"Components":[{"Type":"Engine::NativeScriptComponent","Data":{"luaScriptFile":"Project://PackagedProbe.lua"}}]}]}})"))
        return 74;
    std::vector<fs::path> luaDependencies;
    if (!AssetReferenceValidator::ValidateBuildScene(luaScene, &luaDependencies).empty() ||
        std::ranges::find(luaDependencies, fs::canonical(lua)) == luaDependencies.end() ||
        !fs::remove(lua) || !fs::remove(luaScene))
        return 74;
    fs::path renamed;
    using Editor::ContentBrowser::GetRenameBaseName;
    using Editor::ContentBrowser::TryBuildRenamePath;
    if (GetRenameBaseName(material, false) != "Brick" ||
        GetRenameBaseName(assets / "Folder.old", true) != "Folder.old" ||
        GetRenameBaseName(materials / "Brick.BAMMAT.JSON", false) != "Brick" ||
        !TryBuildRenamePath(material, false, "새 머티리얼", renamed) ||
        renamed != materials / L"새 머티리얼.bammat.json" ||
        !TryBuildRenamePath(material, false, "Other.bammat.json", renamed) ||
        renamed != materials / "Other.bammat.json" ||
        !TryBuildRenamePath(assets / "Folder.old", true, "Folder.new", renamed) ||
        renamed != assets / "Folder.new")
        return 29;
    for (const char* invalidName : { "", ".", "..", "../outside", "bad\\name", "bad:name", "bad?name",
        "trailing.", "trailing ", "CON", "nul.txt", "CON .txt", "COM1", "Lpt9.backup", "COM¹" })
    {
        if (TryBuildRenamePath(material, false, invalidName, renamed))
            return 30;
    }
    if (TryBuildRenamePath(material, false, std::string(256, 'a'), renamed))
        return 34;
    if (!WriteFixture(scene, R"({"Scene":{"Material":{"AssetPath":"Resources/Materials/Brick.bammat.json"}}})") ||
        !WriteFixture(material, R"({"Texture":{"AssetKey":"Project://Materials/벽.png","AssetPath":"old.png"},
            "AnotherUse":{"AssetPath":"Asset://Materials/벽.png"},"Unset":{"Null":true,"AssetPath":"unused.png"},
            "Metadata":{"Path":"not-a-reference.png"}})") ||
        !WriteFixture(texture, "") ||
        !WriteFixture(engine / "builtIn.png", "") ||
        !WriteFixture(assets / "Broken.bamprefab.json", R"({"Texture":{"AssetPath":"Project://missing.png"}})") ||
        !WriteFixture(assets / "EngineUser.bammat.json", R"({"Texture":{"AssetPath":"Engine://builtIn.png"}})") ||
        !WriteFixture(invalid, "{") ||
        !WriteFixture(legacy / "Ignored.bamscene.json", R"({"Texture":{"AssetPath":"ignored.png"}})"))
        return 2;

    Editor::AssetReferenceScanTiming scanTiming;
    Editor::AssetReferenceScanIndex scanIndex;
    const auto scan = Editor::AssetReferenceValidator::ScanProject(&scanTiming, &scanIndex);
    if (scanTiming.Directories != 2 || scanTiming.Documents != 5 ||
        scanTiming.References != scan.References.size() || scanTiming.Issues != scan.Issues.size())
        return 67;
    const auto uses = [&](const fs::path& user, const fs::path& asset)
    {
        const auto canonicalUser = fs::canonical(user);
        const auto canonicalAsset = fs::canonical(asset);
        return std::ranges::count_if(scan.References, [&](const auto& reference)
        {
            return reference.Source == canonicalUser && reference.Target == canonicalAsset;
        });
    };
    if (scan.References.size() != 3 || uses(scene, material) != 1 || uses(material, texture) != 1 ||
        uses(assets / "EngineUser.bammat.json", engine / "builtIn.png") != 1)
    {
        std::cerr << "Expected three distinct scene, material and engine asset links.\n";
        return 3;
    }

    using Issue = Editor::EAssetReferenceIssueType;
    if (scan.Issues.size() != 2 ||
        !std::ranges::any_of(scan.Issues, [](const auto& issue)
            { return issue.IssueType == Issue::MissingFile && issue.TargetReference == "Project://missing.png"; }) ||
        !std::ranges::any_of(scan.Issues, [](const auto& issue)
            { return issue.IssueType == Issue::UnreadableDocument && issue.SourceFile.filename() == "Invalid.bamprefab.json"; }))
    {
        std::cerr << "Expected only the missing reference and unreadable JSON.\n";
        return 4;
    }

    Editor::AssetReferenceChanges changes;
    changes.ObserveFile(assets / ".archive-save-100-0", true, true);
    changes.ObserveFile(assets / ".archive-save-100-0" / "document.tmp", true, true);
    if (!changes.Empty()) return 68;
    changes.ObserveFile(scene, true, true);
    changes.ObserveFile(scene, true, false);
    if (changes.RequiresFullScan || changes.Documents.size() != 1) return 68;

    const auto originalScene = ReadFixture(scene);
    if (!WriteFixture(scene, R"({"Scene":{"Texture":{"AssetPath":"Project://missing-after-save.png"},
        "Valid":{"AssetPath":"Asset://Materials/벽.png"}}})"))
        return 69;
    auto refreshed = scan;
    Editor::AssetReferenceScanDelta delta;
    if (!AssetReferenceValidator::RefreshProjectDocuments(scanIndex, changes.Documents, refreshed, delta, &scanTiming) ||
        scanTiming.Documents != 1 || scanTiming.Directories != 0 ||
        delta.FirstAddedIssue != scan.Issues.size() || !delta.RemovedIssues.empty() ||
        delta.RemovedReferences.size() != 1 || delta.AddedReferences.size() != 1 ||
        delta.RemovedReferences.front().Source != fs::canonical(scene) ||
        delta.RemovedReferences.front().Target != fs::canonical(material) ||
        delta.AddedReferences.front().Source != fs::canonical(scene) ||
        delta.AddedReferences.front().Target != fs::canonical(texture))
        return 69;

    const auto rescanned = AssetReferenceValidator::ScanProject();
    if (rescanned.References.size() != 3 || rescanned.Issues.size() != 3 ||
        rescanned.References.size() != refreshed.References.size() || rescanned.Issues.size() != refreshed.Issues.size() ||
        !std::ranges::all_of(refreshed.References, [&](const auto& link)
        {
            return std::ranges::any_of(rescanned.References, [&](const auto& other)
            {
                return link.Source == other.Source && link.Target == other.Target;
            });
        }) || !std::ranges::all_of(refreshed.Issues, [&](const auto& issue)
        {
            return std::ranges::any_of(rescanned.Issues, [&](const auto& other)
            {
                return issue.SourceFile == other.SourceFile && issue.TargetReference == other.TargetReference &&
                    issue.IssueType == other.IssueType;
            });
        }))
        return 69;

    const auto newDocument = assets / "NewDocument.json";
    if (!WriteFixture(newDocument, "{}")) return 70;
    auto withNewDocument = changes;
    withNewDocument.ObserveFile(newDocument, true, true);
    if (AssetReferenceValidator::RefreshProjectDocuments(scanIndex, withNewDocument.Documents, refreshed, delta) ||
        refreshed.References.size() != 3 || refreshed.Issues.size() != 3 ||
        delta.RemovedReferences.size() != 1 || delta.AddedReferences.size() != 1)
        return 70;
    if (!fs::remove(newDocument) || !WriteFixture(scene, originalScene)) return 70;

    // Restoring the scene while re-reading an unchanged material must not emit the material's link.
    changes.ObserveFile(material, true, false);
    if (!AssetReferenceValidator::RefreshProjectDocuments(scanIndex, changes.Documents, refreshed, delta) ||
        delta.RemovedIssues.size() != 1 || delta.RemovedIssues.front().PreviousIndex != scan.Issues.size() ||
        delta.RemovedIssues.front().IssueType != Issue::MissingFile || delta.RemovedIssues.front().CanAutoFix ||
        delta.FirstAddedIssue != scan.Issues.size() || refreshed.Issues.size() != scan.Issues.size() ||
        delta.RemovedReferences.size() != 1 || delta.AddedReferences.size() != 1 ||
        delta.RemovedReferences.front().Target != fs::canonical(texture) ||
        delta.AddedReferences.front().Target != fs::canonical(material))
        return 72;
    if (!AssetReferenceValidator::RefreshProjectDocuments(scanIndex, changes.Documents, refreshed, delta) ||
        !delta.RemovedIssues.empty() || delta.FirstAddedIssue != refreshed.Issues.size() ||
        !delta.RemovedReferences.empty() || !delta.AddedReferences.empty())
        return 73;

    changes.ObserveFile(texture, true, true);
    if (!changes.RequiresFullScan || !changes.Documents.empty()) return 71;
    changes = {};
    changes.ObserveFile(engine / "builtIn.png", false, true);
    if (!changes.RequiresFullScan) return 71;

    std::vector<fs::path> packaged;
    if (!Editor::AssetReferenceValidator::ValidateBuildScene(scene, &packaged).empty() ||
        std::ranges::find(packaged, fs::canonical(material)) == packaged.end() ||
        std::ranges::find(packaged, fs::canonical(texture)) == packaged.end())
    {
        std::cerr << "The package scan must still traverse scene -> material -> texture.\n";
        return 5;
    }

    const auto folderImpact = Editor::AssetReferenceValidator::AnalyzeDeletion({ materials });
    if (folderImpact.IsComplete || folderImpact.References.size() != 1 ||
        folderImpact.References.front().Source != fs::canonical(scene) ||
        folderImpact.References.front().Target != fs::canonical(material))
    {
        std::cerr << "Folder deletion must keep only external usage and report the unreadable document.\n";
        return 6;
    }

    const auto codeMaterial = assets / "CodeOnly.bammat.json";
    const auto codeShader = assets / "CodeOnly.cso";
    if (!WriteFixture(codeShader, "shader fixture") ||
        !WriteFixture(codeMaterial, R"({"m_PixelShaderHandle":{"AssetKey":"Project://CodeOnly.cso","AssetPath":"Project://CodeOnly.cso","Null":false}})") ||
        !Editor::AssetReferenceValidator::ValidateBuildAsset(codeMaterial, &packaged).empty() ||
        std::ranges::find(packaged, fs::canonical(codeShader)) == packaged.end())
    {
        std::cerr << "An explicit runtime material must include its shader without a scene reference.\n";
        return 74;
    }
    if (!fs::remove(codeShader) || Editor::AssetReferenceValidator::ValidateBuildAsset(codeMaterial).empty() ||
        !fs::remove(codeMaterial))
        return 74;

    const auto incompleteMove = Editor::AssetReferenceValidator::AnalyzeMove({ materials });
    if (incompleteMove.IsComplete || incompleteMove.References.size() != 2)
    {
        std::cerr << "Move analysis must keep internal references and report an incomplete scan.\n";
        return 11;
    }

    Editor::AssetReferenceImpact incompletePlan;
    std::vector<Editor::AssetReferenceEdit> discardedEdits;
    if (Editor::AssetReferenceValidator::PrepareMoveReferences({ { materials, assets / L"MovedMaterials" } },
        discardedEdits, &incompletePlan) || incompletePlan.IsComplete || incompletePlan.References.size() != 2 ||
        !discardedEdits.empty()) return 53;

    const auto emptyFolder = assets / L"EmptyFolderMove";
    if (!fs::create_directory(emptyFolder))
        return 74;
    const auto emptyFolderDeletion = Editor::AssetReferenceValidator::AnalyzeDeletion({ emptyFolder });
    if (emptyFolderDeletion.IsComplete || !emptyFolderDeletion.References.empty())
    {
        std::cerr << "Empty folder deletion must preserve the project scan's incomplete status.\n";
        return 74;
    }

    Editor::AssetReferenceImpact emptyFolderImpact;
    std::vector<Editor::AssetReferenceEdit> emptyFolderEdits;
    if (!Editor::AssetReferenceValidator::PrepareMoveReferences(
        { { emptyFolder, assets / L"RenamedEmptyFolder" } }, emptyFolderEdits, &emptyFolderImpact) ||
        !emptyFolderImpact.IsComplete || !emptyFolderImpact.References.empty() || !emptyFolderEdits.empty())
    {
        std::cerr << "An empty folder move must not depend on unrelated unreadable project documents.\n";
        return 74;
    }
    const auto emptyFolderRecheck = Editor::AssetReferenceValidator::AnalyzeMove({ emptyFolder });
    if (!emptyFolderRecheck.IsComplete || !emptyFolderRecheck.References.empty())
    {
        std::cerr << "An empty folder move recheck must not scan unrelated project documents.\n";
        return 74;
    }

    if (!fs::remove(invalid))
        return 7;
    const auto textureImpact = Editor::AssetReferenceValidator::AnalyzeDeletion({ texture });
    if (!textureImpact.IsComplete || textureImpact.References.size() != 1 ||
        textureImpact.References.front().Source != fs::canonical(material) ||
        textureImpact.References.front().Target != fs::canonical(texture))
    {
        std::cerr << "A complete scan must report the material that uses the selected texture.\n";
        return 8;
    }

    const auto groupImpact = Editor::AssetReferenceValidator::AnalyzeDeletion({ scene, materials });
    if (!groupImpact.IsComplete || !groupImpact.References.empty())
    {
        std::cerr << "References between files being deleted together do not affect surviving assets.\n";
        return 9;
    }

    const auto groupMove = Editor::AssetReferenceValidator::AnalyzeMove({ scene, materials, texture });
    if (!groupMove.IsComplete || groupMove.References.size() != 2 ||
        !std::ranges::any_of(groupMove.References, [&](const auto& link)
            { return link.Source == fs::canonical(material) && link.Target == fs::canonical(texture); }))
    {
        std::cerr << "Moving a document with its dependencies must still report their stored references once.\n";
        return 12;
    }

    const auto textureMove = Editor::AssetReferenceValidator::AnalyzeMove({ texture });
    if (!textureMove.IsComplete || textureMove.References.size() != 1 ||
        textureMove.References.front().Source != fs::canonical(material))
        return 13;

    const auto unusedMove = Editor::AssetReferenceValidator::AnalyzeMove({ scene });
    if (!unusedMove.IsComplete || !unusedMove.References.empty())
        return 14;

    const auto missingTarget = Editor::AssetReferenceValidator::AnalyzeDeletion({ assets / "missing.png" });
    if (missingTarget.IsComplete)
    {
        std::cerr << "A deleted selection target must not produce a complete empty result.\n";
        return 10;
    }
    if (Editor::AssetReferenceValidator::AnalyzeMove({ assets / "missing.png" }).IsComplete)
        return 15;

    const auto destination = assets / L"옮긴 폴더";
    fs::create_directory(destination);
    const auto controller = assets / "Walk.bamanimator";
    if (!WriteFixture(controller, "\xEF\xBB\xBF" R"({"Clip":{"AssetPath":"Project://Materials/벽.png"}})") ||
        !WriteFixture(scene, R"({"Scene":{"Material":{"AssetPath":"Resources/Materials/Brick.bammat"},
            "Components":[{"Type":"Engine::AnimatorComponent","Data":{"controllerPath":"Project://Walk.bamanimator"}}],
            "Note":"Project://Materials/벽.png","Id":18446744073709551615,"Negative":-9223372036854775808}})"))
        return 16;

    using Validator = Editor::AssetReferenceValidator;
    if (!ExpectValidBuildScene(scene))
    {
        std::cerr << "Legacy Resources/*.bammat aliases must resolve before planning the move.\n";
        return 49;
    }
    const std::vector<Editor::AssetPathMove> moves{
        { materials, destination / "Materials" }, { controller, destination / controller.filename() }
    };
    std::vector<Editor::AssetReferenceEdit> edits;
    if (!Validator::PrepareMoveReferences(moves, edits) || edits.size() != 3)
    {
        std::cerr << "A folder/controller move must prepare all three referencing documents.\n";
        return 17;
    }
    const auto sceneBefore = ReadFixture(scene);
    const auto materialBefore = ReadFixture(material);
    const auto controllerBefore = ReadFixture(controller);
    const auto recovery = root / "Recovery";
    fs::create_directory(recovery);

    // An external edit after confirmation must reject the whole operation.
    WriteFixture(scene, "{\"external\":true}");
    if (Validator::ValidateMoveReferences(edits, true))
        return 18;
    WriteFixture(scene, sceneBefore.c_str());
    if (!Validator::ValidateMoveReferences(edits, true))
        return 19;

    for (const auto& move : moves)
        fs::rename(move.Before, move.After);
    if (Validator::ApplyMoveReferences(edits, true, recovery) != Editor::EAssetReferenceWriteResult::Success)
        return 20;
    const auto sceneAfter = ReadFixture(scene);
    const auto materialAfter = ReadFixture(destination / "Materials/Brick.bammat.json");
    const auto expect = [](bool valid, const char* message)
    {
        if (!valid) std::cerr << message << '\n';
        return valid;
    };
    bool validMove = true;
    validMove &= expect(sceneAfter.find("Project://Materials/벽.png") != std::string::npos, "Unrelated note changed.");
    validMove &= expect(sceneAfter.find("Project://옮긴 폴더/Walk.bamanimator") != std::string::npos,
        "Controller reference was not remapped.");
    validMove &= expect(sceneAfter.find("Project://옮긴 폴더/Materials/Brick.bammat.json") != std::string::npos,
        "Legacy material reference was not remapped.");
    validMove &= expect(sceneAfter.find("18446744073709551615") != std::string::npos, "Unsigned 64-bit ID changed.");
    validMove &= expect(sceneAfter.find("-9223372036854775808") != std::string::npos, "Signed 64-bit value changed.");
    validMove &= expect(materialAfter.find("old.png") == std::string::npos, "Fallback resource path was not remapped.");
    validMove &= expect(materialAfter.find("Project://옮긴 폴더/Materials/벽.png") != std::string::npos,
        "Texture reference was not remapped.");
    validMove &= expect(ReadFixture(destination / controller.filename()).starts_with("\xEF\xBB\xBF"), "BOM changed.");
    validMove &= ExpectValidBuildScene(scene);
    if (!validMove)
    {
        std::cerr << "Only reference fields must change; all moved dependencies must still resolve.\n";
        return 21;
    }

    // Undo restores exact bytes, including the original legacy paths and formatting.
    for (auto move = moves.rbegin(); move != moves.rend(); ++move)
        fs::rename(move->After, move->Before);
    if (Validator::ApplyMoveReferences(edits, false, recovery) != Editor::EAssetReferenceWriteResult::Success ||
        ReadFixture(scene) != sceneBefore || ReadFixture(material) != materialBefore ||
        ReadFixture(controller) != controllerBefore)
        return 22;
    for (const auto& move : moves)
        fs::rename(move.Before, move.After);
    if (Validator::ApplyMoveReferences(edits, true, recovery) != Editor::EAssetReferenceWriteResult::Success ||
        ReadFixture(scene) != sceneAfter)
        return 23;

    // All documents are checked before any write; a changed last document preserves the others.
    const auto controllerAfterPath = destination / controller.filename();
    const auto controllerAfter = ReadFixture(controllerAfterPath);
    for (auto move = moves.rbegin(); move != moves.rend(); ++move)
        fs::rename(move->After, move->Before);
    WriteFixture(controller, "{\"external\":true}");
    if (Validator::ApplyMoveReferences(edits, false, recovery) == Editor::EAssetReferenceWriteResult::Success ||
        ReadFixture(scene) != sceneAfter || ReadFixture(material) != materialAfter)
        return 24;
    WriteFixture(controller, controllerAfter.c_str());

    const auto locked = CreateFileW(controller.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (locked == INVALID_HANDLE_VALUE)
        return 26;
    const auto lockedResult = Validator::ApplyMoveReferences(edits, false, recovery);
    CloseHandle(locked);
    if (lockedResult != Editor::EAssetReferenceWriteResult::Failed || ReadFixture(scene) != sceneAfter ||
        ReadFixture(material) != materialAfter)
        return 27;
    if (Validator::ApplyMoveReferences(edits, false, recovery) != Editor::EAssetReferenceWriteResult::Success)
        return 28;

    // A name change uses the same plan and exact-byte Undo path as a folder move.
    const auto renamedMaterial = materials / L"새 머티리얼.bammat.json";
    if (!Validator::PrepareMoveReferences({ { material, renamedMaterial } }, edits) || edits.size() != 1)
        return 31;
    const auto renameRecovery = root / "RenameRecovery";
    fs::create_directory(renameRecovery);
    fs::rename(material, renamedMaterial);
    if (Validator::ApplyMoveReferences(edits, true, renameRecovery) != Editor::EAssetReferenceWriteResult::Success ||
        !Validator::ValidateBuildScene(scene).empty())
        return 32;
    fs::rename(renamedMaterial, material);
    if (Validator::ApplyMoveReferences(edits, false, renameRecovery) != Editor::EAssetReferenceWriteResult::Success ||
        ReadFixture(scene) != sceneBefore)
        return 33;

    if (!WriteFixture(invalid, "{") || Validator::PrepareMoveReferences({ { scene, destination / scene.filename() } }, edits))
        return 25;

    if (!Engine::ResourceManager::Create())
        return 35;
    struct ResourceScope { ~ResourceScope() { Engine::ResourceManager::Destroy(); } } resources;
    auto& manager = Engine::ResourceManager::Get();
    const auto oldKey = Engine::PlatformPath::ToVirtualUri(material);
    const auto newKey = Engine::PlatformPath::ToVirtualUri(renamedMaterial);
    auto* probe = new RelocationProbe();
    probe->SetPath(oldKey);
    probe->IncreaseVersion();
    auto live = manager.AddResource<Engine::Resource>(oldKey, probe);
    const auto raw = live.GetRawHandle();
    const std::vector<Engine::FilePathChange> renamePaths{ { material, renamedMaterial } };
    auto editorPath = material;
    auto editorUtf8 = Engine::Unicode::WideToUtf8(material.wstring());
    auto controllerUri = Engine::Unicode::WideToUtf8(oldKey);
    bool applied = false;
    Editor::AssetPathRelocation editorChanges(renamePaths, { scene });
    editorChanges.Add(editorPath);
    editorChanges.AddUtf8(editorUtf8);
    editorChanges.AddUtf8(controllerUri, true);
    editorChanges.AfterCommit([&]() { applied = true; });
    if (editorPath != material || controllerUri != Engine::Unicode::WideToUtf8(oldKey) || applied ||
        !editorChanges.Rewrites(scene) || editorChanges.Affects(materials / L"Other.bammat.json"))
        return 41;

    bool called = false;
    if (manager.RelocateFileResources(renamePaths, [&]() { called = true; return false; }) || !called ||
        manager.FindHandleByKey(oldKey) != raw || live.Get() != probe || probe->GetPath() != oldKey)
        return 36;

    auto collision = manager.AddResource<Engine::Resource>(newKey, new RelocationProbe());
    called = false;
    if (manager.RelocateFileResources(renamePaths, [&]() { called = true; return true; }) || called ||
        manager.FindHandleByKey(oldKey) != raw)
        return 37;
    manager.DestroyResource(collision.GetRawHandle());
    collision.Reset();

    auto* destinationProbe = new RelocationProbe();
    destinationProbe->SetPath(newKey);
    auto physicalCollision = manager.AddResource<Engine::Resource>(L"CachedDestination", destinationProbe);
    called = false;
    if (manager.RelocateFileResources(renamePaths, [&]() { called = true; return true; }) || called)
        return 42;
    if (manager.RelocateFileResources({ { assets / L"Uncached.bammat.json", renamedMaterial } },
        [&]() { called = true; return true; }) || called)
        return 48;
    manager.DestroyResource(physicalCollision.GetRawHandle());
    physicalCollision.Reset();
    probe->AllowRelocation = false;
    if (manager.RelocateFileResources(renamePaths, [&]() { called = true; return true; }) || called)
        return 43;
    probe->AllowRelocation = true;

    if (!manager.RelocateFileResources(renamePaths, [&]() { fs::rename(material, renamedMaterial); return true; }) ||
        live.Get() != probe || live.GetRawHandle() != raw || manager.FindHandleByKey(newKey) != raw ||
        manager.FindHandleByKey(oldKey).IsValid() || probe->GetPath() != newKey || probe->GetVersion() != 1)
        return 38;
    editorChanges.Apply();
    if (!applied || editorPath != Engine::PlatformPath::Normalize(renamedMaterial) ||
        editorUtf8 != Engine::Unicode::WideToUtf8(Engine::PlatformPath::Normalize(renamedMaterial).wstring()) ||
        controllerUri != Engine::Unicode::WideToUtf8(newKey))
        return 44;
    if (!manager.RelocateFileResources({ { renamedMaterial, material } },
        [&]() { fs::rename(renamedMaterial, material); return true; }) || manager.FindHandleByKey(oldKey) != raw)
        return 39;

    auto* customProbe = new RelocationProbe();
    customProbe->SetPath(Engine::PlatformPath::ToVirtualUri(texture));
    auto custom = manager.AddResource<Engine::Resource>(L"SemanticTextureKey", customProbe);
    const auto newTexture = destination / texture.filename();
    if (!manager.RelocateFileResources({ { texture, newTexture } },
        [&]() { fs::rename(texture, newTexture); return true; }) || customProbe->GetKey() != L"SemanticTextureKey" ||
        manager.FindHandleByFilePath(newTexture) != custom.GetRawHandle() || custom.Get() != customProbe)
        return 40;
    // Path lookup must ignore name casing and still reject the same file name in another directory.
    auto upperName = newTexture.filename().wstring();
    std::transform(upperName.begin(), upperName.end(), upperName.begin(), ::towupper);
    if (manager.FindHandleByFilePath(newTexture.parent_path() / upperName) != custom.GetRawHandle() ||
        manager.FindHandleByFilePath(destination / L"OtherFolder" / newTexture.filename()).IsValid())
        return 58;

    // Prefixes compare by component, support directory casing, and never match a sibling name.
    const auto remapped = Engine::PlatformPath::RemapFilePath(material,
        { { materials / L"", destination / L"Materials" } });
    if (!Engine::PlatformPath::IsSamePath(remapped, destination / L"Materials" / material.filename()) ||
        Engine::PlatformPath::IsFilePathAffected(assets / L"MaterialsExtra/a.png", { { materials, destination } }))
        return 45;

    // Case-only metadata changes also update the lookup hash, then reverse without replacing the object.
    auto upperPath = material.parent_path() / L"BRICK.BAMMAT.JSON";
    if (!manager.RelocateFileResources({ { material, upperPath } }, []() { return true; }) || live.Get() != probe ||
        manager.FindHandleByFilePath(upperPath) != raw || manager.FindHandleByKey(oldKey).IsValid())
        return 46;
    if (!manager.RelocateFileResources({ { upperPath, material } }, []() { return true; }) ||
        manager.FindHandleByKey(oldKey) != raw)
        return 47;
    if (!fs::remove(invalid) || !Engine::ReflectionRegistry::Create()) return 50;
    struct ReflectionScope { ~ReflectionScope() { Engine::ReflectionRegistry::Destroy(); } } reflection;
    if (!CheckTimelineRelocation(assets, root / L"TimelineRecovery")) return 51;
    if (!CheckPrefabGraphRelocation(assets, root / L"PrefabGraphRecovery")) return 52;
    if (!CheckReferenceRepair(assets)) return 56;
    if (!CheckAssetIdReferenceResolution(assets)) return 75;
    if (!CheckLegacyReferenceMigrationPreview(assets)) return 76;
    if (!CheckResourceMigrationLoaderRoundTrip(assets)) return 77;
    if (!CheckSceneMigrationLoaderRoundTrip(assets)) return 78;
    if (!CheckSceneResourceReferencesMigration(assets)) return 79;
    if (!CheckSpriteRendererHandleMigration(assets)) return 80;
    if (!CheckUnifiedSceneMigration(assets)) return 81;
    if (!CheckProjectReferenceMigrationApply(assets)) return 82;
    if (!CheckMigrationLookupNotReadyAndIdIssuance(assets)) return 83;
    if (!CheckIdentityMoveScanGate(assets)) return 84;
    return 0;
}

int main()
{
    const int result = RunAssetReferenceChecks();
    if (result != 0)
        std::cerr << "AssetReferenceCheck failed at check " << result << ".\n";
    return result;
}
