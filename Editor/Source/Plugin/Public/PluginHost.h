#pragma once

#include "PluginApproval.h"
#include "PluginCatalog.h"
#include "PluginSourceBuilder.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <unordered_map>

namespace Editor
{
    class ImGuiManager;
    class PluginBridgeSession;
    class PluginLifecycleSession;
    class PluginPanelModule;

    enum class EPluginHostAction
    {
        Load,
        Reload,
        Unload
    };

    struct PluginHostStatus
    {
        bool IsLoaded = false;
        bool LastActionFailed = false;
        bool IsContentMounted = false;
    };

    struct PluginHostPanel
    {
        std::wstring Id;
        std::string TitleKey;
    };

    struct PluginApprovalPrompt
    {
        std::size_t Index = 0;
        std::string DisplayName;
        PluginApproval Approval;
    };

    class PluginHost final
    {
    public:
        void Initialize(const std::filesystem::path& executableDirectory, const std::filesystem::path& projectRoot,
            const std::filesystem::path& preferencesPath);
        void Clear();
        void Update(ImGuiManager& gui);

        std::size_t GetCount() const { return m_Entries.size(); }
        const PluginCatalogEntry& GetEntry(std::size_t index) const { return m_Entries.at(index).Catalog; }
        std::optional<std::size_t> FindEditorEntryIndexById(std::string_view pluginId) const;
        PluginHostStatus GetStatus(std::size_t index) const;
        std::vector<PluginHostPanel> GetPanels(std::size_t index) const;
        std::filesystem::path GetProjectPluginDirectory() const;
        std::filesystem::path GetUserSharedPluginDirectory() const;
        void RefreshInstalledPackages();

        // 외부 폴더 플러그인 등록 (단일 패키지 폴더 또는 플러그인 루트 폴더)
        const std::vector<std::filesystem::path>& GetExternalPluginDirectories() const { return m_ExternalPluginDirectories; }
        bool AddExternalPluginDirectory(const std::filesystem::path& directory);
        bool RemoveExternalPluginDirectory(const std::filesystem::path& directory);

        void Request(std::size_t index, EPluginHostAction action);
        void FocusPanel(std::size_t index, const std::wstring& panelId, ImGuiManager& gui) const;
        const PluginApprovalPrompt* GetApprovalPrompt() const;
        void ResolveApproval(bool approved);

        // 재빌드 자동 승인(사용자 프로젝트 플러그인만): 켜면 이 플러그인의 DLL이 바뀌어도 승인 창 없이 로드한다. 직접 빌드하는 플러그인에만 켠다.
        bool SupportsAutoApprove(std::size_t index) const;
        bool IsAutoApproveEnabled(std::size_t index) const;
        bool SetAutoApproveEnabled(std::size_t index, bool enabled);

        // 소스 저장 시 자동 빌드(사용자 소스 패키지만): 켜면 소스 파일 변경 후 안정화 시 자동으로 빌드·리로드한다.
        bool SupportsAutoBuild(std::size_t index) const;
        bool IsAutoBuildEnabled(std::size_t index) const;
        void SetAutoBuildEnabled(std::size_t index, bool enabled);

        // One-click plugin source build, safe staging & reload
        bool BuildAndReloadPluginSource(const std::string& pluginId);
        bool IsPluginSourceBuilding() const;
        std::string GetPluginBuildLogs() const;
        std::string GetPluginBuildLogs(const std::string& pluginId) const;
        std::string GetPluginBuildError(const std::string& pluginId) const;
        const std::string& GetBuildingPluginId() const { return m_PendingBuildPluginId; }
        bool IsPluginContentMounted(std::size_t index) const;

    private:
        struct Entry
        {
            PluginCatalogEntry Catalog;
            std::shared_ptr<PluginPanelModule> Module;
            std::shared_ptr<PluginLifecycleSession> Lifecycle;
            std::shared_ptr<PluginBridgeSession> Bridge;
            bool HasModule() const { return Module || Lifecycle; }
            std::optional<EPluginHostAction> PendingAction;
            bool LastActionFailed = false;
            bool IsContentMounted = false;

            // 설치된(사용자) 플러그인 DLL의 변경 감지: 마지막으로 활성화(또는 재로드 요청)한 때의 파일 상태와, 변경을 처음 본 상태.
            std::filesystem::file_time_type BinaryStamp{};
            std::uintmax_t BinarySize = 0;
            bool BinaryChangePending = false;
            std::filesystem::file_time_type PendingStamp{};
            std::uintmax_t PendingSize = 0;
            mutable std::optional<bool> AutoApproveCache; // 재빌드 자동 승인 설정(파일을 매 프레임 읽지 않도록 캐시한다)
            bool AutoBuildEnabled = false;
            std::filesystem::file_time_type SourceStamp{};
            bool SourceChangePending = false;
            std::filesystem::file_time_type PendingSourceStamp{};
        };

        // 로드된 사용자 플러그인의 DLL이 다시 빌드되었는지 0.5초마다 보고, 빌드가 끝난 것으로 보이면(한 번의 폴링 동안 더 바뀌지 않음) Reload를 요청한다.
        // 승인이 필요하면 기존 경로가 승인 창을 띄운다(재빌드 자동 승인을 켠 플러그인은 제외).
        void PollInstalledBinaries();
        void PollPluginSources();
        std::vector<std::filesystem::path> BuildDiscoveryDirectories() const;
        void LoadExternalPluginDirectories();
        bool SaveExternalPluginDirectories() const;
        bool Load(Entry& entry, ImGuiManager& gui);
        bool Reload(Entry& entry);
        void Unload(Entry& entry, ImGuiManager& gui);
        bool RegisterPanels(Entry& entry, std::shared_ptr<PluginPanelModule> module, ImGuiManager& gui);
        bool ActivateInstalled(std::size_t index, ImGuiManager& gui, const PluginApproval* confirmed = nullptr);

        std::filesystem::path m_ExecutableDirectory;
        std::filesystem::path m_ProjectRoot;
        std::filesystem::path m_UserDataDirectory;
        std::vector<std::filesystem::path> m_ExternalPluginDirectories;
        std::vector<Entry> m_Entries;
        std::optional<PluginApprovalPrompt> m_ApprovalPrompt;
        bool m_ApprovalConfirmed = false;
        std::chrono::steady_clock::time_point m_LastBinaryPoll{};
        std::chrono::steady_clock::time_point m_LastSourcePoll{};
        PluginSourceBuilder m_SourceBuilder;
        std::string m_PendingBuildPluginId;
        std::unordered_map<std::string, std::string> m_PluginBuildLogs;
        std::unordered_map<std::string, std::string> m_PluginBuildErrors;
    };
}
