# 터레인 물·수면·유체 통합 계획

- 작성일: 2026-12-08
- 상태: W0·W1·W2·W3·W4 구현 (빌드·실환경 확인 및 품질 피드백 수렴), 볼륨·3D 유체 트랙 VW0~VW5 설계 추가(구현 대기). **VW4·VW5는 보류(2026-12-14, [WorldEnvironmentQualityPlan.md](WorldEnvironmentQualityPlan.md)).** 물 품질은 노멀 필터링과 `WaterField` 기반 해안 처리를 먼저 한다
- 상위 진입점: [DevelopmentPriorities.md](../Roadmap/DevelopmentPriorities.md)
- 연관 문서:
  - [LandscapeRestructurePlan.md](LandscapeRestructurePlan.md) (구조 트랙 R0~R6 완료, 렌더 트랙 V0~V3 대기)
  - [EnvironmentAndFoliageAdvancementPlan.md](EnvironmentAndFoliageAdvancementPlan.md) (Phase E4 Wetness/Puddle, Phase E5 Ocean·River·Water·부력)
  - [TerrainLandscapeAdvancementPlan.md](TerrainLandscapeAdvancementPlan.md) (L3-1/L3-2 스플라인 변형·페인팅, L5-1 식생, L6-2 바이옴 자동 스플랫)
  - [Shader/BINDING_LAYOUT.md](../../Shader/BINDING_LAYOUT.md)

---

## 1. 목적 및 배경

BamEngine에는 현재 물과 관련된 요소가 여러 모듈에 분산되어 있다.

- **지형 속성**: `TerrainComponent`의 `ETerrainAttribute::Water` (게임플레이/내비게이션용 물가·얕은 물)
- **지형 셰이더**: `terrainPuddles.hlsli` (`SurfaceWetness` 기반 오목 지형 웅덩이 PBR 보정)
- **독립 수면 셰이더**: `waterPS.hlsl`, `oceanPS.hlsl` (굴절, 깊이 페이드, 거품, `WaterLightingData`)
- **물리·수중**: `WaterSurface.h`(Gerstner 파도), `BuoyancySystem`(부력), `UnderwaterVolumeComponent`(수중 산란)
- **스플라인**: `Engine/Source/Spline/` (`SplineComponent`, `SplineMeshComponent`, `SplineMeshDeformer`) 및 `TerrainSplineDeformer`

이 문서는 상용 엔진의 4계층 물/유체 아키텍처를 BamEngine에 맞게 도입하여,
1) **브러시 기반 젖음/웅덩이**, 2) **브러시 기반 타일 수면**, 3) **스플라인/볼륨 수체(강·호수·바다)**, 4) **선택적 2D 유체 시뮬레이션**을 단계적으로 구축하고, `LandscapeRestructurePlan.md`의 **렌더 트랙(V0~V3)**과 충돌하지 않는 경계를 확정한다.

---

## 2. 핵심 아키텍처 결정: 지형 vs 수면 경계 (V0~V3 선행 조건)

| 구분 | 지형 패스 내부 (G-Buffer / V1~V3 대상) | 지형 외부 수면 패스 (ForwardTransparent / OIT) |
| :--- | :--- | :--- |
| **대상 표현** | 표면 습윤(Wetness), 물가 젖은 띠, 얕은 웅덩이 마스크 | 연못·논·강·호수·바다의 실제 수면, 굴절, 수심 흡수, 파도, 흐름 |
| **V1~V2 영향** | 젖음/웅덩이는 전역/청크 분기 또는 텍스처 보정으로 처리 (8레이어 스플랫 슬롯을 잠식하지 않음) | 지형 레이어 마스크와 무관 |
| **V3 (VT) 영향** | 정적 알베도 어두워짐·거칠기 저하는 VT에 베이킹 가능. 시간 기반 빗방울 리플은 근거리 동적 오버레이로만 적용 | VT 캐시 대상에서 완전히 제외됨 |
| **지형 연동** | `ETerrainAttribute::Water` 및 높이맵 공유 | 수면 패스/물리가 지형 높이맵을 읽어 수심(`WaterY - TerrainY`) 및 해안 거품 계산 |

