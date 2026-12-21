# WeatherMap 기반 동적 날씨 및 눈·재 표면 퇴적(Accumulation) 개발 계획

- 작성일: 2026-12-16 (기준 SHA: `19428409`)
- 상위 문서: [DevelopmentPriorities.md](../Roadmap/DevelopmentPriorities.md), [EnvironmentAndFoliageAdvancementPlan.md](EnvironmentAndFoliageAdvancementPlan.md), [WorldEnvironmentQualityPlan.md](WorldEnvironmentQualityPlan.md)
- 관련 계약: [BINDING_LAYOUT.md](../../Shader/BINDING_LAYOUT.md)

---

## 1. 목적 및 배경

현재 BamEngine에는 씬 단일 상태 기반의 날씨(`SceneWeatherComponent`: Clear/Overcast/Rain/Clearing), 국소 강우 박스(`RainVolumeComponent`), 비 입자(`SceneRainRenderer`), 젖음/웅덩이(`surfaceWetness.hlsli`, `terrainPuddles.hlsli`), 그리고 구름 전용 `WeatherMap`(`CloudResources::WeatherMapKey`)이 각각 존재한다.

그러나 다음 4가지가 서로 분리되어 있거나 미구현 상태다.
1. **공간적 날씨 연동 부재**: 구름이 몰린 지역 아래에서만 비·눈·재가 내리거나, 고도·지역에 따라 비→눈/재로 자연스럽게 전이되는 `WeatherMap` 기반 공간 제어가 없다.
2. **다종 강수(Precipitation) 미지원**: 비(Rain) 외에 **눈(Snow)**, **화산재·불씨(Ash/Ember)** 입자와 바람 난류 거동이 없다.
3. **표면 퇴적(Surface Accumulation) 미구현**: 지형·정적 메시·바위·나무·식생 윗면에 눈이나 재가 시간·고도·경사·WeatherMap에 따라 점진적으로 쌓이고 녹는(또는 날리는) 통합 PBR 표면 합성이 없다.
4. **지붕 차폐(Roof Occlusion) & 눈/재 발자국 변형(Trail Deformation) 부재**: 실내·처마·다리 아래에 눈/재가 쌓이지 않도록 막는 탑다운 깊이 차폐와, 캐릭터·오브젝트가 눈밭/재 위를 걸을 때 패이는 발자국 변형이 없다.

이 문서는 **기존 `VolumetricCloud` WeatherMap, `SceneWeatherComponent`, `surfaceWetness.hlsli`, `terrainPuddles.hlsli`, `FoliageTrail` 핑퐁 Compute 패턴을 최대한 재사용**하여, 최소한의 신규 패스·바인딩으로 AAA 수준의 동적 날씨 및 눈·재 퇴적 시스템을 단계적으로 구축하기 위한 계약을 정의한다.

---

## 2. 현재 코드베이스 자산 및 재사용 전략

| 기존 구현 | 위치 | 본 계획에서의 재사용 방식 |
| --- | --- | --- |
| `SceneWeatherComponent` | `Engine/Source/Render/Atmosphere/Public/SceneWeatherComponent.h` | `ESceneWeather`에 `Snow`, `Blizzard`, `Ashfall` 확장 + 퇴적 종류(`EAccumulationType`: None/Snow/Ash)·속도·최대 두께·고도 기준선 추가(`ALLOW_MISSING`) |
| `VolumetricCloudComponent` / `WeatherMap` | `Engine/Source/Render/Cloud/` (`CloudResources::WeatherMapKey`) | 구름 `WeatherMap`(R: 커버리지, G: 강수 잠재량, B: 타입/밀도)을 씬 공용 `WeatherMap`으로 승격해 구름·강수·퇴적·바람이 동일한 공간 분포를 공유 |
| `SceneRainRenderer` & `RainVolumeComponent` | `Engine/Source/Render/Pipeline/Private/SceneRainRenderer.*` | 비 전용 드로우를 강수 타입(`Rain` / `Snow` / `Ash`)별 셰이더 파라미터로 일반화 (눈: 느린 낙하+나선 난류, 재: 불규칙 부유+간헐적 Emissive 불씨) |
| `surfaceWetness.hlsli` / `terrainPuddles.hlsli` | `Engine/Resources/Shader/hlsl/` | 젖음/웅덩이 합성과 동일 지점(`gbufferPS.hlsl`, `terrainPS.hlsl`, `impostorOctahedralPS.hlsl`)에 `surfaceAccumulation.hlsli` 훅 추가 |
| `FoliageTrail` 핑퐁 Compute 패턴 | `foliageTrailCS.hlsl`, `DeferredSceneRenderer.cpp` | 카메라 중심 `64m × 64m` 정수 텍셀 핑퐁 버퍼 패턴을 그대로 재사용해 **눈/재 발자국 변형 맵(`SurfaceDeformMap`)** 구현 |

