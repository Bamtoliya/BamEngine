# Terrain / Spline

[API 목차](../README.md) · [API 감사](../APIAudit.md) · [사용자 가이드](../../UserGuide/TerrainAndLandscape.md)

- 기준 커밋: `216cc25a` (2026-12-03 KST, Phase L0~L7 반영)
- API 안정성: **Preview** (문서 작성자 제안 등급, 엔진의 공식 호환성 보증 아님)
- 검증: 공개 선언 및 구현·단위 테스트(`TerrainDataCheck.cpp`) 정적 확인. 신규 빌드·실행 미수행.

---

## 1. TerrainComponent & 런타임 상태

`Engine::TerrainComponent` (`Engine/Source/Terrain/Public/TerrainComponent.h`)가 지형 데이터의 구성 경계다.

- **기본 지형 규격**: `Width`, `Length`, `MaxHeight`, `Resolution`(1~1024), `DataPath`(`.bamterrain` v2 가상 URI), `TerrainMaterial`, `Layers`(최대 8개 `TerrainLayerSlot`).
- **청크 분할 & 4단계 LOD (L0)**: `EnableChunkLOD`, `ChunkCountPerAxis`(최대 16), `LOD0Distance`, `LOD1Distance`, `LOD2Distance`, `LODHysteresis`, `StreamingLoadDistance`. 패스별 LOD 히스테리시스 격리는 `TerrainChunkRuntime::PassLODs`로 관리된다.
- **PBR 표면 셰이딩 (L1)**: `HeightBlendContrast`, `MacroTilingScale`, `MacroBlendStartDistance`, `MacroBlendEndDistance`, `MacroBlendStrength`. 각 `TerrainLayerAsset`의 `TerrainLayerSettings`는 `AlbedoTexture`, `NormalTexture`, `ORMHTexture`(t16~t23, space3), `UseTriplanar`를 포함한다.
- **멀티 타일 & 비동기 스트리밍 (L4)**: `TileX`, `TileZ`, `IsTilePinned`, `TileStreamingDistance`, `ProxyLodDistance`, 런타임 `TileStreamState`(`Loaded`/`LoadingAsync`/`Unloaded`), `IsTileManuallyUnloaded`, `IsUsingProxyLod`.
- **프로시저럴 식생 (L5)**: `FoliageLayers`(`std::vector<TerrainFoliageLayer>`), 런타임 캐시 `FoliageInstances`(`std::vector<TerrainFoliageInstance>`), `IsFoliageDirty`.
- **비파괴 편집 레이어 (L7-4, 런타임 전용)**: `BaseHeightData`, `EditLayers`(`std::vector<TerrainEditLayer>`), `ActiveEditLayerIndex`.
- **부분 GPU 업로드 마킹 (L0-4)**: `MarkHeightDirty(PixelRect)`, `MarkSplatDirty(PixelRect)`, `MarkAttributeDirty(PixelRect)` 호출 시 `IsFoliageDirty`도 함께 무효화된다.

---

## 2. TerrainUtility 주요 공개 API

`Engine::TerrainUtility` (`Engine/Source/Terrain/Public/TerrainUtility.h`)는 지형 메시 생성, 브러시·스플랫·속성 편집, 절차적 생성·침식, 스플라인 변형, 멀티 타일 심 동기화, 식생 산출, 비파괴 레이어 합성을 제공한다.

### 메시 · 청크 · LOD · 심 동기화
- `CreateGridMesh(...)` / `CreateChunkGridMesh(..., skirtDepth = 0.0f)` / `CreateProxyGridMesh(...)`
- `ComputeChunkRange(...)`, `ComputeChunkLocalBounds(...)`, `ComputeChunkWorldBounds(...)`, `SelectChunkLOD(...)`, `ShouldChunkBeLoaded(...)`, `IsChunkVisibleInFrustum(...)`
- `SyncTileEdgeSeam(a, b, dirX, dirZ)` / `SyncSceneTerrainSeams(registry, editedEntity)`

