# 렌더링

[사용자 가이드 목차](README.md)

> 기준: `b1deac22`, 2026-12-05 KST. 정적 조사 및 구현 기록 대조 기반이며 이번 문서 동기화에서 신규 빌드·실행 검증은 수행하지 않았다. [상태 표기](README.md#상태-표기)

> **최신 동기화 (2026-12-23):** [현재 변경 대조 및 실습/검증 범위](#2026-12-23-최신-구현-대조-b75a19b5). 이 절이 변경된 부분에 우선하며 아래 원 작성 기준과 과거 검증 기록은 유지한다.

## 재질 및 조명

콘텐츠 브라우저에서 Material 또는 Material Instance를 생성하고 Material Editor에서 현재 지원되는 셰이더와 파라미터를 선택한다. StaticMeshRenderer/SkinnedMeshRenderer에 메시 및 재질을 할당한다. Texture 리소스 로드 및 색 공간 등 실제 제공 옵션을 확인한다. 재질 편집 후 Preview와 Scene/Game View를 비교한다. 머티리얼 에디터와 셰이더 그래프의 조작법은 [머티리얼 에디터와 셰이더 그래프](MaterialEditor.md)를 본다.

Directional / Point / Spot / Sky Light의 생성 함수가 존재한다. 기본 실험장은 Directional Light 하나와 필요할 경우 Sky Light를 사용하고, 노출·환경광을 조정한다. 엔진에 Deferred/Forward 계열 프로필, IBL, AO, CSM 관련 코드가 존재하나 각 backend/profile의 모든 조합이 동일한 결과를 제공한다고 간주하지 않는다.

## 고급 렌더 기능 탐색

아래는 해당 커밋 파일 목록에서 확인한 기능군이다. 구체적인 메뉴/토글 및 실제 렌더 성공은 추가 검증 대상이다.

| 기능군 | 관련 코드 | 제작 시 확인할 것 |
|---|---|---|
| 안개·대기 | FogComponent, SkyAtmosphereComponent, LocalFogVolumeComponent | 카메라, 광원, 밀도·색, 볼류메트릭 포그·갓레이·국소 안개·렌즈 플레어 |
| 구름 | VolumetricCloudComponent | 노이즈/렌더 프로필/성능 |
| 후처리 | BloomEffect, DepthOfFieldEffect, AutoExposureEffect, OutlineEffect | 활성화, 적용 순서, 카메라/씬 설정 |
| 안티앨리어싱·업스케일링 | TemporalAA, TemporalUpscaling, DynamicResolutionController, FSRUpscaler, FXAA | 뷰포트 설정 메뉴의 품질 프리셋(100%/67%/59%/50%/33%), CAS 샤프닝, 동적 해상도(60/90/120 FPS), 백엔드 전환(NativeTSR / 선택적 FidelityFX FSR, DLSS 대기) |
| Render Graph | RenderGraph, DeferredProfilePasses, RenderGraphViewerPanel | 기본 ON 실행, A/B 전환, 패스별 CPU/GPU 시간·배리어·GPU Transient 풀 조회 |
| 데칼 | DecalComponent | 표면 투영 및 머티리얼 |
| GI | ProbeGIVolumeComponent | 프로브 범위 및 지원 프로필 |
| GPU 파티클·식생 컬링 | ParticleEmitter(gpuSimulation), Foliage GPU Culling | `gpuParticleSpawnCS`, `foliageCullCS` (DX12 전용, 프레임 예산 확인) |
| 레이 트레이싱 | RaytracedShadowSettings, DirectX12AccelerationStructure | GPU 기능과 backend별 지원 |
| RHI | DirectX12RHI, SDLGPURHI, VulkanRHI, MetalRHI | 구현/플랫폼별 기능 차이, 실제 빌드 |

RHI 클래스 파일의 존재는 해당 백엔드가 완성되었음을 의미하지 않는다. 현재 GPU 및 플랫폼에서 지원되는 렌더러부터 사용한다. `MetricsPanel`, `RenderGraphViewerPanel`, 렌더 타겟 디버그 뷰를 통해 비용과 중간 결과를 확인한다.

## 현재 표현 한계 (2026-12-08 기록)

재질·조명에서 지금 엔진이 근사로만 처리하거나 아직 없는 것이다. 근거는 코드 확인과 `Assets/Samples/ShaderGraphLab` 확인 결과이며, 렌더링 품질 평가표([RenderingQualityScorecard.md](../Testing/RenderingQualityScorecard.md))의 점수 기록은 아직 없다.

| 영역 | 현재 상태 | 영향 |
|---|---|---|
| 피부 | `Subsurface` 셰이딩 모델은 감싸기 조명과 투과 근사다. 화면 공간 산란(SSS)이 없다 | 사실적인 피부·왁스·대리석 질감이 어렵다 |
| 머리카락·눈 | 전용 셰이딩 모델이 없다. 프로젝트 셰이딩 모델(8~15)로 프로젝트가 직접 만들 수는 있다 | 캐릭터 클로즈업 품질이 낮다 |
| 굴절 | 화면에 이미 그려진 색(Scene Color)을 다시 샘플링한다 | 화면 밖이나 가려진 물체는 굴절되어 보이지 않는다. 커스틱(빛 맺힘)이 없다 |
| 볼륨 재질 | 그래프의 볼륨 출력은 범위 밖으로 정해져 있다 | 연기·젤리처럼 내부가 있는 물체를 재질로 표현할 수 없다(안개·구름은 전용 컴포넌트) |
| 프로젝트 셰이딩 모델 | 반투명, 레이트레이싱 반사에 비친 모습, 프로브 GI는 프로젝트 모델을 모르고 DefaultLit로 그린다 | 툰 캐릭터가 거울·유리에 비치면 툰이 아니게 보인다 |
| 툰 명암 경계와 RT 그림자 | 셰이딩은 보간 법선, 그림자 광선은 평평한 삼각형에서 출발해 경계에 삼각형 계단이 생긴다. 그림자 바이어스로는 없어지지 않는다. 예제는 경계 근처(N·L < 0.3)에서 그림자를 무시한다 | 툰 경계 부근에 떨어지는 다른 물체의 그림자가 빠진다 |
| 그래프 텍스처 슬롯 | 그래프 재질은 텍스처 8개까지(`GraphTextureSlotCount`) | 분리 맵이 더 많은 실사 재질은 표준 Lit 재질을 쓴다 |
| 반투명 겹침 | OIT 합성은 알파 합을 그대로 덮는 정도로 쓴다(2026-12-08) | 반투명 층이 둘 이상 겹치면 실제보다 불투명하게 보인다(0.5+0.5 → 1.0, 실제 0.75). 겹친 모습은 미검증 |
| 백엔드 | 흐린 굴절 피라미드, 레이트레이싱, GPU 파티클·식생 컬링 등은 DX12 기준이다 | Vulkan·SDLGPU·Metal의 동작 범위는 확인되지 않았다 |

재질 편집 중의 제약은 [머티리얼 에디터와 셰이더 그래프](MaterialEditor.md)의 8~9절을 본다.

## 2026-12-23 최신 구현 대조 (b75a19b5)

- 최신 Explicit RHI 경계([RHICommandList.h](../../Engine/Source/Render/RHI/Public/RHICommandList.h))와 [Render Graph 코드 지도](../Technical/Core/RenderCodeMap.md)를 기준으로 DX12·Vulkan 1.3을 주력 구현으로 구분한다. SDL GPU/Web/Metal의 기능 동등성은 보증하지 않으며 전 프레임 패스가 Graph 관리라고 단정하지 않는다.
- 간헐 밝기/그림자 깜빡임은 미해결 진단 과제다. `r.LightingDebug` 0~26, `r.DX12SerializeFrame true/false`를 이용해 raw LightingColor와 실제 FPS를 비교한다. SerializeFrame은 진단용으로만 사용하고 기본 false로 복원한다. PIX/GPU 검증은 프레임 타이밍을 바꿀 수 있다. [진단 절차](../Testing/RenderingFlickerDiagnostics.md).
- 통합 물: `b75a19b5`에서 경사 강 단면, SSFR 가장자리 복원, PBF 고체 접촉 결합 및 수면/거품 셰이더 개선과 테스트 코드가 반영됐다. [물 설계](../Plans/Rendering/UnifiedWaterLiquidPipelinePlan.md) · [지형과 물 조작](TerrainAndLandscape.md). 최신 빌드의 물 전체 검증이나 깜빡임 해결을 주장하지 않는다.

## 관련 문서 및 소스

- [Render Graph 도입 설계·로드맵](../Plans/Rendering/RenderGraphPlan.md)
- [Temporal Upscaling 개발 계획](../Plans/Rendering/TemporalUpscalingPlan.md)
- [볼류메트릭 포그·갓레이·렌즈 플레어 계획](../Plans/Rendering/AtmosphereAndLensEffectsPlan.md)
- [전체 근거 및 검토 범위](Sources.md)

