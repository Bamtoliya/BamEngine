# 머티리얼 파라미터 스키마 및 유효 파라미터 노출 계약

- 상태: 1~3단계 구현 및 단위 검증 완료 (기준 SHA: `00857996`)
- 관련 설계(Notion): `BamEngine | 설계 문서 DB` — `머티리얼 파라미터 스키마 및 유효 파라미터 노출 설계`
- 관련 코드:
  - `Engine/Source/Render/Shader/Public/ShaderReflection.h` / `Private/ShaderReflection.cpp`
  - `Engine/Source/Render/Shader/Public/Shader.h` / `Private/Shader.cpp`
  - `Engine/Source/Render/Material/Public/MaterialInterface.h` / `Private/MaterialInterface.cpp`
  - `Editor/Source/ImGui/ResourceEditor/Private/MaterialEditor.cpp`
  - `Editor/Resources/Data/Localization/Editor.MaterialEditor.csv`

## 1. 목적

머티리얼(`Material`)과 머티리얼 인스턴스(`MaterialInstance`)가 현재 `EMaterialDomain`, `ERenderPassType`, `EShadingModel`, `EBlendMode` 조합에서 실제로 소비하는 파라미터와 엔진 기본값을 단일 스키마로 정의하여, 에디터에서 누락 없이 확인·오버라이드·리셋할 수 있게 한다.

## 2. 내장 파라미터 스키마 계약

### 2.1 그룹 분류 (`EMaterialParameterCategory`)

| 그룹 | 포함 조건 |
| --- | --- |
| `Surface` | `Domain == Surface && PrimaryPass == Geometry` (`Unlit`이면 `BaseColor`, `EmissiveColor`만 노출) |
| `ShadingModel` | 선택된 `EShadingModel` 전용 파라미터 |
| `Blend` | `BlendMode == Masked`일 때 `AlphaCutoff` |
| `Custom` | `m_BufferLayout.Entries` 또는 사용자·셰이더 그래프 정의 파라미터 |

### 2.2 모델·모드별 내장 파라미터 표 (Single Source of Truth)

| 키 | 타입 | 기본값 | 범위 | `isColor` | 적용 조건 |
| --- | --- | --- | --- | --- | --- |
| `BaseColor` | `Float4` | `(1, 1, 1, 1)` | `0..1` | `true` | Surface / Geometry (별칭: `Color`) |
| `Roughness` | `Float` | `0.2` | `0..1` | `false` | Surface / Geometry (`!= Unlit`) |
| `Metallic` | `Float` | `0.0` | `0..1` | `false` | Surface / Geometry (`!= Unlit`) |
| `SpecularLevel` | `Float` | `0.5` | `0..1` | `false` | Surface / Geometry (`!= Unlit`) |
| `AO` | `Float` | `1.0` | `0..1` | `false` | Surface / Geometry (`!= Unlit`) |
| `Cavity` | `Float` | `0.5` | `0..1` | `false` | Surface / Geometry (`!= Unlit`) |
| `EmissiveColor` | `Float3` | `(0, 0, 0)` | `0..1` | `true` | Surface / Geometry (별칭: `Emission`, `Emissive`) |
| `AlphaCutoff` | `Float` | `0.5` | `0..1` | `false` | `BlendMode == Masked` |
| `SubsurfaceColor` | `Float3` | `(1.0, 0.55, 0.40)` | `0..1` | `true` | `ShadingModel == Subsurface` |
| `SubsurfaceStrength` | `Float` | `1.0` | `0..4` | `false` | `ShadingModel == Subsurface` |
| `ClearCoat` | `Float` | `1.0` | `0..1` | `false` | `ShadingModel == ClearCoat` |
| `ClearCoatRoughness` | `Float` | `0.1` | `0..1` | `false` | `ShadingModel == ClearCoat` |
| `SheenColor` | `Float3` | `(0.5, 0.5, 0.5)` | `0..1` | `true` | `ShadingModel == Cloth` |
| `Anisotropy` | `Float` | `0.0` | `-1..1` | `false` | `ShadingModel == Anisotropic` |
| `ShadingParams` | `Float3` | `(0, 0, 0)` | `0..1` | `false` | `ShadingModel >= Project8` |

## 3. 병합 및 저장 규칙 (Copy-on-Write)

