#pragma once

#include "ComponentAnnotations.h"
#include "Types.h"

namespace Engine
{
    STRUCT(COMPONENT, DISPLAY_NAME("STRUCT_LOCAL_FOG_VOLUME"), CATEGORY("CATEGORY_RENDER"))
    struct LocalFogVolumeComponent
    {
        REFLECT_BODY()

        PROPERTY(EDITABLE, DISPLAY_NAME("PROP_ENABLED"), META("ComponentEnable", true))
        bool IsEnabled = true;
        static constexpr auto ComponentEnableMember = &LocalFogVolumeComponent::IsEnabled;

        PROPERTY(EDITABLE, RANGE(0.05f, 1000.0f), DISPLAY_NAME("PROP_RADIUS"), CATEGORY("CATEGORY_FOG_PLACEMENT"))
        f32 Radius = 2.0f;

        PROPERTY(EDITABLE, RANGE(0.0f, 2.0f), DISPLAY_NAME("PROP_FOG_DENSITY"), CATEGORY("CATEGORY_FOG_PARAMETERS"))
        f32 Density = 0.22f;

        PROPERTY(EDITABLE, COLOR_PROPERTY, DISPLAY_NAME("PROP_FOG_COLOR"), CATEGORY("CATEGORY_FOG_COLOR"))
        vec3 FogColor{ 0.64f, 0.75f, 0.69f };

        PROPERTY(EDITABLE, RANGE(0.01f, 1.0f), DISPLAY_NAME("PROP_LOCAL_FOG_EDGE_FALLOFF"),
            CATEGORY("CATEGORY_FOG_PARAMETERS"))
        f32 EdgeFalloff = 0.5f;
    };
}
