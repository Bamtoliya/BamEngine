#include "ImGuiManager.h"

#include "ContentBrowserPanel.h"
#include "EditorLayoutPreset.h"
#include "EditorSettingsService.h"
#include "Functions.h"
#include "LocalizationManager.h"
#include "Logger.h"
#include "NotificationManager.h"
#include "ProjectSessionManager.h"
#include "ResourceEditorInterface.h"

#include <imgui_internal.h>

#ifdef new
#undef new
#define BAM_RESTORE_DBG_NEW_LAYOUT
#endif
#include <glaze/glaze.hpp>
#ifdef BAM_RESTORE_DBG_NEW_LAYOUT
#undef BAM_RESTORE_DBG_NEW_LAYOUT
#define new DBG_NEW
#endif

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <string_view>

namespace Editor
{
    struct CustomEditorLayoutDocument
    {
        std::uint32_t SchemaVersion = 1;
        std::string Name;
        std::string ImGuiLayout;
        std::map<std::string, bool> PanelOpenStates;
        std::map<std::string, float> SplitterStates;
    };
}

BEGIN(Editor)

namespace
{
    std::string ResolveDockWindowName(const ImGuiManager& manager, const wchar_t* panelName, const char* stableWindowId)
    {
        if (IImGui* panel = manager.FindRegisteredPanel(panelName))
            return panel->GetDisplayName() + "###" + stableWindowId;
        return std::string("###") + stableWindowId;
    }

    void DockWindowByPanel(const ImGuiManager& manager, const wchar_t* panelName, const char* stableWindowId, ImGuiID nodeId)
    {
        if (nodeId == 0)
            return;
        const std::string windowName = ResolveDockWindowName(manager, panelName, stableWindowId);
        ImGui::DockBuilderDockWindow(windowName.c_str(), nodeId);
    }

    std::string TrimUtf8(std::string_view input)
    {
        std::size_t begin = 0;
        while (begin < input.size() && std::isspace(static_cast<unsigned char>(input[begin])) != 0)
            ++begin;
        std::size_t end = input.size();
        while (end > begin && std::isspace(static_cast<unsigned char>(input[end - 1])) != 0)
            --end;
        return std::string(input.substr(begin, end - begin));
    }

    std::string ToLowerAscii(std::string_view input)
    {
        std::string result;
        result.reserve(input.size());
        for (const char ch : input)
            result.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
        return result;
    }

    bool EqualsIgnoreCaseAscii(std::string_view a, std::string_view b)
    {
        if (a.size() != b.size())
            return false;
        for (std::size_t i = 0; i < a.size(); ++i)
        {
            if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
                return false;
        }
        return true;
    }

    bool IsWindowsReservedDeviceName(std::string_view stem)
    {
        const std::string lower = ToLowerAscii(stem);
        static constexpr std::array<std::string_view, 22> Reserved = {
            "con", "prn", "aux", "nul",
            "com1", "com2", "com3", "com4", "com5", "com6", "com7", "com8", "com9",
            "lpt1", "lpt2", "lpt3", "lpt4", "lpt5", "lpt6", "lpt7", "lpt8", "lpt9"
        };
        return std::find(Reserved.begin(), Reserved.end(), lower) != Reserved.end();
    }

    std::uint64_t HashFnv1a64(std::string_view value)
    {
        std::uint64_t hash = 14695981039346656037ull;
        for (const unsigned char ch : value)
        {
            hash ^= ch;
            hash *= 1099511628211ull;
        }
        return hash;
    }

    std::string MakeSafeLayoutFileStem(std::string_view displayName)
    {
        std::string sanitized;
        sanitized.reserve(displayName.size());
        for (const char raw : displayName)
        {
            const unsigned char ch = static_cast<unsigned char>(raw);
            if (ch < 0x20 || raw == '<' || raw == '>' || raw == ':' || raw == '"' ||
                raw == '/' || raw == '\\' || raw == '|' || raw == '?' || raw == '*')
            {
                sanitized.push_back('_');
            }
            else
            {
                sanitized.push_back(raw);
            }
        }

        while (!sanitized.empty() && (sanitized.back() == ' ' || sanitized.back() == '.'))
            sanitized.pop_back();
        while (!sanitized.empty() && (sanitized.front() == ' ' || sanitized.front() == '.'))
            sanitized.erase(sanitized.begin());

        if (sanitized.empty() || IsWindowsReservedDeviceName(sanitized))
        {
            char hexBuf[32]{};
            std::snprintf(hexBuf, sizeof(hexBuf), "layout_%016llx",
                static_cast<unsigned long long>(HashFnv1a64(displayName)));
            return std::string(hexBuf);
        }

        if (sanitized.size() > 80)
            sanitized.resize(80);
        return sanitized;
    }

