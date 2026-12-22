# 터레인 및 랜드스케이프 (Terrain & Landscape)

[사용자 가이드 목차](README.md) · [에디터 기본 작업](EditorWorkflow.md) · [API 레퍼런스](../APIReference/World/TerrainSpline.md)

- 기준 커밋: `3ee0735b` 이후 (2026-12-08 KST, 랜드스케이프 개편 R0~R6 · 근거리 POM · 드래그 최적화 반영)
- 상태 표기: **코드 확인** (자동 단위 테스트 `TerrainDataCheck` / `ShaderGraphCheck` / `NavigationAICheck` 통과, 에디터 실환경 확인은 `LandScapeLab`에서 진행)

> **최신 동기화 (2026-12-23):** [현재 변경 대조 및 실습/검증 범위](#2026-12-23-최신-구현-대조-b75a19b5). 이 절이 변경된 부분에 우선하며 아래 원 작성 기준과 과거 검증 기록은 유지한다.

BamEngine의 터레인·랜드스케이프 시스템은 단일 고해상도 지형(최대 1024×1024, 16×16 청크 4단계 LOD)과 **`LandscapeComponent` 기반 멀티 타일 격자**를 중심으로 동작하며, PBR 8레이어 셰이딩, 근거리 POM, 절벽 규칙 통일, 스플라인 도로·강 변형, 프로시저럴 식생, 절차적 지형 제작, 비파괴 편집 레이어까지 지원한다.

---

## 1. 랜드스케이프와 타일 구조 (R1)

1. **Hierarchy** 패널 빈 영역 우클릭 → **Create → Terrain**으로 지형(또는 랜드스케이프)을 생성한다.
2. **단일 소유자(`LandscapeComponent`)**: 여러 타일을 묶는 랜드스케이프 엔티티가 공유 설정(`TileWidth`, `TileLength`, `MaxHeight`, `TileResolution`, `Layers`, `TerrainMaterial`, `FoliageLayers`, 절벽/LOD 설정)을 소유하며, 각 자식 타일(`TerrainComponent`)은 `(TileX, TileZ)` 격자 위치와 높이·스플랫·속성 데이터만 가진다.
   - 타일의 로컬 Transform은 격자 `(TileX × TileWidth, 0, TileZ × TileLength)`로 고정되며, 기즈모·인스펙터에서 임의로 회전/이동할 수 없다.
   - 구형 씬을 열면 조건이 맞는 지형들이 자동으로 `LandscapeComponent` 아래로 묶여 변환된다(저장은 사용자가 저장할 때만 반영).
3. 씬(`.bamscene.json`)을 저장하면 각 타일의 높이·스플랫·속성 데이터가 씬 옆의 바이너리 파일(`.bamterrain` v2)로 자동 저장되며 `DataPath`에 연결된다.

---

## 2. 지형 편집기(`Terrain Editor`) 6개 탭과 조작 (R3, R6)

**Scene Editing → Terrain Editor** 패널을 열고, Hierarchy에서 지형(타일) 엔티티를 선택한 뒤 **편집 활성화(`Shift+T`)** 버튼을 켜면 Scene View 좌클릭이 선택 대신 지형 편집으로 전환된다.

### 2.1 모드 탭 6종

| 탭 | 단축키 | 주요 기능 |
|---|---|---|
| **관리 (`Manage`)** | `Shift + 1` | 16비트 PNG/RAW 하이트맵 가져오기·내보내기, 지형 초기화(Danger 모달), 비파괴 편집 레이어(활성화·추가·가시성·가중치·병합) |
| **조형 (`Sculpt`)** | `Shift + 2` | 조형 브러시 10종(4열 그리드) / 복사·붙여넣기, 반경·강도·감쇠 커브, X/Z 대칭, 알파 스탬프, 사용자 브러시 프리셋 저장 |
| **페인트 (`Paint`)** | `Shift + 3` | 레이어 페인트(8칸 팔레트) / 속성 페인트(`None`/`Blocked`/`Water`/`Hole`), 높이·경사 자동 마스크 |
| **생성 (`Generate`)** | `Shift + 4` | 단일 노이즈 절차 생성(멀티 타일 연속), 랜드스케이프 레시피(`Mountain`/`Canyon`/`Archipelago`), 바이옴 자동 스플랫, 월드 타일 일괄 생성(Danger 모달), 열/수력 침식 |
| **스플라인 (`Spline`)** | `Shift + 5` | 스플라인 대상 선택, 도로/강 변형 모드, 레이어 이름 콤보 페인트, 속성 페인트 |
| **식생 (`Foliage`)** | `Shift + 6` | 식생 규칙별 대상 레이어 이름 콤보 선택 및 `FoliageLayers` 속성 편집 |

> **지형 초기화**와 **편집 레이어 병합(Bake)**은 확인 창을 거친다. **월드 타일 미리보기**는 `적용`을 누를 때만 원본을 변경한다.

### 2.2 조형(Sculpt) 브러시 10종 및 멀티 타일 편집 (R2)

- 타일 경계를 가로질러 브러시를 드래그하면 **랜드스케이프 전체 영역을 모아 한 번에 처리**하므로 타일 사이에 틈이나 꺾임이 생기지 않는다(`Noise` 브러시도 타일 경계에서 연속).
- **X/Z 대칭(`Mirror X/Z`)**은 대상 타일이 아니라 **랜드스케이프 전체 격자 정중앙**을 기준으로 대칭 적용된다.
- 스트로크 중 건드린 모든 타일은 **단일 Undo(`Ctrl+Z`)**로 함께 되돌려진다.

| 브러시 | 동작 |
|---|---|
| `Raise` / `Lower` | 지형을 높이거나 낮춘다. |
| `Smooth` | 주변 4이웃 평균으로 급경사·노이즈를 부드럽게 다듬는다. |
| `Flatten` | `TargetHeight` 높이로 평탄화한다(`Alt+클릭`으로 목표 높이를 지형에서 바로 추출 가능). |
| `Noise` | `NoiseScale`·`Seed` 기반 절차적 노이즈를 랜드스케이프 연속 좌표로 덧입힌다. |
| `Terrace` | `TerraceSteps` 단계의 계단식 지형(메사·단구)으로 스냅한다. `TerraceSharpness`(계단 날카로움, 기본 0.5)가 1이면 가장 가까운 단으로 끊어 맞춰 라이저가 한 칸이고, 격자와 비스듬한 라이저는 톱니(절벽 레이어 지그재그)가 된다. 작을수록 단 사이를 부드럽게 이어 라이저가 여러 칸에 걸치며 등고선을 따라 매끄럽다. 목표는 스트로크 시작 높이로 정하므로 오래 눌러도 더 날카로워지지 않는다(더 깎으려면 마우스를 뗐다가 다시 칠한다). |
| `Ramp` | 시작점에서 끝점까지 드래그하여 두 지점을 잇는 선형 경사로를 만든다. |
| `Erode` | 급경사·돌출부를 깎아내며 국소 침식을 적용한다. |
| `Pinch` | 브러시 중심 쪽으로 지형 윤곽을 모아 날카로운 능선을 만든다. |
| `Clay` | 영역 평균 높이 위로 평탄하게 살을 쌓아 올린다. |

### 2.3 레이어 팔레트 8칸 직접 관리 (R3)

**페인트** 탭의 8칸 팔레트에서 인스펙터를 열지 않고도 레이어를 바로 관리할 수 있다(모든 할당/비우기는 `Ctrl+Z` Undo 지원).
- **우클릭 컨텍스트 메뉴**: `레이어 할당...`(검색 팝업), `슬롯 비우기`, `새 레이어 에셋`(생성 후 자동 할당·편집기 열기), `편집기에서 열기`
- **드래그앤드롭**: 콘텐츠 브라우저에서 `.bamterrainlayer.json` 에셋을 팔레트 칸으로 드롭해 즉시 할당
- **더블클릭**: 할당된 팔레트 칸을 더블클릭하면 `TerrainLayerEditor`가 열린다.

### 2.4 뷰포트 단축키 및 모디파이어

에디터 단축키는 `ShortcutManager`(단축키 설정 창)에서 조회 및 재바인딩할 수 있다.

| 입력 | 동작 | 적용 문맥 |
|---|---|---|
| `Shift + T` | 브러시 편집 켜기/끄기 | 대상 지형 선택 시 (Viewport) |
| `Shift + 1` ~ `Shift + 6` | `관리`·`조형`·`페인트`·`생성`·`스플라인`·`식생` 탭 전환 | 대상 지형 선택 시 (Viewport) |
| `[` / `]` | 브러시 반경 작게 / 크게 | 지형 편집 활성 시 (Viewport) |
| `Shift + [` / `Shift + ]` | 브러시 강도 약하게 / 강하게 | 지형 편집 활성 시 (Viewport) |
| `1` ~ `8` | 스플랫 레이어 1~8 선택 | `Paint` 도구 활성 시 (Viewport) |
| `M` / `Shift + M` | X축 대칭 / Z축 대칭 토글 | 지형 편집 활성 시 (Viewport) |
| `Alt + 좌클릭` | **높이 스포이드**(`Sculpt`: Flatten 목표 높이 추출) / **영역 복사**(`Copy/Paste`) | Scene View |
| `Shift + 좌드래그` | 임시 `Smooth` 브러시 전환 | `Sculpt` 도구 활성 시 |
| `Ctrl + 좌드래그` | 브러시 반전 (`Raise` ↔ `Lower`) | `Sculpt` 도구 활성 시 |
| `Ctrl + Z` / `Ctrl + Y` | 스트로크·필터·레시피·레이어 편집 Undo / Redo | 전역 |

---

## 3. 전문 브러시 & 비파괴 편집 워크플로 (L7)

### 3.1 커스텀 폴오프 & 알파 스탬프
- **감쇠 커브 (`Falloff Curve`)**: `Smooth`, `Linear`, `Spherical`(둥근 돔), `Tip`(뾰족한 봉우리) 중 선택한다.
- **알파 스탬프 (`Alpha Stamp & Stroke`)**: 내장 4종(`Soft Star`, `Crater Rim`, `Rocky Ridge`, `Rounded Square`) 또는 외부 그레이스케일 이미지(`PNG`/`JPG`/`BMP`/`RAW`)를 브러시 모양으로 적용한다.
- **스트로크 제어**: 스탬프 회전(`Stamp Rotation`), 스트로크 방향 추종(`Follow Stroke Direction`), 회전/스케일 지터(`Rotation/Scale Jitter`), 스탬프 간격(`Stroke Spacing`)을 조절할 수 있다.
- **표면 투영 3D 브러시 데칼**: Scene View에서 브러시 링이 지형 기복에 밀착 투영되며, 알파 스탬프 사용 시 회전 방향 지시선과 X/Z 대칭 미러 프리뷰가 함께 표시된다.

### 3.2 비파괴 편집 레이어 (`Non-Destructive Edit Layers`) (R5-2)
1. **관리** 탭의 **비파괴 편집 레이어** 섹션에서 **비파괴 편집 레이어 활성화**를 누르면 현재 지형이 `Base`로 스냅샷되고 기본 `Sculpt` 레이어가 생성된다(랜드스케이프 전체 타일에 적용).
2. **+ 레이어 추가**로 용도별 레이어(`Layer 2` 등)를 분리하고, 라디오 버튼으로 활성 레이어를 선택해 조각한다.
3. 각 레이어의 체크박스로 **가시성 토글**, 슬라이더로 **가중치(0.0 ~ 2.0)**를 실시간 조절할 수 있으며, 모든 편집 레이어 조작은 `Ctrl+Z`로 되돌릴 수 있다.
4. 침식·절차 생성·스플라인·하이트맵 가져오기 같은 일괄 작업을 실행해도 바뀐 샘플만 `BaseHeightData`로 리베이스되므로, 이후 브러시 가중치를 바꿔도 일괄 작업 결과가 유지된다.
5. 작업이 확정되면 **레이어 병합(Bake)**(확인 모달)으로 최종 `HeightData`에 반영한다.

### 3.3 브러시 프리셋 (R6)
- 내장 5종(`완만한 언덕`, `날카로운 능선`, `계단식 대지`, `클레이 조형`, `국소 침식`)을 원클릭으로 전환할 수 있다.
- 프리셋 이름을 입력하고 **현재 브러시 프리셋 저장**을 누르면 프로젝트의 `.bam/terrain_brush_presets.json`에 영속 저장되어 에디터를 다시 열어도 유지되며, `X` 버튼으로 삭제할 수 있다.

---

## 4. PBR 8레이어 셰이딩 · 절벽 규칙 · POM (L1, L2, R4)

- **레이어 에셋 (`TerrainLayerAsset`)**: 각 슬롯(0~7)에 `Albedo`, `Normal`, `ORMH`(R=AO, G=Roughness, B=Metallic, A=Height), `UseTriplanar`(급경사 3축 투영, R4-2에서 월드 공간 노멀 재배향 적용), `UseStochasticTiling`(평면 및 Triplanar 타일 반복 완화), `Walkable`, `NavCost`, `SurfaceType`을 설정한다.
- **절벽 규칙 통일 (R4-1)**: `LandscapeComponent`의 `ApplyCliffLayer`, `CliffLayerIndex`, `CliffStartSlopeDeg`, `CliffEndSlopeDeg`, `WalkableMaxSlopeDeg`를 기본 셰이더(`terrainPS.hlsl`), 기본 지형 셰이더 그래프, 바이옴 자동 스플랫, 내비게이션(`NavGrid`)이 함께 공유한다. `ApplyCliffLayer`를 끄면 칠한 레이어만 표시된다.
- **Height-based Blending & 근거리 POM**: `HeightBlendContrast`로 레이어 경계 대비를 조절하며, 기본 지형 셰이더에서 평면·Triplanar 레이어에 `ORMH`가 연결되어 있으면 카메라 32m 이내에서 `ORMH.A` 기반 근거리 POM(시차 폐색 매핑)이 적용된다.
- **타일 반복 완화**: 평면은 인접 타일 세 장의 회전과 오프셋을 섞는다. Triplanar와 함께 켜면 각 투영면의 삼각 격자에서 타일별 방향·크기·시작점을 바꿔 섞는다. 결 방향을 유지해야 하는 지층은 반복 완화를 끄면 된다. 반복 무늬를 줄이지만 원본의 특징적인 바위 형태가 다시 보일 수 있다.
- **원거리 매크로 타일링**: `MacroTilingScale`, `MacroBlendStartDistance`, `MacroBlendEndDistance`, `MacroBlendStrength`로 원거리 반복 무늬를 완화한다.
- **절벽 암반 표현**: 자동 절벽 레이어에 Triplanar와 타일 반복 완화를 모두 켜고 높이가 포함된 ORMH를 연결하면 큰 암반의 색 변화와 균열이 생긴다. 노멀 맵을 연결하면 큰 돌출부의 결도 보인다. `MacroTilingScale`이 작을수록 암반이 커진다. `MacroBlendStrength`가 0이면 효과가 꺼지고 0.5부터 최대 강도다. 두 설정은 원거리 매크로에도 쓰인다. 표면 음영만 변하므로 실루엣과 충돌은 유지된다.
- **페인트 자동 마스크**: `Paint` 도구에서 **높이 범위(`MinHeight`~`MaxHeight`)**와 **경사 범위(`MinSlopeDeg`~`MaxSlopeDeg`)**를 켜면 조건에 맞는 정점만 자동으로 칠해진다.
- **커스텀 셰이더 그래프**: 머티리얼 에디터에서 도메인을 `Terrain`으로 설정하고 `Terrain.LayerBlend`, `Terrain.LayerSample`, `Terrain.CliffWeight`, `Terrain.CliffSample` 노드로 커스텀 지형 머티리얼을 작성해 `LandscapeComponent::TerrainMaterial`에 연결할 수 있다(DX12 전용).

---

## 5. 절차적 지형 제작 & 침식 (L2, L6)

### 5.1 절차적 랜드스케이프 레시피 (L6)
`Terrain Editor`의 **절차적 랜드스케이프 레시피 (L6)** 섹션에서 대표 프리셋을 선택해 즉시 지형을 생성할 수 있다.
- **산맥 (`Mountain Range`)**: Domain Warp + Ridged + Billow + 열/수력 침식
- **협곡 (`Canyon`)**: Domain Warp + Fbm + Terrace(계단식 절벽)
- **군도·해안 (`Archipelago`)**: Voronoi + Billow + Clamp
- **바이옴 자동 스플랫 함께 적용**: 체크 시 고도·경사 규칙으로 8레이어 스플랫과 저지대 `Water`·급경사 `Blocked` 속성을 자동 베이크한다(기존 `Hole` 구멍은 보존).

#### 월드 타일 미리보기

1. 랜드스케이프의 식생 규칙에 잔디와 바위 타입을 각각 연결하고 대상 레이어를 초지 0과 설정한 절벽 슬롯으로 지정한다. 절벽 레이어를 켜고 바위 규칙의 허용 경사에 급경사를 포함한다. 타입은 자동으로 추가되지 않는다.
2. **생성 → 월드 타일 미리보기**에서 시드와 대상 개수를 확인한다. 랜드스케이프 소속이면 해당 그룹 전체, 단독 터레인이면 씬의 모든 단독 터레인이 대상이다. 모두 로드되어 있어야 하며 격자 규격이 같고 좌표가 중복되지 않아야 한다.
3. 슬라이더로 타일별 높이와 규칙별 배치 후보 수를 확인한다. 밝을수록 높다. 화면에 보이는 개수는 리소스와 컬링에 따라 달라진다. **취소**하면 원본이 유지된다.
4. **적용**하면 기본 높이와 편집 레이어 밖의 조각을 덮어쓴다. 편집 레이어 델타는 새 높이에 합성한다. 자동 스플랫을 켜면 페인트 8채널을 교체하며 기존 Hole·Water·Blocked는 이전 자동 생성분까지 유지한다. 끄면 기존 페인트와 속성을 그대로 쓴다.
5. 적용 직후 `Ctrl+Z`로 전체 타일을 함께 되돌릴 수 있다. 씬 저장 시 합성 결과를 저장하며 재열기 후 개별 조각 레이어는 복원되지 않는다.

### 5.2 단일 노이즈 & 침식 필터 (L2)
- `Procedural & Erosion` 섹션에서 fBM / Ridged / Billow 단일 노이즈 생성, 안식각 기반 **열 침식(Thermal Erosion)**, 물방울 기반 **수력 침식(Hydraulic Erosion)**을 개별 적용할 수 있다(Undo 지원).

---

## 6. 스플라인 연동 — 도로·강 제작 (L3)

1. 씬에 `SplineComponent`가 붙은 엔티티를 배치하고 제어점을 편집한다.
2. `Terrain Editor`의 **스플라인 지형 변형·페인트** 섹션에서 대상 스플라인을 선택한다.
3. **변형 모드**(`평탄화(도로)` / `성토 전용` / `절토 전용(강/파기)`), 중심 폭(`Width`), 감쇠 폭(`Falloff`), 높이 오프셋(`Height Offset`)과 자동 페인트할 레이어·속성(`Water` 등)을 지정한다.
4. **스플라인 변형 + 페인트 일괄 적용**을 누르면 경로를 따라 지형 변형과 페인팅이 한 번에 적용된다(Undo 지원).

---

## 7. 멀티 타일 랜드스케이프 & 월드 오버뷰 패널 (L0, L4)

### 7.1 청크 LOD · 비동기 스트리밍 · 프록시
- **4단계 청크 LOD**: `EnableChunkLOD`, `ChunkCountPerAxis`(최대 16×16), `LOD0Distance` / `LOD1Distance` / `LOD2Distance`, `LODHysteresis`로 거리별 LOD를 제어한다. 청크 4변에 스커트가 자동 생성되어 LOD 경계 크랙(T-junction)을 방지한다.
- **멀티 타일 경계 심 동기화**: 인접 타일은 `(TileX, TileZ)` 좌표로 관리되며, 뷰포트 브러시 스트로크 종료 시 인접 4방향 타일의 경계 높이·스플랫 심이 자동 평균 동기화된다.
- **비동기 디스크 스트리밍 & 원거리 프록시**: `TileStreamingDistance > 0`이면 원거리 타일을 언로드하고 접근 시 백그라운드 스레드에서 `.bamterrain`을 비동기 로드한다(`IsTilePinned`로 특정 타일 고정 가능). `ProxyLodDistance > 0`이면 초원거리 타일을 단일 저해상도 프록시 메시로 대체한다.

### 7.2 `World Landscape Map` 패널
**Scene Editing → World Landscape Map** 패널에서 두 가지 뷰 모드를 전환한다.
- **청크 미니맵 (`Chunk Minimap`)**: 선택 지형의 높이·속성(`Blocked`/`Water`/`Hole`)·청크 LOD·카메라 위치를 탑다운으로 표시하며, 미니맵 클릭 시 Scene View 카메라가 해당 월드 좌표로 즉시 이동한다.
- **월드 타일·파티션 (`World Tiles & Partition`)**: 씬 전체 타일 격자의 상태(`Loaded`/`Proxy`/`Loading`/`Unloaded`/`Pinned`)를 한눈에 확인하고, 더블클릭 카메라 안내, 개별 로드/언로드/핀 토글, **전체 경계 심 동기화**, 인접 빈 칸 `+` 원클릭 타일 추가를 수행한다.

---

## 8. 프로시저럴 식생 & 충돌/내비게이션 연동 (L0, L5)

- **프로시저럴 식생 (`FoliageLayers`)**: `TerrainComponent`의 `FoliageLayers` 목록에 메시·머티리얼·대상 스플랫 레이어(`TargetTerrainLayer`)·최소 가중치·밀도·높이/경사/스케일 범위·법선 정렬·컬링 거리(`CullDistance`)·시드를 등록하면 청크 기반으로 결정적 인스턴싱 렌더링된다.
  - `Hole` 및 `Water` 속성 영역에는 자동 배치되지 않으며, 지형 높이·스플랫·속성을 편집하면 식생 높이가 자동 재스냅된다.
- **구멍(`Hole`) 일관성**: `Attribute` 도구로 `Hole`을 칠한 영역은 G-Buffer 픽셀 절단, 그림자 깊이 패스(`terrainShadowDepthPS.hlsl`), 물리 `Collision::Raycast` 통과, 내비게이션 그리드 모두 일관되게 처리된다.

---

## 9. 검증 및 문제 해결

- **자동 단위 테스트 실행**:
  ```powershell
  cmake --build --preset x64-ninja-debug --target GenerateLocalization Editor Client TerrainDataCheck ShaderGraphCheck NavigationAICheck
  ctest --test-dir out/build/x64-ninja-debug -R "^(TerrainDataCheck|ShaderGraphCheck|NavigationAICheck)$" --output-on-failure
  ```
- **로캘 문구가 키 이름 그대로 보일 때**: `GenerateLocalization` 타깃을 빌드해 `Engine.csv` / `Editor.TerrainEditor.csv` / `Editor.Action.csv`에서 JSON 번역본을 재생성한다.
- **편집이 뷰포트에서 안 될 때**: (1) `Terrain Editor`에서 **편집 활성화** 버튼이 켜져 있는지, (2) 대상 지형 엔티티가 선택되어 있는지, (3) `TerrainComponent`가 활성화(`Enable`) 상태인지 확인한다.

## 2026-12-23 최신 구현 대조 (b75a19b5)

최신 강/폭포 경로는 스플라인 단면과 PBF/SSFR 표면 및 거품을 별도로 확인한다. `b75a19b5`의 변경은 TerrainUtility, UnifiedWaterPipeline, ParticleFluidSimulationManager, 관련 셰이더에 반영되어 있다. 상류/하류 이음부, 사면과 강변, 수면 아래 바닥을 동일 카메라/노출로 비교하고 지형·물 에셋 저장 전 Undo를 확인한다. [통합 물 설계](../Plans/Rendering/UnifiedWaterLiquidPipelinePlan.md) · [TerrainWater](../Plans/World/TerrainWaterPlan.md). 기존 테스트 통과 기록은 해당 실행 시점에만 적용한다.
