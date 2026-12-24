# 모델·렌더링·애니메이션 통합 구조 개편안

2026-12-23 제안 단계. 코드 변경 및 빌드/테스트 완료를 의미하지 않는다.
관련: [AnimationPipelineIntegrationPlan](../Animation/AnimationPipelineIntegrationPlan.md), [InteractiveModelImportPreviewPlan](../Editor/InteractiveModelImportPreviewPlan.md), [ModelAndFoliageMeshPlan](../World/ModelAndFoliageMeshPlan.md).

## 1. 실제 사례와 문제
BamAssetStudio 상자: 72 meshes, 2 materials, 15,480 tris, 4개 rigid node animation. 애니메이션+스켈레톤 ON에서 피부 변형용 가중치가 없는 판자 등이 원점에 겹침. OFF 강체 계층은 정상 배치와 개폐 확인. Root 포함 상자 엔티티 151개; 가동 그룹별 결합한 GLB는 19개. 엔진 자체의 model-level render는 아직 미구현.

| 코드 | 현행 |
|---|---|
| Tools/Converters/ModelConverter/Private/ModelConverter.cpp:943 | boneOffsetMap 또는 animation 수로 Skeleton을 합성 |
| Engine/Source/Model/Private/SceneModel.cpp:198 | hasSkeleton 기준 분기, skeleton이면 모든 mesh attachment를 identity transform 루트 자식 스킨드 렌더러로 생성 |
| Model.h / Model::BuildRenderParts | 부모 인덱스·LocalTransform·SourceNodeKey·MeshAttachmentKeys·재질·LOD 유지, resident non-skeleton 모델 render parts 수집, 식생이 재사용 |
| StaticMeshRendererComponent / SkinnedMeshRendererComponent | 단일 mesh/material 참조, skinned는 Skeleton 및 morph/equipment override |
| ModelInstanceComponent / ModelSourceComponent | 확장된 엔티티 계층과 source model 연결/재임포트용이지 직접 renderer는 아님 |
| Animation.h / AnimationSystem.cpp:133 | AnimationTrack.TargetBoneName + TRS keys, FindEnabledSkeletonInHierarchy 실패 시 skip |
| MeshRenderSystem.cpp | ECS static/skinned 순회 및 SubmitStatic/SubmitSkinned, animated root world matrix와 palette 사용 |

## 2. 목표 아키텍처

Model asset → ModelRendererComponent(root 1) → 공통 RenderParts → StaticDrawCommand / SkinnedDrawCommand → 기존 렌더 패스.
AnimatorComponent → Instance pose(TRS/skin palette) → ModelRenderer 및 필요한 socket/collision/gameplay proxy.

### 자산/인스턴스/애니메이션 책임
- **Model asset:** immutable 공유 데이터. node rest local matrix/TRS, parent, stable SourceNodeKey 및 attachment key, meshes/materials/LOD, per-attachment skin binding 여부, clips. 기존 Mesh/Material/Skeleton/Animation 리소스 관계 유지.
- **ModelRendererComponent:** Model handle, render flags, material override, optional subtree, sparse local node override. 인스턴스 pose/current/previous matrices, part cache, LOD hysteresis는 runtime 데이터. static 모델에는 per-frame pose 계산을 강제하지 않는다.
- **AnimatorComponent:** clip/재생시간/Controller/graph/Timeline override/Notify. pose target을 구분해 local node pose 또는 skeleton pose를 평가. TRS interpolation 공유; skeleton palette(역 bind 포함)는 실제 skin만 계산. ModelRenderer는 평가된 결과를 소비.
- **호환:** 기존 StaticMeshRenderer/SkinnedMeshRenderer와 확장 hierarchy 모델은 유지. 단일 mesh, 특수 morph/equipment/절차적 mesh에 사용. compact/expanded 중 하나만 렌더하여 double submit 방지.

| 분류 | 실제 배치/애니메이션 | 렌더 |
|---|---|---|
| Static | rest node 행렬 누적 | root world × model local, Static |
| Rigid animated | node key 기반 T/R/S keyframe/override, hierarchy 누적 | root world × evaluated node matrix, Static |
| Weighted skin | 실제 유효 skin weights/signature, inverse bind와 bone pose | Skinned, 기존 root-space convention |
| Mixed | attachment별 분류, bone/node socket 따라 rigid attachment 제어 | static/skinned 혼합 가능, double transform 금지 |

