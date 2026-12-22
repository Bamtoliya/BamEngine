# Render Graph (Frame Graph) 도입 분석 및 상세 설계 계획

- 작성일: 2026-12-04
- 상태: **Phase 0·1·2·3·4 전체 1차 구현 및 사용자 빌드·테스트·에디터 실환경 확인 완료 (2026-12-05)**
- 선행 및 병렬 제약: 현재 진행 중인 **Plan E (`Docs/EnvironmentAndFoliageAdvancementPlan.md`)**가 `DeferredSceneRenderer` 및 렌더링 핵심 경로를 수정 중이므로, **Phase 0~2 코드 착수는 Plan E 머지 이후** 진행을 권장한다. 단, **Phase 1(독립 CPU-Only 코어 및 `RenderGraphCheck`)**은 기존 렌더링 파일을 건드리지 않으므로 병렬 착수가 가능하다.
- 관련 문서:
  - [RenderPipelineProfilePlan.md](RenderPipelineProfilePlan.md)
  - [RenderingDevelopmentPlan.md](RenderingDevelopmentPlan.md)
  - [BINDING_LAYOUT.md](../../Shader/BINDING_LAYOUT.md)
  - [BamEngineFeatureExpansionPlans-2026-11-26.md](../../Research/ExpansionPlan/BamEngineFeatureExpansionPlans-2026-11-26.md) (`FP-14`, `FP-40`)
  - [SourceOrganizationGuidelines.md](../../Guidelines/SourceOrganizationGuidelines.md)

---

## 1. 현재 BamEngine 렌더링 구조 분석

현재 코드베이스(`Engine/Source/Render/`)를 정적 분석한 결과, BamEngine은 **선언적 프로필(`RenderPipelineProfile`) → 평탄화 어댑터(`DeferredProfilePasses`) → 전역 우선순위 큐(`RenderPassManager` + `Renderer`) → 암묵적 배리어(`RHI`)**의 4계층으로 동작한다.

```mermaid
flowchart TD
    Profile["RenderPipelineProfile\n(Deferred.bamrenderpipeline.json)"] --> Adapter["DeferredProfilePasses\n(패스 타입별 수동 매핑)"]
    Adapter --> RPM["RenderPassManager (Singleton)\npriority 정수 정렬"]
    Adapter --> RTM["RenderTargetManager (Singleton)\n문자열 키 영구 RT 맵"]
    Scene["DeferredSceneRenderer\n(카메라/조명/후처리 제출)"] --> Renderer["Renderer::Render()\n등록된 패스 순회 실행"]
    RPM --> Renderer
    RTM --> Renderer
    Renderer --> RHI["RHI / DirectX12RHI\nBegin/EndRenderPass 암묵 전이\n+ 단발성 Buffer Barrier"]
```

### 1.1 현재 구조의 장점 (유지해야 할 기반)

1. **선언적 프로필 스키마 확보**: `Engine/Resources/RenderPipelines/Deferred.bamrenderpipeline.json`과 `RenderPipelineProfile.h`가 이미 `Passes[]`, `Inputs`, `Output` 구조를 정의하고 있으며, `ValidateRenderPipelineProfile()`로 GPU 없이 입출력 슬롯과 순서를 검증한다.
2. **호스트 간 경로 통합**: Editor Game View와 Windows Client가 동일한 프로필을 읽어 렌더링 구성을 생성한다.
3. **패스 단위 정리 API 확보**: `RenderPassManager::RemoveRenderPass()`, `Renderer::ForgetRenderPass()`, `RenderTargetManager::RemoveRenderTarget()`로 인스턴스 단위 해제 경로가 마련되어 있다.

### 1.2 현재 구조의 한계와 Render Graph 도입 이유

