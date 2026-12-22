# 환경 조명 요소의 관계와 변수

- 작성일: 2026-11-22
- 근거: 현재 작업 트리의 코드 정적 확인과 `Assets/Scenes`의 저장 값. 화면 실측은 하지 않았다.
- 대상: Directional Light, Sky Light, Sky Atmosphere, Fog, Volumetric Cloud
- 관련: [RenderingDevelopmentPlan](../Rendering/RenderingDevelopmentPlan.md), [BINDING_LAYOUT](../../Shader/BINDING_LAYOUT.md), [BuiltInResourcesAndShaders](../../Technical/Render/BuiltInResourcesAndShaders.md)

## 1. 한눈에 보는 관계

```mermaid
flowchart LR
    SA[Sky Atmosphere] -- "TimeOfDay·Latitude로 유효 광원 방향을 계산<br/>(AutoSyncDirectionalLight)" --> DL[Directional Light]
    DL -- "Color·Intensity를 읽음<br/>(AutoSyncDirectionalLight)" --> SA
    SA -- "태양 방향·색·강도" --> SKY[하늘 셰이더]
    VC[Volumetric Cloud] -- "구름" --> SKY
    SA -- "HorizonColor 65% 혼합<br/>(AutoSyncAtmosphere)" --> FOG[Fog]
    DL -- "직접광·그림자" --> LP[조명 패스]
    SL[Sky Light] -- "반구 환경광" --> LP
    SA -- "IBL 맵·IBLIntensity·ShadowAmbientFloor<br/>Zenith 대체 환경광" --> LP
    FOG -- "조명 결과에 합성" --> LP
```

- 하늘은 `SkyMaterial`(`atmosphereSkyPS`)을 쓰는 **메시가 있어야** 그려진다. `SkyAtmosphereComponent`만 있으면 하늘은 보이지 않고 조명 값만 바뀐다.
- Engine의 `ResolveSceneEnvironment`가 씬별 대표 하늘·태양·구름·바람·전역 안개를 고른다. 구름 노이즈 텍스처는 Engine의 `CloudResources`가 준비한다.
- 각 요소는 씬에서 **처음 찾은 활성 컴포넌트 하나**를 쓴다. 순서는 레지스트리 순회 순서이며 사용자가 정할 수 없다.

## 2. 태양 방향은 누가 정하는가

| 쓰는 곳 | 방향의 출처 | 코드 |
| --- | --- | --- |
| 하늘·구름 | 대표 하늘의 `TimeOfDay`·`Latitude` | `ResolveSceneEnvironment`, `GetSunDirection()` |
| 직접광·그림자 | 자동 동기화 시 대표 태양에 하늘 계산값 적용. 그 외 광원은 월드 Transform 사용 | `LightSystem::UpdateLights` |
| 시간 진행 | Gameplay 업데이트에서 대표 하늘의 `EnableTimeProgression`·`DayCycleDuration` 사용 | `LightSystem::OnUpdate` |

대표값은 각 씬에서 컴포넌트가 활성화돼 있고 계층에서 활성인 첫 후보를 사용한다. 태양은 대기 역할 `Sun`을 우선하고, 없으면 기존 `Automatic` 방향광 중 첫 후보를 사용한다. `Moon`과 `None`은 태양 후보에서 제외한다. 자동 동기화 시 태양 직접광은 고도 +4°에서 0°까지 줄고 지평선 아래에서 꺼진다. 하늘·구름의 산란은 원래 태양 밝기를 계속 사용한다. 동기화된 달 방향광은 씬의 달 궤도를 따른다. 직접광에는 태양 고도 −3°~−12°의 야간 전환, 달 고도 0°~+3°의 감쇠, 위상의 조명 면적 비율을 곱한다. 하늘과 플레어는 조명 갱신 때 씬별로 저장한 태양 방향·색을 읽는다. 편집 상태에서 `TimeOfDay`를 수동 조절하면 LateUpdate가 직접광과 그림자 방향을 다시 계산한다. 자동 진행은 PIE와 Client의 Gameplay 업데이트에만 적용된다. 씬에 저장된 광원 회전은 직접 편집값이며, 자동 동기화를 끄면 해당 방향을 다시 사용한다.

## 3. 환경광의 우선순위

조명 패스(`lightingPS`)는 아래 순서로 **하나만** 선택한다.

