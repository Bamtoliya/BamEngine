#pragma once

#include "Engine_API.h"
#include <entt/entity/registry.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace Engine
{
    class ReflectionRegistry;

    using UIBindingValue = std::variant<std::monostate, bool, std::int64_t, double, std::string>;

    enum class EUIBindingTargetProperty : std::uint8_t
    {
        Text = 0,
        ProgressValue,
        SliderValue,
        ToggleChecked,
        Custom
    };

    struct UIBindingDescriptor
    {
        entt::entity sourceEntity = entt::null;
        // Reflection 경로(예: "NameComponent.Name" 또는 "Engine::UISliderComponent.value").
        // getter가 설정되어 있으면 getter를 우선 사용한다.
        std::string sourcePropertyPath;
        std::function<std::optional<UIBindingValue>(const entt::registry&, entt::entity)> getter;

        entt::entity targetEntity = entt::null;
        EUIBindingTargetProperty targetProperty = EUIBindingTargetProperty::Text;

        // Text 타깃에 사용할 선택적 포맷터. 비어 있으면 기본 문자열 변환을 사용한다.
        std::function<std::string(const UIBindingValue&)> formatter;
        // Custom 타깃에 사용할 선택적 세터.
        std::function<bool(entt::registry&, entt::entity, const UIBindingValue&)> customSetter;

        bool autoRemoveOnInvalid = true;
    };

    struct UIBindingEvaluateStats
    {
        std::size_t evaluatedCount = 0;
        std::size_t updatedCount = 0;
        std::size_t skippedUnchangedCount = 0;
        std::size_t prunedInvalidCount = 0;
    };

    ENGINE_API std::string FormatUIBindingValue(const UIBindingValue& value);
    ENGINE_API bool TryExtractUIBindingFloat(const UIBindingValue& value, float& outValue) noexcept;
    ENGINE_API bool TryExtractUIBindingBool(const UIBindingValue& value, bool& outValue) noexcept;

    class ENGINE_API UIDataBindingRegistry
    {
    public:
        using BindingId = std::uint32_t;
        static constexpr BindingId InvalidBindingId = 0;

        BindingId Bind(UIBindingDescriptor descriptor);
        bool Unbind(BindingId id);
        std::size_t UnbindEntity(entt::entity entity);
        void Clear() noexcept;

        void MarkDirty(BindingId id);
        void MarkAllDirty() noexcept;

        UIBindingEvaluateStats Evaluate(entt::registry& registry,
            const ReflectionRegistry* reflectionRegistry = nullptr);

        [[nodiscard]] std::size_t GetBindingCount() const noexcept { return m_Entries.size(); }
        [[nodiscard]] bool HasBinding(BindingId id) const noexcept;
        [[nodiscard]] std::uint64_t GetWriteCount(BindingId id) const noexcept;

    private:
        struct Entry
        {
            BindingId id = InvalidBindingId;
            UIBindingDescriptor descriptor;
            UIBindingValue lastValue{};
            bool hasLastValue = false;
            bool dirty = true;
            std::uint64_t writeCount = 0;
        };

        std::vector<Entry> m_Entries;
        BindingId m_NextId = 1;
    };
}
