# 메시·스플라인 파티클과 메시↔파티클 변환 개발 계획

- **작성일:** 2026-12-01 (최종 갱신: 2026-12-02)
- **상태:** 진행 중 — **P2-c(`MeshToParticles` 노티파이, 소스 디졸브 구동, 디졸브 샘플 그래프)** 코드 작성 완료(빌드·실행 전). **P1(`MeshSurfaceSampler`, `Sphere`/`Box`)·P2-a(`MeshSurface`)·P2-b(`Spline SpawnAlong`)** 사용자 빌드·실행 확인 완료, **`SplinePointEditor` 기즈모** 사용자 빌드 후 "잘 된다"고 보고(세부 항목은 개별 확인 전). C(디졸브)·D(스킨드 분해)·GPU 파티클은 미착수.
- **방향 결정(2026-12-01, 사용자):** 대량 입자가 필요한 변환 이펙트(C, D)를 위해 **GPU 파티클을 도입**한다. CPU 파티클은 기준 구현이자 폴백으로 유지한다. 11절에 설계와 단계를 적었고, 7절의 단계표는 이 결정을 반영해 다시 짰다.
- **공통 기준:** [EngineEditorClientGuidelines.md](EngineEditorClientGuidelines.md), [SourceOrganizationGuidelines.md](SourceOrganizationGuidelines.md), [ReflectionArchiveGuidelines.md](ReflectionArchiveGuidelines.md)
- **연계 계획:** [ParticleAndEffectSystemPlan.md](ParticleAndEffectSystemPlan.md)(파티클 런타임·에디터), [CompositeVisualEffectPlan.md](CompositeVisualEffectPlan.md)(복합 이펙트·`VFXMeshTrack`), [AnimationTimelineEditorPlan.md](AnimationTimelineEditorPlan.md)(타임라인 노티파이), [EngineDevelopmentPlan.md](EngineDevelopmentPlan.md) 4·5·7절, [DevelopmentPriorities.md](DevelopmentPriorities.md) 6절(P3)
- **작업 방식:** 구현은 단계별로 나눠 진행하고, 단계마다 코드 작성, 사용자 빌드·실행 검증, 문서 갱신을 구분해 기록한다.

---

## 1. 요청과 목표

추가 요청은 네 가지 이펙트를 하나의 계획으로 묶는 것이다.

| 요청 | 이 문서에서의 이름 | 한 줄 정의 |
|---|---|---|
| 메시 파티클 | **A. 메시 파티클 보강** | 파티클 한 개가 메시 한 개로 그려진다. 이미 기본 기능이 있어 부족한 부분만 채운다. |
| 스플라인 파티클 | **B. 스플라인 파티클** | 스플라인 위에서 생성되거나 스플라인을 따라 흐르는 파티클. |
| 스태틱 메시에서 파티클로 변화 | **C. 정적 메시 분해(·응집)** | 정적 메시의 표면이 파티클로 흩어지며 사라지고(디졸브와 동기), 반대로 파티클이 모여 메시가 된다. |
| 스킨드 메시에서 파티클로 변화 | **D. 스킨드 메시 분해(·추종)** | 애니메이션 중인 캐릭터의 현재 포즈 표면에서 파티클을 만들고, 선택적으로 포즈를 따라간다. |

공통으로 필요한 기반은 두 가지다. **파티클 생성 위치를 정하는 형상 모듈**(지금은 원뿔뿐)과 **메시 표면 샘플러**다. B는 형상 모듈의 한 종류이고, C·D는 메시 표면 샘플러를 형상 모듈에 연결한 것이다. 그래서 단계 순서를 공통 기반, C, B, D, A 보강 순으로 잡았다(7절).

## 2. 현재 상태 (코드 확인)

### 2.1 이미 있는 것
- **메시 파티클의 기본 형태:** `ParticleEmitterData::meshHandle`이 있고, `ParticleSystem.cpp`(859행, 969행 부근)가 `meshHandle`이 있으면 그 메시를, 없으면 기본 쿼드(`QuadMesh`)를 파티클마다 인스턴스로 제출한다. 따라서 A는 신규 구현이 아니라 보강이다.
- **파티클 크기·알파 수명 커브:** `useSizeCurve`, `useAlphaCurve`(2026-12-01, 사용자 확인).
- **다중 이미터와 이벤트 체이닝:** 이미터 목록, 트리거(`Continuous`, `OnParentCollision`, `OnParentDeath`), 부모 지정.
- **CPU에서 읽을 수 있는 메시 원본:** `Mesh::GetRawStreamData(EMeshStream::Position / Material / SkinData)`, `GetRawIndexData`, `GetIndexStride`, `GetTopology`가 있다. `Material` 스트림은 `VertexMaterial`(법선, UV, 탄젠트, 색), `SkinData` 스트림은 `VertexSkinData`(`boneIDs` uvec4 + `weights` vec4)다. `Mesh::GetUVDensity`가 같은 원본 배열을 이미 CPU에서 읽고 있다.
- **스키닝 행렬:** `AnimatorComponent::finalBoneMatrices`. `Mesh::IsSkinned()`, `IsSkinCompatibleWith(skeleton)`.
- **스플라인:** `SplineCurve::Evaluate(점 목록, closed, parameter, SplineSample&)`, `SplineDistanceTable`(거리→매개변수), `SplineComponent`, `SplineFollowSystem`, `SplineMeshComponent`.
- **복합 이펙트의 메시 트랙:** `VFXMeshTrack`.

