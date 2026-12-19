# 대규모 구조 개편 Phase 0 정량 기준선 리포트 (OverhaulBaseline)

- **작성일**: 2026-12-19 (기준 커밋: `b97b4760` + Phase 0-2/0-3 작업)
- **상위 계획**: [ArchitectureQualityOverhaulPlan.md](../Plans/Roadmap/ArchitectureQualityOverhaulPlan.md) (`Phase 0` 마감 기준)
- **관련 문서**: [ArchitectureAuditBaseline.md](../Technical/Core/ArchitectureAuditBaseline.md) · [LayerResponsibilityMatrix.md](../Technical/Core/LayerResponsibilityMatrix.md) · [RenderingQualityScorecard.md](RenderingQualityScorecard.md)

---

## 1. Phase 0-1 결정 및 검증 기록 (완료)

- **`W7-1` / `W7-2` 빌드 검증 완료 (2026-12-19 사용자 확인)**: `Engine/Resources/Shader/bin/wgsl/*.wgsl` 135개 생성 및 `WebGPURHI` 풀 스펙(W7-2) 빌드 확인 완료.
- **WebGPU 경계 확정 (동결·보류)**: 트레이드오프 1번(DX12 + Vulkan 1.3 1급 RHI 집중) 결정에 따라, `WebGPURHI`는 현재 경량/호환 계층으로 동결하고 `W7-3/W7-4`는 `Phase 3`(RHI 2.0) 이후로 보류한다.

---

## 2. 정적 아키텍처 기준선 (2026-12-19 실측 완료)

| 감사 도구 / 지표 | Phase 0 기준선 (`fd183e18`~`b97b4760`) | Phase 1 목표 | Phase 3 목표 |
| :--- | :---: | :---: | :---: |
| Engine / Editor C++ 파일 수 | `814` / `437` | — | — |
| 헤더 전용 순환 SCC (`audit_architecture.py`) | **0** | **0** | **0** |
| 전체(`.cpp` 포함) 순환 SCC (`audit_architecture.py`) | **1개 (15개 모듈)** | **0** | **0** |
| 고유 교차 모듈 간선 수 | **148** | 감소 | 감소 |
| Engine 싱글턴 클래스 수 | **23** (Editor 15, 합계 38) | **≤ 5** | **≤ 5** |
| 분산 `std::thread` / `std::async` 사용 모듈 수 | **6개 모듈** | **0** (`JobSystem` 통합) | **0** |
| `Entity` 할당 방식 | 힙 `new` + `virtual` + `shared_ptr` | 값 타입 `EntityHandle` (`≤ 16B`) | 유지 |
| `LAY-01` / `LAY-02` / `LAY-05` / `LAY-06` (`audit_layer_boundaries.py`) | `0(sample)`·`7(genre)` / `0/0/0` / `0` / `0` | 회귀 0 | 회귀 0 |

---

## 3. Release 실환경·성능 기준선 (2026-12-19 실측 완료)

> **측정 조건 고정**: `x64-ninja-release` 빌드, Game View FHD(`1920×1080`), 내부 해상도 100%, 동적 해상도 OFF, TAA ON, 수동 노출 고정, 300프레임 `MetricsPanel` 캡처 (`bamengine` MCP 자동 수집).

### 3.1 GPU / CPU / VRAM 기준선 (`RenderingFeatureLab` & `NatureValley`)

- **측정 환경**: GPU = `NVIDIA GeForce RTX 4090` (VRAM Budget `23,370 MB`, DXR Tier `1.1`, SM `6.7`) / 빌드 = `x64-ninja-release` (`Release`) / 해상도 = `1920×1080` (`UI Scale 1.5x`, `Native TAA`, `GpuDriven=ON`) / 수집 = `bamengine` MCP `start_perf_capture`(300프레임) · `get_runtime_info` · `get_render_graph_stats`

