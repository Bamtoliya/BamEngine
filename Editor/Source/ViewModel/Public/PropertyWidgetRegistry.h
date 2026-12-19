#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <typeindex>
#include <unordered_map>
#include <vector>

namespace Editor
{
    // Pure C++ extensible type -> property widget descriptor/drawer registry (zero ImGui dependency).
    struct PropertyWidgetContext
    {
        std::string TypeName;
        std::string PropertyName;
        bool ReadOnly = false;
        bool Mixed = false;
        bool Overridden = false;
        void* ValuePtr = nullptr;
        void* UserData = nullptr;
    };

    class PropertyWidgetRegistry final
    {
    public:
        using DrawerFn = std::function<bool(const PropertyWidgetContext&)>;

        void RegisterByTypeName(std::string typeName, DrawerFn drawer);
        void RegisterByTypeIndex(std::type_index typeIndex, DrawerFn drawer);

        bool HasTypeName(std::string_view typeName) const;
        bool HasTypeIndex(std::type_index typeIndex) const;

        bool DrawByTypeName(const PropertyWidgetContext& context) const;
        bool DrawByTypeIndex(std::type_index typeIndex, const PropertyWidgetContext& context) const;

        std::vector<std::string> GetRegisteredTypeNames() const;
        void Clear();

    private:
        std::unordered_map<std::string, DrawerFn> m_ByName;
        std::unordered_map<std::type_index, DrawerFn> m_ByIndex;
    };
}