### 2.2 없거나 확인하지 못한 것
- **파티클 생성 형상 (부분 구현, 2026-12-02):** `EParticleSpawnShape`(`Cone`, `Sphere`, `Box`, `MeshSurface`, `Spline`)가 `ParticleEmitterData`에 추가되었다(P1·P2-a 확인, P2-b 미빌드). 스플라인 `Flow`·`Swirl` 모드 및 씬 `SplineComponent` 참조는 미구현이다.
- **메시 표면 샘플링과 메시→파티클 변환 (부분 구현, 2026-12-02):** `MeshSurfaceSampler`와 `MeshSurfaceSamplerCheck`가 구현되었다. 정적/스킨드 메시 분해·응집 연동은 미구현이다.
- **디졸브 셰이더:** `Engine/Resources`와 `Engine/Source`에서 "dissolve"를 찾지 못했다. `CompositeVisualEffectPlan.md`에 "디졸브 임계치" 연동이 계획으로만 적혀 있다.
- **`VFXMeshTrack` 화면 출력:** `CompositeVisualEffectPlan.md`에는 제출 로직이 누락되어 있다고 적혀 있다(문서 기준). 현재 코드 상태는 확인하지 못했다. 착수 전에 확인한다.
- **스킨드 메시의 CPU 스키닝 규약:** `finalBoneMatrices`가 `bone × inverseBind`가 이미 곱해진 스키닝 행렬인지(그대로 정점에 곱하면 되는지), 렌더러가 쓰는 정점 공간(메시 로컬 vs 모델 로컬)이 무엇인지 코드로 확인하지 못했다. 이 규약은 D의 성패를 가르므로 D 착수 전 반드시 확인한다(9절 1번).
- **CPU 파티클의 한계(GPU 도입의 이유):** 이미터당 `maxParticles` 최대 5000(`RANGE(10, 5000)`)이고, 제출 단계에서 **입자 하나마다** `StaticDrawCommand`를 만들어 `Renderer::SubmitStatic`을 호출한다(`ParticleSystem.cpp` 868행 이후, 빌보드 경로도 입자 순회). 캐릭터 한 명을 표면 점 수만 개로 분해하는 연출은 이 구조로는 시뮬레이션과 제출 비용이 모두 CPU에 쌓인다. 따라서 GPU 파티클을 도입한다(11절).
- **GPU 기반의 현재 범위:** `RHI`에 `Dispatch`, `BindComputeStorageBuffer`, `BindComputeStorageTexture`, `DrawIndexedInstancedIndirect`, `ERHIBufferType::IndirectArgs`, `TransitionBufferToIndirectArgument`, `CopyBufferToReadback`가 있고 `GetCapabilities().SupportsCompute/SupportsIndirectDraw`로 확인한다. **구현은 DirectX12뿐**이며 SDL GPU·Vulkan·Metal은 `NotImplemented`다(`MultiPlatformAndRHIExpansionPlan.md`). 같은 기반을 쓴 선례는 정적 메시 GPU 컬링과 간접 그리기(`GpuDrivenGeometry`)이고, 그 첫 단계는 측정 결과 이득이 없어 보류됐다(`GpuDrivenM1Stage1.md`, `DevelopmentPriorities.md` 6절). 파티클은 대수가 많아 사정이 다르지만 이득은 반드시 측정해서 확인한다.

## 3. 설계 원칙

1. **기본 동작 불변:** 새 필드는 `ALLOW_MISSING`이고 기본값은 기존 동작(원뿔 방출)과 같다. 기존 `.bameffect.json`은 그대로 열린다. 열거형 값은 끝에만 추가한다.
2. **순수 로직 분리:** 표면 샘플링, 스플라인 위 위치 계산, 디졸브 곡선은 씬·렌더러 없이 검사할 수 있는 순수 함수로 두고 `Engine/examples/*Check.cpp`로 수치 검사한다.
3. **예산 명시:** 표면 샘플 테이블 크기, 이미터당 입자 수, 추종 모드의 프레임당 정점 스키닝 수에 상한을 둔다. 상한을 넘으면 조용히 줄이고 경고 로그를 한 번 남긴다.
4. **엔진이 UI 문구를 정하지 않는다:** 표시 문구는 로캘 CSV로만 추가한다(AGENTS.md 11절).
5. **GPU 경로는 선택이고 CPU 경로가 기준이다:** 이미터의 `simulationBackend`(CPU 기본)로 고르고, `SupportsCompute`가 꺼진 장치(DX12 외, WASM)나 GPU 경로가 지원하지 않는 기능에서는 CPU 경로로 되돌린다. 같은 에셋이 두 경로에서 "비슷하게" 보이게 하되, 비트 단위 일치는 목표가 아니다.
6. **GPU에서 CPU로 되읽지 않는다:** 매 프레임 읽기 복사로 입자 수를 가져오지 않는다. 입자 수는 GPU 안에서 간접 인자로만 쓰고, 통계 표시는 지연된 읽기(`CopyBufferToReadback`, 몇 프레임 뒤)로만 한다.
7. **소스 메시는 참조일 뿐 소유하지 않는다:** 변환 이펙트는 소스 엔티티를 직접 수정하지 않고, 소스의 디졸브 값은 머티리얼 파라미터 하나로만 구동한다.

## 4. 공통 기반

### 4.1 생성 형상 모듈 (`EParticleSpawnShape`)
`ParticleEmitterData`에 형상 열거형과 그 하위 필드를 추가한다.

| 값 | 의미 | 사용처 |
|---|---|---|
| `Cone` (기본, 값 0) | 기존 동작 | 모든 기존 이펙트 |
| `Sphere`, `Box` | 부피/표면 안에서 균일 생성 | 후속 확장(작고 독립적) |
| `Spline` | 스플라인 위에서 생성 | B |
| `MeshSurface` | 메시 표면에서 생성 | C, D |

