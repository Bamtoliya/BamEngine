# GPU Driven Rendering M1 첫 단계 (2026-11-29)

[RenderingDevelopmentPlan.md](../../Plans/Rendering/RenderingDevelopmentPlan.md) M1의 "진행 방향 비교"에서 추천한 **B안(점진적 추가)의 "첫 단계 제안 범위"**를 구현한 기록이다.
CPU 제출 경로를 기준으로 남기고, 정적 메시의 Geometry 패스 하나에서만 GPU 프러스텀 컬링과 간접 그리기를 선택 옵션으로 추가했다.

**검증 상태 요약:** 코드는 정적으로만 확인했다. 빌드·셰이더 컴파일·실행·D3D12 디버그 레이어 검증은 하지 않았다(AGENTS.md 2절). 아래 "사용자가 실행할 검증"을 모두 통과하기 전에는 동작을 확인했다고 볼 수 없다.

## 범위

| 포함 | 이번 단계에서 하지 않은 것 (이후 단계) |
| --- | --- |
| DX12 `ExecuteIndirect`(DrawIndexed), 간접 인자 버퍼 상태 전환, 능력 플래그 정정 | Hi-Z·오클루전 컬링, 이전 프레임 깊이 |
| 정적 메시 GPU 프러스텀 컬링 Compute, CPU 결과 비교(로그·지표) | GPU LOD 선택(LOD는 CPU가 고른 뒤 배치로 묶음) |
| Geometry 패스만 간접 그리기 옵션(기본 꺼짐) | 그림자 뷰·모션 벡터·TLAS·피킹의 GPU 경로 |
| SDL GPU는 `NotImplemented` 유지 | Bindless 재질, GPU 장면 버퍼 상주, 지형·VFX·스킨드 |

그림자·모션 벡터·피킹·TLAS는 기존 CPU 목록(`m_StaticDrawCommands`)을 그대로 쓴다. 옵션이 꺼져 있으면 `Renderer::RenderMeshes`가 이전과 같은 코드로 실행된다(호출부의 분기 한 줄만 추가).

## 단계별 변경

### 1단계. RHI 간접 그리기 API (DX12 전용)

| 파일 | 변경 |
| --- | --- |
| `RHI/Public/RHI.h` | `DrawIndexedInstancedIndirect(argumentBuffer, argumentOffset, drawCount)`, `TransitionBufferToIndirectArgument(buffer)`, `CopyBufferToReadback(source, readback, size)`, 인자 간격 상수 `INDIRECT_DRAW_INDEXED_ARGUMENT_STRIDE`(20). 기본 구현은 `NotImplemented`라 `SDLGPURHI`는 수정하지 않았다 |
| `DirectX12RHI.cpp/.h` | `D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED` 명령 서명 하나를 초기화 때 만든다. `ExecuteIndirect`는 `DrawIndexedInstanced`와 같은 정점·인덱스·리소스 준비 뒤 호출한다. 서명 생성에 실패하면 `SupportsIndirectDraw`가 `false`다(이전에는 항상 `true`였다) |
| `DirectX12RHI.cpp` `TransitionBufferToIndirectArgument` | 루트 UAV로 쓴 `IndirectArgs` 버퍼를 `UNORDERED_ACCESS` → `INDIRECT_ARGUMENT | COPY_SOURCE`로 바꾼다. `TransitionStorageBufferToShaderRead`와 같이 프레임당 기록 여부를 `m_BuffersTransitionedThisFrame`로 추적한다 |
| `DirectX12Buffer.cpp` | `ERHIBufferType::IndirectArgs`를 `Storage`처럼 UAV 가능한 기본 힙 버퍼로 만든다(전에는 열거값만 있고 업로드 힙으로 만들어졌다). `Readback` 버퍼는 영구 매핑한다 |

### 2단계. GPU 프러스텀 컬링 Compute와 CPU 비교

