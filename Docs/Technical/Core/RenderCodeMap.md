# 렌더 패스와 GPU 자원 코드 지도

## 2026-12-23 최신 렌더 진단 경로

`46e69d63`에서 Renderer/RendererPasses의 생성 Shadow output 추적, DeferredSceneLighting 소비 경로 및 Lighting shader 진단을 보강했다. DX12의 SerializeFrame은 EndFrame에서 제출·Present 뒤 신호한 펜스를 기다리는 진단 경로다. 이를 Render Graph 전면 이전/수명 오류 해결로 해석하지 않는다. `b75a19b5`의 물 패스 변경은 [통합 물 계획](../../Plans/Rendering/UnifiedWaterLiquidPipelinePlan.md), 재현·모드 표는 [RenderingFlickerDiagnostics](../../Testing/RenderingFlickerDiagnostics.md).

화면에 특정 패스가 빠졌다면 **프로필의 패스 이름 → 등록된 패스 ID → 출력 타깃 이름 → 실제 텍스처** 순서로 추적한다. 프레임 진입과 종료 순서는 [Runtime 코드 지도](RuntimeCodeMap.md)에서 이어진다.

## 화면 크기가 달라졌을 때

[Game View](../../../Editor/Source/ImGui/ViewportPanel/Private/GameViewportPanel.cpp)와 [Client](../../../Client/Source/ClientRenderPipeline.cpp)는 프로필이 지정됐을 때 `DeferredProfilePasses`를 공유한다. 프로필 경로가 비면 Game View는 기존 뷰포트 파이프라인을, Client는 Forward 패스를 선택한다.

1. [RenderPipelineProfile](../../../Engine/Source/Render/Pipeline/Public/RenderPipelineProfile.h)의 `InternalWidth`와 `InternalHeight`가 모두 0이면 `ResolveSceneSize`는 출력 크기를 사용한다. 둘 다 양수면 해당 크기를 유지한다. 한쪽만 0이면 프로필 검증에서 거부한다.
2. `DeferredProfilePasses::Initialize`와 `Resize`는 이 크기로 그래프와 장면 타깃을 구성한다. 그림자처럼 고정 해상도를 지정한 타깃은 별도로 처리한다. Client의 후처리도 같은 계산을 쓴다.
3. Client의 UI와 화면 출력 순서는 `ClientRenderPipeline::Initialize`에서 확인한다. 내부 해상도를 지정하면 화면 출력 후 UI를 합성한다. 지정하지 않으면 장면에 UI를 합성한 뒤 출력한다. `Submit`은 제출 시점의 크기를 값으로 캡처한다.

## 패스 하나를 따라가기

1. [DeferredProfilePasses::Initialize](../../../Engine/Source/Render/Pipeline/Private/DeferredProfilePasses.cpp)는 프로필, RHI, 매니저, 뷰 크기를 검사한다. [BuildRenderGraphFromProfile](../../../Engine/Source/Render/RenderGraph/Private/RenderPipelineGraphAdapter.cpp)로 논리 그래프를 만들고 [RenderGraph::Compile](../../../Engine/Source/Render/RenderGraph/Private/RenderGraph.cpp)로 실행 순서와 자원 접근 계획을 구한다.
2. 프로필은 그래프의 `ExecutionIndex`에 100을 더해 패스 우선순위를 정한다. 실행 인덱스가 없거나 음수이면 프로필 순번을 쓴다. [RenderPassManager::RegisterRenderPass](../../../Engine/Source/Render/RenderPass/Private/RenderPassManager.cpp)는 생성한 패스를 보관하고 우선순위, 같은 우선순위에서는 ID 오름차순으로 정렬한다. 프로필의 `m_PassIdToGraphId`로 등록 ID에서 그래프 패스 이름을 찾는다.
3. [Renderer::BeginFrame](../../../Engine/Source/Render/Private/Renderer.cpp)은 패스 매니저 포인터를 빌려 쓴다. `Renderer::Render`는 `BeginRenderGraphFrame`을 호출한 뒤 `GetAllRenderPasses()`로 받은 목록을 순회한다. 이 경로에서 실제 그리기 순서를 확인할 곳은 렌더러의 패스 루프다.
4. 그래프 실행을 켰다면 `ExecuteLatestPassPreBarriers → ExecutePassPreBarriers`에서 패스 이름과 논리 텍스처 인덱스를 확인한다. `m_LogicalTextureTargets`의 타깃 이름으로 [RenderTargetManager](../../../Engine/Source/Render/RenderTarget/Private/RenderTargetManager.cpp)를 조회해 실제 텍스처를 찾는다. 이름이 비었거나 타깃·텍스처가 없으면 해당 배리어를 건너뛴다.