스켈레톤 존재만으로 모든 mesh를 skinned로 분류 금지. 실제 vertex skin stream/weight 및 Mesh::IsSkinCompatibleWith/signature 검증. 애니메이션만 있는 파일은 node clip으로 import. 기존 AnimationTrack.TargetBoneName은 호환으로 유지, optional stable TargetNodeKey 또는 importer binding map. unique name fallback만 허용. 기존 캐릭터의 graph/Timeline/Notify/IK/retarget/morph 및 root motion 유지. 우선 rigid clip play/pause/seek/loop 및 상자 개폐부터 검증; BoneMask와 IK 등을 강체에 무조건 적용하지 않는다.

### Renderer 공통 제출
- Model::BuildRenderParts를 static 경로에 재사용. 혼합 경로는 attachment별 유효성 및 skin binding descriptor 확장. root world × local pose; skin은 existing palette convention 유지.
- MeshRenderSystem 뿐 아니라 RenderSceneSnapshot, legacy DeferredSceneRenderer, RaytracingSceneManager, PickingManager, shadow/depth/material/velocity/streaming/LOD에서 동일 model part source 사용. 프레임/패스마다 동일 pose 반복 계산하지 않음.
- model resource generation/reimport revision, overrides 변경 캐시 무효화. picking/temporal/motion history는 root persistent ID + stable attachment identity. 소재/메시별 GPU batch 유지. 한 모델 엔티티는 한 draw call 보장이 아니다.

### 편집 및 import
- Import Auto/Static/Rigid animation/Skinned 옵션, Auto는 실제 data 판별. preview에 node/primitive/material/skin count, animated node count, EPS scale, UV/triangle/LOD 예산 표시. API/MCP 동일 옵션.
- Model drop 시 Compact(root 한 개) 기본 제안, Expand Hierarchy 기존 방식 선택. 기존 씬 자동 마이그레이션 금지. Inspector virtual node tree/재질 슬롯/selected node/visibility/pose preview; part picking은 root + 내부 노드 식별.
- 필요한 node만 Promote to Entity(물리, socket, gameplay). node-driven proxy는 read-only pose, 외부 조작은 explicit local override로 구분. node transform 소유권이 두 개 생기지 않게 함. Undo/Redo, serialization, prefab, reimport/asset relocation 및 Client export 검증.
- 생성 asset pipeline의 high-to-low bake, UV/PBR/LOD/collider 및 움직이는 그룹별 mesh merge는 별도 옵션. 모델 renderer 자체가 mesh 병합을 강제하지 않는다.

## 3. 구현 마일스톤과 판정
M0 Import classification regression: 상자 원본 animated/rigid GLB, weighted character, mixed attachment, duplicate node names, mirror/scale, node transforms. static/rigid/weighted 분류 정확, 오류는 fail-loud.
M1 ModelRenderer static: root 1 entity, 기존 BuildRenderParts 재사용. 1/100/1000 동일 asset 반복. 기존 hierarchy와 동일 camera/lighting, part transforms, render/LOD/shadow/picking/streaming, CPU traversal/frame metrics 및 GPU draw/time 측정. DX12/SDL 공통 및 legacy/render graph 경로 검증.
M2 Rigid animation: node pose sampling + playback/seek 및 proxy. 상자 lid 0~95°, hasp/handles 유지, root transform, pause/restore/velocity와 시각/물리 동기화. Euler setter는 quaternion 동기화.
M3 Skin/mixed: actual weight+bind pose, 공유 skin palette, character regression (state machine, root motion, IK, morph, equipment, timeline and notify), mixed rigid attachments.
M4 Editor/MCP/packaging: compact/expand, virtual tree, selection and promotion, Undo/Redo, serialization/version migration, reimport, asset references, Client package. 기존 경로 보장.

실제 엔진 구현은 이후 승인/작업 단계. 현 작업은 구조 설계이며 코드 변경 없음.


## 6. 2026-12-23 구현 및 에셋 포맷 판단

