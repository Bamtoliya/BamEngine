#pragma once

#include "ReflectionEditState.h"
#include <glm/glm.hpp>
#include <functional>
#include <span>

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

        // 호출자가 객체와 프로퍼티를 구분하는 ImGui ID를 설정해야 합니다.
        static bool DrawVector3(const reflection::Metadata& metadata, glm::vec3& value, ReflectionVectorEditSettings* editSettings = nullptr);
        static bool DrawVector4(const reflection::Metadata& metadata, glm::vec4& value, ReflectionVectorEditSettings* editSettings = nullptr);

        static bool DrawCommonBoolProperties(const reflection::TypeInfo& type, std::span<const reflection::ObjectView> objects, const reflection::Registry* registry = nullptr, std::span<const ReflectionObjectEditSettings* const> editSettings = {});
        static bool DrawCommonFloatProperties(const reflection::TypeInfo& type, std::span<const reflection::ObjectView> objects, const reflection::Registry* registry = nullptr, std::span<const ReflectionObjectEditSettings* const> editSettings = {});
    private:
        static bool DrawVectorComponents(const reflection::Metadata& metadata, std::span<float> value, ReflectionVectorEditSettings* editSettings);
    };
}
