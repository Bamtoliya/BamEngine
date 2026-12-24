#pragma once

#include "Editor_Includes.h"
#include <cmath>
#include <functional>
#include <numbers>
#include <string>

BEGIN(Editor)

struct RingMenuItem
{
    std::string CommandId;               // ShortcutManager 액션 ID, 내장 RingCmd.*, 또는 "SubRing:<RingId>"
    std::string SubRingId;               // 비어 있지 않으면 실행 대신 해당 서브링으로 진입
    std::string LabelKey;                // 로캘 키 (비어 있으면 CommandId 기반으로 해석)
    const char* Icon = "";               // FontAwesome 글리프 매크로
    bool Enabled = true;
    bool Active = false;                 // 현재 활성 토글/모드 강조 여부
    std::function<void()> CustomExecute; // 내장 시각화 전환 등 커스텀 실행 콜백

    [[nodiscard]] bool IsSubRing() const noexcept { return !SubRingId.empty(); }
};

// 중심(center)에서 마우스(mouse) 방향을 기준으로 선택된 슬롯 인덱스를 반환한다.
// - 0번 슬롯은 12시 방향(-PI/2)을 중앙으로 하며 시계 방향으로 증가한다.
// - 중심에서 deadzoneRadius 미만이면 -1(취소/뒤로가기 영역)을 반환한다.
// - 외경 밖으로 벗어나도 방향만 유지하면 선택되도록 무한 외경으로 판정한다(빠른 플릭 지원).
inline int HitTestRingMenuSector(const Engine::vec2& center, const Engine::vec2& mouse, int slotCount, float deadzoneRadius) noexcept
{
    if (slotCount <= 0)
        return -1;

    const float dx = mouse.x - center.x;
    const float dy = mouse.y - center.y;
    const float clampedDeadzone = (deadzoneRadius > 0.0f) ? deadzoneRadius : 0.0f;
    if (dx * dx + dy * dy < clampedDeadzone * clampedDeadzone)
        return -1;

    constexpr float kTwoPi = 2.0f * std::numbers::pi_v<float>;
    constexpr float kHalfPi = 0.5f * std::numbers::pi_v<float>;
    const float sectorAngle = kTwoPi / static_cast<float>(slotCount);

    // atan2는 3시(0 rad) 기준 시계 방향(+Y 아래)이므로 +PI/2로 12시를 0으로 맞춘다.
    // 각 슬롯 중앙이 sectorAngle * i가 되도록 halfSector만큼 오프셋을 더한다.
    float angle = std::atan2(dy, dx) + kHalfPi + (sectorAngle * 0.5f);
    angle = std::fmod(angle, kTwoPi);
    if (angle < 0.0f)
        angle += kTwoPi;

    const int index = static_cast<int>(angle / sectorAngle);
    return (index >= slotCount) ? (slotCount - 1) : index;
}

END
