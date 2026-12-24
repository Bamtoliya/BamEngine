#pragma once

#include "Editor_Includes.h"
#include "RingMenuTypes.h"
#include "ShortcutTypes.h"
#include <optional>
#include <string>
#include <vector>

BEGIN(Editor)

class IImGui;

class RingMenuOverlay
{
public:
    RingMenuOverlay() = default;
    ~RingMenuOverlay() = default;

    // 현재 마우스 커서 아래 패널에 지원하는 링메뉴가 있는지 확인한다(ShortcutManager::CanExecute 연동용).
    [[nodiscard]] static bool SupportsPanel(const IImGui* hoveredPanel);

    void Open(IImGui* hoveredPanel);
    void Close();
    [[nodiscard]] bool IsOpen() const { return m_IsOpen || m_OpenRequested; }

    void Draw();
    // 팝업이 완전히 닫힌 다음 프레임에서 예약된 액션을 실행한다(포커스·모달 충돌 방지).
    void ProcessPendingExecution();

private:
    struct PendingExecution
    {
        std::string ActionId;
        std::function<void()> CustomExecute;
    };

    void BuildSlotsForPanel(IImGui* hoveredPanel);
    void QueueSlotExecution(const RingMenuItem& item);
    void DismissAndSuppressShortcuts();

private:
    bool m_OpenRequested = false;
    bool m_IsOpen = false;
    bool m_Latched = false;            // 짧은 탭으로 열림 유지(토글) 모드 전환 여부
    bool m_MovedOutOfDeadzone = false; // 홀드 중 데드존을 벗어난 이력
    double m_OpenedTimeSec = 0.0;

    Engine::EKeyCode m_TriggerKey = Engine::EKeyCode::Tab;
    Engine::vec2 m_CenterScreenPos{ 0.0f, 0.0f };

    std::vector<RingMenuItem> m_Slots;
    std::string m_ContextTitleKey = "Viewport.Scene";
    int m_HoveredIndex = -1;
    std::optional<PendingExecution> m_PendingExecution;
};

END
