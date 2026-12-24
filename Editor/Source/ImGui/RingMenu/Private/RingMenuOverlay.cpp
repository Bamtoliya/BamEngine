#include "RingMenuOverlay.h"
#include "EditorUI.h"
#include "GizmoHelper.h"
#include "IconsFontAwesome7.h"
#include "ImGuiManager.h"
#include "InputManager.h"
#include "LocalizationManager.h"
#include "SceneViewportPanel.h"
#include "ShortcutManager.h"

#include <algorithm>
#include <cmath>
#include <imgui.h>
#include <numbers>

BEGIN(Editor)

namespace
{
    constexpr const char* kRingMenuPopupId = "##EditorRingMenuPopup";
    constexpr double kTapThresholdSec = 0.22;

    ImU32 RingMenuScaleAlpha(ImVec4 color, float alpha)
    {
        color.w = std::clamp(alpha, 0.0f, 1.0f);
        return ImGui::ColorConvertFloat4ToU32(color);
    }

    std::string RingMenuResolveItemLabel(const RingMenuItem& item)
    {
        if (!item.LabelKey.empty())
            return LOCAL(item.LabelKey);

        if (ShortcutManager::IsCreated() && !item.CommandId.empty())
        {
            if (const auto* action = ShortcutManager::Get().FindAction(item.CommandId))
                return LOCAL(action->DisplayNameKey);
        }
        return item.CommandId;
    }

    const ImGuiViewport* RingMenuFindViewportContainingPoint(const Engine::vec2& screenPos)
    {
        const auto& platformIO = ImGui::GetPlatformIO();
        for (const ImGuiViewport* vp : platformIO.Viewports)
        {
            if (!vp)
                continue;
            const float x0 = vp->Pos.x;
            const float y0 = vp->Pos.y;
            const float x1 = x0 + vp->Size.x;
            const float y1 = y0 + vp->Size.y;
            if (screenPos.x >= x0 && screenPos.x <= x1 && screenPos.y >= y0 && screenPos.y <= y1)
                return vp;
        }
        return ImGui::GetMainViewport();
    }

    // [innerRadius, outerRadius] x [angleStart, angleEnd] 도넛 섹터를 삼각형 스트립으로 빈틈없이 채운다.
    void RingMenuDrawAnnularSectorFilled(ImDrawList* drawList, const ImVec2& center,
        float innerRadius, float outerRadius, float angleStart, float angleEnd, int segments, ImU32 color)
    {
        if (!drawList || segments <= 0 || outerRadius <= innerRadius)
            return;

        const ImVec2 uv = ImGui::GetFontTexUvWhitePixel();
        const int vtxCount = (segments + 1) * 2;
        const int idxCount = segments * 6;
        const ImDrawIdx baseIdx = static_cast<ImDrawIdx>(drawList->_VtxCurrentIdx);

        drawList->PrimReserve(idxCount, vtxCount);
        for (int s = 0; s <= segments; ++s)
        {
            const float t = static_cast<float>(s) / static_cast<float>(segments);
            const float angle = angleStart + (angleEnd - angleStart) * t;
            const float c = std::cos(angle);
            const float sn = std::sin(angle);
            drawList->PrimWriteVtx(ImVec2(center.x + c * innerRadius, center.y + sn * innerRadius), uv, color);
            drawList->PrimWriteVtx(ImVec2(center.x + c * outerRadius, center.y + sn * outerRadius), uv, color);
        }

        for (int s = 0; s < segments; ++s)
        {
            const ImDrawIdx i0 = static_cast<ImDrawIdx>(baseIdx + s * 2);
            const ImDrawIdx o0 = static_cast<ImDrawIdx>(baseIdx + s * 2 + 1);
            const ImDrawIdx i1 = static_cast<ImDrawIdx>(baseIdx + (s + 1) * 2);
            const ImDrawIdx o1 = static_cast<ImDrawIdx>(baseIdx + (s + 1) * 2 + 1);
            drawList->PrimWriteIdx(i0);
            drawList->PrimWriteIdx(o0);
            drawList->PrimWriteIdx(o1);
            drawList->PrimWriteIdx(i0);
            drawList->PrimWriteIdx(o1);
            drawList->PrimWriteIdx(i1);
        }
    }

