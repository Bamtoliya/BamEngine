# BamEngine Foliage · Tree 및 환경 렌더링 고도화 계획 (Static Handoff Spec)

- **작성일**: 2026-12-03
- **기준 커밋**: `1284e4ea` (Terrain L0~L7 완료 및 Volumetric Cloud 클러스터 개선 반영 시점)
- **문서 상태**: F1~F4 코드 반영 · 실환경 검증 대기 · E1~E4 계획
- **용도**: 다른 에이전트(Codex, Claude 등)나 개발자에게 **이 문서 단독으로 작업을 위임(Static Handoff)**할 수 있도록 현재 코드 기준선, 단계별 수정 대상 파일, 아키텍처 제약, 병렬 분배 규칙, 완료 기준(DoD)을 정리한 실행 명세서.

---

## 1. 위임 에이전트 필수 준수 규칙 (Handoff Contract)

이 계획의 어떤 단계를 수행하든 아래 프로젝트 규칙을 반드시 준수한다.

1. **빌드 및 테스트 직접 실행 금지 (`AGENTS.md` §2)**:
   - 파일 수정 권한을 부여받았더라도 `cmake`, `msbuild`, `ctest`, 실행 파일 구동은 에이전트가 직접 실행하지 않는다.
   - 구현 완료 후 사용자가 직접 실행할 빌드·테스트 명령과 시각/기능 확인 기준을 보고한다.
2. **로캘 원본 CSV 원칙 (`AGENTS.md` §11)**:
   - 새 UI/프로퍼티 표시 문구가 필요하면 `Korean.json`/`English.json`을 직접 편집하지 않고, 원본 CSV(`Engine/Resources/Data/Localization/Engine.csv`, `Editor/Resources/Data/Localization/Editor.*.csv`)에만 행을 추가한다.
3. **직렬화 하위 호환 (`Docs/ReflectionArchiveGuidelines.md`)**:
   - 기존 컴포넌트/구조체(`TerrainComponent`, `TerrainFoliageLayer`, `MaterialInterface`, `SkyAtmosphereComponent` 등)에 새 `PROPERTY`를 추가할 때는 반드시 `ALLOW_MISSING`을 부여하고 안전한 기본값을 지정해 기존 `.bamscene` / `.bammat.json` 파일이 깨지지 않게 한다.
4. **셰이더 바인딩 계약 동기화 (`Docs/Shader/BINDING_LAYOUT.md`)**:
   - `ConstantBuffer` 레이아웃, `space0~space3` 슬롯, `MaterialConstants` 또는 `CommonData`를 변경하면 반드시 C++ 구조체(`static_assert(sizeof(...) == ...)`), HLSL 헤더, `Docs/Shader/BINDING_LAYOUT.md`를 함께 갱신한다.
5. **선행 참조 문서**:
   - 지형·식생 L0~L7 기준선: `Docs/TerrainLandscapeAdvancementPlan.md`
   - 환경 조명 변수·우선순위 기준선: `Docs/EnvironmentLightingReference.md`
   - 볼류메트릭 포그·갓레이·국소 안개 기준선: `Docs/AtmosphereAndLensEffectsPlan.md`
   - 셰이더 바인딩 규약: `Docs/Shader/BINDING_LAYOUT.md`

---

## 2. 현재 코드 기준선 및 확인된 단절(Gap)

### 2.1 이미 구현된 기반 요소 (재활용 대상)
- **Terrain L5 Foliage 배치**: `TerrainComponent::FoliageLayers` (`TerrainFoliageLayer`), `TerrainUtility::GenerateFoliageInstances` / `ResnapFoliageInstances`, `TerrainSystem::OnSubmit`의 `submitTerrainFoliage()` (`Engine/Source/Terrain/Private/TerrainSystem.cpp`).
- **알파 컷아웃(`Masked`) & 구멍 그림자**: `MaterialInterface`의 `EBlendMode::Masked` + `AlphaCutoff` → `gbufferPS.hlsl` 및 `shadowDepthMaskedPS.hlsl` 지원 완료.
- **양면 컬링 해제**: `MaterialInterface::m_CullMode = ECullMode::None` 지원 완료 (`Engine/Source/Render/Material/Public/MaterialInterface.h`).
- **ShaderGraph 정점 이동 & 알파 클립**: `ShaderGraphCompiler.cpp`에서 `worldPositionOffset`(그림자 패스 포함)과 `opacityMask` 지원 완료.
- **Deferred Lighting `Subsurface` 계산식**: `Engine/Resources/Shader/hlsl/lightingPS.hlsl`에 `CalcSubsurfaceLight()` 및 `SHADING_MODEL_SUBSURFACE` (`shading_flags.hlsli`) 구현 완료.
- **환경 렌더링 모듈**: `SkyAtmosphereComponent`, `VolumetricCloudComponent`, `FogComponent`, `LocalFogVolumeComponent`, `AtmosphereEffect`(갓레이·렌즈 플레어), `waterPS.hlsl`, `oceanPS.hlsl`, `IBLManager`, `ProbeGIVolumeComponent`, DXR Shadow/AO/Reflection, `GpuDrivenGeometry`.

