# BamEngine Foliage · Tree 및 환경 렌더링 고도화 계획 (Static Handoff Spec)

- **작성일**: 2026-12-03
- **기준 커밋**: `1284e4ea` (Terrain L0~L7 완료 및 Volumetric Cloud 클러스터 개선 반영 시점)
- **문서 상태**: F1~F4 코드 반영 · E1~E4 기본 구현 마감 · 품질 개선 및 실환경 검증 인계 · E5 재수립 대기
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
| **하늘 색 ↔ 환경광(IBL)** | `Docs/EnvironmentLightingReference.md` §2~3 | E1에서 편집 뷰포트의 태양 동기화와 선택형 DX12 동적 IBL을 연결했다. 실환경 확인이 남았다. |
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

## 4. Part B — 환경 퀄리티 전반 고도화 계획 (`E1` ~ `E5`)

### Phase E1: 대기·시간대(`TimeOfDay`) ↔ 환경광(IBL) 실시간 일체화
> **목표**: 에디터와 런타임 모두에서 `TimeOfDay` 변경 시 태양·하늘·환경광(IBL)이 실시간으로 일치하게 만든다.

**E1a 씬 환경 기준과 검증 씬 (코드 반영, 실환경 검증 대기)**

- 명시적 태양 역할을 우선 선택하고 기존 씬의 자동 선택을 유지한다. 달은 황혼부터 태양 반대 방향으로 약한 직접광을 제공한다.
- 조명 갱신 때 씬별로 계산한 태양 방향·색·강도를 하늘·IBL·플레어가 읽는다. 에디터의 Scene View와 Game View는 LateUpdate 이후에 제출한다. 검증 씬의 해수면은 월드 Y=0m로 잡았다.
- `Assets/Samples/EnvironmentLab`에 주간·황혼·야간 고정 카메라 씬과 해안 씬을 배치했다. 사용법과 현재 구현의 한계는 폴더의 README를 참고한다.

**E1b 대기와 천체 고도화 (작업 마무리, Aerial Perspective 실환경 검증 기록 보류)**

- 태양 고도 +4°~−16°의 공용 HDR 황혼광을 추가했다. 태양 쪽 지평선에 따뜻한 빛을 남기고 상공에 청보라색을 더한다. 구름은 같은 황혼 환경광과 태양·달 방향의 산란을 사용한다.

- 대기 투과율 LUT를 DX12 화면 하늘과 동적 IBL에 연결했다. Inspector의 대기 투과율 LUT 토글로 기존 4샘플 광원 경로와 비교한다. 시선 적분과 행성 차폐는 기존 경로를 사용한다.
- DX12 화면과 동적 IBL에 32×32 다중 산란 LUT를 연결했다. 대기 투과율을 켠 상태에서 다중 산란만 전환해 정오와 황혼의 하늘·금속 반사를 비교한다.
- DX12의 맑은 하늘에 192×64 Sky-View LUT를 연결했다. 지평선 위 대기 산란을 태양 기준 방위각과 고도각으로 저장한다. 구름이 활성인 화면과 고정 위치의 동적 IBL 캡처는 각자의 기존 적분을 사용한다.
- 달 시간 오프셋과 궤도 기울기, 위상·각반경·후광을 하늘 컴포넌트에 추가했다. 씬에서 계산한 방향을 화면·동적 IBL·구름·수면·동기화된 방향광이 공유한다. 원반·후광과 직접광 강도는 각각 조절한다.
- Aerial Perspective는 DX12에서 뷰별 거리 LUT로 불투명 지형과 물·파도·바다의 RGB 감쇠와 태양 산란을 합성한다. 기존 씬은 기본 Off다. 거리 비교 씬과 확인 절차를 남겼다. 사용자의 요청에 따라 E1b를 마무리하며, Aerial Perspective 화면과 GPU 비용은 확인 대기 상태로 기록한다.

**E1 기존 구현 기준 (실환경 검증 대기)**

- 태양 동기화와 씬별 조회를 코드에 반영했다. `LightSystem`의 Gameplay 업데이트에서 시간 진행을 처리하고, LateUpdate에서 대표 방향광의 유효 방향을 산출한다. 편집 중에는 수동 변경을 읽으며 원본 Transform 회전은 저장된 값을 유지한다.
- `ResolveSceneEnvironment`는 각 씬에서 활성 하늘·방향광·구름·바람·전역 안개를 찾는다. 대표 하늘의 IBL 맵과 포그 색 동기화도 공통 조회 결과를 사용한다. 독립 프리뷰는 자기 씬만 조회한다.
- 동적 IBL은 기본 Off다. DX12 씬에서 유효한 수동 큐브맵이 없을 때 공용 대기 산란을 톤매핑 전 64×64 HDR 큐브에 씬당 프레임당 한 면씩 캡처한다. 여섯 번째 면이 끝나면 16×16 확산광 큐브와 32×32 시작 크기의 반사 5밉을 계산해 함께 교체한다.
- 대기 캡처는 월드 원점의 지표 위 2m에서 야간 하늘, 달 원반과 후광, 활성 볼류메트릭 구름을 평가한다. 태양 각도 임계값, 대기 조명, 구름 설정이 바뀌면 다시 캡처한다. 움직이는 구름은 1초 간격으로 캡처를 시작하고 여섯 면에 같은 시각을 사용한다. 완료 전에는 기존 IBL 쌍 또는 Sky Light/하늘색 폴백을 사용한다. Editor·PIE·Client 화면과 DX12 GPU 비용은 사용자 검증 대기 중이다.

- **주요 수정 대상 파일**:
  - `Engine/Source/Render/Atmosphere/Public/SkyAtmosphereComponent.h`
  - `Engine/Source/Render/Atmosphere/` (`ResolveSceneEnvironment`) 및 `LightSystem` (시간 진행·태양 동기화)
  - `Engine/Source/Render/IBL/Public/IBLManager.h` / `Private/IBLManager.cpp`
  - `Engine/Source/Render/Pipeline/Private/DeferredSceneRenderer.cpp`
  - `Docs/EnvironmentLightingReference.md` (갱신)
- **상세 구현 명세**:
  1. **에디터 편집 뷰포트 실시간 동기화**:
     - `SkyAtmosphereComponent::AutoSyncDirectionalLight`가 게임 모듈 Gameplay 단계뿐 아니라 에디터 편집 상태에서도 동작하도록 태양 방향 계산을 단일 함수로 통합.
  2. **Dynamic Sky IBL Capture**:
     - `SkyAtmosphereComponent`에 `EnableDynamicSkyIBL`(`bool`, `ALLOW_MISSING`, 기본 `false`로 기존 정적 IBL 씬 보존) 및 `DynamicIBLUpdateThresholdDeg` 추가.
     - 태양 각도가 임계값 이상 변하거나 첫 사용 시 공용 하늘 대기 산란을 6프레임에 걸쳐 캡처하고, 마지막 프레임에 Irradiance와 Prefiltered 맵을 갱신.
     - 대표 하늘에 유효한 수동 `IrradianceMap`·`PrefilteredMap`이 모두 없고 `EnableDynamicSkyIBL == true`일 때 자동 연결.
- **완료 기준 (DoD)**:
  - 에디터에서 `TimeOfDay` 슬라이더를 정오→노을→밤으로 움직이면 태양 방향, 하늘 색, 지형·오브젝트의 환경광(IBL) 색감이 실시간으로 함께 변함.

---

### Phase E2: Water / Ocean ↔ 씬 조명·IBL·안개 통합

**기본 연결 및 얕은 물 빛무늬 반영 · 실환경 검증 대기**

- 물·바다·파도에서 같은 씬의 태양과 달 직접광, DX12 정반사 IBL, 전역 안개를 읽는다. 씬 색 복사본이 이미 받은 안개를 고려해 반사·깊은 물·거품 비중에 따라 수면 안개를 합성한다.
- 일반 반투명과 OIT 누적 패스에 같은 입력을 전달하고, 다층 굴절로 패스를 다시 열 때 입력을 복원한다. DX12에서 큐브맵이 준비되기 전에는 씬 하늘색을 사용한다.
- `EnvironmentWater`에서 0.65m와 3.2m 수심을 같은 물 재질로 비교한다. 일반 반투명과 OIT에서 하늘·가림 물체가 바닥으로 섞이지 않는지 확인한다. `EnvironmentCoast`에서는 낮·황혼·밤과 전역 안개를 비교한다. 파도 변위·부력 후속 작업은 E5에 둔다.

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
     - `fog.hlsli`의 공통 안개 적분을 수면에서 사용한다. 씬 색 굴절을 많이 유지하는 얕은 영역의 안개 합성 비중을 줄인다.
  3. **얕은 바닥의 물결 빛무늬**
     - 굴절된 위치의 G-Buffer 텍셀로 바닥을 확인한다. 수직 수심 2.5m 미만에 월드 좌표 기반 애니메이션을 합성하고, 태양 직접광·고도 및 카메라 거리에 따라 감쇠한다.
#### E2 수면 품질 이슈와 포트폴리오 장면

