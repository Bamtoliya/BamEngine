#include "Engine_Includes.h"
#include "UIVirtualizedList.h"

#include <algorithm>
#include <cmath>

namespace Engine
{
    void UIVirtualizedList::SetItemCount(std::size_t count)
    {
        m_ItemCount = count;
        if (m_SelectedIndex != InvalidIndex && m_SelectedIndex >= m_ItemCount)
            m_SelectedIndex = InvalidIndex;
        if (m_FocusedIndex != InvalidIndex && m_FocusedIndex >= m_ItemCount)
            m_FocusedIndex = InvalidIndex;
        ClampScrollOffset();
    }

    void UIVirtualizedList::SetViewportHeight(float height)
    {
        m_ViewportHeight = (std::isfinite(height) && height > 0.0f) ? height : 0.0f;
        ClampScrollOffset();
    }

    void UIVirtualizedList::SetItemHeight(float height)
    {
        m_ItemHeight = (std::isfinite(height) && height > 0.0f) ? height : 1.0f;
        ClampScrollOffset();
    }

    void UIVirtualizedList::SetOverscanCount(std::size_t overscan)
    {
        m_OverscanCount = overscan;
    }

    void UIVirtualizedList::SetScrollOffset(float offset)
    {
        m_ScrollOffset = std::isfinite(offset) ? offset : 0.0f;
        ClampScrollOffset();
    }

    void UIVirtualizedList::ScrollBy(float delta)
    {
        if (!std::isfinite(delta))
            return;
        SetScrollOffset(m_ScrollOffset + delta);
    }

    void UIVirtualizedList::ScrollToIndex(std::size_t index)
    {
        if (m_ItemCount == 0 || index >= m_ItemCount || m_ItemHeight <= 0.0f)
            return;

        const float itemTop = static_cast<float>(index) * m_ItemHeight;
        const float itemBottom = itemTop + m_ItemHeight;
        if (itemTop < m_ScrollOffset)
            SetScrollOffset(itemTop);
        else if (itemBottom > m_ScrollOffset + m_ViewportHeight)
            SetScrollOffset(itemBottom - m_ViewportHeight);
    }

    void UIVirtualizedList::SetSelectedIndex(std::size_t index)
    {
        m_SelectedIndex = (index < m_ItemCount) ? index : InvalidIndex;
    }

    void UIVirtualizedList::SetFocusedIndex(std::size_t index)
    {
        m_FocusedIndex = (index < m_ItemCount) ? index : InvalidIndex;
    }

    void UIVirtualizedList::NotifyItemsInserted(std::size_t insertIndex, std::size_t insertCount)
    {
        if (insertCount == 0)
            return;

        const std::size_t clampedInsert = std::min(insertIndex, m_ItemCount);
        m_ItemCount += insertCount;

        if (m_SelectedIndex != InvalidIndex && m_SelectedIndex >= clampedInsert)
            m_SelectedIndex += insertCount;
        if (m_FocusedIndex != InvalidIndex && m_FocusedIndex >= clampedInsert)
            m_FocusedIndex += insertCount;

        for (auto& slot : m_Slots)
        {
            if (slot.active && slot.dataIndex >= clampedInsert)
            {
                slot.dataIndex += insertCount;
                slot.yPosition = static_cast<float>(slot.dataIndex) * m_ItemHeight;
            }
        }
        ClampScrollOffset();
    }

    void UIVirtualizedList::NotifyItemsRemoved(std::size_t removeIndex, std::size_t removeCount)
    {
        if (removeCount == 0 || removeIndex >= m_ItemCount)
            return;

        const std::size_t actualRemove = std::min(removeCount, m_ItemCount - removeIndex);
        const std::size_t removeEnd = removeIndex + actualRemove;
        m_ItemCount -= actualRemove;

        auto adjustIndex = [removeIndex, removeEnd, actualRemove](std::size_t& idx) {
            if (idx == InvalidIndex)
                return;
            if (idx >= removeIndex && idx < removeEnd)
                idx = InvalidIndex;
            else if (idx >= removeEnd)
                idx -= actualRemove;
        };

        adjustIndex(m_SelectedIndex);
        adjustIndex(m_FocusedIndex);

        for (auto& slot : m_Slots)
        {
            if (!slot.active)
                continue;
            if (slot.dataIndex >= removeIndex && slot.dataIndex < removeEnd)
            {
                slot.active = false;
                slot.dataIndex = InvalidIndex;
                slot.selected = false;
                slot.focused = false;
            }
            else if (slot.dataIndex >= removeEnd)
            {
                slot.dataIndex -= actualRemove;
                slot.yPosition = static_cast<float>(slot.dataIndex) * m_ItemHeight;
            }
        }
        ClampScrollOffset();
    }

    float UIVirtualizedList::GetTotalContentHeight() const noexcept
    {
        return static_cast<float>(m_ItemCount) * m_ItemHeight;
    }

    float UIVirtualizedList::GetMaxScrollOffset() const noexcept
    {
        return std::max(0.0f, GetTotalContentHeight() - m_ViewportHeight);
    }

