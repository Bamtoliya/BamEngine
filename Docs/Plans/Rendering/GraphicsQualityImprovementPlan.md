# 엔진 그래픽 퀄리티 개선 계획

- 작성일: 2026-12-07
- 상태: Gate 0 일부 + Phase 1~5 전 코드 과제(1~22차) 구현 완료 (9절 참조; 사용자 실행 잔여: Release 단일 뷰 `R0` 전 샷 촬영 및 300프레임 GPU ms 계측)
- 기준 평가표: [RenderingQualityScorecard.md](../../Testing/RenderingQualityScorecard.md)
- 관련 문서: [RenderingDevelopmentPlan.md](RenderingDevelopmentPlan.md), [EnvironmentLightingReference.md](../World/EnvironmentLightingReference.md), [EnvironmentQualityHandoff.md](../../Testing/EnvironmentQualityHandoff.md), [TemporalUpscalingPlan.md](TemporalUpscalingPlan.md), [AtmosphereAndLensEffectsPlan.md](AtmosphereAndLensEffectsPlan.md), [RenderGraphPlan.md](RenderGraphPlan.md), [Shader/BINDING_LAYOUT.md](../../Shader/BINDING_LAYOUT.md)
- 통합 우선순위: [DevelopmentPriorities.md](../Roadmap/DevelopmentPriorities.md)
- 검증 한계: 이 문서의 코드 진단은 2026-12-06~07 작업 트리 기준 정적 분석 결과이며, GPU/메모리 비용 수치는 구조 기반 추정치다. 각 개선의 실제 화질 효과와 성능 손익은 `R0` 기준선 이후 동일 조건 캡처와 패스별 GPU ms 실측으로 확정한다.

---

## 1. 목적과 판정 원칙

[RenderingDevelopmentPlan.md](RenderingDevelopmentPlan.md)가 RHI·제출·가시성·DXR·GI 같은 렌더링 기능 확장 경로를 다룬다면, 이 문서는 **이미 구현된 렌더링 파이프라인의 화면 품질을 측정 가능한 단계로 끌어올리는 실행 계획**을 정의한다.

1. **기능 존재가 아닌 화면 결과로 판정한다.** 모든 단계는 [RenderingQualityScorecard.md](../../Testing/RenderingQualityScorecard.md)의 평가 항목(`A`·`L`·`S`·`G`·`M`·`T`·`E`·`X`)과 고정 촬영 조건(Game View FHD 100%, `F11` 캡처)으로 `R0 → R5` 회차별 비교를 수행한다.
2. **측정 기반을 먼저 고정한다.** 기준 장면(`RenderingFeatureLab`)과 DX12 타임스탬프 쿼리 풀 정합성을 먼저 확보(Gate 0)한 뒤 셰이더·파이프라인 변경에 들어간다.
3. **정적 확인 사실과 미확인 가설을 분리한다.** 코드상 명백한 수학적·계약적 결함(이중 톤매핑, Wrap 샘플러, Near 클리핑, 뒷면 거리 미복원 등)과, 실제 화면에서 지배 비중을 R0 캡처로 확인해야 할 가설(6절)을 구분해 기록한다.
4. **비용·회귀를 동반 기록한다.** 회차마다 샷별 이미지와 함께 단일 뷰 Release 기준 `TotalGPUMs` 및 핵심 패스 GPU ms, VRAM 변화를 남긴다.

---

## 2. 영역별 코드 정적 진단 요약

4개 렌더링 영역(색·광량·PBR/IBL, 그림자·GI·AO·반사, AA·후처리·파이프라인, 대기·환경·기준 장면/계측)의 최신 HLSL·C++ 소스를 대조해 확인한 현황이다.

### 2.1 색·톤매핑 · 물리 광량·노출 · PBR BRDF·IBL (`A`, `L`, `M`)

| 분류 | 평가표 ID | 확인된 코드 위치 | 정적 진단 내용 |
| --- | --- | --- | --- |
| 색역 미변환 ACES | `A-01`, `A-02`, `A-03`, `A-04` | `tonemapping.hlsli:4-13`, `postprocess_tonemappingPS.hlsl:21-28`, `postprocessPS.hlsl:21-26` | Narkowicz(2015) 1D 근사식을 `sRGB → ACEScg(AP1)` 변환과 0.6배 노출 보정 없이 sRGB 채널에 직접 적용한다. 중간 회색(`0.18`)이 과도하게 밝아지고 고휘도 채색 하이라이트가 노랑·청록·자홍으로 틀어진다. |
| 하늘 이중 톤매핑 | `A-01`, `A-02`, `L-01`, `L-03`, `E-01`, `E-03` | `atmosphereSkyPS.hlsl:17-20`, `skyIblCaptureCS.hlsl:24-25`, `DeferredProfilePasses.cpp:349-367` | `atmosphereSkyPS`가 선형 HDR 타깃(`_HdrColor`)에 기록하기 전에 자체 ACES + `saturate`로 `[0, 1]`에 자르고, 후처리 톤매퍼가 두 번째로 ACES를 적용한다. 반면 동적 IBL 캡처는 선형 HDR을 저장해 화면 하늘과 IBL 반사가 원리적으로 불일치하고 Bloom·AutoExposure가 하늘 에너지를 못 읽는다. |
| 감마·색보정·LUT 부재 | `A-03`, `A-04`, `A-05` | `postprocess_tonemappingPS.hlsl:26`, `colorAdjustmentsPS.hlsl:24-34`, `PostProcessPipeline.cpp:29-291, 307`, `Texture.cpp:173, 226` | 표준 sRGB OETF 대신 `pow(x, 1/2.2)`를 써 암부 정밀도가 저하된다. 3D LUT가 없고, `ColorAdjustments`가 톤매핑 후 8비트 감마 공간(`R8G8B8A8_UNORM`)에서 선형 Rec.709 휘도 계수를 적용한다. 런타임 `.png`/`.jpg` 직접 로드 경로는 sRGB 디코딩 없이 `R8G8B8A8_UNORM`으로 취급된다. |
| 물리 광량 단위 부재 | `L-01`, `L-02` | `LightComponent.h:35-36`, `SkyAtmosphereComponent.h:19-20, 70`, `LightSystem.cpp:172-179`, `lightingPS.hlsl:658`, `atmosphereSkyRadiance.hlsli:379, 392`, `cloud.hlsli:370` | Lux/EV100 기준이 없고 동일 `SunIntensity`에 표면 `×1`, 대기 산란·Aerial Perspective `×20`, 구름 `×24`, 태양 원반 `×1(20×0.05)`이 제각각 곱해진다. 태양 직접광은 고도 0°~4° 가시성 감쇠만 있고 대기 투과율 감쇠가 없어 `D1→D2` 전환 시 하늘과 지면 광량·색온도가 어긋난다. |
| `ShadowAmbientFloor` 강제 하한 | `L-04`, `G-01`, `A-05` | `SkyAtmosphereComponent.h:156-157`, `lightingPS.hlsl:1065-1066` | 기본값 `0.15f`에 더해 셰이더에 `max(ShadowAmbientFloor, 0.02f)`가 하드코딩되어 `0.0`으로 끌 수 없다. `max()`가 방향성 `diffuseIBL`을 평탄 상수로 덮어 음지 형태감(`G-01`)을 죽이고 암부를 들뜨게 한다. |
| 자동 노출 이원화·균일 측광 | `L-03` | `AutoExposure.h:14-80`, `autoExposureHistogramCS.hlsl:8-25`, `autoExposurePS.hlsl:11-15`, `PostProcessPipeline.cpp:71` | 자동 노출은 `exp2(EV)`, 수동 노출은 톤매퍼 선형 배수(`Exposure`)로 분리되어 있고, 히스토그램에 중심 가중치가 없어 실내→실외(`S2`) 전환 시 펌핑에 취약하다. |
| 정적 `.hdr` 무컨볼루션 & `MAX_REFLECTION_LOD = 4.0` | `M-01`, `M-05`, `E-03` | `lightingPS.hlsl:1025-1035`, `waterLighting.hlsli:117`, `IBLManager.cpp:373-423`, `DynamicSkyIBL.cpp:21-23`, `skyIblFilterCS.hlsl:40-62` | `.hdr` 로더는 Irradiance/GGX 컨볼루션 없이 2×2 박스 밉(최대 512², 10밉)만 생성한다. `lightingPS`와 `waterLighting`은 `MAX_REFLECTION_LOD = 4.0f`를 하드코딩해 고해상도 수동 큐브맵의 상위 밉(5~9)을 쓰지 못한다. 동적 IBL 캡처(64²)는 밉체인이 없어 `skyIblFilterCS`가 PDF 기반 밉 선택을 못 한다. |
| BRDF LUT `Wrap` 샘플러 | `M-03`, `M-01` | `SamplerManager.cpp:10-18`, `DeferredSceneRenderer.cpp:1176, 1394`, `lightingPS.hlsl:83, 1033` | `gBRDFLut`가 `Linear+Clamp`가 아닌 `Linear+Wrap` 샘플러로 조회되어 `NdotV → 0` 및 `roughness → 1` 반 텍셀 경계에서 반대쪽 끝단 값이 섞이는 프레넬 아티팩트가 발생한다. |
| 다중 산란 보상·`Cavity`·Specular AA 부재 | `M-02`, `M-03`, `M-05`, `T-02` | `lightingPS.hlsl:99-130, 651-663, 882-888, 1017, 1122`, `gbufferPS.hlsl:146-183`, `terrainPS.hlsl:66-75` | 단일 산란 GGX만 계산해 거친 금속(`S5`)이 어두워진다. `GBuffer_PBR.b`(`cavity`)는 기록만 되고 `lightingPS`에서 전혀 읽지 않으며(`terrainPS`는 `0.5f` 하드코딩), Lagarde Specular AO 및 법선 미분 기반 Specular AA가 없다. |

### 2.2 그림자(CSM/DXR) · Probe GI(DDGI) · AO · 반사 (`S`, `G`, `M-04`)