- 증거는 기록 영상 `20261204-0857-22.1732975.mp4`다. 원경 수면은 촘촘한 줄무늬가 반짝이고 전경은 반복적인 무늬가 드러난다. 사각형으로 잘린 수면 경계에서는 물의 두께와 해안 경사가 읽히지 않는다.
- 미세 법선·거품·바닥 빛무늬의 화면 공간 감쇠와 비교 마스크를 반영했다. 사용자 확인 결과 노이즈가 여전히 보여 원인 분리와 추가 수정은 후속으로 미뤘다.
- Environment Lab의 `EnvironmentCoastalDiorama`는 윗면과 절개면을 닫힌 수체 메시 하나로 구성했다. 한 재질에서 물 내부 거리에 따른 감쇠와 넓은 반사를 계산하고, 수중 카메라에는 DX12 수중 볼륨으로 색 감쇠를 적용한다. 모래사장은 수면 아래로 이어지는 경사면을 두고, 수면 윗면의 파도와 반사가 측면의 물 높이에 이어지게 한다. 단면에서는 얕은 쪽의 모래·바위가 보이고 깊은 쪽으로 갈수록 투과광이 줄어들어야 한다. 거품은 해안선과 파도 마루에 집중한다.
- 3/4 시점에서는 닫힌 물 경계, 파도 근경에서는 큰 마루와 골, 수중 시점에서는 먼 바닥의 대비 감쇠와 수면 아랫면을 확인한다. 일반 바다에서는 픽셀 파도 법선 적용 후 각진 하이라이트가 줄고 긴 반사 띠가 남았다. 후속 비교에서는 같은 파도 위상에서 낮은 강도의 월드 좌표 잔물결 노멀을 섞는다. 방향·스케일을 다르게 두고 픽셀 범위와 거리에 따라 감쇠해 줄무늬가 완화되는지, 카메라 이동 중 비늘무늬나 깜빡임이 생기는지 본다.
- 단면 구도와 수중 부피는 [Ocean Shader Lab](https://github.com/muratumutlu/ocean-shader-lab), 수면 반사·해안 거품·젖은 모래의 단계별 합성은 [Jamie Marland의 물 표현 작업기](https://jamesmarland.co.uk/portfolio/stylised-ocean-shader/water-details/)를 참고한다. BamEngine 씬의 지형과 구도는 독자적으로 구성한다.

- **완료 기준 (DoD)**
  - 노을·밤·짙은 안개 씬에서 바다와 호수가 씬 조명·안개와 자연스럽게 어우러진다.
  - 해안선, 수면 위 파도, 단면의 얕은 물과 깊은 물이 한 프레임에서 구분된다. 중거리 카메라 이동에서 미세 디테일이 모아레로 보이지 않는다.

---

### Phase E3: 구름 그림자(Cloud Shadow) & 근거리 접지감(Contact Shadow)

**지면 구름 그림자 코드 반영 · 실환경 검증 대기**
> **목표**: 넓은 랜드스케이프에 구름 그늘의 명암 리듬을 부여하고, 풀·바위·작은 프롭의 바닥 접지감을 강화한다.

- **주요 수정 대상 파일**:
  - `Engine/Resources/Shader/hlsl/lightingPS.hlsl`
  - `Engine/Resources/Shader/hlsl/cloud.hlsli` (노이즈 샘플 헬퍼 공유)
  - `Engine/Source/Render/Cloud/Public/VolumetricCloudComponent.h` (`CastCloudShadows`, `CloudShadowStrength`, `CloudShadowScale` `ALLOW_MISSING` 추가)
  - `Engine/Source/Render/Pipeline/Private/DeferredSceneRenderer.cpp`
- **상세 구현 명세**:
  1. **Cloud Shadow**:
     - `CastCloudShadows`를 켜면 태양을 향해 구름층 구간을 구하고, 구간의 30% 지점에서 하늘과 같은 밀도 함수를 한 번 평가한다. 기존 3D Shape와 Weather 텍스처를 사용하며 디테일 침식 샘플은 생략한다.
     - 수광 표면의 지연 조명에서 씬 태양으로 지정된 광원의 직접광에만 투과율을 곱한다. 태양의 픽셀별 방향 비교는 광원 버퍼의 인덱스로 대체했다. 낮은 태양 고도 약 4도 구간에서 그림자를 서서히 줄인다.
     - `CloudShadowStrength`는 감쇠 혼합량, `CloudShadowScale`은 광학 경로 길이 배율이다. 하늘과 그림자는 같은 `GetCloudWindOffset`을 사용한다. 기존 씬과 구름 텍스처 준비 전에는 그림자 경로를 끈다.
  2. **스크린 공간 Contact Shadow (선택 옵션)**:
     - 현재 작업본에는 방향광용 16스텝·12cm 스크린 공간 접촉 그림자가 이미 있다. 별도 중복 경로를 추가하지 않고 구름 그림자를 함께 켜서 풀 뿌리와 돌멩이의 접지감을 확인한다.
- **완료 기준 (DoD)**:
  - 같은 카메라·노출에서 `CastCloudShadows`를 끄면 구름 그림자에 의한 감쇠가 없고, 켜면 넓은 지형 위로 그늘이 부드럽게 이동한다. 같은 방향의 보조 방향광, 점광원, IBL에는 구름 그림자에 의한 감쇠가 없어야 한다.
  - `Use Scene Wind` 전환과 바람 방향 변경, 태양 고도 0~4도에서의 페이드, 활성 구름 컴포넌트가 없는 씬, `LightingPass`의 GPU 시간을 비교한다.

**볼류메트릭 클라우드 인계 (2026-12-03)**

- Foliage 완료 후 Environment 재편의 E3에서 구름 세부 튜닝을 재검토한다. 현재 기준은 밀도와 가장자리 조정 `1284e4ea`, 원거리 샘플링 `77d3df7f`, 대기 산란의 구름 그림자 `3240ecad`, 윗면 높이 감쇠 `fc3c9ee5`다. 구현과 정적 확인을 마쳤으며 셰이더 빌드, 전후 화면, GPU 비용 비교는 남아 있다.
- 먼저 같은 Sponza 구도에서 정면광·역광의 윗면과 윤곽, 지평선 카메라 이동 시 무늬·깜빡임, 같은 해상도의 GPU 패스 시간을 확인한다. 화면 비교에서 문제가 남은 경우 가장자리 침식과 내부 산란을 조정한다.
- 지면 구름 그림자를 연결한 뒤 하늘 구름과 지면 그림자의 이동 방향과 속도를 비교한다. F3의 **Use Scene Wind**를 켜고 끄는 두 경우를 모두 확인한다. [구름 밀도와 원거리 추적 기준](EnvironmentLightingReference.md#45-volumetric-cloud-volumetriccloudcomponent)

**E3 후속 품질 과제 — 구름과 지면 그림자의 입자감 (2026-12-04)**

- 사용자 확인에서 지면 그림자 효과는 보였으나 구름 본체와 지면 그림자 모두 거친 노이즈와 크레파스·파스텔 같은 질감이 보여 눈이 피로하다고 보고했다. 현재 구름은 3D 밀도 텍스처를 레이마칭하고 지면 그림자는 밀도를 한 지점에서 평가한다. 이 관찰만으로 볼륨 표현 방식과 샘플링·조명 중 어느 쪽이 주원인인지 판단할 수 없다.
- 카메라·노출·태양·해상도를 고정하고 구름 본체와 평평한 지면 그림자를 따로 촬영한다. 바람을 끈 정지 화면, 바람을 켠 화면, 카메라를 옮기는 화면을 비교한다. 구름은 Shape와 Detail 침식, 레이마칭 샘플 간격과 지터, 산란·노출을 한 항목씩 변경한다. 지면 그림자는 구름의 저주파 밀도나 작은 면적 필터를 먼저 비교하고, 필요할 때 저해상도 그림자 맵과 시간 누적을 검토한다.
- 구름 덩어리와 그림자 윤곽이 유지되면서 정지 시 입자감, 이동 시 반짝임·잔상이 줄어드는지 확인한다. 같은 설정에서 구름 패스와 `LightingPass`의 GPU 시간을 함께 기록한다. 별도 복셀 볼륨 방식은 이 비교 결과를 바탕으로 검토한다.
- 첫 비교 씬 `EnvironmentCloudErosionReference`와 `EnvironmentCloudErosionOff`는 카메라·태양·노출·구름 분포를 맞추고 `DetailErosionStrength`만 1과 0으로 나눈다. 바람과 형태 변화를 멈춘 상태로 구름 본체를 확인한다. 지면 그림자, 레이마칭 간격과 지터 비교는 후속 단계다.
- 시각 참조는 펄어비스의 게임 **Crimson Desert**다. 펄어비스는 하늘의 볼류메트릭 구름과 대기 산란 연동, 캐릭터 움직임에 반응하는 유체 안개와 Froxel Raymarching을 공개했다. E3의 하늘 비교는 큰 봉우리와 골, 역광에서 읽히는 부피를 목표로 한다. 근경에서 말려 올라가거나 움직임에 갈라지는 연기·안개는 월드 공간 밀도와 유체 흐름을 평가하는 후속 작업으로 둔다. [펄어비스 GDC 기술 공개](https://www.pearlabyss.com/ja-JP/Board/Detail?_boardNo=14839) · [붉은사막 개발자 영상](https://www.youtube.com/watch?v=WEBAgTozBEU&t=35s)

**E3 보류 — 낮은 태양 고도에서의 가로 띠와 층 분리**

- `EnvironmentCloudCumulusStudy`에서 사용자 확인 기준으로 불투명도(진단 1)에는 가로 띠가 없었고, 태양광 투과율(2)에서 가장 뚜렷했으며 직선 128샘플 기준(3)에도 일부 남았다. 시선 샘플을 늘린 후 외곽 노이즈는 줄었으나 저각도 투과율 캡처에는 구름 내부의 가로 띠가 남았다. 구름 자체 그림자 경로의 잔여 문제로 보류한다.
- 재개 시 같은 카메라·태양·노출에서 투과율 3과 4를 다시 확보하고, 광원 공간의 광학 깊이와 지구 차폐를 따로 확인한다. 원거리 투과율 캐시나 필터링을 검토할 때는 128샘플 기준 화면과 비교하고, 가로 띠·실루엣·움직임·GPU 비용을 따로 기록한다. 원뿔 샘플이나 캐시가 가로 띠를 제거하는지는 미확인이다.
- 후속 사용자 제보에서 태양 고도가 낮을 때 구름이 층층이 분리되어 보였다. 가로 띠와 같은 원인인지는 미확인이다. 재개 시 카메라·노출을 고정하고 태양 고도만 바꿔 일반 화면, 불투명도(1), 태양광 투과율(2)에서 층 경계가 각각 보이는지 확인한다.

---

### Phase E4: 전역 환경·날씨 통합 (Wetness · 다중 Local Fog Volume)

**파티클 씬 바람·수동 표면 젖음·지형 웅덩이·날씨 전환 코드 반영**

**E4 남은 범위** — 씬 전체 강우와 월드 박스 강우를 뷰에서 검증하고, 바이옴 경계·강우 노출·국소 젖음을 연결한다. `WeatherRain`은 배치한 구역에서 빗줄기 모양과 방출을 확인하는 샘플이다.

전역·국소 강우의 첫 시각 비교는 `EnvironmentRainStudy`에서 한다. 같은 카메라로 월드 박스만 켠 상태와 전역 빗줄기를 추가한 상태를 비교하고, 강도가 0인 박스에서 빗줄기가 억제되는지 본다.

씬 날씨와 강우 볼륨의 강우 강도는 0~16으로 편집한다. 1은 기본 강우이며 그보다 높이면 빗줄기 후보 수와 충돌 이미터의 방출량이 늘어난다. 충돌 이미터의 입자 상한과 젖음 값의 범위 0~1은 유지한다.
> **목표**: 비·안개·바람을 단일 환경 파라미터로 조율하고, 계곡·숲·동굴마다 국소 안개를 동시에 배치할 수 있게 한다.

- **주요 수정 대상 파일**:
  - `Engine/Source/Render/Atmosphere/Public/LocalFogVolumeComponent.h`
  - `Engine/Source/Render/PostProcess/Private/AtmosphereEffect.h` / `.cpp`
  - `Engine/Resources/Shader/hlsl/postProcessAtmospherePS.hlsl`
  - `Engine/Source/Render/Atmosphere/Public/SurfaceWetnessComponent.h`
  - `Engine/Resources/Shader/hlsl/terrainPS.hlsl` / `gbufferPS.hlsl` / `surfaceWetness.hlsli` / `terrainPuddles.hlsli`
  - `Docs/AtmosphereAndLensEffectsPlan.md` (다중 볼륨 제한 갱신)
- **상세 구현 명세**:
  1. **다중 `LocalFogVolume` 확장**:
     - `AtmosphereEffect`는 최대 8개 활성 볼륨을 카메라와 독립적으로 선택한다. 각 광선의 교차 구간을 깊이로 제한하고, 겹치는 볼륨의 밀도를 함께 적분한다. 8개를 넘는 씬의 공간 컬링은 후속 과제다.
  2. **전역 표면 젖음(Global Wetness & Puddle)**:
     - 씬에 `Surface Wetness` 컴포넌트 하나를 추가한다. 씬 환경이 첫 활성 컴포넌트의 `Wetness`를 0~1로 제한해 뷰에 전달한다. 컴포넌트가 없거나 비활성인 씬과 독립 미리보기의 값은 0이다.
     - 기본 지형과 불투명·마스크 메시가 공통 셰이더 함수로 G-Buffer의 알베도와 거칠기를 낮춘다. 금속도에 따라 효과를 줄인다. 셰이더 그래프의 지형·G-Buffer 경로도 동일하게 생성하며, 이미 빌드된 그래프 셰이더는 Material Editor에서 다시 컴파일한 뒤 저장해야 한다.
     - 수동 표면 젖음의 씬 전체 적용은 사용자가 확인했다. `0`과 컴포넌트 비활성 상태에서는 기존 표면에 돌아가야 한다.
     - 지형 웅덩이는 젖음 값이 0.55를 넘으면, 완만하면서 약 2m 떨어진 네 지점이 현재 지점보다 높은 곳에 점진적으로 나타난다. 기존 높이맵으로 상대 높이를 비교하고, 호환되는 이웃 타일의 높이도 같은 좌표계에서 읽는다. 호환 이웃이 없는 타일 끝에서는 효과를 서서히 줄인다.
     - 웅덩이 마스크는 알베도, 거칠기, 반사에 사용하는 법선을 조절한다. 평면 메시나 별도 물 반사 패스 없이 기존 지형 조명과 IBL을 사용한다. 넓은 평면이나 굽은 배수로를 채우는 계산은 후속 과제다. 습도가 낮은 씬은 기존 표면 젖음만 적용한다.
     - 사용자 확인에서 웅덩이가 보였다. 물 가장자리와 반사의 세부 질감 개선은 후속 품질 과제로 남긴다.
  3. **전역 바람 연동**:
     - F3의 `WindComponent`를 `VolumetricCloudComponent`와 `ParticleSystem`이 선택적으로 참조할 수 있도록 연결.
     - 단일 이미터와 파티클 이펙트의 `useSceneWind`를 켜면 정규화한 씬 바람 방향 × 속도 × 세기를 이미터 공기 속도에 더한다. CPU와 GPU는 같은 값을 월드 또는 로컬 시뮬레이션 공간으로 변환한다. GPU 컬링 경계는 최근 두 입자 수명 구간의 바람 최대치를 반영한다.
     - 인스펙터의 기존 `Wind Force` 표기는 `Air Velocity (m/s)`로 바꾸었다. 기존 항력 적분과 기본 `drag = 0.1`을 유지하고, 이전 씬·에셋에서 새 옵션은 꺼진다. 돌풍·난류 연동은 날씨 전환과 함께 검토한다.
     - 완료 기준은 CPU/GPU와 회전한 로컬 이미터에서 풍향을 바꿨을 때 입자가 같은 월드 방향으로 이동하는 것이다. 씬 바람이 없거나 옵션이 꺼지면 이전 동작과 같고, 강풍을 끈 직후 프러스텀 근처의 기존 입자가 갑자기 사라지지 않아야 한다. [파티클 계획](../VFX/MeshAndSplineParticlePlan.md#124-순서)
  4. **씬 날씨 전환과 강우 (기본 전환 코드 반영)**:
     - `Scene Weather`에서 맑음 → 흐림 → 비 → 갬을 선택한다. `Weather Transition (s)`가 새 목표까지 섞이는 시간을 정한다. 전환 도중 다른 날씨를 선택하면 현재 화면 값에서 시작한다. 첫 씬 상태에서는 저장된 날씨를 즉시 표시한다. 날씨 상태는 씬마다 프레임 업데이트에서 한 번만 갱신하며, 에디터에서는 Realtime 뷰포트 또는 PIE에서 전환과 건조가 진행된다.
     - 기존 볼류메트릭 구름의 구름량과 밀도, 씬 태양 직접광과 하늘 조명, `FogComponent`의 안개 밀도 또는 선형 거리를 상태에 맞춰 조정한다. 수동 젖음은 하한으로 유지한다. 날씨 젖음은 최대 강우에서 약 8초에 차오르고, 강우가 끝나면 최대 약 24초에 마른다. 첫 구현의 날씨 젖음은 씬 전체에 적용한다.
     - **씬 전체 강우** — `Scene Weather`의 `Render Scene Rain`을 켜면 씬 날씨의 강우가 빗줄기를 구동한다. 뷰 주변의 월드 셀에서 빗줄기를 CPU로 생성하고 최대 22m에서 서서히 줄인다. 진행 방향에는 씬 바람을 반영한다. 같은 월드 셀은 다른 카메라에서도 같은 위치·시간으로 평가하고, 일반 반투명 스프라이트 배치와 씬 깊이를 사용한다. 기존 배치형 `WeatherRain`을 지원하기 위해 새 옵션의 기본값은 꺼짐이다. 넓은 범위의 GPU 강우는 계측 후 검토한다.
     - **바이옴·국소 강우** — `Rain Volume`의 월드 위치가 축 정렬 상자의 중심이고, 반쪽 크기와 강도를 편집한다. 전역 강우를 끈 상태에서도 독립적으로 내릴 수 있다. 볼륨 내부는 씬 기본값보다 볼륨 강도가 우선하며, 겹치는 볼륨은 강도가 가장 높은 하나를 사용한다. 강도 0인 볼륨으로 해당 영역의 빗줄기를 끌 수 있다. 카메라 이동은 볼륨 위치나 경계에 관여하지 않는다. 숲·해안 등 바이옴별 강도는 추후 런타임에서 월드 위치로 조회하는 마스크로 연결한다. 지형 자동 스플랫의 재질 가중치와 별도로 강우에 사용할 영역 정보를 정한다.
     - **평면 바닥 충돌 수분 비교** — 날씨 엔티티 중심에 64×64 수분 격자를 둔다. 충돌 젖음이 켜지고 영역 폭이 양수이면 실제 CPU 강우 충돌점을 격자에 누적한다. 인접 네 셀로 확산하고 수분은 반감기 30초로 감쇠한다. 폭 8m의 비교 씬에 기존 RainImpact 이미터와 바닥 콜라이더를 배치했다. 지붕에 맞은 입자는 지붕에서 종료되고 바닥으로 투영되지 않는다. 확산으로 지붕 가장자리 아래로 수분이 이동할 수 있다. 폭을 키우면 셀 해상도가 낮아지며, 넓은 영역은 타일 수분 텍스처 전환이 후속이다.
     - **강우에 따른 젖음과 건조** — 수동 전역 `Wetness`는 기본값으로 사용한다. 강우에 의한 누적량은 지붕·실내 차폐 등 표면의 강우 노출도를 반영하고, 비가 멈추면 남은 수분을 시간에 따라 줄인다. 눈에 보이는 빗줄기와 표면이 얼마나 젖는지는 나누어 갱신한다. 대량의 시각용 GPU 빗줄기는 입자마다 CPU 충돌 이벤트를 보내는 대신 이 노출도 경로를 사용한다.
     - **물방울 충돌 자국** — `EnvironmentRainImpactStudy`에서 씬 강우를 사용하는 CPU 물방울을 물리 레이캐스트로 정적 메시·지형에 충돌시킨다. 전역 및 국소 강우 강도를 충돌 직전에 조회하고, 강도 0인 구역에서는 자국이 생기지 않는다. 씬별로 최대 24개까지 보관하며 가까운 충돌과 겹치는 자국은 젖음을 누적한다. 마지막 충돌 후 1.5초 동안 유지하고 최대 12초 동안 감쇠한다. 옵션을 켠 씬은 수동 전역 젖음과 충돌 젖음 중 큰 값을 쓰며, 날씨의 일괄 젖음은 생략한다. 넓은 표면 노출도와 파도·물보라는 후속 시점에 검토한다.
     - **움직이는 캐릭터의 젖음** — 스킨드 서브메시 엔티티에 `SurfaceWetnessReceiver`를 붙인다. 부위별 노출 지점에서 전역·국소 강우를 조회하고 위쪽 콜라이더로 차폐를 확인한다. 림이나 옷감 단위로 두 수분 상태를 적분하며 아트 마스크가 필요하면 정점 알파를 사용한다. 천은 흡수 수분에 따라 알베도가 짙어지며, 코팅 가죽은 UV에 고정된 작은 저거칠기 반사점으로 표면수를 표현한다. 가죽의 기존 법선을 유지하며 샘플의 피부·머리카락은 가죽 반응에서 제외한다. 후속 단계의 UV 수분 맵은 충돌 위치의 흡수·확산과 방울 이동을 기록한다. 정적 환경의 넓은 면적 누적은 월드 공간 젖음 맵에서 검토한다.
- **완료 기준 (DoD)**:
  - 씬에 2개 이상의 `LocalFogVolume`을 배치했을 때 동시에 렌더링되며, 기존 1개 볼륨 씬과 하위 호환 유지.
  - 같은 카메라에서 젖음 `0 → 0.5 → 1 → 0`을 비교한다. 얕은 오목 지형에서만 웅덩이가 나타나며, 평지·경사·구멍에서는 생기지 않아야 한다. 호환되는 지형 타일 경계에 걸친 웅덩이를 여러 구도에서 확인한다.
  - 전역 강우에서 카메라를 옮겨도 실외 시야 전체에 비가 이어져야 한다. 두 바이옴의 경계를 오가며 강우 영역과 젖음이 월드 위치에 남는지 확인한다. 전역 강우와 구역 강우를 겹쳤을 때 동일 위치의 방출량이 중복되지 않아야 한다.
  - 현재 빗줄기 경로 검증은 `WeatherRain` 배치형 이펙트를 끄고 진행한다. `Scene Weather`에서 `Render Scene Rain`을 켜고 `Rain`을 선택한 다음 Scene View와 Game View의 카메라를 따로 움직인다. 이후 전역 옵션을 끄고 서로 다른 강도의 `Rain Volume` 두 개를 겹쳐, 박스 밖과 겹친 구역을 확인한다.
  - 강우 0 상태에서 볼륨 안에서만 비가 내리고, 볼륨 안팎과 지붕 아래를 오가는 동안 실외로 노출된 표면만 강우로 젖는다. 별도의 충돌 물방울은 닿은 지점에만 자국을 남긴다. 비가 멈추면 표면이 점진적으로 건조된다. 두 뷰에서 같은 씬을 열어 강우 누적이 뷰 수만큼 중복되지 않는지 확인하고, 약한 비와 폭우의 CPU·GPU 시간을 각각 기록한다.

---

### Phase E5: 파도·연안·부력 (후순위 → [TerrainWaterPlan.md](TerrainWaterPlan.md) W3 연계)

- 기존 거스트너 파도에서 잔물결·바람파·너울을 분리하고, 넓은 외해에서 추가 파장 대역이 필요할 때 FFT를 비교한다. 수역 공통 데이터(`WaterQuery`), River 스플라인 배치·흐름, 부력(`WaterSurfaceCheck`) 및 파도 물보라의 국소 젖음은 [TerrainWaterPlan.md](TerrainWaterPlan.md)의 `W1`·`W3` 단계와 함께 재수립해 진행한다.

## 5. 개정 실행 순서

1. **E1a** 씬 환경의 기준을 고정하고 검증 씬에서 Editor·PIE·Windows Client를 비교한다.
2. **E2 기본 연결** 물·바다·파도에 씬 태양·달, IBL, 안개를 연결한다. 수위, 파도 변위, 물리 동작은 기존 기준으로 비교한다.
3. **E1b·E3** 대기 LUT와 구름의 태양·달 조명을 연결한다. 구름 이동과 지면 구름 그림자, IBL이 같은 바람 이동량을 사용하도록 한다.
4. **E4** 수동 표면 젖음·지형 웅덩이 → 전역 날씨 전환·배치형 강우 → 씬 전체 강우·국소 강우 볼륨 → 바이옴 강우·강우 노출 → 물방울 충돌 자국 순서로 진행한다. 맑음 → 흐림 → 비 → 갬 전환, 고도 대응과 다중 국소 안개를 대표 환경 씬에서 함께 확인한다.
5. **E5** 추가 파장 대역·연안 표현·부력은 콘텐츠 요구와 측정을 근거로 진행한다.

F1~F4는 기존 식생 구현과 검증 기록을 따른다. E1과 E2에서 렌더러나 바인딩 계약이 겹치면 순차 적용한다.

## 6. E1~E4 기본 구현 마감과 품질 작업 인계

기본 구현 기준은 `3c442a30`이다. 아래에서 사용자 관찰과 아직 비교가 필요한 조건을 구분한다. 셰이더 빌드, CTest와 Editor·PIE·Windows Client 전 경로 비교는 별도로 기록해야 한다.

| 단계 | 구현한 범위 | 사용자 확인과 남은 검증 |
| --- | --- | --- |
| E1a·E1b | 씬 환경 조회, 태양·달 역할과 일몰 감쇠, HDR 황혼·야간 하늘·구름, 동적 IBL, 대기 투과율·다중 산란·Sky-View·Aerial Perspective LUT, 달 궤도·위상·원반·후광 | 사용자는 하늘색이 반영된 IBL 결과에 만족했고 후속 LUT 화면이 의도대로 작동한다고 확인했다. 구름 포함 HDR 캡처의 설정 조합, Aerial Perspective 거리별 화면, 달의 반사·산란 기여와 GPU 비용은 별도 기록이 필요하다. |
| E2 | 수면의 태양·달·IBL·안개 연동, 얕은 바닥 빛무늬, 일반 바다와 파도 반사 조정, 닫힌 해안 디오라마 수체와 수중 카메라 | 시간대에 따른 물결 빛무늬와 디오라마 윗면·옆면 연결을 사용자 확인했다. 수면 노이즈와 하이라이트의 삼각형·육각형 패턴은 남았다. 일반 바다에서 메시 간격만 바꿔 원인을 분리하고, 원거리 디테일·반사·OIT 및 수면 통과 화면을 비교한다. |
| E3 | 씬 태양 직접광에 지면 구름 그림자 합성, 하늘과 같은 바람 및 기존 접촉 그림자 활용 | 구름 그림자 자체는 사용자가 확인했다. 구름 본체와 지면 그림자에 거친 입자감과 파스텔 같은 색 질감이 남았다. 고정 노출에서 하늘 밀도·침식·광산란과 지면 그림자의 단일 밀도 샘플을 따로 비교한다. |
| E4 | 다중 월드 국소 안개, CPU/GPU 파티클 씬 바람, 수동 전역 젖음, 지형 웅덩이, 맑음·흐림·비·갬 전환, 날씨 연동 이미터, 씬 전체 및 박스 강우의 기본 렌더링 | 사용자는 국소 안개와 태양 수정이 작동한다고 답했고, 씬 전체 젖음 및 웅덩이 표시를 확인했다. 웅덩이 가장자리·반사 디테일, 빗줄기 밀도, 두 뷰와 볼륨 경계 화면, 박스가 겹친 경우, 파티클과 날씨 전환 비용은 비교가 필요하다. 바이옴·지붕 차폐·국소 젖음은 후속 구현이다. |
| E5 | 파도·연안·부력 및 Ocean·River·Water 재수립 항목 유지 | 환경 기반이 안정된 뒤 수역 공통 데이터, Ocean 메시 밀도·LOD·해안선, River 배치·흐름, 부력 검증 순서를 다시 정한다. 파도 물보라의 국소 젖음도 이 단계에 연결한다. |

### 품질 작업 시작 기준

1. 동일 카메라·시간대·노출·해상도를 기본으로 변경 전후 화면을 저장한다. 구름과 그림자에서 정지 입자감과 이동 시 깜빡임을 나눠 기록하고 `DynamicSkyIBL`, `LightingPass`, 구름 패스의 GPU 시간을 비교한다.
2. `EnvironmentCoast`에서 동일한 파도·태양 설정으로 정점 간격을 비교한다. `EnvironmentCoastalDiorama`의 외부·단면·수중 시점을 분리해 수체 접합, 흡수색, 카메라 진입 전환을 확인한다. 파장 대역과 새 Ocean·River 구조는 이 결과와 E5 재계획에 따라 정한다.
3. `EnvironmentCoast`에서 웅덩이 경계와 반사를 확인하고, 씬 전체 강우와 겹친 `Rain Volume`을 두 뷰에서 비교한다. 비의 시각 밀도, CPU 방출 및 스프라이트 제출 비용을 기록한 뒤 노출도·국소 젖음과 바이옴을 검토한다.

예제 씬·마테리얼은 로컬 `Assets/Samples/EnvironmentLab`, 강우 파티클은 `Assets/Effect/WeatherRain.bameffect.json`에 있다. 해안 씬은 로컬 Foliage Lab 자산을 재사용한다. 이 예제는 프로젝트 `Assets`의 Git 제외 정책을 따르므로 새 체크아웃에서 재현할 때는 해당 프로젝트 자산이 필요하다.

## 7. 작업 완료 후 사용자 검증 명령 템플릿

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

- 2026-12-05 충돌 누적 후속 — 평균 강우에 의한 격자 전체 증가를 제거하고 실제 충돌점 주변에 수분을 누적한다. CPU 64×64 격자와 네 이웃 확산을 사용하며 건조는 유지한다. 같은 위치의 반복 충돌, 원거리 건조 유지, 이웃 확산, 건조 검사 코드를 갱신했다. 빌드·CTest·화면·GPU/CPU 비용은 미확인이다. 비교 씬과 에셋은 로컬 Git 무시 대상이다.


### E4 후속 표현과 현재 종료 지점 (2026-12-05)

사용자가 바닥 자국의 누적·연결을 확인했다. 약한 강우에서 옅은 자국이 급히 사라지는 문제는 고정량 건조를 반감기 30초의 지수 감쇠로 바꿨다. 최종 변경은 빌드·화면 미검증이다. 이번 젖음 작업은 사용자 요청으로 여기서 종료하며 다음 작업은 동적 IBL 갱신이다.

- 스킨드 메시에서 젖어드는 표현이 보이지 않는다는 사용자 관찰을 추적한다. 부위별 수분 전달과 재질 반응, 충돌 위치 기반 천의 확산·가죽의 표면수 표현이 후속이다.
- 물방울이 수면에 새로 충돌할 때 발생하는 원형 파동의 확산·감쇠·중첩과 물튀김 입자 효과를 후속으로 구현한다.
- 상세 확인 항목은 [품질 인계](../../Testing/EnvironmentQualityHandoff.md)의 마지막 절을 따른다.


### 2026-12-05 동적 IBL 시간 보간

- 새 캡처의 여섯 면과 필터가 완성되면 현재 표시 중인 IBL에서 목표 IBL로 0.35초 동안 전환한다. 전환 중 새 목표가 완성되면 현재 표시 결과부터 다시 이어간다. 첫 유효 캡처는 즉시 공개한다.
- 확산광과 정반사 전체 밉을 기존 필터 Compute 셰이더의 보간 모드로 처리한다. 별도 출력 큐브 쌍을 재사용하며 입력과 출력의 동시 사용을 피한다. 완전한 출력이 생성됐을 때만 공개 쌍을 교체한다.
- 동일 씬의 같은 frameTime 호출은 한 번만 갱신한다. 보간이 진행되는 동안에는 하늘 변경이 없어도 계속 갱신하고, 완료 후 정지한다. 조명·물·반투명 등 소비자는 기존 IBL 슬롯으로 보간 결과를 받는다.
- 정적 점검에서 호출부, 상수 오프셋, 셰이더 모드와 종료 경로를 확인했다. 보간 가중치의 정지·중간·완료·긴 프레임 조건에 컴파일 시 검사를 추가했다. 빌드·화면·GPU 비용은 미검증이다.
- 화면 검증은 고정 카메라·노출에서 시간대를 천천히 변경하고 다시 고정해 바닥과 캐릭터의 반사색이 부드럽게 수렴하는지 확인한다. 이어 Scene View와 Game View를 동시에 열고 물·반투명 재질의 전환을 비교한다. RenderGraph/프로파일의 DynamicSkyIBLBlend 비용도 확인한다.
- 한 프레임당 한 면 캡처와 기존 갱신 임계값은 지연의 원인으로 남는다. 초기 전환 시간 0.35초의 체감 지연과 이동 구름의 갱신 간격은 사용자 화면에서 조정한다.


### 2026-12-05 저각도 구름 적분 수정 및 차폐 진단

- 태양 방향의 가까운 구름층 구간과 먼 구름층 구간을 각각 적분하도록 변경했다. 기존에는 두 구간 길이를 합쳐 샘플을 배치해 한 적분 구간이 내부 빈 공간의 경계를 가로지를 수 있었다. 구간 길이에 따라 ceil로 바뀌던 광원 샘플 수는 구간별 설정 수로 고정했다.
- 구체 교차식의 반지름 제곱 차를 (거리-반지름)×(거리+반지름)으로 계산하도록 변경했다. 공통 함수이므로 대기와 구름의 지평선·지표 차폐도 회귀 확인한다.
- 구름 진단 5는 행성 차폐 가시성만 표시한다. 6은 행성 차폐를 제외하고 구름 자체 투과율을 구간별 128샘플로 표시한다. 3·4도 각 연속 구간당 128샘플을 사용한다. 태양광이 내부 구체를 관통해 두 구간을 지나는 경우 광원 샘플 비용이 증가한다.
- 동일 카메라·태양·노출에서 일반 화면 0, 불투명도 1, 행성 차폐 5, 구름 자체 투과율 6을 비교한다. 5에서 보이는 경계는 행성 차폐를 추적하고, 6에 남는 띠는 구름 광학 깊이·시선 적분을 추적한다. 층 사이 빈틈이 1에도 있으면 밀도 형상 분석이 필요하다.
- 정적으로 호출부와 진단값 전달을 확인했다. DX12 셰이더 컴파일, 저각도 가로띠·층 분리 개선 여부, 주간·야간·IBL 회귀와 GPU 비용은 미검증이다. 원인 전체가 해결됐다고 판정하지 않는다.


### 2026-12-05 저각도 구름 진단 캡처 후속

사용자가 진단 2·3·4·5·6 화면을 제공했다. 5는 구름 내부가 거의 흰색이고, 행성 차폐를 제외한 6에도 가로띠가 남는다. 4의 시선 샘플 증가로도 띠가 남아 이 조건의 우선 조사 대상은 구름 자체 광학 깊이의 샘플링이다. 상하 구름 사이 틈의 밀도 원인은 아직 확정하지 않았다.

128샘플 기준 경로도 긴 광로의 균등 간격으로 표면 가까운 밀도를 놓칠 수 있어 구간별 거리를 제곱 분포로 배치하도록 변경했다. 일반 경로는 월드 위치 기반 지터로 각 적분 구간의 탭 위치를 분산한다. 기준 경로 3·4·6은 구간 중점을 사용한다. 기준 화면의 샘플 배치가 바뀌었으므로 이전 캡처와 동일한 적분 방식으로 간주하지 않는다.

수정 후 0·2·6을 같은 카메라·태양에서 비교한다. 일반 경로에서 띠 대신 입자감이나 카메라 이동 중 깜빡임이 커지는지도 확인한다. 실제 컴파일·화면·GPU 비용은 미검증이며, 샘플링 가설이 맞는지는 다음 비교로 판단한다.


### 2026-12-05 광원 지터 잡음 회귀

사용자가 일반 화면 0과 투과율 2에서 강한 입자 잡음을 확인했다. 기준 6에는 가로띠가 남았다. 광원 샘플 위치의 지터는 품질 개선에 실패했으므로 제거하고 구간 중점 샘플로 복귀했다. 구간 분리와 근거리 제곱 배치는 유지한다. 화면에 보인 결과로 가로띠가 해결됐다고 판단할 수 없다. 지터 제거 후 셰이더 컴파일·화면은 미검증이다. 후속은 밀도 입력과 시선 적분이 광학 깊이에 만드는 오차를 확인하는 것이다.

### 2026-12-05 시선·광원 독립 수렴 진단

이전 시선 두 배/광원 128샘플은 수렴이 확인된 정답 기준이 아니다. 불투명도 포화로 시선 오차를 배제할 수도 없다. 외형 조정에 앞서 아래 비교로 원인을 분리한다.

| 구름 진단 보기 | 시선 | 광원 |
| --- | --- | --- |
| 7 (A) | 기존 샘플 수 | 기존 샘플 수·제곱 분포 |
| 8 (B) | 진단 시선 간격 (m) | A와 동일 |
| 9 (C) | A와 동일 | 진단 광원 간격 (m) |
| 10 (D) | 진단 시선 간격 (m) | 진단 광원 간격 (m) |

네 모드는 시선 중점 샘플, 지터 없음, 빈 공간 추가 건너뛰기 없음, 광원 원뿔 오프셋 없음으로 통일한다. 행성 차폐를 포함하고 불투명도 가중 평균 태양 투과율을 흑백으로 출력한다. A도 통제 조건 때문에 일반 0/진단 2와 완전히 같지는 않다. 기존 0~6 계산은 유지한다.

고정 간격은 ceil(구간길이/간격)으로 전체 구간을 나누고 마지막 구간은 남은 길이만 적분한다. 광원은 각 연속 구름층 구간에 적용한다. 샘플 수 상한으로 간격을 늘리지 않는다. 밀도 함수, 기존 baseSteps 기반 디테일 가중치, 거리 감쇠와 추적 범위는 유지한다. 시선 조기 종료는 네 모드 모두 투과율 0.00001 미만이다. 기존 밀도 임계값 0.001과 광원 조기 종료(광학 깊이 16)는 유지하므로 동일 모델의 샘플 간격 수렴 진단이며 완전한 물리적 정답은 아니다.

두 간격은 기본 100m, 허용 25~1000m다. 비유한 입력은 기본값으로 대체한다. ALLOW_MISSING으로 기존 씬에 기본값을 적용한다. IBL에서는 진단 모드 0/간격 기본값으로 정규화한다. C++/HLSL 구름 블록은 기존 패딩 112/116을 사용하여 128바이트를 유지한다.

사용자 검증:

1. 작은 뷰포트(예: 320×180)로 시작한다. 카메라·태양·노출·날씨를 고정하고 UseSceneWind=false, WindSpeed=0, MorphSpeed=0으로 설정한다. 카메라를 움직이지 않고 후처리 이력이 안정된 뒤 캡처한다.
2. 100m/100m에서 7·8·9·10을 같은 구도로 캡처한다. A→B, A→C, B→D, C→D의 가로띠 변화를 비교한다.
3. D에서 (시선,광원)을 (100,100)→(50,100)→(100,50)→(50,50)으로 바꿔 독립 영향을 확인한다. 필요하면 25m까지 반복한다. 최소 간격에서도 결과가 변하면 수렴했다고 판정하지 않는다.
4. 안정된 D에도 띠가 남으면 원시 밀도 단면·텍스처 조사로 진행한다. B/C 한쪽만 개선되면 해당 적분 경로를 먼저 수정한다. 상하 빈틈과 가는 음영 띠는 별도로 추적한다.
5. 7에서는 두 진단 간격 변경에 반응하지 않아야 한다. 8은 광원 간격에, 9는 시선 간격에 반응하지 않아야 한다. 두 값을 저장 후 다시 열어 복원한다. 0으로 복귀해 일반 화면과 IBL 회귀를 확인한다.

저각도 광원 적분은 경로가 길어 D/25m에서 GPU 시간이 크게 늘거나 응답이 지연될 수 있다. 작은 뷰포트부터 사용한다. 실시간 최적화 완료를 의미하지 않는다.

정적 확인: 호출부 세 곳, 버퍼 오프셋, CSV, 설정 전달, IBL 정규화 및 diff 공백 검사. SceneArchiveCheck에 새 필드 왕복·구버전 기본값 검사를 추가했다. 빌드·검사 실행·화면·GPU 비용은 미검증이며 커밋하지 않았다.

```powershell
cmake --build out/build/x64-debug --config Debug --target CompileShaders GenerateLocalization Editor SceneArchiveCheck
ctest --test-dir out/build/x64-debug -C Debug -R "^SceneArchiveCheck$" --output-on-failure
```

실제 사용 중인 빌드 디렉터리/구성에 맞춰 경로를 바꾼다.

### 2026-12-05 일반 구름 적응형 적분 적용

사용자 제공 7~10 비교에서 광원 고정 간격으로 큰 명암 띠가 줄었고, 후속 세 장은 안내 순서(50/100, 100/50, 50/50m)라는 전제에서 시선 50m의 가는 띠 감소를 보여준다. 구도/크기가 달라 정량적 수렴이나 GPU 비용 확인으로 간주하지 않는다.

- 일반 0, 투과율 2: 시선·광원 모두 빈 구간에서 두 배 간격으로 탐색한다. 밀도를 발견하면 누적 전 구간 시작으로 돌아가 작은 간격의 첫 절반을 다시 샘플링하고 나머지는 다음 반복에서 처리한다. 구름 내부에서는 작은 간격을 유지하고 빈 샘플 네 개 이후 탐색 간격으로 복귀한다. 마지막 구간은 남은 길이만 적분한다.
- 시선 배율 1/2 → 내부 100/50m, 탐색 200/100m. 태양광 투과 품질 4~8 → 내부 400/품질 m(100~50m), 탐색 두 배. 최대 샘플 수를 고정하여 긴 구간의 간격이 늘어나는 방식을 일반 구름에서 제거했다. 기존 저장 필드 이름과 버퍼 크기는 유지하고 CSV 표시만 품질로 바꿨다.
- 일반 시선은 중점 적분으로 바뀌며 픽셀 지터를 쓰지 않는다. 밀도 형상·기존 디테일 감쇠 기준은 유지한다. 원뿔 설정은 유지하며 재탐색 중 방향을 고정한다. 비교 시 원뿔 반각은 0으로 둔다.
- 진단 1/5는 새 시선 적분을 사용한다. 3/4/6과 A/B/C/D(7~10)는 기존 비교 경로를 유지한다. 2는 새 일반 구름의 투과율을 보여준다. 일반 시선 조기 종료 0.01과 진단 D의 0.00001 차이는 남는다.
- IBL 캡처도 새 일반 구름 경로를 사용한다. 달빛 구름 적분은 품질 4의 적응형을 적용한다. 대기 산란 내부의 구름 차폐 호출은 명시적으로 기존 적분을 유지하여 중첩 비용 증가를 제한한다. 지면 구름 그림자는 이번 변경 대상이 아니다.
- 제한: 두 탐색점 사이에 완전히 들어가는 얇은 구름은 놓칠 수 있다(코드 shortcut 기록). 밀도 변화율 기반 오차 추정기나 보수적 빈 공간 자료구조는 도입하지 않았다. 광원 경로가 길고 비어 있을 때도 전체 구간을 탐색하므로 비용이 높을 수 있다. 실시간 성능 확보/가로띠 해결은 사용자 실행 전 미확정이다.

사용자 회귀 검사(미실행):

1. 작은 뷰포트·고정 카메라/태양/날씨, 바람/변형 0, 시선 배율 2, 태양광 투과 품질 8, 원뿔 반각 0으로 시작한다.
2. 7(구 경로)→2(개선 경로)→10(50/50m 기준)을 비교한다. 2가 7의 큰 띠를 줄이고 10의 음영·윤곽에 접근하는지 확인한다. 얇은 가장자리/구름 진입에서 구멍이나 계단이 새로 생기면 실패다.
3. 0의 컬러 화면에서 일몰/낮/달빛, 구름 내부 카메라, 느린 이동 및 바람을 확인한다. 밝기·층간 빈틈을 별도 기록한다. 바닥 IBL 갱신도 확인한다.
4. 같은 해상도/구도에서 이전 버전 대비 sky/IBL GPU 시간과 전체 프레임 시간을 기록한다. 시선 1·품질 4도 비교한다. 작은 뷰포트 통과 후 목표 해상도로 확대한다.
5. 모델 경계 검사: 빈 하늘은 기존 배경 유지, 불투명 구름은 조기 종료 후 안정, 추적 끝 구간에서 밝은 선이 없어야 한다. 7~10은 이전 조건에서 동일하게 유지되어야 한다.

정적 점검: 호출부 전체(태양·달·대기), 진행 거리/마지막 구간/재탐색 시 이중 누적 방지, 진단 분리, CSV 및 diff 공백 확인. 빌드·테스트·GPU·화면은 실행하지 않았다. 커밋하지 않았다.

```powershell
cmake --build out/build/x64-debug --config Debug --target CompileShaders GenerateLocalization Editor
```

### 2026-12-05 적응형 적분 채택 철회 및 조작성 복구

사용자가 일반 화면 0에서도 프레임이 크게 떨어져 설정 조작이 불가능하다고 보고했다. 직전 '일반 구름 적응형 적분 적용'은 성능 기준 실패로 채택하지 않는다. 시선 샘플마다 긴 광원 적분을 수행하는 중첩 비용에 상한을 마련하지 않은 채 일반/IBL에 적용한 것이 설계상 문제였다. 정확한 GPU 시간은 미측정이다.

- 적응형 분기·재탐색 루프를 제거하고 일반 0/1/2/5, IBL 및 달빛을 이전 샘플 수 제한 방식으로 복구했다. 태양광 설정도 최대 샘플 수 표시로 복원했다.
- 7~10 진단과 미터 간격 설정은 유지한다. 2는 다시 기존 일반 경로의 투과율이다. 기존 가로띠는 남을 수 있으며 이번 변경의 목적은 조작성 복구다.
- 사용자는 에디터를 종료하고 CompileShaders/GenerateLocalization/Editor를 재빌드한 뒤 0에서 조작성을 먼저 확인한다. 9/10은 여전히 고비용이므로 복구 확인 중에는 사용하지 않는다.
- 다음 개선은 최악의 프레임 비용을 제한하는 설계부터 재검토한다. 고밀도 중첩 적분을 일반 화면에 재적용하지 않는다. 공유 광원 투과율 캐시 등의 대안은 아직 구현/채택하지 않았다.
- 정적 호출부·적응형 경로 제거·diff 공백 확인. 빌드·실행·복구 후 프레임은 미검증, 커밋하지 않았다.

### 구름 렌더링 1단계: 화면 구름 추적 분리

DX12 원근 뷰의 일반 화면에서 `VolumetricCloudComponent.CloudRenderPassMode`로 기존 방식(0), 화면 크기 타깃(1), 가로·세로 절반 타깃(2)을 비교한다. 기본값은 0이며 기존 씬에 누락된 필드는 기본값으로 복원한다.

- Lighting 명령에서 뷰별 `_CloudTrace` RGBA16F 타깃에 구름을 계산한다. 원근 광선은 ForwardOpaque와 같은 카메라로 복원한다. 타깃은 뷰와 함께 크기를 조정하고 렌더러 정리에서 해제한다. 성공한 프레임만 ForwardOpaque에서 읽는다.
- 하늘 셰이더는 기존 대기에 `구름 RGB + 대기 RGB × (1 − 구름 A)`로 톤매핑 전에 합성한다. 모드 1은 대응 텍셀을 직접 읽고 2는 선형 복원한다. 기존 하늘의 불투명 깊이 테스트가 앞의 지형과 메시를 가린다. 구름층에 들어가는 지오메트리와 볼륨의 교차 처리는 후속 범위다.
- 구름 밀도, 샘플 상한, 대기 안의 구름 차폐, Sky-View LUT 조건, IBL 캡처 경로는 유지한다. 화면 진단 1~10, 비지원 경로와 준비 실패는 기존 화면 계산을 사용한다. 구름 타깃은 현재 가려진 화면 영역까지 추적한다. 하늘이 좁게 보이는 장면도 성능 측정에 포함한다.

사용자 검증 순서

1. DX12 `EnvironmentCloudCumulusStudy`에서 `CloudDebugView=0`을 유지한다. 뷰 해상도·카메라·태양·노출·샘플 설정을 고정하고 바람과 모핑을 멈춘다.
2. 0과 1에서 일반 화면의 방향·윤곽·색이 대응하는지 비교한다. 2에서 산이나 건물 모서리 위로 구름이 덮이지 않는지 확인한다. 뷰 크기 변경, 2→0, 구름 끄기, 진단 2 선택에서 남은 타깃이 합성되지 않아야 한다.
3. Metrics에서 뷰 타깃 이름으로 시작하는 `_CloudTrace` 구간과 `ForwardOpaque`, 조명 패스, 전체 GPU 프레임, IBL 갱신 프레임을 비교한다. `_CloudTrace`는 조명 패스 안에 기록되므로 조명 총시간과 합산할 때 중복 집계하지 않는다. 2의 총 GPU 비용과 조작성이 0보다 개선되는지 확인한다.
4. Scene View와 Game View를 동시에 열고 각 카메라의 구름이 맞는지 확인한다. 다른 해상도, 홀수 크기, PIE·Client에서도 같은 설정을 확인한다. 기본 경로 복귀는 설정 0이다.

```powershell
cmake --build out/build/x64-debug --config Debug --target CompileShaders GenerateLocalization Editor SceneArchiveCheck
ctest --test-dir out/build/x64-debug -C Debug -R "^SceneArchiveCheck$" --output-on-failure
```

정적 확인은 바인딩, 모드, 타깃 크기·수명과 화면/IBL 경로 분리를 대조했다. 빌드·실기 화면·비용은 미검증이다. 이 비교가 끝난 뒤 화면용 Sky-View LUT 재사용을 별도 실험으로 평가한다.

### 구름 렌더링 1단계 후속: 대기 Sky-View LUT 비교

사용자가 화면 구름 패스 적용 후 프레임 시간과 에디터 조작성이 개선됐다고 확인했다. GPU 수치, 외형 비교, PIE·Client 결과는 보고되지 않았다.

Sky Atmosphere에 **별도 구름 패스에서도 하늘 시야 LUT 사용**을 추가했다. 기본값은 꺼짐이다. 투과율 LUT와 하늘 시야 LUT가 켜지고 이번 프레임의 별도 구름 타깃이 성공했을 때, 열린 하늘의 대기 산란을 기존 192×64 LUT에서 읽는다. 합성에 쓰는 화면 상수는 두 결과를 한 번에 반영한다. 구름 타깃 실패 시 기존 일체형 경로를 사용하고, LUT 실패 시 해당 프레임의 구름 타깃과 직접 대기 적분을 사용한다.

이 비교에서 열린 하늘에 드리운 대기 구름 그림자는 생략된다. 화면 구름의 자체 그림자, 지면 그림자, 달빛 적분, IBL 캡처는 기존 경로를 사용한다. 태양 원반과 지표 방향은 기존 직접 대기 적분을 유지하므로 두 경로의 경계에서 밝기 변화가 있는지 확인한다.

1. DX12 원근 뷰에서 구름 패스 2·구름 진단 0을 유지한다. 하늘 대기의 투과율 LUT와 하늘 시야 LUT를 켠다.
2. 새 옵션만 껐다 켜서 같은 구도의 낮·일몰을 비교한다. 태양 원반 주변, 지평선, 구름 사이 하늘의 밝기·색과 대기 중 그림자를 본다.
3. Metrics에서 `SkyViewLut` 재생성 프레임, `ForwardOpaque`, 총 GPU 시간을 기록한다. 정지 카메라와 이동·태양 변경 중을 모두 비교한다. LUT 생성은 Lighting 내부 타이밍이므로 Lighting과 합산할 때 중복 집계하지 않는다.
4. 구름 패스 0으로 바꾸거나 진단 모드를 켜면 구름이 활성인 동안 LUT 비교 경로에서 빠져야 한다. 구름을 끄면 기존 맑은 하늘 LUT가 동작해야 한다. 성능 이득이 작거나 색 변화가 지나치면 옵션을 끈 상태로 둔다. 다음 단계는 구름 전용 시간 복원이다.

정적 확인에서 호출 순서와 두 타깃 플래그를 대조했고, SceneArchiveCheck에 저장 복원·누락 기본값 검사를 추가했다. 이 후속 변경의 빌드·검사 실행·화면·GPU 시간은 미검증이다.

사용자가 일몰에서 두 비교 화면(1 On, 2 Off)을 제공했다. 직전 안내의 **별도 구름 패스에서도 하늘 시야 LUT 사용** 옵션을 비교한 것으로 해석했다. 두 화면의 하늘색과 구름 외형은 정성적으로 비슷하고, 구름 내부의 가로 명암 띠는 양쪽에 남는다. 캡처 크기와 구도가 달라 동일 픽셀 비교에는 사용할 수 없다. 이 후속 옵션의 실제 GPU 시간과 LUT 사용 여부는 화면만으로 확인할 수 없으며, 기본값은 꺼짐으로 둔다.

### 구름 렌더링 2단계: 절반 해상도 시간 복원

DX12 원근 뷰의 구름 패스 2와 구름 진단 0에서 **절반 해상도 구름 시간 복원**을 선택할 수 있다. 기본값은 꺼짐이다.

- 기존 구름 적분에서 기여 불투명도로 가중한 대표 거리를 얻는다. 현재 구름 위치를 바람 이동만큼 뒤로 옮겨 직전 실제 카메라 투영으로 변환한다. 거리·불투명도가 일치하는 최대 네 개의 이전 텍셀만 섞는다. 현재가 빈 곳이거나 이전 영역을 벗어나면 현재값을 사용한다. 이전 산란광과 불투명도의 영향은 최대 80%다.
- 색(RGBA16F)과 거리(R32F)는 뷰별 두 세트로 교대한다. 같은 Compute 안에서 추적과 복원을 처리하고, 구름 시선·광원 샘플 수는 기존 예산을 유지한다. 1080p 뷰의 절반 해상도를 가정하면 이력 텍스처 네 장의 원시 데이터는 약 11.9 MiB다. 타깃 정렬 및 기존 타깃은 별도다.
- 씬·해상도·투영·카메라 큰 이동이나 회전·시간 점프·구름 설정·큰 조명 변경에 이력을 무효화한다. 이력이 유효할 때만 프레임별 Halton 위상으로 시선 샘플 위치를 바꾼다. 이력 타깃 준비 실패 시 시간 이력 없는 추적 타깃을 시도한다. Compute 실패는 기존 하늘 경로로 돌아간다.
- 층 여러 곳이 한 픽셀에 겹치면 대표 거리가 실제 어느 한 층과 다를 수 있다. 바람 보정은 월드 이동 근사이며 모핑 자체의 변형은 예측하지 않는다. 이력 거부 후 잠깐 선명도가 달라지거나 빠른 바람에 잔상이 생길 수 있다. 광원 자체 차폐의 긴 광로 적분은 후속으로 남는다.

사용자 확인

1. 구름 패스 2, 진단 0을 유지하고 Sky-View LUT 설정과 카메라·태양·노출을 고정한다. 시간 복원 Off/On의 정지 윤곽과 내부 명암 띠를 비교한다. 전환 후 몇 프레임 동안 수렴하는지도 본다.
2. 바람을 끈 느린 회전과 바람을 켠 화면을 각각 비교한다. 건물·산 윤곽과 구름 사이 빈 공간에서 잔상이 남는지 확인한다. 큰 카메라 이동, 태양·밀도 슬라이더 변경, 뷰 크기 변경, 2→0→2에서 이전 구름이 섞이지 않아야 한다. Scene View와 Game View를 함께 열어 이력이 섞이지 않는지도 확인한다.
3. 같은 해상도에서 `_CloudTrace` GPU 시간과 총 프레임 시간 및 조작성을 비교한다. 절반 해상도로 확보한 조작성이 유지돼야 채택한다. 내부 가로 띠가 남으면 시간 복원과 별도로 다음 단계의 광원 차폐 캐시를 평가한다.

```powershell
cmake --build out/build/x64-debug --config Debug --target CompileShaders GenerateLocalization Editor SceneArchiveCheck
ctest --test-dir out/build/x64-debug -C Debug -R "^SceneArchiveCheck$" --output-on-failure
```

정적으로 HLSL 호출부, 상수 오프셋, SRV/UAV의 교대, 뷰별 소유권과 폴백을 점검했다. 저장·복원 검사 코드를 갱신했다. 빌드·검사 실행·화면·GPU 비용은 미검증이다.

### 구름 시간 복원의 프레임별 샘플 이동 제거

사용자가 구름 시간 복원 확인 중 지터링과 약 0.9ms를 보고했다. 캡처만으로 시간적 떨림의 원인이나 측정 항목을 확정할 수 없다. 0.9ms를 `_CloudTrace` 총시간 또는 On/Off 차이로 간주하지 않는다.

구름 시간 복원이 추가한 Halton 시선 시작 위상을 제거했다. 같은 픽셀의 구름 자체 샘플 오프셋은 On/Off에서 동일하게 고정한다. 카메라·바람 재투영과 거리·불투명도 검사, 장면 TAA의 카메라 지터는 기존대로 적용한다. 동일한 정지 카메라에서 바람과 모핑을 끄고 시간 복원만 비교한다. 차이가 남으면 장면 TAA 상태와 카메라 이동 조건을 각각 대조한다. GPU 비용은 같은 해상도·구도의 `_CloudTrace` On/Off 두 값으로 기록한다.

정적 호출부와 112바이트 상수 배치를 확인했다. 이 변경의 셰이더 컴파일·화면·GPU 시간은 미검증이다.

후속 사용자 확인에서 떨림이 사라졌다. 시간 복원 On/Off의 GPU 시간 차이, 움직이는 구름의 잔상, 내부 가로띠의 개선 정도는 미확인이다. 다음 시도는 저각도 태양광 차폐를 광원 공간에서 미리 적분하고 여러 시선 샘플에서 재사용하는 것이다.

### 구름 렌더링 3단계: 태양광 차폐 캐시 시험

DX12 원근 뷰의 구름 패스 2, 진단 0에서 **절반 해상도 구름 태양광 캐시**를 선택할 수 있다. 기본값은 꺼짐이다.

- 태양 쪽부터 광선별 누적 광학 깊이를 계산하고, 각 깊이 결과를 R32F 아틀라스에 기록한다. 크기는 256×64×96, 원시 약 6MiB/뷰다. 화면 구름은 두 인접 슬라이스에서 보간해 투과율을 얻는다. 입력은 기존 형상·웨더 밀도다.
- 카메라 기준 수평 ±30km의 구름층을 광원 좌표에 투영한다. 캐시 중심은 광원 셀 간격에 맞춘다. 구름 바깥 구간은 건너뛰고, 슬라이스 사이 최대 네 샘플과 입사면 바깥 구간의 기존 적분 한 번으로 생성 비용에 상한을 둔다. 가장 긴 광로에서는 150m 목표 간격을 초과할 수 있다. 캐시는 현재 프레임마다 생성하며, 고정 크기라 작은 뷰포트에서도 생성 비용은 비슷할 수 있다.
- 구름 자체의 태양 반응에 적용한다. 행성 차폐는 기존 판정을 유지하고, 달·대기 산란·IBL·지면 그림자와 진단 1~10은 각각 기존 경로를 사용한다. 가장자리는 기존 태양광 적분과 혼합하고 캐시 실패 시 기존 적분을 사용한다. 옵션 전환이나 캐시 실패로 사용 여부가 달라지면 구름 시간 이력을 초기화한다.
- 캐시 내부는 태양 방향 직선 통합을 사용한다. 원뿔 반각은 기존 경로에만 반영되므로 비교 시 0으로 맞춘다. 캐시 해상도에 따라 음영이 흐려지거나 깊이 방향 띠·경계 변화가 생길 수 있다.

사용자 확인

1. `EnvironmentCloudCumulusStudy`의 동일한 낮은 태양·카메라·노출에서 구름 패스 2, 진단 0으로 둔다. 원뿔 반각 0, 시간 복원 Off를 기준으로 새 옵션만 Off/On 비교한다. 내부의 반복 명암 띠가 줄고 큰 덩어리 음영이 유지되는지 본다.
2. `_CloudSunCache`와 `_CloudTrace`의 합 및 총 GPU 프레임 시간을 이전 `_CloudTrace`/총 GPU 시간과 비교한다. 두 구간은 조명 패스 안에 있으므로 전체 합산에서 중복 집계하지 않는다. 하늘이 많이 보이는 장면과 지형이 대부분 가리는 장면을 모두 확인한다.
3. 카메라 이동, 시간대 변경, 바람에서 경계·조명 팝이 없는지 확인한다. 이후 시간 복원을 켜 조작성과 잔상을 다시 비교한다. 진단 10의 50/50m는 광원 투과율 관찰 기준으로 보존한다.

정적 확인은 CPU/HLSL 레이아웃, 바인딩 슬롯, 아틀라스 쓰기·조회 인덱스, 길이·샘플 상한, 화면 타깃 폴백을 대조했다. SceneArchiveCheck의 왕복 및 구버전 기본값 검사를 갱신했다. 빌드·화면·GPU 성능은 미검증이다.

사용자 일몰 캡처에서 캐시 On(2번, 시간 복원 Off·원뿔 반각 0)은 캐시 Off(3번)보다 반복 명암 띠가 덜 두드러지고 아랫면의 어두운 영역이 더 넓게 이어졌다. 구도·해상도가 달라 정성 비교로 기록한다. 1번은 시간 복원 On·구름 패스 2·반각 1.5이며, 사례 간 제어값 차이 때문에 시간 복원과 캐시의 개별 효과는 확정할 수 없다. 캐시 내부는 직선 적분이므로 원뿔 반각은 기존 적분 경로와 캐시 혼합 경계에만 영향을 준다. 일부 가로띠는 남았으며 캐시 생성 포함 GPU 비용과 이동 중 안정성은 미확인이다.

**2026-12-06 중간 평가.** 사용자는 현재 프레임 성능이 나쁘지 않다고 평가했으나, AAA급 구름 품질 목표에는 아직 거리가 있다고 보고했다. 절반 해상도 패스의 조작성 개선, 프레임별 샘플 이동 제거 후 떨림 해소, 태양광 캐시의 저각도 명암 개선을 확인했다. 체감 성능 평가이며 동일 GPU·해상도의 프레임 시간이나 캐시 생성 비용은 기록되지 않았다. 새 경로는 선택 옵션으로 유지한다.

남은 품질 과제는 저각도에서 잔존하는 가로띠, 큰 구름 사이의 층 분리, 자기 그림자의 입체감과 윤곽이다. 먼저 같은 일몰 구도에서 캐시를 켜고 시선 샘플 배율만 바꿔 잔존 띠의 시선 적분 영향을 확인한다. 차이가 작으면 광원 캐시의 깊이 간격과 혼합 경계를 비교한다. 큰 층간 빈틈은 조명을 제외한 밀도 단면에서 조사한다. 최종 채택 시에는 낮·일몰의 정지 화면과 카메라·바람 이동, IBL 갱신 프레임을 비교하고 `_CloudSunCache`와 `_CloudTrace`를 포함한 GPU 비용을 기록한다.
