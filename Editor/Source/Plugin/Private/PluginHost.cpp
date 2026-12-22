#include "PluginHost.h"
#include "PluginBridgeSession.h"
#include "PluginLifecycleSession.h"
#include "Editor_Macros.h"
#include "Functions.h"
#include "ImGuiManager.h"
#include "Logger.h"
#include "PluginPanel.h"
#include "HotReloadManager.h"
#include "ModuleBuildManager.h"
#include "PlatformPath.h"

#include <algorithm>
#include <fstream>
#include <system_error>
#include <utility>

namespace Editor
{
    namespace
    {
        void QueuePanelRemoval(ImGuiManager& gui, IImGui* panel)
        {
            panel->Close();
            gui.RemoveImGuiPanel(panel);
        }

        bool IsWatchedPluginSourceFile(const std::filesystem::path& path)
        {
            const auto name = path.filename().string();
            if (name == "CMakeLists.txt") return true;
            const auto ext = path.extension().string();
            return ext == ".cpp" || ext == ".c" || ext == ".h" || ext == ".hpp" || ext == ".inl";
        }

        bool IsIgnoredPluginBuildDir(const std::filesystem::path& dirName)
        {
            const auto name = dirName.string();
            return name == "build" || name == "out" || name == "bin" || name == ".git" || name == ".vs";
        }

        std::optional<std::filesystem::file_time_type> ComputeLatestPluginSourceStamp(const std::filesystem::path& packageDir)
        {
            std::error_code ec;
            if (packageDir.empty() || !std::filesystem::exists(packageDir, ec)) return std::nullopt;

            std::optional<std::filesystem::file_time_type> latest;
            std::filesystem::recursive_directory_iterator it(packageDir, std::filesystem::directory_options::skip_permission_denied, ec);
            std::filesystem::recursive_directory_iterator end;
            for (; !ec && it != end; it.increment(ec))
            {
                if (it->is_directory(ec))
                {
                    if (IsIgnoredPluginBuildDir(it->path().filename())) it.disable_recursion_pending();
                    continue;
                }
                if (!it->is_regular_file(ec) || !IsWatchedPluginSourceFile(it->path())) continue;

                const auto writeTime = it->last_write_time(ec);
                if (!ec && (!latest || writeTime > *latest)) latest = writeTime;
            }
            return latest;
        }

        std::string ResolvePluginPanelWindowId(const std::wstring& panelId)
        {
            // 첫 번째 Probe 창이 저장한 기존 도킹 키를 유지한다.
            if (panelId == L"Editor.BuiltIn.PanelLifecycleProbe")
                return "PanelLifecycleProbe.Title";
            if (panelId == L"Console")
                return "ConsolePanel";
            if (panelId == L"Metrics")
                return "EngineMetricsPanel";
            if (panelId == L"Network Profiler")
                return "UI_NETWORK_PROFILER_PANEL";
            if (panelId == L"AssetReferenceChecker")
                return "AssetRefPanel";

            return Engine::Unicode::WideToUtf8(panelId);
        }

        std::filesystem::path ResolvePluginContentDirectory(const PluginCatalogEntry& catalog)
        {
            if (catalog.PackageDirectory.empty())
                return {};

            std::error_code ec;
            for (const char* manifestName : { "plugin.json", ".bamplugin.json" })
            {
                const auto manifestPath = catalog.PackageDirectory / manifestName;
                if (std::filesystem::exists(manifestPath, ec))
                {
                    PluginManifest manifest;
                    if (ReadPluginManifest(manifestPath, manifest) == EPluginManifestResult::Success && !manifest.contentRoot.empty())
                    {
                        const auto candidate = catalog.PackageDirectory / manifest.contentRoot;
                        if (std::filesystem::is_directory(candidate, ec))
                            return candidate;
                    }
                    break;
                }
            }

            const auto defaultContent = catalog.PackageDirectory / "Content";
            if (std::filesystem::is_directory(defaultContent, ec))
                return defaultContent;

            return {};
        }

        bool TryMountPluginContent(const PluginCatalogEntry& catalog)
        {
            const auto contentDir = ResolvePluginContentDirectory(catalog);
            if (!contentDir.empty())
            {
                Engine::PlatformPath::RegisterPluginMount(catalog.Id, contentDir);
                return true;
            }
            return false;
        }

        void TryUnmountPluginContent(const PluginCatalogEntry& catalog)
        {
            Engine::PlatformPath::UnregisterPluginMount(catalog.Id);
        }

        // 링크 중이라 파일이 잠시 없거나 잠겨 있으면 false다.
        bool ReadBinaryState(const std::filesystem::path& path, std::filesystem::file_time_type& stamp, std::uintmax_t& size)
        {
            std::error_code ec;
            stamp = std::filesystem::last_write_time(path, ec);
            if (ec)
                return false;
            size = std::filesystem::file_size(path, ec);
            return !ec;
        }

        std::filesystem::path AutoApprovalsPath(const std::filesystem::path& userDataDirectory)
        {
            return userDataDirectory / "PluginAutoApprovals.json";
        }