---

## 3. 핵심 아키텍처 설계 (4대 기둥)

### 3.1 통합 WeatherMap (Global / Regional Space-Driven Weather)
- **채널 규약 (`RGBA8_UNORM`, 512×512 타일링 또는 월드 매핑)**:
  - `R`: **Cloud Coverage** (0~1, 기존 `VolumetricCloud`와 100% 호환)
  - `G`: **Precipitation / Accumulation Rate** (0~1, 해당 지역에 실제로 비/눈/재가 내리는 강도)
  - `B`: **Temperature / Biome Bias** (0 = 한랭/눈, 0.5 = 온대/비, 1.0 = 화산/재 — 고도 `worldPos.y`와 합산해 지역별 강수 타입 자동 결정)
  - `A`: **Local Wind Gust Mask** (0~1, 눈보라·재폭풍 국소 돌풍 배율)
- **샘플링 동기화**: `CommonData`에 `WeatherMapTransform` (`float4(originX, originZ, invWorldSize, enabled)`)과 바람에 의한 드리프트 오프셋(`float2 driftOffset`)을 전달해, 구름·강수 입자·지표 퇴적이 **같은 시간·같은 공간 좌표**에서 동기화된다.
- **국소 오버라이드**: 기존 `RainVolumeComponent`를 일반화(또는 `WeatherVolumeComponent` 추가)해 특정 동굴 입구·화산 분화구·설산 구역에 국소 날씨를 덮어쓸 수 있다.

### 3.2 탑다운 날씨 차폐 깊이 맵 (Weather Occlusion Depth Map)
- **목적**: 지붕·처마·다리·터널·울창한 나무 아래에는 비·눈·재가 뚫고 들어오거나 쌓이지 않도록 막는다.
- **구현**:
  - 카메라 중심 `64m × 64m` (또는 `96m × 96m`) **탑다운 직교 투영(`Orthographic`, `512×512` `R32_FLOAT` / `D32_FLOAT`)** 깊이 패스 1회.
  - 정적/지형/나무 메시의 Depth-Only 드로우(기존 `ShadowDepthVS` 재사용, 텍셀 스냅 이동으로 깜빡임 방지).
  - 매 프레임 갱신할 필요 없이 **카메라가 일정 거리(예: 2m) 이상 이동하거나 씬 정적 지오메트리가 변할 때만 갱신**(평상시 GPU 비용 ~0.05 ms).
- **판정**: 표면 픽셀 `worldPos`를 탑다운 투영해 `worldPos.y >= occluderY - 0.15f`이면 하늘 노출(`exposure = 1`), 지붕 아래면 `exposure = 0` → 퇴적·젖음·입자 모두 자연스럽게 차단.

### 3.3 통합 표면 퇴적 셰이딩 (`surfaceAccumulation.hlsli`)
- **적용 대상**: `terrainPS.hlsl` (지형), `gbufferPS.hlsl` (정적 메시·바위·나무·건물), `impostorOctahedralPS.hlsl` (원경 임포스터 나무 윗면).
- **퇴적 마스크 계산**:
  1. **상향 법선**: `upMask = smoothstep(slopeStart, slopeEnd, worldNormal.y)` (수평면부터 먼저 쌓이고 급경사는 덜 쌓임).
  2. **하늘 노출**: `exposure = SampleWeatherOcclusion(worldPos)` (처마/실내 차단).
  3. **공간 WeatherMap + 고도**: `localAmount = saturate(globalAccumulation * weatherG + altitudeBias)`.
  4. **미세 노이즈·높이 블렌딩**: 틈새·오목한 곳(`AO` / `Height` / 월드 노이즈)부터 먼저 차오르다가 두꺼워지면 전체를 덮는 자연스러운 전이.
