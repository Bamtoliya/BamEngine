#include "AssetIdentityIndex.h"
#include "AssetIdentityMetadata.h"

#include <fstream>
#include <iostream>
#include <string_view>
#include <vector>

namespace
{
    bool Check(bool condition, std::string_view stage, const std::error_code& error = {})
    {
        if (condition) return true;
        std::cerr << "[FAIL] " << stage;
        if (error)
            std::cerr << " (error " << error.value() << ", " << error.category().name() << ": " << error.message() << ")";
        std::cerr << '\n';
        return false;
    }

    bool CheckResult(Editor::AssetIdentityMetadataResult actual, Editor::AssetIdentityMetadataResult expected,
        std::string_view stage, const std::error_code& error)
    {
        if (actual == expected) return true;
        std::cerr << "[FAIL] " << stage << " (result " << static_cast<int>(actual)
            << ", expected " << static_cast<int>(expected);
        if (error)
            std::cerr << ", error " << error.value() << ", " << error.category().name() << ": " << error.message();
        std::cerr << ")\n";
        return false;
    }
}

#ifdef _WIN32
namespace
{
    bool CheckMetadataFiles()
    {
        namespace fs = std::filesystem;
        using namespace Editor;
        using Result = AssetIdentityMetadataResult;

        std::error_code error;
        Engine::AssetId id;
        if (!Check(Engine::AssetId::Generate(id, error), "generate fixture ID", error)) return false;
        const auto token = id.ToString();
        const auto parent = fs::temp_directory_path(error);
        if (!Check(!error, "get temporary directory", error)) return false;
        const auto root = parent / ("AssetIdentityMetadataCheck-" + token);
        const bool created = fs::create_directory(root, error);
        if (!Check(created && !error, "create fixture directory", error)) return false;

        const auto asset = root / L"나무.bamtex";
        const auto metadata = *GetAssetIdentityMetadataPath(asset);
        struct Cleanup
        {
            fs::path Root;
            fs::path Asset;
            fs::path Metadata;
            ~Cleanup()
            {
                std::error_code ignored;
                fs::remove(Metadata, ignored);
                fs::remove(Asset, ignored);
                fs::remove(Root, ignored);
            }
        } cleanup{ root, asset, metadata };

        {
            std::ofstream file(asset, std::ios::binary);
            file << "asset";
            if (!Check(file.good(), "write fixture asset")) return false;
        }

        fs::path recovery;
        Engine::AssetId decoded = id;
        auto result = ReadAssetIdentityMetadataFile(root, asset, decoded, error);
        if (!CheckResult(result, Result::IoError, "read missing metadata", error) ||
            !Check(static_cast<bool>(error) && decoded == id, "missing metadata error and unchanged output", error)) return false;

        result = CreateAssetIdentityMetadataFile(root, asset, id, error, recovery);
        if (!CheckResult(result, Result::Success, "create metadata", error) ||
            !Check(!error && recovery.empty(), "create metadata outputs", error))
        {
            if (!recovery.empty()) std::wcerr << L"Recovery path: " << recovery.native() << L'\n';
            return false;
        }
        bool foundAsset = false;
        bool foundMetadata = false;
        fs::directory_iterator entry(root, error);
        if (!Check(!error, "open fixture directory", error)) return false;
        const fs::directory_iterator end;
        for (; entry != end; entry.increment(error))
        {
            const auto filename = entry->path().filename();
            if (filename == asset.filename())
                foundAsset = true;
            else if (filename == metadata.filename())
                foundMetadata = true;
            else
            {
                std::wcerr << L"[FAIL] unexpected fixture file: " << entry->path().native() << L'\n';
                return false;
            }
        }
        if (!Check(!error, "enumerate fixture directory", error) ||
            !Check(foundAsset && foundMetadata, "exact asset and metadata filenames")) return false;

        decoded = {};
        result = ReadAssetIdentityMetadataFile(root / "", asset, decoded, error);
        if (!CheckResult(result, Result::Success, "read created metadata", error) ||
            !Check(!error && decoded == id, "created metadata ID", error)) return false;

        Engine::AssetId other;
        if (!Check(Engine::AssetId::Generate(other, error), "generate second ID", error)) return false;
        result = CreateAssetIdentityMetadataFile(root, asset, other, error, recovery);
        if (!CheckResult(result, Result::AlreadyExists, "reject existing metadata", error) ||
            !Check(static_cast<bool>(error) && recovery.empty(), "existing metadata error and cleanup", error))
        {
            if (!recovery.empty()) std::wcerr << L"Recovery path: " << recovery.native() << L'\n';
            return false;
        }
        result = ReadAssetIdentityMetadataFile(root, asset, decoded, error);
        if (!CheckResult(result, Result::Success, "read existing metadata after collision", error) ||
            !Check(decoded == id, "existing metadata preserved", error)) return false;
        result = CreateAssetIdentityMetadataFile(root, parent / "outside.bamtex", id, error, recovery);
        if (!CheckResult(result, Result::InvalidPath, "reject asset outside root", error)) return false;
        Engine::AssetId invalid;
        result = CreateAssetIdentityMetadataFile(root, asset, invalid, error, recovery);
        if (!CheckResult(result, Result::InvalidId, "reject invalid ID", error)) return false;
        result = ReadAssetIdentityMetadataFile(root, asset, decoded, error);
        if (!CheckResult(result, Result::Success, "read metadata after invalid ID", error) ||
            !Check(decoded == id, "metadata preserved after invalid ID", error)) return false;

        {
            std::ofstream file(metadata, std::ios::binary | std::ios::trunc);
            file << std::string(1025, 'x');
            if (!Check(file.good(), "write oversized metadata")) return false;
        }
        result = ReadAssetIdentityMetadataFile(root, asset, decoded, error);
        if (!CheckResult(result, Result::InvalidFormat, "reject oversized metadata", error) ||
            !Check(decoded == id, "oversized metadata leaves ID unchanged")) return false;

        bool ensured = true;
        result = EnsureAssetIdentityMetadataFile(root, asset, decoded, ensured, error);
        if (!CheckResult(result, Result::InvalidFormat, "ensure keeps corrupt metadata", error) ||
            !Check(!ensured, "ensure does not report corrupt metadata as created")) return false;

        fs::remove(metadata, error);
        if (!Check(!error, "remove corrupt metadata", error)) return false;
        result = EnsureAssetIdentityMetadataFile(root, asset, decoded, ensured, error);
        if (!CheckResult(result, Result::Success, "ensure issues missing metadata", error) ||
            !Check(ensured && decoded.IsValid(), "ensure created valid ID")) return false;
        const auto issued = decoded;
        result = EnsureAssetIdentityMetadataFile(root, asset, decoded, ensured, error);
        return CheckResult(result, Result::Success, "ensure reuses metadata", error) &&
            Check(!ensured && decoded == issued, "ensure keeps existing ID");
    }