### 2.2 코드 정적 분석으로 확인된 핵심 결함·단절
| 영역 | 확인된 위치 | 현재 상태 및 시각적 문제 |
|---|---|---|
| **양면 노멀 반전 부재** | `Engine/Resources/Shader/hlsl/gbufferPS.hlsl`, `ShaderGraphCompiler.cpp` | `SV_IsFrontFace`를 받지 않음(`gbufferSpriteLitPS.hlsl`에만 존재). `CullMode::None` Grass Card/나뭇잎 뒷면이 반전된 노멀로 조명돼 검게 깨짐. |
| **Subsurface 미연결** | `gbufferPS.hlsl:104`, `ShaderGraphCompiler.cpp:1417` | `SHADING_MODEL_DEFAULT_LIT`이 하드코딩되어 있어 머티리얼/그래프에서 `SHADING_MODEL_SUBSURFACE`를 선택할 수 없음. |
| **Foliage 팝아웃 & CPU 병목** | `TerrainSystem.cpp:822-855` | 인스턴스마다 CPU 루프로 `SubmitStatic` 호출, `CullDistance` 경계에서 디더링 없이 즉시 사라짐. |
| **Grass Card 프리셋·노멀 기법 부재** | `Engine/Source/Render/Mesh/` | 교차 카드 내장 메시, 상향/지형 노멀 블렌딩, 지형 알베도 뿌리 블렌딩, Grazing-Angle 페이드 부재. |
| **하늘 색 ↔ 환경광(IBL) 단절** | `Docs/EnvironmentLightingReference.md` §2~3 | 대기 산란 결과가 IBL에 반영되지 않아 시간대 변경 시 하늘과 지형 색감이 불일치. `SkyAtmosphereSystem`이 `GameModule` Gameplay 단계에만 있어 에디터 편집 뷰포트에서 실시간 동기화 불가. |
| **Water/Ocean ↔ 씬 조명·안개 단절** | `waterPS.hlsl:164-166`, `oceanPS.hlsl:150-157` | `sunDir = normalize(float3(0.4, 0.85, 0.35))` 및 `skyReflection` 색상이 하드코딩되어 있고 `Fog`가 적용되지 않음. |
| **구름 그림자·접지감 부재** | `lightingPS.hlsl` | `VolumetricCloud`가 지표면에 그림자를 투영하지 않음. 근거리 Contact Shadow 부재. |
| **전역 바람·날씨 통합 부재** | `common.hlsli`, `VolumetricCloudComponent.h` | 구름 바람·식생 바람·파티클·표면 젖음(Wetness)을 묶는 공통 환경 파라미터 부재. |

---

## 3. Part A — Foliage & Tree 렌더링 고도화 계획 (`F1` ~ `F4`)

### Phase F1: 셰이더 기반 기본 입체감 (양면 노멀 반전 + Subsurface + Dithered Fade)
> **목표**: 외부 에셋이나 Grass Card를 `CullMode::None` + `Masked`로 배치했을 때 뒷면이 깨지지 않고, 역광에서 잎이 은은하게 투과되며, 원거리에서 부드럽게 사라지게 한다.

- **주요 수정 대상 파일**:
  - `Engine/Resources/Shader/hlsl/shading_flags.hlsli`
  - `Engine/Resources/Shader/hlsl/gbufferPS.hlsl`
  - `Engine/Resources/Shader/hlsl/lightingPS.hlsl` (필요 시 Subsurface 강도/틴트 튜닝)
  - `Engine/Source/Render/Material/Public/MaterialInterface.h` / `Private/MaterialInterface.cpp`
  - `Engine/Source/Graph/Shader/Private/ShaderGraphCompiler.cpp`
  - `Engine/Source/Terrain/Public/TerrainComponent.h` (`TerrainFoliageLayer`에 `FadeDistance` `ALLOW_MISSING` 추가)
  - `Engine/Resources/Data/Localization/Engine.csv` (신규 프로퍼티 표시명)
- **상세 구현 명세**:
  1. **양면 노멀 반전**:
     - `gbufferPS.hlsl`의 `main(PS_INPUT input, bool isFrontFace : SV_IsFrontFace)`로 시그니처 확장.
     - `float3 N = normalize(isFrontFace ? input.Normal : -input.Normal);` 적용 (노멀맵 적용 시 TBN의 `N`에도 일관 적용).
     - `ShaderGraphCompiler.cpp`가 생성하는 Surface G-Buffer 픽셀 셰이더에도 동일하게 `bool isFrontFace : SV_IsFrontFace`와 뒷면 노멀 반전을 반영.
  2. **ShadingModel 선택 배선 (`DefaultLit` / `Unlit` / `Toon` / `Subsurface`)**:
     - `MaterialInterface`에 `EShadingModel m_ShadingModel = EShadingModel::DefaultLit` (`PROPERTY(EDITABLE, ALLOW_MISSING)`) 추가.
     - `MaterialConstants::materialFlags`의 미사용 비트(예: bit 16~19, 4비트)에 `ShadingModel` 값을 패킹하거나 `shading_flags.hlsli`의 `SHADING_MODEL_*`와 1:1 매핑.
     - `gbufferPS.hlsl`과 `ShaderGraphCompiler.cpp`에서 하드코딩된 `SHADING_MODEL_DEFAULT_LIT` 대신 패킹된 `ShadingModel`을 `PackShadingData(...)`에 기록.
     - `MaterialConstants` 크기(48바이트)는 유지한다.
  3. **Dithered Distance Fade**:
     - `TerrainFoliageLayer`에 `FadeStartDistance` / `CullDistance` 기반 페이드 구간(또는 기본 `CullDistance * 0.8f ~ CullDistance`)을 정의하고, `shadowDepthMaskedPS.hlsl`의 IGN(Interleaved Gradient Noise) 공식을 `gbufferPS.hlsl`에도 공용화해 거리 페이드 구간에서 픽셀을 부드럽게 디더링 폐기한다.
- **완료 기준 (DoD)**:
  - `CullMode::None` 평면/교차 카드의 앞·뒷면 조명이 동일하게 자연스럽게 계산됨.
  - 머티리얼 인스펙터에서 `ShadingModel = Subsurface` 선택 시 역광 투과광이 동작하고, 기존 머티리얼(`.bammat.json`)은 `DefaultLit`으로 무손실 로드됨.
  - `MaterialConstants` `static_assert(sizeof(MaterialConstants) == 48)` 유지.

**F1 구현 기록 (2026-12-03)**