### 버전 오류나 예상 밖의 패스 실행 순서 추적

[RGPassBuilder](../../../Engine/Source/Render/RenderGraph/Public/RenderGraphBuilder.h)의 `Read`, `Write`, `ReadWrite`는 [RenderGraph::RegisterAccess](../../../Engine/Source/Render/RenderGraph/Private/RenderGraph.cpp)에서 접근을 등록한다. 텍스처와 버퍼는 인덱스가 같아도 별도 자원이다.

| 증상 | 확인할 곳 |
| --- | --- |
| 최초 읽기 실패 | 외부에서 가져온 자원은 버전 0을 읽을 수 있다. 그래프가 만든 임시 자원은 먼저 `Write`해야 한다. `ReadWrite`도 기존 값을 읽는다. |
| 이전 버전 또는 미래 버전 오류 | `Write`와 `ReadWrite`의 반환 핸들을 다음 패스에 전달한다. 쓰기마다 버전이 1 증가한다. 65,535에서 추가 쓰기를 시도하면 등록을 거부한다. `Compile`은 설정 중 발생한 첫 오류를 반환한다. |
| 읽기 전용 패스가 제거되지 않음 | 버전 `v`를 읽은 패스는 같은 자원의 `v + 1`을 만드는 패스보다 먼저 실행돼야 한다. 후자가 출력 등에 필요하면 이전 값을 읽은 패스도 유지된다. |

예를 들어 외부 버퍼를 A와 B가 읽고 C가 `ReadWrite`하면 `VersionProducerPass[1]`에 C가 기록된다. `Compile`은 A와 B의 접근에서 이 표를 조회해 A → C, B → C를 연결한다. C 자신으로 향하는 연결과 중복 연결은 `addEdge`가 무시한다. 이후 버전 1을 읽기만 하는 D는 다른 의존성이나 `NeverCull`이 없으면 제거된다.

### DeferredSceneRenderer의 패스 구현 찾기

| 확인할 내용 | 시작 위치 |
| --- | --- |
| 제출 순서와 대기·구름 | [DeferredSceneRenderer.cpp](../../../Engine/Source/Render/Pipeline/Private/DeferredSceneRenderer.cpp)의 `Submit`에서 시작한다. 공통 셰이더·타깃 확보와 해제도 이 파일이 맡는다. |
| 조명 패스와 광원 선택 | [DeferredSceneLighting.cpp](../../../Engine/Source/Render/Pipeline/Private/DeferredSceneLighting.cpp)의 `SubmitLightingPass`와 `CollectViewShadowLights`에서 메인 뷰와 프리뷰를 구분한다. 안개·수면 입력과 공용 슬롯은 [DeferredSceneInputs.h](../../../Engine/Source/Render/Pipeline/Private/DeferredSceneInputs.h)에 선언한다. |
| Probe GI, AO, 반사와 그림자 마스크 | [DeferredSceneRaytracing.cpp](../../../Engine/Source/Render/Pipeline/Private/DeferredSceneRaytracing.cpp)에서 각 연산의 입력·이력·출력을 확인한다. 레이 트레이싱이 불가능할 때 화면 공간 AO를 선택하는 경로도 `DispatchAmbientOcclusion`에 있다. |
| 데칼, 순서 독립 투명도, 반투명 그림자와 깊이 | [DeferredSceneSurfaces.cpp](../../../Engine/Source/Render/Pipeline/Private/DeferredSceneSurfaces.cpp)에서 포워드 데칼과 반투명 깊이가 공유하는 정점 셰이더와 배치 한도를 함께 확인한다. |
| 왜곡, 피부 산란, 모션 벡터, TAA와 업스케일링 | [DeferredScenePostProcess.cpp](../../../Engine/Source/Render/Pipeline/Private/DeferredScenePostProcess.cpp)의 `PrepareTemporalAA`에서 이력과 지터를 추적한다. 상수 버퍼를 변경할 때는 같은 파일의 크기·오프셋 검사와 temporalAAPS.hlsl을 대조한다. |