    bool CheckIssueTree()
    {
        namespace fs = std::filesystem;
        using namespace Editor;

        std::error_code error;
        Engine::AssetId token;
        if (!Check(Engine::AssetId::Generate(token, error), "generate tree token", error)) return false;
        const auto root = fs::temp_directory_path(error) / ("AssetIdentityIssueCheck-" + token.ToString());
        if (!Check(!error && fs::create_directories(root / "sub", error), "create tree fixture", error)) return false;
        struct Cleanup
        {
            fs::path Root;
            ~Cleanup() { std::error_code ignored; fs::remove_all(Root, ignored); }
        } cleanup{ root };

        for (const auto& name : { "a.bamtex", "sub/b.BAMMAT", "sub/c.png", "sub/d.json" })
        {
            std::ofstream file(root / name, std::ios::binary);
            file << "x";
            if (!Check(file.good(), "write tree fixture")) return false;
        }

        auto summary = IssueAssetIdentities(root, root);
        if (!Check(summary.Issued == 2 && summary.Existing == 0 && summary.Failed == 0, "issue tree assets")) return false;
        if (!Check(fs::exists(root / "a.bamtex.bamassetid") && fs::exists(root / "sub/b.BAMMAT.bamassetid"), "tree metadata created") ||
            !Check(!fs::exists(root / "sub/c.png.bamassetid") && !fs::exists(root / "sub/d.json.bamassetid"), "non-bam files skipped"))
            return false;
        summary = IssueAssetIdentities(root, root);
        return Check(summary.Issued == 0 && summary.Existing == 2 && summary.Failed == 0, "second tree issue keeps IDs");
    }

