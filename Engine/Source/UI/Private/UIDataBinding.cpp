#include "Engine_Includes.h"
#include "UIDataBinding.h"
#include "ReflectionRegistry.h"
#include "UITextComponent.h"
#include "UIWidgetComponents.h"

#include <algorithm>
#include <cmath>
#include <sstream>

namespace Engine
{
    namespace
    {
        bool ValuesEqual(const UIBindingValue& lhs, const UIBindingValue& rhs) noexcept
        {
            if (lhs.index() != rhs.index())
                return false;
            if (const auto* a = std::get_if<double>(&lhs))
            {
                const auto* b = std::get_if<double>(&rhs);
                if (std::isnan(*a) && std::isnan(*b))
                    return true;
                return *a == *b;
            }
            return lhs == rhs;
        }

        std::optional<UIBindingValue> ConvertReflectionValue(const reflection::ValueView& view)
        {
            if (!view.IsValid())
                return std::nullopt;
            if (const auto* v = view.Get<bool>())
                return UIBindingValue{ *v };
            if (const auto* v = view.Get<std::int8_t>())
                return UIBindingValue{ static_cast<std::int64_t>(*v) };
            if (const auto* v = view.Get<std::int16_t>())
                return UIBindingValue{ static_cast<std::int64_t>(*v) };
            if (const auto* v = view.Get<std::int32_t>())
                return UIBindingValue{ static_cast<std::int64_t>(*v) };
            if (const auto* v = view.Get<std::int64_t>())
                return UIBindingValue{ *v };
            if (const auto* v = view.Get<std::uint8_t>())
                return UIBindingValue{ static_cast<std::int64_t>(*v) };
            if (const auto* v = view.Get<std::uint16_t>())
                return UIBindingValue{ static_cast<std::int64_t>(*v) };
            if (const auto* v = view.Get<std::uint32_t>())
                return UIBindingValue{ static_cast<std::int64_t>(*v) };
            if (const auto* v = view.Get<std::uint64_t>())
                return UIBindingValue{ static_cast<std::int64_t>(*v) };
            if (const auto* v = view.Get<float>())
                return UIBindingValue{ static_cast<double>(*v) };
            if (const auto* v = view.Get<double>())
                return UIBindingValue{ *v };
            if (const auto* v = view.Get<std::string>())
                return UIBindingValue{ *v };
            return std::nullopt;
        }

        const ComponentReflectionEntry* FindComponentEntryByName(
            const ReflectionRegistry& reflectionRegistry, std::string_view name)
        {
            if (name.empty())
                return nullptr;

            if (const auto* exact = reflectionRegistry.FindComponent(name))
                return exact;

            const std::string suffix = "::" + std::string(name);
            for (const auto& entry : reflectionRegistry.GetComponentEntries())
            {
                if (entry.Name == name || entry.StorageTypeName == name || entry.StorageTypeName.ends_with(suffix))
                    return &entry;
                if (entry.ReflectionType &&
                    (entry.ReflectionType->QualifiedName == name ||
                        entry.ReflectionType->QualifiedName.ends_with(suffix)))
                    return &entry;
            }
            return nullptr;
        }

        std::optional<UIBindingValue> ReadReflectedPropertyPath(const entt::registry& registry, entt::entity entity,
            std::string_view path, const ReflectionRegistry* reflectionRegistry)
        {
            if (path.empty() || entity == entt::null || !registry.valid(entity))
                return std::nullopt;

            const ReflectionRegistry* activeReflection = reflectionRegistry;
            if (!activeReflection && ReflectionRegistry::IsCreated())
                activeReflection = &ReflectionRegistry::Get();
            if (!activeReflection)
                return std::nullopt;

            const std::size_t firstDot = path.find('.');
            if (firstDot == std::string_view::npos || firstDot == 0 || firstDot + 1 >= path.size())
                return std::nullopt;

            const std::string_view componentName = path.substr(0, firstDot);
            const auto* componentEntry = FindComponentEntryByName(*activeReflection, componentName);
            if (!componentEntry || !componentEntry->ReflectionType || !componentEntry->Has || !componentEntry->View)
                return std::nullopt;
            if (!componentEntry->Has(registry, entity))
                return std::nullopt;

            const reflection::TypeInfo* currentType = componentEntry->ReflectionType;
            reflection::ObjectView currentObject = componentEntry->View(registry, entity);
            if (!currentObject.IsValid())
                return std::nullopt;

            std::size_t segmentStart = firstDot + 1;
            while (segmentStart < path.size())
            {
                const std::size_t nextDot = path.find('.', segmentStart);
                const bool isLast = (nextDot == std::string_view::npos);
                const std::string_view segment = isLast
                    ? path.substr(segmentStart)
                    : path.substr(segmentStart, nextDot - segmentStart);
                if (segment.empty())
                    return std::nullopt;

                const reflection::PropertyInfo* property = currentType->FindProperty(segment);
                if (!property)
                    return std::nullopt;

                const reflection::PropertyReadResult readResult = property->TryReadValue(currentObject);
                if (!readResult.Succeeded())
                    return std::nullopt;

                if (isLast)
                    return ConvertReflectionValue(readResult.Value);

                const reflection::TypeInfo* nestedType = activeReflection->GetRegistry().FindType(readResult.Value);
                if (!nestedType)
                    return std::nullopt;

                currentObject = nestedType->AsObject(readResult.Value);
                if (!currentObject.IsValid())
                    return std::nullopt;
                currentType = nestedType;
                segmentStart = nextDot + 1;
            }
            return std::nullopt;
        }