    bool ReadCustomLayoutFile(const std::filesystem::path& path, CustomEditorLayoutDocument& outDoc)
    {
        std::ifstream file(path, std::ios::in | std::ios::binary);
        if (!file.is_open())
            return false;

        std::ostringstream buffer;
        buffer << file.rdbuf();
        const std::string content = buffer.str();
        if (content.empty())
            return false;

        CustomEditorLayoutDocument parsed{};
        const auto parseError = glz::read<glz::opts{ .error_on_unknown_keys = false }>(parsed, content);
        if (parseError)
        {
            BAM_LOG(Warn, "Editor", "Layout", "Custom layout parse failed ({}): {}",
                Engine::Unicode::WideToUtf8(path.filename().wstring()),
                glz::format_error(parseError, content));
            return false;
        }

        parsed.Name = TrimUtf8(parsed.Name);
        if (parsed.Name.empty())
            return false;

        outDoc = std::move(parsed);
        return true;
    }

    bool WriteCustomLayoutFile(const std::filesystem::path& path, const CustomEditorLayoutDocument& doc)
    {
        std::string jsonBuffer;
        const auto writeError = glz::write<glz::opts{ .prettify = true }>(doc, jsonBuffer);
        if (writeError)
        {
            BAM_LOG(Warn, "Editor", "Layout", "Custom layout serialization failed for '{}'", doc.Name);
            return false;
        }

        std::error_code ec;
        if (path.has_parent_path())
            std::filesystem::create_directories(path.parent_path(), ec);

        std::filesystem::path tempPath = path;
        tempPath += L".tmp";
        {
            std::ofstream out(tempPath, std::ios::out | std::ios::binary | std::ios::trunc);
            if (!out.is_open())
                return false;
            out.write(jsonBuffer.data(), static_cast<std::streamsize>(jsonBuffer.size()));
            out.flush();
            if (!out.good())
                return false;
        }

        std::filesystem::rename(tempPath, path, ec);
        if (ec)
        {
            ec.clear();
            std::filesystem::copy_file(tempPath, path, std::filesystem::copy_options::overwrite_existing, ec);
            std::error_code removeEc;
            std::filesystem::remove(tempPath, removeEc);
            if (ec)
                return false;
        }

        return true;
    }

    bool HasUnsavedResourceEditorChanges(IImGui* panel)
    {
        if (auto* resourceEditor = dynamic_cast<ResourceEditorInterface*>(panel))
            return resourceEditor->HasUnsavedResourceChanges();
        return false;
    }
}

void ImGuiManager::RequestLayoutPreset(EEditorLayoutPreset preset, bool showNotification)
{
    m_PendingCustomLayoutName.reset();
    m_NotifyPendingCustomLayout = false;
    m_PendingLayoutPreset = preset;
    m_NotifyPendingLayoutPreset = showNotification;
    ApplyLayoutPanelVisibility(preset);
}

std::filesystem::path ImGuiManager::GetCustomLayoutsDirectory() const
{
    if (EditorSettingsService::IsCreated())
    {
        const auto& prefPath = EditorSettingsService::Get().GetPreferencesPath();
        if (!prefPath.empty())
            return prefPath.parent_path() / "Layouts";
    }
    return {};
}

void ImGuiManager::EnsureCustomLayoutsLoaded()
{
    if (!m_CustomLayoutsLoaded)
        RefreshCustomLayouts();
}