| 영역 | 현재 구현 (`Engine/Source/Render/`) | 한계 및 문제점 |
| :--- | :--- | :--- |
| **패스 실행 순서** | `RenderPassManager::SortRenderPasses()`가 `uint32 priority` 정수로 정렬 | 패스 간 실제 데이터 의존성(Read/Write)이 런타임에 표현되지 않음. 새 패스(Volumetric Cloud, Rain, SSR, Motion Vector 등) 추가 시 `priority` 충돌 및 순서 오류 위험이 커짐. |
| **리소스 수명·메모리** | `RenderTargetManager`가 `unordered_map<wstring, RenderTarget*>`에 영구 할당. 멀티 뷰는 `prefix` 문자열로 구분 | 일시적(Transient) 중간 버퍼(블러, 다운샘플, 임시 HDR 등)도 프레임 전체 동안 영구 점유됨. Scene View / Game View / 프리뷰 간 메모리 재사용 불가. |
| **RHI 배리어 관리** | `BeginRenderPass`/`EndRenderPass` 내부 암묵 전이 + `ResourceBarrierUAV`, `TransitionStorageBufferToShaderRead`, `TransitionBufferToIndirectArgument` | `RHI.h:176` 주석에 명시된 대로 동일 프레임 내 다중 전이(Write → Read → Write)를 일반화한 상태 추적기가 없음. Compute/GPU-Driven/후처리 패스가 늘수록 D3D12 상태 불일치 위험 증가. |
| **패스 조합 확장성** | `DeferredProfilePasses`가 `DirectionalShadow`, `GBuffer`, `DeferredLighting` 등 고정 타입에 대해 멤버(`m_LightingInputs`, `m_ColorTarget` 등)를 수동 바인딩 | 프로필에 임의의 신규 패스나 조건부 패스(예: 비활성 효과 자동 제거)를 유연하게 끼워 넣기 어려움. |
| **디버깅·가시성** | 패스별 자원 읽기/쓰기 관계, 배리어 발생 지점, 미사용 패스 여부를 한눈에 볼 수 없음 | 렌더링 버그(잘못된 상태 전이, 불필요한 풀스크린 패스) 원인 추적 비용이 높음. |

---

## 2. 목표 아키텍처 설계

### 2.1 핵심 설계 원칙

1. **Authoring Graph와 Runtime Render Graph의 분리**:
   - `RenderPipelineProfile`(`.bamrenderpipeline.json`)은 **제작/배포용 설정 에셋**으로 유지한다.
   - `RenderGraph`는 **매 프레임(또는 구성 변경 시) 실행 계획을 컴파일하는 런타임 객체**다.
2. **점진적 전환 (Zero Big-Bang Rewrite)**:
   - 기존 `RenderPassManager` / `RenderTargetManager` 기반 경로를 즉시 삭제하지 않는다.
   - 뷰(View) 단위로 `RenderGraph` 실행 경로를 선택할 수 있게 하여, 기존 경로와 **Image Parity(화면 동일성)**를 검증하며 전환한다.
3. **단일 Graphics Queue 우선, 고급 기능은 단계적 도입**:
   - 1~3단계는 단일 Graphics Queue와 기존 `RHITexture`/`RHIBuffer` 풀링으로 안정성을 확보한다.
   - Placed Resource Aliasing과 Async Compute는 별도 Fence/메모리 안전성 검증 후 4단계에서 도입한다.
4. **백엔드 독립성**:
   - Render Graph 코어는 `ERHIResourceState` 추상 상태만 다루며, D3D12 `D3D12_RESOURCE_BARRIER` 변환은 `DirectX12RHI` 내부에 캡슐화한다. (SDLGPU/Vulkan/WebGPU는 동일 인터페이스로 확장 가능)

### 2.2 모듈 배치 (`SourceOrganizationGuidelines.md` 준수)

```text
Engine/Source/Render/RenderGraph/
├── Public/
│   ├── RenderGraphTypes.h          # 핸들(RGResourceHandle), 상태(ERGResourceState), 디스크립터
│   ├── RenderGraphBuilder.h        # RGPassBuilder (Read/Write/ReadWrite/Create 선언 API)
│   ├── RenderGraph.h               # RenderGraph (Setup, Compile, Execute)
│   ├── RenderGraphDebugSnapshot.h  # 불변 디버그 스냅샷 (FP-40 뷰어 계약)
│   └── RGTransientResourcePool.h   # 프레임 간 Transient 텍스처/버퍼 풀
└── Private/
    ├── RenderGraph.cpp             # 검증, 위상 정렬, 컬링, 수명 계산, 배리어 플래닝
    └── RGTransientResourcePool.cpp
```