1. 대표 Sky Atmosphere의 유효한 수동 `IrradianceMap`·`PrefilteredMap`. 한 맵만 지정하면 두 슬롯에서 해당 맵을 사용한다.
2. **동적 하늘 IBL**. DX12 주 씬의 대표 하늘에서 `EnableDynamicSkyIBL`를 켜면 사용한다. 유효한 수동 맵이 있으면 1번이 우선한다.
3. Sky Light (반구 보간)
4. Sky Atmosphere의 `ZenithColor` × `SkyIntensity` (지면은 천정색의 25%)

- `IBLIntensity`는 환경광 경로에 공통으로 곱한다. Sky Light만 써도 Sky Atmosphere의 값이 적용된다.
- IBL 맵이 있으면 Sky Light는 환경광에 영향을 주지 않는다.
- 마지막으로 `ShadowAmbientFloor`(최소 0.02)보다 어두운 확산 환경광을 끌어올린다. Sky Light를 0으로 낮춰도 이 값은 남는다.
- 동적 IBL은 야간 하늘과 활성 볼류메트릭 구름을 포함한 하늘을 톤매핑 전 HDR로 캡처한다. 태양 고도 +4°~−16° 사이에는 태양 쪽 지평선의 따뜻한 황혼광과 상공의 청보라색을 공용 HDR 계산에 합성한다. 구름에도 같은 황혼 환경광을 적용한다. 태양 고도가 −3°에서 −12°로 내려가면 야간 복사휘도와 지정된 달의 구름 산란광이 점차 커진다. 설정된 달 궤도의 방향에 위상 원반과 후광을 같은 야간 전환으로 합성한다. 기본 궤도와 위상은 태양 맞은편의 보름달이다. 후광은 저해상도 반사 큐브맵에서도 달의 방향을 읽을 수 있도록 원반보다 넓게 잡았다. 달은 하늘 HDR과 IBL에 기여하며, 원반과 후광은 구름에 가려진다. 구름 캡처에는 화면의 구름 레이어를 사용하며, 대기 산란에 드리우는 구름 그림자는 화면에서만 계산한다.
- 태양이 고정되어도 구름 설정 변경이나 바람·모핑에 따라 IBL을 갱신한다. 구름 애니메이션만 변하면 캡처 시작 사이에 최소 1초를 둔다. 여섯 면은 같은 설정과 시각을 사용한다. 첫 완료 전에는 기존 Sky Light/천정색을 사용하며, 재캡처 중에는 마지막 완성 맵을 유지한다.
- 갱신 임계값은 기본 1°다. 태양 방향 외에 태양색·강도·크기, 하늘 강도 또는 지면색이 바뀌면 갱신한다. 캡처 상태는 씬이 소유하므로 Viewport를 추가해도 씬당 캡처 횟수는 그대로다.

## 4. 변수 표

상태: **사용** 화면에 반영, **조건부** 특정 조건에서만 반영, **미사용** 현재 셰이더·코드에서 결과에 영향 없음.

### 4.1 Directional Light (`LightComponent`)

| 변수 | 상태 | 쓰임 |
| --- | --- | --- |
| `Color`, `Intensity` | 사용 | 직접광. `AutoSyncDirectionalLight`면 대표 태양의 값을 하늘·구름에도 사용 |
| `AtmosphereRole` | 조건부 | 방향광을 자동 선택·태양·달·대기 역할 없음으로 지정 |
| 트랜스폼 회전 | 사용 | 직접광·그림자 방향. 동기화 중에는 Sky Atmosphere가 덮어씀 |
| `Flags.CastShadows` | 사용 | 섀도맵과 레이트레이싱 그림자의 전제 |
| `ShadowStrength`, `ShadowBias`, `ShadowSlopeBias`, `ShadowNormalBias` | 사용 | 그림자 농도와 바이어스 |
| `ShadowMaxDistance`, `CascadeSplitLambda` | 사용 | 캐스케이드 범위(20~500m)와 분할. 시작 거리는 0.1m 고정이며 카메라 Near와 무관 |
| `RaytracedShadow` | 조건부 | Directional·Spot·Point. 뷰마다 최대 4개이며 프로젝트·그래픽·뷰포트 설정이 덮어쓸 수 있음 |
| `ShadowRange` | 조건부 | 카메라가 없을 때의 대체 범위. 유효성 검사에는 항상 사용 |
| `GroundColor`, `IndirectIntensity`, `Range`, 감쇠, 스포트 각도 | 미사용 | 다른 광원 종류용 |

