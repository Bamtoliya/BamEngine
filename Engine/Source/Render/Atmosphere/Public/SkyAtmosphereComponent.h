#pragma once

#include "ComponentAnnotations.h"
#include "VolumetricCloudComponent.h"
#include "Types.h"
#include "ResourceHandle.h"
#include "Texture.h"
#include <cmath>

namespace Engine
{
    // HLSL register(b1, space3)와 메모리 배치가 일치하는 GPU 구조체
    struct SkyAtmosphereData
    {
        vec3 ZenithColor{ 0.18f, 0.42f, 0.85f };  float _pad0 = 0.0f;
        vec3 HorizonColor{ 0.70f, 0.82f, 0.95f }; float _pad1 = 0.0f;
        vec3 GroundColor{ 0.15f, 0.13f, 0.12f };  float _pad2 = 0.0f;
        vec3 SunDirection{ 0.4f, 0.7f, -0.5f };   float HorizonBlend = 0.35f;
        vec3 SunColor{ 1.0f, 0.95f, 0.85f };      float SunIntensity = 2.5f;
        float SkyIntensity = 1.0f; float SunSize = 0.035f; float SkyRadianceScale = 3.0f; float _pad3 = 0.0f;

        vec3 MoonColor{ 0.0f }; float MoonIntensity = 0.0f;
        uint32 UseTransmittanceLut = 0u;
        uint32 UseMultipleScatteringLut = 0u;
        uint32 UseSkyViewLut = 0u;
        uint32 CloudTargetDivisor = 0u;

        // ── 볼류메트릭 클라우드 데이터 (128바이트) ──
        VolumetricCloudData Cloud{};

        vec3 MoonDirection{ 0.0f, -1.0f, 0.0f }; float MoonAngularRadius = 0.75f;
        vec3 MoonTangent{ 1.0f, 0.0f, 0.0f }; float MoonDiscIntensity = 1.25f;
        vec2 MoonPhaseLight{ 0.0f, 1.0f }; float MoonHaloRadius = 9.0f; float MoonHaloIntensity = 0.05f;
    };
    static_assert(sizeof(SkyAtmosphereData) == 304, "SkyAtmosphereData size must be 304 bytes");
    static_assert(offsetof(SkyAtmosphereData, MoonColor) == 96 && offsetof(SkyAtmosphereData, MoonIntensity) == 108);
    static_assert(offsetof(SkyAtmosphereData, UseTransmittanceLut) == 112);
    static_assert(offsetof(SkyAtmosphereData, UseMultipleScatteringLut) == 116);
    static_assert(offsetof(SkyAtmosphereData, UseSkyViewLut) == 120);
    static_assert(offsetof(SkyAtmosphereData, CloudTargetDivisor) == 124);
    static_assert(offsetof(SkyAtmosphereData, Cloud) == 128, "SkyAtmosphereData::Cloud offset must be 128 bytes");
    static_assert(offsetof(SkyAtmosphereData, MoonDirection) == 256 && offsetof(SkyAtmosphereData, MoonAngularRadius) == 268);
    static_assert(offsetof(SkyAtmosphereData, MoonTangent) == 272 && offsetof(SkyAtmosphereData, MoonDiscIntensity) == 284);
    static_assert(offsetof(SkyAtmosphereData, MoonPhaseLight) == 288 && offsetof(SkyAtmosphereData, MoonHaloRadius) == 296);
    static_assert(offsetof(SkyAtmosphereData, MoonHaloIntensity) == 300);

    // 구름은 VolumetricCloudComponent에서만 설정한다.
    STRUCT(COMPONENT, DISPLAY_NAME("STRUCT_SKY_ATMOSPHERE"), CATEGORY("CATEGORY_RENDER"))
    struct SkyAtmosphereComponent
    {
        REFLECT_BODY()

        PROPERTY(EDITABLE, DISPLAY_NAME("PROP_ENABLED"), META("ComponentEnable", true))
        bool IsEnabled = true;
        static constexpr auto ComponentEnableMember = &SkyAtmosphereComponent::IsEnabled;

        // 지평선 아래로 보이는 지표의 색
        PROPERTY(EDITABLE, COLOR_PROPERTY, CATEGORY("CATEGORY_ATMOSPHERE"), DISPLAY_NAME("PROP_PLANET_SURFACE_COLOR"))
        vec3 GroundColor{ 0.15f, 0.13f, 0.12f };