- Material Editor의 Surface / Geometry 머티리얼에서 셰이딩 모델을 선택한다. 머티리얼 인스턴스는 기본 머티리얼의 값을 상속한다. 기존 머티리얼은 `DefaultLit`으로 로드된다.
- 식생 레이어의 `FadeDistance`(m)는 `CullDistance` 직전 페이드 구간의 길이다. 기존 씬의 기본값은 0m이며, 예를 들어 컬링 거리 120m에 페이드 거리 24m를 입력하면 96~120m에서 사라진다. 뷰별 LOD 참조 카메라에서 인스턴스 원점까지의 거리를 사용한다.
- 기본과 Surface 그래프 G-Buffer 및 기본 Masked 섀도맵에 적용한다. 전용 셰이더, DXR, 깊이 전용 그림자와 지형 프록시 전환은 각 경로의 기존 컷오프를 사용한다. 기존 Surface 그래프 머티리얼에는 Editor에서 그래프를 다시 컴파일하고 머티리얼을 저장한다.
- 셰이딩 비트·인스턴스 전송·양면 노멀 연결은 정적으로 확인했다. 사용자 빌드, CTest, Scene View·PIE·Client 시각 검증은 대기 중이다. 사용자 지시에 따라 F2 코드 작업을 이어갔다.

---

### Phase F2: Grass Card 내장 메시 & 지형 시각 접합
> **목표**: 외부 모델 없이도 에디터에서 바로 고품질 풀밭을 배치할 수 있고, 카드 평면 티와 지면 이질감을 제거한다.

- **주요 수정 대상 파일**:
  - `Engine/Source/Render/Mesh/Public/Mesh.h` / `Private/Mesh.cpp` (또는 `Engine/Source/Terrain/Public/TerrainUtility.h` / `Private/TerrainUtility.cpp`)
  - `Engine/Source/Terrain/Public/TerrainComponent.h` / `Private/TerrainSystem.cpp`
  - `Engine/Resources/Shader/hlsl/gbufferPS.hlsl` (또는 전용 `foliageVS.hlsl` / `foliagePS.hlsl`)
  - `Editor/Source/ImGui/TerrainEditor/Private/TerrainEditor.cpp` (Foliage 레이어 UI에 카드 프리셋 선택)
- **상세 구현 명세**:
  1. **내장 Grass Card 메시 생성기**:
     - `ETerrainFoliageCardPreset` (`None`, `CrossQuad`, `Star3Plane`, `BentCluster`) 추가.
     - 정점 속성 규약: `TexCoord.y` (`0` = 뿌리, `1` = 끝), `VertexColor.a` = 바람 가중치(`0` = 고정, `1` = 최대), `Normal`은 생성 시 상향(+Y) 바이어스를 섞어 카드 교차선 음영 단절 방지.
  2. **Grazing-Angle 페이드**:
     - 시선과 카드 면이 거의 평행할 때(`abs(dot(geomNormal, V)) < threshold`) 알파를 감쇠해 카드 옆면이 선처럼 보이는 아티팩트 제거.
  3. **지형 알베도/노멀 뿌리 블렌딩**:
     - 풀 하단(`UV.y < 0.35`)에 지형 법선(+Y 근사 또는 인스턴스 `LocalNormal`)과 바닥 지형 색상(인스턴스 데이터 또는 지형 스플랫 샘플)을 섞어 뿌리가 지면에 자연스럽게 녹아들게 처리.
- **완료 기준 (DoD)**:
  - 외부 FBX/glTF 없이 `TerrainFoliageLayer`에서 `Star3Plane` 프리셋 + 알파 마스크 텍스처만으로 입체감 있는 초원이 렌더링됨.

**F2 구현 기록 (2026-12-03)**

- Terrain Editor의 **식생**에서 레이어를 추가하고 `CardPreset`을 선택한다. `None`은 기존 `MeshHandle` 경로를 사용한다. `CrossQuad`, `Star3Plane`, `BentCluster`는 TerrainSystem이 프리셋별 GPU 메시를 한 번 생성해 공유한다.
- `Star3Plane` 검증에는 기본 G-Buffer 기반 Geometry 머티리얼, Masked 블렌드, Cull Mode None, 알파가 있는 Base Color 텍스처를 사용한다. 카드의 UV.y는 0이 뿌리, 1이 끝이다. 텍스처의 뿌리가 V=1에 있으면 텍스처의 세로 방향을 맞춘다. 정점 알파는 바람 가중치이며 기본 카드 색상·섀도맵의 알파 판정은 머티리얼과 텍스처가 정한다.
- 기본 및 Surface 그래프 G-Buffer가 실제 카드 면과 시선 사이의 각도로 디더링한다. 아래 35%에 지면 법선과 스플랫 대표색을 섞는다. 기울기 정렬을 끈 레이어는 타일의 위쪽 축을 지면 법선 근사로 사용한다. 대표색은 CPU에 픽셀이 있는 RGBA8/BGRA8 알베도의 16개 표본을 쓰고, 압축·미지원·누락 텍스처는 지형 기본 팔레트로 폴백한다. 저주파 색상 근사여서 지형의 픽셀 단위 텍스처·ORMH 블렌드는 반영하지 않는다.
- 기존 Surface 그래프는 Editor에서 VS/PS를 다시 컴파일하고 저장한다. 시선 각도 페이드는 카메라 G-Buffer에만 적용한다. 기본 Masked 그림자는 F1 거리 페이드와 알파 마스크를 계속 사용한다.
- 정적으로 메시 토폴로지와 제출·셰이더 경로를 대조했다. `TerrainDataCheck`에 정점 규약과 두 스플랫맵 합성 검사를 추가하고, `ShaderGraphCheck`의 생성 코드 검사를 갱신했다. 빌드·CTest 및 Scene View·PIE·Client 검증은 대기 중이다.

---

### Phase F3: 전역 Wind(바람) 시스템 & 풀 인터랙션(Bending)
> **목표**: 풀과 나무가 살아 움직이고, 캐릭터/오브젝트가 풀숲을 지날 때 풀이 자연스럽게 눕도록 한다.