| 파일 | 변경 |
| --- | --- |
| `Resources/Shader/hlsl/gpuDriven.hlsli`, `gpuDrivenArgsInitCS.hlsl`, `gpuDrivenFrustumCullCS.hlsl` | 인자 초기화 Compute와 컬링 Compute. 판정은 `FrustumCuller::TestBoundingBox`와 같은 positive-vertex 식이다. 바인딩은 [BINDING_LAYOUT.md](../../Shader/BINDING_LAYOUT.md) "GPU 드리븐 지오메트리 바인딩" |
| `Render/GpuDriven/Public·Private/GpuDrivenGeometry` | 정렬된 Geometry 명령에서 후보와 배치(메시·재질·mirrored 연속 구간)를 모으고, 후보 버퍼를 올려 `Dispatch`(인자 초기화) → UAV 배리어 → `Dispatch`(컬링) → 상태 전환 → 인자 복사를 기록한다. 실행(카메라 뷰)마다 버퍼 한 벌을 쓴다 |
| 비교 | 후보를 모을 때 CPU도 같은 프러스텀으로 배치별 가시 수를 센다. GPU 인자(`InstanceCount`)는 읽기 버퍼로 복사해 **같은 프레임 슬롯을 다시 기록할 때** 비교한다(펜스 대기 뒤). 결과는 `GpuDrivenStats`와 불일치 시 `ENGINE_LOG_WARN`(처음 16회)으로만 남는다 |
| `Engine/Resources/Config/Startup/02_Shaders.json`, `DeferredProfileShaders.cpp` | 두 셰이더 등록 |

### 3단계. Geometry 패스 간접 그리기 옵션 (기본 꺼짐)

| 파일 | 변경 |
| --- | --- |
| `Renderer.h/.cpp` | `SetGpuDrivenGeometryEnabled/IsGpuDrivenGeometryEnabled`(기본 `false`), `RenderMeshesGpuDriven`. Geometry 패스에 카메라가 있고 옵션이 켜진 경우에만 호출한다. 컬링에 실패하면 아무 드로우도 기록하기 전에 `RenderMeshes`(CPU 기준 경로)로 전체를 그린다 |
| 그리기 | 배치마다 `RenderMeshes`의 `flushBatch`와 같은 파이프라인·재질·메시 바인딩 뒤 `BindInstanceBuffer(visible, firstCandidate * 96)`와 `DrawIndexedInstancedIndirect(args, batch * 20)`. `gbufferVS`는 바뀌지 않는다 |
| 제외 | 지형(`heightfield`)과 인덱스 버퍼가 없는 메시는 `leftover`로 남겨 CPU 경로(`RenderMeshes`)로 이어서 그린다. 경계가 없는 명령은 CPU 경로처럼 항상 보이게 한다 |
| 에디터 | `RenderMetricsWidget`(Metrics 패널 렌더링 상세)에 체크박스와 후보·배치 수, CPU/GPU 가시 수, 비교·불일치 횟수 표시. 로캘은 `Editor.Metrics.csv`의 `Metrics,GpuDriven*` 행(JSON은 변환 도구가 생성). 옵션은 아래 "설정 저장" 절대로 `EditorPreferences`에 저장된다 |

## 알려진 한계와 위험

- **드로우 수는 줄지 않는다.** 배치는 CPU와 같은 (메시, 재질, mirrored) 구간이고 보이지 않는 배치도 `InstanceCount = 0`인 간접 드로우를 낸다. 이번 단계에서 줄어드는 것은 CPU 인스턴스 복사(링 버퍼)와 프러스텀 판정이 아니라 GPU로 옮긴 판정뿐이며, 후보 수집 때 CPU 판정을 비교용으로 다시 계산하므로 **CPU 비용은 오히려 늘어난다**. 이 단계는 정확성과 구조 검증이 목적이다.
- **인스턴스 순서 비결정.** 보이는 인스턴스는 `InterlockedAdd` 순서로 쌓여 프레임마다 순서가 달라질 수 있다. 불투명 G-Buffer는 깊이 테스트로 순서에 무관하지만 동일 깊이 z-fighting 물체는 프레임마다 바뀔 수 있다.
- **경계 근처 불일치.** GPU와 CPU의 부동소수점 연산 순서가 달라 프러스텀 경계에 정확히 걸친 물체는 한쪽만 보일 수 있다. 일치 기준은 아래 "합격 기준" 참고.
- **버퍼 상태 가정.** 쓴 버퍼가 읽기 상태로 끝나 다음 프레임 시작에 COMMON으로 감쇠한다는 기존 `TransitionStorageBufferToShaderRead`와 같은 가정을 쓴다. 정적으로만 확인했으며 디버그 레이어에서 확인이 필요하다.
- **패스 중간 Compute.** Geometry 패스 안에서 컴퓨트 파이프라인으로 바꿨다가 그래픽스 파이프라인으로 되돌린다. 패스 상수·텍스처·뷰포트가 유지되는지(`SetGraphicsRootSignature` 재설정 뒤) 실행으로 확인해야 한다. 조명 패스의 타일 컬링이 같은 방식이다.
- **스토리지 슬롯 대여.** `t6`·`t9`(`BindStorageBuffer` slot 0·2)를 이 Compute 안에서만 쓰고 끝나면 비운다. 조명 패스가 다시 묶는다고 확인했다(`DeferredSceneRenderer.cpp`의 `BindStorageBuffer` 호출).
- 후보 상한은 262,144개다. 넘으면 그 뷰는 CPU 경로로 그린다.
- **비교의 지연.** GPU 가시 수는 프레임 슬롯 수만큼(스왑체인 버퍼 수) 늦게 비교한다. 카메라를 크게 움직이는 순간에는 CPU 수와 한 실행 어긋난 값을 비교하지 않는다(같은 실행의 CPU 값을 보관해 비교한다).