### 2.3 핵심 데이터 모델

#### 1) 버전 핸들 (`RGResourceHandle`)
제자리 갱신(In-place Write, 예: `ForwardOpaque`가 `Lighting.HdrColor`에 덧붙여 그림)을 그래프의 순환(Cycle) 없이 표현하기 위해 **리소스 ID + 버전(Version)** 쌍을 사용한다.

```cpp
struct RGTextureHandle
{
    uint16 Index = 0xFFFF;
    uint16 Version = 0;

    bool IsValid() const noexcept { return Index != 0xFFFF; }
    bool operator==(const RGTextureHandle&) const = default;
};

struct RGBufferHandle
{
    uint16 Index = 0xFFFF;
    uint16 Version = 0;

    bool IsValid() const noexcept { return Index != 0xFFFF; }
    bool operator==(const RGBufferHandle&) const = default;
};
```
- `Read(handle)`는 해당 `Version`을 생산한 패스에 대한 의존성 엣지를 생성한다.
- `Write(handle)` 또는 `ReadWrite(handle)`는 기존 `Version`을 읽고(필요 시) `Version + 1`의 새 핸들을 반환한다.
- 이전 버전을 이후 패스가 참조하려고 하면 컴파일러가 `UseAfterOverwrite` 오류로 즉시 검출한다.

#### 2) 추상 리소스 상태 (`ERHIResourceState`)
`Engine/Source/Render/RHI/Public/RHITypes.h`에 백엔드 공통 상태 비트/열거형을 추가한다.

- `Common`
- `RenderTarget`
- `DepthWrite` / `DepthRead`
- `ShaderResource` (PS/Non-PS 통합 또는 필요 시 분리)
- `UnorderedAccess`
- `CopySource` / `CopyDest`
- `IndirectArgument`
- `Present`

#### 3) 외부(Imported) 리소스와 Transient 리소스
- **Transient**: 그래프 내부에서 `CreateTexture(desc)` / `CreateBuffer(desc)`로 생성. 수명(`firstUsePass` ~ `lastUsePass`) 동안만 풀에서 대여하고 프레임 종료 시 반환.
- **Imported (External)**: 백버퍼, 에디터 뷰포트 출력 RT, Temporal History(TAA/MotionHistory), 지속성 Shadow Atlas 등 외부 소유 리소스. `ImportTexture(name, rhiTexture, initialState, finalState)`로 등록하며, 그래프 실행 종료 시 `finalState`로 자동 전이한다.

#### 4) 패스 선언 (`RGPassBuilder`)
```cpp
graph.AddPass("DeferredLighting", ERGPassFlags::Graphics,
    [&](RGPassBuilder& builder)
    {
        builder.Read(gbufferDiffuse, ERHIResourceState::ShaderResource);
        builder.Read(gbufferNormal,  ERHIResourceState::ShaderResource);
        builder.Read(shadowDepth,    ERHIResourceState::ShaderResource);
        hdrColor = builder.Write(hdrColor, ERHIResourceState::RenderTarget);
    },
    [=](const RGPassContext& ctx)
    {
        // 실제 드로우/디스패치 실행
    });
```
- `ERGPassFlags`: `Graphics`, `Compute`, `Copy`, `NeverCull` (외부 부수효과가 있는 패스 보호).

### 2.4 컴파일 및 실행 파이프라인 (7단계)

```mermaid
flowchart LR
    S1["1. Setup\n패스·자원 선언"] --> S2["2. Validate\n순환·미정의 검사"]
    S2 --> S3["3. Dependency\n버전 기반 DAG 구축"]
    S3 --> S4["4. Topo Sort\n결정론적 위상 정렬"]
    S4 --> S5["5. Pass Cull\n미도달 패스 제거"]
    S5 --> S6["6. Lifetime & Barrier\n수명·배리어 계획"]
    S6 --> S7["7. Allocate & Execute\n풀 대여·RHI 실행"]
```