### 브러시 · 스탬프 · 복사/붙여넣기 · 대칭 (L2, L7)
- `ApplyBrush(terrain, hitWorldPos, worldMatrix, params, dt)`: `ETerrainBrushMode` 10종(`Raise`, `Lower`, `Smooth`, `Flatten`, `Noise`, `Terrace`, `Ramp`, `Erode`, `Pinch`, `Clay`), 커스텀 폴오프(`ETerrainFalloffCurve`), 알파 스탬프, 회전/스케일 지터, X/Z 대칭(`MirrorX`/`MirrorZ`), 활성 편집 레이어 델타 누적 지원.
- `ApplyRamp(...)`, `ApplyPaint(..., mask, mirrorX, mirrorZ)`, `ApplyAttributePaint(...)`
- `EvaluateFalloff(normalizedDist, falloff, curve)`, `SampleAlphaStamp(stamp, u, v)`, `MakeBuiltinAlphaStamp(presetIndex, size)`, `LoadAlphaStampFromFile(filePath, outStamp)`
- `SampleHeightWorld(terrain, worldMatrix, worldX, worldZ, outWorldY, outNormHeight)`
- `CopyTerrainRegion(...)` / `PasteTerrainRegion(...)`

### 절차적 생성 · 침식 · 바이옴 (L2, L6)
- `GenerateProceduralHeightmap(terrain, params)` / `ApplyThermalErosion(...)` / `ApplyHydraulicErosion(...)`
- `MakeProceduralRecipePreset(presetIndex, seed)` / `MakeDefaultBiomeRules()`
- `EvaluateProceduralRecipe(terrain, recipe, worldOriginXZ)` / `ApplyBiomeAutoSplat(terrain, rules, preserveHoles)` / `GenerateWorldProceduralTiles(registry, recipe, biomeRules, applyAutoSplat)`

### 스플라인 연동 (L3)
- `ApplySplineDeform(terrain, terrainWorldMatrix, spline, splineWorldMatrix, params)` (`Flatten` / `RaiseOnly` / `LowerOnly`)
- `ApplySplinePaint(terrain, terrainWorldMatrix, spline, splineWorldMatrix, params)` (8레이어 스플랫 + 속성 자동 페인팅)

### 식생 & 비파괴 편집 레이어 & 입출력 (L5, L7)
- `ComputeFoliageConfigHash(terrain)`, `GenerateFoliageInstances(terrain, outInstances)`, `ResnapFoliageInstances(terrain, instances)`
- `InitializeEditLayers(terrain)`, `AddEditLayer(terrain, name)`, `RecompositeEditLayers(terrain)`, `BakeEditLayers(terrain)`
- `LoadHeightmapFromFile(terrain, filePath)`, `SaveHeightmapToFile(terrain, filePath)`, `EnsureLayerData(terrain)`, `ResampleHeightData(...)`

---

## 3. TerrainSystem

`Engine::TerrainSystem` (`Engine/Source/Terrain/Public/TerrainSystem.h`)의 `OnUpdate`와 `OnSubmit`은 엔진 시스템 루프에서 실행된다.
- 리소스/부분 텍스처 업로드(`UpdateTerrainHeightmap`, `UpdateTerrainSplatmap`, `UpdateTerrainHoleMask`), 청크 LOD·프러스텀 컬링·비동기 타일 스트리밍(`StartAsyncTileLoad`/`PollAsyncTileLoad`), 원거리 프록시 제출, 프로시저럴 식생 인스턴스 제출(`Renderer::SubmitStatic`)을 담당한다.
- `GetTerrainChunkStats(const TerrainComponent&)` 및 `GetLastFrameTotalChunkStats()`로 프레임 청크 통계를 조회한다.

---

## 4. Spline

`SplineComponent`와 `SplinePoint`의 제어점 데이터를 설정하고 `IsValid()`를 확인한다. `SplineCurve::Evaluate`로 곡선을 샘플링하며, `SplineFollowerComponent` / `SplineMeshComponent`는 각각 경로 추종 및 메시 생성 경계다. 지형 도로·강 변형은 `TerrainUtility::ApplySplineDeform` / `ApplySplinePaint`로 연동한다.

---

## 5. 관련 소스 및 테스트

- `Engine/Source/Terrain/Public/TerrainComponent.h`
- `Engine/Source/Terrain/Public/TerrainUtility.h` / `Private/TerrainUtility.cpp`
- `Engine/Source/Terrain/Public/TerrainSystem.h` / `Private/TerrainSystem.cpp`
- `Engine/Source/Terrain/Public/TerrainLayerAsset.h`
- `Engine/Source/Spline/Public/SplineComponent.h`, `SplineFollowerComponent.h`, `SplineMeshComponent.h`
- `Editor/Source/ImGui/TerrainEditor/Public/TerrainEditor.h`, `WorldLandscapeMapPanel.h`
- 단위 테스트: `Engine/examples/TerrainDataCheck.cpp`, `Engine/examples/SplineCurveCheck.cpp`
