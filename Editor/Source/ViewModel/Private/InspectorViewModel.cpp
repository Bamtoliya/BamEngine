#include "InspectorViewModel.h"
#include <algorithm>
#include <cctype>

namespace Editor
{
    namespace
    {
        std::string ToLowerAsciiLocal(std::string_view text)
        {
            std::string out;
            out.reserve(text.size());
            for (const char ch : text)
                out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
            return out;
        }
    }

    void InspectorViewModel::SetLocked(bool locked, std::uint64_t entityId)
    {
        m_Locked = locked;
        m_LockedEntityId = locked ? entityId : 0;
    }

    void InspectorViewModel::SetComponentFilter(std::string filter)
    {
        m_ComponentFilter = std::move(filter);
    }

    void InspectorViewModel::SetComponents(std::vector<InspectorComponentModel> components)
    {
        m_Components = std::move(components);
    }

    std::vector<InspectorComponentModel> InspectorViewModel::GetVisibleComponents() const
    {
        if (m_ComponentFilter.empty()) return m_Components;
        const std::string needle = ToLowerAsciiLocal(m_ComponentFilter);
        std::vector<InspectorComponentModel> out;
        out.reserve(m_Components.size());
        for (const auto& c : m_Components)
        {
            if (ToLowerAsciiLocal(c.DisplayName).find(needle) != std::string::npos ||
                ToLowerAsciiLocal(c.QualifiedName).find(needle) != std::string::npos ||
                ToLowerAsciiLocal(c.Category).find(needle) != std::string::npos)
            {
                out.push_back(c);
            }
        }
        return out;
    }

    bool InspectorViewModel::MoveComponentUp(const std::string& qualifiedName)
    {
        for (std::size_t i = 1; i < m_Components.size(); ++i)
        {
            if (m_Components[i].QualifiedName == qualifiedName)
            {
                std::swap(m_Components[i - 1], m_Components[i]);
                return true;
            }
        }
        return false;
    }

    bool InspectorViewModel::MoveComponentDown(const std::string& qualifiedName)
    {
        for (std::size_t i = 0; i + 1 < m_Components.size(); ++i)
        {
            if (m_Components[i].QualifiedName == qualifiedName)
            {
                std::swap(m_Components[i], m_Components[i + 1]);
                return true;
            }
        }
        return false;
    }

    void InspectorViewModel::MarkPropertyOverridden(const std::string& key)
    {
        if (!key.empty()) m_OverriddenKeys.insert(key);
    }

    void InspectorViewModel::ClearOverriddenProperties()
    {
        m_OverriddenKeys.clear();
    }

    bool InspectorViewModel::IsPropertyOverridden(const std::string& key) const
    {
        return m_OverriddenKeys.contains(key);
    }

    std::vector<std::string> InspectorViewModel::ResolveCommonComponentNames(
        std::span<const std::vector<std::string>> perEntityComponents)
    {
        std::vector<std::string> common;
        if (perEntityComponents.empty()) return common;

        for (const auto& name : perEntityComponents[0])
        {
            bool presentInAll = true;
            for (std::size_t i = 1; i < perEntityComponents.size(); ++i)
            {
                if (std::find(perEntityComponents[i].begin(), perEntityComponents[i].end(), name) ==
                    perEntityComponents[i].end())
                {
                    presentInAll = false;
                    break;
                }
            }
            if (presentInAll && std::find(common.begin(), common.end(), name) == common.end())
                common.push_back(name);
        }
        return common;
    }
}