| 분류 | 평가표 ID | 확인된 코드 위치 | 정적 진단 내용 |
| --- | --- | --- | --- |
| CSM 상류 캐스터 Near 클리핑 | `S-03`, `S-04` | `DirectionalShadowCascades.h:115-117`, `Renderer.cpp:463`, `DirectX12Pipeline.cpp:219` | 광원 카메라 `eye = center - direction * radius`, `near = 0`과 CPU 절두체 컬링, `DepthClipEnable = TRUE`가 결합해 `D2`(고도 8°, 6m 기둥 그림자 ~42.7m)에서 외접 구 상류 캐스터가 Cascade 0에서 잘린다. |
| 섀도맵 비비교 선형 샘플링 & 고정 바이어스 | `S-02`, `S-03`, `S-04` | `lightingPS.hlsl:149, 287, 340-362, 486, 523-524, 572`, `LightComponent.h:73-79` | `SampleCmpLevelZero` 대신 `Linear+Wrap` `Sample()`로 원시 2×2 깊이를 평균낸 뒤 비교해 실루엣 여드름·깜빡임을 만든다. 캐스케이드 텍셀 크기 비례 바이어스와 시간 회전 Vogel Disk가 없다. |
| DXR 2cm 바이어스 & 접촉 그림자 제한 | `S-02` | `DeferredSceneRenderer.cpp:327-328`, `raytracedShadowMaskRTCS.hlsl:195`, `lightingPS.hlsl:577-617, 988-993` | DXR `NormalBias = 0.02f`(2cm)가 `S3·S4`의 "2cm 띄운 판" 유격과 같아 차폐가 뚫릴 위험이 크다. `CalcContactShadow`는 방향광 전용, 최대 60% 차폐 캡(`lerp(0.4, 1.0, ...)`), `gPosition` 선형 보간 샘플링으로 실루엣 프린지 위험이 있다. |
| Masked 그림자 `Mip 1.0` & 변위 불일치 | `S-05` | `raytracing.hlsli:106-115`, `shadowDepthMaskedVS/PS.hlsl`, `RaytracingSceneManager.cpp:394-436, 1067-1100` | DXR `PassesAlphaTest`가 무조건 `Mip 1.0`을 샘플링(커버리지 보존 없는 밉맵)하고 정점 알파·거리 페이드·식생 바람 변위가 누락되어 래스터·G-Buffer와 구멍 위치가 어긋난다. |
| Probe GI 뒷면 거리 미복원·벽 관통·양면 미지원 | `G-01`, `G-02`, `G-03` | `probeGITraceRTCS.hlsl:191-194`, `probeGIRelocateRTCS.hlsl:16, 50`, `probeGIBlend.hlsli:28-31`, `probeGISample.hlsli:54-60`, `DirectX12AccelerationStructure.cpp:308` | `probeGIBlend.hlsli`가 뒷면 기록값(`-0.2 * dist`)에 `BACKFACE_DISTANCE_SCALE(5.0f)`을 복원하지 않고 `abs()`만 취해 거리 모멘트를 오염시킨다. `ViewBias = 0.15m`가 0.2m 얇은 벽을 비스듬한 시선에서 관통하며, 양면 재질(`CullMode::None`) 플래그가 없어 뒷면 적중이 모두 벽 내부로 오판된다. 뷰당 1개 볼륨만 활성·뷰포트별 아틀라스 중복 소유. |
| AO 박막 헤일로 & 시공간 불안정성 | `G-04`, `G-05`, `T-03` | `AmbientOcclusion.h:44-53`, `screenSpaceAmbientOcclusionCS.hlsl:46-48, 85-113`, `ambientOcclusion.hlsli:70-74`, `ambientOcclusionTemporalCS.hlsl:34-95`, `raytracedAmbientOcclusionRTCS.hlsl:55` | 기본값 `Off` 주의. GTAO에 `ThinOccluderCompensation`이 없고 원거리 반경 클램프가 미흡해 전경 헤일로가 생긴다. 시간 누적은 백색 해시 + 최근접 `Load` + 법선/모션벡터 부재 + 공간 필터 되먹임으로 지글거림·모서리 번짐·고스팅을 유발한다. RTAO는 `RAY_FLAG_FORCE_OPAQUE`로 Masked 구멍을 불투명 차폐한다. |
| 실내 하늘 반사 4중 누출 | `M-04`, `M-01`, `T-02` | `raytracedReflectionRTCS.hlsl:136, 190-203, 255-256`, `lightingPS.hlsl:1093-1111`, `raytracedReflectionTemporalRTCS.hlsl:119` | ① `roughness >= 0.6`에서 100% 야외 `specularIBL` 폴백, ② Probe GI 정반사 감쇠의 `0.1` 하한과 반사 방향 `R`이 아닌 법선 확산 휘도비 근사, ③ RT `ShadeHit`의 Probe GI 미연동(실내 적중 벽에 야외 하늘광 가산), ④ SSR 부재 및 TLAS 미포함 기하(지형 등) 미스 폴백. 또한 `roughness < 0.1`은 RT 반사 누적·필터를 건너뛰어 반짝임(`T-02`)을 유발한다. |

### 2.3 안티앨리어싱 · 후처리 체인 · Render Graph / RT 포맷 (`T`, `A-02`, `A-05`, `E-01`)

| 분류 | 평가표 ID | 확인된 코드 위치 | 정적 진단 내용 |
| --- | --- | --- | --- |
| TAA Disocclusion·Reactive Mask·모션 누락 | `T-01`, `T-03` | `temporalAAPS.hlsl:43-62, 139-214`, `DeferredSceneRenderer.cpp:489-490, 3056-3069, 3159-3172`, `Renderer.cpp:1665-1667`, `motionVectorVS/PS.hlsl` | 이전 프레임 깊이 비교(`TemporalColor.a` 미사용)가 없어 움직이는 캐릭터(`S6` Fox) 뒤 배경이 94% 비율로 끌린다. Reactive Mask가 없고 저알파 반투명 모션이 배경을 오염시킨다. 식생 바람 WPO(`gbufferVS.hlsl:38`), `m_FoliageDrawCommands`, GPU 파티클, 파도 변위가 모션 벡터에서 누락되어 있다. |
| 업스케일링(FSR·NativeTSR) 구조 결함 | `T-01`, `T-03`, `T-04` | `SceneViewportPanel.cpp:241, 430`, `FSRUpscaler.cpp:102-131`, `DeferredSceneRenderer.cpp:2979-3030, 3179`, `ClientRenderPipeline.cpp:168-198` | **Scene View FSR 먹통**: `SceneViewportPanel`이 초기화 시 캐시한 `m_LightingColorName`만 써 `_FSROutput`을 버린다. **FSR 정적 픽셀 붕괴**: `_MotionVectors` 클리어 값 `NO_MOTION = 100.0f`를 그대로 FSR에 넘겨 정적 배경 히스토리가 매 프레임 파기되며 Near/Far/FOV가 하드코딩되어 있다. **NativeTSR**: `TemporalColor0/1`이 `RenderWidth/Height`로 생성돼 실제 초해상도 업스케일링을 하지 않는다. `ClientRenderPipeline`은 업스케일링 미연동. |
| TAA 흐림 vs 과샤프닝 & Specular Firefly | `T-02`, `T-04` | `ViewportDeferredPipeline.cpp:341`, `TemporalUpscaling.h:104-110`, `SamplerDesc.h:29-71`, `DirectX12Sampler.cpp:20`, `sharpenPS.hlsl:27-41`, `temporalAAPS.hlsl:200-212` | Native 100%에서 내장 CAS가 `0.0f`로 강제 비활성화되고 `MipLODBias` 필드 자체가 없어 텍스처가 흐려진다. 반면 `sharpenPS`는 클램핑 없는 라플라시안으로 링잉 헤일로를 만든다. `temporalAAPS`는 압축 공간 샤프닝 직후 비선형 `Expand()`를 적용해 고휘도 스파이크를 증폭할 수 있다. |
| Bloom 비에너지 보존 & Firefly | `A-01`, `A-02`, `T-02` | `BloomEffect.h:13`, `BloomEffect.cpp:15, 21-24, 63, 91-100`, `bloomPrefilterPS.hlsl:21-35`, `bloomCompositePS.hlsl:26` | 4단 밉 고정, Karis 역휘도 가중 Pre-Filter 및 NaN/Inf 가드 부재, `Additive(One + One)` 다단 누적 + `scene += bloom * Intensity`로 밝은 영역 화이트아웃(`A-02`)과 단일 픽셀 번쩍임(`T-02`)을 악화시킨다. |
| 후처리 좌표 불일치·8비트 핑퐁·디더링 부재 | `A-05`, `E-01`, `E-02` | `dofPrefilterPS.hlsl:20-23`, `dofCompositePS.hlsl:13-17`, `outlinePS.hlsl:34-40, 68-84`, `postprocess_tonemappingPS.hlsl:21-29`, `postProcessAtmospherePS.hlsl:92-132`, `PostProcessPipeline.cpp:304-312` | 업스케일링 시 `DoF`·`Outline`이 `gScene` 픽셀 좌표로 저해상도 G-Buffer를 직접 `Load`해 화면이 깨진다. 톤매핑 이후 8비트 LDR 다중 핑퐁과 전 구간 TPDF 디더링 부재로 하늘·암부 밴딩이 발생한다. `Volumetric Atmosphere`는 무지터 16스텝으로 슬라이싱이 생기고 기본 안개와 이중 적용 위험이 있다. |
| RG 유령 VRAM 이중 할당 & G-Buffer 대역폭 | 파이프라인 성능 | `DeferredProfilePasses.cpp:170-187, 328`, `RGGpuTransientPool.cpp:74-81` | `SyncTransientPool`이 어디에서도 바인딩하지 않는(`GetTextureForLogicalResource` 호출 0곳) 중복 D3D12 텍스처를 뷰당 ~100MB+ 할당·보유한다. `GBuffer_Position`(`RGBA32F`, 16B/px)으로 G-Buffer 총 대역폭이 40B/px에 달한다. |

### 2.4 대기·구름·수면·젖음 · 기준 장면(`RenderingFeatureLab`) 및 계측 (`E`, `X`, `R0`)

