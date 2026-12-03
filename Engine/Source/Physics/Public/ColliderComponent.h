#pragma once

#include "ComponentAnnotations.h"

#include <reflection/Annotations.h>
#include "ColliderSettings.h"

#include <cmath>
#include <functional>
#include <utility>
#include <variant>

#include "ResourceHandle.h"

namespace Engine
{
    class Mesh;
    class PhysicsMaterial;

    ENUM()
    enum class EColliderShapeType : uint8
    {
        Box,
        Sphere,
        Capsule,
        Mesh
    };

    STRUCT(DISPLAY_NAME("STRUCT_BOX_SHAPE"), CATEGORY("CATEGORY_PHYSICS_3D"))
    struct BoxShape
    {
        REFLECT_BODY()
        static constexpr EColliderShapeType Type = EColliderShapeType::Box;

        // 로컬 공간의 전체 크기.
        PROPERTY(EDITABLE, DISPLAY_NAME("PROP_SIZE"))
        vec3 Size = vec3(1.f);

        bool HasValidParameters() const
        {
            return std::isfinite(Size.x) && std::isfinite(Size.y) && std::isfinite(Size.z) &&
                Size.x > 0.f && Size.y > 0.f && Size.z > 0.f;
        }
    };

    STRUCT(DISPLAY_NAME("STRUCT_SPHERE_SHAPE"), CATEGORY("CATEGORY_PHYSICS_3D"))
    struct SphereShape
    {
        REFLECT_BODY()
        static constexpr EColliderShapeType Type = EColliderShapeType::Sphere;

        PROPERTY(EDITABLE, DISPLAY_NAME("PROP_RADIUS"))
        f32 Radius = 0.5f;

        bool HasValidParameters() const
        {
            return std::isfinite(Radius) && Radius > 0.f;
        }
    };

    STRUCT(DISPLAY_NAME("STRUCT_CAPSULE_SHAPE"), CATEGORY("CATEGORY_PHYSICS_3D"))
    struct CapsuleShape
    {
        REFLECT_BODY()
        static constexpr EColliderShapeType Type = EColliderShapeType::Capsule;

        PROPERTY(EDITABLE, DISPLAY_NAME("PROP_RADIUS"))
        f32 Radius = 0.5f;

        // 양 끝 반구를 포함하는 전체 높이. 로컬 Y축을 사용합니다.
        PROPERTY(EDITABLE, DISPLAY_NAME("PROP_HEIGHT"))
        f32 Height = 2.f;

        bool HasValidParameters() const
        {
            return std::isfinite(Radius) && std::isfinite(Height) &&
                Radius > 0.f && Height >= 2.f * Radius;
        }
    };

    STRUCT(DISPLAY_NAME("STRUCT_MESH_SHAPE"), CATEGORY("CATEGORY_PHYSICS_3D"))
    struct MeshShape
    {
        REFLECT_BODY()
        static constexpr EColliderShapeType Type = EColliderShapeType::Mesh;

        PROPERTY(EDITABLE, DISPLAY_NAME("PROP_MESH_HANDLE"))
        ResourceHandle<Mesh> MeshHandle;

        // Mesh 미지정도 허용합니다. 물리 처리 시에는 유효한 리소스가 필요합니다.
        bool HasValidParameters() const { return true; }

        bool HasMesh() const { return MeshHandle.IsValid(); }
    };

    using ColliderShape = std::variant<BoxShape, SphereShape, CapsuleShape, MeshShape>;

    STRUCT(COMPONENT, DISPLAY_NAME("STRUCT_COLLIDER"), CATEGORY("CATEGORY_PHYSICS_3D"))
    struct ColliderComponent
    {
        REFLECT_BODY()
        const vec3& GetOffset() const { return m_Offset; }
        const ColliderSettings& GetSettings() const { return m_Settings; }
        const ColliderShape& GetShape() const { return m_Shape; }
        const ResourceHandle<PhysicsMaterial>& GetMaterial() const { return Material; }

        EColliderShapeType GetShapeType() const
        {
            return std::visit([](const auto& shape) { return shape.Type; }, m_Shape);
        }

        [[nodiscard]]
        bool SetOffset(const vec3& offset)
        {
            if (!std::isfinite(offset.x) || !std::isfinite(offset.y) || !std::isfinite(offset.z))
            {
                return false;
            }

            m_Offset = offset;
            m_Dirty = true;
            return true;
        }

        [[nodiscard]]
        bool SetSettings(const ColliderSettings& settings)
        {
            if (!settings.HasValidParameters())
            {
                return false;
            }

            m_Settings = settings;
            m_Dirty = true;
            return true;
        }

        [[nodiscard]]
        bool SetShape(ColliderShape shape)
        {
            const bool valid = std::visit([](const auto& value) { return value.HasValidParameters(); }, shape);

            if (!valid)
            {
                return false;
            }

            m_Shape = std::move(shape);
            m_Dirty = true;
            return true;
        }

        void SetMaterial(const ResourceHandle<PhysicsMaterial>& material)
        {
            Material = material;
            m_Dirty = true;
        }

        bool IsDirty() const { return m_Dirty; }
        void MarkDirty() { m_Dirty = true; }

        // PhysicsSystem이 관련 데이터 갱신을 완료한 뒤 호출합니다.
        void ClearDirty() { m_Dirty = false; }

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_PHYSICS_MATERIAL"), CATEGORY("CATEGORY_COLLISION"))
        ResourceHandle<PhysicsMaterial> Material;

    private:
        PROPERTY(EDITABLE, DISPLAY_NAME("PROP_OFFSET"), CATEGORY("CATEGORY_COLLISION"))
        vec3 m_Offset = vec3(0.f);
        PROPERTY(EDITABLE, DISPLAY_NAME("PROP_SETTINGS"), CATEGORY("CATEGORY_COLLISION"))
        ColliderSettings m_Settings;
        PROPERTY(EDITABLE, DISPLAY_NAME("PROP_SHAPE"), CATEGORY("CATEGORY_COLLISION"))
        ColliderShape m_Shape = BoxShape{};

		PROPERTY(READONLY, NOSERIALIZE, DISPLAY_NAME("PROP_DIRTY"), VISIBLE(false))
        bool m_Dirty = true;
    };
}
