#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace Editor
{
    struct ClientPackageHygieneOptions
    {
        bool RequireThirdPartyNotices = true;
        bool RequireLicenseFile = false;
        std::size_t MaxJsonScanBytes = 8u * 1024u * 1024u;
    };

    struct ClientPackagePathLeak
    {
        std::string RelativeFile;
        std::string MatchedSnippet;
    };

    struct ClientPackageHygieneReport
    {
        bool HasThirdPartyNotices = false;
        bool HasLicenseFile = false;
        std::size_t ScannedFiles = 0;
        std::size_t ScannedTextFiles = 0;
        std::vector<std::string> MissingLegalFiles;
        std::vector<std::string> ForbiddenArtifacts;
        std::vector<ClientPackagePathLeak> AbsolutePathLeaks;

        [[nodiscard]] bool Passed() const noexcept
        {
            return MissingLegalFiles.empty() && ForbiddenArtifacts.empty() && AbsolutePathLeaks.empty();
        }

        [[nodiscard]] std::string FormatFailureSummary() const;
    };

    void StageClientPackageLegalFiles(
        const std::filesystem::path& stagingDirectory,
        const std::filesystem::path& engineRoot,
        const std::filesystem::path& projectRoot,
        const std::filesystem::path& executableDirectory = {});

    [[nodiscard]] ClientPackageHygieneReport VerifyStagedClientPackageHygiene(
        const std::filesystem::path& stagingDirectory,
        const ClientPackageHygieneOptions& options = {});
}