- **재질 프리셋 (PBR + 스파클/발광)**:
  - **눈 (Snow)**:
    - Albedo `(0.90, 0.94, 0.98)` (살짝 차가운 백색, 과노출 방지), `Roughness = 0.35 ~ 0.55`, `SHADING_MODEL_SUBSURFACE` (푸른빛 서브서피스 산란),
    - **근거리 눈 결정 스파클(Micro-Glint)**: 뷰 방향·태양 방향 기반 고주파 절차적 해시 스파클(거리 15m 이내 페이드).
  - **화산재 (Ash)**:
    - Albedo `(0.14, 0.13, 0.13)` (어두운 무광 회색), `Roughness = 0.88 ~ 0.96`, `Metallic = 0.0`,
    - **선택적 잔열 불씨(Ember Glow)**: 뜨거운 재 프리셋 시 틈새 노이즈에 미세한 주황빛 `Emission` (`(1.0, 0.25, 0.04)`).
- **버텍스 팽창 (선택적 두께감)**: 두꺼운 눈(`amount > 0.3`)이 쌓인 정적 메시/지형은 `worldNormal * (amount * maxThickness)`로 최대 3~8cm 부드럽게 부풀려 입체감 강화.

### 3.4 눈/재 발자국 변형 맵 (`SurfaceDeformMap`, 핑퐁 Compute)
- **구조**: Phase 3-B `FoliageTrail`과 동일한 **카메라 중심 `64m × 64m` (`512×512`, `0.125m/texel`) `R16G16_FLOAT` 핑퐁 버퍼**.
  - `R`: 눌림 깊이 (`0 = 원래 눈/재 표면`, `1 = 바닥까지 완전히 파임`).
  - `G`: 발자국 테두리 융기(`Rim`, 주변으로 밀려 올라온 눈/재 턱).
- **시간 변화**:
  - 눈/재가 계속 내릴 때(`precipitationRate > 0`): 파인 자국이 `exp(-dt * refillRate)`로 **수십 초~수 분에 걸쳐 서서히 다시 메워짐**!
  - 맑은 날(`precipitationRate == 0`): 발자국이 영구 유지(카메라 64m 범위 내).
- **시각 반영**:
  - `terrainPS.hlsl`에서 `R`만큼 퇴적 마스크를 깎아 아래 바닥(흙/잔디/바위)이 살짝 비치게 하고, `R`/`G` 기울기(`ddx`/`ddy` 또는 인접 텍셀 차분)로 **파인 발자국 법선(Normal Perturbation)** + 오목부 **AO 어둡게 처리** + 지형 버텍스/POM 변위 적용.

### 3.5 대상별 날씨 상호작용 확장 (캐릭터 · 식생 · 수면 파장)
비가 지형 표면에만 머물지 않고 씬의 모든 자연물과 캐릭터에 일관되게 반응하도록 다음 3가지 상호작용을 공용 `WeatherMap` + `WeatherOcclusion`과 연결한다.

1. **캐릭터 (`SkinnedMesh` + `SurfaceWetnessReceiverComponent`)**:
   - **비·젖음 연동**: 기존 `ApplySkinnedSurfaceWetness`(`surfaceWetness.hlsli`, 옷감 흡수·피부/장비 물방울 하이라이트)의 축적·건조 속도를 `WeatherMap` 국소 강수량과 탑다운 지붕 차폐(`WeatherOcclusion`)에 연동한다(실내/처마 아래로 들어가면 젖음이 멈추고 서서히 건조).
   - **눈/재 쌓임**: 스킨드 메시 윗면(어깨·머리·망토 등 `worldNormal.y`)에 `surfaceAccumulation.hlsli`를 적용해 눈/재가 얇게 내려앉고, 캐릭터가 빠르게 움직이거나 실내로 들어가면 털어지듯 감쇠한다.