---

## 3. 4계층 구조 설계

### W1. 표면 습윤 & 웅덩이 레이어 (지형 내부)
- **목적**: 수면 메시 없이 지형 표면의 젖음과 얕은 웅덩이를 표현한다.
- **기반**: 기존 `terrainPuddles.hlsli` 및 `SurfaceWetnessComponent`.
- **확장 사항**:
  - 자동 오목 지형 탐지(`basinDepth`) 외에, **브러시로 칠하는 젖음/웅덩이 마스크** 또는 **수면 높이 인접 시 자동 물가 젖음 띠(Shoreline Wetness)** 추가.
  - `Phase E4` 후속(웅덩이 가장자리·반사 디테일, 파도 물보라 국소 젖음)과 통합한다.
  - `V3` 원거리 VT 캐시 도입 시, 정적 젖음 보정은 VT에 포함하고 시간(`commonData.Time`)에 의존하는 잔물결 노멀은 근거리 패스/오버레이로 분리한다.

### W2. 타일 수면 높이맵 (브러시 기반 연못·고인 물)
- **목적**: 스플라인 없이 아티스트가 브러시로 연못·웅덩이·계단식 수면을 직접 그린다.
- **데이터 저장**:
  - `TerrainDataFile` v3 확장(또는 별도 선택 버퍼): 타일 해상도(`Resolution + 1`)에 맞춘 `WaterHeights` (`float` 또는 `uint16` + 유효 플래그). 수면이 없는 타일은 버퍼 크기를 0으로 유지해 메모리 낭비를 방지한다.
- **멀티 타일 편집**:
  - `R2`에서 구축한 `PaintContext` 수집·분배 패턴을 그대로 재사용하여, 타일 경계에 걸친 수면 높이 브러시 및 심 동기화(`SyncTileEdgeSeam` 계열)를 동일하게 적용한다.
- **속성 동기화**:
  - `WaterHeight > TerrainHeight` 영역을 `ETerrainAttribute::Water`와 동기화해 `L5-1` 식생 자동 제외 및 내비게이션 비용과 연동한다.
- **렌더링**:
  - 청크 단위로 `WaterHeight > TerrainHeight`인 영역이 존재할 때만 수면 그리드 메시를 생성/유지한다.
  - 기존 `waterPS.hlsl` 패스로 렌더링하되, 수심이 얕은 경계(예: 0~0.05m)는 알파 페이드로 지형과 부드럽게 잇는다.

### W3. 스플라인/볼륨 수체 (Water Body: 강·호수·바다)
- **목적**: 방향성 있는 흐름(강)과 넓은 파도 수면(호수·바다)을 표현하고, 지형과 자동 동기화한다. (`Phase E5` 재수립 항목과 통합)
- **수체 유형**:
  - **River (스플라인)**: `SplineComponent` 경로와 폭을 따라 수면 리본 메시 생성. 스플라인 접선(Tangent)을 정점/텍스처 **Flow Vector**로 저장해 `waterPS`에서 Flow Mapping 수행.
  - **Lake / Ocean (영역/무한 평면)**: `WaterSurface.h`(Gerstner 파도) + `oceanPS.hlsl` + `UnderwaterVolumeComponent` 연동.
- **비파괴 지형 연동 (L3-1/L3-2 · R5-2 연계)**:
  - Water Body 배치/수정 시 기존 `TerrainSplineDeformer` 및 편집 레이어(`R5-2`)를 통해 지형 높이를 강바닥/호수 바닥으로 자동 조각(Carving)하고, 물가 경계에 지정된 레이어(모래/자갈)와 `ETerrainAttribute::Water`를 자동 페인팅한다.

