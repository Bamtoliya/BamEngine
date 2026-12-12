#pragma once

#include <filesystem>
#include <string>

namespace Editor::StartupScene
{
    // 최초 실행에서는 마지막 문서가 지정되어 있으면 다른 씬을 대신 열지 않는다.
    std::filesystem::path ForLaunch(const std::string& lastScene, const std::string& startupScene);
    std::filesystem::path ForSwitch(const std::string& lastScene, const std::string& startupScene,
        const std::filesystem::path& projectRoot, const std::filesystem::path& assetRoot);
}