    // 서브링 슬롯 외곽에 바깥쪽을 가리키는 작은 삼각형 배지를 그린다.
    void RingMenuDrawSubRingArrow(ImDrawList* drawList, const ImVec2& center, float radius, float angle, float size, ImU32 color)
    {
        const float c = std::cos(angle);
        const float sn = std::sin(angle);
        const float tx = -sn;
        const float ty = c;

        const ImVec2 tip(center.x + c * (radius + size * 0.55f), center.y + sn * (radius + size * 0.55f));
        const ImVec2 baseCenter(center.x + c * (radius - size * 0.45f), center.y + sn * (radius - size * 0.45f));
        const ImVec2 left(baseCenter.x + tx * (size * 0.6f), baseCenter.y + ty * (size * 0.6f));
        const ImVec2 right(baseCenter.x - tx * (size * 0.6f), baseCenter.y - ty * (size * 0.6f));
        drawList->AddTriangleFilled(tip, right, left, color);
    }

    const char* RingMenuIconForAction(std::string_view actionId, const SceneViewportPanel* vp)
    {
        if (actionId == "Viewport.GizmoTranslate") return ICON_FA_ARROWS_UP_DOWN_LEFT_RIGHT;
        if (actionId == "Viewport.GizmoRotate") return ICON_FA_ARROWS_ROTATE;
        if (actionId == "Viewport.GizmoScale") return ICON_FA_UP_RIGHT_AND_DOWN_LEFT_FROM_CENTER;
        if (actionId == "Viewport.GizmoSelect") return ICON_FA_ARROW_POINTER;
        if (actionId == "Viewport.ToggleCoord")
            return (vp && vp->GetGizmoMode() == ImGuizmo::LOCAL) ? ICON_FA_CUBE : ICON_FA_GLOBE;
        if (actionId == "Viewport.TogglePivot")
            return (vp && vp->GetGizmoPivotMode() == GizmoPivotMode::Pivot) ? ICON_FA_LOCATION_CROSSHAIRS : ICON_FA_CIRCLE_DOT;
        if (actionId == "Viewport.ToggleSnap") return ICON_FA_MAGNET;
        if (actionId == "Viewport.ToggleVertexSnap") return ICON_FA_CIRCLE_DOT;
        if (actionId == "Viewport.ToggleSurfaceSnap") return ICON_FA_LAYER_GROUP;
        if (actionId == "Viewport.Focus") return ICON_FA_CROSSHAIRS;
        if (actionId == "Viewport.ToggleGrid") return ICON_FA_BORDER_ALL;
        if (actionId == "Viewport.ToggleLock") return ICON_FA_LOCK;
        if (actionId == "Viewport.ToggleRealtime") return ICON_FA_BOLT;
        if (actionId == "Viewport.CycleLayout") return ICON_FA_TABLE_CELLS;
        if (actionId == "Viewport.ToggleCameraPiP") return ICON_FA_VIDEO;
        if (actionId == "Viewport.Screenshot") return ICON_FA_CAMERA;

        if (actionId == "Hierarchy.Rename" || actionId == "Edit.Rename") return ICON_FA_PEN;
        if (actionId == "Edit.Duplicate" || actionId == "Graph.Duplicate") return ICON_FA_CLONE;
        if (actionId == "Edit.Copy" || actionId == "ContentBrowser.CopyFiles") return ICON_FA_COPY;
        if (actionId == "Edit.Paste" || actionId == "Edit.PasteAsChild" || actionId == "ContentBrowser.PasteFiles") return ICON_FA_PASTE;
        if (actionId == "ContentBrowser.CutFiles") return ICON_FA_SCISSORS;
        if (actionId == "Edit.Delete" || actionId == "Graph.Delete" || actionId == "ContentBrowser.DeleteFiles" || actionId == "Timeline.DeleteSelected") return ICON_FA_TRASH;
        if (actionId == "Edit.Deselect") return ICON_FA_XMARK;
        if (actionId == "Edit.Undo" || actionId == "ContentBrowser.UndoFiles") return ICON_FA_ROTATE_LEFT;
        if (actionId == "Edit.Redo" || actionId == "ContentBrowser.RedoFiles") return ICON_FA_ARROWS_ROTATE;

        if (actionId == "Graph.FindNode") return ICON_FA_MAGNIFYING_GLASS;
        if (actionId == "Graph.CreateComment") return ICON_FA_PLUS;
        if (actionId == "Graph.ResetView") return ICON_FA_CROSSHAIRS;
        if (actionId == "Graph.Validate") return ICON_FA_CHECK;
        if (actionId == "Graph.AddNode" || actionId == "MaterialEditor.AddNode") return ICON_FA_CIRCLE_NODES;
        if (actionId == "Graph.AlignTop") return ICON_FA_ARROW_UP;
        if (actionId == "Graph.AlignBottom") return ICON_FA_ARROW_DOWN;
        if (actionId == "Graph.AlignLeft") return ICON_FA_ARROW_LEFT;
        if (actionId == "Graph.AlignRight") return ICON_FA_ARROW_RIGHT;
        if (actionId == "Graph.DistributeHoriz") return ICON_FA_TABLE_CELLS;
        if (actionId == "Graph.DistributeVert") return ICON_FA_LAYER_GROUP;

        if (actionId == "Timeline.PlayPause" || actionId == "PIE.Play") return ICON_FA_PLAY;
        if (actionId == "Timeline.NextFrame" || actionId == "Timeline.NextMarker") return ICON_FA_FORWARD_STEP;
        if (actionId == "Timeline.PrevFrame" || actionId == "Timeline.PrevMarker") return ICON_FA_BACKWARD_STEP;
        if (actionId == "Timeline.ToggleSnap") return ICON_FA_MAGNET;
        if (actionId == "Timeline.ToggleLoop") return ICON_FA_REPEAT;
        if (actionId == "Timeline.ToggleCurveView" || actionId == "Timeline.BakeTimingToCurve") return ICON_FA_BEZIER_CURVE;

        if (actionId == "File.ImportAsset") return ICON_FA_FILE_IMPORT;
        if (actionId.starts_with("File.")) return ICON_FA_FOLDER_OPEN;
        if (actionId.starts_with("Layout.")) return ICON_FA_TABLE_CELLS;
        if (actionId.starts_with("Graph.")) return ICON_FA_DIAGRAM_PROJECT;
        if (actionId.starts_with("Timeline.")) return ICON_FA_FILM;
        return ICON_FA_BOLT;
    }

