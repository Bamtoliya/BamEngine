#pragma once

namespace archive_reflection { class PropertyCodecs; }

namespace Engine
{
    bool RegisterEntityReferenceCodecs(archive_reflection::PropertyCodecs& codecs);
}
