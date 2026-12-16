# 머티리얼 파라미터 스키마 및 유효 파라미터 노출 계약

- 상태: 1·2단계 구현 및 검증 완료 (기준 SHA: `bdd14866`, 3단계 DXC 리플렉션 확장은 후속)
- 관련 설계(Notion): `BamEngine | 설계 문서 DB` — `머티리얼 파라미터 스키마 및 유효 파라미터 노출 설계`
- 관련 코드:
  - `Engine/Source/Render/Material/Public/MaterialInterface.h`
  - `Engine/Source/Render/Material/Private/MaterialInterface.cpp`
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

## 4. 완료 및 검증 기준

- **단위 검증 (`MaterialFeatureFlagsCheck`)**: `GetBuiltInMaterialParameterSpecs()`가 각 `EShadingModel`·`EBlendMode` 조합에서 계약 표와 일치하는 키·기본값·범위를 반환하며, `BuildMaterialConstants()`의 기본값과 일치함 — **통과 (사용자 빌드 및 CTest 확인)**
- **에디터 실환경 검증 (`NatureValley` / `SampleTree__Beech_Leaves_.bammatinst`)**:
  1. `SampleTree__Beech_Leaves_.bammatinst`에서 `SubsurfaceColor`, `SubsurfaceStrength`가 기본값으로 즉시 노출되고, Copy-on-Write 편집(`SubsurfaceColor = (0.0, 0.254, 0.026)`, `SubsurfaceStrength = 1.0`, `Roughness = 0.8`)이 정상 저장됨 — **MCP 및 에셋 바이너리 확인 완료**
  2. `NatureValley` 씬 뷰포트에서 나무 잎의 누런 올리브 색조가 해소되고 에디터 로그에 머티리얼 UI·로캘 오류 없음 — **MCP `capture_viewport`·`get_recent_logs` 확인 완료**
- **미검증/후속 항목**:
  - 수동 작성 HLSL 커스텀 패스 셰이더 대상 DXC 리플렉션 자동 추출(3단계) 및 `ShadingModel` 전환 시 `Unused` 배지 수동 회귀 체크.