1. **Setup**: 각 시스템/프로필 어댑터가 `AddPass()`로 패스와 입출력 핸들을 선언.
2. **Validate**:
   - 유효하지 않은 핸들 참조, 쓰기 전 읽기(Read-before-Write), 덮어쓴 이전 버전 참조 검출.
   - 순환 의존성(Cycle) 검출 시 명확한 패스 체인 오류 메시지 반환.
3. **Versioned Dependency Edge**: 각 `(ResourceIndex, Version)`의 생산자(Producer) 패스와 소비자(Consumer) 패스 간 방향 엣지 생성.
4. **Topological Sort**: Kahn 알고리즘 기반 정렬. 동률(in-degree == 0)일 때는 **등록 순서(declaration order)를 보존**해 프레임 간 결정론적(Deterministic) 실행을 보장한다.
5. **Unreachable Pass Culling**:
   - 루트(Root) 기준: `Output`으로 지정된 리소스, `Imported` 리소스에 쓰는 패스, `ERGPassFlags::NeverCull` 패스.
   - 루트에서 역방향 DFS/BFS로 도달 불가능한 패스는 컬링하고 `culledReason`을 스냅샷에 기록한다.
6. **Lifetime & Barrier Planning**:
   - 살아남은 패스 순서대로 각 리소스의 `firstUsePass`, `lastUsePass` 계산.
   - 각 패스 진입 직전 필요한 `TransitionBarrier`(이전 상태 != 요구 상태)와 `UAVBarrier`(UAV Write → UAV Read/Write)를 하나의 배치(`std::vector<RHIResourceBarrier>`)로 병합.
   - 마지막 패스 종료 후 `Imported` 리소스를 `finalState`로 복귀시키는 에필로그 배리어 생성.
7. **Allocate & Execute**:
   - Transient 리소스를 `RGTransientResourcePool`에서 디스크립터(해상도·포맷·Usage) 일치 항목으로 대여.
   - 정렬된 패스 순회: `RHI->ResourceBarriers(pass.preBarriers)` → `pass.execute(ctx)` 실행.

### 2.5 RHI 확장 계약 (`DirectX12RHI` 공존 전략)

기존 `DirectX12RHI::BeginRenderPass()` / `EndRenderPass()`가 내부적으로 수행하는 암묵적 상태 전이와 충돌하지 않도록 다음 규약을 둔다.

- `IRHI`에 범용 배리어 배치 API 추가:
  ```cpp
  virtual EResult ResourceBarriers(std::span<const RHIResourceBarrier> barriers) { return EResult::NotImplemented; }
  ```
- `DirectX12Texture` / `DirectX12Buffer`가 현재 `D3D12_RESOURCE_STATES`를 일관되게 추적하도록 정리하고, `ResourceBarriers()`가 실제 상태와 목표 상태가 같으면 no-op으로 건너뛰도록 방어한다.
- Render Graph로 실행되는 패스는 `RenderPassDesc`에 `bool skipImplicitTransitions = true` 옵션을 두어 중복 배리어를 방지한다.

---

## 3. 단계별 구현 로드맵

각 단계는 독립적으로 빌드·검증·커밋 가능한 단위로 나눈다.

### Phase 0: RHI 명시적 상태·배리어 기반 정비 *(Plan E 머지 후 착수)*
- **목표**: `IRHI`와 `DirectX12RHI`에 범용 `ERHIResourceState` 및 `ResourceBarriers()` 배치 API 추가.
- **범위**: `RHITypes.h`, `RHI.h`, `DirectX12RHI.h/.cpp`, `DirectX12Texture`, `DirectX12Buffer`.
- **검증**: 기존 `Deferred` 씬 실행 시 D3D12 Debug Layer 경고/오류 0건 유지.

