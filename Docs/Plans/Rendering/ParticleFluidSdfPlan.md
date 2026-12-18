# GPU 입자 유체(PBF) · 파티클 SDF · 폭포 액체 렌더링 설계 (ParticleFluidSdfPlan)

- **작성일**: 2026-12-18 (기준 커밋: `38d7e2a0`)
- **상태**: 완료 (`Phase L1~L5` 구현, 빌드·`ParticleFluidCheck` CTest 및 `NatureValley` 라이브 에디터 MCP 3D SDF/SSFR 실환경 검증 완료)
- **상위 색인**: [Rendering 개발 계획 색인](INDEX.md)
- **연계 문서**:
  - [VolumetricFluidSmokePlan.md](VolumetricFluidSmokePlan.md) (3D GPU 오일러 유체 연기/안개 — `Texture3D` UAV·OBB 레이마칭 선행 기반)
  - [GpuParticleAndMaterialExtensionPlan.md](GpuParticleAndMaterialExtensionPlan.md) (GPU 파티클 인프라)
  - [WaterRenderingRebuildPlan.md](../World/WaterRenderingRebuildPlan.md) (`waterSurface.hlsli` 수면 광학 및 굴절·반사·커스틱)
  - [TerrainWaterPlan.md](../World/TerrainWaterPlan.md) (`ShallowWaterSolver` 2D 수면)

---

## 1. 배경 및 목표

### 1.1 기존 시스템과의 역할 분리

| 시스템 | 표현 방식 | 담당 영역 | 한계 |
| --- | --- | --- | --- |
| `ShallowWaterSolver` (기존) | 2D 높이장(Heightfield) | 강·호수·웅덩이의 평면 수면 흐름 및 물결 | 수직 낙하(폭포), 공중 비산, 3D 겹침 표현 불가 |
| `FluidSmokeVolumeComponent` (기존) | 3D 오일러 격자(Navier-Stokes) | 연기·안개·기체 | 기체 밀도장이라 날카로운 액체 표면·굴절·물방울 분리 불가 |
| **`ParticleFluidVolumeComponent` (신규)** | **라그랑주 입자(GPU PBF) + 암시적 표면(3D SDF / SSFR)** | **폭포, 분수, 바위 충돌 후 사방으로 흩어지는 물줄기, 점액/슬라임 합체·분열** | 입자 수 예산(16K~64K) 내 로컬 영역 집중 배치 |

### 1.2 엔진/클라이언트 경계 및 보존 계약
- 엔진 코어는 범용 **GPU 입자 유체 솔버(PBF)**, **3D SDF / SSFR 액체 표면 렌더링**, **지형·장애물·인터랙터 충돌**, **Whitewater(물보라/거품) 2차 방출 이벤트**까지 제공한다.
- 폭포 배치, 슬라임 분열/합체 게임플레이 규칙, 전투/스킬 액체 효과 등은 **클라이언트(게임 모듈) 및 에셋 책임**으로 분리한다.
- 씬에 활성 `ParticleFluidVolumeComponent`가 없으면 GPU 버퍼/3D 텍스처 할당과 Compute Dispatch를 전혀 수행하지 않는다(비용 0).
- 기존 `GpuParticleSpawnConstants`, `AtmosphereParams`(1,216B), `ShallowWaterSolver` 및 `WaterBodyComponent`에 회귀를 주지 않는다.
- 모든 외력은 `WindComponent.Direction`(`+windDir`) 기준과 일원화한다.

---

## 2. 컴포넌트 및 자원 예산

### 2.1 `ParticleFluidVolumeComponent`
위치 예정: `Engine/Source/Render/Fluid/Public/ParticleFluidVolumeComponent.h` (및 `Engine.csv` 로캘 키 등록)

