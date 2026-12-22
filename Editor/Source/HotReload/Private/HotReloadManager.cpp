#include "HotReloadManager.h"
#include "ModuleHotReloadManager.h"
#include "ShaderHotReloadManager.h"
#include "AssetHotReloadManager.h"
#include "ModuleBuildManager.h"
#include "PlatformPath.h"
#include "ProjectDescriptor.h"
#include "Functions.h"
#include "ImGuiManager.h"
#include "PluginResourceEditor.h"

static std::filesystem::path ResolveProjectRoot()
{
    return Engine::PlatformPath::GetProjectRoot();
}
static std::filesystem::path ResolveBuildDirectory(const std::filesystem::path& projectRoot)
{
    std::error_code ec;
    const std::filesystem::path exeDir = Engine::PlatformPath::GetExecutableDirectory();
    // 1. <buildDir>/bin/<Config>/Editor.exe 구조 역추적 (Visual Studio 멀티 구성 프리셋)
    const std::filesystem::path candidate1 = exeDir.parent_path().parent_path();
    if (std::filesystem::exists(candidate1 / "CMakeCache.txt", ec))
    {
        return candidate1;
    }
    // 2. <buildDir>/bin/Editor.exe 구조 역추적 (Ninja 등 단일 구성 프리셋)
    const std::filesystem::path candidate2 = exeDir.parent_path();
    if (std::filesystem::exists(candidate2 / "CMakeCache.txt", ec))
    {
        return candidate2;
    }
    // 3. 빌드 프리셋 기본 경로 Fallback
#ifdef _DEBUG
    return projectRoot / "out/build/x64-debug";
#else
    return projectRoot / "out/build/x64-release";
#endif
}

IMPLEMENT_SINGLETON(HotReloadManager)
#pragma region Constructor&Destructor
EResult HotReloadManager::Initialize(void*)
{
    m_ModuleReloader = ModuleHotReloadManager::Create();
    if (!m_ModuleReloader) return EResult::Fail;
    m_ShaderReloader = ShaderHotReloadManager::Create();
    if (!m_ShaderReloader) { Free(); return EResult::Fail; }
    m_AssetReloader = AssetHotReloadManager::Create();
    if (!m_AssetReloader) { Free(); return EResult::Fail; }
    // 실제 엔진/프로젝트 루트와 CMake 빌드 디렉터리를 찾아 ModuleBuildManager 생성
    const std::filesystem::path engineRoot = Engine::PlatformPath::GetEngineRoot().empty()
        ? ResolveProjectRoot() : Engine::PlatformPath::GetEngineRoot();
    const std::filesystem::path projectRoot = engineRoot;
    const std::filesystem::path buildDir = ResolveBuildDirectory(engineRoot);
    m_ModuleBuilder = ModuleBuildManager::Create(projectRoot, buildDir);
    if (!m_ModuleBuilder) { Free(); return EResult::Fail; }
    m_ModuleBuilder->SetTriggersGameModuleReload(true);
    std::error_code ec;
    if (ImGuiManager::IsCreated() && std::filesystem::is_regular_file(buildDir / "CMakeCache.txt", ec))
    {
        const auto addBuilder = [this, &projectRoot, &buildDir](const std::string& target,
            const std::filesystem::path& relativeSource) -> ModuleBuildManager*
            {
                if (m_PluginBuilders.contains(target))
                    return nullptr;

                const auto source = ResolvePluginSourceDirectory(projectRoot, relativeSource);
                if (source.empty())
                    return nullptr;

                auto* builder = ModuleBuildManager::Create(
                    projectRoot, buildDir, source, Unicode::Utf8ToWide(target));
                if (builder)
                    m_PluginBuilders.emplace(target, builder);

                return builder;
            };

        auto& gui = ImGuiManager::Get();
        for (const auto* panel : gui.GetPluginResourceEditors())
        {
            const auto& target = panel->GetTarget();
            auto* builder = addBuilder(target, panel->GetSourceDirectory());
            if (!builder)
                continue;

            builder->SetBuildCompletedCallback([target](bool success, const std::string&)
                {
                    if (!success || !ImGuiManager::IsCreated())
                        return;
                    if (auto* editor = ImGuiManager::Get().GetPluginResourceEditor(target))
                        editor->RequestReload();
                });
        }

        const auto& host = gui.GetPluginHost();
        for (std::size_t index = 0; index < host.GetCount(); ++index)
        {
            const auto& item = host.GetEntry(index);
            if (!item.Development)
                continue;

            const auto& development = *item.Development;
            auto* builder = addBuilder(development.Target, development.SourceDirectory);
            if (!builder)
                continue;

            builder->SetAutoCompileEnabled(false);
            builder->SetBuildCompletedCallback([index](bool success, const std::string&)
                {
                    if (!success || !ImGuiManager::IsCreated())
                        return;

                    auto& pluginHost = ImGuiManager::Get().GetPluginHost();
                    if (index < pluginHost.GetCount() && pluginHost.GetStatus(index).IsLoaded)
                        pluginHost.Request(index, EPluginHostAction::Reload);
                });
        }
    }
    return EResult::Success;
}

