# 터레인 및 랜드스케이프 (Terrain & Landscape)

[사용자 가이드 목차](README.md) · [에디터 기본 작업](EditorWorkflow.md) · [API 레퍼런스](../APIReference/World/TerrainSpline.md)

- 기준 커밋: `216cc25a` (2026-12-03 KST, Phase L0~L7 전체 반영 기준)
- 상태 표기: **코드 확인** (실환경 검증은 빌드 및 `TerrainDataCheck` 실행 후 확인)

BamEngine의 터레인·랜드스케이프 시스템은 단일 고해상도 지형(최대 1024×1024, 16×16 청크 4단계 LOD)부터 멀티 타일 오픈 월드 스트리밍, PBR 8레이어 셰이딩, 스플라인 도로·강 변형, 프로시저럴 식생, 절차적 지형 제작, 비파괴 편집 레이어까지 지원한다.

---

## 1. 지형 생성 및 데이터 저장

1. **Hierarchy** 패널 빈 영역 우클릭 → **Create → Terrain**으로 지형 엔티티를 생성한다.
2. **Inspector**의 `TerrainComponent`에서 크기(`Width`, `Length`), 최대 고도(`MaxHeight`), 분할 해상도(`Resolution`, 1~1024)를 설정한다.
3. 씬(`.bamscene.json`)을 저장하면 지형의 높이·스플랫·속성 데이터가 씬 옆의 바이너리 파일(`.bamterrain` v2)로 자동 저장되며 `DataPath`에 연결된다.
4. **외부 하이트맵 입출력**: `Terrain Editor` 하단에서 16비트 PNG 또는 리틀 엔디언 RAW(`.raw`, `.r16`) 하이트맵을 가져오거나 내보낼 수 있다(해상도가 다르면 자동 바이리니어 리샘플링).

---

## 2. 지형 편집기(`Terrain Editor`) 기본 조작

**Scene Editing → Terrain Editor** 패널을 열고, Hierarchy에서 지형 엔티티를 선택한 뒤 **편집 활성화(Sculpt On)** 버튼을 켜면 Scene View 좌클릭이 선택 대신 지형 편집으로 전환된다.

### 2.1 도구 4종

| 도구 | 용도 |
|---|---|
| **조형 (`Sculpt`)** | 10종 브러시로 지형 높이를 조각한다. |
| **레이어 페인트 (`Paint`)** | 최대 8개 스플랫 레이어(알베도 썸네일 팔레트)를 칠한다. 높이·경사 자동 마스크 지원. |
| **속성 (`Attribute`)** | 시각 레이어와 별개로 `None`(지우기), `Blocked`(이동 불가), `Water`(물가/수면), `Hole`(지형 구멍) 속성을 칠한다. |
| **복사/붙여넣기 (`Copy/Paste`)** | `Alt+클릭`으로 지형 구간의 높이 오프셋과 스플랫 가중치를 캡처하고, 좌클릭으로 다른 위치에 블렌딩해 붙여넣는다. |

### 2.2 조형(Sculpt) 브러시 10종

| 브러시 | 동작 |
|---|---|
| `Raise` / `Lower` | 지형을 높이거나 낮춘다. |
| `Smooth` | 주변 4이웃 평균으로 급경사·노이즈를 부드럽게 다듬는다. |
| `Flatten` | `TargetHeight` 높이로 평탄화한다(`Alt+클릭`으로 목표 높이를 지형에서 바로 추출 가능). |
| `Noise` | `NoiseScale`·`Seed` 기반 절차적 노이즈를 국소적으로 덧입힌다. |
| `Terrace` | `TerraceSteps` 단계의 계단식 지형(메사·단구)으로 스냅한다. |
| `Ramp` | 시작점에서 끝점까지 드래그하여 두 지점을 잇는 선형 경사로를 만든다. |
| `Erode` | 급경사·돌출부를 깎아내며 국소 침식을 적용한다. |
| `Pinch` | 브러시 중심 쪽으로 지형 윤곽을 모아 날카로운 능선을 만든다. |
| `Clay` | 영역 평균 높이 위로 평탄하게 살을 쌓아 올린다. |

### 2.3 뷰포트 단축키 및 모디파이어

에디터 단축키는 `ShortcutManager`(단축키 설정 창)에서 조회 및 재바인딩할 수 있다.

| 입력 | 동작 | 적용 문맥 |
|---|---|---|
| `[` / `]` | 브러시 반경 작게 / 크게 | 지형 편집 활성 시 (Viewport) |
| `Shift + [` / `Shift + ]` | 브러시 강도 약하게 / 강하게 | 지형 편집 활성 시 (Viewport) |
| `1` ~ `8` | 스플랫 레이어 1~8 선택 | `Paint` 도구 활성 시 (Viewport) |
| `M` / `Shift + M` | X축 대칭 / Z축 대칭 토글 | 지형 편집 활성 시 (Viewport) |
| `Alt + 좌클릭` | **높이 스포이드**(`Sculpt`: Flatten 목표 높이 추출) / **영역 복사**(`Copy/Paste`) | Scene View |
| `Shift + 좌드래그` | 임시 `Smooth` 브러시 전환 | `Sculpt` 도구 활성 시 |
| `Ctrl + 좌드래그` | 브러시 반전 (`Raise` ↔ `Lower`) | `Sculpt` 도구 활성 시 |
| `Ctrl + Z` / `Ctrl + Y` | 스트로크·필터·레시피 단위 Undo / Redo | 전역 |