    const char* RingMenuIconForSubRing(std::string_view subRingId)
    {
        if (subRingId == "Viewport.Snap") return ICON_FA_MAGNET;
        if (subRingId == "Viewport.View") return ICON_FA_EYE;
        if (subRingId == "NodeGraph.Align") return ICON_FA_SLIDERS;
        return ICON_FA_CIRCLE_NODES;
    }

    std::optional<EViewportVisualizationMode> RingMenuParseVisMode(std::string_view commandId)
    {
        if (commandId == "RingCmd.Viewport.VisLit") return EViewportVisualizationMode::Lit;
        if (commandId == "RingCmd.Viewport.VisUnlit") return EViewportVisualizationMode::Unlit;
        if (commandId == "RingCmd.Viewport.VisWireframe") return EViewportVisualizationMode::Wireframe;
        if (commandId == "RingCmd.Viewport.VisNormal") return EViewportVisualizationMode::Normal;
        if (commandId == "RingCmd.Viewport.VisAlbedo") return EViewportVisualizationMode::Albedo;
        return std::nullopt;
    }

    bool RingMenuIsActionActive(std::string_view actionId, const SceneViewportPanel* vp)
    {
        if (!vp)
            return false;

        if (actionId == "Viewport.GizmoTranslate") return vp->GetGizmoOperation() == ImGuizmo::TRANSLATE;
        if (actionId == "Viewport.GizmoRotate") return vp->GetGizmoOperation() == ImGuizmo::ROTATE;
        if (actionId == "Viewport.GizmoScale") return vp->GetGizmoOperation() == ImGuizmo::SCALE;
        if (actionId == "Viewport.GizmoSelect") return vp->GetGizmoOperation() == static_cast<ImGuizmo::OPERATION>(0);
        if (actionId == "Viewport.ToggleSnap") return vp->GetGizmoUseSnap();
        if (actionId == "Viewport.ToggleVertexSnap") return vp->IsVertexSnapEnabled();
        if (actionId == "Viewport.ToggleSurfaceSnap") return vp->IsSurfaceSnapEnabled();
        if (actionId == "Viewport.ToggleGrid") return vp->IsGridVisible();
        if (actionId == "Viewport.ToggleCameraPiP") return vp->IsCameraPiPEnabled();
        if (actionId == "Viewport.ToggleRealtime") return vp->IsRealtime();
        return false;
    }
}

