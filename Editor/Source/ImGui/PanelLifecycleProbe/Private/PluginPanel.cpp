#include "PluginPanel.h"
#include "AssetFileActions.h"
#include "AssetManager.h"
#include "AssetPathRelocation.h"
#include "AssetReferenceTimings.h"
#include "ImGuiManager.h"
#include "NotificationManager.h"
#include "EditorSettings.h"
#include "EditorSettingsService.h"
#include "InputManager.h"
#include "LocalizationManager.h"
#include "Logger.h"
#include "RenderPassManager.h"
#include "SceneManager.h"
#include <algorithm>
#include <chrono>
#include <limits>
#include <memory>
#include <utility>

BEGIN(Editor)
namespace
{
    constexpr std::uint64_t MaxPanelStateSize = 16 * 1024 * 1024;
    static_assert(AssetReferenceTimings::KindCount == PluginReferenceTimingKindCountV2);

    bool IsRightMouseButtonDown()
    {
        return Engine::InputManager::Get().IsMouseButtonDown(Engine::EMouseButton::Right);
    }

    void GetEngineTaskMetrics(PluginEngineTaskMetricsV2* output)
    {
        const auto& assets = AssetManager::Get();
        const auto taskMetrics = assets.GetTaskMetrics();
        const auto& referenceTimings = assets.GetAssetReferenceTimings();
        output->Size = sizeof(PluginEngineTaskMetricsV2);
        output->Outstanding = taskMetrics.Outstanding;
        output->Succeeded = taskMetrics.Succeeded;
        output->Failed = taskMetrics.Failed;
        output->ActiveSceneCount = Engine::SceneManager::Get().GetActiveScenes().size();
        output->RegisteredPassCount = Engine::RenderPassManager::Get().GetAllRenderPasses().size();
        output->LastFrame = referenceTimings.LastFrame;
        output->LastFrameMs = referenceTimings.LastFrameMs;
        output->PeakFrameMs = referenceTimings.PeakFrameMs;
        output->LastScan = {
            static_cast<std::uint32_t>(referenceTimings.LastScan.Kind),
            referenceTimings.LastScan.Frame,
            referenceTimings.LastScan.Directories,
            referenceTimings.LastScan.Documents,
            referenceTimings.LastScan.References,
            referenceTimings.LastScan.Issues,
            referenceTimings.LastScan.TraversalMs,
            referenceTimings.LastScan.ReadParseMs,
            referenceTimings.LastScan.ResolveMs,
            referenceTimings.LastScan.RefreshViewMs,
        };
        for (std::size_t i = 0; i < AssetReferenceTimings::KindCount; ++i)
        {
            const auto& timing = referenceTimings.ByKind[i];
            output->ByKind[i] = { timing.Samples, timing.LastMs, timing.TotalMs, timing.PeakMs };
        }
    }

    void ResetAssetReferenceTimings()
    {
        AssetManager::Get().ResetAssetReferenceTimings();
    }

    bool SetGpuDrivenGeometry(bool enabled)
    {
        return EditorSettingsService::Get().SetEditorGpuDrivenGeometry(enabled).Applied;
    }

    void Notify(const char* title, const char* message, std::uint32_t level)
    {
        if (!title || !message)
            return;

        const auto logLevel = level <= static_cast<std::uint32_t>(ELogLevel::Fatal) ? static_cast<ELogLevel>(level) : ELogLevel::Info;
        NotificationManager::Get().AddNotification(title, message, logLevel);
    }

    void OpenAsset(const wchar_t* path)
    {
        if (path && *path)
            AssetFileActions::Open(path);
    }

    void RevealAsset(const wchar_t* path)
    {
        if (path && *path)
            AssetFileActions::RevealInContentBrowser(path);
    }

    bool CanRepairAssetReferenceSource(const wchar_t* path)
    {
        return path && ImGuiManager::Get().CanRepairAssetReferenceSource(path);
    }

    void RecordAssetReferenceTiming(std::uint32_t kind, std::int32_t frame, std::int64_t startTicks, const PluginReferenceScanTimingV2* scan)
    {
        constexpr auto count = static_cast<std::uint32_t>(AssetReferenceTimingKind::Count);
        if (kind >= count)
            return;

        AssetReferenceScanTiming timing;
        if (scan)
        {
            timing = { static_cast<AssetReferenceTimingKind>(std::min(scan->Kind, count)), scan->Frame, scan->Directories, scan->Documents,
                scan->References, scan->Issues, scan->TraversalMs, scan->ReadParseMs, scan->ResolveMs, scan->RefreshViewMs };
        }
        const std::chrono::steady_clock::time_point start{ std::chrono::steady_clock::duration(startTicks) };
        AssetManager::Get().RecordAssetReferenceTiming(static_cast<AssetReferenceTimingKind>(kind), frame, start, scan ? &timing : nullptr);
    }

