# G-Buffer 재설계 계획 (셰이더 그래프 G8)

- 작성: 2026-12-07. 상태: **결정 완료(6절 추천안 전부), 0~3단계 구현·빌드·전체 테스트 통과(2026-12-07, 사용자 실행), 에디터 화면 비교 미검증.** 진행 기록은 7절.
- 상위 계획: [MaterialShaderGraphIntegrationPlan.md](MaterialShaderGraphIntegrationPlan.md) 7.11절(G8).
- 관련 문서: [Shader/BINDING_LAYOUT.md](../../Shader/BINDING_LAYOUT.md)(바인딩), [RenderingDevelopmentPlan.md](RenderingDevelopmentPlan.md) L5(Visibility Buffer), [RenderPipelineProfilePlan.md](RenderPipelineProfilePlan.md)(프로필 패스 출력), [ImplementationLog.md](../../History/ImplementationLog.md) 2026-12-06 Cavity·에너지 보정 항목(Specular Level 보류 기록).

## 1. 목적과 범위

G-Buffer에 빈 채널이 없어 다음 기능을 미뤄 두었다. 이 문서는 이들을 담을 G-Buffer·재질 상수 구조와 전환 순서를 정한다.

| 기능 | 필요한 값 | 미룬 곳 |
|---|---|---|
| Specular Level(비금속 F0 조절) | 스칼라 1 | 2026-12-06 Cavity 작업 |
| 클리어코트 | 양, 거칠기(코트 법선은 범위 밖) | 셰이더 그래프 7.11 |
| 시트(Sheen, 천) | 색 3(거칠기는 기본 거칠기 공유) | 7.11 |
| 서브서피스 색 | 색 3 | 7.11. 지금 `CalcSubsurfaceLight`는 알베도만 쓴다 |
| 이방성 | 세기 1, 접선 방향 | 7.11 |
| 엔진·클라이언트가 읽는 커스텀 출력(O4-2) | 이름 붙은 채널 N개 | 셰이더 그래프 G5 |
| `MaterialConstants` 48바이트 고정과 그래프 매개변수 오프셋 | — | 7.11 |

범위 밖: Visibility Buffer 전환(RenderingDevelopmentPlan L5), 반투명·포워드 셰이더(`glassPS`, `waterLighting.hlsli`)와 레이트레이싱 히트 표면 셰이딩의 새 모델 지원, 클리어코트 전용 법선.

## 2. 현재 상태 (2026-12-07 코드 확인)

### 2.1 타깃 구성

`DeferredProfilePasses.cpp`의 `GBuffer` 패스가 만든다(프로필 `Engine/Resources/RenderPipelines/*.bamrenderpipe`의 `"Type": "GBuffer"`).

| RT | 이름 | 형식 | 바이트/픽셀 | 채널 |
|---|---|---|---|---|
| 0 | `_Diffuse` | RGBA8_UNORM | 4 | rgb 알베도, a 피복(조명 패스는 a < 0.01을 하늘로 본다, 데칼 블렌드 알파) |
| 1 | `_Normal` | RGBA16_FLOAT | 8 | rgb 법선 × 0.5 + 0.5, a 셰이딩 데이터(`PackShadingData`: 하위 4비트 모델, 4~7비트 그림자·데칼·SSAO·외곽선 플래그를 float로) |
| 2 | `_PBR` | RGBA8_UNORM | 4 | 거칠기(스펙큘러 AA 적용), 금속성, 캐비티, AO |
| 3 | `_Emission` | R11G11B10_UFLOAT | 4 | 발광 rgb(알파 없음) |
| 4 | `_Position` | RGBA32_FLOAT | 16 | 월드 위치 xyz, 피킹 ID |
| 깊이 | `_Depth` | D24_UNORM_S8_UINT | 4 | |