const std::vector<RingMenuBuiltInCommandInfo>& RingMenuOverlay::GetBuiltInCommands()
{
    static const std::vector<RingMenuBuiltInCommandInfo> kBuiltIns = {
        { "RingCmd.Viewport.VisLit",       "Viewport.VisLit",       "Shortcuts.CategoryViewport", ICON_FA_SUN },
        { "RingCmd.Viewport.VisUnlit",     "Viewport.VisUnlit",     "Shortcuts.CategoryViewport", ICON_FA_LIGHTBULB },
        { "RingCmd.Viewport.VisWireframe", "Viewport.VisWireframe", "Shortcuts.CategoryViewport", ICON_FA_BORDER_ALL },
        { "RingCmd.Viewport.VisNormal",    "Viewport.VisNormal",    "Shortcuts.CategoryViewport", ICON_FA_GLOBE },
        { "RingCmd.Viewport.VisAlbedo",    "Viewport.VisAlbedo",    "Shortcuts.CategoryViewport", ICON_FA_PALETTE },
    };
    return kBuiltIns;
}

std::string RingMenuOverlay::ResolveRootRingId(const IImGui* hoveredPanel)
{
    if (!hoveredPanel)
        return {};

    const EShortcutContext ctx = hoveredPanel->GetShortcutContext();
    switch (ctx)
    {
    case EShortcutContext::Viewport:
        // GameViewportPanel은 제외하고 실제 SceneViewportPanel 위에서만 허용한다.
        return (dynamic_cast<const SceneViewportPanel*>(hoveredPanel) != nullptr) ? "Viewport.Root" : "";
    case EShortcutContext::Hierarchy:
        return "Hierarchy.Root";
    case EShortcutContext::NodeGraph:
    case EShortcutContext::GraphEditor:
    case EShortcutContext::MaterialEditor:
    case EShortcutContext::AnimatorGraph:
    case EShortcutContext::AIGraphEditor:
        return "NodeGraph.Root";
    case EShortcutContext::AnimationTimeline:
        return "Timeline.Root";
    case EShortcutContext::ContentBrowser:
        return "ContentBrowser.Root";
    default:
        return {};
    }
}

bool RingMenuOverlay::SupportsPanel(const IImGui* hoveredPanel)
{
    return !ResolveRootRingId(hoveredPanel).empty();
}

void RingMenuOverlay::Open(IImGui* hoveredPanel)
{
    const std::string rootRingId = ResolveRootRingId(hoveredPanel);
    if (rootRingId.empty())
        return;

    m_TargetSceneViewport = dynamic_cast<SceneViewportPanel*>(hoveredPanel);
    if (m_TargetSceneViewport)
        GizmoHelper::SetActiveHost(m_TargetSceneViewport);

    m_RingStack.clear();
    m_RingStack.push_back(rootRingId);
    RebuildCurrentSlots();
    if (m_Slots.empty())
        return;

    auto& input = Engine::InputManager::Get();
    m_CenterScreenPos = input.GetScreenMousePosition();
    m_OpenedTimeSec = ImGui::GetTime();
    m_Latched = false;
    m_MovedOutOfDeadzone = false;
    m_HoveredIndex = -1;

    m_TriggerKey = Engine::EKeyCode::Tab;
    if (ShortcutManager::IsCreated())
    {
        const auto chord = ShortcutManager::Get().GetActiveChord("Editor.RingMenu");
        if (chord.IsValid())
            m_TriggerKey = chord.Key;
    }

    if (!input.IsKeyButtonPressed(m_TriggerKey))
        m_Latched = true;

    m_OpenRequested = true;
}

void RingMenuOverlay::Close()
{
    m_OpenRequested = false;
    m_IsOpen = false;
    m_Latched = false;
    m_MovedOutOfDeadzone = false;
    m_HoveredIndex = -1;
    m_TargetSceneViewport = nullptr;
    m_RingStack.clear();
    m_Slots.clear();
}