    void TrackRelocationPath(void* context, const wchar_t* path, void (*onRelocated)(void*, const wchar_t*), void* user)
    {
        if (!context || !path || !onRelocated)
            return;

        // Add는 경로 객체를 참조로 보관하므로, 커밋 이후 콜백이 끝날 때까지 shared_ptr로 수명을 유지한다.
        auto tracked = std::make_shared<std::filesystem::path>(path);
        if (static_cast<AssetPathRelocation*>(context)->Add(*tracked))
            static_cast<AssetPathRelocation*>(context)->AfterCommit([tracked, onRelocated, user]() { onRelocated(user, tracked->c_str()); });
    }

    void AfterRelocationCommit(void* context, void (*action)(void*), void* user)
    {
        if (context && action)
            static_cast<AssetPathRelocation*>(context)->AfterCommit([action, user]() { action(user); });
    }

    void SetWorkspaceFloat(void* context, const char* key, float value)
    {
        if (context && key)
            static_cast<EditorWorkspace*>(context)->SetSplitter(key, value);
    }

    float GetWorkspaceFloat(const void* context, const char* key, float defaultValue)
    {
        return context && key ? static_cast<const EditorWorkspace*>(context)->GetSplitter(key, defaultValue) :
            defaultValue;
    }
}

PluginPanelModule::PluginPanelModule(const wchar_t* dllName)
    : m_DllName(dllName)
{
}

PluginPanelModule::~PluginPanelModule()
{
    DestroyPanels(m_Panels);
}

const PluginPanelModule::Panel* PluginPanelModule::FindPanel(std::wstring_view id) const
{
    const auto found = std::find_if(m_Panels.begin(), m_Panels.end(),
        [id](const Panel& panel) { return panel.Id == id; });
    return found != m_Panels.end() ? &*found : nullptr;
}

void PluginPanelModule::DestroyPanels(std::vector<Panel>& panels) const
{
    for (auto& panel : panels)
    {
        if (panel.Instance && panel.ApiV2.Destroy)
            panel.ApiV2.Destroy(panel.Instance);
        panel.Instance = nullptr;
    }
}

bool PluginPanelModule::Reload()
{
    PluginModule candidate;
    return candidate.Open(m_DllName.c_str()) && Adopt(candidate);
}