void ImGuiManager::RefreshCustomLayouts()
{
    m_CustomLayouts.clear();
    m_CustomLayoutsLoaded = true;

    const std::filesystem::path dir = GetCustomLayoutsDirectory();
    if (dir.empty())
        return;

    std::error_code ec;
    if (!std::filesystem::exists(dir, ec) || !std::filesystem::is_directory(dir, ec))
        return;

    for (const auto& entry : std::filesystem::directory_iterator(dir, ec))
    {
        if (ec)
            break;
        if (!entry.is_regular_file(ec))
            continue;
        if (entry.path().extension() != L".json")
            continue;

        CustomEditorLayoutDocument doc{};
        if (!ReadCustomLayoutFile(entry.path(), doc))
            continue;

        m_CustomLayouts.push_back(CustomEditorLayoutInfo{
            .Name = std::move(doc.Name),
            .FilePath = entry.path()
        });
    }

    std::sort(m_CustomLayouts.begin(), m_CustomLayouts.end(),
        [](const CustomEditorLayoutInfo& a, const CustomEditorLayoutInfo& b)
        {
            const std::string la = ToLowerAscii(a.Name);
            const std::string lb = ToLowerAscii(b.Name);
            if (la != lb)
                return la < lb;
            return a.Name < b.Name;
        });
}

bool ImGuiManager::SaveCurrentLayoutAs(std::string_view name, bool showNotification)
{
    const std::string trimmedName = TrimUtf8(name);
    if (trimmedName.empty())
        return false;

    const std::filesystem::path dir = GetCustomLayoutsDirectory();
    if (dir.empty())
    {
        if (showNotification && NotificationManager::IsCreated())
        {
            NotificationManager::Get().AddNotification(
                LOCAL("ToolBar.Layouts"), LOCAL("ToolBar.LayoutSaveFailedToast"), ELogLevel::Warn, 3.0f);
        }
        return false;
    }

    EnsureCustomLayoutsLoaded();

    EditorWorkspace snapshot{};
    CaptureWorkspace(snapshot);

    CustomEditorLayoutDocument doc{};
    doc.SchemaVersion = 1;
    doc.Name = trimmedName;
    doc.ImGuiLayout = std::move(snapshot.ImGuiLayout);
    doc.SplitterStates = std::move(snapshot.SplitterStates);

    for (const auto& [panelNameWide, isOpen] : snapshot.PanelOpenStates)
        doc.PanelOpenStates[Engine::Unicode::WideToUtf8(panelNameWide)] = isOpen;

    for (const IImGui* panel : m_ImGuiPanels)
    {
        if (!panel)
            continue;
        doc.PanelOpenStates[Engine::Unicode::WideToUtf8(panel->GetName())] = panel->IsOpen();
    }

    std::filesystem::path targetPath;
    for (const auto& existing : m_CustomLayouts)
    {
        if (EqualsIgnoreCaseAscii(existing.Name, trimmedName))
        {
            targetPath = existing.FilePath;
            break;
        }
    }

    if (targetPath.empty())
    {
        const std::string baseStem = MakeSafeLayoutFileStem(trimmedName);
        std::error_code ec;
        for (int suffix = 1; suffix < 1000; ++suffix)
        {
            const std::string candidateStem = (suffix == 1) ? baseStem : (baseStem + "_" + std::to_string(suffix));
            const std::filesystem::path candidate = dir / std::filesystem::u8path(candidateStem + ".json");
            if (!std::filesystem::exists(candidate, ec))
            {
                targetPath = candidate;
                break;
            }
        }
    }

    const bool saved = !targetPath.empty() && WriteCustomLayoutFile(targetPath, doc);
    if (saved)
    {
        RefreshCustomLayouts();
        if (showNotification && NotificationManager::IsCreated())
        {
            NotificationManager::Get().AddNotification(
                LOCAL("ToolBar.Layouts"), LOCAL_FMT("ToolBar.LayoutSavedToast", trimmedName), ELogLevel::Info, 2.5f);
        }
    }
    else if (showNotification && NotificationManager::IsCreated())
    {
        NotificationManager::Get().AddNotification(
            LOCAL("ToolBar.Layouts"), LOCAL("ToolBar.LayoutSaveFailedToast"), ELogLevel::Warn, 3.0f);
    }

    return saved;
}