### 4.2 Sky Light (`LightComponent`, `LightType = Sky`)

| 변수 | 상태 | 쓰임 |
| --- | --- | --- |
| `Color` | 사용 | 위쪽 환경광 색 |
| `GroundColor` (아래쪽 환경광 색상) | 사용 | 아래쪽 환경광 색 (GPU에서는 감쇠 계수 자리에 저장) |
| `Intensity` × `IndirectIntensity` | 사용 | 환경광 강도 (`IndirectIntensity`는 `Range` 자리에 저장) |
| `Flags.AffectDiffuse/AffectSpecular` | 사용 | 확산·반사 환경광 구분 |
| 트랜스폼 회전 | 사용 | **엔티티의 위(+Y)를 하늘 쪽**으로 사용. 회전하지 않으면 월드 위쪽이며, Yaw는 영향이 없고 기울이면 반구도 기운다 |
| 그림자 관련 변수 | 미사용 | Sky Light는 그림자를 만들지 않음 |

### 4.3 Sky Atmosphere (`SkyAtmosphereComponent`)

| 변수 | 상태 | 쓰임 |
| --- | --- | --- |
| `TimeOfDay`, `Latitude` | 사용 | 태양 방향 |
| `EnableTimeProgression`, `DayCycleDuration` | 조건부 | Gameplay 업데이트에서 대표 하늘의 시간 진행 |
| `AutoSyncDirectionalLight` | 사용 | 2절의 양방향 동기화 |
| `CustomSunColor`, `CustomSunIntensity` | 조건부 | 동기화를 끄거나 Directional Light가 없을 때 |
| `SunSize` | 사용 | 태양 원반 크기 |
| `MoonOrbitOffsetHours`, `MoonOrbitTilt` | 사용 | 하늘 시계에 더하는 시간 오프셋과 태양 궤도 기울기에 더하는 각도. 기본 12시간, 0도 |
| `MoonPhase` | 사용 | 0/1 삭, 0.25 상현, 0.5 보름, 0.75 하현. 인스펙터에서 지정하는 값 |
| `MoonAngularRadius`, `MoonDiscIntensity` | 사용 | 달 원반 각반경(도)과 HDR 밝기 |
| `MoonHaloRadius`, `MoonHaloIntensity` | 사용 | 후광 각반경(도)과 HDR 밝기. 달 직접광 기본 강도는 Moon 역할 Directional Light의 `Intensity`에서 지정 |
| `EnableTransmittanceLut` | 조건부 | DX12 화면 하늘과 IBL에서 대기 투과율 LUT를 공유한다. 끄면 기존 4샘플 적분으로 돌아간다. |
| `EnableMultipleScatteringLut` | 조건부 | 기본값 On. DX12에서 투과율 LUT를 쓰는 화면 하늘과 동적 IBL에 태양광의 2차 이상 대기 산란을 더한다. Off로 바꾸면 단일 산란과 기존 황혼 보정으로 돌아간다. |
| `EnableSkyViewLut` | 조건부 | 기본값 On. DX12에서 투과율 LUT를 켜면 열린 하늘의 산란을 캐시할 수 있다. 태양 원반·지표 방향과 동적 IBL은 기존 적분을 사용한다. |
| `EnableSkyViewLutWithClouds` | 조건부 | 기본값 Off. 별도 구름 패스가 성공한 프레임에는 구름이 켜져 있어도 열린 하늘에 Sky-View LUT를 사용한다. LUT로 평가하는 영역에는 대기 산란에 드리우는 구름 그림자가 생략된다. |
| `EnableAerialPerspective` | 조건부 | 기본값 Off. DX12 원근 카메라에서 투과율 LUT를 켜면 거리별 대기 원근감을 불투명 조명과 물·파도·바다 표면에 합성한다. 전체 하늘과 별도의 거리 LUT이며 전역·국소 안개와 함께 사용할 수 있다. |
| `SkyIntensity` | 사용 | 하늘 밝기, 구름 환경광, 대체 환경광, 대기 원근감의 산란 밝기 |
| `GroundColor` (지표 색상) | 조건부 | 지평선 아래로 지표를 볼 때 |
| `ZenithColor` (대체 환경광 색상) | 조건부 | 하늘에는 미사용. 3절의 대체 환경광(3번)에만 사용 |
| `HorizonColor` (안개 혼합 색상) | 조건부 | 하늘에는 미사용. Fog 색 혼합에만 사용 |
| `HorizonBlend` | 미사용 | 이전 하늘 셰이더(`skyPS`)용. 인스펙터에서 숨기고 저장 값만 유지 |
| 구름 | - | Sky Atmosphere에는 구름 변수가 없다(2026-11-22 Volumetric Cloud로 통일). 이전 문서는 불러올 때 변환한다(4.6절) |
| `IrradianceMap`, `PrefilteredMap`, `BRDFLutMap` | 사용 | IBL. Irradiance가 없으면 Prefiltered로, LUT가 없으면 기본 LUT로 대체 |
| `IBLIntensity` (환경광 강도), `ShadowAmbientFloor` | 사용 | 3절 |