- 형상은 입자의 **초기 위치와 초기 법선**만 정한다. 초기 속도는 기존 `direction`/`spreadAngleDegrees`와 법선 방향 옵션(`alignToSurfaceNormal`과 같은 개념)으로 정한다.
- 형상의 기준 공간은 기존 `simulationSpace`(World/Local)와 함께 해석한다.

### 4.2 메시 표면 샘플러 (`MeshSurfaceSampler`)
- 입력: `Position`/`Material` 원본 스트림, 인덱스, 토폴로지(`TriangleList`만 지원하고 그 외는 실패).
- 구성: 삼각형 면적의 누적 분포 표를 한 번 만들고(메시 `GetGeometryVersion()`이 바뀌면 다시 만듦), 샘플마다 난수로 표를 이진 탐색해 삼각형을 고른 뒤 무게중심 좌표로 위치·법선·UV·정점 색을 보간한다.
- 결과 한 점(`SurfaceSample`): 삼각형 번호, 무게중심 좌표 두 값, 위치, 법선, UV. 삼각형 번호와 좌표를 보존하는 이유는 D에서 같은 점을 다시 스키닝하기 위해서다.
- 난수는 이펙트 시드로 결정적으로 만든다(같은 시드와 같은 메시는 같은 점). 재생·되감기 프리뷰에서 흔들리지 않게 하기 위함이다.
- 상주(`RequireResident`)되지 않은 메시는 샘플러가 기다리지 않고 "아직 준비되지 않음"으로 실패하고 다음 프레임에 다시 시도한다.
- 삼각형이 많으면 표 생성 비용이 커진다. 상한(예: 20만 삼각형)을 넘으면 LOD가 있는 메시는 낮은 LOD를 쓰고, 없으면 일정 간격으로 건너뛰며 경고를 남긴다(상한 값은 실측 후 조정).

## 5. 기능별 설계

### 5.1 B. 스플라인 파티클
**지원 모드(이미터 필드 `splineMode`):**
- `SpawnAlong`: 스플라인 위 임의 지점에서 생성(균일 거리 분포). 이후는 일반 파티클처럼 힘·충돌로 움직인다. 가장 작은 구현이다.
- `Flow`: 입자가 스플라인을 따라 흐른다. 입자 상태에 `splineDistance`(진행 거리)와 `radialOffset`(스플라인 중심에서의 이탈 벡터)을 두고, 매 프레임 거리를 `flowSpeed`로 증가시킨 뒤 `SplineDistanceTable::TryGetParameter`와 `SplineCurve::Evaluate`로 위치를 구한다. 끝에 도달하면 입자를 종료하거나(`Loop`이면 시작으로) 처리한다.
- `Swirl`: `Flow`에 스플라인 접선을 축으로 한 회전 오프셋을 더해 소용돌이·나선 효과를 낸다.

**스플라인 지정 방식(결정 필요, 9절 3번):** 이펙트 에셋이 씬 엔티티를 직접 참조할 수 없으므로 후보는 (a) 이펙트를 쓰는 엔티티(또는 자식)의 `SplineComponent`를 이름으로 찾는다, (b) 이펙트 에셋 안에 점 목록을 내장한다, (c) 복합 이펙트 트랙에서 스플라인 엔티티를 연결한다. 추천은 (a)(런타임 연결)이고, 에셋 단독 재생(에디터 프리뷰)을 위해 (b)를 보조로 둔다.

**합성 규칙:** `Flow`·`Swirl`에서는 중력·부력·항력·충돌을 무시하는 것을 기본으로 하고, 컬 노이즈만 `radialOffset`에 더한다. 힘과 병행하려면 `SpawnAlong`을 쓴다.

**편집기:** 형상 콤보에서 `Spline`을 고르면 스플라인 참조와 모드 필드를 보여 주고, 프리뷰 씬에 스플라인 곡선과 샘플 점을 `DebugDraw`로 그린다.

### 5.2 C. 정적 메시 분해(·응집)
**연출:** 정적 메시가 표면부터 흩어져 사라지고 그 위치에서 파티클이 떠올라 날아간다.

구성은 세 부분이다.
1. **소스 디졸브:** 소스 메시의 머티리얼에 `Dissolve`(0..1) 파라미터를 두고 임계값 이하 픽셀을 버리는 알파 클립을 셰이더 그래프로 만든다. 가장자리 발광은 선택이다. 머티리얼 에디터의 동적 상수 버퍼 경로(파라미터 변경은 셰이더 재컴파일 없음)를 쓴다. **기본 제공 디졸브 머티리얼 샘플이 필요하다**(없음을 2.2에서 확인).
2. **표면 파티클:** `MeshSurface` 형상 이미터가 소스 메시 표면에서 파티클을 생성한다. 방출률이나 버스트를 `Dissolve` 진행에 맞춘다(같은 곡선으로 두 곳을 구동).
3. **동기화:** 타임라인 노티파이(가칭 `MeshToParticles`)가 소스 엔티티와 파티클 이펙트와 지속 시간·곡선을 지정하고, 시작 시각에 이펙트를 생성하고 `Dissolve`를 곡선대로 올린다. 종료 후 소스를 숨기거나 파괴할지는 옵션이다. 복합 이펙트에서는 `VFXMeshTrack`이 소스 역할을 한다(2.2의 제출 로직 확인 필요).