- **주요 수정 대상 파일**:
  - `Engine/Source/Render/Atmosphere/Public/WindComponent.h` (신규) 및 Reflection 등록
  - `Engine/Resources/Shader/hlsl/common.hlsli` 또는 별도 환경 상수 버퍼(`EnvironmentConstants`)
  - `Engine/Resources/Shader/hlsl/foliageVS.hlsl` / `shadowDepthMaskedVS.hlsl` (WPO 동기화)
  - `Engine/Source/Render/Pipeline/Private/DeferredSceneRenderer.cpp` (전역 바람·인터랙터 배열 업로드)
  - `Engine/Source/Render/Cloud/Public/VolumetricCloudComponent.h` (선택적 전역 바람 동기화 옵션)
  - `Docs/Shader/BINDING_LAYOUT.md`
- **상세 구현 명세**:
  1. **`WindComponent`**: `Direction(vec2)`, `Speed(f32)`, `Strength(f32)`, `GustFrequency(f32)`, `GustStrength(f32)`, `Turbulence(f32)`.
  2. **계층적 WPO**:
     - 풀: `worldPos.xz` 기반 2옥타브 사인/노이즈 파동 × `VertexColor.a`(또는 `UV.y^2`)로 뿌리는 고정하고 끝단만 휘어지게 처리.
     - 나무: 줄기 저주파 흔들림(Trunk Sway) + 잎 고주파 떨림(Leaf Flutter) 분리.
     - 그림자 패스(`shadowDepthMaskedVS.hlsl`)에도 동일한 바람 WPO를 적용해 그림자와 메시가 분리되지 않게 보장.
  3. **풀 눕힘(Interaction Bending)**:
     - 씬에서 `FoliageInteractor`(또는 플레이어/지정 엔티티) 최대 8개의 `(WorldPos.xyz, Radius)`를 상수 버퍼로 전달.
     - 정점이 반경 내에 있으면 중심에서 바깥쪽 수평 방향 + 하향(-Y)으로 부드럽게 밀어냄.
- **완료 기준 (DoD)**:
  - `WindComponent` 수치 변경 시 풀·나무와 그림자가 동기화되어 흔들리며, `WindComponent`가 없는 씬에서는 변위 0으로 기존과 동일하게 동작.

**F3 구현 기록 (2026-12-03)**

- 씬에 **Wind** 컴포넌트를 추가하면 내장 잔디 카드의 뿌리를 고정하고 끝부분을 두 공간 주파수로 흔든다. 외부 나무는 Terrain Editor → 식생에서 `CardPreset = None`과 메시를 지정하고 **Tree Wind**를 켠다. 메시의 로컬 Y 경계로 줄기와 수관의 가중치를 계산한다. 기존 식생 레이어의 Tree Wind 기본값은 해제다.
- 플레이어 또는 움직이는 엔티티에 **Foliage Interactor**를 추가하고 반경(m)을 지정한다. 해당 씬의 활성 Wind가 있으면 활성 인터랙터를 최대 8개 읽는다. 잔디의 뿌리는 유지되고 반경 안 정점은 옆과 아래로 휘어진다. Wind가 없거나 비활성이면 인터랙션을 포함한 변위가 0이다. Wind가 여러 개면 엔진이 순회한 첫 활성 컴포넌트를 사용한다.
- 기본 및 Surface ShaderGraph Geometry와 기본 깊이·Masked 섀도맵은 공용 변위 함수를 사용한다. 그래프 WPO 섀도맵도 같은 함수를 추가로 호출한다. 기존 Surface 그래프 머티리얼은 VS/PS를 다시 컴파일하고 저장한다. 새 변위는 기존 TAA 모션 벡터 및 DXR 가속 구조에 반영되지 않는다. 사용자 전용 VS에는 공용 호출을 별도로 연결해야 한다.
- Volumetric Cloud의 **Use Scene Wind**를 켜면 씬 바람의 월드 XZ 방향과 속도를 사용한다. 기본값은 해제이고 씬 바람 방향이 유효하지 않으면 구름의 자체 설정을 사용한다.
- CPU/HLSL 카메라 버퍼 및 셰이더 호출 경로를 정적으로 대조했다. 컴포넌트 보관 및 그래프 Geometry·그림자 소스 검사를 추가했다. 빌드·CTest 및 Scene View·PIE·Client 확인은 대기 중이다.

---

### Phase F4: 대규모 Foliage GPU Instancing/Culling & Tree LOD / Impostor
> **목표**: 수만~수십만 본의 풀과 대규모 숲을 60fps 이상으로 유지하면서 원거리 나무 입체감을 확보한다.

- **주요 수정 대상 파일**:
  - `Engine/Source/Terrain/Private/TerrainSystem.cpp` (CPU `SubmitStatic` 루프 → GPU 인스턴스 버퍼 관리)
  - `Engine/Source/Render/GpuDriven/` (`gpuDrivenFrustumCullCS.hlsl` 등과 통합 또는 Foliage 전용 Compute Cull)
  - `Engine/Source/Terrain/Public/TerrainComponent.h` (`TerrainFoliageLayer`에 `Lod1MeshHandle`, `Lod1Distance`, `BillboardMaterialHandle`, `BillboardDistance` `ALLOW_MISSING` 추가)
- **상세 구현 명세**:
  1. **GPU 인스턴스 버퍼 & Compute Culling**:
     - 레이어·타일 단위로 `TerrainFoliageInstance`를 GPU StructuredBuffer에 업로드(지형 편집 시 Dirty 타일만 갱신).
     - Compute Shader에서 프러스텀 컬링 + 거리 컬링 + LOD 버킷 분류 후 `ExecuteIndirect`로 드로우.
  2. **Tree LOD & Impostor**:
     - `LOD0 (고폴리곤) → LOD1 (간소 메시) → Billboard / Octahedral Impostor` 3단계 전환 및 경계 구간 Dithered Cross-Fade.
     - 나무 수관용 **구형 노멀(Spherical Canopy Normal)** 생성/임포트 옵션 지원.