2. **풀·나무 (식생 — `foliageWind.hlsli` + `gbufferPS.hlsl` + `impostorOctahedralPS.hlsl`)**:
   - **비 반응**: 강우 시 잎 표면 젖음(`Roughness` 감소로 빗물 반사 광택 + 채도/명도 변화)과 함께, `foliageWind.hlsli`에 **빗물 무게 처짐(Rain Droop)**과 **빗방울 충격 미세 떨림(Rain Impact Jitter)**을 추가한다.
   - **눈/재 반응**: 나뭇가지·수관·풀 윗면에 눈/재가 쌓일수록 `foliageWind.hlsli`에서 **적설 하중 처짐(Snow/Ash Weight Droop)**으로 가지와 풀이 아래로 휘어지고, 바람 흔들림 진폭이 둔해진다. `impostorOctahedralPS.hlsl`에도 동일한 상향 퇴적 셰이딩을 적용해 원경 숲과 색감 단절을 막는다.
3. **물 위 빗방울 파장 (`rainRipples.hlsli` → `waterSurfacePS.hlsl` + `terrainPuddles.hlsli`)**:
   - **공용 절차적 동심원 파장 셰이더 (`rainRipples.hlsli`)**: 2~3중 오프셋 셀 격자에서 셀별 무작위 시각·위치로 퍼지는 동심원 링의 해석적 법선 기울기(`dH/dx, dH/dz`)를 계산한다(텍스처 추가 없음, 거리 `40m` 이내 페이드).
   - **수면(`waterSurfacePS.hlsl`) 적용**: 호수·강·바다 수면 법선에 `rainIntensity * weatherG * occlusionExposure`를 곱해 빗방울이 떨어지는 동심원 파장을 합성한다(다리·처마 아래 수면은 `WeatherOcclusion`으로 자동 차단).
   - **지형 웅덩이(`terrainPuddles.hlsli`) 통합**: 기존 단순 사인파(`ApplyDynamicTerrainWaterRipples`)를 공용 `rainRipples.hlsli`로 교체해 호수 수면과 지형 웅덩이가 동일한 빗방울 파장 품질을 공유한다.

---

## 4. 단계별 구현 로드맵 및 완료 기준

| 단계 | 핵심 작업 | 수정·신규 범위 | 완료 기준 (검증) |
| --- | --- | --- | --- |
| **Phase W1** | **통합 WeatherMap & `SceneWeatherComponent` 확장 (2026-12-16 완료)** | `SceneWeatherComponent.h`, `Engine.csv`, `SceneEnvironment.h/.cpp`, `CameraBuffer.h`, `common.hlsli`, `DeferredSceneRenderer.cpp`, `BINDING_LAYOUT.md` | `ESceneWeather`에 `Snow`/`Blizzard`/`Ashfall` 및 `EWeatherAccumulationType`·`WeatherParams`·`WeatherMapParams` 추가(`CommonData` 17,824B) |
| **Phase W2** | **표면 퇴적 & 식생·캐릭터·수면 반응 (2026-12-16 완료)** | `surfaceAccumulation.hlsli`, `rainRipples.hlsli`, `terrainPS.hlsl`, `terrainPuddles.hlsli`, `gbufferPS.hlsl`, `impostorOctahedralPS.hlsl`, `foliageWind.hlsli`, `waterSurfacePS.hlsl` | `NatureValley` MCP 3종(Rain/Snow/Ashfall) 캡처로 눈더미 법선 요철·식생 서리/파묻힘·화산재 잔열·호수 동심원 빗방울 파장 확인 완료 |
| **Phase W3** | **탑다운 날씨 차폐 깊이 맵 (`WeatherOcclusionPass`) + 먹구름 연동 (2026-12-16 완료)** | `RHI.h`, `DirectX12RHI.h/.cpp`, `CameraBuffer.h`, `common.hlsli`, `DeferredSceneRenderer.h/.cpp`, `weatherOcclusion.hlsli`, `surfaceAccumulation.hlsli`, `surfaceWetness.hlsli`, `terrainPuddles.hlsli`, `waterSurfacePS.hlsl`, `BINDING_LAYOUT.md` | `DirectX12RHI` Graphics Bindless SRV(`t0.., space4`) 바인딩 + Depth-Only `PIXEL_SHADER_RESOURCE` 전이, 512×512 `D32_FLOAT` 64m 탑다운 오클루전 패스(`0.5m` 스냅), `VolumetricCloud` 먹구름 연동 구현. `NatureValley` MCP 임시 지붕(`12×0.5×12`) 테스트에서 Snow/Rain/Ashfall 3종 모두 지붕 아래 퇴적·젖음·수면 빗방울 파장 차단 및 RHI/D3D12 오류 0건 확인 |
| **Phase W4** | **다종 강수 입자 (`Snow` / `Ash` + 차폐 연동) — 보류 (클라이언트·에셋 레벨 이관)** | 범용 GPU 파티클 시스템 도입 후 프로젝트/에셋 레벨에서 구현 | **설계 경계 결정(B안, 2026-12-16)**: 눈·화산재·불씨 등 장르 특화 강수 연출을 엔진 코어 전용 패스에 추가하지 않고, 범용 GPU 파티클 시스템 위에서 클라이언트가 조합하도록 이관 |
| **Phase W5** | **눈/재 발자국 변형 (`SurfaceDeformMap` 핑퐁 Compute) — 보류 (클라이언트·에셋 레벨 이관)** | 범용 표면 변형/머티리얼 확장 계층 도입 후 프로젝트/에셋 레벨에서 구현 | **설계 경계 결정(B안, 2026-12-16)**: 엔진 코어에 눈/재 전용 발자국 패스를 하드코딩하지 않고, 추후 범용 핑퐁 변형/머티리얼 확장 계층 위에서 클라이언트가 선택적으로 활용하도록 이관 |