void HotReloadManager::Free()
{
    for (auto& [target, builder] : m_PluginBuilders)
        Safe_Release(builder);
    m_PluginBuilders.clear();
    Safe_Release(m_AssetReloader);
    Safe_Release(m_ShaderReloader);
    Safe_Release(m_ModuleReloader);
    Safe_Release(m_ModuleBuilder);

    __super::Free();
}
#pragma endregion

void HotReloadManager::Update()
{
    if (m_ModuleBuilder)
        m_ModuleBuilder->Update();
    if (m_ModuleReloader && (!m_ModuleBuilder || !m_ModuleBuilder->IsCompiling()))
        m_ModuleReloader->Update();
    if (m_UnbuiltProjectModule.has_value() && m_ModuleReloader && m_ModuleReloader->IsLoaded())
        m_UnbuiltProjectModule.reset();

    IHotReloader* reloaders[] = { m_ShaderReloader, m_AssetReloader };
    for (IHotReloader* reloader : reloaders)
    {
        if (reloader) reloader->Update();
    }
    for (const auto& [target, builder] : m_PluginBuilders)
        builder->Update();
}

void HotReloadManager::QuiesceProjectHotReload()
{
    if (m_ModuleBuilder)
        m_ModuleBuilder->Quiesce();
    if (m_ModuleReloader)
        m_ModuleReloader->Quiesce();
}

EResult HotReloadManager::UnloadProjectModule()
{
    return m_ModuleReloader ? m_ModuleReloader->UnloadAndStopWatching() : EResult::Success;
}

