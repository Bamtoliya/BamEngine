#pragma once

#include "ComponentAnnotations.h"
#include "Types.h"

namespace Engine
{
    // 씬의 바다 파도 상태. 바람이 만든 JONSWAP 스펙트럼을 거스트너 파도로 나눠(WaterSurface::BuildOceanSpectrum)
    // 바다 정점 변위(GPU 상수 버퍼)와 부력·WaterQuery(CPU)가 같은 표를 쓴다. 씬에 활성 컴포넌트가 없으면 기본값을 쓴다.
    STRUCT(COMPONENT, DISPLAY_NAME("STRUCT_OCEAN_WAVES"), CATEGORY("CATEGORY_RENDER"))
    struct OceanWavesComponent
    {
        REFLECT_BODY()

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_ENABLED"), META("ComponentEnable", true))
        bool IsEnabled = true;
        static constexpr auto ComponentEnableMember = &OceanWavesComponent::IsEnabled;

        // 해수면 10m 높이의 풍속(m/s)
        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.5, 30.0, 0.1), DISPLAY_NAME("PROP_SCENE_WIND_SPEED"), CATEGORY("CATEGORY_RENDER"))
        f32 WindSpeed = 10.0f;

        // 바람이 불어 가는 방향(World XZ). 파도도 이 방향으로 진행한다.
        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_SCENE_WIND_DIRECTION"), CATEGORY("CATEGORY_RENDER"))
        vec2 WindDirection{ 0.8f, 0.6f };

        // 씬의 WindComponent 풍향을 물결·잔물결·부력 방향에 자동 동기화한다.
        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_CLOUD_USE_SCENE_WIND"), CATEGORY("CATEGORY_RENDER"))
        bool UseSceneWind = true;

        // 바람이 물 위를 지나온 거리(km). 길수록 파장이 길고 파고가 높다.
        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(1.0, 1000.0, 1.0), DISPLAY_NAME("PROP_OCEAN_FETCH"), CATEGORY("CATEGORY_RENDER"))
        f32 FetchKm = 100.0f;

        // 0이면 모든 파도가 바람 방향, 1이면 짧은 파도가 ±90도까지 퍼진다.
        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0, 1.0, 0.01), DISPLAY_NAME("PROP_OCEAN_DIRECTIONAL_SPREAD"), CATEGORY("CATEGORY_RENDER"))
        f32 DirectionalSpread = 0.5f;

        // 모든 파도의 수평 변위 기울기 합(마루의 뾰족함). 1에 가까울수록 마루가 접힌다.
        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0, 0.9, 0.01), DISPLAY_NAME("PROP_OCEAN_CHOPPINESS"), CATEGORY("CATEGORY_RENDER"))
        f32 Choppiness = 0.6f;

        // 정점 변위와 부력에 쓰는 파도 수(최대 WaterSurface::kMaxOceanWaves)
        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(1, 16), DISPLAY_NAME("PROP_OCEAN_WAVE_COUNT"), CATEGORY("CATEGORY_RENDER"))
        uint32 WaveCount = 12u;
    };
}
