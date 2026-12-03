#pragma once

#include "EventBindingComponent.h"
#include "ReflectionEditState.h"
#include <glm/glm.hpp>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <vector>

namespace reflection
{
    class ObjectView;
    class Registry;
    class Metadata;
    struct TypeInfo;
    struct PropertyInfo;
}

namespace Engine
{
    class Skeleton;
}

namespace Editor
{
    struct ComponentHeaderActions
    {
        bool Enabled = true;
        const char* EnableTooltipKey = "Inspector.ComponentEnabled";
        std::function<void(bool)> SetEnabled;
        std::function<void()> DrawMenu;
        const reflection::PropertyInfo* EnableProperty = nullptr;
    };

    // META("BoneName", true)가 붙은 문자열 프로퍼티가 본 목록에서 고를 스켈레톤. 스코프 안에서 그려지는 중첩 객체(벡터 요소 포함)에 적용된다.
    // nullptr이면 해당 프로퍼티는 일반 텍스트 입력으로 그려진다.
    class BoneNameSkeletonScope
    {
    public:
        explicit BoneNameSkeletonScope(const Engine::Skeleton* skeleton);
        ~BoneNameSkeletonScope();
        BoneNameSkeletonScope(const BoneNameSkeletonScope&) = delete;
        BoneNameSkeletonScope& operator=(const BoneNameSkeletonScope&) = delete;

    private:
        const Engine::Skeleton* m_Previous;
    };

    // 이벤트 바인딩의 Graph 대상 후보를 제공하는 함수. 후보는 바인딩이 붙은 엔티티의 그래프에서 오므로 컴포넌트를 그리는 쪽이 지정한다.
    // nullptr이면 Graph 대상 후보가 비어 있는 것으로 그려진다. 스코프 안에서 그려지는 중첩 객체(벡터 요소 포함)에 적용된다.
    class EventBindingGraphTagsScope
    {
    public:
        explicit EventBindingGraphTagsScope(const std::function<std::vector<std::string>(Engine::EEventBindingKind, std::uint64_t)>* provider);
        ~EventBindingGraphTagsScope();
        EventBindingGraphTagsScope(const EventBindingGraphTagsScope&) = delete;
        EventBindingGraphTagsScope& operator=(const EventBindingGraphTagsScope&) = delete;

    private:
        const std::function<std::vector<std::string>(Engine::EEventBindingKind, std::uint64_t)>* m_Previous;
    };

    class ReflectionPropertyDrawer
    {
    public:
        static bool IsVisible(const reflection::TypeInfo& type);
        static bool DrawObject(const reflection::TypeInfo& type, const reflection::ObjectView& object,
            const reflection::Registry* registry = nullptr, ReflectionObjectEditSettings* editSettings = nullptr,
            const ComponentHeaderActions* actions = nullptr, bool* outIsOpen = nullptr);
        static bool DrawPropertyTable(const reflection::TypeInfo& type, const reflection::ObjectView& object,
            const reflection::Registry* registry = nullptr, ReflectionObjectEditSettings* editSettings = nullptr,
            const reflection::PropertyInfo* headerProperty = nullptr);
        static bool DrawValue(const reflection::PropertyInfo& property, const reflection::ObjectView& object, const reflection::Registry* registry = nullptr, ReflectionObjectEditSettings* editSettings = nullptr);

        // 독립 값 위젯의 ID와 폭은 호출자가 정하고, 변경된 값의 저장도 호출자가 담당합니다.
        static bool DrawValue(bool& value);
        static bool DrawValue(std::int64_t& value);
        static bool DrawValue(float& value, const char* format = "%.6g");
        static bool DrawValue(std::string& value);
        // 벡터 위젯은 값 열의 가용 폭을 사용합니다.
        static bool DrawValue(std::span<float> value);

        // 호출자가 객체와 프로퍼티를 구분하는 ImGui ID를 설정해야 합니다.
        static bool DrawVector3(const reflection::Metadata& metadata, glm::vec3& value, ReflectionVectorEditSettings* editSettings = nullptr);
        static bool DrawVector4(const reflection::Metadata& metadata, glm::vec4& value, ReflectionVectorEditSettings* editSettings = nullptr);

        static bool DrawCommonBoolProperties(const reflection::TypeInfo& type, std::span<const reflection::ObjectView> objects, const reflection::Registry* registry = nullptr, std::span<const ReflectionObjectEditSettings* const> editSettings = {});
        static bool DrawCommonFloatProperties(const reflection::TypeInfo& type, std::span<const reflection::ObjectView> objects, const reflection::Registry* registry = nullptr, std::span<const ReflectionObjectEditSettings* const> editSettings = {});
    private:
        static bool DrawVectorComponents(const reflection::Metadata& metadata, std::span<float> value, ReflectionVectorEditSettings* editSettings);
    };
}