        // 하늘에는 쓰지 않는다. AutoSyncAtmosphere를 켠 Fog의 색에 섞는다.
        PROPERTY(EDITABLE, COLOR_PROPERTY, CATEGORY("CATEGORY_ATMOSPHERE"), DISPLAY_NAME("PROP_FOG_BLEND_COLOR"))
        vec3 HorizonColor{ 0.70f, 0.82f, 0.95f };

        // 현재 하늘 셰이더가 읽지 않는 이전 값. 저장 형식을 유지하려고 남긴다.
        PROPERTY(EDITABLE, CATEGORY("CATEGORY_ATMOSPHERE"), DISPLAY_NAME("PROP_HORIZON_BLEND"), VISIBLE(false))
        f32 HorizonBlend = 0.35f;

        PROPERTY(EDITABLE, CATEGORY("CATEGORY_ATMOSPHERE"), DISPLAY_NAME("PROP_SKY_INTENSITY"))
        f32 SkyIntensity = 1.0f;

        PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_ATMOSPHERE"), DISPLAY_NAME("PROP_USE_ATMOSPHERE_TRANSMITTANCE_LUT"))
        bool EnableTransmittanceLut = true;

        PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_ATMOSPHERE"),
            DISPLAY_NAME("PROP_USE_ATMOSPHERE_MULTIPLE_SCATTERING_LUT"), EDITCONDITION(EnableTransmittanceLut))
        bool EnableMultipleScatteringLut = true;

        PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_ATMOSPHERE"),
            DISPLAY_NAME("PROP_USE_ATMOSPHERE_SKY_VIEW_LUT"), EDITCONDITION(EnableTransmittanceLut))
        bool EnableSkyViewLut = true;

        PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_ATMOSPHERE"),
            DISPLAY_NAME("PROP_USE_ATMOSPHERE_SKY_VIEW_LUT_WITH_CLOUDS"), EDITCONDITION(EnableSkyViewLut))
        bool EnableSkyViewLutWithClouds = false;

        PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_ATMOSPHERE"),
            DISPLAY_NAME("PROP_ENABLE_AERIAL_PERSPECTIVE"), EDITCONDITION(EnableTransmittanceLut))
        bool EnableAerialPerspective = false;

        PROPERTY(EDITABLE, CATEGORY("CATEGORY_SUN_DISC"), DISPLAY_NAME("PROP_SUN_SIZE"))
        f32 SunSize = 0.035f;

        PROPERTY(EDITABLE, CATEGORY("CATEGORY_SUN_DISC"), DISPLAY_NAME("PROP_AUTO_SYNC_DIRECTIONAL_LIGHT"))
        bool AutoSyncDirectionalLight = true;

        // 켜면(기본) 동기화한 방향광의 세기가 하늘 산란·동적 IBL 환경광·구름 밝기에도 곱해진다. 끄면 방향광의 방향과 색만 따르고,
        // 하늘 밝기는 아래 CustomSunIntensity와 SkyRadianceScale로 정해져 방향광 세기가 직접광에만 영향을 준다.
        PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_SUN_DISC"), DISPLAY_NAME("PROP_SKY_FOLLOWS_SUN_INTENSITY"), EDITCONDITION(AutoSyncDirectionalLight))
        bool SkyFollowsSunIntensity = true;

        // 동기화할 활성 방향광이 없을 때도 아래 두 값으로 태양을 그린다.
        PROPERTY(EDITABLE, COLOR_PROPERTY, CATEGORY("CATEGORY_SUN_DISC"), DISPLAY_NAME("PROP_SUN_COLOR"))
        vec3 CustomSunColor{ 1.0f, 0.95f, 0.85f };

        PROPERTY(EDITABLE, CATEGORY("CATEGORY_SUN_DISC"), DISPLAY_NAME("PROP_SUN_INTENSITY"))
        f32 CustomSunIntensity = 2.5f;

        PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_TIME_OF_DAY"), DISPLAY_NAME("PROP_TIME_OF_DAY"))
        f32 TimeOfDay = 12.0f; // 0.0 ~ 24.0 (예: 12.0 = 정오, 18.0 = 일몰)

        PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_TIME_OF_DAY"), DISPLAY_NAME("PROP_ENABLE_TIME_CYCLE"))
        bool EnableTimeProgression = false; // 실시간 시간 흐름 켜기/끄기

        PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_TIME_OF_DAY"), DISPLAY_NAME("PROP_DAY_DURATION"), EDITCONDITION(EnableTimeProgression))
        f32 DayCycleDuration = 120.0f; // 현실 시간 120초(2분) 동안 인게임 24시간이 경과

        PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_TIME_OF_DAY"), DISPLAY_NAME("PROP_SUN_LATITUDE"))
        f32 Latitude = 45.0f; // 태양 궤도 기울기(위도, 도 단위: 45도)

        PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_MOON"), DISPLAY_NAME("PROP_MOON_ORBIT_OFFSET_HOURS"), RANGE(0.0f, 24.0f, 0.1f))
        f32 MoonOrbitOffsetHours = 12.0f;

        PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_MOON"), DISPLAY_NAME("PROP_MOON_ORBIT_TILT"), RANGE(-90.0f, 90.0f, 0.5f))
        f32 MoonOrbitTilt = 0.0f;

        PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_MOON"), DISPLAY_NAME("PROP_MOON_PHASE"), RANGE(0.0f, 1.0f, 0.01f))
        f32 MoonPhase = 0.5f;

        PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_MOON"), DISPLAY_NAME("PROP_MOON_ANGULAR_RADIUS"), RANGE(0.05f, 10.0f, 0.05f))
        f32 MoonAngularRadius = 0.75f;

        PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_MOON"), DISPLAY_NAME("PROP_MOON_DISC_INTENSITY"), RANGE(0.0f, 20.0f, 0.05f))
        f32 MoonDiscIntensity = 1.25f;

        PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_MOON"), DISPLAY_NAME("PROP_MOON_HALO_RADIUS"), RANGE(0.1f, 30.0f, 0.1f))
        f32 MoonHaloRadius = 9.0f;

        PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_MOON"), DISPLAY_NAME("PROP_MOON_HALO_INTENSITY"), RANGE(0.0f, 2.0f, 0.01f))
        f32 MoonHaloIntensity = 0.05f;

        // ── 환경광: IBL 맵, Sky Light, ZenithColor 순으로 하나만 사용하며 아래 강도는 세 경로에 공통으로 적용한다 ──
        PROPERTY(EDITABLE, COLOR_PROPERTY, CATEGORY("CATEGORY_AMBIENT"), DISPLAY_NAME("PROP_FALLBACK_AMBIENT_COLOR"))
        vec3 ZenithColor{ 0.18f, 0.42f, 0.85f };
        PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_AMBIENT"), DISPLAY_NAME("PROP_IRRADIANCE_MAP"))
        ResourceHandle<Texture> IrradianceMap;
        PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_AMBIENT"), DISPLAY_NAME("PROP_PREFILTERED_MAP"))
        ResourceHandle<Texture> PrefilteredMap;
        PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_AMBIENT"), DISPLAY_NAME("PROP_BRDF_LUT"))
        ResourceHandle<Texture> BRDFLutMap;
        PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_AMBIENT"), DISPLAY_NAME("PROP_IBL_INTENSITY"))
        f32 IBLIntensity = 1.0f;

        // 하늘 산란·구름 복사에 곱하는 배율. 동적 하늘 IBL 환경광과 화면의 하늘 밝기가 함께 바뀐다(표면 직접광은 방향광 세기를 그대로 쓴다).
        PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_AMBIENT"), DISPLAY_NAME("PROP_SKY_RADIANCE_SCALE"), RANGE(0.0f, 20.0f, 0.1f))
        f32 SkyRadianceScale = 3.0f;

        PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_AMBIENT"), DISPLAY_NAME("PROP_DYNAMIC_SKY_IBL"))
        bool EnableDynamicSkyIBL = false;

        PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_AMBIENT"), DISPLAY_NAME("PROP_DYNAMIC_SKY_IBL_THRESHOLD"),
            EDITCONDITION(EnableDynamicSkyIBL), RANGE(0.1f, 45.0f, 0.1f))
        f32 DynamicIBLUpdateThresholdDeg = 1.0f;

        PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_AMBIENT"), DISPLAY_NAME("PROP_SHADOW_AMBIENT_FLOOR"), RANGE(0.0f, 1.0f, 0.01f))
        f32 ShadowAmbientFloor = 0.15f;

        // 물리 광량 병행 모드(P2-2): true면 태양 직접광에 대기 투과율(레일리·미 산란) 감쇠를 자동 반영하고 ShadowAmbientFloor를 0으로 정렬한다.
        PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_AMBIENT"), DISPLAY_NAME("PROP_SKY_USE_PHYSICAL_UNITS"))
        bool UsePhysicalUnits = false;

        [[nodiscard]] vec3 GetSunDirection() const
        {
            const f32 hour = glm::radians((TimeOfDay - 12.0f) * 15.0f);
            const f32 latitude = glm::radians(Latitude);
            return glm::normalize(vec3(std::sin(hour), std::cos(hour) * std::cos(latitude),
                -std::cos(hour) * std::sin(latitude)));
        }
    };
}
