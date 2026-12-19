#pragma once

#include "Engine_API.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace Engine
{
    struct UIVirtualizedRange
    {
        std::size_t firstVisible = 0;
        std::size_t lastVisible = 0; // exclusive [firstVisible, lastVisible)
        std::size_t firstRender = 0;
        std::size_t lastRender = 0;  // exclusive [firstRender, lastRender)

        [[nodiscard]] std::size_t VisibleCount() const noexcept
        {
            return lastVisible > firstVisible ? (lastVisible - firstVisible) : 0;
        }

        [[nodiscard]] std::size_t RenderCount() const noexcept
        {
            return lastRender > firstRender ? (lastRender - firstRender) : 0;
        }
    };

    struct UIVirtualizedSlot
    {
        static constexpr std::size_t InvalidIndex = static_cast<std::size_t>(-1);

        std::size_t slotId = 0;
        std::size_t dataIndex = InvalidIndex;
        float yPosition = 0.0f;
        bool active = false;
        bool selected = false;
        bool focused = false;
        std::uint64_t recycleCount = 0;
    };

    class ENGINE_API UIVirtualizedList
    {
    public:
        static constexpr std::size_t InvalidIndex = UIVirtualizedSlot::InvalidIndex;
        using BindSlotCallback = std::function<void(const UIVirtualizedSlot&)>;

        void SetItemCount(std::size_t count);
        void SetViewportHeight(float height);
        void SetItemHeight(float height);
        void SetOverscanCount(std::size_t overscan);
        void SetScrollOffset(float offset);
        void ScrollBy(float delta);
        void ScrollToIndex(std::size_t index);

        void SetSelectedIndex(std::size_t index);
        void SetFocusedIndex(std::size_t index);
        void ClearSelection() noexcept { m_SelectedIndex = InvalidIndex; }
        void ClearFocus() noexcept { m_FocusedIndex = InvalidIndex; }

        void NotifyItemsInserted(std::size_t insertIndex, std::size_t insertCount);
        void NotifyItemsRemoved(std::size_t removeIndex, std::size_t removeCount);

        [[nodiscard]] std::size_t GetItemCount() const noexcept { return m_ItemCount; }
        [[nodiscard]] float GetViewportHeight() const noexcept { return m_ViewportHeight; }
        [[nodiscard]] float GetItemHeight() const noexcept { return m_ItemHeight; }
        [[nodiscard]] std::size_t GetOverscanCount() const noexcept { return m_OverscanCount; }
        [[nodiscard]] float GetScrollOffset() const noexcept { return m_ScrollOffset; }
        [[nodiscard]] float GetTotalContentHeight() const noexcept;
        [[nodiscard]] float GetMaxScrollOffset() const noexcept;

        [[nodiscard]] std::size_t GetSelectedIndex() const noexcept { return m_SelectedIndex; }
        [[nodiscard]] std::size_t GetFocusedIndex() const noexcept { return m_FocusedIndex; }

        [[nodiscard]] UIVirtualizedRange ComputeVisibleRange() const noexcept;
        UIVirtualizedRange UpdateSlots(const BindSlotCallback& onBindSlot = nullptr);

        [[nodiscard]] const std::vector<UIVirtualizedSlot>& GetSlots() const noexcept { return m_Slots; }
        [[nodiscard]] const UIVirtualizedSlot* FindSlotForDataIndex(std::size_t dataIndex) const noexcept;
        [[nodiscard]] std::size_t GetActiveSlotCount() const noexcept;
        [[nodiscard]] std::size_t ComputeSlotPoolCapacity() const noexcept;

    private:
        void ClampScrollOffset() noexcept;
        void EnsureSlotPool();

        std::size_t m_ItemCount = 0;
        float m_ViewportHeight = 0.0f;
        float m_ItemHeight = 32.0f;
        std::size_t m_OverscanCount = 2;
        float m_ScrollOffset = 0.0f;

        std::size_t m_SelectedIndex = InvalidIndex;
        std::size_t m_FocusedIndex = InvalidIndex;

        std::vector<UIVirtualizedSlot> m_Slots;
    };
}