- 색 타깃 합계 36바이트/픽셀(+ 깊이 4). 모션 벡터는 별도 `_MotionVectors`(R16G16_FLOAT)다.
- 셰이딩 모델 비트: 0 DefaultLit, 1 Unlit, 2 Toon, 3 Subsurface(`shading_flags.hlsli`, C++ `EShadingModel`). 4비트라 16개까지 가능하고 4~15가 비어 있다.
- 재질 쪽 모델 값은 `MaterialConstants::materialFlags`의 16~19비트(`MATERIAL_SHADING_MODEL_SHIFT`)로 셰이더에 전달된다.

### 2.2 쓰는 셰이더 (모두 SV_TARGET0~4를 쓴다)

`gbufferPS.hlsl`, `gbufferSpritePS.hlsl`, `gbufferSpriteLitPS.hlsl`, `terrainPS.hlsl`, 셰이더 그래프 생성기(`GenerateGBufferMaterialHlsl`, `GenerateTerrainMaterialHlsl`, `GenerateAovPreviewHlsl`). 데칼 패스(`decalPS.hlsl`)는 RT0~2에 RGB만 알파 블렌드한다(법선은 사전 복사본을 읽음).

### 2.3 읽는 쪽

- 조명: `lightingPS.hlsl`(`t0~t4, space3` = RT0~4, `t5` 그림자, `t6` 광원 버퍼, `t7~t16` 그림자·타일·IBL·AO·RT 결과·대기). 패스 입력은 `DeferredProfilePasses::m_LightingInputs`(`std::array<std::wstring, 6>` = RT0~4 + 깊이).
- `_Position`(`LightingInputs[4]`)을 쓰는 C++ 경로: AO·RT 그림자·RT 반사·프로브 GI 갱신 디스패치, 데칼, 모션 벡터, 반투명 패스 텍스처, 파티클 충돌(`DeferredSceneRenderer.cpp`). HLSL에서 `gPosition`을 쓰는 파일은 18개다.
- 법선·셰이딩 데이터: `ambientOcclusion.hlsli`, `raytracedShadowMaskRTCS`, `raytracedShadowTemporalRTCS`, `raytracedReflectionRTCS`(PBR도), `outlinePS`. 디퓨즈 a(하늘 판정)는 위 파일 외에 `temporalAAPS`, DOF, 대기 후처리도 읽는다.

### 2.4 재질 상수

- `MaterialConstants`(`MaterialInterface.h`) = `materialFlags`, 거칠기, 금속성, 캐비티, `baseColor`, `emissiveColor`, AO = 48바이트, `static_assert`로 고정. 빈 자리가 없다.
- 같은 구조체를 손으로 선언한 HLSL이 8개다: `gbufferPS`, `forwardTransparentPS`, `glassPS`, `oceanPS`, `waterPS`, `wavePS`, `shadowDepthMaskedPS`, `shadowTransmittancePS`. 셰이더 그래프는 `BuildMaterialConstantsHlsl`로 만든다.
- 그래프 매개변수는 `BuildMaterialBufferLayout`이 오프셋 48부터 cbuffer 규칙으로 붙인다. 이 레이아웃(`m_BufferLayout`, 이름·타입·오프셋·크기)은 `PROPERTY()`라 **머티리얼 파일에 오프셋이 저장된다.** `BuildConstantBufferBlob`은 앞 48바이트에 `MaterialConstants`를 쓰고 저장된 오프셋에 매개변수를 쓴다.
- 결론: `MaterialConstants`를 키우면 저장된 그래프 머티리얼의 오프셋과 그 그래프로 컴파일한 셰이더가 모두 어긋난다. 이전(migration) 없이 키울 수 없다.

### 2.5 확인하지 못한 사항 (착수 전 확인)

0단계 결과(2026-12-07, 코드 확인)는 7.1절에 있다. 아래는 착수 전에 적은 질문이다.

