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

        if (ShortcutManager::IsCreated())
        {
            if (const auto* action = ShortcutManager::Get().FindAction(item.ActionId))
                return LOCAL(action->DisplayNameKey);
        }
        return item.ActionId;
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
}

bool RingMenuOverlay::SupportsPanel(const IImGui* hoveredPanel)
{
    if (!hoveredPanel)
        return false;

    // 1차 도입: 마우스 커서가 실제로 SceneViewportPanel 위에 있을 때만 허용한다.
    // (GameViewportPanel이나 다른 에디터 패널 위에서는 열리지 않는다.)
    return dynamic_cast<const SceneViewportPanel*>(hoveredPanel) != nullptr;
}

void RingMenuOverlay::Open(IImGui* hoveredPanel)
{
    if (!SupportsPanel(hoveredPanel))
        return;

    BuildSlotsForPanel(hoveredPanel);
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

    // 트리거 키가 이미 눌려 있지 않다면(예: 메뉴 클릭·명령 팔레트로 호출) 토글 모드로 바로 연다.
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
    m_Slots.clear();
}

void RingMenuOverlay::BuildSlotsForPanel(IImGui* hoveredPanel)
{
    m_Slots.clear();

    // 향후 Hierarchy, NodeGraph, AnimationTimeline 등 다른 패널 문맥 추가 시 여기에 분기를 추가한다.
    if (auto* vp = dynamic_cast<SceneViewportPanel*>(hoveredPanel))
    {
        m_ContextTitleKey = "Viewport.Scene";
        GizmoHelper::SetActiveHost(vp);

        auto& sm = ShortcutManager::Get();
        const auto curOp = vp->GetGizmoOperation();
        const bool isLocal = (vp->GetGizmoMode() == ImGuizmo::LOCAL);
        const bool useSnap = vp->GetGizmoUseSnap();
        const bool gridVisible = vp->IsGridVisible();

        auto makeActionSlot = [&](const char* actionId, const char* icon, const char* labelKeyOverride, bool active)
        {
            RingMenuItem item;
            item.ActionId = actionId;
            item.Icon = icon;
            item.LabelKey = labelKeyOverride ? labelKeyOverride : "";
            item.Enabled = sm.CanExecuteAction(actionId);
            item.Active = active;
            m_Slots.push_back(std::move(item));
        };

        // 12시(0번)부터 시계 방향 8슬롯
        makeActionSlot("Viewport.GizmoTranslate", ICON_FA_ARROWS_UP_DOWN_LEFT_RIGHT, nullptr, curOp == ImGuizmo::TRANSLATE);
        makeActionSlot("Viewport.GizmoRotate", ICON_FA_ARROWS_ROTATE, nullptr, curOp == ImGuizmo::ROTATE);
        makeActionSlot("Viewport.GizmoScale", ICON_FA_UP_RIGHT_AND_DOWN_LEFT_FROM_CENTER, nullptr, curOp == ImGuizmo::SCALE);
        makeActionSlot("Viewport.GizmoSelect", ICON_FA_ARROW_POINTER, nullptr, curOp == static_cast<ImGuizmo::OPERATION>(0));
        makeActionSlot("Viewport.ToggleCoord", isLocal ? ICON_FA_CUBE : ICON_FA_GLOBE, isLocal ? "Viewport.Local" : "Viewport.World", false);
        makeActionSlot("Viewport.ToggleSnap", ICON_FA_MAGNET, nullptr, useSnap);
        makeActionSlot("Viewport.Focus", ICON_FA_CROSSHAIRS, nullptr, false);
        makeActionSlot("Viewport.ToggleGrid", ICON_FA_BORDER_ALL, nullptr, gridVisible);
    }
}

void RingMenuOverlay::DismissAndSuppressShortcuts()
{
    Close();
    ImGui::CloseCurrentPopup();
    // 같은 프레임의 후속 ShortcutManager::ProcessShortcuts가 닫기 키를 재오픈으로 오인하지 않게 1회 억제한다.
    if (ShortcutManager::IsCreated())
        ShortcutManager::Get().SuppressNextProcess();
}

