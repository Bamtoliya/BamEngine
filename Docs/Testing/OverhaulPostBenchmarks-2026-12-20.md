# 대규모 구조 개편 Phase 1~4 사후 Release 실환경 벤치마크 리포트 (OverhaulPostBenchmarks)

- **작성일**: 2026-12-20 (기준 커밋: `f724327d` + Vulkan `DrawIndexedInstancedIndirect`)
- **비교 기준선**: [OverhaulBaseline-2026-12-19.md](OverhaulBaseline-2026-12-19.md) (Phase 0, `b97b4760`)
- **상위 계획**: [ArchitectureQualityOverhaulPlan.md](../Plans/Roadmap/ArchitectureQualityOverhaulPlan.md)
- **측정 환경**: GPU = `NVIDIA GeForce RTX 4090` (VRAM Budget `23,370 MB`, DXR Tier `1.1`) / 빌드 = `x64-ninja-release` (`Release`, 디버거 미연결) / 해상도 = `1920×1080` (`UI Scale 1.5x`, `GpuDriven=ON`) / 수집 = `bamengine` MCP (`start_perf_capture` 300프레임 · `get_runtime_info` · `get_render_graph_stats` · `get_recent_logs`)

---

## 1. DX12 Release Before vs After (`NatureValley` · `RenderingFeatureLab`)

| 씬 / 지표 | Phase 0 기준선 (`b97b4760`) | 개편 후 DX12 (`f724327d`) | 변화 |
| :--- | :---: | :---: | :--- |
| **`NatureValley` `DeltaMs` p50 / p95** | `5.681` / `7.344 ms` | `6.014` / `15.467 ms` | p50 동등 (`r.RenderThread=false` 동기 모드) |
| **`NatureValley` `TotalCPUMs` p50** | `5.388 ms` | `5.575 ms` | 동기 경로 불필요 스냅샷 복사 제거 후 회복 |
| **`NatureValley` `TotalGPUMs` p50 / p95** | `9.912` / `12.636 ms` | **`7.475` / `8.807 ms`** | **p50 -24.6% · p95 -30.3% 단축** |
| **`NatureValley` `GeometryPassGPUMs` p50** | `2.58 ms` | **`2.08 ms`** | **-19.4% 단축** |
| **`NatureValley` `LightingPassGPUMs` p50** | `1.07 ms` | **`0.512 ms`** | **-52.1% 단축** |
| **`NatureValley` `DrawCalls` (mean) / VRAM Peak** | `541.4` / `2,764 MB` | `549.4` / `3,081 MB` | 유사 (`TerrainSubmit 0.14ms`, `GeoCPU 0.69ms`) |
| **`NatureValley` Warm Reload (`lastSceneLoad`)** | `20.76 ms` (spike `14.15 ms`) | `22.18 ms` (spike `15.75 ms`) | `< 16.6 ms` 스파이크 기준 유지 |
| **`RenderingFeatureLab` Cold Load** | `113.18 ms` (spike `44.93 ms`) | `121.93 ms` (spike `43.07 ms`) | 173 엔티티, `Locomotion.animator` 에러 0건 |

- **개별 CPU 패스 개선 (`NatureValley` Frame 0 CSV 대조)**: `ShadowPass.CPU` `2.464 → 1.238 ms` (-50%), `GeometryPass.CPU` `0.857 → 0.701 ms` (-18%), `LightingPass.CPU` `0.249 → 0.155 ms` (-38%), `RaytracingAS.CPU` `0.122 → 0.063 ms` (-49%), `TerrainSubmitCPUMs` `0.275 → 0.144 ms` (-48%).
- **저장된 CSV**: `Saved/PerfCaptures/post_fix_dx12_nv_20261220_105523.csv`, `post_overhaul_dx12_rfl_20261220_104805.csv`

---

## 2. Vulkan 1.3 Release Before vs After (`BAM_VK_VALIDATION=0`, `--rhi vulkan`)

`VulkanRHI::DrawIndexedInstancedIndirect()` 구현 및 `m_Capabilities.SupportsIndirectDraw = true` 활성화 후, `NatureValley`의 Foliage 81개 배치가 CPU 폴백(`AppendFoliageCpuDraws`, 9,012만 인덱스)에서 GPU-Driven Indirect Draw로 전환되며 CPU 병목이 완전히 해소되었다.