| 분류 | 평가표 ID | 확인된 코드/에셋 위치 | 정적 진단 내용 |
| --- | --- | --- | --- |
| Aerial Perspective 기본 Off & 경로 누락 | `E-02`, `E-01` | `SkyAtmosphereComponent.h:89`, `lightingPS.hlsl:873-879, 1124`, `glassPS.hlsl`, `forwardTransparentPS.hlsl`, `forwardParticlePS.hlsl`, `DeferredSceneRenderer.cpp:175-176` | `EnableAerialPerspective = false`가 기본값이며, 호출부가 `lightingPS`(Lit)·`waterLighting`·`coastalDioramaVolumePS` 3곳뿐이다. Unlit(조기 반환)·일반 반투명·유리·파티클·스프라이트·빗줄기에 누락되어 있고, 전역 Fog의 `AutoSyncAtmosphere`는 고정 `HorizonColor`를 써 시간대 변화와 어긋난다. |
| 동적 IBL 해상도·기본값·고도 고정 | `E-03`, `M-01` | `SkyAtmosphereComponent.h:150`, `DynamicSkyIBL.cpp:17-36, 151-209`, `skyIblCaptureCS.hlsl:24` | 기본값 `EnableDynamicSkyIBL = false`, 수동 IBL 우선. 캡처 `64²`·정반사 `32²`(5밉, ~2.8°/px)로 거울 구체(`S5`)에서 태양·구름 윤곽이 뭉개지고, 캡처 위치가 `(0, 2, 0)` 고정이다. |
| 볼류메트릭 구름 저각도 가로띠·층 분리 | `E-01`, `E-03` | `cloud.hlsli:111-163, 221-257`, `DeferredSceneRenderer.cpp:78-118`, `cloudSunCache.hlsli:4-6`, `cloudSunCacheCS.hlsl:34-54`, `CloudTextureGenerator.cpp:81-118` | ① 기본 4스텝 제곱 분포 무지터 광원 적분에서 저각도(8°) 단일 스텝이 3.3~15km로 벌어져 명암 띠 생성, ② `CloudSunCache`가 ±30km 투영 시 8°에서 수직 `172~226m/텍셀`(구름층 전체 11~14텍셀)로 붕괴, ③ `64³ RGBA8` 8비트 밀도 양자화, ④ `2500m / 1500m = 1.67회` 3D 노이즈 수직 타일링 + `topFadeStart` 감쇠가 허리를 잘라 층 분리 유발. |
| 수면·강우·`CameraBuffer` 비대화·스킨드 젖음 | `M-03`, `E-03`, `S6`, 성능 | `waterPS.hlsl:169`, `oceanPS.hlsl:172`, `wavePS.hlsl:137`, `CameraBuffer.h`, `RainImpactWetness.h:15-28`, `surfaceWetness.hlsli:30, 64-91`, `SceneEnvironment.cpp:392-407`, `gbufferSkinningVS.hlsl:15-28`, `ShaderGraphCompiler.cpp:1490-1505` | 수면 프레넬이 `×0.35~0.4`로 인위 감쇠되어 수평선 반사가 탁함. `CameraBuffer`(`b0, space0`)에 `GroundWetnessGrid`(16,400B)+패치(768B)가 직삽입되어 매 프레임 모든 패스에 ~17.8KB 복사. 스킨드 젖음은 자식 본 자가 콜라이더 차폐·화면 미분 소멸·ShaderGraph `PS_INPUT` 시그니처 불일치(PSO 실패) 보유. |
| `RenderingFeatureLab` R0 차단 요인 | `R0` 전체, `E-02`, `X-02` | `.gitignore:72, 75-79, 106-108`, `Assets/Scenes/RenderingFeatureLab.bamscene.json`, `SkyAtmosphereComponent.h:159-165` | Git 미추적 + 외부 절대 경로(`Mount://KennyPack/...`, `I:/Assets/...`) 의존. 카메라가 `Main Camera` 1개뿐(`S1~S6, S9` 부재). `Latitude = 45.0`에서는 `sin(alt) = cos(hour)*cos(45°)` 최대 45°라 **D1(60°) 도달 불가**. Entity 21 GI 볼륨이 `[10.4, 6.4, 10.4]`로 빛샘 상태이며, Entity 2에 2D HDR이 잘못 연결돼 순백 폴백 발생. 원경 기하 부재(`E-02` 판별 불가). |
| DX12 타임스탬프 쿼리 풀 포화 | 평가표 4절 GPU ms | `DirectX12RHI.h:355`, `DirectX12RHI.cpp:3252`, `DeferredSceneRenderer.cpp:1869`, `PerfCaptureRecorder.cpp:184-215` | `MAX_TIMESTAMP_QUERIES = 128`(최대 64구간) 고정으로 Scene+Game 동시 실행 시 후반 패스(Game View) GPU 시간이 `0.00ms`로 누락됨. `SkyViewLut`/`AerialPerspectiveLut`/`DynamicSkyIBL`은 뷰포트 접두사 없이 키가 덮어써지며, CSV 요약이 `LightingPass`·`PostProcess` 등을 집계하지 않음. |

---

## 3. 교차 영역 공통 근본 원인 요약

복수 영역 분석에서 독립적으로 교차 확인된 최우선 결함 6가지는 다음과 같다.

1. **선형 HDR 계약 파괴**: `atmosphereSkyPS` 이중 ACES 톤매핑 + 톤매핑 이후 8비트 감마 공간 `ColorAdjustments`/`Vignette` + 비에너지 보존 가산 Bloom이 맞물려 `A-01~05`, `L-01/03`, `E-01/03` 전체를 왜곡한다.
2. **IBL·BRDF 샘플링 계약 오류**: `gBRDFLut` `Wrap` 샘플러, `MAX_REFLECTION_LOD = 4.0f` 하드코딩, 정적 `.hdr` 무컨볼루션, `RenderingFeatureLab`의 잘못된 2D HDR 연결이 `M-01/03/05`와 `E-03`을 동시에 저하시킨다.
3. **실내 차폐 단절(`M-04`, `G-01/03`)**: Probe GI `0.1` 정반사 하한·확산 휘도비 근사 + RT `ShadeHit` Probe GI 미연동 + `roughness >= 0.6` 야외 IBL 폴백 + 사문화된 `cavity` + `ShadowAmbientFloor` 강제 하한(`0.02f`)이 겹쳐 실내·음지의 사실감을 떨어뜨린다.
4. **기하·시간 안정성 미흡(`T-02/03`, `S-02/03/05`, `G-04/05`)**: Specular AA·Bloom Karis·TAA 깊이 Disocclusion·GTAO 박막 보정·법선/모션벡터 AO 누적·CSM Pancaking·섀도 비교 샘플러·식생 바람 모션 벡터 부재가 움직임·경계 품질을 저하시킨다.
5. **즉시 수정 가능한 파이프라인 리소스 누수·먹통**: `RGGpuTransientPool` 100MB+/뷰 이중 할당, `CameraBuffer` 17.8KB 강우 격자 매 패스 복사, `SceneViewportPanel` FSR 타깃 누락, `FSRUpscaler` `NO_MOTION = 100.0f` 직결.
6. **측정 신뢰성 결여**: `RenderingFeatureLab` 미추적·카메라 부재·`Latitude = 45°` 제약과 `MAX_TIMESTAMP_QUERIES = 128` 포화.

---

## 4. 단계별 통합 개선 로드맵 (Gate 0 ~ Phase 5)

각 단계는 독립 검증 가능한 회차(`R0`~`R5`)로 묶이며, 선행 조건을 만족하는 독립 과제는 단계 내에서 병렬 검토할 수 있다. 예상 GPU/VRAM 비용은 FHD(`1920×1080`) 단일 뷰 기준 추정치다.

### Gate 0 — 기준 장면 고정 · 계측 정합화 · 즉시 누수/먹통 차단 (`R0` 확보)

| ID | 과제명 | 평가표 ID | 대상 코드/에셋 | 핵심 변경 설계 | 예상 비용(추정) | 리스크 / 선행 |
| --- | --- | --- | --- | --- | --- | --- |
| **G0-1** | `RenderingFeatureLab` 자립화·Git 추적·S0~S9·D1~D3 고정 | `R0` 전체, `E-01~03`, `X-01~03` | `.gitignore`, `Assets/Scenes/RenderingFeatureLab.bamscene.json` | 외부 `I:/Assets/...` 경로를 저장소 내 경량 테스트 에셋으로 교체하고 `.gitignore` 예외 추가. 샷 카메라 8종(`S0~S6, S9`), 원경 표지(`150m~8km`) 추가. `Latitude = 30.0`, `EnableDynamicSkyIBL = true`, 잘못된 2D HDR 해제, GI 볼륨 `[9.6, 5.8, 9.6]` 교정, AO/RT/GI 옵션 고정. | GPU `< 0.02 ms`, VRAM 무시 가능 | `.gitignore` 예외를 `RenderingFeatureLab*`로 엄격 한정 |
| **G0-2** | DX12 타임스탬프 쿼리 풀 확장 및 CSV 패스 요약 보강 | 평가표 4절 GPU ms | `DirectX12RHI.h:355`, `DirectX12RHI.cpp:3246-3306`, `DeferredSceneRenderer.cpp:1869`, `PerfCaptureRecorder.cpp:184-215` | `MAX_TIMESTAMP_QUERIES` `128 → 512`(256구간) 확장, `SkyViewLut`/`AerialPerspectiveLut` 뷰포트 접두사 추가, `PerfCaptureRecorder::BuildSummary`에 `LightingPass`·`ForwardOpaque`·`CloudTrace`·`DynamicSkyIBL` 요약 추가. | GPU `0 ms`, Readback `+9 KB` | 기존 CSV 열 순서 호환 유지 |
| **G0-3** | `RGGpuTransientPool` 유령 이중 할당 제거 & Scene View FSR 타깃 복구 | 파이프라인 안정성 | `DeferredProfilePasses.cpp:170-187`, `RGGpuTransientPool.cpp:52-97`, `SceneViewportPanel.cpp:430` | 미바인딩 Transient 풀 실물 할당 중단(실연동 시까지), `SceneViewportPanel::SubmitFrame`에서 매 프레임 `m_Pipeline.GetFinalColorRTName()` 조회. | **VRAM `-100 MB+/뷰`** | `RenderGraphViewerPanel` 실제 바인딩 수 정확 반영 |

- **Gate 0 완료 기준**: `Saved/QualityRuns/R0/<샷>_<조건>.png` 전체와 `Saved/PerfCaptures/R0_*.csv` 확보, 6절 미확인 가설 1차 분류 완료.

### Phase 1 — 저비용·고체감 수학적·계약적 결함 일괄 교정 (`R1` 판정)