        bool TryBuildPluginBridgeSession(
            const PluginModule& candidate,
            const PluginCatalogEntry& catalog,
            const std::shared_ptr<PluginPanelModule>& panelModule,
            std::shared_ptr<PluginBridgeSession>& outSession)
        {
            outSession.reset();
#if BAM_WITH_EDITOR_AUTOMATION
            const EBridgeCommandOrigin origin = (catalog.Origin == EPluginOrigin::Custom)
                ? EBridgeCommandOrigin::CustomPlugin
                : EBridgeCommandOrigin::BuiltinPlugin;

            auto panelResolver = [weakModule = std::weak_ptr<PluginPanelModule>(panelModule)](
                std::wstring_view panelId, void*& outInstance) -> bool
            {
                outInstance = nullptr;
                const auto mod = weakModule.lock();
                if (!mod)
                    return false;
                const auto* modPanel = mod->FindPanel(panelId);
                if (!modPanel || !modPanel->Instance)
                    return false;
                if (ImGuiManager::IsCreated())
                {
                    auto* uiPanel = ImGuiManager::Get().FindRegisteredPanel(std::wstring(panelId));
                    if (!uiPanel || !uiPanel->IsOpen())
                        return false;
                }
                outInstance = modPanel->Instance;
                return true;
            };

            std::string bridgeError;
            if (!PluginBridgeSession::TryCreateFromModule(candidate, catalog.Id, origin, std::move(panelResolver), outSession, &bridgeError))
            {
                EDITOR_LOG_ERROR("[PluginHost] Plugin '{}' bridge registration failed: {}", catalog.Id, bridgeError);
                return false;
            }
#else
            (void)candidate;
            (void)catalog;
            (void)panelModule;
#endif
            return true;
        }
    }

    bool PluginHost::SupportsAutoApprove(std::size_t index) const
    {
        if (index >= m_Entries.size() || m_ProjectRoot.empty() || m_UserDataDirectory.empty())
            return false;
        const auto& catalog = m_Entries[index].Catalog;
        return catalog.Origin == EPluginOrigin::Custom && !catalog.Development;
    }

    bool PluginHost::IsAutoApproveEnabled(std::size_t index) const
    {
        if (!SupportsAutoApprove(index))
            return false;
        const auto& entry = m_Entries[index];
        if (!entry.AutoApproveCache)
        {
            entry.AutoApproveCache = IsPluginAutoApproved(AutoApprovalsPath(m_UserDataDirectory), Engine::Unicode::WideToUtf8(m_ProjectRoot.wstring()),
                entry.Catalog.Id, Engine::Unicode::WideToUtf8(entry.Catalog.PackageDirectory.wstring()));
        }
        return *entry.AutoApproveCache;
    }

    bool PluginHost::SetAutoApproveEnabled(std::size_t index, bool enabled)
    {
        if (!SupportsAutoApprove(index))
            return false;
        auto& entry = m_Entries[index];
        const bool saved = SetPluginAutoApproved(AutoApprovalsPath(m_UserDataDirectory), Engine::Unicode::WideToUtf8(m_ProjectRoot.wstring()),
            entry.Catalog.Id, Engine::Unicode::WideToUtf8(entry.Catalog.PackageDirectory.wstring()), enabled);
        if (!saved)
            EDITOR_LOG_WARN("[PluginHost] Could not save the auto-approve setting for plugin {}", entry.Catalog.Id);
        entry.AutoApproveCache.reset(); // 저장 결과를 다시 읽어 반영한다
        return saved;
    }

    void PluginHost::PollInstalledBinaries()
    {
        const auto now = std::chrono::steady_clock::now();
        if (now - m_LastBinaryPoll < std::chrono::milliseconds(500))
            return;
        m_LastBinaryPoll = now;
        if (m_ApprovalPrompt)
            return; // 승인 창이 열려 있는 동안은 기다린다(닫힌 뒤 다음 폴링에서 이어서 본다)

        for (std::size_t index = 0; index < m_Entries.size(); ++index)
        {
            auto& entry = m_Entries[index];
            if (!entry.HasModule() || entry.PendingAction || entry.Catalog.Origin != EPluginOrigin::Custom || entry.Catalog.Development ||
                entry.Catalog.BinaryPath.empty())
                continue;

            std::filesystem::file_time_type stamp{};
            std::uintmax_t size = 0;
            if (!ReadBinaryState(entry.Catalog.BinaryPath, stamp, size))
                continue;

            if (stamp == entry.BinaryStamp && size == entry.BinarySize)
            {
                entry.BinaryChangePending = false;
                continue;
            }

            if (entry.BinaryChangePending && stamp == entry.PendingStamp && size == entry.PendingSize)
            {
                // 한 번의 폴링 동안 더 바뀌지 않았다: 빌드(링크)가 끝난 것으로 보고 다시 로드한다.
                // 같은 DLL에 대해 한 번만 반응하도록 지금 상태를 기록해 둔다(재로드가 실패해도 반복하지 않는다).
                entry.BinaryChangePending = false;
                entry.BinaryStamp = stamp;
                entry.BinarySize = size;
                EDITOR_LOG_INFO("[PluginHost] Plugin '{}' binary changed on disk; reloading", entry.Catalog.Id);
                Request(index, EPluginHostAction::Reload);
                continue;
            }

            entry.BinaryChangePending = true;
            entry.PendingStamp = stamp;
            entry.PendingSize = size;
        }
    }