### 4.4 Fog (`FogComponent`)

| 변수 | 상태 | 쓰임 |
| --- | --- | --- |
| `FogType` | 사용 | Linear / Exponential / ExponentialHeight |
| `FogColor`, `AutoSyncAtmosphere` | 사용 | 동기화하면 `FogColor` 35% + `HorizonColor` 65% |
| `FogStartDistance`, `FogMaxOpacity` | 사용 | 모든 종류 |
| `FogEndDistance` | 조건부 | Linear만 |
| `FogDensity` | 조건부 | Exponential 계열만 |
| `FogHeight`, `FogHeightFalloff` | 조건부 | ExponentialHeight만 |

Fog는 **G-Buffer에 그린 불투명 면에만** 적용된다. 하늘, 구름, 반투명, 파티클, Unlit에는 적용되지 않는다.

DX12 Deferred의 별도 후처리인 `Volumetric Atmosphere`는 G-Buffer 거리와 방향광 캐스케이드 그림자를 읽어 포그와 갓레이를 HDR 장면에 합성한다. 화면 안 태양의 렌즈 플레어도 함께 설정한다. 포그와 플레어는 강도를 각각 0으로 끌 수 있다. [구현 계획과 검증 기준](../Rendering/AtmosphereAndLensEffectsPlan.md)

### 4.5 Volumetric Cloud (`VolumetricCloudComponent`)

