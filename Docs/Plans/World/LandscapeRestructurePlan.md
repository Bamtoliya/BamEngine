# 랜드스케이프 구조 개편 및 지형 렌더 가속 계획

- 작성일: 2026-12-06
- 상태: R0·R1-1·R1-2·R1-3·R1-4·R2-1·R2-2·R2-4·R2-5·R3·R4-1·R4-2·R5-1·R5-2 구현 및 사용자 빌드·테스트 통과(2026-12-06~07). R2-3 구현(커밋 `834f41a5f`, R2-3~5·R3·R4·R5·R6 에디터 실환경 검증 대기). R6 구현(빌드·에디터 UX 검증 대기). 구조 트랙(R0~R6) 구현 완료, 렌더 트랙(V0~V3) 미구현
- 상위 진입점: [DevelopmentPriorities.md](../Roadmap/DevelopmentPriorities.md) 1절
- 선행 문서: [TerrainLandscapeAdvancementPlan.md](TerrainLandscapeAdvancementPlan.md) (L0~L7), [TerrainSystemExpansionPlan.md](TerrainSystemExpansionPlan.md) (T1~T4)
- 관련 문서: [Shader/BINDING_LAYOUT.md](../../Shader/BINDING_LAYOUT.md), [EngineEditorClientGuidelines.md](../../Guidelines/EngineEditorClientGuidelines.md) 14·19절, [EditorUXTestGuidelines.md](../../Testing/EditorUXTestGuidelines.md), [ExpansionPlan/BamEngineFeatureExpansionPlans-2026-11-26.md](../../Research/ExpansionPlan/BamEngineFeatureExpansionPlans-2026-11-26.md) FP-27 Virtual Texture, [UserGuide/TerrainAndLandscape.md](../../UserGuide/TerrainAndLandscape.md)

---

## 1. 문서 목적

L0~L7에서 지형 기능은 늘었지만 "랜드스케이프 = 타일 집합"이라는 상위 개념이 코드에 없어서, 도구들이 각자 지형 하나를 기준으로 동작한다.
이 문서는 다음 두 트랙의 결정 사항, 설계, 단계와 완료 기준을 정의한다.

- **구조 트랙(R0~R6):** `LandscapeComponent` 도입, 격자 고정 타일, 기존 씬 자동 변환, 멀티 타일 편집, 절벽 규칙, 편집기 통합.
- **렌더 트랙(V0~V3):** 스플랫맵 블렌드 위에 활성 레이어 마스크, 레이어 조합별 셰이더 컴파일, 원거리 가상 텍스처 캐시를 단계적으로 추가.

---

## 2. 기준선과 문제 (2026-12-06 정적 분석, HEAD `878173d5`)

