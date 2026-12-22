#include "ClientPackageHygiene.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string_view>
#include <system_error>

#ifdef _WIN32
#include <windows.h>
#endif

namespace Editor
{
    namespace
    {
        namespace fs = std::filesystem;

        std::string ToLowerAscii(std::string_view input)
        {
            std::string out(input);
            std::transform(out.begin(), out.end(), out.begin(),
                [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
            return out;
        }

        std::string GenericUtf8Path(const fs::path& path)
        {
            const auto u8 = path.generic_u8string();
            return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
        }

        bool IsReparsePointPath(const fs::path& path)
        {
#ifdef _WIN32
            const DWORD attrs = GetFileAttributesW(path.c_str());
            if (attrs == INVALID_FILE_ATTRIBUTES) return false;
            return (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
#else
            std::error_code ec;
            return fs::is_symlink(path, ec);
#endif
        }

        bool IsRegularNonReparse(const fs::path& path)
        {
            if (path.empty() || IsReparsePointPath(path)) return false;
            std::error_code ec;
            return fs::is_regular_file(path, ec) && !ec;
        }

        fs::path FindLegalFileInRoots(std::string_view fileName, const std::vector<fs::path>& roots)
        {
            for (const auto& root : roots)
            {
                if (root.empty()) continue;
                const fs::path candidate = root / fs::path(fileName);
                if (IsRegularNonReparse(candidate)) return candidate;
            }
            return {};
        }

        bool IsForbiddenExtension(std::string_view lowerExt)
        {
            constexpr std::string_view kForbiddenExts[] = {
                ".pdb", ".ilk", ".exp", ".lib", ".obj", ".pch", ".idb", ".ipdb", ".iobj",
                ".bamassetid", ".cpp", ".cc", ".cxx", ".c", ".h", ".hpp", ".inl",
                ".hlsl", ".hlsli", ".slang"
            };
            return std::find(std::begin(kForbiddenExts), std::end(kForbiddenExts), lowerExt) != std::end(kForbiddenExts);
        }

        bool IsForbiddenArtifactName(std::string_view lowerFileName)
        {
            constexpr std::string_view kForbiddenNames[] = {
                "editor.exe",
                "bameditor.exe",
                "bamassetworker.exe",
                "bamtool.exe",
                "reflectiongenerator.exe",
                "slangc.exe",
                "dxc.exe",
                "consolepanel.dll",
                "metricspanel.dll",
                "networkprofilerpanel.dll",
                "assetreferencepanel.dll",
                "editorpanellifecycleprobe.dll",
                "rendergraphviewerpanel.dll",
                "sizemappanel.dll"
            };
            if (std::find(std::begin(kForbiddenNames), std::end(kForbiddenNames), lowerFileName) != std::end(kForbiddenNames))
                return true;
            if (lowerFileName.size() > 16 && lowerFileName.ends_with("editorplugin.dll"))
                return true;
            return false;
        }

        bool ShouldScanTextForPathLeaks(const fs::path& relativePath, std::string_view lowerFileName, std::string_view lowerExt)
        {
            if (lowerFileName == ".bam-client-package") return true;
            if (lowerExt == ".bamproject") return true;
            if (lowerExt != ".json") return false;

            const std::string lowerRel = ToLowerAscii(GenericUtf8Path(relativePath));
            if (lowerRel.starts_with("config/") || lowerRel.starts_with("plugins/") ||
                lowerRel.starts_with("assets/") || lowerRel.starts_with("mounts/"))
            {
                return true;
            }
            return relativePath.parent_path().empty();
        }

        bool IsUriSchemeChar(char ch) noexcept
        {
            const auto u = static_cast<unsigned char>(ch);
            return std::isalnum(u) != 0 || ch == '+' || ch == '-' || ch == '.' || ch == '_';
        }

        bool IsPathStopChar(char ch) noexcept
        {
            const auto u = static_cast<unsigned char>(ch);
            return u < 32u || ch == '"' || ch == '\'' || ch == '\r' || ch == '\n' || ch == '\t' || ch == ',' || ch == '}' || ch == ']';
        }

        std::string ExtractPathSnippet(std::string_view text, std::size_t startIndex)
        {
            std::size_t endIndex = startIndex;
            constexpr std::size_t kMaxLen = 96;
            while (endIndex < text.size() && (endIndex - startIndex) < kMaxLen && !IsPathStopChar(text[endIndex]))
                ++endIndex;
            return std::string(text.substr(startIndex, endIndex - startIndex));
        }

        bool FindFirstAbsolutePathLeak(std::string_view text, std::string& outSnippet)
        {
            for (std::size_t i = 0; i < text.size(); ++i)
            {
                const unsigned char ch = static_cast<unsigned char>(text[i]);
                if (std::isalpha(ch) != 0 && i + 2 < text.size() && text[i + 1] == ':')
                {
                    const char sep = text[i + 2];
                    if (sep == '/' || sep == '\\')
                    {
                        const bool partOfScheme = (i > 0 && IsUriSchemeChar(text[i - 1]));
                        if (!partOfScheme)
                        {
                            outSnippet = ExtractPathSnippet(text, i);
                            return true;
                        }
                    }
                }

                if (text[i] == '\\' && i + 3 < text.size() && text[i + 1] == '\\' &&
                    std::isalnum(static_cast<unsigned char>(text[i + 2])) != 0)
                {
                    const bool escapedBackslashAfterDrive = (i >= 2 && text[i - 1] == ':' &&
                        std::isalpha(static_cast<unsigned char>(text[i - 2])) != 0);
                    if (!escapedBackslashAfterDrive)
                    {
                        bool hasShareSlash = false;
                        for (std::size_t k = i + 3; k < std::min(text.size(), i + 64) && !IsPathStopChar(text[k]); ++k)
                        {
                            if (text[k] == '\\' || text[k] == '/')
                            {
                                hasShareSlash = true;
                                break;
                            }
                        }
                        if (hasShareSlash)
                        {
                            outSnippet = ExtractPathSnippet(text, i);
                            return true;
                        }
                    }
                }
            }

            constexpr std::string_view kPosixRoots[] = { "/Users/", "/home/", "/mnt/c/Users/", "/mnt/i/" };
            for (const auto prefix : kPosixRoots)
            {
                const std::size_t pos = text.find(prefix);
                if (pos != std::string_view::npos)
                {
                    if (pos >= 2 && text[pos - 1] == '/' && text[pos - 2] == ':')
                        continue;
                    outSnippet = ExtractPathSnippet(text, pos);
                    return true;
                }
            }

            return false;
        }
    }

    std::string ClientPackageHygieneReport::FormatFailureSummary() const
    {
        if (Passed()) return {};

        std::ostringstream oss;
        oss << "Client package hygiene verification failed:";
        if (!MissingLegalFiles.empty())
        {
            oss << " missing legal file(s) [";
            for (std::size_t i = 0; i < MissingLegalFiles.size(); ++i)
            {
                if (i > 0) oss << ", ";
                oss << MissingLegalFiles[i];
            }
            oss << "];";
        }
        if (!ForbiddenArtifacts.empty())
        {
            oss << " forbidden editor/debug artifact(s) [";
            const std::size_t limit = std::min<std::size_t>(ForbiddenArtifacts.size(), 6);
            for (std::size_t i = 0; i < limit; ++i)
            {
                if (i > 0) oss << ", ";
                oss << ForbiddenArtifacts[i];
            }
            if (ForbiddenArtifacts.size() > limit)
                oss << ", +" << (ForbiddenArtifacts.size() - limit) << " more";
            oss << "];";
        }
        if (!AbsolutePathLeaks.empty())
        {
            oss << " personal/absolute path leak(s) [";
            const std::size_t limit = std::min<std::size_t>(AbsolutePathLeaks.size(), 4);
            for (std::size_t i = 0; i < limit; ++i)
            {
                if (i > 0) oss << ", ";
                oss << AbsolutePathLeaks[i].RelativeFile << " -> '" << AbsolutePathLeaks[i].MatchedSnippet << "'";
            }
            if (AbsolutePathLeaks.size() > limit)
                oss << ", +" << (AbsolutePathLeaks.size() - limit) << " more";
            oss << "];";
        }
        return oss.str();
    }

    void StageClientPackageLegalFiles(
        const std::filesystem::path& stagingDirectory,
        const std::filesystem::path& engineRoot,
        const std::filesystem::path& projectRoot,
        const std::filesystem::path& executableDirectory)
    {
        std::vector<fs::path> searchRoots;
        if (!engineRoot.empty()) searchRoots.push_back(engineRoot);
        if (!projectRoot.empty()) searchRoots.push_back(projectRoot);
        if (!executableDirectory.empty())
        {
            searchRoots.push_back(executableDirectory);
            if (executableDirectory.has_parent_path())
                searchRoots.push_back(executableDirectory.parent_path());
        }

        fs::create_directories(stagingDirectory);

        if (const fs::path noticesSource = FindLegalFileInRoots("THIRD_PARTY_NOTICES.txt", searchRoots); !noticesSource.empty())
            fs::copy_file(noticesSource, stagingDirectory / "THIRD_PARTY_NOTICES.txt", fs::copy_options::overwrite_existing);

        for (const std::string_view licenseCandidate : { std::string_view("LICENSE"), std::string_view("LICENSE.txt"), std::string_view("LICENSE.md") })
        {
            if (const fs::path licenseSource = FindLegalFileInRoots(licenseCandidate, searchRoots); !licenseSource.empty())
            {
                fs::copy_file(licenseSource, stagingDirectory / "LICENSE", fs::copy_options::overwrite_existing);
                break;
            }
        }
    }

    ClientPackageHygieneReport VerifyStagedClientPackageHygiene(
        const std::filesystem::path& stagingDirectory,
        const ClientPackageHygieneOptions& options)
    {
        ClientPackageHygieneReport report;
        std::error_code ec;
        if (!fs::is_directory(stagingDirectory, ec) || ec)
        {
            report.ForbiddenArtifacts.push_back("<staging directory missing>");
            return report;
        }
        if (IsReparsePointPath(stagingDirectory))
        {
            report.ForbiddenArtifacts.push_back("<staging root is a reparse point>");
            return report;
        }

        const fs::path noticesPath = stagingDirectory / "THIRD_PARTY_NOTICES.txt";
        report.HasThirdPartyNotices = IsRegularNonReparse(noticesPath) && fs::file_size(noticesPath, ec) > 0 && !ec;
        if (options.RequireThirdPartyNotices && !report.HasThirdPartyNotices)
            report.MissingLegalFiles.push_back("THIRD_PARTY_NOTICES.txt");

        const fs::path licensePath = stagingDirectory / "LICENSE";
        const fs::path licenseTxtPath = stagingDirectory / "LICENSE.txt";
        report.HasLicenseFile =
            (IsRegularNonReparse(licensePath) && fs::file_size(licensePath, ec) > 0 && !ec) ||
            (IsRegularNonReparse(licenseTxtPath) && fs::file_size(licenseTxtPath, ec) > 0 && !ec);
        if (options.RequireLicenseFile && !report.HasLicenseFile)
            report.MissingLegalFiles.push_back("LICENSE");

        for (auto it = fs::recursive_directory_iterator(stagingDirectory, ec);
             !ec && it != fs::recursive_directory_iterator{}; it.increment(ec))
        {
            const fs::path current = it->path();
            const fs::path rel = current.lexically_relative(stagingDirectory);
            const std::string relUtf8 = GenericUtf8Path(rel);

            if (IsReparsePointPath(current))
            {
                report.ForbiddenArtifacts.push_back(relUtf8 + " (reparse point)");
                it.disable_recursion_pending();
                continue;
            }

            if (it->is_directory(ec)) continue;
            if (!it->is_regular_file(ec)) continue;

            ++report.ScannedFiles;
            const std::string lowerName = ToLowerAscii(GenericUtf8Path(current.filename()));
            const std::string lowerExt = ToLowerAscii(GenericUtf8Path(current.extension()));

            if (IsForbiddenExtension(lowerExt) || IsForbiddenArtifactName(lowerName))
            {
                report.ForbiddenArtifacts.push_back(relUtf8);
                continue;
            }

            if (!ShouldScanTextForPathLeaks(rel, lowerName, lowerExt))
                continue;

            const auto byteSize = it->file_size(ec);
            if (ec || byteSize == 0 || byteSize > options.MaxJsonScanBytes)
                continue;

            std::ifstream input(current, std::ios::in | std::ios::binary);
            if (!input.is_open()) continue;

            const std::string contents{ std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>() };
            ++report.ScannedTextFiles;

            std::string leakSnippet;
            if (FindFirstAbsolutePathLeak(contents, leakSnippet))
                report.AbsolutePathLeaks.push_back({ relUtf8, std::move(leakSnippet) });
        }

        return report;
    }
}