| 변수 | 상태 | 쓰임 |
| --- | --- | --- |
| `LayerBottomAltitude`, `LayerHeight` | 사용 | 구름층 고도와 두께(m). 월드 Y=0이 지표 |
| `CloudCoverage`, `CloudDensity` | 사용 | 구름 양과 농도 |
| `WeatherMapSize`, `ShapeNoiseSize`, `DetailNoiseSize` | 사용 | 노이즈 크기(m). 역수로 변환 |
| `WeatherMapClearThreshold` | 사용 | 0에서는 날씨맵 마스크를 끈다. 양수에서는 날씨맵 R이 임계값 이하인 영역의 구름 밀도를 0으로 만들고, 임계값 위 0.08 범위에서 부드럽게 전환한다. 화면과 IBL, 지면 구름 그림자에서 공유한다. |
| `DetailErosionStrength` | 사용 | 구름 가장자리를 깎는 디테일 침식의 배율. 1은 기존 강도, 0은 침식 샘플 생략 |
| `VerticalShapeStrength` | 사용 | 구름층 안에서 밀도가 약한 곳의 밑면은 높이고 윗면은 낮춘다. 짙은 곳은 밑면이 낮게 유지되고 윗면이 솟는다. 기본값 0. |
| `AmbientOcclusionStrength` | 사용 | 기존 밀도 샘플로 내부 차광을 근사해 화면·IBL의 앰비언트 산란을 줄인다. 기본값 0. |
| `SunTransmittanceMaxSteps` | 사용 | 화면·IBL의 태양 방향 구름 투과율 계산에 쓰는 샘플 수 상한. 범위 4~8, 기본값 4. 실제 샘플 수는 광로 길이에 따라 선택한다. |
| `ViewRaySampleMultiplier` | 사용 | 화면·IBL의 시선 방향 구름 레이마칭. 1은 기존 방식이며, 2는 샘플 수를 두 배로 늘리고 빈 구간에서도 일정한 간격을 유지한다. 디테일 필터 기준은 기본 샘플 간격을 사용한다. |
| `CloudRenderPassMode` | 조건부 | 0은 하늘 픽셀에서 바로 계산하는 기존 방식이며 기본값이다. 1은 화면과 같은 크기의 구름 타깃, 2는 가로·세로 절반 크기의 타깃을 사용한다. DX12 원근 뷰의 일반 화면에 적용한다. |
| `EnableCloudTemporalReconstruction` | 조건부 | 기본값 Off. 구름 패스 2에서 구름 거리와 바람으로 이전 산란광을 재투영한다. 거리나 불투명도가 맞지 않는 샘플은 제외한다. |
| `EnableCloudSunCache` | 조건부 | 기본값 Off. 구름 패스 2, 구름 진단 0에서 태양 방향 누적 광학 깊이를 뷰별 캐시로 평가한다. 생성 실패 또는 범위 밖은 기존 광원 적분, 가장자리는 두 결과를 혼합한다. |
| `MultipleScatteringSoftness` | 사용 | 구름 내부에서 다중 산란으로 근사하는 태양광의 감쇠를 줄인다. 0은 기존 투과율, 1은 해당 항의 광학 깊이를 절반으로 줄인 투과율이다. 화면·IBL에 적용하며 추가 레이 샘플은 사용하지 않는다. |
| `SunShadowConeAngle` | 사용 | 구름 자체 조명에서 태양 방향 밀도 샘플을 배치하는 원뿔 반각(0~3°). 0은 직선이며 번짐 반경은 최대 300m다. 화면·IBL에 적용한다. |
| `CloudDebugView` | 사용 | 화면 하늘의 진단 표시. 0은 일반 화면, 1은 불투명도, 2는 불투명도로 가중한 투과율, 3은 균등한 직선 128샘플을 사용하는 기준 투과율이다. 4는 3과 같은 태양 방향 샘플을 쓰고 시선 샘플만 두 배로 늘린다. |
| `WindDirection`, `WindSpeed`, `MorphSpeed` | 사용 | 이동과 형태 변화 |
| `CloudAlbedo`, `ExtinctionFactor`, `PowderExtinction` | 사용 | 음영 |
| `TracingMaxDistance` | 조건부 | 구름층 진입점부터 추적할 거리다. 추적 길이는 최대 25km이고 카메라 기준 30km에서 종료한다 |

구름은 하늘 셰이더 안에서 그려지므로 하늘 메시가 없으면 보이지 않는다.

기본 밀도는 지역별 커버리지에 따라 낮은 형상 노이즈를 제거하고, 밀도가 낮은 경계는 부드럽게 감쇠한다. 웨더 맵이 정한 구름 꼭대기는 상한으로 사용한다. 기존 3D 형상 노이즈 값에 따라 꼭대기 높이의 50~75%에서 윗면의 밀도 감쇠가 시작되므로, 짙은 봉우리는 약한 부분보다 높은 곳까지 밀도를 유지한다. 시선과 태양광 투과가 밀도식을 공유하므로 덩어리 사이의 빈 공간과 내부 음영이 함께 달라진다.

형태 비교는 Sponza의 커버리지 0.45, 밀도 0.8, 기본 형상 노이즈 1500m를 기준으로 한다. 같은 노출·태양 방향·해상도에서 정면광과 역광의 틈과 윤곽을 비교하고, 바람을 복원한 뒤 지평선 시점에서 깜빡임과 GPU 패스 시간을 확인한다.

시선 레이마칭에서 디테일 침식은 카메라 거리 12~20km와 샘플 간격이 디테일 타일 크기의 0.5~1배인 구간에서 각각 줄인다. 침식 가중치가 0이면 해당 텍스처 샘플을 건너뛴다. 구름 밀도는 개별 샘플의 카메라 거리 20~30km에서 줄인다. 대기 산란에 드리우는 구름 그림자도 대기 샘플의 카메라 거리 20~30km에서 같은 곡선으로 줄이고, 30km 이후에는 추가 태양광 마칭을 생략한다. 구름 자체를 비추는 태양광 투과 계산은 유지한다.

### 4.6 인스펙터 표시와 이전 데이터