| ID | 과제명 | 평가표 ID | 대상 코드 | 핵심 변경 설계 | 예상 비용(추정) | 리스크 / 선행 |
| --- | --- | --- | --- | --- | --- | --- |
| **P1-1** | 하늘·구름 이중 톤매핑 제거 및 선형 HDR 통일 | `A-01`, `A-02`, `L-01`, `L-03`, `E-01`, `E-03` | `atmosphereSkyPS.hlsl:17-20`, `atmosphereSkyRadiance.hlsli:379-393`, `postProcessAtmospherePS.hlsl:221` | `atmosphereSkyPS` 자체 ACES·`saturate` 제거 후 `clamp(color, 0, 65000)` 출력(`skyIblCaptureCS`와 동일). 태양 원반 배율 및 렌즈 플레어 `SunVisibility` 임계값 HDR 기준 점검. | GPU 소폭 감소, VRAM `0` | 하늘·구름에 Bloom이 정상 반응 시작 → `R0` 대비 노출·Bloom 확인. 선행: `G0` |
| **P1-2** | IBL 동적 밉 조회 + BRDF LUT `LinearClamp` 분리 + 정적 `.hdr` 컨볼루션 | `M-01`, `M-03`, `M-05`, `E-03` | `lightingPS.hlsl:83, 1025-1035`, `waterLighting.hlsli:117`, `DeferredSceneRenderer.cpp:1176, 1390-1396`, `DirectX12RHI.cpp:267, 1687`, `IBLManager.cpp:341-450` | `GetDimensions`로 실제 밉 수 조회(`MAX_REFLECTION_LOD = 4.0f` 제거). `gBRDFLut` 전용 `LinearClamp` 샘플러 바인딩(`BINDING_LAYOUT.md` 갱신). 정적 `.hdr`에 Irradiance(32²) + GGX Prefilter(128²~256², PDF 밉 바이어스) 생성·캐싱 연결. | GPU `~0 ms`, 정적 IBL 세트 `~1.1 MB` | 루트 시그니처/샘플러 테이블 확장 시 `GLOBAL_ROOT_SIGNATURE_LAYOUT_VERSION` 및 바인딩 문서 동기화 |
| **P1-3** | CSM 상류 클리핑 해소(Pancaking) + 섀도 비교 샘플러 + 바이어스·접촉 그림자 개선 | `S-02`, `S-03`, `S-04` | `DirectionalShadowCascades.h:115-118`, `DirectX12Pipeline.cpp:85-95, 219`, `lightingPS.hlsl:242-292, 340-362, 486, 572-617, 988-994`, `DeferredSceneRenderer.cpp:327-328` | 광원 카메라 `pullbackDistance` 도입 + 방향광 불투명 그림자 PSO `depthClipEnable = false`(PSO 키 포함). PCF `SampleCmpLevelZero` 비교 샘플러 + Blocker용 `PointClamp` 분리. 캐스케이드 텍셀 비례 바이어스 + 시간 회전 Vogel Disk. DXR `NormalBias` `0.02m → 0.004~0.008m`, `CalcContactShadow` `Load` 전환·60% 차폐 캡 해제·주 스포트 선택 지원. | GPU `+0.02~0.08 ms`, VRAM `0` | `BINDING_LAYOUT.md` 및 SPIR-V/WGSL 크로스 컴파일 호환 확인 |
| **P1-4** | Probe GI 뒷면 거리 5배 복원 + 얇은 벽 시선 바이어스 관통 억제 | `G-03` | `probeGIBlend.hlsli:27-32`, `probeGISample.hlsli:54-60`, `ProbeGIVolumeComponent.h:56-60` | `rayResult.a < 0` 시 `BACKFACE_DISTANCE_SCALE(5.0f)` 복원(또는 모멘트 제외). `viewDirection` 바이어스에 `saturate(dot(normal, viewDirection))` 가중 적용 및 기본 `ViewBias` `0.15m → 0.08m`. | GPU `0 ms`, VRAM `0` | `ProbeGridCheck` 단위 테스트 기대값 동기화 |
| **P1-5** | 톤매핑 TPDF 디더링 + 선형 HDR 색보정/비네팅 + Specular AA + Bloom Karis + Native TAA 선명도 | `E-01`, `A-05`, `T-02`, `T-04`, `M-05` | `postprocess_tonemappingPS.hlsl`, `colorAdjustmentsPS.hlsl`, `vignettePS.hlsl`, `gbufferPS.hlsl`, `terrainPS.hlsl`, `bloomPrefilterPS.hlsl`, `temporalAAPS.hlsl`, `ViewportDeferredPipeline.cpp:341`, `SamplerDesc.h`, `DirectX12Sampler.cpp:20`, `sharpenPS.hlsl` | 8비트 출력 직전 IGN TPDF 디더링, `ColorAdjustments`/`Vignette` 톤매핑 이전 선형 통합(선택 `R10G10B10A2` LDR 핑퐁). `specularAA.hlsli`(`ddx_fine`/`ddy_fine`, `kappa = 0.15~0.18`), Bloom 4-tap Karis Pre-Filter + NaN 가드, TAA 고휘도 샤프닝 감쇠. Native 100% 내장 CAS 기본 `0.25` + 양자화 음수 `MipLODBias`(-0.25~-0.35) + `sharpenPS` 5-tap CAS 클램핑. | 패스 통합으로 GPU 총합 `±0.05 ms`, VRAM `0` | 기존 `.bampostprocess` 프리셋 대비 강도 점검, S9 체커 모아레와 선명도 균형 확인 |

### Phase 2 — 색역·광량·노출 기준 확립 및 PBR 에너지 보존 (`R2` 판정)

| ID | 과제명 | 평가표 ID | 대상 코드 | 핵심 변경 설계 | 예상 비용(추정) | 리스크 / 선행 |
| --- | --- | --- | --- | --- | --- | --- |
| **P2-1** | ACEScg(AP1) 색역 톤매퍼(ACES Fitted / AgX 선택) + 표준 sRGB OETF + 32³ 3D LUT | `A-01`~`A-05` | `tonemapping.hlsli`, `postprocess_tonemappingPS.hlsl`, `postprocess_tonemapping.frag`, `PostProcessPipeline.cpp` | `sRGB → AP1 → RRT+ODT → sRGB`(또는 AgX Base/Punchy 옵션) 적용 및 중간 회색 `0.18` 매핑 검증. 표준 구간별 `LinearToSRGB` OETF 교체. 톤매핑 패스 내 32³ 3D 컬러 그레이딩 LUT 통합. 런타임 `.png`/`.jpg` 알베도 sRGB 뷰 지원 점검. | GPU `< 0.05 ms`, LUT `128 KB` | 동일 노출에서 중간톤 ~0.6~0.7 스톱 변화 → 기존 씬 노출 재보정 및 GLSL 동기화. 선행: `P1-1` |
| **P2-2** | 물리 광량·노출(EV100) 기준 정립 & `ShadowAmbientFloor` 0 허용 | `L-01`~`L-04`, `G-01`, `A-05` | `LightComponent.h`, `LightSystem.cpp`, `SceneEnvironment.cpp`, `AtmosphereTransmittance.cpp`, `lightingPS.hlsl:1065-1066`, `AutoExposure.h`, `autoExposureHistogramCS.hlsl` | `ShadowAmbientFloor` 셰이더 강제 최솟값 `0.02f → 0.0f` 해제 및 기준 기본값 `0.0f`. `AutoSyncDirectionalLight` 시 CPU `AtmosphereTransmittance`를 대표 태양 직접광에 적용하고 표면/하늘/구름 배율을 단일 상수에서 파생. 수동/자동 노출 EV100 단위 통일 + 자동 노출 중심 가중 측광 + FP16(`65504`) 오버플로 방지 Pre-exposure/정규화 스케일 적용. | CPU `< 0.001 ms`, GPU `~0 ms`, VRAM `0` | 기존 씬 마이그레이션 정책 확정 필요(7절 결정 사항). 선행: `P1-1`, `P1-2` |
| **P2-3** | 다중 산란 GGX 에너지 보상 & `Cavity` / Lagarde Specular AO 연결 | `M-02`, `M-03`, `M-04`, `M-05` | `lightingPS.hlsl:99-130, 651-663, 882-888, 1016-1036, 1114-1122`, `raytracedReflectionRTCS.hlsl`, `terrainPS.hlsl:75`, `MaterialInterface` | 기존 `DefaultBRDFLut`로 IBL·직접광 다중 산란 에너지 보상(Kulla-Conty/Turquin), `E_spec` 반영 `kd` 및 Height-Correlated Smith GGX 정리. `terrainPS.hlsl:75`의 `0.5f` 및 `MaterialConstants.cavity`를 중립값 `1.0f`로 통일한 뒤 `lightingPS` 연결 + Lagarde Specular AO 적용. | GPU `< 0.04 ms`, VRAM `0` | `cavity` 기본값 중립화 미흡 시 전 메시 광택 저하 주의. 선행: `P1-2` |
| **P2-4** | 물리 기반 에너지 보존 다단(6~7 Mip) Bloom 개편 | `A-01`, `A-02`, `T-02` | `BloomEffect.h:13`, `BloomEffect.cpp`, `bloomUpsamplePS.hlsl`, `bloomCompositePS.hlsl` | `BLOOM_MIP_LEVELS` 최대 `7` 동적 산출. 업샘플 `Additive`를 정규화 블렌드로 교체, 합성을 `lerp(scene.rgb, bloom, scatterIntensity)` 에너지 보존 구조로 개편(상위 밉 `RGBA16F` 옵션 검토). | GPU `+0.03 ms`, VRAM `+0.1~2.8 MB` | 기존 프리셋 `Intensity = 1.0` 호환 매핑 필요. 선행: `P1-5` |

### Phase 3 — 실내 반사 가림 · Masked 그림자 · AO/TAA 시간 안정성 완결 (`R3` 판정)

| ID | 과제명 | 평가표 ID | 대상 코드 | 핵심 변경 설계 | 예상 비용(추정) | 리스크 / 선행 |
| --- | --- | --- | --- | --- | --- | --- |
| **P3-1** | 실내 반사 가림 일원화 (Probe 반사 콘 가시성 + RT `ShadeHit` Probe GI 연동) | `M-04`, `M-03` | `probeGISample.hlsli`, `lightingPS.hlsl:1086-1100`, `raytracedReflectionRTCS.hlsl:16-32, 113-204`, `DeferredSceneRenderer.cpp:397-415, 1402-1421` | `SampleProbeSpecularOcclusion`으로 `reflectDir` 방향 거리 아틀라스 기반 차폐 평가(`0.1` 하한 제거, 차폐분은 실내 `probeIrradiance` 근사 대체). `DispatchProbeGIUpdate`를 `RaytracedReflection`보다 선행 배치해 RT `ShadeHit`가 실내 적중 면에 야외 하늘광 대신 Probe GI를 읽게 통일. | GPU `+0.08~0.18 ms`, VRAM `0` | 패스 순서 교체 시 TLAS(`t13, space3`)·상수 버퍼 재바인딩 누락 점검. 선행: `P1-4`, `P2-3` |
| **P3-2** | Masked 알파 컷아웃 그림자 정합화 | `S-05` | `raytracing.hlsli:106-115`, `shadowDepthMaskedPS.hlsl:34-37`, `RaytracingSceneManager.cpp:394-405`, `Texture.cpp`, `TextureImporter.cpp` | DXR `PassesAlphaTest` `Mip 0`(또는 콘 폭 기반 `[0, 1]`) + 정점 컬러 알파 보간 일치. 바람·거리 페이드 식생은 DXR 그림자 제외 후 래스터 Masked 섀도맵 전담. 래스터 섀도 `SampleBias(-1.0)` 및 임포터 커버리지 보존 밉 스케일링 옵션 추가. | Masked 밀집 시 GPU `+0.03~0.10 ms`, VRAM `0` | 선행: `P1-3`(CSM Pancaking) |
| **P3-3** | AO 품질·시공간 안정성 고도화 (GTAO 박막 보정 + 법선/쌍선형/모션벡터 누적 + RTAO 알파) | `G-04`, `G-05`, `T-03` | `screenSpaceAmbientOcclusionCS.hlsl`, `ambientOcclusion.hlsli`, `ambientOcclusionTemporalCS.hlsl`, `raytracedAmbientOcclusionRTCS.hlsl`, `DeferredSceneRenderer.cpp:3370-3415` | GTAO `ThinOccluderCompensation` + 원거리 반경 클램프, Hilbert/IGN+R2 노이즈 전환. `RGBA16F` 이력에 옥타헤드럴 법선 포함 2×2 쌍선형 + `_MotionVectors` 재투영 및 공간 필터 분리. RTAO에서 Bindless 유효 시 `PassesAlphaTest` 실행. | GPU `+0.10~0.20 ms`(반해상도 옵션 시 `-0.35 ms`), VRAM `0` | `AmbientOcclusionParams` C++ `static_assert`와 HLSL 동시 갱신 |
| **P3-4** | TAA 깊이 Disocclusion 리젝션 + 식생 바람 모션 벡터 + 반투명 Reactive Mask | `T-03`, `T-01` | `temporalAAPS.hlsl:175-214`, `DeferredSceneRenderer.cpp:2981-3070`, `Renderer.cpp:1648-1868`, `motionVectorVS.hlsl`, `foliageWind.hlsli` | `TemporalColor.a` 선형 거리 기반 Disocclusion 판정(`NdotV` 비례 허용치로 스침각 오판 방지). 이전 프레임 바람(`prevTime`, `prevFoliageWind`) 차이를 `motionVectorVS`·식생 드로우에 반영. `R8_UNORM` Reactive Mask 추가(TAA·FSR 공용) 및 저알파(`alpha < 0.25`) 반투명 모션 덮어쓰기 차단. | GPU `+0.10~0.30 ms`(바람 시), VRAM `+2.1 MB` | 스침각 바닥에서 지터 깜빡임(`T-01`) 회귀 점검 |
| **P3-5** | Probe GI 양면 재질 플래그 지원 | `G-02`, `G-03` | `RaytracingInstanceData.h`, `RaytracingSceneManager.cpp:284-318`, `probeGITraceRTCS.hlsl:191-194` | `MaterialFlags` 여유 비트에 `FLAG_MATERIAL_TWO_SIDED`(`CullMode::None`) 기록, 양면 뒷면 적중을 벽 내부가 아닌 반전 법선 정상 셰이딩으로 처리. | GPU `0 ms`, VRAM `0` | 선행: `P1-4` |

