#include "ImGuiManager.h"

#include "EditorLayoutPreset.h"
#include "NotificationManager.h"
#include "ResourceEditorInterface.h"

#include <imgui_internal.h>

#include <string>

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
}

void ImGuiManager::RequestLayoutPreset(EEditorLayoutPreset preset, bool showNotification)
{
    m_PendingLayoutPreset = preset;
    m_NotifyPendingLayoutPreset = showNotification;
    ApplyLayoutPanelVisibility(preset);
}

void ImGuiManager::ApplyLayoutPanelVisibility(EEditorLayoutPreset preset)
{
    const auto applyPanel = [preset](IImGui* panel)
    {
        if (!panel)
            return;

        // 저장되지 않은 편집 내용이 있는 리소스 편집기는 레이아웃 전환 시 강제로 닫지 않는다.
        if (auto* resourceEditor = dynamic_cast<ResourceEditorInterface*>(panel))
        {
            if (resourceEditor->HasUnsavedResourceChanges())
                return;
        }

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