void ImGuiManager::RequestCustomLayout(std::string_view name, bool showNotification)
{
    const std::string trimmedName = TrimUtf8(name);
    if (trimmedName.empty())
        return;

    m_PendingLayoutPreset.reset();
    m_NotifyPendingLayoutPreset = false;
    m_PendingCustomLayoutName = trimmedName;
    m_NotifyPendingCustomLayout = showNotification;
}

bool ImGuiManager::DeleteCustomLayout(std::string_view name, bool showNotification)
{
    const std::string trimmedName = TrimUtf8(name);
    if (trimmedName.empty())
        return false;

    EnsureCustomLayoutsLoaded();

    std::filesystem::path targetPath;
    for (const auto& existing : m_CustomLayouts)
    {
        if (EqualsIgnoreCaseAscii(existing.Name, trimmedName))
        {
            targetPath = existing.FilePath;
            break;
        }
    }

    std::error_code ec;
    const bool deleted = !targetPath.empty() && std::filesystem::remove(targetPath, ec) && !ec;
    if (deleted)
    {
        RefreshCustomLayouts();
        if (showNotification && NotificationManager::IsCreated())
        {
            NotificationManager::Get().AddNotification(
                LOCAL("ToolBar.Layouts"), LOCAL_FMT("ToolBar.LayoutDeletedToast", trimmedName), ELogLevel::Info, 2.5f);
        }
    }
    else if (showNotification && NotificationManager::IsCreated())
    {
        NotificationManager::Get().AddNotification(
            LOCAL("ToolBar.Layouts"), LOCAL("ToolBar.LayoutDeleteFailedToast"), ELogLevel::Warn, 3.0f);
    }

    return deleted;
}

void ImGuiManager::ApplyPendingCustomLayout(ImGuiID dockspaceId)
{
    if (!m_PendingCustomLayoutName.has_value() || dockspaceId == 0)
        return;

    const std::string layoutName = std::move(*m_PendingCustomLayoutName);
    const bool notify = m_NotifyPendingCustomLayout;
    m_PendingCustomLayoutName.reset();
    m_NotifyPendingCustomLayout = false;

    EnsureCustomLayoutsLoaded();

    std::filesystem::path targetPath;
    for (const auto& existing : m_CustomLayouts)
    {
        if (EqualsIgnoreCaseAscii(existing.Name, layoutName))
        {
            targetPath = existing.FilePath;
            break;
        }
    }

    CustomEditorLayoutDocument doc{};
    if (targetPath.empty() || !ReadCustomLayoutFile(targetPath, doc))
    {
        if (notify && NotificationManager::IsCreated())
        {
            NotificationManager::Get().AddNotification(
                LOCAL("ToolBar.Layouts"), LOCAL("ToolBar.LayoutLoadFailedToast"), ELogLevel::Warn, 3.0f);
        }
        return;
    }

    EditorWorkspace mergedWorkspace{};
    CaptureWorkspace(mergedWorkspace);
    mergedWorkspace.ImGuiLayout = doc.ImGuiLayout;
    mergedWorkspace.PanelOpenStates.clear();
    for (const auto& [panelNameUtf8, isOpen] : doc.PanelOpenStates)
        mergedWorkspace.PanelOpenStates[Engine::Unicode::Utf8ToWide(panelNameUtf8)] = isOpen;
    if (!doc.SplitterStates.empty())
        mergedWorkspace.SplitterStates = doc.SplitterStates;

    if (!doc.ImGuiLayout.empty())
        ImGui::LoadIniSettingsFromMemory(doc.ImGuiLayout.data(), doc.ImGuiLayout.size());

    for (int32 index = 1; index < ContentBrowserPanel::MaxInstances; ++index)
    {
        const auto saved = mergedWorkspace.PanelOpenStates.find(L"Content Browser " + std::to_wstring(index + 1));
        if (saved != mergedWorkspace.PanelOpenStates.end() && saved->second)
            ContentBrowserPanel::CreateInstance(index);
    }

    for (IImGui* panel : m_WorkspacePanels)
    {
        if (!panel)
            continue;
        const bool keepOpenForUnsaved = panel->IsOpen() && HasUnsavedResourceEditorChanges(panel);
        panel->RestoreState(mergedWorkspace);
        if (keepOpenForUnsaved)
            panel->SetOpen(true);
    }

    const auto applyPanelVisibility = [&mergedWorkspace](IImGui* panel)
    {
        if (!panel)
            return;
        if (panel->IsOpen() && HasUnsavedResourceEditorChanges(panel))
            return;

        if (ProjectSessionManager::IsCreated() &&
            !ProjectSessionManager::Get().IsEditorPanelEnabledByProject(panel->GetName()))
        {
            panel->SetOpen(false);
            return;
        }

        const auto it = mergedWorkspace.PanelOpenStates.find(panel->GetName());
        panel->SetOpen(it != mergedWorkspace.PanelOpenStates.end() && it->second);
    };

    for (IImGui* panel : m_ImGuiPanels)
        applyPanelVisibility(panel);
    for (IImGui* panel : m_PendingAddPanels)
        applyPanelVisibility(panel);

    if (EditorSettingsService::IsCreated())
    {
        EditorSettingsService::Get().CaptureWorkspace(*this);
        (void)EditorSettingsService::Get().SaveWorkspace();
    }

    if (notify && NotificationManager::IsCreated())
    {
        NotificationManager::Get().AddNotification(
            LOCAL("ToolBar.Layouts"), LOCAL_FMT("ToolBar.LayoutLoadedToast", doc.Name), ELogLevel::Info, 2.5f);
    }
}