**응집(역방향):** 입자가 목표 표면 점(샘플러가 준 위치)으로 `attractorTarget`을 향해 수렴한다. 수명 끝에서 목표에 정확히 도달하도록 위치를 `lerp(시작, 목표, 곡선(t))`로 보간한다. 이 동안 소스의 `Dissolve`를 1에서 0으로 내린다. 단계상 분해 뒤에 한다(7절).

### 5.3 D. 스킨드 메시 분해(·추종)
**1단계 — 스냅샷 변환(저렴):** 이펙트 시작 시점의 현재 포즈로 표면 점을 만든다. 샘플 한 점마다 삼각형의 세 정점 `VertexSkinData`로 CPU 스키닝(`Σ weight × finalBoneMatrices[boneID] × bindPosition`)을 하고 무게중심 좌표로 섞는다. 이후 파티클은 일반 파티클처럼 날아간다. 소스 엔티티의 월드 행렬을 곱해 월드 위치를 얻는다.

**2단계 — 추종:** 입자가 `(삼각형 번호, 무게중심 좌표)`를 기억하고, 수명 중 일정 구간 동안 매 프레임 그 점을 다시 스키닝해 포즈를 따라간다(`followSource`, `followDuration`). 입자 수 × 정점 3개의 스키닝 비용이 매 프레임 든다. 입자 수 상한과 추종 입자 수 상한을 둔다.

**규약 확인 전제(9절 1번):** `finalBoneMatrices`의 의미와 렌더러가 쓰는 정점 공간을 확인한 뒤 CPU 스키닝 함수를 작성하고, 렌더된 모습과 같은 위치에 입자가 나오는지 수동 확인한다.

**제외:** 모프 타깃 보정, 의복 시뮬레이션, 눈에 보이는 메시와 파티클의 셰이딩 연속성(색을 소스 텍스처에서 읽는 것은 5.4로 분리).

### 5.4 공통 선택 기능: 표면 색 전달
표면 샘플의 UV로 소스 머티리얼의 기본 색 텍스처를 읽어 파티클 시작 색으로 쓰면 분해 직전의 외형과 이어진다. CPU에서 텍스처를 읽어야 하므로 텍스처의 CPU 복사본 존재 여부 확인이 필요하고, 없으면 정점 색(`VertexMaterial::color`)만 쓴다. 후순위로 둔다.

### 5.5 A. 메시 파티클 보강
기본 인스턴스 제출은 이미 있다(2.1). 부족한 점을 먼저 확인하고 다음 중 필요한 것만 한다.
- 파티클 회전을 3축으로 확장하거나 속도 정렬(`alignToVelocity`)을 메시에도 적용.
- 메시 파티클용 인스턴스별 머티리얼 파라미터(수명 비율, 시작 색)를 셰이더에 전달.
- 메시 LOD 선택과 인스턴스 수 제한.
- 메시 파티클일 때 에디터 프리뷰의 메시 선택 UI와 바운딩 계산 확인.
**구현 (P2-c, 2026-12-02, 빌드·실행 전).** 정적 메시(`StaticMeshRendererComponent`)만 대상이며 스킨드(D)와 복합 이펙트(`VFXMeshTrack`) 경로는 아니다.
- **디졸브 값:** 새 파라미터를 만들지 않고 이미 있는 인스턴스별 `StaticMeshRendererComponent::customData.x`를 쓴다(머티리얼 복제 없음, 인스턴싱 유지). 머티리얼은 `Shader.InstanceCustomData` 노드로 읽는다. 샘플 그래프 `Docs/Samples/Dissolve_Sample.bamgraph.json`: `opacityMask = step(customData.x, 노이즈)`, 노이즈는 월드 좌표 사인 두 개의 합이다. 샘플 머티리얼 `Docs/Samples/Dissolve_Sample.bammat.json`(Masked, 양면)이 이 그래프를 가리키며, 셰이더는 머티리얼 에디터에서 컴파일해 채운다.
- **샘플 머티리얼 위치(9절 7번):** 엔진이 굽는 셰이더 없이 그래프만 내놓는 방식이라 프로젝트 샘플로 둔다. 머티리얼 에디터에서 새 머티리얼을 만들고 블렌드 모드를 Masked로, 셰이더 그래프 경로를 이 파일로 지정한 뒤 저장해 컴파일한다. 엔진 기본 머티리얼로는 제공하지 않는다.
- **노티파이:** `EAnimNotifyType::MeshToParticles`(끝에 추가), `MeshSourceName`(비우면 소유자 계층의 첫 정적 메시), `MeshParticleEffectPath`(`.bameffect`), `Duration`(디졸브 시간). 시작 시 변환 엔티티가 생기고 `ParticleSystem::StartMeshToParticles`가 소스 월드 변환을 따라가며 `customData.x`를 0→1로 올린다. 끝나면 방출을 멈추고 입자가 다 사라진 뒤 변환 엔티티를 지운다. 소스의 `customData.x`는 1로 남는다.
- **소스 메시 전달:** `ParticleEffectComponent::surfaceMesh`(런타임 값)를 `ParticleEmitterInstance::surfaceMeshOverride`로 넘겨 `MeshSurface` 형상 이미터가 이펙트에 적힌 메시 대신 소스 메시를 쓴다. 이펙트는 `MeshSurface` 형상 이미터를 가져야 한다.
- **사용자 확인(2026-12-02):** 머티리얼 컴파일 후 `customData.x`를 올리면 메시가 사라진다. 다만 디졸브와 입자가 "따로 노는" 느낌이었다(입자가 표면 전체에서 고르게 나옴). 아래 P2-c 보강으로 대응한다.
- **P2-c 보강: 경계 방출·경계 발광(2026-12-02, 빌드·실행 전).**
  - 노이즈는 월드 사인 대신 **소스 머티리얼 슬롯 1 텍스처**(샘플은 `Engine://Texture/Noise/perlin-noise.png`, UV 기준)다. 셰이더와 CPU가 같은 텍스처를 읽는다. CPU는 GPU 텍스처가 픽셀을 버리므로 시작 시 원본 파일을 stb로 다시 디코딩해 R 채널만 둔다(PNG 등만, 실패하면 경고 후 표면 전체 방출).
  - `customData.x`는 이제 진행도가 아니라 **경계 값**이다: `lerp(-band, 1.001, 진행도)`. `customData.y = band = 0.05`. 셰이더: `opacityMask = step(x, n)`, `emissive = (step(x, n) − step(x + y, n)) × 발광색`.
  - ~~방출: 표면 점을 뽑아 노이즈가 `[x − band, x)`일 때만 통과(최대 8번 재시도), 방출률은 상한~~ → 아래 "면적 비례 방출"로 대체. 사용자 확인: 발광은 보였으나 "디졸브와 입자 사이 간격을 발광으로 속이는 느낌"이었다(입자 수가 방출률을 따라 사라진 면적과 무관했다).
  - **면적 비례 방출(2026-12-02, 빌드·실행 전):** 이미터 인스턴스가 처음 한 번 표면 점을 `maxParticles`개 뽑아 노이즈 오름차순으로 정렬해 둔다(`edgePoints`). 매 갱신 경계 `x`가 지나간 점(노이즈 < x)을 모두 내보낸다. 넓게 사라지면 많이, 조금 사라지면 적게 나오고 디졸브가 끝나면 `maxParticles`개를 다 낸다. 이 모드에서는 방출 시간·방출률·버스트·`stopEmission`을 쓰지 않고 다른 경로(트리거 등)로 MeshSurface 입자를 내지 않는다. 경계가 되돌아가면 그 위치부터 다시 낸다. 점 목록은 샘플러가 다시 만들어지거나 노이즈가 바뀌면(`PrepareMeshToParticles`) 지운다.
  - **표면 색:** 경계에서 나온 입자는 `Particle::tint`에 소스 머티리얼 `baseColor`를 받고, 수명 색(`EvaluateColor`)에 곱한다. 텍스처·버텍스 색은 쓰지 않는다(이미터 색을 흰색으로 두면 표면 색이 그대로 나온다).
  - **이미터 권장값(코드 아님):** 시작 속도를 0 근처로, 위로 뜨는 힘(부력)이나 항력·컬 노이즈로 천천히 떨어져 나가게 하면 표면에서 떨어지는 순간이 보인다.