| 증상 | 원인 | 위치 |
|---|---|---|
| 미니맵 방향이 장면과 맞지 않음 | 엔진은 왼손 좌표계(+X 오른쪽, +Z 앞)다. 미니맵과 타일 뷰가 +Z를 화면 아래로 그려 상하가 뒤집힘 | `WorldLandscapeMapPanel.cpp` 높이 셀·청크·카메라·호버, 타일 뷰 `row` |
| 여러 지형을 한 번에 조각할 수 없음 | 레이캐스트·브러시·Undo 스냅샷이 지형 편집기의 대상 엔티티 하나만 처리 | `SceneViewportPanel.cpp` `HandleTerrainSculpting` |
| 심이 바로 이어지지 않음 | 심 동기화가 스트로크 종료 시에만 실행됨. 경계 정점만 평균해서 안쪽에 꺾임이 남음. 대각선 모서리 미동기화. Noise 브러시가 타일 로컬 인덱스로 샘플. 인접 판정이 Transform이 아니라 `TileX/TileZ` 기준 | `TerrainUtility.cpp` `SyncTileEdgeSeam`, `SyncSceneTerrainSeams`, `ApplyBrush` Noise |
| 타일 설정이 어긋날 수 있음 | 해상도·크기·최대 높이·레이어 목록이 타일마다 따로 있음. 조건이 다르면 심 동기화와 노멀 공유를 조용히 건너뜀 | `SyncTileEdgeSeam`, `CanShareTerrainNormalEdge` |
| 위치 정보가 두 곳에 있음 | `TileX/TileZ`와 Transform이 독립적. `+` 생성 시에만 맞춰짐 | `WorldLandscapeMapPanel.cpp` 타일 생성, `TerrainSystem.cpp` 노멀 공유, `GenerateWorldProceduralTiles` 원점 |
| 절벽 | `terrainPS`가 경사 구간을 레이어 1로 강제로 덮음(하드코딩). 셰이더·바이옴·이동 차단의 절벽 기준이 서로 다름. Triplanar 노멀을 투영 축별 접선 공간 그대로 지형 TBN에 적용 | `terrainPS.hlsl`, `ShaderGraphCompiler.cpp` 기본 지형 그래프, `MakeDefaultBiomeRules`, `terrainLayers.hlsli` `TerrainSampleNormalAtScale` |
| 편집 레이어 결과 소실 | 편집 레이어가 켜진 상태에서 일괄 작업(가져오기·생성·침식·스플라인·붙여넣기·경사로·심 동기화)이 `HeightData`만 바꿈. 이후 재합성이 `BaseHeightData`부터 다시 계산해 결과가 사라짐 | `RecompositeEditLayers`, `ApplyBrush` 편집 레이어 분기 |
| 도구 분산 | 레이어 슬롯 할당은 인스펙터, 값 편집은 레이어 편집기, 선택은 팔레트. 단일 `Draw()` 약 700줄 | `TerrainEditor.cpp` |

문서와 코드의 차이:
- L6-1 `TerrainGraphAsset`, L6-2 `TerrainBiomeRuleAsset`은 에셋 타입이 없고 하드코딩 프리셋(`MakeProceduralRecipePreset` 3종, `MakeDefaultBiomeRules`)이다.
- L7-4 브러시 프리셋은 메모리에만 있다.
- 편집 레이어는 직렬화하지 않는다.

---

## 3. 확정된 결정

| 항목 | 결정 | 근거 |
|---|---|---|
| 상위 구조 | `LandscapeComponent`를 도입한다. 공유 설정의 단일 소유자이고, 타일(`TerrainComponent`)은 높이·스플랫·속성 데이터만 소유한다 | 타일 간 불일치를 구조적으로 막는다 |
| 타일 위치 | **격자에 고정한다.** 타일 월드 행렬 = 랜드스케이프 Transform × 평행이동(`TileX × TileSize.x`, 0, `TileZ × TileSize.y`). 타일별 회전·스케일·높이 오프셋은 허용하지 않는다 | 위치 정보를 하나로 만든다 |
| 기존 씬 | **열 때 자동 변환한다.** 메모리에서만 변환하고 저장할 때 새 형식으로 쓴다 | 사용자 결정 |
| 레이어 데이터 | 가중치 스플랫맵을 유지한다(RGBA8 2장, 8레이어). 인덱스 맵으로 바꾸지 않는다 | 현재 구현과 같고 단순하다 |
| 레이어 정의 | `TerrainLayerAsset`을 유지한다. 머티리얼 핸들로 바꾸지 않는다 | 한 픽셀에서 머티리얼 8개를 실행할 수 없다. 게임 데이터(`Walkable`·`NavCost`·`SurfaceType`)를 둘 곳이 필요하다. 머티리얼 사용자 텍스처 슬롯은 8개뿐이다 |
| 진행 순서 | 구조 트랙을 먼저 하고 렌더 트랙을 나중에 한다 | 레이어 채널 의미와 VT 주소 공간을 랜드스케이프가 정한다 |
| 가상 텍스처 | **원거리 캐시에만 쓴다.** 근거리·급경사·미지원 백엔드는 직접 셰이딩을 쓴다 | 4.5절 |
| 조합별 컴파일 | 청크 활성 레이어 마스크(V1)를 먼저 만들고, 그 마스크를 변형 키로 써서 컴파일한다(V2) | 측정 후 단계적으로 진행한다 |