1. **표시 우선순위:** `Local (m_Parameters)` > `Base (base->m_Parameters)` > `BuiltIn Schema Default` / `BufferLayout Entry Default`.
2. **별칭 매칭:** 기존 에셋에 `Color` 또는 `Emission`/`Emissive`가 있으면 정식 키(`BaseColor`, `EmissiveColor`)와 중복 표시하지 않고 기존 키를 우선 표시한다.
3. **저장 시점:** `Default` 또는 `Inherited` 상태의 파라미터를 사용자가 편집할 때만 `m_Material`의 로컬 파라미터에 기록한다. 이때 스키마의 `minValue`, `maxValue`, `isColor` 메타데이터를 함께 보존한다.
4. **리셋:** `Override` 항목을 리셋하면 로컬 `m_Parameters`에서 제거하여 `Inherited` 또는 `Default` 상태로 복귀한다.
5. **미사용 표시:** 내장 파라미터 키이지만 현재 `ShadingModel`/`BlendMode` 스키마에 속하지 않는 항목(예: `DefaultLit`에 남아 있는 `SubsurfaceColor`)은 `Unused` 배지로 표시한다.

## 3.5 3단계: 셰이더 리플렉션 기반 커스텀 패스 파라미터·텍스처 슬롯 자동 추출

1. **SPIR-V 리플렉션 활용 (크로스 플랫폼·무의존성):** 모든 그래픽/머티리얼 셰이더는 `ShaderBuild.cmake`가 DXIL(`.cso`)과 함께 시프트 없는 SPIR-V(`.spv`, `Set == space`, `Binding == register`)를 생성하므로, 기존 `spirv-cross-c` 기반 `ReflectSPIRV()`에 멤버 타입(`EShaderMemberBaseType`, `VectorSize`, `Columns`)과 `ReflectShaderFile()`을 추가해 재사용한다.
2. **지연 캐시(`Shader::GetReflection()`):** `m_SpirvPath`가 비어 있으면 `m_DxilPath`에서 형제 `bin/spirv/<stem>.spv` 경로를 유도해 최초 조회 시 1회만 리플렉션하고 캐시한다(`OnPostLoad`/`UpdateBytecode` 시 무효화).
3. **머티리얼 추출(`ReflectMaterialShaders()`):** 주 패스 픽셀·정점 셰이더에서
   - `UniformBuffer(Set 3, Binding 0)`의 커스텀 멤버(`MaterialConstants` 64바이트 이후 또는 비표준 cbuffer 멤버, 패딩 제외)를 `customParameters`로,
   - `SeparateImage`/`SampledImage(Set 1, Binding 0..15)`를 `textureSlots`로 추출한다.
4. **에디터 연동:** `MaterialEditor::DrawParameters()`가 리플렉션된 커스텀 파라미터를 `Custom` 그룹에 `Default`로 표시하고, 편집 시 `m_BufferLayout`에 해당 `MaterialParameterEntry`를 자동 등록해 GPU 상수 버퍼에 즉시 반영한다. `GetEffectiveTextureBindings()`/`DrawTextureBindings()`는 리플렉션된 텍스처 슬롯을 `Default` 행으로 자동 노출한다.

## 4. 완료 및 검증 기준

- **단위 검증 (`MaterialFeatureFlagsCheck`)**:
  - 1·2단계: `GetBuiltInMaterialParameterSpecs()` 및 `FindBuiltInMaterialParameterSpec()` 검증 — **통과**
  - 3단계: `ReflectShaderFile(coastalDioramaBlendPS.spv)`에서 `SandBlend(Offset >= 64, Float)` 및 `t4 heightMap`, `t5 sandColorMap` 추출 검증 — **통과 (사용자 빌드 및 CTest 확인)**
- **에디터 실환경 검증**:
  1. `SampleTree__Beech_Leaves_.bammatinst` Copy-on-Write 및 `NatureValley` 나무 색 해소 — **MCP 확인 완료**
  2. `coastalDioramaBlendPS` / `coastalDioramaPomPS` / `gbufferPS` 기반 머티리얼 열기 → `Custom` 그룹에 `ParallaxDepth` / `SandBlend` 등 커스텀 파라미터와 `Texture Bindings`에 셰이더가 읽는 `t0..t10` 슬롯이 `기본값`으로 자동 노출되는지 확인 — **실환경 확인 대기**