RingMenuItem RingMenuOverlay::ResolveSlotItem(const std::string& commandId) const
{
    RingMenuItem item;
    item.CommandId = commandId;

    if (commandId.empty())
    {
        item.LabelKey = "RingMenu.EmptySlot";
        item.Icon = ICON_FA_MINUS;
        item.Enabled = false;
        return item;
    }

    // 1. 서브링 진입 슬롯 ("SubRing:<RingId>")
    if (RingMenuConfig::IsSubRingCommand(commandId))
    {
        const std::string subRingId = RingMenuConfig::ExtractSubRingId(commandId);
        const auto* def = m_Config.FindDefinition(subRingId);
        const bool alreadyInStack = std::find(m_RingStack.begin(), m_RingStack.end(), subRingId) != m_RingStack.end();
        item.SubRingId = subRingId;
        item.LabelKey = def ? def->TitleKey : subRingId;
        item.Icon = RingMenuIconForSubRing(subRingId);
        item.Enabled = (def != nullptr) && !alreadyInStack;
        return item;
    }

    // 2. 내장 뷰포트 시각화 모드 전환 명령 ("RingCmd.Viewport.Vis*")
    if (const auto visMode = RingMenuParseVisMode(commandId))
    {
        SceneViewportPanel* vp = m_TargetSceneViewport ? m_TargetSceneViewport : SceneViewportPanel::GetActiveSceneViewport();
        for (const auto& info : GetBuiltInCommands())
        {
            if (commandId == info.Id)
            {
                item.LabelKey = info.LabelKey;
                item.Icon = info.Icon;
                break;
            }
        }
        item.Enabled = (vp != nullptr);
        item.Active = (vp != nullptr && vp->GetVisualizationMode() == *visMode);
        const EViewportVisualizationMode mode = *visMode;
        item.CustomExecute = [vp, mode]()
        {
            SceneViewportPanel* target = vp ? vp : SceneViewportPanel::GetActiveSceneViewport();
            if (target)
                target->SetVisualizationMode(mode);
        };
        return item;
    }

    // 3. ShortcutManager 정식 액션
    SceneViewportPanel* vp = m_TargetSceneViewport ? m_TargetSceneViewport : SceneViewportPanel::GetActiveSceneViewport();
    item.Icon = RingMenuIconForAction(commandId, vp);
    if (commandId == "Viewport.ToggleCoord" && vp)
        item.LabelKey = (vp->GetGizmoMode() == ImGuizmo::LOCAL) ? "Viewport.Local" : "Viewport.World";
    else if (commandId == "Viewport.TogglePivot" && vp)
        item.LabelKey = (vp->GetGizmoPivotMode() == GizmoPivotMode::Pivot) ? "Viewport.Pivot" : "Viewport.Center";

    item.Enabled = ShortcutManager::IsCreated() && ShortcutManager::Get().CanExecuteAction(commandId);
    item.Active = RingMenuIsActionActive(commandId, vp);
    return item;
}

void RingMenuOverlay::RebuildCurrentSlots()
{
    m_Slots.clear();
    if (m_RingStack.empty())
        return;

    const std::string& currentRingId = m_RingStack.back();
    if (const auto* def = m_Config.FindDefinition(currentRingId))
        m_CurrentTitleKey = def->TitleKey;
    else
        m_CurrentTitleKey = "Viewport.Scene";

    const auto& slotCommands = m_Config.GetSlots(currentRingId);
    m_Slots.reserve(slotCommands.size());
    for (const auto& cmdId : slotCommands)
        m_Slots.push_back(ResolveSlotItem(cmdId));
}

void RingMenuOverlay::DismissAndSuppressShortcuts()
{
    Close();
    ImGui::CloseCurrentPopup();
    if (ShortcutManager::IsCreated())
        ShortcutManager::Get().SuppressNextProcess();
}

bool RingMenuOverlay::ActivateSlot(const RingMenuItem& item)
{
    if (!item.Enabled)
        return false;

    if (item.IsSubRing())
    {
        if (std::find(m_RingStack.begin(), m_RingStack.end(), item.SubRingId) != m_RingStack.end())
            return false;

        m_RingStack.push_back(item.SubRingId);
        m_Latched = true; // 서브링 진입 후 바로 마우스를 움직여 클릭 확정할 수 있도록 유지
        m_HoveredIndex = -1;
        RebuildCurrentSlots();
        return false; // 팝업 유지
    }

    m_PendingExecution = PendingExecution{ item.CommandId, item.CustomExecute };
    DismissAndSuppressShortcuts();
    return true; // 팝업 닫힘
}

bool RingMenuOverlay::NavigateBack()
{
    if (m_RingStack.size() <= 1)
        return false;

    m_RingStack.pop_back();
    m_Latched = true;
    m_HoveredIndex = -1;
    RebuildCurrentSlots();
    return true;
}

void RingMenuOverlay::ProcessPendingExecution()
{
    if (m_IsOpen || !m_PendingExecution.has_value())
        return;

    const PendingExecution pending = std::move(*m_PendingExecution);
    m_PendingExecution.reset();

    if (pending.CustomExecute)
    {
        pending.CustomExecute();
        return;
    }

    if (!pending.ActionId.empty() && ShortcutManager::IsCreated())
        ShortcutManager::Get().ExecuteAction(pending.ActionId);
}