### Phase 4 — 대기 · 구름 · 동적 IBL · 수면 · 젖음 환경 품질 고도화 (`R4` 판정)

| ID | 과제명 | 평가표 ID | 대상 코드 | 핵심 변경 설계 | 예상 비용(추정) | 리스크 / 선행 |
| --- | --- | --- | --- | --- | --- | --- |
| **P4-1** | 동적 하늘 IBL 해상도 상향(`128/64`) 및 캡처 고도 연동 | `E-03`, `M-01`, `L-02` | `DynamicSkyIBL.cpp:18-26, 126-272`, `skyIblCaptureCS.hlsl:24`, `skyIblFilterCS.hlsl` | `CaptureSize 64 → 128`(+밉 체인 PDF 필터링), `SpecularSize 32 → 64`(6밉), 카메라 고도(`max(cameraPos.y, 2.0)`) 반영. 신규 `SkyAtmosphere` 기본 `EnableDynamicSkyIBL = true` 검토. | GPU `+0.05~0.30 ms`(분산), VRAM `+1.3 MiB/씬` | 선행: `P1-1`, `P1-2` |
| **P4-2** | 볼류메트릭 구름 저각도 가로띠·수직 층 분리 해결 | `E-01`, `E-03` | `cloud.hlsli:111-289`, `cloudSunCache.hlsli`, `cloudSunCacheCS.hlsl`, `DeferredSceneRenderer.cpp:78-118`, `CloudTextureGenerator.cpp:81-124`, `CloudResources.cpp:28-55` | 3D Shape Y축 비반복 스케일(`* 0.45f`) 및 완만한 높이 곡선으로 층 분리 해소. `CloudSunCache` 범위 집중(`15km`/워핑) + `HEIGHT 64 → 128` + `R16F`(VRAM 6MB 유지) + 슬라이스 `substeps 4 → 8`. 비캐시 근거리 집중 + 원거리 해석적 광학 깊이. `BaseShape` `128³ RGBA8` 또는 `64³ RGBA16F` 상향. | `_CloudSunCache + _CloudTrace` 목표 `0.8~1.4 ms`, 노이즈 `+1.7~2.4 MiB` | `CloudResources` 디스크 캐시 버전 키 반드시 동반 갱신. 선행: `P1-1` |
| **P4-3** | Aerial Perspective 기본 활성화 정비 및 반투명·유리·파티클·Unlit 통합 | `E-02`, `E-01` | `SkyAtmosphereComponent.h:89`, `lightingPS.hlsl:873-879`, `glassPS.hlsl`, `forwardTransparentPS.hlsl`, `forwardParticlePS.hlsl`, `ShaderGraphCompiler.cpp:1559`, `DeferredSceneRenderer.cpp:175-176` | `translucentAtmosphere.hlsli` 공용화(이미 바인딩된 `b1/t16, space3` 활용), `glassPS`/`waterPS` 이중 감쇠 방지(`surfaceWeight` 가중), 월드 Unlit 선택 적용(2D UI/기즈모 제외), Fog `AutoSyncAtmosphere`에 태양 고도 연동 지평선 색 반영. | 정지 뷰 `0 ms`/이동 `~0.03 ms` + 반투명 `< 0.05 ms`, VRAM `1.03 MiB/뷰` | 선행: `P1-1` |
| **P4-4** | `CameraBuffer` 16.4KB `GroundWetnessGrid` 텍스처 분리 및 월드 젖음 확장 | 성능, `M-05` | `CameraBuffer.h`, `RainImpactWetness.h`, `SceneEnvironment.cpp`, `DeferredSceneRenderer.cpp:783-794`, `common.hlsli`, `surfaceWetness.hlsli`, `terrainPuddles.hlsli` | `b0, space0`에서 17.2KB 강우 격자·패치 제거(`CameraBuffer` ~600B로 축소) → 2D `256² R16F`(128KB) 월드 프로젝션 텍스처 + 높이 비교로 경사·계단·다층 지형 및 `terrainPuddles` 통합. | 프레임당 CB 복사 수백 KB 절감, VRAM `+128 KB` | `BINDING_LAYOUT.md`, 전 셰이더 재컴파일, `ShaderGraphCheck` 동기화 |
| **P4-5** | 수면 물리 프레넬·다중 대역 노멀/Specular AA·강우 리플 & 스킨드 젖음 수정 | `M-03`, `E-03`, `S6` | `waterPS.hlsl`, `oceanPS.hlsl`, `wavePS.hlsl`, `waterLighting.hlsli`, `SceneEnvironment.cpp:365-409`, `surfaceWetness.hlsli:64-91`, `gbufferSkinningVS.hlsl`, `ShaderGraphCompiler.cpp:1490-1505` | 수면 `fresnel * 0.35~0.4` 제거 및 3옥타브 노멀 + `fwidth` Specular AA + 절차적 강우 리플. 스킨드 젖음 하위 본 자가 콜라이더 제외, 중거리 수막 거칠기 응답 보강, `gbufferSkinningVS` ↔ `ShaderGraph` `PS_INPUT` 시그니처 일치. | 수면 `+0.05~0.10 ms`, 젖음 `~0 ms`, VRAM `0` | 수면 프레넬 복원은 `P1-1`·`P4-1` 이후 조정 |

### Phase 5 — 업스케일링 완결 및 아키텍처·대역폭 확장 (`R5`, 측정 손익 기반 선택)

| ID | 과제명 | 평가표 ID | 대상 코드 | 핵심 변경 설계 | 예상 비용(추정) | 리스크 / 선행 |
| --- | --- | --- | --- | --- | --- | --- |
| **P5-1** | FSR·NativeTSR 완결 및 DoF/Outline 좌표·지터 정합화 | `T-01`, `T-03`, `T-04` | `FSRUpscaler.cpp:97-136`, `DeferredSceneRenderer.cpp:2979-3030, 3139-3183`, `dofPrefilterPS/dofCompositePS.hlsl`, `outlinePS.hlsl`, `ClientRenderPipeline.cpp:168-198` | FSR 정적 픽셀 카메라 모션 채우기(`ResolveCameraMotionCS`) + 실카메라 Near/Far/FOV 전달. `NativeTSR` `TemporalColor0/1` 출력 해상도(`DisplayW×H`) 승격. `DoF`/`Outline` G-Buffer `GetDimensions` UV 스케일 + `TemporalJitterNDC` 역보정. `ClientRenderPipeline` 동일 연결. | `ResolveCameraMotionCS` `+0.05 ms` (FSR 활성 시) | FSR 지터·모션 X/Y 부호 정합성 S9 패닝 검증 필수. 선행: `P3-4` |
| **P5-2** | 하이브리드 Hi-Z SSR 도입 및 3단 반사 폴백 | `M-04`, `M-01` | 신규 `hizMipCS.hlsl`, `screenSpaceReflectionCS.hlsl`, `DeferredSceneRenderer.cpp`, `lightingPS.hlsl` | 반해상도 Hi-Z 피라미드 + 계층적 SSR 구축, `RT → SSR(지형·비DXR 포함) → Probe 감쇠 IBL` 3단 폴백. | GPU `+0.35~0.60 ms`, Hi-Z `+2 MB` | 이전 프레임 컬러 의존성·화면 가장자리 페이드 처리. 선행: `P3-1` |
| **P5-3** | Volumetric Atmosphere 지터·반해상도 시간 누적 & DXR 그림자 모션·다중 Probe GI 볼륨 | `E-02`, `S-01/04`, `G-01/03`, `T-03` | `postProcessAtmospherePS.hlsl`, `raytracedShadowTemporalRTCS.hlsl`, `DeferredSceneRenderer.cpp:1545-1703` | Volumetric Fog 서브스텝 IGN 지터(+반해상도 시간 누적 옵션) 및 이중 안개 인스펙터 안내. DXR 소프트 섀도 `_MotionVectors` 연동 + 반그림자 급변 리셋. Probe GI 아틀라스 씬 단위 소유(최대 2~4 볼륨 블렌딩, 다중 뷰 VRAM/추적 -50%). | 다중 뷰 VRAM `-7.4 MB/뷰`, GPU 추적 `-50%` | 씬 해제·PIE 전환 시 `DeferRelease` 수명 검증 필수. 선행: `P3-1`, `P3-5` |
| **P5-4** | G-Buffer `Position`(`RGBA32F`) 제거 & 후처리 RG Transient 풀 실연동 | 대역폭·VRAM 최적화 | `DeferredProfilePasses.cpp:320-342`, `PostProcessPipeline.cpp:293-387`, `RGTransientResourcePool.cpp` | `D32_FLOAT` 통일 + 공용 `ReconstructWorldPosition` 전환(`PickingId` 분리). 후처리 중간 타깃을 RenderGraph Transient 풀로 에일리어싱. | **G-Buffer `-24.9 MB/뷰`(대역폭 ~30% 절감)**, 후처리 중간 RT 40~60% 절감 | `gPosition` 참조 전 셰이더 Image Parity 검증 필수. 선행: `G0-3` |

---

## 5. Gate 0 (R0 기준선 확보) 실행 체크리스트

`R0` 촬영 전 아래 6단계를 순서대로 고정하고 확정 값을 [RenderingQualityScorecard.md](../../Testing/RenderingQualityScorecard.md) 1절·4절에 기입한다.