    void PluginHost::Initialize(const std::filesystem::path& executableDirectory, const std::filesystem::path& projectRoot,
        const std::filesystem::path& preferencesPath)
    {
        m_ExecutableDirectory = executableDirectory;
        std::error_code error;
        m_ProjectRoot = projectRoot.empty() ? std::filesystem::path{} : std::filesystem::canonical(projectRoot, error);
        m_UserDataDirectory = preferencesPath.is_absolute() ? preferencesPath.parent_path() : std::filesystem::path{};
        LoadExternalPluginDirectories();
        const auto discoveryDirs = BuildDiscoveryDirectories();
        const auto packages = DiscoverPluginPackages(executableDirectory, m_ProjectRoot, discoveryDirs);
        auto catalog = BuildPluginCatalog(executableDirectory, packages, PluginSdkCompatibility);
        m_Entries.reserve(catalog.size());

        for (auto& item : catalog)
        {
            Entry entry;
            if (item.Development && item.Development->AutoLoad)
                entry.PendingAction = EPluginHostAction::Load;
            entry.Catalog = std::move(item);
            m_Entries.push_back(std::move(entry));
        }
    }

    void PluginHost::Clear()
    {
        m_SourceBuilder.Free();
        m_SourceBuilder.ClearNewResult();
        m_PendingBuildPluginId.clear();
        m_PluginBuildLogs.clear();
        m_PluginBuildErrors.clear();
        for (auto& entry : m_Entries)
        {
            if (ImGuiManager::IsCreated())
            {
                Unload(entry, ImGuiManager::Get());
            }
            else
            {
                entry.Bridge.reset();
                entry.Lifecycle.reset();
                if (entry.IsContentMounted)
                {
                    TryUnmountPluginContent(entry.Catalog);
                    entry.IsContentMounted = false;
                }
                entry.Module.reset();
            }
        }
        Engine::PlatformPath::ClearPluginMounts();
        ResolveApproval(false);
        m_Entries.clear();
        m_ExternalPluginDirectories.clear();
        m_LastBinaryPoll = {};
        m_LastSourcePoll = {};
        m_ExecutableDirectory.clear();
        m_ProjectRoot.clear();
        m_UserDataDirectory.clear();
    }

    PluginHostStatus PluginHost::GetStatus(std::size_t index) const
    {
        const auto& entry = m_Entries.at(index);
        return { entry.HasModule() || entry.IsContentMounted, entry.LastActionFailed, entry.IsContentMounted };
    }

    bool PluginHost::IsPluginContentMounted(std::size_t index) const
    {
        if (index >= m_Entries.size()) return false;
        return m_Entries[index].IsContentMounted;
    }

    std::vector<PluginHostPanel> PluginHost::GetPanels(std::size_t index) const
    {
        const auto& module = m_Entries.at(index).Module;
        std::vector<PluginHostPanel> panels;
        if (!module)
            return panels;

        panels.reserve(module->GetPanels().size());
        for (const auto& panel : module->GetPanels())
            panels.push_back({ panel.Id, panel.TitleKey });

        return panels;
    }

    std::filesystem::path PluginHost::GetProjectPluginDirectory() const
    {
        return m_ProjectRoot.empty() ? std::filesystem::path{} : m_ProjectRoot / "Plugins";
    }

    void PluginHost::LoadExternalPluginDirectories()
    {
        m_ExternalPluginDirectories.clear();
        if (m_UserDataDirectory.empty()) return;

        std::ifstream file(m_UserDataDirectory / "ExternalPluginDirectories.txt");
        if (!file.is_open()) return;

        std::string line;
        while (std::getline(file, line))
        {
            while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' ' || line.back() == '\t'))
                line.pop_back();
            if (line.empty()) continue;

