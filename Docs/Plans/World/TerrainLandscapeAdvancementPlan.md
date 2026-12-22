# 터레인 및 랜드스케이프 고도화 가이드라인 및 개발 계획

- 작성일: 2026-12-02
- 상태: Phase L0(`f366c72b`)·L1(`b0976fab`)·L2(`1408821d`)·L3(`72917b48`)·L4(`32100402`)·L5(`b7e9bbf6`)·L6(`497e87de`)·L7(`216cc25a`) 전체 `main` 병합 완료(L7 빌드·테스트·실환경 검증 대기).
- 상위 진입점: [DevelopmentPriorities.md](../Roadmap/DevelopmentPriorities.md) 1절, 11.7절
- 선행 기반 문서: [TerrainSystemExpansionPlan.md](TerrainSystemExpansionPlan.md) (T1~T4 기반 구축)
- 관련 문서: [Shader/BINDING_LAYOUT.md](../../Shader/BINDING_LAYOUT.md), [EngineEditorClientGuidelines.md](../../Guidelines/EngineEditorClientGuidelines.md) 14·19절, [EditorUXTestGuidelines.md](../../Testing/EditorUXTestGuidelines.md), [MaterialShaderGraphIntegrationPlan.md](../Rendering/MaterialShaderGraphIntegrationPlan.md), [ExpansionPlan/FoliageScatterPlan.md](https://app.notion.com/p/43190b2f7c8f81d7a953ff7d7064b186), [APIReference/World/TerrainSpline.md](../../APIReference/World/TerrainSpline.md)

---

## 1. 문서 목적과 기준선

이 문서는 BamEngine의 기존 터레인 기반(단일 1024×1024 높이맵, 8레이어 스플랫, `.bamterrain` v2, 1차 청크 LOD·구멍·레이어 노멀, 머티리얼 그래프 `Terrain` 도메인, 내비게이션 연동)을 **실전 랜드스케이프 수준으로 고도화**하기 위한 **공통 설계 가이드라인**과 **단계별 개발 계획(L0~L7)**을 정의한다.

- **현재 기준선(2026-12-02 정적 분석)**:
  - 구현 완료(코드 반영): `TerrainComponent`, `TerrainDataFile`(v2), `TerrainLayerAsset` + `TerrainLayerEditor`, `TerrainUtility`(16비트 PNG/RAW I/O, 브러시 4종, 그리드 메시 DDC 캐시), `TerrainSystem`(최대 16×16 청크 분할, 3단계 LOD, 프러스텀 컬링, 거리 스트리밍), `terrainVS/PS/terrainLayers.hlsli/terrainShadowDepthVS/motionVectorTerrainVS`, `TerrainEditor`(Sculpt/Paint/Attribute), `NavGrid`/`NavMesh` 연동, `Collision::Raycast` 연동, `TerrainDataCheck`.
  - 정적 분석으로 확인된 핵심 결함: 청크 LOD 경계 크랙(T-Junction) 미처리, 다중 뷰포트/패스 간 청크 런타임 상태(`CurrentLOD`/`IsLoaded`) 공유 덮어쓰기, 물리 Raycast의 `Hole` 미반영 및 매 호출 전체 정점 스캔, `LOD2Distance` 미사용, 스플랫/구멍 텍스처 전체 재업로드, 그림자 패스 정점 단위 구멍 폐기 경계 불일치.

---

## 2. 터레인·랜드스케이프 설계 및 구현 가이드라인

모든 터레인·랜드스케이프 고도화 작업은 아래 7가지 원칙을 준수한다.

### 2.1 데이터 소유권·직렬화·하위 호환

1. **대용량 배열의 씬 JSON 분리**: 높이·스플랫·속성·타일 메타데이터 등 정점/셀 단위 대용량 데이터는 씬 JSON에 넣지 않고 바이너리 에셋(`.bamterrain` 또는 타일 데이터 파일)이 소유한다.
2. **하위 호환 보장**: `TerrainComponent`, `TerrainLayerSettings`에 신규 필드를 추가할 때는 반드시 `ALLOW_MISSING`을 부여하고 안전한 기본값을 지정해 기존 씬·에셋이 오류 없이 열리도록 한다.
3. **바이너리 형식 버전 관리**: `.bamterrain` 포맷을 확장할 때는 버전 번호를 올리고, 읽기는 이전 버전(v1/v2)을 모두 지원한다. 쓰기는 항상 임시 파일(`.tmp`) 후 원자적 교체로 수행한다.
4. **PIE·복구 스냅샷 일관성**: 새로운 편집 데이터(예: 추가 스플랫 평면, 스플라인 변형 마스크, 타일 데이터)를 도입하면 `TerrainDataFile::CaptureMemory`/`RestoreMemory`와 `ScopedRecoveryCopies`에도 함께 포함해 미저장 편집이 유실되지 않게 한다.

### 2.2 셰이더 리소스 바인딩 및 멀티 RHI 규약

1. **바인딩 영역 분리 준수** ([Shader/BINDING_LAYOUT.md](../../Shader/BINDING_LAYOUT.md)):
   - `t0~t7, space1`: 머티리얼 그래프 사용자 텍스처 전용(지형 시스템 리소스 배치 금지).
   - `t8~t15, space1`: 지형 레이어 알베도 배열(8슬롯).
   - `t0~t7, space3`: 지형 레이어 노멀 배열(8슬롯).
   - `t8~t11, space3`: 높이맵(`t8`), 스플랫 0(`t9`), 스플랫 1(`t10`), 구멍 마스크(`t11`).
   - `b0, space2`: `TerrainObjectData`(앞 96바이트는 `terrainVS`·`terrainShadowDepthVS`·`motionVectorTerrainVS`의 `ObjectData`와 메모리 레이아웃 일치 유지).
2. **신규 텍스처/상수 확장 원칙**: ORM/Height 등 레이어 텍스처가 추가될 경우 `space1`/`space3` 잔여 슬롯 또는 텍스처 배열(`Texture2DArray`) 전환 여부를 먼저 설계하고, `BINDING_LAYOUT.md`와 `Renderer.cpp`·`terrainLayers.hlsli`를 같은 단계에서 동기화한다.
3. **공용 헤더 단일화**: 기본 지형 픽셀 셰이더(`terrainPS.hlsl`)와 머티리얼 그래프 지형 도메인 생성 코드(`ShaderGraphCompiler::GenerateTerrainMaterialHlsl`)는 항상 `terrainLayers.hlsli`의 공용 함수를 공유한다.
4. **분기 내 밉맵 안전성**: 레이어 가중치 분기(`[branch]`) 안에서 텍스처를 샘플링할 때는 `Sample` 대신 `ddx`/`ddy`를 미리 계산해 `SampleGrad`를 사용한다.

### 2.3 청크·LOD·다중 뷰포트 상태 격리

1. **패스/뷰포트 독립 평가**: Scene View, Game View, Shadow Pass, 보조 프리뷰 등 여러 패스가 같은 프레임에 같은 `TerrainComponent`를 그릴 수 있다. 청크의 `CurrentLOD`와 스트리밍 해제 판정은 단일 전역 상태로 서로 덮어쓰지 않고, 패스(또는 카메라 키)별 평가와 프레임 단위 통합 로드 판정(어느 한 활성 뷰포트라도 로드 범위 안이면 유지)으로 분리한다.
2. **LOD 경계 무결성**: 인접 청크 간 LOD 차이가 발생해도 지형 표면에 틈새(T-Junction 크랙)가 보이지 않아야 한다. 스커트(Skirt) 또는 경계 인덱스 스티칭(Index Stitching)을 적용하고, 그림자 패스에서도 동일한 경계 처리를 유지한다.
3. **카메라 기준 일관성**: 그림자 패스는 카메라 프러스텀 컬링을 건너뛰고, LOD 거리 기준은 가능하면 주 뷰포트(`lodCamera`)를 사용한다.

### 2.4 렌더링·물리·내비게이션 단일 진실의 원천(SSOT)

1. **높이·구멍·경사 일치**: 렌더링(`terrainPS`/`terrainShadowDepthVS`), 물리(`Collision::Raycast`, `PhysicsSystem`, `KinematicCharacterSystem`), 내비게이션(`NavGrid`, `NavMesh`)은 모두 `TerrainComponent`의 동일한 `HeightData`·`AttributeData`·`Layers` 규약을 참조한다.
2. **구멍(`ETerrainAttribute::Hole`) 계약**: 구멍으로 마킹된 영역은 렌더링 절단, 그림자 제외, 물리/KCC 통과(Raycast 무시), 내비게이션 차단/제외가 모두 일치해야 한다.
3. **캐시 무효화 명시**: 높이·스플랫·속성이 변경되면 GPU 텍스처 Dirty 영역, 청크 로컬 AABB(`ChunkBoundsDirty`), 물리 가속 구조(청크 바운드/쿼드트리)가 일관되게 무효화되어야 한다.

### 2.5 성능 및 GPU 업로드 규약

1. **부분 업로드(Partial Upload) 우선**: 브러시 편집 중에는 전체 해상도(예: 1025×1025)를 매 프레임 재업로드하지 않고, 변경된 사각 영역(`PixelRect` DirtyRegion)만 GPU에 부분 업로드한다(높이맵·스플랫맵·구멍 마스크 공통).
2. **핫패스 할당 및 전체 스캔 금지**: `Collision::Raycast`나 프레임 제출(`OnSubmit`) 같은 핫패스에서는 매 호출 `std::vector` 동적 할당이나 전체 정점 배열(`HeightData`) 전수 유효성 스캔을 금지한다. 유효성 검증은 데이터 로드·수정 시점에 수행하고, Raycast는 청크 AABB/계층 가속으로 후보 셀만 검사한다.
3. **성능 개선은 측정 근거 필수**: LOD·스트리밍·셰이더·물리 최적화는 동일 씬(예: 1024 해상도, 8레이어, 16×16 청크)·동일 카메라에서 `MetricsPanel` GPU/CPU 시간과 드로우콜 전후 수치를 비교해 기록한다.

### 2.6 에디터 UI·로캘·단축키·편집 이력

1. **로캘 원본(CSV) 원칙**: 새 UI 문구·알림·속성 이름은 `Editor/Resources/Data/Localization/Editor.TerrainEditor.csv` 또는 `Engine.csv`에 추가한다. 생성 파일인 `Korean.json`/`English.json`은 직접 수정하지 않는다.
2. **단축키 중앙화**: 브러시 크기·세기·도구 전환·레이어 선택 등 모든 에디터 단축키는 `ShortcutManager`에 액션으로 등록하고 UI 툴팁에 `GetShortcutHint()`로 표시한다.
3. **Undo/Redo 및 Dirty 기록**: 브러시 스트로크, 하이트맵 Import/Reset, 절차적 생성/침식, 스플라인 변형 등 지형 데이터를 바꾸는 모든 에디터 동작은 `SceneEditHistory`에 기록하고 `IsDataDirty = true`를 설정한다.
4. **UI 패턴 일관성**: [EngineEditorClientGuidelines.md](../../Guidelines/EngineEditorClientGuidelines.md) 19절에 따라 공용 `EditorUI` 프로퍼티 테이블, 활성 토글 강조, Empty State, 파괴적 작업 확인 모달을 일관되게 사용한다.

### 2.7 워크트리 격리 작업 및 `main` 병합 원칙

1. **별도 워크트리 작업 의무**: 모든 터레인·랜드스케이프 코드·에셋·셰이더·문서 작업은 `main` 워킹 트리에서 직접 수정하지 않고, `main` 기준의 별도 Git 워크트리와 전용 브랜치(예: `feat/terrain-l0-stability`, `feat/terrain-l1-shading` 등 Phase 단위)에서 진행한다.
2. **작업 중 격리 유지**: `main` 워킹 트리에 다른 기능의 진행 중 변경이 있더라도 터레인 워크트리와 섞이지 않도록 독립 빌드/테스트 환경을 유지한다.
3. **병합 전 완료 조건**: 각 작업 단위(Phase 또는 마일스톤)는 워크트리 내에서 (1) 코드 구현, (2) 관련 단위 테스트(`TerrainDataCheck` 등) 및 사용자 빌드·실환경 검증, (3) 관련 문서 및 `Docs/ImplementationLog.md` 기록, (4) 작업 단위 로컬 커밋을 마친 뒤 `main`에 병합한다.
4. **병합 및 정리 절차**:
   - 병합 전 `main`의 최신 커밋과 충돌 여부를 확인(rebase 또는 merge)하고 충돌을 해소한다.
   - `main`에 병합 완료 후 작업이 끝난 워크트리와 로컬 기능 브랜치는 정리(`git worktree remove`, `git branch -d`)한다.
   - 원격 푸시(`git push`)는 별도 사용자 요청이 있을 때만 수행한다.

---

## 3. 단계별 고도화 개발 계획 (L0 ~ L7)

작업은 **안정화·결함 해소(L0) → 렌더링 품질(L1) → 저작 도구(L2) → 스플라인 연동(L3) → 대형 멀티 타일(L4) → 식생 연동(L5) → 절차적 랜드스케이프 제작(L6) → 편집기·브러시 전문 고도화(L7)** 순서로 진행한다. L1·L2·L3 및 L6·L7의 독립 항목은 선행 기반 완료 후 사용자 우선순위에 따라 순서를 조정할 수 있다.

### Phase L0: 코어 결함 수정 및 성능·정합성 안정화 (최우선 선행)

기존 구현의 정적 결함을 해소하고, 이후 고도화(L1~L5)의 안전한 기반을 만든다.

| 단계 | 작업 항목 | 주요 수정 대상 | 완료 기준 |
|---|---|---|---|
| **L0-1** | **청크 LOD 경계 크랙(T-Junction) 방지** | `TerrainUtility.cpp` (`CreateChunkGridMesh`), `TerrainSystem.cpp` | 인접 청크가 LOD0/LOD1/LOD2로 갈려도 경계에 틈새가 보이지 않는다. 1차로 경계 스커트(Skirt) 또는 인접 LOD 마스크 기반 인덱스 스티칭 중 유지보수 비용이 낮은 방식을 선택·구현하고 단위 테스트 추가. |
| **L0-2** | **다중 뷰포트/패스 청크 상태 격리 및 `LOD2Distance` 정리** | `TerrainComponent.h`, `TerrainSystem.cpp`, `TerrainUtility.cpp` | Scene View·Game View 동시 활성 시 각 뷰포트가 독립적으로 LOD를 평가하며, 한 패스의 언로드 판정이 다른 패스의 메시를 해제하지 않는다. 미사용 `LOD2Distance`는 4단계 LOD(0~3) 확장 또는 제거·명시적 역할 부여로 정리. |
| **L0-3** | **물리 Raycast `Hole` 반영 및 청크 AABB 가속** | `Collision.cpp`, `TerrainComponent.h` | `ETerrainAttribute::Hole` 셀에서 Raycast가 통과(미적중)해 KCC/물리가 렌더링·내비게이션과 일치한다. 매 호출 전체 `HeightData` 스캔과 `xCoordinates`/`zCoordinates` 힙 할당을 제거하고 청크 AABB로 교차 후보만 순회한다. |
| **L0-4** | **스플랫/구멍 부분 업로드 및 그림자 구멍 경계 정합성** | `TerrainComponent.h`, `TerrainSystem.cpp`, `TerrainUtility.cpp`, `terrainShadowDepthVS.hlsl` (및 필요 시 shadow PS) | 스플랫맵·구멍 마스크에도 `PixelRect` DirtyRegion 부분 업로드를 적용해 1024 해상도 페인트 시 프레임 드랍을 제거한다. 그림자 패스 구멍 절단이 G-Buffer `clip(-1)` 경계와 일치하도록 개선한다. |
| **L0-5** | **회귀 테스트 확장 및 기존 T1~T4 검증 마감** | `TerrainDataCheck.cpp`, `DevelopmentPriorities.md` 11.7.1절 | L0-1~L0-4 단위 테스트(크랙/스티칭 인덱스 검증, 다중 패스 LOD/언로드 격리, Hole Raycast 통과, 스플랫/구멍 DirtyRegion 병합)를 `TerrainDataCheck`에 추가하고, 사용자가 빌드·CTest·실환경 확인을 수행한다. |

### Phase L1: 렌더링 및 머티리얼 품질 고도화

지형 표면의 시각적 품질을 현대적인 PBR 랜드스케이프 수준으로 끌어올린다.

| 단계 | 작업 항목 | 주요 수정 대상 | 완료 기준 |
|---|---|---|---|
| **L1-1** | **레이어 PBR 텍스처 확장 (ORM / Height)** | `TerrainLayerAsset.h/.cpp`, `TerrainLayerEditor.cpp`, `TerrainSystem.cpp`, `BINDING_LAYOUT.md` | `TerrainLayerSettings`에 ORM(AO/Roughness/Metallic) 또는 Roughness/Height 텍스처 슬롯(`ALLOW_MISSING`)과 편집기 피커를 추가한다. 텍스처 미지정 시 기존 스칼라 값으로 안전 폴백한다. |
| **L1-2** | **Height-based Layer Blending** | `terrainLayers.hlsli`, `terrainPS.hlsl`, `ShaderGraphCompiler` | 단순 선형 가중치 합 대신 각 레이어의 높이 값(`HeightTexture` 또는 알베도 알파)과 대비(Blend Contrast)를 이용해 바위 틈·모래·잔디 경계가 자연스럽게 섞인다. |
| **L1-3** | **Triplanar 매핑 (절벽 텍스처 늘어짐 방지)** | `terrainLayers.hlsli`, `terrainPS.hlsl`, `TerrainLayerAsset.h` | 경사가 가파른 절벽에서 월드 XZ 투영으로 텍스처가 늘어지는 현상을 제거한다. 레이어별 또는 절벽 구간에 Triplanar 샘플링 옵션을 제공하고 비용/품질 균형을 유지한다. |
| **L1-4** | **거리 기반 매크로/디테일 타일링** | `terrainLayers.hlsli`, `TerrainComponent.h` | 원거리에서 지형 텍스처의 타일링 반복 패턴이 두드러지는 현상을 완화하기 위해 카메라 거리에 따라 근거리 디테일 UV와 원거리 매크로 UV(또는 노이즈 블렌딩)를 혼합한다. |

### Phase L2: 에디터 저작 도구 및 절차적 지형 생성

아티스트·레벨 디자이너가 외부 툴 없이도 고품질 지형을 빠르게 조형·페인팅할 수 있게 한다.

| 단계 | 작업 항목 | 주요 수정 대상 | 완료 기준 |
|---|---|---|---|
| **L2-1** | **에디터 UX 고도화 (팔레트 썸네일·브러시 프리뷰)** | `TerrainEditor.cpp`, `SceneViewportPanel.cpp` | 레이어 팔레트가 고정 단색 대신 `TerrainLayerAsset`의 실제 알베도 텍스처 썸네일을 표시한다. 뷰포트 3D 브러시 데칼 링에 내/외부 감쇠(Falloff) 반경과 도구별 색상 구분을 표시한다. |
| **L2-2** | **고급 브러시 & 자동 마스크 페인팅** | `TerrainUtility.h/.cpp`, `TerrainEditor.cpp`, `Editor.TerrainEditor.csv` | `Noise`, `Stamp`(알파 마스크 텍스처), `Terrace`(계단식), `Ramp`(두 점 경사로) 브러시를 추가한다. 페인트 도구에 경사(Slope)·높이(Height) 범위 마스크를 추가해 특정 고도/경사만 자동 칠하기를 지원한다. |
| **L2-3** | **절차적 생성 & 침식 필터 (Erosion)** | `TerrainUtility.h/.cpp`, `TerrainEditor.cpp` | Perlin/Simplex/Ridged fBM 기반 절차적 지형 생성과 수력(Hydraulic)·열(Thermal) 침식 시뮬레이션 필터를 제공한다. 실행 전후 스냅샷을 `SceneEditHistory`에 기록해 Ctrl+Z로 되돌릴 수 있다. |
| **L2-4** | **터레인 청크 미니맵 & 원클릭 안내 패널 (1단계)** | `WorldLandscapeMapPanel`(신규), `SceneViewportPanel.cpp`, `Editor.TerrainEditor.csv` | 높이맵 탑다운 미리보기 위에 청크 격자·LOD(0~3)·가시/컬링/언로드 상태·`TerrainChunkStats` 요약·카메라 위치/시야각을 한눈에 표시한다. 미니맵의 청크/좌표 클릭(더블클릭) 시 Scene View 카메라를 해당 위치로 즉시 이동(안내)시킨다. |

### Phase L3: Terrain ↔ Spline 연동 (도로·강·절개지)

기존 `Engine/Source/Spline/` 시스템을 지형과 결합한다.

| 단계 | 작업 항목 | 주요 수정 대상 | 완료 기준 |
|---|---|---|---|
| **L3-1** | **스플라인 기반 지형 높이 변형 (Deform/Flatten)** | `TerrainSplineDeformer`(신규 유틸), `TerrainEditor.cpp`, `SplinePointEditor.cpp` | `SplineComponent` 경로를 따라 폭(Width)·감쇠(Falloff)·높이 오프셋으로 지형을 평탄화/절토/성토한다. 편집 이력(Undo)과 부분 GPU 업로드를 지원한다. |
| **L3-2** | **스플라인 자동 레이어·속성 페인팅** | `TerrainSplineDeformer`, `TerrainEditor.cpp` | 스플라인 경로 폭에 맞춰 지정된 `TerrainLayer`(예: 도로/자갈)나 `ETerrainAttribute`(예: 강바닥 `Water`, 절벽 `Blocked`)를 자동 페인팅한다. |

### Phase L4: 대형 랜드스케이프 아키텍처 (멀티 타일·스트리밍)

단일 1024×1024 한계를 넘어 오픈 월드 규모의 지형을 지원한다.

| 단계 | 작업 항목 | 주요 수정 대상 | 완료 기준 |
|---|---|---|---|
| **L4-1** | **멀티 타일 랜드스케이프 그리드 & 경계 심(Seam) 동기화** | `LandscapeGridComponent`(또는 타일 관리 서비스), `TerrainUtility.cpp`, `TerrainEditor.cpp` | 인접한 여러 `TerrainComponent` 타일을 격자로 관리하고, 타일 경계에 걸친 브러시 스컬프트/페인트가 인접 타일의 경계 정점과 법선을 자동 동기화한다. |
| **L4-2** | **비동기 타일/청크 디스크 스트리밍 & 원거리 프록시** | `TerrainSystem.cpp`, `TerrainDataFile.cpp` | 카메라 거리 기반으로 원거리 타일의 `.bamterrain` 데이터를 백그라운드 스레드에서 비동기 로드/언로드하고, 초원거리 타일은 저해상도 프록시 메시로 대체한다. |
| **L4-3** | **월드 파티션·멀티 타일 통합 오버뷰 패널 (2단계)** | `WorldLandscapeMapPanel`, `LandscapeGridComponent`, `Editor.TerrainEditor.csv` | L2-4 미니맵을 멀티 타일 랜드스케이프와 World Partition 셀(`FP-19`) 통합 뷰로 확장한다. 영역 드래그 선택으로 셀/타일 수동 로드·언로드·핀 고정, 인접 타일 추가(`+`), 타일 경계 심(Seam) 상태 시각화 및 원클릭 카메라 안내를 제공한다. |

### Phase L5: 식생(Foliage / Grass) 및 생태계 연동

[ExpansionPlan/FoliageScatterPlan.md](https://app.notion.com/p/43190b2f7c8f81d7a953ff7d7064b186)와 연계하여 지형 위 식생을 배치·동기화한다.

| 단계 | 작업 항목 | 주요 수정 대상 | 완료 기준 |
|---|---|---|---|
| **L5-1** | **레이어·경사·높이 기반 프로시저럴 잔디/식생 인스턴싱** | Foliage 모듈(신규), `TerrainSystem.cpp` | 지정된 `TerrainLayer` 가중치, 경사, 높이, `Hole`/`Water` 속성을 읽어 청크 단위로 잔디/식생 인스턴스를 자동 산출하고 인스턴싱 렌더링한다. |
| **L5-2** | **지형 편집 연동 재스냅** | `TerrainEditor.cpp`, Foliage 모듈 | 지형 높이 스컬프트나 구멍 페인트 시 영향 영역의 식생 높이를 자동 갱신하고 구멍 위 식생을 제거한다. |

### Phase L6: Procedural Landscape Making (비파괴 절차적 지형 제작)

단일 버튼형 노이즈 생성(L2-3)을 넘어, **비파괴 노드 그래프 기반 지형 생성·바이옴 규칙 자동 스플랫·시드 기반 대형 절차적 월드**를 제작·재현할 수 있게 한다.

| 단계 | 작업 항목 | 주요 수정 대상 | 완료 기준 |
|---|---|---|---|
| **L6-1** | **비파괴 Heightfield 그래프 / 레시피 (`TerrainGraphAsset`)** | `TerrainGraph`(신규), `GraphPanel` 도메인 확장, `TerrainUtility` | 노이즈(Perlin/Simplex/Voronoi/Ridged), 도메인 워핑(Domain Warp), 커브/테라스/클램프, 스탬프 합성, 열·수력 침식, 스플라인 마스크 노드를 DAG로 연결해 시드·파라미터 변경 시 지형을 결정적으로 재생성한다. 수동 스컬프트 레이어는 별도 델타/오버라이드로 보존한다. |
| **L6-2** | **바이옴 규칙 기반 자동 스플랫·속성 베이크 (Auto-Splat)** | `TerrainBiomeRuleAsset`(신규), `TerrainUtility`, `TerrainEditor` | 고도(Height)·경사(Slope)·곡률(Curvature)·침식 유로/퇴적(Flow/Deposition) 마스크 규칙으로 8개 `TerrainLayer` 스플랫맵과 `Water`/`Blocked` 속성맵을 자동 생성한다. |
| **L6-3** | **시드 기반 멀티 타일 절차적 월드 생성 (L4 연계)** | `LandscapeGridComponent`, `TerrainGraph`, `WorldLandscapeMapPanel` | 월드 좌표 `(worldX, worldZ)` 기반 연속 노이즈 평가로 L4 멀티 타일 경계 심(Seam) 없이 대형 랜드스케이프를 자동 생성하고, 타일 단위 온디맨드 생성·베이크를 지원한다. |
| **L6-4** | **GPU Compute 가속 생성·침식 프리뷰 (선택 확장)** | `terrainProceduralCS.hlsl`(신규), `TerrainSystem.cpp`, `DirectX12RHI` | 1024+ 고해상도 지형에서 그래프 파라미터 조절 시 CPU 지연 없이 실시간 프리뷰할 수 있도록 노이즈·마스크·침식 패스를 Compute Shader로 가속하고 CPU 기준 결과와 정합성을 비교 검증한다. |

`TerrainDataCheck`의 L6-2 사례는 저지대와 정상의 경사 계산에 쓰이는 이웃 높이를 각 검사 정점과 맞춘다. 이 조건에서 저지대의 `Water`와 정상 레이어를 확인한다. 저지대이면서 급경사인 경우에는 기존 바이옴 규칙대로 `Blocked`가 우선한다.

### Phase L7: 지형 편집기 및 브러시 툴 전문 고도화

기본 조형·페인트 도구(L2)를 넘어, **아티스트 친화적인 알파 스탬프·표면 투영 3D 데칼·국소 스컬프트·비파괴 편집 레이어** 수준의 전문 저작 UX를 구축한다.

| 단계 | 작업 항목 | 주요 수정 대상 | 완료 기준 |
|---|---|---|---|
| **L7-1** | **알파 스탬프 & 커스텀 폴오프 브러시** | `TerrainUtility.h/.cpp`, `TerrainEditor.h/.cpp`, `Editor.TerrainEditor.csv` | 그레이스케일 알파 텍스처 기반 스탬프 브러시(회전·스트로크 방향 추적·랜덤 회전/스케일 지터·스페이싱)와 커스텀 폴오프 커브(Linear/Smooth/Spherical/Tip)를 지원한다. |
| **L7-2** | **표면 투영 3D 브러시 데칼 & 단축키/스포이드 UX** | `SceneViewportPanel.cpp`, `TerrainEditor.cpp`, `EditorActionRegistry.cpp` | 와이어프레임 링 대신 지형 기복에 밀착 투영되는 3D 브러시 데칼(알파 스탬프 형상·회전 실시간 프리뷰)을 표시한다. `Alt+클릭` 높이 스포이드(Flatten 목표 높이 자동 샘플링), `Shift+드래그` 임시 Smooth, `Ctrl+드래그` 반전(Raise↔Lower), `ShortcutManager` 일원화를 지원한다. |
| **L7-3** | **국소 고급 브러시·영역 복사/붙여넣기·대칭 스컬프트** | `TerrainUtility.h/.cpp`, `TerrainEditor.cpp` | 국소 수력/열 침식 브러시, 핀치(Pinch)/클레이(Clay) 브러시, 지형 특정 구간의 높이+스플랫 영역 복사/붙여넣기(Copy/Paste Stamp), X/Z 축 대칭(Mirror) 스컬프팅을 지원한다. |
| **L7-4** | **비파괴 편집 레이어(Edit Layers) & 브러시 프리셋** | `TerrainComponent.h`, `TerrainDataFile.h/.cpp`, `TerrainEditor.cpp` | Base / Sculpt / Spline / Erosion 등 비파괴 편집 레이어를 분리 관리(가시성 토글·가중치 조절·재합성·병합)하고, 자주 쓰는 브러시·마스크 조합을 프리셋으로 저장/불러오기한다. |

---

## 4. 검증 기준 및 테스트 매트릭스

각 단계 완료 시 아래 3계층 검증을 구분해 기록한다(빌드와 테스트는 사용자가 직접 실행).

### 4.1 자동 단위 테스트 (CTest)

```powershell
cmake --build --preset x64-ninja-debug --target GenerateLocalization Editor Client TerrainDataCheck ShaderGraphCheck NavigationAICheck
ctest --test-dir out/build/x64-ninja-debug -R "^(TerrainDataCheck|ShaderGraphCheck|NavigationAICheck)$" --output-on-failure
```

- 타일 경계 노멀: 같은 씬에서 격자 크기·해상도·높이 스케일·월드 축이 같고 맞닿아 있는 타일의 높이맵을 Geometry 패스에 전달한다. 공유 경계의 노멀과 탄젠트는 양쪽 한 칸 안쪽 높이로 중앙차분한다. 로드된 이웃이 없거나 조건이 다른 경계는 기존 한쪽 차분을 사용한다. 원본 높이 데이터와 그림자·모션 벡터의 높이 샘플은 유지한다. 실제 높이가 어긋난 경계나 서로 다른 LOD 메시의 균열은 기존 심 동기화와 LOD 경로에서 다룬다.
- `TerrainDataCheck`: 청크 범위/LOD/스티칭(L0-1), 다중 패스 LOD/언로드 격리(L0-2), `Hole` Raycast 통과 및 가속 일치(L0-3), 스플랫/구멍 DirtyRegion 병합(L0-4), 침식/스플라인 변형 결정성(L2/L3), 타일 경계 심 일치(L4), Heightfield 그래프 DAG 결정성·바이옴 자동 스플랫·멀티 타일 경계 연속성(L6).
- `ShaderGraphCheck`: 지형 도메인 컴파일 및 Height-blend/Triplanar 확장 코드 생성 정합성(L1).
- `NavigationAICheck`: 지형 높이·경사·레이어 비용·`Blocked`/`Hole` 반영 정합성.

### 4.2 실환경(Editor / Client) 및 성능 확인

- **시각 정합성**: 청크 LOD 경계 크랙 부재, Scene View + Game View 동시 활성 시 깜빡임/언로드 오류 부재, 구멍 영역의 G-Buffer·그림자·KCC 낙하 일치.
- **에디터 오버뷰·안내 (L2-4 / L4-3)**: 미니맵/파티션 패널에서 청크·타일 LOD 및 로드/컬링 상태가 실시간 일치하며, 클릭 시 Scene View 카메라가 목표 좌표로 정확히 이동하고 수동 로드/언로드가 즉시 반영되는지 확인.
- **성능 측정 (`MetricsPanel`)**: 1024 해상도·8레이어·16×16 청크 기준에서 (1) 페인트 중 프레임 시간 스파이크 해소 여부(L0-4), (2) Raycast CPU 시간(L0-3), (3) L1 셰이딩 확장 전후 G-Buffer GPU 시간 비교.
- **독립 Client 일치성**: 편집 후 저장한 씬과 `.bamterrain`·`.bamterrainlayer.json`이 독립 Client에서 동일하게 렌더링·충돌·내비게이션 동작하는지 확인.
