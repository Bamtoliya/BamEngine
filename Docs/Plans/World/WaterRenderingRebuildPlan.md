# 물 렌더링 재작성 계획

[World 계획 색인](INDEX.md). [WorldEnvironmentQualityPlan.md](WorldEnvironmentQualityPlan.md)의 2절 4단계(물 기본 품질)를 대체한다.
볼륨·유체 시뮬레이션 단계는 [TerrainWaterPlan.md](TerrainWaterPlan.md) 8절의 `VW` 트랙을 그대로 쓰고, 이 문서는 순서와 연결만 정한다.

상태: 2026-12-15 방향 확정, R0 범위 조사 완료, R1 완료(사용자 빌드·BL_Water 비교 캡처 확인), R2 진행.

## 1. 결정 (2026-12-15, 사용자 확정)

| 항목 | 결정 |
| --- | --- |
| 목표 | 사실적이고 물리 기반이며 부피(수심)를 따르는 물. 수중 시점, 여러 노이즈를 섞은 표면. 스타일라이즈는 이후 머티리얼·셰이더 확장으로 추가할 수 있는 기초 |
| 범위 | (a) 수심 기반 광학·파고·해안 감쇠와 (b) 실제 유체 시뮬레이션(SWE → `VW2`, SPH → `VW4`) 모두 |
| 파도 | 스펙트럼 기반 거스트너 합을 먼저, FFT로 교체할 수 있는 경계를 둔다 |
| 기존 셰이더 | 지우지 않는다. 새 경로를 나란히 두고 같은 장면에서 비교한 뒤 교체를 따로 결정한다 |

배경: 3A절 진단(2026-12-15)에서 `WATER_DETAIL_CAPTURE_MASK` 변경으로는 화면이 거의 바뀌지 않았다. 엔진 물 머티리얼 3종은 `m_TextureBindings`가 비어 잔물결 노멀이 아예 돌지 않고, 얕은 곳은 절차적 커스틱이 반복 그물을 만들며, `wavePS`의 마루 거품이 대각선 흰 줄을 만든다. 부분 수정으로는 목표 모습에 닿지 않는다고 판단했다.

## 2. 현재 구조 (R0 정적 조사)

| 영역 | 위치 | 재작성에서 다루는 방식 |
| --- | --- | --- |
| 셰이더 | `waterPS`(호수)·`oceanVS/PS`·`waveVS/PS`·`waterLighting.hlsli`·`oceanWaves.hlsli`, 약 1,000줄 | 유지(비교용). 새 경로는 별도 파일 |
| 머티리얼 | `Engine/Resources/Material/{Water,Ocean,Wave}Material.bammat.json`. 매개변수·텍스처 없음 | 새 `WaterSurfaceMaterial` 추가 |
| 기본 물 머티리얼 선택 | `TerrainSystem.cpp`의 `GetDefaultTerrainWaterMaterial()`, `WaterBodyComponent::WaterMaterial` | 수체별로 새 머티리얼을 지정해 비교. 기본값 교체는 비교 후 |
| 굴절 대상 판정 | `RendererPipeline.cpp`의 `Renderer::RefractsSceneColor` 접미사 목록(`glassps`·`waterps`·`waveps`·`oceanps`) | 새 PS 접미사 추가 |
| 조명 입력 | `WaterLightingData`(`DeferredSceneInputs.h`, 176바이트, 오프셋 `static_assert`), `BuildWaterLighting` | 재사용. 필드 추가 시 오프셋 검증 갱신 |
| 수중 판정 | `SceneEnvironment.cpp`의 `ResolveUnderwaterView`. 박스 볼륨 또는 `WaterQuery` 수면 아래 | 재사용. 산란 계수는 R4에서 수체 값으로 연결 |
| 파도 CPU/GPU 일치 | `oceanWaves.hlsli` ↔ `Physics/Public/WaterSurface.h`(`OceanWaves`), 부력·`WaterQuery`가 사용 | **같은 스펙트럼 표를 양쪽이 공유해야 한다.** R2의 핵심 제약 |
| 닫힌 볼륨 선례 | `coastalDioramaVolume*.hlsl*`(Beer-Lambert + 전방 산란) | `VW0`으로 `waterVolume.hlsli`에 분리해 재사용 |
| 시뮬레이션 | `ShallowWaterSolver`(CPU, 매 프레임 메시 생성) | `VW2`에서 높이 텍스처 + 레이마칭으로 전환 |
| 확장 수단 | `MaterialInstance`(부모 머티리얼 매개변수 상속), `EMaterialDomain`(Surface·Terrain·Decal·PostProcess) | 5절 |

## 3. 단계