void RingMenuOverlay::Draw()
{
    if (m_OpenRequested)
    {
        ImGui::OpenPopup(kRingMenuPopupId);
        m_OpenRequested = false;
        m_IsOpen = true;
    }

    if (!m_IsOpen && !ImGui::IsPopupOpen(kRingMenuPopupId))
        return;

    const float fontSize = ImGui::GetFontSize();
    const float innerRadius = fontSize * 2.8f;
    const float outerRadius = fontSize * 7.8f;
    const float midRadius = (innerRadius + outerRadius) * 0.5f;
    const float popupPad = fontSize * 1.2f;
    const float halfExtent = outerRadius + popupPad;

    ImVec2 clampedCenter(m_CenterScreenPos.x, m_CenterScreenPos.y);
    if (const ImGuiViewport* vp = RingMenuFindViewportContainingPoint(m_CenterScreenPos))
    {
        const float minX = vp->WorkPos.x + halfExtent;
        const float maxX = vp->WorkPos.x + std::max(halfExtent, vp->WorkSize.x - halfExtent);
        const float minY = vp->WorkPos.y + halfExtent;
        const float maxY = vp->WorkPos.y + std::max(halfExtent, vp->WorkSize.y - halfExtent);
        if (minX <= maxX) clampedCenter.x = std::clamp(clampedCenter.x, minX, maxX);
        if (minY <= maxY) clampedCenter.y = std::clamp(clampedCenter.y, minY, maxY);
    }

    ImGui::SetNextWindowPos(ImVec2(clampedCenter.x - halfExtent, clampedCenter.y - halfExtent), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(halfExtent * 2.0f, halfExtent * 2.0f), ImGuiCond_Always);

    // 투명 팝업 스타일을 덮어쓰기 전에 현재 테마의 원래 배경·테두리 색상을 보존한다.
    const ImVec4 bgBase = ImGui::GetStyleColorVec4(ImGuiCol_PopupBg);
    const ImVec4 borderBase = ImGui::GetStyleColorVec4(ImGuiCol_Border);

    ImGui::PushStyleColor(ImGuiCol_PopupBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);

    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoDecoration |
        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings;

    if (!ImGui::BeginPopup(kRingMenuPopupId, flags))
    {
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(2);
        Close();
        return;
    }

    m_IsOpen = true;
    auto& input = Engine::InputManager::Get();
    const Engine::vec2 mousePos = input.GetScreenMousePosition();
    const Engine::vec2 centerVec(clampedCenter.x, clampedCenter.y);
    int slotCount = static_cast<int>(m_Slots.size());

    m_HoveredIndex = HitTestRingMenuSector(centerVec, mousePos, slotCount, innerRadius);
    if (m_HoveredIndex >= 0)
        m_MovedOutOfDeadzone = true;

    auto finishPopup = []()
    {
        ImGui::EndPopup();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(2);
    };

    // 1. 공통 취소(Esc / 우클릭) 및 서브링 뒤로가기(Backspace)
    if (input.IsKeyButtonDown(Engine::EKeyCode::Escape) || input.IsMouseButtonDown(Engine::EMouseButton::Right))
    {
        DismissAndSuppressShortcuts();
        finishPopup();
        return;
    }
    if (m_RingStack.size() > 1 && input.IsKeyButtonDown(Engine::EKeyCode::Backspace))
    {
        NavigateBack();
        slotCount = static_cast<int>(m_Slots.size());
        m_HoveredIndex = HitTestRingMenuSector(centerVec, mousePos, slotCount, innerRadius);
    }

    // 2. 하이브리드(홀드-릴리스 + 탭-토글 + 서브링 전환) 상태 전이
    if (!m_Latched)
    {
        if (!input.IsKeyButtonPressed(m_TriggerKey))
        {
            const double heldSec = ImGui::GetTime() - m_OpenedTimeSec;
            if (m_HoveredIndex >= 0 && m_HoveredIndex < slotCount && m_Slots[m_HoveredIndex].Enabled)
            {
                if (ActivateSlot(m_Slots[m_HoveredIndex]))
                {
                    finishPopup();
                    return;
                }
                slotCount = static_cast<int>(m_Slots.size());
                m_HoveredIndex = HitTestRingMenuSector(centerVec, mousePos, slotCount, innerRadius);
            }
            else if (!m_MovedOutOfDeadzone && heldSec <= kTapThresholdSec)
            {
                m_Latched = true;
            }
            else
            {
                DismissAndSuppressShortcuts();
                finishPopup();
                return;
            }
        }
        else if (input.IsMouseButtonDown(Engine::EMouseButton::Left))
        {
            if (m_HoveredIndex >= 0 && m_HoveredIndex < slotCount && m_Slots[m_HoveredIndex].Enabled)
            {
                if (ActivateSlot(m_Slots[m_HoveredIndex]))
                {
                    finishPopup();
                    return;
                }
                slotCount = static_cast<int>(m_Slots.size());
                m_HoveredIndex = HitTestRingMenuSector(centerVec, mousePos, slotCount, innerRadius);
            }
            else if (!NavigateBack())
            {
                DismissAndSuppressShortcuts();
                finishPopup();
                return;
            }
        }
    }
    else
    {
        if (input.IsKeyButtonDown(m_TriggerKey))
        {
            DismissAndSuppressShortcuts();
            finishPopup();
            return;
        }
        if (input.IsMouseButtonDown(Engine::EMouseButton::Left))
        {
            if (m_HoveredIndex >= 0 && m_HoveredIndex < slotCount && m_Slots[m_HoveredIndex].Enabled)
            {
                if (ActivateSlot(m_Slots[m_HoveredIndex]))
                {
                    finishPopup();
                    return;
                }
                slotCount = static_cast<int>(m_Slots.size());
                m_HoveredIndex = HitTestRingMenuSector(centerVec, mousePos, slotCount, innerRadius);
            }
            else if (NavigateBack())
            {
                slotCount = static_cast<int>(m_Slots.size());
                m_HoveredIndex = HitTestRingMenuSector(centerVec, mousePos, slotCount, innerRadius);
            }
            else
            {
                DismissAndSuppressShortcuts();
                finishPopup();
                return;
            }
        }
    }

    if (slotCount <= 0)
    {
        DismissAndSuppressShortcuts();
        finishPopup();
        return;
    }

    // 3. 도넛 섹터 채우기 (360도 빈틈없이 채움)
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    const ImVec4 hoverBase = ImGui::GetStyleColorVec4(ImGuiCol_HeaderHovered);
    const ImVec4 activeBase = ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive);
    const ImVec4 textBase = ImGui::GetStyleColorVec4(ImGuiCol_Text);
    const ImVec4 disabledBase = ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
    const ImU32 checkMarkCol = ImGui::GetColorU32(ImGuiCol_CheckMark);

    constexpr float kTwoPi = 2.0f * std::numbers::pi_v<float>;
    constexpr float kHalfPi = 0.5f * std::numbers::pi_v<float>;
    const float sectorAngle = kTwoPi / static_cast<float>(slotCount);
    constexpr int kArcSegments = 24;

    for (int i = 0; i < slotCount; ++i)
    {
        const RingMenuItem& item = m_Slots[i];
        const bool isHovered = (i == m_HoveredIndex);
        const float centerAngle = -kHalfPi + sectorAngle * static_cast<float>(i);
        const float a0 = centerAngle - sectorAngle * 0.5f;
        const float a1 = centerAngle + sectorAngle * 0.5f;

        ImU32 fillCol = RingMenuScaleAlpha(bgBase, 0.92f);
        if (!item.Enabled)
            fillCol = RingMenuScaleAlpha(bgBase, 0.62f);
        else if (isHovered)
            fillCol = RingMenuScaleAlpha(hoverBase, 0.96f);
        else if (item.Active)
            fillCol = RingMenuScaleAlpha(activeBase, 0.90f);

        RingMenuDrawAnnularSectorFilled(drawList, clampedCenter, innerRadius, outerRadius, a0, a1, kArcSegments, fillCol);
    }

    // 3-1. 섹터 경계 방사형 구분선(균일 두께) 및 전체 외곽 원 테두리
    const ImU32 separatorCol = RingMenuScaleAlpha(borderBase, 0.85f);
    for (int i = 0; i < slotCount; ++i)
    {
        const float boundaryAngle = -kHalfPi + sectorAngle * (static_cast<float>(i) - 0.5f);
        const float c = std::cos(boundaryAngle);
        const float sn = std::sin(boundaryAngle);
        drawList->AddLine(
            ImVec2(clampedCenter.x + c * innerRadius, clampedCenter.y + sn * innerRadius),
            ImVec2(clampedCenter.x + c * outerRadius, clampedCenter.y + sn * outerRadius),
            separatorCol, 1.5f);
    }
    drawList->AddCircle(clampedCenter, outerRadius, RingMenuScaleAlpha(borderBase, 0.92f), 64, 1.5f);

    // 3-2. 호버/활성 강조 아크, 아이콘 및 서브링 화살표 배지
    for (int i = 0; i < slotCount; ++i)
    {
        const RingMenuItem& item = m_Slots[i];
        const bool isHovered = (i == m_HoveredIndex);
        const float centerAngle = -kHalfPi + sectorAngle * static_cast<float>(i);
        const float a0 = centerAngle - sectorAngle * 0.5f;
        const float a1 = centerAngle + sectorAngle * 0.5f;

        if (item.Enabled && (isHovered || item.Active))
        {
            const ImU32 accentCol = isHovered ? checkMarkCol : RingMenuScaleAlpha(borderBase, 0.95f);
            drawList->PathClear();
            drawList->PathArcTo(clampedCenter, outerRadius, a0, a1, kArcSegments);
            drawList->PathStroke(accentCol, ImDrawFlags_None, isHovered ? 2.5f : 1.5f);
        }

        const ImVec2 itemCenter(
            clampedCenter.x + std::cos(centerAngle) * midRadius,
            clampedCenter.y + std::sin(centerAngle) * midRadius);
        const float iconBoxHalf = fontSize * 0.85f;
        const ImU32 iconCol = ImGui::ColorConvertFloat4ToU32(item.Enabled ? textBase : disabledBase);
        EditorUI::DrawCenteredGlyph(drawList,
            ImVec2(itemCenter.x - iconBoxHalf, itemCenter.y - iconBoxHalf),
            ImVec2(itemCenter.x + iconBoxHalf, itemCenter.y + iconBoxHalf),
            item.Icon, iconCol, fontSize * 1.15f);

        if (item.IsSubRing())
        {
            const ImU32 badgeCol = item.Enabled ? (isHovered ? checkMarkCol : RingMenuScaleAlpha(textBase, 0.80f)) : iconCol;
            RingMenuDrawSubRingArrow(drawList, clampedCenter, outerRadius - fontSize * 0.65f, centerAngle, fontSize * 0.42f, badgeCol);
        }
    }

    // 4. 중앙 데드존 허브 (innerRadius에 밀착)
    const bool inSubRing = (m_RingStack.size() > 1);
    drawList->AddCircleFilled(clampedCenter, innerRadius, RingMenuScaleAlpha(bgBase, 0.96f), 48);
    drawList->AddCircle(clampedCenter, innerRadius, RingMenuScaleAlpha(borderBase, 0.92f), 48, 1.5f);

    std::string hubTitle;
    std::string hubSub;
    if (m_HoveredIndex >= 0 && m_HoveredIndex < slotCount)
    {
        const RingMenuItem& hovered = m_Slots[m_HoveredIndex];
        hubTitle = RingMenuResolveItemLabel(hovered);
        if (hovered.IsSubRing())
        {
            hubSub = LOCAL("RingMenu.OpenSubRingHint");
        }
        else if (ShortcutManager::IsCreated() && !hovered.CommandId.empty())
        {
            if (const char* hint = ShortcutManager::Get().GetShortcutHint(hovered.CommandId))
                hubSub = hint;
        }
    }
    else
    {
        hubTitle = LOCAL(m_CurrentTitleKey);
        if (inSubRing)
            hubSub = LOCAL("RingMenu.BackHint");
        else
            hubSub = LOCAL(m_Latched ? "RingMenu.ClickToSelect" : "RingMenu.CancelHint");
    }

    const float hubMaxWidth = (innerRadius - 6.0f) * 1.85f;
    const std::string clippedTitle = EditorUI::EllipsizeText(hubTitle.c_str(), hubMaxWidth);
    const std::string clippedSub = EditorUI::EllipsizeText(hubSub.c_str(), hubMaxWidth);
    const ImVec2 titleSize = ImGui::CalcTextSize(clippedTitle.c_str());
    const ImVec2 subSize = clippedSub.empty() ? ImVec2(0.0f, 0.0f) : ImGui::CalcTextSize(clippedSub.c_str());
    const float totalTextH = titleSize.y + (clippedSub.empty() ? 0.0f : (subSize.y + 2.0f));
    const float startY = clampedCenter.y - totalTextH * 0.5f;

    drawList->AddText(ImVec2(clampedCenter.x - titleSize.x * 0.5f, startY),
        ImGui::ColorConvertFloat4ToU32(textBase), clippedTitle.c_str());
    if (!clippedSub.empty())
    {
        drawList->AddText(ImVec2(clampedCenter.x - subSize.x * 0.5f, startY + titleSize.y + 2.0f),
            ImGui::ColorConvertFloat4ToU32(disabledBase), clippedSub.c_str());
    }

    finishPopup();
}

END