1. 게임 실행(에디터 밖)에서 그래프 머티리얼 셰이더가 어디서 오는지. 에디터는 `Temp/MaterialShader/`에 컴파일하고 런타임 그래프 컴파일은 범위 밖이다. 저장된 셰이더가 있다면 그 재생성 경로가 2.4 이전의 범위를 정한다.
2. `b1, space3`가 지오메트리 패스에서 비어 있는지(3.2 대안 M3에 필요).
3. 조명 패스의 빈 SRV 슬롯. `t17~t21, space3`은 조명 셰이더에서 쓰는 곳을 찾지 못했지만 다른 include·C++ 바인딩 확인이 필요하다.
4. SDLGPU·WebGPU에서 디퍼드 경로를 실제로 쓰는지. WebGPU 기본 한도 `maxColorAttachmentBytesPerSample` = 32인데 지금도 36바이트라, 쓰고 있다면 이미 한도를 넘는다(코드에서 이 한도를 다루는 곳은 찾지 못함).
5. 지오메트리 파이프라인의 색 타깃 수는 렌더 패스 타깃 수에서 정해진다(`Renderer.cpp`의 `colorAttachmentCount = renderPass->GetRenderTargetCount()`). 모든 지오메트리 PS가 늘어난 타깃을 써야 하는지 백엔드별 동작(쓰지 않은 타깃 값) 확인.

## 3. 설계 선택지

### 3.1 G-Buffer 채널

| 안 | 내용 | 장점 | 비용·위험 |
|---|---|---|---|
| **A. 셰이딩 데이터 타깃 추가 (추천)** | RT5 `_ShadingData` RGBA8_UNORM. a = Specular Level(모든 Lit 모델 공통), rgb = 셰이딩 모델별 의미 | 기존 RT0~4·읽는 쪽 18개 파일을 그대로 둔다. UE의 GBufferD(CustomData)와 같은 방식 | +4바이트/픽셀(36→40, 1920×1080 한 뷰에 약 8.3MB). 모든 G-Buffer PS와 생성기가 RT5를 써야 한다 |
| B. 기존 타깃 재배치 | 법선을 팔면체(octahedral) 2채널로 바꿔 `_Normal`의 B를 비우고, `_Position`을 깊이 복원으로 없앤다 | 메모리·대역폭이 줄고(최대 −16바이트/픽셀) 채널이 생긴다 | 법선·위치를 읽는 파일 대부분과 C++ 디스패치를 바꾼다. 팔면체 법선은 데칼의 선형 알파 블렌드와 맞지 않는다. 피킹 ID 자리를 새로 정해야 한다 |
| C. Visibility Buffer | 재질 복원 방식 | 채널 제약이 사라진다 | 별도 연구 항목(L5). 이 범위가 아니다 |

추천: **A로 시작하고 B는 성능 측정 근거가 생기면 별도 최적화로 다룬다.** 이유: 지금 필요한 기능(Specular Level·클리어코트·시트·서브서피스 색)이 RGBA8 한 장에 들어가고, 바뀌는 곳이 "G-Buffer를 쓰는 PS 7곳 + 조명 PS"로 좁다. B는 이득이 크지만 읽는 쪽 전체를 바꾸는 별도 작업이다.

`_ShadingData` 해석(안 A):

| 셰이딩 모델 | r | g | b | a |
|---|---|---|---|---|
| DefaultLit (0) | 0 | 0 | 0 | Specular Level |
| Unlit (1) | — | — | — | — |
| Toon (2) | 0 | 0 | 0 | Specular Level |
| Subsurface (3) | 서브서피스 색 r | g | b | Specular Level |
| ClearCoat (4, 새) | 코트 양 | 코트 거칠기 | 0 | Specular Level |
| Cloth (5, 새) | 시트 색 r | g | b | Specular Level |
| Anisotropic (6, G12) | 세기(-1~1) | 접선 회전각(0~1바퀴) | 0 | Specular Level |
| 7 | 엔진 예약 | | | |
| 8~15 | 프로젝트 모델(G13: 프로젝트 조명 셰이더의 HLSL 훅, 없으면 DefaultLit) | 모델이 정함 | | |