| 속성 | 타입 / 기본값 | 설명 |
| --- | --- | --- |
| `IsEnabled` | `bool = true` | 컴포넌트 활성화 (`ComponentEnableMember`) |
| `SurfaceMode` | `EParticleFluidSurfaceMode = HybridSSFR` | 렌더링 모드: `DebugSpheres`, `SdfVolume3D`(근경 액체/슬라임), `ScreenSpaceFluid`(폭포/광역 물줄기) |
| `EmitterShape` | `EParticleFluidEmitterShape = Box` | 분출원 형태: `Box`(폭포 상단), `Nozzle`(분수/호스), `Sphere`(액체 덩어리) |
| `MaxParticles` | `uint32 = 32768` | 입자 예산 상한 (`8192`, `16384`, `32768`, `65536`) |
| `BoundsHalfExtents` | `vec3 = (8.0, 10.0, 8.0)` | 시뮬레이션 경계 및 SDF 볼륨 반크기(m) |
| `ParticleRadius` | `f32 = 0.08` | 입자 물리 반경(m) — 커널 반경 $h \approx 2.2 \cdot r$ |
| `RestDensity` | `f32 = 1000.0` | 기준 밀도 $\rho_0$ (비압축성 제약 목표) |
| `Viscosity` | `f32 = 0.04` | XSPH 점성 계수 (`0.01~0.05` 물, `0.2~0.6` 슬라임/용암) |
| `SurfaceTension` | `f32 = 0.002` | 인공 압력($s_{\text{corr}}$) 기반 표면 장력/응집력 |
| `EmissionRate` | `f32 = 4000.0` | 초당 입자 방출량(폭포/분수 순환 스폰) |
| `InitialVelocity` | `vec3 = (0.0, -2.0, 2.0)` | 분출 초기 속도(로컬 m/s) |
| `LiquidColor` | `vec3 = (0.12, 0.42, 0.52)` | Beer-Lambert 흡수/산란 기본 색 |
| `EnableWhitewater` | `bool = true` | 낙차 충격·곡률 기반 물보라(Spray)·거품(Foam) 자동 생성 여부 |
| `EnableTerrainCollision` | `bool = true` | 지형 높이맵·바닥·장애물 충돌 활성화 |
| `EnableInteractors` | `bool = true` | `FoliageInteractorComponent`/강체 물줄기 가르기 연동 |
| `UseSceneWind` | `bool = true` | 씬 `WindComponent` 자동 연동 여부 |

### 2.2 자원 예산 (`32,768` 입자 / 1볼륨 기준)

| 버퍼 / 텍스처 | 포맷 / 구조 | VRAM | 용도 |
| --- | --- | --- | --- |
| `ParticleStateBuffer` | `StructuredBuffer` (`64 B/입자`) | `2.0 MB` | `Pos`, `PredPos`, `Vel`, `Lambda`, `Age/Flags` |
| `SpatialHashBuffers` | `uint` 키·값·`CellStart/End` | `~0.8 MB` | Uniform Spatial Hash Grid ($O(N)$ 이웃 탐색) |
| `SdfVolume3D` (`SdfVolume3D` 모드 전용) | `64³ R16_FLOAT` (1~2장) | `0.5 ~ 1.0 MB` | 입자 Smooth-Min SDF 필드 |
| `SSFR Depth / Thickness` (`SSFR` 모드 전용) | `R32_FLOAT` + `R16_FLOAT` (Half/Full) | `~4 ~ 8 MB` | 화면 공간 깊이 스무딩 + 두께 흡수 |
| **목표 GPU 비용 (`32K` 입자)** | - | - | **PBF 시뮬레이션 ≤ `1.2 ms` / 표면 렌더링 ≤ `0.8 ms`** |

---

## 3. GPU Compute 파이프라인 (6-Pass PBF + 표면 변환)

모든 시뮬레이션 Compute Shader는 `Engine/Resources/Shader/hlsl/`에 배치하며 D3D12 전용으로 실행한다.

### 3.1 PBF 유체 물리 시뮬레이션 (6-Pass)
1. **`pbfPredictCS.hlsl` (스폰 · 외력 · 위치 예측)**
   - 순환 버퍼(Ring Buffer) 방식으로 폭포 상단/노즐에서 신규 입자 스폰.
   - 중력, `WindComponent`(`+windDir`) 외력, `FoliageInteractorComponent` 충격량을 적분해 예측 위치 $\mathbf{p}^* = \mathbf{p} + \Delta t \mathbf{v}$ 계산.