- **완료 기준 (DoD)**:
  - 기존 CPU 제출 경로 대비 드로우콜·CPU 프레임 타임이 대폭 감소하며, `TerrainDataCheck`의 기존 결정적 인스턴스 생성 테스트가 계속 통과함.

**F4 구현 기록 (2026-12-03)**

- TerrainComponent의 **GPU Foliage Culling**을 켜면 DX12 Geometry가 식생 레이어·타일당 원본 인스턴스 버퍼를 처음 한 번 올린다. 높이·스플랫·속성 편집, 관련 에셋/레이어 변경, 타일 월드 변환 변경 시 그 타일의 원본을 다시 만든다. Editor의 기존 GPU Driven Geometry 스위치도 이 경로를 켠다. 씬 속성 기본값은 해제다.
- Compute는 보수적 구형 경계로 프러스텀을 검사하고 인스턴스 원점 거리로 컬링·LOD 결정 후, LOD별 인스턴스 버퍼와 간접 인자를 만든다. 레이어당 초기화와 컬링 디스패치 각 1회, 활성 LOD당 간접 드로우 최대 1회다. 인덱스가 없는 메시나 경로 실패는 기존 CPU 인스턴싱으로 처리한다.
- 외부 나무 레이어에 LOD1 메시와 시작 거리를 지정한다. 더 먼 거리의 Billboard Material은 알파가 있는 Masked Surface 머티리얼을 쓴다. 원본 메시 크기를 사용한 Y축 카메라 대면 쿼드로 표시한다. 시작 거리부터 LOD Cross-Fade 폭만큼 서로 보완되는 픽셀을 남긴다. 전환 구간은 다음 LOD 및 최종 거리 페이드 시작 전에 끝난다. 기본 G-Buffer 또는 다시 컴파일한 Surface ShaderGraph 머티리얼이 이 규약을 사용한다.
- **Spherical Canopy Normals**는 메시의 로컬 경계를 기준으로 윗부분에 구형 법선을 생성해 혼합한다. 메시 에셋 자체의 정점은 바뀌지 않는다. 그림자는 CPU에서 같은 거리 기준으로 메쉬 LOD를 고르며 빌보드 대신 마지막 메시를 사용한다. GPU Geometry 경로는 정적 개체의 모션 벡터 목록과 M1 CPU/GPU 가시 수 비교에서 빠진다.
- 정적으로 바이트 배치 및 분기 대응을 확인하고 `TerrainDataCheck`의 결정적 배치 검사에 LOD 경계·크로스페이드 검사를 추가했다. 빌드·CTest·Scene View/PIE/Client·GPU 시간과 60fps 달성 여부는 미검증이다. 1만·10만 인스턴스 씬에서 같은 카메라로 CPU 경로와 GPU 경로의 Geometry·Shadow CPU/GPU ms, 드로우 수와 프레임 시간 P95를 비교한다. PIX에서는 카메라만 이동할 때 원본 버퍼가 재사용되고, 한 타일을 칠할 때 해당 타일 버퍼만 새로 생성되는지 확인한다.

### F4 스트레스 씬 지형 제출 계측

1. Release Editor에서 `FoliageStress`를 열고 Scene View 카메라, 뷰포트 크기와 VSync를 고정한다. TAA 및 Shadow 패스는 끄고, GPU Geometry는 켠다. CPU 컬링 비교는 끈다.
2. 초기 로딩이 끝난 뒤 메트릭 패널에서 300프레임을 기록한다. 같은 설정에서 지형은 유지하고 Foliage만 모두 끈 뒤 300프레임을 한 번 더 기록한다.
3. `Saved/PerfCaptures`에서 `TerrainSubmitCPUMs`(지형과 식생 제출 전체), `FoliagePrepareCPUMs`(설정 해시, 배치 재생성과 드로우 소스 갱신), `FoliagePassSubmitCPUMs`(패스별 경로 선택, CPU 드로우 명령 생성·해제와 렌더러 큐 제출)를 비교한다. 식생 두 항목은 전체 지형 제출 시간에 포함된다. CPU 드로우가 없는 타일도 GPU 큐 제출 시간이 집계된다.
4. CSV 끝의 평균·P95를 비교한다. 식생 레이어를 제거한 경우 두 식생 항목은 0이며, 비활성 레이어가 남아 있으면 설정을 확인하는 시간이 기록될 수 있다.
5. `Foliage.<패스 이름>.*` 열에서 패스별 CPU 경로 호출 수(`CpuBatches`), 생성·제출한 CPU 명령 수(`CpuCommands`), GPU 제출 배치 수(`GpuBatches`)를 비교한다. `CpuBuildMs`는 이전 임시 명령 초기화와 새 명령 생성을, `CpuQueueMs`는 렌더러 큐 등록을 포함한다. 기존 `FoliagePassSubmitCPUMs`에는 경로 선택 및 임시 버퍼 정리 등도 포함된다. 이 열은 렌더러가 패스를 실행하기 전 제출 루프를 측정하므로 실제로 그려진 인스턴스 수나 렌더 실행 중 CPU 대체 비용은 별도다.

**빈 섀도 패스 식생 제출 생략**

