#pragma once

#include "ComponentAnnotations.h"
#include "Types.h"
#include <cstddef>

namespace Engine
{
    // GPU ConstantBuffer와 1:1로 매핑되는 128바이트 볼류메트릭 클라우드 데이터
    struct VolumetricCloudData
    {
        float LayerBottomAltitude = 1500.0f; // 구름 시작 고도 (미터)
        float LayerHeight = 2500.0f;         // 구름층 두께 (미터)
        float TracingMaxDistance = 50000.0f; // 최대 광선 추적 거리 (50km)
        float CloudCoverage = 0.50f;         // 구름 커버리지 (0.0 ~ 1.0)

        float CloudDensity = 1.0f;           // 구름 농도
        float WeatherScale = 0.00004f;       // 1/25000m (거시적 웨더 맵 타일링)
        float ShapeScale = 0.00067f;         // 1/1500m (3D 뭉게구름 셰이프 타일링)
        float DetailScale = 0.0067f;         // 1/150m (에로전 디테일 타일링)

        vec3 WindDirection{ 1.0f, 0.0f, 0.3f }; float WindSpeed = 8.0f; // 바람 방향 및 속도
        vec3 CloudAlbedo{ 1.0f, 1.0f, 1.0f };   float ExtinctionFactor = 1.0f;

        float MorphSpeed = 0.05f;            // 대류 피어오름 속도
        float PowderExtinction = 0.5f;       // 파우더 효과 강도
        uint32 EnableClouds = 1u;            // 활성화 여부
        float DetailErosionStrength = 1.0f; // 기존 디테일 침식에 곱하는 배율
        float WeatherMapClearThreshold = 0.0f;
        float VerticalShapeStrength = 0.0f;
        float AmbientOcclusionStrength = 0.0f;
        int32 SunTransmittanceMaxSteps = 4;
        int32 ViewRaySampleMultiplier = 1;
        float MultipleScatteringSoftness = 0.0f;
        float SunShadowConeAngle = 0.0f;
        int32 CloudDebugView = 0;
        float DebugViewStepMeters = 100.0f;
        float DebugLightStepMeters = 100.0f;
        float WeatherEvolutionStrength = 0.35f; // WeatherMap 도메인 워프·교차 이류 뭉침/흩어짐 강도 (0=정적)
        float WindShearStrength = 0.25f;        // 고도별 상층풍 기울임(Wind Shear) 강도

        bool operator==(const VolumetricCloudData&) const = default;
    };
    static_assert(sizeof(VolumetricCloudData) == 128, "VolumetricCloudData must be 128 bytes");
    static_assert(offsetof(VolumetricCloudData, DetailErosionStrength) == 76);
    static_assert(offsetof(VolumetricCloudData, WeatherMapClearThreshold) == 80);
    static_assert(offsetof(VolumetricCloudData, VerticalShapeStrength) == 84);
    static_assert(offsetof(VolumetricCloudData, AmbientOcclusionStrength) == 88);
    static_assert(offsetof(VolumetricCloudData, SunTransmittanceMaxSteps) == 92);
    static_assert(offsetof(VolumetricCloudData, ViewRaySampleMultiplier) == 96);
    static_assert(offsetof(VolumetricCloudData, MultipleScatteringSoftness) == 100);
    static_assert(offsetof(VolumetricCloudData, SunShadowConeAngle) == 104);
    static_assert(offsetof(VolumetricCloudData, CloudDebugView) == 108);
    static_assert(offsetof(VolumetricCloudData, DebugViewStepMeters) == 112);
    static_assert(offsetof(VolumetricCloudData, DebugLightStepMeters) == 116);
    static_assert(offsetof(VolumetricCloudData, WeatherEvolutionStrength) == 120);
    static_assert(offsetof(VolumetricCloudData, WindShearStrength) == 124);

    STRUCT(COMPONENT, DISPLAY_NAME("STRUCT_VOLUMETRIC_CLOUD"), CATEGORY("CATEGORY_RENDER"))
        struct VolumetricCloudComponent
    {
        REFLECT_BODY()

