#include "PropertyWidgetRegistry.h"
#include <algorithm>

namespace Editor
{
    void PropertyWidgetRegistry::RegisterByTypeName(std::string typeName, DrawerFn drawer)
    {
        if (typeName.empty() || !drawer) return;
        m_ByName.insert_or_assign(std::move(typeName), std::move(drawer));
    }

    void PropertyWidgetRegistry::RegisterByTypeIndex(std::type_index typeIndex, DrawerFn drawer)
    {
        if (!drawer) return;
        m_ByIndex.insert_or_assign(typeIndex, std::move(drawer));
    }

    bool PropertyWidgetRegistry::HasTypeName(std::string_view typeName) const
    {
        return m_ByName.contains(std::string(typeName));
    }

    bool PropertyWidgetRegistry::HasTypeIndex(std::type_index typeIndex) const
    {
        return m_ByIndex.contains(typeIndex);
    }

    bool PropertyWidgetRegistry::DrawByTypeName(const PropertyWidgetContext& context) const
    {
        const auto it = m_ByName.find(context.TypeName);
        if (it == m_ByName.end() || !it->second) return false;
        return it->second(context);
    }

    bool PropertyWidgetRegistry::DrawByTypeIndex(std::type_index typeIndex, const PropertyWidgetContext& context) const
    {
        const auto it = m_ByIndex.find(typeIndex);
        if (it == m_ByIndex.end() || !it->second) return false;
        return it->second(context);
    }

    std::vector<std::string> PropertyWidgetRegistry::GetRegisteredTypeNames() const
    {
        std::vector<std::string> names;
        names.reserve(m_ByName.size());
        for (const auto& [name, fn] : m_ByName)
            names.push_back(name);
        std::sort(names.begin(), names.end());
        return names;
    }

    void PropertyWidgetRegistry::Clear()
    {
        m_ByName.clear();
        m_ByIndex.clear();
    }
}