- **파티클 에디터 미리보기(2026-12-02, 빌드·실행 전):** 이미터 인스펙터 아래 "메시→파티클 미리보기" 접이식 영역에서 사용 여부·소스 메시·디졸브 머티리얼·시작 시간·디졸브 시간을 정한다(이펙트 파일에 저장하지 않음). 프리뷰 씬 원점에 소스 메시 엔티티를 두고, 시뮬레이션 스텝마다 타임라인 시간으로 진행도를 계산해 적용하므로 재생·스크럽·반복이 그대로 된다. 엔진의 `ParticleSystem::PrepareMeshToParticles`·`ApplyMeshToParticlesProgress`를 런타임 노티파이와 함께 쓴다. MeshSurface 이미터가 없거나 노이즈를 못 읽으면 경고 문구를 보인다.
- **하지 않은 것:** 입자 색을 표면 텍스처 색으로(현재 `baseColor` 상수만), 곡선 선택(선형), 응집(역방향), 타임라인 패널 미리보기(미리보기 모델은 스킨드라 소스가 없다), 타임라인을 처음부터 다시 돌릴 때 소스를 되돌리기(노티파이 시점에 되돌린다), 노이즈 CPU 표본의 쌍선형 보간.

착수 시 `ParticleSystem.cpp`의 제출부를 읽고 실제 부족한 항목을 이 절에 갱신한다.

## 6. 데이터와 직렬화

- `ParticleEmitterData`에 추가(모두 `ALLOW_MISSING`, 기본은 기존 동작): `spawnShape`(열거형, 기본 `Cone`), 형상별 하위 필드(`splineMode`, `splineEntityName`, `flowSpeed`, `splineRadius`, `swirlRate`, `surfaceSourceName`, `surfaceSeed`, `followSource`, `followDuration` 등. 이름은 구현 시 확정).
- 입자 런타임 상태(직렬화하지 않음)에 `splineDistance`, `radialOffset`, `surfaceTriangle`, `surfaceBarycentric`을 추가한다. 입자 구조체 크기 증가가 캐시와 메모리에 주는 영향을 구현 전에 확인한다.
- 소스 참조는 에셋 안에 씬 엔티티 핸들을 저장하지 않는다. 이름이나 호출 시 전달하는 인자로 런타임에 연결한다.
- 타임라인 노티파이(`MeshToParticles`)는 `EAnimNotifyType` 끝에 값을 추가한다.

## 7. 단계(Phase)와 완료 기준

GPU 파티클 도입(2026-12-01 결정)에 맞춰 순서를 다시 잡았다. 공통 기반과 CPU 기준 구현을 먼저 만들고(P), 그 위에 GPU 경로를 단계적으로 얹는다(G). 기능(C·B·D)은 GPU 경로에서 대량 입자로 완성한다.