void ImGuiManager::ApplyLayoutPanelVisibility(EEditorLayoutPreset preset)
{
    const auto applyPanel = [preset](IImGui* panel)
    {
        if (!panel)
            return;

        // 저장되지 않은 편집 내용이 있는 리소스 편집기는 레이아웃 전환 시 강제로 닫지 않는다.
        if (HasUnsavedResourceEditorChanges(panel))
            return;

        const bool shouldOpen = EditorLayoutPresets::IsPanelOpenInPreset(preset, panel->GetName());
        panel->SetOpen(shouldOpen);
    };

    for (IImGui* panel : m_ImGuiPanels)
        applyPanel(panel);
    for (IImGui* panel : m_PendingAddPanels)
        applyPanel(panel);
}

void ImGuiManager::ApplyPendingLayoutPreset(ImGuiID dockspaceId, ImVec2 dockSize)
{
    if (m_PendingCustomLayoutName.has_value())
    {
        ApplyPendingCustomLayout(dockspaceId);
        return;
    }

    if (!m_PendingLayoutPreset.has_value() || dockspaceId == 0)
        return;

    const EEditorLayoutPreset preset = *m_PendingLayoutPreset;
    const bool notify = m_NotifyPendingLayoutPreset;
    m_PendingLayoutPreset.reset();
    m_NotifyPendingLayoutPreset = false;

    ApplyLayoutPanelVisibility(preset);

    ImGui::DockBuilderRemoveNode(dockspaceId);
    ImGui::DockBuilderAddNode(dockspaceId, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dockspaceId, dockSize);

    ImGuiID mainId = dockspaceId;

    switch (preset)
    {
    case EEditorLayoutPreset::Default:
    {
        ImGuiID leftId = 0;
        ImGuiID rightId = 0;
        ImGuiID bottomId = 0;
        ImGui::DockBuilderSplitNode(mainId, ImGuiDir_Left, 0.18f, &leftId, &mainId);
        ImGui::DockBuilderSplitNode(mainId, ImGuiDir_Right, 0.24f, &rightId, &mainId);
        ImGui::DockBuilderSplitNode(mainId, ImGuiDir_Down, 0.27f, &bottomId, &mainId);

        DockWindowByPanel(*this, L"Hierarchy Panel", "HierarchyPanel", leftId);
        DockWindowByPanel(*this, L"Inspector", "InspectorPanel", rightId);
        DockWindowByPanel(*this, L"Console", "ConsolePanel", bottomId);
        DockWindowByPanel(*this, L"Content Browser", "ContentBrowserPanel", bottomId);
        DockWindowByPanel(*this, L"Game View", "Game View", mainId);
        DockWindowByPanel(*this, L"Scene View", "Scene View", mainId);
        break;
    }
    case EEditorLayoutPreset::TwoD:
    {
        ImGuiID leftId = 0;
        ImGuiID rightId = 0;
        ImGuiID rightBottomId = 0;
        ImGuiID bottomId = 0;
        ImGui::DockBuilderSplitNode(mainId, ImGuiDir_Left, 0.17f, &leftId, &mainId);
        ImGui::DockBuilderSplitNode(mainId, ImGuiDir_Right, 0.26f, &rightId, &mainId);
        ImGui::DockBuilderSplitNode(rightId, ImGuiDir_Down, 0.45f, &rightBottomId, &rightId);
        ImGui::DockBuilderSplitNode(mainId, ImGuiDir_Down, 0.24f, &bottomId, &mainId);

        DockWindowByPanel(*this, L"Hierarchy Panel", "HierarchyPanel", leftId);
        DockWindowByPanel(*this, L"Inspector", "InspectorPanel", rightId);
        DockWindowByPanel(*this, L"Tile Palette", "Tile Palette", rightBottomId);
        DockWindowByPanel(*this, L"Content Browser", "ContentBrowserPanel", bottomId);
        DockWindowByPanel(*this, L"UI View", "UI View", mainId);
        DockWindowByPanel(*this, L"Game View", "Game View", mainId);
        DockWindowByPanel(*this, L"Scene View", "Scene View", mainId);
        break;
    }
    case EEditorLayoutPreset::WideViewport:
    {
        ImGuiID rightId = 0;
        ImGuiID rightTopId = 0;
        ImGuiID bottomId = 0;
        ImGui::DockBuilderSplitNode(mainId, ImGuiDir_Right, 0.23f, &rightId, &mainId);
        ImGui::DockBuilderSplitNode(rightId, ImGuiDir_Up, 0.42f, &rightTopId, &rightId);
        ImGui::DockBuilderSplitNode(mainId, ImGuiDir_Down, 0.21f, &bottomId, &mainId);

        DockWindowByPanel(*this, L"Hierarchy Panel", "HierarchyPanel", rightTopId);
        DockWindowByPanel(*this, L"Inspector", "InspectorPanel", rightId);
        DockWindowByPanel(*this, L"Content Browser", "ContentBrowserPanel", bottomId);
        DockWindowByPanel(*this, L"Game View", "Game View", mainId);
        DockWindowByPanel(*this, L"Scene View", "Scene View", mainId);
        break;
    }
    case EEditorLayoutPreset::ScriptingGraph:
    {
        ImGuiID leftId = 0;
        ImGuiID rightId = 0;
        ImGuiID bottomId = 0;
        ImGuiID graphId = 0;
        ImGui::DockBuilderSplitNode(mainId, ImGuiDir_Left, 0.16f, &leftId, &mainId);
        ImGui::DockBuilderSplitNode(mainId, ImGuiDir_Right, 0.22f, &rightId, &mainId);
        ImGui::DockBuilderSplitNode(mainId, ImGuiDir_Down, 0.22f, &bottomId, &mainId);
        ImGui::DockBuilderSplitNode(mainId, ImGuiDir_Down, 0.48f, &graphId, &mainId);

        DockWindowByPanel(*this, L"Hierarchy Panel", "HierarchyPanel", leftId);
        DockWindowByPanel(*this, L"Inspector", "InspectorPanel", rightId);
        DockWindowByPanel(*this, L"Content Browser", "ContentBrowserPanel", bottomId);
        DockWindowByPanel(*this, L"Console", "ConsolePanel", bottomId);
        DockWindowByPanel(*this, L"Animator Graph", "AnimatorGraphPanel", graphId);
        DockWindowByPanel(*this, L"Graph", "GraphPanel", graphId);
        DockWindowByPanel(*this, L"Game View", "Game View", mainId);
        DockWindowByPanel(*this, L"Scene View", "Scene View", mainId);
        break;
    }
    }

    ImGui::DockBuilderFinish(dockspaceId);

    if (IImGui* sceneView = FindRegisteredPanel(L"Scene View"))
        sceneView->Focus();

    if (notify && NotificationManager::IsCreated())
    {
        const auto& info = EditorLayoutPresets::GetInfo(preset);
        NotificationManager::Get().AddNotification(
            LOCAL("ToolBar.Layouts"), LOCAL(info.DisplayNameKey), ELogLevel::Info, 2.5f);
    }
}

END