- [ ] **1. 기준 장면 자립화 및 Git 추적 확인**
  - `Assets/Scenes/RenderingFeatureLab.bamscene.json`의 외부 절대 경로(`I:/Assets/...`, `Mount://KennyPack/...`) 제거 및 누락 에셋 경고 로그 `0건` 확인
  - Entity 21 `GI probe volume (box)` 크기 `[9.6, 5.8, 9.6]` 교정, Entity 2 수동 2D HDR(`grasslands_sunset_4k.hdr`) 해제 및 `EnableDynamicSkyIBL = true` 설정
  - 원경 대기 표지(`Z = +150m, +600m, +2500m, +8000m`) 배치로 `E-02` 판별 대상 확보
- [ ] **2. 샷 카메라 8종 고정** (공통 `FOV = 60°`, `Near = 0.1`, `Far = 10000`, `OverrideDepthOfField = false`)
  - `S0` (`Camera_S0_Overview`): `pos [0, 7, -24]`, `rot [14, 0, 0]`
  - `S1` (`Camera_S1_GIBox`): `pos [-17, 2.6, -2.5]`, `rot [4, 0, 0]`
  - `S2` (`Camera_S2_DarkRoom`): `pos [26, 1.8, -2.0]`, `rot [3, 0, 0]`
  - `S3` (`Camera_S3_AOContact`): 영역 3 계단·5cm 틈·2cm 띄운 판 근접
  - `S4` (`Camera_S4_SoftShadow`): 영역 4 6m 기둥·Masked 판·높이별 상자 그림자 바닥
  - `S5` (`Camera_S5_MaterialSpheres`): 영역 5 거칠기 단계 구체열 + HDR 발광체
  - `S6` (`Camera_S6_SkinnedFox`): `pos [1.8, 1.4, 6.8]`, `rot [8, -28, 0]`
  - `S9` (`Camera_S9_TAABarsChecker`): 영역 9 얇은 막대·비스듬한 체커 바닥
  - *(환경 보조 샷)*: 구름(`EnvironmentCloudCumulusStudy`)·수면(`EnvironmentCoast`) 고정 카메라 각 1종(`E-Cloud`, `E-Water`)
- [ ] **3. 조명 프리셋 `D1 / D2 / D3` 수치 고정 (`Latitude = 30.0` 필수)**
  - **D1 (정오 60.0°)**: `Latitude = 30.0`, `TimeOfDay = 12.0`, `Sun.IsEnabled = true`, `Intensity = 3.0`, `Color = [1.0, 0.95, 0.85]`, `EnableDynamicSkyIBL = true`
  - **D2 (저각도 8.01°)**: `Latitude = 30.0`, `TimeOfDay = 17.38`, 나머지 D1 동일
  - **D3 (하늘광만)**: `Latitude = 30.0`, `TimeOfDay = 12.0`, `Sun.IsEnabled = false`, `AutoSyncDirectionalLight = false`, `CustomSunIntensity = 0.0`, `EnableDynamicSkyIBL = true`
- [ ] **4. 렌더 옵션·노출·후처리·랜덤성 고정**
  - Game View **FHD (`1920×1080`)**, 내부 해상도 `100%`, 동적 해상도·FSR `Off`, TAA `On`
  - 프로젝트/뷰포트의 `AmbientOcclusion` 모드(`ScreenSpace` vs `Raytraced`), `RaytracedShadow`, `RaytracedReflection`, `ProbeGI` 활성 여부를 평가표 1절에 명시 고정
  - `Auto Exposure = Off`, `Tone Mapping = On (Exposure = 1.0, Gamma = 2.2)`, `Bloom = On (Intensity = 1.0, Threshold = 1.0, Scatter = 0.7, SoftKnee = 0.5)`, 기타 후처리 전부 `Off`
  - `EnableTimeProgression = false`, `WindSpeed = 0`, `MorphSpeed = 0`, 정지 샷에서는 Fox 애니메이션 정지(`S6_Move`에서만 재생)
- [ ] **5. 수렴 대기 및 `F11` 캡처**
  - 대상 샷 카메라만 `IsMainCamera = true` 전환 → **Game View 클릭(포커스 유지, 15 FPS 쓰로틀링 해제)** → 최소 1초 이상(Probe GI 볼륨 변경 직후 400프레임≈7초) 대기 → `F11` 캡처 → `Saved/QualityRuns/R0/<샷>_<조건>.png`로 정리
- [ ] **6. 단일 뷰 GPU ms 계측**
  - **Release 빌드**, VSync `Off`, GPU 디버그 레이어 비활성, **Scene View 닫기/백그라운드 숨김** 후 `MetricsPanel → Capture (300 프레임, R0_<샷>_<조건>)` → `Saved/PerfCaptures/R0_*.csv` 주요 패스 Mean/P95를 평가표 4절에 동반 기록

---

## 6. R0 기준선 캡처로 확정해야 할 미확인 가설 목록

정적 분석으로 결함 메커니즘을 확인했으나, 실제 화면에서 지배 비중과 튜닝 수치를 `R0` 캡처·진단 타깃으로 확정해야 하는 항목이다.

| 번호 | 미확인 가설 | 확인 샷·조건 | 진단 타깃 / A·B 대조 방법 |
| --- | --- | --- | --- |
| **H-01** | Game View 기본 실행 시 `AmbientOcclusion`·`RaytracedReflection`·`ProbeGI`가 `Inherit → Off`로 꺼져 `G-02~05`, `M-04`가 평가 불가(`-`) 상태일 가능성 | `S1~S5`, `D1·D3` | 프로젝트 설정 및 `_ProbeGIIrradiance`, `_AmbientOcclusion0`, `_RaytracedReflection` 생성 여부 확인 |
| **H-02** | `RenderingFeatureLab`의 2D `.hdr` IBL 오염 및 `Wrap` BRDF LUT가 `S5` 구체 거칠기 단계·실루엣 테두리에 미치는 실제 시각 비중 | `S5`, `D1·D3` | 기존 2D `.hdr` 유지 vs DynamicSkyIBL 전환 비교 및 `S5` 구체 외곽 1~2px 확대 확인 |
| **H-03** | `atmosphereSkyPS` 이중 톤매핑에 의한 하늘-반사 괴리 및 `A-02` 화이트아웃에서 가산 Bloom vs ACES 커브의 기여 비중 | `S0`, `S5`, `D1·D2` | `Bloom` On/Off 대조 캡처 및 화면 하늘 vs `S5` 거울 구체 색조 비교 |
| **H-04** | 비압축 `.png` 직접 로드(sRGB 미디코딩)가 기준 장면 18% 회색 기준 물체(`A-04`) 및 채도(`A-03`)를 얼마나 왜곡하는지 | `S0`, `D1·D3` | 참조 텍스처 확장자(`.bamtex`/`.dds` vs `.png`) 및 알베도 버퍼 확인 |
| **H-05** | `D1 → D2(8°) → D3` 전환 시 태양 대기 투과 미적용과 `ShadowAmbientFloor = 0.15`의 체감 영향 | `S0`, `S4`, `D1~D3` | 동일 수동 노출 비교 및 `ShadowAmbientFloor` `0.15` vs `0.0` 대조(`L-04`, `G-01`) |
| **H-06** | `D2`(8°)에서 6m 기둥 그림자가 Cascade 0 Near 클리핑으로 끊기는지, `S3·S4` 2cm 판이 DXR `NormalBias = 0.02m`로 뚫리는지 | `S0_D2`, `S3_D1`, `S4_D1·D2` | `DEBUG_CASCADE_COLORS` 경계 확인 및 `_RaytracedShadowMask` 2cm 판 하부 열람 |
| **H-07** | `S4` Masked 판 구멍 손실(`S-05`)의 주원인이 DXR `Mip 1.0`인지, 비보존 밉맵인지, RT 24px 공간 필터인지 분리 | `S4_D1` | `RaytracedShadow` On/Off 및 `SourceAngle 0°` vs `1°`에서 `_RaytracedShadowTrace` 비교 |
| **H-08** | `S1·S2` 실내 하늘 반사 누출(`M-04`)에서 `roughness >= 0.6` IBL 폴백 vs RT `ShadeHit` 야외 환경광의 지배 비중 | `S1_D1`, `S2_D1` | `RaytracedReflection` On/Off 및 `_RaytracedReflection` 실내 벽 색조 확인 |
| **H-09** | `S2` 모서리 빛샘(`G-03`)이 `ViewBias = 0.15m` 때문인지 `probeGIBlend` 뒷면 거리 오염 때문인지, `S3_D3` GTAO 헤일로 심각도 | `S2_D1`, `S3_D3` | `ProbeGI.DebugView` 시선각 변화 비교, GTAO vs RTAO A·B 비교 |
| **H-10** | `T-02`(정반사 반짝임)에서 Specular AA vs Bloom Karis vs DXR 비누적 비중, `T-03`(Fox 고스팅)에서 깊이 Disocclusion 비중, `E-01`/`A-05` 8비트 밴딩 심각도 | `S5`, `S6`, `S9`, `S0_D2`, `S2_D1` | Bloom/DXR On/Off 이동 캡처, `S6` 연속 프레임 비교, `S0_D2`/`S2_D1` 원본 PNG 히스토그램 점검 |
| **H-11** | FSR 2.4(`ffx_upscale`)에서 `NO_MOTION` 제거 후 지터·모션 벡터 X/Y 부호 정합성 및 `T-04`/`T-01` 최적 `MipLODBias`·CAS 수치 | `S9` 정지·패닝 | `MipLODBias`(-0.25 vs -0.5) × CAS(0.15~0.30) 대조 및 FSR 패닝 테스트 |

---

## 7. 착수 전 확정할 설계 결정 사항

Phase 2 이후 코드 변경에 들어가기 전에 다음 3가지를 확정하고 이 문서에 결정을 기록한다.

1. **톤매퍼 기본 커브 (`P2-1`)**: 색역 변환 포함 **ACES Fitted(AP1)** 기본 vs 하이라이트 색 보존(`A-01`)에 유리한 **AgX** 기본(또는 톤매퍼 열거형으로 둘 다 제공).
2. **물리 광량 단위 전환 정책 (`P2-2`)**: 기존 씬 호환을 위해 `LightUnit`(`Unitless` / `Physical Lux·Lumen`) 옵션을 병행할지, 엔진 정규화 물리 스케일(예: `1 unit = 10,000 lx` + EV100 노출)로 일괄 마이그레이션할지.
3. **Gate 0 외부 에셋 대체 방식 (`G0-1`)**: `RenderingFeatureLab`의 `Mount://KennyPack/...` 데칼 텍스처를 `Engine://Texture/` 공용 테스트 텍스처로 치환할지, `Assets/Scenes/RenderingFeatureLab/` 전용 경량 PNG를 추가해 Git 추적할지.

---

## 8. 작업·검증·기록 규칙