## 정적으로만 확인한 항목 (미검증)

- 모든 C++·HLSL 코드는 읽고 대조만 했고 컴파일하지 않았다. 특히 `cs_6_0`·SPIR-V 컴파일, 헤더 포함 경로, 새 `GpuDriven/Public` 폴더의 CMake 자동 포함은 빌드로 확인해야 한다.
- `t6`/`t9` 원시·구조 버퍼 SRV 생성 경로와 간접 인자 오프셋 정렬은 `DirectX12RHI::ApplyShaderResources` 코드 읽기로만 확인했다.
- 로캘: `Editor.Metrics.csv`만 수정했다. JSON 재생성과 `AuditLocalization` 결과는 확인하지 않았다.
- SDL GPU: 변경 없음. 옵션을 켜도 `SupportsIndirectDraw`가 거짓이므로 CPU 경로를 쓴다는 것은 코드상 추정이다.

## 사용자가 실행할 검증

AGENTS.md 2절에 따라 빌드와 실행은 AI가 하지 않았다. PowerShell에서 다음을 실행한다.

```powershell
# 1) 로캘 JSON 재생성 + 에디터 빌드 (새 CSV 행과 셰이더 컴파일 포함)
cmake --build --preset x64-ninja-debug --target GenerateLocalization Editor

# 2) 헤드리스 검증(로캘 감사 포함). 기존 목록에서 회귀가 없어야 한다
ctest --test-dir out/build/x64-ninja-debug -C Debug --output-on-failure -R "LocalizationAuditUtility"
```

빌드 로그에서 `gpuDrivenArgsInitCS`·`gpuDrivenFrustumCullCS`의 DXIL·SPIR-V 생성 오류가 없어야 한다. D3D12 디버그 레이어를 켠 에디터에서 다음을 순서대로 확인한다.

1. **옵션 꺼짐 회귀(기본 상태)**: 에디터 실행 직후 Metrics 패널 렌더링 상세의 "GPU 드리븐 Geometry 패스"가 꺼져 있다. 변경 전 커밋과 같은 씬 화면·드로우 수·피킹·그림자·TAA가 같고 디버그 레이어 경고가 새로 생기지 않는다.
2. **CPU/GPU 가시 수 일치**: 체크박스를 켠다. 정적 메시가 많은 씬(수백 개 이상)에서 "보이는 수 CPU a / GPU b"가 같고 불일치 횟수가 0 또는 로그에 첫 불일치 배치가 남지 않는다. 카메라를 천천히 이동·회전하며 반복한다.
3. **갑작스러운 카메라 이동**: 켠 상태에서 카메라를 한 프레임에 크게 순간이동(포커스 단축키, 다른 뷰포트로 전환, 씬 로드 직후)한다. 화면에서 물체가 한 프레임이라도 사라지거나 깜빡이면 실패다(컬링은 같은 프레임의 카메라로 하므로 지연이 없어야 한다).
4. **화면 동일성**: 켠 상태와 끈 상태의 같은 카메라 스크린샷을 비교한다. 같은 물체가 보여야 하며 피킹(클릭 선택)·그림자·모션 벡터(TAA)·데칼·DXR 그림자가 같이 동작한다.
5. **다중 뷰포트·PIE**: 뷰포트 둘 이상(씬 뷰 + 게임 뷰)에서 켜고 껐다 반복한다. 뷰마다 실행 버퍼를 따로 쓰므로 한 뷰의 결과가 다른 뷰에 섞이면 실패다.
6. **디버그 레이어**: 켠 상태 수 분 동안 `D3D12 ERROR`(리소스 상태 불일치, UAV/INDIRECT_ARGUMENT 상태, 루트 서명 바인딩 누락)가 없어야 한다.
7. **빈·경계 케이스**: 정적 메시가 0개인 씬, 지형만 있는 씬, 후보가 1024개를 넘는 씬에서 켜고 끈다(버퍼 재생성 경로).

