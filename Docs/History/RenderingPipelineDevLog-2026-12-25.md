# BamEngine 차세대 렌더링 파이프라인 기술 총람 및 개발 로그 (2026-12-25)

본 문서는 BamEngine의 최근 그래픽스·렌더링 고도화(Track A / Track B / Track C-1·C-2·C-3 및 경계·최적화 검수)에 포함된 **보유 기술 목록, 각 변경의 적용 이유(Why), 구현 방식(How), 실측 효과(Impact), CVar·파일 진입점, 잔여 과제**를 한곳에서 추적하기 위한 엔지니어링 개발 로그다.

- **기준 커밋**: `db99c233` (`main`, 2026-12-25) → 후속 2026-12-26 폭포 PBF/해안선 SDF 및 수면·유체 품질 6대 기능 확장 반영
- **검증 환경**: Windows 11 · NVIDIA GeForce RTX 4090 (드라이버 `621.47`) · DirectX 12 · `x64-ninja-release` (`1920×1080`)
- **외부 독자용 기술 블로그**: [NextGenRenderingTechBlog-2026-12-25.md](../Technical/Render/NextGenRenderingTechBlog-2026-12-25.md)
- **원본 일지·ABI 계약**: [ImplementationLog.md](ImplementationLog.md) · [BINDING_LAYOUT.md](../Shader/BINDING_LAYOUT.md)

---

## 1. 보유 차세대 렌더링 기술 카탈로그