| 단계 | 내용 | 완료 기준(코드 작성 후 사용자 확인) |
|---|---|---|
| **P1** | 생성 형상 모듈 인프라(`Cone` 기본, `Sphere`/`Box`)와 `MeshSurfaceSampler`(정적 메시, CPU) | 샘플러 수치 검사(점이 삼각형 안에 있음, 면적 비례 분포, 같은 시드는 같은 점). 기존 이펙트 재생 결과 불변. |
| **P2** | CPU 기준 구현: `MeshSurface`·`Spline`(`SpawnAlong`) 형상, 디졸브 머티리얼 샘플, 노티파이 `MeshToParticles`, 에디터 형상 UI | 정적 메시가 디졸브되며 표면에서 파티클이 올라오는 샘플 씬(입자 수 수천 개). 기존 `.bameffect` 열림. 로캘 키 누락 없음. |
| **G0** | GPU 가능성 확인과 측정 기준: `SupportsCompute`, 저장 버퍼 바인딩 수, 셰이더 레지스터 배치(`BINDING_LAYOUT.md`), 그래픽 패스가 인스턴스 버퍼를 간접 그리기로 읽는 경로, 입자 1만·10만·100만에서 CPU 경로의 프레임 시간 기준값 | 확인 보고서와 측정표. 이후 단계를 진행해도 되는지 결정(이득이 없으면 보류하고 이 줄에 근거를 적는다). |
| **G1** | GPU 파티클 최소 경로: 이미터 `simulationBackend`, 상태·생존·사망 목록 버퍼, 생성·갱신·인자 작성 Compute, 간접 인스턴스 그리기(빌보드), 수명 곡선 룩업, 바닥 평면 충돌 | 샘플 이펙트가 GPU에서 CPU와 비슷하게 재생됨. 입자 수가 CPU 상한(5000)을 넘어도 프레임 시간이 선형 증가하지 않음. 대안 경로(CPU) 불변. D3D12 디버그 레이어 오류 없음. |
| **G2** | C 정적 메시 분해를 GPU로: 표면 샘플 표(분포표 포함)를 GPU 버퍼로 올리는 `MeshSurface` 형상, 디졸브 동기, 응집(`attractorTarget`) | 정적 메시 한 개를 수만 개 입자로 분해·응집. 소스 디졸브와 입자 생성이 같은 곡선으로 맞음. |
| **G3** | B 스플라인을 GPU로: 스플라인을 거리 균등 위치·접선 룩업 표로 구워 업로드, `Flow`·`Swirl` | 수만 개 입자가 곡선을 따라 흐름. CPU `SplineCurve::Evaluate`와 같은 위치(오차 허용 범위 내, 비교 검사). |
| **G4** | D 스킨드 메시를 GPU로: 본 행렬 버퍼 업로드, 갱신 단계에서 삼각형·무게중심 좌표를 재스키닝(스냅샷과 추종) | 걷는 캐릭터가 포즈를 유지한 채 입자로 분해되고, 추종 입자가 포즈와 어긋나지 않음. 9절 1번(스키닝 규약) 선행. |
| **G5** | 충돌·정렬·하위 이펙트: 깊이 버퍼 기반 충돌 또는 단순 도형 충돌, 알파 블렌딩용 정렬(비토닉), GPU 안의 사망 시 하위 생성 | 지형 위 파편이 튕김. 알파 블렌딩 순서 오류 없음. |
| **P3** | A 메시 파티클 보강(3축 회전, 인스턴스별 파라미터, LOD)과 GPU 메시 인스턴싱(메시별 간접 그리기), 표면 색 전달 | 메시 파티클을 CPU와 GPU 모두에서 사용. |

각 단계의 공통 검증: 기존 파티클 자동 검사(`VFXBlendAndPassCheck` 등)가 변하지 않음, 새 검사 추가(GPU 단계는 가능한 한 CPU 구현과 값을 비교하는 검사), 에디터에서 저장·재열기 유지, 로캘 JSON 재생성 후 키 누락 없음. GPU 단계는 D3D12 디버그 레이어와 셰이더 컴파일 확인이 필요하며, 자동 검사로 확인하지 못하는 시각 확인은 단계별 수동 절차를 `ImplementationLog.md`에 남긴다.

## 8. 로캘·단축키·에디터

- 표시 문구는 `Engine.csv`(속성, 열거 이름)와 `Editor.*.csv`(에디터 메뉴, 툴팁)에 행으로만 추가하고, JSON은 변환 도구로 재생성한다.
- 새 단축키는 만들지 않는다. 필요하면 `ShortcutManager` 등록 원칙(AGENTS.md 11절)을 따른다.
- 파티클 편집기에는 기존 `ParticleEditorPanel`의 속성 표와 카테고리 구조를 따라 "생성 형상" 카테고리를 추가한다. 프리뷰의 기즈모는 `DebugDraw`를 쓴다.
- 소스 메시를 에디터 프리뷰에서 지정하는 방법(프리뷰 모델 슬롯 또는 에디터 프리뷰 전용 인자)은 P2에서 확정한다.

## 9. 미결정·확인할 것 (착수 전)

1. **스키닝 규약 확인(D의 선행 조건):** `AnimatorComponent::finalBoneMatrices`의 의미, `SkinData`의 본 인덱스가 스켈레톤 본 인덱스와 직접 대응하는지, 렌더러 스키닝 셰이더의 정점 공간.
2. **`VFXMeshTrack` 제출 상태:** 문서의 "제출 로직 누락"이 현재도 맞는지. 맞다면 C를 복합 이펙트에 넣을 때 선행으로 해결해야 한다.
3. **스플라인 지정 방식:** 5.1의 (a)(b)(c) 중 선택.
4. **메시 원본 보관:** `m_RawData`가 모든 메시(스트리밍 해제 메시, 동적 메시)에서 유지되는지, 상주되지 않은 메시의 처리.
5. **입자 수 한계:** GPU 도입으로 해소하는 방향으로 결정했다(11절). 남은 확인은 GPU 경로의 상한(기본값, 최대값)과 VRAM 예산이다.
6. **입자 구조체 확장 비용:** 새 상태 필드가 CPU 파티클 업데이트 성능에 미치는 영향.
7. **디졸브 머티리얼 위치:** 엔진 기본 머티리얼로 제공할지, 프로젝트 샘플로 둘지.