EResult HotReloadManager::RebindForProject(const std::filesystem::path& projectRoot,
    const Engine::ProjectDescriptor& descriptor)
{
    m_UnbuiltProjectModule.reset();
    const std::filesystem::path normProjectRoot = Engine::PlatformPath::Normalize(projectRoot);
    const std::filesystem::path normEngineRoot = Engine::PlatformPath::Normalize(Engine::PlatformPath::GetEngineRoot());

    if (m_ModuleReloader)
    {
        if (m_ModuleReloader->IsLoaded() && UnloadProjectModule() != EResult::Success)
            return EResult::Fail;
        if (!normProjectRoot.empty())
            m_ModuleReloader->SetShadowDirectory(normProjectRoot / "Temp" / "HotReload");
    }

    const auto loadOrWatch = [this](const std::filesystem::path& dllPath,
        const std::string& projectName, const std::string& moduleName)
    {
        if (!m_ModuleReloader)
            return EResult::Fail;

        std::error_code error;
        const auto status = std::filesystem::status(dllPath, error);
        if (status.type() == std::filesystem::file_type::not_found)
        {
            m_ModuleReloader->PrepareWatchForUnbuiltModule(dllPath);
            if (m_ModuleBuilder && m_ModuleBuilder->HasValidTarget())
            {
                m_UnbuiltProjectModule = UnbuiltProjectModuleInfo{
                    projectName.empty() ? moduleName : projectName,
                    moduleName,
                    dllPath,
                    false
                };
            }
            EDITOR_LOG_INFO("[HotReload] Project DLL not built yet; watching: {}",
                Engine::Unicode::WideToUtf8(dllPath.wstring()));
            return EResult::Success;
        }

        const auto result = m_ModuleReloader->LoadModule(dllPath);
        if (result == EResult::Success)
            m_ModuleReloader->NotifyPostReloadCallbacks();
        return result;
    };

    if (const auto runtimeMod = descriptor.ResolvePrimaryRuntimeModule(normProjectRoot))
    {
        const std::wstring targetW = Engine::Unicode::Utf8ToWide(runtimeMod->Name);
        if (m_ModuleBuilder)
        {
            m_ModuleBuilder->SetTriggersGameModuleReload(true);
            m_ModuleBuilder->Reconfigure(normProjectRoot, runtimeMod->BuildDirectory, runtimeMod->SourceDirectory,
                targetW, runtimeMod->CMakeSourceRoot, runtimeMod->BinaryPath.parent_path());
        }

        return loadOrWatch(runtimeMod->BinaryPath, descriptor.ProjectName, runtimeMod->Name);
    }

    // Legacy single-root workspace fallback: projectRoot == engineRoot -> built-in GameModule
    const bool isEngineRootProject = !normEngineRoot.empty() &&
        (normProjectRoot.empty() || normProjectRoot == normEngineRoot);
    if (isEngineRootProject)
    {
        const std::filesystem::path exeDir = Engine::PlatformPath::GetExecutableDirectory();
        const std::filesystem::path engineBuildDir = ResolveBuildDirectory(normEngineRoot);
        if (m_ModuleBuilder)
        {
            m_ModuleBuilder->SetTriggersGameModuleReload(true);
            m_ModuleBuilder->Reconfigure(normEngineRoot, engineBuildDir,
                normEngineRoot / "Projects" / "GameModule" / "Source", L"GameModule", {}, exeDir);
        }

        return loadOrWatch(exeDir / L"GameModule.dll", descriptor.ProjectName, "GameModule");
    }

    // Independent content-only project (no C++ modules declared)
    if (m_ModuleBuilder)
    {
        m_ModuleBuilder->SetTriggersGameModuleReload(true);
        m_ModuleBuilder->Reconfigure(normProjectRoot, {}, {}, L"", {}, {});
    }
    if (m_ModuleReloader && m_ModuleReloader->UnloadAndStopWatching() != EResult::Success)
        return EResult::Fail;

    EDITOR_LOG_INFO("[HotReload] Active project \"{}\" declares no C++ runtime modules.", descriptor.ProjectName);
    return EResult::Success;
}

#pragma region Getter
ModuleHotReloadManager& HotReloadManager::GetModuleReloader()
{
    assert(m_ModuleReloader != nullptr);
    return *m_ModuleReloader;
}

ShaderHotReloadManager& HotReloadManager::GetShaderReloader()
{
    assert(m_ShaderReloader != nullptr);
    return *m_ShaderReloader;
}

AssetHotReloadManager& HotReloadManager::GetAssetReloader()
{
    assert(m_AssetReloader != nullptr);
    return *m_AssetReloader;
}

ModuleBuildManager& HotReloadManager::GetModuleBuilder()
{
    assert(m_ModuleBuilder != nullptr);
    return *m_ModuleBuilder;
}
#pragma endregion

ModuleBuildManager* HotReloadManager::GetPluginBuilder(const std::string& target) const
{
    const auto found = m_PluginBuilders.find(target);
    return found != m_PluginBuilders.end() ? found->second : nullptr;
}