    bool CheckIndexRebuild()
    {
        namespace fs = std::filesystem;
        using namespace Editor;

        std::error_code error;
        Engine::AssetId idA, idB;
        if (!Check(Engine::AssetId::Generate(idA, error) && Engine::AssetId::Generate(idB, error), "generate index IDs", error))
            return false;
        const auto parent = fs::temp_directory_path(error);
        if (!Check(!error, "get temporary directory for index", error)) return false;
        const auto root = parent / ("AssetIdentityIndexCheck-" + idA.ToString());
        const auto sub = root / L"하위";
        if (!Check(fs::create_directory(root, error) && !error, "create index fixture directory", error)) return false;

        std::vector<fs::path> files;
        struct Cleanup
        {
            fs::path Root;
            fs::path Sub;
            std::vector<fs::path>& Files;
            ~Cleanup()
            {
                std::error_code ignored;
                for (const auto& file : Files)
                    fs::remove(file, ignored);
                fs::remove(Sub, ignored);
                fs::remove(Root, ignored);
            }
        } cleanup{ root, sub, files };
        if (!Check(fs::create_directory(sub, error) && !error, "create index fixture subdirectory", error)) return false;

        const auto write = [&](const fs::path& path, const std::string& content)
        {
            files.push_back(path);
            std::ofstream file(path, std::ios::binary);
            file << content;
            return Check(file.good(), "write index fixture file");
        };
        const auto metadataText = [](const Engine::AssetId& id)
        {
            std::string text;
            (void)EncodeAssetIdentityMetadata(id, text);
            return text;
        };

        const auto assetA = root / L"a.bamtex";
        const auto assetB = sub / L"b.bamtex";
        const auto assetC = sub / L"c.bamtex";
        const auto assetBad = root / L"bad.bamtex";
        const auto orphan = root / L"orphan.bamtex.bamassetid";
        if (!write(assetA, "a") || !write(*GetAssetIdentityMetadataPath(assetA), metadataText(idA)) ||
            !write(assetB, "b") || !write(*GetAssetIdentityMetadataPath(assetB), metadataText(idB)) ||
            !write(assetC, "c") || !write(*GetAssetIdentityMetadataPath(assetC), metadataText(idA)) ||
            !write(assetBad, "bad") || !write(*GetAssetIdentityMetadataPath(assetBad), "garbage") ||
            !write(orphan, metadataText(idB)))
            return false;

        AssetIdentityIndex index;
        std::vector<AssetIdentityIssue> issues;
        if (!Check(RebuildAssetIdentityIndex(root, index, issues, error), "rebuild index", error)) return false;

        const auto* pathsA = index.FindAll(idA);
        const auto* found = index.Find(idB);
        if (!Check(index.Size() == 2 && index.DuplicateCount() == 1, "index counts") ||
            !Check(pathsA && pathsA->size() == 2 && !index.Find(idA), "duplicate ID stays ambiguous") ||
            !Check(found && *found == assetB, "unique ID resolves to current path") ||
            !Check(issues.size() == 2, "metadata issues"))
            return false;
        bool sawOrphan = false;
        bool sawInvalid = false;
        for (const auto& issue : issues)
        {
            sawOrphan |= issue.Kind == AssetIdentityIssueKind::OrphanMetadata && issue.MetadataPath == orphan;
            sawInvalid |= issue.Kind == AssetIdentityIssueKind::InvalidMetadata &&
                issue.Result == AssetIdentityMetadataResult::InvalidFormat;
        }
        if (!Check(sawOrphan && sawInvalid, "orphan and invalid metadata classified")) return false;

        AssetIdentityIndex untouched;
        (void)untouched.Add(idB, assetB);
        std::vector<AssetIdentityIssue> failedIssues;
        if (!Check(!RebuildAssetIdentityIndex(root / L"missing", untouched, failedIssues, error) && error &&
            untouched.Find(idB), "failed rebuild keeps previous index", error))
            return false;
        return true;
    }
}
#endif

int main()
{
    using namespace Editor;
    using Result = AssetIdentityMetadataResult;

    Engine::AssetId id;
    if (!Check(Engine::AssetId::TryParse("abcdef01-2345-6789-abcd-ef0123456789", id), "parse fixture ID")) return 1;

    std::string text;
    if (!Check(EncodeAssetIdentityMetadata(id, text) == Result::Success &&
        text == "BamAssetId 1\nabcdef01-2345-6789-abcd-ef0123456789\n", "encode metadata")) return 1;

    Engine::AssetId decoded;
    if (!Check(DecodeAssetIdentityMetadata(text, decoded) == Result::Success && decoded == id, "decode metadata")) return 1;

    const auto expectFailure = [&](std::string_view input, Result expected, std::string_view stage)
    {
        const auto result = DecodeAssetIdentityMetadata(input, decoded);
        return CheckResult(result, expected, stage, {}) && Check(decoded == id, stage);
    };
    if (!expectFailure("BamAssetId 2\nabcdef01-2345-6789-abcd-ef0123456789\n", Result::UnsupportedVersion, "unsupported version") ||
        !expectFailure("BamAssetId x\nabcdef01-2345-6789-abcd-ef0123456789\n", Result::InvalidFormat, "invalid version") ||
        !expectFailure("BamAssetId 1\n00000000-0000-0000-0000-000000000000\n", Result::InvalidId, "empty ID") ||
        !expectFailure("BamAssetId 1\nabcdef01-2345-6789-abcd-ef0123456789", Result::InvalidFormat, "missing newline") ||
        !expectFailure("BamAssetId 1\nabcdef01-2345-6789-abcd-ef0123456789\nextra", Result::InvalidFormat, "trailing data"))
        return 1;

    Engine::AssetId invalid;
    const auto original = text;
    if (!Check(EncodeAssetIdentityMetadata(invalid, text) == Result::InvalidId && text == original,
        "reject invalid ID during encoding")) return 1;

    const std::filesystem::path asset = std::filesystem::path(L"Textures") / L"나무.bamtex";
    const auto metadata = GetAssetIdentityMetadataPath(asset);
    if (!Check(metadata && *metadata == std::filesystem::path(L"Textures") / L"나무.bamtex.bamassetid" &&
        IsAssetIdentityMetadataPath(*metadata) && !GetAssetIdentityMetadataPath(*metadata) &&
        !GetAssetIdentityMetadataPath({}) && !GetAssetIdentityMetadataPath(".") && !GetAssetIdentityMetadataPath(".."),
        "metadata path rules")) return 1;

#ifdef _WIN32
    if (!CheckMetadataFiles() || !CheckIssueTree() || !CheckIndexRebuild()) return 1;
#endif
    std::cout << "AssetIdentityMetadataCheck passed\n";
    return 0;
}
