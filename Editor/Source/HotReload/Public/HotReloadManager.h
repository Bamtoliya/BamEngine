#pragma once

#include "HotReloaderInterface.h"
#include <filesystem>
#include <optional>
#include <string>
#include <unordered_map>

namespace Engine { struct ProjectDescriptor; }

BEGIN(Editor)
class ModuleHotReloadManager;
class ShaderHotReloadManager;
class AssetHotReloadManager;
class ModuleBuildManager;

struct UnbuiltProjectModuleInfo
{
    std::string ProjectName;
    std::string ModuleName;
    std::filesystem::path ExpectedDllPath;
    bool Dismissed = false;
};

class HotReloadManager final : public Base
{
    DECLARE_SINGLETON(HotReloadManager)

private:
    HotReloadManager() = default;
    virtual ~HotReloadManager() = default;
    EResult Initialize(void* arg = nullptr);

public:
    void Free() override;
    void Update();
    void QuiesceProjectHotReload();
    EResult UnloadProjectModule();
    EResult RebindForProject(const std::filesystem::path& projectRoot, const Engine::ProjectDescriptor& descriptor);

    [[nodiscard]] bool HasPendingUnbuiltProjectModule() const
    {
        return m_UnbuiltProjectModule.has_value() && !m_UnbuiltProjectModule->Dismissed;
    }
    [[nodiscard]] const std::optional<UnbuiltProjectModuleInfo>& GetUnbuiltProjectModule() const
    {
        return m_UnbuiltProjectModule;
    }
    void DismissUnbuiltProjectModule()
    {
        if (m_UnbuiltProjectModule)
            m_UnbuiltProjectModule->Dismissed = true;
    }
    void ClearUnbuiltProjectModule()
    {
        m_UnbuiltProjectModule.reset();
    }

public:
    [[nodiscard]] ModuleHotReloadManager& GetModuleReloader();
    [[nodiscard]] ShaderHotReloadManager& GetShaderReloader();
    [[nodiscard]] AssetHotReloadManager& GetAssetReloader();
	[[nodiscard]] ModuleBuildManager& GetModuleBuilder();
    [[nodiscard]] ModuleBuildManager* GetPluginBuilder(const std::string& target) const;
private:
    ModuleHotReloadManager* m_ModuleReloader = nullptr;
    ShaderHotReloadManager* m_ShaderReloader = nullptr;
    AssetHotReloadManager* m_AssetReloader = nullptr;
	ModuleBuildManager* m_ModuleBuilder = nullptr;
    std::unordered_map<std::string, ModuleBuildManager*> m_PluginBuilders;
    std::optional<UnbuiltProjectModuleInfo> m_UnbuiltProjectModule;
};

END