각 단계는 BL_Water(바다 파도 시각 고정)와 기존 셰이더를 같은 카메라로 비교한 캡처, 그리고 MetricsPanel GPU 시간을 남긴다.

| 단계 | 내용 | 완료 기준 |
| --- | --- | --- |
| R0 | 목표·기준 장면·현재 GPU 기준값. 이 문서 | 기존 3종의 BL_Water 샷과 Geometry/Translucent GPU 시간 기록 |
| R1 | 새 경로 뼈대: `waterSurfaceVS/PS` + `WaterSurfaceMaterial`. 광학·표면 함수를 hlsli 모듈로 나누고 머티리얼 매개변수(흡수·산란 계수, 러프니스, 노멀 세기·스케일, 거품 세기)를 받는다. 굴절 판정 등록 | 같은 장면에서 수체별로 기존/새 머티리얼을 바꿔 끼워 비교할 수 있다 |
| R2 | 표면: 바람 속도·방향·fetch로 만든 스펙트럼(JONSWAP 계열)에서 거스트너 N개를 생성하고 CPU(`WaterSurface.h`)와 GPU가 같은 표를 쓴다. 저주파는 정점 변위, 고주파는 픽셀 노멀(필터링된 노멀 맵 + 절차 노이즈 혼합). 밉 분산을 러프니스로 옮긴다(Toksvig 계열). Fresnel | 원경 줄무늬·전경 반복이 없고, 부력 물체가 수면과 어긋나지 않는다 |
| R3 | 부피 광학(`VW0`): 채널별 Beer-Lambert, 수심(장면 깊이 − 수면)에 따른 흡수·산란, 굴절 왜곡을 수심에 비례 | 얕은 곳은 바닥이 보이고 깊을수록 산란색으로 수렴한다. 해안 경계 이음새가 없다 |
| R4 | 수중(`VW1`·`VW3`): 스넬 창·전반사, 수중 안개를 수체 계수로, 갓레이 | 수면 위·아래 진입 시 색과 밝기가 끊기지 않는다 |
| R5 | 거품은 야코비안(마루 접힘) + 해안 거리, 커스틱은 파도 노멀에서 유도 | 반복 그물·대각선 흰 줄이 없다 |
| R6 | 수체 통합: 닫힌 볼륨 메시(`VW1`), 강 흐름 방향, 수심 기반 파고·해안 감쇠(`WaterField`) | 강·호수·바다가 같은 머티리얼 경로로 그려진다 |
| S1 | 시뮬레이션(`VW2`): `ShallowWaterSolver` 결과를 높이 텍스처로 올리고 새 표면 셰이더가 높이·노멀·수심을 읽는다 | TerrainWaterPlan 8.3절 VW2 기준 |
| S2 | 시뮬레이션(`VW4`): GPU SPH + SSFR. 광학 함수는 R3 모듈을 공유 | TerrainWaterPlan 8.3절 VW4 기준 |

순서: R1 → R2 → R3 → R5 → R4 → R6. S1은 R3 이후, S2는 R4 이후 별도 결정. 기존 셰이더 제거나 기본 머티리얼 교체는 R6 비교 뒤 따로 정한다.

### 3.1 R1 구현 (2026-12-15 완료)

| 파일 | 내용 |
| --- | --- |
| `waterSurfaceVertex.hlsli` | 정점 단계 공통. `WATER_SURFACE_WAVES`가 1이면 `oceanWaves.hlsli` 거스트너 변위, 0이면 평면. CustomData.w 음수 = 파도 시각 고정(oceanVS와 같은 약속) |
| `waterSurfaceVS.hlsl`·`waterSurfaceFlatVS.hlsl` | 위 hlsli를 파도/평면으로 include |
| `waterSurface.hlsli` | 표면 법선(`EvaluateWaterSurfaceNormal`, FFT 교체 경계), 채널별 Beer-Lambert 투과, 단일 산란, Schlick 프레넬(F0 0.02), GGX 태양·달 정반사 |
| `waterSurfacePS.hlsl` | 굴절 바닥 × 투과 + 산란 + 하늘 반사 + 정반사. 거품·커스틱·잔물결·수중은 없다 |
| `OceanSurfaceMaterial`·`WaterSurfaceMaterial` | 파도/평면 VS, 같은 PS. 매개변수 버퍼(오프셋 64~95): `Absorption`(float3, 1/m), `Backscattering`(1/m), `ScatterTint`(float3), `RefractionStrength`. 표준 `Roughness` 사용 |