### 합격 기준

- 옵션 꺼짐: 변경 전 대비 렌더 결과·지표 회귀 없음, 새 디버그 레이어 경고 없음.
- 옵션 켜짐: 같은 실행의 CPU 가시 수와 GPU 가시 수가 같다(경계에 걸린 물체의 1~2개 차이가 반복적으로 보이면 판정 식을 수정할지 결정한다). 순간 이동에서 누락 없음. 디버그 레이어 오류 없음.
- 두 경우 모두 지표만으로 성능 이득을 주장하지 않는다. 가림이 많은/적은 씬의 총비용 비교는 이후 단계(Hi-Z)의 완료 기준이다.

## 설정 저장과 사용자 확인 결과 (2026-11-29)

- 옵션 값은 `EditorPreferences::GpuDrivenGeometry`(기본 false)에 저장된다. 메트릭 패널 체크박스는 `EditorSettingsService::SetEditorGpuDrivenGeometry`를 호출하고, `ApplyPreferences`가 `Renderer::SetGpuDrivenGeometryEnabled`로 반영한다. 에디터 시작 시 `RestoreEditorState`가 같은 경로로 복원한다. 정적 확인만 했고 재시작 후 유지 여부는 미검증이다.
- 사용자 실행 확인(보고 기준, 수치 기록 없음): CPU/GPU 가시 개수 일치, 갑작스러운 카메라 이동에서 누락 없음, D3D12 디버그 레이어 오류 없음. 옵션 끈 상태의 회귀와 비용 비교는 보고되지 않았다.

## 성능 기록 기능 (메트릭 패널)

옵션 켬/끔, 씬 간 성능 비교를 반복할 수 있도록 메트릭 패널 상단에 프레임 기록 기능을 추가했다. 정적 확인만 했고 빌드·실행은 하지 않았다.

- 사용: 메트릭 패널의 "기록 프레임 수"와 "라벨"(예: `gpu_on_occluded`)을 정하고 "프레임 기록 시작"을 누른다. 목표 프레임을 모으면 자동 저장되며, 도중에 "중지 후 저장"으로 끝낼 수도 있다.
- 저장: `<프로젝트 루트>/Saved/PerfCaptures/<라벨>_<날짜_시각>.csv` (`.gitignore`에 추가함).
- 열: 프레임 번호, 프레임 시간, 총 CPU·GPU 시간, 드로우 수, 정점·인덱스 수, VRAM, 디스크립터, GPU 드리븐 통계(후보·배치·CPU/GPU 가시 수·비교·불일치), 패스별 CPU·GPU 시간. 파일 머리에 라벨·어댑터·빌드·시작 시점의 옵션 상태를, 끝에 평균·p95·최댓값 요약을 `#` 주석으로 남긴다.
- 한계: 값은 패널이 쓰는 RHI의 "마지막 프레임" 통계를 에디터 프레임당 한 번 읽은 것이다. 뷰포트가 여러 개면 마지막으로 그린 뷰의 값이 기록되므로 비교할 때는 같은 뷰포트 구성을 쓴다. 패널이 숨겨져 `Update`가 호출되지 않는 동안, 또는 패널이 일시정지인 동안에는 기록이 진행되지 않는다. 같은 렌더 결과가 두 번 읽히는 프레임(중복 행)을 걸러내지 않는다.

### 큰 비교 씬 (2026-11-29)

