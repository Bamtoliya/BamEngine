#include "ProjectStartupScene.h"
#include "PlatformPath.h"

namespace Editor::StartupScene
{
    namespace fs = std::filesystem;

    static fs::path ExistingFile(const fs::path& path)
    {
        std::error_code error;
        return fs::is_regular_file(path, error) ? path : fs::path{};
    }

    fs::path ForLaunch(const std::string& lastScene, const std::string& startupScene)
    {
        const auto& selected = lastScene.empty() ? startupScene : lastScene;
        if (selected.empty())
            return {};
        return ExistingFile(Engine::PlatformPath::ResolveUri(fs::u8path(selected)).lexically_normal());
    }

    fs::path ForSwitch(const std::string& lastScene, const std::string& startupScene,
        const fs::path& projectRoot, const fs::path& assetRoot)
    {
        const auto resolve = [&](const std::string& candidate) -> fs::path
        {
            if (candidate.empty())
                return {};
            if (Engine::PlatformPath::IsVirtualUri(candidate))
                return ExistingFile(Engine::PlatformPath::ResolveUri(candidate));

            const auto path = fs::u8path(candidate);
            if (path.is_absolute())
                return ExistingFile(Engine::PlatformPath::Normalize(path));
            if (auto asset = ExistingFile(Engine::PlatformPath::Normalize(assetRoot / path)); !asset.empty())
                return asset;
            return ExistingFile(Engine::PlatformPath::Normalize(projectRoot / path));
        };

        if (auto last = resolve(lastScene); !last.empty())
            return last;
        if (auto configured = resolve(startupScene); !configured.empty())
            return configured;
        return resolve("Scenes/Main.bamscene.json");
    }
}