- 이 계획의 각 단계 구현과 검증은 루트 `AGENTS.md` 2절을 따른다. 빌드(`cmake`, `msbuild`), CTest, 에디터 화면 캡처 및 성능 측정은 사용자가 직접 실행한다.
- 셰이더 바인딩 슬롯·상수 버퍼·루트 시그니처를 변경하는 과제(`P1-2`, `P1-3`, `P3-3`, `P4-4`)는 반드시 [Shader/BINDING_LAYOUT.md](../../Shader/BINDING_LAYOUT.md)의 변경 체크리스트와 C++ `static_assert`를 함께 갱신한다.
- 신규 에디터 옵션·디버그 뷰 문구는 생성 JSON이 아닌 원본 CSV(`Engine/Resources/Data/Localization/Engine.csv`, `Editor/Resources/Data/Localization/*.csv`)에 한·영 동시 등록한다.
- 회차별 화질 판정과 GPU ms 기록은 [RenderingQualityScorecard.md](../../Testing/RenderingQualityScorecard.md) 4절에, 코드 변경과 검증·미검증 범위는 [ImplementationLog.md](../../History/ImplementationLog.md)에 남긴다.

## 9. 진행 기록 (2026-12-09)

- **P1-1:** `atmosphereSkyPS.hlsl`의 자체 ACES·`saturate` 제거 코드 작성. 사용자 캡처로 하늘 Bloom 문제를 확인했고 하늘 복사 배율 `×20`이 원인임을 확인해 `SKY_RADIANCE_SCALE`(현재 `3.0`)로 낮췄다.
- **P2-2 일부:** `ShadowAmbientFloor` 셰이더 하한 `0.02`를 `0`으로 해제. 물리 광량 단위·EV100·`AutoSyncDirectionalLight`의 단일 상수 파생은 미착수.
- 진단과 실제 확인 범위는 [ImplementationLog.md](../../History/ImplementationLog.md)의 같은 날짜 항목에 있다. 이 환경(동적 IBL 켬, Sky Light 끔)에서의 캡처 확인이며 R0 기준선과의 비교는 아니다.
- **P2-1 일부(2026-12-09):** 톤매핑 머티리얼에 정수 `Mode`(0 기존 ACES, 1 ACES Fitted AP1, 2 PBR Neutral, 3 없음)와 `Srgb`(0 감마, 1 sRGB)를 추가. 기본은 기존 동작이다. AgX와 3D LUT는 미구현이고 SDL GPU 경로는 미동기화.
- **P2-2 추가:** `SkyRadianceScale`(컴포넌트 속성), `SkyFollowsSunIntensity`(방향광 세기가 하늘·환경광에 곱해질지), Scene 뷰의 환경광 경로 표시. 물리 광량 단위와 EV100은 미착수.
- 변경은 모두 컴파일·화면 확인 전이다. 자세한 내용과 미검증 항목은 [ImplementationLog.md](../../History/ImplementationLog.md)의 같은 날짜 두 번째 항목에 있다.
- **2026-12-17 1차 반영 및 실환경 검증 완료 (`G0-2`, `G0-3`, `P1-2` 일부, `P1-4`, `P1-5` 3종, FSR 정적 모션 리졸브)**:
  - `MAX_TIMESTAMP_QUERIES` `128 → 512`, `PerfCaptureRecorder`에 `LightingPass`/`ForwardOpaquePass` 요약 추가, `DeferredProfilePasses::SyncTransientPool` 유령 VRAM 할당 중단, `SceneViewportPanel` FSR 타깃 조회 복구.
  - `lightingPS.hlsl`·`waterLighting.hlsli` 동적 밉 수 조회(`GetDimensions`), `probeGIBlend.hlsli` 뒷면 거리 5배 복원, `probeGISample.hlsli` 시선 바이어스 코사인 감쇠, `postprocess_tonemappingPS.hlsl` IGN TPDF 디더링, `bloomPrefilterPS.hlsl` 4-tap Karis + NaN 가드, `sharpenPS.hlsl` 5-tap CAS 클램핑.
  - `resolveCameraMotionCS.hlsl` 추가 및 실제 카메라 Near/Far/FOV 전달로 AMD FSR 화면 떨림 해소(`RenderingFeatureLab` MCP 캡처 확인).
- **2026-12-17 2차 반영 및 실환경 검증 완료 (`P2-4`, `P1-3` 일부, DX12 RTV/DSV 힙 확장)**:
  - `BloomEffect.h/.cpp`·`bloomUpsamplePS.hlsl`·`bloomCompositePS.hlsl`: 6-Mip(`1/2~1/64`) + `AlphaBlend(0.5)` 정규화 업샘플 + 에너지 보존 `lerp` 합성으로 하이라이트 화이트아웃 해소.
  - `DirectionalShadowCascades.h`: `pullback = max(radius * 2.0f, 60.0f)` 적용으로 CSM 상류 캐스터 Near 클리핑 해소.
  - `DirectX12RHI.cpp`: RTV/DSV 디스크립터 힙 용량 `256 → 1024 / 512` 확장 (`RenderingFeatureLab` MCP 캡처 확인).
- **2026-12-17 3차 반영 (`P2-1` AgX, `P3-1` 실내 Probe GI 정반사 가림, `EmissivePower`, Bloom `0.18` 조정)**:
  - `tonemapping.hlsli`·`PostProcessPipeline.cpp`: `AgXToneMap` (`Mode 4: AgX Base`, `Mode 5: AgX Punchy`) 추가 및 `RenderingFeatureLab` 실환경 캡처 확인.
  - `lightingPS.hlsl`: Probe GI 정반사 `0.1` 하한 제거 + 차폐분 실내 프로브 간접 반사 대체 (`S1 GI Box` 실환경 확인).
  - `MaterialInterface.cpp`·`gbufferPS.hlsl`·`bloomCompositePS.hlsl`: 내장 `EmissivePower` (`0~50`, 기본 `1.0`) 추가 및 Bloom 합성 계수 `0.08 → 0.18` 조정 (재빌드 확인 대기).
- **2026-12-17 4차 반영 및 실환경 검증 완료 (`P3-3` AO 품질·시공간 안정성 고도화)**:
  - `ambientOcclusion.hlsli`·`screenSpaceAmbientOcclusionCS.hlsl`·`ambientOcclusionTemporalCS.hlsl`: IGN+R2 노이즈, 5×5비트 옥타헤드럴 법선 패킹, GTAO 박막 오클루더 보정, 2×2 쌍선형·깊이/법선 가중 시간 재투영 적용 및 `RenderingFeatureLab` `S3` GTAO/RTAO MCP 캡처 검증 완료.
- **2026-12-17 5차 반영 및 실환경 검증 완료 (`P3-4`, `P4-1`, `P4-2`, `P4-5` 일부)**:
  - `temporalAAPS.hlsl`: `History.a` 선형 카메라 거리 기반 깊이 Disocclusion 리젝션 추가.
  - `DynamicSkyIBL.cpp`: 동적 하늘 IBL `CaptureSize 64→128`, `SpecularSize 32→64`, `SpecularMips 5→6`.
  - `cloud.hlsli`: `shapeCoord.y *= 0.45f` 수직 층 분리 해소, `CumulusHeightGradient` 상부 페이드 완화, 광원 스텝 근거리 6km 집중.
  - `waterPS.hlsl`·`oceanPS.hlsl`·`wavePS.hlsl`: `fresnel * 0.4~0.55` 인위 감쇠를 `saturate(fresnel * 0.92f)`로 복원 (`NatureValley` MCP 캡처 확인).
- **2026-12-17 6차 반영 및 실환경 검증 완료 (`P3-1` RT 반사 `ShadeHit` Probe GI 연동, `P3-5` Probe GI 양면 재질 지원)**:
  - `DeferredSceneRenderer.h`·`DeferredSceneLighting.cpp`·`DeferredSceneRaytracing.cpp`·`raytracedReflectionRTCS.hlsl` (`P3-1`): `DispatchProbeGIUpdate`를 `DispatchRaytracedReflection`보다 선행 실행해 `RaytracedReflectionParams`(64→144B)에 Probe GI 아틀라스 Bindless 인덱스를 전달하고, 실내 적중 면 `ShadeHit`에 `SampleProbeIrradiance`를 보간 적용해 실내 반사 하늘광 누수를 해소(`RenderingFeatureLab` `GI Box`·`Dark Room` MCP 확인).
  - `shading_flags.hlsli`·`RaytracingSceneManager.cpp`·`probeGITraceRTCS.hlsl` (`P3-5`): `FLAG_MATERIAL_TWO_SIDED` (`1u << 23u`) 추가 및 양면 재질 뒷면 적중 시 반전 법선 정상 셰이딩 적용.
- **2026-12-17 7차 반영 및 실환경 검증 완료 (`P3-4` 식생 바람 모션 벡터 및 저알파 반투명 모션 차단)**:
  - `foliageWind.hlsli`·`motionVectorFoliageVS.hlsl`·`Renderer.h`·`DeferredSceneRenderer.h`·`DeferredScenePostProcess.cpp`·`RendererMotion.cpp`: 이전 프레임 시각(`m_PreviousMotionTime`) 기반 식생 바람 모션 벡터 생성(카메라 45m 이내 가시 `FoliageDrawBatch`) 및 `baseColor.a < 0.25f` 저알파 반투명 모션 덮어쓰기 차단(`NatureValley` TAA 활성 MCP 확인).
- **2026-12-17 8차 반영 및 실환경 검증 완료 (`P3-2`, `P2-3` 일부, 식생 적설 및 Simplex 눈더미 노이즈)**:
  - `raytracing.hlsli`·`shadowDepthMaskedPS.hlsl` (`P3-2`): `PassesAlphaTest` 3정점 `vertexAlpha` 보간 + Mip 0 샘플링 및 Masked 그림자 `SampleBias(-1.0)` 적용.
  - `lightingPS.hlsl` (`P2-3` 일부): `ComputeSpecularOcclusion` (Lagarde 2014) Stage 6 `specularIBL` 적용.
  - `foliageWind.hlsli`·`surfaceAccumulation.hlsli`: 나무 적설 하중 처짐·잎 분포 보완 및 `WeatherSimplexNoiseDeriv` 2D Simplex + 해석적 도함수로 지형 눈더미 격자선 근본 제거 (`NatureValley` G-Buffer/최종 합성 MCP 캡처 확인).
- **2026-12-17 9차 반영 및 실환경 검증 완료 (`P1-2` 완결, `P2-3` 완결 확인, 식생 폭설 보완)**:
  - `skyIblFilterCS.hlsl`·`IBLManager.h`·`DynamicSkyIBL.cpp`·`DeferredSceneLighting.cpp`: 정적 `.hdr` 큐브맵 128-샘플 PDF 밉 필터링 + GPU `StaticIblConvolve` 캐시(`32²`/`128²` 7밉) 연동(`RenderingFeatureLab` `grasslands_sunset_4k.hdr` MCP 검증). `P2-3`은 기존 `energyCompensation`·`cavityOcclusion` 및 8차 `ComputeSpecularOcclusion`으로 완결 확인.
  - `surfaceAccumulation.hlsli`: 폭설 구간 풀 파묻힘 상한(`0.78`) 및 나뭇잎 아랫면 회청색 서리 음영(`underFrost`) 보완(`NatureValley` MCP 확인).