- `Tools/Scripts/generate_gpu_driven_stress_scenes.py [오브젝트 수]`(기본 5000)가 `Assets/Scenes/`에 두 씬을 만든다. `Assets/`는 `.gitignore` 대상이라 씬은 커밋되지 않고, 스크립트로 다시 만든다(시드 고정).
  - `GpuDrivenStress_Dense`: 건물 격자(폭 4, 간격 6)와 작은 오브젝트. 카메라는 거리 높이(y 1.7)에서 거리 방향을 본다. 가림이 많은 쪽이다.
  - `GpuDrivenStress_Open`: 같은 개수의 낮은 오브젝트를 넓은 평지에 흩뿌리고 높은 곳(y 60)에서 내려다본다. 가림이 거의 없는 쪽이다.
- 메시는 Cube·Sphere·Cylinder에 `DefaultMaterial` 하나라 배치(메시×재질)는 몇 개뿐이다. 그림자는 모두 껐다(Geometry 패스만 보려는 용도).
- 카메라 방향(pitch 부호), 로드 시간, 실제 가림 정도는 에디터에서 열어 확인하지 않았다. Open 씬이 아래를 보지 않으면 카메라 X 회전 부호를 바꾼다.
- 기록 도구는 드로우 호출이 0인 프레임(UI 오버레이 뷰)을 기록하지 않도록 고쳤다. 앞선 기록의 요약 값은 UI 행이 섞여 있어 비교에 쓰지 않는다.

## M1 1단계 측정 결과 (2026-11-29, 릴리스 빌드, RTX 4090, 에디터 Scene View)

`Saved/PerfCaptures`의 CSV 5개를 비교했다(`gpu_driven_stress_open_off/on`, `gpu_driven_dense_open_off`×2/`on`). 각 300프레임, 씬 뷰 프레임만 포함한다. 라벨이 씬을 구분하지 않아 후보 수로 짝지었다(추정): `dense_open_*` = Dense(후보 5000, 프러스텀 안 약 3885), `stress_open_*` = Open(후보 5000, 약 1612). 옵션이 꺼진 기록의 GPU 드리븐 열은 이전 실행의 낡은 값이라 쓰지 않았다(이후 도구를 고쳐 꺼진 동안은 비운다).

| 항목 (평균) | Dense 끔(2회) | Dense 켬 | Open 끔 | Open 켬 |
| --- | --- | --- | --- | --- |
| 프레임 시간 ms | 8.81 / 7.35 | 12.27 | 8.95 | 12.32 |
| 총 CPU ms | 8.04 / 6.72 | 11.65 | 8.23 | 11.71 |
| Geometry 패스 CPU ms | 0.333 / 0.206 | 0.507 | 0.496 | 0.598 |
| Geometry 패스 GPU ms | 0.754 / 0.772 | 1.430 | 0.138 | 0.284 |
| 드로우 호출 | 10 | 7 | 7 | 7 |
| 보이는 수 CPU = GPU | - | 3886 = 3886 | - | 1612 = 1612 |
| 불일치 | - | 4119회 중 0 | - | 946회 중 0 |

- **정확성:** CPU와 GPU의 가시 수가 일치하고 불일치가 0이다. 사용자가 보고한 대로 카메라 급이동 누락과 D3D12 디버그 레이어 오류는 확인되지 않았다(수치 기록 없음).
- **비용:** 켜면 총 CPU가 약 +4ms, 프레임 시간이 약 12.3ms로 늘고 Geometry 패스 GPU 시간이 약 2배다. 드로우 수는 줄지 않는다. 씬의 배치가 3개뿐이라 CPU 경로도 이미 인스턴싱으로 7~10개 드로우로 합친다.
- **원인 미확인(재측정에서 재현 안 됨):** Geometry 패스 CPU는 +0.1~0.3ms만 늘어 총 CPU +4ms를 설명하지 못했다. 아래 재측정에서는 +4ms가 나타나지 않았다.
- **병목:** 이 씬들에서 Geometry 패스는 GPU 약 0.75ms(Dense)로 LightingPass(약 2ms)보다 작다. Hi-Z가 줄일 수 있는 상한이 이 정도다. 패스별 값에 비해 `TotalGPUMs`는 고정(0.25ms)이거나 패스 합과 맞지 않아 쓰지 않았다.
- **한계:** 씬 2개, 각 1~2회, 같은 카메라. 켠 상태의 LightingPass GPU가 2배로 나온 이유는 모른다. Dense 끄기 두 번 사이에도 Geometry CPU가 0.333/0.206으로 달라 작은 차이는 신뢰하기 어렵다.

