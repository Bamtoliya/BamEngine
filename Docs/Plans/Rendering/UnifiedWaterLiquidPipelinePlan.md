# 물·파도·거품·3D 액체 파이프라인 통합 재설계 계획 (UnifiedWaterLiquidPipelinePlan)

## 2026-12-25 현재 코드 동기화 (Track A + Track B 완료)

- **Track A (`e762848e`, `3da1f81f`)**: `U1-1` Pre-TAA `LiquidSurfacePass` 적출(`AtmosphereParams` 1,472B → 1,216B), `U1-3` `EParticleFluidAppearanceProfile`·`AerationStrength` 및 맑은 액체 광택 복원, `U1-2` 반해상도 DXR 수면 반사(`0.072~0.084 ms`) + RT→SSR→Sky 3단 폴백 완료·MCP 실환경 검증.
- **Track B (`f1b3c971`, `b0fed04e` + `U3-2` 커밋)**: `U3-1` GPU `OceanFFTSolver` (`0.033 ms`) + `U3-3` GPU `ShallowWater2DSolver` (`0.004 ms`) Bindless `space4` 라이브 배선(`WaterLightingData` 1,104B), DXR 지형(`TerrainComponent::RaytracedMesh` + `ColorBake`) TLAS 반사 등록 및 비-RT 수면 SSR 상단 절벽 클리핑 보강, `U3-2` 카메라 추종 동심원 LOD `OceanClipmapMesh`(0 T-junction 매니폴드 증명) + `TerrainSystem` 대형 바다 연결 완료·CTest/MCP 검증.
- **최적화 검수 후속 반영 (2026-12-25, 빌드·CTest 전체 통과)**: `waterSurfacePS.hlsl` 비유동 수면 DXR 반사 선평가 + `[branch] if (rtWeight < 0.995f)` 40~49-tap SSR 스킵 최적화, 지형 `RaytracedMesh` RenderThread 동기화(`TerrainColorBake` atomic + 무조건 `FlushRenderThread()`)·`RaytracingSceneManager::InvalidateBottomLevel` 즉시 BLAS 회수·`0.25s` 편집 디바운스·null 시그니처 캐싱·올림 `lodStep`·256-엔트리 sRGB LUT 적용(실환경 GPU `waterSurfacePS` A/B ms 및 연속 스컬프팅 VRAM 확인 대기).