| 대상 | 표시 조건 |
| --- | --- |
| 광원 `Range`, 감쇠 | Point·Spot. 감쇠 계수는 계수 방식일 때만 |
| 광원 `ShadowStrength` | Sky가 아니고 `CastShadows`가 켜졌을 때 |
| 광원 `ShadowBias`, `ShadowSlopeBias`, `ShadowNormalBias` | Directional·Spot이고 `CastShadows`가 켜졌을 때. Point 그림자 셰이더는 고정 바이어스를 쓴다 |
| 광원 `RaytracedShadow` | Sky가 아니고 `CastShadows`가 켜졌을 때 |
| 광원 `ShadowRange`, `ShadowMaxDistance`, `CascadeSplitLambda` | Directional이고 `CastShadows`가 켜졌을 때 |
| 광원 `GroundColor`, `IndirectIntensity` | Sky |
| 광원 `LightingLayerMask`, 플래그 `UseInForwardRendering`·`Volumetric` | 숨김. 읽는 코드가 없음 |
| Sky Atmosphere `CustomSunColor`, `CustomSunIntensity` | `AutoSyncDirectionalLight`가 꺼졌을 때. 동기화 중이지만 Directional Light가 없으면 이 값이 쓰인다 |
| Sky Atmosphere `DayCycleDuration` | `EnableTimeProgression` |
| Fog `FogDensity` / `FogEndDistance` / `FogHeight`·`FogHeightFalloff` | Linear가 아닐 때 / Linear / ExponentialHeight |

`Flags`의 `CastShadows`는 Sky Light에도 표시되지만 효과가 없다. 항목별 조건부 표시는 지원하지 않는다.

이전 씬·프리팹의 Sky Atmosphere 구름 값은 불러올 때 `SceneArchive`가 옮긴다. 활성 Volumetric Cloud가 없고 첫 활성 Sky Atmosphere의 `EnableClouds`가 켜져 있으면 같은 엔티티에 Volumetric Cloud를 붙인다(`CloudSpeed`는 ×100). 다른 구름 값은 기존 렌더러의 기본값과 같다. 노이즈 배율은 이전에 반올림한 상수(0.00067, 0.0067)를 썼으므로 무늬가 약 0.5% 다를 수 있다. 저장하기 전에는 파일이 바뀌지 않는다.

## 5. GPU로 전달되는 값

| 버퍼 | 슬롯 | 내용 | 쓰는 셰이더 |
| --- | --- | --- | --- |
| `SkyAtmosphereData` (256B) | `b1, space3` Forward | 태양, 하늘 색, 구름 | `atmosphereSkyPS` |
| `FogData` (48B) | `b0, space3` Lighting | Fog | `lightingPS` |
| `LightingPassData` (544B) | `b1, space3` Lighting | 그림자, 구름, 태양 방향, 환경광 | `lightingPS` |
| 광원 버퍼 | `t6, space3` Lighting | Directional·Sky Light 포함 전체 광원 | `lightingPS` |

- `SkyAtmosphereData`의 앞쪽 `CloudCoverage`~`EnableClouds`(32바이트)는 채우지 않는 이전 필드다. 실제 값은 뒤의 `Cloud`에 있다.
- 태양 강도의 배율이 경로마다 다르다. 표면은 1배, 하늘은 ×20, 구름은 ×24다.
- 에디터 카메라의 Near·Far는 하늘과 구름에 영향을 주지 않는다. 하늘은 깊이를 최댓값에 고정하고 구름은 광선으로 계산한다.

## 6. 발견한 문제

실행 재현은 하지 않았다. 코드 경로로 확인했다.