| 씬 / 지표 | Phase 0 Vulkan (`b97b4760`) | IndirectDraw 이전 (`f724327d`) | **IndirectDraw 이후 (현재)** | DX12 (`f724327d`) | 비고 |
| :--- | :---: | :---: | :---: | :---: | :--- |
| **`NatureValley` `GeometryPassCPUMs` p50 / p95** | `11.432` / `13.317 ms` | `8.769` / `11.373 ms` | **`0.337` / `0.629 ms`** | `0.686` / `1.187 ms` | **-96.2% (26배 단축, DX12의 2배 속도)** |
| **`NatureValley` `LightingPassCPUMs` p50** | — | `0.138 ms` | **`0.118 ms`** | `0.150 ms` | DX12보다 빠름 |
| **`NatureValley` `GdTotalCpuMs` p50** | — | `0.035 ms` *(비활성)* | **`0.070 ms`** *(GPU-Driven 활성)* | `0.112 ms` | DX12보다 빠름 |
| **`NatureValley` `DrawCalls` (mean)** | `337` | `356` | **`517`** | `523 ~ 549` | DX12와 기능 동등 |
| **`NatureValley` `DeltaMs` mean / p50** | `16.005 ms` | `12.432` / `11.955 ms` | **`9.717` / `11.605 ms`** | `7.718` / `6.014 ms` | CPU 병목 해소 → GPU-bound 전환 |
| **`NatureValley` `TotalGPUMs` p50 / p95** | `0*` *(미계측)* | `9.288` / `11.007 ms` | **`11.812` / `13.137 ms`** | `7.475` / `8.807 ms` | GPU 타임스탬프 계측 복구 완료 |
| **`NatureValley` VRAM Peak** | `0*` *(미보고)* | `2,921 MB` | **`2,921 MB`** | `3,081 MB` | `VK_EXT_memory_budget` 복구 (DX12 대비 -160 MB) |
| **`RenderingFeatureLab` `DeltaMs` / `GPU` p50** | `1.618` / `0* ms` | `1.852` / `1.517 ms` | 동일 (540 FPS) | `~1.71 ms` | DrawCalls `87` 동일, VRAM `2,720 MB` |

- **저장된 CSV**: `Saved/PerfCaptures/post_overhaul_vk_rfl_20261220_110637.csv`, `post_overhaul_vk_nv_20261220_110716.csv`, `post_indirect_vk_nv_20261220_111320.csv`

---

## 3. RHI 2.0 / RenderGraph 2.0 실측 및 잔여 개선 과제

- **DX12 · Vulkan 1.3 공통 확인**:
  - `supportsEnhancedBarriers`(DX12 Enhanced Barriers / Vulkan Sync2), `supportsAsyncCompute`, `supportsCopyQueue`, `supportsBindlessResources`, `supportsTimestampQueries`, `supportsMemoryBudgetQuery`, `supportsPipelineCache`, `supportsIndirectDraw` 모두 `true`.
  - `RenderGraph 2.0` 물리 힙 에일리어싱 동작 확인: `transientHeapCount=1`, `aliasedResourceCount=2/6`, `savedAliasedBytes=8.32 MB` (`7.37%`, Phase 0 `0 B` 대비 실동작 개시).
- **잔여 실환경 개선·검증 과제**:
  1. **RenderGraph 2.0 실전 씬 에일리어싱 확대**: 현재 `Game View` 7패스(`Direct` 단독, `7.37%`)를 패스 세분화·Async Compute 분배로 Phase 3 목표(`≥ 30%`)까지 끌어올릴 여지 존재.
  2. **Vulkan GPU 시간 (`11.81 ms` vs DX12 `7.48 ms`)**: CPU 병목은 완전 해소되었으나, Vulkan `GeometryPassGPUMs` (`4.29 ms` vs DX12 `2.08 ms`) 차이는 후속 GPU 프로파일링(RenderDoc) 대상.
  3. **`NatureValley` Cold Load 스파이크 (`242 ms`)**: 씬 로드 시 동기 리소스 생성 구간 타임슬라이싱 확대 검토.
  4. **최초 1프레임 RT 반사 로그**: `DeferredSceneLighting.cpp:941` 최초 1프레임 `InstanceTable` 미준비 시 1회 출력(2프레임부터 정상 작동).