- M0: 노드 애니메이션만 있는 모델을 스켈레톤으로 분류하지 않도록 변환기 수정. 실제 rigid GLB와 혼합 skin/rigid 합성 fixture로 검증. 혼합 렌더링 및 rigid clip 재생은 아직 후속 단계.
- M1: `ModelRendererComponent`에 Model 핸들 및 렌더 속성을 지정하고, ModelRenderPart 단위로 기존 raster/LOD/streaming 경로에 제출. 단일 루트 GPU/CPU picking 및 render snapshot 경로를 추가. Release Engine/AssetWorker 빌드와 `ResourceHandleCheck`, `AssetWorkerModelCheck` 2/2 통과. 실제 Editor에서 배치, 장면 저장/재로드, 화면 일치 확인은 별도 검증 필요.
- 사용: 빈 엔티티를 추가하고 Inspector의 Model Renderer 컴포넌트에서 Model 에셋을 지정. 기존 모델 드래그는 확장형 인스턴스를 유지. 동일 엔티티에 별도 mesh renderer를 동시에 구성하지 않는다. M1은 정적/rigid rest pose만 지원하며 ray tracing subobject TLAS, node animation, mixed skin rendering은 후속 작업.

### 에셋 변환 방향 (추천)

FBX/glTF/GLB는 원본 교환 포맷으로 보존하고, 빌드/임포트 시 게임 실행용 native 데이터로 변환한다. `.bammodel`을 모델 스키마/참조 진입점으로 유지하며 메시, 재질, 텍스처, 스켈레톤, 애니메이션의 독립 캐시와 공유를 유지한다. 단일 ModelRenderer가 단일 거대 바이너리를 요구하지 않는다. GLB가 이미 바이너리이므로 변환 속도 향상은 추정하지 않는다. 소스 해시·import settings·converter version·platform 기반 캐시 무효화 및 GPU-ready texture/mesh layout 준비를 고려한다. Cold/Warm loading의 I/O, parse/deserialize, CPU staging, GPU upload, first usable frame, file size/VRAM을 동일 에셋과 조건으로 측정한 후 최적화 판단.

