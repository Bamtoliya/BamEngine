#pragma once

namespace reflection { class Registry; }
namespace archive_reflection { class PropertyCodecs; }

namespace Engine
{
    bool RegisterColliderShapeCodecs(const reflection::Registry& registry, archive_reflection::PropertyCodecs& codecs);
}