        bool ApplyBindingToTarget(entt::registry& registry, const UIBindingDescriptor& desc, const UIBindingValue& value)
        {
            if (desc.targetEntity == entt::null || !registry.valid(desc.targetEntity))
                return false;

            switch (desc.targetProperty)
            {
            case EUIBindingTargetProperty::Text:
            {
                auto* textComp = registry.try_get<UITextComponent>(desc.targetEntity);
                if (!textComp)
                    return false;
                textComp->text = desc.formatter ? desc.formatter(value) : FormatUIBindingValue(value);
                return true;
            }
            case EUIBindingTargetProperty::ProgressValue:
            {
                auto* progress = registry.try_get<UIProgressBarComponent>(desc.targetEntity);
                float numeric = 0.0f;
                if (!progress || !TryExtractUIBindingFloat(value, numeric))
                    return false;
                if (UIWidgetRange::IsValid(progress->minimum, progress->maximum, numeric))
                    progress->value = std::clamp(numeric, progress->minimum, progress->maximum);
                else
                    progress->value = numeric;
                return true;
            }
            case EUIBindingTargetProperty::SliderValue:
            {
                auto* slider = registry.try_get<UISliderComponent>(desc.targetEntity);
                float numeric = 0.0f;
                if (!slider || !TryExtractUIBindingFloat(value, numeric))
                    return false;
                slider->value = UIWidgetRange::ClampSliderValue(*slider, numeric);
                return true;
            }
            case EUIBindingTargetProperty::ToggleChecked:
            {
                auto* toggle = registry.try_get<UIToggleComponent>(desc.targetEntity);
                bool checked = false;
                if (!toggle || !TryExtractUIBindingBool(value, checked))
                    return false;
                toggle->checked = checked;
                return true;
            }
            case EUIBindingTargetProperty::Custom:
                return desc.customSetter ? desc.customSetter(registry, desc.targetEntity, value) : false;
            default:
                return false;
            }
        }
    }

    std::string FormatUIBindingValue(const UIBindingValue& value)
    {
        if (const auto* b = std::get_if<bool>(&value))
            return *b ? "true" : "false";
        if (const auto* i = std::get_if<std::int64_t>(&value))
            return std::to_string(*i);
        if (const auto* d = std::get_if<double>(&value))
        {
            std::ostringstream oss;
            oss << *d;
            return oss.str();
        }
        if (const auto* s = std::get_if<std::string>(&value))
            return *s;
        return {};
    }

    bool TryExtractUIBindingFloat(const UIBindingValue& value, float& outValue) noexcept
    {
        if (const auto* d = std::get_if<double>(&value))
        {
            if (!std::isfinite(*d))
                return false;
            outValue = static_cast<float>(*d);
            return std::isfinite(outValue);
        }
        if (const auto* i = std::get_if<std::int64_t>(&value))
        {
            outValue = static_cast<float>(*i);
            return true;
        }
        if (const auto* b = std::get_if<bool>(&value))
        {
            outValue = *b ? 1.0f : 0.0f;
            return true;
        }
        return false;
    }