### Phase 1: CPU-Only Render Graph 코어 및 단위 테스트 *(Plan E와 병렬 착수 가능)*
- **목표**: GPU/RHI 의존성 없이 독립 컴파일·검증되는 `RenderGraph` 코어 완성.
- **범위**: `Engine/Source/Render/RenderGraph/` 신규 모듈 + `RenderGraphCheck` CTest 타깃.
- **핵심 구현**:
  - `RGTextureHandle`/`RGBufferHandle`, `RGPassBuilder`, `RenderGraph::Compile()`
  - 검증(Cycle, Read-before-Write, Use-after-Overwrite), 결정론적 위상 정렬, 미도달 패스 컬링, 수명 계산, 배리어 플랜 생성, `RenderGraphDebugSnapshot` 추출.
- **검증 (`RenderGraphCheck`)**:
  - 정상 Deferred 그래프 토폴로지 정렬 및 배리어 시퀀스 검증
  - 순환 그래프 / 미정의 읽기 / 덮어쓰기 후 구버전 읽기 오류 검출
  - 미사용 패스 컬링 및 `NeverCull` / `Imported` 보존 검증
  - Transient 리소스 `firstUse`~`lastUse` 구간 정확성 검증

### Phase 2: `RenderPipelineProfile` 어댑터 및 Game View 파일럿 전환
- **목표**: 기존 `Deferred.bamrenderpipeline.json`을 `RenderGraph`로 컴파일·실행하고, Editor Game View에서 기존 경로와 동일한 화면 출력.
- **범위**: `DeferredProfileGraphAdapter`(신규), `DeferredSceneRenderer` 연동(토글 플래그로 기존 경로와 A/B 전환 가능).
- **검증**:
  - `RaytracingScene3` 기준 기존 경로 vs Render Graph 경로 **Image Parity** 확인 (GBuffer, Directional/Point Shadow, Forward Opaque/Transparent, PostProcess, UI 합성)
  - D3D12 Debug Layer 무경고
  - 창 리사이즈 및 PIE 진입/종료 반복 시 리소스 누수 없음

### Phase 3: Transient 리소스 풀 및 멀티 뷰포트 통합
- **목표**: `RGTransientResourcePool` 도입으로 중간 RT 메모리 재사용, Scene View / Game View / Client 통합.
- **범위**: `RGTransientResourcePool`, `TemporalHistory` / `MotionHistory`의 Imported 리소스 연동, Client 실행 경로 연결.
- **검증**:
  - Scene View + Game View 동시 활성 시 피크 VRAM 및 할당 RT 수 비교 측정
  - 리사이즈 시 구버전 풀 리소스의 지연 해제(RHI 프레임 완료 후 해제) 검증
  - CPU 그래프 컴파일 시간 측정 (목표: 일반 Deferred 씬 기준 `< 0.2ms`)

### Phase 4: 에디터 `Render Graph Viewer` (`FP-40`) 및 선택적 고도화
- **목표**: `RenderGraphDebugSnapshot`을 소비하는 에디터 패널 구현 및 필요 시 고급 최적화 검토.
- **범위**:
  - `Editor`: `Render Graph Viewer` 패널 (패스 실행 순서 테이블, 리소스 수명 타임라인, 컬링 사유, 배리어 목록, CPU/GPU 타이밍)
  - Shipping 빌드에서는 스냅샷 캡처 비활성화
  - *(선택)* Placed Resource Aliasing / Async Compute는 실제 VRAM·GPU 병목 프로파일링 근거가 확보된 뒤 별도 설계로 착수

---

## 4. 완료 및 검증 체크리스트

2026-12-12 구조 개편에서 확인한 Phase 3의 범위는 슬롯 할당 계획, GPU 캐시 생성과 뷰어의 추정치 표시다. 실제 패스의 이름 기반 타깃을 풀 텍스처로 교체하는 작업과 실측 VRAM 절감은 확인되지 않았다. [할당 실패 시 동작과 확인 범위](../../Technical/Core/RenderCodeMap.md)를 참고한다.