> **엔진·클라이언트 경계 마감 결정 (2026-12-16, B안 채택)**
> - **엔진 코어 마감 범위 (W1~W3)**: Bindless Graphics SRV 바인딩, Depth-Only 리소스 전이, Top-Down Weather Occlusion Depth 패스 인프라(`WeatherOcclusionPass`), 전역 날씨 상수 채널(`CameraBuffer`), 기본 표면 젖음·퇴적·수면 파장·먹구름 연동까지로 엔진 측 작업을 마감한다.
> - **클라이언트·에셋 이관 범위 (W4~W5)**: 장르·아트 디렉션 종속성이 높은 특수 강수 파티클(W4)과 눈/재 전용 발자국 변형(W5)은 엔진 코어 비대화를 막기 위해 보류하고, 범용 GPU 파티클/머티리얼 확장 계층 구축 이후 클라이언트 레벨로 이관한다.
> - **후속 우선순위**: 모든 프로젝트에 공통으로 이득이 되는 `GraphicsQualityImprovementPlan`(UR-11 톤매핑·라이팅·Probe GI·후처리)으로 진행한다.
>
> **확인된 시각 품질 한계 및 후속 개선 항목 (2026-12-16 기록 → 2026-12-17 4건 모두 해결·검증 완료)**
> 1. **[완료] 이파리 적설 과백화**: `gbufferPS.hlsl` 알파 테스트 식생 카드 `isFoliage` 분기 + `surfaceAccumulation.hlsli` cm 스케일 부분 패치 노이즈 적용(`NatureValley` 근접 캡처 확인).
> 2. **[완료] 퇴적 볼륨·층감 부족**: `EvaluateSnowDriftHeight` + 경계 음영(`edgeCrevice`) + 법선 강도 상향으로 능선/골짜기 입체감 확보.
> 3. **[완료] 수면 아래 지형 퇴적 누수**: `terrainPS.hlsl`에 `1.0f - SampleTerrainWaterAttribute(input.TexCoord)` 마스킹 적용(`NatureValley` Snow/Ash 전환 캡처 확인).
> 4. **[완료] 어두운 먹구름·적층운 표현 부족**: `cloud.hlsli` `GetCloudOvercastFactor` + `stratusProfile` + 소광/광량 감쇠로 흐린 적층운·암부 보강.

---

### 2026-12-21 DemoProject 적설 경계 및 두께 보완