---

## 3. 전문 브러시 & 비파괴 편집 워크플로 (L7)

### 3.1 커스텀 폴오프 & 알파 스탬프
- **감쇠 커브 (`Falloff Curve`)**: `Smooth`, `Linear`, `Spherical`(둥근 돔), `Tip`(뾰족한 봉우리) 중 선택한다.
- **알파 스탬프 (`Alpha Stamp & Stroke`)**: 내장 4종(`Soft Star`, `Crater Rim`, `Rocky Ridge`, `Rounded Square`) 또는 외부 그레이스케일 이미지(`PNG`/`JPG`/`BMP`/`RAW`)를 브러시 모양으로 적용한다.
- **스트로크 제어**: 스탬프 회전(`Stamp Rotation`), 스트로크 방향 추종(`Follow Stroke Direction`), 회전/스케일 지터(`Rotation/Scale Jitter`), 스탬프 간격(`Stroke Spacing`)을 조절할 수 있다.
- **표면 투영 3D 브러시 데칼**: Scene View에서 브러시 링이 지형 기복에 밀착 투영되며, 알파 스탬프 사용 시 회전 방향 지시선과 X/Z 대칭 미러 프리뷰가 함께 표시된다.

### 3.2 비파괴 편집 레이어 (`Non-Destructive Edit Layers`)
1. `Terrain Editor`의 **비파괴 편집 레이어** 섹션에서 **비파괴 편집 레이어 활성화**를 누르면 현재 지형이 `Base`로 스냅샷되고 기본 `Sculpt` 레이어가 생성된다.
2. **+ 레이어 추가**로 용도별 레이어(예: `Base`, `Road`, `Detail`)를 분리하고, 라디오 버튼으로 활성 레이어를 선택해 조각한다.
3. 각 레이어의 체크박스로 **가시성 토글**, 슬라이더로 **가중치(0.0 ~ 2.0)**를 실시간 조절할 수 있다.
4. 작업이 확정되면 **레이어 병합(Bake)**으로 최종 `HeightData`에 반영한다.

### 3.3 브러시 프리셋
- 내장 5종(`완만한 언덕`, `날카로운 능선`, `계단식 대지`, `클레이 조형`, `국소 침식`)을 원클릭으로 전환하거나, 현재 브러시·마스크 설정을 **현재 브러시 프리셋 저장**으로 세션 내 저장·재호출할 수 있다.

---

## 4. PBR 8레이어 셰이딩 & 자동 마스크 (L1, L2)

- **레이어 에셋 (`TerrainLayerAsset`)**: 각 슬롯(0~7)에 `Albedo`, `Normal`, `ORMH`(R=AO, G=Roughness, B=Metallic, A=Height), `UseTriplanar`(급경사 UV 늘어짐 방지 3축 투영)를 설정한다.
- **Height-based Blending**: `TerrainComponent`의 `HeightBlendContrast`를 높이면 ORMH의 A 채널(높이)을 기준으로 바위 틈·흙 경계가 선명하게 전환된다.
- **원거리 매크로 타일링**: `MacroTilingScale`, `MacroBlendStartDistance`, `MacroBlendEndDistance`, `MacroBlendStrength`로 원거리 반복 무늬(타일링 아티팩트)를 완화한다.
- **페인트 자동 마스크**: `Paint` 도구에서 **높이 범위(`MinHeight`~`MaxHeight`)**와 **경사 범위(`MinSlopeDeg`~`MaxSlopeDeg`)**를 켜면 조건에 맞는 정점(예: 급경사 절벽에만 암석 칠하기)만 자동으로 칠해진다.

---

## 5. 절차적 지형 제작 & 침식 (L2, L6)

### 5.1 절차적 랜드스케이프 레시피 (L6)
`Terrain Editor`의 **절차적 랜드스케이프 레시피 (L6)** 섹션에서 대표 프리셋을 선택해 즉시 지형을 생성할 수 있다.
- **산맥 (`Mountain Range`)**: Domain Warp + Ridged + Billow + 열/수력 침식
- **협곡 (`Canyon`)**: Domain Warp + Fbm + Terrace(계단식 절벽)
- **군도·해안 (`Archipelago`)**: Voronoi + Billow + Clamp
- **바이옴 자동 스플랫 함께 적용**: 체크 시 고도·경사 규칙으로 8레이어 스플랫과 저지대 `Water`·급경사 `Blocked` 속성을 자동 베이크한다(기존 `Hole` 구멍은 보존).
- **월드 전체 타일 일괄 생성 (심 없음)**: 멀티 타일 씬에서 모든 타일을 월드 연속 좌표로 일괄 생성하고 경계 심을 자동 동기화한다.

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
  cmake --build build --target GenerateLocalization Editor Client TerrainDataCheck
  ctest --test-dir build -R TerrainDataCheck --output-on-failure
  ```
- **로캘 문구가 키 이름 그대로 보일 때**: `GenerateLocalization` 타깃을 빌드해 `Engine.csv` / `Editor.TerrainEditor.csv` / `Editor.Action.csv`에서 JSON 번역본을 재생성한다.
- **편집이 뷰포트에서 안 될 때**: (1) `Terrain Editor`에서 **편집 활성화** 버튼이 켜져 있는지, (2) 대상 지형 엔티티가 선택되어 있는지, (3) `TerrainComponent`가 활성화(`Enable`) 상태인지 확인한다.