| 번호 | 등급 | 문제 | 위치와 영향 |
| --- | --- | --- | --- |
| 1 | 높음 | 하늘이 자체 ACES 톤매핑을 하고 후처리 톤매핑을 한 번 더 거침 | `atmosphereSkyPS` 끝부분. 후처리 톤매핑이 켜진 씬에서 하늘의 밝기·대비가 물체와 다른 기준으로 처리되고 HDR 값이 잘려 Bloom에도 영향 |
| 2 | 수정함 (2026-11-22) | Sky Light의 반구 '위쪽'이 엔티티 전방(+Z)이던 문제 | `LightSystem`이 Sky Light에 엔티티의 위를 넘긴다. Scene View의 방향 표시도 하늘에서 내려오는 쪽으로 바꿨다. 셰이더는 그대로다 |
| 3 | E1 코드 반영 | 자동 동기화 시 대표 하늘과 태양 방향을 공유 | Editor·PIE·Client 실환경 확인 대기 |
| 4 | 보통 | Sky Atmosphere가 둘 이상일 때 선택 규칙이 다름 | 하늘·Fog는 첫 항목, 환경광은 IBL 맵이 있는 항목을 찾을 때까지 순회하므로 맵이 없으면 **마지막** 항목의 `IBLIntensity`·`ShadowAmbientFloor`를 사용. 현재 Sponza에 두 개가 있음 |
| 5 | E3 코드 반영 | 지면 구름 그림자를 씬 태양의 직접광에 합성 | 구름 컴포넌트의 `CastCloudShadows`로 활성화한다. 광원 버퍼의 씬 태양 인덱스만 비교하며 화면과 GPU 비용은 검증 대기 |
| 6 | 보통 | Fog 색이 하늘과 맞지 않음 | 실제 하늘 색이 아니라 고정 `HorizonColor`를 섞음. 시간이 바뀌어도 그대로이고 하늘에는 Fog가 없어 지평선에서 경계가 보일 수 있음 |
| 7 | 보통 | 해가 진 뒤에도 Directional Light 강도가 그대로 | 동기화는 회전만 바꿈. 광원이 지면 아래에서 비춤 |
| 8 | 수정함 (2026-11-22) | 캐스케이드가 첫 Geometry 카메라 하나만 기준 | 그림자 패스와 조명 패스가 자기 뷰의 카메라로 캐스케이드를 만든다. 카메라를 옮길 때 가장자리가 떨리지 않게 하던 텍셀 맞춤이 효과가 없던 문제도 고쳤다. 바운딩 구보다 태양 쪽에 있는 캐스터는 잘릴 수 있다 |
| 9 | 보통 | Sky Atmosphere·Fog·Cloud가 엔티티의 활성·숨김 상태를 확인하지 않음 | 컴포넌트 활성만 검사. 광원은 계층 활성 상태를 검사 |
| 10 | 수정 | 태양 방향 계산 공유 | `SkyAtmosphereComponent::GetSunDirection()` |
| 11 | 수정함 (2026-11-22) | 이름·편집 항목 혼동 | 표시 이름을 실제 쓰임에 맞추고, 광원 종류와 `CastShadows`에 따라 관련 없는 항목을 숨긴다. `HorizonBlend`도 숨긴다 |
| 12 | 수정함 (2026-11-22) | 구름 값이 두 컴포넌트에 중복 | Volumetric Cloud로 통일하고 이전 문서를 변환한다 (4.6절) |
| 13 | E1 코드 반영 | 환경 시간 진행과 광원 동기화를 Engine으로 이동 | `LightSystem`과 `ResolveSceneEnvironment` |
| 14 | 수정함 (2026-11-22) | Volumetric Cloud를 추가해도 구름이 보이지 않음 | 시작 시 로드한 하늘 재질의 키는 `Engine://Material/SkyMaterial.bammat.json`인데 GameModule은 `Resources/...` 키로 찾아 텍스처를 연결하지 못했다. 구름 텍스처도 같은 이유로 실행할 때마다 다시 만들었다 |

## 7. 현재 구조에서의 권장 설정

1. Sky Atmosphere는 씬에 **하나만** 두고 `SkyMaterial`을 쓰는 구(하늘 메시)와 같은 엔티티에 둔다.
2. Directional Light는 하나만 켜고 `AutoSyncDirectionalLight`를 유지한다. 방향은 `TimeOfDay`로, 색과 강도는 광원에서 조절한다.
3. 환경광은 IBL 맵과 Sky Light 중 하나만 쓴다. 둘 다 두면 Sky Light는 무시된다.
4. Sky Light는 보통 회전하지 않는다. 하늘 쪽을 기울여야 할 때만 회전한다.
5. 구름은 Volumetric Cloud에서만 설정한다. Sky Atmosphere만 추가하면 구름이 없다.
6. Fog는 `HorizonColor`를 화면의 지평선 색에 맞춘다.

## 8. 수정 순서 제안