참고: [Unity Asset Database](https://docs.unity3d.com/Manual/asset-database-contents.html), [Godot Import Process](https://docs.godotengine.org/en/stable/tutorials/assets_pipeline/import_process.html), [Unreal Cooking](https://dev.epicgames.com/documentation/unreal-engine/cooking-content-in-unreal-engine), [Khronos glTF](https://www.khronos.org/gltf/).


## 2026-12-23 11:51 KST: material override contract (proposal)

`Model` already has ordered `Materials` and `MeshMaterialIndices`; `ModelRenderPart.MeshIndex` can resolve its source material slot, and Model::SetMaterial changes the shared asset. ModelRenderer's current `fallbackMaterial` is only used when a part's material handle is invalid. Do not present it as a global override.

- Inspector: per-slot table (slot name, source material, optional instance override, reset). Keep fallback explicitly labelled as advanced/missing-material recovery. No default whole-model material replacement.
- Runtime: resolve mesh's model material slot; valid instance override replaces only that slot, otherwise use model default, then fallback only when mapping/handle invalid. Use a sparse list of overrides, not duplicated full per-instance material lists. Multiple parts sharing a slot share the override; one component never mutates the Model's shared materials.
- Persistence: explicit stable authored material-slot key (not just array index/name; current model does not yet store stable slot keys), preserve/reconcile on reimport, surface missing/ambiguous keys and never silently retarget. Existing assets can start with index mapping until an explicit key migration is established; identity/duplicates and slot reorder must be tested.
- LOD semantics: authored LOD material overrides should follow their own source material slot; if LOD shares base slot, apply base override. Consider exact attachment-specific override later only when needed. Preserve blend mode, shadow/decals, picking and static/skinned compatibility. Test 2 instances of 2+ materials, same slot across 2 mesh parts, independent reset, save/reload, asset reimport and slot reorder, LOD selection. User confirmed visual model rendering appears correct; override not implemented yet.

## 2026-12-23 12:49 KST: ModelRenderer Material Slots UX (agreed direction)

The user wants the component to expose the materials already assigned inside the Model asset as individual slots, with replacement and editable material instances. Do not change the shared Model asset when editing a scene object.

Inspector: Model Renderer > Model > Material Slots (N). For every slot, display slot identity/name, inherited material, effective material, and override status; show number of mesh parts using it where available. Support resource picker/drag-and-drop replacement, Reset to Model Default, Open Material Editor, and Create Unique Material Instance & Assign. Keep missing-material fallback separate under Advanced. A model with zero materials shows an empty state, not an editable phantom slot. Separate meshes are not separately listed when they share one slot.

- Model material slots are read from GetMaterialHandles() and GetMeshMaterialIndices(). A component serializes only explicit overrides. Resolve override > model default > missing-material fallback; never mutate Model::SetMaterial for scene-instance edits.
- Existing MaterialInstance supports parameter/texture and pipeline overrides and has Clone; its base type is Material, not another MaterialInstance. Reuse EditorAssetFactory::CreateMaterialInstanceFile for base materials and the existing MaterialEditor for parameter editing. If the effective material is already a MaterialInstance, duplicate its override data against the same base (new asset identity), rather than silently discarding inherited effective values or nesting instances. Do not modify a shared existing instance when the user asks for a unique instance.
- Shared material instance assignment is explicitly supported (multiple objects may intentionally reference it). Create Unique Instance produces a distinct project asset, assigns it to only the chosen renderer slot, and preserves other slots and other entities. Reset restores inherited binding without deleting assets. Retain existing resource reference/export/serialization/Undo support. Per-object runtime dynamic overrides, if needed later, are distinct from GPU instancing; don't duplicate every material or break batching by default.
- Implementation order: M1.1 slot binding, shared resolver and reimport-safe identity/validation; M1.2 Inspector source/override picker and reset with Undo/Redo; M1.3 create/duplicate unique .bammatinst.json, assign and open existing Material Editor (BaseColor/Roughness/Metallic/textures and shader parameters); inline parameter editing only if needed after workflow validation. Then M2 rigid-node animation and M3 skin/mixed integration reuse the same slot contract.
- Acceptance: two chests sharing one Model with wood and metal slots; change only A's wood to an instance, edit its tint/roughness, confirm B and A's metal remain unchanged; reset; save/reload scene and duplicated object/prefab; reimport with slot reorder/missing slot, check LOD and shadow/depth/transparent render behavior. Test a source MaterialInstance with preexisting overrides and preserve its appearance on duplication. Build and real editor verification pending; this is an agreed design, not implemented yet.

## 2026-12-23 — M1/M2/M3 implementation checkpoint (source only)

- M1: ModelRenderer component owns sparse, reflected material overrides. Source material identity plus a mesh anchor when necessary prevents silently applying an override to a different slot after reimport. Runtime and Inspector use matching override precedence; LOD2 uses its authored slot when resolvable. The shared Model asset is not edited when overriding an instance.
- M1 Inspector: inherited/effective material, replacement, reset, unresolved entries, create unique MaterialInstance (clone authored overrides when applicable), open existing material editor. Added Korean/English source CSV and JSON strings; registered as a spatial component so adding it from the Inspector ensures a transform.
- M2: Direct rigid-node clips evaluate hierarchy matrices, retain unanimated rest transforms, and share the Animator time. Model clips can be selected and previewed in the Animator Inspector. Model-dependent evaluation lives in Model.cpp, not the independently built AnimationCore. This corrects the reported C1083 Model.h build failure without expanding AnimationCore module dependencies.
- M3: Compact skinned parts use the existing skin draw path and a matching skeleton/palette, with bind-pose fallback. Rigid and skinned parts share one model renderer and the same per-slot material logic. Existing expanded ModelInstance placement and legacy renderers remain available.
- Regression cases added to ResourceHandleCheck for separate overrides, slot identity/reorder/duplicate source, and parent-to-child rigid animation. No C++ build, CTest, or live editor verification executed by the agent; user will build next.
- Remaining verification: Release compile; ResourceHandleCheck; two shared-model instances with independent wood/metal material overrides, unique-instance asset save/reopen, Undo/Redo, scene/prefab serialization, reimport with reordered/missing slot; direct hinge animation and skinned model preview/playback; normal/shadow/transparent/LOD paths. The current rigid node sampling does not blend rigid-only state machines or mixed-model rigid attachments across transitions; compact morph-target deformation, subobject TLAS and CPU skinned picking remain separate work.

### Material slot Inspector layout refinement

- The user requested a compact table: original material short name in the label column, effective material resource picker in the value column. No inline full source URI, numeric slot prefix, or per-slot action buttons.
- Right-click either label or picker to reset to model default, open the Material Editor, or create and assign a unique instance. Existing reveal/copy-path actions remain available. The resource picker retains the full URI tooltip and drag/drop; modified slots indicate an asterisk, and the label tooltip shows inherited/override state.
- Code updated, visual confirmation and compile pending. Other resource fields retain their previous picker appearance/context menu.

## 2026-12-23 15:01–15:12 KST — Model-wide LOD and compact default placement

User-confirmed: ModelRenderer material slot tests 1–5, Superhero skinned bind-pose/material comparison, and subsequent skinned animation playback all worked. The user approved a shared model LOD stage and keeping standalone StaticMeshRenderer/SkinnedMeshRenderer for e.g. socket-attached rigid weapons and deforming equipment.

- Keep the Model resource's MeshLODs and each part's material mapping. ModelRenderer owns serialized automatic LOD enable, screen-coverage thresholds (25%, 8%) and hysteresis (2%), with old scenes using defaults. No extra ECS LODGroup is required on the model root.
- Determine a **single stage per model instance/view** from the union of transformed mesh bounds, honoring orthographic views and reusing SelectLODIndex. The same per-view stage drives both static and skinned raster submission. Missing authored LOD uses the nearest finer part; if unavailable, a coarser part is allowed. Streaming requests the desired stage and the selected rendered stage is chosen from the intersection of all parts' readiness masks; if no complete stage is resident, render available parts rather than disappear. Incomplete bounds request LOD0 conservatively.
- Validate candidate static/skinned type and skin binding signature; never feed incompatible skin indices to the existing bone palette. Authored LOD2 material slot is retained. Standalone mesh renderers, their existing ECS LODGroup behavior, and linked model instances remain unchanged. Separate standalone skinned-mesh LOD integration and compact morph/RT/picking refinements are follow-up work.
- Editor model drag/drop and model editor Add Model to Scene now instantiate a single ModelRenderer entity; attach Animator with the first clip when the asset has a skeleton or animation. Shift-drag or Model Editor > Edit > Add Expanded Model to Scene preserves the legacy linked hierarchy. MCP's existing linked-instantiation contract remains explicit to avoid breaking automation. Existing saved scenes aren't migrated.
- Regression plan: LODSelectionCheck additions for missing authored stage and full-model readiness mask; render Fox or suitable LOD-authored skinned asset while camera crosses thresholds, compare both static/skinned coverage, re-enter and cross boundaries for hysteresis, confirm silhouette/pose/material/legitimate shadow behavior and view independence. Disable auto LOD for LOD0 comparison; test mixed models with a missing LOD, non-resident mesh, and incompatible skin mapping. Drag/drop multi-part model normally and with Shift; verify single entity vs linked tree, default animator, undo/redo and save/reload.
- Code/static source validation only. Release build and runtime verification pending. The intermittent flicker is tracked separately in RenderingFlickerDiagnostics.md.

### 2026-12-23 15:44 — Picker appearance correction

The user clarified that ModelRenderer slots should look exactly like Asset Resource Picker elsewhere in the Inspector. Keep the existing two-column layout, source material short label and context actions, but use the standard thumbnail-enabled DrawInspectorResourcePicker field (including its tooltip/drag-drop and standard secondary resource-path line). Remove the custom basename-only rendering option; the only extension to the shared picker is its optional slot-specific context menu. Code changed, visual check after build pending.

## 2026-12-23 17:49 — resumed model workflow, MCP placement option
- Release editor was rebuilt for rendering diagnostics; this does not on its own verify the added compact placement, model-wide LOD, or shared picker appearance. Latest CTest log contained no test entries. Existing QA scene BamAssetStudio_ChestGroupedQA contains one ModelRenderer.
- Added optional instantiate_model placement = "compact" | "expanded" in the MCP schema, router and editor scene mutation handler. Omitted defaults to expanded for backward compatibility; compact invokes the existing EntityFactory shared with editor drag/drop. Invalid value is rejected before loading/instantiating the resource. Retains existing Undo and transform/parent behavior.
- Added router regression assertions for omitted, compact, explicit expanded. Source validation only; relay and runtime verification await rebuild. Next: chest/animated model compact placement and per-model LOD/slot/picker, saved scene round trip and Undo. RaytracingSceneManager still only gathers standalone mesh renderers; compact static/rigid/skinned TLAS coverage needs an explicit follow-up to preserve per-part raster shadow fallback. AI asset pipeline low-poly planar simplification remains separate.

## 2026-12-23 17:53 — user validation and Hierarchy icons
- User reported that model-level LOD works in scene 05_CharacterAndAudio. The authored wooden chest has no LOD and is not a valid switching fixture. Existing DemoProject Superhero_Male_FullBody and rock/nature model assets have LOD1/LOD2 references and files. This is user-confirmed visual LOD behavior, not a claim that every mixed/residency/serialization regression passed.
- Hierarchy: ModelRenderer and linked ModelInstance roots use stacked-cubes in blue; prefab roots keep their existing cubes icon, static/skinned meshes keep their existing icons. Added representative glyphs for terrain/landscape/water, spline/tilemap/decal, text/UI widgets, particle and environment entities, audio, AI/navigation, animator/controller/physics. Explicit visual identity takes precedence over generic behavior/physics; one icon per entity. Optional module cases guarded. Added HierarchyEditorCheck assertions for compact/linked models, mesh+collider, audio, UI, generic and prefab precedence. Source inspection only; runtime/compile check after Release rebuild.

## 2026-12-23 18:00 — P0 Ray Tracing and compact model archive regression
- ModelRenderer geometry submissions now retain scene/view/root/part and cast-shadow metadata. RaytracingSceneManager consumes those current geometry draw queues rather than independently recomputing the model pose, LOD or material. This preserves model-wide stage, material slot overrides, effective transforms, and the snapshot-owned skinned palette. Existing standalone renderers stay on their existing path.
- Static/rigid compact parts use existing BLAS build/cache, instance material data and masks; skinned parts use the existing compute skinning and BLAS budget/refit machinery with distinct (scene, entity, part, view) identity so sibling parts or differing viewport LODs cannot overwrite each other's output. Per-view budget limits are still honored. Forward-only/non-GBuffer or unsupported geometry remains fallback, not silently reported as supported.
- Caster membership now distinguishes standalone entity from compact part. A part only skips raster shadow submission if that exact part was included in the current built TLAS; pending/failed/unsupported siblings remain raster casters. Added RaytracingBuildPolicyCheck coverage for independent same-entity parts and clearing membership next build.
- Added SceneArchiveCheck regression in the existing saved/reimported character fixture: two compact instances share one Model without expanded children; only one overrides a material, persists LOD settings, forgets transient view LOD state, preserves override identity across reordering and restores the default. MCP compact placement and Undo UI verification remain to be run.
- Source only and diff check clean; next Release validation: 05_CharacterAndAudio compact skinned and a static/rigid chest, compare RT OFF/ON shadows/reflection/probe GI, LOD stages, instance counts and partial/masked/pending/over-budget raster fallback. Test two cameras with distinct LODs and repeated model instances. Run RaytracingBuildPolicyCheck, ResourceHandleCheck, SceneArchiveCheck, LODSelectionCheck, HierarchyEditorCheck and EditorBridgeCheck/MCP tests as applicable. This is not a confirmed runtime result. Then proceed to node/socket proxies, rigid state blending/morph, and asset optimization.

## 2026-12-23 18:17 KST - P1 compact model integration (source implementation)

- Rigid node animation now consumes the same state-machine motion samples, 1D/2D blend weights and transition alpha as skeletal animation. Blend local TRS before composing parent hierarchy; non-decomposable shear is kept from the nearer pose. Direct clip playback remains supported.
- ModelRenderer exposes internal node keys and part equipment pickers without expanding the ECS hierarchy. SocketAttachment accepts an optional stable ModelNodeKey and computes target-world * animated node * offset with the attachment's parent transform considered. Empty key preserves the bone/root path. Missing keys do not attach to an unrelated node; compact legacy bone sockets include placement rotation. Use a separate kinematic/trigger/interaction entity with SocketAttachment; dynamic body ownership and physics fixed-step ordering require runtime verification. Automatic collider extraction and viewport node-subselection are not part of this slice.
- Sparse equipment overrides are scoped to model, source node and attachment key. Same static/skinned classification and compatible skin binding required; unloaded or mismatched replacement falls back to original, requests pending replacement, and replacement uses its own mesh without old LODs. Optional part-specific material override. Inspector supports resetting replacement. Older assets with no stable source keys need reimport to use node/part selectors.
- Compact static and skinned morphs reuse MorphMeshRuntimeState per part and LOD. Explicit weights override animated state-machine blend weights; draw command holds morph mesh ownership and retains skin binding signature. LODs without authored morph targets cannot reproduce the shape; verify authoring and transition behavior.
- GPU picking continues to resolve model root. CPU ray picking evaluates skinned positions from the current palette (or bind palette), then tests posed bounds or raw triangles. Requires resident raw vertex/skin/index streams; GPU picking remains available when CPU data is absent. CPU query picks finest resident mesh, not necessarily the visible viewport LOD; current LOD0 morph cache used when available.
- Added ResourceHandleCheck assertions for local blending, animated child socket position and missing-key rejection. Existing P0 archive, LOD, RT, hierarchy and MCP tests remain. Diff whitespace check and four localization JSON parse checks passed. No build or CTest run in this turn (user will rebuild).

### Combined P0/P1 Release verification
1. Build x64 Ninja Release; run ResourceHandleCheck, SceneArchiveCheck, LODSelectionCheck, RaytracingBuildPolicyCheck, HierarchyEditorCheck and EditorBridgeCheck.
2. Drag a chest and an animated model normally and with Shift; verify compact/expanded hierarchy, undo/redo, save/reopen, material and equipment overrides isolated to a single instance.
3. CharacterAndAudio: model LOD switching, material picker, RT on/off, multiple instances and mixed parts without disappearing shadows.
4. Rigid chest with node animation clip: direct playback, two state transition, 1D/2D blends, pause; socket linked interaction entity follows lid/handle, including rotated root and parented socket. Verify missing source key after reimport fails closed. Use kinematic/trigger collider; confirm collision timing in PIE separately.
5. Replace a keyed part, reset, save/reopen, reimport. Attempt incompatible skinned mesh: original must remain. Use a real skinned asset with a compatible replacement to verify skin pose/material.
6. Model with authored morph targets: manual weight 0/0.5/1, clip/state transition, same model two instances, LOD changes, RT and picking at visibly deformed positions. Confirm CPU exact hit against visible pose for LOD0 and GPU root picking. Track unresolved viewport subobject selection and physics ordering before declaring P1 validation complete.
7. Do not conflate rendering flicker with model feature validation; rendering bug remains separately tracked.

### 2026-12-23 19:07 KST - Release animation regression fixed
- User reported CTest failures in AnimationLayerCheck and BlendTree2DCheck. Reproduced both Release access violations; Debug passed 2/2.
- Debug exception address and disassembly located both crashes in ResourceHandle release during AnimatorRuntimeState::BindStateMachine, when clearing the new sample vector. Old Release Engine.dll exported constructor initialized only the old layout (through pre-existing blend-input members), while BindStateMachine used the new vectors at offsets 0x108/0x120. This is a confirmed constructor/body layout inconsistency; the precise stale-object origin was not independently established.
- Defined default constructor, destructor, copy/move constructor and assignment out-of-line in AnimatorStateMachine.cpp so the exported DLL uses one canonical implementation. No test suppression or expectation changes. New Release Engine.dll disassembly confirmed zero-initialization of both vectors and transition alpha.
- Release CTest after the VS rebuild: BlendTree2DCheck Passed 0.05 s; AnimationLayerCheck Passed 0.04 s (2/2). Full-suite result and P1 editor-level validation remain pending.

### 2026-12-23 19:47 KST - User P0/P1 editor validation and follow-up

- User explicitly passed 1–6: compact/expanded drag, independent material slots, Undo/Redo + save, model LOD/animation, RT OFF/ON without missing model. P0 visual validation passed; this does not assert the entire CTest suite passed.
- 7: model nodes were flattened despite ParentIndex and displayed repeated copy-key buttons. Inspector now uses actual parent/child tree, collapsed nodes, leaf rows and right-click copy-key; existing part equipment pickers remain in the node.
- 8–9: user observed duplicate-name selection trouble, separate bone/node controls, root-to-root attachment not following in Edit Mode, and compact model bone-node socket not following animated skeletal pose. Compact node selector now uses stable key/index IDs, human-readable hierarchical paths, filter, mutually exclusive bone/node values, and one selector. For uniquely mapped skeletal nodes, resolve the final current skin palette (undo inverse-bind) rather than rigid/rest tracks. Shared parent-aware attachment transform used in runtime and explicit Edit Mode preview; no preview lifetime destruction. Legacy bone-only attachments preserved. Ambiguous duplicate skeletal names cannot be reliably mapped by a name-only skeleton format.
- 10: VR/ARKit avatar on compact model did not discover morphs. Runtime and Inspector now include compact model morph names/weights, aliases and skeleton resolution; added AvatarSystemEcsCheck regression. Existing name-based morph convention remains; equipment-only custom morph names not yet included.
- 11: no result supplied; picking remains pending.
- 12: Timeline preview has an independent editor camera and does not evaluate runtime cut/spline/FOV/CameraShake. Runtime CameraShake Notify invokes CombatEffectService; Camera Shot shake scale is callback-driven, not automatically applied without registration. Plan: local free-camera / sequencer-camera toggle; shared shot evaluation and local deterministic shake state; scene-camera binding for named camera/spline; reset on scrub/stop/loop, no gameplay/global camera contamination. Not implemented in this slice.
- New compact socket integration check (ActionTimelinePlaybackCheck): two separate root entities, editor bind pose, final skeleton pose, missing-key retention. New avatar check tests runtime compact morph writes. Build and visual validation pending.
- Additional confirmed ImGui bug: shared DrawInspectorEntityPicker used display name as the identifier for every entity. Fixed with entt entity ID scope and hierarchy path/unique ID tooltip, not only the socket picker. Legacy bone sockets use a bind palette when no animated pose is available.

### 2026-12-23 20:28 KST - P1 visual acceptance and Inspector compact layout

- User confirmed 8–11 in Release: socket target selection / root-to-root editor attachment / skeletal animation tracking, compact avatar morph controls, and model picking. P0 1–6 previously accepted. Item 7 requests further layout polish, not a functional failure.
- Model nodes/equipment: bordered auto-height child, capped at twelve frame-height rows, own vertical scroll for large rigs; root expanded by default, parent-child connector lines via native ImGui tree flags. Header and count outside scroll; equipment pickers and context menus remain intact. Runtime visual confirmation after next editor build.
- Inspector follow-up candidates: morph targets (ARKit slider lists), material slots for multi-material models, Animator runtime parameters/layers, Terrain/Landscape layers and vegetation variants, Spline points, reflection vector/map/set and event bindings. Keep ordinary scalar/transform fields inline; use adaptive height limits only for long repeated lists; preserve search/add/reset actions outside inner scroll. Avoid nested scrolling on nested reflection containers.

### 2026-12-23 20:31 KST - Compact Inspector rollout (1-6)

- Shared InspectorListRegion: adaptive height, maximum 12 frame-height rows, border, automatic scroll only when content exceeds cap; outer instance suppresses nested scroll regions. Reused by model node tree.
- 1 Morph target sliders: wrap when more than eight targets; filter and Reset All outside. 2 Model material slots: wrap when more than four taller resource-picker rows; unresolved status stays outside. 3 Animator runtime parameters: wrap above eight; layers covered by the reflection collection path.
- 4 Terrain/Landscape terrain and foliage layers, model variants; 5 spline control points: rich expandable rows use adaptive cap even for small item counts (no scrollbar unless actual height exceeds cap). 6 Generic full-width reflected sequences, maps, and sets: wrap above eight elements, maintain existing Add, count, and item editing; nested lists do not create a second scroll when the outer list is bounded. Inline scalar/vector properties remain unchanged.
- EditorUICheck adds headless bounded-height, scroll-overflow, short-content, nested-region and restored-parent assertions. Release source checks and actual runtime verification tracked separately.
- Verification: Release MSVC syntax-only checks passed for InspectorPanelProperties.cpp, ReflectionPropertyDrawerContainers.cpp, EditorUICheck.cpp. The exact new EditorUICheck list test was independently compiled and linked against installed ImGui in a temporary directory and executed successfully (height cap, scroll, short list, nesting). Full EditorUICheck and in-editor interaction remain pending the next user build. No concurrent Ninja build or project binary overwrite.
