#pragma once

#include "ComponentAnnotations.h"

#include "Types.h"

namespace Engine
{
    // 수면 위에 뜨는 3D 강체. 상자 위·아래 절반의 네 귀퉁이 8점(폰툰)마다 잠긴 부피에 비례한 부력과 수면에 대한 상대 속도 항력을 RigidBodyComponent에 준다.
    // 수면 높이는 바다 셰이더(oceanVS)와 같은 파도 표로 CPU에서 계산한다(WaterSurface.h).
    STRUCT(COMPONENT, DISPLAY_NAME("STRUCT_BUOYANCY"), CATEGORY("CATEGORY_PHYSICS_3D"))
    struct BuoyancyComponent
    {
        REFLECT_BODY()
        PROPERTY(EDITABLE, DISPLAY_NAME("PROP_ENABLED"), META("ComponentEnable", true))
        bool Enabled = true;
        static constexpr auto ComponentEnableMember = &BuoyancyComponent::Enabled;

        // 정지 수면의 월드 Y
        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_WATER_LEVEL"), CATEGORY("CATEGORY_BODY_DYNAMICS"))
        f32 WaterLevel = 0.f;
        // 켜면 oceanVS와 같은 파도, 끄면 평평한 수면
        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_USE_OCEAN_WAVES"), CATEGORY("CATEGORY_BODY_DYNAMICS"))
        bool UseOceanWaves = true;
        // kg/m^3. 물은 1000
        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(1.0, 20000.0), DISPLAY_NAME("PROP_FLUID_DENSITY"),
            CATEGORY("CATEGORY_BODY_DYNAMICS"))
        f32 FluidDensity = 1000.f;
        // 물체의 전체 부피(m^3). 평형에서 잠기는 비율은 질량 / (밀도 × 부피)다.
        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.001, 1.0e6), DISPLAY_NAME("PROP_BODY_VOLUME"),
            CATEGORY("CATEGORY_BODY_DYNAMICS"))
        f32 BodyVolume = 1.f;
        // 폰툰 모서리 상자의 절반 크기(로컬 공간, 엔티티 스케일 적용 전)
        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_PONTOON_HALF_EXTENTS"), CATEGORY("CATEGORY_SHAPE"))
        vec3 PontoonHalfExtents = vec3(0.5f);
        // 폰툰 구 반지름. 클수록 잠기는 정도가 부드럽게 변한다. 상자 절반 두께의 절반(월드)보다 작으면 그 값을 쓴다.
        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0, 100.0), DISPLAY_NAME("PROP_PONTOON_RADIUS"),
            CATEGORY("CATEGORY_SHAPE"))
        f32 PontoonRadius = 0.25f;
        // 잠긴 폰툰의 선속도 항력 계수(N·s/m, 폰툰 전체 합)
        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0, 1.0e6), DISPLAY_NAME("PROP_WATER_LINEAR_DRAG"),
            CATEGORY("CATEGORY_BODY_DYNAMICS"))
        f32 LinearDrag = 50.f;
        // 잠긴 비율에 곱하는 각속도 감쇠(N·m·s)
        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0, 1.0e6), DISPLAY_NAME("PROP_WATER_ANGULAR_DRAG"),
            CATEGORY("CATEGORY_BODY_DYNAMICS"))
        f32 AngularDrag = 20.f;

        // 런타임 상태 (비직렬화): 잠긴 폰툰 비율(0~1) — 물에 들어왔는지 판단하는 데 쓴다.
        PROPERTY(READONLY, NOSERIALIZE, VISIBLE(false))
        f32 SubmergedRatio = 0.f;
        // 런타임 상태 (비직렬화): 잠긴 폰툰이 본 수면 속도의 잠김 가중 평균(m/s). 항적 거품이 물에 대한 상대 속도로 세기를 정한다.
        PROPERTY(READONLY, NOSERIALIZE, VISIBLE(false))
        vec3 SurfaceVelocity = vec3(0.f);
        // 런타임 상태 (비직렬화): 잠긴 폰툰이 본 수면 수평 변위(월드 XZ − 정지 XZ)의 잠김 가중 평균. 항적 원천을 정지 좌표에 둔다.
        PROPERTY(READONLY, NOSERIALIZE, VISIBLE(false))
        vec2 SurfaceRestOffset = vec2(0.f);
    };
}