    UIVirtualizedRange UIVirtualizedList::ComputeVisibleRange() const noexcept
    {
        UIVirtualizedRange range{};
        if (m_ItemCount == 0 || m_ViewportHeight <= 0.0f || m_ItemHeight <= 0.0f)
            return range;

        const double startD = std::floor(static_cast<double>(m_ScrollOffset) / static_cast<double>(m_ItemHeight));
        const double endD = std::ceil(
            static_cast<double>(m_ScrollOffset + m_ViewportHeight) / static_cast<double>(m_ItemHeight));

        const std::size_t firstVis = static_cast<std::size_t>(
            std::clamp(startD, 0.0, static_cast<double>(m_ItemCount)));
        const std::size_t lastVis = static_cast<std::size_t>(
            std::clamp(endD, static_cast<double>(firstVis), static_cast<double>(m_ItemCount)));

        range.firstVisible = firstVis;
        range.lastVisible = lastVis;
        range.firstRender = (firstVis > m_OverscanCount) ? (firstVis - m_OverscanCount) : 0;
        range.lastRender = std::min(m_ItemCount, lastVis + m_OverscanCount);
        return range;
    }

    std::size_t UIVirtualizedList::ComputeSlotPoolCapacity() const noexcept
    {
        if (m_ViewportHeight <= 0.0f || m_ItemHeight <= 0.0f)
            return 0;

        const std::size_t maxVisible = static_cast<std::size_t>(
            std::ceil(static_cast<double>(m_ViewportHeight) / static_cast<double>(m_ItemHeight))) + 1;
        return maxVisible + m_OverscanCount * 2;
    }

    UIVirtualizedRange UIVirtualizedList::UpdateSlots(const BindSlotCallback& onBindSlot)
    {
        ClampScrollOffset();
        EnsureSlotPool();

        const UIVirtualizedRange range = ComputeVisibleRange();
        const std::size_t renderCount = range.RenderCount();
        if (renderCount == 0 || m_Slots.empty())
        {
            for (auto& slot : m_Slots)
            {
                slot.active = false;
                slot.dataIndex = InvalidIndex;
                slot.selected = false;
                slot.focused = false;
            }
            return range;
        }

        std::vector<std::uint8_t> covered(renderCount, 0);
        std::vector<std::size_t> freeSlotIndices;
        freeSlotIndices.reserve(m_Slots.size());

        // 1단계: 여전히 렌더 범위 안에 있는 슬롯은 재활용 없이 유지한다.
        for (std::size_t i = 0; i < m_Slots.size(); ++i)
        {
            auto& slot = m_Slots[i];
            if (slot.active && slot.dataIndex >= range.firstRender && slot.dataIndex < range.lastRender)
            {
                const std::size_t localOffset = slot.dataIndex - range.firstRender;
                if (covered[localOffset] == 0)
                {
                    covered[localOffset] = 1;
                    slot.yPosition = static_cast<float>(slot.dataIndex) * m_ItemHeight;
                    slot.selected = (slot.dataIndex == m_SelectedIndex);
                    slot.focused = (slot.dataIndex == m_FocusedIndex);
                    continue;
                }
            }

            slot.active = false;
            slot.dataIndex = InvalidIndex;
            slot.selected = false;
            slot.focused = false;
            freeSlotIndices.push_back(i);
        }

        // 2단계: 새로 진입한 데이터 인덱스를 비어있는/범위 이탈 슬롯에 재활용 바인딩한다.
        std::size_t freeCursor = 0;
        for (std::size_t dataIndex = range.firstRender; dataIndex < range.lastRender; ++dataIndex)
        {
            if (covered[dataIndex - range.firstRender] != 0)
                continue;
            if (freeCursor >= freeSlotIndices.size())
                break;

            auto& slot = m_Slots[freeSlotIndices[freeCursor++]];
            slot.active = true;
            slot.dataIndex = dataIndex;
            slot.yPosition = static_cast<float>(dataIndex) * m_ItemHeight;
            slot.selected = (dataIndex == m_SelectedIndex);
            slot.focused = (dataIndex == m_FocusedIndex);
            ++slot.recycleCount;

            if (onBindSlot)
                onBindSlot(slot);
        }

        return range;
    }

    const UIVirtualizedSlot* UIVirtualizedList::FindSlotForDataIndex(std::size_t dataIndex) const noexcept
    {
        for (const auto& slot : m_Slots)
        {
            if (slot.active && slot.dataIndex == dataIndex)
                return &slot;
        }
        return nullptr;
    }

    std::size_t UIVirtualizedList::GetActiveSlotCount() const noexcept
    {
        std::size_t count = 0;
        for (const auto& slot : m_Slots)
        {
            if (slot.active)
                ++count;
        }
        return count;
    }

    void UIVirtualizedList::ClampScrollOffset() noexcept
    {
        m_ScrollOffset = std::clamp(m_ScrollOffset, 0.0f, GetMaxScrollOffset());
    }

    void UIVirtualizedList::EnsureSlotPool()
    {
        const std::size_t desiredCapacity = ComputeSlotPoolCapacity();
        if (m_Slots.size() == desiredCapacity)
            return;

        m_Slots.resize(desiredCapacity);
        for (std::size_t i = 0; i < m_Slots.size(); ++i)
        {
            m_Slots[i].slotId = i;
            if (m_Slots[i].dataIndex == InvalidIndex)
                m_Slots[i].active = false;
        }
    }
}