**판단: M1을 보류한다.** 1단계 옵션은 기본 꺼짐으로 두고 Hi-Z(2단계)는 진행하지 않는다. 다시 시작할 조건: 배치·드로우 수가 많은 씬(재질·메시 종류가 많은 씬)에서 Geometry 제출이 병목으로 측정될 때, 또는 비교 끄기 측정에서 GPU 경로 자체가 이득을 보일 때.

### 재측정: 비교 끄기 토글 포함 (2026-11-29, 릴리스, 각 100프레임)

파일명에 씬 이름이 들어 있다(`stress_dense_all_*`, `stress_open_all_*`). 후보 5000, 배치 3. 평균 ms.

| 항목 | Dense 끔 | Dense 켬 비교 끔 | Dense 켬 비교 켬 | Open 끔 | Open 켬 비교 끔 | Open 켬 비교 켬 |
| --- | --- | --- | --- | --- | --- | --- |
| 프레임 시간 | 10.05 | 10.20 | 10.11 | 10.13 | 10.36 | 10.31 |
| 총 CPU | 9.45 | 9.58 | 9.50 | 9.54 | 9.75 | 9.73 |
| Geometry CPU | 0.448 | 0.483 | 0.588 | 0.455 | 0.549 | 0.631 |
| Geometry GPU | 1.994 | 1.671 | 1.559 | 0.172 | 0.226 | 0.226 |
| 컬링 CPU (`GdCullCpuMs`) | - | 0.237 | 0.335 | - | 0.233 | 0.306 |
| Geometry 호출 전체 CPU (`GdTotalCpuMs`) | - | 0.259 | 0.356 | - | 0.255 | 0.327 |
| 드로우 호출 | 8 | 6 | 6 | 6 | 6 | 6 |

- **정확성:** 비교 켠 두 기록 모두 CPU 가시 수 = GPU 가시 수, 불일치 0이다(Dense 3807, Open 1304; 비교 횟수 150·721). 비교 끈 기록은 해당 열이 비어 있고, 끈 기록은 GPU 드리븐 열이 모두 비어 있어 기록 도구 수정이 의도대로 동작한다.
- **+4ms 재현 안 됨:** 켬이 끔보다 총 CPU가 0.05~0.2ms 높을 뿐이다. 이전 기록은 프레임 시간(8~9ms)이 이번(10ms)과 달라 측정 환경이 달랐던 것으로 추정하며 확정하지 못했다.
- **비교 비용:** 비교를 켜면 컬링 CPU가 약 0.07~0.10ms, Geometry CPU가 약 0.08~0.10ms 늘고, 총 CPU 차이는 0.05ms 이하(100프레임 노이즈 범위)다.
- **GPU 경로의 이득 없음:** Open은 Geometry GPU 0.17→0.23ms, Geometry CPU 0.45→0.55ms로 오히려 늘었다. Dense의 Geometry GPU 1.99→1.67ms는 p95가 3.3/2.9ms로 변동이 커서 이득으로 보기 어렵다. 총 CPU·프레임 시간은 두 씬 모두 켠 쪽이 약간 느리다.
- **한계:** 조건당 1회·100프레임이다. `TotalGPUMs`는 약 0.25ms로 거의 일정해 쓰지 않았다. 판단(보류)은 유지한다.

### 기록 도구 개선 (같은 날)

- 드로우가 없는 프레임(UI 뷰) 제외, 꺼진 동안 GPU 드리븐 열 비움, 열 추가(`GdEnabled`, `GdCompare`, `GdCullCpuMs`, `GdTotalCpuMs`).
- 메트릭 패널의 기록 UI를 `EditorUI`의 속성 표(프레임 수·라벨·상태), `TextButton`, 설정 표(요약: 평균·P95·최대)로 바꿨다. 정적 확인만 했다.
- "CPU 컬링과 비교" 체크박스(켜진 GPU 드리븐 아래, 저장 안 함)로 비교 비용을 뺀 GPU 경로를 측정할 수 있다.
