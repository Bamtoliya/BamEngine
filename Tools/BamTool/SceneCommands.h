#pragma once

#include <cstdint>
#include <optional>
#include <string>

namespace bamtool
{
    struct ValidateSceneOptions
    {
        std::string SceneArg;
        bool Strict = false;
        bool PrettyJson = true;
    };

    struct InspectSceneOptions
    {
        std::string SceneArg;
        std::optional<std::uint64_t> FilterEntityId;
        bool IncludeComponents = false;
        bool PrettyJson = true;
    };

    struct PatchSceneOptions
    {
        std::string SceneArg;
        std::string OpsArg;
        bool DryRun = false;
        bool PrettyJson = true;
    };

    // 종료 코드 계약: 0 = 성공, 1 = 실행/인자 오류, 2 = 씬 검증·불변식 실패
    int RunValidateScene(const ValidateSceneOptions& options);
    int RunInspectScene(const InspectSceneOptions& options);
    int RunPatchScene(const PatchSceneOptions& options);
}