## 제출한 명령이 그려지지 않을 때

[Renderer.cpp](../../../Engine/Source/Render/Private/Renderer.cpp)에서 문제가 생긴 패스 ID 하나를 골라 아래 순서로 확인한다. 다음 파일은 모두 같은 Renderer 클래스의 구현이며 상태는 기존 인스턴스가 소유한다.

| 파일 | 담당 동작 |
| --- | --- |
| [RendererQueues.cpp](../../../Engine/Source/Render/Private/RendererQueues.cpp) | 카메라 등록, 명령 제출과 제거, GPU 입자 갱신 |
| [RendererPasses.cpp](../../../Engine/Source/Render/Private/RendererPasses.cpp) | 뷰포트 작업 생성, 패스 실행 조건, 그림자와 색상 패스 실행 |
| [RendererMeshes.cpp](../../../Engine/Source/Render/Private/RendererMeshes.cpp) | SortPassCommands, 정적·스키닝 메시, 식생 및 GPU 배치 |
| [RendererDraws.cpp](../../../Engine/Source/Render/Private/RendererDraws.cpp) | 스프라이트, 입자, 동적 기하와 UI 그리기 |
| [RendererMotion.cpp](../../../Engine/Source/Render/Private/RendererMotion.cpp) | 이전 프레임 기록과 모션 벡터 |
| [RendererPipeline.cpp](../../../Engine/Source/Render/Private/RendererPipeline.cpp) | 파이프라인 설정, 기본 셰이더 선택과 굴절용 색상 복사 |

1. **카메라 등록** — `BuildViewportJobs`는 등록 순서대로 같은 패스의 작업을 모은다. 같은 패스에 카메라가 둘이면 두 번 그린다. 패스별 첫 유효 카메라를 수집하는 `CollectGeometryViewportCameras`와 구분한다.
2. **실행 조건** — 비활성 패스는 `ClearDisabledPass`에서 초기화 여부만 판단한다. 활성 패스는 `ShouldExecutePass`에서 그림자 광원과 선행 패스 조건을 확인한다. 선행 패스에는 드로우가 필요하다. 현재 패스는 커스텀 명령이나 바인딩된 델리게이트만 있어도 실행할 수 있다. 실행할 명령이 없으면 뷰 작업과 Clear 요청이 모두 있을 때만 실행하며 빈 Distortion은 건너뛴다.
3. **정렬** — `SortPassCommands`는 패스당 한 번 실행한다. Geometry의 FrontToBack 스프라이트는 레이어와 레이어 내 순서가 큰 것부터 그린다. BackToFront 정적 메시는 `RenderColorJob`에서 카메라별로 먼 것부터 정렬한다. 거리는 경계 상자 중심을 쓰고 경계가 없으면 월드 행렬의 이동값을 쓴다. 동률이면 같은 큐의 직전 순서를 유지한다.
4. **실행 횟수** — `RenderPassJobs`는 등록된 작업이 없으면 기본 작업 하나를 받는다. 작업마다 필요한 복사와 밉 생성 → 배리어 → 패스 시작 → 그림자 또는 색상 그리기 → 커스텀 명령 → 패스 종료 순으로 진행한다. Geometry는 종료 후 피킹 패스를 표시한다. 모든 작업이 성공하면 패스 델리게이트를 한 번 호출한다.
5. **정리** — `ClearFrameQueues`는 다음 프레임을 위해 패스별 큐의 키를 남기고 내용을 비운다. 패스를 제거할 때는 `ForgetRenderPass`가 큐 항목과 카메라 등록, 델리게이트까지 지운다.