- 물가와 비식생 수신면은 수역 판정과 차폐 비교 결과에 각각 3×3 이차 B-스플라인을 적용한다. 덮임에 노출률을 반영하고 눈 결정은 월드에 고정된 원형 감쇠를 쓴다.
- 지형 정점은 적설량 0.3 초과부터 월드 Y 방향으로 최대 6cm 상승한다. 경사·고도·차폐·물가·날씨 분포를 반영한다. 원본 높이맵, 물리, PBF 지형, RT 가속 구조는 유지한다. 바위에는 표면 음영만 적용한다.
- 03_NatureAndWater에서 적설 0.86으로 같은 카메라 비교 후 원복했다. 물가 경계는 완화됐고 제보 위치의 나무 아래와 근접 결정, 타일 이음새, 재빌드 후 그림자·모션 일치, GPU 예산은 미확인이다.

- 2026-12-21 사용자 재빌드 후 MCP에서 03_NatureAndWater의 초기 상태가 Clear·None이어서 적설 Snow 0.86으로 임시 확인했다. 지형·암반 적설과 WeatherOcclusionPass 실행을 확인하고 원복했다. 단일 프레임 GPU 측정은 GeometryPass 7.855ms, WeatherOcclusionPass 0.586ms이며 적설 자체의 증분 비용은 미측정이다.

## 5. 성능 예산 및 제약 (RTX 4090 1080p 기준)
- **WeatherMap 샘플링 + 표면 퇴적 셰이딩 (W1~W2)**: `amount <= 0.001` 시 `[branch]` 조기 탈출 → 맑은 날씨 GPU 비용 **0.00 ms**, 활성 시 `Geometry.GPU` 증가 **`+0.3 ms` 이하**.
- **탑다운 차폐 깊이 맵 (W3)**: 이동/변경 시에만 갱신, 갱신 프레임 GPU 비용 **`< 0.15 ms`**.
- **눈/재 강수 입자 (W4)**: 기존 `SceneRainRenderer` 인스턴스/GPU 경로 재사용, **`< 0.3 ms`**.
- **발자국 변형 핑퐁 Compute (W5)**: `512×512` 1회 디스패치 **`< 0.05 ms`**, 비활성 시 Idle 중단 (`0.00 ms`).
- **하위 호환**: 모든 신규 컴포넌트 필드는 `ALLOW_MISSING`으로 선언해 기존 씬(`.bamscene.json`) 100% 호환 유지.

---

## 6. 선행·후속 관계

- **U2-4.1 (2026-12-21)** — Lit 메시 ShaderGraph는 일반 메시와 같은 순서로 젖음과 눈·재 퇴적을 적용한다. 잔디 높이와 알파 컷오프를 반영하고 Unlit·AOV는 건너뛴다. 날씨 전환, 하늘 차폐, 강우 충돌 패치의 공급 조건은 유지한다. 3번 씬에서 눈이 쌓이는 윗면과 가려진 면, 비에 노출된 면, 맑은 날 퇴적량 0의 원래 재질을 각각 비교한다. 바위 PS의 프로젝트 전용 `ApplyTerrainRockSkirtBlend`는 그래프 재생성 시 별도로 보존해야 한다.

- [통합 물·액체 계획 U2-4](../Rendering/UnifiedWaterLiquidPipelinePlan.md)와 표면 수분 상태를 공유한다. 강우·적설에는 하늘 노출을 적용하고 수체 접촉·PBF 충돌·비산은 실내와 돌출부 아래에서도 독립적으로 처리한다. 물막의 배수, 흡수 수분의 건조, 국소 융해와 SSFR 합성은 해당 절의 검증 순서를 따른다.
- **선행 완료**: `NatureValley` 통합 쇼케이스 씬, 식생 Phase 1~4, `FoliageTrail` 핑퐁 패턴, `DirectX12RHI` SRV 고속 경로 (`19428409`).
- **후속 연계**: 본 계획(W1~W5)을 반영한 뒤 `GraphicsQualityImprovementPlan`(UR-11 톤매핑·광량·Probe GI·후처리)으로 넘어가면, 맑음/비/눈/화산재 4가지 기상 조건 모두를 포함한 통합 화질 기준선을 잡을 수 있다.