- **작성일**: 2026-12-19 (최종 갱신: 2026-12-25 · 기준 커밋: `b0fed04e`+)
- **상태**: **Track A (`U1-1~U1-3`) 및 Track B (`U3-1~U3-3` + 지형 TLAS 반사) 실파이프라인 완료·CTest/MCP 검증 / 후속 히어로 확장(`WaterSplashManager` `U2-1~U2-3`, `U2-4.4~4.6`, 이방성 SSFR `U4-1`, 3D FLIP `U4-2`, `128³` SDF `U4-3`, 4개 씬 Release 300프레임 예산 계측) 잔여**
- **상위 색인**: [Rendering 개발 계획 색인](INDEX.md) · [World 개발 계획 색인](../World/INDEX.md) · [통합 개발 우선순위](../Roadmap/DevelopmentPriorities.md)
- **Notion 설계 원본**: [BamEngine | 43 · Unified Water & Volumetric Liquid Pipeline Redesign](https://app.notion.com/p/43b90b2f7c8f81fa9a79ffdcf8fe4add)
- **선행·연계 문서**:
  - [WaterRenderingRebuildPlan.md](../World/WaterRenderingRebuildPlan.md) (`R1~R6`, `R5c`, `B1~B2` 완료, 4절 FFT 교체 경계)
  - [ParticleFluidSdfPlan.md](ParticleFluidSdfPlan.md) (`Phase L1~L6`, `Phase Q1~Q6` 1차 마감)
  - [TerrainWaterPlan.md](../World/TerrainWaterPlan.md) (`W0~W4` 완료, `VW2` GPU SWE · `VW5` 3D FLIP 설계)
  - [VolumetricFluidSmokePlan.md](VolumetricFluidSmokePlan.md) (`Phase F1~F4` 완료 — 3D 오일러 압력 투영 `fluid*CS.hlsl` 선행 자산)
  - [Shader/BINDING_LAYOUT.md](../../Shader/BINDING_LAYOUT.md) (D3D12/Vulkan 루트 시그니처, `space4`/`space5` Bindless, RT 반사·그림자 규약)

---

## 0. 2026-12-20~22 구현·검증 동기화 요약

계획 수립(`f37285ff`) 이후 대규모 구조 개편 Stage 3(`d64ba2af`, `fbddd4c2`) 및 2026-12-21 수면·폭포·젖음 고도화(`e5192352`, `38f87a7b`)를 통해 반영된 실제 코드 범위와 잔여 과제를 아래와 같이 구분한다.

- **구현 및 Debug/Release CTest 검증 완료 (`d64ba2af`, `fbddd4c2`)**:
  - `Engine/Source/Render/Fluid/Public|Private/UnifiedWaterPipeline.h/.cpp` 및 `unifiedWater.hlsli`: RenderGraph 2.0 패스 스케줄링(`ScheduleUnifiedWaterPasses` / `ValidateUnifiedWaterPassOrder`: Pre-TAA 굴절 스냅샷·Velocity/ReactiveMask → TAA → 수면/수중 합성 및 AsyncCompute FFT 큐 배정), 64B `UnifiedWaterParams`, `WaterFoamHistoryState`, Beer-Lambert·프레넬·스넬 굴절·다채널 거품·색수차 커스틱·파도 마루 SSS 평가, `CoupleParticleSplashToWater` 입자→SWE/거품 결합.
  - `OceanFFTSolver.h/.cpp` (`oceanSpectrumCS.hlsl`, `oceanFftCS.hlsl`) 및 `ShallowWater2DSolver.h/.cpp` (`shallowWater2DCS.hlsl`): GPU FFT 오션 스펙트럼/IFFT 솔버 및 GPU 2D SWE 얕은 물 솔버 구현, `UnifiedWaterCheck` Debug/Release 통과.
- **셰이더·접촉 확장 반영 및 부분 검증 (`e5192352`, `38f87a7b`, 2026-12-21)**:
  - `DeferredSceneRenderer.cpp`, `waterSurface.hlsli`, `waterSurfacePS.hlsl`, `pbfCoreSheetPS.hlsl`, `pbfWhitewaterPS.hlsl`, `surfaceWetness.hlsli`, `WaterQuery.cpp`, `generate_water_foam_caustics.py`(`WaterFoamCaustics.png` 다채널 갱신)에서 수면 광학·거품·젖음·RT/GI 시간적 안정성 및 씬 전환 리셋을 정밀화했다.
  - **`U2-4.1~4.3`**: Lit `ShaderGraph` 적설·젖음 반응 통일(`U2-4.1`), PBF 지형 법선 침투 보정·암반 장애물 충돌·정지 볼륨 높이 캐시 자동 갱신(`U2-4.2`, `03_NatureAndWater` 착수 로그 및 화면 확인), 해시 버퍼 뒤 GPU 고체 접촉 합산 전달(`U2-4.3`)을 반영했다.
- **미검증 및 후속 구현 잔여 범위**:
  - **즉시 검증 대기**: `U2-4.3` 새 C++ 상수·GPU 버퍼 재빌드 후 `ParticleFluidCheck`·`ShaderLayoutCheck` 실행, GPU 캡처(`u1` 헤더·합산/누락 건수·리셋 무효화) 및 300프레임 GPU 비용 계측.
  - **장기 명세 중 미구현 항목**: `AtmosphereEffect`(`postProcessAtmospherePS.hlsl`) 내 레거시 3D 액체(SDF/SSFR) 완전 적출, 4원천 공용 `WaterSplashManager` 및 3종 파티클/8×8 Optical Flow 플립북(`U2-1~U2-3`), 수신체별 국소 물막 이송·건조·SSFR 접촉 합성(`U2-4.4~4.6`), 카메라 추종 `OceanClipmapMesh`(`U3-2`), 하드웨어 래스터 이방성 SSFR + Curvature Flow(`U4-1`), 로컬 `3D FLIP/APIC` 솔버(`FlipFluidSolver`, `U4-2`), `128³` Narrow-Band SDF(`U4-3`), 기준 4개 씬 Release 300프레임 성능 예산(5.2절) 실측.

---

## 1. 배경 및 목표

BamEngine은 이미 수면 물리 광학(`waterSurfacePS`), 거품 지속성·항적(`waterFoamHistoryCS`, `waterWakeCS`), GPU 입자 유체·SSFR·Whitewater(`ParticleFluidVolumeComponent`, `pbf*CS/VS/PS`)까지 넓은 기능 뼈대를 갖추고 있다. 그러나 최신 실시간 액체·물·스플래시 레퍼런스 4종과 직접 비교했을 때 **거품의 입체감·동적 분해, 맑은 액체의 유리 같은 광택·서브서피스 산란(SSS), 날카로운 스플래시/물방울, 3D 액체와 수면의 유기적 상호작용**에서 뚜렷한 품질 격차가 확인되었다.

본 문서는 단순 셰이더 파라미터 튜닝으로 넘을 수 없는 **기존 렌더·시뮬레이션 파이프라인의 4대 구조적 천장(Ceiling)**을 규명하고, 이미 엔진에 구축된 고급 인프라(**DXR 레이트레이싱 반사·그림자, Bindless `space4`/`space5`, TAA 모션 벡터, 3D 오일러 압력 솔버, 부력·충돌 SDF**)를 살리면서 핵심 병목만 과감히 재설계하는 **통합 물·액체 파이프라인 계획(`Phase U0 ~ U4`)**을 정의한다.

### 1.1 벤치마크 레퍼런스 4건 분석

| 레퍼런스 | 핵심 기술 및 시각적 기준점 | BamEngine 목표 대응 영역 |
| --- | --- | --- |
| **1. UE5 Volumetric Liquid FX**<br>`youtube.com/shorts/2-8bx52fkBM` | 실시간 구체 인터랙션 볼류메트릭 풀. **고광택 스페큘러**, 바닥이 선명히 비치는 **청록 굴절·커스틱**, 공중으로 튀는 **날카로운 물방울/리본 스플래시**, 난류 항적을 따라 **길게 늘어지고 흩어지는 거품 줄기**. | 3D 액체 광택 복원(`U1-3`), 이방성 SSFR / 3D FLIP(`U4`), Droplet/Streak 스플래시(`U2`), 와류 거품 이류(`U1-4`) |
| **2. UE5.5 Niagara Fluids FLIP**<br>`youtube.com/watch?v=8xsNaB3wZyo` | 3D **FLIP** 탱크 + 도섭 캐릭터. **깊은 짙은 청록 vs 얇은 파도 마루의 밝은 에메랄드 SSS**의 강한 명암 대비, 노출 단면 두께감, 캐릭터 주변 **고밀도 미세 스프레이**와 **두툼하고 다공질인 백색 거품 시트**. | 파도/시트 SSS(`U1-3`), 다채널 입체 거품(`U1-4`), 3D FLIP 솔버(`U4-2`), 통합 Whitewater(`U2`) |
| **3. Splash in Stream Water**<br>`youtube.com/watch?v=LUhg4hv_pf4` | 바위 사이를 감아 흐르는 계곡물. **장애물 우회 흐름 왜곡**, 바위 충돌부 국소 **스트릭 스플래시**, 하류로 **소용돌이치며 흘러가는 거품 띠(Wake)**. | GPU 2D SWE + 장애물 흐름(`U3-3`), 유속/Curl 기반 거품 이류(`U1-4`), 바위 충돌 스플래시(`U2-1`) |
| **4. Water Splash Pack (UE)**<br>`youtube.com/watch?v=qZ--esqyzVE` | 어두운 에메랄드 수면의 **고대비 파동·글린트**, 수면에서 깔끔하게 솟구쳐 왕관(Crown)을 만들고 바깥으로 퍼지며 **미세 거품 링·방울로 분해되는 스플래시**. | GPU FFT 오션(`U3-1`), 3종 스플래시 분리 + 8×8 플립북(`U2-2`), 낙하 방울 → 수면 거품 링/파문 피드백(`U2-3`) |

---

## 2. 기존 파이프라인의 4대 구조적 천장 (정적 코드 진단)

2026-12-19 기준(`f37285ff`) 실제 셰이더 및 렌더러 코드 분석에서 확인된 구조적 제약은 다음과 같다.

### 천장 ①: 3D 액체(SDF/SSFR)와 Whitewater가 **TAA 뒤 `AtmosphereEffect` 후처리**에 종속
- **근거**: `BINDING_LAYOUT.md`(133행), `postProcessAtmospherePS.hlsl`(534~928, 1165~1180행), `WaterRenderingRebuildPlan.md`(431행).
- **문제**:
  1. `AtmosphereEffect`가 **TAA 이후**에 실행되어 SSFR의 고주파 스페큘러, 3D SDF 레이마칭, 미세 물방울, 수중 빛줄기가 시간적 안티앨리어싱을 받지 못한다.
  2. `postProcessAtmospherePS` 하나(1,188줄, CBV 1,472B, `t0~t17` 포화)에 안개·수중·연기·3D SDF·SSFR이 집중되어 액체 전용 다중 패스(깊이/법선/두께 → 필터 → 조명/RT반사 → 합성) 확장이 불가능하다.
  3. `ForwardTransparent`(호수/바다) 이후 후처리로 덮어쓰므로 수면 아래 잠긴 3D 액체나 액체 뒤 반투명 오브젝트와의 정상적인 깊이/굴절 합성이 막혀 있다.

### 천장 ②: 수면(`waterSurfacePS`)의 **단광원 Forward · RT 반사 고립 · 그림자 미분리 커스틱**
- **근거**: `waterSurfacePS.hlsl`(163~211, 359~419, 515~525행), `waterSurface.hlsli`(139~170, 240행), `BINDING_LAYOUT.md`(135~151행).
- **문제**:
  1. 엔진에 이미 구현된 **DXR RT 반사(`raytracedReflectionRTCS`)·RT 그림자·로컬 다중 광원**이 G-Buffer 불투명 패스에만 연결되어 있어, 수면과 3D 액체는 태양/달 1개와 하늘 IBL/SkyView LUT만 받는다. (물속 전반사에는 `WaterUndersideReflection` 16-step SSR이 이미 구현돼 있으나 수면 위 반사에는 연결되지 않음.)
  2. `WaterInscatter`가 등방 후방 산란만 계산하며 **파도 마루의 역광 에메랄드/청록 서브서피스 산란(SSS)**이 없다(`waterSurface.hlsli:142` shortcut).
  3. `g_SceneColor`가 이미 조명·그림자가 합산된 버퍼라 `WaterCaustics`가 그림자 내부 바닥까지 밝힌다(`waterSurface.hlsli:240` shortcut).
  4. 장면 복사 버퍼에 화면 밖 여유(Overscan)나 보조 레이마칭이 없어, 스넬 굴절의 겉보기 수심(1/1.33)을 포기하고 노멀 흔들림만 남겼다(`waterSurfacePS.hlsl:359-363`).

### 천장 ③: 거품·3D 액체 셰이딩의 정보량 부족 및 폭포 편향 튜닝
- **근거**: `generate_water_foam_caustics.py`(63~65행), `waterSurface.hlsli`(154~210행), `waterFoamHistoryCS.hlsl`(67~127행), `postProcessAtmospherePS.hlsl`(609~651행), `generate_whitewater_flipbook.py`(60~128행), `pbfWhitewaterSimCS.hlsl`(79~102행), `pbfWhitewaterPS.hlsl`(121~133행).
- **문제**:
  1. `WaterFoamCaustics.png`(512²)가 `R` 채널 1개만 쓰고 `G, B`가 비어 있으며, `WaterFoamRadiance`는 `WATER_FOAM_ALBEDO = 0.6` 평면 램버트뿐이라 **거품 미세 법선·젖은 스페큘러·에지 음영·3단계 분해(크림 → 레이스 → 미세 방울)**가 없다.
  2. `waterFoamHistoryCS`는 폭포 착수부(`radialOutflow`) 외에 **이류(Advection)와 와류(Curl)**가 없고, 해안·쇄파 거품은 이력 버퍼에 기록되지 않아 마루가 지나면 즉시 사라진다.
  3. `ShadeUnifiedWaterLiquid`가 폭포 파편화를 가리려고 `effRoughness`를 `0.52`로 올리고 `fresnel`을 `0.28배`로 억제·반사 채도를 62% 중화시켜, **맑고 반짝이는 3D 액체(레퍼런스 1·2)**까지 뿌옇게 만든다.
  4. `pbfWhitewaterSimCS`(최대 4,096개)는 폭포 PBF 수면 접촉점만 스폰하며, `generate_whitewater_flipbook.py`의 2D Python FBM + 원 42개 텍스처와 `softRadial * 0.42f` 감쇠 때문에 선명한 물방울·왕관이 아니라 흐릿한 도장처럼 보인다.

### 천장 ④: 시뮬레이션 해상도·솔버 한계 및 2D↔3D 유체 단절
- **근거**: `oceanWaves.hlsli`(31~67행), `ShallowWaterSolver.h`(15~70행), `pbfSsfrSplatCS.hlsl`(53~116행), `pbfSsfrSmoothCS.hlsl`(52~82행), `pbfSplatSdfCS.hlsl`(8행).
- **문제**:
  1. 바다는 12개 거스트너 합 + 2층 정적 기울기 맵 스크롤, 격자는 정적 128분할이라 근거리 파도 실루엣과 분산 간섭이 단조롭다.
  2. `ShallowWaterSolver`는 CPU Virtual Pipes + 매 프레임 메시 재생성이라 고해상도 바위 계곡물·상호작용 풀에 적합하지 않다.
  3. 3D 액체는 PBF 단독(3~4회 반복) + Compute `InterlockedMin` 등방성 구 스플래팅(`2.10×`) + 10px Bilateral 블러, 또는 `64³` 고정 SDF(16m 박스 기준 복셀 25cm)라 탱크 출렁임 탄성과 날카로운 물막·물방울 표현에 물리적 한계가 있다.
  4. 수면·천수·항적·거품·PBF·스플래시가 양방향으로 결합되지 않아 파도 쇄파·물체 충돌이 스플래시로 이어지고 낙하 방울이 다시 수면 파동·거품 링을 만드는 순환이 없다.

---

## 3. 아키텍처 전략 선택 및 목표 파이프라인

### 3.1 대안 비교

| 전략 | 변경 범위 | 품질 상한 | 비용·리스크 |
| --- | --- | --- | --- |
| **A. 기존 파이프라인 유지** | `ForwardTransparent` + `AtmosphereEffect` 유지, 셰이더/텍스처만 보강 | **중상** (TAA 뒤 앨리어싱, RT 반사·다중 광원 부재, PBF/64³ SDF/12-Gerstner 천장 잔존) | 낮음 |
| **B. 핵심 병목 4곳 재설계 (채택 권장)** | ① `Water/Liquid` 전용 스테이지를 **TAA 이전**으로 분리 + RT반사/SSR·다중광원·직사광 커스틱 연결<br>② 다채널 입체 거품 + 와류 이류 + 통합 3종 스플래시<br>③ GPU Multi-Cascade FFT + 클립맵 + GPU 2D SWE<br>④ 하드웨어 이방성 SSFR + 기존 `fluid*CS` 결합 **로컬 3D FLIP** | **최상** (UE5 Single Layer Water + Niagara Fluids FLIP과 동등한 아키텍처 상한) | 중간~높음 (단계별 점진 교체 가능, 기존 검증 자산 보존) |
| **C. 물·유체 전면 백지 재작성** | `WaterBody`, `Buoyancy`, `WaterQuery`, `PBF`, `ShallowWater` 전부 폐기 후 처음부터 재작성 | **B안과 동일** | 매우 높음 (검증된 부력·수중 스넬 창·닫힌 볼륨·지형 브러시·충돌 SDF 손실) |

### 3.2 보존 및 재사용하는 기존 엔진 자산
- **물리·질의**: `BuoyancySystem`(3D 관성·쿼터니언 적분 검증 완료), `WaterQuery`, `WaterBodyComponent` 닫힌 볼륨 스커트(`R6b`), 지형 수면 브러시 분지 채우기(`R6c-1b`), 씬 `ColliderComponent` 해석적 장애물 SDF(`Phase L6`).
- **수중 광학**: `ShadeWaterUnderside`(스넬 창·전반사 SSR `R4d`), `ResolveWaterOptics` & `WaterSunShafts`(수중 매질·갓레이 `R4b/R4c`).
- **렌더·유체 인프라**: `raytracedReflectionRTCS` + TLAS + Temporal Denoiser, `space4`/`space5` Bindless 테이블, TAA `_MotionVectors`, 3D 오일러 유체 압력 투영(`fluidAdvectCS`·`fluidDivergenceCS`·`fluidPressureJacobiCS`·`fluidProjectCS`).

### 3.3 목표 통합 프레임 파이프라인 (B안)

```text
[Stage 1: GPU 시뮬레이션 (프레임 선두 Compute, DX12/Vulkan)]
  ├─ 1-A. GPU Multi-Cascade FFT Ocean (256²×3: 대파도·중파도·잔물결 → 변위/기울기/야코비안)
  ├─ 1-B. GPU 2D Shallow Water / Wake (256²~512²: 높이·유속장·바위/물체 충돌·파문)
  ├─ 1-C. GPU 3D FLIP / APIC (로컬 히어로 탱크/폭포: P2G → 3D Grid 압력 투영 → G2P → 이류)
  ├─ 1-D. 통합 Foam Advection (512²~1024²: 유속 + Curl 와류 + 마루/쇄파/해안/항적/착수/낙하 방울 누적)
  └─ 1-E. 통합 Whitewater & Splash (16K~32K: Droplet·Splash Sheet·Mist — 파도/항적/바위/FLIP 공용 스폰 & 수면 피드백)

[Stage 2: 불투명 G-Buffer & Lighting]
  ├─ G-Buffer (Opaque) + Shadow Map / RT Shadow
  └─ Direct Lighting 단계에서 수면 아래 바닥에 Water Caustics 적용 (그림자 마스킹 정확 분리)

[Stage 3: 전용 Water & Liquid 렌더 스테이지 ★ TAA 이전으로 이동 ★]
  ├─ 불투명 SceneColor/Depth 스냅샷 확보
  ├─ 3-A. 수면 패스 (Single-Layer Water: 클립맵 바다·강·호수·SWE)
  │    └─ Beer-Lambert + 파도 마루 SSS + 다중 광원 + DXR RT 반사 / Hi-Z SSR + 다층 입체 거품(법선/스페큘러/3단 분해)
  ├─ 3-B. 3D 액체 표면 패스 (하드웨어 래스터 이방성 SSFR + Narrow-Range Curvature Flow / 128³ Narrow-Band SDF)
  │    └─ 외관 프로파일 분리(ClearLiquid vs AeratedWaterfall) + 수면과 동일한 광학·RT 반사·다중 광원 공유
  ├─ 3-C. 통합 Whitewater 패스 (Droplet 스트레치 / 8×8 Optical Flow 플립북 Splash / 보조 Mist, Soft Depth-Fade)
  └─ 3-D. 수면·액체 모션 벡터 기록 (_MotionVectors 연동 → TAA 고주파 반짝임/거품 안정화)

[Stage 4: TAA / TSR → 후처리]
  ├─ Temporal AA / Upscaling (물결 스페큘러·거품·스플래시 앨리어싱 해소)
  ├─ AtmosphereEffect (공기 안개·수중 매질/갓레이·3D 연기만 담당 — 액체 코드 완전 적출)
  └─ AutoExposure → Bloom → AgX/ACES Tonemap
```

---

## 4. 단계별 상세 구현 로드맵 (`Phase U0 ~ U4`)

### Phase U0: 기준선 고정 및 레거시 경계 정리
- **목표**: 각 단계의 시각·성능 개선을 정량 비교할 기준 씬·캡처·GPU 시간 기준선을 확정한다.
- **작업 항목**:
  1. 기준 장면 세트 고정:
     - `BL_Water` (바다 파도·해안·수조·수중·부력)
     - `BL_WaterWake` (선박 항적·V자 파동·거품 꼬리)
     - `NatureValley` (폭포·호수 착수·바위 충돌)
     - **신규 `BL_LiquidTank` (가칭)**: 체커보드 바닥의 투명 수조 + 인터랙티브 구체/캐릭터 도섭(레퍼런스 1·2 검증용) + 바위 계곡물(레퍼런스 3 검증용) + 모듈형 스플래시 테스트 존(레퍼런스 4 검증용).
  2. 레거시 정리 범위 확정: 구형 `waterPS`/`oceanVS/PS`/`waveVS/PS` 보존 여부, `AtmosphereEffect` 내 기존 `ResolveLiquidSdf`/`ResolveLiquidSsfr` 제거 시점 확정.
- **완료 기준**: 기준 4개 씬의 고정 카메라 샷 목록과 RTX 4090 GPU 패스별 ms 기준표 기록.

---

### Phase U1: 전용 `Water & Liquid` 스테이지 분리(TAA 이전) & 광학·입체 거품 혁신 (Track 1)
가장 먼저 체감 퀄리티를 끌어올리고 이후 시뮬레이션(U2~U4)이 올라탈 깨끗한 렌더 그릇을 만드는 단계다.

| 하위 단계 | 범위 및 핵심 구현 | 주요 대상 파일 |
| --- | --- | --- |
| **U1-1**<br>렌더 패스 분리 (TAA 이전) | - `AtmosphereEffect`에서 3D 액체(`ResolveLiquidSdf`/`ResolveLiquidSsfr`), `pbfCoreSheet`, `pbfWhitewater`를 적출.<br>- `RenderGraph`에 **TAA 이전** 전용 `WaterLiquidPass` 등록(불투명 Lighting 직후 → `WaterLiquidPass` → TAA → `AtmosphereEffect`).<br>- `AtmosphereParams`(1,472B)에서 액체 전용 필드를 분리해 전용 `LiquidPassParams`로 독립, `space4` Bindless로 텍스처 슬롯 포화 해소.<br>- 수면·액체 픽셀의 표면 속도(카메라 이동 + 파도/유속)를 `_MotionVectors`에 반영하거나 `ReactiveMask`와 정합화해 TAA 잔상/자글거림 동시 방지. | `DeferredSceneRenderer.cpp`, `AtmosphereEffect.cpp`, `postProcessAtmospherePS.hlsl`, `RenderGraph`, `BINDING_LAYOUT.md` |
| **U1-2**<br>다중 광원·RT 반사/SSR·직사광 커스틱 | - 수면 위(`frontFace`) 및 3D 액체 반사에 **1순위 DXR RT 반사(또는 반해상도 레이쿼리) → 2순위 Hi-Z SSR(기존 `WaterUndersideReflection` 패턴 통합) → 3순위 SkyView LUT/IBL** 3단 폴백 연결.<br>- 수면·거품·3D 액체가 `LightingPass`의 포인트/스포트 라이트 버퍼를 읽어 로컬 광원 반사·거품 조명 반영.<br>- 바닥 커스틱을 불투명 `LightingPass`의 직사광(태양 섀도 마스킹 후) 단계로 이동(또는 수면 정보 전달)해 그늘 내부 가짜 커스틱 제거 + 미세 RGB 색수차 옵션 추가. | `waterSurfacePS.hlsl`, `waterSurface.hlsli`, `lightingPS.hlsl`, `DeferredSceneLighting.cpp`, `DeferredSceneRaytracing.cpp` |
| **U1-3**<br>파도 마루 SSS & 3D 액체 광택 복원 | - `waterSurface.hlsli`에 **파도 마루 서브서피스 산란(Wave Crest SSS)** 추가: `Elevation`, 파도 기울기, 태양 역광(`pow(saturate(dot(-V, L)), p)`), 수심/두께 계수를 조합해 얇은 마루에서 에메랄드/청록빛이 투과되도록 구현.<br>- `ParticleFluidVolumeComponent`에 `AppearanceProfile`(`ClearLiquid` / `AeratedWaterfall` / `Custom`) 및 `AerationStrength` 분리(`ALLOW_MISSING` 하위 호환, `Engine.csv` 로캘 추가). `ClearLiquid` 모드에서는 낮은 러프니스(`0.02~0.08`)·풀 프레넬·선명한 굴절·깊이 기반 SSS를 복원하고, 폭포/고난류 구간에만 공기 혼입 적용. | `waterSurface.hlsli`, `waterSurfacePS.hlsl`, `ParticleFluidVolumeComponent.h`, `Engine.csv`, 신규 `liquidSurfaceCompositePS.hlsl` |
| **U1-4**<br>다채널 입체 거품 & 와류 이류 | - `generate_water_foam_caustics.py` 및 `WaterFoamCaustics.png`(1024² 권장) 확장:<br>  · `R`: 대형 레이스/거미줄(Macro Web/Lace)<br>  · `G`: 미세 크림 기포/방울 군집(Micro Froth & Flecks)<br>  · `B`: 거품 높이장(Height, 법선·에지 AO 유도용)<br>  · `A`: `1.0` 유지(밉 알파 가중 방지)<br>- `WaterFoamMask` & `WaterFoamRadiance` 전면 개편: `B` 채널 차분으로 **거품 미세 법선 + 젖은 기포 스페큘러 + 에지 AO** 계산; 덮임/나이에 따라 **두꺼운 크림 → 찢어지는 레이스 → 흩어지는 미세 방울(Flecks)** 3단계 전이.<br>- `waterFoamHistoryCS.hlsl` 확장: 전체 영역 Semi-Lagrangian Advection 활성화(파도 표류 + **Curl Noise 와류** + 강 흐름/장애물 우회 벡터), 로컬 지형 높이맵 입력으로 **해안 Swash·쇄파 거품도 이력 버퍼에 누적**. | `generate_water_foam_caustics.py`, `waterSurface.hlsli`, `waterSurfacePS.hlsl`, `waterFoamHistoryCS.hlsl` |

---

### Phase U2: 통합 스플래시 & Whitewater 2차 입자 개편 (Track 2)
레퍼런스 1·2·4번의 폭발적인 물보라·물방울·거품 링의 핵심을 담당한다.

| 하위 단계 | 범위 및 핵심 구현 | 주요 대상 파일 |
| --- | --- | --- |
| **U2-1**<br>공용 Whitewater 스폰 아키텍처 | - `pbfWhitewaterSimCS`를 폭포 전용에서 **씬 공용 `WaterSplashSystem`**으로 승격.<br>- 공용 Append 스폰 버퍼에 4개 원천이 모두 방출:<br>  ① 바다 쇄파(FFT/거스트너 야코비안 < 임계값 + 마루 속도)<br>  ② 물체·캐릭터 입수/이동(`CollectWaterWakeSources` 충격 에너지)<br>  ③ 바위·장애물 충돌(SWE/강 흐름 충돌)<br>  ④ 3D 액체(PBF/FLIP) 고속 비산·곡률·착수점.<br>- 입자 예산 상한 `4,096` → `16,384 / 32,768`(품질 프로필 연동). | 신규 `WaterSplashManager.h/.cpp`, `pbfWhitewaterSimCS.hlsl` → 통합 `waterWhitewaterSimCS.hlsl` |
| **U2-2**<br>3종 파티클 분리 & 고품질 스플래시 에셋 | - **Type 0 — `Droplet / Streak`(물방울·리본)**: 속도 방향 스트레치 쿼드 + 선명한 알파 컷아웃(기존 `softRadial * 0.42` 제거) + 굴절 림·태양 GGX 스페큘러 하이라이트 → 공중으로 튀는 날카로운 물방울 군집.<br>- **Type 1 — `Splash Crown / Sheet`(물보라 시트)**: 8×8 Sub-UV **Normal + Thickness + Alpha + Motion Vector(Optical Flow)** 플립북 지원(Blender FLIP/Houdini 오프라인 베이킹 파이프라인 규격 제공, 미존재 시 고대비 절차적 폴백).<br>- **Type 2 — `Fine Mist`(미세 물안개)**: 고에너지 충격 후에만 얇게 상승하는 독립 보조 레이어(Droplet/Sheet를 뿌옇게 가리지 않도록 알파 분리). | `pbfWhitewaterVS/PS.hlsl` → `waterWhitewaterVS/PS.hlsl`, `Tools/Scripts/generate_whitewater_flipbook.py` (규격 확장) |
| **U2-3**<br>양방향 수면 피드백 (Splash → Foam/Wake) | - 중력으로 낙하한 `Droplet`/`Splash` 입자가 수면 높이(`WaterY`)를 통과하는 프레임에 소멸 이벤트를 `waterFoamHistoryCS`·`waterWakeCS`의 소규모 임팩트 버퍼로 전달.<br>- 착수 위치에 **작은 원형 파문과 확장 후 분해되는 거품 링** 자동 생성(레퍼런스 4번 핵심 연출). | `waterWhitewaterSimCS.hlsl`, `waterFoamHistoryCS.hlsl`, `waterWakeCS.hlsl` |

---

### U2-4. 지형·바위와 입자 유체의 접촉, 물막과 건조

**2026-12-21 진행 상태** — U2-4.1의 Lit ShaderGraph 표면 퇴적 경로를 연결했다. 기존 DemoProject HLSL에는 수동 확장 코드를 보존하면서 동일한 처리를 반영했다. [날씨 계획 6절](../World/WeatherAndSurfaceAccumulationPlan.md)에서 검증 범위를 확인한다. 사용자가 적용을 확인했다.

**U2-4.2 구현 및 검증 상태 (2026-12-21)**

- DemoProject 03_NatureAndWater 에디터에서 Waterfall_CenterGorge의 방출 위치를 상류 수면 밖으로 옮기고 암반 6개에 Box, 새 RockFace_WaterfallSplitter에 Sphere를 추가했다. 작은 자갈은 제외했다. 이 작업에서 추가한 수는 7개이며 다른 장애물까지 합쳐 최대 16개를 거리순으로 선택한다. 이동체 전용 슬롯은 없다. 일반 물리 충돌에도 쓰이는 비트리거 근사 형상이다. 씬 저장은 사용자 담당이다.
- PBF가 지형 높이의 중앙 차분으로 법선을 구해 침투를 보정한다. 예측 단계의 중력을 재사용하고 접선 속도를 감쇠한다. 수면 흡수 분기는 유지했다. 셰이더 두 개의 핫스왑과 낙하 구간, 착수부 화면을 확인했다.
- 2026-12-21 이전 빌드에서 MCP로 강제 재베이크 후 CoreSheet 없이 착수와 장애물 ON/OFF에 따른 유동 차이를 확인했다. 방출 중심과 볼륨 중심 및 두 지점의 중간에서 정지한 볼륨의 경계 변화를 감지하도록 수정했다. 세 지점을 벗어난 국소 편집은 감지하지 못할 수 있다.
- 재빌드 후 03_NatureAndWater에서 볼륨을 움직이지 않고 CoreSheet를 끈 상태로 착수를 확인했다. 방출부에서 지형 0 → 19.025684m, 수면 20.788 → 19.405684m로 갱신된 로그가 한 번 남았다. CTest와 장시간 안정성은 미확인이다.

**U2-4.3 접촉 전달 (2026-12-21)**

- 최종 속도 단계에서 입자마다 가장 가까운 실제 지형 또는 Collider 접점을 하나 선택한다. 가상 볼륨 바닥과 수면 흡수 영역은 제외한다. CoreSheet와 Whitewater는 고체 접촉을 추가로 만들지 않는다. 충격 속도와 별개로 접촉한 부피와 시간에 따라 공급량을 계산한다.
- 같은 볼륨·표면·로컬 3D 셀의 접촉을 합산한다. 대표 접점과 법선은 첫 등록 입자의 값이다. 셀 한 변은 입자 지름 이상이며 축마다 9비트로 양자화한다. 8번 탐색해도 빈자리나 동일 키를 찾지 못한 경우와 좌표 범위 이탈을 누락 건수로 기록한다. [GPU 전달 규약](../../Shader/BINDING_LAYOUT.md) 참조.
- 재빌드 후 ParticleFluidCheck와 ShaderLayoutCheck를 실행하고 GPU 캡처에서 u1 헤더·엔티티 ID·합산 건수·누락 건수와 정지/리셋 시 무효화를 확인한다. 느린 접촉도 공급량이 양수여야 한다. 수면 입수에 추가 거품이나 파문 이벤트를 생성하지 않는다. U2-4.4에서 표면별 젖음과 잔류 이력을 소비한다.

[날씨와 표면 퇴적 계획](../World/WeatherAndSurfaceAccumulationPlan.md)의 눈·비와 같은 표면 상태를 사용한다. 첫 검증 장면은 DemoProject `03_NatureAndWater`의 상류 → 중앙 폭포 → RockFace와 하단 낙석 → 호수다. 기존 PBF로 먼저 검증하고 U3의 하천 흐름과 U4의 FLIP도 같은 접촉 형식을 쓰도록 한다.

**현재 경로와 경계**

- `ParticleFluidSimulationManager`가 지형·수면 높이와 장애물을 공급한다. `pbfSolveDeltaPosCS`는 관통을 보정하고 `pbfFinalizeVelocityCS`는 장애물 상대속도·접선 미끄러짐·비산 및 수면 흡수를 처리한다. 수면 접촉 마커는 `pbfWhitewaterSimCS`가 사용한다. 이 동작을 보존한다.
- SSFR은 화면의 입자 깊이·두께를 복원해 액체를 그린다. 충돌과 잔류 수분은 월드 시뮬레이션에서 생산한다. 화면을 돌리거나 SSFR 해상도를 바꿔도 접촉 이력이 유지되어야 한다. 유체 본체·Core Sheet·물보라가 같은 물을 중복 공급하지 않게 한다.

| 순서 | 작업과 책임 | 완료 기준 |
|---|---|---|
| 1. 표면 반응 통일 | 기본 메시·지형·ShaderGraph의 젖음과 적설을 맞춘다. `ShaderGraphSurfaceDomains.cpp`에서 Lit 재질의 퇴적 호출과 변경된 법선·셰이딩 모델 출력을 연결하고 기존 바위 그래프를 재생성한다. 비·눈은 하늘 노출을, 직접 닿은 물은 접촉량을 사용한다. | 지붕 아래 바위에는 눈·비가 차단되지만 폭포 물보라는 닿는다. 물 공급이 없으면 기존 재질이 유지된다. |
| 2. 유체 경계 | 물길과 겹치는 주요 암반에 Box·Sphere·Capsule 근사 충돌체를 둔다. 현재 볼륨당 `PBF_MAX_OBSTACLES = 16`을 고려해 작은 자갈은 묶거나 제외하고 움직이는 장애물의 자리를 확보한다. 지형 경사에서 높이 기울기로 접촉 법선을 구하고 중력의 접선 성분과 마찰로 배수를 검증한다. | 급경사에서 물이 아래로 흐르고 돌 앞에서 갈라진다. 돌을 옮기면 흐름이 바뀐다. 정지한 장애물 선택이 매 프레임 바뀌지 않는다. |
| 3. 접촉 전달 | GPU 최종 속도 처리에서 표면 ID, 월드 접점·법선, 상대 접선 속도, 충격량과 공급량을 제한된 버퍼에 모은다. 풀이 반복마다 기록하지 않는다. 느린 지속 접촉도 적시고 빠른 충돌에서만 U2 비산을 강화한다. 수면 착수는 기존 흡수·U2-3 피드백으로 보낸다. | 같은 접점은 합산하고 초과 건수를 기록한다. CPU 동기 읽기 없이 처리하며 입수 1회에 거품·파문이 중복 생성되지 않는다. |
| 4. 국소 젖음과 흘러내림 | 1차는 접점 반경·법선·표면 ID로 젖은 자국을 찍는다. 이후 지형은 타일 좌표, 절벽·겹친 바위는 수신체별 로컬 투영으로 물막을 저장한다. 중력을 표면에 투영해 물막을 낮은 곳으로 이송하고 균열에 잔류시킨다. 가장자리의 유출량만 낙수로 전환한다. | 바위 앞면의 물이 뒷면·다리 아래·같은 XZ의 다른 층에 번지지 않는다. 움직이는 물체를 따라 자국이 이동하고 제거·씬 교체 시 이력이 해제된다. |
| 5. 날씨·수체 결합 | 강·호수는 수면 높이와 경계 거리로 접촉대를 만든다. 폭포 직접 접촉과 비산은 별도 3D 위치로 더한다. 물막과 흡수 수분을 구분해 젖은 색·거칠기·흐르는 법선을 적용한다. 적설은 물길에서 감소하고 녹은 양만 수분에 더한다. | 방류를 멈추면 얇은 물줄기부터 사라지고 균열이 늦게 마른다. 공급·유출·증발을 시간 기준으로 계산해 프레임률에 따른 차이와 무한 재방출을 막는다. |
| 6. SSFR 합성 | 불투명 장면 깊이로 바위 뒤의 액체를 가리고 접촉부에서 두께·굴절·거품을 조절한다. 물막 셰이딩과 자유 액체의 반사·흡수 중복을 점검한다. | 근접·원경·카메라 이동 중 관통, 밝은 테두리, 수면 틈, TAA 잔상과 깜빡임을 비교한다. |

**측정** — 같은 카메라·입자 수·날씨·해상도에서 기존 경로, 충돌 추가, 물막 추가, SSFR 합성 변경을 따로 비교한다. 각 300프레임의 GPU 평균·p95, PBF·ParticleFluidSSFR·Geometry 시간, VRAM, 접촉 누락과 버퍼 초과를 남긴다. 비활성 시 전용 패스와 버퍼를 생략한다. 물막 해상도·갱신 주기·장애물 상한 확대는 측정 후 결정한다.

---

### Phase U3: GPU Multi-Cascade FFT 오션 · 클립맵 그리드 · GPU 2D SWE (Track 3)
수면 파도와 계곡물/로컬 풀의 물리적 움직임 자체를 근본적으로 업그레이드한다.

| 하위 단계 | 범위 및 핵심 구현 | 주요 대상 파일 |
| --- | --- | --- |
| **U3-1**<br>GPU Multi-Cascade FFT 오션 | - Compute Shader 기반 **JONSWAP/TMA 스펙트럼 + Stockham/Cooley-Tukey Radix-2 2D IFFT** (`256² × 3` 캐스케이드: 예 `250m` 대파도 / `45m` 중파도 / `8m` 잔물결).<br>- 캐스케이드별 출력: 변위(`RGBA16F`: `dx, dy, dz, unused`) + 기울기·야코비안(`RGBA16F`: `sx, sz, J, slopeVar`).<br>- `WaterRenderingRebuildPlan.md` 4절 계약대로 `EvaluateWaterSurface` 내부 구현을 FFT 텍스처 샘플링으로 교체(기존 12-Gerstner는 비Compute 백엔드 폴백 또는 부력 저주파 근사용으로 유지).<br>- CPU 부력(`WaterSurface.h`): 스펙트럼 상위 저주파 성분만 평가(GPU 리드백 없음, 오차 상한 문서화 및 `WaterSurfaceCheck` 검증). | 신규 `OceanFftManager.h/.cpp`, `oceanFftSpectrumCS.hlsl`, `oceanFftButterflyCS.hlsl`, `oceanFftCombineCS.hlsl`, `waterSurface.hlsli` |
| **U3-2**<br>카메라 추종 클립맵/CDLOD 바다 그리드 | - 정적 128분할 `WaterGridMesh`를 대체하는 **카메라 중심 동심원 클립맵(Clipmap) 그리드**(`WaterRenderingRebuildPlan.md` 3.11절 C안).<br>- 근거리 5~10cm 정밀 변위, 원거리 2~4km까지 자연스러운 LOD 전환(Morph 블렌딩으로 팝핑 0%, 경계 컬링 보정). | `TerrainSystem.cpp`, `waterSurfaceVertex.hlsli`, 신규 `OceanClipmapMesh.h/.cpp` |
| **U3-3**<br>GPU 2D Shallow Water (`VW2`) | - CPU `ShallowWaterSolver`를 **GPU Compute 2D SWE (`256²~512²` 카메라/볼륨 중심 활성 윈도우)**로 전환.<br>- 입력: 지형 높이맵 + 씬 `ColliderComponent`/캐릭터/구체 변위장.<br>- 출력: `Depth + Velocity` (`RGBA16F`) 2D 텍스처 → 수면 셰이더 변위/흐름, 거품 이류(`U1-4`), 스플래시 트리거(`U2-1`)에 직결.<br>- 레퍼런스 3번(바위 우회 계곡물)과 레퍼런스 1번의 경량 2.5D 인터랙티브 풀 구현. | `ShallowWaterSolver.h/.cpp`, 신규 `shallowWaterGpuCS.hlsl`, `waterSurfacePS.hlsl` |

---

### Phase U4: 하드웨어 이방성 SSFR & 로컬 3D FLIP 솔버 (`VW5`, Track 4)
레퍼런스 1·2번 수준의 근거리 히어로 3D 볼류메트릭 액체(수조·도섭·폭포)를 완성하는 최종 단계다.

| 하위 단계 | 범위 및 핵심 구현 | 주요 대상 파일 |
| --- | --- | --- |
| **U4-1**<br>하드웨어 래스터 이방성 SSFR + Curvature Flow | - Compute `InterlockedMin` 소프트웨어 스플래팅(`pbfSsfrSplatCS`)을 **하드웨어 그래픽스 패스(Instanced Point/Quad → `D32_FLOAT` Depth + Additive `R16G16F` Thickness/Foam)**로 전환.<br>- **이방성 커널(Anisotropic Covariance Ellipsoids, Yu & Turk 2013)**: 이웃 입자 공분산 행렬의 고유값/주축을 계산해 얇은 액체 시트와 스트림을 구슬짐 없이 매끄럽게 연결.<br>- 단순 10px Bilateral 블러를 **Narrow-Range Curvature Flow(2~4회 반복)**로 교체해 실루엣은 날카롭고 표면은 유리처럼 매끈하게 재구성.<br>- 입자 예산 `64K → 128K~256K` 확장 가능. | `ParticleFluidSimulationManager.cpp`, 신규 `pbfAnisotropyCS.hlsl`, `pbfSsfrRasterVS/PS.hlsl`, `pbfCurvatureFlowCS.hlsl` |
| **U4-2**<br>로컬 3D FLIP / APIC 솔버 (`VW5`) | - 기존 `FluidSimulationManager`의 3D 오일러 격자 압력 투영 인프라(`fluidDivergenceCS`, `fluidPressureJacobiCS`, `fluidProjectCS`)와 라그랑주 입자(`ParticleFluidVolume`)를 결합한 **하이브리드 3D PIC/FLIP(또는 APIC)** 솔버 신설:<br>  1. `P2G`: 입자 속도·질량을 MAC Staggered Grid(`64³~128³`)에 스플래팅.<br>  2. `Extrapolate & Boundary`: 지형 높이맵·`ColliderComponent`·도섭 캐릭터 SDF를 솔리드 경계 조건으로 적용.<br>  3. `Pressure Projection`: 비압축성 압력 계산(Multigrid 또는 Red-Black SOR/Jacobi + Free-Surface Dirichlet 경계).<br>  4. `G2P & Advect`: PIC/FLIP 속도 보간(`flipRatio ≈ 0.95~0.98`) + RK2 입자 이류 + 충돌 처리.<br>  5. `Whitewater Classify`: Trapped Air · Wave Crest · Kinetic Energy 기반으로 `U2` 공용 스플래시 버퍼에 방출.<br>- `ParticleFluidVolumeComponent::SolverMode` (`PBF` / `FLIP3D`) 선택 제공(폭포/경량은 PBF, 히어로 수조/도섭은 FLIP3D). | 신규 `FlipFluidSolver.h/.cpp`, `flipP2GCS.hlsl`, `flipPressureCS.hlsl`, `flipG2PCS.hlsl`, `ParticleFluidVolumeComponent.h` |
| **U4-3**<br>고해상도 표면 재구성 (`128³` Narrow-Band SDF) | - `pbfSplatSdfCS`의 `64³` 전영역 격자 한계를 해소하기 위해 활성 입자 주변 블록만 갱신하는 **`128³` Narrow-Band SDF**(또는 선택적 GPU Marching Cubes)로 확장 → 근거리 수조 단면·메니스커스·슬라임 합체/분열의 날카로운 디테일 확보. | `pbfSplatSdfCS.hlsl`, `ParticleFluidSimulationManager.cpp` |

---

## 5. 자원·바인딩 및 GPU 성능 예산 계약

### 5.1 바인딩 및 ABI 원칙 (`BINDING_LAYOUT.md` 준수)
- 신규 텍스처(FFT 캐스케이드 6장, SWE 높이/유속, 이방성 SSFR 타깃, 다채널 거품, 8×8 플립북 등)는 `space3` 24슬롯을 잠식하지 않고 **`space4` Bindless(`t0..`, `RHI::GetBindlessIndex`)**로 전달하는 것을 기본 원칙으로 한다.
- 컴포넌트 신규 필드는 모두 `ALLOW_MISSING` 기본값으로 직렬화 하위 호환을 보장하며, 에디터 표시 문구는 **`Engine.csv` 로캘 원본**에 등록한다(JSON 직접 수정 금지).
- 공개 구조체 크기 변경 시 C++ 모듈 DLL 재빌드와 `static_assert(sizeof(...))` 정합 검증을 포함한다.

### 5.2 목표 GPU 비용 예산 (RTX 4090, 1440p 기준, Release 측정 목표)

| 영역 | 세부 패스 | 목표 GPU 예산 | 비고 |
| --- | --- | --- | --- |
| **수면·파도 (U1+U3)** | FFT 3-Cascade (`256²×3`) | `≤ 0.4 ms` | Compute |
| | Foam Advection + Wake/SWE (`512²`) | `≤ 0.4 ms` | 활성 원천/수체 존재 시만 |
| | Single-Layer Water + RT반사/SSR + 입체 거품 | `≤ 1.2 ms` | TAA 이전 패스 |
| **스플래시 (U2)** | Whitewater Sim (`16K~32K`) + Render | `≤ 0.6 ms` | Droplet + Splash + Mist |
| **3D 히어로 액체 (U4)** | 3D FLIP (`96³~128³` Grid + `128K` 입자) | `≤ 2.2 ms` | 로컬 활성 볼륨 존재 시만 |
| | 하드웨어 이방성 SSFR + Curvature Flow + 합성 | `≤ 1.0 ms` | 비활성 시 비용 `0 ms` |
| **합계 상한** | 바다+스플래시 일반 씬 / 히어로 3D FLIP 씬 | `≤ 2.6 ms` / `≤ 5.8 ms` | `MetricsPanel` 300프레임 계측 |

---

## 6. 단계별 검증 기준 (정적 · CTest · 실환경)

| 단계 | 자동 테스트 (CTest) | 실환경 시각 검증 (기준 씬 비교 캡처) | 성능·안정성 기준 |
| --- | --- | --- | --- |
| **U0** | 기존 `WaterSurfaceCheck`, `ParticleFluidCheck`, `TerrainDataCheck` 기준 통과 | `BL_Water`, `BL_WaterWake`, `NatureValley`, `BL_LiquidTank` 기준 샷 저장 | 기준 GPU ms 표 기록 |
| **U1** | 바인딩/리플렉션 체크, `WaterSurfaceCheck`, `ParticleFluidCheck` | ① TAA ON 상태에서 물결 스페큘러·SSFR·Whitewater 앨리어싱 감소<br>② 수면에 바위·배·캐릭터 RT반사/SSR 정상 표시<br>③ 역광 파도 마루 에메랄드 SSS 확인<br>④ 그림자 속 바닥에 가짜 커스틱 없음<br>⑤ 거품 3단계 분해(크림→레이스→방울)·법선/젖은 반짝임·Curl 와류 이류 확인<br>⑥ `ClearLiquid` 3D 액체 유리 광택 복원 | D3D12/Vulkan 검증 오류 0건, U1 추가 비용 `≤ 1.0 ms` |
| **U2** | Whitewater 스폰 링·수면 피드백 단위 검사 | ① 쇄파·배 입수·바위 충돌·폭포에서 선명한 Droplet/Streak 비산<br>② 도장/흐린 연기 느낌 해소<br>③ 낙하 방울 착수 시 수면 거품 링·파문 생성 확인 | `16K` Whitewater `≤ 0.6 ms` |
| **U3** | FFT 스펙트럼 분산/에너지 보존 검사, 부력 오차 허용 범위 검사, GPU SWE 질량 보존 검사 | ① 근거리 파도 실루엣·다중 스케일 간섭·야코비안 거품<br>② 카메라 이동 시 클립맵 팝핑·틈 없음<br>③ 바위 계곡물 우회 흐름 및 구체 상호작용 풀 확인 | FFT+클립맵+SWE 합계 `≤ 1.5 ms` |
| **U4** | FLIP 비압축성·부피 보존·경계 충돌 검사, 이방성 공분산 NaN/퇴화 방어 검사 | ① `BL_LiquidTank`에서 구체/캐릭터 도섭 시 날카로운 출렁임·왕관·물방울·두께 SSS<br>② SSFR 젤리/구슬짐 및 깊이 할로 0%<br>③ 수조 단면 메니스커스·굴절 선명도 확인 | FLIP+SSFR 합계 `≤ 3.2 ms` (128K 입자 기준) |

---

## 7. 설계 결정 반영 현황 및 잔여 미결 항목 (Decisions Status)

| ID | 결정 항목 | 채택 내용 및 현재 반영 상태 | 상태 |
| --- | --- | --- | --- |
| **WL-01** | 레거시 물 경로 및 `AtmosphereEffect` 액체 코드 처리 | `e762848e`(2026-12-25)에서 `AtmosphereEffect`의 3D 입자 액체(`ResolveLiquidSdf`/`ResolveLiquidSsfr`, `pbfCoreSheet`, `pbfWhitewater`, 커스텀 액체 그래프)를 `DeferredSceneRenderer`의 Pre-TAA `LiquidSurfacePass`로 완전 적출 완료(`AtmosphereParams` `1,472B → 1,216B`, `liquidSurfaceCompositePS` 512B 독립). 구형 `waterPS`/`oceanVS/PS`/`waveVS/PS` 폐기 시점만 후속 정리 대상. | **3D 액체 적출 완료 (`e762848e`)** · 구형 수면 셰이더 폐기 후속 |
| **WL-02** | 진행 순서 및 우선 트랙 | Stage 3 코어(`d64ba2af`) 및 `U2-4.1~4.3` 이후, 2026-12-25에 **Track A (`U1-1` Pre-TAA `LiquidSurfacePass`, `U1-3` `AppearanceProfile`/광택 복원, `U1-2` 반해상도 DXR 수면 반사 + RT→SSR→Sky 3단 폴백, `e762848e`)**와 **Track B (`U3-1` GPU OceanFFT `0.033 ms`, `U3-3` GPU ShallowWater2D `0.004 ms`, 지형 DXR TLAS 반사 + SSR 절벽 클리핑 `b0fed04e`, `U3-2` 카메라 추종 `OceanClipmapMesh`)**를 실파이프라인에 완료·CTest/MCP 검증함. 차기 트랙은 **Track C (Phase 4 AAA 패스: VSM / ReSTIR / Meshlet 실배선)**. | **Track A · Track B 완료 (`e762848e`~`b0fed04e`+)** · Track C 착수 |
| **WL-03** | 백엔드 지원 범위 | `ArchitectureQualityOverhaulPlan.md`(Notion 44번) 트레이드오프 1번과 통합 확정 — **DX12 + Vulkan 1.3**(Slang DXIL/SPIR-V 단일 빌드)을 1급 대상으로 하고 WebGPU/SDLGPU는 경량·호환 계층으로 분리. | **확정 완료 (2026-12-19)** |
| **WL-04** | 스플래시 플립북 및 다채널 거품 에셋 제작 방식 | `generate_water_foam_caustics.py` 절차적 스크립트 고도화로 다채널 `WaterFoamCaustics.png`를 1차 갱신(`38f87a7b`). 8×8 Optical Flow 스플래시 플립북 및 DCC(Blender/Houdini) 베이킹 교체는 `WaterSplashManager`(`U2-1/U2-2`) 본구현 시 확정. | 다채널 거품 스크립트 우선 적용 · 8×8 베이킹 후속 |
