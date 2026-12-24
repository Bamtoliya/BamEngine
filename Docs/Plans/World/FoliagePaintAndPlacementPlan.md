# 터레인·랜드스케이프 식생 페인트와 배치 통합 계획

2026-12-23 설계 제안. 기존 [LandscapeFoliageRestructurePlan](LandscapeFoliageRestructurePlan.md), [FoliageRenderingStrategyPlan](FoliageRenderingStrategyPlan.md), [ModelAndFoliageMeshPlan](ModelAndFoliageMeshPlan.md)과 연계. 기존 FoliageType, 가시 셀 캐시, LOD 및 그림자 최적화는 보존한다.

## 1. 현재 구조와 문제

- TerrainFoliageLayer: TypeHandle, 모델/메시, TargetTerrainLayer, MinLayerWeight, Density, height/slope/seed/scale. LandscapeComponent에서 공통 rule 보유, TerrainComponent에 per tile 값 및 runtime FoliageCellInstances/dirty flags 보유.
- TerrainUtility::GenerateFoliageInstances(약 L4498): density 기반 jittered grid, terrain splat weight/attributes/height/slope 필터 및 선택 seed. 현재 density 변경 시 spacing 자체가 변하며 seed에 layerIdx가 포함되어 배치가 달라질 수 있다.
- TerrainDataFile(.bamterrain)은 height/splat/attribute/water 저장. 별도의 식생 painted density/explicit placements 저장이 확인되지 않음. TerrainEditor 및 SceneViewportTerrain에 brush, mask, stroke, Undo 기반이 있으며 Foliage 탭은 규칙 편집 위주.
- [Unreal Foliage Mode](https://dev.epicgames.com/documentation/unreal-engine/foliage-mode-in-unreal-engine)는 static foliage paint/erase/single instance 및 batching, [Unreal Grass Quick Start](https://dev.epicgames.com/documentation/en-us/unreal-engine/grass-quick-start-in-unreal-engine)는 landscape material 기반 자동 grass 배치도 지원. BamEngine도 두 흐름을 공존시키는 것이 적합.

## 2. 배치 모드
| 모드 | 데이터 | 사용 예 |
|---|---|---|
| Auto Layer | 기존 terrain layer weight + foliage rule/seed | 넓은 숲, 풀밭 |
| Paint Density/Hybrid | foliage type별 독립 coverage(0~1) 및 override mask | 길 주변을 비우고 풀밭 지정, 지면 재질과 독립 |
| Explicit/Manual | persistent instance ID, type/variant, terrain local XZ, Y offset, rotation/scale/flags | 큰 나무, 특수 바위, 정확한 배치 |

**Auto 보존:** legacy rule/seed를 변화시켜 기존 숲을 재생성하지 않는다. 새 Hybrid에서는 paint override 0이면 자동 density, 1이면 texture layer와 독립된 Dmax×paint coverage, 중간은 blend. Paint-only는 baseline 0. Erase는 coverage 0을 명시적으로 기록하여 auto까지 억제, Clear Override는 auto로 복원. 경사/높이/금지영역은 기본 적용하되 명시적 override 기능은 별도. Auto+Paint를 같은 좌표에 두 번 배치하지 않음.

**Manual 우선:** 직접 지정 인스턴스 주변 타입별 최소 간격으로 procedural 후보를 제외. 생성된 인스턴스를 개별 편집할 때 explicit 승격 및 기존 candidate suppression. 다량 식생 개별 ECS entity 생성 금지. interactive/collider 필요 시 선택적으로 proxy entity.

## 3. 데이터 및 소유권
- FoliageType asset: 외형(모델/variant, material, LOD/billboard, wind, shadow/cull). 배치 rule과 분리돼 현재 구조 재사용.
- Landscape 공통 규칙, terrain tile 단위 paint/explicit records. stable LayerId 및 FoliageType asset ID, variant source node key. runtime LayerIndex는 매핑용.
- 제안: 버전 관리되는 per-tile .bamfoliage sidecar (sparse coverage + validity mask, explicit positions/chunks)와 scene URI; 기존 .bamterrain splat 채널을 오염시키지 않고 대량 인스턴스를 scene JSON에 쓰지 않음. asset bundle/export dependency/relocation 지원; 향후 terrain container 통합은 필요 시 검토.
- 타일 stable ownership half-open edge, border stroke 동시에 dirty 인접 셀. split/merge/resize/height sculpt/terrain transform 시 anchor remap/height resample. manually fixed world position과 terrain anchored flag 분리.
- 새 생성 방식은 fixed max-density candidate grid 및 stable hashed threshold, stable rule ID+tile/cell seed. 밀도 변화가 나머지 위치를 재배치하지 않도록. legacy Auto는 기존 seed/spacing 결과 유지.

## 4. 브러시 UX
- TerrainEditor Foliage tab: Auto rule, Paint/Erase/Clear Override, Manual Place/Select/Move/Rotate/Scale/Remove. Type palette 다중 선택, variant weights, radius/strength/falloff/min distance/height/slope/align normal/random scale/yaw, lock, solo/visibility, preview/instance count.
- 기존 brush radius 및 viewport hit/alpha/mask/stroke/Undo 재사용. Terrain material paint와 분리된 버튼 및 overlay. world-space step sampling으로 FPS 변화와 무관한 stroke, Undo/Redo delta (전체 landscape 복사 금지). 변화 셀만 갱신. 단일 수목 선택 가능.
- P0/P1은 terrain/landscape에 한정. 이후 mesh/벽 surface painting, spline, PCG/brush preset, distribution controls 추가 필요성 검토.

## 5. 공용 렌더 및 최적화
Auto/Paint/Manual → per-cell candidate + explicit merge → 기존 TerrainFoliageInstance 및 FoliageCellInstances → BuildFoliageDrawSourcesForInstances → 기존 instance batching/LOD/cull/wind/shadow. 별도의 foliage renderer 작성 금지. Model::BuildRenderParts 및 model renderer 설계와 공유하는 model-level parts. 밀도 mask stroke는 placement cache만 해당 cell invalidate, 외형 변경은 draw cache 갱신. 기존 camera-radius cache 및 인접 cell halo, temporal motion ID 유지.
풀이 넓게 퍼지는 경우 sparse mask + deterministic generation, 나무/바위 정확한 위치는 explicit records. 렌더링 자체는 instance batches. gameplay collider/NavMesh obstacle은 타입별 활성 구조 및 선택 proxy, 시각 density-scaled instance와 collider 불일치 방지.

## 6. 구현 마일스톤
P0 single terrain/type: PaintOnly 및 Hybrid coverage/validity, brush/erase/clear/undo/reload, 기존 자동 분포 불변 확인. ground splat 그대로 두고 풀 0/0.5/1 차이 검증. 30/60/144fps 동일 stroke, dirty 범위 밖 후보 안 바뀜.
P1 Landscape multi-tile 및 Manual ID/선택/gizmo/승격. 경계 seam, save/load/copy/undo, terrain sculpt resample, split/merge, reimport/variant identity, duplicate suppression.
P2 성능/렌더: DX12/SDL GPU, Nature 및 FoliageStress 동일 장면, CPU generator/cmd submission, GPU frame time, candidate/visible/LOD/culling counts, memory, shadow off/on, temporal and billboard. 실제 인스턴스가 전부 ECS/physics body로 바뀌지 않는 것 확인.
P3 필요 시 mesh/spline/brush preset 및 대형 환경 제작 자동화. P0~P2 먼저 완성하고 기존 식생 성능 문제를 회귀시키지 않는다.

본 계획은 배치/편집 자유도 개선이며 기존 식생 렌더링, ModelRenderer 및 일반 렌더 그래프의 책임과 혼합하지 않는다.
