#include "EntityReferenceWalker.h"
#include <reflection/PropertyInfo.h>

namespace
{
    using namespace Engine;

    constexpr int MaxReferenceWalkDepth = 16;

    bool IsReferenceType(std::type_index type)
    {
        return type == std::type_index(typeid(entt::entity)) || type == std::type_index(typeid(SceneEntityReference));
    }

    // 읽은 칸 하나를 visitor에 넘기고, 바뀌었고 쓸 수 있으면 write로 다시 써 넣는다.
    template<typename Write>
    void VisitSlot(const reflection::ValueView& value, bool writable, const EntityHandleVisitor& onHandle,
        const SceneEntityReferenceVisitor& onReference, const Write& write)
    {
        if (const auto* handle = value.Get<entt::entity>())
        {
            entt::entity copy = *handle;
            if (onHandle && onHandle(copy, writable) && writable) write(reflection::ValueView::From(copy));
        }
        else if (const auto* reference = value.Get<SceneEntityReference>())
        {
            SceneEntityReference copy = *reference;
            if (onReference && onReference(copy, writable) && writable) write(reflection::ValueView::From(copy));
        }
    }

    void WalkEntityReferences(const reflection::Registry& registry, const reflection::TypeInfo& type, const reflection::ObjectView& object,
        const EntityHandleVisitor& onHandle, const SceneEntityReferenceVisitor& onReference, int depth)
    {
        if (depth > MaxReferenceWalkDepth || !object.IsValid()) return;
        const bool objectWritable = !object.IsReadOnly();
        for (const auto& property : type.Properties)
        {
            if (IsReferenceType(property.GetValueCppType()))
            {
                const auto read = property.TryReadValue(object);
                if (!read) continue;
                VisitSlot(read.Value, objectWritable && property.CanWrite(), onHandle, onReference,
                    [&](const reflection::ValueView& next) { (void)property.TryWriteValue(object, next); });
                continue;
            }

            const auto kind = property.GetValueKind();
            if (kind == reflection::PropertyValueKind::Class)
            {
                const auto nested = property.TryEditObject(object);
                if (!nested) continue;
                if (const auto* nestedType = registry.FindType(nested.Object))
                    WalkEntityReferences(registry, *nestedType, nested.Object, onHandle, onReference, depth + 1);
                continue;
            }

            if (kind != reflection::PropertyValueKind::Vector && kind != reflection::PropertyValueKind::Array) continue;
            const auto size = property.TryGetSize(object);
            if (!size) continue;
            const bool referenceElements = IsReferenceType(property.GetElementCppType());
            // 반사된 구조체도 참조도 아닌 요소(수치 배열 등)는 요소마다 시도하지 않고 건너뛴다.
            if (!referenceElements && !registry.FindType(property.GetElementCppType())) continue;
            for (std::size_t index = 0; index < size.Size; ++index)
            {
                if (referenceElements)
                {
                    const auto read = property.TryReadElement(object, index);
                    if (!read) continue;
                    VisitSlot(read.Value, objectWritable && property.CanWriteElement(), onHandle, onReference,
                        [&](const reflection::ValueView& next) { (void)property.TryWriteElement(object, index, next); });
                    continue;
                }
                const auto element = property.TryEditElementObject(object, index);
                if (!element) continue;
                if (const auto* elementType = registry.FindType(element.Object))
                    WalkEntityReferences(registry, *elementType, element.Object, onHandle, onReference, depth + 1);
            }
        }
    }
}

BEGIN(Engine)

void ForEachEntityReference(const reflection::Registry& registry, const reflection::TypeInfo& type, const reflection::ObjectView& object,
    const EntityHandleVisitor& onHandle, const SceneEntityReferenceVisitor& onReference)
{
    WalkEntityReferences(registry, type, object, onHandle, onReference, 0);
}

END