- 번호 예약: 셰이딩 모델 4비트 중 0~7은 엔진, 8~15는 프로젝트가 등록하는 모델(셰이더 그래프 계획 7.13 G13)에 둔다. 확장 지점은 나중에 만들지만, 번호를 지금 나눠 두면 그때 번호 충돌·데이터 이전이 없다. 등록 모델이 없는 지금은 8~15를 DefaultLit로 그린다.
- Specular Level: `F0(비금속) = 0.08 × specular`, 기본 0.5 → 0.04(지금 값). 기본값을 쓰는 재질은 결과가 같아야 한다.
- 데칼은 RT5에 쓰지 않는다(아래 표면의 셰이딩 데이터를 유지). 데칼 패스의 타깃 목록(RT0~2)은 바꾸지 않는다.
- 이방성은 이 표에 넣지 않는다. 접선 방향을 8비트 두 채널에 담으면 정밀도가 모자라고, 안 B의 법선 재배치(`_Normal` B 채널 = 법선 둘레 회전각, 16비트)와 함께 다루는 편이 낫다. 4단계로 미룬다.

### 3.2 재질 상수

| 안 | 내용 | 장점 | 비용·위험 |
|---|---|---|---|
| **M1. 64바이트로 확장 + 이전 (추천)** | `MaterialConstants`에 `specularLevel`과 `shadingParams`(float4: 모델별 r·g·b와 예비 1)를 더해 64바이트 | 손으로 쓴 셰이더와 그래프가 같은 고정 위치를 읽는다. 구조가 단순하다 | 손 선언 HLSL 8개와 생성기를 함께 바꾼다. 그래프 매개변수 시작이 48→64로 바뀌어 저장된 `m_BufferLayout`을 불러올 때 다시 계산하고 그래프 셰이더를 다시 컴파일해야 한다(2.5-1 확인 필요) |
| M2. 48 유지 + 이름 있는 예약 매개변수 | `_SpecularLevel` 등을 그래프 매개변수처럼 레이아웃에 넣는다 | 구조체·기존 파일이 그대로다 | 손으로 쓴 `gbufferPS`는 위치가 머티리얼마다 달라 읽을 수 없다. 엔진 기본 재질이 새 기능을 못 쓴다 |
| M3. 별도 cbuffer | 지오메트리 패스 `b1, space3`에 `MaterialShadingConstants` 16바이트 | 48바이트·저장 오프셋을 건드리지 않는다 | 드로우마다 CBV 하나가 더 묶인다. `b1, space3` 사용 여부 확인 필요(2.5-2). 바인딩 문서 갱신 |

추천: **M1.** 이전 작업은 한 번이지만 이후 구조가 가장 단순하다. 이전 규칙: 불러온 `m_BufferLayout`의 첫 매개변수 오프셋이 64 미만이면 이름·타입 순서대로 64부터 다시 배치하고(값은 이름으로 찾으므로 보존), 그래프 셰이더를 무효로 표시해 다시 컴파일한다. 2.5-1 확인 결과 런타임이 다시 컴파일할 수 없는 저장 셰이더가 있으면 M3로 바꾼다.

### 3.3 커스텀 출력 채널 (O4-2)

- 코어 G-Buffer에 넣지 않는다. 렌더 파이프라인 프로필이 `GBuffer` 패스에 "추가 출력"(이름·형식)을 선언하고, 그 출력이 있을 때만 타깃을 만든다(`RenderPipelineProfile`의 출력 연결 방식 재사용).
- 그래프의 `Shader.CustomOutput*` 중 이름이 선언과 같은 것을 RT6 이상에 쓴다. 선언이 없는 프로필에서는 지금처럼 무시한다.
- 같은 패스의 모든 G-Buffer PS가 추가 타깃 수를 맞춰야 하므로(2.5-5) 엔진 기본 PS는 0을 쓰는 변형이 필요하다. 클라이언트 패스가 실제로 요구할 때 착수한다(이번 1~3단계에 넣지 않음).

## 4. 단계