### W4. 로컬 2D 유체 시뮬레이션 (Shallow Water Equations, 후속 확장)
- **목적**: 지형 경사를 따라 흘러내리는 물, 실시간 물길 변경, 캐릭터/보트 이동에 따른 물결(Wake)을 표현한다.
- **구현 방식**:
  - 월드 전체가 아닌 **카메라/플레이어 중심 활성 윈도우(예: 128×128m 클립맵 텍스처)**에서만 GPU Compute Shader로 2D 천수 방정식(수심 $h$, 유속 $u, v$)을 갱신한다.
  - 지형 Heightfield를 바닥 경계 조건으로 입력받고, 결과 `Depth + Velocity` 텍스처를 W2/W3 수면 셰이더와 부력 시스템에 공급한다.
  - 활성 윈도우 밖은 W2/W3의 정적 수면 높이 및 Flow Map으로 블렌딩해 전환한다.

---

## 4. 통합 질의 계층 (`WaterQuery`)

현재 `BuoyancySystem`은 `WaterSurface::SampleOcean`을 통해 단일 수면 높이(`waterLevel`)만 조회한다. W1~W4가 공존하려면 물리·렌더·게임플레이가 공유하는 질의 경로가 필요하다.

- **조회 결과 구조 (예시)**: `WaterHeight`, `TerrainHeight`, `Depth`, `FlowVelocity`, `SurfaceNormal`, `IsInWater`
- **소비처**:
  1. `BuoyancySystem`: 수면 높이 + 유속(강물 떠내려감) 반영
  2. `UnderwaterVolume` 판정: 카메라 위치의 `WaterHeight > CameraPos.y` 확인
  3. 게임플레이/내비게이션: 수심 임계값에 따라 `ETerrainAttribute::Water`(얕은 물 감속) vs 수영/익사 상태 분기

---

## 5. 기존 계획과의 연계 매핑

| 기존 계획 / 기능 | 연결 단계 | 통합 방식 |
| :--- | :--- | :--- |
| `LandscapeRestructurePlan` **V0~V3** | **W0**, **W1** | `W0`에서 수면을 지형 밖으로 확정해 `V1~V3` 충돌 방지. `W1` 정적 젖음만 `V3` VT에 굽고 리플은 동적 분리 |
| `Environment` **E4 후속** (웅덩이·국소 젖음) | **W1** | `terrainPuddles.hlsli` 확장으로 물가 젖은 띠, 브러시 웅덩이, 파도 물보라 국소 젖음 통합 |
| `LandscapeRestructurePlan` **R2** (`PaintContext`·심 동기화) | **W2** | 멀티 타일 수면 높이 브러시 및 타일 경계 수면 심 동기화에 `R2` 패턴 재사용 |
| `Terrain` **L5-1 / L6-2** (`Water` 속성·식생·바이옴) | **W2 / W3** | `WaterHeight > TerrainHeight` 영역과 `ETerrainAttribute::Water` 동기화로 식생 제외 및 내비게이션 연동 |
| `Terrain` **L3-1 / L3-2** (`TerrainSplineDeformer`), **R5-2** | **W3** | 강(River) 스플라인이 기존 `TerrainSplineDeformer`·편집 레이어로 강바닥 조각 및 레이어/속성 자동 페인팅 |
| `Environment` **Phase E5** (Ocean·River·Water·부력) | **W3** | E5의 수역 공통 데이터, River 배치·흐름, Ocean 해안선, `BuoyancySystem` 검증을 `W3`와 `WaterQuery`로 통합 |

---

## 6. 단계별 실행 순서 및 V 트랙과의 관계