---

## 4. 설계

아래 이름과 필드는 설계 제안이다. 확정된 ABI가 아니며 R1 구현 시 기존 타입과 대조해 확정한다.

### 4.1 불변 조건

1. 한 랜드스케이프의 모든 타일은 `TileSize`·`TileResolution`·`MaxHeight`·`Layers`·머티리얼이 같다.
2. 타일 월드 행렬은 랜드스케이프 Transform과 `(TileX, TileZ)`에서만 계산된다. 한 랜드스케이프 안에서 `(TileX, TileZ)`는 중복되지 않는다.
3. 인접 판정, 심 동기화, 노멀 공유, 브러시 범위, 미니맵, 절차 생성 원점, VT 주소는 모두 같은 랜드스케이프 격자를 기준으로 한다. 서로 다른 랜드스케이프 사이에서는 동기화하지 않는다.
4. 공유 설정을 타일에 쓰는 주체는 랜드스케이프 하나뿐이다.
5. 렌더링·물리·내비게이션은 계속 `TerrainComponent`와 `WorldTransformComponent`를 읽는다. 소비 코드를 랜드스케이프 기준으로 바꾸는 것은 이 방식에 실제 문제가 생겼을 때 한다.

### 4.2 `LandscapeComponent` (신규, 랜드스케이프 엔티티)

| 분류 | 필드 (기존 `TerrainComponent`에서 이동하거나 복제) |
|---|---|
| 격자 | `TileSize`(Width/Length), `TileResolution`, `MaxHeight`, `ChunkCountPerAxis` |
| 표면 | `TerrainMaterial`, `Layers[8]`, `HeightBlendContrast`, `Macro*` 셰이딩 파라미터 |
| LOD·스트리밍 | `EnableChunkLod`, `LOD0~2Distance`, `LODHysteresis`, `StreamingLoadDistance`, `TileStreamingDistance`, `ProxyLodDistance` |
| 식생 | `FoliageLayers`, GPU 식생 설정 (레이어 번호의 의미가 랜드스케이프 단위이므로 함께 둠) |
| 절벽 (R4) | 절벽 레이어, 경사 시작·끝, 적용 여부, 이동 차단 경사 |

모든 필드에 `ALLOW_MISSING`과 안전한 기본값을 둔다.

### 4.3 타일 (`TerrainComponent`)

- 타일이 소유하는 것: `TileX`, `TileZ`, `DataPath`, `IsTilePinned`, 높이·스플랫·속성·런타임 캐시.
- 4.2의 공유 필드는 하위 호환을 위해 당분간 남긴다. 랜드스케이프에 속한 타일에서는 랜드스케이프가 값을 써 넣고, 인스펙터는 읽기 전용으로 표시한다. 읽기 전용 처리 방식(`EDITCONDITION` 등)은 R1-2에서 정한다.
- 타일 엔티티는 랜드스케이프 엔티티의 자식이다. 타일 로컬 Transform은 시스템이 `(TileX × W, 0, TileZ × L)`, 회전 없음, 스케일 1로 강제한다. 기즈모와 인스펙터의 Transform 편집을 막는다. 위치는 `TileX/TileZ`를 바꿔서 옮긴다.
- 랜드스케이프에 속하지 않은 단독 `TerrainComponent`는 자동 변환으로 생기지 않는다. 기존 동작은 코드 경로로 유지하되, 편집기는 항상 랜드스케이프를 대상으로 한다.

### 4.4 공유 설정 전파