void RingMenuOverlay::QueueSlotExecution(const RingMenuItem& item)
{
    if (!item.Enabled)
        return;

    m_PendingExecution = PendingExecution{ item.ActionId, item.CustomExecute };
    DismissAndSuppressShortcuts();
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

    // 분리 창(Multi-Viewport)을 포함해 마우스가 속한 뷰포트 작업 영역 안으로 중심 좌표를 클램핑한다.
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
    const int slotCount = static_cast<int>(m_Slots.size());

    m_HoveredIndex = HitTestRingMenuSector(centerVec, mousePos, slotCount, innerRadius);
    if (m_HoveredIndex >= 0)
        m_MovedOutOfDeadzone = true;

    auto finishPopup = []()
    {
        ImGui::EndPopup();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(2);
    };

    // 1. 공통 취소 입력(Esc / 우클릭)
    if (input.IsKeyButtonDown(Engine::EKeyCode::Escape) || input.IsMouseButtonDown(Engine::EMouseButton::Right))
    {
        DismissAndSuppressShortcuts();
        finishPopup();
        return;
    }

    // 2. 하이브리드(홀드-릴리스 + 탭-토글) 상태 전이
    if (!m_Latched)
    {
        if (!input.IsKeyButtonPressed(m_TriggerKey))
        {
            const double heldSec = ImGui::GetTime() - m_OpenedTimeSec;
            if (m_HoveredIndex >= 0 && m_HoveredIndex < slotCount && m_Slots[m_HoveredIndex].Enabled)
            {
                QueueSlotExecution(m_Slots[m_HoveredIndex]);
                finishPopup();
                return;
            }
            if (!m_MovedOutOfDeadzone && heldSec <= kTapThresholdSec)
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
                QueueSlotExecution(m_Slots[m_HoveredIndex]);
            else
                DismissAndSuppressShortcuts();
            finishPopup();
            return;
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
                QueueSlotExecution(m_Slots[m_HoveredIndex]);
            else
                DismissAndSuppressShortcuts();
            finishPopup();
            return;
        }
    }

    // 3. 도넛 섹터 채우기 (360도 빈틈없이 채움)
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    const ImVec4 hoverBase = ImGui::GetStyleColorVec4(ImGuiCol_HeaderHovered);
    const ImVec4 activeBase = ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive);
    const ImVec4 textBase = ImGui::GetStyleColorVec4(ImGuiCol_Text);
    const ImVec4 disabledBase = ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);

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

    // 3-2. 호버/활성 섹터 외곽 강조 아크 및 아이콘 배치
    for (int i = 0; i < slotCount; ++i)
    {
        const RingMenuItem& item = m_Slots[i];
        const bool isHovered = (i == m_HoveredIndex);
        const float centerAngle = -kHalfPi + sectorAngle * static_cast<float>(i);
        const float a0 = centerAngle - sectorAngle * 0.5f;
        const float a1 = centerAngle + sectorAngle * 0.5f;

        if (item.Enabled && (isHovered || item.Active))
        {
            const ImU32 accentCol = isHovered ? ImGui::GetColorU32(ImGuiCol_CheckMark) : RingMenuScaleAlpha(borderBase, 0.95f);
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
    }

    // 4. 중앙 데드존 허브 (innerRadius에 밀착시켜 틈 제거)
    drawList->AddCircleFilled(clampedCenter, innerRadius, RingMenuScaleAlpha(bgBase, 0.96f), 48);
    drawList->AddCircle(clampedCenter, innerRadius, RingMenuScaleAlpha(borderBase, 0.92f), 48, 1.5f);

    std::string hubTitle;
    std::string hubSub;
    if (m_HoveredIndex >= 0 && m_HoveredIndex < slotCount)
    {
        const RingMenuItem& hovered = m_Slots[m_HoveredIndex];
        hubTitle = RingMenuResolveItemLabel(hovered);
        if (ShortcutManager::IsCreated() && !hovered.ActionId.empty())
        {
            if (const char* hint = ShortcutManager::Get().GetShortcutHint(hovered.ActionId))
                hubSub = hint;
        }
    }
    else
    {
        hubTitle = LOCAL(m_ContextTitleKey);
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