2. **`pbfHashBuildCS.hlsl` & `pbfGridSortCS.hlsl` (공간 해시 구축)**
   - 예측 위치 $\mathbf{p}^*$를 셀 크기 $h$의 3D 해시 셀에 매핑하고 셀별 입자 시작·끝 인덱스(`CellStart`, `CellEnd`) 구축.
3. **`pbfDensityLambdaCS.hlsl` (밀도 및 라그랑주 승수)**
   - 27개 인접 셀 이웃 탐색으로 Poly6 커널 밀도 $\rho_i = \sum_j m_j W(\mathbf{p}_i - \mathbf{p}_j, h)$ 및 제약 조건 $C_i = \rho_i / \rho_0 - 1$의 승수 $\lambda_i$ 계산.
4. **`pbfSolveDeltaPosCS.hlsl` (비압축성 위치 보정 + 충돌, 3~4회 반복)**
   - Spiky 커널 그래디언트 + 표면 장력 항($s_{\text{corr}}$)으로 $\Delta \mathbf{p}_i$를 적용해, 수직 낙하 충돌 시 입자들이 서로 밀어내며 **사방으로 흩어지고(Splash) 경사를 따라 퍼지도록(Spread)** 처리.
   - 지형 높이맵(`Terrain` heightmap), 바닥/박스/구 장애물 SDF, `FoliageInteractorComponent` 충돌 및 마찰·반발 적용.
5. **`pbfFinalizeVelocityCS.hlsl` (속도 갱신 · XSPH 점성 · Vorticity)**
   - $\mathbf{v}_i = (\mathbf{p}^*_i - \mathbf{p}_i) / \Delta t$ 갱신 후 XSPH 점성과 Vorticity Confinement로 자연스러운 물줄기 응집과 말림 유지.
6. **`pbfWhitewaterClassifyCS.hlsl` (물보라 · 거품 생성)**
   - 이웃 간 속도 차(Trapped Air), 수면 곡률(Wave Crest), 바닥 충돌 에너지를 기준으로 Spray/Foam 2차 파티클을 Append 버퍼에 방출(기존 `ParticleSystem` 또는 전용 빌보드 패스로 렌더).

### 3.2 파티클 → 연속 액체 표면 렌더링 (2-Mode 하이브리드)
- **모드 A: `SdfVolume3D` (근경 액체 · 슬라임 합체/분열)**
  - `pbfSplatSdfCS.hlsl`: 입자들을 로컬 `Texture3D` (`R16_FLOAT`)에 `SmoothMin(k)`(또는 메타볼 밀도 → 부호 거리 근사)로 기록.
  - OBB Sphere-Tracing으로 등위면(`sdf = 0`) 적중점과 그래디언트 법선($\nabla \text{SDF}$)을 구하고 `waterSurface.hlsli`의 프레넬·굴절·하늘 IBL 반사·Beer-Lambert 흡수를 적용.
- **모드 B: `ScreenSpaceFluid` (폭포 · 광역 흩어지는 물줄기)**
  - 입자 구(Point Sprite / Billboard)로 `FluidDepth`(`R32_FLOAT`) + `FluidThickness`(`R16_FLOAT`) 렌더.
  - `fluidDepthSmoothCS.hlsl`: Narrow-Range Bilateral Filter(수평/수직 2-Pass)로 입자 경계를 매끄러운 연속 액체 표면으로 융합(배경 깊이 점프 경계는 보존).
  - `fluidSurfaceCompositePS.hlsl`: 스무딩된 깊이에서 화면 공간 법선 복원 + `FluidThickness` 기반 Beer-Lambert 흡수 + `gScene` 굴절 + 프레넬·하늘 IBL 반사 + Whitewater 거품 합성.

---

## 4. 단계별 마일스톤 및 검증 기준 (Phase L1 ~ L5)