- [x] **Phase 0**: `IRHI::ResourceBarriers` 및 `DirectX12RHI` 상태 추적 정리 (`8dfa320f`, 빌드·테스트 통과)
- [x] **Phase 1**: `RenderGraph` 코어 + `RenderGraphCheck` CTest 통과 (Cycle, Read-before-Write, Culling, Barrier Plan — 2026-12-04 사용자 빌드·통과 확인)
- [x] **Phase 2**: `RenderPipelineGraphAdapter` (`8dfa320f`) + `DeferredProfilePasses` 런타임 위상 정렬 통합·`Resize` 재컴파일·`RenderGraphViewerPanel` 라이브 스냅샷 연동 및 Game View Image Parity 확인 (2026-12-05 사용자 확인)
- [x] **Phase 3**: `RGTransientResourcePool` 슬롯 풀링·VRAM 바이트 절감 계측 + `RGGpuTransientPool` 구현·`RenderGraphCheck` 통과 및 뷰어 추정 VRAM 표시 확인 (2026-12-05 사용자 확인)
- [x] **Phase 4**: `Render Graph Viewer` 에디터 패널 연동 (`RenderGraphViewerPanel` + `Editor.RenderGraphViewer.csv`, 2026-12-05 사용자 빌드·실행 확인)

---

## 5. 참고: 현재 미결 확인 항목 (Phase 2 착수 전 코드 대조 필요)

1. `DeferredSceneRenderer`의 Temporal History(TAA, MotionHistory, SSAO/SSR 히스토리)가 뷰별로 어떻게 소유·리사이즈되는지 최신 Plan E 머지 후 재확인.
2. `Renderer::Render()` 내부의 `DispatchGpuParticleUpdates()` 및 GPU-Driven 컬링 Compute 디스패치를 Render Graph의 독립 Compute 패스로 승격할지, Phase 2에서는 기존 `CustomCommand` 래핑으로 유지할지 결정.
3. `RenderPass::m_RenderTargets`와 `RenderTargetManager`의 기존 참조부(예: Picking, Debug Overlay, ImGui 텍스처 바인딩)를 `Imported` 핸들로 안전하게 브리지하는 범위 확정.

---

## 6. 후속 디버그 시각화 후보 (필요 시 선택 구현)

> 기존 `SceneViewportPanel`에 렌더타겟 선택기와 RGBA 채널뷰가 이미 구현되어 있으므로, G-Buffer 단순 표시·채널 분리는 별도 뷰 모드로 중복 추가하지 않는다. 아래 항목은 렌더타겟 자체에 기록되지 않는 런타임·성능·경계 정보로, 실제 튜닝 요구가 생길 때 선택적으로 도입한다.

1. **메시 LOD 색상 시각화 (`LOD Coloration`)**: 현재 카메라 거리별 활성 LOD 단계(LOD0~3)를 색상으로 표시해 `screenCoverageThresholds` 및 원거리 고폴리곤 병목 점검.
2. **방향광 그림자 캐스케이드 시각화 (`Shadow Cascade View`)**: 픽셀별 샘플링 중인 CSM 캐스케이드(0~3)를 반투명 틴트로 표시해 분할 거리·경계선·바이어스 튜닝.
3. **와이어프레임 / 오버드로우 (`Wireframe` / `Overdraw`)**: 지형·자동 LOD·스캔 메시 삼각형 밀도 및 반투명 파티클·식생 픽셀 중복 그리기 열지도 확인.
4. **바운딩 볼륨 시각화 (`Bounds`)**: 메시·광원·Fog/Rain/GI 볼륨의 AABB/Sphere 와이어 표시로 프러스텀 컬링 오류 점검.
5. **밉맵/텍셀 밀도 시각화 (`Mipmap / Texel Density`)**: 픽셀별 샘플링 Mip 레벨 색상 표시로 4K/8K 텍스처 VRAM 낭비 및 텍셀 부족 구간 점검.
6. **`RenderGraphViewerPanel` 타이밍 스무딩**: 패스별 실시간 CPU/GPU 타이밍의 매 프레임 깜빡임을 줄이기 위한 지수 이동 평균(EMA) 및 표시 갱신 주기(예: 0.25초) 조절.
