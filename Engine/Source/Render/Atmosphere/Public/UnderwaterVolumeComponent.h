#pragma once

#include "ComponentAnnotations.h"
#include "Types.h"

namespace Engine
{
    STRUCT(COMPONENT, DISPLAY_NAME("STRUCT_UNDERWATER_VOLUME"), CATEGORY("CATEGORY_RENDER"))
    struct UnderwaterVolumeComponent
    {
        REFLECT_BODY()

        PROPERTY(EDITABLE, DISPLAY_NAME("PROP_ENABLED"), META("ComponentEnable", true))
        bool IsEnabled = true;
        static constexpr auto ComponentEnableMember = &UnderwaterVolumeComponent::IsEnabled;

        // Axis-aligned, in meters. The entity's world position gives the center.
        PROPERTY(EDITABLE, RANGE(0.01f, 1000.0f), DISPLAY_NAME("PROP_UNDERWATER_HALF_EXTENTS"))
        vec3 HalfExtents{ 5.0f, 1.5f, 5.0f };

        PROPERTY(EDITABLE, RANGE(0.0f, 2.0f), DISPLAY_NAME("PROP_UNDERWATER_DENSITY"))
        f32 Density = 0.36f;

        PROPERTY(EDITABLE, COLOR_PROPERTY, DISPLAY_NAME("PROP_UNDERWATER_SCATTER_COLOR"))
        vec3 ScatterColor{ 0.022f, 0.17f, 0.22f };
    };
}