[MeshInstancingCheck](../../../Engine/examples/MeshInstancingCheck.cpp)의 `CheckRenderQueueOrder`는 [실제 정렬 함수](../../../Engine/Source/Render/Private/RenderQueueOrder.h)를 호출한다. 카메라 X 좌표를 0 → 6 → 0으로 바꿔 동률 처리까지 검사한다. 패스 실행 횟수와 화면 합성은 이 검사 범위 밖이다.

## 조명 입력과 배리어 대상이 다를 때

- [Editor 기본 경로](../../../Editor/Source/ImGui/ViewportPanel/Private/ViewportDeferredPipeline.cpp)의 `CreateRenderTargets`에서 조명 입력 0~5는 Diffuse, Normal, PBR, Emission, Position, ShadingData 순이다. 마지막 슬롯은 ShadowDepth다. 생성 순서와 슬롯 순서는 다르다.
- 프로필 경로에서 `BuildLogicalTextureTargets`는 논리 인덱스를 유지한다. 연결이 없으면 이름을 비워 두고 여러 타깃을 묶은 GBuffer는 첫 이름을 배리어에 사용한다. Client의 `Submit`에서 조명과 후처리에 전달하는 전체 입력은 `GetLightingInputs`로 확인한다.

## 누가 생성하고 해제하는가

| 대상 | 생성과 해제 경계 |
| --- | --- |
| RHI | `Renderer::Initialize`에서 백엔드를 생성한다. Runtime은 타깃과 패스 매니저를 먼저 해제한다. `Renderer::Free`는 자체 GPU 자원을 정리하고 마지막에 RHI 참조를 놓는다. |
| 등록한 패스와 타깃 | `DeferredProfilePasses::Free`는 각 매니저가 살아 있으면 등록한 패스를 역순으로 제거한 뒤 타깃도 역순으로 제거한다. `RemoveRenderPass`는 Renderer가 있으면 `ForgetRenderPass`로 큐·카메라·델리게이트를 정리한 뒤 패스 참조를 놓는다. |
| 이름이 있는 타깃의 텍스처 | [RenderTarget](../../../Engine/Source/Render/RenderTarget/Private/RenderTarget.cpp)이 RHI로 텍스처를 만들고 `Free`에서 해제한다. `Resize`는 새 텍스처 생성에 성공한 뒤 교체한다. 크기 변경 전의 포인터를 계속 쓰지 말고 타깃에서 다시 조회한다. |
| 임시 텍스처 | `SyncTransientPool`이 [할당 계획](../../../Engine/Source/Render/RenderGraph/Private/RGTransientResourcePool.cpp)을 [RGGpuTransientPool](../../../Engine/Source/Render/RenderGraph/Private/RGGpuTransientPool.cpp)에 전달한다. 같은 설명의 미사용 텍스처를 재사용하거나 새로 만든다. `TrimUnused(3)`은 마지막 사용 후 프레임 차이가 3을 초과한 미사용 항목을 해제하고, 프로필 정리 시 `ReleaseAll`로 비운다. |

## 임시 텍스처 할당에 실패했을 때

