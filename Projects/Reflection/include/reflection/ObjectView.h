#pragma once

#include <memory>
#include <type_traits>
#include <typeindex>

namespace reflection
{
    struct PropertyInfo;
    struct TypeInfo;
    class BaseInfo;

    class ObjectView
    {
    public:
        ObjectView() = default;

        template<typename T>
            requires ((std::is_class_v<T> || std::is_union_v<T>) &&
        !std::is_volatile_v<T>)
            [[nodiscard]]
        static ObjectView From(T& object)
        {
            using Object = std::remove_const_t<T>;

            ObjectView view;
            view.m_type = std::type_index(typeid(Object));
            view.m_readAddress = std::addressof(object);

            if constexpr (!std::is_const_v<T>)
            {
                view.m_writeAddress = std::addressof(object);
            }

            return view;
        }

        // 임시 객체를 가리키는 뷰를 만들지 않습니다.
        template<typename T>
        static ObjectView From(const T&&) = delete;

        // 다형성 객체의 가장 파생된 주소(dynamic_cast<void*>)와 런타임 type_index로 뷰를 만든다.
        [[nodiscard]]
        static ObjectView FromRaw(void* address, std::type_index type) noexcept
        {
            ObjectView view;
            if (!address) return view;
            view.m_type = type;
            view.m_readAddress = address;
            view.m_writeAddress = address;
            return view;
        }

        [[nodiscard]]
        bool IsValid() const noexcept
        {
            return m_readAddress != nullptr;
        }

        [[nodiscard]]
        bool IsReadOnly() const noexcept
        {
            return IsValid() && m_writeAddress == nullptr;
        }

        [[nodiscard]] const void* GetReadAddress() const noexcept { return m_readAddress; }
        [[nodiscard]] void* GetMutableAddress() const noexcept { return m_writeAddress; }

        [[nodiscard]]
        std::type_index GetCppType() const noexcept
        {
            return m_type;
        }

        [[nodiscard]] bool RefersToSameObject(const ObjectView& other) const noexcept
        {
            return IsValid() && other.IsValid() && m_type == other.m_type && m_readAddress == other.m_readAddress;
        }

        template<typename T>
            requires (std::is_class_v<T> || std::is_union_v<T>)
        [[nodiscard]]
        bool Is() const noexcept
        {
            using Object = std::remove_cv_t<T>;
            return IsValid() && m_type == std::type_index(typeid(Object));
        }

    private:
        std::type_index m_type{ typeid(void) };
        const void* m_readAddress = nullptr;
        void* m_writeAddress = nullptr;

        friend struct PropertyInfo;
        friend struct TypeInfo;
        friend class BaseInfo;
    };
}
