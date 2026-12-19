#pragma once

#include "PropertyWidgetRegistry.h"
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace Editor
{
    struct InspectorComponentModel
    {
        std::string QualifiedName;
        std::string DisplayName;
        std::string Category;
        bool Enabled = true;
        bool Expanded = true;
    };

    template<typename T>
    struct MultiEditValue
    {
        bool Valid = false;
        bool IsMixed = false;
        T Value{};
    };

    // Pure C++ ViewModel for InspectorPanel (zero ImGui dependency).
    class InspectorViewModel final
    {
    public:
        void SetLocked(bool locked, std::uint64_t entityId = 0);
        bool IsLocked() const { return m_Locked; }
        std::uint64_t GetLockedEntityId() const { return m_LockedEntityId; }

        void SetComponentFilter(std::string filter);
        const std::string& GetComponentFilter() const { return m_ComponentFilter; }

        void SetComponents(std::vector<InspectorComponentModel> components);
        std::vector<InspectorComponentModel> GetVisibleComponents() const;
        bool MoveComponentUp(const std::string& qualifiedName);
        bool MoveComponentDown(const std::string& qualifiedName);

        void MarkPropertyOverridden(const std::string& key);
        void ClearOverriddenProperties();
        bool IsPropertyOverridden(const std::string& key) const;
        std::size_t GetOverriddenCount() const { return m_OverriddenKeys.size(); }

        PropertyWidgetRegistry& GetWidgetRegistry() { return m_WidgetRegistry; }
        const PropertyWidgetRegistry& GetWidgetRegistry() const { return m_WidgetRegistry; }

        template<typename T>
        static MultiEditValue<T> ResolveCommonValue(std::span<const T> values)
        {
            MultiEditValue<T> result{};
            if (values.empty()) return result;
            result.Valid = true;
            result.Value = values[0];
            for (std::size_t i = 1; i < values.size(); ++i)
            {
                if (!(values[i] == values[0]))
                {
                    result.IsMixed = true;
                    break;
                }
            }
            return result;
        }

        static std::vector<std::string> ResolveCommonComponentNames(
            std::span<const std::vector<std::string>> perEntityComponents);

    private:
        bool m_Locked = false;
        std::uint64_t m_LockedEntityId = 0;
        std::string m_ComponentFilter;
        std::vector<InspectorComponentModel> m_Components;
        std::unordered_set<std::string> m_OverriddenKeys;
        PropertyWidgetRegistry m_WidgetRegistry;
    };
}