- 랜드스케이프 설정의 해시가 바뀐 프레임에만 자식 타일에 값을 쓴다. `TerrainSystem`이 제출하기 전에 실행한다.
  - 현행(2026-12-13): `SyncLandscapeTiles`는 `TerrainSystem::OnLateUpdate`에서 매 프레임 실행하고, 기존 씬 변환·엔티티 생성·Terrain Editor 편집 직후에도 직접 호출한다. 스칼라 설정은 매번 쓰고 `Layers`·`FoliageLayers`는 값이 다를 때만 복사한다. 식생 무효화는 배치·드로우 해시가 판단한다. [식생 갱신 경계](LandscapeFoliageRestructurePlan.md#3단계-갱신-경계-2026-12-13)
- 해상도가 바뀌면 기존 리샘플 경로(`TryResampleTerrainSplatData` 등)를 타일마다 적용하고 `IsDataDirty`를 표시한다.
- 전파는 Undo 기록 대상이 아니다. 기록 대상은 랜드스케이프 설정 변경 자체이며, Undo 스냅샷은 랜드스케이프와 자식 타일을 함께 캡처한다.

### 4.5 가상 텍스처를 원거리 캐시로 제한하는 이유

1. **근거리 해상도:** 직접 셰이딩은 반복 타일링 텍스처로 1m당 수백 텍셀을 낸다. VT는 반복 없이 굽기 때문에 같은 밀도를 내려면 비현실적인 크기가 필요하다.
2. **절벽:** VT는 XZ 투영이라 수직면이 늘어난 채로 구워진다. 급경사는 Triplanar 직접 셰이딩으로 남긴다.
3. **편집 비용:** 스컬프트·페인트는 카메라 가까이에서 일어난다. 근거리까지 VT로 덮으면 붓질마다 페이지를 다시 그려야 한다.
4. **실패 범위:** VT가 동작하지 않는 백엔드에서는 원거리 비용만 늘고 화면은 깨지지 않는다.
5. **검증 단위:** 원거리만으로도 페이지 테이블·피드백·생산 패스·무효화를 모두 구현한다. 근거리 확장은 V0·V3 측정이 근거를 보여 줄 때 별도로 결정한다.

---

## 5. 기존 씬 자동 변환 규칙

1. 씬을 열 때 메모리에서만 변환한다. 씬과 `.bamterrain` 파일은 사용자가 저장할 때만 새 형식으로 쓴다. 변환이 일어나면 씬을 변경됨으로 표시하고 "지형 N개를 랜드스케이프 M개로 묶었습니다" 알림을 띄운다(로캘 키).
2. 변환 전후로 모든 타일의 월드 행렬과 데이터가 같아야 한다. 랜드스케이프 Transform은 기존 타일 위치에서 `TileX/TileZ` 오프셋을 빼서 역산한다.
3. 같은 랜드스케이프로 묶는 조건(모두 만족):
   - `Width`·`Length`·`Resolution`·`MaxHeight`가 같다.
   - 월드 회전·스케일·높이(Y)가 같다.
   - 실제 위치가 `TileX/TileZ` 격자와 일치한다(허용 오차 1mm).
   - `Layers` 목록과 머티리얼이 같다.
   - 같은 부모 엔티티 아래에 있다.
4. 조건이 맞지 않는 지형은 각자 타일 1개짜리 랜드스케이프가 된다(`TileX/TileZ = 0`, 랜드스케이프 Transform = 기존 지형 Transform). 묶지 않은 이유는 경고 로그로 남긴다.
5. LOD·스트리밍·셰이딩 설정이 타일마다 다르면 대표 타일(가장 작은 `TileZ`, 그다음 `TileX`)의 값을 쓰고, 알림에 경고로 표시한다.
6. 랜드스케이프 엔티티는 원래 부모 아래에 만들고, 타일을 그 자식으로 옮긴다. 이때 월드 행렬을 보존한다.
7. 두 번 실행해도 결과가 같다. 이미 랜드스케이프에 속한 타일은 건드리지 않는다.
8. PIE·복구 스냅샷(`TerrainDataFile::CaptureMemory`/`RestoreMemory`)과 Undo 스냅샷이 변환 결과를 보존하는지 확인한다.

---

## 6. 단계별 계획

### 6.1 구조 트랙

| 단계 | 작업 | 주요 대상 | 완료 기준 |
|---|---|---|---|
| **R0** | 미니맵·타일 뷰 방향 수정(+Z를 화면 위로). 화면 변환을 함수 하나로 통일 | `WorldLandscapeMapPanel.cpp` | 카메라가 +Z를 보면 화살표가 위를 가리킨다. 북동쪽 언덕이 오른쪽 위에 보인다. 클릭 위치와 카메라 이동 위치가 일치한다 |
| **R1-1** | `LandscapeComponent` 선언·리플렉션·직렬화. 로캘 CSV 행 추가 | `Engine/Source/Terrain`, `ReflectionRegistry.cpp`, `Engine.csv` | 랜드스케이프가 있는 씬을 저장·재열기하면 값이 같다. 기존 씬이 오류 없이 열린다 |
| **R1-2** | 타일 Transform 격자 고정, 공유 설정 전파, 인스펙터 읽기 전용, 기즈모 차단 | `TerrainSystem.cpp` 또는 신규 시스템, 인스펙터·기즈모 경로 | 타일 기즈모가 동작하지 않는다. 랜드스케이프를 옮기면 모든 타일이 함께 움직인다. 설정 변경이 모든 타일에 반영된다 |
| **R1-3** | 5절 자동 변환 | 씬 로드 경로, `TerrainDataCheck` | 5절 규칙 1~8 테스트 통과 |
| **R1-4** | 소비 코드 전환: 심 동기화, 노멀 공유, 월드 절차 생성 원점, 미니맵, `+` 타일 생성, 지형 엔티티 생성 메뉴가 랜드스케이프 격자를 사용 | `TerrainUtility.cpp`, `TerrainSystem.cpp`, `WorldLandscapeMapPanel.cpp`, `EntityFactory.cpp` | 서로 다른 랜드스케이프 사이에서 동기화하지 않는다. `+`로 만든 타일이 격자 위치에 생긴다 |
| **R2-1** | 영역 수집·분배(PaintContext 방식): 브러시 영역에 걸친 타일의 높이·스플랫·속성을 임시 버퍼 하나로 모으고 결과를 다시 나눠 쓰는 API | `TerrainUtility.h/.cpp` | 모으고 바로 나눠 쓰면 데이터가 비트 단위로 같다 |
| **R2-2** | 브러시 핵심 로직을 버퍼 기준으로 바꾸고, 기존 단일 지형 함수는 래퍼로 유지 | `ApplyBrush`, `ApplyPaint`, `ApplyAttributePaint`, `ApplyRamp`, `PasteTerrainRegion` | 단일 타일 결과가 변경 전과 같다(회귀 테스트) |
| **R2-3** | 뷰포트: 랜드스케이프 타일 전체 레이캐스트, 붓질마다 적용, 영향받은 타일만 Undo 스냅샷 | `SceneViewportPanel.cpp` | 2×2 타일의 모서리를 드래그하는 동안 틈이나 꺾임이 없다. Ctrl+Z 한 번에 모든 타일이 되돌아간다 |
| **R2-4** | Noise 브러시 월드 좌표화, Mirror를 랜드스케이프 중심 기준으로 변경 | `ApplyBrush` | 타일 경계에서 노이즈가 연속이다 |
| **R2-5** | 심 동기화를 안전장치로 유지하고 모서리 4타일 동기화 추가 | `SyncTileEdgeSeam` 계열 | 4타일 모서리에 핀홀이 없다 |
| **R3** | 랜드스케이프 레이어 8칸 관리: 팔레트 우클릭(할당·비우기·새 레이어 에셋·편집기에서 열기), 콘텐츠 브라우저 드래그앤드롭, 더블클릭 열기. 스플라인 페인트·식생의 레이어 선택을 이름 콤보로 교체 | `TerrainEditor.cpp`, `Editor.TerrainEditor.csv` | 인스펙터 없이 레이어 작업을 끝낼 수 있다. 할당 변경은 Undo 가능하다 |
| **R4-1** | 절벽 규칙 통일: `terrainPS`와 기본 지형 그래프의 하드코딩 제거, 랜드스케이프 절벽 설정을 셰이더·바이옴 규칙·이동 차단이 공유 | `terrainPS.hlsl`, `ShaderGraphCompiler.cpp`, `TerrainUtility.cpp`, `NavGrid.cpp`, `BINDING_LAYOUT.md`(상수 버퍼 변경 시) | 절벽 레이어와 경사 범위를 바꾸면 셰이더와 자동 스플랫·이동 차단 결과가 함께 바뀐다. 끄면 칠한 레이어만 보인다 |
| **R4-2** | Triplanar 노멀을 투영 축별로 월드 공간에 재배향한 뒤 합성 | `terrainLayers.hlsli` | 절벽 면의 노멀 디테일이 조명 방향과 맞는다(실환경) |
| **R5-1** | 절차 생성·바이옴·월드 타일 생성을 랜드스케이프 월드 좌표 기준으로 전환 | `TerrainUtility.cpp`, `TerrainEditor.cpp` | 타일 경계에서 생성 결과가 연속이다 |
| **R5-2** | 편집 레이어 리베이스(바뀐 샘플만 Base 재계산), 편집 레이어 조작의 Undo 기록 | `TerrainUtility.cpp`, `TerrainEditor.cpp`, `SceneViewportPanel.cpp` | 편집 레이어를 켠 채 침식 → 브러시 → 가중치 변경을 해도 침식 결과가 유지된다 |
| **R6** | 편집기 통합: 모드 탭(관리·조형·페인트·생성·스플라인·식생), 도구 전환 단축키(`ShortcutManager`), 파괴적 작업 확인 모달(Danger), 로캘 하드코딩 정리, 브러시 프리셋 저장 | `TerrainEditor.h/.cpp`, `EditorActionRegistry.cpp`, CSV | `EditorUXTestGuidelines.md` 기준 통과 |

### 6.2 렌더 트랙 (R1·R2 이후, [TerrainWaterPlan.md](TerrainWaterPlan.md) W0 경계 확정 후)

- **선행 경계(W0):** 수면(`W2~W4`)은 지형 G-Buffer 및 `V3` VT 캐시 밖의 `ForwardTransparent`/OIT 패스로 분리하고, 지형 내부에는 정적 젖음/웅덩이(`W1`)만 남긴다. (`W1`의 시간 기반 잔물결 노멀은 근거리 동적 오버레이로 분리해 VT 캐시 오염을 막는다.)

| 단계 | 작업 | 주요 대상 | 완료 기준 |
|---|---|---|---|
| **V0** | 기준 측정: 1024 해상도, 8레이어, 16×16 청크, 같은 카메라에서 G-Buffer GPU 시간과 픽셀당 겹친 레이어 수 | `MetricsPanel` | 측정 조건과 수치가 `ImplementationLog.md`에 기록됨 |
| **V1** | 청크별 활성 레이어 마스크를 상수로 전달하고, 블렌드를 "최대 점수 루프 → 누적 루프" 두 단계로 바꿔 레이어 배열 제거 | `TerrainSystem.cpp`, `terrainLayers.hlsli`, `BINDING_LAYOUT.md` | 화면 결과가 같다. V0 대비 GPU 시간 기록 |
| **V2** | `ShaderCompiler`에 define 지원 추가. 마스크를 키로 한 변형 캐시와 PSO. 변형을 컴파일하는 동안은 V1 경로로 대체. Terrain 도메인 그래프 머티리얼도 같은 변형 생성 | `ShaderCompiler.h/.cpp`, `ShaderGraphCompiler.cpp`, `TerrainSystem.cpp` | 페인트 중 새 조합이 생겨도 멈춤이 없다. V1 대비 GPU 시간 기록 |
| **V3** | 원거리 VT 캐시: FP-27의 27-01~27-03을 지형 생산 패스로 적용. 거리 임계값 밖의 완만한 면만 VT. R2 DirtyRect로 페이지 무효화. 다중 뷰포트 피드백 병합. 미지원 백엔드는 직접 셰이딩 | 신규 VT 모듈, `terrainPS.hlsl`, RHI 4종, `BINDING_LAYOUT.md` | 근거리·원거리 경계에 이음새가 없다. 페인트 후 페이지가 갱신된다. VRAM·GPU 시간 비교 기록 |

---

## 7. 검증 기준

빌드와 테스트는 사용자가 직접 실행한다.

```powershell
cmake --build --preset x64-ninja-debug --target GenerateLocalization Editor Client TerrainDataCheck ShaderGraphCheck NavigationAICheck
ctest --test-dir out/build/x64-ninja-debug -R "^(TerrainDataCheck|ShaderGraphCheck|NavigationAICheck)$" --output-on-failure
```

### 7.1 `TerrainDataCheck` 추가 항목

- R1: 랜드스케이프 직렬화 왕복, 타일 월드 행렬 = 랜드스케이프 × 격자 오프셋, 설정 전파, 자동 변환 규칙 1~8(위치 보존, 조건 불일치 분리, 재실행 시 결과 동일).
- R2: 수집·분배 왕복 일치, 단일 타일 브러시 결과 회귀, 타일 경계를 걸친 Raise/Smooth/Noise 후 경계 정점·안쪽 한 칸 연속성, 모서리 4타일 일치.
- R4: 절벽 설정이 바이옴 규칙과 이동 차단에 같은 값으로 쓰임.
- R5: 편집 레이어 리베이스(바뀐 샘플만 재계산, 클램프 지점의 Base 유지).

### 7.2 실환경

- 미니맵 방향, 클릭 이동(R0).
- 기존 멀티 타일 씬을 열었을 때 위치·모양 동일, 알림 표시, 저장 전 파일 미변경(R1).
- 2×2 타일 동시 조각·페인트, 드래그 중 이음새 없음, Undo 한 번에 복원(R2).
- 절벽 레이어 변경·끄기, Triplanar 노멀 조명(R4).
- 독립 Client에서 같은 렌더링·충돌·내비게이션(R1·R4).

### 7.3 성능

V0 기준으로 V1·V2·V3 각각의 G-Buffer GPU 시간, VRAM, 페인트 중 프레임 시간을 같은 장면·카메라·해상도에서 비교한다. 측정하지 않은 수치는 통과로 기록하지 않는다.

---

## 8. 미결 사항

| 항목 | 결정 시점 |
|---|---|
| 편집 레이어 직렬화 여부(`.bamterrain` v3 포함 또는 저장 시 병합 안내) | R5-2 |
| 공유 필드를 타일에서 완전히 제거할지 | R1 이후, 복제로 인한 실제 문제가 확인되면 |
| 대표 타일과 설정이 다를 때 변환 후 보이는 결과 차이의 허용 범위 | R1-3 테스트 시 |
| 레시피·바이옴 규칙 에셋화(`.bamterrainrecipe.json`) | R5-1 |
| VT 거리 임계값, 페이지 크기, 텍셀 밀도, 물리 캐시 크기 | V3 착수 전(FP-27 5절 조사) |
| 8레이어 초과(레이어 텍스처 `Texture2DArray`) | 범위 밖. 필요가 확인되면 별도 계획 |
| 높이맵으로 표현할 수 없는 수직 절벽·오버행 | 범위 밖. 바위 메시 배치로 다룸 |

---

## 9. 갱신이 필요한 기존 문서

- `TerrainLandscapeAdvancementPlan.md`: 상태 줄에 이 문서 링크 추가. L6-1·L6-2·L7-4의 문서·코드 차이를 표시.
- `DevelopmentPriorities.md` 1절: 이 문서 항목 추가.
- `Shader/BINDING_LAYOUT.md`: R4-1, V1, V3에서 상수·바인딩이 바뀔 때 같은 단계에서 갱신.
- `UserGuide/TerrainAndLandscape.md`: R1·R2·R3·R6 완료 후 사용법 갱신.
- `ImplementationLog.md`: 각 단계 완료 시 변경 내용, 검증 결과, 미검증 항목 기록.