    bool TryExtractUIBindingBool(const UIBindingValue& value, bool& outValue) noexcept
    {
        if (const auto* b = std::get_if<bool>(&value))
        {
            outValue = *b;
            return true;
        }
        if (const auto* i = std::get_if<std::int64_t>(&value))
        {
            outValue = (*i != 0);
            return true;
        }
        if (const auto* d = std::get_if<double>(&value))
        {
            outValue = std::isfinite(*d) && (*d != 0.0);
            return true;
        }
        return false;
    }

    UIDataBindingRegistry::BindingId UIDataBindingRegistry::Bind(UIBindingDescriptor descriptor)
    {
        if (descriptor.targetEntity == entt::null)
            return InvalidBindingId;
        if (!descriptor.getter && (descriptor.sourceEntity == entt::null || descriptor.sourcePropertyPath.empty()))
            return InvalidBindingId;
        if (descriptor.targetProperty == EUIBindingTargetProperty::Custom && !descriptor.customSetter)
            return InvalidBindingId;

        Entry entry;
        entry.id = m_NextId++;
        entry.descriptor = std::move(descriptor);
        entry.dirty = true;
        m_Entries.push_back(std::move(entry));
        return m_Entries.back().id;
    }

    bool UIDataBindingRegistry::Unbind(BindingId id)
    {
        const auto erased = std::erase_if(m_Entries, [id](const Entry& entry) { return entry.id == id; });
        return erased > 0;
    }

    std::size_t UIDataBindingRegistry::UnbindEntity(entt::entity entity)
    {
        if (entity == entt::null)
            return 0;
        return std::erase_if(m_Entries, [entity](const Entry& entry) {
            return entry.descriptor.sourceEntity == entity || entry.descriptor.targetEntity == entity;
        });
    }

    void UIDataBindingRegistry::Clear() noexcept
    {
        m_Entries.clear();
    }

    void UIDataBindingRegistry::MarkDirty(BindingId id)
    {
        for (auto& entry : m_Entries)
        {
            if (entry.id == id)
            {
                entry.dirty = true;
                return;
            }
        }
    }

    void UIDataBindingRegistry::MarkAllDirty() noexcept
    {
        for (auto& entry : m_Entries)
            entry.dirty = true;
    }

    UIBindingEvaluateStats UIDataBindingRegistry::Evaluate(
        entt::registry& registry, const ReflectionRegistry* reflectionRegistry)
    {
        UIBindingEvaluateStats stats{};
        std::vector<BindingId> toPrune;

        for (auto& entry : m_Entries)
        {
            const auto& desc = entry.descriptor;
            const bool targetValid = (desc.targetEntity != entt::null && registry.valid(desc.targetEntity));
            const bool sourceValid = desc.getter
                ? (desc.sourceEntity == entt::null || registry.valid(desc.sourceEntity))
                : (desc.sourceEntity != entt::null && registry.valid(desc.sourceEntity));

            if (!targetValid || !sourceValid)
            {
                if (desc.autoRemoveOnInvalid)
                    toPrune.push_back(entry.id);
                continue;
            }

            ++stats.evaluatedCount;

            std::optional<UIBindingValue> currentValue = desc.getter
                ? desc.getter(registry, desc.sourceEntity)
                : ReadReflectedPropertyPath(registry, desc.sourceEntity, desc.sourcePropertyPath, reflectionRegistry);

            if (!currentValue.has_value())
                continue;

            if (!entry.dirty && entry.hasLastValue && ValuesEqual(entry.lastValue, *currentValue))
            {
                ++stats.skippedUnchangedCount;
                continue;
            }

            if (ApplyBindingToTarget(registry, desc, *currentValue))
            {
                entry.lastValue = std::move(*currentValue);
                entry.hasLastValue = true;
                entry.dirty = false;
                ++entry.writeCount;
                ++stats.updatedCount;
            }
        }

        if (!toPrune.empty())
        {
            stats.prunedInvalidCount = std::erase_if(m_Entries, [&](const Entry& entry) {
                return std::find(toPrune.begin(), toPrune.end(), entry.id) != toPrune.end();
            });
        }

        return stats;
    }

    bool UIDataBindingRegistry::HasBinding(BindingId id) const noexcept
    {
        return std::any_of(m_Entries.begin(), m_Entries.end(), [id](const Entry& entry) { return entry.id == id; });
    }

    std::uint64_t UIDataBindingRegistry::GetWriteCount(BindingId id) const noexcept
    {
        for (const auto& entry : m_Entries)
        {
            if (entry.id == id)
                return entry.writeCount;
        }
        return 0;
    }
}