| 단계 | 작업 내용 | 주요 대상 | V 트랙(`V0~V3`)과의 관계 |
| :--- | :--- | :--- | :--- |
| **W0** | 지형-수면 경계 확정 및 수면 셰이더의 지형 Heightfield 기반 수심/해안선 보정 기반 정리 | `waterPS.hlsl`, `oceanPS.hlsl`, `TerrainSystem` | **V0 이전 선행 권장.** 이후 V0~V3와 W1~W2를 독립 병행 가능 |
| **W1** | 브러시 젖음/웅덩이 마스크 및 수면 인접 자동 젖은 띠, VT 호환 분기(`terrainPuddles.hlsli`) | `terrainPuddles.hlsli`, `TerrainEditor` | `V1~V2` 셰이더 변형·`V3` VT 캐시 규칙에 반영 |
| **W2** | `TerrainDataFile` v3 (`WaterHeights`), 수면 브러시 UI/Undo, 청크 수면 메시 생성·심 동기화 | `TerrainDataFile`, `TerrainUtility`, `TerrainSystem`, `TerrainEditor` | V 트랙과 독립(ForwardTransparent 패스) |
| **W3** | `SplineComponent` 기반 River + Lake/Ocean Water Body, 지형 Carving, `WaterQuery` 통합 (`Phase E5` 연계) | `Spline`, `WaterSurface`, `BuoyancySystem`, `TerrainUtility` | V 트랙과 독립 |
| **W4** | 플레이어 중심 클립맵 2D Shallow Water Compute Pass (흐름/물결) | Render Compute, `WaterQuery` | V 트랙 이후 후속 확장 |

---

## 7. 검증 기준 (요약)

- **데이터/회귀 (`TerrainDataCheck`)**: `TerrainDataFile` v2 하위 호환 읽기, v3 수면 높이 왕복 직렬화, 멀티 타일 수면 브러시 경계 연속성.
- **실환경 (`Editor` / `Client.exe`)**:
  - 2×2 멀티 타일 경계에 수면을 칠했을 때 이음새·Z-fighting 없음.
  - 얕은 물가(수심 0 근처)에서 지형 젖은 띠와 수면 알파 페이드가 자연스럽게 이어짐.
  - `BuoyancySystem` 물체가 W2 연못·W3 강/바다 모두에서 수면 높이에 맞게 부유함.
  - `V1~V3` 활성화 후에도 수면 렌더링과 젖은 지면 VT 캐시가 깨지지 않음.

---

## 8. 볼륨 기반 물 표현 & 3D 유체 트랙 (`VW0 ~ VW5`)

2D 수면 시트(삼각형 메시 1장) 방식에서 확인된 **얇은 물막의 Z-fighting·1m 격자 경계 삼각형 찢어짐·단면 부재·깊이 산란 부족** 문제를 해결하고, 폭포·물보라·용기 액체 같은 **3D Volumetric Liquid**까지 확장하기 위한 트랙이다. `V0~V3` 지형 렌더 트랙과는 분리되어 충돌하지 않는다.

실행 순서와 표면·광학 재작성과의 연결은 [WaterRenderingRebuildPlan.md](WaterRenderingRebuildPlan.md)를 따른다(2026-12-15). `VW0`·`VW1`·`VW3`은 R3·R4·R6, `VW2`·`VW4`는 S1·S2에 해당한다.

### 8.1 기법별 역할 분리 (성능 및 규모 기준)

| 구분 | 시뮬레이션 / 데이터 | 렌더링 방식 | 비용 복잡도 | 적합한 용도 |
| :--- | :--- | :--- | :--- | :--- |
| **W2 / W3** | 타일 수면 높이맵 · 스플라인 River/Lake/Ocean | 닫힌 3D 수체 볼륨 (`VW1`) | 정적/준정적 | 넓은 강·호수·바다·연못 |
| **W4 → VW2** | 로컬 2D 천수 방정식 (`ShallowWaterSolver`) | 볼륨 박스 내 Heightfield Raymarching | $O(N^2)$ | 산골짜기 유수, 범람, 보트 물결 |
| **VW4 (신규)** | GPU SPH 파티클 유체 (공간 해싱 Compute) | **Screen-Space Fluid Rendering (SSFR)** — Narrow-Band 깊이 스무딩 + 두께/굴절 | 파티클 수 비례 | 폭포 낙하, 분수, 물보라, 용기 액체 |
| **VW5 (선택)** | 3D FLIP / Grid3D 하이브리드 + 지형/강체 SDF | 3D 밀도/SDF 텍스처 Raymarching 또는 Isosurface | $O(N^3)$ | 근거리 히어로 액체 연출 (D3D12 전용) |

### 8.2 단계별 계획