        PROPERTY(EDITABLE, DISPLAY_NAME("PROP_ENABLED"), META("ComponentEnable", true))
        bool IsEnabled = true;
        static constexpr auto ComponentEnableMember = &VolumetricCloudComponent::IsEnabled;

        // ── 구름층 고도 및 범위 ──
        PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_LAYER_PLACEMENT"), DISPLAY_NAME("PROP_LAYER_BOTTOM"))
        f32 LayerBottomAltitude = 1500.0f; // 지표면으로부터 구름 밑면 고도 (미터)

        PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_LAYER_PLACEMENT"), DISPLAY_NAME("PROP_LAYER_HEIGHT"))
        f32 LayerHeight = 2500.0f; // 구름층 두께 (미터)

        PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_LAYER_PLACEMENT"), DISPLAY_NAME("PROP_CLOUD_TRACING_MAX_DISTANCE"))
        f32 TracingMaxDistance = 50000.0f; // 최대 추적 거리 (50km)

        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(1, 2), CATEGORY("CATEGORY_LAYER_PLACEMENT"), DISPLAY_NAME("PROP_CLOUD_VIEW_RAY_SAMPLE_MULTIPLIER"))
        int32 ViewRaySampleMultiplier = 1;

        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0, 2), CATEGORY("CATEGORY_LAYER_PLACEMENT"), DISPLAY_NAME("PROP_CLOUD_RENDER_PASS_MODE"))
        int32 CloudRenderPassMode = 0; // Inline, full-resolution target, half-resolution target.

        PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_LAYER_PLACEMENT"), DISPLAY_NAME("PROP_CLOUD_TEMPORAL_RECONSTRUCTION"))
        bool EnableCloudTemporalReconstruction = false;

        PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_LIGHTING"), DISPLAY_NAME("PROP_CLOUD_SUN_TRANSMITTANCE_CACHE"))
        bool EnableCloudSunCache = false;

        // ── 뭉게구름 형태 및 스케일 ──
        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0f, 1.0f), CATEGORY("CATEGORY_CLOUD_SHAPE"), DISPLAY_NAME("PROP_COVERAGE"))
        f32 CloudCoverage = 0.50f; // 구름 양 (0.0: 맑음 ~ 1.0: 흐림)

        PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_CLOUD_SHAPE"), DISPLAY_NAME("PROP_DENSITY"))
        f32 CloudDensity = 1.0f; // 구름 밀도/농도

        PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_CLOUD_SHAPE"), DISPLAY_NAME("PROP_WEATHER_SIZE"))
        f32 WeatherMapSize = 25000.0f; // 거시적 구름 군집 크기 (미터 단위, 기본 25km)

        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0f, 1.0f, 0.01f), CATEGORY("CATEGORY_CLOUD_SHAPE"), DISPLAY_NAME("PROP_CLOUD_WEATHER_CLEAR_THRESHOLD"))
        f32 WeatherMapClearThreshold = 0.0f; // Weather R이 이 값 이하면 맑음. 0은 마스크 비활성.

        PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_CLOUD_SHAPE"), DISPLAY_NAME("PROP_SHAPE_SIZE"))
        f32 ShapeNoiseSize = 1500.0f; // 기본 뭉게구름 덩어리 크기 (미터 단위, 기본 1.5km)

        PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_CLOUD_SHAPE"), DISPLAY_NAME("PROP_DETAIL_SIZE"))
        f32 DetailNoiseSize = 150.0f; // 솜털 디테일 크기 (미터 단위, 기본 150m)

        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0f, 1.0f, 0.01f), CATEGORY("CATEGORY_CLOUD_SHAPE"), DISPLAY_NAME("PROP_CLOUD_DETAIL_EROSION"))
        f32 DetailErosionStrength = 1.0f;

        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0f, 1.0f, 0.01f), CATEGORY("CATEGORY_CLOUD_SHAPE"), DISPLAY_NAME("PROP_CLOUD_VERTICAL_SHAPE"))
        f32 VerticalShapeStrength = 0.0f;

        // ── 대류 및 바람 ──
        PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_WIND_EVOLUTION"), DISPLAY_NAME("PROP_WIND_DIR"))
        vec3 WindDirection{ 1.0f, 0.0f, 0.3f };

        PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_WIND_EVOLUTION"), DISPLAY_NAME("PROP_CLOUD_USE_SCENE_WIND"))
        bool UseSceneWind = false;

        PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_WIND_EVOLUTION"), DISPLAY_NAME("PROP_WIND_SPEED"))
        f32 WindSpeed = 8.0f; // 바람 속도 (m/s)

        PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_WIND_EVOLUTION"), DISPLAY_NAME("PROP_MORPH_SPEED"))
        f32 MorphSpeed = 0.05f; // 구름이 피어오르고 흩어지는 대류 속도

        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0f, 1.0f, 0.01f), CATEGORY("CATEGORY_WIND_EVOLUTION"), DISPLAY_NAME("PROP_CLOUD_WEATHER_EVOLUTION"))
        f32 WeatherEvolutionStrength = 0.35f;

        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0f, 2.0f, 0.05f), CATEGORY("CATEGORY_WIND_EVOLUTION"), DISPLAY_NAME("PROP_CLOUD_WIND_SHEAR"))
        f32 WindShearStrength = 0.25f;

        // ── 빛 및 음영 (Lighting) ──
        PROPERTY(EDITABLE, COLOR_PROPERTY, ALLOW_MISSING, CATEGORY("CATEGORY_LIGHTING"), DISPLAY_NAME("PROP_ALBEDO"))
        vec3 CloudAlbedo{ 1.0f, 1.0f, 1.0f };

        PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_LIGHTING"), DISPLAY_NAME("PROP_EXTINCTION"))
        f32 ExtinctionFactor = 1.0f; // 빛 흡수 계수 (두툼한 음영)

        PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_LIGHTING"), DISPLAY_NAME("PROP_POWDER_EFFECT"))
        f32 PowderExtinction = 0.5f; // 파우더 슈가 효과 (구름 테두리 보슬보슬한 산란)

        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0f, 1.0f, 0.01f), CATEGORY("CATEGORY_LIGHTING"), DISPLAY_NAME("PROP_CLOUD_AMBIENT_OCCLUSION"))
        f32 AmbientOcclusionStrength = 0.0f;

        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0f, 1.0f, 0.01f), CATEGORY("CATEGORY_LIGHTING"), DISPLAY_NAME("PROP_CLOUD_MULTIPLE_SCATTERING_SOFTNESS"))
        f32 MultipleScatteringSoftness = 0.0f;

        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(4, 8), CATEGORY("CATEGORY_LIGHTING"), DISPLAY_NAME("PROP_CLOUD_SUN_TRANSMITTANCE_MAX_STEPS"))
        int32 SunTransmittanceMaxSteps = 4;

        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0f, 3.0f, 0.1f), CATEGORY("CATEGORY_LIGHTING"), DISPLAY_NAME("PROP_CLOUD_SUN_SHADOW_CONE_ANGLE"))
        f32 SunShadowConeAngle = 0.0f;

        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0, 10), CATEGORY("CATEGORY_LIGHTING"), DISPLAY_NAME("PROP_CLOUD_DEBUG_VIEW"))
        int32 CloudDebugView = 0;

        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(25.0f, 1000.0f), CATEGORY("CATEGORY_LIGHTING"), DISPLAY_NAME("PROP_CLOUD_DEBUG_VIEW_STEP"))
        f32 DebugViewStepMeters = 100.0f;

        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(25.0f, 1000.0f), CATEGORY("CATEGORY_LIGHTING"), DISPLAY_NAME("PROP_CLOUD_DEBUG_LIGHT_STEP"))
        f32 DebugLightStepMeters = 100.0f;

        PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_LIGHTING"), DISPLAY_NAME("PROP_CAST_CLOUD_SHADOWS"))
        bool CastCloudShadows = false;

        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0f, 1.0f), CATEGORY("CATEGORY_LIGHTING"), DISPLAY_NAME("PROP_CLOUD_SHADOW_STRENGTH"))
        f32 CloudShadowStrength = 0.65f;

        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0f, 4.0f), CATEGORY("CATEGORY_LIGHTING"), DISPLAY_NAME("PROP_CLOUD_SHADOW_SCALE"))
        f32 CloudShadowScale = 1.0f; // Optical path length multiplier.
    };
}