bool PluginPanelModule::Adopt(PluginModule& candidate)
{
    const auto v2Symbol = candidate.FindSymbol(PluginEntryV2);
    const auto getApiV2 = reinterpret_cast<GetPluginApiV2>(v2Symbol);
    const auto* apiV2 = getApiV2 ? getApiV2() : nullptr;
    std::vector<Panel> nextPanels;

    if (apiV2)
    {
        if (apiV2->Size != sizeof(PluginApiV2) || apiV2->PanelSize != sizeof(PanelRegistrationV2) ||
            apiV2->DrawContextSize != sizeof(PanelDrawContextV2) ||
            apiV2->HostServicesSize != sizeof(PanelHostServicesV2) || apiV2->PanelCount == 0 || !apiV2->Panels)
        {
            EDITOR_LOG_ERROR("Editor panel plugin has an incompatible V2 API: {}", Engine::Unicode::WideToUtf8(m_DllName));
            return false;
        }

        nextPanels.reserve(apiV2->PanelCount);
        for (std::uint32_t i = 0; i < apiV2->PanelCount; ++i)
        {
            const auto& panel = apiV2->Panels[i];
            if (!panel.Id || !*panel.Id || !panel.TitleKey || !*panel.TitleKey || !panel.Create || !panel.Destroy ||
                !panel.GetStateSize || !panel.CaptureState || !panel.Update || !panel.Draw ||
                !panel.SaveWorkspace || !panel.RestoreWorkspace ||
                std::any_of(nextPanels.begin(), nextPanels.end(),
                    [&panel](const Panel& entry) { return entry.Id == panel.Id; }))
            {
                EDITOR_LOG_ERROR("Editor panel plugin has an invalid or duplicate V2 panel: {}",
                    Engine::Unicode::WideToUtf8(m_DllName));
                return false;
            }

            nextPanels.push_back({ panel.Id, panel.TitleKey, nullptr, panel, nullptr });
        }

        if (!m_Panels.empty() &&
            (m_Panels.size() != nextPanels.size() ||
                std::any_of(nextPanels.begin(), nextPanels.end(),
                    [this](const Panel& panel) { return FindPanel(panel.Id) == nullptr; })))
        {
            EDITOR_LOG_ERROR("Editor panel IDs changed; unload and load the plugin again: {}", Engine::Unicode::WideToUtf8(m_DllName));
            return false;
        }

        for (auto& panel : nextPanels)
        {
            const auto* previous = FindPanel(panel.Id);
            std::vector<std::byte> state;
            if (previous && previous->ApiV2.Create &&
                previous->ApiV2.StateVersion == panel.ApiV2.StateVersion)
            {
                const auto stateSize = previous->ApiV2.GetStateSize(previous->Instance);
                if (stateSize > MaxPanelStateSize || stateSize > std::numeric_limits<std::size_t>::max())
                {
                    EDITOR_LOG_ERROR("Editor panel plugin state is too large to reload: {}", Engine::Unicode::WideToUtf8(m_DllName));
                    DestroyPanels(nextPanels);
                    return false;
                }

                state.resize(static_cast<std::size_t>(stateSize));
                if (!previous->ApiV2.CaptureState(previous->Instance, state.data(), stateSize))
                {
                    EDITOR_LOG_ERROR("Editor panel plugin could not capture state for reload: {}",
                        Engine::Unicode::WideToUtf8(m_DllName));
                    DestroyPanels(nextPanels);
                    return false;
                }
            }

            panel.Instance = panel.ApiV2.Create(state.empty() ? nullptr : state.data(), state.size());
            if (!panel.Instance)
            {
                EDITOR_LOG_ERROR("Editor panel plugin could not create or restore a V2 panel: {}",
                    Engine::Unicode::WideToUtf8(m_DllName));
                DestroyPanels(nextPanels);
                return false;
            }
        }
    }
    else
    {
        const auto getApiV1 = reinterpret_cast<GetPluginApiV1>(candidate.FindSymbol(PluginEntryV1));
        const auto* apiV1 = getApiV1 ? getApiV1() : nullptr;
        if (!apiV1 || apiV1->Size != sizeof(PluginApiV1) || apiV1->PanelSize != sizeof(PanelRegistrationV1) ||
            apiV1->DrawContextSize != sizeof(PanelDrawContextV1) || apiV1->PanelCount == 0 || !apiV1->Panels)
        {
            EDITOR_LOG_ERROR("Editor panel plugin has an incompatible V1 or V2 API: {}", Engine::Unicode::WideToUtf8(m_DllName));
            return false;
        }

        nextPanels.reserve(apiV1->PanelCount);
        for (std::uint32_t i = 0; i < apiV1->PanelCount; ++i)
        {
            const auto& panel = apiV1->Panels[i];
            if (!panel.Id || !*panel.Id || !panel.TitleKey || !*panel.TitleKey || !panel.Draw ||
                std::any_of(nextPanels.begin(), nextPanels.end(),
                    [&panel](const Panel& entry) { return entry.Id == panel.Id; }))
            {
                EDITOR_LOG_ERROR("Editor panel plugin has an invalid or duplicate V1 panel: {}",
                    Engine::Unicode::WideToUtf8(m_DllName));
                return false;
            }

            nextPanels.push_back({ panel.Id, panel.TitleKey, panel.Draw, {}, nullptr });
        }

        if (!m_Panels.empty() &&
            (m_Panels.size() != nextPanels.size() ||
                std::any_of(nextPanels.begin(), nextPanels.end(),
                    [this](const Panel& panel) { return FindPanel(panel.Id) == nullptr; })))
        {
            EDITOR_LOG_ERROR("Editor panel IDs changed; unload and load the plugin again: {}", Engine::Unicode::WideToUtf8(m_DllName));
            return false;
        }
    }

    DestroyPanels(m_Panels);
    m_Module.Swap(candidate);
    m_Panels.swap(nextPanels);
    return true;
}

void PluginPanelModule::Update(std::wstring_view id, float dt)
{
    if (const auto* panel = FindPanel(id); panel && panel->ApiV2.Update)
        panel->ApiV2.Update(panel->Instance, dt);
}

void PluginPanelModule::Draw(std::wstring_view id, const PanelHostServicesV2& host)
{
    const auto* panel = FindPanel(id);
    if (!panel)
        return;

    if (panel->ApiV2.Draw)
    {
        ImGuiMemAllocFunc allocate = nullptr;
        ImGuiMemFreeFunc free = nullptr;
        void* allocatorData = nullptr;
        ImGui::GetAllocatorFunctions(&allocate, &free, &allocatorData);
        const PanelDrawContextV2 context{
            static_cast<std::uint32_t>(ImGui::GetFrameCount()), &host, ImGui::GetCurrentContext(),
            allocate, free, allocatorData
        };
        panel->ApiV2.Draw(panel->Instance, context);
        return;
    }

    const PanelDrawContextV1 context{
        static_cast<std::uint32_t>(ImGui::GetFrameCount()),
        [](const char* key, std::uint32_t value) {
            const auto text = LOCAL_FMT(key, value);
            ImGui::TextUnformatted(text.c_str());
        },
    };
    panel->DrawV1(context);
}