            const auto path = Engine::Utf8ToPath(line);
            if (std::find(m_ExternalPluginDirectories.begin(), m_ExternalPluginDirectories.end(), path) == m_ExternalPluginDirectories.end())
                m_ExternalPluginDirectories.push_back(path);
        }
    }

    bool PluginHost::SaveExternalPluginDirectories() const
    {
        if (m_UserDataDirectory.empty()) return false;
        std::error_code ec;
        std::filesystem::create_directories(m_UserDataDirectory, ec);

        std::ofstream file(m_UserDataDirectory / "ExternalPluginDirectories.txt", std::ios::trunc);
        if (!file.is_open()) return false;

        for (const auto& dir : m_ExternalPluginDirectories)
            file << Engine::Unicode::WideToUtf8(dir.wstring()) << '\n';
        return file.good();
    }

    bool PluginHost::AddExternalPluginDirectory(const std::filesystem::path& directory)
    {
        if (directory.empty()) return false;
        std::error_code ec;
        const auto canonicalDir = std::filesystem::canonical(directory, ec);
        if (ec || !std::filesystem::is_directory(canonicalDir, ec) || ec) return false;

        if (std::find(m_ExternalPluginDirectories.begin(), m_ExternalPluginDirectories.end(), canonicalDir) != m_ExternalPluginDirectories.end())
            return false;

        m_ExternalPluginDirectories.push_back(canonicalDir);
        SaveExternalPluginDirectories();
        RefreshInstalledPackages();
        return true;
    }

    bool PluginHost::RemoveExternalPluginDirectory(const std::filesystem::path& directory)
    {
        const auto it = std::find(m_ExternalPluginDirectories.begin(), m_ExternalPluginDirectories.end(), directory);
        if (it == m_ExternalPluginDirectories.end()) return false;

        m_ExternalPluginDirectories.erase(it);
        SaveExternalPluginDirectories();
        RefreshInstalledPackages();
        return true;
    }

    std::optional<std::size_t> PluginHost::FindEditorEntryIndexById(std::string_view pluginId) const
    {
        if (pluginId.empty())
            return std::nullopt;

        std::optional<std::size_t> fallback;
        for (std::size_t i = 0; i < m_Entries.size(); ++i)
        {
            const auto& catalog = m_Entries[i].Catalog;
            if (catalog.Id != pluginId || !catalog.HasEditorModule)
                continue;
            if (catalog.Status == EPluginCatalogStatus::Ready || catalog.Status == EPluginCatalogStatus::NeedsApproval)
                return i;
            if (!fallback)
                fallback = i;
        }
        return fallback;
    }

    std::filesystem::path PluginHost::GetUserSharedPluginDirectory() const
    {
        if (m_UserDataDirectory.empty())
            return {};
        const auto bamEngineDir = m_UserDataDirectory.has_parent_path() ? m_UserDataDirectory.parent_path() : m_UserDataDirectory;
        return bamEngineDir / "Plugins";
    }

    std::vector<std::filesystem::path> PluginHost::BuildDiscoveryDirectories() const
    {
        std::vector<std::filesystem::path> dirs;
        const auto sharedDir = GetUserSharedPluginDirectory();
        if (!sharedDir.empty())
            dirs.push_back(sharedDir);
        dirs.insert(dirs.end(), m_ExternalPluginDirectories.begin(), m_ExternalPluginDirectories.end());
        return dirs;
    }

    void PluginHost::RefreshInstalledPackages()
    {
        if (m_ApprovalPrompt)
            return;

        const auto discoveryDirs = BuildDiscoveryDirectories();
        const auto packages = DiscoverPluginPackages(m_ExecutableDirectory, m_ProjectRoot, discoveryDirs);
        auto catalog = BuildPluginCatalog(m_ExecutableDirectory, packages, PluginSdkCompatibility);
        for (auto& entry : m_Entries)
        {
            if (entry.Catalog.Origin == EPluginOrigin::Development)
                continue;

            entry.Catalog.Status = EPluginCatalogStatus::MissingPackage;
            if (entry.PendingAction && *entry.PendingAction != EPluginHostAction::Unload)
                entry.PendingAction.reset();
        }

        for (auto& item : catalog)
        {
            if (item.Origin == EPluginOrigin::Development)
                continue;

            const auto existing = std::find_if(m_Entries.begin(), m_Entries.end(), [&item](const Entry& entry)
            {
                return entry.Catalog.Origin == item.Origin && entry.Catalog.PackageDirectory == item.PackageDirectory;
            });
            if (existing != m_Entries.end())
            {
                existing->Catalog = std::move(item);
                existing->LastActionFailed = false;
            }
            else
            {
                Entry entry;
                entry.Catalog = std::move(item);
                m_Entries.push_back(std::move(entry));
            }
        }
    }

    void PluginHost::Request(std::size_t index, EPluginHostAction action)
    {
        if (index >= m_Entries.size())
            return;

        auto& pending = m_Entries[index].PendingAction;
        if (!pending || action == EPluginHostAction::Unload)
            pending = action;
    }

    void PluginHost::FocusPanel(std::size_t index, const std::wstring& panelId, ImGuiManager& gui) const
    {
        const auto& module = m_Entries.at(index).Module;
        if (!module || !module->FindPanel(panelId))
            return;

        if (auto* panel = gui.FindRegisteredPanel(panelId))
            panel->Focus();
    }

    const PluginApprovalPrompt* PluginHost::GetApprovalPrompt() const
    {
        return m_ApprovalPrompt ? &*m_ApprovalPrompt : nullptr;
    }

    void PluginHost::ResolveApproval(bool approved)
    {
        m_ApprovalConfirmed = approved && m_ApprovalPrompt.has_value();
        if (!approved)
            m_ApprovalPrompt.reset();
    }

    void PluginHost::Update(ImGuiManager& gui)
    {
        PollInstalledBinaries();
        PollPluginSources();

        // RefreshInstalledPackages cannot refresh the catalog during approval.
        if (!m_ApprovalPrompt && m_SourceBuilder.HasNewResult())
        {
            const auto result = m_SourceBuilder.GetLastResult();
            m_SourceBuilder.ClearNewResult();
            m_PluginBuildLogs[result.PluginId] = result.Logs;
            if (result.Success)
            {
                m_PluginBuildErrors.erase(result.PluginId);
                EDITOR_LOG_INFO("[PluginHost] Plugin '{}' source build succeeded. Refreshing catalog.", result.PluginId);
                RefreshInstalledPackages();
            }
            else
            {
                m_PluginBuildErrors[result.PluginId] = result.ErrorMessage;
                EDITOR_LOG_ERROR("[PluginHost] Plugin '{}' source build failed: {}", result.PluginId, result.ErrorMessage);
            }

            const auto it = std::find_if(m_Entries.begin(), m_Entries.end(), [&result](const Entry& entry)
            {
                return entry.Catalog.Id == result.PluginId;
            });
            if (it != m_Entries.end())
            {
                if (result.Success)
                {
                    const auto index = static_cast<std::size_t>(std::distance(m_Entries.begin(), it));
                    Request(index, it->HasModule() ? EPluginHostAction::Reload : EPluginHostAction::Load);
                }
                else
                    it->LastActionFailed = true;
            }
            m_PendingBuildPluginId.clear();
        }

        for (std::size_t index = 0; index < m_Entries.size(); ++index)
        {
            auto& entry = m_Entries[index];
            if (m_ApprovalPrompt && !entry.Catalog.Development && entry.PendingAction != EPluginHostAction::Unload)
                continue;

            if (!entry.PendingAction)
                continue;

            if (*entry.PendingAction != EPluginHostAction::Unload && entry.Catalog.Development && HotReloadManager::IsCreated())
            {
                const auto* builder = HotReloadManager::Get().GetPluginBuilder(entry.Catalog.Development->Target);
                if (builder && builder->IsCompiling())
                    continue;
            }

            const auto action = std::exchange(entry.PendingAction, std::nullopt);
            switch (*action)
            {
            case EPluginHostAction::Load:
                if (!entry.HasModule())
                    entry.LastActionFailed = entry.Catalog.Development ? !Load(entry, gui) : !ActivateInstalled(index, gui);
                break;
            case EPluginHostAction::Reload:
                if (entry.HasModule())
                    entry.LastActionFailed = entry.Catalog.Development ? !Reload(entry) : !ActivateInstalled(index, gui);
                break;
            case EPluginHostAction::Unload:
                if (m_ApprovalPrompt && m_ApprovalPrompt->Index == index)
                    ResolveApproval(false);
                Unload(entry, gui);
                entry.LastActionFailed = false;
                break;
            }
        }

        if (m_ApprovalConfirmed && m_ApprovalPrompt)
        {
            auto prompt = std::move(*m_ApprovalPrompt);
            ResolveApproval(false);
            m_Entries[prompt.Index].LastActionFailed = !ActivateInstalled(prompt.Index, gui, &prompt.Approval);
        }
    }

    bool PluginHost::Load(Entry& entry, ImGuiManager& gui)
    {
        auto& catalog = entry.Catalog;
        if (!catalog.Development)
        {
            const auto contentDir = ResolvePluginContentDirectory(catalog);
            if (catalog.BinaryPath.empty() && !contentDir.empty())
            {
                if (TryMountPluginContent(catalog))
                    entry.IsContentMounted = true;
                return entry.IsContentMounted;
            }
            return false;
        }

        catalog.Status = ResolveDevelopmentPluginBinary(m_ExecutableDirectory, *catalog.Development, catalog.BinaryPath);
        if (catalog.Status != EPluginCatalogStatus::Ready)
            return false;

        PluginModule candidate;
        if (!candidate.Open(catalog.BinaryPath.c_str()))
            return false;

        auto module = std::make_shared<PluginPanelModule>(catalog.BinaryPath.c_str());
        std::shared_ptr<PluginBridgeSession> nextBridge;
        if (!TryBuildPluginBridgeSession(candidate, catalog, module, nextBridge))
            return false;

        if (!module->Adopt(candidate))
            return false;

        if (!RegisterPanels(entry, std::move(module), gui))
            return false;

        entry.Bridge = std::move(nextBridge);
        if (TryMountPluginContent(catalog))
            entry.IsContentMounted = true;

        return true;
    }

    bool PluginHost::RegisterPanels(Entry& entry, std::shared_ptr<PluginPanelModule> module, ImGuiManager& gui)
    {
        const auto& catalog = entry.Catalog;
        for (const auto& panel : module->GetPanels())
        {
            if (gui.FindRegisteredPanel(panel.Id))
            {
                EDITOR_LOG_ERROR("Plugin {} conflicts with panel {}", catalog.Id, Engine::Unicode::WideToUtf8(panel.Id));
                return false;
            }
        }

        std::vector<IImGui*> registered;
        registered.reserve(module->GetPanels().size());
        for (const auto& definition : module->GetPanels())
        {
            auto* panel = new PluginPanel(module, definition.Id, ResolvePluginPanelWindowId(definition.Id),
                definition.Id == L"AssetReferenceChecker" ? EPanelMenuCategory::Assets : EPanelMenuCategory::Diagnostics);
            if (panel->Initialize() != EResult::Success)
            {
                Safe_Release(panel);
                for (auto* previous : registered)
                    QueuePanelRemoval(gui, previous);

                EDITOR_LOG_ERROR("Plugin {} failed to register panel {}", catalog.Id, Engine::Unicode::WideToUtf8(definition.Id));
                return false;
            }

            registered.push_back(panel);
        }

        entry.Module = std::move(module);
        return true;
    }

    bool PluginHost::Reload(Entry& entry)
    {
        auto& catalog = entry.Catalog;
        if (entry.IsContentMounted && (!catalog.Development && catalog.BinaryPath.empty()))
        {
            if (TryMountPluginContent(catalog))
            {
                entry.IsContentMounted = true;
                return true;
            }
            return false;
        }

        if (!catalog.Development)
            return false;

        catalog.Status = ResolveDevelopmentPluginBinary(m_ExecutableDirectory, *catalog.Development, catalog.BinaryPath);
        if (catalog.Status != EPluginCatalogStatus::Ready)
            return false;

        PluginModule candidate;
        if (!candidate.Open(catalog.BinaryPath.c_str()))
            return false;

        std::shared_ptr<PluginBridgeSession> nextBridge;
        if (!TryBuildPluginBridgeSession(candidate, catalog, entry.Module, nextBridge))
            return false;

        if (!entry.Module->Adopt(candidate))
            return false;

        entry.Bridge = std::move(nextBridge);
        if (TryMountPluginContent(catalog))
            entry.IsContentMounted = true;

        return true;
    }

    bool PluginHost::ActivateInstalled(std::size_t index, ImGuiManager& gui, const PluginApproval* confirmed)
    {
        if (m_UserDataDirectory.empty() || m_ApprovalPrompt)
            return false;

        auto& entry = m_Entries[index];
        auto& catalog = entry.Catalog;
        const auto discoveryDirs = BuildDiscoveryDirectories();
        const auto packages = DiscoverPluginPackages(m_ExecutableDirectory, m_ProjectRoot, discoveryDirs);
        const auto current = BuildPluginCatalog(m_ExecutableDirectory, packages, PluginSdkCompatibility);
        const auto found = std::find_if(current.begin(), current.end(), [&catalog](const PluginCatalogEntry& item)
        {
            return item.Origin == catalog.Origin && item.Id == catalog.Id && item.Version == catalog.Version &&
                item.PackageDirectory == catalog.PackageDirectory;
        });
        if (found == current.end())
            return false;

        catalog.Status = found->Status;
        catalog.BinaryPath = found->BinaryPath;
        // 지금 읽는 DLL의 파일 상태를 기억한다(PollInstalledBinaries가 이후 변경만 감지하도록).
        ReadBinaryState(catalog.BinaryPath, entry.BinaryStamp, entry.BinarySize);
        entry.BinaryChangePending = false;

        // Content-only plugin check: If no DLL binary but has Content directory, activate as content mount
        const auto contentDir = ResolvePluginContentDirectory(catalog);
        const bool isContentOnly = catalog.BinaryPath.empty() && !contentDir.empty();
        if (isContentOnly)
        {
            if (TryMountPluginContent(catalog))
            {
                entry.IsContentMounted = true;
                return true;
            }
            return false;
        }

        if (catalog.Status != EPluginCatalogStatus::Ready && catalog.Status != EPluginCatalogStatus::NeedsApproval)
            return false;

        const bool custom = catalog.Origin == EPluginOrigin::Custom;
        if (custom && m_ProjectRoot.empty())
            return false;

        PluginModule candidate;
        if (!candidate.PrepareInstalled(catalog.BinaryPath, m_UserDataDirectory / "PluginShadow"))
            return false;

        PluginApproval approval{
            Engine::Unicode::WideToUtf8(m_ProjectRoot.wstring()), catalog.Id, catalog.Version,
            Engine::Unicode::WideToUtf8(catalog.PackageDirectory.wstring()), Engine::Unicode::WideToUtf8(catalog.BinaryPath.wstring()),
            candidate.GetPreparedFingerprint()
        };
        if (approval.sha256.empty() || (confirmed && *confirmed != approval))
        {
            EDITOR_LOG_WARN("Plugin {} fingerprint is unavailable or changed before approval", catalog.Id);
            return false;
        }

        const auto approvalsPath = m_UserDataDirectory / "PluginApprovals.json";
        bool approvedByPolicy = false;
        if (custom && !confirmed && !HasPluginApproval(approvalsPath, approval))
        {
            // 사용자가 "재빌드 자동 승인"을 켠 플러그인은 지문이 바뀌어도 승인 창 없이 진행한다(승인 기록은 아래에서 남긴다).
            if (IsPluginAutoApproved(AutoApprovalsPath(m_UserDataDirectory), approval.project, approval.id, approval.package))
            {
                approvedByPolicy = true;
                EDITOR_LOG_INFO("[PluginHost] Plugin '{}' loaded without a prompt (auto-approve for rebuilds is enabled)", catalog.Id);
            }
            else
            {
                m_ApprovalPrompt = PluginApprovalPrompt{index, found->DisplayName, std::move(approval)};
                return true;
            }
        }

        if (!candidate.OpenApproved(approval.sha256))
            return false;

        // 패널 없는 Blank Editor 모듈 / Runtime 모듈 라이프사이클 진입점 확인
        if (const auto lifecycleSym = candidate.FindSymbol(PluginLifecycleEntryPointName))
        {
            const auto getApi = reinterpret_cast<GetPluginLifecycleApiV1Fn>(lifecycleSym);
            const auto* api = getApi ? getApi() : nullptr;
            if (!api || api->ApiVersion != 1)
            {
                EDITOR_LOG_ERROR("[PluginHost] Plugin '{}' returned an invalid lifecycle API", catalog.Id);
                return false;
            }

            if (entry.Module)
            {
                EDITOR_LOG_ERROR("[PluginHost] Unload panel plugin '{}' before changing its module type", catalog.Id);
                return false;
            }
            std::shared_ptr<PluginBridgeSession> nextBridge;
            if (!TryBuildPluginBridgeSession(candidate, catalog, nullptr, nextBridge))
                return false;

            auto previousLifecycle = entry.Lifecycle;
            if (!PluginLifecycleSession::Replace(entry.Lifecycle, candidate, *api))
            {
                EDITOR_LOG_ERROR("[PluginHost] Plugin '{}' lifecycle Startup() returned false", catalog.Id);
                return false;
            }
            entry.Bridge = std::move(nextBridge);
            previousLifecycle.reset();
            EDITOR_LOG_INFO("[PluginHost] Loaded {} lifecycle module '{}'",
                catalog.ModuleEnvironment.empty() ? "Editor" : catalog.ModuleEnvironment, catalog.Id);
        }
        else if (entry.Lifecycle)
        {
            EDITOR_LOG_ERROR("[PluginHost] Unload lifecycle plugin '{}' before changing its module type", catalog.Id);
            return false;
        }
        else if (entry.Module)
        {
            std::shared_ptr<PluginBridgeSession> nextBridge;
            if (!TryBuildPluginBridgeSession(candidate, catalog, entry.Module, nextBridge))
                return false;
            if (!entry.Module->Adopt(candidate))
                return false;
            entry.Bridge = std::move(nextBridge);
        }
        else
        {
            auto module = std::make_shared<PluginPanelModule>(catalog.BinaryPath.c_str());
            std::shared_ptr<PluginBridgeSession> nextBridge;
            if (!TryBuildPluginBridgeSession(candidate, catalog, module, nextBridge))
                return false;
            if (!module->Adopt(candidate) || !RegisterPanels(entry, std::move(module), gui))
                return false;
            entry.Bridge = std::move(nextBridge);
        }

        if (TryMountPluginContent(catalog))
            entry.IsContentMounted = true;

        if (custom && (confirmed || approvedByPolicy) && !SavePluginApproval(approvalsPath, approval))
            EDITOR_LOG_WARN("Plugin {} loaded, but its approval could not be saved", catalog.Id);

        return true;
    }

    void PluginHost::Unload(Entry& entry, ImGuiManager& gui)
    {
        entry.Bridge.reset();
        entry.Lifecycle.reset();
        if (entry.IsContentMounted)
        {
            TryUnmountPluginContent(entry.Catalog);
            entry.IsContentMounted = false;
        }

        if (!entry.Module)
            return;

        for (const auto& definition : entry.Module->GetPanels())
        {
            if (auto* panel = gui.FindRegisteredPanel(definition.Id))
                QueuePanelRemoval(gui, panel);
        }

        entry.Module.reset();
    }

    bool PluginHost::SupportsAutoBuild(std::size_t index) const
    {
        if (index >= m_Entries.size()) return false;
        const auto& catalog = m_Entries[index].Catalog;
        if (catalog.Origin != EPluginOrigin::Custom || catalog.Development || catalog.PackageDirectory.empty())
            return false;

        std::error_code ec;
        return std::filesystem::exists(catalog.PackageDirectory / "CMakeLists.txt", ec);
    }

    bool PluginHost::IsAutoBuildEnabled(std::size_t index) const
    {
        if (index >= m_Entries.size()) return false;
        return m_Entries[index].AutoBuildEnabled;
    }

    void PluginHost::SetAutoBuildEnabled(std::size_t index, bool enabled)
    {
        if (!SupportsAutoBuild(index)) return;
        auto& entry = m_Entries[index];
        entry.AutoBuildEnabled = enabled;
        entry.SourceChangePending = false;
        if (enabled)
        {
            if (const auto stamp = ComputeLatestPluginSourceStamp(entry.Catalog.PackageDirectory))
                entry.SourceStamp = *stamp;
        }
    }

    void PluginHost::PollPluginSources()
    {
        if (IsPluginSourceBuilding()) return;

        const auto now = std::chrono::steady_clock::now();
        if (m_LastSourcePoll != std::chrono::steady_clock::time_point{} &&
            (now - m_LastSourcePoll) < std::chrono::milliseconds(500))
            return;
        m_LastSourcePoll = now;

        for (std::size_t i = 0; i < m_Entries.size(); ++i)
        {
            auto& entry = m_Entries[i];
            if (!entry.AutoBuildEnabled || !SupportsAutoBuild(i)) continue;

            const auto latest = ComputeLatestPluginSourceStamp(entry.Catalog.PackageDirectory);
            if (!latest) continue;

            if (*latest != entry.SourceStamp)
            {
                if (!entry.SourceChangePending || *latest != entry.PendingSourceStamp)
                {
                    entry.SourceChangePending = true;
                    entry.PendingSourceStamp = *latest;
                }
                else
                {
                    entry.SourceStamp = *latest;
                    entry.SourceChangePending = false;
                    EDITOR_LOG_INFO("[PluginHost] Source change detected for '{}'. Starting auto-build...", entry.Catalog.Id);
                    BuildAndReloadPluginSource(entry.Catalog.Id);
                    break;
                }
            }
            else
            {
                entry.SourceChangePending = false;
            }
        }
    }

    bool PluginHost::BuildAndReloadPluginSource(const std::string& pluginId)
    {
        if (IsPluginSourceBuilding())
            return false;

        const auto it = std::find_if(m_Entries.begin(), m_Entries.end(), [&pluginId](const Entry& e) {
            return e.Catalog.Id == pluginId;
        });

        if (it == m_Entries.end())
            return false;

        auto& entry = *it;
        if (entry.Catalog.PackageDirectory.empty())
            return false;

        const auto sourceDir = entry.Catalog.PackageDirectory;
        std::error_code ec;
        if (!std::filesystem::exists(sourceDir / "CMakeLists.txt", ec))
            return false;

        std::filesystem::path outputBinDir;
        std::filesystem::path expectedDllName;
        if (!entry.Catalog.BinaryPath.empty())
        {
            outputBinDir = entry.Catalog.BinaryPath.parent_path();
            expectedDllName = entry.Catalog.BinaryPath.filename();
        }
        else
        {
            for (const char* manifestName : { "plugin.json", ".bamplugin.json" })
            {
                const auto manifestPath = sourceDir / manifestName;
                if (!std::filesystem::exists(manifestPath, ec))
                    continue;
                PluginManifest manifest;
                if (ReadPluginManifest(manifestPath, manifest) == EPluginManifestResult::Success)
                {
                    for (const auto& mod : manifest.modules)
                    {
                        if (mod.environment == "Editor" && !mod.binary.empty())
                        {
                            const auto rel = Engine::Utf8ToPath(mod.binary);
                            if (!rel.parent_path().empty())
                                outputBinDir = sourceDir / rel.parent_path();
                            expectedDllName = rel.filename();
                            break;
                        }
                    }
                }
                break;
            }
            if (outputBinDir.empty())
                outputBinDir = sourceDir / "Binaries" / "Win64";
        }

        m_PluginBuildErrors.erase(pluginId);
        m_PluginBuildLogs.erase(pluginId);
        m_PendingBuildPluginId = pluginId;
        EDITOR_LOG_INFO("[PluginHost] Starting source build for plugin '{}' in '{}'", pluginId, sourceDir.string());
        return m_SourceBuilder.StartBuild(pluginId, sourceDir, outputBinDir, m_ExecutableDirectory, expectedDllName);
    }

    bool PluginHost::IsPluginSourceBuilding() const
    {
        return m_SourceBuilder.IsBuilding() || m_SourceBuilder.HasNewResult();
    }

    std::string PluginHost::GetPluginBuildLogs() const
    {
        return m_SourceBuilder.GetLogs();
    }

    std::string PluginHost::GetPluginBuildLogs(const std::string& pluginId) const
    {
        if (IsPluginSourceBuilding() && m_PendingBuildPluginId == pluginId)
            return m_SourceBuilder.GetLogs();
        const auto it = m_PluginBuildLogs.find(pluginId);
        return it != m_PluginBuildLogs.end() ? it->second : std::string{};
    }

    std::string PluginHost::GetPluginBuildError(const std::string& pluginId) const
    {
        const auto it = m_PluginBuildErrors.find(pluginId);
        return it != m_PluginBuildErrors.end() ? it->second : std::string{};
    }
}