| 단계 | 작업 내용 | 핵심 기법 및 대상 | 완료 기준 |
| :--- | :--- | :--- | :--- |
| **VW0** | **공통 볼륨 적분 셰이더 분리** | `coastalDioramaVolumePS.hlsl`의 닫힌 수체 볼륨 수식(`BackFace`/`FrontFace`/`ScenePosition` 광선 경로 길이, Beer-Lambert 흡수 + 전방 산란)을 `waterVolume.hlsli`로 모듈화 | 기존 디오라마 수체와 신규 볼륨 수체가 같은 광학 적분 함수를 공유한다 |
| **VW1** | **닫힌 3D 수체 볼륨 (`River`·`Lake`·`Ocean`)** | `WaterBodyComponent` 수면을 지형 바닥까지 내려오는 닫힌 3D 프리즘/스커트 볼륨 메시로 확장해 수면 위·단면·수중 시점을 일체화 | 수면 경계·단면·수중 진입 시 어색한 절단면이나 틈이 없다 |
| **VW2** | **볼륨 유체 레이마칭 (`ShallowWater` 대체)** | `ShallowWaterSolver`가 매 프레임 삼각형 메시를 생성하는 대신 `Depth + TerrainY` 2D 텍스처만 업로드. 유체 영역을 감싸는 단일 3D 볼륨 박스 안에서 `volumetricWaterPS.hlsl`이 바이큐빅/바이리니어 Heightfield Raymarching으로 수면·법선·볼륨 흡수를 계산 | 경사면 유체 외곽에서 1m 격자 톱니·삼각형 아티팩트·Z-fighting이 0%로 사라진다 |
| **VW3** | **수중 볼류메트릭 산란 & 갓레이** | `waterVolume.hlsli` 및 `AtmosphereEffect` 수중 패스에 태양 ShadowMap 기반 8~12스텝 레이마칭을 추가해 물속 빛기둥(God Rays)과 깊이별 부피 산란 구현 | 수면 위·아래에서 태양광 투과 빛기둥과 그림자 영역의 산란 차이가 구분된다 |
| **VW4** | **Volumetric Liquid: GPU SPH + Screen-Space Fluid (SSFR)** | `Engine/Source/VFX/` GPU 파티클 Compute 기반 공간 해싱 SPH 솔버 추가. `RenderGraph`에 **유체 Depth/Thickness 스플래팅 → Narrow-Band Bilateral 스무딩 → 법선 재구성·굴절·두께 흡수 합성** 패스 연결 | 파티클 구 형태가 드러나지 않고 매끄러운 3D 액체 덩어리로 합쳐지며 폭포/물보라를 표현한다 |
| **VW5** | **3D FLIP (Grid3D) + SDF Raymarching (후속 연구)** | 국소 3D 격자(예: `64×64×64`) FLIP 솔버, 지형/강체 SDF 양방향 충돌, 3D 밀도/SDF 볼륨 박스 Raymarching (D3D12 Compute 전용) | 근거리 히어로 액체 컨테이너에서 소용돌이·부피 보존·강체 충돌이 동작한다 |

### 8.3 검증 기준

- **실환경 (`Editor` / `Client.exe`)**:
  - `VW2`: 산기슭 경사면을 따라 흐르는 유체(`ShallowWater`) 외곽에 삼각형 찢어짐이나 Z-fighting 깜빡임이 전혀 없고, 수심이 얇아질수록 볼륨 흡수가 매끄럽게 0으로 수렴하는지 확인
  - `VW1`·`VW3`: 수면 위·단면·카메라 수중 진입 시 볼륨 두께감과 빛기둥 산란이 일관되게 표현되는지 확인
  - `VW4`: SSFR 스무딩 후 배경 지형/오브젝트 경계에서 후광(Halo)이나 깊이 역전 없이 3D 액체 굴절·흡수가 동작하는지 확인
  - 성능: `VW2`·`VW4`·`VW5` 패스별 GPU 시간을 `MetricsPanel`로 계측해 목표 프레임 예산 내 동작 확인