| 단계 | 내용 | 완료 기준 |
|---|---|---|
| 0. 확인 | 2.5의 다섯 항목 확인과 결과 기록 | 각 항목의 사실과 출처 |
| 1. 데이터 경로 | RT5 `_ShadingData` 추가, `LightingInputs` 7개로, 모든 G-Buffer PS·생성기가 RT5 기록(기본 a = 0.5), `MaterialConstants` 64바이트(M1)와 레이아웃 이전, 손 선언 HLSL 8개 갱신, `BINDING_LAYOUT.md` 갱신 | 기존 씬의 화면이 바뀌지 않는다(같은 장면 스크린샷 비교). 이전 전 머티리얼 파일을 불러와 매개변수 값이 유지된다. `ShaderGraphCheck`·`TestMaterial` 계열 검사 통과 |
| 2. Specular Level | 조명 PS가 RT5.a로 F0 계산. 재질 속성·그래프 `SurfaceOutput`/`MaterialOutput`에 `specular` 핀 | 0.5에서 기존과 같고, 0·1에서 비금속 하이라이트가 사라지거나 두 배가 된다 |
| 3. 셰이딩 모델 | ClearCoat(4)·Cloth(5) 추가, Subsurface가 RT5 색을 사용. 조명 직접광·IBL 분기. 그래프 출력에 모델별 핀(모델이 아닐 때 무시) | 모델별 비교 장면(구·천·자동차 도장)에서 기대 모양. 기존 Toon·Subsurface 재질은 기본 색(=알베도)을 쓰면 결과가 같다 |
| 4. 이방성 | RT5를 RGBA16F로 바꾸고 Anisotropic(6) 추가(2026-12-07 결정, 법선 재배치 안 함) | 브러시드 메탈 비교 장면, 이방성 없는 장면 불변 |
| 5. 커스텀 채널(O4-2) | 3.3 | 클라이언트 패스 요구 발생 시 |

1단계가 가장 크고 위험하다. 화면 불변이 확인되기 전에는 2단계를 시작하지 않는다.

## 5. 위험과 대응

- **기록 누락**: RT5를 쓰지 않는 G-Buffer PS가 남으면 그 픽셀의 셰이딩 데이터가 정의되지 않는다. 쓰는 PS 목록(2.2)을 완료 체크리스트로 쓰고, 렌더 패스 타깃 수와 PS 출력 수가 다르면 경고하는 검사를 둔다.
- **메모리·대역폭**: +4바이트/픽셀. 1단계 전후로 `RenderingQualityScorecard.md`의 측정 장면에서 GPU 시간을 기록한다.
- **반투명·RT 반사 불일치**: 반투명 셰이더와 RT 히트 셰이딩은 새 모델을 모른다. 클리어코트 재질의 반사가 RT 반사에서 일반 재질처럼 보이는 차이를 기록하고 별도 항목으로 남긴다.
- **WebGPU 한도**: 2.5-4 결과에 따라 디퍼드 경로를 쓰는 백엔드라면 안 A가 한도를 더 넘긴다. 그 경우 안 B(위치 타깃 제거)를 1단계 앞으로 당겨야 한다.

## 6. 결정 (2026-12-07 사용자 결정: 추천안대로 진행)

1. G-Buffer 채널: 안 A(추천) / B / C.
2. 재질 상수: M1(추천) / M2 / M3.
3. 새 셰이딩 모델 범위: ClearCoat·Cloth·Subsurface 색(추천) 중 1차에 넣을 것.
4. 이방성과 커스텀 채널을 이 계획에서 미루는 것에 동의하는지.
5. 셰이딩 모델 번호 예약(0~7 엔진, 8~15 프로젝트)을 1단계에 넣는지(추천).

재질 표현 전체의 후속 단계(G9 반투명, G10 그래프 입력, G11 도메인, G12 이방성, G13 셰이딩 모델 확장 지점)와 엔진·클라이언트 담당 구분은 [MaterialShaderGraphIntegrationPlan.md](MaterialShaderGraphIntegrationPlan.md) 7.13절에 있다.