1. `DeferredProfilePasses::CompileRenderGraph`는 초기화와 크기 변경 때 그래프를 만들고 컴파일한다. 성공한 그래프의 할당 계획을 뷰별로 보관한다. 크기 변경 중 그래프 생성이나 컴파일에 실패하면 `Resize`는 실패를 반환한다. 그 전에 변경한 타깃 크기를 되돌리지는 않는다.
2. 프레임 시작 시 `SyncTransientPool`이 저장한 계획으로 텍스처를 요청한다. `AcquireForPlan`은 재사용하거나 새로 만든 텍스처를 임시로 예약한다. 모든 슬롯을 확보해야 논리 인덱스로 조회할 수 있다.
3. 생성기가 null을 반환하면 현재 시도의 예약과 조회 표만 비운다. 같은 프레임에서 이미 확보한 텍스처는 재사용 대상에서 제외한다. 이번에 새로 만든 텍스처는 캐시에 남아 재시도에 쓸 수 있다. 예약 실패는 기존 캐시 항목의 마지막 사용 시각을 갱신하지 않는다.
4. 해당 뷰에 경고를 기록하고 [Render Graph Viewer](../../../Editor/Source/ImGui/RenderGraphViewerPanel/Private/RenderGraphViewerPanel.cpp)에 표시한다. 연속 실패 동안 같은 로그를 반복하지 않는다. 다음 프레임의 할당이 성공하면 경고가 사라진다. 그래프 실행을 끄면 풀과 경고 상태를 초기화한다.

뷰어의 GPU 풀 수치는 캐시 항목 수다. 배리어 수치는 모든 뷰에서 직전 프레임에 RHI가 성공으로 반환한 배치의 요청 수다. DirectX 12는 상태가 이미 같은 전환을 생략할 수 있어 실제 그래픽 API의 명령 수와 다를 수 있다.

## 검증 범위

- `RenderGraphCheck`의 `TestReadersBeforeOverwrite`는 위 실행 순서와 같은 인덱스의 다른 자원 분리를 확인한다. `TestValidationErrors`는 잘못된 접근의 첫 오류와 버전 보존을, `TestVersionLimit`은 마지막 유효 버전과 추가 쓰기 거부를 확인한다. 실제 GPU 명령을 제출하지 않는다.

- [RenderGraphCheck](../../../Engine/examples/RenderGraphCheck.cpp)의 `TestIndependentTextureAndBufferUsage`는 같은 인덱스의 텍스처와 버퍼가 서로 다른 수명을 갖고, 제거된 패스만 쓰는 버퍼가 미사용으로 남으며, 재컴파일해도 마지막 상태 전환이 중복되지 않는지 확인한다.
- [RenderPipelineProfileCheck](../../../Engine/examples/RenderPipelineProfileCheck.cpp)는 크기 변경과 고정 해상도, 프로필 저장·재로드, 잘못된 입력을 확인한다. `CheckPassLookup`은 같은 이름의 패스에서 먼저 실행할 패스를 찾고, 두 번 제거해도 다른 패스가 남는지 검사한다. 이 검사는 Renderer를 생성하지 않아 GPU나 렌더 큐 정리까지 검증하지 않는다.
- 실환경에서는 같은 프로필·씬·카메라로 Game View와 Client를 각각 열고 창 크기를 바꾼다. 내부 해상도 설정 유무에 따라 장면 타깃과 후처리 크기, UI 합성 순서를 확인한다. 뷰를 닫고 다시 열었을 때 이전 패스가 남는지도 확인한다.

- `TestGpuPoolAcquisitionFailure`는 GPU 대신 테스트용 텍스처 생성기를 사용한다. 두 번째 슬롯 실패, 같은 프레임 재시도, 이미 확보한 슬롯 보호, 마지막 사용 후 3프레임 유지와 4프레임째 해제, 중복 해제 여부를 확인한다. `TestProfileAdapter`는 출력 크기 변경 후 내부 해상도와 고정 그림자 해상도가 각각 계획에 반영되는지 검사한다.

현재 Engine·Editor·Client의 Source에서 `GetTextureForLogicalResource`를 직접 호출하는 곳은 확인되지 않았다. 실제 패스와 배리어는 이름 기반 타깃을 계속 사용한다. 예를 들어 논리 `GBuffer`는 실제 여러 색상 타깃을 대표하므로 풀의 단일 텍스처로 대체할 수 없다. 실제 GPU 메모리 절감 여부는 같은 뷰와 해상도에서 풀의 할당 결과와 패스에 연결된 텍스처, GPU 메모리 사용량을 함께 측정해야 한다.