- 기본값(맑은 바닷물 근사): Absorption (0.35, 0.07, 0.03), Backscattering 0.002, ScatterTint 1, RefractionStrength 0.03, Roughness 0.04. 되돌아오는 빛은 해양 광학 근사 R = 0.33·bb/(a+bb)로, 흡수가 채널마다 달라 깊은 물의 남색이 생긴다.
- 1차 캡처(2026-12-15) 수정: 처음엔 전체 산란(0.04)을 모두 되돌려 새 바다가 약 20배 밝은 하늘색이었다. 경사 사면의 반사 방향이 수평선 아래 큐브맵을 읽어 흰 얼룩이 생겼다. 위 반구로 누르기만 하면 모두 가장 밝은 수평선 띠를 읽어 흰 띠가 되므로(2차 캡처), 수평선 아래 반사는 무한 수심의 물 색(투과 0인 산란)으로 섞는다. 등진 법선은 뒤집지 않고 시선 쪽으로 굽힌다. 물속 사각형은 잠긴 해안 상자이며 맑은 물 기본값에서는 보이는 것이 맞다.
- 반사 하늘 계약(3차 캡처·진단으로 확인): 새 물은 반사 하늘로 동적 하늘 IBL(`SkyAtmosphereComponent::EnableDynamicSkyIBL`) 또는 수동 IBL 큐브맵을 쓴다. 둘 다 없으면 `SkyHorizon`/`SkyZenith` 그라데이션으로 대체되는데, 이 값(HorizonColor 0.70·0.82·0.95)은 화면의 물리 대기 하늘보다 3~4배 밝아 스치는 반사가 흰 띠가 된다. 기본값이 꺼져 있으므로 BL_Water는 생성기에서 켠다. 기존 oceanPS도 같은 대체 경로이며 반사에 0.4를 곱해 가려 왔다. IBL 없이도 맞추는 방법(물 패스에 SkyView LUT 바인딩, 또는 물이 있으면 동적 IBL 자동 사용)은 R2에서 정한다.
- 셰이더 이름 판정 `RefractsSceneColor`에 `watersurfaceps`, 클라이언트 패키지 필수 머티리얼에 두 머티리얼을 추가했다.
- BL_Water 섹션 3·4(새 바다+해안, 새 굴절 수조)와 샷 WT-N0~N4를 생성기에 추가했다. 섹션 2 수면 줄에도 새 머티리얼 2개를 붙였다.
- 알려진 한계: 시선 경로 길이로만 감쇠한다(태양 경로 감쇠는 R3). 파도 유무를 머티리얼(VS)로 정하므로 `WaterBodyComponent::UseOceanWaves`(CPU 부력)와 어긋날 수 있다(기존 OceanMaterial과 같은 상태, R6에서 정리). 새 매개변수의 표시 이름 로캘 키는 없다(ParallaxDepth 선례와 같음).
- 완료 기준(사용자 확인): 셰이더 컴파일, BL_Water에서 WT-S0·N0, S2·N2, S3·N3, S4·N4를 같은 조건으로 비교 캡처, 새 수면이 검게 비거나 앞쪽 물체가 굴절에 끼지 않음.

## 4. FFT 교체 경계

- 표면 함수는 `WaterSurfaceSample EvaluateWaterSurface(float2 xz, float time, float2 footprint)` 하나로 노출한다(변위·노멀·야코비안). 거스트너 합과 FFT 변위 텍스처 샘플이 같은 서명을 구현한다.
- CPU 질의(부력·`WaterQuery`)는 FFT로 바꾸더라도 같은 스펙트럼의 저주파 거스트너 성분만 평가한다. GPU 읽기는 하지 않는다. 고주파 성분의 높이 차이는 허용 오차로 문서화한다.

## 5. 스타일라이즈 확장 계약

- 변형은 `MaterialInstance`로 `WaterSurfaceMaterial`의 매개변수를 덮어쓴다(색·흡수·거품·노멀 세기).
- 셰이딩 모델 자체가 달라야 하면 같은 hlsli 모듈(표면·광학·거품)을 include한 별도 PS를 만든다. 정점 변위와 CPU 파도 일치는 엔진 VS가 소유한다.
- 셰이더 그래프용 `EMaterialDomain::Water`(엔진이 VS·광학 적분을 소유하고 그래프는 표면 값만 출력, Terrain 도메인과 같은 방식)는 R6 뒤 그래프 편집 요구가 생기면 결정한다.

## 6. 미결 사항

- 스펙트럼 표를 C++ 헤더와 HLSL에 각각 두고 검증으로 맞출지, 상수 버퍼로 CPU→GPU 전달할지. R2에서 결정한다.
- 노멀 맵 원본 자산(라이선스·해상도). R2 전에 정한다.
- 3A절 진단에서 추가한 `WATER_GLINTS` 비트(8)는 기존 경로 비교용으로 유지한다.