## 10. 이번 계획에서 하지 않는 것

- DX12 외 백엔드(SDL GPU, Vulkan, Metal)의 컴퓨트 구현. GPU 파티클은 DX12에서 먼저 하고 다른 백엔드는 CPU 경로로 되돌린다.
- 비동기 컴퓨트 큐, 파티클 간 충돌, GPU 안의 유체 시뮬레이션.
- 이미터 간 충돌, 유체·천 시뮬레이션.
- 모프 타깃 기반 변형, 버텍스 애니메이션 텍스처(VAT) 베이킹. 필요하면 별도 계획으로 분리한다.
- 파티클이 모여 임의의 새 메시를 만드는 일반 모핑(응집은 같은 소스 메시의 표면 점으로 수렴하는 경우만 다룬다).

## 11. GPU 파티클 도입 방향 (2026-12-01 결정)

### 11.1 방향
이미터마다 시뮬레이션 백엔드를 고른다(`simulationBackend`: `CPU` 기본, `GPU`). 에셋 형식과 편집기는 같고, GPU 이미터는 입자 상태를 GPU 버퍼에 두고 Compute로 갱신해 간접 그리기로 출력한다. CPU 백엔드는 지금 구현을 그대로 유지하며 기준 구현과 폴백이 된다.

### 11.2 왜 이 방식인가 (대안 비교)
| 안 | 장점 | 제약 | 판단 |
|---|---|---|---|
| CPU 경로 유지, 상한만 올림 | 구현 변경이 가장 작다. | 입자마다 CPU 제출 명령이 늘어 비용이 선형 이상으로 증가한다(`SubmitStatic` 호출). 캐릭터 분해 규모에는 부적합. | 기각 |
| CPU 시뮬레이션 + 인스턴스 버퍼 한 번에 업로드 | 제출 비용은 줄인다(입자당 명령 제거). | 시뮬레이션은 여전히 CPU 한계. | 중간 단계로 활용 가능(G0에서 측정) |
| **GPU 시뮬레이션 + 간접 그리기(선택)** | 수만~수십만 입자. 표면 샘플·스키닝도 GPU에서 처리해 CPU 부하가 일정. | DX12 전용, 셰이더·바인딩 작업, 디버깅 어려움, 씬 레이캐스트 충돌 불가, 이벤트 연쇄가 어려움. | 채택(단계적) |

### 11.3 구성
- **버퍼(이미터당):** 입자 상태 구조 버퍼(위치, 속도, 나이/수명, 크기, 회전, 색, 시드, 선택적으로 표면 삼각형 번호·무게중심 좌표·스플라인 거리), 사망 목록(빈 슬롯)과 생존 목록, 카운터 버퍼, 간접 인자 버퍼(`IndirectArgs`), 렌더용 인스턴스 버퍼(기존 `BindInstanceBuffer` 경로와 같은 96바이트 인스턴스 배치를 쓴다. `GpuDrivenGeometry`가 쓰는 방식과 같다).
- **프레임당 Compute 순서:** (1) 생성: CPU가 방출률·버스트로 이번 프레임 생성 수를 계산해 상수 버퍼로 넘기고, GPU가 사망 목록에서 슬롯을 꺼내 초기화한다. (2) 갱신: 힘(중력, 부력, 항력, 바람, 컬 노이즈), 수명 곡선, 충돌, 생존 목록 기록, 사망 처리. (3) 인자 작성: 생존 수로 간접 인자와 인스턴스 버퍼 내용을 만든다. (4) 렌더: `DrawIndexedInstancedIndirect`.
- **곡선 입력:** 크기·알파·색 곡선은 CPU에서 1차원 룩업 표(예: 64~256 샘플)로 구워 상수 또는 텍스처로 올린다. `FloatCurve` 평가를 HLSL에서 다시 구현하지 않는다.
- **시간:** 갱신은 프레임 `dt`(히트스톱·시간 배율 반영)를 쓴다. 에디터 프리뷰의 되감기·스크러빙은 CPU 경로와 같이 "0초부터 고정 간격으로 다시 시뮬레이션"하는 방식으로 하되, 비용이 크면 GPU 이미터는 스크러빙 시 마지막 정지점부터 이어서 재생한다(G1에서 결정).
- **결정성:** 입자 시드는 이미터 시드와 입자 번호의 해시로 만든다. GPU의 병렬 순서와 무관하게 입자 한 개의 초기값이 같다. 생성 순서(슬롯 배정)는 비결정적일 수 있어 입자 번호는 슬롯이 아닌 누적 생성 번호를 쓴다.
- **경계(컬링):** 입자가 GPU에만 있으므로 CPU는 정확한 경계를 모른다. 이미터 경계는 "형상 크기 + 최대 속도 × 최대 수명"으로 보수적으로 만든다. 경계가 너무 커서 컬링 이득이 없으면 수동 경계 값을 허용한다.
- **패스와 블렌딩:** 기존 `VFXPassHelper`의 패스·블렌드 수용 규칙을 그대로 쓴다(GPU 이미터도 머티리얼의 블렌드 모드로 패스를 고른다). 알파 블렌딩은 입자 정렬이 필요하므로 G5까지는 가산(Additive)·프리멀 알파 위주로 쓰고, 정렬 없는 알파 블렌딩은 순서 오류가 가능하다고 문서와 에디터 경고에 적는다.
- **제출 경로:** `Renderer`에 `SubmitStatic`과 별도로 GPU 이미터 제출 경로가 필요하다(입자 수를 CPU가 모르므로 명령 하나가 이미터 전체를 나타낸다). 구체 형태는 G0에서 확정한다.

