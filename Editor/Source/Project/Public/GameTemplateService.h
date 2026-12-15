#pragma once

#include "ProjectDescriptor.h"

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Editor
{
    struct GameTemplateManifest
    {
        std::string Id;
        Engine::EProjectTemplate TemplateEnum = Engine::EProjectTemplate::Empty;
        std::string TitleKey;
        std::string DescriptionKey;
        std::string CategoryKey;
        std::string MinEngineVersion;
        std::string StartupSceneUri = "Project://Scenes/Main.bamscene.json";
        std::string LicenseId = "MIT";
        std::vector<std::string> Tags;
        bool RecommendsCppModule = false;
    };

    enum class EGameTemplateError : std::uint8_t
    {
        None = 0,
        InvalidProjectName,
        InvalidTargetDirectory,
        DirectoryAlreadyExists,
        UnknownTemplate,
        IncompatibleEngineVersion,
        MissingDependency,
        StagingFailed,
        SerializationFailed,
        AbsolutePathDetected,
        PublishFailed
    };

    struct GameTemplateCreateOptions
    {
        std::filesystem::path TargetDirectory;
        std::string ProjectName;
        std::string TemplateId;
        Engine::EProjectTemplate TemplateEnum = Engine::EProjectTemplate::Empty;
        bool CreateCppModule = false;
        bool RejectExistingNonEmptyDirectory = true;
    };

    struct GameTemplateCreateResult
    {
        EGameTemplateError Code = EGameTemplateError::None;
        std::string ErrorMessage;
        std::filesystem::path ProjectFilePath;
        std::filesystem::path ProjectRoot;
        std::string TemplateId;
        std::uint64_t DurationMs = 0;
        std::uint64_t TotalBytesWritten = 0;

        [[nodiscard]] explicit operator bool() const noexcept { return Code == EGameTemplateError::None; }
    };

    class GameTemplateService
    {
    public:
        [[nodiscard]] static std::span<const GameTemplateManifest> GetBuiltinTemplates();
        [[nodiscard]] static const GameTemplateManifest* FindTemplate(std::string_view id);
        [[nodiscard]] static const GameTemplateManifest* FindTemplate(Engine::EProjectTemplate templateEnum);

        [[nodiscard]] static GameTemplateCreateResult ValidateManifest(const GameTemplateManifest& manifest);
        [[nodiscard]] static GameTemplateCreateResult ValidateDestination(
            const std::filesystem::path& targetDirectory, std::string_view projectName,
            bool rejectExistingNonEmpty = true);

        [[nodiscard]] static bool ContainsAuthorAbsolutePath(std::string_view content);

        [[nodiscard]] static GameTemplateCreateResult CreateProjectFromTemplate(const GameTemplateCreateOptions& options);
    };
}
