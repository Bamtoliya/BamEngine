# GPU 입자 유체(PBF) · 파티클 SDF · 폭포 액체 렌더링 설계 (ParticleFluidSdfPlan)

- **작성일**: 2026-12-18 (기준 커밋: `5a9f7079`)
- **상태**: 완료 (`Phase L1~L6` 및 `Phase Q1~Q6` 1차 마감 구현, 빌드·`ParticleFluidCheck` CTest 및 `NatureValley` 라이브 에디터 MCP 실환경 검증 완료; 착수부 거품 미세 튜닝 및 Release 성능 계측은 후속)
- **상위 색인**: [Rendering 개발 계획 색인](INDEX.md)
- **연계 문서**:
  - [VolumetricFluidSmokePlan.md](VolumetricFluidSmokePlan.md) (3D GPU 오일러 유체 연기/안개 — `Texture3D` UAV·OBB 레이마칭 선행 기반)
  - [GpuParticleAndMaterialExtensionPlan.md](GpuParticleAndMaterialExtensionPlan.md) (GPU 파티클 인프라)
  - [WaterRenderingRebuildPlan.md](../World/WaterRenderingRebuildPlan.md) (`waterSurface.hlsli` 수면 광학 및 굴절·반사·커스틱)
  - [TerrainWaterPlan.md](../World/TerrainWaterPlan.md) (`ShallowWaterSolver` 2D 수면)
  - [UnifiedWaterLiquidPipelinePlan.md](UnifiedWaterLiquidPipelinePlan.md) (2026-12-19 후속 통합 재설계 — TAA 이전 패스 분리, `ClearLiquid` 광택 복원, 통합 3종 스플래시, 하드웨어 이방성 SSFR 및 로컬 3D FLIP `Phase U0~U4`)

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

## 5. 물 요소 통합 및 실사 퀄리티 업그레이드 계획 (Phase Q1 ~ Q6)

> **설계 배경 (업계 표준 아키텍처 조사 반영)**:
> Unreal Engine 5 (`Single Layer Water` + `Niagara Fluids` / `Fluid Flux`), SIGGRAPH/GDC 오픈월드 물 파이프라인, Ihmsen et al. (*Unified Spray, Foam and Air Bubbles for Particle-Based Fluids*)의 실무 패턴은 **"단일 유체 솔버가 폭포·호수·거품·물안개를 전부 덮어 그리지 않고, 역할별 4개 레이어로 분리한 뒤 2D 필드(Render Target)와 공통 광학 자산으로 인계(Hand-off)"**하는 구조다.
> BamEngine은 이미 `waterSurfacePS.hlsl`, `waterWakeCS`(Tessendorf iWave 파동), `waterFoamHistoryCS`(`g_WaterFoamHistory`), `submerged` 수중 기포, `g_WaterFoamCaustics` 2층 거품, `FluidSmokeVolumeComponent`를 모두 보유하고 있으므로 이를 아래 4단계로 직결한다.

```text
[층 1: 공중 낙하 물줄기]  ParticleFluidVolume (PBF + SSFR)
       │  ← 호수 수면(WaterHeight) 도달 시 수면 위 정체 금지 → 수면 아래로 잠기며 빠른 흡수·소멸 (일부만 Splash 반발)
       ▼
[층 2: 착수 경계 감싸기]  Whitewater 2차 레이어 (Spray 물방울 + Depth-Fade Mist / 저밀도 FluidSmoke)
       │  ← 수직 물줄기 ↔ 수평 수면 직각 경계(Seam)를 물보라와 물안개로 자연스럽게 감쌈
       ▼
[층 3: 수면 파동·거품]    호수 자체 waterSurfacePS + waterWakeCS + waterFoamHistoryCS
          ← CollectWaterWakeSources로 폭포 착수 원천 인계 → 동심원 파동, 2층 WaterFoamMask 거품, 수중 청록 기포(submerged)를
             100% 호수 머티리얼 자신이 직접 렌더 → 호수와 이질감 0%
```