## 7. 진행 기록

### 7.1 0단계 확인 결과 (2026-12-07)

1. **그래프 셰이더의 출처**: 에디터만 컴파일한다(`MaterialEditorShader.cpp`가 `Temp/MaterialShader/<시각>/`에 생성). 저장된 그래프 머티리얼은 그 `.cso`의 절대 경로(`m_PassShaders`·`m_PixelShaderHandle`)를 가리키고 런타임 재생성 경로는 없다. 저장소의 그래프 머티리얼 5개(`Assets/Material/*_Sample`, `NewMaterial_2`, `Asphalt`)의 `m_BufferLayout.Entries`는 모두 비어 있다.
2. **`b1, space3`**: 여러 패스가 패스 상수로 쓴다. M1을 택해 확인할 필요가 없어졌다.
3. **조명 빈 SRV**: `t17~t19, space3`은 조명 셰이더(include 포함)와 C++ 바인딩에서 쓰지 않는다. `t20~t23`은 구름 패스(`CloudHistory*`, `CloudTrace`, `CloudSunCache`), `t22`는 `atmosphereSkyRadiance.hlsli`가 쓴다. → `_ShadingData`를 `t17`에 묶는다.
4. **SDLGPU·WebGPU**: WebGPU RHI 구현이 없다(`ERHIType::WebGPU`는 셰이더 경로 선택에만 있음). 32바이트 한도는 현재 해당 없다. SDLGPU는 `MAX_RENDER_TARGET_COUNT`(8)까지 색 타깃을 받는다.
5. **타깃 수와 PS 출력**: 파이프라인 색 타깃 수는 렌더 패스에서 정해진다. 쓰지 않은 타깃의 값은 백엔드마다 보장되지 않으므로(정적 확인 한계) 모든 G-Buffer PS가 `SV_TARGET5`를 쓰게 했다. G-Buffer를 만드는 곳은 `DeferredProfilePasses`(프로필)와 에디터 `ViewportDeferredPipeline::CreateRenderTargets`(프로필 없는 경로) 두 곳이다.

추가로 찾은 제약: 손으로 쓴 `gbufferPS` 변형(`BAM_GBUFFER_PARALLAX`, `BAM_GBUFFER_COAST_BLEND`)이 재질 매개변수를 오프셋 48부터 선언하고, 재질 3개(`Engine://Material/ParallaxMaterial`, `Assets/Samples/EnvironmentLab/CoastalLayers/CoastSandRock`, `.../CoastalRelief/CoastRelief`)가 그 오프셋을 저장한다.

### 7.2 이전(migration) 방식 변경

3.2의 "불러올 때 64부터 다시 배치"는 하지 않았다. 대신:

- `ApplyCustomParametersToBlob`이 오프셋 48(`MATERIAL_CONSTANTS_LEGACY_SIZE`) 이상인 매개변수를 그대로 쓴다. `MaterialConstants`(64바이트)를 먼저 쓰고 매개변수를 나중에 쓰므로, 이전 레이아웃의 매개변수는 새 필드(48~63) 위에 덮어써지고 그 레이아웃으로 컴파일된 이전 그래프 셰이더는 값을 그대로 읽는다. 새로 컴파일하는 그래프는 `BuildMaterialBufferLayout`이 64부터 배치한다.
- 손으로 쓴 변형은 셰이더가 새 구조체로 다시 빌드되므로 위 3개 재질의 오프셋을 직접 16씩 올렸다(48→64, 크기 64→80, 80→96). `Assets/`는 git 추적 대상이 아니라(.gitignore) 두 샘플 재질은 로컬 파일만 바뀌었다.
- 이유: 불러올 때 다시 배치하면 `Temp`의 이전 그래프 셰이더가 깨지고, 저장 오프셋 48을 확인하는 `SceneArchiveCheck`도 바뀌어야 한다.
- 남는 위험: 위 변형 셰이더를 쓰는 다른 로컬 재질(저장소 밖)은 오프셋을 직접 올려야 한다. 이전 그래프 셰이더(`Temp`의 `.cso`)는 RT5를 쓰지 않으므로 다시 컴파일해야 셰이딩 데이터가 정의된다.