| 단계 | 범위 | 주요 산출물 및 검증 기준 |
| --- | --- | --- |
| **Phase L1** | 기반 · 컴포넌트 · 버퍼 스펙 | **완료** (`ParticleFluidVolumeComponent`, `EParticleFluidSurfaceMode/EmitterShape/Budget`, `Engine.csv`, `ParticleFluidCheck` 빌드/CTest 통과) |
| **Phase L2** | GPU Spatial Hash + PBF 물리 솔버 | **완료** (`ParticleFluidSimulationManager`, Atomic Linked-List Spatial Hash + 6-Pass PBF Compute 셰이더, `ParticleFluidCheck` 통과) |
| **Phase L3** | 파티클 → 3D SDF 표면 렌더링 | **완료** (`pbfSplatSdfCS.hlsl` `64³ R16G16F` Smooth-Min SDF + `postProcessAtmospherePS` OBB Sphere-Tracing·굴절·프레넬·Whitewater, `NatureValley` MCP 확인) |
| **Phase L4** | 폭포·광역 물줄기용 SSFR + Whitewater | **완료** (`ContainInBox` Open 측면 경계, `TerrainUtility` 로컬 지형 높이맵 Submit 단계 업로드, Compute SSFR 3-Pass + 2회 Narrow-Range Bilateral Filter + 에지 프레넬 보정, `NatureValley` MCP 확인) |
| **Phase L5** | 인터랙터 · `ShallowWaterSolver` 연동 · 성능 검증 | **완료** (`FoliageInteractorComponent` 물줄기 가르기, `TerrainSystem` 폭포 낙하 지점 → `ShallowWaterSolver::AddWake/AddWater` 연동, `ParticleFluidCheck` CTest 및 MCP 오류 0건 확인; 세부 GPU 타임스탬프 계측 후속) |
| **Phase L5+** | 호수 머티리얼 통합 (방안 A+B+C) 및 1차 시각 마감 | **1차 마감 (후속 퀄리티 업그레이드 필요)** (`WaterMaterial` 자동 상속 + `waterSurface.hlsli` 광학 통합, `Shader.LiquidSurface` 커스텀 PostProcess 그래프 노드, `WaterQuery::SampleAt` 호수 수면 충돌 + Splash 반발 + 속도 방향 타원체 스플래팅 + 외곽 Soft-Alpha/거품 레이스 튜닝) |

---

## 5. 후속 퀄리티 업그레이드 과제 (보류 · 추후 진행)

현재 Phase L1~L5 및 호수 머티리얼 통합(방안 A+B+C)까지 기본 파이프라인을 1차 마감했으며, 실제 호수 물과 위화감 없이 어우러지는 실사급 퀄리티를 위해 아래 항목을 후속 업그레이드 과제로 기록한다.

1. **거품(Whitewater / Foam) 실사 퀄리티 고도화**:
   - 현재 SSFR 표면 위 거품이 우유처럼 불투명하게 뭉치거나 입자 음영이 드러나는 한계가 남아 있다(최신 `LiquidFoamLacePattern` + 다중 산란 패치는 코드 적용 완료, 셰이더 재컴파일·실환경 검증 대기).
   - 근본 개선으로 **2차 Spray / Mist / Foam 빌보드 파티클 방출**(`pbfWhitewaterClassifyCS` + 전용 소프트 파티클 패스)을 분리하고, 호수 `waterSurface.hlsli`의 거품 텍스처(`g_WaterFoamCaustics`)를 직접 공유 샘플링해 호수 거품과 동일한 질감을 구현한다.
2. **SSFR 두께 전용 블러 패스 및 수면 접합부 일체화**:
   - 현재 `gSsfrDepth`만 2회 Bilateral Smooth를 거치고 `gSsfrThickness`/`gSsfrFoam`은 5-탭 샘플링으로 보정 중이다.
   - 두께·거품 전용 2-Pass 분리 블러(또는 풀 해상도 업샘플 Bilateral)를 추가해 수면 위 낱알/원형 고리 아티팩트를 근본적으로 제거하고, 착수 시 물보라와 호수 수면의 광학·반사·파동 일체화를 고도화한다.
3. **성능 계측 및 최적화**:
   - `32K` 단일 볼륨 기준 PBF 시뮬레이션(`≤ 1.2 ms`) 및 SSFR 표면 렌더링(`≤ 0.8 ms`) GPU 타임스탬프 실측 및 최적화.