| 씬 | RHI 구성 | p50 Frame (ms) | p95 Frame (ms) | CPU Submit p50/p95 (ms) | GPU Total p50/p95 (ms) | DrawCalls (mean) | VRAM Peak (MB) | 비고 |
| :--- | :--- | :---: | :---: | :---: | :---: | :---: | :---: | :--- |
| `RenderingFeatureLab` (`S0`) | DX12 Release | `2.613` | `7.908` | `2.199` / `7.398` | `1.125` / `1.190` | `87.0` | `2,918` | `max=42.06ms`, CSV `phase0_dx12_release_rfl_20261219_184630.csv` |
| `NatureValley` (`Shot_NV-Overview`) | DX12 Release | `5.681` | `7.344` | `5.388` / `7.077` | `9.912` / `12.636` | `541.4` | `2,764` | `Geo GPU p50=2.58ms`, `Light GPU p50=1.07ms`, CSV `phase0_dx12_release_nv_20261219_184559.csv` |
| `NatureValley` (`Shot_NV-Overview`) | Vulkan 1.3 (`BAM_VK_VALIDATION=0`) | **`16.005`** | **`18.898`** | **`15.720` / `18.636`** | `0*` *(미계측)* | `337.0` | `0*` *(미보고)* | **DX12 대비 35.5% 처리량**, `Geo CPU p50=11.43ms` (`72.7%`), CSV `phase0_vk_release_nv_20261219_184935.csv` |
| `RenderingFeatureLab` (`S0`) | Vulkan 1.3 (`BAM_VK_VALIDATION=0`) | `1.618` | `2.181` | `1.417` / `1.965` | `0*` *(미계측)* | `87.0` | `0*` *(미보고)* | **핫픽스 후 DX12와 DrawCalls(87) 동일·에러 0건**, CSV `phase0_vk_release_rfl_fixed_20261219_190846.csv` |

- **RenderGraph & 메모리 관찰 (DX12 / Vulkan Release 실측)**:
  - `get_render_graph_stats` (`Game View`, DX12·Vulkan 동일): 총 `7`패스(실행 `7` / 컬링 `0`), Pre-Barriers `11`, 논리 Transient 텍스처 `6`개(`107.55 MB`) → 물리 슬롯 `6`개 (**`reusedTextureCount=0`, `savedTextureBytes=0`** — Phase 3 `RGTransientHeapAllocator` 물리 힙 에일리어싱 기준선).
  - DX12 씬 왕복 전환 메모리 추이 (`NatureValley` → `RenderingFeatureLab` → `NatureValley`): `loadedResourceCount` `248 → 293 → 293`, `vramUsageMB` `2,764 → 2,918 → 3,006 MB`, `processPrivateMB` `3,953.5 → 4,089.4 → 4,195.5 MB` (`allocatedDescriptors=82,780~82,828`).
- **Vulkan 1.3 Release 기능·성능 격차 실측 기록 (Phase 3 1급 승격 선결 과제)**:
  1. ~~**치명적 기능 결손 (`PointShadowPass`)**~~ *(2026-12-19 핫픽스 해결 완료)*: `VulkanTexture::GetSliceImageView()` + `VulkanRHI::BindDepthSlice/ClearDepthSlice` 구현으로 `RenderingFeatureLab` 에러 0건·DrawCalls `87.0`(DX12 동일)·씬 전환 복구 정상화 확인.
  2. **대형 씬 CPU Submit 병목**: `NatureValley` 기준 `GeometryPassCPUMs`가 p50 `11.432 ms` / p95 `13.317 ms`로 전체 CPU 시간(`15.720 ms`)의 `72.7%`를 점유(DX12 전체 `DeltaMs` p50 `5.681 ms` 대비 35.5% 처리량). 반면 경량 씬(`RenderingFeatureLab`, 87 DC)은 `1.618 ms`로 정상.
  3. **기능 플래그 격차**: `supportsIndirectDraw = false`, `supportsMeshShaders = false` (`gpuDrivenEnabled = true` 상태에서도 Indirect Draw 비활성, `NatureValley` DrawCalls DX12 `541.4` vs Vulkan `337.0`).
  4. **계측 결손**: GPU 타임스탬프 쿼리(`TotalGPUMs`, 패스별 `gpuTimeMs`)와 `VK_EXT_memory_budget` VRAM·디스크립터 수 보고가 모두 `0`으로 반환됨(`processPrivateMB`는 정상 계측).

### 3.2 10,000 엔티티 합성 씬 Undo/Redo 기준선 (`EditorHistoryCheck --bench-10k`)

- **실행 명령**: `.\out\build\x64-ninja-release\bin\EditorHistoryCheck.exe --bench-10k`
- **실측 일시**: 2026-12-19 (`x64-ninja-release`, 10,000 엔티티 생성 `41.44 ms`)

| 벤치마크 항목 | p50 (ms) | p95 (ms) | max (ms) | total (ms) | Mem Delta (MB) | Phase 2 목표 |
| :--- | :---: | :---: | :---: | :---: | :---: | :--- |
| `TargetSnapshot Record x100` | `0.097` | `0.193` | `0.741` | `11.659` | **`+96.938`** | 메모리 ≥ 80% 절감 (`< 19.4 MB`) |
| `TargetSnapshot Undo x100` | `11.184` | **`12.993`** | `13.384` | `1123.211` | — | **p95 `< 1.0 ms`** (13배+ 개선) |
| `TargetSnapshot Redo x100` | `11.336` | **`12.503`** | `14.533` | `1130.737` | — | **p95 `< 1.0 ms`** (12.5배+ 개선) |
| `WholeSceneScope Record x20` | `35.112` | **`36.732`** | `37.976` | `700.401` | **`+263.094`** | 메모리 ≥ 80% 절감 (`< 52.6 MB`) |
| `WholeSceneScope Undo x20` | `53.936` | **`56.346`** | `60.249` | `1088.733` | — | **p95 `< 1.0 ms`** (속성 패치) |
| `WholeSceneScope Redo x20` | `57.000` | **`62.190`** | `64.790` | `1146.142` | — | **p95 `< 1.0 ms`** (속성 패치) |