| 영역 | 기술명 | 핵심 원리 | 주요 진입 파일 | 제어 CVar (기본값) | 실측 GPU 비용 (`1080p` DX12) | 검증 상태 |
| --- | --- | --- | --- | --- | --- | --- |
| **수면·액체 (Track A)** | Pre-TAA `LiquidSurfacePass` | PBF/SSFR/CoreSheet/Whitewater를 TAA 이전 전용 패스로 적출, `_LiquidSceneCopy` 보존 | `DeferredSceneLiquid.cpp`, `liquidSurfaceCompositePS.hlsl` | 활성 볼륨 자동 활성화 | `0.46 ~ 1.08 ms` | 빌드·CTest·MCP 실측 완료 |
| **수면·액체 (Track A)** | `AppearanceProfile` 분리 | `ClearLiquid`(맑은 유리/광택) vs `AeratedWaterfall`(폭포 백화) 파라미터 분리 | `ParticleFluidVolumeComponent.h`, `ParticleFluidSimulationManager.cpp` | 컴포넌트 속성 | 패스 내 분기 | 빌드·CTest·MCP 실측 완료 |
| **수면·액체 (Track A/B)** | 반해상도 DXR 수면 반사 + 지형 TLAS | `cs_6_5` RayQuery(`W/2×H/2`) + 지형 반사 전용 BLAS/TLAS + `RT → SSR → SkyView/IBL` 3단 폴백 | `waterRaytracedReflectionRTCS.hlsl`, `TerrainSystem.cpp`, `waterSurfacePS.hlsl` | `r.Raytracing.TerrainReflections` (`true`) | `0.072 ms` (`960×540`) | 빌드·CTest·MCP 실측 완료 |
| **수면·액체 (Track B)** | GPU OceanFFT (`U3-1`) | Phillips 스펙트럼 + Stockham Radix-2 IFFT Compute (`space4` Bindless 전달) | `OceanFFTSolver.{h,cpp}`, `oceanSpectrumCS.hlsl`, `oceanFftCS.hlsl` | `r.Water.OceanFFT` (`true`), `Blend` (`0.65`), `Resolution` (`128`) | `0.034 ms` (`128×128`) | 빌드·CTest·MCP 실측 완료 |
| **수면·액체 (Track B)** | GPU ShallowWater2D (`U3-3`) | 2D 천수 방정식 Compute + 해안선 장애물 마킹 + 4코너 쌍선형 기울기 + `WaterWake` 블렌드 | `ShallowWater2DSolver.{h,cpp}`, `shallowWater2DCS.hlsl` | `r.Water.ShallowWater2D` (`true`) | `0.004 ms` (`64×64`) | 빌드·CTest·MCP 실측 완료 |
| **수면·액체 (Track B)** | `OceanClipmapMesh` (`U3-2`) | 카메라 추종 동심원 LOD(2:1 팬 스티칭, 1mm 공유 정점, 0 T-junction 매니폴드) | `OceanClipmapMesh.{h,cpp}`, `TerrainSystem.cpp` | `r.Water.OceanClipmap` (`true`), `MinExtent` (`160.0`) | 2,000m 바다 `< 60k` 삼각형 | 빌드·`UnifiedWaterCheck` 통과 |
| **수면·액체 (6-Feature #1)** | 호수·착수부 고밀도 클립맵 | `MakeLakeConfig` AABB 클리핑 + 폭포 착수부 포커스 LOD(`0.15~0.25m`) + 스커트 아웃라인 | `OceanClipmapMesh.{h,cpp}`, `TerrainSystem.cpp` | `r.Water.LakeClipmap` (`true`), `LakeClipmapMinSpacing` (`0.20`) | 실측 대기 | 작성·스웜 2라운드 정적 감사(`verifier`) 통과, `engine-schema.json`/`Engine.csv` 추출 반영 — CTest·MCP 실환경 GPU 검증 대기 |
| **수면·액체 (6-Feature #2)** | 통합 GPU 스플래시 & 8×8 Optical Flow (`U2-1..3`) | 4원천 단일 GPU 풀 + 8×8 옵티컬 플로우 플립북(내장 512² 절차적 폴백) + SWE 낙하 피드백 | `WaterSplashSystem.{h,cpp}`, `waterSplash{SimCS,VS,PS}.hlsl`, `pbfWhitewaterPS.hlsl` | `r.Water.Splash` (`true`), `SplashMaxParticles` (`4096`) | 실측 대기 (OFF/유휴 `0 ms`) | 작성·스웜 2라운드 정적 감사(`verifier`) 통과 — CTest·MCP 실환경 GPU 검증 대기 |
| **수면·액체 (6-Feature #3)** | 해안선·폭포 바위 수막 (`U2-4.4..6`) | 중력 정렬 트라이플래너 애니메이션 물줄기·러프니스 억제·ShoreSDF 연동(`lightingPS`) | `surfaceWetness.hlsli`, `lightingPS.hlsl`, `DeferredSceneLighting.cpp` | `r.Water.WetnessFilm` (`true`), `WetnessFilmStrength` (`1.0`) | 실측 대기 (OFF 조기 탈출) | 작성·스웜 2라운드 정적 감사(`verifier`) 통과 — CTest·MCP 실환경 GPU 검증 대기 |
| **수면·액체 (6-Feature #4)** | 강 유속장 베이크 (`RiverFlowFieldBaker`) | River 스플라인 → `256² RG16F` 유속장 베이크 → 거품(`space4`)·항적(`t20`)·수면 이류 | `RiverFlowFieldBaker.{h,cpp}`, `waterFoamHistoryCS/waterWakeCS/waterSurfacePS.hlsl` | `r.Water.RiverFlowField` (`true`), `RiverFlowStrength` (`1.0`) | 실측 대기 (비강 씬 `0 VRAM / 0 ms`) | 작성·스웜 2라운드 정적 감사(`verifier`) 통과 — CTest·MCP 실환경 GPU 검증 대기 |
| **수중 렌더링 (6-Feature #5)** | 수중 광학 업그레이드 | 스넬의 창(~48.6° 전반사) + 이중 해저 커스틱 + 반해상도 시간 누적 볼류메트릭 빛줄기 | `AtmosphereEffect.{h,cpp}`, `underwaterGodRaysCS.hlsl`, `postProcessAtmospherePS.hlsl` | `r.Underwater.SnellsWindow/Caustics/GodRays` (`true`), `GodRaysIntensity` (`1.0`) | 실측 대기 (수면 위 `0 VRAM / 0 ms`) | 작성·스웜 2라운드 정적 감사(`verifier`) 통과 — CTest·MCP 실환경 GPU 검증 대기 |
| **히어로 유체 (6-Feature #6)** | Opt-In Hero Fluid (`U4-1..3`) | 이방성 SSFR(3×3 Jacobi) + 로컬 3D MAC APIC/FLIP + `128³ R16F` 로컬 충돌 SDF | `HeroFluidFlipSolver.{h,cpp}`, `ParticleFluidSimulationManager.{h,cpp}`, `pbfAnisotropyCS`/`flipApic*CS`/`heroFluidSdf128CS.hlsl` | `r.Fluid.HeroAnisotropicSsfr`/`HeroLocalFlipApic`/`HeroHighResSdf128` (`false`), `HeroFlipRatio` (`0.95`) | 실측 대기 (기본 OFF `0 VRAM / 0 ms`) | 작성·스웜 2라운드 정적 감사(`verifier`) 통과, `engine-schema.json`/`Engine.csv` 추출 반영 — CTest·MCP 실환경 GPU 검증 대기 |
| **전역 조명 (Track C-1)** | ReSTIR DI / GI | 시공간 Weighted Reservoir Sampling (`Temporal → Spatial → GI → Lighting` Bindless 합성) | `ReSTIRManager.{h,cpp}`, `restir*.hlsl`, `DeferredSceneLighting.cpp` | `r.ReSTIR.Enabled` (`false`), `EnableDI/GI`, `GIBlend`, `DIBlend`, `DebugView` | `+1.02 ms` (`04_Sponza`, 82 FPS) | 빌드·CTest·MCP·DX12 Debug 완료 |
| **그림자 (Track C-2)** | Virtual Shadow Maps (VSM) | 16K 클립맵(7레벨) + 로컬 광원 가상 페이지 테이블 + 1,024장 영속 `4096²` 물리 풀 + 정적 캐싱 | `VirtualShadowMapManager.{h,cpp}`, `vsm*.hlsl`, `DeferredSceneRenderer.cpp` | `r.VSM.Enabled` (`false`), `MaxPhysicalPages` (`1024`), `MaxDirtyPagesPerFrame` (`16`), `PcfRadius` (`1.5`), `DebugView` | 래스터 **`0.000 ms`** (수렴 후) + 리졸브 `0.397 ms` | 빌드·CTest·MCP 실측 완료 |
| **지오메트리 (Track C-3)** | Meshlet + GPU Cull + Visibility Buffer | `meshoptimizer` 메시렛 + Frustum/Cone/Hi-Z Compute 컬링 + Vertex-Pulling 단일 간접 드로우(`R32_UINT`) + 바리센트릭 리졸브 | `VisibilityBufferRenderer.{h,cpp}`, `meshletCullCS.hlsl`, `visibilityBuffer*.hlsl` | `r.VisibilityBuffer.Enabled` (`false`), `DebugView` (`0..4`), `ConeCulling`, `HiZCulling` | 컬링+래스터 `1.903 ms` + 리졸브 `0.686 ms` | 빌드·CTest·MCP 실측 완료 |

---

## 2. 2026-12-25 커밋 타임라인

| 커밋 SHA | 영역 | 핵심 요약 |
| --- | --- | --- |
| `e762848e` | Track A | Pre-TAA `LiquidSurfacePass` 적출(`U1-1`), `AppearanceProfile` 광택 복원(`U1-3`), 반해상도 DXR 수면 반사 3단 폴백(`U1-2`) |
| `3da1f81f` | Track A Docs | Track A 구현·MCP 실측 기록 동기화 |
| `f1b3c971` | Track B | GPU `OceanFFT`(`U3-1`) 및 `ShallowWater2D`(`U3-3`) 라이브 배선, 검수 결함 7건 조치, CVar 4종 등록 |
| `7e41c402` | Boundary | `Engine`/`Editor`/`Client` 구체 RHI 헤더 격리, `RHI::WaitForGPU()` 승격, `BAM_EDITOR` vtable ABI 정합화, 접근자 캡슐화 |
| `b0fed04e` | Track B RT | 지형 `ColorBake` 기반 DXR 반사 전용 BLAS/TLAS 등록(`r.Raytracing.TerrainReflections`) + 비-RT 수면 SSR 상단 절벽 클리핑 |
| `65cce9ee` | Track B | 카메라 추종 동심원 LOD `OceanClipmapMesh`(`U3-2`) 신설 및 `UnifiedWaterCheck` 매니폴드 검증 |
| `1f0ec221` | Track C-1 / DX12 | ReSTIR DI/GI 라이브 배선 + DX12 기저 결함 7건 수정(`--dx12-debug` 경고 0건) + `RF-01A/B` 4세션·Vulkan 분기 기록 |
| `eb34acd9` | Perf / Audit | 전체 최적화 정적 검수 7건 조치(PCH RHI 격리, 지형 RT 스레드 동기화·BLAS 즉시 회수, 수면 SSR `[branch]` 스킵, 톤매핑 불변식, ImGui 스크래치 재사용) |
| `1bdaedff` | Track C-1 / C-2 | ReSTIR GI 1-spp 스파클 마감 + Virtual Shadow Maps(VSM) 라이브 배선(Pass SRV 고갈·미할당 커버리지 해결) |
| `db99c233` | Track C-3 | Meshlet + GPU-Driven Culling + `R32_UINT` Visibility Buffer 단일 간접 드로우 파이프라인 라이브 배선 및 MCP 검증 |

---

## 3. Track별 상세 변경 분석 (Why / How / Impact)

### 3.1 Track A — 통합 수면·3D 입자 액체 파이프라인 (`e762848e`, `3da1f81f`)
- **Why**:
  - 3D 입자 유체가 `AtmosphereEffect` 후처리 안에 묶여 있어 TAA와 `ReactiveMask`를 적용받지 못하고, 대기 안개가 이중 적용됨.
  - 폭포용 거품 튜닝이 맑은 액체의 유리 굴절·GGX 스페큘러를 덮어 백화됨.
  - 수면 반사가 SSR/IBL에만 의존해 화면 밖 절벽·수목 반사가 끊김.
- **How**:
  - `AtmosphereEffect`에서 액체 소유권 및 `postProcessAtmospherePS.hlsl` 532줄 제거(`AtmosphereParams` `1,472B → 1,216B`). `DeferredSceneRenderer`에 `TranslucentDepth → LiquidSurfacePass → Distortion → TranslucentMotion → TAA` 순서 고정.
  - `EParticleFluidAppearanceProfile`(`ClearLiquid` / `AeratedWaterfall` / `Custom`) 및 `AerationStrength` 도입, `Engine.csv` 로캘 원본 6행 반영.
  - `waterRaytracedReflectionRTCS.hlsl`(`cs_6_5`, `W/2×H/2`, `RGBA16F`, `t19, space3`) 신설, `waterLighting.hlsli` 알파 가중 2×2 보간 + `waterSurfacePS`/`liquidSurfaceCompositePS`에 `RT → SSR → SkyView/IBL` 3단 폴백 연결.
- **Impact**:
  - `Scene View_Depth_WaterRaytracedReflection`: `0.084 ms GPU` (`960×540`), `LiquidSurfacePass`: `0.459 ~ 1.08 ms GPU`, RT ON/OFF 전환 시 `Warn/Error = 0`.

### 3.2 Track B — GPU OceanFFT · ShallowWater2D · 지형 TLAS 반사 · OceanClipmapMesh (`f1b3c971`, `b0fed04e`, `65cce9ee`)
- **Why**:
  - Gerstner 파도만으로는 사실적 광역 파랑 스펙트럼과 얕은 호수 장애물 파동 전파에 한계가 있음.
  - MCP 캡처에서 수면 반사에 지형이 누락되어 바위만 공중에 떠 보이는 결함 발견.
  - 광역 바다를 균일 그리드로 그리면 원거리 정점 낭비 또는 근거리 해상도 부족 발생.
- **How**:
  - `WaterLightingData`를 `1,056B → 1,104B`로 확장해 `OceanFFT`·`ShallowWater2D` `space4` Bindless 인덱스 전달.
  - `OceanFFTSolver::PrepareGpuResources`를 Submit 단계로 분리(`UploadTextureData` 렌더 패스 내 거절 준수), `1/sqrt(N)` + `0.5/sqrt(N)` 분할 정규화로 `RGBA16F` 오버플로 방지, `WaterFoamHistory` 이전 실행으로 거품-파도 마루 일치.
  - `ShallowWater2DSolver`에 `SampleTerrainHeightWorld` 해안선 장애물 자동 마킹 + 4코너 중앙 차분 쌍선형 기울기 + `edgeFade` 전환으로 3중 변위 제거.
  - `TerrainUtility::CreateRaytracedTerrainMesh(terrain, 128)`로 `HeightData` + `ColorBake` 반사 전용 메시를 구워 `RAYTRACING_MASK_REFLECTION | RAYTRACING_MASK_REFLECTION_SHADOW`로 TLAS 등록(섀도맵 독립).
  - `OceanClipmapMesh`: 2-to-1 팬 스티칭 + 1mm 공유 정점 + 스냅(`SnapCenterXZ`) + `R6c-3` 수심 베이킹 구현.
- **Impact**:
  - `OceanFFT`: **`0.034 ms GPU`**, `ShallowWater2D`: **`0.004 ms GPU`**.
  - 지형 TLAS 통합으로 바위 부양 현상 완전 해소 + 광선 조기 히트 종료로 `WaterRaytracedReflection` **`0.096 ms → 0.072 ms` (-25%)**.
  - `UnifiedWaterCheck::TestU3OceanClipmapMesh()` 전 에지 공유 횟수 2(0 T-junction) 및 2,000m 바다 `< 60k` 삼각형 통과.

### 3.3 경계 강화 및 정적 품질·최적화 검수 (`7e41c402`, `eb34acd9`)
- **Why**:
  - `Editor`/`Client`/`Plugins`에서 구체 DX12/Vulkan 플랫폼 헤더가 직접 포함되고, `Engine` `PUBLIC` 링크로 SDK가 전이되며, 지형 RT 메시 교체 시 스레드 경합·BLAS 3,600프레임 지연 회수·수면 중복 SSR 비용이 존재.
- **How**:
  - `RHI::WaitForGPU()` 승격, `RHIDesc` 단일화, 불투명 ImGui/Spout2 인터롭으로 `Engine` `PUBLIC` include `78 → 73`, 네이티브 타깃 구체 RHI include **0건**, `BAM_ENGINE_INTERNAL_RHI_HEADERS`로 PCH 격리.
  - `TerrainColorBake` `std::atomic<uint64>` 동기화, `RaytracingSceneManager::InvalidateBottomLevel` 즉시 회수, `0.25s` 스컬프팅 디바운스, `256`-엔트리 sRGB→Linear LUT.
  - `waterSurfacePS.hlsl`에서 `rtWeight < 0.995f` `[branch]` 게이트로 40-tap SSR 중복 실행 차단, `PostProcessPipeline` `ToneMapping` 순서 불변식 강제, `ImGuiManager` 스크래치 벡터 재사용.
- **Impact**:
  - `audit_architecture.py` (`Engine → Editor` 0건), `audit_layer_boundaries.py` (`LAY-01/02/05/06/07` 0건), 전체 CTest 통과.

### 3.4 Track C-1 — ReSTIR DI/GI 라이브 배선 및 DX12 결함 7건 수정 (`1f0ec221`, `1bdaedff`)
- **Why**:
  - 기존 ReSTIR 구현이 CPU 테스트/독립 셰이더에 머물러 있어 실파이프라인 검증이 필요했고, 배선 과정에서 DX12 기저 버그와 1-spp GI 스파클이 드러남.
- **How**:
  - `DeferredLightingPassData` `656B → 672B` 확장(`ReSTIRIndirectTex/DirectTex/GIBlend/DIBlendAndDebug`), `r.ReSTIR.*` 6종 CVar 등록.
  - DX12 수정: `t8/t9` 동적 `GetStride()` 반영 + `m_PassTableCache` 해시, `lightingPS` `t0(space1)` `TEXTURE3D` null SRV 보강, `DirectX12Texture::Free()` `DeferDescriptorFree` 지연 해제, `PrevSceneColorTex` `t12/t13` 이동, 명시적 `ShaderResource` 전이.
  - `ReSTIRPrevCameraData`(80B) 재투영으로 정적 픽셀 3중 쉬머 해소.
  - `restirGiResampleCS.hlsl`: `SampleCosineHemisphere` `u.x <= 0.96` + `PDF >= 0.05` + 뒷면 이미터 배제 + `outSamplePdf = max(ndotwi, 0.15) / PI`로 1-spp 파이어플라이 완전 제거.
- **Impact**:
  - `04_SponzaGIAndVSM` **82 FPS** (`+1.02 ms GPU`), `--dx12-debug` 경고/오류 **0건**, OFF 시 **747 MB VRAM** 즉시 회수, `restir_gi_after_fix.png` 스파클 0 확인.

### 3.5 Track C-2 — Virtual Shadow Maps (VSM) 라이브 배선 (`1bdaedff`)
- **Why**:
  - 정적 씬에서도 매 프레임 `10~14 ms`를 소비하는 CSM 병목을 영속 물리 페이지 캐싱으로 해소하고 16K 가상 그림자 해상도 기반을 확보하기 위함.
- **How**:
  - 메타데이터 3종(`ClipmapLevels[8]`, `LocalLights[32]`, `VirtualMaps[128]`)을 단일 `13,184 B` `ByteAddressBuffer`(`t6, space3`)로 패킹해 DX12/Vulkan/WebGPU 슬롯 호환 확보.
  - `vsmClearPageVS.hlsl`(`128×128` 타일 깊이만 `1.0` 클리어), `vsmClearRequestsCS.hlsl`, `vsmMarkPagesCS.hlsl`(2레벨 동시 마킹), `vsmResolveShadowCS.hlsl`(미캐시 페이지 상위 폴백 + 9-tap PCF) 연결.
  - `DeferredLightingPassData` `672B → 688B` 확장(`VSMShadowMaskTex`, `VSMFlagsAndDebug`), 0-stall 링 리드백 + 거친 클립맵 우선 정렬 할당(`ClipmapBaseWorldExtent=32m`, `FootprintScale=0.40`).
  - `Renderer::RenderShadowCastersFromPass(..., includeFoliage = false)`로 타일 루프 내 `CullFoliage` Compute 반복 호출에 의한 Pass SRV 테이블 고갈 차단.
- **Impact**:
  - 워밍업 `4.089 ms` → 정적 캐시 수렴 후 **`Scene View_ShadowPass_VSM: 0.000 ms GPU`** (레거시 `10.797 ms` 대비), `VSMMarkAndResolve: 0.397 ms GPU`, 100% 화면 커버리지, `Warn/Error = 0`.

### 3.6 Track C-3 — Meshlet + GPU-Driven Culling + Visibility Buffer (`db99c233`)
- **Why**:
  - 고밀도 메시의 G-Buffer 오버드로우와 CPU 드로우콜 병목을 줄이면서, DX12 Mesh Shader 종속 없이 DX12·Vulkan·WebGPU 공통으로 동작하는 차세대 가시성 버퍼 경로를 실파이프라인에 확보하기 위함.
- **How**:
  - `VisibilityBufferRenderer`에 `(Mesh*, GeometryVersion)` 지연 정적 메시렛 풀 캐시(통합 `ByteAddressBuffer`, 정상 상태 0 B/frame 업로드, 더티 시 `DeferRelease` 기반 안전 재생성) 구현.
  - `visibilityBufferArgsInitCS` → `meshletCullCS`(Frustum + Backface Normal-Cone + 직전 프레임 8×8 Max-Depth Hi-Z) → `visibilityBufferVS`/`PS` **Vertex-Pulling 단일 `DrawIndexedInstancedIndirect`** (`t0, space2` 가시 큐 + `space5` Bindless 버퍼, `R32_UINT` 출력).
  - `DeferredSceneRenderer::SubmitVisibilityBufferPass`: `GeometryPass` 직후 `prePassDepthCopy`로 지형 포함 깊이 복사 + `R32_UINT` 클리어 + `ECompareOp::LessOrEqual` 테스트.
  - `DeferredSceneLighting.cpp` `8-2e`: `visibilityBufferResolveCS` 원근 보정 바리센트릭 + UV 편미분 + 디버그 뷰 1~4 평가 후 `LightingPassData` 기존 `VSMPadding[2]`(오프셋 680/684, **688B 유지**)로 `lightingPS`에 합성.
- **Impact**:
  - `Scene View_GeometryPass_VisibilityBuffer`: **CPU `0.168 ms` / GPU `1.903 ms`** (기존 `GeometryPass`: `12.761 ms`).
  - `Scene View_Depth_VisibilityBufferResolve`: **CPU `0.007 ms` / GPU `0.686 ms`**.
  - `DebugView 1/2/3/4/0` 시각 정합 확인, OFF 복귀 시 0 VRAM / 0 ms, `Warn/Error/Fatal: 0건`.

### 3.7 폭포 PBF 물리·GPU 실제 수면 접촉점 스플랫·2D 해안선 SDF (2026-12-26)
- **Why**: 폭포 PBF 스폰 첫 프레임 초기 속도 소거 및 상류 강 수면 오인, CPU 단일 타원 폭포 착수 근사와 호수 절벽 앞 파동 투과 문제를 해소하기 위함.
- **How**: `pbfPredictCS` 스폰 프레임 예측 전진, `pbfWaterImpactCS`(`128×128 R32_UINT`, `t12, space3`) 5×5 원자 스플랫, `EnsureWaterShoreSdf`(`256×256 RGBA32F` Exact 2D EDT, `WaterLightingData` `1,136 B` / `t17, space3`), `WaterFoamHistory` `1024²(256 m)` 확장 적용.
- **Impact**: `WaterFoamHistory: 0.014 ms`, `WaterWake: 0.019 ms`, `ParticleFluidPBF: 0.404 ms`, `ParticleFluidSSFR: 0.217 ms`, `Warn/Error: 0건` 확인(1024² 1줄 확장은 다음 빌드 검증 예정).

### 3.8 수면·유체 품질 6대 기능 확장 — 호수 클립맵·스플래시·수막·강 유속장·수중 광학·Hero Fluid Opt-In (2026-12-26)
- **Why**:
  - 기존 `OceanClipmapMesh`는 `160 m` 이상 바다에만 적용되어 중소형 호수와 폭포 착수부가 저밀도 균일 격자에 머물렀고, 4개 원천(폭포·부력·캐릭터·쇄파)의 스플래시와 해안·폭포 암벽의 동적 수막, 곡선 강 유속장 이류, 수중 스넬의 창·해저 커스틱·볼류메트릭 빛줄기, 히어로 샷용 고급 입자 유체(이방성 SSFR·로컬 FLIP/APIC·128³ 충돌 SDF)가 빠져 있었다.
- **How**:
  - **(1) 호수 고밀도 클립맵**: `OceanClipmapMesh::MakeLakeConfig`와 AABB 클리핑·폭포 착수부 포커스 LOD 오버라이드·스커트 아웃라인(`OuterOutline`)을 `TerrainSystem.cpp`에 연결하고 `UnifiedWaterCheck.cpp`에 `TestLakeClipmapAABBManifold`를 추가했다.
  - **(2) 통합 GPU 스플래시 (`U2-1..3`)**: `WaterSplashSystem` + `waterSplash{SimCS,VS,PS}.hlsl`(단일 64 B 입자 풀, 내장 512×512 8×8 Optical Flow 절차적 폴백 아틀라스)을 `WaterSplashPass`(DSV 없는 AlphaBlend, `LiquidSurfacePass` 직후·`Distortion`/`TAA` 이전)에 배선하고 `CollectReturnImpulses`로 `ShallowWater2DSolver`에 되먹임했다. `pbfWhitewaterPS.hlsl`도 `WaterLightingData.SplashAtlasTex`/`SplashFlowMapTex` 8×8 플립북을 공유한다.
  - **(3) 해안선·폭포 바위 수막 (`U2-4.4..6`)**: `surfaceWetness.hlsli`에 명시 인자 기반 `ApplyWaterFilmWetness` / `EvaluateGravityWaterFilmStreaks` / `SampleSurfaceShoreSdf`를 추가해 `lightingPS.hlsl`(`LightingPassData` `688 → 720 B`)에서 CBV 충돌 없이 적용한다.
  - **(4) 강 유속장 베이크**: `RiverFlowFieldBaker`가 활성 `River` 스플라인을 `256×256 R16G16_FLOAT`로 베이크(변경 감지 + `beforeGpuMutate` 플러시 훅으로 비강·미변경 프레임 0 플러시)해 `WaterLightingData`(`space4` Bindless)와 `waterWakeCS`(`t20, space3`, `WaterWakeParams` `1,072 B`)·`waterFoamHistoryCS`·`waterSurfacePS`에 연결하고 `UnifiedWaterCheck.cpp`에 `TestRiverFlowFieldBaker`를 추가했다.
  - **(5) 수중 광학 업그레이드**: `AtmosphereEffect` + `underwaterGodRaysCS.hlsl`(`416 B`, 3×3 그룹 공유 메모리 분산 클램프, `t21, space3`) + `postProcessAtmospherePS.hlsl`(`AtmosphereParams` `1,216 → 1,232 B`)에 스넬의 창, 이중 해저 커스틱, 반해상도 시간 누적 빛줄기를 구현했다(수면 위 `UnderwaterImmersion <= 0.001` 시 타깃 즉시 해제·0 디스패치).
  - **(6) Opt-In Hero Fluid (`U4-1..3`)**: `ParticleFluidVolumeComponent` 4종 리플렉션 속성(`Config/engine-schema.json` · `Engine.csv` 4행 반영)과 `pbfAnisotropyCS`(`32 B`, 3×3 Jacobi), `SsfrParams`/`SsfrSplatParams`(`240 B`), `HeroFluidFlipSolver`(`flipApic{P2G,Pressure,G2P}CS`, `128 B`), `heroFluidSdf128CS`(`1,920 B`, 128³ `R16F`)를 모두 기본 `false`(0 VRAM / 0 ms) Opt-In으로 구현했다.
- **Impact & 검증 현황**:
  - **작성·스웜 2라운드 정적 감사(`verifier`) 통과, `engine-schema.json`/`Engine.csv` 추출 반영 — CTest·MCP 실환경 GPU 검증 대기**.
  - 1차 정적 감사에서 검출된 스레드/수명 결함 4건(`RiverFlowFieldBaker::beforeGpuMutate`, `ParticleFluidSimulationManager` `std::atomic` 게이트 + 단일 플러시, `AtmosphereEffect` 조기 반환 누수·`BindPipeline` 순서, `m_WaterSplashLastHadWork` `std::atomic<bool>`)을 모두 수정 완료했다.

---

## 4. CVar 레퍼런스 및 런타임 검증 커맨드

```text
# Track B (Water)
r.Water.OceanFFT 1                    # GPU OceanFFT ON/OFF (default: true)
r.Water.OceanFFTBlend 0.65            # Gerstner vs FFT 블렌드 (0..1)
r.Water.OceanFFTResolution 128        # FFT 격자 해상도 (64..256)
r.Water.ShallowWater2D 1              # 2D 천수 방정식 솔버 ON/OFF (default: true)
r.Water.OceanClipmap 1                # 동심원 LOD 바다 메시 ON/OFF (default: true)
r.Water.OceanClipmapMinExtent 160     # 클립맵 자동 전환 최소 크기 (m)
r.Water.LakeClipmap 1                 # 호수·착수부 AABB 클리핑 고밀도 클립맵 ON/OFF (default: true)
r.Water.LakeClipmapMinSpacing 0.20    # 호수 클립맵 근경 목표 정점 간격 (m, 0.05..2.0)
r.Water.RiverFlowField 1              # 베이크 2D RG16F 강 유속장 ON/OFF (default: true)
r.Water.RiverFlowStrength 1.0         # 강 유속장 거품·항적 이류 강도 배율 (0..4)
r.Water.Splash 1                      # 통합 GPU 스플래시 & 8x8 Optical Flow 플립북 ON/OFF (default: true)
r.Water.SplashMaxParticles 4096       # 통합 스플래시 GPU 입자 풀 상한 (256..16384)
r.Water.WetnessFilm 1                 # 해안선·폭포 암벽 애니메이션 수막 ON/OFF (default: true)
r.Water.WetnessFilmStrength 1.0       # 수막 강도 배율 (0..2)
r.Raytracing.TerrainReflections 1     # 지형 DXR TLAS 반사 ON/OFF (default: true)

# Underwater (6-Feature #5)
r.Underwater.SnellsWindow 1           # 수중 스넬의 창 전반사 링 ON/OFF (default: true)
r.Underwater.Caustics 1               # 수중 이중 레이어 해저 커스틱 ON/OFF (default: true)
r.Underwater.GodRays 1                # 수중 반해상도 시간 누적 빛줄기 ON/OFF (default: true, 수면 위 0 ms)
r.Underwater.GodRaysIntensity 1.0     # 수중 빛줄기 강도 배율 (0..4)

# Hero Fluid Opt-In (6-Feature #6 — ALL default false = 0 VRAM / 0 ms)
r.Fluid.HeroAnisotropicSsfr 0         # U4-1 이방성 SSFR 타원체 스플래팅 (default: false)
r.Fluid.HeroLocalFlipApic 0           # U4-2 로컬 3D MAC APIC/FLIP 하이브리드 솔버 (default: false)
r.Fluid.HeroHighResSdf128 0           # U4-3 128^3 R16F 로컬 충돌 SDF (default: false)
r.Fluid.HeroFlipRatio 0.95            # U4-2 FLIP vs PIC 혼합 비율 (0..1)

# Track C-1 (ReSTIR DI/GI)
r.ReSTIR.Enabled 1                    # default: false (OFF 시 0 VRAM / 0 ms)
r.ReSTIR.EnableDI 1
r.ReSTIR.EnableGI 1
r.ReSTIR.GIBlend 0.75                 # 0..1
r.ReSTIR.DIBlend 0.0                  # 0..1
r.ReSTIR.DebugView 0                  # 0=Off, 1=GI, 2=DI, 3=Composite

# Track C-2 (Virtual Shadow Maps)
r.VSM.Enabled 1                       # default: false (OFF 시 0 VRAM / 0 ms)
r.VSM.MaxPhysicalPages 1024           # 256..4096 (1024 = 4096x4096 D32F)
r.VSM.MaxDirtyPagesPerFrame 16        # 4..256
r.VSM.PcfRadius 1.5                   # 0.5..4.0 texels
r.VSM.DebugView 0                     # 0=Off, 1=DirMask, 2=ClipmapHeatmap, 3=Dir/Local/Level RGB

# Track C-3 (Visibility Buffer)
r.VisibilityBuffer.Enabled 1          # default: false (OFF 시 0 VRAM / 0 ms)
r.VisibilityBuffer.DebugView 0        # 0=Off, 1=Meshlets, 2=Triangles, 3=Instances, 4=ResolvedLit
r.VisibilityBuffer.ConeCulling 1      # Backface Normal-Cone 컬링 (default: true)
r.VisibilityBuffer.HiZCulling 1       # 직전 프레임 Hi-Z 오클루전 컬링 (default: true)
```

### 회귀 검증 CTest 명령
```powershell
cmake --build --preset x64-ninja-release
ctest --preset x64-ninja-release --output-on-failure -R "MeshletVisibilityCheck|VSMCheck|ReSTIRCheck|ShaderLayoutCheck|RHIConformanceCheck|UnifiedWaterCheck|ParticleFluidCheck"
```

---

## 5. 셰이더 ABI 및 Bindless 예산 현황

| 상수 버퍼 / 리소스 | 바인딩 | 크기 (Bytes) | 핵심 필드·오프셋 및 비고 |
| --- | --- | --- | --- |
| **`LightingPassData`** (`lightingPS`) | `b1, space3` | **`720 B`** | `0..655` 기본 조명·IBL·ProbeGI·Aerial · `656..671` ReSTIR · `672..679` VSM · `680..687` VisBuf · `688..719` `ShoreSdfDomain`/`ShoreSdfTex`/`WetnessFilmStrength`/`WetnessStreakSpeed` (`space4` Bindless 수막) |
| **`WaterLightingData`** (`waterSurfacePS` 등) | `b1, space3` | **`1,184 B`** | `184` DXR 수면 반사(`t19`) · `784..1055` 수면 포인트 라이트(8) · `1056..1103` OceanFFT/SWE · `1104..1135` ShoreSDF · `1136..1159` `RiverFlowDomain`/`RiverFlowTex`/`RiverFlowStrength` · `1160..1167` `SplashAtlasTex`/`SplashFlowMapTex` · `1168..1183` `WetnessFilm*` |
| **`WaterWakeParams`** (`waterWakeCS`) | `b0, space3` | **`1,072 B`** | `1024` `ImpactBounds`(`t12`) · `1040` `ShoreSdfBounds`(`t17`) · `1056` `RiverFlowBounds`(`t20, space3` 베이크 `RG16F` 강 유속장) |
| **`AtmosphereParams`** (`postProcessAtmospherePS`) | `b0, space3` | **`1,232 B`** | `0..1215` 대기·국소 포그·수중·3D 연기 유지 · `1216..1231` `UnderwaterFeatureFlags`/`UnderwaterGodRaysIntensity`/`UnderwaterGodRaysMaxRange` (`t21, space3` `gUnderwaterGodRays`) |
| **`UnderwaterGodRaysParams`** (`underwaterGodRaysCS`) | `b0, space3` | **`416 B`** | `0` `PrevViewProjection` · `64` `ShadowMatrices[3]` · `272` 태양/수중 산란 · `368..415` 강도·해상도·이력 플래그 (`u2, space3` `RGBA16F` → `t21, space3`) |
| **`WaterSplashSimParams`** / **`RenderParams`** | `b0, space3` | **`1,600 B`** / **`96 B`** | `waterSplashSimCS` (`Emitters[32]` @ 64, `u0` `GpuSplashParticle` 64 B) / `waterSplashVS/PS` (`t0, space2` + `t0/t1, space1` 8×8 플립북 & 옵티컬 플로우) |
| **`SsfrParams` / `SsfrSplatParams`** | `b0`/`b1, space3` | **`240 B`** | `224..239` `AnisotropyBufferIndex`(`space5` Bindless, `0xFFFFFFFF` 기본 구형)·`AnisotropyStrength`/`MinScale`/`MaxScale` |
| **`PbfAnisotropyParams`** / **`FlipApicParams`** | `b1`/`b0, space3` | **`32 B`** / **`128 B`** | U4-1 `pbfAnisotropyCS` (`PbfSimParams` `1,920 B` 유지) / U4-2 `flipApic{P2G,Pressure,G2P}CS` (`BoundsHalfExtents` @ 0, `GridDimX` @ 32, `PassMode` @ 64, `CellSize` @ 96, `TerrainFloorPlane` @ 112) |

- **GPU 폭포 수면 접촉점 스플랫 (`pbfWaterImpactCS`, `128×128 R32_UINT`)**: `t12, space3`으로 `waterFoamHistoryCS`(`832 B`, `1024×1024 / 256 m`)와 `waterWakeCS`(`1,072 B`, `512×512 / 128 m`)에 실제 PBF 착수 밀도를 전달한다.
- **자동 검증**: `ShaderLayoutCheck`가 전 셰이더 DXIL/SPIR-V 컴파일 산출물과 위 UBO 오프셋·바인딩 앵커를 전수 검증한다(6대 기능 확장 반영 후 사용자 CTest 실행 대기).

---

## 6. 잔여 기술 부채 및 다음 우선순위

| 우선순위 | 항목 | 현재 상태 | 다음 조치 |
| --- | --- | --- | --- |
| **P0 (Open)** | `RF-01A/B` 간헐 점멸 | RootSig 1.0 · SM6.6 · PSO 캐시 · Debug Layer(0경고) · BLAS 과도기 배제; Vulkan은 `< 10 FPS` 실험 불가 판정 ([RenderingFlickerDiagnostics.md](../Testing/RenderingFlickerDiagnostics.md)) | DX12 `lightingPS` Root CBV(`b0`/`b1`) → Descriptor Table CBV(또는 `DEFAULT`-힙 복사) A/B 분기 + 드라이버 버전 대조 |
| **P1** | Visibility Buffer 풀 머티리얼 리졸브 | 현재 스칼라 `BaseColor` + 바리센트릭 법선 기준 (`DebugView 4`) | Bindless `BaseColor`/Normal/PBR 텍스처 샘플링 및 `dUVdx/dUVdy` 명시적 `SampleGrad` 연결 |
| **P1** | Visibility Buffer 2-Pass Hi-Z 라이브 확장 | Pass 2 Disocclusion Rescue는 CPU 계약(`MeshletVisibilityCheck`) 검증 완료, GPU는 단일 패스 직전 Hi-Z 적용 | 현재 프레임 Pass 1 깊이 → Hi-Z 빌드 → Pass 2 구제 드로우 GPU 배선 + 최초 활성화 비동기 메시렛 프리워밍 |
| **P2** | VSM 식생 캐스터 경량 연결 | Pass SRV 고갈 방지를 위해 `includeFoliage = false` 적용 | 타일 루프 외부 1회 컬링 또는 경량 인스턴스 버퍼 기반 식생 그림자 재연결 |
| **P2** | Vulkan 백엔드 성능 정상화 | `03_NatureAndWater` `< 10 FPS` 병목 관찰 | Vulkan 프레임 프로파일링 후 DX12/Vulkan 교차 검증 재개 |
| **P2** | 수면·유체 품질 6대 기능 실환경 검증 (`U3-2`, `U2-1..4.6`, 수중 광학, `U4-1..3`) | 작성·스웜 2라운드 정적 감사(`verifier`) 통과, `engine-schema.json`/`Engine.csv` 추출 반영 (`2026-12-26`) | 사용자 빌드·CTest(`ShaderLayoutCheck\|UnifiedWaterCheck\|ParticleFluidCheck`) 및 `03_NatureAndWater` MCP 실환경 GPU 프로파일링·캡처 검증 수행 |