- **2026-12-17 10차 반영 및 실환경 검증 완료 (`P5-3` 일부: Volumetric Fog IGN 지터 + DXR 소프트 섀도 모션 재투영·리셋)**:
  - `postProcessAtmospherePS.hlsl`: `AtmosphereIGN` 서브스텝 지터로 볼류메트릭 안개 밴딩 완화(`NatureValley` MCP 확인).
  - `raytracedShadow.hlsli`·`DeferredSceneRaytracing.cpp`·`raytracedShadowTemporalRTCS.hlsl`: `_MotionVectors` Bindless 연동 재투영 및 반그림자 급변 리셋 적용(`RenderingFeatureLab` MCP 확인).
- **2026-12-17 11차 반영 및 실환경 검증 완료 (`P5-1` DoF·Outline 정합화, `P4-2` CloudSunCache 고도화)**:
  - `dofPrefilterPS.hlsl`·`dofCompositePS.hlsl`·`outlinePS.hlsl`: `gPosition.GetDimensions` 기반 G-Buffer UV 스케일 정합화(`RenderingFeatureLab` FSR Quality 1.5x 업스케일 `Outline`/`DoF` MCP 검증).
  - `cloudSunCache.hlsli`·`cloudSunCacheCS.hlsl`·`DeferredSceneRenderer.cpp`: `HEIGHT 64→128`, 범위 `30km→15km`, `substeps 4→8` 상향(`EnvironmentCloudCumulusStudy` MCP 검증).
- **2026-12-17 12차 반영 및 실환경 검증 완료 (`P4-4`: `CameraBuffer` `GroundWetnessGrid` Bindless 텍스처 분리)**:
  - `CameraBuffer.h`·`common.hlsli`·`surfaceWetness.hlsli`·`DeferredSceneRenderer.h/.cpp`·`BINDING_LAYOUT.md`: `GroundWetnessWater[1024]` 제거로 `CameraBuffer` `18,144 B → 1,776 B` 축소, `64×64 R32_FLOAT` Bindless 텍스처 전환(`EnvironmentRainImpactStudy`·`NatureValley` MCP 검증).
- **2026-12-17 13차 반영 및 실환경 검증 완료 (`P2-2` 일부: 중심 가중 측광 + FP16 오버플로·NaN 방어)**:
  - `autoExposureHistogramCS.hlsl`·`lightingPS.hlsl`: 중앙 가우시안 측광 가중치 및 `MakeOutput` 직전 `65000.0` FP16 클램프·NaN/Inf 가드 적용(`NatureValley` 핫 리로드·`Auto Exposure` MCP 검증). (전면 Lux/EV100 단위 통일은 기존 씬 마이그레이션 정책 확정 후 후속.)
- **2026-12-18 14차 반영 및 실환경 검증 완료 (`P4-3` 완결, `P1-5` 선형 HDR 색보정/비네팅)**:
  - `ShaderGraphCompiler.cpp`·`ShaderGraphCheck.cpp` (`P4-3`): `ForwardTransparent`·`Particle` 그래프 생성 HLSL에 `aerialPerspective.hlsli`·`TranslucentAtmospherePassData`(`b1, space3`)·`ApplyAerialPerspective` 통합(굴절 배경 이중 감쇠 방지 포함) 및 `ShaderGraphCheck` 통과.
  - `PostProcessMaterialEffect.h`·`PostProcessPipeline.cpp`·`colorAdjustmentsPS.hlsl` (`P1-5`): `Color Adjustments`·`Vignette`를 톤매핑 이전 선형 HDR(`RGBA16F`, `WritesHdr() = true`, `0.18` 중간 회색 기준)로 이동하고, 구형 씬 프리셋 로드 시에도 모든 `WritesHdr()` 효과가 `Tone Mapping` 앞으로 자동 정렬되도록 수정(`NatureValley` MCP 실환경 검증 완료).
- **2026-12-18 15차 반영 및 실환경 검증 완료 (`P5-2` 하이브리드 Hi-Z SSR + 3단 반사 폴백)**:
  - `screenSpaceReflectionCS.hlsl`·`DeferredProfileShaders.cpp`·`DeferredSceneRenderer.h/.cpp`·`DeferredSceneLighting.cpp`: 32-Step 지수 간격 지터 레이마칭 + 8×8 Max-Depth Hi-Z 조기 스킵 + 5-Step 이진 탐색 + 이전 프레임 `_SceneColorCopy` 재투영 기반 SSR을 구축하고, `t15` Premultiplied `RGBA16F` 슬롯을 공유해 `RT → SSR → Probe 감쇠 IBL` 3단 반사 폴백을 완성(`RenderingFeatureLab` `GI Box` `RaytracedReflection Off/On` MCP 비교 및 D3D12/셰이더 오류 0건 확인).
- **2026-12-18 16차 반영 및 실환경 검증 완료 (`P5-4` `D32_FLOAT` 통일 · `GBuffer_Position` 제거 · `GBuffer_Picking` 분리)**:
  - `RHIPipeline.h`·`DeferredProfilePasses.h/.cpp`·`ViewportDeferredPipeline.h/.cpp`·`PostProcessPipeline.cpp`·`worldPosition.hlsli`: 깊이 포맷을 `D32_FLOAT`로 통일하고, G-Buffer RT4를 `GBuffer_Position`(`RGBA32F`, 16 B/px)에서 `GBuffer_Picking`(`R32_FLOAT`, 4 B/px)으로 교체, `m_LightingInputs[4]`에 `GBuffer_Depth`를 연결했다. `ForwardTransparent`·`OITAccum`은 `SceneDepthCopy`(`D32_FLOAT`)로 DSV/SRV 동시 바인딩을 회피하고, `ReadTexturePixel`(`R32_FLOAT`)·`SceneViewportPanel` 피킹과 전 G-Buffer 작성자·소비자 셰이더 32개 + 프로젝트 셰이더 2개를 깊이 복원으로 전환(`CompileShaders`·`ShaderGraphCheck` 통과, `NatureValley` MCP 기본/DoF/Outline 검증 및 GPU ID 피킹 수동 확인 완료).
- **2026-12-18 17차 반영 및 실환경 검증 완료 (`P1-3` CSM Pancaking, `P1-5` `MipLODBias`·Native TAA CAS, `P3-3` RTAO 알파 테스트)**:
  - `RHIPipeline.h`·`DirectX12Pipeline.cpp`·`Renderer.h`·`RendererPasses.cpp`·`RendererPipeline.cpp` (`P1-3` 완결): `RHIPipelineDesc::depthClipEnable` 및 디스크 PSO 캐시 키를 추가하고, 방향광 직교 CSM 캐스케이드 루프에만 `DepthClipEnable = FALSE`를 적용했다.
  - `SamplerDesc.h`·`DirectX12Sampler.cpp`·`ViewportDeferredPipeline.cpp` (`P1-5` 완결): `SamplerDesc::MipLODBias`(`ALLOW_MISSING`)를 추가·연결하고, Native 100% TAA 시 내장 CAS 기본 상한 `0.25f`를 허용했다.
  - `ambientOcclusion.hlsli`·`DeferredSceneRaytracing.cpp`·`raytracedAmbientOcclusionRTCS.hlsl` (`P3-3` 완결): `AmbientOcclusionParams`(176B ABI 유지)에 `InstanceTable`을 연결해 Bindless 환경에서 RTAO Masked 알파 컷아웃(`PassesAlphaTest`)을 지원하고 `NatureValley` MCP 실환경에서 검증 완료했다.
- **2026-12-18 18차 반영 및 실환경 검증 완료 (`P2-1` 32³ 3D 컬러 그레이딩 LUT 완결)**:
  - `tonemapping.hlsli`·`postprocess_tonemappingPS.hlsl`·`PostProcessPipeline.cpp`·`PostProcessMaterialEffect.cpp`·`Engine.csv`: 2D Strip(`1024×32` 등) 3D LUT 삼선형 보간(`SampleColorGradingLutStrip`, `t0/s0, space1`)과 내장 그레이딩 프리셋 4종(`LutStrength`, `LutPreset`), 미바인딩 시 슬롯 0 Null SRV 방어를 추가하고 `NatureValley` MCP 실환경에서 검증 완료했다.
- **2026-12-18 19차 반영 및 실환경 검증 완료 (`P3-4` `R8_UNORM` Reactive Mask TAA/FSR 연동 완결)**:
  - `generateReactiveMaskCS.hlsl`·`DeferredProfileShaders.cpp`·`DeferredSceneRenderer.h`·`DeferredScenePostProcess.cpp`·`temporalAAPS.hlsl`: 불투명 전용 HDR(`copyName`)과 반투명 합성 후 HDR(`colorName`)의 톤 압축 차이로 `R8_UNORM` `_ReactiveMask`를 생성해 `FSRUpscaler`의 `ReactiveMask`와 `temporalAAPS`의 `t5, space3` 블렌드 가중에 동시 연결하고 `NatureValley` Native TAA/FSR Quality MCP 실환경에서 검증 완료했다.
- **2026-12-18 20~21차 반영 및 실환경 검증 완료 (`P5-1` `NativeTSR` 초해상도 승격 · `P5-3` 다중 Probe GI 씬 공유 · `P5-4` 후처리 유휴 HDR 타깃 자동 회수)**:
  - `DeferredSceneRenderer.h/.cpp`·`DeferredScenePostProcess.cpp`·`DeferredSceneRaytracing.cpp`·`ViewportDeferredPipeline.h`·`PostProcessPipeline.h/.cpp`·`temporalAAPS.hlsl`: `NatureValley` `NativeTSR Quality`(`1280×720 → 1920×1080`) 및 `RenderingFeatureLab` `GI Box` ↔ `Dark Room` 다중 Probe GI 전환·씬 복귀 MCP 검증 완료.
- **2026-12-18 22차 반영 및 실환경 검증 완료 (`P2-2` 물리 광량·대기 투과율·EV100 노출 병행 옵션 완결)**:
  - `AtmosphereTransmittance.h/.cpp`·`SkyAtmosphereComponent.h`·`SceneEnvironment.h/.cpp`·`LightSystem.cpp`·`DeferredSceneLighting.cpp`·`PostProcessPipeline.cpp`·`postprocess_tonemappingPS.hlsl`·`Engine.csv`: 사용자 결정(병행 옵션)에 따라 `SkyAtmosphereComponent::UsePhysicalUnits`(기본 `false`)와 `ToneMapping` `ExposureMode`/`ExposureEV100`(32B ABI 유지)을 추가하고 `NatureValley` MCP 실환경에서 검증 완료했다.