- 식생 제출 전에 활성 씬에서 렌더러와 같은 광원 선택 규칙을 사용한다. 큐브 깊이 타깃은 포인트 그림자 광원이, 2D 섀도 아틀라스는 방향광 또는 스포트 그림자 광원이 있을 때 식생 명령을 생성한다. DXR 할당과 별도로 판정해 기존 래스터 그림자 대체 경로를 유지한다.
- Release `FoliageStress`에서 두 섀도 패스를 켜고 광원의 그림자 캐스팅만 끈 뒤, Foliage On·GPU Geometry On으로 300프레임을 캡처한다. 두 Shadow 패스의 `CpuCommands`는 0, Geometry의 `GpuBatches`는 25가 기대값이다.
- 방향광, 스포트, 포인트 광원의 그림자 캐스팅을 한 종류씩 켜서 해당 섀도 패스의 CPU 명령과 화면의 식생 그림자가 다시 나타나는지 비교한다. 포인트만 켜면 2D 섀도 아틀라스, 스포트나 방향광만 켜면 포인트 섀도 패스의 식생 명령은 0이어야 한다. 포인트와 2D 섀도 아틀라스에 다른 참가자가 제출되더라도 이 검사는 식생 CSV 열만 비교한다.

**포인트 그림자 식생 배치 컬링**

- 포인트 섀도맵 소유 광원의 위치와 원거리 클립 거리로 큐브맵 6면을 포함하는 경계 상자를 구한다. 타일·레이어의 기존 식생 경계 상자가 완전히 바깥에 있을 때 `PointShadowPass`용 CPU 명령 생성을 생략한다. 경계가 접하거나 ShaderGraph 정점 변위 등으로 식생 경계를 확정할 수 없으면 기존 방식으로 제출한다.
- Release `FoliageStress`에서 Foliage·GPU Geometry·Point Shadow Pass·점광원의 `Cast Shadows`를 켠다. 광원 위치와 Range를 고정한 300프레임 CSV를 남긴다. 큐브맵 범위가 씬 일부만 덮으면 Geometry GPU 배치 25개는 유지되고 포인트 섀도 패스의 `CpuBatches`와 `CpuCommands`는 기준 25개와 102,400개보다 줄어야 한다.
- 광원과 Range를 움직여 경계에 걸친 식생 그림자가 유지되는지 확인한다. 광원 범위가 모든 배치 경계와 겹치는 경우에는 이전과 같은 배치 수가 예상된다.

---

## 4. Part B — 환경 퀄리티 전반 고도화 계획 (`E1` ~ `E4`)

### Phase E1: 대기·시간대(`TimeOfDay`) ↔ 환경광(IBL) 실시간 일체화
> **목표**: 에디터와 런타임 모두에서 `TimeOfDay` 변경 시 태양·하늘·환경광(IBL)이 실시간으로 일치하게 만든다.

- **주요 수정 대상 파일**:
  - `Engine/Source/Render/Atmosphere/Public/SkyAtmosphereComponent.h`
  - `Engine/Source/Render/Atmosphere/` (신규 `SkyAtmosphereSystem` 엔진 코어 승격 또는 `DeferredSceneRenderer` 동기화 통합)
  - `Engine/Source/Render/IBL/Public/IBLManager.h` / `Private/IBLManager.cpp`
  - `Engine/Source/Render/Pipeline/Private/DeferredSceneRenderer.cpp`
  - `Docs/EnvironmentLightingReference.md` (갱신)
- **상세 구현 명세**:
  1. **에디터 편집 뷰포트 실시간 동기화**:
     - `SkyAtmosphereComponent::AutoSyncDirectionalLight`가 게임 모듈 Gameplay 단계뿐 아니라 에디터 편집 상태에서도 동작하도록 태양 방향 계산을 단일 함수로 통합.
  2. **Dynamic Sky IBL Capture**:
     - `SkyAtmosphereComponent`에 `EnableDynamicSkyIBL`(`bool`, `ALLOW_MISSING`, 기본 `false`로 기존 정적 IBL 씬 보존) 및 `DynamicIBLUpdateThresholdDeg` 추가.
     - 태양 각도가 임계값 이상 변하거나 씬 최초 로드 시 `atmosphereSkyPS`를 소형 큐브맵(예: 64×64)에 렌더한 뒤, 기존 `IBLManager`의 Irradiance/Prefiltered 컨볼루션을 1~6프레임에 걸쳐 분할 갱신.
     - `IBLMap`이 수동 지정되지 않았고 `EnableDynamicSkyIBL == true`일 때 자동 연결.
- **완료 기준 (DoD)**:
  - 에디터에서 `TimeOfDay` 슬라이더를 정오→노을→밤으로 움직이면 태양 방향, 하늘 색, 지형·오브젝트의 환경광(IBL) 색감이 실시간으로 함께 변함.

---

### Phase E2: Water / Ocean ↔ 씬 조명·IBL·안개 통합
> **목표**: 하드코딩된 물/바다 조명을 제거하고 실제 씬의 태양·하늘 IBL·안개와 완전히 통합하며 해안선 디테일을 높인다.

- **주요 수정 대상 파일**:
  - `Engine/Resources/Shader/hlsl/waterPS.hlsl`
  - `Engine/Resources/Shader/hlsl/oceanPS.hlsl`
  - `Engine/Resources/Shader/hlsl/wavePS.hlsl` (동일 하드코딩 여부 점검 후 함께 정리)
  - `Engine/Source/Render/Pipeline/Private/DeferredSceneRenderer.cpp` (Water/Ocean 패스에 DirectionalLight/Sky/Fog/IBL 바인딩 전달)
  - `Docs/Shader/BINDING_LAYOUT.md`
- **상세 구현 명세**:
  1. **씬 조명·반사 연동**:
     - `waterPS.hlsl:164-166`, `oceanPS.hlsl:150-157`의 고정 `sunDir`과 `skyReflection` 색상을 제거하고, 씬의 주 `DirectionalLight`(방향·색·강도)와 `PrefilteredEnvMap`(IBL) 또는 `SkyAtmosphere` 천정/지평선 색상을 바인딩해 사용.
  2. **반투명 수면 안개(Fog) 합성**:
     - `fog.hlsli`의 `CalculateFog(input.WorldPos, commonData.CameraPos)`를 Water/Ocean 최종 출력에 적용해 원거리 수면이 지형·수평선 안개에 자연스럽게 녹아들게 처리.
  3. **수면 디테일 보강 (선택 항목)**:
     - 얕은 수심(`verticalDepth < 2.5m`)에서 굴절된 바닥 컬러에 듀얼 스크롤 노이즈 기반 **Caustics(물결 빛 무늬)** 가산.