bool PluginPanelModule::Command(std::wstring_view id, PanelCommandV2 command, const std::vector<std::filesystem::path>& paths,
    std::uint32_t flags)
{
    const auto* panel = FindPanel(id);
    if (!panel || !panel->ApiV2.Command)
        return false;

    std::vector<const wchar_t*> raw;
    raw.reserve(paths.size());
    for (const auto& path : paths)
        raw.push_back(path.c_str());
    return panel->ApiV2.Command(panel->Instance, command, raw.data(), static_cast<std::uint32_t>(raw.size()), flags);
}

void PluginPanelModule::PrepareRelocation(std::wstring_view id, AssetPathRelocation& relocation)
{
    const auto* panel = FindPanel(id);
    if (!panel || !panel->ApiV2.PrepareRelocation)
        return;

    const PanelRelocationV2 adapter{ &relocation, &TrackRelocationPath, &AfterRelocationCommit };
    panel->ApiV2.PrepareRelocation(panel->Instance, &adapter);
}

void PluginPanelModule::CaptureWorkspace(std::wstring_view id, EditorWorkspace& workspace) const
{
    const auto* panel = FindPanel(id);
    if (panel && panel->ApiV2.SaveWorkspace)
        panel->ApiV2.SaveWorkspace(panel->Instance, &workspace, SetWorkspaceFloat);
}

void PluginPanelModule::RestoreWorkspace(std::wstring_view id, const EditorWorkspace& workspace)
{
    const auto* panel = FindPanel(id);
    if (panel && panel->ApiV2.RestoreWorkspace)
        panel->ApiV2.RestoreWorkspace(panel->Instance, &workspace, GetWorkspaceFloat);
}

PluginPanel::PluginPanel(std::shared_ptr<PluginPanelModule> module, const std::wstring& id,
    std::string windowId, EPanelMenuCategory category)
    : m_Module(std::move(module)), m_WindowId(std::move(windowId)), m_Category(category)
{
    m_Name = id;
}

string PluginPanel::GetDisplayName() const
{
    const auto* panel = m_Module->FindPanel(m_Name);
    return panel ? LOCAL(panel->TitleKey) : IImGui::GetDisplayName();
}

void PluginPanel::Draw()
{
    if (!m_Open)
        return;

    const auto* panel = m_Module->FindPanel(m_Name);
    if (!panel)
        return;

    if (panel->ApiV2.Id && panel->ApiV2.InitialWidth > 0.0f && panel->ApiV2.InitialHeight > 0.0f)
        ImGui::SetNextWindowSize(ImVec2(panel->ApiV2.InitialWidth, panel->ApiV2.InitialHeight), ImGuiCond_FirstUseEver);

    const auto title = LOCAL(panel->TitleKey) + "###" + m_WindowId;
    if (BeginPanelWindow(title.c_str(), m_Open, static_cast<ImGuiWindowFlags>(panel->ApiV2.WindowFlags)))
    {
        static const PanelHostServicesV2 host{
            &IsRightMouseButtonDown,
            &GetEngineTaskMetrics,
            &ResetAssetReferenceTimings,
            &SetGpuDrivenGeometry,
            &Notify,
            &OpenAsset,
            &RevealAsset,
            &CanRepairAssetReferenceSource,
            &RecordAssetReferenceTiming,
        };
        m_Module->Draw(m_Name, host);
    }
    ImGui::End();
}

void PluginPanel::Update(f32 dt)
{
    m_Module->Update(m_Name, dt);
}

bool PluginPanel::Command(PanelCommandV2 command, const std::vector<std::filesystem::path>& paths, std::uint32_t flags)
{
    return m_Module->Command(m_Name, command, paths, flags);
}

void PluginPanel::PrepareAssetPathRelocation(AssetPathRelocation& relocation)
{
    m_Module->PrepareRelocation(m_Name, relocation);
}

void PluginPanel::CaptureState(EditorWorkspace& workspace) const
{
    IImGui::CaptureState(workspace);
    m_Module->CaptureWorkspace(m_Name, workspace);
}

void PluginPanel::RestoreState(const EditorWorkspace& workspace)
{
    IImGui::RestoreState(workspace);
    m_Module->RestoreWorkspace(m_Name, workspace);
}

END
