#include "ColliderShapeCodecs.h"
#include "ColliderComponent.h"
#include "Collider2DComponent.h"
#include <reflection/Registry.h>
#include <reflection_archive/PropertyArchiveCodecs.h>
#include <reflection_archive/ReflectionArchiveAdapter.h>
#include <cstdint>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>

namespace
{
    template<typename Variant>
    archive::ArchiveResult WriteShapeVariant(archive::IArchive& ar, std::string_view key, const Variant& value,
        const reflection::Registry& registry, const archive_reflection::PropertyCodecs& codecs)
    {
        return ar.WriteObject(key, value, [&](archive::IArchive& object, const Variant& current) -> archive::ArchiveResult
        {
            return std::visit([&](const auto& alt) -> archive::ArchiveResult
            {
                using Alt = std::decay_t<decltype(alt)>;
                if (!alt.HasValidParameters())
                    return { archive::ArchiveErrorCode::InvalidValue, std::string(key) };
                const auto* type = registry.FindType<Alt>();
                if (type == nullptr)
                    return { archive::ArchiveErrorCode::UnsupportedType, std::string(key) };
                auto res = object.Write("ShapeType", static_cast<std::uint8_t>(Alt::Type));
                if (res) res = archive_reflection::WriteObject(object, "ShapeData", *type,
                    reflection::ObjectView::From(alt), &registry, &codecs);
                return res;
            }, current);
        });
    }

    template<typename Alt, typename Variant>
    bool TryReadShapeAlternative(archive::IArchive& object, std::uint8_t shapeType, Variant& candidate,
        const reflection::Registry& registry, const archive_reflection::PropertyCodecs& codecs, archive::ArchiveResult& result)
    {
        if (shapeType != static_cast<std::uint8_t>(Alt::Type))
            return false;
        const auto* type = registry.FindType<Alt>();
        if (type == nullptr)
        {
            result = { archive::ArchiveErrorCode::UnsupportedType, "ShapeData" };
            return true;
        }
        Alt alt{};
        result = archive_reflection::ReadObject(object, "ShapeData", *type, alt, &registry, &codecs);
        if (result && !alt.HasValidParameters())
            result = { archive::ArchiveErrorCode::InvalidValue, "ShapeData" };
        if (result)
            candidate = std::move(alt);
        return true;
    }

    template<typename Variant, typename... Alts>
    archive::ArchiveResult ReadShapeVariant(const archive::IArchive& ar, std::string_view key, Variant& value,
        const reflection::Registry& registry, const archive_reflection::PropertyCodecs& codecs)
    {
        Variant candidate = value;
        const auto result = ar.ReadObject(key, candidate, [&](archive::IArchive& object, Variant& target) -> archive::ArchiveResult
        {
            std::uint8_t shapeType = 0;
            auto res = object.Read("ShapeType", shapeType);
            if (!res) return res;
            if ((TryReadShapeAlternative<Alts>(object, shapeType, target, registry, codecs, res) || ...))
                return res;
            return { archive::ArchiveErrorCode::InvalidValue, "ShapeType" };
        });
        if (result) value = std::move(candidate);
        return result;
    }
}

namespace Engine
{
    bool RegisterColliderShapeCodecs(const reflection::Registry& registry, archive_reflection::PropertyCodecs& codecs)
    {
        return codecs.Register<ColliderShape>(
            [&registry, &codecs](archive::IArchive& ar, std::string_view key, const ColliderShape& value)
            {
                return WriteShapeVariant(ar, key, value, registry, codecs);
            },
            [&registry, &codecs](const archive::IArchive& ar, std::string_view key, ColliderShape& value)
            {
                return ReadShapeVariant<ColliderShape, BoxShape, SphereShape,
                    CapsuleShape, MeshShape>(
                    ar, key, value, registry, codecs);
            }) &&
            codecs.Register<Collider2DShape>(
                [&registry, &codecs](archive::IArchive& ar, std::string_view key, const Collider2DShape& value)
                {
                    return WriteShapeVariant(ar, key, value, registry, codecs);
                },
                [&registry, &codecs](const archive::IArchive& ar, std::string_view key, Collider2DShape& value)
                {
                    return ReadShapeVariant<Collider2DShape, Box2DShape, Circle2DShape,
                        Capsule2DShape>(
                        ar, key, value, registry, codecs);
                });
    }
}