- **완료 기준 (DoD)**:
  - 노을·밤·짙은 안개 씬에서 바다와 호수가 대낮처럼 밝게 뜨지 않고 씬 조명·안개와 자연스럽게 어우러짐.

---

### Phase E3: 구름 그림자(Cloud Shadow) & 근거리 접지감(Contact Shadow)
> **목표**: 넓은 랜드스케이프에 구름 그늘의 명암 리듬을 부여하고, 풀·바위·작은 프롭의 바닥 접지감을 강화한다.

- **주요 수정 대상 파일**:
  - `Engine/Resources/Shader/hlsl/lightingPS.hlsl`
  - `Engine/Resources/Shader/hlsl/cloud.hlsli` (노이즈 샘플 헬퍼 공유)
  - `Engine/Source/Render/Cloud/Public/VolumetricCloudComponent.h` (`CastCloudShadows`, `CloudShadowStrength`, `CloudShadowScale` `ALLOW_MISSING` 추가)
  - `Engine/Source/Render/Pipeline/Private/DeferredSceneRenderer.cpp`
- **상세 구현 명세**:
  1. **Cloud Shadow**:
     - `VolumetricCloudComponent::CastCloudShadows`가 켜져 있을 때, `lightingPS.hlsl`에서 `worldPosition`을 태양 역방향으로 구름층 고도(`LayerBottomAltitude`)까지 투영한 XZ 좌표로 구름 Weather/Shape 노이즈를 1회 샘플링해 방향광 `shadowFactor`에 곱함.
     - 구름의 `WindDirection`/`WindSpeed` 오프셋을 동일하게 적용해 하늘 구름 이동과 지면 그림자 이동이 일치하도록 보장.
  2. **스크린 공간 Contact Shadow (선택 옵션)**:
     - 방향광 라이팅 시 4~8스텝 짧은 스크린 공간 깊이 레이마칭으로 근거리 미세 그림자를 보강해 풀 뿌리·돌멩이·발밑의 Peter-Panning 완화.
- **완료 기준 (DoD)**:
  - `CastCloudShadows` 토글 시 넓은 지형 위로 구름 그림자가 부드럽게 이동하며, 끄면 기존 라이팅 결과와 100% 동일.

**볼류메트릭 클라우드 인계 (2026-12-03)**