| 단계 | 범위 | 핵심 구현 항목 | 완료 기준 |
| :--- | :--- | :--- | :--- |
| **Phase Q1** | **호수 수면 흡수(Absorption) + GPU 파동·거품 인계(Hand-off)** | ① `EnsureSlotTerrainHeightmap` 2채널(`R32G32_FLOAT`: `R=TerrainY, G=WaterY`) 분리<br>② `pbfSolveDeltaPosCS`·`pbfFinalizeVelocityCS`: 바위/지형은 기존 반사·비산 유지, 호수 수면(`G > R + 0.02m`) 도달 입자는 ~20% 짧은 Splash 반발 후 수면 아래 잠기며 급속 흡수·소멸(수면 위 우유 판/원형 고리 원천 제거)<br>③ `DeferredSceneLighting::CollectWaterWakeSources`: 활성 `ParticleFluidVolume`의 호수 착수 지점을 원천 등록(흘수 미세 맥동으로 `waterWakeCS` 분산 동심원 파동 지속 방출)<br>④ `waterFoamHistoryCS.hlsl`: 정지 착수 원천(`speed < 1e-3`, `motion.w > 0.3`) 방사형 착수 풀(Plunge Pool) 거품 누적 → `waterSurfacePS`가 수정 없이 2층 `WaterFoamMask` + `submerged` 수중 기포 자동 렌더 | **완료** (`ParticleFluidCheck` 통과 및 `NatureValley` MCP 확인; `DirectX12RHI::UploadTextureData` `R32G32_FLOAT` 누락으로 인한 6 FPS 프레임드랍 원인 규명 및 Phase Q2와 함께 수정 완료) |
| **Phase Q2** | **SSFR 호수 텍스처 공유 · 두께/거품 전용 블러 · 대기 원근 통일** | ① `AtmosphereEffect`에서 호수 `WaterSurfaceMaterial`의 `g_WaterFoamCaustics` 슬롯(`t1, space1`)을 폭포 SSFR 패스에 직접 바인딩 + 수직 낙하 수포 실타래(Waterfall Streaks) 및 공기 혼입 산란 보강<br>② `pbfSsfrSmoothCS`에서 깊이(`u2`)와 함께 두께·거품(`u3`, `R16G16_FLOAT` → `t17, space3`)을 추가 패스 없이 동시 2회 Bilateral Smooth<br>③ `postProcessAtmospherePS`에서 `ResolveLiquidSdf/Ssfr`를 `ResolveVolume`(안개) 이전으로 이동 + `gSsfrDepth` Point 샘플링 교정(검은 점 제거)<br>④ 성능 수정: `DirectX12RHI::UploadTextureData` `R32G32_FLOAT` 지원 추가 + `CollectWaterWakeSources` 착수 지점 캐싱 | **완료** (`ParticleFluidCheck` 통과, `NatureValley` MCP 6 FPS → 37 FPS(GPU 7.16 ms) 복구 확인; 검은 점 수정분 재검증은 Q3와 통합) |
| **Phase Q3** | **착수부 Whitewater 2차 레이어 분리 (`Splash` + `Mist`) + 폭포 본체 안개·수막 정상화** | ① **전용 GPU Whitewater 빌보드 패스 신설**: `pbfWhitewaterSimCS`(4,096개 `Splash` 물보라 + `Mist` 물안개, 실제 PBF 수면 접촉 마커 `PredictedPosAndLambda.w < -100` 기반 실시간 접촉 좌표 직접 스폰) + `pbfWhitewaterVS/PS`(Soft Depth-Fade + 호수 `g_WaterFoamCaustics`·`WaterFoamRadiance` 공유 + AlphaBlend)<br>② **폭포 본체 안개·수막 정상화**: `ResolveVolume` 이후 액체 합성 + `bgFogAdd` 보존, PBF 본체 입자 호수 수면 100% 흡수<br>③ **호수 착수 원천 바람 궤적·일자 타원 일치**: `CollectWaterWakeSources`에 `ReadSceneWindMotion` 바람 가속도 및 `EmitterHalfExtents.x/z` 타원 발자국 반영 | **완료** (`34~39 FPS`, GPU `7.8~9.5 ms`, D3D12 오류 0건, 4각도 MCP 검증 완료; 다각도 결함 5건은 Phase Q4~Q6로 고도화) |
| **Phase Q4** | **(트랙 A) 다각도 5대 결함 제거 & 호수 3단계 착수 풀 고도화** | ① **폭포 본체 3대 결함 수정**: `postProcessAtmospherePS` 낙하 구간 실효 러프니스 상향(`0.48`) + Fresnel 억제(파란 유리 파편 제거), **Mie 역광 전방 산란** 추가(측면 검은 후추 가루 제거), `EvaluateUnifiedWaterFoamMask` 거리 기반 Mip LOD + `softness` 확장(흰 도트 노이즈 제거), `pbfSsfrSplatCS` 본체 반경 복구(`1.85×`)<br>② **호수 3단계 착수 풀 + 방사형 확산**: `waterFoamHistoryCS`에 폭포 착수 원천 주변 **360° 방사형 바깥 확산(Radial Outflow Advection)** 추가; `waterSurfacePS`에 **1단계 코어 Boil 미세 기포+법선 요동 → 2단계 깊은 수중 청록 기포 구름(Turquoise Plume) → 3단계 바깥 그물망** 동심원 분화 구현<br>③ **Whitewater 입체화**: `pbfWhitewaterPS`에 도메인 왜곡(Domain Warp) 찢어짐 실루엣 + 반구 입체 조명 적용 | **완료** (핫리로드 3각도 정면·탑뷰·측면 역광 MCP 확인: 파란 유리 반사·역광 검은 점 제거, 에메랄드 청록 착수 풀 & 방사형 거품 확인) |
| **Phase Q5** | **(트랙 B-1) Sub-UV 애니메이션 플립북 Whitewater 파이프라인** | ① 오프라인 생성기 `Tools/Scripts/generate_whitewater_flipbook.py` 작성 (`1024×1024` 4×4 Sub-UV `WaterSplashFlipbook.png` / `WaterMistFlipbook.png` 2종 생성)<br>② `ParticleFluidSimulationManager`·`AtmosphereEffect`에서 파일 존재 시 자동 로드(`t2/t3, space1`, `s1, space1`) + `pbfWhitewaterPS` 2-프레임 모션 블렌딩 Sub-UV 샘플링(미생성 시 도메인 왜곡 절차적 폴백) | **완료** (플립북 2종 생성, 빌드·`ParticleFluidCheck` 통과, `NatureValley` 다각도 MCP 실환경 검증 완료) |
| **Phase Q6** | **(트랙 B-2) 하이브리드 폭포 코어 수막 리본(`EnableCoreSheet`) + 3겹 입체·바람 확산·SSFR 타원 해체 마감** | ① `ParticleFluidVolumeComponent`에 `EnableCoreSheet`(기본 `false`, 하위 호환)·`CoreSheetOpacity`·`CoreSheetScrollSpeed` 추가(`Engine.csv` 로캘 3행 포함)<br>② Vertex Buffer 없이 `pbfCoreSheetVS/PS`(`SV_VertexID` `3겹×6×16 = 288 quads` 입체 곡면 수막, 중력+바람 자동 추종 + 상단 `+0.62m` 확장 + PBF 압력 팽창 및 바람 방향 비대칭 확산 `windShear`, 3겹 독립 비등방성 Y축 스크롤링 수포, 측면 그레이징 각도 페이드, 호수 광학 + Mie 역광 전방 산란 + Soft Depth-Fade) 구현<br>③ SSFR 타원 실루엣 해체: `pbfSsfrSplatCS` 스트레치 완화(`1.50`) + 입자 ID 유기적 외곽 섭동 + 반경 `2.10×`, `pbfSsfrSmoothCS` 필터 반경 확장(`10 px`), `postProcessAtmospherePS` 고립 외곽 입자(`isolatedFactor`) 굴절/감쇠 억제 및 분무화 | **완료** (빌드·`ParticleFluidCheck` 통과, 정면 근접·대각선 상단·정중앙·측면 역광 MCP 확인: `totalGpuTimeMs 7.77 ms`, `drawCalls 8`, 오류 0건) |
| **Phase L6** | **씬 `ColliderComponent` 장애물 SDF 충돌 · 3D SDF 두께 · `16K/32K/64K` GPU 계측 · 착수부 유기적 거품 마감** | ① `ParticleFluidVolumeComponent::EnableColliderCollision`(기본 `true`, `Engine.csv` 로캘 1행) + `PbfObstacleData`(80B×16, `PbfSimParams` `1,728B`) + `CollectPbfWorldObstacles`/`PopulatePbfLocalObstacles` + `EvaluatePbfObstacleSdf`(Box OBB / Sphere / Capsule Y) 표면 투영·접선 미끄러짐·고속 비산/거품<br>② `RenderScreenSpaceFluid` `ParticleFluidSSFR` GPU 타임스탬프 계측 추가 + `ResolveLiquidSdf` 3D SDF 2-스텝 내부 깊이 추정 보강<br>③ 착수부 거품 노이즈 개선: `pbfWhitewaterSimCS/PS` `Splash` 코어 집중·도메인 워프·`hemiTop` 하한(`0.62`)으로 도장/검은 반점 제거 + `waterSurfacePS` `PlungeRotatedFbm`(C² Quintic 4-옥타브 회전 FBM) 및 외곽 반투명 기포막 도입 | **완료 (1차 마감 · 후속 시각 재검토 예정)** (`ParticleFluidCheck` 통과, `NatureValley` MCP 바위 OBB 충돌 갈라짐·비산 확인, RTX 4090 Debug `16K 7.77 ms / 32K 7.84 ms / 64K 8.35 ms` 계측, 오류 0건; 착수부 거품·물줄기 세부 시각 퀄리티는 후속 재방문 시 추가 튜닝) |