1. **화면이 바뀌지 않는 정리:** 10, 5의 사용하지 않는 계산 제거 (11, 12는 수정함)
2. **규칙 통일:** 4, 9, 3 (태양 방향의 출처를 하나로)
3. **화면이 바뀌는 수정:** 1 → 6 → 7 (2는 수정함). 항목마다 기준 화면을 비교한다.
4. **기능 연결과 이전:** 5의 구름 그림자, 13의 엔진 이전

구름 진단 보기의 추가 값은 5(행성 차폐 가시성), 6(행성 차폐를 제외한 구름 투과율)이다. 3·4·6의 기준 광원 적분은 각 연속 구름층 구간당 128샘플이다. 두 구간에서는 총 광원 샘플 수가 증가한다.


## 9. 태양이 비활성일 때의 증상과 Probe GI 의존 (2026-12-20 Sponza 점검)

근거: `SceneEnvironment.cpp`(`ResolveSceneEnvironment` 태양 후보 선택), `LightSystem.cpp`(동기화), `DeferredSceneLighting.cpp`(`m_AmbientSource` 선택), `DeferredSceneRenderer.cpp`(`useProbeGI`)의 정적 확인과 MCP 실측(`04_SponzaGIAndVSM`).

### 9.1 태양 후보 조건

- 태양은 **컴포넌트 Enable과 엔티티 Flag(계층 활성)가 모두 켜진** Directional Light 중에서 고른다(`IsEnvironmentEntityActive`). 대기 역할 `Sun`을 먼저 찾고, 없으면 `Automatic` 중 첫 후보를 쓴다.
- 후보가 없으면 하늘은 `CustomSunColor`·`CustomSunIntensity`로 **정상처럼 그려지지만** 직접광과 그림자는 0이다. 화면에서는 "해가 떠 있는데 어둡다"로 보인다.

### 9.2 Directional Light → 하늘 밝기

| 설정 | 하늘·구름·동적 IBL의 태양 색 | 하늘·구름·동적 IBL의 태양 세기 |
| --- | --- | --- |
| `AutoSyncDirectionalLight` 켬 + `SkyFollowsSunIntensity` 켬 | 광원 `Color` | 광원 `Intensity` |
| `AutoSyncDirectionalLight` 켬 + `SkyFollowsSunIntensity` 끔 | 광원 `Color` | `CustomSunIntensity` |
| 동기화 끔, 또는 활성 태양 없음 | `CustomSunColor` | `CustomSunIntensity` |

- 동기화 중에는 Directional Light의 Transform 회전이 무시되고 `TimeOfDay`·`Latitude`의 방향을 쓴다.
- `SkyRadianceScale`은 하늘과 동적 IBL의 밝기만 바꾸며 표면 직접광에는 영향이 없다.

### 9.3 환경광과 Probe GI

- 환경광은 3절 순서대로 하나만 쓴다. 동적 하늘 IBL이 켜진 씬(현재 Sponza)에서는 Sky Light가 있어도 환경광에 반영되지 않는다.
- Probe GI는 씬에 활성 `ProbeGIVolumeComponent`가 있고 카메라가 그 볼륨 안에 있어야 켜진다. 렌더 설정의 `probeGI: on`만으로는 켜지지 않으며 실제 상태는 `probeGIActive`로 확인한다.
- Probe GI는 직접광과 환경광이 표면에서 튕긴 빛을 모으므로, **태양이 비활성이면 GI를 켜도 밝기 변화가 거의 없다.** 2026-12-20 Sponza에서 볼륨을 추가해도 효과가 없던 원인이 Directional Light의 Flag 꺼짐이었다.

### 9.4 점검 순서

1. Directional Light 하나를 `AtmosphereRole = Sun`으로 두고 Enable과 Flag를 켠다.
2. Sky Atmosphere의 `AutoSyncDirectionalLight`를 유지하고 방향은 `TimeOfDay`로 조절한다.
3. 환경광은 동적 하늘 IBL 또는 Sky Light 중 하나만 쓴다.
4. 실내 씬은 `ProbeGIVolumeComponent`로 공간을 덮고 MCP `get_viewport_render_settings`의 `probeGIActive`를 확인한다.

### 9.5 개선 후보 (미구현)

- `AutoSyncDirectionalLight`가 켜졌는데 활성 태양이 없으면 Inspector 또는 로그로 경고한다.
- IBL 때문에 무시되는 Sky Light를 Inspector에 표시한다.