### 11.4 기능별 GPU 설계 요점
- **정적 메시 표면(C):** `MeshSurfaceSampler`가 만든 삼각형 면적 분포표와 삼각형 목록을 GPU 버퍼로 한 번 올리고(메시 `GetGeometryVersion()`이 바뀔 때만 다시), 생성 Compute가 난수로 삼각형을 고르고 무게중심 좌표를 구해 위치·법선·UV를 계산한다. 메시의 GPU 버퍼(`Mesh::GetPositionBuffer` 등)를 Compute에서 읽을 수 있는지(읽기 전용 바인딩)는 G0에서 확인하고, 안 되면 CPU 원본(`GetRawStreamData`)을 별도 버퍼로 복사해 올린다.
- **스플라인(B):** 스플라인을 CPU에서 `SplineDistanceTable`과 `SplineCurve::Evaluate`로 거리 균등 위치·접선 표(예: 1024개)로 구워 올리고, GPU는 거리로 표를 선형 보간한다. 곡선 수식을 GPU에서 다시 구현하지 않으므로 CPU와 값이 맞는다.
- **스킨드 메시(D):** 본 행렬(`finalBoneMatrices`)을 매 프레임 구조 버퍼로 올리고, 스킨 데이터(`VertexSkinData`: 본 번호 4개와 가중치 4개)와 삼각형 인덱스를 GPU에 둔다. 생성 시 표면 점을 스키닝하고, 추종 입자는 갱신 단계에서 `(삼각형, 무게중심 좌표)`를 다시 스키닝한다. 입자 수만큼 정점 3개씩 스키닝하는 비용이 GPU에서 처리되어 CPU 상한이 없어진다.
- **충돌:** GPU에서는 `PhysicsSystem::Raycast`를 쓸 수 없다. 1차는 바닥 평면(기존 `floorHeight`), 2차는 깊이 버퍼 기반 단순 충돌과 소수의 구·상자 목록(CPU가 업로드)이다. 월드 지오메트리와의 정확한 충돌이 필요한 이펙트는 CPU 이미터로 둔다.
- **이벤트 연쇄(`OnParentCollision`, `OnParentDeath`):** CPU가 입자 이벤트를 받는 현재 방식은 GPU에서 되읽기가 필요해 쓰지 않는다. G5에서 GPU 안의 추가(append) 버퍼로 하위 생성을 구현하고, 그 전까지 GPU 이미터는 `Continuous` 트리거만 지원한다(에디터가 다른 트리거를 선택하면 경고하고 CPU로 돌린다).

### 11.5 위험과 확인
| 위험 | 대응 |
|---|---|
| DX12 외 장치와 WASM에서 동작하지 않음 | `SupportsCompute` 확인 뒤 자동으로 CPU 백엔드로 되돌림. 에디터에 현재 실제 백엔드를 표시. |
| GPU 컬링 전례처럼 이득이 없을 수 있음(`GpuDrivenM1Stage1.md`) | G0에서 입자 1만·10만·100만 기준 측정표를 만들고, 이득이 확인되지 않으면 보류. |
| 디버깅이 어려움(AI는 실행할 수 없고 사용자가 D3D12 디버그 레이어로 확인해야 함) | 단계를 작게 나누고, CPU 구현과 값을 비교하는 읽기 검사(`CopyBufferToReadback`)를 개발용으로 둠. |
| 셰이더 바인딩 규약 위반 | [Shader/BINDING_LAYOUT.md](Shader/BINDING_LAYOUT.md)를 따르고 `GpuDrivenGeometry`의 레지스터 배치를 참고. |
| VRAM 사용량 증가 | 이미터당 최대 입자 수에 상한을 두고, 메모리 사용량을 이미터 정보로 표시. |
| 패키징된 Client에서 셰이더 누락 | 새 셰이더를 `Engine/Resources/Config/Startup/02_Shaders.json` 등록 목록과 패키징 목록에 추가. |
| 에디터 프리뷰의 되감기 비용 | 11.3의 시간 항목 참조. |

### 11.6 G0에서 확정할 질문
1. 그래픽 패스가 Compute가 쓴 인스턴스 버퍼를 `BindInstanceBuffer`+간접 그리기로 읽을 때 필요한 자원 상태 전환이 이미 있는가(`GpuDrivenGeometry`와 동일 방식인가).
2. Compute가 메시의 정점·인덱스·스킨 버퍼를 읽기 전용으로 바인딩할 수 있는가(`BindComputeStorageBuffer`는 쓰기 가능 저장 버퍼용).
3. 이미터 한 개에 필요한 저장 버퍼 수가 `BINDING_LAYOUT.md`의 Compute 레지스터 한도 안인가.
4. 알파 블렌딩 파티클의 정렬을 CPU가 대신하지 못하므로 GPU 정렬의 필요 시점.
5. GPU 이미터의 `Renderer` 제출 인터페이스 형태.

## 12. 갱신 기록

- 2026-12-01: 최초 작성. 구현 없음.
- 2026-12-01: 사용자 결정에 따라 GPU 파티클 도입 방향(11절)을 추가하고 7절 단계표를 GPU 단계(G0~G5) 포함으로 다시 짰다. 구현 없음.
