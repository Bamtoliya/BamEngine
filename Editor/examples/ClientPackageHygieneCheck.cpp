#include "ClientPackageHygiene.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <system_error>

namespace
{
    namespace fs = std::filesystem;

    struct ScopedTempDir
    {
        fs::path Path;
        explicit ScopedTempDir(const std::string& name)
            : Path(fs::temp_directory_path() / name)
        {
            std::error_code ec;
            fs::remove_all(Path, ec);
            fs::create_directories(Path, ec);
        }
        ~ScopedTempDir()
        {
            std::error_code ec;
            fs::remove_all(Path, ec);
        }
    };

    void WriteTextFile(const fs::path& filePath, const std::string& text)
    {
        fs::create_directories(filePath.parent_path());
        std::ofstream out(filePath, std::ios::out | std::ios::binary);
        out << text;
    }

    int Fail(const std::string& reason)
    {
        std::cerr << "[ClientPackageHygieneCheck] FAIL: " << reason << '\n';
        return 1;
    }
}

int main()
{
    ScopedTempDir sandbox("BamEngine_ClientPackageHygieneCheck");
    const fs::path engineRoot = sandbox.Path / "EngineRoot";
    const fs::path projectRoot = sandbox.Path / "ProjectRoot";
    const fs::path staging = sandbox.Path / fs::path(u8"Staging_한글 경로 01");

    WriteTextFile(engineRoot / "THIRD_PARTY_NOTICES.txt", "FreeType Project (www.freetype.org)\nJolt Physics MIT\n");
    WriteTextFile(engineRoot / "LICENSE", "Copyright (c) Bamtoliya. All Rights Reserved.\n");

    // 1. Clean staged package with Korean + space directory name and virtual URIs must pass.
    Editor::StageClientPackageLegalFiles(staging, engineRoot, projectRoot);
    WriteTextFile(staging / ".bam-client-package", "BamEngine Windows Client\nDemoGame.exe\n");
    WriteTextFile(staging / "DemoGame.exe", "MZ");
    WriteTextFile(staging / "Engine.dll", "MZ");
    WriteTextFile(staging / "Plugins/com.bam.avatar/plugin.json",
        R"({"manifestVersion":1,"id":"com.bam.avatar","homepage":"https://github.com/Bamtoliya/BamEngine","modules":[{"id":"BamAvatarRuntime","binary":"Binaries/BamAvatarRuntimePlugin.dll"}]})");
    WriteTextFile(staging / "Plugins/com.bam.avatar/Binaries/BamAvatarRuntimePlugin.dll", "MZ");
    WriteTextFile(staging / "Config/Project.json",
        R"({"Settings":{"SchemaVersion":1,"StartupScenePath":"Scenes/Main.bamscene.json","StartupManifestPath":"Engine://Config/Startup/StartupManifest.json","AssetDirectory":"Assets","EngineResourceDirectory":"Engine/Resources"}})");
    WriteTextFile(staging / "Assets/Scenes/Main.bamscene.json",
        R"({"Scene":{"Name":"Main","Material":"Project://Materials/Default.bammat.json","MountTex":"Mount://Shared/Sky.hdr"}})");

    Editor::ClientPackageHygieneOptions strictOpts{};
    strictOpts.RequireThirdPartyNotices = true;
    strictOpts.RequireLicenseFile = true;

    const auto cleanReport = Editor::VerifyStagedClientPackageHygiene(staging, strictOpts);
    if (!cleanReport.Passed() || !cleanReport.HasThirdPartyNotices || !cleanReport.HasLicenseFile)
        return Fail("Clean staged package failed hygiene check: " + cleanReport.FormatFailureSummary());

    // 2. Missing THIRD_PARTY_NOTICES.txt must fail when required.
    fs::remove(staging / "THIRD_PARTY_NOTICES.txt");
    const auto missingNotices = Editor::VerifyStagedClientPackageHygiene(staging, strictOpts);
    if (missingNotices.Passed() || missingNotices.MissingLegalFiles.empty())
        return Fail("Missing THIRD_PARTY_NOTICES.txt was not rejected.");
    Editor::StageClientPackageLegalFiles(staging, engineRoot, projectRoot);

    // 3. Debug symbols (.pdb) and Editor-only binaries (*EditorPlugin.dll / Editor.exe) must fail.
    WriteTextFile(staging / "Engine.pdb", "PDB");
    WriteTextFile(staging / "Plugins/com.bam.avatar/Binaries/BamAvatarEditorPlugin.dll", "MZ");
    WriteTextFile(staging / "Assets/Scenes/Main.bamscene.json.bamassetid", "id");
    const auto leakedArtifacts = Editor::VerifyStagedClientPackageHygiene(staging, strictOpts);
    if (leakedArtifacts.Passed() || leakedArtifacts.ForbiddenArtifacts.size() != 3)
        return Fail("Forbidden .pdb / *EditorPlugin.dll / .bamassetid artifacts were not all caught.");
    fs::remove(staging / "Engine.pdb");
    fs::remove(staging / "Plugins/com.bam.avatar/Binaries/BamAvatarEditorPlugin.dll");
    fs::remove(staging / "Assets/Scenes/Main.bamscene.json.bamassetid");

    // 4. Personal absolute path leaks (Windows drive paths & POSIX user paths) must fail.
    WriteTextFile(staging / "Config/Project.json",
        R"({"Settings":{"SchemaVersion":1,"LeakedToolchain":"I:/BamtoliyaGithub/BamEngine/Assets/Scenes/Main.bamscene.json"}})");
    const auto winLeak = Editor::VerifyStagedClientPackageHygiene(staging, strictOpts);
    if (winLeak.Passed() || winLeak.AbsolutePathLeaks.size() != 1)
        return Fail("Windows drive absolute path leak (I:/...) was not caught.");

    WriteTextFile(staging / "Config/Project.json",
        R"({"Settings":{"SchemaVersion":1,"LeakedBackslash":"C:\\Users\\developer\\Desktop\\secret.png"}})");
    const auto userLeak = Editor::VerifyStagedClientPackageHygiene(staging, strictOpts);
    if (userLeak.Passed() || userLeak.AbsolutePathLeaks.size() != 1)
        return Fail("Escaped Windows C:\\\\Users\\\\... path leak was not caught.");

    // Restore clean Project.json and re-confirm pass.
    WriteTextFile(staging / "Config/Project.json",
        R"({"Settings":{"SchemaVersion":1,"StartupScenePath":"Scenes/Main.bamscene.json","StartupManifestPath":"Engine://Config/Startup/StartupManifest.json"}})");
    const auto restoredReport = Editor::VerifyStagedClientPackageHygiene(staging, strictOpts);
    if (!restoredReport.Passed())
        return Fail("Restored clean package failed: " + restoredReport.FormatFailureSummary());

    std::cout << "[ClientPackageHygieneCheck] All release hygiene and leak checks passed.\n";
    return 0;
}