### 7.3 1~3단계 구현 (2026-12-07, 빌드·테스트 통과)

- 1단계: RT5 `_ShadingData`(RGBA8) 추가(프로필·에디터 뷰포트 경로), `LightingInputs` 7개(RT0~5 + 방향광 그림자 `back()`), 조명 바인딩 `t17`. `MaterialConstants` 64바이트(`shadingParams` float3 @48, `specularLevel` @60), 손 선언 HLSL 8개·그래프 cbuffer 갱신. 모든 G-Buffer PS가 RT5를 쓴다(`gbufferPS`는 재질 상수, 스프라이트·`terrainPS`는 `DEFAULT_SHADING_DATA`).
- 2단계: 조명 F0 = `0.08 × RT5.a`. 재질 매개변수 `SpecularLevel`, 그래프 `MaterialOutput`·`SurfaceOutput`의 `specular` 핀(미연결이면 재질 상수). RGBA8 양자화로 기본 0.5는 128/255 = 0.502가 되어 F0가 0.04016이다(0.4% 차이).
- 3단계: `EShadingModel::ClearCoat`(4)·`Cloth`(5)와 HLSL 상수. 조명: ClearCoat는 GGX 코트 로브와 기본 층 감쇠(직접광·환경광, 코트 환경광은 코트 거칠기로 프리필터 맵을 다시 샘플), Cloth는 Charlie 시트 분포·Neubelt 가시성(환경광은 시트 색을 F0로 쓰는 근사), Subsurface 산란 색 = 알베도 × RT5.rgb(기본 (1, 0.55, 0.40) = 이전 고정값). 6~15번은 DefaultLit로 그린다. 재질 매개변수 `SubsurfaceColor`·`ClearCoat`·`ClearCoatRoughness`·`SheenColor`(모델이 맞을 때만 읽음), 그래프 핀 `subsurfaceColor`·`clearCoat`·`clearCoatRoughness`·`sheenColor`(연결된 핀이 있으면 셰이딩 모델로 고르는 식을 생성, 없으면 재질 상수). 에디터 셰이딩 모델 콤보에 두 모델 추가.
- 검사: `ShaderGraphCheck`(레이아웃 64 시작·blob 96·specularLevel 기본값·이전 오프셋 48 기록·RT5 출력·specular/clearCoat 핀), `MaterialFeatureFlagsCheck`(C++ `EShadingModel` ↔ HLSL `SHADING_MODEL_*`).
- 범위 밖으로 남긴 것: 반투명·물·유리 셰이더의 Specular Level(구조체 필드만 추가), RT 반사 히트 셰이딩·프로브 GI의 새 모델, 시트 전용 DFG 항.
- 검증(사용자 실행, 2026-12-07): 빌드와 전체 테스트(`ShaderGraphCheck`·`MaterialFeatureFlagsCheck`·`SceneArchiveCheck` 포함) 통과.
- 미검증: 에디터에서 그래프 머티리얼 다시 컴파일, 기존 씬 화면 불변 비교(4절 1단계 완료 기준), Specular Level 0/0.5/1·ClearCoat·Cloth 비교 장면, GPU 시간 전후 기록.

### 7.4 4단계 이방성 (2026-12-07, 코드 작성·미검증)

- 결정: 3절의 "법선 재배치와 함께" 대신 RT5 `_ShadingData`를 RGBA16F로 바꿨다(사용자 선택 B안). `_Normal`과 그것을 읽는 셰이더는 그대로다. 메모리 +4바이트/픽셀.
- 구현과 미검증 항목은 [MaterialShaderGraphIntegrationPlan.md](MaterialShaderGraphIntegrationPlan.md) G12 진행 기록.