- Foliage 완료 후 Environment 재편의 E3에서 구름 세부 튜닝을 재검토한다. 현재 기준은 밀도와 가장자리 조정 `1284e4ea`, 원거리 샘플링 `77d3df7f`, 대기 산란의 구름 그림자 `3240ecad`, 윗면 높이 감쇠 `fc3c9ee5`다. 구현과 정적 확인을 마쳤으며 셰이더 빌드, 전후 화면, GPU 비용 비교는 남아 있다.
- 먼저 같은 Sponza 구도에서 정면광·역광의 윗면과 윤곽, 지평선 카메라 이동 시 무늬·깜빡임, 같은 해상도의 GPU 패스 시간을 확인한다. 화면 비교에서 문제가 남은 경우 가장자리 침식과 내부 산란을 조정한다.
- 지면 구름 그림자를 연결한 뒤 하늘 구름과 지면 그림자의 이동 방향과 속도를 비교한다. F3의 **Use Scene Wind**를 켜고 끄는 두 경우를 모두 확인한다. [구름 밀도와 원거리 추적 기준](EnvironmentLightingReference.md#45-volumetric-cloud-volumetriccloudcomponent)

---

### Phase E4: 전역 환경·날씨 통합 (Wetness · 다중 Local Fog Volume)
> **목표**: 비·안개·바람을 단일 환경 파라미터로 조율하고, 계곡·숲·동굴마다 국소 안개를 동시에 배치할 수 있게 한다.

- **주요 수정 대상 파일**:
  - `Engine/Source/Render/Atmosphere/Public/LocalFogVolumeComponent.h`
  - `Engine/Source/Render/PostProcess/Private/AtmosphereEffect.h` / `.cpp`
  - `Engine/Resources/Shader/hlsl/postProcessAtmospherePS.hlsl`
  - `Engine/Resources/Shader/hlsl/terrainPS.hlsl` / `gbufferPS.hlsl` (전역 Wetness 연동 시)
  - `Docs/AtmosphereAndLensEffectsPlan.md` (다중 볼륨 제한 갱신)
- **상세 구현 명세**:
  1. **다중 `LocalFogVolume` 확장**:
     - 현재 `AtmosphereEffect`의 "카메라에 가장 가까운 1개 볼륨" 제한을 **최대 8개 활성 볼륨 배열**로 확장(거리순 정렬·바운딩 구 컬링).
  2. **전역 표면 젖음(Global Wetness & Puddle)**:
     - 전역 `Wetness(0~1)` 파라미터에 따라 지형(`terrainPS.hlsl`) 및 일반 표면(`gbufferPS.hlsl`)의 `Albedo`를 약간 어둡게(다공성 흡수), `Roughness`를 낮추고, 평탄한 지형(`Normal.y > 0.95`)에 노이즈 기반 웅덩이 반사를 추가.
  3. **전역 바람 연동**:
     - F3의 `WindComponent`를 `VolumetricCloudComponent`와 `ParticleSystem`이 선택적으로 참조할 수 있도록 연결.
     - **파티클 바람·항력 정리(2026-12-03 확인, 이 단계로 보류)**:
       - 현재 동작: 이미터 `wind`는 힘이 아니라 공기 속도다. 입자 속도를 `drag × dt` 비율로 그 속도 쪽으로 당긴다(CPU `UpdateEffectComponent`, GPU `gpuParticleSpawnCS.hlsl`의 `Integrate`가 같은 식). 기본 `drag = 0.1`에서는 1초에 바람 속도의 약 10%만 따라가 거의 보이지 않는다. 인스펙터 이름(`PROP_WIND_FORCE`, "Wind Force")이 힘처럼 보여 실제 동작과 맞지 않는다.
       - 씬 바람: 이미터 옵션(예: `useSceneWind`)을 켜면 `WindComponent`의 방향 × 속도 × 세기(+ 돌풍)를 이미터 `wind`에 더한다. CPU와 GPU 경로가 같은 값을 쓴다(GPU는 `GpuParticleSpawnConstants::windStep`).
       - 결정할 것: 바람 모델 유지(공기 속도 + 항력) 또는 힘 모델 추가 여부, 표시 이름과 기본 `drag` 값 조정, 돌풍을 시간만으로 줄지 위치까지 쓸지, 기존 에셋 호환(값 변환 없이 동작 유지가 기본).
       - 완료 기준: 씬 바람 방향·세기를 바꾸면 풀·구름·파티클이 같은 방향으로 움직인다. `WindComponent`가 없거나 옵션이 꺼진 이펙트는 기존과 같다. GPU 시뮬레이션을 켜고 꺼도 흐르는 방향과 속도가 같다. [파티클 계획](MeshAndSplineParticlePlan.md#124-순서)
- **완료 기준 (DoD)**:
  - 씬에 2개 이상의 `LocalFogVolume`을 배치했을 때 동시에 렌더링되며, 기존 1개 볼륨 씬과 하위 호환 유지.

---

## 5. 추천 실행 순서 및 다중 에이전트 병렬 분배 매트릭스

### 5.1 체감 퀄리티 대비 비용 우선순위
1. **F1** (양면 노멀 + Subsurface + Dithered Fade) — 가장 즉각적인 Foliage 품질 개선
2. **E2** (Water/Ocean 씬 조명·IBL·안개 연동) — 하드코딩 제거로 환경 일체감 즉시 개선
3. **F2** (Grass Card 내장 메시 + 지형 노멀/색상 블렌딩) — 외부 에셋 없이 초원 제작 가능
4. **E1** (에디터 시간대 동기화 + Dynamic Sky IBL) — 시간대 변화의 완성도 확보
5. **F3** (전역 Wind + 풀 눕힘) — 동적 현장감 확보
6. **E3** (Cloud Shadow + Contact Shadow) — 광활한 지형 명암 리듬 및 접지감
7. **F4** (GPU Instancing/Culling + Tree LOD/Impostor) — 대규모 씬 성능 최적화
8. **E4** (다중 Local Fog + Wetness + 날씨 통합) — 시네마틱 날씨 연출

### 5.2 병렬 작업 가능 조합 (파일 충돌 방지 기준)
다른 에이전트(예: Orca Orchestration의 Codex 워커)로 병렬 분배할 때는 아래 그룹처럼 **수정 파일이 겹치지 않는 조합**으로 묶어 독립 워크트리에서 실행한다.

| 병렬 배치 | 워커 A | 워커 B | 충돌 여부 및 주의사항 |
|---|---|---|---|
| **Batch 1** | **F1** (`gbufferPS`, `MaterialInterface`, `ShaderGraphCompiler`) | **E2** (`waterPS`, `oceanPS`, `wavePS`, Water 패스 바인딩) | **충돌 없음** (`DeferredSceneRenderer.cpp` 내 Water 패스 vs Material 영역만 분리 주의) |
| **Batch 2** | **F2** (`TerrainUtility` Grass Card 메시, `TerrainEditor`) | **E1** (`SkyAtmosphere`, `IBLManager`) | **충돌 없음** (완전 독립 모듈) |
| **Batch 3** | **F3** (`WindComponent`, `foliageVS`, `shadowDepthMaskedVS`) | **E3** (`lightingPS` Cloud/Contact Shadow, `VolumetricCloudComponent`) | **낮은 충돌** (`DeferredSceneRenderer.cpp` CB 바인딩 영역만 병합 시 주의) |
| **Batch 4** | **F4** (`TerrainSystem` GPU Instancing, `GpuDriven`) | **E4** (`AtmosphereEffect`, `postProcessAtmospherePS`, `LocalFogVolume`) | **충돌 없음** (완전 독립 모듈) |

> **주의**: `F1`과 `F2`는 모두 `gbufferPS.hlsl` 및 `TerrainComponent.h`를 건드리므로 **반드시 F1 완료 후 F2를 진행**한다. `F3` 역시 `F2`의 정점 속성 규약(`UV.y`/`VertexColor.a`)에 의존하므로 `F2 → F3` 순서를 유지한다.

---

## 6. 작업 완료 후 사용자 검증 명령 템플릿

각 Phase를 완료한 에이전트는 빌드/테스트를 직접 실행하지 말고, 변경 내용·영향 파일·제약과 함께 아래 검증 명령을 사용자에게 안내한다.

```powershell
# 셰이더·로캘·에디터·클라이언트·단위 테스트 빌드 (예: x64-debug 프리셋 또는 build 디렉터리)
cmake --build build --target CompileShaders GenerateLocalization Editor Client TerrainDataCheck SceneArchiveCheck SceneReflectionCheck ShaderGraphCheck

# 관련 단위 테스트 실행
ctest --test-dir build -R "TerrainDataCheck|SceneArchiveCheck|SceneReflectionCheck|ShaderGraphCheck" --output-on-failure
```

- **실환경(Editor Scene View / PIE / Client) 공통 체크리스트**:
  - 기존 씬(`.bamscene`) 및 머티리얼(`.bammat.json`) 무손실 로드 (`ALLOW_MISSING` 확인).
  - 신규 기능이 기본값(`Off` / `DefaultLit`)일 때 기존 씬 화면에 회귀(Regression)가 없는지 확인.
  - 셰이더 컴파일 오류 및 DX12 Debug Layer 바인딩 경고 0건 확인.