### 3.3 씬 로딩 시간 기준선 (`open_scene` + `lastSceneLoad` 실측)

| 측정 항목 | 시간 (ms) | 최대 단일 프레임 스파이크 (ms) | 엔티티 수 | Phase 3 목표 |
| :--- | :---: | :---: | :---: | :--- |
| `RenderingFeatureLab` 최초 전환 (DX12 Cold) | `113.18` | **`44.93`** | `173` | Warm DDC ≥ 70% 단축, 스파이크 **`< 16.6 ms`** |
| `RenderingFeatureLab` 최초 전환 (Vulkan Cold) | `115.27` | **`38.17`** | `173` | RHI 무관 메인 스레드 동기 로드 병목 교차 확인 |
| `NatureValley` 최초 전환 (Vulkan Cold) | **`663.33`** | **`213.27`** | `40` | 지형·폴리지·고해상도 텍스처 동기 로드 스파이크 (Phase 3 DDC+스트리밍 핵심 대상) |
| `NatureValley` 재전환 (DX12 Warm Reload) | `20.76` | `14.15` | `40` | Warm DDC ≥ 70% 단축, 스파이크 **`< 16.6 ms`** |

---

## 4. Phase 0-3 마감 확인 체크리스트 (`THIRD_PARTY_NOTICES.txt` & About 모달)

- [x] 저장소 루트 `THIRD_PARTY_NOTICES.txt` 생성 (Active / Planned 라이선스 구분 기록)
- [x] `ClientPackage.cpp` 내보내기 스테이징 시 `THIRD_PARTY_NOTICES.txt` 자동 복사 연결
- [x] `Editor.Help.csv` 로캘 키 8행 추가 및 `ToolBar` `도움말 → BamEngine 정보(About)` 모달 + 복사 버튼 연결
- [x] `GenerateLocalization` + `AuditLocalization` (`--strict`) 통과 확인 (2026-12-19 사용자 확인: Missing/Untranslated/Duplicate 0건)
- [x] `Editor` 실환경에서 `도움말 → BamEngine 정보...` 열기, 한/영 전환, `Escape` 닫기, 고지 복사 토스트 확인 (2026-12-19 사용자 확인)
- [x] `Client` 패키징 출력 폴더 루트에 `THIRD_PARTY_NOTICES.txt` 자동 복사 확인 (2026-12-19 사용자 확인)

---

## 5. Phase 0-4 MCP Telemetry 확장 체크리스트 (`bamengine` MCP 자동 계측)

- [x] `PerfCaptureRecorder`: `SummaryRow::P50` 및 `GetPeakVRAMMB()` / `GetMeanVRAMMB()` / `GetAdapterName()` 추가
- [x] `EditorBridgeTelemetry.h/.cpp` 분리 신설 + `Editor/CMakeLists.txt` 등록 (`EditorBridgeService` 비대화 방지)
- [x] 5종 신규 RPC & MCP 도구 연결: `start_perf_capture`, `get_perf_capture`, `get_runtime_info`, `get_render_graph_stats`, `exec_console`(파괴적 명령 denylist 적용)
- [x] `open_scene` / `get_editor_state` 비동기 씬 로드 타이밍(`loadTimeMs`, `maxFrameSpikeMs`, `entityCount`) 자동 추적 연결
- [x] `Tools/MCP/test/router.test.ts` 라이브 라우팅·오프라인 거부 단위 테스트 추가 및 `npm test` 통과 (2026-12-19 사용자 확인)
- [x] `Editor` Release 재빌드 + MCP 서버 재연결 + DX12 Release 자동 기준선 수집 완료 (2026-12-19, `exec_console` `quit` 안전 차단 포함 E2E 통과)
- [x] Vulkan 1.3 Release (`BAM_VK_VALIDATION=0`, `--rhi vulkan`) 자동 기준선 수집 완료 (2026-12-19, `NatureValley`·`RenderingFeatureLab` 300프레임 + Cold Load 실측 및 `PointShadowPass` 핫픽스 검증 완료)
